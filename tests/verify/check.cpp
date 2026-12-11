// Property and model verification for startup capacities and the matching
// kernel. Each check compares the optimized component with an independent
// reference model over deterministic randomized streams; configuration
// normalisation is verified for range, power-of-two shape and idempotence.

#include "pitlane/book/kernel_lane.hpp"
#include "pitlane/book/orderbook.hpp"
#include "pitlane/book/venue.hpp"
#include "pitlane/book/venue_book.hpp"
#include "pitlane/clear/follow_report.hpp"
#include "pitlane/clear/report_pack.hpp"
#include "pitlane/desk/config.hpp"
#include "pitlane/desk/region.hpp"
#include "pitlane/match/kernel.hpp"
#include "pitlane/ops/breaker.hpp"
#include "pitlane/ops/data_quality.hpp"
#include "pitlane/study/backtest.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>

namespace {

int g_fails = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++g_fails;
    }
}

struct Rng {
    uint64_t s{0x9e3779b97f4a7c15ull};
    uint64_t next() noexcept {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return s;
    }
    int below(int n) noexcept { return n > 0 ? static_cast<int>(next() % static_cast<uint64_t>(n)) : 0; }
};

void check_layout_and_defaults() {
    static_assert(pitlane::kDeskVersion == 22, "desk layout 22");
    static_assert(pitlane::kMaxStrategySeats == 64, "physical seat maximum");
    static_assert(pitlane::kDefaultStrategySeats == 8, "default strategy seats");
    static_assert(alignof(pitlane::Desk) == 64, "desk cache-line alignment");
    static_assert(sizeof(pitlane::Desk) % 64 == 0, "desk size stays cache-line aligned");
    static_assert(sizeof(pitlane::Intent) == 56, "Intent size");
    static_assert(sizeof(pitlane::Report) == 64, "Report size");
    expect(pitlane::desk_bytes() == sizeof(pitlane::Desk), "desk_bytes matches sizeof");

    pitlane::PitConf def{};
    expect(pitlane::conf_normalize(def, nullptr, 0) == 0, "default config normalises as no-op");
    const pitlane::PaperVenue::Caps pv{};
    const pitlane::PaperVenue::Caps pc = pitlane::conf_paper_caps(def);
    expect(pc.names == pv.names && pc.tickets == pv.tickets && pc.depth == pv.depth && pc.tags == pv.tags,
           "paper caps defaults match component");
    const pitlane::MatchingKernel::Caps mv{};
    const pitlane::MatchingKernel::Caps mc = pitlane::conf_match_caps(def);
    expect(mc.orders == mv.orders && mc.levels == mv.levels && mc.slots == mv.slots && mc.tags == mv.tags &&
               mc.depth == mv.depth,
           "match caps defaults match component");
    expect(def.paper_legs == 8 && def.kernel_lane_slots == 32 && def.venue_hub_ticks == 1024 &&
               def.venue_hub_orders == 1024 && def.venue_hub_levels == 256 && def.venue_hub_depth == 32,
           "hub/router/lane config defaults");
}

struct CapField {
    const char* name;
    uint32_t pitlane::PitConf::*field;
    uint32_t lo;
    uint32_t hi;
    bool pow2;
};

void check_config_normalization() {
    const CapField fields[] = {
        {"strategy_seats", &pitlane::PitConf::strategy_seats, 0, pitlane::kMaxStrategySeats, false},
        {"paper_names", &pitlane::PitConf::paper_names, 1, pitlane::PaperVenue::kNames, false},
        {"paper_tickets", &pitlane::PitConf::paper_tickets, 1, pitlane::PaperVenue::kTickets, false},
        {"paper_depth", &pitlane::PitConf::paper_depth, 1, static_cast<uint32_t>(pitlane::PaperVenue::kDepth),
         false},
        {"paper_tags", &pitlane::PitConf::paper_tags, 64, pitlane::PaperVenue::kTagMap, true},
        {"match_orders", &pitlane::PitConf::match_orders, 16, static_cast<uint32_t>(pitlane::MatchingKernel::kOrders),
         false},
        {"match_levels", &pitlane::PitConf::match_levels, 8, static_cast<uint32_t>(pitlane::MatchingKernel::kLevels),
         false},
        {"match_slots", &pitlane::PitConf::match_slots, 64, static_cast<uint32_t>(pitlane::MatchingKernel::kSlots),
         true},
        {"match_tags", &pitlane::PitConf::match_tags, 64,
         static_cast<uint32_t>(pitlane::MatchingKernel::kTagSlots), true},
        {"match_depth", &pitlane::PitConf::match_depth, 1,
         static_cast<uint32_t>(pitlane::MatchingKernel::kDepthCap), false},
        {"signal_producer_slots", &pitlane::PitConf::signal_producer_slots, 1, 64, false},
        {"mbo_slots", &pitlane::PitConf::mbo_slots, 1, 64, false},
        {"venue_hub_venues", &pitlane::PitConf::venue_hub_venues, 1, 4, false},
        {"venue_hub_ticks", &pitlane::PitConf::venue_hub_ticks, 64, 1024, true},
        {"venue_hub_orders", &pitlane::PitConf::venue_hub_orders, 16, 1024, false},
        {"venue_hub_levels", &pitlane::PitConf::venue_hub_levels, 8, 256, false},
        {"venue_hub_depth", &pitlane::PitConf::venue_hub_depth, 1, 32, false},
        {"paper_legs", &pitlane::PitConf::paper_legs, 1, 16, false},
        {"kernel_lane_slots", &pitlane::PitConf::kernel_lane_slots, 1, 64, false},
    };
    const uint32_t samples[] = {0,   1,   2,    3,    15,   16,   17,   63,   64,   65,   100,
                                127, 128, 129,  255,  256,  257,  511,  512,  513,  1023, 1024,
                                1025, 2047, 2048, 2049, 4095, 4096, 8191, 8192, 99999};
    char hints[1024];
    for (const CapField& f : fields) {
        for (uint32_t v : samples) {
            pitlane::PitConf c{};
            c.*f.field = v;
            const int n = pitlane::conf_normalize(c, hints, sizeof hints);
            const uint32_t got = c.*f.field;
            expect(got >= f.lo && got <= f.hi, f.name);
            if (f.pow2) expect((got & (got - 1u)) == 0u, f.name);
            const bool in_range = v >= f.lo && v <= f.hi;
            const bool shape = !f.pow2 || (v & (v - 1u)) == 0u;
            if (in_range && shape) {
                expect(got == v && n == 0, f.name);
            } else {
                expect(n > 0, f.name);
            }
            const int n2 = pitlane::conf_normalize(c, hints, sizeof hints);
            expect(c.*f.field == got && n2 == 0, f.name);
        }
    }
}

