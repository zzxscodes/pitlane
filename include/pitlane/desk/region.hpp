#pragma once

#include "pitlane/desk/broadcast.hpp"
#include "pitlane/desk/cash.hpp"
#include "pitlane/desk/ring.hpp"
#include "pitlane/desk/signal_shelf.hpp"
#include "pitlane/desk/types.hpp"
#include "pitlane/desk/wire.hpp"
#include "pitlane/util/hint.hpp"

#include <cstddef>
#include <cstdint>

namespace pitlane {

// One shared region for several processes.
// Each ring has a single writer. Readers keep their own cursors.
// Cash and inventory rows stay in place and are updated under RowGate.
//
// Compile-time Caps track trade-lane / package / position scale (powers of
// two). Soft tune at startup may shrink usable depth; physical arrays stay Cap.
// Package and log lanes cover their local roles.

// Powers of two under the trade / package maxima; soft-tune may shrink usable depth.
inline constexpr uint32_t kIntentCap = 32768;
// Approved orders: the engine is the only writer and the trading gateway is the
// reader. Keeping this separate from `intents` lets a strategy process submit
// into one ring while the engine publishes post-risk tickets into another.
inline constexpr uint32_t kOrderCap = 32768;
inline constexpr uint32_t kReportCap = 32768;
inline constexpr uint32_t kQuoteCap = 8192;
inline constexpr uint32_t kQuoteLiteCap = 8192;
// Depth snapshots are large. A short broadcast is enough: a slow reader skips
// to the newest ladder instead of holding the writer.
inline constexpr uint32_t kLadderCap = 1024;
inline constexpr uint32_t kCashCap = 512;
inline constexpr uint32_t kHoldCap = 4096;
inline constexpr uint32_t kAlgoCap = 32768;
inline constexpr uint32_t kControlCap = 16384;
inline constexpr uint32_t kCtlAckCap = 4096;
inline constexpr uint32_t kExecCap = 1024;
inline constexpr uint32_t kExtOrdCap = 16384;
inline constexpr uint32_t kPulseCap = 4096;
inline constexpr uint32_t kPrintCap = 4096;
inline constexpr uint32_t kQueryCap = 1024;
inline constexpr uint32_t kLedgerCap = 2048;
inline constexpr uint32_t kPackReqCap = 2048;
inline constexpr uint32_t kPackRspCap = 16384;
inline constexpr uint32_t kLogCap = 2048;       // log report cap
inline constexpr uint32_t kSubCap = 2048;
inline constexpr uint32_t kSigCap = 4096;
inline constexpr uint32_t kMktCap = 4096;
// Market-by-order broadcast depth for strategies that rebuild their own book.
inline constexpr uint32_t kMboCap = 65536;
inline constexpr uint32_t kRebuildCap = 2048;
// One intent lane per out-of-process strategy seat. A seat's backlog stays small
// because the engine drains it every pass, so this is far below kIntentCap.
inline constexpr uint32_t kSeatIntentCap = 4096;
// Strategy seats a host may run. The desk reserves one intent ring per seat.
// This is the physical maximum; the usable count is chosen at startup through
// [desk] strategy_seats and stored in Desk::seat_count.
inline constexpr unsigned kMaxStrategySeats = 64;
inline constexpr unsigned kDefaultStrategySeats = 8;
// 22: unmasked fan-ring publishes use position-tagged acks and keep their
//     ack/need line untouched, so an Intent publish writes one hot cache line.
// 21: fan-ring slots put the body before the publish word so the 56-byte Intent
//     body stays on one hot cache line with its state.
// 20: the desk carries the configured strategy-seat count, so a host can run
//     any seat count up to kMaxStrategySeats without rebuilding.
// 19: the signal lane is a broadcast, so a dedicated signal process can feed
//     every strategy seat and a stopped reader never stalls the producer.
// 18: each broadcast ring keeps its depth mask on a line of its own.
// 17: history cells stay 24 bytes. The corporate-action multiplier lives on the
//     signal bar and one slot field, and each instrument keeps four horizon rows.
// 16: a signal reading carries a corporate-action multiplier, and each instrument
//     keeps four in-place horizon rows.
// 15: each instrument keeps factor, sample, and open-bar history, and a subscribe
//     note can name frequencies and indicator names.
// 14: a signal bar carries frequency, three clocks, scale, a fill flag, and up to twenty readings.
// 13: depth snapshot lane beside the one-touch quote.
// 12: MBO broadcast lane for strategy-side book rebuilding.
// 11: broadcast strategy mirrors, per-seat intent lanes, quote/report reader bits.
inline constexpr uint32_t kDeskVersion = 22;

struct alignas(64) Desk {
    // Strategy / external order intent. Writers are strategy processes; the
    // engine is the single reader that runs pre-trade risk and OMS.
    FanRing<Intent, kIntentCap> intents;
    // Per-seat strategy intent lanes. Each seat has exactly one writer (its
    // strategy process) and one reader (the engine), so several strategy
    // processes never contend on a single ring or corrupt each other's orders.
    FanRing<Intent, kSeatIntentCap> seat_intents[kMaxStrategySeats];
    // Approved child orders. The engine is the single writer; the trading
    // gateway is the reader that forwards them to the counter.
    FanRing<Intent, kOrderCap> orders;
    FanRing<Report, kReportCap> reports;
    // Execution-report mirror for the strategy seats. The engine is the writer;
    // every seat reads with its own cursor. Broadcast means one publish feeds
    // all seats and a dead seat can never stall the mirror.
    BroadcastRing<Report, kReportCap> strat_reports;
    FanRing<Quote, kQuoteCap> quotes;
    BroadcastRing<QuoteLite, kQuoteLiteCap> quote_lites;
    // Ten-level ladder and the day figures that travel with it. The market-data
    // gateway is the only writer. Strategies that only need the touch never
    // read this lane, so the order path does not copy the snapshot.
    BroadcastRing<LadderNote, kLadderCap> ladders;
    // Market-by-order tape. The market-data gateway is the single writer; each
    // strategy seat drains it with its own cursor and rebuilds the depth book.
    BroadcastRing<MboNote, kMboCap> mbo;
    FanRing<AlgoJob, kAlgoCap> algos;
    FanRing<ControlNote, kControlCap> controls;
    FanRing<ControlAck, kCtlAckCap> ctl_acks;
    FanRing<ExecNote, kExecCap> execs;
    FanRing<ExtOrder, kExtOrdCap> ext_ords;
    FanRing<Pulse, kPulseCap> pulses;
    FanRing<TapePrint, kPrintCap> prints;
    FanRing<QueryNote, kQueryCap> queries;
    FanRing<LedgerAssetNote, kLedgerCap> ledger_assets;
    FanRing<LedgerPositionNote, kLedgerCap> ledger_positions;
    FanRing<PackageNote, kPackReqCap> pack_reqs;
    FanRing<PackageNote, kPackRspCap> pack_rsps;
    FanRing<LogNote, kLogCap> logs;
    FanRing<SubNote, kSubCap> subs;
    // Signal bars. One writer (the signal process, or FullFlow on a host without
    // one); each strategy seat reads with its own cursor.
    BroadcastRing<SigNote, kSigCap> signals;
    // Factor, sample, and open-bar history for instruments 1..kSignalSlots-1.
    // The signal ring above is the live stream; this shelf is the named history.
    SignalShelf signal_book;
    FanRing<MktNote, kMktCap> mkt_ords;
    FanRing<Quote, kRebuildCap> rebuilds;
    CashLine cash[kCashCap];
    HoldLine hold[kHoldCap];
    alignas(64) std::atomic<int64_t> clock_us{0};
    char magic[8]{};
    uint32_t version{0};
    // Usable strategy seats chosen at startup. The seat_intents array above is
    // always sized to the physical maximum so the shared layout stays fixed.
    uint32_t seat_count{kDefaultStrategySeats};
};

// 32 bytes of ring control plus a 32-byte QuoteLite body: one message, one line.
static_assert(sizeof(BroadcastRing<QuoteLite, kQuoteLiteCap>) == kQuoteLiteCap * 64u + 128u,
              "a QuoteLite broadcast slot stays one cache line, plus mask and tail lines");
static_assert(sizeof(BroadcastRing<MboNote, kMboCap>) == kMboCap * 64u + 128u,
              "an MboNote broadcast slot stays one cache line, plus mask and tail lines");

// Publishes the applied or refused reply for one control note. Single consumer:
// the first reader to reach the slot claims it.
inline bool publish_control_ack(Desk& desk, const ControlNote& note, int32_t code) noexcept {
    ControlAck a{};
    a.tag = note.tag;
    a.name = note.name;
    a.code = code;
    a.applied = code == 0 ? 1 : 0;
    a.stamp_us = note.stamp_us;
    a.kind = note.kind;
    for (int i = 0; i < static_cast<int>(sizeof a.text); ++i) a.text[i] = note.text[i];
    return desk.ctl_acks.publish(a, 0);
}

// Publishes one counter order snapshot. need selects the reader slot; 0 lets
// the first reader claim it.
inline bool publish_ext_order(Desk& desk, const ExtOrder& order, uint64_t need) noexcept {
    return desk.ext_ords.publish(order, need);
}

// Publishes one option exercise / abandon request. need selects the engine
// reader slot; 0 lets the first reader claim it.
inline bool publish_exec(Desk& desk, const ExecNote& note, uint64_t need) noexcept {
    return desk.execs.publish(note, need);
}

struct MapOpt {
    uint8_t hugepage{1};                 // explicit hugetlbfs / no THP
    uint8_t lock{1};                     // try mlock after map
    uint8_t prefault{1};                 // touch every page after map
    int8_t numa_node{-1};                // >=0: MPOL_BIND after map
    const char* hugepage_dir{"/dev/hugepages"};
};

struct MapInfo {
    void* addr{nullptr};
    std::size_t bytes{0};
    int fd{-1};
    uint8_t hugepage{0};   // 1 when the mapping is explicit huge pages
    uint8_t locked{0};
    uint8_t fallback{0};   // 1 when hugepage was requested but ordinary pages used
    int8_t numa_node{-1};  // node after successful bind, else -1
};

std::size_t desk_bytes() noexcept;

// Creates or extends a file-backed mapping. Does not wipe an existing region.
int map_create(const char* path, std::size_t bytes, MapInfo* out, MapOpt opt = {}) noexcept;

// Attaches an existing file. Fails if the file is shorter than bytes.
int map_attach(const char* path, std::size_t bytes, MapInfo* out, MapOpt opt = {}) noexcept;

void map_release(MapInfo* io) noexcept;

// Placement-constructs a fresh desk. Call this only on a zeroed or abandoned mapping.
PITLANE_COLD void desk_format(Desk* desk) noexcept;

// Returns the desk inside the mapping.
// create_if_empty formats the region when the magic is still zero.
// A mapping with an unexpected magic is left untouched and yields nullptr.
Desk* desk_view(MapInfo* io, int create_if_empty) noexcept;

}  // namespace pitlane
