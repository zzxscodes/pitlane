// Bounded exhaustive / model-checking verification for the console operator
// attention model. Compares the real classifier against an independent
// reference over the full cartesian product of small per-category domains and
// randomized mixed inputs, and checks the ranked output invariants.

#include "ops/ops_attention.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

int g_fails = 0;

void expect(bool cond, const char* what) {
    if (cond) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++g_fails;
}

uint64_t xorshift(uint64_t& s) {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return s;
}

using trading_ops::AttentionAlarm;
using trading_ops::AttentionApp;
using trading_ops::AttentionGateway;
using trading_ops::AttentionInput;
using trading_ops::AttentionItem;
using trading_ops::AttentionRole;
using trading_ops::AttentionSummary;

struct RefItem {
    uint8_t sev;
    uint8_t kind;
    uint8_t code;
    uint64_t ref;
    std::string target;
    std::string detail;
};

// Independent reference model: enumerates the same rules without sharing the
// insertion/sort/dedupe code of the implementation.
std::vector<RefItem> ref_build(const AttentionInput& in) {
    std::vector<RefItem> out;
    const auto add = [&](uint8_t sev, uint8_t kind, uint8_t code, const std::string& target, const std::string& detail,
                         uint64_t ref) {
        for (const RefItem& e : out) {
            if (e.kind != kind || e.code != code || e.target != target) continue;
            if (kind != trading_ops::kAttnAlarm || e.ref == ref) return;
        }
        RefItem it{};
        it.sev = sev;
        it.kind = kind;
        it.code = code;
        it.ref = ref;
        it.target = target;
        it.detail = detail;
        out.push_back(it);
    };
    if (in.halted || in.state == 3)
        add(trading_ops::kAttnCritical, trading_ops::kAttnSystem, trading_ops::kAttnSysHalted, "", "", 0);
    if (!(in.halted || in.state == 3) && in.state == 4)
        add(trading_ops::kAttnWarn, trading_ops::kAttnSystem, trading_ops::kAttnSysStopping, "", "", 0);
    if (!(in.halted || in.state == 3) && in.state == 2)
        add(trading_ops::kAttnWarn, trading_ops::kAttnSystem, trading_ops::kAttnSysPaused, "", "", 0);
    if (!(in.halted || in.state == 3) && in.state == 0)
        add(trading_ops::kAttnWarn, trading_ops::kAttnSystem, trading_ops::kAttnSysInit, "", "", 0);
    if (in.state == 1 || in.state == 2 || in.state == 3) {
        if (!in.md_up) add(trading_ops::kAttnWarn, trading_ops::kAttnSystem, trading_ops::kAttnMdDown, "", "", 0);
        if (!in.td_up) add(trading_ops::kAttnCritical, trading_ops::kAttnSystem, trading_ops::kAttnTdDown, "", "", 0);
    }
    for (int i = 0; i < in.alarm_n; ++i) {
        const AttentionAlarm& a = in.alarm[i];
        const std::string kind = a.kind ? a.kind : "";
        const std::string detail = a.text ? a.text : "";
        if (a.sev == pitlane::kAlarmCritical)
            add(trading_ops::kAttnCritical, trading_ops::kAttnAlarm, trading_ops::kAttnAlarmCritical, kind, detail,
                a.seq);
        if (a.sev == pitlane::kAlarmWarn)
            add(trading_ops::kAttnWarn, trading_ops::kAttnAlarm, trading_ops::kAttnAlarmWarn, kind, detail, a.seq);
    }
    for (int i = 0; i < in.gw_n; ++i) {
        const AttentionGateway& g = in.gw[i];
        if (!g.id || !g.id[0]) continue;
        if (g.state == pitlane::kGwFailed)
            add(trading_ops::kAttnCritical, trading_ops::kAttnGateway, trading_ops::kAttnGwFailed, g.id, "", 0);
        if (g.state == pitlane::kGwStopped && g.auto_start)
            add(trading_ops::kAttnWarn, trading_ops::kAttnGateway, trading_ops::kAttnGwStopped, g.id, "", 0);
    }
    for (int i = 0; i < in.app_n; ++i) {
        const AttentionApp& a = in.app[i];
        if (!a.name || !a.name[0] || !a.enabled) continue;
        const pitlane::AppHealth h = static_cast<pitlane::AppHealth>(a.health);
        if (h == pitlane::AppHealth::Running && a.drift)
            add(trading_ops::kAttnWarn, trading_ops::kAttnProcess, trading_ops::kAttnProcDrift, a.name, "", 0);
        if (h == pitlane::AppHealth::Stopped)
            add(trading_ops::kAttnWarn, trading_ops::kAttnProcess, trading_ops::kAttnProcStopped, a.name, "", 0);
        if (h == pitlane::AppHealth::Failed)
            add(trading_ops::kAttnCritical, trading_ops::kAttnProcess, trading_ops::kAttnProcFailed, a.name, "", 0);
        if (h == pitlane::AppHealth::Missing)
            add(trading_ops::kAttnCritical, trading_ops::kAttnProcess, trading_ops::kAttnProcMissing, a.name, "", 0);
    }
    for (int i = 0; i < in.role_n; ++i) {
        const AttentionRole& r = in.role[i];
        if (!r.name || !r.name[0]) continue;
        if (r.state == static_cast<uint8_t>(pitlane::RoleState::Stale))
            add(trading_ops::kAttnWarn, trading_ops::kAttnRole, trading_ops::kAttnRoleStale, r.name, "",
                static_cast<uint64_t>(r.age_us));
    }
    if (in.host_level > 0) {
        const uint8_t sev = in.host_level >= 2 ? trading_ops::kAttnCritical : trading_ops::kAttnWarn;
        if (in.host_bits & pitlane::kHealthCpu)
            add(sev, trading_ops::kAttnHost, trading_ops::kAttnHostCpu, "cpu", "", 0);
        if (in.host_bits & pitlane::kHealthMem)
            add(sev, trading_ops::kAttnHost, trading_ops::kAttnHostMem, "mem", "", 0);
        if (in.host_bits & pitlane::kHealthDisk)
            add(sev, trading_ops::kAttnHost, trading_ops::kAttnHostDisk, "disk", "", 0);
        if (in.host_bits & pitlane::kHealthFds)
            add(sev, trading_ops::kAttnHost, trading_ops::kAttnHostFds, "fds", "", 0);
        if (in.host_bits & pitlane::kHealthHeartbeat)
            add(sev, trading_ops::kAttnHost, trading_ops::kAttnHostHeartbeat, "heartbeat", "", 0);
        if (in.host_bits & pitlane::kHealthIoWait)
            add(sev, trading_ops::kAttnHost, trading_ops::kAttnHostIoWait, "iowait", "", 0);
    }
    std::stable_sort(out.begin(), out.end(), [](const RefItem& a, const RefItem& b) {
        if (a.sev != b.sev) return a.sev > b.sev;
        if (a.kind != b.kind) return a.kind < b.kind;
        if (a.target != b.target) return a.target < b.target;
        if (a.code != b.code) return a.code < b.code;
        return a.ref < b.ref;
    });
    return out;
}