void check_component_caps() {
    const uint32_t vals[] = {0, 1, 2, 3, 63, 64, 65, 100, 255, 256, 257, 511, 512, 1023, 1024, 1025, 2047, 2048, 2049};
    pitlane::VenueCfg cfg{};
    for (uint32_t v : vals) {
        pitlane::PaperVenue::Caps caps{};
        caps.names = v;
        caps.tickets = v;
        caps.depth = v;
        caps.tags = v;
        pitlane::PaperVenue* venue = new pitlane::PaperVenue(cfg, caps);
        const pitlane::PaperVenue::Caps got = venue->caps();
        expect(got.names >= 1 && got.names <= pitlane::PaperVenue::kNames, "paper names clamp");
        expect(got.tickets >= 1 && got.tickets <= pitlane::PaperVenue::kTickets, "paper tickets clamp");
        expect(got.depth >= 1 && got.depth <= static_cast<uint32_t>(pitlane::PaperVenue::kDepth),
               "paper depth clamp");
        expect(got.tags >= 64 && got.tags <= pitlane::PaperVenue::kTagMap && (got.tags & (got.tags - 1u)) == 0u,
               "paper tags clamp");
        delete venue;
    }

    for (uint32_t v : vals) {
        pitlane::MatchingKernel::Caps caps{};
        caps.orders = static_cast<int>(v);
        caps.levels = static_cast<int>(v);
        caps.slots = static_cast<int>(v);
        caps.tags = static_cast<int>(v);
        caps.depth = static_cast<int>(v);
        pitlane::MatchingKernel k(caps);
        const pitlane::MatchingKernel::Caps got = k.caps();
        expect(got.orders >= 1 && got.orders <= pitlane::MatchingKernel::kOrders, "match orders clamp");
        expect(got.levels >= 1 && got.levels <= pitlane::MatchingKernel::kLevels, "match levels clamp");
        expect(got.slots >= 64 && got.slots <= pitlane::MatchingKernel::kSlots && got.slots % 64 == 0,
               "match slots clamp");
        expect(got.tags >= 64 && got.tags <= pitlane::MatchingKernel::kTagSlots && (got.tags & (got.tags - 1)) == 0,
               "match tags clamp");
        expect(got.depth >= 1 && got.depth <= pitlane::MatchingKernel::kDepthCap, "match depth clamp");
    }
}

struct RefKernel {
    struct Ord {
        uint64_t tag{0};
        uint64_t seq{0};
        uint32_t acct{0};
        int64_t px{0};
        int64_t qty{0};
        int64_t ahead{0};
        uint8_t side{0};
        uint8_t style{0};
        bool live{false};
    };
    struct Fill {
        uint64_t taker{0};
        uint64_t maker{0};
        int64_t px{0};
        int64_t qty{0};
        uint8_t taker_side{0};
    };
    struct Result {
        pitlane::MkAck ack{};
        std::vector<Fill> fills;
    };

    int cap_orders{32};
    int cap_levels{8};
    int64_t lo{50};
    int64_t hi{177};
    bool block_self{true};
    std::vector<Ord> ord;
    uint64_t seq{0};
    uint64_t submits{0};
    uint64_t rests{0};
    uint64_t fills{0};
    uint64_t cancels{0};
    uint64_t amends{0};
    uint64_t rejects{0};
    uint64_t print_fills{0};
    int64_t matched_qty{0};

