// Paper, backtest, research, and export commands of the trading console.
//
// CLI --research and --backtest use the same FactorStrategy path as the web
// jobs and the multi-process strategy seat. The live loop and the multi-process
// host stay in main.cpp; the shared helpers they still call are declared here so
// the entry point keeps a single include.

#pragma once

#include "full_flow.hpp"
#include "pitlane/book/venue.hpp"
#include "pitlane/desk/config.hpp"
#include "pitlane/time/cycle.hpp"

#include <cstdint>

namespace trading_app {

// One slicing schedule for paper, backtest, and live. Research studies the
// factor on a two-second tape cadence; every mode holds for the same three
// bars, so live matches the schedule the backtest validated instead of a slower
// one only the live loop used.
inline constexpr int64_t kStudyBarUs = 2000000;
inline constexpr int64_t kParentGapUs = 2000000;
inline constexpr int64_t kHorizonUs = 3 * kStudyBarUs;
inline constexpr int64_t kSliceIntervalUs = 2000000;

int64_t wall_us() noexcept;
// The cash gate uses the account conf's `cash` field, which is in the same
// px*qty units as the RMS notional. Paper/backtest fall back to capital.
int64_t flow_cash(const pitlane::StratCfg& cfg) noexcept;
uint64_t to_ns(const pitlane::CycleScale& scale, uint64_t cycles) noexcept;
bool ensure_dir(const char* path);
bool warm_scale(pitlane::CycleScale& scale);
// Resolves the strategy config: explicit --study, else work_dir/research.conf,
// else the built-in default. Prints which source was used.
bool load_study(const char* study_path, const pitlane::Account& acct, pitlane::FlowCfg& fc);

// .plmd collector tape -> CSV or Parquet export; no desk or account needed.
// format: 0 = auto (.parquet output extension), 1 = CSV, 2 = Parquet.
int run_md_export(const char* src, const char* out, const char* format = nullptr);
// Convert internal/CSV/Parquet historical tapes (auto-detected input, output
// chosen by destination extension).
int run_convert(const char* src, const char* out, const char* format, uint32_t name_filter);
int run_research(const pitlane::Account& acct, const char* tape_path, const char* out_path,
                 uint32_t name_filter);

int run_paper(const pitlane::Account& acct, const pitlane::StratCfg& cfg, const pitlane::VenueCfg& vc,
              const char* record_path, const pitlane::PitConf* desk_conf = nullptr);
int run_paper_flow(const pitlane::Account& acct, const pitlane::StratCfg& cfg, const pitlane::VenueCfg& vc,
                   const pitlane::FlowCfg& fcfg, const char* record_path, bool web, uint16_t web_port,
                   const char* web_root, const char* ops_conf, const char* web_bind, const char* tape_file,
                   const pitlane::PitConf* desk_conf = nullptr, const char* sys_conf = nullptr);

// Passive maker parameters for --backtest --maker. The queue rule itself lives
// in the core (order/queue_policy.hpp); this is only the deployment shape.
struct MakerOpts {
    bool on{false};
    int64_t qty{1};
    int64_t join_ticks{1};
    int64_t min_edge_ticks{1};
    int64_t adverse_ticks{1};
    int64_t max_ahead_ppm{2000000};
    int64_t max_net{0};
    int64_t cooldown_us{0};
};

struct PortfolioOpts {
    bool on{false};
    uint8_t exec_mode{0};
    uint8_t exec_bars{1};
    int32_t rebalance_bars{1};
    uint8_t buckets{1};
    int64_t rebalance_threshold_ppm{0};
    int64_t max_spread_ppm{0};
    int64_t min_top_qty{1};
    int64_t slippage_ppm{0};
    uint8_t allow_short{1};
    uint8_t skip_locked{0};
};

int run_backtest(const pitlane::Account& acct, const pitlane::StratCfg& cfg, const pitlane::VenueCfg& vc,
                 const char* tape_path, const char* study_path, const char* record_path, uint32_t name_filter,
                 const MakerOpts& maker, const PortfolioOpts& portfolio, int64_t fee_ppm, bool web,
                 uint16_t web_port, const char* web_root, const char* ops_conf, const char* web_bind,
                 const pitlane::PitConf* desk_conf = nullptr, const char* sys_conf = nullptr);

// Prints a static dataset catalog for a directory (CLI --data-catalog).
int run_data_catalog(const char* dir);

}  // namespace trading_app
