// Monitoring configuration and roll-ups: site calendars, per-bucket bands, group
// books, and the per-bucket series. These drive the console's monitoring page, so
// the tests cover the decisions the page makes rather than the JSON around them.

#include "pitlane/ops/monitor_conf.hpp"
#include "pitlane/ops/monitor_rollup.hpp"
#include "pitlane/ops/acct_limits.hpp"
#include "pitlane/ops/blacklist_conf.hpp"
#include "pitlane/ops/data_conf.hpp"
#include "pitlane/ops/roles_conf.hpp"
#include "pitlane/ops/table_file.hpp"
#include "pitlane/ops/risk_axis.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>

#include <unistd.h>

namespace {

int fails = 0;

// A per-process path, so two ctest runs of this suite cannot share a scratch file.
void ci_path(char* out, int cap, const char* base) {
    std::snprintf(out, static_cast<std::size_t>(cap), "%s.%ld", base, static_cast<long>(::getpid()));
}

void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++fails;
}

// Weekday from an epoch day: 1970-01-01 was a Thursday (4), and a week later is
// the same weekday. The site calendar compares against this, so a wrong offset
// would silently shift every window by a day.
void check_weekday() {
    check(pitlane::weekday_from_epoch_day(0) == 4, "epoch day is Thursday");
    check(pitlane::weekday_from_epoch_day(1) == 5, "next day is Friday");
    check(pitlane::weekday_from_epoch_day(3) == 7, "day three is Sunday");
    check(pitlane::weekday_from_epoch_day(4) == 1, "day four is Monday");
    check(pitlane::weekday_from_epoch_day(7) == 4, "a week repeats");
    check(pitlane::weekday_from_epoch_day(-1) == 3, "a day before the epoch is Wednesday");
}

// A site's window: plain spans, a span that runs over midnight, and the no-window
// case that means "always on".
void check_site_window() {
    pitlane::SiteSpec s{};
    std::strcpy(s.id, "day");
    s.week_begin = 1;
    s.week_end = 5;
    s.begin_min = 9 * 60;
    s.end_min = 15 * 60;

    check(pitlane::site_in_week(s, 1) && pitlane::site_in_week(s, 5), "weekday span includes its ends");
    check(!pitlane::site_in_week(s, 6) && !pitlane::site_in_week(s, 7), "weekend excluded");
    check(pitlane::site_minutes_in(s, 9 * 60) == 0, "window begins inclusive");
    check(pitlane::site_minutes_in(s, 10 * 60) == 60, "minutes into the window");
    check(pitlane::site_minutes_in(s, 15 * 60) == -1, "window ends exclusive");
    check(pitlane::site_minutes_in(s, 8 * 60) == -1, "before the window");

    // A span that wraps Sunday: 6-2 is Saturday, Sunday, Monday, Tuesday.
    pitlane::SiteSpec w{};
    w.week_begin = 6;
    w.week_end = 2;
    check(pitlane::site_in_week(w, 6) && pitlane::site_in_week(w, 7) && pitlane::site_in_week(w, 1) &&
              pitlane::site_in_week(w, 2),
          "wrapping week span includes both ends");
    check(!pitlane::site_in_week(w, 3) && !pitlane::site_in_week(w, 5), "wrapping week span excludes the middle");

    // A night session that opens at 21:00 and closes at 02:30 the next morning.
    pitlane::SiteSpec n{};
    n.begin_min = 21 * 60;
    n.end_min = 2 * 60 + 30;
    check(pitlane::site_minutes_in(n, 21 * 60) == 0, "night window begins inclusive");
    check(pitlane::site_minutes_in(n, 23 * 60) == 120, "night window before midnight");
    check(pitlane::site_minutes_in(n, 1 * 60) == 240, "night window after midnight");
    check(pitlane::site_minutes_in(n, 2 * 60 + 29) == 329, "night window last minute");
    check(pitlane::site_minutes_in(n, 2 * 60 + 30) == -1, "night window closes");
    check(pitlane::site_minutes_in(n, 12 * 60) == -1, "midday is outside a night window");

    // begin == end states no window at all, which must read as always-inside
    // rather than as an empty span.
    pitlane::SiteSpec a{};
    check(!pitlane::site_has_window(a), "an empty span states no window");
    check(pitlane::site_minutes_in(a, 0) == 0 && pitlane::site_minutes_in(a, 1439) == 0,
          "no window is inside at every minute");
}

// The state the console colours, including the two cases that must not page:
// off-week and off-hours, and the freshness signal a pid check cannot see.
void check_site_state() {
    pitlane::SiteSpec s{};
    s.week_begin = 1;
    s.week_end = 5;
    s.begin_min = 9 * 60;
    s.end_min = 15 * 60;
    pitlane::SiteClock inside{};
    inside.weekday = 2;
    inside.minute = 10 * 60;
    pitlane::SiteClock before{};
    before.weekday = 2;
    before.minute = 8 * 60;
    pitlane::SiteClock weekend{};
    weekend.weekday = 6;
    weekend.minute = 10 * 60;
    pitlane::SiteClock open{};
    open.weekday = 2;
    open.minute = 9 * 60 + 1; // inside the starting band

    check(pitlane::site_state(s, inside, true, 0) == pitlane::SiteState::Up, "up inside the window");
    check(pitlane::site_state(s, weekend, true, 0) == pitlane::SiteState::OffWeek, "weekend is off-week");
    check(pitlane::site_state(s, before, true, 0) == pitlane::SiteState::OffHours, "before the window is off-hours");
    // Neither off-week nor off-hours pages: the desk is not meant to be up.
    check(!pitlane::site_state_alerting(pitlane::SiteState::OffWeek), "off-week does not alert");
    check(!pitlane::site_state_alerting(pitlane::SiteState::OffHours), "off-hours does not alert");
    check(pitlane::site_state_alerting(pitlane::SiteState::Stale), "stale alerts");
    check(pitlane::site_state_alerting(pitlane::SiteState::Warn), "warn alerts");

    // The opening minutes read `starting`, not `stale`: a process that has not
    // reported yet during its start sequence is expected, not broken.
    check(pitlane::site_state(s, open, false, 0) == pitlane::SiteState::Starting, "opening minutes read starting");
    check(pitlane::site_state(s, inside, false, 0) == pitlane::SiteState::Stale, "no fresh report is stale");
    check(pitlane::site_state(s, inside, true, 2) == pitlane::SiteState::Warn, "a down app is a warn");
    // A down app is reported even when the report is also stale, because a missing
    // process is the more actionable of the two.
    check(pitlane::site_state(s, inside, false, 1) == pitlane::SiteState::Warn, "down beats stale");

    s.enabled = 0;
    check(pitlane::site_state(s, inside, true, 0) == pitlane::SiteState::Disabled, "disabled wins over the clock");
    s.enabled = 1;
    // A site with no window has no start sequence, so a missing report is stale
    // from the first beat rather than "starting" forever.
    pitlane::SiteSpec always{};
    check(pitlane::site_state(always, inside, false, 0) == pitlane::SiteState::Stale, "no window never reads starting");
}

