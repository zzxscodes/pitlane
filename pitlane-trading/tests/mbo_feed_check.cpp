#include "venue_hub.hpp"

#include <pitlane/feed/mbo_feed.hpp>

#include <cstdio>
#include <cstring>
#include <string>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL %s\n", what);
        ++failures;
    }
}

constexpr int64_t kBase = 1700000000000000ll;

pitlane::SameEvent snap(uint32_t name, uint64_t id, int64_t px, int64_t qty, uint8_t side, uint64_t seq,
                        int last, int64_t ts) {
    pitlane::SameEvent e = pitlane::same_snap(name, id, px, qty, side, seq, last, ts, ts);
    e.aux = 1;
    return e;
}

pitlane::SameEvent mbo(uint32_t name, uint16_t venue, uint64_t id, uint64_t seq, int64_t px, int64_t qty,
                       uint8_t side, uint8_t act, int64_t ts) {
    pitlane::MboNote n{};
    n.name = name;
    n.venue = venue;
    n.id = id;
    n.seq = seq;
    n.px = px;
    n.qty = qty;
    n.side = side;
    n.act = act;
    n.stamp_us = ts;
    return pitlane::same_mbo(n, ts, ts);
}

struct Capture {
    pitlane::MboNote note{};
    pitlane::Quote quote{};
    int n{0};
};

void sink(void* user, const pitlane::MboNote& note, const pitlane::Quote& quote) noexcept {
    auto* c = static_cast<Capture*>(user);
    c->note = note;
    c->quote = quote;
    ++c->n;
}

bool top(const pitlane::feed::MboFeed& f, uint32_t name, int64_t& bid, int64_t& bq, int64_t& ask,
         int64_t& aq) {
    return f.top(1, name, bid, bq, ask, aq);
}

void feed_quotes_and_snapshot() {
    pitlane::feed::MboFeed f;
    check(f.apply(snap(1, 1001, 1000000, 1, 1, 1, 0, kBase)), "snap bid");
    check(f.apply(snap(1, 1002, 1000010, 1, 2, 1, 1, kBase)), "snap ask");
    Capture c{};
    check(f.apply(mbo(1, 1, 1003, 2, 1000011, 1, 2, static_cast<uint8_t>(pitlane::BookAct::Add),
                      kBase + 1),
                  sink, &c),
          "add ask");
    check(c.n == 1, "quote emitted");
    check(c.quote.bid_px == 1000000 && c.quote.ask_px == 1000010, "quote top");
    check(c.quote.bid_qty == 1 && c.quote.ask_qty == 1, "quote qty");
    check(c.note.venue == 1 && c.note.name == 1, "note identity");

    int64_t bid = 0, bq = 0, ask = 0, aq = 0;
    check(top(f, 1, bid, bq, ask, aq) && bid == 1000000 && ask == 1000010, "book top");
    check(f.apply(mbo(1, 1, 1001, 3, 1000000, 1, 1, static_cast<uint8_t>(pitlane::BookAct::Trade),
                      kBase + 2),
                  sink, &c),
          "trade bid");
    check(c.quote.last_px == 1000000 && c.quote.last_qty == 1, "trade print");
    check(f.apply(mbo(1, 1, 1004, 4, 999990, 1, 1, static_cast<uint8_t>(pitlane::BookAct::Add),
                      kBase + 3)),
          "add bid");
    check(f.live(1, 1) == 3, "live orders");

    char path[128]{};
    std::snprintf(path, sizeof path, "/tmp/pitlane_feed_snap_%ld.bin", static_cast<long>(::getpid()));
    check(f.save_snapshot(path), "save snapshot");
    pitlane::feed::MboFeed restored;
    check(restored.load_snapshot(path), "load snapshot");
    int64_t rb = 0, rbq = 0, ra = 0, raq = 0;
    check(top(restored, 1, rb, rbq, ra, raq) && rb == 999990 && ra == 1000010, "restored top");
    check(restored.live(1, 1) == 3, "restored live");
    std::remove(path);
}

