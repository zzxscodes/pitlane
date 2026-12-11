#pragma once

// Signal-driven execution policy. The parent already has a schedule; this
// layer decides how urgently one slice should meet the market:
//
//   a forecast above 2500 ppm is very strong, above 1500 ppm is strong
//   forecast ticks are the factor times the mid, divided by one tick
//   a spread below one tick is treated as one tick
//   a signed forecast of 1.5 spread ticks crosses, 1.5 ticks takes
//   a strong opposing forecast retreats the passive price by one or two ticks
//   the passive wait is 60s / (1 + exp(coeff)), clamped to 10..30s
//
// Everything is integer. A factor of 1e6 is one full unit, and tick counts
// carry three decimals so a sub-tick forecast keeps its direction. The caller
// owns the order path; this header only returns a phase and a price offset.

#include "pitlane/util/numeric.hpp"

#include <cstdint>

namespace pitlane {

enum class SigPhase : uint8_t { Make = 0, Take = 1, Cross = 2 };

struct SigCfg {
    int32_t strong_ppm{1500};   // |factor| above this has a direction
    int32_t very_ppm{2500};     // |factor| above this is very strong
    int32_t take_x1000{1500};   // 1.5 ticks
    int32_t cross_ticks_x1000{1500};  // 1.5 spread ticks
    int32_t spread_floor_x1000{1000};
    uint8_t pad[4]{};
};

struct SigQuote {
    int32_t factor_ppm{0};
    int64_t mid{0};
    int64_t bid{0};
    int64_t ask{0};
    int64_t tick{1};
};

struct SigView {
    int8_t dir{0};          // -1, 0, +1
    uint8_t heat{0};        // 0 none, 1 strong, 2 very strong
    int64_t ticks_x1000{0}; // signed forecast in ticks
    int64_t spread_x1000{1000};
    uint8_t ready{0};
};

inline bool sig_mul_div(int64_t a, int64_t b, int64_t c, int64_t& out) noexcept {
    out = 0;
    if (c <= 0 || b < 0) return false;
    const bool neg = a < 0;
    const uint64_t ua = neg ? static_cast<uint64_t>(-(a + 1)) + 1ull : static_cast<uint64_t>(a);
    const Wide w = mul_wide(ua, static_cast<uint64_t>(b));
    uint64_t q = 0;
    if (!div_wide(w, static_cast<uint64_t>(c), q)) return false;
    if (q > static_cast<uint64_t>(INT64_MAX)) q = static_cast<uint64_t>(INT64_MAX);
    out = neg ? -static_cast<int64_t>(q) : static_cast<int64_t>(q);
    return true;
}

inline SigView sig_make(const SigQuote& q, const SigCfg& cfg = SigCfg{}) noexcept {
    SigView s{};
    if (q.tick <= 0 || q.mid <= 0) return s;
    int64_t mag = q.factor_ppm;
    if (mag < 0) mag = -mag;
    if (mag > cfg.very_ppm) {
        s.heat = 2;
        s.dir = q.factor_ppm > 0 ? 1 : -1;
    } else if (mag > cfg.strong_ppm) {
        s.heat = 1;
        s.dir = q.factor_ppm > 0 ? 1 : -1;
    }
    // factor is a return in ppm, so factor * mid / tick is the forecast in
    // millionths of a tick; dividing by 1000 keeps three decimals of a tick.
    int64_t scaled = 0;
    if (sig_mul_div(q.factor_ppm, q.mid, q.tick, scaled)) s.ticks_x1000 = scaled / 1000;
    int64_t spread = 0;
    const int64_t diff = q.ask > q.bid ? q.ask - q.bid : 0;
    if (sig_mul_div(diff, 1000, q.tick, spread)) s.spread_x1000 = spread;
    if (s.spread_x1000 < cfg.spread_floor_x1000) s.spread_x1000 = cfg.spread_floor_x1000;
    s.ready = 1;
    return s;
}

// Positive means the forecast helps the parent.
inline int64_t sig_signed_ticks(bool buy, const SigView& s) noexcept {
    return buy ? s.ticks_x1000 : -s.ticks_x1000;
}

inline SigPhase sig_escalate(bool buy, const SigView& s, const SigCfg& cfg = SigCfg{}) noexcept {
    const int64_t signed_ticks = sig_signed_ticks(buy, s);
    // signed_ticks >= cross * spread, with both sides in 1/1000 units.
    if (signed_ticks * 1000 >= static_cast<int64_t>(cfg.cross_ticks_x1000) * s.spread_x1000) {
        return SigPhase::Cross;
    }
    if (signed_ticks >= cfg.take_x1000) return SigPhase::Take;
    return SigPhase::Make;
}

// Ticks away from the own touch when the forecast points the other way.
inline int sig_retreat_ticks(bool buy, const SigView& s) noexcept {
    if (s.dir == 0 || s.dir == (buy ? 1 : -1)) return 0;
    return s.heat >= 2 ? 2 : 1;
}

// Schedule deviation latch. Crossing above 5% of the parent opens it; falling
// below 3% closes it. The parent then crosses even when the forecast is quiet.
inline bool sig_cross_latch(bool on, int64_t parent, int64_t target, int64_t done) noexcept {
    if (parent <= 0) return false;
    const int64_t gap = target - done;
    if (!on && gap > 0 && gap * 20 > parent) on = true;
    if (on && gap * 100 < parent * 3) on = false;
    return on;
}

// Fixed-point logistic wait table, x from -2.0 to 2.0 in 1/8 steps.
inline int64_t sig_passive_wait_us(int64_t signed_ticks_x1000, int64_t spread_x1000) noexcept {
    static constexpr int32_t kWaitMs[33] = {
        30000, 30000, 30000, 30000, 30000, 30000, 30000, 30000, 30000, 30000, 30000,
        30000, 30000, 30000, 30000, 30000, 30000, 28127, 26269, 24440, 22652, 20919,
        19249, 17653, 16136, 14705, 13362, 12109, 10946, 10000, 10000, 10000, 10000};
    const int64_t coeff = signed_ticks_x1000 - 2 * spread_x1000;
    if (coeff <= -2000) return 30000000;
    if (coeff >= 2000) return 10000000;
    const int64_t pos_x8 = (coeff + 2000) * 8;
    int pos = static_cast<int>(pos_x8 / 1000);
    if (pos < 0) pos = 0;
    if (pos > 31) pos = 31;
    const int64_t frac = pos_x8 % 1000;
    const int64_t a = kWaitMs[pos];
    const int64_t b = kWaitMs[pos + 1];
    const int64_t ms = a + (b - a) * frac / 1000;
    return ms * 1000;
}

}  // namespace pitlane
