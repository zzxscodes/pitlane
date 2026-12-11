#pragma once

#ifdef PITLANE_LATENCY_PROBES
#include "t2t_probe.hpp"
#endif

// Shared helpers for the multi-process live roles: clock, run directory,
// log naming, the fixed-capacity message boxes, and the engine/ops edges that
// every role process uses. Split out of mp_roles.hpp so each role only depends
// on this small shared surface.

#include "adapters/registry.hpp"
#include "collector/md_raw.hpp"
#include "full_flow.hpp"
#include "mp_share.hpp"
#include "ops.hpp"
#include "order_recovery.hpp"
#include "pitlane/book/venue.hpp"
#include "pitlane/desk/config.hpp"
#include "pitlane/desk/instmap.hpp"
#include "pitlane/desk/tape_rec.hpp"
#include "pitlane/study/mbo_tape.hpp"
#include "pitlane/time/cycle.hpp"
#include "pitlane/util/spin.hpp"
#include "pitlane/util/wirelog.hpp"

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <new>
#include <signal.h>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace trading_mp {

// A role process restarts itself after a remote config edit: the console
// cannot signal a process on another host, so the owning host's daemon writes
// the file and queues a restart command. Re-exec keeps the pid and the
// deployment layout (cwd, environment, argv) exactly as the launcher started
// it, and works with or without a supervisor.
inline int g_role_argc = 0;
inline char** g_role_argv = nullptr;

inline void role_set_argv(int argc, char** argv) noexcept {
    g_role_argc = argc;
    g_role_argv = argv;
}

[[noreturn]] inline void role_reexec(const char* tag) noexcept {
    std::printf("[mp] %s re-exec for config change\n", tag && tag[0] ? tag : "role");
    std::fflush(stdout);
    std::fflush(stderr);
    // Counter sessions, log files and the shared mapping are reopened by the
    // replacement. Closing the inherited descriptors first avoids keeping an
    // old venue socket or log handle alive across the exec.
    for (int fd = 3; fd < 4096; ++fd) ::close(fd);
    if (g_role_argv && g_role_argc > 0) ::execv("/proc/self/exe", g_role_argv);
    ::_exit(127);
}

// True for a role child forked by the --mp supervisor. The supervisor owns
// start/stop/restart of those processes through the shared command board; a
// gateway started by hand (--role md|td --gw-id ...) instead follows the same
// command board inside its own loop, so an operator can still control it from
// the console without a supervisor.
inline bool role_supervised() noexcept {
    const char* v = std::getenv("PITLANE_MP_SUPERVISED");
    return v && v[0] == '1';
}

inline int64_t now_us() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
}

inline bool role_mkdir(const char* path) noexcept {
    if (!path || !path[0]) return false;
    if (::mkdir(path, 0755) == 0) return true;
    return errno == EEXIST;
}

// Writes role-local logs next to the configured log so three processes never
// interleave a shared stream.
inline void role_log_path(const char* base, const char* role, char* out, std::size_t cap) noexcept {
    if (!base || !base[0]) {
        std::snprintf(out, cap, "wire-%s.log", role);
        return;
    }
    const char* slash = std::strrchr(base, '/');
    const char* dot = std::strrchr(base, '.');
    if (dot && (!slash || dot > slash)) {
        std::snprintf(out, cap, "%.*s-%s%s", static_cast<int>(dot - base), base, role, dot);
    } else {
        std::snprintf(out, cap, "%s-%s", base, role);
    }
}

// Bounded single-producer/single-consumer box. The CTP callbacks are the sole
// producer; the role loop is the sole consumer. The lock covers the rare case
// of more than one callback thread inside the adapter.
template <typename T, int Cap>
struct Box {
    T slot[Cap]{};
    // The adapter callbacks share head and serialize with lock; the role loop is
    // the only consumer, so peek/pop stay lock-free and never pulse the producer's
    // cache line while polling an empty box.
    alignas(pitlane::kCacheLine) std::atomic<uint32_t> head{0};
    alignas(pitlane::kCacheLine) std::atomic<uint32_t> tail{0};
    alignas(pitlane::kCacheLine) std::atomic_flag lock = ATOMIC_FLAG_INIT;

    void guard() noexcept {
        while (lock.test_and_set(std::memory_order_acquire)) pitlane::cpu_relax();
    }
    void unguard() noexcept { lock.clear(std::memory_order_release); }

