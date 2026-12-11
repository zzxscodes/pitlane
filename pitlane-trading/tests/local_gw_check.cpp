// Local multi-gateway direct shared-memory topology checks.
//
// The host owns the core desk and only mirrors control/board state. Hot quotes
// and reports travel directly between the engine and independent gateway shard
// rings; approved orders are published straight to the account's TD shard.

#include "../local_gateways.hpp"
#include "../mp_share.hpp"
#include "../roles/roles_host.hpp"
#include "../roles/roles_common.hpp"

#include "pitlane/desk/runtime.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++failures;
}

bool write_file(const std::string& path, const char* text) {
    std::FILE* f = std::fopen(path.c_str(), "w");
    if (!f) return false;
    std::fputs(text, f);
    std::fclose(f);
    return true;
}

} // namespace

int main() {
    char dir[] = "/tmp/pitlane_local_gw_XXXXXX";
    if (!::mkdtemp(dir)) return 1;
    const std::string root = dir;
    const char* gw_text =
        "gateway = xtp-md md xtp xtp-live 1 live conf=conf/adapters/xtp.conf\n"
        "gateway = xtp-td td xtp xtp-live 1 live conf=conf/adapters/xtp.conf\n"
        "gateway = ctp-md md ctp ctp-live 1 live conf=conf/adapters/ctp.conf\n"
        "gateway = ctp-td td ctp ctp-live 1 live conf=conf/adapters/ctp.conf\n";
    const char* acc_text =
        "account = xtp-live XTP astock CNY 1000000 live\n"
        "account = ctp-live CTP future CNY 1000000 live\n";
    const char* inst_text =
        "instrument = 1 astock CNY 100 1 0 23 gw=xtp-td\n"
        "instrument = 2 astock CNY 100 1 0 23 gw=xtp-td\n"
        "instrument = 3 future CNY 200 1000 120000 23 short=1 gw=ctp-td\n"
        "instrument = 4 future CNY 10000 15 120000 23 short=1 gw=ctp-td\n";
    write_file(root + "/ops.conf", "port = 0\n");
    write_file(root + "/gateways.conf", gw_text);
    write_file(root + "/accounts.conf", acc_text);
    write_file(root + "/instruments.conf", inst_text);

    // Configuration slicing keeps global names and binds instruments to the
    // matching MD/TD gateway pair.
    pitlane::GatewayRegistry gwr;
    check(gwr.load((root + "/gateways.conf").c_str()) && gwr.count() == 4, "gateway registry load");
    char map_gw[256][24]{};
    check(trading_mp::load_instrument_gateway_map((root + "/ops.conf").c_str(), map_gw, 256) == 4,
          "instrument gw map load");
    pitlane::Account base{};
    base.instruments = {"600000", "000001", "au2702", "ag2702"};
    for (int i = 0; i < 4; ++i) {
        trading_mp::GatewaySlice sl;
        std::string err;
        check(trading_mp::gateway_instrument_slice(gwr, map_gw, 256, base, i, sl, err),
              "gateway slice builds");
        if (i == 0 || i == 1) {
            check(sl.codes.size() == 2 && sl.codes[0] == "600000" && sl.names[0] == 1 &&
                      sl.codes[1] == "000001" && sl.names[1] == 2,
                  "xtp md/td slice keeps stock names");
        } else {
            check(sl.codes.size() == 2 && sl.codes[0] == "au2702" && sl.names[0] == 3 &&
                      sl.codes[1] == "ag2702" && sl.names[1] == 4,
                  "ctp md/td slice keeps future names");
        }
    }

    pitlane::Account acct = base;
    acct.work_dir = root + "/work";
    acct.desk_path = acct.work_dir + "/desk.bin";
    (void)::mkdir(acct.work_dir.c_str(), 0755);
    pitlane::MapInfo dmap{};
    pitlane::Desk* desk = trading_mp::desk_open(acct.desk_path.c_str(), true, &dmap);
    check(desk != nullptr, "desk open");
    if (!desk) return 1;
    pitlane::MapInfo smap{};
    trading_mp::MpShare* share =
        trading_mp::mp_share_open((acct.work_dir + "/mp_share.bin").c_str(), true, &smap);
    check(share != nullptr, "share open");
    if (!share) return 1;

    pitlane::StratCfg strat{};
    trading_mp::LocalGwBridge bridge;
    check(bridge.open(desk, share, base, strat, (root + "/ops.conf").c_str()), "bridge open");
    check(share->seats.find_name("600000") == 1 && share->seats.find_name("au2702") == 3,
          "desk seats seeded from system conf names");

    // Two MD shard writers publish different books. The host only merges the
    // console market board; the engine consumes quote shards directly.
    trading_mp::MdShard& m0 = share->md_slots[0];
    trading_mp::MdShard& m2 = share->md_slots[2];
    m0.active.store(1, std::memory_order_release);
    m2.active.store(1, std::memory_order_release);
    (void)m0.seats.add(1, "600000");
    pitlane::Quote q1{};
    q1.name = 1;
    q1.bid_px = 100000;
    q1.ask_px = 100100;
    q1.last_px = 100000;
    q1.local_us = 11;
    check(m0.quotes.publish(q1, 0), "md shard quote publish");
    pitlane::MarketSnap s0{};
    s0.seq = 1;
    s0.stamp_us = 11;
    s0.books = 1;
    s0.book[0].name = 1;
    s0.book[0].last_px = 100000;
    m0.live.publish(s0);

    pitlane::MarketSnap s2{};
    s2.seq = 2;
    s2.stamp_us = 22;
    s2.books = 1;
    s2.book[0].name = 3;
    s2.book[0].last_px = 7980000;
    m2.live.publish(s2);
    bridge.tick(30);

    // Engine-style direct consumer of the MD shard quote lane.
    uint64_t qpos = 0;
    pitlane::Quote got_q{};
    check(m0.quotes.poll(qpos, 0, got_q, false) == 1 && got_q.name == 1 && got_q.bid_px == 100000,
          "engine reads MD shard quote directly");
    (void)m0.quotes.ack(qpos, 0);
    check(desk->quotes.tail() == 0, "host does not copy MD quotes into desk");
    pitlane::MarketSnap live{};
    check(share->live.read(live), "merged board readable");
    bool b1 = false, b3 = false;
    for (uint32_t i = 0; i < live.books && i < pitlane::kMarketBooks; ++i) {
        if (live.book[i].name == 1) b1 = true;
        if (live.book[i].name == 3) b3 = true;
    }
    check(b1 && b3, "two MD processes merge into one market board");

    // Subscriptions from the console route to the owning MD process only.
    (void)share->subs.push(0, 1, "600519");
    (void)share->subs.push(3, 2, "");
    bridge.tick(40);
    pitlane::SubReq req{};
    check(m0.subs.pop(req) && req.action == 1 && std::strcmp(req.code, "600519") == 0,
          "dynamic stock subscription routed to XTP MD shard");
    check(m2.subs.pop(req) && req.action == 2 && req.name == 3, "future focus routed to CTP MD shard");
    check(!m2.subs.pop(req), "other MD shard got no stray subscription");

    // Approved orders go straight from the engine to the active TD shard that
    // owns the funding account; no host relay touches the order path.
    trading_mp::TdShard& t1 = share->td_slots[1];
    trading_mp::TdShard& t3 = share->td_slots[3];
    t3.active.store(1, std::memory_order_release);
    trading_mp::EngineCtx ectx{};
    ectx.desk = desk;
    ectx.share = share;
    ectx.shard_orders = true;
    ectx.td_count = 2;
    ectx.td_slot[0] = 1;
    ectx.td_acct[0] = 1;  // xtp-live
    ectx.td_slot[1] = 3;
    ectx.td_acct[1] = 2;  // ctp-live
    pitlane::Intent ord{};
    ord.tag = 7001;
    ord.name = 3;
    ord.acct = 2;
    ord.px = 7980000;
    ord.qty = 1;
    ord.side = static_cast<uint8_t>(pitlane::Side::Buy);
    ord.act = static_cast<uint8_t>(pitlane::Act::Enter);
    ord.stamp_us = 50;
    check(trading_mp::engine_send(&ectx, ord) == 0, "engine sends approved order to TD shard");
    bridge.tick(50);
    uint64_t opos = 0;
    pitlane::Intent got_i{};
    check(t3.orders.poll(opos, 0, got_i, false) == 1 && got_i.tag == 7001 && got_i.acct == 2,
          "order reached CTP TD shard directly");
    check(t1.orders.tail() == 0 && desk->orders.tail() == 0, "order bypassed host and wrong shard");

    // Cancel pulls take the same direct path.
    check(trading_mp::engine_cancel(&ectx, 7001, 3, 2) == 0, "engine sends cancel to TD shard");
    pitlane::Intent got_c{};
    uint64_t cpos = opos + 1;
    check(t3.orders.poll(cpos, 0, got_c, false) == 1 &&
              got_c.act == static_cast<uint8_t>(pitlane::Act::Pull) && got_c.tag == 7001,
          "cancel reached CTP TD shard directly");

    // TD shard reports and ledger notes are consumed by the engine directly.
    pitlane::Report rep{};
    rep.tag = 7001;
    rep.name = 3;
    rep.px = 7980000;
    rep.qty = 1;
    rep.phase = static_cast<uint8_t>(pitlane::Phase::Filled);
    rep.stamp_us = 60;
    check(t3.reports.publish(rep, 0), "td shard report publish");
    pitlane::LedgerAssetNote an{};
    an.acct = 2;
    an.seq = 0;
    an.last = 1;
    an.row.acct = 2;
    an.row.available_cash = 123456;
    check(t3.assets.publish(an, 0), "td shard asset publish");
    pitlane::LedgerPositionNote pn{};
    pn.acct = 2;
    pn.seq = 0;
    pn.last = 1;
    pn.row.acct = 2;
    pn.row.name = 3;
    pn.row.total = 1;
    check(t3.positions.publish(pn, 0), "td shard position publish");
    bridge.tick(60);
    uint64_t rpos = 0;
    pitlane::Report got_r{};
    check(t3.reports.poll(rpos, 0, got_r, false) == 1 && got_r.tag == 7001 &&
              got_r.phase == static_cast<uint8_t>(pitlane::Phase::Filled),
          "engine reads report directly from TD shard");
    (void)t3.reports.ack(rpos, 0);
    uint64_t apos = 0;
    pitlane::LedgerAssetNote got_a{};
    check(t3.assets.poll(apos, 0, got_a, false) == 1 && got_a.row.available_cash == 123456,
          "engine reads ledger asset directly from TD shard");
    (void)t3.assets.ack(apos, 0);
    uint64_t ppos = 0;
    pitlane::LedgerPositionNote got_p{};
    check(t3.positions.poll(ppos, 0, got_p, false) == 1 && got_p.row.name == 3,
          "engine reads ledger position directly from TD shard");
    (void)t3.positions.ack(ppos, 0);
    check(desk->reports.tail() == 0 && desk->ledger_assets.tail() == 0 && desk->ledger_positions.tail() == 0,
          "host no longer relays reports or ledger through desk");

    // An account whose TD gateway is stopped fails closed at the engine edge.
    pitlane::Intent stop_ord = ord;
    stop_ord.tag = 7002;
    stop_ord.acct = 1;
    stop_ord.name = 1;
    check(trading_mp::engine_send(&ectx, stop_ord) == 1, "stopped TD gateway refuses order");
    check(t1.orders.tail() == 0 && t3.orders.tail() == 2, "stopped TD shard receives no order");
    check(!trading_mp::direct_acct_gate(&ectx, 1), "direct acct gate rejects stopped TD shard");
    check(trading_mp::direct_acct_gate(&ectx, 2), "direct acct gate accepts active TD shard");

    // Dynamic seat removal propagates back to the desk-wide seat board.
    (void)m0.seats.remove(1);
    bridge.tick(80);
    check(share->seats.find_name("600000") == 0, "removed MD seat disappears from desk board");

    pitlane::map_release(&smap);
    pitlane::map_release(&dmap);
    std::remove(acct.desk_path.c_str());
    std::remove((acct.work_dir + "/mp_share.bin").c_str());
    std::remove((root + "/ops.conf").c_str());
    std::remove((root + "/gateways.conf").c_str());
    std::remove((root + "/accounts.conf").c_str());
    std::remove((root + "/instruments.conf").c_str());
    ::rmdir(acct.work_dir.c_str());
    ::rmdir(dir);
    if (failures) {
        std::fprintf(stderr, "%d local gateway check(s) failed\n", failures);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
