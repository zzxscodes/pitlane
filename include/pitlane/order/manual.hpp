#pragma once

// Manual execution: direct orders, target-position baskets, and TWAP algos.
// Every path builds an Intent and hands it to the same send callback the
// strategy uses, so OMS, PMS, and the id mint stay one ledger.

#include "pitlane/desk/codec.hpp"
#include "pitlane/desk/ids.hpp"
#include "pitlane/desk/types.hpp"
#include "pitlane/ops/command.hpp"
#include "pitlane/util/hint.hpp"

#include <cstdint>
#include <ctime>

namespace pitlane {

struct ManualQuote {
    int64_t bid{0};
    int64_t ask{0};
};

using ManualTopFn = void (*)(void* user, uint32_t name, ManualQuote& out);

class ManualBook {
public:
    static constexpr int kBaskets = 2;
    static constexpr int kAlgos = 4;
    static constexpr int kAlgoCurve = 16;   // compact curve points accepted from the caller
    static constexpr int kAlgoPoints = 240; // expanded schedule points (minute grid)
    static constexpr int kAlgoSegs = 64;    // sparse execution windows

    // Returns 0 accepted, 1 risk rejected, 2 transport or capacity failure.
    using SendFn = int (*)(void* user, const Intent& in);
    // Signed net position of one name from the shared PMS.
    using NetFn = int64_t (*)(void* user, uint32_t acct, uint32_t name);
    // CloseStyle: 1 when the counter splits today from yesterday (SHFE/INE).
    // CloseQty: today's closable quantity on the side the order reduces.
    using CloseStyleFn = int8_t (*)(void* user, uint32_t acct, uint32_t name);
    using CloseQtyFn = int64_t (*)(void* user, uint32_t acct, uint32_t name, uint8_t side);

    void open(IdMint* mint, SendFn send, void* user, ManualTopFn top, void* top_user, NetFn net = nullptr,
              void* net_user = nullptr) noexcept {
        mint_ = mint;
        send_ = send;
        send_user_ = user;
        top_ = top;
        top_user_ = top_user;
        net_ = net;
        net_user_ = net_user;
        for (int i = 0; i < kBaskets; ++i) basket_[i] = Basket{};
        for (int i = 0; i < kAlgos; ++i) algo_[i] = Algo{};
    }

    void set_close(CloseStyleFn style, CloseQtyFn today_qty, void* user) noexcept {
        close_style_ = style;
        close_qty_ = today_qty;
        close_user_ = user;
    }

    void set_account(uint32_t acct) noexcept { acct_ = acct; }

    int direct(uint32_t acct, uint32_t name, uint8_t side, int64_t qty, int64_t px, int64_t now_us,
               Off off = Off::Open, uint64_t* tag_out = nullptr, Biz biz = Biz::Trade, uint8_t hedge = 0,
               int8_t px_mode = 0, uint8_t style = static_cast<uint8_t>(Style::Immediate)) noexcept {
        if (!biz_directional(biz) || !known_side(side) || qty <= 0 || name == 0) return kOpsBadReq;
        if (!off_known(off)) return kOpsBadReq;
        if (hedge > static_cast<uint8_t>(Hedge::Covered) || px_mode < 0 ||
            px_mode > static_cast<int8_t>(PxMode::OwnBest) || style < static_cast<uint8_t>(Style::Day) ||
            style > static_cast<uint8_t>(Style::Gtc)) {
            return kOpsBadReq;
        }
        // A priced ticket keeps its limit. A ticket that asks the venue to price
        // it (market, opponent best, own best) must reach the gateway with that
        // mode intact: the counter resolves it against the book it is about to
        // trade. Resolving here and then also at the venue would pin an
        // own-best buy to the bid and a sell to the ask, and leave a market
        // order no market flag at all. The quote is only a fallback so risk can
        // size the order.
        int64_t ref_px = px;
        if (ref_px <= 0) {
            ManualQuote q{};
            if (top_) top_(top_user_, name, q);
            ref_px = side == static_cast<uint8_t>(Side::Buy) ? q.ask : q.bid;
        }
        if (ref_px <= 0) return kOpsBadReq;
        const uint64_t tag = next_tag(now_us);
        if (tag == 0) return kOpsBusy;
        Intent in{};
        in.tag = tag;
        in.name = name;
        in.acct = acct;
        in.px = ref_px;
        in.qty = qty;
        in.stamp_us = now_us;
        in.side = side;
        in.act = static_cast<uint8_t>(Act::Enter);
        in.style = style;
        in.off = off;
        in.biz = static_cast<uint8_t>(biz);
        in.hedge = hedge;
        in.px_mode = px_mode;
        const int rc = send_ ? send_(send_user_, in) : 2;
        if (rc == 0 && tag_out) *tag_out = tag;
        return rc == 0 ? kOpsOk : (rc == 1 ? kOpsRisk : kOpsBusy);
    }

