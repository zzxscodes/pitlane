#pragma once

// Full-depth market-by-order (L3) book rebuilt from a tick-by-tick feed.
//
// Feed shape: Add / Modify / Cancel / Trade keyed by venue order id. The book
// keeps a FIFO queue per price, so a level exposes both the aggregate quantity
// and the time priority inside it. Price priority is the classic one: bids rank
// high to low, asks rank low to high, and the best price is one bitmap lookup.
//
// Structure:
//   * price -> tick index is a fixed window, index = px / tick_size - base;
//     an occupancy bitmap per side plus a 64-bit word summary finds the best
//     price in two bit operations, and walks to the next level without scanning
//     empty prices;
//   * every price level is an intrusive doubly linked list of order nodes; Add
//     appends at the tail, Cancel / Trade unlink by node, and a level becomes
//     free when its last order leaves;
//   * a fixed bucket-chain id table maps a venue order id straight to its node,
//     so modify, cancel and trade are O(1) average without searching the queue;
//   * fixed storage only: no heap, no locks, no floating point, no exceptions.
//
// Modify semantics follow exchange time priority: a quantity decrease on the
// same price keeps the queue position, while a price change or a quantity
// increase moves the order to the tail. A zero quantity removes the order.
//
// A snapshot is a list of live orders (best price first, FIFO inside a price)
// and rebuilds the book in one call. Incremental feeds can be gated by a
// contiguous sequence through apply_ordered + SeqWatch; a gap rejects the
// message and leaves the book untouched, so the caller can reload a snapshot.

#include "pitlane/util/frame.hpp"
#include "pitlane/util/hint.hpp"

#include <cstdint>
#include <cstring>

namespace pitlane {

enum class BookAct : uint8_t {
    Add = 1,
    Modify = 2,
    Cancel = 3,
    Trade = 4
};

// One tick-by-tick venue message. side is 1 bid / 2 ask. act is BookAct.
struct BookEvent {
    uint64_t id{0};
    int64_t px{0};
    int64_t qty{0};
    int64_t ts_us{0};
    uint8_t side{0};
    uint8_t act{0};
    uint16_t pad{0};
};

static_assert(sizeof(BookEvent) == 40, "BookEvent stays compact");

struct BookLevelView {
    int64_t px{0};
    int64_t qty{0};
    int32_t orders{0};
    int32_t pad{0};
};

struct BookOrderView {
    uint64_t id{0};
    int64_t px{0};
    int64_t qty{0};
    int64_t ts_us{0};
    int64_t ahead{0};
    uint64_t arrival{0};
    uint8_t side{0};
    uint8_t pad[7]{};
};

// One row of an L3 snapshot: a live venue order. Rows for one side must be
// ordered best price first and FIFO inside a price.
struct BookSnapRow {
    uint64_t id{0};
    int64_t px{0};
    int64_t qty{0};
    uint8_t side{0};
    uint8_t pad[7]{};
};

static_assert(sizeof(BookSnapRow) == 32, "snapshot row stays compact");

// One passive fill produced by trade_at(): the resting order, its price, and
// the quantity taken from it.
struct BookFill {
    uint64_t id{0};
    int64_t px{0};
    int64_t qty{0};
    uint8_t side{0};
    uint8_t pad[7]{};
};

constexpr int book_id_slots(int orders) noexcept {
    int p = 1;
    while (p < orders * 2) p <<= 1;
    return p;
}

template <int Ticks = 4096, int Orders = 2048, int Levels = 512>
class OrderBook {
    static constexpr int clamp_ticks(int v) noexcept {
        if (v < 64) v = 64;
        if (v > Ticks) v = Ticks;
        return v & ~63;
    }
    static constexpr int clamp_orders(int v) noexcept {
        if (v < 1) v = 1;
        if (v > Orders) v = Orders;
        return v;
    }
    static constexpr int clamp_levels(int v) noexcept {
        if (v < 1) v = 1;
        if (v > Levels) v = Levels;
        return v;
    }

public:
    static constexpr int kTicks = Ticks;
    static constexpr int kOrders = Orders;
    static constexpr int kLevels = Levels;
    static constexpr int kWords = Ticks / 64;
    static constexpr int kIdSlots = book_id_slots(Orders);

    static_assert(Ticks >= 64 && Ticks <= 4096 && Ticks % 64 == 0, "price window");
    static_assert(kWords <= 64, "summary word");
    static_assert(Orders >= 64 && Orders <= 32768, "order pool");
    static_assert(Levels >= 8 && Levels <= 32767, "level pool");

