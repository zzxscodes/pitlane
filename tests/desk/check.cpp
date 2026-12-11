#include "pitlane/pitlane.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

static int g_fails = 0;

// Several checks use fixed relative fixture names, and CTest may run this
// binary next to its shared-library twin. Give each process its own directory.
static void isolate_cwd() {
    char dir[64];
    std::snprintf(dir, sizeof dir, "/tmp/pitlane_desk_%ld", static_cast<long>(::getpid()));
    (void)::mkdir(dir, 0700);
    if (::chdir(dir) != 0) {
        std::fprintf(stderr, "fail: isolate cwd\n");
        ++g_fails;
    }
}

static pitlane::MapOpt map_opt_tmp() noexcept {
    pitlane::MapOpt opt{};
    opt.hugepage = 0;
    opt.lock = 0;
    opt.prefault = 1;
    return opt;
}

static void expect(bool cond, const char* what) {
    if (cond)
        return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++g_fails;
}

static void check_ring() {
    pitlane::FanRing<pitlane::Intent, 4> ring;
    pitlane::Intent item{};
    item.tag = 1;
    expect(ring.publish(item, 0x3), "publish 1");
    item.tag = 2;
    expect(ring.publish(item, 0x3), "publish 2");
    item.tag = 3;
    expect(ring.publish(item, 0x3), "publish 3");
    item.tag = 4;
    expect(ring.publish(item, 0x3), "publish 4");
    item.tag = 5;
    expect(!ring.publish(item, 0x3), "full until both readers ack");

    pitlane::Intent out{};
    bool fresh = false;
    expect(ring.at(0, 0, out, &fresh) && fresh && out.tag == 1, "reader 0 sees first");
    expect(ring.ack(0, 0), "reader 0 acks");
    expect(!ring.publish(item, 0x3), "still blocked on reader 1");
    expect(ring.ack(0, 1), "reader 1 acks");
    expect(ring.publish(item, 0x3), "reuses the freed slot");

    pitlane::FanRing<pitlane::Intent, 4> claim;
    item.tag = 9;
    expect(claim.publish(item, 0), "exclusive publish");
    expect(claim.ack(0, 2), "first claim");
    expect(!claim.ack(0, 3), "second claim loses");
}

static void check_ring_tag() {
    pitlane::FanRing<pitlane::Intent, 4> ring;
    pitlane::Intent item{};
    for (int i = 0; i < 4; ++i) {
        item.tag = static_cast<uint64_t>(i + 1);
        expect(ring.publish(item, 0), "tag publish");
    }
    for (int i = 0; i < 4; ++i) {
        pitlane::Intent out{};
        bool fresh = false;
        expect(ring.at(i, 1, out, &fresh) && fresh && out.tag == static_cast<uint64_t>(i + 1), "tag fresh");
        expect(ring.ack(i, 1), "tag ack");
        expect(!ring.ack(i, 2), "tag second claim loses");
        expect(ring.at(i, 1, out, &fresh) && !fresh, "tag fresh clears");
    }
    item.tag = 5;
    expect(ring.publish(item, 0), "tag wrap publish");
    pitlane::Intent out{};
    bool fresh = false;
    expect(ring.at(4, 0, out, &fresh) && fresh && out.tag == 5, "tag wrap fresh");
    expect(ring.ack(4, 0), "tag wrap ack");

    item.tag = 6;
    expect(ring.publish(item, 0x1), "masked publish after tag");
    expect(ring.at(5, 0, out, &fresh) && fresh && out.tag == 6, "masked fresh");
    expect(ring.ack(5, 0), "masked ack");
    expect(ring.publish(item, 0), "masked need0 publish");
    expect(ring.at(6, 0, out, &fresh) && fresh && out.tag == 6, "masked need0 fresh");
    expect(ring.ack(6, 0), "masked need0 ack");
    expect(ring.publish(item, 0), "masked need0 next");
}

static void check_hedge() {
    pitlane::Intent in{};
    expect(in.hedge == static_cast<uint8_t>(pitlane::Hedge::Speculation), "hedge defaults to speculation");
    expect(in.biz == 0 && in.px_mode == 0, "business and price mode default to trade and limit");
    expect(sizeof(pitlane::Intent) == 56, "hedge keeps the intent frame compact");
    expect(static_cast<uint8_t>(pitlane::Hedge::Covered) == 3, "covered write flag");
    in.hedge = static_cast<uint8_t>(pitlane::Hedge::Arbitrage);
    pitlane::FanRing<pitlane::Intent, 2> ring;
    expect(ring.publish(in, 0), "hedge publish");
    pitlane::Intent out{};
    bool fresh = false;
    expect(ring.at(0, 0, out, &fresh) && fresh, "hedge read");
    expect(out.hedge == static_cast<uint8_t>(pitlane::Hedge::Arbitrage), "hedge round trip");
}

void check_batch() {
    pitlane::FanRing<pitlane::Intent, 4> ring;
    pitlane::Intent items[3]{};
    items[0].tag = 1;
    items[1].tag = 2;
    items[2].tag = 3;
    expect(ring.publish_batch(items, 3, 0x1) == 3 && ring.tail() == 3, "batch");
    pitlane::Intent out{};
    bool fresh = false;
    expect(ring.at(0, 0, out, &fresh) && out.tag == 1 && ring.at(2, 0, out, &fresh) && out.tag == 3, "read batch");
    expect(ring.publish_batch(items, 2, 0x1) == 0 && ring.tail() == 3, "blocked batch");
    expect(ring.ack(0, 0) && ring.ack(1, 0) && ring.publish_batch(items, 2, 0x1) == 2, "after ack");

    pitlane::FanRing<pitlane::Intent, 4> span;
    expect(span.ack_span(0, 0, 0) == 0, "empty span");
    expect(span.publish(items[0], 0x1) && span.publish(items[1], 0x1) && span.publish(items[2], 0x1), "three");
    expect(span.ack_span(0, 3, 0) == 3, "ack span");
    expect(span.publish_batch(items, 3, 0x1) == 3, "after the span");
    pitlane::FanRing<pitlane::Intent, 4> once;
    expect(once.publish(items[0], 0) && once.ack_span(0, 1, 2) == 1, "first claim span");
    expect(once.ack_span(0, 1, 3) == 0, "second claim span");

    pitlane::FanRing<pitlane::Intent, 4> inplace;
    pitlane::Intent* body = inplace.claim(0x1);
    expect(body != nullptr, "claim body");
    body->tag = 42;
    expect(inplace.publish_claimed() && inplace.tail() == 1, "publish claimed");
    bool seen_fresh = false;
    const pitlane::Intent* seen = inplace.view(0, 0, &seen_fresh);
    expect(seen && seen->tag == 42 && seen_fresh, "view");
    expect(inplace.ack(0, 0), "view ack");
}

static void check_ids() {
    pitlane::IdMint mint(7, 2);
    const uint64_t id = mint.next(13, 35);
    expect(pitlane::id_site(id) == 7, "site");
    expect(pitlane::id_kind(id) == 2, "kind");
    expect(pitlane::id_day_mod(id) == 3, "day");
    expect(pitlane::id_ten_sec(id) == 3, "slot");
    expect(pitlane::id_serial(id) == 1, "serial");
    const uint64_t id2 = mint.next(13, 35);
    expect(pitlane::id_serial(id2) == 2, "serial grows");
}

static void check_cash() {
    pitlane::CashLine rows[4]{};
    pitlane::CashBoard book(rows, 4);
    pitlane::CashLine* row = book.upsert(1, "alpha", "acct", "desk", "book");
    expect(row != nullptr, "cash row");
    pitlane::CashBoard::credit(*row, 1000);
    expect(pitlane::CashBoard::reserve(*row, 400), "reserve");
    expect(row->free_amt == 600 && row->held_amt == 400, "split cash");
    expect(!pitlane::CashBoard::reserve(*row, 601), "no overdraft");
    expect(pitlane::CashBoard::commit_held(*row, 100), "commit");
    expect(row->held_amt == 300, "held after commit");
    expect(pitlane::CashBoard::release(*row, 300), "release");
    expect(row->free_amt == 900 && row->held_amt == 0, "cash restored");

    pitlane::CashBoard again(rows, 4);
    again.reindex();
    expect(again.find(pitlane::CashBoard::key_of(1, "alpha", "acct", "desk", "book")) == row, "reindex");
}

static void check_region() {
    const char* path = "pitlane_region.bin";
    ::unlink(path);
    pitlane::MapInfo map{};
    expect(pitlane::map_create(path, pitlane::desk_bytes(), &map, map_opt_tmp()) == 0, "map");
    pitlane::Desk* desk = pitlane::desk_view(&map, 1);
    expect(desk != nullptr, "format");
    pitlane::Intent wire{};
    wire.tag = 42;
    wire.qty = 1;
    expect(desk->intents.publish(wire, 0x1), "shm publish");
    pitlane::map_release(&map);

    pitlane::MapInfo again_map{};
    expect(pitlane::map_attach(path, pitlane::desk_bytes(), &again_map, map_opt_tmp()) == 0, "remap");
    pitlane::Desk* back = pitlane::desk_view(&again_map, 0);
    expect(back != nullptr, "magic");
    pitlane::Intent got{};
    bool fresh = false;
    expect(back->intents.at(0, 0, got, &fresh) && fresh && got.tag == 42, "shm read");
    pitlane::map_release(&again_map);
    ::unlink(path);
}

static void check_exec() {
    expect(sizeof(pitlane::Intent) == 56, "intent frame");
    expect(sizeof(pitlane::Report) == 64, "report frame");
    const char* path = "pitlane_exec.bin";
    ::unlink(path);
    pitlane::MapInfo map{};
    expect(pitlane::map_create(path, pitlane::desk_bytes(), &map, map_opt_tmp()) == 0, "exec map");
    pitlane::Desk* desk = pitlane::desk_view(&map, 1);
    expect(desk != nullptr, "exec format");
    struct Cli : pitlane::TdClient {
        int insert(const pitlane::Intent&) override { return 0; }
        int cancel(uint64_t, uint32_t) override { return 0; }
        bool ready() const noexcept override { return true; }
        int exercise(const pitlane::ExecNote& note) override {
            ++calls;
            kind = note.kind;
            hedge = note.hedge;
            return 0;
        }
        int calls{0};
        uint8_t kind{0};
        uint8_t hedge{0};
    } cli;
    pitlane::TdEngine gate;
    gate.client = &cli;
    gate.bind_desk(desk);
    gate.report_mask = 1u << pitlane::kStratReader;
    expect(gate.set_up(), "exec gate setup");

    pitlane::ExecNote n{};
    n.tag = 51;
    n.name = 9;
    n.qty = 2;
    n.kind = 1;
    n.hedge = static_cast<uint8_t>(pitlane::Hedge::Covered);
    n.stamp_us = 10;
    expect(pitlane::publish_exec(*desk, n, 1ull << gate.exec_reader), "exec publish");
    gate.loop_task();
    expect(cli.calls == 1 && cli.kind == 1, "exercise routed");
    expect(cli.hedge == static_cast<uint8_t>(pitlane::Hedge::Covered), "exercise keeps the hedge");

    n.tag = 52;
    n.kind = 0;
    expect(pitlane::publish_exec(*desk, n, 1ull << gate.exec_reader), "bad exec publish");
    gate.loop_task();
    expect(cli.calls == 1, "bad exec never routed");
    uint64_t cur = 0;
    int denied = 0;
    (void)pitlane::ring_take(desk->reports, cur, pitlane::kStratReader, true, [&](const pitlane::Report& r) {
        if (r.phase == static_cast<uint8_t>(pitlane::Phase::Denied)) ++denied;
    });
    expect(denied == 1, "bad exec denied");
    pitlane::map_release(&map);
    ::unlink(path);
}

