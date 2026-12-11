// XTP Pro stock adapter checks: conf parsing, ticker/exchange and shareholder
// card mapping, price-type/status mapping, ten-level snapshot decode, and the
// neutral raw frame. No XTP session or vendor library calls are made.

#include "adapters/xtp/config.hpp"
#include "adapters/xtp/decode.hpp"
#include "adapters/xtp/mapping.hpp"
#include "adapters/xtp/md_engine.hpp"
#include "adapters/venue_phase.hpp"
#include "adapters/registry.hpp"
#include "adapters/adapter.hpp"

#include "pitlane/desk/session.hpp"
#include "pitlane/order/style_flags.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

using namespace pitlane;
using namespace pitlane::trading;
using namespace XTPX::API;

static int g_fail = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "xtp_check:%d: FAIL %s\n", __LINE__, #cond);    \
            ++g_fail;                                                            \
        }                                                                        \
    } while (0)

static void config_check() {
    const char* path = "/tmp/pitlane_xtp_check.conf";
    std::FILE* f = std::fopen(path, "wb");
    CHECK(f != nullptr);
    if (f) {
        std::fputs("# XTP test conf\n"
                   "[xtp]\n"
                   "fund_account = 100000000731\n"
                   "password = secret\n"
                   "auth_key = abcdef\n"
                   "td_ip = 10.0.0.1\n"
                   "td_port = 8100\n"
                   "md_ip = 10.0.0.2\n"
                   "md_port = 3002\n"
                   "sh_account = A000000731\n"
                   "sz_account = 0200000731\n"
                   "client_id = 3\n"
                   "md_client_id = 4\n"
                   "acct = 7\n"
                   "recover_orphan_grace_ms = 1500\n"
                   "recover_cancel_orphans = 1\n"
                   "unknown_key = ignored\n",
                   f);
        std::fclose(f);
    }
    XtpCfg cfg{};
    std::string err;
    CHECK(xtp_conf_load(path, cfg, err));
    CHECK(cfg.fund_account == "100000000731");
    CHECK(cfg.password == "secret");
    CHECK(cfg.auth_key == "abcdef");
    CHECK(cfg.td_ip == "10.0.0.1" && cfg.td_port == 8100);
    CHECK(cfg.md_ip == "10.0.0.2" && cfg.md_port == 3002);
    CHECK(cfg.sh_account == "A000000731" && cfg.sz_account == "0200000731");
    CHECK(cfg.client_id == 3 && cfg.md_client_id == 4 && cfg.acct == 7);
    CHECK(cfg.recover_orphan_grace_ms == 1500 && cfg.recover_cancel_orphans);
    CHECK(xtp_missing(cfg) == nullptr);

    // Default quote config path sits next to the adapter conf.
    char md[512];
    xtp_md_config_path("/tmp/conf/adapters/xtp.conf", cfg, md, sizeof md);
    CHECK(std::strcmp(md, "/tmp/conf/adapters/xtp_quote.ini") == 0);
    cfg.md_config = "/etc/xtp/quote.ini";
    xtp_md_config_path("/tmp/conf/adapters/xtp.conf", cfg, md, sizeof md);
    CHECK(std::strcmp(md, "/etc/xtp/quote.ini") == 0);

    // Missing required keys are reported in order.
    XtpCfg bad{};
    CHECK(std::strcmp(xtp_missing(bad), "fund_account") == 0);
    bad.fund_account = "a";
    CHECK(std::strcmp(xtp_missing(bad), "password") == 0);
    bad.password = "b";
    CHECK(std::strcmp(xtp_missing(bad), "auth_key") == 0);
    bad.auth_key = "c";
    CHECK(std::strcmp(xtp_missing(bad), "td_ip") == 0);
    bad.td_ip = "h";
    bad.td_port = 1;
    CHECK(std::strcmp(xtp_missing(bad), "md_ip") == 0);
    bad.md_ip = "h2";
    bad.md_port = 2;
    CHECK(xtp_missing(bad) == nullptr);

    // Environment overrides win over file values.
    setenv("PITLANE_XTP_PASSWORD", "envpw", 1);
    setenv("PITLANE_XTP_FUND_ACCOUNT", "envacct", 1);
    setenv("PITLANE_XTP_AUTH_KEY", "envkey", 1);
    XtpCfg envcfg{};
    CHECK(xtp_conf_load(path, envcfg, err));
    xtp_apply_env(envcfg);
    CHECK(envcfg.password == "envpw");
    CHECK(envcfg.fund_account == "envacct");
    CHECK(envcfg.auth_key == "envkey");
    unsetenv("PITLANE_XTP_PASSWORD");
    unsetenv("PITLANE_XTP_FUND_ACCOUNT");
    unsetenv("PITLANE_XTP_AUTH_KEY");

    CHECK(!xtp_conf_load("/tmp/definitely_missing_xtp.conf", cfg, err));
    std::remove(path);
}

