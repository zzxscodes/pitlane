#pragma once

// Roll-ups behind the console's monitoring pages.
//
// The board in `monitor_board.hpp` answers "what is tripping right now". An
// operator also needs three things that the board alone cannot answer:
//
//   * which subsystem each process belongs to, and whether that subsystem is
//     even supposed to be up at this hour, so "down" and "off hours" are told
//     apart instead of paging every evening;
//   * how one bucket's indicator moved over the session, so a climbing cancel
//     ratio is visible before it breaches;
//   * what an account group's book is worth as a whole, so a desk can bound a
//     portfolio instead of one account at a time.
//
// All three are fixed tables. The trading thread appends; the HTTP thread copies
// rows out. Nothing allocates, and the only file I/O is the explicit export and
// the date-range import an operator asks for.

#include "pitlane/ops/app_list.hpp"
#include "pitlane/ops/group_risk.hpp"
#include "pitlane/ops/monitor_board.hpp"
#include "pitlane/ops/monitor_conf.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace pitlane {

// ---- subsystem site roll-up -------------------------------------------------

// One site row. `state` folds the calendar, the freshness of the last report and
// the app health into the single word the console colours.
struct SiteRow {
    char id[kSiteIdLen]{};
    char name[kSiteNameLen]{};
    char machine[32]{};
    int begin_min{0};
    int end_min{0};
    int week_begin{1};
    int week_end{5};
    uint8_t enabled{1};
    uint8_t state{0}; // SiteState
    int apps{0};      // every enabled process bound to the site
    int expected{0};  // the subset whose own window is open now
    int running{0};
    int down{0};
    int missing{0};
    int64_t report_age_us{-1};
};

inline SiteState site_row_state(const SiteSpec& spec, const SiteClock& clock, bool fresh, int down,
                                int starting_minutes = 3) noexcept {
    return site_state(spec, clock, fresh, down, starting_minutes);
}

// An app's own `window=` is the span it is meant to run in. Outside it a process
// that is missing is not a fault: a strategy that only trades the day session has
// no reason to be up at 03:00, and paging on it would train an operator to ignore
// the page. An app with no window (begin == end) is expected around the clock.
inline bool app_in_window(const AppSpec& a, int minute) noexcept {
    if (a.begin_min == a.end_min) return true;
    if (a.begin_min < a.end_min) return minute >= a.begin_min && minute < a.end_min;
    // A window that runs over midnight.
    return minute >= a.begin_min || minute < a.end_min;
}

// The state one inventory row reads on the page: the join against the live set,
// except that an app outside its own window is `off-hours` instead of missing or
// stopped. `health` is the raw join and stays available for the inventory table.
inline const char* app_row_state(const AppSpec& a, const AppLive* live, int live_n, const SiteClock& clock,
                                 AppHealth* health_out = nullptr) noexcept {
    const AppHealth h = app_health(a, live, live_n);
    if (health_out) *health_out = h;
    if (h == AppHealth::Running) return app_health_name(h);
    if (h == AppHealth::Disabled) return app_health_name(h);
    // Unknown means this host has no live source at all, which the freshness of the
    // site report covers better than a per-app guess.
    if (h == AppHealth::Unknown) return app_health_name(h);
    if (!app_in_window(a, clock.minute)) return "off-hours";
    return app_health_name(h);
}

// Folds the inventory rows of one site against the live process set. Health comes
// from `app_health` so a name the host never mentions stays `missing` and is
// counted apart from a stopped process, exactly as the inventory table reports it.
// An app outside its own window is counted as neither up nor down, so a strategy
// that trades only the day session does not make its site look broken at night.
inline void site_tally(const AppSpec* apps, int app_n, const SiteRow& row, const AppLive* live, int live_n,
                       SiteRow& out, const SiteClock& clock = SiteClock{}) noexcept {
    out = row;
    out.apps = 0;
    out.expected = 0;
    out.running = 0;
    out.down = 0;
    out.missing = 0;
    for (int i = 0; i < app_n; ++i) {
        if (!apps[i].enabled) continue;
        ++out.apps;
        // Only the apps expected right now count toward the denominator: an app
        // whose own window has not opened is neither up nor missing.
        if (!app_in_window(apps[i], clock.minute)) continue;
        ++out.expected;
        switch (app_health(apps[i], live, live_n)) {
        case AppHealth::Running:
            ++out.running;
            break;
        case AppHealth::Missing:
            ++out.missing;
            ++out.down;
            break;
        case AppHealth::Failed:
        case AppHealth::Stopped:
            ++out.down;
            break;
        default:
            break;
        }
    }
}

// ---- per-bucket history -----------------------------------------------------

inline constexpr int kHistorySlots = 64;
inline constexpr int kHistorySamples = 96;
inline constexpr int kHistoryStampLen = 32;

// One sample of one indicator in one bucket. The fields mirror the board row so a
// chart and the live table cannot disagree about units.
struct HistorySample {
    int64_t stamp_us{0};
    int64_t current{0};
    int64_t warn{0};
    int64_t critical{0};
    uint8_t level{0};
};

