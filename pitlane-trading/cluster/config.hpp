#pragma once

// Configuration for one consensus daemon.
//
// The daemon runs beside the trading roles on the same host. `node` and the
// three peer addresses describe the cluster; the `*_in` / `*_out` flags decide
// which desk edges this host bridges to the replicated log. A co-located host
// leaves every flag off and the plain multi-process desk is unchanged.
//
// Keys use the same "name = value" shape as the trading confs. Unknown keys are
// ignored so the file can carry comments and future settings.

#include "pitlane/cluster/proto.hpp"
#include "pitlane/cluster/transport.hpp"
#include "pitlane/net/udp.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace trading_cluster {

struct ClusterCfg {
    int node{0};
    int nodes{3};
    pitlane::UdpAddr listen{};
    pitlane::UdpAddr peer[pitlane::cluster::kMaxNodes]{};
    uint8_t peer_ok[pitlane::cluster::kMaxNodes]{};

    // Desk edges. Exactly one host reads an edge and one host writes it; the
    // replicated log is the only path in between. `orders` is the engine ->
    // gateway execution edge (orders and option exercise/abandon notes);
    // strategy intents stay local to the engine host.
    bool order_in{false};
    bool order_out{false};
    bool report_in{false};
    bool report_out{false};
    bool sub_in{false};
    bool sub_out{false};

    // Quotes bypass the log.
    bool quote_in{false};
    bool quote_out{false};

    // Which roles this host runs. Used by the trading process to name the
    // right desk readers: a local peer keeps the in-process reader bit, a
    // remote peer goes through the relay reader instead.
    bool local_engine{true};
    bool local_td{true};
    bool local_md{true};
    // This host also runs the strategy process. It keeps the engine's quote
    // audience wide enough for the strategy reader and enables the report
    // mirror, without turning the strategy into an in-engine strategy.
    bool local_strat{false};
    // How many hosts run an engine. One engine may forward through any leader;
    // with several, each engine trades only while its own node leads, so two
    // books cannot both send intents.
    int engine_hosts{1};
    // Funding account a distributed engine should book. The engine host does
    // not load the broker adapter conf, so it cannot read `acct` there; zero
    // keeps the previous default. Every account in accounts.conf is bookable;
    // this value only names the console's default when several are configured.
    uint32_t account{0};

    // Gateway ids this host runs, comma separated. A trading host with several
    // counters names every id here so each one's start/stop reaches its own
    // client. Empty derives one id from the adapter conf and gateways.conf.
    char gateways[192]{};

    int64_t election_ms{300};
    int64_t heartbeat_ms{50};

    // Transport: `udp` (plain sockets) or `aeron`. The Aeron build is optional;
    // a host that asks for it must have been compiled with PITLANE_AERON.
    bool transport_aeron{false};
    char aeron_dir[256]{};
    int32_t aeron_stream{1001};

    // Optional work directory. Empty uses the account conf's work dir so the
    // daemon attaches to the same desk and shared block as the local roles.
    char work_dir[512]{};

    // Host paths used by the daemon's role supervisor and host-config RPC.
    // `sys_conf` is the live system conf the roles are launched with; `ops_conf`
    // locates gateways.conf/accounts.conf/instruments.conf/apps.conf; the roles
    // manifest defaults to <work_dir>/cluster_roles.conf. `trading_bin` defaults
    // to pitlane_trading beside the consensus binary.
    char sys_conf[512]{};
    char ops_conf[512]{};
    char trading_bin[512]{};
    char roles_conf[512]{};
    // Working directory the daemon was started in. Role children inherit it so
    // relative adapter conf paths resolve exactly as they do for a manual launch.
    char run_dir[512]{};
    // Path of this cluster conf file, passed to supervised role children.
    char cluster_conf_path[512]{};
};

namespace detail {

inline char* trim(char* s) noexcept {
    while (*s == ' ' || *s == '\t') ++s;
    if (!*s) return s;
    char* e = s + std::strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) --e;
    *e = 0;
    return s;
}

inline bool parse_bool(const char* v) noexcept {
    if (!v) return false;
    return std::strcmp(v, "1") == 0 || std::strcmp(v, "on") == 0 || std::strcmp(v, "true") == 0 ||
           std::strcmp(v, "yes") == 0;
}

}  // namespace detail

