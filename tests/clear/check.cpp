#include "pitlane/clear/eval.hpp"
#include "pitlane/clear/clearing.hpp"
#include "pitlane/clear/follow.hpp"
#include "pitlane/clear/fund.hpp"
#include "pitlane/clear/fx.hpp"
#include "pitlane/clear/pipeline.hpp"
#include "pitlane/clear/verify.hpp"
#include "pitlane/ops/accounts.hpp"
#include "pitlane/study/ah.hpp"

#include <cstdint>
#include <cstdio>

static int g_fails = 0;

static void expect(bool cond, const char* what) {
    if (cond) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++g_fails;
}

static void check_fx() {
    pitlane::FxLadder fx{2000000, 3000000, 5000000};
    expect(pitlane::fx_to_base(100, fx) == 600, "fx chain");
    expect(pitlane::fx_unsettled_to_base(100, fx) == 500, "fx unsettled");
    // 1,000 units at a 10,000 tick gain with multiplier 10 is 10,000 local.
    expect(pitlane::fx_mtm(1000, 110000, 100000, fx, 10) == 60000, "fx mtm");
    expect(pitlane::fx_mtm(-1000, 110000, 100000, fx, 10) == -60000, "fx mtm short");
    expect(pitlane::fx_mtm(0, 110000, 100000, fx, 10) == 0, "fx mtm flat");

    pitlane::UnsettledLot lots[3]{{100, 1}, {-250, 2}, {50, 3}};
    pitlane::FxSettleOut out = pitlane::fx_settle(lots, 3, -100, 2000000);
    expect(out.code == pitlane::kFxSettleOk, "settle ok");
    expect(out.moved_local == -100 && out.moved_base == -200, "settle amount");
    expect(lots[1].local_pnl == -150, "settle largest first");
    expect(lots[0].local_pnl == 100 && lots[2].local_pnl == 50, "settle keeps others");

    pitlane::UnsettledLot one[1]{{100, 0}};
    expect(pitlane::fx_settle(one, 1, -10, 2000000).code == pitlane::kFxSettleSign, "settle sign");
    expect(pitlane::fx_settle(one, 1, 200, 2000000).code == pitlane::kFxSettleTooLarge, "settle too large");
    expect(one[0].local_pnl == 100, "settle no mutation on reject");
    expect(pitlane::fx_settle(one, 1, 100, 0).code == pitlane::kFxSettleRate, "settle rate");
}

static pitlane::EvalKey key(uint32_t name, uint8_t dir) {
    pitlane::EvalKey k{};
    k.product = 1;
    k.strategy = 2;
    k.trader = 3;
    k.counter = 4;
    k.acct = 5;
    k.name = name;
    k.dir = dir;
    return k;
}

static void check_eval() {
    pitlane::EvalBook<8> book;
    book.clear();
    pitlane::EvalInput a{};
    a.key = key(7, pitlane::kEvalLong);
    a.qty = 10;
    a.avg_settle = 100000;
    a.avg_close = 100000;
    a.realized_settled = 50;
    a.realized_unsettle = 30;
    expect(book.merge(a), "eval merge");
    expect(book.size() == 1, "eval one row");

    pitlane::EvalInput b = a;
    b.qty = 10;
    b.avg_settle = 120000;
    b.avg_close = 120000;
    b.realized_settled = 0;
    b.realized_unsettle = 0;
    expect(book.merge(b), "eval merge same key");
    expect(book.size() == 1, "eval still one row");
    const pitlane::EvalRow* r = book.find(a.key);
    expect(r && r->qty == 20 && r->avg_settle == 110000, "eval weighted cost");

    pitlane::FxLadder fx{};
    pitlane::EvalOut o{};
    expect(book.mark(a.key, 130000, 125000, fx, o), "eval mark");
    expect(o.u_settle == 40, "eval settle mark");
    expect(o.u_close == 30, "eval close mark");
    expect(o.total == 120 && o.today == 120, "eval total");
    expect(o.show_fee == 0, "eval fee");

    pitlane::EvalInput f = a;
    f.key = key(7, pitlane::kEvalShort);
    f.qty = 10;
    f.realized_settled = 0;
    f.realized_unsettle = 0;
    f.fee_settled = 5;
    expect(book.merge(f), "eval short merge");
    expect(book.mark(f.key, 90000, 90000, fx, o), "eval short mark");
    expect(o.u_settle == 10, "eval short pnl");
    expect(o.today == 5, "eval fee deducted");

    pitlane::EvalInput bad = a;
    bad.key.name = 0;
    expect(!book.merge(bad), "eval rejects empty name");
}

