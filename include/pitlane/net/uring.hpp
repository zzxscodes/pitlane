#pragma once

#include "pitlane/util/hint.hpp"

#include <atomic>
#include <cstdint>

// User-space half of a kernel or board I/O ring. A submitter claims entries in
// a fixed job array and publishes one tail; the consumer walks them in order
// and publishes completions in a separate ring. Entries are caller-owned, the
// indices wrap by power-of-two mask, and a full ring fails the claim instead of
// growing. The helpers never issue a system call.

namespace pitlane {

inline constexpr uint32_t kRingNone = 0xffffffffu;

struct OpenSpec {
    uint32_t entries{0};   // power of two, 2..8192
    uint8_t solo_issuer{0};  // one submitting thread
    uint8_t defer_run{0};    // batched submission
    uint8_t wide_fin{0};     // completion result carries 32 bits
    uint8_t no_index{0};     // no index table
};

inline bool open_spec_ok(const OpenSpec& spec) noexcept {
    if (spec.entries < 2 || spec.entries > 8192) return false;
    if ((spec.entries & (spec.entries - 1u)) != 0) return false;
    return spec.solo_issuer <= 1 && spec.defer_run <= 1 && spec.wide_fin <= 1 && spec.no_index <= 1;
}

// One producer tail and one consumer head, each written by its own side.
struct alignas(kCacheLine) SharedProg {
    std::atomic<uint32_t> head{0};  // consumer position
    std::atomic<uint32_t> tail{0};  // producer position

    void reset() noexcept {
        head.store(0, std::memory_order_relaxed);
        tail.store(0, std::memory_order_relaxed);
    }

    uint32_t pending() const noexcept {
        return tail.load(std::memory_order_acquire) - head.load(std::memory_order_acquire);
    }
};

static_assert(sizeof(SharedProg) == kCacheLine, "progress words share one line");

struct JobSlot {
    uint64_t user{0};
    uint64_t arg{0};
    uint32_t op{0};
    uint32_t len{0};
    uint32_t flags{0};
    uint32_t idx{0};
};

static_assert(sizeof(JobSlot) == 32, "job slot stays 32 bytes");

struct DoneSlot {
    uint64_t user{0};
    int64_t res{0};
    uint32_t flags{0};
    uint32_t idx{0};
};

static_assert(sizeof(DoneSlot) == 24, "completion slot stays 24 bytes");

// Submission ring. The producer claims an index, fills the slot in place, and
// publishes the tail once per batch. The consumer copies a slot forward and
// advances the head; entries stay in claim order.
class SubRing {
public:
    SubRing(JobSlot* slots, uint32_t entries, SharedProg* prog) noexcept
        : slots_(slots), entries_(entries), mask_(entries - 1u), prog_(prog) {}

    static bool ok(uint32_t entries) noexcept {
        return entries >= 2 && entries <= 8192 && (entries & (entries - 1u)) == 0;
    }

    JobSlot* at(uint32_t idx) noexcept {
        if (!slots_ || idx == kRingNone) return nullptr;
        return &slots_[idx & mask_];
    }

    // Reserves the next index, or kRingNone when the ring is full.
    PITLANE_HOT uint32_t claim() noexcept {
        if (!slots_ || !prog_ || !ok(entries_)) return kRingNone;
        const uint32_t head = prog_->head.load(std::memory_order_acquire);
        if (local_tail_ - head >= entries_) return kRingNone;
        const uint32_t idx = local_tail_++;
        ++pending_;
        return idx;
    }

    bool note_filled(uint32_t idx, uint32_t len) noexcept {
        JobSlot* slot = at(idx);
        if (!slot) return false;
        slot->len = len;
        slot->idx = idx;
        return true;
    }

    bool publish() noexcept {
        if (!prog_ || pending_ == 0) return false;
        prog_->tail.store(local_tail_, std::memory_order_release);
        pending_ = 0;
        return true;
    }

    uint32_t space() const noexcept {
        if (!prog_) return 0;
        const uint32_t head = prog_->head.load(std::memory_order_acquire);
        const uint32_t used = local_tail_ - head;
        return used < entries_ ? entries_ - used : 0;
    }

    // Consumer side: copies the oldest claimed slot and advances the head.
    PITLANE_HOT bool take(JobSlot& out) noexcept {
        if (!slots_ || !prog_ || !ok(entries_)) return false;
        const uint32_t head = prog_->head.load(std::memory_order_relaxed);
        const uint32_t tail = prog_->tail.load(std::memory_order_acquire);
        if (head == tail) return false;
        out = slots_[head & mask_];
        prog_->head.store(head + 1u, std::memory_order_release);
        return true;
    }

    uint32_t tail() const noexcept { return local_tail_; }
    uint32_t head() const noexcept { return prog_ ? prog_->head.load(std::memory_order_acquire) : 0; }

private:
    JobSlot* slots_;
    uint32_t entries_;
    uint32_t mask_;
    SharedProg* prog_;
    uint32_t local_tail_{0};
    uint32_t pending_{0};
};

// Completion ring. The producer reserves, writes, and publishes completions;
// the consumer harvests them in order. A short output buffer leaves the rest
// for the next call.
class FinRing {
public:
    FinRing(DoneSlot* slots, uint32_t entries, SharedProg* prog) noexcept
        : slots_(slots), entries_(entries), mask_(entries - 1u), prog_(prog) {}

    DoneSlot* at(uint32_t idx) noexcept {
        if (!slots_ || idx == kRingNone) return nullptr;
        return &slots_[idx & mask_];
    }

    PITLANE_HOT uint32_t reserve() noexcept {
        if (!slots_ || !prog_ || !SubRing::ok(entries_)) return kRingNone;
        const uint32_t head = prog_->head.load(std::memory_order_acquire);
        if (local_tail_ - head >= entries_) return kRingNone;
        const uint32_t idx = local_tail_++;
        ++pending_;
        return idx;
    }

    bool push(const DoneSlot& done) noexcept {
        const uint32_t idx = reserve();
        if (idx == kRingNone) return false;
        DoneSlot& slot = slots_[idx & mask_];
        slot = done;
        slot.idx = idx;
        return publish();
    }

    bool publish() noexcept {
        if (!prog_ || pending_ == 0) return false;
        prog_->tail.store(local_tail_, std::memory_order_release);
        pending_ = 0;
        return true;
    }

    // Returns the number copied, or -1 on a bad argument.
    PITLANE_HOT int harvest(DoneSlot* out, uint32_t cap) noexcept {
        if (!slots_ || !prog_ || !out || cap == 0 || !SubRing::ok(entries_)) return -1;
        uint32_t head = prog_->head.load(std::memory_order_relaxed);
        const uint32_t tail = prog_->tail.load(std::memory_order_acquire);
        int n = 0;
        while (head != tail && static_cast<uint32_t>(n) < cap) {
            out[n] = slots_[head & mask_];
            ++head;
            ++n;
        }
        prog_->head.store(head, std::memory_order_release);
        return n;
    }

    uint32_t pending() const noexcept {
        if (!prog_) return 0;
        return prog_->tail.load(std::memory_order_acquire) - prog_->head.load(std::memory_order_acquire);
    }

    uint32_t tail() const noexcept { return local_tail_; }

private:
    DoneSlot* slots_;
    uint32_t entries_;
    uint32_t mask_;
    SharedProg* prog_;
    uint32_t local_tail_{0};
    uint32_t pending_{0};
};

}  // namespace pitlane