    // Startup soft caps. The storage arrays keep the template maxima; these
    // values bound how much of each array the book may use and are applied
    // once before the first event. Hot paths never allocate or resize.
    struct Caps {
        int ticks{Ticks};
        int orders{Orders};
        int levels{Levels};
    };

    OrderBook() noexcept : cap_ticks_(Ticks), cap_orders_(Orders), cap_levels_(Levels) { reset(); }
    explicit OrderBook(const Caps& caps) noexcept
        : cap_ticks_(clamp_ticks(caps.ticks)),
          cap_orders_(clamp_orders(caps.orders)),
          cap_levels_(clamp_levels(caps.levels)) {
        reset();
    }

    Caps caps() const noexcept { return Caps{cap_ticks_, cap_orders_, cap_levels_}; }

    // Replaces the soft caps while the book is empty. Resets tick size and the
    // price window as reset() does, so the caller must re-establish them.
    bool set_caps(const Caps& c) noexcept {
        if (live_ != 0) return false;
        const int nt = clamp_ticks(c.ticks);
        const int no = clamp_orders(c.orders);
        const int nl = clamp_levels(c.levels);
        clear_storage(cap_ticks_ > nt ? cap_ticks_ : nt, cap_orders_ > no ? cap_orders_ : no,
                      cap_levels_ > nl ? cap_levels_ : nl);
        cap_ticks_ = nt;
        cap_orders_ = no;
        cap_levels_ = nl;
        // Rebuild the free lists against the new bounds; the union clear above
        // removed stale rows up to the larger of the old and new caps.
        clear_storage(nt, no, nl);
        tick_size_ = 1;
        base_tick_ = 0;
        hi_tick_ = 0;
        window_set_ = false;
        return true;
    }

    // Drops every order and level but keeps tick size and window.
    void clear() noexcept { clear_storage(cap_ticks_, cap_orders_, cap_levels_); }

    // clear plus default tick size (1) and no window.
    void reset() noexcept {
        tick_size_ = 1;
        base_tick_ = 0;
        hi_tick_ = 0;
        window_set_ = false;
        snap_seq_ = 0;
        clear();
    }

    bool set_tick(int64_t tick) noexcept {
        if (tick <= 0 || live_ != 0) return false;
        tick_size_ = tick;
        base_tick_ = 0;
        hi_tick_ = 0;
        window_set_ = false;
        return true;
    }
    int64_t tick() const noexcept { return tick_size_; }

    // Fixed window [lo, hi] in price units; both ends must be tick multiples.
    bool set_window(int64_t lo, int64_t hi) noexcept {
        if (live_ != 0 || tick_size_ <= 0 || lo <= 0 || hi < lo) return false;
        if (lo % tick_size_ != 0 || hi % tick_size_ != 0) return false;
        const int64_t lo_tick = lo / tick_size_;
        const int64_t hi_tick = hi / tick_size_;
        if (hi_tick - lo_tick + 1 > cap_ticks_) return false;
        base_tick_ = lo_tick;
        hi_tick_ = hi_tick;
        window_set_ = true;
        return true;
    }
    bool window_set() const noexcept { return window_set_; }
    int64_t window_low() const noexcept { return window_set_ ? base_tick_ * tick_size_ : 0; }
    int64_t window_high() const noexcept { return window_set_ ? hi_tick_ * tick_size_ : 0; }
    bool in_window(int64_t px) const noexcept {
        if (px <= 0 || tick_size_ <= 0 || !window_set_ || px % tick_size_ != 0) return false;
        const int64_t raw = px / tick_size_;
        return raw >= base_tick_ && raw <= hi_tick_;
    }

    // Drops the book and centers the window on px. This is the explicit resync
    // path when an incremental feed has moved outside the current window.
    bool recenter(int64_t px) noexcept {
        if (px <= 0 || tick_size_ <= 0 || px % tick_size_ != 0) return false;
        clear();
        center_around(px / tick_size_);
        return true;
    }

    // Applies one message. Add / Modify / Cancel / Trade.
    PITLANE_HOT bool apply(const BookEvent& e) noexcept {
        switch (e.act) {
            case static_cast<uint8_t>(BookAct::Add): return add(e);
            case static_cast<uint8_t>(BookAct::Modify): return modify(e);
            case static_cast<uint8_t>(BookAct::Cancel): return cancel(e.id);
            case static_cast<uint8_t>(BookAct::Trade): return trade(e);
            default: return false;
        }
    }

