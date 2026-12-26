// Realizable target-weight backtest for one quote/MBO tape. Cold path only:
// deterministic integer arithmetic, fixed per-bucket state, no allocation per
// bar. The engine models staggered sub-portfolios, tradability filters, a
// minimum rebalance threshold, same-bar/next-bar/TWAP/VWAP execution, fees and
// slippage; the live trading path is untouched.

#pragma once

#include "pitlane/desk/types.hpp"
#include "pitlane/study/factor.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace trading_study {

struct PortfolioSpec {
    uint32_t name{0};
    uint8_t kind{static_cast<uint8_t>(pitlane::FactorKind::Momentum)};
    uint16_t window{16};
    int8_t sign{1};
    int64_t threshold_ppm{10};
    int64_t cash{1000000};
    int64_t fee_ppm{20};
    int64_t slippage_ppm{0};
    uint8_t exec_mode{0};  // 0 same-bar touch, 1 next-bar touch, 2 TWAP, 3 VWAP
    uint8_t exec_bars{1};
    int32_t rebalance_bars{1};
    uint8_t buckets{1};
    int64_t rebalance_threshold_ppm{0};
    int64_t max_spread_ppm{0};
    int64_t min_top_qty{1};
    uint8_t allow_short{1};
    uint8_t skip_locked{0};
};

struct PortfolioPoint {
    int64_t ts_us{0};
    int64_t equity{0};
    int64_t benchmark{0};
    int64_t dd_ppm{0};
};

struct PortfolioRun {
    bool ok{false};
    int64_t trades{0};
    int64_t rebalances{0};
    int64_t blocked{0};
    int64_t threshold_skips{0};
    int64_t cancels{0};
    int64_t fees{0};
    int64_t turnover{0};
    int64_t exposure_ppm{0};
    int64_t final_equity{0};
    int64_t first_us{0};
    int64_t last_us{0};
    int64_t span_us{0};
    int32_t curve_n{0};
    PortfolioPoint curve[512]{};
};

namespace pb_detail {

inline int64_t sat_add(int64_t a, int64_t b) noexcept {
    if (b > 0 && a > INT64_MAX - b) return INT64_MAX;
    if (b < 0 && a < INT64_MIN - b) return INT64_MIN;
    return a + b;
}
inline int64_t sat_sub(int64_t a, int64_t b) noexcept {
    if (b > 0 && a < INT64_MIN + b) return INT64_MIN;
    if (b < 0 && a > INT64_MAX + b) return INT64_MAX;
    return a - b;
}
inline int64_t sat_mul(int64_t a, int64_t b) noexcept {
    const __int128 v = static_cast<__int128>(a) * b;
    if (v > INT64_MAX) return INT64_MAX;
    if (v < INT64_MIN) return INT64_MIN;
    return static_cast<int64_t>(v);
}
inline int64_t mul_div(int64_t a, int64_t b, int64_t c) noexcept {
    if (c == 0) return 0;
    const __int128 v = static_cast<__int128>(a) * b / c;
    if (v > INT64_MAX) return INT64_MAX;
    if (v < INT64_MIN) return INT64_MIN;
    return static_cast<int64_t>(v);
}
inline int64_t abs64(int64_t v) noexcept { return v < 0 ? -v : v; }

inline int64_t pb_mid_px(const pitlane::Quote& q) noexcept {
    if (q.bid_px > 0 && q.ask_px > 0 && q.ask_px >= q.bid_px) return (q.bid_px + q.ask_px) / 2;
    if (q.last_px > 0) return q.last_px;
    return 0;
}

inline bool tradable(const pitlane::Quote& q, const PortfolioSpec& s, bool buy, int64_t& px) noexcept {
    px = 0;
    if (q.bid_px <= 0 || q.ask_px <= 0 || q.bid_px > q.ask_px) return false;
    if (s.skip_locked && q.bid_px == q.ask_px) return false;
    const int64_t qty = buy ? q.ask_qty : q.bid_qty;
    const int64_t min_qty = s.min_top_qty > 0 ? s.min_top_qty : 1;
    if (qty < min_qty) return false;
    const int64_t mid = (q.bid_px + q.ask_px) / 2;
    if (s.max_spread_ppm > 0 && mid > 0) {
        const int64_t spread_ppm = mul_div(q.ask_px - q.bid_px, 1000000, mid);
        if (spread_ppm > s.max_spread_ppm) return false;
    }
    int64_t p = buy ? q.ask_px : q.bid_px;
    if (s.slippage_ppm > 0) {
        const int64_t factor = buy ? sat_add(1000000, s.slippage_ppm) : sat_sub(1000000, s.slippage_ppm);
        if (factor <= 0) return false;
        p = mul_div(p, factor, 1000000);
    }
    if (p <= 0) return false;
    px = p;
    return true;
}

}  // namespace pb_detail