inline bool cluster_conf_load(const char* path, ClusterCfg& cfg, std::string& err) noexcept {
    err.clear();
    std::FILE* f = path && *path ? std::fopen(path, "rb") : nullptr;
    if (!f) {
        err = "open failed";
        return false;
    }
    char line[1024];
    while (std::fgets(line, sizeof line, f)) {
        char* s = detail::trim(line);
        if (!*s || *s == '#') continue;
        char* eq = std::strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        char* key = detail::trim(s);
        char* val = detail::trim(eq + 1);
        if (std::strcmp(key, "node") == 0) {
            cfg.node = std::atoi(val);
        } else if (std::strcmp(key, "nodes") == 0) {
            cfg.nodes = std::atoi(val);
        } else if (std::strcmp(key, "listen") == 0) {
            if (!pitlane::udp_parse(val, cfg.listen)) {
                err = "bad listen";
                std::fclose(f);
                return false;
            }
        } else if (std::strcmp(key, "local_roles") == 0) {
            cfg.local_engine = std::strstr(val, "engine") != nullptr;
            cfg.local_td = std::strstr(val, "td") != nullptr;
            cfg.local_md = std::strstr(val, "md") != nullptr;
            cfg.local_strat = std::strstr(val, "strat") != nullptr;
        } else if (std::strcmp(key, "transport") == 0) {
            const bool aeron = std::strcmp(val, "aeron") == 0;
            const bool udp = std::strcmp(val, "udp") == 0;
            if (!aeron && !udp) {
                err = "transport must be udp or aeron";
                std::fclose(f);
                return false;
            }
            cfg.transport_aeron = aeron;
        } else if (std::strcmp(key, "aeron_dir") == 0) {
            std::snprintf(cfg.aeron_dir, sizeof cfg.aeron_dir, "%s", val);
        } else if (std::strcmp(key, "aeron_stream") == 0) {
            cfg.aeron_stream = std::atoi(val);
        } else if (std::strcmp(key, "engine_hosts") == 0) {
            cfg.engine_hosts = std::atoi(val);
        } else if (std::strcmp(key, "account") == 0) {
            cfg.account = static_cast<uint32_t>(std::atoi(val));
        } else if (std::strcmp(key, "gateways") == 0 || std::strcmp(key, "gateway") == 0) {
            std::snprintf(cfg.gateways, sizeof cfg.gateways, "%s", val);
        } else if (std::strcmp(key, "election_ms") == 0) {
            cfg.election_ms = std::atoll(val);
        } else if (std::strcmp(key, "heartbeat_ms") == 0) {
            cfg.heartbeat_ms = std::atoll(val);
        } else if (std::strcmp(key, "work_dir") == 0) {
            std::snprintf(cfg.work_dir, sizeof cfg.work_dir, "%s", val);
        } else if (std::strcmp(key, "sys_conf") == 0) {
            std::snprintf(cfg.sys_conf, sizeof cfg.sys_conf, "%s", val);
        } else if (std::strcmp(key, "ops_conf") == 0) {
            std::snprintf(cfg.ops_conf, sizeof cfg.ops_conf, "%s", val);
        } else if (std::strcmp(key, "trading_bin") == 0) {
            std::snprintf(cfg.trading_bin, sizeof cfg.trading_bin, "%s", val);
        } else if (std::strcmp(key, "order_in") == 0 || std::strcmp(key, "intent_in") == 0) {
            cfg.order_in = detail::parse_bool(val);
        } else if (std::strcmp(key, "order_out") == 0 || std::strcmp(key, "intent_out") == 0) {
            cfg.order_out = detail::parse_bool(val);
        } else if (std::strcmp(key, "report_in") == 0) {
            cfg.report_in = detail::parse_bool(val);
        } else if (std::strcmp(key, "report_out") == 0) {
            cfg.report_out = detail::parse_bool(val);
        } else if (std::strcmp(key, "sub_in") == 0) {
            cfg.sub_in = detail::parse_bool(val);
        } else if (std::strcmp(key, "sub_out") == 0) {
            cfg.sub_out = detail::parse_bool(val);
        } else if (std::strcmp(key, "quote_in") == 0) {
            cfg.quote_in = detail::parse_bool(val);
        } else if (std::strcmp(key, "quote_out") == 0) {
            cfg.quote_out = detail::parse_bool(val);
        } else if (std::strncmp(key, "peer", 4) == 0) {
            const int id = std::atoi(key + 4);
            if (id >= 0 && id < pitlane::cluster::kMaxNodes) {
                if (!pitlane::udp_parse(val, cfg.peer[id])) {
                    err = "bad peer";
                    std::fclose(f);
                    return false;
                }
                cfg.peer_ok[id] = 1;
            }
        }
    }
    std::fclose(f);

    if (cfg.nodes < 1 || cfg.nodes > pitlane::cluster::kMaxNodes) {
        err = "nodes must be 1..5";
        return false;
    }
    if (cfg.node < 0 || cfg.node >= cfg.nodes) {
        err = "node out of range";
        return false;
    }
    if (cfg.listen.port == 0 && cfg.peer_ok[cfg.node]) cfg.listen = cfg.peer[cfg.node];
    if (!cfg.peer_ok[cfg.node]) cfg.peer[cfg.node] = cfg.listen;
    cfg.peer_ok[cfg.node] = 1;
    if (cfg.listen.port == 0) {
        err = "no listen address";
        return false;
    }
    if (cfg.election_ms < 50) cfg.election_ms = 50;
    if (cfg.heartbeat_ms < 10) cfg.heartbeat_ms = 10;
    return true;
}

}  // namespace trading_cluster
