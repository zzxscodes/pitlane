// Cold-path performance report model: fixed-capacity, deterministic and
// allocation-free. The console and CLI both format the result; the trading
// thread never calls it.

#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

namespace trading_study {

struct DrawdownRow {
    int32_t peak_idx{0};
    int32_t trough_idx{0};
    int32_t recover_idx{-1};
    int64_t depth_ppm{0};
    int32_t length_bars{0};
    int32_t to_trough_bars{0};
    int32_t recovery_bars{-1};
    int64_t peak_us{0};
    int64_t trough_us{0};
    int64_t recover_us{0};
};

struct PeriodRow {
    int16_t year{0};
    int8_t month{0};  // 0 for yearly rows, 1..12 for monthly rows
    uint8_t pad{0};
    int32_t pad2{0};
    int64_t return_ppm{0};
};

struct BacktestReport {
    int64_t start_equity{0};
    int64_t final_equity{0};
    int64_t total_return_ppm{0};
    int64_t benchmark_return_ppm{0};
    int64_t excess_ppm{0};
    int64_t info_ratio_milli{0};
    int32_t dd_n{0};
    DrawdownRow dd[8]{};
    int32_t year_n{0};
    PeriodRow years[24]{};
    int32_t month_n{0};
    PeriodRow months[96]{};
};

inline int64_t report_ret_ppm(int64_t base, int64_t cur) noexcept {
    if (base <= 0) return 0;
    const __int128 num = static_cast<__int128>(cur - base) * 1000000;
    return static_cast<int64_t>(num / base);
}

// Civil date (year/month) from microseconds since the Unix epoch. Timestamps
// below one day yield 1970-01; arbitrary monotone tape times are accepted.
inline void report_ym(int64_t ts_us, int16_t& year, int8_t& month) noexcept {
    int64_t days = ts_us / 86400000000ll;
    if (ts_us < 0 && ts_us % 86400000000ll != 0) --days;
    int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t yy = static_cast<int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned mm = mp < 10 ? mp + 3 : mp - 9;
    year = static_cast<int16_t>(yy + (mm <= 2 ? 1 : 0));
    month = static_cast<int8_t>(mm);
}

inline void report_insert_dd(BacktestReport& out, const DrawdownRow& row) noexcept {
    if (row.depth_ppm <= 0) return;
    int pos = out.dd_n;
    if (out.dd_n < 8) {
        ++out.dd_n;
    } else {
        if (row.depth_ppm <= out.dd[7].depth_ppm) return;
        pos = 7;
    }
    while (pos > 0 && (out.dd[pos - 1].depth_ppm < row.depth_ppm ||
                       (out.dd[pos - 1].depth_ppm == row.depth_ppm &&
                        out.dd[pos - 1].peak_idx > row.peak_idx))) {
        if (pos < 8) out.dd[pos] = out.dd[pos - 1];
        --pos;
    }
    out.dd[pos] = row;
}

inline void report_append_period(PeriodRow* rows, int32_t& n, int32_t cap, const PeriodRow& row) noexcept {
    if (n < cap) {
        rows[n++] = row;
        return;
    }
    if (cap <= 1) {
        rows[0] = row;
        return;
    }
    std::memmove(rows, rows + 1, static_cast<std::size_t>(cap - 1) * sizeof(PeriodRow));
    rows[cap - 1] = row;
}

// `eq` and `bench` are sampled at the same timestamps in non-decreasing order.
// `start_equity` is the capital before the first sample (benchmark is measured
// against the same base, matching the existing benchmark return definition).
inline bool summarize(const int64_t* ts, const int64_t* eq, const int64_t* bench, int n, int64_t start_equity,
                      BacktestReport& out) noexcept {
    out = BacktestReport{};
    if (!ts || !eq || n <= 0 || start_equity <= 0) return false;
    out.start_equity = start_equity;
    out.final_equity = eq[n - 1];
    out.total_return_ppm = report_ret_ppm(start_equity, out.final_equity);
    const int64_t final_bench = bench ? bench[n - 1] : start_equity;
    out.benchmark_return_ppm = report_ret_ppm(start_equity, final_bench);
    out.excess_ppm = out.total_return_ppm - out.benchmark_return_ppm;

    // Drawdown episodes: the largest eight distinct peak-to-recovery spells.
    int64_t peak = eq[0];
    int32_t peak_idx = 0;
    bool active = false;
    DrawdownRow cur{};
    int64_t max_dd_ppm = 0;
    auto finish = [&](int32_t end_idx) noexcept {
        if (!active) return;
        cur.to_trough_bars = cur.trough_idx - cur.peak_idx;
        cur.recover_idx = end_idx;
        cur.recovery_bars = end_idx >= 0 ? (end_idx - cur.trough_idx) : -1;
        cur.recover_us = end_idx >= 0 ? ts[end_idx] : 0;
        cur.length_bars = end_idx >= 0 ? (end_idx - cur.peak_idx) : (n - 1 - cur.peak_idx);
        report_insert_dd(out, cur);
        active = false;
    };
    for (int i = 1; i < n; ++i) {
        if (eq[i] >= peak) {
            if (active) finish(i);
            if (eq[i] > peak) {
                peak = eq[i];
                peak_idx = i;
            }
            continue;
        }
        const int64_t dd = report_ret_ppm(peak, eq[i]);
        const int64_t depth = dd < 0 ? -dd : dd;
        if (depth > max_dd_ppm) max_dd_ppm = depth;
        if (!active) {
            active = true;
            cur = DrawdownRow{};
            cur.peak_idx = peak_idx;
            cur.peak_us = ts[peak_idx];
            cur.trough_idx = i;
            cur.trough_us = ts[i];
            cur.depth_ppm = depth;
        } else if (depth > cur.depth_ppm) {
            cur.trough_idx = i;
            cur.trough_us = ts[i];
            cur.depth_ppm = depth;
        }
    }
    if (active) finish(-1);
    (void)max_dd_ppm;

    // Calendar year/month returns, compounded from the prior period close.
    int16_t cur_y = 0;
    int8_t cur_m = 0;
    report_ym(ts[0], cur_y, cur_m);
    int64_t base = start_equity;
    int64_t bench_base = start_equity;
    int64_t next_base = start_equity;
    int64_t next_bench_base = start_equity;
    PeriodRow month_rows[96]{};
    PeriodRow bench_months[96]{};
    int32_t mrows_n = 0;
    int32_t bmonths_n = 0;
    auto append_month = [&](int16_t y, int8_t m, int64_t end_eq, int64_t end_b, bool final_sample) noexcept {
        PeriodRow r{};
        r.year = y;
        r.month = m;
        r.return_ppm = report_ret_ppm(base, end_eq);
        report_append_period(month_rows, mrows_n, 96, r);
        PeriodRow br{};
        br.year = y;
        br.month = m;
        br.return_ppm = report_ret_ppm(bench_base, end_b);
        report_append_period(bench_months, bmonths_n, 96, br);
        if (!final_sample) {
            next_base = end_eq;
            next_bench_base = end_b;
        }
    };
    for (int i = 1; i < n; ++i) {
        int16_t y = 0;
        int8_t m = 0;
        report_ym(ts[i], y, m);
        if (y != cur_y || m != cur_m) {
            const int64_t end_eq = eq[i - 1];
            const int64_t end_b = bench ? bench[i - 1] : start_equity;
            append_month(cur_y, cur_m, end_eq, end_b, false);
            base = next_base;
            bench_base = next_bench_base;
            cur_y = y;
            cur_m = m;
        }
    }
    append_month(cur_y, cur_m, eq[n - 1], bench ? bench[n - 1] : start_equity, true);

    // Build year rows from the monthly series (a single year with partial
    // months still compounds exactly the same returns).
    for (int32_t i = 0; i < mrows_n; ++i) {
        const PeriodRow& mr = month_rows[i];
        if (out.year_n == 0 || out.years[out.year_n - 1].year != mr.year) {
            PeriodRow yr{};
            yr.year = mr.year;
            yr.month = 0;
            yr.return_ppm = mr.return_ppm;
            report_append_period(out.years, out.year_n, 24, yr);
        } else {
            PeriodRow& yr = out.years[out.year_n - 1];
            // Compounding monthly returns: (1+a)(1+b)-1 = a+b+a*b/1e6.
            const __int128 prod = static_cast<__int128>(yr.return_ppm) * mr.return_ppm;
            yr.return_ppm = yr.return_ppm + mr.return_ppm + static_cast<int64_t>(prod / 1000000);
        }
    }
    out.month_n = mrows_n;
    for (int32_t i = 0; i < mrows_n; ++i) out.months[i] = month_rows[i];

    // Information ratio from monthly active returns when at least two months
    // exist; short spans leave it at zero.
    if (mrows_n >= 2) {
        long double sum = 0;
        long double sq = 0;
        for (int32_t i = 0; i < mrows_n; ++i) {
            const long double active = static_cast<long double>(month_rows[i].return_ppm - bench_months[i].return_ppm) /
                                       1000000.0L;
            sum += active;
            sq += active * active;
        }
        const long double mean = sum / mrows_n;
        long double var = sq / mrows_n - mean * mean;
        if (var < 0) var = 0;
        if (var > 0) {
            const long double sd = std::sqrt(static_cast<double>(var));
            if (sd > 0) {
                out.info_ratio_milli = static_cast<int64_t>(
                    mean / sd * std::sqrt(12.0) * 1000.0L);
            }
        }
    }
    return true;
}

}  // namespace trading_study
