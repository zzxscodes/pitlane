// pitlane_consensus: one cross-host consensus and relay daemon per machine.
//
// It attaches to the same desk and shared block as the local trading roles and
// moves the configured edges over the replicated log. Run one per host:
//
//   ./build/pitlane_consensus --cluster conf/cluster.conf conf/live.conf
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

}  // namespace

int main(int argc, char** argv) {
    const char* cluster_path = nullptr;
    const char* conf_path = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--cluster") == 0 && i + 1 < argc) {
            cluster_path = argv[++i];
        } else if (std::strncmp(argv[i], "--", 2) != 0) {
            conf_path = argv[i];
        }
    }
    if (!cluster_path || !conf_path) {
        std::fprintf(stderr,
                     "usage: pitlane_consensus --cluster conf/cluster.conf conf/live.conf\n"
                     "       (conf/live.conf is the same trading conf the local roles use)\n");
        return 2;
    }

    pitlane::Account acct{};
    pitlane::StratCfg strat{};
    std::string err;
    if (!pitlane::load_account_conf(conf_path, acct, strat, err)) {
        std::fprintf(stderr, "load conf %s: %s\n", conf_path, err.c_str());
        return 2;
    }
    pitlane::apply_account_env(acct);
    pitlane::resolve_runtime_paths(acct);
    if (!ensure_dir(acct.work_dir.c_str())) {
        std::fprintf(stderr, "mkdir %s failed\n", acct.work_dir.c_str());
        return 2;
    }

    trading_cluster::ClusterCfg cfg{};
    if (!trading_cluster::cluster_conf_load(cluster_path, cfg, err)) {
        std::fprintf(stderr, "load cluster conf %s: %s\n", cluster_path, err.c_str());
        return 2;
    }

    trading_cluster::ClusterDaemon daemon;
    if (!daemon.open(cfg, acct)) return 1;

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    return daemon.run(&g_stop);
}