std::string utf8_prefix(const char* src, std::size_t cap) {
    std::size_t o = 0;
    while (src[o]) {
        std::size_t len = 1;
        const unsigned char c = static_cast<unsigned char>(src[o]);
        if (c >= 0xF0) len = 4;
        else if (c >= 0xE0) len = 3;
        else if (c >= 0xC0) len = 2;
        if (o + len >= cap) break;
        o += len;
    }
    return std::string(src, o);
}

// Compares one input against the reference model and checks output invariants.
bool check_case(const AttentionInput& in, const char* tag) {
    RefItem exp[trading_ops::kAttnMaxBatch];
    const std::vector<RefItem> ref = ref_build(in);
    const int rn = static_cast<int>(ref.size());
    expect(rn <= trading_ops::kAttnMaxBatch, "reference batch bound");
    for (int i = 0; i < rn; ++i) exp[i] = ref[i];

    AttentionItem got[trading_ops::kAttnMaxOut]{};
    AttentionSummary sum{};
    const int n = trading_ops::build_attention(in, got, trading_ops::kAttnMaxOut, &sum);
    const int cap = trading_ops::kAttnMaxOut;
    const int want_n = rn < cap ? rn : cap;
    if (n != want_n || sum.count != rn) {
        std::fprintf(stderr, "fail: %s count got=%d sum=%d want=%d\n", tag, n, sum.count, rn);
        ++g_fails;
        return false;
    }
    int crit = 0, warn = 0, info = 0;
    for (const RefItem& e : ref) {
        if (e.sev >= trading_ops::kAttnCritical) ++crit;
        else if (e.sev == trading_ops::kAttnWarn) ++warn;
        else ++info;
    }
    expect(sum.critical == crit && sum.warn == warn && sum.info == info, "severity totals");
    expect((sum.truncated != 0) == (rn > cap), "truncation flag");
    for (int i = 0; i < n; ++i) {
        const AttentionItem& g = got[i];
        const RefItem& e = exp[i];
        if (g.sev != e.sev || g.kind != e.kind || g.code != e.code || g.ref != e.ref ||
            std::strcmp(g.target, e.target.c_str()) != 0 || std::strcmp(g.detail, e.detail.c_str()) != 0) {
            std::fprintf(stderr, "fail: %s item %d mismatch got=(%u,%u,%u,%s,%s) want=(%u,%u,%u,%s,%s)\n", tag, i,
                         g.sev, g.kind, g.code, g.target, g.detail, e.sev, e.kind, e.code, e.target.c_str(),
                         e.detail.c_str());
            ++g_fails;
            return false;
        }
        if (i > 0) {
            const AttentionItem& p = got[i - 1];
            const bool ordered = p.sev != g.sev ? p.sev > g.sev
                                 : p.kind != g.kind ? p.kind < g.kind
                                 : std::strcmp(p.target, g.target) < 0 ||
                                   (std::strcmp(p.target, g.target) == 0 && (p.code < g.code || (p.code == g.code && p.ref <= g.ref)));
            expect(ordered, "ranked order");
        }
        expect(std::strlen(g.target) < sizeof g.target, "target terminated");
        expect(std::strlen(g.detail) < sizeof g.detail, "detail terminated");
    }

    // cap=0 still reports the full summary and writes nothing.
    AttentionSummary zero{};
    const int zn = trading_ops::build_attention(in, got, 0, &zero);
    expect(zn == 0 && zero.count == rn && zero.truncated == (rn > 0 ? 1 : 0), "zero-cap summary");

    // Determinism: identical inputs produce identical ranked output.
    AttentionItem again[trading_ops::kAttnMaxOut]{};
    AttentionSummary sum2{};
    const int n2 = trading_ops::build_attention(in, again, cap, &sum2);
    expect(n2 == n && std::memcmp(got, again, static_cast<std::size_t>(n) * sizeof(AttentionItem)) == 0,
           "deterministic output");
    return true;
}

