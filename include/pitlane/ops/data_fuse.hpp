#pragma once

// Daily-bar scoring, multi-source fusion, session filtering, and minute-bar
// completeness. A source daily bar is compared with a reference daily bar by
// the root-mean-square of relative field errors. The lowest score wins per
// name; names missing from the reference fall back to the source with the
// lowest mean score. Order files are ranked by row count. Session windows
// drop ticks outside the named venue hours. Completeness lists minutes that
// the session expected but the bar file did not produce.

#include "pitlane/ops/data_quality.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace pitlane {

inline constexpr int kDqMaxDayBars = 512;
inline constexpr int kDqMaxSources = 8;
inline constexpr int kDqMaxMissing = 64;

struct DqDayBar {
    uint32_t name{0};
    int64_t open{0};
    int64_t high{0};
    int64_t low{0};
    int64_t close{0};
    int64_t volume{0};
    int64_t turnover{0};
    int64_t open_interest{0};
};

struct DqScoreRow {
    uint32_t name{0};
    uint32_t source{0};
    int64_t err_ppm{0};
    uint8_t missing_ref{0};
};

struct DqPickRow {
    uint32_t name{0};
    uint32_t source{0};
    int64_t err_ppm{0};
    uint8_t kind{0};  // 0 quote, 1 trade, 2 order
};

struct DqCompleteOut {
    int bars{0};
    int expect{0};
    int missing{0};
    int missing_shown{0};
    int64_t start_min{0};
    int64_t end_min{0};
    int64_t miss_min[kDqMaxMissing]{};
};

namespace fuse_detail {

inline int64_t abs64(int64_t v) noexcept { return v == INT64_MIN ? INT64_MAX : (v < 0 ? -v : v); }

inline int64_t isqrt64(int64_t v) noexcept {
    if (v <= 0) return 0;
    int64_t x = v;
    int64_t y = (x + 1) / 2;
    while (y < x) {
        x = y;
        y = (x + v / x) / 2;
    }
    return x;
}

inline int64_t rel_ppm(int64_t src, int64_t ref) noexcept {
    if (ref == 0) return src == 0 ? 0 : 1000000;
    const int64_t den = abs64(ref);
    const int64_t num = abs64(src - ref);
    if (den == 0) return 0;
    if (num > (INT64_MAX / 1000000)) return 1000000 * 8;
    return num * 1000000 / den;
}

inline int col_of(const char* name) noexcept {
    char low[48]{};
    int i = 0;
    for (; name && name[i] && i < 47; ++i) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        low[i] = c;
    }
    low[i] = 0;
    auto eq = [&](const char* a) { return std::strcmp(low, a) == 0; };
    if (eq("name") || eq("symbol") || eq("code") || eq("合约") || eq("证券代码")) return 0;
    if (eq("open") || eq("开盘") || eq("开盘价")) return 1;
    if (eq("high") || eq("最高") || eq("最高价")) return 2;
    if (eq("low") || eq("最低") || eq("最低价")) return 3;
    if (eq("close") || eq("last") || eq("收盘") || eq("收盘价")) return 4;
    if (eq("volume") || eq("vol") || eq("qty") || eq("成交量")) return 5;
    if (eq("turnover") || eq("amount") || eq("成交额")) return 6;
    if (eq("oi") || eq("open_interest") || eq("持仓量")) return 7;
    return -1;
}

inline int tod_sec(int64_t ts_us) noexcept {
    if (ts_us <= 0) return -1;
    const std::time_t sec = static_cast<std::time_t>(ts_us / 1000000);
    std::tm tm{};
    localtime_r(&sec, &tm);
    return tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec;
}

inline bool in_span(int tod, int b, int e) noexcept {
    if (b <= e) return tod >= b && tod < e;
    return tod >= b || tod < e;
}

}  // namespace fuse_detail

inline int64_t dq_bar_err_ppm(const DqDayBar& src, const DqDayBar& ref) noexcept {
    using namespace fuse_detail;
    const int64_t e[7] = {rel_ppm(src.open, ref.open),     rel_ppm(src.high, ref.high),
                          rel_ppm(src.low, ref.low),       rel_ppm(src.close, ref.close),
                          rel_ppm(src.volume, ref.volume), rel_ppm(src.turnover, ref.turnover),
                          rel_ppm(src.open_interest, ref.open_interest)};
    int n = 0;
    int64_t sum = 0;
    for (int i = 0; i < 7; ++i) {
        if (i == 6 && ref.open_interest == 0 && src.open_interest == 0) continue;
        if (i == 5 && ref.turnover == 0 && src.turnover == 0) continue;
        const int64_t v = e[i] > 8000000 ? 8000000 : e[i];
        sum += v * v;
        ++n;
    }
    if (n <= 0) return 0;
    return isqrt64(sum / n);
}