// The site roll-up: apps bound by `site=` count, a name the host never mentions is
// missing rather than stopped, and a disabled app is neither.
void check_site_tally() {
    pitlane::AppSpec apps[4]{};
    std::strcpy(apps[0].name, "engine");
    std::strcpy(apps[0].site, "paper");
    std::strcpy(apps[1].name, "td");
    std::strcpy(apps[1].site, "paper");
    std::strcpy(apps[2].name, "ghost");
    std::strcpy(apps[2].site, "paper");
    std::strcpy(apps[3].name, "off");
    std::strcpy(apps[3].site, "paper");
    apps[3].enabled = 0;

    pitlane::AppLive live[3]{};
    std::strcpy(live[0].name, "engine");
    live[0].running = 1;
    std::strcpy(live[1].name, "td");
    std::strcpy(live[2].name, "off");
    live[2].failed = 1;

    pitlane::SiteRow row{};
    std::strcpy(row.id, "paper");
    pitlane::SiteRow out{};
    pitlane::site_tally(apps, 4, row, live, 3, out);
    check(out.apps == 3, "disabled app is not expected");
    check(out.running == 1, "running app counted");
    check(out.missing == 1, "unmentioned app is missing");
    check(out.down == 2, "stopped and missing are both down");
    check(std::strcmp(out.id, "paper") == 0, "tally keeps the row identity");

    pitlane::SiteRow none{};
    pitlane::site_tally(apps, 4, row, nullptr, 0, none);
    check(none.running == 0 && none.down == 0 && none.missing == 0, "unknown host counts nothing");
}

// Reading, writing, and re-reading the configuration. A file the console wrote
// must load back to the same rows, or an edit would silently change meaning on
// restart.
void check_monitor_conf_file() {
    char path[96];
    std::snprintf(path, sizeof path, "ops_monitor_ci.conf.%ld", static_cast<long>(::getpid()));
    std::FILE* f = std::fopen(path, "w");
    if (f) {
        std::fprintf(f, "# comment\n");
        std::fprintf(f, "site = paper Paper-Center week=1-7\n");
        std::fprintf(f, "site = night Night week=1-5 window=2100-0230 machine=h2\n");
        std::fprintf(f, "site = off Disabled week=1-7 enabled=0\n");
        std::fprintf(f, "limit = account default count_cancel_ratio_ppm 600000 800000\n");
        std::fprintf(f, "limit = account acct=1 count_cancel_ratio_ppm 300000 500000\n");
        std::fprintf(f, "limit = default default order_cnt_1m 0 0\n");
        std::fprintf(f, "group = desk 1,2 max_gross=500000000 max_net=200000000 max_acct=300000000\n");
        std::fprintf(f, "group = solo 3 halt=1\n");
        std::fprintf(f, "unknown = ignored\n");
        std::fclose(f);
    }

    pitlane::MonitorConf conf;
    check(conf.load(path) > 0, "monitor conf loads");
    check(conf.site_count() == 3, "three sites");
    check(conf.limit_count() == 3, "three limits");
    check(conf.group_count() == 2, "two groups");

    const pitlane::SiteSpec& night = conf.site(1);
    check(std::strcmp(night.id, "night") == 0, "site id round-trips");
    check(night.begin_min == 21 * 60 && night.end_min == 2 * 60 + 30, "night window parses over midnight");
    check(std::strcmp(night.machine, "h2") == 0, "machine parses");
    check(conf.site(2).enabled == 0, "enabled=0 parses");
    check(conf.site(0).week_begin == 1 && conf.site(0).week_end == 7, "week parses");

    int64_t warn = -1, crit = -1;
    check(conf.resolve("account", "acct=1", "count_cancel_ratio", warn, crit), "exact bucket resolves");
    check(warn == 300000 && crit == 500000, "exact bucket bands");
    check(conf.resolve("account", "acct=9", "count_cancel_ratio", warn, crit), "bucket fallback resolves");
    check(warn == 600000 && crit == 800000, "bucket fallback bands");
    // A row keyed on the axis with the bucket named `default` is the fallback for
    // every bucket of that axis.
    check(conf.resolve("account", "acct=2", "count_cancel_ratio", warn, crit), "axis-wide row resolves");
    check(warn == 600000 && crit == 800000, "axis-wide bands");
    // A row under `default` applies to any axis.
    check(conf.resolve("strategy", "strat=7", "order_cnt_1m", warn, crit), "global row resolves");
    check(warn == 0 && crit == 0, "a zero band is an explicit off, not a gap");
    // Nothing in the file names this indicator, so the caller's fallback stands.
    warn = 11;
    crit = 22;
    check(!conf.resolve("account", "acct=1", "position_qty", warn, crit), "unstated indicator falls through");
    check(warn == 11 && crit == 22, "fallback is untouched");

    // `_ppm` is a unit suffix, not part of the identity: the board names the row
    // `count_cancel_ratio` and an operator writes `count_cancel_ratio_ppm`.
    check(conf.resolve("account", "acct=1", "count_cancel_ratio_ppm", warn, crit), "ppm suffix matches");
    check(warn == 300000, "ppm suffix reads the same row");

    check(conf.group_of(1) == 0, "account one is in the first group");
    check(conf.group_of(2) == 0, "account two is in the first group");
    check(conf.group_of(3) == 1, "account three is in the second group");
    check(conf.group_of(4) == -1, "an ungrouped account answers -1");
    check(conf.group(1).halt == 1, "group halt parses");
    check(conf.find_site("night") == 1, "find by id");
    check(conf.find_site("nope") == -1, "unknown id");

    // Upsert replaces by id instead of appending a duplicate, and the file has to
    // carry the change for a restart to see it.
    pitlane::SiteSpec edit{};
    std::strcpy(edit.id, "night");
    std::strcpy(edit.name, "Night-2");
    edit.week_begin = 2;
    edit.week_end = 6;
    edit.begin_min = 20 * 60;
    edit.end_min = 23 * 60;
    check(conf.upsert_site(edit), "upsert replaces");
    check(conf.site_count() == 3, "upsert does not duplicate");
    check(std::strcmp(conf.site(1).name, "Night-2") == 0, "upsert keeps the slot");

    check(conf.set_limit("account", "acct=1", "count_cancel_ratio_ppm", 1, 2), "limit upsert");
    check(conf.limit_count() == 3, "limit upsert does not duplicate");
    check(conf.save(path) > 0, "monitor conf saves");

    pitlane::MonitorConf again;
    check(again.load(path) > 0, "saved file reloads");
    check(again.site_count() == 3 && again.limit_count() == 3 && again.group_count() == 2,
          "saved file keeps every row");
    check(std::strcmp(again.site(1).name, "Night-2") == 0, "saved site edit survives");
    check(again.site(1).begin_min == 20 * 60, "saved window survives");
    check(again.resolve("account", "acct=1", "count_cancel_ratio_ppm", warn, crit) && warn == 1 && crit == 2,
          "saved limit survives");
    check(again.group(0).n == 2 && again.group(0).max_gross == 500000000, "saved group survives");

    // Remove paths shift the table down rather than leaving a hole.
    check(again.remove_site("night"), "remove site");
    check(again.site_count() == 2 && again.find_site("night") < 0, "removed site is gone");
    check(again.remove_group("solo"), "remove group");
    check(again.group_count() == 1, "removed group is gone");
    check(again.remove_limit("account", "acct=1", "count_cancel_ratio"), "remove limit");
    check(again.limit_count() == 2, "removed limit is gone");
    check(!again.remove_site("night"), "removing twice fails");

    // A missing file is not an error: the console runs with the compiled defaults.
    pitlane::MonitorConf empty;
    check(empty.load("/nonexistent/monitor.conf") == -1, "missing file returns -1");
    check(empty.site_count() == 0 && empty.limit_count() == 0, "missing file leaves the table empty");

    ::unlink(path);
}

