#pragma once

// Passive maker strategy for pitlane-trading.
//
// The strategy rests one passive order on the touch and owns its queue
// position. On every depth or quote update it asks queue_policy whether the
// order should hold, reprice toward the touch, or cancel. When a trade prints at
// its price the queue in front is consumed first, so a reprice actually changes
// the fill odds instead of just moving a price.
//
// The same class backs the CLI, the console backtest job and (when a feed
// publishes depth) the strategy seat. Fills need trade prints: a depth tape or
// a quote tape whose last price implies a print.

#include "same_strat.hpp"

#include "pitlane/order/queue_policy.hpp"

#include <cstdint>
#include <new>
#include <vector>

namespace trading_maker {

struct MakerSpec {
    uint32_t name{0};
    uint32_t acct{1};
    int64_t qty{1};
    int64_t tick{1};
    int64_t join_ticks{1};
    int64_t min_edge_ticks{1};
    int64_t adverse_ticks{1};
    int64_t max_ahead{0};
    int64_t max_ahead_ppm{2000000};
    int64_t cooldown_us{0};
    int64_t max_net{0};
    int64_t fee_ppm{0};
    int64_t cash{1000000};
};

struct MakerRun {
    bool ok{false};
    int64_t orders{0};
    int64_t fills{0};
    int64_t cancels{0};
    int64_t reprices{0};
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
    int64_t max_ahead{0};
    int64_t first_us{0};
    int64_t last_us{0};
    int curve_n{0};
    trading_same::FactorCurve curve[256]{};
};

class MakerStrategy : public pitlane::SameStrategy {
public:
    void arm(const MakerSpec& in) {
        spec = in;
        qcfg.tick = in.tick > 0 ? in.tick : 1;
        qcfg.join_ticks = in.join_ticks;
        qcfg.min_edge_ticks = in.min_edge_ticks;
        qcfg.adverse_ticks = in.adverse_ticks;
        qcfg.max_ahead = in.max_ahead;
        qcfg.max_ahead_ppm = in.max_ahead_ppm;
    }

    void on_quote(const pitlane::Quote& q) override {
        if (spec.name == 0) spec.name = q.name;
        if (q.name != spec.name) return;
        update_touch(q.bid_px, q.bid_qty, q.ask_px, q.ask_qty);
        last_event_us = q.local_us > 0 ? q.local_us : now_us();
        drive(last_event_us);
    }

    void on_mbo(const pitlane::MboNote& m) override {
        if (spec.name == 0) spec.name = m.name;
        if (m.name != spec.name) return;
        int64_t bid = 0;
        int64_t bq = 0;
        int64_t ask = 0;
        int64_t aq = 0;
        if (!book_top(m.name, bid, bq, ask, aq)) return;
        if (working != 0 && m.act == static_cast<uint8_t>(pitlane::BookAct::Trade) && m.px == px &&
            m.side == side) {
            consume(m.qty);
        }
        update_touch(bid, bq, ask, aq);
        last_event_us = m.stamp_us > 0 ? m.stamp_us : now_us();
        drive(last_event_us);
    }

    void on_print(const pitlane::TapePrint& p) override {
        if (p.name != spec.name) return;
        if (working != 0 && p.px == px) {
            const bool hits = p.aggressor == 0 ||
                              (p.aggressor == static_cast<uint8_t>(pitlane::Side::Buy) &&
                               side == static_cast<uint8_t>(pitlane::Side::Sell)) ||
                              (p.aggressor == static_cast<uint8_t>(pitlane::Side::Sell) &&
                               side == static_cast<uint8_t>(pitlane::Side::Buy));
            if (hits) consume(p.qty);
        }
        last_event_us = p.exch_us > 0 ? p.exch_us : now_us();
        drive(last_event_us);
    }

