// Full-flow validation harness for pitlane-trading.
// MD thread feeds factors and market state; the main thread owns OMS/PMS/EMS,
// routing, risk, WAL, snapshots, and tail telemetry.
//
// Covered in one run: quotes -> factors -> signal -> RMS -> parent/EMS slices ->
// SOR -> OMS state machine -> live adapter or paper venue -> PMS -> WAL -> snapshot ->
// tail latency. Every path is fixed-capacity and allocates nothing after open().

#pragma once

#include "adapters/seat_board.hpp"
#include "venue_hub.hpp"
#include "pitlane/desk/ids.hpp"
#include "pitlane/desk/runtime.hpp"
#include "pitlane/desk/region.hpp"
#include "pitlane/desk/session.hpp"
#include "pitlane/desk/snapring.hpp"
#include "pitlane/desk/types.hpp"
#include "pitlane/desk/wal.hpp"
#include "pitlane/feed/mbo_feed.hpp"
#include "pitlane/order/ems.hpp"
#include "pitlane/order/oms.hpp"
#include "pitlane/order/pms.hpp"
#include "pitlane/order/rms.hpp"
#include "pitlane/order/precheck.hpp"
#include "pitlane/ops/alarm.hpp"
#include "pitlane/ops/breaker.hpp"
#include "pitlane/ops/control.hpp"
#include "pitlane/ops/series.hpp"
#include "pitlane/study/factor.hpp"
#include "pitlane/study/factor_eval.hpp"
#include "pitlane/study/perf.hpp"
#include "pitlane/study/pipeline.hpp"
#include "pitlane/time/cycle.hpp"
#include "pitlane/time/mag.hpp"
#include "pitlane/time/tail.hpp"
#include "pitlane/util/spin.hpp"
#include "pitlane/util/wirelog.hpp"
#include "pitlane/version.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <unistd.h>

namespace pitlane {

struct FlowSnap {
    uint64_t seq;
    int64_t net_qty;
    int64_t realized;
    int64_t last_px;
    int64_t momentum_ppm;
    int64_t ofi_ppm;
    int32_t orders;
    int32_t fills;
    int32_t parents_closed;
    int32_t payload_orders;
};

struct FlowNote {
    uint64_t tag;
    int64_t px;
    int64_t qty;
    uint32_t name;
    uint8_t kind;
    uint8_t pad[3];
};

struct FlowCfg {
    uint8_t kind{static_cast<uint8_t>(FactorKind::Momentum)};
    uint16_t window{16};
    int8_t sign{1};
    int64_t signal_ppm{10};
    // Board lot per auto-strategy child order (1 for futures, 100 for A-shares).
    int64_t strategy_qty{1};
    // Optional market-by-order access layer. A .mbo tape replays in-process;
    // a UNIX path is a stream of length-prefixed SameEvent frames; udp://GROUP:PORT
    // receives one SameEvent per datagram (multicast groups are joined).
    char mbo_feed[256]{};
    char mbo_feed_alt[256]{};
    char mbo_snapshot[256]{};
    uint16_t mbo_venue{1};
    int64_t mbo_tick{1};
    int mbo_slots{8};
    int venue_hub_venues{4};
    int venue_hub_ticks{1024};
    int venue_hub_orders{1024};
    int venue_hub_levels{256};
    int venue_hub_depth{32};
};

// Parses udp://GROUP:PORT. Returns false for any other scheme or a bad port.
inline bool mbo_udp_addr(const char* spec, char* group, int cap, uint16_t& port) noexcept {
    if (!spec || std::strncmp(spec, "udp://", 6) != 0) return false;
    const char* host = spec + 6;
    const char* colon = std::strrchr(host, ':');
    if (!colon || colon == host) return false;
    const unsigned long p = std::strtoul(colon + 1, nullptr, 10);
    if (p == 0 || p > 65535) return false;
    const std::size_t n = static_cast<std::size_t>(colon - host);
    if (cap <= 0 || n >= static_cast<std::size_t>(cap)) return false;
    std::memcpy(group, host, n);
    group[n] = '\0';
    port = static_cast<uint16_t>(p);
    return true;
}

// Read-only views for the ops console and the risk guard.
struct FlowCounters {
    int64_t quotes{0};
    int64_t submitted{0};
    int64_t acked{0};
    int64_t fills{0};
    int64_t rejects{0};
    int64_t cancels{0};
    int64_t rms_reject{0};
    int64_t daily_notional{0};
    int64_t last_px{0};
    int64_t last_tick_us{0};
    int64_t realized{0};
    int64_t unrealized{0};
    int64_t fees{0};
    int64_t parents_closed{0};
    int32_t live_orders{0};
    int32_t rate_1s{0};
};

struct FlowPos {
    uint32_t name{0};
    int64_t long_qty{0};
    int64_t short_qty{0};
    int64_t long_yday{0};
    int64_t short_yday{0};
    int64_t avg_long_px{0};
    int64_t avg_short_px{0};
    int64_t realized{0};
    int64_t unrealized{0};
};

struct FlowOrderRow {
    uint64_t tag{0};
    uint32_t name{0};
    uint32_t acct{0};
    uint8_t side{0};
    uint8_t phase{0};
    uint8_t src{0};  // Intent::src: 0 manual, 1 auto strategy
    int64_t qty{0};
    int64_t filled{0};
    int64_t px{0};
    int64_t updated_us{0};
};

class FullFlow {
public:
    static constexpr int kParentQty = 3;
    static constexpr int kChildCap = 64;
    static constexpr int kEventCap = 256;
    static constexpr int kRecentOrders = 32;
    static constexpr int kMaxNames = 8;

    using SendFn = int (*)(void* user, const Intent& in);
    using ExecFn = int (*)(void* user, const ExecNote& note);
    // Venue cancel sink: withdraw the live order carrying this tag. The account
    // tells a multi-counter router which gateway owns the order. Returns 0 when
    // the cancel was handed to the venue, non-zero when it could not be.
    using CancelFn = int (*)(void* user, uint64_t tag, uint32_t name, uint32_t acct);
    // Per-account trading gate. A deployment with several counters binds each
    // funding account to its own gateway; a stopped gateway must refuse new
    // orders for that account instead of routing them to another counter.
    using GateFn = bool (*)(void* user, uint32_t acct);
    // Which counter an account trades through. The pre-trade guard keys its rules on
    // (account, counter), so a desk that runs one account across two venues can bound
    // them apart. Zero means the deployment has no counter dimension.
    using CounterFn = uint32_t (*)(void* user, uint32_t acct);
    // Ops beat hook, run on the trading thread ahead of the strategy.
    using OpsBeatFn = int (*)(void* user, int64_t now_us, FullFlow& flow);

    bool open(const Account& acct, int mode, WireLog* log, const FlowCfg& cfg = FlowCfg{}) {
        if (open_) return false;
        log_ = log;
        mode_ = mode;
        // The SOR reads one consolidated venue view. Venue 1 is the counter the
        // app trades; paper and backtest attach a second simulated venue so the
        // fee-aware split is exercised before a real multi-venue feed exists.
        hub_.reset();
        {
            trading_venue::VenueHub::Books::Caps hc{};
            hc.venues = cfg.venue_hub_venues;
            hc.ticks = cfg.venue_hub_ticks;
            hc.orders = cfg.venue_hub_orders;
            hc.levels = cfg.venue_hub_levels;
            hc.depth = cfg.venue_hub_depth;
            (void)hub_.set_caps(hc);
        }
        if (!hub_.attach(1, 2)) return false;
        if (mode == 2 || mode == 3) {
            if (!hub_.attach(2, 0)) return false;
        }
        switch (mode) {
            case 1:
                stage_ = PipeStage::Live;
                break;
            case 2:
            case 3:
                stage_ = PipeStage::Research;
                break;
            default:
                return false;
        }
        std::snprintf(wal_path_, sizeof wal_path_, "%s/flow.wal", acct.work_dir.c_str());
        std::snprintf(snap_path_, sizeof snap_path_, "%s/flow.snap", acct.work_dir.c_str());

        RmsLimits lim{};
        const int64_t strat_qty = cfg.strategy_qty > 0 ? cfg.strategy_qty : 1;
        qty_unit_ = strat_qty;
        parent_total_ = kParentQty * qty_unit_;
        lim.max_order_qty = strat_qty > 10 ? strat_qty : 10;
        lim.max_order_notional = 200000000;
        lim.max_pos_long = mode == 1 ? (parent_total_ > 100 ? parent_total_ : 100) : 100000;
        lim.max_pos_short = mode == 1 ? (parent_total_ > 100 ? parent_total_ : 100) : 100000;
        lim.max_daily_notional = 2000000000;
        // Research/backtest replay compresses many slices into one second.
        lim.max_orders_per_sec = mode == 1 ? 5 : 64;
        lim.price_band_ppm = 100000;
        lim.max_live_orders = mode == 1 ? 4 : 16;
#ifdef PITLANE_LATENCY_PROBES
        if (std::getenv("PITLANE_T2T_ORDER_ON_QUOTE")) {
            // Probe-only stress configuration: keep the risk path active but
            // let the throughput probe issue one order per synthetic quote.
            lim.max_pos_long = 1000000000;
            lim.max_pos_short = 1000000000;
            lim.max_daily_notional = 0;
            lim.max_orders_per_sec = 0;
            lim.max_live_orders = 0;
        }
#endif
        rms_.set(lim);

        tail_arm(tail_, 5000000, (1u << static_cast<int>(TailLane::Quote)) |
                                     (1u << static_cast<int>(TailLane::Report)) |
                                     (1u << static_cast<int>(TailLane::Signal)));

        FactorSpec sig{};
        sig.kind = cfg.kind;
        sig.window = cfg.window;
        sig.scale = 1000000;
        if (!pipe_.add(sig)) return false;
        confirm_slot_ = -1;
        if (cfg.kind != static_cast<uint8_t>(FactorKind::Ofi)) {
            FactorSpec ofi{};
            ofi.kind = static_cast<uint8_t>(FactorKind::Ofi);
            ofi.window = 2;
            ofi.scale = 1000000;
            if (!pipe_.add(ofi)) return false;
            confirm_slot_ = 1;
        }
        if (!pipe_.set_stage(stage_)) return false;
        signal_ppm_ = cfg.signal_ppm;
        sign_ = cfg.sign;
        cfg_kind_ = cfg.kind;
        cfg_window_ = cfg.window;

        ::unlink(wal_path_);
        MapOpt opt{};
        opt.hugepage = 0;
        opt.lock = 0;
        opt.prefault = 1;
        if (wal_open(wal_path_, 4096, &wal_, 1, opt) != 0) return false;
        wal_open_ = true;
        (void)wal_recover(wal_, [](const WalRec&) {});

        ::unlink(snap_path_);
        if (snap_open<FlowSnap, 64>(snap_path_, &snap_map_, 1, opt) != 0) {
            close();
            return false;
        }
        snap_ = snap_view<FlowSnap, 64>(&snap_map_, 1);
        if (!snap_) {
            close();
            return false;
        }
        open_ = true;
        if (cfg.mbo_feed[0]) {
            (void)feed_.set_slots(cfg.mbo_slots);
            const bool tape = pitlane::mbo_tape_detail::is_mbo_tape(cfg.mbo_feed);
            const bool ok = open_mbo_source(cfg.mbo_feed, 0, cfg);
            if (!ok) {
                close();
                return false;
            }
            if (cfg.mbo_feed_alt[0]) {
                if (tape || !open_mbo_source(cfg.mbo_feed_alt, 1, cfg)) {
                    close();
                    return false;
                }
            }
            if (cfg.mbo_snapshot[0]) {
                feed_.set_snapshot_path(cfg.mbo_snapshot);
                std::snprintf(mbo_snapshot_, sizeof mbo_snapshot_, "%s", cfg.mbo_snapshot);
            }
            feed_open_ = true;
        }
        last_px_.store(0, std::memory_order_relaxed);
        for (uint32_t i = 0; i < kPxNameCap; ++i) last_px_by_name_[i].store(0, std::memory_order_relaxed);
        if (log_) log_->log(2, lit("[flow] open mode="), mode_, lit(" wal="), wal_path_, lit(" snap="), snap_path_);
        return true;
    }

    void close() {
        if (feed_open_ && mbo_snapshot_[0]) (void)feed_.save_snapshot(mbo_snapshot_);
        feed_.stop();
        feed_open_ = false;
        if (wal_open_) {
            (void)wal_sync(wal_);
            wal_close(&wal_);
            wal_open_ = false;
        }
        if (snap_map_.addr) map_release(&snap_map_);
        snap_ = nullptr;
        open_ = false;
    }

    void set_send(SendFn fn, void* user) noexcept {
        send_ = fn;
        send_user_ = user;
    }

    // Optional venue cancel sink. Without it a cancel only moves local state.
    void set_cancel(CancelFn fn, void* user) noexcept {
        cancel_ = fn;
        cancel_user_ = user;
    }

    // Option exercise/abandon sink. The host routes the note to the gateway
    // that owns the funding account; non-zero means the note was not queued.
    void set_exec(ExecFn fn, void* user) noexcept {
        exec_ = fn;
        exec_user_ = user;
    }
    int submit_exec(const ExecNote& note) noexcept { return exec_ ? exec_(exec_user_, note) : 1; }