// The process inventory writes back in the shape it reads, and an app row can name
// its site.
void check_apps_roundtrip() {
    char path[96];
    std::snprintf(path, sizeof path, "ops_apps_ci2.conf.%ld", static_cast<long>(::getpid()));
    pitlane::AppSpec apps[8]{};
    std::strcpy(apps[0].name, "engine");
    std::strcpy(apps[0].role, "engine");
    std::strcpy(apps[0].site, "paper");
    std::strcpy(apps[0].path, "./run");
    apps[0].order = 1;
    std::strcpy(apps[1].name, "strat");
    std::strcpy(apps[1].role, "strat");
    std::strcpy(apps[1].site, "paper");
    std::strcpy(apps[1].depends, "engine");
    apps[1].order = 2;
    apps[1].python = 1;
    apps[1].begin_min = 9 * 60;
    apps[1].end_min = 15 * 60;
    std::strcpy(apps[2].name, "live");
    std::strcpy(apps[2].role, "td");
    apps[2].enabled = 0;

    check(pitlane::save_apps(path, apps, 3) > 0, "apps save");
    pitlane::AppSpec back[8]{};
    const int n = pitlane::load_apps(path, back, 8);
    check(n == 3, "apps reload count");
    // The loader preserves file order and `sort_apps` orders by start sequence, so
    // the assertions look rows up by name instead of by index.
    const auto find = [&back](int count, const char* name) -> const pitlane::AppSpec* {
        for (int i = 0; i < count; ++i)
            if (std::strcmp(back[i].name, name) == 0) return &back[i];
        return nullptr;
    };
    const pitlane::AppSpec* engine_row = find(n, "engine");
    const pitlane::AppSpec* strat_row = find(n, "strat");
    const pitlane::AppSpec* live_row = find(n, "live");
    check(engine_row && strat_row && live_row, "every app round-trips by name");
    if (engine_row) {
        check(std::strcmp(engine_row->site, "paper") == 0, "site round-trips");
        check(std::strcmp(engine_row->path, "./run") == 0, "path round-trips");
        check(engine_row->order == 1, "order round-trips");
    }
    if (strat_row) {
        check(strat_row->python == 1, "python flag round-trips");
        check(strat_row->begin_min == 540 && strat_row->end_min == 900, "window round-trips");
        check(std::strcmp(strat_row->depends, "engine") == 0, "depends round-trips");
    }
    check(live_row && live_row->enabled == 0, "disabled flag round-trips");

    // Upsert replaces a row by name and appends a new one; remove shifts the rest.
    pitlane::AppSpec edit = apps[0];
    std::strcpy(edit.role, "md");
    const int n2 = pitlane::upsert_app(apps, 3, 8, edit);
    check(n2 == 3, "app upsert replaces in place");
    check(std::strcmp(apps[0].role, "md") == 0, "app upsert keeps the slot");
    pitlane::AppSpec add{};
    std::strcpy(add.name, "extra");
    std::strcpy(add.role, "td");
    check(pitlane::upsert_app(apps, n2, 8, add) == 4, "app upsert appends");
    check(pitlane::remove_app(apps, 4, "strat") == 3, "app remove shifts");
    // The table now holds engine, live and extra. A fourth distinct name cannot fit.
    pitlane::AppSpec overflow{};
    std::strcpy(overflow.name, "overflow");
    std::strcpy(overflow.role, "td");
    check(pitlane::upsert_app(apps, 3, 3, overflow) == -1, "full table refuses an append");

    ::unlink(path);
}

