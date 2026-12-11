#pragma once

#include "pitlane/desk/cash.hpp"
#include "pitlane/order/lane.hpp"
#include "pitlane/util/hint.hpp"
#include "pitlane/util/numeric.hpp"

#include <cstdint>
#include <cstring>

namespace pitlane {

// Pure checks. The caller decides whether a reject is sent, logged, or ignored.

class NameList {
public:
    static constexpr int kCap = 64;
    static constexpr int kLen = 32;

    int size() const noexcept { return n_; }

    bool add(const char* name) noexcept {
        if (!name || name[0] == 0 || has(name) || n_ >= kCap) return false;
        int i = 0;
        for (; i < kLen - 1 && name[i]; ++i) slot_[n_][i] = name[i];
        if (name[i]) return false;
        slot_[n_][i] = 0;
        const unsigned char c0 = static_cast<unsigned char>(slot_[n_][0]);
        first_mask_[c0 >> 6] |= 1ull << (c0 & 63);
        ++n_;
        return true;
    }

    PITLANE_HOT PITLANE_INLINE bool has(const char* name) const noexcept {
        if (!name) return false;
        const char first = name[0];
        // 首字节位图先把“这个首字母根本没出现过”的查询挡掉，再进逐条比较。
        const unsigned char c0 = static_cast<unsigned char>(first);
        if ((first_mask_[c0 >> 6] & (1ull << (c0 & 63))) == 0) return false;
        for (int i = 0; i < n_; ++i) {
            const char* a = slot_[i];
            // A first-byte mismatch rejects the entry before the byte loop.
            if (a[0] != first) continue;
            const char* b = name;
            while (*a && *a == *b) {
                ++a;
                ++b;
            }
            if (*a == 0 && *b == 0) return true;
        }
        return false;
    }

private:
    char slot_[kCap][kLen]{};
    uint64_t first_mask_[4]{};
    int n_{0};
};

inline Cause list_cause(const NameList& opens, const NameList& closes, bool opening, const char* symbol) noexcept {
    const NameList& list = opening ? opens : closes;
    if (list.has(symbol)) return Cause::Blocked;
    return Cause::Ok;
}

class FlowWindow {
public:
    static constexpr int kCap = 128;

    uint64_t peak() const noexcept { return peak_; }

    static constexpr int kMask = kCap - 1;
    static_assert((kCap & kMask) == 0, "flow window capacity is a power of two");

    PITLANE_HOT PITLANE_INLINE int count(int64_t now, int64_t span) const noexcept {
        if (unlikely(span < 0)) return n_;
        const int64_t cut = now - span;
        int n = 0;
        for (int i = 0; i < n_; ++i) {
            const int at = (head_ + i) & kMask;
            if (ts_[at] >= cut) ++n;
        }
        return n;
    }

    PITLANE_HOT PITLANE_INLINE bool allow(int64_t now, uint64_t limit, int64_t span) noexcept {
        const uint64_t n = static_cast<uint64_t>(count(now, span)) + 1;
        if (n > peak_) peak_ = n;
        return n < limit;
    }

    PITLANE_HOT PITLANE_INLINE bool add(int64_t now, int64_t span) noexcept {
        drop(now, span);
        if (unlikely(n_ >= kCap)) return false;
        const int at = (head_ + n_) & kMask;
        ts_[at] = now;
        ++n_;
        return true;
    }

private:
    PITLANE_HOT PITLANE_INLINE void drop(int64_t now, int64_t span) noexcept {
        if (unlikely(span < 0)) return;
        const int64_t cut = now - span;
        while (n_ > 0 && ts_[head_] < cut) {
            head_ = (head_ + 1) & kMask;
            --n_;
        }
    }

