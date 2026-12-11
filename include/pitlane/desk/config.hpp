#pragma once

#include "pitlane/book/venue.hpp"
#include "pitlane/desk/broker.hpp"
#include "pitlane/desk/cash.hpp"
#include "pitlane/desk/region.hpp"
#include "pitlane/desk/yard.hpp"
#include "pitlane/match/kernel.hpp"
#include "pitlane/util/arena.hpp"
#include "pitlane/util/hint.hpp"

#include <cstddef>
#include <cstdint>

namespace pitlane {

// Startup configuration. Defaults match the compile-time constants in headers.
// Load once before map/desk open. Hot paths never read the file again.
// Omitted / empty keys keep defaults. normalize() clamps and may rewrite values,
// writing human-readable hints into the caller buffer (no heap).

struct PitConf {
    // [map]
    uint8_t map_hugepage{1};
    uint8_t map_lock{1};
    uint8_t map_prefault{1};
    int8_t map_numa_node{-1};
    char hugepage_dir[160]{"/dev/hugepages"};

    // [arena]
    uint8_t arena_hugepage{1};
    uint8_t arena_lock{1};
    uint8_t arena_prefault{1};
    int8_t arena_numa_node{-1};

    // [desk] ring / row caps
    uint32_t intent_cap{kIntentCap};
    uint32_t report_cap{kReportCap};
    uint32_t quote_cap{kQuoteCap};
    uint32_t algo_cap{kAlgoCap};
    uint32_t control_cap{kControlCap};
    uint32_t pulse_cap{kPulseCap};
    uint32_t print_cap{kPrintCap};
    uint32_t query_cap{kQueryCap};
    uint32_t pack_req_cap{kPackReqCap};
    uint32_t pack_rsp_cap{kPackRspCap};
    uint32_t log_cap{kLogCap};
    uint32_t sub_cap{kSubCap};
    uint32_t sig_cap{kSigCap};
    uint32_t mkt_cap{kMktCap};
    uint32_t rebuild_cap{kRebuildCap};
    uint32_t order_cap{kOrderCap};
    uint32_t quote_lite_cap{kQuoteLiteCap};
    uint32_t ladder_cap{kLadderCap};
    uint32_t ctl_ack_cap{kCtlAckCap};
    uint32_t exec_cap{kExecCap};
    uint32_t ext_ord_cap{kExtOrdCap};
    uint32_t ledger_cap{kLedgerCap};
    uint32_t mbo_cap{kMboCap};
    uint32_t seat_intent_cap{kSeatIntentCap};
    uint32_t signal_slots{kSignalSlots};
    uint32_t factor_names{static_cast<uint32_t>(kFactorNames)};
    uint32_t sample_names{static_cast<uint32_t>(kSampleNames)};
    uint32_t open_names{static_cast<uint32_t>(kOpenNames)};
    uint32_t signal_depth{kSignalDepth};
    uint32_t cash_cap{kCashCap};
    uint32_t hold_cap{kHoldCap};
    // Usable strategy seats. The physical seat_intents array is sized to
    // kMaxStrategySeats; this value selects how many lanes roles may use.
    uint32_t strategy_seats{kDefaultStrategySeats};

    // [capacity] component-side soft caps. The physical arrays stay at their
    // compile-time maxima, so the hot path never allocates or resizes.
    uint32_t paper_names{256};
    uint32_t paper_tickets{1024};
    uint32_t paper_depth{10};
    uint32_t paper_tags{2048};
    uint32_t match_orders{2048};
    uint32_t match_levels{256};
    uint32_t match_slots{1024};
    uint32_t match_tags{8192};
    uint32_t match_depth{32};
    uint32_t signal_producer_slots{8};
    uint32_t mbo_slots{8};
    uint32_t venue_hub_venues{4};
    // Aggregated venue book soft caps (pitlane-trading VenueHub). The physical
    // template ceilings are 1024 ticks / 1024 orders / 256 levels / 32 depth.
    uint32_t venue_hub_ticks{1024};
    uint32_t venue_hub_orders{1024};
    uint32_t venue_hub_levels{256};
    uint32_t venue_hub_depth{32};
    // Paper gateway routing table and backtest/paper kernel lane instrument
    // slots. Both clamp to their compile-time maxima in the owning component.
    uint32_t paper_legs{8};
    uint32_t kernel_lane_slots{32};

    // [broker] 0 on qty/notional/live turns that axis off.
    // *_limit_us defaults match a 60-second heartbeat, in microseconds.
    int64_t max_qty{0};
    int64_t max_notional{0};
    int max_live{0};
    int64_t ack_limit_us{60000000};
    int64_t life_limit_us{60000000};
    int64_t pull_limit_us{60000000};
    int broker_watch_cap{BrokerWatch::kCap};

    // [query] compile-time informational
    uint32_t query_engines{QueryFold::kEngines};
    uint32_t query_accounts{QueryFold::kAccounts};
    uint32_t query_queue{QueryFold::kQueue};
    uint32_t query_kinds{QueryFold::kKinds};

