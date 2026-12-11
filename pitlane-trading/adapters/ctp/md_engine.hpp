#pragma once

// CTP market-data adapter. The engine roles live in desk/; this file only talks to Thost.
//
// Every depth frame runs the same four steps in order:
//   raw fields -> ctp_decode -> CtpDepthBook::apply -> CtpPrintMaker::on_snap -> fanout
// The decoded snapshot and the reconstructed prints are published to the console
// through MarketBoard, and each step is timed into HopLedger.

#include "book.hpp"
#include "config.hpp"
#include "decode.hpp"
#include "fanout.hpp"
#include "../gateway.hpp"
#include "../seat_board.hpp"
#include "../market_view.hpp"
#include "pitlane/desk/instmap.hpp"
#include "pitlane/desk/md_engine.hpp"
#include "pitlane/desk/session.hpp"
#include "pitlane/time/cycle.hpp"
#include "pitlane/time/hops.hpp"

#include "ThostFtdcMdApi.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace pitlane {

class WireLog;

class CtpMdEngine : public MdEngine, public CThostFtdcMdSpi, public LiveMd {
public:
    using TickFn = MdTickFn;
    // The raw frame hook runs before the desk write and does not need a desk.
    // A collector role binds this to persist every depth frame and every
    // reconstructed print.
    using RawFn = RawTapFn;

    explicit CtpMdEngine(Account acct, trading::CtpCfg cfg);
    ~CtpMdEngine();

    bool set_up() override;
    void pre_run() override;
    void post_run() override;
    void loop_task() override { MdEngine::loop_task(); }
    bool subscribe(const char* const* codes, int n) override;
    void bind_desk(Desk* desk) override { Engine::bind_desk(desk); }
    void request_stop() override { Engine::request_stop(); }
    void set_quote_mask(unsigned mask) override { quote_mask = mask; }
    void set_publish_desk_quotes(bool on) override { publish_desk_quotes = on; }
    void set_quote_sink(MdQuoteSinkFn fn, void* user) noexcept override { MdEngine::set_quote_sink(fn, user); }
    void set_ladder_sink(MdLadderSinkFn fn, void* user) noexcept override { MdEngine::set_ladder_sink(fn, user); }

    void set_tick_fn(TickFn fn, void* user) noexcept override {
        tick_fn_ = fn;
        tick_user_ = user;
    }
    void set_raw_fn(RawFn fn, void* user) noexcept override {
        raw_fn_ = fn;
        raw_user_ = user;
    }
    // Collector mode: no desk is bound, quotes are not written, and every
    // decoded frame drives raw_fn_ instead.
    bool collector_capable() const noexcept override { return true; }
    void set_collector(bool on) noexcept override { collector_ = on; }
    void set_log(WireLog* log) noexcept { log_ = log; }
    void set_seats(SeatBoard* seats) noexcept { seats_ = seats; }
    const SeatBoard* seats() const noexcept { return seats_; }
    bool failed() const noexcept { return failed_.load(std::memory_order_acquire); }
    const InstMap& inst() const noexcept { return inst_; }

    // Upstream-driven subscription. The caller owns the decision (console or
    // strategy); the feed assigns the next name, subscribes, and publishes the
    // seat once the market thread has installed it in the InstMap. Called from
    // the role loop, never from the CTP callback.
    bool request_subscribe(const char* code) noexcept;
    // Withdraws one upstream subscription. The seat retires immediately and is
    // recycled after a short grace period, so late frames for the old code are
    // dropped rather than attributed to the next instrument in that slot.
    bool request_unsubscribe(const char* code) noexcept;
    bool request_unsubscribe_name(uint32_t name) noexcept;
    // Ages retiring seats. The role loop calls this every pass; the callback
    // installs/removes InstMap entries under the same small cold-path lock.
    void expire_retired(int64_t now_us) noexcept;
    static constexpr int64_t kRetireGraceUs = 2000000;
    // Pins one name in the small hot-book window the console renders, so a
    // selected instrument keeps showing depth even while other names tick.
    void set_focus(uint32_t name) noexcept { focus_.store(name, std::memory_order_relaxed); }

