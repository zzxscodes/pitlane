#include "pitlane/ops/session_board.hpp"
#include "pitlane/pitlane.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <new>
#include <vector>
#include <unistd.h>

static int g_fails = 0;

static void expect(bool cond, const char* what) {
    if (cond) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++g_fails;
}

static void check_steps() {
    const pitlane::PxBand bands[] = {{0, 1000, 1}, {1000, 5000, 5}};
    expect(pitlane::step_floor(bands, 2, 1003) == 1000, "floor");
    expect(pitlane::step_ceil(bands, 2, 1003) == 1005, "ceil");
    expect(pitlane::step_floor(bands, 2, 1000) == 1000, "edge");
}

static void check_slice() {
    struct Row {
        int64_t stamp;
        int value;
    };
    const Row rows[] = {{100, 1}, {200, 2}, {300, 3}, {400, 4}};
    const auto stamp = [](const Row& r) noexcept { return r.stamp; };
    const pitlane::TimeSpan span = pitlane::span_by_time(rows, 4, 200, 400, stamp);
    expect(span.begin == 1 && span.end == 3 && span.count() == 2, "time span");
    expect(pitlane::span_by_time(rows, 4, 150, 450, stamp).count() == 3, "time span covers");
    expect(pitlane::span_by_time(rows, 4, 400, 200, stamp).empty(), "time span reversed");
    expect(pitlane::span_by_time(rows, 4, 500, 600, stamp).empty(), "time span past end");
    expect(pitlane::latest_by_time(rows, 4, 350, stamp)->value == 3, "latest by time");
    expect(pitlane::latest_by_time(rows, 4, 100, stamp)->value == 1, "latest exact");
    expect(pitlane::latest_by_time(rows, 4, 50, stamp) == nullptr, "latest before start");
}

static void check_books() {
    pitlane::DepthBoard<4> depth;
    depth.insert_bid(0, 10, 1);
    depth.insert_bid(0, 11, 2);
    pitlane::RankPx view[4]{};
    depth.copy_bid(view);
    expect(view[0].px == 11 && view[0].qty == 2, "best rank");
    expect(view[1].px == 10 && view[1].qty == 1, "next rank");
    depth.erase_bid(0);
    depth.copy_bid(view);
    expect(view[0].px == 10 && view[1].px == 0, "erase shifts pointers");

    pitlane::AggSide bids(true);
    expect(bids.apply(10, 4), "agg 10");
    expect(bids.apply(12, 1), "agg 12");
    expect(bids.apply(11, 3), "agg 11");
    int64_t px = 0;
    int64_t qty = 0;
    expect(bids.top(&px, &qty) && px == 12 && qty == 1, "agg best at back");
    expect(bids.apply(12, -1), "remove best");
    expect(bids.top(&px, &qty) && px == 11, "next best");

    pitlane::CrossBook book;
    int why = 0;
    pitlane::Deal deals[8]{};
    const pitlane::CrossIn buy_a{1, 1, 10, 5, 1, 1};
    const pitlane::CrossIn buy_b{2, 2, 10, 5, 1, 1};
    const pitlane::CrossIn buy_low{4, 4, 9, 5, 1, 1};
    expect(book.submit(buy_a, deals, 8, &why) == 0 && why == 0, "rest a");
    expect(book.submit(buy_b, deals, 8, &why) == 0, "rest b");
    const pitlane::CrossIn sell{3, 3, 10, 7, 2, 1};
    const int n = book.submit(sell, deals, 8, &why);
    expect(n == 2, "two deals");
    expect(deals[0].maker == 1 && deals[0].qty == 5 && deals[0].px == 10, "first in line");
    expect(deals[1].maker == 2 && deals[1].qty == 2 && deals[1].px == 10, "second partial");
    expect(book.top_bid(&px, &qty) && px == 10 && qty == 3, "remainder rests");

    pitlane::CrossBook ladder;
    expect(ladder.submit(buy_a, deals, 8, &why) == 0, "bid 10");
    expect(ladder.submit(buy_low, deals, 8, &why) == 0, "bid 9");
    const pitlane::CrossIn lift{8, 8, 10, 5, 2, 1};
    expect(ladder.submit(lift, deals, 8, &why) == 1, "clears 10");
    expect(deals[0].px == 10 && deals[0].maker == 1, "passive price");
    expect(ladder.top_bid(&px, &qty) && px == 9 && qty == 5, "empty rung dropped");

    pitlane::CrossBook wash;
    const pitlane::CrossIn own{11, 7, 10, 4, 1, 1};
    expect(wash.submit(own, deals, 8, &why) == 0, "own bid");
    const pitlane::CrossIn hit_self{12, 7, 10, 4, 2, 1};
    expect(wash.submit(hit_self, deals, 8, &why) == 0, "no self fill");
    expect(why == static_cast<int>(pitlane::Why::Wash), "wash code");
    expect(wash.resting() == 1, "bid still there");

    pitlane::CrossBook post;
    const pitlane::CrossIn ask{21, 1, 10, 4, 2, 1};
    expect(post.submit(ask, deals, 8, &why) == 0, "rest ask");
    const pitlane::CrossIn take{22, 2, 10, 4, 1, 2};
    expect(post.submit(take, deals, 8, &why) == 0, "passive rejected");
    expect(why == static_cast<int>(pitlane::Why::Mode), "passive code");
    expect(post.resting() == 1, "ask untouched");

    int64_t pulled = 0;
    expect(post.withdraw(21, &pulled) && pulled == 4, "withdraw");
    expect(!post.top_ask(&px, &qty), "book empty");

    const pitlane::CallIn calls[] = {
        {1, 100, 10, 1},
        {2, 101, 10, 1},
        {3, 99, 10, 2},
        {4, 101, 10, 2},
    };
    pitlane::CallOut fills[4]{};
    int64_t matched = 0;
    const int64_t px_clear = pitlane::auction_clear(calls, 4, 100, 1, fills, 4, &matched);
    expect(px_clear == 101 && matched == 10, "call price");
    expect(fills[0].buy_tag == 2 && fills[0].sell_tag == 3 && fills[0].qty == 10, "call fifo");
}

static void check_gap() {
    pitlane::Gap gap;
    pitlane::gap_join(gap, 50);
    expect(pitlane::gap_print(gap, 10, 1, 4) == 0, "still behind");
    expect(pitlane::gap_print(gap, 50, 1, 4) == 4, "overshoot capped by leaves");

    pitlane::Gap sized;
    pitlane::gap_join(sized, 50);
    expect(pitlane::gap_resize(sized, 50, 40, 1.0, 1, 4) == 0, "cancel from the front");
    expect(sized.ahead == 40, "ahead follows display");

    const pitlane::Rung asks[] = {{100, 5}, {101, 5}};
    const pitlane::ArrivalHit day = pitlane::walk_buy(pitlane::Style::Day, 101, 20, asks, 2);
    expect(day.kind == pitlane::Arrival::Take && day.filled == 20, "day fills the limit rung");
    const pitlane::ArrivalHit gtc = pitlane::walk_buy(pitlane::Style::Gtc, 99, 2, asks, 2);
    expect(gtc.kind == pitlane::Arrival::Rest && gtc.filled == 0, "gtc rests off the touch");
    const pitlane::ArrivalHit gtc_cross = pitlane::walk_buy(pitlane::Style::Gtc, 101, 20, asks, 2);
    expect(gtc_cross.kind == pitlane::Arrival::Take && gtc_cross.filled == 20, "gtc fills the limit rung");
    const pitlane::ArrivalHit passive = pitlane::walk_buy(pitlane::Style::Passive, 101, 20, asks, 2);
    expect(passive.kind == pitlane::Arrival::Drop && passive.filled == 0, "passive expires");
    const pitlane::ArrivalHit rest = pitlane::walk_buy(pitlane::Style::Passive, 99, 20, asks, 2);
    expect(rest.kind == pitlane::Arrival::Rest && rest.filled == 0, "passive rests");
    const pitlane::ArrivalHit ioc = pitlane::walk_buy(pitlane::Style::Immediate, 101, 12, asks, 2);
    expect(ioc.kind == pitlane::Arrival::Drop && ioc.filled == 10, "immediate keeps shown size");
    const pitlane::ArrivalHit fok = pitlane::walk_buy(pitlane::Style::All, 101, 20, asks, 2);
    expect(fok.kind == pitlane::Arrival::Drop && fok.filled == 0, "all-or-nothing short");
    const pitlane::ArrivalHit fok_ok = pitlane::walk_buy(pitlane::Style::All, 101, 8, asks, 2);
    expect(fok_ok.kind == pitlane::Arrival::Take && fok_ok.filled == 8, "all-or-nothing covered");

    expect(pitlane::session_band(9 * 60) < 0, "before the open");
    expect(pitlane::session_band(9 * 60 + 40) == 0, "first band");
    expect(pitlane::session_band(10 * 60) == 1, "ten o'clock");
    expect(pitlane::inside_span(2330, 2100, 230), "overnight window");
    expect(!pitlane::send_room(true, false, 0, 3, 99, 100, 90, 1), "too close to the limit");

    const pitlane::LagPoint pts[] = {{100, 110, 130}, {200, 0, 250}, {300, 340, 360}};
    int cursor = 0;
    const int64_t rejected = pitlane::go_delay(pts, 3, cursor, 150);
    expect(rejected < 0, "reject path is negative");
    cursor = 0;
    const int64_t back = pitlane::back_delay(pts, 3, cursor, 110);
    expect(back == 20, "reply lag");

    pitlane::TapeStamp rows[] = {{100, 90}, {200, 195}};
    const int64_t shift = pitlane::lift_locals(rows, 2, 5);
    expect(shift == 15, "lift");
    expect(rows[0].local_ns - rows[0].exch_ns == 5, "new minimum");
}

static void check_best_five() {
    pitlane::VenueCfg cfg{};
    cfg.lag.go_us[0] = 5000000;
    pitlane::PaperVenue v(cfg);
    const pitlane::Rung asks[] = {{100, 1}, {101, 1}, {102, 1}, {103, 1}, {104, 1}, {105, 1}};
    v.set_levels(1, nullptr, 0, asks, 6);
    pitlane::Intent in{};
    in.tag = 41;
    in.name = 1;
    in.acct = 1;
    in.px = 105;
    in.qty = 6;
    in.side = 1;
    in.act = 1;
    in.style = 5;
    in.off = pitlane::Off::ForceClose;
    in.force_reason = 3;
    in.stamp_us = (9 * 60 + 40) * 60 * 1000000ll;
    pitlane::Report reps[10]{};
    const pitlane::VenueOut out = v.admit(in, in.stamp_us, reps, 10);
    expect(out.why == pitlane::Why::None && reps[0].cause == 3, "best five staged with cause");
    const int n = v.on_clock(in.stamp_us + 5000000, reps, 10);
    expect(n == 2, "one fill plus expire");
    expect(reps[0].qty == 5 && reps[0].cause == 3, "five levels filled in one fill");
    expect(reps[1].phase == static_cast<uint8_t>(pitlane::Phase::Expired) && reps[1].left == 1,
           "remainder expires");
    expect(reps[1].cause == 3, "expire keeps the force reason");

    const pitlane::Rung wide[] = {{100, 1}, {101, 1}, {102, 1}, {103, 1}, {104, 1}, {105, 1}};
    const pitlane::ArrivalHit kept = pitlane::walk_buy(pitlane::Style::BestFiveRest, 105, 6, wide, 6);
    expect(kept.kind == pitlane::Arrival::Rest && kept.filled == 5, "five levels then rest");
    const pitlane::ArrivalHit quiet = pitlane::walk_buy(pitlane::Style::BestFiveRest, 99, 2, wide, 6);
    expect(quiet.kind == pitlane::Arrival::Rest && quiet.filled == 0, "rest with no cross");

    pitlane::PaperVenue again(cfg);
    again.set_levels(1, nullptr, 0, wide, 6);
    in.tag = 42;
    in.style = static_cast<uint8_t>(pitlane::Style::BestFiveRest);
    expect(again.admit(in, in.stamp_us, reps, 10).why == pitlane::Why::None, "rest style staged");
    const int rn = again.on_clock(in.stamp_us + 5000000, reps, 10);
    expect(rn == 2 && reps[0].qty == 5, "rest style fills five");
    expect(reps[1].phase == static_cast<uint8_t>(pitlane::Phase::Partial) && reps[1].left == 1,
           "balance stays working");
}

static void check_biz() {
    const int64_t stamp = (9 * 60 + 40) * 60 * 1000000ll;
    pitlane::PaperVenue venue(pitlane::VenueCfg{});
    pitlane::Intent post{};
    post.tag = 71;
    post.name = 1;
    post.acct = 1;
    post.qty = 7;
    post.biz = static_cast<uint8_t>(pitlane::Biz::CollateralIn);
    post.stamp_us = stamp;
    pitlane::Report reps[6]{};
    const pitlane::VenueOut out = venue.admit(post, stamp, reps, 6);
    expect(out.why == pitlane::Why::None && out.reports == 1, "collateral posting admitted");
    expect(reps[0].phase == static_cast<uint8_t>(pitlane::Phase::Filled) && reps[0].qty == 7 &&
               reps[0].biz == static_cast<uint8_t>(pitlane::Biz::CollateralIn),
           "posting completes locally");

    pitlane::Intent bad = post;
    bad.tag = 72;
    bad.biz = 200;
    expect(venue.admit(bad, stamp, reps, 6).why == pitlane::Why::Biz, "unknown business rejected");

    const pitlane::Rung asks[] = {{100, 5}};
    venue.set_levels(1, nullptr, 0, asks, 1);
    pitlane::Intent margin{};
    margin.tag = 73;
    margin.name = 1;
    margin.acct = 2;
    margin.qty = 3;
    margin.side = 1;
    margin.act = 1;
    margin.style = 1;
    margin.px_mode = static_cast<int8_t>(pitlane::PxMode::Market);
    margin.biz = static_cast<uint8_t>(pitlane::Biz::MarginBuy);
    margin.stamp_us = stamp;
    const pitlane::VenueOut filled = venue.admit(margin, stamp, reps, 6);
    expect(filled.why == pitlane::Why::None && filled.reports == 1, "market margin buy fills");
    expect(reps[0].phase == static_cast<uint8_t>(pitlane::Phase::Filled) && reps[0].qty == 3 && reps[0].px == 100 &&
               reps[0].biz == static_cast<uint8_t>(pitlane::Biz::MarginBuy),
           "market buy lifts the ask and keeps its business");
}