AttentionInput base_input() {
    AttentionInput in{};
    in.state = 1;
    in.md_up = 1;
    in.td_up = 1;
    return in;
}

void test_exhaustive_system() {
    for (int state = 0; state <= 4; ++state)
        for (int halted = 0; halted <= 1; ++halted)
            for (int md = 0; md <= 1; ++md)
                for (int td = 0; td <= 1; ++td) {
                    AttentionInput in = base_input();
                    in.state = static_cast<uint8_t>(state);
                    in.halted = static_cast<uint8_t>(halted);
                    in.md_up = static_cast<uint8_t>(md);
                    in.td_up = static_cast<uint8_t>(td);
                    const std::string tag = "system(" + std::to_string(state) + "," + std::to_string(halted) + "," +
                                            std::to_string(md) + "," + std::to_string(td) + ")";
                    check_case(in, tag.c_str());
                }
}

void test_exhaustive_gateways() {
    static const char* names[2] = {"ctp-md", "xtp-td"};
    for (int a = 0; a < 2; ++a)
        for (int s0 = 0; s0 <= 3; ++s0)
            for (int b = 0; b < 2; ++b)
                for (int s1 = 0; s1 <= 3; ++s1) {
                    AttentionInput in = base_input();
                    in.gw_n = 2;
                    in.gw[0] = {names[0], static_cast<uint8_t>(s0), static_cast<uint8_t>(a)};
                    in.gw[1] = {names[1], static_cast<uint8_t>(s1), static_cast<uint8_t>(b)};
                    const std::string tag = "gateways";
                    check_case(in, tag.c_str());
                }
    // Duplicate rows collapse to one item per (kind, code, target).
    AttentionInput dup = base_input();
    dup.gw_n = 2;
    dup.gw[0] = {"ctp-md", pitlane::kGwFailed, 1};
    dup.gw[1] = {"ctp-md", pitlane::kGwFailed, 1};
    AttentionItem out[4]{};
    AttentionSummary sum{};
    expect(trading_ops::build_attention(dup, out, 4, &sum) == 1 && sum.count == 1, "gateway dedupe");
}

