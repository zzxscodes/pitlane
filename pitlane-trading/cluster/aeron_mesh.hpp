#pragma once

// Aeron transport for the consensus mesh, built only when PITLANE_AERON is on.
//
// Each node subscribes on its own `aeron:udp` endpoint and keeps one
// publication per peer. Frames are the same packed cluster messages the UDP
// mesh carries, so the daemon above does not care which transport is active.
// Back-pressure is reported as a failed send; consensus retransmits on its next
// heartbeat, and quotes are allowed to drop.
//
// A media driver must be running before the daemon starts, for example the C
// driver shipped with the Aeron source: `build-c/binaries/aeronmd`. The daemon
// and the driver may share the default /dev/shm directory.

#include "config.hpp"
#include "pitlane/cluster/proto.hpp"

#include <Aeron.h>
#include <Context.h>
#include <Publication.h>
#include <Subscription.h>
#include <concurrent/AtomicBuffer.h>

#include <arpa/inet.h>

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

namespace trading_cluster {

class AeronMesh {
public:
    AeronMesh() = default;
    ~AeronMesh() { close(); }
    AeronMesh(const AeronMesh&) = delete;
    AeronMesh& operator=(const AeronMesh&) = delete;

    bool open(const ClusterCfg& cfg) {
        close();
        if (cfg.transport_aeron == false) return false;
        node_ = cfg.node;
        nodes_ = cfg.nodes;

        aeron::Context ctx;
        if (cfg.aeron_dir[0]) ctx.aeronDir(cfg.aeron_dir);
        try {
            aeron_.reset(new aeron::Aeron(ctx));
        } catch (...) {
            return false;
        }

        const std::string sub_channel = channel(cfg.listen);
        int64_t sid = -1;
        try {
            sid = aeron_->addSubscription(sub_channel, cfg.aeron_stream);
        } catch (...) {
            return false;
        }
        sub_ = wait_subscription(sid);
        if (!sub_) return false;

        for (int i = 0; i < nodes_; ++i) {
            if (i == node_) continue;
            int64_t pid = -1;
            try {
                pid = aeron_->addPublication(channel(cfg.peer[i]), cfg.aeron_stream);
            } catch (...) {
                return false;
            }
            pub_[i] = wait_publication(pid);
            if (!pub_[i]) return false;
        }
        return true;
    }

    void close() {
        for (auto& p : pub_) p.reset();
        sub_.reset();
        aeron_.reset();
    }

    int send(int to, const void* data, std::size_t len) {
        if (!data || len == 0) return -1;
        if (to < 0 || to >= nodes_ || !pub_[to]) return -1;
        try {
            aeron::concurrent::AtomicBuffer buf(const_cast<uint8_t*>(static_cast<const uint8_t*>(data)),
                                                static_cast<aeron::util::index_t>(len));
            const int64_t r = pub_[to]->offer(buf, 0, static_cast<aeron::util::index_t>(len));
            return r < 0 ? -1 : static_cast<int>(len);
        } catch (...) {
            return -1;
        }
    }

    // Polls at most eight fragments and returns the first valid cluster frame.
    int recv(void* buf, std::size_t cap) {
        if (!sub_ || !buf) return 0;
        RecvCtx ctx{};
        ctx.dst = static_cast<uint8_t*>(buf);
        ctx.cap = cap;
        ctx.nodes = nodes_;
        try {
            for (int i = 0; i < 8 && ctx.len == 0; ++i) {
                const int n = sub_->poll(
                    [&ctx](aeron::concurrent::AtomicBuffer& b, aeron::util::index_t off,
                           aeron::util::index_t len, aeron::Header&) {
                        if (len < static_cast<aeron::util::index_t>(sizeof(pitlane::cluster::Head))) return;
                        if (static_cast<std::size_t>(len) > ctx.cap) return;
                        const uint8_t* src = b.buffer() + off;
                        pitlane::cluster::Head h{};
                        std::memcpy(&h, src, sizeof h);
                        if (h.magic != pitlane::cluster::kMagic) return;
                        if (h.version != pitlane::cluster::kProtoVersion) return;
                        if (h.from >= ctx.nodes) return;
                        std::memcpy(ctx.dst, src, static_cast<std::size_t>(len));
                        ctx.len = static_cast<int>(len);
                        ctx.from = h.from;
                    },
                    1);
                if (n <= 0) break;
            }
        } catch (...) {
            return -1;
        }
        return ctx.len;
    }

private:
    struct RecvCtx {
        uint8_t* dst{nullptr};
        std::size_t cap{0};
        int len{0};
        int from{-1};
        int nodes{0};
    };

    static std::string channel(const pitlane::UdpAddr& a) {
        char ip[INET_ADDRSTRLEN]{};
        in_addr addr{};
        addr.s_addr = a.ip_be;
        if (!::inet_ntop(AF_INET, &addr, ip, sizeof ip)) std::snprintf(ip, sizeof ip, "0.0.0.0");
        std::string s = "aeron:udp?endpoint=";
        s += ip;
        s += ':';
        s += std::to_string(static_cast<unsigned>(a.port));
        return s;
    }

    std::shared_ptr<aeron::Subscription> wait_subscription(int64_t id) {
        for (int i = 0; i < 5000 && aeron_; ++i) {
            try {
                auto s = aeron_->findSubscription(id);
                if (s) return s;
            } catch (...) {
                return nullptr;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return nullptr;
    }

    std::shared_ptr<aeron::Publication> wait_publication(int64_t id) {
        for (int i = 0; i < 5000 && aeron_; ++i) {
            try {
                auto p = aeron_->findPublication(id);
                if (p) return p;
            } catch (...) {
                return nullptr;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return nullptr;
    }

    int node_{0};
    int nodes_{1};
    std::unique_ptr<aeron::Aeron> aeron_{};
    std::shared_ptr<aeron::Subscription> sub_{};
    std::shared_ptr<aeron::Publication> pub_[pitlane::cluster::kMaxNodes]{};
};

}  // namespace trading_cluster
