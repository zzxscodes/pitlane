#pragma once

#include "pitlane/book/depth.hpp"
#include "pitlane/desk/codec.hpp"
#include "pitlane/desk/region.hpp"
#include "pitlane/desk/runtime.hpp"
#include "pitlane/match/kernel.hpp"
#include "pitlane/util/hint.hpp"

#include <cstdint>
#include <new>

namespace pitlane {

// Backtest match lane driven by MatchingKernel.
// Quotes seed the top of book as synthetic Day orders; strategy intents are
// submitted to the kernel, and its fills are published as desk reports.
// Paper trading keeps using TradeLane + PaperVenue.
struct KernelLane {
    static constexpr int kDefaultSlots = 32;
    static constexpr int kMaxSlots = 64;
    static constexpr int kSlots = kDefaultSlots;
    static constexpr uint64_t kSynthBit = 0x8000000000000000ull;

    // Startup soft instrument-slot cap, applied before the first open. The
    // slot array keeps its compile-time maximum so the hot path never grows.
    bool set_slots(int slots) noexcept {
        if (used != 0) return false;
        if (slots < 1) slots = 1;
        if (slots > kMaxSlots) slots = kMaxSlots;
        slot_cap = slots;
        return true;
    }
    int slot_count() const noexcept { return slot_cap; }

    struct Slot {
        uint32_t name{0};
        MatchingKernel* k{nullptr};
        int64_t bid_px{0};
        int64_t ask_px{0};
        int64_t synth_px[2][kDepthLevels]{};
        int64_t synth_qty[2][kDepthLevels]{};
        uint64_t synth_tag[2][kDepthLevels]{};
        bool has_depth{false};
        uint8_t phase{static_cast<uint8_t>(MarketPhase::Continuous)};
        uint64_t call_tag[32]{};
        int ncall{0};
    };

    Slot slots[kMaxSlots]{};
    int used{0};
    int slot_cap{kDefaultSlots};
    unsigned intent_reader{kLoopReader};
    unsigned report_mask{0};
    uint64_t intent_cur{0};
    MatchingKernel::Caps caps{};

    KernelLane() = default;
    KernelLane(const KernelLane&) = delete;
    KernelLane& operator=(const KernelLane&) = delete;
    ~KernelLane() {
        for (int i = 0; i < used; ++i) delete slots[i].k;
    }

    static bool is_synth(uint64_t tag) noexcept { return (tag & kSynthBit) != 0; }

    static uint64_t synth_tag(uint32_t name, bool bid, int level) noexcept {
        return kSynthBit | (static_cast<uint64_t>(name) << 8) | (bid ? 0x10ull : 0x20ull) |
               static_cast<uint64_t>(level & 0x0f);
    }

    Slot* find(uint32_t name) noexcept {
        for (int i = 0; i < used; ++i)
            if (slots[i].name == name) return &slots[i];
        return nullptr;
    }

    static int64_t tick_for(int64_t px) noexcept {
        if (px >= 10000000 && px % 100 == 0) return 100;
        if (px >= 1000000 && px % 10 == 0) return 10;
        return 1;
    }

    Slot* open(uint32_t name, int64_t px) noexcept {
        if (Slot* s = find(name)) return s;
        if (used >= slot_cap) return nullptr;
        MatchingKernel* k = new (std::nothrow) MatchingKernel(caps);
        if (!k) return nullptr;
        if (!k->set_tick(tick_for(px))) {
            delete k;
            return nullptr;
        }
        k->set_phase(kMkContinuous);
        Slot& s = slots[used++];
        s.name = name;
        s.k = k;
        return &s;
    }

    void reset_slot(Slot& s, int64_t px) noexcept {
        MatchingKernel& k = *s.k;
        k.reset();
        (void)k.set_tick(tick_for(px));
        k.set_phase(kMkContinuous);
        for (int side = 0; side < 2; ++side)
            for (int level = 0; level < kDepthLevels; ++level) {
                s.synth_px[side][level] = 0;
                s.synth_qty[side][level] = 0;
                s.synth_tag[side][level] = 0;
            }
        s.has_depth = false;
        s.ncall = 0;
    }

    static uint8_t kernel_phase(uint8_t phase) noexcept {
        switch (phase) {
            case static_cast<uint8_t>(MarketPhase::Call): return kMkCall;
            case static_cast<uint8_t>(MarketPhase::Halted): return kMkHalted;
            case static_cast<uint8_t>(MarketPhase::Closed): return kMkClosed;
            default: return kMkContinuous;
        }
    }

