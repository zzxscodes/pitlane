// Shared parsing and configuration helpers for the ops console adapter.

#pragma once

#include "same_strat.hpp"
#include "adapters/instrument_catalog.hpp"
#include "pitlane/ops/breaker.hpp"
#include "pitlane/ops/command.hpp"
#include "pitlane/ops/instruments.hpp"
#include "pitlane/ops/policy.hpp"
#include "pitlane/order/netting.hpp"
#include "pitlane/order/precheck.hpp"
#include "pitlane/strat/pair.hpp"
#include "pitlane/study/factor.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pitlane {
class FullFlow;
}

namespace trading_ops {

// Resolve a venue's split-close rule in priority order: explicit per-instrument
// override, then the symbol's exchange suffix, then the counter catalog's
// exchange field, else plain. No product list is hardcoded.
inline int8_t resolve_close_style(const char* code, const pitlane::InstrSpec* spec,
                                  const pitlane::CatalogEntry* entry) noexcept {
    if (spec && spec->close_style_set)
        return spec->close_style == pitlane::CloseStyle::SplitYday ? 1 : 0;
    if (code && code[0]) {
        if (pitlane::close_style_of(code) == pitlane::CloseStyle::SplitYday) return 1;
        if (entry && pitlane::exchange_split_close(entry->exchange)) return 1;
    }
    return 0;
}

// Returns the value start after an object key. The quote must follow `{` or `,`
// (whitespace allowed) and close before `:`, so a key name never matches the
// same text inside a string value, such as {"action":"password"}.
inline const char* json_field(const char* s, uint32_t n, const char* key) noexcept {
    if (!s || n == 0 || !key || !*key) return nullptr;
    char pat[40];
    std::snprintf(pat, sizeof pat, "\"%s\"", key);
    const std::size_t plen = std::strlen(pat);
    const char* end = s + n;
    for (const char* p = std::strstr(s, pat); p; p = std::strstr(p + plen, pat)) {
        const char* b = p;
        while (b > s && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\r' || b[-1] == '\n')) --b;
        if (b != s && b[-1] != '{' && b[-1] != ',') continue;
        const char* q = p + plen;
        while (q < end && (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n')) ++q;
        if (q < end && *q == ':') return q + 1;
    }
    return nullptr;
}

inline bool key_i64(const char* s, uint32_t n, const char* key, int64_t& out) noexcept {
    const char* p = json_field(s, n, key);
    if (!p) return false;
    const char* end = s + n;
    while (p < end && (*p == ' ' || *p == '\t')) ++p;
    char* stop = nullptr;
    const long long v = std::strtoll(p, &stop, 10);
    if (stop == p) return false;
    out = v;
    return true;
}

inline bool key_str(const char* s, uint32_t n, const char* key, char* out, int cap) noexcept {
    if (!out || cap <= 0) return false;
    const char* p = json_field(s, n, key);
    if (!p) return false;
    const char* end = s + n;
    while (p < end && (*p == ' ' || *p == '\t')) ++p;
    if (p >= end || *p != '"') return false;
    ++p;
    int i = 0;
    while (p < end && *p != '"' && i + 1 < cap) out[i++] = *p++;
    out[i] = 0;
    return p < end;
}

// Parses `key=123` from a query string (no quotes, unlike JSON).
inline bool query_i64(const char* q, const char* key, int64_t& out) noexcept {
    if (!q || !key || !*key) return false;
    const std::size_t klen = std::strlen(key);
    const char* p = q;
    while ((p = std::strstr(p, key)) != nullptr) {
        const bool boundary = (p == q) || p[-1] == '&' || p[-1] == '?';
        if (boundary && p[klen] == '=') {
            char* stop = nullptr;
            const long long v = std::strtoll(p + klen + 1, &stop, 10);
            if (stop != p + klen + 1) {
                out = v;
                return true;
            }
        }
        p += klen;
    }
    return false;
}

// Decodes `%XX` in place; `+` is left alone because it is a literal here.
inline void url_decode(char* s) noexcept {
    char* w = s;
    for (const char* r = s; *r; ++r) {
        if (*r == '%' && r[1] && r[2]) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hex(r[1]);
            const int lo = hex(r[2]);
            if (hi >= 0 && lo >= 0) {
                *w++ = static_cast<char>(hi * 16 + lo);
                r += 2;
                continue;
            }
        }
        *w++ = *r;
    }
    *w = 0;
}

// Copies a `key=value` query parameter into `out` and percent-decodes it.
inline bool query_str(const char* q, const char* key, char* out, int cap) noexcept {
    if (!q || !key || !*key || !out || cap <= 0) return false;
    const std::size_t klen = std::strlen(key);
    const char* p = q;
    while ((p = std::strstr(p, key)) != nullptr) {
        const bool boundary = (p == q) || p[-1] == '&' || p[-1] == '?';
        if (boundary && p[klen] == '=') {
            p += klen + 1;
            int i = 0;
            while (*p && *p != '&' && i + 1 < cap) out[i++] = *p++;
            out[i] = 0;
            url_decode(out);
            return true;
        }
        p += klen;
    }
    return false;
}

inline int key_legs(const char* s, uint32_t n, pitlane::OpsLeg* legs, int max) noexcept {
    const char* p = n ? std::strstr(s, "\"legs\"") : nullptr;
    if (!p) return -1;
    p = std::strchr(p, '[');
    if (!p) return -1;
    ++p;
    int count = 0;
    while (*p && *p != ']') {
        const char* obj = std::strchr(p, '{');
        if (!obj) break;
        const char* close = std::strchr(obj, '}');
        if (!close) return -1;
        char tmp[512];
        const std::size_t len = static_cast<std::size_t>(close - obj) + 1;
        if (len >= sizeof tmp) return -1;
        std::memcpy(tmp, obj, len);
        tmp[len] = 0;
        int64_t name = 0;
        int64_t target = 0;
        if (!key_i64(tmp, static_cast<uint32_t>(len), "name", name)) return -1;
        if (!key_i64(tmp, static_cast<uint32_t>(len), "target", target)) return -1;
        if (count < max) {
            legs[count].name = static_cast<uint32_t>(name);
            legs[count].target = target;
        }
        ++count;
        p = close + 1;
    }
    return count > max ? -1 : count;
}

// Parses a named array of netting rows: `acct`, `counter`, `name`, `side`, `qty`.
// Account and counter are optional and stay zero when absent.
inline constexpr int kNetRows = pitlane::kOpsNetRowsMax;

inline int key_net_rows_named(const char* s, uint32_t n, const char* field, pitlane::NetOrder* rows,
                              int max) noexcept {
    const char* p = json_field(s, n, field);
    if (!p) return -1;
    p = std::strchr(p, '[');
    if (!p) return -1;
    ++p;
    int count = 0;
    while (*p && *p != ']') {
        const char* obj = std::strchr(p, '{');
        if (!obj) break;
        const char* close = std::strchr(obj, '}');
        if (!close) return -1;
        char tmp[512];
        const std::size_t len = static_cast<std::size_t>(close - obj) + 1;
        if (len >= sizeof tmp) return -1;
        std::memcpy(tmp, obj, len);
        tmp[len] = 0;
        int64_t acct = 0;
        int64_t counter = 0;
        int64_t name = 0;
        int64_t side = 0;
        int64_t qty = 0;
        if (!key_i64(tmp, static_cast<uint32_t>(len), "name", name)) return -1;
        if (!key_i64(tmp, static_cast<uint32_t>(len), "side", side)) return -1;
        if (!key_i64(tmp, static_cast<uint32_t>(len), "qty", qty)) return -1;
        (void)key_i64(tmp, static_cast<uint32_t>(len), "acct", acct);
        (void)key_i64(tmp, static_cast<uint32_t>(len), "counter", counter);
        if (count < max) {
            rows[count].acct = static_cast<uint32_t>(acct);
            rows[count].counter = static_cast<uint32_t>(counter);
            rows[count].name = static_cast<uint32_t>(name);
            rows[count].side = static_cast<uint8_t>(side);
            rows[count].qty = qty;
        }
        ++count;
        p = close + 1;
    }
    return count > max ? -1 : count;
}

inline int key_net_rows(const char* s, uint32_t n, pitlane::NetOrder* rows, int max) noexcept {
    return key_net_rows_named(s, n, "rows", rows, max);
}

// Reads `key = value` pairs. Returns false only when the file cannot be opened.
// `bind` may be null when the caller does not want to reload the listen address.
inline bool load_ops_conf(const char* path, pitlane::OpsPolicy& pol, uint16_t& port, char* root, int cap,
                          char* bind = nullptr, int bind_cap = 0) noexcept {
    std::FILE* f = std::fopen(path, "r");
    if (!f) return false;
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == 0 || *p == '\n' || *p == '\r' || *p == '#' || *p == '[') continue;
        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* key = p;
        char* val = eq + 1;
        char* ke = key + std::strlen(key);
        while (ke > key && (ke[-1] == ' ' || ke[-1] == '\t')) *--ke = 0;
        while (*val == ' ' || *val == '\t') ++val;
        char* ve = val + std::strlen(val);
        while (ve > val && (ve[-1] == '\n' || ve[-1] == '\r' || ve[-1] == ' ' || ve[-1] == '\t')) *--ve = 0;
        const long long v = std::strtoll(val, nullptr, 10);
        if (std::strcmp(key, "port") == 0) port = static_cast<uint16_t>(v);
        else if (std::strcmp(key, "doc_root") == 0) std::snprintf(root, static_cast<std::size_t>(cap), "%s", val);
        else if (std::strcmp(key, "bind") == 0 && bind && bind_cap > 0)
            std::snprintf(bind, static_cast<std::size_t>(bind_cap), "%s", val);
        else if (std::strcmp(key, "max_manual_qty") == 0) pol.max_manual_qty = v;
        else if (std::strcmp(key, "max_manual_notional") == 0) pol.max_manual_notional = v;
        else if (std::strcmp(key, "max_manual_per_min") == 0) pol.max_manual_per_min = static_cast<int32_t>(v);
        else if (std::strcmp(key, "max_daily_loss") == 0) pol.max_daily_loss = v;
        else if (std::strcmp(key, "max_drawdown_ppm") == 0) pol.max_drawdown_ppm = v;
        else if (std::strcmp(key, "max_reject_ppm") == 0) pol.max_reject_ppm = static_cast<int32_t>(v);
        else if (std::strcmp(key, "stale_tick_us") == 0) pol.stale_tick_us = v;
        else if (std::strcmp(key, "max_jump_ppm") == 0) pol.max_jump_ppm = v;
        else if (std::strcmp(key, "risk_guard") == 0) pol.risk_guard = v != 0 ? 1 : 0;
        else if (std::strcmp(key, "strategy_breaker") == 0) pol.strategy_breaker = v != 0 ? 1 : 0;
        else if (std::strcmp(key, "strategy_reject_limit") == 0)
            pol.strategy_reject_limit = static_cast<int32_t>(v);
        else if (std::strcmp(key, "strategy_pause_us") == 0) pol.strategy_pause_us = v;
        else if (std::strcmp(key, "session_gate") == 0) pol.session_gate = v != 0 ? 1 : 0;
        else if (std::strcmp(key, "session_auction_price") == 0) pol.session_auction_price = v != 0 ? 1 : 0;
        else if (std::strcmp(key, "mon_cpu_ppm") == 0) pol.limits.cpu_ppm = v;
        else if (std::strcmp(key, "mon_mem_ppm") == 0) pol.limits.mem_ppm = v;
        else if (std::strcmp(key, "mon_disk_ppm") == 0) pol.limits.disk_ppm = v;
        else if (std::strcmp(key, "mon_fds") == 0) pol.limits.fds = v;
        else if (std::strcmp(key, "mon_heartbeat_us") == 0) pol.limits.heartbeat_us = v;
        else if (std::strcmp(key, "mon_iowait_ppm") == 0) pol.limits.iowait_ppm = v;
        else if (std::strcmp(key, "mon_order_cnt_1m") == 0) pol.limits.order_cnt_1m = v;
        else if (std::strcmp(key, "mon_place_amount_1m") == 0) pol.limits.place_amount_1m = v;
        else if (std::strcmp(key, "mon_cancel_cnt_1s") == 0) pol.limits.cancel_cnt_1s = v;
        else if (std::strcmp(key, "mon_count_cancel_ratio_ppm") == 0) pol.limits.count_cancel_ratio_ppm = v;
        else if (std::strcmp(key, "mon_amount_cancel_ratio_ppm") == 0) pol.limits.amount_cancel_ratio_ppm = v;
        else if (std::strcmp(key, "role_stale_us") == 0) pol.role_stale_us = v;
        else if (std::strcmp(key, "basket_legs") == 0) pol.basket_legs = static_cast<int32_t>(v);
        else if (std::strcmp(key, "basket_slots") == 0) pol.basket_slots = static_cast<int32_t>(v);
        else if (std::strcmp(key, "algo_slots") == 0) pol.algo_slots = static_cast<int32_t>(v);
        else if (std::strcmp(key, "algo_curve") == 0) pol.algo_curve = static_cast<int32_t>(v);
        else if (std::strcmp(key, "cond_slots") == 0) pol.cond_slots = static_cast<int32_t>(v);
        else if (std::strcmp(key, "chase_slots") == 0) pol.chase_slots = static_cast<int32_t>(v);
        else if (std::strcmp(key, "netting_rows") == 0) pol.netting_rows = static_cast<int32_t>(v);
        else if (std::strcmp(key, "risk_exempt") == 0)
            std::snprintf(pol.risk_exempt, sizeof pol.risk_exempt, "%s", val);
    }
    std::fclose(f);
    auto clamp_cap = [](int32_t& x, int32_t max) { x = x < 1 ? 1 : (x > max ? max : x); };
    clamp_cap(pol.basket_legs, pitlane::kOpsBasketLegsMax);
    clamp_cap(pol.basket_slots, pitlane::kOpsBasketSlotsMax);
    clamp_cap(pol.algo_slots, pitlane::kOpsAlgoSlotsMax);
    clamp_cap(pol.algo_curve, pitlane::kOpsCurveMax);
    clamp_cap(pol.cond_slots, pitlane::kOpsCondSlotsMax);
    clamp_cap(pol.chase_slots, pitlane::kOpsChaseSlotsMax);
    clamp_cap(pol.netting_rows, pitlane::kOpsNetRowsMax);
    clamp_cap(pol.strategy_reject_limit, 1000000);
    if (pol.strategy_pause_us < 0) pol.strategy_pause_us = 0;
    if (pol.strategy_pause_us > 86400000000ll) pol.strategy_pause_us = 86400000000ll;
    return true;
}

// Rewrites only the breaker-related keys in ops.conf, preserving comments and
// every other line. Used by POST /api/risk/breaker so an operator can see and
// edit the effective policy in the console without restating the whole file.
inline bool save_ops_breaker_conf(const char* path, const pitlane::OpsPolicy& pol) noexcept {
    if (!path || !path[0]) return false;
    struct KeyVal {
        const char* key;
        long long val;
    };
    const KeyVal kv[] = {
        {"risk_guard", static_cast<long long>(pol.risk_guard)},
        {"max_daily_loss", static_cast<long long>(pol.max_daily_loss)},
        {"max_drawdown_ppm", static_cast<long long>(pol.max_drawdown_ppm)},
        {"max_reject_ppm", static_cast<long long>(pol.max_reject_ppm)},
        {"stale_tick_us", static_cast<long long>(pol.stale_tick_us)},
        {"strategy_breaker", static_cast<long long>(pol.strategy_breaker)},
        {"strategy_reject_limit", static_cast<long long>(pol.strategy_reject_limit)},
        {"strategy_pause_us", static_cast<long long>(pol.strategy_pause_us)},
    };
    constexpr int n = static_cast<int>(sizeof kv / sizeof kv[0]);
    bool seen[n]{};
    char tmp[640];
    std::snprintf(tmp, sizeof tmp, "%s.tmp", path);
    std::FILE* in = std::fopen(path, "r");
    std::FILE* out = std::fopen(tmp, "w");
    if (!out) {
        if (in) std::fclose(in);
        return false;
    }
    if (!in) {
        std::fprintf(out, "# Persisted by /api/risk/breaker; applied at startup.\n");
    } else {
        char line[512];
        while (std::fgets(line, sizeof line, in)) {
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            int idx = -1;
            if (*p && *p != '#' && *p != '[') {
                const char* eq = std::strchr(p, '=');
                if (eq) {
                    const char* ke = eq;
                    while (ke > p && (ke[-1] == ' ' || ke[-1] == '\t')) --ke;
                    const std::size_t klen = static_cast<std::size_t>(ke - p);
                    char key[64];
                    if (klen > 0 && klen < sizeof key) {
                        std::memcpy(key, p, klen);
                        key[klen] = 0;
                        for (int i = 0; i < n; ++i) {
                            if (std::strcmp(key, kv[i].key) == 0) {
                                idx = i;
                                break;
                            }
                        }
                    }
                }
            }
            if (idx >= 0) {
                std::fprintf(out, "%s = %lld\n", kv[idx].key, kv[idx].val);
                seen[idx] = true;
            } else {
                std::fputs(line, out);
                const std::size_t len = std::strlen(line);
                if (len > 0 && line[len - 1] != '\n') std::fputc('\n', out);
            }
        }
        std::fclose(in);
    }
    for (int i = 0; i < n; ++i)
        if (!seen[i]) std::fprintf(out, "%s = %lld\n", kv[i].key, kv[i].val);
    const bool ok = std::fflush(out) == 0;
    std::fclose(out);
    if (!ok) {
        std::remove(tmp);
        return false;
    }
    if (std::rename(tmp, path) != 0) {
        std::remove(tmp);
        return false;
    }
    return true;
}

// Persisted risk limits. The console writes this file after every accepted
// /api/risk/limits update, and startup applies it before the first order, so a
// restart cannot silently restore the compiled defaults.
inline bool load_risk_limits(const char* path, pitlane::RmsLimits& lim) noexcept {
    std::FILE* f = std::fopen(path, "r");
    if (!f) return false;
    char line[192];
    while (std::fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == 0 || *p == '\n' || *p == '\r' || *p == '#') continue;
        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* key = p;
        char* val = eq + 1;
        char* ke = key + std::strlen(key);
        while (ke > key && (ke[-1] == ' ' || ke[-1] == '\t')) *--ke = 0;
        const long long v = std::strtoll(val, nullptr, 10);
        if (v < 0) continue;
        if (std::strcmp(key, "max_order_qty") == 0) lim.max_order_qty = v;
        else if (std::strcmp(key, "max_order_notional") == 0) lim.max_order_notional = v;
        else if (std::strcmp(key, "max_pos_long") == 0) lim.max_pos_long = v;
        else if (std::strcmp(key, "max_pos_short") == 0) lim.max_pos_short = v;
        else if (std::strcmp(key, "max_daily_notional") == 0) lim.max_daily_notional = v;
        else if (std::strcmp(key, "price_band_ppm") == 0) lim.price_band_ppm = static_cast<int32_t>(v);
        else if (std::strcmp(key, "tick_size") == 0) lim.tick_size = v;
        else if (std::strcmp(key, "lot_size") == 0) lim.lot_size = v;
        else if (std::strcmp(key, "max_orders_per_sec") == 0) lim.max_orders_per_sec = static_cast<int32_t>(v);
        else if (std::strcmp(key, "max_live_orders") == 0) lim.max_live_orders = static_cast<int32_t>(v);
    }
    std::fclose(f);
    return true;
}