static void check_venue_edges() {
    const int64_t stamp = (9 * 60 + 40) * 60 * 1000000ll;
    pitlane::Report reps[16]{};

    // 一笔逐笔成交量只能被同价的多张委托共享一次。
    pitlane::VenueCfg cfg{};
    cfg.lot = 1;
    pitlane::PaperVenue share(cfg);
    const pitlane::Rung bids[] = {{99, 1}};
    const pitlane::Rung asks[] = {{101, 100}};
    share.set_levels(1, bids, 1, asks, 1);
    pitlane::Intent a{};
    a.name = 1;
    a.acct = 1;
    a.px = 100;
    a.qty = 10;
    a.stamp_us = stamp;
    a.side = 1;
    a.act = 1;
    a.style = 1;
    a.tag = 1;
    expect(share.admit(a, stamp, reps, 16).why == pitlane::Why::None, "share a rests");
    pitlane::Intent b = a;
    b.tag = 2;
    b.acct = 2;
    expect(share.admit(b, stamp, reps, 16).why == pitlane::Why::None, "share b rests");
    expect(share.on_print(1, 100, 10, stamp + 1, reps, 16) == 1, "one print fills one order");
    expect(reps[0].tag == 1 && reps[0].qty == 10, "print budget exhausted");

    // 价优于限价的逐笔也受成交量约束。
    pitlane::PaperVenue better(cfg);
    better.set_levels(1, bids, 1, asks, 1);
    a.tag = 3;
    b.tag = 4;
    expect(better.admit(a, stamp, reps, 16).why == pitlane::Why::None, "better a rests");
    expect(better.admit(b, stamp, reps, 16).why == pitlane::Why::None, "better b rests");
    expect(better.on_print(1, 99, 3, stamp + 1, reps, 16) == 1, "better print capped");
    expect(reps[0].qty == 3, "better print quantity");

    // set_top 在同价时保留更深档位，最优五档仍可吃到第五档。
    pitlane::PaperVenue depth(cfg);
    const pitlane::Rung ladder[] = {{100, 1}, {101, 1}, {102, 1}, {103, 1}, {104, 1}, {105, 1}};
    depth.set_levels(1, nullptr, 0, ladder, 6);
    depth.set_top(1, 0, 0, 100, 1, 100);
    pitlane::Intent five{};
    five.name = 1;
    five.acct = 3;
    five.px = 105;
    five.qty = 6;
    five.stamp_us = stamp;
    five.side = 1;
    five.act = 1;
    five.style = 5;
    five.tag = 5;
    const pitlane::VenueOut five_out = depth.admit(five, stamp, reps, 16);
    expect(five_out.reports == 2 && reps[0].qty == 5 && reps[0].left == 1, "set_top keeps five levels");
    expect(reps[1].phase == static_cast<uint8_t>(pitlane::Phase::Expired), "fifth level remainder expires");

    // 非法 act 与零价格限价单必须拒绝。
    pitlane::PaperVenue reject(cfg);
    reject.set_levels(1, nullptr, 0, asks, 1);
    pitlane::Intent bad_act = a;
    bad_act.tag = 6;
    bad_act.act = 3;
    expect(reject.admit(bad_act, stamp, reps, 16).why == pitlane::Why::Mode, "invalid act rejected");
    pitlane::Intent bad_px = a;
    bad_px.tag = 7;
    bad_px.px = 0;
    expect(reject.admit(bad_px, stamp, reps, 16).why == pitlane::Why::Book, "zero price rejected");
}

static void check_venue() {
    pitlane::VenueCfg cfg{};
    cfg.lot = 1;
    cfg.lag.go_us[0] = 5000000;
    cfg.lag.pull_us[0] = 2000000;
    cfg.rate_cap = 2;
    pitlane::PaperVenue venue(cfg);
    const int64_t stamp = (9 * 60 + 40) * 60 * 1000000ll;
    const pitlane::Rung asks[] = {{100, 2}};
    venue.set_levels(1, nullptr, 0, asks, 1);
    venue.set_band(1, 90, 110);

    pitlane::Intent buy{};
    buy.tag = 5;
    buy.name = 1;
    buy.acct = 3;
    buy.px = 100;
    buy.qty = 4;
    buy.stamp_us = stamp;
    buy.side = 1;
    buy.act = 1;
    buy.style = 1;
    pitlane::Report reps[8]{};
    pitlane::VenueOut staged = venue.admit(buy, stamp, reps, 8);
    expect(staged.why == pitlane::Why::None && staged.reports == 1, "staged");
    expect(reps[0].phase == static_cast<uint8_t>(pitlane::Phase::Staged), "not live yet");
    expect(venue.on_clock(stamp + 1000, reps, 8) == 0, "lag not elapsed");
    const int n = venue.on_clock(stamp + 5000000, reps, 8);
    expect(n == 1 && reps[0].phase == static_cast<uint8_t>(pitlane::Phase::Filled) && reps[0].qty == 4, "day fills past shown size");

    pitlane::PaperVenue rest_v(pitlane::VenueCfg{});
    const pitlane::Rung high_ask[] = {{130, 10}};
    const pitlane::Rung bid[] = {{100, 50}};
    rest_v.set_levels(1, bid, 1, high_ask, 1);
    pitlane::Intent bid_ord = buy;
    bid_ord.tag = 8;
    bid_ord.px = 100;
    bid_ord.qty = 4;
    bid_ord.stamp_us = stamp;
    pitlane::VenueOut rested = rest_v.admit(bid_ord, stamp + 1, reps, 8);
    expect(rested.why == pitlane::Why::None && reps[0].phase == static_cast<uint8_t>(pitlane::Phase::Working), "rests behind size");
    expect(rest_v.on_print(1, 100, 10, stamp + 2, reps, 8) == 0, "queue still ahead");
    expect(rest_v.on_print(1, 100, 50, stamp + 3, reps, 8) == 1 && reps[0].qty == 4, "print reaches the order");

    pitlane::PaperVenue passive(pitlane::VenueCfg{});
    passive.set_levels(1, nullptr, 0, asks, 1);
    pitlane::Intent pk = buy;
    pk.tag = 9;
    pk.style = 2;
    pk.stamp_us = stamp;
    pitlane::VenueOut denied = passive.admit(pk, stamp + 1, reps, 8);
    expect(denied.why == pitlane::Why::None && reps[0].phase == static_cast<uint8_t>(pitlane::Phase::Expired), "passive cross expires");

    pitlane::Intent again = buy;
    again.tag = 6;
    again.px = 120;
    pitlane::VenueOut band = venue.admit(again, stamp, reps, 8);
    expect(band.why == pitlane::Why::Band, "band rejection");

    pitlane::PaperVenue wash(pitlane::VenueCfg{});
    pitlane::Intent sell{};
    sell.tag = 15;
    sell.name = 2;
    sell.acct = 9;
    sell.px = 100;
    sell.qty = 3;
    sell.stamp_us = stamp;
    sell.side = 2;
    sell.act = 1;
    sell.style = 1;
    expect(wash.admit(sell, stamp, reps, 8).why == pitlane::Why::None, "sell rests");
    pitlane::Intent hit = sell;
    hit.tag = 16;
    hit.side = 1;
    expect(wash.admit(hit, stamp, reps, 8).why == pitlane::Why::Wash, "same account");

    // Cancelling or filling the resting side must drop its live count, so the same
    // crossing buy is no longer rejected as a wash.
    expect(wash.force_pull(15, stamp, reps, 8) >= 0, "pull sell");
    pitlane::Intent after_pull = hit;
    after_pull.tag = 17;
    expect(wash.admit(after_pull, stamp, reps, 8).why == pitlane::Why::None, "no wash after pull");
    expect(wash.force_pull(17, stamp, reps, 8) >= 0, "pull resting buy");

    pitlane::Intent sell2 = sell;
    sell2.tag = 18;
    expect(wash.admit(sell2, stamp, reps, 8).why == pitlane::Why::None, "sell rests again");
    expect(wash.force_fill(18, 0, 0, stamp, reps, 8) >= 0, "fill sell");
    pitlane::Intent after_fill = hit;
    after_fill.tag = 19;
    expect(wash.admit(after_fill, stamp, reps, 8).why == pitlane::Why::None, "no wash after fill");

    // Reusing a freed slot in the middle of the name list must keep slot order, so the
    // lower id still gets the print first.
    pitlane::PaperVenue reuse(pitlane::VenueCfg{});
    pitlane::Intent ord{};
    ord.name = 3;
    ord.acct = 11;
    ord.side = 2;
    ord.px = 100;
    ord.qty = 2;
    ord.stamp_us = stamp;
    ord.act = 1;
    ord.style = 1;
    ord.tag = 21;
    expect(reuse.admit(ord, stamp, reps, 8).why == pitlane::Why::None, "reuse first");
    ord.tag = 22;
    expect(reuse.admit(ord, stamp, reps, 8).why == pitlane::Why::None, "reuse second");
    ord.tag = 23;
    expect(reuse.admit(ord, stamp, reps, 8).why == pitlane::Why::None, "reuse third");
    expect(reuse.force_pull(22, stamp, reps, 8) >= 0, "reuse pull middle");
    ord.tag = 24;
    expect(reuse.admit(ord, stamp, reps, 8).why == pitlane::Why::None, "reuse middle slot");
    const int filled = reuse.on_print(3, 101, 3, stamp + 1, reps, 8);
    expect(filled == 2 && reps[0].tag == 21 && reps[1].tag == 24, "reused slot keeps order");

    pitlane::VenueCfg closed_cfg{};
    closed_cfg.trade_open = 0;
    pitlane::PaperVenue closed(closed_cfg);
    expect(closed.admit(buy, stamp, reps, 8).why == pitlane::Why::Closed, "session closed");

    pitlane::PaperVenue drill(pitlane::VenueCfg{});
    drill.set_levels(1, bid, 1, high_ask, 1);
    pitlane::Intent dord = buy;
    dord.tag = 77;
    dord.px = 100;
    dord.qty = 4;
    expect(drill.admit(dord, stamp, reps, 8).why == pitlane::Why::None, "drill admit");
    expect(drill.hang(77, 1), "hang");
    expect(drill.on_clock(stamp + 6000000, reps, 8) == 0, "hang skips clock");
    expect(drill.force_fill(77, 100, 0, stamp + 7, reps, 8) == 1 && reps[0].phase == static_cast<uint8_t>(pitlane::Phase::Filled),
           "force fill");

    pitlane::SimClock clock{};
    clock.npts = 1;
    clock.pts[0].sent_ns = 0;
    clock.pts[0].exch_ns = 3000000; // 3s go lag in µs units
    clock.pts[0].seen_ns = 3000000;
    pitlane::VenueCfg scfg{};
    scfg.clock = &clock;
    scfg.lot = 1;
    pitlane::PaperVenue sven(scfg);
    const pitlane::Rung sasks[] = {{100, 4}};
    sven.set_levels(1, nullptr, 0, sasks, 1);
    pitlane::Intent sb = buy;
    sb.tag = 88;
    sb.stamp_us = stamp;
    pitlane::VenueOut so = sven.admit(sb, stamp, reps, 8);
    expect(so.why == pitlane::Why::None && reps[0].phase == static_cast<uint8_t>(pitlane::Phase::Staged), "simclock staged");
    expect(sven.on_clock(stamp + 1000, reps, 8) == 0, "simclock lag");
    expect(sven.on_clock(stamp + 3000000, reps, 8) == 1 && reps[0].phase == static_cast<uint8_t>(pitlane::Phase::Filled),
           "simclock fill");

    pitlane::VenueCfg tcfg{};
    tcfg.tape_first = 1;
    pitlane::PaperVenue tven(tcfg);
    expect(tven.tape_first() == 1, "tape_first flag");

    pitlane::DrillBook book;
    expect(book.set(88, pitlane::DrillCue::Kill) && book.find(88) != nullptr, "drill book");
    pitlane::TouchView tv{};
    tv.bid_px = 99;
    tv.ask_px = 101;
    tv.last_px = 100;
    expect(pitlane::resolve_px(true, pitlane::TouchMode::Opp, tv) == 101, "touch opp");
    expect(pitlane::resolve_px(true, pitlane::TouchMode::Mid, tv) == 100, "touch mid");
    expect(pitlane::tape_keep(1, 1, true) == false && pitlane::tape_keep(1, 2, true), "tape keep");

    pitlane::HoldLine hold{};
    hold.long_yday = 10;
    hold.frozen_yday = 3;
    expect(pitlane::sellable_of(hold) == 7, "sellable yday");
    hold.sellable = 4;
    expect(pitlane::sellable_of(hold) == 4 && pitlane::sell_room(hold, 5) == pitlane::Cause::NoPos, "sell room");
}

static void check_calendar() {
    expect(pitlane::ymd_weekday(20240101) == 1, "monday");
    expect(pitlane::is_weekend(20240106), "saturday");
    expect(pitlane::next_session_day(20240105, nullptr) == 20240108, "skip weekend");
    pitlane::ClosedDays closed;
    expect(closed.add(20240108), "holiday");
    expect(pitlane::next_session_day(20240105, &closed) == 20240109, "skip holiday");
    expect(pitlane::session_gap(20240105, 20240109, &closed) == 1, "one session between");
    expect(pitlane::night_back_days(190000, 1) == 3, "monday night");
    expect(pitlane::night_back_days(100000, 3) == 0, "day session");
    expect(pitlane::night_back_days(20000, 1) == 2, "monday morning");
    pitlane::Span spans[4]{};
    const int ns = pitlane::future_spans(true, 21 * 60, 150, spans, 4);
    expect(ns == 4 && pitlane::minute_in_spans(23 * 60, spans, ns), "night span");
    expect(pitlane::minute_in_spans(60, spans, ns), "after midnight");
    pitlane::SessionRow row{};
    row.open_min = 9 * 60 + 30;
    row.close_min = 15 * 60;
    row.lunch0 = 11 * 60 + 30;
    row.lunch1 = 13 * 60;
    expect(pitlane::minute_tradable(row, 10 * 60) && !pitlane::minute_tradable(row, 12 * 60), "lunch");
}

static void check_sessions() {
    const pitlane::Span stock[] = {{9 * 60 + 30, 11 * 60 + 30}, {13 * 60, 15 * 60}};
    expect(pitlane::session_total_min(stock, 2) == 240, "session total");
    expect(pitlane::session_elapsed_min(stock, 2, 12 * 60) == 120, "session elapsed over lunch");
    expect(pitlane::session_remaining_min(stock, 2, 12 * 60) == 120, "session remaining over lunch");
    expect(pitlane::session_open_at(stock, 2, 9 * 60 + 30), "open at the bell");
    expect(!pitlane::session_open_at(stock, 2, 11 * 60 + 30), "close is exclusive");
    expect(pitlane::session_next_open_min(stock, 2, 12 * 60) == 60, "next open after lunch");
    expect(pitlane::session_next_close_min(stock, 2, 12 * 60) == 180, "next close from lunch");

    int shift = 0;
    expect(pitlane::session_add_min(stock, 2, 10 * 60, 30, &shift) == 10 * 60 + 30 && shift == 0, "add inside");
    expect(pitlane::session_add_min(stock, 2, 10 * 60, 120, &shift) == 13 * 60 + 30 && shift == 0, "add across lunch");
    expect(pitlane::session_add_min(stock, 2, 10 * 60, 240, &shift) == 10 * 60 && shift == 1, "add one session day");
    expect(pitlane::session_add_min(stock, 2, 13 * 60 + 30, 180, &shift) == 11 * 60 && shift == 1, "add into next day");
    expect(pitlane::session_add_min(stock, 2, 10 * 60, -30, &shift) == 9 * 60 + 30 && shift == 0, "negative add");

    expect(pitlane::session_sub_min(stock, 2, 10 * 60, 30, &shift) == 9 * 60 + 30 && shift == 0, "sub inside");
    expect(pitlane::session_sub_min(stock, 2, 11 * 60 + 30, 30, &shift) == 11 * 60 && shift == 0, "sub from the close");
    expect(pitlane::session_sub_min(stock, 2, 13 * 60, 1, &shift) == 11 * 60 + 29 && shift == 0, "sub across lunch");
    expect(pitlane::session_sub_min(stock, 2, 9 * 60 + 30, 1, &shift) == 14 * 60 + 59 && shift == -1,
           "sub into yesterday");
    expect(pitlane::session_sub_min(stock, 2, 10 * 60, 240, &shift) == 10 * 60 && shift == -1, "sub one session day");

    const pitlane::Span night[] = {{21 * 60, 150}};
    expect(pitlane::session_total_min(night, 1) == 330, "night total");
    expect(pitlane::session_elapsed_min(night, 1, 60) == 60, "night elapsed after midnight");
    expect(pitlane::session_remaining_min(night, 1, 60) == 270, "night remaining");
    expect(pitlane::session_open_at(night, 1, 120) && !pitlane::session_open_at(night, 1, 150), "night open");
    expect(pitlane::session_next_open_min(night, 1, 120) == 0, "night is open after midnight");
    expect(pitlane::session_next_open_min(night, 1, 150) == 1110, "night next open");
    expect(pitlane::session_add_min(night, 1, 60, 270, &shift) == 0 && shift == 1, "night add rolls the day");
    expect(pitlane::session_add_min(night, 1, 23 * 60 + 50, 160, &shift) == 150 && shift == 1, "night add across midnight");
    expect(pitlane::session_sub_min(night, 1, 60, 1, &shift) == 59 && shift == 0, "night sub minute");
    expect(pitlane::session_sub_min(night, 1, 30, 60, &shift) == 23 * 60 + 30 && shift == -1, "night sub across midnight");

    const pitlane::Span empty[] = {{600, 600}};
    expect(pitlane::session_total_min(empty, 1) == 0, "empty span");
    expect(pitlane::session_add_min(empty, 1, 600, 30, &shift) == 600 && shift == 0, "empty add is a no-op");
    expect(pitlane::session_next_open_min(nullptr, 0, 600) == 0, "no session table");
}

