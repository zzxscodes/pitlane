#pragma once

// Strategy role: reads quotes and writes intents. It never talks to a counter.

#include "roles_common.hpp"
#include "same_strat.hpp"
#include "../study_conf.hpp"

namespace trading_mp {

inline int run_strat_role(const pitlane::Account& acct, const pitlane::StratCfg& strat,
                          pitlane::Desk* desk, MpShare* share, uint32_t strat_acct, int seat,
                          std::atomic<bool>* stop) {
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

    const uint32_t name = 1;  // first configured instrument
    // One site per seat so several strategy processes never mint the same tag;
    // seat 0 keeps the historical site 2 (the engine mints site 1).
    pitlane::IdMint mint(static_cast<uint16_t>(pitlane::kStrategySiteBase + seat), 1);
    mint.seed_serial(static_cast<uint32_t>(now_us() & 0x00ffff00u));

    // Each seat reads the broadcast mirrors with its own cursor, starting at the
    // current tail so a restarted strategy never replays history.
    pitlane::BroadcastRing<pitlane::QuoteLite, pitlane::kQuoteLiteCap>::Reader qreader =
        desk->quote_lites.reader();
    pitlane::BroadcastRing<pitlane::MboNote, pitlane::kMboCap>::Reader mreader = desk->mbo.reader();
    pitlane::BroadcastRing<pitlane::Report, pitlane::kReportCap>::Reader rreader =
        desk->strat_reports.reader();

    using Eng = pitlane::SameEngine<2, 256, 64, 32>;
    static Eng eng;
    trading_same::FactorStrategy factor;
    factor.mint = &mint;
    factor.name = name;
    factor.acct = strat_acct;
    factor.qty = strat.strategy_qty > 0 ? strat.strategy_qty : 1;
    factor.threshold_ppm = strat.strategy_threshold_ppm;
    factor.cooldown_us = strat.strategy_cooldown_us;
    factor.sign = 1;
    factor.src = strat.strategy_manual ? static_cast<uint8_t>(pitlane::Src::Manual)
                                       : static_cast<uint8_t>(pitlane::Src::Auto);
    // The console's "apply" writes this file. The seat trades that factor, so
    // research, backtest, and this process stay on one strategy.
    uint8_t kind = static_cast<uint8_t>(pitlane::FactorKind::Momentum);
    uint16_t window = 16;
    char study_path[600];
    std::snprintf(study_path, sizeof study_path, "%s/research.conf", acct.work_dir.c_str());
    pitlane::StudyCfg study{};
    if (pitlane::study_conf_load(study_path, study) && study.kind >= 1 && study.kind <= 8) {
        kind = study.kind;
        if (study.window > 0) window = study.window;
        if (study.sign == 1 || study.sign == -1) factor.sign = study.sign;
        if (study.signal_ppm > 0) factor.threshold_ppm = study.signal_ppm;
        log.log(2, pitlane::lit("[strat] research.conf kind="), static_cast<int>(kind),
                pitlane::lit(" window="), static_cast<int>(window), pitlane::lit(" sign="),
                static_cast<int>(factor.sign), pitlane::lit(" signal_ppm="), factor.threshold_ppm);
    }
    if (!factor.arm(kind, window)) {
        log.log(1, pitlane::lit("[strat] factor arm failed"));
        log.flush();
        return 2;
    }
    eng.set_seat(seat);
    eng.bind(factor);
    eng.bind_desk(desk);
    if (!eng.set_up()) {
        log.log(1, pitlane::lit("[strat] engine setup failed"));
        log.flush();
        return 2;
    }

    pitlane::CycleScale scale{};
    const bool scale_ok = pitlane::cycle_warm(scale, 10);
    pitlane::HopLedger shop{};
    int64_t last_pub = 0;
    char pname[24];
    std::snprintf(pname, sizeof pname, "strat%d", seat);
    while (!stop->load(std::memory_order_acquire)) {
        uint64_t c0 = 0;
        if (scale_ok) (void)pitlane::cycles_ordered(c0);
        const int64_t now = now_us();
        const int orders_before = factor.orders;
        const int moved = trading_same::poll_seat(*desk, eng, qreader, mreader, rreader, now);
        if (factor.orders > orders_before) {
            log.log(2, pitlane::lit("[strat] intent orders="), factor.orders, pitlane::lit(" fills="), factor.fills);
        }

        if (scale_ok && moved > 0) {
            uint64_t c1 = 0;
            (void)pitlane::cycles_ordered(c1);
            uint64_t ns = 0;
            if (pitlane::scale_span(scale, c0, c1, ns) && ns != 0) {
                shop.note(pitlane::kHopSignal, ns);
                shop.note_total(ns);
            }
        }
        if (share && (last_pub == 0 || now - last_pub >= 1000000)) {
            mp_proc_hop_publish(share, pname, shop, now);
            last_pub = now;
        }
        if (moved == 0) {
            timespec ts{0, 200000};
            nanosleep(&ts, nullptr);
        }
    }
    log.log(2, pitlane::lit("[mp] strategy role stop"));
    log.flush();
    return 0;
}

}  // namespace trading_mp
