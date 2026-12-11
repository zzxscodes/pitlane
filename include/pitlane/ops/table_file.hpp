#pragma once

// Shared plumbing for the console's tabular config files.
//
// A dozen pieces of reference data live in tables in the desk's original database:
// products, traders, funding accounts, roles, exchange rates, blacklists, indicator
// metadata, and the app version log. Every one of them is deployment configuration,
// not trading data, so each is a plain file here. They all need the same four
// operations — read the whole table, write it back atomically, insert-or-replace one
// row, delete one row — and they all fail in the same ways. Doing that once means a
// new table is a struct plus a line order, not a fresh parser with its own bugs.
//
// The format is deliberately the one every other run config already uses:
//
//   # comment
//   <key> = <field> <field> [name=value] [name=value]
//
// Positional fields are required and give a row its identity; `name=value` options
// are optional and may be omitted, which keeps a file writable by hand. A row whose
// required fields do not parse is skipped rather than aborting the load, so one bad
// line does not take the console down.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pitlane {

// Copies `src` into a fixed field, truncating to fit. A field is a fixed-size array
// and a config line may be longer than it, so every copy goes through this rather
// than a variadic print: a truncation is a normal outcome here, not a bug to trap.
inline void tbl_set(char* dst, int cap, const char* src) noexcept {
    if (!dst || cap <= 0) return;
    int i = 0;
    if (src) {
        while (src[i] && i < cap - 1) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = 0;
}

// Copies one whitespace-delimited token. Returns the pointer just past it.
inline const char* tbl_token(const char* p, char* out, int cap) noexcept {
    if (!out || cap <= 0) return p;
    while (*p == ' ' || *p == '\t') ++p;
    int i = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && i < cap - 1) out[i++] = *p++;
    out[i] = 0;
    return p;
}

// Finds `key=` in a row tail. The key must start a token, so `rate=` does not match
// `fx_rate=`.
inline const char* tbl_opt(const char* tail, const char* key) noexcept {
    if (!tail || !key || !key[0]) return nullptr;
    const std::size_t klen = std::strlen(key);
    const char* p = tail;
    while ((p = std::strstr(p, key)) != nullptr) {
        if (p == tail || p[-1] == ' ' || p[-1] == '\t') return p + klen;
        p += klen;
    }
    return nullptr;
}

inline long long tbl_ll(const char* tail, const char* key, long long dflt) noexcept {
    const char* v = tbl_opt(tail, key);
    return v ? std::strtoll(v, nullptr, 10) : dflt;
}

inline bool tbl_flag(const char* tail, const char* key, bool dflt) noexcept {
    const char* v = tbl_opt(tail, key);
    return v ? std::atoi(v) != 0 : dflt;
}

// A comma separated list of integers, e.g. `1,2,4`. Returns how many were read.
inline int tbl_list(const char* v, int64_t* out, int cap) noexcept {
    if (!v || !out || cap <= 0) return 0;
    int n = 0;
    const char* p = v;
    while (*p && n < cap) {
        while (*p == ',' || *p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        char* end = nullptr;
        const long long x = std::strtoll(p, &end, 10);
        if (end == p) break;
        out[n++] = x;
        p = end;
    }
    return n;
}

// Copies an `key=` option into a fixed buffer. Returns false when absent.
inline bool tbl_str(const char* tail, const char* key, char* out, int cap) noexcept {
    const char* v = tbl_opt(tail, key);
    if (!v) return false;
    tbl_token(v, out, cap);
    return true;
}

// Reads one logical row from `f`: the line's value side when `key` matches, else
// nothing. Returns false at end of file. The caller gets the value already trimmed.
inline bool tbl_read_row(std::FILE* f, const char* key, char* out, int cap) noexcept {
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '#' || *p == ';' || *p == '[' || *p == '\n' || *p == '\r') continue;
        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* ke = p + std::strlen(p);
        while (ke > p && (ke[-1] == ' ' || ke[-1] == '\t')) *--ke = 0;
        if (std::strcmp(p, key) != 0) continue;
        char* v = eq + 1;
        while (*v == ' ' || *v == '\t') ++v;
        char* ve = v + std::strlen(v);
        while (ve > v && (ve[-1] == '\n' || ve[-1] == '\r' || ve[-1] == ' ' || ve[-1] == '\t')) *--ve = 0;
        std::snprintf(out, static_cast<std::size_t>(cap), "%s", v);
        return true;
    }
    return false;
}

// Opens a table file for writing through `<path>.tmp` and renames it on success, so
// a crash mid-write cannot leave a half-written table behind. Returns the FILE* and
// the temporary path to hand to `tbl_commit`, or nullptr when it cannot be created.
inline std::FILE* tbl_begin(const char* path, char* tmp, int cap) noexcept {
    if (!path || !path[0]) return nullptr;
    std::snprintf(tmp, static_cast<std::size_t>(cap), "%s.tmp", path);
    return std::fopen(tmp, "w");
}

inline int tbl_commit(std::FILE* f, const char* path, const char* tmp, int bytes) noexcept {
    if (!f) return -1;
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    if (!ok) {
        std::remove(tmp);
        return -1;
    }
    if (std::rename(tmp, path) != 0) {
        std::remove(tmp);
        return -1;
    }
    return bytes;
}

// Insert-or-replace one row of a POD table by an integer identity field. The table
// keeps its order, so an edit does not reshuffle a list an operator arranged.
template <typename Row, typename IdFn>
inline bool tbl_upsert(Row* rows, int& n, int cap, const Row& row, IdFn id_of) noexcept {
    if (!rows) return false;
    const long long want = id_of(row);
    for (int i = 0; i < n; ++i) {
        if (id_of(rows[i]) != want) continue;
        rows[i] = row;
        return true;
    }
    if (n >= cap) return false;
    rows[n++] = row;
    return true;
}

template <typename Row, typename IdFn>
inline bool tbl_remove(Row* rows, int& n, IdFn id_of, long long want) noexcept {
    if (!rows) return false;
    for (int i = 0; i < n; ++i) {
        if (id_of(rows[i]) != want) continue;
        for (int k = i; k + 1 < n; ++k) rows[k] = rows[k + 1];
        --n;
        rows[n] = Row{};
        return true;
    }
    return false;
}

template <typename Row, typename IdFn>
inline int tbl_find(const Row* rows, int n, IdFn id_of, long long want) noexcept {
    if (!rows) return -1;
    for (int i = 0; i < n; ++i)
        if (id_of(rows[i]) == want) return i;
    return -1;
}

} // namespace pitlane