static void check_follow() {
    pitlane::FollowBook book;
    pitlane::FollowCfg cfg{};
    cfg.mode = pitlane::FollowMode::Quantity;
    cfg.fixed_scale = 100000;
    cfg.trade_cost_ppm = 100000;
    book.reset(cfg);
    expect(book.set_prev(9, 100, 100000), "follow prev");
    pitlane::FollowTarget t{};
    t.name = 9;
    t.mode = pitlane::FollowMode::Quantity;
    t.qty = 120;
    expect(book.set_target(t), "follow target");
    expect(book.resolve_target(9, cfg.fixed_scale, 100000, pitlane::kFxPpm) == 120, "follow qty target");
    pitlane::FollowPnl p = book.pnl(9, 110000, pitlane::kFxPpm, cfg.fixed_scale);
    expect(p.holding == 100, "follow holding");
    expect(p.cost == 22, "follow trade cost");  // 20 * 110000 * 100000 / 1e10
    expect(p.base_pnl == 78, "follow base pnl");
    expect(p.rate_ppm == 780, "follow rate");

    pitlane::FollowTarget w{};
    w.name = 10;
    w.mode = pitlane::FollowMode::Weight;
    w.weight_ppm = 500000;
    w.px = 100000;
    w.mult = 1;
    expect(pitlane::follow_weight_qty(w, 1000000, 0, pitlane::kFxPpm) == 50000, "follow weight qty");
    w.px = 0;
    expect(pitlane::follow_weight_qty(w, 1000000, 100000, pitlane::kFxPpm) == 50000, "follow weight ref");

    pitlane::FollowBook rep;
    pitlane::FollowCfg rc{};
    rc.mode = pitlane::FollowMode::TradeReplay;
    rc.fixed_scale = 1000000;
    rep.reset(rc);
    rep.set_prev(1, 100, 100000);
    expect(rep.apply_fill(pitlane::FollowFill{1, 1, 50, 120000, 0}), "follow buy");
    expect(rep.apply_fill(pitlane::FollowFill{1, 2, 30, 130000, 0}), "follow sell");
    expect(!rep.apply_fill(pitlane::FollowFill{1, 2, 500, 130000, 0}), "follow oversell");
    pitlane::FollowPnl rp = rep.pnl(1, 125000, pitlane::kFxPpm, rc.fixed_scale);
    expect(rp.has_trade, "follow replay trade");
    expect(rp.holding == 175, "follow replay holding");
    expect(rp.buy == 25, "follow replay buy");
    expect(rp.sell == 90, "follow replay sell");
    expect(rp.local_pnl == 290, "follow replay pnl");

    expect(pitlane::follow_day_nav(1000, 100000) == 1010000, "follow day nav");
    expect(pitlane::follow_day_nav(0, 0) == pitlane::kFollowPpm, "follow nav zero scale");
    pitlane::FollowAttr at = pitlane::follow_attr(500, 100000, 100, 10000);
    expect(at.contrib_ppm == 50000, "follow attr contrib");
    expect(at.timing == 490, "follow attr timing");
}

