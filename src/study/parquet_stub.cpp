#include "pitlane/study/parquet.hpp"

#include <cstdio>

namespace pitlane {
namespace {
void unavailable(char* err, int err_cap) noexcept {
    if (err && err_cap > 0) {
        std::snprintf(err, static_cast<std::size_t>(err_cap),
                      "Apache Parquet support was not built (install Arrow C++ and enable PITLANE_PARQUET)");
    }
}
} // namespace

bool parquet_available() noexcept {
    return false;
}

bool parquet_write_quotes(const char*, const Quote*, std::size_t, const char*, char* err, int err_cap) noexcept {
    unavailable(err, err_cap);
    return false;
}
bool parquet_write_events(const char*, const SameEvent*, std::size_t, const char*, char* err, int err_cap) noexcept {
    unavailable(err, err_cap);
    return false;
}
bool parquet_read_quote_meta(const char*, ParquetMeta&, char* err, int err_cap) noexcept {
    unavailable(err, err_cap);
    return false;
}
bool parquet_read_event_meta(const char*, ParquetMeta&, char* err, int err_cap) noexcept {
    unavailable(err, err_cap);
    return false;
}
bool parquet_load_quotes(const char*, std::vector<Quote>&, ParquetStats&, uint32_t, std::size_t, char* err,
                         int err_cap) noexcept {
    unavailable(err, err_cap);
    return false;
}
bool parquet_load_events(const char*, std::vector<SameEvent>&, ParquetStats&, uint32_t, std::size_t, char* err,
                         int err_cap) noexcept {
    unavailable(err, err_cap);
    return false;
}
bool parquet_read_quote_page(const char*, int64_t, int64_t, uint64_t, uint32_t, std::vector<Quote>&, uint64_t&,
                             char* err, int err_cap) noexcept {
    unavailable(err, err_cap);
    return false;
}
bool parquet_read_event_page(const char*, int64_t, int64_t, uint64_t, uint32_t, std::vector<SameEvent>&, uint64_t&,
                             char* err, int err_cap) noexcept {
    unavailable(err, err_cap);
    return false;
}

} // namespace pitlane
