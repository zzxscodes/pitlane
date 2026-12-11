#pragma once

// FIX 港股交易适配器（QuickFIX initiator，FIX 4.2）。角色层只看到 LiveTd。

#include "config.hpp"
#include "../gateway.hpp"

#include "pitlane/desk/session.hpp"

#include <atomic>
#include <cstdint>
#include <string>

namespace pitlane {
namespace trading {

class FixTdClient : public LiveTd {
public:
    struct Impl;

    FixTdClient(Account acct, FixCfg cfg);
    ~FixTdClient() override;

    bool start() override;
    void stop() override;
    bool ready() const noexcept override { return ready_.load(std::memory_order_acquire); }
    bool can_trade() const noexcept override { return ready_.load(std::memory_order_acquire); }
    bool failed() const noexcept override { return failed_.load(std::memory_order_acquire); }
    bool recovered() const noexcept override { return recovered_.load(std::memory_order_acquire); }
    const RecoveryStats& recovery_stats() const override { return stats_; }

    int insert(const Intent& in) override;
    int cancel(uint64_t tag, uint32_t name) override;
    void note_t0(uint64_t tag, uint64_t t0_cycles, int64_t t0_us, uint64_t local_ns) override;

    void recovery_poll(int64_t now_us) override { (void)now_us; }
    void qry_expire(int64_t now_us) override { (void)now_us; }
    void query_ledger() override;
    void catalog_poll(int64_t now_us) override { (void)now_us; }

    void bind_inst(const InstMap& map) override { (void)map; }
    void set_seats(const SeatBoard* seats) override { seats_ = seats; }
    void set_scale(const CycleScale* scale) override { scale_ = scale; }
    void set_log(WireLog* log) override { log_ = log; }
    void set_catalog(InstrumentCatalog* cat) override { (void)cat; }
    void set_report_sink(TdEngine* eng) override { eng_ = eng; }

    void set_accept(TdAcceptFn fn, void* user) override { accept_fn_ = fn; accept_user_ = user; }
    void set_trade(TdTradeFn fn, void* user) override { trade_fn_ = fn; trade_user_ = user; }
    void set_done(TdDoneFn fn, void* user) override { done_fn_ = fn; done_user_ = user; }
    void set_reject(TdRejectFn fn, void* user) override { reject_fn_ = fn; reject_user_ = user; }
    void set_ledger(TdLedgerFn fn, void* user) override { ledger_fn_ = fn; ledger_user_ = user; }
    void set_ledger_acct(uint32_t acct) override { ledger_acct_ = acct; }
    void set_instrument_mult(TdMultFn fn, void* user) override { mult_fn_ = fn; mult_user_ = user; }

    void set_recovery_policy(bool cancel_orphans) override { (void)cancel_orphans; }
    void set_recovery_timeout(int ms) override { (void)ms; }
    void set_orphan_grace(int ms) override { (void)ms; }
    void set_recovery(TdRecoveryFn fn, void* user) override { rec_fn_ = fn; rec_user_ = user; }

private:
    Impl* impl_{nullptr};

    Account acct_;
    FixCfg cfg_;
    const SeatBoard* seats_{nullptr};
    const CycleScale* scale_{nullptr};
    WireLog* log_{nullptr};
    TdEngine* eng_{nullptr};

    std::atomic<bool> ready_{false};
    std::atomic<bool> failed_{false};
    std::atomic<bool> recovered_{false};
    RecoveryStats stats_{};
    uint32_t ledger_acct_{1};

    TdAcceptFn accept_fn_{nullptr};
    void* accept_user_{nullptr};
    TdTradeFn trade_fn_{nullptr};
    void* trade_user_{nullptr};
    TdDoneFn done_fn_{nullptr};
    void* done_user_{nullptr};
    TdRejectFn reject_fn_{nullptr};
    void* reject_user_{nullptr};
    TdLedgerFn ledger_fn_{nullptr};
    void* ledger_user_{nullptr};
    TdMultFn mult_fn_{nullptr};
    void* mult_user_{nullptr};
    TdRecoveryFn rec_fn_{nullptr};
    void* rec_user_{nullptr};

    friend class FixSpi;
};

}  // namespace trading
}  // namespace pitlane
