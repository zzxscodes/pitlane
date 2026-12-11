#pragma once

// Monitoring configuration for the ops console, read from plain files instead of
// tables.
//
// Three things a desk needs to describe about its own supervision, none of which
// belongs in the trading config:
//
//   * sites: the deployment's subsystems, each with the weekday span and the
//     hours it is meant to be up, so the console can say "off hours" instead of
//     "down" and page only on a real failure.
//   * limits: per-bucket warn/critical bands for the risk indicators, so a
//     single account or product can carry a tighter ceiling than the desk
//     default without a rebuild.
//   * groups: named account groups with portfolio ceilings, so a book can be
//     bounded as a whole rather than one account at a time.
//
// Everything is a fixed table read once at startup and re-read on `reload`. A
// reader walks arrays; nothing allocates per row and nothing is touched on the
// order path.
//
// Format:
//
//   site  = <id> <name> [machine=<host>] [week=<1-7>-<1-7>] [window=HHMM-HHMM]
//           [enabled=0|1]
//   limit = <axis> <bucket> <indicator> <warn> <critical>
//   group = <name> <acct>[,<acct>...] [max_gross=<n>] [max_net=<n>]
//           [max_acct=<n>] [halt=0|1]
//
// `axis` is one of product, account, strategy, product&strategy,
// account&strategy, account&market, or default. `bucket` is the row key the board
// publishes (`prod=astock`, `acct=1`, `acct=1;mkt=1`) or `default`. `indicator` is
// an indicator name such as `order_cnt_1m`, or `default` for every indicator in
// the bucket. A limit resolves exact bucket first, then the bucket named
// `default`, then the indicator named `default`, then the caller's fallback.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pitlane {

inline constexpr int kMaxSites = 24;
inline constexpr int kMaxLimits = 192;
inline constexpr int kMaxGroups = 16;
inline constexpr int kMaxGroupAccts = 32;
inline constexpr int kSiteIdLen = 20;
inline constexpr int kSiteNameLen = 32;
inline constexpr int kBucketLen = 40;
inline constexpr int kAxisNameLen = 20;
inline constexpr int kIndicatorLen = 24;

struct SiteSpec {
    char id[kSiteIdLen]{};
    char name[kSiteNameLen]{};
    char machine[32]{};   // host that runs it; empty means "this host"
    int begin_min{0};     // minutes of the local day; 0/0 means no window
    int end_min{0};
    int week_begin{1};    // 1 Monday .. 7 Sunday
    int week_end{5};
    uint8_t enabled{1};
};

struct LimitSpec {
    char axis[kAxisNameLen]{};   // "product", "account", ..., "default"
    char bucket[kBucketLen]{};   // "prod=astock", "acct=1", "default"
    char name[kIndicatorLen]{};  // indicator name or "default"
    int64_t warn{0};
    int64_t critical{0};
};

struct GroupSpec {
    char name[24]{};
    uint32_t acct[kMaxGroupAccts]{};
    int n{0};
    int64_t max_gross{0};
    int64_t max_net{0};
    int64_t max_acct{0};
    uint8_t halt{0};
};

// Where a site stands against its own calendar. A site outside its weekday or
// its hours is not "down": the console reports the distinction so an operator
// is not paged every evening.
enum class SiteState : uint8_t {
    Disabled = 0, // enabled=0 in the file
    OffWeek = 1,  // outside the weekday span
    OffHours = 2, // inside the weekday, outside the hours
    Starting = 3, // inside the first minutes of the window
    Up = 4,       // inside the window, data arriving
    Stale = 5,    // inside the window, no fresh report
    Warn = 6,     // inside the window, an app is not running
};

inline const char* site_state_name(SiteState s) noexcept {
    switch (s) {
    case SiteState::Disabled: return "disabled";
    case SiteState::OffWeek: return "off-week";
    case SiteState::OffHours: return "off-hours";
    case SiteState::Starting: return "starting";
    case SiteState::Up: return "up";
    case SiteState::Stale: return "stale";
    case SiteState::Warn: return "warn";
    }
    return "disabled";
}