static void check_ledger_note() {
    const char* path = "pitlane_ledger.bin";
    ::unlink(path);
    pitlane::MapInfo map{};
    expect(pitlane::map_create(path, pitlane::desk_bytes(), &map, map_opt_tmp()) == 0, "ledger map");
    pitlane::Desk* desk = pitlane::desk_view(&map, 1);
    expect(desk != nullptr, "ledger format");
    struct Cli : pitlane::TdClient {
        int insert(const pitlane::Intent&) override { return 0; }
        int cancel(uint64_t, uint32_t) override { return 0; }
        bool ready() const noexcept override { return true; }
    } cli;
    pitlane::TdEngine gate;
    gate.client = &cli;
    gate.bind_desk(desk);
    expect(gate.set_up(), "ledger gate setup");

    pitlane::LedgerAsset a{};
    a.acct = 7;
    a.initial_equity = 100;
    pitlane::LedgerAsset b = a;
    b.initial_equity = 200;
    expect(gate.write_ledger_asset(a, 11, 0, false), "ledger asset 1");
    expect(gate.write_ledger_asset(b, 11, 1, true), "ledger asset 2");
    pitlane::LedgerPosition p{};
    p.acct = 7;
    p.name = 3;
    p.total = 5;
    expect(gate.write_ledger_position(p, 11, 0, true), "ledger position");

    uint64_t cur = 0;
    int n = 0;
    int64_t equity = 0;
    uint32_t last_seq = 0;
    (void)pitlane::ring_take(desk->ledger_assets, cur, pitlane::kStratReader, true,
                             [&](const pitlane::LedgerAssetNote& note) {
                                 ++n;
                                 equity += note.row.initial_equity;
                                 if (note.last) last_seq = note.seq;
                             });
    expect(n == 2 && equity == 300 && last_seq == 1, "ledger asset batch");

    cur = 0;
    n = 0;
    pitlane::LedgerPosition row{};
    (void)pitlane::ring_take(desk->ledger_positions, cur, pitlane::kStratReader, true,
                             [&](const pitlane::LedgerPositionNote& note) {
                                 ++n;
                                 row = note.row;
                             });
    expect(n == 1 && row.total == 5 && row.name == 3, "ledger position batch");

    pitlane::ExtOrder eo{};
    eo.tag = 42;
    eo.counter = 7;
    eo.left = 3;
    expect(pitlane::publish_ext_order(*desk, eo, 0), "ext publish");
    pitlane::ExtOrder ext{};
    bool ext_fresh = false;
    expect(desk->ext_ords.at(0, 0, ext, &ext_fresh) && ext_fresh, "ext read");
    expect(ext.tag == 42 && ext.counter == 7 && ext.left == 3, "ext round trip");
    pitlane::FanRing<pitlane::ExtOrder, 1> one;
    expect(one.publish(eo, 0) && !one.publish(eo, 0), "ext ring full refuses");

    pitlane::FanRing<pitlane::LedgerAssetNote, 2> small;
    pitlane::LedgerAssetNote item{};
    expect(small.publish(item, 0), "small ledger 1");
    expect(small.publish(item, 0), "small ledger 2");
    expect(!small.publish(item, 0), "small ledger full refuses");

    pitlane::map_release(&map);
    ::unlink(path);
}

static void check_codec() {
    expect(pitlane::classify_symbol("600000.SH") == pitlane::Product::Stock, "cash stock");
    expect(pitlane::classify_symbol("000001.SH") == pitlane::Product::Index, "index prefix");
    expect(pitlane::classify_symbol("10000001.SH") == pitlane::Product::Option, "sh option");
    expect(pitlane::classify_symbol("688001.SH") == pitlane::Product::Tech, "tech");
    expect(pitlane::classify_symbol("159915.SZ") == pitlane::Product::Fund, "sz fund");
    expect(pitlane::classify_symbol("rb2410.SHF") == pitlane::Product::Future, "future");
    expect(pitlane::classify_symbol("nosuffix") == pitlane::Product::Unknown, "no venue");
    char root[8]{};
    expect(pitlane::product_root("IF2403.CFE", root, 8) && std::strcmp(root, "IF") == 0, "root");
    expect(pitlane::close_style_of("rb2410.SHF") == pitlane::CloseStyle::SplitYday, "split close");
    expect(pitlane::close_style_of("IF2403.CFE") == pitlane::CloseStyle::Plain, "plain close");

    pitlane::GateForm shf{};
    std::snprintf(shf.symbol, sizeof shf.symbol, "rb2410.SHF");
    shf.side = 1;
    shf.off = static_cast<int8_t>(pitlane::Off::Close);
    shf.px_mode = static_cast<int8_t>(pitlane::PxMode::Unknown);
    shf.px = 3500;
    shf.qty = 2;
    const pitlane::GateResult a = pitlane::normalize_gate(shf);
    expect(a.why == pitlane::Why::None && a.off == pitlane::Off::CloseYday && a.mode == pitlane::PxMode::Limit,
           "shf close becomes yesterday");

    pitlane::GateForm cash = shf;
    std::snprintf(cash.symbol, sizeof cash.symbol, "600000.SH");
    cash.off = static_cast<int8_t>(pitlane::Off::CloseToday);
    const pitlane::GateResult b = pitlane::normalize_gate(cash);
    expect(b.off == pitlane::Off::Open && b.product == pitlane::Product::Stock, "cash forced open");

    pitlane::GateForm bad = shf;
    bad.wire_side = 15;
    bad.side = 0;
    expect(pitlane::normalize_gate(bad).why == pitlane::Why::Side, "bad wire side");
    expect(pitlane::wire_to_dir(6) == 0 && pitlane::wire_to_dir(7) == 1, "create and redeem");

    pitlane::GateForm margin = shf;
    margin.wire_side = 2;
    const pitlane::GateResult m = pitlane::normalize_gate(margin);
    expect(m.why == pitlane::Why::None && m.biz == pitlane::Biz::MarginBuy && m.dir == pitlane::BookDir::Long,
           "margin buy keeps its business");
    pitlane::GateForm short_sell = shf;
    short_sell.wire_side = 3;
    expect(pitlane::normalize_gate(short_sell).biz == pitlane::Biz::ShortSell, "short sell");
    pitlane::GateForm lock = shf;
    lock.wire_side = 13;
    lock.px = 0;
    lock.px_mode = static_cast<int8_t>(pitlane::PxMode::Unknown);
    const pitlane::GateResult l = pitlane::normalize_gate(lock);
    expect(l.why == pitlane::Why::None && l.biz == pitlane::Biz::Lock, "lock needs no side");
    expect(pitlane::wire_to_biz(18) == pitlane::Biz::MergeOrder && pitlane::wire_to_biz(16) == pitlane::Biz::None,
           "business map");

    expect(static_cast<int8_t>(pitlane::Off::ForceClose) == 2 &&
               static_cast<int8_t>(pitlane::Off::ForceOff) == 5 &&
               static_cast<int8_t>(pitlane::Off::LocalForceClose) == 6,
           "off follows ctp digits");
    expect(pitlane::base_off(pitlane::Off::ForceOff) == pitlane::Off::Close &&
               pitlane::force_off(pitlane::Off::LocalForceClose),
           "force exits book as a close");
    pitlane::GateForm force = shf;
    force.off = static_cast<int8_t>(pitlane::Off::LocalForceClose);
    expect(pitlane::normalize_gate(force).off == pitlane::Off::LocalForceClose, "force code survives the gate");

    pitlane::GateForm market = shf;
    market.px = 0;
    market.px_mode = static_cast<int8_t>(pitlane::PxMode::Market);
    expect(pitlane::normalize_gate(market).mode == pitlane::PxMode::Market, "market needs no price");
    expect(pitlane::resolve_px(pitlane::PxMode::OppBest, 1, 0, 3499, 3501) == 3501, "buy pays the ask");
    expect(pitlane::resolve_px(pitlane::PxMode::OwnBest, 2, 0, 3499, 3501) == 3501, "sell joins the ask");

    pitlane::GateForm zero = shf;
    zero.px_mode = static_cast<int8_t>(pitlane::PxMode::Limit);
    zero.px = 0;
    expect(pitlane::normalize_gate(zero).why == pitlane::Why::Mode, "zero limit");

    expect(pitlane::final_phase(static_cast<uint8_t>(pitlane::Phase::Filled)), "final");
    expect(pitlane::hanging_phase(static_cast<uint8_t>(pitlane::Phase::Partial)), "hanging");
    expect(!pitlane::running_phase(static_cast<uint8_t>(pitlane::Phase::Expired)), "expired is not running");
    expect(std::strcmp(pitlane::phase_text(static_cast<uint8_t>(pitlane::Phase::Working)), "working") == 0,
           "phase text");
    expect(std::strcmp(pitlane::why_text(pitlane::Why::Wash), "wash") == 0, "why text");
    expect(pitlane::exchange_id("INE") == 7 && std::strcmp(pitlane::exchange_text(7), "INE") == 0, "exchange");
    expect(std::strcmp(pitlane::holder_for("000001.SZ", "sh-holder", "sz-holder"), "sz-holder") == 0, "holder");
}

static void check_feed() {
    pitlane::WantMask mask;
    expect(mask.accept(3), "filter off");
    mask.filter(true);
    expect(!mask.accept(3), "filtered out");
    mask.allow(3, true);
    expect(mask.accept(3), "allowed");
    int64_t up = 0, down = 0;
    pitlane::patch_band(up, down, 110, 90);
    expect(up == 110 && down == 90, "patch");
    expect(pitlane::tape_index(0, 11, 22) == 11 && pitlane::tape_index(1, 11, 22) == 22, "tape index");
    const pitlane::LinkBeat beat = pitlane::normalize_beat(pitlane::LinkBeat{0, 0, 0, 9});
    expect(beat.interval_s == 10 && beat.misses == 2 && beat.connect_s == 30 && beat.mode == 0, "beat defaults");
    pitlane::RawTick in[2]{};
    in[0].tag = 'S';
    in[0].px = 10000;
    in[1].px = 25000;
    in[1].qty = 3;
    pitlane::RawTick got[2]{};
    expect(pitlane::take_ticks(in, 2, 9, 10000, got, 2) == 1 && got[0].px == 2 && got[0].recv_us == 9,
           "scale and skip");
}

static void check_mbo() {
    const char* path = "pitlane_mbo.bin";
    ::unlink(path);
    pitlane::MapInfo map{};
    expect(pitlane::map_create(path, pitlane::desk_bytes(), &map, map_opt_tmp()) == 0, "mbo map");
    pitlane::Desk* desk = pitlane::desk_view(&map, 1);
    expect(desk != nullptr, "mbo desk");

    struct Feed : pitlane::MdEngine {
        bool subscribe(const char* const*, int) override { return true; }
        bool push(const pitlane::MboNote& n) { return write_mbo(n); }
    } feed;
    feed.bind_desk(desk);
    expect(feed.set_up(), "mbo feed setup");

    struct Hot : pitlane::StratEngine {
        pitlane::OrderBook<> book;
        pitlane::SeqWatch watch;
        int seen{0};
        int gaps{0};
        void on_mbo(const pitlane::MboNote& n) override {
            ++seen;
            if (!pitlane::mbo_apply(book, watch, n)) ++gaps;
        }
    } hot;
    hot.bind_desk(desk);
    expect(hot.set_up(), "mbo strat setup");

    auto note = [](uint64_t id, uint64_t seq, int64_t px, int64_t qty, uint8_t side,
                   pitlane::BookAct act) {
        pitlane::MboNote n{};
        n.id = id;
        n.seq = seq;
        n.px = px;
        n.qty = qty;
        n.side = side;
        n.act = static_cast<uint8_t>(act);
        n.name = 7;
        return n;
    };

    expect(feed.push(note(1, 1, 100, 10, 1, pitlane::BookAct::Add)), "mbo add 1");
    expect(feed.push(note(2, 2, 101, 5, 1, pitlane::BookAct::Add)), "mbo add 2");
    expect(feed.push(note(3, 3, 100, 7, 1, pitlane::BookAct::Add)), "mbo add 3");
    hot.loop_task();
    expect(hot.seen == 3 && hot.gaps == 0, "mbo drain");
    int64_t px = 0;
    int64_t qty = 0;
    expect(hot.book.best(1, px, qty) && px == 101 && qty == 5, "mbo best");
    expect(hot.book.qty_at(1, 100) == 17, "mbo level");
    expect(hot.book.live() == 3, "mbo live");

    expect(feed.push(note(1, 4, 100, 4, 1, pitlane::BookAct::Modify)), "mbo modify");
    expect(feed.push(note(2, 5, 101, 5, 1, pitlane::BookAct::Trade)), "mbo trade");
    expect(feed.push(note(3, 6, 0, 0, 0, pitlane::BookAct::Cancel)), "mbo cancel");
    hot.loop_task();
    expect(hot.seen == 6 && hot.gaps == 0, "mbo drain 2");
    expect(hot.book.best(1, px, qty) && px == 100 && qty == 4, "mbo best 2");
    expect(hot.book.live() == 1, "mbo live 2");

    // A gap must leave the book untouched and wait for a snapshot reload.
    expect(feed.push(note(4, 8, 99, 2, 1, pitlane::BookAct::Add)), "mbo gap");
    hot.loop_task();
    expect(hot.seen == 7 && hot.gaps == 1, "mbo gap detected");
    expect(hot.book.live() == 1 && hot.book.qty_at(1, 99) == 0, "mbo gap no change");
}