struct HistorySlot {
    uint8_t axis{0}; // RiskAxis
    char bucket[kIndicatorKeyLen]{};
    char name[kIndicatorNameLen]{};
    HistorySample sample[kHistorySamples]{};
    int head{0};
    int n{0};
};

// Fixed slot table with a short ring per slot. A slot is created the first time
// its (axis, bucket, indicator) appears, so the capacity bounds memory rather
// than the number of accounts a deployment may configure.
class BucketHistory {
public:
    static constexpr int kSlots = kHistorySlots;
    static constexpr int kSamples = kHistorySamples;

    void clear() noexcept {
        n_ = 0;
        for (int i = 0; i < kSlots; ++i) slots_[i] = HistorySlot{};
    }

    int count() const noexcept { return n_; }
    const HistorySlot& at(int i) const noexcept { return slots_[i < 0 ? 0 : (i >= n_ ? n_ - 1 : i)]; }

    int find(RiskAxis axis, const char* bucket, const char* name) const noexcept {
        if (!bucket || !name) return -1;
        for (int i = 0; i < n_; ++i) {
            if (slots_[i].axis != static_cast<uint8_t>(axis)) continue;
            if (std::strcmp(slots_[i].bucket, bucket) != 0) continue;
            if (std::strcmp(slots_[i].name, name) != 0) continue;
            return i;
        }
        return -1;
    }

    // Appends one board row. Rows without a bucket key are host signals and are
    // not worth a per-bucket series, so they are skipped.
    bool add(const IndicatorRow& r, int64_t stamp_us) noexcept {
        if (!r.key[0] || !r.name[0]) return false;
        int i = find(r.axis, r.key, r.name);
        if (i < 0) {
            if (n_ >= kSlots) return false;
            i = n_++;
            slots_[i] = HistorySlot{};
            slots_[i].axis = static_cast<uint8_t>(r.axis);
            std::snprintf(slots_[i].bucket, sizeof slots_[i].bucket, "%s", r.key);
            std::snprintf(slots_[i].name, sizeof slots_[i].name, "%s", r.name);
        }
        HistorySlot& s = slots_[i];
        HistorySample& p = s.sample[s.head];
        p.stamp_us = stamp_us;
        p.current = r.current;
        p.warn = r.warn;
        p.critical = r.critical;
        p.level = r.level;
        s.head = (s.head + 1) % kSamples;
        if (s.n < kSamples) ++s.n;
        return true;
    }

    // Samples of one slot, oldest first. `since_us` trims the window, so a page
    // that only wants the tail asks for what it has not drawn.
    int samples(RiskAxis axis, const char* bucket, const char* name, int64_t since_us, HistorySample* out,
                int cap) const noexcept {
        if (!out || cap <= 0) return 0;
        const int i = find(axis, bucket, name);
        if (i < 0) return 0;
        const HistorySlot& s = slots_[i];
        const int start = s.n == kSamples ? s.head : 0;
        int got = 0;
        for (int k = 0; k < s.n && got < cap; ++k) {
            const HistorySample& p = s.sample[(start + k) % kSamples];
            if (since_us > 0 && p.stamp_us <= since_us) continue;
            out[got++] = p;
        }
        return got;
    }

    // One CSV line per slot sample, appended to `path`. The header is written when
    // the file is new, so a directory of daily files can be read back as one set.
    // A failed open returns the negative error count and writes nothing else.
    int export_csv(const char* path) const noexcept {
        if (!path || !path[0]) return -1;
        std::FILE* f = std::fopen(path, "a+");
        if (!f) return -1;
        std::fseek(f, 0, SEEK_END);
        const long size = std::ftell(f);
        if (size == 0)
            std::fputs("stamp_us,axis,bucket,indicator,current,warn,critical,level\n", f);
        int written = 0;
        for (int i = 0; i < n_; ++i) {
            const HistorySlot& s = slots_[i];
            const int start = s.n == kSamples ? s.head : 0;
            for (int k = 0; k < s.n; ++k) {
                const HistorySample& p = s.sample[(start + k) % kSamples];
                std::fprintf(f, "%lld,%s,%s,%s,%lld,%lld,%lld,%u\n", static_cast<long long>(p.stamp_us),
                             risk_axis_name(static_cast<RiskAxis>(s.axis)), s.bucket, s.name,
                             static_cast<long long>(p.current), static_cast<long long>(p.warn),
                             static_cast<long long>(p.critical), static_cast<unsigned>(p.level));
                ++written;
            }
        }
        std::fclose(f);
        return written;
    }

