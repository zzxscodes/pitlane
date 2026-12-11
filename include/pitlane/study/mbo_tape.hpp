#pragma once

// Recorded market-by-order tape for research, replay and paper rebuilds.
//
// A row is one SameEvent, so the file carries the exact stream that
// SameSession consumes: snapshots, MBO adds/modifies/cancels/trades, prints,
// quotes and timers keep their exchange and local times. A recording made from
// the desk bridge therefore replays without a translation layer.
//
// Layout is a 64-byte file header, then fixed blocks, then 64-byte commit
// records. A block holds up to kMboTapeRows rows and is immutable once written;
// a commit publishes a new version with a row count and an end offset. A
// half-written tail is invisible to readers because only committed blocks
// count, and open() rejects a truncated or corrupt file instead of guessing.
//
// Cold path only: no hot thread writes here, no exceptions, no RTTI. The
// writer batches rows and fsyncs on commit. The reader uses pread, so the file
// is never mapped and a short file cannot raise SIGBUS.

#include "pitlane/study/samepath.hpp"

#include <cstdint>
#include <cstring>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace pitlane {

inline constexpr uint32_t kMboTapeHeaderBytes = 64;
inline constexpr uint32_t kMboTapeCommitBytes = 64;
inline constexpr uint32_t kMboTapeRows = 512;
inline constexpr uint32_t kMboTapeBlockBytes = kMboTapeHeaderBytes + kMboTapeRows * sizeof(SameEvent);

struct MboTapeMeta {
    uint32_t versions{0};
    uint32_t blocks{0};
    uint64_t rows{0};
    uint64_t bytes{0};
    int64_t first_us{0};
    int64_t last_us{0};
};

namespace mbo_tape_detail {

inline constexpr char kFileMagic[8] = {'P', 'L', 'M', 'B', 'O', 'T', '0', '1'};
inline constexpr char kBlockMagic[8] = {'P', 'L', 'M', 'B', 'O', 'B', 'L', 'K'};
inline constexpr char kCommitMagic[8] = {'P', 'L', 'M', 'B', 'O', 'C', 'M', 'T'};

inline bool same_magic(const char* a, const char* b) noexcept {
    return std::memcmp(a, b, 8) == 0;
}

inline void put8(char* d, const char* s) noexcept {
    std::memcpy(d, s, 8);
}

template <class T>
inline void put(char* d, std::size_t off, T v) noexcept {
    std::memcpy(d + off, &v, sizeof v);
}

template <class T>
inline T get(const char* s, std::size_t off) noexcept {
    T v{};
    std::memcpy(&v, s + off, sizeof v);
    return v;
}

inline bool read_full(int fd, void* buf, std::size_t n, off_t off) noexcept {
    char* p = static_cast<char*>(buf);
    while (n > 0) {
        const ssize_t got = ::pread(fd, p, n, off);
        if (got <= 0)
            return false;
        p += got;
        off += got;
        n -= static_cast<std::size_t>(got);
    }
    return true;
}

inline bool write_full(int fd, const void* buf, std::size_t n) noexcept {
    const char* p = static_cast<const char*>(buf);
    while (n > 0) {
        const ssize_t sent = ::write(fd, p, n);
        if (sent <= 0)
            return false;
        p += sent;
        n -= static_cast<std::size_t>(sent);
    }
    return true;
}

// True when the file starts with the MBO tape magic.
inline bool is_mbo_tape(const char* path) noexcept {
    if (!path || !path[0])
        return false;
    const int fd = ::open(path, O_RDONLY);
    if (fd < 0)
        return false;
    char magic[8];
    const ssize_t got = ::pread(fd, magic, sizeof magic, 0);
    ::close(fd);
    return got == static_cast<ssize_t>(sizeof magic) && same_magic(magic, kFileMagic);
}

} // namespace mbo_tape_detail

// Append one event run at a time. append() rejects a row that breaks the run
// ordering (local time must not step backwards and must not precede the
// exchange time), so a committed tape always replays. commit() is the only
// place that fsyncs and publishes a version.
class MboTapeWriter {
public:
    MboTapeWriter() = default;
    MboTapeWriter(const MboTapeWriter&) = delete;
    MboTapeWriter& operator=(const MboTapeWriter&) = delete;
    ~MboTapeWriter() { close(); }

