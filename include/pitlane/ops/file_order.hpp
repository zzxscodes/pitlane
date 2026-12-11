#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#if defined(__linux__)
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace pitlane {

// Drop-folder file orders: a plain conf names a watch directory; the console
// polls it, parses each new file into direct-order rows, optionally posts them,
// and moves the file into a dated backup folder. Formats match the portfolio
// paste box: CSV/TSV lines `name,side,qty[,px]` or a JSON array of the same
// fields. Algo-package JSON from other systems is not accepted here.

enum : int {
    kFileOrderPathLen = 256,
    kFileOrderRows = 500,
    kFileOrderNameLen = 128
};

struct FileOrderConf {
    int enabled{0};
    char watch_dir[kFileOrderPathLen]{};
    char backup_dir[kFileOrderPathLen]{};
    char patterns[96]{"*.csv,*.txt,*.tsv,*.json"};
    uint32_t default_acct{0};
    int auto_send{1};
    int move_on_error{1};
    int clear_watch_on_start{0};
    int poll_ms{500};
    int max_rows{kFileOrderRows};
};

struct FileOrderRow {
    uint32_t name{0};
    uint8_t side{0};  // 1 buy, 2 sell
    int64_t qty{0};
    int64_t px{0};  // 1e-6 price units; 0 means market / counter default
};

struct FileOrderStatus {
    int enabled{0};
    int auto_send{0};
    char watch_dir[kFileOrderPathLen]{};
    char backup_dir[kFileOrderPathLen]{};
    char last_file[kFileOrderNameLen]{};
    char last_err[160]{};
    int64_t last_us{0};
    int last_rows{0};
    int last_sent{0};
    int last_errors{0};
    int files_ok{0};
    int files_bad{0};
};

inline void file_order_defaults(FileOrderConf& c) noexcept {
    c = FileOrderConf{};
    std::snprintf(c.watch_dir, sizeof c.watch_dir, "incoming/orders");
    std::snprintf(c.backup_dir, sizeof c.backup_dir, "incoming/orders.bak");
    std::snprintf(c.patterns, sizeof c.patterns, "*.csv,*.txt,*.tsv,*.json");
}

inline bool file_order_load(const char* path, FileOrderConf& c) noexcept {
    file_order_defaults(c);
    if (!path || !path[0]) return false;
    std::FILE* f = std::fopen(path, "r");
    if (!f) return false;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == 0 || *p == '\n' || *p == '\r' || *p == '#' || *p == '[') continue;
        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* key = p;
        char* val = eq + 1;
        char* ke = key + std::strlen(key);
        while (ke > key && (ke[-1] == ' ' || ke[-1] == '\t')) *--ke = 0;
        while (*val == ' ' || *val == '\t') ++val;
        char* ve = val + std::strlen(val);
        while (ve > val && (ve[-1] == '\n' || ve[-1] == '\r' || ve[-1] == ' ' || ve[-1] == '\t')) *--ve = 0;
        const long long v = std::strtoll(val, nullptr, 10);
        if (std::strcmp(key, "enabled") == 0) c.enabled = v ? 1 : 0;
        else if (std::strcmp(key, "watch_dir") == 0)
            std::snprintf(c.watch_dir, sizeof c.watch_dir, "%s", val);
        else if (std::strcmp(key, "backup_dir") == 0)
            std::snprintf(c.backup_dir, sizeof c.backup_dir, "%s", val);
        else if (std::strcmp(key, "patterns") == 0)
            std::snprintf(c.patterns, sizeof c.patterns, "%s", val);
        else if (std::strcmp(key, "default_acct") == 0) c.default_acct = static_cast<uint32_t>(v);
        else if (std::strcmp(key, "auto_send") == 0) c.auto_send = v ? 1 : 0;
        else if (std::strcmp(key, "move_on_error") == 0) c.move_on_error = v ? 1 : 0;
        else if (std::strcmp(key, "clear_watch_on_start") == 0) c.clear_watch_on_start = v ? 1 : 0;
        else if (std::strcmp(key, "poll_ms") == 0) c.poll_ms = v > 50 ? static_cast<int>(v) : 50;
        else if (std::strcmp(key, "max_rows") == 0) {
            c.max_rows = v > 0 && v <= kFileOrderRows ? static_cast<int>(v) : kFileOrderRows;
        }
    }
    std::fclose(f);
    return true;
}

