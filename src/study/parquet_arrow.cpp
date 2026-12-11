// Apache Parquet backend for pitlane historical tapes.
//
// Kept in its own translation unit so the hot-path library remains free of
// exceptions, RTTI and Arrow headers. Only cold research/conversion code enters
// this file.

#include "pitlane/study/parquet.hpp"

#include <arrow/api.h>
#include <arrow/compute/api.h>
#include <arrow/io/file.h>
#include <arrow/table.h>
#include <parquet/arrow/reader.h>
#include <parquet/arrow/writer.h>
#include <parquet/file_reader.h>
#include <parquet/properties.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

namespace pitlane {
namespace {

using arrow::Array;
using arrow::ChunkedArray;
using arrow::Field;
using arrow::RecordBatch;
using arrow::RecordBatchReader;
using arrow::Schema;
using arrow::Table;

void set_err(char* err, int cap, const std::string& text) noexcept {
    if (err && cap > 0) {
        const std::size_t n = std::min<std::size_t>(text.size(), static_cast<std::size_t>(cap - 1));
        std::memcpy(err, text.data(), n);
        err[n] = 0;
    }
}

bool stat_size(const char* path, uint64_t& out) noexcept {
    struct stat st {};
    if (!path || ::stat(path, &st) != 0 || !S_ISREG(st.st_mode))
        return false;
    out = st.st_size > 0 ? static_cast<uint64_t>(st.st_size) : 0;
    return true;
}

std::string meta_get(const std::shared_ptr<const arrow::KeyValueMetadata>& md, const char* key) {
    if (!md)
        return {};
    for (int i = 0; i < md->size(); ++i) {
        if (md->key(i) == key)
            return md->value(i);
    }
    return {};
}

std::string file_meta_get(const Schema& schema, const parquet::FileMetaData* pq, const char* key) {
    std::string v = meta_get(schema.metadata(), key);
    if (!v.empty())
        return v;
    if (pq)
        return meta_get(pq->key_value_metadata(), key);
    return {};
}

std::vector<int> all_row_groups(const parquet::FileMetaData& pq) {
    std::vector<int> g;
    const int n = pq.num_row_groups();
    if (n > 0) {
        g.reserve(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i)
            g.push_back(i);
    }
    return g;
}

bool parse_u32(const std::string& s, uint32_t& out) {
    if (s.empty())
        return false;
    char* end = nullptr;
    const unsigned long long v = std::strtoull(s.c_str(), &end, 10);
    if (!end || *end || v > 0xffffffffull)
        return false;
    out = static_cast<uint32_t>(v);
    return true;
}

bool save_rename(const std::string& tmp, const char* path, char* err, int cap) noexcept {
    if (std::rename(tmp.c_str(), path) != 0) {
        std::remove(tmp.c_str());
        set_err(err, cap, std::string("cannot rename ") + tmp + " to " + path);
        return false;
    }
    return true;
}

// Arrow's WriteTable can only flush all rows at once from a Table. Records in
// a tape are columnar and large enough that this is the right cold-path shape.
bool write_table(const char* path, const std::shared_ptr<Table>& table, const std::vector<std::string>& keys,
                 const std::vector<std::string>& values, char* err, int cap) noexcept {
    if (!path || !path[0]) {
        set_err(err, cap, "empty parquet path");
        return false;
    }
    std::string tmp = std::string(path) + ".tmp";
    try {
        auto sink_res = arrow::io::FileOutputStream::Open(tmp, false);
        if (!sink_res.ok()) {
            set_err(err, cap, sink_res.status().ToString());
            return false;
        }
        auto sink = *sink_res;
        auto md = arrow::KeyValueMetadata::Make(keys, values);
        if (!md) {
            set_err(err, cap, "cannot build parquet metadata");
            (void)sink->Close();
            std::remove(tmp.c_str());
            return false;
        }
        auto out_schema = arrow::schema(table->schema()->fields(), md);
        auto out_table = Table::Make(out_schema, table->columns(), table->num_rows());
        parquet::WriterProperties::Builder pb;
        pb.compression(parquet::Compression::SNAPPY);
        pb.version(parquet::ParquetVersion::PARQUET_2_6);
        pb.data_pagesize(1 << 20);
        pb.write_batch_size(65536);
        pb.created_by("pitlane 1.0.0");
        auto props = pb.build();
        parquet::ArrowWriterProperties::Builder ab;
        ab.store_schema();
        auto aprops = ab.build();
        const auto st =
            parquet::arrow::WriteTable(*out_table, arrow::default_memory_pool(), sink, 65536, props, aprops);
        if (!st.ok()) {
            set_err(err, cap, st.ToString());
            (void)sink->Close();
            std::remove(tmp.c_str());
            return false;
        }
        const auto close = sink->Close();
        if (!close.ok()) {
            set_err(err, cap, close.ToString());
            std::remove(tmp.c_str());
            return false;
        }
        return save_rename(tmp, path, err, cap);
    } catch (const std::exception& ex) {
        set_err(err, cap, ex.what());
        std::remove(tmp.c_str());
        return false;
    } catch (...) {
        set_err(err, cap, "unknown parquet writer failure");
        std::remove(tmp.c_str());
        return false;
    }
}

bool open_reader(const char* path, std::unique_ptr<parquet::arrow::FileReader>& reader, char* err, int cap) noexcept {
    if (!is_parquet_file(path)) {
        set_err(err, cap, "not a parquet file");
        return false;
    }
    try {
        auto in_res = arrow::io::ReadableFile::Open(path);
        if (!in_res.ok()) {
            set_err(err, cap, in_res.status().ToString());
            return false;
        }
        auto st = parquet::arrow::OpenFile(*in_res, arrow::default_memory_pool(), &reader);
        if (!st.ok()) {
            set_err(err, cap, st.ToString());
            return false;
        }
        return true;
    } catch (const std::exception& ex) {
        set_err(err, cap, ex.what());
        return false;
    } catch (...) {
        set_err(err, cap, "unknown parquet reader failure");
        return false;
    }
}

bool get_schema(parquet::arrow::FileReader& reader, std::shared_ptr<Schema>& schema, char* err, int cap) noexcept {
    try {
        auto st = reader.GetSchema(&schema);
        if (!st.ok() || !schema) {
            set_err(err, cap, st.ok() ? "empty parquet schema" : st.ToString());
            return false;
        }
        return true;
    } catch (const std::exception& ex) {
        set_err(err, cap, ex.what());
        return false;
    } catch (...) {
        set_err(err, cap, "cannot read parquet schema");
        return false;
    }
}

int find_col(const Schema& schema, std::initializer_list<const char*> names) {
    for (const char* n : names) {
        const int i = schema.GetFieldIndex(n);
        if (i >= 0)
            return i;
    }
    return -1;
}

bool is_floating(const arrow::DataType& t) {
    return t.id() == arrow::Type::DOUBLE || t.id() == arrow::Type::FLOAT;
}

void values_i64(const Array& a, std::vector<int64_t>& out, int64_t dflt) {
    const int64_t n = a.length();
    out.resize(static_cast<std::size_t>(n), dflt);
    if (a.type_id() == arrow::Type::INT64) {
        const auto& x = static_cast<const arrow::Int64Array&>(a);
        for (int64_t i = 0; i < n; ++i) {
            if (!x.IsNull(i))
                out[static_cast<std::size_t>(i)] = x.Value(i);
        }
        return;
    }
    if (a.type_id() == arrow::Type::INT32) {
        const auto& x = static_cast<const arrow::Int32Array&>(a);
        for (int64_t i = 0; i < n; ++i) {
            if (!x.IsNull(i))
                out[static_cast<std::size_t>(i)] = x.Value(i);
        }
        return;
    }
    if (a.type_id() == arrow::Type::UINT32) {
        const auto& x = static_cast<const arrow::UInt32Array&>(a);
        for (int64_t i = 0; i < n; ++i) {
            if (!x.IsNull(i))
                out[static_cast<std::size_t>(i)] = x.Value(i);
        }
        return;
    }
    if (a.type_id() == arrow::Type::UINT64) {
        const auto& x = static_cast<const arrow::UInt64Array&>(a);
        for (int64_t i = 0; i < n; ++i) {
            if (!x.IsNull(i) && x.Value(i) <= static_cast<uint64_t>(INT64_MAX))
                out[static_cast<std::size_t>(i)] = static_cast<int64_t>(x.Value(i));
        }
        return;
    }
    if (a.type_id() == arrow::Type::UINT8) {
        const auto& x = static_cast<const arrow::UInt8Array&>(a);
        for (int64_t i = 0; i < n; ++i) {
            if (!x.IsNull(i))
                out[static_cast<std::size_t>(i)] = x.Value(i);
        }
        return;
    }
    if (a.type_id() == arrow::Type::INT16) {
        const auto& x = static_cast<const arrow::Int16Array&>(a);
        for (int64_t i = 0; i < n; ++i) {
            if (!x.IsNull(i))
                out[static_cast<std::size_t>(i)] = x.Value(i);
        }
        return;
    }
    if (a.type_id() == arrow::Type::INT8) {
        const auto& x = static_cast<const arrow::Int8Array&>(a);
        for (int64_t i = 0; i < n; ++i) {
            if (!x.IsNull(i))
                out[static_cast<std::size_t>(i)] = x.Value(i);
        }
        return;
    }
    if (is_floating(*a.type())) {
        const auto cast_res = arrow::compute::Cast(a, arrow::float64());
        if (cast_res.ok()) {
            const auto cast = std::static_pointer_cast<arrow::DoubleArray>(*cast_res);
            for (int64_t i = 0; i < n; ++i) {
                if (!cast->IsNull(i)) {
                    const double v = cast->Value(i);
                    if (std::isfinite(v))
                        out[static_cast<std::size_t>(i)] = static_cast<int64_t>(std::llround(v));
                }
            }
            return;
        }
    }
}

void values_f64(const Array& a, std::vector<double>& out, double dflt) {
    const int64_t n = a.length();
    out.resize(static_cast<std::size_t>(n), dflt);
    if (is_floating(*a.type())) {
        const auto cast_res = arrow::compute::Cast(a, arrow::float64());
        if (!cast_res.ok())
            return;
        const auto cast = std::static_pointer_cast<arrow::DoubleArray>(*cast_res);
        for (int64_t i = 0; i < n; ++i) {
            if (!cast->IsNull(i))
                out[static_cast<std::size_t>(i)] = cast->Value(i);
        }
        return;
    }
    std::vector<int64_t> iv;
    values_i64(a, iv, 0);
    for (int64_t i = 0; i < n; ++i)
        out[static_cast<std::size_t>(i)] = static_cast<double>(iv[static_cast<std::size_t>(i)]);
}

// Reads a named column into per-row values, using a schema column index.
bool column_i64(const RecordBatch& b, int col, std::vector<int64_t>& out, int64_t dflt = 0) {
    if (col < 0) {
        out.assign(static_cast<std::size_t>(b.num_rows()), dflt);
        return true;
    }
    values_i64(*b.column(col), out, dflt);
    return true;
}

bool column_px(const RecordBatch& b, int col, int64_t scale, std::vector<int64_t>& out) {
    if (col < 0) {
        out.assign(static_cast<std::size_t>(b.num_rows()), 0);
        return true;
    }
    const Array& a = *b.column(col);
    if (is_floating(*a.type())) {
        std::vector<double> dv;
        values_f64(a, dv, 0.0);
        out.resize(dv.size());
        for (std::size_t i = 0; i < dv.size(); ++i) {
            const double v = dv[i] * static_cast<double>(scale);
            out[i] = std::isfinite(v) ? static_cast<int64_t>(std::llround(v)) : 0;
        }
        return true;
    }
    values_i64(a, out, 0);
    return true;
}

void column_u32(const RecordBatch& b, int col, std::vector<uint32_t>& out, uint32_t dflt = 0) {
    std::vector<int64_t> iv;
    column_i64(b, col, iv, static_cast<int64_t>(dflt));
    out.resize(iv.size(), dflt);
    for (std::size_t i = 0; i < iv.size(); ++i) {
        if (iv[i] < 0)
            out[i] = dflt;
        else if (iv[i] > 0xffffffffll)
            out[i] = 0xffffffffu;
        else
            out[i] = static_cast<uint32_t>(iv[i]);
    }
}

void column_u8(const RecordBatch& b, int col, std::vector<uint8_t>& out, uint8_t dflt = 0) {
    std::vector<int64_t> iv;
    column_i64(b, col, iv, static_cast<int64_t>(dflt));
    out.resize(iv.size(), dflt);
    for (std::size_t i = 0; i < iv.size(); ++i) {
        out[i] = (iv[i] < 0 || iv[i] > 255) ? dflt : static_cast<uint8_t>(iv[i]);
    }
}

void column_u64(const RecordBatch& b, int col, std::vector<uint64_t>& out, uint64_t dflt = 0) {
    std::vector<int64_t> iv;
    column_i64(b, col, iv, 0);
    out.resize(iv.size(), dflt);
    for (std::size_t i = 0; i < iv.size(); ++i) {
        out[i] = iv[i] < 0 ? dflt : static_cast<uint64_t>(iv[i]);
    }
}

struct QuoteCols {
    int exch{-1};
    int local{-1};
    int name{-1};
    int bid{-1};
    int ask{-1};
    int last{-1};
    int bid_qty{-1};
    int ask_qty{-1};
    int last_qty{-1};
    int phase{-1};
    bool has_exch{false};
};

QuoteCols quote_columns(const Schema& s) {
    QuoteCols c;
    c.exch = find_col(s, {"exch_us", "ts_event", "ts", "timestamp"});
    c.local = find_col(s, {"local_us", "ts_init", "ts_recv"});
    c.name = find_col(s, {"name", "instrument_id", "symbol_id"});
    c.bid = find_col(s, {"bid_px", "bid_px_x10000", "bid"});
    c.ask = find_col(s, {"ask_px", "ask_px_x10000", "ask"});
    c.last = find_col(s, {"last_px", "last_px_x10000", "last"});
    c.bid_qty = find_col(s, {"bid_qty", "bid_size", "bid_qty_x10000"});
    c.ask_qty = find_col(s, {"ask_qty", "ask_size", "ask_qty_x10000"});
    c.last_qty = find_col(s, {"last_qty", "size", "trade_size"});
    c.phase = find_col(s, {"phase", "market_phase", "session"});
    c.has_exch = c.exch >= 0;
    return c;
}

int64_t price_scale_of(const std::shared_ptr<const arrow::KeyValueMetadata>& md) {
    const std::string s = meta_get(md, "pitlane.price_scale");
    if (!s.empty()) {
        char* end = nullptr;
        const long long v = std::strtoll(s.c_str(), &end, 10);
        if (end && *end == 0 && v > 0)
            return static_cast<int64_t>(v);
    }
    return 10000;
}

// If a file declares or carries nanosecond timestamps (common in Arrow /
// Nautilus / Databento exports), convert values to microseconds. Microsecond
// pitlane files are around 1.7e15, nanosecond files around 1.7e18.
void normalize_time_unit(std::vector<int64_t>& v, const std::string& unit, bool force_ns) {
    bool ns = force_ns || unit == "ns" || unit == "nanosecond" || unit == "nanoseconds";
    if (!ns) {
        ns = true;
        int64_t max_abs = 0;
        for (int64_t x : v) {
            const int64_t a = x < 0 ? -x : x;
            if (a > max_abs)
                max_abs = a;
            if (max_abs > 100000000000000000ll)
                break;
        }
        if (max_abs <= 100000000000000000ll)
            ns = false;
    }
    if (!ns)
        return;
    for (int64_t& x : v)
        x /= 1000;
}

void parse_meta_common(const Schema& schema, const parquet::FileMetaData& pq, const char* path, ParquetMeta& m) {
    m = ParquetMeta{};
    const auto md = schema.metadata();
    const std::string kind = file_meta_get(schema, &pq, "pitlane.format");
    if (kind == "quote") {
        std::snprintf(m.kind, sizeof m.kind, "quote");
        m.schema_version = kParquetQuoteSchema;
    } else if (kind == "event") {
        std::snprintf(m.kind, sizeof m.kind, "event");
        m.schema_version = kParquetEventSchema;
    } else {
        const QuoteCols c = quote_columns(schema);
        std::snprintf(m.kind, sizeof m.kind, "%s", c.has_exch && c.bid >= 0 && c.ask >= 0 ? "quote" : "event");
        m.schema_version = std::strcmp(m.kind, "quote") == 0 ? 1u : kParquetEventSchema;
    }
    uint32_t v = 0;
    if (parse_u32(file_meta_get(schema, &pq, "pitlane.schema_version"), v))
        m.schema_version = v;
    const std::string inst = file_meta_get(schema, &pq, "pitlane.instrument");
    if (!inst.empty()) {
        std::snprintf(m.instrument, sizeof m.instrument, "%.*s", static_cast<int>(sizeof m.instrument - 1),
                      inst.c_str());
    }
    uint32_t sym = 0;
    if (parse_u32(file_meta_get(schema, &pq, "pitlane.symbol"), sym))
        m.symbol = sym;
    else if (!inst.empty()) {
        char* end = nullptr;
        const unsigned long long n = std::strtoull(inst.c_str(), &end, 10);
        if (end && *end == 0 && n <= 0xffffffffull)
            m.symbol = static_cast<uint32_t>(n);
    }
    m.rows = static_cast<uint64_t>(pq.num_rows() > 0 ? pq.num_rows() : 0);
    m.row_groups = static_cast<uint32_t>(pq.num_row_groups() > 0 ? pq.num_row_groups() : 0);
    uint64_t bytes = 0;
    if (stat_size(path, bytes))
        m.bytes = bytes;
    const std::string cb = pq.created_by();
    std::snprintf(m.created_by, sizeof m.created_by, "%.*s", static_cast<int>(sizeof m.created_by - 1), cb.c_str());
}

bool first_last_ts(parquet::arrow::FileReader& reader, const Schema& schema, const QuoteCols& cols, int64_t& first,
                   int64_t& last, char* err, int cap) {
    (void)err;
    (void)cap;
    first = 0;
    last = 0;
    if (cols.exch < 0)
        return true;
    const parquet::FileMetaData* pq = reader.parquet_reader()->metadata().get();
    const std::string unit = file_meta_get(schema, pq, "pitlane.time_unit");
    // Read the first and last row group's timestamp column only. Column
    // projection keeps this independent of the tape width and row count.
    std::vector<int> rg_first{0};
    std::shared_ptr<RecordBatchReader> rb;
    auto st = reader.GetRecordBatchReader(rg_first, {cols.exch}, &rb);
    if (!st.ok() || !rb)
        return true;
    for (;;) {
        std::shared_ptr<RecordBatch> b;
        if (!rb->ReadNext(&b).ok() || !b || b->num_rows() == 0)
            break;
        const int col = b->schema()->GetFieldIndex(schema.field(cols.exch)->name());
        if (col < 0)
            break;
        std::vector<int64_t> v;
        column_i64(*b, col, v, 0);
        normalize_time_unit(v, unit, false);
        if (!v.empty())
            first = v.front();
        break;
    }
    const int ng = reader.parquet_reader()->metadata()->num_row_groups();
    if (ng > 0) {
        std::vector<int> rg_last{ng - 1};
        std::shared_ptr<RecordBatchReader> rb2;
        auto st2 = reader.GetRecordBatchReader(rg_last, {cols.exch}, &rb2);
        if (st2.ok() && rb2) {
            int64_t tail = 0;
            for (;;) {
                std::shared_ptr<RecordBatch> b;
                if (!rb2->ReadNext(&b).ok() || !b || b->num_rows() == 0)
                    break;
                const int col = b->schema()->GetFieldIndex(schema.field(cols.exch)->name());
                if (col < 0)
                    break;
                std::vector<int64_t> v;
                column_i64(*b, col, v, 0);
                normalize_time_unit(v, unit, false);
                if (!v.empty())
                    tail = v.back();
            }
            last = tail;
        }
    }
    if (last == 0)
        last = first;
    return true;
}

bool fill_quote_meta(const char* path, ParquetMeta& m, char* err, int cap) noexcept {
    try {
        std::unique_ptr<parquet::arrow::FileReader> reader;
        if (!open_reader(path, reader, err, cap))
            return false;
        std::shared_ptr<Schema> schema;
        if (!get_schema(*reader, schema, err, cap))
            return false;
        const auto* pq = reader->parquet_reader()->metadata().get();
        if (!pq) {
            set_err(err, cap, "missing parquet metadata");
            return false;
        }
        parse_meta_common(*schema, *pq, path, m);
        const QuoteCols cols = quote_columns(*schema);
        int64_t first = 0, last = 0;
        (void)first_last_ts(*reader, *schema, cols, first, last, err, cap);
        m.first_us = first;
        m.last_us = last;
        if (m.symbol == 0 && cols.name >= 0 && m.rows > 0) {
            // Best-effort first name when footer metadata has no symbol.
            std::vector<int> rg{0};
            std::shared_ptr<RecordBatchReader> rb;
            if (reader->GetRecordBatchReader(rg, {cols.name}, &rb).ok() && rb) {
                std::shared_ptr<RecordBatch> b;
                if (rb->ReadNext(&b).ok() && b && b->num_rows() > 0) {
                    const int col = b->schema()->GetFieldIndex(schema->field(cols.name)->name());
                    std::vector<uint32_t> nv;
                    column_u32(*b, col >= 0 ? col : 0, nv, 0);
                    if (!nv.empty())
                        m.symbol = nv[0];
                }
            }
        }
        return true;
    } catch (const std::exception& ex) {
        set_err(err, cap, ex.what());
        return false;
    } catch (...) {
        set_err(err, cap, "unknown parquet metadata failure");
        return false;
    }
}

bool fill_event_meta(const char* path, ParquetMeta& m, char* err, int cap) noexcept {
    try {
        std::unique_ptr<parquet::arrow::FileReader> reader;
        if (!open_reader(path, reader, err, cap))
            return false;
        std::shared_ptr<Schema> schema;
        if (!get_schema(*reader, schema, err, cap))
            return false;
        const auto* pq = reader->parquet_reader()->metadata().get();
        if (!pq) {
            set_err(err, cap, "missing parquet metadata");
            return false;
        }
        parse_meta_common(*schema, *pq, path, m);
        // Event first/last exchange time comes from the same exch column.
        QuoteCols cols{};
        cols.exch = find_col(*schema, {"exch_us", "ts_event", "ts", "timestamp"});
        int64_t first = 0, last = 0;
        (void)first_last_ts(*reader, *schema, cols, first, last, err, cap);
        m.first_us = first;
        m.last_us = last;
        return true;
    } catch (const std::exception& ex) {
        set_err(err, cap, ex.what());
        return false;
    } catch (...) {
        set_err(err, cap, "unknown parquet metadata failure");
        return false;
    }
}

// Streams projected quote batches; `fn(batch, columns)` returns false to stop.
template <class Fn>
bool scan_quotes(const char* path, bool filter_name, uint32_t want_name, Fn&& fn, std::shared_ptr<Schema>* out_schema,
                 uint64_t* out_total, char* err, int cap) noexcept {
    try {
        std::unique_ptr<parquet::arrow::FileReader> reader;
        if (!open_reader(path, reader, err, cap))
            return false;
        std::shared_ptr<Schema> schema;
        if (!get_schema(*reader, schema, err, cap))
            return false;
        const QuoteCols cols = quote_columns(*schema);
        if (!cols.has_exch) {
            set_err(err, cap, "parquet quote tape has no exch_us/ts_event column");
            return false;
        }
        const auto* pq = reader->parquet_reader()->metadata().get();
        if (out_schema)
            *out_schema = schema;
        if (out_total)
            *out_total = pq ? static_cast<uint64_t>(pq->num_rows()) : 0;
        std::vector<int> projection;
        for (int c : {cols.exch, cols.local, cols.name, cols.bid, cols.ask, cols.last, cols.bid_qty, cols.ask_qty,
                      cols.last_qty, cols.phase}) {
            if (c >= 0 && std::find(projection.begin(), projection.end(), c) == projection.end())
                projection.push_back(c);
        }
        const std::vector<int> groups = all_row_groups(*pq);
        std::shared_ptr<RecordBatchReader> rb;
        auto st = reader->GetRecordBatchReader(groups, projection, &rb);
        if (!st.ok() || !rb) {
            set_err(err, cap, st.ok() ? "cannot open parquet batch reader" : st.ToString());
            return false;
        }
        const std::string unit = file_meta_get(*schema, pq, "pitlane.time_unit");
        const int64_t px_scale = price_scale_of(pq ? pq->key_value_metadata() : schema->metadata());
        for (;;) {
            std::shared_ptr<RecordBatch> b;
            auto nr = rb->ReadNext(&b);
            if (!nr.ok()) {
                set_err(err, cap, nr.ToString());
                return false;
            }
            if (!b)
                break;
            const int64_t n = b->num_rows();
            if (n <= 0)
                continue;
            auto col_of = [&](int schema_col) -> int {
                if (schema_col < 0)
                    return -1;
                return b->schema()->GetFieldIndex(schema->field(schema_col)->name());
            };
            std::vector<int64_t> ex, loc;
            column_i64(*b, col_of(cols.exch), ex, 0);
            column_i64(*b, col_of(cols.local), loc, 0);
            normalize_time_unit(ex, unit, false);
            if (cols.local >= 0)
                normalize_time_unit(loc, unit, false);
            else
                loc = ex;
            std::vector<uint32_t> names;
            column_u32(*b, col_of(cols.name), names, 0);
            std::vector<int64_t> bid, ask, last, bq, aq, lq;
            column_px(*b, col_of(cols.bid), px_scale, bid);
            column_px(*b, col_of(cols.ask), px_scale, ask);
            column_px(*b, col_of(cols.last), px_scale, last);
            column_i64(*b, col_of(cols.bid_qty), bq, 0);
            column_i64(*b, col_of(cols.ask_qty), aq, 0);
            column_i64(*b, col_of(cols.last_qty), lq, 0);
            std::vector<uint8_t> phase;
            column_u8(*b, col_of(cols.phase), phase, static_cast<uint8_t>(MarketPhase::Continuous));
            if (!fn(*b, *schema, cols, ex, loc, names, bid, ask, last, bq, aq, lq, phase, filter_name, want_name))
                break;
        }
        return true;
    } catch (const std::exception& ex) {
        set_err(err, cap, ex.what());
        return false;
    } catch (...) {
        set_err(err, cap, "unknown parquet read failure");
        return false;
    }
}

struct QuoteBatchView {
    const std::vector<int64_t>& ex;
    const std::vector<int64_t>& loc;
    const std::vector<uint32_t>& names;
    const std::vector<int64_t>& bid;
    const std::vector<int64_t>& ask;
    const std::vector<int64_t>& last;
    const std::vector<int64_t>& bq;
    const std::vector<int64_t>& aq;
    const std::vector<int64_t>& lq;
    const std::vector<uint8_t>& phase;
};

bool emit_quotes(const QuoteBatchView& v, std::vector<Quote>& out, ParquetStats& st, uint32_t want_name,
                 std::size_t max_rows, bool from_page) {
    const std::size_t n = v.ex.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (max_rows > 0 && out.size() >= max_rows)
            return false;
        if (want_name != 0 && v.names[i] != want_name) {
            if (!from_page)
                ++st.skipped;
            continue;
        }
        Quote q{};
        q.exch_us = v.ex[i];
        q.local_us = v.loc[i] > 0 ? v.loc[i] : v.ex[i];
        q.name = v.names[i];
        q.bid_px = v.bid[i];
        q.ask_px = v.ask[i];
        q.last_px = v.last[i];
        q.bid_qty = v.bq[i];
        q.ask_qty = v.aq[i];
        q.last_qty = v.lq[i];
        q.phase = v.phase[i];
        out.push_back(q);
    }
    return true;
}

struct EventCols {
    int exch{-1}, local{-1}, seq{-1}, id{-1}, px{-1}, qty{-1};
    int aux{-1}, aux2{-1}, aux3{-1}, aux4{-1};
    int name{-1}, kind{-1}, last{-1}, side{-1}, act{-1};
};

EventCols event_columns(const Schema& s) {
    EventCols c;
    c.exch = find_col(s, {"exch_us", "ts_event", "ts", "timestamp"});
    c.local = find_col(s, {"local_us", "ts_init", "ts_recv"});
    c.seq = find_col(s, {"seq", "sequence"});
    c.id = find_col(s, {"id", "order_id"});
    c.px = find_col(s, {"px", "price"});
    c.qty = find_col(s, {"qty", "quantity", "size"});
    c.aux = find_col(s, {"aux"});
    c.aux2 = find_col(s, {"aux2"});
    c.aux3 = find_col(s, {"aux3"});
    c.aux4 = find_col(s, {"aux4"});
    c.name = find_col(s, {"name", "instrument_id", "symbol_id"});
    c.kind = find_col(s, {"kind", "event_kind"});
    c.last = find_col(s, {"last", "is_last"});
    c.side = find_col(s, {"side"});
    c.act = find_col(s, {"act", "action"});
    return c;
}

bool emit_events(const RecordBatch& b, const EventCols&, const std::string& unit, int64_t px_scale,
                 std::vector<SameEvent>& out, ParquetStats& st, uint32_t want_name, std::size_t max_rows,
                 bool from_page) {
    const EventCols c = event_columns(*b.schema());
    std::vector<int64_t> ex, loc, px, qty, aux, aux2, aux3, aux4;
    std::vector<uint64_t> seq, id;
    std::vector<uint32_t> names;
    std::vector<uint8_t> kind, last, side, act;
    column_i64(b, c.exch, ex, 0);
    column_i64(b, c.local, loc, 0);
    normalize_time_unit(ex, unit, false);
    if (c.local >= 0)
        normalize_time_unit(loc, unit, false);
    else
        loc = ex;
    column_u64(b, c.seq, seq, 0);
    column_u64(b, c.id, id, 0);
    column_px(b, c.px, px_scale, px);
    column_i64(b, c.qty, qty, 0);
    column_i64(b, c.aux, aux, 0);
    column_i64(b, c.aux2, aux2, 0);
    column_i64(b, c.aux3, aux3, 0);
    column_i64(b, c.aux4, aux4, 0);
    column_u32(b, c.name, names, 0);
    column_u8(b, c.kind, kind, 0);
    column_u8(b, c.last, last, 0);
    column_u8(b, c.side, side, 0);
    column_u8(b, c.act, act, 0);
    const std::size_t n = ex.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (max_rows > 0 && out.size() >= max_rows)
            return false;
        if (want_name != 0 && names[i] != want_name) {
            if (!from_page)
                ++st.skipped;
            continue;
        }
        SameEvent e{};
        e.exch_us = ex[i];
        e.local_us = loc[i] > 0 ? loc[i] : ex[i];
        e.seq = seq[i];
        e.id = id[i];
        e.px = px[i];
        e.qty = qty[i];
        e.aux = aux[i];
        e.aux2 = aux2[i];
        e.aux3 = aux3[i];
        e.aux4 = aux4[i];
        e.name = names[i];
        e.kind = kind[i];
        e.last = last[i];
        e.side = side[i];
        e.act = act[i];
        out.push_back(e);
    }
    return true;
}

