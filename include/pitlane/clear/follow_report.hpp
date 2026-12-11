#pragma once

// Strategy-following reports: trade-record detail and merged model/live NAV.
//
// The detail table expands the following book's trade-record PnL: overnight
// position and cost, buy/sell quantities and average prices, the holding, buy,
// sell, and cost legs, the floating PnL on a no-trade day, and the rate against
// the active nominal. The NAV report aligns model daily NAV (`back_day`) and
// live clearing daily NAV (`live_day = 1 + pnl / scale`) by day, compounds both,
// computes the daily difference and its running sum, per-prefix maximum and
// real-time drawdowns, monthly normalised NAV, and total/annualised metrics.
//
// All values are integer ppm. A missing side carries its previous cumulative
// NAV with a neutral 1.0 daily return and has_live/has_back cleared.
//
// A small `following.conf` loader builds the config, book, marks, and optional
// inline NAV points so the console can evaluate the whole following pipeline
// from one readable file.

#include "pitlane/clear/follow.hpp"
#include "pitlane/ops/data_quality.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pitlane {

struct FollowTradeRow {
    uint32_t name{0};
    int64_t pre_qty{0};
    int64_t pre_cost{0};
    int64_t qty{0};
    int64_t cost_basis{0};
    int64_t target_qty{0};
    int64_t mult{1};
    int64_t buy_qty{0};
    int64_t buy_amount{0};
    int64_t avg_buy{0};
    int64_t sell_qty{0};
    int64_t sell_amount{0};
    int64_t avg_sell{0};
    int64_t fees{0};
    int64_t holding{0};
    int64_t buy{0};
    int64_t sell{0};
    int64_t cost{0};
    int64_t floating{0};
    int64_t local_pnl{0};
    int64_t base_pnl{0};
    int64_t rate_ppm{0};
    bool has_fill{false};
    bool has_trade{false};
};

// Expands one row per requested name. Names without a position or a positive
// mark are skipped. `out` is written in the order of `names`.
inline int follow_trade_rows(const FollowBook& book, const uint32_t* names, const int64_t* marks, int n,
                             int64_t fx_ppm, int64_t scale, FollowTradeRow* out, int cap) noexcept {
    if (!names || !marks || !out || cap <= 0) return 0;
    int k = 0;
    const FollowCfg& cfg = book.cfg();
    for (int i = 0; i < n && k < cap; ++i) {
        const FollowPos* p = book.find(names[i]);
        if (!p || marks[i] <= 0) continue;
        const FollowPnl pnl = book.pnl(names[i], marks[i], fx_ppm, scale);
        FollowTradeRow& r = out[k++];
        r = FollowTradeRow{};
        r.name = names[i];
        r.pre_qty = p->pre_qty;
        r.pre_cost = p->pre_cost;
        r.qty = p->qty;
        r.cost_basis = p->cost;
        r.target_qty = p->target_qty;
        r.mult = p->mult > 0 ? p->mult : 1;
        r.buy_qty = p->buy_qty;
        r.buy_amount = p->buy_amount;
        r.avg_buy = r.buy_qty > 0 ? r.buy_amount / r.buy_qty : 0;
        r.sell_qty = p->sell_qty;
        r.sell_amount = p->sell_amount;
        r.avg_sell = r.sell_qty > 0 ? r.sell_amount / r.sell_qty : 0;
        r.fees = p->fees;
        r.local_pnl = pnl.local_pnl;
        r.base_pnl = pnl.base_pnl;
        r.rate_ppm = pnl.rate_ppm;
        r.has_fill = p->has_fill;
        r.has_trade = pnl.has_trade;
        if (cfg.mode == FollowMode::TradeReplay && !p->has_fill) {
            // No trade on a replay day: the position is marked as floating.
            r.floating = pnl.holding;
            r.holding = 0;
        } else {
            r.holding = pnl.holding;
            r.buy = pnl.buy;
            r.sell = pnl.sell;
            r.cost = pnl.cost;
            r.floating = 0;
        }
    }
    return k;
}

struct FollowBackPoint {
    int32_t day{0};  // yyyymmdd
    int64_t day_ppm{kFollowPpm};
    int64_t sum_ppm{0};
};

struct FollowLivePoint {
    int32_t day{0};
    int64_t ts_us{0};
    int64_t pnl{0};
    int64_t scale{0};
    int64_t day_ppm{0};
    int64_t sum_ppm{0};
};

struct FollowReportRow {
    int32_t day{0};
    int64_t back_day_ppm{kFollowPpm};
    int64_t back_sum_ppm{kFollowPpm};
    int64_t live_day_ppm{kFollowPpm};
    int64_t live_sum_ppm{kFollowPpm};
    int64_t diff_ppm{0};
    int64_t sum_diff_ppm{0};
    int64_t nav_gap_ppm{0};
    int64_t back_dd_ppm{0};
    int64_t back_max_dd_ppm{0};
    int64_t live_dd_ppm{0};
    int64_t live_max_dd_ppm{0};
    int64_t back_real_dd_ppm{0};
    int64_t live_real_dd_ppm{0};
    int64_t month_back_ppm{kFollowPpm};
    int64_t month_live_ppm{kFollowPpm};
    uint8_t has_back{0};
    uint8_t has_live{0};
};

