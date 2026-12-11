#pragma once

// Shared state for the multi-process trading host.
//
// One desk file carries the order and report rings. This second mapping carries
// what several processes need to see without becoming order traffic: the market
// board the market-data process publishes, the instrument-latency ledger it
// copies once a second, the resumable intent cursor the trading gateway owns,
// role heartbeats, and the console's gateway run request.
//
// The desk itself is no longer unlinked at startup. A process that wants a fresh
// desk asks for it explicitly; everyone else attaches to the file that is there.

#include "adapters/instrument_catalog.hpp"
#include "adapters/market_view.hpp"
#include "adapters/seat_board.hpp"
#include "pitlane/desk/config.hpp"
#include "pitlane/desk/region.hpp"
#include "pitlane/ops/strategy.hpp"
#include "pitlane/time/hops.hpp"

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace trading_mp {

// Reader slot the consensus daemon uses when it bridges a desk edge to another
// host. Publishers add this bit only when the daemon is attached, or the ring
// would wait forever for an ack nobody sends.
inline constexpr unsigned kRelayReader = 4;

inline constexpr char kShareMagic[8] = {'P', 'I', 'T', 'M', 'P', 'S', 'H', '1'};
// Version 9 moves the trading-gateway cursor to the approved-order ring.
// Version 10 adds collector counters to the gateway row.
// Version 11 adds one hop ledger per process, published by that process.
// Version 12 adds role rows (supervisor-owned processes) and their config path.
// Version 14 adds the per-seat strategy performance snapshot.
// Version 15 adds the option exercise shard lane and the shared exec log.
// Version 16 widens the exec-log status message to keep a full CTP reason.
inline constexpr uint32_t kShareVersion = 16;

inline constexpr int kGwCap = 32;

// Local multi-gateway shards. A host process owns the core Desk rings; every
// gateway process has its own single-producer/single-consumer shared-memory
// lane, so multiple MD/TD processes never race on a core ring writer while all
// communication still stays inside the shared mapping.
inline constexpr int kLocalGwCap = 16;
inline constexpr uint32_t kShardQuoteCap = 1024;
inline constexpr uint32_t kShardLadderCap = 64;
inline constexpr uint32_t kShardOrderCap = 1024;
inline constexpr uint32_t kShardExecCap = 256;
inline constexpr uint32_t kShardReportCap = 1024;
inline constexpr uint32_t kShardAssetCap = 16;
inline constexpr uint32_t kShardPosCap = 64;

struct MdShard {
    alignas(64) pitlane::MarketBoard live{};
    alignas(64) pitlane::SeatBoard seats{};
    alignas(64) pitlane::SubQueue subs{};
    alignas(64) pitlane::FanRing<pitlane::Quote, kShardQuoteCap> quotes{};
    alignas(64) pitlane::FanRing<pitlane::LadderNote, kShardLadderCap> ladders{};
    alignas(64) std::atomic<int64_t> beat_us{0};
    alignas(64) std::atomic<uint32_t> active{0};
};

struct TdShard {
    alignas(64) pitlane::FanRing<pitlane::Intent, kShardOrderCap> orders{};
    alignas(64) pitlane::FanRing<pitlane::ExecNote, kShardExecCap> execs{};
    alignas(64) pitlane::FanRing<pitlane::Report, kShardReportCap> reports{};
    alignas(64) pitlane::FanRing<pitlane::LedgerAssetNote, kShardAssetCap> assets{};
    alignas(64) pitlane::FanRing<pitlane::LedgerPositionNote, kShardPosCap> positions{};
    alignas(64) std::atomic<uint64_t> cur_order{0};
    alignas(64) std::atomic<int64_t> beat_us{0};
    alignas(64) std::atomic<uint32_t> recovery_epoch{0};
    alignas(64) std::atomic<uint32_t> recovery_acct{0};
    std::atomic<uint32_t> recovery_day{0};
    std::atomic<uint32_t> recovery_adopted{0};
    std::atomic<uint32_t> recovery_orphans{0};
    std::atomic<uint32_t> recovery_gaps{0};
    std::atomic<uint32_t> recovery_cancelled{0};
    std::atomic<uint8_t> recovery_done{0};
    std::atomic<uint8_t> recovery_alarm{0};
    alignas(64) std::atomic<uint32_t> active{0};
};

// One named process and the hop ledger it last published. `seq` is a seqlock:
// odd while the writer is copying, even when the slot is stable.
inline constexpr int kProcHopCap = 16;
inline constexpr int kProcHopName = 24;

struct ProcHopSlot {
    alignas(64) std::atomic<uint64_t> seq{0};
    int64_t stamp_us{0};
    char name[kProcHopName]{};
    pitlane::HopLedger hops{};
};

struct ProcHopView {
    char name[kProcHopName]{};
    int64_t stamp_us{0};
    pitlane::HopLedger hops{};
};

// One strategy seat's latest published row. The engine console reads it and
// merges it with its in-process registry, so a unified console shows both
// deployment styles on the same strategy page. The writer is the seat process;
// `seq` is a seqlock shared with readers.
struct SeatPerfSlot {
    alignas(64) std::atomic<uint64_t> seq{0};
    int64_t stamp_us{0};
    pitlane::StratRow row{};
};

// One gateway row as the console and the daemon see it. `kind` and `state`
// mirror pitlane::GwKind / GwState without pulling the ops header in here.
struct GwShare {
    char id[24];
    uint32_t acct;
    uint8_t kind;   // 0 market data, 1 trading, 2 raw collector, 3 hosted app, 4 role
    uint8_t state;  // 0 stopped, 1 starting, 2 running, 3 failed
    uint16_t pad;
    int64_t stamp_us;
    uint32_t node;
    uint32_t seq;
    // Diagnostic counters; zero for md/td rows.
    uint64_t events;
    uint64_t prints;
    uint64_t dropped;
    uint64_t bytes;
    // For a role row this is the system conf the supervisor launched it with, so
    // the console can show and edit the effective configuration. Empty otherwise.
    char conf[96];
};

struct GwCmdShare {
    char id[24];
    uint8_t action;  // 1 start, 0 stop
    uint8_t pad[3];
    uint32_t seq;
    int64_t stamp_us;
    uint32_t origin;  // cluster node that wrote the command
    uint32_t pad2;
};

// Fixed gateway table shared by the roles and the daemon on one host. A role
// stamps its own rows into `local`; the daemon forwards them and merges peer
// rows into `remote`. The console reads both, so a gateway on another machine
// reports its real state and an operator start reaches the owning process.
class GwBoard {
public:
    bool upsert(const GwShare& row) noexcept {
        const bool locked = try_lock();
        int i = find_locked(row.id);
        if (i < 0) {
            if (n_ >= kGwCap) {
                if (locked) unlock();
                return false;
            }
            i = n_++;
        }
        rows_[i] = row;
        if (locked) unlock();
        return true;
    }

    int snapshot(GwShare* out, int cap) const noexcept {
        if (!out || cap <= 0) return 0;
        const bool locked = try_lock();
        const int n = n_ < cap ? n_ : cap;
        for (int i = 0; i < n; ++i) out[i] = rows_[i];
        if (locked) unlock();
        return n;
    }

    int find(const char* id) const noexcept {
        if (!id || !id[0]) return -1;
        const bool locked = try_lock();
        const int i = find_locked(id);
        if (locked) unlock();
        return i;
    }

private:
    int find_locked(const char* id) const noexcept {
        for (int i = 0; i < n_; ++i) {
            if (std::strncmp(rows_[i].id, id, sizeof rows_[i].id) == 0) return i;
        }
        return -1;
    }
    // A writer that died holding the lock must not freeze every reader. Wait a
    // bounded number of spins and then proceed best-effort.
    bool try_lock() const noexcept {
        uint32_t expected = 0;
        for (int i = 0; i < 20000; ++i) {
            if (lock_.compare_exchange_weak(expected, 1, std::memory_order_acquire, std::memory_order_relaxed))
                return true;
            expected = 0;
        }
        return false;
    }
    void unlock() const noexcept { lock_.store(0, std::memory_order_release); }

    mutable std::atomic<uint32_t> lock_{0};
    mutable GwShare rows_[kGwCap]{};
    mutable int n_{0};
};

// Latest operator command per gateway. Repeated console presses increase the
// sequence, so a role can tell a fresh command from the copy it already ran.
class GwCmdBoard {
public:
    bool upsert(const GwCmdShare& row) noexcept {
        const bool locked = try_lock();
        int i = find_locked(row.id);
        if (i < 0) {
            if (n_ >= kGwCap) {
                if (locked) unlock();
                return false;
            }
            i = n_++;
        } else if (rows_[i].seq > row.seq || (rows_[i].seq == row.seq && rows_[i].stamp_us > row.stamp_us)) {
            if (locked) unlock();
            return false;
        }
        rows_[i] = row;
        if (locked) unlock();
        return true;
    }

    // Drops the row entirely. Used after a role consumed a one-shot restart and
    // re-executes, because a lower sequence would be rejected by the monotonic
    // upsert and the replacement would replay the same restart forever.
    bool erase(const char* id) noexcept {
        if (!id || !id[0]) return false;
        const bool locked = try_lock();
        const int i = find_locked(id);
        if (i >= 0) {
            for (int j = i + 1; j < n_; ++j) rows_[j - 1] = rows_[j];
            --n_;
        }
        if (locked) unlock();
        return i >= 0;
    }

    bool find(const char* id, GwCmdShare& out) const noexcept {
        if (!id || !id[0]) return false;
        const bool locked = try_lock();
        const int i = find_locked(id);
        if (i >= 0) out = rows_[i];
        if (locked) unlock();
        return i >= 0;
    }

    int snapshot(GwCmdShare* out, int cap) const noexcept {
        if (!out || cap <= 0) return 0;
        const bool locked = try_lock();
        const int n = n_ < cap ? n_ : cap;
        for (int i = 0; i < n; ++i) out[i] = rows_[i];
        if (locked) unlock();
        return n;
    }

    void clear() noexcept {
        const bool locked = try_lock();
        n_ = 0;
        if (locked) unlock();
    }

private:
    int find_locked(const char* id) const noexcept {
        for (int i = 0; i < n_; ++i) {
            if (std::strncmp(rows_[i].id, id, sizeof rows_[i].id) == 0) return i;
        }
        return -1;
    }
    bool try_lock() const noexcept {
        uint32_t expected = 0;
        for (int i = 0; i < 20000; ++i) {
            if (lock_.compare_exchange_weak(expected, 1, std::memory_order_acquire, std::memory_order_relaxed))
                return true;
            expected = 0;
        }
        return false;
    }
    void unlock() const noexcept { lock_.store(0, std::memory_order_release); }

    mutable std::atomic<uint32_t> lock_{0};
    mutable GwCmdShare rows_[kGwCap]{};
    mutable int n_{0};
};

// Recent option exercise / abandon progress shared across roles. The trading
// gateway writes each update; the console HTTP thread reads a snapshot.
inline constexpr int kExecLogCap = 64;
inline constexpr int kExecLogMsg = 200;

struct ExecLogRow {
    uint64_t tag{0};
    uint32_t name{0};
    uint32_t acct{0};
    int64_t qty{0};
    int64_t stamp_us{0};
    int32_t code{0};
    uint8_t kind{0};    // 1 exercise, 2 abandon
    uint8_t phase{0};   // 1 submitted, 2 working, 3 done, 4 rejected
    uint8_t origin{0};  // writer node + 1; 1 for a non-clustered process
    uint8_t pad{0};
    char msg[kExecLogMsg]{};
};
static_assert(sizeof(ExecLogRow) == 240, "exec log row matches cluster wire payload");

// Copies a counter status message into a fixed row without cutting a UTF-8
// sequence in half (the console parses the log as JSON).
inline void exec_copy_msg(char* dst, std::size_t cap, const char* src) noexcept {
    if (!dst || cap == 0) return;
    std::size_t k = 0;
    if (src) {
        while (src[k] && k + 1 < cap) {
            dst[k] = src[k];
            ++k;
        }
    }
    dst[k] = 0;
    if (!src || !src[k]) return;
    while (k > 0) {
        const unsigned char c = static_cast<unsigned char>(dst[k - 1]);
        if (c < 0x80) break;
        std::size_t j = k - 1;
        while (j > 0 && (static_cast<unsigned char>(dst[j]) & 0xC0) == 0x80) --j;
        const unsigned char lead = static_cast<unsigned char>(dst[j]);
        std::size_t len = 1;
        if ((lead & 0xE0) == 0xC0) len = 2;
        else if ((lead & 0xF0) == 0xE0) len = 3;
        else if ((lead & 0xF8) == 0xF0) len = 4;
        if (j + len <= k) break;
        k = j;
        dst[k] = 0;
    }
}

class ExecLogBoard {
public:
    // Updates the row for `tag`, or appends a new one. Oldest rows are recycled
    // once the fixed table is full.
    bool upsert(const ExecLogRow& row) noexcept {
        if (!row.tag) return false;
        const bool locked = try_lock();
        for (int i = 0; i < n_; ++i) {
            const int idx = (head_ + i) % kExecLogCap;
            if (rows_[idx].tag != row.tag) continue;
            rows_[idx] = row;
            if (locked) unlock();
            return true;
        }
        int idx = 0;
        if (n_ < kExecLogCap) {
            idx = (head_ + n_) % kExecLogCap;
            ++n_;
        } else {
            idx = head_;
            head_ = (head_ + 1) % kExecLogCap;
        }
        rows_[idx] = row;
        if (locked) unlock();
        return true;
    }

    void clear() noexcept {
        const bool locked = try_lock();
        head_ = 0;
        n_ = 0;
        if (locked) unlock();
    }

    // Copies the rows in chronological order. Returns the count.
    int recent(ExecLogRow* out, int cap) const noexcept {
        if (!out || cap <= 0) return 0;
        const bool locked = try_lock();
        const int n = n_ < cap ? n_ : cap;
        const int skip = n_ - n;
        for (int i = 0; i < n; ++i) out[i] = rows_[(head_ + skip + i) % kExecLogCap];
        if (locked) unlock();
        return n;
    }

private:
    bool try_lock() const noexcept {
        uint32_t expected = 0;
        for (int i = 0; i < 20000; ++i) {
            if (lock_.compare_exchange_weak(expected, 1, std::memory_order_acquire, std::memory_order_relaxed))
                return true;
            expected = 0;
        }
        return false;
    }
    void unlock() const noexcept { lock_.store(0, std::memory_order_release); }

    mutable std::atomic<uint32_t> lock_{0};
    ExecLogRow rows_[kExecLogCap]{};
    int head_{0};
    int n_{0};
};

struct alignas(64) MpShare {
    char magic[8]{};
    uint32_t version{0};
    uint32_t ready{0};

    // Market-data process writes, every other process reads.
    alignas(64) pitlane::MarketBoard live{};
    alignas(64) std::atomic<uint64_t> hop_seq{0};
    pitlane::HopLedger hops{};

    // Trading gateway resumes approved-order consumption from this position.
    // Persisted here so a restarted gateway neither replays sent orders nor
    // stalls the engine by leaving the last slot unacked.
    alignas(64) std::atomic<uint64_t> cur_td_order{0};

    // Role liveness, in microseconds. Purely diagnostic.
    alignas(64) std::atomic<int64_t> beat_md_us{0};
    std::atomic<int64_t> beat_td_us{0};
    std::atomic<int64_t> beat_engine_us{0};

    // The console's start/stop control reaches the gateway process through this
    // flag instead of calling into an in-process client.
    std::atomic<uint8_t> td_run_req{1};

    // Contracts the trading gateway fetched from the counter. The engine's HTTP
    // thread searches it with GET /api/instruments/search, so the console can
    // offer candidate instruments without a static catalog file.
    alignas(64) pitlane::InstrumentCatalog catalog{};

    // The console decides what the feed subscribes. Requests travel through a
    // bounded queue; the feed publishes each assigned name in the seat board so
    // the engine and the trading gateway translate codes without a local copy.
    alignas(64) pitlane::SubQueue subs{};
    alignas(64) pitlane::SeatBoard seats{};

    // Reserved once per engine start. Each engine gets its own tag-serial block
    // so a restart within the same ten-second window cannot mint a tag that the
    // previous process already used.
    std::atomic<uint32_t> tag_epoch{1};

    // Book-recovery handshake. The gateway stamps the trading day when its
    // counter reconcile finishes; the engine adopts the durable order rows and
    // applies any fill gap only after that. The epoch increments on every
    // gateway start so an engine that keeps running learns a td process was
    // replaced and re-runs adoption instead of trading on a stale book.
    alignas(64) std::atomic<uint32_t> recovery_epoch{0};
    std::atomic<uint32_t> recovery_acct{1};  // local account id this gateway books
    std::atomic<uint32_t> recovery_day{0};
    std::atomic<uint8_t> recovery_done{0};
    std::atomic<uint32_t> recovery_adopted{0};
    std::atomic<uint32_t> recovery_orphans{0};
    std::atomic<uint32_t> recovery_gaps{0};
    std::atomic<uint32_t> recovery_cancelled{0};
    std::atomic<uint8_t> recovery_alarm{0};  // unresolved orphans raised to critical

    // Consensus view for the local engine. The daemon on this host writes the
    // current term and whether this node leads; a host that runs an engine only
    // trades while it leads, so two engines cannot both send intents.
    alignas(64) std::atomic<uint32_t> cluster_term{0};
    std::atomic<uint8_t> cluster_leader{0};

    // Ledger refresh handshake across hosts. A newly started engine raises
    // ledger_req; its local daemon relays the request through the log. The
    // gateway daemon bumps ledger_pull when that committed request arrives, and
    // the trading gateway polls the counter at once instead of waiting for the
    // next scheduled refresh.
    std::atomic<uint8_t> ledger_req{0};
    alignas(64) std::atomic<uint32_t> ledger_pull{0};

    // Gateway registry across hosts. Roles stamp `local_gw`; the consensus
    // daemon forwards those rows and merges peers into `remote_gw`. The engine
    // console overlays both on gateways.conf, and writes operator start/stop
    // into `gw_cmds`, which the daemon relays and the owning role applies.
    alignas(64) GwBoard local_gw{};
    alignas(64) GwBoard remote_gw{};
    alignas(64) GwCmdBoard gw_cmds{};
    alignas(64) std::atomic<uint32_t> gw_cmd_seq{0};
    // Per-host monotonic stamp for a role's own gateway rows.
    std::atomic<uint32_t> gw_state_seq{0};
    // Consensus node id of this host, stamped into operator commands.
    std::atomic<uint32_t> cluster_node{0};

    // Per-process hop ledgers. The process that owns the samples writes one slot
    // about once a second; the console reads the copies. Same histograms as the
    // market-data ledger above: min / p50 / p99 / max, not a folded stack.
    alignas(64) ProcHopSlot proc_hop[kProcHopCap]{};

    // Out-of-process strategy seats publish their running row here. The engine
    // console reads both this table and its in-process StrategyRegistry.
    alignas(64) SeatPerfSlot seat_perf[pitlane::kMaxStrategySeats]{};

    // Option exercise / abandon progress, written by the trading gateway.
    alignas(64) ExecLogBoard exec_log{};

    // Local one-process-per-gateway lanes. The host bridge is the sole reader of
    // MD quote/ladder and TD report/ledger shard rings and the sole writer of TD
    // order shard rings, preserving every single-writer contract of the core.
    alignas(64) MdShard md_slots[kLocalGwCap]{};
    alignas(64) TdShard td_slots[kLocalGwCap]{};
};

// Node marker stamped into locally written exec rows so the consensus daemon
// forwards each row once and peers do not echo it back.
inline uint8_t mp_exec_origin(const MpShare* sh) noexcept {
    return static_cast<uint8_t>((sh ? sh->cluster_node.load(std::memory_order_relaxed) : 0u) + 1u);
}

using MapSwitch = pitlane::MapInfo;

inline int64_t mp_wall_us() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
}

