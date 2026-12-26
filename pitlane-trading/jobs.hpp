// Cold-path job worker for the web console: research grid sweeps and historical
// backtests run on one background thread, never on the trading thread. Requests
// arrive through a fixed SPSC ring; results are published through seqlocks.

#pragma once

#include "same_strat.hpp"
#include "maker_strat.hpp"

#include "pitlane/study/factor_lab.hpp"
#include "pitlane/study/tape_source.hpp"
#include "pitlane/util/sendjoin.hpp"
#include "research.hpp"
#include "study/backtest_report.hpp"
#include "study/portfolio_backtest.hpp"
#include "tape_io.hpp"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <pthread.h>
#include <time.h>
#include <vector>

namespace trading_jobs {

enum : uint8_t { kJobIdle = 0, kJobQueued = 1, kJobRunning = 2, kJobDone = 3, kJobFailed = 4 };

inline const char* job_state_name(uint8_t s) noexcept {
    switch (s) {
        case kJobQueued: return "queued";
        case kJobRunning: return "running";
        case kJobDone: return "done";
        case kJobFailed: return "failed";
        default: return "idle";
    }
}

struct JobReq {
    uint64_t id{0};
    uint32_t param_hash{0};
    uint8_t kind{0};  // 1 research, 2 factor backtest, 3 maker backtest, 4 realizable portfolio backtest
    uint32_t name{0};
    char tape[512]{};
    uint8_t factor_kind{2};
    uint16_t window{16};
    int8_t sign{1};
    int64_t threshold_ppm{10};
    int64_t qty{1};
    int64_t fee_ppm{20};
    int64_t cash{1000000};
    int64_t maker_join_ticks{1};
    int64_t maker_min_edge_ticks{1};
    int64_t maker_adverse_ticks{1};
    int64_t maker_max_ahead_ppm{2000000};
    int64_t maker_max_net{0};
    int64_t maker_cooldown_us{0};
    // Realizable portfolio backtest (kind 4).
    uint8_t exec_mode{0};  // 0 same-bar touch, 1 next-bar touch, 2 TWAP, 3 VWAP
    uint8_t exec_bars{1};
    int32_t rebalance_bars{1};
    uint8_t buckets{1};
    int64_t rebalance_threshold_ppm{0};
    int64_t max_spread_ppm{0};
    int64_t min_top_qty{1};
    int64_t slippage_ppm{0};
    uint8_t allow_short{1};
    uint8_t skip_locked{0};
};

struct ResearchRowOut {
    int32_t kind{0};
    int32_t window{0};
    int32_t horizon{0};
    int64_t n{0};
    int64_t ic{0};
    int64_t rank_ic{0};
    int64_t hit{0};
    int64_t turnover{0};
    int64_t icir{0};
    int64_t score{0};
};

struct ResearchResult {
    uint64_t id{0};
    uint32_t param_hash{0};
    uint8_t state{0};
    int64_t started_us{0};
    int64_t done_us{0};
    int32_t rows_n{0};
    ResearchRowOut rows[pitlane::FactorLab::kMaxRows]{};
    uint8_t best_kind{0};
    uint16_t best_window{0};
    int32_t best_horizon{0};
    int8_t best_sign{1};
    int64_t best_threshold_ppm{0};
    int64_t best_n{0};
    int64_t best_ic{0};
    int64_t best_rank_ic{0};
    int64_t best_hit{0};
    int64_t best_turnover{0};
    int64_t best_score{0};
    // Out-of-sample (last 30%) validation of the selected combo. Zero means
    // the split did not leave enough samples for an independent evaluation.
    int64_t best_oos_n{0};
    int64_t best_oos_rank_ic{0};
    int64_t best_oos_turnover{0};
    int64_t best_oos_score{0};
    // Fills from replaying the chosen factor on FactorStrategy. -1 means that
    // replay did not finish; the research grid itself can still succeed.
    int64_t same_fills{-1};
    char note[96]{};
};

struct CurvePointOut {
    int64_t ts_us{0};
    int64_t equity{0};
    int64_t dd_ppm{0};
};

struct BacktestResult {
    uint64_t id{0};
    uint32_t param_hash{0};
    uint8_t state{0};
    int64_t started_us{0};
    int64_t done_us{0};
    uint8_t mode{0};  // 0 factor, 1 maker, 2 realizable portfolio
    uint8_t kind{0};
    uint16_t window{0};
    int8_t sign{1};
    int64_t threshold_ppm{0};
    int64_t qty{0};
    int64_t fee_ppm{0};
    int64_t cash{0};
    int64_t points{0};
    int64_t trades{0};
    int64_t round_trips{0};
    int64_t wins{0};
    int64_t gross_pnl{0};
    int64_t fees{0};
    int64_t net_pnl{0};
    int64_t turnover{0};
    int64_t return_ppm{0};
    int64_t annual_ppm{0};
    int64_t sharpe_ppm{0};
    int64_t max_dd_ppm{0};
    int64_t sortino_ppm{0};
    int64_t calmar_ppm{0};
    int64_t benchmark_return_ppm{0};
    int64_t win_ppm{0};
    int64_t exposure_ppm{0};
    int64_t final_equity{0};
    int64_t span_us{0};
    int32_t curve_n{0};
    CurvePointOut curve[512]{};
    int64_t reprices{0};
    int64_t cancels{0};
    int64_t max_ahead{0};
    // Realizable portfolio parameters and counters.
    uint8_t exec_mode{0};
    uint8_t exec_bars{1};
    int32_t rebalance_bars{1};
    uint8_t buckets{1};
    int64_t rebalance_threshold_ppm{0};
    int64_t max_spread_ppm{0};
    int64_t min_top_qty{1};
    int64_t slippage_ppm{0};
    int64_t rebalances{0};
    int64_t blocked{0};
    int64_t threshold_skips{0};
    int64_t cancels_bt{0};
    // Report model: benchmark excess, information ratio, drawdown episodes,
    // yearly and monthly return tables.
    int64_t excess_ppm{0};
    int64_t info_ratio_milli{0};
    int32_t dd_n{0};
    trading_study::DrawdownRow dd[8]{};
    int32_t year_n{0};
    trading_study::PeriodRow years[24]{};
    int32_t month_n{0};
    trading_study::PeriodRow months[96]{};
    char note[96]{};
};

struct JobHistoryEntry {
    uint64_t id{0};
    uint32_t param_hash{0};
    uint8_t kind{0};  // 1 research, 2 factor, 3 maker, 4 portfolio
    uint8_t state{0};
    int8_t sign{1};
    uint8_t mode{0};
    uint8_t exec_mode{0};
    uint8_t exec_bars{1};
    uint8_t buckets{1};
    uint16_t window{16};
    uint32_t factor_kind{2};
    uint8_t allow_short{1};
    uint8_t skip_locked{0};
    uint8_t pad{0};
    int32_t rebalance_bars{1};
    int64_t threshold_ppm{0};
    int64_t fee_ppm{0};
    int64_t cash{0};
    int64_t slippage_ppm{0};
    int64_t rebalance_threshold_ppm{0};
    int64_t max_spread_ppm{0};
    int64_t min_top_qty{1};
    int64_t started_us{0};
    int64_t done_us{0};
    int64_t return_ppm{0};
    int64_t excess_ppm{0};
    int64_t trades{0};
    int64_t fees{0};
    int64_t rows_n{0};
    int64_t blocked{0};
    char tape[128]{};
    char note[48]{};
};

struct JobHistoryBoard {
    int32_t count{0};
    JobHistoryEntry row[16]{};
};

template <class T>
struct SeqCell {
    alignas(64) std::atomic<uint64_t> seq{0};
    T val{};

