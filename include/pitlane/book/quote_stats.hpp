#pragma once

#include "pitlane/desk/types.hpp"

#include <cstdint>
#include <type_traits>

namespace pitlane {

// Per-instrument session statistics built from the quote stream. The desk Quote
// stays one small frame; callers that need open/high/low, traded value, or a
// running VWAP keep this beside it. All arithmetic is integer and saturating:
// `turnover` is raw price x quantity in the caller's price scale.

struct QuoteStats {
    int64_t pre_close{0};
    int64_t open{0};
    int64_t high{0};
    int64_t low{0};
    int64_t last{0};
    int64_t volume{0};
    int64_t turnover{0};
    int64_t trades{0};
    int64_t top_bid_qty{0};
    int64_t top_ask_qty{0};
    bool started{false};

    void reset(int64_t pre = 0) noexcept {
        const int64_t keep = pre;
        *this = QuoteStats{};
        pre_close = keep;
    }

    void update(const Quote& q) noexcept {
        update(q.last_px, q.last_qty, q.bid_px, q.ask_px, q.bid_qty, q.ask_qty);
    }

    void update(int64_t last_px, int64_t last_qty, int64_t bid_px, int64_t ask_px, int64_t bid_qty,
                int64_t ask_qty) noexcept {
        if (last_px > 0) {
            if (!started) {
                open = last_px;
                high = last_px;
                low = last_px;
                started = true;
            } else {
                if (last_px > high) high = last_px;
                if (last_px < low) low = last_px;
            }
            last = last_px;
        }
        if (last_qty > 0) {
            ++trades;
            volume = add_sat(volume, last_qty);
            if (last_px > 0) turnover = add_sat(turnover, mul_sat(last_px, last_qty));
        }
        if (bid_px > 0) top_bid_qty = bid_qty;
        if (ask_px > 0) top_ask_qty = ask_qty;
    }

    int64_t vwap() const noexcept { return volume > 0 ? turnover / volume : 0; }

    int64_t change_ppm() const noexcept {
        if (pre_close <= 0 || last <= 0) return 0;
        return mul_div_ppm(last - pre_close, pre_close);
    }

    int64_t range_ppm() const noexcept {
        if (pre_close <= 0 || !started) return 0;
        return mul_div_ppm(high - low, pre_close);
    }

private:
    __extension__ typedef __int128 stats_i128;

    static int64_t narrow(stats_i128 v) noexcept {
        if (v > static_cast<stats_i128>(INT64_MAX)) return INT64_MAX;
        if (v < static_cast<stats_i128>(INT64_MIN)) return INT64_MIN;
        return static_cast<int64_t>(v);
    }

    static int64_t add_sat(int64_t a, int64_t b) noexcept {
        return narrow(static_cast<stats_i128>(a) + static_cast<stats_i128>(b));
    }

    static int64_t mul_sat(int64_t a, int64_t b) noexcept {
        return narrow(static_cast<stats_i128>(a) * static_cast<stats_i128>(b));
    }

    static int64_t mul_div_ppm(int64_t num, int64_t den) noexcept {
        if (den == 0) return 0;
        return narrow(static_cast<stats_i128>(num) * 1000000 / static_cast<stats_i128>(den));
    }
};

static_assert(std::is_trivially_copyable<QuoteStats>::value, "QuoteStats stays a flat record");

}  // namespace pitlane
