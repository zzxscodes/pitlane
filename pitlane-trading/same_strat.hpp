#pragma once

// One factor strategy for the console's research replay, historical backtest,
// and the multi-process strategy seat. The object only sees quotes, the book,
// and insert_order. SameSession fills it on a tape. SameEngine publishes the
// same Intent on the desk, on that seat's ring when a seat is selected.

#include "pitlane/desk/ids.hpp"
#include "pitlane/study/factor.hpp"
#include "pitlane/study/mbo_tape.hpp"
#include "pitlane/study/samepath.hpp"

#include <cstdint>
#include <cstring>
#include <new>
#include <vector>

namespace trading_same {

struct FactorSpecIn {
    uint32_t name{0};
    uint32_t acct{1};
    uint8_t kind{static_cast<uint8_t>(pitlane::FactorKind::Momentum)};
    uint16_t window{16};
    int8_t sign{1};
    int64_t threshold_ppm{10};
    int64_t qty{1};
    int64_t cooldown_us{0};
    int64_t fee_ppm{0};
    int64_t cash{1000000};
};

struct FactorCurve {
    int64_t ts_us{0};
    int64_t equity{0};
};

// Single-instrument fill ledger shared by the console instance and the
// multi-process strategy seat. Fills are booked at average cost, so the
// strategy page can plot realized, unrealized and total PnL without reaching
// into the account-level PMS (which cannot attribute shared accounts).
struct FillBook {
    int64_t fill_qty{0};
    int64_t realized{0};
    int64_t net_pos{0};
    int64_t avg_cost{0};
    int64_t mark{0};

    static int64_t add_sat(int64_t a, int64_t b) noexcept {
        if (b > 0 && a > INT64_MAX - b) return INT64_MAX;
        if (b < 0 && a < INT64_MIN - b) return INT64_MIN;
        return a + b;
    }

    static int64_t mul_sat(int64_t a, int64_t b) noexcept {
        if (a == 0 || b == 0) return 0;
        const bool neg = (a < 0) != (b < 0);
        const uint64_t ua = a < 0 ? static_cast<uint64_t>(-(a + 1)) + 1u : static_cast<uint64_t>(a);
        const uint64_t ub = b < 0 ? static_cast<uint64_t>(-(b + 1)) + 1u : static_cast<uint64_t>(b);
        if (ua > static_cast<uint64_t>(INT64_MAX) / ub) return neg ? INT64_MIN : INT64_MAX;
        const int64_t v = static_cast<int64_t>(ua * ub);
        return neg ? -v : v;
    }

    void on_mark(int64_t px) noexcept {
        if (px > 0) mark = px;
    }

    void on_fill(int64_t qty, int64_t px, uint8_t side) noexcept {
        if (qty <= 0 || px <= 0) return;
        fill_qty = add_sat(fill_qty, qty);
        const bool buy = side == static_cast<uint8_t>(pitlane::Side::Buy);
        if (net_pos == 0) {
            net_pos = buy ? qty : -qty;
            avg_cost = px;
            return;
        }
        const bool same = (net_pos > 0) == buy;
        const int64_t absn = net_pos > 0 ? net_pos : -net_pos;
        if (same) {
            const int64_t total = absn + qty;
            const int64_t cost = add_sat(mul_sat(avg_cost, absn), mul_sat(px, qty));
            avg_cost = total > 0 ? cost / total : px;
            net_pos = buy ? total : -total;
            return;
        }
        const int64_t close_q = absn < qty ? absn : qty;
        if (net_pos > 0) realized = add_sat(realized, mul_sat(px - avg_cost, close_q));
        else realized = add_sat(realized, mul_sat(avg_cost - px, close_q));
        if (qty > close_q) {
            avg_cost = px;
            net_pos = buy ? (qty - close_q) : -(qty - close_q);
        } else {
            net_pos += buy ? qty : -qty;
            if (net_pos == 0) avg_cost = 0;
        }
    }

    int64_t unrealized() const noexcept {
        if (net_pos == 0 || mark <= 0 || avg_cost <= 0) return 0;
        const int64_t diff = mark - avg_cost;
        return net_pos > 0 ? mul_sat(diff, net_pos) : mul_sat(-diff, -net_pos);
    }

