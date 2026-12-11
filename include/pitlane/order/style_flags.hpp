#pragma once

// How a style and a price mode become a counter order.
// Five-level cancel walks the book and drops the balance.
// Five-level rest walks the same five rungs and leaves the balance as a limit.

#include "pitlane/book/session_frame.hpp"
#include "pitlane/desk/codec.hpp"
#include "pitlane/desk/types.hpp"

namespace pitlane {

enum class CounterPx : uint8_t { Limit = 0, Any = 1, Five = 2, Opp = 3, Own = 4 };
enum class CounterTime : uint8_t { Day = 1, Immediate = 2, All = 3, Gtc = 4 };

struct CounterFlags {
    CounterPx px{CounterPx::Limit};
    CounterTime time{CounterTime::Immediate};
    uint8_t send_limit{0};  // 1: forward the caller's price as the resting limit
};

inline CounterFlags counter_flags(uint8_t style, int8_t px_mode) noexcept {
    CounterFlags f{};
    const auto st = static_cast<Style>(style);
    if (st == Style::BestFive || st == Style::BestFiveRest) {
        f.px = CounterPx::Five;
        f.time = st == Style::BestFiveRest ? CounterTime::Day : CounterTime::Immediate;
        f.send_limit = st == Style::BestFiveRest ? 1 : 0;
        return f;
    }
    switch (static_cast<PxMode>(px_mode)) {
        case PxMode::Market: f.px = CounterPx::Any; break;
        case PxMode::OppBest: f.px = CounterPx::Opp; break;
        case PxMode::OwnBest: f.px = CounterPx::Own; break;
        default:
            f.px = CounterPx::Limit;
            f.send_limit = 1;
            break;
    }
    switch (st) {
        case Style::Day:
        case Style::Passive: f.time = CounterTime::Day; break;
        case Style::Gtc: f.time = CounterTime::Gtc; break;
        case Style::All: f.time = CounterTime::All; break;
        default: f.time = CounterTime::Immediate; break;
    }
    return f;
}

// A call auction and the after-hours fixed-price tail accept only a priced
// limit order that rests for the session: market orders, best-price orders,
// and FAK/FOK instructions are refused there. The venue-specific adapters pass
// the phase of the instrument at order time; every other phase keeps the
// caller's style and price mode.
inline CounterFlags phase_counter_flags(uint8_t style, int8_t px_mode, PhaseKind phase) noexcept {
    if (phase_limit_only(phase)) return CounterFlags{CounterPx::Limit, CounterTime::Day, 1};
    return counter_flags(style, px_mode);
}

}  // namespace pitlane
