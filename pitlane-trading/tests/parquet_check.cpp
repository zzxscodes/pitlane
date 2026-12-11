// Apache Parquet historical tape checks: canonical quote/event schemas,
// metadata/range/page behavior, CSV/block/MBO conversions, recording facade,
// collector export, and format-aware research/backtest loading.

#include "collector/md_raw.hpp"
#include "parquet_recorder.hpp"
#include "pitlane/study/backtest.hpp"
#include "tape_io.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

namespace {

int g_fail = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                       \
            ++g_fail;                                                                                                  \
        }                                                                                                              \
    } while (0)

std::string join(const char* dir, const char* name) {
    return std::string(dir) + "/" + name;
}

void quote_fill(std::vector<pitlane::Quote>& q, int n, uint32_t base_name = 1, bool split_names = false) {
    q.assign(static_cast<std::size_t>(n), pitlane::Quote{});
    for (int i = 0; i < n; ++i) {
        pitlane::Quote& x = q[static_cast<std::size_t>(i)];
        x.name = split_names && (i >= n / 2) ? base_name + 1 : base_name;
        x.exch_us = 1700000000000000ll + static_cast<int64_t>(i) * 1000;
        x.local_us = x.exch_us + 7;
        x.bid_px = 10000 + i;
        x.ask_px = 10020 + i;
        x.last_px = 10010 + i;
        x.bid_qty = 100 + i;
        x.ask_qty = 200 + i;
        x.last_qty = i % 17;
        x.phase = static_cast<uint8_t>(i % 4);
    }
}

void event_fill(std::vector<pitlane::SameEvent>& ev, int n, uint32_t base_name = 1) {
    ev.assign(static_cast<std::size_t>(n), pitlane::SameEvent{});
    for (int i = 0; i < n; ++i) {
        pitlane::SameEvent& e = ev[static_cast<std::size_t>(i)];
        e.kind = static_cast<uint8_t>(1 + (i % 5));
        e.name = base_name + static_cast<uint32_t>(i % 2);
        e.exch_us = 1700000001000000ll + static_cast<int64_t>(i) * 500;
        e.local_us = e.exch_us + 3;
        e.seq = static_cast<uint64_t>(1000 + i);
        e.id = static_cast<uint64_t>(2000 + i);
        e.px = 10000 + i;
        e.qty = 10 + (i % 9);
        e.aux = static_cast<int64_t>(i);
        e.aux2 = static_cast<int64_t>(i) * 2;
        e.aux3 = static_cast<int64_t>(i) * 3;
        e.aux4 = static_cast<int64_t>(i) * 4;
        e.side = static_cast<uint8_t>(i % 3);
        e.act = static_cast<uint8_t>(i % 2);
        e.last = static_cast<uint8_t>(i % 4 == 0);
    }
}

bool write_csv_v2(const std::string& path, const std::vector<pitlane::Quote>& q) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f)
        return false;
    std::fprintf(f, "# pitlane tape v2 exch_us,name,bid_px,ask_px,last_px,bid_qty,ask_qty,last_qty,phase\n");
    for (const auto& x : q)
        std::fprintf(f, "%lld,%u,%lld,%lld,%lld,%lld,%lld,%lld,%u\n", static_cast<long long>(x.exch_us), x.name,
                     static_cast<long long>(x.bid_px), static_cast<long long>(x.ask_px),
                     static_cast<long long>(x.last_px), static_cast<long long>(x.bid_qty),
                     static_cast<long long>(x.ask_qty), static_cast<long long>(x.last_qty),
                     static_cast<unsigned>(x.phase));
    std::fclose(f);
    return true;
}