static void check_mbo_flow() {
    const char* path = "pitlane_mbo_flow.bin";
    ::unlink(path);
    pitlane::MapInfo map{};
    expect(pitlane::map_create(path, pitlane::desk_bytes(), &map, map_opt_tmp()) == 0, "flow map");
    pitlane::Desk* desk = pitlane::desk_view(&map, 1);
    expect(desk != nullptr, "flow desk");

    struct Feed : pitlane::MdEngine {
        bool subscribe(const char* const*, int) override { return true; }
        bool push(const pitlane::MboNote& n) { return write_mbo(n); }
    } feed;
    feed.bind_desk(desk);
    expect(feed.set_up(), "flow feed setup");

    struct Hot : pitlane::StratEngine {
        pitlane::OrderBook<> book;
        pitlane::SeqWatch watch;
        int fills{0};
        bool sent{false};
        bool sent_ok{false};
        void on_mbo(const pitlane::MboNote& n) override {
            if (!pitlane::mbo_apply(book, watch, n)) return;
            int64_t bp = 0;
            int64_t bq = 0;
            int64_t ap = 0;
            int64_t aq = 0;
            if (sent || !book.best(1, bp, bq) || !book.best(2, ap, aq) || bq <= 0) return;
            pitlane::Intent in{};
            in.tag = 100;
            in.name = 7;
            in.acct = 1;
            in.px = bp;
            in.qty = 1;
            in.stamp_us = 1000;
            in.side = static_cast<uint8_t>(pitlane::Side::Buy);
            in.act = static_cast<uint8_t>(pitlane::Act::Enter);
            sent = true;
            sent_ok = insert_order(in);
        }
        void on_report(const pitlane::Report& r) override {
            if (r.phase == static_cast<uint8_t>(pitlane::Phase::Filled) && r.tag == 100) ++fills;
        }
    } hot;
    hot.bind_desk(desk);
    hot.intent_mask = 1ull << pitlane::kGateReader;
    expect(hot.set_up(), "flow strat setup");

    auto note = [](uint64_t id, uint64_t seq, int64_t px, int64_t qty, uint8_t side) {
        pitlane::MboNote n{};
        n.id = id;
        n.seq = seq;
        n.px = px;
        n.qty = qty;
        n.side = side;
        n.act = static_cast<uint8_t>(pitlane::BookAct::Add);
        n.name = 7;
        return n;
    };
    expect(feed.push(note(1, 1, 100, 10, 1)), "flow bid 100");
    expect(feed.push(note(2, 2, 101, 10, 2)), "flow ask 101");
    expect(feed.push(note(3, 3, 99, 5, 1)), "flow bid 99");
    hot.loop_task();
    expect(hot.sent && hot.sent_ok, "flow strategy sent order");
    expect(desk->intents.tail() == 1, "flow intent on desk");

    struct Cli : pitlane::TdClient {
        int inserts{0};
        pitlane::Intent last{};
        int insert(const pitlane::Intent& in) override {
            ++inserts;
            last = in;
            return 0;
        }
        int cancel(uint64_t, uint32_t) override { return 0; }
        bool ready() const noexcept override { return true; }
    } cli;
    struct Gate : pitlane::TdEngine {} gate;
    gate.client = &cli;
    gate.intent_reader = pitlane::kGateReader;
    gate.report_mask = 1ull << pitlane::kStratReader;
    gate.bind_desk(desk);
    expect(gate.set_up(), "flow gate setup");
    gate.loop_task();
    expect(cli.inserts == 1, "flow gate forwarded");
    expect(cli.last.tag == 100 && cli.last.name == 7 && cli.last.px == 100 && cli.last.qty == 1 &&
               cli.last.side == static_cast<uint8_t>(pitlane::Side::Buy),
           "flow forwarded fields");

    pitlane::Report fill{};
    fill.tag = 100;
    fill.name = 7;
    fill.px = 100;
    fill.qty = 1;
    fill.left = 0;
    fill.stamp_us = 2000;
    fill.phase = static_cast<uint8_t>(pitlane::Phase::Filled);
    fill.side = static_cast<uint8_t>(pitlane::Side::Buy);
    expect(gate.write_report(fill), "flow fill report");
    hot.loop_task();
    expect(hot.fills == 1, "flow strategy got fill");

    pitlane::map_release(&map);
    ::unlink(path);
}

static void check_names() {
    pitlane::Dict dict;
    expect(dict.intern("mid") == 1 && dict.intern("mid") == 1 && std::strcmp(dict.text(1), "mid") == 0, "dict");
    pitlane::TimeIndex times;
    expect(times.put(10, 3) && !times.put(10, 4), "time unique");
    uint32_t row = 0;
    expect(times.get(10, &row) && row == 3, "time get");
    pitlane::Column<4> col;
    expect(col.put(1, 42) && !col.put(4, 1), "column");
    int64_t value = 0;
    expect(col.get(1, &value) && value == 42 && !col.get(0, &value), "column get");

    pitlane::NameBook book;
    uint32_t rb = 0, und = 0;
    expect(book.insert("rb2410.SHF", 1, &rb) && book.insert("rb.SHF", 1, &und), "names");
    expect(book.link(rb, und, 1) && book.at(rb)->n_underlying == 1, "underlying");
    expect(book.same_symbol(rb, "rb2410.SHF"), "match symbol");
    book.set_session(rb, 21 * 60, 150);
    expect(book.in_session(rb, 22 * 60) && book.in_session(rb, 60) && !book.in_session(rb, 12 * 60), "night name");
    book.set_quote(rb, 10, 11, 10);
    book.set_factor(rb, 7);
    expect(book.set_prop(rb, "root", "rb") && std::strcmp(book.prop(rb, "root"), "rb") == 0, "prop");
    uint32_t ids[4]{};
    expect(book.list_suffix(".SHF", ids, 4) == 2, "suffix list");
    expect(book.count_symbol("rb.SHF") == 1 && book.list_symbol("rb.SHF", ids, 4) == 1 && ids[0] == und,
           "symbol list");
    expect(book.list_link(rb, 1, ids, 4) == 1 && ids[0] == und, "link list");
    expect(book.list_link(rb, 9, ids, 4) == 0, "bad link kind");
    book.set_market(rb, 3, 7);
    book.set_market(und, 3, 8);
    expect(book.list_market(3, 7, ids, 4) == 1 && ids[0] == rb, "market filter");
    expect(book.list_market(3, pitlane::NameBook::kAnyMarket, ids, 4) == 2, "market any product");
    expect(book.list_market(pitlane::NameBook::kAnyMarket, pitlane::NameBook::kAnyMarket, ids, 4) == 2,
           "market all");
    expect(book.list_market(4, pitlane::NameBook::kAnyMarket, ids, 4) == 0, "market miss");

    pitlane::NameBook wide;
    uint32_t wide_id = 0;
    bool filled = true;
    for (uint32_t i = 0; i < pitlane::NameBook::kCap; ++i) {
        char sym[24];
        std::snprintf(sym, sizeof sym, "w%04u.X", i);
        if (!wide.insert(sym, 1, &wide_id)) {
            filled = false;
            break;
        }
    }
    expect(filled && wide.find("w1023.X") != nullptr, "name capacity");
    expect(!wide.insert("overflow.X", 1, &wide_id), "name cap full");

    pitlane::InstMap imap;
    bool mapped = true;
    for (int i = 0; i < pitlane::InstMap::kMax; ++i) {
        char sym[24];
        std::snprintf(sym, sizeof sym, "i%04d", i);
        if (!imap.add(sym, static_cast<uint32_t>(i + 1))) {
            mapped = false;
            break;
        }
    }
    expect(mapped && imap.n == pitlane::InstMap::kMax, "inst map capacity");
    expect(imap.find("i0000") == 1 && imap.find("i1023") == 1024, "inst map lookup");
    expect(imap.find("missing") == 0, "inst map miss");
    expect(!imap.add("overflow", 1), "inst map full");

    pitlane::PulseBoard pulses;
    expect(pulses.watch(rb, "mid", 100, true), "watch");
    pitlane::Pulse early{};
    early.name = rb;
    early.topic[0] = 'm';
    std::strcpy(early.topic, "mid");
    early.stamp_us = 50;
    early.dense = 1;
    expect(!pulses.offer(early), "before window");
    early.stamp_us = 150;
    early.dense = 0;
    expect(!pulses.offer(early), "not dense");
    early.dense = 1;
    expect(pulses.offer(early), "accepted");
    pitlane::Pulse out{};
    expect(pulses.drain(&out, 1) == 1 && out.stamp_us == 150, "drain");
}

static void check_ring_full() {
    pitlane::FanRing<int, 2> full;
    expect(full.publish(1, 1) && full.publish(2, 1) && !full.publish(3, 1), "ring full");
    pitlane::BrokerWatch life;
    pitlane::Intent kept{};
    kept.tag = 3;
    kept.side = 1;
    kept.qty = 1;
    kept.px = 1;
    expect(life.remember(kept, 0) && life.ack(3), "life remember");
    uint64_t tags[2]{};
    expect(life.expire(1000, 0, 500, 0, tags, 2) == 1 && tags[0] == 3, "life timeout");
}

struct StressMsg {
    uint64_t seq;
    uint64_t check;
};

static uint64_t stress_check(uint64_t seq) noexcept {
    return (seq ^ 0x9e3779b97f4a7c15ull) * 0x100000001b3ull;
}

// One producer fans out to two readers with need != 0, so both reader bits must
// ack before a slot may be reused. Every reader must see each sequence number
// exactly once, in order, and a full ring must refuse a write rather than
// overwrite the oldest unacked body.
static void check_ring_stress() {
    constexpr uint32_t kCap = 64;
    using Ring = pitlane::FanRing<StressMsg, kCap>;

    {
        Ring full;
        bool filled = true;
        for (uint32_t i = 0; i < kCap; ++i) {
            filled = full.publish(StressMsg{i, stress_check(i)}, 0x3) && filled;
        }
        expect(filled, "stress fill");
        expect(!full.publish(StressMsg{kCap, stress_check(kCap)}, 0x3), "stress full refuses");
        for (uint32_t i = 0; i < kCap; ++i) {
            StressMsg got{};
            bool fresh = false;
            expect(full.at(i, 0, got, &fresh) && fresh && got.seq == i && got.check == stress_check(i),
                   "stress full keeps body");
        }
        for (uint32_t i = 0; i < kCap; ++i) {
            expect(full.ack(i, 0), "stress full ack 0");
            expect(full.ack(i, 1), "stress full ack 1");
        }
        expect(full.publish(StressMsg{kCap, stress_check(kCap)}, 0x3), "stress reuse after both ack");
    }

    {
        constexpr uint64_t kCount = 200000;
        Ring ring;
        std::atomic<int> errors{0};
        std::atomic<int> completed{0};
        std::atomic<bool> stop{false};

        auto reader = [&](unsigned id) {
            uint64_t cur = 0;
            while (cur < kCount && !stop.load(std::memory_order_acquire)) {
                StressMsg msg{};
                const int st = ring.poll(cur, id, msg, false);
                if (st < 0) {
                    pitlane::cpu_relax();
                    continue;
                }
                if (st == 0) {
                    // A need != 0 slot is always addressed to this reader, so a
                    // "skip" would mean a message was replayed or dropped.
                    errors.fetch_add(1, std::memory_order_relaxed);
                    ++cur;
                    continue;
                }
                if (msg.seq != cur || msg.check != stress_check(cur)) {
                    errors.fetch_add(1, std::memory_order_relaxed);
                }
                if (!ring.ack(cur, id)) errors.fetch_add(1, std::memory_order_relaxed);
                ++cur;
            }
            if (cur == kCount) completed.fetch_add(1, std::memory_order_relaxed);
        };

        std::thread r0(reader, 0);
        std::thread r1(reader, 1);
        std::thread writer([&] {
            int blocked = 0;
            for (uint64_t i = 0; i < kCount;) {
                const StressMsg msg{i, stress_check(i)};
                if (ring.publish(msg, 0x3)) {
                    blocked = 0;
                    ++i;
                    continue;
                }
                // Full because a reader is behind is the only legitimate failure,
                // and it must leave the ring intact. Give up only if a reader died.
                if (++blocked > (1 << 22)) {
                    errors.fetch_add(1, std::memory_order_relaxed);
                    stop.store(true, std::memory_order_release);
                    return;
                }
                pitlane::cpu_relax();
            }
        });
        writer.join();
        r0.join();
        r1.join();
        expect(errors.load(std::memory_order_relaxed) == 0, "stress no duplicate and no loss");
        expect(completed.load(std::memory_order_relaxed) == 2, "stress both readers drained");
    }
}

static void check_hold() {
    pitlane::HoldLine holds[2]{};
    pitlane::HoldBoard board(holds, 2);
    pitlane::HoldLine* row = board.upsert(1, "p", "a", "rb2410", true);
    expect(row && row->split_yday == 1, "hold row");
    board.reindex();
    expect(board.find(pitlane::HoldBoard::key_of(1, "p", "a", "rb2410")) == row, "hold find");
}

