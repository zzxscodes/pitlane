#pragma once

// Queue-aware passive execution.
//
// A maker order is only as good as its place in the book. Trades consume the
// quantity in front of it, a cancel does not move it forward, and a queue that
// never shrinks is an order that never fills. This helper answers one question
// for a resting order: hold, reprice toward the touch, or cancel.
//
// The decision uses the strategy-local L3 book when the order is part of it
// (paper, replay, simulated venue), where OrderBook::ahead walks the price
// queue. The pure overload takes the same numbers directly, so a live strategy
// that reconstructs its queue estimate from trades can reuse the rule.
//
// Integer only, no allocation, no locks, no exceptions. Repricing never
// crosses the opposite touch and never gives up the minimum edge, so a
// decision can be turned into a cancel/replace without another risk check for
// price sanity.

#include "pitlane/book/orderbook.hpp"

#include <cstdint>

namespace pitlane {

enum class QueueMove : uint8_t { Hold = 1, Reprice = 2, Cancel = 3 };

struct QueueCfg {
    int64_t tick{1};           // price unit
    int64_t join_ticks{1};     // reprice this many ticks in front of the current touch
    int64_t min_edge_ticks{0}; // keep at least this many ticks to the opposite touch
    int64_t adverse_ticks{1};  // cancel when the touch moved this far away; 0 disables
    int64_t max_ahead{0};      // cancel/reprice above this queue; 0 disables
    int64_t max_ahead_ppm{0};  // queue/ahead ratio in ppm of leaves; 0 disables
};

struct QueueView {
    int64_t ahead{0};  // visible quantity in front of our order
    int64_t leaves{0}; // our remaining quantity
    int64_t bid{0};
    int64_t ask{0};
    int64_t bid_qty{0};
    int64_t ask_qty{0};
};

struct QueuePlan {
    QueueMove move{QueueMove::Hold};
    int64_t px{0};    // reprice target when move == Reprice
    int64_t ahead{0}; // queue ahead seen by the decision
};

inline int64_t queue_scale(int64_t v, int64_t k) noexcept {
    if (v <= 0 || k <= 0)
        return 0;
    if (v > INT64_MAX / k)
        return INT64_MAX;
    return v * k;
}

inline bool queue_over(const QueueView& v, const QueueCfg& cfg) noexcept {
    if (cfg.max_ahead > 0 && v.ahead >= cfg.max_ahead)
        return true;
    if (cfg.max_ahead_ppm > 0 && v.leaves > 0) {
        const int64_t scaled = queue_scale(v.ahead, 1000000);
        if (scaled > queue_scale(v.leaves, cfg.max_ahead_ppm))
            return true;
    }
    return false;
}

// Decide for one side and price. A negative ahead (order not known) holds.
inline QueuePlan queue_plan(uint8_t side, int64_t px, const QueueView& v, const QueueCfg& cfg) noexcept {
    QueuePlan out{};
    out.ahead = v.ahead;
    out.px = px;
    if (side != 1 && side != 2)
        return out;
    if (px <= 0 || cfg.tick <= 0)
        return out;
    if (v.bid <= 0 || v.ask <= 0)
        return out;
    if (v.ahead < 0)
        return out;

    const bool buy = side == 1;
    const int64_t touch = buy ? v.bid : v.ask;
    const int64_t far = buy ? v.ask : v.bid;
    const int64_t reserve = cfg.min_edge_ticks > 0 ? queue_scale(cfg.min_edge_ticks, cfg.tick) : cfg.tick;

    // The market left our price behind: a resting buy above the best bid (or a
    // sell below the best ask) is no longer at the touch and is unlikely to
    // fill. adverse_ticks == 0 keeps the check off for strategies that hold.
    if (cfg.adverse_ticks > 0) {
        const int64_t gap = buy ? (px - touch) : (touch - px);
        if (gap > 0 && gap >= queue_scale(cfg.adverse_ticks, cfg.tick)) {
            out.move = QueueMove::Cancel;
            return out;
        }
    }

    // The order would cross, or has no edge left. Hand it back to the caller.
    const int64_t edge = buy ? (far - px) : (px - far);
    if (edge <= 0) {
        out.move = QueueMove::Cancel;
        return out;
    }
    if (edge < reserve) {
        out.move = QueueMove::Cancel;
        return out;
    }

    if (!queue_over(v, cfg))
        return out;

    // Improve toward the touch, but never cross and never give up the edge.
    int64_t target = 0;
    if (buy) {
        int64_t step = queue_scale(cfg.join_ticks, cfg.tick);
        if (touch > INT64_MAX - step)
            step = INT64_MAX - touch;
        target = touch + step;
        const int64_t cap = far - reserve;
        if (target > cap)
            target = cap;
        if (target < touch)
            target = touch;
    } else {
        int64_t step = queue_scale(cfg.join_ticks, cfg.tick);
        if (touch < INT64_MIN + step)
            step = touch - INT64_MIN;
        target = touch - step;
        const int64_t cap = far + reserve;
        if (target < cap)
            target = cap;
        if (target > touch)
            target = touch;
    }
    if (target <= 0 || target == px) {
        out.move = QueueMove::Cancel;
        return out;
    }
    out.move = QueueMove::Reprice;
    out.px = target;
    return out;
}

// Book overload. Uses OrderBook::ahead for the true queue in front of this
// order. Returns Hold when the order is not on the book.
template <class Book>
QueuePlan queue_plan(const Book& book, uint64_t id, const QueueCfg& cfg) noexcept {
    QueuePlan out{};
    BookOrderView ov{};
    if (!book.order(id, ov))
        return out;
    QueueView v{};
    v.ahead = ov.ahead;
    v.leaves = ov.qty;
    int64_t qty = 0;
    if (book.best(1, v.bid, qty))
        v.bid_qty = qty;
    if (book.best(2, v.ask, qty))
        v.ask_qty = qty;
    return queue_plan(ov.side, ov.px, v, cfg);
}

} // namespace pitlane
