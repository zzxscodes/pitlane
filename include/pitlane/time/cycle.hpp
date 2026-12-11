#pragma once

#include "pitlane/util/hint.hpp"
#include "pitlane/util/numeric.hpp"

#include <atomic>
#include <cstdint>
#include <ctime>

namespace pitlane {

// Cycle reads, an integer scale, and a cached microsecond slot.
// The caller owns every object. The library does not start a thread,
// does not open a socket, and does not call a clock in the measured section.

PITLANE_INLINE void compiler_fence() noexcept { asm volatile("" ::: "memory"); }

PITLANE_INLINE void cpu_relax() noexcept {
#if defined(__x86_64__) || defined(__i386__)
    asm volatile("pause" ::: "memory");
#else
    compiler_fence();
#endif
}

// Low-latency polling hint. The first spins stay tight so a message arriving
// within a short round trip is seen without a PAUSE wake-up delay; a sustained
// wait backs off with PAUSE to stop hammering the producer's cache line.
class SpinWait {
public:
    static constexpr uint32_t kTightSpins = 2048;

    PITLANE_HOT PITLANE_INLINE void relax() noexcept {
        if (likely(spins_ < kTightSpins)) {
            ++spins_;
            return;
        }
        cpu_relax();
    }

    void reset() noexcept { spins_ = 0; }
    uint32_t spins() const noexcept { return spins_; }

private:
    uint32_t spins_{0};
};

PITLANE_INLINE void load_fence() noexcept {
#if defined(__x86_64__) || defined(__i386__)
    asm volatile("lfence" ::: "memory");
#else
    compiler_fence();
#endif
}

template <class T>
PITLANE_INLINE void keep(const T& value) noexcept {
    asm volatile("" : : "m"(value) : "memory");
}

PITLANE_HOT PITLANE_INLINE bool cycles_read(uint64_t& out) noexcept {
#if defined(__x86_64__) || defined(__i386__)
    unsigned lo = 0;
    unsigned hi = 0;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    out = (static_cast<uint64_t>(hi) << 32) | lo;
    return true;
#else
    out = 0;
    return false;
#endif
}

PITLANE_HOT PITLANE_INLINE bool cycles_ordered(uint64_t& out) noexcept {
#if defined(__x86_64__) || defined(__i386__)
    unsigned lo = 0;
    unsigned hi = 0;
    unsigned aux = 0;
    asm volatile("rdtscp" : "=a"(lo), "=d"(hi), "=c"(aux));
    (void)aux;
    out = (static_cast<uint64_t>(hi) << 32) | lo;
    return true;
#else
    out = 0;
    return false;
#endif
}

PITLANE_INLINE bool cycle_gap(uint64_t begin, uint64_t end, uint64_t& out) noexcept {
    if (unlikely(end < begin)) return false;
    out = end - begin;
    return true;
}

// One cache line. The caller writes it. Hot path code only loads it.
struct alignas(kCacheLine) UsSlot {
    std::atomic<int64_t> us{0};
    unsigned char pad_[kCacheLine - sizeof(std::atomic<int64_t>)]{};
};

static_assert(sizeof(UsSlot) == kCacheLine, "microsecond slot occupies one line");

PITLANE_INLINE void us_store(UsSlot& slot, int64_t us) noexcept { slot.us.store(us, std::memory_order_release); }

PITLANE_INLINE int64_t us_load(const UsSlot& slot) noexcept { return slot.us.load(std::memory_order_acquire); }

// Nanoseconds are (cycles * mult + half) >> shift. The caller supplies the pair.
struct CycleScale {
    uint64_t mult{0};
    uint32_t shift{0};
    uint8_t on{0};
};

inline bool scale_set(CycleScale& scale, uint64_t cycles, uint64_t ns) noexcept {
    if (cycles == 0 || ns == 0 || cycles > (UINT64_MAX >> 1)) return false;
    for (uint32_t shift = 32; shift >= 1; --shift) {
        Wide wide;
        wide.hi = ns >> (64u - shift);
        wide.lo = ns << shift;
        uint64_t mult = 0;
        if (!div_wide(wide, cycles, mult) || mult == 0) continue;
        scale.mult = mult;
        scale.shift = shift;
        scale.on = 1;
        return true;
    }
    scale.on = 0;
    return false;
}

PITLANE_HOT PITLANE_INLINE bool scale_ns(const CycleScale& scale, uint64_t cycles, uint64_t& ns) noexcept {
    if (unlikely(!scale.on || scale.shift == 0 || scale.shift >= 64)) return false;
    if (cycles == 0) {
        ns = 0;
        return true;
    }
    Wide prod = mul_wide(cycles, scale.mult);
    const uint64_t half = 1ull << (scale.shift - 1u);
    const uint64_t lo = prod.lo + half;
    prod.hi += lo < prod.lo ? 1ull : 0ull;
    prod.lo = lo;
    if ((prod.hi >> scale.shift) != 0) return false;
    ns = (prod.lo >> scale.shift) | (prod.hi << (64u - scale.shift));
    return true;
}

inline bool scale_span(const CycleScale& scale, uint64_t begin, uint64_t end, uint64_t& ns) noexcept {
    uint64_t delta = 0;
    if (!cycle_gap(begin, end, delta)) return false;
    return scale_ns(scale, delta, ns);
}

// Warmup samples are discarded. The caller runs the measured code between begin and end.
struct CycleProbe {
    uint64_t t0{0};
    int left{0};
    uint8_t open{0};

