#pragma once

// Cross-market A/H premium with dividend adjustment.
//
// Two listings of the same company trade in different currencies. When the H
// line goes ex-dividend, its price drops by the cash amount and is diluted by
// any bonus shares, so the A price is adjusted by the same economics before
// the two are compared: adjusted A = (A - cash) / (1 + bonus). A cash amount
// and a bonus ratio are signed, which lets an A-side event be passed in with
// negative values. The premium is adjusted A over H times the H-to-A quote, in
// ppm.
//
// A pair table is fixed. A common-session gate skips days when only one market
// trades, and a carry box holds PnL from a single-sided day until the next day
// both markets trade. An aggregate track keeps the equal-weight premium so the
// console can draw a history without storing every pair.

#include "pitlane/book/calendar.hpp"
#include "pitlane/clear/fx.hpp"

#include <cstdint>

namespace pitlane {

inline constexpr int64_t kAhPpm = 1000000;
inline constexpr int64_t kAhPxScale = 10000;
inline constexpr int kAhMaxPairs = 128;

// Adjusted A price after an H-side (or signed A-side) event.
// Returns 0 when the inputs cannot produce a price.
inline int64_t ah_adjust_a(int64_t a_px, int64_t cash_px, int64_t bonus_ppm) noexcept {
    if (a_px <= 0) return 0;
    const int64_t den = fx_detail::sat_add(kAhPpm, bonus_ppm);
    if (den <= 0) return 0;
    const int64_t net = a_px - cash_px;
    if (net <= 0) return 0;
    return fx_detail::mul_div(net, kAhPpm, den);
}

// Adjusted A over (H times the H-to-A quote), in ppm.
inline int64_t ah_premium_ppm(int64_t a_adj_px, int64_t h_px, int64_t fx_ppm) noexcept {
    if (a_adj_px <= 0 || h_px <= 0 || fx_ppm <= 0) return 0;
    const int64_t h_in_a = fx_detail::mul_div(h_px, fx_ppm, kAhPpm);
    if (h_in_a <= 0) return 0;
    return fx_detail::mul_div(a_adj_px, kAhPpm, h_in_a);
}

struct AhPair {
    uint32_t a{0};
    uint32_t h{0};
    int64_t a_px{0};
    int64_t h_px{0};
    int64_t fx_ppm{kAhPpm};   // A currency units per one H currency unit
    int64_t cash_px{0};       // per-share cash, A price scale
    int64_t bonus_ppm{0};     // bonus shares per share, ppm; signed
    int64_t a_adj{0};
    int64_t premium_ppm{0};
    int64_t prev_premium_ppm{0};
    bool active{false};
};

inline void ah_recompute(AhPair& p) noexcept {
    p.a_adj = ah_adjust_a(p.a_px, p.cash_px, p.bonus_ppm);
    p.premium_ppm = ah_premium_ppm(p.a_adj, p.h_px, p.fx_ppm);
}

// Fixed pair table, indexed by A name.
class AhBook {
public:
    void clear() noexcept {
        n_ = 0;
        for (int i = 0; i < kAhMaxPairs; ++i) pairs_[i] = AhPair{};
    }

    int size() const noexcept { return n_; }
    const AhPair* at(int i) const noexcept { return i >= 0 && i < n_ ? &pairs_[i] : nullptr; }
    AhPair* at(int i) noexcept { return i >= 0 && i < n_ ? &pairs_[i] : nullptr; }

    bool set(uint32_t a, uint32_t h, int64_t fx_ppm = kAhPpm) noexcept {
        if (a == 0 || h == 0) return false;
        AhPair* p = find(a);
        if (!p) {
            if (n_ >= kAhMaxPairs) return false;
            p = &pairs_[n_++];
            *p = AhPair{};
            p->a = a;
        }
        p->h = h;
        if (fx_ppm > 0) p->fx_ppm = fx_ppm;
        p->active = true;
        return true;
    }

    bool quote(uint32_t a, int64_t a_px, int64_t h_px = 0) noexcept {
        AhPair* p = find(a);
        if (!p) return false;
        if (a_px > 0) p->a_px = a_px;
        if (h_px > 0) p->h_px = h_px;
        p->prev_premium_ppm = p->premium_ppm;
        ah_recompute(*p);
        return true;
    }

    bool set_fx(uint32_t a, int64_t fx_ppm) noexcept {
        AhPair* p = find(a);
        if (!p || fx_ppm <= 0) return false;
        p->fx_ppm = fx_ppm;
        p->prev_premium_ppm = p->premium_ppm;
        ah_recompute(*p);
        return true;
    }

    // Positive cash and bonus apply to an H event; negative values apply to an
    // A event.
    bool set_dividend(uint32_t a, int64_t cash_px, int64_t bonus_ppm) noexcept {
        AhPair* p = find(a);
        if (!p) return false;
        p->cash_px = cash_px;
        p->bonus_ppm = bonus_ppm;
        p->prev_premium_ppm = p->premium_ppm;
        ah_recompute(*p);
        return true;
    }