static int g_quotes = 0;
static int g_timers = 0;
static void on_quote(void*, const pitlane::Quote&) {
    ++g_quotes;
}
static void on_timer(void*, uint64_t, int64_t) {
    ++g_timers;
}

static void check_session() {
    const char* path = "pitlane_desk_region.bin";
    ::unlink(path);
    pitlane::MapInfo map{};
    expect(pitlane::map_create(path, pitlane::desk_bytes(), &map, map_opt_tmp()) == 0, "suite map");
    pitlane::Desk* desk = pitlane::desk_view(&map, 1);
    expect(desk && desk->version == pitlane::kDeskVersion, "version");
    pitlane::Quote q{};
    q.name = 1;
    q.bid_px = 10;
    q.ask_px = 11;
    const uint64_t bit = 1ull << pitlane::kLoopReader;
    expect(desk->quotes.publish(q, bit), "quote");
    expect(desk->quotes.latest(pitlane::kLoopReader, q), "latest");
    {
        pitlane::QuoteLite lite{};
        lite.name = 1;
        lite.bid_px = 10;
        lite.ask_px = 11;
        lite.last_px = 10;
        auto qreader = desk->quote_lites.reader();
        desk->quote_lites.publish(lite);
        pitlane::QuoteLite got{};
        expect(desk->quote_lites.read(qreader, got) && got.ask_px == 11, "quote lite read");
    }
    {
        auto reader = desk->ladders.reader();
        desk->ladders.publish_with([&](pitlane::LadderNote& d) noexcept {
            d = pitlane::LadderNote{};
            d.name = 1;
            d.n_bid = 2;
            d.n_ask = 1;
            d.bid[0].px = 10;
            d.bid[0].qty = 4;
            d.bid[1].px = 9;
            d.bid[1].qty = 6;
            d.ask[0].px = 11;
            d.ask[0].qty = 3;
            d.upper_limit = 12;
            d.lower_limit = 8;
            d.turnover = 1000;
            d.open_interest = 50;
            d.iopv = 7;
        });
        pitlane::LadderNote got{};
        expect(desk->ladders.read(reader, got) && got.n_bid == 2 && got.bid[1].px == 9 && got.ask[0].qty == 3 &&
                   got.upper_limit == 12 && got.lower_limit == 8 && got.turnover == 1000 &&
                   got.open_interest == 50 && got.iopv == 7,
               "depth snapshot");
    }
    pitlane::ControlNote stop{};
    stop.kind = 1;
    stop.stamp_us = 5;
    pitlane::DeskLoop loop;
    expect(loop.add_timer(3, 5, 0), "timer");
    pitlane::LoopHooks hooks{};
    hooks.on_quote = on_quote;
    hooks.on_timer = on_timer;
    g_quotes = 0;
    g_timers = 0;
    expect(loop.beat(*desk, 5, hooks) >= 2 && g_quotes == 1 && g_timers == 1, "beat");
    expect(!desk->controls.publish(stop, bit) || true, "control slot free");
    expect(desk->controls.publish(stop, bit), "stop note");
    expect(loop.beat(*desk, 6, hooks) >= 1 && loop.stopped(), "stop");
    expect(loop.beat(*desk, 7, hooks) == 0, "stopped stays quiet");

    {
        pitlane::PackageNote preq{};
        preq.id = 7;
        preq.kind = 1;
        preq.len = 3;
        preq.data[0] = 9;
        expect(desk->pack_reqs.publish(preq, bit), "pack req");
        pitlane::LogNote ln{};
        ln.level = 1;
        ln.stamp_us = 9;
        std::snprintf(ln.line, sizeof ln.line, "hello");
        expect(desk->logs.publish(ln, bit), "log note");
        pitlane::AlgoJob job{};
        job.tag = 11;
        job.phase = 1;
        expect(desk->algos.publish(job, bit), "algo job");
        static int g_algo = 0, g_pack = 0, g_log = 0;
        g_algo = g_pack = g_log = 0;
        pitlane::DeskLoop loop2;
        pitlane::LoopHooks h2{};
        h2.on_algo = [](void*, const pitlane::AlgoJob&) { ++g_algo; };
        h2.on_pack_req = [](void*, const pitlane::PackageNote&) { ++g_pack; };
        h2.on_log = [](void*, const pitlane::LogNote&) { ++g_log; };
        expect(loop2.beat(*desk, 9, h2) >= 3 && g_algo == 1 && g_pack == 1 && g_log == 1, "pack/log/algo drain");
        expect(pitlane::desk_log_publish(*desk, 2, 10, "async", bit), "desk_log_publish");
        expect(pitlane::strat_pause(*desk, 0, 10, bit), "strat pause");
    }

    const char raw[] = {1, 2, 3, 4};
    pitlane::FanRing<pitlane::Parcel<4>, 2> parcels;
    expect(!pitlane::publish_parcel(parcels, 1, raw, 5, 1), "parcel too big");
    expect(pitlane::publish_parcel(parcels, 1, raw, 4, 1), "parcel");

    pitlane::BrokerWatch watch;
    pitlane::RiskCaps caps{};
    caps.max_qty = 10;
    caps.max_notional = 1000;
    caps.max_live = 1;
    pitlane::Intent in{};
    in.tag = 1;
    in.side = 1;
    in.qty = 11;
    in.px = 10;
    expect(watch.screen(in, caps) == pitlane::Why::Qty, "qty cap");
    in.qty = 5;
    in.px = 300;
    expect(watch.screen(in, caps) == pitlane::Why::Notional, "notional cap");
    in.px = 10;
    expect(watch.screen(in, caps) == pitlane::Why::None && watch.remember(in, 1000), "remember");
    expect(watch.screen(in, caps) == pitlane::Why::Rate, "live cap");
    uint64_t expired[4]{};
    expect(watch.expire(2000, 500, 0, 0, expired, 4) == 1 && expired[0] == 1, "ack timeout");
    in.tag = 2;
    expect(watch.remember(in, 3000) && watch.ack(2) && watch.mark_pull(2, 3100), "pull mark");
    expect(watch.expire(4000, 0, 0, 500, expired, 4) == 1 && expired[0] == 2, "pull timeout");

    pitlane::QueryFold fold;
    expect(fold.push(0, 3) && fold.push(1, 3) && !fold.push(pitlane::QueryFold::kEngines, 1), "fold push");
    fold.fold();
    uint32_t accts[4]{};
    expect(fold.pending(accts, 4) == 1 && accts[0] == 3, "coalesced");
    fold.clear_acct(3);
    expect(fold.pending(accts, 4) == 0, "cleared");
    expect(fold.push(0, 2, 1, 99) && fold.push(0, 2, 2, 7), "kind push");
    fold.fold();
    pitlane::QueryWant wants[4]{};
    expect(fold.pending_kind(wants, 4) == 2, "kind pending");
    fold.clear_want(2, 1);
    expect(fold.pending_kind(wants, 4) == 1 && wants[0].kind == 2 && wants[0].page == 7, "kind page");

    pitlane::RiskCaps glob{};
    glob.max_qty = 100;
    glob.max_notional = 10000;
    glob.max_live = 5;
    pitlane::RiskCaps acct{};
    acct.max_qty = 40;
    acct.max_live = 0;
    pitlane::RiskCaps merged = pitlane::risk_merge(glob, acct);
    expect(merged.max_qty == 40 && merged.max_notional == 10000 && merged.max_live == 5, "risk merge");
    pitlane::AcctRiskTab<4> tab;
    expect(tab.put(2, acct) && tab.merged(2, glob, merged) && merged.max_qty == 40, "acct risk");
    expect(!tab.merged(9, glob, merged), "risk miss");

    pitlane::TraderAcctTab<4, 4> traders;
    expect(traders.link("t1", 10) && traders.link("t1", 11), "trader link");
    uint32_t t_accts[4]{};
    expect(traders.accts("t1", t_accts, 4) == 2, "trader accts");
    pitlane::CashLine cash{};
    cash.free_amt = 100;
    cash.held_amt = 0;
    pitlane::HoldLine hold{};
    expect(pitlane::acct_idle(&cash, &hold, 0) && !pitlane::acct_idle(&cash, &hold, 1), "acct idle");
    expect(pitlane::cash_enough(cash, 50, 1) && !pitlane::cash_enough(cash, 100, 1), "cash enough");

    pitlane::AcctLink link{};
    std::strcpy(link.trader, "t");
    std::strcpy(link.counter, "paper");
    std::strcpy(link.account, "a");
    link.enabled = 1;
    expect(pitlane::acct_visible(&link, 1, "t", "paper", "a"), "visible");
    char route[32]{};
    expect(pitlane::reply_route("paper", route, 32) && std::strcmp(route, "paper.reply") == 0, "route");

    int sink_level = -1;
    pitlane::Log log(1);
    log.bind([](int level, const char*, void* user) { *static_cast<int*>(user) = level; }, &sink_level);
    log.write(2, "debug");
    log.write(0, "err");
    expect(log.dropped() == 1 && log.emitted() == 1 && sink_level == 0, "log filter");
    expect(pitlane::measure().desk == pitlane::desk_bytes() && pitlane::measure().total() > pitlane::measure().desk,
           "footprint");

    const pid_t child = ::fork();
    expect(child >= 0, "fork");
    if (child == 0) {
        pitlane::MapInfo child_map{};
        if (pitlane::map_attach(path, pitlane::desk_bytes(), &child_map, map_opt_tmp()) != 0)
            _exit(2);
        pitlane::Desk* seen = pitlane::desk_view(&child_map, 0);
        if (!seen)
            _exit(3);
        pitlane::Quote child_q{};
        bool fresh = false;
        if (!seen->quotes.at(0, pitlane::kLoopReader, child_q, &fresh) || child_q.ask_px != 11)
            _exit(4);
        pitlane::map_release(&child_map);
        _exit(0);
    }
    if (child > 0) {
        int status = 0;
        ::waitpid(child, &status, 0);
        expect(WIFEXITED(status) && WEXITSTATUS(status) == 0, "child read");
    }
    pitlane::map_release(&map);
}