inline bool site_state_alerting(SiteState s) noexcept {
    return s == SiteState::Stale || s == SiteState::Warn;
}

// A wall-clock reading in the site's own terms: weekday 1..7 (Monday first) and
// minute of day. Passed in rather than read here so a test can place the clock.
struct SiteClock {
    int weekday{1};
    int minute{0};
};

// Weekday from an epoch day count, Monday = 1. 1970-01-01 was a Thursday, so
// day 0 is 4 and every week after it repeats with the same offset.
inline int weekday_from_epoch_day(int64_t days) noexcept {
    const int64_t d = ((days % 7) + 7) % 7;
    return static_cast<int>((d + 3) % 7) + 1;
}

inline bool site_in_week(const SiteSpec& s, int weekday) noexcept {
    const int b = s.week_begin > 0 ? s.week_begin : 1;
    const int e = s.week_end > 0 ? s.week_end : 7;
    if (b <= e) return weekday >= b && weekday <= e;
    // A span that wraps Sunday, e.g. 6-2 for a weekend-plus-Monday window.
    return weekday >= b || weekday <= e;
}

// Minutes into the window, or -1 when the clock is outside it. A window whose
// end is not after its begin runs over midnight, which a night session needs.
inline int site_minutes_in(const SiteSpec& s, int minute) noexcept {
    const int b = s.begin_min;
    const int e = s.end_min;
    if (b == e) return 0; // no window: always inside
    if (b < e) {
        if (minute < b || minute >= e) return -1;
        return minute - b;
    }
    if (minute >= b) return minute - b;
    if (minute < e) return 1440 - b + minute;
    return -1;
}

inline bool site_has_window(const SiteSpec& s) noexcept { return s.begin_min != s.end_min; }

// `fresh` says whether a report arrived inside the freshness window, `bad` how
// many apps are known to be enabled and not running. The `starting` band only
// applies to a site that states a window: a site meant to run around the clock
// has no start moment to be early for.
inline SiteState site_state(const SiteSpec& s, const SiteClock& clock, bool fresh, int bad,
                            int starting_minutes = 3) noexcept {
    if (!s.enabled) return SiteState::Disabled;
    if (!site_in_week(s, clock.weekday)) return SiteState::OffWeek;
    const int in = site_minutes_in(s, clock.minute);
    if (in < 0) return SiteState::OffHours;
    if (starting_minutes > 0 && site_has_window(s) && in < starting_minutes) return SiteState::Starting;
    if (bad > 0) return SiteState::Warn;
    if (!fresh) return SiteState::Stale;
    return SiteState::Up;
}

class MonitorConf {
public:
    static constexpr int kFileCap = 256 * 1024;

    void clear() noexcept {
        site_n_ = 0;
        limit_n_ = 0;
        group_n_ = 0;
    }

    int site_count() const noexcept { return site_n_; }
    int limit_count() const noexcept { return limit_n_; }
    int group_count() const noexcept { return group_n_; }

    const SiteSpec& site(int i) const noexcept { return sites_[i < 0 ? 0 : (i >= site_n_ ? site_n_ - 1 : i)]; }
    const LimitSpec& limit(int i) const noexcept { return limits_[i < 0 ? 0 : (i >= limit_n_ ? limit_n_ - 1 : i)]; }
    const GroupSpec& group(int i) const noexcept { return groups_[i < 0 ? 0 : (i >= group_n_ ? group_n_ - 1 : i)]; }

    int find_site(const char* id) const noexcept {
        if (!id || !id[0]) return -1;
        for (int i = 0; i < site_n_; ++i)
            if (std::strcmp(sites_[i].id, id) == 0) return i;
        return -1;
    }

    int find_group(const char* name) const noexcept {
        if (!name || !name[0]) return -1;
        for (int i = 0; i < group_n_; ++i)
            if (std::strcmp(groups_[i].name, name) == 0) return i;
        return -1;
    }

