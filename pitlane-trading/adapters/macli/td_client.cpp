#include "td_client.hpp"

#include "maCliStkTradeApi.h"
#include "maCliStkTradeApiStruct.h"

#include "pitlane/order/ledger_view.hpp"
#include "pitlane/order/style_flags.hpp"
#include "pitlane/util/wirelog.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>

USE_NAMESPACE_MACLI

namespace pitlane {
namespace trading {
namespace {

int64_t now_us() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

int64_t cash_units(const char* s) noexcept {
    if (!s || !*s) return 0;
    return static_cast<int64_t>(std::strtod(s, nullptr));
}

int64_t price_units(const char* s) noexcept {
    if (!s || !*s) return 0;
    const double d = std::strtod(s, nullptr);
    return static_cast<int64_t>(d * 10000.0 + (d >= 0 ? 0.5 : -0.5));
}

void say(WireLog* log, int level, const char* text, long long v) noexcept {
    if (log) log->log(level, text, v);
}

const char* board_to_exchange(const char* bd) noexcept {
    if (!bd) return "";
    if (std::strcmp(bd, "00") == 0 || std::strcmp(bd, "01") == 0 || std::strcmp(bd, "05") == 0) return "SZ";
    if (std::strcmp(bd, "10") == 0 || std::strcmp(bd, "11") == 0 || std::strcmp(bd, "15") == 0) return "SH";
    return "";
}

const char* exchange_of_code(const char* code) noexcept {
    if (!code || !*code) return "";
    switch (code[0]) {
        case '6':
        case '5':
        case '9': return "SH";
        case '0':
        case '1':
        case '2':
        case '3': return "SZ";
        default: return "";
    }
}

bool split_symbol(const char* symbol, char* code, std::size_t cap, char* ex, std::size_t ex_cap) noexcept {
    if (!symbol || !*symbol) return false;
    const char* dot = std::strrchr(symbol, '.');
    std::size_t n = dot ? static_cast<std::size_t>(dot - symbol) : std::strlen(symbol);
    if (n == 0 || n >= cap) return false;
    std::memcpy(code, symbol, n);
    code[n] = 0;
    if (dot && dot[1]) {
        std::snprintf(ex, ex_cap, "%s", dot + 1);
        if (std::strcmp(ex, "SH") != 0 && std::strcmp(ex, "SZ") != 0) {
            // 支持 sh600000 / sz000001 前缀写法
            if (std::strcmp(ex, "sh") == 0 || std::strcmp(ex, "SH.") == 0) std::snprintf(ex, ex_cap, "SH");
            else if (std::strcmp(ex, "sz") == 0) std::snprintf(ex, ex_cap, "SZ");
            else return false;
        }
    } else {
        std::snprintf(ex, ex_cap, "%s", exchange_of_code(code));
    }
    return ex[0] != 0;
}

}  // namespace

struct MacliOrder {
    uint64_t tag{0};
    uint32_t name{0};
    int seq{0};
    int64_t qty{0};
    int64_t filled{0};
    uint64_t t0_cycles{0};
    int64_t t0_us{0};
    uint64_t local_ns{0};
    uint8_t side{0};
    uint8_t off{0};
    uint8_t style{0};
    char sys_id[11]{};
    char code[9]{};
    char stkbd[3]{};
};

struct MacliAcctCtx {
    bool ready{false};
    int64_t cust_code{0};
    int64_t cuacct_code{0};
    char trdacct[21]{};
    char pbu[9]{};
    char stkbd[3]{};
};

class MacliTdSpi;

struct MacliTdClient::Impl {
    CCliStkTradeApi* api{nullptr};
    MacliTdSpi* spi{nullptr};
    MacliTdClient* owner{nullptr};
    std::mutex mu;
    MacliOrder orders[256]{};
    int n_orders{0};
    int seq{0};
    MacliAcctCtx ctx_sz{};
    MacliAcctCtx ctx_sh{};
    int64_t query_id{100000};
};

class MacliTdSpi : public CCliStkTradeSpi {
public:
    explicit MacliTdSpi(MacliTdClient::Impl* impl) : impl_(impl) {}
    int OnConnected() override;
    int OnDisconnected(int reason, const char* err) override;
    int OnRspUserLogin(CFirstSetField* first, CRspStkUserLoginField* rsp, LONGLONG id, int num, int idx) override;
    int OnRspOrder(CFirstSetField* first, CRspStkOrderField* rsp, LONGLONG id, int num, int idx) override;
    int OnRspCancelOrder(CFirstSetField* first, CRspStkCancelOrderField* rsp, LONGLONG id, int num, int idx) override;
    int OnRtnOrderConfirm(CRtnStkOrderConfirmField* rtn) override;
    int OnRtnOrderFill(CRtnStkOrderFillField* rtn) override;
    int OnRspQryExpendableFund(CFirstSetField* first, CRspStkQryExpendableFundField* rsp, LONGLONG id,
                               int num, int idx) override;
    int OnRspQryExpendableShares(CFirstSetField* first, CRspStkQryExpendableSharesField* rsp, LONGLONG id,
                                 int num, int idx) override;

private:
    MacliTdClient::Impl* impl_;
};

namespace {

// 只在发现订单状态/成交时调用；调用方已持锁时会先复制出订单再解锁。
uint64_t find_tag_by_seq(MacliTdClient::Impl* impl, int seq, MacliOrder& out) {
    for (int i = 0; i < impl->n_orders; ++i) {
        if (impl->orders[i].seq == seq) {
            out = impl->orders[i];
            return out.tag;
        }
    }
    return 0;
}

bool find_by_sys(MacliTdClient::Impl* impl, const char* sys_id, MacliOrder& out) {
    if (!sys_id || !*sys_id) return false;
    for (int i = 0; i < impl->n_orders; ++i) {
        if (std::strcmp(impl->orders[i].sys_id, sys_id) == 0) {
            out = impl->orders[i];
            return true;
        }
    }
    return false;
}

void erase_seq(MacliTdClient::Impl* impl, int seq) {
    for (int i = 0; i < impl->n_orders; ++i) {
        if (impl->orders[i].seq == seq) {
            impl->orders[i] = impl->orders[--impl->n_orders];
            return;
        }
    }
}

const char* status_name(char st) noexcept {
    switch (st) {
        case '0': return "未报";
        case '1': return "正报";
        case '2': return "已报";
        case '3': return "已报待撤";
        case '4': return "部成待撤";
        case '5': return "部成部撤";
        case '6': return "已撤";
        case '7': return "部成";
        case '8': return "已成";
        case '9': return "废单";
        case 'A': return "待报";
        case 'B': return "报盘确认";
        default: return "未知";
    }
}

}  // namespace

int MacliTdSpi::OnConnected() { return 0; }

int MacliTdSpi::OnDisconnected(int reason, const char*) {
    MacliTdClient* td = impl_->owner;
    td->ready_.store(false, std::memory_order_release);
    td->can_trade_.store(false, std::memory_order_release);
    say(td->log_, 1, "[macli] disconnected reason=", reason);
    return 0;
}

int MacliTdSpi::OnRspUserLogin(CFirstSetField* first, CRspStkUserLoginField* rsp, LONGLONG, int, int) {
    MacliTdClient* td = impl_->owner;
    if (!first || first->iMsgCode != 0) {
        say(td->log_, 1, "[macli] login rejected code=", first ? first->iMsgCode : -1);
        td->failed_.store(true, std::memory_order_release);
        return -1;
    }
    if (!rsp) return 0;
    const char* ex = board_to_exchange(rsp->szStkbd);
    MacliAcctCtx c{};
    c.ready = true;
    c.cust_code = rsp->llCustCode;
    c.cuacct_code = rsp->llCuacctCode;
    std::snprintf(c.trdacct, sizeof c.trdacct, "%s", rsp->szStkTrdacct);
    std::snprintf(c.pbu, sizeof c.pbu, "%s", rsp->szStkpbu);
    std::snprintf(c.stkbd, sizeof c.stkbd, "%s", rsp->szStkbd);
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        if (std::strcmp(ex, "SH") == 0) impl_->ctx_sh = c;
        else impl_->ctx_sz = c;
    }
    td->ready_.store(true, std::memory_order_release);
    td->can_trade_.store(true, std::memory_order_release);
    if (!td->recovered_.load(std::memory_order_acquire)) {
        RecoveryStats st{};
        st.day = 0;
        st.done = true;
        td->stats_ = st;
        td->recovered_.store(true, std::memory_order_release);
        if (td->rec_fn_) td->rec_fn_(td->rec_user_, td->stats_, now_us());
    }
    say(td->log_, 2, "[macli] login ok cuacct=", c.cuacct_code);
    return 0;
}

int MacliTdSpi::OnRspOrder(CFirstSetField* first, CRspStkOrderField* rsp, LONGLONG id, int, int) {
    MacliTdClient* td = impl_->owner;
    MacliOrder o{};
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        found = find_tag_by_seq(impl_, static_cast<int>(id), o) != 0;
        if (found && (!first || first->iMsgCode != 0)) {
            erase_seq(impl_, o.seq);
        } else if (found && rsp) {
            for (int i = 0; i < impl_->n_orders; ++i) {
                if (impl_->orders[i].seq == o.seq) {
                    std::snprintf(impl_->orders[i].sys_id, sizeof impl_->orders[i].sys_id, "%s", rsp->szOrderId);
                    o = impl_->orders[i];
                    break;
                }
            }
        }
    }
    if (!found) return 0;
    if (!first || first->iMsgCode != 0) {
        const int err = first ? first->iMsgCode : -1;
        if (td->reject_fn_) td->reject_fn_(td->reject_user_, o.tag, err, now_us());
        say(td->log_, 1, "[macli] order rejected code=", err);
        return 0;
    }
    if (td->accept_fn_) {
        LiveOrder lo{};
        lo.tag = o.tag;
        lo.t0_cycles = o.t0_cycles;
        lo.t0_us = o.t0_us;
        lo.local_ns = o.local_ns;
        lo.name = o.name;
        lo.acct = td->ledger_acct_;
        lo.side = o.side;
        lo.off = o.off;
        lo.style = o.style;
        lo.qty = o.qty;
        lo.order_ref = o.seq;
        std::snprintf(lo.instrument, sizeof lo.instrument, "%s", o.code);
        std::snprintf(lo.sys_id, sizeof lo.sys_id, "%s", o.sys_id);
        td->accept_fn_(td->accept_user_, lo, now_us(), 0);
    }
    return 0;
}