static void mapping_check() {
    char t[16];
    xtp_normalize_ticker(" 600000.SH ", t, sizeof t);
    CHECK(std::strcmp(t, "600000") == 0);
    xtp_normalize_ticker("000001", t, sizeof t);
    CHECK(std::strcmp(t, "000001") == 0);
    CHECK(xtp_exchange_of("600000") == XTP_EXCHANGE_SH);
    CHECK(xtp_exchange_of("688981") == XTP_EXCHANGE_SH);
    CHECK(xtp_exchange_of("000001") == XTP_EXCHANGE_SZ);
    CHECK(xtp_exchange_of("300750") == XTP_EXCHANGE_SZ);
    CHECK(xtp_exchange_of("830799") == XTP_EXCHANGE_UNKNOWN);
    CHECK(std::strcmp(xtp_exchange_name(XTP_EXCHANGE_SH), "SH") == 0);
    CHECK(std::strcmp(xtp_exchange_name(XTP_EXCHANGE_SZ), "SZ") == 0);
    CHECK(xtp_market_of("600000") == XTP_MKT_SH_A);
    CHECK(xtp_market_of("000001") == XTP_MKT_SZ_A);
    CHECK(xtp_market_of("830799") == XTP_MKT_UNKNOWN);

    XtpCfg cfg{};
    cfg.sh_account = "A000000731";
    cfg.sz_account = "0200000731";
    CHECK(std::strcmp(xtp_account_for(cfg, XTP_MKT_SH_A), "A000000731") == 0);
    CHECK(std::strcmp(xtp_account_for(cfg, XTP_MKT_SZ_A), "0200000731") == 0);
    CHECK(std::strcmp(xtp_account_for(cfg, XTP_MKT_BJ_A), "") == 0);

    CHECK(xtp_side_of(static_cast<uint8_t>(Side::Buy)) == XTP_SIDE_BUY);
    CHECK(xtp_side_of(static_cast<uint8_t>(Side::Sell)) == XTP_SIDE_SELL);

    // Price types: cash limit, market five-level/fok, best-five rest, and the
    // opposite/own book price modes.
    const CounterFlags lim = counter_flags(static_cast<uint8_t>(Style::Day), static_cast<int8_t>(PxMode::Limit));
    CHECK(lim.px == CounterPx::Limit && lim.time == CounterTime::Day);
    CHECK(xtp_price_type(XTP_MKT_SH_A, lim) == XTP_PRICE_LIMIT);
    CHECK(xtp_price_type(XTP_MKT_SZ_A, lim) == XTP_PRICE_LIMIT);
    const CounterFlags mkt = counter_flags(static_cast<uint8_t>(Style::Immediate), static_cast<int8_t>(PxMode::Market));
    CHECK(xtp_price_type(XTP_MKT_SH_A, mkt) == XTP_PRICE_BEST5_OR_CANCEL);
    CHECK(xtp_price_type(XTP_MKT_SZ_A, mkt) == XTP_PRICE_BEST5_OR_CANCEL);
    const CounterFlags ioc_lim =
        counter_flags(static_cast<uint8_t>(Style::Immediate), static_cast<int8_t>(PxMode::Limit));
    CHECK(ioc_lim.px == CounterPx::Limit && ioc_lim.time == CounterTime::Immediate);
    CHECK(xtp_price_type(XTP_MKT_SH_A, ioc_lim) == XTP_PRICE_BEST5_OR_CANCEL);
    CHECK(xtp_price_type(XTP_MKT_SZ_A, ioc_lim) == XTP_PRICE_BEST5_OR_CANCEL);
    const CounterFlags fok = counter_flags(static_cast<uint8_t>(Style::All), static_cast<int8_t>(PxMode::Market));
    CHECK(xtp_price_type(XTP_MKT_SH_A, fok) == XTP_PRICE_ALL_OR_CANCEL);
    const CounterFlags five_rest =
        counter_flags(static_cast<uint8_t>(Style::BestFiveRest), static_cast<int8_t>(PxMode::Limit));
    CHECK(xtp_price_type(XTP_MKT_SH_A, five_rest) == XTP_PRICE_BEST5_OR_LIMIT);
    CHECK(xtp_price_type(XTP_MKT_SZ_A, five_rest) == XTP_PRICE_LIMIT);
    const CounterFlags five_cancel =
        counter_flags(static_cast<uint8_t>(Style::BestFive), static_cast<int8_t>(PxMode::Limit));
    CHECK(xtp_price_type(XTP_MKT_SH_A, five_cancel) == XTP_PRICE_BEST5_OR_CANCEL);
    const CounterFlags opp = counter_flags(static_cast<uint8_t>(Style::Day), static_cast<int8_t>(PxMode::OppBest));
    CHECK(xtp_price_type(XTP_MKT_SH_A, opp) == XTP_PRICE_REVERSE_BEST_LIMIT);
    const CounterFlags own = counter_flags(static_cast<uint8_t>(Style::Day), static_cast<int8_t>(PxMode::OwnBest));
    CHECK(xtp_price_type(XTP_MKT_SH_A, own) == XTP_PRICE_FORWARD_BEST);
    const CounterFlags gtc = counter_flags(static_cast<uint8_t>(Style::Gtc), static_cast<int8_t>(PxMode::Limit));
    CHECK(xtp_price_type(XTP_MKT_SH_A, gtc) == XTP_PRICE_LIMIT);

    // XTP refuses a market instruction during a call auction; the phase-aware
    // flags turn any auction or after-hours order into a plain limit order.
    const CounterFlags auc_mkt =
        phase_counter_flags(static_cast<uint8_t>(Style::Immediate), static_cast<int8_t>(PxMode::Market),
                            PhaseKind::Auction);
    CHECK(auc_mkt.px == CounterPx::Limit && auc_mkt.time == CounterTime::Day && auc_mkt.send_limit == 1);
    CHECK(xtp_price_type(XTP_MKT_SH_A, auc_mkt) == XTP_PRICE_LIMIT);
    CHECK(xtp_price_type(XTP_MKT_SZ_A, auc_mkt) == XTP_PRICE_LIMIT);
    const CounterFlags auc_close =
        phase_counter_flags(static_cast<uint8_t>(Style::BestFive), static_cast<int8_t>(PxMode::Limit),
                            PhaseKind::CloseAuction);
    CHECK(xtp_price_type(XTP_MKT_SH_A, auc_close) == XTP_PRICE_LIMIT);
    const CounterFlags tail =
        phase_counter_flags(static_cast<uint8_t>(Style::All), static_cast<int8_t>(PxMode::OppBest),
                            PhaseKind::AfterHours);
    CHECK(xtp_price_type(XTP_MKT_SZ_A, tail) == XTP_PRICE_LIMIT);

    CHECK(xtp_status_working(XTP_ORDER_STATUS_NOTRADEQUEUEING));
    CHECK(xtp_status_working(XTP_ORDER_STATUS_PARTTRADEDQUEUEING));
    CHECK(!xtp_status_working(XTP_ORDER_STATUS_ALLTRADED));
    CHECK(xtp_status_terminal(XTP_ORDER_STATUS_ALLTRADED));
    CHECK(xtp_status_terminal(XTP_ORDER_STATUS_PARTTRADEDNOTQUEUEING));
    CHECK(xtp_status_terminal(XTP_ORDER_STATUS_CANCELED));
    CHECK(xtp_status_terminal(XTP_ORDER_STATUS_REJECTED));
    CHECK(xtp_status_rejected(XTP_ORDER_STATUS_REJECTED));
    CHECK(!xtp_status_rejected(XTP_ORDER_STATUS_CANCELED));
    CHECK(xtp_done_status(XTP_ORDER_STATUS_ALLTRADED) == 48);
    CHECK(xtp_done_status(XTP_ORDER_STATUS_PARTTRADEDNOTQUEUEING) == 50);
    CHECK(xtp_done_status(XTP_ORDER_STATUS_CANCELED) == 53);
    CHECK(xtp_done_status(XTP_ORDER_STATUS_REJECTED) == 56);

    char day[9];
    char hms[9];
    int ms = -1;
    const int64_t us = xtp_split_time(20261217093000123ll, day, hms, ms);
    CHECK(std::strcmp(day, "20261217") == 0);
    CHECK(std::strcmp(hms, "09:30:00") == 0);
    CHECK(ms == 123);
    CHECK(us == (9ll * 3600 + 30 * 60) * 1000000ll + 123000ll);
    CHECK(xtp_split_time(0, day, hms, ms) == 0);
    CHECK(xtp_split_time(2026121709300012ll, day, hms, ms) > 0 && ms == 0);
}

