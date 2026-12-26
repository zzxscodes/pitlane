// Model checks for the realizable portfolio backtest, report analytics and
// dataset catalog helpers. Cold-path deterministic tests.

#include "ops/data_catalog.hpp"
#include "pitlane/study/factor.hpp"
#include "study/backtest_report.hpp"
#include "study/portfolio_backtest.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

int g_fails = 0;

void check(bool cond, const char* what) {
    if (cond) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++g_fails;
}

pitlane::Quote q(uint32_t name, int64_t ts, int64_t bid, int64_t ask, int64_t bq, int64_t aq) {
    pitlane::Quote x{};
    x.name = name;
    x.exch_us = ts;
    x.local_us = ts;
    x.bid_px = bid;
    x.ask_px = ask;
    x.last_px = (bid + ask) / 2;
    x.bid_qty = bq;
    x.ask_qty = aq;
    x.phase = static_cast<uint8_t>(pitlane::MarketPhase::Continuous);
    return x;
}

std::vector<pitlane::Quote> make_tape(const std::vector<int64_t>& mids, int64_t spread = 20) {
    std::vector<pitlane::Quote> t;
    for (std::size_t i = 0; i < mids.size(); ++i) {
        const int64_t mid = mids[i];
        t.push_back(q(1, 1000000 + static_cast<int64_t>(i) * 1000000, mid - spread / 2, mid + spread / 2, 100, 100));
    }
    return t;
}

trading_study::PortfolioSpec base_spec() {
    trading_study::PortfolioSpec s{};
    s.name = 1;
    s.kind = static_cast<uint8_t>(pitlane::FactorKind::Momentum);
    s.window = 2;
    s.sign = 1;
    s.threshold_ppm = 10;
    s.cash = 1000000000;
    s.fee_ppm = 0;
    s.exec_mode = 0;
    s.exec_bars = 1;
    s.rebalance_bars = 1;
    s.buckets = 1;
    s.min_top_qty = 1;
    return s;
}

void test_factors() {
    using namespace pitlane;
    FactorEngine<4, 16> eng;
    const uint8_t kinds[] = {10, 11, 12, 13};
    for (int i = 0; i < 4; ++i) {
        FactorSpec s{static_cast<uint32_t>(i), kinds[i], 4, 1000000};
        check(eng.add(s), "add new factor kind");
    }
    const int64_t px[] = {100000, 101000, 100500, 102000, 103000};
    for (int i = 0; i < 5; ++i) {
        check(eng.on_sample(px[i], 1000 + i * 100), "factor sample");
        check(eng.on_quote(px[i] - 5, px[i] + 5, 10, 20, 1000 + i * 100), "factor quote");
    }
    for (int slot = 0; slot < 4; ++slot) {
        FactorValue v{};
        check(eng.value(slot, v) && v.ready != 0, "new factor ready");
        if (slot == 0) check(v.value >= -1000000 && v.value <= 1000000, "autocorr bounded");
        if (slot == 1) check(v.value >= -1000000 && v.value <= 1000000, "range pos bounded");
        if (slot == 2) check(v.value >= 0, "illiquidity non-negative");
    }
}

void test_execution_modes() {
    // Signal fires at bar 2 (mids 100, 101, 102); bar 3 jumps to 110.
    const std::vector<int64_t> mids = {100000, 101000, 102000, 110000, 120000};
    const auto tape = make_tape(mids);
    trading_study::PortfolioRun same{}, next{};
    auto s0 = base_spec();
    auto s1 = base_spec();
    s1.exec_mode = 1;
    check(trading_study::run_portfolio_tape(tape.data(), static_cast<int>(tape.size()), s0, same), "same-bar run");
    check(trading_study::run_portfolio_tape(tape.data(), static_cast<int>(tape.size()), s1, next), "next-bar run");
    check(same.trades >= 1 && next.trades >= 1, "both modes trade");
    check(same.final_equity > next.final_equity, "same-bar captures jump, next-bar does not");
    check(next.rebalances >= 1, "next-bar rebalances");

    // Threshold skips the whole rebalance when set above the target weight.
    auto st = base_spec();
    st.rebalance_threshold_ppm = 2000000;
    trading_study::PortfolioRun skipped{};
    check(trading_study::run_portfolio_tape(tape.data(), static_cast<int>(tape.size()), st, skipped),
          "threshold run");
    check(skipped.trades == 0 && skipped.threshold_skips > 0, "threshold skips trades");
    check(skipped.final_equity == st.cash, "threshold keeps cash");

    // Wide-spread, minimum top size, locked and zero-size books all block.
    auto sb = base_spec();
    sb.max_spread_ppm = 1;
    trading_study::PortfolioRun blocked{};
    check(trading_study::run_portfolio_tape(tape.data(), static_cast<int>(tape.size()), sb, blocked),
          "spread blocked run");
    check(blocked.trades == 0 && blocked.blocked > 0, "spread filter blocks");
    auto sq = base_spec();
    sq.min_top_qty = 1000;
    trading_study::PortfolioRun small{};
    check(trading_study::run_portfolio_tape(tape.data(), static_cast<int>(tape.size()), sq, small),
          "min qty blocked run");
    check(small.trades == 0 && small.blocked > 0, "min top qty blocks");
    auto sl = base_spec();
    sl.skip_locked = 1;
    std::vector<pitlane::Quote> locked = tape;
    for (auto& x : locked) x.ask_px = x.bid_px;
    trading_study::PortfolioRun lock{};
    check(trading_study::run_portfolio_tape(locked.data(), static_cast<int>(locked.size()), sl, lock),
          "locked blocked run");
    check(lock.trades == 0 && lock.blocked > 0, "locked book blocks");
}

