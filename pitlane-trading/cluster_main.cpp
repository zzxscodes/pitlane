// pitlane_consensus: one cross-host consensus and relay daemon per machine.
//
// It attaches to the same desk and shared block as the local trading roles and
// moves the configured edges over the replicated log. Run one per host:
//
//   ./build/pitlane_consensus --cluster conf/cluster.conf \
//       [--ops-conf run/ops.conf] [--trading-bin ./build/pitlane_trading] \
//       [--roles-conf run/cluster_roles.conf] conf/live.conf
//
// Without a cluster conf the process refuses to start, because a daemon with no
// peers would silently duplicate a co-located desk.

#include "cluster/config.hpp"
#include "cluster/daemon.hpp"

#include "pitlane/desk/session.hpp"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace {

std::atomic<bool> g_stop{false};

void on_signal(int) {
    g_stop.store(true, std::memory_order_release);
}

bool ensure_dir(const char* path) {
    if (!path || !path[0]) return false;
    return ::mkdir(path, 0755) == 0 || errno == EEXIST;
}

// Resolves a conf path to an absolute path. Existing files go through
// realpath; a not-yet-created target (apps.conf on a fresh host) is anchored to
// the current directory instead of failing.
void to_abs(const char* path, char* out, std::size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!path || !path[0]) return;
    char real[4096]{};
    if (::realpath(path, real)) {
        std::snprintf(out, cap, "%s", real);
        return;
    }
    if (path[0] == '/') {
        std::snprintf(out, cap, "%s", path);
        return;
    }
    char cwd[2048]{};
    if (::getcwd(cwd, sizeof cwd)) {
        std::snprintf(out, cap, "%s/%s", cwd, path);
    } else {
        std::snprintf(out, cap, "%s", path);
    }
}

void self_dir(char* out, std::size_t cap) {
    out[0] = 0;
    char exe[2048]{};
    const ssize_t n = ::readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n <= 0) return;
    exe[n] = 0;
    char* slash = std::strrchr(exe, '/');
    if (!slash) return;
    *slash = 0;
    std::snprintf(out, cap, "%s", exe);
}

}  // namespace

int main(int argc, char** argv) {
    const char* cluster_path = nullptr;
    const char* conf_path = nullptr;
    const char* ops_arg = nullptr;
    const char* bin_arg = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--cluster") == 0 && i + 1 < argc) {
            cluster_path = argv[++i];
        } else if (std::strcmp(argv[i], "--ops-conf") == 0 && i + 1 < argc) {
            ops_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--trading-bin") == 0 && i + 1 < argc) {
            bin_arg = argv[++i];
        } else if (std::strncmp(argv[i], "--", 2) != 0) {
            conf_path = argv[i];
        }
    }
    if (!cluster_path || !conf_path) {
        std::fprintf(stderr,
                     "usage: pitlane_consensus --cluster conf/cluster.conf [--ops-conf FILE]\n"
                     "                         [--trading-bin FILE] conf/live.conf\n"
                     "       (conf/live.conf is the same trading conf the local roles use)\n");
        return 2;
    }

    std::string err;
    trading_cluster::ClusterCfg cfg{};
    if (!trading_cluster::cluster_conf_load(cluster_path, cfg, err)) {
        std::fprintf(stderr, "load cluster conf %s: %s\n", cluster_path, err.c_str());
        return 2;
    }
    // A cluster conf work_dir must also reach the role children, so apply it as
    // the same environment override the launcher uses when the caller did not
    // already set one.
    if (cfg.work_dir[0] && std::getenv("PITLANE_WORK_DIR") == nullptr) {
        ::setenv("PITLANE_WORK_DIR", cfg.work_dir, 1);
    }

    pitlane::Account acct{};
    pitlane::StratCfg strat{};
    if (!pitlane::load_account_conf(conf_path, acct, strat, err)) {
        std::fprintf(stderr, "load conf %s: %s\n", conf_path, err.c_str());
        return 2;
    }
    pitlane::apply_account_env(acct);
    // Anchor the work directory before deriving desk/share paths so the daemon,
    // its shared block and role children all name the same absolute directory.
    {
        char abs_work[2048]{};
        to_abs(acct.work_dir.c_str(), abs_work, sizeof abs_work);
        if (abs_work[0]) acct.work_dir = abs_work;
    }
    pitlane::resolve_runtime_paths(acct);
    if (!ensure_dir(acct.work_dir.c_str())) {
        std::fprintf(stderr, "mkdir %s failed\n", acct.work_dir.c_str());
        return 2;
    }
    if (cfg.work_dir[0]) {
        // The environment override above already made acct.work_dir match; keep
        // the daemon's own work_dir string identical and absolute.
        std::snprintf(cfg.work_dir, sizeof cfg.work_dir, "%s", acct.work_dir.c_str());
    }

    // Fill host paths used by the role supervisor and host-config RPC.
    to_abs(conf_path, cfg.sys_conf, sizeof cfg.sys_conf);
    to_abs(cluster_path, cfg.cluster_conf_path, sizeof cfg.cluster_conf_path);
    const char* ops_src = ops_arg ? ops_arg : (cfg.ops_conf[0] ? cfg.ops_conf : "run/ops.conf");
    to_abs(ops_src, cfg.ops_conf, sizeof cfg.ops_conf);
    if (!cfg.trading_bin[0]) {
        char dir[2048]{};
        self_dir(dir, sizeof dir);
        if (dir[0])
            std::snprintf(cfg.trading_bin, sizeof cfg.trading_bin, "%s/pitlane_trading", dir);
        else if (bin_arg)
            std::snprintf(cfg.trading_bin, sizeof cfg.trading_bin, "%s", bin_arg);
    }
    if (bin_arg) std::snprintf(cfg.trading_bin, sizeof cfg.trading_bin, "%s", bin_arg);
    if (cfg.trading_bin[0]) {
        char resolved[512]{};
        to_abs(cfg.trading_bin, resolved, sizeof resolved);
        std::snprintf(cfg.trading_bin, sizeof cfg.trading_bin, "%s", resolved);
    }
    // The role manifest always lives beside the node's work directory, so the
    // console and the daemon agree on one path without extra configuration.
    std::snprintf(cfg.roles_conf, sizeof cfg.roles_conf, "%s/cluster_roles.conf", acct.work_dir.c_str());

    trading_cluster::ClusterDaemon daemon;
    if (!daemon.open(cfg, acct)) return 1;

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    return daemon.run(&g_stop);
}