static void check_session_frame() {
    // Profile selection: the exchange code decides inside the class.
    pitlane::SessionProfileSpec spec = pitlane::session_profile_for("hkstock", "00700.HK");
    expect(spec.kind == pitlane::SessionProfile::HkStock, "hk profile");
    spec = pitlane::session_profile_for("astock", "600519.SH");
    expect(spec.kind == pitlane::SessionProfile::AStock, "main board profile");
    spec = pitlane::session_profile_for("astock", "688981.SH");
    expect(spec.kind == pitlane::SessionProfile::AStockAfterHours, "star after hours");
    spec = pitlane::session_profile_for("etf", "510300.SH");
    expect(spec.kind == pitlane::SessionProfile::AStock, "etf profile");
    spec = pitlane::session_profile_for("option", "10007231.SH");
    expect(spec.kind == pitlane::SessionProfile::CnOption, "listed option profile");
    spec = pitlane::session_profile_for("future", "rb2612");
    expect(spec.kind == pitlane::SessionProfile::FutureNight && spec.night_close_sec == 23 * 3600, "rb night");
    spec = pitlane::session_profile_for("future", "au2612");
    expect(spec.kind == pitlane::SessionProfile::FutureNight && spec.night_close_sec == 2 * 3600 + 1800,
           "au night 02:30");
    spec = pitlane::session_profile_for("future", "cu2612");
    expect(spec.night_close_sec == 3600, "cu night 01:00");
    spec = pitlane::session_profile_for("future", "bc2612");
    expect(spec.kind == pitlane::SessionProfile::FutureNight && spec.night_close_sec == 3600, "bc night 01:00");
    spec = pitlane::session_profile_for("future", "nr2612");
    expect(spec.kind == pitlane::SessionProfile::FutureNight && spec.night_close_sec == 23 * 3600, "nr night 23:00");
    spec = pitlane::session_profile_for("future", "lu2612");
    expect(spec.night_close_sec == 23 * 3600, "lu night 23:00");
    spec = pitlane::session_profile_for("future", "ec2612");
    expect(spec.kind == pitlane::SessionProfile::FutureDay, "ec has no night session");
    spec = pitlane::session_profile_for("future", "fg2612");
    expect(spec.kind == pitlane::SessionProfile::FutureNight && spec.night_close_sec == 23 * 3600,
           "czce glass night");
    spec = pitlane::session_profile_for("future", "si2612");
    expect(spec.kind == pitlane::SessionProfile::FutureDay, "gfex no night");
    spec = pitlane::session_profile_for("future", "IF2612");
    expect(spec.kind == pitlane::SessionProfile::IndexFuture, "index future");
    spec = pitlane::session_profile_for("future", "T2612");
    expect(spec.kind == pitlane::SessionProfile::BondFuture, "bond future");
    spec = pitlane::session_profile_for("future", "mystery");
    expect(spec.kind == pitlane::SessionProfile::FutureDay, "unknown product keeps the day ladder");
    spec = pitlane::session_profile_for("usstock", "AAPL");
    expect(spec.kind == pitlane::SessionProfile::UsStock, "us profile");
    spec = pitlane::session_profile_for("other", "X");
    expect(spec.kind == pitlane::SessionProfile::Unknown, "unmodelled class is never gated");
    // Stock Connect trades on the mainland session even when the gateway that
    // carries it reports the Hong Kong class.
    spec = pitlane::session_profile_for("hkstock", "600519.HKSH");
    expect(spec.kind == pitlane::SessionProfile::AStock, "stock connect SH uses the mainland ladder");
    spec = pitlane::session_profile_for("hkstock", "300750.HKSZ");
    expect(spec.kind == pitlane::SessionProfile::AStockAfterHours, "stock connect ChiNext keeps the tail");
    spec = pitlane::session_profile_for("hkstock", "00700.HK");
    expect(spec.kind == pitlane::SessionProfile::HkStock, "a local HK share keeps the HK ladder");
    expect(spec.tz_offset_min == 8 * 60, "built-in China/HK ladders pin UTC+08:00");

    // Profile ids round trip, including the night close.
    char id[24]{};
    spec.kind = pitlane::SessionProfile::FutureNight;
    spec.night_close_sec = 2 * 3600 + 1800;
    (void)pitlane::session_profile_id(spec, id, sizeof id);
    expect(std::strcmp(id, "future-night-0230") == 0, "night id");
    pitlane::SessionProfileSpec back{};
    expect(pitlane::session_profile_parse(id, back) && back.kind == pitlane::SessionProfile::FutureNight &&
               back.night_close_sec == 2 * 3600 + 1800 && back.tz_offset_min == 8 * 60,
           "night id parses");
    expect(!pitlane::session_profile_parse("future-night-9999", back), "bad night id");
    expect(!pitlane::session_profile_parse("", back), "empty id");
    // The raw ladder tests below inspect venue-local seconds directly, so
    // reset the built-in spec's timezone after the profile-selection checks.
    spec.tz_offset_min = pitlane::kTzServerLocal;

    // A-share ladder on a Tuesday, 2026-12-08. Since July 2026 the after-hours
    // fixed-price tail covers all SSE/SZSE shares and ETFs, not only STAR/ChiNext.
    pitlane::SessionDay cn{};
    spec.kind = pitlane::SessionProfile::AStock;
    spec.night_close_sec = 0;
    expect(pitlane::session_day_build(20261208, spec, nullptr, cn) == 8, "a-share spans");
    const auto kind_at = [](const pitlane::SessionDay& d, int32_t sec) {
        const pitlane::PhaseSpan* s = pitlane::session_phase_at(d, sec);
        return s ? s->kind : pitlane::PhaseKind::Closed;
    };
    expect(kind_at(cn, 9 * 3600) == pitlane::PhaseKind::Closed, "a-share before the auction");
    expect(kind_at(cn, 9 * 3600 + 15 * 60) == pitlane::PhaseKind::Auction, "a-share auction");
    expect(kind_at(cn, 9 * 3600 + 20 * 60) == pitlane::PhaseKind::AuctionNoCancel, "a-share no-cancel window");
    expect(kind_at(cn, 9 * 3600 + 25 * 60) == pitlane::PhaseKind::PreOpen, "a-share frozen after the match");
    expect(kind_at(cn, 9 * 3600 + 30 * 60) == pitlane::PhaseKind::Continuous, "a-share continuous");
    expect(kind_at(cn, 12 * 3600) == pitlane::PhaseKind::Break, "a-share lunch");
    expect(kind_at(cn, 14 * 3600 + 57 * 60) == pitlane::PhaseKind::CloseAuction, "a-share close auction");
    expect(kind_at(cn, 15 * 3600) == pitlane::PhaseKind::AfterHours, "a-share after hours from the close");
    expect(kind_at(cn, 15 * 3600 + 10 * 60) == pitlane::PhaseKind::AfterHours, "a-share after hours");
    expect(kind_at(cn, 15 * 3600 + 31 * 60) == pitlane::PhaseKind::Closed, "a-share after hours ends");
    expect(cn.session == 1 && cn.half == 0, "a-share session day");
    const pitlane::PhaseSpan* auc = pitlane::session_phase_at(cn, 9 * 3600 + 16 * 60);
    expect(auc && auc->order && auc->cancel, "auction accepts orders and cancels");
    const pitlane::PhaseSpan* froze = pitlane::session_phase_at(cn, 9 * 3600 + 21 * 60);
    expect(froze && froze->order && !froze->cancel, "no-cancel window refuses cancels only");
    const pitlane::PhaseSpan* close_auc = pitlane::session_phase_at(cn, 14 * 3600 + 58 * 60);
    expect(close_auc && close_auc->order && !close_auc->cancel, "close auction takes orders, not cancels");
    const pitlane::PhaseSpan* ah_tail = pitlane::session_phase_at(cn, 15 * 3600 + 10 * 60);
    expect(ah_tail && ah_tail->order && ah_tail->cancel, "after-hours tail takes orders and cancels");
    expect(pitlane::phase_limit_only(pitlane::PhaseKind::Auction) &&
               pitlane::phase_limit_only(pitlane::PhaseKind::AuctionNoCancel) &&
               pitlane::phase_limit_only(pitlane::PhaseKind::CloseAuction) &&
               pitlane::phase_limit_only(pitlane::PhaseKind::AfterHours) &&
               !pitlane::phase_limit_only(pitlane::PhaseKind::Continuous) &&
               !pitlane::phase_limit_only(pitlane::PhaseKind::AuctionMatch),
           "limit-only phase classification");

    // The STAR after-hours tail still exists and shares the same ladder.
    spec.kind = pitlane::SessionProfile::AStockAfterHours;
    pitlane::SessionDay star{};
    expect(pitlane::session_day_build(20261208, spec, nullptr, star) == 8, "star spans");
    expect(kind_at(star, 15 * 3600 + 2 * 60) == pitlane::PhaseKind::AfterHours, "star after hours after the bell");
    expect(kind_at(star, 15 * 3600 + 10 * 60) == pitlane::PhaseKind::AfterHours, "star after hours");
    expect(kind_at(star, 15 * 3600 + 31 * 60) == pitlane::PhaseKind::Closed, "star after hours ends");

    // Weekend and holiday carry no spans.
    pitlane::SessionDay sat{};
    spec.kind = pitlane::SessionProfile::AStock;
    expect(pitlane::session_day_build(20261212, spec, nullptr, sat) == 0 && sat.session == 0, "weekend shut");
    pitlane::ClosedDays closed;
    expect(closed.add(20261208), "holiday add");
    pitlane::SessionCal cal{};
    cal.closed = &closed;
    expect(pitlane::session_day_build(20261208, spec, cal, sat) == 0, "holiday shut");

    // Hong Kong keeps its own ladder and closes at 16:08.
    spec.kind = pitlane::SessionProfile::HkStock;
    pitlane::SessionDay hk{};
    expect(pitlane::session_day_build(20261208, spec, nullptr, hk) == 9, "hk spans");
    expect(kind_at(hk, 9 * 3600) == pitlane::PhaseKind::Auction, "hk opening auction");
    expect(kind_at(hk, 9 * 3600 + 16 * 60) == pitlane::PhaseKind::AuctionNoCancel, "hk no-cancel");
    expect(kind_at(hk, 9 * 3600 + 21 * 60) == pitlane::PhaseKind::PreOpen, "hk freeze");
    expect(kind_at(hk, 9 * 3600 + 29 * 60) == pitlane::PhaseKind::AuctionNoCancel, "hk order input");
    expect(kind_at(hk, 12 * 3600 + 30 * 60) == pitlane::PhaseKind::Break, "hk lunch");
    expect(kind_at(hk, 16 * 3600 + 4 * 60) == pitlane::PhaseKind::CloseAuction, "hk cas");
    expect(kind_at(hk, 16 * 3600 + 9 * 60) == pitlane::PhaseKind::PreOpen, "hk random close window");
    expect(kind_at(hk, 16 * 3600 + 10 * 60) == pitlane::PhaseKind::Closed, "hk shut after the random close");

    // A half day stops at noon with no closing auction.
    pitlane::SessionDay hk_half{};
    expect(pitlane::hk_half_day(20261224), "christmas eve is short");
    expect(pitlane::session_day_build(20261224, spec, nullptr, hk_half) == 5 && hk_half.half == 1, "hk half spans");
    expect(kind_at(hk_half, 11 * 3600) == pitlane::PhaseKind::Continuous, "half day still trades at 11:00");
    expect(kind_at(hk_half, 12 * 3600) == pitlane::PhaseKind::Closed, "half day shut at noon");
    pitlane::ClosedDays half;
    expect(half.add(20261223) && pitlane::hk_half_day(20261223) == false, "half table accepts extra days");
    cal.halfday = &half;
    expect(pitlane::session_day_build(20261223, spec, cal, hk_half) == 5 && hk_half.half == 1,
           "configured half day");

    // A commodity night session wraps midnight: the morning tail belongs to the
    // frame that began the evening before. Both evening and day sessions open
    // with a five-minute call auction split into declaration and matching.
    spec.kind = pitlane::SessionProfile::FutureNight;
    spec.night_close_sec = 2 * 3600 + 1800;
    pitlane::SessionDay prev{};
    pitlane::SessionDay night{};
    expect(pitlane::session_day_build(20261208, spec, nullptr, prev) == 10, "night day spans");
    expect(pitlane::session_day_build(20261209, spec, nullptr, night) == 10, "next day spans");
    const pitlane::PhaseSpan* tail = pitlane::session_phase_lookup(prev, night, 3600);
    expect(tail && tail->kind == pitlane::PhaseKind::Continuous, "night tail after midnight");
    expect(pitlane::session_phase_lookup(prev, night, 3 * 3600) == nullptr, "night tail ends");
    expect(pitlane::session_span_remaining(*tail, 3600) == 5400, "ninety minutes left in the night");
    expect(pitlane::session_span_remaining(*tail, 2 * 3600 + 30 * 60) == 0, "night tail is done at the close");
    expect(kind_at(night, 16 * 3600) == pitlane::PhaseKind::Closed, "between sessions");
    expect(kind_at(night, 20 * 3600 + 56 * 60) == pitlane::PhaseKind::Auction, "night auction declaration");
    expect(kind_at(night, 20 * 3600 + 59 * 60 + 30) == pitlane::PhaseKind::AuctionMatch, "night auction matching");
    expect(kind_at(night, 21 * 3600) == pitlane::PhaseKind::Continuous, "the evening session is open");
    expect(kind_at(night, 22 * 3600) == pitlane::PhaseKind::Continuous, "night continuous");
    expect(kind_at(night, 8 * 3600 + 56 * 60) == pitlane::PhaseKind::Auction, "day auction declaration");
    expect(kind_at(night, 8 * 3600 + 59 * 60 + 30) == pitlane::PhaseKind::AuctionMatch, "day auction matching");
    const pitlane::PhaseSpan* n_auc = pitlane::session_phase_at(night, 20 * 3600 + 56 * 60);
    expect(n_auc && n_auc->order && n_auc->cancel, "future auction declaration takes orders and cancels");
    const pitlane::PhaseSpan* n_match = pitlane::session_phase_at(night, 20 * 3600 + 59 * 60 + 30);
    expect(n_match && !n_match->order && !n_match->cancel, "future auction matching takes neither");
    expect(kind_at(night, 10 * 3600 + 20 * 60) == pitlane::PhaseKind::Break, "mid-morning break");
    expect(kind_at(night, 15 * 3600) == pitlane::PhaseKind::Closed, "night product closed at 15:00");

    // The evening session is cancelled before a statutory holiday. A weekend
    // does not cancel Friday night's session.
    {
        pitlane::ClosedDays hol;
        expect(hol.add(20261211), "holiday add for night");
        pitlane::SessionCal ncal{};
        ncal.closed = &hol;
        pitlane::SessionDay off{};
        expect(pitlane::session_day_build(20261210, spec, ncal, off) == 7,
               "night off before a holiday keeps the day ladder");
        expect(kind_at(off, 21 * 3600) == pitlane::PhaseKind::Closed, "no night session before a holiday");
        expect(kind_at(off, 8 * 3600 + 56 * 60) == pitlane::PhaseKind::Auction, "day auction still runs");
        pitlane::SessionDay friday{};
        expect(pitlane::session_day_build(20261211, spec, nullptr, friday) == 10, "friday night trades");
        expect(kind_at(friday, 21 * 3600) == pitlane::PhaseKind::Continuous, "friday night open");
    }

    // CFFEX closes at 15:00 for index and 15:15 for treasury futures; index
    // futures add a closing call auction.
    spec.kind = pitlane::SessionProfile::IndexFuture;
    pitlane::SessionDay idx{};
    expect(pitlane::session_day_build(20261208, spec, nullptr, idx) == 6, "index spans");
    expect(kind_at(idx, 9 * 3600 + 26 * 60) == pitlane::PhaseKind::Auction, "index auction");
    expect(kind_at(idx, 9 * 3600 + 29 * 60 + 30) == pitlane::PhaseKind::AuctionMatch, "index auction matching");
    expect(kind_at(idx, 9 * 3600 + 31 * 60) == pitlane::PhaseKind::Continuous, "index continuous");
    expect(kind_at(idx, 14 * 3600 + 58 * 60) == pitlane::PhaseKind::CloseAuction, "index close auction");
    expect(kind_at(idx, 15 * 3600) == pitlane::PhaseKind::Closed, "index shut at 15:00");
    spec.kind = pitlane::SessionProfile::BondFuture;
    pitlane::SessionDay bond{};
    expect(pitlane::session_day_build(20261208, spec, nullptr, bond) == 5, "bond spans");
    expect(kind_at(bond, 9 * 3600 + 29 * 60 + 30) == pitlane::PhaseKind::AuctionMatch, "bond auction matching");
    expect(kind_at(bond, 15 * 3600 + 10 * 60) == pitlane::PhaseKind::Continuous, "bond future trades to 15:15");
    expect(kind_at(bond, 15 * 3600 + 16 * 60) == pitlane::PhaseKind::Closed, "bond future shut");

    // A us stock and an unmodelled class carry no ladder, so nothing gates them.
    spec.kind = pitlane::SessionProfile::UsStock;
    pitlane::SessionDay us{};
    expect(pitlane::session_day_build(20261208, spec, nullptr, us) == 0 && us.session == 1, "us has no ladder");

    // Next open is the earliest begin after the given second.
    spec.kind = pitlane::SessionProfile::AStock;
    expect(pitlane::session_next_begin(cn, 9 * 3600) == 9 * 3600 + 15 * 60, "next open before the auction");
    expect(pitlane::session_next_begin(cn, 9 * 3600 + 15 * 60) == 9 * 3600 + 20 * 60, "next begin after the bell");
    expect(pitlane::session_next_begin(cn, 15 * 3600) == -1, "no more spans today");
    expect(pitlane::session_day_open(cn) && !pitlane::session_day_open(sat), "day open flag");

    // Phase names travel to the console as JSON keys.
    expect(std::strcmp(pitlane::phase_kind_name(pitlane::PhaseKind::AuctionNoCancel), "auction_nocancel") == 0,
           "phase name");
    expect(std::strcmp(pitlane::phase_kind_name(pitlane::PhaseKind::AuctionMatch), "auction_match") == 0,
           "auction match name");
    expect(pitlane::phase_kind_from_name("close_auction") == pitlane::PhaseKind::CloseAuction, "phase parse");
    expect(pitlane::phase_kind_from_name("auction_match") == pitlane::PhaseKind::AuctionMatch,
           "auction match parse");
    expect(pitlane::phase_kind_from_name("nonsense") == pitlane::PhaseKind::Closed, "unknown phase");

    int32_t ymd = 0;
    int32_t sec = 0;
    expect(pitlane::session_clock(1796000000000000LL, ymd, sec) && ymd >= 20260101, "clock split");
    const int64_t stamp = pitlane::session_stamp_us(20261208, 9 * 3600 + 30 * 60);
    int32_t ymd2 = 0;
    int32_t sec2 = 0;
    expect(stamp > 0 && pitlane::session_clock(stamp, ymd2, sec2) && ymd2 == 20261208 &&
               sec2 == 9 * 3600 + 30 * 60,
           "stamp round trip");
}

