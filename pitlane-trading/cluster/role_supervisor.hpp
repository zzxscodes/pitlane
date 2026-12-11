#pragma once

// Host-side role supervisor for a consensus cluster node.
//
// The consensus daemon calls tick() on its main loop. Each tick watches
// <work_dir>/cluster_roles.conf and the local gateways.conf/accounts.conf:
//
//   * every declared role becomes one child process launched as
//     `pitlane_trading --role <role> [--gw-id <id>] [--seat N]
//      --cluster <cluster.conf> --ops-conf <ops> <sys.conf>`;
//   * the gateway rows and accounts are read on this host, so a gateway role
//     changed in gateways.conf is restarted and an added gateway row spawns a
//     role only after its manifest row names it;
//   * operator start/stop/restart commands travel on the shared command board
//     (the console writes there; the cluster mesh forwards them to this host);
//   * the process state and pid are published as shared-board rows, so every
//     console in the cluster sees the same process inventory whichever machine
//     hosts it.
//
// A role without a manifest row is never touched: a deployment that starts its
// roles by hand (or via systemd) keeps working exactly as before.

#include "../mp_share.hpp"
#include "../local_gateways.hpp"
#include "config.hpp"
#include "roles_conf.hpp"

#include "pitlane/ops/accounts.hpp"
#include "pitlane/ops/gateway.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <signal.h>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace trading_cluster {

class RoleSupervisor {
public:
    struct Child {
        RoleSpec spec{};
        char key[32]{};
        char cmd_name[32]{};
        pid_t pid{-1};
        uint8_t state{0};  // pitlane::kGwStopped
        uint32_t seen{0};
        uint32_t cmd_seq{0};
        bool supervised{true};
        bool operator_stop{false};
        bool restart_after{false};
        bool retired{false};
        int restarts{0};
        int64_t spawned_us{0};
        int64_t stop_deadline_us{0};
        int64_t retry_at_us{0};
        int64_t healthy_us{0};
        bool configured{true};
        uint8_t gw_kind{0};
        uint32_t gw_acct{0};
        char gw_sig[256]{};
        bool auto_start{true};
        uint8_t reported_state{0xff};
        uint64_t reported_pid{0};
        int64_t last_report_us{0};
    };

    bool init(const ClusterCfg& cfg, const char* cluster_conf, const char* sys_conf, const char* ops_conf,
              const char* trading_bin, const char* roles_conf, const char* work_dir) {
        cfg_node_ = cfg.node;
        auto_str(trading_bin_, sizeof trading_bin_, trading_bin);
        auto_str(sys_conf_, sizeof sys_conf_, sys_conf);
        auto_str(ops_conf_, sizeof ops_conf_, ops_conf);
        auto_str(cluster_conf_, sizeof cluster_conf_, cluster_conf);
        auto_str(work_dir_, sizeof work_dir_, work_dir);
        if (roles_conf && roles_conf[0]) {
            auto_str(roles_conf_, sizeof roles_conf_, roles_conf);
        } else if (work_dir_[0]) {
            std::snprintf(roles_conf_, sizeof roles_conf_, "%s/cluster_roles.conf", work_dir_);
        }
        if (!gw_path_[0] && ops_conf_[0]) {
            trading_ops::conf_sibling(ops_conf_, "gateways.conf", gw_path_, sizeof gw_path_);
            trading_ops::conf_sibling(ops_conf_, "accounts.conf", acc_path_, sizeof acc_path_);
        }
        (void)trading_mp::file_stamp(gw_path_, gw_stamp_);
        (void)trading_mp::file_stamp(acc_path_, acc_stamp_);
        reload_gateways();
        return true;
    }

