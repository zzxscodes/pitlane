#include "pitlane/clear/eval.hpp"
#include "pitlane/clear/clearing.hpp"
#include "pitlane/clear/etf_pr.hpp"
#include "pitlane/clear/fee_split.hpp"
#include "pitlane/clear/follow.hpp"
#include "pitlane/clear/follow_report.hpp"
#include "pitlane/clear/fund.hpp"
#include "pitlane/clear/fx.hpp"
#include "pitlane/clear/pipeline.hpp"
#include "pitlane/clear/report_pack.hpp"
#include "pitlane/clear/statement_detail.hpp"
#include "pitlane/clear/task.hpp"
#include "pitlane/clear/verify.hpp"
#include "pitlane/ops/accounts.hpp"
#include "pitlane/study/ah.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <unistd.h>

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

static void write_tmp(const char* path, const char* body) {
    std::FILE* f = std::fopen(path, "w");
    if (!f) return;
    std::fputs(body, f);
    std::fclose(f);
}

static int64_t utc_us(int y, int m, int d) {
    std::tm tm{};
    tm.tm_year = y - 1900;
    tm.tm_mon = m - 1;
    tm.tm_mday = d;
    return static_cast<int64_t>(timegm(&tm)) * 1000000ll;
}

static void check_statement_detail() {
    char base[64];
    std::snprintf(base, sizeof base, "/tmp/pitlane_clear_%ld", static_cast<long>(::getpid()));
    char stmt_path[96]{};
    std::snprintf(stmt_path, sizeof stmt_path, "%s_stmt.csv", base);
    write_tmp(stmt_path,
              "acct,trader,product,strategy,symbol,side,qty,price,amount,commission,stamp,transfer,other_fee,fee\n"
              "A1,t1,p1,s1,1,buy,1000,10.5000,10500.00,3.15,0,0.10,0,0\n"
              "A1,t1,p1,s1,1,sell,400,11.0000,4400.00,1.32,0.44,0.04,0,0\n"
              "A1,t1,p1,s1,2,buy,200,20.0000,4000.00,1.20,0,0.04,0,0\n");
    pitlane::StmtDetailBook book;
    expect(book.load(stmt_path), "stmt detail load");
    expect(book.rows() == 3 && book.symbols() == 2, "stmt detail counts");
    const pitlane::StmtDetailSummary sum = book.summary();
    expect(sum.buy_qty == 1200 && sum.sell_qty == 400 && sum.net_qty == 800, "stmt detail summary qty");
    expect(sum.amount == 1890000 && sum.total_fee() == 629, "stmt detail summary money");
    const pitlane::StmtSymbolAgg* a1 = book.find_name(1);
    expect(a1 && a1->net_qty == 600 && a1->total_fee() == 505 && a1->amount() == 1490000,
           "stmt detail symbol 1");
    const pitlane::StmtSymbolAgg* a2 = book.find_name(2);
    expect(a2 && a2->net_qty == 200 && a2->total_fee() == 124 && a2->amount() == 400000,
           "stmt detail symbol 2");

    pitlane::ClearingReport rep{};
    rep.rows = 2;
    rep.row[0].name = 1;
    rep.row[0].long_qty = 650;
    rep.row[0].fees = 5;
    rep.row[0].turnover = 14900;
    rep.row[1].name = 2;
    rep.row[1].long_qty = 200;
    rep.row[1].fees = 1;
    rep.row[1].turnover = 4000;
    pitlane::DetailReconOut ro{};
    expect(pitlane::recon_detail(rep, book, 0, 0, 0, ro), "stmt detail recon");
    expect(ro.checked == 2 && ro.count == 2, "stmt detail recon rows");
    expect(ro.qty_breaks == 1 && ro.fee_breaks == 2 && ro.amount_breaks == 0, "stmt detail recon breaks");
    expect(ro.line[0].dqty == 50 && ro.line[0].dfee == -5 && ro.line[0].damount == 0, "stmt detail recon line");
    pitlane::DetailReconOut r2{};
    pitlane::recon_detail(rep, book, 50, 24, 0, r2);
    expect(r2.qty_breaks == 0 && r2.fee_breaks == 0, "stmt detail tolerances inclusive");
    char out_csv[96]{};
    std::snprintf(out_csv, sizeof out_csv, "%s_recon.csv", base);
    expect(pitlane::detail_recon_csv(ro, out_csv), "stmt detail recon csv");

    // Chinese headers, quoted symbol, and a single fee column.
    char cn_path[96]{};
    std::snprintf(cn_path, sizeof cn_path, "%s_cn.tsv", base);
    write_tmp(cn_path,
              "证券代码\t买卖方向\t成交数量\t成交价\t成交金额\t手续费\t印花税\t过户费\t其他费\n"
              "\"000001.SZ\"\t买入\t100\t12.50\t1250.00\t0.50\t0\t0\t0\n");
    pitlane::StmtDetailBook cn;
    expect(cn.load(cn_path), "stmt detail Chinese load");
    expect(cn.rows() == 1 && cn.row(0).name == 0 && std::strcmp(cn.row(0).symbol, "000001.SZ") == 0,
           "stmt detail quoted symbol");
    expect(cn.row(0).price == 125000 && cn.row(0).amount == 125000, "stmt detail fixed point");
    const int resolved = cn.resolve_names([](const char* s) -> uint32_t {
        return std::strcmp(s, "000001.SZ") == 0 ? 7u : 0u;
    });
    expect(resolved == 1 && cn.find_name(7) && cn.find_name(7)->net_qty == 100, "stmt detail resolve names");

    char cust_path[96]{};
    std::snprintf(cust_path, sizeof cust_path, "%s_custody.csv", base);
    write_tmp(cust_path,
              "date=20260102\n"
              "product=testbook\n"
              "total_asset=2000000\n"
              "net_asset=1990000\n"
              "shares=1900000\n"
              "unit_nav=1.047368\n"
              "class_a_shares=1000000\n"
              "class_b_shares=900000\n"
              "class_a_nav=1.050000\n"
              "class_b_nav=1.040000\n"
              "symbol,qty,price,mv\n"
              "1,650,10.5000,6825\n"
              "2,200,20.0000,4000\n");
    pitlane::CustodyBook cb;
    expect(cb.load(cust_path), "custody load");
    expect(cb.report().assets == 2 && cb.report().net_asset == 1990000 && cb.report().unit_nav_ppm == 1047368,
           "custody fields");
    expect(cb.report().class_a_shares == 1000000 && cb.report().class_b_shares == 900000 &&
               cb.report().class_a_nav_ppm == 1050000 && cb.report().class_b_nav_ppm == 1040000,
           "custody class a/b");
    pitlane::ClearingReport crep{};
    crep.rows = 2;
    crep.row[0].name = 1;
    crep.row[0].long_qty = 650;
    crep.row[1].name = 2;
    crep.row[1].long_qty = 200;
    crep.equity = 1990000;
    crep.shares = 1900000;
    crep.unit_nav = 1047368;
    pitlane::CustodyReconOut co{};
    expect(pitlane::custody_reconcile(crep, cb.report(), 10, 10, 0, co), "custody reconcile");
    expect(!co.nav_bad && !co.shares_bad && !co.asset_bad && co.breaks == 0, "custody reconcile ok");
    cb.report_mut().asset[0].qty = 600;
    pitlane::CustodyReconOut co2{};
    pitlane::custody_reconcile(crep, cb.report(), 10, 10, 0, co2);
    expect(co2.asset_bad && co2.breaks == 1 && co2.line[0].dqty == 50, "custody asset break");
    std::remove(stmt_path);
    std::remove(out_csv);
    std::remove(cn_path);
    std::remove(cust_path);
}

