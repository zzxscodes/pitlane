// Consensus core checks. Three nodes run over a virtual clock and an
// in-memory router: election, replication, leader loss, catch-up, no-quorum
// refusal, and snapshot compaction.

#include "pitlane/cluster/proto.hpp"
#include "pitlane/cluster/raft.hpp"
#include "pitlane/cluster/transport.hpp"
#include "pitlane/cluster/wal.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>

namespace {

int g_fails = 0;

void expect(bool cond, const char* what) {
    if (cond) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++g_fails;
}

using pitlane::cluster::Entry;
using pitlane::cluster::EntryKind;
using pitlane::cluster::Raft;
using pitlane::cluster::Role;

constexpr int kCap = 256;
constexpr int kNodes = 3;

struct Node {
    Raft<kCap> raft{};
    int64_t applied[kCap]{};
    int n_applied{0};
    int64_t applied_term[kCap]{};
    int64_t term_saved{-1};
    int64_t vote_saved{-2};
    bool alive{true};
};

struct Net {
    Node* node[kNodes]{};
    struct Pending {
        int from;
        int to;
        int64_t at;
        uint16_t len;
        uint8_t buf[pitlane::cluster::kMaxFrame];
    };
    Pending q[256]{};
    int qn{0};

    void enqueue(int64_t now) {
        for (int i = 0; i < kNodes; ++i) {
            if (!node[i] || !node[i]->alive) continue;
            Raft<kCap>::Out out{};
            while (node[i]->raft.poll_out(out)) {
                if (qn >= 256) break;
                if (out.to >= kNodes) continue;
                Pending& p = q[qn++];
                p.from = i;
                p.to = out.to;
                p.at = now + 200;
                p.len = out.len;
                std::memcpy(p.buf, out.buf, out.len);
            }
        }
    }

    void deliver(int64_t now) {
        for (int i = 0; i < qn;) {
            if (q[i].at > now) {
                ++i;
                continue;
            }
            Pending p = q[i];
            q[i] = q[--qn];
            if (!node[p.from] || !node[p.to]) continue;
            if (!node[p.from]->alive || !node[p.to]->alive) continue;
            node[p.to]->raft.on_datagram(p.buf, p.len, now);
        }
    }

    void pump(int64_t now) {
        deliver(now);
        for (int i = 0; i < kNodes; ++i) {
            if (node[i] && node[i]->alive) node[i]->raft.tick(now);
        }
        enqueue(now);
    }

