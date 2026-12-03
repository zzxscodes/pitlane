#pragma once

// Valuation-row merge and mark.
//
// A day's matched details are folded into rows keyed by product, strategy,
// trader, counter, account, symbol, and long/short direction. Remaining
// quantity keeps a weighted-average settlement cost and a weighted-average
// close cost; realised PnL and fees stay split into settled and unsettled
// buckets. Marking a row values the remaining quantity on both bases, adds the
// settled realised PnL and the unsettled PnL converted through the unsettled
// quote, and derives today's PnL from the previous day's total.
//
// The table is a fixed open-addressed map. A merge that would exceed capacity
// fails closed, and every arithmetic step saturates rather than wraps.

#include "pitlane/clear/fx.hpp"

#include <cstdint>

namespace pitlane {

enum EvalDir : uint8_t {
    kEvalLong = 1,
    kEvalShort = 2,
};

struct EvalKey {
    uint32_t product{0};
    uint32_t strategy{0};
    uint32_t trader{0};
    uint32_t counter{0};
    uint32_t acct{0};
    uint32_t name{0};
    uint8_t dir{kEvalLong};
};

inline bool operator==(const EvalKey& a, const EvalKey& b) noexcept {
    return a.product == b.product && a.strategy == b.strategy && a.trader == b.trader &&
           a.counter == b.counter && a.acct == b.acct && a.name == b.name && a.dir == b.dir;
}

struct EvalInput {
    EvalKey key{};
    int64_t qty{0};                // non-negative remaining quantity
    int64_t avg_settle{0};         // settlement-basis open cost, 1e-4
    int64_t avg_close{0};          // close-basis open cost, 1e-4
    int64_t realized_settled{0};   // settlement currency
    int64_t realized_unsettle{0};  // local currency
    int64_t fee_settled{0};        // settlement currency
    int64_t fee_unsettle{0};       // local currency
    int64_t prev_total{0};         // previous day's total, base currency
    int64_t mult{1};
};

struct EvalRow {
    EvalKey key{};
    int64_t qty{0};
    int64_t avg_settle{0};
    int64_t avg_close{0};
    int64_t realized_settled{0};
    int64_t realized_unsettle{0};
    int64_t fee_settled{0};
    int64_t fee_unsettle{0};
    int64_t prev_total{0};
    int64_t mult{1};
};

struct EvalOut {
    int64_t u_settle{0};  // base currency, settlement mark
    int64_t u_close{0};   // base currency, close mark
    int64_t total{0};     // base currency, including unsettled realised PnL
    int64_t today{0};     // total less previous total and shown fees
    int64_t show_fee{0};  // fees in base currency
};

namespace eval_detail {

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

inline int64_t mix(uint64_t h, uint64_t v) noexcept {
    v ^= v >> 33;
    v *= 0xff51afd7ed558ccdull;
    v ^= v >> 33;
    v *= 0xc4ceb9fe1a85ec53ull;
    v ^= v >> 33;
    return static_cast<int64_t>(h ^ (v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2)));
}

inline int64_t hash_key(const EvalKey& k) noexcept {
    uint64_t h = k.product;
    h = static_cast<uint64_t>(mix(h, k.strategy));
    h = static_cast<uint64_t>(mix(h, k.trader));
    h = static_cast<uint64_t>(mix(h, k.counter));
    h = static_cast<uint64_t>(mix(h, k.acct));
    h = static_cast<uint64_t>(mix(h, k.name));
    h = static_cast<uint64_t>(mix(h, k.dir));
    return static_cast<int64_t>(h & 0x7fffffffffffffffull);
}

}  // namespace eval_detail

// Marks one row. `settle_px` values the settlement basis and `close_px` the
// close basis; both are local 1e-4 prices.
inline EvalOut eval_mark(const EvalRow& r, int64_t settle_px, int64_t close_px, const FxLadder& fx) noexcept {
    EvalOut out{};
    if (r.qty < 0 || r.mult <= 0) return out;
    const int64_t signed_qty = r.key.dir == kEvalShort ? -r.qty : r.qty;
    out.u_settle = fx_mtm(signed_qty, settle_px, r.avg_settle, fx, r.mult);
    out.u_close = fx_mtm(signed_qty, close_px, r.avg_close, fx, r.mult);
    const int64_t settled_base = fx_convert(r.realized_settled, fx.settle_to_base);
    const int64_t unsettled_base = fx_convert(r.realized_unsettle, fx.unsettle_to_base);
    out.total = eval_detail::sat_add(eval_detail::sat_add(settled_base, unsettled_base), out.u_settle);
    out.today = out.total - r.prev_total;
    out.show_fee = eval_detail::sat_add(fx_convert(r.fee_settled, fx.settle_to_base),
                                        fx_convert(r.fee_unsettle, fx.unsettle_to_base));
    out.today -= out.show_fee;
    return out;
}