void test_exhaustive_apps() {
    static const char* names[2] = {"engine", "xtp-td"};
    for (int en = 0; en <= 1; ++en)
        for (int h = 0; h <= 5; ++h)
            for (int drift = 0; drift <= 1; ++drift) {
                AttentionInput in = base_input();
                in.app_n = 1;
                in.app[0] = {names[0], static_cast<uint8_t>(en), static_cast<uint8_t>(h),
                             static_cast<uint8_t>(drift)};
                const std::string tag = "apps";
                check_case(in, tag.c_str());
            }
    // A running app with drift is one warn; stopped with drift stays one warn.
    AttentionInput in = base_input();
    in.app_n = 2;
    in.app[0] = {names[0], 1, static_cast<uint8_t>(pitlane::AppHealth::Running), 1};
    in.app[1] = {names[1], 1, static_cast<uint8_t>(pitlane::AppHealth::Stopped), 1};
    AttentionItem out[trading_ops::kAttnMaxOut]{};
    AttentionSummary sum{};
    trading_ops::build_attention(in, out, trading_ops::kAttnMaxOut, &sum);
    expect(sum.count == 2 && sum.warn == 2, "drift and stopped stay separate");
}

void test_roles_and_alarms() {
    AttentionInput in = base_input();
    in.role_n = 3;
    in.role[0] = {"md", static_cast<uint8_t>(pitlane::RoleState::Live), 1000};
    in.role[1] = {"td", static_cast<uint8_t>(pitlane::RoleState::Stale), 5000000};
    in.role[2] = {"engine", static_cast<uint8_t>(pitlane::RoleState::Unknown), 0};
    AttentionItem out[trading_ops::kAttnMaxOut]{};
    AttentionSummary sum{};
    trading_ops::build_attention(in, out, trading_ops::kAttnMaxOut, &sum);
    expect(sum.count == 1 && out[0].code == trading_ops::kAttnRoleStale && std::strcmp(out[0].target, "td") == 0 &&
               out[0].ref == 5000000, "role stale only");

    for (int sev = 0; sev <= 2; ++sev) {
        for (int same = 0; same <= 1; ++same) {
            AttentionInput al = base_input();
            al.alarm_n = same ? 2 : 1;
            al.alarm[0] = {11, static_cast<uint8_t>(sev), "risk", "risk guard tripped"};
            if (same) al.alarm[1] = {12, static_cast<uint8_t>(sev), "risk", "second open alarm stays separate"};
            const std::string tag = "alarms";
            check_case(al, tag.c_str());
        }
    }
    // Two open alarms of the same kind are two items because each is confirmed
    // by its own sequence; repeating one sequence still collapses.
    AttentionInput al = base_input();
    al.alarm_n = 3;
    al.alarm[0] = {11, pitlane::kAlarmWarn, "jump", "first"};
    al.alarm[1] = {11, pitlane::kAlarmWarn, "jump", "duplicate seq"};
    al.alarm[2] = {12, pitlane::kAlarmWarn, "jump", "second"};
    AttentionItem aout[8]{};
    AttentionSummary asum{};
    expect(trading_ops::build_attention(al, aout, 8, &asum) == 2 && asum.warn == 2, "alarm seq keys");
}

void test_exhaustive_host() {
    for (int level = 0; level <= 2; ++level)
        for (int bits = 0; bits <= 63; ++bits) {
            AttentionInput in = base_input();
            in.host_level = static_cast<uint8_t>(level);
            in.host_bits = static_cast<uint8_t>(bits);
            const std::string tag = "host";
            check_case(in, tag.c_str());
        }
    // level 0 silences bits; level 1 is warn and level 2 is critical.
    AttentionInput in = base_input();
    in.host_level = 0;
    in.host_bits = 0xff;
    AttentionItem out[8]{};
    AttentionSummary sum{};
    expect(trading_ops::build_attention(in, out, 8, &sum) == 0, "host level 0 quiet");
    in.host_level = 1;
    in.host_bits = pitlane::kHealthCpu | pitlane::kHealthDisk;
    trading_ops::build_attention(in, out, 8, &sum);
    expect(sum.count == 2 && sum.warn == 2 && out[0].sev == trading_ops::kAttnWarn, "host warn level");
    in.host_level = 2;
    trading_ops::build_attention(in, out, 8, &sum);
    expect(sum.count == 2 && sum.critical == 2, "host critical level");
}