template <class Fn>
bool scan_events(const char* path, bool filter_name, uint32_t want_name, Fn&& fn, std::shared_ptr<Schema>* out_schema,
                 uint64_t* out_total, char* err, int cap) noexcept {
    (void)filter_name;
    (void)want_name;
    try {
        std::unique_ptr<parquet::arrow::FileReader> reader;
        if (!open_reader(path, reader, err, cap))
            return false;
        std::shared_ptr<Schema> schema;
        if (!get_schema(*reader, schema, err, cap))
            return false;
        const EventCols cols = event_columns(*schema);
        if (cols.exch < 0) {
            set_err(err, cap, "parquet event tape has no exch_us/ts_event column");
            return false;
        }
        const auto* pq = reader->parquet_reader()->metadata().get();
        if (out_schema)
            *out_schema = schema;
        if (out_total)
            *out_total = pq ? static_cast<uint64_t>(pq->num_rows()) : 0;
        const std::string unit = file_meta_get(*schema, pq, "pitlane.time_unit");
        const int64_t px_scale = price_scale_of(pq ? pq->key_value_metadata() : schema->metadata());
        const std::vector<int> groups = all_row_groups(*pq);
        std::vector<int> projection;
        for (int i = 0; i < schema->num_fields(); ++i)
            projection.push_back(i);
        std::shared_ptr<RecordBatchReader> rb;
        auto st = reader->GetRecordBatchReader(groups, projection, &rb);
        if (!st.ok() || !rb) {
            set_err(err, cap, st.ok() ? "cannot open parquet batch reader" : st.ToString());
            return false;
        }
        for (;;) {
            std::shared_ptr<RecordBatch> b;
            auto nr = rb->ReadNext(&b);
            if (!nr.ok()) {
                set_err(err, cap, nr.ToString());
                return false;
            }
            if (!b)
                break;
            if (b->num_rows() <= 0)
                continue;
            if (!fn(*b, *schema, cols, unit, px_scale))
                break;
        }
        return true;
    } catch (const std::exception& ex) {
        set_err(err, cap, ex.what());
        return false;
    } catch (...) {
        set_err(err, cap, "unknown parquet read failure");
        return false;
    }
}

