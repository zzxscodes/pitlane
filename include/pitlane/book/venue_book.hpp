#pragma once

// Several venues, each with its own market-by-order book.
//
// A consolidated view has to answer three questions the single-venue book
// cannot: which venue owns the best price, what the merged ladder looks like,
// and where a child order should go once fees and health are counted. VenueBooks
// keeps one fixed OrderBook per venue, merges their ladders without allocating,
// and feeds pi lane's integer SOR with one VenueTop row per live venue.
//
// Down venues stay attached but are skipped by every query, so a feed drop is
// one flag rather than a detach that loses the book. Venue order and price
// priority decide ties, which keeps a replay deterministic.

#include "pitlane/book/orderbook.hpp"
#include "pitlane/order/sor.hpp"

#include <cstdint>

namespace pitlane {

// One merged price row. `venue` is the first venue that published the price,
// `orders` is the summed count across every venue at that price.
struct ConsolidLevel {
    int64_t px{0};
    int64_t qty{0};
    int32_t orders{0};
    uint32_t venue{0};
};

template <int Venues = 4, int Ticks = 1024, int Orders = 512, int Levels = 128, int MaxDepth = 32>
class VenueBooks {
public:
    using Book = OrderBook<Ticks, Orders, Levels>;

    static_assert(Venues >= 1 && Venues <= 8, "venue count");
    static_assert(MaxDepth >= 1 && MaxDepth <= 64, "merged depth");

    // Startup soft caps. Physical storage keeps the template maxima; these
    // values bound the usable part and are applied once before the first
    // attach. Each venue book receives the same order-book caps.
    struct Caps {
        int venues{Venues};
        int ticks{Ticks};
        int orders{Orders};
        int levels{Levels};
        int depth{MaxDepth};
    };

    Caps caps() const noexcept { return caps_; }

    bool set_caps(const Caps& c) noexcept {
        if (venues() != 0) return false;
        Caps n{};
        n.venues = c.venues < 1 ? 1 : (c.venues > Venues ? Venues : c.venues);
        n.ticks = clamp_ticks(c.ticks);
        n.orders = c.orders < 1 ? 1 : (c.orders > Orders ? Orders : c.orders);
        n.levels = c.levels < 1 ? 1 : (c.levels > Levels ? Levels : c.levels);
        n.depth = c.depth < 1 ? 1 : (c.depth > MaxDepth ? MaxDepth : c.depth);
        caps_ = n;
        using BCaps = typename Book::Caps;
        const BCaps bc{n.ticks, n.orders, n.levels};
        for (int i = 0; i < Venues; ++i) (void)slot_[i].book.set_caps(bc);
        return true;
    }

    bool attach(uint32_t venue, int32_t fee_bps = 0, int32_t latency_us = 0, int32_t latency_bps = 0) noexcept {
        if (venue == 0)
            return false;
        if (find(venue))
            return false;
        for (int i = 0; i < caps_.venues; ++i) {
            Slot& s = slot_[i];
            if (s.used)
                continue;
            s.used = 1;
            s.up = 1;
            s.venue = venue;
            s.fee_bps = fee_bps;
            s.latency_us = latency_us;
            s.latency_bps = latency_bps;
            using BCaps = typename Book::Caps;
            (void)s.book.set_caps(BCaps{caps_.ticks, caps_.orders, caps_.levels});
            return true;
        }
        return false;
    }

    bool detach(uint32_t venue) noexcept {
        Slot* s = find(venue);
        if (!s)
            return false;
        // Clear the book before freeing the slot: a later attach on this slot
        // must start from an empty book and the stale venue rows must not leak.
        s->book.reset();
        s->used = 0;
        s->up = 1;
        s->venue = 0;
        s->fee_bps = 0;
        s->latency_us = 0;
        s->latency_bps = 0;
        return true;
    }

    // A down venue keeps its book but contributes nothing to the view and the
    // SOR plan. It comes back when the feed is healthy again.
    bool set_up(uint32_t venue, bool up) noexcept {
        Slot* s = find(venue);
        if (!s)
            return false;
        s->up = up ? 1 : 0;
        return true;
    }

    bool attached(uint32_t venue) const noexcept { return find(venue) != nullptr; }
    bool up(uint32_t venue) const noexcept {
        const Slot* s = find(venue);
        return s && s->up != 0;
    }

    Book* book(uint32_t venue) noexcept {
        Slot* s = find(venue);
        return s ? &s->book : nullptr;
    }

    const Book* book(uint32_t venue) const noexcept {
        const Slot* s = find(venue);
        return s ? &s->book : nullptr;
    }

    int venues() const noexcept {
        int n = 0;
        for (int i = 0; i < caps_.venues; ++i)
            n += slot_[i].used ? 1 : 0;
        return n;
    }

    int live() const noexcept {
        int n = 0;
        for (int i = 0; i < caps_.venues; ++i)
            n += (slot_[i].used && slot_[i].up) ? 1 : 0;
        return n;
    }

