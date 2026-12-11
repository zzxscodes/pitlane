#pragma once

// CTP trader adapter. Desk TdClient / TdEngine stay broker-neutral.

#include "config.hpp"
#include "../gateway.hpp"
#include "../instrument_catalog.hpp"
#include "../seat_board.hpp"
#include "../venue_phase.hpp"
#include "order_recovery.hpp"
#include "pitlane/desk/instmap.hpp"
#include "pitlane/desk/session.hpp"
#include "pitlane/desk/td_engine.hpp"
#include "pitlane/desk/types.hpp"
#include "pitlane/order/ledger_view.hpp"
#include "pitlane/time/cycle.hpp"
#include "pitlane/util/hint.hpp"

#include "ThostFtdcTraderApi.h"

#include <atomic>
#include <cstdint>

namespace pitlane {

class WireLog;

class CtpTdClient : public CThostFtdcTraderSpi, public LiveTd {
public:
    static constexpr int kLive = 64;
    // Terminal order reports can arrive before their trade reports. Keep a
    // short ring of ref -> tag so a late trade still finds its child.
    static constexpr int kRecent = 256;
    using AcceptFn = void (*)(void* user, const LiveOrder& lo, int64_t now_us, uint64_t roundtrip_ns);
    using TradeFn = void (*)(void* user, uint64_t tag, uint32_t name, int64_t px, int64_t qty, int64_t now_us);
    using DoneFn = void (*)(void* user, uint64_t tag, int64_t filled, int status, int64_t now_us);
    using RejectFn = void (*)(void* user, uint64_t tag, int err_id, int64_t now_us);
    // Full counter view. kind 1 replaces assets, kind 2 replaces positions.
    // Rows are flat snapshots from one query and arrive on the CTP thread.
    using LedgerFn = void (*)(void* user, int kind, const LedgerAsset* assets, int n_assets,
                              const LedgerPosition* positions, int n_positions, int64_t stamp_us);

    using RecoveryStats = pitlane::RecoveryStats;
    using RecoveryFn = TdRecoveryFn;

    explicit CtpTdClient(Account acct, trading::CtpCfg cfg);
    ~CtpTdClient() override;

    bool start();
    void stop();

    int insert(const Intent& in) override;
    int cancel(uint64_t tag, uint32_t name) override;
    int query_asset(const QueryNote& note) override;
    int query_position(const QueryNote& note) override;
    int exercise(const ExecNote& note) override;
    bool ready() const noexcept override { return ready_.load(std::memory_order_acquire); }
    bool failed() const noexcept { return failed_.load(std::memory_order_acquire); }
    // Ready for new orders: logged in, settlement confirmed, and the counter
    // book has been reconciled. Cancels only need ready().
    bool can_trade() const noexcept {
        return ready_.load(std::memory_order_acquire) && recovered_.load(std::memory_order_acquire) &&
               !index_broken_.load(std::memory_order_acquire);
    }
    bool recovered() const noexcept { return recovered_.load(std::memory_order_acquire); }
    // Both ledger halves (account and positions) have replied at least once.
    // The optional full instrument catalog waits for this: its long reply
    // occupies the counter's query budget, and starting it first would starve
    // the account/position queries the engine needs before it can trade.
    bool ledger_seeded() const noexcept { return ledger_seen_ == 3; }
    bool recovery_failed() const noexcept { return rec_failed_.load(std::memory_order_acquire); }
    const RecoveryStats& recovery_stats() const noexcept { return rec_stats_; }

    // cancel_orphans: withdraw working counter orders that carry no local tag.
    // Only enable it for an account this process alone trades.
    void set_recovery_policy(bool cancel_orphans) noexcept { rec_cancel_orphans_ = cancel_orphans; }
    void set_recovery_timeout(int ms) noexcept { rec_timeout_ms_ = ms > 0 ? ms : 15000; }
    // After the reconcile finishes, working counter orders without a local tag
    // stay reported. With a grace window > 0 they are withdrawn once it passes;
    // either way the gateway escalates them loudly and keeps them on the list.
    void set_orphan_grace(int ms) noexcept { orphan_grace_ms_ = ms > 0 ? ms : 0; }
    void set_recovery(RecoveryFn fn, void* user) noexcept {
        rec_fn_ = fn;
        rec_user_ = user;
    }
    void set_exec_result(TdExecFn fn, void* user) noexcept override {
        exec_fn_ = fn;
        exec_user_ = user;
    }
    // Runs on the gateway thread; schedules the next query, retries a rate-limited
    // one, or reports a stuck recovery. Never touches the order path.
    void recovery_poll(int64_t now_us) noexcept;