    // Read-only views for the ops console. The board is written on the market-data
    // thread; readers copy the whole snapshot under its seqlock.
    const MarketBoard& live() const noexcept { return live_; }
    const HopLedger& hops() const noexcept { return hops_; }
    const BookSet& books() const noexcept override { return books_; }
    const CtpFanout& fanout() const noexcept { return fan_; }

    void OnFrontConnected() override;
    void OnFrontDisconnected(int nReason) override;
    void OnRspUserLogin(CThostFtdcRspUserLoginField* pRspUserLogin, CThostFtdcRspInfoField* pRspInfo, int nRequestID,
                        bool bIsLast) override;
    void OnRspSubMarketData(CThostFtdcSpecificInstrumentField* pSpecificInstrument, CThostFtdcRspInfoField* pRspInfo,
                            int nRequestID, bool bIsLast) override;
    void OnRtnDepthMarketData(CThostFtdcDepthMarketDataField* pData) override;

    bool logged_in() const noexcept { return logged_in_.load(std::memory_order_acquire); }

private:
    // Shares the order-book set capacity so every catalogued instrument keeps its
    // own print maker and last book event.
    static constexpr int kMaxNames = CtpBookSet::kNames;
    static constexpr int kPrintRing = 64;
    static constexpr int kPrintsPerSnap = 4;

    static bool live_snap(void* user, const CtpSnap& s) noexcept;
    static bool live_print(void* user, const CtpPrint& p) noexcept;
    void mark_hot(uint32_t name) noexcept;
    void apply_dynamic_subs() noexcept;
    void push_print(const CtpPrint& p) noexcept;
    void publish_live(int64_t stamp_us) noexcept;
    uint64_t ns_of(uint64_t begin, uint64_t end) const noexcept {
        uint64_t ns = 0;
        (void)scale_span(scale_, begin, end, ns);
        return ns;
    }

    Account acct_;
    trading::CtpCfg cfg_;
    CThostFtdcMdApi* api_{nullptr};
    WireLog* log_{nullptr};
    int req_{0};
    std::atomic<bool> logged_in_{false};
    std::atomic<bool> failed_{false};
    InstMap inst_{};
    std::vector<std::string> pending_sub_;
    SeatBoard* seats_{nullptr};
    // Dynamic seat requests: the role loop writes one entry under a cold-path
    // lock; the market thread installs or removes the InstMap entry before it
    // decodes a tick, so the map stays single-threaded.
    struct DynSlot {
        char code[32]{};
        uint32_t name{0};
        int64_t free_at_us{0};
        uint8_t state{0};      // 0 free, 1 active, 2 retiring
        uint8_t installed{0};  // 1 when InstMap maps this code -> name
        uint8_t pad[6]{};
    };
    static constexpr int kDynSlots = kMaxNames;
    DynSlot dyn_[kDynSlots]{};
    std::atomic_flag dyn_lock_ = ATOMIC_FLAG_INIT;
    void dyn_guard() noexcept {
        while (dyn_lock_.test_and_set(std::memory_order_acquire)) cpu_relax();
    }
    void dyn_unguard() noexcept { dyn_lock_.clear(std::memory_order_release); }
    int dyn_find(const char* code) const noexcept {
        if (!code || !code[0]) return -1;
        for (int i = 0; i < kDynSlots; ++i) {
            if (dyn_[i].state != 0 && std::strcmp(dyn_[i].code, code) == 0) return i;
        }
        return -1;
    }
    uint32_t base_n_{0};
    std::atomic<uint32_t> focus_{0};
    TickFn tick_fn_{nullptr};
    void* tick_user_{nullptr};
    RawFn raw_fn_{nullptr};
    void* raw_user_{nullptr};
    bool collector_{false};

    CtpBookSet books_{};
    CtpPrintMaker prints_[kMaxNames]{};
    CtpFanout fan_{};
    MarketBoard live_{};
    HopLedger hops_{};
    CycleScale scale_{};

    uint32_t hot_[kMarketBooks]{};
    int hot_n_{0};
    uint8_t last_ev_[kMaxNames]{};
    CtpPrint ring_[kPrintRing]{};
    uint32_t ring_head_{0};
    uint32_t ring_n_{0};
    uint64_t decoded_{0};
    uint64_t decode_err_{0};
    uint64_t print_total_{0};
    bool scale_ok_{false};
};

} // namespace pitlane
