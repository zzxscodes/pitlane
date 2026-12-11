#pragma once

#include <cstdint>

namespace pitlane {

// Consecutive-reject breaker shared by the built-in auto strategy and every
// console strategy instance. It is allocation-free and driven by the caller's
// clock; the policy is passed in on every call so an operator can change the
// switch, reject limit, or cooldown through ops.conf and reload without a
// restart. Manual tickets keep their own independent gates.
class StrategyBreaker {
public:
    // Records one strategy order result. Returns true only when this rejection
    // tripped the breaker, so the caller can emit one alarm and log line.
    bool on_result(bool rejected, bool enabled, int32_t reject_limit, int64_t pause_us, int64_t now_us) noexcept {
        if (!enabled) {
            streak_ = 0;
            return false;
        }
        if (!rejected) {
            streak_ = 0;
            return false;
        }
        if (now_us < pause_until_us_) return false;
        ++streak_;
        if (reject_limit <= 0) reject_limit = 1;
        if (streak_ < reject_limit) return false;
        streak_ = 0;
        ++trips_;
        pause_until_us_ = now_us + (pause_us > 0 ? pause_us : 0);
        return true;
    }

    bool paused(bool enabled, int64_t now_us) const noexcept { return enabled && now_us < pause_until_us_; }

    void reset() noexcept {
        streak_ = 0;
        pause_until_us_ = 0;
        trips_ = 0;
    }

    int32_t streak() const noexcept { return streak_; }
    int64_t pause_until_us() const noexcept { return pause_until_us_; }
    int64_t trips() const noexcept { return trips_; }

private:
    int32_t streak_{0};
    int64_t pause_until_us_{0};
    int64_t trips_{0};
};

} // namespace pitlane
