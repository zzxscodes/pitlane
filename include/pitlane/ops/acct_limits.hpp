#pragma once

// Per-account pre-trade limits, read from a plain file.
//
// The global rule set in `ops.conf` bounds the desk as a whole. A deployment that
// runs several funding accounts needs each bounded on its own terms: a market maker
// gets a higher order rate, a client account a tighter notional ceiling, and one
// account may carry the cancel-ratio rule while another is exempt from it. That is
// a table keyed by account, which is exactly what the reference desk keeps per
// counter and account.
//
// The file is `run/risk-acct.conf`, one row per account:
//
//   acct = <num> [counter=<id>] [max_notional=<n>[,<n>...]] [max_orders_1s=<n>]
//          [max_orders_10s=<n>] [max_market_orders_1s=<n>]
//          [max_cancel_ratio_ppm=<n>] [min_orders_for_ratio=<n>]
//          [max_cancel_amount_ratio_ppm=<n>] [cancel_amount_window_s=<n>]
//          [self_trade=0|1]
//
// A row is a COMPLETE set with the same meaning as the global one: a key left out
// keeps the value from `PreLimits`'s defaults (all rules off), it is not inherited
// from `ops.conf`. Inheriting would make one file silently change the meaning of
// another, and an operator reading the row would not know which ceiling applied.
//
// Nothing here runs on the order path: `load` fills a fixed table once and the
// guard answers each order with a linear scan over at most 32 rows.

#include "pitlane/order/precheck.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pitlane {

// One row as stored, so a reader can show the file's own numbers instead of the
// guard's resolved set.
struct AcctLimitRow {
    uint32_t acct{0};
    // A nonzero counter narrows this account on that venue only; 0 is the
    // account-wide rule that applies wherever no venue row exists.
    uint32_t counter{0};
    PreLimits lim{};
};

inline constexpr int kAcctLimitRows = PreTradeGuard::kAcctLimits;

