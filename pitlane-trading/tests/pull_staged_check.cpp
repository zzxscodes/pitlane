// Pull/ack races on a live child.
//
// A cancel that reaches the engine before the counter's Working report must not
// drop the child: the order may already be live at the venue, so its later
// Working/Fill reports still have to land in the OMS/PMS and on the blotter
// row. The stale-ack watchdog follows the same rule and only closes the slot
// when the pull window expires without a counter answer.

#include "full_flow.hpp"

#include <cstdio>
#include <sys/stat.h>
#include <unistd.h>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++failures;
}

struct Harness {
    pitlane::FullFlow flow;
    pitlane::Intent sent[8]{};
    int n_sent = 0;
    uint64_t cancelled[8]{};
    int n_cancel = 0;

    static int send_cb(void* user, const pitlane::Intent& in) {
        auto* h = static_cast<Harness*>(user);
        if (h->n_sent < 8) h->sent[h->n_sent++] = in;
        // Do not answer yet: the child stays Staged until the test pushes the
        // counter's report, which is the race under test.
        return 0;
    }

    static int cancel_cb(void* user, uint64_t tag, uint32_t, uint32_t) {
        auto* h = static_cast<Harness*>(user);
        if (h->n_cancel < 8) h->cancelled[h->n_cancel++] = tag;
        return 0;
    }
};

pitlane::Intent make_intent(uint64_t tag, int64_t qty, int64_t px, int64_t now) {
    pitlane::Intent in{};
    in.tag = tag;
    in.name = 1;
    in.acct = 1;
    in.px = px;
    in.qty = qty;
    in.stamp_us = now;
    in.side = static_cast<uint8_t>(pitlane::Side::Buy);
    in.act = static_cast<uint8_t>(pitlane::Act::Enter);
    in.style = static_cast<uint8_t>(pitlane::Style::Day);
    in.src = static_cast<uint8_t>(pitlane::Src::Manual);
    return in;
}

void open_harness(Harness& h) {
    pitlane::Account acct{};
    acct.instruments = {"au2612"};
    acct.work_dir = "/tmp/pitlane_pull_staged_check";
    (void)::mkdir(acct.work_dir.c_str(), 0700);
    check(h.flow.open(acct, 1, nullptr, pitlane::FlowCfg{}), "flow opens");
    h.flow.set_account(1);
    h.flow.set_send(&Harness::send_cb, &h);
    h.flow.set_cancel(&Harness::cancel_cb, &h);
    h.flow.set_free_cash(1, 1000000000000ll);
    h.flow.set_autotrade(false);
    pitlane::RmsLimits lim{};
    lim.max_order_qty = 1000;
    lim.max_order_notional = 1000000000000ll;
    lim.max_pos_long = 1000;
    lim.max_pos_short = 1000;
    lim.max_daily_notional = 1000000000000ll;
    lim.max_orders_per_sec = 100;
    lim.price_band_ppm = 1000000;
    lim.max_live_orders = 8;
    h.flow.rms().set(lim);
}

void check_cancel_before_ack_keeps_late_fill() {
    Harness h;
    open_harness(h);
    const int64_t t0 = 1000000;
    check(h.flow.submit_manual(make_intent(101, 100, 1000000, t0), t0) == 0, "manual order staged");
    check(h.n_sent == 1 && h.flow.open_orders() == 1, "child is staged and tracked");

    // Operator cancels before the counter's Working report reached the engine.
    (void)h.flow.cancel_all(t0 + 1000);
    check(h.n_cancel == 1 && h.cancelled[0] == 101, "cancel reached the venue by tag");
    check(h.flow.open_orders() == 1, "staged child survives the pull");

    // A second cancel_all while the pull is in flight must not resend the pull.
    (void)h.flow.cancel_all(t0 + 2000);
    check(h.n_cancel == 1, "in-flight pull is not resent");

    // The venue answers late: Working, two partial fills, then terminal Filled.
    const int64_t t1 = t0 + 3000;
    h.flow.push_ack(101, 0, 0, t1);
    h.flow.push_trade(101, 1000000, 40, t1 + 1);
    h.flow.push_trade(101, 1000000, 60, t1 + 2);
    h.flow.push_done(101, 100, 48, t1 + 3);
    (void)h.flow.on_beat(t1 + 4);

    pitlane::FlowCounters c{};
    h.flow.counters(c);
    check(c.fills == 2, "late fills are booked");
    check(h.flow.open_orders() == 0, "child closed after terminal report");
    const pitlane::PmsPos* p = h.flow.pms().find(1, 1);
    check(p && p->long_qty == 100, "PMS carries the cancelled-before-ack fill");

    pitlane::FlowOrderRow row{};
    check(h.flow.order_row(101, row), "blotter row present");
    check(row.phase == static_cast<uint8_t>(pitlane::Phase::Filled) && row.filled == 100,
          "blotter row shows the fill, not a stuck working order");
    h.flow.close();
}

void check_cancel_before_ack_watchdog_closes() {
    Harness h;
    open_harness(h);
    const int64_t t0 = 2000000;
    check(h.flow.submit_manual(make_intent(202, 100, 1000000, t0), t0) == 0, "silent order staged");
    (void)h.flow.cancel_all(t0 + 1000);
    check(h.n_cancel == 1 && h.flow.open_orders() == 1, "silent pull stays tracked");

    // The counter never answers the pull; after the pull window the slot is
    // closed locally so it cannot leak.
    const int64_t late = t0 + 1000 + 10000001;
    (void)h.flow.on_beat(late);
    check(h.flow.open_orders() == 0, "pull watchdog closes the slot");
    pitlane::FlowOrderRow row{};
    check(h.flow.order_row(202, row), "watchdog row present");
    check(row.phase == static_cast<uint8_t>(pitlane::Phase::Cancelled),
          "watchdog row reads cancelled");
    h.flow.close();
}

void check_ack_timeout_keeps_late_answer() {
    Harness h;
    open_harness(h);
    const int64_t t0 = 3000000;
    check(h.flow.submit_manual(make_intent(303, 100, 1000000, t0), t0) == 0, "unacked order staged");

    // No Working report within the ack window: the watchdog pulls by tag but
    // keeps the child so a late venue answer can still settle it.
    (void)h.flow.on_beat(t0 + 10000001);
    check(h.n_cancel == 1 && h.cancelled[0] == 303, "ack timeout withdraws by tag");
    check(h.flow.open_orders() == 1, "ack-timeout child stays tracked");

    const int64_t t1 = t0 + 10000002;
    h.flow.push_ack(303, 0, 0, t1);
    h.flow.push_done(303, 0, 53, t1 + 1);
    (void)h.flow.on_beat(t1 + 2);
    check(h.flow.open_orders() == 0, "late terminal report closes the child");
    pitlane::FlowOrderRow row{};
    check(h.flow.order_row(303, row), "ack-timeout row present");
    check(row.phase == static_cast<uint8_t>(pitlane::Phase::Cancelled), "ack-timeout row cancelled");
    h.flow.close();
}

}  // namespace

int main() {
    check_cancel_before_ack_keeps_late_fill();
    check_cancel_before_ack_watchdog_closes();
    check_ack_timeout_keeps_late_answer();
    if (failures != 0) {
        std::fprintf(stderr, "%d pull-staged check(s) failed\n", failures);
        return 1;
    }
    std::printf("pull staged: ok\n");
    return 0;
}