    int find_live(uint64_t tag) const noexcept {
        if (tag == 0) return -1;
        for (std::size_t i = 0; i < ord.size(); ++i)
            if (ord[i].live && ord[i].tag == tag) return static_cast<int>(i);
        return -1;
    }
    int live_count() const noexcept {
        int n = 0;
        for (const Ord& o : ord) n += o.live ? 1 : 0;
        return n;
    }
    int64_t level_qty(uint8_t side, int64_t px) const noexcept {
        int64_t sum = 0;
        for (const Ord& o : ord)
            if (o.live && o.side == side && o.px == px) sum += o.qty;
        return sum;
    }
    int level_count(uint8_t side) const noexcept {
        int64_t seen[64]{};
        int n = 0;
        for (const Ord& o : ord) {
            if (!o.live || o.side != side) continue;
            bool found = false;
            for (int i = 0; i < n; ++i)
                if (seen[i] == o.px) found = true;
            if (!found && n < 64) seen[n++] = o.px;
        }
        return n;
    }
    int64_t best_px(uint8_t side) const noexcept {
        int64_t best = 0;
        for (const Ord& o : ord) {
            if (!o.live || o.side != side) continue;
            if (best == 0 || (side == 1 ? o.px > best : o.px < best)) best = o.px;
        }
        return best;
    }
    bool crosses(uint8_t side, int64_t px) const noexcept {
        const uint8_t opp = static_cast<uint8_t>(side == 1 ? 2 : 1);
        const int64_t bp = best_px(opp);
        if (bp == 0) return false;
        return side == 1 ? px >= bp : px <= bp;
    }
    uint8_t check(const pitlane::MkIn& in) const noexcept {
        if (in.tag == 0 || in.qty <= 0) return pitlane::kMkWhyQty;
        if (in.side != 1 && in.side != 2) return pitlane::kMkWhySide;
        if (in.style < 1 || in.style > 7) return pitlane::kMkWhyPrice;
        if (in.px <= 0) {
            if (in.style != 3 && in.style != 5) return pitlane::kMkWhyPrice;
            return pitlane::kMkOk;
        }
        return pitlane::kMkOk;
    }
    void match(const pitlane::MkIn& in, int64_t& left, std::vector<Fill>& out) {
        const uint8_t opp = static_cast<uint8_t>(in.side == 1 ? 2 : 1);
        while (left > 0) {
            const int64_t lpx = best_px(opp);
            if (lpx == 0) break;
            if (in.px > 0 && (in.side == 1 ? lpx > in.px : lpx < in.px)) break;
            bool took = false;
            for (Ord& o : ord) {
                if (left <= 0) break;
                if (!o.live || o.side != opp || o.px != lpx) continue;
                if (block_self && o.acct == in.acct) continue;
                const int64_t take = o.qty < left ? o.qty : left;
                out.push_back(Fill{in.tag, o.tag, o.px, take, in.side});
                o.qty -= take;
                left -= take;
                took = true;
                ++fills;
                matched_qty += take;
                if (o.qty <= 0) o.live = false;
            }
            if (left <= 0) break;
            if (!took) break;
            if (level_qty(opp, lpx) > 0) break;
        }
    }
    Result submit(const pitlane::MkIn& in) {
        ++submits;
        Result r{};
        r.ack.tag = in.tag;
        r.ack.phase = pitlane::kMkContinuous;
        const uint8_t why = check(in);
        if (why != pitlane::kMkOk) {
            r.ack.why = why;
            ++rejects;
            return r;
        }
        if (find_live(in.tag) >= 0) {
            r.ack.why = pitlane::kMkWhyDup;
            ++rejects;
            return r;
        }
        if (in.style == 2 && crosses(in.side, in.px)) {
            r.ack.why = pitlane::kMkWhyPrice;
            ++rejects;
            return r;
        }
        int64_t left = in.qty;
        match(in, left, r.fills);
        if (left > 0 && in.px > 0 && (in.style == 1 || in.style == 2 || in.style == 7)) {
            if (live_count() >= cap_orders) {
                r.ack.why = pitlane::kMkWhyFull;
                ++rejects;
                r.ack.left = left;
                r.ack.px = in.px;
                return r;
            }
            if (in.px < lo || in.px > hi) {
                r.ack.why = pitlane::kMkWhyPrice;
                ++rejects;
                r.ack.left = left;
                r.ack.px = in.px;
                return r;
            }
            const int64_t ahead = level_qty(in.side, in.px);
            if (ahead == 0 && level_count(in.side) >= cap_levels) {
                r.ack.why = pitlane::kMkWhyFull;
                ++rejects;
                r.ack.left = left;
                r.ack.px = in.px;
                return r;
            }
            Ord o{};
            o.tag = in.tag;
            o.seq = ++seq;
            o.acct = in.acct;
            o.px = in.px;
            o.qty = left;
            o.ahead = ahead;
            o.side = in.side;
            o.style = in.style;
            o.live = true;
            ord.push_back(o);
            ++rests;
            r.ack.queue_ahead = ahead;
        }
        r.ack.px = in.px;
        r.ack.left = left;
        return r;
    }
    bool cancel(uint64_t tag, int64_t* leaves) {
        const int i = find_live(tag);
        if (i < 0) return false;
        if (leaves) *leaves = ord[static_cast<std::size_t>(i)].qty;
        ord[static_cast<std::size_t>(i)].live = false;
        ++cancels;
        return true;
    }
    Result amend(const pitlane::MkIn& in) {
        ++amends;
        Result r{};
        r.ack.tag = in.tag;
        r.ack.phase = pitlane::kMkContinuous;
        const int old_i = find_live(in.tag);
        if (old_i < 0) {
            r.ack.why = pitlane::kMkWhyMissing;
            ++rejects;
            return r;
        }
        const uint8_t why = check(in);
        if (why != pitlane::kMkOk) {
            r.ack.why = why;
            ++rejects;
            return r;
        }
        if (in.style == 2 && crosses(in.side, in.px)) {
            r.ack.why = pitlane::kMkWhyPrice;
            ++rejects;
            return r;
        }
        if (in.px > 0) {
            if (in.px < lo || in.px > hi) {
                r.ack.why = pitlane::kMkWhyPrice;
                ++rejects;
                return r;
            }
            const Ord& old = ord[static_cast<std::size_t>(old_i)];
            if (level_qty(in.side, in.px) == 0 && level_count(in.side) >= cap_levels) {
                bool frees = false;
                if (old.side == in.side) {
                    int old_count = 0;
                    for (const Ord& o : ord)
                        if (o.live && o.side == old.side && o.px == old.px) ++old_count;
                    frees = old.px != in.px && old_count == 1;
                }
                if (!frees) {
                    r.ack.why = pitlane::kMkWhyFull;
                    ++rejects;
                    return r;
                }
            }
        }
        int64_t old_left = 0;
        (void)cancel(in.tag, &old_left);
        return submit(in);
    }
    int on_print(int64_t px, int64_t qty, uint8_t aggressor, std::vector<Fill>& out) {
        if (px <= 0 || qty <= 0 || (aggressor != 1 && aggressor != 2)) return 0;
        const uint8_t side = static_cast<uint8_t>(aggressor == 2 ? 1 : 2);
        int64_t left = qty;
        int n = 0;
        for (Ord& o : ord) {
            if (left <= 0) break;
            if (!o.live || o.side != side || o.px != px) continue;
            if (o.ahead > 0) {
                const int64_t eat = o.ahead < left ? o.ahead : left;
                o.ahead -= eat;
                left -= eat;
                if (left == 0) break;
            }
            const int64_t take = o.qty < left ? o.qty : left;
            if (take > 0) {
                out.push_back(Fill{0, o.tag, px, take, aggressor});
                o.qty -= take;
                left -= take;
                ++print_fills;
                matched_qty += take;
                ++n;
                if (o.qty <= 0) o.live = false;
            }
        }
        return n;
    }
};