// The per-bucket series: ring order, the `since` window, and the CSV round trip
// an operator uses to review a session later.
void check_bucket_history() {
    pitlane::BucketHistory h;
    pitlane::IndicatorRow r{};
    pitlane::indicator_set(r, "count_cancel_ratio", "acct=1", pitlane::IndicatorGroup::Risk,
                           pitlane::RiskAxis::Account, pitlane::IndicatorMode::Below, 100, 80, 90);
    check(h.add(r, 1000), "history accepts a bucketed row");
    r.current = 95;
    r.level = 2;
    check(h.add(r, 2000), "history appends");
    check(h.count() == 1, "one slot per bucket and indicator");

    // A host row has no bucket key, so it is not a per-bucket series.
    pitlane::IndicatorRow host{};
    pitlane::indicator_set(host, "cpu_ppm", "", pitlane::IndicatorGroup::Host, pitlane::RiskAxis::Product,
                           pitlane::IndicatorMode::Below, 500, 800, 900);
    check(!h.add(host, 3000), "a row without a bucket key is skipped");
    check(h.count() == 1, "skipped row adds no slot");

    pitlane::HistorySample out[8]{};
    check(h.samples(pitlane::RiskAxis::Account, "acct=1", "count_cancel_ratio", 0, out, 8) == 2, "two samples");
    check(out[0].stamp_us == 1000 && out[0].current == 100, "oldest first");
    check(out[1].current == 95 && out[1].level == 2, "newest last");
    check(h.samples(pitlane::RiskAxis::Account, "acct=1", "count_cancel_ratio", 1500, out, 8) == 1,
          "since trims the window");
    check(h.samples(pitlane::RiskAxis::Account, "acct=2", "count_cancel_ratio", 0, out, 8) == 0,
          "a different bucket is a different slot");

    // The ring wraps: with more samples than capacity, the oldest falls off and the
    // read still comes back oldest-first.
    pitlane::BucketHistory ring;
    for (int i = 0; i < pitlane::kHistorySamples + 5; ++i) {
        pitlane::IndicatorRow row{};
        pitlane::indicator_set(row, "order_cnt_1m", "acct=1", pitlane::IndicatorGroup::Risk,
                               pitlane::RiskAxis::Account, pitlane::IndicatorMode::Below, i, 0, 0);
        check(ring.add(row, i * 1000), "ring accepts every sample");
    }
    pitlane::HistorySample got[pitlane::kHistorySamples]{};
    const int n = ring.samples(pitlane::RiskAxis::Account, "acct=1", "order_cnt_1m", 0, got,
                               pitlane::kHistorySamples);
    check(n == pitlane::kHistorySamples, "ring holds exactly its capacity");
    check(got[0].current == 5, "the oldest samples fell off");
    check(got[n - 1].current == pitlane::kHistorySamples + 4, "the newest sample is last");

    // CSV: what export wrote, import reads back for one bucket.
    char path[96];
    std::snprintf(path, sizeof path, "ops_history_ci.%ld", static_cast<long>(::getpid()));
    ::unlink(path);
    const int written = h.export_csv(path);
    check(written == 2, "export writes one line per sample");
    check(h.export_csv(path) > 0, "a second export appends");
    pitlane::HistorySample back[8]{};
    char buckets[8][pitlane::kIndicatorKeyLen]{};
    char names[8][pitlane::kIndicatorNameLen]{};
    const int read = h.import_csv(path, "account", "acct=1", 0, 0, back, buckets, names, 8);
    check(read == 4, "import reads both exports");
    check(back[0].current == 100, "import keeps the first row");
    check(std::strcmp(names[0], "count_cancel_ratio") == 0, "import keeps the indicator name");
    check(std::strcmp(buckets[0], "acct=1") == 0, "import keeps the bucket");
    check(h.import_csv(path, "account", "acct=2", 0, 0, back, buckets, names, 8) == 0,
          "import filters by bucket");
    check(h.import_csv(path, "account", "acct=1", 2500, 0, back, buckets, names, 8) == 0,
          "import filters by stamp");
    ::unlink(path);
}

// The group book folded from a caller's quantity and mark readers, plus the
// headroom a row shows.
void check_group_fold() {
    pitlane::MonitorConf conf;
    char path[96];
    std::snprintf(path, sizeof path, "ops_group_ci.%ld", static_cast<long>(::getpid()));
    std::FILE* f = std::fopen(path, "w");
    if (f) {
        std::fprintf(f, "group = desk 1,2 max_gross=1000 max_net=400 max_acct=400\n");
        std::fprintf(f, "group = idle 3 max_gross=5000\n");
        std::fclose(f);
    }
    check(conf.load(path) >= 0, "group conf loads");

    const uint32_t names[2] = {10, 11};
    // Account 1 holds +5 of name 10, account 2 holds -2 of the same name; account 3
    // holds nothing, so the second group reports an empty book.
    const auto qty_of = [](uint32_t acct, uint32_t name) -> int64_t {
        if (name != 10) return 0;
        if (acct == 1) return 5;
        if (acct == 2) return -2;
        return 0;
    };
    const auto mark_of = [](uint32_t) -> int64_t { return 100; };

    pitlane::GroupRiskBook book{};
    pitlane::GroupView view[pitlane::kMaxGroups]{};
    const int n = pitlane::group_fold(conf, names, 2, qty_of, mark_of, book, view, pitlane::kMaxGroups, 1000);
    check(n == 2, "one row per configured group");
    check(std::strcmp(view[0].name, "desk") == 0, "group name");
    check(view[0].gross == 700 && view[0].net == 300, "group gross and net");
    check(view[0].largest == 500, "largest single account line");
    check(view[0].breach != 0, "the 500 line breaches the 400 account cap");
    check(view[0].gross_headroom == 300, "gross headroom");
    check(view[0].net_headroom == 100, "net headroom");
    check(view[1].accounts == 0 && view[1].gross == 0, "an idle group reports an empty book");
    check(view[1].max_gross == 5000, "an idle group still shows its cap");
    check(view[1].breach == 0, "an idle group is not breached");

    // Marks of zero contribute nothing: an unpriced book must not read as a breach.
    const auto no_mark = [](uint32_t) -> int64_t { return 0; };
    const int z = pitlane::group_fold(conf, names, 2, qty_of, no_mark, book, view, pitlane::kMaxGroups, 2000);
    check(z == 2 && view[0].gross == 0 && view[0].breach == 0, "an unpriced book reads zero");
    ::unlink(path);
}

