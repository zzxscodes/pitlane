#pragma once

// Operator monitoring board: every health signal as one indicator row with a
// current value, a warn and a critical threshold, and a tripped flag.
//
// The console used to show a single level plus a bitmask, which tells an
// operator that something is wrong but not which signal or how close the others
// are. A monitor terminal instead lists each indicator with `current`,
// `warn`, `critical`, and `level`, aggregated per subsystem, account, strategy,
// product and market. This header holds that shape, plus the risk-indicator
// naming the desk uses for the six aggregation axes.
//
// Everything is a fixed table: the publisher (the trading thread) writes rows,
// a seqlock lets HTTP threads copy one row at a time, and no call allocates or
// takes a lock. A zero `warn` or `critical` disables that band.

#include "pitlane/ops/health.hpp"
#include "pitlane/time/cycle.hpp"
#include "pitlane/util/hint.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace pitlane {

// How an indicator is compared. A rate that must stay below a ceiling is the
// common case; a balance that must stay above a floor is the other.
enum class IndicatorMode : uint8_t { Below = 0, Above = 1 };

// Where the value came from, so the console can group the board.
enum class IndicatorGroup : uint8_t {
    Host = 0,    // cpu, memory, disk, fds, heartbeat
    Flow = 1,    // order rate, reject rate, cancel ratio, place amount
    Risk = 2,    // position, notional, drawdown
    Counter = 3, // gateway state, recovery, timeouts
    App = 4,     // subsystem / process liveness
    Count = 5,
};

inline const char* indicator_group_name(IndicatorGroup g) noexcept {
    switch (g) {
    case IndicatorGroup::Host:
        return "host";
    case IndicatorGroup::Flow:
        return "flow";
    case IndicatorGroup::Risk:
        return "risk";
    case IndicatorGroup::Counter:
        return "counter";
    case IndicatorGroup::App:
        return "app";
    default:
        return "other";
    }
}

// The six aggregation axes the desk reports risk on. A row names its axis and
// the key that identifies the bucket within it, e.g. axis = AccountMarket,
// key = "acct=1;mkt=SH".
enum class RiskAxis : uint8_t {
    Product = 0,
    Account = 1,
    Strategy = 2,
    ProductStrategy = 3,
    AccountStrategy = 4,
    AccountMarket = 5,
};

inline const char* risk_axis_name(RiskAxis a) noexcept {
    switch (a) {
    case RiskAxis::Product:
        return "product";
    case RiskAxis::Account:
        return "account";
    case RiskAxis::Strategy:
        return "strategy";
    case RiskAxis::ProductStrategy:
        return "product&strategy";
    case RiskAxis::AccountStrategy:
        return "account&strategy";
    case RiskAxis::AccountMarket:
        return "account&market";
    }
    return "product";
}

// Stable short name of a risk indicator, used as the row `name` and as a JSON
// key. These are the counters a risk desk watches per bucket.
inline const char* risk_indicator_name(int i) noexcept {
    switch (i) {
    case 0:
        return "total_place_cnt";
    case 1:
        return "total_cancel_cnt";
    case 2:
        return "count_cancel_ratio";
    case 3:
        return "total_place_amount";
    case 4:
        return "total_cancel_amount";
    case 5:
        return "amount_cancel_ratio";
    case 6:
        return "sec_order_flow";
    case 7:
        return "position_qty";
    case 8:
        return "order_notional";
    case 9:
        return "drawdown_ppm";
    // The desk also bounds orders and amount per minute, splits market from
    // limit orders, and counts cancels within a second. Reporting them apart is
    // what lets an operator tell a burst of market orders from a burst of
    // cancels, which one order count hides.
    case 10:
        return "order_cnt_1m";
    case 11:
        return "place_amount_1m";
    case 12:
        return "market_order_cnt_1m";
    case 13:
        return "limit_order_cnt_1m";
    case 14:
        return "cancel_cnt_1s";
    }
    return "unknown";
}

inline constexpr int kRiskIndicatorCount = 15;
inline constexpr int kIndicatorNameLen = 24;
inline constexpr int kIndicatorKeyLen = 40;
inline constexpr int kMonitorRows = 1024;

// One indicator row. `warn` and `critical` are the two bands; `level` is
// derived by `indicator_level` so a reader never has to re-derive it.
struct IndicatorRow {
    char name[kIndicatorNameLen]{};
    char key[kIndicatorKeyLen]{}; // the bucket within the axis, "" for host rows
    IndicatorGroup group{IndicatorGroup::Host};
    RiskAxis axis{RiskAxis::Product};
    IndicatorMode mode{IndicatorMode::Below};
    int64_t current{0};
    int64_t warn{0};
    int64_t critical{0};
    uint8_t level{0}; // 0 ok, 1 warn, 2 critical
    uint8_t used{0};
};