    void publish(const T& v) noexcept {
        const uint64_t s = seq.load(std::memory_order_relaxed);
        seq.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        val = v;
        seq.store(s + 2, std::memory_order_release);
    }

    bool read(T& out) const noexcept {
        for (int spin = 0; spin < 64; ++spin) {
            const uint64_t s1 = seq.load(std::memory_order_acquire);
            if (s1 & 1ull) continue;
            const T tmp = val;
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq.load(std::memory_order_acquire) == s1) {
                out = tmp;
                return true;
            }
        }
        return false;
    }
};

class JobWorker {
public:
    static constexpr uint32_t kReqCap = 8;

    ~JobWorker() { stop(); }

    bool start() noexcept {
        if (started_) return true;
        if (!run_.exchange(true, std::memory_order_acq_rel)) {
            if (pthread_create(&tid_, nullptr, &JobWorker::thread_main, this) != 0) {
                run_.store(false, std::memory_order_release);
                return false;
            }
        }
        started_ = true;
        return true;
    }

    void stop() noexcept {
        if (!started_) return;
        run_.store(false, std::memory_order_release);
        pthread_join(tid_, nullptr);
        started_ = false;
    }

    // Fills `r.id` when the caller left it zero.
    bool submit(JobReq& r) noexcept {
        if (!started_) return false;
        if (r.id == 0) r.id = next_id_.fetch_add(1, std::memory_order_relaxed);
        r.param_hash = hash_req(r);
        if (!q_.try_push(r)) return false;
        if (r.kind >= 2) backtest_req_.store(r.id, std::memory_order_release);
        else research_req_.store(r.id, std::memory_order_release);
        return true;
    }

    bool research(ResearchResult& out) const noexcept { return research_.read(out); }
    bool backtest(BacktestResult& out) const noexcept { return backtest_.read(out); }
    bool history(JobHistoryBoard& out) const noexcept { return history_.read(out); }

    // The newest id accepted by submit(). When it differs from the id returned by
    // research()/backtest(), that job has not published a state yet, so readers
    // must report it as queued instead of showing the previous run's result.
    uint64_t research_req_id() const noexcept { return research_req_.load(std::memory_order_acquire); }
    uint64_t backtest_req_id() const noexcept { return backtest_req_.load(std::memory_order_acquire); }

private:
    static void* thread_main(void* user) {
        static_cast<JobWorker*>(user)->loop();
        return nullptr;
    }

    void loop() noexcept {
        while (run_.load(std::memory_order_acquire)) {
            JobReq r{};
            if (q_.try_pop(r)) {
                run_job(r);
                continue;
            }
            timespec ts{0, 1000000};
            nanosleep(&ts, nullptr);
        }
    }

    void run_job(const JobReq& r) noexcept {
        if (r.kind == 4) {
            run_portfolio_backtest(r);
        } else if (r.kind == 2 || r.kind == 3) {
            run_backtest(r);
        } else {
            run_research(r);
        }
    }

    static uint32_t hash_req(const JobReq& r) noexcept {
        uint64_t h = 1469598103934665603ull;
        const auto mix = [&](uint64_t v) noexcept {
            h ^= v;
            h *= 1099511628211ull;
        };
        mix(r.kind);
        mix(r.name);
        mix(r.factor_kind);
        mix(r.window);
        mix(static_cast<uint64_t>(static_cast<int8_t>(r.sign)));
        mix(static_cast<uint64_t>(r.threshold_ppm));
        mix(static_cast<uint64_t>(r.qty));
        mix(static_cast<uint64_t>(r.fee_ppm));
        mix(static_cast<uint64_t>(r.cash));
        mix(r.exec_mode);
        mix(r.exec_bars);
        mix(static_cast<uint64_t>(r.rebalance_bars));
        mix(r.buckets);
        mix(static_cast<uint64_t>(r.rebalance_threshold_ppm));
        mix(static_cast<uint64_t>(r.max_spread_ppm));
        mix(static_cast<uint64_t>(r.min_top_qty));
        mix(static_cast<uint64_t>(r.slippage_ppm));
        mix(r.allow_short);
        mix(r.skip_locked);
        for (const char* p = r.tape; p && *p; ++p) mix(static_cast<unsigned char>(*p));
        return static_cast<uint32_t>(h ^ (h >> 32));
    }