    // Creates or truncates the file.
    bool open(const char* path) noexcept {
        close();
        if (!path || !path[0])
            return false;
        fd_ = ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd_ < 0)
            return false;
        char h[kMboTapeHeaderBytes];
        std::memset(h, 0, sizeof h);
        mbo_tape_detail::put8(h, mbo_tape_detail::kFileMagic);
        mbo_tape_detail::put<uint32_t>(h, 8, 1);
        mbo_tape_detail::put<uint32_t>(h, 12, static_cast<uint32_t>(sizeof(SameEvent)));
        mbo_tape_detail::put<uint32_t>(h, 16, kMboTapeRows);
        if (!mbo_tape_detail::write_full(fd_, h, sizeof h)) {
            ::close(fd_);
            fd_ = -1;
            return false;
        }
        off_ = kMboTapeHeaderBytes;
        return true;
    }

    bool append(const SameEvent* ev, int n) noexcept {
        if (fd_ < 0 || !ev || n < 0)
            return false;
        for (int i = 0; i < n; ++i) {
            if (!valid(ev[i]))
                return false;
        }
        int i = 0;
        while (i < n) {
            const uint32_t room = kMboTapeRows - pending_;
            uint32_t take = static_cast<uint32_t>(n - i);
            if (take > room)
                take = room;
            for (uint32_t k = 0; k < take; ++k) {
                stage_[pending_ + k] = ev[i + static_cast<int>(k)];
                note(ev[i + static_cast<int>(k)]);
            }
            pending_ += take;
            uncommitted_ += take;
            i += static_cast<int>(take);
            if (pending_ == kMboTapeRows && !flush_block())
                return false;
        }
        return true;
    }

    // Convenience for the desk bridge: one MboNote with both clocks.
    bool append(const MboNote& m, int64_t exch_us, int64_t local_us) noexcept {
        const SameEvent e = same_mbo(m, exch_us, local_us);
        return append(&e, 1);
    }

    bool commit() noexcept {
        if (fd_ < 0 || uncommitted_ == 0)
            return false;
        if (pending_ > 0 && !flush_block())
            return false;
        if (versions_ == 0xffffffffu)
            return false;
        char c[kMboTapeCommitBytes];
        std::memset(c, 0, sizeof c);
        mbo_tape_detail::put8(c, mbo_tape_detail::kCommitMagic);
        mbo_tape_detail::put<uint32_t>(c, 8, versions_ + 1);
        mbo_tape_detail::put<uint32_t>(c, 12, static_cast<uint32_t>(rows_));
        mbo_tape_detail::put<uint64_t>(c, 16, off_ + kMboTapeCommitBytes);
        mbo_tape_detail::put<int64_t>(c, 24, first_us_);
        mbo_tape_detail::put<int64_t>(c, 32, last_us_);
        mbo_tape_detail::put<uint32_t>(c, 40, blocks_);
        if (!mbo_tape_detail::write_full(fd_, c, sizeof c))
            return false;
        off_ += sizeof c;
        ++versions_;
        uncommitted_ = 0;
        return ::fsync(fd_) == 0;
    }

    bool close() noexcept {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
        return true;
    }

    uint64_t rows() const noexcept { return rows_; }
    uint32_t versions() const noexcept { return versions_; }