static void check_report_pack() {
    pitlane::ClearingReport rep{};
    rep.days = 3;
    rep.equity = 990000;
    pitlane::ClrDayStat* d = rep.day;
    d[0] = pitlane::ClrDayStat{};
    d[0].day_seq = 1;
    d[0].settle_us = utc_us(2025, 12, 31);
    d[0].equity = 1000000;
    d[0].unit_nav = 1000000;
    d[0].cum_nav = 1000000;
    d[0].pnl = 10000;
    d[0].realized = 8000;
    d[0].settled = 3000;
    d[0].fees = 1000;
    d[1] = pitlane::ClrDayStat{};
    d[1].day_seq = 2;
    d[1].settle_us = utc_us(2026, 1, 2);
    d[1].equity = 1100000;
    d[1].unit_nav = 1100000;
    d[1].cum_nav = 1100000;
    d[1].pnl = 100000;
    d[2] = pitlane::ClrDayStat{};
    d[2].day_seq = 3;
    d[2].settle_us = utc_us(2026, 1, 5);
    d[2].equity = 990000;
    d[2].unit_nav = 990000;
    d[2].cum_nav = 990000;
    d[2].pnl = -110000;
    d[2].realized = -110000;
    pitlane::ClearFinalCfg cfg{};
    cfg.warning_nav_ppm = 850000;
    cfg.stop_nav_ppm = 800000;
    pitlane::ClearFinalTable t{};
    expect(pitlane::clear_final_build(rep, cfg, t), "final table build");
    expect(t.rows == 3 && t.year == 2026, "final table rows");
    expect(t.row[0].date == 20251231 && t.row[1].date == 20260102 && t.row[2].date == 20260105,
           "final table dates");
    expect(t.row[0].nav_change_ppm == 0 && t.row[0].ytd_ppm == 0, "final table first row");
    expect(t.row[0].pnl_settle == 10000 && t.row[0].pnl_close == 10000 && t.row[0].cum_pnl == 10000,
           "final table first pnl");
    expect(t.row[0].cum_nav_ppm == 1000000 && t.row[0].warning_gap_ppm == 176470 &&
               t.row[0].stop_gap_ppm == 250000,
           "final table first gaps");
    expect(t.row[1].nav_change_ppm == 100000 && t.row[1].ytd_ppm == 100000, "final table ytd");
    expect(t.row[1].cum_pnl == 110000 && t.row[1].max_drawdown_ppm == 0, "final table cum pnl");
    expect(t.row[2].nav_change_ppm == -100000 && t.row[2].ytd_ppm == -10000, "final table drawdown row");
    expect(t.row[2].drawdown_ppm == 100000 && t.row[2].max_drawdown_ppm == 100000, "final table dd");
    expect(t.row[2].cum_pnl == 0 && t.row[2].warning_gap_ppm == 164705, "final table last cum/gap");
    expect(t.last_unit_nav_ppm == 990000 && t.last_max_drawdown_ppm == 100000, "final table last summary");
    expect(t.total_fees == 1000 && t.total_trades == 0, "final table totals");
    pitlane::ClearFinalCfg no_line{};
    pitlane::ClearFinalTable t2{};
    pitlane::clear_final_build(rep, no_line, t2);
    expect(t2.row[0].warning_gap_ppm == 1000000 && t2.row[0].stop_gap_ppm == 1000000,
           "final table absent line fills 1.0");
    char path[96];
    std::snprintf(path, sizeof path, "/tmp/pitlane_clear_%ld_final.csv", static_cast<long>(::getpid()));
    expect(pitlane::clear_final_csv(t, path), "final table csv");
    std::remove(path);
}