// An app's own window decides whether a missing process is a fault. A day-only
// strategy at 03:00 is off-hours, not broken; the same strategy at 10:00 is.
void check_app_window() {
    pitlane::AppSpec a{};
    std::strcpy(a.name, "strat");
    a.begin_min = 9 * 60;
    a.end_min = 15 * 60;

    check(pitlane::app_in_window(a, 10 * 60), "inside the app window");
    check(!pitlane::app_in_window(a, 3 * 60), "before the app window");
    check(!pitlane::app_in_window(a, 15 * 60), "app window ends exclusive");

    // No window means around the clock.
    pitlane::AppSpec always{};
    std::strcpy(always.name, "engine");
    check(pitlane::app_in_window(always, 0) && pitlane::app_in_window(always, 1439),
          "no window is always inside");

    // A window that runs over midnight.
    pitlane::AppSpec night{};
    std::strcpy(night.name, "night");
    night.begin_min = 21 * 60;
    night.end_min = 2 * 60;
    check(pitlane::app_in_window(night, 23 * 60), "night window before midnight");
    check(pitlane::app_in_window(night, 1 * 60), "night window after midnight");
    check(!pitlane::app_in_window(night, 12 * 60), "midday is outside");

    pitlane::AppLive live[1]{};
    std::strcpy(live[0].name, "other");
    pitlane::SiteClock morning{};
    morning.minute = 3 * 60;
    pitlane::SiteClock midday{};
    midday.minute = 10 * 60;
    pitlane::AppHealth h{};
    // Outside its window a missing app reads off-hours, so the site does not page.
    check(std::strcmp(pitlane::app_row_state(a, live, 1, morning, &h), "off-hours") == 0,
          "a missing app outside its window reads off-hours");
    check(h == pitlane::AppHealth::Missing, "the raw health is still missing");
    check(std::strcmp(pitlane::app_row_state(a, live, 1, midday), "missing") == 0,
          "a missing app inside its window reads missing");
    // A running app reads running whether or not its window is open: it is up, and
    // the page should say so rather than hiding it.
    pitlane::AppLive running[1]{};
    std::strcpy(running[0].name, "strat");
    running[0].running = 1;
    check(std::strcmp(pitlane::app_row_state(a, running, 1, morning), "running") == 0, "running wins");
    // A disabled app reads disabled regardless of the clock.
    pitlane::AppSpec off = a;
    off.enabled = 0;
    check(std::strcmp(pitlane::app_row_state(off, live, 1, midday), "disabled") == 0, "disabled wins");

    // A site with a day-only strategy does not count it as down at night.
    pitlane::AppSpec apps[2] = {always, a};
    pitlane::AppLive up[2]{};
    std::strcpy(up[0].name, "engine");
    up[0].running = 1;
    std::strcpy(up[1].name, "strat");
    pitlane::SiteRow row{};
    pitlane::SiteRow tally{};
    pitlane::site_tally(apps, 2, row, up, 2, tally, morning);
    check(tally.apps == 2, "both apps are bound to the site");
    check(tally.expected == 1, "only the always-on app is expected at 03:00");
    check(tally.down == 0, "a day-only strategy missing at night is not down");
    pitlane::site_tally(apps, 2, row, up, 2, tally, midday);
    check(tally.expected == 2, "both apps are expected at 10:00");
    // The live set names `strat` with neither running nor failed set, so it is a
    // known-but-stopped process rather than a name the host never mentions.
    check(tally.down == 1 && tally.missing == 0, "the stopped strategy is down during its window");
}

// The multi-axis fold: a bucket is a row per indicator, and every axis the board
// carries sorts together so a page can walk one axis at a time.
void check_multi_axis_fold() {
    pitlane::RiskBucketIn buckets[3]{};
    buckets[0].axis = pitlane::RiskAxis::Account;
    std::snprintf(buckets[0].key, sizeof buckets[0].key, "acct=1");
    buckets[0].place_cnt = 10;
    buckets[0].cancel_cnt = 4;
    buckets[1].axis = pitlane::RiskAxis::Product;
    std::snprintf(buckets[1].key, sizeof buckets[1].key, "prod=future");
    buckets[1].position_qty = 7;
    buckets[1].order_notional = 700000;
    buckets[2].axis = pitlane::RiskAxis::AccountStrategy;
    std::snprintf(buckets[2].key, sizeof buckets[2].key, "acct=1;strat=mm");

    int64_t warn[pitlane::kRiskIndicatorCount]{};
    int64_t crit[pitlane::kRiskIndicatorCount]{};
    crit[2] = 500000; // count_cancel_ratio ceiling
    pitlane::IndicatorRow rows[64]{};
    int rn = 0;
    for (int i = 0; i < 3; ++i)
        rn += pitlane::risk_fold_bucket_bands(buckets[i], warn, crit, rows + rn, 64 - rn);
    check(rn == 3 * pitlane::kRiskIndicatorCount, "every bucket folds every indicator");

    pitlane::risk_sort(rows, rn);
    // Axes sort in enum order: product, account, strategy, product&strategy,
    // account&strategy, account&market.
    check(static_cast<int>(rows[0].axis) == static_cast<int>(pitlane::RiskAxis::Product),
          "product sorts first");
    bool saw_ratio = false;
    bool saw_account_strategy = false;
    for (int i = 0; i < rn; ++i) {
        if (std::strcmp(rows[i].name, "count_cancel_ratio") == 0 && std::strcmp(rows[i].key, "acct=1") == 0) {
            // 4 cancels over 10 places is 400000 ppm, under the 500000 ceiling.
            saw_ratio = rows[i].current == 400000 && rows[i].level == 0 && rows[i].critical == 500000;
        }
        if (rows[i].axis == pitlane::RiskAxis::AccountStrategy) {
            saw_account_strategy = std::strcmp(rows[i].key, "acct=1;strat=mm") == 0;
        }
    }
    check(saw_ratio, "the ppm ratio row carries the stated ceiling");
    check(saw_account_strategy, "the account&strategy axis is published");

    // A ceiling that the same counters exceed reads critical, which is what makes a
    // configured band different from the compiled default.
    crit[2] = 300000;
    rn = 0;
    for (int i = 0; i < 3; ++i) rn += pitlane::risk_fold_bucket_bands(buckets[i], warn, crit, rows + rn, 64 - rn);
    int worst = 0;
    for (int i = 0; i < rn; ++i)
        if (rows[i].level > worst) worst = rows[i].level;
    check(worst == 2, "a tighter ceiling trips critical");
}