    // Contiguous feed only: the first message starts the watch, later messages
    // must carry watch.next. A gap or an old sequence leaves the book alone.
    bool apply_ordered(uint64_t seq, const BookEvent& e, SeqWatch& watch) noexcept {
        if (seq == 0) return false;
        if (!watch.started) {
            if (!apply(e)) return false;
            watch.started = 1;
            watch.next = seq + 1;
            return true;
        }
        if (seq != watch.next) return false;
        if (!apply(e)) return false;
        watch.next = seq + 1;
        return true;
    }

    PITLANE_HOT bool add(const BookEvent& e) noexcept {
        if (e.id == 0 || e.px <= 0 || e.qty <= 0) return false;
        if (e.side != 1 && e.side != 2) return false;
        if (id_find(e.id) >= 0) return false;
        if (free_node_ < 0 || live_ >= cap_orders_) return false;
        if (!window_set_) {
            if (e.px % tick_size_ != 0) return false;
            center_around(e.px / tick_size_);
        }
        int idx = 0;
        if (!price_index(e.px, idx)) return false;
        const int s = side_slot(e.side);
        int lv = slot_[s][idx];
        if (lv < 0) {
            if (free_level_[s] < 0) return false;
            lv = acquire_level(s, idx, e.px);
            if (lv < 0) return false;
        }
        const int n = free_node_;
        free_node_ = nodes_[n].next;
        Node& nd = nodes_[n];
        nd = Node{};
        nd.id = e.id;
        nd.qty = e.qty;
        nd.ts_us = e.ts_us;
        nd.arrival = ++seq_;
        nd.level = static_cast<int16_t>(lv);
        nd.side = e.side;
        nd.used = 1;
        Level& level = levels_[s][lv];
        nd.prev = level.tail;
        nd.next = -1;
        if (level.tail >= 0)
            nodes_[level.tail].next = n;
        else
            level.head = n;
        level.tail = n;
        level.qty += e.qty;
        ++level.count;
        resting_[s] += e.qty;
        ++live_;
        id_put(e.id, n);
        return true;
    }

    // Standard exchange semantics: decreasing the quantity on the same price
    // keeps the queue position; a price change or an increase moves to the tail.
    PITLANE_HOT bool modify(const BookEvent& e) noexcept {
        if (e.id == 0 || e.qty < 0) return false;
        const int n = id_find(e.id);
        if (n < 0) return false;
        Node& nd = nodes_[n];
        if (e.side != 0 && e.side != nd.side) return false;
        if (e.qty == 0) return cancel(e.id);
        if (e.px <= 0) return false;

        const int s = side_slot(nd.side);
        const int old_lv = nd.level;
        Level& old_level = levels_[s][old_lv];
        int idx = 0;
        if (!price_index(e.px, idx)) return false;

        if (old_level.px == e.px && e.qty <= nd.qty) {
            old_level.qty += e.qty - nd.qty;
            resting_[s] += e.qty - nd.qty;
            nd.qty = e.qty;
            nd.ts_us = e.ts_us;
            return true;
        }
        if (slot_[s][idx] < 0) {
            const bool frees = old_level.count == 1;
            if (free_level_[s] < 0 && !frees) return false;
        }
        const uint64_t id = nd.id;
        detach_level(n);
        int lv = slot_[s][idx];
        if (lv < 0) lv = acquire_level(s, idx, e.px);
        if (lv < 0) {
            // Should not happen after the capacity check; fail closed by
            // dropping the order rather than leaving it half-linked.
            id_del(id);
            release_node(n);
            return false;
        }
        nd.qty = e.qty;
        nd.ts_us = e.ts_us;
        nd.arrival = ++seq_;
        attach_tail(n, s, lv);
        return true;
    }

    PITLANE_HOT bool cancel(uint64_t id) noexcept {
        if (id == 0) return false;
        const int n = id_find(id);
        if (n < 0) return false;
        remove_node(n);
        return true;
    }