    void on_report(const pitlane::Report& r) override {
        if (working == 0 || r.tag != working) return;
        const auto phase = static_cast<pitlane::Phase>(r.phase);
        if (phase == pitlane::Phase::Partial) {
            leaves = r.left;
            ahead = 0;
            note_fill(r);
            return;
        }
        if (phase == pitlane::Phase::Filled) {
            note_fill(r);
            ++round_trips;
            pos_side = r.side;
            if (r.side == static_cast<uint8_t>(pitlane::Side::Buy)) last_open_px = r.px;
            if (r.side == static_cast<uint8_t>(pitlane::Side::Sell) && last_open_px > 0 && r.px > last_open_px) ++wins;
            working = 0;
            leaves = 0;
            ahead = 0;
            // Flip to the other touch after a completed passive fill.
            next_side = r.side == static_cast<uint8_t>(pitlane::Side::Buy)
                            ? static_cast<uint8_t>(pitlane::Side::Sell)
                            : static_cast<uint8_t>(pitlane::Side::Buy);
            next_px = 0;
            // Reports usually arrive inside the event that caused them. Prefer
            // the report stamp, but fall back to the event clock so replay is
            // not throttled by wall-clock time between two tape rows.
            drive(r.stamp_us > 0 ? r.stamp_us : (last_event_us > 0 ? last_event_us : now_us()));
            return;
        }
        if (phase == pitlane::Phase::Cancelled || phase == pitlane::Phase::Denied ||
            phase == pitlane::Phase::Expired) {
            working = 0;
            leaves = 0;
            ahead = 0;
            drive(r.stamp_us > 0 ? r.stamp_us : (last_event_us > 0 ? last_event_us : now_us()));
        }
    }

    void on_timer(int64_t now) override { drive(now); }

    MakerSpec spec{};
    pitlane::QueueCfg qcfg{};
    pitlane::IdMint* mint{nullptr};

    int64_t bid{0};
    int64_t ask{0};
    int64_t bq{0};
    int64_t aq{0};

    uint64_t working{0};
    uint8_t side{0};
    int64_t px{0};
    int64_t ahead{0};
    int64_t leaves{0};
    uint8_t pos_side{0};

    uint8_t next_side{0};
    int64_t next_px{0};
    uint64_t seq{1};

    int64_t orders{0};
    int64_t fills{0};
    int64_t cancels{0};
    int64_t reprices{0};
    int64_t turnover{0};
    int64_t wins{0};
    int64_t round_trips{0};
    int64_t exposed{0};
    int64_t samples{0};
    int64_t max_ahead{0};
    int64_t last_open_px{0};
    int curve_n{0};
    trading_same::FactorCurve curve[256]{};

private:
    void update_touch(int64_t in_bid, int64_t in_bq, int64_t in_ask, int64_t in_aq) noexcept {
        bid = in_bid;
        bq = in_bq;
        ask = in_ask;
        aq = in_aq;
        if (bid > 0 && ask > 0 && bid > ask) {
            bid = 0;
            ask = 0;
        }
        // Queue ahead can never exceed the visible quantity at our own touch.
        // This mirrors SameSession's cap_ahead when depth shrinks (cancels or
        // partial trades) instead of holding a stale estimate forever.
        if (working != 0) {
            const bool buy = side == static_cast<uint8_t>(pitlane::Side::Buy);
            const int64_t touch = buy ? bid : ask;
            const int64_t visible = buy ? bq : aq;
            if (px == touch && visible >= 0 && visible < ahead) ahead = visible;
        }
        const int64_t mid = bid > 0 && ask > 0 ? (bid + ask) / 2 : 0;
        if (mid > 0) note_equity(now_us(), mid);
    }

    void consume(int64_t qty) noexcept {
        if (qty <= 0) return;
        ahead = ahead > qty ? ahead - qty : 0;
    }

    void note_fill(const pitlane::Report& r) noexcept {
        ++fills;
        int64_t notion = 0;
        if (r.px > 0 && r.qty > 0 && r.px <= INT64_MAX / r.qty) notion = r.px * r.qty;
        if (turnover <= INT64_MAX - notion) turnover += notion;
    }

    void drive(int64_t now) noexcept {
        if (bid <= 0 || ask <= 0 || spec.qty <= 0) return;
        if (working == 0) {
            if (next_side != 0) {
                const uint8_t want = next_side;
                const int64_t want_px = next_px;
                next_side = 0;
                next_px = 0;
                // A cooldown or risk gate can refuse the replacement; keep the
                // intent so the next event retries it instead of silently
                // dropping the reprice.
                if (!place(want, want_px, now)) {
                    next_side = want;
                    next_px = want_px;
                }
            } else {
                place_default(now);
            }
            return;
        }
        pitlane::QueueView v{};
        v.ahead = ahead;
        v.leaves = leaves;
        v.bid = bid;
        v.ask = ask;
        v.bid_qty = bq;
        v.ask_qty = aq;
        const pitlane::QueuePlan plan = pitlane::queue_plan(side, px, v, qcfg);
        if (plan.move == pitlane::QueueMove::Hold) return;
        if (plan.move == pitlane::QueueMove::Reprice) {
            next_side = side;
            next_px = plan.px;
            ++reprices;
        } else {
            next_side = 0;
            next_px = 0;
            ++cancels;
        }
        if (cancel_order(working, spec.name, spec.acct == 0 ? 1 : spec.acct, now)) {
            working = 0;
            leaves = 0;
            ahead = 0;
        }
        (void)now;
    }