// Publishes this role's gateway state. A role calls it on every transition and
// once a second while healthy so a daemon that starts late still learns it.
inline void mp_gw_state(MpShare* sh, const char* id, uint32_t acct, uint8_t kind, uint8_t state,
                        uint64_t events = 0, uint64_t prints = 0, uint64_t dropped = 0,
                        uint64_t bytes = 0, const char* conf = nullptr) noexcept {
    if (!sh || !id || !id[0]) return;
    GwShare row{};
    {
        std::size_t n = 0;
        while (n + 1 < sizeof row.id && id[n]) ++n;
        std::memcpy(row.id, id, n);
        row.id[n] = 0;
    }
    row.acct = acct;
    row.kind = kind;
    row.state = state;
    row.stamp_us = mp_wall_us();
    row.node = sh->cluster_node.load(std::memory_order_relaxed);
    row.seq = sh->gw_state_seq.fetch_add(1, std::memory_order_relaxed) + 1;
    row.events = events;
    row.prints = prints;
    row.dropped = dropped;
    row.bytes = bytes;
    if (conf) {
        std::size_t n = 0;
        while (n + 1 < sizeof row.conf && conf[n]) ++n;
        std::memcpy(row.conf, conf, n);
        row.conf[n] = 0;
    }
    (void)sh->local_gw.upsert(row);
}

