#pragma once

// Strategy following: target-position valuation and model-versus-live NAV.
//
// A following book does not re-match trades. It keeps the previous valuation
// anchor, the current target (quantity, weight, assigned price, or trade
// replay), and the fills seen since the anchor. Theoretical PnL has three
// routes: the ordinary anchor-times-mark route, the assigned route that splits
// holding, buy, and sell legs, and the replay route that reconstructs quantity
// and weighted-average cost from fills. With no fill on a replay day the
// position is marked as floating PnL.
//
// Scale modes mirror the desk convention: a fixed nominal, yesterday's long
// market value, gross long plus short market value, or fund shares times unit
// NAV. Daily NAV is one plus PnL over scale; the gap between the model NAV and
// the live clearing NAV is the tracking error. All tables are fixed and every
// step saturates.

#include "pitlane/clear/fx.hpp"

#include <cstdint>

namespace pitlane {

inline constexpr int64_t kFollowPpm = 1000000;
inline constexpr int64_t kFollowPxScale = 10000;
inline constexpr int kFollowMaxNames = 64;
inline constexpr int kFollowMaxFills = 256;

enum class FollowMode : uint8_t {
    Quantity = 0,
    Weight = 1,
    Assigned = 2,
    TradeReplay = 3,
};

enum class FollowScale : uint8_t {
    Fixed = 0,
    LongMv = 1,
    GrossMv = 2,
    FundShare = 3,
};

enum class FollowMark : uint8_t {
    Close = 0,
    Open = 1,
    PreClose = 2,
    Twap = 3,
    Vwap = 4,
};

struct FollowCfg {
    FollowMode mode{FollowMode::Quantity};
    FollowScale scale_mode{FollowScale::Fixed};
    int64_t fixed_scale{0};       // base currency units
    int64_t fund_shares{0};       // fund share count for FundShare
    int64_t unit_nav_ppm{kFollowPpm};
    int64_t trade_cost_ppm{0};    // per side, on traded amount
    int64_t stamp_ppm{0};         // sell side only
};

struct FollowTarget {
    uint32_t name{0};
    FollowMode mode{FollowMode::Quantity};
    int64_t qty{0};          // quantity or assigned quantity
    int64_t weight_ppm{0};   // weight mode
    int64_t px{0};           // assigned price or weight reference, 1e-4
    int64_t mult{1};
    uint8_t ccy{0};
};

struct FollowFill {
    uint32_t name{0};
    uint8_t side{0};  // 1 buy, 2 sell
    int64_t qty{0};
    int64_t px{0};
    int64_t fee{0};
};

struct FollowPos {
    uint32_t name{0};
    int64_t pre_qty{0};
    int64_t pre_cost{0};
    int64_t qty{0};
    int64_t cost{0};
    int64_t mult{1};
    int64_t buy_qty{0};
    int64_t buy_amount{0};
    int64_t sell_qty{0};
    int64_t sell_amount{0};
    int64_t fees{0};
    int64_t target_qty{0};
    bool has_fill{false};
    bool seen{false};
};

struct FollowPnl {
    int64_t local_pnl{0};
    int64_t base_pnl{0};
    int64_t rate_ppm{0};
    int64_t holding{0};
    int64_t buy{0};
    int64_t sell{0};
    int64_t cost{0};
    bool has_trade{false};
};

struct FollowPoint {
    int64_t us{0};
    int64_t live_nav_ppm{kFollowPpm};
    int64_t model_nav_ppm{kFollowPpm};
    int64_t scale{0};
};

struct FollowTrackOut {
    int points{0};
    int64_t first_us{0};
    int64_t last_us{0};
    int64_t live_return_ppm{0};
    int64_t model_return_ppm{0};
    int64_t gap_ppm{0};
    int64_t tracking_ppm{0};
    int64_t max_gap_ppm{0};
    int64_t scale{0};
};

namespace follow_detail {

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
    return fx_detail::mul_div(a, b, c);
}

inline int64_t div_round(int64_t num, int64_t den) noexcept {
    if (den == 0) return 0;
    const int64_t half = den / 2;
    return num >= 0 ? (num + half) / den : (num - half) / den;
}

inline int64_t abs64(int64_t v) noexcept {
    return v == INT64_MIN ? INT64_MAX : (v < 0 ? -v : v);
}

}  // namespace follow_detail