    // Bucket index of the group holding `acct`, or -1.
    int group_of(uint32_t acct) const noexcept {
        if (acct == 0) return -1;
        for (int i = 0; i < group_n_; ++i) {
            for (int k = 0; k < groups_[i].n; ++k)
                if (groups_[i].acct[k] == acct) return i;
        }
        return -1;
    }

    void set_group_halt(int i, bool on) noexcept {
        if (i < 0 || i >= group_n_) return;
        groups_[i].halt = on ? 1 : 0;
    }

    // Adds or replaces one site row by id, so an edit from the console keeps the
    // file order and does not duplicate a row.
    bool upsert_site(const SiteSpec& spec) noexcept {
        if (!spec.id[0]) return false;
        const int at = find_site(spec.id);
        if (at >= 0) {
            sites_[at] = spec;
            return true;
        }
        if (site_n_ >= kMaxSites) return false;
        sites_[site_n_++] = spec;
        return true;
    }

    bool remove_site(const char* id) noexcept {
        const int at = find_site(id);
        if (at < 0) return false;
        for (int i = at; i + 1 < site_n_; ++i) sites_[i] = sites_[i + 1];
        --site_n_;
        sites_[site_n_] = SiteSpec{};
        return true;
    }

    bool upsert_group(const GroupSpec& spec) noexcept {
        if (!spec.name[0]) return false;
        const int at = find_group(spec.name);
        if (at >= 0) {
            groups_[at] = spec;
            return true;
        }
        if (group_n_ >= kMaxGroups) return false;
        groups_[group_n_++] = spec;
        return true;
    }

    bool remove_group(const char* name) noexcept {
        const int at = find_group(name);
        if (at < 0) return false;
        for (int i = at; i + 1 < group_n_; ++i) groups_[i] = groups_[i + 1];
        --group_n_;
        groups_[group_n_] = GroupSpec{};
        return true;
    }

    bool remove_limit(const char* axis, const char* bucket, const char* name) noexcept {
        const int at = find_limit(axis, bucket, name);
        if (at < 0) return false;
        for (int i = at; i + 1 < limit_n_; ++i) limits_[i] = limits_[i + 1];
        --limit_n_;
        limits_[limit_n_] = LimitSpec{};
        return true;
    }