bool same_book(const pitlane::MatchingKernel& k, const RefKernel& r, const char* what) {
    int64_t kb = 0;
    int64_t ka = 0;
    (void)k.best(&kb, &ka);
    const int64_t rb = r.best_px(1);
    const int64_t ra = r.best_px(2);
    const bool ok = kb == rb && ka == ra && k.resting() == r.live_count() && k.levels(1) == r.level_count(1) &&
                    k.levels(2) == r.level_count(2);
    if (!ok) {
        expect(false, what);
        return false;
    }
    for (const auto& o : r.ord) {
        if (!o.live) continue;
        if (!k.has(o.tag) || k.leaves(o.tag) != o.qty || k.queue_ahead(o.tag) != o.ahead) {
            expect(false, what);
            return false;
        }
    }
    for (uint8_t side = 1; side <= 2; ++side) {
        pitlane::MkLevelView kv[8]{};
        const int kn = k.depth(side, kv, 8);
        int64_t px[64]{};
        int64_t qty[64]{};
        int32_t cnt[64]{};
        int mn = 0;
        for (const auto& o : r.ord) {
            if (!o.live || o.side != side) continue;
            int at = -1;
            for (int i = 0; i < mn; ++i)
                if (px[i] == o.px) at = i;
            if (at < 0) {
                at = mn++;
                px[at] = o.px;
            }
            qty[at] += o.qty;
            ++cnt[at];
        }
        for (int i = 0; i < mn; ++i)
            for (int j = i + 1; j < mn; ++j) {
                const bool swap = side == 1 ? px[j] > px[i] : px[j] < px[i];
                if (swap) {
                    std::swap(px[i], px[j]);
                    std::swap(qty[i], qty[j]);
                    std::swap(cnt[i], cnt[j]);
                }
            }
        const int want = mn < k.caps().depth ? mn : k.caps().depth;
        if (kn != want) {
            expect(false, what);
            return false;
        }
        for (int i = 0; i < kn; ++i) {
            if (kv[i].px != px[i] || kv[i].qty != qty[i] || kv[i].orders != cnt[i]) {
                expect(false, what);
                return false;
            }
        }
    }
    const pitlane::MkStats& s = k.stats();
    if (s.submits != r.submits || s.rests != r.rests || s.fills != r.fills || s.cancels != r.cancels ||
        s.amends != r.amends || s.rejects != r.rejects || s.print_fills != r.print_fills ||
        s.matched_qty != r.matched_qty) {
        expect(false, what);
        return false;
    }
    return true;
}

void compare_result(const pitlane::MkAck& kack, const pitlane::MkFill* kfills, int kn, const RefKernel::Result& res,
                    const char* what) {
    expect(kack.tag == res.ack.tag && kack.why == res.ack.why && kack.phase == res.ack.phase &&
               kack.px == res.ack.px && kack.left == res.ack.left && kack.queue_ahead == res.ack.queue_ahead,
           what);
    expect(kn == static_cast<int>(res.fills.size()), what);
    if (kn != static_cast<int>(res.fills.size())) return;
    for (int i = 0; i < kn; ++i) {
        const auto& f = res.fills[static_cast<std::size_t>(i)];
        expect(kfills[i].taker == f.taker && kfills[i].maker == f.maker && kfills[i].px == f.px &&
                   kfills[i].qty == f.qty && kfills[i].taker_side == f.taker_side,
               what);
    }
}

void check_kernel_model() {
    static pitlane::MatchingKernel k(pitlane::MatchingKernel::Caps{32, 8, 128, 128, 4});
    expect(k.set_tick(1) && k.set_window(50, 177), "kernel model window");
    k.set_phase(pitlane::kMkContinuous);
    k.set_self_trade_block(true);
    RefKernel ref;
    Rng rng;
    uint64_t next_tag = 1;
    pitlane::MkFill kfills[64]{};
    pitlane::MkAck kack{};

    for (int step = 0; step < 3000; ++step) {
        const int op = rng.below(100);
        if (op < 55) {
            pitlane::MkIn in{};
            const int live = ref.live_count();
            if (live > 0 && rng.below(40) == 0) {
                const int pick = rng.below(live);
                int at = 0;
                for (const auto& o : ref.ord) {
                    if (!o.live) continue;
                    if (at++ == pick) {
                        in.tag = o.tag;
                        break;
                    }
                }
            } else {
                in.tag = next_tag++;
            }
            static const uint8_t kStyles[] = {1, 1, 1, 2, 2, 3, 7};
            in.style = kStyles[rng.below(7)];
            in.side = static_cast<uint8_t>(rng.below(2) == 0 ? 1 : 2);
            const int px_pick = rng.below(100);
            in.px = px_pick < 2 ? 30 : (px_pick < 4 ? 300 : 90 + rng.below(16));
            in.qty = 1 + rng.below(5);
            in.acct = static_cast<uint32_t>(1 + rng.below(2));
            in.ts_us = step;
            const RefKernel::Result res = ref.submit(in);
            const int n = k.submit(in, kfills, 64, kack);
            compare_result(kack, kfills, n, res, "kernel submit");
        } else if (op < 68) {
            const int live = ref.live_count();
            uint64_t tag = next_tag + 1000;
            if (live > 0 && rng.below(10) != 0) {
                const int pick = rng.below(live);
                int at = 0;
                for (const auto& o : ref.ord) {
                    if (!o.live) continue;
                    if (at++ == pick) {
                        tag = o.tag;
                        break;
                    }
                }
            }
            int64_t kleaves = -1;
            const bool kb = k.cancel(tag, &kleaves);
            int64_t rleaves = -1;
            const bool rb = ref.cancel(tag, &rleaves);
            expect(kb == rb, "kernel cancel result");
            if (kb && rb) expect(kleaves == rleaves, "kernel cancel leaves");
        } else if (op < 80) {
            const int live = ref.live_count();
            uint64_t tag = next_tag + 2000;
            if (live > 0) {
                const int pick = rng.below(live);
                int at = 0;
                uint8_t side = 1;
                for (const auto& o : ref.ord) {
                    if (!o.live) continue;
                    if (at++ == pick) {
                        tag = o.tag;
                        side = o.side;
                        break;
                    }
                }
                pitlane::MkIn in{};
                in.tag = tag;
                in.side = side;
                in.style = static_cast<uint8_t>(rng.below(3) == 0 ? 2 : 1);
                in.px = 90 + rng.below(16);
                in.qty = 1 + rng.below(5);
                in.acct = static_cast<uint32_t>(1 + rng.below(2));
                in.ts_us = step;
                const RefKernel::Result res = ref.amend(in);
                const int n = k.amend(in, kfills, 64, kack);
                compare_result(kack, kfills, n, res, "kernel amend");
            }
        } else if (op < 93) {
            const uint8_t aggressor = static_cast<uint8_t>(1 + rng.below(2));
            const int64_t px = 90 + rng.below(16);
            const int64_t qty = 1 + rng.below(12);
            std::vector<RefKernel::Fill> rf;
            const RefKernel::Fill* dummy = nullptr;
            (void)dummy;
            kfills[0] = pitlane::MkFill{};
            const int rn = ref.on_print(px, qty, aggressor, rf);
            pitlane::MkFill pf[64]{};
            const int kn = k.on_print(px, qty, aggressor, pf, 64);
            expect(rn == kn, "kernel on_print count");
            if (rn == kn) {
                for (int i = 0; i < kn; ++i) {
                    expect(pf[i].taker == rf[static_cast<std::size_t>(i)].taker &&
                               pf[i].maker == rf[static_cast<std::size_t>(i)].maker &&
                               pf[i].px == rf[static_cast<std::size_t>(i)].px &&
                               pf[i].qty == rf[static_cast<std::size_t>(i)].qty &&
                               pf[i].taker_side == rf[static_cast<std::size_t>(i)].taker_side,
                           "kernel on_print fill");
                }
            }
        } else {
            pitlane::MkIn in{};
            in.tag = next_tag++;
            in.side = static_cast<uint8_t>(rng.below(2) == 0 ? 1 : 2);
            in.style = 1;
            in.px = 90 + rng.below(16);
            in.qty = 1 + rng.below(5);
            in.acct = static_cast<uint32_t>(1 + rng.below(2));
            in.ts_us = step;
            const RefKernel::Result res = ref.submit(in);
            const int n = k.submit(in, kfills, 64, kack);
            compare_result(kack, kfills, n, res, "kernel submit tail");
        }
        if (step % 25 == 0) (void)same_book(k, ref, "kernel model state");
    }
    (void)same_book(k, ref, "kernel model final");
}