// Quantity implied by a weight target. `scale` is in base currency, `ref_px`
// and `t.px` are local 1e-4 prices, and `fx_ppm` is base per local unit.
inline int64_t follow_weight_qty(const FollowTarget& t, int64_t scale, int64_t ref_px, int64_t fx_ppm) noexcept {
    using namespace follow_detail;
    const int64_t px = t.px > 0 ? t.px : ref_px;
    if (scale <= 0 || t.weight_ppm <= 0 || px <= 0 || t.mult <= 0 || fx_ppm <= 0) return 0;
    const int64_t base_value = mul_div(scale, t.weight_ppm, kFollowPpm);
    const int64_t local_value = mul_div(base_value, kFollowPpm, fx_ppm);
    return div_round(mul_div(local_value, kFollowPxScale, px), t.mult);
}

inline int64_t follow_target_qty(const FollowTarget& t, int64_t scale, int64_t ref_px, int64_t fx_ppm) noexcept {
    if (t.mode == FollowMode::Weight) return follow_weight_qty(t, scale, ref_px, fx_ppm);
    return t.qty;
}

// Chooses the active scale. Falls back to the fixed scale when a dynamic input
// is not positive.
inline int64_t follow_scale_of(const FollowCfg& cfg, int64_t long_mv_base, int64_t gross_mv_base) noexcept {
    switch (cfg.scale_mode) {
        case FollowScale::LongMv:
            return long_mv_base > 0 ? long_mv_base : cfg.fixed_scale;
        case FollowScale::GrossMv:
            return gross_mv_base > 0 ? gross_mv_base : cfg.fixed_scale;
        case FollowScale::FundShare:
            return cfg.fund_shares > 0 && cfg.unit_nav_ppm > 0
                       ? follow_detail::mul_div(cfg.fund_shares, cfg.unit_nav_ppm, kFollowPpm)
                       : cfg.fixed_scale;
        default:
            return cfg.fixed_scale;
    }
}

inline int64_t follow_day_nav(int64_t pnl, int64_t scale) noexcept {
    if (scale == 0) return kFollowPpm;
    return follow_detail::sat_add(kFollowPpm, follow_detail::mul_div(pnl, kFollowPpm, scale));
}

// Fills a custody scale that lags the clearing book by adding the PnL of every
// day after the last custody print.
inline int64_t follow_fill_custody(int64_t last_custody, const int64_t* pnl_after, int n) noexcept {
    int64_t s = last_custody;
    if (!pnl_after) return s;
    for (int i = 0; i < n; ++i) s = follow_detail::sat_add(s, pnl_after[i]);
    return s;
}

// Trading contribution against overnight notional. All values are base
// currency and all rates are ppm.
struct FollowAttr {
    int64_t contrib_ppm{0};
    int64_t timing{0};
    int64_t timing_contrib_ppm{0};
};

inline FollowAttr follow_attr(int64_t hold_pnl, int64_t overnight_notional, int64_t day_ret_ppm,
                              int64_t capital) noexcept {
    using namespace follow_detail;
    FollowAttr a{};
    if (capital == 0) return a;
    a.timing = sat_add(hold_pnl, -mul_div(overnight_notional, day_ret_ppm, kFollowPpm));
    a.contrib_ppm = mul_div(hold_pnl, kFollowPpm, capital);
    a.timing_contrib_ppm = mul_div(a.timing, kFollowPpm, capital);
    return a;
}

class FollowBook {
public:
    void reset(const FollowCfg& cfg = FollowCfg{}) noexcept {
        cfg_ = cfg;
        n_pos_ = 0;
        n_targets_ = 0;
        for (int i = 0; i < kFollowMaxNames; ++i) {
            pos_[i] = FollowPos{};
            target_[i] = FollowTarget{};
        }
    }

