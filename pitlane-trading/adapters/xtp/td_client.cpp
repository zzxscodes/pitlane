#include "td_client.hpp"

#include "pitlane/desk/codec.hpp"
#include "pitlane/util/textutil.hpp"
#include "pitlane/util/wirelog.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <utility>

namespace pitlane {
using namespace XTPX::API;

namespace {

constexpr int64_t kQryGapUs = 1050000;
constexpr int64_t kQryAwaitUs = 5000000;
// XTP returns this on an empty query result (no orders/trades/positions in the
// requested range); it is a successful zero-row answer, not a failure.
constexpr int kXtpQueryEmpty = 11000350;

[[maybe_unused]] uint64_t to_ns(const CycleScale* scale, uint64_t cycles) noexcept {
    if (!scale) return 0;
    uint64_t ns = 0;
    if (!scale_ns(*scale, cycles, ns)) return 0;
    return ns;
}

void say_i(WireLog* log, int level, const char* text, int v) noexcept {
    if (log) log->log(level, lit(text), v);
}

void say_err(WireLog* log, const char* what, int id, const char* msg) noexcept {
    if (log) log->log(0, lit("[td] "), what, lit(" id="), id, lit(" "), msg ? msg : "");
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

void xid_text(uint64_t id, char* out, std::size_t cap) noexcept {
    if (out && cap) std::snprintf(out, cap, "%llu", static_cast<unsigned long long>(id));
}

uint64_t parse_xid(const char* text) noexcept {
    if (!text || !text[0]) return 0;
    return std::strtoull(text, nullptr, 10);
}

const char* market_name(uint32_t market) noexcept {
    switch (market) {
        case XTP_MKT_SH_A: return "SH";
        case XTP_MKT_SZ_A: return "SZ";
        case XTP_MKT_BJ_A: return "BJ";
        default: return "";
    }
}

int32_t today_day() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tmv {};
    localtime_r(&ts.tv_sec, &tmv);
    return (tmv.tm_year + 1900) * 10000 + (tmv.tm_mon + 1) * 100 + tmv.tm_mday;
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

} // namespace

XtpTdClient::XtpTdClient(Account acct, trading::XtpCfg cfg) : acct_(std::move(acct)), cfg_(std::move(cfg)) {}

XtpTdClient::~XtpTdClient() { stop(); }

bool XtpTdClient::start() {
    recovered_.store(false, std::memory_order_release);
    rec_failed_.store(false, std::memory_order_release);
    rec_phase_.store(kRecIdle);
    rec_fail_count_ = 0;
    rec_escalated_ = false;
    ledger_seen_ = 0;
    failed_.store(false, std::memory_order_release);
    ready_.store(false, std::memory_order_release);
    for (int i = 0; i < kQry; ++i) qry_[i] = PendQry{};
    reset_ledger(ledger_assets_);
    reset_ledger(ledger_positions_);
    ledger_asset_turn_ = true;
    for (int i = 0; i < kLive; ++i) {
        live_used_[i] = 0;
        live_accepted_[i] = 0;
    }
    if (catalog_) cat_state_ = catalog_->ready() ? 2 : 0;

    if (!index_.is_open()) {
        std::snprintf(index_path_, sizeof index_path_, "%s/orders.idx", acct_.work_dir.c_str());
        if (!index_.open(index_path_, true)) {
            index_broken_.store(true, std::memory_order_release);
            if (log_) log_->log(0, lit("[td] live order index open failed "), index_path_);
            rec_cancel_orphans_ = false;
        }
    }
    api_ = TraderApi::CreateTraderApi(static_cast<uint8_t>(cfg_.client_id), acct_.flow_td_dir.c_str(),
                                      static_cast<XTP_LOG_LEVEL>(cfg_.log_level));
    if (!api_) {
        failed_.store(true, std::memory_order_release);
        return false;
    }
    api_->RegisterSpi(this);
    if (!cfg_.auth_key.empty()) api_->SetSoftwareKey(cfg_.auth_key.c_str());
    api_->SetHeartBeatInterval(15);
    api_->SubscribePublicTopic(static_cast<XTP_TE_RESUME_TYPE>(XTP_TERT_QUICK));
    session_id_ = api_->Login(cfg_.td_ip.c_str(), cfg_.td_port, cfg_.fund_account.c_str(), cfg_.password.c_str(),
                              XTP_PROTOCOL_TCP, cfg_.local_ip.empty() ? nullptr : cfg_.local_ip.c_str());
    if (session_id_ == 0) {
        XTPRI* err = api_->GetApiLastError();
        if (err) say_err(log_, "login fail", err->error_id, err->error_msg);
        else if (log_) log_->log(0, lit("[td] login failed"));
        failed_.store(true, std::memory_order_release);
        api_->RegisterSpi(nullptr);
        api_->Release();
        api_ = nullptr;
        return false;
    }
    ready_.store(true, std::memory_order_release);
    trading_day_ = parse_day(api_->GetTradingDay());
    if (trading_day_ == 0) trading_day_ = today_day();
    if (log_) {
        log_->log(2, lit("[td] login ok ip="), cfg_.td_ip.c_str(), lit(" port="), cfg_.td_port, lit(" day="),
                  trading_day_, lit(" api="), api_->GetApiVersion() ? api_->GetApiVersion() : "");
    }
    begin_recovery();
    return true;
}

void XtpTdClient::stop() {
    if (!api_) return;
    if (session_id_ != 0) api_->Logout(session_id_);
    api_->RegisterSpi(nullptr);
    api_->Release();
    api_ = nullptr;
    session_id_ = 0;
    ready_.store(false, std::memory_order_release);
    recovered_.store(false, std::memory_order_release);
    rec_phase_.store(kRecIdle);
    ledger_seen_ = 0;
    for (int i = 0; i < kQry; ++i) qry_[i] = PendQry{};
    reset_ledger(ledger_assets_);
    reset_ledger(ledger_positions_);
    for (int i = 0; i < kLive; ++i) {
        live_used_[i] = 0;
        live_accepted_[i] = 0;
    }
}

void XtpTdClient::bind_inst(const InstMap& map) noexcept {
    name_n_ = map.n < InstMap::kMax ? map.n : InstMap::kMax;
    for (int i = 0; i < name_n_; ++i) {
        name_id_[i] = map.name[i];
        std::memcpy(name_code_[i], map.code[i], 32);
    }
    load_adapter_session_overrides(phase_cache_, acct_.work_dir.c_str());
}

void XtpTdClient::note_t0(uint64_t tag, uint64_t t0_cycles, int64_t t0_us, uint64_t local_ns) noexcept {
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

int XtpTdClient::find_t0(uint64_t tag) const noexcept {
    for (int i = 0; i < kLive; ++i) {
        if (t0_used_[i] && t0_slot_[i].tag == tag) return i;
    }
    return -1;
}

int XtpTdClient::find_live(int ref) const noexcept {
    for (int i = 0; i < kLive; ++i) {
        if (live_used_[i] && live_ref_[i] == ref) return i;
    }
    return -1;
}

// XTP may report an update for an adopted order (or its cancel leg) with
// order_client_id = 0; fall back to the counter order id on the live slot.
int XtpTdClient::find_live_any(int ref, uint64_t xtp_id, uint64_t cancel_id) const noexcept {
    if (ref != 0) {
        const int i = find_live(ref);
        if (i >= 0) return i;
    }
    if (xtp_id == 0 && cancel_id == 0) return -1;
    for (int i = 0; i < kLive; ++i) {
        if (!live_used_[i]) continue;
        const uint64_t oid = parse_xid(live_slot_[i].sys_id);
        if (oid != 0 && (oid == xtp_id || oid == cancel_id)) return i;
    }
    return -1;
}

bool XtpTdClient::find_tag(int ref, uint64_t& tag, uint32_t& name) const noexcept {
    const int i = find_live(ref);
    if (i >= 0) {
        tag = live_slot_[i].tag;
        name = live_slot_[i].name;
        return true;
    }
    for (int k = 0; k < kRecent; ++k) {
        if (recent_[k].ref != ref) continue;
        tag = recent_[k].tag;
        name = recent_[k].name;
        return true;
    }
    return false;
}

void XtpTdClient::finish_ref(int ref) noexcept {
    const int i = find_live(ref);
    if (i >= 0) {
        live_used_[i] = 0;
        live_accepted_[i] = 0;
    }
}

void XtpTdClient::remember_live(const LiveOrder& lo) noexcept {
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
        live_accepted_[slot] = 0;
    }
    recent_[recent_pos_] = RecentRef{lo.order_ref, 0, 0, lo.tag, lo.name};
    recent_pos_ = (recent_pos_ + 1) % static_cast<uint32_t>(kRecent);
}

int32_t XtpTdClient::parse_day(const char* text) const noexcept {
    if (!text) return 0;
    int32_t v = 0;
    for (int i = 0; i < 8; ++i) {
        if (text[i] < '0' || text[i] > '9') return 0;
        v = v * 10 + (text[i] - '0');
    }
    return v;
}

uint32_t XtpTdClient::name_of(const char* code) const noexcept {
    if (!code) return 0;
    char ticker[16];
    trading::xtp_normalize_ticker(code, ticker, sizeof ticker);
    if (seats_) {
        const uint32_t id = seats_->find_name(ticker);
        if (id != 0) return id;
    }
    for (int i = 0; i < name_n_; ++i) {
        if (std::strcmp(name_code_[i], ticker) == 0) return name_id_[i];
    }
    return 0;
}

const char* XtpTdClient::code_of(uint32_t name) const noexcept {
    if (seats_) {
        const char* c = seats_->find_code(name);
        if (c && c[0]) return c;
    }
    for (int i = 0; i < name_n_; ++i) {
        if (name_id_[i] == name) return name_code_[i];
    }
    return nullptr;
}

int XtpTdClient::qry_find(int id) const noexcept {
    for (int i = 0; i < kQry; ++i) {
        if (qry_[i].id == id) return i;
    }
    return -1;
}

int XtpTdClient::qry_open(uint8_t kind, const QueryNote& note) noexcept {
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

void XtpTdClient::qry_reply(int id, int64_t value) noexcept {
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

void XtpTdClient::qry_expire(int64_t now_us) noexcept {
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

void XtpTdClient::index_update(uint64_t tag, int rec_row, uint8_t state, int64_t px, const char* exchange,
                               uint64_t order_xtp_id, int64_t now_us) noexcept {
    if (!index_.is_open()) return;
    trading_recovery::LiveOrderRec row{};
    const bool have = rec_row >= 0 && index_.get_at(rec_row, row) && row.tag == tag;
    if (!have) {
        row = trading_recovery::LiveOrderRec{};
        if (!index_.get(tag, row)) return;
    }
    if (state != 0) row.state = state;
    if (px > 0) row.px = px;
    if (exchange && exchange[0]) std::snprintf(row.exchange, sizeof row.exchange, "%s", exchange);
    if (order_xtp_id != 0) xid_text(order_xtp_id, row.sys_id, sizeof row.sys_id);
    row.updated_us = now_us;
    if (have && rec_row >= 0) (void)index_.put_at(rec_row, row);
    else (void)index_.put(row);
}

int XtpTdClient::index_put(LiveOrder& lo, uint8_t state, int64_t filled, int64_t px, int64_t now_us) noexcept {
    if (!index_.is_open()) return -1;
    trading_recovery::LiveOrderRec r{};
    r.tag = lo.tag;
    r.px = px;
    r.qty = lo.qty;
    r.filled = filled;
    r.updated_us = now_us;
    r.order_ref = lo.order_ref;
    r.front_id = 0;
    r.session_id = 0;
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

void XtpTdClient::index_mark(uint64_t tag, uint8_t state, int64_t filled, int64_t px, int64_t now_us) noexcept {
    if (!index_.is_open()) return;
    trading_recovery::LiveOrderRec r{};
    if (!index_.get(tag, r)) return;
    r.state = state;
    r.filled = filled;
    if (px > 0) r.px = px;
    r.updated_us = now_us;
    (void)index_.put(r);
}

bool XtpTdClient::publish_denied(const Intent& in, Why why, int64_t now_us) noexcept {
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

void XtpTdClient::add_ledger_asset(const XTPQueryAssetRsp& r, int64_t stamp_us) noexcept {
    if (ledger_assets_.asset_n >= 8) return;
    LedgerAsset& a = ledger_assets_.assets[ledger_assets_.asset_n++];
    a = LedgerAsset{};
    a.tier = static_cast<uint8_t>(LedgerTier::Trader);
    a.acct = ledger_acct_;
    const int64_t cash = yuan(r.total_asset);
    a.initial_equity = cash;
    a.static_equity = cash;
    a.dynamic_equity = cash;
    a.total_cash = cash;
    a.available_cash = yuan(r.buying_power);
    a.frozen_cash = yuan(r.withholding_amount);
    a.accumulated_fee = yuan(r.fund_buy_fee + r.fund_sell_fee);
    a.intraday_fee = a.accumulated_fee;
    a.asset_balance = cash;
    a.send_us = stamp_us;
    a.stamp_us = stamp_us;
}

void XtpTdClient::add_ledger_position(const XTPQueryStkPositionRsp& r, int64_t stamp_us) noexcept {
    char ticker[16];
    trading::xtp_normalize_ticker(r.ticker, ticker, sizeof ticker);
    const uint32_t name = name_of(ticker);
    // XTP has no catalog query, so holdings outside the configured seats cannot
    // be named; skip them rather than letting a full-market book evict seats.
    if (name == 0) return;
    const uint8_t dir = static_cast<uint8_t>(LedgerSide::Long);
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
    const int64_t total = r.total_qty > 0 ? r.total_qty : 0;
    const int64_t yday = r.yesterday_position > 0 ? r.yesterday_position : 0;
    const int64_t sellable = r.sellable_qty > 0 ? r.sellable_qty : 0;
    p.total += total;
    p.initial_yesterday += yday;
    p.left_yesterday += yday;
    p.sellable += sellable;
    if (total > sellable) p.frozen += total - sellable;
    p.yesterday_buy += yday;
    if (total > yday) p.today_buy += total - yday;
    const int64_t avg_px = price4(r.avg_price);
    const int64_t profit_px = price4(r.profit_price);
    if (avg_px > 0) {
        p.avg_open_px = avg_px;
        if (p.cost_px <= 0) p.cost_px = avg_px;
        if (p.last_px <= 0) p.last_px = avg_px;
    }
    if (profit_px > 0) p.cost_px = profit_px;
    ledger_positions_.cost[i] += r.avg_price * static_cast<double>(total);
    ledger_positions_.open_cost[i] += r.avg_price * static_cast<double>(total);
    p.margin += yuan(r.margin);
    p.unrealized_pnl += yuan(r.unrealized_pnl);
    p.position_pnl += yuan(r.unrealized_pnl);
    p.stamp_us = stamp_us;
}

void XtpTdClient::emit_ledger(int kind, uint64_t req) noexcept {
    ledger_seen_ |= static_cast<uint8_t>(kind == 1 ? 1 : 2);
    LedgerAcc& acc = kind == 1 ? ledger_assets_ : ledger_positions_;
    if (kind == 2) {
        for (int i = 0; i < acc.position_n; ++i) {
            LedgerPosition& p = acc.positions[i];
            const int64_t mult = mult_fn_ ? mult_fn_(mult_user_, p.name) : 0;
            if (mult <= 0 || p.total <= 0) continue;
            const double qty = static_cast<double>(p.total) * static_cast<double>(mult);
            if (acc.cost[i] > 0.0) p.cost_px = price4(acc.cost[i] / qty);
            if (acc.open_cost[i] > 0.0) p.avg_open_px = price4(acc.open_cost[i] / qty);
        }
    }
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
        if (kind == 1) ledger_fn_(ledger_user_, 1, acc.assets, acc.asset_n, nullptr, 0, acc.stamp_us);
        else ledger_fn_(ledger_user_, 2, nullptr, 0, acc.positions, acc.position_n, acc.stamp_us);
    }
    reset_ledger(acc);
}

void XtpTdClient::query_ledger() noexcept {
    if (!api_ || !ready()) return;
    if (!ledger_fn_) return;
    const bool want_assets = ledger_asset_turn_;
    ledger_asset_turn_ = !ledger_asset_turn_;
    QueryNote note{};
    note.acct = ledger_acct_;
    if (want_assets) {
        const int aid = qry_open(3, note);
        if (aid >= 0) {
            const int rc = api_->QueryAsset(session_id_, aid);
            if (rc != 0) {
                const int i = qry_find(aid);
                if (i >= 0) qry_[i] = PendQry{};
            }
        }
        return;
    }
    const int pid = qry_open(4, note);
    if (pid >= 0) {
        const int rc = api_->QueryPosition(nullptr, session_id_, pid, XTP_MKT_INIT);
        if (rc != 0) {
            const int i = qry_find(pid);
            if (i >= 0) qry_[i] = PendQry{};
        }
    }
}

int XtpTdClient::query_asset(const QueryNote& note) {
    if (!api_ || !ready()) return -1;
    if (rec_phase_.load(std::memory_order_acquire) != kRecIdle) return -1;
    const int id = qry_open(2, note);
    if (id < 0) return id;
    const int rc = api_->QueryAsset(session_id_, id);
    say_i(log_, 2, "[td] QueryAsset rc=", rc);
    if (rc != 0) {
        const int i = qry_find(id);
        if (i >= 0) qry_[i] = PendQry{};
    }
    return rc;
}

int XtpTdClient::query_position(const QueryNote& note) {
    if (!api_ || !ready()) return -1;
    if (rec_phase_.load(std::memory_order_acquire) != kRecIdle) return -1;
    const int id = qry_open(1, note);
    if (id < 0) return id;
    const int rc = api_->QueryPosition(nullptr, session_id_, id, XTP_MKT_INIT);
    say_i(log_, 2, "[td] QueryPosition rc=", rc);
    if (rc != 0) {
        const int i = qry_find(id);
        if (i >= 0) qry_[i] = PendQry{};
    }
    return rc;
}

void XtpTdClient::OnDisconnected(uint64_t session_id, int reason) {
    (void)session_id;
    ready_.store(false, std::memory_order_release);
    say_i(log_, 1, "[td] disconnected reason=", reason);
}

void XtpTdClient::OnError(XTPRI* error_info) {
    if (error_info) say_err(log_, "error", error_info->error_id, error_info->error_msg);
}

void XtpTdClient::OnUnknownOrder(uint64_t order_xtp_id, uint64_t session_id) {
    (void)session_id;
    if (log_) log_->log(1, lit("[td] unknown order xtp_id="), static_cast<long long>(order_xtp_id));
}

void XtpTdClient::OnOrderAck(XTPOrderInfo* order_info, uint64_t session_id) {
    (void)session_id;
    if (!order_info) return;
    const int ref = static_cast<int>(order_info->order_client_id);
    const int li = find_live_any(ref, order_info->order_xtp_id, 0);
    if (li < 0) return;
    if (log_)
        log_->log(3, lit("[td] ack ref="), live_ref_[li], lit(" xtp_id="),
                  static_cast<long long>(order_info->order_xtp_id));
    char ticker[16];
    trading::xtp_normalize_ticker(order_info->ticker, ticker, sizeof ticker);
    const char* ex = market_name(order_info->market);
    if (!ex[0]) ex = trading::xtp_exchange_name(trading::xtp_exchange_of(ticker));
    if (order_info->order_xtp_id != 0) {
        xid_text(order_info->order_xtp_id, live_slot_[li].sys_id, sizeof live_slot_[li].sys_id);
        if (ex[0]) copy_text(live_slot_[li].exchange, sizeof live_slot_[li].exchange, ex);
    }
    index_update(live_slot_[li].tag, live_slot_[li].rec_row, 0, 0, ex, order_info->order_xtp_id, wall_us());
}

void XtpTdClient::OnOrderEvent(XTPOrderInfo* o, XTPRI* error_info, uint64_t session_id) {
    (void)session_id;
    if (!o) return;
    const int ref = static_cast<int>(o->order_client_id);
    const int li = find_live_any(ref, o->order_xtp_id, o->order_cancel_xtp_id);
    if (li < 0) return;
    const int live_ref = live_ref_[li];
    const int64_t now = wall_us();
    const int64_t px = price4(o->price);
    const uint32_t st = o->order_status;
    const int err_id = (error_info && error_info->error_id != 0) ? error_info->error_id
                                                                 : static_cast<int>(o->error_code);
    char ticker[16];
    trading::xtp_normalize_ticker(o->ticker, ticker, sizeof ticker);
    const char* ex = market_name(o->market);
    if (!ex[0]) ex = trading::xtp_exchange_name(trading::xtp_exchange_of(ticker));
    if (o->order_xtp_id != 0) {
        xid_text(o->order_xtp_id, live_slot_[li].sys_id, sizeof live_slot_[li].sys_id);
        if (ex[0]) copy_text(live_slot_[li].exchange, sizeof live_slot_[li].exchange, ex);
    }
    const bool rejected = trading::xtp_status_rejected(st) || (error_info && error_info->error_id != 0);
    if (rejected) {
        if (log_) {
            log_->log(1, lit("[td] order rejected ref="), live_ref, lit(" status="), static_cast<int>(st),
                      lit(" err="), err_id);
        }
        index_update(live_slot_[li].tag, live_slot_[li].rec_row,
                     static_cast<uint8_t>(trading_recovery::RecState::Terminal), px, ex, o->order_xtp_id, now);
        if (reject_fn_) reject_fn_(reject_user_, live_slot_[li].tag, err_id, now);
        finish_ref(live_ref);
        return;
    }
    const bool working = trading::xtp_status_working(st);
    const bool terminal = trading::xtp_status_terminal(st);
    if (working || terminal) {
        const uint8_t rs = working ? static_cast<uint8_t>(trading_recovery::RecState::Working)
                                   : static_cast<uint8_t>(trading_recovery::RecState::Terminal);
        index_update(live_slot_[li].tag, live_slot_[li].rec_row, rs, px, ex, o->order_xtp_id, now);
    }
    if ((working || terminal) && !live_accepted_[li]) {
        live_accepted_[li] = 1;
        LiveOrder lo = live_slot_[li];
        uint64_t rt = 0;
#ifdef PITLANE_LATENCY_PROBES
        uint64_t t1 = 0;
        (void)cycles_ordered(t1);
        rt = to_ns(scale_, (lo.t0_cycles > 1 && t1 > lo.t0_cycles) ? t1 - lo.t0_cycles : 0);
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
            r.stamp_us = now;
            r.px = px;
            r.qty = o->quantity;
            r.cause = lo.cause;
            (void)eng_->desk()->reports.publish(r, eng_->report_mask);
        }
        if (accept_fn_) accept_fn_(accept_user_, lo, now, rt);
    }
    if (working) {
        if (log_)
            log_->log(3, lit("[td] order working ref="), live_ref, lit(" status="), static_cast<int>(st),
                      lit(" left="), static_cast<long long>(o->qty_left));
        return;
    }
    if (terminal) {
        if (log_) {
            log_->log(2, lit("[td] order ref="), live_ref, lit(" status="), static_cast<int>(st), lit(" traded="),
                      static_cast<long long>(o->qty_traded), lit("/"), static_cast<long long>(o->quantity));
        }
        if (done_fn_) done_fn_(done_user_, live_slot_[li].tag, o->qty_traded, trading::xtp_done_status(st), now);
        finish_ref(live_ref);
    }
}

void XtpTdClient::OnTradeEvent(XTPTradeReport* t, uint64_t session_id) {
    (void)session_id;
    if (!t) return;
    const int ref = static_cast<int>(t->order_client_id);
    uint64_t tag = 0;
    uint32_t name = 0;
    const int li = find_live_any(ref, t->order_xtp_id, 0);
    if (li >= 0) {
        tag = live_slot_[li].tag;
        name = live_slot_[li].name;
    } else if (!find_tag(ref, tag, name)) {
        return;
    }
    const int64_t now = wall_us();
    trading_recovery::LiveOrderRec row{};
    const int rr = li >= 0 ? live_slot_[li].rec_row : -1;
    bool have = rr >= 0 && index_.get_at(rr, row) && row.tag == tag;
    if (!have) {
        row = trading_recovery::LiveOrderRec{};
        have = index_.get(tag, row);
    }
    if (have) {
        row.filled += t->quantity;
        if (t->price > 0.0) row.px = price4(t->price);
        row.updated_us = now;
        if (rr >= 0 && row.tag == tag) (void)index_.put_at(rr, row);
        else (void)index_.put(row);
    }
    if (log_)
        log_->log(2, lit("[td] trade "), t->ticker, lit(" px="), t->price, lit(" vol="),
                  static_cast<long long>(t->quantity), lit(" side="), static_cast<int>(t->side));
    if (trade_fn_)
        trade_fn_(trade_user_, tag, name, price4(t->price), t->quantity, now);
}

void XtpTdClient::OnCancelOrderError(XTPOrderCancelErrorInfo* cancel_info, XTPRI* error_info, uint64_t session_id) {
    (void)session_id;
    const int err_id = (error_info && error_info->error_id != 0)
                           ? error_info->error_id
                           : (cancel_info ? static_cast<int>(cancel_info->error_code) : 0);
    const char* msg = error_info ? error_info->error_msg : "";
    say_err(log_, "cancel rejected", err_id, msg);
}

int XtpTdClient::insert(const Intent& in) {
    if (!api_ || !can_trade()) return -1;
    if (static_cast<Biz>(in.biz) != Biz::Trade) {
        (void)publish_denied(in, Why::Biz, wall_us());
        return -4;
    }
    const char* inst = code_of(in.name);
    if (!inst) return -2;
    char ticker[16];
    trading::xtp_normalize_ticker(inst, ticker, sizeof ticker);
    const uint32_t market = trading::xtp_market_of(ticker);
    if (market == XTP_MKT_UNKNOWN) return -2;
    if (in.qty <= 0) return -4;
    // Call auctions and the after-hours fixed-price tail accept only a priced
    // day limit order. Strategies bypass the console's session gate, so the
    // counter applies the same phase rule here.
    const int64_t now = wall_us();
    const PhaseKind phase = phase_cache_.phase_for("astock", ticker, in.name, now);
    const CounterFlags flags = phase_counter_flags(in.style, in.px_mode, phase);
    if (trading::xtp_price_type(market, flags) == XTP_PRICE_LIMIT && in.px <= 0) {
        if (phase_limit_only(phase)) {
            (void)publish_denied(in, Why::Mode, now);
            return -5;  // the adapter already published the denial reason
        }
        return -4;
    }

    LiveOrder t0{};
    const int t0i = find_t0(in.tag);
    if (t0i >= 0) {
        t0 = t0_slot_[t0i];
        t0_used_[t0i] = 0;
    }

    const int ref = max_ref_.fetch_add(1, std::memory_order_relaxed) + 1;
    XTPOrderInsertInfo req{};
    uint32_t price_type = 0;
    if (!trading::xtp_build_insert(cfg_, in, ticker, ref, req, price_type, phase)) return -4;

    int slot = -1;
    for (int i = 0; i < kLive; ++i) {
        if (!live_used_[i]) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return -3;
    live_used_[slot] = 1;
    live_accepted_[slot] = 0;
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
    live_slot_[slot].front_id = 0;
    live_slot_[slot].session_id = 0;
    live_slot_[slot].qty = in.qty;
    copy_text(live_slot_[slot].instrument, sizeof live_slot_[slot].instrument, ticker);
    copy_text(live_slot_[slot].exchange, sizeof live_slot_[slot].exchange,
              trading::xtp_exchange_name(trading::xtp_exchange_of(ticker)));

    if (index_put(live_slot_[slot], static_cast<uint8_t>(trading_recovery::RecState::Sent), 0, in.px, now) < 0) {
        live_used_[slot] = 0;
        return -3;
    }
    recent_[recent_pos_] = RecentRef{ref, 0, 0, in.tag, in.name};
    recent_pos_ = (recent_pos_ + 1) % static_cast<uint32_t>(kRecent);

    const uint64_t oid = api_->InsertOrder(&req, session_id_);
    if (oid == 0) {
        XTPRI* err = api_->GetApiLastError();
        if (err) say_err(log_, "InsertOrder fail", err->error_id, err->error_msg);
        else say_i(log_, 1, "[td] InsertOrder failed ref=", ref);
        index_mark(in.tag, static_cast<uint8_t>(trading_recovery::RecState::Terminal), 0, in.px, wall_us());
        live_used_[slot] = 0;
        live_accepted_[slot] = 0;
        return -1;
    }
    xid_text(oid, live_slot_[slot].sys_id, sizeof live_slot_[slot].sys_id);
    index_update(in.tag, live_slot_[slot].rec_row, 0, 0, live_slot_[slot].exchange, oid, wall_us());
#ifdef PITLANE_LATENCY_PROBES
    uint64_t gate = 0;
    (void)cycles_ordered(gate);
    live_slot_[slot].gate_ns = to_ns(scale_, (t0.t0_cycles && gate > t0.t0_cycles) ? gate - t0.t0_cycles : 0);
    if (live_slot_[slot].t0_cycles > 1 && live_slot_[slot].gate_ns != 0)
        hops_.note(kHopWireOut, live_slot_[slot].gate_ns);
#endif
    if (log_)
        log_->log(2, lit("[td] order insert ref="), ref, lit(" "), ticker, lit(" side="), static_cast<int>(in.side),
                  lit(" qty="), static_cast<long long>(in.qty), lit(" px="), in.px, lit(" type="),
                  static_cast<int>(price_type), lit(" xtp_id="), static_cast<long long>(oid));
    return 0;
}

int XtpTdClient::cancel(uint64_t tag, uint32_t) {
    if (!api_ || !ready()) {
        if (log_) log_->log(1, lit("[td] cancel refused: gateway not ready"));
        return -1;
    }
    int slot = -1;
    for (int i = 0; i < kLive; ++i) {
        if (live_used_[i] && live_slot_[i].tag == tag) {
            slot = i;
            break;
        }
    }
    char sys_id[21];
    sys_id[0] = 0;
    if (slot >= 0 && live_slot_[slot].sys_id[0]) {
        copy_text(sys_id, sizeof sys_id, live_slot_[slot].sys_id);
    } else {
        trading_recovery::LiveOrderRec row{};
        if (index_.is_open() && index_.get(tag, row) && row.sys_id[0])
            copy_text(sys_id, sizeof sys_id, row.sys_id);
    }
    const uint64_t oid = parse_xid(sys_id);
    if (oid == 0) {
        if (log_) log_->log(1, lit("[td] cancel refused: no order handle"));
        return -2;
    }
    const uint64_t cid = api_->CancelOrder(oid, session_id_);
    if (cid == 0) {
        XTPRI* err = api_->GetApiLastError();
        if (err) say_err(log_, "CancelOrder fail", err->error_id, err->error_msg);
        return -1;
    }
    if (log_)
        log_->log(2, lit("[td] cancel xtp_id="), static_cast<long long>(oid), lit(" cancel_id="),
                  static_cast<long long>(cid));
    return 0;
}

bool XtpTdClient::cancel_counter(const RecOrder& row) noexcept {
    if (!api_) return false;
    const uint64_t oid = parse_xid(row.sys_id);
    if (oid == 0) return false;
    const uint64_t cid = api_->CancelOrder(oid, session_id_);
    if (log_)
        log_->log(2, lit("[td] orphan cancel ref="), row.order_ref, lit(" xtp_id="),
                  static_cast<long long>(oid), lit(" ok="), cid != 0 ? 1 : 0);
    return cid != 0;
}

void XtpTdClient::OnQueryAsset(XTPQueryAssetRsp* asset, XTPRI* error_info, int request_id, bool is_last,
                               uint64_t session_id) {
    (void)session_id;
    const int i = qry_find(request_id);
    if (error_info && error_info->error_id != 0) {
        if (error_info->error_id != kXtpQueryEmpty) {
            say_err(log_, "QueryAsset", error_info->error_id, error_info->error_msg);
        }
        if (i >= 0) {
            if (qry_[i].kind == 3) {
                if (is_last) emit_ledger(1, qry_[i].req);
                else reset_ledger(ledger_assets_);
            } else if (qry_[i].kind == 2 && is_last) {
                qry_reply(request_id, 0);
            }
            qry_[i] = PendQry{};
        }
        return;
    }
    if (i < 0) return;
    if (qry_[i].kind == 3) {
        if (asset) {
            if (ledger_assets_.stamp_us == 0) ledger_assets_.stamp_us = wall_us();
            add_ledger_asset(*asset, ledger_assets_.stamp_us);
        }
        if (is_last) {
            emit_ledger(1, qry_[i].req);
            qry_[i] = PendQry{};
        }
        return;
    }
    if (asset) qry_[i].sum = yuan(asset->buying_power);
    if (is_last) {
        const int64_t sum = qry_[i].sum;
        qry_reply(request_id, sum);
        if (log_) log_->log(2, lit("[td] asset free="), sum);
    }
}

void XtpTdClient::OnQueryPosition(XTPQueryStkPositionRsp* position, XTPRI* error_info, int request_id, bool is_last,
                                  uint64_t session_id) {
    (void)session_id;
    const int i = qry_find(request_id);
    if (error_info && error_info->error_id != 0) {
        if (error_info->error_id != kXtpQueryEmpty) {
            say_err(log_, "QueryPosition", error_info->error_id, error_info->error_msg);
        }
        if (i >= 0) {
            if (qry_[i].kind == 4) {
                if (is_last) emit_ledger(2, qry_[i].req);
                else reset_ledger(ledger_positions_);
            } else if (qry_[i].kind == 1 && is_last) {
                qry_reply(request_id, 0);
            }
            qry_[i] = PendQry{};
        }
        return;
    }
    if (i < 0) return;
    if (qry_[i].kind == 4) {
        if (position) {
            if (ledger_positions_.stamp_us == 0) ledger_positions_.stamp_us = wall_us();
            add_ledger_position(*position, ledger_positions_.stamp_us);
        }
        if (is_last) {
            emit_ledger(2, qry_[i].req);
            qry_[i] = PendQry{};
        }
        return;
    }
    if (position) qry_[i].sum += position->total_qty > 0 ? position->total_qty : 0;
    if (is_last) {
        const int64_t sum = qry_[i].sum;
        qry_reply(request_id, sum);
        if (log_) log_->log(2, lit("[td] position net="), sum);
    }
}

void XtpTdClient::ref_map_clear() noexcept {
    std::memset(ref_map_, 0, sizeof ref_map_);
    std::memset(matched_, 0, sizeof matched_);
}

void XtpTdClient::ref_map_build() noexcept {
    ref_map_clear();
    if (!index_.is_open()) return;
    for (int i = 0; i < static_cast<int>(trading_recovery::kIndexCap); ++i) {
        trading_recovery::LiveOrderRec r{};
        if (!index_.get_at(i, r)) continue;
        if (r.tag == 0 || r.state == static_cast<uint8_t>(trading_recovery::RecState::Free)) continue;
        uint32_t h = static_cast<uint32_t>(r.order_ref) * 2654435761u;
        h &= static_cast<uint32_t>(kRefMapCap - 1);
        for (int n = 0; n < kRefMapCap; ++n) {
            RefKey& k = ref_map_[(h + static_cast<uint32_t>(n)) & static_cast<uint32_t>(kRefMapCap - 1)];
            if (k.row == 0) {
                k.ref = r.order_ref;
                k.row = i + 1;
                break;
            }
        }
    }
}

bool XtpTdClient::ref_map_find(int ref, int* row) const noexcept {
    uint32_t h = static_cast<uint32_t>(ref) * 2654435761u;
    h &= static_cast<uint32_t>(kRefMapCap - 1);
    for (int n = 0; n < kRefMapCap; ++n) {
        const RefKey& k = ref_map_[(h + static_cast<uint32_t>(n)) & static_cast<uint32_t>(kRefMapCap - 1)];
        if (k.row == 0) return false;
        if (k.ref == ref) {
            *row = k.row - 1;
            return true;
        }
    }
    return false;
}

void XtpTdClient::begin_recovery() noexcept {
    if (recovered_.load(std::memory_order_acquire) || rec_phase_.load() != kRecIdle) return;
    if (!api_ || !ready()) return;
    rec_failed_.store(false, std::memory_order_release);
    if (!index_.is_open()) rec_cancel_orphans_ = false;
    rec_stats_ = RecoveryStats{};
    rec_stats_.day = trading_day_;
    int maxr = max_ref_.load(std::memory_order_relaxed);
    if (trading_day_ > 0 && index_.is_open()) {
        index_.roll(trading_day_);
        for (int i = 0; i < static_cast<int>(trading_recovery::kIndexCap); ++i) {
            trading_recovery::LiveOrderRec r{};
            if (!index_.get_at(i, r)) continue;
            if (r.order_ref > maxr) maxr = r.order_ref;
        }
    }
    max_ref_.store(maxr, std::memory_order_relaxed);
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

void XtpTdClient::send_order_query() noexcept {
    if (!api_) return;
    rec_order_n_ = 0;
    rec_req_ = ++req_;
    rec_sent_us_ = wall_us();
    XTPQueryOrderReq req{};
    req.ticker[0] = 0;
    req.begin_time = 0;
    req.end_time = 0;
    const int rc = api_->QueryOrders(&req, session_id_, rec_req_);
    if (log_) log_->log(2, lit("[td] QueryOrders rc="), rc);
}

void XtpTdClient::send_trade_query() noexcept {
    if (!api_) return;
    for (int i = 0; i < rec_order_n_; ++i) {
        rec_orders_[i].gap_took = 0;
        rec_orders_[i].gap_notional = 0;
        rec_orders_[i].gap_skip = rec_orders_[i].local_filled;
    }
    rec_req_ = ++req_;
    rec_sent_us_ = wall_us();
    rec_phase_.store(kRecTradeSent);
    XTPQueryTraderReq req{};
    req.ticker[0] = 0;
    req.begin_time = 0;
    req.end_time = 0;
    const int rc = api_->QueryTrades(&req, session_id_, rec_req_);
    if (log_) log_->log(2, lit("[td] QueryTrades rc="), rc);
}

void XtpTdClient::OnQueryOrder(XTPQueryOrderRsp* order_info, XTPRI* error_info, int request_id, bool is_last,
                               uint64_t session_id) {
    (void)session_id;
    if (rec_phase_.load() != kRecOrderSent || request_id != rec_req_) return;
    if (error_info && error_info->error_id != 0) {
        if (error_info->error_id != kXtpQueryEmpty) {
            say_err(log_, "QueryOrder", error_info->error_id, error_info->error_msg);
            return;
        }
        // Empty result: proceed as if no rows were returned.
    } else if (order_info) {
        handle_order_row(*order_info, wall_us());
    }
    if (is_last) {
        finish_order_query(wall_us());
        rec_phase_.store(kRecOrderDone);
        rec_sent_us_ = wall_us();
    }
}

void XtpTdClient::handle_order_row(const XTPOrderInfo& o, int64_t now_us) noexcept {
    const int ref = static_cast<int>(o.order_client_id);
    const bool working = trading::xtp_status_working(o.order_status) || o.order_status == XTP_ORDER_STATUS_INIT;
    char ticker[16];
    trading::xtp_normalize_ticker(o.ticker, ticker, sizeof ticker);
    const char* ex = market_name(o.market);
    if (!ex[0]) ex = trading::xtp_exchange_name(trading::xtp_exchange_of(ticker));
    char oid[21];
    xid_text(o.order_xtp_id, oid, sizeof oid);

    trading_recovery::LiveOrderRec row{};
    int row_i = -1;
    bool known = false;
    if (index_.is_open() && ref_map_find(ref, &row_i) && index_.get_at(row_i, row) && row.tag != 0 &&
        row.state != static_cast<uint8_t>(trading_recovery::RecState::Free)) {
        known = true;
    }
    if (!known) {
        if (!working) return;
        ++rec_stats_.orphans;
        RecOrder r{};
        r.order_ref = ref;
        std::snprintf(r.instrument, sizeof r.instrument, "%.31s", ticker);
        std::snprintf(r.exchange, sizeof r.exchange, "%.8s", ex);
        std::snprintf(r.sys_id, sizeof r.sys_id, "%.20s", oid);
        if (rec_cancel_orphans_) {
            if (cancel_counter(r)) ++rec_stats_.cancelled;
        } else {
            if (orphan_n_ < kOrphanCap) orphan_[orphan_n_++] = r;
            if (log_)
                log_->log(1, lit("[td] orphan working order ref="), ref, lit(" inst="), ticker, lit(" qty="),
                          static_cast<long long>(o.quantity));
        }
        return;
    }
    matched_[row_i >> 6] |= (uint64_t{1} << (row_i & 63));

    if (rec_order_n_ >= static_cast<int>(trading_recovery::kIndexCap)) {
        ++rec_stats_.overflowed;
        return;
    }
    RecOrder& r = rec_orders_[rec_order_n_++];
    r = RecOrder{};
    r.tag = row.tag;
    r.order_ref = ref;
    r.front_id = 0;
    r.session_id = 0;
    r.px = price4(o.price);
    r.qty = o.quantity;
    r.counter_filled = o.qty_traded;
    r.local_filled = row.filled;
    r.last_px = row.px > 0 ? row.px : r.px;
    r.name = row.name ? row.name : name_of(ticker);
    r.side = row.side ? row.side
                      : (o.side == XTP_SIDE_SELL ? static_cast<uint8_t>(Side::Sell)
                                                 : static_cast<uint8_t>(Side::Buy));
    r.off = row.off;
    r.style = row.style;
    r.working = working ? 1 : 0;
    r.matched = 1;
    std::snprintf(r.instrument, sizeof r.instrument, "%.31s", ticker);
    std::snprintf(r.exchange, sizeof r.exchange, "%.8s", ex);
    std::snprintf(r.sys_id, sizeof r.sys_id, "%.20s", oid);
    r.gap = r.counter_filled > r.local_filled ? r.counter_filled - r.local_filled : 0;
    r.gap_skip = r.local_filled;

    if (find_live(ref) < 0) {
        LiveOrder lo{};
        lo.tag = row.tag;
        lo.name = r.name;
        lo.acct = row.acct ? row.acct : 1;
        lo.side = r.side;
        lo.off = row.off;
        lo.style = row.style;
        lo.order_ref = ref;
        lo.front_id = 0;
        lo.session_id = 0;
        lo.qty = r.qty;
        std::memcpy(lo.instrument, r.instrument, sizeof lo.instrument);
        std::memcpy(lo.exchange, r.exchange, sizeof lo.exchange);
        std::memcpy(lo.sys_id, r.sys_id, sizeof lo.sys_id);
        remember_live(lo);
    }

    row.state = working ? static_cast<uint8_t>(trading_recovery::RecState::Working)
                        : static_cast<uint8_t>(trading_recovery::RecState::Terminal);
    if (r.counter_filled > row.filled) row.filled = r.counter_filled;
    if (o.price > 0.0) row.px = price4(o.price);
    std::snprintf(row.exchange, sizeof row.exchange, "%.8s", ex);
    std::snprintf(row.sys_id, sizeof row.sys_id, "%.20s", oid);
    row.updated_us = now_us;
    (void)index_.put(row);

    if (working) {
        ++rec_stats_.adopted;
        const int li = find_live(ref);
        if (li >= 0) live_accepted_[li] = 1;
        if (accept_fn_) {
            LiveOrder lo{};
            lo.tag = row.tag;
            lo.name = r.name;
            lo.acct = row.acct ? row.acct : 1;
            lo.side = r.side;
            lo.off = r.off;
            lo.style = r.style;
            lo.order_ref = ref;
            lo.front_id = 0;
            lo.session_id = 0;
            lo.qty = r.qty;
            std::memcpy(lo.instrument, r.instrument, sizeof lo.instrument);
            std::memcpy(lo.exchange, r.exchange, sizeof lo.exchange);
            std::memcpy(lo.sys_id, r.sys_id, sizeof lo.sys_id);
            accept_fn_(accept_user_, lo, now_us, 0);
        }
    }
}

void XtpTdClient::finish_order_query(int64_t now_us) noexcept {
    if (!index_.is_open()) return;
    for (int i = 0; i < static_cast<int>(trading_recovery::kIndexCap); ++i) {
        trading_recovery::LiveOrderRec row{};
        if (!index_.get_at(i, row)) continue;
        if (rec_stats_.day && row.trading_day && row.trading_day != rec_stats_.day) continue;
        if (row.state != static_cast<uint8_t>(trading_recovery::RecState::Sent) &&
            row.state != static_cast<uint8_t>(trading_recovery::RecState::Working)) {
            continue;
        }
        if (matched_[i >> 6] & (uint64_t{1} << (i & 63))) continue;
        trading_recovery::LiveOrderRec upd = row;
        upd.state = static_cast<uint8_t>(trading_recovery::RecState::Terminal);
        upd.updated_us = now_us;
        (void)index_.put(upd);
        ++rec_stats_.finished;
        if (done_fn_) done_fn_(done_user_, row.tag, row.filled, 53, now_us);
    }
}

XtpTdClient::RecOrder* XtpTdClient::find_rec(int ref) noexcept {
    for (int i = 0; i < rec_order_n_; ++i) {
        RecOrder& r = rec_orders_[i];
        if (r.order_ref == ref) return &r;
    }
    return nullptr;
}

void XtpTdClient::handle_trade_row(const XTPTradeReport& t) noexcept {
    if (rec_order_n_ == 0) return;
    RecOrder* r = find_rec(static_cast<int>(t.order_client_id));
    if (!r || r->gap <= 0 || r->gap_took >= r->gap) return;
    int64_t q = t.quantity;
    if (q <= 0) return;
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
    r->gap_notional += q * price4(t.price);
}

void XtpTdClient::OnQueryTrade(XTPQueryTradeRsp* trade_info, XTPRI* error_info, int request_id, bool is_last,
                               uint64_t session_id) {
    (void)session_id;
    if (rec_phase_.load() != kRecTradeSent || request_id != rec_req_) return;
    if (error_info && error_info->error_id != 0) {
        if (error_info->error_id != kXtpQueryEmpty) {
            say_err(log_, "QueryTrade", error_info->error_id, error_info->error_msg);
            return;
        }
    } else if (trade_info) {
        handle_trade_row(*trade_info);
    }
    if (is_last) {
        apply_trade_query(wall_us());
        finish_recovery(wall_us());
    }
}

void XtpTdClient::apply_trade_query(int64_t now_us) noexcept {
    for (int i = 0; i < rec_order_n_; ++i) {
        RecOrder& r = rec_orders_[i];
        if (!r.matched || r.tag == 0 || r.gap <= 0) continue;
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

void XtpTdClient::escalate_orphans(int64_t now_us) noexcept {
    if (orphan_escalated_) return;
    orphan_escalated_ = true;
    rec_stats_.orphan_alarm = true;
    if (log_)
        log_->log(0, lit("[td] ORPHANS UNRESOLVED "), orphan_n_,
                  lit(" working orders have no local tag; review and cancel at the counter "
                      "or set recover_orphan_grace_ms"));
    if (rec_fn_) rec_fn_(rec_user_, rec_stats_, now_us);
}

void XtpTdClient::finish_recovery(int64_t now_us) noexcept {
    rec_phase_.store(kRecIdle);
    rec_stats_.done = true;
    recovered_.store(true, std::memory_order_release);
    rec_fail_count_ = 0;
    rec_escalated_ = false;
    if (log_)
        log_->log(2, lit("[td] recovery done day="), rec_stats_.day, lit(" adopted="), rec_stats_.adopted,
                  lit(" orphans="), rec_stats_.orphans, lit(" finished="), rec_stats_.finished, lit(" gaps="),
                  rec_stats_.gaps, lit(" cancelled="), rec_stats_.cancelled);
    if (rec_stats_.orphans > rec_stats_.cancelled && log_) {
        log_->log(0, lit("[td] ATTENTION "), rec_stats_.orphans - rec_stats_.cancelled,
                  lit(" working counter orders have no local tag and were NOT cancelled; "
                      "set recover_cancel_orphans=1 only for a dedicated account"));
    }
    if (orphan_n_ > 0) {
        orphan_deadline_us_ = now_us + static_cast<int64_t>(orphan_grace_ms_) * 1000;
        if (orphan_grace_ms_ <= 0) escalate_orphans(now_us);
    }
    if (rec_fn_) rec_fn_(rec_user_, rec_stats_, now_us);
}

void XtpTdClient::fail_recovery(const char* why) noexcept {
    rec_phase_.store(kRecIdle);
    rec_failed_.store(true, std::memory_order_release);
    ++rec_fail_count_;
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

void XtpTdClient::recovery_poll(int64_t now_us) noexcept {
    if (recovered_.load(std::memory_order_acquire)) {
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

void XtpTdClient::catalog_poll(int64_t now_us) noexcept {
    (void)now_us;
    if (!catalog_ || cat_state_ != 0) return;
    if (!ready() || !recovered()) return;
    cat_state_ = 3;
    if (log_)
        log_->log(2, lit("[td] catalog: XTP trader API has no instrument query; "
                         "console search stays on configured names"));
}

} // namespace pitlane