static void check_fund() {
    pitlane::FundSnapshot s{};
    s.pre_nav = 1000000;
    s.today_pnl = 10000;
    s.share_t = 1000000;
    s.share_y = 900000;
    s.pre_unit_ppm = 1000000;
    s.custody_gap_ppm = 20000;
    pitlane::FundUnit u = pitlane::fund_unit(s);
    expect(u.share_adj == 100000, "fund share adj");
    expect(u.unit_ppm == 1110000, "fund unit");
    expect(u.accu_ppm == 1130000, "fund accu");

    pitlane::FundClass c{};
    c.claim_ppm = 500000;
    c.shares = 500000;
    c.custody_gap_ppm = 10000;
    pitlane::FundClassUnit cu = pitlane::fund_class_unit(1000000, c);
    expect(cu.unit_ppm == 1000000 && cu.accu_ppm == 1010000, "fund class");

    expect(pitlane::custody_fee_delta(80, 100) == -80, "custody fall");
    expect(pitlane::custody_fee_delta(120, 100) == -20, "custody rise");
    pitlane::CustodySnap y{100, 50, 25, 7, 3};
    pitlane::CustodySnap t{90, 55, 20, -2, 4};
    pitlane::CustodyFees f = pitlane::custody_fees(t, y);
    expect(f.fee == -90 - 5 - 20, "custody fee sum");
    expect(f.tax == -1, "custody tax");

    pitlane::CarryLot lot{};
    lot.settle_now = true;
    std::snprintf(lot.settle_ccy, sizeof(lot.settle_ccy), "USD");
    std::snprintf(lot.base_ccy, sizeof(lot.base_ccy), "CNY");
    expect(!pitlane::year_carry(lot, 100, 120), "carry keeps cross-currency");
    lot.settle_ccy[0] = 'C';
    lot.settle_ccy[1] = 'N';
    lot.settle_ccy[2] = 'Y';
    lot.settle_ccy[3] = 0;
    expect(pitlane::year_carry(lot, 100, 120) && lot.open_settle == 100 && lot.open_close == 120, "carry rewrite");
}

static void check_ah() {
    expect(pitlane::ah_adjust_a(110000, 5000, 100000) == 95454, "ah adjust");
    expect(pitlane::ah_adjust_a(0, 0, 0) == 0, "ah adjust zero");
    expect(pitlane::ah_adjust_a(100000, 0, -1000000) == 0, "ah adjust bad bonus");
    expect(pitlane::ah_premium_ppm(100000, 100000, 900000) == 1111111, "ah premium");

    pitlane::AhBook book;
    expect(book.set(1, 2, 900000), "ah set");
    expect(book.quote(1, 110000, 100000), "ah quote");
    book.set_dividend(1, 5000, 100000);
    expect(book.premium_ppm(1) == int64_t{95454} * 1000000 / 90000, "ah adjusted premium");
    int32_t n = 0;
    expect(book.average_premium_ppm(&n) == book.premium_ppm(1) && n == 1, "ah average");

    pitlane::AhCalendar cal;
    // 2024-01-06 is a Saturday.
    expect(cal.day(20240106) == pitlane::kAhDayNone, "ah weekend");
    cal.add_a(20240108);
    expect(cal.day(20240108) == pitlane::kAhDayH, "ah single side");
    expect(cal.next_both(20240108) == 20240109, "ah next both");

    pitlane::AhCarry carry;
    int64_t out = 0;
    expect(!carry.push(10, pitlane::kAhDayA, out) && carry.pending == 10, "ah carry single");
    expect(carry.push(5, pitlane::kAhDayBoth, out) && out == 15 && carry.pending == 0, "ah carry flush");

    pitlane::AhTrack<8> track;
    expect(track.push(pitlane::AhPoint{1, 100, 2}), "ah track push");
    expect(track.push(pitlane::AhPoint{2, 110, 2}), "ah track push 2");
    pitlane::AhPoint got[4]{};
    expect(track.since(2, got, 4) == 1 && got[0].premium_ppm == 110, "ah track since");
    expect(!track.push(pitlane::AhPoint{0, 110, 1}), "ah track reject");
}