    const FollowCfg& cfg() const noexcept { return cfg_; }
    void set_cfg(const FollowCfg& cfg) noexcept { cfg_ = cfg; }

    int size() const noexcept { return n_pos_; }
    const FollowPos* at(int i) const noexcept { return i >= 0 && i < n_pos_ ? &pos_[i] : nullptr; }

    FollowPos* find(uint32_t name) noexcept {
        const int i = index(name);
        return i < 0 ? nullptr : &pos_[i];
    }

    const FollowPos* find(uint32_t name) const noexcept {
        const int i = index(name);
        return i < 0 ? nullptr : &pos_[i];
    }

    // Seeds the previous valuation anchor and the replay position.
    bool set_prev(uint32_t name, int64_t qty, int64_t cost, int64_t mult = 1) noexcept {
        if (name == 0) return false;
        FollowPos* p = ensure(name);
        if (!p) return false;
        p->pre_qty = qty;
        p->pre_cost = cost;
        p->qty = qty;
        p->cost = cost;
        p->mult = mult > 0 ? mult : 1;
        return true;
    }

    bool set_target(const FollowTarget& t) noexcept {
        if (t.name == 0) return false;
        for (int i = 0; i < n_targets_; ++i) {
            if (target_[i].name == t.name) {
                target_[i] = t;
                return true;
            }
        }
        if (n_targets_ >= kFollowMaxNames) return false;
        if (!ensure(t.name)) return false;
        target_[n_targets_++] = t;
        return true;
    }

    const FollowTarget* target(uint32_t name) const noexcept {
        for (int i = 0; i < n_targets_; ++i) {
            if (target_[i].name == name) return &target_[i];
        }
        return nullptr;
    }

    // Resolves and records the current target quantity for one name.
    int64_t resolve_target(uint32_t name, int64_t scale, int64_t ref_px, int64_t fx_ppm) noexcept {
        const FollowTarget* t = target(name);
        FollowPos* p = find(name);
        if (!t || !p) return 0;
        p->target_qty = follow_target_qty(*t, scale, ref_px, fx_ppm);
        return p->target_qty;
    }

    // Applies a fill to the replay position. Selling more than the book holds
    // fails without changing state.
    bool apply_fill(const FollowFill& f) noexcept {
        if (f.name == 0 || f.qty <= 0 || f.px <= 0) return false;
        if (f.side != 1 && f.side != 2) return false;
        FollowPos* p = ensure(f.name);
        if (!p) return false;
        if (f.side == 2 && f.qty > p->qty) return false;
        p->has_fill = true;
        p->fees = follow_detail::sat_add(p->fees, f.fee);
        if (f.side == 1) {
            const int64_t add = follow_detail::sat_mul(f.px, f.qty);
            const int64_t total = follow_detail::sat_add(p->qty, f.qty);
            if (total > 0) {
                p->cost = follow_detail::sat_add(follow_detail::sat_mul(p->cost, p->qty), add) / total;
            }
            p->qty = total;
            p->buy_qty = follow_detail::sat_add(p->buy_qty, f.qty);
            p->buy_amount = follow_detail::sat_add(p->buy_amount, add);
        } else if (f.side == 2) {
            p->qty -= f.qty;
            if (p->qty == 0) p->cost = 0;
            p->sell_qty = follow_detail::sat_add(p->sell_qty, f.qty);
            p->sell_amount =
                follow_detail::sat_add(p->sell_amount, follow_detail::sat_mul(f.px, f.qty));
        }
        return true;
    }