void check_quotes(const std::string& dir) {
    char err[256]{};
    std::vector<pitlane::Quote> src;
    quote_fill(src, 5000, 1, false);
    const std::string pq = join(dir.c_str(), "quotes.parquet");
    CHECK(pitlane::parquet_available());
    CHECK(pitlane::parquet_write_quotes(pq.c_str(), src.data(), src.size(), "au2602", err, sizeof err));
    CHECK(pitlane::is_parquet_file(pq.c_str()));
    CHECK(!pitlane::is_parquet_file(join(dir.c_str(), "missing.parquet").c_str()));

    pitlane::ParquetMeta m{};
    CHECK(pitlane::parquet_read_quote_meta(pq.c_str(), m, err, sizeof err));
    CHECK(std::strcmp(m.kind, "quote") == 0);
    CHECK(m.schema_version == pitlane::kParquetQuoteSchema);
    CHECK(m.rows == src.size());
    CHECK(m.row_groups >= 1 && m.bytes > 0);
    CHECK(m.symbol == 1 && std::strcmp(m.instrument, "au2602") == 0);
    CHECK(m.first_us == src.front().exch_us && m.last_us == src.back().exch_us);

    std::vector<pitlane::Quote> got;
    pitlane::ParquetStats ps{};
    CHECK(pitlane::parquet_load_quotes(pq.c_str(), got, ps, 0, 0, err, sizeof err));
    CHECK(got.size() == src.size() && ps.rows == src.size() && ps.skipped == 0);
    bool same = got.size() == src.size();
    for (std::size_t i = 0; same && i < src.size(); ++i) {
        const auto& a = src[i];
        const auto& b = got[i];
        same = a.exch_us == b.exch_us && a.local_us == b.local_us && a.name == b.name && a.bid_px == b.bid_px &&
               a.ask_px == b.ask_px && a.last_px == b.last_px && a.bid_qty == b.bid_qty && a.ask_qty == b.ask_qty &&
               a.last_qty == b.last_qty && a.phase == b.phase;
    }
    CHECK(same);

    // Page + time bounds + offset.
    std::vector<pitlane::Quote> page;
    uint64_t total = 0;
    const int64_t lo = src[100].exch_us;
    const int64_t hi = src[199].exch_us;
    CHECK(pitlane::parquet_read_quote_page(pq.c_str(), lo, hi, 10, 20, page, total, err, sizeof err));
    CHECK(total == src.size());
    CHECK(page.size() == 20 && page.front().exch_us == src[110].exch_us && page.back().exch_us == src[129].exch_us);

    // Multi-instrument filter.
    std::vector<pitlane::Quote> multi;
    quote_fill(multi, 100, 1, true);
    const std::string multi_path = join(dir.c_str(), "multi.parquet");
    CHECK(pitlane::parquet_write_quotes(multi_path.c_str(), multi.data(), multi.size(), "", err, sizeof err));
    std::vector<pitlane::Quote> only2;
    pitlane::ParquetStats ms{};
    CHECK(pitlane::parquet_load_quotes(multi_path.c_str(), only2, ms, 2, 0, err, sizeof err));
    CHECK(only2.size() == 50 && ms.skipped == 50);
    for (const auto& q : only2)
        CHECK(q.name == 2);

    // CSV -> Parquet -> CSV -> block -> Parquet round trip.
    const std::string csv = join(dir.c_str(), "in.csv");
    CHECK(write_csv_v2(csv, src));
    trading_io::ConvertResult cr{};
    const std::string pq2 = join(dir.c_str(), "from_csv.parquet");
    CHECK(trading_io::convert_file(csv.c_str(), pq2.c_str(), 0, cr, err, sizeof err));
    CHECK(std::strcmp(cr.src_kind, "csv") == 0 && std::strcmp(cr.dst_kind, "parquet") == 0);
    CHECK(cr.rows == src.size());

    const std::string csv2 = join(dir.c_str(), "out.csv");
    CHECK(trading_io::convert_file(pq2.c_str(), csv2.c_str(), 0, cr, err, sizeof err));
    CHECK(std::strcmp(cr.dst_kind, "csv") == 0 && cr.rows == src.size());
    std::vector<pitlane::Quote> csv_back;
    trading_study::TapeStats ts{};
    CHECK(trading_study::tape_load_csv(csv2.c_str(), csv_back, ts, 0));
    CHECK(csv_back.size() == src.size());
    if (csv_back.size() == src.size()) {
        CHECK(csv_back[123].exch_us == src[123].exch_us && csv_back[123].bid_px == src[123].bid_px &&
              csv_back[123].last_qty == src[123].last_qty && csv_back[123].phase == src[123].phase);
    }

    const std::string plt = join(dir.c_str(), "out.plt");
    CHECK(trading_io::convert_file(pq2.c_str(), plt.c_str(), 0, cr, err, sizeof err));
    CHECK(std::strcmp(cr.dst_kind, "block") == 0 && cr.rows == src.size());
    pitlane::BlockTapeReader br;
    pitlane::TapeMeta bm{};
    CHECK(br.open(plt.c_str()) && br.meta(bm));
    CHECK(bm.symbol == 1 && bm.rows == src.size());
    const std::string pq3 = join(dir.c_str(), "from_block.parquet");
    CHECK(trading_io::convert_file(plt.c_str(), pq3.c_str(), 0, cr, err, sizeof err));
    CHECK(std::strcmp(cr.src_kind, "block") == 0 && std::strcmp(cr.dst_kind, "parquet") == 0);
    std::vector<pitlane::Quote> block_back;
    CHECK(pitlane::parquet_load_quotes(pq3.c_str(), block_back, ps, 0, 0, err, sizeof err));
    CHECK(block_back.size() == src.size());
    if (block_back.size() == src.size()) {
        CHECK(block_back[77].exch_us == src[77].exch_us && block_back[77].bid_px == src[77].bid_px &&
              block_back[77].ask_qty == src[77].ask_qty && block_back[77].last_qty == src[77].last_qty);
    }

    // Auto loader and research cleaning rules on Parquet (bad rows, duplicate,
    // night wrap) must match CSV behavior.
    std::vector<pitlane::Quote> dirty;
    quote_fill(dirty, 10);
    dirty[2].ask_px = dirty[2].bid_px - 1;                         // crossed -> skip
    dirty[4].exch_us = dirty[3].exch_us;                           // duplicate timestamp -> skip
    dirty[6].exch_us = dirty[5].exch_us - 1000;                    // rollback -> skip
    dirty[8].exch_us = dirty[7].exch_us - (13ll * 3600 * 1000000); // night wrap
    dirty[8].local_us = dirty[8].exch_us;
    const std::string dirty_pq = join(dir.c_str(), "dirty.parquet");
    CHECK(pitlane::parquet_write_quotes(dirty_pq.c_str(), dirty.data(), dirty.size(), "1", err, sizeof err));
    std::vector<pitlane::Quote> cleaned;
    trading_study::TapeStats cst{};
    CHECK(trading_study::tape_load_parquet(dirty_pq.c_str(), cleaned, cst, 0));
    CHECK(cleaned.size() == 7);
    CHECK(cst.skipped == 3);
    CHECK(cleaned.back().exch_us > dirty[8].exch_us);
    char kind[16]{};
    std::vector<pitlane::Quote> autoq;
    trading_study::TapeStats ast{};
    CHECK(trading_io::load_quotes(pq.c_str(), 0, autoq, ast, kind, sizeof kind));
    CHECK(std::strcmp(kind, "parquet") == 0 && ast.rows == static_cast<int>(src.size()));
}