    void place_default(int64_t now) noexcept {
        int64_t net = 0;
        int64_t held = 0;
        if (!net_qty(spec.acct == 0 ? 1 : spec.acct, spec.name, net) || !cash(spec.acct == 0 ? 1 : spec.acct, held))
            net = 0;
        // Inventory skew: after a buy rest on the ask, after a sell rest on the bid.
        uint8_t first = static_cast<uint8_t>(pitlane::Side::Buy);
        if (pos_side == static_cast<uint8_t>(pitlane::Side::Buy)) first = static_cast<uint8_t>(pitlane::Side::Sell);
        else if (pos_side == static_cast<uint8_t>(pitlane::Side::Sell)) first = static_cast<uint8_t>(pitlane::Side::Buy);
        for (int turn = 0; turn < 2; ++turn) {
            const uint8_t want = turn == 0 ? first
                                           : (first == static_cast<uint8_t>(pitlane::Side::Buy)
                                                  ? static_cast<uint8_t>(pitlane::Side::Sell)
                                                  : static_cast<uint8_t>(pitlane::Side::Buy));
            if (spec.max_net > 0) {
                const bool adding = (want == static_cast<uint8_t>(pitlane::Side::Buy)) == (net >= 0);
                if (adding && (net >= spec.max_net || -net >= spec.max_net)) continue;
            }
            if (place(want, 0, now)) return;
        }
    }

