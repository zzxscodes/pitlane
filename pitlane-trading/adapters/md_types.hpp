#pragma once

// Gateway-neutral market-data types. Adapters decode their vendor fields into
// these fixed-point structs so the order book, fanout, collector role, and
// console do not depend on any one venue's SDK or naming.
//
// Prices are scaled by 1e4, quantities are integer lots/contracts; every
// function is allocation-free, exception-free, and never reads the wall clock.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace pitlane {

// A source may provide fewer raw levels than the console's ten-rung book.
inline constexpr int kRawLevels = 5;
inline constexpr int kBookLevels = 10;

// Raw snapshot fields as delivered by an adapter. An invalid price is encoded
// as a non-positive value or a very large sentinel; decode_depth_snap turns
// either into 0 and drops the level.
struct RawFrame {
    char instrument[32]{};
    char exchange[16]{};
    char trading_day[9]{};
    char action_day[9]{};
    char update_time[9]{};
    int32_t update_ms{0};
    double last_px{0};
    double pre_settle{0};
    double pre_close{0};
    double open_px{0};
    double high_px{0};
    double low_px{0};
    double volume{0};
    double turnover{0};
    double open_interest{0};
    double upper_limit{0};
    double lower_limit{0};
    double bid_px[kRawLevels]{};
    double bid_qty[kRawLevels]{};
    double ask_px[kRawLevels]{};
    double ask_qty[kRawLevels]{};
};

struct BookLevel {
    int64_t px{0};
    int64_t qty{0};
};

enum BookStatus : uint8_t {
    kBookNoQuote = 0,   // no valid bid/ask (pre-open, halted, or before auction)
    kBookTrading = 1,   // continuous trading
    kBookLimitUp = 2,   // last price at the upper limit
    kBookLimitDown = 3, // last price at the lower limit
    kBookAuction = 4    // quotes present but last price is 0 -> auction
};

struct DepthSnap {
    uint32_t name{0};
    uint32_t seq{0};
    uint8_t status{kBookNoQuote};
    uint8_t n_bid{0};
    uint8_t n_ask{0};
    uint8_t crossed{0};
    int64_t exch_us{0};
    int64_t local_us{0};
    int64_t last_px{0};
    int64_t last_qty{0};
    int64_t volume{0};
    int64_t turnover{0};
    int64_t open_interest{0};
    int64_t pre_close{0};
    int64_t open_px{0};
    int64_t high_px{0};
    int64_t low_px{0};
    int64_t upper_limit{0};
    int64_t lower_limit{0};
    BookLevel bid[kBookLevels]{};
    BookLevel ask[kBookLevels]{};
};

// A reconstructed print. It is derived from the cumulative-volume delta between
// two consecutive snapshots; one delta may merge several real trades.
struct PrintEvent {
    uint32_t name{0};
    int64_t exch_us{0};
    int64_t px{0};
    int64_t qty{0};
    int64_t volume{0};    // cumulative volume
    int64_t turnover{0};  // cumulative turnover
    uint8_t aggressor{0}; // 1 buy-aggressive, 2 sell-aggressive, 0 unknown
    uint8_t last{0};      // 1 for the instrument's final snapshot of the day
};

inline bool md_valid_px(double x) noexcept {
    return x > 0.0 && x < 1e15;
}

// Round a price scaled by 1e4 to a fixed-point integer. Invalid values return 0.
inline int64_t md_px(double x) noexcept {
    if (!md_valid_px(x)) return 0;
    return static_cast<int64_t>(x * 10000.0 + 0.5);
}

// HH:MM:SS plus milliseconds to microseconds since midnight. Empty or invalid
// values return 0.
inline int64_t md_time_us(const char* hhmmss, int ms) noexcept {
    if (!hhmmss) return 0;
    int h = 0, m = 0, s = 0;
    if (std::strlen(hhmmss) >= 8) {
        h = (hhmmss[0] - '0') * 10 + (hhmmss[1] - '0');
        m = (hhmmss[3] - '0') * 10 + (hhmmss[4] - '0');
        s = (hhmmss[6] - '0') * 10 + (hhmmss[7] - '0');
    }
    if (h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 59) return 0;
    if (ms < 0) ms = 0;
    if (ms > 999) ms = 999;
    return (static_cast<int64_t>(h) * 3600 + m * 60 + s) * 1000000ll + static_cast<int64_t>(ms) * 1000ll;
}