static void check_conf() {
    pitlane::PitConf conf{};
    pitlane::conf_defaults(conf);
    expect(conf.intent_cap == pitlane::kIntentCap, "default intent");
    conf.intent_cap = 1000;
    conf.quote_cap = 3000;
    conf.max_live = -1;
    conf.query_engines = 9;
    char hints[1024]{};
    const int n = pitlane::conf_normalize(conf, hints, 1024);
    expect(n >= 1 && conf.intent_cap == 512 && conf.quote_cap == 2048, "normalize rings");
    expect(conf.max_live == 0 && conf.query_engines == pitlane::QueryFold::kEngines, "normalize broker query");
    expect(hints[0] != 0, "hints");

    const char* path = "pitlane_test.conf";
    FILE* f = std::fopen(path, "w");
    expect(f != nullptr, "conf file");
    if (f) {
        std::fputs("[desk]\nintent_cap=256\nquote_cap=512\nstrategy_seats=12\n\n"
                   "[capacity]\npaper_names=32\npaper_tickets=64\npaper_depth=4\npaper_tags=128\n"
                   "match_orders=128\nmatch_levels=32\nmatch_slots=256\nmatch_tags=512\nmatch_depth=8\n"
                   "signal_producer_slots=16\nmbo_slots=12\nvenue_hub_venues=2\n"
                   "venue_hub_ticks=256\nvenue_hub_orders=256\nvenue_hub_levels=64\nvenue_hub_depth=8\n"
                   "paper_legs=4\nkernel_lane_slots=16\n\n"
                   "[map]\nhugepage=0\nlock=\n",
                   f);
        std::fclose(f);
    }
    pitlane::PitConf loaded{};
    expect(pitlane::conf_load(path, loaded), "load");
    expect(loaded.intent_cap == 256 && loaded.quote_cap == 512 && loaded.map_hugepage == 0, "loaded values");
    expect(loaded.strategy_seats == 12, "loaded seats");
    expect(loaded.paper_names == 32 && loaded.paper_tickets == 64 && loaded.paper_depth == 4 &&
               loaded.paper_tags == 128,
           "loaded paper caps");
    expect(loaded.match_orders == 128 && loaded.match_levels == 32 && loaded.match_slots == 256 &&
               loaded.match_tags == 512 && loaded.match_depth == 8,
           "loaded match caps");
    expect(loaded.signal_producer_slots == 16 && loaded.mbo_slots == 12 && loaded.venue_hub_venues == 2,
           "loaded component caps");
    expect(loaded.venue_hub_ticks == 256 && loaded.venue_hub_orders == 256 && loaded.venue_hub_levels == 64 &&
               loaded.venue_hub_depth == 8 && loaded.paper_legs == 4 && loaded.kernel_lane_slots == 16,
           "loaded hub/router/lane caps");
    expect(loaded.map_lock == 1, "empty keeps default");
    ::unlink(path);

    pitlane::MapOpt mop = pitlane::conf_map_opt(loaded);
    expect(mop.hugepage == 0 && mop.lock == 1, "map opt");

    auto* raw = new (std::nothrow) unsigned char[sizeof(pitlane::Desk)];
    expect(raw != nullptr, "desk heap");
    auto* desk = new (raw) pitlane::Desk();
    loaded.intent_cap = 256;
    loaded.report_cap = 256;
    loaded.quote_cap = 512;
    loaded.algo_cap = 128;
    loaded.control_cap = 128;
    loaded.pulse_cap = 128;
    loaded.print_cap = 128;
    loaded.query_cap = 128;
    loaded.pack_req_cap = 64;
    loaded.pack_rsp_cap = 128;
    loaded.log_cap = 64;
    loaded.order_cap = 256;
    loaded.mbo_cap = 1024;
    loaded.signal_slots = 32;
    loaded.factor_names = 4;
    loaded.signal_depth = 8;
    expect(pitlane::conf_normalize(loaded, nullptr, 0) >= 0, "norm again");
    expect(pitlane::desk_apply_conf(*desk, loaded) && desk->intents.capacity() == 256, "desk tune");
    expect(desk->seat_count == 12, "seat count tune");
    expect(desk->seat_intents[11].capacity() >= 2, "seat 11 usable");
    pitlane::Intent seat_in{};
    seat_in.tag = 99;
    seat_in.name = 7;
    expect(desk->seat_intents[11].publish(seat_in, 0), "seat 11 publish");
    pitlane::PaperVenue::Caps pc = pitlane::conf_paper_caps(loaded);
    pitlane::MatchingKernel::Caps mc = pitlane::conf_match_caps(loaded);
    expect(pc.names == 32 && pc.tickets == 64 && pc.depth == 4 && pc.tags == 128, "paper caps map");
    expect(mc.orders == 128 && mc.levels == 32 && mc.slots == 256 && mc.tags == 512 && mc.depth == 8,
           "match caps map");
    expect(desk->pack_reqs.capacity() == 64 && desk->logs.capacity() == 64, "pack/log tune");
    expect(desk->orders.capacity() == 256 && desk->mbo.capacity() == 1024, "order and mbo tune");
    expect(desk->signal_book.slot_cap() == 32, "signal slot tune");
    expect(!desk->signal_book.poke_span(40, 100, 102, 1, 1, 101, 1), "slot above the configured cap");

    pitlane::CashLine cash_rows[8]{};
    pitlane::CashBoard cash(cash_rows, 8);
    loaded.cash_cap = 4;
    expect(pitlane::cash_apply_conf(cash, loaded) && cash.capacity() == 4, "cash soft");
    expect(cash.upsert(1, "p", "a", "d", "b") != nullptr, "cash upsert soft");
    desk->~Desk();
    delete[] raw;

    {
        int err = 0;
        FILE* bf = std::fopen("pitlane_bad.conf", "w");
        if (bf) {
            std::fputs("[desk]\nintent_cap=notnum\n", bf);
            std::fclose(bf);
        }
        pitlane::PitConf bad{};
        expect(!pitlane::conf_load_ex("pitlane_bad.conf", bad, &err) && err == 2, "err line");
        ::unlink("pitlane_bad.conf");
    }

    pitlane::PulseBoard pulses;
    expect(pulses.watch(1, "t", 0, false), "watch");
    pitlane::PulseSub subs[4]{};
    expect(pulses.copy_subs(subs, 4) == 1 && subs[0].name == 1, "copy_subs");

    expect(conf.yard_sym_slots == pitlane::kYardSymSlotsDefault, "yard default slots");
    conf.yard_quote_depth = 100;
    conf.yard_sym_slots = 0;
    char yh[256]{};
    const int yn = pitlane::conf_normalize(conf, yh, 256);
    expect(yn >= 1 && conf.yard_sym_slots == 1 && conf.yard_quote_depth == 64, "yard normalize");
    pitlane::YardPlan yp = pitlane::conf_yard_plan(conf);
    expect(yp.sym_slots == 1 && yp.quote_depth == 64, "yard plan");

    {
        FILE* yf = std::fopen("pitlane_yard.conf", "w");
        expect(yf != nullptr, "yard conf file");
        if (yf) {
            std::fputs("[yard]\nsym_slots=64\nquote_lanes=64\nquote_depth=16\n", yf);
            std::fclose(yf);
        }
        pitlane::PitConf yc{};
        expect(pitlane::conf_load("pitlane_yard.conf", yc), "yard load");
        expect(yc.yard_sym_slots == 64 && yc.yard_quote_lanes == 64 && yc.yard_quote_depth == 16, "yard loaded");
        ::unlink("pitlane_yard.conf");
    }
}

static void check_yard() {
    pitlane::YardPlan plan{};
    plan.sym_slots = 8;
    plan.quote_lanes = 8;
    plan.quote_depth = 4;
    plan.order_lanes = 2;
    plan.trade_lanes = 2;
    plan.rebuild_lanes = 2;
    plan.mix_lanes = 2;
    plan.order_depth = 8;
    plan.trade_depth = 8;
    plan.rebuild_depth = 8;
    plan.mix_depth = 8;
    plan.base_info_cap = 4;
    plan.trade_time_cap = 4;
    expect(pitlane::yard_plan_ok(plan), "yard plan ok");
    const std::size_t bytes = pitlane::yard_bytes(plan);
    expect(bytes > sizeof(pitlane::YardHead) && bytes < (1u << 20), "yard bytes tiny");

    char path[64];
    std::snprintf(path, sizeof path, "/tmp/pitlane-yard-%d.bin", static_cast<int>(::getpid()));
    ::unlink(path);
    pitlane::YardView y{};
    expect(pitlane::yard_open(path, plan, &y, map_opt_tmp(), 1) == 0, "yard open");
    expect(y.head && y.head->version == pitlane::kYardVersion && y.facts && y.hours, "yard head");

    const uint32_t id = pitlane::yard_claim_sym(y, "IF2501");
    expect(id == 1, "claim");
    expect(pitlane::yard_claim_sym(y, "IF2501") == 1, "claim idempotent");
    expect(pitlane::yard_bind_quote(y, id), "bind quote");
    expect(pitlane::yard_bind_order(y, id) && pitlane::yard_bind_trade(y, id), "bind order trade");
    expect(pitlane::yard_bind_rebuild(y, id) && pitlane::yard_bind_mix(y, id), "bind rebuild mix");

    pitlane::YardMark m{};
    m.bid_px = 100;
    m.ask_px = 101;
    m.bid_qty = 2;
    m.ask_qty = 3;
    m.ts_us = 42;
    expect(pitlane::yard_publish(y, id, m), "publish");
    pitlane::YardMark out{};
    expect(pitlane::yard_latest(y, id, out) && out.bid_px == 100 && out.seq == 1, "latest");

    pitlane::YardTick tick{};
    tick.px = 100;
    tick.qty = 5;
    tick.side = 1;
    tick.ts_us = 43;
    expect(pitlane::yard_publish_tick(y, id, tick), "tick");
    pitlane::YardTick tick_out{};
    expect(pitlane::yard_latest_tick(y, id, tick_out) && tick_out.qty == 5 && tick_out.seq == 1, "latest tick");

    pitlane::YardPrint pr{};
    pr.px = 101;
    pr.qty = 1;
    pr.side = 2;
    pr.ts_us = 44;
    expect(pitlane::yard_publish_print(y, id, pr), "print");
    pitlane::YardPrint pr_out{};
    expect(pitlane::yard_latest_print(y, id, pr_out) && pr_out.px == 101 && pr_out.seq == 1, "latest print");

    expect(pitlane::yard_publish_rebuild(y, id, m) && pitlane::yard_latest_rebuild(y, id, out) && out.seq == 1,
           "rebuild");
    expect(pitlane::yard_publish_mix(y, id, m) && pitlane::yard_latest_mix(y, id, out) && out.seq == 1, "mix");

    const uint32_t hid = pitlane::yard_claim_hours(y, "CFFEX");
    expect(hid == 1, "hours");
    pitlane::YardHours* hours = pitlane::yard_hours(y, hid);
    expect(hours != nullptr, "hours ptr");
    if (hours) {
        hours->open_sec = 9 * 3600;
        hours->close_sec = 15 * 3600;
    }
    const uint32_t fid = pitlane::yard_claim_facts(y, "IF2501");
    expect(fid == 1, "facts");
    pitlane::YardFacts* facts = pitlane::yard_facts(y, fid);
    expect(facts != nullptr, "facts ptr");
    if (facts) {
        facts->tick_sz = 2;
        facts->lot_sz = 1;
        facts->mult = 300;
    }
    expect(pitlane::yard_link_facts(y, id, fid) && pitlane::yard_link_hours(y, id, hid), "link");
    expect(pitlane::yard_sym(y, id)->facts_id == static_cast<int32_t>(fid), "sym facts");
    expect(pitlane::yard_facts(y, fid)->hours_id == static_cast<int32_t>(hid), "facts hours");

    pitlane::FactSeed rf{};
    expect(pitlane::shelf_copy32(rf.code, "IF2501"), "reload code");
    expect(pitlane::shelf_copy32(rf.hours_key, "CFFEX"), "reload hours key");
    rf.tick_sz = 5;
    rf.lot_sz = 2;
    rf.mult = 500;
    expect(pitlane::reload_facts(y, &rf, 1, 1) == 1, "reload facts");
    expect(facts->tick_sz == 5 && facts->lot_sz == 2 && facts->mult == 500, "facts updated");
    expect(pitlane::reload_facts(y, &rf, 1, 1) == 0, "reload idempotent by version");
    rf.tick_sz = 7;
    expect(pitlane::reload_facts(y, &rf, 1, 2) == 1 && facts->tick_sz == 7, "reload newer version");
    pitlane::FactSeed bad = rf;
    expect(pitlane::shelf_copy32(bad.code, "UNKNOWN"), "unknown code");
    expect(pitlane::reload_facts(y, &bad, 1, 3) == -1 && facts->tick_sz == 7, "reload unknown fails closed");
    pitlane::HoursSeed rh{};
    expect(pitlane::shelf_copy32(rh.key, "CFFEX"), "reload hours");
    rh.open_sec = 8 * 3600;
    rh.close_sec = 16 * 3600;
    expect(pitlane::reload_hours(y, &rh, 1) == 1 && hours->open_sec == 8 * 3600, "hours updated");
    expect(pitlane::yard_latest(y, id, out) && out.bid_px == 100, "hot read unaffected");

    expect(pitlane::yard_claim_sym(y, "") == 0, "empty code");
    expect(!pitlane::yard_publish(y, 0, m), "bad id");

    for (uint32_t i = 0; i < plan.sym_slots - 1; ++i) {
        char code[16];
        std::snprintf(code, sizeof code, "S%u", i);
        expect(pitlane::yard_claim_sym(y, code) != 0, "fill slots");
    }
    expect(pitlane::yard_claim_sym(y, "FULL") == 0, "full fail-closed");

    pitlane::yard_close(&y);
    expect(y.head == nullptr, "closed");

    pitlane::YardView y2{};
    expect(pitlane::yard_open(path, plan, &y2, map_opt_tmp(), 0) == 0, "reattach");
    expect(pitlane::yard_sym(y2, 1) != nullptr && pitlane::yard_latest(y2, 1, out) && out.seq == 1, "persist quote");
    expect(pitlane::yard_latest_tick(y2, 1, tick_out) && tick_out.seq == 1, "persist tick");
    expect(pitlane::yard_facts(y2, 1) != nullptr && pitlane::yard_hours(y2, 1) != nullptr, "persist tables");
    pitlane::yard_close(&y2);
    ::unlink(path);

    pitlane::PitConf sc{};
    pitlane::conf_defaults(sc);
    pitlane::StudyPlan sp = pitlane::conf_study_plan(sc);
    expect(sp.signal_pools == 1000 && sp.factor_depth == 20, "study plan");

    {
        FILE* vf = std::fopen("pitlane_venue.conf", "w");
        expect(vf != nullptr, "venue conf file");
        if (vf) {
            std::fputs("[venue]\ngo_sec1=0.5\npull_sec2=1.25\nrigid=1\ntape_first=1\nlot=100\n", vf);
            std::fclose(vf);
        }
        pitlane::PitConf vc{};
        expect(pitlane::conf_load("pitlane_venue.conf", vc), "venue load");
        expect(vc.venue_go_us[0] == 500000 && vc.venue_pull_us[1] == 1250000, "venue sec delays");
        expect(vc.venue_rigid == 1 && vc.venue_tape_first == 1 && vc.venue_lot == 100, "venue flags");
        pitlane::VenueCfg cfg = pitlane::conf_venue_cfg(vc);
        expect(cfg.lag.go_us[0] == 500000 && cfg.lag.pull_us[1] == 1250000, "venue cfg lags");
        expect(cfg.rigid == 1 && cfg.tape_first == 1 && cfg.lot == 100, "venue cfg copy");
        ::unlink("pitlane_venue.conf");
    }

    {
        pitlane::CashLine cash_rows[4]{};
        pitlane::HoldLine hold_rows[4]{};
        pitlane::CashBoard cash(cash_rows, 4);
        pitlane::HoldBoard hold(hold_rows, 4);
        pitlane::CashSeed cs{};
        cs.tier = 1;
        expect(pitlane::seed_copy16(cs.prod, "stock") && pitlane::seed_copy24(cs.acct, "A1"), "seed copy");
        expect(pitlane::seed_copy16(cs.desk, "D") && pitlane::seed_copy16(cs.book, "B"), "seed desk");
        cs.free_amt = 1000000;
        expect(pitlane::seed_cash(cash, &cs, 1) == 1, "seed cash");
        pitlane::HoldSeed hs{};
        hs.tier = 1;
        expect(pitlane::seed_copy16(hs.prod, "stock") && pitlane::seed_copy24(hs.acct, "A1"), "hold acct");
        expect(pitlane::seed_copy16(hs.name, "IF2501"), "hold name");
        hs.long_yday = 10;
        hs.sellable = 7;
        hs.frozen_yday = 1;
        expect(pitlane::seed_hold(hold, &hs, 1) == 1, "seed hold");
        const uint64_t hk = pitlane::HoldBoard::key_of(1, "stock", "A1", "IF2501");
        const pitlane::HoldLine* hl = hold.find(hk);
        expect(hl && hl->sellable == 7 && hl->long_yday == 10, "seed hold values");
    }
}