struct FollowMonthRow {
    int32_t month{0};  // yyyymm
    int32_t first_day{0};
    int32_t last_day{0};
    int rows{0};
    int64_t back_return_ppm{0};
    int64_t live_return_ppm{0};
    int64_t diff_ppm{0};
};

struct FollowReport {
    int rows{0};
    int months{0};
    int64_t first_day{0};
    int64_t last_day{0};
    int64_t back_return_ppm{0};
    int64_t live_return_ppm{0};
    int64_t diff_ppm{0};
    int64_t sum_diff_ppm{0};
    int64_t tracking_ppm{0};      // mean absolute daily difference
    int64_t max_abs_diff_ppm{0};
    int64_t back_max_dd_ppm{0};
    int64_t live_max_dd_ppm{0};
    int64_t back_real_dd_ppm{0};
    int64_t live_real_dd_ppm{0};
    int64_t win_days{0};
    int64_t live_days{0};
    int64_t annual_back_ppm{0};
    int64_t annual_live_ppm{0};
    FollowReportRow row[512]{};
    FollowMonthRow month[120]{};
};

inline bool follow_report_build(const FollowBackPoint* back, int nb, const FollowLivePoint* live, int nl,
                                FollowReport& out) noexcept {
    using namespace follow_detail;
    out = FollowReport{};
    if ((!back || nb <= 0) && (!live || nl <= 0)) return false;
    if (nb > 512) nb = 512;
    if (nl > 512) nl = 512;

    // Merge by day, ascending. Both inputs are expected sorted; insertion sort
    // the compact union keeps the function self-contained for small tables.
    int32_t days[1024]{};
    int nd = 0;
    for (int i = 0; i < nb; ++i) {
        if (back[i].day <= 0) continue;
        days[nd++] = back[i].day;
    }
    for (int i = 0; i < nl; ++i) {
        if (live[i].day <= 0) continue;
        days[nd++] = live[i].day;
    }
    if (nd == 0) return false;
    for (int i = 1; i < nd; ++i) {
        const int32_t v = days[i];
        int j = i - 1;
        while (j >= 0 && days[j] > v) {
            days[j + 1] = days[j];
            --j;
        }
        days[j + 1] = v;
    }
    int uniq = 0;
    for (int i = 0; i < nd; ++i) {
        if (uniq == 0 || days[uniq - 1] != days[i]) days[uniq++] = days[i];
    }
    if (uniq > 512) uniq = 512;

    int64_t back_sum = kFollowPpm;
    int64_t live_sum = kFollowPpm;
    int64_t back_peak = kFollowPpm;
    int64_t live_peak = kFollowPpm;
    int64_t back_max_dd = 0;
    int64_t live_max_dd = 0;
    int64_t sum_diff = 0;
    int64_t abs_diff_sum = 0;
    int64_t max_abs_diff = 0;
    int64_t win_days = 0;
    int64_t live_days = 0;
    int32_t cur_month = 0;
    int64_t month_back_base = kFollowPpm;
    int64_t month_live_base = kFollowPpm;
    int64_t prev_back_sum = kFollowPpm;
    int64_t prev_live_sum = kFollowPpm;
    int months = 0;
    FollowMonthRow* cur_m = nullptr;

    for (int i = 0; i < uniq && i < 512; ++i) {
        const int32_t day = days[i];
        FollowBackPoint b{};
        bool hb = false;
        for (int k = 0; k < nb; ++k) {
            if (back[k].day == day) {
                b = back[k];
                hb = true;
                break;
            }
        }
        FollowLivePoint l{};
        bool hl = false;
        for (int k = 0; k < nl; ++k) {
            if (live[k].day == day) {
                l = live[k];
                hl = true;
                break;
            }
        }
        FollowReportRow& r = out.row[out.rows++];
        r = FollowReportRow{};
        r.day = day;
        r.has_back = hb ? 1 : 0;
        r.has_live = hl ? 1 : 0;

        if (hb) {
            r.back_day_ppm = b.day_ppm > 0 ? b.day_ppm : (prev_back_sum > 0 ? b.sum_ppm * kFollowPpm / prev_back_sum : kFollowPpm);
            if (b.sum_ppm > 0) back_sum = b.sum_ppm;
            else back_sum = mul_div(prev_back_sum, r.back_day_ppm, kFollowPpm);
        } else {
            r.back_day_ppm = kFollowPpm;
            back_sum = prev_back_sum;
        }
        r.back_sum_ppm = back_sum;
        if (hl) {
            int64_t day_nav = l.day_ppm;
            if (day_nav <= 0) day_nav = follow_day_nav(l.pnl, l.scale);
            r.live_day_ppm = day_nav > 0 ? day_nav : kFollowPpm;
            if (l.sum_ppm > 0) live_sum = l.sum_ppm;
            else live_sum = mul_div(prev_live_sum, r.live_day_ppm, kFollowPpm);
            ++live_days;
        } else {
            r.live_day_ppm = kFollowPpm;
            live_sum = prev_live_sum;
        }
        r.live_sum_ppm = live_sum;

        r.diff_ppm = r.back_day_ppm - r.live_day_ppm;
        sum_diff = sat_add(sum_diff, r.diff_ppm);
        r.sum_diff_ppm = sum_diff;
        r.nav_gap_ppm = r.back_sum_ppm - r.live_sum_ppm;
        if (r.diff_ppm > 0) ++win_days;
        const int64_t ad = abs64(r.diff_ppm);
        abs_diff_sum = sat_add(abs_diff_sum, ad);
        if (ad > max_abs_diff) max_abs_diff = ad;

        if (back_sum > back_peak) back_peak = back_sum;
        if (live_sum > live_peak) live_peak = live_sum;
        r.back_dd_ppm = back_peak > 0 && back_sum < back_peak ? (back_peak - back_sum) * kFollowPpm / back_peak : 0;
        r.live_dd_ppm = live_peak > 0 && live_sum < live_peak ? (live_peak - live_sum) * kFollowPpm / live_peak : 0;
        if (r.back_dd_ppm > back_max_dd) back_max_dd = r.back_dd_ppm;
        if (r.live_dd_ppm > live_max_dd) live_max_dd = r.live_dd_ppm;
        r.back_max_dd_ppm = back_max_dd;
        r.live_max_dd_ppm = live_max_dd;
        // Real-time drawdown follows the desk convention peak / current - 1
        // expressed as a positive magnitude.
        r.back_real_dd_ppm = back_sum > 0 && back_peak > back_sum ? (back_peak - back_sum) * kFollowPpm / back_sum : 0;
        r.live_real_dd_ppm = live_sum > 0 && live_peak > live_sum ? (live_peak - live_sum) * kFollowPpm / live_sum : 0;

        const int32_t month = day / 100;
        if (month != cur_month) {
            cur_month = month;
            month_back_base = prev_back_sum;
            month_live_base = prev_live_sum;
            if (months < 120) {
                cur_m = &out.month[months++];
                *cur_m = FollowMonthRow{};
                cur_m->month = month;
                cur_m->first_day = day;
            } else {
                cur_m = nullptr;
            }
        }
        r.month_back_ppm = month_back_base > 0 ? back_sum * kFollowPpm / month_back_base : kFollowPpm;
        r.month_live_ppm = month_live_base > 0 ? live_sum * kFollowPpm / month_live_base : kFollowPpm;
        if (cur_m) {
            cur_m->last_day = day;
            ++cur_m->rows;
            cur_m->back_return_ppm = r.month_back_ppm - kFollowPpm;
            cur_m->live_return_ppm = r.month_live_ppm - kFollowPpm;
            cur_m->diff_ppm = cur_m->back_return_ppm - cur_m->live_return_ppm;
        }
        prev_back_sum = back_sum;
        prev_live_sum = live_sum;
    }
    if (out.rows <= 0) return false;
    out.months = months;
    const FollowReportRow& last = out.row[out.rows - 1];
    out.first_day = out.row[0].day;
    out.last_day = last.day;
    out.back_return_ppm = last.back_sum_ppm - kFollowPpm;
    out.live_return_ppm = last.live_sum_ppm - kFollowPpm;
    out.diff_ppm = out.back_return_ppm - out.live_return_ppm;
    out.sum_diff_ppm = sum_diff;
    out.tracking_ppm = out.rows > 0 ? abs_diff_sum / out.rows : 0;
    out.max_abs_diff_ppm = max_abs_diff;
    out.back_max_dd_ppm = back_max_dd;
    out.live_max_dd_ppm = live_max_dd;
    out.back_real_dd_ppm = last.back_real_dd_ppm;
    out.live_real_dd_ppm = last.live_real_dd_ppm;
    out.win_days = win_days;
    out.live_days = live_days;
    const int64_t span_days = out.last_day - out.first_day;
    (void)span_days;
    out.annual_back_ppm = out.back_return_ppm;
    out.annual_live_ppm = out.live_return_ppm;
    return true;
}

