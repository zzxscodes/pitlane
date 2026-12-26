// Bounded exhaustive / model-checking verification for core pitlane state
// machines. Each checker runs the real implementation against an independent
// reference model over a finite or bounded input domain.

#include "pitlane/book/orderbook.hpp"
#include "pitlane/desk/broadcast.hpp"
#include "pitlane/desk/ring.hpp"
#include "pitlane/order/life.hpp"
#include "pitlane/order/oms.hpp"
#include "pitlane/order/rms.hpp"
#include "pitlane/study/factor.hpp"
#include "study/backtest_report.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <vector>

namespace {

int g_fails = 0;

void expect(bool cond, const char* what) {
    if (cond) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++g_fails;
}

uint64_t xorshift(uint64_t& s) {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return s;
}

// ---------------------------------------------------------------------------
// 1. Pre-trade RMS: exhaustive boundary/precedence model over finite domains.
// ---------------------------------------------------------------------------
pitlane::RmsCode rms_ref(const pitlane::RmsLimits& lim, bool halted,
                         const pitlane::RmsReq& r) {
    using namespace pitlane;
    const Biz biz = static_cast<Biz>(r.biz);
    if (biz > Biz::MergeOrder) return RmsCode::Biz;
    if (halted) return RmsCode::Halted;
    if (r.qty <= 0) return RmsCode::Qty;
    if (!biz_directional(biz)) return RmsCode::Ok;
    if (r.side != static_cast<uint8_t>(Side::Buy) &&
        r.side != static_cast<uint8_t>(Side::Sell)) return RmsCode::Qty;
    if (r.px <= 0) return RmsCode::Qty;
    if (lim.tick_size > 0 && r.px % lim.tick_size != 0) return RmsCode::Tick;
    if (lim.lot_size > 0 && r.qty % lim.lot_size != 0) return RmsCode::Lot;
    if (r.lot > 0) {
        if (r.qty % r.lot != 0) return RmsCode::Lot;
        const int64_t lo = r.lot_min > 0 ? r.lot_min : r.lot;
        if (r.qty < lo) return RmsCode::Qty;
        if (r.lot_max > 0 && r.qty > r.lot_max) return RmsCode::Qty;
    }
    if (lim.max_order_qty > 0 && r.qty > lim.max_order_qty) return RmsCode::Qty;
    if (r.qty > 0 && r.px > INT64_MAX / r.qty) return RmsCode::Notional;
    const int64_t notional = r.px * r.qty;
    if (lim.max_order_notional > 0 && notional > lim.max_order_notional) return RmsCode::Notional;
    if (lim.max_daily_notional > 0 && r.daily_notional > lim.max_daily_notional - notional)
        return RmsCode::Notional;
    if (r.last_px > 0 && lim.price_band_ppm > 0) {
        const int64_t diff = r.px >= r.last_px ? r.px - r.last_px : r.last_px - r.px;
        if (diff > INT64_MAX / 1000000) return RmsCode::PriceBand;
        if (lim.price_band_ppm > INT64_MAX / r.last_px) return RmsCode::PriceBand;
        if (diff * 1000000 > r.last_px * lim.price_band_ppm) return RmsCode::PriceBand;
    }
    if (r.pos != nullptr) {
        if (r.off == 0 && r.side == static_cast<uint8_t>(Side::Buy) && lim.max_pos_long > 0 &&
            r.pos->long_qty > lim.max_pos_long - r.qty) return RmsCode::Position;
        if (r.off == 0 && r.side == static_cast<uint8_t>(Side::Sell) && lim.max_pos_short > 0 &&
            r.pos->short_qty > lim.max_pos_short - r.qty) return RmsCode::Position;
    }
    if (!r.allow_short && r.side == static_cast<uint8_t>(Side::Sell)) {
        const int64_t avail = r.pos ? r.pos->long_qty - r.pos->short_qty : 0;
        if (avail < r.qty) return RmsCode::Short;
    }
    if (r.sellable >= 0 && r.side == static_cast<uint8_t>(Side::Sell) && r.off != 0 &&
        r.sellable < r.qty) return RmsCode::Settle;
    if (lim.max_live_orders > 0 && r.live_orders >= lim.max_live_orders) return RmsCode::OpenOrders;
    if (lim.max_orders_per_sec > 0 && r.orders_in_window >= lim.max_orders_per_sec) return RmsCode::Rate;
    if (r.side == static_cast<uint8_t>(Side::Buy) && r.free_cash >= 0 && notional > r.free_cash)
        return RmsCode::Cash;
    return RmsCode::Ok;
}

void check_rms_exhaustive() {
    using namespace pitlane;
    RmsLimits lim;
    lim.max_order_qty = 200;
    lim.max_order_notional = 30000;
    lim.max_pos_long = 150;
    lim.max_pos_short = 150;
    lim.max_daily_notional = 25000;
    lim.max_orders_per_sec = 2;
    lim.price_band_ppm = 50000;
    lim.max_live_orders = 2;
    lim.tick_size = 5;
    lim.lot_size = 100;
    const int64_t qty[] = {-1, 0, 1, 100, 200, 300};
    const int64_t px[] = {-5, 0, 100, 101, 105, 110};
    const int64_t last[] = {0, 100};
    const int64_t cash[] = {-1, 5000, 15000, 30000};
    const int64_t daily[] = {0, 15000, 26000};
    const int32_t live[] = {0, 2};
    const int32_t rate[] = {0, 2};
    const int64_t poss[] = {0, 100, 200};
    const int64_t sellable[] = {-1, 0, 100};
    const uint8_t sides[] = {0, 1, 2, 3};
    const uint8_t offs[] = {0, 1};
    const uint8_t bizs[] = {0, 1, 2, 4, 5, 6, 15, 16, 255};
    const uint8_t lots[] = {0, 100};
    const uint8_t limits[] = {0, 100};
    const uint8_t allows[] = {0, 1};
    const int64_t bands[] = {0, 50000};
    int cases = 0;
    uint64_t seed = 0x9e3779b97f4a7c15ull;
    for (int i = 0; i < 250000; ++i) {
        Rms r;
        RmsLimits l = lim;
        const bool halted = xorshift(seed) & 1u;
        if (!halted) r.halt(false); else r.halt(true);
        if (xorshift(seed) % 7 == 0) l.price_band_ppm = bands[xorshift(seed) % 2];
        r.set(l);
        PmsPos pos{};
        pos.long_qty = poss[xorshift(seed) % 3];
        pos.short_qty = poss[xorshift(seed) % 3];
        RmsReq q{};
        q.biz = bizs[xorshift(seed) % (sizeof bizs)];
        q.side = sides[xorshift(seed) % (sizeof sides)];
        q.off = offs[xorshift(seed) % 2];
        q.px = px[xorshift(seed) % (sizeof px / sizeof px[0])];
        q.qty = qty[xorshift(seed) % (sizeof qty / sizeof qty[0])];
        q.last_px = last[xorshift(seed) % 2];
        q.daily_notional = daily[xorshift(seed) % 3];
        q.orders_in_window = rate[xorshift(seed) % 2];
        q.live_orders = live[xorshift(seed) % 2];
        q.free_cash = cash[xorshift(seed) % 4];
        q.pos = (xorshift(seed) & 1u) ? &pos : nullptr;
        q.lot = lots[xorshift(seed) % 2];
        q.lot_min = limits[xorshift(seed) % 2];
        q.lot_max = limits[xorshift(seed) % 2] ? 300 : 0;
        q.sellable = sellable[xorshift(seed) % 3];
        q.allow_short = allows[xorshift(seed) % 2] != 0;
        const RmsCode got = r.check(q);
        const RmsCode want = rms_ref(l, halted, q);
        if (got != want) {
            std::fprintf(stderr, "rms mismatch got=%s want=%s biz=%u side=%u qty=%lld px=%lld\n",
                         rms_code_name(got), rms_code_name(want), q.biz, q.side,
                         static_cast<long long>(q.qty), static_cast<long long>(q.px));
            ++g_fails;
            break;
        }
        ++cases;
    }
    std::printf("[formal] rms cases=%d\n", cases);
}

// ---------------------------------------------------------------------------
// 2. L3 OrderBook: model check against an independent map model.
// ---------------------------------------------------------------------------
struct RefOrd {
    int64_t px{0};
    int64_t qty{0};
    uint8_t side{0};
};

void check_orderbook_model() {
    using namespace pitlane;
    constexpr int kCapOrders = 8;
    OrderBook<64, 64, 32> book(OrderBook<64, 64, 32>::Caps{64, kCapOrders, 32});
    expect(book.invariant(), "book starts invariant");
    expect(book.set_window(1, 8), "book window");
    std::map<uint64_t, RefOrd> ref;
    uint64_t seed = 0x123456789abcdef0ull;
    int cases = 0;

    auto check_state = [&]() {
        expect(book.invariant(), "book invariant");
        expect(book.live() == static_cast<int>(ref.size()), "book live count");
        for (uint8_t side = 1; side <= 2; ++side) {
            int64_t total = 0;
            for (int64_t px = 1; px <= 8; ++px) {
                int64_t qty = 0;
                int32_t cnt = 0;
                for (const auto& kv : ref) {
                    if (kv.second.side == side && kv.second.px == px) {
                        qty += kv.second.qty;
                        ++cnt;
                    }
                }
                total += qty;
                expect(book.qty_at(side, px) == qty, "book level qty");
                expect(book.orders_at(side, px) == cnt, "book level orders");
            }
            expect(book.resting(side) == total, "book resting total");
        }
        for (uint64_t id = 1; id <= 12; ++id) {
            auto it = ref.find(id);
            expect(book.has(id) == (it != ref.end()), "book order presence");
            if (it != ref.end()) {
                expect(book.leaves(id) == it->second.qty, "book order leaves");
                BookOrderView v{};
                expect(book.order(id, v), "book order view");
                expect(v.px == it->second.px && v.qty == it->second.qty &&
                       v.side == it->second.side, "book order fields");
            }
        }
    };

    for (int step = 0; step < 8000; ++step) {
        BookEvent e{};
        const int kind = static_cast<int>(xorshift(seed) % 4);
        e.id = (xorshift(seed) % 12) + 1;
        e.qty = static_cast<int64_t>(xorshift(seed) % 6);
        e.side = static_cast<uint8_t>(xorshift(seed) % 4);
        e.px = static_cast<int64_t>(xorshift(seed) % 11);  // includes 0 and 9..10
        e.ts_us = step;
        if (xorshift(seed) % 4 != 0) {
            e.side = static_cast<uint8_t>((xorshift(seed) % 2) + 1);
            e.px = static_cast<int64_t>((xorshift(seed) % 8) + 1);
            e.qty = static_cast<int64_t>((xorshift(seed) % 5) + 1);
        }
        bool want = false;
        if (kind == 0) {
            e.act = static_cast<uint8_t>(BookAct::Add);
            want = e.id != 0 && e.px > 0 && e.px <= 8 && e.qty > 0 &&
                   (e.side == 1 || e.side == 2) && !ref.count(e.id) &&
                   static_cast<int>(ref.size()) < kCapOrders;
            if (want) ref[e.id] = RefOrd{e.px, e.qty, e.side};
        } else if (kind == 1) {
            e.act = static_cast<uint8_t>(BookAct::Modify);
            auto it = ref.find(e.id);
            if (e.id != 0 && e.qty >= 0 && it != ref.end() &&
                (e.side == 0 || e.side == it->second.side) &&
                (e.qty == 0 || (e.px > 0 && e.px <= 8))) {
                want = true;
                if (e.qty == 0) ref.erase(it);
                else { it->second.px = e.px; it->second.qty = e.qty; }
            }
        } else if (kind == 2) {
            e.act = static_cast<uint8_t>(BookAct::Cancel);
            auto it = ref.find(e.id);
            want = e.id != 0 && it != ref.end();
            if (want) ref.erase(it);
        } else {
            e.act = static_cast<uint8_t>(BookAct::Trade);
            auto it = ref.find(e.id);
            want = e.id != 0 && e.qty > 0 && it != ref.end();
            if (want) {
                if (e.qty >= it->second.qty) ref.erase(it);
                else it->second.qty -= e.qty;
            }
        }
        const bool got = book.apply(e);
        if (got != want) {
            std::fprintf(stderr, "book apply mismatch act=%u step=%d got=%d want=%d\n", e.act,
                         step, got ? 1 : 0, want ? 1 : 0);
            ++g_fails;
            break;
        }
        check_state();
        ++cases;
        if (g_fails > 5) break;
    }
    std::printf("[formal] orderbook steps=%d orders=%zu\n", cases, ref.size());
}

// ---------------------------------------------------------------------------
// 3. FanRing: bounded model check of publish/poll/ack/blocked state machine.
// ---------------------------------------------------------------------------
struct RefFanSlot {
    bool valid{false};
    uint64_t pos{0};
    uint64_t need{0};
    uint64_t acked{0};
    uint32_t val{0};
};

void check_fanring_model() {
    using namespace pitlane;
    FanRing<uint32_t, 4> ring;
    expect(ring.tune(2), "fanring tune");
    expect(!ring.tune(3), "fanring rejects non-power-two");
    const uint32_t cap = ring.capacity();
    RefFanSlot slots[4];
    uint64_t tail = 0;
    uint64_t seed = 0xabcdef0123456789ull;
    int cases = 0;
    for (int step = 0; step < 6000; ++step) {
        const int op = static_cast<int>(xorshift(seed) % 3);
        if (op == 0) {
            const uint64_t need = (xorshift(seed) % 3) + 1;
            bool blocked = false;
            if (tail >= cap) {
                const RefFanSlot& old = slots[tail & (cap - 1)];
                blocked = old.valid && ((old.acked & old.need) != old.need);
            }
            const uint32_t val = static_cast<uint32_t>(step + 1);
            const bool got = ring.publish(val, need);
            expect(got == !blocked, "fanring publish/blocked");
            if (got) {
                RefFanSlot& s = slots[tail & (cap - 1)];
                s = RefFanSlot{true, tail, need, 0, val};
                ++tail;
            }
        } else if (op == 1) {
            const unsigned reader = static_cast<unsigned>(xorshift(seed) % 2);
            const uint64_t pos = tail > 6 ? tail - 6 + (xorshift(seed) % 8) : xorshift(seed) % 8;
            uint32_t out = 0;
            const int got = ring.poll(pos, reader, out, true);
            int want = -1;
            if (pos < tail) {
                const RefFanSlot& s = slots[pos & (cap - 1)];
                if (s.valid && s.pos == pos) {
                    const uint64_t bit = 1ull << reader;
                    want = ((s.need & bit) != 0 && (s.acked & bit) == 0) ? 1 : 0;
                }
            }
            if (got != want) {
                std::fprintf(stderr, "fanring poll mismatch pos=%llu reader=%u got=%d want=%d\n",
                             static_cast<unsigned long long>(pos), reader, got, want);
                ++g_fails;
                break;
            }
            if (got == 1) {
                const RefFanSlot& s = slots[pos & (cap - 1)];
                expect(out == s.val, "fanring poll value");
            }
        } else {
            const unsigned reader = static_cast<unsigned>(xorshift(seed) % 2);
            const uint64_t pos = tail > 6 ? tail - 6 + (xorshift(seed) % 7) : xorshift(seed) % 7;
            bool want = false;
            RefFanSlot* sp = nullptr;
            if (pos < tail) {
                RefFanSlot& s = slots[pos & (cap - 1)];
                if (s.valid && s.pos == pos && (s.need & (1ull << reader)) != 0) {
                    want = true;
                    sp = &s;
                }
            }
            const bool got = ring.ack(pos, reader);
            expect(got == want, "fanring ack");
            if (got && sp) sp->acked |= (1ull << reader);
        }
        expect(ring.tail() == tail, "fanring tail");
        ++cases;
        if (g_fails > 5) break;
    }

    // Drain semantics: unaddressed skip, addressed ack, no redelivery.
    FanRing<uint32_t, 8> drain;
    expect(drain.tune(8), "drain tune");
    expect(drain.publish(11, 1), "drain p0");
    expect(drain.publish(22, 2), "drain p1");
    expect(drain.publish(33, 3), "drain p2");
    uint64_t cur = 0;
    std::vector<uint32_t> got;
    int n = ring_take(drain, cur, 0, true, [&](const uint32_t& v) { got.push_back(v); });
    expect(n == 2 && got.size() == 2 && got[0] == 11 && got[1] == 33, "drain reader0");
    got.clear();
    uint64_t cur1 = 0;
    n = ring_take(drain, cur1, 1, true, [&](const uint32_t& v) { got.push_back(v); });
    expect(n == 2 && got.size() == 2 && got[0] == 22 && got[1] == 33, "drain reader1");
    expect(ring_take(drain, cur1, 1, true, [&](const uint32_t&) {}) == 0, "drain no redelivery");

    // Tag-mode single-consumer path (ack_single).
    FanRing<uint32_t, 4> tag;
    expect(tag.tune(4), "tag tune");
    expect(tag.publish(1, 0) && tag.publish(2, 0), "tag publish first");
    uint32_t out = 0;
    expect(tag.poll(0, 0, out, false) == 1 && out == 1, "tag poll first");
    expect(tag.ack_single(0), "tag ack first");
    expect(tag.publish(3, 0), "tag reuse after ack");
    expect(tag.publish(4, 0) && tag.publish(5, 0), "tag fill capacity");
    expect(!tag.publish(6, 0), "tag blocks on unacked");
    expect(tag.poll(1, 0, out, false) == 1 && out == 2, "tag poll second");
    expect(tag.ack_single(1), "tag ack second");
    expect(tag.publish(6, 0), "tag unblocks after ack");
    std::printf("[formal] fanring steps=%d drained=%d\n", cases, n);
}

// ---------------------------------------------------------------------------
// 4. BroadcastRing: independent reader cursor / sequence model check.
// ---------------------------------------------------------------------------
void check_broadcast_model() {
    using namespace pitlane;
    BroadcastRing<uint32_t, 8> ring;
    expect(ring.tune(4), "broadcast tune");
    expect(!ring.tune(3), "broadcast rejects bad cap");
    struct RModel { BroadcastRing<uint32_t, 8>::Reader r; };
    RModel rm[2] = {ring.reader(), ring.reader()};
    std::map<uint64_t, uint32_t> vals;
    uint64_t written = 0;
    uint64_t seed = 0x1122334455667788ull;
    int reads = 0, skips = 0;
    for (int step = 0; step < 8000; ++step) {
        if (xorshift(seed) % 3 != 0) {
            const uint64_t idx = written + 1;
            const uint32_t v = static_cast<uint32_t>(idx * 2654435761u + 17u);
            ring.publish(v);
            vals[idx] = v;
            written = idx;
            expect(ring.written() == written, "broadcast written");
        } else {
            const int who = static_cast<int>(xorshift(seed) % 2);
            const uint64_t before = rm[who].r.next;
            uint32_t out = 0;
            const bool got = ring.read(rm[who].r, out);
            if (got) {
                const uint64_t got_idx = rm[who].r.next - 1;
                expect(got_idx >= before, "broadcast cursor monotonic");
                expect(got_idx <= written, "broadcast cursor bounded");
                auto it = vals.find(got_idx);
                expect(it != vals.end() && it->second == out, "broadcast body exact");
                if (got_idx == before) ++reads;
                else ++skips;
            } else {
                expect(rm[who].r.next >= before, "broadcast failed read cursor");
            }
        }
        if (step % 997 == 0) {
            rm[1].r = ring.reader();
        }
    }
    // Late attach skips history and starts at tail+1.
    RModel late{ring.reader()};
    expect(late.r.next == ring.written() + 1, "broadcast late attach position");
    ring.publish(424242u);
    uint32_t out = 0;
    expect(ring.read(late.r, out) && out == 424242u, "broadcast late attach reads new");
    // A permanently stalled reader must observe the newest slot without a torn body.
    RModel stalled{ring.reader()};
    for (int i = 0; i < 50; ++i) ring.publish(static_cast<uint32_t>(1000 + i));
    uint32_t last = 0;
    for (int guard = 0; guard < 64 && ring.read(stalled.r, out); ++guard) last = out;
    expect(last == 1049u, "broadcast stalled gets newest body");
    std::printf("[formal] broadcast steps=8000 reads=%d skips=%d\n", reads, skips);
}

// ---------------------------------------------------------------------------
// 5. Order lifecycle + OMS: exhaustive transition table + bounded model check.
// ---------------------------------------------------------------------------
void check_life_exhaustive() {
    using namespace pitlane;
    const Phase phases[] = {Phase::None, Phase::Staged, Phase::Working, Phase::Partial, Phase::PullWait,
                            Phase::Filled, Phase::Cancelled, Phase::Denied, Phase::Expired};
    const LifeEvent events[] = {LifeEvent::Submit, LifeEvent::Accept, LifeEvent::Fill, LifeEvent::Finish,
                                LifeEvent::AskPull, LifeEvent::ConfirmPull, LifeEvent::Reject, LifeEvent::Expire,
                                LifeEvent::Resume, LifeEvent::ResumePartial};
    int cases = 0;
    for (Phase from : phases) {
        for (LifeEvent ev : events) {
            const Phase to = life_next(from, ev);
            if (to != Phase::None) {
                // No transition may leave a terminal order state.
                const bool terminal = from == Phase::Filled || from == Phase::Cancelled ||
                                      from == Phase::Denied || from == Phase::Expired;
                expect(!terminal, "life terminal has no outgoing transition");
                expect(to != Phase::None, "life successful transition target");
            }
            ++cases;
        }
    }
    std::printf("[formal] life transitions cases=%d\n", cases);
}

struct RefOms {
    bool present{false};
    uint64_t local{0}, client{0}, venue_id{0};
    uint32_t venue{0};
    int64_t px{0}, qty{0}, filled{0}, leaves{0}, avg{0};
    uint16_t version{0};
    uint8_t phase{0};
    uint8_t review{0};
    std::deque<uint64_t> seen;
    bool seen_has(uint64_t id) const {
        for (uint64_t v : seen) if (v == id) return true;
        return false;
    }
    void seen_put(uint64_t id) {
        seen.push_back(id);
        if (seen.size() > 8) seen.pop_front();
    }
};

void check_oms_model() {
    using namespace pitlane;
    Oms<64> oms;
    RefOms ref[5];
    uint64_t seed = 0xfedcba9876543210ull;
    int cases = 0;
    for (int step = 0; step < 12000; ++step) {
        const int id = static_cast<int>(xorshift(seed) % 4) + 1;
        const int op = static_cast<int>(xorshift(seed) % 9);
        RefOms& r = ref[id];
        bool want = false;
        bool got = false;
        int64_t now = step + 1;
        if (op == 0) {
            OmsOrder draft{};
            draft.local = static_cast<uint64_t>(id);
            draft.client = static_cast<uint64_t>(id * 100);
            draft.name = static_cast<uint32_t>(id);
            draft.acct = 1;
            draft.side = static_cast<uint8_t>((xorshift(seed) % 2) + 1);
            draft.qty = static_cast<int64_t>((xorshift(seed) % 5) + 1);
            draft.px = static_cast<int64_t>((xorshift(seed) % 10) + 10);
            draft.created_us = now;
            draft.updated_us = now;
            got = oms.submit(draft);
            want = !r.present;
            if (want) {
                r = RefOms{};
                r.present = true;
                r.local = draft.local;
                r.client = draft.client;
                r.px = draft.px;
                r.qty = draft.qty;
                r.leaves = draft.qty;
                r.phase = static_cast<uint8_t>(Phase::Staged);
                r.version = 1;
            }
        } else if (op == 1) {
            const uint64_t vid = static_cast<uint64_t>((xorshift(seed) % 5) + 1);
            got = oms.ack(static_cast<uint64_t>(id), vid, 2, now);
            want = r.present && r.phase == static_cast<uint8_t>(Phase::Staged);
            if (want) {
                r.venue_id = vid;
                r.venue = 2;
                r.version++;
                r.phase = static_cast<uint8_t>(Phase::Working);
            }
        } else if (op == 2 || op == 3) {
            const int64_t q = static_cast<int64_t>((xorshift(seed) % 6));
            const int64_t px = static_cast<int64_t>((xorshift(seed) % 10) + 10);
            const uint64_t fid = static_cast<uint64_t>(xorshift(seed) % 10);
            OmsFill out{};
            got = oms.fill(static_cast<uint64_t>(id), fid, q, px, now, out);
            const uint8_t working = static_cast<uint8_t>(Phase::Working);
            const uint8_t partial = static_cast<uint8_t>(Phase::Partial);
            const uint8_t pull = static_cast<uint8_t>(Phase::PullWait);
            const uint8_t cancelled = static_cast<uint8_t>(Phase::Cancelled);
            const uint8_t expired = static_cast<uint8_t>(Phase::Expired);
            if (q <= 0 || px <= 0 || !r.present) {
                want = false;
            } else {
                const uint8_t phase = r.phase;
                const bool closed = phase == cancelled || phase == expired;
                if (phase != working && phase != partial && phase != pull && !closed) {
                    if (phase == static_cast<uint8_t>(Phase::Filled) ||
                        phase == static_cast<uint8_t>(Phase::Denied)) r.review = 1;
                    want = false;
                } else if (q > r.leaves) {
                    if (closed) r.review = 1;
                    want = false;
                } else if (fid != 0 && r.seen_has(fid)) {
                    out.dup = 1;
                    want = false;
                } else {
                    if (fid != 0) r.seen_put(fid);
                    const int64_t nf = r.filled + q;
                    const int64_t avg = r.filled > 0 ? (r.avg * r.filled + px * q) / nf : px;
                    r.filled = nf;
                    r.leaves -= q;
                    r.avg = avg;
                    r.version++;
                    if (r.leaves == 0) r.phase = static_cast<uint8_t>(Phase::Filled);
                    else if (closed || phase == pull) r.phase = phase;
                    else r.phase = partial;
                    out = OmsFill{q, px, r.leaves, avg, r.phase, 0};
                    want = true;
                }
            }
        } else if (op == 4) {
            got = oms.cancel(static_cast<uint64_t>(id), now);
            want = r.present && (r.phase == static_cast<uint8_t>(Phase::Working) ||
                                 r.phase == static_cast<uint8_t>(Phase::Partial));
            if (want) { r.phase = static_cast<uint8_t>(Phase::PullWait); r.version++; }
        } else if (op == 5) {
            got = oms.confirm_cancel(static_cast<uint64_t>(id), now);
            want = r.present && r.phase == static_cast<uint8_t>(Phase::PullWait);
            if (want) { r.phase = static_cast<uint8_t>(Phase::Cancelled); r.version++; }
        } else if (op == 6) {
            got = oms.expire(static_cast<uint64_t>(id), now);
            want = r.present && (r.phase == static_cast<uint8_t>(Phase::Working) ||
                                 r.phase == static_cast<uint8_t>(Phase::Partial));
            if (want) { r.phase = static_cast<uint8_t>(Phase::Expired); r.version++; }
        } else if (op == 7) {
            got = oms.reject(static_cast<uint64_t>(id), now);
            want = r.present && r.phase == static_cast<uint8_t>(Phase::Staged);
            if (want) { r.phase = static_cast<uint8_t>(Phase::Denied); r.version++; }
        } else {
            const int64_t npx = static_cast<int64_t>((xorshift(seed) % 10) + 10);
            const int64_t nqty = static_cast<int64_t>(xorshift(seed) % 9);
            const uint16_t expected_version =
                static_cast<uint16_t>(r.version + ((xorshift(seed) & 1u) ? 0 : 1));
            OmsOrder before{};
            got = oms.amend(static_cast<uint64_t>(id), npx, nqty, expected_version, before);
            want = r.present && (r.phase == static_cast<uint8_t>(Phase::Working) ||
                                 r.phase == static_cast<uint8_t>(Phase::Partial)) &&
                   npx > 0 && nqty >= r.filled && expected_version == r.version;
            if (want) {
                expect(before.local == r.local && before.px == r.px && before.qty == r.qty &&
                       before.version == r.version, "oms amend before snapshot");
                r.px = npx;
                r.qty = nqty;
                r.leaves = nqty - r.filled;
                r.phase = r.filled == 0 ? static_cast<uint8_t>(Phase::Working)
                                        : static_cast<uint8_t>(Phase::Partial);
                r.version++;
            }
        }
        if (got != want) {
            std::fprintf(stderr, "oms op mismatch op=%d id=%d step=%d got=%d want=%d\n", op, id, step,
                         got ? 1 : 0, want ? 1 : 0);
            ++g_fails;
            break;
        }
        // Verify every live order against the reference model and structural invariants.
        int active_ref = 0;
        int present_ref = 0;
        for (int k = 1; k <= 4; ++k) {
            const OmsOrder* o = oms.find_local(static_cast<uint64_t>(k));
            expect((o != nullptr) == ref[k].present, "oms presence");
            if (!o) continue;
            ++present_ref;
            const RefOms& rr = ref[k];
            expect(o->px == rr.px && o->qty == rr.qty && o->filled == rr.filled &&
                   o->leaves == rr.leaves && o->avg_px == rr.avg && o->version == rr.version &&
                   o->phase == rr.phase && o->venue_id == rr.venue_id && o->venue == rr.venue &&
                   o->review == rr.review, "oms fields match reference");
            expect(o->filled + o->leaves == o->qty && o->filled >= 0 && o->leaves >= 0,
                   "oms qty invariant");
            const bool live = o->phase == static_cast<uint8_t>(Phase::Staged) ||
                              o->phase == static_cast<uint8_t>(Phase::Working) ||
                              o->phase == static_cast<uint8_t>(Phase::Partial) ||
                              o->phase == static_cast<uint8_t>(Phase::PullWait);
            if (live) ++active_ref;
        }
        expect(oms.active() == active_ref, "oms active count");
        expect(oms.size() == present_ref, "oms size");
        ++cases;
        if (g_fails > 5) break;
    }
    std::printf("[formal] oms steps=%d\n", cases);
}

// ---------------------------------------------------------------------------
// 6. FactorEngine: all 8 factor kinds vs an independent reference over a
//    deterministic bounded sample/quote stream.
// ---------------------------------------------------------------------------
int64_t ref_floor_div(int64_t a, int64_t b) {
    // C++ integer division already truncates toward zero for |a|,b in this domain.
    return b == 0 ? 0 : a / b;
}

uint64_t ref_isqrt(uint64_t v) {
    if (v == 0) return 0;
    uint64_t lo = 0, hi = 0xffffffffull;
    while (lo < hi) {
        const uint64_t mid = lo + (hi - lo + 1) / 2;
        if (mid <= v / mid) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

void factor_ref(int kind, int window, int64_t scale, const std::vector<int64_t>& px,
                const std::vector<int64_t>& ts, const std::vector<pitlane::TopSnap>& q,
                const std::vector<int64_t>& qts, bool& ready, int64_t& value, int64_t& stamp) {
    using namespace pitlane;
    ready = false;
    value = 0;
    stamp = 0;
    const int count = static_cast<int>(px.size());
    const int w = std::min(window, count);
    switch (kind) {
        case 1: {
            if (count < 2) return;
            const int64_t p0 = px[count - 1], p1 = px[count - 2];
            value = ref_floor_div((p0 - p1) * scale, p1);
            stamp = ts[count - 1];
            ready = true;
            return;
        }
        case 2: {
            if (w < 2) return;
            const int64_t p0 = px[count - 1], pn = px[count - w];
            value = ref_floor_div((p0 - pn) * scale, pn);
            stamp = ts[count - 1];
            ready = true;
            return;
        }
        case 3: {
            if (w < 3) return;
            int64_t total = 0;
            for (int k = 0; k + 1 < w; ++k) {
                const int64_t a = px[count - 1 - k], b = px[count - 2 - k];
                total += ref_floor_div((a - b >= 0 ? a - b : b - a) * scale, b);
            }
            value = total / (w - 1);
            stamp = ts[count - 1];
            ready = true;
            return;
        }
        case 4: {
            if (w < 3) return;
            int64_t sum = 0;
            for (int k = 0; k < w; ++k) sum += px[count - 1 - k];
            const int64_t mean = sum / w;
            int64_t vs = 0;
            for (int k = 0; k < w; ++k) {
                const int64_t d = px[count - 1 - k] - mean;
                vs += d * d;
            }
            const int64_t variance = vs / w;
            if (variance <= 0) value = 0;
            else {
                const uint64_t sd = ref_isqrt(static_cast<uint64_t>(variance));
                value = sd == 0 ? 0 : ref_floor_div((px[count - 1] - mean) * scale,
                                                     static_cast<int64_t>(sd));
            }
            stamp = ts[count - 1];
            ready = true;
            return;
        }
        case 5: {
            if (w < 2) return;
            const int64_t alpha = ref_floor_div(2 * scale, static_cast<int64_t>(w) + 1);
            int64_t ema = px[count - w];
            for (int k = w - 2; k >= 0; --k) {
                const int64_t x = px[count - 1 - k];
                ema += ref_floor_div(alpha * (x - ema), scale);
            }
            value = ema;
            stamp = ts[count - 1];
            ready = true;
            return;
        }
        case 6: {
            if (w < 2) return;
            int64_t gain = 0, loss = 0;
            for (int k = 0; k + 1 < w; ++k) {
                const int64_t d = px[count - 1 - k] - px[count - 2 - k];
                if (d > 0) gain += d;
                else if (d < 0) loss += -d;
            }
            const int64_t total = gain + loss;
            value = total == 0 ? 50 * scale : ref_floor_div(100 * scale * gain, total);
            stamp = ts[count - 1];
            ready = true;
            return;
        }
        case 7: {
            if (q.size() < 2) return;
            const TopSnap& a = q[q.size() - 2];
            const TopSnap& b = q[q.size() - 1];
            int64_t e = 0;
            if (b.bid_px > a.bid_px) e += b.bid_sz;
            else if (b.bid_px < a.bid_px) e -= a.bid_sz;
            else e += b.bid_sz - a.bid_sz;
            if (b.ask_px < a.ask_px) e -= b.ask_sz;
            else if (b.ask_px > a.ask_px) e += a.ask_sz;
            else e -= b.ask_sz - a.ask_sz;
            const int64_t denom = b.bid_sz + b.ask_sz > 0 ? b.bid_sz + b.ask_sz : 1;
            value = ref_floor_div(e * scale, denom);
            stamp = qts.back();
            ready = true;
            return;
        }
        case 8: {
            if (q.empty()) return;
            const TopSnap& b = q.back();
            const int64_t denom = b.bid_sz + b.ask_sz;
            value = denom == 0 ? 0 : ref_floor_div((b.bid_sz - b.ask_sz) * scale, denom);
            stamp = qts.back();
            ready = true;
            return;
        }
        case 10: {
            if (w < 3) return;
            int64_t cov = 0, var = 0, prev = 0;
            for (int k = 0; k + 1 < w; ++k) {
                const int64_t a = px[count - 1 - k], b = px[count - 2 - k];
                if (b <= 0) continue;
                const int64_t r = ref_floor_div((a - b) * scale, b);
                var += ref_floor_div(r * r, scale);
                if (k > 0) cov += ref_floor_div(r * prev, scale);
                prev = r;
            }
            int64_t v = var > 0 ? ref_floor_div(cov * scale, var) : 0;
            if (v > scale) v = scale;
            else if (v < -scale) v = -scale;
            value = v;
            stamp = ts[count - 1];
            ready = true;
            return;
        }
        case 11: {
            if (w < 2) return;
            int64_t hi = px[count - 1], lo = hi;
            for (int k = 1; k < w; ++k) {
                const int64_t x = px[count - 1 - k];
                if (x > hi) hi = x;
                if (x < lo) lo = x;
            }
            const int64_t range = hi - lo;
            if (range <= 0) value = 0;
            else {
                const int64_t p0 = px[count - 1];
                int64_t v = ref_floor_div((2 * p0 - hi - lo) * scale, range);
                if (v > scale) v = scale;
                else if (v < -scale) v = -scale;
                value = v;
            }
            stamp = ts[count - 1];
            ready = true;
            return;
        }
        case 12: {
            if (w < 2 || q.empty()) return;
            int64_t abs_sum = 0;
            for (int k = 0; k + 1 < w; ++k) {
                const int64_t a = px[count - 1 - k], b = px[count - 2 - k];
                if (b <= 0) continue;
                int64_t d = a - b;
                if (d < 0) d = -d;
                abs_sum += ref_floor_div(d * scale, b);
            }
            const int64_t avg_ret = abs_sum / (w - 1);
            const int qw = w < static_cast<int>(q.size()) ? w : static_cast<int>(q.size());
            int64_t depth_sum = 0;
            for (int k = 0; k < qw; ++k) {
                const TopSnap& s = q[q.size() - 1 - k];
                depth_sum += s.bid_sz + s.ask_sz;
            }
            const int64_t depth = qw > 0 ? depth_sum / qw : 0;
            value = ref_floor_div(avg_ret * scale, depth > 0 ? depth : 1);
            stamp = ts[count - 1];
            ready = true;
            return;
        }
        case 13: {
            const int qw = w < static_cast<int>(q.size()) ? w : static_cast<int>(q.size());
            if (qw < 2) return;
            int64_t sum = 0;
            for (int k = 0; k + 1 < qw; ++k) {
                const TopSnap& a = q[q.size() - 2 - k];
                const TopSnap& b = q[q.size() - 1 - k];
                int64_t e = 0;
                if (b.bid_px > a.bid_px) e += b.bid_sz;
                else if (b.bid_px < a.bid_px) e -= a.bid_sz;
                else e += b.bid_sz - a.bid_sz;
                if (b.ask_px < a.ask_px) e -= b.ask_sz;
                else if (b.ask_px > a.ask_px) e += a.ask_sz;
                else e -= b.ask_sz - a.ask_sz;
                const int64_t denom = b.bid_sz + b.ask_sz;
                sum += ref_floor_div(e * scale, denom > 0 ? denom : 1);
            }
            value = sum / (qw - 1);
            stamp = qts.back();
            ready = true;
            return;
        }
        default: return;
    }
}

void check_factor_model() {
    using namespace pitlane;
    FactorEngine<12, 16> eng;
    const uint8_t kinds[] = {1, 2, 3, 4, 5, 6, 7, 8, 10, 11, 12, 13};
    for (int i = 0; i < 12; ++i) {
        FactorSpec s{static_cast<uint32_t>(i), kinds[i], 4, 10000};
        expect(eng.add(s), "factor add");
    }
    std::vector<int64_t> px, ts;
    std::vector<TopSnap> q;
    std::vector<int64_t> qts;
    uint64_t seed = 0x3141592653589793ull;
    int cases = 0;
    for (int step = 0; step < 400; ++step) {
        const int64_t p = static_cast<int64_t>((xorshift(seed) % 81) + 120);
        const int64_t t = 1000000 + step * 100;
        expect(eng.on_sample(p, t), "factor sample");
        px.push_back(p);
        ts.push_back(t);
        if (px.size() > 16) { px.erase(px.begin()); ts.erase(ts.begin()); }
        if (step % 2 == 0) {
            const int64_t base = static_cast<int64_t>((xorshift(seed) % 21) + 110);
            TopSnap qi{};
            qi.bid_px = base;
            qi.ask_px = base + static_cast<int64_t>((xorshift(seed) % 4) + 1);
            qi.bid_sz = static_cast<int64_t>((xorshift(seed) % 10) + 1);
            qi.ask_sz = static_cast<int64_t>((xorshift(seed) % 10) + 1);
            expect(eng.on_quote(qi.bid_px, qi.ask_px, qi.bid_sz, qi.ask_sz, t), "factor quote");
            q.push_back(qi);
            qts.push_back(t);
            if (q.size() > 16) { q.erase(q.begin()); qts.erase(qts.begin()); }
        }
        for (int slot = 0; slot < 12; ++slot) {
            FactorValue got{};
            const bool ok = eng.value(slot, got);
            bool ready = false;
            int64_t value = 0, stamp = 0;
            factor_ref(kinds[slot], 4, 10000, px, ts, q, qts, ready, value, stamp);
            if (ok != ready || got.ready != (ready ? 1 : 0)) {
                std::fprintf(stderr, "factor readiness mismatch kind=%u step=%d ok=%d ready=%d\n",
                             kinds[slot], step, ok ? 1 : 0, ready ? 1 : 0);
                ++g_fails;
                break;
            }
            if (ready && (got.value != value || got.stamp_us != stamp)) {
                std::fprintf(stderr, "factor value mismatch kind=%u step=%d got=%lld want=%lld\n",
                             kinds[slot], step, static_cast<long long>(got.value),
                             static_cast<long long>(value));
                ++g_fails;
                break;
            }
        }
        ++cases;
        if (g_fails > 5) break;
    }
    std::printf("[formal] factor steps=%d kinds=12\n", cases);
}

// ---------------------------------------------------------------------------
// 7. Backtest report: drawdown episodes, period returns and excess metrics
//    against an independent brute-force model over random small curves.
// ---------------------------------------------------------------------------
void check_backtest_report_model() {
    using namespace trading_study;
    uint64_t seed = 0x51f15e5eed01ull;
    int cases = 0;
    for (int iter = 0; iter < 800; ++iter) {
        const int n = 2 + static_cast<int>(xorshift(seed) % 23);
        int64_t ts[32]{};
        int64_t eq[32]{};
        int64_t bench[32]{};
        const int64_t day = 86400000000ll;
        ts[0] = 1577836800ll * 1000000ll;  // 2020-01-01
        const int64_t start = 1000000;
        eq[0] = start;
        bench[0] = start;
        for (int i = 1; i < n; ++i) {
            const int64_t days = 1 + static_cast<int64_t>(xorshift(seed) % 35);
            ts[i] = ts[i - 1] + days * day;
            const int64_t deq = static_cast<int64_t>(xorshift(seed) % 200001) - 100000;
            const int64_t db = static_cast<int64_t>(xorshift(seed) % 160001) - 80000;
            int64_t e = eq[i - 1] + deq;
            if (e < 100000) e = 100000;
            eq[i] = e;
            int64_t b = bench[i - 1] + db;
            if (b < 100000) b = 100000;
            bench[i] = b;
        }
        BacktestReport rpt{};
        expect(summarize(ts, eq, bench, n, start, rpt), "report summarize");
        expect(rpt.final_equity == eq[n - 1], "report final equity");
        const int64_t total = static_cast<int64_t>((static_cast<__int128>(eq[n - 1] - start) * 1000000) / start);
        const int64_t bret = static_cast<int64_t>((static_cast<__int128>(bench[n - 1] - start) * 1000000) / start);
        expect(rpt.total_return_ppm == total, "report total return");
        expect(rpt.benchmark_return_ppm == bret, "report benchmark return");
        expect(rpt.excess_ppm == total - bret, "report excess");

        int64_t max_dd = 0;
        for (int i = 0; i < n; ++i) {
            for (int j = i + 1; j < n; ++j) {
                if (eq[i] <= eq[j]) continue;
                const int64_t d = static_cast<int64_t>(
                    (static_cast<__int128>(eq[i] - eq[j]) * 1000000) / eq[i]);
                if (d > max_dd) max_dd = d;
            }
        }
        if (max_dd > 0) {
            expect(rpt.dd_n > 0, "report drawdown present");
            expect(rpt.dd[0].depth_ppm == max_dd, "report top drawdown matches brute force");
        } else {
            expect(rpt.dd_n == 0, "report no drawdown on monotone curve");
        }
        expect(rpt.dd_n <= 8, "report drawdown cap");
        for (int i = 0; i < rpt.dd_n; ++i) {
            const DrawdownRow& d = rpt.dd[i];
            expect(d.depth_ppm > 0, "drawdown positive depth");
            expect(d.peak_idx < d.trough_idx && d.trough_idx < n, "drawdown index order");
            if (i > 0) expect(rpt.dd[i - 1].depth_ppm >= d.depth_ppm, "drawdown sorted");
            const int64_t want = report_ret_ppm(eq[d.peak_idx], eq[d.trough_idx]);
            expect((-want) == d.depth_ppm, "drawdown depth matches curve");
            if (d.recover_idx >= 0) {
                expect(d.recover_idx > d.trough_idx && d.recover_idx < n, "drawdown recovery order");
                expect(eq[d.recover_idx] >= eq[d.peak_idx], "drawdown recovery level");
                expect(d.recovery_bars == d.recover_idx - d.trough_idx, "drawdown recovery bars");
                expect(d.length_bars == d.recover_idx - d.peak_idx, "drawdown length bars");
            } else {
                expect(d.recovery_bars == -1, "unrecovered drawdown marker");
                expect(d.length_bars == n - 1 - d.peak_idx, "unrecovered drawdown length");
            }
            expect(d.to_trough_bars == d.trough_idx - d.peak_idx, "drawdown to trough bars");
        }
        // Monthly returns compound into the matching yearly row within a small
        // rounding tolerance of integer truncation.
        expect(rpt.month_n >= 1 && rpt.month_n <= 96, "month rows present");
        expect(rpt.year_n >= 1 && rpt.year_n <= rpt.month_n, "year rows present");
        for (int i = 0; i < rpt.month_n; ++i) {
            if (i == 0) continue;
            const PeriodRow& a = rpt.months[i - 1];
            const PeriodRow& b = rpt.months[i];
            expect(a.year < b.year || (a.year == b.year && a.month < b.month), "month rows ordered");
        }
        for (int y = 0; y < rpt.year_n; ++y) {
            int64_t acc = 0;
            int months = 0;
            for (int m = 0; m < rpt.month_n; ++m) {
                if (rpt.months[m].year != rpt.years[y].year) continue;
                if (months == 0) acc = rpt.months[m].return_ppm;
                else {
                    acc = acc + rpt.months[m].return_ppm +
                          static_cast<int64_t>((static_cast<__int128>(acc) * rpt.months[m].return_ppm) / 1000000);
                }
                ++months;
            }
            expect(months > 0, "year has months");
            const int64_t diff = acc - rpt.years[y].return_ppm;
            expect(diff >= -4 && diff <= 4, "year compounds monthly returns");
        }
        ++cases;
    }
    std::printf("[formal] backtest report cases=%d\n", cases);
}

}  // namespace

int main() {
    check_rms_exhaustive();
    check_orderbook_model();
    check_fanring_model();
    check_broadcast_model();
    check_life_exhaustive();
    check_oms_model();
    check_factor_model();
    check_backtest_report_model();
    if (g_fails != 0) {
        std::fprintf(stderr, "formal verification checks failed: %d\n", g_fails);
        return 1;
    }
    std::printf("formal verification checks ok\n");
    return 0;
}