inline bool save_risk_limits(const char* path, const pitlane::RmsLimits& lim) noexcept {
    if (!path || !path[0]) return false;
    char tmp[640];
    std::snprintf(tmp, sizeof tmp, "%s.tmp", path);
    std::FILE* f = std::fopen(tmp, "w");
    if (!f) return false;
    std::fprintf(f,
                 "# Persisted by /api/risk/limits; applied at startup.\n"
                 "max_order_qty = %lld\n"
                 "max_order_notional = %lld\n"
                 "max_pos_long = %lld\n"
                 "max_pos_short = %lld\n"
                 "max_daily_notional = %lld\n"
                 "price_band_ppm = %lld\n"
                 "tick_size = %lld\n"
                 "lot_size = %lld\n"
                 "max_orders_per_sec = %lld\n"
                 "max_live_orders = %lld\n",
                 static_cast<long long>(lim.max_order_qty), static_cast<long long>(lim.max_order_notional),
                 static_cast<long long>(lim.max_pos_long), static_cast<long long>(lim.max_pos_short),
                 static_cast<long long>(lim.max_daily_notional), static_cast<long long>(lim.price_band_ppm),
                 static_cast<long long>(lim.tick_size), static_cast<long long>(lim.lot_size),
                 static_cast<long long>(lim.max_orders_per_sec), static_cast<long long>(lim.max_live_orders));
    const bool ok = std::fflush(f) == 0;
    std::fclose(f);
    if (!ok) return false;
    return std::rename(tmp, path) == 0;
}