int MacliTdSpi::OnRspCancelOrder(CFirstSetField*, CRspStkCancelOrderField*, LONGLONG, int, int) {
    return 0;
}

int MacliTdSpi::OnRtnOrderConfirm(CRtnStkOrderConfirmField* rtn) {
    MacliTdClient* td = impl_->owner;
    if (!rtn) return 0;
    MacliOrder o{};
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        found = find_by_sys(impl_, rtn->szOrderId, o);
        if (!found) found = find_tag_by_seq(impl_, rtn->iOrderBsn, o) != 0;
    }
    if (!found) return 0;
    const char st = rtn->chOrderStatus;
    const bool final = st == '5' || st == '6' || st == '8' || st == '9';
    if (!final) return 0;
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        erase_seq(impl_, o.seq);
    }
    if (st == '9') {
        if (td->reject_fn_) td->reject_fn_(td->reject_user_, o.tag, 9, now_us());
    } else if (td->done_fn_) {
        td->done_fn_(td->done_user_, o.tag, o.filled, st == '8' ? 0 : (st == '5' ? 2 : 1), now_us());
    }
    say(td->log_, 2, "[macli] order final status=", static_cast<long long>(st));
    (void)status_name(st);
    return 0;
}

int MacliTdSpi::OnRtnOrderFill(CRtnStkOrderFillField* rtn) {
    MacliTdClient* td = impl_->owner;
    if (!rtn) return 0;
    MacliOrder o{};
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        found = find_by_sys(impl_, rtn->szOrderId, o);
        if (!found) found = find_tag_by_seq(impl_, rtn->iOrderBsn, o) != 0;
        if (found) {
            for (int i = 0; i < impl_->n_orders; ++i) {
                if (impl_->orders[i].seq == o.seq) {
                    impl_->orders[i].filled += rtn->llMatchedQty;
                    o.filled = impl_->orders[i].filled;
                    break;
                }
            }
        }
    }
    if (!found) return 0;
    if (td->trade_fn_ && rtn->llMatchedQty > 0) {
        td->trade_fn_(td->trade_user_, o.tag, o.name, price_units(rtn->szMatchedPrice), rtn->llMatchedQty, now_us());
    }
    return 0;
}