    int64_t pnl() const noexcept { return add_sat(realized, unrealized()); }
};

struct FactorRun {
    bool ok{false};
    int64_t orders{0};
    int64_t fills{0};
    int64_t fees{0};
    int64_t cash{0};
    int64_t realized{0};
    int64_t net_qty{0};
    int64_t equity{0};
    int64_t turnover{0};
    int64_t wins{0};
    int64_t round_trips{0};
    int64_t exposed{0};
    int64_t samples{0};
    int64_t first_us{0};
    int64_t last_us{0};
    int curve_n{0};
    FactorCurve curve[256]{};
};

// Momentum (and the other integer factors) on the quote mid. A buy takes the
// ask and a sell takes the bid, which is the same order the backtest matcher
// and the live seat both receive.
class FactorStrategy : public pitlane::SameStrategy {
public:
    pitlane::IdMint* mint{nullptr};
    uint32_t name{0};
    uint32_t acct{1};
    int64_t qty{1};
    int64_t threshold_ppm{10};
    int64_t cooldown_us{0};
    int8_t sign{1};
    uint8_t src{static_cast<uint8_t>(pitlane::Src::Auto)};
    int orders{0};
    int fills{0};
    int wins{0};
    int round_trips{0};
    int rejected{0};
    int exposed{0};
    int samples{0};
    int64_t turnover{0};
    int64_t last_open_px{0};
    uint8_t pos_side{0};
    uint64_t working{0};
    int64_t working_filled{0};
    int64_t working_px{0};
    uint8_t working_side{0};
    uint64_t last_order_tag{0};
    int64_t late_fill_left{0};
    uint8_t last_order_side{0};
    FillBook book{};
    uint64_t seq{1};
    int64_t last_emit{0};
    int64_t last_signal{0};
    int curve_n{0};
    FactorCurve curve[256]{};

    bool arm(uint8_t kind, uint16_t window) noexcept {
        if (ready_) return true;
        pitlane::FactorSpec spec{};
        spec.kind = kind;
        spec.window = window == 0 ? 2 : window;
        if (spec.window > 256) spec.window = 256;
        spec.scale = 1000000;
        if (!factor_.add(spec)) return false;
        ready_ = 1;
        return true;
    }

    void on_quote(const pitlane::Quote& q) override {
        if (name != 0 && q.name != name) return;
        if (q.bid_px > 0 && q.ask_px > 0 && q.bid_px > q.ask_px) return;
        int64_t mid = 0;
        if (q.bid_px > 0 && q.ask_px > 0) mid = (q.bid_px + q.ask_px) / 2;
        else if (q.last_px > 0) mid = q.last_px;
        if (mid <= 0) return;
        book.on_mark(mid);
        const int64_t now = now_us() > 0 ? now_us() : (q.local_us > 0 ? q.local_us : 1);
        (void)factor_.on_quote(q.bid_px, q.ask_px, q.bid_qty, q.ask_qty, now);
        (void)factor_.on_sample(mid, now);
        note_equity(now, mid);
        if (!ready_ || threshold_ppm <= 0 || qty <= 0 || working != 0) return;
        if (cooldown_us > 0 && last_emit > 0 && now - last_emit < cooldown_us) return;
        pitlane::FactorValue v{};
        if (!factor_.value(0, v) || !v.ready) return;
        const int64_t sig = sign < 0 ? -v.value : v.value;
        last_signal = sig;
        uint8_t side = 0;
        int64_t px = 0;
        if (sig >= threshold_ppm && pos_side != static_cast<uint8_t>(pitlane::Side::Buy) && q.ask_px > 0) {
            side = static_cast<uint8_t>(pitlane::Side::Buy);
            px = q.ask_px;
        } else if (sig <= -threshold_ppm && pos_side != static_cast<uint8_t>(pitlane::Side::Sell) && q.bid_px > 0) {
            side = static_cast<uint8_t>(pitlane::Side::Sell);
            px = q.bid_px;
        }
        if (side == 0) return;
        pitlane::Intent in{};
        in.tag = next_tag(now);
        if (in.tag == 0) return;
        in.name = q.name;
        in.acct = acct;
        in.px = px;
        in.qty = qty;
        in.stamp_us = now;
        in.side = side;
        in.act = static_cast<uint8_t>(pitlane::Act::Enter);
        in.style = static_cast<uint8_t>(pitlane::Style::Immediate);
        in.src = src;
        in.off = pitlane::Off::Open;
        if (!insert_order(in)) {
            ++rejected;
            return;
        }
        working = in.tag;
        working_filled = 0;
        working_px = 0;
        working_side = side;
        pos_side = side;
        last_emit = now;
        ++orders;
    }

