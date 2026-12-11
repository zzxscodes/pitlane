#pragma once

// Six-axis risk aggregation for the operator board.
//
// A risk desk watches the same counters at several grain levels and compares
// each against its own limit. This header pivots one indicator table by product,
// account, strategy, product+strategy, account+strategy, and account+market.
// One fixed row per (axis, bucket, indicator) and the fold that fills it from
// whatever counters the caller keeps.
//
// Rows are sorted by axis then bucket so a reader can walk one axis at a time.
// The table is small and cold-path: the trading thread folds it once per
// reporting beat, and the HTTP thread copies rows out under a seqlock. Nothing
// allocates and nothing locks.

#include "pitlane/ops/monitor_board.hpp"
#include "pitlane/order/flowgate.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace pitlane {

inline constexpr int kRiskBuckets = 48; // buckets per axis across all axes

// One bucket's raw counters, as the caller supplies them. A counter left at
// zero simply reports zero; the fold does not invent traffic.
struct RiskBucketIn {
    RiskAxis axis{RiskAxis::Account};
    char key[kIndicatorKeyLen]{}; // e.g. "acct=1" or "acct=1;mkt=1"
    int64_t place_cnt{0};
    int64_t cancel_cnt{0};
    int64_t place_amount{0};
    int64_t cancel_amount{0};
    int64_t order_flow_1s{0}; // orders in the last second
    int64_t position_qty{0};
    int64_t order_notional{0};
    int64_t drawdown_ppm{0};
    // Per-minute and per-second views the desk reports separately, plus the
    // market/limit split. A zero leaves that row at zero.
    int64_t order_cnt_1m{0};
    int64_t place_amount_1m{0};
    int64_t market_order_cnt_1m{0};
    int64_t limit_order_cnt_1m{0};
    int64_t cancel_cnt_1s{0};
};

// Fold one bucket's counters into indicator rows. `limits` gives the ceiling for
// each indicator; a zero limit leaves that row untripped. Returns the number of
// rows appended, so the caller can advance its cursor.
inline int risk_fold_bucket(const RiskBucketIn& b, const int64_t* limits, IndicatorRow* out, int cap) noexcept {
    if (!out || cap <= 0 || !b.key[0])
        return 0;
    int n = 0;
    const auto put = [&](int idx, int64_t cur) {
        if (n >= cap)
            return;
        const int64_t lim = limits ? limits[idx] : 0;
        // Count and amount ratios are in ppm, so a limit is a ceiling too.
        indicator_set(out[n++], risk_indicator_name(idx), b.key, IndicatorGroup::Risk, b.axis, IndicatorMode::Below,
                      cur, lim > 0 ? lim / 5 * 4 : 0, lim);
    };
    put(0, b.place_cnt);
    put(1, b.cancel_cnt);
    put(2, b.place_cnt > 0 ? b.cancel_cnt * 1000000 / b.place_cnt : 0);
    put(3, b.place_amount);
    put(4, b.cancel_amount);
    put(5, b.place_amount > 0 ? b.cancel_amount * 1000000 / b.place_amount : 0);
    put(6, b.order_flow_1s);
    put(7, b.position_qty);
    put(8, b.order_notional);
    put(10, b.order_cnt_1m);
    put(11, b.place_amount_1m);
    put(12, b.market_order_cnt_1m);
    put(13, b.limit_order_cnt_1m);
    put(14, b.cancel_cnt_1s);
    put(9, b.drawdown_ppm);
    return n;
}

// Fold one bucket's counters into indicator rows with both bands stated
// explicitly. `risk_fold_bucket` derives the warning band from the ceiling, which
// is right for a compiled default; a configured deployment states its own, so
// this variant takes the two arrays the file resolved. A zero band, in either
// array, leaves that row untripped.
inline int risk_fold_bucket_bands(const RiskBucketIn& b, const int64_t* warn, const int64_t* critical,
                                  IndicatorRow* out, int cap) noexcept {
    if (!out || cap <= 0 || !b.key[0])
        return 0;
    int n = 0;
    const auto put = [&](int idx, int64_t cur) {
        if (n >= cap)
            return;
        indicator_set(out[n++], risk_indicator_name(idx), b.key, IndicatorGroup::Risk, b.axis, IndicatorMode::Below,
                      cur, warn ? warn[idx] : 0, critical ? critical[idx] : 0);
    };
    put(0, b.place_cnt);
    put(1, b.cancel_cnt);
    put(2, b.place_cnt > 0 ? b.cancel_cnt * 1000000 / b.place_cnt : 0);
    put(3, b.place_amount);
    put(4, b.cancel_amount);
    put(5, b.place_amount > 0 ? b.cancel_amount * 1000000 / b.place_amount : 0);
    put(6, b.order_flow_1s);
    put(7, b.position_qty);
    put(8, b.order_notional);
    put(10, b.order_cnt_1m);
    put(11, b.place_amount_1m);
    put(12, b.market_order_cnt_1m);
    put(13, b.limit_order_cnt_1m);
    put(14, b.cancel_cnt_1s);
    put(9, b.drawdown_ppm);
    return n;
}

