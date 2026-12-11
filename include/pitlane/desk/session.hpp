#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pitlane {

// Broker-neutral session and runtime paths. Venue credentials, fronts, and
// venue-private keys belong to the adapter that consumes them; the core only
// sees instruments and filesystem locations. Startup only: the hot path does
// not reload this.
struct Account {
    std::vector<std::string> instruments;
    // Optional global numeric names for `instruments`. A single-counter role
    // leaves this empty and uses 1..N; a multi-gateway host assigns each
    // gateway its own subset while preserving the desk-wide instrument names.
    std::vector<uint32_t> instrument_names;
    // First numeric name a gateway may assign to a dynamically subscribed code.
    // 0 keeps the historical count-based allocation.
    uint32_t dyn_name_base{0};

    std::string work_dir{"./run"};
    std::string flow_md_dir;
    std::string flow_td_dir;
    std::string desk_path;
    std::string log_path;
    int host_cpu{-1};
};

struct StratCfg {
    int64_t buy_px_x10000{999999999};
    int64_t max_spread_x10000{200};
    int64_t order_qty{1};
    int64_t min_order_gap_us{3000000};
    int max_live_orders{2};
    int t2t_samples{50};
    int connect_timeout_s{30};
    int paper{0}; // 0 live counter, 1 paper center
    // Opening equity for the flow's performance curve, in the same units as
    // PnL marks (1e-4 price x quantity). The curve and its drawdown ratio are
    // measured against this, not against the PnL swing itself.
    int64_t capital{1000000};
    // Pre-trade cash gate, in the same units as px*qty (1e-4 price x quantity).
    // 0 falls back to capital for paper/backtest; live should set it explicitly.
    int64_t cash{0};
    // 1: the strategy runs in its own process and the engine only executes the
    // intents it receives. 0 keeps the historical in-engine strategy.
    int strategy_remote{0};
    // Out-of-process strategy seats this host runs. Each seat is one strategy
    // process with its own intent lane; the supervisor forks that many. 0 or 1
    // is a single strategy. Clamped to [1, kMaxStrategySeats] by the launcher.
    int strategy_seats{1};
    // Built-in C++ strategy processes the supervisor forks. -1 keeps the
    // historical one-process-per-seat behaviour; 0 lets external C++/Python
    // strategy processes own every configured seat.
    int strategy_spawn{-1};
    // 1: run one local gateway process per gateways.conf md/td row. A dedicated
    // host process owns the shared desk and console bridge; no consensus daemon
    // is started.
    int gateway_processes{0};
    // 1: an out-of-process strategy stamps its intents as manual (operator
    // driven); 0 stamps them as auto.
    int strategy_manual{0};
    // 1: the strategy seat consumes signal bars from the desk broadcast lane
    // instead of computing factors in process. The host then runs the signal
    // role (or the operator starts `--role signal`) so the lane has a writer.
    int strategy_signal{0};
    // 1: run the dedicated signal producer even when no built-in seat consumes
    // it (for example an external Python strategy reads the same lane).
    int signal_role{0};
    // Minimum spacing between signal bars for one instrument, in microseconds.
    // Quotes still feed the factor; only the broadcast write is throttled.
    int64_t signal_gap_us{10000};
    // Built-in strategy process: momentum threshold, ticket size, and cooldown.
    int64_t strategy_threshold_ppm{10};
    int64_t strategy_qty{1};
    int64_t strategy_cooldown_us{2000000};
};

bool load_account_conf(const char* path, Account& acct, StratCfg& strat, std::string& err);

// PITLANE_WORK_DIR overrides the conf's work_dir. Adapter-owned credentials
// are read by the adapter (see pitlane-trading/adapters/<name>/config.hpp).
void apply_account_env(Account& acct);

// Fill empty path fields from work_dir. Flow dirs gain a trailing slash.
void resolve_runtime_paths(Account& acct);

} // namespace pitlane
