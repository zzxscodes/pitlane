#pragma once

// Process inventory for the ops console, read from a file instead of a table.
//
// The desk's monitor keeps an application list per subsystem: name, start order,
// dependencies, whether it is a Python job, its config path, and the window in
// which it may run. That list is what an operator reads to answer "what should
// be running, and in what order". pitlane keeps it in a plain `apps.conf` next to
// the other run config, so a deployment describes its processes without a
// database and the console can show the expected set beside the live gateways.
// This is startup-only: `load` reads the file once, and a reader walks a fixed
// array. Nothing allocates per row and nothing is touched on the order path.

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pitlane {

inline constexpr int kMaxApps = 64;
inline constexpr int kAppNameLen = 32;
inline constexpr int kAppPathLen = 96;

// One expected process. `order` is the start sequence (lower starts first), and
// `depends` names another app that must be up first. `window` bounds the hours of
// the day the app is meant to run, in minutes; 0/0 means no window.
struct AppSpec {
    char name[kAppNameLen]{};
    char role[16]{};             // engine, td, md, strat, collector
    char path[kAppPathLen]{};    // install or working directory
    char config[kAppPathLen]{};  // its own conf file
    char depends[kAppNameLen]{}; // "" when nothing must start first
    char site[kAppNameLen]{};    // the subsystem this process belongs to
    // The command this row owns. An empty `exec` means the process is not this
    // host's to run: a gateway the hub manages, or one another machine owns. Only
    // a row with an `exec` is spawned by the local app host, which is what keeps
    // start/stop from becoming "run anything".
    char exec[kAppPathLen * 2]{};
    // The argv tail. Kept apart from `exec` because a config line is whitespace
    // delimited: putting the arguments inside `exec` would truncate them at the first
    // space, so `exec=/bin/sleep` with `args=60` is unambiguous where
    // `exec=/bin/sleep 60` is not.
    char args[128]{};
    // `k=v;k=v` handed to the child as environment on spawn and shown in the
    // console, so a parameter edit is visible and reaches the process, not just
    // the file.
    char params[kAppPathLen * 2]{};
    int order{0};
    int begin_min{0};
    int end_min{0};
    uint8_t python{0};
    uint8_t enabled{1};
};

// A stable digest of the `params=` string. The console compares what the file says now
// with what the running child was started with, which is the one drift a config edit
// cannot settle by itself. FNV-1a: it only has to notice a change.
inline uint64_t app_params_hash(const char* s) noexcept {
    uint64_t h = 1469598103934665603ull;
    for (const char* p = s; p && *p; ++p) {
        h ^= static_cast<uint64_t>(static_cast<unsigned char>(*p));
        h *= 1099511628211ull;
    }
    return h;
}

inline void app_opt_value(const char* rest, const char* key, char* out, int cap) noexcept {
    out[0] = 0;
    if (!rest || !out || cap <= 1) return;
    const char* v = std::strstr(rest, key);
    if (!v) return;
    v += std::strlen(key);
    while (*v == ' ' || *v == '\t') ++v;
    int i = 0;
    if (*v == '"' || *v == '\'') {
        const char q = *v++;
        while (*v && *v != q && i + 1 < cap) {
            if (*v == '\\' && v[1]) ++v;
            out[i++] = *v++;
        }
        if (*v == q) ++v;
    } else {
        while (*v && *v != ' ' && *v != '\t' && *v != '\r' && *v != '\n' && i + 1 < cap) out[i++] = *v++;
    }
    out[i] = 0;
}

inline int app_write_quoted(std::FILE* f, const char* key, const char* value) noexcept {
    if (!value || !value[0]) return 0;
    bool quote = false;
    for (const char* q = value; *q; ++q)
        if (*q == ' ' || *q == '\t' || *q == '"' || *q == '\'') quote = true;
    if (!quote) return std::fprintf(f, " %s=%s", key, value);
    int n = std::fprintf(f, " %s=\"", key);
    for (const char* q = value; *q; ++q) {
        if (*q == '"' || *q == '\\') n += std::fprintf(f, "\\");
        n += std::fprintf(f, "%c", *q);
    }
    n += std::fprintf(f, "\"");
    return n;
}

// Reads `app = <name> <role> [order=N] [depends=<name>] [path=...] [config=...]
//         [site=<id>] [exec=<program>] [args=<argv tail>] [params=k=v;k=v] [python=1]
//         [window=HHMM-HHMM] [enabled=0|1]`.
// Unknown keys are ignored so a newer conf still loads on an older build.
// Returns the number of rows, or -1 when the file cannot be opened.
inline int load_apps(const char* path, AppSpec* out, int cap) noexcept {
    if (!path || !path[0] || !out || cap <= 0)
        return -1;
    std::FILE* f = std::fopen(path, "r");
    if (!f)
        return -1;
    char line[384];
    int n = 0;
    while (std::fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t')
            ++p;
        if (!*p || *p == '#' || *p == ';' || *p == '[' || *p == '\n' || *p == '\r')
            continue;
        char* eq = std::strchr(p, '=');
        if (!eq)
            continue;
        *eq = 0;
        char* key = p;
        char* ke = key + std::strlen(key);
        while (ke > key && (ke[-1] == ' ' || ke[-1] == '\t'))
            *--ke = 0;
        if (std::strcmp(key, "app") != 0)
            continue;
        if (n >= cap)
            break;

        char* val = eq + 1;
        while (*val == ' ' || *val == '\t')
            ++val;
        char* ve = val + std::strlen(val);
        while (ve > val && (ve[-1] == '\n' || ve[-1] == '\r' || ve[-1] == ' ' || ve[-1] == '\t'))
            *--ve = 0;

        // The first two tokens are positional, the rest are key=value.
        char name[kAppNameLen]{};
        char role[16]{};
        int used = 0;
        if (std::sscanf(val, " %31s %15s %n", name, role, &used) < 2 || !name[0])
            continue;
        AppSpec& a = out[n];
        a = AppSpec{};
        std::snprintf(a.name, sizeof a.name, "%s", name);
        std::snprintf(a.role, sizeof a.role, "%s", role);

        const char* rest = val + used;
        const auto opt = [rest](const char* k) -> const char* {
            const char* q = std::strstr(rest, k);
            return q ? q + std::strlen(k) : nullptr;
        };
        if (const char* v = opt("order="))
            a.order = std::atoi(v);
        if (const char* v = opt("python="))
            a.python = std::atoi(v) != 0 ? 1 : 0;
        if (const char* v = opt("enabled="))
            a.enabled = std::atoi(v) != 0 ? 1 : 0;
        if (const char* v = opt("depends=")) {
            std::size_t i = 0;
            while (v[i] && v[i] != ' ' && v[i] != '\t' && i < sizeof a.depends - 1) {
                a.depends[i] = v[i];
                ++i;
            }
            a.depends[i] = 0;
        }
        if (const char* v = opt("path=")) {
            std::size_t i = 0;
            while (v[i] && v[i] != ' ' && v[i] != '\t' && i < sizeof a.path - 1) {
                a.path[i] = v[i];
                ++i;
            }
            a.path[i] = 0;
        }
        if (const char* v = opt("config=")) {
            std::size_t i = 0;
            while (v[i] && v[i] != ' ' && v[i] != '\t' && i < sizeof a.config - 1) {
                a.config[i] = v[i];
                ++i;
            }
            a.config[i] = 0;
        }
        // The subsystem this process belongs to. A row without one is listed
        // under the deployment itself, so an older conf keeps working.
        if (const char* v = opt("exec=")) {
            std::size_t i = 0;
            while (v[i] && v[i] != ' ' && v[i] != '\t' && i < sizeof a.exec - 1) {
                a.exec[i] = v[i];
                ++i;
            }
            a.exec[i] = 0;
        }
        if (opt("args=")) app_opt_value(rest, "args=", a.args, static_cast<int>(sizeof a.args));
        if (opt("params=")) app_opt_value(rest, "params=", a.params, static_cast<int>(sizeof a.params));
        if (const char* v = opt("site=")) {
            std::size_t i = 0;
            while (v[i] && v[i] != ' ' && v[i] != '\t' && i < sizeof a.site - 1) {
                a.site[i] = v[i];
                ++i;
            }
            a.site[i] = 0;
        }
        // window=HHMM-HHMM becomes minutes of the day.
        if (const char* v = opt("window=")) {
            int b = 0;
            int e = 0;
            if (std::sscanf(v, "%4d-%4d", &b, &e) == 2) {
                a.begin_min = (b / 100) * 60 + (b % 100);
                a.end_min = (e / 100) * 60 + (e % 100);
                if (a.begin_min < 0 || a.begin_min >= 1440)
                    a.begin_min = 0;
                if (a.end_min < 0 || a.end_min > 1440)
                    a.end_min = 0;
            }
        }
        ++n;
    }
    std::fclose(f);
    return n;
}

// Sorts by start order then name, so the console lists the launch sequence.
inline void sort_apps(AppSpec* a, int n) noexcept {
    if (!a || n <= 1)
        return;
    for (int i = 1; i < n; ++i) {
        AppSpec key = a[i];
        int j = i - 1;
        for (; j >= 0; --j) {
            int cmp = a[j].order - key.order;
            if (cmp == 0)
                cmp = std::strcmp(a[j].name, key.name);
            if (cmp <= 0)
                break;
            a[j + 1] = a[j];
        }
        a[j + 1] = key;
    }
}

// How an inventory row compares with what is actually running.
enum class AppHealth : uint8_t {
    Unknown = 0, // no live source covers this app
    Running = 1,
    Stopped = 2,  // known to the host, not up
    Failed = 3,   // known to the host, last start failed
    Missing = 4,  // expected, but the host has no such process
    Disabled = 5, // listed with enabled=0
};

inline const char* app_health_name(AppHealth h) noexcept {
    switch (h) {
    case AppHealth::Running:
        return "running";
    case AppHealth::Stopped:
        return "stopped";
    case AppHealth::Failed:
        return "failed";
    case AppHealth::Missing:
        return "missing";
    case AppHealth::Disabled:
        return "disabled";
    default:
        return "unknown";
    }
}

// What the caller knows about one named process. A row here means the host has
// that process, so a name that never appears is the misconfiguration case and a
// name that appears stopped is the restart case.
struct AppLive {
    char name[kAppNameLen]{};
    uint8_t running{0};
    uint8_t failed{0};
};

// Joins one inventory row against the live rows. A name the live set does not
// mention is Missing, not Stopped, so a typo in apps.conf is visible.
inline AppHealth app_health(const AppSpec& spec, const AppLive* live, int n) noexcept {
    if (spec.enabled == 0)
        return AppHealth::Disabled;
    if (!live || n <= 0)
        return AppHealth::Unknown;
    for (int i = 0; i < n; ++i) {
        if (std::strcmp(live[i].name, spec.name) != 0)
            continue;
        if (live[i].running)
            return AppHealth::Running;
        if (live[i].failed)
            return AppHealth::Failed;
        return AppHealth::Stopped;
    }
    return AppHealth::Missing;
}

// Counts each state across the inventory in one pass. Returns the number of
// enabled rows that are not running, which is the number an operator acts on.
inline int app_health_tally(const AppSpec* spec, int rows, const AppLive* live, int n, int* running_out,
                            int* missing_out) noexcept {
    int running = 0;
    int missing = 0;
    int bad = 0;
    for (int i = 0; i < rows; ++i) {
        const AppHealth h = app_health(spec[i], live, n);
        if (h == AppHealth::Running) {
            ++running;
            continue;
        }
        if (h == AppHealth::Disabled || h == AppHealth::Unknown)
            continue;
        if (h == AppHealth::Missing)
            ++missing;
        ++bad;
    }
    if (running_out)
        *running_out = running;
    if (missing_out)
        *missing_out = missing;
    return bad;
}

// Replaces one row by name, or appends it. Returns the row count, or -1 when the
// table is full.
inline int upsert_app(AppSpec* a, int n, int cap, const AppSpec& spec) noexcept {
    if (!a || !spec.name[0]) return n;
    for (int i = 0; i < n; ++i) {
        if (std::strcmp(a[i].name, spec.name) != 0) continue;
        a[i] = spec;
        return n;
    }
    if (n >= cap) return -1;
    a[n] = spec;
    return n + 1;
}

inline int remove_app(AppSpec* a, int n, const char* name) noexcept {
    if (!a || !name || !name[0]) return n;
    for (int i = 0; i < n; ++i) {
        if (std::strcmp(a[i].name, name) != 0) continue;
        for (int k = i; k + 1 < n; ++k) a[k] = a[k + 1];
        a[n - 1] = AppSpec{};
        return n - 1;
    }
    return n;
}

// Parses one `app = ...` line from an in-memory buffer. Mirrors load_apps so a
// console editing a remote host's apps.conf through the daemon RPC sees exactly
// the same rows the remote app-host loads.
inline bool parse_app_line(const char* raw, AppSpec& a) noexcept {
    if (!raw) return false;
    char line[1024];
    std::snprintf(line, sizeof line, "%s", raw);
    char* p = line;
    while (*p == ' ' || *p == '\t') ++p;
    if (!*p || *p == '#' || *p == ';' || *p == '[') return false;
    char* eq = std::strchr(p, '=');
    if (!eq) return false;
    *eq = 0;
    char* key = p;
    char* ke = key + std::strlen(key);
    while (ke > key && (ke[-1] == ' ' || ke[-1] == '\t')) *--ke = 0;
    if (std::strcmp(key, "app") != 0) return false;
    char* val = eq + 1;
    while (*val == ' ' || *val == '\t') ++val;
    char* ve = val + std::strlen(val);
    while (ve > val && (ve[-1] == '\n' || ve[-1] == '\r' || ve[-1] == ' ' || ve[-1] == '\t')) *--ve = 0;
    char name[kAppNameLen]{};
    char role[16]{};
    int used = 0;
    if (std::sscanf(val, " %31s %15s %n", name, role, &used) < 2 || !name[0]) return false;
    a = AppSpec{};
    std::snprintf(a.name, sizeof a.name, "%s", name);
    std::snprintf(a.role, sizeof a.role, "%s", role);
    const char* rest = val + used;
    const auto opt = [rest](const char* k) -> const char* {
        const char* q = std::strstr(rest, k);
        return q ? q + std::strlen(k) : nullptr;
    };
    if (const char* v = opt("order=")) a.order = std::atoi(v);
    if (const char* v = opt("python=")) a.python = std::atoi(v) != 0 ? 1 : 0;
    if (const char* v = opt("enabled=")) a.enabled = std::atoi(v) != 0 ? 1 : 0;
    const auto plain = [&](const char* key_name, char* dst, std::size_t cap) {
        const char* v = std::strstr(rest, key_name);
        if (!v) return;
        v += std::strlen(key_name);
        std::size_t i = 0;
        while (v[i] && v[i] != ' ' && v[i] != '\t' && i + 1 < cap) {
            dst[i] = v[i];
            ++i;
        }
        dst[i] = 0;
    };
    plain("depends=", a.depends, sizeof a.depends);
    plain("path=", a.path, sizeof a.path);
    plain("config=", a.config, sizeof a.config);
    plain("exec=", a.exec, sizeof a.exec);
    plain("site=", a.site, sizeof a.site);
    if (opt("args=")) app_opt_value(rest, "args=", a.args, static_cast<int>(sizeof a.args));
    if (opt("params=")) app_opt_value(rest, "params=", a.params, static_cast<int>(sizeof a.params));
    if (const char* v = opt("window=")) {
        int b = 0;
        int e = 0;
        if (std::sscanf(v, "%4d-%4d", &b, &e) == 2) {
            a.begin_min = (b / 100) * 60 + (b % 100);
            a.end_min = (e / 100) * 60 + (e % 100);
            if (a.begin_min < 0 || a.begin_min >= 1440) a.begin_min = 0;
            if (a.end_min < 0 || a.end_min > 1440) a.end_min = 0;
        }
    }
    return true;
}

inline int load_apps_text(const char* text, int len, AppSpec* out, int cap) noexcept {
    if (!text || !out || cap <= 0) return 0;
    int n = 0;
    int pos = 0;
    while (pos < len && n < cap) {
        int end = pos;
        while (end < len && text[end] != '\n') ++end;
        char line[1024];
        int take = end - pos;
        if (take >= static_cast<int>(sizeof line)) take = static_cast<int>(sizeof line) - 1;
        if (take > 0) std::memcpy(line, text + pos, static_cast<std::size_t>(take));
        line[take] = 0;
        AppSpec a{};
        if (parse_app_line(line, a)) out[n++] = a;
        pos = end < len ? end + 1 : len;
    }
    return n;
}

inline int save_apps_text(const AppSpec* a, int n, char* out, int cap) noexcept {
    if (!out || cap <= 0) return -1;
    int used = 0;
    const auto put = [&](const char* fmt, ...) -> int {
        if (used >= cap) return 0;
        va_list ap;
        va_start(ap, fmt);
        const int wrote = std::vsnprintf(out + used, static_cast<std::size_t>(cap - used), fmt, ap);
        va_end(ap);
        if (wrote < 0) return wrote;
        used += wrote < cap - used ? wrote : cap - used - 1;
        return wrote;
    };
    put("# Expected process inventory (edited through the ops console).\n");
    put("# app = <name> <role> [order=N] [depends=<name>] [path=<dir>] [config=<file>]\n");
    put("#       [site=<id>] [exec=<program>] [args=<argv tail>] [params=k=v;k=v]\n");
    put("#       [python=1] [window=HHMM-HHMM] [enabled=0|1]\n\n");
    for (int i = 0; i < n; ++i) {
        const AppSpec& s = a[i];
        put("app = %s %s order=%d", s.name, s.role, s.order);
        if (s.depends[0]) put(" depends=%s", s.depends);
        if (s.path[0]) put(" path=%s", s.path);
        if (s.config[0]) put(" config=%s", s.config);
        if (s.site[0]) put(" site=%s", s.site);
        if (s.exec[0]) put(" exec=%s", s.exec);
        const auto quoted = [&](const char* key, const char* value) {
            if (!value || !value[0]) return;
            bool quote = false;
            for (const char* q = value; *q; ++q)
                if (*q == ' ' || *q == '\t' || *q == '"' || *q == '\'') quote = true;
            if (!quote) {
                put(" %s=%s", key, value);
                return;
            }
            put(" %s=\"", key);
            for (const char* q = value; *q; ++q) {
                if (*q == '"' || *q == '\\') put("\\");
                put("%c", *q);
            }
            put("\"");
        };
        quoted("args", s.args);
        quoted("params", s.params);
        if (s.python) put(" python=1");
        if (s.begin_min != s.end_min)
            put(" window=%02d%02d-%02d%02d", s.begin_min / 60, s.begin_min % 60, s.end_min / 60, s.end_min % 60);
        if (!s.enabled) put(" enabled=0");
        put("\n");
    }
    if (used >= cap) return -1;
    out[used] = 0;
    return used;
}

// Writes the inventory back in the loader's shape. The console edits the expected
// set in place, and a restart then reads exactly what the operator saw. Returns
// the bytes written, or -1 when the file cannot be written.
inline int save_apps(const char* path, const AppSpec* a, int n) noexcept {
    if (!path || !path[0]) return -1;
    char tmp[512];
    std::snprintf(tmp, sizeof tmp, "%s.tmp", path);
    std::FILE* f = std::fopen(tmp, "w");
    if (!f) return -1;
    std::fputs(
        "# Expected process inventory (read with --web, re-read on reload).\n"
        "#\n"
        "# Each row is joined with the live gateway state and shown as running /\n"
        "# stopped / failed / missing / disabled / unknown. `site` binds a process to\n"
        "# a subsystem so the console can tell a down process from one that is simply\n"
        "# outside its window.\n"
        "#\n"
        "# app = <name> <role> [order=N] [depends=<name>] [path=<dir>] [config=<file>]\n"
        "#       [site=<id>] [exec=<program>] [args=<argv tail>] [params=k=v;k=v] [python=1]\n"
        "#       [window=HHMM-HHMM] [enabled=0|1]\n"
        "#\n"
        "# `exec` names the command this row owns. A row without one is not spawned by\n"
        "# this host: a gateway the hub manages, or a process another machine owns.\n"
        "# Start/stop only ever runs a command that is written in this file, so the\n"
        "# console cannot be talked into running something a deployment did not declare.\n"
        "# `params` is handed to the child as environment (k=v) and shown in the console.\n\n",
        f);
    int bytes = 0;
    for (int i = 0; i < n; ++i) {
        const AppSpec& s = a[i];
        bytes += std::fprintf(f, "app = %s %s order=%d", s.name, s.role, s.order);
        if (s.depends[0]) bytes += std::fprintf(f, " depends=%s", s.depends);
        if (s.path[0]) bytes += std::fprintf(f, " path=%s", s.path);
        if (s.config[0]) bytes += std::fprintf(f, " config=%s", s.config);
        if (s.site[0]) bytes += std::fprintf(f, " site=%s", s.site);
        if (s.exec[0]) bytes += std::fprintf(f, " exec=%s", s.exec);
        if (s.args[0]) bytes += app_write_quoted(f, "args", s.args);
        if (s.params[0]) bytes += app_write_quoted(f, "params", s.params);
        if (s.python) bytes += std::fprintf(f, " python=1");
        if (s.begin_min != s.end_min)
            bytes += std::fprintf(f, " window=%02d%02d-%02d%02d", s.begin_min / 60, s.begin_min % 60, s.end_min / 60,
                                  s.end_min % 60);
        if (!s.enabled) bytes += std::fprintf(f, " enabled=0");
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

} // namespace pitlane
