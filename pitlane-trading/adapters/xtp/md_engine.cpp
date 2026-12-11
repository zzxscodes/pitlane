#include "md_engine.hpp"

#include "pitlane/time/cycle.hpp"
#include "pitlane/util/textutil.hpp"
#include "pitlane/util/wirelog.hpp"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

namespace pitlane {
using namespace XTPX::API;
static_assert(kBookLevels == kMarketDepth && kBookLevels == kLadderRungs, "one ten-rung book");
namespace {

void say_i(WireLog* log, int level, const char* text, int v) noexcept {
    if (log) log->log(level, lit(text), v);
}

void say_err(WireLog* log, const char* text, int id, const char* msg) noexcept {
    char utf[320];
    utf[0] = 0;
    if (msg && msg[0] && !gbk_to_utf8(msg, std::strlen(msg), utf, sizeof utf)) std::snprintf(utf, sizeof utf, "%s", msg);
    if (log) log->log(0, lit(text), id, lit(" "), utf);
}

int64_t now_us() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
}

int64_t mono_now_us() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
}

} // namespace

XtpMdEngine::XtpMdEngine(Account acct, trading::XtpCfg cfg) : acct_(std::move(acct)), cfg_(std::move(cfg)) {}

XtpMdEngine::~XtpMdEngine() { post_run(); }

bool XtpMdEngine::set_up() {
    if (!collector_ && !MdEngine::set_up()) return false;
    pending_sub_.clear();
    inst_ = InstMap{};
    for (std::size_t i = 0; i < acct_.instruments.size(); ++i) {
        char ticker[16];
        trading::xtp_normalize_ticker(acct_.instruments[i].c_str(), ticker, sizeof ticker);
        if (!ticker[0]) continue;
        pending_sub_.emplace_back(ticker);
        const uint32_t nm = i < acct_.instrument_names.size() ? acct_.instrument_names[i]
                                                              : static_cast<uint32_t>(i + 1);
        if (!inst_.add(ticker, nm)) return false;
    }
    base_n_ = static_cast<uint32_t>(inst_.n);
    if (seats_) {
        for (int i = 0; i < inst_.n; ++i) seats_->add(inst_.name[i], inst_.code[i]);
    }
    hops_.set_budget(kHopWireIn, 2000);
    hops_.set_budget(kHopDecode, 4000);
    hops_.set_budget(kHopBook, 4000);
    hops_.set_budget(kHopSignal, 4000);
    hops_.set_total_budget(16000);
#ifdef PITLANE_LATENCY_PROBES
    scale_ok_ = cycle_warm(scale_, 10);
#endif
    (void)fan_.add(this, &XtpMdEngine::live_snap, &XtpMdEngine::live_print);
    return !pending_sub_.empty();
}

void XtpMdEngine::pre_run() {
    api_ = XTPX::API::QuoteApi::CreateQuoteApi(static_cast<uint8_t>(cfg_.md_client_id), acct_.flow_md_dir.c_str(),
                                               static_cast<XTPX::API::XTP_LOG_LEVEL>(cfg_.log_level), false);
    if (!api_) {
        if (log_) log_->log(0, lit("[md] CreateQuoteApi failed"));
        failed_.store(true, std::memory_order_release);
        request_stop();
        return;
    }
    api_->RegisterSpi(this);
    if (!api_->SetConfigFile(cfg_.md_config.c_str())) {
        if (log_) log_->log(0, lit("[md] SetConfigFile failed path="), cfg_.md_config.c_str());
    }
    const int rc = api_->Login(cfg_.md_ip.c_str(), cfg_.md_port, cfg_.fund_account.c_str(), cfg_.password.c_str(),
                               XTP_PROTOCOL_TCP, cfg_.local_ip.empty() ? nullptr : cfg_.local_ip.c_str());
    if (rc != 0) {
        XTPX::API::XTPRI* err = api_->GetApiLastError();
        failed_.store(true, std::memory_order_release);
        if (err) say_err(log_, "[md] login fail id=", err->error_id, err->error_msg);
        else if (log_) log_->log(0, lit("[md] login fail rc="), rc);
        request_stop();
        return;
    }
    logged_in_.store(true, std::memory_order_release);
    if (log_) {
        log_->log(2, lit("[md] login ok ip="), cfg_.md_ip.c_str(), lit(" port="), cfg_.md_port, lit(" api="),
                  api_->GetApiVersion() ? api_->GetApiVersion() : "");
    }
    subscribe_initial();
}