    static JobHistoryEntry history_entry(const JobReq& r) noexcept {
        JobHistoryEntry e{};
        e.id = r.id;
        e.param_hash = r.param_hash;
        e.kind = r.kind;
        e.state = kJobRunning;
        e.sign = r.sign;
        e.mode = r.kind == 4 ? 2 : (r.kind == 3 ? 1 : 0);
        e.exec_mode = r.exec_mode;
        e.exec_bars = r.exec_bars;
        e.buckets = r.buckets;
        e.window = r.window;
        e.factor_kind = r.factor_kind;
        e.allow_short = r.allow_short;
        e.skip_locked = r.skip_locked;
        e.rebalance_bars = r.rebalance_bars;
        e.threshold_ppm = r.threshold_ppm;
        e.fee_ppm = r.fee_ppm;
        e.cash = r.cash;
        e.slippage_ppm = r.slippage_ppm;
        e.rebalance_threshold_ppm = r.rebalance_threshold_ppm;
        e.max_spread_ppm = r.max_spread_ppm;
        e.min_top_qty = r.min_top_qty;
        std::snprintf(e.tape, sizeof e.tape, "%s", r.tape);
        return e;
    }

    void history_record(const JobReq& r, uint8_t state, int64_t started_us, int64_t done_us, int64_t return_ppm,
                        int64_t excess_ppm, int64_t trades, int64_t fees, int64_t rows_n, int64_t blocked,
                        const char* note) noexcept {
        JobHistoryEntry e = history_entry(r);
        e.state = state;
        e.started_us = started_us;
        e.done_us = done_us;
        e.return_ppm = return_ppm;
        e.excess_ppm = excess_ppm;
        e.trades = trades;
        e.fees = fees;
        e.rows_n = rows_n;
        e.blocked = blocked;
        std::snprintf(e.note, sizeof e.note, "%s", note ? note : "");
        for (int i = 0; i < hist_board_.count; ++i) {
            if (hist_board_.row[i].id == e.id) {
                hist_board_.row[i] = e;
                history_.publish(hist_board_);
                return;
            }
        }
        const int keep = hist_board_.count < 16 ? hist_board_.count : 15;
        for (int i = keep; i > 0; --i) hist_board_.row[i] = hist_board_.row[i - 1];
        hist_board_.row[0] = e;
        if (hist_board_.count < 16) ++hist_board_.count;
        history_.publish(hist_board_);
    }

