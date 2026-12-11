#pragma once

// Four fixed windows, updated in place. Each step is a handful of integer
// multiplies: no heap, no scan of the window, no floating point.
// blend is the average of the one-step return and the book imbalance.
// gap is the last trade minus the mid. Both are smoothed toward the new
// sample by dt/window, and a gap longer than the window snaps to the sample.

#include "pitlane/util/hint.hpp"
#include "pitlane/util/numeric.hpp"

#include <cstdint>

namespace pitlane {

inline constexpr int kSpanN = 4;
inline constexpr int64_t kSpanUs[kSpanN] = {30000000, 60000000, 120000000, 300000000};

struct SpanKeep {
    int64_t sample_us{0};
    int64_t computed_us{0};
    int64_t last_us{0};
    int64_t last_mid{0};
    int64_t blend[kSpanN]{};
    int64_t gap[kSpanN]{};
    uint8_t seen{0};
    uint8_t pad[7]{};
};

struct SpanRow {
    int64_t sample_us{0};
    int64_t computed_us{0};
    int64_t blend[kSpanN]{};
    int64_t gap[kSpanN]{};
};

PITLANE_HOT inline int64_t span_ratio(int64_t num, int64_t den) noexcept {
    if (den <= 0 || num == 0) return 0;
    if (num == INT64_MIN) return 0;
    const bool neg = num < 0;
    const uint64_t mag = static_cast<uint64_t>(neg ? -num : num);
    const Wide prod = mul_wide(mag, 1000000ull);
    uint64_t q = 0;
    if (!div_wide(prod, static_cast<uint64_t>(den), q)) return 0;
    if (q > static_cast<uint64_t>(INT64_MAX)) return 0;
    const int64_t out = static_cast<int64_t>(q);
    return neg ? -out : out;
}

PITLANE_HOT inline int64_t span_step(int64_t slot, int64_t sample, int64_t dt, int64_t horizon) noexcept {
    if (horizon <= 0) return slot;
    if (dt <= 0) return slot;
    if (dt >= horizon) return sample;
    const int64_t diff = sample - slot;
    if (diff == 0 || diff == INT64_MIN) return slot;
    const bool neg = diff < 0;
    const uint64_t mag = static_cast<uint64_t>(neg ? -diff : diff);
    const Wide prod = mul_wide(mag, static_cast<uint64_t>(dt));
    uint64_t q = 0;
    if (!div_wide(prod, static_cast<uint64_t>(horizon), q)) return sample;
    if (q > static_cast<uint64_t>(INT64_MAX)) return sample;
    const int64_t step = static_cast<int64_t>(q);
    return slot + (neg ? -step : step);
}

// One quote. The first call only remembers the mid. Later calls smooth four windows.
PITLANE_HOT inline bool span_poke(SpanKeep& k, int64_t bid, int64_t ask, int64_t bid_qty, int64_t ask_qty,
                                  int64_t last, int64_t now_us) noexcept {
    if (now_us < 0) return false;
    int64_t mid = 0;
    if (bid > 0 && ask >= bid) mid = (bid + ask) / 2;
    else if (last > 0) mid = last;
    if (mid <= 0) return false;
    if (!k.seen) {
        k.seen = 1;
        k.last_us = now_us;
        k.last_mid = mid;
        k.sample_us = now_us;
        k.computed_us = now_us;
        return true;
    }
    int64_t dt = now_us - k.last_us;
    if (dt < 0) dt = 0;
    const int64_t ret = k.last_mid > 0 ? span_ratio(mid - k.last_mid, k.last_mid) : 0;
    int64_t imb = 0;
    const int64_t qsum = bid_qty + ask_qty;
    if (qsum > 0) imb = span_ratio(bid_qty - ask_qty, qsum);
    const int64_t blend = ret / 2 + imb / 2;
    const bool have_last = last > 0;
    const int64_t gap = have_last ? span_ratio(last - mid, mid) : 0;
    for (int i = 0; i < kSpanN; ++i) {
        k.blend[i] = span_step(k.blend[i], blend, dt, kSpanUs[i]);
        if (have_last) k.gap[i] = span_step(k.gap[i], gap, dt, kSpanUs[i]);
    }
    k.last_us = now_us;
    k.last_mid = mid;
    k.sample_us = now_us;
    k.computed_us = now_us;
    return true;
}

inline SpanRow span_row(const SpanKeep& k) noexcept {
    SpanRow row{};
    row.sample_us = k.sample_us;
    row.computed_us = k.computed_us;
    for (int i = 0; i < kSpanN; ++i) {
        row.blend[i] = k.blend[i];
        row.gap[i] = k.gap[i];
    }
    return row;
}

}  // namespace pitlane
