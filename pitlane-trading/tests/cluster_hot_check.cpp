// Cluster host-agent check: one consensus daemon supervises roles declared in
// <work_dir>/cluster_roles.conf, applies host configuration RPC writes, spawns
// hot-added gateway/role entries, restarts a gateway role when its gateways.conf
// row changes, and stops children on removal/shutdown.
//
// The test binary doubles as the fake role process: when invoked with
// `--role ...` it appends its argv and pid to <work_dir>/fake-roles.log and
// sleeps until signalled.

#include "../cluster/config.hpp"
#include "../cluster/daemon.hpp"
#include "../cluster/conf_rpc.hpp"
#include "../cluster/roles_conf.hpp"
#include "../mp_share.hpp"
#include "pitlane/desk/session.hpp"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <functional>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

int g_fails = 0;

void expect(bool cond, const char* what) {
    if (cond) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++g_fails;
}

std::string read_text(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return "";
    std::string out;
    char buf[4096];
    for (;;) {
        const std::size_t n = std::fread(buf, 1, sizeof buf, f);
        if (n == 0) break;
        out.append(buf, n);
    }
    std::fclose(f);
    return out;
}

void write_text(const std::string& path, const std::string& body) {
    char tmp[700];
    std::snprintf(tmp, sizeof tmp, "%s.tmp.%ld", path.c_str(), static_cast<long>(::getpid()));
    std::FILE* f = std::fopen(tmp, "wb");
    if (!f) return;
    std::fwrite(body.data(), 1, body.size(), f);
    std::fclose(f);
    ::rename(tmp, path.c_str());
}

bool wait_for(const std::function<bool()>& pred, int ms) {
    for (int i = 0; i < ms; i += 50) {
        if (pred()) return true;
        ::usleep(50000);
    }
    return pred();
}

int count_occurrences(const std::string& hay, const std::string& needle) {
    int n = 0;
    std::size_t pos = 0;
    while ((pos = hay.find(needle, pos)) != std::string::npos) {
        ++n;
        pos += needle.size();
    }
    return n;
}

std::vector<int> role_pids(const std::string& log, const std::string& marker) {
    std::vector<int> out;
    std::size_t pos = 0;
    while (pos < log.size()) {
        std::size_t end = log.find('\n', pos);
        if (end == std::string::npos) end = log.size();
        const std::string line = log.substr(pos, end - pos);
        pos = end + 1;
        if (line.find(marker) == std::string::npos) continue;
        int pid = 0;
        if (std::sscanf(line.c_str(), "pid=%d", &pid) == 1 && pid > 0) out.push_back(pid);
    }
    return out;
}

bool pid_alive(int pid) noexcept { return pid > 0 && ::kill(pid, 0) == 0; }

}  // namespace

