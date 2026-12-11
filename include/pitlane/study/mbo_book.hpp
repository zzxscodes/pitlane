#pragma once

#include "pitlane/book/orderbook.hpp"
#include "pitlane/desk/wire.hpp"

namespace pitlane {

// Maps one shared-memory MBO note onto the price-time book message.
inline BookEvent mbo_event(const MboNote& m) noexcept {
    BookEvent e{};
    e.id = m.id;
    e.px = m.px;
    e.qty = m.qty;
    e.ts_us = m.stamp_us;
    e.side = m.side;
    e.act = m.act;
    return e;
}

// Applies one note under its per-instrument sequence. False means the note was
// rejected or the sequence had a gap; reload this instrument's snapshot before
// applying any later note.
template <class Book>
inline bool mbo_apply(Book& book, SeqWatch& watch, const MboNote& m) noexcept {
    return book.apply_ordered(m.seq, mbo_event(m), watch);
}

}  // namespace pitlane
