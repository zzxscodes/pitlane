#pragma once

// XTP Pro trader adapter for A-share cash stock accounts. Desk TdClient /
// TdEngine stay broker-neutral; this file only talks to XTPX::API::TraderApi.

#include "config.hpp"
#include "../venue_phase.hpp"
#include "mapping.hpp"
#include "../gateway.hpp"
#include "../instrument_catalog.hpp"
#include "../seat_board.hpp"
#include "order_recovery.hpp"
#include "pitlane/desk/instmap.hpp"
#include "pitlane/desk/session.hpp"
#include "pitlane/desk/td_engine.hpp"
#include "pitlane/desk/types.hpp"
#include "pitlane/order/ledger_view.hpp"
#include "pitlane/order/style_flags.hpp"
#include "pitlane/time/cycle.hpp"
#include "pitlane/util/hint.hpp"

#include "xtpx_trader_api.h"

#include <atomic>
#include <cstdint>

namespace pitlane {

class WireLog;

class XtpTdClient : public XTPX::API::TraderSpi, public LiveTd {
public:
    static constexpr int kLive = 64;
    static constexpr int kRecent = 256;
    using AcceptFn = TdAcceptFn;
    using TradeFn = TdTradeFn;
    using DoneFn = TdDoneFn;
    using RejectFn = TdRejectFn;
    using LedgerFn = TdLedgerFn;
    using RecoveryFn = TdRecoveryFn;
    using MultFn = TdMultFn;
    using RecoveryStats = pitlane::RecoveryStats;

    explicit XtpTdClient(Account acct, trading::XtpCfg cfg);
    ~XtpTdClient() override;

    bool start() override;
    void stop() override;

    int insert(const Intent& in) override;
    int cancel(uint64_t tag, uint32_t name) override;
    int query_asset(const QueryNote& note) override;
    int query_position(const QueryNote& note) override;
    bool ready() const noexcept override { return ready_.load(std::memory_order_acquire); }
    bool failed() const noexcept override { return failed_.load(std::memory_order_acquire); }
    bool can_trade() const noexcept override {
        return ready_.load(std::memory_order_acquire) && recovered_.load(std::memory_order_acquire) &&
               !index_broken_.load(std::memory_order_acquire);
    }
    bool recovered() const noexcept override { return recovered_.load(std::memory_order_acquire); }
    const RecoveryStats& recovery_stats() const noexcept override { return rec_stats_; }
    bool ledger_seeded() const noexcept { return ledger_seen_ == 3; }
    bool recovery_failed() const noexcept { return rec_failed_.load(std::memory_order_acquire); }

    void set_recovery_policy(bool cancel_orphans) noexcept override { rec_cancel_orphans_ = cancel_orphans; }
    void set_recovery_timeout(int ms) noexcept override { rec_timeout_ms_ = ms > 0 ? ms : 15000; }
    void set_orphan_grace(int ms) noexcept override { orphan_grace_ms_ = ms > 0 ? ms : 0; }
    void set_recovery(RecoveryFn fn, void* user) noexcept override {
        rec_fn_ = fn;
        rec_user_ = user;
    }
    void recovery_poll(int64_t now_us) noexcept override;

    void bind_inst(const InstMap& map) noexcept override;
    void set_seats(const SeatBoard* seats) noexcept override { seats_ = seats; }
    const SeatBoard* seats() const noexcept { return seats_; }
    void set_scale(const CycleScale* scale) noexcept override { scale_ = scale; }
    void set_log(WireLog* log) noexcept override { log_ = log; }
    void set_accept(AcceptFn fn, void* user) noexcept override {
        accept_fn_ = fn;
        accept_user_ = user;
    }
    void set_trade(TradeFn fn, void* user) noexcept override {
        trade_fn_ = fn;
        trade_user_ = user;
    }
    void set_done(DoneFn fn, void* user) noexcept override {
        done_fn_ = fn;
        done_user_ = user;
    }
    void set_reject(RejectFn fn, void* user) noexcept override {
        reject_fn_ = fn;
        reject_user_ = user;
    }
    void set_report_sink(TdEngine* eng) noexcept override { eng_ = eng; }
    void set_ledger(LedgerFn fn, void* user) noexcept override {
        ledger_fn_ = fn;
        ledger_user_ = user;
    }
    void set_ledger_acct(uint32_t acct) noexcept override { ledger_acct_ = acct; }
    void set_instrument_mult(MultFn fn, void* user) noexcept override {
        mult_fn_ = fn;
        mult_user_ = user;
    }

    void query_ledger() noexcept override;
    void qry_expire(int64_t now_us) noexcept override;
    void set_catalog(pitlane::InstrumentCatalog* cat) noexcept override { catalog_ = cat; }
    void catalog_poll(int64_t now_us) noexcept override;

    PITLANE_HOT void note_t0(uint64_t tag, uint64_t t0_cycles, int64_t t0_us, uint64_t local_ns) noexcept override;

