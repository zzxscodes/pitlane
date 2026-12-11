#include "pitlane/book/session_frame.hpp"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <time.h>

namespace pitlane {
namespace {

inline constexpr int32_t hms(int h, int m, int s = 0) noexcept {
    return h * 3600 + m * 60 + s;
}

// Opening auction of the Shanghai and Shenzhen cash markets: 09:15 order entry,
// cancels stop at 09:20, the match prints at 09:25 and the tape stays frozen
// until 09:30.
inline constexpr int32_t kCnAuctionBeg = hms(9, 15);
inline constexpr int32_t kCnAuctionNoCancelBeg = hms(9, 20);
inline constexpr int32_t kCnAuctionEnd = hms(9, 25);
inline constexpr int32_t kCnOpen = hms(9, 30);
inline constexpr int32_t kCnMorningEnd = hms(11, 30);
inline constexpr int32_t kCnAfternoon = hms(13, 0);
inline constexpr int32_t kCnCloseAuctionBeg = hms(14, 57);
inline constexpr int32_t kCnClose = hms(15, 0);
// After-hours fixed-price trading runs 15:05-15:30 and the exchange accepts
// closing-price declarations from the close until 15:30; cancels are accepted
// while declarations are open. Since July 2026 the tail covers SSE/SZSE A-shares
// and ETFs, not only STAR and ChiNext.
inline constexpr int32_t kCnAfterHoursEnd = hms(15, 30);

// Options on the cash ETFs open with the same auction but close continuously.
inline constexpr int32_t kCnOptionClose = hms(15, 0);

// Hong Kong: 09:00 input, 09:15 no-cancel, 09:20 frozen, 09:28 order input
// without cancels, 09:30 continuous, 16:00 closing auction, 16:08 random close.
inline constexpr int32_t kHkAuctionBeg = hms(9, 0);
inline constexpr int32_t kHkNoCancelBeg = hms(9, 15);
inline constexpr int32_t kHkFreezeBeg = hms(9, 20);
inline constexpr int32_t kHkInputBeg = hms(9, 28);
inline constexpr int32_t kHkOpen = hms(9, 30);
inline constexpr int32_t kHkMorningEnd = hms(12, 0);
inline constexpr int32_t kHkAfternoon = hms(13, 0);
inline constexpr int32_t kHkCasBeg = hms(16, 0);
inline constexpr int32_t kHkCasEnd = hms(16, 8);
inline constexpr int32_t kHkRandomEnd = hms(16, 10);

// Commodity futures: opening call auction declaration 8:55-8:59, matching
// 8:59-9:00 (no orders or cancels), day session 9:00-15:00 with breaks at
// 10:15 and 11:30. The night session starts with the same auction
// (20:55-20:59 declaration, 20:59-21:00 matching) and continuous trading from
// 21:00. Exchanges also run a day-session opening auction on trading days whose
// night session opened the previous evening.
inline constexpr int32_t kFutAuctionBeg = hms(8, 55);
inline constexpr int32_t kFutAuctionMatch = hms(8, 59);
inline constexpr int32_t kFutOpen = hms(9, 0);
inline constexpr int32_t kFutBreak1 = hms(10, 15);
inline constexpr int32_t kFutResume1 = hms(10, 30);
inline constexpr int32_t kFutBreak2 = hms(11, 30);
inline constexpr int32_t kFutResume2 = hms(13, 30);
inline constexpr int32_t kFutClose = hms(15, 0);
inline constexpr int32_t kNightAuctionBeg = hms(20, 55);
inline constexpr int32_t kNightAuctionMatch = hms(20, 59);
inline constexpr int32_t kNightOpen = hms(21, 0);

// CFFEX index futures and treasury futures: opening call auction declaration
// 9:25-9:29 and matching 9:29-9:30. Index futures add a closing call auction
// 14:57-15:00; treasury futures trade continuously through 15:15.
inline constexpr int32_t kCffexAuctionBeg = hms(9, 25);
inline constexpr int32_t kCffexAuctionMatch = hms(9, 29);
inline constexpr int32_t kCffexOpen = hms(9, 30);
inline constexpr int32_t kCffexIndexClose = hms(15, 0);
inline constexpr int32_t kCffexBondClose = hms(15, 15);

void push_span(SessionDay& d, int32_t begin, int32_t end, PhaseKind kind, uint8_t order, uint8_t cancel) noexcept {
    if (d.n >= kPhaseCap || begin < 0 || end < 0 || begin == end)
        return;
    PhaseSpan& s = d.span[d.n++];
    s.begin_sec = begin;
    s.end_sec = end;
    s.kind = kind;
    s.order = order;
    s.cancel = cancel;
}

void push_continuous(SessionDay& d, int32_t begin, int32_t end) noexcept {
    push_span(d, begin, end, PhaseKind::Continuous, 1, 1);
}

void push_break(SessionDay& d, int32_t begin, int32_t end) noexcept {
    push_span(d, begin, end, PhaseKind::Break, 0, 0);
}

// Lower-case ASCII copy of at most `cap - 1` characters.
int lower_prefix(const char* code, char* out, int cap) noexcept {
    out[0] = 0;
    if (!code || cap < 2)
        return 0;
    int n = 0;
    while (code[n] && n < cap - 1) {
        const char c = code[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
            break;
        out[n] = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        ++n;
    }
    out[n] = 0;
    return n;
}

bool has_suffix(const char* s, const char* suffix) noexcept {
    if (!s || !suffix)
        return false;
    const std::size_t n = std::strlen(s);
    const std::size_t m = std::strlen(suffix);
    return n >= m && std::strcmp(s + n - m, suffix) == 0;
}

bool code_starts(const char* code, const char* prefix) noexcept {
    return code && prefix && std::strncmp(code, prefix, std::strlen(prefix)) == 0;
}

// Main-board ladder, or the STAR / ChiNext one with its fixed-price tail. A
// Stock Connect code carries the same digits as its mainland listing, so the
// prefix test works unchanged.
SessionProfileSpec a_share_ladder(const char* code) noexcept {
    SessionProfileSpec spec{};
    if (code_starts(code, "688") || code_starts(code, "689") || code_starts(code, "300") ||
        code_starts(code, "301")) {
        spec.kind = SessionProfile::AStockAfterHours;
    } else {
        spec.kind = SessionProfile::AStock;
    }
    return spec;
}

bool in_list(const char* key, const char* const* list, int n) noexcept {
    for (int i = 0; i < n; ++i) {
        if (std::strcmp(key, list[i]) == 0)
            return true;
    }
    return false;
}

// Night sessions of the Chinese commodity markets, keyed by product prefix.
// The end time is on the next calendar day.
//   SHFE: au/ag 02:30; cu/al/zn/pb/ni/sn/ss/ao/ad 01:00;
//         rb/hc/bu/fu/sp/ru/br 23:00
//   INE:  sc 02:30; bc 01:00; nr/lu 23:00; ec has no night session
//   DCE:  a/b/m/y/p/c/cs/rr/i/j/jm/l/v/pp/eg/eb/pg 23:00
//   CZCE: fg/oi/zc/sr/cf/rm/ma/ta/cy/sa/pf/sh/px/pr/pl 23:00
//   GFEX and CFFEX trade no night session.
inline constexpr int32_t kNightEnd0230 = hms(2, 30);
inline constexpr int32_t kNightEnd0100 = hms(1, 0);
inline constexpr int32_t kNightEnd2300 = hms(23, 0);

const char* const kNight0230Products[] = {"au", "ag", "sc"};
const char* const kNight0100Products[] = {"cu", "al", "zn", "pb", "ni", "sn", "ss", "ao", "ad", "bc"};
const char* const kNight2300Products[] = {"rb", "hc", "bu", "fu", "sp", "ru", "br",       // SHFE
                                          "nr", "lu",                                       // INE
                                          "i",  "j",  "jm", "m",  "y",  "p",  "a",  "b",  "c",  "cs",
                                          "rr", "l",  "v",  "pp", "eg", "eb", "pg",          // DCE
                                          "fg", "oi", "zc", "sr", "cf", "rm", "ma", "ta", "cy", "sa",
                                          "pf", "sh", "px", "pr", "pl"};                     // CZCE

const char* const kCffexIndex[] = {"if", "ih", "ic", "im", "io", "mo", "ho"};
const char* const kCffexBond[] = {"t", "tf", "ts", "tl"};

// Night trading is skipped on the evening before a statutory holiday. Weekends
// do not cancel Friday's night session: the next weekday must not be a listed
// holiday. A missing calendar cannot prove a holiday, so the session remains.
bool night_trading_allowed(int32_t ymd, const SessionCal& cal) noexcept {
    if (!cal.closed || cal.closed->size() == 0) return true;
    int32_t next = shift_ymd(ymd, 1);
    if (next == 0) return true;
    while (is_weekend(next))
        next = shift_ymd(next, 1);
    return next != 0 && !cal.closed->has(next);
}

// Server UTC offset on one calendar date, in minutes east of UTC. Cold path:
// only custom profiles with an explicit timezone ask for it while a day frame
// is built.
int32_t server_offset_min(int32_t ymd) noexcept {
    std::tm tm{};
    tm.tm_year = ymd / 10000 - 1900;
    tm.tm_mon = (ymd / 100) % 100 - 1;
    tm.tm_mday = ymd % 100;
    tm.tm_hour = 12;
    tm.tm_isdst = -1;
    const time_t t = std::mktime(&tm);
    if (t == static_cast<time_t>(-1)) return 0;
    std::tm loc{};
    if (!localtime_r(&t, &loc)) return 0;
    return static_cast<int32_t>(loc.tm_gmtoff / 60);
}

int32_t night_close_of(const char* key) noexcept {
    const int n0230 = static_cast<int>(sizeof kNight0230Products / sizeof kNight0230Products[0]);
    const int n0100 = static_cast<int>(sizeof kNight0100Products / sizeof kNight0100Products[0]);
    const int n2300 = static_cast<int>(sizeof kNight2300Products / sizeof kNight2300Products[0]);
    if (in_list(key, kNight0230Products, n0230))
        return kNightEnd0230;
    if (in_list(key, kNight0100Products, n0100))
        return kNightEnd0100;
    if (in_list(key, kNight2300Products, n2300))
        return kNightEnd2300;
    return 0;
}

} // namespace

const char* phase_kind_name(PhaseKind kind) noexcept {
    switch (kind) {
    case PhaseKind::PreOpen:
        return "pre_open";
    case PhaseKind::Auction:
        return "auction";
    case PhaseKind::AuctionNoCancel:
        return "auction_nocancel";
    case PhaseKind::AuctionMatch:
        return "auction_match";
    case PhaseKind::Continuous:
        return "continuous";
    case PhaseKind::Break:
        return "break";
    case PhaseKind::CloseAuction:
        return "close_auction";
    case PhaseKind::AfterHours:
        return "after_hours";
    case PhaseKind::Closed:
        return "closed";
    }
    return "closed";
}

PhaseKind phase_kind_from_name(const char* name) noexcept {
    if (!name)
        return PhaseKind::Closed;
    if (std::strcmp(name, "pre_open") == 0)
        return PhaseKind::PreOpen;
    if (std::strcmp(name, "auction") == 0)
        return PhaseKind::Auction;
    if (std::strcmp(name, "auction_nocancel") == 0)
        return PhaseKind::AuctionNoCancel;
    if (std::strcmp(name, "auction_match") == 0)
        return PhaseKind::AuctionMatch;
    if (std::strcmp(name, "continuous") == 0)
        return PhaseKind::Continuous;
    if (std::strcmp(name, "break") == 0)
        return PhaseKind::Break;
    if (std::strcmp(name, "close_auction") == 0)
        return PhaseKind::CloseAuction;
    if (std::strcmp(name, "after_hours") == 0)
        return PhaseKind::AfterHours;
    return PhaseKind::Closed;
}

SessionProfileSpec session_profile_for(const char* klass, const char* code) noexcept {
    SessionProfileSpec spec{};
    if (!klass)
        return spec;
    // Built-in Chinese and Hong Kong ladders are written in venue-local time
    // (UTC+08:00); keep them pinned to that offset so a server in another
    // timezone or DST zone still evaluates the venue's real phases.
    const auto venue_tz = [&spec]() { spec.tz_offset_min = 8 * 60; };
    char key[8]{};
    (void)lower_prefix(code, key, sizeof key);

    // Stock Connect is the one place where the class alone is misleading: a
    // Shanghai or Shenzhen share reached through the Hong Kong link is quoted
    // and cleared as a Hong Kong instrument but still trades on the mainland
    // session. The suffix decides, because the same name may be configured under
    // either class depending on which gateway carries it.
    if (has_suffix(code, ".HKSH") || has_suffix(code, ".HKSZ")) {
        SessionProfileSpec a = a_share_ladder(code);
        a.tz_offset_min = 8 * 60;
        return a;
    }

    if (std::strcmp(klass, "hkstock") == 0) {
        spec.kind = SessionProfile::HkStock;
        venue_tz();
        return spec;
    }
    if (std::strcmp(klass, "usstock") == 0) {
        spec.kind = SessionProfile::UsStock;
        return spec;
    }
    if (std::strcmp(klass, "future") == 0 || std::strcmp(klass, "option") == 0) {
        const bool listed_cash =
            has_suffix(code, ".SH") || has_suffix(code, ".SZ") || has_suffix(code, ".SS") || has_suffix(code, ".BJ");
        if (std::strcmp(klass, "option") == 0 && listed_cash) {
            spec.kind = SessionProfile::CnOption;
            venue_tz();
            return spec;
        }
        const int nIdx = static_cast<int>(sizeof kCffexIndex / sizeof kCffexIndex[0]);
        const int nBond = static_cast<int>(sizeof kCffexBond / sizeof kCffexBond[0]);
        if (in_list(key, kCffexIndex, nIdx)) {
            spec.kind = SessionProfile::IndexFuture;
            venue_tz();
            return spec;
        }
        if (in_list(key, kCffexBond, nBond)) {
            spec.kind = SessionProfile::BondFuture;
            venue_tz();
            return spec;
        }
        const int32_t close = night_close_of(key);
        if (close > 0) {
            spec.kind = SessionProfile::FutureNight;
            spec.night_close_sec = close;
        } else {
            spec.kind = SessionProfile::FutureDay;
        }
        venue_tz();
        return spec;
    }
    if (std::strcmp(klass, "astock") == 0 || std::strcmp(klass, "etf") == 0 || std::strcmp(klass, "bond") == 0) {
        SessionProfileSpec a = a_share_ladder(code);
        a.tz_offset_min = 8 * 60;
        return a;
    }
    return spec;
}

int session_profile_id(const SessionProfileSpec& spec, char* out, int cap) noexcept {
    if (!out || cap <= 0)
        return 0;
    const char* base = "unknown";
    switch (spec.kind) {
    case SessionProfile::AStock:
        base = "astock";
        break;
    case SessionProfile::AStockAfterHours:
        base = "astock-ah";
        break;
    case SessionProfile::CnOption:
        base = "cn-option";
        break;
    case SessionProfile::HkStock:
        base = "hkstock";
        break;
    case SessionProfile::FutureDay:
        base = "future";
        break;
    case SessionProfile::FutureNight:
        base = "future-night";
        break;
    case SessionProfile::IndexFuture:
        base = "index-future";
        break;
    case SessionProfile::BondFuture:
        base = "bond-future";
        break;
    case SessionProfile::UsStock:
        base = "us";
        break;
    case SessionProfile::Custom:
        base = spec.custom_id[0] ? spec.custom_id : "custom";
        break;
    case SessionProfile::Unknown:
        break;
    }
    int n = 0;
    if (spec.kind == SessionProfile::FutureNight) {
        // Encode the night close so two products with different closes do not
        // share one ladder row: future-night-2300, future-night-0230, ...
        const int hours = spec.night_close_sec / 3600;
        const int mins = (spec.night_close_sec % 3600) / 60;
        n = std::snprintf(out, static_cast<std::size_t>(cap), "%s-%02d%02d", base, hours, mins);
    } else {
        n = std::snprintf(out, static_cast<std::size_t>(cap), "%s", base);
    }
    if (n < 0) {
        out[0] = 0;
        return 0;
    }
    return n < cap ? n : cap - 1;
}

bool session_profile_parse(const char* id, SessionProfileSpec& out) noexcept {
    if (!id || !id[0])
        return false;
    SessionProfileSpec spec{};
    bool cn_venue = true;
    if (std::strcmp(id, "astock") == 0)
        spec.kind = SessionProfile::AStock;
    else if (std::strcmp(id, "astock-ah") == 0)
        spec.kind = SessionProfile::AStockAfterHours;
    else if (std::strcmp(id, "cn-option") == 0)
        spec.kind = SessionProfile::CnOption;
    else if (std::strcmp(id, "hkstock") == 0)
        spec.kind = SessionProfile::HkStock;
    else if (std::strcmp(id, "future") == 0)
        spec.kind = SessionProfile::FutureDay;
    else if (std::strcmp(id, "index-future") == 0)
        spec.kind = SessionProfile::IndexFuture;
    else if (std::strcmp(id, "bond-future") == 0)
        spec.kind = SessionProfile::BondFuture;
    else if (std::strcmp(id, "us") == 0) {
        spec.kind = SessionProfile::UsStock;
        cn_venue = false;
    } else if (std::strncmp(id, "future-night-", 13) == 0) {
        const char* p = id + 13;
        if (std::strlen(p) != 4 || p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9' || p[2] < '0' || p[2] > '9' ||
            p[3] < '0' || p[3] > '9') {
            return false;
        }
        const int h = (p[0] - '0') * 10 + (p[1] - '0');
        const int m = (p[2] - '0') * 10 + (p[3] - '0');
        if (h > 23 || m > 59)
            return false;
        spec.kind = SessionProfile::FutureNight;
        spec.night_close_sec = h * 3600 + m * 60;
    } else {
        return false;
    }
    if (cn_venue) spec.tz_offset_min = 8 * 60;
    out = spec;
    return true;
}

// Builds one venue-local calendar day in venue-local seconds. Weekend and
// holiday checks are applied to this venue date, not to the server date.
static int build_venue_day(int32_t ymd, const SessionProfileSpec& spec, const SessionCal& cal,
                           SessionDay& out) noexcept {
    out = SessionDay{};
    if (!ymd_valid(ymd))
        return -1;
    out.ymd = ymd;
    const int wd = ymd_weekday(ymd);
    if (wd == 0 || (spec.weekend_mask & (1u << (wd - 1))) != 0) return 0;
    if (spec.use_calendar && cal.closed && cal.closed->has(ymd)) return 0;
    const bool early = hk_half_day(ymd) || (cal.halfday && cal.halfday->has(ymd));

    switch (spec.kind) {
    case SessionProfile::Unknown:
    case SessionProfile::UsStock:
        // No ladder: the venue itself decides, so the frame never gates.
        out.session = 1;
        return 0;

    case SessionProfile::AStock:
    case SessionProfile::AStockAfterHours:
        push_span(out, kCnAuctionBeg, kCnAuctionNoCancelBeg, PhaseKind::Auction, 1, 1);
        push_span(out, kCnAuctionNoCancelBeg, kCnAuctionEnd, PhaseKind::AuctionNoCancel, 1, 0);
        push_span(out, kCnAuctionEnd, kCnOpen, PhaseKind::PreOpen, 0, 0);
        push_continuous(out, kCnOpen, kCnMorningEnd);
        push_break(out, kCnMorningEnd, kCnAfternoon);
        push_continuous(out, kCnAfternoon, kCnCloseAuctionBeg);
        push_span(out, kCnCloseAuctionBeg, kCnClose, PhaseKind::CloseAuction, 1, 0);
        // Closing-price declarations are accepted from the close; matching and
        // cancels run through 15:30.
        push_span(out, kCnClose, kCnAfterHoursEnd, PhaseKind::AfterHours, 1, 1);
        break;

    case SessionProfile::CnOption:
        push_span(out, kCnAuctionBeg, kCnAuctionNoCancelBeg, PhaseKind::Auction, 1, 1);
        push_span(out, kCnAuctionNoCancelBeg, kCnAuctionEnd, PhaseKind::AuctionNoCancel, 1, 0);
        push_span(out, kCnAuctionEnd, kCnOpen, PhaseKind::PreOpen, 0, 0);
        push_continuous(out, kCnOpen, kCnMorningEnd);
        push_break(out, kCnMorningEnd, kCnAfternoon);
        push_continuous(out, kCnAfternoon, kCnOptionClose);
        break;

    case SessionProfile::HkStock: {
        push_span(out, kHkAuctionBeg, kHkNoCancelBeg, PhaseKind::Auction, 1, 1);
        push_span(out, kHkNoCancelBeg, kHkFreezeBeg, PhaseKind::AuctionNoCancel, 1, 0);
        push_span(out, kHkFreezeBeg, kHkInputBeg, PhaseKind::PreOpen, 0, 0);
        push_span(out, kHkInputBeg, kHkOpen, PhaseKind::AuctionNoCancel, 1, 0);
        push_continuous(out, kHkOpen, kHkMorningEnd);
        if (early) {
            // Christmas Eve, New Year's Eve and the Lunar New Year eve stop
            // at noon: no afternoon session and no closing auction.
            out.half = 1;
            break;
        }
        push_break(out, kHkMorningEnd, kHkAfternoon);
        push_continuous(out, kHkAfternoon, kHkCasBeg);
        push_span(out, kHkCasBeg, kHkCasEnd, PhaseKind::CloseAuction, 1, 0);
        push_span(out, kHkCasEnd, kHkRandomEnd, PhaseKind::PreOpen, 0, 0);
        break;
    }

    case SessionProfile::FutureDay:
    case SessionProfile::FutureNight:
        if (spec.kind == SessionProfile::FutureNight && spec.night_close_sec > 0 &&
            night_trading_allowed(ymd, cal)) {
            push_span(out, kNightAuctionBeg, kNightAuctionMatch, PhaseKind::Auction, 1, 1);
            push_span(out, kNightAuctionMatch, kNightOpen, PhaseKind::AuctionMatch, 0, 0);
            push_continuous(out, kNightOpen, spec.night_close_sec);
        }
        push_span(out, kFutAuctionBeg, kFutAuctionMatch, PhaseKind::Auction, 1, 1);
        push_span(out, kFutAuctionMatch, kFutOpen, PhaseKind::AuctionMatch, 0, 0);
        push_continuous(out, kFutOpen, kFutBreak1);
        push_break(out, kFutBreak1, kFutResume1);
        push_continuous(out, kFutResume1, kFutBreak2);
        push_break(out, kFutBreak2, kFutResume2);
        push_continuous(out, kFutResume2, kFutClose);
        break;

    case SessionProfile::IndexFuture:
    case SessionProfile::BondFuture: {
        push_span(out, kCffexAuctionBeg, kCffexAuctionMatch, PhaseKind::Auction, 1, 1);
        push_span(out, kCffexAuctionMatch, kCffexOpen, PhaseKind::AuctionMatch, 0, 0);
        push_continuous(out, kCffexOpen, kCnMorningEnd);
        push_break(out, kCnMorningEnd, kCnAfternoon);
        if (spec.kind == SessionProfile::IndexFuture) {
            push_continuous(out, kCnAfternoon, kCnCloseAuctionBeg);
            push_span(out, kCnCloseAuctionBeg, kCffexIndexClose, PhaseKind::CloseAuction, 1, 0);
        } else {
            push_continuous(out, kCnAfternoon, kCffexBondClose);
        }
        break;
    }

    case SessionProfile::Custom: {
        // Config-defined venue: spans are written in venue-local seconds and
        // shifted into server-local seconds for this calendar date.
        for (int i = 0; i < spec.custom_n && i < kCustomPhaseCap; ++i) {
            const CustomPhaseSpan& cs = spec.custom[i];
            if (cs.begin_sec < 0 || cs.begin_sec >= kSecPerDay || cs.end_sec < 0 || cs.end_sec >= kSecPerDay ||
                cs.begin_sec == cs.end_sec)
                continue;
            const uint8_t kv = cs.kind;
            if (kv > static_cast<uint8_t>(PhaseKind::AfterHours)) continue;
            const PhaseKind kind = static_cast<PhaseKind>(kv);
            uint8_t order = 0;
            uint8_t cancel = 0;
            phase_kind_access(kind, order, cancel);
            push_span(out, cs.begin_sec, cs.end_sec, kind, order, cancel);
        }
        break;
    }
    }
    out.session = out.n > 0 ? 1 : 0;
    return out.n;
}

int session_day_build(int32_t ymd, const SessionProfileSpec& spec, const SessionCal& cal, SessionDay& out) noexcept {
    const int rc = build_venue_day(ymd, spec, cal, out);
    if (rc < 0) return rc;
    if (out.n == 0) return 0;
    const int32_t shift = spec.tz_offset_min == kTzServerLocal
                              ? 0
                              : (server_offset_min(ymd) - spec.tz_offset_min) * 60;
    if (shift != 0) {
        // Rotate this venue-local ladder into server-local seconds. A wrapping
        // span keeps its server-local wrap semantics for the next day's tail.
        for (int i = 0; i < out.n; ++i) {
            PhaseSpan& s = out.span[i];
            s.begin_sec = (s.begin_sec + shift) % kSecPerDay;
            s.end_sec = (s.end_sec + shift) % kSecPerDay;
            if (s.begin_sec < 0) s.begin_sec += kSecPerDay;
            if (s.end_sec < 0) s.end_sec += kSecPerDay;
        }
        int kept = 0;
        for (int i = 0; i < out.n; ++i) {
            const PhaseSpan& s = out.span[i];
            if (s.begin_sec == s.end_sec) continue;
            out.span[kept++] = s;
        }
        out.n = static_cast<uint8_t>(kept);
        out.session = out.n > 0 ? 1 : 0;
    }
    return out.n;
}

int session_day_build_server(int32_t server_ymd, const SessionProfileSpec& spec, const SessionCal& cal,
                             SessionDay& out) noexcept {
    out = SessionDay{};
    if (!ymd_valid(server_ymd))
        return -1;
    out.ymd = server_ymd;
    if (spec.kind == SessionProfile::Unknown || spec.kind == SessionProfile::UsStock) {
        SessionDay d{};
        (void)build_venue_day(server_ymd, spec, cal, d);
        out.session = d.session;
        return 0;
    }
    const int32_t shift = spec.tz_offset_min == kTzServerLocal
                              ? 0
                              : (server_offset_min(server_ymd) - spec.tz_offset_min) * 60;
    // A timezone difference can move a venue date's morning or night spans
    // into the previous or next server day. Gather the three candidate venue
    // dates, validate each one against its own calendar, then clip their
    // shifted spans onto this server day. Spans crossing server midnight are
    // stored non-wrapping here, so phase lookup needs no previous-day tail.
    for (int delta = -1; delta <= 1; ++delta) {
        const int32_t venue_ymd = delta == 0 ? server_ymd : shift_ymd(server_ymd, delta);
        SessionDay vday{};
        (void)build_venue_day(venue_ymd, spec, cal, vday);
        for (int i = 0; i < vday.n; ++i) {
            const PhaseSpan& s = vday.span[i];
            int32_t b = s.begin_sec;
            int32_t e = s.end_sec;
            if (e <= b) e += kSecPerDay;
            const int32_t s_abs = delta * kSecPerDay + b + shift;
            const int32_t e_abs = delta * kSecPerDay + e + shift;
            if (s_abs >= kSecPerDay || e_abs <= 0) continue;
            const int32_t cb = s_abs < 0 ? 0 : s_abs;
            const int32_t ce = e_abs > kSecPerDay ? kSecPerDay : e_abs;
            if (cb >= ce) continue;
            if (vday.half) out.half = 1;
            push_span(out, cb, ce, s.kind, s.order, s.cancel);
        }
    }
    out.session = out.n > 0 ? 1 : 0;
    return out.n;
}

int session_day_build(int32_t ymd, const SessionProfileSpec& spec, const ClosedDays* closed, SessionDay& out) noexcept {
    SessionCal cal{};
    cal.closed = closed;
    return session_day_build(ymd, spec, cal, out);
}

int session_day_build_server(int32_t server_ymd, const SessionProfileSpec& spec, const ClosedDays* closed,
                             SessionDay& out) noexcept {
    SessionCal cal{};
    cal.closed = closed;
    return session_day_build_server(server_ymd, spec, cal, out);
}

const PhaseSpan* session_phase_at(const SessionDay& day, int32_t sec) noexcept {
    if (sec < 0 || sec >= kSecPerDay)
        return nullptr;
    for (int i = 0; i < day.n; ++i) {
        const PhaseSpan& s = day.span[i];
        if (s.begin_sec < s.end_sec) {
            if (sec >= s.begin_sec && sec < s.end_sec)
                return &s;
        } else if (sec >= s.begin_sec) {
            return &s;
        }
    }
    return nullptr;
}

const PhaseSpan* session_phase_lookup(const SessionDay& prev, const SessionDay& day, int32_t sec) noexcept {
    if (const PhaseSpan* s = session_phase_at(day, sec))
        return s;
    // Nothing matched in today's own spans: the early-morning tail of a night
    // session belongs to the frame that began yesterday evening.
    for (int i = 0; i < prev.n; ++i) {
        const PhaseSpan& s = prev.span[i];
        if (s.begin_sec >= s.end_sec && sec < s.end_sec)
            return &s;
    }
    return nullptr;
}

int session_next_begin(const SessionDay& day, int32_t sec) noexcept {
    int best = -1;
    for (int i = 0; i < day.n; ++i) {
        const int32_t b = day.span[i].begin_sec;
        if (b > sec && (best < 0 || b < best))
            best = b;
    }
    return best;
}

int session_span_remaining(const PhaseSpan& span, int32_t sec) noexcept {
    if (span.begin_sec < span.end_sec) {
        if (sec < span.begin_sec || sec >= span.end_sec)
            return 0;
        return span.end_sec - sec;
    }
    if (sec >= span.begin_sec)
        return kSecPerDay - sec + span.end_sec;
    if (sec < span.end_sec)
        return span.end_sec - sec;
    return 0;
}

bool session_day_open(const SessionDay& day) noexcept {
    for (int i = 0; i < day.n; ++i) {
        const PhaseSpan& s = day.span[i];
        if (s.order || s.cancel)
            return true;
    }
    return false;
}

bool session_clock(int64_t unix_us, int32_t& ymd, int32_t& sec) noexcept {
    const time_t t = static_cast<time_t>(unix_us / 1000000);
    std::tm tm{};
    if (!localtime_r(&t, &tm))
        return false;
    ymd = (tm.tm_year + 1900) * 10000 + (tm.tm_mon + 1) * 100 + tm.tm_mday;
    sec = tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec;
    return true;
}

int64_t session_stamp_us(int32_t ymd, int32_t sec) noexcept {
    if (!ymd_valid(ymd) || sec < 0 || sec >= kSecPerDay)
        return 0;
    std::tm tm{};
    tm.tm_year = ymd / 10000 - 1900;
    tm.tm_mon = (ymd / 100) % 100 - 1;
    tm.tm_mday = ymd % 100;
    tm.tm_hour = sec / 3600;
    tm.tm_min = (sec / 60) % 60;
    tm.tm_sec = sec % 60;
    tm.tm_isdst = -1;
    const time_t t = mktime(&tm);
    if (t == static_cast<time_t>(-1))
        return 0;
    return static_cast<int64_t>(t) * 1000000;
}

bool hk_half_day(int32_t ymd) noexcept {
    if (!ymd_valid(ymd))
        return false;
    const int mmdd = ymd % 10000;
    // Christmas Eve and New Year's Eve are fixed; the Lunar New Year eve moves
    // with the lunar calendar, so only the recent years are listed and
    // run/calendar.conf carries the rest.
    if (mmdd == 1224 || mmdd == 1231)
        return true;
    static constexpr int32_t kLnyEve[] = {20230120, 20240209, 20250128, 20260216, 20270205, 20280125};
    for (const int32_t d : kLnyEve) {
        if (d == ymd)
            return true;
    }
    return false;
}

} // namespace pitlane
