#pragma once

// Local process agent: the console's start/stop/restart, applied to an actual process.
//
// The ops console never forks anything itself. It writes a command into the shared
// gateway board, and this agent — one per host, started with `--role app-host` —
// turns that command into a child process. That split is what keeps "start a process
// from a web page" from becoming "run anything": the agent only ever spawns a command
// that is declared in `apps.conf` with `exec=`, and it never reads a command from the
// HTTP surface.
//
// Why a file and a shared board rather than a socket: the board already exists for
// gateways, is bounded, carries a sequence so a restarted agent does not replay a
// stale command, and is visible to a daemon that forwards it to the owning host. An
// app that another machine owns is therefore reachable by the same path, and a row
// with no `exec=` is reported `unmanaged` rather than guessed at.
//
// The agent also writes `<work>/app-host.state` once a second: one line per managed
// app with its pid, the parameters hash it was spawned with, and its state. The
// console reads that file to show a pid and to tell "the file says one thing but the
// running process started with another", which is the one case a config edit cannot
// fix on its own.

#include "roles_common.hpp"
#include "../local_gateways.hpp"

#include "pitlane/ops/app_list.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <vector>

namespace trading_mp {

// The parameters digest lives with the inventory header so the agent and the console
// compute the same number from the same helper.
using pitlane::app_params_hash;

struct AppHostRow {
    char name[32]{};
    char exec[192]{};
    char args[128]{};
    char params[192]{};
    char path[96]{};
    char config[96]{};
    char role[16]{};
    uint64_t params_hash{0};
    pid_t pid{-1};
    bool stopping{false};
    bool ever_started{false};
    bool restart_after{false};
    int64_t stop_deadline_us{0};
    uint32_t seen{0};
    uint8_t state{pitlane::kGwStopped};
    int64_t spawned_us{0};
    bool removed{false};
};

// Splits `k=v;k=v` into an environment vector. A malformed pair is skipped rather
// than failing the spawn: a typo in one parameter should not stop the process.
inline int app_env_from_params(const char* params, char (*out)[160], int cap) noexcept {
    if (!params || !params[0] || !out || cap <= 0) return 0;
    int n = 0;
    const char* p = params;
    while (*p && n < cap) {
        while (*p == ';' || *p == ' ') ++p;
        if (!*p) break;
        const char* begin = p;
        while (*p && *p != ';') ++p;
        int len = static_cast<int>(p - begin);
        while (len > 0 && begin[len - 1] == ' ') --len;
        // Only a pair with a name and a value becomes an environment entry.
        const char* eq = static_cast<const char*>(std::memchr(begin, '=', static_cast<std::size_t>(len)));
        if (eq && eq > begin && eq - begin < len - 1 && len < 158) {
            std::memcpy(out[n], begin, static_cast<std::size_t>(len));
            out[n][len] = 0;
            ++n;
        }
    }
    return n;
}

inline void app_host_report(MpShare* sh, const AppHostRow& r) noexcept {
    if (!sh) return;
    // The app rows share the gateway board so a single reader (the console, and the
    // daemon that forwards) sees gateways and processes in one table.
    mp_gw_state(sh, r.name, 0, static_cast<uint8_t>(pitlane::kGwApp), r.state, r.params_hash, 0, 0,
                static_cast<uint64_t>(r.pid > 0 ? r.pid : 0));
}

inline int run_app_host_role(const pitlane::Account& acct, const char* apps_path,
                             std::atomic<bool>* stop) {
    if (!apps_path || !apps_path[0]) {
        std::fprintf(stderr, "[app-host] missing apps.conf path\n");
        return 2;
    }
    pitlane::AppSpec specs[pitlane::kMaxApps]{};
    int loaded = pitlane::load_apps(apps_path, specs, pitlane::kMaxApps);
    if (loaded < 0) {
        // A fresh cluster host may not have apps.conf yet; the console creates
        // it on the first hot process edit. Idle and watch for it instead of
        // failing the role (and the daemon's managed process row).
        std::fprintf(stderr, "[app-host] %s missing; idling until created\n", apps_path);
        loaded = 0;
    }
    pitlane::sort_apps(specs, loaded);

    std::vector<AppHostRow> rows;
    int managed = 0;
    for (int i = 0; i < loaded; ++i) {
        const pitlane::AppSpec& a = specs[i];
        if (!a.exec[0]) continue;   // not this host's to run
        if (!a.enabled) continue;
        AppHostRow r{};
        std::snprintf(r.name, sizeof r.name, "%s", a.name);
        std::snprintf(r.exec, sizeof r.exec, "%s", a.exec);
        std::snprintf(r.args, sizeof r.args, "%s", a.args);
        std::snprintf(r.params, sizeof r.params, "%s", a.params);
        std::snprintf(r.path, sizeof r.path, "%s", a.path);
        std::snprintf(r.config, sizeof r.config, "%s", a.config);
        std::snprintf(r.role, sizeof r.role, "%s", a.role);
        r.params_hash = app_params_hash(r.params);
        rows.push_back(r);
        ++managed;
    }
    // Nothing to manage is a normal deployment, not an error: a desk that runs only
    // gateways has no `exec=` row. The agent stays up and idle so the supervisor does
    // not treat this as a crash loop, and a later apps.conf edit is picked up on the
    // next agent start rather than being blocked by a permanent failure.
    if (managed == 0) {
        std::printf("[app-host] %s declares no exec= row; idling\n", apps_path);
    }

    char log_path[600];
    role_log_path(acct.log_path.c_str(), "app-host", log_path, sizeof log_path);
    pitlane::WireLog log(log_path, 3);

    char share_path[600];
    std::snprintf(share_path, sizeof share_path, "%s/mp_share.bin", acct.work_dir.c_str());
    pitlane::MapInfo share_map{};
    MpShare* share = mp_share_open(share_path, true, &share_map);
    if (!share) {
        std::fprintf(stderr, "[app-host] share %s open failed\n", share_path);
        return 2;
    }
    // Under a supervisor the host already publishes our role row. A manually
    // started role set has no supervisor, so publish ourselves or the console
    // inventory would show the child apps while hiding the agent running them.
    bool self_published = false;
    {
        trading_mp::GwShare rr[trading_mp::kGwCap];
        const int rn = share->local_gw.snapshot(rr, trading_mp::kGwCap);
        bool have = false;
        for (int i = 0; i < rn; ++i) {
            if (rr[i].kind == static_cast<uint8_t>(pitlane::kGwRole) && std::strcmp(rr[i].id, "app-host") == 0) {
                have = true;
                break;
            }
        }
        if (!have) {
            mp_gw_state(share, "app-host", 0, static_cast<uint8_t>(pitlane::kGwRole), pitlane::kGwRunning, 0, 0, 0,
                        static_cast<uint64_t>(::getpid()));
            self_published = true;
        }
    }

    char state_path[600];
    std::snprintf(state_path, sizeof state_path, "%s/app-host.state", acct.work_dir.c_str());

    // A role process the supervisor already owns must not be spawned a second
    // time by this agent: its start/stop/restart belongs to the supervisor.
    {
        trading_mp::GwShare rr[trading_mp::kGwCap];
        for (int pass = 0; pass < 2; ++pass) {
            const int rn = pass == 0 ? share->local_gw.snapshot(rr, trading_mp::kGwCap)
                                     : share->remote_gw.snapshot(rr, trading_mp::kGwCap);
            for (int i = 0; i < rn; ++i) {
                if (rr[i].kind != static_cast<uint8_t>(pitlane::kGwRole)) continue;
                for (std::size_t k = 0; k < rows.size();) {
                    if (std::strcmp(rows[k].name, rr[i].id) == 0)
                        rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(k));
                    else
                        ++k;
                }
            }
        }
    }