static void check_task_board() {
    pitlane::ClearTaskBoard<4> board;
    board.reset();
    pitlane::ClearTaskReq req{};
    req.action = pitlane::kTaskActionStart;
    req.mode = pitlane::kTaskModeDaily;
    req.steps = pitlane::kClearStepsAll;
    req.date_from = 20260101;
    req.date_to = 20260131;
    std::snprintf(req.trader_id, sizeof req.trader_id, "t1");
    std::snprintf(req.product_id, sizeof req.product_id, "p1");
    std::snprintf(req.strategy_id, sizeof req.strategy_id, "s1");
    std::snprintf(req.account, sizeof req.account, "a1");
    std::snprintf(req.symbols, sizeof req.symbols, "1,2");
    uint32_t id = 0;
    expect(board.submit(req, 100, &id) && id == 1 && board.count() == 1, "task submit");
    const pitlane::ClearTaskSlot* s = board.find(id);
    expect(s && s->state == pitlane::kTaskPending && s->pipeline.requested(pitlane::kClearStepReport),
           "task pending");
    expect(board.start(id, 110), "task start");
    int64_t now = 120;
    for (int guard = 0; guard < 8; ++guard) {
        const int st = board.find(id)->pipeline.next();
        if (st < 0) break;
        expect(board.begin_step(id, st, now), "task begin step");
        expect(board.complete_step(id, st, 0, now + 1), "task complete step");
        now += 2;
    }
    expect(board.finalize(id, now, 12, 3, "ok"), "task finalize");
    s = board.find(id);
    expect(s && s->state == pitlane::kTaskDone && s->ok == 5 && s->failed == 0 && s->rows == 12 && s->breaks == 3,
           "task done summary");
    expect(!board.cancel_id(id, now + 1), "task done cannot cancel");

    pitlane::ClearTaskReq bad = req;
    bad.mode = 9;
    expect(!board.submit(bad, now), "task reject bad mode");
    bad = req;
    bad.date_from = 20260201;
    bad.date_to = 20260101;
    expect(!board.submit(bad, now), "task reject date range");
    bad = req;
    bad.steps = 0xffff;
    expect(!board.submit(bad, now), "task reject steps");

    uint32_t id2 = 0;
    expect(board.submit(req, now, &id2), "task submit 2");
    pitlane::ClearTaskReq cancel{};
    cancel.action = pitlane::kTaskActionCancel;
    cancel.id = id2;
    expect(board.submit(cancel, now + 5), "task cancel submit");
    expect(board.find(id2)->state == pitlane::kTaskCancelled, "task cancelled state");
    expect(!board.submit(cancel, now + 6), "task cancel twice fails");

    pitlane::ClearTaskMeta meta{};
    meta.date = 20260115;
    meta.acct = 5;
    meta.symbol = 2;
    std::snprintf(meta.symbol_code, sizeof meta.symbol_code, "2");
    std::snprintf(meta.trader_id, sizeof meta.trader_id, "t1");
    std::snprintf(meta.product_id, sizeof meta.product_id, "p1");
    std::snprintf(meta.strategy_id, sizeof meta.strategy_id, "s1");
    std::snprintf(meta.account, sizeof meta.account, "a1");
    expect(pitlane::clear_task_match(req, meta), "task filter match");
    pitlane::ClearTaskMeta out = meta;
    out.date = 20260215;
    expect(!pitlane::clear_task_match(req, out), "task filter date");
    out = meta;
    std::snprintf(out.symbol_code, sizeof out.symbol_code, "3");
    out.symbol = 3;
    expect(!pitlane::clear_task_match(req, out), "task filter symbol");
    out = meta;
    out.acct = 6;
    expect(pitlane::clear_task_match(req, out), "task filter acct wildcard");
    pitlane::ClearTaskReq fa = req;
    fa.acct = 5;
    expect(pitlane::clear_task_match(fa, meta) && !pitlane::clear_task_match(fa, out), "task filter acct mismatch");
    // Fixed capacity evicts a terminal task and admits a new one.
    pitlane::ClearTaskBoard<2> small;
    small.reset();
    uint32_t a = 0, b = 0, c = 0;
    expect(small.submit(req, 1, &a) && small.submit(req, 2, &b), "task small fill");
    expect(!small.submit(req, 3, &c), "task small full");
    small.cancel_id(a, 4);
    expect(small.submit(req, 5, &c) && small.count() == 2, "task small evicts terminal");
}

