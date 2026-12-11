#pragma once

#include <atomic>
#include <cstdint>
#include <type_traits>

namespace pitlane {

// Single-writer, many-reader broadcast ring with no backpressure.
//
// The writer publishes an absolute sequence number into the slot it just wrote.
// Each reader keeps a private cursor and only compares it with that number, so
// readers never write shared memory: a slow, stalled, or dead reader costs the
// writer nothing and cannot hold back another reader. When a reader falls more
// than Cap messages behind, the writer recycles slots under it; the per-slot
// seqlock detects that race and the reader skips to the newest message instead
// of copying a torn body.
//
// This is the fan-out lane for market data and execution-report mirrors, where
// dropping stale messages under overload is preferable to stalling the writer.
// Order intents use FanRing instead: they must not be lost and need backpressure.
//
// Layout: each slot owns one cache line, and the writer's tail sits on its own
// line. A reader's copy therefore never pulls the writer's hot line to shared.
template <class T, uint32_t Cap>
class BroadcastRing {
public:
    static_assert((Cap & (Cap - 1u)) == 0u, "Cap must be a power of two");
    static_assert(std::is_trivially_copyable<T>::value, "slot body must be trivially copyable");

    // A reader's only state. Start one at reader() before the first publish you
    // want to observe; a late attach begins at the current tail.
    struct Reader {
        uint64_t next{1};
    };

    // Position after the newest published message. Attach here to skip history.
    Reader reader() const noexcept {
        return Reader{write_.load(std::memory_order_relaxed) + 1u};
    }

    // Startup only. cap is a power of two in [2, Cap]. Fails after the first publish.
    // The mask sits on its own line so readers do not share the writer's tail line.
    bool tune(uint32_t cap) noexcept {
        if (cap < 2u || cap > Cap || (cap & (cap - 1u)) != 0u) return false;
        if (write_.load(std::memory_order_relaxed) != 0) return false;
        mask_ = cap - 1u;
        return true;
    }

    uint32_t capacity() const noexcept { return mask_ + 1u; }

    // Single writer only. Never fails; recycles the slot once Cap newer messages
    // have been published.
    void publish(const T& item) noexcept {
        publish_with([&](T& body) noexcept { body = item; });
    }

    // Writes the slot in place. A large snapshot must not be built on the stack
    // and then copied again into the ring.
    template <class Fn>
    void publish_with(Fn&& fill) noexcept {
        const uint64_t idx = write_.load(std::memory_order_relaxed) + 1u;
        Slot& s = slots_[idx & mask_];
        // Odd sequence marks "being written"; the reader's matching re-check
        // turns a concurrent overwrite into a retry or a skip.
        s.seq.store(idx * 2u - 1u, std::memory_order_relaxed);
        fill(s.body);
        s.seq.store(idx * 2u, std::memory_order_release);
        write_.store(idx, std::memory_order_relaxed);
    }

    // Copies the next message. Returns false when idle or when the writer
    // lapped this reader (the stale slot is skipped, cursor jumps to the tail).
    bool read(Reader& r, T& out) const noexcept {
        const Slot& s = slots_[r.next & mask_];
        // A racing overwrite is rare, so retry a couple of times before giving
        // up and jumping forward instead of copying a half-written body.
        for (int tries = 0; tries < 4; ++tries) {
            const uint64_t seq = s.seq.load(std::memory_order_acquire);
            if ((seq & 1u) != 0u) continue;  // writer in progress
            const uint64_t idx = seq >> 1;
            if (static_cast<int64_t>(idx - r.next) < 0) return false;  // nothing new
            out = s.body;
            if (s.seq.load(std::memory_order_acquire) == seq) {
                r.next = idx + 1u;
                return true;
            }
        }
        // The writer kept lapping this slot; jump past everything observed.
        r.next = (s.seq.load(std::memory_order_acquire) >> 1) + 1u;
        return false;
    }

    // Absolute index of the newest published message (0 when none).
    uint64_t written() const noexcept { return write_.load(std::memory_order_relaxed); }

private:
    struct alignas(64) Slot {
        std::atomic<uint64_t> seq{0};  // 2*idx stable, 2*idx-1 while writing
        T body{};
    };

    Slot slots_[Cap];
    // Immutable after tune. Kept off the writer's tail line.
    alignas(64) uint32_t mask_{Cap - 1u};
    alignas(64) std::atomic<uint64_t> write_{0};
};

}  // namespace pitlane