    PITLANE_HOT void auction_side(Desk& desk, Slot& s, uint64_t tag, uint64_t contra,
                                  uint8_t side, int64_t px, int64_t qty, int64_t now_us) noexcept {
        if (is_synth(tag)) return;
        const int64_t left = s.k->leaves(tag);
        Report r{};
        r.tag = tag;
        r.contra = is_synth(contra) ? 0 : contra;
        r.px = px;
        r.qty = qty;
        r.left = left > 0 ? left : 0;
        r.stamp_us = now_us;
        r.phase = static_cast<uint8_t>(left > 0 ? Phase::Partial : Phase::Filled);
        r.side = side;
        r.name = s.name;
        publish(desk, r);
    }

    PITLANE_HOT void auction_fill(Desk& desk, Slot& s, const MkFill& f, int64_t now_us) noexcept {
        auction_side(desk, s, f.taker, f.maker, f.taker_side, f.px, f.qty, now_us);
        auction_side(desk, s, f.maker, f.taker,
                     static_cast<uint8_t>(f.taker_side == 1 ? 2 : 1), f.px, f.qty, now_us);
    }

    PITLANE_HOT void expire_call(Desk& desk, Slot& s, int64_t now_us) noexcept {
        for (int i = 0; i < s.ncall; ++i) {
            int64_t left = 0;
            if (!s.k->cancel(s.call_tag[i], &left) || left <= 0) continue;
            Report r{};
            r.tag = s.call_tag[i];
            r.left = left;
            r.stamp_us = now_us;
            r.phase = static_cast<uint8_t>(Phase::Expired);
            r.name = s.name;
            publish(desk, r);
        }
        s.ncall = 0;
    }

    PITLANE_HOT void transition(Desk& desk, Slot& s, uint8_t phase, int64_t ref_px, int64_t now_us) noexcept {
        if (phase == s.phase) return;
        if (s.phase == static_cast<uint8_t>(MarketPhase::Call) &&
            phase == static_cast<uint8_t>(MarketPhase::Continuous)) {
            MkFill fills[256]{};
            int64_t px = 0;
            int fill_n = 0;
            (void)s.k->uncross(ref_px, 1, fills, 256, &px, &fill_n);
            const int n = fill_n < 256 ? fill_n : 256;
            for (int i = 0; i < n; ++i) auction_fill(desk, s, fills[i], now_us);
            expire_call(desk, s, now_us);
            s.k->set_phase(kMkContinuous);
        } else {
            if (phase != static_cast<uint8_t>(MarketPhase::Call)) expire_call(desk, s, now_us);
            s.k->set_phase(kernel_phase(phase));
        }
        s.phase = phase;
    }

    PITLANE_HOT void publish(Desk& desk, const Report& r) noexcept {
        (void)desk.reports.publish(r, report_mask);
    }

    PITLANE_HOT void maker_fill(Desk& desk, Slot& s, const MkFill& f, int64_t now_us) noexcept {
        if (is_synth(f.maker)) return;
        const int64_t left = s.k->leaves(f.maker);
        Report r{};
        r.tag = f.maker;
        r.contra = is_synth(f.taker) ? 0 : f.taker;
        r.px = f.px;
        r.qty = f.qty;
        r.left = left > 0 ? left : 0;
        r.stamp_us = now_us;
        r.phase = static_cast<uint8_t>(left > 0 ? Phase::Partial : Phase::Filled);
        r.side = static_cast<uint8_t>(f.taker_side == 1 ? 2 : 1);
        r.name = s.name;
        publish(desk, r);
    }

    PITLANE_HOT void seed(Desk& desk, Slot& s, bool bid, int level, int64_t px, int64_t qty,
                          int64_t now_us) noexcept {
        const int i = bid ? 0 : 1;
        uint64_t& tag = s.synth_tag[i][level];
        if (tag && s.synth_px[i][level] == px && s.synth_qty[i][level] == qty) return;
        if (tag) {
            (void)s.k->cancel(tag);
            tag = 0;
        }
        if (px <= 0 || qty <= 0) return;
        MkIn in{};
        in.tag = synth_tag(s.name, bid, level);
        in.px = px;
        in.qty = qty;
        in.ts_us = now_us;
        in.side = bid ? 1 : 2;
        in.style = 1;
        MkFill fills[8]{};
        MkAck ack{};
        const int n = s.k->submit(in, fills, 8, ack);
        for (int j = 0; j < n; ++j) maker_fill(desk, s, fills[j], now_us);
        if (ack.why == kMkOk) {
            tag = in.tag;
            s.synth_px[i][level] = px;
            s.synth_qty[i][level] = qty;
        }
    }

