#pragma once

// Venue aggregation for the trading app.
//
// The console, paper flow and backtest all route through one SOR. This hub owns
// the per-instrument VenueBooks instance that SOR reads, so the app does not
// hand-build a VenueTop array at the call site.
//
// Two feed shapes land in the same books:
//   on_quote  a venue that only publishes a BBO (paper, tape, or a counter
//             adapter that has not decoded depth yet). It is turned into two
//             stable synthetic orders per side, so the book still has a real
//             queue and price-time priority.
//   on_mbo    a venue that publishes market-by-order depth; the note is applied
//             to that venue's book directly.
//
// When a real multi-venue feed arrives, its adapter calls the same entry point
// and the routing path needs no change. A feed thread should hand depth to the
// trading thread (the desk MBO ring is the existing single-writer path) rather
// than mutating this hub concurrently; the books themselves are not atomic.

#include "pitlane/book/venue_book.hpp"
#include "pitlane/desk/types.hpp"
#include "pitlane/desk/wire.hpp"

#include <cstdint>

namespace trading_venue {

class VenueHub {
public:
    static constexpr int kVenues = 4;
    static constexpr int kTicks = 1024;
    static constexpr int kOrders = 1024;
    static constexpr int kLevels = 256;
    static constexpr int kDepth = 32;
    using Books = pitlane::VenueBooks<kVenues, kTicks, kOrders, kLevels, kDepth>;

    bool set_caps(const Books::Caps& caps) noexcept {
        if (!books_.set_caps(caps)) return false;
        venue_cap_ = books_.caps().venues;
        return true;
    }
    Books::Caps caps() const noexcept { return books_.caps(); }

    bool set_venue_cap(int venues) noexcept {
        if (books_.venues() != 0) return false;
        Books::Caps c = books_.caps();
        c.venues = venues;
        return set_caps(c);
    }
    int venue_cap() const noexcept { return venue_cap_; }

    void reset() noexcept {
        const Books::Caps c = books_.caps();
        books_ = Books{};
        (void)books_.set_caps(c);
        for (int i = 0; i < kVenues; ++i) feed_[i] = Feed{};
    }

    bool attach(uint32_t venue, int32_t fee_bps, int32_t latency_us = 0, int32_t latency_bps = 0) noexcept {
        if (books_.venues() >= venue_cap_) return false;
        if (!books_.attach(venue, fee_bps, latency_us, latency_bps)) return false;
        Feed& f = feed_[slot_for(venue)];
        f = Feed{};
        f.venue = venue;
        f.used = 1;
        f.bid_id = (static_cast<uint64_t>(venue) << 32) | 1u;
        f.ask_id = (static_cast<uint64_t>(venue) << 32) | 2u;
        return true;
    }

    bool set_up(uint32_t venue, bool up) noexcept { return books_.set_up(venue, up); }
    bool attached(uint32_t venue) const noexcept { return books_.attached(venue); }
    int venues() const noexcept { return books_.venues(); }
    int live() const noexcept { return books_.live(); }

    // Publishes one venue BBO. Zero quantity cancels that side; a price or size
    // change is a modify, so the queue position follows exchange semantics.
    bool on_quote(uint32_t venue, int64_t bid, int64_t bid_qty, int64_t ask, int64_t ask_qty, int64_t ts_us) noexcept {
        Feed* f = find(venue);
        if (!f) return false;
        bool ok = step(*f, 1, bid, bid_qty, ts_us);
        ok = step(*f, 2, ask, ask_qty, ts_us) && ok;
        return ok;
    }

    // MboNote carries its venue, so a feed handler can hand the note straight
    // to the hub on the trading thread. A feed thread must only push into the
    // feed's SPSC inbox; it must never call this method concurrently.
    bool on_note(const pitlane::MboNote& m) noexcept { return on_mbo(m.venue ? m.venue : 1, m); }