    // Target positions. A negative target is a short or a full close.
    int basket_open(uint64_t id, const OpsLeg* legs, int n, int64_t now_us, uint32_t acct = 0) noexcept {
        if (id == 0 || !legs || n <= 0 || n > kOpsBasketLegs) return kOpsBadReq;
        int slot = -1;
        for (int i = 0; i < kBaskets; ++i) {
            if (!basket_[i].active) {
                slot = i;
                break;
            }
        }
        if (slot < 0) return kOpsBusy;
        for (int i = 0; i < n; ++i) {
            if (legs[i].name == 0) return kOpsBadReq;
            for (int j = 0; j < i; ++j) {
                if (legs[j].name == legs[i].name) return kOpsBadReq;
            }
        }
        Basket& b = basket_[slot];
        b = Basket{};
        b.id = id;
        b.acct = acct ? acct : acct_;
        b.n = static_cast<uint8_t>(n);
        for (int i = 0; i < n; ++i) {
            b.leg[i].name = legs[i].name;
            b.leg[i].target = legs[i].target;
            b.leg[i].last_us = now_us - 200000;
        }
        b.active = 1;
        return kOpsOk;
    }

    // mode 0 slices the parent on one side; mode 1 is a T0 round trip that
    // opens `qty` and then closes it back to the position it started from.
    // style 0 schedules equal time slices (TWAP); style 1 treats the compact
    // weights as an intraday volume profile (VWAP). Weights are copied and the
    // cumulative schedule is expanded once here, so the beat path is a lookup.
    int algo_open(uint64_t id, uint32_t name, uint8_t side, int64_t qty, int64_t horizon_us, int64_t slice_us,
                  int64_t now_us, uint32_t acct = 0, uint8_t mode = 0, uint8_t style = 0,
                  const uint8_t* curve = nullptr, int curve_n = 0, int64_t min_slice = 0) noexcept {
        if (id == 0 || name == 0 || !known_side(side) || qty <= 0) return kOpsBadReq;
        if (horizon_us <= 0 || slice_us <= 0 || slice_us > horizon_us) return kOpsBadReq;
        if (mode > 1 || style > 1 || min_slice < 0) return kOpsBadReq;
        if (mode == 1 && !net_) return kOpsBadReq;  // a T0 needs the shared position
        if (style == 1 && curve_n > 0 && (!curve || curve_n > kAlgoCurve)) return kOpsBadReq;
        int slot = -1;
        for (int i = 0; i < kAlgos; ++i) {
            if (!algo_[i].active) {
                slot = i;
                break;
            }
        }
        if (slot < 0) return kOpsBusy;
        Algo& a = algo_[slot];
        a = Algo{};
        a.id = id;
        a.acct = acct ? acct : acct_;
        a.name = name;
        a.side = side;
        a.qty = qty;
        a.horizon_us = horizon_us;
        a.slice_us = slice_us;
        a.start_us = now_us;
        a.next_us = now_us;
        a.mode = mode;
        a.style = style;
        a.min_slice = min_slice;
        if (style == 1 && curve_n > 0) {
            a.in_curve_n = static_cast<uint8_t>(curve_n);
            for (int i = 0; i < curve_n; ++i) a.in_curve[i] = curve[i];
        }
        a.start_net = net_ ? net_(net_user_, a.acct, name) : 0;
        if (mode == 0) build_schedule(a);
        a.active = 1;
        return kOpsOk;
    }