inline void parse_names(const char* v, pitlane::NameSet& set) noexcept {
    if (!v) return;
    const char* p = v;
    while (*p) {
        while (*p == ',' || *p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        char* stop = nullptr;
        const unsigned long x = std::strtoul(p, &stop, 10);
        if (stop == p) {
            ++p;
            continue;
        }
        if (x > 0 && x <= 0xfffffffful) (void)set.add(static_cast<uint32_t>(x));
        p = stop;
    }
}

// Reads one `key = <n>[,<n>...]` row from a keyed file into a NameSet. The
// settlement exemption list shares run/calendar.conf with the holiday and
// half-day rows, so a deployment keeps one calendar file.
inline int load_name_set(const char* path, const char* key, pitlane::NameSet& set) noexcept {
    if (!path || !path[0] || !key || !key[0]) return -1;
    std::FILE* f = std::fopen(path, "r");
    if (!f) return -1;
    char line[256];
    int got = 0;
    const std::size_t key_len = std::strlen(key);
    while (std::fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == 0 || *p == '\n' || *p == '\r' || *p == '#' || *p == ';' || *p == '[') continue;
        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* kend = eq;
        while (kend > p && (kend[-1] == ' ' || kend[-1] == '\t')) --kend;
        *kend = 0;
        if (std::strlen(p) != key_len || std::strncmp(p, key, key_len) != 0) continue;
        parse_names(eq + 1, set);
        ++got;
    }
    std::fclose(f);
    return got;
}