    // A depth-only feed publishes MBO instead of quotes. The book has already
    // applied the note when this runs, so the top is the quote the same factor
    // sees on a quote tape; the strategy path stays identical.
    void on_mbo(const pitlane::MboNote& m) override {
        if (name == 0) name = m.name;
        if (m.name != name) return;
        int64_t bid = 0;
        int64_t bq = 0;
        int64_t ask = 0;
        int64_t aq = 0;
        if (!book_top(m.name, bid, bq, ask, aq)) return;
        if (bid <= 0 || ask <= 0 || ask < bid) return;
        pitlane::Quote q{};
        q.name = m.name;
        q.bid_px = bid;
        q.bid_qty = bq;
        q.ask_px = ask;
        q.ask_qty = aq;
        if (m.act == static_cast<uint8_t>(pitlane::BookAct::Trade) && m.px > 0) q.last_px = m.px;
        q.exch_us = m.stamp_us;
        q.local_us = m.stamp_us;
        on_quote(q);
    }

    void on_report(const pitlane::Report& r) override {
        const auto phase = static_cast<pitlane::Phase>(r.phase);
        if (phase == pitlane::Phase::Partial) {
            if (r.qty <= 0 || r.px <= 0) return;
            if (working != 0 && r.tag == working) {
                book.on_fill(r.qty, r.px, working_side);
                working_filled += r.qty;
                working_px = r.px;
                add_turnover(r.px, r.qty);
                return;
            }
            // Some venues deliver the terminal status before the trade event;
            // attach that late partial to the finished order so the fill
            // ledger still gets its price and quantity.
            if (last_order_tag != 0 && r.tag == last_order_tag && late_fill_left > 0) {
                const int64_t q = r.qty < late_fill_left ? r.qty : late_fill_left;
                book.on_fill(q, r.px, last_order_side);
                late_fill_left -= q;
                add_turnover(r.px, q);
                if (last_order_side == static_cast<uint8_t>(pitlane::Side::Buy) && last_open_px <= 0) last_open_px = r.px;
            }
            return;
        }
        if (working == 0 || r.tag != working) return;
        if (phase == pitlane::Phase::Filled) {
            const uint8_t side = working_side ? working_side : r.side;
            const int64_t total = r.qty > 0 ? r.qty : working_filled;
            const int64_t delta = total > working_filled ? total - working_filled : 0;
            const int64_t px = r.px > 0 ? r.px : working_px;
            if (delta > 0 && px > 0) {
                book.on_fill(delta, px, side);
                working_filled += delta;
                add_turnover(px, delta);
            }
            if (total > 0 || working_filled > 0) {
                ++fills;
                if (side == static_cast<uint8_t>(pitlane::Side::Sell) && last_open_px > 0 && px > last_open_px) ++wins;
                if (side == static_cast<uint8_t>(pitlane::Side::Buy) && px > 0) last_open_px = px;
                if (side == static_cast<uint8_t>(pitlane::Side::Sell) && last_open_px > 0) ++round_trips;
                last_order_tag = r.tag;
                last_order_side = side;
                late_fill_left = (px <= 0 && total > working_filled) ? total - working_filled : 0;
            }
            pos_side = side;
            working = 0;
            working_filled = 0;
            working_px = 0;
            return;
        }
        if (phase == pitlane::Phase::Cancelled || phase == pitlane::Phase::Expired) {
            const uint8_t side = working_side ? working_side : r.side;
            const int64_t px = r.px > 0 ? r.px : working_px;
            if (r.qty > working_filled && px > 0) {
                const int64_t delta = r.qty - working_filled;
                book.on_fill(delta, px, side);
                working_filled += delta;
                add_turnover(px, delta);
            }
            pos_side = 0;
            working = 0;
            working_filled = 0;
            working_px = 0;
            return;
        }
        if (phase == pitlane::Phase::Denied) {
            pos_side = 0;
            working = 0;
            working_filled = 0;
            working_px = 0;
        }
    }

private:
    void add_turnover(int64_t px, int64_t qty) noexcept {
        if (px <= 0 || qty <= 0 || px > INT64_MAX / qty) return;
        const int64_t notion = px * qty;
        if (turnover <= INT64_MAX - notion) turnover += notion;
    }