void XtpMdEngine::post_run() {
    if (!api_) return;
    if (logged_in_.load(std::memory_order_acquire)) api_->Logout();
    api_->RegisterSpi(nullptr);
    api_->Release();
    api_ = nullptr;
    logged_in_.store(false, std::memory_order_release);
}

bool XtpMdEngine::sub_codes(const std::vector<std::string>& codes, bool unsubscribe) noexcept {
    if (!api_ || !logged_in_.load(std::memory_order_acquire)) return false;
    bool ok = true;
    for (uint32_t ex : {static_cast<uint32_t>(XTP_EXCHANGE_SH), static_cast<uint32_t>(XTP_EXCHANGE_SZ)}) {
        std::vector<std::string> group;
        for (const auto& code : codes) {
            if (trading::xtp_exchange_of(code.c_str()) == ex) group.push_back(code);
        }
        if (group.empty()) continue;
        std::vector<char*> ptrs;
        ptrs.reserve(group.size());
        for (auto& s : group) ptrs.push_back(s.data());
        const int rc = unsubscribe ? api_->UnSubscribeMarketData(ptrs.data(), static_cast<int>(ptrs.size()), ex)
                                   : api_->SubscribeMarketData(ptrs.data(), static_cast<int>(ptrs.size()), ex);
        if (rc != 0) {
            ok = false;
            if (XTPX::API::XTPRI* err = api_->GetApiLastError())
                say_err(log_, unsubscribe ? "[md] unsubscribe fail id=" : "[md] subscribe fail id=", err->error_id,
                        err->error_msg);
        } else if (log_) {
            log_->log(2, unsubscribe ? lit("[md] unsubscribe n=") : lit("[md] subscribe n="),
                      static_cast<int>(group.size()), lit(" ex="), trading::xtp_exchange_name(ex));
        }
    }
    for (const auto& code : codes) {
        if (trading::xtp_exchange_of(code.c_str()) == XTP_EXCHANGE_UNKNOWN) {
            ok = false;
            if (log_) log_->log(1, lit("[md] unsupported stock exchange for "), code.c_str());
        }
    }
    return ok;
}

bool XtpMdEngine::sub_one(const char* code, bool unsubscribe) noexcept {
    if (!api_ || !code || !code[0]) return false;
    std::string ticker(code);
    std::vector<std::string> one;
    one.push_back(std::move(ticker));
    return sub_codes(one, unsubscribe);
}

void XtpMdEngine::subscribe_initial() noexcept {
    if (pending_sub_.empty()) return;
    (void)sub_codes(pending_sub_, false);
    std::vector<std::string> dyn_codes;
    dyn_guard();
    for (int i = 0; i < kDynSlots; ++i) {
        if (dyn_[i].state == 1) dyn_codes.emplace_back(dyn_[i].code);
    }
    dyn_unguard();
    if (!dyn_codes.empty()) (void)sub_codes(dyn_codes, false);
}

bool XtpMdEngine::subscribe(const char* const* codes, int n) {
    pending_sub_.clear();
    inst_ = InstMap{};
    for (int i = 0; i < n; ++i) {
        if (!codes[i] || !codes[i][0]) continue;
        char ticker[16];
        trading::xtp_normalize_ticker(codes[i], ticker, sizeof ticker);
        if (!ticker[0]) continue;
        pending_sub_.emplace_back(ticker);
        if (!inst_.add(ticker, static_cast<uint32_t>(pending_sub_.size()))) return false;
    }
    if (!api_ || !logged_in_.load(std::memory_order_acquire) || pending_sub_.empty()) return true;
    return sub_codes(pending_sub_, false);
}

bool XtpMdEngine::request_subscribe(const char* code) noexcept {
    if (!code || !code[0] || !api_ || !logged_in_.load(std::memory_order_acquire)) return false;
    char one_code[32];
    trading::xtp_normalize_ticker(code, one_code, sizeof one_code);
    if (!one_code[0]) return false;
    if (seats_ && seats_->find_name(one_code) != 0) return true;
    const std::size_t len = std::strlen(one_code);

    uint32_t name = 0;
    dyn_guard();
    int slot = dyn_find(one_code);
    if (slot >= 0) {
        name = dyn_[slot].name;
        dyn_[slot].state = 1;
        dyn_[slot].free_at_us = 0;
        dyn_unguard();
        if (seats_) seats_->add(name, one_code);
        const bool ok = sub_one(one_code, false);
        if (log_) log_->log(2, lit("[md] upstream resubscribe "), one_code, lit(" name="), static_cast<int>(name));
        return ok;
    }
    for (int i = 0; i < kDynSlots; ++i) {
        if (dyn_[i].state != 0) continue;
        name = (acct_.dyn_name_base ? acct_.dyn_name_base : base_n_ + 1u) + static_cast<uint32_t>(i);
        if (name > static_cast<uint32_t>(kMaxNames)) break;
        DynSlot& d = dyn_[i];
        std::memcpy(d.code, one_code, len + 1);
        d.name = name;
        d.state = 1;
        d.installed = 0;
        d.free_at_us = 0;
        slot = i;
        break;
    }
    dyn_unguard();
    if (slot < 0 || name == 0) return false;
    if (seats_) seats_->add(name, one_code);
    const bool ok = sub_one(one_code, false);
    if (log_) log_->log(2, lit("[md] upstream subscribe "), one_code, lit(" name="), static_cast<int>(name));
    return ok;
}