    void bind_inst(const InstMap& map) noexcept;
    // The feed publishes every seat it subscribes, including upstream requests.
    // With a board attached the gateway resolves names through it instead of a
    // startup snapshot, so a selected instrument can be traded immediately.
    void set_seats(const SeatBoard* seats) noexcept { seats_ = seats; }
    const SeatBoard* seats() const noexcept { return seats_; }
    void set_scale(const CycleScale* scale) noexcept { scale_ = scale; }
    void set_log(WireLog* log) noexcept { log_ = log; }
    void set_accept(AcceptFn fn, void* user) noexcept {
        accept_fn_ = fn;
        accept_user_ = user;
    }
    void set_trade(TradeFn fn, void* user) noexcept {
        trade_fn_ = fn;
        trade_user_ = user;
    }
    void set_done(DoneFn fn, void* user) noexcept {
        done_fn_ = fn;
        done_user_ = user;
    }
    void set_reject(RejectFn fn, void* user) noexcept {
        reject_fn_ = fn;
        reject_user_ = user;
    }
    void set_report_sink(TdEngine* eng) noexcept { eng_ = eng; }
    void set_ledger(LedgerFn fn, void* user) noexcept {
        ledger_fn_ = fn;
        ledger_user_ = user;
    }
    void set_ledger_acct(uint32_t acct) noexcept { ledger_acct_ = acct; }
    // Contract multipliers let the ledger turn the counter's open and position
    // cost into average prices; without them those two fields stay zero.
    using MultFn = int64_t (*)(void* user, uint32_t name);
    void set_instrument_mult(MultFn fn, void* user) noexcept {
        mult_fn_ = fn;
        mult_user_ = user;
    }

    // Issues an account and a position query for the console ledger view.
    // Cheap enough to run every few seconds; replies replace the snapshot.
    void query_ledger() noexcept;

    // Frees ledger query slots the counter never answered. A front that accepts
    // a query and stays silent would otherwise consume every slot, and the
    // periodic refresh (and later recovery queries) would stop for good.
    void qry_expire(int64_t now_us) noexcept;

    // Counter instrument catalog for the console's fuzzy search. The gateway
    // fills it once, after the book reconcile, through ReqQryInstrument. A
    // null sink leaves the feature off (paper mode and benchmarks never set it).
    void set_catalog(pitlane::InstrumentCatalog* cat) noexcept { catalog_ = cat; }
    // Called from the gateway loop. Sends the one-shot query when the counter
    // is ready; never touches the order path.
    void catalog_poll(int64_t now_us) noexcept;
    // True while the catalog query occupies the counter's query budget; the
    // periodic ledger poll backs off so neither query is rate-limited.
    bool catalog_busy() const noexcept { return cat_state_ == 1; }

    PITLANE_HOT void note_t0(uint64_t tag, uint64_t t0_cycles, int64_t t0_us, uint64_t local_ns) noexcept;

