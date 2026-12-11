#pragma once

#include <cstdint>
#include <cstring>

namespace pitlane {

// Settings shared by the control plane, the risk guard, and the example loader.
// A zero limit is off. Quantities are board lots, prices are integer ticks.

struct OpsPolicy {
    int64_t max_manual_qty{10};
    int64_t max_manual_notional{500000000};
    int32_t max_manual_per_min{30};
    int64_t max_daily_loss{0};
    int64_t max_drawdown_ppm{0};
    int32_t max_reject_ppm{300000};
    int64_t stale_tick_us{5000000};
    // Absolute tick-to-tick move in ppm. Zero disables the jump monitor.
    int64_t max_jump_ppm{50000};
    // Master switch for the automatic post-trade risk guard. Zero disables
    // automatic blocks and halts; manual halt/resume still works. Individual
    // thresholds above are off when zero, and `stale_tick_us = 0` disables the
    // stale-tick and market-data freshness check.
    uint8_t risk_guard{1};
    // Consecutive-reject breaker for strategy orders. Zero disables it;
    // strategy_reject_limit is the number of consecutive rejections that trips
    // a cooldown of strategy_pause_us. Manual tickets are never affected.
    uint8_t strategy_breaker{1};
    int32_t strategy_reject_limit{20};
    int64_t strategy_pause_us{30000000};
    // 1 refuses a manual or algorithmic order while the instrument's session
    // ladder says the venue is not taking orders. Cancels are never gated, and
    // a product without a ladder (an unmodelled class, a US name) is never
    // blocked. Set 0 for a paper run that ignores venue hours.
    uint8_t session_gate{1};
    // 1 refuses a market order in a call auction and in the after-hours tail,
    // where one price prints and an exchange does not take an unpriced order.
    // A limit at the touch still passes. Set 0 to let the ticket through.
    uint8_t session_auction_price{1};
    // Strategies that skip the per-order risk gate: limits, self-trade,
    // blacklists, board lot and settlement. A market maker or a spread engine
    // that prices its own risk is the intended caller. The venue-state gates
    // (halt, pause, link down, recovering counter book) still apply, and every
    // bypass is counted so the console can show an unguarded strategy rather
    // than merely omit it. Configured as `risk_exempt = <id>[,<id>...]`.
    char risk_exempt[192]{};
    // How long a role may go without stamping its shared heartbeat before the
    // console calls it stalled. A role stamps at least once a second, so the
    // default tolerates a few missed beats without paging on scheduler jitter.
    int64_t role_stale_us{5000000};
    // Startup-only manual execution capacities. Arrays are fixed at compile
    // time (physical maxima live in ops/command.hpp); load_ops_conf clamps these
    // values and the console applies them before the first command. Reload
    // leaves them unchanged so active parents cannot be re-indexed.
    int32_t basket_legs{32};    // legs per /api/basket request, max 64
    int32_t basket_slots{8};    // active target-position baskets, max 16
    int32_t algo_slots{16};     // active algorithm parents, max 32
    int32_t algo_curve{32};     // VWAP curve weights per parent, max 64
    int32_t cond_slots{64};     // conditional orders kept, max 128
    int32_t chase_slots{32};    // chase orders kept, max 64
    int32_t netting_rows{64};   // basket-netting preview rows per side, max 128
    // Per-indicator ceilings for the operator board, in the same units the
    // board reports. A zero leaves that band off, so a deployment only states the
    // limits it cares about. These are file keys on purpose: a threshold is
    // operations policy, not trading data, and an operator should be able to
    // change one without a rebuild or a table edit.
    struct Thresholds {
        int64_t cpu_ppm{900000};
        int64_t mem_ppm{900000};
        int64_t disk_ppm{900000};
        int64_t fds{4096};
        int64_t heartbeat_us{2000000};
        // Share of the box blocked on I/O. Off by default: a healthy box idles at
        // zero, and a deployment that does not write to the same spindle as its
        // order path has no reason to page on this.
        int64_t iowait_ppm{0};
        int64_t order_cnt_1m{0};
        int64_t place_amount_1m{0};
        int64_t cancel_cnt_1s{0};
        int64_t count_cancel_ratio_ppm{0};
        int64_t amount_cancel_ratio_ppm{0};
    } limits{};
};

// True when `id` appears in a comma or space separated exemption list. An empty
// id or list matches nothing. Comparison is exact, so `mm` does not match `mm2`.
inline bool risk_exempt_has(const char* list, const char* id) noexcept {
    if (!list || !id || !id[0])
        return false;
    const std::size_t want = std::strlen(id);
    const char* p = list;
    while (*p) {
        while (*p == ',' || *p == ' ' || *p == '\t')
            ++p;
        if (!*p)
            break;
        const char* begin = p;
        while (*p && *p != ',' && *p != ' ' && *p != '\t')
            ++p;
        const std::size_t len = static_cast<std::size_t>(p - begin);
        if (len == want && std::strncmp(begin, id, want) == 0)
            return true;
    }
    return false;
}

} // namespace pitlane
