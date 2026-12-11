#pragma once

// Config-defined venue session profiles.
//
// Built-in ladders cover SSE/SZSE/BSE cash, listed options, HKEX, CFFEX and
// commodity futures. A new counter or an overseas venue with different hours
// is described in `run/sessions.conf` as a named profile, then pinned per
// instrument with `session=<id>` in `run/instruments.conf`:
//
//   profile = krx tz=+09:00 08:30-08:45:a 08:45-09:00:n 09:00-15:20:c 15:20-15:30:x
//
// Tokens:
//   tz=+HH:MM|-HH:MM|local   venue offset from UTC; default is server local
//   weekend=mon,...,sun|none weekdays treated as weekends (closed); default
//                             sat,sun; e.g. weekend=fri,sat or weekend=none
//   calendar=shared|none     share run/calendar.conf holidays; default none
//   HH:MM-HH:MM:<kind>       span in venue-local seconds; end < begin wraps
//                             midnight. Kinds: a auction, n auction_nocancel,
//                             m auction_match, c continuous, b break,
//                             x close_auction, h after_hours, p pre_open.
//
// The table is fixed-capacity and allocation-free; parsing runs at startup or
// after a console reload, never on the hot path.

#include "pitlane/book/session_frame.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pitlane {

struct SessionProfileDef {
    char id[24]{};
    SessionProfileSpec spec{};
};

class SessionProfileTable {
public:
    static constexpr int kMax = 32;

    void clear() noexcept { n_ = 0; }
    int count() const noexcept { return n_; }

    const SessionProfileDef* at(int i) const noexcept {
        return i >= 0 && i < n_ ? &def_[i] : nullptr;
    }

    const SessionProfileSpec* find(const char* id) const noexcept {
        if (!id || !id[0]) return nullptr;
        for (int i = 0; i < n_; ++i) {
            if (std::strcmp(def_[i].id, id) == 0) return &def_[i].spec;
        }
        return nullptr;
    }

    bool add(const char* id, const SessionProfileSpec& spec) noexcept {
        if (!id || !id[0]) return false;
        char name[24]{};
        std::snprintf(name, sizeof name, "%s", id);
        for (int i = 0; i < n_; ++i) {
            if (std::strcmp(def_[i].id, name) == 0) {
                def_[i].spec = spec;
                std::snprintf(def_[i].spec.custom_id, sizeof def_[i].spec.custom_id, "%s", name);
                return true;
            }
        }
        if (n_ >= kMax) return false;
        def_[n_].id[0] = 0;
        std::snprintf(def_[n_].id, sizeof def_[n_].id, "%s", name);
        def_[n_].spec = spec;
        std::snprintf(def_[n_].spec.custom_id, sizeof def_[n_].spec.custom_id, "%s", name);
        ++n_;
        return true;
    }

    // Loads a profile file. Missing files leave the table empty and return
    // false; malformed lines are skipped and counted in `bad_lines` when set.
    bool load(const char* path, int* bad_lines = nullptr) noexcept {
        clear();
        if (bad_lines) *bad_lines = 0;
        if (!path || !path[0]) return false;
        std::FILE* f = std::fopen(path, "r");
        if (!f) return false;
        char line[512];
        bool any_bad = false;
        while (std::fgets(line, sizeof line, f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (!*p || *p == '#' || *p == '\n' || *p == '\r') continue;
            char* eq = std::strchr(p, '=');
            if (!eq) {
                any_bad = true;
                if (bad_lines) ++*bad_lines;
                continue;
            }
            *eq = 0;
            char* ke = eq;
            while (ke > p && (ke[-1] == ' ' || ke[-1] == '\t')) --ke;
            *ke = 0;
            if (std::strcmp(p, "profile") != 0) continue;
            char id[24]{};
            SessionProfileSpec spec{};
            if (!parse_line(eq + 1, id, sizeof id, spec) || !add(id, spec)) {
                any_bad = true;
                if (bad_lines) ++*bad_lines;
            }
        }
        std::fclose(f);
        return !any_bad || n_ > 0;
    }

private:
    static bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

    static bool parse_hms(const char* s, int32_t& out) noexcept {
        // HH:MM, also accepts HH:MM:SS.
        if (!s) return false;
        const char* p = s;
        int h = 0, m = 0, sec = 0;
        if (!is_digit(p[0]) || !is_digit(p[1]) || p[2] != ':') return false;
        h = (p[0] - '0') * 10 + (p[1] - '0');
        if (!is_digit(p[3]) || !is_digit(p[4])) return false;
        m = (p[3] - '0') * 10 + (p[4] - '0');
        p += 5;
        if (*p == ':') {
            if (!is_digit(p[1]) || !is_digit(p[2]) || p[3] != 0) return false;
            sec = (p[1] - '0') * 10 + (p[2] - '0');
        } else if (*p != 0) {
            return false;
        }
        if (h < 0 || h > 23 || m < 0 || m > 59 || sec < 0 || sec > 59) return false;
        out = h * 3600 + m * 60 + sec;
        return true;
    }

    static bool parse_tz(const char* s, int32_t& out) noexcept {
        if (std::strcmp(s, "local") == 0 || std::strcmp(s, "server") == 0) {
            out = kTzServerLocal;
            return true;
        }
        if (std::strcmp(s, "UTC") == 0 || std::strcmp(s, "Z") == 0) {
            out = 0;
            return true;
        }
        if (!s || (s[0] != '+' && s[0] != '-')) return false;
        const int sign = s[0] == '-' ? -1 : 1;
        const char* p = s + 1;
        int h = -1, m = 0;
        if (is_digit(p[0]) && is_digit(p[1]) && p[2] == ':' && is_digit(p[3]) && is_digit(p[4]) && p[5] == 0) {
            h = (p[0] - '0') * 10 + (p[1] - '0');
            m = (p[3] - '0') * 10 + (p[4] - '0');
        } else if (is_digit(p[0]) && is_digit(p[1]) && is_digit(p[2]) && is_digit(p[3]) && p[4] == 0) {
            h = (p[0] - '0') * 10 + (p[1] - '0');
            m = (p[2] - '0') * 10 + (p[3] - '0');
        } else {
            return false;
        }
        if (h < 0 || h > 14 || m < 0 || m > 59) return false;
        out = sign * (h * 60 + m);
        return true;
    }

    static bool parse_weekend(const char* s, uint8_t& mask) noexcept {
        static const char* const kNames[7] = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};
        if (std::strcmp(s, "none") == 0) {
            mask = 0;
            return true;
        }
        uint8_t out = 0;
        const char* p = s;
        while (*p) {
            const char* comma = std::strchr(p, ',');
            const int n = comma ? static_cast<int>(comma - p) : static_cast<int>(std::strlen(p));
            int hit = -1;
            for (int i = 0; i < 7; ++i) {
                if (static_cast<int>(std::strlen(kNames[i])) == n && std::strncmp(p, kNames[i], n) == 0) {
                    hit = i;
                    break;
                }
            }
            if (hit < 0) return false;
            out |= static_cast<uint8_t>(1u << hit);
            if (!comma) break;
            p = comma + 1;
            if (!*p) return false;
        }
        mask = out;
        return true;
    }