void test_slicing_and_costs() {
    // Five bars: signal at 2, execution over next 3 bars.
    std::vector<int64_t> mids = {100000, 101000, 102000, 100000, 104000};
    auto tape = make_tape(mids);
    // Extra execution bars with equal and skewed liquidity.
    tape.push_back(q(1, 7000000, 105990, 106010, 100, 100));
    tape.push_back(q(1, 8000000, 107990, 108010, 100, 100));
    auto twap = base_spec();
    twap.exec_mode = 2;
    twap.exec_bars = 3;
    trading_study::PortfolioRun t{};
    check(trading_study::run_portfolio_tape(tape.data(), static_cast<int>(tape.size()), twap, t), "twap run");
    check(t.trades >= 3, "twap slices across bars");
    check(t.rebalances >= 1, "twap rebalance counted");

    // Equal top sizes make TWAP and VWAP identical.
    auto vwap = twap;
    vwap.exec_mode = 3;
    trading_study::PortfolioRun v{};
    check(trading_study::run_portfolio_tape(tape.data(), static_cast<int>(tape.size()), vwap, v), "vwap run");
    check(t.trades == v.trades && t.fees == v.fees && t.final_equity == v.final_equity,
          "twap equals vwap with uniform depth");

    // Skewing the historical depth shape changes the VWAP allocation.
    auto skewed = tape;
    skewed[0].bid_qty = 100000;
    skewed[0].ask_qty = 100000;
    skewed[1].bid_qty = 1;
    skewed[1].ask_qty = 1;
    skewed[2].bid_qty = 1;
    skewed[2].ask_qty = 1;
    trading_study::PortfolioRun vs{};
    check(trading_study::run_portfolio_tape(skewed.data(), static_cast<int>(skewed.size()), vwap, vs),
          "skewed vwap run");
    trading_study::PortfolioRun ts{};
    check(trading_study::run_portfolio_tape(skewed.data(), static_cast<int>(skewed.size()), twap, ts),
          "skewed twap run");
    check(vs.final_equity != ts.final_equity, "vwap weights historical depth");

    // A blocked slice is retried on the next tradable bar.
    auto blocked = tape;
    blocked[3].ask_qty = 0;
    trading_study::PortfolioRun bt{};
    check(trading_study::run_portfolio_tape(blocked.data(), static_cast<int>(blocked.size()), twap, bt),
          "blocked slice run");
    check(bt.blocked >= 1 && bt.trades >= 2, "blocked slice retried");

    // Fee arithmetic: constant price after entry, threshold suppresses tiny
    // re-sizing, so the fee is the exact difference between runs.
    std::vector<int64_t> flat = {100000, 101000, 102000, 102000, 102000, 102000};
    auto ft = make_tape(flat);
    auto nofee = base_spec();
    nofee.rebalance_threshold_ppm = 10000;
    auto withfee = nofee;
    withfee.fee_ppm = 1000;
    trading_study::PortfolioRun nf{}, wf{};
    check(trading_study::run_portfolio_tape(ft.data(), static_cast<int>(ft.size()), nofee, nf), "nofee run");
    check(trading_study::run_portfolio_tape(ft.data(), static_cast<int>(ft.size()), withfee, wf), "fee run");
    check(nf.trades == wf.trades && wf.fees > 0, "fee applied once");
    check(nf.final_equity - wf.final_equity == wf.fees, "fee reduces equity exactly");

    // No-short target maps a negative signal to flat.
    std::vector<int64_t> down = {102000, 101000, 100000, 99000, 98000};
    auto dt = make_tape(down);
    auto noshort = base_spec();
    noshort.allow_short = 0;
    trading_study::PortfolioRun ns{};
    check(trading_study::run_portfolio_tape(dt.data(), static_cast<int>(dt.size()), noshort, ns),
          "no-short run");
    check(ns.trades == 0, "no-short skips negative target");

    // Slippage moves the fill price adversely.
    auto slip = base_spec();
    slip.slippage_ppm = 5000;
    trading_study::PortfolioRun sp{}, sp0{};
    check(trading_study::run_portfolio_tape(tape.data(), static_cast<int>(tape.size()), slip, sp), "slippage run");
    check(trading_study::run_portfolio_tape(tape.data(), static_cast<int>(tape.size()), base_spec(), sp0),
          "no slippage run");
    check(sp.final_equity < sp0.final_equity, "slippage costs equity");
}

