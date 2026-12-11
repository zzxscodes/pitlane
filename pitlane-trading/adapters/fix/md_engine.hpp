#pragma once

// FIX 港股适配器的行情占位。FIX 通道在本项目里只承载交易；港股行情由
// 交易所/行情商单独提供，没有纳入 FIX 会话，因此这里只维护可交易标的
// 列表和席位，控制台可人工下单，策略需要行情时应另配行情适配器。

#include "../gateway.hpp"

#include "pitlane/desk/md_engine.hpp"
#include "pitlane/desk/session.hpp"

#include <atomic>
#include <cstdint>

namespace pitlane {
namespace trading {

class FixMdEngine : public MdEngine, public LiveMd {
public:
    FixMdEngine(Account acct, const char* /*unused*/) : acct_(std::move(acct)) {}

    bool set_up() override;
    void pre_run() override {}
    void post_run() override {}
    void request_stop() override {}
    void loop_task() override {}
    bool failed() const noexcept override { return false; }
    bool logged_in() const noexcept override { return true; }

    bool request_subscribe(const char* code) override;
    bool request_unsubscribe(const char* code) override;
    bool unsubscribe_name(uint32_t name) noexcept { (void)name; return true; }
    bool request_unsubscribe_name(uint32_t name) override;
    void expire_retired(int64_t) override {}
    void set_focus(uint32_t name) override { focus_.store(name, std::memory_order_relaxed); }
    bool subscribe(const char* const* codes, int n) override;

    void bind_desk(Desk* desk) override { Engine::bind_desk(desk); }
    void set_log(WireLog*) override {}
    void set_seats(SeatBoard* seats) override { seats_ = seats; }
    void set_quote_mask(unsigned) override {}
    void set_tick_fn(MdTickFn, void*) override {}

    const MarketBoard& live() const noexcept override { return live_; }
    const HopLedger& hops() const noexcept override { return hops_; }
    const CtpBookSet& books() const noexcept override { return books_; }
    const InstMap& inst() const noexcept override { return inst_; }

private:
    Account acct_;
    SeatBoard* seats_{nullptr};
    InstMap inst_{};
    CtpBookSet books_{};
    MarketBoard live_{};
    HopLedger hops_{};
    std::atomic<uint32_t> focus_{0};
    uint32_t next_name_{1};
};

}  // namespace trading
}  // namespace pitlane