inline const DqDayBar* dq_find_bar(const DqDayBar* rows, int n, uint32_t name) noexcept {
    if (!rows || n <= 0 || name == 0) return nullptr;
    for (int i = 0; i < n; ++i) {
        if (rows[i].name == name) return &rows[i];
    }
    return nullptr;
}

inline int dq_score_bars(const DqDayBar* src, int ns, const DqDayBar* ref, int nr, uint32_t source,
                         DqScoreRow* out, int cap) noexcept {
    if (!src || ns <= 0 || !out || cap <= 0) return 0;
    int k = 0;
    for (int i = 0; i < ns && k < cap; ++i) {
        DqScoreRow& r = out[k++];
        r = DqScoreRow{};
        r.name = src[i].name;
        r.source = source;
        const DqDayBar* rf = dq_find_bar(ref, nr, src[i].name);
        if (!rf) {
            r.missing_ref = 1;
            r.err_ppm = 1000000;
        } else {
            r.err_ppm = dq_bar_err_ppm(src[i], *rf);
        }
    }
    return k;
}

inline int64_t dq_mean_score(const DqScoreRow* rows, int n, uint32_t source) noexcept {
    if (!rows || n <= 0) return 0;
    int64_t sum = 0;
    int c = 0;
    for (int i = 0; i < n; ++i) {
        if (rows[i].source != source || rows[i].missing_ref) continue;
        sum += rows[i].err_ppm;
        ++c;
    }
    return c > 0 ? sum / c : 0;
}

// Picks the lowest-score source per name. Ties keep the earlier source.
inline int dq_pick_sources(const DqScoreRow* rows, int n, DqPickRow* out, int cap) noexcept {
    if (!rows || n <= 0 || !out || cap <= 0) return 0;
    int k = 0;
    for (int i = 0; i < n && k < cap; ++i) {
        int found = -1;
        for (int j = 0; j < k; ++j) {
            if (out[j].name == rows[i].name) {
                found = j;
                break;
            }
        }
        if (found < 0) {
            out[k] = DqPickRow{};
            out[k].name = rows[i].name;
            out[k].source = rows[i].source;
            out[k].err_ppm = rows[i].err_ppm;
            ++k;
            continue;
        }
        if (rows[i].err_ppm < out[found].err_ppm) {
            out[found].source = rows[i].source;
            out[found].err_ppm = rows[i].err_ppm;
        }
    }
    return k;
}

inline bool dq_in_session(int64_t ts_us, const char* profile) noexcept {
    using namespace fuse_detail;
    const int tod = tod_sec(ts_us);
    if (tod < 0) return false;
    const char* p = profile && profile[0] ? profile : "astock";
    if (std::strcmp(p, "none") == 0 || std::strcmp(p, "all") == 0) return true;
    if (std::strcmp(p, "astock") == 0 || std::strcmp(p, "etf") == 0) {
        return in_span(tod, 9 * 3600 + 15 * 60, 11 * 3600 + 30 * 60) ||
               in_span(tod, 13 * 3600, 15 * 3600);
    }
    const bool day = in_span(tod, 9 * 3600, 10 * 3600 + 15 * 60) ||
                     in_span(tod, 10 * 3600 + 30 * 60, 11 * 3600 + 30 * 60) ||
                     in_span(tod, 13 * 3600 + 30 * 60, 15 * 3600);
    if (std::strcmp(p, "future-day") == 0) return day;
    if (std::strcmp(p, "future-night-2300") == 0)
        return day || in_span(tod, 21 * 3600, 23 * 3600);
    if (std::strcmp(p, "future-night-0100") == 0)
        return day || in_span(tod, 21 * 3600, 1 * 3600);
    if (std::strcmp(p, "future-night-0230") == 0)
        return day || in_span(tod, 21 * 3600, 2 * 3600 + 30 * 60);
    return true;
}

inline int dq_filter_session(DqQuote* rows, int n, const char* profile) noexcept {
    if (!rows || n <= 0) return 0;
    int k = 0;
    for (int i = 0; i < n; ++i) {
        if (!dq_in_session(rows[i].ts_us, profile)) continue;
        if (k != i) rows[k] = rows[i];
        ++k;
    }
    return k;
}