    PITLANE_HOT void on_quote(Desk& desk, const Quote& q, int64_t now_us) noexcept {
        if (q.name == 0 || q.bid_px <= 0 || q.ask_px <= 0 || q.bid_px > q.ask_px) return;
        Slot* s = open(q.name, (q.bid_px + q.ask_px) / 2);
        if (!s) return;
        const uint8_t phase = q.phase <= 3 ? q.phase : static_cast<uint8_t>(MarketPhase::Continuous);
        const int64_t ref = q.last_px > 0 ? q.last_px : (q.bid_px + q.ask_px) / 2;
        transition(desk, *s, phase, ref, now_us);
        if (phase == static_cast<uint8_t>(MarketPhase::Halted) ||
            phase == static_cast<uint8_t>(MarketPhase::Closed))
            return;
        const int64_t lo = s->k->window_low();
        const int64_t hi = s->k->window_high();
        if (lo > 0 && (q.bid_px < lo || q.ask_px > hi)) {
            // Re-center only when the book holds nothing but our two synthetic
            // top levels; live strategy orders must never be dropped silently.
            if (s->k->resting() > 2) return;
            reset_slot(*s, (q.bid_px + q.ask_px) / 2);
        }
        s->bid_px = q.bid_px;
        s->ask_px = q.ask_px;
        if (!s->has_depth) {
            seed(desk, *s, true, 0, q.bid_px, q.bid_qty, now_us);
            seed(desk, *s, false, 0, q.ask_px, q.ask_qty, now_us);
        }
    }

    // Level-2 entry point. A depth adapter pushes DepthSnapshot through
    // DepthFeed and Center forwards it here; each level becomes a synthetic Day
    // order, so kernel matching, auction and queue position all see the depth.
    PITLANE_HOT void on_depth(Desk& desk, const DepthSnapshot& d, int64_t now_us) noexcept {
        if (d.name == 0 || d.nb == 0 || d.na == 0) return;
        const int64_t top_bid = d.bid[0].px;
        const int64_t top_ask = d.ask[0].px;
        if (top_bid <= 0 || top_ask <= 0 || top_bid > top_ask) return;
        Slot* s = open(d.name, (top_bid + top_ask) / 2);
        if (!s) return;
        const uint8_t phase = d.phase <= 3 ? d.phase : static_cast<uint8_t>(MarketPhase::Continuous);
        const int64_t ref = (top_bid + top_ask) / 2;
        transition(desk, *s, phase, ref, now_us);
        if (phase == static_cast<uint8_t>(MarketPhase::Halted) ||
            phase == static_cast<uint8_t>(MarketPhase::Closed))
            return;
        const int64_t lo = s->k->window_low();
        const int64_t hi = s->k->window_high();
        if (lo > 0 && (top_bid < lo || top_ask > hi)) {
            if (s->k->resting() > 2 * kDepthLevels) return;
            reset_slot(*s, ref);
        }
        for (int side = 0; side < 2; ++side)
            for (int level = 0; level < kDepthLevels; ++level)
                if (s->synth_tag[side][level]) {
                    (void)s->k->cancel(s->synth_tag[side][level]);
                    s->synth_tag[side][level] = 0;
                    s->synth_px[side][level] = 0;
                    s->synth_qty[side][level] = 0;
                }
        const int nb = d.nb < kDepthLevels ? d.nb : kDepthLevels;
        const int na = d.na < kDepthLevels ? d.na : kDepthLevels;
        for (int i = 0; i < nb; ++i) seed(desk, *s, true, i, d.bid[i].px, d.bid[i].qty, now_us);
        for (int i = 0; i < na; ++i) seed(desk, *s, false, i, d.ask[i].px, d.ask[i].qty, now_us);
        s->has_depth = true;
        s->bid_px = top_bid;
        s->ask_px = top_ask;
    }