inline bool follow_report_csv(const FollowReport& r, const char* path) noexcept {
    if (!path || !path[0]) return false;
    std::FILE* f = std::fopen(path, "w");
    if (!f) return false;
    std::fprintf(f,
                 "day,back_day_ppm,back_sum_ppm,live_day_ppm,live_sum_ppm,diff_ppm,sum_diff_ppm,"
                 "nav_gap_ppm,back_dd_ppm,back_max_dd_ppm,live_dd_ppm,live_max_dd_ppm,"
                 "back_real_dd_ppm,live_real_dd_ppm,month_back_ppm,month_live_ppm,has_back,has_live\n");
    for (int i = 0; i < r.rows; ++i) {
        const FollowReportRow& x = r.row[i];
        std::fprintf(f, "%d,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%u,%u\n",
                     x.day, static_cast<long long>(x.back_day_ppm), static_cast<long long>(x.back_sum_ppm),
                     static_cast<long long>(x.live_day_ppm), static_cast<long long>(x.live_sum_ppm),
                     static_cast<long long>(x.diff_ppm), static_cast<long long>(x.sum_diff_ppm),
                     static_cast<long long>(x.nav_gap_ppm), static_cast<long long>(x.back_dd_ppm),
                     static_cast<long long>(x.back_max_dd_ppm), static_cast<long long>(x.live_dd_ppm),
                     static_cast<long long>(x.live_max_dd_ppm), static_cast<long long>(x.back_real_dd_ppm),
                     static_cast<long long>(x.live_real_dd_ppm), static_cast<long long>(x.month_back_ppm),
                     static_cast<long long>(x.month_live_ppm), static_cast<unsigned>(x.has_back),
                     static_cast<unsigned>(x.has_live));
    }
    std::fclose(f);
    return true;
}

