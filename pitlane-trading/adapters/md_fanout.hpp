#pragma once

// Market-data fanout: deliver one decoded snapshot/print to several sinks in a
// fixed order. A sink returning false means that frame is invalid for it
// (backpressure or not ready); only that sink's drop counter grows, other sinks
// are unaffected, and the hot path never blocks. Allocation-free and fixed-size.

#include "book_view.hpp"

#include <cstdint>

namespace pitlane {

struct FanStats {
    uint64_t snaps{0};
    uint64_t prints{0};
    uint64_t dropped{0};
    uint64_t errors{0};
};

class Fanout {
public:
    static constexpr int kSinks = 6;

    using SnapFn = bool (*)(void* user, const DepthSnap& s);
    using PrintFn = bool (*)(void* user, const PrintEvent& p);

    // Returns the sink index, or -1 when full.
    int add(void* user, SnapFn on_snap, PrintFn on_print) noexcept {
        if (n_ >= kSinks || !on_snap) return -1;
        sinks_[n_].user = user;
        sinks_[n_].on_snap = on_snap;
        sinks_[n_].on_print = on_print;
        stats_[n_] = FanStats{};
        return n_++;
    }

    // Publish one snapshot with prints reconstructed from it (prints may be
    // empty). Returns the number of sinks that accepted the frame.
    int publish(const DepthSnap& s, const PrintEvent* p, int nprints = 0) noexcept {
        int ok = 0;
        for (int i = 0; i < n_; ++i) {
            Sink& k = sinks_[i];
            ++stats_[i].snaps;
            if (!k.on_snap(k.user, s)) {
                ++stats_[i].dropped;
                continue;
            }
            bool good = true;
            for (int j = 0; j < nprints; ++j) {
                ++stats_[i].prints;
                if (k.on_print && !k.on_print(k.user, p[j])) {
                    ++stats_[i].dropped;
                    good = false;
                    break;
                }
            }
            if (good) ++ok;
        }
        return ok;
    }

    // Publish only prints, for venues that supplement trades without a new
    // snapshot.
    int publish_print(const PrintEvent& p) noexcept {
        int ok = 0;
        for (int i = 0; i < n_; ++i) {
            ++stats_[i].prints;
            if (sinks_[i].on_print && sinks_[i].on_print(sinks_[i].user, p)) {
                ++ok;
            } else {
                ++stats_[i].dropped;
            }
        }
        return ok;
    }

    int count() const noexcept { return n_; }
    const FanStats& stats(int i) const noexcept { return stats_[i]; }

private:
    struct Sink {
        void* user{nullptr};
        SnapFn on_snap{nullptr};
        PrintFn on_print{nullptr};
    };

    Sink sinks_[kSinks]{};
    FanStats stats_[kSinks]{};
    int n_{0};
};

} // namespace pitlane
