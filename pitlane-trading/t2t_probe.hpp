#pragma once

// Optional tick-to-trade probe for the standalone multi-process trading mode.
// The probe is only compiled when PITLANE_LATENCY_PROBES is defined and only
// active when PITLANE_T2T_PROBE_FILE points at a pre-created shared mapping.
// Normal production builds contain none of this code.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace trading_t2t {

inline constexpr uint32_t kProbeMagic = 0x54325450u; // T2TP
inline constexpr uint32_t kProbeVersion = 1u;
inline constexpr uint32_t kProbeNames = 64u;
inline constexpr uint32_t kProbeOrders = 4096u;
inline constexpr uint32_t kProbeSamples = 262144u;

struct alignas(64) Probe {
    uint32_t magic{0};
    uint32_t version{0};
    uint32_t sample_cap{0};
    uint32_t reserved{0};

    alignas(64) std::atomic<uint64_t> quote_cycles[kProbeNames];
    alignas(64) std::atomic<uint32_t> quote_count{0};

    struct alignas(16) OrderSlot {
        std::atomic<uint64_t> tag{0};
        std::atomic<uint64_t> t0{0};
    };
    alignas(64) OrderSlot orders[kProbeOrders];
    alignas(64) std::atomic<uint32_t> send_count{0};
    alignas(64) std::atomic<uint32_t> order_count{0};
    alignas(64) std::atomic<uint32_t> sample_count{0};
    alignas(64) std::atomic<uint32_t> fail_count{0};
    alignas(64) std::atomic<uint64_t> samples[kProbeSamples];
};

class Handle {
public:
    bool ensure() {
        if (p_)
            return true;
        if (tried_)
            return false;
        tried_ = true;
        const char* path = std::getenv("PITLANE_T2T_PROBE_FILE");
        if (!path || !path[0])
            return false;
        const int fd = ::open(path, O_RDWR);
        if (fd < 0)
            return false;
        struct stat st {};
        if (::fstat(fd, &st) != 0 || st.st_size < static_cast<off_t>(sizeof(Probe))) {
            ::close(fd);
            return false;
        }
        void* mem = ::mmap(nullptr, sizeof(Probe), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        ::close(fd);
        if (mem == MAP_FAILED)
            return false;
        Probe* pr = static_cast<Probe*>(mem);
        if (pr->magic != kProbeMagic || pr->version != kProbeVersion) {
            ::munmap(mem, sizeof(Probe));
            return false;
        }
        p_ = pr;
        return true;
    }

    void note_quote(uint32_t name, uint64_t cyc) noexcept {
        if (!ensure())
            return;
        p_->quote_cycles[name & (kProbeNames - 1u)].store(cyc, std::memory_order_release);
        p_->quote_count.fetch_add(1u, std::memory_order_relaxed);
    }

    uint64_t last_quote(uint32_t name) noexcept {
        if (!ensure())
            return 0;
        return p_->quote_cycles[name & (kProbeNames - 1u)].load(std::memory_order_acquire);
    }

    void begin_order(uint64_t tag, uint64_t t0) noexcept {
        if (!ensure() || tag == 0 || t0 == 0)
            return;
        Probe::OrderSlot& s = p_->orders[tag & (kProbeOrders - 1u)];
        s.tag.store(0, std::memory_order_relaxed);
        s.t0.store(t0, std::memory_order_relaxed);
        s.tag.store(tag, std::memory_order_release);
        p_->send_count.fetch_add(1u, std::memory_order_relaxed);
    }

    void end_order(uint64_t tag, uint64_t now) noexcept {
        if (!ensure() || tag == 0 || now == 0)
            return;
        Probe::OrderSlot& s = p_->orders[tag & (kProbeOrders - 1u)];
        if (s.tag.load(std::memory_order_acquire) != tag)
            return;
        const uint64_t t0 = s.t0.load(std::memory_order_relaxed);
        if (t0 == 0 || now <= t0)
            return;
        const uint32_t idx = p_->sample_count.fetch_add(1u, std::memory_order_relaxed);
        if (idx < kProbeSamples)
            p_->samples[idx].store(now - t0, std::memory_order_relaxed);
        p_->order_count.fetch_add(1u, std::memory_order_relaxed);
    }

    void note_fail() noexcept {
        if (ensure())
            p_->fail_count.fetch_add(1u, std::memory_order_relaxed);
    }

    Probe* raw() noexcept { return p_; }

private:
    Probe* p_{nullptr};
    bool tried_{false};
};

inline Handle& probe() {
    static Handle h;
    return h;
}

} // namespace trading_t2t
