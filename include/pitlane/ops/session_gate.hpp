#pragma once

// Pre-trade session gate.
//
// The venue, not the console, decides whether an order is acceptable; this gate
// only refuses the tickets that the venue would certainly reject, and it names
// the reason in the operator's language. It is deliberately narrow:
//
//   * a cancel is always allowed, because pulling risk must never be blocked;
//   * an instrument without a frame is allowed, because this build does not
//     model every venue;
//   * outside continuous trading a limit price is required, because there is no
//     opposing touch to quote against;
//   * a call auction is allowed, and reported as such so the ticket can show
//     which phase it will participate in.
//
// Nothing here reads a clock or allocates. The caller passes the second of its
// own day, which is what makes a replay behave exactly like a live run.

#include "pitlane/book/session_frame.hpp"
#include "pitlane/ops/policy.hpp"
#include "pitlane/ops/session_board.hpp"

#include <cstdint>
#include <cstdio>

namespace pitlane {

enum : int32_t {
    kSessionOk = 0,
    kSessionClosed = 1,     ///< no span covers this second
    kSessionBreak = 2,      ///< lunch or an intraday break
    kSessionPreOpen = 3,    ///< between the auction print and the bell
    kSessionNoCancel = 4,   ///< cancels refused (reported, never used for entry)
    kSessionNeedsPrice = 5, ///< open phase that only takes a priced limit order
    kSessionMatching = 6,   ///< call-auction matching window: no new orders
    kSessionUnknown = 7,    ///< the frame could not be read
};

inline const char* session_code_name(int32_t code) noexcept {
    switch (code) {
    case kSessionOk:
        return "ok";
    case kSessionClosed:
        return "closed";
    case kSessionBreak:
        return "break";
    case kSessionPreOpen:
        return "pre_open";
    case kSessionNoCancel:
        return "no_cancel";
    case kSessionNeedsPrice:
        return "need_price";
    case kSessionMatching:
        return "matching";
    case kSessionUnknown:
        return "unknown";
    }
    return "unknown";
}

struct SessionVerdict {
    int32_t code{kSessionOk};
    PhaseKind kind{PhaseKind::Closed};
    uint8_t order{0};
    uint8_t cancel{0};
    uint8_t known{0};
    uint8_t modelled{0};
    int32_t sec_of_day{0};
    int32_t next_begin_sec{-1};
    char id[24]{};

    bool ok() const noexcept { return code == kSessionOk; }

    // Writes a short operator-facing reason, e.g.
    // "closed: astock next 09:15:00". Returns the written length.
    int text(char* out, int cap) const noexcept {
        if (!out || cap <= 0)
            return 0;
        if (code == kSessionOk) {
            const int n = std::snprintf(out, static_cast<std::size_t>(cap), "%s", phase_kind_name(kind));
            return n < 0 ? 0 : (n < cap ? n : cap - 1);
        }
        const char* what = session_code_name(code);
        int n = 0;
        if (next_begin_sec >= 0 && id[0]) {
            n = std::snprintf(out, static_cast<std::size_t>(cap), "%s: %s next %02d:%02d:%02d", what, id,
                              next_begin_sec / 3600, (next_begin_sec / 60) % 60, next_begin_sec % 60);
        } else if (id[0]) {
            n = std::snprintf(out, static_cast<std::size_t>(cap), "%s: %s", what, id);
        } else {
            n = std::snprintf(out, static_cast<std::size_t>(cap), "%s", what);
        }
        return n < 0 ? 0 : (n < cap ? n : cap - 1);
    }
};

// Evaluates one entry. `px_mode` is the console's price mode: 1 is a market
// order and the rest resolve to a real limit price before they reach the venue
// (0 takes the opposite touch, 2 the opponent best, 3 our own best, and a ticket
// with a price uses it). A market order has no price to protect it, so a call
// auction and the after-hours tail refuse it while a limit at the touch passes.
inline SessionVerdict session_check_entry(const SessionBook& book, const char* id, int32_t sec, uint8_t px_mode,
                                          const OpsPolicy& pol) noexcept {
    SessionVerdict v{};
    v.sec_of_day = sec;
    v.code = kSessionOk;
    if (!pol.session_gate || !id || !id[0])
        return v;
    SessionPhaseView p{};
    if (!book.phase(id, sec, p)) {
        // No row for this profile: nothing to gate on.
        std::snprintf(v.id, sizeof v.id, "%s", id && id[0] ? id : "");
        return v;
    }
    std::snprintf(v.id, sizeof v.id, "%s", p.id);
    v.kind = p.kind;
    v.order = p.order;
    v.cancel = p.cancel;
    v.known = p.known;
    v.modelled = p.modelled;
    v.next_begin_sec = p.next_begin_sec;
    if (!p.known) {
        v.code = kSessionClosed;
        return v;
    }
    switch (p.kind) {
    case PhaseKind::Continuous:
        return v;
    case PhaseKind::Auction:
    case PhaseKind::AuctionNoCancel:
    case PhaseKind::CloseAuction:
    case PhaseKind::AfterHours:
        // Call auctions and the fixed-price tail accept only a priced limit
        // order; market and best-price modes are refused by the venues. A limit
        // at the touch still works, because the ticket resolves it to a price.
        if (px_mode != 0 && pol.session_auction_price)
            v.code = kSessionNeedsPrice;
        return v;
    case PhaseKind::AuctionMatch:
        v.code = kSessionMatching;
        return v;
    case PhaseKind::PreOpen:
        v.code = kSessionPreOpen;
        return v;
    case PhaseKind::Break:
        v.code = kSessionBreak;
        return v;
    case PhaseKind::Closed:
        v.code = kSessionClosed;
        return v;
    }
    v.code = kSessionClosed;
    return v;
}

} // namespace pitlane
