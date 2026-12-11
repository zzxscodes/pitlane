#pragma once

// Unified historical tape I/O for the console, research grid and backtests.
//
// Internal formats stay unchanged:
//   .plt block tape  - low-latency, column-projected local tape
//   .mbo event tape  - exact SameEvent stream for queue-aware replay
// Interchange formats are:
//   .parquet         - canonical historical schema (Arrow/Parquet backend)
//   .csv             - legacy v1/v2 quote tape, still accepted and exported
//
// Every loader returns cleaned quote rows through the same market-data rules;
// conversions preserve values and write via temporary-file rename.

#include "research.hpp"
#include "same_strat.hpp"

#include "collector/md_export.hpp"
#include "pitlane/study/block_tape.hpp"
#include "pitlane/study/mbo_tape.hpp"
#include "pitlane/study/parquet.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace trading_io {

inline constexpr uint32_t kMaxQuoteRows = 1u << 20;
inline constexpr uint32_t kBlockSampleRows = 65536;

inline bool ends_with(const char* s, const char* suffix) noexcept {
    if (!s || !suffix)
        return false;
    const std::size_t n = std::strlen(s);
    const std::size_t m = std::strlen(suffix);
    return n >= m && std::memcmp(s + n - m, suffix, m) == 0;
}

inline const char* format_of_path(const char* path) noexcept {
    if (ends_with(path, ".parquet"))
        return "parquet";
    if (ends_with(path, ".plt"))
        return "block";
    if (ends_with(path, ".mbo"))
        return "mbo";
    if (ends_with(path, ".csv"))
        return "csv";
    return "";
}

inline bool copy_file_atomic(const char* src, const char* dst) noexcept {
    std::FILE* in = std::fopen(src, "rb");
    if (!in)
        return false;
    std::FILE* out = std::fopen(dst, "wb");
    if (!out) {
        std::fclose(in);
        return false;
    }
    char buf[65536];
    bool ok = true;
    for (;;) {
        const std::size_t got = std::fread(buf, 1, sizeof buf, in);
        if (got && std::fwrite(buf, 1, got, out) != got) {
            ok = false;
            break;
        }
        if (got < sizeof buf) {
            if (std::ferror(in))
                ok = false;
            break;
        }
    }
    if (std::fflush(out) != 0)
        ok = false;
    (void)::fsync(::fileno(out));
    if (std::fclose(out) != 0)
        ok = false;
    std::fclose(in);
    return ok;
}