    uint64_t next_tag(int64_t now) noexcept {
        if (mint) {
            const int64_t sec = now > 0 ? now / 1000000 : 0;
            const uint64_t tag = mint->next(static_cast<int>(sec / 86400), static_cast<int>(sec % 86400));
            if (tag != 0) return tag;
        }
        if (seq == 0) seq = 1;
        return seq++;
    }

    void note_equity(int64_t now, int64_t mid) noexcept {
        ++samples;
        int64_t net = 0;
        int64_t held = 0;
        if (!net_qty(acct, name == 0 ? 0 : name, net) || !cash(acct, held)) {
            if (pos_side != 0) ++exposed;
            return;
        }
        if (net != 0) ++exposed;
        int64_t mark = 0;
        if (net > 0 && mid > 0 && net <= INT64_MAX / mid) mark = net * mid;
        else if (net < 0 && mid > 0) {
            const int64_t absq = net == INT64_MIN ? INT64_MAX : -net;
            if (absq <= INT64_MAX / mid) mark = -(absq * mid);
        }
        int64_t eq = held;
        if ((mark >= 0 && eq <= INT64_MAX - mark) || (mark < 0 && eq >= INT64_MIN - mark)) eq += mark;
        if (curve_n < 255) {
            curve[curve_n].ts_us = now;
            curve[curve_n].equity = eq;
            ++curve_n;
        } else {
            curve[255].ts_us = now;
            curve[255].equity = eq;
            curve_n = 256;
        }
    }

    pitlane::FactorEngine<1, 256> factor_{};
    uint8_t ready_{0};
};

// Signal consumer for the multi-process seat. The signal process computes the
// same integer factors once and publishes bars on the desk broadcast lane; this
// strategy only applies the operator's sign and threshold and sends the order.
// It keeps the latest touch from the quote mirror so a bar can price the trade.
class SignalStrategy : public pitlane::SameStrategy {
public:
    pitlane::IdMint* mint{nullptr};
    uint32_t name{0};
    uint32_t acct{1};
    int64_t qty{1};
    int64_t threshold_ppm{10};
    int64_t cooldown_us{0};
    int8_t sign{1};
    uint8_t src{static_cast<uint8_t>(pitlane::Src::Auto)};
    int orders{0};
    int fills{0};
    int wins{0};
    int round_trips{0};
    int rejected{0};
    int exposed{0};
    int samples{0};
    int bars{0};
    int64_t turnover{0};
    int64_t last_open_px{0};
    int64_t last_signal{0};
    int64_t bid_px{0};
    int64_t ask_px{0};
    int64_t last_px{0};
    uint8_t pos_side{0};
    uint64_t working{0};
    int64_t working_filled{0};
    int64_t working_px{0};
    uint8_t working_side{0};
    uint64_t last_order_tag{0};
    int64_t late_fill_left{0};
    uint8_t last_order_side{0};
    FillBook book{};
    uint64_t seq{1};
    int64_t last_emit{0};
    int curve_n{0};
    FactorCurve curve[256]{};

    void on_quote(const pitlane::Quote& q) override {
        if (name != 0 && q.name != name) return;
        if (q.bid_px > 0 && q.ask_px > 0 && q.bid_px > q.ask_px) return;
        if (q.bid_px > 0) bid_px = q.bid_px;
        if (q.ask_px > 0) ask_px = q.ask_px;
        if (q.last_px > 0) last_px = q.last_px;
        int64_t mid = 0;
        if (bid_px > 0 && ask_px > 0) mid = (bid_px + ask_px) / 2;
        else if (last_px > 0) mid = last_px;
        if (mid <= 0) return;
        book.on_mark(mid);
        const int64_t now = q.local_us > 0 ? q.local_us : (now_us() > 0 ? now_us() : 1);
        note_equity(now, mid);
    }