// File rows and the desk quote different price scales: the parser and the
// documented file format quote yuan to 1e-6, while the desk, RMS, and adapters
// use 1e-4 price units. Zero keeps its "market / counter default" meaning.
inline int64_t file_order_px_1e4(int64_t px_1e6) noexcept {
    return px_1e6 > 0 ? px_1e6 / 100 : 0;
}

inline int file_order_side(const char* s) noexcept {
    if (!s || !s[0]) return 0;
    if (s[0] == '1' && s[1] == 0) return 1;
    if (s[0] == '2' && s[1] == 0) return 2;
    char buf[16]{};
    int n = 0;
    for (const char* p = s; *p && n < 15; ++p) {
        const char c = (*p >= 'A' && *p <= 'Z') ? static_cast<char>(*p - 'A' + 'a') : *p;
        if (c == ' ' || c == '\t') continue;
        buf[n++] = c;
    }
    buf[n] = 0;
    if (std::strcmp(buf, "b") == 0 || std::strcmp(buf, "buy") == 0 || std::strcmp(buf, "买") == 0) return 1;
    if (std::strcmp(buf, "s") == 0 || std::strcmp(buf, "sell") == 0 || std::strcmp(buf, "卖") == 0) return 2;
    return 0;
}

namespace detail {

inline const char* skip_ws(const char* p) noexcept {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    return p;
}

inline bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

inline bool parse_i64_field(const char* obj, const char* key, int64_t& out) noexcept {
    const char* p = std::strstr(obj, key);
    if (!p) return false;
    p = std::strchr(p, ':');
    if (!p) return false;
    ++p;
    p = skip_ws(p);
    if (*p == '"') ++p;
    char* end = nullptr;
    const long long v = std::strtoll(p, &end, 10);
    if (end == p) return false;
    out = v;
    return true;
}

inline bool parse_px_field(const char* obj, int64_t& out) noexcept {
    int64_t px_1e6 = 0;
    if (parse_i64_field(obj, "\"px_1e6\"", px_1e6) || parse_i64_field(obj, "px_1e6", px_1e6)) {
        out = px_1e6;
        return true;
    }
    const char* key = std::strstr(obj, "\"px\"");
    if (!key) key = std::strstr(obj, "px");
    if (!key) return false;
    const char* p = std::strchr(key, ':');
    if (!p) return false;
    ++p;
    p = skip_ws(p);
    if (*p == '"') ++p;
    char* end = nullptr;
    const double d = std::strtod(p, &end);
    if (end == p) return false;
    // Whole 1e-6 units already look huge; leave them alone. Yuan quotes scale up.
    if (d > 0 && d < 1000000000000.0) {
        out = static_cast<int64_t>(d * 1000000.0 + (d >= 0 ? 0.5 : -0.5));
    } else {
        out = static_cast<int64_t>(d);
    }
    return true;
}

inline bool parse_side_field(const char* obj, uint8_t& side) noexcept {
    const char* p = std::strstr(obj, "\"side\"");
    if (!p) p = std::strstr(obj, "side");
    if (!p) return false;
    p = std::strchr(p, ':');
    if (!p) return false;
    ++p;
    p = skip_ws(p);
    char tok[24]{};
    if (*p == '"') {
        ++p;
        int n = 0;
        while (*p && *p != '"' && n < 23) tok[n++] = *p++;
        tok[n] = 0;
    } else {
        int n = 0;
        while (*p && *p != ',' && *p != '}' && *p != ' ' && n < 23) tok[n++] = *p++;
        tok[n] = 0;
    }
    const int s = file_order_side(tok);
    if (!s) return false;
    side = static_cast<uint8_t>(s);
    return true;
}

inline bool pattern_match(const char* name, const char* pat) noexcept {
    if (!name || !pat || !pat[0]) return false;
    if (pat[0] == '*' && pat[1] == '.') {
        const char* ext = std::strrchr(name, '.');
        return ext && std::strcmp(ext, pat + 1) == 0;
    }
    return std::strcmp(name, pat) == 0;
}

inline bool patterns_match(const char* name, const char* patterns) noexcept {
    if (!patterns || !patterns[0]) return true;
    char buf[96]{};
    std::snprintf(buf, sizeof buf, "%s", patterns);
    for (char* tok = buf; *tok;) {
        char* comma = std::strchr(tok, ',');
        if (comma) *comma = 0;
        while (*tok == ' ') ++tok;
        char* end = tok + std::strlen(tok);
        while (end > tok && end[-1] == ' ') *--end = 0;
        if (pattern_match(name, tok)) return true;
        if (!comma) break;
        tok = comma + 1;
    }
    return false;
}

}  // namespace detail