private:
    bool valid(const SameEvent& ev) const noexcept {
        if (ev.exch_us < 0 || ev.local_us < ev.exch_us)
            return false;
        if (seen_ && ev.local_us < last_local_)
            return false;
        return true;
    }

    void note(const SameEvent& ev) noexcept {
        seen_ = 1;
        last_local_ = ev.local_us;
    }

    bool flush_block() noexcept {
        if (pending_ == 0)
            return true;
        char h[kMboTapeHeaderBytes];
        std::memset(h, 0, sizeof h);
        mbo_tape_detail::put8(h, mbo_tape_detail::kBlockMagic);
        mbo_tape_detail::put<uint32_t>(h, 8, pending_);
        mbo_tape_detail::put<uint32_t>(h, 12, blocks_);
        mbo_tape_detail::put<int64_t>(h, 16, stage_[0].exch_us);
        mbo_tape_detail::put<int64_t>(h, 24, stage_[pending_ - 1].exch_us);
        mbo_tape_detail::put<int64_t>(h, 32, stage_[0].local_us);
        mbo_tape_detail::put<int64_t>(h, 40, stage_[pending_ - 1].local_us);
        for (uint32_t r = pending_; r < kMboTapeRows; ++r)
            stage_[r] = SameEvent{};
        if (!mbo_tape_detail::write_full(fd_, h, sizeof h))
            return false;
        if (!mbo_tape_detail::write_full(fd_, stage_, sizeof stage_))
            return false;
        off_ += kMboTapeBlockBytes;
        if (blocks_ == 0)
            first_us_ = stage_[0].local_us;
        last_us_ = stage_[pending_ - 1].local_us;
        rows_ += pending_;
        ++blocks_;
        pending_ = 0;
        return true;
    }

    int fd_{-1};
    uint32_t pending_{0};
    uint32_t uncommitted_{0};
    uint32_t blocks_{0};
    uint32_t versions_{0};
    uint64_t rows_{0};
    uint64_t off_{0};
    int64_t first_us_{0};
    int64_t last_us_{0};
    int64_t last_local_{0};
    uint8_t seen_{0};
    alignas(64) SameEvent stage_[kMboTapeRows]{};
};

// Read side. open() validates the header, every block header and every commit,
// so a torn write cannot produce a half version. A query touches only the
// blocks and rows it needs through pread.
class MboTapeReader {
public:
    MboTapeReader() = default;
    MboTapeReader(const MboTapeReader&) = delete;
    MboTapeReader& operator=(const MboTapeReader&) = delete;
    ~MboTapeReader() { close(); }

    bool open(const char* path) noexcept {
        close();
        if (!path || !path[0])
            return false;
        fd_ = ::open(path, O_RDONLY);
        if (fd_ < 0)
            return false;
        struct stat st {};
        if (::fstat(fd_, &st) != 0 || st.st_size < static_cast<off_t>(kMboTapeHeaderBytes)) {
            close();
            return false;
        }
        size_ = static_cast<uint64_t>(st.st_size);
        char h[kMboTapeHeaderBytes];
        if (!mbo_tape_detail::read_full(fd_, h, sizeof h, 0) ||
            !mbo_tape_detail::same_magic(h, mbo_tape_detail::kFileMagic)) {
            close();
            return false;
        }
        if (mbo_tape_detail::get<uint32_t>(h, 8) != 1 ||
            mbo_tape_detail::get<uint32_t>(h, 12) != static_cast<uint32_t>(sizeof(SameEvent)) ||
            mbo_tape_detail::get<uint32_t>(h, 16) != kMboTapeRows) {
            close();
            return false;
        }
        if (!scan()) {
            close();
            return false;
        }
        return true;
    }

    void close() noexcept {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
        size_ = 0;
        rows_ = 0;
        first_us_ = 0;
        last_us_ = 0;
        touched_ = 0;
        blocks_.clear();
        commits_.clear();
    }

    bool meta(MboTapeMeta& m) const noexcept {
        if (fd_ < 0 || commits_.empty())
            return false;
        m.versions = static_cast<uint32_t>(commits_.size());
        m.blocks = static_cast<uint32_t>(blocks_.size());
        m.rows = rows_;
        m.bytes = size_;
        m.first_us = first_us_;
        m.last_us = last_us_;
        return true;
    }

    uint64_t rows_of(uint32_t version) const noexcept {
        if (version == 0)
            version = static_cast<uint32_t>(commits_.size());
        if (version < 1 || version > static_cast<uint32_t>(commits_.size()))
            return 0;
        return commits_[version - 1].rows;
    }

