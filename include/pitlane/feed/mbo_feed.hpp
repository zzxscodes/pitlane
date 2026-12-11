#pragma once

// Vendor-neutral market-by-order feed handler.
//
// The boundary a real low-latency adapter implements is small: decode the
// vendor frame into SameEvent (or MboNote) and push it into the lock-free inbox.
// This file owns the rest of the access layer:
//   * per (venue, name) L3 book and best-price derivation
//   * sequence-gap detection and snapshot resynchronisation
//   * a lock-free producer/consumer handoff for a feed thread
//   * A/B line duplicates, short cross-line reordering, and optional UDP
//     multicast ingress, with nanosecond receive stamps
//   * ingress-to-publish latency and gap counters
//
// The feed thread never touches the book. It only pushes events; the trading
// thread drains them in pump(), so a socket/Vendor decoder cannot race the
// strategy or the venue hub.

#include <pitlane/book/orderbook.hpp>
#include <pitlane/desk/wire.hpp>
#include <pitlane/study/mbo_tape.hpp>
#include <pitlane/study/samepath.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <thread>

#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>

namespace pitlane {
namespace feed {

inline int64_t feed_wall_us() noexcept {
    using namespace std::chrono;
    return duration_cast<microseconds>(system_clock::now().time_since_epoch()).count();
}

// Monotonic nanosecond clock for ingress latency. Event times stay in
// microseconds; only the receive stamp uses this finer base.
inline int64_t feed_wall_ns() noexcept {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

// Single-producer/single-consumer ring. Push runs on the feed thread, pop on
// the trading thread; no locks and no allocation on either side.
template <class T, uint32_t Capacity>
class SpscRing {
    static_assert(Capacity > 1 && (Capacity & (Capacity - 1)) == 0, "power-of-two capacity");

public:
    bool push(const T& v) noexcept {
        const uint32_t tail = tail_.load(std::memory_order_relaxed);
        const uint32_t head = head_.load(std::memory_order_acquire);
        if (tail - head >= Capacity) return false;
        buf_[tail & (Capacity - 1)] = v;
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    bool pop(T& v) noexcept {
        const uint32_t head = head_.load(std::memory_order_relaxed);
        if (head == tail_.load(std::memory_order_acquire)) return false;
        v = buf_[head & (Capacity - 1)];
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    uint32_t size() const noexcept {
        return tail_.load(std::memory_order_acquire) - head_.load(std::memory_order_acquire);
    }

private:
    alignas(64) std::atomic<uint32_t> head_{0};
    alignas(64) std::atomic<uint32_t> tail_{0};
    T buf_[Capacity]{};
};

struct FeedStats {
    uint64_t events{0};
    uint64_t quotes{0};
    uint64_t gaps{0};
    uint64_t resyncs{0};
    uint64_t dropped{0};
    uint64_t duplicates{0};
    uint64_t reordered{0};
    uint64_t snapshots{0};
    uint64_t producer_drops{0};
    uint64_t lat_n{0};
    uint32_t p50_ns{0};
    uint32_t p99_ns{0};
    uint32_t max_ns{0};
};

class MboFeed {
public:
    static constexpr int kDefaultSlots = 8;
    static constexpr int kMaxSlots = 64;
    static constexpr int kLanes = 2;
    static constexpr int kPendingCap = 16;
    static constexpr int kLatCap = 8192;
    static constexpr uint32_t kInboxCap = 8192;
    static constexpr int kSnapRows = 2048;
    using Sink = void (*)(void* user, const MboNote& note, const Quote& quote) noexcept;

    explicit MboFeed(int slots = kDefaultSlots) noexcept { slot_want_ = clamp_slots(slots); }
    MboFeed(const MboFeed&) = delete;
    MboFeed& operator=(const MboFeed&) = delete;
    ~MboFeed() { stop(); }

    // Number of (venue, name) books. Must be set before the first open/push.
    bool set_slots(int slots) noexcept {
        if (slots_ || tape_open_ || socket_open_ || slots <= 0) return false;
        slot_want_ = clamp_slots(slots);
        return true;
    }
    int slots() const noexcept { return slot_want_; }

    // Streams an immutable .mbo tape on the caller's (trading) thread.
    bool open_tape(const char* path, uint16_t venue = 1, int64_t tick = 1) noexcept {
        stop();
        if (!ensure_slots() || !path || !path[0] || !reader_.open(path)) return false;
        MboTapeMeta m{};
        if (!reader_.meta(m) || m.versions == 0) {
            reader_.close();
            return false;
        }
        version_ = m.versions;
        row_at_ = 0;
        buf_at_ = 0;
        buf_n_ = 0;
        tape_open_ = true;
        socket_open_ = false;
        default_venue_ = venue;
        default_tick_ = tick > 0 ? tick : 1;
        snap_path_[0] = '\0';
        return true;
    }

    // Connects to a UNIX stream socket. The peer writes uint32 little-endian
    // length followed by one SameEvent; lengths other than sizeof(SameEvent)
    // are dropped and counted. `lane` selects one of two independent A/B lines:
    // both may run at once and the trading thread arbitrates duplicates and
    // short reordering across them. The reader thread only pushes into its inbox.
    bool start_unix(const char* path, uint16_t venue = 1, int64_t tick = 1, int lane = 0) noexcept {
        if (lane < 0 || lane >= kLanes || tape_open_ || fd_[lane] >= 0) return false;
        if (!ensure_slots() || !path || !path[0]) return false;
        int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) return false;
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::snprintf(addr.sun_path, sizeof addr.sun_path, "%s", path);
        if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
            ::close(fd);
            return false;
        }
        fd_[lane] = fd;
        udp_[lane] = false;
        stop_.store(false, std::memory_order_release);
        socket_open_ = true;
        default_venue_ = venue;
        default_tick_ = tick > 0 ? tick : 1;
        thread_[lane] = std::thread(&MboFeed::reader_loop, this, lane);
        return true;
    }

    // Receives one SameEvent per UDP datagram. `group` may be a multicast group
    // such as 239.1.2.3 or 0.0.0.0 for unicast; the socket joins the group when
    // it is multicast. Other datagram sizes are dropped and counted. This is the
    // generic shape a co-located exchange multicast decoder can target.
    bool start_udp(const char* group, uint16_t port, uint16_t venue = 1, int64_t tick = 1,
                   int lane = 0) noexcept {
        if (lane < 0 || lane >= kLanes || tape_open_ || fd_[lane] >= 0 || !group || !group[0] || port == 0) {
            return false;
        }
        if (!ensure_slots()) return false;
        const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) return false;
        int one = 1;
        (void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        // A blocking recv on a UDP socket is not woken by close() from another
        // thread, so wake once per timeout to observe stop_.
        timeval tv{};
        tv.tv_usec = 50000;
        (void)::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
            ::close(fd);
            return false;
        }
        in_addr in{};
        if (::inet_pton(AF_INET, group, &in) == 1 && (ntohl(in.s_addr) & 0xf0000000u) == 0xe0000000u) {
            ip_mreq mreq{};
            mreq.imr_multiaddr = in;
            mreq.imr_interface.s_addr = htonl(INADDR_ANY);
            if (::setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof mreq) != 0) {
                ::close(fd);
                return false;
            }
        }
        fd_[lane] = fd;
        udp_[lane] = true;
        stop_.store(false, std::memory_order_release);
        socket_open_ = true;
        default_venue_ = venue;
        default_tick_ = tick > 0 ? tick : 1;
        thread_[lane] = std::thread(&MboFeed::reader_loop, this, lane);
        return true;
    }

