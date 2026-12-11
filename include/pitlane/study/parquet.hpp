#pragma once

// Apache Parquet historical market-data tape adapter.
//
// Historical data is stored in a small, documented, columnar schema so the
// same files can be read by pyarrow, DuckDB, Polars, Arrow DataFusion and the
// pitlane CLI/console. The C++ side uses the optional Apache Arrow C++ library;
// when it is not built in, parquet_available() is false and every operation
// returns a clear error without affecting the rest of the library.
//
// Supported logical tapes:
//   quote:  exch_us, local_us, name, bid_px, ask_px, last_px,
//           bid_qty, ask_qty, last_qty, phase
//   event:  exch_us, local_us, seq, id, px, qty, aux..aux4, name,
//           kind, last, side, act   (one SameEvent row)
//
// Prices are integer x10000 and timestamps are microseconds since the Unix
// epoch, matching pitlane::Quote and pitlane::SameEvent. Metadata keys
// (pitlane.format, pitlane.schema_version, pitlane.time_unit,
// pitlane.price_scale, pitlane.instrument, pitlane.symbol) travel with the
// footer so a tool can discover the units without guessing.

#include "pitlane/desk/types.hpp"
#include "pitlane/study/samepath.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pitlane {

inline constexpr uint32_t kParquetQuoteSchema = 2;
inline constexpr uint32_t kParquetEventSchema = 1;

struct ParquetMeta {
    char kind[16]{0}; // "quote" or "event"
    uint32_t schema_version{0};
    uint32_t row_groups{0};
    uint32_t symbol{0};
    uint64_t rows{0};
    uint64_t bytes{0};
    int64_t first_us{0};
    int64_t last_us{0};
    char instrument[32]{0};
    char created_by[48]{0};
};

struct ParquetStats {
    uint64_t rows{0};
    uint64_t skipped{0};
    int64_t first_us{0};
    int64_t last_us{0};
};

// True when this build links the Apache Arrow C++ Parquet backend.
bool parquet_available() noexcept;

// Sniffs the Parquet magic ("PAR1" at both ends) without loading a library.
bool is_parquet_file(const char* path) noexcept;

// Writes a quote tape. Rows are written in the supplied order; the caller owns
// cleaning/filtering. `path` is replaced atomically via `path.tmp` + rename.
bool parquet_write_quotes(const char* path, const Quote* rows, std::size_t n, const char* instrument, char* err,
                          int err_cap) noexcept;

// Writes a SameEvent tape (MBO, quotes, prints, snapshots and timers).
bool parquet_write_events(const char* path, const SameEvent* rows, std::size_t n, const char* instrument, char* err,
                          int err_cap) noexcept;

bool parquet_read_quote_meta(const char* path, ParquetMeta& m, char* err, int err_cap) noexcept;
bool parquet_read_event_meta(const char* path, ParquetMeta& m, char* err, int err_cap) noexcept;

// Raw loaders: preserve row values and order. `want_name` 0 keeps all names;
// `max_rows` 0 means no cap. Cleaning/validation for research lives in the
// trading loader so CSV and Parquet obey identical market-data rules.
bool parquet_load_quotes(const char* path, std::vector<Quote>& out, ParquetStats& st, uint32_t want_name,
                         std::size_t max_rows, char* err, int err_cap) noexcept;
bool parquet_load_events(const char* path, std::vector<SameEvent>& out, ParquetStats& st, uint32_t want_name,
                         std::size_t max_rows, char* err, int err_cap) noexcept;

// Bounded page for the console data tab. `since_us`/`until_us` are inclusive
// bounds on exch_us; pass INT64_MIN/INT64_MAX for no bound. `total` is the
// file row count before filtering, matching the block-tape API.
bool parquet_read_quote_page(const char* path, int64_t since_us, int64_t until_us, uint64_t offset, uint32_t limit,
                             std::vector<Quote>& out, uint64_t& total, char* err, int err_cap) noexcept;
bool parquet_read_event_page(const char* path, int64_t since_us, int64_t until_us, uint64_t offset, uint32_t limit,
                             std::vector<SameEvent>& out, uint64_t& total, char* err, int err_cap) noexcept;

} // namespace pitlane
