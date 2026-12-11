#include "td_client.hpp"
#include "exchange.hpp"

#include "pitlane/desk/codec.hpp"
#include "pitlane/order/style_flags.hpp"
#include "pitlane/util/textutil.hpp"
#include "pitlane/util/wirelog.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace pitlane {
namespace {

bool is_accepted(char status) noexcept {
    return status == THOST_FTDC_OST_NoTradeQueueing || status == THOST_FTDC_OST_PartTradedQueueing ||
           status == THOST_FTDC_OST_AllTraded || status == THOST_FTDC_OST_PartTradedNotQueueing ||
           status == THOST_FTDC_OST_NoTradeNotQueueing || status == THOST_FTDC_OST_Canceled;
}

bool is_terminal(char status) noexcept {
    return status == THOST_FTDC_OST_AllTraded || status == THOST_FTDC_OST_Canceled ||
           status == THOST_FTDC_OST_PartTradedNotQueueing || status == THOST_FTDC_OST_NoTradeNotQueueing;
}

bool is_working(char status) noexcept {
    return status == THOST_FTDC_OST_NoTradeQueueing || status == THOST_FTDC_OST_PartTradedQueueing;
}

// The counter admits one query per second; leave a margin so back-to-back
// recovery steps are never rejected as rate limited.
constexpr int64_t kQryGapUs = 1050000;
constexpr int64_t kQryAwaitUs = 5000000;

// CTP: 当前交易日的结算单尚未确认，补一次确认后后续委托即可正常。
constexpr int kErrSettlementUnconfirmed = 90;

[[maybe_unused]] uint64_t to_ns(const CycleScale* scale, uint64_t cycles) noexcept {
    if (!scale) return 0;
    uint64_t ns = 0;
    if (!scale_ns(*scale, cycles, ns)) return 0;
    return ns;
}

// Hot-path field copies: snprintf("%s"/"%d") spends most of its time parsing
// the format on every order; the destination is already zero-initialised.
void put_text(char* dst, std::size_t cap, const char* src) noexcept {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = 0;
        return;
    }
    std::size_t n = std::strlen(src);
    if (n >= cap) n = cap - 1;
    std::memcpy(dst, src, n);
    dst[n] = 0;
}

void put_int(char* dst, std::size_t cap, int v) noexcept {
    if (!dst || cap == 0) return;
    char tmp[16];
    int n = 0;
    unsigned u;
    if (v < 0) u = static_cast<unsigned>(-(v + 1)) + 1u;
    else u = static_cast<unsigned>(v);
    do {
        tmp[n++] = static_cast<char>('0' + (u % 10u));
        u /= 10u;
    } while (u != 0 && n < 15);
    std::size_t o = 0;
    if (v < 0 && o + 1 < cap) dst[o++] = '-';
    while (n > 0 && o + 1 < cap) dst[o++] = tmp[--n];
    dst[o] = 0;
}

void say_i(WireLog* log, int level, const char* text, int v) noexcept {
    if (log) log->log(level, lit(text), v);
}

void say_err(WireLog* log, const char* what, int id, const char* gbk) noexcept {
    char utf[320];
    utf[0] = 0;
    if (gbk && gbk[0] && !gbk_to_utf8(gbk, std::strlen(gbk), utf, sizeof utf)) std::snprintf(utf, sizeof utf, "%s", gbk);
    if (log) log->log(0, lit("[td] "), what, lit(" id="), id, lit(" "), utf);
}

int64_t wall_us() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
}

// Ledger rows carry whole yuan and 1e-4 prices, as ledger_view.hpp defines.
int64_t yuan(double v) noexcept { return static_cast<int64_t>(v + (v < 0 ? -0.5 : 0.5)); }

int64_t price4(double v) noexcept {
    return static_cast<int64_t>(v * 10000.0 + (v < 0 ? -0.5 : 0.5));
}

// Console class for a counter product class. The CTP values are single chars.
uint8_t map_product_class(char pc) noexcept {
    switch (pc) {
        case THOST_FTDC_PC_Futures: return kCatFuture;
        case THOST_FTDC_PC_Options:
        case THOST_FTDC_PC_SpotOption: return kCatOption;
        case THOST_FTDC_PC_Spot: return kCatSpot;
#ifdef THOST_FTDC_PC_TAS
        case THOST_FTDC_PC_TAS: return kCatFuture;
#endif
        default: return kCatOther;
    }
}

void copy_text(char* dst, std::size_t cap, const char* src) noexcept {
    if (!dst || cap == 0) return;
    std::size_t i = 0;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

// Instrument names arrive GBK-encoded. The catalog stores UTF-8 so the console
// can match and display them directly; an empty or invalid name falls back to
// the raw bytes, which is still usable for ASCII codes.
void catalog_text(char* dst, std::size_t cap, const char* src) noexcept {
    if (!dst || cap == 0) return;
    dst[0] = 0;
    if (!src || !src[0]) return;
    char utf[160];
    copy_text(dst, cap, gbk_to_utf8(src, std::strlen(src), utf, sizeof utf) ? utf : src);
}

// Speculation is the fallback for an unset or unknown flag, matching the old
// hard-coded behaviour.
TThostFtdcHedgeFlagType map_hedge(uint8_t v) noexcept {
    switch (static_cast<Hedge>(v)) {
        case Hedge::Arbitrage: return THOST_FTDC_HF_Arbitrage;
        // CTP has no covered-write flag, so a covered order books as a hedge.
        case Hedge::Hedge:
        case Hedge::Covered: return THOST_FTDC_HF_Hedge;
        default: return THOST_FTDC_HF_Speculation;
    }
}

} // namespace

CtpTdClient::CtpTdClient(Account acct, trading::CtpCfg cfg) : acct_(std::move(acct)), cfg_(std::move(cfg)) {}

CtpTdClient::~CtpTdClient() { stop(); }

bool CtpTdClient::start() {
    // Every start opens a new counter session. Block orders and reconcile
    // again before the book is trusted, even when this process restarted a
    // gateway it had already recovered once.
    recovered_.store(false, std::memory_order_release);
    rec_failed_.store(false, std::memory_order_release);
    rec_phase_.store(kRecIdle);
    rec_fail_count_ = 0;
    rec_escalated_ = false;
    ledger_seen_ = 0;
    // A catalog already published by an earlier gateway stays valid (contracts
    // do not change intraday), so a supervisor restart does not re-query.
    if (catalog_) {
        if (catalog_->ready()) {
            cat_state_ = 2;
        } else {
            cat_state_ = 0;
            cat_retry_ = 0;
            cat_retry_at_us_ = 0;
            cat_row_us_ = 0;
            cat_open_ = 0;
        }
    }
    if (!index_.is_open()) {
        std::snprintf(index_path_, sizeof index_path_, "%s/orders.idx", acct_.work_dir.c_str());
        if (!index_.open(index_path_, true)) {
            // Without the durable map a later restart cannot identify its own
            // working orders. Refuse new orders rather than trade blind; the
            // console and log show every intent as denied until this is fixed.
            index_broken_.store(true, std::memory_order_release);
            if (log_) log_->log(0, lit("[td] live order index open failed "), index_path_);
            rec_cancel_orphans_ = false;
        }
    }
    api_ = CThostFtdcTraderApi::CreateFtdcTraderApi(acct_.flow_td_dir.c_str());
    if (!api_) return false;
    api_->RegisterSpi(this);
    api_->SubscribePrivateTopic(THOST_TERT_QUICK);
    api_->SubscribePublicTopic(THOST_TERT_QUICK);
    char front[160];
    std::snprintf(front, sizeof front, "%s", cfg_.td_front.c_str());
    api_->RegisterFront(front);
    api_->Init();
    if (log_) log_->log(2, lit("[td] connecting "), cfg_.td_front.c_str(), lit(" api="), CThostFtdcTraderApi::GetApiVersion());
    return true;
}

void CtpTdClient::stop() {
    if (!api_) return;
    api_->RegisterSpi(nullptr);
    api_->Release();
    api_ = nullptr;
    ready_.store(false, std::memory_order_release);
    recovered_.store(false, std::memory_order_release);
    rec_phase_.store(kRecIdle);
    ledger_seen_ = 0;
    for (int i = 0; i < kExecLive; ++i) exec_slot_[i] = ExecSlot{};
    if (cat_open_ && catalog_) {
        catalog_->abort();
        cat_open_ = 0;
    }
    if (cat_state_ == 1) cat_state_ = 0;
}

void CtpTdClient::bind_inst(const InstMap& map) noexcept {
    name_n_ = map.n < InstMap::kMax ? map.n : InstMap::kMax;
    for (int i = 0; i < name_n_; ++i) {
        name_id_[i] = map.name[i];
        std::memcpy(name_code_[i], map.code[i], 32);
    }
    load_adapter_session_overrides(phase_cache_, acct_.work_dir.c_str());
}

void CtpTdClient::note_t0(uint64_t tag, uint64_t t0_cycles, int64_t t0_us, uint64_t local_ns) noexcept {
    for (int i = 0; i < kLive; ++i) {
        if (t0_used_[i]) continue;
        t0_used_[i] = 1;
        t0_slot_[i].tag = tag;
        t0_slot_[i].t0_cycles = t0_cycles;
        t0_slot_[i].t0_us = t0_us;
        t0_slot_[i].local_ns = local_ns;
        return;
    }
}

int CtpTdClient::find_t0(uint64_t tag) const noexcept {
    for (int i = 0; i < kLive; ++i) {
        if (t0_used_[i] && t0_slot_[i].tag == tag) return i;
    }
    return -1;
}

int CtpTdClient::find_live(int ref, int front, int session) const noexcept {
    int fallback = -1;
    for (int i = 0; i < kLive; ++i) {
        if (!live_used_[i] || live_ref_[i] != ref) continue;
        const LiveOrder& lo = live_slot_[i];
        const bool fm = front < 0 || lo.front_id == 0 || lo.front_id == front;
        const bool sm = session < 0 || lo.session_id == 0 || lo.session_id == session;
        if (fm && sm) return i;
        if (fallback < 0) fallback = i;
    }
    return fallback;
}

bool CtpTdClient::find_tag(int ref, uint64_t& tag, uint32_t& name, int front, int session) const noexcept {
    const int i = find_live(ref, front, session);
    if (i >= 0) {
        tag = live_slot_[i].tag;
        name = live_slot_[i].name;
        return true;
    }
    for (int k = 0; k < kRecent; ++k) {
        if (recent_[k].ref != ref) continue;
        if (front >= 0 && recent_[k].front != 0 && recent_[k].front != front) continue;
        if (session >= 0 && recent_[k].session != 0 && recent_[k].session != session) continue;
        tag = recent_[k].tag;
        name = recent_[k].name;
        return true;
    }
    return false;
}

void CtpTdClient::finish_ref(int ref) noexcept {
    const int i = find_live(ref);
    if (i >= 0) live_used_[i] = 0;
}

int CtpTdClient::find_exec(int ref, int front, int session) const noexcept {
    int fallback = -1;
    for (int i = 0; i < kExecLive; ++i) {
        if (!exec_slot_[i].used || exec_slot_[i].ref != ref) continue;
        const ExecSlot& s = exec_slot_[i];
        const bool fm = front < 0 || s.front == 0 || s.front == front;
        const bool sm = session < 0 || s.session == 0 || s.session == session;
        if (fm && sm) return i;
        if (fallback < 0) fallback = i;
    }
    return fallback;
}

void CtpTdClient::emit_exec(const ExecSlot& s, uint8_t phase, int code, const char* msg) noexcept {
    if (log_) {
        log_->log(phase == static_cast<uint8_t>(kExecRejected) ? 1 : 2, lit("[td] exec "),
                  s.note.kind == 2 ? "abandon " : "exercise ", lit("name="), static_cast<int>(s.note.name),
                  lit(" ref="), s.ref, lit(" phase="), static_cast<int>(phase), lit(" code="), code, lit(" "),
                  msg ? msg : "");
    }
    if (exec_fn_) exec_fn_(exec_user_, s.note, phase, code, msg ? msg : "", wall_us());
}