inline void parse_i64_row(const char* v, int64_t* out, int cap) noexcept {
    if (!v) return;
    int i = 0;
    const char* p = v;
    while (*p && i < cap) {
        while (*p == ',' || *p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        char* stop = nullptr;
        out[i++] = std::strtoll(p, &stop, 10);
        if (stop == p) break;
        p = stop;
    }
}

// Pre-trade rules share the ops config file. Every key is optional and a zero
// limit disables that rule, so an unconfigured install only records counters.
inline void load_pre_conf(const char* path, pitlane::PreLimits& lim, pitlane::NameSet& open,
                          pitlane::NameSet& close) noexcept {
    std::FILE* f = std::fopen(path, "r");
    if (!f) return;
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == 0 || *p == '\n' || *p == '\r' || *p == '#' || *p == '[') continue;
        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* key = p;
        char* val = eq + 1;
        char* ke = key + std::strlen(key);
        while (ke > key && (ke[-1] == ' ' || ke[-1] == '\t')) *--ke = 0;
        while (*val == ' ' || *val == '\t') ++val;
        char* ve = val + std::strlen(val);
        while (ve > val && (ve[-1] == '\n' || ve[-1] == '\r' || ve[-1] == ' ' || ve[-1] == '\t')) *--ve = 0;
        if (std::strcmp(key, "pre_max_notional") == 0) parse_i64_row(val, lim.max_notional, 8);
        else if (std::strcmp(key, "pre_max_orders_1s") == 0) lim.max_orders_1s = static_cast<int32_t>(std::strtoll(val, nullptr, 10));
        else if (std::strcmp(key, "pre_max_orders_10s") == 0) lim.max_orders_10s = static_cast<int32_t>(std::strtoll(val, nullptr, 10));
        else if (std::strcmp(key, "pre_max_market_orders_1s") == 0) lim.max_market_orders_1s = static_cast<int32_t>(std::strtoll(val, nullptr, 10));
        else if (std::strcmp(key, "pre_max_cancel_ratio_ppm") == 0) lim.max_cancel_ratio_ppm = static_cast<int32_t>(std::strtoll(val, nullptr, 10));
        else if (std::strcmp(key, "pre_min_orders_for_ratio") == 0) lim.min_orders_for_ratio = static_cast<int32_t>(std::strtoll(val, nullptr, 10));
        else if (std::strcmp(key, "pre_max_cancel_amount_ratio_ppm") == 0) lim.max_cancel_amount_ratio_ppm = static_cast<int32_t>(std::strtoll(val, nullptr, 10));
        else if (std::strcmp(key, "pre_cancel_amount_window_s") == 0) lim.cancel_amount_window_s = static_cast<int32_t>(std::strtoll(val, nullptr, 10));
        else if (std::strcmp(key, "pre_self_trade") == 0) lim.self_trade_block = std::strtoll(val, nullptr, 10) != 0 ? 1 : 0;
        else if (std::strcmp(key, "pre_open_blacklist") == 0) parse_names(val, open);
        else if (std::strcmp(key, "pre_close_blacklist") == 0) parse_names(val, close);
    }
    std::fclose(f);
}

