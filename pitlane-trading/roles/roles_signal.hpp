#pragma once

// Signal role: turns the shared quote ring into signal bars.
//
// It is the only writer of `desk->signals` while it runs. Strategy seats read
// that broadcast lane instead of recomputing factors, so a slow or stopped
// strategy never stalls the producer and one computation feeds every seat.
// The role never touches the order path.

#include "roles_common.hpp"
#include "../signal_producer.hpp"
#include "../study_conf.hpp"

#include <memory>
#include <new>

namespace trading_mp {

inline int run_signal_role(const pitlane::Account& acct, const pitlane::StratCfg& strat,
                           pitlane::Desk* desk, MpShare* share, const char* sys_conf, int signal_slots,
                           std::atomic<bool>* stop, int cluster_node = 0) {
    if (!role_mkdir(acct.work_dir.c_str())) {
        std::fprintf(stderr, "[signal] work dir %s\n", acct.work_dir.c_str());
        return 2;
    }
    char log_path[600];
    role_log_path(acct.log_path.c_str(), "signal", log_path, sizeof log_path);
    pitlane::WireLog log(log_path, 3);
    log.log(2, pitlane::lit("[mp] signal role start work="), acct.work_dir.c_str());

    // The console's research tab writes this file; the signal role publishes
    // the same factor the strategy and the backtest use.
    uint8_t kind = static_cast<uint8_t>(pitlane::FactorKind::Momentum);
    uint16_t window = 16;
    char study_path[600];
    std::snprintf(study_path, sizeof study_path, "%s/research.conf", acct.work_dir.c_str());
    pitlane::StudyCfg study{};
    if (pitlane::study_conf_load(study_path, study)) {
        kind = study.kind;
        if (study.window > 0) window = study.window;
        log.log(2, pitlane::lit("[signal] research.conf kind="), static_cast<int>(kind),
                pitlane::lit(" window="), static_cast<int>(window));
    }

    // The producer carries one factor pipeline per soft slot and can be several
    // megabytes at the maximum slot count, so keep it off the process stack.
    std::unique_ptr<trading_same::SignalProducer> own(
        new (std::nothrow) trading_same::SignalProducer());
    if (!own) return 2;
    trading_same::SignalProducer& producer = *own;
    if (!producer.set_slots(signal_slots)) return 2;
    const int n_names = acct.instruments.size() < static_cast<std::size_t>(producer.slots())
                            ? static_cast<int>(acct.instruments.size())
                            : producer.slots();
    for (int i = 0; i < n_names; ++i) {
        trading_same::SignalSpecIn spec{};
        spec.name = static_cast<uint32_t>(i + 1);
        spec.kind = kind;
        spec.window = window;
        spec.gap_us = strat.signal_gap_us;
        if (!producer.add(spec)) {
            log.log(1, pitlane::lit("[signal] configure name="), static_cast<int>(i + 1), pitlane::lit(" failed"));
            log.flush();
            return 2;
        }
    }
    if (producer.size() <= 0) {
        log.log(0, pitlane::lit("[signal] no instruments"));
        log.flush();
        return 2;
    }

    char role_buf[24]{};
    if (cluster_node > 0)
        std::snprintf(role_buf, sizeof role_buf, "signal@%d", cluster_node);
    else
        std::snprintf(role_buf, sizeof role_buf, "signal");
    const char* role = role_buf;
    const uint64_t pid = static_cast<uint64_t>(::getpid());
    mp_gw_state(share, role, 0, static_cast<uint8_t>(pitlane::kGwRole), pitlane::kGwRunning, 0, 0, 0, pid,
                sys_conf);

    uint64_t cur = desk->quotes.tail();
    int64_t bars = 0;
    int64_t quotes = 0;
    int64_t last_state = 0;
    pitlane::SpinWait pace;
    int64_t now = now_us();
    uint32_t laps = 0;
    while (!stop->load(std::memory_order_acquire)) {
        const int moved = pitlane::ring_take(desk->quotes, cur, pitlane::kSignalReader, false,
                                             [&](const pitlane::Quote& q) {
                                                 ++quotes;
                                                 pitlane::SigNote note{};
                                                 if (!producer.on_quote(q, note)) return;
                                                 const int32_t corp = desk->signal_book.corp(note.name);
                                                 note.corp_ppm = corp;
                                                 for (int i = 0; i < note.n_read && i < pitlane::kSigReadings; ++i)
                                                     note.read[i].corp_ppm = corp;
                                                 desk->signal_book.file(note);
                                                 desk->signals.publish(note);
                                                 ++bars;
                                             });
        if (moved > 0 || (++laps & 63u) == 0u) now = now_us();
        if (now - last_state >= 1000000) {
            last_state = now;
            mp_gw_state(share, role, 0, static_cast<uint8_t>(pitlane::kGwRole), pitlane::kGwRunning,
                        static_cast<uint64_t>(bars), static_cast<uint64_t>(quotes), 0, pid, sys_conf);
        }
        if (moved == 0) {
            pace.relax();
        } else {
            pace.reset();
        }
    }
    mp_gw_state(share, role, 0, static_cast<uint8_t>(pitlane::kGwRole), pitlane::kGwStopped,
                static_cast<uint64_t>(bars), static_cast<uint64_t>(quotes), 0, pid, sys_conf);
    log.log(2, pitlane::lit("[mp] signal role stop bars="), bars, pitlane::lit(" quotes="), quotes);
    log.flush();
    return 0;
}

}  // namespace trading_mp