    // Writes the whole configuration back in the same shape the loader reads, so
    // what the console shows is what a restart loads. Returns the bytes written,
    // or -1 when the file cannot be opened. Rewriting the file wholesale keeps
    // edits from having to patch lines in place; a rename makes the swap atomic.
    int save(const char* path) const noexcept {
        if (!path || !path[0]) return -1;
        char tmp[512];
        std::snprintf(tmp, sizeof tmp, "%s.tmp", path);
        std::FILE* f = std::fopen(tmp, "w");
        if (!f) return -1;
        std::fputs(
            "# pitlane monitoring configuration (read with --web, re-read on reload)\n"
            "#\n"
            "# site  = <id> <name> [machine=<host>] [week=<1-7>-<1-7>] [window=HHMM-HHMM]\n"
            "#         [enabled=0|1]\n"
            "# limit = <axis> <bucket> <indicator> <warn> <critical>\n"
            "# group = <name> <acct>[,<acct>...] [max_gross=<n>] [max_net=<n>]\n"
            "#         [max_acct=<n>] [halt=0|1]\n"
            "#\n"
            "# A site states the weekday span and the hours it is meant to run, so the\n"
            "# console reports \"off hours\" instead of \"down\" outside them. A limit row\n"
            "# states the two bands for one bucket; a bucket or indicator named `default`\n"
            "# is the fallback for the axis. A group bounds a portfolio as a whole.\n\n",
            f);
        int bytes = 0;
        for (int i = 0; i < site_n_; ++i) {
            const SiteSpec& s = sites_[i];
            bytes += std::fprintf(f, "site = %s %s", s.id, s.name);
            if (s.machine[0]) bytes += std::fprintf(f, " machine=%s", s.machine);
            bytes += std::fprintf(f, " week=%d-%d", s.week_begin, s.week_end);
            if (site_has_window(s))
                bytes += std::fprintf(f, " window=%02d%02d-%02d%02d", s.begin_min / 60, s.begin_min % 60,
                                      s.end_min / 60, s.end_min % 60);
            if (!s.enabled) bytes += std::fprintf(f, " enabled=0");
            bytes += std::fprintf(f, "\n");
        }
        if (site_n_ > 0) bytes += std::fprintf(f, "\n");
        for (int i = 0; i < limit_n_; ++i) {
            const LimitSpec& l = limits_[i];
            bytes += std::fprintf(f, "limit = %s %s %s %lld %lld\n", l.axis, l.bucket, l.name,
                                  static_cast<long long>(l.warn), static_cast<long long>(l.critical));
        }
        if (limit_n_ > 0) bytes += std::fprintf(f, "\n");
        for (int i = 0; i < group_n_; ++i) {
            const GroupSpec& g = groups_[i];
            bytes += std::fprintf(f, "group = %s ", g.name);
            for (int k = 0; k < g.n; ++k) bytes += std::fprintf(f, "%s%u", k ? "," : "", g.acct[k]);
            if (g.max_gross > 0) bytes += std::fprintf(f, " max_gross=%lld", static_cast<long long>(g.max_gross));
            if (g.max_net > 0) bytes += std::fprintf(f, " max_net=%lld", static_cast<long long>(g.max_net));
            if (g.max_acct > 0) bytes += std::fprintf(f, " max_acct=%lld", static_cast<long long>(g.max_acct));
            if (g.halt) bytes += std::fprintf(f, " halt=1");
            bytes += std::fprintf(f, "\n");
        }
        const bool ok = std::ferror(f) == 0;
        std::fclose(f);
        if (!ok) {
            std::remove(tmp);
            return -1;
        }
        if (std::rename(tmp, path) != 0) {
            std::remove(tmp);
            return -1;
        }
        return bytes;
    }

    // One bucket carries one override; a later row for the same key replaces the
    // earlier one so an operator can append a correction instead of editing.
    bool set_limit(const char* axis, const char* bucket, const char* name, int64_t warn, int64_t critical) noexcept {
        if (!axis || !bucket || !name) return false;
        const int at = find_limit(axis, bucket, name);
        LimitSpec* row = nullptr;
        if (at >= 0) {
            row = &limits_[at];
        } else {
            if (limit_n_ >= kMaxLimits) return false;
            row = &limits_[limit_n_++];
            std::snprintf(row->axis, sizeof row->axis, "%s", axis);
            std::snprintf(row->bucket, sizeof row->bucket, "%s", bucket);
            std::snprintf(row->name, sizeof row->name, "%s", name);
        }
        row->warn = warn;
        row->critical = critical;
        return true;
    }

    int find_limit(const char* axis, const char* bucket, const char* name) const noexcept {
        for (int i = 0; i < limit_n_; ++i) {
            if (std::strcmp(limits_[i].axis, axis) != 0) continue;
            if (std::strcmp(limits_[i].bucket, bucket) != 0) continue;
            if (!name_equal(limits_[i].name, name)) continue;
            return i;
        }
        return -1;
    }

    // Indicator names may carry a `_ppm` unit suffix on either side: a file row
    // states units (`count_cancel_ratio_ppm`) while the board names the row
    // (`count_cancel_ratio`). Comparing with the suffix ignored lets an operator
    // write either spelling and still hit the same row; every other difference is
    // a different indicator and must not match.
    static bool name_equal(const char* a, const char* b) noexcept {
        if (!a || !b) return false;
        std::size_t la = std::strlen(a);
        std::size_t lb = std::strlen(b);
        const auto bare = [](const char* s, std::size_t n) noexcept {
            if (n > 4 && std::strcmp(s + n - 4, "_ppm") == 0) return n - 4;
            return n;
        };
        la = bare(a, la);
        lb = bare(b, lb);
        return la == lb && std::strncmp(a, b, la) == 0;
    }