    // Watches manifests and gateway changes, advances child lifecycle and
    // publishes rows. `now_us` is wall-clock microseconds, like mp_wall_us().
    void tick(int64_t now_us, trading_mp::MpShare* share) {
        share_ = share;
        if (now_us <= 0) now_us = trading_mp::mp_wall_us();
        if (now_us - last_manifest_check_us_ >= 100000) {
            last_manifest_check_us_ = now_us;
            trading_mp::FileStamp fs{};
            const bool exists = trading_mp::file_stamp(roles_conf_, fs);
            if ((exists && (!have_manifest_stamp_ || !trading_mp::same_stamp(fs, manifest_stamp_))) ||
                (!exists && have_manifest_stamp_)) {
                have_manifest_stamp_ = exists;
                manifest_stamp_ = fs;
                reload_manifest();
            }
        }
        if (now_us - last_gw_check_us_ >= 100000) {
            last_gw_check_us_ = now_us;
            trading_mp::FileStamp s{};
            if (trading_mp::file_stamp(gw_path_, s) && !trading_mp::same_stamp(s, gw_stamp_)) {
                gw_stamp_ = s;
                reload_gateways();
                for (Child& c : children_) refresh_gateway_child(c, now_us, true);
            }
            if (trading_mp::file_stamp(acc_path_, s) && !trading_mp::same_stamp(s, acc_stamp_)) {
                acc_stamp_ = s;
                reload_gateways();
                for (Child& c : children_) refresh_gateway_child(c, now_us, false);
            }
        }
        reap(now_us);
        for (Child& c : children_) {
            if (c.retired) continue;
            refresh_runtime_name(c);
            // A child that stayed healthy for a while resets its crash backoff.
            if (c.pid > 0 && c.healthy_us > 0 && now_us - c.healthy_us > 30000000) c.restarts = 0;
            // A scheduled retry after an unexpected exit becomes a fresh spawn.
            if (c.pid <= 0 && c.retry_at_us > 0 && now_us >= c.retry_at_us && !c.operator_stop && c.auto_start &&
                c.configured) {
                c.retry_at_us = 0;
                if (!spawn(c, now_us)) {
                    c.state = 3;  // kGwFailed
                    report(c, now_us, true);
                }
            }
            if (c.supervised && share_) {
                uint8_t action = 0;
                if (trading_mp::mp_gw_cmd(share_, c.cmd_name, c.seen, action)) {
                    if (action == 2) {
                        if (c.pid > 0) {
                            ::kill(c.pid, SIGTERM);
                            c.operator_stop = false;
                            c.restart_after = true;
                            c.stop_deadline_us = now_us + 10000000;
                        } else if (c.configured && !spawn(c, now_us)) {
                            c.state = 3;
                            report(c, now_us, true);
                        }
                    } else if (action == 1) {
                        if (c.operator_stop) {
                            c.restart_after = true;
                        } else if (c.pid <= 0 && !shutting_down_ && c.configured && !spawn(c, now_us)) {
                            c.state = 3;
                            report(c, now_us, true);
                        }
                    } else if (c.pid > 0) {
                        ::kill(c.pid, SIGTERM);
                        c.operator_stop = true;
                        c.restart_after = false;
                        c.stop_deadline_us = now_us + 10000000;
                    } else {
                        c.state = 0;
                        report(c, now_us, true);
                    }
                }
            }
            if (c.pid > 0 && c.stop_deadline_us > 0 && now_us >= c.stop_deadline_us) {
                ::kill(c.pid, SIGKILL);
            }
            if (c.pid > 0 && c.state == 1 && c.spawned_us > 0 && now_us - c.spawned_us > 1000000) {
                c.state = 2;
                c.healthy_us = now_us;
                report(c, now_us, true);
            }
            // Periodic republish so a console that joins late sees every row.
            // Running gateway roles publish their own live row; the supervisor
            // only fills the stopped/starting/failed states for them.
            const bool gateway = role_is_gateway(c.spec);
            if (now_us - c.last_report_us >= 1000000) {
                if (!gateway || c.state != 2) report(c, now_us, false);
            }
        }
        // Drop children that were removed from the manifest and have exited.
        for (std::size_t i = 0; i < children_.size();) {
            if (children_[i].retired && children_[i].pid <= 0)
                children_.erase(children_.begin() + static_cast<std::ptrdiff_t>(i));
            else
                ++i;
        }
    }

