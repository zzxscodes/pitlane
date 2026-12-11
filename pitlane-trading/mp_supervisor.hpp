#pragma once

// Supervisor for the multi-process live host.
//
// It formats (or reuses) the desk and the shared block once, then forks one md,
// one engine, and one td process, each of which re-executes this binary with a
// --role flag. Children never share an address space, so a fault in the console,
// the feed, or the gateway cannot take the others down with it.
//
// Without --restart a child exit stops the whole desk; with it the exited role
// is relaunched with backoff while the others keep running. SIGINT/SIGTERM stop
// every role cleanly.
//
// Every child is published into the shared gateway board as a role row: the
// console then shows its pid, state and the system conf it was launched with,
// and its start/stop/restart commands reach this supervisor. An operator stop
// is not a crash, so it does not bring the desk down; an operator restart waits
// for the old process to exit before spawning the replacement.

#include "mp_share.hpp"

#include "pitlane/ops/gateway.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <signal.h>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace trading_mp {

namespace supervisor_detail {

inline volatile sig_atomic_t g_supervisor_stop = 0;

inline void on_signal(int) { g_supervisor_stop = 1; }

inline int64_t mono_ms() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

struct Child {
    const char* role;
    char name[24];
    pid_t pid{-1};
    int restarts{0};
    int seat{0};  // strategy seat; ignored by md/engine/td
    // Console command cursor, so a restarted supervisor does not replay a stale
    // start/stop that the previous instance already applied.
    uint32_t seen{0};
    uint8_t state{pitlane::kGwStopped};
    // An operator stop must not be mistaken for a crash, and a restart must not
    // spawn the replacement before the old process is gone.
    bool operator_stop{false};
    bool restart_after{false};
    int64_t spawned_us{0};
    int64_t stop_deadline_us{0};
};

inline void child_name(Child& c, int cluster_node) noexcept {
    if (std::strcmp(c.role, "strat") == 0)
        std::snprintf(c.name, sizeof c.name, "strat%d", c.seat);
    else {
        const std::size_t n = std::strlen(c.role) < sizeof c.name - 1 ? std::strlen(c.role) : sizeof c.name - 1;
        std::memcpy(c.name, c.role, n);
        c.name[n] = 0;
    }
    // Two hosts can both run an md role. The node suffix keeps the console's
    // command for one host from reaching the other.
    if (cluster_node > 0) {
        char suffix[12];
        const int sn = std::snprintf(suffix, sizeof suffix, "@%d", cluster_node);
        const std::size_t n = std::strlen(c.name);
        if (sn > 0 && n + static_cast<std::size_t>(sn) < sizeof c.name) {
            std::memcpy(c.name + n, suffix, static_cast<std::size_t>(sn) + 1);
        }
    }
}

inline bool sleep_interruptible(int ms) noexcept {
    const int64_t end = mono_ms() + ms;
    while (mono_ms() < end) {
        if (g_supervisor_stop) return false;
        timespec ts{0, 20000000};
        nanosleep(&ts, nullptr);
    }
    return true;
}

}  // namespace supervisor_detail