static void insert_check() {
    XtpCfg cfg{};
    cfg.sh_account = "A000000731";
    cfg.sz_account = "0200000731";
    Intent in{};
    in.tag = 42;
    in.name = 1;
    in.acct = 3;
    in.biz = static_cast<uint8_t>(Biz::Trade);
    in.side = static_cast<uint8_t>(Side::Buy);
    in.off = Off::Open;
    in.style = static_cast<uint8_t>(Style::Day);
    in.px_mode = static_cast<int8_t>(PxMode::Limit);
    in.px = 105000;
    in.qty = 100;
    XTPOrderInsertInfo req{};
    uint32_t pt = 0;
    CHECK(xtp_build_insert(cfg, in, "600000", 7, req, pt));
    CHECK(std::strcmp(req.ticker, "600000") == 0);
    CHECK(req.market == XTP_MKT_SH_A);
    CHECK(req.order_client_id == 7);
    CHECK(req.order_xtp_id == 0);
    CHECK(req.business_type == XTP_BUSINESS_TYPE_CASH);
    CHECK(req.side == XTP_SIDE_BUY);
    CHECK(req.position_effect == XTP_POSITION_EFFECT_INIT);
    CHECK(req.price_type == XTP_PRICE_LIMIT && pt == XTP_PRICE_LIMIT);
    CHECK(req.price > 10.4 && req.price < 10.6);
    CHECK(req.quantity == 100);
    CHECK(std::strcmp(req.account_id, "A000000731") == 0);

    // Shenzhen sell with a suffix is normalized; cash stock sells keep INIT.
    in.name = 2;
    in.side = static_cast<uint8_t>(Side::Sell);
    in.off = Off::Close;
    in.style = static_cast<uint8_t>(Style::Immediate);
    in.px_mode = static_cast<int8_t>(PxMode::Market);
    in.qty = 300;
    CHECK(xtp_build_insert(cfg, in, "000001.SZ", 9, req, pt));
    CHECK(std::strcmp(req.ticker, "000001") == 0);
    CHECK(req.market == XTP_MKT_SZ_A);
    CHECK(req.side == XTP_SIDE_SELL);
    CHECK(req.position_effect == XTP_POSITION_EFFECT_INIT);
    CHECK(req.price_type == XTP_PRICE_BEST5_OR_CANCEL);
    CHECK(req.quantity == 300);
    CHECK(std::strcmp(req.account_id, "0200000731") == 0);

    // Best-five rest on Shanghai maps to BEST5_OR_LIMIT.
    in.side = static_cast<uint8_t>(Side::Buy);
    in.style = static_cast<uint8_t>(Style::BestFiveRest);
    in.px_mode = static_cast<int8_t>(PxMode::Limit);
    in.px = 101000;
    CHECK(xtp_build_insert(cfg, in, "688981", 10, req, pt));
    CHECK(req.price_type == XTP_PRICE_BEST5_OR_LIMIT);

    // Inside a call auction the same market-style intent is sent as a day limit
    // at the caller's protection price, which the exchange accepts.
    in.style = static_cast<uint8_t>(Style::Immediate);
    in.px_mode = static_cast<int8_t>(PxMode::Market);
    in.px = 101000;
    CHECK(xtp_build_insert(cfg, in, "600000", 11, req, pt, PhaseKind::Auction));
    CHECK(req.price_type == XTP_PRICE_LIMIT && pt == XTP_PRICE_LIMIT);
    CHECK(req.price > 10.09 && req.price < 10.11);
    CHECK(xtp_build_insert(cfg, in, "300750", 12, req, pt, PhaseKind::CloseAuction));
    CHECK(req.price_type == XTP_PRICE_LIMIT);
    CHECK(xtp_build_insert(cfg, in, "688981", 13, req, pt, PhaseKind::AfterHours));
    CHECK(req.price_type == XTP_PRICE_LIMIT);

    // An immediate limit order uses the stock best-five-or-cancel price type
    // (XTP has no cash-stock limit IOC; LIMIT_OR_CANCEL is options FOK only).
    in.side = static_cast<uint8_t>(Side::Buy);
    in.style = static_cast<uint8_t>(Style::Immediate);
    in.px_mode = static_cast<int8_t>(PxMode::Limit);
    in.px = 101000;
    CHECK(xtp_build_insert(cfg, in, "600000", 11, req, pt));
    CHECK(req.price_type == XTP_PRICE_BEST5_OR_CANCEL && pt == XTP_PRICE_BEST5_OR_CANCEL);

    // Invalid inputs are refused before touching the wire.
    in.qty = 0;
    CHECK(!xtp_build_insert(cfg, in, "600000", 11, req, pt));
    in.qty = 100;
    in.style = static_cast<uint8_t>(Style::Day);
    in.px_mode = static_cast<int8_t>(PxMode::Limit);
    in.px = 0;
    CHECK(!xtp_build_insert(cfg, in, "600000", 12, req, pt));
    in.px = 100000;
    CHECK(!xtp_build_insert(cfg, in, "830799", 13, req, pt));
    CHECK(!xtp_build_insert(cfg, in, "600000", 0, req, pt));
}