bool CtpTdClient::ok_rsp(CThostFtdcRspInfoField* info, const char* what) {
    if (!info || info->ErrorID == 0) return true;
    say_err(log_, what, info->ErrorID, info->ErrorMsg);
    if (!ready_.load(std::memory_order_acquire)) failed_.store(true, std::memory_order_release);
    return false;
}

void CtpTdClient::OnFrontConnected() {
    CThostFtdcReqAuthenticateField req{};
    std::snprintf(req.BrokerID, sizeof req.BrokerID, "%s", cfg_.broker_id.c_str());
    std::snprintf(req.UserID, sizeof req.UserID, "%s", cfg_.investor_id.c_str());
    std::snprintf(req.AppID, sizeof req.AppID, "%s", cfg_.app_id.c_str());
    std::snprintf(req.AuthCode, sizeof req.AuthCode, "%s", cfg_.auth_code.c_str());
    const int rc = api_->ReqAuthenticate(&req, ++req_);
    say_i(log_, 2, "[td] connected ReqAuthenticate rc=", rc);
}

void CtpTdClient::OnFrontDisconnected(int nReason) {
    ready_.store(false, std::memory_order_release);
    confirm_slot_.store(-1, std::memory_order_relaxed);
    // The old reply stream died with the connection, so a fresh attempt on the
    // next login is safe and cannot overlap it.
    if (cat_state_ == 1) {
        if (cat_open_ && catalog_) {
            catalog_->abort();
            cat_open_ = 0;
        }
        cat_state_ = 0;
        cat_retry_ = 0;
        cat_row_us_ = 0;
        cat_retry_at_us_ = wall_us() + 5000000;
    }
    say_i(log_, 1, "[td] disconnected reason=", nReason);
}

void CtpTdClient::login() noexcept {
    CThostFtdcReqUserLoginField req{};
    std::snprintf(req.BrokerID, sizeof req.BrokerID, "%s", cfg_.broker_id.c_str());
    std::snprintf(req.UserID, sizeof req.UserID, "%s", cfg_.investor_id.c_str());
    std::snprintf(req.Password, sizeof req.Password, "%s", cfg_.password.c_str());
    const int rc = api_->ReqUserLogin(&req, ++req_);
    say_i(log_, 2, "[td] ReqUserLogin rc=", rc);
}

void CtpTdClient::rotate_password() noexcept {
    CThostFtdcUserPasswordUpdateField req{};
    std::snprintf(req.BrokerID, sizeof req.BrokerID, "%s", cfg_.broker_id.c_str());
    std::snprintf(req.UserID, sizeof req.UserID, "%s", cfg_.investor_id.c_str());
    std::snprintf(req.OldPassword, sizeof req.OldPassword, "%s", cfg_.password.c_str());
    std::snprintf(req.NewPassword, sizeof req.NewPassword, "%s", cfg_.new_password.c_str());
    const int rc = api_->ReqUserPasswordUpdate(&req, ++req_);
    say_i(log_, 2, "[td] ReqUserPasswordUpdate rc=", rc);
}

void CtpTdClient::OnRspAuthenticate(CThostFtdcRspAuthenticateField*, CThostFtdcRspInfoField* pRspInfo, int, bool) {
    if (!ok_rsp(pRspInfo, "authenticate")) return;
    login();
}

void CtpTdClient::OnRspUserPasswordUpdate(CThostFtdcUserPasswordUpdateField*, CThostFtdcRspInfoField* pRspInfo, int,
                                          bool) {
    if (!ok_rsp(pRspInfo, "password update")) return;
    cfg_.password = cfg_.new_password;
    cfg_.new_password.clear();
    if (log_) log_->log(2, lit("[td] password updated, login again"));
    login();
}

void CtpTdClient::OnRspUserLogin(CThostFtdcRspUserLoginField* pRspUserLogin, CThostFtdcRspInfoField* pRspInfo, int,
                                 bool) {
    if (pRspInfo && pRspInfo->ErrorID == 141 && !cfg_.new_password.empty() && !pw_tried_) {
        pw_tried_ = 1;
        say_err(log_, "login", pRspInfo->ErrorID, pRspInfo->ErrorMsg);
        if (log_) log_->log(1, lit("[td] password expired, rotating"));
        rotate_password();
        return;
    }
    if (!ok_rsp(pRspInfo, "login")) return;
    if (pRspUserLogin) {
        front_id_ = pRspUserLogin->FrontID;
        session_id_ = pRspUserLogin->SessionID;
        max_ref_.store(std::atoi(pRspUserLogin->MaxOrderRef), std::memory_order_relaxed);
        const int32_t day = parse_day(pRspUserLogin->TradingDay);
        if (day > 0) {
            trading_day_ = day;
            if (index_.is_open()) index_.roll(day);
        }
        if (log_)
            log_->log(2, lit("[td] login ok day="), pRspUserLogin->TradingDay, lit(" front="), front_id_, lit(" session="),
                      session_id_);
    }
    send_confirm();
}

void CtpTdClient::send_confirm() noexcept {
    if (!api_) return;
    CThostFtdcSettlementInfoConfirmField req{};
    std::snprintf(req.BrokerID, sizeof req.BrokerID, "%s", cfg_.broker_id.c_str());
    std::snprintf(req.InvestorID, sizeof req.InvestorID, "%s", cfg_.investor_id.c_str());
    const int rc = api_->ReqSettlementInfoConfirm(&req, ++req_);
    say_i(log_, 2, "[td] ReqSettlementInfoConfirm rc=", rc);
    // 记下当前开盘窗口，周期检查不会在同一窗口内重复发送。
    const int64_t now = wall_us();
    const time_t sec = static_cast<time_t>(now / 1000000);
    struct tm tm{};
    localtime_r(&sec, &tm);
    const int sod = tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec;
    if (sod >= 20 * 3600 && sod < 21 * 3600) {
        confirm_slot_.store(tm.tm_yday * 2, std::memory_order_relaxed);
    } else if (sod >= 8 * 3600 && sod < 9 * 3600) {
        confirm_slot_.store(tm.tm_yday * 2 + 1, std::memory_order_relaxed);
    }
}

void CtpTdClient::maybe_confirm_session(int64_t now_us) noexcept {
    // CTP 每个交易日都要确认结算单。通常前置在结算期断开、重连登录会再确认；
    // 若连接一直保持，就在夜盘/日盘开盘前补一次，避免新交易日首单被拒。
    if (!api_ || !ready()) return;
    const time_t sec = static_cast<time_t>(now_us / 1000000);
    struct tm tm{};
    localtime_r(&sec, &tm);
    const int sod = tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec;
    int slot = -1;
    if (sod >= 20 * 3600 && sod < 21 * 3600) {
        slot = tm.tm_yday * 2;
    } else if (sod >= 8 * 3600 && sod < 9 * 3600) {
        slot = tm.tm_yday * 2 + 1;
    }
    if (slot < 0 || slot == confirm_slot_.load(std::memory_order_relaxed)) return;
    send_confirm();
}

void CtpTdClient::OnRspSettlementInfoConfirm(CThostFtdcSettlementInfoConfirmField*, CThostFtdcRspInfoField* pRspInfo,
                                             int, bool) {
    if (!ok_rsp(pRspInfo, "settlement")) return;
    ready_.store(true, std::memory_order_release);
    if (log_) log_->log(2, lit("[td] ready for orders"));
    // One reconcile per process lifetime. A reconnect after a clean recovery
    // keeps trading enabled; a failed recovery is retried on the next login.
    if (!recovered_.load(std::memory_order_acquire)) {
        if (rec_failed_.load(std::memory_order_acquire) || rec_phase_.load() == kRecIdle) {
            rec_failed_.store(false, std::memory_order_release);
            rec_phase_.store(kRecIdle);
            begin_recovery();
        }
    }
}

void CtpTdClient::OnRspOrderInsert(CThostFtdcInputOrderField* pInputOrder, CThostFtdcRspInfoField* pRspInfo, int,
                                   bool) {
    if (!ok_rsp(pRspInfo, "RspOrderInsert") && pInputOrder) {
        const int ref = std::atoi(pInputOrder->OrderRef);
        const int i = find_live(ref);
        if (i >= 0 && reject_fn_) reject_fn_(reject_user_, live_slot_[i].tag, pRspInfo->ErrorID, wall_us());
        if (i >= 0)
            index_mark(live_slot_[i].tag, static_cast<uint8_t>(trading_recovery::RecState::Terminal), 0, 0, wall_us());
        if (pRspInfo && pRspInfo->ErrorID == kErrSettlementUnconfirmed) send_confirm();
        finish_ref(ref);
    }
}

void CtpTdClient::OnErrRtnOrderInsert(CThostFtdcInputOrderField* pInputOrder, CThostFtdcRspInfoField* pRspInfo) {
    ok_rsp(pRspInfo, "ErrRtnOrderInsert");
    if (pInputOrder) {
        const int ref = std::atoi(pInputOrder->OrderRef);
        const int i = find_live(ref);
        if (i >= 0 && reject_fn_)
            reject_fn_(reject_user_, live_slot_[i].tag, pRspInfo ? pRspInfo->ErrorID : 0, wall_us());
        if (i >= 0)
            index_mark(live_slot_[i].tag, static_cast<uint8_t>(trading_recovery::RecState::Terminal), 0, 0, wall_us());
        if (pRspInfo && pRspInfo->ErrorID == kErrSettlementUnconfirmed) send_confirm();
        finish_ref(ref);
    }
}

void CtpTdClient::OnRspOrderAction(CThostFtdcInputOrderActionField* pInputOrderAction, CThostFtdcRspInfoField* pRspInfo,
                                   int, bool) {
    if (pRspInfo && pRspInfo->ErrorID != 0) {
        say_err(log_, "RspOrderAction", pRspInfo->ErrorID, pRspInfo->ErrorMsg);
        return;
    }
    if (pInputOrderAction && log_) log_->log(2, lit("[td] cancel accepted ref="), pInputOrderAction->OrderRef);
}

void CtpTdClient::OnErrRtnOrderAction(CThostFtdcOrderActionField* pOrderAction, CThostFtdcRspInfoField* pRspInfo) {
    if (!pRspInfo || pRspInfo->ErrorID == 0) return;
    say_err(log_, "ErrRtnOrderAction", pRspInfo->ErrorID, pRspInfo->ErrorMsg);
    if (pOrderAction)
        log_->log(3, lit("[td] cancel failed ref="), pOrderAction->OrderRef, lit(" err="), pRspInfo->ErrorID);
}

