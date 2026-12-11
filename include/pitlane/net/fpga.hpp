#pragma once

#include "pitlane/util/hint.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#endif

// Host docking for a PCIe board. The board and the host exchange fixed 64-byte
// wire slots through a caller-mapped window: the board publishes a slot and
// advances its sequence, the host copies it out, and a credit counter keeps the
// board from overrunning the host. The helpers copy and check; they open no
// device, issue no doorbell, and start no thread.

namespace pitlane {

inline constexpr std::size_t kWireSlotBytes = 64;
inline constexpr std::size_t kWireBodyBytes = 32;
inline constexpr uint32_t kWireMagic = 0x504C4650u;  // "PLFP"

enum class WireKind : uint8_t {
    None = 0,
    Quote = 1,
    Intent = 2,
    Report = 3,
    Control = 4,
    Beat = 5
};

struct WireHead {
    uint32_t magic{0};
    uint16_t body{0};  // body bytes actually written, <= kWireBodyBytes
    uint8_t kind{0};
    uint8_t flags{0};
    uint64_t seq{0};
    uint64_t stamp_us{0};
    uint64_t key{0};
};

static_assert(sizeof(WireHead) == 32, "wire head is half a slot");

struct WireBody {
    uint8_t data[kWireBodyBytes]{};
};

struct WireSlot {
    WireHead head;
    WireBody body;
};

static_assert(sizeof(WireSlot) == kWireSlotBytes, "a wire slot is one 64-byte cell");

PITLANE_INLINE bool wire_cap_ok(uint32_t cap) noexcept {
    return cap >= 2 && (cap & (cap - 1u)) == 0;
}

// Fills one slot. A zero kind or a body over kWireBodyBytes is rejected and the
// slot is left untouched. A null body is allowed only with len 0.
inline bool wire_make(WireSlot& slot, uint64_t seq, WireKind kind, uint64_t key, int64_t stamp_us,
                      const void* body, std::size_t len) noexcept {
    if (kind == WireKind::None || len > kWireBodyBytes) return false;
    if (len != 0 && !body) return false;
    WireSlot out{};
    out.head.magic = kWireMagic;
    out.head.body = static_cast<uint16_t>(len);
    out.head.kind = static_cast<uint8_t>(kind);
    out.head.seq = seq;
    out.head.stamp_us = static_cast<uint64_t>(stamp_us);
    out.head.key = key;
    if (len != 0) std::memcpy(out.body.data, body, len);
    slot = out;
    return true;
}

PITLANE_INLINE bool wire_valid(const WireSlot& slot) noexcept {
    return slot.head.magic == kWireMagic && slot.head.kind != 0 && slot.head.body <= kWireBodyBytes;
}

// Publishes host-written slots to the board penalty-free. `head` is the next
// sequence the consumer will see; a producer may only advance it by one.
class SlotProducer {
public:
    SlotProducer(WireSlot* slots, uint32_t cap, std::atomic<uint64_t>* head) noexcept
        : slots_(slots), cap_(cap), mask_(cap - 1u), head_(head) {}

    WireSlot* at(uint64_t seq) noexcept {
        if (!slots_ || !wire_cap_ok(cap_)) return nullptr;
        return &slots_[static_cast<uint32_t>(seq) & mask_];
    }

    bool publish(uint64_t seq) noexcept {
        if (!head_ || !slots_ || !wire_cap_ok(cap_)) return false;
        if (seq != head_->load(std::memory_order_relaxed)) return false;
        head_->store(seq + 1u, std::memory_order_release);
        return true;
    }

private:
    WireSlot* slots_;
    uint32_t cap_;
    uint32_t mask_;
    std::atomic<uint64_t>* head_;
};

// Reads the board's slot ring in sequence. A slot whose sequence is behind the
// cursor is stale; a slot ahead of it is a gap and is not consumed. `seek`
// resynchronises the lane after the board reports a dropped stream.
class HostLane {
public:
    HostLane(const WireSlot* slots, uint32_t cap, const std::atomic<uint64_t>* head) noexcept
        : slots_(slots), cap_(cap), mask_(cap - 1u), head_(head), next_(0) {}

