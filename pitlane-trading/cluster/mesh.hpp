#pragma once

// Transport switch for the daemon. UDP is always available; Aeron is compiled
// in only when the build was configured with PITLANE_AERON and the client
// headers were found. A conf that asks for Aeron on a build without it fails at
// startup instead of silently falling back, because the two transports must
// agree across every host.

#include "config.hpp"
#include "pitlane/cluster/transport.hpp"

#ifdef PITLANE_AERON
#include "aeron_mesh.hpp"
#endif

#include <cstddef>
#include <cstdint>

namespace trading_cluster {

class Mesh {
public:
    bool open(const ClusterCfg& cfg) {
#ifdef PITLANE_AERON
        if (cfg.transport_aeron) {
            aeron_ = true;
            return aeron_mesh_.open(cfg);
        }
#else
        (void)cfg;
#endif
        if (!udp_.open(cfg.listen)) return false;
        for (int i = 0; i < cfg.nodes; ++i) {
            if (!cfg.peer_ok[i]) return false;
            udp_.set_peer(i, cfg.peer[i]);
        }
        return true;
    }

    void close() {
#ifdef PITLANE_AERON
        aeron_mesh_.close();
#endif
        udp_.close();
    }

    int send(int to, const void* data, std::size_t len) {
#ifdef PITLANE_AERON
        if (aeron_) return aeron_mesh_.send(to, data, len);
#endif
        return udp_.send(to, data, len);
    }

    int recv(void* buf, std::size_t cap) {
#ifdef PITLANE_AERON
        if (aeron_) return aeron_mesh_.recv(buf, cap);
#endif
        return udp_.recv(buf, cap);
    }

private:
    pitlane::cluster::UdpMesh udp_{};
    bool aeron_{false};
#ifdef PITLANE_AERON
    AeronMesh aeron_mesh_{};
#endif
};

}  // namespace trading_cluster