bool build_quote_array_columns(const std::vector<Quote>& rows, std::vector<std::shared_ptr<Array>>& arrays) {
    const std::size_t n = rows.size();
    arrow::Int64Builder exch, local, bid, ask, last, bq, aq, lq;
    arrow::UInt32Builder name;
    arrow::UInt8Builder phase;
    if (!exch.Reserve(n).ok() || !local.Reserve(n).ok() || !name.Reserve(n).ok() || !bid.Reserve(n).ok() ||
        !ask.Reserve(n).ok() || !last.Reserve(n).ok() || !bq.Reserve(n).ok() || !aq.Reserve(n).ok() ||
        !lq.Reserve(n).ok() || !phase.Reserve(n).ok())
        return false;
    for (const Quote& q : rows) {
        if (!exch.Append(q.exch_us).ok() || !local.Append(q.local_us > 0 ? q.local_us : q.exch_us).ok() ||
            !name.Append(q.name).ok() || !bid.Append(q.bid_px).ok() || !ask.Append(q.ask_px).ok() ||
            !last.Append(q.last_px).ok() || !bq.Append(q.bid_qty).ok() || !aq.Append(q.ask_qty).ok() ||
            !lq.Append(q.last_qty).ok() || !phase.Append(q.phase).ok())
            return false;
    }
    std::shared_ptr<Array> a;
    auto fin = [&](arrow::ArrayBuilder& b, std::shared_ptr<Array>& dst) { return b.Finish(&dst).ok(); };
    if (!fin(exch, a))
        return false;
    arrays.push_back(a);
    if (!fin(local, a))
        return false;
    arrays.push_back(a);
    if (!fin(name, a))
        return false;
    arrays.push_back(a);
    if (!fin(bid, a))
        return false;
    arrays.push_back(a);
    if (!fin(ask, a))
        return false;
    arrays.push_back(a);
    if (!fin(last, a))
        return false;
    arrays.push_back(a);
    if (!fin(bq, a))
        return false;
    arrays.push_back(a);
    if (!fin(aq, a))
        return false;
    arrays.push_back(a);
    if (!fin(lq, a))
        return false;
    arrays.push_back(a);
    if (!fin(phase, a))
        return false;
    arrays.push_back(a);
    return true;
}