void check_kernel_auction_model() {
    static pitlane::MatchingKernel k(pitlane::MatchingKernel::Caps{32, 8, 128, 128, 4});
    Rng rng;
    struct AOrd {
        uint64_t tag{0};
        int seq{0};
        int64_t px{0};
        int64_t qty{0};
        uint8_t side{0};
        bool live{false};
    };
    for (int round = 0; round < 160; ++round) {
        k.reset();
        k.set_tick(1);
        k.set_window(50, 177);
        k.set_self_trade_block(false);
        k.set_phase(pitlane::kMkCall);
        std::vector<AOrd> ref;
        const int n = 2 + rng.below(12);
        for (int i = 0; i < n; ++i) {
            pitlane::MkIn in{};
            in.tag = static_cast<uint64_t>(i + 1);
            in.side = static_cast<uint8_t>(1 + rng.below(2));
            in.style = 1;
            in.px = 90 + rng.below(7);
            in.qty = 1 + rng.below(5);
            in.acct = static_cast<uint32_t>(1 + rng.below(3));
            in.ts_us = i;
            pitlane::MkFill fills[8]{};
            pitlane::MkAck ack{};
            const int got = k.submit(in, fills, 8, ack);
            expect(got == 0 && ack.why == pitlane::kMkOk && ack.left == in.qty, "auction rest");
            ref.push_back(AOrd{in.tag, i + 1, in.px, in.qty, in.side, true});
        }
        const int tie_higher = round % 2;
        const int64_t ref_px = 90 + rng.below(7);
        int64_t best_vol = 0;
        int64_t best_px = 0;
        int64_t best_dist = INT64_MAX;
        for (const AOrd& c : ref) {
            const int64_t p = c.px;
            int64_t bvol = 0;
            int64_t svol = 0;
            for (const AOrd& o : ref) {
                if (!o.live) continue;
                if (o.side == 1 && o.px >= p) bvol += o.qty;
                if (o.side == 2 && o.px <= p) svol += o.qty;
            }
            const int64_t vol = bvol < svol ? bvol : svol;
            const int64_t dist = p > ref_px ? p - ref_px : ref_px - p;
            bool better = vol > best_vol;
            if (vol == best_vol && vol > 0) {
                if (tie_higher)
                    better = p > best_px;
                else
                    better = dist < best_dist || (dist == best_dist && p > best_px);
            }
            if (better) {
                best_vol = vol;
                best_px = p;
                best_dist = dist;
            }
        }
        std::vector<RefKernel::Fill> want;
        int64_t left = best_vol;
        while (left > 0) {
            int bi = -1;
            int ai = -1;
            for (std::size_t i = 0; i < ref.size(); ++i) {
                if (!ref[i].live) continue;
                if (ref[i].side == 1 &&
                    (bi < 0 || ref[i].px > ref[static_cast<std::size_t>(bi)].px ||
                     (ref[i].px == ref[static_cast<std::size_t>(bi)].px &&
                      ref[i].seq < ref[static_cast<std::size_t>(bi)].seq)))
                    bi = static_cast<int>(i);
                if (ref[i].side == 2 &&
                    (ai < 0 || ref[i].px < ref[static_cast<std::size_t>(ai)].px ||
                     (ref[i].px == ref[static_cast<std::size_t>(ai)].px &&
                      ref[i].seq < ref[static_cast<std::size_t>(ai)].seq)))
                    ai = static_cast<int>(i);
            }
            if (bi < 0 || ai < 0) break;
            AOrd& b = ref[static_cast<std::size_t>(bi)];
            AOrd& a = ref[static_cast<std::size_t>(ai)];
            if (b.px < best_px || a.px > best_px) break;
            const int64_t take = std::min(std::min(b.qty, a.qty), left);
            if (take <= 0) break;
            const bool b_taker = b.seq > a.seq;
            want.push_back(RefKernel::Fill{b_taker ? b.tag : a.tag, b_taker ? a.tag : b.tag, best_px, take,
                                           static_cast<uint8_t>(b_taker ? 1 : 2)});
            b.qty -= take;
            a.qty -= take;
            left -= take;
            if (b.qty <= 0) b.live = false;
            if (a.qty <= 0) a.live = false;
        }
        pitlane::MkFill fills[64]{};
        int64_t px_out = 0;
        int fill_n = 0;
        const int64_t m = k.uncross(ref_px, tie_higher, fills, 64, &px_out, &fill_n);
        expect(m == best_vol, "auction volume");
        expect(px_out == (best_vol > 0 ? best_px : 0), "auction price");
        expect(fill_n == static_cast<int>(want.size()), "auction fill count");
        if (fill_n == static_cast<int>(want.size())) {
            for (int i = 0; i < fill_n; ++i) {
                const auto& f = want[static_cast<std::size_t>(i)];
                expect(fills[i].taker == f.taker && fills[i].maker == f.maker && fills[i].px == f.px &&
                           fills[i].qty == f.qty && fills[i].taker_side == f.taker_side,
                       "auction fill");
            }
        }
        int live = 0;
        for (const AOrd& o : ref)
            if (o.live) ++live;
        expect(k.resting() == live, "auction resting");
        for (const AOrd& o : ref) {
            if (o.live) {
                expect(k.has(o.tag) && k.leaves(o.tag) == o.qty, "auction leaves");
            } else {
                expect(!k.has(o.tag), "auction removed");
            }
        }
    }
}