    void OnDisconnected(uint64_t session_id, int reason) override;
    void OnError(XTPX::API::XTPRI* error_info) override;
    void OnUnknownOrder(uint64_t order_xtp_id, uint64_t session_id) override;
    void OnOrderAck(XTPX::API::XTPOrderInfo* order_info, uint64_t session_id) override;
    void OnOrderEvent(XTPX::API::XTPOrderInfo* order_info, XTPX::API::XTPRI* error_info,
                      uint64_t session_id) override;
    void OnTradeEvent(XTPX::API::XTPTradeReport* trade_info, uint64_t session_id) override;
    void OnCancelOrderError(XTPX::API::XTPOrderCancelErrorInfo* cancel_info, XTPX::API::XTPRI* error_info,
                            uint64_t session_id) override;
    void OnQueryOrder(XTPX::API::XTPQueryOrderRsp* order_info, XTPX::API::XTPRI* error_info, int request_id,
                      bool is_last, uint64_t session_id) override;
    void OnQueryTrade(XTPX::API::XTPQueryTradeRsp* trade_info, XTPX::API::XTPRI* error_info, int request_id,
                      bool is_last, uint64_t session_id) override;
    void OnQueryPosition(XTPX::API::XTPQueryStkPositionRsp* position, XTPX::API::XTPRI* error_info, int request_id,
                         bool is_last, uint64_t session_id) override;
    void OnQueryAsset(XTPX::API::XTPQueryAssetRsp* asset, XTPX::API::XTPRI* error_info, int request_id,
                      bool is_last, uint64_t session_id) override;

private:
    void finish_ref(int ref) noexcept;
    int find_live(int ref) const noexcept;
    int find_live_any(int ref, uint64_t xtp_id, uint64_t cancel_id) const noexcept;
    int find_t0(uint64_t tag) const noexcept;
    bool find_tag(int ref, uint64_t& tag, uint32_t& name) const noexcept;
    void remember_live(const LiveOrder& lo) noexcept;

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
    // zeroing the large fixed arrays per query and a GCC -O3 ICE on
    // whole-aggregate assignment in this noexcept member.
    static void reset_ledger(LedgerAcc& acc) noexcept {
        acc.asset_n = 0;
        acc.position_n = 0;
        acc.stamp_us = 0;
    }
    void add_ledger_asset(const XTPX::API::XTPQueryAssetRsp& row, int64_t stamp_us) noexcept;
    void add_ledger_position(const XTPX::API::XTPQueryStkPositionRsp& row, int64_t stamp_us) noexcept;
    void emit_ledger(int kind, uint64_t req) noexcept;

    enum : uint8_t { kRecIdle = 0, kRecOrderSent = 1, kRecOrderDone = 2, kRecTradeSent = 3 };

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
    void handle_order_row(const XTPX::API::XTPOrderInfo& o, int64_t now_us) noexcept;
    void finish_order_query(int64_t now_us) noexcept;
    void handle_trade_row(const XTPX::API::XTPTradeReport& t) noexcept;
    RecOrder* find_rec(int ref) noexcept;
    void apply_trade_query(int64_t now_us) noexcept;
    void fail_recovery(const char* why) noexcept;
    void finish_recovery(int64_t now_us) noexcept;
    void escalate_orphans(int64_t now_us) noexcept;

    struct RefKey {
        int32_t ref{0};
        int32_t row{0};
    };
    static constexpr int kRefMapCap = 2048;
    void ref_map_clear() noexcept;
    void ref_map_build() noexcept;
    bool ref_map_find(int ref, int* row) const noexcept;
    int index_put(LiveOrder& lo, uint8_t state, int64_t filled, int64_t px, int64_t now_us) noexcept;
    void index_mark(uint64_t tag, uint8_t state, int64_t filled, int64_t px, int64_t now_us) noexcept;
    void index_update(uint64_t tag, int rec_row, uint8_t state, int64_t px, const char* exchange,
                      uint64_t order_xtp_id, int64_t now_us) noexcept;
    bool cancel_counter(const RecOrder& row) noexcept;
    int32_t parse_day(const char* text) const noexcept;
    bool publish_denied(const Intent& in, Why why, int64_t now_us) noexcept;

    Account acct_;
    trading::XtpCfg cfg_;
    XTPX::API::TraderApi* api_{nullptr};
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
    uint64_t session_id_{0};
    std::atomic<int> max_ref_{0};
    std::atomic<bool> ready_{false};
    std::atomic<bool> failed_{false};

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
    uint8_t live_accepted_[kLive]{};

    struct RecentRef {
        int ref;
        int front;
        int session;
        uint64_t tag;
        uint32_t name;
    };
    RecentRef recent_[kRecent]{};
    uint32_t recent_pos_{0};

    PendQry qry_[kQry]{};
    LedgerFn ledger_fn_{nullptr};
    void* ledger_user_{nullptr};
    uint32_t ledger_acct_{1};
    bool ledger_asset_turn_{true};
    uint8_t ledger_seen_{0};
    MultFn mult_fn_{nullptr};
    void* mult_user_{nullptr};
    LedgerAcc ledger_assets_{};
    LedgerAcc ledger_positions_{};

    pitlane::InstrumentCatalog* catalog_{nullptr};
    uint8_t cat_state_{0};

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
    int rec_order_n_{0};
    RefKey ref_map_[kRefMapCap]{};
    uint64_t matched_[trading_recovery::kIndexCap / 64 + 1]{};
    int rec_fail_count_{0};
    int64_t rec_retry_at_us_{0};
    bool rec_escalated_{false};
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