    // Optional per-account trading gate. Missing means every account may send.
    void set_trade_gate(GateFn fn, void* user) noexcept {
        gate_ = fn;
        gate_user_ = user;
    }
    bool can_trade_acct(uint32_t acct) const noexcept {
        return !gate_ || gate_(gate_user_, acct);
    }

    void set_counter_of(CounterFn fn, void* user) noexcept {
        counter_ = fn;
        counter_user_ = user;
    }
    uint32_t counter_of(uint32_t acct) const noexcept { return counter_ ? counter_(counter_user_, acct) : 0; }

    void set_timing(int64_t parent_gap_us, int64_t horizon_us, int64_t interval_us) noexcept {
        parent_gap_us_ = parent_gap_us;
        horizon_us_ = horizon_us;
        interval_us_ = interval_us;
    }

    // Opening capital for the equity curve. The curve marks capital plus PnL,
    // so its drawdown ratio is measured against peak equity.
    void set_capital(int64_t capital) noexcept { capital_ = capital > 0 ? capital : 0; }
    // Cash gate for RMS, in the same px*qty units as the order notional.
    // 0 means "not configured" and rejects every order: fail closed instead
    // of falling back to a magic constant. Before the first counter ledger
    // reply this is the only cash source; afterwards the counter snapshot is
    // authoritative and this value stays as the paper/backtest fallback.
    void set_free_cash(int64_t cash) noexcept {
        set_free_cash(1, cash);
    }

    // Per-account cash gate. Several counters in one process each keep their
    // own budget; a fill on account 2 must never consume account 1's cash.
    void set_free_cash(uint32_t acct, int64_t cash) noexcept {
        const int i = acct_slot(acct);
        free_cash_[i] = cash > 0 ? cash : 0;
        cash_held_[i] = 0;
    }

    // Contract multiplier supplied by the host (instruments.conf). It converts
    // the counter's whole-yuan available cash into the px*qty units RMS uses:
    // true notional = px/1e4 * qty * mult, so the full-notional budget is
    // available * 1e4 / mult.
    using MultFn = int64_t (*)(void* user, uint32_t name);
    void set_instrument_mult(MultFn fn, void* user) noexcept {
        mult_fn_ = fn;
        mult_user_ = user;
    }

    // Initial-margin rate in ppm (120000 = 12%). When the host knows it, the
    // cash gate reserves margin instead of full notional, so leveraged futures
    // use the counter's actual buying power. Zero falls back to full notional.
    using MarginFn = int64_t (*)(void* user, uint32_t name);
    void set_instrument_margin(MarginFn fn, void* user) noexcept {
        margin_fn_ = fn;
        margin_user_ = user;
    }

    // Counter available cash in whole yuan, refreshed by the periodic ledger
    // poll. A stale snapshot fails closed instead of letting orders through
    // against a balance the gateway can no longer confirm.
    void set_counter_cash(int64_t available_yuan, int64_t now_us) noexcept {
        set_counter_cash(1, available_yuan, now_us);
    }

    // Counter snapshots are per funding account. A gateway replies only for the
    // account it logs in with, so the router forwards the row's own acct.
    void set_counter_cash(uint32_t acct, int64_t available_yuan, int64_t now_us) noexcept {
        if (available_yuan < 0 || now_us <= 0) return;
        const int i = acct_slot(acct);
        counter_cash_[i] = available_yuan;
        counter_cash_us_[i] = now_us;
    }
    bool counter_cash_valid() const noexcept { return counter_cash_us_[1] > 0; }
    int64_t counter_cash() const noexcept { return counter_cash_[1]; }

    void set_control(ControlPlane* c) noexcept { control_ = c; }

    // Local account id the strategy and manual paths book against. Defaults to
    // 1; a deployment that runs one counter account per process sets its own.
    void set_account(uint32_t acct) noexcept { parent_acct_ = acct ? acct : 1; }

    // Holds new parents and manual tickets until the counter book has been
    // adopted. Cancels still work; the strategy keeps running.
    void set_hold(bool hold) noexcept { hold_ = hold; }
    bool held() const noexcept { return hold_; }

    // Adopts one counter order that is still working. The filled part is
    // already inside the seeded position, so this rebuilds the OMS/EMS view
    // only: no PMS apply, no cash reservation, no parent.
    bool adopt_order(uint32_t acct, uint32_t name, uint64_t tag, uint8_t side, int64_t px, int64_t qty,
                     int64_t filled, uint32_t venue, int64_t now_us) noexcept {
        if (!open_ || tag == 0 || !known_side(side) || qty <= 0 || px <= 0 || filled >= qty) return false;
        if (child_index(tag) >= 0) return false;
        const int ci = alloc_child();
        if (ci < 0) return false;
        OmsOrder draft{};
        draft.local = tag;
        draft.client = tag;
        draft.parent = 0;
        draft.name = name;
        draft.acct = acct ? acct : 1;
        draft.venue = venue;
        draft.px = px;
        draft.qty = qty;
        draft.side = side;
        draft.type = 1;
        draft.tif = 3;
        draft.created_us = now_us;
        draft.updated_us = now_us;
        if (!oms_.submit(draft)) return false;
        if (!oms_.ack(tag, tag, venue, now_us)) return false;
        if (filled > 0) {
            OmsFill f{};
            if (!oms_.fill(tag, 0, filled, px, now_us, f)) return false;
        }
        child_[ci] = Child{};
        child_[ci].tag = tag;
        child_[ci].parent = 0;
        child_[ci].local = tag;
        child_[ci].qty = qty;
        child_[ci].filled = filled;
        child_[ci].name = name;
        child_[ci].acct = acct ? acct : 1;
        child_[ci].side = side;
        child_[ci].venue = static_cast<uint8_t>(venue);
        child_[ci].used = 1;
        child_[ci].px = px;
        child_[ci].cash_settled = 1;  // the counter position already carries it
        push_order(tag, name, side, qty, filled, px, phase_for(filled, qty), now_us, kSrcKeep,
                   acct ? acct : 1);
        return true;
    }

    // Books fills the counter knows and this engine has not seen. It is the
    // gateway-only restart path: the child already exists with its parent and
    // cash reservation, so only the missing quantity is applied. An adopted
    // child already carries the counter total, which makes this a no-op.
    // terminal closes the child once the counter says it no longer works,
    // even when there is no quantity left to book.
    bool reconcile_child(uint64_t tag, int64_t filled, int64_t px, int64_t now_us,
                         bool terminal = false) noexcept {
        const int ci = child_index(tag);
        if (ci < 0 || !child_[ci].used) return false;
        bool did = false;
        if (filled > child_[ci].filled) {
            int64_t delta = filled - child_[ci].filled;
            const int64_t leaves = child_[ci].qty - child_[ci].filled;
            if (delta > leaves) delta = leaves;
            if (delta > 0) {
                int64_t p = px > 0 ? px : child_[ci].px;
                if (p > 0) {
                    apply_fill(ci, p, delta, now_us);
                    did = true;
                }
            }
        }
        if (terminal) {
            finish_child(tag, now_us);
            did = true;
        }
        return did;
    }

    void set_ops(OpsBeatFn fn, void* user) noexcept {
        ops_ = fn;
        ops_user_ = user;
    }
    // A tight trading loop calls on_beat far faster than the console needs.
    // Throttling only this callback keeps OMS/EMS/risk work immediate while the
    // console board and manual queues are still refreshed within 0.2 ms.
    void set_ops_gap_us(int64_t us) noexcept { ops_gap_us_ = us > 0 ? us : 0; }

    void set_series(pitlane::SeriesSet* s) noexcept { series_ = s; }

    // Optional alarms for RMS rejections on the manual path.
    void set_alarms(pitlane::AlarmBoard* a) noexcept { alarms_ = a; }

    // Per-product short restriction. Instruments that cannot open a short lot
    // return false here, and the pretrade check then rejects the sell.
    using ShortFn = bool (*)(void* user, uint32_t name);
    void set_short_ok(ShortFn fn, void* user) noexcept {
        short_ok_ = fn;
        short_user_ = user;
    }

    // Per-instrument order sizing and settlement, filled from the reference
    // data: the board lot, its bounds, and how much of a holding may be sold
    // today. One call per order, so a cash equity is checked against its board
    // lot and its T+1 sellable quantity before it reaches the counter.
    struct RmsRules {
        int64_t lot{0};
        int64_t lot_min{0};
        int64_t lot_max{0};
        int64_t sellable{-1};
    };
    using RulesFn = void (*)(void* user, uint32_t acct, uint32_t name, uint8_t side, uint8_t off, RmsRules& out);
    void set_rules(RulesFn fn, void* user) noexcept {
        rules_ = fn;
        rules_user_ = user;
    }

    // Risk exemption for one strategy instance: a strategy whose id matches an
    // entry in the ops conf skips the per-order gate (limits, self-trade,
    // blacklists, board lot, settlement) and goes straight to the counter,
    // exactly as the desk's "no risk strategy" list does. A market maker or a
    // spread engine that prices its own risk is the intended caller.
    //
    // The bypass is never silent: every skipped check bumps `bypassed_` and the
    // console shows it, so an unguarded strategy is visible rather than merely
    // absent from the reject counts. The gate that stops everything (halt,
    // pause, link down) still runs, because that is a venue state, not an order
    // check.
    using RiskExemptFn = bool (*)(void* user, uint32_t acct, const char* strat_tag);
    void set_risk_exempt(RiskExemptFn fn, void* user) noexcept {
        risk_exempt_ = fn;
        risk_exempt_user_ = user;
    }

    // Marks the intent as belonging to a named strategy so the exemption can be
    // resolved. An empty tag is a manual ticket and is never exempt. Cleared
    // after each submit, so a stale tag cannot leak into the next order.
    void set_next_strat_tag(const char* tag) noexcept {
        if (!tag || !tag[0]) {
            next_strat_tag_[0] = 0;
            return;
        }
        std::snprintf(next_strat_tag_, sizeof next_strat_tag_, "%s", tag);
    }

    int64_t risk_bypassed() const noexcept { return risk_bypassed_; }

    // Why the last RMS rejection happened, for the ticket ack and the alarm.
    const char* last_reject_text() const noexcept { return reject_text_; }

    // Clearing tap. Called on every fill with the account that owns the order.
    using ClrFn = void (*)(void* user, uint32_t acct, uint32_t name, uint8_t side, int64_t qty, int64_t px);
    void set_clearing(ClrFn fn, void* user) noexcept {
        clr_ = fn;
        clr_user_ = user;
    }

    // When false the built-in factor strategy stops opening parents, while the
    // flow still keeps the book, risk, OMS, and reports live. A deployment that
    // runs the strategy in its own process uses this so the engine becomes the
    // single order executor and does not trade on its own signals.
    void set_autotrade(bool on) noexcept { autotrade_ = on; }
    // Consecutive-reject breaker policy. Called at startup and on ops.conf
    // reload; the switch can stop the built-in strategy from tripping while
    // manual tickets and console strategy instances keep their own gates.
    void set_strategy_breaker(bool enabled, int32_t reject_limit, int64_t pause_us) noexcept {
        strategy_breaker_on_ = enabled ? 1 : 0;
        strategy_reject_limit_ = reject_limit > 0 ? reject_limit : 20;
        strategy_pause_us_ = pause_us >= 0 ? pause_us : 30000000;
    }
    // The flow is the only writer of the signal lane once this is set.
    void set_signal_desk(Desk* desk) noexcept { sig_desk_ = desk; }
    // A host that runs a dedicated signal process turns this off so the engine
    // publishes no duplicate bars on the same broadcast lane.
    void set_emit_signals(bool on) noexcept { emit_signals_ = on; }

    // Optional pre-trade rule pipeline for manual intents.
    void set_precheck(PreTradeGuard* g) noexcept { pre_ = g; }

    // Strategy-side subscription: a C++ strategy that has the counter catalog
    // can ask the feed for a code before it owns a seat. The queue is wired by
    // the host; when it is absent (paper mode) the call is a no-op.
    void set_sub_queue(SubQueue* q) noexcept { subs_ = q; }
    bool request_subscribe(const char* code) noexcept {
        return subs_ && code && code[0] ? subs_->push(0, 1, code) : false;
    }
    bool request_unsubscribe(const char* code) noexcept {
        return subs_ && code && code[0] ? subs_->push(0, 4, code) : false;
    }
    bool request_unsubscribe_name(uint32_t name) noexcept {
        return subs_ && name ? subs_->push(name, 3, nullptr) : false;
    }
    PreTradeGuard* precheck() noexcept { return pre_; }

    // Read-only views used by the ops console.
    Rms& rms() noexcept { return rms_; }
    const Rms& rms() const noexcept { return rms_; }
    IdMint& mint() noexcept { return mint_; }

    void last_quote(uint32_t name, int64_t& bid, int64_t& ask) const noexcept {
        if (name != 1) {
            bid = 0;
            ask = 0;
            return;
        }
        bid = bid_px_.load(std::memory_order_relaxed);
        ask = ask_px_.load(std::memory_order_relaxed);
    }

