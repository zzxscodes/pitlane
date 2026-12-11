#include "adapters/ctp/book.hpp"
#include "adapters/ctp/decode.hpp"
#include "adapters/ctp/exchange.hpp"
#include "adapters/ctp/fanout.hpp"
#include "adapters/venue_phase.hpp"
#include "adapters/market_view.hpp"
#include "adapters/seat_board.hpp"
#include "ops_util.hpp"
#include "pitlane/desk/instmap.hpp"
#include "pitlane/order/style_flags.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <sys/stat.h>
#include <unistd.h>

static int g_fails = 0;

static void expect(bool cond, const char* what) {
    if (cond) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++g_fails;
}

// Built-in mainland futures ladders are authored in UTC+08:00 venue time.
// Stamps must therefore be timezone-independent instead of server-local.
static int64_t venue_stamp_us(int32_t ymd, int32_t sec) {
    std::tm tm{};
    tm.tm_year = ymd / 10000 - 1900;
    tm.tm_mon = (ymd / 100) % 100 - 1;
    tm.tm_mday = ymd % 100;
    tm.tm_hour = sec / 3600;
    tm.tm_min = (sec / 60) % 60;
    tm.tm_sec = sec % 60;
    return (static_cast<int64_t>(timegm(&tm)) - 8 * 3600) * 1000000LL;
}

static pitlane::CtpRaw make_raw() {
    pitlane::CtpRaw r{};
    std::snprintf(r.instrument, sizeof r.instrument, "rb2601");
    std::snprintf(r.exchange, sizeof r.exchange, "SHFE");
    std::snprintf(r.trading_day, sizeof r.trading_day, "20261117");
    std::snprintf(r.action_day, sizeof r.action_day, "20261117");
    std::snprintf(r.update_time, sizeof r.update_time, "09:00:00");
    r.update_ms = 500;
    r.last_px = 3800.0;
    r.pre_close = 3790.0;
    r.open_px = 3795.0;
    r.high_px = 3810.0;
    r.low_px = 3790.0;
    r.volume = 1000;
    r.turnover = 3800000.0;
    r.open_interest = 50000;
    r.upper_limit = 4100.0;
    r.lower_limit = 3450.0;
    r.bid_px[0] = 3799.0;
    r.bid_qty[0] = 7;
    r.bid_px[1] = 3798.0;
    r.bid_qty[1] = 9;
    r.ask_px[0] = 3801.0;
    r.ask_qty[0] = 4;
    r.ask_px[1] = 3802.0;
    r.ask_qty[1] = 6;
    for (int i = 2; i < pitlane::kCtpLevels; ++i) {
        r.bid_px[i] = 1e300; // 无效价
        r.ask_px[i] = 1e300;
    }
    return r;
}

static void check_decode() {
    expect(pitlane::ctp_px(3800.0) == 38000000, "px scale");
    expect(pitlane::ctp_px(0) == 0, "px zero");
    expect(pitlane::ctp_px(1e300) == 0, "px invalid");
    expect(pitlane::ctp_time_us("09:00:00", 500) == 32400500000ll, "time us");
    expect(pitlane::ctp_time_us("", 0) == 0, "time empty");

    pitlane::CtpSnap s{};
    const pitlane::CtpRaw raw = make_raw();
    expect(pitlane::ctp_decode(raw, s), "decode ok");
    expect(s.exch_us == 32400500000ll, "decode time");
    expect(s.last_px == 38000000, "decode last");
    expect(s.n_bid == 2 && s.n_ask == 2, "decode depth");
    expect(pitlane::kBookLevels == 10 && pitlane::kMarketDepth == 10, "ten rungs");
    expect(s.bid[9].px == 0 && s.bid[9].qty == 0 && s.ask[9].px == 0, "decode tail zero");
    expect(s.bid[0].px == 37990000 && s.bid[0].qty == 7, "decode bid1");
    expect(s.ask[0].qty == 4, "decode ask1");
    expect(s.status == pitlane::kCtpTrading, "decode status trading");
    expect(s.crossed == 0, "decode crossed");
    expect(s.upper_limit == 41000000, "decode limit up");

    pitlane::CtpRaw at = raw;
    at.last_px = at.upper_limit;
    expect(pitlane::ctp_decode(at, s) && s.status == pitlane::kCtpLimitUp, "limit up");
    at.last_px = at.lower_limit;
    expect(pitlane::ctp_decode(at, s) && s.status == pitlane::kCtpLimitDown, "limit down");
    at.last_px = 0;
    expect(pitlane::ctp_decode(at, s) && s.status == pitlane::kCtpAuction, "auction");

    pitlane::CtpRaw bad = raw;
    std::snprintf(bad.update_time, sizeof bad.update_time, "--:--:--");
    expect(!pitlane::ctp_decode(bad, s), "decode bad time");
}