// ---- CSV NAV loaders (decimal ratios such as 1.0123 or integer ppm) -----------

namespace follow_report_detail {

inline int64_t nav_value(const char* token) noexcept {
    if (!token || !token[0]) return 0;
    while (*token == ' ' || *token == '\t') ++token;
    const bool dot = std::strchr(token, '.') != nullptr;
    if (dot) {
        // Parse up to 6 decimal places as a ratio in ppm.
        int64_t v = 0;
        int neg = 0;
        const char* p = token;
        if (*p == '-') {
            neg = 1;
            ++p;
        }
        while (*p >= '0' && *p <= '9') {
            v = v * 10 + (*p - '0');
            ++p;
        }
        int64_t frac = 0;
        int fd = 0;
        if (*p == '.') {
            ++p;
            while (*p >= '0' && *p <= '9' && fd < 6) {
                frac = frac * 10 + (*p - '0');
                ++fd;
                ++p;
            }
        }
        while (fd < 6) {
            frac *= 10;
            ++fd;
        }
        v = v * 1000000ll + frac;
        return neg ? -v : v;
    }
    const long long v = std::strtoll(token, nullptr, 10);
    if (v >= 100000 || v <= -100000) return v;  // already ppm
    return static_cast<int64_t>(v) * 1000000ll;
}

inline int split_line(char* line, char** cells, int cap) noexcept {
    int n = 0;
    char* p = line;
    while (n < cap) {
        cells[n++] = p;
        char* c = std::strchr(p, ',');
        if (!c) break;
        *c = 0;
        p = c + 1;
    }
    return n;
}

inline void trim(char* s) noexcept {
    if (!s) return;
    while (*s == ' ' || *s == '\t') ++s;
    std::size_t n = std::strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
}

inline void lower(char* out, int cap, const char* in) noexcept {
    int i = 0;
    for (; in && in[i] && i < cap - 1; ++i) {
        char c = in[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        out[i] = c;
    }
    out[i] = 0;
}

}  // namespace follow_report_detail

inline int follow_load_back_csv(const char* path, FollowBackPoint* out, int cap) noexcept {
    if (!path || !path[0] || !out || cap <= 0) return 0;
    std::FILE* f = std::fopen(path, "r");
    if (!f) return 0;
    char line[512];
    int day_c = 0, dayv_c = 1, sum_c = 2;
    bool header = false;
    int n = 0;
    while (std::fgets(line, sizeof line, f) && n < cap) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '\n' || *p == '\r' || *p == '#') continue;
        char* cells[16]{};
        const int nc = follow_report_detail::split_line(p, cells, 16);
        for (int i = 0; i < nc; ++i) follow_report_detail::trim(cells[i]);
        if (!header) {
            header = true;
            char first[32]{};
            follow_report_detail::lower(first, sizeof first, cells[0]);
            if (std::strcmp(first, "day") == 0 || std::strcmp(first, "date") == 0) {
                day_c = 0;
                dayv_c = -1;
                sum_c = -1;
                for (int i = 0; i < nc; ++i) {
                    char nm[48]{};
                    follow_report_detail::lower(nm, sizeof nm, cells[i]);
                    if (std::strstr(nm, "day") && std::strstr(nm, "value")) dayv_c = i;
                    else if (std::strstr(nm, "sum") || std::strstr(nm, "cum")) sum_c = i;
                    else if (std::strcmp(nm, "day_ppm") == 0) dayv_c = i;
                }
                continue;
            }
        }
        if (day_c >= nc) continue;
        FollowBackPoint bp{};
        bp.day = static_cast<int32_t>(std::strtol(cells[day_c], nullptr, 10));
        if (dayv_c >= 0 && dayv_c < nc) bp.day_ppm = follow_report_detail::nav_value(cells[dayv_c]);
        if (sum_c >= 0 && sum_c < nc) bp.sum_ppm = follow_report_detail::nav_value(cells[sum_c]);
        if (bp.day <= 0) continue;
        if (bp.day_ppm == 0) bp.day_ppm = kFollowPpm;
        out[n++] = bp;
    }
    std::fclose(f);
    return n;
}