    void OnFrontConnected() override;
    void OnFrontDisconnected(int nReason) override;
    void OnRspAuthenticate(CThostFtdcRspAuthenticateField* pRspAuthenticateField, CThostFtdcRspInfoField* pRspInfo,
                           int nRequestID, bool bIsLast) override;
    void OnRspUserLogin(CThostFtdcRspUserLoginField* pRspUserLogin, CThostFtdcRspInfoField* pRspInfo, int nRequestID,
                        bool bIsLast) override;
    void OnRspUserPasswordUpdate(CThostFtdcUserPasswordUpdateField* pUserPasswordUpdate, CThostFtdcRspInfoField* pRspInfo,
                                 int nRequestID, bool bIsLast) override;
    void OnRspSettlementInfoConfirm(CThostFtdcSettlementInfoConfirmField* pSettlementInfoConfirm,
                                    CThostFtdcRspInfoField* pRspInfo, int nRequestID, bool bIsLast) override;
    void OnRspOrderInsert(CThostFtdcInputOrderField* pInputOrder, CThostFtdcRspInfoField* pRspInfo, int nRequestID,
                          bool bIsLast) override;
    void OnErrRtnOrderInsert(CThostFtdcInputOrderField* pInputOrder, CThostFtdcRspInfoField* pRspInfo) override;
    void OnRspExecOrderInsert(CThostFtdcInputExecOrderField* pInputExecOrder, CThostFtdcRspInfoField* pRspInfo,
                              int nRequestID, bool bIsLast) override;
    void OnErrRtnExecOrderInsert(CThostFtdcInputExecOrderField* pInputExecOrder, CThostFtdcRspInfoField* pRspInfo) override;
    void OnRtnExecOrder(CThostFtdcExecOrderField* pExecOrder) override;
    void OnRspOrderAction(CThostFtdcInputOrderActionField* pInputOrderAction, CThostFtdcRspInfoField* pRspInfo,
                          int nRequestID, bool bIsLast) override;
    void OnErrRtnOrderAction(CThostFtdcOrderActionField* pOrderAction, CThostFtdcRspInfoField* pRspInfo) override;
    void OnRtnOrder(CThostFtdcOrderField* pOrder) override;
    void OnRtnTrade(CThostFtdcTradeField* pTrade) override;
    void OnRspQryTradingAccount(CThostFtdcTradingAccountField* pTradingAccount, CThostFtdcRspInfoField* pRspInfo,
                                int nRequestID, bool bIsLast) override;
    void OnRspQryInvestorPosition(CThostFtdcInvestorPositionField* pInvestorPosition, CThostFtdcRspInfoField* pRspInfo,
                                  int nRequestID, bool bIsLast) override;
    void OnRspQryOrder(CThostFtdcOrderField* pOrder, CThostFtdcRspInfoField* pRspInfo, int nRequestID,
                       bool bIsLast) override;
    void OnRspQryTrade(CThostFtdcTradeField* pTrade, CThostFtdcRspInfoField* pRspInfo, int nRequestID,
                       bool bIsLast) override;
    void OnRspQryInstrument(CThostFtdcInstrumentField* pInstrument, CThostFtdcRspInfoField* pRspInfo,
                            int nRequestID, bool bIsLast) override;

private:
    struct ExecSlot;
    bool ok_rsp(CThostFtdcRspInfoField* info, const char* what);
    void send_catalog_query(int64_t now_us) noexcept;
    void catalog_failed(int64_t now_us) noexcept;
    void catalog_abandon(int64_t now_us) noexcept;
    void finish_ref(int ref) noexcept;
    int find_exec(int ref, int front = -1, int session = -1) const noexcept;
    void emit_exec(const ExecSlot& slot, uint8_t phase, int code, const char* msg) noexcept;
    void login() noexcept;
    void send_confirm() noexcept;
    void maybe_confirm_session(int64_t now_us) noexcept;
    void rotate_password() noexcept;
    int find_live(int ref, int front = -1, int session = -1) const noexcept;
    int find_t0(uint64_t tag) const noexcept;
    bool find_tag(int ref, uint64_t& tag, uint32_t& name, int front = -1, int session = -1) const noexcept;
    void remember_live(const LiveOrder& lo) noexcept;

    // Account and position replies arrive as many rows plus a final flag, so a
    // query stays open until bIsLast and accumulates into `sum`.
    struct PendQry {
        int id{0};
        uint8_t kind{0};
        uint32_t acct{0};
        uint64_t req{0};
        int64_t sum{0};
        int64_t opened_us{0};
    };
    static constexpr int kQry = 16;
    int qry_find(int id) const noexcept;
    int qry_open(uint8_t kind, const QueryNote& note) noexcept;
    void qry_reply(int id, int64_t value) noexcept;
    uint32_t name_of(const char* code) const noexcept;
    const char* code_of(uint32_t name) const noexcept;

    struct LedgerAcc {
        LedgerAsset assets[8]{};
        LedgerPosition positions[kLive]{};
        double cost[kLive]{};
        double open_cost[kLive]{};
        int asset_n{0};
        int position_n{0};
        int64_t stamp_us{0};
    };
    // Clear only the active counts; the next row resets its own slot. Avoids
    // zeroing the large fixed arrays on every query and a GCC -O3 ICE on
    // whole-aggregate assignment in this noexcept member.
    static void reset_ledger(LedgerAcc& acc) noexcept {
        acc.asset_n = 0;
        acc.position_n = 0;
        acc.stamp_us = 0;
    }
    void add_ledger_asset(const CThostFtdcTradingAccountField& row, int64_t stamp_us) noexcept;
    void add_ledger_position(const CThostFtdcInvestorPositionField& row, int64_t stamp_us) noexcept;
    void emit_ledger(int kind, uint64_t req) noexcept;