    // Both bands for one (axis, bucket, indicator). Resolution order is exact,
    // then the bucket-wide row, then the axis-wide row, then the file-wide row,
    // so a desk can state one ceiling and override a single bucket. Returns false
    // when nothing in the file applies, leaving the caller's fallback in place.
    bool resolve(const char* axis, const char* bucket, const char* name, int64_t& warn, int64_t& critical) const noexcept {
        const auto exact = [this](const char* a, const char* b, const char* n, int64_t& w, int64_t& c) {
            const int i = find_limit(a, b, n);
            if (i < 0) return false;
            // Both zero means "explicitly off", which is a decision, not a gap.
            w = limits_[i].warn;
            c = limits_[i].critical;
            return true;
        };
        if (exact(axis, bucket, name, warn, critical)) return true;
        if (exact(axis, bucket, "default", warn, critical)) return true;
        if (exact(axis, "default", name, warn, critical)) return true;
        if (exact(axis, "default", "default", warn, critical)) return true;
        // A row under `default` applies to every axis, so a global ceiling is one
        // line instead of six.
        if (exact("default", bucket, name, warn, critical)) return true;
        if (exact("default", bucket, "default", warn, critical)) return true;
        if (exact("default", "default", name, warn, critical)) return true;
        if (exact("default", "default", "default", warn, critical)) return true;
        return false;
    }

