// Command-line surface of the pitlane-trading console.
//
// The option names, defaults, and the "last positional argument is the conf"
// rule are part of the published interface; this header only moves them out of
// main.cpp so the entry point stays a composition root.

#pragma once

#include <cstdint>

namespace trading_app {

struct Options {
    // Positional: the live/paper conf.
    const char* conf_path = "conf/live.conf";

    // Inputs and outputs.
    const char* tape_path = nullptr;
    const char* record_path = nullptr;
    const char* record_block_path = nullptr;
    const char* record_mbo_path = nullptr;
    const char* study_path = nullptr;
    const char* out_path = nullptr;
    const char* md_export_src = nullptr;
    const char* convert_src = nullptr;
    const char* format = nullptr;
    int64_t fee_ppm = 2;
    // Access-layer feed: .mbo tape or UNIX stream of length-prefixed SameEvent.
    const char* mbo_feed = nullptr;
    const char* mbo_feed_alt = nullptr;
    const char* mbo_snapshot = nullptr;
    uint16_t mbo_venue = 1;
    int64_t mbo_tick = 1;
    int mbo_slots = 8;

    // Web console.
    const char* web_root = nullptr;
    const char* ops_conf = nullptr;
    const char* web_bind = nullptr;
    uint16_t web_port = 0;

    // Mode flags.
    bool full = false;
    bool serve = false;
    bool bench = false;
    bool backtest = false;
    bool research = false;
    bool mp = false;
    bool restart = false;
    bool reset_desk = false;
    // Passive maker backtest (queue-aware repricing) instead of the factor path.
    bool maker = false;
    int64_t maker_qty = 0;
    int64_t maker_join = 1;
    int64_t maker_min_edge = 1;
    int64_t maker_adverse = 1;
    int64_t maker_max_ahead_ppm = 2000000;
    int64_t maker_max_net = 0;
    int64_t maker_cooldown_us = 0;

    // Realizable portfolio backtest mode (--backtest --portfolio or --portfolio).
    bool portfolio = false;
    int64_t exec_mode = 0;
    int64_t exec_bars = 1;
    int64_t rebalance_bars = 1;
    int64_t buckets = 1;
    int64_t rebalance_threshold_ppm = 0;
    int64_t max_spread_ppm = 0;
    int64_t min_top_qty = 1;
    int64_t slippage_ppm = 0;
    int64_t allow_short = 1;
    int64_t skip_locked = 0;
    const char* data_catalog_dir = nullptr;

    // Role process selection.
    const char* role = nullptr;
    int role_seat = 0;                        // --role strat only
    uint32_t role_acct = 0;                   // --role strat: numeric account id (0 = default)
    int64_t role_qty = 0;                     // --role strat: strategy ticket size (0 = conf)
    const char* role_gw = nullptr;            // --gw-id: collector row identity
    const char* role_adapter_conf = nullptr;  // --adapter-conf override
    uint32_t role_cmd_seq = 0;                // --gw-seq: ignore commands up to here
    const char* cluster_conf = nullptr;

    uint32_t name_filter = 0;
};

// Parses argv. Unknown arguments are treated as the positional conf, which is
// the historical behaviour of this console.
void parse_args(int argc, char** argv, Options& out) noexcept;

// Writes the usage block to stderr.
void print_usage() noexcept;

}  // namespace trading_app