    // Latest published execution factor for one name. The signal process and
    // the engine both file into the shelf, so this is one lookup with no lock.
    bool latest_signal(uint32_t name, int32_t& value_ppm) const noexcept {
        if (!sig_desk_ || name == 0) return false;
        HistCell cell{};
        if (!sig_desk_->signal_book.latest_factor(name, "sig", cell)) {
            if (!sig_desk_->signal_book.latest_factor(name, "ofi", cell)) return false;
        }
        if (cell.stamp_us <= 0) return false;
        if (cell.value > INT32_MAX) value_ppm = INT32_MAX;
        else if (cell.value < INT32_MIN) value_ppm = INT32_MIN;
        else value_ppm = static_cast<int32_t>(cell.value);
        return true;
    }

    // True when the pending intent belongs to a strategy on the exemption list.
    // A manual ticket carries no tag, so it is always gated.
    bool strat_exempt(uint32_t acct) const noexcept {
        if (!risk_exempt_ || !next_strat_tag_[0]) return false;
        return risk_exempt_(risk_exempt_user_, acct, next_strat_tag_);
    }

    int64_t net_qty(uint32_t acct, uint32_t name) const noexcept { return pms_.net_qty(acct, name); }

    int64_t net_qty(uint32_t name) const noexcept { return pms_.net_qty(1, name); }

    // Today's closable quantity on the side a child reduces: a sell reduces
    // long, a buy reduces short. Split-day venues need this to choose
    // CloseToday instead of a plain Close of yesterday's lot.
    int64_t close_today_qty(uint32_t acct, uint32_t name, uint8_t side) const noexcept {
        const PmsPos* p = pms_.find(acct, name);
        if (!p) return 0;
        return sell_side(side) ? p->long_qty - p->long_yday : p->short_qty - p->short_yday;
    }

    // Adopts a counter position before the first order is sent. Pretrade
    // position limits and the reported exposure then start from the broker's
    // book instead of zero, so an existing position is never invisible.
    bool seed_position(uint32_t acct, uint32_t name, int64_t long_qty, int64_t long_px, int64_t short_qty,
                       int64_t short_px) noexcept {
        bool ok = true;
        if (long_qty > 0) {
            PmsFill f{};
            f.acct = acct;
            f.name = name;
            f.side = static_cast<uint8_t>(Side::Buy);
            f.qty = long_qty;
            f.px = long_px;
            ok = pms_.apply(f) && ok;
        }
        if (short_qty > 0) {
            PmsFill f{};
            f.acct = acct;
            f.name = name;
            f.side = static_cast<uint8_t>(Side::Sell);
            f.qty = short_qty;
            f.px = short_px;
            ok = pms_.apply(f) && ok;
        }
        return ok;
    }

    int64_t open_orders() const noexcept { return oms_.active(); }

    void counters(FlowCounters& out) const noexcept {
        out = FlowCounters{};
        out.quotes = quotes_.load(std::memory_order_relaxed);
        out.submitted = submitted_;
        out.acked = acked_;
        out.fills = fills_;
        out.rejects = rejects_;
        out.cancels = cancels_;
        out.rms_reject = rms_reject_;
        out.daily_notional = daily_notional_;
        out.last_px = last_px_.load(std::memory_order_relaxed);
        out.last_tick_us = last_us_.load(std::memory_order_relaxed);
        out.parents_closed = parents_closed_;
        out.live_orders = oms_.active();
        out.rate_1s = rate_count_;
        const int64_t mark = out.last_px;
        int64_t unreal = 0;
        for (int i = 0; i < pms_.size(); ++i) {
            const PmsPos& p = pms_.at(i);
            out.realized += p.realized;
            out.fees += p.fees;
            int64_t u = 0;
            if (mark > 0 && p.name == 1 && pms_.unrealized(p.acct, p.name, mark, u)) unreal += u;
        }
        out.unrealized = unreal;
    }

    int positions(uint32_t acct, FlowPos* out, int cap) const noexcept {
        if (!out || cap <= 0) return 0;
        const int64_t mark = last_px_.load(std::memory_order_relaxed);
        int n = 0;
        for (int i = 0; i < pms_.size() && n < cap; ++i) {
            const PmsPos& p = pms_.at(i);
            if (p.acct != acct) continue;
            FlowPos& f = out[n++];
            f.name = p.name;
            f.long_qty = p.long_qty;
            f.short_qty = p.short_qty;
            f.long_yday = p.long_yday;
            f.short_yday = p.short_yday;
            f.avg_long_px = p.avg_long_px;
            f.avg_short_px = p.avg_short_px;
            f.realized = p.realized;
            f.unrealized = 0;
            if (mark > 0 && p.name == 1) (void)pms_.unrealized(p.acct, p.name, mark, f.unrealized);
        }
        return n;
    }

    int positions(FlowPos* out, int cap) const noexcept { return positions(1, out, cap); }

    const Pms<64>& pms() const noexcept { return pms_; }

    bool pms_at(int i, PmsPos& out) const noexcept {
        if (i < 0 || i >= pms_.size()) return false;
        out = pms_.at(i);
        return true;
    }

    int recent_orders(FlowOrderRow* out, int cap) const noexcept {
        if (!out || cap <= 0) return 0;
        const int n = recent_n_ < cap ? recent_n_ : cap;
        for (int i = 0; i < n; ++i) {
            out[i] = recent_[(recent_head_ - n + i + kRecentOrders) % kRecentOrders];
        }
        return n;
    }

    // Releases the buy-side cash reservation and charges the filled part.
    // Called once per child, before its slot is recycled.
    void settle_cash(int i) noexcept {
        Child& c = child_[i];
        if (c.cash_settled) return;
        c.cash_settled = 1;
        const int a = acct_slot(c.acct);
        if (c.held > 0) {
            cash_held_[a] = cash_held_[a] >= c.held ? cash_held_[a] - c.held : 0;
            c.held = 0;
        }
        if (c.side == static_cast<uint8_t>(Side::Buy) && c.filled > 0 && c.px > 0) {
            const int64_t spent = c.px > INT64_MAX / c.filled ? INT64_MAX : c.px * c.filled;
            free_cash_[a] = free_cash_[a] > spent ? free_cash_[a] - spent : 0;
        }
    }

    // Pulls a single tracked child: withdraws it at the venue when working.
    // The slot survives until the counter reports the terminal state (or the
    // pull watchdog fires), otherwise the late report would be orphaned and the
    // blotter would keep showing a working order that no longer exists.
    // Returns 1 when the slot held a child.
    int pull_child(int i, int64_t now_us) noexcept {
        if (!child_[i].used) return 0;
        const uint64_t parent = child_[i].parent;
        const int64_t remaining = child_[i].qty - child_[i].filled;
        OmsOrder* o = oms_.find_local(child_[i].local);
        if (o) {
            if (o->phase == static_cast<uint8_t>(Phase::Working) ||
                o->phase == static_cast<uint8_t>(Phase::Partial)) {
                if (child_[i].pulling) return 1;
                if (oms_.cancel(o->local, now_us) && oms_.confirm_cancel(o->local, now_us)) {
                    ++cancels_;
                    // The exchange still holds the live order; withdraw it.
                    if (cancel_) (void)cancel_(cancel_user_, child_[i].tag, child_[i].name, child_[i].acct);
                }
                child_[i].pulling = 1;
                child_[i].pull_us = now_us;
                return 1;
            } else if (o->phase == static_cast<uint8_t>(Phase::Staged)) {
                // No counter ack yet, but the request may already be at the
                // venue. Withdraw by tag and keep the child until the counter
                // reports a terminal state or the pull watchdog closes it;
                // freeing it here would orphan a later Working/Fill report and
                // drop the venue's fill from the blotter and PMS.
                if (child_[i].pulling) return 1;
                if (cancel_) (void)cancel_(cancel_user_, child_[i].tag, child_[i].name, child_[i].acct);
                child_[i].pulling = 1;
                child_[i].pull_us = now_us;
                return 1;
            }
        }
        if (remaining > 0 && parent != 0) (void)ems_.on_reject(parent, remaining);
        if (pre_) {
            if (remaining > 0 && pre_->tracking(child_[i].local)) {
                pre_->on_cancel(child_[i].acct, 1, o ? o->px : 0, remaining, now_us);
            }
            pre_->on_done(child_[i].local);
        }
        settle_cash(i);
        child_[i] = Child{};
        return 1;
    }

    // Operator kill switch: withdraws every tracked child, strategy or manual,
    // then drops the active parent.
    void cancel_all(int64_t now_us) noexcept {
        int pulled = 0;
        for (int i = 0; i < kChildCap; ++i) pulled += pull_child(i, now_us);
        if (active_parent_ != 0) (void)ems_.close(active_parent_);
        active_parent_ = 0;
        parent_lost_ = 0;
        parent_expired_ = 0;
        has_parent_.store(0, std::memory_order_release);
        want_side_.store(0, std::memory_order_release);
        if (pulled) publish_snap(now_us);
    }

    // Pulls every working child of one instrument and closes its parent. Used by
    // the market watch when a tick crosses the safety threshold.
    int cancel_name(uint32_t name, int64_t now_us) noexcept {
        int pulled = 0;
        for (int i = 0; i < kChildCap; ++i) {
            if (!child_[i].used || child_[i].name != name) continue;
            pulled += pull_child(i, now_us);
        }
        if (active_parent_ != 0 && parent_name_ == name) {
            (void)ems_.close(active_parent_);
            active_parent_ = 0;
            parent_lost_ = 0;
            parent_expired_ = 0;
            has_parent_.store(0, std::memory_order_release);
        }
        if (want_name_.load(std::memory_order_relaxed) == name) want_side_.store(0, std::memory_order_release);
        if (pulled) publish_snap(now_us);
        return pulled;
    }

    // Cancel one tracked child by tag. Returns 1 when the slot held a child.
    int cancel_tag(uint64_t tag, int64_t now_us) noexcept {
        const int ci = child_index(tag);
        if (ci < 0) return 0;
        return pull_child(ci, now_us);
    }

    // Live view of one tracked child for the chase scheduler. Returns false
    // once the child has finished; `filled`/`qty` stay usable on the last beat.
    bool order_live(uint64_t tag, int64_t& filled, int64_t& qty) const noexcept {
        const int ci = child_index(tag);
        if (ci < 0) return false;
        filled = child_[ci].filled;
        qty = child_[ci].qty;
        return true;
    }

    // Final filled quantity from the recent-order ring, even after the child
    // slot is released. Returns false when the tag is no longer remembered.
    bool order_row(uint64_t tag, FlowOrderRow& out) const noexcept {
        if (recent_n_ <= 0) return false;
        const int n = recent_n_ < kRecentOrders ? recent_n_ : kRecentOrders;
        for (int i = 0; i < n; ++i) {
            const FlowOrderRow& row = recent_[(recent_head_ - n + i + kRecentOrders) % kRecentOrders];
            if (row.tag != tag) continue;
            out = row;
            return true;
        }
        return false;
    }

