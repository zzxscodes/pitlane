#pragma once

// Node-to-node datagram mesh for the consensus group.
//
// One unconnected UDP socket serves every peer. A datagram is accepted only
// when its source address is exactly the configured address of the sender in
// its header, so a stray packet from another process cannot inject log entries
// or election votes. Everything is non-blocking and allocation-free.

#include "pitlane/cluster/proto.hpp"
#include "pitlane/net/udp.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace pitlane {
namespace cluster {

class UdpMesh {
public:
    UdpMesh() = default;
    ~UdpMesh() { close(); }
    UdpMesh(const UdpMesh&) = delete;
    UdpMesh& operator=(const UdpMesh&) = delete;

    bool open(const UdpAddr& bind_to) noexcept {
        close();
        const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) return false;
        int one = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = bind_to.ip_be;
        a.sin_port = htons(bind_to.port);
        if (::bind(fd, reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0) {
            ::close(fd);
            return false;
        }
        fd_ = fd;
        return true;
    }

    void close() noexcept {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

    int fd() const noexcept { return fd_; }

    bool set_peer(int id, const UdpAddr& addr) noexcept {
        if (id < 0 || id >= kMaxNodes) return false;
        peer_[id] = addr;
        peer_ok_[id] = 1;
        return true;
    }

    uint16_t local_port() const noexcept {
        if (fd_ < 0) return 0;
        sockaddr_in a{};
        socklen_t n = sizeof a;
        if (::getsockname(fd_, reinterpret_cast<sockaddr*>(&a), &n) != 0) return 0;
        return ntohs(a.sin_port);
    }

    // Returns bytes sent, or -1 when the peer is not configured or the socket
    // refused the datagram.
    int send(int to, const void* data, std::size_t len) noexcept {
        if (fd_ < 0 || !data || len == 0) return -1;
        if (to < 0 || to >= kMaxNodes || !peer_ok_[to]) return -1;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = peer_[to].ip_be;
        a.sin_port = htons(peer_[to].port);
        const ssize_t n = ::sendto(fd_, data, len, MSG_DONTWAIT, reinterpret_cast<const sockaddr*>(&a), sizeof a);
        return n < 0 ? -1 : static_cast<int>(n);
    }

    // Copies the next valid cluster datagram. Returns the length, 0 when the
    // socket is drained, and -1 when the datagram was rejected (wrong source).
    int recv(void* buf, std::size_t cap) noexcept {
        if (fd_ < 0 || !buf) return 0;
        sockaddr_in src{};
        socklen_t slen = sizeof src;
        const ssize_t n = ::recvfrom(fd_, buf, cap, MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&src), &slen);
        if (n < 0) return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
        if (n < static_cast<ssize_t>(sizeof(Head))) return -1;
        Head h{};
        std::memcpy(&h, buf, sizeof h);
        if (h.magic != kMagic || h.version != kProtoVersion) return -1;
        const int from = h.from;
        if (from < 0 || from >= kMaxNodes || !peer_ok_[from]) return -1;
        if (src.sin_addr.s_addr != peer_[from].ip_be || ntohs(src.sin_port) != peer_[from].port) return -1;
        return static_cast<int>(n);
    }

private:
    int fd_{-1};
    UdpAddr peer_[kMaxNodes]{};
    uint8_t peer_ok_[kMaxNodes]{};
};

}  // namespace cluster
}  // namespace pitlane
