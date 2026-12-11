#pragma once

// Market-data roles: drive the venue feed (or a tape) and publish quotes into the
// desk, mirroring the market board into the shared block.

#include "roles_common.hpp"
#include "../parquet_recorder.hpp"

namespace trading_mp {

struct MdRecord {
    trading_io::TapeRecorder* rec{nullptr};
};

// Defined with the multi-counter trading role below; the market-data role uses
// the same gateway-id list format.
inline int split_idd_list(const char* list, char out[][24], int cap) noexcept;
inline void role_ops_paths(const char* ops_conf, char* gw_path, int gw_cap, char* acc_path, int acc_cap) noexcept;

inline void md_tick(void* user, uint32_t, const pitlane::Quote& q, uint64_t) {
    auto* mr = static_cast<MdRecord*>(user);
    if (mr && mr->rec) (void)mr->rec->note(q);
}

struct MdShardSinkCtx {
    MdShard* shard{nullptr};
};

inline bool shard_quote_sink(void* user, const pitlane::Quote& q) {
    auto* c = static_cast<MdShardSinkCtx*>(user);
    if (!c || !c->shard || c->shard->active.load(std::memory_order_acquire) == 0) return false;
#ifdef PITLANE_LATENCY_PROBES
    if (trading_t2t::probe().ensure()) {
        uint64_t cyc = 0;
        if (pitlane::cycles_ordered(cyc)) trading_t2t::probe().note_quote(q.name, cyc);
    }
#endif
    return c->shard->quotes.publish(q, 0);
}

inline bool shard_ladder_sink(void* user, const pitlane::LadderNote& l) {
    auto* c = static_cast<MdShardSinkCtx*>(user);
    if (!c || !c->shard || c->shard->active.load(std::memory_order_acquire) == 0) return false;
    return c->shard->ladders.publish(l, 0);
}

inline int run_md_role(const pitlane::Account& acct, const char* adapter, const char* adapter_conf,
                       pitlane::Desk* desk, MpShare* share, const char* record_path, const char* record_mbo_path,
                       uint64_t quote_mask, const char* gw_list, int node, const char* ops_conf,
                       const char* sys_conf, std::atomic<bool>* stop, MdShard* shard = nullptr) {
    if (!role_mkdir(acct.work_dir.c_str())) {
        std::fprintf(stderr, "[md] work dir %s\n", acct.work_dir.c_str());
        return 2;
    }
    char log_path[600];
    role_log_path(acct.log_path.c_str(), "md", log_path, sizeof log_path);
    pitlane::WireLog log(log_path, 3);
    log.log(2, pitlane::lit("[mp] md role start work="), acct.work_dir.c_str());

    char gw_id[24]{};
    char ids[8][24]{};
    const int n_ids = split_idd_list(gw_list, ids, 8);
    if (n_ids > 0) {
        std::snprintf(gw_id, sizeof gw_id, "%s", ids[0]);
    } else {
        char gw_path[512];
        char acc_path[512];
        role_ops_paths(ops_conf, gw_path, sizeof gw_path, acc_path, sizeof acc_path);
        pitlane::GatewayRegistry gwr;
        if (gwr.load(gw_path)) {
            for (int i = 0; i < gwr.count(); ++i) {
                if (gwr.spec(i).kind != pitlane::kGwMd) continue;
                std::snprintf(gw_id, sizeof gw_id, "%s", gwr.spec(i).id);
                break;
            }
        }
    }
    if (!gw_id[0]) std::snprintf(gw_id, sizeof gw_id, "md-%d", node);
    uint32_t cmd_seen = 0;
    bool want = true;
    bool restart_now = false;
    int64_t last_state = 0;
    mp_gw_state(share, gw_id, 0, static_cast<uint8_t>(pitlane::kGwMd), pitlane::kGwRunning, 0, 0, 0, static_cast<uint64_t>(::getpid()), sys_conf);
    (void)node;

    pitlane::SeatBoard* seat_board = shard ? &shard->seats : &share->seats;
    if (!shard) {
        // A restarted feed owns no previous subscription set. Clear the stale seat
        // board and market snapshot before publishing the configured names, or an
        // old name would collide with the first upstream request.
        share->seats.clear();
        pitlane::MarketSnap blank{};
        blank.stamp_us = now_us();
        share->live.publish(blank);
    } else {
        shard->seats.clear();
        pitlane::MarketSnap blank{};
        blank.stamp_us = now_us();
        shard->live.publish(blank);
        shard->active.store(1, std::memory_order_release);
    }

    trading_io::TapeRecorder rec;
    MdRecord record{};
    if (record_path && record_path[0]) {
        if (!rec.open(record_path)) {
            std::fprintf(stderr, "[md] record open %s failed\n", record_path);
            return 2;
        }
        record.rec = &rec;
    }

    // Depth recording: the md thread is the only publisher on desk->mbo, so it
    // can also be the reader of its own broadcast cursor.
    pitlane::MboTapeWriter mbo_rec;
    const bool mbo_rec_on = record_mbo_path && record_mbo_path[0] && mbo_rec.open(record_mbo_path);
    if (record_mbo_path && record_mbo_path[0] && !mbo_rec_on) {
        std::fprintf(stderr, "[md] record-mbo open %s failed\n", record_mbo_path);
        return 2;
    }
    pitlane::BroadcastRing<pitlane::MboNote, pitlane::kMboCap>::Reader mbo_rd = desk->mbo.reader();
    int64_t mbo_local = 0;
    int64_t mbo_commit = 0;

    std::string aerr;
    auto md_owner = pitlane::trading::adapter_make_md(adapter, adapter_conf, acct, aerr);
    if (!md_owner) {
        std::fprintf(stderr, "[md] %s\n", aerr.c_str());
        log.log(0, pitlane::lit("[mp] md adapter "), aerr.c_str());
        return 1;
    }
    pitlane::LiveMd& md = *md_owner;
    MdShardSinkCtx shard_ctx{shard};
    if (shard) {
        md.set_quote_sink(&shard_quote_sink, &shard_ctx);
        md.set_ladder_sink(&shard_ladder_sink, &shard_ctx);
    }
    md.set_log(&log);
    md.set_seats(seat_board);
    if (record.rec) md.set_tick_fn(md_tick, &record);
    md.bind_desk(desk);
    md.set_quote_mask(quote_mask);
    if (!md.set_up()) {
        log.log(0, pitlane::lit("[mp] md set_up rejected"));
        return 1;
    }
    md.pre_run();

    uint64_t last_version = ~0ull;
    int64_t last_hop = 0;
    int64_t last_beat = 0;
    int64_t last_live = 0;
    const bool supervised = role_supervised();
    pitlane::SpinWait pace;
    int64_t now = now_us();
    uint32_t laps = 0;
    while (!stop->load(std::memory_order_acquire)) {
        if (pitlane::unlikely((++laps & 63u) == 0u)) now = now_us();
        uint8_t action = 0;
        if (!supervised && mp_gw_cmd(share, gw_id, cmd_seen, action)) {
            if (action == 2) {
                restart_now = true;
                break;
            }
            want = action != 0;
            if (shard) shard->active.store(want ? 1 : 0, std::memory_order_release);
            mp_gw_state(share, gw_id, 0, static_cast<uint8_t>(pitlane::kGwMd),
                        want ? pitlane::kGwRunning : pitlane::kGwStopped, 0, 0, 0, static_cast<uint64_t>(::getpid()), sys_conf);
        }
        if (now - last_state >= 1000000) {
            last_state = now;
            mp_gw_state(share, gw_id, 0, static_cast<uint8_t>(pitlane::kGwMd),
                        want ? pitlane::kGwRunning : pitlane::kGwStopped, 0, 0, 0, static_cast<uint64_t>(::getpid()), sys_conf);
        }
        if (!want) {
            pace.reset();
            timespec ts{0, 500000};
            nanosleep(&ts, nullptr);
            now = now_us();
            continue;
        }
        md.loop_task();
        bool moved = false;
        pitlane::SubReq req{};
        while (shard ? shard->subs.pop(req) : share->subs.pop(req)) {
            moved = true;
            if (req.action == 1) {
                if (!md.request_subscribe(req.code))
                    log.log(1, pitlane::lit("[mp] md subscribe rejected "), req.code);
            } else if (req.action == 2) {
                if (seat_board->find_code(req.name)[0]) md.set_focus(req.name);
            } else if (req.action == 3) {
                if (!md.request_unsubscribe_name(req.name))
                    log.log(1, pitlane::lit("[mp] md unsubscribe rejected name="), static_cast<int>(req.name));
            } else if (req.action == 4) {
                if (!md.request_unsubscribe(req.code))
                    log.log(1, pitlane::lit("[mp] md unsubscribe rejected "), req.code);
            }
        }
        md.expire_retired(now);
        if (mbo_rec_on) {
            pitlane::MboNote mn{};
            while (desk->mbo.read(mbo_rd, mn)) {
                moved = true;
                const int64_t stamp = now_us();
                const int64_t exch = mn.stamp_us > 0 ? mn.stamp_us : stamp;
                int64_t local = exch > stamp ? exch : stamp;
                if (local < mbo_local) local = mbo_local;
                mbo_local = local;
                (void)mbo_rec.append(mn, exch, local);
            }
            if (mbo_commit == 0) mbo_commit = now;
            if (now - mbo_commit >= 1000000) {
                (void)mbo_rec.commit();
                mbo_commit = now;
            }
        }
        if (last_live == 0 || now - last_live >= 10000) {
            const uint64_t version = md.live().version();
            if (version != last_version) {
                pitlane::MarketSnap snap{};
                if (md.live().read(snap)) {
                    if (shard) shard->live.publish(snap);
                    else share->live.publish(snap);
                    last_version = version;
                    moved = true;
                }
            }
            last_live = now;
        }
        if (now - last_beat >= 100000) {
            if (shard) shard->beat_us.store(now, std::memory_order_relaxed);
            else share->beat_md_us.store(now, std::memory_order_relaxed);
            last_beat = now;
        }
        if (last_hop == 0 || now - last_hop >= 1000000) {
            if (!shard) {
                const uint64_t seq = share->hop_seq.load(std::memory_order_relaxed);
                share->hop_seq.store(seq + 1, std::memory_order_relaxed);
                std::atomic_thread_fence(std::memory_order_release);
                share->hops = md.hops();
                std::atomic_thread_fence(std::memory_order_release);
                share->hop_seq.store(seq + 2, std::memory_order_release);
            }
            mp_proc_hop_publish(share, gw_id[0] ? gw_id : "md", md.hops(), now);
            last_hop = now;
        }
        if (md.failed()) {
            log.log(0, pitlane::lit("[mp] md login failed"));
            break;
        }
        if (moved) pace.reset();
        else pace.relax();
    }
    md.request_stop();
    md.post_run();
    mp_gw_state(share, gw_id, 0, static_cast<uint8_t>(pitlane::kGwMd), pitlane::kGwStopped, 0, 0, 0, static_cast<uint64_t>(::getpid()), sys_conf);
    if (shard) shard->active.store(0, std::memory_order_release);
    const bool failed = md.failed();
    if (record.rec) {
        rec.close();
        std::printf("[record] %s written=%llu dropped=%llu\n", record_path,
                    static_cast<unsigned long long>(rec.written()),
                    static_cast<unsigned long long>(rec.dropped()));
    }
    if (mbo_rec_on) {
        (void)mbo_rec.commit();
        const unsigned long long rows = static_cast<unsigned long long>(mbo_rec.rows());
        mbo_rec.close();
        std::printf("[record-mbo] %s rows=%llu\n", record_mbo_path, rows);
    }
    log.log(2, pitlane::lit("[mp] md role stop"));
    log.flush();
    if (restart_now) {
        mp_gw_cmd_clear(share, gw_id);
        role_reexec("md");
    }
    return failed ? 1 : 0;
}

// Raw market-data collector. One process per counter, no desk and no shared
// block: every decoded depth frame and every reconstructed print goes straight
// to the binary tape. Several collectors can share one host (different

inline int run_tape_md_role(const pitlane::Account& acct, pitlane::Desk* desk, MpShare* share,
                            uint64_t quote_mask, const char* gw_list, int node, const char* ops_conf,
                            const char* sys_conf, std::atomic<bool>* stop, MdShard* shard = nullptr) {
    char gw_id[24]{};
    char ids[8][24]{};
    int n_ids = 0;
    {
        // Split locally: the shared helper is defined below with the trading role.
        const char* p = gw_list;
        while (p && *p && n_ids < 8) {
            while (*p == ' ' || *p == ',' || *p == '\t') ++p;
            if (!*p) break;
            const char* b = p;
            while (*p && *p != ',' && *p != ' ' && *p != '\t') ++p;
            std::size_t len = static_cast<std::size_t>(p - b);
            if (len > 23) len = 23;
            std::memcpy(ids[n_ids], b, len);
            ids[n_ids][len] = 0;
            ++n_ids;
        }
    }
    if (n_ids > 0) {
        std::snprintf(gw_id, sizeof gw_id, "%s", ids[0]);
    } else {
        char gw_path[512];
        char acc_path[512];
        role_ops_paths(ops_conf, gw_path, sizeof gw_path, acc_path, sizeof acc_path);
        pitlane::GatewayRegistry gwr;
        if (gwr.load(gw_path)) {
            for (int i = 0; i < gwr.count(); ++i) {
                if (gwr.spec(i).kind != pitlane::kGwMd) continue;
                std::snprintf(gw_id, sizeof gw_id, "%s", gwr.spec(i).id);
                break;
            }
        }
    }
    if (!gw_id[0]) std::snprintf(gw_id, sizeof gw_id, "md-%d", node);

    const int n_names = acct.instruments.size() < 8 ? static_cast<int>(acct.instruments.size()) : 8;
    pitlane::SeatBoard* seat_board = shard ? &shard->seats : &share->seats;
    seat_board->clear();
    for (int i = 0; i < n_names; ++i) (void)seat_board->add(static_cast<uint32_t>(i + 1), acct.instruments[i].c_str());
    if (shard) {
        pitlane::MarketSnap blank{};
        blank.stamp_us = now_us();
        shard->live.publish(blank);
        shard->active.store(1, std::memory_order_release);
    }

    uint32_t cmd_seen = 0;
    bool want = true;
    bool restart_now = false;
    const bool supervised = role_supervised();
    int64_t last_state = 0;
    int64_t tick = 0;
    int64_t last_snap = 0;
    uint64_t tick_seq = 0;
    int64_t tick_gap = 200000;
#ifdef PITLANE_LATENCY_PROBES
    bool probe_fast_mode = false;
    if (const char* g = std::getenv("PITLANE_T2T_QUOTE_GAP_US")) {
        const long long v = std::atoll(g);
        if (v > 0) {
            tick_gap = static_cast<int64_t>(v);
            probe_fast_mode = true;
        }
    }
#endif
    pitlane::SpinWait pace;
    int64_t now = now_us();
    uint32_t laps = 0;
    while (!stop->load(std::memory_order_acquire)) {
        if (pitlane::unlikely((++laps & 63u) == 0u)) now = now_us();
        uint8_t action = 0;
        if (!supervised && mp_gw_cmd(share, gw_id, cmd_seen, action)) {
            if (action == 2) {
                restart_now = true;
                break;
            }
            want = action != 0;
            if (shard) shard->active.store(want ? 1 : 0, std::memory_order_release);
            mp_gw_state(share, gw_id, 0, static_cast<uint8_t>(pitlane::kGwMd),
                        want ? pitlane::kGwRunning : pitlane::kGwStopped, 0, 0, 0, static_cast<uint64_t>(::getpid()), sys_conf);
        }
        if (now - last_state >= 1000000) {
            last_state = now;
            mp_gw_state(share, gw_id, 0, static_cast<uint8_t>(pitlane::kGwMd),
                        want ? pitlane::kGwRunning : pitlane::kGwStopped, 0, 0, 0, static_cast<uint64_t>(::getpid()), sys_conf);
            if (shard) shard->beat_us.store(now, std::memory_order_relaxed);
            else share->beat_md_us.store(now, std::memory_order_relaxed);
        }
        if (want && now - tick >= tick_gap) {
            tick = now;
            ++tick_seq;
            uint64_t qty = 10;
            int64_t wave = (now / 200000) % 8;
#ifdef PITLANE_LATENCY_PROBES
            if (probe_fast_mode) {
                qty = 1000;
                const int64_t phase = static_cast<int64_t>(tick_seq & 15u);
                wave = phase < 8 ? phase * 2 : (15 - phase) * 2;
            }
#endif
            const bool write_snap = last_snap == 0 || now - last_snap >= 10000;
            pitlane::MarketSnap snap{};
            for (int i = 0; i < n_names; ++i) {
                const int64_t px = 35000 + static_cast<int64_t>(i) * 1000 + wave;
                pitlane::Quote q{};
                q.name = static_cast<uint32_t>(i + 1);
                q.bid_px = px - 2;
                q.ask_px = px + 2;
                q.bid_qty = static_cast<int64_t>(qty);
                q.ask_qty = static_cast<int64_t>(qty);
                q.last_px = px;
                q.local_us = now;
#ifdef PITLANE_LATENCY_PROBES
                if (trading_t2t::probe().ensure()) {
                    uint64_t cyc = 0;
                    if (pitlane::cycles_ordered(cyc)) trading_t2t::probe().note_quote(q.name, cyc);
                }
#endif
                if (shard) (void)shard->quotes.publish(q, 0);
                else (void)desk->quotes.publish(q, quote_mask);
                if (!write_snap) continue;
                pitlane::MarketBook& b = snap.book[i];
                b.name = q.name;
                b.status = pitlane::kMarketTrading;
                b.levels = 1;
                b.bid[0].px = q.bid_px;
                b.bid[0].qty = q.bid_qty;
                b.ask[0].px = q.ask_px;
                b.ask[0].qty = q.ask_qty;
                b.last_px = px;
                b.pre_close = px;
                b.exch_us = now;
            }
            if (write_snap) {
                last_snap = now;
                snap.seq = static_cast<uint64_t>(now);
                snap.stamp_us = now;
                snap.books = static_cast<uint32_t>(n_names);
                snap.decoded += 1;
                if (shard) shard->live.publish(snap);
                else share->live.publish(snap);
            }
        }
        if (want) {
            pace.relax();
        } else {
            pace.reset();
            timespec ts{0, 500000};
            nanosleep(&ts, nullptr);
            now = now_us();
        }
    }
    mp_gw_state(share, gw_id, 0, static_cast<uint8_t>(pitlane::kGwMd), pitlane::kGwStopped, 0, 0, 0, static_cast<uint64_t>(::getpid()), sys_conf);
    if (shard) shard->active.store(0, std::memory_order_release);
    if (restart_now) {
        mp_gw_cmd_clear(share, gw_id);
        role_reexec("md");
    }
    return 0;
}

}  // namespace trading_mp