    // A trade print that names the resting order.
    PITLANE_HOT bool trade(const BookEvent& e) noexcept {
        if (e.id == 0 || e.qty <= 0) return false;
        const int n = id_find(e.id);
        if (n < 0) return false;
        Node& nd = nodes_[n];
        if (e.qty >= nd.qty) {
            remove_node(n);
            return true;
        }
        const int s = side_slot(nd.side);
        Level& level = levels_[s][nd.level];
        nd.qty -= e.qty;
        level.qty -= e.qty;
        resting_[s] -= e.qty;
        return true;
    }

    // A trade print given by price and size only (no order id). Consumes the
    // FIFO queue at that price and writes one BookFill per resting order.
    // Quantity that does not fit the output buffer is left on the book.
    PITLANE_HOT int trade_at(uint8_t side, int64_t px, int64_t qty, BookFill* out, int cap) noexcept {
        if (qty <= 0 || !out || cap <= 0) return 0;
        if (side != 1 && side != 2) return 0;
        int idx = 0;
        if (!price_index(px, idx)) return 0;
        const int s = side_slot(side);
        const int lv = slot_[s][idx];
        if (lv < 0) return 0;
        int n = 0;
        int64_t left = qty;
        while (left > 0 && n < cap) {
            Level& level = levels_[s][lv];
            if (level.head < 0) break;
            const int node = level.head;
            Node& nd = nodes_[node];
            const int64_t take = nd.qty < left ? nd.qty : left;
            out[n].id = nd.id;
            out[n].px = px;
            out[n].qty = take;
            out[n].side = side;
            ++n;
            nd.qty -= take;
            level.qty -= take;
            resting_[s] -= take;
            left -= take;
            if (nd.qty <= 0) {
                remove_node(node);
                if (levels_[s][lv].head < 0) break;
            }
        }
        return n;
    }

    // Best price of one side. False when that side is empty.
    PITLANE_HOT bool best(uint8_t side, int64_t& px, int64_t& qty) const noexcept {
        if (side != 1 && side != 2) return false;
        const int s = side_slot(side);
        const int tick = best_tick(s);
        if (tick < 0) return false;
        const Level& level = levels_[s][slot_[s][tick]];
        px = level.px;
        qty = level.qty;
        return true;
    }

    bool top(int64_t* bid_px, int64_t* bid_qty, int64_t* ask_px, int64_t* ask_qty) const noexcept {
        int64_t bp = 0;
        int64_t bq = 0;
        int64_t ap = 0;
        int64_t aq = 0;
        const bool b = best(1, bp, bq);
        const bool a = best(2, ap, aq);
        if (bid_px) *bid_px = bp;
        if (bid_qty) *bid_qty = bq;
        if (ask_px) *ask_px = ap;
        if (ask_qty) *ask_qty = aq;
        return b && a;
    }

    // Writes up to cap levels, best first, for one side. Returns the count.
    PITLANE_HOT int depth(uint8_t side, BookLevelView* out, int cap) const noexcept {
        if (!out || cap <= 0 || (side != 1 && side != 2)) return 0;
        const int s = side_slot(side);
        int tick = best_tick(s);
        int n = 0;
        while (tick >= 0 && n < cap) {
            const Level& level = levels_[s][slot_[s][tick]];
            out[n].px = level.px;
            out[n].qty = level.qty;
            out[n].orders = level.count;
            out[n].pad = 0;
            ++n;
            tick = next_tick(s, tick);
        }
        return n;
    }

    // Writes every live order, best price first and FIFO inside a price, in the
    // same form load() accepts. Returns the row count, or -1 when cap is too
    // small (the caller must not write a truncated snapshot).
    int snapshot(BookSnapRow* out, int cap) const noexcept {
        if (!out || cap <= 0) return -1;
        int n = 0;
        for (int side = 1; side <= 2; ++side) {
            const int s = side_slot(static_cast<uint8_t>(side));
            int tick = best_tick(s);
            while (tick >= 0) {
                const Level& level = levels_[s][slot_[s][tick]];
                for (int i = level.head; i >= 0; i = nodes_[i].next) {
                    if (n >= cap) return -1;
                    out[n].id = nodes_[i].id;
                    out[n].px = level.px;
                    out[n].qty = nodes_[i].qty;
                    out[n].side = static_cast<uint8_t>(side);
                    for (int k = 0; k < 7; ++k) out[n].pad[k] = 0;
                    ++n;
                }
                tick = next_tick(s, tick);
            }
        }
        return n;
    }

    int64_t qty_at(uint8_t side, int64_t px) const noexcept {
        const Level* level = find_level(side, px);
        return level ? level->qty : 0;
    }

