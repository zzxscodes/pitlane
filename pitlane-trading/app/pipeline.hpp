// Paper, backtest, research, and export commands of the trading console.
//
// These were the offline halves of main.cpp. The live loop and the multi-process
// host stay in main.cpp; the shared helpers they still call are declared here so
// the entry point keeps a single include.

#pragma once

#include "full_flow.hpp"
#include "pitlane/book/venue.hpp"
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

// .plmd collector tape -> CSV/parquet-free export; no desk or account needed.
int run_md_export(const char* src, const char* out);
int run_research(const pitlane::Account& acct, const char* tape_path, const char* out_path,
                 uint32_t name_filter);

int run_paper(const pitlane::Account& acct, const pitlane::StratCfg& cfg, const pitlane::VenueCfg& vc,
              const char* record_path);
int run_paper_flow(const pitlane::Account& acct, const pitlane::StratCfg& cfg, const pitlane::VenueCfg& vc,
                   const pitlane::FlowCfg& fcfg, const char* record_path, bool web, uint16_t web_port,
                   const char* web_root, const char* ops_conf, const char* web_bind, const char* tape_file);
int run_backtest(const pitlane::Account& acct, const pitlane::StratCfg& cfg, const pitlane::VenueCfg& vc,
                 const char* tape_path, const char* study_path, const char* record_path, uint32_t name_filter,
                 bool web, uint16_t web_port, const char* web_root, const char* ops_conf, const char* web_bind);

}  // namespace trading_app