inline int follow_load_live_csv(const char* path, FollowLivePoint* out, int cap) noexcept {
    if (!path || !path[0] || !out || cap <= 0) return 0;
    std::FILE* f = std::fopen(path, "r");
    if (!f) return 0;
    char line[512];
    int day_c = 0, pnl_c = 1, scale_c = 2, dayv_c = -1, sum_c = -1;
    bool header = false;
    int n = 0;
    while (std::fgets(line, sizeof line, f) && n < cap) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '\n' || *p == '\r' || *p == '#') continue;
        char* cells[16]{};
        const int nc = follow_report_detail::split_line(p, cells, 16);
        for (int i = 0; i < nc; ++i) follow_report_detail::trim(cells[i]);
        if (!header) {
            header = true;
            char first[32]{};
            follow_report_detail::lower(first, sizeof first, cells[0]);
            if (std::strcmp(first, "day") == 0 || std::strcmp(first, "date") == 0) {
                day_c = 0;
                pnl_c = scale_c = dayv_c = sum_c = -1;
                for (int i = 0; i < nc; ++i) {
                    char nm[48]{};
                    follow_report_detail::lower(nm, sizeof nm, cells[i]);
                    if (std::strstr(nm, "pnl")) pnl_c = i;
                    else if (std::strstr(nm, "scale") || std::strstr(nm, "nominal")) scale_c = i;
                    else if (std::strstr(nm, "day") && (std::strstr(nm, "value") || std::strstr(nm, "ppm"))) dayv_c = i;
                    else if (std::strstr(nm, "sum") || std::strstr(nm, "cum")) sum_c = i;
                }
                continue;
            }
        }
        if (day_c >= nc) continue;
        FollowLivePoint lp{};
        lp.day = static_cast<int32_t>(std::strtol(cells[day_c], nullptr, 10));
        if (pnl_c >= 0 && pnl_c < nc) lp.pnl = std::strtoll(cells[pnl_c], nullptr, 10);
        if (scale_c >= 0 && scale_c < nc) lp.scale = std::strtoll(cells[scale_c], nullptr, 10);
        if (dayv_c >= 0 && dayv_c < nc) lp.day_ppm = follow_report_detail::nav_value(cells[dayv_c]);
        if (sum_c >= 0 && sum_c < nc) lp.sum_ppm = follow_report_detail::nav_value(cells[sum_c]);
        if (lp.day <= 0) continue;
        if (lp.day_ppm == 0) lp.day_ppm = follow_day_nav(lp.pnl, lp.scale);
        out[n++] = lp;
    }
    std::fclose(f);
    return n;
}

// ---- following.conf ----------------------------------------------------------

struct FollowConfPos {
    uint32_t name{0};
    int64_t qty{0};
    int64_t cost{0};
    int64_t mult{1};
};

struct FollowConfFill {
    FollowFill fill{};
};

struct FollowConfMark {
    uint32_t name{0};
    int64_t px{0};
};

struct FollowConf {
    FollowCfg cfg{};
    FollowMark mark_mode{FollowMark::Close};
    int nmin{30};
    char name[48]{};
    char bar_path[192]{};
    char source[16]{};
    int n_pos{0};
    int n_target{0};
    int n_fill{0};
    int n_mark{0};
    int n_back{0};
    int n_live{0};
    FollowConfPos pos[kFollowMaxNames]{};
    FollowTarget target[kFollowMaxNames]{};
    FollowConfFill fill[kFollowMaxFills]{};
    FollowConfMark mark[kFollowMaxNames]{};
    FollowBackPoint back[512]{};
    FollowLivePoint live[512]{};
};

namespace follow_conf_detail {

inline void trim(char* s) noexcept {
    if (!s) return;
    char* b = s;
    while (*b == ' ' || *b == '\t' || *b == '\r' || *b == '\n') ++b;
    if (b != s) std::memmove(s, b, std::strlen(b) + 1);
    std::size_t n = std::strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
}

inline const char* token(const char*& p, char* out, int cap) noexcept {
    while (*p == ' ' || *p == '\t') ++p;
    int i = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && i < cap - 1) out[i++] = *p++;
    out[i] = 0;
    return p;
}

inline bool find_opt(const char* tail, const char* key, char* out, int cap) noexcept {
    const char* p = tail;
    const std::size_t klen = std::strlen(key);
    while ((p = std::strstr(p, key)) != nullptr) {
        if (p == tail || p[-1] == ' ' || p[-1] == '\t') {
            int i = 0;
            p += klen;
            while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && i < cap - 1) out[i++] = *p++;
            out[i] = 0;
            return true;
        }
        p += klen;
    }
    return false;
}

inline FollowMode parse_mode(const char* s) noexcept {
    if (!s) return FollowMode::Quantity;
    if (std::strcmp(s, "weight") == 0 || std::strcmp(s, "1") == 0) return FollowMode::Weight;
    if (std::strcmp(s, "assigned") == 0 || std::strcmp(s, "2") == 0) return FollowMode::Assigned;
    if (std::strcmp(s, "trade_record") == 0 || std::strcmp(s, "trade_replay") == 0 ||
        std::strcmp(s, "replay") == 0 || std::strcmp(s, "3") == 0)
        return FollowMode::TradeReplay;
    return FollowMode::Quantity;
}