static void decode_check() {
    XTPMD md{};
    std::snprintf(md.ticker, sizeof md.ticker, "%s", "600000");
    md.exchange_id = XTP_EXCHANGE_SH;
    md.last_price = 10.05;
    md.pre_close_price = 10.00;
    md.open_price = 10.01;
    md.high_price = 10.10;
    md.low_price = 9.98;
    md.upper_limit_price = 11.00;
    md.lower_limit_price = 9.00;
    md.pre_settl_price = 10.00;
    md.data_time = 20261217093000123ll;
    md.qty = 123456;
    md.turnover = 1240000.0;
    for (int i = 0; i < 10; ++i) {
        md.bid[i] = 10.05 - 0.01 * i;
        md.bid_qty[i] = (i + 1) * 100;
        md.ask[i] = 10.06 + 0.01 * i;
        md.ask_qty[i] = (i + 1) * 200;
    }
    RawFrame raw;
    DepthSnap snap;
    CHECK(xtp_decode_md(md, raw, snap));
    CHECK(std::strcmp(raw.instrument, "600000") == 0);
    CHECK(std::strcmp(raw.exchange, "SH") == 0);
    CHECK(std::strcmp(raw.trading_day, "20261217") == 0);
    CHECK(std::strcmp(raw.update_time, "09:30:00") == 0);
    CHECK(raw.update_ms == 123);
    // Raw frame keeps the first five levels.
    CHECK(md_px(raw.bid_px[0]) == 100500 && md_px(raw.bid_px[4]) == 100100);
    CHECK(raw.bid_qty[4] == 500.0);
    CHECK(md_px(raw.ask_px[0]) == 100600 && raw.ask_qty[4] == 1000.0);
    CHECK(raw.volume == 123456.0);
    CHECK(raw.turnover == 1240000.0);
    // Decoded snapshot keeps all ten levels.
    CHECK(snap.n_bid == 10 && snap.n_ask == 10);
    CHECK(snap.bid[0].px == 100500 && snap.bid[0].qty == 100);
    CHECK(snap.bid[9].px == 99600 && snap.bid[9].qty == 1000);
    CHECK(snap.ask[0].px == 100600 && snap.ask[0].qty == 200);
    CHECK(snap.ask[9].px == 101500 && snap.ask[9].qty == 2000);
    CHECK(snap.last_px == 100500 && snap.pre_close == 100000);
    CHECK(snap.upper_limit == 110000 && snap.lower_limit == 90000);
    CHECK(snap.volume == 123456 && snap.turnover == 1240000);
    CHECK(snap.exch_us == (9ll * 3600 + 30 * 60) * 1000000ll + 123000ll);
    CHECK(snap.crossed == 0);
    CHECK(snap.status == kBookTrading);

    // Last price at the upper limit maps to limit-up.
    md.last_price = 11.00;
    CHECK(xtp_decode_md(md, raw, snap));
    CHECK(snap.status == kBookLimitUp);

    // Quotes present with no trade yet is the auction state.
    md.last_price = 0.0;
    CHECK(xtp_decode_md(md, raw, snap));
    CHECK(snap.status == kBookAuction);

    // No valid levels is no-quote.
    for (int i = 0; i < 10; ++i) {
        md.bid[i] = 0.0;
        md.ask[i] = 0.0;
    }
    CHECK(xtp_decode_md(md, raw, snap));
    CHECK(snap.n_bid == 0 && snap.n_ask == 0);
    CHECK(snap.status == kBookNoQuote);

    // Invalid timestamp makes the frame unusable.
    md.data_time = 0;
    CHECK(!xtp_decode_md(md, raw, snap));
}