static void check_print_maker() {
    pitlane::CtpPrintMaker maker;
    pitlane::CtpRaw raw = make_raw();
    pitlane::CtpSnap s{};
    pitlane::CtpPrint p[2]{};

    expect(pitlane::ctp_decode(raw, s), "pm decode 1");
    expect(maker.on_snap(s, p, 2) == 0, "pm first snapshot no print");

    raw.volume = 1005;
    raw.turnover = 3800000.0 + 5 * 3800.0;
    raw.last_px = 3801.0; // 打到卖一
    expect(pitlane::ctp_decode(raw, s), "pm decode 2");
    expect(maker.on_snap(s, p, 2) == 1, "pm print emitted");
    expect(p[0].qty == 5, "pm qty");
    expect(p[0].px == 38000000, "pm px");
    expect(p[0].aggressor == 1, "pm aggressor buy");

    // 累计量回退：视为换日/重放，不产生成交。
    raw.volume = 3;
    raw.turnover = 11400.0;
    expect(pitlane::ctp_decode(raw, s), "pm decode 3");
    expect(maker.on_snap(s, p, 2) == 0, "pm rollback no print");
    expect(maker.volume() == 3, "pm rollback baseline");

    // 无变化。
    expect(pitlane::ctp_decode(raw, s) && maker.on_snap(s, p, 2) == 0, "pm no delta");
    raw.volume = 6;
    raw.turnover = 22800.0;
    expect(pitlane::ctp_decode(raw, s) && maker.on_snap(s, p, 2) == 1 && p[0].qty == 3, "pm after rollback");
}

static void check_book() {
    pitlane::CtpRaw raw = make_raw();
    pitlane::CtpSnap s{};
    pitlane::CtpBookEvent ev = pitlane::kCtpBookOk;
    pitlane::CtpDepthBook book;

    expect(pitlane::ctp_decode(raw, s), "book decode");
    expect(book.apply(s, &ev) && ev == pitlane::kCtpBookOk, "book first");
    pitlane::CtpLevel bid{}, ask{};
    expect(book.best(bid, ask) && bid.px == 37990000 && ask.px == 38010000, "book best");
    expect(book.count(1) == 2 && book.count(2) == 2, "book counts");
    expect(book.imbalance_ppm() == (7 - 4) * 1000000 / 11, "book imbalance");

    // 卖一量变化 + 新档位：一增一改。
    const pitlane::CtpBookStats before = book.stats();
    raw.ask_qty[0] = 8;
    raw.ask_px[2] = 3803.0;
    raw.ask_qty[2] = 11;
    raw.update_ms = 700;
    expect(pitlane::ctp_decode(raw, s), "book decode 2");
    expect(book.apply(s, &ev), "book apply 2");
    expect(book.stats().inserts - before.inserts == 1 && book.stats().updates - before.updates >= 2, "book diff stats");
    expect(book.count(2) == 3, "book depth grew");
    pitlane::CtpBookView view{};
    book.copy(view);
    expect(view.n_ask == 3 && view.ask[2].qty == 11 && view.ask[9].px == 0 && view.bid[9].px == 0,
           "book tail stays zero");

    pitlane::CtpSnap wide{};
    wide.name = 3;
    wide.exch_us = 32400500000ll + 1000;
    wide.n_bid = 10;
    wide.n_ask = 10;
    for (int i = 0; i < 10; ++i) {
        wide.bid[i] = pitlane::CtpLevel{10000000 - i * 100, 1};
        wide.ask[i] = pitlane::CtpLevel{10001000 + i * 100, 1};
    }
    pitlane::CtpDepthBook deep;
    expect(deep.apply(wide, &ev), "ten level apply");
    expect(deep.count(1) == 10 && deep.price_at(1, 9) == 10000000 - 9 * 100, "ten level stored");
    wide.n_bid = 5;
    wide.n_ask = 5;
    wide.exch_us += 1000;
    expect(deep.apply(wide, &ev), "shrink to five");
    deep.copy(view);
    expect(view.n_bid == 5 && view.bid[4].px == 10000000 - 4 * 100 && view.bid[5].px == 0 && view.bid[9].px == 0,
           "shrunk tail cleared");

    // 时间戳回退：整簿重建并标记 stale。
    raw.update_ms = 600;
    expect(pitlane::ctp_decode(raw, s), "book decode 3");
    expect(book.apply(s, &ev) && ev == pitlane::kCtpBookStale, "book stale");
    expect(book.stats().stale == 1 && book.stats().rebuilds == 1, "book stale stats");

    // 交叉盘口被标记。
    raw.update_ms = 800;
    raw.bid_px[0] = 3802.0;
    expect(pitlane::ctp_decode(raw, s), "book decode 4");
    expect(book.apply(s, &ev) && ev == pitlane::kCtpBookCrossed, "book crossed");

    // 品种编号随订单簿绑定，控制台的行情快照靠它区分合约。
    pitlane::CtpBookSet set;
    pitlane::CtpDepthBook* bound = set.ensure(7);
    expect(bound && bound->name() == 7, "bookset bind");
    bound->copy(view);
    expect(view.name == 7, "book view name");
}