// Level of one value against its bands. A disabled band (<= 0) never trips, so
// an unconfigured indicator reports ok rather than claiming a breach.
inline uint8_t indicator_level(int64_t current, int64_t warn, int64_t critical, IndicatorMode mode) noexcept {
    if (mode == IndicatorMode::Above) {
        // A floor: `critical` is the higher bar, so dropping under it is worse
        // than dropping under only the warn bar. Two nested bands make sense, so
        // a value between warn and critical is a warning and one below critical
        // is critical.
        if (critical > 0 && current < critical)
            return 2;
        if (warn > 0 && current < warn)
            return 1;
        return 0;
    }
    // A ceiling: a value at or above the band trips it, and critical is the
    // higher threshold.
    if (critical > 0 && current >= critical)
        return 2;
    if (warn > 0 && current >= warn)
        return 1;
    return 0;
}

inline void indicator_set(IndicatorRow& r, const char* name, const char* key, IndicatorGroup g, RiskAxis axis,
                          IndicatorMode mode, int64_t current, int64_t warn, int64_t critical) noexcept {
    std::snprintf(r.name, sizeof r.name, "%s", name ? name : "");
    std::snprintf(r.key, sizeof r.key, "%s", key ? key : "");
    r.group = g;
    r.axis = axis;
    r.mode = mode;
    r.current = current;
    r.warn = warn;
    r.critical = critical;
    r.level = indicator_level(current, warn, critical, mode);
    r.used = 1;
}

// Turns the raw host sample into indicator rows against one limit set. Returns
// the number of rows written. A limit of zero leaves that row's bands off, so a
// deployment that does not care about a signal does not have to configure it.
inline int indicators_from_health(const HealthSample& h, const HealthLimits& lim, IndicatorRow* out, int cap) noexcept {
    if (!out || cap <= 0)
        return 0;
    int n = 0;
    const auto add = [&](const char* name, int64_t cur, int64_t warn, int64_t critical) {
        if (n >= cap)
            return;
        // Warn sits at 80% of the hard limit, matching the health evaluator, so
        // the indicator board and the alarm ring agree on "getting close".
        const int64_t w = warn > 0 ? warn : (critical > 0 ? critical / 5 * 4 : 0);
        indicator_set(out[n++], name, "", IndicatorGroup::Host, RiskAxis::Product, IndicatorMode::Below, cur, w,
                      critical);
    };
    add("cpu_ppm", h.cpu_ppm, 0, lim.cpu_ppm);
    add("mem_ppm", h.mem_ppm, 0, lim.mem_ppm);
    add("disk_used_ppm", h.disk_used_ppm, 0, lim.disk_ppm);
    add("fds", h.fds, 0, lim.fds);
    add("heartbeat_us", h.heartbeat_us, 0, lim.heartbeat_us);
    // Blocked-on-I/O share, so a disk-bound stall shows on the board next to the
    // ratio it inflates, not only in the CPU breakdown. Zero limit keeps it off.
    add("cpu_iowait_ppm", h.cpu_iowait_ppm, 0, lim.iowait_ppm);
    add("threads", h.threads, 0, 0); // reported, never tripped
    add("load_ppm", h.load_ppm, 0, 0);
    // A floor indicator: a positive rate means the feed is alive.
    if (n < cap) {
        indicator_set(out[n++], "rx_bps", "", IndicatorGroup::Host, RiskAxis::Product, IndicatorMode::Below, h.rx_bps,
                      0, 0);
    }
    return n;
}

// Published board. One writer, many readers, one row per indicator.
class MonitorBoard {
public:
    // One increment here and one in `finish`, so the generation is odd only
    // while a publish is in flight. A reader that sees an even generation knows
    // the rows are stable; two increments here would leave it odd for good and
    // every read would fail.
    void begin() noexcept {
        gen_.fetch_add(1, std::memory_order_acq_rel);
        n_ = 0;
        tripped_ = 0;
    }

    bool add(const IndicatorRow& r) noexcept {
        if (n_ >= kMonitorRows)
            return false;
        row_[n_++] = r;
        if (r.level > 0)
            ++tripped_;
        return true;
    }

    void finish() noexcept { gen_.fetch_add(1, std::memory_order_release); }

    int count() const noexcept { return n_; }
    int tripped() const noexcept { return tripped_; }
    uint32_t generation() const noexcept { return gen_.load(std::memory_order_acquire); }

    // Copies one row; returns false when the generation moved during the copy.
    bool at(int i, IndicatorRow& out) const noexcept {
        if (i < 0 || i >= n_)
            return false;
        for (int spin = 0; spin < 64; ++spin) {
            const uint32_t g = gen_.load(std::memory_order_acquire);
            if (g & 1u) {
                cpu_relax();
                continue;
            }
            out = row_[i];
            std::atomic_thread_fence(std::memory_order_acquire);
            if (gen_.load(std::memory_order_relaxed) == g)
                return true;
        }
        return false;
    }

    // Highest level across the board, so the header pill needs one read.
    uint8_t worst_level() const noexcept {
        uint8_t w = 0;
        for (int i = 0; i < n_; ++i) {
            if (row_[i].level > w)
                w = row_[i].level;
        }
        return w;
    }

private:
    IndicatorRow row_[kMonitorRows]{};
    int n_{0};
    int tripped_{0};
    std::atomic<uint32_t> gen_{0};
};

} // namespace pitlane
