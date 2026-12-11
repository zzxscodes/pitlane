#pragma once

// Snapshot order book: fixed ten rungs per side. A source with fewer levels
// leaves the tail at zero. Each snapshot fully overwrites the book; "incremental"
// here means comparing rung by rung against the previous frame and only counting
// changed levels, while the exchange timestamp orders frames and forces a full
// rebuild on rollback or a long gap (fail-closed, no guessing).
//
// All state is fixed-size, allocation-free, and lock-free at the writer. The
// market-data thread is the single writer; readers use copy() for a consistent
// snapshot.

#include "md_types.hpp"

#include <cstdint>

namespace pitlane {

enum DepthEvent : uint8_t {
    kDepthOk = 0,
    kDepthCrossed = 1,
    kDepthStale = 2, // timestamp rollback or gap over max_gap_us
    kDepthRebuilt = 3,
    kDepthNoQuote = 4
};

inline const char* depth_event_name(uint8_t e) noexcept {
    switch (e) {
        case kDepthCrossed: return "crossed";
        case kDepthStale: return "stale";
        case kDepthRebuilt: return "rebuilt";
        case kDepthNoQuote: return "no_quote";
        default: return "ok";
    }
}

struct BookStats {
    uint64_t snaps{0};
    uint64_t updates{0}; // total changed rungs
    uint64_t inserts{0};
    uint64_t deletes{0};
    uint64_t rebuilds{0};
    uint64_t stale{0};
    uint64_t crossed{0};
    uint64_t dropped{0};
};

struct BookView {
    uint32_t name{0};
    uint8_t status{kBookNoQuote};
    uint8_t n_bid{0};
    uint8_t n_ask{0};
    uint8_t pad{0};
    int64_t exch_us{0};
    int64_t last_px{0};
    int64_t upper_limit{0};
    int64_t lower_limit{0};
    int64_t pre_close{0};
    BookLevel bid[kBookLevels]{};
    BookLevel ask[kBookLevels]{};
};

class DepthBook {
public:
    DepthBook() noexcept = default;
    // A zero max_gap_us checks only for timestamp rollback; otherwise a gap
    // between consecutive snapshots beyond it also counts as stale.
    explicit DepthBook(int64_t max_gap_us) noexcept : max_gap_us_(max_gap_us) {}

    void bind(uint32_t name) noexcept { name_ = name; }
    uint32_t name() const noexcept { return name_; }

    void clear() noexcept {
        for (int i = 0; i < kBookLevels; ++i) {
            bid_[i] = BookLevel{};
            ask_[i] = BookLevel{};
        }
        nb_ = 0;
        na_ = 0;
        last_us_ = 0;
        last_px_ = 0;
        upper_ = 0;
        lower_ = 0;
        pre_close_ = 0;
        status_ = kBookNoQuote;
        stats_ = BookStats{};
    }

    // Apply one snapshot. The event is written to *ev when non-null. Returns
    // false when the frame is dropped.
    bool apply(const DepthSnap& s, DepthEvent* ev = nullptr) noexcept {
        DepthEvent e = kDepthOk;
        if (s.name == 0 || s.exch_us <= 0) {
            ++stats_.dropped;
            if (ev) *ev = kDepthStale;
            return false;
        }

        bool stale = false;
        if (last_us_ != 0 && s.exch_us < last_us_) stale = true;
        if (!stale && last_us_ != 0 && max_gap_us_ > 0 && s.exch_us - last_us_ > max_gap_us_) stale = true;

        ++stats_.snaps;
        if (stale) {
            // Out of order or long gap: rebuild the whole book and count every
            // rung change as deletes/inserts.
            ++stats_.stale;
            rebuild(s);
            e = kDepthStale;
            if (ev) *ev = e;
            return true;
        }

        const int nb = s.n_bid < kBookLevels ? s.n_bid : kBookLevels;
        const int na = s.n_ask < kBookLevels ? s.n_ask : kBookLevels;
        diff(s, true, nb_);
        diff(s, false, na_);
        nb_ = nb;
        na_ = na;
        for (int i = 0; i < kBookLevels; ++i) {
            bid_[i] = i < nb ? s.bid[i] : BookLevel{};
            ask_[i] = i < na ? s.ask[i] : BookLevel{};
        }
        last_us_ = s.exch_us;
        last_px_ = s.last_px > 0 ? s.last_px : last_px_;
        upper_ = s.upper_limit;
        lower_ = s.lower_limit;
        if (s.pre_close > 0) pre_close_ = s.pre_close;
        status_ = s.status;

        if (s.crossed) {
            ++stats_.crossed;
            e = kDepthCrossed;
        } else if (nb_ == 0 && na_ == 0) {
            e = kDepthNoQuote;
        }
        if (ev) *ev = e;
        return true;
    }

    // Force a full rebuild: clear then write the current snapshot.
    void rebuild(const DepthSnap& s) noexcept {
        ++stats_.rebuilds;
        for (int i = 0; i < kBookLevels; ++i) {
            bid_[i] = BookLevel{};
            ask_[i] = BookLevel{};
        }
        nb_ = 0;
        na_ = 0;
        const int nb = s.n_bid < kBookLevels ? s.n_bid : kBookLevels;
        const int na = s.n_ask < kBookLevels ? s.n_ask : kBookLevels;
        for (int i = 0; i < nb; ++i) bid_[nb_++] = s.bid[i];
        for (int i = 0; i < na; ++i) ask_[na_++] = s.ask[i];
        stats_.inserts += static_cast<uint64_t>(nb_ + na_);
        last_us_ = s.exch_us;
        last_px_ = s.last_px;
        upper_ = s.upper_limit;
        lower_ = s.lower_limit;
        if (s.pre_close > 0) pre_close_ = s.pre_close;
        status_ = s.status;
    }