// 目录容量对齐：1024 个品种各自拿到独立订单簿，越界编号被拒绝而不是静默丢弃。
static void check_bookset_capacity() {
    std::unique_ptr<pitlane::CtpBookSet> set(new pitlane::CtpBookSet());
    for (uint32_t name = 1; name <= static_cast<uint32_t>(pitlane::CtpBookSet::kNames); ++name) {
        pitlane::CtpDepthBook* b = set->ensure(name);
        expect(b && b->name() == name, "bookset full capacity bind");
        if (!b) return;
    }
    expect(set->count() == pitlane::CtpBookSet::kNames, "bookset full count");
    expect(set->name_at(0) == 1 && set->name_at(set->count() - 1) == pitlane::CtpBookSet::kNames, "bookset order");
    expect(set->ensure(1) == set->find(1), "bookset idempotent");
    expect(set->find(0) == nullptr, "bookset rejects name 0");
    expect(set->ensure(static_cast<uint32_t>(pitlane::CtpBookSet::kSlots)) == nullptr, "bookset rejects overflow");
    expect(set->name_at(-1) == 0 && set->name_at(set->count()) == 0, "bookset name_at bounds");
}

static bool sink_ok_snap(void*, const pitlane::CtpSnap&) { return true; }
static bool sink_ok_print(void*, const pitlane::CtpPrint&) { return true; }
static bool sink_no_snap(void*, const pitlane::CtpSnap&) { return false; }
static bool sink_no_print(void*, const pitlane::CtpPrint&) { return false; }

static void check_fanout() {
    pitlane::CtpFanout fan;
    int a = 1, b = 2;
    const int ia = fan.add(&a, sink_ok_snap, sink_ok_print);
    const int ib = fan.add(&b, sink_no_snap, sink_no_print);
    expect(ia == 0 && ib == 1, "fan add");

    pitlane::CtpRaw raw = make_raw();
    pitlane::CtpSnap s{};
    expect(pitlane::ctp_decode(raw, s), "fan decode");
    pitlane::CtpPrint p{};
    p.qty = 1;
    expect(fan.publish(s, &p, 1) == 1, "fan one sink ok");
    expect(fan.stats(0).snaps == 1 && fan.stats(0).prints == 1, "fan sink0 stats");
    expect(fan.stats(1).dropped == 1, "fan sink1 dropped");
    expect(fan.publish_print(p) == 1, "fan print only");
}