    // Best consolidated price. Ties go to the lower venue id.
    bool best(uint8_t side, int64_t& px, int64_t& qty, uint32_t& venue) const noexcept {
        if (side != 1 && side != 2)
            return false;
        bool found = false;
        int64_t best_px = 0;
        int64_t best_qty = 0;
        uint32_t best_venue = 0;
        for (int i = 0; i < caps_.venues; ++i) {
            const Slot& s = slot_[i];
            if (!s.used || !s.up)
                continue;
            int64_t p = 0;
            int64_t q = 0;
            if (!s.book.best(side, p, q) || q <= 0)
                continue;
            const bool better =
                !found || (side == 1 ? p > best_px : p < best_px) || (p == best_px && s.venue < best_venue);
            if (!better)
                continue;
            found = true;
            best_px = p;
            best_qty = q;
            best_venue = s.venue;
        }
        if (!found)
            return false;
        px = best_px;
        qty = best_qty;
        venue = best_venue;
        return true;
    }

    // Merged ladder, best price first. Quantity at one price is summed across
    // venues; the venue field keeps the first publisher. At most cap rows.
    int depth(uint8_t side, ConsolidLevel* out, int cap) const noexcept {
        if (!out || cap <= 0 || (side != 1 && side != 2))
            return 0;
        const bool bid = side == 1;
        int n = 0;
        for (int v = 0; v < caps_.venues; ++v) {
            const Slot& s = slot_[v];
            if (!s.used || !s.up)
                continue;
            BookLevelView lv[MaxDepth];
            const int m = s.book.depth(side, lv, caps_.depth);
            for (int j = 0; j < m; ++j) {
                if (lv[j].px <= 0 || lv[j].qty <= 0)
                    continue;
                int at = -1;
                for (int k = 0; k < n; ++k) {
                    if (out[k].px != lv[j].px)
                        continue;
                    at = k;
                    break;
                }
                if (at >= 0) {
                    out[at].qty += lv[j].qty;
                    out[at].orders += lv[j].orders;
                    continue;
                }
                if (n == cap) {
                    const bool worse = bid ? lv[j].px <= out[n - 1].px : lv[j].px >= out[n - 1].px;
                    if (worse)
                        continue;
                    --n;
                }
                int pos = n;
                for (int k = 0; k < n; ++k) {
                    const bool before = bid ? lv[j].px > out[k].px : lv[j].px < out[k].px;
                    if (before) {
                        pos = k;
                        break;
                    }
                }
                for (int k = n; k > pos; --k)
                    out[k] = out[k - 1];
                out[pos].px = lv[j].px;
                out[pos].qty = lv[j].qty;
                out[pos].orders = lv[j].orders;
                out[pos].venue = s.venue;
                ++n;
            }
        }
        return n;
    }

    // One SOR row per live venue. The book gives the touch; fees come from the
    // attach call. Lot is 1 and the venue limit is unset.
    int tops(VenueTop* out, int cap) const noexcept {
        if (!out || cap <= 0)
            return 0;
        int n = 0;
        for (int i = 0; i < caps_.venues && n < cap; ++i) {
            const Slot& s = slot_[i];
            if (!s.used || !s.up)
                continue;
            VenueTop row{};
            row.venue = s.venue;
            int64_t qty = 0;
            (void)s.book.best(1, row.bid_px, qty);
            row.bid_qty = qty;
            qty = 0;
            (void)s.book.best(2, row.ask_px, qty);
            row.ask_qty = qty;
            if (row.bid_px <= 0 && row.ask_px <= 0)
                continue;
            row.taker_fee_bps = s.fee_bps;
            row.latency_bps = s.latency_bps;
            row.maker_rebate_bps = 0;
            row.passive_fill_ppm = 0;
            row.venue_limit = 0;
            row.lot = 1;
            out[n++] = row;
        }
        return n;
    }

    int plan_buy(int64_t want, SorSlice* out, int cap) const noexcept {
        VenueTop top[Venues];
        const int n = tops(top, Venues);
        return sor_aggressive_buy<Venues>(top, n, want, out, cap);
    }

    int plan_sell(int64_t want, SorSlice* out, int cap) const noexcept {
        VenueTop top[Venues];
        const int n = tops(top, Venues);
        return sor_aggressive_sell<Venues>(top, n, want, out, cap);
    }

    // Cold consistency check for tests and feed resync.
    bool invariant() const noexcept {
        for (int i = 0; i < caps_.venues; ++i) {
            if (!slot_[i].used)
                continue;
            if (!slot_[i].book.invariant())
                return false;
        }
        return true;
    }

private:
    static constexpr int clamp_ticks(int v) noexcept {
        if (v < 64) v = 64;
        if (v > Ticks) v = Ticks;
        return v & ~63;
    }

    struct Slot {
        Book book{};
        uint32_t venue{0};
        int32_t fee_bps{0};
        int32_t latency_us{0};
        int32_t latency_bps{0};
        uint8_t used{0};
        uint8_t up{1};
    };

    Slot* find(uint32_t venue) noexcept { return const_cast<Slot*>(static_cast<const VenueBooks*>(this)->find(venue)); }

    const Slot* find(uint32_t venue) const noexcept {
        if (venue == 0)
            return nullptr;
        for (int i = 0; i < caps_.venues; ++i) {
            if (slot_[i].used && slot_[i].venue == venue)
                return &slot_[i];
        }
        return nullptr;
    }

    Caps caps_{};
    Slot slot_[Venues]{};
};

} // namespace pitlane