    // Manual intents share the OMS, PMS, RMS, and id mint with the strategy.
    // Returns 0 accepted, 1 risk rejected, 2 capacity or transport failure.
    int submit_manual(const Intent& in, int64_t now_us) noexcept {
        reject_text_[0] = 0;
        if (!open_ || in.tag == 0 || !known_side(in.side) || in.qty <= 0 || in.px <= 0) return 2;
        if (hold_) {
            std::snprintf(reject_text_, sizeof reject_text_, "counter book recovering");
            return 2;
        }
        if (!can_trade_acct(in.acct)) {
            std::snprintf(reject_text_, sizeof reject_text_, "account %u trading gateway not running",
                          static_cast<unsigned>(in.acct));
            if (alarms_)
                (void)alarms_->push(kAlarmReject, kAlarmWarn, kEnvTest, now_us,
                                    "gateway down acct=%u", static_cast<unsigned>(in.acct));
            return 1;
        }
        if (child_index(in.tag) >= 0) return 2;
        if (in.px > INT64_MAX / in.qty) return 2;
        RmsReq req{};
        req.acct = in.acct;
        req.name = in.name;
        req.side = in.side;
        req.biz = in.biz;
        req.off = static_cast<uint8_t>(in.off);
        req.px = in.px;
        req.qty = in.qty;
        req.last_px = last_px_of(in.name);
        req.daily_notional = daily_notional_;
        req.orders_in_window = rate_count_;
        req.live_orders = oms_.active();
        req.free_cash = cash_budget(in.acct, in.name, now_us);
        req.pos = pms_.find(in.acct, in.name);
        req.allow_short = short_ok_ ? short_ok_(short_user_, in.name) : true;
        if (rules_) {
            RmsRules rr{};
            rules_(rules_user_, in.acct, in.name, in.side, static_cast<uint8_t>(in.off), rr);
            req.lot = rr.lot;
            req.lot_min = rr.lot_min;
            req.lot_max = rr.lot_max;
            req.sellable = rr.sellable;
        }
        // A named strategy on the exemption list goes straight to the counter.
        // The venue-state gates above (open, link, gateway, recovering book)
        // still ran; only the per-order checks are skipped.
        const bool exempt = strat_exempt(in.acct);
        const RmsCode code = exempt ? RmsCode::Ok : rms_.check(req);
        if (exempt) {
            ++risk_bypassed_;
            if (log_) log_->log(2, lit("[flow] risk exemption strategy="), next_strat_tag_, lit(" name="), in.name);
        }
        next_strat_tag_[0] = 0;
        if (code != RmsCode::Ok) {
            ++rms_reject_;
            const pitlane::PmsPos* p = req.pos;
            // A quantity or tick refusal has nothing to do with the position, so
            // the ack names the rule instead of a misleading "available" count.
            // A settlement refusal must quote the sellable quantity, not the
            // holding: on a T+1 product those differ until the next session.
            if (code == RmsCode::Settle) {
                std::snprintf(reject_text_, sizeof reject_text_, "%s on %u (%lld sellable)", rms_code_name(code),
                              static_cast<unsigned>(in.name), static_cast<long long>(req.sellable));
            } else if (code == RmsCode::Short || code == RmsCode::Position || code == RmsCode::OpenOrders) {
                std::snprintf(reject_text_, sizeof reject_text_, "%s on %u (%lld available)", rms_code_name(code),
                              static_cast<unsigned>(in.name),
                              static_cast<long long>(p ? p->long_qty - p->short_qty : 0));
            } else {
                std::snprintf(reject_text_, sizeof reject_text_, "%s on %u", rms_code_name(code),
                              static_cast<unsigned>(in.name));
            }
            if (log_) log_->log(1, lit("[flow] manual rms reject "), static_cast<int>(code));
            if (alarms_)
                (void)alarms_->push(kAlarmReject, kAlarmWarn, kEnvTest, now_us,
                                    "rms reject name=%u code=%d", in.name, static_cast<int>(code));
            return 1;
        }
        PreReq pre{};
        if (pre_ && !exempt) {
            pre.acct = in.acct;
            pre.counter = counter_of(in.acct);
            pre.name = in.name;
            pre.market = 1;
            pre.cls = 0;
            pre.side = in.side;
            pre.is_open = in.side == static_cast<uint8_t>(Side::Buy) ? 1 : 0;
            pre.rest = (in.style == static_cast<uint8_t>(Style::Day) || in.style == static_cast<uint8_t>(Style::Gtc))
                           ? 1
                           : 0;
            pre.px = in.px;
            pre.qty = in.qty;
            pre.now_us = now_us;
            uint64_t clash = 0;
            const PreCode pc = pre_->check(pre, &clash);
            if (pc != PreCode::Ok) {
                ++rms_reject_;
                std::snprintf(reject_text_, sizeof reject_text_, "%s on %u", pre_code_name(pc),
                              static_cast<unsigned>(in.name));
                if (log_) log_->log(1, lit("[flow] manual precheck reject "), static_cast<int>(pc));
                if (alarms_)
                    (void)alarms_->push(kAlarmReject, kAlarmWarn, kEnvTest, now_us,
                                        "precheck reject name=%u code=%d", in.name, static_cast<int>(pc));
                return 1;
            }
        }
        const int ci = alloc_child();
        if (ci < 0) {
            ++send_fail_;
            return 2;
        }
        OmsOrder draft{};
        draft.local = in.tag;
        draft.client = in.tag;
        draft.parent = 0;
        draft.name = in.name;
        draft.acct = in.acct;
        draft.venue = 1;
        draft.px = in.px;
        draft.qty = in.qty;
        draft.side = in.side;
        draft.type = 1;
        draft.tif = 3;
        draft.created_us = now_us;
        draft.updated_us = now_us;
        if (!oms_.submit(draft)) {
            ++send_fail_;
            return 2;
        }
        ++submitted_;
        const int rc = send_ ? send_(send_user_, in) : -1;
        if (rc != 0) {
            ++send_fail_;
            (void)oms_.reject(in.tag, now_us);
            return 2;
        }
        child_[ci] = Child{};
        child_[ci].tag = in.tag;
        child_[ci].parent = 0;
        child_[ci].local = in.tag;
        child_[ci].qty = in.qty;
        child_[ci].name = in.name;
        child_[ci].side = in.side;
        child_[ci].venue = 1;
        child_[ci].acct = in.acct;
        child_[ci].used = 1;
        child_[ci].px = in.px;
        child_[ci].send_us = now_us;
        if (in.side == static_cast<uint8_t>(Side::Buy)) {
            child_[ci].held = in.px * in.qty;
            cash_held_[acct_slot(child_[ci].acct)] += child_[ci].held;
        }
        if (pre_) (void)pre_->on_submit(pre, in.tag);
#ifdef PITLANE_LATENCY_PROBES
        uint64_t c = 0;
        if (cycles_ordered(c)) child_[ci].send_cycles = c;
#endif
        daily_notional_ += in.px * in.qty;
        ++rate_count_;
        push_order(in.tag, in.name, in.side, in.qty, 0, in.px,
                   static_cast<uint8_t>(Phase::Working), now_us, in.src, in.acct);
        FlowNote note{};
        note.tag = in.tag;
        note.px = in.px;
        note.qty = in.qty;
        note.name = in.name;
        note.kind = static_cast<uint8_t>(WalKind::Intent);
        wal_note(note, now_us);
        return 0;
    }

    static void feed_sink(void* user, const pitlane::MboNote& n, const pitlane::Quote& q) noexcept {
        static_cast<FullFlow*>(user)->on_feed(n, q);
    }

    void on_feed(const pitlane::MboNote& n, const pitlane::Quote& q) noexcept {
        (void)hub_.on_note(n);
        // The primary venue drives the factor/series pipeline; other venues
        // only feed the routing hub so a real multi-counter feed cannot
        // double-count alpha.
        if (n.name == 1 && (n.venue == 0 || n.venue == 1))
            on_tick(n.name, q, 0, 0);
        else
            on_market_tick(n.name, q);
    }

    // Serve mode still needs a fresh quote for the control plane and the
    // console's top-of-book lookup, but must not feed the factor pipeline or
    // arm strategy orders.
    void on_market_tick(uint32_t name, const Quote& q) noexcept {
        if (!open_) return;
        if (series_) {
            if (pitlane::SeriesRing<2048>* ring = series_->ensure(name)) {
                pitlane::SeriesTick t{};
                t.ts_us = q.local_us > 0 ? q.local_us : q.exch_us;
                t.bid = q.bid_px;
                t.ask = q.ask_px;
                t.last = q.last_px > 0 ? q.last_px : (q.bid_px + q.ask_px) / 2;
                t.bid_qty = q.bid_qty;
                t.ask_qty = q.ask_qty;
                ring->push(t);
            }
        }
        const int64_t now = q.local_us > 0 ? q.local_us : last_local_us();
        quotes_.fetch_add(1, std::memory_order_relaxed);
        last_us_.store(now, std::memory_order_relaxed);
        const int64_t mark = q.last_px > 0 ? q.last_px : (q.bid_px + q.ask_px) / 2;
        if (mark > 0 && name < static_cast<uint32_t>(kPxNameCap))
            last_px_by_name_[name].store(mark, std::memory_order_relaxed);
        if (sig_desk_ && mark > 0)
            (void)sig_desk_->signal_book.poke_span(name, q.bid_px, q.ask_px, q.bid_qty, q.ask_qty, mark, now);
        if (name != 1) return;
        bid_px_.store(q.bid_px, std::memory_order_relaxed);
        ask_px_.store(q.ask_px, std::memory_order_relaxed);
        bid_qty_.store(q.bid_qty, std::memory_order_relaxed);
        ask_qty_.store(q.ask_qty, std::memory_order_relaxed);
        const int64_t px = mark;
        if (px > 0) last_px_.store(px, std::memory_order_relaxed);
    }

    // MD callback thread.
    void on_tick(uint32_t name, const Quote& q, uint64_t t0_cycles, uint64_t t1_cycles) noexcept {
        if (!open_) return;
        if (series_) {
            if (pitlane::SeriesRing<2048>* ring = series_->ensure(name)) {
                pitlane::SeriesTick t{};
                t.ts_us = q.local_us > 0 ? q.local_us : q.exch_us;
                t.bid = q.bid_px;
                t.ask = q.ask_px;
                t.last = q.last_px > 0 ? q.last_px : (q.bid_px + q.ask_px) / 2;
                t.bid_qty = q.bid_qty;
                t.ask_qty = q.ask_qty;
                ring->push(t);
            }
        }
        const int64_t mark =
            q.last_px > 0 ? q.last_px : (q.bid_px > 0 && q.ask_px > 0 ? (q.bid_px + q.ask_px) / 2 : 0);
        if (mark > 0 && name < static_cast<uint32_t>(kPxNameCap))
            last_px_by_name_[name].store(mark, std::memory_order_relaxed);
        if (sig_desk_ && mark > 0) {
            const int64_t span_us = q.local_us > 0 ? q.local_us : q.exch_us;
            (void)sig_desk_->signal_book.poke_span(name, q.bid_px, q.ask_px, q.bid_qty, q.ask_qty, mark, span_us);
        }
        if (name != 1) return;
        int64_t px = mark;
        if (px <= 0) return;
        const int64_t now = q.local_us > 0 ? q.local_us : last_local_us();
        int64_t fwd = 0;
        if (prev_px_ > 0) fwd = (px - prev_px_) * 1000000 / prev_px_;
        if (!pipe_.on_sample(px, now, fwd)) return;
        prev_px_ = px;
        (void)pipe_.on_quote(q.bid_px, q.ask_px, q.bid_qty, q.ask_qty, now);
        samples_.fetch_add(1, std::memory_order_relaxed);
        quotes_.fetch_add(1, std::memory_order_relaxed);

        bid_px_.store(q.bid_px, std::memory_order_relaxed);
        ask_px_.store(q.ask_px, std::memory_order_relaxed);
        bid_qty_.store(q.bid_qty, std::memory_order_relaxed);
        ask_qty_.store(q.ask_qty, std::memory_order_relaxed);
        last_px_.store(px, std::memory_order_relaxed);
        last_us_.store(now, std::memory_order_relaxed);
#ifdef PITLANE_LATENCY_PROBES
        if (t0_cycles != 0 && t1_cycles > t0_cycles) {
            tail_note(tail_, TailLane::Quote, t1_cycles - t0_cycles);
        }
#else
        (void)t0_cycles;
        (void)t1_cycles;
#endif

        SigNote sig{};
        if (!pipe_.signal(0, signal_ppm_, sig, name, cfg_kind_ == static_cast<uint8_t>(FactorKind::Ofi) ? "ofi" : "sig",
                          now))
            return;
        mom_ppm_.store(sig.value, std::memory_order_relaxed);
        int64_t ofi_v = 0;
        if (confirm_slot_ >= 0) {
            SigNote ofi{};
            if (pipe_.signal(confirm_slot_, 0, ofi, name, "ofi", now)) {
                ofi_v = ofi.value;
                (void)sig_add_reading(sig, "ofi", ofi.value, ofi.scale_ppm, ofi.filled);
            }
        }
        if (sig_desk_ && emit_signals_) {
            const int32_t corp = sig_desk_->signal_book.corp(name);
            sig.corp_ppm = corp;
            for (int i = 0; i < sig.n_read && i < kSigReadings; ++i) sig.read[i].corp_ppm = corp;
            sig_desk_->signal_book.file(sig);
            sig_desk_->signals.publish(sig);
        }
        ofi_ppm_.store(confirm_slot_ >= 0 ? ofi_v : 0, std::memory_order_relaxed);
        if (has_parent_.load(std::memory_order_acquire) != 0) return;
        if (now - last_parent_us_.load(std::memory_order_relaxed) < parent_gap_us_) return;
        if (confirm_slot_ >= 0 && ofi_v != 0 && ((ofi_v > 0) != (sig.value > 0))) return;
        want_name_.store(name, std::memory_order_relaxed);
        want_stamp_.store(now, std::memory_order_relaxed);
        const int64_t dir = sign_ > 0 ? sig.value : -sig.value;
        want_side_.store(dir > 0 ? static_cast<uint8_t>(Side::Buy) : static_cast<uint8_t>(Side::Sell),
                         std::memory_order_release);
    }