static void check_session_custom() {
    char path[96];
    std::snprintf(path, sizeof path, "/tmp/pitlane_sessions_%d.conf", static_cast<int>(::getpid()));
    std::FILE* f = std::fopen(path, "w");
    expect(f != nullptr, "custom sessions open");
    if (f) {
        std::fputs("# custom profiles\n"
                   "profile = test-krx tz=+09:00 08:30-09:00:m 09:00-15:20:c 15:20-15:30:x\n"
                   "profile = test-us tz=-05:00 calendar=shared 09:30-16:00:c\n"
                   "profile = test-247 tz=local weekend=none calendar=none 00:00-23:59:c\n"
                   "profile = bad-line\n",
                   f);
        std::fclose(f);
    }
    pitlane::SessionProfileTable table;
    int bad = 0;
    const bool loaded = table.load(path, &bad);
    expect(loaded && table.count() == 3 && bad == 1, "custom sessions load and skip bad line");
    std::remove(path);
    std::snprintf(path, sizeof path, "/tmp/pitlane-missing-%d.conf", static_cast<int>(::getpid()));
    pitlane::SessionProfileTable missing;
    expect(!missing.load(path) && missing.count() == 0, "missing sessions conf");

    const pitlane::SessionProfileSpec* krx = table.find("test-krx");
    expect(krx && krx->kind == pitlane::SessionProfile::Custom && krx->tz_offset_min == 9 * 60 &&
               krx->custom_n == 3,
           "custom krx spec");
    char id[24]{};
    (void)pitlane::session_profile_id(*krx, id, sizeof id);
    expect(std::strcmp(id, "test-krx") == 0, "custom profile id");
    // Duplicate ids replace rather than consume a second slot.
    expect(table.add("test-krx", *krx) && table.count() == 3, "custom profile replace");

    // The day offset comes from the venue timezone; compute the server offset
    // the same way the session builder does so the test is timezone-agnostic.
    const int32_t ymd = 20261208;
    std::tm tm{};
    tm.tm_year = ymd / 10000 - 1900;
    tm.tm_mon = (ymd / 100) % 100 - 1;
    tm.tm_mday = ymd % 100;
    tm.tm_hour = 12;
    tm.tm_isdst = -1;
    std::tm loc{};
    const time_t t = std::mktime(&tm);
    (void)localtime_r(&t, &loc);
    const int32_t shift = static_cast<int32_t>(loc.tm_gmtoff / 60 - 9 * 60) * 60;
    const auto mod = [](int32_t v) {
        v %= 86400;
        return v < 0 ? v + 86400 : v;
    };
    pitlane::SessionDay day{};
    expect(pitlane::session_day_build(ymd, *krx, nullptr, day) == 3, "custom day spans");
    const pitlane::PhaseSpan* s0 = pitlane::session_phase_at(day, mod(8 * 3600 + 30 * 60 + shift));
    const pitlane::PhaseSpan* s1 = pitlane::session_phase_at(day, mod(9 * 3600 + shift));
    const pitlane::PhaseSpan* s2 = pitlane::session_phase_at(day, mod(15 * 3600 + 25 * 60 + shift));
    expect(s0 && s0->kind == pitlane::PhaseKind::AuctionMatch && !s0->order && !s0->cancel,
           "custom timezone shift and match span");
    expect(s1 && s1->kind == pitlane::PhaseKind::Continuous && s1->order && s1->cancel,
           "custom continuous span");
    expect(s2 && s2->kind == pitlane::PhaseKind::CloseAuction && s2->order && !s2->cancel,
           "custom close auction span");
    expect(pitlane::session_phase_at(day, mod(15 * 3600 + 31 * 60 + shift)) == nullptr,
           "custom span closes");

    // Weekend mask and the shared-calendar switch.
    pitlane::SessionDay sat{};
    expect(pitlane::session_day_build(20261212, *krx, nullptr, sat) == 0, "custom weekend mask shuts saturday");
    const pitlane::SessionProfileSpec* all_week = table.find("test-247");
    expect(all_week && pitlane::session_day_build(20261212, *all_week, nullptr, sat) == 1,
           "custom weekend=none trades saturday");
    pitlane::ClosedDays hol;
    expect(hol.add(ymd), "custom holiday add");
    pitlane::SessionCal cal{};
    cal.closed = &hol;
    const pitlane::SessionProfileSpec* us = table.find("test-us");
    pitlane::SessionDay us_day{};
    expect(us && pitlane::session_day_build(ymd, *us, cal, us_day) == 0, "custom calendar=shared honours holiday");
    pitlane::SessionDay krx_holiday{};
    expect(pitlane::session_day_build(ymd, *krx, cal, krx_holiday) == 3,
           "custom calendar=none ignores shared holiday");
    // A custom row round-trips through SessionBook with its own id.
    pitlane::SessionDay prev{};
    expect(pitlane::session_day_build(20261207, *krx, nullptr, prev) == 3, "custom prev day");
    pitlane::SessionBook book;
    expect(book.put("test-krx", *krx, prev, day) == 0, "custom book put");
    pitlane::SessionPhaseView view{};
    expect(book.phase("test-krx", mod(9 * 3600 + shift), view) && view.known &&
               view.kind == pitlane::PhaseKind::Continuous && view.order && view.cancel,
           "custom book phase");
}

static void check_session_board() {
    pitlane::SessionBook book;
    pitlane::SessionProfileSpec a = pitlane::session_profile_for("astock", "600519.SH");
    pitlane::SessionProfileSpec h = pitlane::session_profile_for("hkstock", "00700.HK");
    // The raw ladder checks below use server-local seconds directly.
    a.tz_offset_min = pitlane::kTzServerLocal;
    h.tz_offset_min = pitlane::kTzServerLocal;
    pitlane::SessionDay prev{};
    pitlane::SessionDay today{};
    (void)pitlane::session_day_build(20261207, a, nullptr, prev);
    (void)pitlane::session_day_build(20261208, a, nullptr, today);
    expect(book.put("astock", a, prev, today) == 0, "book put");
    expect(book.put("astock", a, prev, today) == 0 && book.count() == 1, "book put replaces");
    pitlane::SessionDay hp{};
    pitlane::SessionDay ht{};
    (void)pitlane::session_day_build(20261207, h, nullptr, hp);
    (void)pitlane::session_day_build(20261208, h, nullptr, ht);
    expect(book.put("hkstock", h, hp, ht) == 1 && book.count() == 2, "book second row");

    pitlane::SessionPhaseView view{};
    expect(book.phase("astock", 10 * 3600, view) && view.known && view.order && view.cancel &&
               view.kind == pitlane::PhaseKind::Continuous,
           "book phase continuous");
    expect(book.phase("hkstock", 9 * 3600 + 16 * 60, view) && view.known && view.order && !view.cancel,
           "book phase hk no cancel");
    expect(!book.phase("missing", 10 * 3600, view) && view.known == 0, "book unknown id");
    expect(book.phase("astock", 15 * 3600, view) && view.known &&
               view.kind == pitlane::PhaseKind::AfterHours,
           "book after-hours tail after the close");
    expect(book.phase("astock", 15 * 3600 + 31 * 60, view) && view.known == 0 &&
               view.kind == pitlane::PhaseKind::Closed,
           "book after the close");
    expect(view.next_begin_sec == -1, "nothing left today");

    // Two profiles with the same id from different instruments collapse to one row.
    const char* classes[] = {"astock", "astock", "future", "future", "usstock"};
    const char* codes[] = {"600519.SH", "000001.SZ", "rb2612", "rb2701", "AAPL"};
    pitlane::SessionBook built;
    const int rows = pitlane::session_book_build(
        built, 5, [&](int i) { return pitlane::session_profile_for(classes[i], codes[i]); },
        pitlane::SessionCal{}, 20261208);
    expect(rows == 3, "profile rows collapse");
    built.clear();
    expect(built.count() == 0, "book clear");
}

static void check_session_server_timezone() {
    // Server in New York, venue in UTC+08:00: a Monday morning venue session
    // lands on Sunday evening server time. The server-day frame must still
    // validate Monday (open), and Friday evening must not treat Saturday as a
    // weekday morning.
    char saved[64]{};
    const char* old_tz = std::getenv("TZ");
    const bool had_tz = old_tz != nullptr;
    if (had_tz) std::snprintf(saved, sizeof saved, "%s", old_tz);
    setenv("TZ", "America/New_York", 1);
    tzset();
    pitlane::SessionProfileSpec a = pitlane::session_profile_for("astock", "600519.SH");
    pitlane::SessionDay sun_ev{};
    const int n_sun = pitlane::session_day_build_server(20261206, a, nullptr, sun_ev);
    expect(n_sun > 0 && sun_ev.session == 1, "server tz sunday frame has venue monday");
    const pitlane::PhaseSpan* p = pitlane::session_phase_at(sun_ev, 20 * 3600 + 30 * 60);
    expect(p != nullptr && p->kind == pitlane::PhaseKind::Continuous, "server tz sunday evening is venue monday");
    p = pitlane::session_phase_at(sun_ev, 22 * 3600 + 45 * 60);
    expect(p != nullptr && p->kind == pitlane::PhaseKind::Break, "server tz sunday lunch break");
    pitlane::SessionDay mon{};
    const int n_mon = pitlane::session_day_build_server(20261207, a, nullptr, mon);
    expect(n_mon > 0 && mon.session == 1, "server tz monday frame");
    p = pitlane::session_phase_at(mon, 3600);
    expect(p != nullptr && p->kind == pitlane::PhaseKind::Continuous, "server tz monday 01:00 is venue monday afternoon");
    p = pitlane::session_phase_at(mon, 20 * 3600 + 30 * 60);
    expect(p != nullptr && p->kind == pitlane::PhaseKind::Continuous, "server tz monday evening is venue tuesday open");
    pitlane::SessionDay fri{};
    (void)pitlane::session_day_build_server(20261211, a, nullptr, fri);
    expect(pitlane::session_phase_at(fri, 20 * 3600 + 30 * 60) == nullptr,
           "server tz friday evening is venue saturday closed");
    pitlane::SessionDay sun{};
    (void)pitlane::session_day_build_server(20261213, a, nullptr, sun);
    p = pitlane::session_phase_at(sun, 20 * 3600 + 30 * 60);
    expect(p != nullptr && p->kind == pitlane::PhaseKind::Continuous, "server tz sunday is venue monday open");
    if (had_tz)
        setenv("TZ", saved, 1);
    else
        unsetenv("TZ");
    tzset();
}

static void check_quote() {
    pitlane::QuoteFold<8> book;
    pitlane::FoldEdit bad[] = {{pitlane::FoldOp::Add, 1, 10, 1}, {pitlane::FoldOp::Add, 1, 0, 1}};
    expect(!book.apply(bad, 2) && !book.built() && book.bid_count() == 0, "bad batch leaves the book");

    pitlane::FoldEdit edits[] = {
        {pitlane::FoldOp::Add, 1, 10, 4},
        {pitlane::FoldOp::Add, 1, 11, 2},
        {pitlane::FoldOp::Add, 2, 12, 3},
        {pitlane::FoldOp::Set, 2, 12, 5},
    };
    expect(book.apply(edits, 4), "apply book");
    pitlane::FoldLevel top[4]{};
    expect(book.copy(1, top, 4) == 2 && top[0].px == 11 && top[0].qty == 2 && top[1].px == 10, "bid best first");
    expect(book.copy(2, top, 4) == 1 && top[0].px == 12 && top[0].qty == 5, "ask set");

    pitlane::FoldEdit again[] = {{pitlane::FoldOp::Add, 1, 11, 1}};
    expect(!book.apply(again, 1) && book.bid_count() == 2, "add refuses an existing price");
    pitlane::FoldEdit drop[] = {{pitlane::FoldOp::Del, 1, 11, 0}};
    expect(book.apply(drop, 1) && book.bid_count() == 1, "delete");

    pitlane::PrintLog<4> prints;
    expect(prints.push(12, 1, 2), "print");
    expect(book.copy(2, top, 4) == 1 && top[0].qty == 5, "print does not touch the book");

    pitlane::DayRoll<4> roll;
    expect(roll.on_msg(60ull * 1000000ull, 10, 1), "minute");
    expect(roll.on_msg(60ull * 1000000ull + 10, 12, 2), "same minute");
    expect(!roll.on_msg(10, 99, 1), "stale clock");
    uint64_t minute = 0;
    int64_t hi = 0, lo = 0, vol = 0;
    expect(roll.at(0, &minute, &hi, &lo, &vol) && hi == 12 && lo == 10 && vol == 3, "bar");
    expect(roll.on_msg(60ull * 1000000ull + 86400000000ull, 8, 1), "next day");
    expect(roll.size() == 1 && roll.at(0, &minute, &hi, &lo, &vol) && hi == 8, "old minute dropped");
}