std::shared_ptr<Schema> quote_schema() {
    return arrow::schema({arrow::field("exch_us", arrow::int64()), arrow::field("local_us", arrow::int64()),
                          arrow::field("name", arrow::uint32()), arrow::field("bid_px", arrow::int64()),
                          arrow::field("ask_px", arrow::int64()), arrow::field("last_px", arrow::int64()),
                          arrow::field("bid_qty", arrow::int64()), arrow::field("ask_qty", arrow::int64()),
                          arrow::field("last_qty", arrow::int64()), arrow::field("phase", arrow::uint8())});
}

std::shared_ptr<Schema> event_schema() {
    return arrow::schema({arrow::field("exch_us", arrow::int64()), arrow::field("local_us", arrow::int64()),
                          arrow::field("seq", arrow::uint64()), arrow::field("id", arrow::uint64()),
                          arrow::field("px", arrow::int64()), arrow::field("qty", arrow::int64()),
                          arrow::field("aux", arrow::int64()), arrow::field("aux2", arrow::int64()),
                          arrow::field("aux3", arrow::int64()), arrow::field("aux4", arrow::int64()),
                          arrow::field("name", arrow::uint32()), arrow::field("kind", arrow::uint8()),
                          arrow::field("last", arrow::uint8()), arrow::field("side", arrow::uint8()),
                          arrow::field("act", arrow::uint8())});
}

} // namespace