    int32_t orders_at(uint8_t side, int64_t px) const noexcept {
        const Level* level = find_level(side, px);
        return level ? level->count : 0;
    }

    bool has(uint64_t id) const noexcept { return id_find(id) >= 0; }

    int64_t leaves(uint64_t id) const noexcept {
        const int n = id_find(id);
        return n >= 0 ? nodes_[n].qty : -1;
    }

    // Visible quantity in front of this order inside its price queue. -1 when
    // the order is not on the book. Walks the queue, so it is a lookup helper,
    // not a hot-path primitive.
    int64_t ahead(uint64_t id) const noexcept {
        const int n = id_find(id);
        if (n < 0) return -1;
        const Node& nd = nodes_[n];
        const Level& level = levels_[side_slot(nd.side)][nd.level];
        int64_t sum = 0;
        for (int i = level.head; i >= 0 && i != n; i = nodes_[i].next) sum += nodes_[i].qty;
        return sum;
    }

    bool order(uint64_t id, BookOrderView& out) const noexcept {
        const int n = id_find(id);
        if (n < 0) return false;
        const Node& nd = nodes_[n];
        const Level& level = levels_[side_slot(nd.side)][nd.level];
        out = BookOrderView{};
        out.id = nd.id;
        out.px = level.px;
        out.qty = nd.qty;
        out.ts_us = nd.ts_us;
        out.arrival = nd.arrival;
        out.side = nd.side;
        int64_t sum = 0;
        for (int i = level.head; i >= 0 && i != n; i = nodes_[i].next) sum += nodes_[i].qty;
        out.ahead = sum;
        return true;
    }

    int live() const noexcept { return live_; }
    // Total visible quantity on one side.
    int64_t resting(uint8_t side) const noexcept {
        if (side != 1 && side != 2) return 0;
        return resting_[side_slot(side)];
    }
    int levels(uint8_t side) const noexcept {
        if (side != 1 && side != 2) return 0;
        return nlevels_[side_slot(side)];
    }
    bool empty() const noexcept { return live_ == 0; }
    uint64_t arrival() const noexcept { return seq_; }
    uint64_t snap_seq() const noexcept { return snap_seq_; }

    bool crossed() const noexcept {
        int64_t bp = 0;
        int64_t bq = 0;
        int64_t ap = 0;
        int64_t aq = 0;
        return best(1, bp, bq) && best(2, ap, aq) && bp >= ap;
    }

    // Rebuilds the book from an L3 snapshot. Rows must be best price first per
    // side and FIFO inside a price. A zero tick keeps the current tick size.
    // On any malformed row the book is left empty (fail closed) and false is
    // returned. When watch is given and seq is non-zero, seq becomes the last
    // applied message, so the next incremental message is seq + 1.
    bool load(const BookSnapRow* rows, int n, int64_t tick_size, uint64_t seq,
              SeqWatch* watch = nullptr) noexcept {
        clear();
        window_set_ = false;
        if (tick_size < 0) {
            if (watch) *watch = SeqWatch{};
            return false;
        }
        if (tick_size > 0) tick_size_ = tick_size;
        if (tick_size_ <= 0 || n < 0 || n > cap_orders_ || (n > 0 && !rows)) {
            clear();
            if (watch) *watch = SeqWatch{};
            return false;
        }
        if (watch) *watch = SeqWatch{};
        if (n == 0) {
            snap_seq_ = seq;
            return true;
        }

        int64_t min_raw = INT64_MAX;
        int64_t max_raw = INT64_MIN;
        int64_t last_bid = INT64_MAX;
        int64_t last_ask = INT64_MIN;
        for (int i = 0; i < n; ++i) {
            const BookSnapRow& r = rows[i];
            if (r.id == 0 || r.px <= 0 || r.qty <= 0) {
                clear();
                return false;
            }
            if (r.side != 1 && r.side != 2) {
                clear();
                return false;
            }
            if (r.px % tick_size_ != 0) {
                clear();
                return false;
            }
            const int64_t raw = r.px / tick_size_;
            if (r.side == 1) {
                if (raw > last_bid) {
                    clear();
                    return false;
                }
                last_bid = raw;
            } else {
                if (raw < last_ask) {
                    clear();
                    return false;
                }
                last_ask = raw;
            }
            if (raw < min_raw) min_raw = raw;
            if (raw > max_raw) max_raw = raw;
        }
        if (max_raw - min_raw + 1 > cap_ticks_) {
            clear();
            return false;
        }
        center_around_raw(min_raw, max_raw);
        for (int i = 0; i < n; ++i) {
            BookEvent e{};
            e.id = rows[i].id;
            e.px = rows[i].px;
            e.qty = rows[i].qty;
            e.side = rows[i].side;
            e.act = static_cast<uint8_t>(BookAct::Add);
            if (!add(e)) {
                clear();
                return false;
            }
        }
        snap_seq_ = seq;
        if (watch && seq != 0) {
            watch->started = 1;
            watch->next = seq + 1;
        }
        return true;
    }