// Per-account pre-trade limits: the file round trip, and that the guard actually
// applies one account's set to that account only. A rule that is stated but never
// enforced is worse than no rule, because the console would show a ceiling the
// order path ignores.
void check_acct_limits() {
    const char* path = "/tmp/pitlane_acct_limits_check.conf";
    std::remove(path);
    std::FILE* f = std::fopen(path, "w");
    check(f != nullptr, "acct limits file open");
    if (f) {
        std::fprintf(f, "# comment\n");
        std::fprintf(f, "acct = 1 max_notional=500000,700000 max_orders_1s=3 max_cancel_ratio_ppm=200000\n");
        std::fprintf(f, "acct = 2 max_orders_10s=9 self_trade=1\n");
        std::fprintf(f, "acct = 2 max_orders_10s=1\n");        // duplicate row is dropped
        std::fprintf(f, "acct = bad\n");                        // malformed row is skipped
        std::fclose(f);
    }
    pitlane::AcctLimitRow rows[pitlane::kAcctLimitRows]{};
    int n = pitlane::acct_limits_load(path, rows, pitlane::kAcctLimitRows);
    check(n == 2, "two well-formed rows load");
    check(rows[0].acct == 1 && rows[0].lim.max_notional[0] == 500000 && rows[0].lim.max_notional[1] == 700000,
          "notional list parses");
    check(rows[0].lim.max_orders_1s == 3, "rate parses");
    check(rows[1].acct == 2 && rows[1].lim.self_trade_block == 1, "self-trade flag parses");
    check(rows[1].lim.cancel_amount_window_s == 10, "window defaults to ten seconds");

    // The guard: account 1 is bounded, account 2 is not, and the global set still
    // applies to an account with no row.
    pitlane::PreTradeGuard g;
    pitlane::PreLimits global{};
    global.max_orders_1s = 50;
    g.set_limits(global);
    check(g.set_acct_limits(1, rows[0].lim), "account one limit stored");
    check(g.set_acct_limits(2, rows[1].lim), "account two limit stored");
    check(g.acct_limits(1) != nullptr, "lookup finds account one");
    check(g.acct_limits(3) == nullptr, "an account with no row has none");
    check(g.effective(3).max_orders_1s == 50, "no row falls back to the global set");

    auto req = [](uint32_t acct, int64_t px) {
        pitlane::PreReq r{};
        r.acct = acct;
        r.name = 1;
        r.market = 0;
        r.cls = 0;
        r.side = 1;
        r.is_open = 1;
        r.rest = 0;
        r.px = px;
        r.qty = 1;
        r.now_us = 1000;
        return r;
    };
    // Account 1 has a 500000 notional cap in the default slot; account 3 keeps the
    // global set, which has no notional cap at all.
    check(g.check(req(1, 600000)) == pitlane::PreCode::Notional, "account one notional cap applies");
    check(g.check(req(3, 600000)) == pitlane::PreCode::Ok, "an unbounded account passes the same order");
    check(g.check(req(2, 600000)) == pitlane::PreCode::Ok, "account two has no notional cap");

    // The rate rule counts per account: filling account 1's window must not stop
    // account 2 from trading.
    for (int i = 0; i < 3; ++i) (void)g.flow().on_order(1, 0, 1000, 1000);
    check(g.check(req(1, 1000)) == pitlane::PreCode::AcctFlow1s, "account one rate trips");
    check(g.check(req(2, 1000)) == pitlane::PreCode::Ok, "account two is unaffected");

    // Removal restores the global behaviour for that account.
    check(g.clear_acct_limits(1), "account one limit cleared");
    check(g.acct_limits(1) == nullptr, "cleared row is gone");
    check(g.check(req(1, 600000)) == pitlane::PreCode::Ok, "cleared account uses the global set");

    // Saving what was loaded round-trips, and a duplicate upsert replaces in place.
    check(pitlane::acct_limits_save(path, rows, n) > 0, "acct limits save");
    pitlane::AcctLimitRow back[pitlane::kAcctLimitRows]{};
    const int m = pitlane::acct_limits_load(path, back, pitlane::kAcctLimitRows);
    check(m == 2 && back[0].acct == 1 && back[0].lim.max_orders_1s == 3, "saved rows reload");
    pitlane::AcctLimitRow edit = rows[0];
    edit.lim.max_orders_1s = 7;
    check(pitlane::acct_limits_upsert(rows, n, pitlane::kAcctLimitRows, edit), "upsert replaces");
    check(n == 2 && rows[0].lim.max_orders_1s == 7, "upsert kept the row count and the slot");
    check(pitlane::acct_limits_remove(rows, n, 2), "remove drops a row");
    check(n == 1 && rows[0].acct == 1, "remove shifted the rest");
    check(!pitlane::acct_limits_remove(rows, n, 2), "removing twice fails");

    std::remove(path);
}