    // Main thread. Opens parents, slices, routes, checks risk, sends, and drains venue events.
    int on_beat(int64_t now_us) noexcept {
        if (!open_) return 0;
        // Access layer: drain the lock-free inbox on the trading thread, apply
        // MBO to the per-venue books, then drive factors/routing with the
        // derived BBO. The feed thread only ever pushes into this inbox.
        if (feed_open_) {
            (void)feed_.pump(32, &FullFlow::feed_sink, this);
            // A cold-path snapshot every second gives the next gap a recovery
            // point without putting file I/O on every event. Disable by
            // omitting --mbo-snapshot.
            if (mbo_snapshot_[0] && now_us - last_mbo_snap_us_ >= 1000000) {
                (void)feed_.save_snapshot(mbo_snapshot_);
                last_mbo_snap_us_ = now_us;
            }
        }
        drain_live(now_us);
        if (last_reap_us_ == 0 || now_us - last_reap_us_ >= 100000) {
            last_reap_us_ = now_us;
            reap_ack_timeouts(now_us);
        }
        rotate_rate_window(now_us);
        if (ops_ && (ops_gap_us_ == 0 || last_ops_us_ == 0 || now_us - last_ops_us_ >= ops_gap_us_)) {
            last_ops_us_ = now_us;
            (void)ops_(ops_user_, now_us, *this);
        }

        if (autotrade_ && has_parent_.load(std::memory_order_acquire) == 0 && !hold_ &&
            !strategy_paused(now_us) && (!control_ || control_->allow_new_orders())) {
            const uint8_t side = want_side_.load(std::memory_order_acquire);
            if (side != 0 && now_us - want_stamp_.load(std::memory_order_relaxed) <= 5000000 &&
                top_ready(side)) {
                const int64_t day_sec = now_us / 1000000;
                const uint64_t parent_id = mint_.next(day_index(now_us), static_cast<int>(day_sec % 86400));
                if (parent_id != 0 &&
                    ems_.open(parent_id, parent_total_, horizon_us_, interval_us_, qty_unit_, now_us, side)) {
                    active_parent_ = parent_id;
                    parent_side_ = side;
                    parent_name_ = want_name_.load(std::memory_order_relaxed);
                    // parent_acct_ is configured once via set_account(); a new
                    // parent does not change which account the flow books.
                    parent_lost_ = 0;
                    parent_expired_ = 0;
                    has_parent_.store(1, std::memory_order_release);
                    last_parent_us_.store(now_us, std::memory_order_release);
                    want_side_.store(0, std::memory_order_release);
                    FlowNote n{};
                    n.tag = parent_id;
                    n.name = parent_name_;
                    n.kind = static_cast<uint8_t>(WalKind::Mark);
                    wal_note(n, now_us);
                    if (log_) log_->log(2, lit("[flow] parent "), parent_id, lit(" side="), static_cast<int>(side),
                                        lit(" name="), parent_name_);
                } else {
                    fail("parent open");
                    want_side_.store(0, std::memory_order_release);
                }
            }
        }

        int sent = 0;
        if (has_parent_.load(std::memory_order_acquire) != 0) {
            const int64_t bid = bid_px_.load(std::memory_order_relaxed);
            const int64_t ask = ask_px_.load(std::memory_order_relaxed);
            const int64_t bq = bid_qty_.load(std::memory_order_relaxed);
            const int64_t aq = ask_qty_.load(std::memory_order_relaxed);
            (void)hub_.on_quote(1, bid, bq, ask, aq, now_us);
            if (mode_ == 2 || mode_ == 3) {
                // The paper second venue only shows a small slice at a better fee.
                (void)hub_.on_quote(2, bid, bq > 2 ? 2 : bq, ask, aq > 2 ? 2 : aq, now_us);
            }
            VenueTop v[trading_venue::VenueHub::kVenues]{};
            const int nv = hub_.tops(v, trading_venue::VenueHub::kVenues);
            const int got = ems_.poll(active_parent_, now_us, v, nv, slices_, 8);
            for (int i = 0; i < got; ++i) sent += send_child(slices_[i], now_us);
        }

        if (has_parent_.load(std::memory_order_acquire) != 0) {
            int64_t done = 0;
            int64_t working = 0;
            if (ems_.progress(active_parent_, done, working) && working == 0 &&
                done + parent_lost_ + parent_expired_ >= parent_total_) {
                if (!ems_.close(active_parent_) && log_) log_->log(1, lit("[flow] ems close refused "), active_parent_);
                FlowNote n{};
                n.tag = active_parent_;
                n.name = parent_name_;
                n.kind = static_cast<uint8_t>(WalKind::Mark);
                wal_note(n, now_us);
                ++parents_closed_;
                has_parent_.store(0, std::memory_order_release);
                active_parent_ = 0;
                parent_lost_ = 0;
                parent_expired_ = 0;
                publish_snap(now_us);
                if (log_) log_->log(2, lit("[flow] parent closed total="), parents_closed_);
            }
        }

        if (now_us - last_snap_us_ >= 1000000) publish_snap(now_us);
        return sent;
    }

    int drain_live(int64_t now_us) noexcept {
        int n = 0;
        LiveEvent e{};
        while (queue_.pop(e)) {
            ++n;
            if (e.type == 1) {
                const int ci = child_index(e.tag);
                if (ci < 0) continue;
                if (oms_.ack(child_[ci].local, e.tag, child_[ci].venue, now_us)) {
                    ++acked_;
#ifdef PITLANE_LATENCY_PROBES
                    if (e.t1_cycles > child_[ci].send_cycles) {
                        tail_note(tail_, TailLane::Report, e.t1_cycles - child_[ci].send_cycles);
                    }
#endif
                    FlowNote note{};
                    note.tag = e.tag;
                    note.name = child_[ci].name;
                    note.kind = static_cast<uint8_t>(WalKind::Report);
                    wal_note(note, now_us);
                }
            } else if (e.type == 2) {
                const int ci = child_index(e.tag);
                if (ci >= 0) apply_fill(ci, e.px, e.qty, now_us);
                else apply_closed_fill(e.tag, e.px, e.qty, now_us);
            } else if (e.type == 3) {
                done_child(e.tag, e.filled, now_us);
            } else if (e.type == 4) {
                reject_child(e.tag, now_us, e.code);
            }
        }
        return n;
    }

    // Paper path. Called from the strategy engine on the main thread.
    void on_report(const Report& r, int64_t now_us) noexcept {
        // A signal-style parent may rest a child; the control plane needs the
        // final phase to release it even when the report is not a strategy child.
        if (control_) control_->on_report(r);
        const int ci = child_index(r.tag);
        if (ci < 0) return;
        const uint8_t phase = r.phase;
        if (phase == static_cast<uint8_t>(Phase::Working)) {
            if (oms_.ack(child_[ci].local, r.tag, child_[ci].venue, now_us)) {
                ++acked_;
                FlowNote note{};
                note.tag = r.tag;
                note.name = child_[ci].name;
                note.kind = static_cast<uint8_t>(WalKind::Report);
                wal_note(note, now_us);
            }
            return;
        }
        if (phase == static_cast<uint8_t>(Phase::Partial) || phase == static_cast<uint8_t>(Phase::Filled)) {
            if (r.qty > 0) apply_fill(ci, r.px, r.qty, now_us);
            if (phase == static_cast<uint8_t>(Phase::Filled)) finish_child(r.tag, now_us);
            return;
        }
        if (phase == static_cast<uint8_t>(Phase::Denied)) {
            reject_child(r.tag, now_us, static_cast<int>(r.why));
            return;
        }
        if (phase == static_cast<uint8_t>(Phase::Cancelled) || phase == static_cast<uint8_t>(Phase::Expired)) {
            finish_child(r.tag, now_us);
        }
    }

    // Adapter callback thread. Only pushes fixed events; all state stays on the main thread.
    void push_ack(uint64_t tag, uint64_t t1_cycles, uint64_t gate_ns, int64_t now_us) noexcept {
        LiveEvent e{};
        e.tag = tag;
        e.type = 1;
        e.t1_cycles = t1_cycles;
        e.gate_ns = gate_ns;
        e.now_us = now_us;
        if (!queue_.push(e)) ++event_drops_;
    }

    void push_trade(uint64_t tag, int64_t px, int64_t qty, int64_t now_us) noexcept {
        LiveEvent e{};
        e.tag = tag;
        e.px = px;
        e.qty = qty;
        e.type = 2;
        e.now_us = now_us;
        if (!queue_.push(e)) ++event_drops_;
    }

    void push_done(uint64_t tag, int64_t filled, int status, int64_t now_us) noexcept {
        LiveEvent e{};
        e.tag = tag;
        e.filled = filled;
        e.code = status;
        e.type = 3;
        e.now_us = now_us;
        if (!queue_.push(e)) ++event_drops_;
    }

    void push_reject(uint64_t tag, int err_id, int64_t now_us) noexcept {
        LiveEvent e{};
        e.tag = tag;
        e.code = err_id;
        e.type = 4;
        e.now_us = now_us;
        if (!queue_.push(e)) ++event_drops_;
    }

    bool complete() const noexcept { return parents_closed_ >= 1 && fills_ > 0; }
    bool failed() const noexcept { return failed_ != 0; }
    bool pass() const noexcept { return result_pass_; }

    void fail_timeout() noexcept {
        if (!failed_) fail("timeout");
    }