// Gateway-neutral market-data layer: the neutral names work directly and the
// CTP aliases resolve to the same types and values.
static void check_neutral() {
    pitlane::RawFrame raw = make_raw();
    pitlane::DepthSnap s{};
    expect(pitlane::decode_depth_snap(raw, s) && s.status == pitlane::kBookTrading, "neutral decode");
    expect(pitlane::md_px(3800.0) == 38000000 && pitlane::md_valid_px(1e300) == false, "neutral px");
    expect(pitlane::md_time_us("09:00:00", 500) == 32400500000ll, "neutral time");
    expect(pitlane::md_name_hash("rb2601") == pitlane::ctp_name_of("rb2601"), "neutral hash alias");
    expect(std::strcmp(pitlane::book_status_name(pitlane::kBookLimitUp), "limit_up") == 0, "neutral status name");
    expect(std::strcmp(pitlane::depth_event_name(pitlane::kDepthStale), "stale") == 0, "neutral event name");
    expect(sizeof(pitlane::CtpRaw) == sizeof(pitlane::RawFrame) &&
               sizeof(pitlane::CtpSnap) == sizeof(pitlane::DepthSnap),
           "ctp aliases same layout");
    pitlane::PrintBuilder pb;
    pitlane::PrintEvent prints[2]{};
    expect(pb.on_snap(s, prints, 2) == 0, "neutral builder first");
    raw.volume = 1004;
    raw.turnover = 3800000.0 + 4 * 3800.0;
    expect(pitlane::decode_depth_snap(raw, s) && pb.on_snap(s, prints, 2) == 1 && prints[0].qty == 4,
           "neutral builder delta");
    pitlane::DepthBook book;
    pitlane::DepthEvent ev = pitlane::kDepthOk;
    expect(book.apply(s, &ev) && ev == pitlane::kDepthOk, "neutral book");
    pitlane::BookView bv{};
    book.copy(bv);
    expect(bv.pre_close == s.pre_close, "neutral book keeps prev close");
    pitlane::Fanout fan;
    expect(fan.add(&pb, [](void*, const pitlane::DepthSnap&) { return true; },
                   [](void*, const pitlane::PrintEvent&) { return true; }) == 0,
           "neutral fanout add");
}

// Close-style resolution: explicit instrument override wins over the symbol
// suffix and the catalog exchange, and a bare code with no metadata is plain.
static void check_close_style() {
    pitlane::InstrumentRegistry reg;
    char path[128];
    std::snprintf(path, sizeof path, "/tmp/pitlane_instr_%ld.conf", static_cast<long>(::getpid()));
    std::FILE* f = std::fopen(path, "w");
    expect(f != nullptr, "instr conf open");
    if (f) {
        std::fputs("instrument = 1 future CNY 100 10 120000 23 close_style=split\n"
                   "instrument = 2 future CNY 100 10 120000 23 close_style=plain\n"
                   "instrument = 3 future CNY 100 10 120000 23\n",
                   f);
        std::fclose(f);
        expect(reg.load(path), "instr conf load");
        ::unlink(path);
        const pitlane::InstrSpec* s1 = reg.by_name(1);
        const pitlane::InstrSpec* s2 = reg.by_name(2);
        const pitlane::InstrSpec* s3 = reg.by_name(3);
        expect(s1 && s1->close_style_set && s1->close_style == pitlane::CloseStyle::SplitYday,
               "instr close_style split parsed");
        expect(s2 && s2->close_style_set && s2->close_style == pitlane::CloseStyle::Plain,
               "instr close_style plain parsed");
        expect(s3 && !s3->close_style_set, "instr close_style auto default");

        // Explicit override beats suffix/catalog in both directions.
        pitlane::CatalogEntry inE;
        std::snprintf(inE.exchange, sizeof inE.exchange, "SHF");
        expect(trading_ops::resolve_close_style("rb2601", s1, nullptr) == 1, "explicit split");
        expect(trading_ops::resolve_close_style("rb2601.SHF", s2, &inE) == 0, "explicit plain beats suffix/catalog");
        // Suffix and catalog exchange resolve without any product list.
        pitlane::CatalogEntry bare;
        std::snprintf(bare.exchange, sizeof bare.exchange, "SHFE");
        expect(trading_ops::resolve_close_style("rb2601.SHF", s3, nullptr) == 1, "suffix split");
        expect(trading_ops::resolve_close_style("rb2601", s3, &bare) == 1, "catalog exchange split");
        pitlane::CatalogEntry dce;
        std::snprintf(dce.exchange, sizeof dce.exchange, "DCE");
        expect(trading_ops::resolve_close_style("i2601", s3, &dce) == 0, "catalog exchange plain");
        expect(trading_ops::resolve_close_style("x2601", nullptr, nullptr) == 0, "bare unknown plain");
        expect(pitlane::exchange_split_close("INE") && !pitlane::exchange_split_close("DCE"),
               "exchange split helper");
    }
}