// The reference tables: each round-trips through its file, and each enforces the
// identity it claims. A table that saves but reloads differently would let an edit in
// the console quietly mean something else after a restart.
void check_data_tables() {
    char path[96];

    // products: the second positional token is the short name, and `name=` wins.
    ci_path(path, sizeof path, "ops_products_ci.conf");
    std::remove(path);
    {
        pitlane::ProductTable t;
        pitlane::ProductRow r{};
        pitlane::tbl_set(r.code, sizeof r.code, "p1");
        pitlane::tbl_set(r.name, sizeof r.name, "Alpha");
        pitlane::tbl_set(r.klass, sizeof r.klass, "prop");
        pitlane::tbl_set(r.ccy, sizeof r.ccy, "CNY");
        check(t.upsert(r), "product upsert");
        check(t.save(path) > 0, "product save");
    }
    {
        pitlane::ProductTable t;
        check(t.load(path) == 1, "product reload");
        check(std::strcmp(t.at(0).code, "p1") == 0 && std::strcmp(t.at(0).name, "Alpha") == 0,
              "product fields survive");
        check(std::strcmp(t.at(0).klass, "prop") == 0, "product class survives");
        check(t.find("p1") == 0 && t.find("nope") < 0, "product identity");
        // Upsert by code replaces instead of appending.
        pitlane::ProductRow e = t.at(0);
        pitlane::tbl_set(e.name, sizeof e.name, "Alpha2");
        check(t.upsert(e) && t.count() == 1, "product upsert keeps the row count");
        check(std::strcmp(t.at(0).name, "Alpha2") == 0, "product upsert replaced");
        check(t.remove("p1") && t.count() == 0, "product remove");
        check(!t.remove("p1"), "product remove twice fails");
    }
    std::remove(path);

    // traders: id is the identity and a missing name falls back to it.
    ci_path(path, sizeof path, "ops_traders_ci.conf");
    std::remove(path);
    {
        pitlane::TraderTable t;
        pitlane::TraderRow r{};
        pitlane::tbl_set(r.id, sizeof r.id, "t1");
        pitlane::tbl_set(r.name, sizeof r.name, "Alice");
        pitlane::tbl_set(r.group, sizeof r.group, "desk-a");
        check(t.upsert(r) && t.save(path) > 0, "trader save");
    }
    {
        pitlane::TraderTable t;
        check(t.load(path) == 1, "trader reload");
        check(std::strcmp(t.at(0).id, "t1") == 0 && std::strcmp(t.at(0).name, "Alice") == 0, "trader fields");
        check(std::strcmp(t.at(0).group, "desk-a") == 0, "trader group");
        check(t.find("t1") == 0, "trader identity");
    }
    std::remove(path);

    // rates: one row serves both directions, and the reverse is the reciprocal.
    ci_path(path, sizeof path, "ops_rates_ci.conf");
    std::remove(path);
    {
        pitlane::RateTable t;
        pitlane::RateRow r{};
        pitlane::tbl_set(r.from, sizeof r.from, "HKD");
        pitlane::tbl_set(r.to, sizeof r.to, "CNY");
        r.ppm = 920000;
        check(t.upsert(r), "rate upsert");
        check(t.rate("HKD", "CNY") == 920000, "rate forward");
        check(t.rate("CNY", "HKD") == 1000000000000ll / 920000, "rate reverse is the reciprocal");
        check(t.rate("HKD", "HKD") == 1000000, "same currency is par");
        check(t.rate("HKD", "USD") == 0, "an unpriced pair is zero");
        check(t.save(path) > 0, "rate save");
    }
    {
        pitlane::RateTable t;
        check(t.load(path) == 1 && t.rate("HKD", "CNY") == 920000, "rate reload");
        check(t.remove("HKD", "CNY") && t.count() == 0, "rate remove");
        // A zero or negative rate is refused rather than stored as a broken row.
        pitlane::RateRow bad{};
        pitlane::tbl_set(bad.from, sizeof bad.from, "HKD");
        pitlane::tbl_set(bad.to, sizeof bad.to, "CNY");
        bad.ppm = 0;
        check(!t.upsert(bad), "a zero rate is refused");
    }
    std::remove(path);

    // indicators: an unknown code keeps its raw name instead of vanishing.
    ci_path(path, sizeof path, "ops_indicators_ci.conf");
    std::remove(path);
    {
        pitlane::IndicatorTable t;
        pitlane::IndicatorMeta r{};
        pitlane::tbl_set(r.code, sizeof r.code, "cpu_ppm");
        pitlane::tbl_set(r.label, sizeof r.label, "CPU");
        pitlane::tbl_set(r.unit, sizeof r.unit, "ppm");
        check(t.upsert(r) && t.save(path) > 0, "indicator save");
    }
    {
        pitlane::IndicatorTable t;
        check(t.load(path) == 1, "indicator reload");
        check(std::strcmp(t.label_of("cpu_ppm"), "CPU") == 0, "indicator label");
        check(std::strcmp(t.label_of("unknown_x"), "unknown_x") == 0, "an unmapped code shows itself");
        check(t.at(0).higher_worse == 1, "higher_worse defaults on");
        // A label may be a phrase: it runs to the first option token, not to the
        // first space, so `Cancel ratio` is not truncated to `Cancel`.
        char phr[96];
        ci_path(phr, sizeof phr, "ops_ind_phrase_ci.conf");
        std::FILE* pf = std::fopen(phr, "w");
        if (pf) {
            std::fprintf(pf, "indicator = a Cancel ratio unit=ppm\n");
            std::fprintf(pf, "indicator = b Heartbeat age unit=us higher_worse=1\n");
            std::fclose(pf);
        }
        pitlane::IndicatorTable p2;
        check(p2.load(phr) == 2, "phrase labels load");
        check(std::strcmp(p2.label_of("a"), "Cancel ratio") == 0, "a multi-word label survives");
        check(std::strcmp(p2.at(0).unit, "ppm") == 0, "the option after a phrase still parses");
        check(std::strcmp(p2.label_of("b"), "Heartbeat age") == 0, "a phrase before two options survives");
        check(p2.at(1).higher_worse == 1, "flags after a phrase parse");
        std::remove(phr);
    }
    std::remove(path);

    // roles: permission names round-trip, and the built-in ladder seeds correctly.
    ci_path(path, sizeof path, "ops_roles_ci.conf");
    std::remove(path);
    {
        pitlane::RoleTable t;
        pitlane::role_seed_builtin(t);
        check(t.count() == pitlane::kRoleCount, "builtin roles seeded");
        check(t.perms_of("viewer") == pitlane::ops_role_perms(pitlane::kRoleViewer), "viewer perms");
        check(t.perms_of("admin") == 0xffffffffu, "admin holds every bit");
        check(t.save(path) > 0, "role save");
    }
    {
        pitlane::RoleTable t;
        check(t.load(path) == pitlane::kRoleCount, "role reload");
        check(t.perms_of("trader") == pitlane::ops_role_perms(pitlane::kRoleTrader), "trader perms survive");
        // A name list parses to the same mask the compiled ladder expresses.
        pitlane::RoleRow r{};
        pitlane::tbl_set(r.id, sizeof r.id, "auditor");
        r.perms = pitlane::perm_parse("market,risk_view,ops_view,audit");
        check(t.upsert(r), "role upsert");
        check(t.perms_of("auditor") == (pitlane::kPermMarket | pitlane::kPermRiskView | pitlane::kPermOpsView |
                                        pitlane::kPermAudit),
              "named permissions parse");
        char back[160]{};
        pitlane::perm_write(t.perms_of("auditor"), back, sizeof back);
        check(pitlane::perm_parse(back) == t.perms_of("auditor"), "permission names round-trip");
        check(pitlane::perm_parse("all") == 0xffffffffu, "all parses");
        check(pitlane::perm_parse("none") == 0, "none parses");
    }
    std::remove(path);

    // app version log: a replayed serial number updates instead of appending.
    ci_path(path, sizeof path, "ops_applog_ci.conf");
    std::remove(path);
    {
        pitlane::AppUpdateLog log;
        pitlane::AppUpdateRow r{};
        pitlane::tbl_set(r.sn, sizeof r.sn, "sn-1");
        pitlane::tbl_set(r.app, sizeof r.app, "engine");
        pitlane::tbl_set(r.from_version, sizeof r.from_version, "1.0.0");
        pitlane::tbl_set(r.to_version, sizeof r.to_version, "1.1.0");
        check(log.add(r), "app log add");
        check(log.add(r) && log.count() == 1, "a replayed serial does not append");
        pitlane::AppUpdateRow r2{};
        pitlane::tbl_set(r2.sn, sizeof r2.sn, "sn-2");
        pitlane::tbl_set(r2.app, sizeof r2.app, "td");
        check(log.add(r2) && log.count() == 2, "a second serial appends");
        check(std::strcmp(log.at(0).sn, "sn-2") == 0, "the newest row is first");
        check(log.save(path) > 0, "app log save");
    }
    {
        pitlane::AppUpdateLog log;
        check(log.load(path) == 2, "app log reload");
        check(std::strcmp(log.at(0).app, "td") == 0, "app log keeps newest first across a reload");
        const int at = log.find("sn-1");
        check(at >= 0 && std::strcmp(log.at(at).app, "engine") == 0, "app log finds by serial");
    }
    std::remove(path);

    // blacklist: two flags per instrument, and clearing both drops the row. The
    // important part is that `apply` fills the guard's sets, because that is what
    // makes the file an actual refusal rather than a list on a page.
    ci_path(path, sizeof path, "ops_blacklist_ci.conf");
    std::remove(path);
    {
        pitlane::BlacklistTable t;
        check(t.set(12, true, false, "suspended"), "blacklist set open");
        check(t.set(34, false, true, nullptr), "blacklist set close");
        check(t.set(12, true, true, "both"), "blacklist adds close to an existing row");
        check(t.count() == 2, "blacklist row count");
        check(t.open_count() == 1 && t.close_count() == 2, "blacklist flag counts");
        pitlane::NameSet o, c;
        t.apply(o, c);
        check(o.has(12) && !o.has(34), "open set holds only the open-blocked name");
        check(c.has(12) && c.has(34), "close set holds both");
        check(t.save(path) > 0, "blacklist save");
    }
    {
        pitlane::BlacklistTable t;
        check(t.load(path) == 2, "blacklist reload");
        check(t.at(t.find(12)).open == 1 && t.at(t.find(12)).close == 1, "blacklist flags survive");
        check(t.remove(12) && t.count() == 1, "blacklist remove");
        check(!t.remove(12), "blacklist remove twice fails");
        // Clearing both flags through set() also drops the row, so a caller does not
        // have to know which of the two paths to use.
        check(t.set(34, false, false, nullptr) && t.count() == 0, "clearing both flags drops the row");
        check(!t.set(0, true, false, nullptr), "instrument zero is refused");
    }
    std::remove(path);

    // A malformed line is skipped rather than aborting the load: one bad row must not
    // cost an operator the rest of the table.
    ci_path(path, sizeof path, "ops_badrow_ci.conf");
    std::FILE* f = std::fopen(path, "w");
    if (f) {
        std::fprintf(f, "product = good Good\n");
        std::fprintf(f, "product = \n");
        std::fprintf(f, "product\n");           // no '=' at all
        std::fprintf(f, "product = also Second\n");
        std::fclose(f);
    }
    {
        pitlane::ProductTable t;
        check(t.load(path) == 2, "a malformed row is skipped, not fatal");
        check(std::strcmp(t.at(0).code, "good") == 0 && std::strcmp(t.at(1).code, "also") == 0,
              "the good rows are kept in order");
    }
    std::remove(path);
}