static void offline_flow_check() {
    // Drive the real XtpMdEngine callback path with no session: collector mode
    // exercises decode -> ten-rung book -> prints -> fanout -> MarketBoard.
    Account acct{};
    acct.instruments = {"600000"};
    acct.work_dir = "/tmp/pitlane_xtp_flow";
    acct.flow_md_dir = acct.work_dir;
    acct.flow_td_dir = acct.work_dir;
    XtpCfg cfg{};
    XtpMdEngine md(acct, cfg);
    SeatBoard seats;
    md.set_seats(&seats);
    md.set_collector(true);
    static int raw_calls = 0;
    static RawFrame got_raw{};
    static DepthSnap got_snap{};
    md.set_raw_fn(
        [](void*, const RawFrame& raw, const DepthSnap& s, const PrintEvent*, int, int64_t) {
            ++raw_calls;
            got_raw = raw;
            got_snap = s;
        },
        nullptr);
    CHECK(md.set_up());
    CHECK(raw_calls == 0);

    XTPMD quote{};
    std::snprintf(quote.ticker, sizeof quote.ticker, "%s", "600000");
    quote.exchange_id = XTP_EXCHANGE_SH;
    quote.last_price = 10.05;
    quote.pre_close_price = 10.00;
    quote.data_time = 20261217093000123ll;
    quote.qty = 10000;
    quote.turnover = 100500.0;
    for (int i = 0; i < 10; ++i) {
        quote.bid[i] = 10.05 - 0.01 * i;
        quote.bid_qty[i] = (i + 1) * 100;
        quote.ask[i] = 10.06 + 0.01 * i;
        quote.ask_qty[i] = (i + 1) * 200;
    }
    md.OnDepthMarketData(&quote, nullptr, 0, 0, nullptr, 0, 0);
    CHECK(raw_calls == 1);
    CHECK(std::strcmp(got_raw.instrument, "600000") == 0);
    CHECK(md_px(got_raw.bid_px[4]) == 100100);
    CHECK(got_snap.n_bid == 10 && got_snap.ask[9].px == 101500);

    const DepthBook* b = md.books().find(1);
    CHECK(b != nullptr);
    if (b) {
        BookView v{};
        b->copy(v);
        CHECK(v.name == 1 && v.n_bid == 10 && v.n_ask == 10);
        CHECK(v.bid[0].px == 100500 && v.bid[9].qty == 1000);
        CHECK(v.ask[0].px == 100600 && v.ask[9].px == 101500);
        CHECK(v.last_px == 100500 && v.status == kBookTrading);
    }
    MarketSnap snap{};
    CHECK(md.live().read(snap));
    CHECK(snap.decoded == 1 && snap.books == 1 && snap.fan_sinks == 1);
    CHECK(snap.book[0].name == 1 && snap.book[0].levels == 10);
    CHECK(snap.book[0].bid[0].px == 100500 && snap.book[0].bid[9].px == 99600);
    CHECK(snap.book[0].ask[9].px == 101500 && snap.book[0].ask[9].qty == 2000);
    CHECK(std::strcmp(seats.find_code(1), "600000") == 0);

    // A second frame with a trade prints a reconstructed aggressive trade.
    quote.last_price = 10.06;
    quote.qty = 10200;
    quote.turnover = 100701.0;
    quote.bid[0] = 10.06;
    quote.bid_qty[0] = 500;
    quote.ask[0] = 10.07;
    md.OnDepthMarketData(&quote, nullptr, 0, 0, nullptr, 0, 0);
    CHECK(raw_calls == 2);
    CHECK(md.live().read(snap));
    CHECK(snap.decoded == 2 && snap.prints >= 1);
}

