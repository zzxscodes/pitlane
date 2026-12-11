#pragma once

// CTP compatibility layer over the gateway-neutral fanout in ../md_fanout.hpp.

#include "../md_fanout.hpp"

#include <cstdint>

namespace pitlane {

using CtpFanStats = FanStats;
using CtpFanout = Fanout;

} // namespace pitlane