    void summarize(WireLog* log) {
        if (!open_) {
            std::printf("full flow not open\n");
            return;
        }
        const uint64_t appended = wal_tail(wal_);
        int recovered = 0;
        if (wal_open_) recovered = wal_recover(wal_, [](const WalRec&) {});
        wal_appended_ = appended;
        wal_recovered_ = recovered < 0 ? 0 : static_cast<uint64_t>(recovered);
        wal_match_ = wal_appended_ > 0 && wal_appended_ == wal_recovered_;
        FlowSnap latest{};
        snap_match_ = snap_ && snap_->latest(latest) && latest.seq == snap_published_;
        snap_latest_ = latest.seq;

        int64_t realized = 0;
        int64_t fees = 0;
        int64_t unreal = 0;
        int64_t mark = last_px_.load(std::memory_order_relaxed);
        for (int i = 0; i < pms_.size(); ++i) {
            const PmsPos& p = pms_.at(i);
            realized += p.realized;
            fees += p.fees;
            int64_t u = 0;
            if (mark > 0 && p.name == 1 && pms_.unrealized(p.acct, p.name, mark, u)) unreal += u;
        }

        FactorEval<1024>::Eval ev{};
        const bool ev_ok = pipe_.eval(ev);
        LatReport qr{};
        LatReport rr{};
        const bool q_ok = tail_report(tail_, TailLane::Quote, qr);
        const bool r_ok = tail_report(tail_, TailLane::Report, rr);

        const char* mode_label = mode_ == 3 ? "backtest" : (mode_ == 2 ? "paper" : "live");
        std::printf("\n=== pitlane %s trading full flow (%s) ===\n", kVersion, mode_label);
        std::printf("oms     submitted=%lld acked=%lld filled_orders=%lld rejects=%lld cancels=%lld active=%d size=%d\n",
                    static_cast<long long>(submitted_), static_cast<long long>(acked_),
                    static_cast<long long>(fills_), static_cast<long long>(rejects_),
                    static_cast<long long>(cancels_), oms_.active(), oms_.size());
        std::printf("pms     net=%lld realized=%lld fees=%lld unrealized=%lld rows=%d\n",
                    static_cast<long long>(pms_.net_qty(1, 1)), static_cast<long long>(realized),
                    static_cast<long long>(fees), static_cast<long long>(unreal), pms_.size());
        std::printf("ems     parents_closed=%lld lost=%lld expired=%lld working_parent=%d\n",
                    static_cast<long long>(parents_closed_), static_cast<long long>(parent_lost_total_),
                    static_cast<long long>(parent_expired_total_), has_parent_.load(std::memory_order_relaxed));
        std::printf("study   kind=%u window=%u sign=%d signal_ppm=%lld horizon_us=%lld\n",
                    static_cast<unsigned>(cfg_kind_), static_cast<unsigned>(cfg_window_), static_cast<int>(sign_),
                    static_cast<long long>(signal_ppm_), static_cast<long long>(horizon_us_));
        PerfCurve<4096>::Stats ps{};
        if (perf_.result(ps))
            std::printf("perf    n=%lld start=%lld end=%lld peak=%lld min=%lld maxdd=%lld maxdd_ppm=%lld sharpe_ppm=%lld\n",
                        static_cast<long long>(ps.n), static_cast<long long>(ps.start), static_cast<long long>(ps.end),
                        static_cast<long long>(ps.peak), static_cast<long long>(ps.min),
                        static_cast<long long>(ps.max_drawdown), static_cast<long long>(ps.max_drawdown_ppm),
                        static_cast<long long>(ps.sharpe_ppm));
        else
            std::printf("perf    n=%d (insufficient samples)\n", perf_.size());
        std::printf("cost    turnover=%lld fees=%lld parents_lost=%lld parents_expired=%lld zero_fill=%lld"
                    " send_fail=%lld rms_reject=%lld\n",
                    static_cast<long long>(daily_notional_), static_cast<long long>(fees),
                    static_cast<long long>(parent_lost_total_), static_cast<long long>(parent_expired_total_),
                    static_cast<long long>(zero_fill_), static_cast<long long>(send_fail_),
                    static_cast<long long>(rms_reject_));
        if (feed_open_) {
            feed_.refresh_stats();
            const pitlane::feed::FeedStats& fs = feed_.stats();
            std::printf("feed    events=%llu quotes=%llu gaps=%llu resyncs=%llu dropped=%llu"
                        " dups=%llu reordered=%llu snapshots=%llu p50_ns=%u p99_ns=%u max_ns=%u\n",
                        static_cast<unsigned long long>(fs.events), static_cast<unsigned long long>(fs.quotes),
                        static_cast<unsigned long long>(fs.gaps), static_cast<unsigned long long>(fs.resyncs),
                        static_cast<unsigned long long>(fs.dropped),
                        static_cast<unsigned long long>(fs.duplicates),
                        static_cast<unsigned long long>(fs.reordered),
                        static_cast<unsigned long long>(fs.snapshots), fs.p50_ns, fs.p99_ns, fs.max_ns);
        }
        if (ev_ok)
            std::printf("factor  samples=%lld quotes=%lld eval_n=%lld ic_ppm=%lld rank_ic=%lld hit=%lld mom=%lld ofi=%lld\n",
                        static_cast<long long>(samples_), static_cast<long long>(quotes_),
                        static_cast<long long>(ev.n), static_cast<long long>(ev.ic_ppm),
                        static_cast<long long>(ev.rank_ic_ppm), static_cast<long long>(ev.hit_rate_ppm),
                        static_cast<long long>(mom_ppm_.load()), static_cast<long long>(ofi_ppm_.load()));
        else
            std::printf("factor  samples=%lld quotes=%lld eval_n=%d mom=%lld ofi=%lld\n",
                        static_cast<long long>(samples_), static_cast<long long>(quotes_), pipe_.eval_size(),
                        static_cast<long long>(mom_ppm_.load()), static_cast<long long>(ofi_ppm_.load()));
        std::printf("wal     appended=%llu recovered=%llu match=%s\n",
                    static_cast<unsigned long long>(wal_appended_), static_cast<unsigned long long>(wal_recovered_),
                    wal_match_ ? "yes" : "no");
        std::printf("snap    published=%llu latest_seq=%llu match=%s\n",
                    static_cast<unsigned long long>(snap_published_), static_cast<unsigned long long>(snap_latest_),
                    snap_match_ ? "yes" : "no");
        if (q_ok)
            std::printf("tail    quote n=%llu p50=%llu p99=%llu p999=%llu max=%llu\n",
                        static_cast<unsigned long long>(qr.n), static_cast<unsigned long long>(qr.p50),
                        static_cast<unsigned long long>(qr.p99), static_cast<unsigned long long>(qr.p999),
                        static_cast<unsigned long long>(qr.max));
        else
            std::printf("tail    quote n=0 (paper path has no user-space cycles)\n");
        if (r_ok)
            std::printf("tail    report n=%llu p50=%llu p99=%llu p999=%llu max=%llu\n",
                        static_cast<unsigned long long>(rr.n), static_cast<unsigned long long>(rr.p50),
                        static_cast<unsigned long long>(rr.p99), static_cast<unsigned long long>(rr.p999),
                        static_cast<unsigned long long>(rr.max));
        else
            std::printf("tail    report n=0\n");
        std::printf("events  drops=%lld zero_fill=%lld send_fail=%lld rms_reject=%lld\n",
                    static_cast<long long>(event_drops_), static_cast<long long>(zero_fill_),
                    static_cast<long long>(send_fail_), static_cast<long long>(rms_reject_));
        if (failed_) {
            std::printf("result  FAIL %s\n", fail_reason_ ? fail_reason_ : "error");
        } else if (fills_ > 0 && parents_closed_ >= 1 && wal_match_ && snap_match_ && oms_.size() > 0 &&
                   pms_.size() > 0) {
            result_pass_ = true;
            std::printf("result  PASS\n");
        } else {
            std::printf("result  FAIL invariants (fills=%lld parents=%lld wal=%d snap=%d oms=%d pms=%d)\n",
                        static_cast<long long>(fills_), static_cast<long long>(parents_closed_), wal_match_ ? 1 : 0,
                        snap_match_ ? 1 : 0, oms_.size(), pms_.size());
        }
        std::printf("==============================================\n");
        if (log) {
            log->log(result_pass_ ? 2 : 0, lit("[flow] result "), result_pass_ ? lit("PASS") : lit("FAIL"),
                     lit(" fills="), static_cast<int>(fills_), lit(" parents="), static_cast<int>(parents_closed_));
        }
    }

private:
    // A source spec is either a .mbo tape, a UNIX socket path, or
    // udp://GROUP:PORT for a datagram feed. Lane 0 is the primary line and
    // lane 1 the optional A/B backup.
    bool open_mbo_source(const char* spec, int lane, const FlowCfg& cfg) noexcept {
        if (!spec || !spec[0]) return false;
        if (std::strncmp(spec, "udp://", 6) == 0) {
            char group[64]{};
            uint16_t port = 0;
            if (!mbo_udp_addr(spec, group, static_cast<int>(sizeof group), port)) return false;
            return feed_.start_udp(group, port, cfg.mbo_venue, cfg.mbo_tick, lane);
        }
        if (lane == 0 && pitlane::mbo_tape_detail::is_mbo_tape(spec)) {
            return feed_.open_tape(spec, cfg.mbo_venue, cfg.mbo_tick);
        }
        if (lane != 0 && pitlane::mbo_tape_detail::is_mbo_tape(spec)) return false;
        return feed_.start_unix(spec, cfg.mbo_venue, cfg.mbo_tick, lane);
    }

    struct Child {
        uint64_t tag{0};
        uint64_t parent{0};
        uint64_t local{0};
        uint64_t send_cycles{0};
        int64_t qty{0};
        int64_t filled{0};
        uint32_t name{0};
        uint32_t acct{0};
        uint8_t side{0};
        uint8_t venue{0};
        uint8_t used{0};
        uint8_t done_seen{0};
        uint8_t cash_settled{0};
        int64_t px{0};
        int64_t held{0};
        int64_t done_expect{0};
        // Submit time for the ack watchdog. Adopted counter orders leave it 0
        // because recovery already carried their acknowledgement.
        int64_t send_us{0};
        // Set once a withdraw has been sent for a working child. The slot stays
        // until the counter reports the terminal state, so the blotter row and
        // the slot agree; a stalled counter is reaped after the same window.
        uint8_t pulling{0};
        int64_t pull_us{0};
    };

    // Recently closed children. A fill that lands after the cancel still finds
    // the order here. The ring is fixed; a much older tag is dropped.
    struct ClosedChild {
        uint64_t tag{0};
        uint64_t local{0};
        uint64_t parent{0};
        int64_t qty{0};
        int64_t filled{0};
        uint32_t name{0};
        uint32_t acct{0};
        uint8_t side{0};
        uint8_t used{0};
    };
    static constexpr int kClosedCap = 32;

    struct LiveEvent {
        uint64_t tag{0};
        int64_t px{0};
        int64_t qty{0};
        int64_t filled{0};
        int64_t now_us{0};
        uint64_t t1_cycles{0};
        uint64_t gate_ns{0};
        int code{0};
        uint8_t type{0};
        uint8_t status{0};
    };

    struct EventQueue {
        LiveEvent slot[kEventCap];
        std::atomic<uint32_t> head{0};
        std::atomic<uint32_t> tail{0};
        std::atomic_flag lock = ATOMIC_FLAG_INIT;

        bool push(const LiveEvent& e) noexcept {
            while (lock.test_and_set(std::memory_order_acquire)) cpu_relax();
            const uint32_t h = head.load(std::memory_order_relaxed);
            const uint32_t t = tail.load(std::memory_order_relaxed);
            if (h - t >= static_cast<uint32_t>(kEventCap)) {
                lock.clear(std::memory_order_release);
                return false;
            }
            slot[h % kEventCap] = e;
            head.store(h + 1, std::memory_order_release);
            lock.clear(std::memory_order_release);
            return true;
        }

        bool pop(LiveEvent& e) noexcept {
            const uint32_t t = tail.load(std::memory_order_relaxed);
            const uint32_t h = head.load(std::memory_order_acquire);
            if (t == h) return false;
            e = slot[t % kEventCap];
            tail.store(t + 1, std::memory_order_release);
            return true;
        }
    };

    static int day_index(int64_t now_us) noexcept {
        const time_t sec = static_cast<time_t>(now_us / 1000000);
        std::tm tm{};
        localtime_r(&sec, &tm);
        return tm.tm_yday;
    }

    int child_index(uint64_t tag) const noexcept {
        for (int i = 0; i < kChildCap; ++i) {
            if (child_[i].used && child_[i].tag == tag) return i;
        }
        return -1;
    }

    bool top_ready(uint8_t side) const noexcept {
        if (side == static_cast<uint8_t>(Side::Buy))
            return ask_px_.load(std::memory_order_relaxed) > 0 && ask_qty_.load(std::memory_order_relaxed) > 0;
        return bid_px_.load(std::memory_order_relaxed) > 0 && bid_qty_.load(std::memory_order_relaxed) > 0;
    }

    int alloc_child() noexcept {
        for (int i = 0; i < kChildCap; ++i) {
            if (!child_[i].used) return i;
            const OmsOrder* o = oms_.find_local(child_[i].local);
            if (o && (o->phase == static_cast<uint8_t>(Phase::Filled) ||
                      o->phase == static_cast<uint8_t>(Phase::Cancelled) ||
                      o->phase == static_cast<uint8_t>(Phase::Denied) ||
                      o->phase == static_cast<uint8_t>(Phase::Expired))) {
                settle_cash(i);
                child_[i] = Child{};
                return i;
            }
        }
        return -1;
    }

    int send_child(const SorSlice& s, int64_t now_us) noexcept {
        const int ci = alloc_child();
        if (ci < 0) {
            ++send_fail_;
            return 0;
        }
        if (!can_trade_acct(parent_acct_)) {
            // The account's counter gateway is stopped. Retire this slice like
            // any other rejected parent instead of holding a live child that
            // has nowhere to go.
            ++rms_reject_;
            note_strategy_order(true, now_us);
            std::snprintf(reject_text_, sizeof reject_text_, "gateway down on %u",
                          static_cast<unsigned>(parent_name_));
            (void)ems_.on_reject(active_parent_, s.qty);
            parent_lost_ += s.qty;
            parent_lost_total_ += s.qty;
            if (log_) log_->log(1, lit("[flow] gateway down acct="), static_cast<int>(parent_acct_));
            return 0;
        }
        const int64_t sec = now_us / 1000000;
        const uint64_t tag = mint_.next(day_index(now_us), static_cast<int>(sec % 86400));
        if (tag == 0) return 0;

        Intent in{};
        in.tag = tag;
        in.name = parent_name_;
        in.acct = parent_acct_;
        in.px = s.px;
        in.qty = s.qty;
        in.stamp_us = now_us;
        in.side = parent_side_;
        in.act = static_cast<uint8_t>(Act::Enter);
        in.style = static_cast<uint8_t>(Style::Immediate);
        in.src = static_cast<uint8_t>(Src::Auto);

        // A product that cannot open a short lot must never be sold past its
        // long. Clamp the slice, and retire the parent when nothing is left
        // rather than firing tickets the pretrade check can only reject.
        if (short_ok_ && !short_ok_(short_user_, parent_name_) && parent_side_ == static_cast<uint8_t>(Side::Sell)) {
            const int64_t held = net_qty(parent_acct_, parent_name_);
            if (held <= 0) {
                (void)ems_.close(active_parent_);
                return 0;
            }
            if (in.qty > held) in.qty = held;
        }

        RmsReq req{};
        req.acct = parent_acct_;
        req.name = parent_name_;
        req.side = parent_side_;
        req.off = 0;
        req.px = s.px;
        req.qty = in.qty;
        req.last_px = last_px_of(parent_name_);
        req.daily_notional = daily_notional_;
        req.orders_in_window = rate_count_;
        req.live_orders = oms_.active();
        req.free_cash = cash_budget(parent_acct_, parent_name_, now_us);
        req.pos = pms_.find(parent_acct_, parent_name_);
        req.allow_short = short_ok_ ? short_ok_(short_user_, parent_name_) : true;
        if (rules_) {
            RmsRules rr{};
            rules_(rules_user_, parent_acct_, parent_name_, parent_side_, 0, rr);
            req.lot = rr.lot;
            req.lot_min = rr.lot_min;
            req.lot_max = rr.lot_max;
            req.sellable = rr.sellable;
        }
        // This parent belongs to the built-in engine, which never carries an
        // operator strategy id, so it is always gated. A console strategy sends
        // its orders through submit_manual and is exempted there.
        const RmsCode code = rms_.check(req);
        if (code != RmsCode::Ok) {
            ++rms_reject_;
            note_strategy_order(true, now_us);
            std::snprintf(reject_text_, sizeof reject_text_, "%s on %u", rms_code_name(code),
                          static_cast<unsigned>(parent_name_));
            (void)ems_.on_reject(active_parent_, s.qty);
            parent_lost_ += s.qty;
            parent_lost_total_ += s.qty;
            if (log_) log_->log(1, lit("[flow] rms reject "), static_cast<int>(code), lit(" qty="), s.qty);
            return 0;
        }

        OmsOrder draft{};
        draft.local = tag;
        draft.client = tag;
        draft.parent = active_parent_;
        draft.name = parent_name_;
        draft.acct = parent_acct_;
        draft.venue = s.venue;
        draft.px = s.px;
        draft.qty = in.qty;
        draft.side = parent_side_;
        draft.type = 1;
        draft.tif = 3;
        draft.created_us = now_us;
        draft.updated_us = now_us;
        if (!oms_.submit(draft)) {
            ++send_fail_;
            note_strategy_order(true, now_us);
            (void)ems_.on_reject(active_parent_, s.qty);
            parent_lost_ += s.qty;
            parent_lost_total_ += s.qty;
            return 0;
        }
        ++submitted_;

        int rc = -1;
        if (send_) rc = send_(send_user_, in);
        if (rc != 0) {
            ++send_fail_;
            note_strategy_order(true, now_us);
            (void)oms_.reject(tag, now_us);
            (void)ems_.on_reject(active_parent_, s.qty);
            parent_lost_ += s.qty;
            parent_lost_total_ += s.qty;
            return 0;
        }
        note_strategy_order(false, now_us);

        child_[ci] = Child{};
        child_[ci].tag = tag;
        child_[ci].parent = active_parent_;
        child_[ci].local = tag;
        child_[ci].qty = s.qty;
        child_[ci].name = parent_name_;
        child_[ci].acct = parent_acct_;
        child_[ci].side = parent_side_;
        child_[ci].venue = static_cast<uint8_t>(s.venue);
        child_[ci].used = 1;
        child_[ci].px = in.px;
        child_[ci].send_us = now_us;
        if (in.side == static_cast<uint8_t>(Side::Buy)) {
            child_[ci].held = in.px * in.qty;
            cash_held_[acct_slot(child_[ci].acct)] += child_[ci].held;
        }
#ifdef PITLANE_LATENCY_PROBES
        uint64_t c = 0;
        if (cycles_ordered(c)) child_[ci].send_cycles = c;
#endif
        daily_notional_ += s.px * s.qty;
        ++rate_count_;
        push_order(tag, parent_name_, parent_side_, s.qty, 0, s.px,
                   static_cast<uint8_t>(Phase::Working), now_us, in.src, parent_acct_);
        FlowNote note{};
        note.tag = tag;
        note.px = s.px;
        note.qty = s.qty;
        note.name = parent_name_;
        note.kind = static_cast<uint8_t>(WalKind::Intent);
        wal_note(note, now_us);
        return 1;
    }