static void registry_check() {
#ifdef PITLANE_TRADING_HAVE_XTP
    CHECK(adapter_registered("xtp"));
    CHECK(adapter_supported("xtp"));
    CHECK(std::strstr(adapter_names(), "xtp") != nullptr);
    CHECK(!adapter_virtual("xtp"));
    const char* path = "/tmp/pitlane_xtp_registry.conf";
    std::FILE* f = std::fopen(path, "wb");
    CHECK(f != nullptr);
    if (f) {
        std::fputs("fund_account = 100000000731\n"
                   "password = secret\n"
                   "auth_key = abcdef\n"
                   "td_ip = 10.0.0.1\n"
                   "td_port = 8100\n"
                   "md_ip = 10.0.0.2\n"
                   "md_port = 3002\n"
                   "acct = 5\n"
                   "recover_orphan_grace_ms = 900\n"
                   "recover_cancel_orphans = 1\n",
                   f);
        std::fclose(f);
    }
    AdapterCfg out{};
    std::string err;
    CHECK(adapter_conf_common("xtp", path, out, err));
    CHECK(out.adapter == "xtp");
    CHECK(out.account == "100000000731");
    CHECK(out.acct == 5);
    CHECK(out.recover_orphan_grace_ms == 900 && out.recover_cancel_orphans);
    Account acct{};
    acct.instruments = {"600000"};
    acct.work_dir = "/tmp/pitlane_xtp_registry_work";
    acct.flow_md_dir = acct.work_dir;
    acct.flow_td_dir = acct.work_dir;
    auto md = adapter_make_md("xtp", path, acct, err);
    CHECK(md != nullptr);
    auto td = adapter_make_td("xtp", path, acct, err);
    CHECK(td != nullptr);
    std::remove(path);
    CHECK(!adapter_conf_common("xtp", "/tmp/definitely_missing_xtp_registry.conf", out, err));
    CHECK(!err.empty());
#else
    CHECK(!adapter_registered("xtp"));
#endif
}

