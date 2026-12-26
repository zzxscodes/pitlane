#pragma once

// Operator attention model for the console.
//
// The console already knows every raw operational signal: engine state,
// channel liveness, gateway sessions, process inventory, role heartbeats,
// unacknowledged alarms and host thresholds. A grid of aggregate counters is
// not actionable, because the same numbers are detailed in the tables below
// and healthy values read exactly like broken ones. This header folds those
// signals into a ranked, bounded list of concrete items an operator has to
// act on. It is pure and deterministic so the classification rules can be
// model-checked exhaustively without a running desk.

#include "pitlane/ops/alarm.hpp"
#include "pitlane/ops/app_list.hpp"
#include "pitlane/ops/gateway.hpp"
#include "pitlane/ops/health.hpp"
#include "pitlane/ops/role_beat.hpp"
#include "pitlane/ops/status.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace trading_ops {

enum AttnSev : uint8_t { kAttnInfo = 1, kAttnWarn = 2, kAttnCritical = 3 };

enum AttnKind : uint8_t {
    kAttnSystem = 0,
    kAttnAlarm = 1,
    kAttnGateway = 2,
    kAttnProcess = 3,
    kAttnRole = 4,
    kAttnHost = 5,
};

enum AttnCode : uint8_t {
    kAttnSysInit = 0,
    kAttnSysPaused,
    kAttnSysHalted,
    kAttnSysStopping,
    kAttnMdDown,
    kAttnTdDown,
    kAttnAlarmWarn,
    kAttnAlarmCritical,
    kAttnGwStopped,
    kAttnGwFailed,
    kAttnProcStopped,
    kAttnProcFailed,
    kAttnProcMissing,
    kAttnProcDrift,
    kAttnRoleStale,
    kAttnHostCpu,
    kAttnHostMem,
    kAttnHostDisk,
    kAttnHostFds,
    kAttnHostHeartbeat,
    kAttnHostIoWait,
    kAttnCodeCount
};

inline const char* attn_sev_name(uint8_t sev) noexcept {
    if (sev >= kAttnCritical) return "critical";
    if (sev == kAttnWarn) return "warn";
    return "info";
}

inline const char* attn_kind_name(uint8_t kind) noexcept {
    switch (kind) {
        case kAttnSystem: return "system";
        case kAttnAlarm: return "alarm";
        case kAttnGateway: return "gateway";
        case kAttnProcess: return "process";
        case kAttnRole: return "role";
        case kAttnHost: return "host";
        default: return "unknown";
    }
}

inline const char* attn_code_name(uint8_t code) noexcept {
    switch (code) {
        case kAttnSysInit: return "sys_init";
        case kAttnSysPaused: return "sys_paused";
        case kAttnSysHalted: return "sys_halted";
        case kAttnSysStopping: return "sys_stopping";
        case kAttnMdDown: return "md_down";
        case kAttnTdDown: return "td_down";
        case kAttnAlarmWarn: return "alarm_warn";
        case kAttnAlarmCritical: return "alarm_critical";
        case kAttnGwStopped: return "gw_stopped";
        case kAttnGwFailed: return "gw_failed";
        case kAttnProcStopped: return "proc_stopped";
        case kAttnProcFailed: return "proc_failed";
        case kAttnProcMissing: return "proc_missing";
        case kAttnProcDrift: return "proc_drift";
        case kAttnRoleStale: return "role_stale";
        case kAttnHostCpu: return "host_cpu";
        case kAttnHostMem: return "host_mem";
        case kAttnHostDisk: return "host_disk";
        case kAttnHostFds: return "host_fds";
        case kAttnHostHeartbeat: return "host_heartbeat";
        case kAttnHostIoWait: return "host_iowait";
        default: return "unknown";
    }
}

enum {
    kAttnTargetCap = 32,
    kAttnDetailCap = 96,
    kAttnMaxGw = 16,
    kAttnMaxApps = 32,
    kAttnMaxRoles = 4,
    kAttnMaxAlarms = 32,
    // All possible issues fit in one bounded batch: system state and channels
    // (3), alarms (32), gateways (16), processes (up to two each, 64), roles (4)
    // and host health bits (6).
    kAttnMaxBatch = 160,
    // What the console renders without scrolling; totals still carry the rest.
    kAttnMaxOut = 32,
};

struct AttentionGateway {
    const char* id;
    uint8_t state;
    uint8_t auto_start;
};

struct AttentionApp {
    const char* name;
    uint8_t enabled;
    uint8_t health; // pitlane::AppHealth
    uint8_t drift;  // running process parameters differ from the config file
};

struct AttentionRole {
    const char* name;
    uint8_t state; // pitlane::RoleState
    int64_t age_us;
};

struct AttentionAlarm {
    uint64_t seq;
    uint8_t sev; // pitlane::AlarmSev
    const char* kind;
    const char* text;
};