static void check_pipeline() {
    pitlane::ClearPipeline p;
    p.reset();
    const uint16_t eval_bit = pitlane::kClearStepBit(pitlane::kClearStepEval);
    expect(p.request(eval_bit), "pipeline request eval");
    expect(p.requested(pitlane::kClearStepClear), "pipeline adds clear prerequisite");
    expect(!p.requested(pitlane::kClearStepImport), "pipeline leaves import optional");
    expect(p.next() == pitlane::kClearStepClear, "pipeline clear first");
    expect(p.begin(pitlane::kClearStepClear, 10), "pipeline begin clear");
    expect(p.complete(pitlane::kClearStepClear, 0, 20), "pipeline complete clear");
    expect(p.next() == pitlane::kClearStepEval, "pipeline eval next");
    expect(p.begin(pitlane::kClearStepEval, 30), "pipeline begin eval");
    expect(p.complete(pitlane::kClearStepEval, 0, 40), "pipeline complete eval");
    expect(p.done() && p.next() == -1, "pipeline done");
    expect(!p.failed(), "pipeline not failed");

    // Report reuses the successful clear/eval results.
    expect(p.request(pitlane::kClearStepBit(pitlane::kClearStepReport)), "pipeline request report");
    expect(p.state(pitlane::kClearStepEval) == pitlane::kClearStepOk, "pipeline keeps eval");
    expect(p.next() == pitlane::kClearStepReport, "pipeline report next");
    expect(p.begin(pitlane::kClearStepReport, 50), "pipeline begin report");
    expect(p.complete(pitlane::kClearStepReport, 0, 60), "pipeline complete report");
    expect(p.done(), "pipeline report done");

    // A failed import blocks the rest; a corrected rerun unblocks.
    p.reset();
    expect(p.request(pitlane::kClearStepsAll), "pipeline all");
    expect(p.next() == pitlane::kClearStepImport, "pipeline import first");
    expect(p.begin(pitlane::kClearStepImport, 100), "pipeline begin import");
    expect(p.complete(pitlane::kClearStepImport, 7, 110), "pipeline import fails");
    expect(p.state(pitlane::kClearStepClear) == pitlane::kClearStepBlocked, "pipeline blocks clear");
    expect(p.next() == -1 && p.failed(), "pipeline failed");
    expect(p.begin(pitlane::kClearStepImport, 120), "pipeline retry import");
    expect(p.complete(pitlane::kClearStepImport, 0, 130), "pipeline import fixed");
    expect(p.state(pitlane::kClearStepClear) == pitlane::kClearStepPending, "pipeline unblocks clear");
    expect(p.next() == pitlane::kClearStepClear, "pipeline clear retry");

    // Skipping a prerequisite also satisfies dependents.
    p.reset();
    p.request(pitlane::kClearStepBit(pitlane::kClearStepClear));
    expect(p.skip(pitlane::kClearStepClear, 3, 200), "pipeline skip clear");
    expect(p.state(pitlane::kClearStepClear) == pitlane::kClearStepSkipped, "pipeline skipped state");
    expect(p.done(), "pipeline skip done");
    const pitlane::ClearPipelineOut sum = p.summary();
    expect(sum.skipped == 1 && sum.failed == 0, "pipeline summary");
}

static void check_verify() {
    pitlane::PositionVerify<8> pos;
    pos.clear();
    expect(pos.add_clearing(1, 2, 3, pitlane::kVerifyLong, 100), "pos clearing");
    expect(pos.add_broker(1, 2, 3, pitlane::kVerifyLong, 110), "pos broker");
    expect(pos.add_clearing(1, 2, 3, pitlane::kVerifyShort, 50), "pos short");
    expect(pos.add_broker(1, 2, 3, pitlane::kVerifyShort, 50), "pos short broker");
    expect(pos.add_clearing(1, 2, 4, pitlane::kVerifyLong, 10), "pos missing broker");
    pitlane::PositionDiff pd[8]{};
    pitlane::VerifySum ps{};
    expect(pos.diff(0, pd, 8, &ps) == 2, "pos diff count");
    expect(ps.checked == 3 && ps.bad == 2 && ps.missing == 1, "pos diff summary");
    expect(pd[0].diff == 10, "pos diff value");
    expect(pd[1].bad && !pd[1].has_broker, "pos missing line");

    pitlane::CostVerify<8> cost;
    cost.clear();
    expect(cost.add_clearing(1, 2, 3, 5), "cost clearing");
    expect(cost.add_broker(1, 2, 3, 7), "cost broker");
    expect(cost.add_clearing(1, 2, 4, 3), "cost match");
    expect(cost.add_broker(1, 2, 4, 3), "cost match broker");
    pitlane::CostDiff cd[8]{};
    pitlane::VerifySum cs{};
    expect(cost.diff(1, cd, 8, &cs, true) == 1, "cost diff count");
    expect(cs.checked == 2 && cs.bad == 1 && cd[0].diff == 2, "cost diff summary");

    pitlane::UnitNavVerify<8> nav;
    nav.clear();
    expect(nav.add_clearing(1, 1050000, 1100000, 1000000), "nav clearing");
    expect(nav.add_custody(1, 1050100, 1100000, 1000010), "nav custody");
    expect(nav.add_clearing(2, 1000000, 1000000, 500000), "nav missing custody");
    pitlane::UnitNavDiff nd[8]{};
    pitlane::VerifySum ns{};
    expect(nav.diff(50, 0, nd, 8, &ns) == 2, "nav diff count");
    expect(ns.checked == 2 && ns.bad == 2 && ns.missing == 1, "nav diff summary");
    expect(nd[0].unit_diff_ppm == 100 && nd[0].share_diff == 10 && nd[0].bad, "nav diff values");
    expect(!nd[1].has_custody && nd[1].bad, "nav missing custody");
}