    // Per-algo lifecycle: pause stops new slices, resume restarts the clock,
    // cancel abandons the parent, and update changes the remaining schedule.
    // Unknown or finished ids are refused.
    int algo_pause(uint64_t id) noexcept {
        Algo* a = find_algo(id);
        if (!a) return kOpsBadReq;
        a->paused = 1;
        return kOpsOk;
    }

    int algo_resume(uint64_t id, int64_t now_us) noexcept {
        Algo* a = find_algo(id);
        if (!a) return kOpsBadReq;
        a->paused = 0;
        a->next_us = now_us;
        return kOpsOk;
    }

    int algo_cancel(uint64_t id) noexcept {
        Algo* a = find_algo(id);
        if (!a) return kOpsBadReq;
        a->active = 0;
        return kOpsOk;
    }

    // Zero keeps the current quantity, horizon, or slice.
    int algo_update(uint64_t id, int64_t qty, int64_t horizon_us, int64_t slice_us, int64_t now_us) noexcept {
        Algo* a = find_algo(id);
        if (!a) return kOpsBadReq;
        const int64_t next_qty = qty > 0 ? qty : a->qty;
        if (next_qty < 1) return kOpsBadReq;
        const int64_t next_h = horizon_us > 0 ? horizon_us : a->horizon_us;
        const int64_t next_s = slice_us > 0 ? slice_us : a->slice_us;
        if (next_h <= 0 || next_s <= 0 || next_s > next_h) return kOpsBadReq;
        a->qty = next_qty;
        a->horizon_us = next_h;
        a->slice_us = next_s;
        a->start_us = now_us;
        a->next_us = now_us;
        a->sent = 0;
        a->cur_point = 0;
        a->last_target = 0;
        a->seg_idx = 0;
        // Re-anchor progress so the new size is measured from the position the
        // account holds now; a T0 opens again before unwinding.
        a->start_net = net_qty(a->acct, a->name);
        if (a->mode == 1) a->phase = 0;
        else build_schedule(*a);
        return kOpsOk;
    }

    // Sends due basket top-ups and algo slices. Returns the number of children accepted.
    int on_beat(int64_t now_us, int64_t max_qty, int64_t max_notional) noexcept {
        int sent = 0;
        for (int i = 0; i < kBaskets; ++i) {
            if (basket_[i].active && beat_basket(basket_[i], now_us, max_qty, max_notional) > 0) ++sent;
        }
        for (int j = 0; j < kAlgos; ++j) {
            if (algo_[j].active && beat_algo(algo_[j], now_us, max_qty, max_notional) > 0) ++sent;
        }
        return sent;
    }

    void cancel_all() noexcept {
        for (int i = 0; i < kBaskets; ++i) basket_[i].active = 0;
        for (int i = 0; i < kAlgos; ++i) algo_[i].active = 0;
    }

    int baskets_active() const noexcept {
        int n = 0;
        for (int i = 0; i < kBaskets; ++i) n += basket_[i].active ? 1 : 0;
        return n;
    }

    int algos_active() const noexcept {
        int n = 0;
        for (int i = 0; i < kAlgos; ++i) n += algo_[i].active ? 1 : 0;
        return n;
    }

private:
    struct BasketLeg {
        uint32_t name{0};
        int64_t target{0};
        int64_t last_us{0};
    };

    struct Basket {
        uint64_t id{0};
        uint32_t acct{0};
        uint8_t active{0};
        uint8_t n{0};
        BasketLeg leg[kOpsBasketLegs]{};
    };