bool parquet_available() noexcept {
    return true;
}

bool parquet_write_quotes(const char* path, const Quote* rows, std::size_t n, const char* instrument, char* err,
                          int err_cap) noexcept {
    if (!path || !path[0] || (!rows && n > 0)) {
        set_err(err, err_cap, "invalid parquet quote write request");
        return false;
    }
    try {
        std::vector<Quote> copy;
        if (rows && n)
            copy.assign(rows, rows + n);
        std::vector<std::shared_ptr<Array>> arrays;
        if (!build_quote_array_columns(copy, arrays)) {
            set_err(err, err_cap, "cannot build quote columns");
            return false;
        }
        auto schema = quote_schema();
        auto table = Table::Make(schema, arrays, static_cast<int64_t>(n));
        const std::string inst = instrument ? instrument : "";
        uint32_t symbol = n > 0 ? copy[0].name : 0;
        if (symbol == 0 && !inst.empty()) {
            char* end = nullptr;
            const unsigned long long v = std::strtoull(inst.c_str(), &end, 10);
            if (end && *end == 0 && v <= 0xffffffffull)
                symbol = static_cast<uint32_t>(v);
        }
        std::vector<std::string> keys{"pitlane.format",      "pitlane.schema_version", "pitlane.time_unit",
                                      "pitlane.price_scale", "pitlane.instrument",     "pitlane.symbol"};
        std::vector<std::string> vals{
            "quote", std::to_string(kParquetQuoteSchema), "us", "10000", inst, std::to_string(symbol)};
        return write_table(path, table, keys, vals, err, err_cap);
    } catch (const std::exception& ex) {
        set_err(err, err_cap, ex.what());
        return false;
    } catch (...) {
        set_err(err, err_cap, "unknown parquet quote write failure");
        return false;
    }
}