    // Full consistency check. Cold path for tests and resync validation.
    bool invariant() const noexcept {
        int live = 0;
        for (int s = 0; s < 2; ++s) {
            uint64_t bits[kWords];
            uint64_t summary = 0;
            std::memset(bits, 0, sizeof(bits));
            int paths = 0;
            int64_t resting = 0;
            for (int lv = 0; lv < cap_levels_; ++lv) {
                const Level& level = levels_[s][lv];
                if (level.count <= 0) continue;
                ++paths;
                if (level.qty <= 0 || level.head < 0 || level.tail < 0 || level.px <= 0) return false;
                int idx = 0;
                if (!price_index(level.px, idx)) return false;
                if (slot_[s][idx] != static_cast<int16_t>(lv)) return false;
                bits[idx >> 6] |= 1ull << (idx & 63);
                summary |= 1ull << (idx >> 6);
                int64_t sum = 0;
                int count = 0;
                int prev = -1;
                for (int n = level.head; n >= 0; n = nodes_[n].next) {
                    const Node& nd = nodes_[n];
                    if (!nd.used || nd.qty <= 0 || nd.side != (s == 0 ? 1 : 2)) return false;
                    if (nd.level != static_cast<int16_t>(lv)) return false;
                    if (nd.prev != prev) return false;
                    if (id_find(nd.id) != n) return false;
                    sum += nd.qty;
                    ++count;
                    ++live;
                    if (count > cap_orders_) return false;
                    prev = n;
                }
                if (prev != level.tail || count != level.count || sum != level.qty) return false;
                resting += sum;
            }
            if (paths != nlevels_[s]) return false;
            if (resting != resting_[s]) return false;
            if (summary != summary_[s]) return false;
            for (int w = 0; w < kWords; ++w)
                if (bits[w] != bits_[s][w]) return false;
            for (int i = 0; i < cap_ticks_; ++i) {
                const int lv = slot_[s][i];
                if (lv < 0) continue;
                if (lv >= cap_levels_ || levels_[s][lv].count <= 0) return false;
                int at = 0;
                if (!price_index(levels_[s][lv].px, at) || at != i) return false;
            }
        }
        if (live != live_) return false;
        int ids = 0;
        for (int h = 0; h < kIdSlots; ++h) {
            for (int n = id_bucket_[h]; n >= 0; n = nodes_[n].hash_next) {
                if (n >= cap_orders_ || !nodes_[n].used) return false;
                if ((id_hash(nodes_[n].id) & (static_cast<uint32_t>(kIdSlots) - 1u)) !=
                    static_cast<uint32_t>(h))
                    return false;
                if (++ids > cap_orders_) return false;
            }
        }
        return ids == live_;
    }

private:
    struct Level {
        int64_t px{0};
        int64_t qty{0};
        int32_t head{-1};
        int32_t tail{-1};
        int32_t count{0};
        int32_t free_next{-1};
    };

    struct Node {
        uint64_t id{0};
        int64_t qty{0};
        int64_t ts_us{0};
        uint64_t arrival{0};
        int32_t prev{-1};
        int32_t next{-1};
        int32_t hash_next{-1};
        int16_t level{-1};
        uint8_t side{0};
        uint8_t used{0};
    };

    static int side_slot(uint8_t side) noexcept { return side == 1 ? 0 : 1; }

    static uint32_t id_hash(uint64_t x) noexcept {
        x ^= x >> 33;
        x *= 0xff51afd7ed558ccdull;
        x ^= x >> 33;
        x *= 0xc4ceb9fe1a85ec53ull;
        x ^= x >> 33;
        return static_cast<uint32_t>(x);
    }