static int64_t venue_stamp_us(int64_t ymd, int32_t sec) {
    std::tm tm{};
    tm.tm_year = static_cast<int>(ymd / 10000) - 1900;
    tm.tm_mon = static_cast<int>((ymd / 100) % 100) - 1;
    tm.tm_mday = static_cast<int>(ymd % 100);
    tm.tm_hour = sec / 3600;
    tm.tm_min = (sec / 60) % 60;
    tm.tm_sec = sec % 60;
    return (static_cast<int64_t>(timegm(&tm)) - 8 * 3600) * 1000000LL;
}

static void venue_phase_check() {
    VenuePhaseCache cache;
    bool modelled = false;
    const int64_t day = 20261208;
    CHECK(cache.phase_for("astock", "600519", 1, venue_stamp_us(day, 9 * 3600 + 16 * 60), &modelled) ==
          PhaseKind::Auction);
    CHECK(modelled);
    CHECK(cache.phase_for("astock", "600519", 1, venue_stamp_us(day, 9 * 3600 + 21 * 60)) ==
          PhaseKind::AuctionNoCancel);
    CHECK(cache.phase_for("astock", "600519", 1, venue_stamp_us(day, 9 * 3600 + 26 * 60)) ==
          PhaseKind::PreOpen);
    CHECK(cache.phase_for("astock", "600519", 1, venue_stamp_us(day, 14 * 3600 + 58 * 60)) ==
          PhaseKind::CloseAuction);
    CHECK(cache.phase_for("astock", "600519", 1, venue_stamp_us(day, 15 * 3600 + 10 * 60)) ==
          PhaseKind::AfterHours);
    CHECK(cache.phase_for("astock", "688981", 2, venue_stamp_us(day, 15 * 3600 + 10 * 60)) ==
          PhaseKind::AfterHours);
    CHECK(cache.phase_for("astock", "600519", 1, venue_stamp_us(day, 15 * 3600 + 31 * 60)) ==
          PhaseKind::Closed);
    CHECK(cache.phase_for("usstock", "AAPL", 3, venue_stamp_us(day, 10 * 3600), &modelled) ==
          PhaseKind::Closed && !modelled);
}

int main() {
    config_check();
    mapping_check();
    insert_check();
    decode_check();
    venue_phase_check();
    offline_flow_check();
    registry_check();
    if (g_fail) {
        std::fprintf(stderr, "xtp_check: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("xtp_check: ok\n");
    return 0;
}