bool parquet_write_events(const char* path, const SameEvent* rows, std::size_t n, const char* instrument, char* err,
                          int err_cap) noexcept {
    if (!path || !path[0] || (!rows && n > 0)) {
        set_err(err, err_cap, "invalid parquet event write request");
        return false;
    }
    try {
        std::vector<SameEvent> copy;
        if (rows && n)
            copy.assign(rows, rows + n);
        arrow::Int64Builder ex, loc, px, qty, aux, aux2, aux3, aux4;
        arrow::UInt64Builder seq, id;
        arrow::UInt32Builder name;
        arrow::UInt8Builder kind, last, side, act;
        if (!ex.Reserve(n).ok() || !loc.Reserve(n).ok() || !px.Reserve(n).ok() || !qty.Reserve(n).ok() ||
            !aux.Reserve(n).ok() || !aux2.Reserve(n).ok() || !aux3.Reserve(n).ok() || !aux4.Reserve(n).ok() ||
            !seq.Reserve(n).ok() || !id.Reserve(n).ok() || !name.Reserve(n).ok() || !kind.Reserve(n).ok() ||
            !last.Reserve(n).ok() || !side.Reserve(n).ok() || !act.Reserve(n).ok()) {
            set_err(err, err_cap, "cannot reserve event columns");
            return false;
        }
        for (const SameEvent& e : copy) {
            if (!ex.Append(e.exch_us).ok() || !loc.Append(e.local_us > 0 ? e.local_us : e.exch_us).ok() ||
                !seq.Append(e.seq).ok() || !id.Append(e.id).ok() || !px.Append(e.px).ok() || !qty.Append(e.qty).ok() ||
                !aux.Append(e.aux).ok() || !aux2.Append(e.aux2).ok() || !aux3.Append(e.aux3).ok() ||
                !aux4.Append(e.aux4).ok() || !name.Append(e.name).ok() || !kind.Append(e.kind).ok() ||
                !last.Append(e.last).ok() || !side.Append(e.side).ok() || !act.Append(e.act).ok()) {
                set_err(err, err_cap, "cannot append event column");
                return false;
            }
        }
        std::vector<std::shared_ptr<Array>> arrays;
        auto add = [&](arrow::ArrayBuilder& b) {
            std::shared_ptr<Array> a;
            if (!b.Finish(&a).ok())
                return false;
            arrays.push_back(a);
            return true;
        };
        if (!add(ex) || !add(loc) || !add(seq) || !add(id) || !add(px) || !add(qty) || !add(aux) || !add(aux2) ||
            !add(aux3) || !add(aux4) || !add(name) || !add(kind) || !add(last) || !add(side) || !add(act)) {
            set_err(err, err_cap, "cannot finish event columns");
            return false;
        }
        auto schema = event_schema();
        auto table = Table::Make(schema, arrays, static_cast<int64_t>(n));
        const std::string inst = instrument ? instrument : "";
        uint32_t symbol = n > 0 ? copy[0].name : 0;
        if (symbol == 0 && !inst.empty()) {
            char* end = nullptr;
            const unsigned long long v = std::strtoull(inst.c_str(), &end, 10);
            if (end && *end == 0 && v <= 0xffffffffull)
                symbol = static_cast<uint32_t>(v);
        }
        std::vector<std::string> keys{"pitlane.format",      "pitlane.schema_version", "pitlane.time_unit",
                                      "pitlane.price_scale", "pitlane.instrument",     "pitlane.symbol"};
        std::vector<std::string> vals{
            "event", std::to_string(kParquetEventSchema), "us", "10000", inst, std::to_string(symbol)};
        return write_table(path, table, keys, vals, err, err_cap);
    } catch (const std::exception& ex) {
        set_err(err, err_cap, ex.what());
        return false;
    } catch (...) {
        set_err(err, err_cap, "unknown parquet event write failure");
        return false;
    }
}