struct AttentionInput {
    uint8_t state; // StatusSnapshot::state
    uint8_t halted;
    uint8_t md_up;
    uint8_t td_up;
    uint8_t host_level; // pitlane::HealthState
    uint8_t host_bits;
    int gw_n;
    AttentionGateway gw[kAttnMaxGw];
    int app_n;
    AttentionApp app[kAttnMaxApps];
    int role_n;
    AttentionRole role[kAttnMaxRoles];
    int alarm_n;
    AttentionAlarm alarm[kAttnMaxAlarms];
};

struct AttentionItem {
    uint8_t sev;
    uint8_t kind;
    uint8_t code;
    uint64_t ref; // alarm seq, role age in us, otherwise 0
    char target[kAttnTargetCap];
    char detail[kAttnDetailCap];
};

struct AttentionSummary {
    int count;
    int critical;
    int warn;
    int info;
    uint8_t truncated;
};

// Copies a UTF-8 string into a fixed buffer without splitting a code point, so
// a clipped alarm text still renders cleanly in the console.
inline void attn_copy_utf8(char* dst, std::size_t cap, const char* src) noexcept {
    if (!dst || cap == 0) return;
    std::size_t o = 0;
    if (src) {
        const unsigned char* p = reinterpret_cast<const unsigned char*>(src);
        while (p[o] != 0) {
            std::size_t len = 1;
            const unsigned char c = p[o];
            if (c >= 0xF0)
                len = 4;
            else if (c >= 0xE0)
                len = 3;
            else if (c >= 0xC0)
                len = 2;
            if (o + len >= cap) break;
            bool ok = true;
            for (std::size_t k = 1; k < len; ++k)
                if ((p[o + k] & 0xC0) != 0x80) ok = false;
            if (!ok) {
                len = 1;
            }
            for (std::size_t k = 0; k < len; ++k) dst[o + k] = static_cast<char>(p[o + k]);
            o += len;
        }
    }
    dst[o] = 0;
}

namespace attention_detail {

inline bool same_key(const AttentionItem& a, const AttentionItem& b) noexcept {
    if (a.kind != b.kind || a.code != b.code || std::strcmp(a.target, b.target) != 0) return false;
    // Each open alarm needs its own confirm, so the sequence is part of the key;
    // every other category is keyed by its subject (gateway, process, role, metric).
    return a.kind != kAttnAlarm || a.ref == b.ref;
}

inline bool less(const AttentionItem& a, const AttentionItem& b) noexcept {
    if (a.sev != b.sev) return a.sev > b.sev;
    if (a.kind != b.kind) return a.kind < b.kind;
    const int c = std::strcmp(a.target, b.target);
    if (c != 0) return c < 0;
    if (a.code != b.code) return a.code < b.code;
    return a.ref < b.ref;
}

inline void push(AttentionItem* all, int& n, uint8_t sev, uint8_t kind, uint8_t code, const char* target,
                 const char* detail, uint64_t ref) noexcept {
    if (n >= kAttnMaxBatch) return;
    AttentionItem it{};
    it.sev = sev;
    it.kind = kind;
    it.code = code;
    it.ref = ref;
    attn_copy_utf8(it.target, sizeof it.target, target);
    attn_copy_utf8(it.detail, sizeof it.detail, detail);
    for (int i = 0; i < n; ++i)
        if (same_key(all[i], it)) return;
    all[n++] = it;
}

inline void push_host(AttentionItem* all, int& n, uint8_t sev, const char* target, uint8_t code) noexcept {
    push(all, n, sev, kAttnHost, code, target, "", 0);
}

} // namespace attention_detail