void check_kernel_lane_caps() {
    auto* lane = new (std::nothrow) pitlane::KernelLane();
    expect(lane != nullptr, "lane allocate");
    if (!lane) return;
    expect(lane->slot_count() == pitlane::KernelLane::kDefaultSlots, "lane default slots");
    expect(lane->set_slots(1) && lane->slot_count() == 1, "lane set slots");
    expect(lane->open(1, 1000) != nullptr, "lane first open");
    expect(lane->open(2, 1000) == nullptr, "lane slot cap");
    expect(!lane->set_slots(2), "lane late set rejected");
    delete lane;
}

// Property models for the clearing/data extensions: compare the optimized
// integer implementation against independent reference accumulators over
// deterministic random streams.
void check_data_quality_model() {
    Rng rng{0xd1b54a32d192ed03ull};
    for (int round = 0; round < 40; ++round) {
        pitlane::DqCleaner cleaner;
        pitlane::DqCfg cfg{};
        cfg.max_jump_ppm = 50000 + rng.below(400000);
        cfg.max_spread_ppm = 50000 + rng.below(400000);
        cfg.gap_us = 1000000 + rng.below(4000000);
        cfg.check_zero_vol = static_cast<uint8_t>(rng.below(2));
        cleaner.reset(cfg);
        int64_t ts = 1000000;
        int64_t last = 100000;
        int total = 0;
        int kept = 0;
        int64_t prev_ts = 0;
        for (int i = 0; i < 64; ++i) {
            ts += static_cast<int64_t>(rng.below(10000000));
            last += static_cast<int64_t>(rng.below(8000)) - 4000;
            if (last < 1000) last = 1000;
            pitlane::DqQuote q{};
            q.ts_us = ts;
            q.bid = last - (rng.below(50) == 0 ? 200 : 0);
            q.ask = last + 100 + (rng.below(40) == 0 ? static_cast<int64_t>(rng.below(200000)) : 0);
            q.last = last;
            q.bid_qty = rng.below(60) == 0 ? -1 : rng.below(100);
            q.ask_qty = rng.below(100);
            q.volume = static_cast<int64_t>(rng.below(50));
            pitlane::DqQuote out{};
            uint32_t why = 0;
            const bool ok = cleaner.push(q, &out, &why);
            ++total;
            if (!ok) {
                expect(why != 0, "dq model dropped has reason");
                continue;
            }
            expect(why == 0, "dq model kept reason zero");
            expect(q.ts_us > prev_ts || kept == 0, "dq model kept monotonic ts");
            expect(q.bid > 0 && q.ask > 0 && q.last > 0 && q.bid <= q.ask, "dq model kept valid book");
            expect(q.bid_qty >= 0 && q.ask_qty >= 0 && q.volume >= 0, "dq model kept valid qty");
            prev_ts = q.ts_us;
            ++kept;
        }
        const pitlane::DqCleanStats st = cleaner.stats();
        expect(st.total == total && st.kept == kept && st.dropped == total - kept, "dq model stats partition");
        int64_t reason_sum = 0;
        for (int r = 0; r < 8; ++r) reason_sum += st.reason[r];
        expect(reason_sum >= st.dropped, "dq model reason coverage");

        // Minute-bar rolling windows match a brute-force reference.
        pitlane::DqBarBuilder<64> bb;
        bb.clear();
        int64_t px_hist[64]{};
        int64_t qty_hist[64]{};
        int64_t min_hist[64]{};
        int nref = 0;
        for (int i = 0; i < 80; ++i) {
            const int64_t min = 2000 + i / 3;
            const int64_t px = 100000 + rng.below(5000);
            const int64_t qty = 1 + rng.below(50);
            const bool ok = bb.push(min * pitlane::kDqMinuteUs + 1000, px, qty);
            expect(ok, "dq model bar push");
            if (nref > 0 && min_hist[nref - 1] == min) {
                qty_hist[nref - 1] += qty;
                px_hist[nref - 1] += px * qty;
            } else {
                min_hist[nref] = min;
                qty_hist[nref] = qty;
                px_hist[nref] = px * qty;
                ++nref;
            }
        }
        pitlane::DqBarCfg bcfg{};
        bcfg.prev_close = 99000;
        bcfg.up_limit = 105000;
        bcfg.down_limit = 95000;
        bb.finalize(bcfg);
        expect(bb.size() == nref, "dq model bar count");
        for (int i = 0; i < bb.size(); ++i) {
            const pitlane::DqBar& b = bb.at(i);
            expect(b.minute == 2000 + i, "dq model contiguous minutes");
            expect(b.volume == qty_hist[i], "dq model bar volume");
            expect(b.vwap == (qty_hist[i] > 0 ? px_hist[i] / qty_hist[i] : b.close), "dq model bar vwap");
            for (int w = 0; w < 4; ++w) {
                const int win = pitlane::kDqRollWindows[w];
                int64_t v = 0;
                int64_t t = 0;
                for (int j = i; j >= 0 && j > i - win; --j) {
                    v += qty_hist[j];
                    t += px_hist[j];
                }
                expect(b.roll_volume[w] == v, "dq model rolling volume");
                expect(b.roll_vwap[w] == (v > 0 ? t / v : b.close), "dq model rolling vwap");
            }
        }
    }
}