void test_utf8_and_names() {
    // A clipped Chinese alarm text must stop on a code-point boundary.
    char long_text[256]{};
    for (int i = 0; i < 60 && i * 3 + 3 < static_cast<int>(sizeof long_text); ++i) {
        long_text[i * 3] = static_cast<char>(0xE9);
        long_text[i * 3 + 1] = static_cast<char>(0x99);
        long_text[i * 3 + 2] = static_cast<char>(0x90); // 3-byte code point
    }
    AttentionInput in = base_input();
    in.alarm_n = 1;
    in.alarm[0] = {7, pitlane::kAlarmCritical, "risk", long_text};
    AttentionItem out[4]{};
    AttentionSummary sum{};
    trading_ops::build_attention(in, out, 4, &sum);
    expect(sum.count == 1, "utf8 alarm present");
    const std::string want = utf8_prefix(long_text, sizeof out[0].detail);
    expect(std::strcmp(out[0].detail, want.c_str()) == 0, "utf8 boundary truncation");
    expect(std::strlen(out[0].detail) < sizeof out[0].detail, "utf8 cap");

    // Every code has a distinct, non-unknown name so the console can localize.
    for (int c = 0; c < trading_ops::kAttnCodeCount; ++c) {
        const char* name = trading_ops::attn_code_name(static_cast<uint8_t>(c));
        expect(name && name[0] && std::strcmp(name, "unknown") != 0, "code name present");
        for (int d = c + 1; d < trading_ops::kAttnCodeCount; ++d)
            expect(std::strcmp(name, trading_ops::attn_code_name(static_cast<uint8_t>(d))) != 0, "code name unique");
    }
    for (int k = 0; k <= trading_ops::kAttnHost; ++k) {
        const char* name = trading_ops::attn_kind_name(static_cast<uint8_t>(k));
        expect(name && name[0] && std::strcmp(name, "unknown") != 0, "kind name present");
    }
}

void test_random_mixed() {
    uint64_t seed = 0x9e3779b97f4a7c15ull;
    static const char* gw_names[3] = {"ctp-md", "ctp-td", "xtp-md"};
    static const char* app_names[4] = {"engine", "md", "td", "console"};
    static const char* role_names[3] = {"md", "td", "engine"};
    static const char* alarm_kinds[3] = {"risk", "gateway", "session"};
    for (int iter = 0; iter < 50000; ++iter) {
        AttentionInput in{};
        in.state = static_cast<uint8_t>(xorshift(seed) % 5);
        in.halted = static_cast<uint8_t>(xorshift(seed) % 2);
        in.md_up = static_cast<uint8_t>(xorshift(seed) % 2);
        in.td_up = static_cast<uint8_t>(xorshift(seed) % 2);
        in.host_level = static_cast<uint8_t>(xorshift(seed) % 3);
        in.host_bits = static_cast<uint8_t>(xorshift(seed) & 63u);
        in.gw_n = static_cast<int>(xorshift(seed) % 4);
        for (int i = 0; i < in.gw_n; ++i) {
            in.gw[i].id = gw_names[xorshift(seed) % 3];
            in.gw[i].state = static_cast<uint8_t>(xorshift(seed) % 4);
            in.gw[i].auto_start = static_cast<uint8_t>(xorshift(seed) % 2);
        }
        in.app_n = static_cast<int>(xorshift(seed) % 5);
        for (int i = 0; i < in.app_n; ++i) {
            in.app[i].name = app_names[xorshift(seed) % 4];
            in.app[i].enabled = static_cast<uint8_t>(xorshift(seed) % 2);
            in.app[i].health = static_cast<uint8_t>(xorshift(seed) % 6);
            in.app[i].drift = static_cast<uint8_t>(xorshift(seed) % 2);
        }
        in.role_n = static_cast<int>(xorshift(seed) % 4);
        for (int i = 0; i < in.role_n; ++i) {
            in.role[i].name = role_names[xorshift(seed) % 3];
            in.role[i].state = static_cast<uint8_t>(xorshift(seed) % 3);
            in.role[i].age_us = static_cast<int64_t>(xorshift(seed) % 90000000u);
        }
        in.alarm_n = static_cast<int>(xorshift(seed) % 5);
        for (int i = 0; i < in.alarm_n; ++i) {
            in.alarm[i].seq = 100 + i;
            in.alarm[i].sev = static_cast<uint8_t>(xorshift(seed) % 3);
            in.alarm[i].kind = alarm_kinds[xorshift(seed) % 3];
            in.alarm[i].text = "alarm text";
        }
        const std::string tag = "random#" + std::to_string(iter);
        if (!check_case(in, tag.c_str()) && g_fails > 8) return;
    }
}

} // namespace

int main() {
    test_exhaustive_system();
    test_exhaustive_gateways();
    test_exhaustive_apps();
    test_roles_and_alarms();
    test_exhaustive_host();
    test_utf8_and_names();
    test_random_mixed();
    if (g_fails) {
        std::fprintf(stderr, "%d attention check(s) failed\n", g_fails);
        return 1;
    }
    std::printf("ops attention checks passed\n");
    return 0;
}
