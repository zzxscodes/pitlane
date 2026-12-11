#pragma once

// Wire protocol for the cross-host consensus group.
//
// A cluster node is one process per host. Every message is a fixed frame: a
// 24-byte header followed by a body of a known type. The header carries the
// sender, the length, and a CRC32C of the body, so a corrupt datagram is
// dropped before it can touch the replicated log. Nothing here allocates and
// every frame fits one 1500-byte datagram.
//
// Replicated log entries carry one opaque business record. The kind tells the
// applier whether the payload is an intent, a report, a control note, or a
// membership/facing record; the consensus layer itself never interprets it.

#include "pitlane/desk/types.hpp"
#include "pitlane/net/frame.hpp"
#include "pitlane/util/hint.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace pitlane {
namespace cluster {

inline constexpr uint32_t kMagic = 0x504C4331u;  // "PLC1"
// Version 2 adds collector counters to GwStateMsg.
// Version 3 adds the role process config path to GwStateMsg. GwConf is an
// additive message: a host that does not know it drops the frame, but the
// state, order and command traffic keeps flowing, so the version stays 3 for a
// rolling upgrade. Remote config editing simply becomes available once both
// the console and the owning daemon run a build that has it.
inline constexpr uint16_t kProtoVersion = 3;
// A deployment may place the engine, several trading gateways and several
// market-data gateways on separate machines. Five hosts cover the common
// layout (engine plus two of each) while keeping every fixed array small.
inline constexpr int kMaxNodes = 5;
inline constexpr int kMaxBatch = 3;
inline constexpr uint32_t kMaxPayload = 320;
inline constexpr uint32_t kMaxFrame = 1400;

// Fixed frame layout. `len` counts the header too.
struct Head {
    uint32_t magic;
    uint16_t version;
    uint8_t type;
    uint8_t from;
    uint32_t len;
    uint32_t crc;
    uint64_t stamp_us;
};

static_assert(sizeof(Head) == 24, "cluster header stays 24 bytes");

enum class Msg : uint8_t {
    VoteReq = 1,
    VoteRsp = 2,
    AppendReq = 3,
    AppendRsp = 4,
    Submit = 5,
    SubmitRsp = 6,
    Quote = 7,
    SnapChunk = 8,
    Seat = 9,
    // Gateway liveness and operator commands travel beside the log: they are
    // small, idempotent, and a late copy is harmless.
    GwState = 10,
    GwCmd = 11,
    // Per-process configuration read/write/restart. The console cannot open a
    // remote file, so it sends the resolved path and text to the node that
    // owns the process; that node writes its own path and restarts the role.
    GwConf = 12,
    // Option exercise progress rows written by the gateway TD. The console runs
    // on the engine host, so rows are forwarded and merged into its shared log.
    ExecLog = 13
};

// What a committed entry means to the applier. The value is stable because it
// is part of the replicated log.
enum class EntryKind : uint8_t {
    Noop = 1,
    Intent = 2,
    Report = 3,
    Control = 4,
    Seat = 5,
    Sub = 6,
    Catalog = 7,
    Epoch = 8,
    LedgerAsset = 9,
    LedgerPosition = 10,
    // A restarted engine asks the gateway side to poll the counter once, so the
    // book does not wait for the next scheduled ledger refresh.
    LedgerReq = 11,
    // Option exercise/abandon notes travel engine -> gateway like orders; the
    // gateway host's TD consumes them from its local desk execs ring.
    Exec = 12
};

struct Entry {
    int64_t index;
    int64_t term;
    uint8_t kind;
    uint8_t pad[3];
    uint32_t len;
    uint8_t data[kMaxPayload];
};

static_assert(sizeof(Entry) == 344, "entry stays a fixed log slot");

struct VoteReq {
    uint8_t to;
    uint8_t pad[3];
    uint32_t term;
    int64_t last_index;
    int64_t last_term;
};

struct VoteRsp {
    uint8_t to;
    uint8_t granted;
    uint16_t pad;
    uint32_t term;
};

struct AppendReq {
    uint8_t to;
    uint8_t pad[3];
    uint32_t term;
    int64_t prev_index;
    int64_t prev_term;
    int64_t leader_commit;
    uint32_t n;
    uint32_t pad2;
    Entry entries[kMaxBatch];
};

struct AppendRsp {
    uint8_t to;
    uint8_t ok;
    uint16_t pad;
    uint32_t term;
    int64_t match_index;
    int64_t hint;
};

// A local client hands the leader a record to replicate. `req` is echoed so a
// caller can match the reply.
struct Submit {
    uint64_t req;
    uint8_t kind;
    uint8_t pad[3];
    uint32_t len;
    uint8_t data[kMaxPayload];
};

struct SubmitRsp {
    uint64_t req;
    uint32_t term;
    int64_t index;
    uint8_t ok;
    uint8_t pad[3];
};

static_assert(sizeof(AppendReq) <= kMaxFrame - sizeof(Head), "append fits one datagram");

// Market data bypasses the replicated log: quotes are high-rate and the feed
// is authoritative, so they travel as their own datagram type.
struct QuoteMsg {
    pitlane::Quote quote;
};

static_assert(sizeof(QuoteMsg) + sizeof(Head) <= kMaxFrame, "quote fits one datagram");

// One market-data or trading gateway whose state this host reports. The engine
// console overlays these rows on gateways.conf, so a gateway that runs on a
// different machine no longer looks stopped.
struct GwStateMsg {
    char id[24];
    uint32_t acct;
    uint8_t kind;   // 0 market data, 1 trading, 2 raw collector
    uint8_t state;  // GwState values: stopped, starting, running, failed
    uint16_t pad;
    int64_t stamp_us;
    uint32_t node;
    uint32_t seq;
    // Collector counters; zero for md/td rows. Carried across hosts so the
    // console shows the same metrics wherever it runs.
    uint64_t events;
    uint64_t prints;
    uint64_t dropped;
    uint64_t bytes;
    // System conf a role process was launched with; empty for venue gateways.
    char conf[96];
};

static_assert(sizeof(GwStateMsg) + sizeof(Head) <= kMaxFrame, "gateway state fits one datagram");

// Operator start/stop from the engine console. The origin node broadcasts it;
// every host merges it into its shared block and the owning role applies it.
struct GwCmdMsg {
    char id[24];
    uint8_t action;  // 1 start, 0 stop
    uint8_t pad[3];
    uint32_t node;
    uint32_t seq;
    int64_t stamp_us;
};

static_assert(sizeof(GwCmdMsg) + sizeof(Head) <= kMaxFrame, "gateway command fits one datagram");

// One option exercise progress row. The layout matches ExecLogRow in
// pitlane-trading/mp_share.hpp; origin is node + 1 so only the owning host
// forwards a row and peers do not echo it back.
struct ExecLogMsg {
    uint64_t tag;
    uint32_t name;
    uint32_t acct;
    int64_t qty;
    int64_t stamp_us;
    int32_t code;
    uint8_t kind;
    uint8_t phase;
    uint8_t origin;
    uint8_t pad;
    char msg[200];
};

static_assert(sizeof(ExecLogMsg) == 240, "exec log row payload stays fixed");
static_assert(sizeof(ExecLogMsg) + sizeof(Head) <= kMaxFrame, "exec log row fits one datagram");
static_assert(sizeof(Submit) <= kMaxFrame - sizeof(Head), "submit fits one datagram");

// One config blob travels as a meta frame followed by fixed chunks. The meta
// names the operation, the target process and the resolved path; the chunks
// carry the text. A response uses the same frames with op 0 (ack) or 4
// (fetch result), so one handler serves both directions.
inline constexpr int kConfText = 12288;
inline constexpr int kConfChunk = 1024;

struct GwConfMeta {
    char id[24];
    char path[512];
    uint8_t op;      // 1 save, 2 fetch, 3 restart, 0 ack, 4 fetch result
    uint8_t key;     // 0 system conf, 1 adapter conf
    uint8_t restart; // reserved for a save that should also restart
    uint8_t status;  // response: 0 ok, 1 error
    uint32_t seq;
    uint32_t origin;
    uint32_t node;   // destination node
    uint32_t total;
    uint32_t crc;
    char msg[96];
};

struct GwConfChunk {
    char id[24];
    uint8_t op;
    uint8_t key;
    uint16_t pad;
    uint32_t seq;
    uint32_t origin;
    uint32_t node;
    uint32_t off;
    uint16_t len;
    uint16_t pad2;
    uint8_t data[kConfChunk];
};

static_assert(sizeof(GwConfChunk) + sizeof(Head) <= kMaxFrame, "config chunk fits one datagram");
static_assert(kConfText % kConfChunk == 0, "config text splits into whole chunks");

template <class T>
bool pack_msg(Msg type, uint8_t from, int64_t stamp_us, const T& body, void* out, std::size_t cap,
              std::size_t* written) noexcept {
    static_assert(std::is_trivially_copyable<T>::value, "body must be trivially copyable");
    static_assert(sizeof(T) + sizeof(Head) <= kMaxFrame, "body exceeds one datagram");

    const auto t = static_cast<uint8_t>(type);
    if (!out || !written || t < 1u || t > static_cast<uint8_t>(Msg::ExecLog)) return false;
    if (cap < sizeof(Head) + sizeof(T)) return false;

    Head h{};
    h.magic = kMagic;
    h.version = kProtoVersion;
    h.type = t;
    h.from = from;
    h.len = static_cast<uint32_t>(sizeof(Head) + sizeof(T));
    h.crc = net_crc32c(&body, sizeof(T));
    h.stamp_us = stamp_us;

    std::memcpy(out, &h, sizeof h);
    std::memcpy(static_cast<uint8_t*>(out) + sizeof(Head), &body, sizeof(T));
    *written = h.len;
    return true;
}

// Validates the header and the CRC before the body is copied. A malformed or
// short frame leaves body untouched and returns false.
template <class T>
bool unpack_msg(const void* in, std::size_t len, Head& head, T& body) noexcept {
    static_assert(std::is_trivially_copyable<T>::value, "body must be trivially copyable");
    static_assert(sizeof(T) + sizeof(Head) <= kMaxFrame, "body exceeds one datagram");

    if (!in || len < sizeof(Head)) return false;
    Head h{};
    std::memcpy(&h, in, sizeof h);
    if (h.magic != kMagic) return false;
    if (h.version != kProtoVersion) return false;
    if (h.type < 1u || h.type > static_cast<uint8_t>(Msg::ExecLog)) return false;
    if (h.len != static_cast<uint32_t>(sizeof(Head) + sizeof(T))) return false;
    if (len < h.len) return false;

    const auto* src = static_cast<const uint8_t*>(in) + sizeof(Head);
    if (net_crc32c(src, sizeof(T)) != h.crc) return false;

    T tmp{};
    std::memcpy(&tmp, src, sizeof(T));
    body = tmp;
    head = h;
    return true;
}

// Copies a record into an entry slot. Rejects records larger than one slot.
inline bool entry_fill(Entry& e, int64_t index, int64_t term, EntryKind kind, const void* data,
                       uint32_t len) noexcept {
    if (len > kMaxPayload) return false;
    if (len > 0 && !data) return false;
    e.index = index;
    e.term = term;
    e.kind = static_cast<uint8_t>(kind);
    e.len = len;
    if (len > 0) std::memcpy(e.data, data, len);
    return true;
}

}  // namespace cluster
}  // namespace pitlane