    struct Algo {
        uint64_t id{0};
        uint32_t acct{0};
        uint32_t name{0};
        uint8_t side{0};
        uint8_t active{0};
        uint8_t paused{0};
        uint8_t mode{0};
        uint8_t phase{0};
        int64_t start_net{0};
        int64_t qty{0};
        int64_t sent{0};
        int64_t horizon_us{0};
        int64_t slice_us{0};
        int64_t start_us{0};
        int64_t next_us{0};
        int64_t min_slice{0};  // sparse parents are cut into these windows
        int64_t last_target{0};// scheduled quantity at the previous cut
        // Hot scheduling cursor: the beat reads one precomputed point.
        uint16_t npoints{0};
        uint16_t cur_point{0};
        uint16_t nsegs{0};
        uint16_t seg_idx{0};
        uint8_t style{0};      // 0 TWAP, 1 VWAP
        uint8_t sparse{0};
        uint8_t in_curve_n{0};
        uint8_t in_curve[kAlgoCurve]{};  // compact weights, kept for reschedule
        // Cold schedule, expanded once at open/update. Cumulative participation
        // is in ppm; the beat never divides by the curve sum.
        int64_t point_us[kAlgoPoints + 1]{};
        int64_t point_qty[kAlgoPoints + 1]{};
        int32_t share_ppm[kAlgoPoints + 1]{};
        int64_t seg_send_us[kAlgoSegs]{};
        int64_t seg_qty[kAlgoSegs]{};
    };

    static int day_index(int64_t now_us) noexcept {
        const time_t sec = static_cast<time_t>(now_us / 1000000);
        std::tm tm{};
        localtime_r(&sec, &tm);
        return tm.tm_yday;
    }

    uint64_t next_tag(int64_t now_us) noexcept {
        if (!mint_) return 0;
        const int64_t sec = now_us / 1000000;
        return mint_->next(day_index(now_us), static_cast<int>(sec % 86400));
    }

    // A child that reduces the signed net is a close, so a counter does not
    // turn it into an opposite-side open. The child is capped to the position
    // it can close; anything beyond opens on a later beat. SHFE/INE counters
    // reject a plain close of today's lot, so pick CloseToday when today's book
    // covers the whole child (yesterday's lots still need a plain close).
    Off reduce_off(uint32_t acct, uint32_t name, uint8_t side, int64_t net) const noexcept {
        const bool closing = (sell_side(side) && net > 0) || (buy_side(side) && net < 0);
        if (!closing) return Off::Open;
        const uint32_t a = acct ? acct : acct_;
        if (close_style_ && close_style_(close_user_, a, name) == 1) {
            const int64_t qty = sell_side(side) ? net : -net;
            if (close_qty_ && close_qty_(close_user_, a, name, side) >= qty) return Off::CloseToday;
        }
        return Off::Close;
    }

    static int64_t close_cap(int64_t net, uint8_t side) noexcept { return sell_side(side) ? net : -net; }

    int send_child(uint32_t acct, uint32_t name, uint8_t side, int64_t qty, int64_t now_us, int64_t max_qty,
                   int64_t max_notional, Off off = Off::Open) noexcept {
        if (qty <= 0) return kOpsBadReq;
        if (max_qty > 0 && qty > max_qty) qty = max_qty;
        ManualQuote q{};
        if (top_) top_(top_user_, name, q);
        const int64_t px = side == static_cast<uint8_t>(Side::Buy) ? q.ask : q.bid;
        if (px <= 0) return kOpsBadReq;
        if (max_notional > 0) {
            const int64_t cap = max_notional / px;
            if (cap <= 0) return kOpsRisk;
            if (qty > cap) qty = cap;
        }
        if (off != Off::Open && qty > close_cap(net_qty(acct ? acct : acct_, name), side)) return kOpsBadReq;
        return direct(acct ? acct : acct_, name, side, qty, px, now_us, off);
    }