inline const char* book_status_name(uint8_t s) noexcept {
    switch (s) {
        case kBookTrading: return "trading";
        case kBookLimitUp: return "limit_up";
        case kBookLimitDown: return "limit_down";
        case kBookAuction: return "auction";
        default: return "no_quote";
    }
}

// Instrument code to stable id (FNV-1a 32-bit, skipped 0). Used only for internal
// indexing; an adapter aligns it with InstMap before publishing.
inline uint32_t md_name_hash(const char* instrument) noexcept {
    uint32_t h = 2166136261u;
    for (const char* p = instrument; p && *p; ++p) {
        h ^= static_cast<uint8_t>(*p);
        h *= 16777619u;
    }
    return h ? h : 1u;
}

// Decode a raw snapshot into a fixed-point DepthSnap. Returns false when the
// instrument is empty or the timestamp is invalid. Levels are ordered from the
// best price outward, invalid levels are skipped, and a crossed book is only
// flagged rather than rewritten.
inline bool decode_depth_snap(const RawFrame& raw, DepthSnap& out) noexcept {
    if (!raw.instrument[0]) return false;
    const int64_t exch = md_time_us(raw.update_time, raw.update_ms);
    if (exch <= 0) return false;

    // Write directly into the caller's snapshot; untouched slots are still
    // zeroed to keep the "levels outside n are always zero" contract.
    out.name = md_name_hash(raw.instrument);
    out.seq = 0;
    out.local_us = 0;
    out.last_qty = 0;
    out.exch_us = exch;
    out.last_px = md_px(raw.last_px);
    out.pre_close = md_px(raw.pre_close);
    out.open_px = md_px(raw.open_px);
    out.high_px = md_px(raw.high_px);
    out.low_px = md_px(raw.low_px);
    out.upper_limit = md_px(raw.upper_limit);
    out.lower_limit = md_px(raw.lower_limit);
    out.volume = raw.volume > 0 ? static_cast<int64_t>(raw.volume) : 0;
    out.turnover = raw.turnover > 0 ? static_cast<int64_t>(raw.turnover) : 0;
    out.open_interest = raw.open_interest > 0 ? static_cast<int64_t>(raw.open_interest) : 0;

    out.n_bid = 0;
    out.n_ask = 0;
    for (int i = 0; i < kRawLevels; ++i) {
        const int64_t bp = md_px(raw.bid_px[i]);
        const int64_t ap = md_px(raw.ask_px[i]);
        const int64_t bq = raw.bid_qty[i] > 0 ? static_cast<int64_t>(raw.bid_qty[i]) : 0;
        const int64_t aq = raw.ask_qty[i] > 0 ? static_cast<int64_t>(raw.ask_qty[i]) : 0;
        if (bp > 0 && bq > 0 && out.n_bid < kBookLevels) out.bid[out.n_bid++] = BookLevel{bp, bq};
        if (ap > 0 && aq > 0 && out.n_ask < kBookLevels) out.ask[out.n_ask++] = BookLevel{ap, aq};
    }
    // The source provides at most kRawLevels; clear the remaining rungs and any
    // skipped invalid levels so stale data never leaks across frames.
    for (int i = out.n_bid; i < kBookLevels; ++i) out.bid[i] = BookLevel{};
    for (int i = out.n_ask; i < kBookLevels; ++i) out.ask[i] = BookLevel{};

    const int64_t bid1 = out.n_bid > 0 ? out.bid[0].px : 0;
    const int64_t ask1 = out.n_ask > 0 ? out.ask[0].px : 0;
    out.crossed = bid1 > 0 && ask1 > 0 && bid1 >= ask1 ? 1 : 0;

    if (out.n_bid == 0 && out.n_ask == 0) {
        out.status = kBookNoQuote;
    } else if (out.last_px <= 0) {
        out.status = kBookAuction;
    } else if (out.upper_limit > 0 && out.last_px >= out.upper_limit) {
        out.status = kBookLimitUp;
    } else if (out.lower_limit > 0 && out.last_px <= out.lower_limit) {
        out.status = kBookLimitDown;
    } else {
        out.status = kBookTrading;
    }
    return true;
}