void CtpTdClient::OnRtnOrder(CThostFtdcOrderField* pOrder) {
    if (!pOrder) return;
    const int32_t day = parse_day(pOrder->TradingDay);
    if (day > 0 && day != trading_day_) {
        trading_day_ = day;
        if (index_.is_open()) index_.roll(day);
    }
    const int ref = std::atoi(pOrder->OrderRef);
    const int li = find_live(ref, pOrder->FrontID, pOrder->SessionID);
    if (li >= 0) {
        // ExchangeID + OrderSysID are the venue handle a cancel needs.
        std::snprintf(live_slot_[li].exchange, sizeof live_slot_[li].exchange, "%s", pOrder->ExchangeID);
        std::snprintf(live_slot_[li].sys_id, sizeof live_slot_[li].sys_id, "%s", pOrder->OrderSysID);
        // Keep the durable row in step with the counter handle. Filled stays
        // trade-observed: the order row already includes every trade, so
        // copying it here would count a late trade twice.
        trading_recovery::LiveOrderRec row{};
        const int rr = live_slot_[li].rec_row;
        // The row may have been recycled to a newer order; only trust the row
        // address while it still carries this tag.
        bool have = rr >= 0 && index_.get_at(rr, row) && row.tag == live_slot_[li].tag;
        if (!have) {
            row = trading_recovery::LiveOrderRec{};
            have = index_.get(live_slot_[li].tag, row);
        }
        if (have) {
            if (is_working(pOrder->OrderStatus)) row.state = static_cast<uint8_t>(trading_recovery::RecState::Working);
            else if (is_terminal(pOrder->OrderStatus)) row.state = static_cast<uint8_t>(trading_recovery::RecState::Terminal);
            if (pOrder->LimitPrice > 0.0) row.px = static_cast<int64_t>(pOrder->LimitPrice * 10000.0 + 0.5);
            std::snprintf(row.exchange, sizeof row.exchange, "%s", pOrder->ExchangeID);
            std::snprintf(row.sys_id, sizeof row.sys_id, "%s", pOrder->OrderSysID);
            row.updated_us = wall_us();
            if (rr >= 0 && row.tag == live_slot_[li].tag) (void)index_.put_at(rr, row);
            else (void)index_.put(row);
        }
    }
    if (is_accepted(pOrder->OrderStatus)) {
        const int i = find_live(ref);
        if (i >= 0 && live_slot_[i].t0_cycles != 0) {
            LiveOrder lo = live_slot_[i];
            live_slot_[i].t0_cycles = 0;
            timespec ts{};
            clock_gettime(CLOCK_REALTIME, &ts);
            const int64_t now_us = static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
            uint64_t rt = 0;
#ifdef PITLANE_LATENCY_PROBES
            uint64_t t1 = 0;
            (void)cycles_ordered(t1);
            rt = to_ns(scale_, t1 > lo.t0_cycles ? t1 - lo.t0_cycles : 0);
            // t0_cycles == 1 is only a placeholder when the clock read failed.
            if (rt != 0 && lo.t0_cycles > 1) {
                hops_.note(kHopAck, rt);
                hops_.note_total(rt);
            }
#endif
            if (eng_ && eng_->desk()) {
                Report r{};
                r.tag = lo.tag;
                r.phase = static_cast<uint8_t>(Phase::Working);
                r.name = lo.name;
                r.stamp_us = now_us;
                r.px = static_cast<int64_t>(pOrder->LimitPrice * 10000.0 + 0.5);
                r.qty = pOrder->VolumeTotalOriginal;
                r.cause = lo.cause;
                (void)eng_->desk()->reports.publish(r, eng_->report_mask);
            }
            if (accept_fn_) accept_fn_(accept_user_, lo, now_us, rt);
        }
    }
    if (is_terminal(pOrder->OrderStatus)) {
        if (log_) {
            // The counter's reject reason lives in StatusMsg (GBK). Without it
            // an exchange-side cancel and an IOC with no fill look identical.
            char why[200];
            why[0] = 0;
            if (pOrder->StatusMsg[0] &&
                !gbk_to_utf8(pOrder->StatusMsg, std::strlen(pOrder->StatusMsg), why, sizeof why))
                std::snprintf(why, sizeof why, "%s", pOrder->StatusMsg);
            log_->log(2, lit("[td] order ref="), ref, lit(" status="), static_cast<int>(pOrder->OrderStatus),
                      lit(" traded="), pOrder->VolumeTraded, lit("/"), pOrder->VolumeTotalOriginal, lit(" "), why);
        }
        const int i = find_live(ref, pOrder->FrontID, pOrder->SessionID);
        if (i >= 0 && done_fn_)
            done_fn_(done_user_, live_slot_[i].tag, pOrder->VolumeTraded, static_cast<int>(pOrder->OrderStatus), wall_us());
        finish_ref(ref);
    }
}

void CtpTdClient::OnRtnTrade(CThostFtdcTradeField* pTrade) {
    if (!pTrade) return;
    if (log_)
        log_->log(2, lit("[td] trade "), pTrade->InstrumentID, lit(" px="), pTrade->Price, lit(" vol="), pTrade->Volume,
                  lit(" dir="), static_cast<int>(pTrade->Direction));
    uint64_t tag = 0;
    uint32_t name = 0;
    const int ref = std::atoi(pTrade->OrderRef);
    const int li = find_live(ref);
    if (li >= 0) {
        tag = live_slot_[li].tag;
        name = live_slot_[li].name;
    } else if (!find_tag(ref, tag, name)) {
        if (log_)
            log_->log(1, lit("[td] trade unresolved ref="), ref, lit(" sys="), pTrade->OrderSysID,
                      lit(" inst="), pTrade->InstrumentID);
        return;
    }
    const int64_t now = wall_us();
    if (log_)
        log_->log(2, lit("[td] trade resolved ref="), ref, lit(" tag="), static_cast<long long>(tag),
                  lit(" trade_fn="), trade_fn_ ? 1 : 0);
    trading_recovery::LiveOrderRec row{};
    const int rr = li >= 0 ? live_slot_[li].rec_row : -1;
    bool have = rr >= 0 && index_.get_at(rr, row) && row.tag == tag;
    if (!have) {
        row = trading_recovery::LiveOrderRec{};
        have = index_.get(tag, row);
    }
    if (have) {
        row.filled += pTrade->Volume;
        if (pTrade->Price > 0.0) row.px = static_cast<int64_t>(pTrade->Price * 10000.0 + 0.5);
        row.updated_us = now;
        if (rr >= 0 && row.tag == tag) (void)index_.put_at(rr, row);
        else (void)index_.put(row);
    }
    if (trade_fn_)
        trade_fn_(trade_user_, tag, name, static_cast<int64_t>(pTrade->Price * 10000.0 + 0.5), pTrade->Volume, now);
}

bool CtpTdClient::publish_denied(const Intent& in, Why why, int64_t now_us) noexcept {
    if (!eng_ || !eng_->desk()) return false;
    Report r{};
    r.tag = in.tag;
    r.name = in.name;
    r.px = in.px;
    r.qty = in.qty;
    r.left = in.qty;
    r.stamp_us = now_us;
    r.phase = static_cast<uint8_t>(Phase::Denied);
    r.why = static_cast<uint16_t>(why);
    r.side = in.side;
    r.biz = in.biz;
    return eng_->desk()->reports.publish(r, eng_->report_mask);
}