    for (AppHostRow& r : rows) r.seen = collector_host_seen(share, r.name);

    auto spawn = [&](AppHostRow& r) -> bool {
        // A command is split on spaces so `exec=./bin/pitlane_trading --role td` works
        // without a shell. No shell means a parameter cannot inject one.
        // argv[0] is the program, then the args tail split on spaces. No shell is
        // involved, so a parameter cannot turn into a command.
        char prog[sizeof r.exec];
        std::snprintf(prog, sizeof prog, "%s", r.exec);
        char tail[sizeof r.args];
        std::snprintf(tail, sizeof tail, "%s", r.args);
        char* av[32];
        int ac = 0;
        av[ac++] = prog;
        for (char* tok = std::strtok(tail, " "); tok && ac < 31; tok = std::strtok(nullptr, " ")) {
            av[ac++] = tok;
        }
        av[ac] = nullptr;

        char envp_buf[16][160];
        const int en = app_env_from_params(r.params, envp_buf, 16);

        const pid_t pid = ::fork();
        if (pid < 0) {
            std::fprintf(stderr, "[app-host] fork %s: %s\n", r.name, std::strerror(errno));
            return false;
        }
        if (pid == 0) {
            if (r.path[0]) (void)::chdir(r.path);
            for (int i = 0; i < en; ++i) (void)::putenv(envp_buf[i]);
            // The child's stdout and stderr go to its own log so one crashing app does
            // not interleave another's output on the console's stream.
            char child_log[700];
            std::snprintf(child_log, sizeof child_log, "%s.%s.out", log_path, r.name);
            const int fd = ::open(child_log, O_CREAT | O_WRONLY | O_APPEND, 0644);
            if (fd >= 0) {
                (void)::dup2(fd, 1);
                (void)::dup2(fd, 2);
                if (fd > 2) (void)::close(fd);
            }
            ::execvp(av[0], av);
            std::fprintf(stderr, "[app-host] exec %s failed: %s\n", r.name, std::strerror(errno));
            ::_exit(127);
        }
        r.pid = pid;
        r.state = pitlane::kGwStarting;
        r.spawned_us = now_us();
        r.ever_started = true;
        app_host_report(share, r);
        log.log(2, pitlane::lit("[app-host] spawn "), r.name, pitlane::lit(" pid="),
                static_cast<int>(pid));
        return true;
    };