void feed_gap_resync() {
    char path[128]{};
    std::snprintf(path, sizeof path, "/tmp/pitlane_feed_gap_%ld.bin", static_cast<long>(::getpid()));
    pitlane::feed::MboFeed f;
    f.set_snapshot_path(path);
    check(f.apply(snap(1, 2001, 1000000, 2, 1, 1, 0, kBase)), "gap snap bid");
    check(f.apply(snap(1, 2002, 1000010, 2, 2, 1, 1, kBase)), "gap snap ask");
    check(f.apply(mbo(1, 1, 2003, 2, 1000000, 1, 1, static_cast<uint8_t>(pitlane::BookAct::Add),
                      kBase + 1)),
          "gap pre add");
    check(f.apply(mbo(1, 1, 2001, 3, 1000000, 1, 1, static_cast<uint8_t>(pitlane::BookAct::Trade),
                      kBase + 2)),
          "gap pre trade");
    check(f.save_snapshot(path), "gap snapshot");

    // seq 4 is missing: the book rejects seq 5, reloads the seq-3 snapshot,
    // and keeps the slot frozen until the missing seq 4 arrives.
    check(!f.apply(mbo(1, 1, 2004, 5, 1000000, 1, 1, static_cast<uint8_t>(pitlane::BookAct::Add),
                       kBase + 3)),
          "gap detected");
    check(f.stats().gaps >= 1, "gap counted");
    check(f.stats().resyncs >= 1, "resync counted");
    check(f.apply(mbo(1, 1, 2004, 4, 1000000, 1, 1, static_cast<uint8_t>(pitlane::BookAct::Add),
                      kBase + 3)),
          "gap refill");
    int64_t bid = 0, bq = 0, ask = 0, aq = 0;
    check(top(f, 1, bid, bq, ask, aq) && bid == 1000000, "gap recovered top");
    std::remove(path);
}

void venue_note_routing() {
    trading_venue::VenueHub hub;
    check(hub.attach(2, 0), "venue attach");
    pitlane::MboNote bid{};
    bid.name = 1;
    bid.venue = 2;
    bid.id = 3001;
    bid.seq = 1;
    bid.px = 1000000;
    bid.qty = 7;
    bid.side = 1;
    bid.act = static_cast<uint8_t>(pitlane::BookAct::Add);
    bid.stamp_us = kBase;
    check(hub.on_note(bid), "venue note bid");
    pitlane::MboNote ask = bid;
    ask.id = 3002;
    ask.seq = 2;
    ask.px = 1000010;
    ask.qty = 9;
    ask.side = 2;
    check(hub.on_note(ask), "venue note ask");
    int64_t bp = 0, bq = 0, ap = 0, aq = 0;
    const auto* b = hub.books().book(2);
    check(b && b->top(&bp, &bq, &ap, &aq), "venue book top");
    check(bp == 1000000 && bq == 7 && ap == 1000010 && aq == 9, "venue book values");
}

void feed_runtime_slots() {
    pitlane::feed::MboFeed f(16);
    check(f.slots() == 16 && f.set_slots(16), "slot config");
    for (uint32_t name = 1; name <= 12; ++name) {
        check(f.apply(snap(name, 4000 + name * 2, 1000000, 1, 1, 1, 0, kBase)), "slot snap bid");
        check(f.apply(snap(name, 4001 + name * 2, 1000010, 1, 2, 1, 1, kBase)), "slot snap ask");
    }
    for (uint32_t name = 1; name <= 12; ++name) {
        int64_t bid = 0, bq = 0, ask = 0, aq = 0;
        check(f.top(1, name, bid, bq, ask, aq) && bid == 1000000 && ask == 1000010, "slot top");
    }
}

void snapshot_venue_sequence() {
    char path[128]{};
    std::snprintf(path, sizeof path, "/tmp/pitlane_feed_seq_%ld.bin", static_cast<long>(::getpid()));
    pitlane::feed::MboFeed f;
    f.set_snapshot_path(path);
    check(f.apply(snap(1, 5001, 1000000, 1, 1, 100, 0, kBase)), "seq snap bid");
    check(f.apply(snap(1, 5002, 1000010, 1, 2, 100, 1, kBase)), "seq snap ask");
    for (uint64_t s = 101; s <= 103; ++s) {
        check(f.apply(mbo(1, 1, 5000 + s, s, 1000000, 1, 1,
                          static_cast<uint8_t>(pitlane::BookAct::Add), kBase + static_cast<int64_t>(s))),
              "seq add");
    }
    check(f.save_snapshot(path), "seq save");
    pitlane::feed::MboFeed restored;
    check(restored.load_snapshot(path), "seq load");
    check(restored.apply(mbo(1, 1, 6001, 104, 1000000, 1, 1,
                             static_cast<uint8_t>(pitlane::BookAct::Add), kBase + 104)),
          "seq resume");
    check(restored.stats().gaps == 0, "seq resume without gap");
    const uint64_t before = restored.stats().events;
    check(restored.apply(mbo(1, 1, 6002, 103, 1000000, 1, 1,
                             static_cast<uint8_t>(pitlane::BookAct::Add), kBase + 105)),
          "seq duplicate accepted");
    check(restored.stats().duplicates == 1, "seq duplicate counted");
    check(restored.stats().events == before, "seq duplicate no event");
    check(restored.live(1, 1) >= 3, "seq restored live");
    std::remove(path);
}