    void run_research(const JobReq& r) noexcept {
        ResearchResult out{};
        out.id = r.id;
        out.param_hash = r.param_hash;
        out.state = kJobRunning;
        out.started_us = now_us();
        history_record(r, kJobRunning, out.started_us, 0, 0, 0, 0, 0, 0, 0, "");
        research_.publish(out);

        std::vector<pitlane::Quote> tape;
        char source[40]{};
        if (!load_tape(r.tape, r.name, tape, source, sizeof source)) {
            out.state = kJobFailed;
            out.done_us = now_us();
            std::snprintf(out.note, sizeof out.note, "tape open failed");
            history_record(r, kJobFailed, out.started_us, out.done_us, 0, 0, 0, 0, 0, 0, out.note);
            research_.publish(out);
            return;
        }
        const int n = static_cast<int>(tape.size());
        if (n < 64) {
            out.state = kJobFailed;
            out.done_us = now_us();
            std::snprintf(out.note, sizeof out.note, "tape too short (%d rows)", n);
            history_record(r, kJobFailed, out.started_us, out.done_us, 0, 0, 0, 0, 0, 0, out.note);
            research_.publish(out);
            return;
        }

        int stride = n / 4096;
        if (stride < 1) stride = 1;
        const int split = n * 7 / 10;
        pitlane::FactorLab lab;
        pitlane::LabRow rows[pitlane::FactorLab::kMaxRows];
        const int nr = lab.sweep(tape.data(), n, stride, 0, split, rows, pitlane::FactorLab::kMaxRows);
        if (nr <= 0) {
            out.state = kJobFailed;
            out.done_us = now_us();
            std::snprintf(out.note, sizeof out.note, "no combo reached the sample floor");
            history_record(r, kJobFailed, out.started_us, out.done_us, 0, 0, 0, 0, 0, 0, out.note);
            research_.publish(out);
            return;
        }

        out.rows_n = nr;
        for (int i = 0; i < nr; ++i) {
            ResearchRowOut& d = out.rows[i];
            d.kind = rows[i].kind;
            d.window = rows[i].window;
            d.horizon = rows[i].horizon;
            d.n = rows[i].n;
            d.ic = rows[i].ic_ppm;
            d.rank_ic = rows[i].rank_ic_ppm;
            d.hit = rows[i].hit_ppm;
            d.turnover = rows[i].turnover_ppm;
            d.icir = rows[i].icir_milli;
            d.score = rows[i].score_ppm;
        }
        pitlane::LabPick pick{};
        if (lab.pick(tape.data(), n, rows[0], stride, split, pick)) {
            out.best_kind = rows[0].kind;
            out.best_window = rows[0].window;
            out.best_horizon = rows[0].horizon;
            out.best_sign = pick.sign;
            out.best_threshold_ppm = pick.threshold_ppm;
        } else {
            out.best_kind = rows[0].kind;
            out.best_window = rows[0].window;
            out.best_horizon = rows[0].horizon;
            out.best_sign = rows[0].rank_ic_ppm < 0 ? -1 : 1;
            out.best_threshold_ppm = 1;
        }
        out.best_n = rows[0].n;
        out.best_ic = rows[0].ic_ppm;
        out.best_rank_ic = rows[0].rank_ic_ppm;
        out.best_hit = rows[0].hit_ppm;
        out.best_turnover = rows[0].turnover_ppm;
        out.best_score = rows[0].score_ppm;
        {
            pitlane::LabRow oos{};
            const bool have_oos =
                lab.eval_combo(tape.data(), n, out.best_kind, out.best_window, out.best_horizon, stride, split, n,
                               oos) &&
                oos.n >= 1;
            if (have_oos) {
                std::vector<int64_t> mid(static_cast<std::size_t>(n));
                for (int i = 0; i < n; ++i)
                    mid[static_cast<std::size_t>(i)] = trading_study::mid_px(tape[static_cast<std::size_t>(i)]);
                const int64_t to = trading_study::eval_turnover(
                    tape, mid, out.best_kind, out.best_window, out.best_sign, out.best_threshold_ppm, stride, split,
                    n);
                out.best_oos_n = oos.n;
                out.best_oos_rank_ic = oos.rank_ic_ppm;
                out.best_oos_turnover = to;
                out.best_oos_score = trading_study::turnover_adjusted(oos.rank_ic_ppm, to);
            }
        }
        trading_same::FactorSpecIn spec{};
        spec.name = r.name;
        spec.kind = out.best_kind;
        spec.window = out.best_window;
        spec.sign = out.best_sign;
        spec.threshold_ppm = out.best_threshold_ppm > 0 ? out.best_threshold_ppm : 1;
        spec.qty = 1;
        spec.cash = 1000000;
        trading_same::FactorRun path{};
        const bool same = pitlane::mbo_tape_detail::is_mbo_tape(r.tape)
                              ? (trading_same::run_factor_mbo_tape(r.tape, spec, path) && path.ok)
                              : (trading_same::run_factor_tape(tape.data(), n, spec, path) && path.ok);
        out.same_fills = same ? path.fills : -1;
        out.state = kJobDone;
        out.done_us = now_us();
        if (same) {
            std::snprintf(out.note, sizeof out.note, "%s rows=%d stride=%d same_fills=%lld", source, n, stride,
                          static_cast<long long>(path.fills));
        } else {
            std::snprintf(out.note, sizeof out.note, "%s rows=%d stride=%d", source, n, stride);
        }
        history_record(r, kJobDone, out.started_us, out.done_us, out.best_score, 0, 0, 0, out.rows_n, 0, out.note);
        research_.publish(out);
    }