    int beat_basket(Basket& b, int64_t now_us, int64_t max_qty, int64_t max_notional) noexcept {
        int sent = 0;
        bool pending = false;
        for (int i = 0; i < b.n; ++i) {
            BasketLeg& leg = b.leg[i];
            const int64_t net = net_qty(b.acct ? b.acct : acct_, leg.name);
            const int64_t gap = leg.target - net;
            if (gap == 0) continue;
            pending = true;
            if (now_us - leg.last_us < 200000) continue;
            const uint8_t side = gap > 0 ? static_cast<uint8_t>(Side::Buy) : static_cast<uint8_t>(Side::Sell);
            int64_t qty = gap > 0 ? gap : -gap;
            const Off off = reduce_off(b.acct, leg.name, side, net);
            if (off != Off::Open) {
                const int64_t cap = close_cap(net, side);
                if (qty > cap) qty = cap;
            }
            const int rc = send_child(b.acct, leg.name, side, qty, now_us, max_qty, max_notional, off);
            leg.last_us = now_us;
            if (rc == kOpsOk) ++sent;
        }
        if (!pending) b.active = 0;
        return sent;
    }

    static int64_t ceil_lot(int64_t qty, int64_t n, int64_t lot) noexcept {
        if (qty <= 0 || n <= 0 || lot <= 0) return 0;
        const int64_t den = n * lot;
        return ((qty + den - 1) / den) * lot;
    }

    // Fixed cadence: keep the slice grid instead of drifting with send latency.
    static void algo_advance(Algo& a, int64_t now_us) noexcept {
        if (a.slice_us <= 0) {
            a.next_us = now_us + 1000;
            return;
        }
        a.next_us += a.slice_us;
        if (a.next_us <= now_us) a.next_us = now_us + a.slice_us;
    }

    // Expands the compact curve and the sparse windows once, at open/update.
    // The beat then reads point_qty[cur_point] and share_ppm[cur_point] with no
    // division by the curve sum and no loop over the input weights.
    static void build_schedule(Algo& a) noexcept {
        a.sparse = 0;
        a.nsegs = 0;
        a.seg_idx = 0;
        a.cur_point = 0;
        a.last_target = 0;
        a.npoints = kAlgoPoints;
        const int64_t lot = a.min_slice > 0 ? a.min_slice : 1;
        const int64_t minutes = a.horizon_us / 60000000;
        // A parent whose per-minute quantity is below one fifth of the lot is
        // cut into a few wider windows instead of many crumbs.
        if (minutes > 0 && a.qty >= lot && a.qty * 5 < lot * minutes) {
            int n = static_cast<int>(a.qty / lot);
            if (n > kAlgoSegs) n = kAlgoSegs;
            if (n > 0) {
                int len = static_cast<int>((minutes + n / 2) / n);
                if (len < 1) len = 1;
                const int64_t preset = ceil_lot(a.qty, n, lot);
                int64_t left = a.qty;
                int64_t begin = 0;
                int written = 0;
                for (int i = 0; i < n && left > 0 && written < kAlgoSegs; ++i) {
                    if (begin >= a.horizon_us) break;
                    const int64_t span = static_cast<int64_t>(len) * 60000000;
                    int64_t end = begin + span;
                    if (end > a.horizon_us || a.horizon_us - end < span) end = a.horizon_us;
                    // Early placement: the window sends once at its start.
                    a.seg_send_us[written] = a.start_us + begin;
                    const int64_t q = preset < left ? preset : left;
                    a.seg_qty[written] = q;
                    left -= q;
                    begin = end;
                    ++written;
                }
                if (written > 0) {
                    a.nsegs = static_cast<uint16_t>(written);
                    a.sparse = 1;
                    return;
                }
            }
        }
        int32_t prefix[kAlgoCurve + 1]{};
        int64_t sum = 0;
        if (a.style == 1 && a.in_curve_n > 0) {
            for (int i = 0; i < a.in_curve_n; ++i) {
                prefix[i] = static_cast<int32_t>(sum);
                sum += a.in_curve[i];
            }
        }
        const int cn = a.in_curve_n;
        int32_t prev = 0;
        for (int i = 1; i <= kAlgoPoints; ++i) {
            int32_t ppm;
            if (a.style == 1 && cn > 0 && sum > 0) {
                const int64_t num = static_cast<int64_t>(i) * cn;
                int j = static_cast<int>(num / kAlgoPoints);
                const int64_t rem = num - static_cast<int64_t>(j) * kAlgoPoints;
                if (j >= cn) j = cn - 1;
                // Keep the sub-point fraction: rounding the input weight before
                // scaling would zero the early part of a steep curve.
                const int64_t cum_scaled =
                    static_cast<int64_t>(prefix[j]) * kAlgoPoints + static_cast<int64_t>(a.in_curve[j]) * rem;
                ppm = static_cast<int32_t>(cum_scaled * 1000000 / (sum * kAlgoPoints));
            } else {
                ppm = static_cast<int32_t>(static_cast<int64_t>(i) * 1000000 / kAlgoPoints);
            }
            if (i == kAlgoPoints) ppm = 1000000;
            if (ppm < prev) ppm = prev;
            a.point_us[i] = a.start_us + (a.horizon_us / kAlgoPoints) * i;
            if (i == kAlgoPoints) a.point_us[i] = a.start_us + a.horizon_us;
            a.point_qty[i] = a.qty * ppm / 1000000;
            const int32_t denom = 1000000 - prev;
            a.share_ppm[i] =
                denom > 0 ? static_cast<int32_t>(static_cast<int64_t>(ppm - prev) * 1000000 / denom) : 1000000;
            prev = ppm;
        }
        a.point_qty[kAlgoPoints] = a.qty;
    }