// Consumes a console command for this gateway. `seen` is a per-role cursor, so
// a restarted process applies the latest command once and ignores old ones.
inline bool mp_gw_cmd(MpShare* sh, const char* id, uint32_t& seen, uint8_t& action) noexcept {
    if (!sh || !id || !id[0]) return false;
    GwCmdShare c{};
    if (!sh->gw_cmds.find(id, c)) return false;
    if (c.seq == seen) return false;
    seen = c.seq;
    action = c.action;
    return true;
}

// Writes an operator command. The origin node's daemon is the only one that
// forwards it, so the request reaches every host exactly once.
inline void mp_gw_cmd_send(MpShare* sh, const char* id, uint8_t action) noexcept {
    if (!sh || !id || !id[0]) return;
    GwCmdShare c{};
    std::snprintf(c.id, sizeof c.id, "%s", id);
    c.action = action;
    c.seq = sh->gw_cmd_seq.fetch_add(1, std::memory_order_relaxed) + 1;
    c.stamp_us = mp_wall_us();
    c.origin = sh->cluster_node.load(std::memory_order_relaxed);
    (void)sh->gw_cmds.upsert(c);
}

// A role that re-executes itself for a config change keeps its in-memory
// command cursor only until the exec. Removing the row makes the replacement's
// fresh cursor see no command, so the same restart is not replayed forever.
inline void mp_gw_cmd_clear(MpShare* sh, const char* id) noexcept {
    if (!sh || !id || !id[0]) return;
    (void)sh->gw_cmds.erase(id);
}

