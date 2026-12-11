#pragma once

// Three-tier currency conversion and unsettled-PnL settlement.
//
// A position carries three currencies. Local is the currency the instrument
// trades in, settlement is the currency its PnL is booked in, and base is the
// currency the fund reports in. Market value and open cost travel through the
// local-to-settlement quote first and the settlement-to-base quote second.
// Realised PnL and fees that have not been settled yet travel through the
// unsettled quote until a settlement fill moves them across.
//
// All rates are ppm of base units per one unit. Prices are 1e-4 fixed point,
// quantities and amounts are whole units, and the helpers saturate instead of
// wrapping. The settlement allocator writes into a caller array, so it neither
// allocates nor copies.

#include "pitlane/util/numeric.hpp"

#include <cstdint>

namespace pitlane {

inline constexpr int64_t kFxPpm = 1000000;
inline constexpr int64_t kFxPxScale = 10000;
inline constexpr int kFxSettleMax = 128;

struct FxLadder {
    int64_t local_to_settle{kFxPpm};
    int64_t settle_to_base{kFxPpm};
    int64_t unsettle_to_base{kFxPpm};
};

namespace fx_detail {

inline int64_t sat_add(int64_t a, int64_t b) noexcept {
    if (b > 0 && a > INT64_MAX - b) return INT64_MAX;
    if (b < 0 && a < INT64_MIN - b) return INT64_MIN;
    return a + b;
}

inline int64_t sat_mul(int64_t a, int64_t b) noexcept {
    if (a == 0 || b == 0) return 0;
    const bool neg = (a < 0) != (b < 0);
    const uint64_t ua = a < 0 ? static_cast<uint64_t>(-(a + 1)) + 1u : static_cast<uint64_t>(a);
    const uint64_t ub = b < 0 ? static_cast<uint64_t>(-(b + 1)) + 1u : static_cast<uint64_t>(b);
    if (ua > static_cast<uint64_t>(INT64_MAX) / ub) return neg ? INT64_MIN : INT64_MAX;
    const int64_t p = static_cast<int64_t>(ua * ub);
    return neg ? -p : p;
}

inline int64_t mul_div(int64_t a, int64_t b, int64_t c) noexcept {
    if (c == 0) return 0;
    const bool neg = ((a < 0) != (b < 0)) != (c < 0);
    const uint64_t ua = a < 0 ? static_cast<uint64_t>(-(a + 1)) + 1u : static_cast<uint64_t>(a);
    const uint64_t ub = b < 0 ? static_cast<uint64_t>(-(b + 1)) + 1u : static_cast<uint64_t>(b);
    const uint64_t uc = c < 0 ? static_cast<uint64_t>(-(c + 1)) + 1u : static_cast<uint64_t>(c);
    const Wide w = mul_wide(ua, ub);
    uint64_t q = 0;
    if (!div_wide(w, uc, q)) return neg ? INT64_MIN : INT64_MAX;
    if (q > static_cast<uint64_t>(INT64_MAX)) return neg ? INT64_MIN : INT64_MAX;
    const int64_t v = static_cast<int64_t>(q);
    return neg ? -v : v;
}

inline int64_t abs64(int64_t v) noexcept {
    return v == INT64_MIN ? INT64_MAX : (v < 0 ? -v : v);
}

}  // namespace fx_detail

// Converts an amount through one ppm rate.
inline int64_t fx_convert(int64_t amount, int64_t rate_ppm) noexcept {
    return fx_detail::mul_div(amount, rate_ppm, kFxPpm);
}

// Local -> settlement -> base.
inline int64_t fx_to_base(int64_t amount_local, const FxLadder& fx) noexcept {
    return fx_convert(fx_convert(amount_local, fx.local_to_settle), fx.settle_to_base);
}

// Local -> base without the settlement leg, used for unrealised/unsettled items.
inline int64_t fx_unsettled_to_base(int64_t amount_local, const FxLadder& fx) noexcept {
    return fx_convert(amount_local, fx.unsettle_to_base);
}

// Mark-to-market of a quantity at a local mark against a settlement-basis cost.
// The result is in base currency and keeps the sign of the position.
inline int64_t fx_mtm(int64_t qty, int64_t mark_local, int64_t avg_settle, const FxLadder& fx,
                      int64_t mult = 1) noexcept {
    if (qty == 0 || mult <= 0) return 0;
    const int64_t delta = mark_local - avg_settle;
    const int64_t local = fx_detail::mul_div(fx_detail::sat_mul(qty, mult), delta, kFxPxScale);
    return fx_to_base(local, fx);
}

// Close-basis mark-to-market: same ladder, but the cost is the close-basis cost.
inline int64_t fx_mtm_close(int64_t qty, int64_t mark_local, int64_t avg_close, const FxLadder& fx,
                            int64_t mult = 1) noexcept {
    return fx_mtm(qty, mark_local, avg_close, fx, mult);
}

// One unrealised-PnL slice waiting to be settled. `local_pnl` is signed and in
// local currency; the allocator only moves it, never changes its sign.
struct UnsettledLot {
    int64_t local_pnl{0};
    int64_t tag{0};
};

enum FxSettleCode : uint8_t {
    kFxSettleOk = 0,
    kFxSettleEmpty = 1,
    kFxSettleSign = 2,
    kFxSettleTooLarge = 3,
    kFxSettleRate = 4,
    kFxSettleCapacity = 5,
};

struct FxSettleOut {
    uint8_t code{kFxSettleEmpty};
    int64_t moved_local{0};
    int64_t moved_base{0};
    int32_t slices{0};
};

// Moves `want_local` of unsettled PnL across at `settle_rate_ppm`. The request
// must have the same sign as the net unsettled PnL and must not exceed its
// absolute value. Slices are consumed largest first, which matches the day-end
// account convention. On failure nothing is changed.
inline FxSettleOut fx_settle(UnsettledLot* lots, int n, int64_t want_local,
                             int64_t settle_rate_ppm) noexcept {
    FxSettleOut out{};
    if (!lots || n <= 0 || n > kFxSettleMax) {
        out.code = n > kFxSettleMax ? kFxSettleCapacity : kFxSettleEmpty;
        return out;
    }
    if (settle_rate_ppm <= 0) {
        out.code = kFxSettleRate;
        return out;
    }
    int64_t net = 0;
    for (int i = 0; i < n; ++i) net = fx_detail::sat_add(net, lots[i].local_pnl);
    if (net == 0 || want_local == 0) {
        out.code = kFxSettleEmpty;
        return out;
    }
    if ((want_local < 0) != (net < 0)) {
        out.code = kFxSettleSign;
        return out;
    }
    if (fx_detail::abs64(want_local) > fx_detail::abs64(net)) {
        out.code = kFxSettleTooLarge;
        return out;
    }

    uint8_t done[kFxSettleMax] = {};
    int64_t left = want_local;
    for (;;) {
        int pick = -1;
        int64_t pick_abs = -1;
        for (int i = 0; i < n; ++i) {
            if (done[i] || lots[i].local_pnl == 0) continue;
            const int64_t a = fx_detail::abs64(lots[i].local_pnl);
            if (a > pick_abs) {
                pick_abs = a;
                pick = i;
            }
        }
        if (pick < 0 || left == 0) break;
        const int64_t take =
            fx_detail::abs64(left) < pick_abs ? left : lots[pick].local_pnl;
        lots[pick].local_pnl -= take;
        left -= take;
        out.moved_local = fx_detail::sat_add(out.moved_local, take);
        out.moved_base = fx_detail::sat_add(out.moved_base, fx_convert(take, settle_rate_ppm));
        ++out.slices;
        done[pick] = 1;
    }
    out.code = left == 0 ? kFxSettleOk : kFxSettleTooLarge;
    return out;
}

}  // namespace pitlane
