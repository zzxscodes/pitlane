// Restart recovery across a process boundary, in paper mode (no broker SDK).
//
// The parent plays the gateway: it writes the durable order rows a crashed
// gateway would have left behind, then forks. The child plays the engine: it
// attaches the same file, seeds positions from the counter snapshot, adopts the
// working rows, books the fill gap, and finishes a child the counter already
// ended. Mirrors what run_engine_role does after recovery_done.

#include "../order_recovery.hpp"
#include "../full_flow.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

using trading_recovery::LiveOrderIndex;
using trading_recovery::LiveOrderRec;
using trading_recovery::RecState;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++failures;
    }
}

constexpr int32_t kDay = 20261201;

LiveOrderRec make_row(uint64_t tag, int ref, RecState state, int64_t qty, int64_t filled, uint32_t name) {
    LiveOrderRec r{};
    r.tag = tag;
    r.order_ref = ref;
    r.front_id = 7;
    r.session_id = 9;
    r.state = static_cast<uint8_t>(state);
    r.qty = qty;
    r.filled = filled;
    r.px = 35000;
    r.trading_day = kDay;
    r.name = name;
    r.acct = 1;
    r.side = 1;  // Buy
    r.updated_us = 1;
    std::snprintf(r.instrument, sizeof r.instrument, "%s", "rb2601");
    std::snprintf(r.exchange, sizeof r.exchange, "%s", "SHFE");
    return r;
}

// The child engine. Returns 0 on success.
int run_engine(const char* dir, const char* index_path) {
    LiveOrderIndex index;
    if (!index.open(index_path, false)) return 10;
    if (index.day() != kDay) return 11;

    pitlane::Account acct;
    acct.instruments = {"rb2601"};
    acct.work_dir = dir;
    acct.desk_path = std::string(dir) + "/desk.bin";
    pitlane::FullFlow flow;
    if (!flow.open(acct, 1, nullptr)) return 12;
    flow.set_hold(true);
    const int64_t now = 1700000000000000ll;

    // This is the gateway-only restart: the engine kept running, so it already
    // owns both children with the fills it booked before the gateway died
    // (A 4/10, B 2/5) and its PMS already carries those six lots.
    if (!flow.seed_position(1, 3, 6, 35000, 0, 0)) return 13;
    const uint64_t tag_a = 101;
    const uint64_t tag_b = 202;
    if (!flow.adopt_order(1, 3, tag_a, 1, 35000, 10, 4, 1, now)) return 14;
    if (!flow.adopt_order(1, 3, tag_b, 1, 35000, 5, 2, 1, now)) return 15;

    int adopted = 0;
    int finished = 0;
    // The adoption pass must not duplicate a child the engine still owns.
    index.each([&](const LiveOrderRec& r) {
        if (r.trading_day != kDay) return;
        if (r.state != static_cast<uint8_t>(RecState::Working)) return;
        if (r.tag == 0 || r.filled >= r.qty) return;
        if (flow.adopt_order(r.acct ? r.acct : 1, r.name, r.tag, r.side, r.px, r.qty, r.filled, 1, now)) ++adopted;
    });
    // The reconcile pass books the counter gap: A 4 -> 6, B 2 -> 3, and the
    // terminal row closes B.
    index.each([&](const LiveOrderRec& r) {
        if (r.trading_day != kDay) return;
        if (r.tag == 0) return;
        const bool terminal =
            r.state == static_cast<uint8_t>(RecState::Terminal) || r.filled >= r.qty;
        if (!terminal && r.filled <= 0) return;
        const int64_t px = r.fill_px > 0 ? r.fill_px : r.px;
        if (flow.reconcile_child(r.tag, r.filled, px, now, terminal)) ++finished;
    });

    flow.set_hold(false);
    index.close();

    if (adopted != 0) return 16;
    if (finished != 2) return 17;
    // A: 4 -> 6 (gap 2). B: 2 -> 3 then finished (gap 1). 6 + 2 + 1 = 9.
    const int64_t net = flow.net_qty(1, 3);
    if (net != 9) {
        std::fprintf(stderr, "net=%lld want 9\n", static_cast<long long>(net));
        return 18;
    }
    // Only A is still working; B was closed by the terminal reconcile.
    if (flow.open_orders() != 1) return 19;
    flow.close();
    return 0;
}