// Copies one process ledger into a named slot. The first publish claims an
// empty slot; later publishes of the same name overwrite that slot.
inline void mp_proc_hop_publish(MpShare* sh, const char* name, const pitlane::HopLedger& led,
                                int64_t now_us) noexcept {
    if (!sh || !name || !name[0]) return;
    int found = -1;
    int free_i = -1;
    for (int i = 0; i < kProcHopCap; ++i) {
        if (sh->proc_hop[i].name[0] == 0) {
            if (free_i < 0) free_i = i;
            continue;
        }
        if (std::strncmp(sh->proc_hop[i].name, name, kProcHopName) == 0) {
            found = i;
            break;
        }
    }
    if (found < 0) {
        if (free_i < 0) return;
        ProcHopSlot& row = sh->proc_hop[free_i];
        uint64_t expected = 0;
        if (!row.seq.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) return;
        std::snprintf(row.name, sizeof row.name, "%s", name);
        row.hops = led;
        row.stamp_us = now_us;
        std::atomic_thread_fence(std::memory_order_release);
        row.seq.store(2, std::memory_order_release);
        return;
    }
    ProcHopSlot& row = sh->proc_hop[found];
    const uint64_t seq = row.seq.load(std::memory_order_relaxed);
    const uint64_t base = seq & ~uint64_t{1};
    row.seq.store(base + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    row.hops = led;
    row.stamp_us = now_us;
    std::atomic_thread_fence(std::memory_order_release);
    row.seq.store(base + 2, std::memory_order_release);
}

// Copies one stable slot. Returns false when the slot is empty or the writer
// kept the seqlock odd across the retries.
inline bool mp_proc_hop_load(const ProcHopSlot& row, ProcHopView& out) noexcept {
    if (row.name[0] == 0) return false;
    for (int spin = 0; spin < 8; ++spin) {
        const uint64_t a = row.seq.load(std::memory_order_acquire);
        if (a & 1ull) continue;
        std::atomic_thread_fence(std::memory_order_acquire);
        ProcHopView tmp{};
        std::memcpy(tmp.name, row.name, sizeof tmp.name);
        tmp.stamp_us = row.stamp_us;
        tmp.hops = row.hops;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (row.seq.load(std::memory_order_acquire) == a) {
            out = tmp;
            return tmp.name[0] != 0;
        }
    }
    return false;
}

// Publishes one strategy seat row. Seat index is the slot; the caller fills
// row.origin=1 and row.seat so consumers can tell it apart from an in-process
// console instance.
inline void mp_strat_publish(MpShare* sh, int seat, const pitlane::StratRow& row, int64_t now_us) noexcept {
    if (!sh || seat < 0 || seat >= static_cast<int>(pitlane::kMaxStrategySeats)) return;
    SeatPerfSlot& slot = sh->seat_perf[seat];
    const uint64_t seq = slot.seq.load(std::memory_order_relaxed);
    const uint64_t base = seq & ~uint64_t{1};
    slot.seq.store(base + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    slot.stamp_us = now_us;
    slot.row = row;
    std::atomic_thread_fence(std::memory_order_release);
    slot.seq.store(base + 2, std::memory_order_release);
}

inline bool mp_strat_load(const SeatPerfSlot& slot, pitlane::StratRow& out, int64_t& stamp_us) noexcept {
    for (int spin = 0; spin < 8; ++spin) {
        const uint64_t a = slot.seq.load(std::memory_order_acquire);
        if (a & 1ull) continue;
        std::atomic_thread_fence(std::memory_order_acquire);
        pitlane::StratRow tmp = slot.row;
        const int64_t st = slot.stamp_us;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (slot.seq.load(std::memory_order_acquire) == a) {
            out = tmp;
            stamp_us = st;
            return tmp.id[0] != 0;
        }
    }
    out = pitlane::StratRow{};
    stamp_us = 0;
    return false;
}

inline pitlane::MapOpt mp_map_opt() noexcept {
    pitlane::MapOpt opt{};
    opt.hugepage = 0;
    opt.lock = 0;
    opt.prefault = 1;
    return opt;
}

inline std::size_t mp_share_bytes() noexcept { return sizeof(MpShare); }

// Creates or attaches the shared block. create also formats a blank or stale
// mapping under an exclusive lock, so two processes starting together agree on
// one layout. Returns the view or null; map holds the mapping on success.
inline MpShare* mp_share_open(const char* path, bool create, pitlane::MapInfo* map) noexcept {
    if (!path || !path[0] || !map) return nullptr;
    const pitlane::MapOpt opt = mp_map_opt();
    pitlane::MapInfo local{};
    const int rc = create ? pitlane::map_create(path, mp_share_bytes(), &local, opt)
                          : pitlane::map_attach(path, mp_share_bytes(), &local, opt);
    if (rc != 0) return nullptr;
    auto* share = static_cast<MpShare*>(local.addr);
    if (create && local.fd >= 0) {
        if (::flock(local.fd, LOCK_EX) != 0) {
            pitlane::map_release(&local);
            return nullptr;
        }
        if (std::memcmp(share->magic, kShareMagic, 8) != 0 || share->version != kShareVersion) {
            new (share) MpShare();
            std::memcpy(share->magic, kShareMagic, 8);
            share->version = kShareVersion;
            share->ready = 1;
        }
        ::flock(local.fd, LOCK_UN);
    }
    if (std::memcmp(share->magic, kShareMagic, 8) != 0 || share->version != kShareVersion) {
        pitlane::map_release(&local);
        return nullptr;
    }
    *map = local;
    return share;
}

// Drops a shared block. Offline operator action before a fresh session.
inline bool mp_share_reset(const char* path) noexcept {
    if (!path || !path[0]) return false;
    const int fd = ::open(path, O_RDWR | O_CREAT, 0644);
    if (fd < 0) return false;
    bool ok = ::flock(fd, LOCK_EX) == 0;
    if (ok) {
        ok = ::ftruncate(fd, 0) == 0 && ::ftruncate(fd, static_cast<off_t>(mp_share_bytes())) == 0;
        ::flock(fd, LOCK_UN);
    }
    ::close(fd);
    return ok;
}

// Truncates the desk file so the next attach formats it. Only call this when no
// other process is attached.
inline bool desk_reset(const char* path) noexcept {
    if (!path || !path[0]) return false;
    const int fd = ::open(path, O_RDWR | O_CREAT, 0644);
    if (fd < 0) return false;
    bool ok = ::flock(fd, LOCK_EX) == 0;
    if (ok) {
        ok = ::ftruncate(fd, 0) == 0 && ::ftruncate(fd, static_cast<off_t>(pitlane::desk_bytes())) == 0;
        ::flock(fd, LOCK_UN);
    }
    ::close(fd);
    return ok;
}

// Creates or attaches the desk without ever unlinking it. reset blanks the file
// first; otherwise an existing desk is reused and a blank one is formatted under
// the lock inside desk_view.
//
// Soft capacities from conf are applied only on a freshly formatted desk (reset
// or a still-blank mapping). Attach reuse keeps the depths already written into
// the rings; change [desk] caps only with --reset-desk before any role attaches.
// Map options stay on mp_map_opt (no hugepage / mlock by default) so a missing
// [map] section cannot pull trading onto hugepages.
inline pitlane::Desk* desk_open(const char* path, bool reset, pitlane::MapInfo* map,
                                const pitlane::PitConf* conf = nullptr) noexcept {
    if (!path || !path[0] || !map) return nullptr;
    if (reset && !desk_reset(path)) return nullptr;
    if (pitlane::map_create(path, pitlane::desk_bytes(), map, mp_map_opt()) != 0) return nullptr;
    bool fresh = reset;
    if (!fresh && map->addr) {
        const auto* probe = static_cast<const pitlane::Desk*>(map->addr);
        fresh = true;
        for (char c : probe->magic) {
            if (c != 0) {
                fresh = false;
                break;
            }
        }
    }
    pitlane::Desk* desk = pitlane::desk_view(map, 1);
    if (!desk) return nullptr;
    if (conf && fresh) {
        pitlane::PitConf tuned = *conf;
        (void)pitlane::conf_normalize(tuned, nullptr, 0);
        if (!pitlane::desk_apply_conf(*desk, tuned)) return nullptr;
    }
    return desk;
}

}  // namespace trading_mp