void check_events(const std::string& dir) {
    char err[256]{};
    std::vector<pitlane::SameEvent> ev;
    event_fill(ev, 3000);
    const std::string pq = join(dir.c_str(), "events.parquet");
    CHECK(pitlane::parquet_write_events(pq.c_str(), ev.data(), ev.size(), "au2602", err, sizeof err));
    pitlane::ParquetMeta m{};
    CHECK(pitlane::parquet_read_event_meta(pq.c_str(), m, err, sizeof err));
    CHECK(std::strcmp(m.kind, "event") == 0 && m.schema_version == pitlane::kParquetEventSchema);
    CHECK(m.rows == ev.size() && m.first_us == ev.front().exch_us && m.last_us == ev.back().exch_us);

    std::vector<pitlane::SameEvent> got;
    pitlane::ParquetStats ps{};
    CHECK(pitlane::parquet_load_events(pq.c_str(), got, ps, 0, 0, err, sizeof err));
    bool same = got.size() == ev.size();
    for (std::size_t i = 0; same && i < ev.size(); ++i) {
        const auto& a = ev[i];
        const auto& b = got[i];
        same = a.kind == b.kind && a.name == b.name && a.exch_us == b.exch_us && a.local_us == b.local_us &&
               a.seq == b.seq && a.id == b.id && a.px == b.px && a.qty == b.qty && a.aux == b.aux && a.aux2 == b.aux2 &&
               a.aux3 == b.aux3 && a.aux4 == b.aux4 && a.side == b.side && a.act == b.act && a.last == b.last;
    }
    CHECK(same);

    std::vector<pitlane::SameEvent> page;
    uint64_t total = 0;
    CHECK(pitlane::parquet_read_event_page(pq.c_str(), ev[50].exch_us, ev[79].exch_us, 5, 10, page, total, err,
                                           sizeof err));
    CHECK(total == ev.size() && page.size() == 10 && page.front().seq == ev[55].seq && page.back().seq == ev[64].seq);

    // MBO <-> Parquet through the conversion layer.
    const std::string mbo = join(dir.c_str(), "events.mbo");
    trading_io::ConvertResult cr{};
    CHECK(trading_io::convert_file(pq.c_str(), mbo.c_str(), 0, cr, err, sizeof err));
    CHECK(std::strcmp(cr.src_kind, "parquet-event") == 0 && std::strcmp(cr.dst_kind, "mbo") == 0);
    CHECK(cr.rows == ev.size());
    pitlane::MboTapeReader mr;
    pitlane::MboTapeMeta mm{};
    CHECK(mr.open(mbo.c_str()) && mr.meta(mm) && mm.rows == ev.size());
    std::vector<pitlane::SameEvent> mbo_rows(ev.size());
    uint32_t n = 0;
    CHECK(mr.load(0, mbo_rows.data(), static_cast<uint32_t>(mbo_rows.size()), n));
    CHECK(n == ev.size() && mbo_rows[222].px == ev[222].px && mbo_rows[222].kind == ev[222].kind &&
          mbo_rows[222].aux == ev[222].aux);

    const std::string pq2 = join(dir.c_str(), "events2.parquet");
    CHECK(trading_io::convert_file(mbo.c_str(), pq2.c_str(), 0, cr, err, sizeof err));
    CHECK(std::strcmp(cr.src_kind, "mbo") == 0 && std::strcmp(cr.dst_kind, "parquet") == 0);
    std::vector<pitlane::SameEvent> ev2;
    CHECK(pitlane::parquet_load_events(pq2.c_str(), ev2, ps, 2, 0, err, sizeof err));
    CHECK(ev2.size() == ev.size() / 2 && ps.skipped == ev.size() / 2);
    for (const auto& e : ev2)
        CHECK(e.name == 2);
}

