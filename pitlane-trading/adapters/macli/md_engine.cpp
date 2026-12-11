#include "md_engine.hpp"

#include "maCliMktData.h"
#include "maCliMktDataStruct.h"
#include "maCliStkTradeApi.h"
#include "maCliStkTradeApiStruct.h"
#include "maMktData.h"

#include "pitlane/util/wirelog.hpp"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>

USE_NAMESPACE_MACLI

namespace pitlane {
namespace trading {
namespace {

int64_t now_us() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

int64_t ma_time_us(long long stamp) noexcept {
    if (stamp <= 0) return now_us();
    char buf[32];
    std::snprintf(buf, sizeof buf, "%lld", stamp);
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0, ms = 0;
    if (std::strlen(buf) >= 17) {
        std::sscanf(buf, "%4d%2d%2d%2d%2d%2d%3d", &y, &mo, &d, &h, &mi, &s, &ms);
    } else {
        return now_us();
    }
    std::tm tm{};
    tm.tm_year = y - 1900;
    tm.tm_mon = mo - 1;
    tm.tm_mday = d;
    tm.tm_hour = h;
    tm.tm_min = mi;
    tm.tm_sec = s;
    const time_t t = timegm(&tm);
    return static_cast<int64_t>(t) * 1000000 + ms * 1000;
}

uint8_t market_status(const ST_MKT_DATA& d) noexcept {
    if (d.uiCurPrice == 0 && d.uiBidPrice[0] == 0 && d.uiAnsPrice[0] == 0) return kCtpNoQuote;
    if (d.uiHighLmtPrice > 0 && static_cast<long long>(d.uiCurPrice) >= d.uiHighLmtPrice) return kCtpLimitUp;
    if (d.uiLowLmtPrice > 0 && static_cast<long long>(d.uiCurPrice) <= d.uiLowLmtPrice) return kCtpLimitDown;
    return kCtpTrading;
}

}  // namespace

struct MacliMdEngine::Impl {
    CCliMktDataApi* api{nullptr};
    MacliMdEngine* owner{nullptr};
    std::vector<std::string> pending;
};

class MacliMdSpi : public CCliMktDataSpi {
public:
    explicit MacliMdSpi(MacliMdEngine::Impl* impl) : impl_(impl) {}
    int OnConnected() override;
    int OnDisconnected(int reason, const char* err) override;
    int OnRspStkUserLogin(CFirstSetField* first, CRspStkUserLoginField* rsp, LONGLONG id, int num, int idx) override;
    int OnRtnSubMktData(CRspSubTopicField* rsp) override;
    int OnRtnUnsubMktData(CRspUnsubTopicField* rsp) override;
    int OnRtnMktData(ST_MKT_DATA* d) override;

private:
    MacliMdEngine::Impl* impl_;
};

int MacliMdSpi::OnConnected() {
    MacliMdEngine* md = impl_->owner;
    CReqStkUserLoginField login{};
    std::snprintf(login.szAcctType, sizeof login.szAcctType, "Z");
    std::snprintf(login.szAcctId, sizeof login.szAcctId, "%s", md->cfg_.account.c_str());
    std::snprintf(login.szAuthData, sizeof login.szAuthData, "%s", md->cfg_.auth_data.c_str());
    login.chUseScope = '0';
    login.chAuthType = '0';
    const int rc = impl_->api->ReqStkUserLogin(&login, 1);
    if (md->log_) md->log_->log(2, "[macli-md] connected login rc=", rc);
    return 0;
}

int MacliMdSpi::OnDisconnected(int reason, const char*) {
    MacliMdEngine* md = impl_->owner;
    md->logged_in_.store(false, std::memory_order_release);
    if (md->log_) md->log_->log(1, "[macli-md] disconnected reason=", reason);
    return 0;
}

int MacliMdSpi::OnRspStkUserLogin(CFirstSetField* first, CRspStkUserLoginField*, LONGLONG, int, int) {
    MacliMdEngine* md = impl_->owner;
    if (!first || first->iMsgCode != 0) {
        md->failed_.store(true, std::memory_order_release);
        if (md->log_) md->log_->log(0, "[macli-md] login failed code=", first ? first->iMsgCode : -1);
        return -1;
    }
    md->logged_in_.store(true, std::memory_order_release);
    if (md->log_) md->log_->log(2, "[macli-md] login ok");
    // 登录后补发启动订阅。
    for (std::size_t i = 0; i < impl_->pending.size(); ++i) md->request_subscribe(impl_->pending[i].c_str());
    impl_->pending.clear();
    return 0;
}

int MacliMdSpi::OnRtnSubMktData(CRspSubTopicField* rsp) {
    MacliMdEngine* md = impl_->owner;
    if (rsp && md->log_) md->log_->log(3, "[macli-md] subscribed topic=", rsp->szTopic);
    return 0;
}

int MacliMdSpi::OnRtnUnsubMktData(CRspUnsubTopicField* rsp) {
    MacliMdEngine* md = impl_->owner;
    if (rsp && md->log_) md->log_->log(3, "[macli-md] unsubscribed topic=", rsp->szTopic);
    return 0;
}

int MacliMdSpi::OnRtnMktData(ST_MKT_DATA* d) {
    impl_->owner->ingest(d);
    return 0;
}

void MacliMdEngine::ingest(const void* data) {
    const auto* d = static_cast<const ST_MKT_DATA*>(data);
    if (!d) return;
    const uint32_t name = inst_.find(d->szTrdCode);
    if (name == 0) return;

    CtpSnap s{};
    s.name = name;
    s.local_us = now_us();
    s.exch_us = ma_time_us(d->llMktDataTime);
    s.status = market_status(*d);
    s.last_px = static_cast<int64_t>(d->uiCurPrice);
    s.last_qty = d->llMatchedVol;
    s.volume = d->llMatchedVol;
    s.turnover = d->llMatchedAmtTot;
    s.pre_close = d->uiPreClosePrice;
    s.open_px = d->uiOpenPrice;
    s.high_px = d->uiHighPrice;
    s.low_px = d->uiLowPrice;
    s.upper_limit = static_cast<int64_t>(d->uiHighLmtPrice);
    s.lower_limit = static_cast<int64_t>(d->uiLowLmtPrice);
    // 来源数组是十档。有价的档按顺序留下，没有的档保持 0。
    static_assert(kBookLevels >= 10, "book holds the source ladder");
    for (int i = 0; i < 10 && i < kBookLevels; ++i) {
        const int64_t bp = static_cast<int64_t>(d->uiBidPrice[i]);
        const int64_t bq = d->llBidVol[i];
        const int64_t ap = static_cast<int64_t>(d->uiAnsPrice[i]);
        const int64_t aq = d->llAnsVol[i];
        if (bp > 0 && bq > 0) s.bid[s.n_bid++] = CtpLevel{bp, bq};
        if (ap > 0 && aq > 0) s.ask[s.n_ask++] = CtpLevel{ap, aq};
    }
    if (s.n_bid > 0 && s.n_ask > 0 && s.bid[0].px >= s.ask[0].px) s.crossed = 1;
    if (CtpDepthBook* b = books_.ensure(name)) {
        CtpBookEvent ev = kCtpBookOk;
        (void)b->apply(s, &ev);
    }

    // 控制台行情：优先展示聚焦品种，其余按编号补齐。
    MarketSnap snap{};
    snap.seq = static_cast<uint64_t>(local_seq_++);
    snap.stamp_us = now_us();
    snap.books = 0;
    const uint32_t focus = focus_.load(std::memory_order_relaxed);
    auto add_book = [&](const CtpDepthBook& b) {
        if (snap.books >= static_cast<uint32_t>(kMarketBooks)) return;
        CtpBookView v{};
        b.copy(v);
        if (v.name == 0) return;
        MarketBook& mb = snap.book[snap.books++];
        mb.name = v.name;
        mb.status = v.status == kCtpTrading ? kMarketTrading
                    : (v.status == kCtpLimitUp ? kMarketLimitUp
                       : (v.status == kCtpLimitDown ? kMarketLimitDown
                          : (v.status == kCtpAuction ? kMarketAuction : kMarketNoQuote)));
        mb.levels = static_cast<uint8_t>(v.n_bid > v.n_ask ? v.n_bid : v.n_ask);
        mb.exch_us = v.exch_us;
        mb.last_px = v.last_px;
        mb.upper_limit = v.upper_limit;
        mb.lower_limit = v.lower_limit;
        for (int i = 0; i < kMarketDepth; ++i) {
            mb.bid[i].px = v.bid[i].px;
            mb.bid[i].qty = v.bid[i].qty;
            mb.ask[i].px = v.ask[i].px;
            mb.ask[i].qty = v.ask[i].qty;
        }
    };
    if (const CtpDepthBook* fb = books_.find(focus)) add_book(*fb);
    for (int i = 0; i < books_.count() && snap.books < static_cast<uint32_t>(kMarketBooks); ++i) {
        const CtpDepthBook& b = books_.at(i);
        if (b.name() == focus) continue;
        add_book(b);
    }
    live_.publish(snap);

    (void)write_ladder([&](LadderNote& note) noexcept {
        note = LadderNote{};
        note.name = name;
        note.exch_us = s.exch_us;
        note.local_us = s.local_us;
        note.last_px = s.last_px;
        note.last_qty = s.last_qty;
        note.volume = d->llMatchedVol;
        note.turnover = d->llMatchedAmtTot;
        note.open_interest = d->llOpenVol;
        note.upper_limit = static_cast<int64_t>(d->uiHighLmtPrice);
        note.lower_limit = static_cast<int64_t>(d->uiLowLmtPrice);
        note.pre_close = static_cast<int64_t>(d->uiPreClosePrice);
        note.open_px = static_cast<int64_t>(d->uiOpenPrice);
        note.high_px = static_cast<int64_t>(d->uiHighPrice);
        note.low_px = static_cast<int64_t>(d->uiLowPrice);
        note.iopv = d->iIopv;
        note.phase = s.status == kCtpAuction ? static_cast<uint8_t>(MarketPhase::Call)
                     : s.status == kCtpNoQuote ? static_cast<uint8_t>(MarketPhase::Halted)
                                               : static_cast<uint8_t>(MarketPhase::Continuous);
        for (int i = 0; i < kLadderRungs; ++i) {
            if (d->uiBidPrice[i] > 0 && d->llBidVol[i] > 0 && note.n_bid < kLadderRungs) {
                note.bid[note.n_bid].px = static_cast<int64_t>(d->uiBidPrice[i]);
                note.bid[note.n_bid].qty = d->llBidVol[i];
                ++note.n_bid;
            }
            if (d->uiAnsPrice[i] > 0 && d->llAnsVol[i] > 0 && note.n_ask < kLadderRungs) {
                note.ask[note.n_ask].px = static_cast<int64_t>(d->uiAnsPrice[i]);
                note.ask[note.n_ask].qty = d->llAnsVol[i];
                ++note.n_ask;
            }
        }
    });

    Quote q{};
    q.name = name;
    q.phase = static_cast<uint8_t>(MarketPhase::Continuous);
    q.exch_us = s.exch_us;
    q.local_us = s.local_us;
    q.bid_px = s.n_bid > 0 ? s.bid[0].px : 0;
    q.ask_px = s.n_ask > 0 ? s.ask[0].px : 0;
    q.bid_qty = s.n_bid > 0 ? s.bid[0].qty : 0;
    q.ask_qty = s.n_ask > 0 ? s.ask[0].qty : 0;
    q.last_px = s.last_px;
    q.last_qty = s.last_qty;
    (void)write_quote(q);
    if (tick_fn_) tick_fn_(tick_user_, name, q, 0);
}

MacliMdEngine::MacliMdEngine(Account acct, MacliCfg cfg) : acct_(std::move(acct)), cfg_(std::move(cfg)) {
    impl_ = new Impl();
    impl_->owner = this;
}

MacliMdEngine::~MacliMdEngine() {
    request_stop();
    delete impl_;
    impl_ = nullptr;
}

bool MacliMdEngine::set_up() {
    if (!MdEngine::set_up()) return false;
    inst_ = InstMap{};
    next_name_ = 1;
    for (std::size_t i = 0; i < acct_.instruments.size() && next_name_ <= static_cast<uint32_t>(InstMap::kMax); ++i) {
        if (inst_.add(acct_.instruments[i].c_str(), next_name_)) ++next_name_;
    }
    if (seats_) {
        for (int i = 0; i < inst_.n; ++i) {
            if (inst_.name[i] != 0) seats_->add(inst_.name[i], inst_.code[i]);
        }
    }
    return true;
}

void MacliMdEngine::pre_run() {
    auto* api = new CCliMktDataApi();
    auto* spi = new MacliMdSpi(impl_);
    impl_->api = api;
    if (api->RegisterSpi(spi) != 0) {
        failed_.store(true, std::memory_order_release);
        return;
    }
    CReqSysField sys{};
    sys.uiTimeout = 10;
    sys.iSsl = -1;
    sys.chDataSet = '1';
    std::snprintf(sys.szSvrAddress, sizeof sys.szSvrAddress, "%s", cfg_.md_ip.c_str());
    sys.nSvrPort = cfg_.md_port;
    if (api->RegisterServer(&sys) != 0) {
        failed_.store(true, std::memory_order_release);
        return;
    }
    (void)api->RegisterAcct(static_cast<char>(cfg_.md_channel), cfg_.mark_info.c_str());
    if (api->Init() != 0) {
        failed_.store(true, std::memory_order_release);
        return;
    }
    for (int i = 0; i < inst_.n; ++i) impl_->pending.push_back(inst_.code[i]);
    if (log_) log_->log(2, "[macli-md] connecting ", cfg_.md_ip.c_str());
}

void MacliMdEngine::request_stop() {
    if (!impl_ || !impl_->api) return;
    impl_->api->Exit();
    delete impl_->api;
    impl_->api = nullptr;
}

void MacliMdEngine::loop_task() {
    (void)now_us();
}

bool MacliMdEngine::subscribe(const char* const* codes, int n) {
    bool ok = true;
    for (int i = 0; i < n; ++i) ok = request_subscribe(codes[i]) && ok;
    return ok;
}

bool MacliMdEngine::unsubscribe(const char* const* codes, int n) {
    bool ok = true;
    for (int i = 0; i < n; ++i) ok = request_unsubscribe(codes[i]) && ok;
    return ok;
}

bool MacliMdEngine::request_subscribe(const char* code) {
    if (!code || !*code) return false;
    uint32_t name = inst_.find(code);
    if (name == 0) {
        if (next_name_ > static_cast<uint32_t>(InstMap::kMax)) return false;
        name = next_name_;
        if (!inst_.add(code, name)) return false;
        ++next_name_;
        if (seats_) seats_->add(name, code);
    }
    if (!logged_in_.load(std::memory_order_acquire) || !impl_->api) {
        impl_->pending.push_back(code);
        return true;
    }
    CReqSubTopicField sub{};
    std::snprintf(sub.szTopic, sizeof sub.szTopic, "%s", cfg_.md_topic.c_str());
    if (cfg_.md_filter.find("%s") != std::string::npos)
        std::snprintf(sub.szFilter, sizeof sub.szFilter, cfg_.md_filter.c_str(), code);
    else if (!cfg_.md_filter.empty())
        std::snprintf(sub.szFilter, sizeof sub.szFilter, "%s", cfg_.md_filter.c_str());
    else
        std::snprintf(sub.szFilter, sizeof sub.szFilter, "%s", code);
    sub.chDataSet = '1';
    return impl_->api->SubMktData(&sub) == 0;
}

bool MacliMdEngine::request_unsubscribe(const char* code) {
    if (!code || !*code) return false;
    const uint32_t name = inst_.find(code);
    if (name == 0) return true;
    if (impl_->api && logged_in_.load(std::memory_order_acquire)) {
        CReqUnsubTopicField un{};
        std::snprintf(un.szTopic, sizeof un.szTopic, "%s", cfg_.md_topic.c_str());
        (void)impl_->api->UnsubMktData(&un);
    }
    inst_.remove(code);
    if (seats_) seats_->remove(name);
    return true;
}

bool MacliMdEngine::request_unsubscribe_name(uint32_t name) {
    if (name == 0) return false;
    char code[32]{};
    if (seats_) {
        const char* c = seats_->find_code(name);
        if (c && *c) std::snprintf(code, sizeof code, "%s", c);
    }
    if (!code[0]) {
        for (int i = 0; i < inst_.n; ++i) {
            if (inst_.name[i] == name) {
                std::snprintf(code, sizeof code, "%s", inst_.code[i]);
                break;
            }
        }
    }
    return code[0] ? request_unsubscribe(code) : false;
}

}  // namespace trading
}  // namespace pitlane