    void shutdown() {
        shutting_down_ = true;
        for (Child& c : children_) {
            if (c.pid > 0) ::kill(c.pid, SIGTERM);
        }
        const int64_t deadline = trading_mp::mp_wall_us() + 10000000;
        for (;;) {
            bool alive = false;
            for (Child& c : children_) {
                if (c.pid <= 0) continue;
                int status = 0;
                const pid_t r = ::waitpid(c.pid, &status, WNOHANG);
                if (r == c.pid) {
                    c.pid = -1;
                } else {
                    alive = true;
                }
            }
            if (!alive) break;
            if (trading_mp::mp_wall_us() > deadline) {
                for (Child& c : children_) {
                    if (c.pid > 0) ::kill(c.pid, SIGKILL);
                }
                for (Child& c : children_) {
                    if (c.pid <= 0) continue;
                    int status = 0;
                    (void)::waitpid(c.pid, &status, 0);
                    c.pid = -1;
                }
                break;
            }
            timespec ts{0, 20000000};
            nanosleep(&ts, nullptr);
        }
        for (Child& c : children_) {
            if (c.retired) continue;
            c.state = 0;
            report(c, trading_mp::mp_wall_us(), true);
        }
        children_.clear();
    }

    int child_count() const noexcept { return static_cast<int>(children_.size()); }

private:
    static void auto_str(char* dst, std::size_t cap, const char* src) noexcept {
        if (!dst || cap == 0) return;
        std::snprintf(dst, cap, "%s", src ? src : "");
    }

    void reload_gateways() {
        (void)gwr_.load(gw_path_);
        (void)ar_.load(acc_path_);
    }

    void reload_manifest() {
        std::string text;
        std::vector<RoleSpec> specs;
        if (have_manifest_stamp_) {
            if (!roles_conf_load_text(roles_conf_, text, specs)) specs.clear();
        }
        // Retire existing children whose manifest row disappeared, and update or
        // revive matching ones.
        for (Child& c : children_) {
            bool found = false;
            for (const RoleSpec& s : specs) {
                if (role_same_identity(c.spec, s)) {
                    found = true;
                    break;
                }
            }
            if (found) continue;
            if (c.pid > 0) {
                ::kill(c.pid, SIGTERM);
                c.operator_stop = true;
                c.restart_after = false;
                c.retired = true;
                c.stop_deadline_us = trading_mp::mp_wall_us() + 10000000;
            } else {
                c.retired = true;
                c.state = 0;
            }
            std::fprintf(stderr, "[cluster] role %s removed from manifest\n", c.key);
        }
        for (const RoleSpec& s : specs) {
            if (!s.enabled) continue;
            Child* match = nullptr;
            for (Child& c : children_) {
                if (role_same_identity(c.spec, s)) {
                    match = &c;
                    break;
                }
            }
            if (!match) {
                Child c{};
                c.spec = s;
                role_spec_key(s, c.key, sizeof c.key);
                role_runtime_name(s, cfg_node_, c.cmd_name, sizeof c.cmd_name);
                c.supervised = !role_is_gateway(s) || role_keyed_by_gateway(s);
                c.auto_start = s.auto_start;
                c.seen = 0;
                if (share_) {
                    trading_mp::GwCmdShare old{};
                    c.seen = share_->gw_cmds.find(c.cmd_name, old) ? old.seq : 0;
                }
                refresh_gateway_child(c, trading_mp::mp_wall_us(), false, true);
                children_.push_back(c);
                Child& back = children_.back();
                if (back.auto_start && back.configured) {
                    if (!spawn(back, trading_mp::mp_wall_us())) {
                        back.state = 3;
                        report(back, trading_mp::mp_wall_us(), true);
                    }
                } else {
                    back.state = 0;
                    report(back, trading_mp::mp_wall_us(), true);
                }
                std::fprintf(stderr, "[cluster] role %s added%s\n", back.key,
                             back.configured ? "" : " (gateway not configured yet)");
                continue;
            }
            if (match->retired) {
                match->retired = false;
                match->operator_stop = false;
                match->restart_after = false;
                match->retry_at_us = 0;
            }
            const bool changed = !role_same_launch(match->spec, s);
            const bool was_auto = match->auto_start;
            match->spec = s;
            match->supervised = !role_is_gateway(s) || role_keyed_by_gateway(s);
            match->auto_start = s.auto_start;
            role_runtime_name(s, cfg_node_, match->cmd_name, sizeof match->cmd_name);
            refresh_gateway_child(*match, trading_mp::mp_wall_us(), false);
            if (changed && match->pid > 0 && !shutting_down_) {
                ::kill(match->pid, SIGTERM);
                match->operator_stop = false;
                match->restart_after = true;
                match->stop_deadline_us = trading_mp::mp_wall_us() + 10000000;
            } else if (changed && match->pid <= 0 && match->auto_start && match->configured && !match->operator_stop) {
                match->state = 0;
                if (!spawn(*match, trading_mp::mp_wall_us())) {
                    match->state = 3;
                    report(*match, trading_mp::mp_wall_us(), true);
                }
            } else if (was_auto && !s.auto_start && match->pid > 0) {
                ::kill(match->pid, SIGTERM);
                match->operator_stop = true;
                match->restart_after = false;
                match->stop_deadline_us = trading_mp::mp_wall_us() + 10000000;
            }
        }
    }

