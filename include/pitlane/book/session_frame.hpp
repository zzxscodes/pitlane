#pragma once

// Session frames: one venue's intraday ladder as minute-aligned spans.
//
// A frame answers what a ticket has to know before it sends anything: is this
// venue taking orders now, may a cancel still go through, is the book in an
// opening call auction, a continuous session, the lunch break, or the closing
// auction? Venues differ far more here than in the daily calendar, so the
// ladder is a per-profile table rather than one set of open and close hours.
//
// Ladders are authored in venue-local seconds and built into the server's local
// day: built-in mainland China and Hong Kong profiles pin UTC+08:00, custom
// profiles use their `tz=` offset, and a sentinel offset keeps server-local
// authoring for callers that construct a spec directly. A span with `begin_sec
// > end_sec` wraps midnight and belongs to the day it begins; its early-morning
// tail is therefore reached through the previous day's frame, which is what
// `session_phase_lookup` does. A weekend or a listed holiday carries no spans.
//
// Everything here is a pure integer table: nothing allocates, nothing locks,
// and no query reads a clock. Callers pass the second of the day they already
// have.

#include "pitlane/book/calendar.hpp"

#include <cstdint>
#include <cstring>

namespace pitlane {

inline constexpr int32_t kSecPerDay = 86400;

enum class PhaseKind : uint8_t {
    Closed = 0,      ///< outside every span
    PreOpen,         ///< orders queue for the next match, nothing trades yet
    Auction,         ///< call auction: order entry and cancels
    AuctionNoCancel, ///< call auction: order entry, cancels refused
    AuctionMatch,    ///< call auction: match window, no order or cancel entry
    Continuous,      ///< continuous matching
    Break,           ///< lunch or an intraday break
    CloseAuction,    ///< closing call auction
    AfterHours,      ///< after-hours fixed price (mainland cash and ETFs)
};

// True for the phases whose venue accepts only a priced limit order that rests
// for the session: call auctions and the after-hours fixed-price tail. Market
// orders, best-price orders and IOC/FOK instructions are refused there; the
// adapters submit a day limit at the caller's price instead.
inline bool phase_limit_only(PhaseKind kind) noexcept {
    return kind == PhaseKind::Auction || kind == PhaseKind::AuctionNoCancel ||
           kind == PhaseKind::CloseAuction || kind == PhaseKind::AfterHours;
}

// Stable short names: they travel to the console as JSON and back.
const char* phase_kind_name(PhaseKind kind) noexcept;

// Parses a short name; PhaseKind::Closed when unknown.
PhaseKind phase_kind_from_name(const char* name) noexcept;

enum class SessionProfile : uint8_t {
    Unknown = 0,      ///< no ladder: the venue is never gated
    AStock,           ///< SSE / SZSE / BSE main board cash equities, ETFs, bonds
    AStockAfterHours, ///< STAR and ChiNext, which add a fixed-price tail
    CnOption,         ///< SSE / SZSE cash-settled options: auctions, no CAS
    HkStock,          ///< HKEX cash equities, half-day aware
    FutureDay,        ///< commodity futures, day session only
    FutureNight,      ///< commodity futures with a night session
    IndexFuture,      ///< CFFEX index futures
    BondFuture,       ///< CFFEX treasury futures, which close at 15:15
    UsStock,          ///< US cash equities: no ladder, the counter decides
    Custom,           ///< venue ladder supplied by sessions.conf
};

inline constexpr int kCustomPhaseCap = 12;
inline constexpr int32_t kTzServerLocal = 0x7fff;
// Bits 0..6 are Monday..Sunday. Built-in venues trade Monday through Friday.
inline constexpr uint8_t kWeekendSatSun = 0x60;

struct CustomPhaseSpan {
    int32_t begin_sec{0};
    int32_t end_sec{0};
    uint8_t kind{0};   ///< PhaseKind
    uint8_t order{0};
    uint8_t cancel{0};
    uint8_t pad{0};
};

// A profile plus the parameters that vary inside it: where the night session
// ends (seconds of the next day: 9000 is 02:30, 3600 is 01:00, 82800 is
// 23:00), and for a config-defined custom venue its timezone, weekend mask,
// shared-calendar switch, and phase spans.
struct SessionProfileSpec {
    SessionProfile kind{SessionProfile::Unknown};
    int32_t night_close_sec{0};
    int32_t tz_offset_min{kTzServerLocal}; ///< minutes east of UTC, sentinel = server local
    uint8_t weekend_mask{kWeekendSatSun};
    uint8_t use_calendar{1};               ///< share run/calendar.conf holidays
    uint8_t custom_n{0};
    uint8_t pad{0};
    char custom_id[24]{};
    CustomPhaseSpan custom[kCustomPhaseCap]{};
};

// The order and cancel flags that belong to a phase kind. Built-in ladders and
// custom profiles both derive their flags from this table.
inline void phase_kind_access(PhaseKind kind, uint8_t& order, uint8_t& cancel) noexcept {
    switch (kind) {
    case PhaseKind::Auction:
        order = 1;
        cancel = 1;
        return;
    case PhaseKind::AuctionNoCancel:
        order = 1;
        cancel = 0;
        return;
    case PhaseKind::Continuous:
        order = 1;
        cancel = 1;
        return;
    case PhaseKind::CloseAuction:
        order = 1;
        cancel = 0;
        return;
    case PhaseKind::AfterHours:
        order = 1;
        cancel = 1;
        return;
    default:
        order = 0;
        cancel = 0;
        return;
    }
}

inline bool session_profile_same(const SessionProfileSpec& a, const SessionProfileSpec& b) noexcept {
    if (a.kind != b.kind || a.tz_offset_min != b.tz_offset_min) return false;
    if (a.kind == SessionProfile::FutureNight) return a.night_close_sec == b.night_close_sec;
    if (a.kind == SessionProfile::Custom) {
        if (a.weekend_mask != b.weekend_mask || a.use_calendar != b.use_calendar ||
            a.custom_n != b.custom_n || std::strcmp(a.custom_id, b.custom_id) != 0)
            return false;
        for (int i = 0; i < a.custom_n; ++i) {
            if (a.custom[i].begin_sec != b.custom[i].begin_sec || a.custom[i].end_sec != b.custom[i].end_sec ||
                a.custom[i].kind != b.custom[i].kind)
                return false;
        }
        return true;
    }
    return true;
}

inline constexpr int kPhaseCap = 12;

struct PhaseSpan {
    int32_t begin_sec{0};
    int32_t end_sec{0};
    PhaseKind kind{PhaseKind::Closed};
    uint8_t order{0};  ///< new orders are accepted
    uint8_t cancel{0}; ///< cancels are accepted
};

// Calendar inputs for a ladder: the days the venue is shut and the days it
// closes early. Both may be null, and both use the same fixed-capacity set.
struct SessionCal {
    const ClosedDays* closed{nullptr};
    const ClosedDays* halfday{nullptr};
};

// One calendar day of one profile. `session` is 0 on a weekend or holiday, and
// then `n` is 0 as well.
struct SessionDay {
    int32_t ymd{0};
    uint8_t session{0};
    uint8_t half{0}; ///< shortened session (HK: Christmas Eve, NYE, LNY eve)
    uint8_t n{0};
    PhaseSpan span[kPhaseCap]{};
};

// Maps an instrument class and exchange code onto a ladder. `klass` is the
// console's instrument class name (`astock`, `hkstock`, `future`, `option`,
// `usstock`, `etf`, `bond`, `other`), `code` the counter code such as
// `rb2612` or `600519.SH`. Unknown inputs return SessionProfile::Unknown,
// which is never gated: a product this build does not model keeps trading.
SessionProfileSpec session_profile_for(const char* klass, const char* code) noexcept;

// Stable identifier for a profile spec, e.g. `astock`, `hkstock`, `future`,
// `future-2300`, `index-future`. Returns the written length, excluding the
// terminator; out is always terminated when cap > 0.
int session_profile_id(const SessionProfileSpec& spec, char* out, int cap) noexcept;

// Parses an identifier produced by session_profile_id. Returns false and
// leaves `out` untouched when the text is not one.
bool session_profile_parse(const char* id, SessionProfileSpec& out) noexcept;

// Builds one calendar day. Weekends are always shut. Returns the number of
// spans, or -1 when `ymd` is not a valid date.
int session_day_build(int32_t ymd, const SessionProfileSpec& spec, const SessionCal& cal, SessionDay& out) noexcept;
// Builds the frame for one server-local calendar day. Spans from every venue
// date that overlaps this server day are clipped to [0, 86400), so weekend and
// holiday checks always use the venue-local date even when a venue morning
// falls on the previous server evening (or a night tail on the next server day).
int session_day_build_server(int32_t server_ymd, const SessionProfileSpec& spec, const SessionCal& cal,
                             SessionDay& out) noexcept;
int session_day_build_server(int32_t server_ymd, const SessionProfileSpec& spec, const ClosedDays* closed,
                             SessionDay& out) noexcept;

// Convenience overload for a caller that only has holiday dates.
int session_day_build(int32_t ymd, const SessionProfileSpec& spec, const ClosedDays* closed, SessionDay& out) noexcept;

// Phase covering `sec` in this day's own spans, or null. A wrapping span only
// covers its late part here; use session_phase_lookup to also see the morning.
const PhaseSpan* session_phase_at(const SessionDay& day, int32_t sec) noexcept;

// Phase covering `sec`, considering the overnight tail of the previous day.
const PhaseSpan* session_phase_lookup(const SessionDay& prev, const SessionDay& day, int32_t sec) noexcept;

// Earliest span begin strictly after `sec`, or -1.
int session_next_begin(const SessionDay& day, int32_t sec) noexcept;

// Seconds left in `span` from `sec`. A wrapping span counts past midnight.
int session_span_remaining(const PhaseSpan& span, int32_t sec) noexcept;

// True when the day has any span left, i.e. this is still a trading day.
bool session_day_open(const SessionDay& day) noexcept;

// Splits a microsecond timestamp into the server-local date and second of day.
// Cold path: uses localtime_r.
bool session_clock(int64_t unix_us, int32_t& ymd, int32_t& sec) noexcept;

// Microseconds of a server-local date and second of day. Cold path: mktime with
// tm_isdst = -1. Returns 0 when the date is invalid.
int64_t session_stamp_us(int32_t ymd, int32_t sec) noexcept;

// HKEX shortened sessions: the eve of Christmas, New Year and Lunar New Year
// close at 12:00 with no afternoon or closing auction. The lunar dates move,
// so the table is explicit and run/calendar.conf can extend it with
// `halfday = YYYYMMDD`.
bool hk_half_day(int32_t ymd) noexcept;

} // namespace pitlane