bool parquet_read_quote_meta(const char* path, ParquetMeta& m, char* err, int err_cap) noexcept {
    return fill_quote_meta(path, m, err, err_cap);
}

bool parquet_read_event_meta(const char* path, ParquetMeta& m, char* err, int err_cap) noexcept {
    return fill_event_meta(path, m, err, err_cap);
}

bool parquet_load_quotes(const char* path, std::vector<Quote>& out, ParquetStats& st, uint32_t want_name,
                         std::size_t max_rows, char* err, int err_cap) noexcept {
    st = ParquetStats{};
    out.clear();
    bool ok = scan_quotes(
        path, want_name != 0, want_name,
        [&](const RecordBatch&, const Schema&, const QuoteCols&, const std::vector<int64_t>& ex,
            const std::vector<int64_t>& loc, const std::vector<uint32_t>& names, const std::vector<int64_t>& bid,
            const std::vector<int64_t>& ask, const std::vector<int64_t>& last, const std::vector<int64_t>& bq,
            const std::vector<int64_t>& aq, const std::vector<int64_t>& lq, const std::vector<uint8_t>& phase, bool,
            uint32_t) {
            QuoteBatchView v{ex, loc, names, bid, ask, last, bq, aq, lq, phase};
            return emit_quotes(v, out, st, want_name, max_rows, false);
        },
        nullptr, nullptr, err, err_cap);
    if (!ok) {
        out.clear();
        return false;
    }
    st.rows = out.size();
    if (!out.empty()) {
        st.first_us = out.front().exch_us;
        st.last_us = out.back().exch_us;
    }
    return true;
}