    // 1 popped, 0 empty, -1 gap ahead, -2 stale or invalid.
    int try_pop(WireSlot& out) noexcept {
        if (!slots_ || !head_ || !wire_cap_ok(cap_)) return -2;
        const uint64_t head = head_->load(std::memory_order_acquire);
        if (head == next_) return 0;
        if (head < next_ || head - next_ > cap_) return -2;
        const WireSlot& slot = slots_[static_cast<uint32_t>(next_) & mask_];
        if (!wire_valid(slot)) return -1;
        if (slot.head.seq < next_) return -2;
        if (slot.head.seq > next_) return -1;
        out = slot;
        ++next_;
        return 1;
    }

    void seek(uint64_t seq) noexcept { next_ = seq; }
    uint64_t next_seq() const noexcept { return next_; }
    uint64_t lag() const noexcept {
        if (!head_) return 0;
        const uint64_t head = head_->load(std::memory_order_acquire);
        return head > next_ ? head - next_ : 0;
    }

private:
    const WireSlot* slots_;
    uint32_t cap_;
    uint32_t mask_;
    const std::atomic<uint64_t>* head_;
    uint64_t next_;
};

// One 64-byte write-combining register window. The caller builds a slot, stores
// it word by word, and fences once; the board latches the window on the fence.
// Reading back is for a loopback test, not for a live board.
struct alignas(kCacheLine) BarWin {
    volatile uint64_t word[8]{};

    PITLANE_INLINE void put(const WireSlot& slot) noexcept {
        uint64_t raw[8];
        std::memcpy(raw, &slot, kWireSlotBytes);
        for (int i = 0; i < 8; ++i) word[i] = raw[i];
    }

    PITLANE_INLINE void fence() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        _mm_sfence();
#else
        std::atomic_thread_fence(std::memory_order_release);
#endif
    }

    PITLANE_INLINE bool get(WireSlot& slot) const noexcept {
        uint64_t raw[8];
        for (int i = 0; i < 8; ++i) raw[i] = word[i];
        std::memcpy(&slot, raw, kWireSlotBytes);
        return wire_valid(slot);
    }

    void clear() noexcept {
        for (int i = 0; i < 8; ++i) word[i] = 0;
    }
};

static_assert(sizeof(BarWin) == kCacheLine, "BAR window occupies one line");

// Credit flow control for the host-to-board direction. The board grants a fixed
// number of outstanding slots; `reserve` spends one and fails at zero, and
// `complete` returns the finished count without ever exceeding the grant.
class BoardBridge {
public:
    explicit BoardBridge(uint32_t credits = 0) noexcept : credit_(credits), max_(credits) {}

    void reset(uint32_t credits) noexcept {
        max_ = credits;
        credit_.store(credits, std::memory_order_relaxed);
        sent_.store(0, std::memory_order_relaxed);
        done_.store(0, std::memory_order_relaxed);
    }

    PITLANE_HOT bool reserve() noexcept {
        uint32_t credit = credit_.load(std::memory_order_relaxed);
        for (;;) {
            if (credit == 0) return false;
            if (credit_.compare_exchange_weak(credit, credit - 1u, std::memory_order_acq_rel,
                                              std::memory_order_relaxed)) {
                sent_.fetch_add(1, std::memory_order_relaxed);
                return true;
            }
        }
    }

    void complete(uint32_t n = 1) noexcept {
        if (n == 0) return;
        done_.fetch_add(n, std::memory_order_relaxed);
        uint32_t credit = credit_.load(std::memory_order_relaxed);
        for (;;) {
            const uint32_t room = max_ > credit ? max_ - credit : 0;
            const uint32_t next = credit + (n < room ? n : room);
            if (credit_.compare_exchange_weak(credit, next, std::memory_order_acq_rel,
                                              std::memory_order_relaxed)) {
                break;
            }
        }
    }

    uint32_t credit() const noexcept { return credit_.load(std::memory_order_acquire); }
    uint32_t max_credit() const noexcept { return max_; }
    uint64_t sent() const noexcept { return sent_.load(std::memory_order_relaxed); }
    uint64_t done() const noexcept { return done_.load(std::memory_order_relaxed); }
    bool idle() const noexcept { return credit() == max_; }

private:
    alignas(kCacheLine) std::atomic<uint32_t> credit_;
    uint32_t max_;
    alignas(kCacheLine) std::atomic<uint64_t> sent_{0};
    std::atomic<uint64_t> done_{0};
};

}  // namespace pitlane