int CtpTdClient::insert(const Intent& in) {
    if (!api_ || !can_trade()) return -1;
    // Margin trading, collateral transfers, lock/unlock, and split/merge
    // orders have no futures counter message. Refuse them here instead of
    // sending an ordinary buy or sell in their place.
    if (static_cast<Biz>(in.biz) != Biz::Trade) {
        (void)publish_denied(in, Why::Biz, wall_us());
        return -4;
    }
    const char* inst = code_of(in.name);
    if (!inst) return -2;

    LiveOrder t0{};
    const int t0i = find_t0(in.tag);
    if (t0i >= 0) {
        t0 = t0_slot_[t0i];
        t0_used_[t0i] = 0;
    }

    const int ref = max_ref_.fetch_add(1, std::memory_order_relaxed) + 1;
    CThostFtdcInputOrderField req{};
    put_text(req.BrokerID, sizeof req.BrokerID, cfg_.broker_id.c_str());
    put_text(req.InvestorID, sizeof req.InvestorID, cfg_.investor_id.c_str());
    put_text(req.InstrumentID, sizeof req.InstrumentID, inst);
    put_text(req.ExchangeID, sizeof req.ExchangeID, trading::ctp_exchange_of(inst));
    put_int(req.OrderRef, sizeof req.OrderRef, ref);
    req.Direction = (in.side == static_cast<uint8_t>(Side::Sell)) ? THOST_FTDC_D_Sell : THOST_FTDC_D_Buy;
    // Off values are the CTP THOST_FTDC_OF_* digits, so each one forwards as is.
    switch (in.off) {
        case Off::Open: req.CombOffsetFlag[0] = THOST_FTDC_OF_Open; break;
        case Off::Close: req.CombOffsetFlag[0] = THOST_FTDC_OF_Close; break;
        case Off::ForceClose: req.CombOffsetFlag[0] = THOST_FTDC_OF_ForceClose; break;
        case Off::CloseToday: req.CombOffsetFlag[0] = THOST_FTDC_OF_CloseToday; break;
        case Off::CloseYday: req.CombOffsetFlag[0] = THOST_FTDC_OF_CloseYesterday; break;
        case Off::ForceOff: req.CombOffsetFlag[0] = THOST_FTDC_OF_ForceOff; break;
        case Off::LocalForceClose: req.CombOffsetFlag[0] = THOST_FTDC_OF_LocalForceClose; break;
        default: req.CombOffsetFlag[0] = THOST_FTDC_OF_Open; break;
    }
    req.CombHedgeFlag[0] = map_hedge(in.hedge);
    // Call auctions accept only a priced limit order resting for the day; FAK,
    // FOK, market and best-five instructions are refused by the exchanges.
    const int64_t now = wall_us();
    const PhaseKind phase = phase_cache_.phase_for("future", inst, in.name, now);
    if (phase_limit_only(phase) && in.px <= 0) {
        (void)publish_denied(in, Why::Mode, now);
        return -5;  // the adapter already published the denial reason
    }
    const CounterFlags flags = phase_counter_flags(in.style, in.px_mode, phase);
    const bool selling = in.side == static_cast<uint8_t>(Side::Sell);
    switch (flags.px) {
        case CounterPx::Five:
            // Walk the best five levels. A cancel drops the balance and sends
            // no limit. A rest keeps the caller's price for whatever is left.
            req.OrderPriceType = THOST_FTDC_OPT_FiveLevelPrice;
            req.LimitPrice = flags.send_limit && in.px > 0 ? static_cast<double>(in.px) / 10000.0 : 0.0;
            break;
        case CounterPx::Any:
            req.OrderPriceType = THOST_FTDC_OPT_AnyPrice;
            req.LimitPrice = 0.0;
            break;
        case CounterPx::Opp:
            req.OrderPriceType = selling ? THOST_FTDC_OPT_BidPrice1 : THOST_FTDC_OPT_AskPrice1;
            req.LimitPrice = 0.0;
            break;
        case CounterPx::Own:
            req.OrderPriceType = selling ? THOST_FTDC_OPT_AskPrice1 : THOST_FTDC_OPT_BidPrice1;
            req.LimitPrice = 0.0;
            break;
        default:
            req.OrderPriceType = THOST_FTDC_OPT_LimitPrice;
            req.LimitPrice = static_cast<double>(in.px) / 10000.0;
            break;
    }
    req.VolumeTotalOriginal = static_cast<int>(in.qty);
    // Day and five-level-rest stay until the session ends. GTC stays until
    // the caller cancels. All-or-none is filled or killed. Immediate and
    // five-level-cancel trade what is shown and expire the balance.
    switch (flags.time) {
        case CounterTime::Gtc:
            req.TimeCondition = THOST_FTDC_TC_GTC;
            req.VolumeCondition = THOST_FTDC_VC_AV;
            break;
        case CounterTime::Day:
            req.TimeCondition = THOST_FTDC_TC_GFD;
            req.VolumeCondition = THOST_FTDC_VC_AV;
            break;
        case CounterTime::All:
            req.TimeCondition = THOST_FTDC_TC_IOC;
            req.VolumeCondition = THOST_FTDC_VC_CV;
            break;
        default:
            req.TimeCondition = THOST_FTDC_TC_IOC;
            req.VolumeCondition = THOST_FTDC_VC_AV;
            break;
    }
    req.MinVolume = 1;
    req.ContingentCondition = THOST_FTDC_CC_Immediately;
    req.ForceCloseReason = in.force_reason != 0 ? static_cast<char>(in.force_reason)
                                                : THOST_FTDC_FCC_NotForceClose;

    // Register the slot before sending: a fast venue can report the ack or a
    // fill on the callback thread before ReqOrderInsert returns.
    int slot = -1;
    for (int i = 0; i < kLive; ++i) {
        if (!live_used_[i]) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return -3;
    live_used_[slot] = 1;
    live_ref_[slot] = ref;
    live_slot_[slot] = t0;
    live_slot_[slot].tag = in.tag;
    live_slot_[slot].name = in.name;
    live_slot_[slot].acct = in.acct;
    live_slot_[slot].side = in.side;
    live_slot_[slot].off = static_cast<uint8_t>(in.off);
    live_slot_[slot].style = in.style;
    live_slot_[slot].cause = in.force_reason;
    live_slot_[slot].order_ref = ref;
    live_slot_[slot].front_id = front_id_;
    live_slot_[slot].session_id = session_id_;
    live_slot_[slot].qty = in.qty;
    std::memcpy(live_slot_[slot].instrument, inst, 32);

    // Record the mapping before the send: a crash between the request and the
    // first report must still leave the tag recoverable at the next start.
    if (index_put(live_slot_[slot], static_cast<uint8_t>(trading_recovery::RecState::Sent), 0, in.px, now) < 0) {
        live_used_[slot] = 0;
        return -3;
    }

    recent_[recent_pos_] = RecentRef{ref, front_id_, session_id_, in.tag, in.name};
    recent_pos_ = (recent_pos_ + 1) % static_cast<uint32_t>(kRecent);

    const int rc = api_->ReqOrderInsert(&req, ++req_);
    if (rc != 0) {
        // The counter refused the request before it was sent. Keep the reason
        // visible: without it an operator only sees an order that never acks.
        say_i(log_, 1, "[td] ReqOrderInsert refused ref=", ref);
        say_i(log_, 1, "[td] ReqOrderInsert rc=", rc);
        index_mark(in.tag, static_cast<uint8_t>(trading_recovery::RecState::Terminal), 0, in.px, now);
        live_used_[slot] = 0;
        return rc;
    }
#ifdef PITLANE_LATENCY_PROBES
    uint64_t gate = 0;
    (void)cycles_ordered(gate);
    live_slot_[slot].gate_ns = to_ns(scale_, (t0.t0_cycles && gate > t0.t0_cycles) ? gate - t0.t0_cycles : 0);
    if (live_slot_[slot].t0_cycles > 1 && live_slot_[slot].gate_ns != 0)
        hops_.note(kHopWireOut, live_slot_[slot].gate_ns);
#endif
    return 0;
}

void CtpTdClient::OnRspExecOrderInsert(CThostFtdcInputExecOrderField* pInputExecOrder,
                                       CThostFtdcRspInfoField* pRspInfo, int, bool) {
    if (!pInputExecOrder) {
        (void)ok_rsp(pRspInfo, "RspExecOrderInsert");
        return;
    }
    if (!ok_rsp(pRspInfo, "RspExecOrderInsert")) {
        const int ref = std::atoi(pInputExecOrder->ExecOrderRef);
        const int i = find_exec(ref);
        if (i >= 0) {
            char utf[200];
            utf[0] = 0;
            if (pRspInfo && pRspInfo->ErrorMsg[0] &&
                !gbk_to_utf8(pRspInfo->ErrorMsg, std::strlen(pRspInfo->ErrorMsg), utf, sizeof utf))
                std::snprintf(utf, sizeof utf, "%s", pRspInfo->ErrorMsg);
            emit_exec(exec_slot_[i], static_cast<uint8_t>(kExecRejected), pRspInfo ? pRspInfo->ErrorID : -1,
                      utf[0] ? utf : "exec order rejected");
            exec_slot_[i].used = 0;
        }
    }
}

void CtpTdClient::OnErrRtnExecOrderInsert(CThostFtdcInputExecOrderField* pInputExecOrder,
                                          CThostFtdcRspInfoField* pRspInfo) {
    (void)ok_rsp(pRspInfo, "ErrRtnExecOrderInsert");
    if (!pInputExecOrder) return;
    const int ref = std::atoi(pInputExecOrder->ExecOrderRef);
    const int i = find_exec(ref);
    if (i < 0) return;
    char utf[200];
    utf[0] = 0;
    if (pRspInfo && pRspInfo->ErrorMsg[0] &&
        !gbk_to_utf8(pRspInfo->ErrorMsg, std::strlen(pRspInfo->ErrorMsg), utf, sizeof utf))
        std::snprintf(utf, sizeof utf, "%s", pRspInfo->ErrorMsg);
    emit_exec(exec_slot_[i], static_cast<uint8_t>(kExecRejected), pRspInfo ? pRspInfo->ErrorID : -1,
              utf[0] ? utf : "exec order error");
    exec_slot_[i].used = 0;
}

void CtpTdClient::OnRtnExecOrder(CThostFtdcExecOrderField* pExecOrder) {
    if (!pExecOrder) return;
    const int ref = std::atoi(pExecOrder->ExecOrderRef);
    const int i = find_exec(ref, pExecOrder->FrontID, pExecOrder->SessionID);
    if (i < 0) return;
    ExecSlot& s = exec_slot_[i];
    std::snprintf(s.exchange, sizeof s.exchange, "%s", pExecOrder->ExchangeID);
    std::snprintf(s.sys_id, sizeof s.sys_id, "%s", pExecOrder->ExecOrderSysID);
    char utf[200];
    utf[0] = 0;
    if (pExecOrder->StatusMsg[0] && !gbk_to_utf8(pExecOrder->StatusMsg, std::strlen(pExecOrder->StatusMsg), utf,
                                                 sizeof utf))
        std::snprintf(utf, sizeof utf, "%s", pExecOrder->StatusMsg);
    const char submit = pExecOrder->OrderSubmitStatus;
    const char res = pExecOrder->ExecResult;
    if (submit == THOST_FTDC_OSS_InsertRejected) {
        emit_exec(s, static_cast<uint8_t>(kExecRejected),
                  res ? static_cast<int>(static_cast<unsigned char>(res)) : 4,
                  utf[0] ? utf : "exec insert rejected");
        s.used = 0;
        return;
    }
    if (res == THOST_FTDC_OER_OK) {
        emit_exec(s, static_cast<uint8_t>(kExecDone), 0,
                  utf[0] ? utf : (s.note.kind == 2 ? "abandoned" : "exercised"));
        s.used = 0;
        return;
    }
    const bool exec_error = res == THOST_FTDC_OER_Canceled || res == THOST_FTDC_OER_NoPosition ||
                            res == THOST_FTDC_OER_NoDeposit || res == THOST_FTDC_OER_NoParticipant ||
                            res == THOST_FTDC_OER_NoClient || res == THOST_FTDC_OER_NoInstrument ||
                            res == THOST_FTDC_OER_NoRight || res == THOST_FTDC_OER_InvalidVolume ||
                            res == THOST_FTDC_OER_NoEnoughHistoryTrade;
    if (exec_error) {
        emit_exec(s, static_cast<uint8_t>(kExecRejected), static_cast<int>(static_cast<unsigned char>(res)),
                  utf[0] ? utf : (res == THOST_FTDC_OER_Canceled ? "canceled" : "exec failed"));
        s.used = 0;
        return;
    }
    // NoExec ('n'), Unknown ('a') and empty are non-terminal: the request is
    // still in flight at the counter/exchange, so keep the slot alive.
    if (submit == THOST_FTDC_OSS_Accepted)
        emit_exec(s, static_cast<uint8_t>(kExecWorking), 0, utf[0] ? utf : "accepted");
    else
        emit_exec(s, static_cast<uint8_t>(kExecSubmitted), 0, utf[0] ? utf : "submitted");
}

int CtpTdClient::exercise(const ExecNote& note) {
    if (!api_ || !can_trade()) return -1;
    if (note.kind != 1 && note.kind != 2) return -4;
    if (note.name == 0 || note.qty <= 0 || note.qty > 1000000) return -4;
    const char* inst = code_of(note.name);
    if (!inst) return -2;
    int slot = -1;
    for (int i = 0; i < kExecLive; ++i) {
        if (!exec_slot_[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return -3;

    const int ref = max_ref_.fetch_add(1, std::memory_order_relaxed) + 1;
    CThostFtdcInputExecOrderField req{};
    put_text(req.BrokerID, sizeof req.BrokerID, cfg_.broker_id.c_str());
    put_text(req.InvestorID, sizeof req.InvestorID, cfg_.investor_id.c_str());
    put_text(req.UserID, sizeof req.UserID, cfg_.investor_id.c_str());
    put_text(req.InstrumentID, sizeof req.InstrumentID, inst);
    put_text(req.ExchangeID, sizeof req.ExchangeID, trading::ctp_exchange_of(inst));
    put_int(req.ExecOrderRef, sizeof req.ExecOrderRef, ref);
    req.Volume = static_cast<int>(note.qty);
    req.RequestID = ++req_;
    const char* exch = trading::ctp_exchange_of(inst);
    char off = THOST_FTDC_OF_Close;
    if (std::strcmp(exch, "SHFE") == 0 || std::strcmp(exch, "INE") == 0) {
        // SHFE/INE interpret plain Close as yesterday's position. Pick the
        // explicit leg from the latest counter position snapshot so a long
        // bought today can be exercised today as well.
        int64_t today = 0;
        int64_t yday = 0;
        if (read_exec_position(note.name, today, yday)) {
            if (today >= note.qty) off = THOST_FTDC_OF_CloseToday;
            else if (yday >= note.qty) off = THOST_FTDC_OF_CloseYesterday;
            else if (today > 0) off = THOST_FTDC_OF_CloseToday;
            else off = THOST_FTDC_OF_CloseYesterday;
        } else {
            off = THOST_FTDC_OF_CloseToday;
        }
    }
    req.OffsetFlag = off;
    req.HedgeFlag = map_hedge(note.hedge);
    req.ActionType = note.kind == 2 ? THOST_FTDC_ACTP_Abandon : THOST_FTDC_ACTP_Exec;
    // Exercise/abandon is submitted by the long holder. CTP rejects the
    // request ("报单字段有误") when PosiDirection is Net, and the deprecated
    // ReservePositionFlag must still carry a valid enum value.
    req.PosiDirection = THOST_FTDC_PD_Long;
    req.ReservePositionFlag = THOST_FTDC_EOPF_Reserve;
    req.CloseFlag = THOST_FTDC_EOCF_NotToClose;

    ExecSlot& es = exec_slot_[slot];
    es = ExecSlot{};
    es.used = 1;
    es.ref = ref;
    es.front = front_id_;
    es.session = session_id_;
    es.note = note;
    if (es.note.acct == 0) es.note.acct = static_cast<uint32_t>(cfg_.acct > 0 ? cfg_.acct : 1);
    copy_text(es.inst, sizeof es.inst, inst);
    copy_text(es.exchange, sizeof es.exchange, trading::ctp_exchange_of(inst));

    const int rc = api_->ReqExecOrderInsert(&req, req.RequestID);
    if (rc != 0) {
        say_i(log_, 1, "[td] ReqExecOrderInsert refused ref=", ref);
        say_i(log_, 1, "[td] ReqExecOrderInsert rc=", rc);
        es.used = 0;
        return rc;
    }
    emit_exec(es, static_cast<uint8_t>(kExecSubmitted), 0, "submitted");
    return 0;
}

int CtpTdClient::cancel(uint64_t tag, uint32_t) {
    if (!api_ || !ready()) {
        if (log_) log_->log(1, lit("[td] cancel refused: front not ready"));
        return -1;
    }
    int slot = -1;
    for (int i = 0; i < kLive; ++i) {
        if (live_used_[i] && live_slot_[i].tag == tag) {
            slot = i;
            break;
        }
    }
    int ref = slot >= 0 ? live_ref_[slot] : 0;
    if (ref == 0) {
        for (int k = 0; k < kRecent; ++k) {
            if (recent_[k].ref != 0 && recent_[k].tag == tag) {
                ref = recent_[k].ref;
                break;
            }
        }
    }
    // A restarted gateway adopts working orders from orders.idx. Keep the
    // counter handle lookup before the early refusal, otherwise such an order
    // cannot be withdrawn even though its front/session/ref are on disk.
    trading_recovery::LiveOrderRec row{};
    const bool have_row = ref == 0 && index_.is_open() && index_.get(tag, row) && row.order_ref != 0;
    if (ref == 0 && have_row) ref = row.order_ref;
    if (ref == 0) {
        if (log_) log_->log(1, lit("[td] cancel refused: no counter handle"));
        return -2;
    }

    CThostFtdcInputOrderActionField req{};
    put_text(req.BrokerID, sizeof req.BrokerID, cfg_.broker_id.c_str());
    put_text(req.InvestorID, sizeof req.InvestorID, cfg_.investor_id.c_str());
    put_text(req.UserID, sizeof req.UserID, cfg_.investor_id.c_str());
    put_int(req.OrderRef, sizeof req.OrderRef, ref);
    req.FrontID = front_id_;
    req.SessionID = session_id_;
    req.ActionFlag = THOST_FTDC_AF_Delete;
    if (slot >= 0) {
        // An adopted order belongs to the session that placed it, not to this
        // one; the counter needs the original front/session pair to withdraw it.
        if (live_slot_[slot].front_id != 0) req.FrontID = live_slot_[slot].front_id;
        if (live_slot_[slot].session_id != 0) req.SessionID = live_slot_[slot].session_id;
        put_text(req.InstrumentID, sizeof req.InstrumentID, live_slot_[slot].instrument);
        put_text(req.ExchangeID, sizeof req.ExchangeID, live_slot_[slot].exchange);
        put_text(req.OrderSysID, sizeof req.OrderSysID, live_slot_[slot].sys_id);
    } else if (have_row) {
        if (row.front_id != 0) req.FrontID = row.front_id;
        if (row.session_id != 0) req.SessionID = row.session_id;
        put_text(req.InstrumentID, sizeof req.InstrumentID, row.instrument);
        put_text(req.ExchangeID, sizeof req.ExchangeID, row.exchange);
        put_text(req.OrderSysID, sizeof req.OrderSysID, row.sys_id);
    }
    const int rc = api_->ReqOrderAction(&req, ++req_);
    say_i(log_, 2, "[td] ReqOrderAction rc=", rc);
    return rc;
}

int CtpTdClient::qry_find(int id) const noexcept {
    for (int i = 0; i < kQry; ++i) {
        if (qry_[i].id == id) return i;
    }
    return -1;
}

int CtpTdClient::qry_open(uint8_t kind, const QueryNote& note) noexcept {
    int slot = -1;
    for (int i = 0; i < kQry; ++i) {
        if (qry_[i].id == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return -2;
    const int id = ++req_;
    qry_[slot] = PendQry{id, kind, note.acct, note.req, 0, wall_us()};
    return id;
}

void CtpTdClient::qry_expire(int64_t now_us) noexcept {
    // Ledger polls are best effort. A front that accepts a query and never
    // answers would keep that slot busy forever; recycle it so the next poll
    // can try again (and so recovery queries still find a free slot later).
    static constexpr int64_t kLedgerQryTtlUs = 5000000;
    for (int i = 0; i < kQry; ++i) {
        PendQry& q = qry_[i];
        if (q.id == 0 || (q.kind != 3 && q.kind != 4)) continue;
        if (now_us - q.opened_us < kLedgerQryTtlUs) continue;
        if (q.kind == 3)
            reset_ledger(ledger_assets_);
        else
            reset_ledger(ledger_positions_);
        q = PendQry{};
    }
}

void CtpTdClient::qry_reply(int id, int64_t value) noexcept {
    const int i = qry_find(id);
    if (i < 0) return;
    if (eng_) {
        if (qry_[i].kind == 2)
            (void)eng_->write_asset_rsp(qry_[i].acct, value, qry_[i].req);
        else
            (void)eng_->write_position_rsp(qry_[i].acct, value, qry_[i].req);
    }
    qry_[i] = PendQry{};
}

uint32_t CtpTdClient::name_of(const char* code) const noexcept {
    if (!code) return 0;
    if (seats_) {
        const uint32_t id = seats_->find_name(code);
        if (id != 0) return id;
    }
    for (int i = 0; i < name_n_; ++i) {
        if (std::strcmp(name_code_[i], code) == 0) return name_id_[i];
    }
    return 0;
}

const char* CtpTdClient::code_of(uint32_t name) const noexcept {
    if (seats_) {
        const char* c = seats_->find_code(name);
        if (c && c[0]) return c;
    }
    for (int i = 0; i < name_n_; ++i) {
        if (name_id_[i] == name) return name_code_[i];
    }
    return nullptr;
}

void CtpTdClient::add_ledger_asset(const CThostFtdcTradingAccountField& r, int64_t stamp_us) noexcept {
    if (ledger_assets_.asset_n >= 8) return;
    LedgerAsset& a = ledger_assets_.assets[ledger_assets_.asset_n++];
    a = LedgerAsset{};
    a.tier = static_cast<uint8_t>(LedgerTier::Trader);
    a.acct = ledger_acct_;
    a.initial_equity = yuan(r.PreBalance);
    a.static_equity = yuan(r.PreBalance);
    a.dynamic_equity = yuan(r.Balance);
    a.total_cash = yuan(r.Balance);
    a.available_cash = yuan(r.Available);
    a.margin = yuan(r.CurrMargin);
    a.frozen_cash = yuan(r.FrozenCash);
    a.frozen_margin = yuan(r.FrozenMargin);
    a.accumulated_fee = yuan(r.Commission);
    a.intraday_fee = yuan(r.Commission);
    a.frozen_fee = yuan(r.FrozenCommission);
    a.realized_pnl = yuan(r.CloseProfit);
    a.unrealized_pnl = yuan(r.PositionProfit);
    a.position_pnl = yuan(r.PositionProfit);
    a.close_pnl = yuan(r.CloseProfit);
    a.credit = yuan(r.Credit);
    a.available_credit = yuan(r.Credit);
    a.asset_balance = yuan(r.Balance);
    a.fetch_balance = yuan(r.WithdrawQuota);
    a.send_us = stamp_us;
    a.stamp_us = stamp_us;
}

void CtpTdClient::add_ledger_position(const CThostFtdcInvestorPositionField& r, int64_t stamp_us) noexcept {
    const bool short_side = r.PosiDirection == THOST_FTDC_PD_Short;
    const uint8_t dir = static_cast<uint8_t>(short_side ? LedgerSide::Short : LedgerSide::Long);
    const uint32_t name = name_of(r.InstrumentID);
    int i = -1;
    for (int k = 0; k < ledger_positions_.position_n; ++k) {
        if (ledger_positions_.positions[k].name == name && ledger_positions_.positions[k].direction == dir) {
            i = k;
            break;
        }
    }
    if (i < 0) {
        if (ledger_positions_.position_n >= kLive) return;
        i = ledger_positions_.position_n++;
        LedgerPosition& p = ledger_positions_.positions[i];
        p = LedgerPosition{};
        p.tier = static_cast<uint8_t>(LedgerTier::Trader);
        p.acct = ledger_acct_;
        p.product = name;
        p.name = name;
        p.direction = dir;
        ledger_positions_.cost[i] = 0;
        ledger_positions_.open_cost[i] = 0;
    }
    LedgerPosition& p = ledger_positions_.positions[i];
    p.total += r.Position;
    p.initial_yesterday += r.YdPosition;
    p.left_yesterday += r.YdPosition;
    // Sellable excludes the frozen part, matching the counter's own position
    // semantics; the frozen quantity is reported separately.
    const int64_t frozen = short_side ? r.ShortFrozen : r.LongFrozen;
    const int64_t sellable = r.Position > frozen ? r.Position - frozen : 0;
    p.sellable += sellable;
    p.frozen += frozen;
    if (short_side) {
        p.yesterday_sell += r.YdPosition;
        p.today_sell += r.TodayPosition;
    } else {
        p.yesterday_buy += r.YdPosition;
        p.today_buy += r.TodayPosition;
    }
    ledger_positions_.cost[i] += r.PositionCost;
    ledger_positions_.open_cost[i] += r.OpenCost;
    // Average prices need the contract multiplier, which the counter does not
    // report here; emit_ledger fills avg_open_px and cost_px when it is known.
    p.last_px = price4(r.SettlementPrice);
    p.settlement_px = price4(r.SettlementPrice);
    p.pre_settlement_px = price4(r.PreSettlementPrice);
    p.margin += yuan(r.UseMargin);
    p.position_pnl += yuan(r.PositionProfit);
    p.close_pnl += yuan(r.CloseProfit);
    p.realized_pnl += yuan(r.CloseProfit);
    p.unrealized_pnl += yuan(r.PositionProfit);
    p.commission += yuan(r.Commission);
    p.stamp_us = stamp_us;
}

void CtpTdClient::update_exec_positions() noexcept {
    const uint64_t s = exec_pos_seq_.load(std::memory_order_relaxed);
    exec_pos_seq_.store(s | 1ull, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    int n = 0;
    for (int i = 0; i < ledger_positions_.position_n && n < kExecPosCap; ++i) {
        const LedgerPosition& p = ledger_positions_.positions[i];
        if (!p.name || p.direction != static_cast<uint8_t>(LedgerSide::Long)) continue;
        exec_pos_[n].name = p.name;
        exec_pos_[n].today = p.today_buy;
        exec_pos_[n].yday = p.yesterday_buy;
        ++n;
    }
    exec_pos_n_ = n;
    std::atomic_thread_fence(std::memory_order_release);
    exec_pos_seq_.store((s & ~1ull) + 2ull, std::memory_order_release);
}

bool CtpTdClient::read_exec_position(uint32_t name, int64_t& today, int64_t& yday) const noexcept {
    for (int tries = 0; tries < 8; ++tries) {
        const uint64_t s1 = exec_pos_seq_.load(std::memory_order_acquire);
        if (s1 & 1ull) continue;
        ExecPosSnap tmp[kExecPosCap];
        std::memcpy(tmp, exec_pos_, sizeof tmp);
        const int n = exec_pos_n_;
        std::atomic_thread_fence(std::memory_order_acquire);
        const uint64_t s2 = exec_pos_seq_.load(std::memory_order_acquire);
        if (s1 != s2 || (s2 & 1ull) || n < 0 || n > kExecPosCap) continue;
        for (int i = 0; i < n; ++i) {
            if (tmp[i].name != name) continue;
            today = tmp[i].today;
            yday = tmp[i].yday;
            return true;
        }
        return false;
    }
    return false;
}

void CtpTdClient::emit_ledger(int kind, uint64_t req) noexcept {
    ledger_seen_ |= static_cast<uint8_t>(kind == 1 ? 1 : 2);
    LedgerAcc& acc = kind == 1 ? ledger_assets_ : ledger_positions_;
    if (kind == 2) {
        update_exec_positions();
        for (int i = 0; i < acc.position_n; ++i) {
            LedgerPosition& p = acc.positions[i];
            const int64_t mult = mult_fn_ ? mult_fn_(mult_user_, p.name) : 0;
            if (mult <= 0 || p.total <= 0) continue;
            const double qty = static_cast<double>(p.total) * static_cast<double>(mult);
            if (acc.cost[i] > 0.0) p.cost_px = price4(acc.cost[i] / qty);
            if (acc.open_cost[i] > 0.0) p.avg_open_px = price4(acc.open_cost[i] / qty);
        }
    }
    // Publish the same rows to the shared desk so another process can page them
    // without the in-process snapshot. An empty batch still closes with a last
    // note, so a waiting reader never sits on a request that returned nothing.
    if (eng_) {
        if (kind == 1) {
            if (acc.asset_n == 0) {
                (void)eng_->write_ledger_asset(LedgerAsset{}, req, 0, true);
            } else {
                for (int i = 0; i < acc.asset_n; ++i) {
                    (void)eng_->write_ledger_asset(acc.assets[i], req, static_cast<uint32_t>(i),
                                                   i + 1 == acc.asset_n);
                }
            }
        } else {
            if (acc.position_n == 0) {
                (void)eng_->write_ledger_position(LedgerPosition{}, req, 0, true);
            } else {
                for (int i = 0; i < acc.position_n; ++i) {
                    (void)eng_->write_ledger_position(acc.positions[i], req, static_cast<uint32_t>(i),
                                                      i + 1 == acc.position_n);
                }
            }
        }
    }
    if (ledger_fn_) {
        if (kind == 1) {
            ledger_fn_(ledger_user_, 1, acc.assets, acc.asset_n, nullptr, 0, acc.stamp_us);
        } else {
            ledger_fn_(ledger_user_, 2, nullptr, 0, acc.positions, acc.position_n, acc.stamp_us);
        }
    }
    reset_ledger(acc);
}

void CtpTdClient::query_ledger() noexcept {
    if (!api_ || !ready()) return;
    maybe_confirm_session(wall_us());
    if (!ledger_fn_) return;
    // The counter admits one query per second, so send one half per poll.
    // Firing assets and positions back to back would have the second request
    // rejected and leave that half stale.
    const bool want_assets = ledger_asset_turn_;
    ledger_asset_turn_ = !ledger_asset_turn_;
    QueryNote note{};
    note.acct = ledger_acct_;
    if (want_assets) {
        const int aid = qry_open(3, note);
        if (aid >= 0) {
            CThostFtdcQryTradingAccountField req{};
            std::snprintf(req.BrokerID, sizeof req.BrokerID, "%s", cfg_.broker_id.c_str());
            std::snprintf(req.InvestorID, sizeof req.InvestorID, "%s", cfg_.investor_id.c_str());
            std::snprintf(req.CurrencyID, sizeof req.CurrencyID, "%s", "CNY");
            if (api_->ReqQryTradingAccount(&req, aid) != 0) {
                const int i = qry_find(aid);
                if (i >= 0) qry_[i] = PendQry{};
            }
        }
        return;
    }
    const int pid = qry_open(4, note);
    if (pid >= 0) {
        CThostFtdcQryInvestorPositionField req{};
        std::snprintf(req.BrokerID, sizeof req.BrokerID, "%s", cfg_.broker_id.c_str());
        std::snprintf(req.InvestorID, sizeof req.InvestorID, "%s", cfg_.investor_id.c_str());
        if (api_->ReqQryInvestorPosition(&req, pid) != 0) {
            const int i = qry_find(pid);
            if (i >= 0) qry_[i] = PendQry{};
        }
    }
}

int CtpTdClient::query_asset(const QueryNote& note) {
    if (!api_ || !ready()) return -1;
    // One query per second: the recovery sequence owns the budget while it is
    // outstanding. A failed recovery returns to idle and polling resumes.
    if (rec_phase_.load(std::memory_order_acquire) != kRecIdle) return -1;
    const int id = qry_open(2, note);
    if (id < 0) return id;
    CThostFtdcQryTradingAccountField req{};
    std::snprintf(req.BrokerID, sizeof req.BrokerID, "%s", cfg_.broker_id.c_str());
    std::snprintf(req.InvestorID, sizeof req.InvestorID, "%s", cfg_.investor_id.c_str());
    std::snprintf(req.CurrencyID, sizeof req.CurrencyID, "%s", "CNY");
    const int rc = api_->ReqQryTradingAccount(&req, id);
    say_i(log_, 2, "[td] ReqQryTradingAccount rc=", rc);
    if (rc != 0) {
        const int i = qry_find(id);
        if (i >= 0) qry_[i] = PendQry{};
    }
    return rc;
}

int CtpTdClient::query_position(const QueryNote& note) {
    if (!api_ || !ready()) return -1;
    if (rec_phase_.load(std::memory_order_acquire) != kRecIdle) return -1;
    const int id = qry_open(1, note);
    if (id < 0) return id;
    CThostFtdcQryInvestorPositionField req{};
    std::snprintf(req.BrokerID, sizeof req.BrokerID, "%s", cfg_.broker_id.c_str());
    std::snprintf(req.InvestorID, sizeof req.InvestorID, "%s", cfg_.investor_id.c_str());
    const int rc = api_->ReqQryInvestorPosition(&req, id);
    say_i(log_, 2, "[td] ReqQryInvestorPosition rc=", rc);
    if (rc != 0) {
        const int i = qry_find(id);
        if (i >= 0) qry_[i] = PendQry{};
    }
    return rc;
}

void CtpTdClient::OnRspQryTradingAccount(CThostFtdcTradingAccountField* pTradingAccount,
                                         CThostFtdcRspInfoField* pRspInfo, int nRequestID, bool bIsLast) {
    const int i = qry_find(nRequestID);
    if (pRspInfo && pRspInfo->ErrorID != 0) {
        say_err(log_, "RspQryTradingAccount", pRspInfo->ErrorID, pRspInfo->ErrorMsg);
        if (i >= 0) {
            if (qry_[i].kind == 3) reset_ledger(ledger_assets_);
            qry_[i] = PendQry{};
        }
        return;
    }
    if (i < 0) return;
    if (qry_[i].kind == 3) {
        if (pTradingAccount) {
            if (ledger_assets_.stamp_us == 0) ledger_assets_.stamp_us = wall_us();
            add_ledger_asset(*pTradingAccount, ledger_assets_.stamp_us);
        }
        if (bIsLast) {
            emit_ledger(1, qry_[i].req);
            qry_[i] = PendQry{};
        }
        return;
    }
    if (pTradingAccount) {
        const double free_amt = pTradingAccount->Available;
        qry_[i].sum = static_cast<int64_t>(free_amt < 0 ? free_amt - 0.5 : free_amt + 0.5);
    }
    if (bIsLast) {
        const int64_t sum = qry_[i].sum;
        qry_reply(nRequestID, sum);
        if (log_) log_->log(2, lit("[td] asset free="), sum);
    }
}

void CtpTdClient::OnRspQryInvestorPosition(CThostFtdcInvestorPositionField* pInvestorPosition,
                                           CThostFtdcRspInfoField* pRspInfo, int nRequestID, bool bIsLast) {
    const int i = qry_find(nRequestID);
    if (pRspInfo && pRspInfo->ErrorID != 0) {
        say_err(log_, "RspQryInvestorPosition", pRspInfo->ErrorID, pRspInfo->ErrorMsg);
        if (i >= 0) {
            if (qry_[i].kind == 4) reset_ledger(ledger_positions_);
            qry_[i] = PendQry{};
        }
        return;
    }
    if (i < 0) return;
    if (qry_[i].kind == 4) {
        if (pInvestorPosition) {
            if (ledger_positions_.stamp_us == 0) ledger_positions_.stamp_us = wall_us();
            add_ledger_position(*pInvestorPosition, ledger_positions_.stamp_us);
        }
        if (bIsLast) {
            emit_ledger(2, qry_[i].req);
            qry_[i] = PendQry{};
        }
        return;
    }
    if (pInvestorPosition) {
        const int64_t vol = static_cast<int64_t>(pInvestorPosition->Position);
        qry_[i].sum += pInvestorPosition->PosiDirection == THOST_FTDC_PD_Short ? -vol : vol;
    }
    if (bIsLast) {
        const int64_t sum = qry_[i].sum;
        qry_reply(nRequestID, sum);
        if (log_) log_->log(2, lit("[td] position net="), sum);
    }
}

int32_t CtpTdClient::parse_day(const char* text) const noexcept {
    if (!text) return 0;
    int32_t v = 0;
    for (int i = 0; i < 8; ++i) {
        if (text[i] < '0' || text[i] > '9') return 0;
        v = v * 10 + (text[i] - '0');
    }
    return v;
}

void CtpTdClient::remember_live(const LiveOrder& lo) noexcept {
    int slot = -1;
    for (int i = 0; i < kLive; ++i) {
        if (!live_used_[i]) {
            slot = i;
            break;
        }
    }
    if (slot >= 0) {
        live_used_[slot] = 1;
        live_ref_[slot] = lo.order_ref;
        live_slot_[slot] = lo;
    }
    // Recovered live orders can carry refs above this session's MaxOrderRef;
    // keep new refs strictly above every remembered slot so returns never collide.
    int cur = max_ref_.load(std::memory_order_relaxed);
    while (cur < lo.order_ref &&
           !max_ref_.compare_exchange_weak(cur, lo.order_ref, std::memory_order_relaxed)) {
    }
    recent_[recent_pos_] = RecentRef{lo.order_ref, lo.front_id, lo.session_id, lo.tag, lo.name};
    recent_pos_ = (recent_pos_ + 1) % static_cast<uint32_t>(kRecent);
}

int CtpTdClient::index_put(LiveOrder& lo, uint8_t state, int64_t filled, int64_t px, int64_t now_us) noexcept {
    if (!index_.is_open()) return -1;
    trading_recovery::LiveOrderRec r{};
    r.tag = lo.tag;
    r.px = px;
    r.qty = lo.qty;
    r.filled = filled;
    r.updated_us = now_us;
    r.order_ref = lo.order_ref;
    r.front_id = lo.front_id;
    r.session_id = lo.session_id;
    r.trading_day = trading_day_;
    r.name = lo.name;
    r.acct = lo.acct ? lo.acct : 1;
    r.side = lo.side;
    r.off = lo.off;
    r.style = lo.style;
    r.state = state;
    std::memcpy(r.instrument, lo.instrument, sizeof r.instrument);
    std::memcpy(r.exchange, lo.exchange, sizeof r.exchange);
    std::memcpy(r.sys_id, lo.sys_id, sizeof r.sys_id);
    const int row = index_.put_new(r);
    lo.rec_row = row;
    return row;
}

void CtpTdClient::index_mark(uint64_t tag, uint8_t state, int64_t filled, int64_t px, int64_t now_us) noexcept {
    if (!index_.is_open()) return;
    trading_recovery::LiveOrderRec r{};
    if (!index_.get(tag, r)) return;
    r.state = state;
    r.filled = filled;
    if (px > 0) r.px = px;
    r.updated_us = now_us;
    (void)index_.put(r);
}

bool CtpTdClient::cancel_counter(const RecOrder& row) noexcept {
    if (!api_) return false;
    CThostFtdcInputOrderActionField req{};
    std::snprintf(req.BrokerID, sizeof req.BrokerID, "%s", cfg_.broker_id.c_str());
    std::snprintf(req.InvestorID, sizeof req.InvestorID, "%s", cfg_.investor_id.c_str());
    std::snprintf(req.UserID, sizeof req.UserID, "%s", cfg_.investor_id.c_str());
    std::snprintf(req.InstrumentID, sizeof req.InstrumentID, "%s", row.instrument);
    std::snprintf(req.ExchangeID, sizeof req.ExchangeID, "%s", row.exchange);
    std::snprintf(req.OrderSysID, sizeof req.OrderSysID, "%s", row.sys_id);
    std::snprintf(req.OrderRef, sizeof req.OrderRef, "%d", row.order_ref);
    req.FrontID = row.front_id;
    req.SessionID = row.session_id;
    req.ActionFlag = THOST_FTDC_AF_Delete;
    const int rc = api_->ReqOrderAction(&req, ++req_);
    if (log_) log_->log(2, lit("[td] orphan cancel ref="), row.order_ref, lit(" rc="), rc);
    return rc == 0;
}

void CtpTdClient::begin_recovery() noexcept {
    if (recovered_.load(std::memory_order_acquire) || rec_phase_.load() != kRecIdle) return;
    if (!api_ || !ready()) return;
    rec_failed_.store(false, std::memory_order_release);
    if (!index_.is_open()) rec_cancel_orphans_ = false;
    rec_stats_ = RecoveryStats{};
    rec_stats_.day = trading_day_;
    if (trading_day_ > 0 && index_.is_open()) index_.roll(trading_day_);
    ref_map_build();
    orphan_n_ = 0;
    orphan_deadline_us_ = 0;
    orphan_escalated_ = false;
    rec_start_us_ = wall_us();
    rec_sent_us_ = rec_start_us_;
    rec_retry_ = 0;
    rec_phase_.store(kRecOrderSent);
    if (log_) log_->log(2, lit("[td] recovery start day="), trading_day_);
    send_order_query();
}

void CtpTdClient::send_order_query() noexcept {
    if (!api_) return;
    rec_order_n_ = 0;
    rec_req_ = ++req_;
    rec_sent_us_ = wall_us();
    CThostFtdcQryOrderField req{};
    std::snprintf(req.BrokerID, sizeof req.BrokerID, "%s", cfg_.broker_id.c_str());
    std::snprintf(req.InvestorID, sizeof req.InvestorID, "%s", cfg_.investor_id.c_str());
    const int rc = api_->ReqQryOrder(&req, rec_req_);
    if (log_) log_->log(2, lit("[td] ReqQryOrder rc="), rc);
}

void CtpTdClient::send_trade_query() noexcept {
    if (!api_) return;
    // A retry replays the whole trade list, so clear the gap accumulators or
    // the same fills would be priced twice.
    for (int i = 0; i < rec_order_n_; ++i) {
        rec_orders_[i].gap_took = 0;
        rec_orders_[i].gap_notional = 0;
        rec_orders_[i].gap_skip = rec_orders_[i].local_filled;
    }
    rec_req_ = ++req_;
    rec_sent_us_ = wall_us();
    rec_phase_.store(kRecTradeSent);
    CThostFtdcQryTradeField req{};
    std::snprintf(req.BrokerID, sizeof req.BrokerID, "%s", cfg_.broker_id.c_str());
    std::snprintf(req.InvestorID, sizeof req.InvestorID, "%s", cfg_.investor_id.c_str());
    const int rc = api_->ReqQryTrade(&req, rec_req_);
    if (log_) log_->log(2, lit("[td] ReqQryTrade rc="), rc);
}

void CtpTdClient::OnRspQryOrder(CThostFtdcOrderField* pOrder, CThostFtdcRspInfoField* pRspInfo, int nRequestID,
                                bool bIsLast) {
    if (rec_phase_.load() != kRecOrderSent || nRequestID != rec_req_) return;
    if (pRspInfo && pRspInfo->ErrorID != 0) {
        say_err(log_, "RspQryOrder", pRspInfo->ErrorID, pRspInfo->ErrorMsg);
        return;  // recovery_poll retries after the await window
    }
    // Stream each row instead of staging every counter order. A real day can
    // return thousands of orders, most of them terminal and unrelated to this
    // process; only the rows that map to a local tag need to be kept.
    if (pOrder) handle_order_row(*pOrder, wall_us());
    if (bIsLast) {
        finish_order_query(wall_us());
        rec_phase_.store(kRecOrderDone);
        rec_sent_us_ = wall_us();
    }
}

void CtpTdClient::handle_order_row(const CThostFtdcOrderField& o, int64_t now_us) noexcept {
    const int ref = std::atoi(o.OrderRef);
    const int front = o.FrontID;
    const int session = o.SessionID;
    const bool working = is_working(o.OrderStatus);

    trading_recovery::LiveOrderRec row{};
    int row_i = -1;
    bool known = false;
    if (index_.is_open() && ref_map_find(ref, front, session, &row_i) && index_.get_at(row_i, row) &&
        row.tag != 0 && row.state != static_cast<uint8_t>(trading_recovery::RecState::Free)) {
        known = true;
    }
    if (!known) {
        // A working order with no local tag: the counter holds something this
        // process never sent, or its mapping is gone. Report it, and only pull
        // it when the account is dedicated to this process.
        if (!working) return;
        ++rec_stats_.orphans;
        RecOrder r{};
        r.order_ref = ref;
        r.front_id = front;
        r.session_id = session;
        std::snprintf(r.instrument, sizeof r.instrument, "%.31s", o.InstrumentID);
        std::snprintf(r.exchange, sizeof r.exchange, "%.8s", o.ExchangeID);
        std::snprintf(r.sys_id, sizeof r.sys_id, "%.20s", o.OrderSysID);
        if (rec_cancel_orphans_) {
            if (cancel_counter(r)) ++rec_stats_.cancelled;
        } else {
            if (orphan_n_ < kOrphanCap) orphan_[orphan_n_++] = r;
            if (log_)
                log_->log(1, lit("[td] orphan working order ref="), ref, lit(" inst="), o.InstrumentID,
                          lit(" qty="), static_cast<int>(o.VolumeTotalOriginal));
        }
        return;
    }
    matched_[row_i >> 6] |= (uint64_t{1} << (row_i & 63));

    if (rec_order_n_ >= static_cast<int>(trading_recovery::kIndexCap)) {
        // The staged list only holds matched local rows, so it cannot normally
        // overflow; count it if the index ever disagrees.
        ++rec_stats_.overflowed;
        return;
    }
    RecOrder& r = rec_orders_[rec_order_n_++];
    r = RecOrder{};
    r.tag = row.tag;
    r.order_ref = ref;
    r.front_id = front;
    r.session_id = session;
    r.px = price4(o.LimitPrice);
    r.qty = o.VolumeTotalOriginal;
    r.counter_filled = o.VolumeTraded;
    r.local_filled = row.filled;
    r.last_px = row.px > 0 ? row.px : r.px;
    r.name = row.name ? row.name : name_of(o.InstrumentID);
    r.side = row.side ? row.side
                      : (o.Direction == THOST_FTDC_D_Sell ? static_cast<uint8_t>(Side::Sell)
                                                          : static_cast<uint8_t>(Side::Buy));
    r.off = row.off;
    r.style = row.style;
    r.working = working ? 1 : 0;
    r.matched = 1;
    std::snprintf(r.instrument, sizeof r.instrument, "%.31s", o.InstrumentID);
    std::snprintf(r.exchange, sizeof r.exchange, "%.8s", o.ExchangeID);
    std::snprintf(r.sys_id, sizeof r.sys_id, "%.20s", o.OrderSysID);
    // Only the quantity this process never booked needs pricing from trades.
    r.gap = r.counter_filled > r.local_filled ? r.counter_filled - r.local_filled : 0;
    r.gap_skip = r.local_filled;

    if (working && find_live(ref, front, session) < 0) {
        LiveOrder lo{};
        lo.tag = row.tag;
        lo.name = r.name;
        lo.acct = row.acct ? row.acct : 1;
        lo.side = r.side;
        lo.off = row.off;
        lo.style = row.style;
        lo.order_ref = ref;
        lo.front_id = front;
        lo.session_id = session;
        lo.qty = r.qty;
        std::memcpy(lo.instrument, r.instrument, sizeof lo.instrument);
        std::memcpy(lo.exchange, r.exchange, sizeof lo.exchange);
        std::memcpy(lo.sys_id, r.sys_id, sizeof lo.sys_id);
        remember_live(lo);
    }

    row.state = working ? static_cast<uint8_t>(trading_recovery::RecState::Working)
                        : static_cast<uint8_t>(trading_recovery::RecState::Terminal);
    if (r.counter_filled > row.filled) row.filled = r.counter_filled;
    row.updated_us = now_us;
    (void)index_.put(row);

    if (working) {
        ++rec_stats_.adopted;
        if (accept_fn_) {
            // Go through the normal accept path so the report still leaves the
            // gateway on its single publisher thread.
            LiveOrder lo{};
            lo.tag = row.tag;
            lo.name = r.name;
            lo.acct = row.acct ? row.acct : 1;
            lo.side = r.side;
            lo.off = r.off;
            lo.style = r.style;
            lo.order_ref = ref;
            lo.front_id = front;
            lo.session_id = session;
            lo.qty = r.qty;
            std::memcpy(lo.instrument, r.instrument, sizeof lo.instrument);
            std::memcpy(lo.exchange, r.exchange, sizeof lo.exchange);
            std::memcpy(lo.sys_id, r.sys_id, sizeof lo.sys_id);
            accept_fn_(accept_user_, lo, now_us, 0);
        }
    }
}

void CtpTdClient::finish_order_query(int64_t now_us) noexcept {
    // Local rows the counter no longer has: close them so a live engine frees
    // the child. Matched rows stay in the index for the engine's reconcile
    // pass, which applies any fill gap and finishes rows the counter ended.
    if (!index_.is_open()) return;
    for (int i = 0; i < static_cast<int>(trading_recovery::kIndexCap); ++i) {
        trading_recovery::LiveOrderRec row{};
        if (!index_.get_at(i, row)) continue;
        if (rec_stats_.day && row.trading_day && row.trading_day != rec_stats_.day) continue;
        if (row.state != static_cast<uint8_t>(trading_recovery::RecState::Sent) &&
            row.state != static_cast<uint8_t>(trading_recovery::RecState::Working)) {
            continue;
        }
        if (matched_[i >> 6] & (uint64_t{1} << (i & 63))) continue;  // still at the counter
        trading_recovery::LiveOrderRec upd = row;
        upd.state = static_cast<uint8_t>(trading_recovery::RecState::Terminal);
        upd.updated_us = now_us;
        (void)index_.put(upd);
        ++rec_stats_.finished;
        if (done_fn_) done_fn_(done_user_, row.tag, row.filled, THOST_FTDC_OST_Canceled, now_us);
    }
}

CtpTdClient::RecOrder* CtpTdClient::find_rec(int ref, const char* sys_id) noexcept {
    for (int i = 0; i < rec_order_n_; ++i) {
        RecOrder& r = rec_orders_[i];
        if (r.order_ref != ref) continue;
        if (r.sys_id[0] && sys_id && sys_id[0] && std::strcmp(r.sys_id, sys_id) != 0) continue;
        return &r;
    }
    return nullptr;
}

void CtpTdClient::handle_trade_row(const CThostFtdcTradeField& t) noexcept {
    if (rec_order_n_ == 0) return;
    RecOrder* r = find_rec(std::atoi(t.OrderRef), t.OrderSysID);
    if (!r || r->gap <= 0 || r->gap_took >= r->gap) return;
    int64_t q = t.Volume;
    if (q <= 0) return;
    // Skip the part the previous gateway instance already booked.
    if (r->gap_skip > 0) {
        if (q <= r->gap_skip) {
            r->gap_skip -= q;
            return;
        }
        q -= r->gap_skip;
        r->gap_skip = 0;
    }
    if (r->gap_took + q > r->gap) q = r->gap - r->gap_took;
    if (q <= 0) return;
    r->gap_took += q;
    r->gap_notional += q * price4(t.Price);
}

void CtpTdClient::OnRspQryTrade(CThostFtdcTradeField* pTrade, CThostFtdcRspInfoField* pRspInfo, int nRequestID,
                                bool bIsLast) {
    if (rec_phase_.load() != kRecTradeSent || nRequestID != rec_req_) return;
    if (pRspInfo && pRspInfo->ErrorID != 0) {
        say_err(log_, "RspQryTrade", pRspInfo->ErrorID, pRspInfo->ErrorMsg);
        return;
    }
    // Trades are folded into the matched order rows as they arrive, so a day
    // with thousands of fills needs no staging buffer.
    if (pTrade) handle_trade_row(*pTrade);
    if (bIsLast) {
        apply_trade_query(wall_us());
        finish_recovery(wall_us());
    }
}

void CtpTdClient::apply_trade_query(int64_t now_us) noexcept {
    for (int i = 0; i < rec_order_n_; ++i) {
        RecOrder& r = rec_orders_[i];
        if (!r.matched || r.tag == 0 || r.gap <= 0) continue;
        // Price the quantity the previous gateway instance never delivered.
        // The engine applies this gap after it owns the row; the gateway never
        // pushes a fill report for it, so a restarted engine that seeded the
        // same position from the counter cannot count it twice.
        int64_t px = r.gap_took > 0 ? r.gap_notional / r.gap_took : (r.last_px > 0 ? r.last_px : r.px);
        if (px <= 0) px = r.px;
        trading_recovery::LiveOrderRec row{};
        if (index_.get(r.tag, row)) {
            row.fill_px = px;
            row.updated_us = now_us;
            (void)index_.put(row);
        }
        ++rec_stats_.gaps;
    }
}

void CtpTdClient::ref_map_clear() noexcept {
    std::memset(ref_map_, 0, sizeof ref_map_);
    std::memset(matched_, 0, sizeof matched_);
}

void CtpTdClient::ref_map_build() noexcept {
    ref_map_clear();
    if (!index_.is_open()) return;
    for (int i = 0; i < static_cast<int>(trading_recovery::kIndexCap); ++i) {
        trading_recovery::LiveOrderRec r{};
        if (!index_.get_at(i, r)) continue;
        if (r.tag == 0 || r.state == static_cast<uint8_t>(trading_recovery::RecState::Free)) continue;
        uint32_t h = static_cast<uint32_t>(r.order_ref) * 2654435761u;
        h ^= static_cast<uint32_t>(r.front_id) * 40503u;
        h ^= static_cast<uint32_t>(r.session_id) * 97u;
        h &= static_cast<uint32_t>(kRefMapCap - 1);
        for (int n = 0; n < kRefMapCap; ++n) {
            RefKey& k = ref_map_[(h + static_cast<uint32_t>(n)) & static_cast<uint32_t>(kRefMapCap - 1)];
            if (k.row == 0) {
                k.ref = r.order_ref;
                k.front = r.front_id;
                k.session = r.session_id;
                k.row = i + 1;
                break;
            }
        }
    }
}

bool CtpTdClient::ref_map_find(int ref, int front, int session, int* row) const noexcept {
    uint32_t h = static_cast<uint32_t>(ref) * 2654435761u;
    h ^= static_cast<uint32_t>(front) * 40503u;
    h ^= static_cast<uint32_t>(session) * 97u;
    h &= static_cast<uint32_t>(kRefMapCap - 1);
    for (int n = 0; n < kRefMapCap; ++n) {
        const RefKey& k = ref_map_[(h + static_cast<uint32_t>(n)) & static_cast<uint32_t>(kRefMapCap - 1)];
        if (k.row == 0) return false;
        if (k.ref == ref && k.front == front && k.session == session) {
            *row = k.row - 1;
            return true;
        }
    }
    return false;
}

void CtpTdClient::escalate_orphans(int64_t now_us) noexcept {
    if (orphan_escalated_) return;
    orphan_escalated_ = true;
    // Escalation is a signal, not a cancel: the orders stay at the counter
    // unless a grace window was configured to withdraw them.
    rec_stats_.orphan_alarm = true;
    if (log_)
        log_->log(0, lit("[td] ORPHANS UNRESOLVED "), orphan_n_,
                  lit(" working orders have no local tag; review and cancel at the counter "
                      "or set recover_orphan_grace_ms"));
    if (rec_fn_) rec_fn_(rec_user_, rec_stats_, now_us);
}

void CtpTdClient::finish_recovery(int64_t now_us) noexcept {
    rec_phase_.store(kRecIdle);
    rec_stats_.done = true;
    recovered_.store(true, std::memory_order_release);
    rec_fail_count_ = 0;
    rec_escalated_ = false;
    if (log_)
        log_->log(2, lit("[td] recovery done day="), rec_stats_.day, lit(" adopted="), rec_stats_.adopted,
                  lit(" orphans="), rec_stats_.orphans, lit(" finished="), rec_stats_.finished,
                  lit(" gaps="), rec_stats_.gaps, lit(" cancelled="), rec_stats_.cancelled);
    if (rec_stats_.orphans > rec_stats_.cancelled && log_) {
        // Orphans left alone by policy: make it loud. They still rest at the
        // counter and can fill without a local tag.
        log_->log(0, lit("[td] ATTENTION "), rec_stats_.orphans - rec_stats_.cancelled,
                  lit(" working counter orders have no local tag and were NOT cancelled; "
                      "set recover_cancel_orphans=1 only for a dedicated account"));
    }
    if (orphan_n_ > 0) {
        orphan_deadline_us_ = now_us + static_cast<int64_t>(orphan_grace_ms_) * 1000;
        if (orphan_grace_ms_ <= 0) escalate_orphans(now_us);  // no grace: escalate now
    }
    if (rec_fn_) rec_fn_(rec_user_, rec_stats_, now_us);
}

void CtpTdClient::fail_recovery(const char* why) noexcept {
    rec_phase_.store(kRecIdle);
    rec_failed_.store(true, std::memory_order_release);
    ++rec_fail_count_;
    // Retry with backoff instead of leaving the gateway blocked forever. The
    // block itself stays until a retry succeeds, so this only adds liveness.
    int64_t backoff_s = rec_fail_count_ >= 6 ? 60 : (int64_t{1} << (rec_fail_count_ - 1));
    if (backoff_s < 2) backoff_s = 2;
    rec_retry_at_us_ = wall_us() + backoff_s * 1000000;
    if (log_)
        log_->log(0, lit("[td] recovery failed: "), why, lit("; retry in "), static_cast<int>(backoff_s),
                  lit("s attempt="), rec_fail_count_, lit(" (new orders stay blocked)"));
    if (rec_fail_count_ >= 3 && !rec_escalated_) {
        rec_escalated_ = true;
        if (log_) log_->log(0, lit("[td] recovery keeps failing; an operator is required before this book trades"));
        if (rec_fn_) rec_fn_(rec_user_, rec_stats_, wall_us());
    }
}

void CtpTdClient::recovery_poll(int64_t now_us) noexcept {
    if (recovered_.load(std::memory_order_acquire)) {
        // Post-reconcile orphan handling: withdraw once a configured grace
        // window passes, otherwise escalate so the exposure is never silent.
        if (orphan_n_ > 0 && now_us >= orphan_deadline_us_) {
            if (orphan_grace_ms_ > 0) {
                int done = 0;
                for (int i = 0; i < orphan_n_; ++i) {
                    if (cancel_counter(orphan_[i])) ++done;
                }
                rec_stats_.cancelled += done;
                if (log_)
                    log_->log(0, lit("[td] orphan grace expired: withdrew "), done, lit(" of "), orphan_n_,
                              lit(" unmatched working orders"));
                if (done < orphan_n_) escalate_orphans(now_us);
                orphan_n_ = 0;
                if (done == orphan_n_ && rec_fn_) rec_fn_(rec_user_, rec_stats_, now_us);
            } else {
                escalate_orphans(now_us);
            }
        }
        return;
    }
    if (rec_failed_.load(std::memory_order_acquire)) {
        if (now_us >= rec_retry_at_us_ && ready()) begin_recovery();
        return;
    }
    const uint8_t phase = rec_phase_.load();
    if (phase == kRecIdle) return;
    if (rec_start_us_ > 0 && now_us - rec_start_us_ > static_cast<int64_t>(rec_timeout_ms_) * 1000) {
        fail_recovery("timeout");
        return;
    }
    if (phase == kRecOrderSent) {
        if (now_us - rec_sent_us_ < kQryAwaitUs) return;
        if (++rec_retry_ > 5) {
            fail_recovery("order query");
            return;
        }
        send_order_query();
        return;
    }
    if (phase == kRecOrderDone) {
        if (now_us - rec_sent_us_ < kQryGapUs) return;
        send_trade_query();
        return;
    }
    if (phase == kRecTradeSent && now_us - rec_sent_us_ > kQryAwaitUs) {
        if (++rec_retry_ > 5) {
            fail_recovery("trade query");
            return;
        }
        send_trade_query();
    }
}

void CtpTdClient::send_catalog_query(int64_t now_us) noexcept {
    if (!api_) return;
    cat_req_ = ++req_;
    cat_sent_us_ = now_us;
    cat_row_us_ = now_us;
    cat_state_ = 1;
    cat_open_ = 0;
    // An empty filter asks the counter for every listed contract. The reply
    // streams rows until bIsLast, so no fixed staging buffer is needed.
    CThostFtdcQryInstrumentField req{};
    const int rc = api_->ReqQryInstrument(&req, cat_req_);
    if (log_) log_->log(2, lit("[td] ReqQryInstrument rc="), rc);
    if (rc != 0) catalog_failed(now_us);
}

void CtpTdClient::catalog_failed(int64_t now_us) noexcept {
    if (cat_open_ && catalog_) {
        catalog_->abort();
        cat_open_ = 0;
    }
    cat_state_ = 0;
    ++cat_retry_;
    cat_retry_at_us_ = now_us + 1500000;
    if (cat_retry_ >= 6) {
        cat_state_ = 3;
        if (log_) log_->log(0, lit("[td] instrument catalog unavailable; console search stays on configured names"));
    } else if (log_) {
        log_->log(1, lit("[td] instrument catalog failed; retrying"));
    }
}

void CtpTdClient::catalog_abandon(int64_t now_us) noexcept {
    (void)now_us;
    if (cat_open_ && catalog_) {
        catalog_->abort();
        cat_open_ = 0;
    }
    // CTP cannot cancel a query. Re-issuing it while the old reply may still be
    // streaming opens a second multi-thousand-row stream and saturates the
    // front's request quota, which stalls orders. One attempt per session.
    cat_state_ = 3;
    if (log_) log_->log(0, lit("[td] instrument catalog stalled; console search stays on configured names"));
}

void CtpTdClient::catalog_poll(int64_t now_us) noexcept {
    if (!catalog_ || cat_state_ == 2 || cat_state_ == 3) return;
    if (!cfg_.catalog) {
        cat_state_ = 3;
        if (log_) log_->log(1, lit("[td] catalog disabled by config; console search stays on configured names"));
        return;
    }
    // The counter admits one query per second; wait until the book reconcile
    // has finished so order and trade queries are never delayed by this one.
    if (!ready() || !recovered()) return;
    // The engine cannot trade until the account and position halves arrive.
    // A full-universe catalog reply can hold the counter's query budget for
    // tens of seconds, so never start it before both halves have been seen.
    if (!ledger_seeded()) return;
    if (cat_state_ == 0) {
        if (now_us < cat_retry_at_us_) return;
        send_catalog_query(now_us);
        return;
    }
    // A slow front may legitimately stream for minutes. Judge the stream by its
    // progress, not by a fixed wall-clock cap, and give up without re-querying
    // once it stalls: a second stream would only compete with live orders.
    if (cat_state_ == 1) {
        const int64_t last = cat_row_us_ > cat_sent_us_ ? cat_row_us_ : cat_sent_us_;
        if (now_us - last >= 30000000 || now_us - cat_sent_us_ >= 300000000) catalog_abandon(now_us);
    }
}

void CtpTdClient::OnRspQryInstrument(CThostFtdcInstrumentField* pInstrument, CThostFtdcRspInfoField* pRspInfo,
                                     int nRequestID, bool bIsLast) {
    if (cat_state_ != 1 || nRequestID != cat_req_) return;
    if (pRspInfo && pRspInfo->ErrorID != 0) {
        say_err(log_, "RspQryInstrument", pRspInfo->ErrorID, pRspInfo->ErrorMsg);
        catalog_failed(wall_us());
        return;
    }
    if (pInstrument && catalog_ && pInstrument->InstrumentID[0]) {
        cat_row_us_ = wall_us();
        if (!cat_open_) {
            catalog_->begin();
            cat_open_ = 1;
            if (log_) log_->log(2, lit("[td] catalog first row "), pInstrument->InstrumentID);
        }
        CatalogEntry e{};
        copy_text(e.code, sizeof e.code, pInstrument->InstrumentID);
        catalog_text(e.name, sizeof e.name, pInstrument->InstrumentName);
        copy_text(e.product, sizeof e.product, pInstrument->ProductID);
        copy_text(e.exchange, sizeof e.exchange, pInstrument->ExchangeID);
        const double tick = pInstrument->PriceTick;
        e.tick4 = (tick > 0.0 && tick < 1000000.0) ? static_cast<int32_t>(tick * 10000.0 + 0.5) : 0;
        e.mult = pInstrument->VolumeMultiple;
        e.klass = map_product_class(pInstrument->ProductClass);
        if (e.klass == kCatOption) {
            copy_text(e.underlying, sizeof e.underlying, pInstrument->UnderlyingInstrID);
            copy_text(e.expiry, sizeof e.expiry, pInstrument->ExpireDate);
            const double strike = pInstrument->StrikePrice;
            e.strike4 = (strike > 0.0 && strike < 100000000.0) ? static_cast<int32_t>(strike * 10000.0 + 0.5) : 0;
            if (pInstrument->OptionsType == THOST_FTDC_CP_CallOptions) e.opt_type = 1;
            else if (pInstrument->OptionsType == THOST_FTDC_CP_PutOptions) e.opt_type = 2;
        }
        (void)catalog_->add(e);
    }
    if (bIsLast) {
        const int64_t now = wall_us();
        const uint32_t n = catalog_ ? catalog_->count() : 0;
        if (log_) log_->log(2, lit("[td] catalog reply last n="), static_cast<int>(n));
        if (cat_open_ && n > 0) {
            catalog_->finish();
            cat_state_ = 2;
            cat_open_ = 0;
            if (log_)
                log_->log(2, lit("[td] instrument catalog ready n="), static_cast<int>(n), lit(" dropped="),
                          static_cast<int>(catalog_->dropped()));
        } else {
            catalog_failed(now);
        }
    }
}

} // namespace pitlane
