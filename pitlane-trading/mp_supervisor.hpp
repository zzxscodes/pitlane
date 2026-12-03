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

#include "mp_share.hpp"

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
    pid_t pid;
    int restarts;
    int seat{0};  // strategy seat; ignored by md/engine/td
};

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
// first fork so every role attaches to one layout.
inline int run_mp_supervisor(int argc, char** argv, const char* exe, const pitlane::Account& acct,
                             bool reset, bool restart, bool strategy_remote, int strategy_seats,
                             bool collector_host) {
    using namespace supervisor_detail;
    if (::mkdir(acct.work_dir.c_str(), 0755) != 0 && errno != EEXIST) {
        std::fprintf(stderr, "[mp] work dir %s\n", acct.work_dir.c_str());
        return 2;
    }

    char share_path[600];
    std::snprintf(share_path, sizeof share_path, "%s/mp_share.bin", acct.work_dir.c_str());
    const char* desk_path = acct.desk_path.c_str();

    pitlane::MapInfo map{};
    if (!desk_open(desk_path, reset, &map)) {
        std::fprintf(stderr, "[mp] desk %s open failed (use --reset-desk after a version change)\n", desk_path);
        return 1;
    }
    pitlane::map_release(&map);
    if (reset) (void)mp_share_reset(share_path);
    pitlane::MapInfo share_map{};
    if (!mp_share_open(share_path, true, &share_map)) {
        std::fprintf(stderr, "[mp] share %s open failed\n", share_path);
        return 1;
    }
    pitlane::map_release(&share_map);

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
    // process agent that owns every collector on this machine.
    const int seats =
        strategy_remote ? (strategy_seats < 1
                               ? 1
                               : (strategy_seats > static_cast<int>(pitlane::kMaxStrategySeats)
                                      ? static_cast<int>(pitlane::kMaxStrategySeats)
                                      : strategy_seats))
                        : 0;
    Child kids[4 + pitlane::kMaxStrategySeats] = {{"md", -1, 0}, {"engine", -1, 0}, {"td", -1, 0}};
    int n_kids = 3;
    if (collector_host) {
        kids[n_kids].role = "collector-host";
        kids[n_kids].pid = -1;
        kids[n_kids].restarts = 0;
        ++n_kids;
    }
    const int strat_at = n_kids;
    for (int s = 0; s < seats; ++s) {
        kids[n_kids].role = "strat";
        kids[n_kids].pid = -1;
        kids[n_kids].restarts = 0;
        kids[n_kids].seat = s;
        ++n_kids;
    }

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
        return true;
    };

    // Install handlers before the first fork: exec resets them in the children,
    // and a signal during startup then still reaches the shutdown path.
    g_supervisor_stop = 0;
    ::signal(SIGINT, on_signal);
    ::signal(SIGTERM, on_signal);
    ::signal(SIGCHLD, SIG_DFL);

    for (int i = 0; i < n_kids; ++i) {
        if (!spawn(kids[i])) {
            for (int k = 0; k < n_kids; ++k) {
                if (kids[k].pid > 0) ::kill(kids[k].pid, SIGTERM);
            }
            return 1;
        }
    }
    std::printf("[mp] supervisor: md=%d engine=%d td=%d", static_cast<int>(kids[0].pid),
                static_cast<int>(kids[1].pid), static_cast<int>(kids[2].pid));
    if (collector_host) std::printf(" collector-host=%d", static_cast<int>(kids[3].pid));
    for (int i = strat_at; i < n_kids; ++i)
        std::printf(" strat%d=%d", kids[i].seat, static_cast<int>(kids[i].pid));
    std::printf(" desk=%s\n", desk_path);
    std::fflush(stdout);

    bool shutting_down = false;
    int rc = 0;
    while (!g_supervisor_stop) {
        int status = 0;
        const pid_t got = waitpid(-1, &status, WNOHANG);
        if (got > 0) {
            Child* who = nullptr;
            for (Child& c : kids) {
                if (c.pid == got) who = &c;
            }
            if (who) {
                who->pid = -1;
                const bool clean = WIFEXITED(status) && WEXITSTATUS(status) == 0;
                std::fprintf(stderr, "[mp] %s exited status=%d%s\n", who->role, status,
                             clean ? " (ok)" : "");
                if (!shutting_down) {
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
            }
        } else if (got < 0 && errno != EINTR) {
            break;
        }
        timespec ts{0, 50000000};
        nanosleep(&ts, nullptr);
    }

    shutting_down = true;
    for (Child& c : kids) {
        if (c.pid > 0) ::kill(c.pid, SIGTERM);
    }
    const int64_t deadline = mono_ms() + 10000;
    for (;;) {
        bool alive = false;
        for (Child& c : kids) {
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
            for (Child& c : kids) {
                if (c.pid > 0) ::kill(c.pid, SIGKILL);
            }
            for (Child& c : kids) {
                if (c.pid > 0) {
                    int status = 0;
                    (void)waitpid(c.pid, &status, 0);
                    c.pid = -1;
                }
            }
            break;
        }
        timespec ts{0, 50000000};
        nanosleep(&ts, nullptr);
    }
    std::printf("[mp] supervisor stopped\n");
    return rc;
}

}  // namespace trading_mp