    // Reads samples back for one axis and bucket. `axis` may be empty for every
    // axis, and `bucket` empty for every bucket. Rows outside the stamp window are
    // skipped. Returns the number of samples copied.
    int import_csv(const char* path, const char* axis, const char* bucket, int64_t from_us, int64_t to_us,
                   HistorySample* out, char (*out_bucket)[kIndicatorKeyLen], char (*out_name)[kIndicatorNameLen],
                   int cap) const noexcept {
        if (!path || !path[0] || !out || cap <= 0) return 0;
        std::FILE* f = std::fopen(path, "r");
        if (!f) return 0;
        char line[256];
        int got = 0;
        while (std::fgets(line, sizeof line, f) && got < cap) {
            char* p = line;
            if (*p < '0' || *p > '9') continue; // header or blank
            char ax[24]{}, bk[kIndicatorKeyLen]{}, nm[kIndicatorNameLen]{};
            long long stamp = 0, cur = 0, warn = 0, crit = 0;
            int lvl = 0;
            if (std::sscanf(p, "%lld,%23[^,],%39[^,],%23[^,],%lld,%lld,%lld,%d", &stamp, ax, bk, nm, &cur, &warn,
                            &crit, &lvl) < 8)
                continue;
            if (axis && axis[0] && std::strcmp(axis, ax) != 0) continue;
            if (bucket && bucket[0] && std::strcmp(bucket, bk) != 0) continue;
            if (stamp < from_us || (to_us > 0 && stamp > to_us)) continue;
            HistorySample& s = out[got];
            s.stamp_us = static_cast<int64_t>(stamp);
            s.current = static_cast<int64_t>(cur);
            s.warn = static_cast<int64_t>(warn);
            s.critical = static_cast<int64_t>(crit);
            s.level = static_cast<uint8_t>(lvl >= 0 && lvl <= 255 ? lvl : 0);
            if (out_bucket) std::snprintf(out_bucket[got], kIndicatorKeyLen, "%s", bk);
            if (out_name) std::snprintf(out_name[got], kIndicatorNameLen, "%s", nm);
            ++got;
        }
        std::fclose(f);
        return got;
    }

private:
    HistorySlot slots_[kSlots]{};
    int n_{0};
};

// ---- account-group risk -----------------------------------------------------

// One group's book, as the console shows it: the totals, the caps and the reason
// bits that tripped. `GroupRiskBook` keeps the numbers; this view adds the
// headroom so a row reads "1.2M of 3.0M" instead of only "breached".
struct GroupView {
    char name[24]{};
    int32_t accounts{0};
    int64_t gross{0};
    int64_t net{0};
    int64_t largest{0};
    int64_t max_gross{0};
    int64_t max_net{0};
    int64_t max_acct{0};
    int64_t gross_headroom{-1};
    int64_t net_headroom{-1};
    uint8_t breach{0};
    uint8_t halted{0};
};

// Folds the configured groups into a book. `qty_of(acct, name)` and
// `mark_of(name)` are the caller's readers; a group whose accounts hold nothing
// still reports its caps so the console can show an idle group instead of hiding
// it. Returns the number of group rows written.
template <typename QtyFn, typename MarkFn>
inline int group_fold(const MonitorConf& conf, const uint32_t* names, int name_n, QtyFn qty_of, MarkFn mark_of,
                      GroupRiskBook& book, GroupView* out, int cap, int64_t now_us) noexcept {
    if (!out || cap <= 0) return 0;
    book.clear(now_us);
    const int gn = conf.group_count() > static_cast<int>(GroupRiskBook::kGroups)
                       ? static_cast<int>(GroupRiskBook::kGroups)
                       : conf.group_count();
    for (int g = 0; g < gn; ++g) {
        const GroupSpec& spec = conf.group(g);
        GroupCaps caps{};
        caps.max_gross = spec.max_gross;
        caps.max_net = spec.max_net;
        caps.max_acct = spec.max_acct;
        (void)book.set_caps(static_cast<uint32_t>(g), caps);
        book.halt(static_cast<uint32_t>(g), spec.halt != 0);
        for (int a = 0; a < spec.n; ++a) {
            const uint32_t acct = spec.acct[a];
            for (int i = 0; i < name_n; ++i) {
                const int64_t qty = qty_of(acct, names[i]);
                if (qty == 0) continue;
                const int64_t mark = mark_of(names[i]);
                if (mark <= 0) continue;
                (void)book.add(static_cast<uint32_t>(g), acct < GroupRiskBook::kAccounts ? acct : 0, qty, mark);
            }
        }
    }
    book.evaluate(now_us);
    int n = 0;
    for (int g = 0; g < gn && n < cap; ++g) {
        const GroupSpec& spec = conf.group(g);
        const GroupRow& row = book.row(static_cast<uint32_t>(g));
        GroupView& v = out[n++];
        v = GroupView{};
        std::snprintf(v.name, sizeof v.name, "%s", spec.name);
        v.accounts = row.accounts;
        v.gross = row.gross;
        v.net = row.net;
        v.largest = row.largest;
        v.max_gross = spec.max_gross;
        v.max_net = spec.max_net;
        v.max_acct = spec.max_acct;
        v.gross_headroom = book.gross_headroom(static_cast<uint32_t>(g));
        v.net_headroom = book.net_headroom(static_cast<uint32_t>(g));
        v.breach = row.breach;
        v.halted = spec.halt;
    }
    return n;
}

inline const char* group_breach_name(uint8_t bits) noexcept {
    switch (bits) {
    case 0:
        return "ok";
    case kGroupGross:
        return "gross";
    case kGroupNet:
        return "net";
    case kGroupAcct:
        return "account";
    case kGroupHalted:
        return "halted";
    default:
        return "multiple";
    }
}

} // namespace pitlane
