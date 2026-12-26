#pragma once

// Strategy role: reads quotes and writes intents. It never talks to a counter.

#include "roles_common.hpp"
#include "same_strat.hpp"
#include "../study_conf.hpp"

namespace trading_mp {

inline int run_strat_role(const pitlane::Account& acct, const pitlane::StratCfg& strat,
                          pitlane::Desk* desk, MpShare* share, uint32_t strat_acct, int seat,
                          std::atomic<bool>* stop, uint32_t name_filter = 0) {
    if (!role_mkdir(acct.work_dir.c_str())) {
        std::fprintf(stderr, "[strat] work dir %s\n", acct.work_dir.c_str());
        return 2;
    }
    char role[32];
    std::snprintf(role, sizeof role, "strat%d", seat);
    char log_path[600];
    role_log_path(acct.log_path.c_str(), role, log_path, sizeof log_path);
    pitlane::WireLog log(log_path, 3);
    log.log(2, pitlane::lit("[mp] strategy role start seat="), seat, pitlane::lit(" work="),
            acct.work_dir.c_str());

    const uint32_t name = name_filter ? name_filter : 1;  // default: first configured instrument
    // One site per seat so several strategy processes never mint the same tag;
    // seat 0 keeps the historical site 2 (the engine mints site 1).
    pitlane::IdMint mint(static_cast<uint16_t>(pitlane::kStrategySiteBase + seat), 1);
    mint.seed_serial(static_cast<uint32_t>(now_us() & 0x00ffff00u));

    // Each seat reads the broadcast mirrors with its own cursor, starting at the
    // current tail so a restarted strategy never replays history.
    pitlane::BroadcastRing<pitlane::QuoteLite, pitlane::kQuoteLiteCap>::Reader qreader =
        desk->quote_lites.reader();
    pitlane::BroadcastRing<pitlane::MboNote, pitlane::kMboCap>::Reader mreader = desk->mbo.reader();
    pitlane::BroadcastRing<pitlane::SigNote, pitlane::kSigCap>::Reader sreader = desk->signals.reader();
    pitlane::BroadcastRing<pitlane::Report, pitlane::kReportCap>::Reader rreader =
        desk->strat_reports.reader();

    using Eng = pitlane::SameEngine<2, 256, 64, 32>;
    static Eng eng;
    trading_same::FactorStrategy factor;
    trading_same::SignalStrategy sigstrat;
    pitlane::SameStrategy* live = nullptr;
    const int64_t qty = strat.strategy_qty > 0 ? strat.strategy_qty : 1;
    const uint8_t src = strat.strategy_manual ? static_cast<uint8_t>(pitlane::Src::Manual)
                                              : static_cast<uint8_t>(pitlane::Src::Auto);
    const bool signal_mode = strat.strategy_signal != 0;
    int64_t threshold = strat.strategy_threshold_ppm;
    int8_t sign = 1;
    // The console's "apply" writes this file. The seat trades that factor, so
    // research, backtest, and this process stay on one strategy.
    uint8_t kind = static_cast<uint8_t>(pitlane::FactorKind::Momentum);
    uint16_t window = 16;
    char study_path[600];
    std::snprintf(study_path, sizeof study_path, "%s/research.conf", acct.work_dir.c_str());
    pitlane::StudyCfg study{};
    const bool have_study = pitlane::study_conf_load(study_path, study);
    if (have_study && ((study.kind >= 1 && study.kind <= 8) || (study.kind >= 10 && study.kind <= 13))) {
        kind = study.kind;
        if (study.window > 0) window = study.window;
        if (study.sign == 1 || study.sign == -1) sign = study.sign;
        if (study.signal_ppm > 0) threshold = study.signal_ppm;
        log.log(2, pitlane::lit("[strat] research.conf kind="), static_cast<int>(kind),
                pitlane::lit(" window="), static_cast<int>(window), pitlane::lit(" sign="),
                static_cast<int>(sign), pitlane::lit(" signal_ppm="), threshold);
    }
    if (signal_mode) {
        sigstrat.mint = &mint;
        sigstrat.name = name;
        sigstrat.acct = strat_acct;
        sigstrat.qty = qty;
        sigstrat.threshold_ppm = threshold;
        sigstrat.cooldown_us = strat.strategy_cooldown_us;
        sigstrat.sign = sign;
        sigstrat.src = src;
        live = &sigstrat;
        log.log(2, pitlane::lit("[strat] consumes desk signals seat="), seat);
    } else {
        factor.mint = &mint;
        factor.name = name;
        factor.acct = strat_acct;
        factor.qty = qty;
        factor.threshold_ppm = threshold;
        factor.cooldown_us = strat.strategy_cooldown_us;
        factor.sign = sign;
        factor.src = src;
        if (!factor.arm(kind, window)) {
            log.log(1, pitlane::lit("[strat] factor arm failed"));
            log.flush();
            return 2;
        }
        live = &factor;
    }
    eng.set_seat(seat);
    eng.bind(*live);
    eng.bind_desk(desk);
    if (!eng.set_up()) {
        log.log(1, pitlane::lit("[strat] engine setup failed"));
        log.flush();
        return 2;
    }

    pitlane::HopLedger shop{};
#ifdef PITLANE_LATENCY_PROBES
    pitlane::CycleScale scale{};
    const bool scale_ok = pitlane::cycle_warm(scale, 10);
#endif
    int64_t last_pub = 0;
    char pname[24];
    std::snprintf(pname, sizeof pname, "strat%d", seat);
    const auto total_orders = [&]() { return signal_mode ? sigstrat.orders : factor.orders; };
    const auto total_fills = [&]() { return signal_mode ? sigstrat.fills : factor.fills; };
    int64_t last_row_pub = 0;
    const int64_t started_us = now_us();
    // Publish the seat row the engine console merges with its in-process
    // StrategyRegistry. Every 250 ms is enough for the live curves while the
    // shared slot stays a small fixed-size seqlock record.
    const auto publish_row = [&](uint8_t state, const char* note) {
        if (!share) return;
        pitlane::StratRow row{};
        std::snprintf(row.id, sizeof row.id, "seat%d", seat);
        row.state = state;
        row.kind = kind;
        row.window = window;
        row.sign = sign;
        row.env = strat.paper ? pitlane::kEnvTest : pitlane::kEnvLive;
        row.acct = strat_acct;
        row.instrument = name;
        row.threshold_ppm = threshold;
        row.qty = qty;
        row.factor = signal_mode ? sigstrat.last_signal : factor.last_signal;
        row.signals = total_orders();
        row.orders = total_orders();
        row.rejects = signal_mode ? sigstrat.rejected : factor.rejected;
        row.fills = total_fills();
        row.fill_qty = signal_mode ? sigstrat.book.fill_qty : factor.book.fill_qty;
        row.turnover = signal_mode ? sigstrat.turnover : factor.turnover;
        row.wins = signal_mode ? sigstrat.wins : factor.wins;
        row.rounds = signal_mode ? sigstrat.round_trips : factor.round_trips;
        row.position = signal_mode ? sigstrat.book.net_pos : factor.book.net_pos;
        row.realized = signal_mode ? sigstrat.book.realized : factor.book.realized;
        row.unrealized = signal_mode ? sigstrat.book.unrealized() : factor.book.unrealized();
        row.last_sig_us = signal_mode ? sigstrat.last_emit : factor.last_emit;
        row.started_us = started_us;
        row.origin = 1;
        row.seat = static_cast<uint8_t>(seat);
        const char* app_env = std::getenv("PITLANE_APP_NAME");
        if (app_env && app_env[0]) std::snprintf(row.app, sizeof row.app, "%s", app_env);
        else if (role_supervised()) std::snprintf(row.app, sizeof row.app, "strat%d", seat);
        std::snprintf(row.note, sizeof row.note, "%s", note ? note : "");
        mp_strat_publish(share, seat, row, now_us());
    };
    publish_row(pitlane::kStratRunning, "running");
    pitlane::SpinWait pace;
    while (!stop->load(std::memory_order_acquire)) {
#ifdef PITLANE_LATENCY_PROBES
        uint64_t c0 = 0;
        if (scale_ok) (void)pitlane::cycles_ordered(c0);
#endif
        const int64_t now = now_us();
        const int orders_before = total_orders();
        const int moved =
            trading_same::poll_seat(*desk, eng, qreader, mreader, sreader, rreader, now);
        if (total_orders() > orders_before) {
            log.log(2, pitlane::lit("[strat] intent orders="), total_orders(), pitlane::lit(" fills="),
                    total_fills());
        }

#ifdef PITLANE_LATENCY_PROBES
        if (scale_ok && moved > 0) {
            uint64_t c1 = 0;
            (void)pitlane::cycles_ordered(c1);
            uint64_t ns = 0;
            if (pitlane::scale_span(scale, c0, c1, ns) && ns != 0) {
                shop.note(pitlane::kHopSignal, ns);
                shop.note_total(ns);
            }
        }
#endif
        if (share && (last_pub == 0 || now - last_pub >= 1000000)) {
            mp_proc_hop_publish(share, pname, shop, now);
            last_pub = now;
        }
        if (share && (last_row_pub == 0 || now - last_row_pub >= 250000)) {
            publish_row(pitlane::kStratRunning, "running");
            last_row_pub = now;
        }
        if (moved == 0) {
            pace.relax();
        } else {
            pace.reset();
        }
    }
    publish_row(pitlane::kStratStopped, "stopped");
    log.log(2, pitlane::lit("[mp] strategy role stop"));
    log.flush();
    return 0;
}

}  // namespace trading_mp