// Parses flat order text. Returns row count, or -1 when the buffer is too small.
// `errors` counts refused lines / objects.
inline int file_order_parse(const char* text, FileOrderRow* rows, int max, int* errors) noexcept {
    if (errors) *errors = 0;
    if (!text || !rows || max <= 0) return -1;
    int n = 0;
    int bad = 0;
    const char* p = detail::skip_ws(text);
    if (*p == '[' || *p == '{') {
        // JSON array or single object. Nested algo packages are refused by the
        // flat field requirements below.
        if (*p == '{') {
            int64_t name = 0, qty = 0, px = 0;
            uint8_t side = 0;
            if (!detail::parse_i64_field(p, "\"name\"", name)) detail::parse_i64_field(p, "name", name);
            (void)detail::parse_side_field(p, side);
            if (!detail::parse_i64_field(p, "\"qty\"", qty)) detail::parse_i64_field(p, "qty", qty);
            (void)detail::parse_px_field(p, px);
            if (name > 0 && side && qty > 0 && px >= 0 && n < max) {
                rows[n++] = {static_cast<uint32_t>(name), side, qty, px};
            } else {
                ++bad;
            }
        } else {
            ++p;
            while (*p && *p != ']') {
                const char* obj = std::strchr(p, '{');
                if (!obj) break;
                const char* close = std::strchr(obj, '}');
                if (!close) {
                    ++bad;
                    break;
                }
                char tmp[384]{};
                const std::size_t len = static_cast<std::size_t>(close - obj) + 1;
                if (len >= sizeof tmp) {
                    ++bad;
                    p = close + 1;
                    continue;
                }
                std::memcpy(tmp, obj, len);
                tmp[len] = 0;
                int64_t name = 0, qty = 0, px = 0;
                uint8_t side = 0;
                if (!detail::parse_i64_field(tmp, "\"name\"", name)) detail::parse_i64_field(tmp, "name", name);
                (void)detail::parse_side_field(tmp, side);
                if (!detail::parse_i64_field(tmp, "\"qty\"", qty)) detail::parse_i64_field(tmp, "qty", qty);
                (void)detail::parse_px_field(tmp, px);
                if (name > 0 && side && qty > 0 && px >= 0) {
                    if (n >= max) {
                        if (errors) *errors = bad;
                        return -1;
                    }
                    rows[n++] = {static_cast<uint32_t>(name), side, qty, px};
                } else {
                    ++bad;
                }
                p = close + 1;
            }
        }
        if (errors) *errors = bad;
        return n;
    }

    // Line-oriented CSV / TSV / whitespace.
    const char* line = text;
    while (*line) {
        const char* eol = line;
        while (*eol && *eol != '\n' && *eol != '\r') ++eol;
        char buf[256]{};
        const std::size_t len = static_cast<std::size_t>(eol - line);
        if (len > 0 && len < sizeof buf) {
            std::memcpy(buf, line, len);
            buf[len] = 0;
            char* s = buf;
            while (*s == ' ' || *s == '\t') ++s;
            // Header-like lines (name/symbol/合约…) are skipped; a data line must
            // start with a digit so a Chinese header cannot be mistaken for a row.
            if (*s && *s != '#' && detail::is_digit(*s)) {
                char* parts[6]{};
                int pc = 0;
                for (char* q = s; *q && pc < 6;) {
                    while (*q == ' ' || *q == '\t' || *q == ',') ++q;
                    if (!*q) break;
                    parts[pc++] = q;
                    while (*q && *q != ' ' && *q != '\t' && *q != ',') ++q;
                    if (*q) *q++ = 0;
                }
                if (pc >= 3) {
                    const long long name = std::strtoll(parts[0], nullptr, 10);
                    const int side = file_order_side(parts[1]);
                    const long long qty = std::strtoll(parts[2], nullptr, 10);
                    long long px = 0;
                    if (pc >= 4) {
                        // Yuan with optional fraction → 1e-6 units.
                        const double d = std::strtod(parts[3], nullptr);
                        px = static_cast<long long>(d * 1000000.0 + (d >= 0 ? 0.5 : -0.5));
                    }
                    if (name > 0 && side && qty > 0 && px >= 0) {
                        if (n >= max) {
                            if (errors) *errors = bad;
                            return -1;
                        }
                        rows[n++] = {static_cast<uint32_t>(name), static_cast<uint8_t>(side), qty, px};
                    } else {
                        ++bad;
                    }
                } else if (*s) {
                    ++bad;
                }
            }
        }
        line = eol;
        while (*line == '\n' || *line == '\r') ++line;
    }
    if (errors) *errors = bad;
    return n;
}