int MacliTdSpi::OnRspQryExpendableFund(CFirstSetField* first, CRspStkQryExpendableFundField* rsp, LONGLONG, int,
                                       int) {
    MacliTdClient* td = impl_->owner;
    if (!first || first->iMsgCode != 0 || !rsp) return 0;
    LedgerAsset a{};
    a.tier = static_cast<uint8_t>(LedgerTier::Trader);
    a.acct = td->ledger_acct_;
    a.initial_equity = cash_units(rsp->szFundPrebln);
    a.static_equity = cash_units(rsp->szFundPrebln);
    a.dynamic_equity = cash_units(rsp->szMarketValue);
    a.total_cash = cash_units(rsp->szFundBln);
    a.available_cash = cash_units(rsp->szFundAvl);
    a.market_value = cash_units(rsp->szStkValue);
    a.frozen_cash = cash_units(rsp->szFundFrz);
    a.fund_debt = cash_units(rsp->szFundLoan);
    a.asset_balance = cash_units(rsp->szMarketValue);
    const int64_t stamp = now_us();
    a.send_us = stamp;
    a.stamp_us = stamp;
    if (td->ledger_fn_) td->ledger_fn_(td->ledger_user_, 1, &a, 1, nullptr, 0, stamp);
    return 0;
}

int MacliTdSpi::OnRspQryExpendableShares(CFirstSetField* first, CRspStkQryExpendableSharesField* rsp, LONGLONG,
                                         int, int) {
    MacliTdClient* td = impl_->owner;
    if (!first || first->iMsgCode != 0 || !rsp) return 0;
    LedgerPosition p{};
    p.tier = static_cast<uint8_t>(LedgerTier::Trader);
    p.acct = td->ledger_acct_;
    p.direction = static_cast<uint8_t>(LedgerSide::Long);
    uint32_t name = 0;
    if (td->seats_) name = td->seats_->find_name(rsp->szStkCode);
    p.name = name ? name : kLedgerAny;
    p.product = p.name;
    p.total = rsp->llStkBln;
    p.initial_yesterday = rsp->llStkPrebln;
    p.left_yesterday = rsp->llStkPrebln;
    p.sellable = rsp->llStkAvl;
    p.frozen = rsp->llStkFrz;
    p.yesterday_buy = rsp->llStkPrebln;
    p.cost_px = price_units(rsp->szCostPrice);
    p.last_px = price_units(rsp->szMktVal);
    const int64_t stamp = now_us();
    p.stamp_us = stamp;
    if (td->ledger_fn_) td->ledger_fn_(td->ledger_user_, 2, nullptr, 0, &p, 1, stamp);
    return 0;
}