    void run_backtest(const JobReq& r) noexcept {
        BacktestResult out{};
        out.id = r.id;
        out.param_hash = r.param_hash;
        out.mode = r.kind == 3 ? 1 : 0;
        out.state = kJobRunning;
        out.started_us = now_us();
        history_record(r, kJobRunning, out.started_us, 0, 0, 0, 0, 0, 0, 0, "");
        backtest_.publish(out);

        std::vector<pitlane::Quote> tape;
        char source[40]{};
        if (!load_tape(r.tape, r.name, tape, source, sizeof source)) {
            out.state = kJobFailed;
            out.done_us = now_us();
            std::snprintf(out.note, sizeof out.note, "tape open failed");
            history_record(r, kJobFailed, out.started_us, out.done_us, 0, 0, 0, 0, 0, 0, out.note);
            backtest_.publish(out);
            return;
        }
        const int n = static_cast<int>(tape.size());

        // Maker job: passive orders on the touch, held/repriced/cancelled by
        // queue_policy. Depth tapes fill on trades; a quote tape uses its last
        // price as the trade trigger.
        if (r.kind == 3) {
            trading_maker::MakerSpec ms{};
            ms.name = r.name;
            ms.qty = r.qty;
            ms.join_ticks = r.maker_join_ticks;
            ms.min_edge_ticks = r.maker_min_edge_ticks;
            ms.adverse_ticks = r.maker_adverse_ticks;
            ms.max_ahead_ppm = r.maker_max_ahead_ppm;
            ms.max_net = r.maker_max_net;
            ms.cooldown_us = r.maker_cooldown_us;
            ms.fee_ppm = r.fee_ppm;
            ms.cash = r.cash;
            trading_maker::MakerRun run{};
            const bool mbo = pitlane::mbo_tape_detail::is_mbo_tape(r.tape);
            const bool ran = mbo ? trading_maker::run_maker_mbo_tape(r.tape, ms, run)
                                 : (n >= 2 && trading_maker::run_maker_tape(tape.data(), n, ms, run));
            if (!ran || !run.ok) {
                out.state = kJobFailed;
                out.done_us = now_us();
                std::snprintf(out.note, sizeof out.note, "maker path rejected (rows=%d)", n);
                history_record(r, kJobFailed, out.started_us, out.done_us, 0, 0, 0, 0, 0, 0, out.note);
                backtest_.publish(out);
                return;
            }
            out.kind = 0;
            out.window = 0;
            out.sign = 1;
            out.threshold_ppm = 0;
            out.qty = ms.qty;
            out.fee_ppm = r.fee_ppm;
            out.cash = r.cash;
            out.points = run.curve_n;
            out.trades = run.fills;
            out.round_trips = run.round_trips;
            out.wins = run.wins;
            out.fees = run.fees;
            out.net_pnl = run.equity - r.cash;
            out.gross_pnl = out.net_pnl + run.fees;
            out.turnover = run.turnover;
            out.final_equity = run.equity;
            out.span_us = run.last_us > run.first_us ? run.last_us - run.first_us : 0;
            out.return_ppm = r.cash > 0 ? out.net_pnl * 1000000 / r.cash : 0;
            out.annual_ppm = out.span_us >= 86400000000ll
                                 ? out.return_ppm * ((365ll * 86400000000ll) / out.span_us)
                                 : out.return_ppm;
            out.win_ppm = run.round_trips > 0 ? run.wins * 1000000 / run.round_trips : 0;
            out.exposure_ppm = run.samples > 0 ? run.exposed * 1000000 / run.samples : 0;
            out.reprices = run.reprices;
            out.cancels = run.cancels;
            out.max_ahead = run.max_ahead;
            int64_t peak = r.cash;
            out.curve_n = run.curve_n > 512 ? 512 : run.curve_n;
            long double mean = 0;
            long double m2 = 0;
            int steps = 0;
            for (int i = 0; i < out.curve_n; ++i) {
                const int64_t eq = run.curve[i].equity;
                if (eq > peak) peak = eq;
                int64_t dd = 0;
                if (peak > 0 && eq < peak) dd = (peak - eq) * 1000000 / peak;
                if (dd > out.max_dd_ppm) out.max_dd_ppm = dd;
                out.curve[i].ts_us = run.curve[i].ts_us;
                out.curve[i].equity = eq;
                out.curve[i].dd_ppm = dd;
                if (i > 0 && run.curve[i - 1].equity > 0) {
                    const long double ret = static_cast<long double>(eq - run.curve[i - 1].equity) /
                                            static_cast<long double>(run.curve[i - 1].equity);
                    ++steps;
                    const long double d = ret - mean;
                    mean += d / steps;
                    m2 += d * (ret - mean);
                }
            }
            if (steps > 1 && m2 > 0 && out.span_us > 0) {
                const long double sd = std::sqrt(static_cast<double>(m2 / (steps - 1)));
                const long double bar = static_cast<long double>(out.span_us) / steps;
                const long double per_year = bar > 0 ? (365.0L * 86400000000.0L) / bar : 1;
                if (sd > 0)
                    out.sharpe_ppm = static_cast<int64_t>(mean / sd * std::sqrt(static_cast<double>(per_year)) * 1000000.0L);
            }
            const CurveRisk risk = curve_risk(out.span_us, out.annual_ppm, out.max_dd_ppm, steps, out.curve_n,
                                              run.curve);
            out.sortino_ppm = risk.sortino_ppm;
            out.calmar_ppm = risk.calmar_ppm;
            out.benchmark_return_ppm = benchmark_return_ppm(tape, r.name);
            apply_curve_report(out, run.curve, out.curve_n, tape, r.name);
            out.state = kJobDone;
            out.done_us = now_us();
            std::snprintf(out.note, sizeof out.note,
                          "maker %s rows=%d fills=%lld orders=%lld reprices=%lld cooldown=%lld", source, n,
                          static_cast<long long>(run.fills), static_cast<long long>(run.orders),
                          static_cast<long long>(run.reprices), static_cast<long long>(ms.cooldown_us));
            history_record(r, kJobDone, out.started_us, out.done_us, out.return_ppm, out.excess_ppm, out.trades,
                           out.fees, 0, 0, out.note);
            backtest_.publish(out);
            return;
        }

        trading_same::FactorSpecIn spec{};
        spec.name = r.name;
        spec.kind = r.factor_kind;
        spec.window = r.window;
        spec.sign = r.sign;
        spec.threshold_ppm = r.threshold_ppm;
        spec.qty = r.qty;
        spec.fee_ppm = r.fee_ppm;
        spec.cash = r.cash;
        // A depth tape backtests on the recorded events with the queue matcher;
        // a quote tape keeps the instant fill of the quote replay.
        const bool mbo = pitlane::mbo_tape_detail::is_mbo_tape(r.tape);
        trading_same::FactorRun path{};
        const bool ran = mbo ? trading_same::run_factor_mbo_tape(r.tape, spec, path)
                             : (n >= 2 && trading_same::run_factor_tape(tape.data(), n, spec, path));
        if (!ran || !path.ok) {
            out.state = kJobFailed;
            out.done_us = now_us();
            std::snprintf(out.note, sizeof out.note, "same path rejected (rows=%d)", n);
            history_record(r, kJobFailed, out.started_us, out.done_us, 0, 0, 0, 0, 0, 0, out.note);
            backtest_.publish(out);
            return;
        }

        out.kind = r.factor_kind;
        out.window = r.window;
        out.sign = r.sign;
        out.threshold_ppm = r.threshold_ppm;
        out.qty = r.qty;
        out.fee_ppm = r.fee_ppm;
        out.cash = r.cash;
        out.points = path.curve_n;
        out.trades = path.fills;
        out.round_trips = path.round_trips;
        out.wins = path.wins;
        out.fees = path.fees;
        out.net_pnl = path.equity - r.cash;
        out.gross_pnl = out.net_pnl + path.fees;
        out.turnover = path.turnover;
        out.final_equity = path.equity;
        out.span_us = path.last_us > path.first_us ? path.last_us - path.first_us : 0;
        out.return_ppm = r.cash > 0 ? out.net_pnl * 1000000 / r.cash : 0;
        if (out.span_us >= 86400000000ll) {
            out.annual_ppm = out.return_ppm * ((365ll * 86400000000ll) / out.span_us);
        } else {
            out.annual_ppm = out.return_ppm;
        }
        out.win_ppm = path.round_trips > 0 ? path.wins * 1000000 / path.round_trips : 0;
        out.exposure_ppm = path.samples > 0 ? path.exposed * 1000000 / path.samples : 0;

        int64_t peak = r.cash;
        out.curve_n = path.curve_n > 512 ? 512 : path.curve_n;
        long double mean = 0;
        long double m2 = 0;
        int steps = 0;
        for (int i = 0; i < out.curve_n; ++i) {
            const int64_t eq = path.curve[i].equity;
            if (eq > peak) peak = eq;
            int64_t dd = 0;
            if (peak > 0 && eq < peak) dd = (peak - eq) * 1000000 / peak;
            if (dd > out.max_dd_ppm) out.max_dd_ppm = dd;
            out.curve[i].ts_us = path.curve[i].ts_us;
            out.curve[i].equity = eq;
            out.curve[i].dd_ppm = dd;
            if (i > 0 && path.curve[i - 1].equity > 0) {
                const long double ret =
                    static_cast<long double>(eq - path.curve[i - 1].equity) / static_cast<long double>(path.curve[i - 1].equity);
                ++steps;
                const long double d = ret - mean;
                mean += d / steps;
                m2 += d * (ret - mean);
            }
        }
        if (steps > 1 && m2 > 0 && out.span_us > 0) {
            const long double sd = std::sqrt(static_cast<double>(m2 / (steps - 1)));
            const long double bar = static_cast<long double>(out.span_us) / steps;
            const long double per_year = bar > 0 ? (365.0L * 86400000000.0L) / bar : 1;
            if (sd > 0) out.sharpe_ppm = static_cast<int64_t>(mean / sd * std::sqrt(static_cast<double>(per_year)) * 1000000.0L);
        }
        const CurveRisk risk = curve_risk(out.span_us, out.annual_ppm, out.max_dd_ppm, steps, out.curve_n, out.curve);
        out.sortino_ppm = risk.sortino_ppm;
        out.calmar_ppm = risk.calmar_ppm;
        out.benchmark_return_ppm = benchmark_return_ppm(tape, r.name);
        apply_curve_report(out, path.curve, out.curve_n, tape, r.name);
        out.state = kJobDone;
        out.done_us = now_us();
        if (out.span_us < 86400000000ll) {
            std::snprintf(out.note, sizeof out.note, "%s rows=%d same path annual=period (span<1d)", source, n);
        } else {
            std::snprintf(out.note, sizeof out.note, "%s rows=%d same path", source, n);
        }
        history_record(r, kJobDone, out.started_us, out.done_us, out.return_ppm, out.excess_ppm, out.trades,
                       out.fees, 0, 0, out.note);
        backtest_.publish(out);
    }