    int64_t ts_[kCap]{};
    int head_{0};
    int n_{0};
    uint64_t peak_{0};
};

struct PullTally {
    int64_t placed{0};
    int64_t pulled{0};
    int64_t placed_cash{0};
    int64_t pulled_cash{0};
    int64_t pulls_in_window{0};
};

inline bool count_ratio_ok(const PullTally& tally, int64_t min_n, int64_t cap_num, int64_t cap_den) noexcept {
    if (cap_den <= 0 || cap_num < 0) return false;
    if (tally.placed + 1 < min_n) return true;
    const int64_t num = tally.pulled + 1;
    const int64_t den = tally.placed + 1;
    return cmp_prod(num, cap_den, cap_num, den) <= 0;
}

inline bool cash_ratio_ok(const PullTally& tally, int64_t min_pulls, int64_t cap_num, int64_t cap_den) noexcept {
    if (cap_den <= 0 || cap_num < 0) return false;
    if (tally.placed_cash == 0) return true;
    if (tally.pulls_in_window < min_pulls) return true;
    return cmp_prod(tally.pulled_cash, cap_den, cap_num, tally.placed_cash) < 0;
}

inline Cause pull_ratio_cause(const PullTally& tally, int64_t min_n, int64_t cap_num, int64_t cap_den, int64_t min_pulls,
                              int64_t cash_num, int64_t cash_den) noexcept {
    if (!count_ratio_ok(tally, min_n, cap_num, cap_den)) return Cause::PullRatio;
    if (!cash_ratio_ok(tally, min_pulls, cash_num, cash_den)) return Cause::PullRatio;
    return Cause::Ok;
}

struct DayTally {
    int64_t orders{0};
    int64_t cancels{0};
    int64_t rejects{0};
    int64_t order_cash{0};
    int64_t cancel_cash{0};
    int64_t reject_cash{0};
    int64_t fill_cash{0};
    int64_t buy_fill{0};
    int64_t sell_fill{0};
    int64_t repo_order{0};
    int64_t repo_fill{0};
};

inline bool cancel_ok(const DayTally& day, int64_t cap_num, int64_t cap_den) noexcept {
    if (cap_den <= 0 || cap_num < 0) return false;
    const int64_t den = day.orders - day.cancels - day.rejects;
    if (den <= 0) return true;
    return cmp_prod(day.cancels, cap_den, cap_num, den) < 0;
}

inline bool reject_ok(const DayTally& day, int64_t cap_num, int64_t cap_den) noexcept {
    if (cap_den <= 0 || cap_num < 0) return false;
    const int64_t den = day.orders - day.cancels;
    if (den <= 0) return true;
    return cmp_prod(day.rejects, cap_den, cap_num, den) < 0;
}

inline bool fill_ok(const DayTally& day, int64_t floor_num, int64_t floor_den) noexcept {
    if (floor_den <= 0 || floor_num < 0) return false;
    const int64_t den = (day.order_cash - day.repo_order) - day.cancel_cash - day.reject_cash;
    if (den <= 0) return true;
    const int64_t num = day.fill_cash - day.repo_fill;
    if (num < 0) return false;
    return cmp_prod(num, floor_den, floor_num, den) >= 0;
}

inline int64_t net_buy(const DayTally& day) noexcept { return day.buy_fill - day.sell_fill; }

inline void add_tally(DayTally& dst, const DayTally& src) noexcept {
    dst.orders += src.orders;
    dst.cancels += src.cancels;
    dst.rejects += src.rejects;
    dst.order_cash += src.order_cash;
    dst.cancel_cash += src.cancel_cash;
    dst.reject_cash += src.reject_cash;
    dst.fill_cash += src.fill_cash;
    dst.buy_fill += src.buy_fill;
    dst.sell_fill += src.sell_fill;
    dst.repo_order += src.repo_order;
    dst.repo_fill += src.repo_fill;
}

// Signed price distance from last, scaled by den. Zero when last is not positive.
inline int64_t px_shift(bool buy, int64_t limit, int64_t last, int64_t den) noexcept {
    if (last <= 0 || den <= 0) return 0;
    // Take the distance as an unsigned magnitude so a subtract across the
    // signed range cannot overflow, and so the sign is decided once.
    const bool ge = limit >= last;
    const uint64_t mag = ge ? static_cast<uint64_t>(limit) - static_cast<uint64_t>(last)
                            : static_cast<uint64_t>(last) - static_cast<uint64_t>(limit);
    if (mag == 0) return 0;
    const bool neg = buy ? !ge : ge;
#if defined(__SIZEOF_INT128__)
    // One mulq plus one divq replace the overflow probe and the split product.
    // A high word at or above the divisor already means the quotient exceeds
    // 64 bits, so that case clamps without entering a 128-bit divide routine.
    const U128 num = static_cast<U128>(mag) * static_cast<U128>(static_cast<uint64_t>(den));
    const uint64_t div = static_cast<uint64_t>(last);
    if (static_cast<uint64_t>(num >> 64) >= div) return neg ? INT64_MIN + 1 : INT64_MAX;
    const uint64_t q = div128_64(static_cast<uint64_t>(num >> 64), static_cast<uint64_t>(num), div);
    if (q > static_cast<uint64_t>(INT64_MAX)) return neg ? INT64_MIN + 1 : INT64_MAX;
    const int64_t out = static_cast<int64_t>(q);
    return neg ? -out : out;
#else
    const Wide prod = mul_wide(mag, static_cast<uint64_t>(den));
    const Wide cap = mul_wide(static_cast<uint64_t>(INT64_MAX), static_cast<uint64_t>(last));
    if (cmp_wide(prod, cap) > 0) return neg ? INT64_MIN + 1 : INT64_MAX;
    uint64_t q = 0;
    if (!div_wide(prod, static_cast<uint64_t>(last), q) || q > static_cast<uint64_t>(INT64_MAX)) {
        return neg ? INT64_MIN + 1 : INT64_MAX;
    }
    const int64_t out = static_cast<int64_t>(q);
    return neg ? -out : out;
#endif
}

PITLANE_HOT PITLANE_INLINE Cause deviation_cause(bool buy, int64_t limit, int64_t last, int64_t den, int64_t cap) noexcept {
    // The gate compares the absolute shift, so the side does not change the result.
    (void)buy;
    if (cap < 0) return Cause::BadPrice;
    if (last <= 0 || den <= 0) return Cause::Ok;
    const bool ge = limit >= last;
    const uint64_t mag = ge ? static_cast<uint64_t>(limit) - static_cast<uint64_t>(last)
                            : static_cast<uint64_t>(last) - static_cast<uint64_t>(limit);
    if (mag == 0) return Cause::Ok;
    // |shift| <= cap is floor(mag * den / last) <= cap, exactly mag * den <
    // (cap + 1) * last. A cap at INT64_MAX can never be exceeded because the
    // shift clamps there, so the overflow path stays in range.
    if (cap >= INT64_MAX) return Cause::Ok;
    const Wide lhs = mul_wide(mag, static_cast<uint64_t>(den));
    const Wide rhs = mul_wide(static_cast<uint64_t>(cap) + 1ull, static_cast<uint64_t>(last));
    if (cmp_wide(lhs, rhs) < 0) return Cause::Ok;
    return Cause::BadPrice;
}

struct WashRow {
    uint32_t acct{0};
    uint32_t group{0};
    uint32_t name{0};
    int64_t px{0};
    uint8_t side{0};
    uint8_t live{0};
};

PITLANE_HOT PITLANE_INLINE bool wash_hit(const WashRow* rows, int n, uint32_t acct, uint32_t group, uint32_t name, uint8_t side,
                     int64_t px) noexcept {
    if (!rows || n <= 0 || (side != 1 && side != 2) || px <= 0) return false;
    for (int i = 0; i < n; ++i) {
        const WashRow& row = rows[i];
        if (!row.live || row.name != name || row.side == side || row.px <= 0) continue;
        if (row.side != 1 && row.side != 2) continue;
        const bool same_acct = row.acct == acct;
        const bool same_group = group != 0 && row.group == group;
        if (!same_acct && !same_group) continue;
        if (side == 1 && px >= row.px && row.side == 2) return true;
        if (side == 2 && px <= row.px && row.side == 1) return true;
    }
    return false;
}

PITLANE_HOT PITLANE_INLINE Cause wash_cause(const WashRow* rows, int n, uint32_t acct, uint32_t group, uint32_t name,
                        uint8_t side, int64_t px) noexcept {
    return wash_hit(rows, n, acct, group, name, side, px) ? Cause::WashRisk : Cause::Ok;
}

// STP disposition. The library only lists resting rows; the caller cancels or rejects.
enum class WashAct : uint8_t { None = 0, RejectTake = 1, RejectRest = 2, RejectBoth = 3 };

struct WashHit {
    int row{-1};
    uint32_t acct{0};
    uint32_t name{0};
    int64_t px{0};
    uint8_t side{0};
};

inline int wash_plan(const WashRow* rows, int n, uint32_t acct, uint32_t group, uint32_t name, uint8_t side, int64_t px,
                     WashAct act, WashHit* out, int cap) noexcept {
    if (!rows || n <= 0 || !out || cap <= 0) return 0;
    if (act == WashAct::None || act == WashAct::RejectTake) return 0;
    int wrote = 0;
    for (int i = 0; i < n && wrote < cap; ++i) {
        const WashRow& row = rows[i];
        if (!row.live || row.name != name || row.side == side || row.px <= 0) continue;
        if (row.side != 1 && row.side != 2) continue;
        const bool same_acct = row.acct == acct;
        const bool same_group = group != 0 && row.group == group;
        if (!same_acct && !same_group) continue;
        const bool cross = (side == 1 && px >= row.px && row.side == 2) || (side == 2 && px <= row.px && row.side == 1);
        if (!cross) continue;
        out[wrote].row = i;
        out[wrote].acct = row.acct;
        out[wrote].name = row.name;
        out[wrote].px = row.px;
        out[wrote].side = row.side;
        ++wrote;
        if (act == WashAct::RejectRest) break;  // one resting counterparty is enough for RRO listing
    }
    return wrote;
}

// Market / unset limit: freeze at opposite touch. Limit > 0 wins.
inline int64_t freeze_px(bool buy, int64_t limit, int64_t bid, int64_t ask) noexcept {
    if (limit > 0) return limit;
    if (buy) return ask > 0 ? ask : 0;
    return bid > 0 ? bid : 0;
}

// Pre-trade seed readiness before an order may be placed.
inline bool acct_ready(const CashLine* cash, const HoldLine* hold) noexcept {
    return cash != nullptr && cash->live.load(std::memory_order_relaxed) == 1 && hold != nullptr &&
           hold->live.load(std::memory_order_relaxed) == 1;
}

inline Cause sell_room(const HoldLine& hold, int64_t qty) noexcept {
    if (qty <= 0) return Cause::BadQty;
    if (sellable_of(hold) < qty) return Cause::NoPos;
    return Cause::Ok;
}

}  // namespace pitlane