    int id_find(uint64_t id) const noexcept {
        if (id == 0) return -1;
        const uint32_t h = id_hash(id) & (static_cast<uint32_t>(kIdSlots) - 1u);
        for (int n = id_bucket_[h]; n >= 0; n = nodes_[n].hash_next)
            if (nodes_[n].id == id) return n;
        return -1;
    }

    void id_put(uint64_t id, int node) noexcept {
        const uint32_t h = id_hash(id) & (static_cast<uint32_t>(kIdSlots) - 1u);
        nodes_[node].hash_next = id_bucket_[h];
        id_bucket_[h] = node;
    }

    void id_del(uint64_t id) noexcept {
        const uint32_t h = id_hash(id) & (static_cast<uint32_t>(kIdSlots) - 1u);
        int* link = &id_bucket_[h];
        while (*link >= 0) {
            const int n = *link;
            if (nodes_[n].id == id) {
                *link = nodes_[n].hash_next;
                nodes_[n].hash_next = -1;
                return;
            }
            link = &nodes_[n].hash_next;
        }
    }

    void center_around(int64_t raw) noexcept {
        base_tick_ = raw - cap_ticks_ / 2;
        if (base_tick_ < 0) base_tick_ = 0;
        hi_tick_ = base_tick_ + cap_ticks_ - 1;
        window_set_ = true;
    }

    void center_around_raw(int64_t min_raw, int64_t max_raw) noexcept {
        const int64_t span = max_raw - min_raw + 1;
        int64_t base = min_raw - (cap_ticks_ - span) / 2;
        if (base < 0) base = 0;
        if (max_raw - base >= cap_ticks_) base = max_raw - cap_ticks_ + 1;
        if (base < 0) base = 0;
        base_tick_ = base;
        hi_tick_ = base + cap_ticks_ - 1;
        window_set_ = true;
    }

    bool price_index(int64_t px, int& idx) const noexcept {
        if (px <= 0 || tick_size_ <= 0 || !window_set_) return false;
        if (px % tick_size_ != 0) return false;
        const int64_t raw = px / tick_size_;
        if (raw < base_tick_ || raw > hi_tick_) return false;
        idx = static_cast<int>(raw - base_tick_);
        return true;
    }

    const Level* find_level(uint8_t side, int64_t px) const noexcept {
        if (side != 1 && side != 2) return nullptr;
        int idx = 0;
        if (!price_index(px, idx)) return nullptr;
        const int s = side_slot(side);
        const int lv = slot_[s][idx];
        return lv >= 0 ? &levels_[s][lv] : nullptr;
    }

    int acquire_level(int s, int idx, int64_t px) noexcept {
        const int lv = free_level_[s];
        if (lv < 0) return -1;
        Level& level = levels_[s][lv];
        free_level_[s] = level.free_next;
        level = Level{};
        level.px = px;
        level.free_next = -1;
        slot_[s][idx] = static_cast<int16_t>(lv);
        const int w = idx >> 6;
        bits_[s][w] |= 1ull << (idx & 63);
        summary_[s] |= 1ull << w;
        ++nlevels_[s];
        return lv;
    }

    void release_level(int s, int lv, int idx) noexcept {
        Level& level = levels_[s][lv];
        level = Level{};
        level.free_next = free_level_[s];
        free_level_[s] = lv;
        slot_[s][idx] = -1;
        const int w = idx >> 6;
        bits_[s][w] &= ~(1ull << (idx & 63));
        if (bits_[s][w] == 0) summary_[s] &= ~(1ull << w);
        --nlevels_[s];
    }

    int best_tick(int s) const noexcept {
        const uint64_t summary = summary_[s];
        if (summary == 0) return -1;
        if (s == 0) {
            const int w = 63 - __builtin_clzll(summary);
            return (w << 6) + 63 - __builtin_clzll(bits_[s][w]);
        }
        const int w = __builtin_ctzll(summary);
        return (w << 6) + __builtin_ctzll(bits_[s][w]);
    }