void check_follow_report_model() {
    Rng rng{0x94d049bb133111ebull};
    for (int round = 0; round < 30; ++round) {
        const int n = 4 + rng.below(40);
        const int half = n / 2;
        pitlane::FollowBackPoint back[64]{};
        pitlane::FollowLivePoint live[64]{};
        for (int i = 0; i < n; ++i) {
            const int32_t base = i < half ? 20260101 : 20260201;
            const int32_t day = base + (i < half ? i : i - half);
            const int64_t bday = 900000 + rng.below(250000);
            const int64_t lpnl = static_cast<int64_t>(rng.below(80000)) - 35000;
            back[i].day = day;
            back[i].day_ppm = bday;
            live[i].day = day;
            live[i].pnl = lpnl;
            live[i].scale = 1000000;
            live[i].day_ppm = pitlane::follow_day_nav(lpnl, 1000000);
        }
        int64_t bsum = 1000000;
        int64_t lsum = 1000000;
        int64_t bpeak = 1000000;
        int64_t lpeak = 1000000;
        int64_t bmax = 0;
        int64_t lmax = 0;
        for (int i = 0; i < n; ++i) {
            bsum = bsum * back[i].day_ppm / 1000000;
            back[i].sum_ppm = bsum;
            lsum = lsum * live[i].day_ppm / 1000000;
            live[i].sum_ppm = lsum;
            if (bsum > bpeak) bpeak = bsum;
            if (lsum > lpeak) lpeak = lsum;
            const int64_t bdd = bsum < bpeak ? (bpeak - bsum) * 1000000 / bpeak : 0;
            const int64_t ldd = lsum < lpeak ? (lpeak - lsum) * 1000000 / lpeak : 0;
            if (bdd > bmax) bmax = bdd;
            if (ldd > lmax) lmax = ldd;
        }
        pitlane::FollowReport rep{};
        expect(pitlane::follow_report_build(back, n, live, n, rep), "follow model build");
        expect(rep.rows == n, "follow model rows");
        expect(rep.back_return_ppm == bsum - 1000000, "follow model back return");
        expect(rep.live_return_ppm == lsum - 1000000, "follow model live return");
        expect(rep.back_max_dd_ppm == bmax && rep.live_max_dd_ppm == lmax, "follow model drawdowns");
        const pitlane::FollowReportRow& last = rep.row[rep.rows - 1];
        expect(last.back_sum_ppm == bsum && last.live_sum_ppm == lsum, "follow model sums");
        expect(last.sum_diff_ppm == rep.sum_diff_ppm, "follow model diff sum");
        expect(rep.months == 2, "follow model month split");
        for (int i = 0; i < rep.rows; ++i) {
            expect(rep.row[i].diff_ppm == rep.row[i].back_day_ppm - rep.row[i].live_day_ppm,
                   "follow model daily diff");
            expect(rep.row[i].back_dd_ppm <= rep.row[i].back_max_dd_ppm, "follow model dd prefix");
            expect(rep.row[i].live_dd_ppm <= rep.row[i].live_max_dd_ppm, "follow model live dd prefix");
        }
    }
}

void check_clear_final_model() {
    Rng rng{0xbf58476d1ce4e5b9ull};
    const int64_t day_us = 86400000000ll;
    const int64_t base_day = 20442;  // 2025-12-20 UTC
    for (int round = 0; round < 20; ++round) {
        pitlane::ClearingReport rep{};
        const int n = 2 + rng.below(10);
        rep.days = n;
        int64_t accu = 1000000;
        int64_t peak = 0;
        int64_t maxdd = 0;
        int64_t cum_pnl = 0;
        for (int i = 0; i < n; ++i) {
            pitlane::ClrDayStat& d = rep.day[i];
            d = pitlane::ClrDayStat{};
            d.day_seq = static_cast<uint32_t>(i + 1);
            d.settle_us = (base_day + i) * day_us + 3600000000ll;
            d.unit_nav = accu;
            d.cum_nav = accu;
            d.equity = 100000000 + static_cast<int64_t>(rng.below(100000));
            d.pnl = static_cast<int64_t>(rng.below(40000)) - 15000;
            d.realized = d.pnl / 2;
            d.settled = d.pnl - d.realized;
            d.fees = static_cast<int64_t>(rng.below(500));
            cum_pnl += d.pnl;
            if (accu > peak) peak = accu;
            const int64_t dd = peak > 0 && accu < peak ? (peak - accu) * 1000000 / peak : 0;
            if (dd > maxdd) maxdd = dd;
            const int64_t step = static_cast<int64_t>(rng.below(80000)) - 30000;
            const int64_t next = accu + accu * step / 1000000;
            accu = next > 100000 ? next : 100000;
        }
        pitlane::ClearFinalCfg cfg{};
        cfg.warning_nav_ppm = 850000;
        cfg.stop_nav_ppm = 800000;
        pitlane::ClearFinalTable t{};
        expect(pitlane::clear_final_build(rep, cfg, t), "final model build");
        expect(t.rows == n, "final model rows");
        expect(t.last_max_drawdown_ppm == maxdd, "final model max drawdown");
        expect(t.last_cum_pnl == cum_pnl, "final model cum pnl");
        int64_t run_cum = 0;
        for (int i = 0; i < t.rows; ++i) {
            run_cum += rep.day[i].pnl;
            expect(t.row[i].cum_pnl == run_cum, "final model cum pnl row");
            expect(t.row[i].max_drawdown_ppm >= t.row[i].drawdown_ppm, "final model dd bound");
            expect(t.row[i].scale == rep.day[i].equity, "final model scale");
            expect(t.row[i].pnl_close == rep.day[i].pnl, "final model close pnl");
            expect(t.row[i].pnl_settle == rep.day[i].realized + rep.day[i].settled - rep.day[i].fees,
                   "final model settle pnl");
            expect(t.row[i].warning_gap_ppm ==
                       (rep.day[i].unit_nav - cfg.warning_nav_ppm) * 1000000 / cfg.warning_nav_ppm,
                   "final model warning gap");
            expect(t.row[i].ytd_ppm == rep.day[i].unit_nav - 1000000, "final model ytd");
            expect(t.row[i].date >= 20251220 && t.row[i].year == 2025, "final model date");
        }
    }
}