// Resolves a sibling of the ops config, e.g. run/ops.conf + users.conf.
inline void conf_sibling(const char* conf, const char* name, char* out, int cap) noexcept {
    const char* slash = conf ? std::strrchr(conf, '/') : nullptr;
    if (!slash) {
        std::snprintf(out, static_cast<std::size_t>(cap), "%s", name);
        return;
    }
    const int dir = static_cast<int>(slash - conf) + 1;
    if (dir >= cap) {
        std::snprintf(out, static_cast<std::size_t>(cap), "%s", name);
        return;
    }
    std::memcpy(out, conf, static_cast<std::size_t>(dir));
    out[dir] = 0;
    std::snprintf(out + dir, static_cast<std::size_t>(cap - dir), "%s", name);
}

struct GwHooks {
    int (*start)(void* user, const char* id){nullptr};
    int (*stop)(void* user, const char* id){nullptr};
    // Optional desk timeout counters. The console shows them next to the
    // reject-rate; a null hook leaves the fields at zero.
    void (*timeouts)(void* user, int64_t* ack, int64_t* life, int64_t* pull){nullptr};
    void* user{nullptr};
};

// Trading-thread runtime for one strategy instance. Single-leg slots use the
// same FactorStrategy as CLI/console research and the mp seat; orders go through
// FullFlow::submit_manual. Pair slots keep PairEngine.
struct StratRt {
    trading_same::FactorStrategy factor;
    pitlane::PairEngine pair;
    pitlane::FullFlow* flow{nullptr};
    char id[32]{};
    int cursor{0};
    int cursor_b{0};
    int64_t next_emit_us[2]{};
    int64_t last_sig_us{0};
    int64_t signals{0};
    int64_t orders{0};
    int64_t rejects{0};
    int64_t last_factor{0};
    int64_t position{0};
    int64_t started_us{0};
    // Per-instance reject breaker. A strategy registry entry that keeps
    // rejecting must cool down instead of consuming the counter's reject
    // budget; manual tickets and other instances are unaffected.
    pitlane::StrategyBreaker breaker;
};

}  // namespace trading_ops
