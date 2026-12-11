#pragma once

// Role liveness for the ops console.
//
// A multi-process desk writes one heartbeat per role into the shared block. A
// host supervisor watches `waitpid`, so it learns about a role that *exits*, but
// a role that is still alive and stuck — blocked on a syscall, spinning on a lock,
// wedged in an adapter — keeps a valid pid and looks healthy to it. The age of
// the heartbeat is the only thing that separates the two, so the console reads it
// and reports a stalled role instead of waiting for someone to notice missing
// fills.
//
// The stamps are wall clock, written by `now_us` in roles_common, so they are
// comparable against the console thread's own clock rather than the tape clock a
// replay drives.

#include <cstddef>
#include <cstdint>

namespace pitlane {

enum class RoleState : uint8_t {
    Unknown = 0, // the role never stamped: not running, or not started yet
    Live = 1,
    Stale = 2, // stamped once, but not within the limit
};

inline const char* role_state_name(RoleState s) noexcept {
    switch (s) {
    case RoleState::Live:
        return "live";
    case RoleState::Stale:
        return "stale";
    default:
        return "unknown";
    }
}

inline constexpr int kRoleNameLen = 16;
// The three roles that stamp the shared block. The collector does not, so giving
// it a slot would leave a row that reads "unknown" on every healthy deployment.
inline constexpr int kRoleBeatSlots = 3;

// Name of the built-in role slot, indexed the way the shared block stores them.
inline const char* role_slot_name(int i) noexcept {
    switch (i) {
    case 0:
        return "md";
    case 1:
        return "td";
    case 2:
        return "engine";
    default:
        return "role";
    }
}

// One role's row. `age_us` is clamped at zero so a stamp slightly ahead of the
// reader (NTP step, unsynchronised boot clock) reads as fresh rather than as a
// huge negative age, which would sort to the top of a "worst first" table.
struct RoleBeat {
    char name[kRoleNameLen]{};
    int64_t beat_us{0};
    int64_t age_us{0};
    RoleState state{RoleState::Unknown};
};

inline RoleState role_beat_state(int64_t beat_us, int64_t now_us, int64_t stale_us) noexcept {
    if (beat_us <= 0)
        return RoleState::Unknown;
    if (stale_us <= 0)
        return RoleState::Live; // no limit configured: a stamp is enough to say it ran
    const int64_t age = now_us > beat_us ? now_us - beat_us : 0;
    return age > stale_us ? RoleState::Stale : RoleState::Live;
}

inline void role_beat_fill(RoleBeat& r, const char* name, int64_t beat_us, int64_t now_us, int64_t stale_us) noexcept {
    std::size_t o = 0;
    for (; name && name[o] && o + 1 < sizeof r.name; ++o)
        r.name[o] = name[o];
    r.name[o] = 0;
    r.beat_us = beat_us > 0 ? beat_us : 0;
    r.age_us = r.beat_us > 0 && now_us > r.beat_us ? now_us - r.beat_us : 0;
    r.state = role_beat_state(r.beat_us, now_us, stale_us);
}

// Number of roles that stamped but went quiet. An Unknown role is not counted:
// a role this deployment does not run is absent, not broken, and counting it
// would make the header read "1 stalled" forever on a single-process desk.
inline int role_beat_stalled(const RoleBeat* rows, int n) noexcept {
    int bad = 0;
    for (int i = 0; i < n; ++i) {
        if (rows[i].state == RoleState::Stale)
            ++bad;
    }
    return bad;
}

inline int role_beat_live(const RoleBeat* rows, int n) noexcept {
    int up = 0;
    for (int i = 0; i < n; ++i) {
        if (rows[i].state == RoleState::Live)
            ++up;
    }
    return up;
}

} // namespace pitlane