// Cash gate: a 12% margin instrument fits the counter's available cash at
// 100k yuan even though its full notional is far above it. Without the margin
// hint the same order must fall back to full notional and reject.
int check_margin_gate(const char* dir) {
    pitlane::Account acct;
    acct.instruments = {"au2612"};
    acct.work_dir = dir;
    acct.desk_path = std::string(dir) + "/desk.bin";
    pitlane::FullFlow flow;
    if (!flow.open(acct, 1, nullptr)) return 30;
    flow.set_hold(false);
    flow.set_account(1);
    flow.set_instrument_mult([](void*, uint32_t) -> int64_t { return 1000; }, nullptr);
    flow.set_instrument_margin([](void*, uint32_t) -> int64_t { return 120000; }, nullptr);
    pitlane::Quote q{};
    q.bid_px = 7839000;
    q.ask_px = 7841000;
    q.bid_qty = 1;
    q.ask_qty = 1;
    q.last_px = 7840000;
    q.local_us = 1;
    flow.on_market_tick(1, q);

    pitlane::Intent in{};
    in.tag = 9001;
    in.name = 1;
    in.acct = 1;
    in.side = 1;
    in.px = 7840000;
    in.qty = 1;
    in.act = static_cast<uint8_t>(pitlane::Act::Enter);
    in.style = static_cast<uint8_t>(pitlane::Style::Immediate);
    in.stamp_us = 1;

    // 94,080 yuan margin > 50,000 available: refused locally.
    flow.set_counter_cash(50000, 1);
    check(flow.submit_manual(in, 1) == 1, "margin gate rejects below required margin");
    // 100,000 available covers the margin, so RMS accepts and only the missing
    // send callback fails (2), proving leverage is released.
    flow.set_counter_cash(100000, 1);
    in.tag = 9002;
    check(flow.submit_manual(in, 1) == 2, "margin gate admits a leveraged buy");
    // With no margin hint the gate falls back to full notional and rejects.
    flow.set_instrument_margin([](void*, uint32_t) -> int64_t { return 0; }, nullptr);
    in.tag = 9003;
    check(flow.submit_manual(in, 1) == 1, "full-notional fallback rejects");
    flow.close();
    return 0;
}

// Cash fallback is per account: a live account configured as acct 2 (for
// example sim-live) must be able to use the configured cash budget headlessly,
// before any counter ledger snapshot exists.
int check_account_cash(const char* dir) {
    pitlane::Account acct;
    acct.instruments = {"au2612"};
    acct.work_dir = dir;
    acct.desk_path = std::string(dir) + "/desk.bin";
    pitlane::FullFlow flow;
    if (!flow.open(acct, 1, nullptr)) return 40;
    flow.set_hold(false);
    flow.set_account(2);
    flow.set_free_cash(2, 100000000);
    pitlane::Quote q{};
    q.bid_px = 7839000;
    q.ask_px = 7841000;
    q.bid_qty = 1;
    q.ask_qty = 1;
    q.last_px = 7840000;
    q.local_us = 1;
    flow.on_market_tick(1, q);

    pitlane::Intent in{};
    in.tag = 9101;
    in.name = 1;
    in.acct = 2;
    in.side = 1;
    in.px = 7840000;
    in.qty = 1;
    in.act = static_cast<uint8_t>(pitlane::Act::Enter);
    in.style = static_cast<uint8_t>(pitlane::Style::Immediate);
    in.stamp_us = 1;
    // Accepted by RMS; only the missing send callback fails (2).
    check(flow.submit_manual(in, 1) == 2, "acct 2 cash fallback admits a buy");
    // Account 1 has no budget here, so the same ticket must still fail closed.
    in.tag = 9102;
    in.acct = 1;
    check(flow.submit_manual(in, 1) == 1, "acct 1 stays fail-closed");
    flow.close();
    return 0;
}

}  // namespace

int main() {
    char dir[] = "/tmp/pitlane_restart_XXXXXX";
    if (!::mkdtemp(dir)) {
        std::fprintf(stderr, "mkdtemp failed\n");
        return 1;
    }
    const std::string index_path = std::string(dir) + "/orders.idx";
    if (check_margin_gate(dir) != 0) {
        std::fprintf(stderr, "margin gate check failed\n");
        return 1;
    }
    if (check_account_cash(dir) != 0) {
        std::fprintf(stderr, "account cash check failed\n");
        return 1;
    }

    // Gateway side: leave the durable rows a crashed process would have left.
    {
        LiveOrderIndex index;
        if (!index.open(index_path.c_str(), true)) {
            std::fprintf(stderr, "index create failed\n");
            return 1;
        }
        index.roll(kDay);
        // A: still working at the counter, the counter has filled 6 of 10.
        check(index.put(make_row(101, 1, RecState::Working, 10, 6, 3)), "write A");
        // B: the counter ended it while the gateway was down (partial fill 3).
        LiveOrderRec b = make_row(202, 2, RecState::Terminal, 5, 3, 3);
        b.fill_px = 35100;
        check(index.put(b), "write B");
        check(index.used() == 2, "two rows persisted");
    }

    // Restart: a separate process attaches the same file and owns the book.
    const pid_t pid = ::fork();
    if (pid == 0) {
        const int rc = run_engine(dir, index_path.c_str());
        _exit(rc);
    }
    check(pid > 0, "fork engine");
    if (pid > 0) {
        int status = 0;
        (void)::waitpid(pid, &status, 0);
        check(WIFEXITED(status), "engine exited");
        check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "engine restart recovery");
        if (WIFEXITED(status) && WEXITSTATUS(status) != 0)
            std::fprintf(stderr, "engine exit=%d\n", WEXITSTATUS(status));
    }

    ::unlink(index_path.c_str());
    ::unlink((std::string(dir) + "/desk.bin").c_str());
    ::unlink((std::string(dir) + "/flow.wal").c_str());
    ::unlink((std::string(dir) + "/flow.snap").c_str());
    ::rmdir(dir);

    if (failures) {
        std::fprintf(stderr, "%d checks failed\n", failures);
        return 1;
    }
    std::printf("restart recovery PASS\n");
    return 0;
}
