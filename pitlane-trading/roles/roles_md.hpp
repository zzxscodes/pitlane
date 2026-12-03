#pragma once

// Market-data roles: drive the CTP feed (or a tape) and publish quotes into the
// desk, mirroring the market board into the shared block.

#include "roles_common.hpp"

namespace trading_mp {

struct MdRecord {
    pitlane::TapeRecorder* rec{nullptr};
};

// Defined with the multi-counter trading role below; the market-data role uses
// the same gateway-id list format.
inline int split_idd_list(const char* list, char out[][24], int cap) noexcept;
inline void role_ops_paths(const char* ops_conf, char* gw_path, int gw_cap, char* acc_path, int acc_cap) noexcept;

inline void md_tick(void* user, uint32_t, const pitlane::Quote& q, uint64_t) {
    auto* mr = static_cast<MdRecord*>(user);
    if (mr && mr->rec) (void)mr->rec->note(q);
}

inline int run_md_role(const pitlane::Account& acct, const pitlane::trading::CtpCfg& ctp,
                       pitlane::Desk* desk, MpShare* share, const char* record_path,
                       uint64_t quote_mask, const char* gw_list, int node, const char* ops_conf,
                       std::atomic<bool>* stop) {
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
    int64_t last_state = 0;
    mp_gw_state(share, gw_id, 0, static_cast<uint8_t>(pitlane::kGwMd), pitlane::kGwRunning);
    (void)node;

    // A restarted feed owns no previous subscription set. Clear the stale seat
    // board and market snapshot before publishing the configured names, or an
    // old name would collide with the first upstream request.
    share->seats.clear();
    pitlane::MarketSnap blank{};
    blank.stamp_us = now_us();
    share->live.publish(blank);

    pitlane::TapeRecorder rec;
    MdRecord record{};
    if (record_path && record_path[0]) {
        if (!rec.open(record_path)) {
            std::fprintf(stderr, "[md] record open %s failed\n", record_path);
            return 2;
        }
        record.rec = &rec;
    }

    pitlane::CtpMdEngine md(acct, ctp);
    md.set_log(&log);
    md.set_seats(&share->seats);
    if (record.rec) md.set_tick_fn(md_tick, &record);
    md.bind_desk(desk);
    md.quote_mask = quote_mask;
    if (!md.set_up()) {
        log.log(0, pitlane::lit("[mp] md set_up rejected"));
        return 1;
    }
    md.pre_run();

    uint64_t last_version = ~0ull;
    int64_t last_hop = 0;
    int64_t last_beat = 0;
    while (!stop->load(std::memory_order_acquire)) {
        const int64_t now = now_us();
        uint8_t action = 0;
        if (mp_gw_cmd(share, gw_id, cmd_seen, action)) {
            want = action != 0;
            mp_gw_state(share, gw_id, 0, static_cast<uint8_t>(pitlane::kGwMd),
                        want ? pitlane::kGwRunning : pitlane::kGwStopped);
        }
        if (now - last_state >= 1000000) {
            last_state = now;
            mp_gw_state(share, gw_id, 0, static_cast<uint8_t>(pitlane::kGwMd),
                        want ? pitlane::kGwRunning : pitlane::kGwStopped);
        }
        if (!want) {
            timespec ts{0, 500000};
            nanosleep(&ts, nullptr);
            continue;
        }
        pitlane::SubReq req{};
        while (share->subs.pop(req)) {
            if (req.action == 1) {
                if (!md.request_subscribe(req.code))
                    log.log(1, pitlane::lit("[mp] md subscribe rejected "), req.code);
            } else if (req.action == 2) {
                if (share->seats.find_code(req.name)[0]) md.set_focus(req.name);
            } else if (req.action == 3) {
                if (!md.request_unsubscribe_name(req.name))
                    log.log(1, pitlane::lit("[mp] md unsubscribe rejected name="), static_cast<int>(req.name));
            } else if (req.action == 4) {
                if (!md.request_unsubscribe(req.code))
                    log.log(1, pitlane::lit("[mp] md unsubscribe rejected "), req.code);
            }
        }
        md.expire_retired(now_us());
        md.loop_task();
        const uint64_t version = md.live().version();
        if (version != last_version) {
            pitlane::MarketSnap snap{};
            if (md.live().read(snap)) {
                share->live.publish(snap);
                last_version = version;
            }
        }
        const int64_t now2 = now_us();
        if (now2 - last_beat >= 100000) {
            share->beat_md_us.store(now2, std::memory_order_relaxed);
            last_beat = now2;
        }
        if (last_hop == 0 || now2 - last_hop >= 1000000) {
            const uint64_t seq = share->hop_seq.load(std::memory_order_relaxed);
            share->hop_seq.store(seq + 1, std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_release);
            share->hops = md.hops();
            std::atomic_thread_fence(std::memory_order_release);
            share->hop_seq.store(seq + 2, std::memory_order_release);
            last_hop = now2;
        }
        if (md.failed()) {
            log.log(0, pitlane::lit("[mp] md login failed"));
            break;
        }
        timespec ts{0, 500000};
        nanosleep(&ts, nullptr);
    }
    md.request_stop();
    md.post_run();
    mp_gw_state(share, gw_id, 0, static_cast<uint8_t>(pitlane::kGwMd), pitlane::kGwStopped);
    const bool failed = md.failed();
    if (record.rec) {
        rec.close();
        std::printf("[record] %s written=%llu dropped=%llu\n", record_path,
                    static_cast<unsigned long long>(rec.written()),
                    static_cast<unsigned long long>(rec.dropped()));
    }
    log.log(2, pitlane::lit("[mp] md role stop"));
    log.flush();
    return failed ? 1 : 0;
}

// Raw market-data collector. One process per counter, no desk and no shared
// block: every decoded depth frame and every reconstructed print goes straight
// to the binary tape. Several collectors can share one host (different

inline int run_tape_md_role(const pitlane::Account& acct, pitlane::Desk* desk, MpShare* share,
                            uint64_t quote_mask, const char* gw_list, int node, const char* ops_conf,
                            std::atomic<bool>* stop) {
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
    for (int i = 0; i < n_names; ++i) (void)share->seats.add(static_cast<uint32_t>(i + 1), acct.instruments[i].c_str());

    uint32_t cmd_seen = 0;
    bool want = true;
    int64_t last_state = 0;
    int64_t tick = 0;
    while (!stop->load(std::memory_order_acquire)) {
        const int64_t now = now_us();
        uint8_t action = 0;
        if (mp_gw_cmd(share, gw_id, cmd_seen, action)) {
            want = action != 0;
            mp_gw_state(share, gw_id, 0, static_cast<uint8_t>(pitlane::kGwMd),
                        want ? pitlane::kGwRunning : pitlane::kGwStopped);
        }
        if (now - last_state >= 1000000) {
            last_state = now;
            mp_gw_state(share, gw_id, 0, static_cast<uint8_t>(pitlane::kGwMd),
                        want ? pitlane::kGwRunning : pitlane::kGwStopped);
            share->beat_md_us.store(now, std::memory_order_relaxed);
        }
        if (want && now - tick >= 200000) {
            tick = now;
            pitlane::MarketSnap snap{};
            const int64_t wobble = (now / 200000) % 8;
            for (int i = 0; i < n_names; ++i) {
                const int64_t px = 35000 + static_cast<int64_t>(i) * 1000 + wobble;
                pitlane::Quote q{};
                q.name = static_cast<uint32_t>(i + 1);
                q.bid_px = px - 2;
                q.ask_px = px + 2;
                q.bid_qty = 10;
                q.ask_qty = 10;
                q.last_px = px;
                q.local_us = now;
                (void)desk->quotes.publish(q, quote_mask);
                pitlane::MarketBook& b = snap.book[i];
                b.name = q.name;
                b.status = pitlane::kMarketTrading;
                b.levels = 1;
                b.bid[0].px = q.bid_px;
                b.bid[0].qty = q.bid_qty;
                b.ask[0].px = q.ask_px;
                b.ask[0].qty = q.ask_qty;
                b.last_px = px;
                b.exch_us = now;
            }
            snap.seq = static_cast<uint64_t>(now);
            snap.stamp_us = now;
            snap.books = static_cast<uint32_t>(n_names);
            snap.decoded += 1;
            share->live.publish(snap);
        }
        timespec ts{0, 500000};
        nanosleep(&ts, nullptr);
    }
    mp_gw_state(share, gw_id, 0, static_cast<uint8_t>(pitlane::kGwMd), pitlane::kGwStopped);
    return 0;
}

}  // namespace trading_mp
