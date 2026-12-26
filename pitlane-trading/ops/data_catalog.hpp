// Data catalog helpers: classify local dataset files and check their schema
// declaration without loading the full file. Read-only cold path.

#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace trading_data {

inline bool catalog_has_ext(const char* name, const char* ext) noexcept {
    if (!name || !ext) return false;
    const std::size_t n = std::strlen(name);
    const std::size_t e = std::strlen(ext);
    if (n <= e) return false;
    for (std::size_t i = 0; i < e; ++i) {
        char a = name[n - e + i];
        char b = ext[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

inline void catalog_trim_line(char* s, int cap) noexcept {
    if (!s || cap <= 0) return;
    int n = static_cast<int>(std::strlen(s));
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
    int i = 0;
    while (s[i] == ' ' || s[i] == '\t') ++i;
    if (i > 0) std::memmove(s, s + i, static_cast<std::size_t>(n - i + 1));
}

// Classifies a file from its name and first line. `columns` receives the CSV
// header (or a bounded schema note for binary/parquet files). Returns false
// only when the classifier receives no name.
inline bool catalog_classify(const char* name, const char* first_line, char* kind, int kcap, char* columns,
                             int ccap, bool& schema_ok) noexcept {
    if (!kind || kcap <= 0) return false;
    kind[0] = 0;
    if (columns && ccap > 0) columns[0] = 0;
    schema_ok = true;
    if (!name || !name[0]) return false;
    auto set = [&](const char* s) noexcept { std::snprintf(kind, static_cast<std::size_t>(kcap), "%s", s); };

    if (catalog_has_ext(name, ".parquet")) {
        set("parquet");
        if (columns && ccap > 0) std::snprintf(columns, static_cast<std::size_t>(ccap), "parquet");
        return true;
    }
    if (catalog_has_ext(name, ".plt")) {
        set("tape-block");
        if (columns && ccap > 0) std::snprintf(columns, static_cast<std::size_t>(ccap), "block-tape");
        return true;
    }
    if (catalog_has_ext(name, ".mbo")) {
        set("tape-mbo");
        if (columns && ccap > 0) std::snprintf(columns, static_cast<std::size_t>(ccap), "mbo-tape");
        return true;
    }
    if (catalog_has_ext(name, ".json")) {
        set("json");
        return true;
    }
    if (catalog_has_ext(name, ".conf") || catalog_has_ext(name, ".ini") || catalog_has_ext(name, ".limits")) {
        set("conf");
        return true;
    }
    if (!catalog_has_ext(name, ".csv")) {
        set("other");
        return true;
    }
    if (first_line && std::strncmp(first_line, "# pitlane tape", 14) == 0) {
        set("tape-csv");
        if (columns && ccap > 0) {
            std::snprintf(columns, static_cast<std::size_t>(ccap), "%s", first_line + 2);
        }
        return true;
    }
    set("csv");
    char hdr[256]{};
    std::snprintf(hdr, sizeof hdr, "%s", first_line ? first_line : "");
    catalog_trim_line(hdr, static_cast<int>(sizeof hdr));
    if (!hdr[0]) {
        schema_ok = false;
        return true;
    }
    if (columns && ccap > 0) std::snprintf(columns, static_cast<std::size_t>(ccap), "%s", hdr);
    // Data-quality marker columns must be present in a machine-readable CSV.
    const bool has_quote = std::strstr(hdr, "ts_us") != nullptr && std::strstr(hdr, "bid") != nullptr &&
                           std::strstr(hdr, "ask") != nullptr && std::strstr(hdr, "last") != nullptr;
    const bool has_tick = (std::strstr(hdr, "ts") != nullptr || std::strstr(hdr, "time") != nullptr) &&
                          std::strstr(hdr, "px") != nullptr && std::strstr(hdr, "qty") != nullptr;
    const bool has_bars = std::strstr(hdr, "close") != nullptr && std::strstr(hdr, "volume") != nullptr;
    const bool has_generic = std::strstr(hdr, "ts") != nullptr || std::strstr(hdr, "time") != nullptr ||
                             std::strstr(hdr, "name") != nullptr || std::strstr(hdr, "symbol") != nullptr ||
                             std::strstr(hdr, "date") != nullptr || std::strstr(hdr, "day") != nullptr ||
                             std::strstr(hdr, "side") != nullptr || std::strstr(hdr, "price") != nullptr ||
                             std::strstr(hdr, "px") != nullptr || std::strstr(hdr, "qty") != nullptr ||
                             std::strstr(hdr, "volume") != nullptr || std::strstr(hdr, "close") != nullptr;
    schema_ok = has_quote || has_tick || has_bars || has_generic;
    return true;
}

}  // namespace trading_data