static void check_fund_report() {
    pitlane::FundUnit u = pitlane::fund_unit_flow(1000000, 10000, 0, 100000, 1000000, 20000);
    expect(u.unit_ppm == 1110000 && u.accu_ppm == 1130000, "fund flow unit");
    expect(u.share_adj == 100000, "fund flow diff");

    pitlane::FundAbShare a{600000, 1000000, 610000};
    pitlane::FundAbShare b{400000, 1200000, 390000};
    expect(pitlane::fund_ab_share_diff(a, b, 1000000) == -2000, "fund ab diff");
    pitlane::FundAbShare z{0, 0, 100};
    expect(pitlane::fund_ab_share_diff(z, z, 1000000) == 200, "fund ab fallback");

    expect(pitlane::fund_nav_align(1100000, 1050000, 1060000) == 1110476, "fund align");
    pitlane::FundNavDay prev{20240101, 1000000, 1100000, 1000000, 1100000};
    pitlane::FundNavDay back = pitlane::fund_backfill(prev, 20240102);
    expect(back.date == 20240102 && back.unit_ppm == prev.unit_ppm, "fund backfill");

    const int64_t clear_accu[3] = {1000000, 1100000, 1200000};
    expect(pitlane::fund_extrapolate_max(1000000, 1050000, clear_accu, 3) == 1200000, "fund extrapolate");
    expect(pitlane::fund_extrapolate_max(1000000, 1300000, clear_accu, 3) == 1300000, "fund custody high");
    expect(pitlane::fund_drawdown_ppm(1100000, 1200000) == 83333, "fund drawdown");
    expect(pitlane::fund_drawdown_ppm(1200000, 1200000) == 0, "fund drawdown zero");
    expect(pitlane::fund_ytd_ppm(1100000, 1000000) == 100000, "fund ytd");
    expect(pitlane::fund_ytd_ppm(1100000, 0) == 100000, "fund ytd fallback");
    expect(pitlane::fund_line_ppm(950000, 1000000) == -50000, "fund stop line");
    expect(pitlane::margin_interest_delta(120, 100, true) == -20, "margin delta");
    expect(pitlane::margin_interest_delta(120, 0, false) == -120, "margin first");
    expect(pitlane::fund_share_sync(100, 120, false) == 120, "fund share custody");
    expect(pitlane::fund_share_sync(100, 120, true) == 100, "fund share fixed");
}

static void check_capacity() {
    pitlane::ClearingBook book;
    book.reset(2, pitlane::kEnvLive);
    for (uint32_t name = 1; name <= 10; ++name) {
        book.seed_lot(name, 1, 1, 10000 + static_cast<int64_t>(name) * 10, 1, 100000, 0, true);
    }
    pitlane::ClearingReport rep{};
    book.report(nullptr, 0, pitlane::kEnvLive, rep);
    expect(rep.rows == 10, "clearing keeps more than eight products");
    expect(rep.row[9].name == 10 && rep.row[9].long_qty == 1, "clearing last product row");
    for (int i = 0; i < 300; ++i) {
        book.seed_lot(1, 1, 1, 10000, 1, 100000, 0, true);
    }
    book.report(nullptr, 0, pitlane::kEnvLive, rep);
    expect(rep.rows == 10, "clearing report still bounded by names");
}

int main() {
    check_fx();
    check_eval();
    check_follow();
    check_fund();
    check_ah();
    check_pipeline();
    check_verify();
    check_fund_report();
    check_capacity();
    if (g_fails) {
        std::fprintf(stderr, "%d clear check(s) failed\n", g_fails);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