    // Theoretical PnL for one name. `mark` is the valuation price (1e-4) and
    // `fx_ppm` converts local PnL to the base currency. `scale` is the active
    // nominal.
    FollowPnl pnl(uint32_t name, int64_t mark, int64_t fx_ppm, int64_t scale) const noexcept {
        using namespace follow_detail;
        FollowPnl out{};
        const FollowPos* p = find(name);
        if (!p || mark <= 0) return out;
        const int64_t mult = p->mult > 0 ? p->mult : 1;
        const FollowMode mode = cfg_.mode;
        const int64_t cost_ppm = cfg_.trade_cost_ppm;

        if (mode == FollowMode::TradeReplay) {
            out.has_trade = p->has_fill;
            const int64_t buy_qty = p->buy_qty;
            const int64_t sell_qty = p->sell_qty;
            const int64_t avg_buy = buy_qty > 0 ? p->buy_amount / buy_qty : 0;
            const int64_t avg_sell = sell_qty > 0 ? p->sell_amount / sell_qty : 0;
            if (!p->has_fill) {
                out.holding = follow_detail::mul_div(
                    follow_detail::sat_mul(mult, follow_detail::sat_mul(p->pre_qty, mark - p->pre_cost)), 1,
                    kFollowPxScale);
            } else {
                out.holding = follow_detail::mul_div(
                    follow_detail::sat_mul(mult, follow_detail::sat_mul(p->pre_qty - sell_qty, mark - p->pre_cost)),
                    1, kFollowPxScale);
                out.buy = follow_detail::mul_div(
                    follow_detail::sat_mul(mult, follow_detail::sat_mul(buy_qty, mark - avg_buy)), 1, kFollowPxScale);
                out.sell = follow_detail::mul_div(
                    follow_detail::sat_mul(mult, follow_detail::sat_mul(sell_qty, avg_sell - p->pre_cost)), 1,
                    kFollowPxScale);
                out.cost = follow_detail::sat_add(
                    p->fees,
                    follow_detail::sat_add(
                        follow_detail::mul_div(p->buy_amount, cost_ppm, kFollowPpm * kFollowPxScale),
                        follow_detail::mul_div(p->sell_amount, follow_detail::sat_add(cost_ppm, cfg_.stamp_ppm),
                                               kFollowPpm * kFollowPxScale)));
            }
            out.local_pnl = sat_add(sat_add(out.holding, out.buy), sat_add(out.sell, -out.cost));
        } else if (mode == FollowMode::Assigned) {
            out.has_trade = p->has_fill;
            const int64_t buy_qty = p->buy_qty;
            const int64_t sell_qty = p->sell_qty;
            const int64_t avg_buy = buy_qty > 0 ? p->buy_amount / buy_qty : 0;
            const int64_t avg_sell = sell_qty > 0 ? p->sell_amount / sell_qty : 0;
            out.holding = follow_detail::mul_div(
                follow_detail::sat_mul(mult, follow_detail::sat_mul(p->pre_qty - sell_qty, mark - p->pre_cost)), 1,
                kFollowPxScale);
            out.buy = follow_detail::mul_div(
                follow_detail::sat_mul(mult, follow_detail::sat_mul(buy_qty, mark - avg_buy)), 1, kFollowPxScale);
            out.sell = follow_detail::mul_div(
                follow_detail::sat_mul(mult, follow_detail::sat_mul(sell_qty, avg_sell - p->pre_cost)), 1,
                kFollowPxScale);
            out.cost = follow_detail::sat_add(
                follow_detail::sat_add(
                    p->fees, follow_detail::mul_div(p->buy_amount, cost_ppm, kFollowPpm * kFollowPxScale)),
                follow_detail::mul_div(p->sell_amount, follow_detail::sat_add(cost_ppm, cfg_.stamp_ppm),
                                       kFollowPpm * kFollowPxScale));
            out.local_pnl = sat_add(sat_add(out.holding, out.buy), sat_add(out.sell, -out.cost));
        } else {
            const int64_t current = p->has_fill ? p->qty : (p->target_qty != 0 ? p->target_qty : p->qty);
            const int64_t trade_qty = current - p->pre_qty;
            const int64_t trade_px = mark;
            out.has_trade = trade_qty != 0;
            out.holding = follow_detail::mul_div(
                follow_detail::sat_mul(mult, follow_detail::sat_mul(p->pre_qty, mark - p->pre_cost)), 1,
                kFollowPxScale);
            out.cost = follow_detail::mul_div(
                follow_detail::sat_mul(mult, follow_detail::sat_mul(follow_detail::abs64(trade_qty), trade_px)),
                cost_ppm, kFollowPpm * kFollowPxScale);
            out.local_pnl = out.holding - out.cost;
        }

        out.base_pnl = fx_convert(out.local_pnl, fx_ppm);
        out.rate_ppm = scale > 0 ? mul_div(out.base_pnl, kFollowPpm, scale) : 0;
        return out;
    }

