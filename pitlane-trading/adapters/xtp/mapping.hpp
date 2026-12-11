#pragma once

// XTP Pro field mapping shared by the stock market-data and trading adapters.
// All helpers are inline and allocation-free so the unit tests can check the
// mapping against the vendored SDK enums without linking the SDK libraries.

#include "config.hpp"

#include "pitlane/order/style_flags.hpp"
#include "pitlane/desk/types.hpp"

#include "xquote_x_api_data_type.h"
#include "xtrade_x_api_data_type.h"
#include "xoms_x_api_struct.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace pitlane {
namespace trading {

using namespace XTPX::API;

// XTP tickers are bare codes (e.g. "600000"). A deployment may still write
// "600000.SH" in the system conf; strip the suffix before matching the feed.
inline void xtp_normalize_ticker(const char* code, char* out, std::size_t cap) noexcept {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!code) return;
    while (*code == ' ' || *code == '\t') ++code;
    std::size_t n = 0;
    while (*code && *code != '.' && *code != ' ' && *code != '\t' && *code != '\r' && *code != '\n' &&
           n + 1 < cap) {
        out[n++] = *code++;
    }
    out[n] = 0;
}

inline bool xtp_is_digit_ticker(const char* t) noexcept {
    if (!t || !t[0]) return false;
    for (const char* p = t; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
    }
    return true;
}

// A-share stock exchange from the six-digit code. 6xxxxx is Shanghai
// (including STAR 688xxx); 0xxxxx and 3xxxxx are Shenzhen (including ChiNext
// 300xxx). Other exchanges are not supported by this cash-stock adapter.
inline uint32_t xtp_exchange_of(const char* ticker) noexcept {
    if (!ticker || !ticker[0]) return XTP_EXCHANGE_UNKNOWN;
    switch (ticker[0]) {
        case '6': return XTP_EXCHANGE_SH;
        case '0':
        case '3': return XTP_EXCHANGE_SZ;
        default: return XTP_EXCHANGE_UNKNOWN;
    }
}

inline const char* xtp_exchange_name(uint32_t exchange) noexcept {
    switch (exchange) {
        case XTP_EXCHANGE_SH: return "SH";
        case XTP_EXCHANGE_SZ: return "SZ";
        default: return "";
    }
}

// Trading market for cash equities: XTP_MKT_SZ_A / XTP_MKT_SH_A.
inline uint32_t xtp_market_of(const char* ticker) noexcept {
    const uint32_t ex = xtp_exchange_of(ticker);
    if (ex == XTP_EXCHANGE_SH) return XTP_MKT_SH_A;
    if (ex == XTP_EXCHANGE_SZ) return XTP_MKT_SZ_A;
    return XTP_MKT_UNKNOWN;
}

// The configured shareholder card for the market; empty means the default
// main card, which XTP accepts when account_id is left blank.
inline const char* xtp_account_for(const XtpCfg& cfg, uint32_t market) noexcept {
    if (market == XTP_MKT_SH_A) return cfg.sh_account.c_str();
    if (market == XTP_MKT_SZ_A) return cfg.sz_account.c_str();
    return "";
}

inline uint8_t xtp_side_of(uint8_t side) noexcept {
    return side == static_cast<uint8_t>(Side::Sell) ? static_cast<uint8_t>(XTP_SIDE_SELL)
                                                    : static_cast<uint8_t>(XTP_SIDE_BUY);
}