    bool best(BookLevel& bid, BookLevel& ask) const noexcept {
        bid = nb_ > 0 ? bid_[0] : BookLevel{};
        ask = na_ > 0 ? ask_[0] : BookLevel{};
        return nb_ > 0 && na_ > 0;
    }

    bool level(uint8_t side, int i, BookLevel& out) const noexcept {
        const BookLevel* row = side == 1 ? bid_ : (side == 2 ? ask_ : nullptr);
        const int n = side == 1 ? nb_ : (side == 2 ? na_ : 0);
        if (!row || i < 0 || i >= n) return false;
        out = row[i];
        return true;
    }

    int count(uint8_t side) const noexcept { return side == 1 ? nb_ : (side == 2 ? na_ : 0); }

    int64_t price_at(uint8_t side, int i) const noexcept {
        BookLevel l{};
        return level(side, i, l) ? l.px : 0;
    }

    // Order-book imbalance (bid1 qty - ask1 qty) / (bid1 qty + ask1 qty), ppm.
    int64_t imbalance_ppm() const noexcept {
        const int64_t bq = nb_ > 0 ? bid_[0].qty : 0;
        const int64_t aq = na_ > 0 ? ask_[0].qty : 0;
        const int64_t sum = bq + aq;
        return sum > 0 ? (bq - aq) * 1000000 / sum : 0;
    }

    void copy(BookView& out) const noexcept {
        out = BookView{};
        out.name = name_;
        out.n_bid = static_cast<uint8_t>(nb_);
        out.n_ask = static_cast<uint8_t>(na_);
        out.exch_us = last_us_;
        out.last_px = last_px_;
        out.upper_limit = upper_;
        out.lower_limit = lower_;
        out.pre_close = pre_close_;
        out.status = status_;
        for (int i = 0; i < kBookLevels; ++i) {
            out.bid[i] = bid_[i];
            out.ask[i] = ask_[i];
        }
    }

    const BookStats& stats() const noexcept { return stats_; }
    int64_t last_us() const noexcept { return last_us_; }
    uint8_t status() const noexcept { return status_; }

private:
    // Compare one side with the previous frame: a new rung is an insert, a
    // vanished rung a delete, and a same-price quantity change an update.
    void diff(const DepthSnap& s, bool is_bid, int old_n) noexcept {
        const BookLevel* old_row = is_bid ? bid_ : ask_;
        const BookLevel* new_row = is_bid ? s.bid : s.ask;
        const int new_n = is_bid ? s.n_bid : s.n_ask;
        int i = 0;
        int j = 0;
        while (i < old_n || j < new_n) {
            if (i >= old_n) {
                ++stats_.inserts;
                ++stats_.updates;
                ++j;
            } else if (j >= new_n) {
                ++stats_.deletes;
                ++stats_.updates;
                ++i;
            } else if (old_row[i].px == new_row[j].px) {
                if (old_row[i].qty != new_row[j].qty) ++stats_.updates;
                ++i;
                ++j;
            } else if (old_row[i].px > new_row[j].px) {
                ++stats_.deletes;
                ++stats_.updates;
                ++i;
            } else {
                ++stats_.inserts;
                ++stats_.updates;
                ++j;
            }
        }
    }

    BookLevel bid_[kBookLevels]{};
    BookLevel ask_[kBookLevels]{};
    uint32_t name_{0};
    int nb_{0};
    int na_{0};
    int64_t last_us_{0};
    int64_t last_px_{0};
    int64_t upper_{0};
    int64_t lower_{0};
    int64_t pre_close_{0};
    int64_t max_gap_us_{5000000};
    uint8_t status_{kBookNoQuote};
    BookStats stats_{};
};

// Multi-instrument books. Instruments are keyed by the id InstMap assigns,
// capped at 1024 to match the catalog capacity. The id indexes a slot directly,
// so lookup is O(1).
class BookSet {
public:
    static constexpr int kNames = 1024;
    // InstMap ids start at 1 and never exceed kNames; the slot array is
    // addressed directly by id.
    static constexpr int kSlots = kNames + 1;

    DepthBook* find(uint32_t name) noexcept {
        if (name >= static_cast<uint32_t>(kSlots)) return nullptr;
        const uint32_t s = slot_[name];
        return s ? &books_[s - 1] : nullptr;
    }

    const DepthBook* find(uint32_t name) const noexcept {
        if (name >= static_cast<uint32_t>(kSlots)) return nullptr;
        const uint32_t s = slot_[name];
        return s ? &books_[s - 1] : nullptr;
    }

    DepthBook* ensure(uint32_t name) noexcept {
        if (DepthBook* b = find(name)) return b;
        if (name == 0 || name >= static_cast<uint32_t>(kSlots) || n_ >= kNames) return nullptr;
        books_[n_].bind(name);
        names_[n_] = name;
        slot_[name] = static_cast<uint32_t>(n_ + 1);
        return &books_[n_++];
    }

    int count() const noexcept { return n_; }
    uint32_t name_at(int i) const noexcept { return i >= 0 && i < n_ ? names_[i] : 0; }
    DepthBook& at(int i) noexcept { return books_[i]; }
    const DepthBook& at(int i) const noexcept { return books_[i]; }

private:
    uint32_t names_[kNames]{};
    uint32_t slot_[kSlots]{}; // name -> 1-based book index, 0 means absent
    DepthBook books_[kNames]{};
    int n_{0};
};

} // namespace pitlane