    bool premium(uint32_t a, int64_t& out) const noexcept {
        const AhPair* p = find(a);
        if (!p || p->premium_ppm <= 0) return false;
        out = p->premium_ppm;
        return true;
    }

    int64_t premium_ppm(uint32_t a) const noexcept {
        const AhPair* p = find(a);
        return p ? p->premium_ppm : 0;
    }

    // Equal-weight premium over pairs with both quotes and a positive price.
    int64_t average_premium_ppm(int32_t* counted = nullptr) const noexcept {
        int64_t sum = 0;
        int n = 0;
        for (int i = 0; i < n_; ++i) {
            const AhPair& p = pairs_[i];
            if (!p.active || p.premium_ppm <= 0) continue;
            sum = fx_detail::sat_add(sum, p.premium_ppm);
            ++n;
        }
        if (counted) *counted = n;
        return n > 0 ? sum / n : 0;
    }

    AhPair* find(uint32_t a) noexcept {
        for (int i = 0; i < n_; ++i) {
            if (pairs_[i].a == a) return &pairs_[i];
        }
        return nullptr;
    }

    const AhPair* find(uint32_t a) const noexcept {
        for (int i = 0; i < n_; ++i) {
            if (pairs_[i].a == a) return &pairs_[i];
        }
        return nullptr;
    }

private:
    AhPair pairs_[kAhMaxPairs]{};
    int n_{0};
};

enum AhDay : uint8_t {
    kAhDayNone = 0,
    kAhDayA = 1,
    kAhDayH = 2,
    kAhDayBoth = 3,
};

inline AhDay ah_day(bool a_open, bool h_open) noexcept {
    return static_cast<AhDay>((a_open ? kAhDayA : 0) | (h_open ? kAhDayH : 0));
}

inline bool ah_common(AhDay d) noexcept { return d == kAhDayBoth; }

// Two calendars and the questions the pair valuation asks of them.
class AhCalendar {
public:
    bool add_a(int ymd) noexcept { return closed_a_.add(ymd); }
    bool add_h(int ymd) noexcept { return closed_h_.add(ymd); }
    bool add_both(int ymd) noexcept { return closed_a_.add(ymd) && closed_h_.add(ymd); }

    bool a_open(int ymd) const noexcept { return ymd_valid(ymd) && !is_weekend(ymd) && !closed_a_.has(ymd); }
    bool h_open(int ymd) const noexcept { return ymd_valid(ymd) && !is_weekend(ymd) && !closed_h_.has(ymd); }
    AhDay day(int ymd) const noexcept { return ah_day(a_open(ymd), h_open(ymd)); }
    bool both(int ymd) const noexcept { return ah_common(day(ymd)); }

    int next_both(int ymd) const noexcept {
        int d = ymd_valid(ymd) ? ymd : 0;
        for (int i = 0; i < 32 && d > 0; ++i) {
            d = shift_ymd(d, 1);
            if (both(d)) return d;
        }
        return 0;
    }

private:
    ClosedDays closed_a_{};
    ClosedDays closed_h_{};
};

// Holds PnL from a single-sided day until both markets trade. A common day
// flushes the carry into `out` and returns true.
struct AhCarry {
    int64_t pending{0};
    int32_t days{0};

    bool push(int64_t pnl, AhDay day, int64_t& out) noexcept {
        if (day == kAhDayBoth) {
            out = fx_detail::sat_add(pending, pnl);
            pending = 0;
            days = 0;
            return true;
        }
        pending = fx_detail::sat_add(pending, pnl);
        ++days;
        out = 0;
        return false;
    }

    void clear() noexcept {
        pending = 0;
        days = 0;
    }
};

struct AhPoint {
    int64_t us{0};
    int64_t premium_ppm{0};
    int32_t pairs{0};
};

// Fixed ring of aggregate premium samples. A repeated timestamp replaces the
// tail.
template <int Cap = 256>
class AhTrack {
public:
    static_assert(Cap >= 2 && (Cap & (Cap - 1)) == 0, "ah track capacity");

    void clear() noexcept {
        head_ = 0;
        n_ = 0;
    }

    int size() const noexcept { return n_; }

    bool push(const AhPoint& p) noexcept {
        if (p.us <= 0 || p.premium_ppm <= 0 || p.pairs <= 0) return false;
        if (n_ > 0) {
            const AhPoint& last = at(n_ - 1);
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

    AhPoint at(int i) const noexcept {
        const int start = (head_ + Cap - n_) % Cap;
        return buf_[(start + i) % Cap];
    }

    int since(int64_t since_us, AhPoint* out, int cap) const noexcept {
        if (!out || cap <= 0) return 0;
        int k = 0;
        for (int i = 0; i < n_ && k < cap; ++i) {
            const AhPoint p = at(i);
            if (p.us >= since_us) out[k++] = p;
        }
        return k;
    }

private:
    AhPoint buf_[Cap]{};
    int head_{0};
    int n_{0};
};

}  // namespace pitlane