// exe: absolute path to this binary. argv: the original argv, copied without
// the supervisor-only flags. The shared and desk files are created before the
// first fork so every role attaches to one layout. `system_conf` is published
// with every role row so the console can show and edit the effective config.
inline int run_mp_supervisor(int argc, char** argv, const char* exe, const pitlane::Account& acct,
                             bool reset, bool restart, bool strategy_remote, int strategy_seats,
                             bool collector_host, const char* system_conf, int cluster_node,
                             const pitlane::PitConf* desk_conf = nullptr) {
    using namespace supervisor_detail;
    if (::mkdir(acct.work_dir.c_str(), 0755) != 0 && errno != EEXIST) {
        std::fprintf(stderr, "[mp] work dir %s\n", acct.work_dir.c_str());
        return 2;
    }

    char share_path[600];
    std::snprintf(share_path, sizeof share_path, "%s/mp_share.bin", acct.work_dir.c_str());
    const char* desk_path = acct.desk_path.c_str();

    pitlane::MapInfo map{};
    // Format + soft-tune once here. Children attach and inherit ring depths.
    if (!desk_open(desk_path, reset, &map, desk_conf)) {
        std::fprintf(stderr, "[mp] desk %s open failed (use --reset-desk after a version change)\n", desk_path);
        return 1;
    }
    pitlane::map_release(&map);
    if (reset) (void)mp_share_reset(share_path);
    pitlane::MapInfo share_map{};
    MpShare* share = mp_share_open(share_path, true, &share_map);
    if (!share) {
        std::fprintf(stderr, "[mp] share %s open failed\n", share_path);
        return 1;
    }
    if (cluster_node > 0) share->cluster_node.store(static_cast<uint32_t>(cluster_node), std::memory_order_relaxed);

    // Children re-exec with the original arguments minus the supervisor-only
    // ones. --web, --conf, and the rest still reach the engine.
    std::vector<std::string> base;
    base.emplace_back(exe);
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (std::strcmp(a, "--mp") == 0 || std::strcmp(a, "--restart") == 0 ||
            std::strcmp(a, "--reset-desk") == 0) {
            continue;
        }
        base.emplace_back(a);
    }

    // One md, one engine, and one td, plus one strat process per configured
    // seat. A local strategy stays inside the engine, so the historical
    // three-process host has no strat children. collector_host adds the local
    // process agent that owns every collector on this machine. The app host
    // runs beside the roles so a console start/stop reaches an actual process.
    const int seats =
        strategy_remote ? (strategy_seats < 1
                               ? 1
                               : (strategy_seats > static_cast<int>(pitlane::kMaxStrategySeats)
                                      ? static_cast<int>(pitlane::kMaxStrategySeats)
                                      : strategy_seats))
                        : 0;
    Child kids[5 + pitlane::kMaxStrategySeats]{};
    int n_kids = 0;
    const auto add_kid = [&](const char* role, int seat) {
        Child& c = kids[n_kids++];
        c.role = role;
        c.seat = seat;
        c.pid = -1;
        child_name(c, cluster_node);
    };
    add_kid("md", 0);
    add_kid("engine", 0);
    add_kid("td", 0);
    if (collector_host) add_kid("collector-host", 0);
    add_kid("app-host", 0);
    const int strat_at = n_kids;
    for (int s = 0; s < seats; ++s) add_kid("strat", s);

    // The console reads these rows: pid in `bytes`, role kind, state, and the
    // system conf so it can display and edit what the process actually reads.
    const auto report = [&](const Child& c, uint8_t state) {
        mp_gw_state(share, c.name, 0, static_cast<uint8_t>(pitlane::kGwRole), state, 0, 0, 0,
                    static_cast<uint64_t>(c.pid > 0 ? c.pid : 0), system_conf);
    };

    bool shutting_down = false;
    int rc = 0;

    auto spawn = [&](Child& c) -> bool {
        const pid_t pid = fork();
        if (pid < 0) {
            std::fprintf(stderr, "[mp] fork %s: %s\n", c.role, std::strerror(errno));
            return false;
        }
        if (pid == 0) {
            char seat_arg[16];
            std::vector<char*> av;
            av.reserve(base.size() + 4);
            for (const std::string& s : base) av.push_back(const_cast<char*>(s.c_str()));
            av.push_back(const_cast<char*>("--role"));
            av.push_back(const_cast<char*>(c.role));
            if (std::strcmp(c.role, "strat") == 0) {
                std::snprintf(seat_arg, sizeof seat_arg, "%d", c.seat);
                av.push_back(const_cast<char*>("--seat"));
                av.push_back(seat_arg);
            }
            av.push_back(nullptr);
            execv(exe, av.data());
            std::fprintf(stderr, "[mp] exec %s failed: %s\n", c.role, std::strerror(errno));
            _exit(127);
        }
        c.pid = pid;
        c.state = pitlane::kGwStarting;
        c.spawned_us = mono_ms();
        c.restart_after = false;
        c.stop_deadline_us = 0;
        report(c, c.state);
        return true;
    };

    auto reap = [&]() {
        for (;;) {
            int status = 0;
            const pid_t got = ::waitpid(-1, &status, WNOHANG);
            if (got <= 0) return;
            Child* who = nullptr;
            for (int i = 0; i < n_kids; ++i) {
                if (kids[i].pid == got) who = &kids[i];
            }
            if (!who) continue;
            who->pid = -1;
            who->spawned_us = 0;
            who->stop_deadline_us = 0;
            const bool operator_stop = who->operator_stop;
            const bool wants_restart = who->restart_after;
            who->operator_stop = false;
            who->restart_after = false;
            const bool clean = WIFEXITED(status) && WEXITSTATUS(status) == 0;
            if (operator_stop) {
                // The operator asked for this exit. Keep the desk up and stay
                // stopped until a later Start arrives.
                who->state = pitlane::kGwStopped;
                report(*who, who->state);
                std::fprintf(stderr, "[mp] %s stopped by operator status=%d\n", who->role, status);
                continue;
            }
            if (wants_restart) {
                who->state = pitlane::kGwStopped;
                report(*who, who->state);
                if (!shutting_down && !spawn(*who)) {
                    who->state = pitlane::kGwFailed;
                    report(*who, who->state);
                }
                std::fprintf(stderr, "[mp] %s restarted by operator status=%d\n", who->role, status);
                continue;
            }
            std::fprintf(stderr, "[mp] %s exited status=%d%s\n", who->role, status, clean ? " (ok)" : "");
            if (shutting_down) continue;
            who->state = clean ? pitlane::kGwStopped : pitlane::kGwFailed;
            report(*who, who->state);
            if (!restart) {
                shutting_down = true;
                rc = 1;
                break;
            }
            const int shift = who->restarts < 6 ? who->restarts : 6;
            const int delay = 500 * (1 << shift);
            ++who->restarts;
            std::fprintf(stderr, "[mp] restarting %s in %dms\n", who->role, delay);
            if (!sleep_interruptible(delay)) break;
            if (!spawn(*who)) {
                shutting_down = true;
                rc = 1;
                break;
            }
            std::fprintf(stderr, "[mp] %s restarted pid=%d\n", who->role, static_cast<int>(who->pid));
        }
    };

    // Ignore a start/stop left on the board by a previous supervisor run: only a
    // command issued after this supervisor started should move a child.
    for (int i = 0; i < n_kids; ++i) {
        trading_mp::GwCmdShare c{};
        kids[i].seen = share->gw_cmds.find(kids[i].name, c) ? c.seq : 0;
    }

    // Install handlers before the first fork: exec resets them in the children,
    // and a signal during startup then still reaches the shutdown path.
    g_supervisor_stop = 0;
    ::signal(SIGINT, on_signal);
    ::signal(SIGTERM, on_signal);
    ::signal(SIGCHLD, SIG_DFL);

    for (int i = 0; i < n_kids; ++i) {
        if (spawn(kids[i])) continue;
        for (int k = 0; k < n_kids; ++k) {
            if (kids[k].pid > 0) ::kill(kids[k].pid, SIGTERM);
        }
        pitlane::map_release(&share_map);
        return 1;
    }
    std::printf("[mp] supervisor: md=%d engine=%d td=%d", static_cast<int>(kids[0].pid),
                static_cast<int>(kids[1].pid), static_cast<int>(kids[2].pid));
    if (collector_host) std::printf(" collector-host=%d", static_cast<int>(kids[3].pid));
    for (int i = strat_at; i < n_kids; ++i)
        std::printf(" strat%d=%d", kids[i].seat, static_cast<int>(kids[i].pid));
    std::printf(" desk=%s\n", desk_path);
    std::fflush(stdout);

    int64_t last_report_us = 0;
    while (!g_supervisor_stop) {
        const int64_t now = mono_ms();
        for (int i = 0; i < n_kids; ++i) {
            Child& c = kids[i];
            uint8_t action = 0;
            if (mp_gw_cmd(share, c.name, c.seen, action)) {
                if (action == 2) {
                    // Restart: stop now and let the reap path spawn the replacement.
                    if (c.pid > 0) {
                        ::kill(c.pid, SIGTERM);
                        c.operator_stop = false;
                        c.restart_after = true;
                        c.stop_deadline_us = now + 10000;
                        std::fprintf(stderr, "[mp] operator restart %s pid=%d\n", c.role,
                                     static_cast<int>(c.pid));
                    } else if (!shutting_down && !spawn(c)) {
                        c.state = pitlane::kGwFailed;
                        report(c, c.state);
                    }
                } else if (action == 1) {
                    // A start on a running role is a no-op, so a double click
                    // does not replace a healthy process.
                    if (c.pid <= 0 && !shutting_down && !spawn(c)) {
                        c.state = pitlane::kGwFailed;
                        report(c, c.state);
                    }
                } else if (c.pid > 0) {
                    ::kill(c.pid, SIGTERM);
                    c.operator_stop = true;
                    c.restart_after = false;
                    c.stop_deadline_us = now + 10000;
                    std::fprintf(stderr, "[mp] operator stop %s pid=%d\n", c.role, static_cast<int>(c.pid));
                } else {
                    c.state = pitlane::kGwStopped;
                    report(c, c.state);
                }
            }
            // A role that ignores SIGTERM cannot block a restart forever.
            if (c.pid > 0 && c.stop_deadline_us > 0 && now >= c.stop_deadline_us) {
                std::fprintf(stderr, "[mp] kill %s pid=%d\n", c.role, static_cast<int>(c.pid));
                ::kill(c.pid, SIGKILL);
            }
            // `starting` is only the first second; after that the process is up
            // as far as the supervisor can tell.
            if (c.pid > 0 && c.state == pitlane::kGwStarting && now - c.spawned_us > 1000) {
                c.state = pitlane::kGwRunning;
                report(c, c.state);
            }
        }
        // Refresh once a second so a console that joins late sees every row and
        // a stale row from a hard-killed run ages out instead of looking live.
        if (now - last_report_us >= 1000) {
            last_report_us = now;
            for (int i = 0; i < n_kids; ++i) {
                const Child& c = kids[i];
                if (c.pid > 0) report(c, c.state);
            }
        }
        reap();
        if (shutting_down) break;
        timespec ts{0, 50000000};
        nanosleep(&ts, nullptr);
    }

    shutting_down = true;
    for (int i = 0; i < n_kids; ++i) {
        if (kids[i].pid > 0) ::kill(kids[i].pid, SIGTERM);
    }
    const int64_t deadline = mono_ms() + 10000;
    for (;;) {
        bool alive = false;
        for (int i = 0; i < n_kids; ++i) {
            Child& c = kids[i];
            if (c.pid <= 0) continue;
            int status = 0;
            const pid_t r = waitpid(c.pid, &status, WNOHANG);
            if (r == c.pid) {
                c.pid = -1;
            } else {
                alive = true;
            }
        }
        if (!alive) break;
        if (mono_ms() > deadline) {
            for (int i = 0; i < n_kids; ++i) {
                if (kids[i].pid > 0) ::kill(kids[i].pid, SIGKILL);
            }
            for (int i = 0; i < n_kids; ++i) {
                if (kids[i].pid <= 0) continue;
                int status = 0;
                (void)waitpid(kids[i].pid, &status, 0);
                kids[i].pid = -1;
            }
            break;
        }
        timespec ts{0, 50000000};
        nanosleep(&ts, nullptr);
    }
    for (int i = 0; i < n_kids; ++i) {
        kids[i].pid = -1;
        kids[i].state = pitlane::kGwStopped;
        report(kids[i], kids[i].state);
    }
    std::printf("[mp] supervisor stopped\n");
    pitlane::map_release(&share_map);
    return rc;
}

}  // namespace trading_mp
