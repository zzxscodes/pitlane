#pragma once

// Final clearing table.
//
// The final table is one row per settled day: NAV change against the previous
// row, year-to-date return from the first accumulated NAV of the year, today's
// PnL on the settlement and close bases, cumulative PnL, accumulated and
// normalised cumulative NAV, current and historical maximum drawdown, product
// scale (net asset), and the distance to the warning and stop lines. Warning
// and stop gaps follow the desk convention `unit_nav / line - 1`; a line of
// zero reports 1.0 (100%) rather than dividing by zero.
//
// Every value is integer: NAV in ppm, PnL in base currency whole units,
// drawdown and gaps in ppm. The table is fixed capacity and computed on the
// console thread from a clearing snapshot.

#include "pitlane/clear/clearing.hpp"

#include <cstdint>
#include <cstdio>

namespace pitlane {

struct ClearFinalCfg {
    int64_t warning_nav_ppm{0};
    int64_t stop_nav_ppm{0};
    int64_t initial_nav_ppm{1000000};
    int32_t year{0};  // 0 uses the last row's year
};

struct ClearFinalRow {
    int32_t date{0};  // yyyymmdd
    int32_t year{0};
    uint32_t day_seq{0};
    int64_t settle_us{0};
    int64_t equity{0};
    int64_t unit_nav_ppm{0};
    int64_t cum_nav_ppm{0};   // accumulated NAV / initial NAV
    int64_t accu_nav_ppm{0};  // accumulated NAV (unit + distributions)
    int64_t nav_change_ppm{0};
    int64_t ytd_ppm{0};
    int64_t pnl_settle{0};
    int64_t pnl_close{0};
    int64_t cum_pnl{0};
    int64_t scale{0};
    int64_t drawdown_ppm{0};
    int64_t max_drawdown_ppm{0};
    int64_t warning_gap_ppm{0};
    int64_t stop_gap_ppm{0};
    int64_t fees{0};
    int64_t turnover{0};
    int64_t trades{0};
};

struct ClearFinalTable {
    int rows{0};
    int32_t year{0};
    int64_t warning_nav_ppm{0};
    int64_t stop_nav_ppm{0};
    int64_t initial_nav_ppm{1000000};
    int64_t last_unit_nav_ppm{0};
    int64_t last_cum_nav_ppm{0};
    int64_t last_cum_pnl{0};
    int64_t last_drawdown_ppm{0};
    int64_t last_max_drawdown_ppm{0};
    int64_t last_warning_gap_ppm{0};
    int64_t last_stop_gap_ppm{0};
    int64_t total_fees{0};
    int64_t total_turnover{0};
    int64_t total_trades{0};
    ClearFinalRow row[kClrMaxDays]{};
};

inline void clr_ymd_of(int64_t us, int32_t& ymd, int32_t& year) noexcept {
    int64_t z = us / 86400000000ll;
    if (us < 0 && us % 86400000000ll != 0) --z;
    z += 719468;
    const int64_t era = z >= 0 ? z / 146097 : (z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t y = static_cast<int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp + (mp < 10 ? 3 : -9);
    const int64_t yy = y + (m <= 2 ? 1 : 0);
    year = static_cast<int32_t>(yy);
    ymd = static_cast<int32_t>(yy * 10000 + static_cast<int64_t>(m) * 100 + d);
}

inline int64_t clear_line_gap_ppm(int64_t unit_nav_ppm, int64_t line_ppm) noexcept {
    if (line_ppm <= 0) return kClrPpm;  // line absent: fill 1.0
    if (unit_nav_ppm <= 0) return -kClrPpm;
    return (unit_nav_ppm - line_ppm) * kClrPpm / line_ppm;
}

inline bool clear_final_build(const ClearingReport& rep, const ClearFinalCfg& cfg, ClearFinalTable& out) noexcept {
    out = ClearFinalTable{};
    out.warning_nav_ppm = cfg.warning_nav_ppm;
    out.stop_nav_ppm = cfg.stop_nav_ppm;
    out.initial_nav_ppm = cfg.initial_nav_ppm > 0 ? cfg.initial_nav_ppm : kClrPpm;
    out.rows = rep.days < kClrMaxDays ? rep.days : kClrMaxDays;
    if (out.rows <= 0) return false;

    int64_t peak = 0;
    int64_t max_dd = 0;
    int64_t cum_pnl = 0;
    int64_t ytd_base = 0;
    int32_t cur_year = 0;
    int64_t prev_nav = 0;
    int64_t prev_accu = 0;
    for (int i = 0; i < out.rows; ++i) {
        const ClrDayStat& d = rep.day[i];
        ClearFinalRow& r = out.row[i];
        r.day_seq = d.day_seq;
        r.settle_us = d.settle_us;
        clr_ymd_of(d.settle_us, r.date, r.year);
        r.equity = d.equity;
        r.unit_nav_ppm = d.unit_nav;
        r.accu_nav_ppm = d.cum_nav > 0 ? d.cum_nav : d.unit_nav;
        r.cum_nav_ppm = r.accu_nav_ppm * kClrPpm / out.initial_nav_ppm;
        r.nav_change_ppm = (i > 0 && prev_nav > 0) ? (r.unit_nav_ppm - prev_nav) * kClrPpm / prev_nav : 0;
        if (cur_year != r.year) {
            cur_year = r.year;
            ytd_base = i > 0 ? prev_accu : out.initial_nav_ppm;
        }
        r.ytd_ppm = ytd_base > 0 ? (r.accu_nav_ppm - ytd_base) * kClrPpm / ytd_base : 0;
        r.pnl_settle = d.realized + d.settled - d.fees;
        r.pnl_close = d.pnl;
        cum_pnl += d.pnl;
        r.cum_pnl = cum_pnl;
        r.scale = d.equity;
        if (r.accu_nav_ppm > peak) peak = r.accu_nav_ppm;
        r.drawdown_ppm = peak > 0 && r.accu_nav_ppm < peak ? (peak - r.accu_nav_ppm) * kClrPpm / peak : 0;
        if (r.drawdown_ppm > max_dd) max_dd = r.drawdown_ppm;
        r.max_drawdown_ppm = max_dd;
        r.warning_gap_ppm = clear_line_gap_ppm(r.unit_nav_ppm, out.warning_nav_ppm);
        r.stop_gap_ppm = clear_line_gap_ppm(r.unit_nav_ppm, out.stop_nav_ppm);
        r.fees = d.fees;
        r.turnover = d.turnover;
        r.trades = d.trades;
        out.total_fees += d.fees;
        out.total_turnover += d.turnover;
        out.total_trades += d.trades;
        prev_nav = r.unit_nav_ppm;
        prev_accu = r.accu_nav_ppm;
    }
    out.year = cfg.year != 0 ? cfg.year : out.row[out.rows - 1].year;
    const ClearFinalRow& last = out.row[out.rows - 1];
    out.last_unit_nav_ppm = last.unit_nav_ppm;
    out.last_cum_nav_ppm = last.cum_nav_ppm;
    out.last_cum_pnl = last.cum_pnl;
    out.last_drawdown_ppm = last.drawdown_ppm;
    out.last_max_drawdown_ppm = last.max_drawdown_ppm;
    out.last_warning_gap_ppm = last.warning_gap_ppm;
    out.last_stop_gap_ppm = last.stop_gap_ppm;
    return true;
}

inline bool clear_final_csv(const ClearFinalTable& t, const char* path) noexcept {
    if (!path || !path[0]) return false;
    std::FILE* f = std::fopen(path, "w");
    if (!f) return false;
    std::fprintf(f,
                 "date,day_seq,equity,unit_nav_ppm,cum_nav_ppm,accu_nav_ppm,nav_change_ppm,ytd_ppm,"
                 "pnl_settle,pnl_close,cum_pnl,scale,drawdown_ppm,max_drawdown_ppm,"
                 "warning_gap_ppm,stop_gap_ppm,fees,turnover,trades\n");
    for (int i = 0; i < t.rows; ++i) {
        const ClearFinalRow& r = t.row[i];
        std::fprintf(f,
                     "%d,%u,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,"
                     "%lld,%lld,%lld\n",
                     r.date, static_cast<unsigned>(r.day_seq), static_cast<long long>(r.equity),
                     static_cast<long long>(r.unit_nav_ppm), static_cast<long long>(r.cum_nav_ppm),
                     static_cast<long long>(r.accu_nav_ppm), static_cast<long long>(r.nav_change_ppm),
                     static_cast<long long>(r.ytd_ppm), static_cast<long long>(r.pnl_settle),
                     static_cast<long long>(r.pnl_close), static_cast<long long>(r.cum_pnl),
                     static_cast<long long>(r.scale), static_cast<long long>(r.drawdown_ppm),
                     static_cast<long long>(r.max_drawdown_ppm), static_cast<long long>(r.warning_gap_ppm),
                     static_cast<long long>(r.stop_gap_ppm), static_cast<long long>(r.fees),
                     static_cast<long long>(r.turnover), static_cast<long long>(r.trades));
    }
    std::fclose(f);
    return true;
}

}  // namespace pitlane