    static int64_t benchmark_return_ppm(const std::vector<pitlane::Quote>& tape, uint32_t want) noexcept {
        int64_t first = 0, last = 0;
        uint32_t only = want;
        for (const pitlane::Quote& q : tape) {
            int64_t mid = q.bid_px > 0 && q.ask_px > 0 ? (q.bid_px + q.ask_px) / 2 : q.last_px;
            if (mid <= 0) continue;
            if (only == 0) only = q.name;
            if (q.name != only) continue;
            if (first == 0) first = mid;
            last = mid;
        }
        return first > 0 ? (last - first) * 1000000ll / first : 0;
    }

    struct CurveRisk {
        int64_t sortino_ppm{0};
        int64_t calmar_ppm{0};
    };
    template <class Curve>
    static CurveRisk curve_risk(int64_t span_us, int64_t annual_ppm, int64_t max_dd_ppm, int steps, int curve_n,
                                const Curve* curve) noexcept {
        CurveRisk out{};
        long double mean = 0;
        long double m2 = 0;
        long double down_sq = 0;
        int n = 0;
        for (int i = 0; i < curve_n; ++i) {
            if (i == 0 || curve[i].equity <= 0 || curve[i - 1].equity <= 0) continue;
            const long double r = static_cast<long double>(curve[i].equity - curve[i - 1].equity) /
                                  static_cast<long double>(curve[i - 1].equity);
            ++n;
            const long double d = r - mean;
            mean += d / n;
            m2 += d * (r - mean);
            if (r < 0) down_sq += r * r;
        }
        if (n > 1 && span_us > 0 && down_sq > 0) {
            const long double dd = std::sqrt(static_cast<double>(down_sq / static_cast<long double>(n)));
            const long double bar = static_cast<long double>(span_us) / n;
            const long double per_year = bar > 0 ? (365.0L * 86400000000.0L) / bar : 1;
            if (dd > 0) out.sortino_ppm = static_cast<int64_t>(mean / dd * std::sqrt(static_cast<double>(per_year)) * 1000000.0L);
        }
        (void)steps;
        (void)m2;
        if (max_dd_ppm > 0) out.calmar_ppm = annual_ppm * 1000000ll / max_dd_ppm;
        return out;
    }

    static void copy_report(BacktestResult& out, const trading_study::BacktestReport& rpt) noexcept {
        out.benchmark_return_ppm = rpt.benchmark_return_ppm;
        out.excess_ppm = rpt.excess_ppm;
        out.info_ratio_milli = rpt.info_ratio_milli;
        out.dd_n = rpt.dd_n;
        for (int i = 0; i < rpt.dd_n && i < 8; ++i) out.dd[i] = rpt.dd[i];
        out.year_n = rpt.year_n;
        for (int i = 0; i < rpt.year_n && i < 24; ++i) out.years[i] = rpt.years[i];
        out.month_n = rpt.month_n;
        for (int i = 0; i < rpt.month_n && i < 96; ++i) out.months[i] = rpt.months[i];
    }

    static int64_t quote_mid(const pitlane::Quote& q) noexcept {
        if (q.bid_px > 0 && q.ask_px > 0 && q.ask_px >= q.bid_px) return (q.bid_px + q.ask_px) / 2;
        return q.last_px > 0 ? q.last_px : 0;
    }