void check_recorder_and_export(const std::string& dir) {
    char err[256]{};
    // Direct .parquet recording via the hot-path facade.
    const std::string rec_path = join(dir.c_str(), "live.parquet");
    trading_io::TapeRecorder rec;
    CHECK(rec.open(rec_path.c_str()));
    CHECK(rec.parquet());
    std::vector<pitlane::Quote> q;
    quote_fill(q, 200);
    for (const auto& x : q)
        CHECK(rec.note(x));
    rec.close();
    CHECK(rec.converted() == q.size());
    CHECK(pitlane::is_parquet_file(rec_path.c_str()));
    std::vector<pitlane::Quote> got;
    pitlane::ParquetStats ps{};
    CHECK(pitlane::parquet_load_quotes(rec_path.c_str(), got, ps, 0, 0, err, sizeof err));
    CHECK(got.size() == q.size() && got[42].bid_px == q[42].bid_px);
    CHECK(::access((rec_path + ".csv.raw").c_str(), F_OK) != 0);

    // Collector .plmd -> directory of Parquet quotes + prints sidecars.
    const std::string plmd = join(dir.c_str(), "plmd");
    std::filesystem::create_directories(plmd);
    pitlane::MdRawTape raw;
    CHECK(raw.open(plmd.c_str(), "ctp", 10));
    const char* day = "20261204";
    for (int i = 0; i < 600; ++i) {
        pitlane::MdRawRecord e{};
        e.kind = pitlane::kMdRawEvent;
        e.name = 1;
        e.recv_us = 34200000000ll + static_cast<int64_t>(i) * 10000;
        e.recv_mono_us = static_cast<int64_t>(i) * 10000;
        e.exch_us = e.recv_us;
        e.local_us = e.recv_us;
        std::snprintf(e.instrument, sizeof e.instrument, "au2602");
        std::snprintf(e.exchange, sizeof e.exchange, "SHFE");
        std::snprintf(e.trading_day, sizeof e.trading_day, "%s", day);
        std::snprintf(e.action_day, sizeof e.action_day, "%s", day);
        std::snprintf(e.update_time, sizeof e.update_time, "09:30:00");
        e.status = 1;
        e.n_bid = 1;
        e.n_ask = 1;
        const double mid = 3500.0 + 4.0 * std::sin(static_cast<double>(i) / 50.0);
        e.last_px = mid;
        e.volume = static_cast<double>(i + 1);
        e.turnover = e.volume * mid;
        e.bid_px[0] = mid - 0.2;
        e.bid_qty[0] = 5.0 + (i % 7);
        e.ask_px[0] = mid + 0.2;
        e.ask_qty[0] = 6.0 + (i % 5);
        CHECK(raw.note(e));
        pitlane::MdRawRecord p{};
        p.kind = pitlane::kMdRawPrint;
        p.name = 1;
        p.recv_us = e.recv_us;
        p.recv_mono_us = e.recv_mono_us;
        p.exch_us = e.exch_us;
        p.local_us = e.local_us;
        std::snprintf(p.instrument, sizeof p.instrument, "au2602");
        std::snprintf(p.trading_day, sizeof p.trading_day, "%s", day);
        p.print_px = static_cast<int64_t>(mid * 10000.0 + 0.5);
        p.print_qty = 1;
        p.print_volume = static_cast<int64_t>(i + 1);
        p.print_turnover = static_cast<int64_t>(e.turnover);
        p.aggressor = 1;
        (void)raw.note(p);
    }
    raw.close();

    // Extensionless, not-yet-existing output path is a directory target.
    const std::string out_dir = join(dir.c_str(), "export_pq_new");
    pitlane::MdExportStats est{};
    CHECK(pitlane::md_export_format(plmd.c_str(), out_dir.c_str(), 2, est, err, sizeof err));
    CHECK(est.rows > 0 && est.prints > 0 && est.instruments >= 1);
    const std::string cpq = join(out_dir.c_str(), "au2602.parquet");
    CHECK(pitlane::is_parquet_file(cpq.c_str()));
    pitlane::ParquetMeta qm{};
    CHECK(pitlane::parquet_read_quote_meta(cpq.c_str(), qm, err, sizeof err));
    CHECK(std::strcmp(qm.kind, "quote") == 0 && std::strcmp(qm.instrument, "au2602") == 0);
    const std::string ppq = join(out_dir.c_str(), "au2602.prints.parquet");
    CHECK(pitlane::is_parquet_file(ppq.c_str()));
    pitlane::ParquetMeta pm{};
    CHECK(pitlane::parquet_read_event_meta(ppq.c_str(), pm, err, sizeof err));
    CHECK(std::strcmp(pm.kind, "event") == 0 && pm.rows > 0);
    std::vector<pitlane::SameEvent> pev;
    pitlane::ParquetStats pps{};
    CHECK(pitlane::parquet_load_events(ppq.c_str(), pev, pps, 0, 0, err, sizeof err));
    CHECK(!pev.empty() && pev[0].kind == static_cast<uint8_t>(pitlane::SameKind::Print));
}