    void refresh_runtime_name(Child& c) {
        char next[32]{};
        role_runtime_name(c.spec, cfg_node_, next, sizeof next);
        if (std::strcmp(next, c.cmd_name) != 0) std::snprintf(c.cmd_name, sizeof c.cmd_name, "%s", next);
    }

    // Reads the effective gateway row on this host. A changed gateway spec while
    // the role is running restarts it so the new adapter/account/conf takes
    // effect; a missing row keeps the role stopped until the row is added.
    void refresh_gateway_child(Child& c, int64_t now, bool restart_on_change, bool initial = false) {
        if (!role_is_gateway(c.spec)) {
            c.configured = true;
            return;
        }
        char kind_adapter[24]{};
        char conf[256]{};
        char acct_tok[24]{};
        uint32_t acct_num = 0;
        bool exists = true;
        if (role_keyed_by_gateway(c.spec)) {
            const int gi = gwr_.index_of(c.spec.gw);
            if (gi < 0) {
                exists = false;
            } else {
                const pitlane::GwSpec& sp = gwr_.spec(gi);
                c.gw_kind = sp.kind;
                std::snprintf(kind_adapter, sizeof kind_adapter, "%s", sp.adapter);
                std::snprintf(acct_tok, sizeof acct_tok, "%s", sp.acct);
                acct_num = ar_.resolve(sp.acct);
                if (acct_num == 0) acct_num = static_cast<uint32_t>(std::strtoul(sp.acct, nullptr, 10));
                std::snprintf(conf, sizeof conf, "%s", sp.conf);
                c.auto_start = c.spec.auto_start;
            }
        } else {
            c.gw_kind = std::strcmp(c.spec.role, "md") == 0 ? 0 : (std::strcmp(c.spec.role, "td") == 0 ? 1 : 2);
            if (ar_.count() > 0) acct_num = ar_.spec(0).num;
        }
        c.configured = exists;
        if (!exists) {
            if (c.pid > 0) {
                ::kill(c.pid, SIGTERM);
                c.operator_stop = false;
                c.restart_after = false;
                c.stop_deadline_us = now + 10000000;
            }
            c.state = 0;
            return;
        }
        c.gw_acct = acct_num;
        char sig[256];
        std::snprintf(sig, sizeof sig, "%u|%s|%s|%s|%s", static_cast<unsigned>(c.gw_kind), kind_adapter, acct_tok,
                      conf, c.spec.gw);
        const bool changed = c.gw_sig[0] && std::strcmp(c.gw_sig, sig) != 0;
        if (initial || !c.gw_sig[0]) std::snprintf(c.gw_sig, sizeof c.gw_sig, "%s", sig);
        if (!changed || !restart_on_change) return;
        std::snprintf(c.gw_sig, sizeof c.gw_sig, "%s", sig);
        if (c.pid > 0 && !shutting_down_) {
            ::kill(c.pid, SIGTERM);
            c.operator_stop = false;
            c.restart_after = true;
            c.stop_deadline_us = now + 10000000;
            std::fprintf(stderr, "[cluster] gateway %s config changed; restarting pid=%d\n", c.cmd_name,
                         static_cast<int>(c.pid));
        }
    }