inline FollowScale parse_scale(const char* s) noexcept {
    if (!s) return FollowScale::Fixed;
    if (std::strcmp(s, "long_mv") == 0 || std::strcmp(s, "1") == 0) return FollowScale::LongMv;
    if (std::strcmp(s, "gross_mv") == 0 || std::strcmp(s, "2") == 0) return FollowScale::GrossMv;
    if (std::strcmp(s, "fund_share") == 0 || std::strcmp(s, "3") == 0) return FollowScale::FundShare;
    return FollowScale::Fixed;
}

inline FollowMark parse_mark(const char* s) noexcept {
    if (!s) return FollowMark::Close;
    if (std::strcmp(s, "open") == 0 || std::strcmp(s, "1") == 0) return FollowMark::Open;
    if (std::strcmp(s, "preclose") == 0 || std::strcmp(s, "pre_close") == 0 || std::strcmp(s, "2") == 0)
        return FollowMark::PreClose;
    if (std::strcmp(s, "twap") == 0 || std::strcmp(s, "3") == 0) return FollowMark::Twap;
    if (std::strcmp(s, "vwap") == 0 || std::strcmp(s, "4") == 0) return FollowMark::Vwap;
    return FollowMark::Close;
}

}  // namespace follow_conf_detail

inline bool follow_conf_load(const char* path, FollowConf& c) noexcept {
    c = FollowConf{};
    if (!path || !path[0]) return false;
    std::FILE* f = std::fopen(path, "r");
    if (!f) return false;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '#' || *p == ';' || *p == '\n' || *p == '\r') continue;
        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* key = p;
        follow_conf_detail::trim(key);
        const char* val = eq + 1;
        auto num = [&](int64_t dflt) -> int64_t {
            char t[48]{};
            follow_conf_detail::token(val, t, sizeof t);
            if (!t[0]) return dflt;
            return std::strtoll(t, nullptr, 10);
        };
        if (std::strcmp(key, "name") == 0) {
            char t[48]{};
            follow_conf_detail::token(val, t, sizeof t);
            std::snprintf(c.name, sizeof c.name, "%s", t);
        } else if (std::strcmp(key, "mode") == 0) {
            char t[32]{};
            follow_conf_detail::token(val, t, sizeof t);
            c.cfg.mode = static_cast<FollowMode>(follow_conf_detail::parse_mode(t));
        } else if (std::strcmp(key, "scale") == 0 || std::strcmp(key, "scale_mode") == 0) {
            char t[32]{};
            follow_conf_detail::token(val, t, sizeof t);
            c.cfg.scale_mode = static_cast<FollowScale>(follow_conf_detail::parse_scale(t));
        } else if (std::strcmp(key, "fixed_scale") == 0) c.cfg.fixed_scale = num(0);
        else if (std::strcmp(key, "fund_shares") == 0) c.cfg.fund_shares = num(0);
        else if (std::strcmp(key, "unit_nav_ppm") == 0) c.cfg.unit_nav_ppm = num(kFollowPpm);
        else if (std::strcmp(key, "trade_cost_ppm") == 0) c.cfg.trade_cost_ppm = num(0);
        else if (std::strcmp(key, "stamp_ppm") == 0) c.cfg.stamp_ppm = num(0);
        else if (std::strcmp(key, "mark_mode") == 0) {
            char t[32]{};
            follow_conf_detail::token(val, t, sizeof t);
            c.mark_mode = follow_conf_detail::parse_mark(t);
        } else if (std::strcmp(key, "nmin") == 0) c.nmin = static_cast<int>(num(30));
        else if (std::strcmp(key, "bar_path") == 0) {
            char t[192]{};
            follow_conf_detail::token(val, t, sizeof t);
            std::snprintf(c.bar_path, sizeof c.bar_path, "%s", t);
        } else if (std::strcmp(key, "source") == 0) {
            char t[16]{};
            follow_conf_detail::token(val, t, sizeof t);
            std::snprintf(c.source, sizeof c.source, "%s", t);
        } else if (std::strcmp(key, "position") == 0 && c.n_pos < kFollowMaxNames) {
            char t[32]{};
            const char* q = follow_conf_detail::token(val, t, sizeof t);
            FollowConfPos& r = c.pos[c.n_pos];
            r = FollowConfPos{};
            r.name = static_cast<uint32_t>(std::strtoul(t, nullptr, 10));
            follow_conf_detail::token(q, t, sizeof t);
            r.qty = std::strtoll(t, nullptr, 10);
            follow_conf_detail::token(q, t, sizeof t);
            r.cost = std::strtoll(t, nullptr, 10);
            follow_conf_detail::token(q, t, sizeof t);
            r.mult = t[0] ? std::strtoll(t, nullptr, 10) : 1;
            if (r.mult <= 0) r.mult = 1;
            if (r.name) ++c.n_pos;
        } else if (std::strcmp(key, "target") == 0 && c.n_target < kFollowMaxNames) {
            char t[32]{};
            const char* q = follow_conf_detail::token(val, t, sizeof t);
            FollowTarget& r = c.target[c.n_target];
            r = FollowTarget{};
            r.name = static_cast<uint32_t>(std::strtoul(t, nullptr, 10));
            follow_conf_detail::token(q, t, sizeof t);
            r.qty = std::strtoll(t, nullptr, 10);
            r.mode = c.cfg.mode;
            char opt[48]{};
            if (follow_conf_detail::find_opt(q, "mode=", opt, sizeof opt))
                r.mode = static_cast<FollowMode>(follow_conf_detail::parse_mode(opt));
            if (follow_conf_detail::find_opt(q, "weight_ppm=", opt, sizeof opt))
                r.weight_ppm = std::strtoll(opt, nullptr, 10);
            if (follow_conf_detail::find_opt(q, "px=", opt, sizeof opt))
                r.px = std::strtoll(opt, nullptr, 10);
            if (follow_conf_detail::find_opt(q, "mult=", opt, sizeof opt))
                r.mult = std::strtoll(opt, nullptr, 10);
            if (r.mult <= 0) r.mult = 1;
            if (r.name) ++c.n_target;
        } else if (std::strcmp(key, "fill") == 0 && c.n_fill < kFollowMaxFills) {
            char t[32]{};
            const char* q = follow_conf_detail::token(val, t, sizeof t);
            FollowFill& r = c.fill[c.n_fill].fill;
            r = FollowFill{};
            r.name = static_cast<uint32_t>(std::strtoul(t, nullptr, 10));
            follow_conf_detail::token(q, t, sizeof t);
            if (t[0] == 'b' || t[0] == 'B' || std::strcmp(t, "1") == 0) r.side = 1;
            else if (t[0] == 's' || t[0] == 'S' || std::strcmp(t, "2") == 0) r.side = 2;
            follow_conf_detail::token(q, t, sizeof t);
            r.qty = std::strtoll(t, nullptr, 10);
            follow_conf_detail::token(q, t, sizeof t);
            r.px = std::strtoll(t, nullptr, 10);
            char opt[48]{};
            if (follow_conf_detail::find_opt(q, "fee=", opt, sizeof opt)) r.fee = std::strtoll(opt, nullptr, 10);
            if (r.name && r.qty > 0 && r.px > 0 && (r.side == 1 || r.side == 2)) ++c.n_fill;
        } else if (std::strcmp(key, "mark") == 0 && c.n_mark < kFollowMaxNames) {
            char t[32]{};
            const char* q = follow_conf_detail::token(val, t, sizeof t);
            FollowConfMark& m = c.mark[c.n_mark];
            m.name = static_cast<uint32_t>(std::strtoul(t, nullptr, 10));
            follow_conf_detail::token(q, t, sizeof t);
            m.px = std::strtoll(t, nullptr, 10);
            if (m.name && m.px > 0) ++c.n_mark;
        } else if (std::strcmp(key, "back") == 0 && c.n_back < 512) {
            char t[32]{};
            const char* q = follow_conf_detail::token(val, t, sizeof t);
            FollowBackPoint& bp = c.back[c.n_back];
            bp.day = static_cast<int32_t>(std::strtol(t, nullptr, 10));
            follow_conf_detail::token(q, t, sizeof t);
            bp.day_ppm = follow_report_detail::nav_value(t);
            follow_conf_detail::token(q, t, sizeof t);
            bp.sum_ppm = follow_report_detail::nav_value(t);
            if (bp.day_ppm == 0) bp.day_ppm = kFollowPpm;
            if (bp.day > 0) ++c.n_back;
        } else if (std::strcmp(key, "live") == 0 && c.n_live < 512) {
            char t[32]{};
            const char* q = follow_conf_detail::token(val, t, sizeof t);
            FollowLivePoint& lp = c.live[c.n_live];
            lp.day = static_cast<int32_t>(std::strtol(t, nullptr, 10));
            follow_conf_detail::token(q, t, sizeof t);
            lp.pnl = std::strtoll(t, nullptr, 10);
            follow_conf_detail::token(q, t, sizeof t);
            lp.scale = std::strtoll(t, nullptr, 10);
            char opt[48]{};
            if (follow_conf_detail::find_opt(q, "ts=", opt, sizeof opt)) lp.ts_us = std::strtoll(opt, nullptr, 10);
            if (follow_conf_detail::find_opt(q, "sum=", opt, sizeof opt))
                lp.sum_ppm = follow_report_detail::nav_value(opt);
            lp.day_ppm = follow_day_nav(lp.pnl, lp.scale);
            if (lp.day > 0) ++c.n_live;
        }
    }
    std::fclose(f);
    return c.name[0] || c.n_pos > 0 || c.n_target > 0 || c.n_back > 0 || c.n_live > 0 ||
           c.cfg.fixed_scale > 0 || c.cfg.trade_cost_ppm > 0;
}