    PITLANE_HOT void on_intent(Desk& desk, const Intent& in, int64_t now_us) noexcept {
        Slot* s = find(in.name);
        if (!s) return;
        MatchingKernel& k = *s->k;
        if (in.act == static_cast<uint8_t>(Act::Pull)) {
            int64_t left = 0;
            Report r{};
            r.tag = in.tag;
            r.stamp_us = now_us;
            r.name = in.name;
            r.side = in.side;
            if (k.cancel(in.tag, &left)) {
                r.phase = static_cast<uint8_t>(Phase::Cancelled);
                r.left = left;
            } else {
                r.phase = static_cast<uint8_t>(Phase::Denied);
                r.why = static_cast<uint16_t>(kMkWhyMissing);
            }
            publish(desk, r);
            return;
        }

        int64_t bid = 0, ask = 0;
        (void)k.best(&bid, &ask);
        int64_t px = in.px;
        if (in.px_mode != static_cast<int8_t>(PxMode::Limit)) {
            const bool own = in.px_mode == static_cast<int8_t>(PxMode::OwnBest);
            if (in.side == 1) px = own ? bid : ask;
            else px = own ? ask : bid;
        }
        if (px <= 0) {
            Report r{};
            r.tag = in.tag;
            r.stamp_us = now_us;
            r.name = in.name;
            r.side = in.side;
            r.phase = static_cast<uint8_t>(Phase::Denied);
            r.why = static_cast<uint16_t>(kMkWhyPrice);
            r.left = in.qty;
            publish(desk, r);
            return;
        }

        MkIn mi{};
        mi.tag = in.tag;
        mi.acct = in.acct;
        mi.px = px;
        mi.qty = in.qty;
        mi.ts_us = in.stamp_us > 0 ? in.stamp_us : now_us;
        mi.side = in.side;
        mi.style = in.style ? in.style : 1;

        MkFill fills[32]{};
        MkAck ack{};
        const int n = k.submit(mi, fills, 32, ack);
        if (ack.why != kMkOk) {
            Report r{};
            r.tag = in.tag;
            r.stamp_us = now_us;
            r.name = in.name;
            r.side = in.side;
            r.phase = static_cast<uint8_t>(Phase::Denied);
            r.why = static_cast<uint16_t>(ack.why);
            r.left = in.qty;
            r.cause = in.force_reason;
            r.biz = in.biz;
            publish(desk, r);
            return;
        }

        for (int i = 0; i < n; ++i) {
            maker_fill(desk, *s, fills[i], now_us);
            Report r{};
            r.tag = in.tag;
            r.contra = is_synth(fills[i].maker) ? 0 : fills[i].maker;
            r.px = fills[i].px;
            r.qty = fills[i].qty;
            r.left = (i + 1 == n) ? ack.left : 0;
            r.stamp_us = now_us;
            r.phase = static_cast<uint8_t>(ack.left == 0 && i + 1 == n ? Phase::Filled : Phase::Partial);
            r.side = in.side;
            r.cause = in.force_reason;
            r.biz = in.biz;
            r.name = in.name;
            publish(desk, r);
        }

        if (ack.left > 0 && s->phase == static_cast<uint8_t>(MarketPhase::Call) &&
            (mi.style == 3 || mi.style == 4 || mi.style == 5) && s->ncall < 32) {
            s->call_tag[s->ncall] = in.tag;
            ++s->ncall;
        }

        if (ack.left > 0) {
            Report r{};
            r.tag = in.tag;
            r.stamp_us = now_us;
            r.name = in.name;
            r.side = in.side;
            r.left = ack.left;
            r.cause = in.force_reason;
            r.biz = in.biz;
            const bool auction = s->phase == static_cast<uint8_t>(MarketPhase::Call);
            const bool rests = auction || mi.style == 1 || mi.style == 2;
            r.phase = static_cast<uint8_t>(rests ? Phase::Working : Phase::Expired);
            publish(desk, r);
        }
    }
};

PITLANE_HOT inline int kernel_beat(KernelLane& lane, Desk& desk, int64_t now_us) noexcept {
    int events = 0;
    Intent in{};
    bool fresh = false;
    while (desk.intents.at(lane.intent_cur, lane.intent_reader, in, &fresh)) {
        if (!fresh) break;
        lane.on_intent(desk, in, now_us);
        desk.intents.ack(lane.intent_cur, lane.intent_reader);
        ++lane.intent_cur;
        ++events;
    }
    return events;
}

} // namespace pitlane