    int beat_algo(Algo& a, int64_t now_us, int64_t max_qty, int64_t max_notional) noexcept {
        if (a.paused) return 0;
        if (now_us < a.next_us) return 0;
        if (a.mode == 1) {
            if (now_us - a.start_us > a.horizon_us && a.phase == 0) {
                // Out of time while opening: stop adding and unwind what is
                // there. Once closing, the parent runs until the entry net is
                // restored, because abandoning here would leave a position.
                a.phase = 1;
                a.start_us = now_us;
                a.next_us = now_us;
            }
            int64_t per = a.qty * a.slice_us / a.horizon_us;
            if (per < 1) per = 1;
            return beat_t0(a, per, now_us, max_qty, max_notional);
        }

        const int64_t end_us = a.start_us + a.horizon_us;
        const int64_t grace = a.horizon_us > 30000000 ? a.horizon_us : 30000000;
        if (now_us > end_us + grace) {
            a.active = 0;
            return 0;
        }
        const int64_t pos = net_qty(a.acct, a.name);
        const int64_t dir = a.side == static_cast<uint8_t>(Side::Buy) ? 1 : -1;
        int64_t filled = (pos - a.start_net) * dir;
        if (filled < 0) filled = 0;
        if (filled >= a.qty) {
            a.active = 0;
            return 0;
        }

        int64_t per = 0;
        if (a.sparse) {
            if (a.seg_idx >= a.nsegs) {
                a.active = 0;
                return 0;
            }
            if (now_us < a.seg_send_us[a.seg_idx]) {
                a.next_us = now_us + 1000;
                return 0;
            }
            per = a.seg_qty[a.seg_idx++];
            if (per > a.qty - filled) per = a.qty - filled;
        } else {
            while (a.cur_point < a.npoints && now_us >= a.point_us[a.cur_point + 1]) ++a.cur_point;
            const int64_t target = a.point_qty[a.cur_point];
            int64_t piece = target - a.last_target;
            if (piece < 0) piece = 0;
            const int64_t lag = a.last_target - filled;
            if (lag > 0) {
                per = piece + lag * a.share_ppm[a.cur_point] / 1000000;
                if (lag + piece >= 1 && per < 1) per = 1;
            } else if (lag < 0 && -lag >= a.qty / 10) {
                per = 0;  // far enough ahead: let the working fill catch up
            } else {
                per = piece;
            }
            if (per > a.qty - filled) per = a.qty - filled;
            a.last_target = target;
        }

        if (per <= 0) {
            algo_advance(a, now_us);
            return 0;
        }
        const Off off = reduce_off(a.acct, a.name, a.side, pos);
        if (off != Off::Open) {
            const int64_t cap = close_cap(pos, a.side);
            if (per > cap) per = cap;
        }
        if (per <= 0) {
            algo_advance(a, now_us);
            return 0;
        }
        const int rc = send_child(a.acct, a.name, a.side, per, now_us, max_qty, max_notional, off);
        if (rc == kOpsOk) a.sent += per;
        if (a.sparse) a.next_us = now_us + 1000;
        else algo_advance(a, now_us);
        // A child may fill inside send_child; finish without waiting another cut.
        const int64_t after = (net_qty(a.acct, a.name) - a.start_net) * dir;
        if (after >= a.qty) a.active = 0;
        return rc == kOpsOk ? 1 : 0;
    }