    // Reads the file, replacing what was loaded. A missing file is not an error:
    // the console then runs with the compiled defaults and no site list. Returns
    // the number of rows loaded, or -1 when the file could not be opened.
    int load(const char* path) noexcept {
        clear();
        if (!path || !path[0]) return -1;
        std::FILE* f = std::fopen(path, "r");
        if (!f) return -1;
        char line[512];
        while (std::fgets(line, sizeof line, f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (!*p || *p == '#' || *p == ';' || *p == '[' || *p == '\n' || *p == '\r') continue;
            char* eq = std::strchr(p, '=');
            if (!eq) continue;
            *eq = 0;
            char* key = p;
            char* ke = key + std::strlen(key);
            while (ke > key && (ke[-1] == ' ' || ke[-1] == '\t')) *--ke = 0;
            char* val = eq + 1;
            while (*val == ' ' || *val == '\t') ++val;
            char* ve = val + std::strlen(val);
            while (ve > val && (ve[-1] == '\n' || ve[-1] == '\r' || ve[-1] == ' ' || ve[-1] == '\t')) *--ve = 0;
            if (std::strcmp(key, "site") == 0) {
                parse_site(val);
            } else if (std::strcmp(key, "limit") == 0) {
                parse_limit(val);
            } else if (std::strcmp(key, "group") == 0) {
                parse_group(val);
            }
        }
        std::fclose(f);
        return site_n_ + limit_n_ + group_n_;
    }

private:
    // `option=` values are searched as a substring of the tail, which keeps the
    // loader short; a value must be followed by whitespace or the end.
    static const char* opt(const char* tail, const char* key) noexcept {
        if (!tail || !key) return nullptr;
        const char* p = tail;
        const std::size_t klen = std::strlen(key);
        while ((p = std::strstr(p, key)) != nullptr) {
            const char* after = p + klen;
            if (p == tail || p[-1] == ' ' || p[-1] == '\t') return after;
            p = after;
        }
        return nullptr;
    }

    static void copy_token(const char* v, char* out, int cap) noexcept {
        if (!out || cap <= 0) return;
        int i = 0;
        if (v) {
            while (v[i] && v[i] != ' ' && v[i] != '\t' && v[i] != ',' && i < cap - 1) {
                out[i] = v[i];
                ++i;
            }
        }
        out[i] = 0;
    }

    void parse_site(char* val) noexcept {
        if (site_n_ >= kMaxSites) return;
        char id[kSiteIdLen]{}, name[kSiteNameLen]{};
        int used = 0;
        if (std::sscanf(val, " %19s %31s %n", id, name, &used) < 2 || !id[0]) return;
        if (find_site(id) >= 0) return;
        SiteSpec s{};
        std::snprintf(s.id, sizeof s.id, "%s", id);
        std::snprintf(s.name, sizeof s.name, "%s", name);
        const char* rest = val + used;
        if (const char* v = opt(rest, "machine=")) copy_token(v, s.machine, sizeof s.machine);
        if (const char* v = opt(rest, "enabled=")) s.enabled = std::atoi(v) != 0 ? 1 : 0;
        if (const char* v = opt(rest, "week=")) {
            int b = 0, e = 0;
            if (std::sscanf(v, "%1d-%1d", &b, &e) == 2 && b >= 1 && b <= 7 && e >= 1 && e <= 7) {
                s.week_begin = b;
                s.week_end = e;
            }
        }
        if (const char* v = opt(rest, "window=")) {
            int b = 0, e = 0;
            if (std::sscanf(v, "%4d-%4d", &b, &e) == 2) {
                const int bm = (b / 100) * 60 + b % 100;
                const int em = (e / 100) * 60 + e % 100;
                if (bm >= 0 && bm < 1440 && em >= 0 && em < 1440) {
                    s.begin_min = bm;
                    s.end_min = em;
                }
            }
        }
        sites_[site_n_++] = s;
    }

    void parse_limit(char* val) noexcept {
        char axis[kAxisNameLen]{}, bucket[kBucketLen]{}, name[kIndicatorLen]{};
        long long warn = 0, critical = 0;
        if (std::sscanf(val, " %19s %39s %23s %lld %lld", axis, bucket, name, &warn, &critical) < 5) return;
        if (!axis[0] || !bucket[0] || !name[0]) return;
        if (warn < 0 || critical < 0) return;
        (void)set_limit(axis, bucket, name, static_cast<int64_t>(warn), static_cast<int64_t>(critical));
    }

    void parse_group(char* val) noexcept {
        if (group_n_ >= kMaxGroups) return;
        char name[24]{}, accts[192]{};
        int used = 0;
        if (std::sscanf(val, " %23s %191s %n", name, accts, &used) < 2 || !name[0]) return;
        if (find_group(name) >= 0) return;
        GroupSpec g{};
        std::snprintf(g.name, sizeof g.name, "%s", name);
        // Comma or plus separated account numbers.
        const char* c = accts;
        while (*c && g.n < kMaxGroupAccts) {
            while (*c == ',' || *c == '+') ++c;
            if (!*c) break;
            char* end = nullptr;
            const long v = std::strtol(c, &end, 10);
            if (end == c) break;
            if (v > 0 && v <= 0xffffffffL) g.acct[g.n++] = static_cast<uint32_t>(v);
            c = end;
        }
        const char* rest = val + used;
        if (const char* v = opt(rest, "max_gross=")) g.max_gross = std::atoll(v);
        if (const char* v = opt(rest, "max_net=")) g.max_net = std::atoll(v);
        if (const char* v = opt(rest, "max_acct=")) g.max_acct = std::atoll(v);
        if (const char* v = opt(rest, "halt=")) g.halt = std::atoi(v) != 0 ? 1 : 0;
        if (g.max_gross < 0) g.max_gross = 0;
        if (g.max_net < 0) g.max_net = 0;
        if (g.max_acct < 0) g.max_acct = 0;
        groups_[group_n_++] = g;
    }

    SiteSpec sites_[kMaxSites]{};
    LimitSpec limits_[kMaxLimits]{};
    GroupSpec groups_[kMaxGroups]{};
    int site_n_{0};
    int limit_n_{0};
    int group_n_{0};
};

} // namespace pitlane
