#pragma once

// Role processes for the multi-process live host.
//
// md:     one thread drives the venue market feed and publishes quotes into the
//         desk; it also mirrors the market board into the shared block.
// strat:  optional strategy process. It reads quotes, writes intents, and reads
//         its execution-report mirror. It never sends to a counter directly.
// td:     consumes desk orders, sends them to the counter, and publishes
//         reporting back into the desk from a single writer thread.
// engine: consumes quotes, reports, and strategy intents; owns OMS/PMS/RMS; and
//         publishes approved orders. With `strategy = remote` it stops running
//         the in-engine strategy and becomes the one executor for every intent.
//         The web console runs here because it inspects that same in-process
//         book; it sits on its own HTTP thread, so a slow client never touches
//         the trading loop.
//
// Every cross-process edge goes through the desk rings. Nothing here allocates
// on a per-message path except the role-local report queue, which is fixed.
//
// The implementation is split by role under roles/; this header keeps the
// historical include point for the entry point and the supervisor.

#include "roles/roles_common.hpp"
#include "roles/roles_md.hpp"
#include "roles/roles_collector.hpp"
#include "roles/roles_app_host.hpp"
#include "roles/roles_td.hpp"
#include "roles/roles_signal.hpp"
#include "roles/roles_strat.hpp"
#include "roles/roles_engine.hpp"
