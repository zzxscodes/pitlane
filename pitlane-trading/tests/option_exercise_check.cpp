// Formal / exhaustive verification for the option exercise path.
//
// The live path has three independently checked state machines:
//   1. ControlPlane::do_exercise validates a command and emits at most one
//      ExecNote. We enumerate every combination of state, request fields,
//      hook presence and hook verdict and compare against a reference rule.
//   2. Engine routing maps (account, active shard table) to exactly one TD
//      shard lane. We enumerate the finite configuration space and check the
//      published lane and payload against the reference rule.
//   3. ExecLogBoard is a bounded tag-keyed progress table. We compare every
//      update against a reference ordered map, including overflow recycling.
// The CTP adapter's concrete wire mapping is additionally exercised against
// SimNow in the live integration run (see README / final report).

#include "adapters/gateway.hpp"
#include "adapters/instrument_catalog.hpp"
#include "mp_share.hpp"
#include "pitlane/ops/control.hpp"
#include "pitlane/order/rms.hpp"
#include "roles/roles_common.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <unistd.h>
#include <vector>

namespace {

using trading_mp::EngineCtx;

int g_fails = 0;

void expect(bool cond, const char* what) {
    if (cond) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++g_fails;
}

struct Capture {
    pitlane::ExecNote notes[8]{};
    int n = 0;
    int ret = 0;
};

int capture_cb(void* user, const pitlane::ExecNote& note) {
    auto* c = static_cast<Capture*>(user);
    if (c->n < 8) c->notes[c->n++] = note;
    return c->ret;
}

void check_control_plane_exhaustive() {
    static_assert(sizeof(pitlane::ExecNote) == 40, "ExecNote stays compact and POD");
    const uint32_t accts[] = {0, 1, 2};
    const uint32_t names[] = {0, 1};
    const int64_t qtys[] = {-1, 0, 1, 5, 6};
    const uint8_t modes[] = {0, 1, 2, 3};
    const uint8_t hedges[] = {0, 3, 4};
    const int rets[] = {0, 1};
    const int states[] = {0, 1, 2};  // running, paused, halted
    int cases = 0;

    for (int state : states) {
        pitlane::OpsChannel<256> ch;
        pitlane::Rms rms;
        pitlane::OpsPolicy pol{};
        pol.max_manual_qty = 5;
        pitlane::ControlPlane cp;
        cp.open(&ch, &rms, pol);
        cp.set_account(1);
        cp.set_strategy_on(true);
        uint64_t seq = 1;
        if (state == 1) {
            pitlane::OpsCommand pause{};
            pause.seq = seq++;
            pause.kind = static_cast<uint8_t>(pitlane::OpsKind::Pause);
            expect(ch.submit(pause), "submit pause");
            pitlane::RiskInputs in{};
            pitlane::StatusSnapshot snap{};
            expect(cp.on_beat(100, in, snap) == 1, "apply pause");
        } else if (state == 2) {
            pitlane::OpsCommand halt{};
            halt.seq = seq++;
            halt.kind = static_cast<uint8_t>(pitlane::OpsKind::Halt);
            expect(ch.submit(halt), "submit halt");
            pitlane::RiskInputs in{};
            pitlane::StatusSnapshot snap{};
            expect(cp.on_beat(100, in, snap) == 1, "apply halt");
        }

        for (bool hook_set : {false, true}) {
            cp.set_exec(hook_set ? &capture_cb : nullptr, nullptr);
            for (int ret : rets) {
                for (uint32_t acct : accts) {
                    for (uint32_t name : names) {
                        for (int64_t qty : qtys) {
                            for (uint8_t mode : modes) {
                                for (uint8_t hedge : hedges) {
                                    Capture cap{};
                                    cap.ret = ret;
                                    if (hook_set) cp.set_exec(&capture_cb, &cap);
                                    pitlane::OpsCommand c{};
                                    c.seq = seq++;
                                    c.kind = static_cast<uint8_t>(pitlane::OpsKind::Exercise);
                                    c.mode = mode;
                                    c.hedge = hedge;
                                    c.name = name;
                                    c.qty = qty;
                                    c.acct = acct;
                                    expect(ch.submit(c), "submit exercise");
                                    pitlane::RiskInputs in{};
                                    pitlane::StatusSnapshot snap{};
                                    cp.on_beat(static_cast<int64_t>(seq) * 1000, in, snap);
                                    pitlane::OpsResult r{};
                                    expect(ch.result(c.seq, r), "exercise result present");

                                    const bool valid = name > 0 && qty > 0 && (mode == 1 || mode == 2) &&
                                                       hedge <= 3;
                                    int want = pitlane::kOpsOk;
                                    if (state != 0) want = pitlane::kOpsHalted;
                                    else if (!hook_set) want = pitlane::kOpsUnknown;
                                    else if (!valid) want = pitlane::kOpsBadReq;
                                    else if (qty > 5) want = pitlane::kOpsRisk;
                                    else if (ret != 0) want = pitlane::kOpsBadReq;

                                    if (r.code != want) {
                                        std::fprintf(stderr,
                                                     "state=%d hook=%d ret=%d acct=%u name=%u qty=%lld "
                                                     "mode=%u hedge=%u -> code=%d want=%d (%s)\n",
                                                     state, hook_set ? 1 : 0, ret, acct, name,
                                                     static_cast<long long>(qty), mode, hedge, r.code, want,
                                                     r.msg);
                                        ++g_fails;
                                    }
                                    // A command reaches the hook only when the
                                    // gate accepted it and every field is valid
                                    // and within the quantity cap. A hook that
                                    // then returns non-zero still saw the note;
                                    // every earlier rejection must not.
                                    const bool invoked = state == 0 && hook_set && valid && qty <= 5;
                                    if (want == pitlane::kOpsOk) {
                                        expect(cap.n == 1, "accepted command emits one note");
                                        if (cap.n == 1) {
                                            const pitlane::ExecNote& n = cap.notes[0];
                                            expect(n.tag == c.seq, "note tag equals seq");
                                            expect(n.name == name, "note name preserved");
                                            expect(n.acct == (acct ? acct : 1), "note account default/preserved");
                                            expect(n.qty == qty, "note qty preserved");
                                            expect(n.kind == mode, "note kind equals command mode");
                                            expect(n.hedge == hedge, "note hedge preserved");
                                        }
                                    } else if (invoked) {
                                        expect(cap.n == 1, "hook rejection received one note");
                                    } else {
                                        expect(cap.n == 0, "pre-hook rejection emits no note");
                                    }
                                    ++cases;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    std::printf("[formal] control-plane exercise cases=%d\n", cases);
}

// Reference routing rule. Returns the shard index that must receive the note,
// or -1 when the note must be refused without side effects.
int route_ref(const trading_mp::MpShare* sh, const EngineCtx& ctx, uint32_t acct) {
    if (!sh || acct == 0) acct = 1;
    for (int i = 0; i < ctx.td_count; ++i) {
        if (ctx.td_acct[i] != acct) continue;
        const uint32_t slot = ctx.td_slot[i];
        if (slot >= trading_mp::kLocalGwCap) return -1;
        if (sh->td_slots[slot].active.load(std::memory_order_acquire) == 0) return -1;
        return static_cast<int>(slot);
    }
    return -1;
}

void check_routing_exhaustive(trading_mp::MpShare* sh) {
    const uint32_t acct_space[] = {1, 2, 3};
    const uint32_t req_accts[] = {0, 1, 2, 3};
    int cases = 0;
    for (int count = 0; count <= 3; ++count) {
        if (count == 0) {
            for (uint32_t req : req_accts) {
                EngineCtx ctx{};
                ctx.share = sh;
                ctx.shard_orders = true;
                for (int s = 0; s < 4; ++s)
                    new (&sh->td_slots[s].execs) pitlane::FanRing<pitlane::ExecNote, trading_mp::kShardExecCap>();
                pitlane::ExecNote note{};
                note.tag = 777;
                note.acct = req;
                note.name = 100;
                note.qty = 1;
                expect(trading_mp::engine_exec(&ctx, note) != 0, "empty routing refuses");
                expect(route_ref(sh, ctx, req) == -1, "empty reference refuses");
                ++cases;
            }
            continue;
        }
        const int assign_total = count == 1 ? 3 : count == 2 ? 9 : 27;
        for (int assign = 0; assign < assign_total; ++assign) {
            uint32_t a[3]{};
            int x = assign;
            for (int i = 0; i < count; ++i) {
                a[i] = acct_space[x % 3];
                x /= 3;
            }
            for (int active_mask = 0; active_mask < (1 << count); ++active_mask) {
                for (uint32_t req : req_accts) {
                    for (int s = 0; s < 4; ++s) {
                        new (&sh->td_slots[s].execs)
                            pitlane::FanRing<pitlane::ExecNote, trading_mp::kShardExecCap>();
                        sh->td_slots[s].active.store((active_mask >> s) & 1, std::memory_order_release);
                    }
                    EngineCtx ctx{};
                    ctx.share = sh;
                    ctx.shard_orders = true;
                    ctx.td_count = count;
                    for (int i = 0; i < count; ++i) {
                        ctx.td_acct[i] = a[i];
                        ctx.td_slot[i] = static_cast<uint32_t>(i);
                    }
                    pitlane::ExecNote note{};
                    note.tag = 900 + static_cast<uint64_t>(cases);
                    note.acct = req;
                    note.name = 101;
                    note.qty = 2;
                    note.kind = 2;
                    note.hedge = 1;
                    const int rc = trading_mp::engine_exec(&ctx, note);
                    const int want_slot = route_ref(sh, ctx, req);
                    if ((rc == 0) != (want_slot >= 0)) {
                        std::fprintf(stderr, "route mismatch count=%d assign=%d active=%d req=%u rc=%d want=%d\n",
                                     count, assign, active_mask, req, rc, want_slot);
                        ++g_fails;
                    }
                    for (int s = 0; s < count; ++s) {
                        uint64_t tail = sh->td_slots[s].execs.tail();
                        const bool expected = (want_slot == s);
                        if (tail != (expected ? 1u : 0u)) {
                            std::fprintf(stderr, "lane mismatch count=%d s=%d tail=%llu expected=%d\n", count, s,
                                         static_cast<unsigned long long>(tail), expected ? 1 : 0);
                            ++g_fails;
                            continue;
                        }
                        if (tail == 1) {
                            pitlane::ExecNote got{};
                            expect(sh->td_slots[s].execs.poll(0, 0, got, false) == 1, "published note poll");
                            expect(got.tag == note.tag && got.acct == note.acct && got.name == note.name &&
                                       got.qty == note.qty && got.kind == note.kind && got.hedge == note.hedge,
                                   "routed payload identical");
                            expect(sh->td_slots[s].execs.ack_single(0), "ack routed note");
                        }
                    }
                    ++cases;
                }
            }
        }
    }
    std::printf("[formal] routing cases=%d\n", cases);
}

void check_routing_edge_cases(trading_mp::MpShare* sh) {
    for (int s = 0; s < 4; ++s) {
        new (&sh->td_slots[s].execs) pitlane::FanRing<pitlane::ExecNote, trading_mp::kShardExecCap>();
        sh->td_slots[s].active.store(s == 0 ? 1 : 0, std::memory_order_release);
    }
    EngineCtx ctx{};
    ctx.share = sh;
    ctx.shard_orders = true;
    ctx.td_count = 1;
    ctx.td_acct[0] = 2;
    ctx.td_slot[0] = 0;
    // Leader gate closed blocks before touching any lane.
    std::atomic<uint8_t> leader{0};
    ctx.leader_gate = &leader;
    pitlane::ExecNote note{};
    note.tag = 1;
    note.acct = 2;
    expect(trading_mp::engine_exec(&ctx, note) != 0, "closed leader gate refuses");
    expect(sh->td_slots[0].execs.tail() == 0, "closed leader gate leaves lane empty");
    leader.store(1, std::memory_order_release);
    // Invalid slot number is refused.
    ctx.td_slot[0] = trading_mp::kLocalGwCap;
    expect(trading_mp::engine_exec(&ctx, note) != 0, "out-of-range slot refuses");
    ctx.td_slot[0] = 0;
    // Fill the bounded lane: exactly kShardExecCap succeed, the next fails
    // without advancing the tail.
    for (uint32_t i = 0; i < trading_mp::kShardExecCap; ++i) {
        note.tag = i + 1;
        expect(trading_mp::engine_exec(&ctx, note) == 0, "lane accepts up to capacity");
    }
    expect(sh->td_slots[0].execs.tail() == trading_mp::kShardExecCap, "lane tail at capacity");
    note.tag = 999999;
    expect(trading_mp::engine_exec(&ctx, note) != 0, "full lane refuses");
    expect(sh->td_slots[0].execs.tail() == trading_mp::kShardExecCap, "full lane tail unchanged");
    // Drain and verify each note is delivered exactly once and capacity returns.
    uint64_t cur = 0;
    for (uint32_t i = 0; i < trading_mp::kShardExecCap; ++i) {
        pitlane::ExecNote got{};
        expect(sh->td_slots[0].execs.poll(cur, 0, got, false) == 1, "drain note");
        expect(got.tag == i + 1, "drain order preserved");
        expect(sh->td_slots[0].execs.ack_single(cur), "ack drained note");
        pitlane::ExecNote again{};
        expect(sh->td_slots[0].execs.poll(cur, 0, again, false) == 0, "acked note not redelivered");
        ++cur;
    }
    note.tag = 1000000;
    expect(trading_mp::engine_exec(&ctx, note) == 0, "capacity returns after drain");
}

bool same_row(const trading_mp::ExecLogRow& a, const trading_mp::ExecLogRow& b) {
    return a.tag == b.tag && a.name == b.name && a.acct == b.acct && a.qty == b.qty &&
           a.stamp_us == b.stamp_us && a.code == b.code && a.kind == b.kind && a.phase == b.phase &&
           std::strcmp(a.msg, b.msg) == 0;
}

void check_exec_log_model() {
    trading_mp::ExecLogBoard board;
    std::vector<trading_mp::ExecLogRow> ref;
    uint64_t rng = 0x123456789abcdefull;
    auto next = [&]() {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        return rng;
    };
    for (int step = 0; step < 2000; ++step) {
        trading_mp::ExecLogRow row{};
        // Early steps reuse a small tag set (updates), later steps use a wide
        // tag set so the fixed table overflows and recycles oldest rows.
        row.tag = step < 400 ? (next() % 6) + 1 : (next() % 100) + 1;
        row.name = static_cast<uint32_t>(100 + row.tag);
        row.acct = 2;
        row.qty = static_cast<int64_t>((next() % 5) + 1);
        row.stamp_us = static_cast<int64_t>(step) * 1000;
        row.code = static_cast<int32_t>(next() % 7) - 2;
        row.kind = (next() & 1) ? 1 : 2;
        row.phase = static_cast<uint8_t>((next() % 4) + 1);
        std::snprintf(row.msg, sizeof row.msg, "msg-%d-%llu", step,
                      static_cast<unsigned long long>(row.tag));
        expect(board.upsert(row), "upsert non-zero tag");
        bool found = false;
        for (auto& r : ref) {
            if (r.tag == row.tag) {
                r = row;
                found = true;
                break;
            }
        }
        if (!found) {
            if (ref.size() == static_cast<std::size_t>(trading_mp::kExecLogCap)) ref.erase(ref.begin());
            ref.push_back(row);
        }
        trading_mp::ExecLogRow got[trading_mp::kExecLogCap]{};
        const int n = board.recent(got, trading_mp::kExecLogCap);
        if (n != static_cast<int>(ref.size())) {
            std::fprintf(stderr, "exec log size step=%d got=%d ref=%zu\n", step, n, ref.size());
            ++g_fails;
            continue;
        }
        for (int i = 0; i < n; ++i) {
            if (!same_row(got[i], ref[static_cast<std::size_t>(i)])) {
                std::fprintf(stderr, "exec log row mismatch step=%d row=%d\n", step, i);
                ++g_fails;
                break;
            }
        }
        // Bounded snapshot request never returns more than requested.
        trading_mp::ExecLogRow small[3]{};
        const int sn = board.recent(small, 3);
        expect(sn == (n < 3 ? n : 3), "recent respects caller cap");
        if (sn > 0 && n > 0) expect(same_row(small[sn - 1], got[n - 1]), "recent tail matches latest row");
    }
    // Tag zero is never stored and cannot displace a real row.
    trading_mp::ExecLogRow zero{};
    zero.msg[0] = 'x';
    expect(!board.upsert(zero), "tag zero rejected");
    trading_mp::ExecLogRow got[trading_mp::kExecLogCap]{};
    const int n = board.recent(got, trading_mp::kExecLogCap);
    expect(n == trading_mp::kExecLogCap, "log remains full after zero tag");
    expect(got[n - 1].tag != 0, "no zero tag stored");
    std::printf("[formal] exec-log updates=2000 n=%d\n", n);
}

void check_option_class_predicate() {
    const uint8_t classes[] = {pitlane::kCatOther, pitlane::kCatFuture, pitlane::kCatSpot,
                               pitlane::kCatOption, pitlane::kCatStock};
    int cases = 0;
    for (uint8_t klass : classes) {
        for (int present = 0; present <= 1; ++present) {
            for (int spec_opt = 0; spec_opt <= 1; ++spec_opt) {
                pitlane::CatalogEntry ce{};
                ce.klass = klass;
                const pitlane::CatalogEntry* p = present ? &ce : nullptr;
                const bool got = pitlane::catalog_or_spec_is_option(p, spec_opt != 0);
                const bool want = (present && klass == pitlane::kCatOption) || spec_opt != 0;
                expect(got == want, "option predicate");
                ++cases;
            }
        }
    }
    expect(std::strcmp(pitlane::catalog_opt_type_name(1), "call") == 0, "call label");
    expect(std::strcmp(pitlane::catalog_opt_type_name(2), "put") == 0, "put label");
    expect(std::strcmp(pitlane::catalog_opt_type_name(0), "") == 0, "none label");
    std::printf("[formal] option-class predicate cases=%d\n", cases);
}

}  // namespace

int main() {
    check_control_plane_exhaustive();
    check_option_class_predicate();
    check_exec_log_model();

    char path[128];
    std::snprintf(path, sizeof path, "/tmp/pitlane_exec_formal_%ld.bin", static_cast<long>(::getpid()));
    pitlane::MapInfo map{};
    trading_mp::MpShare* sh = trading_mp::mp_share_open(path, true, &map);
    if (!sh) {
        std::fprintf(stderr, "fail: mp_share_open\n");
        return 1;
    }
    check_routing_exhaustive(sh);
    check_routing_edge_cases(sh);
    pitlane::map_release(&map);
    ::unlink(path);

    if (g_fails) {
        std::fprintf(stderr, "option exercise checks failed: %d\n", g_fails);
        return 1;
    }
    std::printf("option exercise checks ok\n");
    return 0;
}