void check_walk() {
    const pitlane::PxBand bands[] = {{0, 1000, 1}, {1000, 5000, 5}};
    expect(pitlane::band_at_hold(bands, 2, 1000) == 0, "boundary stays on the lower band");
    expect(pitlane::walk_up(bands, 2, 998, 3, 0, 0) == 1005, "cross a band upward");
    expect(pitlane::walk_down(bands, 2, 1005, 2, 0, 0) == 999, "cross a band downward");
    expect(pitlane::walk_up(bands, 2, 990, 100, 0, 1000) == 1000, "clamp high");
    expect(pitlane::walk_down(bands, 2, 3, 10, 1, 1000) == 1, "clamp low");

    pitlane::TickGrid grid{};
    expect(grid.load(bands, 2, 0, 10000), "tick grid load");
    expect(grid.floor_px(1003) == 1000 && grid.ceil_px(1003) == 1005, "tick grid snap");
    expect(grid.walk_up(998, 3) == 1005 && grid.cursor == 1, "tick grid cursor");

    pitlane::Span spans[4]{};
    const int n = pitlane::future_spans(true, 21 * 60, 23 * 60, spans, 4);
    expect(n == 4, "future spans");
    expect(pitlane::span_index(21 * 60 + 30, spans, n) == 0, "night span");
    expect(pitlane::span_index(12 * 60, spans, n) < 0, "between sessions");
    pitlane::SessionRow row{};
    row.open_min = 9 * 60 + 30;
    row.close_min = 15 * 60;
    row.lunch0 = 11 * 60 + 30;
    row.lunch1 = 13 * 60;
    expect(pitlane::session_part(row, 12 * 60) == pitlane::SessionPart::Lunch, "lunch");
    expect(pitlane::session_part(row, 10 * 60) == pitlane::SessionPart::Open, "morning");
}

static void check_bar() {
    pitlane::BarFold bars(60);
    pitlane::Bar closed{};
    expect(bars.on_tick(10, 100, 1, true, &closed) && bars.current().open == 100, "open bar");
    expect(bars.on_tick(20, 110, 2, true, &closed) && bars.current().high == 110 && bars.current().vol == 3, "update");
    expect(!bars.on_tick(30, 90, 1, false, &closed) && bars.current().close == 110, "session flag skips the tick");
    expect(bars.on_tick(70, 80, 1, true, &closed) && closed.open == 100 && closed.close == 110, "next bucket");
    expect(bars.current().start_us == 60 && bars.current().open == 80, "new bar");
}

void check_window() {
    pitlane::PriceWindow<128> book;
    expect(!book.set(1, 100, 1), "unbound");
    expect(book.reset(100, 2), "reset");
    expect(book.set(1, 100, 3) && book.set(1, 104, 1) && book.set(2, 110, 4) && book.set(2, 108, 2), "set");
    int64_t px = 0;
    int64_t qty = 0;
    expect(book.best(1, px, qty) && px == 104 && qty == 1, "best bid");
    expect(book.set(1, 228, 9) && book.best(1, px, qty) && px == 228 && qty == 9, "far bid");
    expect(book.set(1, 228, 0) && book.best(1, px, qty) && px == 104, "far cleared");
    expect(book.set(1, 104, 0), "clear");
    expect(book.best(1, px, qty) && px == 100 && qty == 3, "next bid");
    expect(book.best(2, px, qty) && px == 108 && qty == 2, "best ask");
    expect(!book.set(1, 101, 1) && book.best(1, px, qty) && px == 100, "off step");
    expect(!book.set(1, 100 + 2 * 128, 1), "outside");
    int64_t before = -1;
    expect(book.shown_before(1, 100, before) && before == 0, "nothing above the bid");
    expect(book.set(1, 104, 1) && book.shown_before(1, 100, before) && before == 1, "one better bid");
    expect(book.shown_before(2, 110, before) && before == 2, "size under the ask");
    expect(book.shown_before(2, 108, before) && before == 0, "ask is the best");
    expect(!book.shown_before(1, 101, before) && before == 0, "off step keeps the previous sum");

    pitlane::PriceWindow<64> wide;
    expect(wide.reset(100, 1), "wide reset");
    const int64_t half = INT64_MAX / 2 + 1;
    expect(wide.set(1, 101, half) && wide.set(1, 102, half), "two large bids");
    expect(!wide.shown_before(1, 100, before), "sum overflow");
}

static void check_cover() {
    const int64_t px[] = {100, 102, 99};
    const int64_t qty[] = {5, 1, 4};
    expect(pitlane::cover_qty(px, qty, 3, true, 101, 10) == 9, "buy cover");
    expect(pitlane::cover_qty(px, qty, 3, false, 101, 10) == 1, "sell cover");
    expect(pitlane::cover_qty(px, qty, 3, true, 100, 3) == 3, "capped");
    const int64_t wide_px[] = {100, 101, 102, 103, 104, 105, 90, 91};
    const int64_t wide_qty[] = {1, 1, 1, 1, 1, 1, 2, 2};
    expect(pitlane::cover_qty(wide_px, wide_qty, 8, true, 103, 100) == 8, "buy lane");
    expect(pitlane::cover_qty(wide_px, wide_qty, 8, false, 104, 100) == 2, "sell lane");
}

static void check_target() {
    expect(pitlane::stored_target(4, 9, false, true) == 4 && pitlane::stored_target(4, 9, true, false) == 0, "target");
}

static void check_session_book() {
    const int64_t morning = (9 * 60 + 40) * 60 * 1000000ll;
    pitlane::PaperVenue venue(pitlane::VenueCfg{});
    const pitlane::Rung asks[] = {{130, 8}};
    venue.set_levels(1, nullptr, 0, asks, 1);
    pitlane::Intent buy{};
    buy.tag = 9;
    buy.name = 1;
    buy.acct = 2;
    buy.px = 100;
    buy.qty = 4;
    buy.stamp_us = morning;
    buy.side = 1;
    buy.act = 1;
    buy.style = 1;
    pitlane::Report reps[4]{};
    expect(venue.admit(buy, morning, reps, 4).why == pitlane::Why::None, "rest buy");
    expect(venue.on_tape(1, 100, 4, 1, morning + 1, reps, 4) == 0, "same-side print ignored");
    expect(venue.on_tape(1, 100, 4, 2, morning + 2, reps, 4) == 1 && reps[0].qty == 4, "opposite print fills");

    const pitlane::Rung bids[] = {{100, 3}, {99, 5}};
    const pitlane::ArrivalHit sold = pitlane::walk_sell(pitlane::Style::Immediate, 99, 10, bids, 2);
    expect(sold.kind == pitlane::Arrival::Drop && sold.filled == 8, "sell walks down");
    pitlane::InverseBook inv{10, 0, 0, 0};
    expect(inv.notion(5, 20) == 40, "inverse notion");
    const pitlane::CallIn tie[] = {{1, 12, 5, 1}, {2, 10, 5, 2}};
    pitlane::CallOut fills[2]{};
    int64_t matched = 0;
    const int64_t px = pitlane::auction_clear(tie, 2, 10, 0, fills, 2, &matched);
    expect(matched == 5 && px == 10, "closer price");
}

static void check_own() {
    pitlane::OwnPair pair;
    pair.want_a = 1;
    pair.want_b = 2;
    pitlane::TopQuote a{};
    a.venue = 1;
    a.live = 1;
    a.bid_px = 105;
    a.ask_px = 106;
    a.bid_sz = 1;
    a.ask_sz = 1;
    pitlane::TopQuote b{};
    b.venue = 2;
    b.live = 1;
    b.bid_px = 100;
    b.ask_px = 101;
    b.bid_sz = 1;
    b.ask_sz = 1;
    pair.feed(a);
    pair.feed(b);
    expect(pair.ready() && pair.cross_ticks() == 4, "own cross");
    pair.clear();
    expect(!pair.ready(), "cleared");

    pitlane::SlotGate gate;
    gate.pair.want_a = 1;
    gate.pair.want_b = 2;
    expect(!gate.on_quote(a), "one side");
    expect(gate.on_quote(b), "both sides");
    gate.on_drop();
    expect(!gate.on_quote(a) && !gate.on_quote(b), "needs seed");
    gate.seeded(a, b);
    expect(gate.pair.ready() && gate.pair.cross_ticks() == 4, "seeded");
}

static void check_quote_ordered() {
    pitlane::QuoteFold<8> fold;
    const pitlane::FoldEdit edits[2] = {
        {pitlane::FoldOp::Set, 1, 100, 4},
        {pitlane::FoldOp::Set, 2, 101, 3},
    };
    pitlane::SeqWatch watch{};
    expect(fold.apply_ordered(1, edits, 2, watch), "ordered first");
    int64_t bp = 0, bq = 0, ap = 0, aq = 0;
    expect(fold.top(&bp, &bq, &ap, &aq) && bp == 100 && ap == 101, "top");
    expect(!fold.apply_ordered(3, edits, 2, watch), "gap fail");
    expect(fold.top(&bp, &bq, &ap, &aq) && bp == 100, "book kept");
    expect(fold.apply_ordered(2, edits, 2, watch), "next");
    fold.clear();
    expect(!fold.built(), "cleared");
}

static void check_cumtick() {
    pitlane::CumSnap prev{};
    prev.vol = 10;
    prev.turn = 1000;
    prev.last = 100;
    prev.bid1 = 99;
    prev.ask1 = 101;
    pitlane::CumSnap cur = prev;
    cur.vol = 11;
    cur.turn = 1100;
    cur.last = 100;
    int64_t px[4]{};
    int64_t lots[4]{};
    expect(pitlane::infer_lots(prev, cur, 1, 1, true, px, lots, 4) == 1 && px[0] == 100 && lots[0] == 1,
           "flat one lot");
    cur.vol = 12;
    cur.turn = 1200;
    expect(pitlane::infer_lots(prev, cur, 1, 1, false, px, lots, 4) >= 1, "split lots");
    expect(pitlane::infer_lots(prev, cur, 0, 1, false, px, lots, 4) == -1, "bad tick");
}

static void check_auction_est_maker() {
    uint8_t side = 0;
    expect(pitlane::auction_estimate_fill(7, 5, &side) == 5 && side == 1, "est buy");
    expect(pitlane::auction_estimate_fill(-3, 10, &side) == 3 && side == 2, "est sell");
    expect(pitlane::maker_only_style(pitlane::Style::Passive), "maker style");
    pitlane::Rung asks[1]{{100, 1}};
    const auto hit = pitlane::walk_buy(pitlane::Style::Passive, 100, 1, asks, 1);
    expect(hit.kind == pitlane::Arrival::Drop, "maker drop cross");
}

static pitlane::MapOpt map_opt_tmp() noexcept {
    pitlane::MapOpt opt{};
    opt.hugepage = 0;
    opt.lock = 0;
    opt.prefault = 1;
    return opt;
}

static int g_reports = 0;
static void on_rep(void*, const pitlane::Report&) { ++g_reports; }

static void check_framework() {
    char path[64];
    std::snprintf(path, sizeof path, "/tmp/pitlane-lane-%d.bin", static_cast<int>(::getpid()));
    ::unlink(path);
    pitlane::MapInfo map{};
    expect(pitlane::map_create(path, pitlane::desk_bytes(), &map, map_opt_tmp()) == 0, "lane map");
    pitlane::Desk* desk = pitlane::desk_view(&map, 1);
    expect(desk != nullptr, "lane desk");

    pitlane::VenueCfg cfg{};
    cfg.lot = 1;
    pitlane::PaperVenue venue(cfg);
    const pitlane::Rung asks[] = {{100, 5}};
    venue.set_levels(1, nullptr, 0, asks, 1);
    venue.set_band(1, 90, 110);

    pitlane::DrillBook drills;
    expect(drills.set(42, pitlane::DrillCue::FillAll, 100, 0), "drill set");
    expect(drills.set(43, pitlane::DrillCue::Closed), "drill closed");
    expect(static_cast<uint8_t>(pitlane::DrillCue::Closed) == 10, "closed=session-closed");

    pitlane::TradeLane lane{};
    lane.venue = &venue;
    lane.drills = &drills;
    lane.intent_reader = 0;
    lane.report_mask = 0;

    pitlane::StratHook hook{};
    hook.on_report = on_rep;
    const pitlane::LoopHooks loop = pitlane::strat_bind_loop(hook);
    expect(loop.on_report == on_rep, "strat bind");

    const int64_t stamp = (9 * 60 + 40) * 60 * 1000000ll;
    pitlane::Intent in{};
    in.tag = 42;
    in.name = 1;
    in.acct = 1;
    in.px = 100;
    in.qty = 2;
    in.stamp_us = stamp;
    in.side = 1;
    in.act = static_cast<uint8_t>(pitlane::Act::Enter);
    in.style = 1;
    expect(pitlane::strat_stage_enter(*desk, in, 0), "stage enter");
    const int n = pitlane::lane_beat(lane, *desk, stamp);
    expect(n >= 1, "lane beat drill fill");

    pitlane::Report r{};
    bool fresh = false;
    uint64_t cur = 0;
    expect(desk->reports.at(cur, 0, r, &fresh) && fresh, "report present");
    expect(r.phase == static_cast<uint8_t>(pitlane::Phase::Filled) ||
               r.phase == static_cast<uint8_t>(pitlane::Phase::Partial) ||
               r.phase == static_cast<uint8_t>(pitlane::Phase::Working) ||
               r.phase == static_cast<uint8_t>(pitlane::Phase::Staged),
           "report phase");

    // FeedHub → Yard + WantMask reject
    pitlane::YardPlan yp{};
    yp.sym_slots = 4;
    yp.quote_lanes = 4;
    yp.quote_depth = 4;
    yp.order_lanes = 1;
    yp.trade_lanes = 1;
    yp.rebuild_lanes = 1;
    yp.mix_lanes = 1;
    yp.order_depth = 4;
    yp.trade_depth = 4;
    yp.rebuild_depth = 4;
    yp.mix_depth = 4;
    yp.base_info_cap = 4;
    yp.trade_time_cap = 2;
    char ypath[64];
    std::snprintf(ypath, sizeof ypath, "/tmp/pitlane-feed-%d.bin", static_cast<int>(::getpid()));
    ::unlink(ypath);
    pitlane::YardView yard{};
    expect(pitlane::yard_open(ypath, yp, &yard, map_opt_tmp(), 1) == 0, "feed yard");
    const uint32_t sid = pitlane::yard_claim_sym(yard, "IF2501");
    expect(sid == 1 && pitlane::yard_bind_quote(yard, sid) && pitlane::yard_bind_trade(yard, sid), "bind");

    pitlane::WantMask want;
    want.filter(true);
    want.allow(sid, true);
    pitlane::FeedHub hub{};
    hub.desk = desk;
    hub.yard = &yard;
    hub.want = &want;
    pitlane::YardMark mark{};
    mark.bid_px = 99;
    mark.ask_px = 101;
    mark.bid_qty = 1;
    mark.ask_qty = 1;
    mark.ts_us = stamp;
    pitlane::Quote q{};
    q.name = sid;
    q.bid_px = 99;
    q.ask_px = 101;
    expect(pitlane::feed_push_mark(hub, sid, mark, &q), "feed mark yard");
    pitlane::YardMark got{};
    expect(pitlane::yard_latest(yard, sid, got) && got.bid_px == 99, "yard got mark");
    expect(!pitlane::feed_push_mark(hub, 99, mark, &q), "want reject");

    pitlane::YardPrint ypr{};
    ypr.px = 100;
    ypr.qty = 2;
    ypr.side = 2;
    ypr.ts_us = stamp;
    pitlane::TapePrint tp{};
    tp.name = sid;
    tp.px = 100;
    tp.qty = 2;
    tp.aggressor = 2;
    expect(pitlane::feed_push_print(hub, sid, ypr, &tp), "feed print");

    // Resting order then TradeLane on_tape path (reuse lane cursors)
    pitlane::PaperVenue rest(pitlane::VenueCfg{});
    const pitlane::Rung bid[] = {{100, 10}};
    const pitlane::Rung ask_hi[] = {{130, 10}};
    rest.set_levels(sid, bid, 1, ask_hi, 1);
    lane.venue = &rest;
    lane.drills = nullptr;
    lane.yard = &yard;
    pitlane::Intent rest_in = in;
    rest_in.tag = 90;
    rest_in.name = sid;
    rest_in.px = 100;
    rest_in.qty = 3;
    expect(pitlane::strat_stage_enter(*desk, rest_in, 0), "rest stage");
    expect(pitlane::lane_beat(lane, *desk, stamp) >= 1, "rest admit");
    expect(desk->prints.publish(tp, 0), "print pub");
    expect(pitlane::lane_beat(lane, *desk, stamp + 1) >= 0, "tape beat");

    expect(pitlane::strat_stage_pull(*desk, 91, sid, 1, stamp + 2, 0), "stage pull");
    expect(pitlane::lane_beat(lane, *desk, stamp + 2) >= 0, "pull beat");

    // StratHook + DeskLoop drain reports already on the ring
    g_reports = 0;
    pitlane::DeskLoop dloop;
    const int beats = dloop.beat(*desk, stamp + 3, loop);
    expect(beats >= 0 && g_reports >= 1, "deskloop reports");

    pitlane::PulseBoard pulses;
    expect(pulses.watch(sid, "mid", 0, false), "pulse watch");
    pitlane::Pulse pulse{};
    pulse.name = sid;
    std::snprintf(pulse.topic, sizeof pulse.topic, "mid");
    pulse.stamp_us = stamp;
    pulse.value = 1;
    expect(pulses.offer(pulse), "pulse offer");
    expect(pitlane::pulse_bridge(pulses, *desk, 0) == 1, "pulse bridge");

    pitlane::yard_close(&yard);
    ::unlink(ypath);
    pitlane::map_release(&map);
    ::unlink(path);
}