    void on_signal(const pitlane::SigNote& s) override {
        if (name != 0 && s.name != name) return;
        if (name == 0) name = s.name;
        ++bars;
        const int64_t sig = sign < 0 ? -s.value : s.value;
        last_signal = sig;
        if (s.value == 0 || threshold_ppm <= 0 || qty <= 0 || working != 0) return;
        const int64_t now = s.stamp_us > 0 ? s.stamp_us : now_us();
        if (now <= 0) return;
        if (cooldown_us > 0 && last_emit > 0 && now - last_emit < cooldown_us) return;
        uint8_t side = 0;
        int64_t px = 0;
        if (sig >= threshold_ppm && pos_side != static_cast<uint8_t>(pitlane::Side::Buy) && ask_px > 0) {
            side = static_cast<uint8_t>(pitlane::Side::Buy);
            px = ask_px;
        } else if (sig <= -threshold_ppm && pos_side != static_cast<uint8_t>(pitlane::Side::Sell) && bid_px > 0) {
            side = static_cast<uint8_t>(pitlane::Side::Sell);
            px = bid_px;
        }
        if (side == 0) return;
        pitlane::Intent in{};
        in.tag = next_tag(now);
        if (in.tag == 0) return;
        in.name = s.name;
        in.acct = acct;
        in.px = px;
        in.qty = qty;
        in.stamp_us = now;
        in.side = side;
        in.act = static_cast<uint8_t>(pitlane::Act::Enter);
        in.style = static_cast<uint8_t>(pitlane::Style::Immediate);
        in.src = src;
        in.off = pitlane::Off::Open;
        if (!insert_order(in)) {
            ++rejected;
            return;
        }
        working = in.tag;
        working_filled = 0;
        working_px = 0;
        working_side = side;
        pos_side = side;
        last_emit = now;
        ++orders;
    }

    void on_report(const pitlane::Report& r) override {
        const auto phase = static_cast<pitlane::Phase>(r.phase);
        if (phase == pitlane::Phase::Partial) {
            if (r.qty <= 0 || r.px <= 0) return;
            if (working != 0 && r.tag == working) {
                book.on_fill(r.qty, r.px, working_side);
                working_filled += r.qty;
                working_px = r.px;
                add_turnover(r.px, r.qty);
                return;
            }
            // Some venues deliver the terminal status before the trade event;
            // attach that late partial to the finished order so the fill
            // ledger still gets its price and quantity.
            if (last_order_tag != 0 && r.tag == last_order_tag && late_fill_left > 0) {
                const int64_t q = r.qty < late_fill_left ? r.qty : late_fill_left;
                book.on_fill(q, r.px, last_order_side);
                late_fill_left -= q;
                add_turnover(r.px, q);
                if (last_order_side == static_cast<uint8_t>(pitlane::Side::Buy) && last_open_px <= 0) last_open_px = r.px;
            }
            return;
        }
        if (working == 0 || r.tag != working) return;
        if (phase == pitlane::Phase::Filled) {
            const uint8_t side = working_side ? working_side : r.side;
            const int64_t total = r.qty > 0 ? r.qty : working_filled;
            const int64_t delta = total > working_filled ? total - working_filled : 0;
            const int64_t px = r.px > 0 ? r.px : working_px;
            if (delta > 0 && px > 0) {
                book.on_fill(delta, px, side);
                working_filled += delta;
                add_turnover(px, delta);
            }
            if (total > 0 || working_filled > 0) {
                ++fills;
                if (side == static_cast<uint8_t>(pitlane::Side::Sell) && last_open_px > 0 && px > last_open_px) ++wins;
                if (side == static_cast<uint8_t>(pitlane::Side::Buy) && px > 0) last_open_px = px;
                if (side == static_cast<uint8_t>(pitlane::Side::Sell) && last_open_px > 0) ++round_trips;
                last_order_tag = r.tag;
                last_order_side = side;
                late_fill_left = (px <= 0 && total > working_filled) ? total - working_filled : 0;
            }
            pos_side = side;
            working = 0;
            working_filled = 0;
            working_px = 0;
            return;
        }
        if (phase == pitlane::Phase::Cancelled || phase == pitlane::Phase::Expired) {
            const uint8_t side = working_side ? working_side : r.side;
            const int64_t px = r.px > 0 ? r.px : working_px;
            if (r.qty > working_filled && px > 0) {
                const int64_t delta = r.qty - working_filled;
                book.on_fill(delta, px, side);
                working_filled += delta;
                add_turnover(px, delta);
            }
            pos_side = 0;
            working = 0;
            working_filled = 0;
            working_px = 0;
            return;
        }
        if (phase == pitlane::Phase::Denied) {
            pos_side = 0;
            working = 0;
            working_filled = 0;
            working_px = 0;
        }
    }

private:
    void add_turnover(int64_t px, int64_t qty) noexcept {
        if (px <= 0 || qty <= 0 || px > INT64_MAX / qty) return;
        const int64_t notion = px * qty;
        if (turnover <= INT64_MAX - notion) turnover += notion;
    }