void feed_two_lines() {
    pitlane::feed::MboFeed f;
    check(f.push(mbo(1, 1, 7001, 1, 1000000, 1, 1, static_cast<uint8_t>(pitlane::BookAct::Add), kBase + 1), 0),
          "line0 seq1");
    check(f.push(mbo(1, 1, 7003, 3, 1000002, 1, 1, static_cast<uint8_t>(pitlane::BookAct::Add), kBase + 3), 1),
          "line1 seq3 ahead");
    check(f.push(mbo(1, 1, 7002, 2, 1000010, 1, 2, static_cast<uint8_t>(pitlane::BookAct::Add), kBase + 2), 0),
          "line0 seq2");
    Capture c{};
    check(f.pump(10, sink, &c) == 3, "line pump");
    check(f.stats().events == 3, "line events");
    check(f.stats().gaps == 0, "line no gap");
    check(f.stats().reordered >= 1, "line reordered");
    check(f.live(1, 1) == 3, "line live");
    check(f.push(mbo(1, 1, 7003, 3, 1000002, 1, 1, static_cast<uint8_t>(pitlane::BookAct::Add), kBase + 4), 0),
          "line duplicate");
    check(f.pump(4, sink, &c) == 1, "line duplicate pump");
    check(f.stats().duplicates == 1, "line duplicate counted");
    check(f.stats().events == 3, "line duplicate no event");
}

void feed_stress() {
    pitlane::feed::MboFeed f(4);
    constexpr int kEvents = 1000000;
    uint64_t id = 1;
    bool add = true;
    for (int i = 0; i < kEvents; ++i) {
        const uint64_t seq = static_cast<uint64_t>(i + 1);
        const uint8_t act = add ? static_cast<uint8_t>(pitlane::BookAct::Add)
                                : static_cast<uint8_t>(pitlane::BookAct::Cancel);
        check(f.push(mbo(1, 1, id, seq, 1000000, 1, 1, act, kBase + static_cast<int64_t>(seq)), 0),
              "stress push");
        if ((i & 1023) == 1023) (void)f.pump(4096, nullptr, nullptr);
        if (!add) ++id;
        add = !add;
    }
    (void)f.pump(4096, nullptr, nullptr);
    check(f.stats().events == kEvents, "stress events");
    check(f.stats().gaps == 0, "stress gaps");
    check(f.stats().dropped == 0, "stress drops");
    check(f.stats().producer_drops == 0, "stress producer drops");
    check(f.stats().duplicates == 0, "stress duplicates");
}

class UnixServer {
public:
    ~UnixServer() {
        close_peer();
        if (fd_ >= 0) ::close(fd_);
        if (!path_.empty()) ::unlink(path_.c_str());
    }

    bool open(const char* path) {
        path_ = path;
        ::unlink(path);
        fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd_ < 0) return false;
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::snprintf(addr.sun_path, sizeof addr.sun_path, "%s", path);
        if (::bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) return false;
        return ::listen(fd_, 1) == 0;
    }

    bool accept_one() {
        peer_ = ::accept(fd_, nullptr, nullptr);
        return peer_ >= 0;
    }

    bool write_all(const void* p, std::size_t n) {
        const auto* b = static_cast<const char*>(p);
        std::size_t sent = 0;
        while (sent < n) {
            const ssize_t r = ::send(peer_, b + sent, n - sent, 0);
            if (r <= 0) return false;
            sent += static_cast<std::size_t>(r);
        }
        return true;
    }

    bool frame(const void* p, uint32_t n) {
        return write_all(&n, sizeof n) && write_all(p, n);
    }

    void close_peer() {
        if (peer_ >= 0) ::close(peer_);
        peer_ = -1;
    }

private:
    int fd_{-1};
    int peer_{-1};
    std::string path_{};
};

void socket_fault_frames() {
    char path[128]{};
    std::snprintf(path, sizeof path, "/tmp/pitlane_feed_sock_%ld.sock", static_cast<long>(::getpid()));
    UnixServer server;
    check(server.open(path), "socket listen");
    pitlane::feed::MboFeed f;
    check(f.start_unix(path), "socket connect");
    check(server.accept_one(), "socket accept");

    // A frame whose length is not sizeof(SameEvent) is discarded and counted.
    const uint32_t bad = 4;
    check(server.write_all(&bad, sizeof bad) && server.write_all("junk", 4), "socket bad frame");
    const pitlane::SameEvent ok =
        mbo(1, 1, 8001, 1, 1000000, 1, 1, static_cast<uint8_t>(pitlane::BookAct::Add), kBase);
    check(server.frame(&ok, sizeof ok), "socket good frame");
    int waited = 0;
    while ((f.stats().producer_drops == 0 || f.stats().events == 0) && waited < 500) {
        (void)f.pump(8, nullptr, nullptr);
        ::usleep(1000);
        ++waited;
    }
    check(f.stats().producer_drops >= 1, "socket bad length counted");
    check(f.stats().events >= 1, "socket good event applied");

    // A half frame followed by a close must not hang or crash the reader.
    const uint32_t len = static_cast<uint32_t>(sizeof(pitlane::SameEvent));
    check(server.write_all(&len, sizeof len) &&
              server.write_all(&ok, sizeof ok / 2), "socket partial frame");
    server.close_peer();
    f.stop();
    check(true, "socket stop after partial frame");
}

