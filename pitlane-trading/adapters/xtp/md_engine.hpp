#pragma once

// XTP Pro market-data adapter for A-share stocks. The engine roles live in
// desk/; this file only talks to XTPX::API::QuoteApi.
//
// Every depth frame runs the same four steps in order:
//   XTPMD fields -> xtp_decode_md (10 levels) -> DepthBook::apply -> PrintBuilder::on_snap -> fanout
// The raw collector tap receives the five-level RawFrame; the decoded snapshot
// and reconstructed prints are published to the console through MarketBoard.

#include "config.hpp"
#include "decode.hpp"
#include "../book_view.hpp"
#include "../md_fanout.hpp"
#include "../gateway.hpp"
#include "../market_view.hpp"
#include "../md_types.hpp"
#include "../seat_board.hpp"
#include "pitlane/desk/instmap.hpp"
#include "pitlane/desk/md_engine.hpp"
#include "pitlane/desk/session.hpp"
#include "pitlane/time/cycle.hpp"
#include "pitlane/time/hops.hpp"

#include "xtpx_quote_api.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace pitlane {

class WireLog;

class XtpMdEngine : public MdEngine, public XTPX::API::QuoteSpi, public LiveMd {
public:
    using TickFn = MdTickFn;
    using RawFn = RawTapFn;

    explicit XtpMdEngine(Account acct, trading::XtpCfg cfg);
    ~XtpMdEngine();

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
    bool collector_capable() const noexcept override { return true; }
    void set_collector(bool on) noexcept override { collector_ = on; }
    void set_log(WireLog* log) noexcept { log_ = log; }
    void set_seats(SeatBoard* seats) noexcept { seats_ = seats; }
    const SeatBoard* seats() const noexcept { return seats_; }
    bool failed() const noexcept { return failed_.load(std::memory_order_acquire); }
    const InstMap& inst() const noexcept { return inst_; }

    bool request_subscribe(const char* code) noexcept;
    bool request_unsubscribe(const char* code) noexcept;
    bool request_unsubscribe_name(uint32_t name) noexcept;
    void expire_retired(int64_t now_us) noexcept;
    static constexpr int64_t kRetireGraceUs = 2000000;
    void set_focus(uint32_t name) noexcept { focus_.store(name, std::memory_order_relaxed); }

    const MarketBoard& live() const noexcept { return live_; }
    const HopLedger& hops() const noexcept { return hops_; }
    const BookSet& books() const noexcept override { return books_; }
    const Fanout& fanout() const noexcept { return fan_; }

    void OnDisconnected(int reason) override;
    void OnError(XTPX::API::XTPRI* error_info) override;
    void OnSubMarketData(XTPX::API::XTPST* ticker, XTPX::API::XTPRI* error_info, bool is_last) override;
    void OnDepthMarketData(XTPX::API::XTPMD* market_data, int64_t bid1_qty[], int32_t bid1_count,
                           int32_t max_bid1_count, int64_t ask1_qty[], int32_t ask1_count,
                           int32_t max_ask1_count) override;

    bool logged_in() const noexcept { return logged_in_.load(std::memory_order_acquire); }

private:
    static constexpr int kMaxNames = BookSet::kNames;
    static constexpr int kPrintRing = 64;
    static constexpr int kPrintsPerSnap = 4;

    static bool live_snap(void* user, const DepthSnap& s) noexcept;
    static bool live_print(void* user, const PrintEvent& p) noexcept;
    void mark_hot(uint32_t name) noexcept;
    void apply_dynamic_subs() noexcept;
    void push_print(const PrintEvent& p) noexcept;
    void publish_live(int64_t stamp_us) noexcept;
    bool sub_codes(const std::vector<std::string>& codes, bool unsubscribe) noexcept;
    bool sub_one(const char* code, bool unsubscribe) noexcept;
    void subscribe_initial() noexcept;
    uint64_t ns_of(uint64_t begin, uint64_t end) const noexcept {
        uint64_t ns = 0;
        (void)scale_span(scale_, begin, end, ns);
        return ns;
    }

    Account acct_;
    trading::XtpCfg cfg_;
    XTPX::API::QuoteApi* api_{nullptr};
    WireLog* log_{nullptr};
    std::atomic<bool> logged_in_{false};
    std::atomic<bool> failed_{false};
    InstMap inst_{};
    std::vector<std::string> pending_sub_;
    SeatBoard* seats_{nullptr};
    struct DynSlot {
        char code[32]{};
        uint32_t name{0};
        int64_t free_at_us{0};
        uint8_t state{0};
        uint8_t installed{0};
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

    BookSet books_{};
    PrintBuilder prints_[kMaxNames]{};
    Fanout fan_{};
    MarketBoard live_{};
    HopLedger hops_{};
    CycleScale scale_{};

    uint32_t hot_[kMarketBooks]{};
    int hot_n_{0};
    uint8_t last_ev_[kMaxNames]{};
    PrintEvent ring_[kPrintRing]{};
    uint32_t ring_head_{0};
    uint32_t ring_n_{0};
    uint64_t decoded_{0};
    uint64_t decode_err_{0};
    uint64_t print_total_{0};
    bool scale_ok_{false};
};

} // namespace pitlane