static void check_live() {
    pitlane::MarketBoard board;
    pitlane::MarketSnap in{};
    in.decoded = 3;
    in.books = 1;
    in.book[0].name = 7;
    in.book[0].levels = 5;
    in.book[0].bid[0].px = 10000;
    in.book[0].bid[0].qty = 12;
    in.book[0].imbalance_ppm = -500000;
    in.print_n = 1;
    in.print[0].name = 7;
    in.print[0].px = 10001;
    in.print[0].qty = 2;
    board.publish(in);

    pitlane::MarketSnap out{};
    expect(board.read(out), "live read");
    expect(out.decoded == 3 && out.books == 1, "live counters");
    expect(out.book[0].name == 7 && out.book[0].levels == 5, "live book");
    expect(out.book[0].bid[0].px == 10000 && out.book[0].bid[0].qty == 12, "live level");
    expect(out.book[0].imbalance_ppm == -500000, "live imbalance");
    expect(out.print_n == 1 && out.print[0].px == 10001, "live print");
    expect(board.version() == 2, "live version");
}

static void check_ops_caps() {
    char path[96];
    std::snprintf(path, sizeof path, "/tmp/pitlane_ops_caps_%ld.conf", static_cast<long>(::getpid()));
    std::FILE* f = std::fopen(path, "w");
    if (!f) {
        expect(false, "ops caps temp open");
        return;
    }
    std::fputs("port = 8080\nbasket_legs = 40\nbasket_slots = 99\nalgo_slots = 0\n"
               "algo_curve = 100\ncond_slots = 100\nchase_slots = 200\nnetting_rows = 10\n"
               "risk_guard = 0\nstrategy_breaker = 0\nstrategy_reject_limit = 0\nstrategy_pause_us = -5\n",
               f);
    std::fclose(f);
    pitlane::OpsPolicy pol{};
    uint16_t port = 0;
    char root[16]{};
    expect(trading_ops::load_ops_conf(path, pol, port, root, sizeof root), "ops caps conf load");
    expect(pol.basket_legs == 40, "ops caps basket_legs");
    expect(pol.basket_slots == pitlane::kOpsBasketSlotsMax, "ops caps basket_slots clamp");
    expect(pol.algo_slots == 1, "ops caps algo_slots floor");
    expect(pol.algo_curve == pitlane::kOpsCurveMax, "ops caps algo_curve clamp");
    expect(pol.cond_slots == 100, "ops caps cond_slots");
    expect(pol.chase_slots == pitlane::kOpsChaseSlotsMax, "ops caps chase_slots clamp");
    expect(pol.netting_rows == 10, "ops caps netting_rows");
    expect(pol.risk_guard == 0 && pol.strategy_breaker == 0, "ops breaker switches");
    expect(pol.strategy_reject_limit == 1, "ops breaker limit floor");
    expect(pol.strategy_pause_us == 0, "ops breaker pause floor");
    ::unlink(path);
}