    // Copies rows of `version` (0 = latest). offset/limit are in rows; limit 0
    // means "up to cap". Returns false on a malformed request.
    bool rows(uint32_t version, uint32_t offset, uint32_t limit, SameEvent* out, uint32_t cap, uint32_t& n) noexcept {
        n = 0;
        if (fd_ < 0 || !out || cap == 0)
            return false;
        if (version == 0)
            version = static_cast<uint32_t>(commits_.size());
        if (version < 1 || version > static_cast<uint32_t>(commits_.size()))
            return false;
        const uint64_t avail = commits_[version - 1].rows;
        uint32_t max_out = limit == 0 || limit > cap ? cap : limit;

        uint64_t skip = offset;
        for (const BlockRef& r : blocks_) {
            if (n >= max_out)
                break;
            if (r.first_row >= avail)
                break;
            const uint64_t room = avail - r.first_row;
            const uint32_t usable = static_cast<uint32_t>(room < r.rows ? room : r.rows);
            if (skip >= usable) {
                skip -= usable;
                continue;
            }
            uint32_t start = static_cast<uint32_t>(skip);
            skip = 0;
            uint32_t want = usable - start;
            if (want > max_out - n)
                want = max_out - n;
            if (!read_block(r, start, want, out + n))
                return false;
            n += want;
        }
        return true;
    }

    // Whole version in one call. Fails when the buffer cannot hold every row,
    // so a caller never mistakes a short read for the end of the tape.
    bool load(uint32_t version, SameEvent* out, uint32_t cap, uint32_t& n) noexcept {
        n = 0;
        if (fd_ < 0 || !out || cap == 0)
            return false;
        if (version == 0)
            version = static_cast<uint32_t>(commits_.size());
        if (version < 1 || version > static_cast<uint32_t>(commits_.size()))
            return false;
        const uint64_t avail = commits_[version - 1].rows;
        if (avail > cap)
            return false;
        uint32_t got = 0;
        if (!rows(version, 0, static_cast<uint32_t>(avail), out, cap, got))
            return false;
        if (got != avail)
            return false;
        n = got;
        return true;
    }

    // Streams one committed version into a sink with SameSession::run. The sink
    // keeps its own clock and books, so a run can continue across chunks.
    template <class Sink>
    bool replay(uint32_t version, Sink& sink) noexcept {
        SameEvent buf[128];
        uint32_t at = 0;
        for (;;) {
            uint32_t n = 0;
            if (!rows(version, at, 128, buf, 128, n))
                return false;
            if (n == 0)
                break;
            if (!sink.run(buf, static_cast<int>(n)))
                return false;
            at += n;
        }
        return true;
    }

    uint32_t blocks_read() const noexcept { return touched_; }

private:
    struct BlockRef {
        uint64_t off{0};
        uint64_t first_row{0};
        uint32_t rows{0};
        uint32_t seq{0};
        int64_t first_us{0};
        int64_t last_us{0};
    };
    struct CommitRef {
        uint32_t version{0};
        uint64_t rows{0};
        uint64_t end_off{0};
        int64_t first_us{0};
        int64_t last_us{0};
    };

    bool read_block(const BlockRef& r, uint32_t start, uint32_t count, SameEvent* out) noexcept {
        if (count == 0)
            return true;
        if (start + count > r.rows)
            return false;
        const off_t off = static_cast<off_t>(r.off + static_cast<uint64_t>(start) * sizeof(SameEvent));
        if (!mbo_tape_detail::read_full(fd_, out, static_cast<std::size_t>(count) * sizeof(SameEvent), off))
            return false;
        ++touched_;
        return true;
    }

    bool scan() noexcept {
        uint64_t pos = kMboTapeHeaderBytes;
        uint64_t cum = 0;
        while (pos + kMboTapeHeaderBytes <= size_) {
            char tag[kMboTapeHeaderBytes];
            if (!mbo_tape_detail::read_full(fd_, tag, sizeof tag, static_cast<off_t>(pos)))
                return false;
            if (mbo_tape_detail::same_magic(tag, mbo_tape_detail::kBlockMagic)) {
                if (pos + kMboTapeBlockBytes > size_)
                    return false;
                BlockRef r{};
                r.rows = mbo_tape_detail::get<uint32_t>(tag, 8);
                r.seq = mbo_tape_detail::get<uint32_t>(tag, 12);
                r.first_us = mbo_tape_detail::get<int64_t>(tag, 32);
                r.last_us = mbo_tape_detail::get<int64_t>(tag, 40);
                if (r.rows == 0 || r.rows > kMboTapeRows)
                    return false;
                r.off = pos + kMboTapeHeaderBytes;
                r.first_row = cum;
                blocks_.push_back(r);
                cum += r.rows;
                pos += kMboTapeBlockBytes;
            } else if (mbo_tape_detail::same_magic(tag, mbo_tape_detail::kCommitMagic)) {
                CommitRef c{};
                c.version = mbo_tape_detail::get<uint32_t>(tag, 8);
                c.rows = mbo_tape_detail::get<uint32_t>(tag, 12);
                c.end_off = mbo_tape_detail::get<uint64_t>(tag, 16);
                c.first_us = mbo_tape_detail::get<int64_t>(tag, 24);
                c.last_us = mbo_tape_detail::get<int64_t>(tag, 32);
                if (c.version != static_cast<uint32_t>(commits_.size()) + 1 || c.rows != cum || c.rows == 0 ||
                    c.end_off != pos + kMboTapeCommitBytes) {
                    return false;
                }
                commits_.push_back(c);
                pos += kMboTapeCommitBytes;
            } else {
                return false;
            }
        }
        if (pos != size_)
            return false;
        if (commits_.empty())
            return false;
        rows_ = commits_.back().rows;
        first_us_ = commits_.front().first_us;
        last_us_ = commits_.back().last_us;
        return true;
    }