int main(int argc, char** argv) {
    if (argc > 2 && std::strcmp(argv[1], "--role") == 0) {
        // Fake role child: record argv and pid, then sleep until signalled.
        const char* wd = std::getenv("PITLANE_WORK_DIR");
        char log_path[700];
        std::snprintf(log_path, sizeof log_path, "%s/fake-roles.log", wd && wd[0] ? wd : ".");
        std::FILE* f = std::fopen(log_path, "a");
        if (f) {
            std::fprintf(f, "pid=%d", static_cast<int>(::getpid()));
            for (int i = 1; i < argc; ++i) std::fprintf(f, " %s", argv[i]);
            std::fprintf(f, "\n");
            std::fclose(f);
        }
        for (;;) {
            timespec ts{0, 50000000};
            nanosleep(&ts, nullptr);
        }
    }

    char root[] = "/tmp/pitlane_cluster_hot_XXXXXX";
    if (!::mkdtemp(root)) {
        std::fprintf(stderr, "mkdtemp failed\n");
        return 1;
    }
    const std::string base = root;
    const std::string work = base + "/work";
    ::mkdir(work.c_str(), 0755);
    const std::string ops_conf = base + "/ops.conf";
    const std::string sys_conf = base + "/live.conf";
    const std::string cluster_conf = base + "/cluster.conf";
    const std::string gw_conf = base + "/gateways.conf";
    const std::string acc_conf = base + "/accounts.conf";
    const std::string instr_conf = base + "/instruments.conf";
    const std::string roles_conf = work + "/cluster_roles.conf";
    const std::string fake_log = work + "/fake-roles.log";

    write_text(ops_conf, "# ops\n");
    write_text(sys_conf, "mode = test\nadapter = paper\ninstruments = SYN1\nwork_dir = " + work + "\n");
    write_text(gw_conf,
               "gateway = paper-md md paper paper-live 1 test\n"
               "gateway = paper-td td paper paper-live 1 test\n");
    write_text(acc_conf, "account = paper-live PaperTest astock CNY 500000000000 test\n");
    write_text(instr_conf, "instrument = 1 astock CNY 100 1 0 23 lot=100 min_qty=100 gw=paper-td\n");
    write_text(roles_conf, "role = engine args=\"--web 18080\"\n");
    const uint16_t port = static_cast<uint16_t>(30000 + (::getpid() * 29) % 20000);
    char cbuf[512];
    std::snprintf(cbuf, sizeof cbuf,
                  "node = 0\nnodes = 1\nlisten = 127.0.0.1:%u\npeer0 = 127.0.0.1:%u\n"
                  "local_roles = engine\nelection_ms = 100\nheartbeat_ms = 30\n",
                  static_cast<unsigned>(port), static_cast<unsigned>(port));
    write_text(cluster_conf, cbuf);

    char exe[2048]{};
    const ssize_t en = ::readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (en > 0) exe[en] = 0;

    trading_cluster::ClusterCfg cfg{};
    cfg.node = 0;
    cfg.nodes = 1;
    pitlane::udp_addr("127.0.0.1", port, cfg.listen);
    cfg.peer[0] = cfg.listen;
    cfg.peer_ok[0] = 1;
    cfg.election_ms = 100;
    cfg.heartbeat_ms = 30;
    cfg.local_engine = true;
    std::snprintf(cfg.sys_conf, sizeof cfg.sys_conf, "%s", sys_conf.c_str());
    std::snprintf(cfg.ops_conf, sizeof cfg.ops_conf, "%s", ops_conf.c_str());
    std::snprintf(cfg.trading_bin, sizeof cfg.trading_bin, "%s", exe);
    std::snprintf(cfg.cluster_conf_path, sizeof cfg.cluster_conf_path, "%s", cluster_conf.c_str());
    std::snprintf(cfg.work_dir, sizeof cfg.work_dir, "%s", work.c_str());
    std::snprintf(cfg.roles_conf, sizeof cfg.roles_conf, "%s", roles_conf.c_str());

    pitlane::Account acct{};
    acct.work_dir = work;
    acct.desk_path = work + "/desk.bin";
    acct.flow_md_dir = work + "/flow_md/";
    acct.flow_td_dir = work + "/flow_td/";
    acct.log_path = work + "/wire.log";

    auto daemon = new trading_cluster::ClusterDaemon();
    if (!daemon->open(cfg, acct)) {
        std::fprintf(stderr, "daemon open failed\n");
        return 1;
    }
    std::atomic<bool> stop{false};
    std::thread th([&]() { (void)daemon->run(&stop); });

    // 1. Manifest-declared engine role is spawned with the cluster/ops/sys args.
    bool engine_started = wait_for([&]() {
        const std::string log = read_text(fake_log);
        if (log.find("--role engine") == std::string::npos) return false;
        const std::string want = " --cluster " + cluster_conf + " --ops-conf " + ops_conf + " --web 18080 " + sys_conf;
        return log.find(want) != std::string::npos;
    }, 5000);
    expect(engine_started, "manifest engine role spawned with cluster/ops/sys args");
    {
        char share_path[700];
        std::snprintf(share_path, sizeof share_path, "%s/mp_share.bin", work.c_str());
        pitlane::MapInfo smap{};
        trading_mp::MpShare* share = trading_mp::mp_share_open(share_path, false, &smap);
        expect(share != nullptr, "shared block attached");
        if (share) {
            bool row_ok = false;
            for (int i = 0; i < 100 && !row_ok; ++i) {
                trading_mp::GwShare rows[trading_mp::kGwCap];
                const int n = share->local_gw.snapshot(rows, trading_mp::kGwCap);
                for (int k = 0; k < n; ++k) {
                    if (std::strncmp(rows[k].id, "engine", sizeof rows[k].id) == 0 &&
                        rows[k].kind == static_cast<uint8_t>(pitlane::kGwRole) && rows[k].state == 2 &&
                        rows[k].bytes > 0)
                        row_ok = true;
                }
                if (!row_ok) ::usleep(50000);
            }
            expect(row_ok, "engine role row published running with pid");
            pitlane::map_release(&smap);
        }
    }

    // 2. Host config RPC fetch of gateways.conf and role manifest save.
    {
        char dir[600];
        trading_conf::rpc_dir(work.c_str(), dir, sizeof dir);
        trading_conf::rpc_mkdir(dir);
        auto do_rpc = [&](uint32_t seq, uint8_t op, uint8_t key, const std::string& text,
                          trading_conf::Rsp& rsp) -> bool {
            trading_conf::Req req{};
            std::memcpy(req.magic, trading_conf::kReqMagic, sizeof req.magic);
            req.op = op;
            req.key = key;
            req.seq = seq;
            req.node = 0;
            req.total = static_cast<uint32_t>(text.size());
            req.crc = trading_conf::crc_of(text.data(), static_cast<int>(text.size()));
            std::snprintf(req.id, sizeof req.id, "%s", "@host");
            req.len = static_cast<uint32_t>(text.size());
            if (!text.empty()) std::memcpy(req.text, text.data(), text.size());
            if (!trading_conf::write_req(dir, req)) return false;
            char rp[700];
            trading_conf::rsp_path(dir, seq, rp, sizeof rp);
            for (int i = 0; i < 120; ++i) {
                const int n = trading_conf::read_file(rp, reinterpret_cast<char*>(&rsp), static_cast<int>(sizeof rsp));
                if (n == static_cast<int>(sizeof rsp) && std::memcmp(rsp.magic, trading_conf::kRspMagic, 4) == 0 &&
                    rsp.seq == seq) {
                    ::unlink(rp);
                    return true;
                }
                ::usleep(50000);
            }
            return false;
        };
        trading_conf::Rsp rsp{};
        const bool fetched = do_rpc(101, trading_conf::kFetch, trading_conf::kHostGateways, "", rsp);
        expect(fetched && rsp.status == 0 && std::string(rsp.text, rsp.len).find("paper-md") != std::string::npos,
               "host RPC fetches gateways.conf");
        expect(std::strcmp(rsp.path, gw_conf.c_str()) == 0, "host RPC reports absolute gateway config path");

        // Hot-add a td gateway role and a strat role through the manifest RPC.
        std::string manifest =
            "role = engine args=\"--web 18080\"\n"
            "role = td gw=paper-td\n"
            "role = strat seat=0\n";
        const bool saved = do_rpc(102, trading_conf::kSave, trading_conf::kHostRoles, manifest, rsp);
        expect(saved && rsp.status == 0, "host RPC saves role manifest");
        expect(read_text(roles_conf) == manifest, "role manifest written on disk");
        bool roles_started = wait_for([&]() {
            const std::string log = read_text(fake_log);
            return log.find("--role td --gw-id paper-td") != std::string::npos &&
                   log.find("--role strat --seat 0") != std::string::npos;
        }, 5000);
        expect(roles_started, "hot-added td and strat roles spawned");

        const bool fetched_roles = do_rpc(103, trading_conf::kFetch, trading_conf::kHostRoles, "", rsp);
        expect(fetched_roles && std::string(rsp.text, rsp.len) == manifest, "host RPC fetches role manifest");
    }

    // 3. Updating the gateway row restarts the running gateway role.
    {
        const std::string before = read_text(fake_log);
        const int before_n = count_occurrences(before, "--role td --gw-id paper-td");
        write_text(gw_conf,
                   "gateway = paper-md md paper paper-live 1 test\n"
                   "gateway = paper-td td tape paper-live 1 test\n");
        const bool restarted = wait_for([&]() {
            return count_occurrences(read_text(fake_log), "--role td --gw-id paper-td") > before_n;
        }, 5000);
        expect(restarted, "gateway config update restarts that gateway role");
    }

    // 4. Removing the strat row from the manifest stops its child process.
    {
        const std::string log = read_text(fake_log);
        const std::vector<int> pids = role_pids(log, "--role strat --seat 0");
        expect(!pids.empty(), "strat child pid recorded");
        const std::string manifest = "role = engine args=\"--web 18080\"\nrole = td gw=paper-td\n";
        write_text(roles_conf, manifest);
        bool dead = wait_for([&]() {
            if (pids.empty()) return true;
            return !pid_alive(pids.back());
        }, 5000);
        expect(dead, "removed manifest role child terminates");
    }

    // 5. Daemon shutdown terminates every supervised child.
    {
        const std::string log = read_text(fake_log);
        const std::vector<int> engines = role_pids(log, "--role engine");
        const std::vector<int> tds = role_pids(log, "--role td --gw-id paper-td");
        stop.store(true, std::memory_order_release);
        if (th.joinable()) th.join();
        bool all_dead = true;
        for (int p : engines) if (pid_alive(p)) all_dead = false;
        if (tds.empty()) all_dead = false;
        for (int p : tds) if (pid_alive(p)) all_dead = false;
        expect(all_dead, "supervised children terminate on daemon shutdown");
    }
    daemon->close();
    delete daemon;

    if (g_fails) {
        std::fprintf(stderr, "%d cluster hot check(s) failed\n", g_fails);
        return 1;
    }
    std::printf("cluster hot: ok\n");
    return 0;
}