bool XtpMdEngine::request_unsubscribe(const char* code) noexcept {
    if (!code || !code[0] || !api_) return false;
    char one_code[32];
    trading::xtp_normalize_ticker(code, one_code, sizeof one_code);
    if (!one_code[0]) return false;
    uint32_t name = 0;
    dyn_guard();
    const int slot = dyn_find(one_code);
    if (slot < 0 || dyn_[slot].state != 1) {
        dyn_unguard();
        return false;
    }
    name = dyn_[slot].name;
    dyn_unguard();

    if (logged_in_.load(std::memory_order_acquire) && !sub_one(one_code, true)) {
        if (log_) log_->log(1, lit("[md] upstream unsubscribe rejected "), one_code);
        return false;
    }
    dyn_guard();
    for (int i = 0; i < kDynSlots; ++i) {
        if (dyn_[i].state == 1 && dyn_[i].name == name && std::strcmp(dyn_[i].code, one_code) == 0) {
            dyn_[i].state = 2;
            dyn_[i].free_at_us = now_us() + kRetireGraceUs;
            break;
        }
    }
    dyn_unguard();
    if (seats_) seats_->remove(name);
    if (log_) log_->log(2, lit("[md] upstream unsubscribe "), one_code, lit(" name="), static_cast<int>(name));
    return true;
}

bool XtpMdEngine::request_unsubscribe_name(uint32_t name) noexcept {
    if (name == 0) return false;
    dyn_guard();
    const char* code = nullptr;
    for (int i = 0; i < kDynSlots; ++i) {
        if (dyn_[i].state == 1 && dyn_[i].name == name) {
            code = dyn_[i].code;
            break;
        }
    }
    char one_code[32];
    one_code[0] = 0;
    if (code) std::snprintf(one_code, sizeof one_code, "%s", code);
    dyn_unguard();
    return one_code[0] ? request_unsubscribe(one_code) : false;
}

void XtpMdEngine::expire_retired(int64_t now_us) noexcept {
    dyn_guard();
    for (int i = 0; i < kDynSlots; ++i) {
        DynSlot& d = dyn_[i];
        if (d.state != 2 || now_us < d.free_at_us) continue;
        if (d.installed) (void)inst_.remove(d.code);
        d.installed = 0;
        d.state = 0;
        d.code[0] = 0;
        d.free_at_us = 0;
    }
    dyn_unguard();
}

void XtpMdEngine::apply_dynamic_subs() noexcept {
    dyn_guard();
    for (int i = 0; i < kDynSlots; ++i) {
        DynSlot& d = dyn_[i];
        if (d.state != 1 || d.installed) continue;
        (void)inst_.add(d.code, d.name);
        d.installed = 1;
    }
    dyn_unguard();
}

void XtpMdEngine::OnDisconnected(int reason) {
    logged_in_.store(false, std::memory_order_release);
    say_i(log_, 1, "[md] disconnected reason=", reason);
}

void XtpMdEngine::OnError(XTPX::API::XTPRI* error_info) {
    if (error_info) say_err(log_, "[md] error id=", error_info->error_id, error_info->error_msg);
}

void XtpMdEngine::OnSubMarketData(XTPX::API::XTPST* ticker, XTPX::API::XTPRI* error_info, bool is_last) {
    if (error_info && error_info->error_id != 0) {
        say_err(log_, "[md] sub fail id=", error_info->error_id, error_info->error_msg);
        return;
    }
    if (ticker && log_)
        log_->log(2, lit("[md] subscribed "), ticker->ticker, lit(" ex="), trading::xtp_exchange_name(ticker->exchange_id),
                  lit(" last="), is_last ? 1 : 0);
}