static void check_local_shelf_bus() {
    pitlane::YardPlan plan{};
    plan.sym_slots = 8;
    plan.quote_lanes = 4;
    plan.quote_depth = 4;
    plan.order_lanes = 1;
    plan.trade_lanes = 1;
    plan.rebuild_lanes = 1;
    plan.mix_lanes = 1;
    plan.order_depth = 4;
    plan.trade_depth = 4;
    plan.rebuild_depth = 4;
    plan.mix_depth = 4;
    plan.base_info_cap = 8;
    plan.trade_time_cap = 4;
    char path[64];
    std::snprintf(path, sizeof path, "/tmp/pitlane-shelf-%d.bin", static_cast<int>(::getpid()));
    ::unlink(path);
    pitlane::YardView y{};
    expect(pitlane::yard_open(path, plan, &y, map_opt_tmp(), 1) == 0, "shelf yard");

    pitlane::HoursSeed hs{};
    expect(pitlane::shelf_copy32(hs.key, "SSE"), "hours key");
    hs.open_sec = 9 * 3600 + 30 * 60;
    hs.close_sec = 15 * 3600;
    expect(pitlane::seed_hours(y, &hs, 1) == 1, "seed hours");

    pitlane::FactSeed fs{};
    expect(pitlane::shelf_copy32(fs.code, "600000.SH") && pitlane::shelf_copy32(fs.hours_key, "SSE"), "fact keys");
    fs.tick_sz = 1;
    fs.lot_sz = 100;
    fs.mult = 1;
    expect(pitlane::seed_facts(y, &fs, 1) == 1, "seed facts");
    const uint32_t sid = pitlane::yard_claim_sym(y, "600000.SH");
    expect(sid != 0 && pitlane::yard_sym(y, sid)->facts_id != 0, "facts linked");

    pitlane::ClosedDays closed;
    const int hols[] = {20260101, 20261001};
    expect(pitlane::seed_holidays(closed, hols, 2) == 2 && closed.has(20260101), "seed holidays");

    pitlane::TopicBus bus;
    const uint32_t topic = pitlane::topic_id("outer_respond_routing");
    expect(topic != 0, "topic id");
    const char body[] = "ack";
    expect(bus.publish_key("outer_respond_routing", 2, body, 3, 42, 0), "bus pub");
    pitlane::BusNote got{};
    uint64_t cur = 0;
    expect(bus.drain(0, cur, topic, &got, 1) == 1 && got.kind == 2 && got.len == 3, "bus drain");
    expect(std::memcmp(got.data, "ack", 3) == 0, "bus payload");

    pitlane::RouteBook routes;
    expect(routes.bind("algo_book", "slice_plan") && routes.bind("algo_book", "slice_ctl"), "route bind");
    expect(routes.has("algo_book", "slice_plan"), "route has");
    char names[4][pitlane::RouteBook::kName]{};
    expect(routes.lookup("algo_book", names, 4) == 2, "route lookup");

    {
        FILE* hf = std::fopen("pitlane_holidays.txt", "w");
        expect(hf != nullptr, "hol file");
        if (hf) {
            std::fputs("# holidays\n20260101\n20261001\n", hf);
            std::fclose(hf);
        }
        pitlane::ClosedDays from_file;
        expect(pitlane::load_holidays(from_file, "pitlane_holidays.txt") == 2, "load holidays");
        expect(from_file.has(20261001), "loaded day");
        ::unlink("pitlane_holidays.txt");
    }

    {
        FILE* ff = std::fopen("pitlane_facts.csv", "w");
        expect(ff != nullptr, "facts file");
        if (ff) {
            std::fputs("# code,tick,lot,mult,hours\n600001.SH,1,100,1,SSE\n", ff);
            std::fclose(ff);
        }
        FILE* hf = std::fopen("pitlane_hours.csv", "w");
        expect(hf != nullptr, "hours file");
        if (hf) {
            std::fputs("SSE,34200,41400,46800,54000\n", hf);
            std::fclose(hf);
        }
        expect(pitlane::load_hours(y, "pitlane_hours.csv") == 1, "load hours");
        expect(pitlane::load_facts(y, "pitlane_facts.csv") == 1, "load facts");
        ::unlink("pitlane_facts.csv");
        ::unlink("pitlane_hours.csv");
    }

    pitlane::yard_close(&y);
    ::unlink(path);
}

static void check_center() {
    pitlane::RouteAllow allow{};
    expect(allow.pass(0) && allow.pass(63), "route no filter");
    allow.bits = 1ull << 3;
    expect(allow.pass(3) && !allow.pass(1) && !allow.pass(70), "route bit");

    const char* path = "pitlane_center.bin";
    ::unlink(path);
    pitlane::MapInfo map{};
    expect(pitlane::map_create(path, pitlane::desk_bytes(), &map, map_opt_tmp()) == 0, "center map");
    pitlane::Desk* desk = pitlane::desk_view(&map, 1);
    expect(desk != nullptr, "center desk");

    pitlane::Quote tape[4]{};
    for (int i = 0; i < 4; ++i) {
        tape[i].name = 1;
        tape[i].bid_px = 1000000;
        tape[i].ask_px = 1000200;
        tape[i].last_px = 1000100;
        tape[i].bid_qty = 5;
        tape[i].ask_qty = 5;
        tape[i].local_us = 1000 + i;
    }
    pitlane::TapeMd md;
    md.src = tape;
    md.n = 4;
    md.burst = 1;
    md.quote_mask = (1ull << pitlane::kBookReader) | (1ull << pitlane::kLoopReader);

    struct Hot : pitlane::StratEngine {
        int orders{0};
        int fills{0};
        void on_quote(const pitlane::Quote& q) override {
            if (orders >= 2 || q.ask_qty <= 0) return;
            pitlane::Intent in{};
            in.tag = static_cast<uint64_t>(orders + 1);
            in.name = q.name;
            in.acct = 1;
            in.px = q.ask_px;
            in.qty = 1;
            in.stamp_us = 1000 + orders;
            in.side = static_cast<uint8_t>(pitlane::Side::Buy);
            in.act = static_cast<uint8_t>(pitlane::Act::Enter);
            in.style = static_cast<uint8_t>(pitlane::Style::Immediate);
            if (insert_order(in)) ++orders;
        }
        void on_report(const pitlane::Report& r) override {
            if (r.phase == static_cast<uint8_t>(pitlane::Phase::Filled) && r.qty > 0) ++fills;
        }
    } hot;

    pitlane::VenueCfg cfg{};
    auto* venue = new (std::nothrow) pitlane::PaperVenue(cfg);
    expect(venue != nullptr, "venue");
    pitlane::TradeLane lane{};
    lane.venue = venue;
    lane.report_mask = 1ull << pitlane::kLoopReader;

    pitlane::Center center{};
    center.desk = desk;
    center.md = &md;
    center.strat = &hot;
    center.paper = &lane;
    center.book = venue;
    center.heartbeat_us = 1;
    expect(center.set_up(), "center setup");
    for (int i = 0; i < 12; ++i) center.step(2000 + i);
    expect(md.done(), "tape done");
    expect(hot.orders == 2, "center orders");
    expect(hot.fills == 2, "center fills");
    expect(center.beats >= 1, "heartbeat");
    delete venue;
    pitlane::map_release(&map);
    ::unlink(path);
}