static void check_breaker_conf_io() {
    char path[96];
    std::snprintf(path, sizeof path, "/tmp/pitlane_breaker_%ld.conf", static_cast<long>(::getpid()));
    std::FILE* f = std::fopen(path, "w");
    if (!f) {
        expect(false, "breaker conf temp open");
        return;
    }
    std::fputs("# keep this comment\nport = 8081\nmax_manual_qty = 77\nrisk_guard = 0\n"
               "strategy_breaker = 0\n", f);
    std::fclose(f);
    pitlane::OpsPolicy p{};
    p.risk_guard = 1;
    p.max_daily_loss = 123456;
    p.max_drawdown_ppm = 250000;
    p.max_reject_ppm = 400000;
    p.stale_tick_us = 0;
    p.strategy_breaker = 1;
    p.strategy_reject_limit = 7;
    p.strategy_pause_us = 9000000;
    expect(trading_ops::save_ops_breaker_conf(path, p), "breaker conf save");
    char text[2048]{};
    if (std::FILE* r = std::fopen(path, "r")) {
        const std::size_t n = std::fread(text, 1, sizeof text - 1, r);
        text[n] = 0;
        std::fclose(r);
    }
    expect(std::strstr(text, "# keep this comment") != nullptr, "breaker conf keeps comment");
    expect(std::strstr(text, "max_manual_qty = 77") != nullptr, "breaker conf keeps unrelated key");
    expect(std::strstr(text, "port = 8081") != nullptr, "breaker conf keeps port");
    pitlane::OpsPolicy q{};
    uint16_t port = 0;
    char root[16]{};
    expect(trading_ops::load_ops_conf(path, q, port, root, sizeof root), "breaker conf reload");
    expect(port == 8081 && q.max_manual_qty == 77, "breaker conf preserves values on reload");
    expect(q.risk_guard == 1 && q.max_daily_loss == 123456 && q.max_drawdown_ppm == 250000 &&
               q.max_reject_ppm == 400000 && q.stale_tick_us == 0 && q.strategy_breaker == 1 &&
               q.strategy_reject_limit == 7 && q.strategy_pause_us == 9000000,
           "breaker conf roundtrip");
    ::unlink(path);
    expect(trading_ops::save_ops_breaker_conf(path, p), "breaker conf create");
    pitlane::OpsPolicy created{};
    expect(trading_ops::load_ops_conf(path, created, port, root, sizeof root) &&
               created.risk_guard == 1 && created.strategy_reject_limit == 7 &&
               created.strategy_pause_us == 9000000,
           "breaker conf create roundtrip");
    ::unlink(path);
}

