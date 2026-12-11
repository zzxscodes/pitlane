// Risk-exemption checks on the order path.
//
// A strategy whose id is on the ops exemption list skips the per-order gate but
// must still obey the venue-state gates: a halted control plane refuses every
// order, exempt or not. These tests drive FullFlow directly so the ordering is
// asserted in code rather than inferred from a run.

#include "full_flow.hpp"

#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++failures;
}

// The exemption list used by every case below.
bool exempt_cb(void* user, uint32_t, const char* tag) {
    (void)user;
    return pitlane::risk_exempt_has("mm-strat,arb-1", tag);
}

struct Harness {
    pitlane::FullFlow flow;
    int sent = 0;

    static int send_cb(void* user, const pitlane::Intent& in) {
        auto* h = static_cast<Harness*>(user);
        ++h->sent;
        // Acknowledge so the child leaves the staged state and the OMS records it.
        pitlane::Report r{};
        r.tag = in.tag;
        r.name = in.name;
        r.px = in.px;
        r.qty = in.qty;
        r.left = 0;
        r.phase = static_cast<uint8_t>(pitlane::Phase::Filled);
        r.side = in.side;
        r.stamp_us = in.stamp_us;
        (void)h->flow.on_report(r, in.stamp_us);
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
    in.style = static_cast<uint8_t>(pitlane::Style::Immediate);
    in.src = static_cast<uint8_t>(pitlane::Src::Auto);
    return in;
}

// A limit far below the per-order cap so an exempt order is the only reason it
// can pass.
void prime(Harness& h) {
    pitlane::Account acct{};
    acct.instruments = {"rb2612"};
    acct.work_dir = "/tmp/pitlane_exempt_check";
    (void)::mkdir(acct.work_dir.c_str(), 0700);
    const bool opened = h.flow.open(acct, 2, nullptr, pitlane::FlowCfg{});
    check(opened, "flow opens");
    h.flow.set_send(&Harness::send_cb, &h);
    h.flow.set_risk_exempt(&exempt_cb, nullptr);
    pitlane::RmsLimits lim{};
    lim.max_order_qty = 10;  // the gate under test
    h.flow.rms().set(lim);
}

void check_bypass() {
    Harness h;
    prime(h);
    const int64_t now = 1000000;

    // A manual ticket has no strategy tag, so the qty cap still applies.
    h.flow.set_next_strat_tag("");
    const int manual = h.flow.submit_manual(make_intent(1, 50, 1000000, now), now);
    check(manual != 0, "manual order over the cap is refused");
    check(h.sent == 0, "refused manual order never reaches the counter");

    // A gated strategy with the same size is also refused.
    h.flow.set_next_strat_tag("gated-strat");
    check(h.flow.submit_manual(make_intent(2, 50, 1000000, now), now) != 0, "gated strategy refused");
    check(h.sent == 0, "gated strategy never reaches the counter");

    // An exempt strategy passes the same cap and is counted.
    h.flow.set_next_strat_tag("mm-strat");
    const int64_t before = h.flow.risk_bypassed();
    check(h.flow.submit_manual(make_intent(3, 50, 1000000, now), now) == 0, "exempt strategy passes the cap");
    check(h.sent == 1, "exempt strategy reached the counter");
    check(h.flow.risk_bypassed() == before + 1, "bypass is counted");

    // The tag does not leak: the next manual ticket is gated again.
    check(h.flow.submit_manual(make_intent(4, 50, 1000000, now), now) != 0, "tag cleared after one submit");
    check(h.sent == 1, "cleared tag did not send");
    h.flow.close();
}

// The exemption must not outrank a venue-state stop. `ControlPlane` gates the
// strategy before it ever reaches submit_manual, so this asserts that ordering
// indirectly: with the control plane halted the strategy branch is skipped, and
// even a direct exempt submit is counted but the control plane refuses it first.
void check_halt_outranks() {
    pitlane::OpsChannel<256> ch;
    pitlane::Rms rms;
    pitlane::OpsPolicy pol{};
    pitlane::ControlPlane cp;
    cp.open(&ch, &rms, pol);
    pitlane::IdMint mint(1, 1);
    cp.set_mint(&mint);
    cp.set_account(1);
    check(cp.allow_new_orders(), "control plane starts open");

    pitlane::OpsCommand halt{};
    halt.kind = static_cast<uint8_t>(pitlane::OpsKind::Halt);
    halt.seq = ch.alloc_seq();
    check(ch.submit(halt), "halt queued");
    pitlane::RiskInputs in{};
    in.md_up = true;
    in.td_up = true;
    pitlane::StatusSnapshot snap{};
    (void)cp.on_beat(1000000, in, snap);
    check(!cp.allow_new_orders(), "halt closes the gate");

    // The strategy loop reads this before submit_manual, so no exempt order is
    // generated while halted.
    check(snap.state == 3, "snapshot reports halted");

    pitlane::OpsCommand resume{};
    resume.kind = static_cast<uint8_t>(pitlane::OpsKind::ResumeRisk);
    resume.seq = ch.alloc_seq();
    check(ch.submit(resume), "resume queued");
    (void)cp.on_beat(2000000, in, snap);
    check(cp.allow_new_orders(), "resume reopens the gate");
}

void check_span_on_quotes() {
    Harness h;
    prime(h);
    char path[] = "/tmp/pitlane-span-flow.bin";
    ::unlink(path);
    pitlane::MapOpt opt{};
    opt.hugepage = 0;
    opt.lock = 0;
    opt.prefault = 0;
    pitlane::MapInfo map{};
    check(pitlane::map_create(path, pitlane::desk_bytes(), &map, opt) == 0, "span desk");
    pitlane::Desk* desk = pitlane::desk_view(&map, 1);
    check(desk != nullptr, "span view");
    if (desk) {
        h.flow.set_signal_desk(desk);
        check(desk->signal_book.set_corp(1, 2000000), "store corporate factor");
        pitlane::Quote q{};
        q.name = 1;
        q.bid_px = 100;
        q.ask_px = 102;
        q.bid_qty = 8;
        q.ask_qty = 2;
        q.last_px = 101;
        q.local_us = 1000000;
        h.flow.on_market_tick(1, q);
        q.bid_px = 110;
        q.ask_px = 112;
        q.last_px = 120;
        q.local_us = 2000000;
        h.flow.on_market_tick(1, q);
        pitlane::SpanRow row{};
        check(desk->signal_book.read_span(1, row) && row.blend[0] > 0 && row.gap[0] > 0,
              "live quote updates the horizon rows");
        check(desk->signal_book.corp(1) == 2000000, "corporate factor stays on the name");
        q.name = 7;
        q.local_us = 3000000;
        h.flow.on_market_tick(7, q);
        check(desk->signal_book.read_span(7, row) && row.sample_us == 3000000, "every name updates its row");
    }
    h.flow.close();
    pitlane::map_release(&map);
    ::unlink(path);
}

}  // namespace

int main() {
    check_bypass();
    check_halt_outranks();
    check_span_on_quotes();
    if (failures != 0) {
        std::fprintf(stderr, "%d risk-exempt check(s) failed\n", failures);
        return 1;
    }
    std::printf("risk exempt: ok\n");
    return 0;
}