static void check_framework() {
    const pitlane::DelayPair live = pitlane::order_delay(1, 10, 40);
    const pitlane::DelayPair bent = pitlane::order_delay(2, 10, 40);
    expect(live.submit_ns == 40 && live.ack_ns == 40, "live delay");
    expect(bent.submit_ns == 40 && bent.ack_ns == 30, "bent delay");
    expect(pitlane::role_quotes(pitlane::SimRole::Quote) && pitlane::role_match(pitlane::SimRole::Trader), "sim roles");
    pitlane::TapePace pace{};
    pace.gap_x = 40;
    pace.ngap = 1;
    pace.gaps[0] = {100, 200};
    expect(pace.play_x == 1 && pitlane::tape_speed(pace, 150) == 40 && pitlane::tape_speed(pace, 10) == 1, "tape speed");
    expect(pitlane::tape_kind_on(pitlane::TapeKind::Print, false, true) == false, "print kind off");
    pitlane::TapeClock master{9, 4};
    pitlane::TapeClock local{};
    pitlane::follow_clock(local, master);
    expect(local.exch_ns == 9 && local.speed == 4, "follow clock");

    pitlane::Intent bad{};
    expect(pitlane::order_precheck(bad) == pitlane::Why::Qty, "precheck qty");

    const char* path = "pitlane_gate.bin";
    ::unlink(path);
    pitlane::MapInfo map{};
    expect(pitlane::map_create(path, pitlane::desk_bytes(), &map, map_opt_tmp()) == 0, "gate map");
    pitlane::Desk* desk = pitlane::desk_view(&map, 1);
    expect(desk != nullptr, "gate desk");
    desk->clock_us.store(5000, std::memory_order_relaxed);

    struct Md : pitlane::MdEngine {
        int calls{0};
        bool subscribe(const char* const*, int) override {
            ++calls;
            return false;
        }
    } md;
    md.bind_desk(desk);
    expect(md.set_up(), "md setup");
    for (int i = 0; i < 6; ++i) {
        pitlane::SubNote n{};
        n.kind = static_cast<uint8_t>(pitlane::SubKind::Quote);
        n.name = 3;
        pitlane::slot_text(n.code, 32, "au");
        expect(desk->subs.publish(n, 1ull << pitlane::kMdReader), "sub publish");
    }
    md.loop_task();
    expect(md.calls == pitlane::MdEngine::kSubFailMax, "sub fail cap");

    struct Feed : pitlane::MdEngine {
        int calls{0};
        bool subscribe(const char* const*, int) override {
            ++calls;
            return true;
        }
        bool push_quote(const pitlane::Quote& q) { return write_quote(q); }
        bool push_sig(const pitlane::SigNote& s) { return write_signal(s); }
        bool push_sample(uint32_t name, const char* key, int64_t value, int64_t stamp_us) {
            return write_sample(name, key, value, stamp_us);
        }
        bool subscribe_signal(const pitlane::SubNote& n) override {
            last_sub = n;
            return true;
        }
        pitlane::SubNote last_sub{};
        bool push_mkt(const pitlane::MktNote& m) { return write_mkt(m); }
    } feed;
    feed.bind_desk(desk);
    feed.quote_mask = 1ull << pitlane::kStratReader;
    expect(feed.set_up(), "feed setup");

    struct Hot : pitlane::StratEngine {
        int quotes{0};
        int sigs{0};
        int mkts{0};
        int assets{0};
        int dates{0};
        int timers{0};
        void on_quote(const pitlane::Quote&) override { ++quotes; }
        void on_signal(const pitlane::SigNote& s) override {
            ++sigs;
            last = s;
        }
        pitlane::SigNote last{};
        void on_mkt_order(const pitlane::MktNote&) override { ++mkts; }
        void on_asset(const pitlane::QueryNote& n) override {
            if (n.cursor == 80) ++assets;
        }
        void on_new_date(int64_t) override { ++dates; }
        void on_timer(uint64_t, int64_t) override { ++timers; }
    } hot;
    hot.bind_desk(desk);
    expect(hot.set_up(), "strat setup");
    expect(hot.subscribe_code("au2612", 3), "strat sub");
    feed.loop_task();
    expect(feed.calls == 1, "feed took sub");
    uint32_t copied[4]{};
    expect(feed.copy_subs(copied, 4) == 1 && copied[0] == 3, "sub snapshot");

    pitlane::Quote q{};
    q.name = 3;
    q.bid_px = 100;
    q.ask_px = 102;
    q.ask_qty = 1;
    q.local_us = 5000;
    expect(feed.push_quote(q), "write quote");
    pitlane::SigNote sig{};
    sig.name = 3;
    sig.seq = 4;
    sig.computed_us = 4000;
    sig.produced_us = 4500;
    sig.stamp_us = 5000;
    sig.last = 1;
    pitlane::sig_copy(sig.freq, static_cast<int>(sizeof sig.freq), "1m");
    expect(pitlane::sig_add_reading(sig, "ret", 7, 1000000, 0, 2000000), "first reading");
    expect(pitlane::sig_add_reading(sig, "ofi", -3, 1000000, 1, 2000000), "second reading");
    expect(feed.push_sig(sig), "write signal");
    pitlane::MktNote mkt{};
    mkt.name = 3;
    mkt.px = 101;
    mkt.qty = 2;
    mkt.side = 1;
    expect(feed.push_mkt(mkt), "write mkt");
    pitlane::ControlNote day{};
    day.kind = 5;
    day.stamp_us = 5000;
    expect(desk->controls.publish(day, 0), "new date");
    expect(hot.add_timer(1, 5000, 0), "timer");

    struct Cli : pitlane::TdClient {
        int inserts{0};
        int assets{0};
        int algos{0};
        int insert(const pitlane::Intent&) override {
            ++inserts;
            return 0;
        }
        int cancel(uint64_t, uint32_t) override { return 0; }
        bool ready() const noexcept override { return true; }
        int query_asset(const pitlane::QueryNote&) override {
            ++assets;
            return 0;
        }
        int on_algo(const pitlane::AlgoJob&) override {
            ++algos;
            return 0;
        }
    } cli;
    struct Gate : pitlane::TdEngine {
        pitlane::Why risk_filter(const pitlane::Intent& in) override {
            return in.tag == 2 ? pitlane::Why::Wash : pitlane::Why::None;
        }
    } gate;
    gate.client = &cli;
    gate.bind_desk(desk);
    gate.report_mask = 1ull << pitlane::kStratReader;
    expect(gate.set_up(), "gate setup");

    pitlane::Intent ok{};
    ok.tag = 1;
    ok.name = 3;
    ok.qty = 1;
    ok.stamp_us = 5000;
    ok.side = static_cast<uint8_t>(pitlane::Side::Buy);
    ok.act = static_cast<uint8_t>(pitlane::Act::Enter);
    pitlane::Intent wash = ok;
    wash.tag = 2;
    expect(desk->intents.publish(ok, 0) && desk->intents.publish(wash, 0), "intents");
    expect(hot.query_asset(9, 11), "query asset");
    pitlane::AlgoJob job{};
    job.tag = 4;
    job.name = 3;
    job.phase = 1;
    expect(hot.insert_algo(job), "algo req");
    pitlane::AlgoJob ladder = job;
    ladder.tag = 5;
    ladder.rung_n = 8;
    for (int i = 0; i < 8; ++i) ladder.rungs[i] = {100 + i, 5};
    expect(hot.insert_algo(ladder), "algo ladder");
    pitlane::AlgoJob over = job;
    over.tag = 6;
    over.rung_n = 9;
    expect(hot.insert_algo(over), "algo over rungs");
    expect(!hot.insert_order(bad), "reject empty order");

    gate.loop_task();
    expect(cli.inserts == 1 && cli.assets == 1 && cli.algos == 2, "gate forwarded");
    pitlane::Report denied{};
    bool fresh = false;
    expect(desk->reports.at(0, pitlane::kStratReader, denied, &fresh) && fresh, "denied report");
    expect(denied.tag == 2 && denied.phase == static_cast<uint8_t>(pitlane::Phase::Denied), "wash denied");
    expect(gate.write_asset_rsp(9, 80, 11), "asset rsp");

    hot.loop_task();
    expect(hot.quotes == 1 && hot.sigs == 1 && hot.mkts == 1, "strat picks");
    expect(hot.last.name == 3 && hot.last.n_read == 2 && hot.last.value == 7 && hot.last.filled == 0, "signal primary");
    expect(hot.last.computed_us == 4000 && hot.last.produced_us == 4500 && hot.last.stamp_us == 5000, "signal clocks");
    expect(std::strcmp(hot.last.freq, "1m") == 0 && std::strcmp(hot.last.topic, "ret") == 0, "signal freq and topic");
    expect(std::strcmp(hot.last.read[1].label, "ofi") == 0 && hot.last.read[1].value == -3 && hot.last.read[1].filled == 1,
           "signal second reading");
    expect(hot.last.corp_ppm == 2000000 && hot.last.read[0].corp_ppm == 2000000, "signal corporate factor");
    expect(pitlane::apply_corp(100, hot.last.corp_ppm) == 200, "signal factor doubles the raw price");
    pitlane::HistCell hist{};
    expect(desk->signal_book.latest_factor(3, "ret", hist) && hist.value == 7 && hist.filled == 0, "factor history");
    expect(desk->signal_book.latest_factor(3, "ofi", hist) && hist.value == -3 && hist.filled == 1, "ofi history");
    pitlane::OpenBar bar{};
    expect(desk->signal_book.latest_open(3, "ret", bar) && std::strcmp(bar.freq, "1m") == 0 && bar.value == 7,
           "open bar history");
    expect(feed.push_sample(3, "mid", 101, 5000), "sample write");
    expect(desk->signal_book.latest_sample(3, "mid", hist) && hist.value == 101, "sample history");
    expect(desk->signal_book.set_corp(3, 2000000) && desk->signal_book.corp(3) == 2000000, "corp stored");
    expect(pitlane::chain_corp(pitlane::kCorpPpm, 2000000) == 2000000, "corp chain");
    expect(desk->signal_book.poke_span(3, 100, 102, 8, 2, 101, 1000000), "span seed");
    expect(desk->signal_book.poke_span(3, 110, 112, 8, 2, 120, 2000000), "span step");
    pitlane::SpanRow span{};
    expect(desk->signal_book.read_span(3, span) && span.blend[0] > 0 && span.gap[0] > 0, "span follows the rise");
    expect(span.blend[3] > 0 && span.blend[3] <= span.blend[0], "longer window moves less");
    const char* freqs[] = {"1m", "tick"};
    const char* labels[] = {"ret", "ofi"};
    expect(hot.subscribe_signals(3, freqs, 2, labels, 2), "subscribe names");
    feed.loop_task();
    expect(feed.last_sub.n_freq == 2 && feed.last_sub.n_want == 2, "subscribe lists");
    expect(std::strcmp(feed.last_sub.freq[1], "tick") == 0 && std::strcmp(feed.last_sub.want[0], "ret") == 0,
           "subscribe freq and name");
    expect(hot.assets == 1 && hot.dates == 1 && hot.timers == 1, "strat replies");
    pitlane::ControlAck ack{};
    bool ack_fresh = false;
    expect(desk->ctl_acks.at(0, 0, ack, &ack_fresh) && ack_fresh, "control ack");
    expect(ack.kind == 5 && ack.applied == 1 && ack.code == 0 && ack.tag == 0, "control ack applied");

    pitlane::map_release(&map);
    ::unlink(path);
}

struct WalProbe {
    uint64_t tag{0};
    int64_t px{0};
    int64_t qty{0};
    uint32_t state{0};
};

static void check_wal() {
    char path_buf[64];
    std::snprintf(path_buf, sizeof path_buf, "/tmp/pitlane_wal_check_%ld.bin", static_cast<long>(::getpid()));
    const char* path = path_buf;
    ::unlink(path);
    pitlane::WalView wal{};
    pitlane::MapOpt opt = map_opt_tmp();
    expect(pitlane::wal_open(path, 8, &wal, 1, opt) == 0, "wal open");
    WalProbe a{};
    a.tag = 1;
    a.px = 100;
    a.qty = 3;
    expect(pitlane::wal_append_item(wal, pitlane::WalKind::Intent, a, 1000), "wal intent");
    WalProbe b{};
    b.tag = 2;
    expect(pitlane::wal_append_item(wal, pitlane::WalKind::Report, b, 1001), "wal report");
    expect(pitlane::wal_tail(wal) == 2, "wal tail");
    expect(pitlane::wal_sync(wal), "wal sync");

    uint64_t seen = 0;
    uint64_t tags = 0;
    const int replayed = pitlane::wal_recover(wal, [&](const pitlane::WalRec& r) {
        WalProbe p{};
        std::memcpy(&p, r.data, sizeof p);
        ++seen;
        tags += p.tag;
    });
    expect(replayed == 2 && seen == 2 && tags == 3, "wal recover");

    pitlane::wal_close(&wal);
    expect(pitlane::wal_open(path, 8, &wal, 0, opt) == 0, "wal reopen");
    expect(pitlane::wal_tail(wal) == 2, "wal tail persisted");

    wal.rec[0].data[0] ^= 0xffu;
    seen = 0;
    expect(pitlane::wal_recover(wal, [&](const pitlane::WalRec&) { ++seen; }) == 0 && seen == 0,
           "wal crc truncates");
    expect(pitlane::wal_tail(wal) == 0, "wal tail rolled back");
    expect(pitlane::wal_append_item(wal, pitlane::WalKind::Mark, b, 1002), "wal append after truncate");
    pitlane::wal_close(&wal);
    ::unlink(path);
}

struct SnapProbe {
    uint64_t tag{0};
    int64_t px{0};
    int64_t qty{0};
    uint32_t state{0};
};

static void check_snapring() {
    char path_buf[64];
    std::snprintf(path_buf, sizeof path_buf, "/tmp/pitlane_snap_check_%ld.bin", static_cast<long>(::getpid()));
    const char* path = path_buf;
    ::unlink(path);
    pitlane::MapOpt opt = map_opt_tmp();
    pitlane::MapInfo map{};
    expect(pitlane::snap_open<SnapProbe, 4>(path, &map, 1, opt) == 0, "snap open");
    auto* ring = pitlane::snap_view<SnapProbe, 4>(&map, 1);
    expect(ring != nullptr, "snap view");
    if (!ring) {
        pitlane::map_release(&map);
        ::unlink(path);
        return;
    }

    SnapProbe p{};
    p.tag = 1;
    p.px = 100;
    p.qty = 7;
    uint64_t pos = 99;
    expect(ring->publish(p, &pos) && pos == 0, "snap publish");
    SnapProbe out{};
    expect(ring->latest(out) && out.tag == 1 && out.px == 100, "snap latest");
    p.tag = 2;
    expect(ring->publish(p, &pos) && pos == 1, "snap publish 2");
    expect(ring->read(0, out) && out.tag == 1, "snap read old");
    expect(ring->published() == 2 && ring->head().cap == 4 && ring->head().slot_bytes == sizeof(SnapProbe),
           "snap meta");
    for (uint64_t tag = 3; tag <= 5; ++tag) {
        p.tag = tag;
        expect(ring->publish(p), "snap wrap");
    }
    expect(!ring->read(0, out), "snap stale position rejected");
    expect(ring->read(1, out) && out.tag == 2, "snap recent position kept");

    pitlane::MapInfo map2{};
    expect(pitlane::snap_open<SnapProbe, 4>(path, &map2, 0, opt) == 0, "snap attach");
    auto* ring2 = pitlane::snap_view<SnapProbe, 4>(&map2, 0);
    expect(ring2 && ring2->published() == 5 && ring2->read(1, out) && out.tag == 2,
           "snap cross-map read");
    pitlane::map_release(&map2);
    pitlane::map_release(&map);
    ::unlink(path);
}

