#pragma once

// Message bodies for the market-state side channel.
//
// Quotes and the market board are produced by the feed host and are not part of
// the replicated order log. A board snapshot is larger than one datagram, so it
// is split into fixed chunks tagged with the board sequence; the receiver
// reassembles and publishes only when every chunk of one sequence arrived. A
// lost chunk is waited out and the next board update replaces it.
//
// Seats are idempotent rows. The feed republishes the whole small board once a
// second, so a dropped row is repaired without an ack protocol.

#include <cstdint>

namespace trading_cluster {

inline constexpr uint16_t kSnapChunk = 1200;

struct SnapChunkMsg {
    uint64_t seq{0};
    uint16_t off{0};
    uint16_t total{0};
    uint16_t len{0};
    uint16_t pad{0};
    uint8_t data[kSnapChunk]{};
};

struct SeatMsg {
    uint8_t op{0};  // 1 add, 2 remove
    uint8_t pad[3]{};
    uint32_t name{0};
    char code[32]{};
};

}  // namespace trading_cluster