static void check_ext_match() {
    pitlane::VenueCfg cfg{};
    cfg.rigid = 0;
    auto* venue = new (std::nothrow) pitlane::PaperVenue(cfg);
    expect(venue != nullptr, "ext venue");
    if (!venue) return;
    const pitlane::Rung bids[] = {{100, 20}};
    const pitlane::Rung asks[] = {{110, 20}};
    venue->set_levels(1, bids, 1, asks, 1);
    pitlane::Intent buy{};
    buy.tag = 21;
    buy.name = 1;
    buy.acct = 4;
    buy.px = 100;
    buy.qty = 4;
    buy.stamp_us = 1000;
    buy.side = 1;
    buy.act = 1;
    buy.style = 1;
    pitlane::Report reps[4]{};
    pitlane::VenueOut out = venue->admit(buy, 1000, reps, 4);
    expect(out.why == pitlane::Why::None && reps[0].phase == static_cast<uint8_t>(pitlane::Phase::Working), "ext rests");
    pitlane::ExtPrint early{};
    early.seq = 999;
    early.bid_no = 1;
    early.ask_no = 8;
    early.px = 100;
    early.qty = 4;
    expect(venue->on_ext(1, &early, 1, 1001, reps, 4) == 0, "print before the order");
    pitlane::ExtPrint hit = early;
    hit.seq = 1000;
    hit.px = 98;
    expect(venue->on_ext(1, &hit, 1, 1002, reps, 4) == 1 && reps[0].qty == 4 && reps[0].px == 100, "passive fill at order");
    delete venue;
}

static void check_mbo() {
    pitlane::MboBook book;
    auto add = [&](uint64_t id, int64_t px, int64_t qty, uint8_t side) {
        pitlane::MboMsg m{};
        m.id = id;
        m.px = px;
        m.qty = qty;
        m.side = side;
        m.act = static_cast<uint8_t>(pitlane::MboAct::Add);
        return book.apply(m);
    };
    expect(add(1, 100, 10, 1) && add(2, 100, 5, 1) && add(3, 99, 7, 1), "mbo bids");
    expect(add(4, 101, 4, 2) && add(5, 102, 6, 2), "mbo asks");
    expect(!add(1, 100, 1, 1), "mbo duplicate id");
    expect(book.live() == 5 && book.invariant(), "mbo live");

    pitlane::MboLevel bid{};
    pitlane::MboLevel ask{};
    expect(book.best(bid, ask) && bid.px == 100 && bid.qty == 15 && bid.orders == 2 && ask.px == 101 &&
               ask.qty == 4,
           "mbo best");
    pitlane::MboLevel levels[4]{};
    expect(book.depth(1, levels, 4) == 2 && levels[0].px == 100 && levels[0].qty == 15 &&
               levels[1].px == 99 && levels[1].qty == 7,
           "mbo depth");
    expect(book.qty_at(1, 100) == 15 && book.qty_at(2, 101) == 4, "mbo qty at price");

    pitlane::MboMsg mod{};
    mod.id = 1;
    mod.px = 100;
    mod.qty = 20;
    mod.side = 1;
    mod.act = static_cast<uint8_t>(pitlane::MboAct::Modify);
    expect(book.apply(mod) && book.best(bid, ask) && bid.qty == 25, "mbo modify");
    mod.id = 1;
    mod.qty = 20;
    mod.act = static_cast<uint8_t>(pitlane::MboAct::Trade);
    expect(book.apply(mod) && book.best(bid, ask) && bid.qty == 5 && !book.has(1), "mbo trade full");
    mod.id = 2;
    mod.qty = 3;
    expect(book.apply(mod) && book.best(bid, ask) && bid.qty == 2 && book.has(2), "mbo trade partial");
    mod.id = 3;
    mod.qty = 7;
    mod.act = static_cast<uint8_t>(pitlane::MboAct::Cancel);
    expect(book.apply(mod) && book.best(bid, ask) && bid.px == 100 && !book.has(3), "mbo cancel");
    expect(book.invariant(), "mbo invariant");
    book.clear();
    expect(book.live() == 0 && !book.best(bid, ask), "mbo clear");
}

static void check_snapshot() {
    pitlane::SnapRaw raw{};
    raw.bid[0] = {101, 10};
    raw.bid[1] = {100, 20};
    raw.bid[2] = {99, 30};
    raw.n_bid = 3;
    raw.ask[0] = {102, 30};
    raw.ask[1] = {0, 0};
    raw.ask[2] = {103, 20};
    raw.n_ask = 3;
    raw.last_px = 101;
    raw.last_qty = 5;
    raw.local_us = 1000000;
    pitlane::DayBook day{};
    day.upper_limit = 110;
    day.lower_limit = 90;
    day.volume = 500;
    day.turnover = 50500;
    day.num_trades = 7;
    day.pre_close = 100;
    day.iopv = 1000000;
    pitlane::SnapBook book;
    expect(book.load(raw, day) && book.bid_count() == 3 && book.ask_count() == 2, "snapshot load");
    int64_t bp = 0, bq = 0, ap = 0, aq = 0;
    expect(book.top(&bp, &bq, &ap, &aq) && bp == 101 && bq == 10 && ap == 102 && aq == 30, "snapshot top");
    expect(book.spread() == 1 && book.mid() == 101 && book.micro_px() == 101, "snapshot derived");
    expect(book.imbalance_ppm(1) == -500000 && book.depth_qty(1, 3) == 60 && book.depth_qty(2, 3) == 50,
           "snapshot depth");
    expect(book.level_vwap(1, 2) == 100 && book.level_vwap(2, 1) == 102, "snapshot vwap");
    expect(book.stats().num_trades == 7 && book.stats().has_trade() && !book.at_limit(), "snapshot stats");
    expect(book.stale(2000000, 500000) && !book.stale(1200000, 500000), "snapshot stale");
    pitlane::SnapLevel side[4]{};
    expect(book.copy(2, side, 4) == 2 && side[1].px == 103, "snapshot copy");
    expect(!book.crossed(), "snapshot uncrossed");

    pitlane::SnapRaw bad = raw;
    bad.bid[0] = {99, 1};
    bad.bid[1] = {100, 1};
    bad.bid[2] = {101, 1};
    expect(!book.load(bad, day) && book.bid_count() == 3 && book.top(&bp, &bq, &ap, &aq) && bp == 101,
           "snapshot keeps old book");

    pitlane::SnapRaw crossed = raw;
    crossed.ask[0] = {100, 5};
    crossed.ask[1] = {0, 0};
    crossed.ask[2] = {0, 0};
    crossed.n_ask = 3;
    crossed.last_px = 110;
    expect(book.load(crossed, day) && book.crossed() && book.at_limit(), "snapshot crossed and pinned");

    pitlane::SnapRaw empty{};
    expect(book.load(empty) && !book.top(&bp, &bq, &ap, &aq) && book.spread() == 0 && book.mid() == 0,
           "snapshot empty");
}

static void check_depth_feed() {
    pitlane::DepthFeed feed;
    pitlane::DepthSnapshot in{};
    in.name = 7;
    in.nb = 1;
    in.na = 1;
    in.phase = static_cast<uint8_t>(pitlane::MarketPhase::Call);
    in.bid[0] = {100, 5};
    in.ask[0] = {101, 6};
    pitlane::DepthSnapshot out{};
    expect(!feed.pop(out), "depth empty");
    expect(feed.push(in), "depth push");
    expect(feed.pop(out) && out.name == 7 && out.phase == in.phase && out.bid[0].px == 100 &&
               out.ask[0].qty == 6,
           "depth roundtrip");
    expect(!feed.pop(out), "depth drained");
}

static void check_quote_stats() {
    pitlane::QuoteStats s;
    s.pre_close = 1000;
    pitlane::Quote q{};
    q.last_px = 1010;
    q.last_qty = 3;
    q.bid_px = 1009;
    q.ask_px = 1011;
    q.bid_qty = 7;
    q.ask_qty = 8;
    s.update(q);
    expect(s.started && s.open == 1010 && s.high == 1010 && s.low == 1010, "stats first sample");
    q.last_px = 1020;
    q.last_qty = 2;
    q.bid_px = 1019;
    q.ask_px = 1021;
    q.bid_qty = 1;
    q.ask_qty = 2;
    s.update(q);
    expect(s.high == 1020 && s.low == 1010 && s.last == 1020, "stats high low");
    expect(s.volume == 5 && s.trades == 2, "stats volume trades");
    expect(s.turnover == 1010LL * 3 + 1020LL * 2, "stats turnover");
    expect(s.vwap() == s.turnover / 5, "stats vwap");
    expect(s.change_ppm() == 20000, "stats change ppm");
    expect(s.top_bid_qty == 1 && s.top_ask_qty == 2, "stats top sizes");
    s.reset(1020);
    expect(!s.started && s.pre_close == 1020 && s.volume == 0, "stats reset");
}

// ---------------------------------------------------------------------------
// Full-depth price-time order book rebuilt from a tick-by-tick feed.
// The reference model below keeps orders in arrival order; a modify that loses
// priority is removed and appended again, exactly like the book does.
// ---------------------------------------------------------------------------

namespace {

struct ObRng {
    uint64_t s{0x9e3779b97f4a7c15ull};
    uint64_t next() noexcept {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return s;
    }
    int below(int n) noexcept { return n > 0 ? static_cast<int>(next() % static_cast<uint64_t>(n)) : 0; }
};

struct ObRefRow {
    uint64_t id;
    int64_t px;
    int64_t qty;
    uint8_t side;
    bool live;
};

struct ObRef {
    std::vector<ObRefRow> rows;

    int find(uint64_t id) const noexcept {
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (rows[i].live && rows[i].id == id) return static_cast<int>(i);
        return -1;
    }

    bool add(uint64_t id, int64_t px, int64_t qty, uint8_t side) {
        rows.push_back(ObRefRow{id, px, qty, side, true});
        return true;
    }

    bool cancel(uint64_t id) {
        const int i = find(id);
        if (i < 0) return false;
        rows[static_cast<std::size_t>(i)].live = false;
        return true;
    }

    bool modify(uint64_t id, int64_t px, int64_t qty) {
        const int i = find(id);
        if (i < 0 || qty < 0) return false;
        ObRefRow& r = rows[static_cast<std::size_t>(i)];
        if (qty == 0) {
            r.live = false;
            return true;
        }
        if (px == r.px && qty <= r.qty) {
            r.qty = qty;
            return true;
        }
        const uint8_t side = r.side;
        r.live = false;
        rows.push_back(ObRefRow{id, px, qty, side, true});
        return true;
    }

    bool trade(uint64_t id, int64_t qty) {
        const int i = find(id);
        if (i < 0 || qty <= 0) return false;
        ObRefRow& r = rows[static_cast<std::size_t>(i)];
        if (qty >= r.qty) {
            r.live = false;
        } else {
            r.qty -= qty;
        }
        return true;
    }

    int trade_at(uint8_t side, int64_t px, int64_t qty, std::vector<std::pair<uint64_t, int64_t>>& fills) {
        int64_t left = qty;
        for (std::size_t i = 0; i < rows.size() && left > 0; ++i) {
            ObRefRow& r = rows[i];
            if (!r.live || r.side != side || r.px != px) continue;
            const int64_t take = r.qty < left ? r.qty : left;
            fills.push_back(std::make_pair(r.id, take));
            r.qty -= take;
            left -= take;
            if (r.qty <= 0) r.live = false;
        }
        return static_cast<int>(fills.size());
    }

    int live_count() const noexcept {
        int n = 0;
        for (const ObRefRow& r : rows)
            if (r.live) ++n;
        return n;
    }

    uint64_t pick(ObRng& rng) const noexcept {
        const int n = live_count();
        if (n <= 0) return 0;
        int k = rng.below(n);
        for (const ObRefRow& r : rows) {
            if (!r.live) continue;
            if (k-- == 0) return r.id;
        }
        return 0;
    }

    bool best(uint8_t side, int64_t& px, int64_t& qty) const noexcept {
        bool found = false;
        int64_t bp = 0;
        int64_t bq = 0;
        for (const ObRefRow& r : rows) {
            if (!r.live || r.side != side) continue;
            const bool better = !found || (side == 1 ? r.px > bp : r.px < bp);
            if (better) {
                found = true;
                bp = r.px;
                bq = r.qty;
            } else if (r.px == bp) {
                bq += r.qty;
            }
        }
        px = bp;
        qty = bq;
        return found;
    }

    int64_t qty_at(uint8_t side, int64_t px) const noexcept {
        int64_t sum = 0;
        for (const ObRefRow& r : rows)
            if (r.live && r.side == side && r.px == px) sum += r.qty;
        return sum;
    }

    int64_t ahead(uint64_t id) const noexcept {
        const int at = find(id);
        if (at < 0) return -1;
        const ObRefRow& self = rows[static_cast<std::size_t>(at)];
        int64_t sum = 0;
        for (int i = 0; i < at; ++i) {
            const ObRefRow& r = rows[static_cast<std::size_t>(i)];
            if (r.live && r.side == self.side && r.px == self.px) sum += r.qty;
        }
        return sum;
    }