MacliTdClient::MacliTdClient(Account acct, MacliCfg cfg) : acct_(std::move(acct)), cfg_(std::move(cfg)) {
    impl_ = new Impl();
    impl_->owner = this;
}

MacliTdClient::~MacliTdClient() {
    stop();
    delete impl_;
    impl_ = nullptr;
}

bool MacliTdClient::start() {
    if (impl_->api) return true;
    auto* api = new CCliStkTradeApi();
    auto* spi = new MacliTdSpi(impl_);
    impl_->api = api;
    impl_->spi = spi;
    if (api->RegisterSpi(spi) != 0) {
        say(log_, 0, "[macli] RegisterSpi failed", 0);
        failed_.store(true, std::memory_order_release);
        return false;
    }
    CReqSysField sys{};
    sys.uiTimeout = 10;
    sys.iSsl = -1;
    sys.chDataSet = '1';
    std::snprintf(sys.szSvrAddress, sizeof sys.szSvrAddress, "%s", cfg_.server_ip.c_str());
    sys.nSvrPort = cfg_.server_port;
    if (api->RegisterServer(&sys) != 0) {
        say(log_, 0, "[macli] RegisterServer failed", 0);
        failed_.store(true, std::memory_order_release);
        return false;
    }
    if (api->Init() != 0) {
        say(log_, 0, "[macli] Init failed", 0);
        failed_.store(true, std::memory_order_release);
        return false;
    }
    CReqFixField fix{};
    fix.chChannel = cfg_.channel.empty() ? ' ' : cfg_.channel[0];
    (void)api->RegisterAcct(fix.chChannel, cfg_.mark_info.data(), static_cast<int>(cfg_.mark_info.size()));
    CReqStkUserLoginField login{};
    std::snprintf(login.szAcctType, sizeof login.szAcctType, "Z");
    std::snprintf(login.szAcctId, sizeof login.szAcctId, "%s", cfg_.account.c_str());
    std::snprintf(login.szAuthData, sizeof login.szAuthData, "%s", cfg_.auth_data.c_str());
    login.chUseScope = '0';
    login.chAuthType = '0';
    if (api->ReqUserLogin(&login, 1) != 0) {
        say(log_, 0, "[macli] ReqUserLogin failed", 0);
        failed_.store(true, std::memory_order_release);
        return false;
    }
    say(log_, 2, "[macli] login sent account=", static_cast<long long>(std::strlen(cfg_.account.c_str())));
    return true;
}