int main() {
    const pitlane::CounterFlags five = pitlane::counter_flags(static_cast<uint8_t>(pitlane::Style::BestFive), 0);
    const pitlane::CounterFlags rest =
        pitlane::counter_flags(static_cast<uint8_t>(pitlane::Style::BestFiveRest), 0);
    const pitlane::CounterFlags day = pitlane::counter_flags(static_cast<uint8_t>(pitlane::Style::Day), 0);
    expect(five.px == pitlane::CounterPx::Five && five.time == pitlane::CounterTime::Immediate && five.send_limit == 0,
           "five-level cancel");
    expect(rest.px == pitlane::CounterPx::Five && rest.time == pitlane::CounterTime::Day && rest.send_limit == 1,
           "five-level rest");
    expect(day.px == pitlane::CounterPx::Limit && day.time == pitlane::CounterTime::Day && day.send_limit == 1,
           "day limit");
    const pitlane::CounterFlags gtc = pitlane::counter_flags(static_cast<uint8_t>(pitlane::Style::Gtc), 0);
    expect(gtc.px == pitlane::CounterPx::Limit && gtc.time == pitlane::CounterTime::Gtc && gtc.send_limit == 1,
           "until cancel");

    // Upstream-driven seats: append-only publication, exact code lookup, and a
    // bounded request queue that refuses a code too long for the slot.
    pitlane::SeatBoard seats;
    expect(seats.add(1, "au2612") && seats.add(2, "rb2612"), "seat add");
    expect(seats.count() == 2 && seats.find_name("rb2612") == 2, "seat name");
    expect(std::strcmp(seats.find_code(1), "au2612") == 0, "seat code");
    expect(seats.find_name("missing") == 0 && seats.find_code(9)[0] == 0, "seat miss");
    // A removed seat disappears immediately and its row is reused by the next
    // upstream request, so a long session does not exhaust the fixed board.
    expect(seats.remove(2) && seats.find_name("rb2612") == 0 && seats.find_code(2)[0] == 0, "seat remove");
    expect(seats.add(2, "zn2612") && seats.find_name("zn2612") == 2 && seats.count() == 2, "seat reuse");
    pitlane::InstMap inst;
    expect(inst.add("au2612", 1) && inst.add("rb2612", 2) && inst.find("rb2612") == 2, "inst add");
    expect(inst.remove("au2612") && inst.find("au2612") == 0, "inst remove");
    expect(inst.add("zn2612", 3) && inst.find("zn2612") == 3 && inst.find("rb2612") == 2, "inst reuse");

    // Risk limits survive a restart through the sibling file.
    char risk_path[96];
    std::snprintf(risk_path, sizeof risk_path, "/tmp/pitlane_risk_%ld.conf", static_cast<long>(::getpid()));
    pitlane::RmsLimits saved{};
    saved.max_order_qty = 7;
    saved.max_order_notional = 123456;
    saved.max_pos_long = 11;
    saved.price_band_ppm = 2500;
    saved.max_orders_per_sec = 9;
    expect(trading_ops::save_risk_limits(risk_path, saved), "risk save");
    pitlane::RmsLimits loaded{};
    expect(trading_ops::load_risk_limits(risk_path, loaded) && loaded.max_order_qty == 7 &&
               loaded.max_order_notional == 123456 && loaded.max_pos_long == 11 &&
               loaded.price_band_ppm == 2500 && loaded.max_orders_per_sec == 9,
           "risk reload");
    ::unlink(risk_path);
    pitlane::SubQueue subs;
    expect(subs.push(0, 1, "zn2612"), "sub push");
    pitlane::SubReq req{};
    expect(subs.pop(req) && req.action == 1 && std::strcmp(req.code, "zn2612") == 0, "sub pop");
    expect(!subs.pop(req), "sub empty");
    char too_long[40];
    std::memset(too_long, 'x', sizeof too_long - 1);
    too_long[sizeof too_long - 1] = 0;
    expect(!subs.push(0, 1, too_long), "sub code bounded");

    // Night and day opening auctions, auction matching, CFFEX opening/closing
    // auctions, and the overnight tail all resolve from the shared ladder.
    {
        pitlane::trading::VenuePhaseCache cache;
        bool modelled = false;
        const int32_t day = 20261208;
        const auto at = [&](const char* code, uint32_t name, int32_t sec, int32_t date = 0) {
            return cache.phase_for("future", code, name, venue_stamp_us(date ? date : day, sec), &modelled);
        };
        expect(at("au2612", 1, 8 * 3600 + 56 * 60) == pitlane::PhaseKind::Auction && modelled, "night day auction");
        expect(at("au2612", 1, 8 * 3600 + 59 * 60 + 30) == pitlane::PhaseKind::AuctionMatch, "day auction matching");
        expect(at("au2612", 1, 9 * 3600) == pitlane::PhaseKind::Continuous, "day continuous");
        expect(at("au2612", 1, 20 * 3600 + 56 * 60) == pitlane::PhaseKind::Auction, "night auction");
        expect(at("au2612", 1, 20 * 3600 + 59 * 60 + 30) == pitlane::PhaseKind::AuctionMatch, "night matching");
        expect(at("au2612", 1, 21 * 3600) == pitlane::PhaseKind::Continuous, "night continuous");
        expect(at("au2612", 1, 3600) == pitlane::PhaseKind::Continuous, "night tail at 01:00");
        expect(at("au2612", 1, 3 * 3600) == pitlane::PhaseKind::Closed, "after night close");
        expect(at("IF2612", 2, 14 * 3600 + 58 * 60) == pitlane::PhaseKind::CloseAuction, "index close auction");
        expect(at("T2612", 3, 15 * 3600 + 10 * 60) == pitlane::PhaseKind::Continuous, "bond to 15:15");
        // Friday night's wrap into Saturday is still continuous for the adapter.
        expect(at("au2612", 1, 3600, 20261212) == pitlane::PhaseKind::Continuous, "Saturday tail continuous");
        expect(at("ec2612", 4, 21 * 3600) == pitlane::PhaseKind::Closed, "ec has no night session");
        // Flags used by the CTP order builder in a call auction.
        const pitlane::CounterFlags f = pitlane::phase_counter_flags(
            static_cast<uint8_t>(pitlane::Style::Immediate), static_cast<int8_t>(pitlane::PxMode::Market),
            pitlane::PhaseKind::Auction);
        expect(f.px == pitlane::CounterPx::Limit && f.time == pitlane::CounterTime::Day && f.send_limit == 1,
               "ctp auction flags force a day limit");
    }

    // A runtime sessions.conf profile pinned by instruments.conf overrides the
    // derived ladder for that numeric name (a new venue can be onboarded
    // without rebuilding the core).
    {
        char dir[96];
        std::snprintf(dir, sizeof dir, "/tmp/pitlane_phase_%d", static_cast<int>(::getpid()));
        (void)::mkdir(dir, 0755);
        char sp[160], ip[160];
        std::snprintf(sp, sizeof sp, "%s/sessions.conf", dir);
        std::snprintf(ip, sizeof ip, "%s/instruments.conf", dir);
        std::FILE* fs = std::fopen(sp, "w");
        if (fs) {
            std::fputs("profile = my-night tz=local 20:55-20:59:a 20:59-21:00:m 21:00-01:00:c\n", fs);
            std::fclose(fs);
        }
        std::FILE* fi = std::fopen(ip, "w");
        if (fi) {
            std::fputs("instrument = 7 future CNY 1 1 0 0 session=my-night\n"
                       "instrument = 8 future CNY 1 1 0 0\n",
                       fi);
            std::fclose(fi);
        }
        pitlane::trading::VenuePhaseCache cache;
        pitlane::trading::load_adapter_session_overrides(cache, dir);
        bool modelled = false;
        const int32_t day = 20261208;
        expect(cache.phase_for("future", "mystery", 7, pitlane::session_stamp_us(day, 20 * 3600 + 56 * 60),
                               &modelled) == pitlane::PhaseKind::Auction && modelled,
               "instrument session pin uses custom night auction");
        expect(cache.phase_for("future", "mystery", 7, pitlane::session_stamp_us(day, 21 * 3600)) ==
                   pitlane::PhaseKind::Continuous,
               "instrument session pin uses custom night continuous");
        expect(cache.phase_for("future", "mystery", 8, venue_stamp_us(day, 20 * 3600 + 56 * 60)) ==
                   pitlane::PhaseKind::Closed,
               "unpinned mystery stays on the day ladder");
        // A custom spec bound directly works for an adapter-owned profile too.
        pitlane::SessionProfileSpec own{};
        own.kind = pitlane::SessionProfile::Custom;
        std::snprintf(own.custom_id, sizeof own.custom_id, "own");
        own.custom_n = 1;
        own.custom[0].begin_sec = 9 * 3600;
        own.custom[0].end_sec = 10 * 3600;
        own.custom[0].kind = static_cast<uint8_t>(pitlane::PhaseKind::Continuous);
        cache.bind_profile(9, own);
        expect(cache.phase_for("future", "zzz", 9, pitlane::session_stamp_us(day, 9 * 3600 + 30 * 60)) ==
                   pitlane::PhaseKind::Continuous,
               "direct bind_profile overrides derivation");
        ::unlink(sp);
        ::unlink(ip);
        ::rmdir(dir);
    }

    // CTP InputOrder.ExchangeID must name the product exchange; options share
    // their futures product prefix and CFFEX codes are case-insensitive.
    expect(std::strcmp(pitlane::trading::ctp_exchange_of("au2612"), "SHFE") == 0, "ctp exchange au");
    expect(std::strcmp(pitlane::trading::ctp_exchange_of("au2602C600"), "SHFE") == 0, "ctp exchange au option");
    expect(std::strcmp(pitlane::trading::ctp_exchange_of("IF2612"), "CFFEX") == 0, "ctp exchange IF");
    expect(std::strcmp(pitlane::trading::ctp_exchange_of("t2612"), "CFFEX") == 0, "ctp exchange T");
    expect(std::strcmp(pitlane::trading::ctp_exchange_of("sc2601"), "INE") == 0, "ctp exchange sc");
    expect(std::strcmp(pitlane::trading::ctp_exchange_of("bc2612"), "INE") == 0, "ctp exchange bc");
    expect(std::strcmp(pitlane::trading::ctp_exchange_of("ec2604"), "INE") == 0, "ctp exchange ec");
    expect(std::strcmp(pitlane::trading::ctp_exchange_of("m2605"), "DCE") == 0, "ctp exchange m");
    expect(std::strcmp(pitlane::trading::ctp_exchange_of("TA605"), "CZCE") == 0, "ctp exchange TA");
    expect(std::strcmp(pitlane::trading::ctp_exchange_of("si2601"), "GFEX") == 0, "ctp exchange si");
    expect(std::strcmp(pitlane::trading::ctp_exchange_of("zz9999"), "") == 0, "ctp exchange unknown");

    check_decode();
    check_print_maker();
    check_book();
    check_bookset_capacity();
    check_fanout();
    check_neutral();
    check_close_style();
    check_live();
    check_ops_caps();
    check_breaker_conf_io();
    if (g_fails) {
        std::fprintf(stderr, "%d ctp checks failed\n", g_fails);
        return 1;
    }
    std::printf("ctp ok\n");
    return 0;
}