    // T0 round trip: work the position from the entry net to entry+qty (buy)
    // or entry-qty (sell), then unwind it back to the entry net. Progress is
    // read from the shared net, so unfilled slices are retried.
    int beat_t0(Algo& a, int64_t per, int64_t now_us, int64_t max_qty, int64_t max_notional) noexcept {
        const int64_t pos = net_qty(a.acct, a.name);
        const int64_t dir = a.side == static_cast<uint8_t>(Side::Buy) ? 1 : -1;
        const int64_t target = a.start_net + dir * a.qty;
        int64_t gap = 0;
        uint8_t side = a.side;
        if (a.phase == 0) {
            gap = (target - pos) * dir;
            if (gap <= 0) {
                a.phase = 1;
                a.start_us = now_us;  // the unwind gets its own horizon
                a.next_us = now_us;
                return 0;
            }
            side = a.side;
        } else {
            gap = (pos - a.start_net) * dir;
            if (gap <= 0) {
                a.active = 0;
                return 0;
            }
            side = dir == 1 ? static_cast<uint8_t>(Side::Sell) : static_cast<uint8_t>(Side::Buy);
        }
        if (per > gap) per = gap;
        const Off off = reduce_off(a.acct, a.name, side, pos);
        if (off != Off::Open) {
            const int64_t cap = close_cap(pos, side);
            if (per > cap) per = cap;
        }
        const int rc = send_child(a.acct, a.name, side, per, now_us, max_qty, max_notional, off);
        if (rc == kOpsOk) a.sent += per;
        a.next_us = now_us + a.slice_us;
        return rc == kOpsOk ? 1 : 0;
    }

    Algo* find_algo(uint64_t id) noexcept {
        for (int i = 0; i < kAlgos; ++i) {
            if (algo_[i].active && algo_[i].id == id) return &algo_[i];
        }
        return nullptr;
    }

    int64_t net_qty(uint32_t acct, uint32_t name) const noexcept {
        return net_ ? net_(net_user_, acct, name) : 0;
    }

    IdMint* mint_{nullptr};
    SendFn send_{nullptr};
    void* send_user_{nullptr};
    ManualTopFn top_{nullptr};
    void* top_user_{nullptr};
    NetFn net_{nullptr};
    void* net_user_{nullptr};
    CloseStyleFn close_style_{nullptr};
    CloseQtyFn close_qty_{nullptr};
    void* close_user_{nullptr};
    uint32_t acct_{1};
    Basket basket_[kBaskets]{};
    Algo algo_[kAlgos]{};
};

}  // namespace pitlane