    void arm(int warmup) noexcept {
        left = warmup > 0 ? warmup : 0;
        open = 0;
    }

    bool begin() noexcept {
        load_fence();
        if (!cycles_read(t0)) return false;
        open = 1;
        return true;
    }

    // 1: keep the sample. 0: warmup, discarded. -1: the read failed or went backwards.
    int end(uint64_t& cycles) noexcept {
        uint64_t t1 = 0;
        if (!open || !cycles_ordered(t1)) return -1;
        load_fence();
        open = 0;
        if (t1 < t0) return -1;
        cycles = t1 - t0;
        if (left > 0) {
            --left;
            return 0;
        }
        return 1;
    }
};

enum class Duty : int8_t { Skip = 0, Fast = 1, Slow = 2, Timeout = 3 };

// Decides whether this lap of the caller's loop should run. It does not poll a descriptor.
struct DutyPace {
    uint64_t last_fast{0};
    uint64_t last_slow{0};
    uint64_t fast_gap{0};
    uint64_t slow_gap{0};
    uint64_t per_ms{1};
    uint8_t fast_set{0};
    uint8_t slow_set{0};

    bool open(uint64_t fast_cycles, uint64_t slow_cycles, uint64_t cycles_per_ms) noexcept {
        if (fast_cycles == 0 || slow_cycles < fast_cycles || cycles_per_ms == 0) return false;
        fast_gap = fast_cycles;
        slow_gap = slow_cycles;
        per_ms = cycles_per_ms;
        fast_set = 0;
        slow_set = 0;
        return true;
    }

    Duty step(uint64_t now, int timeout_ms, uint64_t start, bool blocking) noexcept {
        if (!blocking) {
            if (fast_set && now - last_fast < fast_gap) return Duty::Skip;
            last_fast = now;
            fast_set = 1;
            return Duty::Fast;
        }
        if (timeout_ms >= 0) {
            const uint64_t ms = static_cast<uint64_t>(timeout_ms);
            if (ms != 0 && per_ms > UINT64_MAX / ms) return Duty::Timeout;
            if (now - start >= ms * per_ms) return Duty::Timeout;
        }
        if (!slow_set || now - last_slow >= slow_gap) {
            last_slow = now;
            last_fast = now;
            slow_set = 1;
            fast_set = 1;
            return Duty::Slow;
        }
        last_fast = now;
        fast_set = 1;
        return Duty::Fast;
    }
};

inline bool deadline_at(uint64_t origin, uint64_t offset, uint64_t& out) noexcept {
    if (offset > UINT64_MAX - origin) return false;
    out = origin + offset;
    return true;
}

inline bool before_deadline(uint64_t now, uint64_t deadline) noexcept {
    return static_cast<int64_t>(deadline - now) > 0;
}

// 用一段忙等把 TSC 标定成纳秒。只在启动时调用一次，热路径不读时钟。
// 标定失败（非 x86 或时钟不可用）返回 false，调用方应放弃逐跳计时。
inline bool cycle_warm(CycleScale& scale, int ms = 20) noexcept {
    timespec a{}, b{};
    uint64_t c0 = 0;
    uint64_t c1 = 0;
    if (!cycles_ordered(c0) || clock_gettime(CLOCK_MONOTONIC, &a) != 0) return false;
    timespec deadline = a;
    deadline.tv_nsec += static_cast<long>(ms) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec += 1;
        deadline.tv_nsec -= 1000000000L;
    }
    for (;;) {
        timespec now{};
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (now.tv_sec > deadline.tv_sec ||
            (now.tv_sec == deadline.tv_sec && now.tv_nsec >= deadline.tv_nsec))
            break;
        cpu_relax();
    }
    if (clock_gettime(CLOCK_MONOTONIC, &b) != 0 || !cycles_ordered(c1) || c1 <= c0) return false;
    const uint64_t ns = b.tv_nsec >= a.tv_nsec
                            ? static_cast<uint64_t>(b.tv_sec - a.tv_sec) * 1000000000ull +
                                  static_cast<uint64_t>(b.tv_nsec - a.tv_nsec)
                            : static_cast<uint64_t>(b.tv_sec - a.tv_sec - 1) * 1000000000ull +
                                  static_cast<uint64_t>(1000000000L + b.tv_nsec - a.tv_nsec);
    return scale_set(scale, c1 - c0, ns);
}

}  // namespace pitlane
