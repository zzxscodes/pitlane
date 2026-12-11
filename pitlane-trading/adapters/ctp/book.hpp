#pragma once

// CTP compatibility layer over the gateway-neutral book in ../book_view.hpp.
// The ten-rung book, its events, and the per-name book set are shared by every
// adapter; the Ctp* names remain as aliases for existing CTP call sites.

#include "../book_view.hpp"

#include <cstdint>

namespace pitlane {

using CtpBookEvent = DepthEvent;
using CtpBookStats = BookStats;
using CtpBookView = BookView;
using CtpDepthBook = DepthBook;
using CtpBookSet = BookSet;

inline constexpr DepthEvent kCtpBookOk = kDepthOk;
inline constexpr DepthEvent kCtpBookCrossed = kDepthCrossed;
inline constexpr DepthEvent kCtpBookStale = kDepthStale;
inline constexpr DepthEvent kCtpBookRebuilt = kDepthRebuilt;
inline constexpr DepthEvent kCtpBookNoQuote = kDepthNoQuote;

inline const char* ctp_book_event_name(uint8_t e) noexcept { return depth_event_name(e); }

} // namespace pitlane
