#pragma once

// Product unit NAV, share-class units, and custody fee differences.
//
// Unit NAV starts from the previous net asset value, adds today's PnL and the
// PnL of any holiday between two sessions, adjusts for a share movement at the
// previous unit NAV, and divides by the latest share count. The cumulative
// unit NAV adds the custody-reported gap so a distribution does not break the
// series. A and B classes share the same asset pool but carry their own share
// count, previous unit NAV, and custody gap.
//
// Custody, management, and sales fees are taken from the daily difference of
// the custodian's accrued payable, so a falling accrual books the reversal in
// full. Value-added tax is only taken on the first non-zero day of a month,
// and the estimated tax follows the same day-over-day difference. A year carry
// rewrites open cost to the carry-day settlement and close prices unless the
// lot was settled immediately in a different currency.

#include "pitlane/clear/fx.hpp"

#include <cstdint>
#include <cstring>

namespace pitlane {

inline constexpr int kFundMaxClasses = 4;

struct FundSnapshot {
    int64_t pre_nav{0};          // previous net asset value, base money
    int64_t today_pnl{0};        // base money
    int64_t holiday_pnl{0};      // base money
    int64_t share_t{0};          // latest shares
    int64_t share_y{0};          // previous shares
    int64_t pre_unit_ppm{kFxPpm};
    int64_t custody_gap_ppm{0};  // cumulative minus unit, from custody
};

struct FundUnit {
    int64_t unit_ppm{0};
    int64_t accu_ppm{0};
    int64_t share_adj{0};
};

// Unit NAV from an explicit subscription/redemption asset change. The share
// movement is already priced, which is what the A/B correction below produces.
inline FundUnit fund_unit_flow(int64_t pre_nav, int64_t today_pnl, int64_t holiday_pnl,
                               int64_t share_diff, int64_t share_t, int64_t custody_gap_ppm) noexcept {
    FundUnit out{};
    if (share_t <= 0) return out;
    out.share_adj = share_diff;
    const int64_t nav = fx_detail::sat_add(
        fx_detail::sat_add(pre_nav, today_pnl), fx_detail::sat_add(holiday_pnl, share_diff));
    out.unit_ppm = fx_detail::mul_div(nav, kFxPpm, share_t);
    out.accu_ppm = fx_detail::sat_add(out.unit_ppm, custody_gap_ppm);
    return out;
}

inline FundUnit fund_unit(const FundSnapshot& f) noexcept {
    if (f.share_t <= 0) return FundUnit{};
    const int64_t share_diff = fx_detail::mul_div(f.share_t - f.share_y, f.pre_unit_ppm, kFxPpm);
    return fund_unit_flow(f.pre_nav, f.today_pnl, f.holiday_pnl, share_diff, f.share_t, f.custody_gap_ppm);
}

// One share class. The asset pool is shared; `claim_ppm` is the class's claim
// on the pool and `shares` is its own share count.
struct FundClass {
    char code[8]{};
    int64_t claim_ppm{kFxPpm};
    int64_t shares{0};
    int64_t pre_unit_ppm{kFxPpm};
    int64_t custody_gap_ppm{0};
};

struct FundClassUnit {
    int64_t unit_ppm{0};
    int64_t accu_ppm{0};
};

// Unit NAV for one class of a pool worth `pool_nav` base money.
inline FundClassUnit fund_class_unit(int64_t pool_nav, const FundClass& c) noexcept {
    FundClassUnit out{};
    if (c.shares <= 0 || pool_nav <= 0) return out;
    const int64_t class_nav = fx_detail::mul_div(pool_nav, c.claim_ppm, kFxPpm);
    out.unit_ppm = fx_detail::mul_div(class_nav, kFxPpm, c.shares);
    out.accu_ppm = fx_detail::sat_add(out.unit_ppm, c.custody_gap_ppm);
    return out;
}

// One class's share movement, priced at its own previous unit NAV. A class
// without a previous unit NAV falls back to the parent's previous unit NAV.
struct FundAbShare {
    int64_t pre_share{0};
    int64_t pre_unit_ppm{0};
    int64_t share{0};
};

inline int64_t fund_ab_leg(const FundAbShare& c, int64_t fallback_unit_ppm) noexcept {
    const int64_t d = c.share - c.pre_share;
    if (d == 0) return 0;
    const int64_t unit = c.pre_unit_ppm > 0 ? c.pre_unit_ppm : fallback_unit_ppm;
    if (unit <= 0) return 0;
    return fx_detail::mul_div(d, unit, kFxPpm);
}

// Exact subscription asset change from the A and B legs. The caller replaces
// the parent's share_diff with this when the classes priced the movement.
inline int64_t fund_ab_share_diff(const FundAbShare& a, const FundAbShare& b,
                                  int64_t fallback_unit_ppm) noexcept {
    return fx_detail::sat_add(fund_ab_leg(a, fallback_unit_ppm), fund_ab_leg(b, fallback_unit_ppm));
}

struct CustodySnap {
    int64_t custody{0};
    int64_t manager{0};
    int64_t sales{0};
    int64_t tax{0};
    int64_t tax_est{0};
};

struct CustodyFees {
    int64_t fee{0};  // negative: a product expense
    int64_t tax{0};  // negative: a product expense
};

inline bool custody_near0(int64_t v) noexcept { return v > -1 && v < 1; }

// A falling accrued payable books the full negative today; otherwise the day
// delta is booked.
inline int64_t custody_fee_delta(int64_t today, int64_t yesterday) noexcept {
    if (today < yesterday) return -today;
    return -(today - yesterday);
}

inline CustodyFees custody_fees(const CustodySnap& t, const CustodySnap& y) noexcept {
    CustodyFees out{};
    out.fee = fx_detail::sat_add(custody_fee_delta(t.custody, y.custody),
                                 fx_detail::sat_add(custody_fee_delta(t.manager, y.manager),
                                                    custody_fee_delta(t.sales, y.sales)));
    const int64_t tax_month = (!custody_near0(t.tax) && custody_near0(y.tax)) ? t.tax : 0;
    out.tax = -fx_detail::sat_add(t.tax_est - y.tax_est, tax_month);
    return out;
}

// ---- display, history, and report metrics ------------------------------

// Aligns a clearing NAV to a custody print. The ratio of clearing NAV on the
// last common date to the new clearing NAV is applied to the custody value, so
// a late custody file does not freeze the displayed series.
inline int64_t fund_nav_align(int64_t clear_nv, int64_t align_clear_nv, int64_t align_custody_nv) noexcept {
    if (clear_nv <= 0 || align_clear_nv <= 0 || align_custody_nv <= 0) return clear_nv;
    return fx_detail::mul_div(clear_nv, align_custody_nv, align_clear_nv);
}

struct FundNavDay {
    int64_t date{0};
    int64_t unit_ppm{0};
    int64_t accu_ppm{0};
    int64_t share{0};
    int64_t net_asset{0};
};

// A product with no valuation row still gets a continuous date by copying the
// previous day.
inline FundNavDay fund_backfill(const FundNavDay& prev, int64_t date) noexcept {
    FundNavDay out = prev;
    out.date = date;
    return out;
}

// Highest cumulative NAV after custody lags. `clear_accu` is the clearing
// series from the last custody date onward; its first point is the alignment
// point. Returns the larger of the custody maximum and the extrapolated path.
inline int64_t fund_extrapolate_max(int64_t custody_last, int64_t custody_max, const int64_t* clear_accu,
                                    int n) noexcept {
    int64_t high = custody_max > custody_last ? custody_max : custody_last;
    if (!clear_accu || n <= 0 || custody_last <= 0) return high;
    int64_t cur = custody_last;
    for (int i = 1; i < n; ++i) {
        if (clear_accu[i - 1] <= 0) continue;
        cur = fx_detail::mul_div(cur, clear_accu[i], clear_accu[i - 1]);
        if (cur > high) high = cur;
    }
    return high;
}

// Drawdown from a high-water cumulative NAV, in ppm, floored at zero.
inline int64_t fund_drawdown_ppm(int64_t accu_ppm, int64_t high_ppm) noexcept {
    if (high_ppm <= 0 || accu_ppm >= high_ppm) return 0;
    return fx_detail::mul_div(high_ppm - accu_ppm, kFxPpm, high_ppm);
}

// Year-to-date return against last year's final cumulative NAV. Falls back to
// the cumulative NAV minus one when no prior year exists.
inline int64_t fund_ytd_ppm(int64_t accu_ppm, int64_t last_year_end_ppm) noexcept {
    if (last_year_end_ppm > 0) return fx_detail::mul_div(accu_ppm - last_year_end_ppm, kFxPpm, last_year_end_ppm);
    return accu_ppm - kFxPpm;
}

// Distance to a warning or stop line: negative means below the line.
inline int64_t fund_line_ppm(int64_t unit_ppm, int64_t line_ppm) noexcept {
    if (line_ppm <= 0) return 0;
    return fx_detail::mul_div(unit_ppm - line_ppm, kFxPpm, line_ppm);
}

// Margin interest is a negative expense. With a previous accrual only the day
// delta is booked; without one the whole accrual is booked.
inline int64_t margin_interest_delta(int64_t today, int64_t yesterday, bool has_yesterday) noexcept {
    return has_yesterday ? -(today - yesterday) : -today;
}

// Custody share wins when the record is not manually fixed.
inline int64_t fund_share_sync(int64_t clear_share, int64_t custody_share, bool fixed) noexcept {
    if (fixed) return clear_share;
    return custody_share > 0 ? custody_share : clear_share;
}

// ---- year carry ---------------------------------------------------------

struct CarryLot {
    int64_t open_settle{0};
    int64_t open_close{0};
    bool settle_now{false};
    char settle_ccy[8]{};
    char base_ccy[8]{};
};

inline bool carry_keeps_cost(const CarryLot& lot) noexcept {
    return lot.settle_now && std::strcmp(lot.settle_ccy, lot.base_ccy) != 0;
}

// Rewrites open cost to the carry-day marks. Returns false when the lot keeps
// its original cost.
inline bool year_carry(CarryLot& lot, int64_t settle_px, int64_t close_px) noexcept {
    if (carry_keeps_cost(lot)) return false;
    lot.open_settle = settle_px;
    lot.open_close = close_px;
    return true;
}

}  // namespace pitlane
