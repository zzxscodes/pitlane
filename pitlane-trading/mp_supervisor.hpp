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
#include "roles/roles_host.hpp"
#include "local_gateways.hpp"

#include "pitlane/ops/gateway.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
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
    char gw_id[24]{};
    uint8_t gw_kind{0};
    uint32_t gw_acct{0};
    int gw_index{-1};
    uint8_t gw_env{0};
    char gw_acct_token[24]{};
    char gw_adapter[16]{};
    char gw_conf[256]{};
    bool is_gateway{false};
    bool retired{false};
    bool auto_start{true};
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

inline int64_t wall_us() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
}

inline const char* child_cmd_name(const Child& c) noexcept {
    return c.is_gateway && c.gw_id[0] ? c.gw_id : c.name;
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
                             bool signal_role, bool collector_host, const char* system_conf, int cluster_node,
                             const pitlane::PitConf* desk_conf = nullptr, int strategy_spawn = -1,
                             const char* ops_conf = nullptr, const pitlane::StratCfg& strat = pitlane::StratCfg{},
                             const char* conf_path = nullptr) {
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
    pitlane::Desk* desk = desk_open(desk_path, reset, &map, desk_conf);
    if (!desk) {
        std::fprintf(stderr, "[mp] desk %s open failed (use --reset-desk after a version change)\n", desk_path);
        return 1;
    }
    // The desk keeps the seat count it was formatted with. A conf edited without
    // --reset-desk must not fork seats the desk would refuse to attach.
    const uint32_t desk_seats = desk->seat_count;
    if (reset) (void)mp_share_reset(share_path);
    pitlane::MapInfo share_map{};
    MpShare* share = mp_share_open(share_path, true, &share_map);
    if (!share) {
        std::fprintf(stderr, "[mp] share %s open failed\n", share_path);
        return 1;
    }
    if (cluster_node > 0) share->cluster_node.store(static_cast<uint32_t>(cluster_node), std::memory_order_relaxed);
    LocalGwBridge bridge;
    if (!bridge.open(desk, share, acct, strat, ops_conf, system_conf)) {
        std::fprintf(stderr, "[mp] local gateway bridge open failed\n");
        pitlane::map_release(&share_map);
        pitlane::map_release(&map);
        return 1;
    }
    const bool have_bridge = true;
    // A fresh supervisor starts a fresh process set. Drop any seat rows left
    // by a previous run so a stale running row does not linger on the board.
    std::memset(share->seat_perf, 0, sizeof(share->seat_perf));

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

    // One engine plus either the historical single md/td pair or one process per
    // gateways.conf row in local multi-gateway mode. Strategy processes are
    // independent OS processes too: C++ seats can be forked here while Python
    // strategies attach their own configured seat lanes.
    const int seat_cap = static_cast<int>(desk_seats < 1 ? 1 : desk_seats);
    const int seats =
        strategy_remote ? (strategy_seats < 1
                               ? 1
                               : (strategy_seats > seat_cap ? seat_cap : strategy_seats))
                        : 0;
    Child kids[64]{};
    int n_kids = 0;
    char gw_conf_path[512]{};
    char acc_conf_path[512]{};
    const uint8_t want_env = strat.paper ? pitlane::kEnvTest : pitlane::kEnvLive;
    const auto add_kid = [&](const char* role, int seat) {
        Child& c = kids[n_kids++];
        c.role = role;
        c.seat = seat;
        c.pid = -1;
        child_name(c, cluster_node);
    };
    // The host runs the direct multi-gateway topology: one engine plus one
    // process per live md/td row in gateways.conf.
    add_kid("engine", 0);
    trading_ops::conf_sibling(ops_conf && ops_conf[0] ? ops_conf : "run/ops.conf", "gateways.conf", gw_conf_path,
                              sizeof gw_conf_path);
    trading_ops::conf_sibling(ops_conf && ops_conf[0] ? ops_conf : "run/ops.conf", "accounts.conf", acc_conf_path,
                              sizeof acc_conf_path);
    {
        pitlane::GatewayRegistry gwr;
        pitlane::AccountRegistry ar;
        const bool have_gw = gwr.load(gw_conf_path);
        const bool have_acc = ar.load(acc_conf_path);
        if (!have_gw) {
            std::fprintf(stderr, "[mp] %s missing or empty for gateway_processes=1\n", gw_conf_path);
        } else {
            for (int i = 0; i < gwr.count() && i < kLocalGwCap && n_kids < static_cast<int>(sizeof kids / sizeof kids[0]); ++i) {
                const pitlane::GwSpec& s = gwr.spec(i);
                if (s.kind != pitlane::kGwMd && s.kind != pitlane::kGwTd) continue;
                if (s.env_bit != want_env) continue;
                Child& c = kids[n_kids++];
                c = Child{};
                c.role = s.kind == pitlane::kGwMd ? "md" : "td";
                c.pid = -1;
                c.is_gateway = true;
                c.gw_kind = s.kind;
                c.gw_env = s.env_bit;
                c.gw_index = i;
                c.auto_start = s.auto_start;
                std::snprintf(c.name, sizeof c.name, "%s", s.id);
                std::snprintf(c.gw_id, sizeof c.gw_id, "%s", s.id);
                std::snprintf(c.gw_adapter, sizeof c.gw_adapter, "%s", s.adapter);
                std::snprintf(c.gw_conf, sizeof c.gw_conf, "%s", s.conf);
                std::snprintf(c.gw_acct_token, sizeof c.gw_acct_token, "%s", s.acct);
                uint32_t num = have_acc ? ar.resolve(s.acct) : 0;
                if (num == 0) num = static_cast<uint32_t>(std::strtoul(s.acct, nullptr, 10));
                c.gw_acct = num;
            }
        }
    }
    if (signal_role) add_kid("signal", 0);
    if (collector_host) add_kid("collector-host", 0);
    add_kid("app-host", 0);
    const int strat_at = n_kids;
    const int spawn_seats =
        seats <= 0 ? 0 : ((strategy_spawn >= 0 && strategy_spawn < seats) ? strategy_spawn : seats);
    for (int s = 0; s < spawn_seats; ++s) add_kid("strat", s);

    // The console reads these rows: pid in `bytes` for role rows, or the
    // gateway's own row for md/td processes, plus the system conf so it can
    // display and edit what the process actually reads.
    const auto report = [&](const Child& c, uint8_t state) {
        if (c.is_gateway) {
            mp_gw_state(share, c.gw_id, c.gw_acct, c.gw_kind, state, 0, 0, 0,
                        static_cast<uint64_t>(c.pid > 0 ? c.pid : 0), system_conf);
            return;
        }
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
            ::setenv("PITLANE_MP_SUPERVISED", "1", 1);
            char seat_arg[16];
            std::vector<char*> av;
            av.reserve(base.size() + 4);
            for (const std::string& s : base) av.push_back(const_cast<char*>(s.c_str()));
            av.push_back(const_cast<char*>("--role"));
            av.push_back(const_cast<char*>(c.role));
            if (c.is_gateway) {
                av.push_back(const_cast<char*>("--gw-id"));
                av.push_back(c.gw_id);
            } else if (std::strcmp(c.role, "strat") == 0) {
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

    // Hot gateway registry: the gateways.conf row order defines each shard
    // slot, so only in-place updates and appends are accepted while running.
    char known_ids[pitlane::GatewayRegistry::kMaxGateways][24]{};
    int known_n = 0;
    if (gw_conf_path[0]) {
        pitlane::GatewayRegistry rg;
        if (rg.load(gw_conf_path)) {
            known_n = rg.count() < pitlane::GatewayRegistry::kMaxGateways ? rg.count()
                                                                         : pitlane::GatewayRegistry::kMaxGateways;
            for (int i = 0; i < known_n; ++i) std::snprintf(known_ids[i], sizeof known_ids[i], "%s", rg.spec(i).id);
        }
    }
    FileStamp gw_stamp{}, acc_stamp{};
    (void)file_stamp(gw_conf_path, gw_stamp);
    (void)file_stamp(acc_conf_path, acc_stamp);
    int64_t last_conf_check_us = 0;
    const auto reconcile_gateways = [&]() {
        if (!gw_conf_path[0] || shutting_down) return;
        pitlane::GatewayRegistry ng;
        if (!ng.load(gw_conf_path)) return;
        pitlane::AccountRegistry ar;
        (void)ar.load(acc_conf_path);
        const int nn = ng.count() < pitlane::GatewayRegistry::kMaxGateways ? ng.count()
                                                                           : pitlane::GatewayRegistry::kMaxGateways;
        for (int i = 0; i < known_n && i < nn; ++i) {
            if (std::strcmp(known_ids[i], ng.spec(i).id) != 0) {
                std::fprintf(stderr, "[mp] gateways.conf reordered at %d (%s != %s); reload refused\n", i,
                             known_ids[i], ng.spec(i).id);
                return;
            }
        }
        bool have_collector_host = false;
        for (int i = 0; i < n_kids; ++i)
            if (strcmp(kids[i].role, "collector-host") == 0 && !kids[i].retired) have_collector_host = true;
        bool need_collector_host = false;
        for (int i = 0; i < nn; ++i) {
            const pitlane::GwSpec& sp = ng.spec(i);
            uint32_t num = ar.resolve(sp.acct);
            if (num == 0) num = static_cast<uint32_t>(std::strtoul(sp.acct, nullptr, 10));
            int k = -1;
            for (int j = 0; j < n_kids; ++j)
                if (kids[j].is_gateway && !kids[j].retired && kids[j].gw_index == i) k = j;
            if (i < known_n) {
                if (k < 0) continue;
                Child& c = kids[k];
                const bool spec_changed = c.gw_kind != sp.kind || std::strcmp(c.gw_adapter, sp.adapter) != 0 ||
                                          std::strcmp(c.gw_conf, sp.conf) != 0 ||
                                          c.gw_env != sp.env_bit || c.gw_acct != num;
                c.gw_kind = sp.kind;
                c.gw_env = sp.env_bit;
                c.gw_acct = num;
                c.auto_start = sp.auto_start;
                std::snprintf(c.gw_acct_token, sizeof c.gw_acct_token, "%s", sp.acct);
                std::snprintf(c.gw_adapter, sizeof c.gw_adapter, "%s", sp.adapter);
                std::snprintf(c.gw_conf, sizeof c.gw_conf, "%s", sp.conf);
                if (spec_changed && c.pid > 0 && !shutting_down) {
                    ::kill(c.pid, SIGTERM);
                    c.operator_stop = false;
                    c.restart_after = true;
                    c.stop_deadline_us = mono_ms() + 10000;
                    std::fprintf(stderr, "[mp] gateway %s config changed; restarting pid=%d\n", c.gw_id,
                                 static_cast<int>(c.pid));
                }
            } else {
                if (sp.kind == pitlane::kGwCollector) {
                    if (sp.env_bit == want_env) need_collector_host = true;
                    continue;
                }
                if (sp.kind != pitlane::kGwMd && sp.kind != pitlane::kGwTd) continue;
                if (sp.env_bit != want_env) continue;
                if (n_kids >= static_cast<int>(sizeof kids / sizeof kids[0])) {
                    std::fprintf(stderr, "[mp] gateway child table full; %s not spawned\n", sp.id);
                    continue;
                }
                Child& c = kids[n_kids++];
                c = Child{};
                c.role = sp.kind == pitlane::kGwMd ? "md" : "td";
                c.pid = -1;
                c.is_gateway = true;
                c.gw_kind = sp.kind;
                c.gw_env = sp.env_bit;
                c.gw_index = i;
                c.auto_start = sp.auto_start;
                std::snprintf(c.name, sizeof c.name, "%s", sp.id);
                std::snprintf(c.gw_id, sizeof c.gw_id, "%s", sp.id);
                std::snprintf(c.gw_adapter, sizeof c.gw_adapter, "%s", sp.adapter);
                std::snprintf(c.gw_conf, sizeof c.gw_conf, "%s", sp.conf);
                std::snprintf(c.gw_acct_token, sizeof c.gw_acct_token, "%s", sp.acct);
                c.gw_acct = num;
                trading_mp::GwCmdShare cmd{};
                c.seen = share->gw_cmds.find(child_cmd_name(c), cmd) ? cmd.seq : 0;
                std::fprintf(stderr, "[mp] gateway %s added at slot %d\n", sp.id, i);
                if (sp.auto_start) {
                    if (!spawn(c)) {
                        c.state = pitlane::kGwFailed;
                        report(c, c.state);
                    }
                } else {
                    c.state = pitlane::kGwStopped;
                    report(c, c.state);
                }
            }
        }
        for (int i = nn; i < known_n; ++i) {
            for (int j = 0; j < n_kids; ++j) {
                Child& c = kids[j];
                if (!c.is_gateway || c.retired || c.gw_index != i) continue;
                c.retired = true;
                if (c.pid > 0) {
                    ::kill(c.pid, SIGTERM);
                    c.operator_stop = true;
                    c.restart_after = false;
                    c.stop_deadline_us = mono_ms() + 10000;
                } else {
                    c.pid = -1;
                }
                std::fprintf(stderr, "[mp] gateway %s removed from config\n", c.gw_id);
            }
        }
        if (need_collector_host && !have_collector_host && n_kids < static_cast<int>(sizeof kids / sizeof kids[0])) {
            Child& c = kids[n_kids++];
            c = Child{};
            c.role = "collector-host";
            c.pid = -1;
            child_name(c, cluster_node);
            trading_mp::GwCmdShare cmd{};
            c.seen = share->gw_cmds.find(child_cmd_name(c), cmd) ? cmd.seq : 0;
            if (spawn(c)) report(c, c.state);
        }
        for (int i = 0; i < nn; ++i) std::snprintf(known_ids[i], sizeof known_ids[i], "%s", ng.spec(i).id);
        known_n = nn;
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
            if (who->retired) {
                who->state = pitlane::kGwStopped;
                continue;
            }
            const bool operator_stop = who->operator_stop;
            const bool wants_restart = who->restart_after;
            who->operator_stop = false;
            who->restart_after = false;
            const bool clean = WIFEXITED(status) && WEXITSTATUS(status) == 0;
            if (operator_stop) {
                // The operator asked for this exit. Keep the desk up and stay
                // stopped until a later Start arrives; a queued restart spawns
                // the replacement immediately.
                who->state = pitlane::kGwStopped;
                report(*who, who->state);
                std::fprintf(stderr, "[mp] %s stopped by operator status=%d\n", who->role, status);
                if (wants_restart && !shutting_down && !spawn(*who)) {
                    who->state = pitlane::kGwFailed;
                    report(*who, who->state);
                }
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
                if (who->is_gateway) {
                    std::fprintf(stderr, "[mp] gateway %s exited; host stays up for independent restart\n",
                                 who->gw_id);
                    continue;
                }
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
        kids[i].seen = share->gw_cmds.find(child_cmd_name(kids[i]), c) ? c.seq : 0;
    }

    // Install handlers before the first fork: exec resets them in the children,
    // and a signal during startup then still reaches the shutdown path.
    g_supervisor_stop = 0;
    ::signal(SIGINT, on_signal);
    ::signal(SIGTERM, on_signal);
    ::signal(SIGCHLD, SIG_DFL);

    for (int i = 0; i < n_kids; ++i) {
        if (kids[i].is_gateway && !kids[i].auto_start) {
            kids[i].state = pitlane::kGwStopped;
            continue;
        }
        if (spawn(kids[i])) continue;
        for (int k = 0; k < n_kids; ++k) {
            if (kids[k].pid > 0) ::kill(kids[k].pid, SIGTERM);
        }
        if (have_bridge) bridge.tick(wall_us());
        pitlane::map_release(&share_map);
        pitlane::map_release(&map);
        return 1;
    }
    std::printf("[mp] supervisor:");
    for (int i = 0; i < strat_at; ++i) std::printf(" %s=%d", kids[i].name, static_cast<int>(kids[i].pid));
    for (int i = strat_at; i < n_kids; ++i)
        std::printf(" strat%d=%d", kids[i].seat, static_cast<int>(kids[i].pid));
    std::printf(" desk=%s\n", desk_path);
    std::fflush(stdout);

    int64_t last_report_us = 0;
    while (!g_supervisor_stop) {
        const int64_t now = mono_ms();
        if (now - last_conf_check_us >= 100) {
            last_conf_check_us = now;
            FileStamp ns{};
            if (gw_conf_path[0] && file_stamp(gw_conf_path, ns) && !same_stamp(ns, gw_stamp)) {
                gw_stamp = ns;
                reconcile_gateways();
            }
            if (acc_conf_path[0] && file_stamp(acc_conf_path, ns) && !same_stamp(ns, acc_stamp)) {
                acc_stamp = ns;
                pitlane::AccountRegistry ar;
                if (ar.load(acc_conf_path)) {
                    for (int i = 0; i < n_kids; ++i) {
                        Child& c = kids[i];
                        if (!c.is_gateway || c.retired) continue;
                        const uint32_t num = ar.resolve(c.gw_acct_token);
                        if (num != 0) c.gw_acct = num;
                    }
                }
            }
        }
        for (int i = 0; i < n_kids; ++i) {
            Child& c = kids[i];
            if (c.retired) continue;
            uint8_t action = 0;
            if (mp_gw_cmd(share, child_cmd_name(c), c.seen, action)) {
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
                    // does not replace a healthy process. If the old process is
                    // still being stopped, remember the start for reap().
                    if (c.operator_stop) {
                        c.restart_after = true;
                    } else if (c.pid <= 0 && !shutting_down && !spawn(c)) {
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
        if (have_bridge) bridge.tick(wall_us());
        // Refresh once a second so a console that joins late sees every row and
        // a stale row from a hard-killed run ages out instead of looking live.
        if (now - last_report_us >= 1000) {
            last_report_us = now;
            for (int i = 0; i < n_kids; ++i) {
                const Child& c = kids[i];
                if (!c.retired && c.pid > 0) report(c, c.state);
            }
        }
        reap();
        if (shutting_down) break;
        // Control-plane polling only (process commands, UI boards, dynamic
        // subscriptions); hot quotes/orders/reports no longer traverse here.
        timespec ts{0, 2000000};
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
        if (kids[i].retired) continue;
        kids[i].pid = -1;
        kids[i].state = pitlane::kGwStopped;
        report(kids[i], kids[i].state);
    }
    std::printf("[mp] supervisor stopped\n");
    pitlane::map_release(&share_map);
    pitlane::map_release(&map);
    return rc;
}

}  // namespace trading_mp