    int levels(uint8_t side) const noexcept {
        int n = 0;
        std::map<int64_t, int> seen;
        for (const ObRefRow& r : rows) {
            if (!r.live || r.side != side) continue;
            if (seen.find(r.px) == seen.end()) {
                seen[r.px] = 1;
                ++n;
            }
        }
        return n;
    }

    int64_t resting(uint8_t side) const noexcept {
        int64_t sum = 0;
        for (const ObRefRow& r : rows)
            if (r.live && r.side == side) sum += r.qty;
        return sum;
    }

    int depth(uint8_t side, pitlane::BookLevelView* out, int cap) const {
        std::map<int64_t, std::pair<int64_t, int>> levels;
        for (const ObRefRow& r : rows) {
            if (!r.live || r.side != side) continue;
            std::pair<int64_t, int>& cell = levels[r.px];
            cell.first += r.qty;
            ++cell.second;
        }
        int n = 0;
        if (side == 1) {
            for (auto it = levels.rbegin(); it != levels.rend() && n < cap; ++it, ++n) {
                out[n].px = it->first;
                out[n].qty = it->second.first;
                out[n].orders = it->second.second;
                out[n].pad = 0;
            }
        } else {
            for (auto it = levels.begin(); it != levels.end() && n < cap; ++it, ++n) {
                out[n].px = it->first;
                out[n].qty = it->second.first;
                out[n].orders = it->second.second;
                out[n].pad = 0;
            }
        }
        return n;
    }
};

template <class BookT>
bool ob_same_state(const BookT& book, const ObRef& ref) {
    for (uint8_t side = 1; side <= 2; ++side) {
        int64_t bp = 0;
        int64_t bq = 0;
        int64_t rp = 0;
        int64_t rq = 0;
        const bool b = book.best(side, bp, bq);
        const bool r = ref.best(side, rp, rq);
        if (b != r) return false;
        if (b && (bp != rp || bq != rq)) return false;
        if (book.levels(side) != ref.levels(side)) return false;
        if (book.resting(side) != ref.resting(side)) return false;
        pitlane::BookLevelView bl[16]{};
        pitlane::BookLevelView rl[16]{};
        const int bn = book.depth(side, bl, 16);
        const int rn = ref.depth(side, rl, 16);
        if (bn != rn) return false;
        for (int i = 0; i < bn; ++i) {
            if (bl[i].px != rl[i].px || bl[i].qty != rl[i].qty || bl[i].orders != rl[i].orders) return false;
        }
    }
    if (book.live() != ref.live_count()) return false;
    for (const ObRefRow& r : ref.rows) {
        if (!r.live) continue;
        if (!book.has(r.id) || book.leaves(r.id) != r.qty) return false;
        if (book.ahead(r.id) != ref.ahead(r.id)) return false;
        pitlane::BookOrderView v{};
        if (!book.order(r.id, v) || v.px != r.px || v.side != r.side || v.qty != r.qty) return false;
        if (book.qty_at(r.side, r.px) != ref.qty_at(r.side, r.px)) return false;
    }
    return book.invariant();
}

}  // namespace

static void check_orderbook() {
    pitlane::OrderBook<> book;
    const auto ev = [](uint8_t act, uint64_t id, int64_t px, int64_t qty, int64_t ts = 0, uint8_t side = 1) {
        pitlane::BookEvent e{};
        e.act = act;
        e.id = id;
        e.px = px;
        e.qty = qty;
        e.ts_us = ts;
        e.side = side;
        return e;
    };
    const uint8_t kAdd = static_cast<uint8_t>(pitlane::BookAct::Add);
    const uint8_t kMod = static_cast<uint8_t>(pitlane::BookAct::Modify);
    const uint8_t kDel = static_cast<uint8_t>(pitlane::BookAct::Cancel);
    const uint8_t kTrd = static_cast<uint8_t>(pitlane::BookAct::Trade);

    expect(book.add(ev(kAdd, 1, 100, 5)), "ob add a");
    expect(book.add(ev(kAdd, 2, 100, 7)), "ob add b");
    expect(book.add(ev(kAdd, 3, 99, 8)), "ob add c");
    expect(book.add(ev(kAdd, 4, 101, 4, 0, 2)), "ob add ask d");
    expect(book.add(ev(kAdd, 5, 102, 6, 0, 2)), "ob add ask e");
    expect(!book.add(ev(kAdd, 1, 100, 1)), "ob duplicate id");
    expect(book.invariant(), "ob invariant after add");

    int64_t px = 0;
    int64_t qty = 0;
    expect(book.best(1, px, qty) && px == 100 && qty == 12, "ob best bid");
    expect(book.best(2, px, qty) && px == 101 && qty == 4, "ob best ask");
    int64_t bp = 0, bq = 0, ap = 0, aq = 0;
    expect(book.top(&bp, &bq, &ap, &aq) && bp == 100 && bq == 12 && ap == 101 && aq == 4, "ob top");
    expect(book.ahead(1) == 0 && book.ahead(2) == 5, "ob queue ahead");
    expect(book.qty_at(1, 100) == 12 && book.orders_at(1, 100) == 2, "ob level qty and orders");

    pitlane::BookLevelView levels[4]{};
    expect(book.depth(1, levels, 4) == 2 && levels[0].px == 100 && levels[0].qty == 12 &&
               levels[0].orders == 2 && levels[1].px == 99 && levels[1].qty == 8,
           "ob depth bid");
    expect(book.depth(2, levels, 4) == 2 && levels[0].px == 101 && levels[1].px == 102, "ob depth ask");

    pitlane::BookFill fills[8]{};
    expect(book.trade_at(1, 100, 3, fills, 8) == 1 && fills[0].id == 1 && fills[0].qty == 3,
           "ob trade_at fifo first");
    expect(book.leaves(1) == 2 && book.leaves(2) == 7 && book.ahead(2) == 2, "ob trade_at partial");
    expect(book.cancel(1) && book.ahead(2) == 0, "ob cancel head");
    expect(book.invariant(), "ob invariant after trade and cancel");

    expect(book.modify(ev(kMod, 2, 100, 6)), "ob modify reduce");
    expect(book.ahead(2) == 0 && book.leaves(2) == 6, "ob reduce keeps priority");
    expect(book.add(ev(kAdd, 6, 100, 1)), "ob add tail");
    expect(book.modify(ev(kMod, 2, 100, 9)) && book.ahead(2) == 1, "ob increase loses priority");
    expect(book.modify(ev(kMod, 2, 102, 9)) && book.qty_at(1, 102) == 9, "ob price change");
    expect(book.best(1, px, qty) && px == 102 && qty == 9, "ob best after price change");
    expect(book.apply(ev(kTrd, 2, 102, 4)) && book.leaves(2) == 5, "ob trade by id partial");
    expect(book.cancel(6) && book.best(1, px, qty) && px == 102 && qty == 5, "ob cancel tail");
    expect(book.cancel(2) && book.best(1, px, qty) && px == 99 && qty == 8, "ob level disappears");
    expect(book.invariant(), "ob invariant after modify");

    pitlane::BookSnapRow rows[4] = {
        {10, 100, 3, 1, {}},
        {11, 100, 4, 1, {}},
        {12, 99, 5, 1, {}},
        {20, 101, 6, 2, {}},
    };
    pitlane::SeqWatch watch{};
    expect(book.load(rows, 4, 1, 100, &watch) && watch.started && watch.next == 101, "ob snapshot load");
    expect(book.live() == 4 && book.ahead(10) == 0 && book.ahead(11) == 3, "ob snapshot fifo");
    expect(book.best(1, px, qty) && px == 100 && qty == 7, "ob snapshot best");
    expect(book.apply_ordered(101, ev(kDel, 12, 0, 0), watch), "ob ordered cancel");
    expect(!book.apply_ordered(103, ev(kDel, 11, 0, 0), watch), "ob sequence gap");
    expect(book.has(11), "ob gap keeps book");
    expect(book.apply_ordered(102, ev(kDel, 11, 0, 0), watch), "ob ordered after gap");
    expect(!book.apply_ordered(101, ev(kDel, 20, 0, 0), watch), "ob old sequence");
    expect(book.has(20) && book.invariant(), "ob gated state");

    pitlane::BookSnapRow bad[2] = {
        {30, 100, 1, 1, {}},
        {31, 101, 1, 1, {}},
    };
    expect(!book.load(bad, 2, 1, 0, nullptr) && book.empty() && book.invariant(), "ob bad snapshot clears");

    pitlane::BookSnapRow crossed[2] = {
        {40, 105, 2, 1, {}},
        {41, 100, 2, 2, {}},
    };
    expect(book.load(crossed, 2, 1, 0, nullptr) && book.crossed(), "ob auction snapshot may cross");
    expect(book.invariant(), "ob crossed invariant");

    book.reset();
    expect(book.set_tick(10) && book.set_window(1000, 1100), "ob tick and window");
    expect(!book.add(ev(kAdd, 50, 1005, 1)), "ob off tick");
    expect(!book.add(ev(kAdd, 51, 1200, 1)), "ob outside window");
    expect(book.add(ev(kAdd, 52, 1010, 1)), "ob inside window");
    expect(book.recenter(5000) && book.add(ev(kAdd, 53, 5000, 1)), "ob recenter");
    expect(book.invariant(), "ob invariant window");

    pitlane::OrderBook<128, 64, 8> small;
    for (int i = 0; i < 8; ++i) expect(small.add(ev(kAdd, 100 + static_cast<uint64_t>(i), 100 + i, 1)), "ob level fill");
    expect(!small.add(ev(kAdd, 200, 108, 1)), "ob level pool full");
    expect(small.invariant(), "ob invariant level full");
    for (int i = 0; i < 8; ++i) expect(small.cancel(100 + static_cast<uint64_t>(i)), "ob level drain");
    for (int i = 0; i < 64; ++i) expect(small.add(ev(kAdd, 1000 + static_cast<uint64_t>(i), 100, 1)), "ob order fill");
    expect(!small.add(ev(kAdd, 2000, 100, 1)), "ob order pool full");
    expect(small.live() == 64 && small.invariant(), "ob invariant order full");

    // Sliding-window churn: fixed live count, constant level and id reuse.
    book.reset();
    for (int i = 0; i < 100000; ++i) {
        const uint8_t side = static_cast<uint8_t>(i % 2 == 0 ? 1 : 2);
        expect(book.add(ev(kAdd, static_cast<uint64_t>(i + 1), 1000 + (i % 64), 1 + (i % 17), 0, side)),
               "ob churn add");
        if (i >= 1024) expect(book.cancel(static_cast<uint64_t>(i - 1023)), "ob churn cancel");
    }
    expect(book.live() == 1024 && book.invariant(), "ob churn state");
}

// A synthetic venue gateway drives the book with add / modify / cancel / trade
// messages, and every checkpoint compares the book with the arrival-order model.
static void check_orderbook_feed() {
    static pitlane::OrderBook<> book;
    book.reset();
    ObRef ref;
    ObRng rng;
    uint64_t next_id = 1;
    bool ok = true;
    const uint8_t kAdd = static_cast<uint8_t>(pitlane::BookAct::Add);
    const uint8_t kMod = static_cast<uint8_t>(pitlane::BookAct::Modify);
    const uint8_t kDel = static_cast<uint8_t>(pitlane::BookAct::Cancel);
    const uint8_t kTrd = static_cast<uint8_t>(pitlane::BookAct::Trade);

    for (int step = 0; step < 20000 && ok; ++step) {
        const int live = ref.live_count();
        const int op = rng.below(100);
        if (op < 45 || live == 0) {
            if (live >= 1200) continue;
            pitlane::BookEvent e{};
            e.act = kAdd;
            e.id = next_id++;
            e.px = 980 + rng.below(41);
            e.qty = 1 + rng.below(20);
            e.side = static_cast<uint8_t>(rng.below(2) == 0 ? 1 : 2);
            e.ts_us = step;
            const bool bb = book.apply(e);
            const bool rr = ref.add(e.id, e.px, e.qty, e.side);
            ok = bb && rr;
            continue;
        }
        if (op < 60) {
            const uint64_t id = ref.pick(rng);
            pitlane::BookEvent e{};
            e.act = kDel;
            e.id = id;
            ok = book.apply(e) && ref.cancel(id);
        } else if (op < 72) {
            const uint64_t id = ref.pick(rng);
            const int at = ref.find(id);
            if (at < 0) continue;
            const ObRefRow& row = ref.rows[static_cast<std::size_t>(at)];
            pitlane::BookEvent e{};
            e.act = kMod;
            e.id = id;
            e.side = row.side;
            const bool same_px = rng.below(100) < 60;
            e.px = same_px ? row.px : 980 + rng.below(41);
            e.qty = rng.below(10) == 0 ? 0 : 1 + rng.below(20);
            e.ts_us = step;
            ok = book.apply(e) && ref.modify(id, e.px, e.qty);
        } else if (op < 86) {
            const uint64_t id = ref.pick(rng);
            pitlane::BookEvent e{};
            e.act = kTrd;
            e.id = id;
            e.qty = 1 + rng.below(20);
            e.ts_us = step;
            ok = book.apply(e) && ref.trade(id, e.qty);
        } else {
            const uint8_t side = static_cast<uint8_t>(rng.below(2) == 0 ? 1 : 2);
            const int64_t px = 980 + rng.below(41);
            const int64_t qty = 1 + rng.below(40);
            pitlane::BookFill fills[64]{};
            std::vector<std::pair<uint64_t, int64_t>> want;
            const int n = book.trade_at(side, px, qty, fills, 64);
            const int m = ref.trade_at(side, px, qty, want);
            ok = n == m;
            for (int i = 0; ok && i < n; ++i) {
                ok = fills[i].id == want[static_cast<std::size_t>(i)].first &&
                     fills[i].qty == want[static_cast<std::size_t>(i)].second && fills[i].px == px;
            }
        }
        if (step % 500 == 0 && ok) ok = ob_same_state(book, ref);
    }
    expect(ok, "ob feed apply");
    expect(ob_same_state(book, ref), "ob feed state");

    // Snapshot resync: export the live orders best-price-first, FIFO inside a
    // price, and rebuild a fresh book from the same feed state.
    std::vector<pitlane::BookSnapRow> snap;
    std::map<int64_t, std::vector<uint64_t>, std::greater<int64_t>> bid_rows;
    std::map<int64_t, std::vector<uint64_t>> ask_rows;
    for (const ObRefRow& r : ref.rows) {
        if (!r.live) continue;
        if (r.side == 1)
            bid_rows[r.px].push_back(r.id);
        else
            ask_rows[r.px].push_back(r.id);
    }
    const auto row_of = [&](uint64_t id) -> const ObRefRow& {
        static const ObRefRow none{};
        for (const ObRefRow& r : ref.rows)
            if (r.live && r.id == id) return r;
        return none;
    };
    for (const auto& lv : bid_rows)
        for (uint64_t id : lv.second) snap.push_back(pitlane::BookSnapRow{id, lv.first, row_of(id).qty, 1, {}});
    for (const auto& lv : ask_rows)
        for (uint64_t id : lv.second) snap.push_back(pitlane::BookSnapRow{id, lv.first, row_of(id).qty, 2, {}});

    pitlane::OrderBook<> rebuilt;
    pitlane::SeqWatch watch{};
    expect(rebuilt.load(snap.data(), static_cast<int>(snap.size()), 1, 5000, &watch) && watch.next == 5001,
           "ob snapshot resync");
    expect(ob_same_state(rebuilt, ref), "ob snapshot state");

    // The incremental stream continues from the snapshot sequence.
    pitlane::BookEvent e{};
    e.act = kAdd;
    e.id = next_id++;
    e.px = 1000;
    e.qty = 2;
    e.side = 1;
    expect(rebuilt.apply_ordered(5001, e, watch), "ob snapshot ordered continue");
    expect(ref.add(e.id, e.px, e.qty, e.side), "ob ref continue");
    expect(ob_same_state(rebuilt, ref), "ob snapshot continue state");
}