// Reconstructs prints from cumulative volume. A rollback (session rollover or
// replay after reconnect) opens a new segment and emits no bogus huge print.
class PrintBuilder {
public:
    void reset() noexcept {
        started_ = 0;
        day_ = 0;
        volume_ = 0;
        turnover_ = 0;
        last_px_ = 0;
        seq_ = 0;
    }

    int64_t volume() const noexcept { return volume_; }

    // Returns the number of prints written (0 or 1). A null out only updates
    // internal state.
    int on_snap(const DepthSnap& s, PrintEvent* out, int cap) noexcept {
        if (out == nullptr || cap <= 0) {
            observe(s);
            return 0;
        }
        const int64_t dv = delta(s);
        const int64_t dt = s.turnover - turnover_;
        if (dv < 0) {
            reset();
            started_ = 1;
            volume_ = s.volume;
            turnover_ = s.turnover;
            last_px_ = s.last_px;
            return 0;
        }
        started_ = 1;
        volume_ = s.volume;
        turnover_ = s.turnover;
        if (dv == 0) {
            last_px_ = s.last_px > 0 ? s.last_px : last_px_;
            return 0;
        }

        PrintEvent p{};
        p.name = s.name;
        p.exch_us = s.exch_us;
        p.volume = s.volume;
        p.turnover = s.turnover;
        p.qty = dv;
        // The turnover delta gives a price closer to the average fill; fall
        // back to the last price when missing or clearly out of range.
        int64_t px = s.last_px;
        if (dt > 0 && dv > 0) {
            const int64_t avg = dt * 10000 / dv;
            const int64_t lo = s.low_px > 0 ? s.low_px : 0;
            const int64_t hi = s.high_px > 0 ? s.high_px : 0;
            if (avg > 0 && (lo == 0 || avg >= lo) && (hi == 0 || avg <= hi)) px = avg;
        }
        p.px = px;
        p.aggressor = aggressor_of(s, px, last_px_);
        p.last = 0;
        last_px_ = px > 0 ? px : last_px_;
        ++seq_;
        out[0] = p;
        return 1;
    }

    uint32_t seq() const noexcept { return seq_; }

private:
    void observe(const DepthSnap& s) noexcept {
        if (!started_) {
            started_ = 1;
            volume_ = s.volume;
            turnover_ = s.turnover;
            last_px_ = s.last_px;
            return;
        }
        if (s.volume < volume_) reset();
        volume_ = s.volume;
        turnover_ = s.turnover;
        if (s.last_px > 0) last_px_ = s.last_px;
    }

    int64_t delta(const DepthSnap& s) const noexcept {
        if (!started_) return 0;
        return s.volume - volume_;
    }

    static uint8_t aggressor_of(const DepthSnap& s, int64_t px, int64_t prev_px) noexcept {
        const int64_t bid1 = s.n_bid > 0 ? s.bid[0].px : 0;
        const int64_t ask1 = s.n_ask > 0 ? s.ask[0].px : 0;
        // Direction follows the venue's last price: it is what the aggressor
        // hit. The average price only refines the print price.
        const int64_t ref = s.last_px > 0 ? s.last_px : px;
        if (ref > 0 && ask1 > 0 && ref >= ask1) return 1;
        if (ref > 0 && bid1 > 0 && ref <= bid1) return 2;
        if (prev_px > 0 && ref > prev_px) return 1;
        if (prev_px > 0 && ref < prev_px) return 2;
        return 0;
    }

    uint8_t started_{0};
    uint8_t day_{0};
    int64_t volume_{0};
    int64_t turnover_{0};
    int64_t last_px_{0};
    uint32_t seq_{0};
};

} // namespace pitlane