// Splits `a,b,c` into up to `cap` integers. Returns how many were read.
inline int acct_parse_list(const char* v, int64_t* out, int cap) noexcept {
    if (!v || !out || cap <= 0) return 0;
    int n = 0;
    const char* p = v;
    while (*p && n < cap) {
        while (*p == ',' || *p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        char* end = nullptr;
        const long long x = std::strtoll(p, &end, 10);
        if (end == p) break;
        out[n++] = x;
        p = end;
    }
    return n;
}

inline const char* acct_opt(const char* tail, const char* key) noexcept {
    if (!tail || !key) return nullptr;
    const std::size_t klen = std::strlen(key);
    const char* p = tail;
    while ((p = std::strstr(p, key)) != nullptr) {
        if (p == tail || p[-1] == ' ' || p[-1] == '\t') return p + klen;
        p += klen;
    }
    return nullptr;
}

inline long long acct_int(const char* tail, const char* key, long long dflt) noexcept {
    const char* v = acct_opt(tail, key);
    if (!v) return dflt;
    return std::strtoll(v, nullptr, 10);
}

// Parses one `acct = ...` row into `out`. Returns false when the row is malformed
// or the account already exists.
inline bool acct_limit_parse(const char* val, AcctLimitRow& out, const AcctLimitRow* seen, int seen_n) noexcept {
    if (!val || !val[0]) return false;
    unsigned num = 0;
    int used = 0;
    if (std::sscanf(val, " %u %n", &num, &used) < 1 || num == 0) return false;
    const char* rest = val + used;
    const unsigned counter = static_cast<unsigned>(acct_int(rest, "counter=", 0));
    for (int i = 0; i < seen_n; ++i)
        if (seen[i].acct == num && seen[i].counter == counter) return false;

    out = AcctLimitRow{};
    out.acct = num;
    out.counter = counter;
    if (const char* v = acct_opt(rest, "max_notional=")) {
        (void)acct_parse_list(v, out.lim.max_notional, 8);
    }
    out.lim.max_orders_1s = static_cast<int32_t>(acct_int(rest, "max_orders_1s=", 0));
    out.lim.max_orders_10s = static_cast<int32_t>(acct_int(rest, "max_orders_10s=", 0));
    out.lim.max_market_orders_1s = static_cast<int32_t>(acct_int(rest, "max_market_orders_1s=", 0));
    out.lim.max_cancel_ratio_ppm = static_cast<int32_t>(acct_int(rest, "max_cancel_ratio_ppm=", 0));
    out.lim.min_orders_for_ratio = static_cast<int32_t>(acct_int(rest, "min_orders_for_ratio=", 0));
    out.lim.max_cancel_amount_ratio_ppm =
        static_cast<int32_t>(acct_int(rest, "max_cancel_amount_ratio_ppm=", 0));
    out.lim.cancel_amount_window_s = static_cast<int32_t>(acct_int(rest, "cancel_amount_window_s=", 10));
    out.lim.self_trade_block = static_cast<uint8_t>(acct_int(rest, "self_trade=", 0) != 0 ? 1 : 0);
    // A negative limit is meaningless and would read as "off" anyway, so it is
    // normalised rather than rejected: a typo should not drop the whole row.
    for (int i = 0; i < 8; ++i)
        if (out.lim.max_notional[i] < 0) out.lim.max_notional[i] = 0;
    if (out.lim.max_orders_1s < 0) out.lim.max_orders_1s = 0;
    if (out.lim.max_orders_10s < 0) out.lim.max_orders_10s = 0;
    if (out.lim.max_market_orders_1s < 0) out.lim.max_market_orders_1s = 0;
    if (out.lim.max_cancel_ratio_ppm < 0) out.lim.max_cancel_ratio_ppm = 0;
    if (out.lim.min_orders_for_ratio < 0) out.lim.min_orders_for_ratio = 0;
    if (out.lim.max_cancel_amount_ratio_ppm < 0) out.lim.max_cancel_amount_ratio_ppm = 0;
    if (out.lim.cancel_amount_window_s <= 0) out.lim.cancel_amount_window_s = 10;
    return true;
}

// Reads the whole file. Returns the number of rows loaded, or -1 when the file
// cannot be opened (which is not an error: a deployment with one account has no
// need for the file).
inline int acct_limits_load(const char* path, AcctLimitRow* out, int cap) noexcept {
    if (!path || !path[0] || !out || cap <= 0) return -1;
    std::FILE* f = std::fopen(path, "r");
    if (!f) return -1;
    int n = 0;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '#' || *p == ';' || *p == '[' || *p == '\n' || *p == '\r') continue;
        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* key = p;
        char* ke = key + std::strlen(key);
        while (ke > key && (ke[-1] == ' ' || ke[-1] == '\t')) *--ke = 0;
        if (std::strcmp(key, "acct") != 0) continue;
        char* val = eq + 1;
        char* ve = val + std::strlen(val);
        while (ve > val && (ve[-1] == '\n' || ve[-1] == '\r' || ve[-1] == ' ' || ve[-1] == '\t')) *--ve = 0;
        if (n >= cap) break;
        AcctLimitRow row{};
        if (acct_limit_parse(val, row, out, n)) out[n++] = row;
    }
    std::fclose(f);
    return n;
}

