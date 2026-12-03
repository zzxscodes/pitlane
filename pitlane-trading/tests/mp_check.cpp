// Multi-process wiring checks: the desk is reused rather than unlinked, the
// shared block keeps its cursors across attaches, and two processes exchange
// ring messages without loss.
#include "../mp_share.hpp"

#include "pitlane/desk/runtime.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <sys/wait.h>
#include <unistd.h>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++failures;
    }
}

int64_t wall_us() {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
}

}  // namespace

int main() {
    char dir[] = "/tmp/pitlane_mp_check_XXXXXX";
    if (!::mkdtemp(dir)) {
        std::fprintf(stderr, "mkdtemp failed\n");
        return 1;
    }
    char desk_path[512];
    char share_path[512];
    std::snprintf(desk_path, sizeof desk_path, "%s/desk.bin", dir);
    std::snprintf(share_path, sizeof share_path, "%s/mp_share.bin", dir);

    // First open formats the desk. Publish one quote and one intent so the
    // second open can prove the file was reused, not replaced.
    pitlane::MapInfo map{};
    pitlane::Desk* desk = trading_mp::desk_open(desk_path, false, &map);
    check(desk != nullptr, "first desk_open");
    if (!desk) return 1;
    pitlane::Quote q{};
    q.name = 1;
    q.bid_px = 1000;
    q.ask_px = 1001;
    q.local_us = wall_us();
    check(desk->quotes.publish(q, 1ull << pitlane::kStratReader), "publish quote");
    pitlane::Intent in{};
    in.tag = 7;
    in.name = 1;
    in.qty = 1;
    in.act = static_cast<uint8_t>(pitlane::Act::Enter);
    check(desk->intents.publish(in, 1ull << pitlane::kGateReader), "publish intent");
    const uint64_t quote_tail = desk->quotes.tail();
    const uint64_t intent_tail = desk->intents.tail();
    pitlane::map_release(&map);

    pitlane::MapInfo map2{};
    pitlane::Desk* desk2 = trading_mp::desk_open(desk_path, false, &map2);
    check(desk2 != nullptr, "second desk_open");
    if (desk2) {
        check(desk2->quotes.tail() == quote_tail, "desk reused: quote tail survives");
        check(desk2->intents.tail() == intent_tail, "desk reused: intent tail survives");
        pitlane::map_release(&map2);
    }

    // Shared block keeps the gateway cursor and the tag epoch across attaches.
    pitlane::MapInfo smap{};
    trading_mp::MpShare* share = trading_mp::mp_share_open(share_path, true, &smap);
    check(share != nullptr, "share create");
    if (share) {
        share->cur_td_order.store(42, std::memory_order_release);
        share->tag_epoch.store(7, std::memory_order_release);
        pitlane::map_release(&smap);
    }
    pitlane::MapInfo smap2{};
    trading_mp::MpShare* share2 = trading_mp::mp_share_open(share_path, false, &smap2);
    check(share2 != nullptr, "share attach");
    if (share2) {
        check(share2->cur_td_order.load(std::memory_order_acquire) == 42, "share cursor survives");
        check(share2->tag_epoch.load(std::memory_order_acquire) == 7, "share epoch survives");
        pitlane::map_release(&smap2);
    }

    // Cross-process exchange: the child publishes 128 quotes and the parent
    // consumes them in order.
    pitlane::MapInfo cmap{};
    pitlane::Desk* parent = trading_mp::desk_open(desk_path, false, &cmap);
    check(parent != nullptr, "parent desk_open");
    if (!parent) return 1;
    const uint64_t start = parent->quotes.tail();

    const pid_t pid = ::fork();
    if (pid == 0) {
        pitlane::MapInfo kmap{};
        pitlane::Desk* child = trading_mp::desk_open(desk_path, false, &kmap);
        if (!child) _exit(2);
        for (int i = 0; i < 128; ++i) {
            pitlane::Quote cq{};
            cq.name = 1;
            cq.bid_px = 2000 + i;
            cq.ask_px = 2001 + i;
            cq.local_us = static_cast<int64_t>(i + 1);
            int spins = 0;
            while (!child->quotes.publish(cq, 1ull << pitlane::kStratReader)) {
                if (++spins > 1000000) _exit(3);
                usleep(10);
            }
        }
        pitlane::map_release(&kmap);
        _exit(0);
    }
    check(pid > 0, "fork publisher");
    if (pid > 0) {
        uint64_t cur = start;
        int got = 0;
        int64_t expect = 1;
        bool ordered = true;
        const int64_t deadline = wall_us() + 5000000;
        while (got < 128 && wall_us() < deadline) {
            got += pitlane::ring_take(parent->quotes, cur, pitlane::kStratReader, false,
                                      [&](const pitlane::Quote& cq) {
                                          if (cq.local_us != expect) ordered = false;
                                          ++expect;
                                      });
            if (got < 128) usleep(1000);
        }
        int status = 0;
        (void)::waitpid(pid, &status, 0);
        check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "child publisher exits 0");
        check(got == 128, "parent consumed every quote");
        check(ordered, "quotes consumed in publish order");
    }
    pitlane::map_release(&cmap);

    ::unlink(desk_path);
    ::unlink(share_path);
    ::rmdir(dir);
    if (failures) {
        std::fprintf(stderr, "%d checks failed\n", failures);
        return 1;
    }
    std::printf("mp checks PASS\n");
    return 0;
}