    void apply_fill(int ci, int64_t px, int64_t qty, int64_t now_us) noexcept {
        if (!child_[ci].used || qty <= 0 || px <= 0) return;
        const OmsOrder* live_order = oms_.find_local(child_[ci].local);
        if (live_order && live_order->phase == static_cast<uint8_t>(Phase::Staged)) {
            // Some venues report the first fill without a separate accepted event.
            if (oms_.ack(child_[ci].local, child_[ci].tag, child_[ci].venue, now_us)) ++acked_;
        }
        OmsFill f{};
        if (!oms_.fill(child_[ci].local, static_cast<uint64_t>(++fill_seq_), qty, px, now_us, f)) {
            if (log_) log_->log(0, lit("[flow] oms fill refused tag="), child_[ci].tag, lit(" qty="), qty);
            return;
        }
        PmsFill pf{};
        pf.acct = child_[ci].acct ? child_[ci].acct : 1;
        pf.name = child_[ci].name;
        pf.side = child_[ci].side;
        pf.qty = f.qty;
        pf.px = f.px;
        pf.fee = f.px * f.qty * 2 / 10000;
        pf.close_qty = 0;
        if (!pms_.apply(pf) && log_) log_->log(0, lit("[flow] pms apply refused name="), pf.name);
        child_[ci].filled += f.qty;
        ++fills_;
        if (clr_) clr_(clr_user_, pf.acct, child_[ci].name, child_[ci].side, f.qty, f.px);
        push_order(child_[ci].tag, child_[ci].name, child_[ci].side, child_[ci].qty, child_[ci].filled,
                   f.px, phase_for(child_[ci].filled, child_[ci].qty), now_us, kSrcKeep, child_[ci].acct);
        publish_snap(now_us);
        FlowNote note{};
        note.tag = child_[ci].tag;
        note.px = f.px;
        note.qty = f.qty;
        note.name = child_[ci].name;
        note.kind = static_cast<uint8_t>(WalKind::Report);
        wal_note(note, now_us);
        // A terminal order report may arrive before its trade reports.
        const uint64_t tag = child_[ci].tag;
        if (child_[ci].done_seen && child_[ci].filled >= child_[ci].done_expect) finish_child(tag, now_us);
    }

    void done_child(uint64_t tag, int64_t filled, int64_t now_us) noexcept {
        const int ci = child_index(tag);
        if (ci < 0) return;
        if (filled <= 0 || child_[ci].filled >= filled) {
            finish_child(tag, now_us);
            return;
        }
        child_[ci].done_seen = 1;
        child_[ci].done_expect = filled;
    }

    void finish_child(uint64_t tag, int64_t now_us) noexcept {
        const int ci = child_index(tag);
        if (ci < 0) return;
        OmsOrder* o = oms_.find_local(child_[ci].local);
        if (o) {
            if (o->phase == static_cast<uint8_t>(Phase::Working) || o->phase == static_cast<uint8_t>(Phase::Partial)) {
                if (oms_.cancel(o->local, now_us) && oms_.confirm_cancel(o->local, now_us)) ++cancels_;
            } else if (o->phase == static_cast<uint8_t>(Phase::Staged)) {
                if (oms_.reject(o->local, now_us)) ++rejects_;
            }
            if (child_[ci].filled == 0) ++zero_fill_;
        }
        const int64_t remaining = child_[ci].qty - child_[ci].filled;
        if (pre_) {
            if (remaining > 0 && pre_->tracking(child_[ci].local)) {
                pre_->on_cancel(child_[ci].acct, 1, o ? o->px : 0, remaining, now_us);
            }
            pre_->on_done(child_[ci].local);
        }
        // Account the filled portion once the child is terminal; a partial
        // fill that ends cancelled must still reduce EMS working and count
        // as done before the unfilled balance is released.
        if (child_[ci].filled > 0 && child_[ci].parent != 0)
            (void)ems_.on_child(child_[ci].parent, child_[ci].tag, child_[ci].filled, true);
        if (remaining > 0 && child_[ci].parent != 0) {
            (void)ems_.on_reject(child_[ci].parent, remaining);
            if (child_[ci].parent == active_parent_) {
                // An IOC slice that expires without a fill is a normal
                // outcome, not a lost order: keep it out of the lost counters
                // while still freeing the parent slot.
                parent_expired_ += remaining;
                parent_expired_total_ += remaining;
            }
        }
        // A terminal child is only "filled" when the counter filled all of it;
        // anything else ended unfilled and must read as cancelled in the blotter.
        const uint8_t end_phase = child_[ci].filled >= child_[ci].qty
                                      ? static_cast<uint8_t>(Phase::Filled)
                                      : static_cast<uint8_t>(Phase::Cancelled);
        push_order(child_[ci].tag, child_[ci].name, child_[ci].side, child_[ci].qty, child_[ci].filled, 0,
                   end_phase, now_us, kSrcKeep, child_[ci].acct);
        settle_cash(ci);
        remember_closed(child_[ci]);
        child_[ci] = Child{};
    }

    // A trade can arrive after the cancel has already closed the child. The
    // order row is still in the book, so the fill is applied there. A fill that
    // does not fit is left for a person to check.
    void apply_closed_fill(uint64_t tag, int64_t px, int64_t qty, int64_t now_us) noexcept {
        const int gi = find_closed(tag);
        if (gi < 0 || qty <= 0 || px <= 0) return;
        ClosedChild& g = closed_[gi];
        OmsFill f{};
        if (!oms_.fill(g.local, static_cast<uint64_t>(++fill_seq_), qty, px, now_us, f)) {
            const OmsOrder* o = oms_.find_local(g.local);
            if (o && o->review && log_) {
                log_->log(1, lit("[flow] fill needs review tag="), tag, lit(" qty="), qty);
            }
            return;
        }
        PmsFill pf{};
        pf.acct = g.acct ? g.acct : 1;
        pf.name = g.name;
        pf.side = g.side;
        pf.qty = f.qty;
        pf.px = f.px;
        pf.fee = f.px * f.qty * 2 / 10000;
        if (!pms_.apply(pf) && log_) log_->log(0, lit("[flow] late pms refused name="), pf.name);
        g.filled += f.qty;
        if (g.parent != 0) (void)ems_.on_late(g.parent, f.qty);
        if (g.side == static_cast<uint8_t>(Side::Buy) && f.px > 0) {
            const int a = acct_slot(g.acct);
            const int64_t spent = f.px > INT64_MAX / f.qty ? INT64_MAX : f.px * f.qty;
            free_cash_[a] = free_cash_[a] > spent ? free_cash_[a] - spent : 0;
        }
        if (clr_) clr_(clr_user_, pf.acct, g.name, g.side, f.qty, f.px);
        ++fills_;
        const uint8_t phase = g.filled >= g.qty ? static_cast<uint8_t>(Phase::Filled)
                                                : static_cast<uint8_t>(Phase::Cancelled);
        push_order(g.tag, g.name, g.side, g.qty, g.filled, f.px, phase, now_us, kSrcKeep, g.acct);
    }

    void remember_closed(const Child& c) noexcept {
        if (c.tag == 0 || c.local == 0) return;
        ClosedChild& g = closed_[closed_at_];
        closed_at_ = (closed_at_ + 1) % kClosedCap;
        g.tag = c.tag;
        g.local = c.local;
        g.parent = c.parent;
        g.qty = c.qty;
        g.filled = c.filled;
        g.name = c.name;
        g.acct = c.acct;
        g.side = c.side;
        g.used = 1;
    }

    int find_closed(uint64_t tag) const noexcept {
        for (int i = 0; i < kClosedCap; ++i) {
            if (closed_[i].used && closed_[i].tag == tag) return i;
        }
        return -1;
    }

    void reject_child(uint64_t tag, int64_t now_us, int code) noexcept {
        const int ci = child_index(tag);
        if (ci < 0) return;
        if (oms_.reject(child_[ci].local, now_us)) ++rejects_;
        if (child_[ci].parent != 0) {
            (void)ems_.on_reject(child_[ci].parent, child_[ci].qty);
            if (child_[ci].parent == active_parent_) {
                parent_lost_ += child_[ci].qty;
                parent_lost_total_ += child_[ci].qty;
            }
            note_strategy_order(true, now_us);
        }
        push_order(child_[ci].tag, child_[ci].name, child_[ci].side, child_[ci].qty, 0, 0,
                   static_cast<uint8_t>(Phase::Denied), now_us, kSrcKeep, child_[ci].acct);
        if (log_) log_->log(1, lit("[flow] reject tag="), tag, lit(" code="), code);
        settle_cash(ci);
        child_[ci] = Child{};
    }

    // A live child must be acknowledged by the counter; a request dropped by a
    // throttled front would otherwise stay Staged forever and cancel_all could
    // only reject it locally. On timeout withdraw by tag as well, because the
    // request may have reached the venue without a report, then fail closed.
    void reap_ack_timeouts(int64_t now_us) noexcept {
        for (int i = 0; i < kChildCap; ++i) {
            if (!child_[i].used) continue;
            if (child_[i].pulling) {
                // Withdraw sent; if the counter never reports the terminal state
                // the slot would leak, so close it out locally after the window.
                if (now_us - child_[i].pull_us >= ack_timeout_us_) {
                    ++pull_timeout_n_;
                    if (log_) log_->log(0, lit("[flow] pull timeout tag="), child_[i].tag, lit(" name="),
                                        static_cast<int>(child_[i].name));
                    finish_child(child_[i].tag, now_us);
                }
                continue;
            }
            if (child_[i].send_us <= 0) continue;
            OmsOrder* o = oms_.find_local(child_[i].local);
            if (!o || o->phase != static_cast<uint8_t>(Phase::Staged)) continue;
            if (now_us - child_[i].send_us < ack_timeout_us_) continue;
            ++ack_timeout_n_;
            const uint64_t tag = child_[i].tag;
            const uint32_t name = child_[i].name;
            if (cancel_) (void)cancel_(cancel_user_, tag, name, child_[i].acct);
            if (log_) log_->log(0, lit("[flow] ack timeout tag="), tag, lit(" name="), static_cast<int>(name));
            if (alarms_)
                (void)alarms_->push(kAlarmOrder, kAlarmCritical,
                                    stage_ == PipeStage::Live ? kEnvLive : kEnvTest, now_us,
                                    "ack timeout tag=%llu name=%u", static_cast<unsigned long long>(tag),
                                    static_cast<unsigned>(name));
            // Keep the slot until the counter answers or the pull watchdog
            // closes it: the request may still be working at the venue, and a
            // late fill must land in the book rather than on an orphaned slot.
            child_[i].pulling = 1;
            child_[i].pull_us = now_us;
        }
    }

    static uint8_t phase_for(int64_t filled, int64_t qty) noexcept {
        if (filled <= 0) return static_cast<uint8_t>(Phase::Working);
        if (filled >= qty) return static_cast<uint8_t>(Phase::Filled);
        return static_cast<uint8_t>(Phase::Partial);
    }

    static constexpr uint8_t kSrcKeep = 0xff;