// Builds the ranked attention list from one snapshot of the desk's signals.
// Returns the number of items written (at most `cap`); `sum` always reports
// the full totals, and `truncated` marks that more issues exist than fit.
inline int build_attention(const AttentionInput& in, AttentionItem* out, int cap, AttentionSummary* sum) noexcept {
    AttentionItem all[kAttnMaxBatch]{};
    int n = 0;
    using namespace attention_detail;

    // Engine state and channel liveness.
    if (in.halted || in.state == 3)
        push(all, n, kAttnCritical, kAttnSystem, kAttnSysHalted, "", "", 0);
    else if (in.state == 4)
        push(all, n, kAttnWarn, kAttnSystem, kAttnSysStopping, "", "", 0);
    else if (in.state == 2)
        push(all, n, kAttnWarn, kAttnSystem, kAttnSysPaused, "", "", 0);
    else if (in.state == 0)
        push(all, n, kAttnWarn, kAttnSystem, kAttnSysInit, "", "", 0);
    if (in.state == 1 || in.state == 2 || in.state == 3) {
        if (!in.md_up) push(all, n, kAttnWarn, kAttnSystem, kAttnMdDown, "", "", 0);
        if (!in.td_up) push(all, n, kAttnCritical, kAttnSystem, kAttnTdDown, "", "", 0);
    }

    // Unacknowledged alarms: critical and warn need a person, info is for the log.
    for (int i = 0; i < in.alarm_n; ++i) {
        const AttentionAlarm& a = in.alarm[i];
        if (a.sev == pitlane::kAlarmCritical)
            push(all, n, kAttnCritical, kAttnAlarm, kAttnAlarmCritical, a.kind ? a.kind : "", a.text, a.seq);
        else if (a.sev == pitlane::kAlarmWarn)
            push(all, n, kAttnWarn, kAttnAlarm, kAttnAlarmWarn, a.kind ? a.kind : "", a.text, a.seq);
    }

    // Gateways: a failed session is always an issue; a stopped one only when
    // it is configured to start with the desk. A stopped manual gateway is a
    // deliberate operator choice and stays off this list.
    for (int i = 0; i < in.gw_n; ++i) {
        const AttentionGateway& g = in.gw[i];
        if (!g.id || !g.id[0]) continue;
        if (g.state == pitlane::kGwFailed)
            push(all, n, kAttnCritical, kAttnGateway, kAttnGwFailed, g.id, "", 0);
        else if (g.state == pitlane::kGwStopped && g.auto_start)
            push(all, n, kAttnWarn, kAttnGateway, kAttnGwStopped, g.id, "", 0);
    }

    // Process inventory: only enabled rows that should be running. Disabled and
    // unknown rows do not describe a failure of this deployment.
    for (int i = 0; i < in.app_n; ++i) {
        const AttentionApp& a = in.app[i];
        if (!a.name || !a.name[0] || !a.enabled) continue;
        const pitlane::AppHealth h = static_cast<pitlane::AppHealth>(a.health);
        switch (h) {
            case pitlane::AppHealth::Running:
                if (a.drift)
                    push(all, n, kAttnWarn, kAttnProcess, kAttnProcDrift, a.name, "", 0);
                break;
            case pitlane::AppHealth::Stopped:
                push(all, n, kAttnWarn, kAttnProcess, kAttnProcStopped, a.name, "", 0);
                break;
            case pitlane::AppHealth::Failed:
                push(all, n, kAttnCritical, kAttnProcess, kAttnProcFailed, a.name, "", 0);
                break;
            case pitlane::AppHealth::Missing:
                push(all, n, kAttnCritical, kAttnProcess, kAttnProcMissing, a.name, "", 0);
                break;
            default:
                break;
        }
    }

    // Role heartbeats: only a role that stamped and then went quiet is stalled.
    // Unknown means the deployment does not run it, which is not an incident.
    for (int i = 0; i < in.role_n; ++i) {
        const AttentionRole& r = in.role[i];
        if (!r.name || !r.name[0]) continue;
        if (r.state == static_cast<uint8_t>(pitlane::RoleState::Stale))
            push(all, n, kAttnWarn, kAttnRole, kAttnRoleStale, r.name, "", static_cast<uint64_t>(r.age_us));
    }

    // Host thresholds: one item per tripped metric so the operator knows which
    // resource crossed its limit, at the level health_eval assigned.
    const uint8_t host_sev = in.host_level >= 2 ? kAttnCritical : kAttnWarn;
    if (in.host_level > 0) {
        if (in.host_bits & pitlane::kHealthCpu) push_host(all, n, host_sev, "cpu", kAttnHostCpu);
        if (in.host_bits & pitlane::kHealthMem) push_host(all, n, host_sev, "mem", kAttnHostMem);
        if (in.host_bits & pitlane::kHealthDisk) push_host(all, n, host_sev, "disk", kAttnHostDisk);
        if (in.host_bits & pitlane::kHealthFds) push_host(all, n, host_sev, "fds", kAttnHostFds);
        if (in.host_bits & pitlane::kHealthHeartbeat) push_host(all, n, host_sev, "heartbeat", kAttnHostHeartbeat);
        if (in.host_bits & pitlane::kHealthIoWait) push_host(all, n, host_sev, "iowait", kAttnHostIoWait);
    }

    // Stable insertion sort: severity first, then category, target and code.
    for (int i = 1; i < n; ++i) {
        AttentionItem key = all[i];
        int j = i - 1;
        while (j >= 0 && less(key, all[j])) {
            all[j + 1] = all[j];
            --j;
        }
        all[j + 1] = key;
    }

    int critical = 0, warn = 0, info = 0;
    for (int i = 0; i < n; ++i) {
        if (all[i].sev >= kAttnCritical) ++critical;
        else if (all[i].sev == kAttnWarn) ++warn;
        else ++info;
    }
    const int limit = cap > 0 ? cap : 0;
    const int written = n < limit ? n : limit;
    if (out)
        for (int i = 0; i < written; ++i) out[i] = all[i];
    if (sum) {
        sum->count = n;
        sum->critical = critical;
        sum->warn = warn;
        sum->info = info;
        sum->truncated = n > written ? 1 : 0;
    }
    return written;
}

} // namespace trading_ops
