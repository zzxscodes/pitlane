#pragma once

#include "pitlane/desk/types.hpp"

#include <cstdint>

namespace pitlane {

// Aligns one local order with counter fills. The same venue fill id is applied once.
// Quantity past a live order is reported and is not added to the filled quantity.
// A fill that arrives before the order size is known is held, then applied ahead of
// a cancel that was also waiting. A fill that arrives after a cancel or an expiry
// is booked when it still fits; anything that cannot be placed is marked for review.

enum class ReconKind : uint8_t { Ack = 1, Fill = 2, Over = 3, Dup = 4, Cancel = 5, Review = 6 };

struct ReconEvent {
    ReconKind kind{ReconKind::Ack};
    int64_t qty{0};
    int64_t px{0};
    uint64_t venue_id{0};
};

struct BookOrder {
    uint64_t tag{0};
    int64_t qty{0};
    int64_t filled{0};
    int64_t over{0};
    Phase phase{Phase::None};
    uint8_t known{0};
    uint8_t review{0};      // 1 when a report could not be placed
    uint8_t hold_fill{0};   // one fill arrived before the order size was known
    uint8_t hold_cancel{0}; // a cancel arrived before the order was known
    int64_t hold_qty{0};
    int64_t hold_px{0};
    uint64_t hold_id{0};
};

inline int recon_emit(ReconEvent* out, int cap, int n, ReconKind kind, int64_t qty, int64_t px,
                      uint64_t id) noexcept {
    if (!out || n < 0 || n >= cap) return -1;
    out[n] = ReconEvent{kind, qty, px, id};
    return n + 1;
}

// Books one fill onto an order that is already known. A cancel or expiry that
// landed first still accepts a fill that fits in the original size.
inline int recon_apply_qty(BookOrder& order, int64_t qty, int64_t px, uint64_t id, ReconEvent* out, int cap,
                           int n) noexcept {
    const bool closed = order.phase == Phase::Cancelled || order.phase == Phase::Expired;
    if (order.phase == Phase::Filled || order.phase == Phase::Denied) {
        order.review = 1;
        order.over += qty;
        return recon_emit(out, cap, n, ReconKind::Over, qty, px, id);
    }
    if (closed) {
        const int64_t room = order.qty > order.filled ? order.qty - order.filled : 0;
        if (qty > room) {
            order.review = 1;
            return recon_emit(out, cap, n, ReconKind::Review, qty, px, id);
        }
    }
    const int64_t room = order.qty > order.filled ? order.qty - order.filled : 0;
    const int64_t take = qty < room ? qty : room;
    const int64_t extra = qty - take;
    if (take > 0) {
        order.filled += take;
        if (closed) {
            if (order.filled == order.qty) order.phase = Phase::Filled;
        } else if (order.phase != Phase::PullWait) {
            order.phase = order.filled == order.qty ? Phase::Filled : Phase::Partial;
        } else if (order.filled == order.qty) {
            order.phase = Phase::Filled;
        }
        n = recon_emit(out, cap, n, ReconKind::Fill, take, px, id);
        if (n < 0) return -1;
    }
    if (extra > 0) {
        order.over += extra;
        n = recon_emit(out, cap, n, ReconKind::Over, extra, px, id);
    }
    return n;
}

template <int Cap>
class SeenIds {
public:
    static_assert(Cap >= 2 && Cap <= 128, "seen");