// Per-venue rules: a counter row narrows one account on one venue, and the account
// row still governs its other venues. Getting this precedence backwards would let a
// venue ceiling disappear as soon as an account-wide row was added.
void check_acct_counter_limits() {
    pitlane::PreTradeGuard g;
    pitlane::PreLimits desk{};
    desk.max_orders_1s = 50;
    g.set_limits(desk);

    pitlane::PreLimits wide{};
    wide.max_orders_1s = 10;
    pitlane::PreLimits venue{};
    venue.max_orders_1s = 2;

    check(g.set_acct_limits(1, wide, 0), "account-wide row stored");
    check(g.set_acct_limits(1, venue, 7), "venue row stored");
    check(g.acct_limit_count() == 2, "both rows live");
    check(g.acct_limit_counter_at(0) == 0 && g.acct_limit_counter_at(1) == 7, "counters kept");

    // The venue row wins for that venue; the account row applies elsewhere.
    check(g.effective(1, 7).max_orders_1s == 2, "venue row is more specific");
    check(g.effective(1, 3).max_orders_1s == 10, "another venue keeps the account row");
    check(g.effective(2, 7).max_orders_1s == 50, "an unconfigured account uses the desk default");

    auto req = [](uint32_t acct, uint32_t counter) {
        pitlane::PreReq r{};
        r.acct = acct;
        r.counter = counter;
        r.name = 1;
        r.market = 0;
        r.side = 1;
        r.is_open = 1;
        r.rest = 0;
        r.px = 1000;
        r.qty = 1;
        r.now_us = 1000;
        return r;
    };
    for (int i = 0; i < 2; ++i) (void)g.flow().on_order(1, 0, 1000, 1000);
    check(g.check(req(1, 7)) == pitlane::PreCode::AcctFlow1s, "the venue ceiling trips");
    check(g.check(req(1, 3)) == pitlane::PreCode::Ok, "the same account on another venue passes");

    // Removing one row leaves the other alone, and removing the account row falls back
    // to the desk default rather than to nothing.
    check(g.clear_acct_limits(1, 7), "venue row cleared");
    check(g.acct_limit_count() == 1, "only the account row remains");
    check(g.effective(1, 7).max_orders_1s == 10, "the venue now uses the account row");
    check(g.clear_acct_limits(1, 0), "account row cleared");
    check(g.effective(1, 7).max_orders_1s == 50, "cleared account falls back to the default");

    // The file round-trips the counter column.
    char path[96];
    ci_path(path, sizeof path, "ops_acct_counter_ci.conf");
    std::FILE* f = std::fopen(path, "w");
    if (f) {
        std::fprintf(f, "acct = 3 counter=5 max_orders_1s=4\n");
        std::fprintf(f, "acct = 3 max_orders_1s=9\n");
        std::fclose(f);
    }
    pitlane::AcctLimitRow rows[8]{};
    check(pitlane::acct_limits_load(path, rows, 8) == 2, "two rows with distinct counters load");
    check(rows[0].counter == 5 && rows[0].lim.max_orders_1s == 4, "the venue row parses");
    check(rows[1].counter == 0 && rows[1].lim.max_orders_1s == 9, "the account row parses");
    // Upsert replaces a row by (account, counter), so a venue edit does not disturb
    // the account row that shares its account number.
    int n = 2;
    pitlane::AcctLimitRow edit = rows[0];
    edit.lim.max_orders_1s = 6;
    check(pitlane::acct_limits_upsert(rows, n, 8, edit) && n == 2, "venue upsert keeps the row count");
    check(rows[0].lim.max_orders_1s == 6 && rows[1].lim.max_orders_1s == 9,
          "venue upsert left the account row alone");
    check(pitlane::acct_limits_remove(rows, n, 3, 5) && n == 1, "venue remove keeps the account row");
    check(rows[0].counter == 0, "the surviving row is the account-wide one");
    std::remove(path);
}

} // namespace

int main() {
    check_weekday();
    check_site_window();
    check_site_state();
    check_site_tally();
    check_app_window();
    check_multi_axis_fold();
    check_monitor_conf_file();
    check_apps_roundtrip();
    check_bucket_history();
    check_group_fold();
    check_acct_limits();
    check_acct_counter_limits();
    check_data_tables();
    if (fails == 0) std::printf("ops_monitor: all checks passed\n");
    return fails == 0 ? 0 : 1;
}