    bool spawn(Child& c, int64_t now) {
        if (shutting_down_) return false;
        if (!trading_bin_[0] || !sys_conf_[0]) {
            std::fprintf(stderr, "[cluster] cannot launch %s: missing trading binary or system conf\n", c.cmd_name);
            c.state = 3;
            return false;
        }
        const pid_t pid = ::fork();
        if (pid < 0) {
            std::fprintf(stderr, "[cluster] fork %s: %s\n", c.cmd_name, std::strerror(errno));
            return false;
        }
        if (pid == 0) {
            // Child: isolate the terminal, set the work directory and supervisor
            // marker, then build argv without a shell.
            int fd = ::open("/dev/null", O_RDONLY);
            if (fd >= 0) {
                (void)::dup2(fd, 0);
                ::close(fd);
            }
            char log_path[700];
            std::snprintf(log_path, sizeof log_path, "%s/cluster-%s.log", work_dir_[0] ? work_dir_ : ".", c.cmd_name);
            fd = ::open(log_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
            if (fd >= 0) {
                (void)::dup2(fd, 1);
                (void)::dup2(fd, 2);
                ::close(fd);
            }
            if (work_dir_[0]) ::setenv("PITLANE_WORK_DIR", work_dir_, 1);
            ::setenv("PITLANE_MP_SUPERVISED", c.supervised ? "1" : "0", 1);
            // Optional K=V;K=V parameters from the manifest.
            if (c.spec.params[0]) {
                char copy[sizeof c.spec.params];
                std::snprintf(copy, sizeof copy, "%s", c.spec.params);
                for (char* tok = std::strtok(copy, ";"); tok; tok = std::strtok(nullptr, ";")) {
                    char* eq = std::strchr(tok, '=');
                    if (!eq || eq == tok || !eq[1]) continue;
                    *eq = 0;
                    ::setenv(tok, eq + 1, 1);
                }
            }
            std::vector<std::string> args;
            args.emplace_back(trading_bin_);
            args.emplace_back("--role");
            args.emplace_back(c.spec.role);
            if (c.spec.gw[0]) {
                args.emplace_back("--gw-id");
                args.emplace_back(c.spec.gw);
            }
            if (std::strcmp(c.spec.role, "strat") == 0) {
                char seat[16];
                std::snprintf(seat, sizeof seat, "%d", c.spec.seat);
                args.emplace_back("--seat");
                args.emplace_back(seat);
            }
            if (cluster_conf_[0]) {
                args.emplace_back("--cluster");
                args.emplace_back(cluster_conf_);
            }
            if (ops_conf_[0]) {
                args.emplace_back("--ops-conf");
                args.emplace_back(ops_conf_);
            }
            if (c.spec.args[0]) {
                std::vector<std::string> extra;
                roles_detail::tokenize(c.spec.args, extra);
                for (const std::string& a : extra) args.push_back(a);
            }
            args.emplace_back(sys_conf_);
            std::vector<char*> av;
            av.reserve(args.size() + 1);
            for (std::string& a : args) av.push_back(const_cast<char*>(a.c_str()));
            av.push_back(nullptr);
            ::execv(trading_bin_, av.data());
            ::_exit(127);
        }
        c.pid = pid;
        c.state = 1;  // starting
        c.spawned_us = now;
        c.healthy_us = 0;
        c.stop_deadline_us = 0;
        c.restart_after = false;
        c.retry_at_us = 0;
        report(c, now, true);
        return true;
    }

    void reap(int64_t now) {
        for (;;) {
            int status = 0;
            const pid_t got = ::waitpid(-1, &status, WNOHANG);
            if (got <= 0) return;
            Child* who = nullptr;
            for (Child& c : children_) {
                if (c.pid == got) who = &c;
            }
            if (!who) continue;
            who->pid = -1;
            who->spawned_us = 0;
            who->healthy_us = 0;
            who->stop_deadline_us = 0;
            if (who->retired) {
                who->state = 0;
                continue;
            }
            const bool was_stop = who->operator_stop;
            const bool wants_restart = who->restart_after;
            who->operator_stop = false;
            who->restart_after = false;
            if (was_stop) {
                who->state = 0;
                report(*who, now, true);
                if (wants_restart && !shutting_down_ && who->configured) {
                    if (!spawn(*who, now)) {
                        who->state = 3;
                        report(*who, now, true);
                    }
                }
                continue;
            }
            if (wants_restart) {
                who->state = 0;
                report(*who, now, true);
                if (!shutting_down_ && who->configured) {
                    if (!spawn(*who, now)) {
                        who->state = 3;
                        report(*who, now, true);
                    }
                }
                continue;
            }
            const bool clean = WIFEXITED(status) && WEXITSTATUS(status) == 0;
            std::fprintf(stderr, "[cluster] role %s exited status=%d%s\n", who->cmd_name, status,
                         clean ? " (ok)" : "");
            who->state = 3;
            report(*who, now, true);
            if (shutting_down_ || !who->configured) continue;
            const int shift = who->restarts < 5 ? who->restarts : 5;
            const int64_t delay = 500000ll * (1ll << shift);
            ++who->restarts;
            who->retry_at_us = now + delay;
            std::fprintf(stderr, "[cluster] restarting %s in %lldms\n", who->cmd_name,
                         static_cast<long long>(delay / 1000));
        }
    }

    void report(Child& c, int64_t now, bool force) {
        if (!share_) return;
        if (!force && now - c.last_report_us < 1000000) return;
        c.last_report_us = now;
        const uint64_t pid = static_cast<uint64_t>(c.pid > 0 ? c.pid : 0);
        if (role_is_gateway(c.spec)) {
            if (!role_keyed_by_gateway(c.spec)) return;
            if (c.state == c.reported_state && pid == c.reported_pid && c.state == 2) return;
            c.reported_state = c.state;
            c.reported_pid = pid;
            trading_mp::mp_gw_state(share_, c.spec.gw, c.gw_acct, c.gw_kind, c.state, 0, 0, 0, pid, sys_conf_);
            return;
        }
        // Non-gateway role rows are refreshed every second even when nothing
        // changed: the console ages out a role row that stops stamping.
        (void)force;
        c.reported_state = c.state;
        c.reported_pid = pid;
        trading_mp::mp_gw_state(share_, c.cmd_name, 0, static_cast<uint8_t>(pitlane::kGwRole), c.state, 0, 0, 0, pid,
                                sys_conf_);
    }

    int cfg_node_{0};
    char trading_bin_[512]{};
    char sys_conf_[512]{};
    char ops_conf_[512]{};
    char cluster_conf_[512]{};
    char roles_conf_[512]{};
    char work_dir_[512]{};
    char gw_path_[512]{};
    char acc_path_[512]{};
    trading_mp::FileStamp gw_stamp_{}, acc_stamp_{}, manifest_stamp_{};
    bool have_manifest_stamp_{false};
    int64_t last_manifest_check_us_{0};
    int64_t last_gw_check_us_{0};
    bool shutting_down_{false};
    trading_mp::MpShare* share_{nullptr};
    pitlane::GatewayRegistry gwr_{};
    pitlane::AccountRegistry ar_{};
    std::vector<Child> children_;
};

}  // namespace trading_cluster