    // Applies a real market-by-order note to that venue's book.
    bool on_mbo(uint32_t venue, const pitlane::MboNote& m) noexcept {
        pitlane::OrderBook<kTicks, kOrders, kLevels>* b = books_.book(venue);
        if (!b) return false;
        pitlane::BookEvent e{};
        e.id = m.id;
        e.px = m.px;
        e.qty = m.qty;
        e.ts_us = m.stamp_us;
        e.side = m.side;
        e.act = m.act;
        if (b->apply(e)) return true;
        const bool price_op = m.act == static_cast<uint8_t>(pitlane::BookAct::Add) ||
                              m.act == static_cast<uint8_t>(pitlane::BookAct::Modify);
        // Only an out-of-window price justifies a recenter. A capacity refusal
        // must leave the existing book intact instead of wiping it.
        if (!price_op || m.px <= 0 || !b->window_set() || b->in_window(m.px) || !b->recenter(m.px)) return false;
        Feed* f = find(venue);
        if (f) {
            f->live_bid = 0;
            f->live_ask = 0;
            f->bid_px = f->ask_px = 0;
            f->bid_qty = f->ask_qty = 0;
        }
        return b->apply(e);
    }

    int tops(pitlane::VenueTop* out, int cap) const noexcept { return books_.tops(out, cap); }

    int plan_buy(int64_t want, pitlane::SorSlice* out, int cap) const noexcept {
        return books_.plan_buy(want, out, cap);
    }

    int plan_sell(int64_t want, pitlane::SorSlice* out, int cap) const noexcept {
        return books_.plan_sell(want, out, cap);
    }

    const Books& books() const noexcept { return books_; }

private:
    struct Feed {
        uint32_t venue{0};
        uint64_t bid_id{0};
        uint64_t ask_id{0};
        int64_t bid_px{0};
        int64_t bid_qty{0};
        int64_t ask_px{0};
        int64_t ask_qty{0};
        uint8_t live_bid{0};
        uint8_t live_ask{0};
        uint8_t used{0};
    };

    int slot_for(uint32_t venue) const noexcept {
        for (int i = 0; i < kVenues; ++i) {
            if (!feed_[i].used || feed_[i].venue == venue) return i;
        }
        return kVenues - 1;
    }

    Feed* find(uint32_t venue) noexcept {
        for (int i = 0; i < kVenues; ++i) {
            if (feed_[i].used && feed_[i].venue == venue) return &feed_[i];
        }
        return nullptr;
    }

    bool step(Feed& f, uint8_t side, int64_t px, int64_t qty, int64_t ts_us) noexcept {
        pitlane::OrderBook<kTicks, kOrders, kLevels>* b = books_.book(f.venue);
        if (!b) return false;
        uint8_t& live = side == 1 ? f.live_bid : f.live_ask;
        int64_t& last_px = side == 1 ? f.bid_px : f.ask_px;
        int64_t& last_qty = side == 1 ? f.bid_qty : f.ask_qty;
        const uint64_t id = side == 1 ? f.bid_id : f.ask_id;
        if (px <= 0 || qty <= 0) {
            if (!live) return true;
            pitlane::BookEvent e{};
            e.id = id;
            e.act = static_cast<uint8_t>(pitlane::BookAct::Cancel);
            const bool ok = b->apply(e);
            live = 0;
            last_px = 0;
            last_qty = 0;
            return ok;
        }
        if (live && px == last_px && qty == last_qty) return true;
        pitlane::BookEvent e{};
        e.id = id;
        e.px = px;
        e.qty = qty;
        e.ts_us = ts_us;
        e.side = side;
        e.act = live ? static_cast<uint8_t>(pitlane::BookAct::Modify) : static_cast<uint8_t>(pitlane::BookAct::Add);
        if (!b->apply(e)) {
            // Same rule as on_mbo: only an out-of-window price recenters. A
            // full level/order pool keeps the book rather than dropping it.
            if (!b->window_set() || b->in_window(px) || !b->recenter(px)) return false;
            f.live_bid = 0;
            f.live_ask = 0;
            f.bid_px = f.ask_px = 0;
            f.bid_qty = f.ask_qty = 0;
            e.act = static_cast<uint8_t>(pitlane::BookAct::Add);
            if (!b->apply(e)) return false;
        }
        live = 1;
        last_px = px;
        last_qty = qty;
        return true;
    }

    Books books_{};
    Feed feed_[kVenues]{};
    int venue_cap_{kVenues};
};

} // namespace trading_venue