    template <class Curve>
    void apply_curve_report(BacktestResult& out, const Curve* curve, int curve_n,
                            const std::vector<pitlane::Quote>& tape, uint32_t name) noexcept {
        if (!curve || curve_n <= 0 || out.cash <= 0) return;
        const int m = curve_n > 512 ? 512 : curve_n;
        int64_t ts[512]{};
        int64_t eq[512]{};
        int64_t bench[512]{};
        size_t qi = 0;
        int64_t first_mid = 0;
        int64_t last_mid = 0;
        for (int i = 0; i < m; ++i) {
            ts[i] = curve[i].ts_us;
            eq[i] = curve[i].equity;
            while (qi < tape.size()) {
                const pitlane::Quote& q = tape[qi];
                if (name != 0 && q.name != 0 && q.name != name) {
                    ++qi;
                    continue;
                }
                const int64_t qt = q.local_us > 0 ? q.local_us : q.exch_us;
                if (qt > ts[i]) break;
                const int64_t mid = quote_mid(q);
                if (mid > 0) {
                    if (first_mid <= 0) first_mid = mid;
                    last_mid = mid;
                }
                ++qi;
            }
            if (last_mid <= 0) {
                for (const pitlane::Quote& q : tape) {
                    const int64_t mid = quote_mid(q);
                    if (mid > 0) {
                        first_mid = mid;
                        last_mid = mid;
                        break;
                    }
                }
            }
            bench[i] = first_mid > 0
                           ? static_cast<int64_t>(static_cast<__int128>(out.cash) * last_mid / first_mid)
                           : out.cash;
        }
        trading_study::BacktestReport rpt{};
        if (trading_study::summarize(ts, eq, bench, m, out.cash, rpt)) copy_report(out, rpt);
    }

    void run_portfolio_backtest(const JobReq& r) noexcept {
        BacktestResult out{};
        out.id = r.id;
        out.param_hash = r.param_hash;
        out.mode = 2;
        out.kind = r.factor_kind;
        out.window = r.window;
        out.sign = r.sign;
        out.threshold_ppm = r.threshold_ppm;
        out.qty = r.qty;
        out.fee_ppm = r.fee_ppm;
        out.cash = r.cash;
        out.exec_mode = r.exec_mode;
        out.exec_bars = r.exec_bars;
        out.rebalance_bars = r.rebalance_bars;
        out.buckets = r.buckets;
        out.rebalance_threshold_ppm = r.rebalance_threshold_ppm;
        out.max_spread_ppm = r.max_spread_ppm;
        out.min_top_qty = r.min_top_qty;
        out.slippage_ppm = r.slippage_ppm;
        out.state = kJobRunning;
        out.started_us = now_us();
        history_record(r, kJobRunning, out.started_us, 0, 0, 0, 0, 0, 0, 0, "");
        backtest_.publish(out);

        std::vector<pitlane::Quote> tape;
        char source[40]{};
        if (!load_tape(r.tape, r.name, tape, source, sizeof source)) {
            out.state = kJobFailed;
            out.done_us = now_us();
            std::snprintf(out.note, sizeof out.note, "tape open failed");
            history_record(r, kJobFailed, out.started_us, out.done_us, 0, 0, 0, 0, 0, 0, out.note);
            backtest_.publish(out);
            return;
        }
        const int n = static_cast<int>(tape.size());
        trading_study::PortfolioSpec sp{};
        sp.name = r.name;
        sp.kind = r.factor_kind;
        sp.window = r.window;
        sp.sign = r.sign;
        sp.threshold_ppm = r.threshold_ppm;
        sp.cash = r.cash;
        sp.fee_ppm = r.fee_ppm;
        sp.slippage_ppm = r.slippage_ppm;
        sp.exec_mode = r.exec_mode;
        sp.exec_bars = r.exec_bars;
        sp.rebalance_bars = r.rebalance_bars;
        sp.buckets = r.buckets;
        sp.rebalance_threshold_ppm = r.rebalance_threshold_ppm;
        sp.max_spread_ppm = r.max_spread_ppm;
        sp.min_top_qty = r.min_top_qty;
        sp.allow_short = r.allow_short;
        sp.skip_locked = r.skip_locked;
        trading_study::PortfolioRun prun{};
        std::vector<trading_study::PortfolioPoint> pts;
        pts.reserve(static_cast<std::size_t>(n > 4096 ? 4096 : n));
        if (!trading_study::run_portfolio_tape(tape.data(), n, sp, prun, &pts) || !prun.ok || pts.empty()) {
            out.state = kJobFailed;
            out.done_us = now_us();
            std::snprintf(out.note, sizeof out.note, "portfolio path rejected (rows=%d)", n);
            history_record(r, kJobFailed, out.started_us, out.done_us, 0, 0, 0, 0, 0, 0, out.note);
            backtest_.publish(out);
            return;
        }
        out.points = prun.curve_n;
        out.trades = prun.trades;
        out.fees = prun.fees;
        out.turnover = prun.turnover;
        out.rebalances = prun.rebalances;
        out.blocked = prun.blocked;
        out.threshold_skips = prun.threshold_skips;
        out.cancels_bt = prun.cancels;
        out.exposure_ppm = prun.exposure_ppm;
        out.final_equity = prun.final_equity;
        out.net_pnl = prun.final_equity - r.cash;
        out.gross_pnl = out.net_pnl + prun.fees;
        out.return_ppm = r.cash > 0 ? out.net_pnl * 1000000 / r.cash : 0;
        out.span_us = prun.span_us;
        out.annual_ppm = out.span_us >= 86400000000ll
                             ? out.return_ppm * ((365ll * 86400000000ll) / out.span_us)
                             : out.return_ppm;
        int64_t peak = r.cash;
        out.max_dd_ppm = 0;
        for (const auto& pt : pts) {
            if (pt.equity > peak) peak = pt.equity;
            const int64_t dd = peak > 0 && pt.equity < peak ? (peak - pt.equity) * 1000000 / peak : 0;
            if (dd > out.max_dd_ppm) out.max_dd_ppm = dd;
        }
        long double mean = 0;
        long double m2 = 0;
        int steps = 0;
        for (size_t i = 1; i < pts.size(); ++i) {
            if (pts[i - 1].equity <= 0) continue;
            const long double ret = static_cast<long double>(pts[i].equity - pts[i - 1].equity) /
                                    static_cast<long double>(pts[i - 1].equity);
            ++steps;
            const long double d = ret - mean;
            mean += d / steps;
            m2 += d * (ret - mean);
        }
        if (steps > 1 && m2 > 0 && out.span_us > 0) {
            const long double sd = std::sqrt(static_cast<double>(m2 / (steps - 1)));
            const long double bar = static_cast<long double>(out.span_us) / steps;
            const long double per_year = bar > 0 ? (365.0L * 86400000000.0L) / bar : 1;
            if (sd > 0)
                out.sharpe_ppm = static_cast<int64_t>(mean / sd * std::sqrt(static_cast<double>(per_year)) * 1000000.0L);
        }
        const CurveRisk risk = curve_risk(out.span_us, out.annual_ppm, out.max_dd_ppm, steps,
                                          static_cast<int>(pts.size()), pts.data());
        out.sortino_ppm = risk.sortino_ppm;
        out.calmar_ppm = risk.calmar_ppm;

        const size_t pn = pts.size();
        std::vector<int64_t> ts(pn), eq(pn), bench(pn);
        for (size_t i = 0; i < pn; ++i) {
            ts[i] = pts[i].ts_us;
            eq[i] = pts[i].equity;
            bench[i] = pts[i].benchmark;
        }
        trading_study::BacktestReport rpt{};
        if (trading_study::summarize(ts.data(), eq.data(), bench.data(), static_cast<int>(pn), r.cash, rpt)) {
            copy_report(out, rpt);
        }
        out.curve_n = prun.curve_n;
        for (int i = 0; i < prun.curve_n && i < 512; ++i) {
            out.curve[i].ts_us = prun.curve[i].ts_us;
            out.curve[i].equity = prun.curve[i].equity;
            out.curve[i].dd_ppm = prun.curve[i].dd_ppm;
        }
        out.state = kJobDone;
        out.done_us = now_us();
        std::snprintf(out.note, sizeof out.note,
                      "%s rows=%d portfolio exec=%u bars=%u buckets=%u rebal=%lld blocked=%lld", source, n,
                      static_cast<unsigned>(out.exec_mode), static_cast<unsigned>(out.exec_bars),
                      static_cast<unsigned>(out.buckets), static_cast<long long>(out.rebalances),
                      static_cast<long long>(out.blocked));
        history_record(r, kJobDone, out.started_us, out.done_us, out.return_ppm, out.excess_ppm, out.trades,
                       out.fees, 0, out.blocked, out.note);
        backtest_.publish(out);
    }

