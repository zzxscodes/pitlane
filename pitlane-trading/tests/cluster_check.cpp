// Cross-host consensus daemon check: three daemons run in one process over
// loopback UDP, each with its own desk and work directory. An approved order published
// on the engine host must appear on the gateway host after a quorum commits it,
// and a report published on the gateway host must come back to the engine.

#include "../cluster/config.hpp"
#include "../cluster/daemon.hpp"
#include "../mp_share.hpp"
#include "pitlane/desk/session.hpp"
#include "pitlane/ops/gateway.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace {

int g_fails = 0;

void expect(bool cond, const char* what) {
    if (cond) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++g_fails;
}

constexpr int kNodes = 3;

}  // namespace

int main() {
    char root[] = "/tmp/pitlane_consensus_it_XXXXXX";
    if (!::mkdtemp(root)) {
        std::fprintf(stderr, "mkdtemp failed\n");
        return 1;
    }
    const uint16_t base = static_cast<uint16_t>(20000 + (::getpid() * 37) % 20000);

    static pitlane::Account acct[kNodes];
    static trading_cluster::ClusterCfg cfg[kNodes];
    static trading_cluster::ClusterDaemon daemons[kNodes];
    std::atomic<bool> stop[kNodes];
    std::thread threads[kNodes];

    for (int i = 0; i < kNodes; ++i) {
        char dir[600];
        std::snprintf(dir, sizeof dir, "%s/node%d", root, i);
        if (::mkdir(dir, 0755) != 0) {
            std::fprintf(stderr, "mkdir %s failed\n", dir);
            return 1;
        }
        acct[i].work_dir = dir;
        acct[i].desk_path = std::string(dir) + "/desk.bin";

        cfg[i].node = i;
        cfg[i].nodes = kNodes;
        pitlane::udp_addr("127.0.0.1", static_cast<uint16_t>(base + i), cfg[i].listen);
        for (int p = 0; p < kNodes; ++p) {
            pitlane::udp_addr("127.0.0.1", static_cast<uint16_t>(base + p), cfg[i].peer[p]);
            cfg[i].peer_ok[p] = 1;
        }
        // The bridge test forwards from a follower on purpose; engine-only
        // leadership gating is covered by the daemon's own state machine.
        cfg[i].local_engine = false;
        cfg[i].local_td = false;
        cfg[i].local_md = false;
        cfg[i].order_in = (i == 0);
        cfg[i].order_out = (i == 1);
        cfg[i].report_in = (i == 1);
        cfg[i].report_out = (i == 0);
        cfg[i].quote_in = (i == 0);
        cfg[i].quote_out = (i == 2);
        cfg[i].election_ms = 250;
        cfg[i].heartbeat_ms = 50;
        stop[i].store(false);
        if (!daemons[i].open(cfg[i], acct[i])) {
            std::fprintf(stderr, "daemon %d open failed\n", i);
            return 1;
        }
    }
    for (int i = 0; i < kNodes; ++i) {
        threads[i] = std::thread([&, i] { (void)daemons[i].run(&stop[i]); });
    }

    int leader = -1;
    for (int t = 0; t < 2000 && leader < 0; ++t) {
        for (int i = 0; i < kNodes; ++i) {
            if (daemons[i].leader()) {
                leader = daemons[i].leader_id();
                break;
            }
        }
        ::usleep(10000);
    }
    expect(leader >= 0, "a leader was elected");
    std::printf("[cluster-it] leader=%d\n", leader);

    pitlane::MapInfo desk0_map{};
    pitlane::MapInfo desk1_map{};
    pitlane::Desk* desk0 = trading_mp::desk_open(acct[0].desk_path.c_str(), false, &desk0_map);
    pitlane::Desk* desk1 = trading_mp::desk_open(acct[1].desk_path.c_str(), false, &desk1_map);
    expect(desk0 != nullptr && desk1 != nullptr, "local desks attached");

    pitlane::Intent in{};
    in.tag = 4242;
    in.name = 1;
    in.acct = 2;
    in.px = 35000;
    in.qty = 2;
    in.stamp_us = 1;
    in.side = static_cast<uint8_t>(pitlane::Side::Buy);
    in.act = static_cast<uint8_t>(pitlane::Act::Enter);
    expect(desk0->orders.publish(in, 1ull << trading_mp::kRelayReader), "engine publishes intent");

    bool got_intent = false;
    pitlane::Intent arrived{};
    uint64_t pos1 = 0;
    for (int t = 0; t < 1000 && !got_intent; ++t) {
        for (;;) {
            pitlane::Intent cur{};
            const int st = desk1->orders.poll(pos1, pitlane::kGateReader, cur, false);
            if (st < 0) break;
            if (st == 0) {
                ++pos1;
                continue;
            }
            (void)desk1->orders.ack(pos1, pitlane::kGateReader);
            arrived = cur;
            got_intent = true;
            break;
        }
        if (!got_intent) ::usleep(10000);
    }
    expect(got_intent, "gateway host received the committed intent");
    expect(got_intent && arrived.tag == 4242 && arrived.px == 35000 && arrived.qty == 2, "intent fields survive");
    expect(got_intent && arrived.act == static_cast<uint8_t>(pitlane::Act::Enter), "intent action survives");

    pitlane::Report rep{};
    rep.tag = 4242;
    rep.name = 1;
    rep.px = 35000;
    rep.qty = 2;
    rep.stamp_us = 2;
    rep.phase = static_cast<uint8_t>(pitlane::Phase::Filled);
    expect(desk1->reports.publish(rep, 1ull << trading_mp::kRelayReader), "gateway publishes report");

    bool got_report = false;
    pitlane::Report report_in{};
    uint64_t pos0 = 0;
    for (int t = 0; t < 1000 && !got_report; ++t) {
        for (;;) {
            pitlane::Report cur{};
            const int st = desk0->reports.poll(pos0, pitlane::kStratReader, cur, false);
            if (st < 0) break;
            if (st == 0) {
                ++pos0;
                continue;
            }
            (void)desk0->reports.ack(pos0, pitlane::kStratReader);
            report_in = cur;
            got_report = true;
            break;
        }
        if (!got_report) ::usleep(10000);
    }
    expect(got_report, "engine host received the committed report");
    expect(got_report && report_in.tag == 4242 && report_in.qty == 2 &&
               report_in.phase == static_cast<uint8_t>(pitlane::Phase::Filled),
           "report fields survive");

    // Option exercise/abandon notes written by an engine on host 0 travel like
    // orders on the same edge, and host 1's TD consumes them from its local ring.
    pitlane::ExecNote ex{};
    ex.tag = 9001;
    ex.name = 10007871;
    ex.acct = 2;
    ex.qty = 1;
    ex.stamp_us = 3;
    ex.kind = 2;  // abandon
    expect(desk0->execs.publish(ex, 0), "engine publishes exercise note");
    bool got_exec = false;
    pitlane::ExecNote exec_in{};
    uint64_t epos1 = 0;
    for (int t = 0; t < 1000 && !got_exec; ++t) {
        for (;;) {
            pitlane::ExecNote cur{};
            const int st = desk1->execs.poll(epos1, pitlane::kGateReader, cur, false);
            if (st < 0) break;
            if (st == 0) {
                ++epos1;
                continue;
            }
            (void)desk1->execs.ack(epos1, pitlane::kGateReader);
            exec_in = cur;
            got_exec = true;
            break;
        }
        if (!got_exec) ::usleep(10000);
    }
    expect(got_exec, "gateway host received the committed exercise note");
    expect(got_exec && exec_in.tag == 9001 && exec_in.name == 10007871 && exec_in.acct == 2 &&
               exec_in.qty == 1 && exec_in.kind == 2 && exec_in.stamp_us == 3,
           "exercise note fields survive");
    bool exec_acked = false;
    for (int t = 0; t < 400 && !exec_acked; ++t) {
        pitlane::ExecNote cur{};
        const int st = desk0->execs.poll(0, trading_mp::kRelayReader, cur, false);
        if (st == 0) exec_acked = true;
        else ::usleep(10000);
    }
    expect(exec_acked, "engine host exercise note was acked by the daemon");

    // Market state: the feed host publishes a board snapshot and a seat; the
    // engine host must see both, and a quote must cross on its own path.
    char share2_path[700];
    char share0_path[700];
    char share1_path[700];
    std::snprintf(share2_path, sizeof share2_path, "%s/mp_share.bin", acct[2].work_dir.c_str());
    std::snprintf(share0_path, sizeof share0_path, "%s/mp_share.bin", acct[0].work_dir.c_str());
    std::snprintf(share1_path, sizeof share1_path, "%s/mp_share.bin", acct[1].work_dir.c_str());
    pitlane::MapInfo share2_map{};
    pitlane::MapInfo share0_map{};
    pitlane::MapInfo share1_map{};
    trading_mp::MpShare* share2 = trading_mp::mp_share_open(share2_path, false, &share2_map);
    trading_mp::MpShare* share0 = trading_mp::mp_share_open(share0_path, false, &share0_map);
    trading_mp::MpShare* share1 = trading_mp::mp_share_open(share1_path, false, &share1_map);
    expect(share2 != nullptr && share0 != nullptr && share1 != nullptr, "shared blocks attached");

    if (share2) {
        pitlane::MarketSnap snap{};
        snap.seq = 7;
        snap.books = 1;
        snap.book[0].name = 1;
        snap.book[0].last_px = 35000;
        share2->live.publish(snap);
        (void)share2->seats.add(1, "ag2612");
    }
    bool got_board = false;
    bool got_seat = false;
    for (int t = 0; t < 400 && !(got_board && got_seat); ++t) {
        pitlane::MarketSnap cur{};
        if (!got_board && share0 && share0->live.read(cur) && cur.seq == 7 && cur.book[0].last_px == 35000) {
            got_board = true;
        }
        if (!got_seat && share0 && share0->seats.find_name("ag2612") == 1) got_seat = true;
        if (!(got_board && got_seat)) ::usleep(10000);
    }
    expect(got_board, "engine host received the market board");
    expect(got_seat, "engine host received the seat");

    // A second feed host owns a different name. Merging by name must keep the
    // first feed's book instead of replacing the whole snapshot.
    if (share2) {
        pitlane::MarketSnap snap{};
        snap.seq = 8;
        snap.books = 1;
        snap.book[0].name = 2;
        snap.book[0].last_px = 36000;
        share2->live.publish(snap);
    }
    bool got_merged = false;
    for (int t = 0; t < 400 && !got_merged; ++t) {
        pitlane::MarketSnap cur{};
        if (share0 && share0->live.read(cur) && cur.seq == 8) {
            bool n1 = false;
            bool n2 = false;
            for (uint32_t k = 0; k < cur.books && k < pitlane::kMarketBooks; ++k) {
                if (cur.book[k].name == 1 && cur.book[k].last_px == 35000) n1 = true;
                if (cur.book[k].name == 2 && cur.book[k].last_px == 36000) n2 = true;
            }
            got_merged = n1 && n2;
        }
        if (!got_merged) ::usleep(10000);
    }
    expect(got_merged, "two feed hosts merge into one board");

    pitlane::MapInfo desk2_map{};
    pitlane::Desk* desk2 = trading_mp::desk_open(acct[2].desk_path.c_str(), false, &desk2_map);
    expect(desk2 != nullptr, "feed desk attached");
    if (desk2) {
        pitlane::Quote q{};
        q.name = 1;
        q.last_px = 35000;
        expect(desk2->quotes.publish(q, 1ull << trading_mp::kRelayReader), "feed publishes quote");
        bool got_quote = false;
        uint64_t qpos = 0;
        for (int t = 0; t < 400 && !got_quote; ++t) {
            for (;;) {
                pitlane::Quote cur{};
                const int st = desk0->quotes.poll(qpos, pitlane::kStratReader, cur, false);
                if (st < 0) break;
                if (st == 0) {
                    ++qpos;
                    continue;
                }
                (void)desk0->quotes.ack(qpos, pitlane::kStratReader);
                if (cur.name == 1 && cur.last_px == 35000) got_quote = true;
                ++qpos;
                break;
            }
            if (!got_quote) ::usleep(10000);
        }
        expect(got_quote, "engine host received the quote");
        pitlane::map_release(&desk2_map);
    }
    // Gateway state and operator commands ride the same mesh. A trading row
    // stamped on the gateway host must reach the engine host, and a start/stop
    // written on the engine host must reach the gateway host.
    if (share1) {
        trading_mp::GwShare row{};
        std::snprintf(row.id, sizeof row.id, "sim-td");
        row.acct = 1;
        row.kind = static_cast<uint8_t>(pitlane::kGwTd);
        row.state = static_cast<uint8_t>(pitlane::kGwRunning);
        row.stamp_us = 1;
        row.seq = 1;
        (void)share1->local_gw.upsert(row);

        // A raw collector on the same remote host: its live counters must
        // cross the mesh too, so the console shows the tape rate wherever it
        // runs, not just the process state.
        trading_mp::GwShare raw{};
        std::snprintf(raw.id, sizeof raw.id, "sim-raw");
        raw.acct = 9;
        raw.kind = static_cast<uint8_t>(pitlane::kGwCollector);
        raw.state = static_cast<uint8_t>(pitlane::kGwRunning);
        raw.stamp_us = 1;
        raw.seq = 1;
        raw.events = 101;
        raw.prints = 7;
        raw.dropped = 3;
        raw.bytes = 4096;
        (void)share1->local_gw.upsert(raw);
    }
    bool got_gw_state = false;
    bool got_raw_state = false;
    for (int t = 0; t < 400 && (!got_gw_state || !got_raw_state); ++t) {
        trading_mp::GwShare rows[trading_mp::kGwCap];
        const int n = share0 ? share0->remote_gw.snapshot(rows, trading_mp::kGwCap) : 0;
        for (int k = 0; k < n; ++k) {
            if (std::strcmp(rows[k].id, "sim-td") == 0 && rows[k].acct == 1 &&
                rows[k].state == static_cast<uint8_t>(pitlane::kGwRunning)) {
                got_gw_state = true;
            }
            if (std::strcmp(rows[k].id, "sim-raw") == 0 &&
                rows[k].kind == static_cast<uint8_t>(pitlane::kGwCollector) &&
                rows[k].events == 101 && rows[k].prints == 7 && rows[k].dropped == 3 &&
                rows[k].bytes == 4096) {
                got_raw_state = true;
            }
        }
        if (!got_gw_state || !got_raw_state) ::usleep(10000);
    }
    expect(got_gw_state, "engine host received the remote gateway state");
    expect(got_raw_state, "engine host received the remote collector counters");

    if (share0) {
        trading_mp::GwCmdShare cmd{};
        std::snprintf(cmd.id, sizeof cmd.id, "sim-td");
        cmd.action = 1;
        cmd.seq = 1;
        cmd.stamp_us = 2;
        cmd.origin = 0;
        (void)share0->gw_cmds.upsert(cmd);
        trading_mp::GwCmdShare raw_cmd{};
        std::snprintf(raw_cmd.id, sizeof raw_cmd.id, "sim-raw");
        raw_cmd.action = 0;
        raw_cmd.seq = 1;
        raw_cmd.stamp_us = 2;
        raw_cmd.origin = 0;
        (void)share0->gw_cmds.upsert(raw_cmd);
    }
    bool got_gw_cmd = false;
    bool got_raw_cmd = false;
    for (int t = 0; t < 400 && (!got_gw_cmd || !got_raw_cmd); ++t) {
        trading_mp::GwCmdShare out{};
        if (share1 && share1->gw_cmds.find("sim-td", out) && out.origin == 0 && out.action == 1) got_gw_cmd = true;
        if (share1 && share1->gw_cmds.find("sim-raw", out) && out.origin == 0 && out.action == 0) got_raw_cmd = true;
        if (!got_gw_cmd || !got_raw_cmd) ::usleep(10000);
    }
    expect(got_gw_cmd, "gateway host received the operator command");
    expect(got_raw_cmd, "collector host received the remote stop command");

    // Exercise progress written by the gateway's TD must reach the engine
    // host's shared log so the console on node 0 shows the same trace.
    if (share1) {
        trading_mp::ExecLogRow row{};
        row.tag = 77;
        row.name = 10007871;
        row.acct = 2;
        row.qty = 1;
        row.stamp_us = 4;
        row.code = -2;
        row.kind = 1;
        row.phase = 4;  // rejected
        row.origin = 2;  // node 1 + 1
        std::snprintf(row.msg, sizeof row.msg, "gateway not ready");
        expect(share1->exec_log.upsert(row), "gateway writes exec progress");
    }
    bool got_exec_log = false;
    for (int t = 0; t < 400 && !got_exec_log; ++t) {
        trading_mp::ExecLogRow rows[trading_mp::kExecLogCap]{};
        const int n = share0 ? share0->exec_log.recent(rows, trading_mp::kExecLogCap) : 0;
        for (int k = 0; k < n; ++k) {
            if (rows[k].tag == 77 && rows[k].name == 10007871 && rows[k].acct == 2 && rows[k].qty == 1 &&
                rows[k].phase == 4 && rows[k].code == -2 && rows[k].origin == 2 &&
                std::strcmp(rows[k].msg, "gateway not ready") == 0) {
                got_exec_log = true;
            }
        }
        if (!got_exec_log) ::usleep(10000);
    }
    expect(got_exec_log, "engine host received the remote exercise progress");

    if (share2) pitlane::map_release(&share2_map);
    if (share0) pitlane::map_release(&share0_map);
    if (share1) pitlane::map_release(&share1_map);

    // No duplicate delivery: the same slot must not be re-applied.
    ::usleep(200000);
    int extra = 0;
    for (;;) {
        pitlane::Intent cur{};
        const int st = desk1->orders.poll(pos1, pitlane::kGateReader, cur, false);
        if (st <= 0) break;
        (void)desk1->orders.ack(pos1, pitlane::kGateReader);
        if (cur.tag == 4242) ++extra;
        ++pos1;
    }
    expect(extra == 0, "intent applied exactly once");

    for (int i = 0; i < kNodes; ++i) stop[i].store(true, std::memory_order_release);
    for (int i = 0; i < kNodes; ++i) {
        if (threads[i].joinable()) threads[i].join();
    }
    pitlane::map_release(&desk0_map);
    pitlane::map_release(&desk1_map);
    for (int i = 0; i < kNodes; ++i) daemons[i].close();

    if (g_fails) {
        std::fprintf(stderr, "%d consensus daemon check(s) failed\n", g_fails);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
