#include "td_client.hpp"

#include "quickfix/Application.h"
#include "quickfix/FileLog.h"
#include "quickfix/FileStore.h"
#include "quickfix/Message.h"
#include "quickfix/Session.h"
#include "quickfix/SessionSettings.h"
#include "quickfix/SocketInitiator.h"
#include "quickfix/Values.h"
#include "quickfix/fix42/ExecutionReport.h"
#include "quickfix/fix42/NewOrderSingle.h"
#include "quickfix/fix42/OrderCancelReject.h"
#include "quickfix/fix42/OrderCancelRequest.h"

#include "pitlane/order/ledger_view.hpp"
#include "pitlane/util/wirelog.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>

namespace pitlane {
namespace trading {
namespace {

int64_t now_us() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

void say(WireLog* log, int level, const char* text, long long v) noexcept {
    if (log) log->log(level, text, v);
}

void ensure_dir(const std::string& path) {
    if (path.empty()) return;
    std::string cmd = "mkdir -p '" + path + "'";
    (void)std::system(cmd.c_str());
}

struct SymParts {
    std::string code;
    std::string exchange;  // CG/CS/C1/C2/HK
};

bool to_fix_symbol(const char* symbol, SymParts& out) {
    if (!symbol || !*symbol) return false;
    std::string s(symbol);
    const std::size_t dot = s.rfind('.');
    std::string ex;
    if (dot != std::string::npos) {
        out.code = s.substr(0, dot);
        ex = s.substr(dot + 1);
    } else {
        out.code = s;
        if (!out.code.empty()) {
            switch (out.code[0]) {
                case '6':
                case '5':
                case '9': ex = "SH"; break;
                default: ex = "SZ"; break;
            }
        }
    }
    if (ex == "HK") {
        const std::size_t nz = out.code.find_first_not_of('0');
        if (nz == std::string::npos) out.code = "0";
        else out.code = out.code.substr(nz);
        out.exchange = "HK";
    } else if (ex == "SH" || ex == "HKSH") {
        out.exchange = "CG";
    } else if (ex == "SZ" || ex == "HKSZ") {
        out.exchange = "CS";
    } else {
        return false;
    }
    return !out.code.empty();
}

std::string from_fix_symbol(const std::string& symbol, const std::string& exchange) {
    std::string code = symbol;
    const std::size_t sp = code.find(' ');
    if (sp != std::string::npos) code = code.substr(0, sp);
    std::string ex = exchange;
    if (ex.empty() && sp != std::string::npos) ex = symbol.substr(sp + 1);
    if (ex == "HK") {
        if (code.size() < 5) code.insert(0, 5 - code.size(), '0');
        return code + ".HK";
    }
    if (ex == "CG") return code + ".SH";
    if (ex == "CS") return code + ".SZ";
    if (ex == "C1") return code + ".SH";
    if (ex == "C2") return code + ".SZ";
    return code;
}

FIX::Side fix_side(uint8_t side, int off) {
    (void)off;
    return side == 2 ? FIX::Side_SELL : FIX::Side_BUY;
}

}  // namespace

struct FixOrder {
    uint64_t tag{0};
    uint32_t name{0};
    int64_t qty{0};
    int64_t filled{0};
    uint64_t t0_cycles{0};
    int64_t t0_us{0};
    uint64_t local_ns{0};
    uint8_t side{0};
    uint8_t off{0};
    uint8_t style{0};
    bool accepted{false};
    char cl_ord_id[32]{};
    char symbol[40]{};
};

class FixSpi;

struct FixTdClient::Impl {
    FixTdClient* owner{nullptr};
    std::unique_ptr<FixSpi> app;
    std::unique_ptr<FIX::SessionSettings> settings;
    std::unique_ptr<FIX::FileStoreFactory> store;
    std::unique_ptr<FIX::FileLogFactory> log;
    std::unique_ptr<FIX::SocketInitiator> initiator;
    FIX::SessionID session;
    bool have_session{false};
    std::mutex mu;
    FixOrder orders[256]{};
    int n_orders{0};
    int64_t seq{0};
};

class FixSpi : public FIX::Application {
public:
    explicit FixSpi(FixTdClient::Impl* impl) : impl_(impl) {}
    void onCreate(const FIX::SessionID&) override {}
    void onLogon(const FIX::SessionID& sid) override;
    void onLogout(const FIX::SessionID& sid) override;
    void toAdmin(FIX::Message&, const FIX::SessionID&) override {}
    void toApp(FIX::Message&, const FIX::SessionID&) EXCEPT(FIX::DoNotSend) override {}
    void fromAdmin(const FIX::Message&, const FIX::SessionID&)
        EXCEPT(FIX::FieldNotFound, FIX::IncorrectDataFormat, FIX::IncorrectTagValue, FIX::RejectLogon) override {}
    void fromApp(const FIX::Message&, const FIX::SessionID&)
        EXCEPT(FIX::FieldNotFound, FIX::IncorrectDataFormat, FIX::IncorrectTagValue, FIX::UnsupportedMessageType) override;

private:
    FixTdClient::Impl* impl_;
};

namespace {

FixOrder* find_by_cl(FixTdClient::Impl* impl, const std::string& cl) {
    for (int i = 0; i < impl->n_orders; ++i) {
        if (cl == impl->orders[i].cl_ord_id) return &impl->orders[i];
    }
    return nullptr;
}

FixOrder* find_by_tag(FixTdClient::Impl* impl, uint64_t tag) {
    for (int i = 0; i < impl->n_orders; ++i) {
        if (impl->orders[i].tag == tag) return &impl->orders[i];
    }
    return nullptr;
}

void erase_order(FixTdClient::Impl* impl, FixOrder* o) {
    for (int i = 0; i < impl->n_orders; ++i) {
        if (&impl->orders[i] == o) {
            impl->orders[i] = impl->orders[--impl->n_orders];
            return;
        }
    }
}

std::string field_or(const FIX::Message& m, int tag, const char* def = "") {
    try {
        return m.getField(tag);
    } catch (const std::exception&) {
        return def;
    }
}

int64_t num_or(const FIX::Message& m, int tag, int64_t def = 0) {
    try {
        return static_cast<int64_t>(std::strtod(m.getField(tag).c_str(), nullptr));
    } catch (const std::exception&) {
        return def;
    }
}

}  // namespace

void FixSpi::onLogon(const FIX::SessionID& sid) {
    FixTdClient* td = impl_->owner;
    impl_->session = sid;
    impl_->have_session = true;
    td->ready_.store(true, std::memory_order_release);
    td->failed_.store(false, std::memory_order_release);
    if (!td->recovered_.load(std::memory_order_acquire)) {
        RecoveryStats st{};
        st.done = true;
        td->stats_ = st;
        td->recovered_.store(true, std::memory_order_release);
        if (td->rec_fn_) td->rec_fn_(td->rec_user_, td->stats_, now_us());
    }
    say(td->log_, 2, "[fix] logon ok", 0);
}

void FixSpi::onLogout(const FIX::SessionID&) {
    FixTdClient* td = impl_->owner;
    td->ready_.store(false, std::memory_order_release);
    say(td->log_, 1, "[fix] logout", 0);
}

void FixSpi::fromApp(const FIX::Message& message, const FIX::SessionID& sid)
    EXCEPT(FIX::FieldNotFound, FIX::IncorrectDataFormat, FIX::IncorrectTagValue, FIX::UnsupportedMessageType) {
    FixTdClient* td = impl_->owner;
    (void)sid;
    const std::string type = message.getHeader().getField(FIX::FIELD::MsgType);
    if (type == "PRR" || type == "CRR") {
        const std::string account = field_or(message, FIX::FIELD::Account);
        (void)account;
        if (type == "CRR") {
            LedgerAsset a{};
            a.tier = static_cast<uint8_t>(LedgerTier::Trader);
            a.acct = td->ledger_acct_;
            a.available_cash = static_cast<int64_t>(num_or(message, 8005));
            a.total_cash = a.available_cash;
            a.static_equity = a.available_cash;
            a.dynamic_equity = a.available_cash;
            a.market_value = a.available_cash;
            a.asset_balance = a.available_cash;
            const int64_t stamp = now_us();
            a.send_us = stamp;
            a.stamp_us = stamp;
            if (td->ledger_fn_) td->ledger_fn_(td->ledger_user_, 1, &a, 1, nullptr, 0, stamp);
        } else {
            LedgerPosition p{};
            p.tier = static_cast<uint8_t>(LedgerTier::Trader);
            p.acct = td->ledger_acct_;
            p.direction = static_cast<uint8_t>(LedgerSide::Long);
            const std::string symbol = field_or(message, FIX::FIELD::Symbol);
            const std::string exchange = field_or(message, FIX::FIELD::SecurityExchange);
            const std::string code = from_fix_symbol(symbol, exchange);
            uint32_t name = td->seats_ ? td->seats_->find_name(code.c_str()) : 0;
            p.name = name ? name : kLedgerAny;
            p.product = p.name;
            p.total = static_cast<int64_t>(num_or(message, 8004));
            p.sellable = static_cast<int64_t>(num_or(message, 8005));
            p.frozen = p.total - p.sellable;
            p.left_yesterday = p.total;
            p.initial_yesterday = p.total;
            p.yesterday_buy = p.total;
            const double cost = static_cast<double>(num_or(message, 8006));
            p.cost_px = static_cast<int64_t>(cost / 10000.0 * 10000.0);
            const int64_t stamp = now_us();
            p.stamp_us = stamp;
            if (td->ledger_fn_) td->ledger_fn_(td->ledger_user_, 2, nullptr, 0, &p, 1, stamp);
        }
        return;
    }
    if (type == "8") {
        const std::string cl = field_or(message, FIX::FIELD::ClOrdID);
        const std::string orig = field_or(message, FIX::FIELD::OrigClOrdID);
        std::string key = cl;
        FixOrder* o = nullptr;
        {
            std::lock_guard<std::mutex> lk(impl_->mu);
            o = find_by_cl(impl_, key);
            if (!o && !orig.empty()) o = find_by_cl(impl_, orig);
            if (!o) return;
            const char exec_type = field_or(message, FIX::FIELD::ExecType, "0")[0];
            const char ord_status = field_or(message, FIX::FIELD::OrdStatus, "0")[0];
            const int64_t cum = num_or(message, FIX::FIELD::CumQty);
            const int64_t last_qty = num_or(message, FIX::FIELD::LastQty);
            const int64_t last_px = static_cast<int64_t>(std::strtod(field_or(message, FIX::FIELD::LastPx, "0").c_str(), nullptr) * 10000.0);
            const int64_t avg_px = static_cast<int64_t>(std::strtod(field_or(message, FIX::FIELD::AvgPx, "0").c_str(), nullptr) * 10000.0);
            if (!o->accepted && exec_type != '8') {
                o->accepted = true;
                if (td->accept_fn_) {
                    LiveOrder lo{};
                    lo.tag = o->tag;
                    lo.t0_cycles = o->t0_cycles;
                    lo.t0_us = o->t0_us;
                    lo.local_ns = o->local_ns;
                    lo.name = o->name;
                    lo.acct = td->ledger_acct_;
                    lo.side = o->side;
                    lo.off = o->off;
                    lo.style = o->style;
                    lo.qty = o->qty;
                    lo.order_ref = static_cast<int32_t>(o->tag);
                    std::snprintf(lo.instrument, sizeof lo.instrument, "%s", o->symbol);
                    std::snprintf(lo.sys_id, sizeof lo.sys_id, "%s", field_or(message, FIX::FIELD::OrderID).c_str());
                    td->accept_fn_(td->accept_user_, lo, now_us(), 0);
                }
            }
            if (last_qty > 0) {
                o->filled += last_qty;
                if (td->trade_fn_)
                    td->trade_fn_(td->trade_user_, o->tag, o->name, last_px > 0 ? last_px : avg_px, last_qty, now_us());
            } else if (cum > o->filled) {
                o->filled = cum;
            }
            if (exec_type == '8' || ord_status == '8' || ord_status == '4' || ord_status == '2') {
                const int status = exec_type == '8' ? 3 : (ord_status == '8' ? 0 : (ord_status == '4' ? 2 : 1));
                if (exec_type == '8') {
                    if (td->log_) {
                        const std::string why = field_or(message, FIX::FIELD::OrdRejReason);
                        const std::string text = field_or(message, FIX::FIELD::Text);
                        td->log_->log(1, "[fix] reject reason=", why.c_str());
                        td->log_->log(1, "[fix] reject text=", text.c_str());
                    }
                    if (td->reject_fn_) td->reject_fn_(td->reject_user_, o->tag, 8, now_us());
                } else if (td->done_fn_) {
                    td->done_fn_(td->done_user_, o->tag, o->filled, status, now_us());
                }
                erase_order(impl_, o);
            }
        }
        return;
    }
    if (type == "9") {
        const std::string cl = field_or(message, FIX::FIELD::ClOrdID);
        const std::string orig = field_or(message, FIX::FIELD::OrigClOrdID);
        std::lock_guard<std::mutex> lk(impl_->mu);
        FixOrder* o = find_by_cl(impl_, orig);
        if (!o) o = find_by_cl(impl_, cl);
        if (!o) return;
        if (td->reject_fn_) td->reject_fn_(td->reject_user_, o->tag, 9, now_us());
        erase_order(impl_, o);
        return;
    }
}

FixTdClient::FixTdClient(Account acct, FixCfg cfg) : acct_(std::move(acct)), cfg_(std::move(cfg)) {
    impl_ = new Impl();
    impl_->owner = this;
}

FixTdClient::~FixTdClient() {
    stop();
    delete impl_;
    impl_ = nullptr;
}

bool FixTdClient::start() {
    if (impl_->initiator) return true;
    try {
        impl_->settings = std::make_unique<FIX::SessionSettings>(cfg_.session_conf);
        ensure_dir(impl_->settings->get().getString("FileStorePath"));
        if (impl_->settings->get().has("FileLogPath")) ensure_dir(impl_->settings->get().getString("FileLogPath"));
        impl_->store = std::make_unique<FIX::FileStoreFactory>(*impl_->settings);
        impl_->log = std::make_unique<FIX::FileLogFactory>(*impl_->settings);
        impl_->app = std::make_unique<FixSpi>(impl_);
        impl_->initiator = std::make_unique<FIX::SocketInitiator>(*impl_->app, *impl_->store, *impl_->settings, *impl_->log);
        impl_->initiator->start();
    } catch (const std::exception& e) {
        say(log_, 0, "[fix] start failed", 0);
        if (log_) log_->log(0, "[fix] ", e.what());
        failed_.store(true, std::memory_order_release);
        return false;
    }
    say(log_, 2, "[fix] initiator started", 0);
    return true;
}

void FixTdClient::stop() {
    if (!impl_ || !impl_->initiator) return;
    ready_.store(false, std::memory_order_release);
    try {
        impl_->initiator->stop();
    } catch (...) {
    }
    impl_->initiator.reset();
    impl_->app.reset();
    impl_->log.reset();
    impl_->store.reset();
    impl_->settings.reset();
}

int FixTdClient::insert(const Intent& in) {
    if (!ready_.load(std::memory_order_acquire) || !impl_->have_session) return -1;
    char symbol[40]{};
    if (seats_) {
        const char* c = seats_->find_code(in.name);
        if (c && *c) std::snprintf(symbol, sizeof symbol, "%s", c);
    }
    if (!symbol[0] && in.name > 0 && in.name <= acct_.instruments.size())
        std::snprintf(symbol, sizeof symbol, "%s", acct_.instruments[in.name - 1].c_str());
    SymParts sp{};
    if (!to_fix_symbol(symbol, sp)) return -2;

    FixOrder o{};
    o.tag = in.tag;
    o.name = in.name;
    o.qty = in.qty;
    o.side = in.side;
    o.off = static_cast<uint8_t>(in.off);
    o.style = in.style;
    std::snprintf(o.symbol, sizeof o.symbol, "%s", symbol);
    int64_t seq = 0;
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        if (impl_->n_orders >= 256) return -4;
        seq = ++impl_->seq;
        std::snprintf(o.cl_ord_id, sizeof o.cl_ord_id, "P%lld_%lld", static_cast<long long>(now_us() / 1000),
                      static_cast<long long>(seq));
        impl_->orders[impl_->n_orders++] = o;
    }
    try {
        FIX42::NewOrderSingle req(FIX::ClOrdID(o.cl_ord_id), FIX::HandlInst('2'),
                                  FIX::Symbol(sp.code + " " + sp.exchange), fix_side(in.side, static_cast<int>(in.off)),
                                  FIX::TransactTime(), FIX::OrdType(FIX::OrdType_LIMIT));
        req.set(FIX::SecurityExchange(sp.exchange));
        req.set(FIX::IDSource("A"));
        req.set(FIX::Account(cfg_.account));
        req.set(FIX::OrderQty(static_cast<int32_t>(in.qty)));
        req.set(FIX::Price(static_cast<double>(in.px) / 10000.0));
        req.set(FIX::TimeInForce(FIX::TimeInForce_DAY));
        req.set(FIX::Currency(cfg_.currency));
        req.set(FIX::Text("pitlane"));
        req.setField(847, "DMA");  // AlgoName：CITICS EQD 普通单要求 DMA
        req.getHeader().setField(FIX::SenderSubID(cfg_.account));
        if (!FIX::Session::sendToTarget(req, impl_->session)) {
            std::lock_guard<std::mutex> lk(impl_->mu);
            if (FixOrder* p = find_by_tag(impl_, in.tag)) erase_order(impl_, p);
            return -5;
        }
    } catch (const std::exception& e) {
        std::lock_guard<std::mutex> lk(impl_->mu);
        if (FixOrder* p = find_by_tag(impl_, in.tag)) erase_order(impl_, p);
        say(log_, 0, "[fix] send order exception", 0);
        if (log_) log_->log(0, "[fix] ", e.what());
        return -5;
    }
    return 0;
}

int FixTdClient::cancel(uint64_t tag, uint32_t) {
    if (!ready_.load(std::memory_order_acquire) || !impl_->have_session) return -1;
    FixOrder o{};
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        if (FixOrder* p = find_by_tag(impl_, tag)) {
            o = *p;
            found = true;
        }
    }
    if (!found) return -1;
    SymParts sp{};
    if (!to_fix_symbol(o.symbol, sp)) return -2;
    char new_cl[32]{};
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        std::snprintf(new_cl, sizeof new_cl, "C%lld_%lld", static_cast<long long>(now_us() / 1000),
                      static_cast<long long>(++impl_->seq));
    }
    try {
        FIX42::OrderCancelRequest req(FIX::OrigClOrdID(o.cl_ord_id), FIX::ClOrdID(new_cl),
                                      FIX::Symbol(sp.code + " " + sp.exchange), fix_side(o.side, o.off),
                                      FIX::TransactTime());
        req.set(FIX::SecurityExchange(sp.exchange));
        req.set(FIX::Account(cfg_.account));
        req.set(FIX::OrderQty(static_cast<int32_t>(o.qty)));
        req.set(FIX::Text("pitlane cancel"));
        req.getHeader().setField(FIX::SenderSubID(cfg_.account));
        if (!FIX::Session::sendToTarget(req, impl_->session)) return -3;
    } catch (const std::exception& e) {
        say(log_, 1, "[fix] cancel exception", 0);
        return -3;
    }
    return 0;
}