inline bool dq_complete_minutes(const int64_t* minutes, int n, int64_t start_min, int64_t end_min,
                                DqCompleteOut& out) noexcept {
    out = DqCompleteOut{};
    if (!minutes || n <= 0) return false;
    if (start_min <= 0) start_min = minutes[0];
    if (end_min <= 0) end_min = minutes[n - 1];
    if (end_min < start_min) return false;
    out.bars = n;
    out.start_min = start_min;
    out.end_min = end_min;
    out.expect = static_cast<int>(end_min - start_min + 1);
    int i = 0;
    for (int64_t m = start_min; m <= end_min; ++m) {
        while (i < n && minutes[i] < m) ++i;
        if (i < n && minutes[i] == m) continue;
        ++out.missing;
        if (out.missing_shown < kDqMaxMissing) out.miss_min[out.missing_shown++] = m;
    }
    return true;
}

inline int dq_load_daybar_csv(const char* path, DqDayBar* out, int cap) noexcept {
    if (!path || !path[0] || !out || cap <= 0) return 0;
    std::FILE* f = std::fopen(path, "r");
    if (!f) return 0;
    char line[1024];
    int map[8];
    for (int i = 0; i < 8; ++i) map[i] = -1;
    bool have_header = false;
    int rows = 0;
    while (std::fgets(line, sizeof line, f) && rows < cap) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '\n' || *p == '\r' || *p == '#') continue;
        char buf[1024];
        std::snprintf(buf, sizeof buf, "%s", p);
        char* cells[32]{};
        const int nc = dq_split(buf, cells, 32);
        if (!have_header) {
            bool numeric = nc > 0;
            for (int c = 0; c < nc && numeric; ++c) {
                char* e = nullptr;
                dq_trim(cells[c]);
                if (!cells[c][0]) continue;
                (void)std::strtoll(cells[c], &e, 10);
                if (e == cells[c] || *e != 0) numeric = false;
            }
            have_header = true;
            if (!numeric) {
                for (int c = 0; c < nc; ++c) {
                    dq_trim(cells[c]);
                    const int k = fuse_detail::col_of(cells[c]);
                    if (k >= 0 && map[k] < 0) map[k] = c;
                }
                continue;
            }
            map[0] = 0;
            map[1] = 1;
            map[2] = 2;
            map[3] = 3;
            map[4] = 4;
            map[5] = 5;
            map[6] = 6;
            map[7] = 7;
        }
        auto get = [&](int col) -> int64_t {
            if (col < 0 || col >= nc) return 0;
            dq_trim(cells[col]);
            return std::strtoll(cells[col], nullptr, 10);
        };
        DqDayBar b{};
        b.name = static_cast<uint32_t>(get(map[0]));
        b.open = get(map[1]);
        b.high = get(map[2]);
        b.low = get(map[3]);
        b.close = get(map[4]);
        b.volume = get(map[5]);
        b.turnover = get(map[6]);
        b.open_interest = get(map[7]);
        if (b.name == 0) continue;
        out[rows++] = b;
    }
    std::fclose(f);
    return rows;
}

// Counts order rows per name. Header names: name/symbol, optional ts.
inline int dq_load_order_counts(const char* path, uint32_t* names, int64_t* counts, int cap) noexcept {
    if (!path || !path[0] || !names || !counts || cap <= 0) return 0;
    std::FILE* f = std::fopen(path, "r");
    if (!f) return 0;
    char line[1024];
    int name_col = 0;
    bool have_header = false;
    int n = 0;
    while (std::fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '\n' || *p == '\r' || *p == '#') continue;
        char buf[1024];
        std::snprintf(buf, sizeof buf, "%s", p);
        char* cells[32]{};
        const int nc = dq_split(buf, cells, 32);
        if (nc <= 0) continue;
        for (int c = 0; c < nc; ++c) dq_trim(cells[c]);
        if (!have_header) {
            have_header = true;
            char* e = nullptr;
            (void)std::strtoll(cells[0], &e, 10);
            if (e == cells[0] || *e != 0) {
                name_col = -1;
                for (int c = 0; c < nc; ++c) {
                    if (fuse_detail::col_of(cells[c]) == 0) name_col = c;
                }
                if (name_col < 0) name_col = 0;
                continue;
            }
        }
        if (name_col >= nc) continue;
        const uint32_t name = static_cast<uint32_t>(std::strtoul(cells[name_col], nullptr, 10));
        if (name == 0) continue;
        int found = -1;
        for (int i = 0; i < n; ++i) {
            if (names[i] == name) {
                found = i;
                break;
            }
        }
        if (found < 0) {
            if (n >= cap) continue;
            names[n] = name;
            counts[n] = 1;
            ++n;
        } else {
            counts[found] += 1;
        }
    }
    std::fclose(f);
    return n;
}

}  // namespace pitlane