static void check_follow_report() {
    pitlane::FollowBackPoint back[4]{};
    back[0] = {20260101, 1000000, 1000000};
    back[1] = {20260102, 1100000, 1100000};
    back[2] = {20260103, 900000, 990000};
    back[3] = {20260202, 1000000, 990000};
    pitlane::FollowLivePoint live[4]{};
    live[0] = {20260101, 0, 0, 1000000, 1000000, 0};
    live[1] = {20260102, 0, 50000, 1000000, 0, 0};
    live[2] = {20260103, 0, -50000, 1000000, 0, 0};
    live[3] = {20260202, 0, 0, 1000000, 0, 0};
    pitlane::FollowReport rep{};
    expect(pitlane::follow_report_build(back, 4, live, 4, rep), "follow report build");
    expect(rep.rows == 4 && rep.months == 2, "follow report rows/months");
    expect(rep.row[1].back_sum_ppm == 1100000 && rep.row[1].live_sum_ppm == 1050000, "follow report sums");
    expect(rep.row[1].diff_ppm == 50000 && rep.row[2].diff_ppm == -50000 && rep.row[2].sum_diff_ppm == 0,
           "follow report diff");
    expect(rep.row[2].back_dd_ppm == 100000 && rep.row[2].back_max_dd_ppm == 100000, "follow report back dd");
    expect(rep.row[2].live_dd_ppm == 50000 && rep.row[2].live_max_dd_ppm == 50000, "follow report live dd");
    expect(rep.back_return_ppm == -10000 && rep.live_return_ppm == -2500 && rep.diff_ppm == -7500,
           "follow report returns");
    expect(rep.tracking_ppm == 25000 && rep.max_abs_diff_ppm == 50000 && rep.win_days == 1, "follow report tracking");
    expect(rep.month[0].month == 202601 && rep.month[0].back_return_ppm == -10000 &&
               rep.month[0].live_return_ppm == -2500,
           "follow report month 1");
    expect(rep.month[1].month == 202602 && rep.month[1].back_return_ppm == 0 &&
               rep.month[1].live_return_ppm == 0,
           "follow report month 2");
    char path[96];
    std::snprintf(path, sizeof path, "/tmp/pitlane_clear_%ld_follow.csv", static_cast<long>(::getpid()));
    expect(pitlane::follow_report_csv(rep, path), "follow report csv");
    std::remove(path);

    // Missing live day carries the previous sum with a neutral daily return.
    pitlane::FollowLivePoint one_live[1]{};
    one_live[0] = {20260102, 0, 50000, 1000000, 0, 0};
    pitlane::FollowReport sparse{};
    expect(pitlane::follow_report_build(back, 3, one_live, 1, sparse), "follow report sparse");
    expect(sparse.rows == 3 && sparse.row[0].has_live == 0 && sparse.row[0].live_sum_ppm == 1000000,
           "follow report sparse carry");
    expect(sparse.row[1].has_live == 1 && sparse.row[2].has_live == 0 && sparse.row[2].live_sum_ppm == 1050000,
           "follow report sparse live");

    // Trade-record detail: holding, buy, and sell legs.
    pitlane::FollowBook book;
    pitlane::FollowCfg cfg{};
    cfg.mode = pitlane::FollowMode::TradeReplay;
    cfg.fixed_scale = 1000000;
    cfg.trade_cost_ppm = 0;
    book.reset(cfg);
    expect(book.set_prev(1, 1000, 100000, 1), "follow trade prev");
    expect(book.apply_fill(pitlane::FollowFill{1, 1, 500, 105000, 0}), "follow trade buy");
    expect(book.apply_fill(pitlane::FollowFill{1, 2, 200, 110000, 0}), "follow trade sell");
    const uint32_t names[1] = {1};
    const int64_t marks[1] = {112000};
    pitlane::FollowTradeRow rows[2]{};
    const int n = pitlane::follow_trade_rows(book, names, marks, 1, pitlane::kFxPpm, cfg.fixed_scale, rows, 2);
    expect(n == 1, "follow trade rows count");
    expect(rows[0].avg_buy == 105000 && rows[0].avg_sell == 110000 && rows[0].qty == 1300, "follow trade row pos");
    expect(rows[0].holding == 960 && rows[0].buy == 350 && rows[0].sell == 200 && rows[0].local_pnl == 1510 &&
               rows[0].base_pnl == 1510 && rows[0].rate_ppm == 1510,
           "follow trade row pnl");
    expect(rows[0].has_fill && rows[0].has_trade && rows[0].floating == 0, "follow trade row flags");
    pitlane::FollowBook flat;
    flat.reset(cfg);
    flat.set_prev(2, 100, 200000, 1);
    const uint32_t names2[1] = {2};
    const int64_t marks2[1] = {210000};
    pitlane::FollowTradeRow row_flat{};
    pitlane::follow_trade_rows(flat, names2, marks2, 1, pitlane::kFxPpm, cfg.fixed_scale, &row_flat, 1);
    expect(row_flat.floating == 100 && row_flat.holding == 0 && !row_flat.has_fill, "follow no-trade floating");

    char conf_path[96]{};
    // Reuse the pid-based name without the trailing _follow.csv suffix conflict.
    std::snprintf(conf_path, sizeof conf_path, "/tmp/pitlane_clear_%ld_follow.conf",
                  static_cast<long>(::getpid()));
    write_tmp(conf_path,
              "name = demo\n"
              "mode = trade_record\n"
              "scale = fixed\n"
              "fixed_scale = 1000000\n"
              "trade_cost_ppm = 0\n"
              "position = 1 1000 100000 1\n"
              "target = 1 1200 mode=quantity\n"
              "fill = 1 buy 500 105000\n"
              "fill = 1 sell 200 110000\n"
              "mark = 1 112000\n"
              "back = 20260101 1.0000 1.0000\n"
              "back = 20260102 1.1000 1.1000\n"
              "live = 20260101 0 1000000\n"
              "live = 20260102 50000 1000000\n");
    pitlane::FollowConf conf;
    expect(pitlane::follow_conf_load(conf_path, conf), "follow conf load");
    expect(conf.n_pos == 1 && conf.n_target == 1 && conf.n_fill == 2 && conf.n_mark == 1 && conf.n_back == 2 &&
               conf.n_live == 2,
           "follow conf counts");
    expect(conf.cfg.mode == pitlane::FollowMode::TradeReplay && conf.cfg.fixed_scale == 1000000,
           "follow conf cfg");
    pitlane::FollowBook conf_book;
    pitlane::follow_conf_apply(conf, conf_book);
    const pitlane::FollowPnl cp = conf_book.pnl(1, 112000, pitlane::kFxPpm, 1000000);
    expect(cp.local_pnl == 1510 && cp.rate_ppm == 1510, "follow conf book pnl");
    pitlane::FollowReport conf_rep{};
    expect(pitlane::follow_report_build(conf.back, conf.n_back, conf.live, conf.n_live, conf_rep),
           "follow conf report");
    expect(conf_rep.rows == 2 && conf_rep.diff_ppm == 50000, "follow conf report values");
    std::remove(conf_path);

    char bar_path[96]{};
    std::snprintf(bar_path, sizeof bar_path, "/tmp/pitlane_clear_%ld_bars.csv", static_cast<long>(::getpid()));
    write_tmp(bar_path,
              "name,minute,open,high,low,close,volume,turnover,prev_close\n"
              "1,100,100000,101000,99000,100000,10,1000000,99000\n"
              "1,101,100000,102000,100000,102000,30,3060000,99000\n");
    pitlane::FollowBarRow bars[8]{};
    expect(pitlane::follow_load_bars_csv(bar_path, bars, 8) == 2, "follow bars load");
    expect(pitlane::follow_mark_from_bars(bars, 2, 1, pitlane::FollowMark::Close, 30, 0) == 102000, "follow mark close");
    expect(pitlane::follow_mark_from_bars(bars, 2, 1, pitlane::FollowMark::Open, 30, 0) == 100000, "follow mark open");
    expect(pitlane::follow_mark_from_bars(bars, 2, 1, pitlane::FollowMark::PreClose, 30, 0) == 99000,
           "follow mark preclose");
    expect(pitlane::follow_mark_from_bars(bars, 2, 1, pitlane::FollowMark::Twap, 30, 0) == 101000, "follow mark twap");
    expect(pitlane::follow_mark_from_bars(bars, 2, 1, pitlane::FollowMark::Vwap, 30, 0) == 101500, "follow mark vwap");
    std::remove(bar_path);
}