    void run(int64_t from, int64_t to, int step_us = 1000) {
        for (int64_t t = from; t < to; t += step_us) pump(t);
    }
};

void on_apply(void* user, const Entry& e) {
    auto* n = static_cast<Node*>(user);
    if (e.kind == static_cast<uint8_t>(EntryKind::Noop)) return;
    if (n->n_applied < kCap) {
        n->applied[n->n_applied] = e.index;
        n->applied_term[n->n_applied] = e.term;
        ++n->n_applied;
    }
}

void on_meta(void* user, int64_t term, int64_t voted_for) {
    auto* n = static_cast<Node*>(user);
    n->term_saved = term;
    n->vote_saved = voted_for;
}

void on_entry(void*, const Entry&) {}

void setup(Node (&nodes)[kNodes], Net& net) {
    for (int i = 0; i < kNodes; ++i) {
        nodes[i] = Node{};
        nodes[i].raft.init(i, kNodes, 0x1234u + static_cast<uint64_t>(i) * 7919u);
        nodes[i].raft.set_timings(150000, 300000, 50000);
        nodes[i].raft.set_sinks(on_meta, on_entry, on_apply, &nodes[i]);
        net.node[i] = &nodes[i];
    }
}

int leader_count(Node (&nodes)[kNodes]) {
    int n = 0;
    for (int i = 0; i < kNodes; ++i) {
        if (nodes[i].alive && nodes[i].raft.role() == Role::Leader) ++n;
    }
    return n;
}

int find_leader(Node (&nodes)[kNodes]) {
    for (int i = 0; i < kNodes; ++i) {
        if (nodes[i].alive && nodes[i].raft.role() == Role::Leader) return i;
    }
    return -1;
}

void check_election_and_replicate() {
    static Node nodes[kNodes];
    Net net{};
    setup(nodes, net);

    net.run(0, 3000000);
    expect(leader_count(nodes) == 1, "one leader after election");
    const int lead = find_leader(nodes);
    expect(lead >= 0, "leader exists");
    if (lead < 0) return;

    int64_t last = 0;
    for (int i = 0; i < 5; ++i) {
        uint8_t payload[8];
        std::memcpy(payload, &i, sizeof i);
        const int64_t idx = nodes[lead].raft.submit(EntryKind::Intent, payload, sizeof payload, 0);
        expect(idx > 0, "leader accepts submit");
        if (idx > last) last = idx;
    }
    net.run(3000000, 6000000);

    for (int i = 0; i < kNodes; ++i) {
        expect(nodes[i].n_applied == 5, "every node applied five intents");
        expect(nodes[i].raft.commit_index() >= last, "commit reached the last submit");
        for (int k = 0; k < nodes[i].n_applied; ++k) {
            expect(nodes[i].applied[k] == nodes[lead].applied[k], "same order on every node");
        }
    }
    // Duplicate applies would grow the count past five.
    net.run(6000000, 7000000);
    for (int i = 0; i < kNodes; ++i) expect(nodes[i].n_applied == 5, "no duplicate apply");
}

void check_leader_loss() {
    static Node nodes[kNodes];
    Net net{};
    setup(nodes, net);
    net.run(0, 3000000);
    const int first = find_leader(nodes);
    expect(first >= 0, "first leader");
    if (first < 0) return;

    uint8_t p0 = 1;
    expect(nodes[first].raft.submit(EntryKind::Intent, &p0, 1, 0) > 0, "first term intent");
    net.run(3000000, 5000000);

    nodes[first].alive = false;
    net.run(5000000, 9000000);
    expect(leader_count(nodes) == 1, "survivors elect one leader");
    const int second = find_leader(nodes);
    expect(second >= 0 && second != first, "new leader differs");
    if (second < 0) return;

    uint8_t p1 = 2;
    const int64_t idx = nodes[second].raft.submit(EntryKind::Intent, &p1, 1, 0);
    expect(idx > 0, "new leader accepts submit");
    net.run(9000000, 11000000);
    for (int i = 0; i < kNodes; ++i) {
        if (!nodes[i].alive) continue;
        expect(nodes[i].n_applied == 2, "survivors applied both intents once");
    }

    // The old leader rejoins with a stale log and must catch up, not fork.
    nodes[first].alive = true;
    net.run(11000000, 16000000);
    for (int i = 0; i < kNodes; ++i) {
        expect(nodes[i].n_applied == 2, "rejoined node catches up once");
        expect(nodes[i].applied[0] == nodes[second].applied[0], "same first index");
        expect(nodes[i].applied[1] == nodes[second].applied[1], "same second index");
    }
    expect(leader_count(nodes) == 1, "one leader after heal");
}

void check_no_quorum() {
    static Node nodes[kNodes];
    Net net{};
    setup(nodes, net);
    net.run(0, 3000000);
    const int lead = find_leader(nodes);
    expect(lead >= 0, "quorum leader");
    if (lead < 0) return;

    for (int i = 0; i < kNodes; ++i) {
        if (i != lead) nodes[i].alive = false;
    }
    const int64_t before = nodes[lead].raft.commit_index();
    const int applied_before = nodes[lead].n_applied;
    uint8_t p = 9;
    const int64_t idx = nodes[lead].raft.submit(EntryKind::Intent, &p, 1, 0);
    expect(idx > 0, "leader still appends locally");
    net.run(3000000, 6000000);
    expect(nodes[lead].raft.commit_index() == before, "no commit without a quorum");
    expect(nodes[lead].n_applied == applied_before, "no apply without a quorum");

    // A lone follower cannot win either.
    nodes[lead].alive = false;
    int other = (lead + 1) % kNodes;
    if (other == lead) other = (lead + 2) % kNodes;
    nodes[other].alive = true;
    net.run(6000000, 9000000);
    expect(nodes[other].raft.role() != Role::Leader, "lone follower cannot lead");
}

void check_single_node() {
    static Node node;
    node = Node{};
    node.raft.init(0, 1, 7);
    node.raft.set_timings(1000, 2000, 1000);
    node.raft.set_sinks(on_meta, on_entry, on_apply, &node);
    node.raft.tick(0);
    node.raft.tick(3000);
    expect(node.raft.role() == Role::Leader, "single node leads itself");
    uint8_t p = 3;
    const int64_t idx = node.raft.submit(EntryKind::Intent, &p, 1, 0);
    expect(idx > 0 && node.raft.commit_index() == idx, "single node commits at once");
    expect(node.n_applied == 1, "single node applied once");
}

void check_compact_and_restore() {
    Raft<16> r;
    r.init(0, 1, 11);
    r.set_timings(1000, 2000, 1000);
    r.tick(0);
    r.tick(3000);
    expect(r.role() == Role::Leader, "compact leader");
    for (int i = 0; i < 6; ++i) {
        uint8_t p = static_cast<uint8_t>(i);
        (void)r.submit(EntryKind::Intent, &p, 1, 0);
    }
    expect(r.last_index() == 7, "noop plus six entries");
    expect(r.compact(4), "compact prefix");
    expect(r.snapshot_index() == 4 && r.last_index() == 7, "compaction keeps the tail");
    expect(r.last_term() == r.term(), "tail term survives");

    Raft<16> restored;
    restored.init(0, 3, 5);
    restored.restore_meta(9, 1);
    Entry e{};
    pitlane::cluster::entry_fill(e, 1, 9, EntryKind::Intent, "ab", 2);
    expect(restored.restore_entry(e), "restore first entry");
    pitlane::cluster::entry_fill(e, 2, 9, EntryKind::Intent, "cd", 2);
    expect(restored.restore_entry(e), "restore second entry");
    expect(restored.last_index() == 2 && restored.term() == 9, "restored state");
    pitlane::cluster::entry_fill(e, 4, 9, EntryKind::Intent, "no", 2);
    expect(!restored.restore_entry(e), "restore rejects a gap");
}

void check_protocol() {
    pitlane::cluster::VoteReq vote{};
    vote.to = 2;
    vote.term = 7;
    vote.last_index = 12;
    vote.last_term = 6;
    uint8_t buf[pitlane::cluster::kMaxFrame]{};
    std::size_t n = 0;
    expect(pitlane::cluster::pack_msg(pitlane::cluster::Msg::VoteReq, 1, 1234, vote, buf, sizeof buf, &n),
           "pack vote");
    expect(n == sizeof(pitlane::cluster::Head) + sizeof(vote), "vote length");
    pitlane::cluster::Head head{};
    pitlane::cluster::VoteReq out{};
    expect(pitlane::cluster::unpack_msg(buf, n, head, out), "unpack vote");
    expect(head.from == 1 && head.type == static_cast<uint8_t>(pitlane::cluster::Msg::VoteReq) &&
               head.stamp_us == 1234 && out.term == 7 && out.last_index == 12,
           "vote fields");
    buf[30] ^= 0xffu;
    expect(!pitlane::cluster::unpack_msg(buf, n, head, out), "corrupt vote rejected");
    buf[30] ^= 0xffu;
    expect(!pitlane::cluster::unpack_msg(buf, n - 1, head, out), "short vote rejected");

    Entry e{};
    expect(!pitlane::cluster::entry_fill(e, 1, 1, EntryKind::Intent, nullptr, 4), "null payload rejected");
    uint8_t big[pitlane::cluster::kMaxPayload + 1]{};
    expect(!pitlane::cluster::entry_fill(e, 1, 1, EntryKind::Intent, big, sizeof big), "oversized payload rejected");
}

void check_transport() {
    using pitlane::UdpAddr;
    using pitlane::cluster::UdpMesh;
    UdpMesh a;
    UdpMesh b;
    UdpAddr bind{};
    pitlane::udp_addr("127.0.0.1", 0, bind);
    expect(a.open(bind), "mesh socket a");
    const uint16_t pa = a.local_port();
    uint16_t pb = 0;
    for (int attempt = 0; attempt < 8; ++attempt) {
        expect(b.open(bind), "mesh socket b");
        pb = b.local_port();
        if (pb != 0 && pb != pa) break;
        b.close();
    }
    expect(pa != 0 && pb != 0 && pa != pb, "mesh ephemeral ports");

    UdpAddr aa{};
    UdpAddr bb{};
    pitlane::udp_addr("127.0.0.1", pa, aa);
    pitlane::udp_addr("127.0.0.1", pb, bb);
    expect(a.set_peer(0, aa) && a.set_peer(1, bb), "a peers");
    expect(b.set_peer(0, aa) && b.set_peer(1, bb), "b peers");

    pitlane::cluster::VoteReq v{};
    v.to = 1;
    v.term = 4;
    v.last_index = 2;
    v.last_term = 3;
    uint8_t frame[pitlane::cluster::kMaxFrame]{};
    std::size_t n = 0;
    expect(pitlane::cluster::pack_msg(pitlane::cluster::Msg::VoteReq, 0, 77, v, frame, sizeof frame, &n),
           "mesh pack");
    expect(a.send(1, frame, n) == static_cast<int>(n), "mesh send");

    uint8_t got[pitlane::cluster::kMaxFrame]{};
    int rn = 0;
    for (int i = 0; i < 100000 && rn == 0; ++i) rn = b.recv(got, sizeof got);
    expect(rn == static_cast<int>(n), "mesh recv");
    pitlane::cluster::Head head{};
    pitlane::cluster::VoteReq vout{};
    expect(pitlane::cluster::unpack_msg(got, static_cast<std::size_t>(rn), head, vout), "mesh decode");
    expect(head.from == 0 && vout.term == 4, "mesh fields");

    // A datagram whose header claims node 0 but arrives from another socket is
    // rejected before it reaches the log.
    UdpMesh spoof;
    expect(spoof.open(bind), "spoof socket");
    UdpAddr sp{};
    pitlane::udp_addr("127.0.0.1", spoof.local_port(), sp);
    (void)spoof.set_peer(0, sp);
    pitlane::cluster::pack_msg(pitlane::cluster::Msg::VoteReq, 0, 77, v, frame, sizeof frame, &n);
    expect(spoof.send(0, frame, n) == static_cast<int>(n), "spoof send");
    int bad = 1;
    for (int i = 0; i < 100000 && bad > 0; ++i) bad = b.recv(got, sizeof got);
    expect(bad <= 0, "spoofed source rejected");
}

void check_wal() {
    char dir[] = "/tmp/pitlane_cluster_wal_XXXXXX";
    if (!::mkdtemp(dir)) {
        expect(false, "wal temp dir");
        return;
    }
    char log_path[512];
    char meta_path[512];
    std::snprintf(log_path, sizeof log_path, "%s/cluster.log", dir);
    std::snprintf(meta_path, sizeof meta_path, "%s/cluster.meta", dir);

    pitlane::cluster::Entry e{};
    {
        pitlane::cluster::Wal<16> w;
        expect(w.open(log_path, meta_path), "wal open");
        expect(w.save_meta(7, 2), "wal meta save");
        for (int i = 1; i <= 3; ++i) {
            pitlane::cluster::entry_fill(e, i, 7, EntryKind::Intent, &i, sizeof i);
            expect(w.append(e), "wal append");
        }
        w.sync();
    }
    {
        pitlane::cluster::Wal<16> w;
        expect(w.open(log_path, meta_path), "wal reopen");
        int64_t term = 0;
        int64_t vote = -1;
        expect(w.load_meta(term, vote) && term == 7 && vote == 2, "wal meta load");
        Raft<16> r;
        r.init(0, 3, 1);
        expect(w.load(r) == 3, "wal replay count");
        expect(r.last_index() == 3, "wal replay tail");

        // A conflicting append rewinds the file: entry 2 is replaced.
        pitlane::cluster::entry_fill(e, 2, 8, EntryKind::Report, "xy", 2);
        expect(w.append(e), "wal conflict append");
        expect(w.last_index() == 2, "wal rewound");
        w.sync();
    }
    {
        pitlane::cluster::Wal<16> w;
        expect(w.open(log_path, meta_path), "wal reopen two");
        Raft<16> r;
        r.init(0, 3, 1);
        expect(w.load(r) == 2 && r.last_index() == 2, "wal conflict persisted");
    }
    ::unlink(log_path);
    ::unlink(meta_path);
    ::rmdir(dir);
}

}  // namespace

int main() {
    check_protocol();
    check_election_and_replicate();
    check_leader_loss();
    check_no_quorum();
    check_single_node();
    check_compact_and_restore();
    check_transport();
    check_wal();
    if (g_fails) {
        std::fprintf(stderr, "%d cluster check(s) failed\n", g_fails);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
