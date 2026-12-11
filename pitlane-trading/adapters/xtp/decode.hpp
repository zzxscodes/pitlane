#pragma once

// XTP Pro snapshot decoder. A stock quote carries ten bid/ask levels; the
// neutral RawFrame keeps five levels for the collector/raw tape, while the
// decoded DepthSnap keeps all ten for books, fanout, and the console.

#include "mapping.hpp"
#include "../md_types.hpp"

#include "xquote_x_api_struct.h"

#include <cstdint>

namespace pitlane {
namespace trading {

using namespace XTPX::API;

inline void xtp_recompute_book(DepthSnap& s) noexcept {
    for (int i = s.n_bid; i < kBookLevels; ++i) s.bid[i] = BookLevel{};
    for (int i = s.n_ask; i < kBookLevels; ++i) s.ask[i] = BookLevel{};
    const int64_t bid1 = s.n_bid > 0 ? s.bid[0].px : 0;
    const int64_t ask1 = s.n_ask > 0 ? s.ask[0].px : 0;
    s.crossed = bid1 > 0 && ask1 > 0 && bid1 >= ask1 ? 1 : 0;
    if (s.n_bid == 0 && s.n_ask == 0) {
        s.status = kBookNoQuote;
    } else if (s.last_px <= 0) {
        s.status = kBookAuction;
    } else if (s.upper_limit > 0 && s.last_px >= s.upper_limit) {
        s.status = kBookLimitUp;
    } else if (s.lower_limit > 0 && s.last_px <= s.lower_limit) {
        s.status = kBookLimitDown;
    } else {
        s.status = kBookTrading;
    }
}

// Fill both the five-level raw frame and the ten-level decoded snapshot from
// one XTPMD. Returns false when the timestamp is unusable.
inline bool xtp_decode_md(const XTPMD& md, RawFrame& raw, DepthSnap& out) noexcept {
    raw = RawFrame{};
    char ticker[16];
    xtp_normalize_ticker(md.ticker, ticker, sizeof ticker);
    if (!ticker[0]) return false;
    std::snprintf(raw.instrument, sizeof raw.instrument, "%s", ticker);
    std::snprintf(raw.exchange, sizeof raw.exchange, "%s", xtp_exchange_name(md.exchange_id));
    char day[9];
    int ms = 0;
    const int64_t us = xtp_split_time(md.data_time, day, raw.update_time, ms);
    if (us <= 0) return false;
    if (day[0]) {
        std::snprintf(raw.trading_day, sizeof raw.trading_day, "%s", day);
        std::snprintf(raw.action_day, sizeof raw.action_day, "%s", day);
    }
    raw.update_ms = ms;
    raw.last_px = md.last_price;
    raw.pre_settle = md.pre_settl_price;
    raw.pre_close = md.pre_close_price;
    raw.open_px = md.open_price;
    raw.high_px = md.high_price;
    raw.low_px = md.low_price;
    raw.volume = md.qty > 0 ? static_cast<double>(md.qty) : 0.0;
    raw.turnover = md.turnover > 0 ? md.turnover : 0.0;
    raw.open_interest = md.total_long_positon > 0 ? static_cast<double>(md.total_long_positon) : 0.0;
    raw.upper_limit = md.upper_limit_price;
    raw.lower_limit = md.lower_limit_price;
    for (int i = 0; i < kRawLevels; ++i) {
        raw.bid_px[i] = md.bid[i];
        raw.bid_qty[i] = md.bid_qty[i] > 0 ? static_cast<double>(md.bid_qty[i]) : 0.0;
        raw.ask_px[i] = md.ask[i];
        raw.ask_qty[i] = md.ask_qty[i] > 0 ? static_cast<double>(md.ask_qty[i]) : 0.0;
    }
    if (!decode_depth_snap(raw, out)) return false;
    // Extend the neutral five-level decode to XTP's full ten levels.
    int nb = 0, na = 0;
    for (int i = 0; i < kBookLevels; ++i) {
        const int64_t bp = md_px(md.bid[i]);
        const int64_t bq = md.bid_qty[i] > 0 ? md.bid_qty[i] : 0;
        const int64_t ap = md_px(md.ask[i]);
        const int64_t aq = md.ask_qty[i] > 0 ? md.ask_qty[i] : 0;
        if (bp > 0 && bq > 0 && nb < kBookLevels) out.bid[nb++] = BookLevel{bp, bq};
        if (ap > 0 && aq > 0 && na < kBookLevels) out.ask[na++] = BookLevel{ap, aq};
    }
    out.n_bid = static_cast<uint8_t>(nb);
    out.n_ask = static_cast<uint8_t>(na);
    xtp_recompute_book(out);
    return true;
}

} // namespace trading
} // namespace pitlane