// Sorts rows by axis, then key, then indicator name, in place. Insertion sort is
// right for a table this size: no allocation and near-sorted input is common
// because the caller emits buckets in a stable order.
inline void risk_sort(IndicatorRow* rows, int n) noexcept {
    if (!rows || n <= 1)
        return;
    for (int i = 1; i < n; ++i) {
        IndicatorRow key = rows[i];
        int j = i - 1;
        for (; j >= 0; --j) {
            const IndicatorRow& prev = rows[j];
            const int c = static_cast<int>(prev.axis) - static_cast<int>(key.axis);
            int cmp = c;
            if (cmp == 0)
                cmp = std::strcmp(prev.key, key.key);
            if (cmp == 0)
                cmp = std::strcmp(prev.name, key.name);
            if (cmp <= 0)
                break;
            rows[j + 1] = rows[j];
        }
        rows[j + 1] = key;
    }
}

// Turns one account's FlowGate totals into buckets for the axes that can be
// answered from flow data alone: account and account+market. Everything else
// needs a book the caller owns, so the caller appends those buckets itself.
// Returns the number of buckets written.
inline int risk_flow_buckets(const FlowGate& flow, uint32_t acct, uint8_t market, int64_t now_us, RiskBucketIn* out,
                             int cap) noexcept {
    if (!out || cap <= 0 || acct == 0)
        return 0;
    int n = 0;
    RiskBucketIn& a = out[n++];
    a = RiskBucketIn{};
    a.axis = RiskAxis::Account;
    std::snprintf(a.key, sizeof a.key, "acct=%u", acct);
    a.place_cnt = flow.lifetime_orders(acct);
    a.cancel_cnt = flow.lifetime_cancels(acct);
    a.place_amount = flow.notional(acct, 3600, now_us);
    a.cancel_amount = flow.lifetime_canceled(acct);
    a.order_flow_1s = flow.orders(acct, 1, now_us);
    a.order_cnt_1m = flow.orders(acct, 60, now_us);
    a.place_amount_1m = flow.notional(acct, 60, now_us);
    a.cancel_cnt_1s = flow.cancels(acct, 1, now_us);
    if (n < cap) {
        RiskBucketIn& m = out[n++];
        m = RiskBucketIn{};
        m.axis = RiskAxis::AccountMarket;
        std::snprintf(m.key, sizeof m.key, "acct=%u;mkt=%u", acct, static_cast<unsigned>(market));
        m.place_cnt = flow.lifetime_orders(acct);
        m.cancel_cnt = flow.lifetime_cancels(acct);
        m.order_flow_1s = flow.market_orders(market, 1, now_us);
        m.cancel_amount = flow.lifetime_canceled(acct);
    }
    return n;
}

// A bounded history of risk snapshots. The desk keeps a historical status table
// so an operator can ask "was the cancel ratio climbing all morning" rather than
// only "what is it now". One row per reporting beat with the headline totals sits
// in a fixed ring: the console reads it back by time window and the trading
// thread appends. Old rows fall off instead of growing the process.
struct RiskPoint {
    int64_t stamp_us{0};
    int64_t place_cnt{0};
    int64_t cancel_cnt{0};
    int64_t place_amount{0};
    int64_t cancel_amount{0};
    int32_t count_ratio_ppm{0};
    int32_t amount_ratio_ppm{0};
    uint8_t tripped{0}; // indicators at warn or critical on that beat
    uint8_t worst{0};   // highest level seen
};

template <int Cap = 512>
class RiskHistory {
public:
    static_assert(Cap >= 8 && (Cap & (Cap - 1)) == 0, "history capacity");

    void add(const RiskPoint& p) noexcept {
        buf_[head_] = p;
        head_ = (head_ + 1) % Cap;
        if (n_ < Cap)
            ++n_;
    }

    void clear() noexcept {
        head_ = 0;
        n_ = 0;
    }

    int size() const noexcept { return n_; }

    // Oldest first. The ring's own order, not the caller's.
    void at(int i, RiskPoint& out) const noexcept {
        const int start = n_ == Cap ? head_ : 0;
        out = buf_[(start + i) % Cap];
    }

    // Copies rows newer than `since_us`, oldest first, up to `cap`.
    int since(int64_t since_us, RiskPoint* out, int cap) const noexcept {
        if (!out || cap <= 0)
            return 0;
        int got = 0;
        for (int i = 0; i < n_ && got < cap; ++i) {
            RiskPoint p{};
            at(i, p);
            if (p.stamp_us <= since_us)
                continue;
            out[got++] = p;
        }
        return got;
    }

private:
    RiskPoint buf_[Cap]{};
    int head_{0};
    int n_{0};
};

} // namespace pitlane