static void check_etf_and_fee() {
    char path[96]{};
    std::snprintf(path, sizeof path, "/tmp/pitlane_clear_%ld_etf.csv", static_cast<long>(::getpid()));
    write_tmp(path,
              "name=510050\n"
              "min_units=900000\n"
              "estimate_cash=120000\n"
              "name,qty,cash_sub,premium_ppm,discount_ppm,purchase_sub,redemption_sub,px,delivered,cross_market\n"
              "1,1000,1,10000,10000,0,0,105000,800,0\n"
              "2,200,2,0,0,400000,380000,200000,0,0\n");
    pitlane::EtfBasket basket{};
    pitlane::EtfComp comps[8]{};
    expect(pitlane::etf_load_basket(path, basket, comps, 8) == 2, "etf load");
    expect(basket.min_units == 900000 && basket.estimate_cash == 120000, "etf basket fields");
    pitlane::EtfPrOut out{};
    expect(pitlane::etf_expand(basket, comps, 2, 900000, true, out), "etf purchase expand");
    expect(out.baskets == 1 && out.etf_qty == 900000, "etf baskets");
    expect(out.legs >= 3, "etf purchase legs");
    bool saw_t2 = false;
    for (int i = 0; i < out.legs; ++i)
        if (out.leg[i].t2_cover) saw_t2 = true;
    expect(saw_t2, "etf t+2 cover");
    pitlane::EtfPrOut red{};
    expect(pitlane::etf_expand(basket, comps, 2, 900000, false, red), "etf redeem expand");
    std::remove(path);

    pitlane::FeeSplitIn in[2]{};
    in[0] = {1, 1490000, 1400};
    in[1] = {2, 400000, 200};
    pitlane::FeeSplitOut fees[2]{};
    expect(pitlane::fee_split_day(in, 2, 629, fees, 2) == 2, "fee split count");
    expect(fees[0].fee + fees[1].fee == 629, "fee split residual");
    expect(fees[0].fee == 629 * 1490000 / 1890000, "fee split by amount");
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
    check_statement_detail();
    check_report_pack();
    check_task_board();
    check_follow_report();
    check_etf_and_fee();
    check_capacity();
    if (g_fails) {
        std::fprintf(stderr, "%d clear check(s) failed\n", g_fails);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