void XtpMdEngine::OnDepthMarketData(XTPX::API::XTPMD* market_data, int64_t bid1_qty[], int32_t bid1_count,
                                    int32_t max_bid1_count, int64_t ask1_qty[], int32_t ask1_count,
                                    int32_t max_ask1_count) {
    (void)bid1_qty;
    (void)bid1_count;
    (void)max_bid1_count;
    (void)ask1_qty;
    (void)ask1_count;
    (void)max_ask1_count;
    if (!market_data || (!desk() && !collector_)) return;
    apply_dynamic_subs();
    const int64_t recv_mono = mono_now_us();

    uint64_t t0 = 0;
#ifdef PITLANE_LATENCY_PROBES
    uint64_t t1 = 0;
    uint64_t t2 = 0;
    uint64_t t3 = 0;
    (void)cycles_ordered(t0);
#endif

    char ticker[16];
    trading::xtp_normalize_ticker(market_data->ticker, ticker, sizeof ticker);
    const uint32_t name = inst_.find(ticker);
    if (name == 0) return;

    RawFrame raw;
    DepthSnap s;
    const bool ok = trading::xtp_decode_md(*market_data, raw, s);
#ifdef PITLANE_LATENCY_PROBES
    (void)cycles_ordered(t1);
    if (scale_ok_) {
        hops_.note(kHopWireIn, ns_of(t0, t1));
        hops_.note(kHopDecode, 0);
    }
#endif
    if (!ok) {
        ++decode_err_;
        publish_live(now_us());
        return;
    }
    s.name = name;
    s.local_us = now_us();

    DepthEvent ev = kDepthOk;
    if (DepthBook* book = books_.ensure(name)) (void)book->apply(s, &ev);
    ++decoded_;
    const int pi = static_cast<int>(name) - 1;
    if (pi >= 0 && pi < kMaxNames) last_ev_[pi] = static_cast<uint8_t>(ev);
#ifdef PITLANE_LATENCY_PROBES
    (void)cycles_ordered(t2);
    if (scale_ok_) hops_.note(kHopBook, ns_of(t1, t2));
#endif

    PrintEvent prints[kPrintsPerSnap];
    int np = 0;
    if (pi >= 0 && pi < kMaxNames) np = prints_[pi].on_snap(s, prints, kPrintsPerSnap);
    (void)fan_.publish(s, prints, np);
    publish_live(s.local_us);
#ifdef PITLANE_LATENCY_PROBES
    (void)cycles_ordered(t3);
    if (scale_ok_) {
        hops_.note(kHopSignal, ns_of(t2, t3));
        hops_.note_total(ns_of(t0, t3));
    }
#endif

    if (raw_fn_) raw_fn_(raw_user_, raw, s, prints, np, recv_mono);
    if (!desk()) return;

    (void)write_ladder([&](LadderNote& d) noexcept {
        d = LadderNote{};
        d.name = s.name;
        d.n_bid = s.n_bid;
        d.n_ask = s.n_ask;
        d.phase = s.status == kBookAuction ? static_cast<uint8_t>(MarketPhase::Call)
                  : s.status == kBookNoQuote ? static_cast<uint8_t>(MarketPhase::Halted)
                                            : static_cast<uint8_t>(MarketPhase::Continuous);
        d.exch_us = s.exch_us;
        d.local_us = s.local_us;
        d.last_px = s.last_px;
        d.last_qty = s.last_qty;
        d.volume = s.volume;
        d.turnover = s.turnover;
        d.open_interest = s.open_interest;
        d.upper_limit = s.upper_limit;
        d.lower_limit = s.lower_limit;
        d.pre_close = s.pre_close;
        d.open_px = s.open_px;
        d.high_px = s.high_px;
        d.low_px = s.low_px;
        const int nb = s.n_bid < kLadderRungs ? static_cast<int>(s.n_bid) : kLadderRungs;
        const int na = s.n_ask < kLadderRungs ? static_cast<int>(s.n_ask) : kLadderRungs;
        for (int i = 0; i < nb; ++i) {
            d.bid[i].px = s.bid[i].px;
            d.bid[i].qty = s.bid[i].qty;
        }
        for (int i = 0; i < na; ++i) {
            d.ask[i].px = s.ask[i].px;
            d.ask[i].qty = s.ask[i].qty;
        }
    });

    Quote q{};
    q.name = name;
    q.bid_px = s.n_bid > 0 ? s.bid[0].px : 0;
    q.ask_px = s.n_ask > 0 ? s.ask[0].px : 0;
    q.bid_qty = s.n_bid > 0 ? s.bid[0].qty : 0;
    q.ask_qty = s.n_ask > 0 ? s.ask[0].qty : 0;
    q.last_px = s.last_px;
    q.exch_us = s.exch_us;
    q.local_us = s.local_us;
    if (publish_desk_quotes && !write_quote(q)) return;
    if (tick_fn_) tick_fn_(tick_user_, name, q, t0);
}

