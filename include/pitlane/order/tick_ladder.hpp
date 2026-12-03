#pragma once

#include <cstdint>
#include <cstddef>
#include <type_traits>

namespace pitlane {

// Wide intermediate for exact tick arithmetic. The extension is deliberate:
// every supported toolchain (GCC/Clang on x86-64) provides it, and it keeps
// 64-bit price arithmetic free of overflow wraparound.
__extension__ typedef __int128 tick_i128;

// Tiered integer tick ladder. Each band owns a step from its `lo` (inclusive)
// up to the next band's `lo`. Prices are integers in the caller's own scale;
// the ladder only does exact integer rounding, so it never touches floating
// point on the order path.
//
// Bands must be ascending by `lo` with a positive step. An empty ladder uses
// one implied band {INT64_MIN, 1}, so floor/ceil/move still work.

struct TickBand {
    int64_t lo{0};
    int64_t step{1};
};

class TickLadder {
public:
    static constexpr int kMaxBands = 8;

    TickLadder() = default;

    static TickLadder unit() noexcept {
        TickLadder t;
        t.n_ = 1;
        t.bands_[0] = TickBand{INT64_MIN, 1};
        return t;
    }

    // Replaces the ladder. Returns false and leaves the ladder unchanged when
    // the bands are not strictly ascending, a step is not positive, or n is
    // outside 1..kMaxBands.
    bool set(const TickBand* bands, int n) noexcept {
        if (!bands || n < 1 || n > kMaxBands) return false;
        for (int i = 0; i < n; ++i) {
            if (bands[i].step <= 0) return false;
            if (i > 0 && bands[i].lo <= bands[i - 1].lo) return false;
        }
        for (int i = 0; i < n; ++i) bands_[i] = bands[i];
        n_ = n;
        return true;
    }

    int bands() const noexcept { return n_; }
    const TickBand& band(int i) const noexcept { return bands_[i]; }

    int64_t step_at(int64_t px) const noexcept {
        if (n_ <= 0) return 1;
        int64_t step = bands_[0].step;
        for (int i = 0; i < n_; ++i) {
            if (px < bands_[i].lo) break;
            step = bands_[i].step;
        }
        return step;
    }

    // Rounds down to the band grid anchored at the band's `lo`.
    int64_t floor(int64_t px) const noexcept {
        if (n_ <= 0) return px;
        const int i = band_index(px);
        const int64_t lo = bands_[i].lo;
        const int64_t step = bands_[i].step;
        const tick_i128 d = static_cast<tick_i128>(px) - static_cast<tick_i128>(lo);
        tick_i128 q = d / static_cast<tick_i128>(step);
        const tick_i128 r = d % static_cast<tick_i128>(step);
        if (r != 0 && ((r < 0) != (step < 0))) --q;
        return narrow(static_cast<tick_i128>(lo) + q * static_cast<tick_i128>(step));
    }

    // Rounds up to the band grid anchored at the band's `lo`.
    int64_t ceil(int64_t px) const noexcept {
        if (n_ <= 0) return px;
        const int i = band_index(px);
        const int64_t lo = bands_[i].lo;
        const int64_t step = bands_[i].step;
        const tick_i128 d = static_cast<tick_i128>(px) - static_cast<tick_i128>(lo);
        tick_i128 q = d / static_cast<tick_i128>(step);
        const tick_i128 r = d % static_cast<tick_i128>(step);
        if (r != 0) {
            if ((r < 0) != (step < 0)) --q;
            ++q;
        }
        return narrow(static_cast<tick_i128>(lo) + q * static_cast<tick_i128>(step));
    }

    // Moves by whole ticks of the band that contains `px`, saturating on
    // overflow instead of wrapping.
    int64_t move(int64_t px, int64_t ticks) const noexcept {
        const tick_i128 v =
            static_cast<tick_i128>(px) + static_cast<tick_i128>(ticks) * static_cast<tick_i128>(step_at(px));
        return narrow(v);
    }

    static int64_t clamp(int64_t px, int64_t low, int64_t high) noexcept {
        if (low > high) return low;
        if (px < low) return low;
        if (px > high) return high;
        return px;
    }

private:
    int band_index(int64_t px) const noexcept {
        int idx = 0;
        for (int i = 0; i < n_; ++i) {
            if (px < bands_[i].lo) break;
            idx = i;
        }
        return idx;
    }

    static int64_t narrow(tick_i128 v) noexcept {
        if (v > static_cast<tick_i128>(INT64_MAX)) return INT64_MAX;
        if (v < static_cast<tick_i128>(INT64_MIN)) return INT64_MIN;
        return static_cast<int64_t>(v);
    }

    TickBand bands_[kMaxBands]{};
    int n_{0};
};

static_assert(std::is_trivially_copyable<TickLadder>::value, "TickLadder stays a flat table");

}  // namespace pitlane