// Writes the table in the shape the loader reads, renamed into place so a crash
// mid-write cannot leave a half-written file. Returns bytes written or -1.
inline int acct_limits_save(const char* path, const AcctLimitRow* rows, int n) noexcept {
    if (!path || !path[0]) return -1;
    char tmp[512];
    std::snprintf(tmp, sizeof tmp, "%s.tmp", path);
    std::FILE* f = std::fopen(tmp, "w");
    if (!f) return -1;
    std::fputs(
        "# Per-account pre-trade limits (read with --web, re-read on reload).\n"
        "#\n"
        "# A row is a complete limit set for one funding account, with the same\n"
        "# meaning as the global rules in ops.conf: a key left out is that rule off,\n"
        "# not inherited. Zero always means off.\n"
        "#\n"
        "# acct = <num> [max_notional=<n>[,<n>...]] [max_orders_1s=<n>]\n"
        "#        [max_orders_10s=<n>] [max_market_orders_1s=<n>]\n"
        "#        [max_cancel_ratio_ppm=<n>] [min_orders_for_ratio=<n>]\n"
        "#        [max_cancel_amount_ratio_ppm=<n>] [cancel_amount_window_s=<n>]\n"
        "#        [self_trade=0|1]\n\n",
        f);
    int bytes = 0;
    for (int i = 0; i < n; ++i) {
        const AcctLimitRow& r = rows[i];
        bytes += std::fprintf(f, "acct = %u", r.acct);
        if (r.counter) bytes += std::fprintf(f, " counter=%u", r.counter);
        bool any = false;
        for (int k = 0; k < 8; ++k) {
            if (r.lim.max_notional[k] <= 0) continue;
            bytes += std::fprintf(f, "%s%lld", any ? "," : " max_notional=",
                                  static_cast<long long>(r.lim.max_notional[k]));
            any = true;
        }
        if (r.lim.max_orders_1s > 0) bytes += std::fprintf(f, " max_orders_1s=%d", r.lim.max_orders_1s);
        if (r.lim.max_orders_10s > 0) bytes += std::fprintf(f, " max_orders_10s=%d", r.lim.max_orders_10s);
        if (r.lim.max_market_orders_1s > 0)
            bytes += std::fprintf(f, " max_market_orders_1s=%d", r.lim.max_market_orders_1s);
        if (r.lim.max_cancel_ratio_ppm > 0)
            bytes += std::fprintf(f, " max_cancel_ratio_ppm=%d", r.lim.max_cancel_ratio_ppm);
        if (r.lim.min_orders_for_ratio > 0)
            bytes += std::fprintf(f, " min_orders_for_ratio=%d", r.lim.min_orders_for_ratio);
        if (r.lim.max_cancel_amount_ratio_ppm > 0)
            bytes += std::fprintf(f, " max_cancel_amount_ratio_ppm=%d", r.lim.max_cancel_amount_ratio_ppm);
        if (r.lim.cancel_amount_window_s > 0 && r.lim.cancel_amount_window_s != 10)
            bytes += std::fprintf(f, " cancel_amount_window_s=%d", r.lim.cancel_amount_window_s);
        if (r.lim.self_trade_block) bytes += std::fprintf(f, " self_trade=1");
        bytes += std::fprintf(f, "\n");
    }
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    if (!ok) {
        std::remove(tmp);
        return -1;
    }
    if (std::rename(tmp, path) != 0) {
        std::remove(tmp);
        return -1;
    }
    return bytes;
}

// Adds, replaces, or drops one row. Replacing keeps the file's row order, so an
// edit does not reshuffle a table an operator arranged.
inline bool acct_limits_upsert(AcctLimitRow* rows, int& n, int cap, const AcctLimitRow& row) noexcept {
    if (row.acct == 0 || !rows) return false;
    for (int i = 0; i < n; ++i) {
        if (rows[i].acct != row.acct || rows[i].counter != row.counter) continue;
        rows[i] = row;
        return true;
    }
    if (n >= cap) return false;
    rows[n++] = row;
    return true;
}

inline bool acct_limits_remove(AcctLimitRow* rows, int& n, uint32_t acct, uint32_t counter = 0) noexcept {
    if (!rows || acct == 0) return false;
    for (int i = 0; i < n; ++i) {
        if (rows[i].acct != acct || rows[i].counter != counter) continue;
        for (int k = i; k + 1 < n; ++k) rows[k] = rows[k + 1];
        --n;
        rows[n] = AcctLimitRow{};
        return true;
    }
    return false;
}

} // namespace pitlane