bool XtpMdEngine::live_snap(void* user, const DepthSnap& s) noexcept {
    static_cast<XtpMdEngine*>(user)->mark_hot(s.name);
    return true;
}

bool XtpMdEngine::live_print(void* user, const PrintEvent& p) noexcept {
    static_cast<XtpMdEngine*>(user)->push_print(p);
    return true;
}

void XtpMdEngine::mark_hot(uint32_t name) noexcept {
    int at = -1;
    for (int i = 0; i < hot_n_; ++i) {
        if (hot_[i] == name) {
            at = i;
            break;
        }
    }
    if (at < 0) {
        if (hot_n_ < kMarketBooks) {
            at = hot_n_++;
        } else {
            at = kMarketBooks - 1;
        }
    }
    for (int i = at; i > 0; --i) hot_[i] = hot_[i - 1];
    hot_[0] = name;
}

void XtpMdEngine::push_print(const PrintEvent& p) noexcept {
    ring_[ring_head_] = p;
    ring_head_ = (ring_head_ + 1) % static_cast<uint32_t>(kPrintRing);
    if (ring_n_ < static_cast<uint32_t>(kPrintRing)) ++ring_n_;
    ++print_total_;
}

void XtpMdEngine::publish_live(int64_t stamp_us) noexcept {
    MarketSnap s{};
    s.stamp_us = stamp_us;
    s.decoded = decoded_;
    s.decode_err = decode_err_;
    s.prints = print_total_;
    s.books = static_cast<uint32_t>(books_.count());
    s.fan_sinks = static_cast<uint32_t>(fan_.count());
    for (int i = 0; i < books_.count(); ++i) {
        const BookStats& st = books_.at(i).stats();
        s.stale += st.stale;
        s.crossed += st.crossed;
        s.rebuilds += st.rebuilds;
    }
    int slot = 0;
    const uint32_t focus = focus_.load(std::memory_order_relaxed);
    auto fill = [&](MarketBook& d, uint32_t nm) {
        const DepthBook* b = books_.find(nm);
        if (!b) return;
        BookView v{};
        b->copy(v);
        d.name = v.name;
        d.status = v.status;
        d.levels = v.n_bid > v.n_ask ? v.n_bid : v.n_ask;
        d.event = nm >= 1 && nm <= static_cast<uint32_t>(kMaxNames) ? last_ev_[nm - 1]
                                                                    : static_cast<uint8_t>(kMarketBookOk);
        d.exch_us = v.exch_us;
        d.last_px = v.last_px;
        d.upper_limit = v.upper_limit;
        d.lower_limit = v.lower_limit;
        d.pre_close = v.pre_close;
        for (int k = 0; k < kMarketDepth; ++k) {
            d.bid[k] = MarketLevel{v.bid[k].px, v.bid[k].qty};
            d.ask[k] = MarketLevel{v.ask[k].px, v.ask[k].qty};
        }
        const BookStats& st = b->stats();
        d.snaps = st.snaps;
        d.updates = st.updates;
        d.rebuilds = st.rebuilds;
        d.stale = st.stale;
        d.crossed = st.crossed;
        d.imbalance_ppm = b->imbalance_ppm();
    };
    if (focus != 0 && books_.find(focus)) {
        fill(s.book[slot], focus);
        ++slot;
    }
    for (int i = 0; i < hot_n_ && slot < kMarketBooks; ++i) {
        if (hot_[i] == focus) continue;
        fill(s.book[slot], hot_[i]);
        ++slot;
    }
    s.print_n = ring_n_ < static_cast<uint32_t>(kMarketPrints) ? ring_n_ : static_cast<uint32_t>(kMarketPrints);
    for (uint32_t i = 0; i < s.print_n; ++i) {
        const uint32_t at = (ring_head_ + static_cast<uint32_t>(kPrintRing) - 1 - i) %
                            static_cast<uint32_t>(kPrintRing);
        const PrintEvent& p = ring_[at];
        MarketPrint& d = s.print[i];
        d.name = p.name;
        d.aggressor = p.aggressor;
        d.exch_us = p.exch_us;
        d.px = p.px;
        d.qty = p.qty;
        d.volume = p.volume;
    }
    live_.publish(s);
}

} // namespace pitlane