    int fd_{-1};
    uint64_t size_{0};
    uint64_t rows_{0};
    int64_t first_us_{0};
    int64_t last_us_{0};
    uint32_t touched_{0};
    std::vector<BlockRef> blocks_;
    std::vector<CommitRef> commits_;
};

// Late join: a strategy that starts from a snapshot must skip incremental rows
// at or below the snapshot sequence. seed() arms one instrument; keep() drops
// stale MBO rows and lets snapshots, prints, quotes and timers through.
template <int Names = 16>
class MboJoin {
public:
    static_assert(Names >= 1 && Names <= 64, "join names");

    bool seed(uint32_t name, uint64_t snap_seq) noexcept {
        if (name == 0)
            return false;
        for (int i = 0; i < Names; ++i) {
            if (rows_[i].used && rows_[i].name == name) {
                rows_[i].seq = snap_seq;
                return true;
            }
        }
        for (int i = 0; i < Names; ++i) {
            if (rows_[i].used)
                continue;
            rows_[i].used = 1;
            rows_[i].name = name;
            rows_[i].seq = snap_seq;
            return true;
        }
        return false;
    }

    bool armed(uint32_t name) const noexcept { return find(name) != nullptr; }

    uint64_t seq_of(uint32_t name) const noexcept {
        const Row* r = find(name);
        return r ? r->seq : 0;
    }

    bool keep(const SameEvent& ev) const noexcept {
        if (ev.kind != static_cast<uint8_t>(SameKind::Mbo))
            return true;
        const Row* r = find(ev.name);
        if (!r)
            return true;
        return ev.seq > r->seq;
    }

    void clear() noexcept {
        for (int i = 0; i < Names; ++i)
            rows_[i] = Row{};
    }

private:
    struct Row {
        uint32_t name{0};
        uint64_t seq{0};
        uint8_t used{0};
    };

    const Row* find(uint32_t name) const noexcept {
        if (name == 0)
            return nullptr;
        for (int i = 0; i < Names; ++i) {
            if (rows_[i].used && rows_[i].name == name)
                return &rows_[i];
        }
        return nullptr;
    }

    Row rows_[Names]{};
};

// Copies the snapshot rows for one instrument out of an event run. Returns the
// number of rows written, or -1 for a malformed row. A caller can hand these
// rows to OrderBook::load or SameBooks::load_snap, then use MboJoin to skip the
// incremental rows already folded into the snapshot.
inline int mbo_snapshot_rows(const SameEvent* ev, int n, uint32_t name, BookSnapRow* out, int cap) noexcept {
    if (!ev || n < 0 || !out || cap <= 0 || name == 0)
        return -1;
    int k = 0;
    for (int i = 0; i < n; ++i) {
        const SameEvent& e = ev[i];
        if (e.kind != static_cast<uint8_t>(SameKind::Snap) || e.name != name)
            continue;
        if (e.id == 0 || e.px <= 0 || e.qty <= 0 || (e.side != 1 && e.side != 2))
            return -1;
        if (k >= cap)
            return -1;
        out[k] = BookSnapRow{};
        out[k].id = e.id;
        out[k].px = e.px;
        out[k].qty = e.qty;
        out[k].side = e.side;
        ++k;
    }
    return k;
}

} // namespace pitlane