bool parquet_load_events(const char* path, std::vector<SameEvent>& out, ParquetStats& st, uint32_t want_name,
                         std::size_t max_rows, char* err, int err_cap) noexcept {
    st = ParquetStats{};
    out.clear();
    bool ok = scan_events(
        path, want_name != 0, want_name,
        [&](const RecordBatch& b, const Schema&, const EventCols& cols, const std::string& unit, int64_t px_scale) {
            return emit_events(b, cols, unit, px_scale, out, st, want_name, max_rows, false);
        },
        nullptr, nullptr, err, err_cap);
    if (!ok) {
        out.clear();
        return false;
    }
    st.rows = out.size();
    if (!out.empty()) {
        st.first_us = out.front().exch_us;
        st.last_us = out.back().exch_us;
    }
    return true;
}

bool parquet_read_quote_page(const char* path, int64_t since_us, int64_t until_us, uint64_t offset, uint32_t limit,
                             std::vector<Quote>& out, uint64_t& total, char* err, int err_cap) noexcept {
    out.clear();
    total = 0;
    if (limit == 0)
        limit = 1;
    uint64_t skipped_rows = 0;
    bool done = false;
    bool ok = scan_quotes(
        path, false, 0,
        [&](const RecordBatch&, const Schema&, const QuoteCols&, const std::vector<int64_t>& ex,
            const std::vector<int64_t>& loc, const std::vector<uint32_t>& names, const std::vector<int64_t>& bid,
            const std::vector<int64_t>& ask, const std::vector<int64_t>& last, const std::vector<int64_t>& bq,
            const std::vector<int64_t>& aq, const std::vector<int64_t>& lq, const std::vector<uint8_t>& phase, bool,
            uint32_t) {
            const std::size_t n = ex.size();
            for (std::size_t i = 0; i < n; ++i) {
                if (ex[i] < since_us || ex[i] > until_us)
                    continue;
                if (skipped_rows < offset) {
                    ++skipped_rows;
                    continue;
                }
                if (out.size() >= limit) {
                    done = true;
                    return false;
                }
                Quote q{};
                q.exch_us = ex[i];
                q.local_us = loc[i] > 0 ? loc[i] : ex[i];
                q.name = names[i];
                q.bid_px = bid[i];
                q.ask_px = ask[i];
                q.last_px = last[i];
                q.bid_qty = bq[i];
                q.ask_qty = aq[i];
                q.last_qty = lq[i];
                q.phase = phase[i];
                out.push_back(q);
            }
            return !done;
        },
        nullptr, &total, err, err_cap);
    return ok;
}

bool parquet_read_event_page(const char* path, int64_t since_us, int64_t until_us, uint64_t offset, uint32_t limit,
                             std::vector<SameEvent>& out, uint64_t& total, char* err, int err_cap) noexcept {
    out.clear();
    total = 0;
    if (limit == 0)
        limit = 1;
    uint64_t skipped_rows = 0;
    bool done = false;
    bool ok = scan_events(
        path, false, 0,
        [&](const RecordBatch& b, const Schema&, const EventCols& cols, const std::string& unit, int64_t px_scale) {
            std::vector<SameEvent> tmp;
            ParquetStats dummy{};
            // First read the batch, then apply time bounds and page paging.
            (void)emit_events(b, cols, unit, px_scale, tmp, dummy, 0, 0, true);
            for (const SameEvent& e : tmp) {
                if (e.exch_us < since_us || e.exch_us > until_us)
                    continue;
                if (skipped_rows < offset) {
                    ++skipped_rows;
                    continue;
                }
                if (out.size() >= limit) {
                    done = true;
                    return false;
                }
                out.push_back(e);
            }
            return !done;
        },
        nullptr, &total, err, err_cap);
    return ok;
}

} // namespace pitlane
