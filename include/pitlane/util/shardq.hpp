#pragma once

#include "pitlane/util/hint.hpp"

#include <atomic>
#include <cstdint>

// Keyed write shards. A writer maps a key to one shard and appends a delta;
// each shard keeps its own single-sequence order, so a hot account or symbol
// never contends with the others. The drain callback applies entries in push
// order per shard. A full shard fails the push and keeps the earlier entries.

namespace pitlane {

namespace shard_detail {

constexpr uint32_t log2_pow2(uint32_t value) noexcept {
    uint32_t bits = 0;
    while (value > 1) {
        value >>= 1;
        ++bits;
    }
    return bits;
}

}  // namespace shard_detail

// Shards must be a power of two. The multiply-xor spreads nearby keys.
template <uint32_t Shards>
PITLANE_INLINE uint32_t shard_of(uint64_t key) noexcept {
    static_assert(Shards >= 1 && Shards <= 1024 && (Shards & (Shards - 1u)) == 0,
                  "shards must be a power of two up to 1024");
    constexpr uint32_t kBits = shard_detail::log2_pow2(Shards);
    uint64_t mixed = key * 0x9E3779B97F4A7C15ull;
    mixed ^= mixed >> 33;
    if constexpr (kBits == 0) {
        (void)mixed;
        return 0;
    } else {
        return static_cast<uint32_t>(mixed >> (64 - kBits));
    }
}

struct ShardEntry {
    uint64_t key{0};
    int64_t delta{0};
};

// One producer and one drainer per shard. Depth is the per-shard capacity.
template <uint32_t Shards, uint32_t Depth>
class ShardQ {
public:
    static_assert(Shards >= 1 && (Shards & (Shards - 1u)) == 0, "shards must be a power of two");
    static_assert(Depth >= 2 && (Depth & (Depth - 1u)) == 0, "depth must be a power of two");
    static_assert(Shards <= 1024, "too many shards");

    static constexpr uint32_t kShards = Shards;
    static constexpr uint32_t kDepth = Depth;

    PITLANE_HOT bool push(uint64_t key, int64_t delta) noexcept {
        Shard& shard = shard_[shard_of<Shards>(key)];
        const uint32_t tail = shard.tail.load(std::memory_order_relaxed);
        const uint32_t head = shard.head.load(std::memory_order_acquire);
        if (tail - head >= Depth) return false;
        shard.slot[tail & (Depth - 1u)] = ShardEntry{key, delta};
        shard.tail.store(tail + 1u, std::memory_order_release);
        return true;
    }

    // Applies up to `max` entries from one shard in push order. Returns the
    // number applied, or -1 for an out-of-range shard.
    template <class Fn>
    PITLANE_HOT int drain(uint32_t shard_index, Fn&& fn, uint32_t max = Depth) noexcept {
        if (shard_index >= Shards) return -1;
        Shard& shard = shard_[shard_index];
        uint32_t head = shard.head.load(std::memory_order_relaxed);
        const uint32_t tail = shard.tail.load(std::memory_order_acquire);
        int n = 0;
        while (head != tail && static_cast<uint32_t>(n) < max) {
            fn(shard.slot[head & (Depth - 1u)]);
            ++head;
            ++n;
        }
        shard.head.store(head, std::memory_order_release);
        return n;
    }

    template <class Fn>
    int drain_all(Fn&& fn) noexcept {
        int total = 0;
        for (uint32_t i = 0; i < Shards; ++i) total += drain(i, fn);
        return total;
    }

    uint32_t pending(uint32_t shard_index) const noexcept {
        if (shard_index >= Shards) return 0;
        const Shard& shard = shard_[shard_index];
        return shard.tail.load(std::memory_order_acquire) - shard.head.load(std::memory_order_acquire);
    }

    uint32_t total_pending() const noexcept {
        uint32_t total = 0;
        for (uint32_t i = 0; i < Shards; ++i) total += pending(i);
        return total;
    }

    void reset() noexcept {
        for (uint32_t i = 0; i < Shards; ++i) {
            shard_[i].head.store(0, std::memory_order_relaxed);
            shard_[i].tail.store(0, std::memory_order_relaxed);
        }
    }

private:
    struct alignas(kCacheLine) Shard {
        std::atomic<uint32_t> head{0};
        std::atomic<uint32_t> tail{0};
        ShardEntry slot[Depth]{};
    };

    Shard shard_[Shards]{};
};

// One hot accumulator on its own line. `add` returns the new value so a caller
// can publish a watermark without a second read.
struct alignas(kCacheLine) ShardCell {
    std::atomic<int64_t> value{0};

    PITLANE_HOT int64_t add(int64_t delta) noexcept {
        return value.fetch_add(delta, std::memory_order_acq_rel) + delta;
    }

    int64_t get() const noexcept { return value.load(std::memory_order_acquire); }
    void set(int64_t v) noexcept { value.store(v, std::memory_order_release); }
};

inline int64_t shard_add(std::atomic<int64_t>& cell, int64_t delta) noexcept {
    return cell.fetch_add(delta, std::memory_order_acq_rel) + delta;
}

}  // namespace pitlane