// Same differential model under startup soft caps: the physical book is larger
// than the configured pool while the model sees the exact cap behaviour.
static void check_orderbook_caps_feed() {
    using Book = pitlane::OrderBook<256, 64, 32>;
    static Book book;
    expect(book.set_caps(Book::Caps{128, 32, 16}), "ob caps model setup");
    expect(book.set_tick(1) && book.set_window(100, 227), "ob caps model window");
    ObRef ref;
    ObRng rng;
    uint64_t next_id = 1;
    bool ok = true;
    const uint8_t kAdd = static_cast<uint8_t>(pitlane::BookAct::Add);
    const uint8_t kMod = static_cast<uint8_t>(pitlane::BookAct::Modify);
    const uint8_t kDel = static_cast<uint8_t>(pitlane::BookAct::Cancel);
    const uint8_t kTrd = static_cast<uint8_t>(pitlane::BookAct::Trade);
    const int kOrderCap = 32;
    const int kLevelCap = 16;
    const auto can_add = [&](uint8_t side, int64_t px) {
        return ref.levels(side) < kLevelCap || ref.qty_at(side, px) > 0;
    };
    const auto can_modify = [&](uint64_t id, int64_t px, int64_t qty) {
        const int at = ref.find(id);
        if (at < 0) return false;
        const ObRefRow& row = ref.rows[static_cast<std::size_t>(at)];
        if (qty == 0 || (px == row.px && qty <= row.qty)) return true;
        if (ref.qty_at(row.side, px) > 0 || ref.levels(row.side) < kLevelCap) return true;
        if (px == row.px) return false;
        int at_old = 0;
        for (const ObRefRow& r : ref.rows)
            if (r.live && r.side == row.side && r.px == row.px) ++at_old;
        return at_old == 1;
    };

    for (int step = 0; step < 8000 && ok; ++step) {
        const int live = ref.live_count();
        const int op = rng.below(100);
        if (op < 45 || live == 0) {
            if (live >= kOrderCap) continue;
            pitlane::BookEvent e{};
            e.act = kAdd;
            e.id = next_id++;
            e.px = 120 + rng.below(30);
            e.qty = 1 + rng.below(8);
            e.side = static_cast<uint8_t>(rng.below(2) == 0 ? 1 : 2);
            e.ts_us = step;
            const bool expect_ok = can_add(e.side, e.px);
            const bool bb = book.apply(e);
            if (bb != expect_ok) {
                ok = false;
                break;
            }
            if (expect_ok) (void)ref.add(e.id, e.px, e.qty, e.side);
        } else if (op < 62) {
            const uint64_t id = ref.pick(rng);
            pitlane::BookEvent e{};
            e.act = kDel;
            e.id = id;
            ok = book.apply(e) && ref.cancel(id);
        } else if (op < 76) {
            const uint64_t id = ref.pick(rng);
            const int at = ref.find(id);
            if (at < 0) continue;
            const ObRefRow& row = ref.rows[static_cast<std::size_t>(at)];
            pitlane::BookEvent e{};
            e.act = kMod;
            e.id = id;
            e.side = row.side;
            const bool same_px = rng.below(100) < 60;
            e.px = same_px ? row.px : 120 + rng.below(30);
            e.qty = rng.below(10) == 0 ? 0 : 1 + rng.below(8);
            e.ts_us = step;
            const bool expect_ok = can_modify(id, e.px, e.qty);
            const bool bb = book.apply(e);
            if (bb != expect_ok) {
                ok = false;
                break;
            }
            if (expect_ok) (void)ref.modify(id, e.px, e.qty);
        } else if (op < 90) {
            const uint64_t id = ref.pick(rng);
            pitlane::BookEvent e{};
            e.act = kTrd;
            e.id = id;
            e.qty = 1 + rng.below(8);
            e.ts_us = step;
            ok = book.apply(e) && ref.trade(id, e.qty);
        } else {
            const uint8_t side = static_cast<uint8_t>(rng.below(2) == 0 ? 1 : 2);
            const int64_t px = 120 + rng.below(30);
            const int64_t qty = 1 + rng.below(20);
            pitlane::BookFill fills[64]{};
            std::vector<std::pair<uint64_t, int64_t>> want;
            const int n = book.trade_at(side, px, qty, fills, 64);
            const int m = ref.trade_at(side, px, qty, want);
            ok = n == m;
            for (int i = 0; ok && i < n; ++i) {
                ok = fills[i].id == want[static_cast<std::size_t>(i)].first &&
                     fills[i].qty == want[static_cast<std::size_t>(i)].second && fills[i].px == px;
            }
        }
        if (step % 250 == 0 && ok) ok = ob_same_state(book, ref);
    }
    expect(ok, "ob caps model apply");
    expect(ob_same_state(book, ref), "ob caps model state");
}

static void check_venue_books() {
    using Set = pitlane::VenueBooks<3, 256, 64, 32, 16>;
    static Set set;
    expect(set.attach(1, 2, 100), "venue attach one");
    expect(set.attach(2, 1, 50, 25), "venue attach two");
    expect(set.attach(3, 0, 200), "venue attach three");
    expect(!set.attach(3) && !set.attach(0), "venue attach rejects");
    expect(set.venues() == 3 && set.live() == 3, "venue counts");

    const auto add = [&](uint32_t venue, uint64_t id, int64_t px, int64_t qty, uint8_t side) {
        pitlane::BookEvent e{};
        e.id = id;
        e.px = px;
        e.qty = qty;
        e.side = side;
        e.act = static_cast<uint8_t>(pitlane::BookAct::Add);
        expect(set.book(venue) && set.book(venue)->apply(e), "venue book add");
    };
    add(1, 11, 100, 5, 1);
    add(1, 12, 102, 4, 2);
    add(1, 13, 101, 2, 2);
    add(2, 21, 101, 3, 1);
    add(2, 22, 103, 2, 2);
    add(3, 31, 99, 7, 1);
    add(3, 32, 101, 6, 2);
    expect(set.invariant(), "venue books invariant");

    int64_t px = 0;
    int64_t qty = 0;
    uint32_t venue = 0;
    expect(set.best(1, px, qty, venue) && px == 101 && qty == 3 && venue == 2, "venue best bid");
    expect(set.best(2, px, qty, venue) && px == 101 && qty == 2 && venue == 1, "venue best ask");

    pitlane::ConsolidLevel rows[8]{};
    int n = set.depth(2, rows, 8);
    expect(n == 3, "venue depth rows");
    expect(rows[0].px == 101 && rows[0].qty == 8 && rows[0].orders == 2 && rows[0].venue == 1, "venue depth merge");
    expect(rows[1].px == 102 && rows[1].qty == 4 && rows[2].px == 103 && rows[2].qty == 2, "venue depth order");
    n = set.depth(1, rows, 8);
    expect(n == 3 && rows[0].px == 101 && rows[1].px == 100 && rows[2].px == 99, "venue bid depth");

    pitlane::VenueTop tops[3]{};
    expect(set.tops(tops, 3) == 3 && tops[0].venue == 1 && tops[2].ask_px == 101, "venue tops");
    expect(tops[0].latency_bps == 0 && tops[1].latency_bps == 25 && tops[2].latency_bps == 0,
           "venue tops latency");
    pitlane::SorSlice slices[4]{};
    expect(set.plan_buy(10, slices, 4) == 3, "venue buy slices");
    expect(slices[0].venue == 1 && slices[0].qty == 2 && slices[0].px == 101, "venue buy first");
    expect(slices[1].venue == 3 && slices[1].qty == 6 && slices[1].px == 101, "venue buy second");
    expect(slices[2].venue == 2 && slices[2].qty == 2 && slices[2].px == 103, "venue buy last");

    expect(set.set_up(3, false) && set.live() == 2, "venue down");
    expect(set.best(2, px, qty, venue) && px == 101 && qty == 2 && venue == 1, "venue best skips down");
    expect(set.set_up(3, true) && set.live() == 3, "venue back");
    expect(set.plan_sell(10, slices, 4) == 3, "venue sell slices");
    expect(slices[0].venue == 2 && slices[0].qty == 3 && slices[0].px == 101, "venue sell best net");
    expect(slices[1].venue == 1 && slices[1].qty == 5 && slices[1].px == 100, "venue sell second");
    expect(slices[2].venue == 3 && slices[2].qty == 2 && slices[2].px == 99, "venue sell third");
    expect(!set.set_up(9, true), "venue unknown");

    expect(set.detach(2) && set.venues() == 2 && !set.book(2), "venue detach");
    expect(set.best(1, px, qty, venue) && px == 100 && venue == 1, "venue best after detach");
    expect(set.invariant(), "venue books invariant again");
}

static void check_venue_caps() {
    pitlane::VenueCfg cfg{};
    cfg.lag.go_us[0] = 1000000;
    pitlane::PaperVenue::Caps caps{};
    caps.names = 2;
    caps.tickets = 1;
    caps.depth = 1;
    caps.tags = 64;
    pitlane::PaperVenue v(cfg, caps);
    expect(v.caps().names == 2 && v.caps().tickets == 1 && v.caps().depth == 1 && v.caps().tags == 64,
           "venue soft caps");

    const int64_t stamp = (9 * 60 + 40) * 60 * 1000000ll;
    pitlane::Intent in{};
    in.tag = 801;
    in.name = 1;
    in.acct = 1;
    in.px = 100;
    in.qty = 1;
    in.side = 1;
    in.act = 1;
    in.style = 1;
    in.stamp_us = stamp;
    pitlane::Report reps[4]{};
    expect(v.admit(in, stamp, reps, 4).why == pitlane::Why::None, "venue cap first admits");
    in.tag = 802;
    expect(v.admit(in, stamp, reps, 4).why == pitlane::Why::Full, "venue ticket cap");
    in.tag = 803;
    in.name = 2;
    expect(v.admit(in, stamp, reps, 4).why == pitlane::Why::Name, "venue name cap");
}

static void check_orderbook_caps() {
    using Small = pitlane::OrderBook<256, 64, 32>;
    Small book(Small::Caps{100, 16, 8});
    expect(book.caps().ticks == 64 && book.caps().orders == 16 && book.caps().levels == 8,
           "ob caps clamp");
    expect(book.set_caps(Small::Caps{128, 8, 4}) && book.caps().orders == 8, "ob caps set empty");
    Small book2(Small::Caps{128, 16, 8});
    const uint8_t kAdd = static_cast<uint8_t>(pitlane::BookAct::Add);
    const auto ev = [&](uint64_t id, int64_t px, int64_t qty) {
        pitlane::BookEvent e{};
        e.act = kAdd;
        e.id = id;
        e.px = px;
        e.qty = qty;
        e.side = 1;
        return e;
    };
    expect(book2.set_tick(1) && book2.set_window(90, 217), "ob caps window");
    expect(book2.in_window(100) && !book2.in_window(500), "ob caps in_window");
    for (int i = 0; i < 8; ++i) expect(book2.add(ev(1 + static_cast<uint64_t>(i), 100 + i, 1)), "ob caps level add");
    expect(!book2.add(ev(99, 108, 1)), "ob caps level full");
    expect(book2.levels(1) == 8 && book2.live() == 8 && book2.invariant(), "ob caps level invariant");
    for (int i = 0; i < 8; ++i) expect(book2.cancel(1 + static_cast<uint64_t>(i)), "ob caps level cancel");
    for (int i = 0; i < 16; ++i) expect(book2.add(ev(100 + static_cast<uint64_t>(i), 100, 1)), "ob caps order add");
    expect(!book2.add(ev(200, 100, 1)), "ob caps order full");
    expect(book2.live() == 16 && book2.invariant(), "ob caps order invariant");
    expect(!book2.set_caps(Small::Caps{64, 8, 4}), "ob caps shrink busy rejected");
    book2.clear();
    expect(book2.set_caps(Small::Caps{64, 8, 4}) && book2.caps().ticks == 64 && book2.caps().orders == 8 &&
               book2.caps().levels == 4,
           "ob caps shrink");
    expect(book2.set_tick(1) && !book2.set_window(50, 120), "ob caps window span");
    expect(book2.set_window(50, 113), "ob caps window small");
    for (int i = 0; i < 4; ++i) expect(book2.add(ev(300 + static_cast<uint64_t>(i), 60 + i, 1)), "ob caps small add");
    expect(!book2.add(ev(400, 70, 1)), "ob caps small level full");
    expect(!book2.add(ev(401, 500, 1)) && book2.live() == 4, "ob caps out window keeps book");
    expect(book2.invariant(), "ob caps small invariant");
    pitlane::BookSnapRow rows[9]{};
    for (int i = 0; i < 9; ++i) {
        rows[i].id = 500 + static_cast<uint64_t>(i);
        rows[i].px = 60;
        rows[i].qty = 1;
        rows[i].side = 1;
    }
    expect(!book2.load(rows, 9, 1, 0, nullptr) && book2.empty() && book2.invariant(), "ob caps load order cap");
}

static void check_venue_books_caps() {
    using Set = pitlane::VenueBooks<4, 256, 64, 32, 16>;
    static Set set;
    Set::Caps caps{};
    caps.venues = 2;
    caps.ticks = 128;
    caps.orders = 16;
    caps.levels = 8;
    caps.depth = 4;
    expect(set.set_caps(caps), "venue set caps");
    expect(set.caps().venues == 2 && set.caps().ticks == 128 && set.caps().orders == 16 &&
               set.caps().levels == 8 && set.caps().depth == 4,
           "venue caps stored");
    expect(set.attach(1, 2, 10), "venue caps attach one");
    expect(set.attach(2, 1, 20), "venue caps attach two");
    expect(!set.attach(3, 0, 30), "venue caps rejects third");
    expect(set.venues() == 2 && set.live() == 2, "venue caps counts");
    for (int i = 0; i < 5; ++i) {
        pitlane::BookEvent e{};
        e.id = static_cast<uint64_t>(i + 1);
        e.px = 100 + i;
        e.qty = 1;
        e.side = 1;
        e.act = static_cast<uint8_t>(pitlane::BookAct::Add);
        expect(set.book(1) && set.book(1)->apply(e), "venue caps book add");
    }
    {
        pitlane::BookEvent e{};
        e.id = 99;
        e.px = 101;
        e.qty = 2;
        e.side = 2;
        e.act = static_cast<uint8_t>(pitlane::BookAct::Add);
        expect(set.book(2) && set.book(2)->apply(e), "venue caps second book add");
    }
    pitlane::ConsolidLevel rows[16]{};
    const int n = set.depth(1, rows, 16);
    expect(n == 4 && rows[0].px == 104 && rows[3].px == 101, "venue caps depth limit");
    expect(set.invariant(), "venue caps invariant");
    expect(!set.set_caps(Set::Caps{}), "venue caps late set rejected");
    expect(set.detach(2) && set.book(3) == nullptr, "venue caps detach with orders");
    expect(set.attach(3, 0, 30), "venue caps reuse slot");
    expect(set.book(3) && set.book(3)->empty() && set.book(3)->caps().orders == 16, "venue caps reuse clean");
    expect(set.venues() == 2 && set.invariant(), "venue caps after reuse");
}

int main() {
    check_steps();
    check_depth_feed();
    check_slice();
    check_snapshot();
    check_books();
    check_gap();
    check_venue_edges();
    check_venue();
    check_venue_caps();
    check_calendar();
    check_sessions();
    check_session_frame();
    check_session_custom();
    check_session_board();
    check_session_server_timezone();
    check_quote();
    check_framework();
    check_walk();
    check_bar();
    check_window();
    check_cover();
    check_target();
    check_session_book();
    check_own();
    check_quote_ordered();
    check_quote_stats();
    check_cumtick();
    check_auction_est_maker();
    check_ext_match();
    check_mbo();
    check_orderbook();
    check_orderbook_caps();
    check_orderbook_caps_feed();
    check_orderbook_feed();
    check_best_five();
    check_biz();
    check_venue_books();
    check_venue_books_caps();
    if (g_fails) {
        std::fprintf(stderr, "%d book check(s) failed\n", g_fails);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