    bool push(const T& v) noexcept {
        guard();
        const uint32_t h = head.load(std::memory_order_relaxed);
        const uint32_t t = tail.load(std::memory_order_acquire);
        if (h - t >= static_cast<uint32_t>(Cap)) {
            unguard();
            return false;
        }
        slot[h % Cap] = v;
        head.store(h + 1, std::memory_order_release);
        unguard();
        return true;
    }
    bool peek(T& v) const noexcept {
        const uint32_t h = head.load(std::memory_order_acquire);
        const uint32_t t = tail.load(std::memory_order_relaxed);
        if (h == t) return false;
        v = slot[t % Cap];
        return true;
    }
    bool pop(T& v) noexcept {
        const uint32_t h = head.load(std::memory_order_acquire);
        const uint32_t t = tail.load(std::memory_order_relaxed);
        if (h == t) return false;
        v = slot[t % Cap];
        tail.store(t + 1, std::memory_order_release);
        return true;
    }
};

struct LedgerMsg {
    uint8_t kind{1};  // 1 assets, 2 positions
    uint8_t pad[7]{};
    int64_t stamp_us{0};
    int n_assets{0};
    int n_positions{0};
    pitlane::LedgerAsset assets[8];
    pitlane::LedgerPosition positions[64];
};

struct ReportMsg {
    pitlane::Report report{};
};

// Bridge from the engine's OMS to the trading gateway. The engine publishes an
// approved order after pre-trade risk and OMS admission; a strategy process
// writes the separate intent ring instead.
struct EngineCtx {
    pitlane::Desk* desk{nullptr};
    // Audience of an approved order. Co-located hosts name the gateway reader;
    // a distributed host names the relay reader instead (or both).
    uint64_t order_mask{1ull << pitlane::kGateReader};
    // Set only on a distributed host that runs the engine. Approved orders may
    // leave only while this node leads the consensus group.
    std::atomic<uint8_t>* leader_gate{nullptr};
    // Single-host multi-gateway direct path: approved orders are written
    // straight into the target TD shard ring (one SPSC hop from engine to the
    // independent gateway process), bypassing the host supervisor entirely.
    MpShare* share{nullptr};
    bool shard_orders{false};
    int td_count{0};
    uint32_t td_slot[kLocalGwCap]{};
    uint32_t td_acct[kLocalGwCap]{};
};

inline int engine_send_shard(EngineCtx* ctx, const pitlane::Intent& in, uint32_t acct) noexcept {
    if (!ctx || !ctx->share) return 1;
    for (int i = 0; i < ctx->td_count; ++i) {
        if (ctx->td_acct[i] != acct) continue;
        const uint32_t slot = ctx->td_slot[i];
        if (slot >= kLocalGwCap) return 1;
        if (ctx->share->td_slots[slot].active.load(std::memory_order_acquire) == 0) return 1;
        return ctx->share->td_slots[slot].orders.publish(in, 0) ? 0 : 1;
    }
    return 1;
}

inline int engine_send(void* user, const pitlane::Intent& in) {
    auto* ctx = static_cast<EngineCtx*>(user);
    if (!ctx) return 1;
    if (ctx->leader_gate && ctx->leader_gate->load(std::memory_order_acquire) == 0) return 1;
    if (ctx->shard_orders) return engine_send_shard(ctx, in, in.acct ? in.acct : 1);
    if (!ctx->desk) return 1;
    return ctx->desk->orders.publish(in, ctx->order_mask) ? 0 : 1;
}

inline int engine_cancel(void* user, uint64_t tag, uint32_t name, uint32_t acct) {
    auto* ctx = static_cast<EngineCtx*>(user);
    if (!ctx) return 1;
    if (ctx->leader_gate && ctx->leader_gate->load(std::memory_order_acquire) == 0) return 1;
    pitlane::Intent pull{};
    pull.tag = tag;
    pull.name = name;
    pull.acct = acct;
    pull.act = static_cast<uint8_t>(pitlane::Act::Pull);
    pull.stamp_us = now_us();
    if (ctx->shard_orders) {
        if (!ctx->share) return 1;
        if (acct != 0) return engine_send_shard(ctx, pull, acct);
        // An account-less pull (cancel-all) reaches every live trading leg.
        int accepted = 0;
        for (int i = 0; i < ctx->td_count; ++i) {
            const uint32_t slot = ctx->td_slot[i];
            if (slot >= kLocalGwCap || ctx->share->td_slots[slot].active.load(std::memory_order_acquire) == 0)
                continue;
            if (ctx->share->td_slots[slot].orders.publish(pull, 0)) ++accepted;
        }
        return accepted > 0 ? 0 : 1;
    }
    if (!ctx->desk) return 1;
    return ctx->desk->orders.publish(pull, ctx->order_mask) ? 0 : 1;
}