    uint64_t next_tag(int64_t now) noexcept {
        if (mint) {
            const int64_t sec = now > 0 ? now / 1000000 : 0;
            const uint64_t tag = mint->next(static_cast<int>(sec / 86400), static_cast<int>(sec % 86400));
            if (tag != 0) return tag;
        }
        if (seq == 0) seq = 1;
        return seq++;
    }

    void note_equity(int64_t now, int64_t mid) noexcept {
        ++samples;
        int64_t net = 0;
        int64_t held = 0;
        if (!net_qty(acct, name == 0 ? 0 : name, net) || !cash(acct, held)) {
            if (pos_side != 0) ++exposed;
            return;
        }
        if (net != 0) ++exposed;
        int64_t mark = 0;
        if (net > 0 && mid > 0 && net <= INT64_MAX / mid) mark = net * mid;
        else if (net < 0 && mid > 0) {
            const int64_t absq = net == INT64_MIN ? INT64_MAX : -net;
            if (absq <= INT64_MAX / mid) mark = -(absq * mid);
        }
        int64_t eq = held;
        if ((mark >= 0 && eq <= INT64_MAX - mark) || (mark < 0 && eq >= INT64_MIN - mark)) eq += mark;
        if (curve_n < 255) {
            curve[curve_n].ts_us = now;
            curve[curve_n].equity = eq;
            ++curve_n;
        } else {
            curve[255].ts_us = now;
            curve[255].equity = eq;
            curve_n = 256;
        }
    }
};

inline pitlane::Quote quote_from_lite(const pitlane::QuoteLite& lite, int64_t now) noexcept {
    pitlane::Quote q{};
    q.name = lite.name;
    q.bid_px = lite.bid_px;
    q.ask_px = lite.ask_px;
    q.last_px = lite.last_px > 0 ? lite.last_px : (lite.bid_px > 0 && lite.ask_px > 0 ? (lite.bid_px + lite.ask_px) / 2 : 0);
    q.bid_qty = 1;
    q.ask_qty = 1;
    q.exch_us = now > 0 ? now : 1;
    q.local_us = q.exch_us;
    return q;
}

// One pass over the seat's broadcast cursors. The strategy process and the
// multi-process test both call this, so the console path is the one under test.
template <class Eng>
inline int poll_seat(pitlane::Desk& desk, Eng& eng,
                     typename pitlane::BroadcastRing<pitlane::QuoteLite, pitlane::kQuoteLiteCap>::Reader& quotes,
                     typename pitlane::BroadcastRing<pitlane::MboNote, pitlane::kMboCap>::Reader& mbo,
                     typename pitlane::BroadcastRing<pitlane::SigNote, pitlane::kSigCap>::Reader& signals,
                     typename pitlane::BroadcastRing<pitlane::Report, pitlane::kReportCap>::Reader& reports,
                     int64_t now) noexcept {
    int moved = 0;
    pitlane::QuoteLite lite{};
    while (desk.quote_lites.read(quotes, lite)) {
        ++moved;
        eng.replay_quote(quote_from_lite(lite, now));
    }
    pitlane::MboNote note{};
    while (desk.mbo.read(mbo, note)) {
        ++moved;
        eng.replay_mbo(note);
    }
    pitlane::SigNote sig{};
    while (desk.signals.read(signals, sig)) {
        ++moved;
        eng.replay_signal(sig);
    }
    pitlane::Report rep{};
    while (desk.strat_reports.read(reports, rep)) {
        ++moved;
        eng.replay_report(rep);
    }
    return moved;
}

// One replay session shared by the cold-path runs: the quote backtest, the
// snapshot/MBO replay, and the research tape builder. Jobs run one at a time on
// the worker thread, so a single static session keeps the footprint flat.
using FactorSim = pitlane::SameSession<2, 256, 64, 32, 128>;

struct FactorSimStore {
    alignas(FactorSim) unsigned char mem[sizeof(FactorSim)]{};
    FactorSim* live{nullptr};
    ~FactorSimStore() { close(); }
    void close() noexcept {
        if (!live) return;
        live->~FactorSim();
        live = nullptr;
    }
};

inline FactorSimStore& factor_sim_store() noexcept {
    static FactorSimStore store;
    return store;
}

inline FactorSim* factor_sim_open(const pitlane::SameCfg& cfg) noexcept {
    FactorSimStore& store = factor_sim_store();
    store.close();
    store.live = new (store.mem) FactorSim(cfg);
    return store.live;
}

inline void factor_sim_close() noexcept { factor_sim_store().close(); }

// Turns an MBO tape into quote rows for the research grid. It replays through
// the same SameSession the backtest uses, so snapshots, prints and the
// strategy-local book behave exactly as in the replay.
class MboQuoteSink : public pitlane::SameStrategy {
public:
    std::vector<pitlane::Quote>* out{nullptr};
    uint32_t want{0};
    int max_rows{8192};
    int64_t first_us{0};
    int64_t last_us{0};

