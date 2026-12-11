#pragma once

// Engine role: owns OMS/PMS/RMS, consumes quotes, reports, and strategy intents,
// and publishes approved orders. The web console runs here.

#include "roles_common.hpp"
#include "../local_gateways.hpp"
#include "pitlane/ops/accounts.hpp"
#include "pitlane/ops/gateway.hpp"

namespace trading_mp {

inline int run_engine_role(const pitlane::Account& acct, const pitlane::StratCfg& strat,
                           pitlane::Desk* desk, MpShare* share, const pitlane::FlowCfg& fcfg,
                           uint32_t td_acct, uint16_t web_port, const char* web_root, const char* ops_conf,
                           const char* web_bind, uint64_t order_mask, bool distributed, bool leader_gate,
                           bool paper, bool read_intents, int strategy_seats, const char* sys_conf,
                           std::atomic<bool>* stop, int cluster_node = 0, int cluster_nodes = 0,
                           const char* cluster_conf = nullptr) {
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
    // Command sequence numbers restart at 1 with every engine process. Clear
    // the interactive exercise log so a new request cannot overwrite a stale
    // row that happened to carry the same tag.
    share->exec_log.clear();
    // A strategy process is the order origin. The engine then stops generating
    // its own parents and only executes intents that already made it through
    // the same Rms/Oms path a manual ticket uses.
    flow.set_signal_desk(desk);
    // A dedicated signal process owns the broadcast lane. The engine still
    // refreshes the span rows beside it, but emits no duplicate bars.
    flow.set_emit_signals(!(strat.signal_role != 0 || strat.strategy_signal != 0));
    flow.set_autotrade(!read_intents);
    const bool direct_gw = strat.gateway_processes != 0;
    bool gw_is_md[kLocalGwCap]{};
    bool gw_is_td[kLocalGwCap]{};
    bool gw_is_paper_td[kLocalGwCap]{};
    int gw_count = 0;
    // A virtual/paper trading gateway still matches against the desk quote
    // ring. In the direct topology the engine is its producer, so forward the
    // quotes it already consumed from the MD shards into the paper reader lane.
    bool need_paper_quotes = false;
    EngineCtx ctx{};
    ctx.desk = desk;
    ctx.order_mask = order_mask;
    ctx.leader_gate = leader_gate ? &share->cluster_leader : nullptr;
    pitlane::GatewayRegistry gw_reg;
    pitlane::AccountRegistry ar_reg;
    pitlane::InstrumentRegistry instr_reg;
    char gw_path[512]{}, acc_path[512]{}, instr_path[512]{};
    trading_ops::conf_sibling(ops_conf && ops_conf[0] ? ops_conf : "run/ops.conf", "gateways.conf", gw_path,
                              sizeof gw_path);
    trading_ops::conf_sibling(ops_conf && ops_conf[0] ? ops_conf : "run/ops.conf", "accounts.conf", acc_path,
                              sizeof acc_path);
    trading_ops::conf_sibling(ops_conf && ops_conf[0] ? ops_conf : "run/ops.conf", "instruments.conf", instr_path,
                              sizeof instr_path);
    std::vector<std::string> sys_codes;
    for (const std::string& c : acct.instruments) sys_codes.push_back(c);
    int ar_count = 0;
    // The gateway/account/instrument registries are needed by the console in
    // every multiprocess mode: direct single-host, legacy bridge and cluster
    // role separation. Only the direct topology uses the shared-memory shard
    // lanes; a cluster engine reads/writes the desk rings and refreshes the
    // same registries when the console hot edits a host's configuration files.
    ctx.share = share;
    ctx.shard_orders = direct_gw;
    (void)gw_reg.load(gw_path);
    (void)ar_reg.load(acc_path);
    (void)instr_reg.load(instr_path);
    ar_count = ar_reg.count();
    {
        std::vector<std::string> file_codes;
        if (sys_conf && sys_conf[0] && trading_mp::conf_instrument_list(sys_conf, file_codes) && !file_codes.empty())
            sys_codes = file_codes;
    }
    if (gw_reg.count() > 0) {
        gw_count = gw_reg.count() < kLocalGwCap ? gw_reg.count() : kLocalGwCap;
        for (int i = 0; i < gw_count; ++i) {
            const pitlane::GwSpec& spec = gw_reg.spec(i);
            gw_is_md[i] = spec.kind == pitlane::kGwMd;
            gw_is_td[i] = spec.kind == pitlane::kGwTd;
            if (!gw_is_td[i]) continue;
            gw_is_paper_td[i] = pitlane::trading::adapter_virtual(spec.adapter);
            if (gw_is_paper_td[i]) need_paper_quotes = true;
            uint32_t num = ar_reg.resolve(spec.acct);
            if (num == 0) num = static_cast<uint32_t>(std::strtoul(spec.acct, nullptr, 10));
            if (ctx.td_count < kLocalGwCap) {
                ctx.td_slot[ctx.td_count] = static_cast<uint32_t>(i);
                ctx.td_acct[ctx.td_count] = num;
                ++ctx.td_count;
            }
        }
    }
    if (direct_gw) {
        log.log(2, pitlane::lit("[mp] direct gateway lanes="), gw_count, pitlane::lit(" paper_quotes="),
                need_paper_quotes ? 1 : 0, pitlane::lit(" paper="), paper ? 1 : 0);
    }
    flow.set_send(engine_send, &ctx);
    flow.set_cancel(engine_cancel, &ctx);
    flow.set_exec(engine_exec, &ctx);
    // A funding account trades only while its own trading gateway runs, local
    // or remote. The console's gateway start/stop therefore gates orders, too.
    // The local direct topology uses the TD shard's own active atomic instead
    // of snapshotting the shared gateway board under its spinlock per order.
    if (direct_gw)
        flow.set_trade_gate(direct_acct_gate, &ctx);
    else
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
    bool all_paper_td = ctx.td_count > 0;
    for (int i = 0; i < gw_count && i < kLocalGwCap; ++i) {
        if (gw_is_td[i] && !gw_is_paper_td[i]) all_paper_td = false;
    }
    const bool paper_book = paper || (direct_gw && all_paper_td);
    if (paper_book) {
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
        ops->set_system_conf(sys_conf);
        if (distributed) ops->set_account(td_acct ? td_acct : 1);
        // Remote gateways report through the shared board; the console overlays
        // it on gateways.conf so a counter on another host is not shown stopped.
        ops->set_cluster_share(share);
        // Cluster role separation: the console resolves remote hosts/nodes and
        // writes host config files through the owning daemon's RPC.
        ops->set_cluster_runtime(static_cast<uint32_t>(cluster_node),
                                 static_cast<uint32_t>(cluster_nodes > 0 ? cluster_nodes : 1), cluster_conf);
        // Config edits for a remote process travel through this host's daemon.
        ops->set_work_dir(acct.work_dir.c_str());
        if (!distributed && td_acct != 0 && !ops->has_account(td_acct)) {
            log.log(0, pitlane::lit("[mp] td acct="), static_cast<int>(td_acct),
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
        flow.set_ops_gap_us(1000);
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
        read_intents
            ? (strategy_seats < 1
                   ? 1
                   : (strategy_seats > static_cast<int>(desk->seat_count)
                          ? static_cast<int>(desk->seat_count)
                          : strategy_seats))
            : 0;
    if (read_intents && n_seats < 1) {
        std::fprintf(stderr, "[engine] no strategy seats configured\n");
        return 2;
    }
    uint64_t seat_cur[pitlane::kMaxStrategySeats] = {};
    if (read_intents) {
        for (int s = 0; s < n_seats; ++s) {
            desk->seat_intents[s].release_backlog(pitlane::kSeatIntentReader);
            seat_cur[s] = desk->seat_intents[s].tail();
        }
    }

    LedgerAssembler led{};
    LedgerAssembler led_td[kLocalGwCap]{};
    uint64_t md_qcur[kLocalGwCap]{};
    uint64_t td_rep_cur[kLocalGwCap]{};
    uint64_t td_asset_cur[kLocalGwCap]{};
    uint64_t td_pos_cur[kLocalGwCap]{};
    if (direct_gw) {
        for (int i = 0; i < gw_count && i < kLocalGwCap; ++i) {
            if (gw_is_md[i]) {
                MdShard& m = share->md_slots[i];
                (void)m.quotes.release_backlog(0);
                md_qcur[i] = m.quotes.tail();
            }
            if (gw_is_td[i]) {
                TdShard& t = share->td_slots[i];
                (void)t.reports.release_backlog(0);
                (void)t.assets.release_backlog(0);
                (void)t.positions.release_backlog(0);
                td_rep_cur[i] = t.reports.tail();
                td_asset_cur[i] = t.assets.tail();
                td_pos_cur[i] = t.positions.tail();
            }
        }
    }
    const bool signal_host = strat.signal_role != 0 || strat.strategy_signal != 0;
#ifdef PITLANE_LATENCY_PROBES
    const bool t2t_auto = std::getenv("PITLANE_T2T_PROBE_FILE") != nullptr &&
                          std::getenv("PITLANE_T2T_ORDER_ON_QUOTE") != nullptr;
    uint64_t probe_last_quote[trading_t2t::kProbeNames]{};
    if (t2t_auto) (void)trading_t2t::probe().ensure();
#endif
    auto dispatch_quote = [&](const pitlane::Quote& q, int64_t now) {
        (void)now;
#ifdef PITLANE_LATENCY_PROBES
        if (t2t_auto) {
            const uint64_t t0 = trading_t2t::probe().last_quote(q.name);
            if (t0 != 0) probe_last_quote[q.name & (trading_t2t::kProbeNames - 1u)] = t0;
        }
#endif
        // The strategy gets a light mirror from the engine, not a second md
        // reader: a dead strategy must never stall the engine's quote ring.
        if (read_intents) {
            pitlane::QuoteLite ql{};
            ql.name = q.name;
            ql.bid_px = q.bid_px;
            ql.ask_px = q.ask_px;
            ql.last_px = q.last_px;
            desk->quote_lites.publish(ql);
        }
        // In the direct topology the engine is the sole writer forwarding the
        // full quote to the optional dedicated signal process and to a paper
        // trading leg's quote reader.
        if (direct_gw) {
            uint64_t fwd_mask = 0;
            if (signal_host) fwd_mask |= 1ull << pitlane::kSignalReader;
            if (need_paper_quotes) fwd_mask |= 1ull << pitlane::kPaperReader;
            if (fwd_mask != 0) (void)desk->quotes.publish(q, fwd_mask);
        }
        // Engine bookkeeping/factor state runs after the strategy mirror and
        // signal forward, so a quote reaches the order path before the engine's
        // own mark/signal updates.
        flow.on_tick(q.name, q, 0, 0);
#ifdef PITLANE_LATENCY_PROBES
        if (t2t_auto && (paper_book || adopted) && q.name != 0 && q.bid_px > 0 &&
            q.ask_px >= q.bid_px && q.ask_px > 0) {
            const uint64_t t0 = probe_last_quote[q.name & (trading_t2t::kProbeNames - 1u)];
            if (t0 != 0) {
                const int64_t sec = now / 1000000;
                const uint64_t tag = flow.mint().next(static_cast<int>(sec / 86400),
                                                      static_cast<int>(sec % 86400));
                if (tag != 0) {
                    pitlane::Intent in{};
                    in.tag = tag;
                    in.name = q.name;
                    in.acct = td_acct ? td_acct : 1;
                    in.px = q.ask_px;
                    in.qty = strat.order_qty > 0
                                 ? strat.order_qty
                                 : (strat.strategy_qty > 0 ? strat.strategy_qty : 1);
                    in.stamp_us = now;
                    in.side = static_cast<uint8_t>(pitlane::Side::Buy);
                    in.act = static_cast<uint8_t>(pitlane::Act::Enter);
                    in.style = static_cast<uint8_t>(pitlane::Style::Immediate);
                    trading_t2t::probe().begin_order(tag, t0);
                    if (flow.submit_manual(in, now) != 0) trading_t2t::probe().note_fail();
                }
            }
        }
#endif
    };
    auto dispatch_report = [&](const pitlane::Report& r, int64_t now, bool paper_venue = false) {
        // A paper venue carries fill price and quantity in one terminal report
        // instead of the adapter's separate trade + done pair, so it uses the
        // direct report path that books the fill before finishing the child.
        if (paper || paper_venue)
            flow.on_report(r, now);
        else
            apply_report(flow, r, now);
        if (read_intents) desk->strat_reports.publish(r);
    };
    // In the cluster topology a report arrives on the shared desk ring without a
    // per-gateway shard index. Resolve the instrument's owning gateway so a
    // virtual paper counter still takes the single-report paper fill path.
    char report_owner_map[256][24]{};
    auto refresh_report_map = [&]() { (void)trading_mp::load_instrument_gateway_map(ops_conf, report_owner_map, 256); };
    refresh_report_map();
    auto report_is_paper_venue = [&](uint32_t name) -> bool {
        if (paper) return true;
        if (name == 0 || name > 256) return false;
        char owner[24]{};
        const char* code = name - 1 < sys_codes.size() ? sys_codes[name - 1].c_str() : "";
        trading_mp::instrument_owner(gw_reg, report_owner_map, 256, name, code, owner, sizeof owner);
        if (!owner[0]) return false;
        const int gi = gw_reg.index_of(owner);
        return gi >= 0 && gw_reg.spec(gi).kind == pitlane::kGwTd &&
               pitlane::trading::adapter_virtual(gw_reg.spec(gi).adapter);
    };
    auto dispatch_asset = [&](const pitlane::LedgerAssetNote& n, LedgerAssembler& l) {
        if (n.seq < 8) {
            l.assets[n.seq] = n.row;
            if (static_cast<int>(n.seq) + 1 > l.n_assets) l.n_assets = static_cast<int>(n.seq) + 1;
        }
        if (n.last) {
            if (ops)
                trading_ops::SimOps::ledger_cb(ops, 1, l.assets, l.n_assets, nullptr, 0, n.row.stamp_us);
            else
                for (int k = 0; k < l.n_assets; ++k) {
                    if (l.assets[k].available_cash >= 0) {
                        flow.set_counter_cash(l.assets[k].acct, l.assets[k].available_cash, n.row.stamp_us);
                        break;
                    }
                }
            l.n_assets = 0;
        }
    };
    auto dispatch_position = [&](const pitlane::LedgerPositionNote& n, LedgerAssembler& l) {
        if (n.seq < 64) {
            l.positions[n.seq] = n.row;
            if (static_cast<int>(n.seq) + 1 > l.n_positions) l.n_positions = static_cast<int>(n.seq) + 1;
        }
        if (n.last) {
            if (ops)
                trading_ops::SimOps::ledger_cb(ops, 2, nullptr, 0, l.positions, l.n_positions, n.row.stamp_us);
            if (!positions_seen) {
                bool complete = true;
                if (!ops) {
                    for (int k = 0; k < l.n_positions; ++k) {
                        const pitlane::LedgerPosition& p = l.positions[k];
                        if (p.total <= 0 || p.name == pitlane::kLedgerAny || p.name == 0) continue;
                        if (p.avg_open_px <= 0 && p.last_px <= 0) {
                            complete = false;
                            break;
                        }
                    }
                    if (complete) {
                        for (int k = 0; k < l.n_positions; ++k) {
                            const pitlane::LedgerPosition& p = l.positions[k];
                            if (p.total <= 0 || p.name == pitlane::kLedgerAny || p.name == 0) continue;
                            const int64_t px = p.avg_open_px > 0 ? p.avg_open_px : p.last_px;
                            const uint32_t acct = p.acct != pitlane::kLedgerAny && p.acct != 0 ? p.acct : 1;
                            const bool short_side = p.direction == static_cast<uint8_t>(pitlane::LedgerSide::Short);
                            (void)flow.seed_position(acct, p.name, short_side ? 0 : p.total, short_side ? 0 : px,
                                                     short_side ? p.total : 0, short_side ? px : 0);
                        }
                    }
                }
                positions_seen = ops ? (ops->paper_book() || ops->book_synced()) : complete;
            }
            l.n_positions = 0;
        }
    };
    // Hot configuration watcher: gateways.conf, accounts.conf, instruments.conf
    // and the system conf's product list are re-read on change in every
    // multiprocess mode. Existing gateway slots keep their shard index; appended
    // rows start with fresh cursors (direct topology) or are picked up by the
    // shared gateway board / console overlay (cluster topology).
    trading_mp::FileStamp st_gw{}, st_acc{}, st_instr{}, st_sys{};
    (void)trading_mp::file_stamp(gw_path, st_gw);
    (void)trading_mp::file_stamp(acc_path, st_acc);
    (void)trading_mp::file_stamp(instr_path, st_instr);
    if (sys_conf && sys_conf[0]) (void)trading_mp::file_stamp(sys_conf, st_sys);
    int64_t last_hot_check_us = 0;
    auto hot_config_tick = [&](int64_t at_us) {
        // File stat calls are cold-path control-plane work: seconds-scale UI
        // reload latency is fine and keeps syscalls off the quote loop.
        if (at_us - last_hot_check_us < 100000) return;
        last_hot_check_us = at_us;
        trading_mp::FileStamp s{};
        const bool cg = trading_mp::file_stamp(gw_path, s) && !trading_mp::same_stamp(s, st_gw);
        if (cg) st_gw = s;
        const bool ca = trading_mp::file_stamp(acc_path, s) && !trading_mp::same_stamp(s, st_acc);
        if (ca) st_acc = s;
        const bool ci = trading_mp::file_stamp(instr_path, s) && !trading_mp::same_stamp(s, st_instr);
        if (ci) st_instr = s;
        const bool cs = sys_conf && sys_conf[0] && trading_mp::file_stamp(sys_conf, s) &&
                        !trading_mp::same_stamp(s, st_sys);
        if (cs) st_sys = s;
        if (!cg && !ca && !ci && !cs) return;
        pitlane::GatewayRegistry ng = gw_reg;
        pitlane::AccountRegistry na = ar_reg;
        pitlane::InstrumentRegistry ni = instr_reg;
        if (cg && !ng.load(gw_path)) { log.log(0, pitlane::lit("[mp] hot reload: gateways.conf load failed")); return; }
        if (ca && !na.load(acc_path)) { log.log(0, pitlane::lit("[mp] hot reload: accounts.conf load failed")); return; }
        if (ci && !ni.load(instr_path)) { log.log(0, pitlane::lit("[mp] hot reload: instruments.conf load failed")); return; }
        std::vector<std::string> ncodes = sys_codes;
        if (cs) {
            std::vector<std::string> file_codes;
            if (trading_mp::conf_instrument_list(sys_conf, file_codes) && !file_codes.empty()) ncodes = file_codes;
        }
        const int old_gw = gw_count;
        const int nn_gw = ng.count() < kLocalGwCap ? ng.count() : kLocalGwCap;
        for (int i = 0; i < old_gw && i < nn_gw; ++i) {
            if (std::strcmp(gw_reg.spec(i).id, ng.spec(i).id) != 0 || gw_reg.spec(i).kind != ng.spec(i).kind) {
                log.log(0, pitlane::lit("[mp] hot reload refused: gateway row order/kind changed at "),
                        static_cast<int>(i));
                return;
            }
        }
        for (int i = 0; i < ar_count && i < na.count(); ++i) {
            if (std::strcmp(ar_reg.spec(i).id, na.spec(i).id) != 0) {
                log.log(0, pitlane::lit("[mp] hot reload refused: account order changed at "), static_cast<int>(i));
                return;
            }
        }
        if (na.count() < ar_count) {
            log.log(0, pitlane::lit("[mp] hot reload refused: accounts removed"));
            return;
        }
        if (ncodes.size() < sys_codes.size()) {
            log.log(0, pitlane::lit("[mp] hot reload refused: instrument list shrank"));
            return;
        }
        for (std::size_t i = 0; i < sys_codes.size(); ++i) {
            if (ncodes[i] != sys_codes[i]) {
                log.log(0, pitlane::lit("[mp] hot reload refused: instrument order changed"));
                return;
            }
        }
        const int old_ar = ar_count;
        gw_reg = ng;
        ar_reg = na;
        instr_reg = ni;
        const std::size_t old_codes = sys_codes.size();
        sys_codes = ncodes;
        ar_count = ar_reg.count();
        for (std::size_t i = old_codes; i < sys_codes.size(); ++i)
            (void)inst.add(sys_codes[i].c_str(), static_cast<uint32_t>(i + 1));
        for (int i = old_ar; i < ar_reg.count(); ++i) {
            const uint32_t num = ar_reg.spec(i).num;
            flow.set_free_cash(num, strat.cash > 0 ? strat.cash : strat.capital);
        }
        if (direct_gw) {
            for (int i = old_gw; i < nn_gw; ++i) {
                const pitlane::GwSpec& spec = gw_reg.spec(i);
                if (spec.kind == pitlane::kGwMd) {
                    MdShard& m = share->md_slots[i];
                    (void)m.quotes.release_backlog(0);
                    md_qcur[i] = m.quotes.tail();
                } else if (spec.kind == pitlane::kGwTd) {
                    TdShard& t = share->td_slots[i];
                    (void)t.reports.release_backlog(0);
                    (void)t.assets.release_backlog(0);
                    (void)t.positions.release_backlog(0);
                    td_rep_cur[i] = t.reports.tail();
                    td_asset_cur[i] = t.assets.tail();
                    td_pos_cur[i] = t.positions.tail();
                }
            }
        }
        gw_count = nn_gw;
        for (int i = 0; i < kLocalGwCap; ++i) {
            gw_is_md[i] = false;
            gw_is_td[i] = false;
            gw_is_paper_td[i] = false;
        }
        need_paper_quotes = false;
        ctx.td_count = 0;
        for (int i = 0; i < gw_count; ++i) {
            const pitlane::GwSpec& spec = gw_reg.spec(i);
            gw_is_md[i] = spec.kind == pitlane::kGwMd;
            gw_is_td[i] = spec.kind == pitlane::kGwTd;
            if (!gw_is_td[i]) continue;
            gw_is_paper_td[i] = pitlane::trading::adapter_virtual(spec.adapter);
            if (gw_is_paper_td[i]) need_paper_quotes = true;
            uint32_t num = ar_reg.resolve(spec.acct);
            if (num == 0) num = static_cast<uint32_t>(std::strtoul(spec.acct, nullptr, 10));
            if (ctx.td_count < kLocalGwCap) {
                ctx.td_slot[ctx.td_count] = static_cast<uint32_t>(i);
                ctx.td_acct[ctx.td_count] = num;
                ++ctx.td_count;
            }
        }
        refresh_report_map();
        if (ops) {
            ops->apply_hot_config(gw_reg, ar_reg, instr_reg, old_ar);
            ops->set_counter_catalog(&inst, nullptr);
        }
        log.log(2, pitlane::lit("[mp] hot reload applied gateways="), gw_count, pitlane::lit(" accounts="),
                static_cast<int>(ar_reg.count()), pitlane::lit(" instruments="), static_cast<int>(instr_reg.count()),
                pitlane::lit(" codes="), static_cast<int>(sys_codes.size()));
    };
    pitlane::SpinWait wait;
    int64_t last_clock_us = 0;
    int64_t last_beat_engine = 0;
    while (!stop->load(std::memory_order_acquire)) {
        int64_t now = now_us();
        hot_config_tick(now);
        int moved = 0;
        if (direct_gw) {
            for (int i = 0; i < gw_count && i < kLocalGwCap; ++i) {
                if (!gw_is_md[i]) continue;
                MdShard& m = share->md_slots[i];
                int qdone = 0;
                for (;;) {
                    if (qdone >= 64) break;
                    pitlane::Quote q{};
                    const int st = m.quotes.poll(md_qcur[i], 0, q, false);
                    if (st < 0) break;
                    if (st == 0) {
                        ++md_qcur[i];
                        continue;
                    }
                    m.quotes.prefetch_slot(md_qcur[i] + 1u);
                    (void)m.quotes.ack_single(md_qcur[i]);
                    ++md_qcur[i];
                    dispatch_quote(q, now);
                    ++qdone;
                    ++moved;
                }
            }
        } else {
            moved += pitlane::ring_take(desk->quotes, qcur, pitlane::kStratReader, false,
                                        [&](const pitlane::Quote& q) { dispatch_quote(q, now); });
        }
        if (direct_gw) {
            for (int i = 0; i < gw_count && i < kLocalGwCap; ++i) {
                if (!gw_is_td[i]) continue;
                TdShard& t = share->td_slots[i];
                int rdone = 0;
                for (;;) {
                    if (rdone >= 64) break;
                    pitlane::Report r{};
                    const int st = t.reports.poll(td_rep_cur[i], 0, r, false);
                    if (st < 0) break;
                    if (st == 0) {
                        ++td_rep_cur[i];
                        continue;
                    }
                    t.reports.prefetch_slot(td_rep_cur[i] + 1u);
                    (void)t.reports.ack_single(td_rep_cur[i]);
                    ++td_rep_cur[i];
                    dispatch_report(r, now, gw_is_paper_td[i]);
                    ++rdone;
                    ++moved;
                }
                for (;;) {
                    pitlane::LedgerAssetNote n{};
                    const int st = t.assets.poll(td_asset_cur[i], 0, n, false);
                    if (st < 0) break;
                    if (st == 0) {
                        ++td_asset_cur[i];
                        continue;
                    }
                    (void)t.assets.ack_single(td_asset_cur[i]);
                    ++td_asset_cur[i];
                    dispatch_asset(n, led_td[i]);
                    ++moved;
                }
                for (;;) {
                    pitlane::LedgerPositionNote n{};
                    const int st = t.positions.poll(td_pos_cur[i], 0, n, false);
                    if (st < 0) break;
                    if (st == 0) {
                        ++td_pos_cur[i];
                        continue;
                    }
                    (void)t.positions.ack_single(td_pos_cur[i]);
                    ++td_pos_cur[i];
                    dispatch_position(n, led_td[i]);
                    ++moved;
                }
            }
        } else {
            moved += pitlane::ring_take(desk->reports, rcur, pitlane::kStratReader, false,
                                        [&](const pitlane::Report& r) {
                                            dispatch_report(r, now, report_is_paper_venue(r.name));
                                        });
            moved += pitlane::ring_take(desk->ledger_assets, lacur, pitlane::kStratReader, false,
                                        [&](const pitlane::LedgerAssetNote& n) { dispatch_asset(n, led); });
            moved += pitlane::ring_take(desk->ledger_positions, lpcur, pitlane::kStratReader, false,
                                        [&](const pitlane::LedgerPositionNote& n) { dispatch_position(n, led); });
        }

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
        if (last_clock_us == 0 || now - last_clock_us >= 50) {
            last_clock_us = now;
            desk->clock_us.store(now, std::memory_order_release);
        }
        flow.on_beat(now);
        if (last_beat_engine == 0 || now - last_beat_engine >= 100000) {
            last_beat_engine = now;
            share->beat_engine_us.store(now, std::memory_order_relaxed);
        }

        if (moved == 0) {
            wait.relax();
        } else {
            wait.reset();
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