    static bool parse_span(const char* tok, CustomPhaseSpan& out) noexcept {
        const char* dash = std::strchr(tok, '-');
        if (!dash) return false;
        const char* colon = std::strrchr(tok, ':');
        if (!colon || colon < dash) return false;
        char a[16]{}, b[16]{};
        const int n = static_cast<int>(dash - tok);
        if (n <= 0 || n >= static_cast<int>(sizeof a)) return false;
        std::memcpy(a, tok, static_cast<std::size_t>(n));
        const int bn = static_cast<int>(colon - dash - 1);
        if (bn <= 0 || bn >= static_cast<int>(sizeof b)) return false;
        std::memcpy(b, dash + 1, static_cast<std::size_t>(bn));
        if (colon[1] == 0 || colon[2] != 0) return false;
        int32_t begin = 0, end = 0;
        if (!parse_hms(a, begin) || !parse_hms(b, end)) return false;
        PhaseKind kind = PhaseKind::Closed;
        switch (colon[1]) {
        case 'a': kind = PhaseKind::Auction; break;
        case 'n': kind = PhaseKind::AuctionNoCancel; break;
        case 'm': kind = PhaseKind::AuctionMatch; break;
        case 'c': kind = PhaseKind::Continuous; break;
        case 'b': kind = PhaseKind::Break; break;
        case 'x': kind = PhaseKind::CloseAuction; break;
        case 'h': kind = PhaseKind::AfterHours; break;
        case 'p': kind = PhaseKind::PreOpen; break;
        default: return false;
        }
        out = CustomPhaseSpan{};
        out.begin_sec = begin;
        out.end_sec = end;
        out.kind = static_cast<uint8_t>(kind);
        phase_kind_access(kind, out.order, out.cancel);
        return true;
    }

    static bool parse_line(char* rest, char* id, int idcap, SessionProfileSpec& spec) noexcept {
        spec = SessionProfileSpec{};
        spec.kind = SessionProfile::Custom;
        spec.use_calendar = 0;
        spec.weekend_mask = kWeekendSatSun;
        char* save = nullptr;
        char* tok = strtok_r(rest, " \t\r\n", &save);
        if (!tok) return false;
        // Profile id: bounded ASCII letters/digits/_/-.
        std::size_t n = 0;
        for (; tok[n]; ++n) {
            const char c = tok[n];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                  c == '-'))
                return false;
            if (n + 1 >= static_cast<std::size_t>(idcap)) return false;
        }
        if (n == 0) return false;
        std::memcpy(id, tok, n + 1);
        int spans = 0;
        while ((tok = strtok_r(nullptr, " \t\r\n", &save)) != nullptr) {
            if (std::strncmp(tok, "tz=", 3) == 0) {
                if (!parse_tz(tok + 3, spec.tz_offset_min)) return false;
            } else if (std::strncmp(tok, "weekend=", 8) == 0) {
                if (!parse_weekend(tok + 8, spec.weekend_mask)) return false;
            } else if (std::strncmp(tok, "calendar=", 9) == 0) {
                if (std::strcmp(tok + 9, "shared") == 0) spec.use_calendar = 1;
                else if (std::strcmp(tok + 9, "none") == 0) spec.use_calendar = 0;
                else return false;
            } else {
                if (spans >= kCustomPhaseCap) return false;
                if (!parse_span(tok, spec.custom[spans])) return false;
                ++spans;
            }
        }
        if (spans == 0) return false;
        spec.custom_n = static_cast<uint8_t>(spans);
        std::snprintf(spec.custom_id, sizeof spec.custom_id, "%s", id);
        return true;
    }

    SessionProfileDef def_[kMax]{};
    int n_{0};
};

}  // namespace pitlane
