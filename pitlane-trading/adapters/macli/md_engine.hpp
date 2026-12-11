#pragma once

// 金证 maCli 股票行情适配器。SDK 类型关在 .cpp 里；对角色层只暴露 LiveMd。

#include "config.hpp"
#include "../gateway.hpp"

#include "pitlane/desk/md_engine.hpp"
#include "pitlane/desk/session.hpp"

#include <atomic>
#include <cstdint>
#include <string>

namespace pitlane {
namespace trading {

class MacliMdEngine : public MdEngine, public LiveMd {
public:
    MacliMdEngine(Account acct, MacliCfg cfg);
    ~MacliMdEngine() override;

    bool set_up() override;
    void pre_run() override;
    void post_run() override {}
    void request_stop() override;
    void loop_task() override;
    bool failed() const noexcept override { return failed_.load(std::memory_order_acquire); }
    bool logged_in() const noexcept override { return logged_in_.load(std::memory_order_acquire); }

    bool subscribe(const char* const* codes, int n) override;
    bool unsubscribe(const char* const* codes, int n) override;
    bool request_subscribe(const char* code) override;
    bool request_unsubscribe(const char* code) override;
    bool request_unsubscribe_name(uint32_t name) override;
    void expire_retired(int64_t) override {}
    void set_focus(uint32_t name) override { focus_.store(name, std::memory_order_relaxed); }

    void bind_desk(Desk* desk) override { Engine::bind_desk(desk); }
    void set_log(WireLog* log) override { log_ = log; }
    void set_seats(SeatBoard* seats) override { seats_ = seats; }
    void set_quote_mask(unsigned mask) override { quote_mask = mask; }
    void set_tick_fn(MdTickFn fn, void* user) override {
        tick_fn_ = fn;
        tick_user_ = user;
    }

    const MarketBoard& live() const noexcept override { return live_; }
    const HopLedger& hops() const noexcept override { return hops_; }
    const CtpBookSet& books() const noexcept override { return books_; }
    const InstMap& inst() const noexcept override { return inst_; }

    // 行情回调入口：参数是 ST_MKT_DATA*，类型留在 .cpp 里。
    void ingest(const void* data);

private:
    struct Impl;
    Impl* impl_{nullptr};

    Account acct_;
    MacliCfg cfg_;
    WireLog* log_{nullptr};
    SeatBoard* seats_{nullptr};
    MdTickFn tick_fn_{nullptr};
    void* tick_user_{nullptr};
    std::atomic<bool> logged_in_{false};
    std::atomic<bool> failed_{false};
    std::atomic<uint32_t> focus_{0};

    InstMap inst_{};
    CtpBookSet books_{};
    MarketBoard live_{};
    HopLedger hops_{};
    uint32_t next_name_{1};
    uint64_t local_seq_{0};

    friend class MacliMdSpi;
};

}  // namespace trading
}  // namespace pitlane