void MacliTdClient::stop() {
    if (!impl_ || !impl_->api) return;
    ready_.store(false, std::memory_order_release);
    can_trade_.store(false, std::memory_order_release);
    impl_->api->Exit();
    impl_->api->RegisterSpi(nullptr);
    delete impl_->spi;
    impl_->spi = nullptr;
    delete impl_->api;
    impl_->api = nullptr;
}

int MacliTdClient::insert(const Intent& in) {
    if (!can_trade_.load(std::memory_order_acquire)) return -1;
    char code[9]{};
    char ex[3]{};
    char symbol[40]{};
    const char* seat_code = seats_ ? seats_->find_code(in.name) : "";
    if (seat_code && *seat_code) std::snprintf(symbol, sizeof symbol, "%s", seat_code);
    else if (in.name > 0 && in.name <= acct_.instruments.size())
        std::snprintf(symbol, sizeof symbol, "%s", acct_.instruments[in.name - 1].c_str());
    if (!split_symbol(symbol, code, sizeof code, ex, sizeof ex)) return -2;

    MacliAcctCtx ctx{};
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        ctx = std::strcmp(ex, "SH") == 0 ? impl_->ctx_sh : impl_->ctx_sz;
        if (!ctx.ready) {
            // 登录回报可能只回了一个市场，按配置兜底板块并继续。
            {
                const std::string& bd = std::strcmp(ex, "SH") == 0 ? cfg_.stkbd_sh : cfg_.stkbd_sz;
                std::snprintf(ctx.stkbd, sizeof ctx.stkbd, "%s", bd.c_str());
            }
        }
    }
    if (!ctx.stkbd[0]) return -3;

    CReqStkOrderField req{};
    std::snprintf(req.szStkbd, sizeof req.szStkbd, "%s", ctx.stkbd);
    std::snprintf(req.szStkCode, sizeof req.szStkCode, "%s", code);
    req.llCuacctCode = ctx.cuacct_code;
    req.llCustCode = ctx.cust_code;
    std::snprintf(req.szTrdacct, sizeof req.szTrdacct, "%s", ctx.trdacct);
    std::snprintf(req.szStkpbu, sizeof req.szStkpbu, "%s", ctx.pbu);
    std::snprintf(req.szClientInfo, sizeof req.szClientInfo, "%s", cfg_.mark_info.c_str());
    req.chSecurityLevel = '1';
    req.llOrderQty = in.qty;
    std::snprintf(req.szOrderPrice, sizeof req.szOrderPrice, "%.4f", static_cast<double>(in.px) / 10000.0);

    int biz = buy_side(in.side) ? 100 : 101;
    switch (static_cast<Biz>(in.biz)) {
        case Biz::MarginBuy: biz = 702; break;
        case Biz::ShortSell: biz = 703; break;
        case Biz::BuyToCover: biz = 704; break;
        case Biz::SellToRepay: biz = 705; break;
        case Biz::Subscribe: biz = 181; break;
        case Biz::Redeem: biz = 182; break;
        default: break;
    }
    req.iStkBiz = biz;
    const CounterFlags flags = counter_flags(in.style, in.px_mode);
    // This counter has no until-cancel time. Refuse rather than send a day order.
    if (flags.time == CounterTime::Gtc) return -4;
    // 121 walks five levels and drops the rest. 122 walks five and leaves a limit.
    int action = 100;
    if (flags.px == CounterPx::Five && flags.time == CounterTime::Day) action = 122;
    else if (flags.px == CounterPx::Five) action = 121;
    req.iStkBizAction = action;

    MacliOrder o{};
    o.tag = in.tag;
    o.name = in.name;
    o.qty = in.qty;
    o.side = in.side;
    o.off = static_cast<uint8_t>(in.off);
    o.style = in.style;
    std::snprintf(o.code, sizeof o.code, "%s", code);
    std::snprintf(o.stkbd, sizeof o.stkbd, "%s", ctx.stkbd);
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        if (impl_->n_orders >= 256) return -4;
        o.seq = ++impl_->seq;
        req.iOrderBsn = o.seq;
        impl_->orders[impl_->n_orders++] = o;
    }
    if (impl_->api->ReqOrder(&req, o.seq) != 0) {
        std::lock_guard<std::mutex> lk(impl_->mu);
        erase_seq(impl_, o.seq);
        say(log_, 1, "[macli] ReqOrder failed code=", -1);
        return -5;
    }
    return 0;
}

