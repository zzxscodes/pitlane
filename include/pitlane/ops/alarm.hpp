#pragma once

// Alarm ring shared by the trading thread and the HTTP console. Producers
// claim a slot, fill it, and publish; late readers may lose old entries.

#include "pitlane/ops/accounts.hpp"
#include "pitlane/util/seqpub.hpp"

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>

namespace pitlane {

enum AlarmKind : uint8_t {
    kAlarmReject = 1,
    kAlarmRisk = 2,
    kAlarmStale = 3,
    kAlarmJump = 4,
    kAlarmLink = 5,
    kAlarmGateway = 6,
    kAlarmOrder = 7,
    kAlarmClearing = 8,
};

enum AlarmSev : uint8_t { kAlarmInfo = 0, kAlarmWarn = 1, kAlarmCritical = 2 };

inline const char* alarm_kind_name(uint8_t kind) noexcept {
    switch (kind) {
    case kAlarmReject:
        return "reject";
    case kAlarmRisk:
        return "risk";
    case kAlarmStale:
        return "stale";
    case kAlarmJump:
        return "jump";
    case kAlarmLink:
        return "link";
    case kAlarmGateway:
        return "gateway";
    case kAlarmOrder:
        return "order";
    case kAlarmClearing:
        return "clearing";
    default:
        return "info";
    }
}

inline const char* alarm_sev_name(uint8_t sev) noexcept {
    switch (sev) {
    case kAlarmCritical:
        return "critical";
    case kAlarmWarn:
        return "warn";
    default:
        return "info";
    }
}

struct Alarm {
    int64_t seq{0};
    int64_t stamp_us{0};
    uint8_t kind{kAlarmInfo};
    uint8_t sev{kAlarmInfo};
    uint8_t env{kEnvTest};
    uint8_t pad{0};
    char text[96]{};
};

class AlarmBoard {
public:
    static constexpr int kCap = 32;

    int64_t push(uint8_t kind, uint8_t sev, uint8_t env, int64_t now_us, const char* fmt, ...) noexcept {
        Alarm a{};
        a.kind = kind;
        a.sev = sev;
        a.env = env;
        a.stamp_us = now_us;
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(a.text, sizeof a.text, fmt, ap);
        va_end(ap);
        int64_t seq = 0;
        ring_.publish_claimed([&](Alarm& slot, int64_t h) {
            a.seq = h + 1;
            seq = a.seq;
            slot = a;
        });
        return seq;
    }

    // Copies up to cap entries newer than `since`, keeping the newest ones. An alarm
    // the operator has confirmed is skipped: confirming an alarm clears it, so a
    // dismissed one does not come back on the next poll.
    int recent(Alarm* out, int cap, int64_t since, uint8_t env_filter, bool filter_env) const noexcept {
        if (!out || cap <= 0)
            return 0;
        int n = 0;
        const int64_t cleared = cleared_upto_.load(std::memory_order_acquire);
        ring_.drain_from(since, [&](const Alarm& a) {
            if (filter_env && a.env != env_filter)
                return;
            if (a.seq <= cleared || dismissed(a.seq))
                return;
            if (n < cap) {
                out[n++] = a;
            } else {
                for (int i = 1; i < cap; ++i)
                    out[i - 1] = out[i];
                out[cap - 1] = a;
            }
        });
        return n;
    }

    // Confirms one alarm, which clears it. Returns true when the seq was known (at or
    // below the highest published sequence); a stale or future seq is refused so a
    // bad client cannot hide alarms it never saw.
    bool confirm(int64_t seq) noexcept {
        if (seq <= 0 || seq > ring_.claimed())
            return false;
        const int64_t cleared = cleared_upto_.load(std::memory_order_relaxed);
        if (seq <= cleared)
            return true; // already cleared
        dismissed_[static_cast<int>(seq % kDismissed)] = seq;
        return true;
    }

    // Clears every alarm published so far. Later alarms still raise normally, which
    // is what makes this an acknowledgement rather than a mute.
    int64_t clear_all() noexcept {
        const int64_t upto = ring_.claimed();
        cleared_upto_.store(upto, std::memory_order_release);
        return upto;
    }

    // Highest sequence already cleared by either path, so the console can show how
    // many alarms were acknowledged.
    int64_t cleared_upto() const noexcept { return cleared_upto_.load(std::memory_order_acquire); }

    int64_t claimed() const noexcept { return ring_.claimed(); }

private:
    static constexpr int kDismissed = 64;

    bool dismissed(int64_t seq) const noexcept {
        return dismissed_[static_cast<int>(seq % kDismissed)].load(std::memory_order_acquire) == seq;
    }

    mutable SeqPublishRing<Alarm, kCap> ring_{};
    std::atomic<int64_t> cleared_upto_{0};
    mutable std::atomic<int64_t> dismissed_[kDismissed]{};
};

} // namespace pitlane
