#pragma once

// CTP compatibility layer over the gateway-neutral market-data types in
// ../md_types.hpp. The decoding kernel itself is venue-agnostic; these aliases
// keep older CTP-specific call sites (and tests) compiling unchanged.

#include "../md_types.hpp"

#include <cstdint>

namespace pitlane {

inline constexpr int kCtpLevels = kRawLevels;

using CtpRaw = RawFrame;
using CtpLevel = BookLevel;
using CtpStatus = BookStatus;
using CtpSnap = DepthSnap;
using CtpPrint = PrintEvent;
using CtpPrintMaker = PrintBuilder;

inline constexpr BookStatus kCtpNoQuote = kBookNoQuote;
inline constexpr BookStatus kCtpTrading = kBookTrading;
inline constexpr BookStatus kCtpLimitUp = kBookLimitUp;
inline constexpr BookStatus kCtpLimitDown = kBookLimitDown;
inline constexpr BookStatus kCtpAuction = kBookAuction;

inline bool ctp_valid_px(double x) noexcept { return md_valid_px(x); }
inline int64_t ctp_px(double x) noexcept { return md_px(x); }
inline int64_t ctp_time_us(const char* hhmmss, int ms) noexcept { return md_time_us(hhmmss, ms); }
inline const char* ctp_status_name(uint8_t s) noexcept { return book_status_name(s); }
inline uint32_t ctp_name_of(const char* instrument) noexcept { return md_name_hash(instrument); }
inline bool ctp_decode(const RawFrame& raw, DepthSnap& out) noexcept { return decode_depth_snap(raw, out); }

} // namespace pitlane