int MacliTdClient::cancel(uint64_t tag, uint32_t name) {
    (void)name;
    MacliOrder o{};
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        for (int i = 0; i < impl_->n_orders; ++i) {
            if (impl_->orders[i].tag == tag) {
                o = impl_->orders[i];
                found = true;
                break;
            }
        }
    }
    if (!found) return -1;
    CReqStkCancelOrderField req{};
    MacliAcctCtx ctx{};
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        const char* ex = board_to_exchange(o.stkbd);
        ctx = std::strcmp(ex, "SH") == 0 ? impl_->ctx_sh : impl_->ctx_sz;
    }
    req.llCuacctCode = ctx.cuacct_code;
    std::snprintf(req.szStkbd, sizeof req.szStkbd, "%s", o.stkbd);
    std::snprintf(req.szOrderId, sizeof req.szOrderId, "%s", o.sys_id);
    req.iOrderBsn = o.seq;
    std::snprintf(req.szClientInfo, sizeof req.szClientInfo, "%s", cfg_.mark_info.c_str());
    if (impl_->api->ReqCancelOrder(&req, o.seq) != 0) return -2;
    return 0;
}

void MacliTdClient::note_t0(uint64_t tag, uint64_t t0_cycles, int64_t t0_us, uint64_t local_ns) {
    std::lock_guard<std::mutex> lk(impl_->mu);
    for (int i = 0; i < impl_->n_orders; ++i) {
        if (impl_->orders[i].tag == tag) {
            impl_->orders[i].t0_cycles = t0_cycles;
            impl_->orders[i].t0_us = t0_us;
            impl_->orders[i].local_ns = local_ns;
            return;
        }
    }
}

void MacliTdClient::recovery_poll(int64_t) {}

void MacliTdClient::query_ledger() {
    if (!impl_->api || !ready_.load(std::memory_order_acquire)) return;
    MacliAcctCtx sz{};
    MacliAcctCtx sh{};
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        sz = impl_->ctx_sz;
        sh = impl_->ctx_sh;
    }
    auto ask = [&](const MacliAcctCtx& c) {
        if (!c.ready) return;
        CReqStkQryExpendableFundField f{};
        f.llCustCode = c.cust_code;
        f.llCuacctCode = c.cuacct_code;
        f.iValueFlag = 0;
        impl_->api->ReqQryExpendableFund(&f, ++impl_->query_id);
        CReqStkQryExpendableSharesField s{};
        s.llCustCode = c.cust_code;
        s.llCuacctCode = c.cuacct_code;
        s.chQueryFlag = '0';
        s.iQueryNum = 100;
        impl_->api->ReqQryExpendableShares(&s, ++impl_->query_id);
    };
    ask(sz);
    ask(sh);
}

}  // namespace trading
}  // namespace pitlane