    void push_order(uint64_t tag, uint32_t name, uint8_t side, int64_t qty, int64_t filled, int64_t px,
                    uint8_t phase, int64_t now_us, uint8_t src = kSrcKeep, uint32_t acct = 0) noexcept {
        FlowOrderRow r{};
        r.tag = tag;
        r.name = name;
        r.acct = acct;
        r.side = side;
        r.phase = phase;
        r.src = src;
        r.qty = qty;
        r.filled = filled;
        r.px = px;
        r.updated_us = now_us;
        // One row per order: refresh in place, then move it to the newest slot.
        for (int i = 0; i < recent_n_; ++i) {
            const int idx = (recent_head_ - recent_n_ + i + kRecentOrders) % kRecentOrders;
            if (recent_[idx].tag != tag) continue;
            if (r.px == 0) r.px = recent_[idx].px;
            if (r.src == kSrcKeep) r.src = recent_[idx].src;
            if (r.acct == 0) r.acct = recent_[idx].acct;
            for (int j = i; j + 1 < recent_n_; ++j) {
                const int dst = (recent_head_ - recent_n_ + j + kRecentOrders) % kRecentOrders;
                const int src = (recent_head_ - recent_n_ + j + 1 + kRecentOrders) % kRecentOrders;
                recent_[dst] = recent_[src];
            }
            recent_[(recent_head_ - 1 + kRecentOrders) % kRecentOrders] = r;
            return;
        }
        recent_[recent_head_] = r;
        recent_head_ = (recent_head_ + 1) % kRecentOrders;
        if (recent_n_ < kRecentOrders) ++recent_n_;
    }

    void rotate_rate_window(int64_t now_us) noexcept {
        const int64_t sec = now_us / 1000000;
        if (sec != rate_sec_) {
            rate_sec_ = sec;
            rate_count_ = 0;
        }
    }

    void publish_snap(int64_t now_us) noexcept {
        if (!snap_) return;
        FlowSnap s{};
        s.seq = snap_->published() + 1;
        int64_t equity = 0;
        int64_t mark = last_px_.load(std::memory_order_relaxed);
        for (int i = 0; i < pms_.size(); ++i) {
            const PmsPos& p = pms_.at(i);
            equity += p.realized;
            int64_t u = 0;
            if (mark > 0 && p.name == 1 && pms_.unrealized(p.acct, p.name, mark, u)) equity += u;
        }
        if (perf_.size() < 4096) (void)perf_.mark(capital_ + equity);
        if (const PmsPos* p = pms_.find(1, 1)) {
            s.net_qty = p->long_qty - p->short_qty;
            s.realized = p->realized;
        }
        s.last_px = last_px_.load(std::memory_order_relaxed);
        s.momentum_ppm = mom_ppm_.load(std::memory_order_relaxed);
        s.ofi_ppm = ofi_ppm_.load(std::memory_order_relaxed);
        s.orders = static_cast<int32_t>(submitted_);
        s.fills = static_cast<int32_t>(fills_);
        s.parents_closed = static_cast<int32_t>(parents_closed_);
        s.payload_orders = oms_.size();
        snap_->publish(s);
        snap_published_ = s.seq;
        last_snap_us_ = now_us;
    }

    void wal_note(const FlowNote& n, int64_t now_us) noexcept {
        if (!wal_open_) return;
        (void)wal_append_item(wal_, static_cast<WalKind>(n.kind), n, static_cast<uint64_t>(now_us));
    }

    int64_t last_local_us() const noexcept { return last_us_.load(std::memory_order_relaxed); }

    void fail(const char* why) noexcept {
        if (!failed_) {
            failed_ = 1;
            fail_reason_ = why;
            if (log_) log_->log(0, lit("[flow] fail "), why);
        }
    }

    Oms<1024> oms_{};
    Pms<64> pms_{};
    Rms rms_{};
    Ems<8, 4> ems_{};
    FactorPipeline<4, 128, 1024> pipe_{};
    TailBoard tail_{};
    WalView wal_{};
    MapInfo snap_map_{};
    SnapRing<FlowSnap, 64>* snap_{nullptr};
    EventQueue queue_{};
    Child child_[kChildCap]{};
    ClosedChild closed_[kClosedCap]{};
    int closed_at_{0};
    FlowOrderRow recent_[kRecentOrders]{};
    int recent_head_{0};
    int recent_n_{0};
    SorSlice slices_[8]{};
    IdMint mint_{1, 1};

    SendFn send_{nullptr};
    void* send_user_{nullptr};
    bool autotrade_{true};
    CancelFn cancel_{nullptr};
    void* cancel_user_{nullptr};
    ExecFn exec_{nullptr};
    void* exec_user_{nullptr};
    GateFn gate_{nullptr};
    void* gate_user_{nullptr};
    CounterFn counter_{nullptr};
    void* counter_user_{nullptr};
    ControlPlane* control_{nullptr};
    pitlane::SeriesSet* series_{nullptr};
    OpsBeatFn ops_{nullptr};
    void* ops_user_{nullptr};
    int64_t ops_gap_us_{0};
    int64_t last_ops_us_{0};
    int64_t last_reap_us_{0};
    AlarmBoard* alarms_{nullptr};
    PreTradeGuard* pre_{nullptr};
    SubQueue* subs_{nullptr};
    ShortFn short_ok_{nullptr};
    void* short_user_{nullptr};
    RulesFn rules_{nullptr};
    void* rules_user_{nullptr};
    RiskExemptFn risk_exempt_{nullptr};
    void* risk_exempt_user_{nullptr};
    char next_strat_tag_[24]{};
    int64_t risk_bypassed_{0};
    char reject_text_[96]{};
    ClrFn clr_{nullptr};
    void* clr_user_{nullptr};
    WireLog* log_{nullptr};
    Desk* sig_desk_{nullptr};
    bool emit_signals_{true};
    PipeStage stage_{PipeStage::Live};
    int mode_{0};
    trading_venue::VenueHub hub_{};
    pitlane::feed::MboFeed feed_{};
    char mbo_snapshot_[256]{};
    int64_t last_mbo_snap_us_{0};
    bool feed_open_{false};
    bool open_{false};
    bool wal_open_{false};
    bool hold_{false};

    char wal_path_[512]{};
    char snap_path_[512]{};

    std::atomic<int64_t> bid_px_{0};
    std::atomic<int64_t> ask_px_{0};
    std::atomic<int64_t> bid_qty_{0};
    std::atomic<int64_t> ask_qty_{0};
    std::atomic<int64_t> last_px_{0};
    // The price band compares a child against its own instrument, not the first
    // configured name. Manual and strategy orders on any subscribed name read
    // this table; the name-1 mirror above still drives the PnL and header.
    static constexpr uint32_t kPxNameCap = 1024;
    std::atomic<int64_t> last_px_by_name_[kPxNameCap]{};
    int64_t last_px_of(uint32_t name) const noexcept {
        return name < kPxNameCap ? last_px_by_name_[name].load(std::memory_order_relaxed) : 0;
    }

    // Cash gate in px*qty units. A fresh counter snapshot wins over the
    // configured value; without one the configured gate applies. The budget is
    // margin-scaled when the instrument's margin rate is known, so futures use
    // their real buying power instead of full notional. Locally reserved buy
    // notional is subtracted either way, so back-to-back orders cannot spend
    // the same cash twice before the next ledger poll lands.
    static constexpr int64_t kCounterCashStaleUs = 30000000;
    int64_t cash_budget(uint32_t acct, uint32_t name, int64_t now_us) const noexcept {
        const int a = acct_slot(acct);
        int64_t base = free_cash_[a];
        const int64_t counter_cash = counter_cash_[a];
        if (counter_cash_us_[a] > 0) {
            if (now_us - counter_cash_us_[a] > kCounterCashStaleUs) {
                base = 0;
            } else {
                const int64_t mult = mult_fn_ ? mult_fn_(mult_user_, name) : 0;
                const int64_t m = mult > 0 ? mult : 1;
                const int64_t margin = margin_fn_ ? margin_fn_(margin_user_, name) : 0;
                if (margin > 0) {
                    // margin = px4/1e4 * mult * qty * margin_ppm/1e6, so the
                    // raw-notional budget is available * 1e10 / (mult*margin).
                    int64_t denom = m;
                    if (margin > INT64_MAX / denom) denom = INT64_MAX;
                    else denom *= margin;
                    base = denom > 0 && counter_cash <= INT64_MAX / 10000000000ll
                               ? counter_cash * 10000000000ll / denom
                               : INT64_MAX;
                } else {
                    base = counter_cash > INT64_MAX / 10000 ? INT64_MAX : counter_cash * 10000 / m;
                }
            }
        }
        return base > cash_held_[a] ? base - cash_held_[a] : 0;
    }

    // Consecutive strategy rejects mean the signal or the account is wrong,
    // not that the next slice will work. Trip a cooldown instead of burning
    // the counter's reject budget; manual tickets keep working.
    void note_strategy_order(bool rejected, int64_t now_us) noexcept {
        if (!strategy_breaker_.on_result(rejected, strategy_breaker_on_ != 0, strategy_reject_limit_,
                                         strategy_pause_us_, now_us))
            return;
        want_side_.store(0, std::memory_order_release);
        if (log_) log_->log(0, lit("[flow] strategy breaker tripped; orders paused for "), strategy_pause_us_);
        if (alarms_)
            (void)alarms_->push(kAlarmReject, kAlarmCritical,
                                stage_ == PipeStage::Live ? kEnvLive : kEnvTest, now_us,
                                "strategy breaker: %d consecutive rejects", strategy_reject_limit_);
    }
    bool strategy_paused(int64_t now_us) const noexcept {
        return strategy_breaker_.paused(strategy_breaker_on_ != 0, now_us);
    }
    int64_t strategy_trips() const noexcept { return strategy_breaker_.trips(); }
    std::atomic<int64_t> last_us_{0};
    std::atomic<int64_t> mom_ppm_{0};
    std::atomic<int64_t> ofi_ppm_{0};
    std::atomic<uint8_t> want_side_{0};
    std::atomic<uint32_t> want_name_{0};
    std::atomic<int64_t> want_stamp_{0};
    std::atomic<uint8_t> has_parent_{0};
    std::atomic<int64_t> last_parent_us_{0};

    int64_t prev_px_{0};
    int64_t signal_ppm_{10};
    int8_t sign_{1};
    uint8_t cfg_kind_{2};
    uint16_t cfg_window_{16};
    int32_t confirm_slot_{-1};
    PerfCurve<4096> perf_{};
    int64_t parent_gap_us_{5000000};
    int64_t horizon_us_{60000000};
    int64_t interval_us_{20000000};
    // A live child must be acknowledged by the counter within this window.
    // Without it a dropped or throttled request leaves the child hanging until
    // a restart reconciles it, with no operator-visible feedback.
    int64_t ack_timeout_us_{10000000};
    int64_t ack_timeout_n_{0};
    int64_t pull_timeout_n_{0};
    int64_t capital_{0};
    // One funding account per counter; accounts.conf caps at 8, leave headroom
    // so a gateway binding a higher numeric token still lands in range.
    static constexpr uint32_t kAcctCap = 16;
    static int acct_slot(uint32_t acct) noexcept {
        return acct < kAcctCap ? static_cast<int>(acct) : 0;
    }
    int64_t free_cash_[kAcctCap]{};
    int64_t cash_held_[kAcctCap]{};
    int64_t counter_cash_[kAcctCap]{};
    int64_t counter_cash_us_[kAcctCap]{};
    MultFn mult_fn_{nullptr};
    void* mult_user_{nullptr};
    MarginFn margin_fn_{nullptr};
    void* margin_user_{nullptr};
    uint8_t strategy_breaker_on_{1};
    int32_t strategy_reject_limit_{20};
    int64_t strategy_pause_us_{30000000};
    StrategyBreaker strategy_breaker_{};
    uint64_t active_parent_{0};
    int64_t qty_unit_{1};
    int64_t parent_total_{kParentQty};
    uint32_t parent_name_{0};
    uint32_t parent_acct_{1};
    uint8_t parent_side_{0};
    int64_t parent_lost_{0};
    int64_t parent_lost_total_{0};
    int64_t parent_expired_{0};
    int64_t parent_expired_total_{0};
    int64_t daily_notional_{0};
    int32_t rate_count_{0};
    int64_t rate_sec_{0};
    int64_t last_snap_us_{0};
    uint64_t snap_published_{0};

    int64_t submitted_{0};
    int64_t acked_{0};
    int64_t fills_{0};
    int64_t rejects_{0};
    int64_t cancels_{0};
    int64_t zero_fill_{0};
    int64_t send_fail_{0};
    int64_t rms_reject_{0};
    int64_t parents_closed_{0};
    std::atomic<int64_t> samples_{0};
    std::atomic<int64_t> quotes_{0};
    int64_t event_drops_{0};
    uint64_t fill_seq_{0};

    uint64_t wal_appended_{0};
    uint64_t wal_recovered_{0};
    uint64_t snap_latest_{0};
    bool wal_match_{false};
    bool snap_match_{false};
    bool result_pass_{false};
    uint8_t failed_{0};
    const char* fail_reason_{nullptr};
};

} // namespace pitlane