    void stop() noexcept {
        stop_.store(true, std::memory_order_release);
        for (int lane = 0; lane < kLanes; ++lane) {
            if (fd_[lane] >= 0) {
                if (!udp_[lane]) ::shutdown(fd_[lane], SHUT_RDWR);
                ::close(fd_[lane]);
                fd_[lane] = -1;
            }
            udp_[lane] = false;
            if (thread_[lane].joinable()) thread_[lane].join();
        }
        reader_.close();
        SameEvent stale{};
        for (int lane = 0; lane < kLanes; ++lane) {
            while (inbox_[lane].pop(stale)) {}
        }
        snap_n_ = 0;
        tape_open_ = false;
        socket_open_ = false;
    }

    bool open() const noexcept { return tape_open_ || socket_open_; }
    bool tape() const noexcept { return tape_open_; }

    // Producer side, safe from a dedicated feed thread. lane 0 is the primary
    // line and lane 1 the backup; a tape replay uses lane 0.
    bool push(const SameEvent& e, int lane = 0) noexcept {
        if (lane < 0 || lane >= kLanes) return false;
        if (inbox_[lane].push(e)) return true;
        producer_drops_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    // Trading-thread side. Applies up to cap events, emits one quote per applied
    // event, and performs a snapshot resync when a sequence gap is observed.
    // Both socket lanes are drained round-robin so one line cannot starve the
    // other; a tape source is drained after the inboxes.
    int pump(int cap, Sink sink, void* user) noexcept {
        if (cap <= 0 || !ensure_slots()) return 0;
        int done = 0;
        SameEvent e{};
        int lane = 0;
        bool progress = true;
        while (done < cap && progress) {
            progress = false;
            for (int i = 0; i < kLanes && done < cap; ++i) {
                const int l = (lane + i) % kLanes;
                if (!inbox_[l].pop(e)) continue;
                const int64_t recv_ns = e.aux2 > 0 ? e.aux2 : feed_wall_ns();
                (void)apply_same(e, sink, user, recv_ns, l);
                ++done;
                progress = true;
            }
            lane = (lane + 1) % kLanes;
        }
        if (tape_open_) {
            while (done < cap) {
                if (buf_at_ >= buf_n_) {
                    uint32_t got = 0;
                    if (!reader_.rows(version_, row_at_, 128, buf_, 128, got) || got == 0) {
                        tape_open_ = false;
                        break;
                    }
                    row_at_ += got;
                    buf_n_ = got;
                    buf_at_ = 0;
                }
                (void)apply_same(buf_[buf_at_++], sink, user, feed_wall_ns(), 0);
                ++done;
            }
        }
        stats_.producer_drops = producer_drops_.load(std::memory_order_relaxed);
        return done;
    }

    bool apply(const SameEvent& e, Sink sink = nullptr, void* user = nullptr) noexcept {
        return apply_same(e, sink, user, feed_wall_ns(), 0);
    }
    bool apply(const MboNote& n, Sink sink = nullptr, void* user = nullptr) noexcept {
        SameEvent e = same_mbo(n, n.stamp_us, feed_wall_us());
        e.aux4 = static_cast<int64_t>(n.venue);
        return apply_same(e, sink, user, feed_wall_ns(), 0);
    }

    void set_snapshot_path(const char* path) noexcept {
        if (path) std::snprintf(snap_path_, sizeof snap_path_, "%s", path);
        else snap_path_[0] = '\0';
    }

    // Writes every active (venue, name) book. Called from a cold thread; the
    // trading thread must not be mutating the feed while this runs.
    bool save_snapshot(const char* path) const noexcept {
        if (!path || !path[0]) return false;
        std::FILE* f = std::fopen(path, "wb");
        if (!f) return false;
        SnapHeader h{};
        std::memcpy(h.magic, "PLMBSNP", 7);
        h.version = 1;
        h.slots = 0;
        for (int i = 0; i < slot_cap_; ++i)
            if (slots_[i].active) ++h.slots;
        bool ok = std::fwrite(&h, sizeof h, 1, f) == 1;
        for (int i = 0; ok && i < slot_cap_; ++i) {
            const Slot& s = slots_[i];
            if (!s.active) continue;
            BookSnapRow rows[kSnapRows];
            const int n = s.book.snapshot(rows, kSnapRows);
            if (n < 0) {
                ok = false;
                break;
            }
            SnapSlot sh{};
            sh.name = s.name;
            sh.venue = s.venue;
            // The snapshot carries the last venue sequence actually applied, so
            // a resync resumes from watch.next. book.arrival() is an internal
            // order counter and is unrelated to the feed sequence.
            sh.seq = s.watch.started ? s.watch.next - 1 : s.book.snap_seq();
            sh.tick = s.tick;
            sh.rows = static_cast<uint32_t>(n);
            ok = std::fwrite(&sh, sizeof sh, 1, f) == 1;
            if (ok && n > 0) {
                ok = std::fwrite(rows, sizeof rows[0], static_cast<std::size_t>(n), f) ==
                     static_cast<std::size_t>(n);
            }
        }
        std::fclose(f);
        return ok;
    }

    // Loads a snapshot written by save_snapshot() and remembers the path for
    // later gap resyncs.
    bool load_snapshot(const char* path) noexcept {
        if (!path || !path[0] || !ensure_slots()) return false;
        std::FILE* f = std::fopen(path, "rb");
        if (!f) return false;
        SnapHeader h{};
        bool ok = std::fread(&h, sizeof h, 1, f) == 1 && std::memcmp(h.magic, "PLMBSNP", 7) == 0 &&
                  h.version == 1;
        for (uint32_t i = 0; ok && i < h.slots; ++i) {
            SnapSlot sh{};
            ok = std::fread(&sh, sizeof sh, 1, f) == 1;
            if (!ok) break;
            Slot* s = find_or_create(sh.venue ? sh.venue : default_venue_, sh.name);
            if (!s) {
                ok = false;
                break;
            }
            if (sh.tick > 0) s->tick = sh.tick;
            BookSnapRow rows[kSnapRows];
            if (sh.rows > static_cast<uint32_t>(kSnapRows)) {
                ok = false;
                break;
            }
            if (sh.rows > 0) ok = std::fread(rows, sizeof rows[0], sh.rows, f) == sh.rows;
            if (ok) {
                s->book.load(rows, static_cast<int>(sh.rows), s->tick, sh.seq, &s->watch);
                s->need_snapshot = false;
                s->pending_n = 0;
                s->last_lane = -1;
            }
        }
        std::fclose(f);
        if (ok) std::snprintf(snap_path_, sizeof snap_path_, "%s", path);
        return ok;
    }

    bool top(uint16_t venue, uint32_t name, int64_t& bid, int64_t& bid_qty, int64_t& ask,
             int64_t& ask_qty) const noexcept {
        const Slot* s = find(venue, name);
        if (!s || !s->active) return false;
        return s->book.top(&bid, &bid_qty, &ask, &ask_qty);
    }

    int live(uint16_t venue, uint32_t name) const noexcept {
        const Slot* s = find(venue, name);
        return s && s->active ? s->book.live() : 0;
    }

    const FeedStats& stats() const noexcept { return stats_; }

    // Computes p50/p99 from the recent latency ring. Cold path.
    void refresh_stats() noexcept {
        const uint64_t n = std::min<uint64_t>(lat_n_, kLatCap);
        stats_.lat_n = n;
        if (n == 0) {
            stats_.p50_ns = stats_.p99_ns = stats_.max_ns = 0;
            return;
        }
        std::array<uint32_t, kLatCap> tmp{};
        std::memcpy(tmp.data(), lat_.data(), static_cast<std::size_t>(n) * sizeof(uint32_t));
        std::sort(tmp.begin(), tmp.begin() + static_cast<std::ptrdiff_t>(n));
        stats_.p50_ns = tmp[static_cast<std::size_t>(n / 2)];
        stats_.p99_ns = tmp[static_cast<std::size_t>((n * 99) / 100)];
        stats_.max_ns = tmp[static_cast<std::size_t>(n - 1)];
    }

private:
    struct Pending {
        SameEvent e{};
        int64_t recv_ns{0};
        int lane{0};
    };

    struct Slot {
        OrderBook<4096, 2048, 512> book;
        SeqWatch watch{};
        Pending pending[kPendingCap]{};
        uint32_t name{0};
        uint16_t venue{0};
        int16_t pending_n{0};
        int16_t last_lane{-1};
        int64_t tick{1};
        int64_t last_px{0};
        int64_t last_qty{0};
        bool active{false};
        bool need_snapshot{false};
    };

    struct SnapHeader {
        char magic[8]{};
        uint32_t version{0};
        uint32_t slots{0};
        uint64_t seq{0};
    };
    struct SnapSlot {
        uint32_t name{0};
        uint16_t venue{0};
        uint16_t pad{0};
        uint64_t seq{0};
        int64_t tick{0};
        uint32_t rows{0};
        uint32_t pad2{0};
    };

    static int clamp_slots(int n) noexcept {
        if (n < 1) return 1;
        if (n > kMaxSlots) return kMaxSlots;
        return n;
    }

    bool ensure_slots() noexcept {
        if (slots_) return true;
        slots_.reset(new (std::nothrow) Slot[slot_want_]);
        if (!slots_) return false;
        slot_cap_ = slot_want_;
        return true;
    }

    Slot* find(uint16_t venue, uint32_t name) noexcept {
        for (int i = 0; i < slot_cap_; ++i) {
            Slot& s = slots_[i];
            if (s.active && s.name == name && s.venue == venue) return &s;
        }
        return nullptr;
    }
    const Slot* find(uint16_t venue, uint32_t name) const noexcept {
        for (int i = 0; i < slot_cap_; ++i) {
            const Slot& s = slots_[i];
            if (s.active && s.name == name && s.venue == venue) return &s;
        }
        return nullptr;
    }

    Slot* find_or_create(uint16_t venue, uint32_t name) noexcept {
        if (!ensure_slots() || name == 0) return nullptr;
        if (Slot* s = find(venue, name)) return s;
        for (int i = 0; i < slot_cap_; ++i) {
            Slot& s = slots_[i];
            if (!s.active) {
                s = Slot{};
                s.name = name;
                s.venue = venue;
                s.tick = default_tick_;
                s.active = true;
                return &s;
            }
        }
        return nullptr;
    }

    bool apply_same(const SameEvent& e, Sink sink, void* user, int64_t recv_ns, int lane) noexcept {
        const uint16_t venue = e.aux4 > 0 ? static_cast<uint16_t>(e.aux4) : default_venue_;
        if (e.kind == static_cast<uint8_t>(SameKind::Snap)) return apply_snapshot_row(e, venue);
        if (e.kind != static_cast<uint8_t>(SameKind::Mbo)) return false;

        Slot* s = find_or_create(venue, e.name);
        if (!s) {
            ++stats_.dropped;
            return false;
        }
        if (s->need_snapshot && !try_resync(*s)) {
            ++stats_.dropped;
            return false;
        }
        if (e.seq == 0) {
            if (apply_event(*s, e, venue, sink, user, recv_ns)) return true;
            if (!resync_slot(*s)) {
                s->need_snapshot = true;
                ++stats_.dropped;
                return false;
            }
            return apply_event(*s, e, venue, sink, user, recv_ns);
        }

        if (!s->watch.started) {
            s->watch.started = 1;
            s->watch.next = e.seq;
            s->last_lane = static_cast<int16_t>(lane);
        }
        // take() applies the event only when it is the next sequence. A lower
        // sequence is a duplicate (A/B overlap) and an empty return means the
        // event is ahead of the hole.
        auto take = [&]() -> int {
            if (e.seq < s->watch.next) {
                ++stats_.duplicates;
                return 1;
            }
            if (e.seq != s->watch.next) return 0;
            if (!apply_event(*s, e, venue, sink, user, recv_ns)) return -1;
            ++s->watch.next;
            s->last_lane = static_cast<int16_t>(lane);
            (void)drain_pending(*s, sink, user);
            return 1;
        };

        int st = take();
        if (st != 0) return st > 0;

        // The event is ahead. A skip on the same line is a real venue gap; a
        // lead from the other A/B line is held briefly so the missing sequence
        // can arrive from its own source.
        if (lane == s->last_lane) {
            if (!resync_slot(*s)) {
                s->need_snapshot = true;
                ++stats_.dropped;
                return false;
            }
            st = take();
            if (st != 0) return st > 0;
            s->need_snapshot = true;
            ++stats_.dropped;
            return false;
        }
        prune_pending(*s);
        if (s->pending_n < kPendingCap) {
            stash_pending(*s, e, recv_ns, lane);
            return true;
        }
        if (!resync_slot(*s)) {
            s->need_snapshot = true;
            ++stats_.dropped;
            return false;
        }
        st = take();
        if (st != 0) return st > 0;
        if (s->pending_n < kPendingCap) {
            stash_pending(*s, e, recv_ns, lane);
            return true;
        }
        s->need_snapshot = true;
        ++stats_.dropped;
        return false;
    }

    bool apply_event(Slot& s, const SameEvent& e, uint16_t venue, Sink sink, void* user,
                     int64_t recv_ns) noexcept {
        BookEvent be{};
        be.id = e.id;
        be.px = e.px;
        be.qty = e.qty;
        be.ts_us = e.exch_us > 0 ? e.exch_us : e.local_us;
        be.side = e.side;
        be.act = e.act;
        if (!s.book.apply(be)) return false;
        if (e.act == static_cast<uint8_t>(BookAct::Trade)) {
            s.last_px = e.px;
            s.last_qty = e.qty;
        }
        Quote q{};
        q.name = e.name;
        q.exch_us = e.exch_us;
        // local_us is the event clock used by replay; recv_ns is when the feed
        // handler actually saw the event, and is what latency is measured from.
        q.local_us = e.local_us > 0 ? e.local_us : (recv_ns > 0 ? recv_ns / 1000 : feed_wall_us());
        q.last_px = s.last_px;
        q.last_qty = s.last_qty;
        (void)s.book.top(&q.bid_px, &q.bid_qty, &q.ask_px, &q.ask_qty);

        MboNote n{};
        n.id = e.id;
        n.seq = e.seq;
        n.px = e.px;
        n.qty = e.qty;
        n.stamp_us = e.exch_us;
        n.name = e.name;
        n.venue = venue;
        n.side = e.side;
        n.act = e.act;

        ++stats_.events;
        ++stats_.quotes;
        int64_t lat = feed_wall_ns() - recv_ns;
        if (recv_ns <= 0 || lat < 0) lat = 0;
        record_latency(lat > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(lat));
        if (sink) sink(user, n, q);
        return true;
    }

    void stash_pending(Slot& s, const SameEvent& e, int64_t recv_ns, int lane) noexcept {
        Pending& p = s.pending[s.pending_n++];
        p.e = e;
        p.recv_ns = recv_ns;
        p.lane = lane;
        ++stats_.reordered;
    }

    void prune_pending(Slot& s) noexcept {
        int n = 0;
        for (int i = 0; i < s.pending_n; ++i) {
            if (s.pending[i].e.seq < s.watch.next) {
                ++stats_.duplicates;
                continue;
            }
            if (n != i) s.pending[n] = s.pending[i];
            ++n;
        }
        s.pending_n = static_cast<int16_t>(n);
    }

    bool drain_pending(Slot& s, Sink sink, void* user) noexcept {
        for (;;) {
            prune_pending(s);
            int at = -1;
            for (int i = 0; i < s.pending_n; ++i) {
                if (s.pending[i].e.seq == s.watch.next) {
                    at = i;
                    break;
                }
            }
            if (at < 0) return true;
            const Pending p = s.pending[at];
            s.pending[at] = s.pending[--s.pending_n];
            const uint16_t venue = p.e.aux4 > 0 ? static_cast<uint16_t>(p.e.aux4) : default_venue_;
            if (!apply_event(s, p.e, venue, sink, user, p.recv_ns)) {
                s.pending_n = 0;
                s.need_snapshot = true;
                ++stats_.dropped;
                return false;
            }
            ++s.watch.next;
            s.last_lane = static_cast<int16_t>(p.lane);
        }
    }

    bool resync_slot(Slot& s) noexcept {
        ++stats_.gaps;
        if (!try_resync(s)) return false;
        ++stats_.resyncs;
        s.pending_n = 0;
        s.last_lane = -1;
        return true;
    }

    bool apply_snapshot_row(const SameEvent& e, uint16_t venue) noexcept {
        if (snap_n_ == 0) {
            snap_name_ = e.name;
            snap_venue_ = venue;
            snap_seq_ = e.seq;
        } else if (snap_name_ != e.name || snap_venue_ != venue) {
            snap_n_ = 0;
            ++stats_.dropped;
            return false;
        }
        if (snap_n_ >= kSnapRows) {
            snap_n_ = 0;
            ++stats_.dropped;
            return false;
        }
        BookSnapRow& r = snap_rows_[snap_n_++];
        r.id = e.id;
        r.px = e.px;
        r.qty = e.qty;
        r.side = e.side;
        for (int i = 0; i < 7; ++i) r.pad[i] = 0;
        if (!e.last) return true;
        Slot* s = find_or_create(snap_venue_, snap_name_);
        bool ok = s != nullptr;
        if (ok) {
            if (!s->book.load(snap_rows_, snap_n_, s->tick, snap_seq_ > 0 ? snap_seq_ : e.seq, &s->watch)) {
                s->need_snapshot = true;
                ok = false;
            } else {
                s->need_snapshot = false;
                s->pending_n = 0;
                s->last_lane = -1;
            }
        }
        snap_n_ = 0;
        if (ok) ++stats_.snapshots;
        else ++stats_.dropped;
        return ok;
    }

    bool try_resync(Slot& s) noexcept {
        if (!snap_path_[0]) return false;
        std::FILE* f = std::fopen(snap_path_, "rb");
        if (!f) return false;
        SnapHeader h{};
        bool ok = std::fread(&h, sizeof h, 1, f) == 1 && std::memcmp(h.magic, "PLMBSNP", 7) == 0 &&
                  h.version == 1;
        bool hit = false;
        for (uint32_t i = 0; ok && i < h.slots; ++i) {
            SnapSlot sh{};
            if (std::fread(&sh, sizeof sh, 1, f) != 1) {
                ok = false;
                break;
            }
            if (sh.rows > static_cast<uint32_t>(kSnapRows)) {
                ok = false;
                break;
            }
            if (sh.venue == s.venue && sh.name == s.name) {
                BookSnapRow rows[kSnapRows];
                if (sh.rows > 0 && std::fread(rows, sizeof rows[0], sh.rows, f) != sh.rows) {
                    ok = false;
                    break;
                }
                if (sh.tick > 0) s.tick = sh.tick;
                hit = s.book.load(rows, static_cast<int>(sh.rows), s.tick, sh.seq, &s.watch);
                s.need_snapshot = !hit;
                if (hit) {
                    s.pending_n = 0;
                    s.last_lane = -1;
                }
                break;
            }
            if (std::fseek(f, static_cast<long>(sh.rows * sizeof(BookSnapRow)), SEEK_CUR) != 0) {
                ok = false;
                break;
            }
        }
        std::fclose(f);
        return ok && hit;
    }

    void record_latency(uint32_t ns) noexcept {
        lat_[lat_n_ % kLatCap] = ns;
        ++lat_n_;
    }

    void reader_loop(int lane) noexcept {
        if (udp_[lane]) {
            reader_udp(lane);
            return;
        }
        const int fd = fd_[lane];
        while (!stop_.load(std::memory_order_acquire)) {
            uint32_t len = 0;
            if (!recv_full(fd, &len, sizeof len)) break;
            if (len != sizeof(SameEvent)) {
                char sink[256];
                uint32_t left = len;
                while (left > 0 && !stop_.load(std::memory_order_acquire)) {
                    const uint32_t take = left < sizeof sink ? left : static_cast<uint32_t>(sizeof sink);
                    if (!recv_full(fd, sink, take)) return;
                    left -= take;
                }
                producer_drops_.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            SameEvent e{};
            if (!recv_full(fd, &e, sizeof e)) break;
            e.local_us = feed_wall_us();
            // The wire frame does not carry a receive stamp; the reader writes
            // the monotonic nanosecond clock into aux2, which MBO rows leave
            // unused, so the trading thread can measure true ingress latency.
            e.aux2 = feed_wall_ns();
            if (!inbox_[lane].push(e)) producer_drops_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void reader_udp(int lane) noexcept {
        const int fd = fd_[lane];
        while (!stop_.load(std::memory_order_acquire)) {
            SameEvent e{};
            const ssize_t n = ::recv(fd, &e, sizeof e, 0);
            if (n < 0) {
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
                break;
            }
            if (n != static_cast<ssize_t>(sizeof e)) {
                producer_drops_.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            e.local_us = feed_wall_us();
            e.aux2 = feed_wall_ns();
            if (!inbox_[lane].push(e)) producer_drops_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    bool recv_full(int fd, void* out, std::size_t n) noexcept {
        auto* p = static_cast<char*>(out);
        std::size_t got = 0;
        while (got < n) {
            const ssize_t r = ::recv(fd, p + got, n - got, 0);
            if (r <= 0) {
                if (r < 0 && errno == EINTR) continue;
                return false;
            }
            got += static_cast<std::size_t>(r);
        }
        return true;
    }

    MboTapeReader reader_{};
    std::unique_ptr<Slot[]> slots_{};
    int slot_cap_{0};
    int slot_want_{kDefaultSlots};
    SpscRing<SameEvent, kInboxCap> inbox_[kLanes]{};
    FeedStats stats_{};
    std::array<uint32_t, kLatCap> lat_{};
    uint64_t lat_n_{0};
    std::atomic<uint64_t> producer_drops_{0};

    BookSnapRow snap_rows_[kSnapRows]{};
    int snap_n_{0};
    uint32_t snap_name_{0};
    uint16_t snap_venue_{0};
    uint64_t snap_seq_{0};

    uint32_t version_{0};
    uint64_t row_at_{0};
    SameEvent buf_[128]{};
    uint32_t buf_at_{0};
    uint32_t buf_n_{0};

    int fd_[kLanes]{-1, -1};
    bool udp_[kLanes]{};
    std::atomic<bool> stop_{true};
    std::thread thread_[kLanes]{};
    bool tape_open_{false};
    bool socket_open_{false};
    uint16_t default_venue_{1};
    int64_t default_tick_{1};
    char snap_path_[512]{};
};

} // namespace feed
} // namespace pitlane