// XTP snapshot time is YYYYMMDDHHMMSSsss. Split it into trading day, HH:MM:SS
// and milliseconds, and return microseconds since midnight (0 on invalid).
inline int64_t xtp_split_time(int64_t data_time, char day[9], char hhmmss[9], int& ms) noexcept {
    if (day) day[0] = 0;
    if (hhmmss) hhmmss[0] = 0;
    ms = 0;
    if (data_time <= 0) return 0;
    char buf[32];
    const int len = std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(data_time));
    if (len < 9) return 0;
    int h = 0, m = 0, s = 0;
    if (len >= 17) {
        if (day) {
            for (int i = 0; i < 8; ++i) day[i] = buf[i];
            day[8] = 0;
        }
        h = (buf[8] - '0') * 10 + (buf[9] - '0');
        m = (buf[10] - '0') * 10 + (buf[11] - '0');
        s = (buf[12] - '0') * 10 + (buf[13] - '0');
        ms = (buf[14] - '0') * 100 + (buf[15] - '0') * 10 + (buf[16] - '0');
    } else if (len >= 14) {
        if (day) {
            for (int i = 0; i < 8; ++i) day[i] = buf[i];
            day[8] = 0;
        }
        h = (buf[8] - '0') * 10 + (buf[9] - '0');
        m = (buf[10] - '0') * 10 + (buf[11] - '0');
        s = (buf[12] - '0') * 10 + (buf[13] - '0');
        ms = 0;
    } else {
        h = (buf[0] - '0') * 10 + (buf[1] - '0');
        m = (buf[2] - '0') * 10 + (buf[3] - '0');
        s = (buf[4] - '0') * 10 + (buf[5] - '0');
        ms = (buf[6] - '0') * 100 + (buf[7] - '0') * 10 + (buf[8] - '0');
        if (len >= 14) {
            // 14-digit form without milliseconds: HHMMSS is always the tail.
        }
    }
    if (h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 59) return 0;
    if (hhmmss) {
        hhmmss[0] = static_cast<char>('0' + h / 10);
        hhmmss[1] = static_cast<char>('0' + h % 10);
        hhmmss[2] = ':';
        hhmmss[3] = static_cast<char>('0' + m / 10);
        hhmmss[4] = static_cast<char>('0' + m % 10);
        hhmmss[5] = ':';
        hhmmss[6] = static_cast<char>('0' + s / 10);
        hhmmss[7] = static_cast<char>('0' + s % 10);
        hhmmss[8] = 0;
    }
    return (static_cast<int64_t>(h) * 3600 + m * 60 + s) * 1000000ll + static_cast<int64_t>(ms) * 1000ll;
}

// XTP cash equities have no separate time-in-force flag: the price type
// carries both price selection and whether the balance rests. Limit day/GFD
// uses XTP_PRICE_LIMIT; market styles use the five-level or all-or-cancel
// price types; opposite/own book styles use XTP's best-price types.
inline uint32_t xtp_price_type(uint32_t market, const CounterFlags& f) noexcept {
    if (f.px == CounterPx::Any) {
        // Market styles: all-or-cancel for FOK; otherwise walk the best five
        // levels and cancel the balance (both exchanges support this type).
        return f.time == CounterTime::All ? XTP_PRICE_ALL_OR_CANCEL : XTP_PRICE_BEST5_OR_CANCEL;
    }
    if (f.px == CounterPx::Five) {
        if (f.time == CounterTime::Day) {
            // Five-level rest: Shanghai supports the remainder resting at the
            // limit; Shenzhen has no such price type, so rest a plain limit at
            // the caller's protected price.
            return market == XTP_MKT_SH_A ? XTP_PRICE_BEST5_OR_LIMIT : XTP_PRICE_LIMIT;
        }
        return XTP_PRICE_BEST5_OR_CANCEL;
    }
    if (f.px == CounterPx::Opp) return XTP_PRICE_REVERSE_BEST_LIMIT;
    if (f.px == CounterPx::Own) return XTP_PRICE_FORWARD_BEST;
    // For cash stocks XTP has no limit-IOC price type (LIMIT_OR_CANCEL is for
    // options FOK only). Immediate/All limit styles therefore use the
    // exchange best-five-or-cancel market order with the caller's price kept
    // as the Shanghai protection limit; day/resting styles use LIMIT.
    if (f.time == CounterTime::Immediate || f.time == CounterTime::All)
        return XTP_PRICE_BEST5_OR_CANCEL;
    return XTP_PRICE_LIMIT;
}