    bool place(uint8_t want_side, int64_t want_px, int64_t now) noexcept {
        if (spec.name == 0) return false;
        if (want_side != static_cast<uint8_t>(pitlane::Side::Buy) &&
            want_side != static_cast<uint8_t>(pitlane::Side::Sell))
            return false;
        const bool buy = want_side == static_cast<uint8_t>(pitlane::Side::Buy);
        if (spec.max_net > 0) {
            int64_t net = 0;
            if (net_qty(spec.acct == 0 ? 1 : spec.acct, spec.name, net)) {
                const int64_t next = net + (buy ? spec.qty : -spec.qty);
                if (next > spec.max_net || next < -spec.max_net) return false;
            }
        }
        int64_t at = want_px;
        if (at <= 0) at = buy ? bid : ask;
        if (buy) {
            if (at <= 0 || at >= ask) return false;
            ahead = at == bid ? bq : 0;
        } else {
            if (at <= 0 || at <= bid) return false;
            ahead = at == ask ? aq : 0;
        }
        if (ahead < 0) ahead = 0;
        if (ahead > max_ahead) max_ahead = ahead;
        if (spec.cooldown_us > 0 && last_place_us > 0 && now - last_place_us < spec.cooldown_us) return false;
        pitlane::Intent in{};
        in.tag = next_tag(now);
        if (in.tag == 0) return false;
        in.name = spec.name;
        in.acct = spec.acct == 0 ? 1 : spec.acct;
        in.px = at;
        in.qty = spec.qty;
        in.stamp_us = now > 0 ? now : 1;
        in.side = want_side;
        in.act = static_cast<uint8_t>(pitlane::Act::Enter);
        in.style = static_cast<uint8_t>(pitlane::Style::Passive);
        in.off = pitlane::Off::Open;
        if (!insert_order(in)) return false;
        working = in.tag;
        side = want_side;
        px = at;
        leaves = spec.qty;
        last_place_us = now;
        ++orders;
        return true;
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
        if (!net_qty(spec.acct == 0 ? 1 : spec.acct, spec.name, net) ||
            !cash(spec.acct == 0 ? 1 : spec.acct, held)) {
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

    int64_t last_place_us{0};
    int64_t last_event_us{0};
};

inline void copy_maker_run(const MakerStrategy& strat, const pitlane::SameStats& st, MakerRun& out,
                           int64_t first_us, int64_t last_us) noexcept {
    out.ok = true;
    out.orders = strat.orders;
    out.fills = st.fills;
    out.cancels = strat.cancels;
    out.reprices = strat.reprices;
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
    out.max_ahead = strat.max_ahead;
    out.first_us = first_us;
    out.last_us = last_us;
    out.curve_n = strat.curve_n;
    if (out.curve_n > 256) out.curve_n = 256;
    for (int i = 0; i < out.curve_n; ++i) out.curve[i] = strat.curve[i];
}

inline bool run_maker_tape(const pitlane::Quote* tape, int n, const MakerSpec& spec, MakerRun& out) noexcept {
    out = MakerRun{};
    if (!tape || n < 2) return false;
    using trading_same::FactorSim;
    pitlane::SameCfg cfg{};
    cfg.mode = pitlane::RunMode::FastBacktest;
    cfg.fill = pitlane::FillMode::FullMatcher;
    cfg.cash = spec.cash > 0 ? spec.cash : 1;
    cfg.fee_ppm = spec.fee_ppm > 0 ? spec.fee_ppm : 0;
    cfg.tick = 1;
    cfg.allow_short = 1;
    FactorSim* sim = trading_same::factor_sim_open(cfg);
    if (!sim) return false;
    MakerStrategy strat;
    strat.arm(spec);
    sim->bind(strat);

    std::vector<pitlane::SameEvent> ev;
    ev.reserve(static_cast<std::size_t>(n) * 2);
    int64_t first_us = 0;
    int64_t last_us = 0;
    for (int i = 0; i < n; ++i) {
        const pitlane::Quote& q = tape[i];
        if (spec.name != 0 && q.name != spec.name) continue;
        if (first_us == 0) first_us = q.local_us;
        last_us = q.local_us;
        ev.push_back(pitlane::same_quote(q.name, q.bid_px, q.bid_qty, q.ask_px, q.ask_qty, q.last_px, q.exch_us,
                                         q.local_us));
        // A quote tape has no prints. Its last price still marks the trade the
        // venue reported, so the maker gets a fill trigger when it trades at a
        // resting price.
        if (q.last_px > 0 && q.bid_px > 0 && q.ask_px > 0) {
            uint8_t aggressor = 0;
            if (q.last_px >= q.ask_px)
                aggressor = static_cast<uint8_t>(pitlane::Side::Buy);
            else if (q.last_px <= q.bid_px)
                aggressor = static_cast<uint8_t>(pitlane::Side::Sell);
            ev.push_back(pitlane::same_print(q.name, q.last_px, 1, aggressor, q.exch_us, q.local_us));
        }
    }
    if (ev.size() < 2) {
        trading_same::factor_sim_close();
        return false;
    }
    const bool ran = sim->run(ev.data(), static_cast<int>(ev.size()));
    const pitlane::SameStats st = sim->stats(strat.spec.acct == 0 ? 1 : strat.spec.acct);
    copy_maker_run(strat, st, out, first_us, last_us);
    out.ok = ran;
    trading_same::factor_sim_close();
    return ran;
}

inline bool run_maker_mbo_tape(const char* path, const MakerSpec& spec, MakerRun& out) noexcept {
    out = MakerRun{};
    if (!path || !path[0]) return false;
    pitlane::MboTapeReader reader;
    if (!reader.open(path)) return false;
    pitlane::MboTapeMeta meta{};
    if (!reader.meta(meta) || meta.rows < 2) return false;
    using trading_same::FactorSim;
    pitlane::SameCfg cfg{};
    cfg.mode = pitlane::RunMode::FastBacktest;
    cfg.fill = pitlane::FillMode::FullMatcher;
    cfg.cash = spec.cash > 0 ? spec.cash : 1;
    cfg.fee_ppm = spec.fee_ppm > 0 ? spec.fee_ppm : 0;
    cfg.tick = 1;
    cfg.allow_short = 1;
    FactorSim* sim = trading_same::factor_sim_open(cfg);
    if (!sim) return false;
    MakerStrategy strat;
    strat.arm(spec);
    sim->bind(strat);
    const bool ran = reader.replay(0, *sim);
    const pitlane::SameStats st = sim->stats(strat.spec.acct == 0 ? 1 : strat.spec.acct);
    copy_maker_run(strat, st, out, meta.first_us, meta.last_us);
    out.ok = ran;
    trading_same::factor_sim_close();
    return ran;
}

} // namespace trading_maker