void check_breaker_model() {
    Rng rng{0x94d049bb133111ebull};
    pitlane::StrategyBreaker b;
    int32_t streak = 0;
    int64_t pause_until = 0;
    int64_t trips = 0;
    int64_t now = 0;
    for (int step = 0; step < 20000; ++step) {
        now += static_cast<int64_t>(rng.below(400000));
        const bool rejected = rng.below(10) < 7;
        const bool enabled = rng.below(5) != 0;
        const int32_t limit = 1 + rng.below(4);
        const int64_t pause = static_cast<int64_t>(rng.below(4)) * 500000;
        const bool paused_before = enabled && now < pause_until;
        bool trip_ref = false;
        if (!enabled || !rejected) {
            streak = 0;
        } else if (!paused_before) {
            ++streak;
            if (streak >= limit) {
                streak = 0;
                ++trips;
                pause_until = now + pause;
                trip_ref = true;
            }
        }
        const bool trip_got = b.on_result(rejected, enabled, limit, pause, now);
        expect(trip_got == trip_ref, "breaker model trip");
        expect(b.streak() == streak, "breaker model streak");
        expect(b.pause_until_us() == pause_until, "breaker model pause");
        expect(b.trips() == trips, "breaker model trips");
        expect(b.paused(enabled, now) == (enabled && now < pause_until), "breaker model paused");
        if (rng.below(500) == 0) {
            b.reset();
            streak = 0;
            pause_until = 0;
            trips = 0;
        }
    }
}

// Backtest accounting and risk-metric identities over random tapes.
void check_backtest_metric_model() {
    Rng rng{0xa0761d6478bd642full};
    for (int round = 0; round < 24; ++round) {
        pitlane::Quote tape[96]{};
        int64_t ts = 1700000000000000ll;
        int64_t px = 100000 + rng.below(500);
        for (int i = 0; i < 96; ++i) {
            ts += 100000 + rng.below(200000);
            px += static_cast<int64_t>(rng.below(400)) - 200;
            if (px < 1000) px = 1000;
            pitlane::Quote& q = tape[i];
            q.name = 1;
            q.exch_us = ts;
            q.local_us = ts;
            q.bid_px = px - 2;
            q.ask_px = px + 2;
            q.last_px = px;
            q.bid_qty = 10 + rng.below(50);
            q.ask_qty = 10 + rng.below(50);
            q.last_qty = 1;
            q.phase = 0;
        }
        pitlane::BtCfg cfg{};
        cfg.cash = 1000000 + rng.below(500000);
        cfg.fee_ppm = 2 + rng.below(20);
        cfg.qty = 1 + rng.below(10);
        pitlane::Backtester<1024> bt;
        pitlane::BtMetrics m{};
        expect(bt.run(tape, 96, cfg, m), "bt metric model run");
        pitlane::BtMetrics again{};
        expect(bt.run(tape, 96, cfg, again), "bt metric model rerun");
        expect(again.net_pnl == m.net_pnl && again.final_equity == m.final_equity &&
                   again.sharpe_ppm == m.sharpe_ppm && again.sortino_ppm == m.sortino_ppm &&
                   again.calmar_ppm == m.calmar_ppm && again.benchmark_return_ppm == m.benchmark_return_ppm,
               "bt metric model deterministic");
        expect(m.net_pnl == m.final_equity - cfg.cash, "bt metric net pnl identity");
        expect(m.fees >= 0 && m.max_dd_ppm >= 0 && m.max_dd_ppm <= 1000000, "bt metric bounds");
        expect(m.win_ppm >= 0 && m.win_ppm <= 1000000, "bt metric win bounds");
        expect(m.calmar_ppm == (m.max_dd_ppm > 0 ? m.annual_ppm * 1000000ll / m.max_dd_ppm : 0),
               "bt metric calmar identity");
        int64_t first_mid = 0, last_mid = 0;
        for (int i = 0; i < 96; ++i) {
            const int64_t mid = (tape[i].bid_px + tape[i].ask_px) / 2;
            if (first_mid == 0) first_mid = mid;
            last_mid = mid;
        }
        expect(m.benchmark_return_ppm == (last_mid - first_mid) * 1000000ll / first_mid,
               "bt metric benchmark identity");
        expect(std::llabs(m.sortino_ppm) < 1000000000000ll, "bt metric sortino bounded");
    }
}

}  // namespace

int main() {
    check_layout_and_defaults();
    check_config_normalization();
    check_component_caps();
    check_kernel_model();
    check_kernel_auction_model();
    check_kernel_lane_caps();
    check_data_quality_model();
    check_follow_report_model();
    check_clear_final_model();
    check_breaker_model();
    check_backtest_metric_model();
    if (g_fails) {
        std::fprintf(stderr, "%d verify check(s) failed\n", g_fails);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
