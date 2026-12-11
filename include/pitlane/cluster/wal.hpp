#pragma once

// Durable store for the consensus term, the vote, and the replicated log.
//
// Two files live in the node's work directory: cluster.meta keeps the current
// term and the vote, and cluster.log is an append-only sequence of entries.
// Both carry a CRC, so a torn tail is detected and dropped at startup. The log
// file is only fsynced when the caller asks; a leader batches that to its
// heartbeat, and a follower settles it on the slow path.
//
// A conflicting append (a follower replacing an uncommitted tail) rewinds the
// file to the offset of the replaced index before writing, so a restart never
// replays entries that Raft had already overwritten.

#include "pitlane/cluster/proto.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace pitlane {
namespace cluster {

struct WalMeta {
    uint32_t magic;
    uint16_t version;
    uint16_t pad;
    int64_t term;
    int64_t voted_for;
    uint32_t crc;
    uint32_t pad2;
};

static_assert(sizeof(WalMeta) == 32, "meta record stays 32 bytes");

inline constexpr uint32_t kWalMetaMagic = 0x504C434Du;  // "PLCM"
inline constexpr uint16_t kWalVersion = 1;

struct WalHead {
    uint32_t len;
    uint32_t crc;
};

static_assert(sizeof(WalHead) == 8, "log record header stays 8 bytes");

template <int MaxEntries = 65536>
class Wal {
public:
    Wal() = default;
    ~Wal() { close(); }
    Wal(const Wal&) = delete;
    Wal& operator=(const Wal&) = delete;

    bool open(const char* log_path, const char* meta_path) noexcept {
        close();
        log_fd_ = ::open(log_path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (log_fd_ < 0) return false;
        meta_fd_ = ::open(meta_path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (meta_fd_ < 0) {
            ::close(log_fd_);
            log_fd_ = -1;
            return false;
        }
        last_ = 0;
        size_ = 0;
        return true;
    }

    void close() noexcept {
        if (log_fd_ >= 0) {
            if (dirty_) (void)::fdatasync(log_fd_);
            ::close(log_fd_);
            log_fd_ = -1;
        }
        if (meta_fd_ >= 0) {
            ::close(meta_fd_);
            meta_fd_ = -1;
        }
        dirty_ = false;
    }

    bool ok() const noexcept { return log_fd_ >= 0 && meta_fd_ >= 0; }

    // Scans the log, hands each intact entry to raft in order, and truncates a
    // torn or corrupt tail. Returns the number of entries restored, or -1 when
    // the file could not be read.
    template <class RaftLike>
    int load(RaftLike& raft) noexcept {
        if (log_fd_ < 0) return -1;
        off_t at = 0;
        int restored = 0;
        WalHead h{};
        Entry e{};
        for (;;) {
            const ssize_t n = ::pread(log_fd_, &h, sizeof h, at);
            if (n == 0) break;
            if (n != static_cast<ssize_t>(sizeof h)) {
                truncate_at(at);
                break;
            }
            if (h.len != sizeof(Entry)) {
                truncate_at(at);
                break;
            }
            const ssize_t m = ::pread(log_fd_, &e, sizeof e, at + static_cast<off_t>(sizeof h));
            if (m != static_cast<ssize_t>(sizeof e)) {
                truncate_at(at);
                break;
            }
            if (net_crc32c(&e, sizeof e) != h.crc) {
                truncate_at(at);
                break;
            }
            if (!raft.restore_entry(e)) {
                truncate_at(at);
                break;
            }
            off_[slot(e.index)] = at;
            last_ = e.index;
            at += static_cast<off_t>(sizeof h + sizeof e);
            ++restored;
        }
        size_ = at;
        return restored;
    }

    bool save_meta(int64_t term, int64_t voted_for) noexcept {
        if (meta_fd_ < 0) return false;
        WalMeta m{};
        m.magic = kWalMetaMagic;
        m.version = kWalVersion;
        m.term = term;
        m.voted_for = voted_for;
        m.crc = net_crc32c(&m, offsetof(WalMeta, crc));
        const ssize_t n = ::pwrite(meta_fd_, &m, sizeof m, 0);
        if (n != static_cast<ssize_t>(sizeof m)) return false;
        return ::fdatasync(meta_fd_) == 0;
    }

    bool load_meta(int64_t& term, int64_t& voted_for) noexcept {
        if (meta_fd_ < 0) return false;
        WalMeta m{};
        const ssize_t n = ::pread(meta_fd_, &m, sizeof m, 0);
        if (n != static_cast<ssize_t>(sizeof m)) return false;
        if (m.magic != kWalMetaMagic || m.version != kWalVersion) return false;
        if (net_crc32c(&m, offsetof(WalMeta, crc)) != m.crc) return false;
        term = m.term;
        voted_for = m.voted_for;
        return true;
    }

    // Appends one entry, rewinding first when this index was already written
    // (a follower replacing its uncommitted tail).
    bool append(const Entry& e) noexcept {
        if (log_fd_ < 0) return false;
        if (e.index <= 0) return false;
        if (e.index <= last_) {
            const std::size_t off = off_[slot(e.index)];
            if (::ftruncate(log_fd_, static_cast<off_t>(off)) != 0) return false;
            size_ = off;
            last_ = e.index - 1;
        }
        WalHead h{};
        h.len = static_cast<uint32_t>(sizeof e);
        h.crc = net_crc32c(&e, sizeof e);
        uint8_t buf[sizeof h + sizeof e];
        std::memcpy(buf, &h, sizeof h);
        std::memcpy(buf + sizeof h, &e, sizeof e);
        const ssize_t n = ::pwrite(log_fd_, buf, sizeof buf, static_cast<off_t>(size_));
        if (n != static_cast<ssize_t>(sizeof buf)) return false;
        off_[slot(e.index)] = size_;
        size_ += sizeof buf;
        last_ = e.index;
        dirty_ = true;
        return true;
    }

    void sync() noexcept {
        if (log_fd_ >= 0 && dirty_) {
            if (::fdatasync(log_fd_) == 0) dirty_ = false;
        }
    }

    int64_t last_index() const noexcept { return last_; }
    std::size_t bytes() const noexcept { return size_; }

private:
    static int slot(int64_t index) noexcept {
        const int64_t m = index % static_cast<int64_t>(MaxEntries);
        return static_cast<int>(m < 0 ? m + MaxEntries : m);
    }

    void truncate_at(off_t at) noexcept {
        const int rc = ::ftruncate(log_fd_, at);
        (void)rc;
        size_ = static_cast<std::size_t>(at);
    }

    int log_fd_{-1};
    int meta_fd_{-1};
    std::size_t off_[MaxEntries]{};
    std::size_t size_{0};
    int64_t last_{0};
    bool dirty_{false};
};

}  // namespace cluster
}  // namespace pitlane