#if defined(__linux__)
inline bool file_order_mkdir_p(const char* path) noexcept {
    if (!path || !path[0]) return false;
    char tmp[kFileOrderPathLen]{};
    std::snprintf(tmp, sizeof tmp, "%s", path);
    const std::size_t n = std::strlen(tmp);
    if (n == 0) return false;
    for (std::size_t i = 1; i < n; ++i) {
        if (tmp[i] != '/') continue;
        tmp[i] = 0;
        if (tmp[0] && ::mkdir(tmp, 0755) != 0) {
            // EEXIST is fine; anything else is ignored here so a later open
            // reports the real failure.
        }
        tmp[i] = '/';
    }
    if (::mkdir(tmp, 0755) != 0) {
        /* exist ok */
    }
    return true;
}

inline int file_order_list(const char* dir, const char* patterns, char names[][kFileOrderNameLen],
                           int max) noexcept {
    if (!dir || !dir[0] || !names || max <= 0) return -1;
    DIR* d = ::opendir(dir);
    if (!d) return -1;
    int n = 0;
    while (dirent* e = ::readdir(d)) {
        if (e->d_name[0] == '.') continue;
        if (e->d_type == DT_DIR) continue;
        if (!detail::patterns_match(e->d_name, patterns)) continue;
        if (n >= max) {
            ::closedir(d);
            return -1;
        }
        std::snprintf(names[n], kFileOrderNameLen, "%s", e->d_name);
        ++n;
    }
    ::closedir(d);
    return n;
}

inline bool file_order_ready(const char* path) noexcept {
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

inline bool file_order_read(const char* path, char* buf, int cap, int& len) noexcept {
    len = 0;
    if (!path || !buf || cap < 2) return false;
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    const std::size_t got = std::fread(buf, 1, static_cast<std::size_t>(cap - 1), f);
    std::fclose(f);
    buf[got] = 0;
    len = static_cast<int>(got);
    return true;
}

inline bool file_order_backup(const char* src, const char* backup_dir, const char* name) noexcept {
    if (!src || !backup_dir || !name) return false;
    if (!file_order_mkdir_p(backup_dir)) return false;
    char day[16]{};
    char stamp[32]{};
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    std::snprintf(day, sizeof day, "%04d%02d%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    std::snprintf(stamp, sizeof stamp, "%02d%02d%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    char dest_dir[kFileOrderPathLen]{};
    std::snprintf(dest_dir, sizeof dest_dir, "%s/%s", backup_dir, day);
    if (!file_order_mkdir_p(dest_dir)) return false;
    char dest[kFileOrderPathLen + kFileOrderNameLen]{};
    std::snprintf(dest, sizeof dest, "%s/%s_%s", dest_dir, stamp, name);
    return std::rename(src, dest) == 0;
}

inline int file_order_clear_dir(const char* dir) noexcept {
    if (!dir || !dir[0]) return 0;
    DIR* d = ::opendir(dir);
    if (!d) return 0;
    int n = 0;
    while (dirent* e = ::readdir(d)) {
        if (e->d_name[0] == '.') continue;
        if (e->d_type == DT_DIR) continue;
        char path[kFileOrderPathLen + kFileOrderNameLen]{};
        std::snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        if (::unlink(path) == 0) ++n;
    }
    ::closedir(d);
    return n;
}
#else
inline bool file_order_mkdir_p(const char*) noexcept { return false; }
inline int file_order_list(const char*, const char*, char[][kFileOrderNameLen], int) noexcept { return -1; }
inline bool file_order_ready(const char*) noexcept { return false; }
inline bool file_order_read(const char*, char*, int, int&) noexcept { return false; }
inline bool file_order_backup(const char*, const char*, const char*) noexcept { return false; }
inline int file_order_clear_dir(const char*) noexcept { return 0; }
#endif

}  // namespace pitlane