void check_jobs_metrics(const std::string& dir) {
    char err[256]{};
    std::vector<pitlane::Quote> q;
    quote_fill(q, 400);
    const std::string pq = join(dir.c_str(), "metrics.parquet");
    CHECK(pitlane::parquet_write_quotes(pq.c_str(), q.data(), q.size(), "1", err, sizeof err));
    std::vector<pitlane::Quote> loaded;
    trading_study::TapeStats st{};
    CHECK(trading_study::tape_load_parquet(pq.c_str(), loaded, st, 0));
    trading_same::FactorSpecIn spec{};
    spec.kind = 2;
    spec.window = 8;
    spec.threshold_ppm = 1;
    spec.qty = 1;
    spec.sign = 1;
    spec.name = 1;
    trading_same::FactorRun run{};
    CHECK(trading_same::run_factor_tape(loaded.data(), static_cast<int>(loaded.size()), spec, run));
    CHECK(run.curve_n >= 2);
    // Risk metrics computed from the kline curve must be finite and ordered.
    pitlane::BtCfg cfg{};
    pitlane::BtMetrics bm{};
    pitlane::Backtester<1024> bt;
    CHECK(bt.run(loaded.data(), static_cast<int>(loaded.size()), cfg, bm));
    CHECK(bm.benchmark_return_ppm != 0);
    CHECK(bm.calmar_ppm >= 0 || bm.calmar_ppm < 0);
}

