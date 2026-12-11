#pragma once

// Engine role: owns OMS/PMS/RMS, consumes quotes, reports, and strategy intents,
// and publishes approved orders. The web console runs here.

#include "roles_common.hpp"

namespace trading_mp {

inline int run_engine_role(const pitlane::Account& acct, const pitlane::StratCfg& strat,
                           pitlane::Desk* desk, MpShare* share, const pitlane::FlowCfg& fcfg,
                           uint32_t td_acct, uint16_t web_port, const char* web_root, const char* ops_conf,
                           const char* web_bind, uint64_t order_mask, bool distributed, bool leader_gate,
                           bool paper, bool read_intents, int strategy_seats, std::atomic<bool>* stop) {
    if (!role_mkdir(acct.work_dir.c_str())) {
        std::fprintf(stderr, "[engine] work dir %s\n", acct.work_dir.c_str());
        return 2;
    }
    char log_path[600];
    role_log_path(acct.log_path.c_str(), "engine", log_path, sizeof log_path);
    pitlane::WireLog log(log_path, 3);
    log.log(2, pitlane::lit("[mp] engine role start work="), acct.work_dir.c_str());

    pitlane::FullFlow flow;
    if (!flow.open(acct, 1, &log, fcfg)) {
        log.log(0, pitlane::lit("[mp] engine flow open failed"));
        return 1;
    }
    // Reserve a tag-serial block for this engine instance. A restart must not
    // re-mint tags the replaced process used in the same ten-second slot.
    const uint32_t tag_epoch = share->tag_epoch.fetch_add(1, std::memory_order_relaxed);
    flow.mint().seed_serial(((tag_epoch & 0xffu) << 16) | 1u);
    // A strategy process is the order origin. The engine then stops generating
    // its own parents and only executes intents that already made it through
    // the same Rms/Oms path a manual ticket uses.
    flow.set_signal_desk(desk);
    flow.set_autotrade(!read_intents);
    EngineCtx ctx{};
    ctx.desk = desk;
    ctx.order_mask = order_mask;
    ctx.leader_gate = leader_gate ? &share->cluster_leader : nullptr;
    flow.set_send(engine_send, &ctx);
    flow.set_cancel(engine_cancel, &ctx);
    // A funding account trades only while its own trading gateway runs, local
    // or remote. The console's gateway start/stop therefore gates orders, too.
    flow.set_trade_gate(engine_acct_gate, share);
    flow.set_timing(2000000, 6000000, 2000000);
    flow.set_capital(strat.capital);
    flow.set_free_cash(strat.cash > 0 ? strat.cash : strat.capital);

    // Hold new parents until the counter book has been adopted and the seeded
    // positions are in. A restarted engine owns no order state, so the hold is
    // released only after the gateway's reconcile stamp and a position snapshot.
    flow.set_hold(true);
    trading_recovery::LiveOrderIndex index;
    char index_path[600];
    std::snprintf(index_path, sizeof index_path, "%s/orders.idx", acct.work_dir.c_str());
    bool adopted = false;
    bool positions_seen = false;
    int64_t last_wait_log = 0;

    // A distributed engine shares no book file with the gateway host. Its book
    // is the committed report stream, which the local daemon applies in order,
    // so it starts unheld and skips the local order-index adoption. Cross-host
    // book recovery from the gateway's durable rows is a later milestone.
    if (paper) {
        // The paper venue lives in this process group and has no counter book
        // to reconcile. Start unheld so a paper multi-process host can trade.
        flow.set_account(td_acct ? td_acct : 1);
        flow.set_hold(false);
        adopted = true;
        positions_seen = true;
    }
    if (distributed) {
        flow.set_account(td_acct ? td_acct : 1);
        flow.set_hold(false);
        adopted = true;
        positions_seen = true;
        // Every funding account in the deployment may trade through its own
        // counter. Seed each account's opening gate from the same cash base the
        // process uses; the counter ledger then replaces it per account.
        char apath[512];
        trading_ops::conf_sibling(ops_conf && ops_conf[0] ? ops_conf : "run/ops.conf", "accounts.conf", apath,
                                  sizeof apath);
        pitlane::AccountRegistry ar;
        if (ar.load(apath)) {
            for (int i = 0; i < ar.count(); ++i) {
                flow.set_free_cash(ar.spec(i).num, strat.cash > 0 ? strat.cash : strat.capital);
            }
        }
        // Ask the gateway host for one counter snapshot right away; without it
        // the console would stay unsynced until the next scheduled refresh.
        share->ledger_req.store(1, std::memory_order_release);
        log.log(2, pitlane::lit("[mp] distributed engine: book follows the committed report stream"));
    }
    // A gateway restart while this engine keeps running must not leave the
    // book stale: the epoch it last reconciled is remembered, and a change
    // re-holds new parents until the fresh reconcile lands.
    uint32_t td_epoch_seen = share->recovery_epoch.load(std::memory_order_acquire);

    pitlane::InstMap inst;
    for (std::size_t i = 0; i < acct.instruments.size(); ++i) {
        (void)inst.add(acct.instruments[i].c_str(), static_cast<uint32_t>(i + 1));
    }

    trading_ops::SimOps* ops = nullptr;
    if (web_port > 0) {
        trading_ops::GwHooks hooks{};
        hooks.start = mp_gw_start;
        hooks.stop = mp_gw_stop;
        hooks.user = share;
        ops = new (std::nothrow) trading_ops::SimOps();
        if (ops && ops->open(flow, paper, web_port, web_root, ops_conf, web_bind, nullptr, &hooks) &&
            ops->web()) {
            std::printf("[web] ops console http://%s:%u/\n", ops->bind_addr(),
                        static_cast<unsigned>(ops->port()));
        } else if (ops) {
            ops->close();
            delete ops;
            ops = nullptr;
        }
        if (!ops) {
            log.log(0, pitlane::lit("[mp] console open failed on port "), static_cast<int>(web_port));
            flow.close();
            return 1;
        }
    }
    if (ops) {
        if (distributed) ops->set_account(td_acct ? td_acct : 1);
        // Remote gateways report through the shared board; the console overlays
        // it on gateways.conf so a counter on another host is not shown stopped.
        ops->set_cluster_share(share);
        // Config edits for a remote process travel through this host's daemon.
        ops->set_work_dir(acct.work_dir.c_str());
        if (!distributed && td_acct != 0 && !ops->has_account(td_acct)) {
            log.log(0, pitlane::lit("[mp] ctp.acct="), static_cast<int>(td_acct),
                    pitlane::lit(" is not a funding account in accounts.conf"));
            log.flush();
            ops->close();
            delete ops;
            flow.close();
            return 2;
        }
        // The market board and per-name depth come from the shared block the md
        // process writes; no in-process feed object exists here.
        ops->set_market(&share->live, &share->hops);
        ops->set_counter_catalog(&inst, nullptr);
        ops->set_catalog(&share->catalog);
        // Selection drives subscription: the console reads the seat board the
        // feed publishes and queues requests back through the shared block.
        ops->set_seats(&share->seats);
        ops->set_subs(&share->subs);
        // Paper books fill from their own clearing reports; only a live counter
        // has a ledger that must arrive before new orders are allowed.
        if (!paper) ops->set_ledger_poll(mp_ledger_poll, nullptr);
        // A distributed engine owns no counter: every gateway reports its own
        // state through GwState. Marking one "direct" here would make the local
        // registry look running, so the first console Start would be a no-op
        // until an operator stopped it once.
        if (!distributed)
            ops->note_direct_gateway(share->td_run_req.load(std::memory_order_acquire) != 0);
    }

    // A restarted engine owns no previous order state, so it starts at the tail
    // and releases whatever the dead reader left unacked.
    desk->quotes.release_backlog(pitlane::kStratReader);
    desk->reports.release_backlog(pitlane::kStratReader);
    desk->ledger_assets.release_backlog(pitlane::kStratReader);
    desk->ledger_positions.release_backlog(pitlane::kStratReader);
    uint64_t qcur = desk->quotes.tail();
    uint64_t rcur = desk->reports.tail();
    uint64_t lacur = desk->ledger_assets.tail();
    uint64_t lpcur = desk->ledger_positions.tail();
    // A strategy process may attach later. Old intents belong to a replaced
    // process and must never be executed after a restart. Each configured seat
    // has its own intent lane, so the engine drains one cursor per seat.
    const int n_seats =
        read_intents ? (strategy_seats < 1
                            ? 1
                            : (strategy_seats > static_cast<int>(pitlane::kMaxStrategySeats)
                                   ? static_cast<int>(pitlane::kMaxStrategySeats)
                                   : strategy_seats))
                     : 0;
    uint64_t seat_cur[pitlane::kMaxStrategySeats] = {};
    if (read_intents) {
        for (int s = 0; s < n_seats; ++s) {
            desk->seat_intents[s].release_backlog(pitlane::kSeatIntentReader);
            seat_cur[s] = desk->seat_intents[s].tail();
        }
    }

    LedgerAssembler led{};
    int idle = 0;
    while (!stop->load(std::memory_order_acquire)) {
        int64_t now = now_us();
        int moved = 0;
        moved += pitlane::ring_take(desk->quotes, qcur, pitlane::kStratReader, false,
                                    [&](const pitlane::Quote& q) {
                                        flow.on_tick(q.name, q, 0, 0);
                                        // The strategy gets a light mirror from
                                        // the engine, not a second md reader: a
                                        // dead strategy must never stall the
                                        // engine's own quote ring.
                                        if (read_intents) {
                                            pitlane::QuoteLite ql{};
                                            ql.name = q.name;
                                            ql.bid_px = q.bid_px;
                                            ql.ask_px = q.ask_px;
                                            ql.last_px = q.last_px;
                                            desk->quote_lites.publish(ql);
                                        }
                                    });
        moved += pitlane::ring_take(desk->reports, rcur, pitlane::kStratReader, false,
                                    [&](const pitlane::Report& r) {
                                        if (paper)
                                            flow.on_report(r, now);
                                        else
                                            apply_report(flow, r, now);
                                        // The out-of-process strategy sees the same
                                        // execution stream the engine just applied.
                                        if (read_intents)
                                            desk->strat_reports.publish(r);
                                    });
        moved += pitlane::ring_take(desk->ledger_assets, lacur, pitlane::kStratReader, false,
            [&](const pitlane::LedgerAssetNote& n) {
                if (n.seq < 8) {
                    led.assets[n.seq] = n.row;
                    if (static_cast<int>(n.seq) + 1 > led.n_assets) led.n_assets = static_cast<int>(n.seq) + 1;
                }
                if (n.last) {
                    // An empty reply is meaningful: it tells the console that the
                    // counter book has answered and unblocks new orders.
                    if (ops)
                        trading_ops::SimOps::ledger_cb(ops, 1, led.assets, led.n_assets, nullptr, 0,
                                                       n.row.stamp_us);
                    else
                        for (int k = 0; k < led.n_assets; ++k) {
                            if (led.assets[k].available_cash >= 0) {
                                flow.set_counter_cash(led.assets[k].acct, led.assets[k].available_cash,
                                                      n.row.stamp_us);
                                break;
                            }
                        }
                    led.n_assets = 0;
                }
            });
        moved += pitlane::ring_take(desk->ledger_positions, lpcur, pitlane::kStratReader, false,
            [&](const pitlane::LedgerPositionNote& n) {
                if (n.seq < 64) {
                    led.positions[n.seq] = n.row;
                    if (static_cast<int>(n.seq) + 1 > led.n_positions) led.n_positions = static_cast<int>(n.seq) + 1;
                }
                if (n.last) {
                    if (ops)
                        trading_ops::SimOps::ledger_cb(ops, 2, nullptr, 0, led.positions, led.n_positions,
                                                       n.row.stamp_us);
                    if (!positions_seen) {
                        // Without a console nothing else seeds the book; do it
                        // from the counter snapshot before trading resumes.
                        // Validate the whole snapshot first: seeding part of it
                        // and retrying would count the seeded rows twice.
                        bool complete = true;
                        if (!ops) {
                            for (int k = 0; k < led.n_positions; ++k) {
                                const pitlane::LedgerPosition& p = led.positions[k];
                                if (p.total <= 0 || p.name == pitlane::kLedgerAny || p.name == 0) continue;
                                if (p.avg_open_px <= 0 && p.last_px <= 0) {
                                    complete = false;
                                    break;
                                }
                            }
                            if (complete) {
                                for (int k = 0; k < led.n_positions; ++k) {
                                    const pitlane::LedgerPosition& p = led.positions[k];
                                    if (p.total <= 0 || p.name == pitlane::kLedgerAny || p.name == 0) continue;
                                    const int64_t px = p.avg_open_px > 0 ? p.avg_open_px : p.last_px;
                                    const uint32_t acct =
                                        p.acct != pitlane::kLedgerAny && p.acct != 0 ? p.acct : 1;
                                    const bool short_side =
                                        p.direction == static_cast<uint8_t>(pitlane::LedgerSide::Short);
                                    (void)flow.seed_position(acct, p.name, short_side ? 0 : p.total,
                                                             short_side ? 0 : px, short_side ? p.total : 0,
                                                             short_side ? px : 0);
                                }
                            }
                        }
                        positions_seen = ops ? (ops->paper_book() || ops->book_synced()) : complete;
                    }
                    led.n_positions = 0;
                }
            });

        for (int s = 0; s < n_seats; ++s) {
            moved += pitlane::ring_take(desk->seat_intents[s], seat_cur[s], pitlane::kSeatIntentReader,
                false, [&](const pitlane::Intent& raw) {
                    pitlane::Intent in = raw;
                    if (in.stamp_us == 0) in.stamp_us = now;
                    if (static_cast<pitlane::Act>(in.act) == pitlane::Act::Pull) {
                        (void)flow.cancel_tag(in.tag, now);
                        return;
                    }
                    // A strategy may let the engine mint its tag; the report
                    // carries it back so the strategy can match fills.
                    if (in.tag == 0) {
                        const int64_t sec = in.stamp_us / 1000000;
                        in.tag = flow.mint().next(static_cast<int>(sec / 86400), static_cast<int>(sec % 86400));
                        if (in.tag == 0) return;
                    }
                    const int rc = flow.submit_manual(in, now);
                    if (rc == 0) return;
                    pitlane::Report r{};
                    r.tag = in.tag;
                    r.name = in.name;
                    r.stamp_us = now;
                    r.phase = static_cast<uint8_t>(pitlane::Phase::Denied);
                    r.why = static_cast<uint16_t>(rc == 2 ? pitlane::Why::Full : pitlane::Why::Rate);
                    desk->strat_reports.publish(r);
                });
        }

        now = now_us();
        // A new td epoch means the gateway process was replaced while this
        // engine kept running. Re-hold new parents and re-reconcile against the
        // durable rows; keep the book this engine already owns (do not seed the
        // counter snapshot a second time).
        const uint32_t td_epoch = share->recovery_epoch.load(std::memory_order_acquire);
        if (!distributed && td_epoch != td_epoch_seen) {
            const bool had_book = adopted;
            td_epoch_seen = td_epoch;
            adopted = false;
            flow.set_hold(true);
            if (had_book) positions_seen = true;
            last_wait_log = 0;
            log.log(1, pitlane::lit("[mp] gateway epoch changed; holding orders for re-reconcile epoch="),
                    static_cast<int>(td_epoch));
        }
        // The position snapshot is checked before this loop's flow beat runs,
        // so book_synced() can flip one iteration after the snapshot arrives.
        // Re-check every pass: the catalog query that follows the first pair of
        // ledger replies can hold the counter's query budget and delay the next
        // snapshot, which would otherwise keep the engine held forever.
        if (!positions_seen && ops && (ops->paper_book() || ops->book_synced())) positions_seen = true;
        if (!distributed && !adopted && positions_seen &&
            share->recovery_done.load(std::memory_order_acquire) != 0) {
            const uint32_t rday = share->recovery_day.load(std::memory_order_acquire);
            const uint32_t racct = share->recovery_acct.load(std::memory_order_relaxed);
            // No order leaves while held, so bind the local account here; the
            // seeded positions and adopted children then share one account id.
            flow.set_account(racct ? racct : 1);
            if (ops) ops->set_account(racct ? racct : 1);
            // Always try the index: a gateway-only restart may leave every row
            // terminal, which reconciles nothing new but must still finish a
            // live child the counter already closed.
            if (!index.is_open()) (void)index.open(index_path, false);
            if (index.is_open()) {
                int n = 0;
                int g = 0;
                index.each([&](const trading_recovery::LiveOrderRec& r) {
                    if (rday && r.trading_day && r.trading_day != static_cast<int32_t>(rday)) return;
                    if (r.state != static_cast<uint8_t>(trading_recovery::RecState::Working)) return;
                    if (r.tag == 0 || r.filled >= r.qty) return;
                    if (flow.adopt_order(r.acct ? r.acct : 1, r.name, r.tag, r.side, r.px, r.qty, r.filled, 1, now))
                        ++n;
                });
                // A live engine already owns these children; book only the
                // quantity the counter gained while the gateway was down, and
                // finish a child the counter ended. An adopted child already
                // carries the counter total, so its delta is a no-op.
                index.each([&](const trading_recovery::LiveOrderRec& r) {
                    if (rday && r.trading_day && r.trading_day != static_cast<int32_t>(rday)) return;
                    if (r.tag == 0) return;
                    const bool terminal =
                        r.state == static_cast<uint8_t>(trading_recovery::RecState::Terminal) || r.filled >= r.qty;
                    if (!terminal && r.filled <= 0) return;
                    const int64_t px = r.fill_px > 0 ? r.fill_px : r.px;
                    if (flow.reconcile_child(r.tag, r.filled, px, now, terminal)) ++g;
                });
                index.close();
                adopted = true;
                flow.set_hold(false);
                log.log(2, pitlane::lit("[mp] engine adopted working orders="), n, pitlane::lit(" fill gaps="), g,
                        pitlane::lit(" day="), static_cast<int>(rday));
                const uint32_t orphans = share->recovery_orphans.load(std::memory_order_relaxed);
                const uint32_t cancelled = share->recovery_cancelled.load(std::memory_order_relaxed);
                if (ops && orphans > cancelled) {
                    char msg[96];
                    std::snprintf(msg, sizeof msg, "counter has %u working orders with no local tag", orphans - cancelled);
                    ops->note_recovery(msg, share->recovery_alarm.load(std::memory_order_relaxed) != 0, now);
                }
            } else {
                adopted = true;
                flow.set_hold(false);
                log.log(2, pitlane::lit("[mp] engine book clear day="), static_cast<int>(rday));
            }
        }
        if (!adopted && now - last_wait_log >= 10000000) {
            log.log(1, pitlane::lit("[mp] engine waiting for counter book recovery; new orders held"));
            last_wait_log = now;
        }
        desk->clock_us.store(now, std::memory_order_release);
        flow.on_beat(now);
        share->beat_engine_us.store(now, std::memory_order_relaxed);

        if (moved == 0) {
            if (++idle > 512) {
                timespec ts{0, 20000};
                nanosleep(&ts, nullptr);
                idle = 0;
            } else {
                pitlane::cpu_relax();
            }
        } else {
            idle = 0;
        }
    }

    if (ops) {
        if (!distributed) ops->note_direct_gateway(false);
        ops->close();
        delete ops;
    }
    flow.close();
    log.log(2, pitlane::lit("[mp] engine role stop"));
    log.flush();
    return 0;
}

}  // namespace trading_mp