// Loads a quote tape with format auto-detection. `source_kind` receives
// "mbo", "block", "parquet" or "csv". MBO tapes are replayed into quotes,
// bounded like the existing console jobs; quote tapes keep up to kMaxQuoteRows.
inline bool load_quotes(const char* path, uint32_t want_name, std::vector<pitlane::Quote>& out,
                        trading_study::TapeStats& st, char* source_kind, std::size_t kind_cap) {
    out.clear();
    st = trading_study::TapeStats{};
    if (source_kind && kind_cap)
        source_kind[0] = 0;
    if (!path || !path[0])
        return false;
    auto set_kind = [&](const char* k) {
        if (source_kind && kind_cap)
            std::snprintf(source_kind, kind_cap, "%s", k);
    };
    if (pitlane::mbo_tape_detail::is_mbo_tape(path)) {
        int64_t first_us = 0, last_us = 0;
        if (!trading_same::load_mbo_quotes(path, want_name, out, &first_us, &last_us, 8192))
            return false;
        st.rows = static_cast<int>(out.size());
        st.first_us = first_us;
        st.last_us = last_us;
        set_kind("mbo");
        return !out.empty();
    }
    if (pitlane::is_parquet_file(path)) {
        if (!trading_study::tape_load_parquet(path, out, st, want_name))
            return false;
        set_kind("parquet");
        return !out.empty();
    }
    if (pitlane::tape_detail::is_block_tape(path)) {
        pitlane::BlockTapeReader r;
        pitlane::TapeMeta m{};
        if (!r.open(path) || !r.meta(m) || m.rows == 0)
            return false;
        const uint32_t name = want_name != 0 ? want_name : m.symbol;
        if (m.rows <= kMaxQuoteRows) {
            out.resize(static_cast<std::size_t>(m.rows));
            uint32_t n = 0;
            if (!r.load_quotes(0, out.data(), static_cast<uint32_t>(out.size()), n) || n == 0) {
                out.clear();
                return false;
            }
            out.resize(n);
        } else {
            const uint64_t stride = (m.rows + kBlockSampleRows - 1) / kBlockSampleRows;
            const uint64_t want = (m.rows + stride - 1) / stride;
            out.reserve(static_cast<std::size_t>(want));
            pitlane::TapeTick buf[1024];
            uint64_t src = 0, next = 0;
            bool first = true;
            while (out.size() < want) {
                uint32_t got = 0;
                if (!r.rows(0, INT64_MIN, INT64_MAX, static_cast<uint32_t>(src), 1024, pitlane::kTapeColAll, buf, 1024,
                            got) ||
                    got == 0)
                    break;
                for (uint32_t i = 0; i < got && out.size() < want; ++i) {
                    if (src + i != next)
                        continue;
                    pitlane::Quote q{};
                    q.name = name;
                    q.phase = static_cast<uint8_t>(pitlane::MarketPhase::Continuous);
                    q.exch_us = buf[i].exch_us;
                    q.local_us = buf[i].local_us > 0 ? buf[i].local_us : buf[i].exch_us;
                    q.bid_px = buf[i].bid_px;
                    q.ask_px = buf[i].ask_px;
                    q.last_px = buf[i].last_px;
                    q.bid_qty = buf[i].bid_qty;
                    q.ask_qty = buf[i].ask_qty;
                    q.last_qty = buf[i].last_qty;
                    if (first) {
                        st.first_us = q.exch_us;
                        first = false;
                    }
                    st.last_us = q.exch_us;
                    out.push_back(q);
                    next += stride;
                }
                src += got;
            }
            if (out.empty())
                return false;
        }
        if (out.empty())
            return false;
        st.rows = static_cast<int>(out.size());
        if (st.first_us == 0)
            st.first_us = out.front().exch_us;
        if (st.last_us == 0)
            st.last_us = out.back().exch_us;
        set_kind("block");
        return true;
    }
    if (!trading_study::tape_load_csv(path, out, st, want_name))
        return false;
    set_kind("csv");
    return true;
}