// Fill an XTP stock cash order from a neutral Intent. A-share cash accounts
// have no open/close offset: the side alone decides buy or sell and the
// position effect is always INIT. Returns false for an unsupported ticker,
// a non-positive quantity, or a limit order without a price.
inline bool xtp_build_insert(const XtpCfg& cfg, const Intent& in, const char* instrument, int ref,
                             XTPOrderInsertInfo& req, uint32_t& out_price_type,
                             PhaseKind phase = PhaseKind::Continuous) noexcept {
    req = XTPOrderInsertInfo{};
    out_price_type = 0;
    if (!instrument || ref <= 0 || in.qty <= 0) return false;
    char ticker[16];
    xtp_normalize_ticker(instrument, ticker, sizeof ticker);
    const uint32_t market = xtp_market_of(ticker);
    if (market == XTP_MKT_UNKNOWN) return false;
    const CounterFlags flags = phase_counter_flags(in.style, in.px_mode, phase);
    const uint32_t price_type = xtp_price_type(market, flags);
    if (price_type == XTP_PRICE_LIMIT && in.px <= 0) return false;
    req.order_xtp_id = 0;
    {
        const std::size_t cap = sizeof req.ticker;
        std::size_t n = std::strlen(ticker);
        if (n >= cap) n = cap - 1;
        std::memcpy(req.ticker, ticker, n);
        req.ticker[n] = 0;
    }
    req.market = market;
    req.order_client_id = static_cast<uint32_t>(ref);
    req.price = static_cast<double>(in.px) / 10000.0;
    req.quantity = in.qty;
    req.price_type = price_type;
    req.side = xtp_side_of(in.side);
    req.position_effect = XTP_POSITION_EFFECT_INIT;
    req.strategy_type = 0;
    req.strategy_id = 0;
    req.business_type = XTP_BUSINESS_TYPE_CASH;
    {
        const char* acct = xtp_account_for(cfg, market);
        const std::size_t cap = sizeof req.account_id;
        std::size_t n = acct ? std::strlen(acct) : 0;
        if (n >= cap) n = cap - 1;
        if (n > 0) std::memcpy(req.account_id, acct, n);
        req.account_id[n] = 0;
    }
    req.branch_pbu[0] = 0;
    out_price_type = price_type;
    return true;
}

inline bool xtp_status_working(uint32_t st) noexcept {
    return st == XTP_ORDER_STATUS_NOTRADEQUEUEING || st == XTP_ORDER_STATUS_PARTTRADEDQUEUEING;
}

inline bool xtp_status_terminal(uint32_t st) noexcept {
    return st == XTP_ORDER_STATUS_ALLTRADED || st == XTP_ORDER_STATUS_PARTTRADEDNOTQUEUEING ||
           st == XTP_ORDER_STATUS_CANCELED || st == XTP_ORDER_STATUS_REJECTED;
}

inline bool xtp_status_rejected(uint32_t st) noexcept {
    return st == XTP_ORDER_STATUS_REJECTED;
}

// done_fn/Report carry a short status word; keep the CTP shapes the console
// already recognises: 48 all traded, 50 partial-cancel, 53 canceled.
inline int xtp_done_status(uint32_t st) noexcept {
    switch (st) {
        case XTP_ORDER_STATUS_ALLTRADED: return 48;              // THOST_FTDC_OST_AllTraded
        case XTP_ORDER_STATUS_PARTTRADEDNOTQUEUEING: return 50;  // part traded, not queueing
        case XTP_ORDER_STATUS_CANCELED: return 53;               // THOST_FTDC_OST_Canceled
        case XTP_ORDER_STATUS_REJECTED: return 56;               // rejected
        case XTP_ORDER_STATUS_NOTRADEQUEUEING: return 51;        // queueing
        case XTP_ORDER_STATUS_PARTTRADEDQUEUEING: return 49;     // part traded, queueing
        default: return static_cast<int>(st);
    }
}

} // namespace trading
} // namespace pitlane