void test_buckets() {
    std::vector<int64_t> mids;
    for (int i = 0; i < 40; ++i) mids.push_back(100000 + i * 200);
    auto tape = make_tape(mids);
    auto single = base_spec();
    single.rebalance_bars = 5;
    single.buckets = 1;
    single.rebalance_threshold_ppm = 1000;
    auto staggered = single;
    staggered.buckets = 5;
    trading_study::PortfolioRun a{}, b{};
    check(trading_study::run_portfolio_tape(tape.data(), static_cast<int>(tape.size()), single, a), "single bucket");
    check(trading_study::run_portfolio_tape(tape.data(), static_cast<int>(tape.size()), staggered, b),
          "staggered buckets");
    check(b.rebalances > a.rebalances, "staggered buckets rebalance more often");
    check(b.trades > 0 && b.final_equity > staggered.cash, "staggered buckets trade in uptrend");
}

void test_report_calendar_and_catalog() {
    int16_t y = 0;
    int8_t m = 0;
    trading_study::report_ym(1577836800ll * 1000000ll, y, m);
    check(y == 2020 && m == 1, "report calendar 2020-01");
    trading_study::report_ym(1609459200ll * 1000000ll, y, m);
    check(y == 2021 && m == 1, "report calendar 2021-01");
    trading_study::report_ym(1593561600ll * 1000000ll, y, m);
    check(y == 2020 && m == 7, "report calendar 2020-07");

    char kind[16]{};
    char cols[256]{};
    bool ok = false;
    trading_data::catalog_classify("quotes.csv", "ts_us,bid,ask,last,bid_qty,ask_qty,volume\n", kind,
                                   sizeof kind, cols, sizeof cols, ok);
    check(std::strcmp(kind, "csv") == 0 && ok, "catalog csv quote schema");
    trading_data::catalog_classify("bad.csv", "foo,bar\n", kind, sizeof kind, cols, sizeof cols, ok);
    check(std::strcmp(kind, "csv") == 0 && !ok, "catalog csv unknown schema");
    trading_data::catalog_classify("tape.csv", "# pitlane tape v2 exch_us,name,bid_px\n", kind, sizeof kind, cols,
                                   sizeof cols, ok);
    check(std::strcmp(kind, "tape-csv") == 0 && ok, "catalog tape csv");
    trading_data::catalog_classify("ticks.csv", "ts,px,qty\n", kind, sizeof kind, cols, sizeof cols, ok);
    check(std::strcmp(kind, "csv") == 0 && ok, "catalog ticks schema");
    trading_data::catalog_classify("x.parquet", "", kind, sizeof kind, cols, sizeof cols, ok);
    check(std::strcmp(kind, "parquet") == 0 && ok, "catalog parquet");
    trading_data::catalog_classify("x.plt", "", kind, sizeof kind, cols, sizeof cols, ok);
    check(std::strcmp(kind, "tape-block") == 0 && ok, "catalog block tape");
}

}  // namespace

int main() {
    test_factors();
    test_execution_modes();
    test_slicing_and_costs();
    test_buckets();
    test_report_calendar_and_catalog();
    if (g_fails != 0) {
        std::fprintf(stderr, "backtest model checks failed: %d\n", g_fails);
        return 1;
    }
    std::printf("backtest model checks ok\n");
    return 0;
}