inline bool write_quotes_csv(const char* dst, const std::vector<pitlane::Quote>& rows, uint32_t name_filter,
                             uint64_t& written) {
    std::string tmp = std::string(dst) + ".tmp";
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f)
        return false;
    std::fprintf(f, "# pitlane tape v2 exch_us,name,bid_px,ask_px,last_px,bid_qty,ask_qty,last_qty,phase\n");
    written = 0;
    uint32_t only = name_filter;
    for (const pitlane::Quote& q : rows) {
        if (only == 0)
            only = q.name;
        if (q.name != only)
            continue;
        std::fprintf(f, "%lld,%u,%lld,%lld,%lld,%lld,%lld,%lld,%u\n", static_cast<long long>(q.exch_us), q.name,
                     static_cast<long long>(q.bid_px), static_cast<long long>(q.ask_px),
                     static_cast<long long>(q.last_px), static_cast<long long>(q.bid_qty),
                     static_cast<long long>(q.ask_qty), static_cast<long long>(q.last_qty),
                     static_cast<unsigned>(q.phase));
        ++written;
    }
    const bool flushed = std::fflush(f) == 0;
    (void)::fsync(::fileno(f));
    const bool closed = std::fclose(f) == 0;
    if (!flushed || !closed || written == 0 || std::rename(tmp.c_str(), dst) != 0) {
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

inline bool write_quotes_block(const char* dst, const std::vector<pitlane::Quote>& rows, uint32_t name_filter,
                               uint64_t& written) {
    uint32_t only = name_filter;
    for (const pitlane::Quote& q : rows) {
        if (only == 0)
            only = q.name;
        if (q.name == only)
            break;
    }
    if (only == 0)
        return false;
    std::string tmp = std::string(dst) + ".tmp";
    pitlane::BlockTapeWriter w;
    if (!w.open(tmp.c_str(), only))
        return false;
    std::vector<pitlane::TapeTick> ticks;
    ticks.reserve(rows.size());
    written = 0;
    for (const pitlane::Quote& q : rows) {
        if (q.name != only)
            continue;
        pitlane::TapeTick t{};
        t.exch_us = q.exch_us;
        t.local_us = q.local_us;
        t.bid_px = q.bid_px;
        t.ask_px = q.ask_px;
        t.last_px = q.last_px;
        t.bid_qty = q.bid_qty;
        t.ask_qty = q.ask_qty;
        t.last_qty = q.last_qty;
        ticks.push_back(t);
    }
    if (ticks.empty()) {
        w.close();
        std::remove(tmp.c_str());
        return false;
    }
    if (!w.append(ticks.data(), static_cast<int>(ticks.size())) || !w.commit()) {
        w.close();
        std::remove(tmp.c_str());
        return false;
    }
    written = ticks.size();
    w.close();
    if (std::rename(tmp.c_str(), dst) != 0) {
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

inline bool write_events_block(const char* dst, const std::vector<pitlane::SameEvent>& rows, uint64_t& written) {
    std::string tmp = std::string(dst) + ".tmp";
    pitlane::MboTapeWriter w;
    if (!w.open(tmp.c_str()))
        return false;
    if (!rows.empty() && !w.append(rows.data(), static_cast<int>(rows.size()))) {
        w.close();
        std::remove(tmp.c_str());
        return false;
    }
    if (rows.empty() || !w.commit()) {
        w.close();
        std::remove(tmp.c_str());
        return false;
    }
    written = rows.size();
    w.close();
    if (std::rename(tmp.c_str(), dst) != 0) {
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

inline std::string instrument_of(const char* path, uint32_t name) {
    if (pitlane::is_parquet_file(path)) {
        pitlane::ParquetMeta m{};
        char err[128]{};
        if (pitlane::parquet_read_quote_meta(path, m, err, sizeof err) && m.instrument[0])
            return std::string(m.instrument);
        if (pitlane::parquet_read_event_meta(path, m, err, sizeof err) && m.instrument[0])
            return std::string(m.instrument);
    }
    if (pitlane::tape_detail::is_block_tape(path)) {
        pitlane::BlockTapeReader r;
        pitlane::TapeMeta m{};
        if (r.open(path) && r.meta(m) && m.symbol != 0)
            return std::to_string(m.symbol);
    }
    return name != 0 ? std::to_string(name) : std::string("1");
}

struct ConvertResult {
    uint64_t rows{0};
    char src_kind[16]{0};
    char dst_kind[16]{0};
};

// Converts historical market data between internal/CSV/Parquet formats.
// Inputs are detected by magic (not only by extension); output format follows
// the destination extension: .parquet, .csv, .plt (quotes) or .mbo (events).
inline bool convert_file(const char* src, const char* dst, uint32_t name_filter, ConvertResult& res, char* err,
                         int err_cap) noexcept {
    res = ConvertResult{};
    auto fail = [&](const char* msg) {
        if (err && err_cap > 0)
            std::snprintf(err, static_cast<std::size_t>(err_cap), "%s", msg);
        return false;
    };
    if (!src || !src[0] || !dst || !dst[0])
        return fail("source and destination are required");
    if (std::strcmp(src, dst) == 0)
        return fail("source and destination must differ");
    const char* dst_fmt = format_of_path(dst);
    if (!dst_fmt[0])
        return fail("destination extension must be .parquet, .csv, .plt or .mbo");
    auto save_pq = [&](const std::vector<pitlane::Quote>& rows, const std::string& inst) {
        char pe[256]{};
        if (!pitlane::parquet_write_quotes(dst, rows.data(), rows.size(), inst.c_str(), pe, sizeof pe)) {
            if (err && err_cap > 0)
                std::snprintf(err, static_cast<std::size_t>(err_cap), "%s", pe);
            return false;
        }
        res.rows = rows.size();
        std::snprintf(res.dst_kind, sizeof res.dst_kind, "parquet");
        return true;
    };
    auto output_quotes = [&](const std::vector<pitlane::Quote>& rows, const std::string& inst) {
        (void)name_filter;
        if (std::strcmp(dst_fmt, "parquet") == 0) {
            if (name_filter != 0) {
                std::vector<pitlane::Quote> f;
                f.reserve(rows.size());
                for (const auto& q : rows)
                    if (q.name == name_filter)
                        f.push_back(q);
                return save_pq(f, inst);
            }
            return save_pq(rows, inst);
        }
        if (std::strcmp(dst_fmt, "csv") == 0) {
            uint64_t w = 0;
            if (!write_quotes_csv(dst, rows, name_filter, w))
                return fail("cannot write CSV tape");
            res.rows = w;
            std::snprintf(res.dst_kind, sizeof res.dst_kind, "csv");
            return true;
        }
        if (std::strcmp(dst_fmt, "block") == 0) {
            uint64_t w = 0;
            if (!write_quotes_block(dst, rows, name_filter, w))
                return fail("cannot write block tape");
            res.rows = w;
            std::snprintf(res.dst_kind, sizeof res.dst_kind, "block");
            return true;
        }
        return fail("quote tape can only be written as .parquet, .csv or .plt");
    };

    // .plmd collector directory/file: reuse the streaming exporter.
    struct stat sst {};
    const bool is_plmd = ends_with(src, ".plmd") || (::stat(src, &sst) == 0 && S_ISDIR(sst.st_mode));
    if (is_plmd) {
        pitlane::MdExportStats est{};
        char e[192]{};
        const int fmt = std::strcmp(dst_fmt, "parquet") == 0 ? 2 : 1;
        if (!pitlane::md_export_format(src, dst, fmt, est, e, sizeof e))
            return fail(e[0] ? e : "md export failed");
        res.rows = static_cast<uint64_t>(est.rows);
        std::snprintf(res.src_kind, sizeof res.src_kind, "plmd");
        std::snprintf(res.dst_kind, sizeof res.dst_kind, "%s", dst_fmt);
        return true;
    }

    if (pitlane::mbo_tape_detail::is_mbo_tape(src)) {
        std::snprintf(res.src_kind, sizeof res.src_kind, "mbo");
        pitlane::MboTapeReader r;
        pitlane::MboTapeMeta m{};
        if (!r.open(src) || !r.meta(m) || m.rows == 0)
            return fail("cannot read MBO tape");
        if (m.rows > (1ull << 26))
            return fail("MBO tape too large for single-file conversion");
        std::vector<pitlane::SameEvent> ev(static_cast<std::size_t>(m.rows));
        uint32_t n = 0;
        if (!r.load(0, ev.data(), static_cast<uint32_t>(ev.size()), n) || n == 0)
            return fail("cannot load MBO tape");
        ev.resize(n);
        if (std::strcmp(dst_fmt, "mbo") == 0) {
            if (!write_events_block(dst, ev, res.rows))
                return fail("cannot write MBO tape");
            std::snprintf(res.dst_kind, sizeof res.dst_kind, "mbo");
            return true;
        }
        if (std::strcmp(dst_fmt, "parquet") == 0) {
            const std::string inst = name_filter ? std::to_string(name_filter) : instrument_of(src, ev[0].name);
            char pe[256]{};
            if (!pitlane::parquet_write_events(dst, ev.data(), ev.size(), inst.c_str(), pe, sizeof pe))
                return fail(pe[0] ? pe : "cannot write Parquet event tape");
            res.rows = ev.size();
            std::snprintf(res.dst_kind, sizeof res.dst_kind, "parquet");
            return true;
        }
        return fail("MBO tape conversion supports .parquet or .mbo destinations");
    }

    if (pitlane::is_parquet_file(src)) {
        pitlane::ParquetMeta pm{};
        char me[128]{};
        if (!pitlane::parquet_read_quote_meta(src, pm, me, sizeof me))
            return fail(me[0] ? me : "cannot read metadata");
        const bool event = std::strcmp(pm.kind, "event") == 0;
        if (event) {
            std::snprintf(res.src_kind, sizeof res.src_kind, "parquet-event");
            std::vector<pitlane::SameEvent> ev;
            pitlane::ParquetStats ps{};
            char pe[256]{};
            if (!pitlane::parquet_load_events(src, ev, ps, name_filter, 0, pe, sizeof pe))
                return fail(pe[0] ? pe : "cannot load Parquet event tape");
            if (std::strcmp(dst_fmt, "mbo") == 0) {
                if (!write_events_block(dst, ev, res.rows))
                    return fail("cannot write MBO tape");
                std::snprintf(res.dst_kind, sizeof res.dst_kind, "mbo");
                return true;
            }
            if (std::strcmp(dst_fmt, "parquet") == 0) {
                const std::string inst =
                    pm.instrument[0] ? std::string(pm.instrument) : (name_filter ? std::to_string(name_filter) : "1");
                if (!pitlane::parquet_write_events(dst, ev.data(), ev.size(), inst.c_str(), pe, sizeof pe))
                    return fail(pe[0] ? pe : "cannot write Parquet event tape");
                res.rows = ev.size();
                std::snprintf(res.dst_kind, sizeof res.dst_kind, "parquet");
                return true;
            }
            return fail("event tape can only be written as .parquet or .mbo");
        }
        std::snprintf(res.src_kind, sizeof res.src_kind, "parquet");
        std::vector<pitlane::Quote> rows;
        pitlane::ParquetStats ps{};
        char pe[256]{};
        if (!pitlane::parquet_load_quotes(src, rows, ps, 0, 0, pe, sizeof pe))
            return fail(pe[0] ? pe : "cannot load Parquet quote tape");
        const uint32_t name = name_filter ? name_filter : (rows.empty() ? 0 : rows[0].name);
        const std::string inst = pm.instrument[0] ? std::string(pm.instrument) : instrument_of(src, name);
        return output_quotes(rows, inst);
    }

    if (pitlane::tape_detail::is_block_tape(src)) {
        std::snprintf(res.src_kind, sizeof res.src_kind, "block");
        std::vector<pitlane::Quote> rows;
        trading_study::TapeStats ts{};
        char kind[16]{};
        if (!load_quotes(src, name_filter, rows, ts, kind, sizeof kind))
            return fail("cannot load block tape");
        const uint32_t name = name_filter ? name_filter : (rows.empty() ? 0 : rows[0].name);
        return output_quotes(rows, instrument_of(src, name));
    }

    std::snprintf(res.src_kind, sizeof res.src_kind, "csv");
    std::vector<pitlane::Quote> rows;
    trading_study::TapeStats ts{};
    if (!trading_study::tape_load_csv(src, rows, ts, name_filter))
        return fail("cannot load CSV tape (or unrecognised file format)");
    const uint32_t name = name_filter ? name_filter : (rows.empty() ? 0 : rows[0].name);
    const std::string inst = name_filter ? std::to_string(name_filter) : instrument_of(src, name);
    return output_quotes(rows, inst);
}

} // namespace trading_io