    void on_quote(const pitlane::Quote& q) override { capture(q); }

    void on_mbo(const pitlane::MboNote& m) override {
        int64_t bid = 0;
        int64_t bq = 0;
        int64_t ask = 0;
        int64_t aq = 0;
        if (!book_top(m.name, bid, bq, ask, aq)) return;
        if (bid <= 0 || ask <= 0 || ask < bid) return;
        pitlane::Quote q{};
        q.name = m.name;
        q.bid_px = bid;
        q.bid_qty = bq;
        q.ask_px = ask;
        q.ask_qty = aq;
        if (m.act == static_cast<uint8_t>(pitlane::BookAct::Trade) && m.px > 0) q.last_px = m.px;
        q.exch_us = m.stamp_us;
        q.local_us = m.stamp_us;
        capture(q);
    }

private:
    void capture(const pitlane::Quote& q) noexcept {
        if (!out) return;
        if (want != 0 && q.name != want) return;
        if (static_cast<int>(out->size()) >= max_rows) return;
        pitlane::Quote row = q;
        if (row.last_px <= 0 && row.bid_px > 0 && row.ask_px > 0) row.last_px = (row.bid_px + row.ask_px) / 2;
        if (first_us == 0) first_us = row.local_us;
        last_us = row.local_us;
        out->push_back(row);
    }
};

// Quote rows from a recorded MBO tape, bounded so the research grid stays a
// cold-path job. Returns false when the file is not a readable MBO tape.
inline bool load_mbo_quotes(const char* path, uint32_t want_name, std::vector<pitlane::Quote>& out,
                            int64_t* first_us = nullptr, int64_t* last_us = nullptr, int max_rows = 8192) noexcept {
    out.clear();
    pitlane::MboTapeReader reader;
    if (!reader.open(path)) return false;
    pitlane::MboTapeMeta meta{};
    if (!reader.meta(meta) || meta.rows == 0) return false;
    pitlane::SameCfg cfg{};
    cfg.mode = pitlane::RunMode::FastBacktest;
    cfg.fill = pitlane::FillMode::Instant;
    cfg.cash = 1;
    cfg.tick = 1;
    FactorSim* sim = factor_sim_open(cfg);
    if (!sim) return false;
    MboQuoteSink sink;
    sink.out = &out;
    sink.want = want_name;
    sink.max_rows = max_rows > 0 ? max_rows : 1;
    sim->bind(sink);
    const bool ran = reader.replay(0, *sim);
    factor_sim_close();
    if (first_us) *first_us = sink.first_us;
    if (last_us) *last_us = sink.last_us;
    return ran && !out.empty();
}

inline bool run_factor_tape(const pitlane::Quote* tape, int n, const FactorSpecIn& spec, FactorRun& out) noexcept {
    out = FactorRun{};
    if (!tape || n < 2) return false;
    pitlane::SameCfg cfg{};
    cfg.mode = pitlane::RunMode::FastBacktest;
    cfg.fill = pitlane::FillMode::Instant;
    cfg.cash = spec.cash > 0 ? spec.cash : 1;
    cfg.fee_ppm = spec.fee_ppm > 0 ? spec.fee_ppm : 0;
    cfg.tick = 1;
    cfg.allow_short = 1;
    FactorSim* sim = factor_sim_open(cfg);
    if (!sim) return false;
    FactorStrategy strat;
    strat.name = spec.name;
    strat.acct = spec.acct == 0 ? 1 : spec.acct;
    strat.qty = spec.qty;
    strat.threshold_ppm = spec.threshold_ppm;
    strat.cooldown_us = spec.cooldown_us;
    strat.sign = spec.sign;
    if (!strat.arm(spec.kind, spec.window)) {
        factor_sim_close();
        return false;
    }
    sim->bind(strat);

    std::vector<pitlane::SameEvent> ev;
    ev.reserve(static_cast<std::size_t>(n > 8192 ? 8192 : n));
    const int step = n > 8192 ? n / 8192 : 1;
    uint32_t only = spec.name;
    for (int i = 0; i < n; i += step) {
        const pitlane::Quote& q = tape[i];
        if (q.bid_px <= 0 || q.ask_px <= 0 || q.ask_px < q.bid_px) continue;
        if (only == 0) only = q.name;
        if (q.name != only) continue;
        const int64_t local = q.local_us > 0 ? q.local_us : static_cast<int64_t>(ev.size() + 1);
        const int64_t exch = q.exch_us > 0 ? q.exch_us : local;
        if (!ev.empty() && (exch < ev.back().exch_us || local < ev.back().local_us || local < exch)) continue;
        ev.push_back(pitlane::same_quote(q.name, q.bid_px, q.bid_qty > 0 ? q.bid_qty : 1, q.ask_px,
                                         q.ask_qty > 0 ? q.ask_qty : 1, q.last_px > 0 ? q.last_px : (q.bid_px + q.ask_px) / 2,
                                         exch, local));
        if (static_cast<int>(ev.size()) >= 8192) break;
    }
    if (ev.size() < 2) {
        factor_sim_close();
        return false;
    }
    strat.name = only;
    const bool ran = sim->run(ev.data(), static_cast<int>(ev.size()));
    const pitlane::SameStats st = sim->stats(strat.acct);
    out.ok = ran;
    out.orders = strat.orders;
    out.fills = st.fills;
    out.fees = st.fees;
    out.cash = st.cash;
    out.realized = st.realized;
    out.net_qty = st.net_qty;
    out.equity = st.equity;
    out.turnover = strat.turnover;
    out.wins = strat.wins;
    out.round_trips = strat.round_trips;
    out.exposed = strat.exposed;
    out.samples = strat.samples;
    out.first_us = ev.front().local_us;
    out.last_us = ev.back().local_us;
    out.curve_n = strat.curve_n;
    if (out.curve_n > 256) out.curve_n = 256;
    for (int i = 0; i < out.curve_n; ++i) out.curve[i] = strat.curve[i];
    factor_sim_close();
    return ran;
}

// Backtest on a recorded market-by-order tape. Same factor strategy, same
// SameSession, but the book is filled by the venue's own snapshots and
// add/modify/cancel/trade messages and the fill model is the queue matcher, so
// a recorded depth tape replays with the same semantics as the strategy seat.
inline bool run_factor_mbo_tape(const char* path, const FactorSpecIn& spec, FactorRun& out) noexcept {
    out = FactorRun{};
    if (!path || !path[0]) return false;
    pitlane::MboTapeReader reader;
    if (!reader.open(path)) return false;
    pitlane::MboTapeMeta meta{};
    if (!reader.meta(meta) || meta.rows < 2) return false;
    pitlane::SameCfg cfg{};
    cfg.mode = pitlane::RunMode::FastBacktest;
    cfg.fill = pitlane::FillMode::FullMatcher;
    cfg.cash = spec.cash > 0 ? spec.cash : 1;
    cfg.fee_ppm = spec.fee_ppm > 0 ? spec.fee_ppm : 0;
    cfg.tick = 1;
    cfg.allow_short = 1;
    FactorSim* sim = factor_sim_open(cfg);
    if (!sim) return false;
    FactorStrategy strat;
    strat.name = spec.name;
    strat.acct = spec.acct == 0 ? 1 : spec.acct;
    strat.qty = spec.qty;
    strat.threshold_ppm = spec.threshold_ppm;
    strat.cooldown_us = spec.cooldown_us;
    strat.sign = spec.sign;
    if (!strat.arm(spec.kind, spec.window)) {
        factor_sim_close();
        return false;
    }
    sim->bind(strat);

    const bool ran = reader.replay(0, *sim);
    const pitlane::SameStats st = sim->stats(strat.acct);
    out.ok = ran;
    out.orders = strat.orders;
    out.fills = st.fills;
    out.fees = st.fees;
    out.cash = st.cash;
    out.realized = st.realized;
    out.net_qty = st.net_qty;
    out.equity = st.equity;
    out.turnover = strat.turnover;
    out.wins = strat.wins;
    out.round_trips = strat.round_trips;
    out.exposed = strat.exposed;
    out.samples = strat.samples;
    out.first_us = meta.first_us;
    out.last_us = meta.last_us;
    out.curve_n = strat.curve_n;
    if (out.curve_n > 256) out.curve_n = 256;
    for (int i = 0; i < out.curve_n; ++i) out.curve[i] = strat.curve[i];
    factor_sim_close();
    return ran;
}

}  // namespace trading_same