    // [host] applied once via conf_apply_host (best-effort; may need privileges)
    int host_cpu{-1};     // pin calling thread; <0 skip
    int host_policy{0};   // 0=skip, 1=FIFO, 2=RR
    int host_priority{0}; // SCHED_* priority when policy set
    int host_nice{0};     // set only when host_set_nice=1
    uint8_t host_set_nice{0};
    int64_t host_hugepages{-1};  // nr_hugepages ensure; <0 skip
    uint8_t host_thp_disable{1}; // 1 → thp_disable()
    uint8_t host_mlockall{1};    // 1 → mem_lock_all()
    int host_numa_node{-1};      // informational / for map default; -1 skip
    char host_irq_list[96]{};    // empty skip; else written to chosen irq via conf (caller supplies irq)

    // [shed] StayShed defaults (caller constructs StayShed with these)
    int64_t shed_target{0};
    int64_t shed_window{0};

    // [pace] TokenBook / Gcra defaults
    int64_t pace_burst{0};
    int64_t pace_rate{0};
    int64_t pace_per{1};
    int64_t pace_idle{0};
    int64_t gcra_interval{0};
    int64_t gcra_tolerance{0};

    // [collector] raw market-data tape. dir defaults to <work_dir>/md_raw at
    // run time; name separates counters that write under the same dir.
    // gateway names the row in gateways.conf the console monitors and the
    // collector host launches (default: name). The host is a role of its own;
    // --mp forks it when gateways.conf declares a collector row.
    char collector_dir[512]{};
    char collector_name[64]{};
    char collector_gateway[64]{};
    int64_t collector_flush_ms{1000};

    // [yard] startup-sized symbol/quote layout. Reserved at yard_open; the hot
    // path does not allocate.
    uint32_t yard_sym_slots{kYardSymSlotsDefault};
    uint32_t yard_quote_lanes{kYardQuoteLanesDefault};
    uint32_t yard_quote_depth{kYardQuoteDepthDefault};
    uint32_t yard_order_lanes{kYardOrderLanesDefault};
    uint32_t yard_trade_lanes{kYardTradeLanesDefault};
    uint32_t yard_rebuild_lanes{kYardRebuildLanesDefault};
    uint32_t yard_mix_lanes{kYardMixLanesDefault};
    uint32_t yard_order_depth{kYardOrderDepthDefault};
    uint32_t yard_trade_depth{kYardTradeDepthDefault};
    uint32_t yard_rebuild_depth{kYardRebuildDepthDefault};
    uint32_t yard_mix_depth{kYardMixDepthDefault};
    uint32_t yard_base_info_cap{kYardBaseInfoDefault};
    uint32_t yard_trade_time_cap{kYardTradeTimeDefault};

    // [study] study-scale defaults for caller-side factor/signal tables
    // (NamedFactorRing / FactorSeries). Not a shared mmap; hot path still fixed.
    uint32_t study_signal_pools{1000};
    uint32_t study_sample_pools{1000};
    uint32_t study_factor_pools{1000};
    uint32_t study_nonstruct_pools{1000};
    uint32_t study_sample_depth{100};
    uint32_t study_factor_depth{20};
    uint32_t study_nonstruct_depth{10};

    // [venue] paper match (delays in µs)
    int64_t venue_go_us[9]{};
    int64_t venue_pull_us[9]{};
    int64_t venue_rigid_extra{0};
    int64_t venue_lot{1};
    int64_t venue_notional_cap{0};
    int venue_rate_cap{0};
    int64_t venue_cancel_pow_x1000{1000}; // 1000 → cancel_pow 1.0
    uint8_t venue_trade_open{1};
    uint8_t venue_tape_first{0}; // prefer on_tape before quote cross
    uint8_t venue_rigid{1};     // same-side aggressor skip via tape_keep
};

struct StudyPlan {
    uint32_t signal_pools{1000};
    uint32_t sample_pools{1000};
    uint32_t factor_pools{1000};
    uint32_t nonstruct_pools{1000};
    uint32_t sample_depth{100};
    uint32_t factor_depth{20};
    uint32_t nonstruct_depth{10};
};

void conf_defaults(PitConf& conf) noexcept;

// err_line receives 1-based line on hard failure when non-null.
bool conf_load(const char* path, PitConf& conf) noexcept;
bool conf_load_ex(const char* path, PitConf& conf, int* err_line) noexcept;

int conf_normalize(PitConf& conf, char* hints, int hints_cap) noexcept;

MapOpt conf_map_opt(const PitConf& conf) noexcept;
ArenaOpt conf_arena_opt(const PitConf& conf) noexcept;
RiskCaps conf_risk_caps(const PitConf& conf) noexcept;
YardPlan conf_yard_plan(const PitConf& conf) noexcept;
StudyPlan conf_study_plan(const PitConf& conf) noexcept;
VenueCfg conf_venue_cfg(const PitConf& conf) noexcept;
PaperVenue::Caps conf_paper_caps(const PitConf& conf) noexcept;
MatchingKernel::Caps conf_match_caps(const PitConf& conf) noexcept;

bool desk_apply_conf(Desk& desk, const PitConf& conf) noexcept;
bool cash_apply_conf(CashBoard& board, const PitConf& conf) noexcept;
bool hold_apply_conf(HoldBoard& board, const PitConf& conf) noexcept;

// Best-effort host apply. Returns number of successful actions; writes hints for skips/fails.
int conf_apply_host(const PitConf& conf, char* hints, int hints_cap) noexcept;

} // namespace pitlane
