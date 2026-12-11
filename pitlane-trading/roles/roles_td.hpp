#pragma once

// Trading-counter roles: drain desk orders to the counter and publish reports
// back into the desk, including the multi-leg fan-out across several accounts.

#include "roles_common.hpp"

namespace trading_mp {

struct TdSink {
    pitlane::Desk* desk{nullptr};    // Audience of a report. The engine reader when the engine is local, the
    // relay reader when it runs on another host, both when both apply.
    uint64_t report_mask{1ull << pitlane::kStratReader};
    // Recovery can emit one terminal report per durable row (up to the index
    // capacity) before the loop drains, so leave room for a full reconcile.
    Box<ReportMsg, 1024> reports{};
    Box<LedgerMsg, 4> ledgers{};
};

inline void td_push_report(TdSink* sink, const pitlane::Report& r) noexcept {
    ReportMsg m{};
    m.report = r;
    (void)sink->reports.push(m);
}

inline void td_accept(void* user, const pitlane::LiveOrder& lo, int64_t now, uint64_t) {
    auto* sink = static_cast<TdSink*>(user);
    pitlane::Report r{};
    r.tag = lo.tag;
    r.name = lo.name;
    r.stamp_us = now;
    r.phase = static_cast<uint8_t>(pitlane::Phase::Working);
    td_push_report(sink, r);
}

inline void td_trade(void* user, uint64_t tag, uint32_t name, int64_t px, int64_t qty, int64_t now) {
    auto* sink = static_cast<TdSink*>(user);
    pitlane::Report r{};
    r.tag = tag;
    r.name = name;
    r.px = px;
    r.qty = qty;
    r.stamp_us = now;
    r.phase = static_cast<uint8_t>(pitlane::Phase::Partial);
    td_push_report(sink, r);
}

inline void td_done(void* user, uint64_t tag, int64_t filled, int status, int64_t now) {
    auto* sink = static_cast<TdSink*>(user);
    pitlane::Report r{};
    r.tag = tag;
    r.qty = filled;
    r.why = static_cast<uint16_t>(status & 0xffff);
    r.stamp_us = now;
    r.phase = static_cast<uint8_t>(filled > 0 ? pitlane::Phase::Filled : pitlane::Phase::Cancelled);
    td_push_report(sink, r);
}

inline void td_reject(void* user, uint64_t tag, int err, int64_t now) {
    auto* sink = static_cast<TdSink*>(user);
    pitlane::Report r{};
    r.tag = tag;
    r.why = static_cast<uint16_t>(err & 0xffff);
    r.stamp_us = now;
    r.phase = static_cast<uint8_t>(pitlane::Phase::Denied);
    td_push_report(sink, r);
}

inline void td_ledger(void* user, int kind, const pitlane::LedgerAsset* assets, int n_assets,
                      const pitlane::LedgerPosition* positions, int n_positions, int64_t stamp_us) {
    auto* sink = static_cast<TdSink*>(user);
    LedgerMsg m{};
    m.kind = static_cast<uint8_t>(kind);
    m.stamp_us = stamp_us;
    if (kind == 1) {
        m.n_assets = n_assets < 8 ? n_assets : 8;
        for (int i = 0; i < m.n_assets; ++i) m.assets[i] = assets[i];
    } else if (kind == 2) {
        m.n_positions = n_positions < 64 ? n_positions : 64;
        for (int i = 0; i < m.n_positions; ++i) m.positions[i] = positions[i];
    }
    (void)sink->ledgers.push(m);
}

inline void td_flush(TdSink* sink) noexcept {
    for (;;) {
        ReportMsg m{};
        if (!sink->reports.peek(m)) break;
        if (!sink->desk->reports.publish(m.report, sink->report_mask)) break;
        (void)sink->reports.pop(m);
    }
    for (;;) {
        LedgerMsg m{};
        if (!sink->ledgers.peek(m)) break;
        const uint64_t mask = sink->report_mask;
        bool ok = true;
        if (m.kind == 1) {
            if (m.n_assets == 0) {
                // An empty book still has to answer, or the console would wait
                // forever for the first ledger round.
                pitlane::LedgerAssetNote note{};
                note.seq = 0;
                note.last = 1;
                ok = sink->desk->ledger_assets.publish(note, mask);
            }
            for (int i = 0; i < m.n_assets && ok; ++i) {
                pitlane::LedgerAssetNote note{};
                note.seq = static_cast<uint32_t>(i);
                note.last = static_cast<uint8_t>(i + 1 == m.n_assets);
                note.row = m.assets[i];
                ok = sink->desk->ledger_assets.publish(note, mask);
            }
        } else {
            if (m.n_positions == 0) {
                pitlane::LedgerPositionNote note{};
                note.seq = 0;
                note.last = 1;
                ok = sink->desk->ledger_positions.publish(note, mask);
            }
            for (int i = 0; i < m.n_positions && ok; ++i) {
                pitlane::LedgerPositionNote note{};
                note.seq = static_cast<uint32_t>(i);
                note.last = static_cast<uint8_t>(i + 1 == m.n_positions);
                note.row = m.positions[i];
                ok = sink->desk->ledger_positions.publish(note, mask);
            }
        }
        if (!ok) break;
        (void)sink->ledgers.pop(m);
    }
}

inline void td_recovery(void* user, const pitlane::RecoveryStats& s, int64_t) {
    auto* sh = static_cast<MpShare*>(user);
    if (!sh) return;
    sh->recovery_day.store(static_cast<uint32_t>(s.day), std::memory_order_relaxed);
    sh->recovery_adopted.store(static_cast<uint32_t>(s.adopted), std::memory_order_relaxed);
    sh->recovery_orphans.store(static_cast<uint32_t>(s.orphans), std::memory_order_relaxed);
    sh->recovery_gaps.store(static_cast<uint32_t>(s.gaps), std::memory_order_relaxed);
    sh->recovery_cancelled.store(static_cast<uint32_t>(s.cancelled), std::memory_order_relaxed);
    sh->recovery_alarm.store(s.orphan_alarm ? 1 : 0, std::memory_order_relaxed);
    sh->recovery_done.store(s.done ? 1 : 0, std::memory_order_release);
}

inline int run_td_role(const pitlane::Account& acct, const char* adapter, const char* adapter_conf,
                       const pitlane::trading::AdapterCfg& cfg, pitlane::Desk* desk, MpShare* share,
                       uint64_t report_mask, std::atomic<bool>* stop) {
    if (!role_mkdir(acct.work_dir.c_str())) {
        std::fprintf(stderr, "[td] work dir %s\n", acct.work_dir.c_str());
        return 2;
    }
    char log_path[600];
    role_log_path(acct.log_path.c_str(), "td", log_path, sizeof log_path);
    pitlane::WireLog log(log_path, 3);
    log.log(2, pitlane::lit("[mp] td role start work="), acct.work_dir.c_str());

    pitlane::InstMap inst;
    for (std::size_t i = 0; i < acct.instruments.size(); ++i) {
        if (!inst.add(acct.instruments[i].c_str(), static_cast<uint32_t>(i + 1))) {
            log.log(0, pitlane::lit("[mp] td inst add rejected "), acct.instruments[i].c_str());
            return 2;
        }
    }
    if (inst.n == 0) {
        log.log(0, pitlane::lit("[mp] td has no instruments"));
        return 2;
    }

    pitlane::CycleScale scale{};
    (void)pitlane::cycle_warm(scale, 10);

    std::string aerr;
    auto td_owner = pitlane::trading::adapter_make_td(adapter, adapter_conf, acct, aerr);
    if (!td_owner) {
        std::fprintf(stderr, "[td] %s\n", aerr.c_str());
        log.log(0, pitlane::lit("[mp] td adapter "), aerr.c_str());
        return 1;
    }
    pitlane::LiveTd& td = *td_owner;
    td.set_log(&log);
    td.bind_inst(inst);
    td.set_seats(&share->seats);
    td.set_scale(&scale);
    // The one-shot counter catalog lands in the shared block; the engine's
    // HTTP thread searches it for the console's instrument picker.
    td.set_catalog(&share->catalog);
    TdSink sink{};
    sink.desk = desk;
    sink.report_mask = report_mask;
    td.set_accept(td_accept, &sink);
    td.set_trade(td_trade, &sink);
    td.set_done(td_done, &sink);
    td.set_reject(td_reject, &sink);
    td.set_ledger(td_ledger, &sink);
    td.set_ledger_acct(static_cast<uint32_t>(cfg.acct > 0 ? cfg.acct : 1));

    // The engine adopts the durable rows after this stamp; any fill gap is
    // applied there, so the gateway never pushes a synthetic fill report.
    // Clear the old stamp first, then bump the epoch: a reader that sees the
    // new epoch is guaranteed to also see recovery_done=0 for this start.
    share->recovery_done.store(0, std::memory_order_release);
    share->recovery_day.store(0, std::memory_order_relaxed);
    share->recovery_acct.store(static_cast<uint32_t>(cfg.acct > 0 ? cfg.acct : 1), std::memory_order_relaxed);
    share->recovery_epoch.fetch_add(1, std::memory_order_acq_rel);
    td.set_recovery_policy(cfg.recover_cancel_orphans);
    td.set_recovery_timeout(cfg.recover_timeout_ms);
    td.set_orphan_grace(cfg.recover_orphan_grace_ms);
    td.set_recovery(td_recovery, share);

    bool on = td.start();
    if (!on) {
        log.log(0, pitlane::lit("[mp] td start failed"));
        return 1;
    }

    // This process owns one funding account. In a host with several counters
    // every gateway node receives the whole replicated order stream, so an
    // order for another account must be acknowledged and skipped rather than
    // sent to this counter.
    const uint32_t my_acct = static_cast<uint32_t>(cfg.acct > 0 ? cfg.acct : 1);
    uint64_t cur = share->cur_td_order.load(std::memory_order_acquire);
    // A --restart formats the desk but leaves this cursor in the shared block.
    // A cursor past the new tail would silently skip every new order, so clamp
    // it before the loop starts reading.
    const uint64_t desk_tail = desk->orders.tail();
    if (cur > desk_tail) {
        log.log(1, pitlane::lit("[mp] td cursor reset "), static_cast<long long>(cur), pitlane::lit(" -> "),
                static_cast<long long>(desk_tail));
        cur = desk_tail;
        share->cur_td_order.store(cur, std::memory_order_release);
    }
    if (cur > 0) {
        // The previous gateway may have died after persisting the cursor but
        // before acking; release that one slot so the engine can keep writing.
        (void)desk->orders.ack(cur - 1, pitlane::kGateReader);
    } else {
        const uint64_t tail = desk->orders.tail();
        if (tail > 0) {
            (void)desk->orders.release_backlog(pitlane::kGateReader);
            cur = desk->orders.tail();
            share->cur_td_order.store(cur, std::memory_order_release);
            log.log(1, pitlane::lit("[mp] td skipped order backlog at "), cur);
        }
    }

    int64_t last_ledger = 0;
    uint32_t pull_seen = 0;
    int64_t last_beat = 0;
    int64_t last_hop = 0;
    while (!stop->load(std::memory_order_acquire)) {
        const uint8_t req = share->td_run_req.load(std::memory_order_acquire);
        if (req == 0 && on) {
            td.stop();
            on = false;
            log.log(2, pitlane::lit("[mp] td gateway stopped by console"));
        } else if (req != 0 && !on) {
            on = td.start();
            if (on) log.log(2, pitlane::lit("[mp] td gateway started by console"));
        }

        if (on && td.ready()) {
            const uint64_t end = desk->orders.tail();
            while (cur < end && !stop->load(std::memory_order_acquire)) {
                pitlane::Intent in{};
                const int st = desk->orders.poll(cur, pitlane::kGateReader, in, false);
                if (st < 0) break;
                if (st == 0) {
                    ++cur;
                    continue;
                }
                if (in.acct != 0 && in.acct != my_acct) {
                    desk->orders.ack(cur, pitlane::kGateReader);
                    ++cur;
                    share->cur_td_order.store(cur, std::memory_order_release);
                    continue;
                }
                if (static_cast<pitlane::Act>(in.act) == pitlane::Act::Pull) {
                    (void)td.cancel(in.tag, in.name);
                    desk->orders.ack(cur, pitlane::kGateReader);
                    ++cur;
                    share->cur_td_order.store(cur, std::memory_order_release);
                    continue;
                }
                if (static_cast<pitlane::Act>(in.act) != pitlane::Act::Enter) {
                    desk->orders.ack(cur, pitlane::kGateReader);
                    ++cur;
                    continue;
                }
                if (!td.can_trade()) {
                    // The counter book is still being reconciled. Refuse the
                    // new order now instead of stalling the order ring; the
                    // engine frees the child on this report.
                    pitlane::Report r{};
                    r.tag = in.tag;
                    r.name = in.name;
                    r.stamp_us = now_us();
                    r.phase = static_cast<uint8_t>(pitlane::Phase::Denied);
                    r.why = static_cast<uint16_t>(pitlane::Why::Book);
                    td_push_report(&sink, r);
                    desk->orders.ack(cur, pitlane::kGateReader);
                    ++cur;
                    share->cur_td_order.store(cur, std::memory_order_release);
                    continue;
                }
                // At-most-once: move the durable cursor past this order before
                // the send. A crash can lose it; it must never resend it.
                share->cur_td_order.store(cur + 1, std::memory_order_release);
                // A non-trade business kind is refused before the adapter reads
                // the latency slot; do not create one for it.
                if (static_cast<pitlane::Biz>(in.biz) == pitlane::Biz::Trade) {
                    uint64_t c0 = 0;
                    if (!pitlane::cycles_ordered(c0) || c0 < 2) c0 = 1;
                    td.note_t0(in.tag, c0, in.stamp_us, 0);
                }
                const int rc = td.insert(in);
                if (rc == -3) {
                    share->cur_td_order.store(cur, std::memory_order_release);
                    break;
                }
                if (rc == -2 || rc == -4) {
                    pitlane::Report r{};
                    r.tag = in.tag;
                    r.name = in.name;
                    r.stamp_us = now_us();
                    r.phase = static_cast<uint8_t>(pitlane::Phase::Denied);
                    r.why = static_cast<uint16_t>(rc == -2 ? pitlane::Why::Name : pitlane::Why::Biz);
                    td_push_report(&sink, r);
                } else if (rc != 0) {
                    share->cur_td_order.store(cur, std::memory_order_release);
                    break;
                }
                desk->orders.ack(cur, pitlane::kGateReader);
                ++cur;
            }
            const int64_t now = now_us();
            // Recovery owns the counter's query budget while it runs; the
            // periodic ledger poll starts only after the book is reconciled.
            // It is not gated on the catalog: the catalog itself waits for the
            // first account and position replies, and a slow catalog reply must
            // never keep the engine from adopting its book.
            td.recovery_poll(now);
            td.qry_expire(now);
            // An engine host that just restarted asks for one fresh snapshot.
            // Polling immediately (instead of on the next cadence) shortens the
            // window where the console shows an unsynced counter book.
            const uint32_t pull = share->ledger_pull.load(std::memory_order_acquire);
            if (pull != pull_seen) {
                pull_seen = pull;
                last_ledger = 0;
            }
            if (td.recovered() && now - last_ledger >= 2000000) {
                td.query_ledger();
                last_ledger = now;
            }
            td.catalog_poll(now);
        }

        td_flush(&sink);
        const int64_t now = now_us();
        if (now - last_beat >= 100000) {
            share->beat_td_us.store(now, std::memory_order_relaxed);
            last_beat = now;
        }
        if (last_hop == 0 || now - last_hop >= 1000000) {
            mp_proc_hop_publish(share, "td", td.hops(), now);
            last_hop = now;
        }
        if (td.failed()) {
            log.log(0, pitlane::lit("[mp] td login failed"));
            break;
        }
        timespec ts{0, 500000};
        nanosleep(&ts, nullptr);
    }
    if (on) td.stop();
    td_flush(&sink);
    const bool failed = td.failed();
    log.log(2, pitlane::lit("[mp] td role stop"));
    log.flush();
    return failed ? 1 : 0;
}

// Ledger batches arrive across two rings, so the engine reassembles them by
// seq until the last row of each kind.
struct LedgerAssembler {
    pitlane::LedgerAsset assets[8];
    int n_assets{0};
    pitlane::LedgerPosition positions[64];
    int n_positions{0};
};

// ---- one trading process, several counters / accounts ----------------------
//
// A machine can run one trading program that logs in several counters, and a
// counter can hold several funding accounts. Every leg owns its adapter client
// (CTP) or paper venue; orders route by `acct`. The order ring still has one
// reader for the whole process, so the persisted cursor stays valid.

inline int split_idd_list(const char* list, char out[][24], int cap) noexcept {
    int n = 0;
    const char* p = list;
    while (p && *p && n < cap) {
        while (*p == ' ' || *p == ',' || *p == '\t') ++p;
        if (!*p) break;
        const char* b = p;
        while (*p && *p != ',' && *p != ' ' && *p != '\t') ++p;
        std::size_t len = static_cast<std::size_t>(p - b);
        if (len > 23) len = 23;
        std::memcpy(out[n], b, len);
        out[n][len] = 0;
        ++n;
    }
    return n;
}

inline void role_ops_paths(const char* ops_conf, char* gw_path, int gw_cap, char* acc_path, int acc_cap) noexcept {
    const char* base = ops_conf && ops_conf[0] ? ops_conf : "run/ops.conf";
    trading_ops::conf_sibling(base, "gateways.conf", gw_path, gw_cap);
    trading_ops::conf_sibling(base, "accounts.conf", acc_path, acc_cap);
}

struct TdLeg {
    uint32_t acct{0};
    char id[24]{};
    uint8_t paper{0};
    pitlane::LiveTd* td{nullptr};
    pitlane::PaperVenue* venue{nullptr};
    TdSink sink{};
    pitlane::InstMap inst{};
    bool on{false};
    bool want{false};
    uint32_t cmd_seen{0};
    int64_t last_ledger{0};
    uint32_t pull_seen{0};
    uint32_t recovery_seen{0};
    bool rec_cancel{false};
    int rec_timeout{15000};
    int rec_grace{0};
};

inline int run_td_multi_role(const pitlane::Account& acct, const pitlane::trading::AdapterCfg& primary_cfg,
                             const char* primary_adapter, const char* primary_conf,
                             const pitlane::VenueCfg& vc, pitlane::Desk* desk,
                             MpShare* share, uint64_t report_mask, unsigned quote_reader, const char* gw_list,
                             int node, const char* ops_conf, const char* sys_conf, std::atomic<bool>* stop) {
    constexpr int kLegs = 8;
    const bool primary_paper =
        primary_adapter && (std::strcmp(primary_adapter, "paper") == 0 || std::strcmp(primary_adapter, "tape") == 0);
    TdLeg* legs = new (std::nothrow) TdLeg[kLegs];
    if (!legs) return 2;
    int n = 0;

    char gw_path[512];
    char acc_path[512];
    role_ops_paths(ops_conf, gw_path, sizeof gw_path, acc_path, sizeof acc_path);
    pitlane::GatewayRegistry gwr;
    const bool have_gw = gwr.load(gw_path);
    pitlane::AccountRegistry ar;
    const bool have_acc = ar.load(acc_path);

    char ids[8][24]{};
    const int n_ids = split_idd_list(gw_list, ids, 8);
    if (n_ids > 0) {
        for (int i = 0; i < n_ids && n < kLegs; ++i) {
            const int gi = have_gw ? gwr.index_of(ids[i]) : -1;
            if (gi < 0 || gwr.spec(gi).kind != pitlane::kGwTd) {
                std::fprintf(stderr, "[td] gateway %s is not a trading gateway in %s\n", ids[i], gw_path);
                delete[] legs;
                return 2;
            }
            const pitlane::GwSpec& s = gwr.spec(gi);
            uint32_t num = have_acc ? ar.resolve(s.acct) : 0;
            if (num == 0) num = static_cast<uint32_t>(std::strtoul(s.acct, nullptr, 10));
            if (num == 0) {
                std::fprintf(stderr, "[td] gateway %s has no account\n", s.id);
                delete[] legs;
                return 2;
            }
            TdLeg& l = legs[n];
            l.acct = num;
            std::snprintf(l.id, sizeof l.id, "%s", s.id);
            const bool paper = std::strcmp(s.adapter, "paper") == 0 || std::strcmp(s.adapter, "tape") == 0;
            l.paper = paper ? 1 : 0;
            if (paper) {
                l.venue = new (std::nothrow) pitlane::PaperVenue(vc);
                if (!l.venue) {
                    delete[] legs;
                    return 2;
                }
            } else {
                std::string err;
                const char* leg_adapter = s.adapter[0] ? s.adapter : primary_adapter;
                const char* leg_conf = s.conf[0] ? s.conf : primary_conf;
                pitlane::trading::AdapterCfg cfg = primary_cfg;
                if (!leg_conf[0] || !pitlane::trading::adapter_conf_common(leg_adapter, leg_conf, cfg, err)) {
                    std::fprintf(stderr, "[td] gateway %s conf %s: %s\n", s.id, leg_conf, err.c_str());
                    delete[] legs;
                    return 2;
                }
                cfg.acct = static_cast<int>(num);
                pitlane::Account a2 = acct;
                a2.work_dir = acct.work_dir + "/" + s.id;
                a2.flow_td_dir = acct.flow_td_dir + "/" + s.id;
                a2.log_path = a2.work_dir + "/pitlane.wire";
                (void)role_mkdir(a2.work_dir.c_str());
                (void)role_mkdir(a2.flow_td_dir.c_str());
                auto td = pitlane::trading::adapter_make_td(leg_adapter, leg_conf, a2, err);
                if (!td) {
                    std::fprintf(stderr, "[td] gateway %s: %s\n", s.id, err.c_str());
                    delete[] legs;
                    return 2;
                }
                l.td = td.release();
                l.rec_cancel = cfg.recover_cancel_orphans;
                l.rec_timeout = cfg.recover_timeout_ms;
                l.rec_grace = cfg.recover_orphan_grace_ms;
            }
            l.want = s.auto_start;
            ++n;
        }
    } else {
        TdLeg& l = legs[0];
        l.acct = static_cast<uint32_t>(primary_cfg.acct > 0 ? primary_cfg.acct : 1);
        l.paper = primary_paper ? 1 : 0;
        if (have_gw) {
            for (int i = 0; i < gwr.count(); ++i) {
                const pitlane::GwSpec& s = gwr.spec(i);
                if (s.kind != pitlane::kGwTd) continue;
                const uint32_t num = have_acc ? ar.resolve(s.acct) : 0;
                if (num == l.acct) {
                    std::snprintf(l.id, sizeof l.id, "%s", s.id);
                    break;
                }
            }
        }
        if (!l.id[0]) std::snprintf(l.id, sizeof l.id, "td-%u", static_cast<unsigned>(l.acct));
        if (l.paper) {
            l.venue = new (std::nothrow) pitlane::PaperVenue(vc);
            if (!l.venue) {
                delete[] legs;
                return 2;
            }
        } else {
            std::string err;
            auto td = pitlane::trading::adapter_make_td(primary_adapter, primary_conf, acct, err);
            if (!td) {
                std::fprintf(stderr, "[td] %s\n", err.c_str());
                delete[] legs;
                return 2;
            }
            l.td = td.release();
        }
        l.rec_cancel = primary_cfg.recover_cancel_orphans;
        l.rec_timeout = primary_cfg.recover_timeout_ms;
        l.rec_grace = primary_cfg.recover_orphan_grace_ms;
        l.want = true;
        n = 1;
    }

    if (!role_mkdir(acct.work_dir.c_str())) {
        std::fprintf(stderr, "[td] work dir %s\n", acct.work_dir.c_str());
        delete[] legs;
        return 2;
    }
    char log_path[600];
    role_log_path(acct.log_path.c_str(), "td", log_path, sizeof log_path);
    pitlane::WireLog log(log_path, 3);
    log.log(2, pitlane::lit("[mp] td role start work="), acct.work_dir.c_str());

    pitlane::CycleScale scale{};
    (void)pitlane::cycle_warm(scale, 10);
    for (int i = 0; i < n; ++i) {
        TdLeg& l = legs[i];
        if (l.td) {
            l.td->set_log(&log);
            for (std::size_t k = 0; k < acct.instruments.size(); ++k) {
                if (!l.inst.add(acct.instruments[k].c_str(), static_cast<uint32_t>(k + 1))) {
                    log.log(0, pitlane::lit("[mp] td inst add rejected "), acct.instruments[k].c_str());
                    return 2;
                }
            }
            l.td->bind_inst(l.inst);
            l.td->set_seats(&share->seats);
            l.td->set_scale(&scale);
            l.td->set_catalog(&share->catalog);
            l.td->set_accept(td_accept, &l.sink);
            l.td->set_trade(td_trade, &l.sink);
            l.td->set_done(td_done, &l.sink);
            l.td->set_reject(td_reject, &l.sink);
            l.td->set_ledger(td_ledger, &l.sink);
            l.td->set_ledger_acct(l.acct);
            l.td->set_recovery_policy(l.rec_cancel);
            l.td->set_recovery_timeout(l.rec_timeout);
            l.td->set_orphan_grace(l.rec_grace);
            if (i == 0) l.td->set_recovery(td_recovery, share);
        }
        l.sink.desk = desk;
        l.sink.report_mask = report_mask;
        if (l.paper) {
            mp_gw_state(share, l.id, l.acct, static_cast<uint8_t>(pitlane::kGwTd), pitlane::kGwStopped, 0, 0, 0, 0,
                        sys_conf);
        }
    }

    if (share->td_run_req.load(std::memory_order_acquire) == 0) {
        for (int i = 0; i < n; ++i) legs[i].want = false;
    }
    // The engine adopts durable rows after this stamp. A co-located engine
    // reads it from the same shared block; a distributed engine ignores it.
    for (int i = 0; i < n; ++i) {
        if (!legs[i].td) continue;
        share->recovery_done.store(0, std::memory_order_release);
        share->recovery_day.store(0, std::memory_order_relaxed);
        share->recovery_acct.store(legs[i].acct, std::memory_order_relaxed);
        share->recovery_epoch.fetch_add(1, std::memory_order_acq_rel);
        break;
    }
    // Start the legs the deployment asked for. A missing account is refused by
    // the console, not silently routed to another counter.
    for (int i = 0; i < n; ++i) {
        TdLeg& l = legs[i];
        if (!l.want) continue;
        if (l.td) l.on = l.td->start();
        else l.on = true;
        mp_gw_state(share, l.id, l.acct, static_cast<uint8_t>(pitlane::kGwTd),
                    l.on ? pitlane::kGwRunning : pitlane::kGwFailed, 0, 0, 0, 0, sys_conf);
    }

    uint64_t cur = share->cur_td_order.load(std::memory_order_acquire);
    const uint64_t desk_tail = desk->orders.tail();
    if (cur > desk_tail) {
        cur = desk_tail;
        share->cur_td_order.store(cur, std::memory_order_release);
    }
    if (cur > 0) {
        (void)desk->orders.ack(cur - 1, pitlane::kGateReader);
    } else {
        const uint64_t tail = desk->orders.tail();
        if (tail > 0) {
            (void)desk->orders.release_backlog(pitlane::kGateReader);
            cur = desk->orders.tail();
            share->cur_td_order.store(cur, std::memory_order_release);
        }
    }

    uint64_t quote_cur = desk->quotes.tail();
    uint64_t print_cur = desk->prints.tail();
    int64_t last_state = 0;
    bool restart_now = false;
    while (!stop->load(std::memory_order_acquire)) {
        const int64_t now = now_us();
        const bool global_on = share->td_run_req.load(std::memory_order_acquire) != 0;

        for (int i = 0; i < n; ++i) {
            TdLeg& l = legs[i];
            uint8_t action = 0;
            if (mp_gw_cmd(share, l.id, l.cmd_seen, action)) {
                if (action == 2) {
                    restart_now = true;
                    break;
                }
                l.want = action != 0;
            }
            const bool want = global_on && l.want;
            if (want && !l.on) {
                l.on = l.td ? l.td->start() : true;
                mp_gw_state(share, l.id, l.acct, static_cast<uint8_t>(pitlane::kGwTd),
                            l.on ? pitlane::kGwRunning : pitlane::kGwFailed, 0, 0, 0, 0, sys_conf);
            } else if (!want && l.on) {
                if (l.td) l.td->stop();
                l.on = false;
                mp_gw_state(share, l.id, l.acct, static_cast<uint8_t>(pitlane::kGwTd), pitlane::kGwStopped, 0, 0, 0,
                            0, sys_conf);
            }
        }
        if (restart_now) break;

        if (now - last_state >= 1000000) {
            last_state = now;
            for (int i = 0; i < n; ++i) {
                const TdLeg& l = legs[i];
                mp_gw_state(share, l.id, l.acct, static_cast<uint8_t>(pitlane::kGwTd),
                            l.on ? pitlane::kGwRunning : pitlane::kGwStopped, 0, 0, 0, 0, sys_conf);
                if (l.td) mp_proc_hop_publish(share, l.id, l.td->hops(), now);
            }
        }

        // Paper legs match against the same quote tape the console shows.
        bool have_paper = false;
        for (int i = 0; i < n; ++i) {
            if (legs[i].paper) have_paper = true;
        }
        if (have_paper) {
            pitlane::Quote q{};
            bool fresh = false;
            while (desk->quotes.at(quote_cur, quote_reader, q, &fresh)) {
                if (!fresh) break;
                for (int i = 0; i < n; ++i) {
                    if (legs[i].venue) {
                        legs[i].venue->set_top(q.name, q.bid_px, q.bid_qty, q.ask_px, q.ask_qty, q.last_px);
                    }
                }
                desk->quotes.ack(quote_cur, quote_reader);
                ++quote_cur;
            }
            pitlane::TapePrint pr{};
            bool pf = false;
            while (desk->prints.at(print_cur, pitlane::kLoopReader, pr, &pf)) {
                if (!pf) break;
                for (int i = 0; i < n; ++i) {
                    if (!legs[i].venue || !legs[i].on) continue;
                    pitlane::Report buf[32]{};
                    const int rn = legs[i].venue->on_tape(pr.name, pr.px, pr.qty, pr.aggressor, now, buf, 32);
                    for (int k = 0; k < rn; ++k)
                        (void)desk->reports.publish(buf[k], legs[i].sink.report_mask);
                }
                desk->prints.ack(print_cur, pitlane::kLoopReader);
                ++print_cur;
            }
        }

        const uint64_t end = desk->orders.tail();
        while (cur < end && !stop->load(std::memory_order_acquire)) {
            pitlane::Intent in{};
            const int st = desk->orders.poll(cur, pitlane::kGateReader, in, false);
            if (st < 0) break;
            if (st == 0) {
                ++cur;
                continue;
            }
            int li = -1;
            const uint32_t want_acct = in.acct ? in.acct : legs[0].acct;
            for (int i = 0; i < n; ++i) {
                if (legs[i].acct == want_acct) {
                    li = i;
                    break;
                }
            }
            if (li < 0 || !legs[li].on) {
                if (static_cast<pitlane::Act>(in.act) == pitlane::Act::Enter) {
                    pitlane::Report r{};
                    r.tag = in.tag;
                    r.name = in.name;
                    r.px = in.px;
                    r.qty = 0;
                    r.left = in.qty;
                    r.stamp_us = now_us();
                    r.side = in.side;
                    r.phase = static_cast<uint8_t>(pitlane::Phase::Denied);
                    r.why = static_cast<uint16_t>(li < 0 ? pitlane::Why::Acct : pitlane::Why::Book);
                    (void)desk->reports.publish(r, report_mask);
                }
                desk->orders.ack(cur, pitlane::kGateReader);
                ++cur;
                share->cur_td_order.store(cur, std::memory_order_release);
                continue;
            }
            TdLeg& l = legs[li];
            if (l.venue) {
                pitlane::Report buf[32]{};
                const pitlane::VenueOut out = l.venue->admit(in, now_us(), buf, 32);
                for (int k = 0; k < out.reports; ++k) (void)desk->reports.publish(buf[k], l.sink.report_mask);
                desk->orders.ack(cur, pitlane::kGateReader);
                ++cur;
                share->cur_td_order.store(cur, std::memory_order_release);
                continue;
            }
            if (static_cast<pitlane::Act>(in.act) == pitlane::Act::Pull) {
                (void)l.td->cancel(in.tag, in.name);
                desk->orders.ack(cur, pitlane::kGateReader);
                ++cur;
                share->cur_td_order.store(cur, std::memory_order_release);
                continue;
            }
            if (static_cast<pitlane::Act>(in.act) != pitlane::Act::Enter) {
                desk->orders.ack(cur, pitlane::kGateReader);
                ++cur;
                continue;
            }
            if (!l.td->can_trade()) {
                pitlane::Report r{};
                r.tag = in.tag;
                r.name = in.name;
                r.stamp_us = now_us();
                r.phase = static_cast<uint8_t>(pitlane::Phase::Denied);
                r.why = static_cast<uint16_t>(pitlane::Why::Book);
                td_push_report(&l.sink, r);
                desk->orders.ack(cur, pitlane::kGateReader);
                ++cur;
                share->cur_td_order.store(cur, std::memory_order_release);
                continue;
            }
            share->cur_td_order.store(cur + 1, std::memory_order_release);
            if (static_cast<pitlane::Biz>(in.biz) == pitlane::Biz::Trade) {
                uint64_t c0 = 0;
                if (!pitlane::cycles_ordered(c0) || c0 < 2) c0 = 1;
                l.td->note_t0(in.tag, c0, in.stamp_us, 0);
            }
            const int rc = l.td->insert(in);
            if (rc == -3) {
                share->cur_td_order.store(cur, std::memory_order_release);
                break;
            }
            if (rc == -2 || rc == -4) {
                pitlane::Report r{};
                r.tag = in.tag;
                r.name = in.name;
                r.stamp_us = now_us();
                r.phase = static_cast<uint8_t>(pitlane::Phase::Denied);
                r.why = static_cast<uint16_t>(rc == -2 ? pitlane::Why::Name : pitlane::Why::Biz);
                td_push_report(&l.sink, r);
            } else if (rc != 0) {
                share->cur_td_order.store(cur, std::memory_order_release);
                break;
            }
            desk->orders.ack(cur, pitlane::kGateReader);
            ++cur;
        }

        for (int i = 0; i < n; ++i) {
            TdLeg& l = legs[i];
            if (l.venue) {
                if (l.on) {
                    pitlane::Report buf[32]{};
                    const int rn = l.venue->on_clock(now, buf, 32);
                    for (int k = 0; k < rn; ++k) (void)desk->reports.publish(buf[k], l.sink.report_mask);
                }
            } else if (l.td && l.on) {
                const uint32_t pull = share->ledger_pull.load(std::memory_order_acquire);
                if (pull != l.pull_seen) {
                    l.pull_seen = pull;
                    l.last_ledger = 0;
                }
                l.td->recovery_poll(now);
                l.td->qry_expire(now);
                if (l.td->recovered() && now - l.last_ledger >= 2000000) {
                    l.td->query_ledger();
                    l.last_ledger = now;
                }
                l.td->catalog_poll(now);
            }
            td_flush(&l.sink);
        }
        share->beat_td_us.store(now, std::memory_order_relaxed);

        bool failed = true;
        for (int i = 0; i < n; ++i) {
            if (legs[i].td && !legs[i].td->failed()) failed = false;
            if (legs[i].venue) failed = false;
        }
        if (failed) {
            log.log(0, pitlane::lit("[mp] td login failed"));
            break;
        }
        timespec ts{0, 500000};
        nanosleep(&ts, nullptr);
    }

    for (int i = 0; i < n; ++i) {
        if (legs[i].td) {
            if (legs[i].on) legs[i].td->stop();
            td_flush(&legs[i].sink);
        }
        mp_gw_state(share, legs[i].id, legs[i].acct, static_cast<uint8_t>(pitlane::kGwTd), pitlane::kGwStopped, 0, 0,
                    0, 0, sys_conf);
        delete legs[i].td;
        delete legs[i].venue;
    }
    (void)node;
    log.log(2, pitlane::lit("[mp] td role stop"));
    log.flush();
    if (restart_now) {
        for (int i = 0; i < n; ++i) mp_gw_cmd_clear(share, legs[i].id);
    }
    delete[] legs;
    if (restart_now) role_reexec("td");
    return 0;
}

}  // namespace trading_mp