    enum : uint8_t { kRecIdle = 0, kRecOrderSent = 1, kRecOrderDone = 2, kRecTradeSent = 3 };

    // One counter order row matched to a local tag. Only local rows are staged,
    // so the list is bounded by the durable index capacity regardless of how
    // many orders the counter returns for the day. local_filled is what the
    // previous gateway instance booked; counter_filled is what the counter says.
    // gap_* accumulate the trade prices for the quantity the local side missed.
    struct RecOrder {
        uint64_t tag{0};
        int64_t px{0};
        int64_t last_px{0};
        int64_t qty{0};
        int64_t counter_filled{0};
        int64_t local_filled{0};
        int64_t gap{0};
        int64_t gap_skip{0};
        int64_t gap_took{0};
        int64_t gap_notional{0};
        int32_t order_ref{0};
        int32_t front_id{0};
        int32_t session_id{0};
        uint32_t name{0};
        uint8_t side{0};
        uint8_t off{0};
        uint8_t style{0};
        uint8_t working{0};
        uint8_t matched{0};
        char instrument[32]{};
        char exchange[9]{};
        char sys_id[21]{};
    };

    void begin_recovery() noexcept;
    void send_order_query() noexcept;
    void send_trade_query() noexcept;
    void handle_order_row(const CThostFtdcOrderField& o, int64_t now_us) noexcept;
    void finish_order_query(int64_t now_us) noexcept;
    void handle_trade_row(const CThostFtdcTradeField& t) noexcept;
    RecOrder* find_rec(int ref, const char* sys_id) noexcept;
    void apply_trade_query(int64_t now_us) noexcept;
    void fail_recovery(const char* why) noexcept;
    void finish_recovery(int64_t now_us) noexcept;
    void escalate_orphans(int64_t now_us) noexcept;
    // Recovery-only lookup: (front, session, ref) -> durable row index. Built
    // once when a reconcile starts, so a day with thousands of orders costs one
    // hash probe each instead of a full table scan.
    struct RefKey {
        int32_t ref{0};
        int32_t front{0};
        int32_t session{0};
        int32_t row{0};  // row + 1; zero means the slot is empty
    };
    static constexpr int kRefMapCap = 2048;
    void ref_map_clear() noexcept;
    void ref_map_build() noexcept;
    bool ref_map_find(int ref, int front, int session, int* row) const noexcept;
    int index_put(LiveOrder& lo, uint8_t state, int64_t filled, int64_t px, int64_t now_us) noexcept;
    void index_mark(uint64_t tag, uint8_t state, int64_t filled, int64_t px, int64_t now_us) noexcept;
    bool publish_denied(const Intent& in, Why why, int64_t now_us) noexcept;
    bool cancel_counter(const RecOrder& row) noexcept;
    int32_t parse_day(const char* text) const noexcept;

    Account acct_;
    trading::CtpCfg cfg_;
    CThostFtdcTraderApi* api_{nullptr};
    TdEngine* eng_{nullptr};
    WireLog* log_{nullptr};
    const CycleScale* scale_{nullptr};
    AcceptFn accept_fn_{nullptr};
    void* accept_user_{nullptr};
    TradeFn trade_fn_{nullptr};
    void* trade_user_{nullptr};
    DoneFn done_fn_{nullptr};
    void* done_user_{nullptr};
    RejectFn reject_fn_{nullptr};
    void* reject_user_{nullptr};
    int req_{0};
    int front_id_{0};
    int session_id_{0};
    std::atomic<int> max_ref_{0};
    std::atomic<bool> ready_{false};
    std::atomic<bool> failed_{false};
    uint8_t pw_tried_{0};
    // 当天已确认结算单的开盘窗口：偶数表示 20:00 夜盘前，奇数表示 08:00 日盘前。
    std::atomic<int> confirm_slot_{-1};

    char name_code_[InstMap::kMax][32]{};
    uint32_t name_id_[InstMap::kMax]{};
    int name_n_{0};
    const SeatBoard* seats_{nullptr};
    trading::VenuePhaseCache phase_cache_{};