    // Marks every position, returning the number written. Missing marks are
    // skipped, not priced at zero.
    int mark_all(const uint32_t* names, const int64_t* marks, int n, int64_t fx_ppm, int64_t scale,
                 FollowPnl* out, int cap) const noexcept {
        if (!names || !marks || !out || cap <= 0) return 0;
        int k = 0;
        for (int i = 0; i < n && k < cap; ++i) {
            const FollowPos* p = find(names[i]);
            if (!p) continue;
            FollowPnl v = pnl(names[i], marks[i], fx_ppm, scale);
            out[k++] = v;
        }
        return k;
    }

private:
    FollowPos* ensure(uint32_t name) noexcept {
        const int i = index(name);
        if (i >= 0) return &pos_[i];
        if (n_pos_ >= kFollowMaxNames) return nullptr;
        FollowPos& p = pos_[n_pos_++];
        p = FollowPos{};
        p.name = name;
        p.seen = true;
        return &p;
    }

    int index(uint32_t name) const noexcept {
        for (int i = 0; i < n_pos_; ++i) {
            if (pos_[i].name == name) return i;
        }
        return -1;
    }

    FollowCfg cfg_{};
    FollowPos pos_[kFollowMaxNames]{};
    FollowTarget target_[kFollowMaxNames]{};
    int n_pos_{0};
    int n_targets_{0};
};

// Fixed ring of model/live NAV points. A repeated timestamp replaces the tail.
template <int Cap = 256>
class FollowTrack {
public:
    static_assert(Cap >= 2 && (Cap & (Cap - 1)) == 0, "follow track capacity");

    void clear() noexcept {
        head_ = 0;
        n_ = 0;
    }

    int size() const noexcept { return n_; }

    bool push(const FollowPoint& p) noexcept {
        if (p.us <= 0 || p.live_nav_ppm <= 0 || p.model_nav_ppm <= 0) return false;
        if (n_ > 0) {
            const FollowPoint& last = at(n_ - 1);
            if (p.us < last.us) return false;
            if (p.us == last.us) {
                buf_[(head_ + Cap - 1) % Cap] = p;
                return true;
            }
        }
        buf_[head_] = p;
        head_ = (head_ + 1) % Cap;
        if (n_ < Cap) ++n_;
        return true;
    }

    FollowPoint at(int i) const noexcept {
        const int start = (head_ + Cap - n_) % Cap;
        return buf_[(start + i) % Cap];
    }

    bool fold(FollowTrackOut& out) const noexcept {
        using namespace follow_detail;
        out = FollowTrackOut{};
        if (n_ <= 0) return false;
        out.points = n_;
        out.first_us = at(0).us;
        out.last_us = at(n_ - 1).us;
        out.scale = at(n_ - 1).scale;
        const int64_t live0 = at(0).live_nav_ppm;
        const int64_t model0 = at(0).model_nav_ppm;
        if (live0 <= 0 || model0 <= 0) return false;
        out.live_return_ppm = mul_div(at(n_ - 1).live_nav_ppm - live0, kFollowPpm, live0);
        out.model_return_ppm = mul_div(at(n_ - 1).model_nav_ppm - model0, kFollowPpm, model0);
        out.gap_ppm = out.model_return_ppm - out.live_return_ppm;
        int64_t sum = 0;
        for (int i = 0; i < n_; ++i) {
            const int64_t gap = at(i).model_nav_ppm - at(i).live_nav_ppm;
            sum = sat_add(sum, abs64(gap));
            if (abs64(gap) > out.max_gap_ppm) out.max_gap_ppm = abs64(gap);
        }
        out.tracking_ppm = sum / n_;
        return true;
    }

private:
    FollowPoint buf_[Cap]{};
    int head_{0};
    int n_{0};
};

}  // namespace pitlane