    // Loads the configured tape with format auto-detection (.mbo, .plt,
    // .parquet, .csv). An explicit path must load; only an empty path falls
    // back to the deterministic synthetic demo tape.
    static bool load_tape(const char* path, uint32_t name, std::vector<pitlane::Quote>& tape, char* note, int cap) {
        tape.clear();
        const bool need = path && path[0];
        if (need) {
            trading_study::TapeStats st{};
            char kind[16]{};
            if (!trading_io::load_quotes(path, name, tape, st, kind, sizeof kind)) {
                tape.clear();
                return false;
            }
            std::snprintf(note, static_cast<std::size_t>(cap), "%s", kind);
            return true;
        }
        synth_tape(tape);
        std::snprintf(note, static_cast<std::size_t>(cap), "synthetic");
        return true;
    }

    // Deterministic tape used when no file is configured.
    static void synth_tape(std::vector<pitlane::Quote>& out) {
        constexpr int kN = 600;
        out.clear();
        out.reserve(kN);
        const int64_t base = 1700000000000000ll;
        for (int i = 0; i < kN; ++i) {
            const int64_t trend = i < kN / 2 ? static_cast<int64_t>(i) * 200 : (kN - i) * 200;
            const int64_t px = 1000000 + trend + (static_cast<int64_t>(i) * 7919) % 4001 - 2000;
            pitlane::Quote q{};
            q.name = 1;
            q.exch_us = base + static_cast<int64_t>(i) * 1000000;
            q.local_us = q.exch_us;
            q.bid_px = px - 500;
            q.ask_px = px + 500;
            q.last_px = px;
            q.bid_qty = 100;
            q.ask_qty = 100;
            q.last_qty = 10;
            out.push_back(q);
        }
    }

    static int64_t now_us() noexcept {
        timespec ts{};
        clock_gettime(CLOCK_REALTIME, &ts);
        return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
    }

    pitlane::SendJoinRing<JobReq, kReqCap> q_{};
    SeqCell<ResearchResult> research_{};
    SeqCell<BacktestResult> backtest_{};
    SeqCell<JobHistoryBoard> history_{};
    JobHistoryBoard hist_board_{};
    std::atomic<uint64_t> next_id_{1};
    std::atomic<uint64_t> research_req_{0};
    std::atomic<uint64_t> backtest_req_{0};
    std::atomic<bool> run_{false};
    pthread_t tid_{};
    bool started_{false};
};

}  // namespace trading_jobs