void FixTdClient::note_t0(uint64_t tag, uint64_t t0_cycles, int64_t t0_us, uint64_t local_ns) {
    std::lock_guard<std::mutex> lk(impl_->mu);
    if (FixOrder* p = find_by_tag(impl_, tag)) {
        p->t0_cycles = t0_cycles;
        p->t0_us = t0_us;
        p->local_ns = local_ns;
    }
}

void FixTdClient::query_ledger() {
    if (!ready_.load(std::memory_order_acquire) || !impl_->have_session) return;
    try {
        {
            FIX::Message q;
            q.getHeader().setField(FIX::FIELD::MsgType, "PRQ");
            q.setField(FIX::Account(cfg_.account));
            q.setField(FIX::ClOrdID("PRQ" + std::to_string(++impl_->seq)));
            q.setField(FIX::Currency(cfg_.currency));
            q.setField(FIX::TransactTime());
            q.getHeader().setField(FIX::SenderSubID(cfg_.account));
            FIX::Session::sendToTarget(q, impl_->session);
        }
        {
            FIX::Message q;
            q.getHeader().setField(FIX::FIELD::MsgType, "CRQ");
            q.setField(FIX::Account(cfg_.account));
            q.setField(FIX::ClOrdID("CRQ" + std::to_string(++impl_->seq)));
            q.setField(FIX::Currency(cfg_.currency));
            q.setField(FIX::TransactTime());
            q.getHeader().setField(FIX::SenderSubID(cfg_.account));
            FIX::Session::sendToTarget(q, impl_->session);
        }
    } catch (const std::exception&) {
    }
}

}  // namespace trading
}  // namespace pitlane