// Fixed-capacity merge table. Rows keep insertion order in `rows()`; the hash
// table only stores slot indexes.
template <int Cap = 512>
class EvalBook {
public:
    static_assert(Cap >= 2 && (Cap & (Cap - 1)) == 0, "eval capacity");

    void clear() noexcept {
        n_ = 0;
        for (int i = 0; i < Cap; ++i) slot_[i] = -1;
    }

    int size() const noexcept { return n_; }

    bool merge(const EvalInput& in) noexcept {
        if (in.key.name == 0 || in.key.dir == 0 || in.qty < 0) return false;
        int idx = find_index(in.key);
        if (idx < 0) {
            if (n_ >= Cap) return false;
            idx = n_++;
            rows_[idx] = EvalRow{};
            rows_[idx].key = in.key;
            store(idx);
        }
        EvalRow& r = rows_[idx];
        if (in.qty > 0) {
            if (r.qty == 0) {
                r.avg_settle = in.avg_settle;
                r.avg_close = in.avg_close;
            } else {
                const int64_t total = eval_detail::sat_add(r.qty, in.qty);
                if (total > 0) {
                    const int64_t a = eval_detail::sat_mul(r.avg_settle, r.qty);
                    const int64_t b = eval_detail::sat_mul(in.avg_settle, in.qty);
                    r.avg_settle = eval_detail::sat_add(a, b) / total;
                    const int64_t c = eval_detail::sat_mul(r.avg_close, r.qty);
                    const int64_t d = eval_detail::sat_mul(in.avg_close, in.qty);
                    r.avg_close = eval_detail::sat_add(c, d) / total;
                }
            }
            r.qty = eval_detail::sat_add(r.qty, in.qty);
        }
        r.realized_settled = eval_detail::sat_add(r.realized_settled, in.realized_settled);
        r.realized_unsettle = eval_detail::sat_add(r.realized_unsettle, in.realized_unsettle);
        r.fee_settled = eval_detail::sat_add(r.fee_settled, in.fee_settled);
        r.fee_unsettle = eval_detail::sat_add(r.fee_unsettle, in.fee_unsettle);
        r.prev_total = in.prev_total;
        if (in.mult > 0) r.mult = in.mult;
        return true;
    }

    const EvalRow* find(const EvalKey& key) const noexcept {
        const int idx = find_index(key);
        return idx < 0 ? nullptr : &rows_[idx];
    }

    EvalRow* find(const EvalKey& key) noexcept {
        const int idx = find_index(key);
        return idx < 0 ? nullptr : &rows_[idx];
    }

    const EvalRow* at(int i) const noexcept { return i >= 0 && i < n_ ? &rows_[i] : nullptr; }

    bool mark(const EvalKey& key, int64_t settle_px, int64_t close_px, const FxLadder& fx,
              EvalOut& out) const noexcept {
        const EvalRow* r = find(key);
        if (!r) return false;
        out = eval_mark(*r, settle_px, close_px, fx);
        return true;
    }

    // Folds every row's total into base-currency sums using its mark prices.
    // Rows without a caller-supplied price are skipped.
    void totals(const int64_t* settle_px, const int64_t* close_px, const FxLadder& fx, int64_t& total,
                int64_t& today) const noexcept {
        total = 0;
        today = 0;
        if (!settle_px || !close_px) return;
        for (int i = 0; i < n_; ++i) {
            const EvalOut o = eval_mark(rows_[i], settle_px[i], close_px[i], fx);
            total = eval_detail::sat_add(total, o.total);
            today = eval_detail::sat_add(today, o.today);
        }
    }

private:
    int find_index(const EvalKey& key) const noexcept {
        const uint32_t start = static_cast<uint32_t>(eval_detail::hash_key(key)) & (Cap - 1);
        for (int step = 0; step < Cap; ++step) {
            const uint32_t s = (start + static_cast<uint32_t>(step)) & (Cap - 1);
            const int idx = slot_[s];
            if (idx < 0) return -1;
            if (rows_[idx].key == key) return idx;
        }
        return -1;
    }

    void store(int idx) noexcept {
        const uint32_t start = static_cast<uint32_t>(eval_detail::hash_key(rows_[idx].key)) & (Cap - 1);
        for (int step = 0; step < Cap; ++step) {
            const uint32_t s = (start + static_cast<uint32_t>(step)) & (Cap - 1);
            if (slot_[s] < 0) {
                slot_[s] = idx;
                return;
            }
        }
    }

    EvalRow rows_[Cap]{};
    int slot_[Cap]{};
    int n_{0};
};

}  // namespace pitlane