    LiveOrder t0_slot_[kLive]{};
    uint8_t t0_used_[kLive]{};
    LiveOrder live_slot_[kLive]{};
    int live_ref_[kLive]{};
    uint8_t live_used_[kLive]{};

    struct RecentRef {
        int ref;
        int front;
        int session;
        uint64_t tag;
        uint32_t name;
    };
    RecentRef recent_[kRecent]{};
    uint32_t recent_pos_{0};

    // Option exercise / abandon orders in flight. The counter callback arrives
    // on the API thread, so the slot is registered before ReqExecOrderInsert.
    struct ExecSlot {
        ExecNote note{};
        int ref{0};
        int front{0};
        int session{0};
        uint8_t used{0};
        uint8_t pad[3]{};
        char inst[32]{};
        char exchange[9]{};
        char sys_id[21]{};
    };
    static constexpr int kExecLive = 64;
    ExecSlot exec_slot_[kExecLive]{};
    TdExecFn exec_fn_{nullptr};
    void* exec_user_{nullptr};

    // Long-position snapshot from the latest position query. SHFE/INE exercise
    // orders must state today vs yesterday explicitly, so the trading thread
    // reads this snapshot without touching the API thread's query buffers.
    struct ExecPosSnap {
        uint32_t name{0};
        int64_t today{0};
        int64_t yday{0};
    };
    static constexpr int kExecPosCap = 64;
    ExecPosSnap exec_pos_[kExecPosCap]{};
    int exec_pos_n_{0};
    std::atomic<uint64_t> exec_pos_seq_{0};
    void update_exec_positions() noexcept;
    bool read_exec_position(uint32_t name, int64_t& today, int64_t& yday) const noexcept;

    PendQry qry_[kQry]{};
    LedgerFn ledger_fn_{nullptr};
    void* ledger_user_{nullptr};
    uint32_t ledger_acct_{1};
    bool ledger_asset_turn_{true}; // the counter allows one query per second
    uint8_t ledger_seen_{0};       // bit 0 account, bit 1 positions replied
    MultFn mult_fn_{nullptr};
    void* mult_user_{nullptr};
    LedgerAcc ledger_assets_{};
    LedgerAcc ledger_positions_{};

    // One-shot contract catalog. 0 idle, 1 query in flight, 2 published,
    // 3 given up after repeated errors.
    pitlane::InstrumentCatalog* catalog_{nullptr};
    uint8_t cat_state_{0};
    uint8_t cat_open_{0};
    int cat_req_{0};
    int cat_retry_{0};
    int64_t cat_sent_us_{0};
    int64_t cat_row_us_{0};
    int64_t cat_retry_at_us_{0};

    // Durable tag <-> counter handle mapping and the one-shot book recovery.
    trading_recovery::LiveOrderIndex index_;
    char index_path_[600]{};
    int32_t trading_day_{0};
    std::atomic<uint8_t> rec_phase_{kRecIdle};
    std::atomic<bool> recovered_{false};
    std::atomic<bool> rec_failed_{false};
    std::atomic<bool> index_broken_{false};
    int rec_req_{0};
    int64_t rec_start_us_{0};
    int64_t rec_sent_us_{0};
    int rec_retry_{0};
    int rec_timeout_ms_{15000};
    bool rec_cancel_orphans_{false};
    RecoveryStats rec_stats_{};
    RecOrder rec_orders_[trading_recovery::kIndexCap]{};
    int rec_order_n_{0};  // matched local rows, bounded by the index capacity
    RefKey ref_map_[kRefMapCap]{};
    uint64_t matched_[trading_recovery::kIndexCap / 64 + 1]{};
    // Failed attempts back off and retry; only after several do they escalate.
    int rec_fail_count_{0};
    int64_t rec_retry_at_us_{0};
    bool rec_escalated_{false};
    // Orphans the counter still works with no local tag: kept so a configured
    // grace window can withdraw them, and escalated when it is not.
    static constexpr int kOrphanCap = 64;
    RecOrder orphan_[kOrphanCap]{};
    int orphan_n_{0};
    int orphan_grace_ms_{0};
    int64_t orphan_deadline_us_{0};
    bool orphan_escalated_{false};
    RecoveryFn rec_fn_{nullptr};
    void* rec_user_{nullptr};
};

} // namespace pitlane
