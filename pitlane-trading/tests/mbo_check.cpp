// Application-level check for the recorded market-by-order path: the console
// backtest job and the CLI backtest both reach run_factor_mbo_tape, the research
// loader builds quote rows from the same replay, and the tape browser can read
// the file back. No broker SDK.
#include "../jobs.hpp"
#include "../same_strat.hpp"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <unistd.h>
#include <vector>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++failures;
    }
}

pitlane::SameEvent snap(uint32_t name, uint64_t id, int64_t px, int64_t qty, uint8_t side, uint64_t seq, int last,
                        int64_t ts) {
    pitlane::SameEvent e = pitlane::same_snap(name, id, px, qty, side, seq, last, ts, ts);
    e.aux = 1; // tick size for the snapshot loader
    return e;
}

pitlane::SameEvent mbo(uint32_t name, uint64_t id, uint64_t seq, int64_t px, int64_t qty, uint8_t side, uint8_t act,
                       int64_t ts) {
    pitlane::MboNote n{};
    n.name = name;
    n.id = id;
    n.seq = seq;
    n.px = px;
    n.qty = qty;
    n.side = side;
    n.act = act;
    n.stamp_us = ts;
    return pitlane::same_mbo(n, ts, ts);
}

constexpr int64_t kBase = 1700000000000000ll;

} // namespace

int main() {
    char dir[] = "/tmp/pitlane_mbo_check_XXXXXX";
    if (!::mkdtemp(dir)) {
        std::fprintf(stderr, "mkdtemp failed\n");
        return 1;
    }
    char tape_path[512];
    std::snprintf(tape_path, sizeof tape_path, "%s/depth.mbo", dir);

    // A book made of one snapshot plus depth updates whose top walks down, so
    // the momentum factor flips to a sell and the queue matcher fills it.
    std::vector<pitlane::SameEvent> rows;
    rows.push_back(snap(1, 1001, 1000000, 10, 1, 1, 0, kBase));
    rows.push_back(snap(1, 1002, 1000010, 10, 2, 1, 1, kBase));
    rows.push_back(mbo(1, 1003, 2, 1000004, 5, 1, static_cast<uint8_t>(pitlane::BookAct::Add), kBase + 1000000));
    rows.push_back(mbo(1, 1004, 3, 1000005, 5, 1, static_cast<uint8_t>(pitlane::BookAct::Add), kBase + 2000000));
    rows.push_back(mbo(1, 1005, 4, 1000006, 5, 2, static_cast<uint8_t>(pitlane::BookAct::Add), kBase + 3000000));

    pitlane::MboTapeWriter writer;
    check(writer.open(tape_path), "open writer");
    check(writer.append(rows.data(), static_cast<int>(rows.size())), "append events");
    check(writer.commit(), "commit version");
    check(writer.rows() == rows.size(), "writer row count");
    writer.close();

    pitlane::MboTapeReader reader;
    pitlane::MboTapeMeta meta{};
    check(reader.open(tape_path), "open reader");
    check(reader.meta(meta) && meta.rows == rows.size(), "reader meta rows");
    check(meta.first_us == kBase, "reader first ts");
    check(meta.last_us == kBase + 3000000, "reader last ts");
    reader.close();

    std::vector<pitlane::Quote> quotes;
    int64_t first_us = 0;
    int64_t last_us = 0;
    check(trading_same::load_mbo_quotes(tape_path, 1, quotes, &first_us, &last_us), "load mbo quotes");
    check(quotes.size() == 3, "one quote per depth update");
    check(!quotes.empty() && quotes.front().bid_px == 1000004 && quotes.front().ask_px == 1000010, "first top");
    check(!quotes.empty() && quotes.back().bid_px == 1000005 && quotes.back().ask_px == 1000006, "last top");
    check(first_us == kBase + 1000000 && last_us == kBase + 3000000, "quote span");

    trading_same::FactorSpecIn spec{};
    spec.name = 1;
    spec.kind = static_cast<uint8_t>(pitlane::FactorKind::Momentum);
    spec.window = 2;
    spec.threshold_ppm = 1;
    spec.qty = 1;
    spec.cash = 1000000;
    trading_same::FactorRun run{};
    check(trading_same::run_factor_mbo_tape(tape_path, spec, run), "mbo same path run");
    check(run.ok, "mbo same path ok");
    check(run.orders >= 1, "mbo same path orders");
    check(run.fills >= 1, "mbo same path fills");
    check(run.turnover > 0, "mbo same path turnover");
    check(run.first_us == kBase, "mbo same path first ts");

    // The console backtest job takes the same file through its request ring.
    trading_jobs::JobWorker worker;
    check(worker.start(), "job worker start");
    trading_jobs::JobReq req{};
    req.kind = 2;
    std::snprintf(req.tape, sizeof req.tape, "%s", tape_path);
    req.name = 1;
    req.factor_kind = static_cast<uint8_t>(pitlane::FactorKind::Momentum);
    req.window = 2;
    req.threshold_ppm = 1;
    req.qty = 1;
    req.fee_ppm = 0;
    req.cash = 1000000;
    check(worker.submit(req), "job submit");
    trading_jobs::BacktestResult out{};
    const int64_t deadline = [] {
        timespec ts{};
        clock_gettime(CLOCK_REALTIME, &ts);
        return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
    }() + 5000000;
    for (;;) {
        const bool got = worker.backtest(out);
        if (got && out.id == req.id && (out.state == trading_jobs::kJobDone || out.state == trading_jobs::kJobFailed))
            break;
        timespec wait{0, 1000000};
        nanosleep(&wait, nullptr);
        timespec now{};
        clock_gettime(CLOCK_REALTIME, &now);
        const int64_t us = static_cast<int64_t>(now.tv_sec) * 1000000ll + now.tv_nsec / 1000;
        if (us > deadline)
            break;
    }
    worker.stop();
    check(out.id == req.id, "job result id");
    check(out.state == trading_jobs::kJobDone, "job state done");
    check(out.trades >= 1, "job trades");
    check(std::strstr(out.note, "mbo") != nullptr, "job note names the tape");

    ::unlink(tape_path);
    if (failures == 0) {
        std::printf("mbo tape path ok\n");
        return 0;
    }
    std::fprintf(stderr, "%d failure(s)\n", failures);
    return 1;
}