void socket_two_lines() {
    char pa[128]{};
    char pb[128]{};
    std::snprintf(pa, sizeof pa, "/tmp/pitlane_feed_a_%ld.sock", static_cast<long>(::getpid()));
    std::snprintf(pb, sizeof pb, "/tmp/pitlane_feed_b_%ld.sock", static_cast<long>(::getpid()));
    UnixServer sa;
    UnixServer sb;
    check(sa.open(pa) && sb.open(pb), "ab listen");
    pitlane::feed::MboFeed f;
    check(f.start_unix(pa), "ab connect a");
    check(f.start_unix(pb, 1, 1, 1), "ab connect b");
    check(sa.accept_one() && sb.accept_one(), "ab accept");

    const auto send = [](UnixServer& s, uint64_t seq, uint64_t id, int64_t px, uint8_t side) {
        const pitlane::SameEvent e =
            mbo(1, 1, id, seq, px, 1, side, static_cast<uint8_t>(pitlane::BookAct::Add),
                kBase + static_cast<int64_t>(seq));
        return s.frame(&e, sizeof e);
    };
    check(send(sa, 1, 9001, 1000000, 1), "ab seq1");
    check(send(sb, 3, 9003, 1000002, 1), "ab seq3 ahead");
    int waited = 0;
    while (f.stats().reordered == 0 && waited < 500) {
        (void)f.pump(8, nullptr, nullptr);
        ::usleep(1000);
        ++waited;
    }
    check(f.stats().reordered >= 1, "ab reordered");
    check(send(sa, 2, 9002, 1000010, 2), "ab seq2");
    waited = 0;
    while (f.stats().events < 3 && waited < 500) {
        (void)f.pump(8, nullptr, nullptr);
        ::usleep(1000);
        ++waited;
    }
    check(f.stats().events == 3, "ab events");
    check(f.stats().gaps == 0, "ab no gap");
    check(f.live(1, 1) == 3, "ab live");

    check(send(sb, 3, 9003, 1000002, 1), "ab duplicate");
    waited = 0;
    while (f.stats().duplicates == 0 && waited < 500) {
        (void)f.pump(8, nullptr, nullptr);
        ::usleep(1000);
        ++waited;
    }
    check(f.stats().duplicates >= 1, "ab duplicate counted");
    check(f.stats().events == 3, "ab duplicate no event");
    sa.close_peer();
    sb.close_peer();
    f.stop();
}

void udp_feed_frames() {
    pitlane::feed::MboFeed f;
    uint16_t port = 0;
    for (int i = 0; i < 20 && port == 0; ++i) {
        const uint16_t p = static_cast<uint16_t>(39000 + ((::getpid() + i * 17) % 20000));
        if (f.start_udp("0.0.0.0", p)) port = p;
    }
    check(port != 0, "udp start");
    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    check(fd >= 0, "udp client");
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const pitlane::SameEvent e =
        mbo(1, 1, 9501, 1, 1000000, 1, 1, static_cast<uint8_t>(pitlane::BookAct::Add), kBase);
    check(::sendto(fd, &e, sizeof e, 0, reinterpret_cast<sockaddr*>(&to), sizeof to) ==
              static_cast<ssize_t>(sizeof e),
          "udp send");
    const char junk[4] = {'x', 'x', 'x', 'x'};
    check(::sendto(fd, junk, sizeof junk, 0, reinterpret_cast<sockaddr*>(&to), sizeof to) ==
              static_cast<ssize_t>(sizeof junk),
          "udp bad send");
    int waited = 0;
    while ((f.stats().events == 0 || f.stats().producer_drops == 0) && waited < 500) {
        (void)f.pump(8, nullptr, nullptr);
        ::usleep(1000);
        ++waited;
    }
    check(f.stats().events >= 1, "udp event applied");
    check(f.stats().producer_drops >= 1, "udp bad datagram counted");
    ::close(fd);
    f.stop();
}

} // namespace

int main() {
    feed_quotes_and_snapshot();
    feed_gap_resync();
    venue_note_routing();
    feed_runtime_slots();
    snapshot_venue_sequence();
    feed_two_lines();
    feed_stress();
    socket_fault_frames();
    socket_two_lines();
    udp_feed_frames();
    if (failures == 0) std::printf("mbo feed ok\n");
    else std::printf("mbo feed failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