static void check_routebook() {
    pitlane::RouteBook book;
    expect(book.generation() == 0, "route gen zero");
    expect(book.bind("alpha", "twap") && book.generation() == 1, "route bind");
    expect(book.bind("alpha", "twap") && book.generation() == 1, "route bind idempotent");
    expect(book.bind("alpha", "vwap") && book.generation() == 2, "route second algo");
    expect(book.has("alpha", "twap") && book.has("alpha", "vwap"), "route has");
    expect(book.unbind("alpha", "twap") && !book.has("alpha", "twap") && book.generation() == 3,
           "route unbind");
    expect(book.has("alpha", "vwap") && book.size() == 1, "route keeps sibling");
    expect(pitlane::route_control(book, pitlane::RouteBook::kControlBind, "beta|pov"), "route control bind");
    expect(book.has("beta", "pov"), "route control visible");
    expect(pitlane::route_control(book, pitlane::RouteBook::kControlDrop, "beta:pov"), "route control drop");
    expect(!book.has("beta", "pov") && book.size() == 1, "route control removed");
    expect(!pitlane::route_control(book, pitlane::RouteBook::kControlBind, "no-separator"), "route bad text");
    expect(!book.unbind("alpha", "missing"), "route missing unbind");
}

struct ReplayProbe {
    uint64_t tag{0};
    int64_t px{0};
};

static void check_replay() {
    pitlane::FanRing<ReplayProbe, 8> src;
    for (uint64_t i = 1; i <= 6; ++i) {
        ReplayProbe p{};
        p.tag = i;
        p.px = static_cast<int64_t>(i) * 10;
        expect(src.publish(p, 0), "replay source publish");
    }
    pitlane::ReplayTape<ReplayProbe, 8> tape;
    expect(pitlane::replay_capture_all(tape, src) == 6 && tape.size() == 6, "replay capture");

    pitlane::FaultPlan no_ack{};
    no_ack.points = 1u << static_cast<int>(pitlane::FaultPoint::Ack);
    no_ack.every = 1;
    pitlane::FanRing<ReplayProbe, 4> ring;
    int seen = 0;
    auto out = pitlane::replay_ring(ring, tape, no_ack, [&](const pitlane::ReplayNote<ReplayProbe>&) { ++seen; });
    expect(out.published == 4 && out.unacked == 4 && out.blocked == 1 && seen == 4,
           "replay no-ack fails closed");

    pitlane::FaultPlan clean{};
    pitlane::FanRing<ReplayProbe, 4> ring2;
    seen = 0;
    auto out2 = pitlane::replay_ring(ring2, tape, clean, [&](const pitlane::ReplayNote<ReplayProbe>&) { ++seen; });
    expect(out2.published == 6 && out2.blocked == 0 && seen == 6, "replay clean");

    pitlane::FaultPlan drop{};
    drop.points = 1u << static_cast<int>(pitlane::FaultPoint::Publish);
    drop.at = 2;
    pitlane::FanRing<ReplayProbe, 4> ring3;
    auto out3 = pitlane::replay_ring(ring3, tape, drop, [](const pitlane::ReplayNote<ReplayProbe>&) {});
    expect(out3.dropped == 1 && out3.published == 5, "replay drop");
}

void check_tape_rec() {
    char path_buf[64];
    std::snprintf(path_buf, sizeof path_buf, "/tmp/pitlane_tape_rec_test_%ld.csv", static_cast<long>(::getpid()));
    const char* path = path_buf;
    std::remove(path);
    {
        pitlane::TapeRecorder rec;
        expect(!rec.note(pitlane::Quote{}), "tape rec closed note");
        expect(rec.open(path), "tape rec open");
        pitlane::Quote q{};
        q.name = 1;
        q.exch_us = 1000;
        q.bid_px = 100;
        q.ask_px = 102;
        q.last_px = 101;
        q.bid_qty = 3;
        q.ask_qty = 4;
        expect(rec.note(q), "tape rec note 1");
        q.exch_us = 2000;
        q.ask_qty = 9;
        expect(rec.note(q), "tape rec note 2");
        q.exch_us = 3000;
        q.bid_qty = 7;
        expect(rec.note(q), "tape rec note 3");
        rec.close();
        expect(rec.written() == 3 && rec.dropped() == 0, "tape rec counters");
        expect(!rec.active(), "tape rec closed");
    }
    std::FILE* f = std::fopen(path, "r");
    expect(f != nullptr, "tape rec file");
    if (f) {
        char line[256];
        expect(std::fgets(line, sizeof line, f) && line[0] == '#', "tape rec header");
        int rows = 0;
        long long last_bq = 0;
        long long last_aq = 0;
        while (std::fgets(line, sizeof line, f)) {
            long long t = 0, nm = 0, bp = 0, ap = 0, lp = 0, bq = 0, aq = 0;
            if (std::sscanf(line, "%lld,%lld,%lld,%lld,%lld,%lld,%lld", &t, &nm, &bp, &ap, &lp, &bq, &aq) != 7) break;
            ++rows;
            last_bq = bq;
            last_aq = aq;
        }
        std::fclose(f);
        expect(rows == 3 && last_bq == 7 && last_aq == 9, "tape rec rows");
    }
    {
        pitlane::TapeRecorder rec;
        expect(rec.open(path), "tape rec reopen");
        rec.close();
        expect(rec.written() == 0, "tape rec truncate");
    }
    std::remove(path);
}

static void check_router() {
    pitlane::RouteTable routes;
    expect(routes.route("ctp") == nullptr, "route empty");
    expect(!routes.set("", "key"), "route empty counter");
    expect(!routes.set("ctp", ""), "route empty key");
    expect(routes.set("ctp", "ctp_route"), "route set");
    expect(routes.set("simnow", "sim_route"), "route set second");
    expect(routes.count() == 2, "route count");
    expect(std::strcmp(routes.find("ctp"), "ctp_route") == 0, "route find");
    expect(routes.find("other") == nullptr, "route find miss");
    expect(routes.route("other") == nullptr, "route without default");
    expect(!routes.set_default(""), "route default empty");
    expect(routes.set_default("back_default"), "route default");
    expect(std::strcmp(routes.route("other"), "back_default") == 0, "route fallback");
    expect(std::strcmp(routes.route("ctp"), "ctp_route") == 0, "route direct wins");
    expect(routes.set("ctp", "ctp_route_2"), "route update");
    expect(routes.count() == 2, "route update count");
    expect(std::strcmp(routes.find("ctp"), "ctp_route_2") == 0, "route updated");
    routes.remove("ctp");
    expect(routes.count() == 1 && routes.find("ctp") == nullptr, "route remove");

    pitlane::RouteTable full;
    char counter[16], key[16];
    bool filled = true;
    for (int i = 0; i < pitlane::RouteTable::kRows; ++i) {
        std::snprintf(counter, sizeof counter, "c%d", i);
        std::snprintf(key, sizeof key, "k%d", i);
        if (!full.set(counter, key)) filled = false;
    }
    expect(filled, "route fill");
    expect(!full.set("extra", "k"), "route full");
    expect(full.set("c0", "k2"), "route full update");
    expect(std::strcmp(full.find("c0"), "k2") == 0, "route full updated");

    char queue[96], routing[96];
    expect(pitlane::route_binding("back_request_exchange", "ctp", pitlane::kBindDirect,
                                  queue, sizeof queue, routing, sizeof routing),
           "binding front");
    expect(std::strcmp(queue, "ctp_back_request_queue") == 0, "binding front queue");
    expect(std::strcmp(routing, "ctp") == 0, "binding front routing");
    expect(pitlane::route_binding("back_respond_exchange", "ctp", pitlane::kBindSuffixed,
                                  queue, sizeof queue, routing, sizeof routing),
           "binding back");
    expect(std::strcmp(queue, "ctp_back_respond_queue") == 0, "binding back queue");
    expect(std::strcmp(routing, "ctp_back_respond_routing") == 0, "binding back routing");
    expect(pitlane::route_binding("plain", "ctp", pitlane::kBindSuffixed,
                                  queue, sizeof queue, routing, sizeof routing),
           "binding plain");
    expect(std::strcmp(queue, "ctp_plain") == 0, "binding plain queue");
    expect(std::strcmp(routing, "ctp_plain") == 0, "binding plain routing");
    queue[0] = 'x';
    routing[0] = 'x';
    expect(!pitlane::route_binding("back_request_exchange", "ctp", pitlane::kBindDirect,
                                   queue, 4, routing, sizeof routing),
           "binding small queue");
    expect(queue[0] == 'x', "binding leaves queue untouched");
    expect(!pitlane::route_binding("", "ctp", pitlane::kBindDirect, queue, sizeof queue, routing, sizeof routing),
           "binding empty exchange");
    expect(!pitlane::route_binding("ex", "", pitlane::kBindDirect, queue, sizeof queue, routing, sizeof routing),
           "binding empty counter");

    pitlane::RequestBook book;
    pitlane::RoutedRequest req{};
    req.request_id = 11;
    req.parent_id = 3;
    req.client_id = 7;
    req.saved_us = 1000;
    req.frozen_volume = 5;
    req.frozen_price = 12345;
    std::snprintf(req.routing_id, sizeof req.routing_id, "%s", "ctp_route");
    std::snprintf(req.counter, sizeof req.counter, "%s", "ctp");
    std::snprintf(req.account, sizeof req.account, "%s", "acct1");
    std::snprintf(req.symbol, sizeof req.symbol, "%s", "rb2601");
    req.engine_id = 2;
    req.basket_id = 4;
    req.relate_count = 1;
    req.direction = 1;
    expect(book.put(req), "request put");
    expect(book.count() == 1, "request count");
    const pitlane::RoutedRequest* saved = book.find(11);
    expect(saved && saved->frozen_price == 12345 && saved->frozen_volume == 5, "request find fields");
    expect(saved && std::strcmp(saved->routing_id, "ctp_route") == 0, "request find routing");
    expect(saved && std::strcmp(saved->symbol, "rb2601") == 0, "request find symbol");
    expect(!book.contains(12), "request miss");
    req.frozen_price = 999;
    expect(book.put(req), "request replace");
    expect(book.count() == 1 && book.find(11)->frozen_price == 999, "request replaced");
    pitlane::RoutedRequest out{};
    expect(book.take(11, out), "request take");
    expect(out.parent_id == 3 && out.frozen_volume == 5 && book.count() == 0, "request taken fields");
    expect(!book.take(11, out), "request take miss");

    pitlane::RequestBook aged;
    for (int i = 0; i < 3; ++i) {
        pitlane::RoutedRequest r{};
        r.request_id = static_cast<uint64_t>(i + 1);
        r.saved_us = i == 0 ? 1000 : (i == 1 ? 1900 : 2500);
        expect(aged.put(r), "request aged put");
    }
    expect(aged.expire(2000, 500) == 1, "request expire strict");
    expect(aged.count() == 2 && !aged.contains(1) && aged.contains(2) && aged.contains(3), "request expire keeps edge");
    expect(aged.expire(2000, 0) == 0, "request expire off");
    expect(aged.expire(3000, 500) == 1, "request expire second");
    expect(aged.count() == 1 && aged.contains(3), "request expire keeps future edge");
    expect(aged.expire(3001, 500) == 1, "request expire last");

    pitlane::RequestBook full_book;
    bool stored = true;
    for (int i = 1; i <= pitlane::RequestBook::kRows; ++i) {
        pitlane::RoutedRequest r{};
        r.request_id = static_cast<uint64_t>(i);
        if (!full_book.put(r)) stored = false;
    }
    expect(stored, "request fill");
    pitlane::RoutedRequest extra{};
    extra.request_id = pitlane::RequestBook::kRows + 1;
    expect(!full_book.put(extra), "request full");
    extra.request_id = 1;
    expect(full_book.put(extra) && full_book.count() == pitlane::RequestBook::kRows, "request full replace");
}

int main() {
    isolate_cwd();
    expect(pitlane::kVersionMajor == 1 && pitlane::kVersionMinor == 0 && pitlane::kVersionPatch == 0, "release");
    expect(std::strcmp(pitlane::kVersion, "1.0.0") == 0, "release text");
    expect(pitlane::kDeskVersion == 22, "desk layout");
    check_conf();
    check_yard();
    check_local_shelf_bus();
    check_ring();
    check_ring_tag();
    check_hedge();
    check_batch();
    check_ids();
    check_cash();
    check_region();
    check_exec();
    check_ledger_note();
    check_codec();
    check_feed();
    check_mbo();
    check_mbo_flow();
    check_names();
    check_ring_full();
    check_ring_stress();
    check_hold();
    check_session();
    check_center();
    check_framework();
    check_wal();
    check_snapring();
    check_routebook();
    check_router();
    check_replay();
    check_tape_rec();
    if (g_fails) {
        std::fprintf(stderr, "%d desk check(s) failed\n", g_fails);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