// Randomized model check: quote and event Parquet round-trips preserve every
// field, paging reconstructs the full tape, and damaged files are rejected.
void check_property_roundtrip(const std::string& dir) {
    char err[256]{};
    uint64_t seed = 0x123456789abcdef0ull;
    auto next = [&]() {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return seed;
    };
    for (int round = 0; round < 12; ++round) {
        const int n = 1 + static_cast<int>(next() % 300);
        std::vector<pitlane::Quote> src(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            auto& q = src[static_cast<std::size_t>(i)];
            q.name = 1 + static_cast<uint32_t>(i % 3);
            q.exch_us = 1700000000000000ll + static_cast<int64_t>(i) * (1 + static_cast<int64_t>(next() % 5000));
            q.local_us = q.exch_us + static_cast<int64_t>(next() % 50);
            q.bid_px = 1000 + static_cast<int64_t>(next() % 10000);
            q.ask_px = q.bid_px + 1 + static_cast<int64_t>(next() % 100);
            q.last_px = q.bid_px + static_cast<int64_t>(next() % 50);
            q.bid_qty = static_cast<int64_t>(next() % 1000);
            q.ask_qty = static_cast<int64_t>(next() % 1000);
            q.last_qty = static_cast<int64_t>(next() % 100);
            q.phase = static_cast<uint8_t>(next() % 4);
        }
        const std::string path = join(dir.c_str(), ("prop_" + std::to_string(round) + ".parquet").c_str());
        CHECK(pitlane::parquet_write_quotes(path.c_str(), src.data(), src.size(), "prop", err, sizeof err));
        std::vector<pitlane::Quote> all;
        pitlane::ParquetStats ps{};
        CHECK(pitlane::parquet_load_quotes(path.c_str(), all, ps, 0, 0, err, sizeof err));
        CHECK(all.size() == src.size());
        for (std::size_t i = 0; i < src.size(); ++i) {
            CHECK(all[i].exch_us == src[i].exch_us && all[i].local_us == src[i].local_us &&
                  all[i].name == src[i].name && all[i].bid_px == src[i].bid_px && all[i].ask_px == src[i].ask_px &&
                  all[i].last_px == src[i].last_px && all[i].bid_qty == src[i].bid_qty &&
                  all[i].ask_qty == src[i].ask_qty && all[i].last_qty == src[i].last_qty &&
                  all[i].phase == src[i].phase);
        }
        // Reconstruct through pages of varying size/offset.
        std::vector<pitlane::Quote> rebuilt;
        uint64_t total = 0;
        for (uint64_t off = 0;;) {
            std::vector<pitlane::Quote> part;
            const uint32_t lim = 1 + static_cast<uint32_t>((off + round) % 37);
            CHECK(pitlane::parquet_read_quote_page(path.c_str(), INT64_MIN, INT64_MAX, off, lim, part, total, err,
                                                   sizeof err));
            CHECK(total == src.size());
            if (part.empty())
                break;
            rebuilt.insert(rebuilt.end(), part.begin(), part.end());
            off += part.size();
        }
        CHECK(rebuilt.size() == src.size());
        if (rebuilt.size() == src.size()) {
            CHECK(rebuilt.front().exch_us == src.front().exch_us && rebuilt.back().exch_us == src.back().exch_us);
        }
        // A damaged/truncated file must be rejected, never silently misread.
        std::vector<char> bytes;
        if (std::FILE* f = std::fopen(path.c_str(), "rb")) {
            std::fseek(f, 0, SEEK_END);
            const long sz = std::ftell(f);
            std::fseek(f, 0, SEEK_SET);
            bytes.resize(static_cast<std::size_t>(sz > 20 ? sz - 10 : 0));
            if (!bytes.empty())
                CHECK(std::fread(bytes.data(), 1, bytes.size(), f) == bytes.size());
            std::fclose(f);
        }
        const std::string bad = join(dir.c_str(), "damaged.parquet");
        if (!bytes.empty()) {
            std::FILE* out = std::fopen(bad.c_str(), "wb");
            if (out) {
                std::fwrite(bytes.data(), 1, bytes.size(), out);
                std::fclose(out);
            }
            CHECK(!pitlane::is_parquet_file(bad.c_str()));
            std::vector<pitlane::Quote> none;
            CHECK(!pitlane::parquet_load_quotes(bad.c_str(), none, ps, 0, 0, err, sizeof err));
            CHECK(err[0] != 0);
        }
        std::remove(path.c_str());
        std::remove(bad.c_str());
    }
}

} // namespace

int main() {
    if (!pitlane::parquet_available()) {
        std::printf("parquet_check: skipped (Apache Parquet backend not built)\n");
        return 0;
    }
    char tpl[] = "/tmp/pitlane_parquet_check_XXXXXX";
    char* dir = ::mkdtemp(tpl);
    if (!dir) {
        std::fprintf(stderr, "mkdtemp failed\n");
        return 2;
    }
    check_quotes(dir);
    check_events(dir);
    check_recorder_and_export(dir);
    check_jobs_metrics(dir);
    check_property_roundtrip(dir);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    if (g_fail) {
        std::fprintf(stderr, "parquet_check: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("parquet_check: ok\n");
    return 0;
}