    int next_tick(int s, int idx) const noexcept {
        if (s == 0) {
            const int w = idx >> 6;
            const uint64_t off = (idx & 63) == 0 ? 0ull : ((1ull << (idx & 63)) - 1ull);
            const uint64_t m = bits_[s][w] & off;
            if (m) return (w << 6) + 63 - __builtin_clzll(m);
            const uint64_t lower = w == 0 ? 0ull : (summary_[s] & ((1ull << w) - 1ull));
            if (lower == 0) return -1;
            const int ww = 63 - __builtin_clzll(lower);
            return (ww << 6) + 63 - __builtin_clzll(bits_[s][ww]);
        }
        const int w = idx >> 6;
        const int off = (idx & 63) + 1;
        const uint64_t m = off >= 64 ? 0ull : (bits_[s][w] & (~0ull << off));
        if (m) return (w << 6) + __builtin_ctzll(m);
        const uint64_t higher =
            (w + 1 >= (cap_ticks_ >> 6)) ? 0ull : (summary_[s] & ~((1ull << (w + 1)) - 1ull));
        if (higher == 0) return -1;
        const int ww = __builtin_ctzll(higher);
        return (ww << 6) + __builtin_ctzll(bits_[s][ww]);
    }

    void attach_tail(int n, int s, int lv) noexcept {
        Level& level = levels_[s][lv];
        Node& nd = nodes_[n];
        nd.level = static_cast<int16_t>(lv);
        nd.used = 1;
        nd.prev = level.tail;
        nd.next = -1;
        if (level.tail >= 0)
            nodes_[level.tail].next = n;
        else
            level.head = n;
        level.tail = n;
        level.qty += nd.qty;
        ++level.count;
        resting_[s] += nd.qty;
        ++live_;
    }

    // Removes the node from its price queue and frees the level when empty.
    // Keeps the node and id entry for a subsequent attach_tail.
    void detach_level(int n) noexcept {
        Node& nd = nodes_[n];
        const int s = side_slot(nd.side);
        const int lv = nd.level;
        Level& level = levels_[s][lv];
        if (nd.prev >= 0)
            nodes_[nd.prev].next = nd.next;
        else
            level.head = nd.next;
        if (nd.next >= 0)
            nodes_[nd.next].prev = nd.prev;
        else
            level.tail = nd.prev;
        level.qty -= nd.qty;
        --level.count;
        resting_[s] -= nd.qty;
        --live_;
        if (level.count <= 0) {
            int idx = 0;
            if (price_index(level.px, idx)) release_level(s, lv, idx);
        }
        nd.prev = -1;
        nd.next = -1;
        nd.used = 0;
    }

    void release_node(int n) noexcept {
        Node& nd = nodes_[n];
        nd = Node{};
        nd.next = free_node_;
        free_node_ = n;
    }

    // Clears up to the supplied bounds. `clear()` passes the active soft caps;
    // `set_caps()` passes the union of old and new caps so shrinking or growing
    // never revives stale rows.
    void clear_storage(int ticks, int orders, int levels) noexcept {
        for (int s = 0; s < 2; ++s) {
            for (int i = 0; i < ticks; ++i) slot_[s][i] = -1;
            std::memset(bits_[s], 0, sizeof(bits_[s]));
            summary_[s] = 0;
            nlevels_[s] = 0;
            for (int i = 0; i < levels; ++i) {
                Level& lv = levels_[s][i];
                lv = Level{};
                lv.free_next = i + 1 < levels ? i + 1 : -1;
            }
            free_level_[s] = levels > 0 ? 0 : -1;
            resting_[s] = 0;
        }
        for (int i = 0; i < orders; ++i) {
            nodes_[i] = Node{};
            nodes_[i].next = i + 1 < orders ? i + 1 : -1;
        }
        free_node_ = orders > 0 ? 0 : -1;
        live_ = 0;
        for (int i = 0; i < kIdSlots; ++i) id_bucket_[i] = -1;
        seq_ = 0;
        snap_seq_ = 0;
    }

    void remove_node(int n) noexcept {
        Node& nd = nodes_[n];
        detach_level(n);
        id_del(nd.id);
        release_node(n);
    }

    int cap_ticks_{Ticks};
    int cap_orders_{Orders};
    int cap_levels_{Levels};
    alignas(kCacheLine) uint64_t bits_[2][kWords]{};
    uint64_t summary_[2]{};
    int16_t slot_[2][kTicks];
    int16_t free_level_[2]{-1, -1};
    int32_t nlevels_[2]{};
    int64_t resting_[2]{};
    Level levels_[2][kLevels]{};
    Node nodes_[kOrders]{};
    int free_node_{-1};
    int live_{0};
    uint64_t seq_{0};

    int32_t id_bucket_[kIdSlots]{};

    int64_t tick_size_{1};
    int64_t base_tick_{0};
    int64_t hi_tick_{0};
    bool window_set_{false};
    uint64_t snap_seq_{0};
};

}  // namespace pitlane