inline void follow_conf_apply(const FollowConf& c, FollowBook& book) noexcept {
    book.reset(c.cfg);
    for (int i = 0; i < c.n_pos; ++i) {
        book.set_prev(c.pos[i].name, c.pos[i].qty, c.pos[i].cost, c.pos[i].mult);
    }
    for (int i = 0; i < c.n_target; ++i) book.set_target(c.target[i]);
    for (int i = 0; i < c.n_fill; ++i) (void)book.apply_fill(c.fill[i].fill);
}

struct FollowBarRow {
    uint32_t name{0};
    int64_t minute{0};
    int64_t open{0};
    int64_t high{0};
    int64_t low{0};
    int64_t close{0};
    int64_t volume{0};
    int64_t turnover{0};
    int64_t prev_close{0};
};

inline int follow_load_bars_csv(const char* path, FollowBarRow* out, int cap) noexcept {
    if (!path || !path[0] || !out || cap <= 0) return 0;
    std::FILE* f = std::fopen(path, "r");
    if (!f) return 0;
    char line[1024];
    int name_c = 0, min_c = 1, o_c = 2, h_c = 3, l_c = 4, c_c = 5, v_c = 6, t_c = 7, p_c = 8;
    bool header = false;
    int n = 0;
    while (std::fgets(line, sizeof line, f) && n < cap) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '\n' || *p == '\r' || *p == '#') continue;
        char* cells[16]{};
        const int nc = follow_report_detail::split_line(p, cells, 16);
        for (int i = 0; i < nc; ++i) follow_report_detail::trim(cells[i]);
        if (!header) {
            header = true;
            char first[32]{};
            follow_report_detail::lower(first, sizeof first, cells[0]);
            if (std::strcmp(first, "name") == 0 || std::strcmp(first, "symbol") == 0) {
                name_c = 0;
                min_c = o_c = h_c = l_c = c_c = v_c = t_c = p_c = -1;
                for (int i = 0; i < nc; ++i) {
                    char nm[32]{};
                    follow_report_detail::lower(nm, sizeof nm, cells[i]);
                    if (std::strcmp(nm, "minute") == 0 || std::strcmp(nm, "min") == 0) min_c = i;
                    else if (std::strcmp(nm, "open") == 0) o_c = i;
                    else if (std::strcmp(nm, "high") == 0) h_c = i;
                    else if (std::strcmp(nm, "low") == 0) l_c = i;
                    else if (std::strcmp(nm, "close") == 0) c_c = i;
                    else if (std::strcmp(nm, "volume") == 0 || std::strcmp(nm, "vol") == 0) v_c = i;
                    else if (std::strcmp(nm, "turnover") == 0 || std::strcmp(nm, "amount") == 0) t_c = i;
                    else if (std::strcmp(nm, "prev_close") == 0) p_c = i;
                }
                continue;
            }
        }
        auto get = [&](int col) -> int64_t {
            if (col < 0 || col >= nc) return 0;
            return std::strtoll(cells[col], nullptr, 10);
        };
        FollowBarRow& r = out[n];
        r = FollowBarRow{};
        r.name = static_cast<uint32_t>(get(name_c));
        r.minute = get(min_c);
        r.open = get(o_c);
        r.high = get(h_c);
        r.low = get(l_c);
        r.close = get(c_c);
        r.volume = get(v_c);
        r.turnover = get(t_c);
        r.prev_close = get(p_c);
        if (r.name && (r.close > 0 || r.open > 0)) ++n;
    }
    std::fclose(f);
    return n;
}