inline int engine_exec_shard(EngineCtx* ctx, const pitlane::ExecNote& note, uint32_t acct) noexcept {
    if (!ctx || !ctx->share) return 1;
    for (int i = 0; i < ctx->td_count; ++i) {
        if (ctx->td_acct[i] != acct) continue;
        const uint32_t slot = ctx->td_slot[i];
        if (slot >= kLocalGwCap) return 1;
        if (ctx->share->td_slots[slot].active.load(std::memory_order_acquire) == 0) return 1;
        return ctx->share->td_slots[slot].execs.publish(note, 0) ? 0 : 1;
    }
    return 1;
}

// Routes one option exercise/abandon note to the gateway that owns `acct`.
// Direct topology writes the per-gateway shard lane; the bridge topology uses
// the desk execs ring consumed by the trading role.
inline int engine_exec(void* user, const pitlane::ExecNote& note) {
    auto* ctx = static_cast<EngineCtx*>(user);
    if (!ctx) return 1;
    if (ctx->leader_gate && ctx->leader_gate->load(std::memory_order_acquire) == 0) return 1;
    if (ctx->shard_orders) return engine_exec_shard(ctx, note, note.acct ? note.acct : 1);
    if (!ctx->desk) return 1;
    return ctx->desk->execs.publish(note, 0) ? 0 : 1;
}

// Account trade gate for a distributed engine. A funding account may send only
// while a trading gateway row for that account is running, wherever that
// gateway process lives. This is the same fail-closed rule the co-located
// paper router applies with its in-process venue table.
// Lock-free account gate for the local direct topology. The TD shard's
// `active` atomic is published by the independent gateway process itself, so
// the order hot path does not have to lock and snapshot the shared gateway
// board on every submit.
inline bool direct_acct_gate(void* user, uint32_t acct) noexcept {
    auto* ctx = static_cast<EngineCtx*>(user);
    if (!ctx || !ctx->share) return false;
    for (int i = 0; i < ctx->td_count; ++i) {
        if (ctx->td_acct[i] != acct) continue;
        const uint32_t slot = ctx->td_slot[i];
        if (slot >= kLocalGwCap) return false;
        return ctx->share->td_slots[slot].active.load(std::memory_order_acquire) != 0;
    }
    return false;
}

inline bool engine_acct_gate(void* user, uint32_t acct) noexcept {
    auto* sh = static_cast<MpShare*>(user);
    if (!sh) return false;
    trading_mp::GwShare rows[trading_mp::kGwCap];
    for (int pass = 0; pass < 2; ++pass) {
        const int n = pass == 0 ? sh->local_gw.snapshot(rows, trading_mp::kGwCap)
                                : sh->remote_gw.snapshot(rows, trading_mp::kGwCap);
        for (int i = 0; i < n; ++i) {
            if (rows[i].kind != static_cast<uint8_t>(pitlane::kGwTd)) continue;
            if (rows[i].acct != acct) continue;
            if (rows[i].state == static_cast<uint8_t>(pitlane::kGwRunning)) return true;
        }
    }
    return false;
}

// Reports carry the counter's events. Terminal reports put the cumulative
// filled quantity in qty so the flow can still wait for late trade reports.
inline void apply_report(pitlane::FullFlow& flow, const pitlane::Report& r, int64_t now) noexcept {
    const int64_t at = r.stamp_us > 0 ? r.stamp_us : now;
    switch (static_cast<pitlane::Phase>(r.phase)) {
        case pitlane::Phase::Working:
            flow.push_ack(r.tag, 0, 0, at);
            break;
        case pitlane::Phase::Partial:
            flow.push_trade(r.tag, r.px, r.qty, at);
            break;
        case pitlane::Phase::Filled:
        case pitlane::Phase::Cancelled:
            flow.push_done(r.tag, r.qty, static_cast<int>(r.why), at);
            break;
        case pitlane::Phase::Denied:
            flow.push_reject(r.tag, static_cast<int>(r.why), at);
            break;
        default:
            break;
    }
}

// Gateway controls from the console set a shared command; the owning role on
// this host or another one applies it.
inline int mp_gw_start(void* user, const char* id) {
    mp_gw_cmd_send(static_cast<MpShare*>(user), id, 1);
    return 0;
}
inline int mp_gw_stop(void* user, const char* id) {
    mp_gw_cmd_send(static_cast<MpShare*>(user), id, 0);
    return 0;
}
inline void mp_ledger_poll(void*) {}

// Defined in roles/roles_td.hpp; declared here so the md and tape roles can use
// them without depending on the CTP trading client.
inline int split_idd_list(const char* list, char out[][24], int cap) noexcept;
inline void role_ops_paths(const char* ops_conf, char* gw_path, int gw_cap, char* acc_path, int acc_cap) noexcept;

}  // namespace trading_mp