// Runs one target-weight portfolio on `tape`. When `full` is non-null every
// valid sample is appended so the caller can build yearly/monthly/drawdown
// reports; `out.curve` always carries up to 512 evenly spaced points.
inline bool run_portfolio_tape(const pitlane::Quote* tape, int n, const PortfolioSpec& spec, PortfolioRun& out,
                               std::vector<PortfolioPoint>* full = nullptr) noexcept {
    using namespace pb_detail;
    out = PortfolioRun{};
    if (!tape || n < 2 || spec.cash <= 0) return false;
    uint32_t want = spec.name;
    int64_t cash0 = spec.cash;
    uint8_t buckets = spec.buckets;
    if (buckets < 1) buckets = 1;
    if (buckets > 10) buckets = 10;
    int32_t rb = spec.rebalance_bars;
    if (rb < 1) rb = 1;
    if (rb > 256) rb = 256;
    if (static_cast<int32_t>(buckets) > rb) buckets = static_cast<uint8_t>(rb);
    uint8_t exec_mode = spec.exec_mode > 3 ? 3 : spec.exec_mode;
    int exec_bars = spec.exec_bars;
    if (exec_mode == 1) exec_bars = 1;
    if (exec_mode == 0) exec_bars = 1;
    if (exec_bars < 1) exec_bars = 1;
    if (exec_bars > 32) exec_bars = 32;

    pitlane::FactorEngine<1, 256> eng;
    pitlane::FactorSpec fs{};
    fs.kind = spec.kind;
    fs.window = spec.window == 0 ? 2 : spec.window;
    if (fs.window > 256) fs.window = 256;
    fs.scale = 1000000;
    if (!eng.add(fs)) return false;

    struct Bucket {
        int64_t cash{0};
        int64_t units{0};
        int8_t target_dir{0};
        int8_t pending_side{0};
        int32_t pending_bars{0};
        int32_t pending_idx{0};
        int64_t pending_total{0};
        int64_t pending_filled{0};
        int64_t pending_total_weight{0};
        int64_t pending_cum[33]{};
    };
    Bucket bk[10]{};
    const int64_t per = cash0 / buckets;
    for (uint8_t j = 0; j < buckets; ++j) {
        bk[j].cash = per;
    }
    bk[0].cash = sat_add(bk[0].cash, cash0 - per * buckets);

    auto fill = [&](Bucket& b, int side, int64_t qty, int64_t px) noexcept {
        if (qty <= 0 || px <= 0) return;
        const int64_t notional = sat_mul(qty, px);
        const int64_t fee = spec.fee_ppm > 0 ? mul_div(notional, spec.fee_ppm, 1000000) : 0;
        if (side > 0) {
            b.units = sat_add(b.units, qty);
            b.cash = sat_sub(b.cash, sat_add(notional, fee));
        } else {
            b.units = sat_sub(b.units, qty);
            b.cash = sat_add(b.cash, sat_sub(notional, fee));
        }
        out.trades += 1;
        out.turnover = sat_add(out.turnover, notional);
        out.fees = sat_add(out.fees, fee);
    };

    std::vector<PortfolioPoint> local;
    std::vector<PortfolioPoint>& pts = full ? *full : local;
    pts.clear();
    if (pts.capacity() == 0) pts.reserve(static_cast<std::size_t>(n));

    int64_t first_mid = 0;
    int64_t last_mid = 0;
    int64_t peak_eq = 0;
    int64_t exposed_bars = 0;
    int64_t samples = 0;
    int32_t bar = 0;

    auto record = [&](int64_t ts, int64_t mark, bool have_mark) noexcept {
        if (!have_mark || mark <= 0) return;
        int64_t eq = 0;
        bool any = false;
        for (uint8_t j = 0; j < buckets; ++j) {
            eq = sat_add(eq, bk[j].cash);
            if (bk[j].units != 0) {
                eq = sat_add(eq, sat_mul(bk[j].units, mark));
                any = true;
            }
        }
        if (first_mid <= 0) first_mid = mark;
        if (any) ++exposed_bars;
        ++samples;
        if (eq > peak_eq) peak_eq = eq;
        const int64_t dd = peak_eq > 0 && eq < peak_eq ? mul_div(peak_eq - eq, 1000000, peak_eq) : 0;
        PortfolioPoint pt{};
        pt.ts_us = ts;
        pt.equity = eq;
        pt.benchmark = mul_div(cash0, mark, first_mid);
        pt.dd_ppm = dd;
        pts.push_back(pt);
    };

    auto execute_pending = [&](Bucket& b, const pitlane::Quote& q) noexcept {
        if (b.pending_bars <= 0 || b.pending_idx >= b.pending_bars) return;
        const bool buy = b.pending_side > 0;
        int64_t px = 0;
        if (!tradable(q, spec, buy, px)) {
            out.blocked += 1;
            return;
        }
        const int32_t idx = b.pending_idx;
        const int64_t cum_after = b.pending_cum[idx + 1];
        const int64_t should = b.pending_total_weight > 0
                                   ? mul_div(b.pending_total, cum_after, b.pending_total_weight)
                                   : b.pending_total;
        int64_t slice = sat_sub(should, b.pending_filled);
        if (slice > 0) {
            fill(b, b.pending_side, slice, px);
            b.pending_filled = sat_add(b.pending_filled, slice);
        }
        b.pending_idx += 1;
        if (b.pending_idx >= b.pending_bars || b.pending_filled >= b.pending_total) {
            b.pending_bars = 0;
            b.pending_idx = 0;
            b.pending_filled = 0;
            b.pending_total = 0;
            b.pending_total_weight = 0;
        }
    };

    for (int i = 0; i < n; ++i) {
        const pitlane::Quote& q = tape[i];
        if (want == 0 && q.name != 0) want = q.name;
        if (want != 0 && q.name != 0 && q.name != want) continue;
        const int64_t mid = pb_mid_px(q);
        const bool quote_valid = q.bid_px > 0 && q.ask_px > 0 && q.ask_px >= q.bid_px;
        bool have_signal = false;
        int8_t dir = 0;
        const int64_t ts = q.local_us > 0 ? q.local_us : q.exch_us;
        if (mid > 0) {
            last_mid = mid;
            (void)eng.on_sample(mid, ts);
            if (quote_valid) {
                if (eng.on_quote(q.bid_px, q.ask_px, q.bid_qty, q.ask_qty, ts)) {
                    pitlane::FactorValue v{};
                    if (eng.value(0, v) && v.ready) {
                        have_signal = true;
                        const int64_t sig = spec.sign < 0 ? -v.value : v.value;
                        if (sig >= spec.threshold_ppm) dir = 1;
                        else if (sig <= -spec.threshold_ppm) dir = -1;
                        else dir = 0;
                        if (!spec.allow_short && dir < 0) dir = 0;
                    }
                }
            }
        }
        if (last_mid <= 0) {
            ++bar;
            continue;
        }

        // Fill whatever each sub-portfolio scheduled on earlier bars.
        for (uint8_t j = 0; j < buckets; ++j) execute_pending(bk[j], q);

        if (have_signal) {
            const int32_t phase = bar % rb;
            for (uint8_t j = 0; j < buckets; ++j) {
                const int32_t offset = (rb * static_cast<int32_t>(j)) / static_cast<int32_t>(buckets);
                if (phase != offset) continue;
                Bucket& b = bk[j];
                // Finish a scheduled TWAP/VWAP execution before evaluating a
                // fresh target; this keeps the execution window intact.
                if (b.pending_bars > 0) continue;
                int64_t equity = sat_add(b.cash, sat_mul(b.units, last_mid));
                if (equity <= 0 || last_mid <= 0) continue;
                const int64_t target = dir == 0 ? 0 : mul_div(dir, equity, last_mid);
                const int64_t delta = sat_sub(target, b.units);
                if (delta == 0) continue;
                const int64_t notional = sat_mul(abs64(delta), last_mid);
                if (spec.rebalance_threshold_ppm > 0 && equity > 0 &&
                    mul_div(notional, 1000000, equity) < spec.rebalance_threshold_ppm) {
                    out.threshold_skips += 1;
                    continue;
                }
                if (exec_mode == 0) {
                    int64_t px = 0;
                    if (tradable(q, spec, delta > 0, px)) {
                        fill(b, delta > 0 ? 1 : -1, abs64(delta), px);
                        out.rebalances += 1;
                    } else {
                        out.blocked += 1;
                    }
                    continue;
                }
                b.pending_side = delta > 0 ? 1 : -1;
                b.pending_total = abs64(delta);
                b.pending_filled = 0;
                b.pending_idx = 0;
                b.pending_bars = exec_bars;
                b.pending_total_weight = 0;
                b.pending_cum[0] = 0;
                for (int k = 0; k < exec_bars; ++k) {
                    int64_t w = 1;
                    if (exec_mode == 3) {
                        // VWAP uses the top-of-book liquidity shape over the
                        // previous window, available at decision time.
                        const int hist = i - exec_bars + 1 + k;
                        const int hi = hist < 0 ? 0 : (hist >= i ? i - 1 : hist);
                        const pitlane::Quote& hq = tape[hi];
                        w = sat_add(hq.bid_qty > 0 ? hq.bid_qty : 0, hq.ask_qty > 0 ? hq.ask_qty : 0);
                        if (w <= 0) w = 1;
                    }
                    b.pending_total_weight = sat_add(b.pending_total_weight, w);
                    b.pending_cum[k + 1] = b.pending_total_weight;
                }
                if (b.pending_total_weight <= 0) {
                    b.pending_total_weight = exec_bars;
                    for (int k = 0; k < exec_bars; ++k) b.pending_cum[k + 1] = k + 1;
                }
                out.rebalances += 1;
            }
        }
        record(ts, last_mid, true);
        ++bar;
    }

    if (pts.empty()) return false;
    out.ok = true;
    out.first_us = pts.front().ts_us;
    out.last_us = pts.back().ts_us;
    out.span_us = out.last_us > out.first_us ? out.last_us - out.first_us : 0;
    out.final_equity = pts.back().equity;
    out.exposure_ppm = samples > 0 ? exposed_bars * 1000000 / samples : 0;

    const int total = static_cast<int>(pts.size());
    out.curve_n = total < 512 ? total : 512;
    for (int k = 0; k < out.curve_n; ++k) {
        const int idx = out.curve_n > 1 ? static_cast<int>((static_cast<int64_t>(k) * (total - 1)) / (out.curve_n - 1)) : 0;
        out.curve[k] = pts[static_cast<std::size_t>(idx)];
    }
    return true;
}

}  // namespace trading_study