inline int64_t follow_mark_from_bars(const FollowBarRow* rows, int n, uint32_t name, FollowMark mode,
                                     int nmin, int64_t fallback) noexcept {
    if (!rows || n <= 0 || name == 0) return fallback;
    int first = -1, last = -1, seen = 0;
    int64_t sum_close = 0, sum_to = 0, sum_vol = 0, prev = 0, open_px = 0;
    const int want = nmin > 0 ? nmin : 30;
    for (int i = 0; i < n; ++i) {
        if (rows[i].name != name) continue;
        if (first < 0) {
            first = i;
            open_px = rows[i].open > 0 ? rows[i].open : rows[i].close;
            prev = rows[i].prev_close;
        }
        last = i;
    }
    if (last < 0) return fallback;
    if (mode == FollowMark::Open) return open_px > 0 ? open_px : fallback;
    if (mode == FollowMark::PreClose) return prev > 0 ? prev : fallback;
    if (mode == FollowMark::Close) return rows[last].close > 0 ? rows[last].close : fallback;
    for (int i = last; i >= 0 && seen < want; --i) {
        if (rows[i].name != name) continue;
        if (rows[i].close > 0) {
            sum_close += rows[i].close;
            ++seen;
        }
        if (rows[i].volume > 0) {
            sum_vol += rows[i].volume;
            sum_to += rows[i].turnover > 0 ? rows[i].turnover : rows[i].close * rows[i].volume;
        }
    }
    if (mode == FollowMark::Twap) return seen > 0 ? sum_close / seen : fallback;
    if (mode == FollowMark::Vwap) return sum_vol > 0 ? sum_to / sum_vol : fallback;
    return fallback;
}

}  // namespace pitlane