    int remember(uint64_t id) noexcept {
        if (id == 0) return -1;
        for (int i = 0; i < n_; ++i) {
            if (id_[i] == id) return 0;
        }
        if (n_ >= Cap) return -1;
        id_[n_++] = id;
        return 1;
    }

private:
    uint64_t id_[Cap]{};
    int n_{0};
};

template <int Cap>
inline int recon_fill(BookOrder& order, SeenIds<Cap>& seen, uint64_t venue_id, int64_t qty, int64_t px, int64_t size,
                      ReconEvent* out, int cap) noexcept {
    if (!out || cap <= 0 || qty <= 0 || px <= 0) return -1;
    if (order.known || size > 0) {
        int need = order.known ? 2 : 3;
        if (order.hold_fill) need += 2;
        if (order.hold_cancel) need += 1;
        if (cap < need) return -1;
    }
    const int mark = seen.remember(venue_id);
    if (mark == 0) {
        out[0] = ReconEvent{ReconKind::Dup, qty, px, venue_id};
        return 1;
    }
    if (mark < 0) return -1;
    // The size is not known yet. Keep this one fill and apply it once a later
    // report names the order. A second fill cannot be sequenced, so it is marked.
    if (!order.known && size <= 0) {
        if (order.hold_fill) {
            order.review = 1;
            out[0] = ReconEvent{ReconKind::Review, qty, px, venue_id};
            return 1;
        }
        order.hold_fill = 1;
        order.hold_qty = qty;
        order.hold_px = px;
        order.hold_id = venue_id;
        return 0;
    }
    int n = 0;
    if (!order.known) {
        order.qty = size;
        order.known = 1;
        order.phase = Phase::Working;
        n = recon_emit(out, cap, n, ReconKind::Ack, size, 0, venue_id);
        if (n < 0) return -1;
    }
    if (order.hold_fill) {
        const int64_t hq = order.hold_qty;
        const int64_t hp = order.hold_px;
        const uint64_t hid = order.hold_id;
        order.hold_fill = 0;
        order.hold_qty = 0;
        order.hold_px = 0;
        order.hold_id = 0;
        n = recon_apply_qty(order, hq, hp, hid, out, cap, n);
        if (n < 0) return -1;
    }
    n = recon_apply_qty(order, qty, px, venue_id, out, cap, n);
    if (n < 0) return -1;
    if (order.hold_cancel) {
        order.hold_cancel = 0;
        if (order.phase != Phase::Filled && order.phase != Phase::Denied && order.phase != Phase::Cancelled &&
            order.phase != Phase::Expired) {
            const int64_t left = order.qty > order.filled ? order.qty - order.filled : 0;
            order.phase = Phase::Cancelled;
            n = recon_emit(out, cap, n, ReconKind::Cancel, left, 0, 0);
        }
    }
    return n;
}

inline bool recon_cancel(BookOrder& order, ReconEvent& out) noexcept {
    if (!order.known) {
        // Remember the cancel. The fill that names the order is applied first.
        order.hold_cancel = 1;
        out = ReconEvent{ReconKind::Cancel, 0, 0, 0};
        return true;
    }
    if (order.phase == Phase::Filled || order.phase == Phase::Cancelled || order.phase == Phase::Denied ||
        order.phase == Phase::Expired) {
        return false;
    }
    order.phase = Phase::Cancelled;
    out = ReconEvent{ReconKind::Cancel, order.qty - order.filled, 0, 0};
    return true;
}

// Partial cancel residual. qty is the cancelled size. Fail-closed: bad qty or terminal phase leaves order unchanged.
// Under PullWait a late fill path remains recon_fill (stays PullWait until fully filled).
inline bool recon_cancel_qty(BookOrder& order, int64_t qty, ReconEvent& out) noexcept {
    if (!order.known || qty <= 0) return false;
    if (order.phase == Phase::Filled || order.phase == Phase::Cancelled || order.phase == Phase::Denied ||
        order.phase == Phase::Expired) {
        return false;
    }
    const int64_t left = order.qty > order.filled ? order.qty - order.filled : 0;
    if (qty > left) return false;
    order.qty -= qty;
    if (order.qty == order.filled) {
        order.phase = Phase::Cancelled;
    } else if (order.phase == Phase::PullWait) {
        order.phase = order.filled > 0 ? Phase::Partial : Phase::Working;
    } else if (order.filled > 0) {
        order.phase = Phase::Partial;
    } else {
        order.phase = Phase::Working;
    }
    out = ReconEvent{ReconKind::Cancel, qty, 0, 0};
    return true;
}

}  // namespace pitlane
