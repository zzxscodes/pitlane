// Console link check: a board publishes 64-byte wire slots, the host lane reads
// them in sequence, sharded ledger writes apply the payloads, and the
// completion ring returns board credits. No device is opened.

#include "pitlane/net/fpga.hpp"
#include "pitlane/net/uring.hpp"
#include "pitlane/util/shardq.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

static int g_fails = 0;

static void expect(bool cond, const char* what) {
    if (cond) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++g_fails;
}

int main() {
    alignas(64) pitlane::WireSlot slots[16]{};
    std::atomic<uint64_t> head{0};
    pitlane::SlotProducer board(slots, 16, &head);
    pitlane::HostLane host(slots, 16, &head);
    pitlane::BoardBridge credits(4);
    pitlane::ShardQ<8, 16> ledger;

    for (uint64_t seq = 0; seq < 5; ++seq) {
        pitlane::WireSlot* slot = board.at(seq);
        const uint64_t key = seq;
        expect(slot != nullptr &&
                   pitlane::wire_make(*slot, seq, pitlane::WireKind::Quote, key, 1000 + static_cast<int64_t>(seq),
                                      &key, sizeof key),
               "make wire slot");
        expect(board.publish(seq), "publish wire slot");
    }

    pitlane::WireSlot out{};
    int popped = 0;
    while (host.try_pop(out) == 1) {
        uint64_t key = 0;
        std::memcpy(&key, out.body.data, sizeof key);
        expect(ledger.push(key, 10), "ledger push");
        ++popped;
    }
    expect(popped == 5 && ledger.total_pending() == 5, "host lane drained");

    int64_t total = 0;
    const int applied = ledger.drain_all([&](const pitlane::ShardEntry& e) { total += e.delta; });
    expect(applied == 5 && total == 50, "sharded ledger applied");

    pitlane::DoneSlot done[8]{};
    pitlane::SharedProg prog{};
    pitlane::FinRing fin(done, 8, &prog);
    pitlane::DoneSlot item{};
    item.user = 77;
    expect(credits.reserve(), "reserve credit");
    expect(fin.push(item), "finish slot");
    pitlane::DoneSlot got{};
    expect(fin.harvest(&got, 1) == 1 && got.user == 77, "harvest completion");
    credits.complete();
    expect(credits.idle() && credits.sent() == 1, "credit returned");

    pitlane::OpenSpec spec{};
    spec.entries = 16;
    spec.solo_issuer = 1;
    expect(pitlane::open_spec_ok(spec), "open spec");

    if (g_fails) {
        std::fprintf(stderr, "%d link check(s) failed\n", g_fails);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