    auto reap = [&]() {
        for (;;) {
            int status = 0;
            const pid_t got = ::waitpid(-1, &status, WNOHANG);
            if (got <= 0) return;
            for (std::size_t i = 0; i < rows.size(); ++i) {
                AppHostRow& r = rows[i];
                if (r.pid != got) continue;
                const bool intended = r.stopping;
                const bool clean = WIFEXITED(status) && WEXITSTATUS(status) == 0;
                r.pid = -1;
                r.spawned_us = 0;
                r.stopping = false;
                r.stop_deadline_us = 0;
                if (r.removed) {
                    const std::string nm(r.name);
                    rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(i));
                    log.log(2, pitlane::lit("[app-host] removed "), nm.c_str(), pitlane::lit(" status="), status);
                    break;
                }
                r.state = (intended || clean) ? pitlane::kGwStopped : pitlane::kGwFailed;
                app_host_report(share, r);
                if (r.restart_after) {
                    r.restart_after = false;
                    (void)spawn(r);
                }
                log.log(2, pitlane::lit("[app-host] reap "), r.name, pitlane::lit(" status="), status);
                break;
            }
        }
    };

    auto write_state = [&]() {
        std::FILE* f = std::fopen(state_path, "w");
        if (!f) return;
        std::fprintf(f, "# name pid state params_hash exec\n");
        for (const AppHostRow& r : rows) {
            std::fprintf(f, "%s %d %u %llu %s\n", r.name, static_cast<int>(r.pid),
                         static_cast<unsigned>(r.state), static_cast<unsigned long long>(r.params_hash),
                         r.exec);
        }
        std::fclose(f);
    };

    FileStamp apps_stamp{};
    (void)file_stamp(apps_path, apps_stamp);
    int64_t last_apps_check = 0;
    const auto reload_apps = [&]() {
        pitlane::AppSpec specs[pitlane::kMaxApps]{};
        const int loaded2 = pitlane::load_apps(apps_path, specs, pitlane::kMaxApps);
        if (loaded2 < 0) {
            log.log(0, pitlane::lit("[app-host] reload failed "), apps_path);
            return;
        }
        pitlane::sort_apps(specs, loaded2);
        // Roles the supervisor already owns are never spawned a second time.
        std::vector<std::string> skip;
        {
            trading_mp::GwShare rr[trading_mp::kGwCap];
            for (int pass = 0; pass < 2; ++pass) {
                const int rn = pass == 0 ? share->local_gw.snapshot(rr, trading_mp::kGwCap)
                                         : share->remote_gw.snapshot(rr, trading_mp::kGwCap);
                for (int i = 0; i < rn; ++i) {
                    if (rr[i].kind != static_cast<uint8_t>(pitlane::kGwRole)) continue;
                    if (now_us() - rr[i].stamp_us > 5000000) continue;
                    skip.emplace_back(rr[i].id);
                }
            }
        }
        std::vector<AppHostRow> desired;
        for (int i = 0; i < loaded2; ++i) {
            const pitlane::AppSpec& a = specs[i];
            if (!a.exec[0] || !a.enabled) continue;
            bool skipit = false;
            for (const std::string& nm : skip)
                if (nm == a.name) skipit = true;
            if (skipit) continue;
            AppHostRow r{};
            std::snprintf(r.name, sizeof r.name, "%s", a.name);
            std::snprintf(r.exec, sizeof r.exec, "%s", a.exec);
            std::snprintf(r.args, sizeof r.args, "%s", a.args);
            std::snprintf(r.params, sizeof r.params, "%s", a.params);
            std::snprintf(r.path, sizeof r.path, "%s", a.path);
            std::snprintf(r.config, sizeof r.config, "%s", a.config);
            std::snprintf(r.role, sizeof r.role, "%s", a.role);
            r.params_hash = pitlane::app_params_hash(r.params);
            r.pid = -1;
            desired.push_back(r);
        }
        // Stop/remove rows no longer desired.
        for (std::size_t i = 0; i < rows.size();) {
            AppHostRow& cur = rows[i];
            bool keep = false;
            for (const AppHostRow& d : desired)
                if (std::strcmp(d.name, cur.name) == 0) keep = true;
            if (keep) { ++i; continue; }
            if (cur.pid > 0) {
                ::kill(cur.pid, SIGTERM);
                cur.stopping = true;
                cur.restart_after = false;
                cur.removed = true;
                cur.stop_deadline_us = now_us() + 10000000;
                ++i;
            } else {
                rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(i));
            }
        }
        // Add new rows and restart changed running ones.
        for (const AppHostRow& d : desired) {
            AppHostRow* cur = nullptr;
            for (AppHostRow& r : rows)
                if (std::strcmp(r.name, d.name) == 0) cur = &r;
            if (!cur) {
                AppHostRow nr = d;
                nr.seen = collector_host_seen(share, nr.name);
                rows.push_back(nr);
                AppHostRow& back = rows.back();
                std::snprintf(back.path, sizeof back.path, "%s", d.path);
                if (spawn(back)) {
                    log.log(2, pitlane::lit("[app-host] hot added "), back.name, pitlane::lit(" pid="),
                            static_cast<int>(back.pid));
                } else {
                    back.state = pitlane::kGwFailed;
                    app_host_report(share, back);
                }
                continue;
            }
            const bool changed = std::strcmp(cur->exec, d.exec) != 0 || std::strcmp(cur->args, d.args) != 0 ||
                                 std::strcmp(cur->params, d.params) != 0 || std::strcmp(cur->path, d.path) != 0 ||
                                 std::strcmp(cur->config, d.config) != 0 || std::strcmp(cur->role, d.role) != 0;
            if (!changed) continue;
            std::snprintf(cur->exec, sizeof cur->exec, "%s", d.exec);
            std::snprintf(cur->args, sizeof cur->args, "%s", d.args);
            std::snprintf(cur->params, sizeof cur->params, "%s", d.params);
            std::snprintf(cur->path, sizeof cur->path, "%s", d.path);
            std::snprintf(cur->config, sizeof cur->config, "%s", d.config);
            std::snprintf(cur->role, sizeof cur->role, "%s", d.role);
            cur->params_hash = d.params_hash;
            cur->removed = false;
            if (cur->pid > 0) {
                ::kill(cur->pid, SIGTERM);
                cur->stopping = true;
                cur->restart_after = true;
                cur->stop_deadline_us = now_us() + 10000000;
                log.log(2, pitlane::lit("[app-host] hot update restart "), cur->name, pitlane::lit(" pid="),
                        static_cast<int>(cur->pid));
            } else {
                cur->state = pitlane::kGwStopped;
                app_host_report(share, *cur);
            }
        }
        log.log(2, pitlane::lit("[app-host] reloaded rows="), static_cast<int>(rows.size()));
    };

    for (AppHostRow& r : rows) {
        if (spawn(r)) continue;
        r.state = pitlane::kGwFailed;
        app_host_report(share, r);
    }
    write_state();
    log.log(2, pitlane::lit("[app-host] start managed="), managed, pitlane::lit(" apps="), apps_path);

    int64_t last_state_us = 0;
    while (!stop->load(std::memory_order_acquire)) {
        reap();
        const int64_t now = now_us();
        if (now - last_apps_check >= 200000) {
            last_apps_check = now;
            FileStamp ns{};
            if (file_stamp(apps_path, ns) && !same_stamp(ns, apps_stamp)) {
                apps_stamp = ns;
                reload_apps();
            }
        }
        for (AppHostRow& r : rows) {
            uint8_t action = 0;
            if (mp_gw_cmd(share, r.name, r.seen, action)) {
                if (action == 2) {
                    // Restart: stop now, and let the reap path spawn it again. The
                    // pending flag keeps the loop from spawning before the old process
                    // is gone, which would leave two of the same app running.
                    if (r.pid > 0) {
                        ::kill(r.pid, SIGTERM);
                        r.stopping = true;
                        r.restart_after = true;
                        r.stop_deadline_us = now + 10000000;
                        log.log(2, pitlane::lit("[app-host] restart "), r.name, pitlane::lit(" pid="),
                                static_cast<int>(r.pid));
                    } else if (!spawn(r)) {
                        r.state = pitlane::kGwFailed;
                        app_host_report(share, r);
                    }
                } else if (action) {
                    if (r.pid > 0) {
                        // Already up. A Start on a running app is a restart request from
                        // the console's point of view only if it says so; a plain start
                        // is a no-op, which keeps a double click harmless.
                        log.log(2, pitlane::lit("[app-host] already running "), r.name);
                    } else if (spawn(r)) {
                        // reported inside spawn
                    } else {
                        r.state = pitlane::kGwFailed;
                        app_host_report(share, r);
                    }
                } else if (r.pid > 0) {
                    ::kill(r.pid, SIGTERM);
                    r.stopping = true;
                    r.stop_deadline_us = now + 10000000;
                    log.log(2, pitlane::lit("[app-host] stop "), r.name, pitlane::lit(" pid="),
                            static_cast<int>(r.pid));
                } else {
                    r.state = pitlane::kGwStopped;
                    app_host_report(share, r);
                }
            }
            if (r.pid > 0 && r.stopping && now >= r.stop_deadline_us) {
                log.log(0, pitlane::lit("[app-host] kill "), r.name, pitlane::lit(" pid="),
                        static_cast<int>(r.pid));
                ::kill(r.pid, SIGKILL);
            }
            // A child that has been up for a beat is running; `starting` is only the
            // first second, which is what a supervisor would call it too.
            if (r.pid > 0 && r.state == pitlane::kGwStarting && r.spawned_us > 0 && now - r.spawned_us > 1000000) {
                r.state = pitlane::kGwRunning;
                app_host_report(share, r);
            }
        }
        if (now - last_state_us >= 1000000) {
            last_state_us = now;
            write_state();
        }
        timespec ts{0, 100000000};
        nanosleep(&ts, nullptr);
    }

    for (AppHostRow& r : rows) {
        if (r.pid <= 0) continue;
        r.stopping = true;
        ::kill(r.pid, SIGTERM);
    }
    const int64_t deadline = now_us() + 10000000;
    for (;;) {
        reap();
        bool alive = false;
        for (const AppHostRow& r : rows)
            if (r.pid > 0) alive = true;
        if (!alive) break;
        if (now_us() >= deadline) {
            for (AppHostRow& r : rows)
                if (r.pid > 0) ::kill(r.pid, SIGKILL);
        }
        timespec ts{0, 50000000};
        nanosleep(&ts, nullptr);
    }
    reap();
    for (const AppHostRow& r : rows) {
        // Leave a `stopped` row behind rather than deleting it, so the console shows a
        // clean stop instead of losing the app until the next agent start.
        AppHostRow copy = r;
        copy.state = pitlane::kGwStopped;
        app_host_report(share, copy);
    }
    write_state();
    if (self_published) {
        mp_gw_state(share, "app-host", 0, static_cast<uint8_t>(pitlane::kGwRole), pitlane::kGwStopped, 0, 0, 0,
                    static_cast<uint64_t>(::getpid()));
    }
    log.log(2, pitlane::lit("[app-host] stop"));
    log.flush();
    pitlane::map_release(&share_map);
    return 0;
}

}  // namespace trading_mp
