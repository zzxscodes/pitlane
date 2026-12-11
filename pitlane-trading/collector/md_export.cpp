#include "collector/md_export.hpp"

#include "collector/md_raw.hpp"
#include "pitlane/study/parquet.hpp"
#include "pitlane/study/samepath.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <vector>

namespace pitlane {
namespace {

struct Row {
    int64_t day{0};   // yyyymmdd
    int64_t mono{0};  // receive order within a day, survives night-session wrap
    int64_t exch_us{0};
    int64_t bid_px{0};
    int64_t ask_px{0};
    int64_t last_px{0};
    int64_t bid_qty{0};
    int64_t ask_qty{0};
    int64_t volume{0};
    int64_t last_qty{0};
};

// One reconstructed trade. `seq` is the depth snapshot it belongs to, so a
// research job can join prints back to the quote that produced them.
struct PrintRow {
    int64_t day{0};
    int64_t mono{0};
    int64_t exch_us{0};
    int64_t px{0};
    int64_t qty{0};
    int64_t volume{0};
    int64_t turnover{0};
    uint32_t seq{0};
    uint8_t aggressor{0};
};

void set_err(char* err, int cap, const char* text) noexcept {
    if (err && cap > 0) std::snprintf(err, static_cast<std::size_t>(cap), "%s", text);
}

bool mkdir_p(const char* path) noexcept {
    if (!path || !path[0]) return false;
    char tmp[512];
    std::snprintf(tmp, sizeof tmp, "%s", path);
    std::size_t n = std::strlen(tmp);
    while (n > 1 && tmp[n - 1] == '/') tmp[--n] = 0;
    for (char* p = tmp + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = 0;
        if (::mkdir(tmp, 0755) != 0 && errno != EEXIST) return false;
        *p = '/';
    }
    return ::mkdir(tmp, 0755) == 0 || errno == EEXIST;
}

bool ends_with(const std::string& s, const char* suffix) {
    const std::size_t n = std::strlen(suffix);
    return s.size() >= n && std::strcmp(s.c_str() + s.size() - n, suffix) == 0;
}

void collect_files(const std::string& path, std::vector<std::string>& out) {
    struct stat st{};
    if (::lstat(path.c_str(), &st) != 0) return;
    if (S_ISREG(st.st_mode)) {
        if (ends_with(path, ".plmd")) out.push_back(path);
        return;
    }
    if (!S_ISDIR(st.st_mode)) return;
    DIR* d = ::opendir(path.c_str());
    if (!d) return;
    while (dirent* e = ::readdir(d)) {
        if (e->d_name[0] == '.') continue;
        collect_files(path + "/" + e->d_name, out);
    }
    ::closedir(d);
}

int64_t px_of(double x) noexcept {
    return x > 0.0 && x < 1e15 ? static_cast<int64_t>(x * 10000.0 + 0.5) : 0;
}

int64_t qty_of(double x) noexcept {
    return x > 0.0 ? static_cast<int64_t>(x + 0.5) : 0;
}

int64_t day_of(const char* text) noexcept {
    if (!text || !text[0]) return 0;
    int64_t v = 0;
    for (int i = 0; i < 8 && text[i]; ++i) {
        if (text[i] < '0' || text[i] > '9') return 0;
        v = v * 10 + (text[i] - '0');
    }
    return v;
}

// One instrument's rows, keyed by the code carried in the record so dynamic
// subscriptions are exported without a separate map.
using ByCode = std::map<std::string, std::vector<Row>>;
using PrintsByCode = std::map<std::string, std::vector<PrintRow>>;

bool read_file(const std::string& path, ByCode& by_code, PrintsByCode& prints, MdExportStats& st) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    MdRawHeader h{};
    if (std::fread(&h, sizeof h, 1, f) != 1 || std::memcmp(h.magic, "PLMD", 4) != 0 ||
        h.version != kMdRawVersion || h.record_bytes != sizeof(MdRawRecord)) {
        std::fclose(f);
        return false;
    }
    ++st.files;
    MdRawRecord r{};
    while (std::fread(&r, sizeof r, 1, f) == 1) {
        if (r.kind != kMdRawEvent && r.kind != kMdRawPrint) continue;
        const std::size_t code_len = ::strnlen(r.instrument, sizeof r.instrument);
        if (code_len == 0) {
            ++st.skipped;
            continue;
        }
        const std::string code(r.instrument, code_len);
        if (r.kind == kMdRawPrint) {
            PrintRow p{};
            p.day = day_of(r.trading_day);
            p.mono = r.recv_mono_us;
            p.exch_us = r.exch_us;
            p.px = r.print_px;
            p.qty = r.print_qty;
            p.volume = r.print_volume;
            p.turnover = r.print_turnover;
            p.seq = r.seq;
            p.aggressor = r.aggressor;
            if (p.px > 0 && p.qty > 0) prints[code].push_back(p);
            continue;
        }
        Row row{};
        row.day = day_of(r.trading_day);
        row.mono = r.recv_mono_us;
        row.exch_us = r.exch_us;
        row.bid_px = px_of(r.bid_px[0]);
        row.ask_px = px_of(r.ask_px[0]);
        row.last_px = px_of(r.last_px);
        row.bid_qty = qty_of(r.bid_qty[0]);
        row.ask_qty = qty_of(r.ask_qty[0]);
        row.volume = qty_of(r.volume);
        by_code[code].push_back(row);
    }
    std::fclose(f);
    return true;
}

bool write_csv(const std::string& path, std::vector<Row>& rows, MdExportStats& st) {
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        if (a.day != b.day) return a.day < b.day;
        if (a.mono != b.mono) return a.mono < b.mono;
        return a.exch_us < b.exch_us;
    });
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "# pitlane tape v2 exch_us,name,bid_px,ask_px,last_px,bid_qty,ask_qty,last_qty,phase\n");
    int64_t prev_day = -1;
    int64_t prev_volume = 0;
    int64_t written = 0;
    for (Row& r : rows) {
        if (r.day != prev_day) {
            prev_day = r.day;
            prev_volume = r.volume;
            r.last_qty = 0;
        } else {
            const int64_t dv = r.volume - prev_volume;
            r.last_qty = dv > 0 ? dv : 0;
            prev_volume = r.volume;
        }
        if (r.bid_px <= 0 || r.ask_px <= 0 || r.last_px <= 0 || r.ask_px < r.bid_px) {
            ++st.skipped;
            continue;
        }
        std::fprintf(f, "%lld,1,%lld,%lld,%lld,%lld,%lld,%lld,0\n", static_cast<long long>(r.exch_us),
                     static_cast<long long>(r.bid_px), static_cast<long long>(r.ask_px),
                     static_cast<long long>(r.last_px), static_cast<long long>(r.bid_qty),
                     static_cast<long long>(r.ask_qty), static_cast<long long>(r.last_qty));
        ++written;
    }
    std::fclose(f);
    st.rows += static_cast<int>(written);
    return written > 0;
}

bool write_prints_csv(const std::string& path, std::vector<PrintRow>& rows, MdExportStats& st) {
    std::sort(rows.begin(), rows.end(), [](const PrintRow& a, const PrintRow& b) {
        if (a.day != b.day) return a.day < b.day;
        if (a.mono != b.mono) return a.mono < b.mono;
        if (a.exch_us != b.exch_us) return a.exch_us < b.exch_us;
        return a.seq < b.seq;
    });
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "# pitlane prints v1 exch_us,px,qty,aggressor,volume,turnover,seq\n");
    int64_t written = 0;
    for (const PrintRow& p : rows) {
        std::fprintf(f, "%lld,%lld,%lld,%u,%lld,%lld,%u\n", static_cast<long long>(p.exch_us),
                     static_cast<long long>(p.px), static_cast<long long>(p.qty),
                     static_cast<unsigned>(p.aggressor), static_cast<long long>(p.volume),
                     static_cast<long long>(p.turnover), static_cast<unsigned>(p.seq));
        ++written;
    }
    std::fclose(f);
    st.prints += static_cast<int>(written);
    return written > 0;
}

// `<code>.csv` -> `<code>.prints.csv`; a single-file output keeps its stem.
std::string prints_path(const std::string& csv_path) {
    const std::size_t n = csv_path.size();
    if (n > 4 && csv_path.compare(n - 4, 4, ".csv") == 0) {
        return csv_path.substr(0, n - 4) + ".prints.csv";
    }
    return csv_path + ".prints.csv";
}

bool out_is_dir(const char* out) noexcept {
    struct stat st{};
    if (::stat(out, &st) == 0) return S_ISDIR(st.st_mode);
    const std::size_t n = std::strlen(out);
    if (n > 0 && out[n - 1] == '/') return true;
    // A not-yet-existing path without a tape extension is a directory target,
    // matching the documented `--out data/parquet` usage (mkdir_p creates it).
    const std::string os(out);
    return !ends_with(os, ".csv") && !ends_with(os, ".parquet");
}

uint32_t name_of_code(const std::string& code) noexcept {
    char* end = nullptr;
    const unsigned long long v = std::strtoull(code.c_str(), &end, 10);
    if (end && *end == 0 && v > 0 && v <= 0xffffffffull) return static_cast<uint32_t>(v);
    return 1;
}

bool write_parquet_quotes(const std::string& path, std::vector<Row>& rows, const std::string& code,
                          MdExportStats& st, char* err, int err_cap) {
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        if (a.day != b.day) return a.day < b.day;
        if (a.mono != b.mono) return a.mono < b.mono;
        return a.exch_us < b.exch_us;
    });
    std::vector<Quote> quotes;
    quotes.reserve(rows.size());
    int64_t prev_day = -1;
    int64_t prev_volume = 0;
    const uint32_t name = name_of_code(code);
    for (Row& r : rows) {
        if (r.day != prev_day) {
            prev_day = r.day;
            prev_volume = r.volume;
            r.last_qty = 0;
        } else {
            const int64_t dv = r.volume - prev_volume;
            r.last_qty = dv > 0 ? dv : 0;
            prev_volume = r.volume;
        }
        if (r.bid_px <= 0 || r.ask_px <= 0 || r.last_px <= 0 || r.ask_px < r.bid_px) {
            ++st.skipped;
            continue;
        }
        Quote q{};
        q.name = name;
        q.exch_us = r.exch_us;
        q.local_us = r.exch_us;
        q.bid_px = r.bid_px;
        q.ask_px = r.ask_px;
        q.last_px = r.last_px;
        q.bid_qty = r.bid_qty;
        q.ask_qty = r.ask_qty;
        q.last_qty = r.last_qty;
        q.phase = static_cast<uint8_t>(MarketPhase::Continuous);
        quotes.push_back(q);
    }
    if (quotes.empty()) {
        char buf[256];
        std::snprintf(buf, sizeof buf, "no valid rows for %s", code.c_str());
        set_err(err, err_cap, buf);
        return false;
    }
    char pe[256]{};
    if (!parquet_write_quotes(path.c_str(), quotes.data(), quotes.size(), code.c_str(), pe, sizeof pe)) {
        set_err(err, err_cap, pe[0] ? pe : "cannot write parquet quote tape");
        return false;
    }
    st.rows += static_cast<int>(quotes.size());
    return true;
}

bool write_prints_parquet(const std::string& path, std::vector<PrintRow>& rows, const std::string& code,
                          MdExportStats& st, char* err, int err_cap) {
    std::sort(rows.begin(), rows.end(), [](const PrintRow& a, const PrintRow& b) {
        if (a.day != b.day) return a.day < b.day;
        if (a.mono != b.mono) return a.mono < b.mono;
        if (a.exch_us != b.exch_us) return a.exch_us < b.exch_us;
        return a.seq < b.seq;
    });
    std::vector<SameEvent> ev;
    ev.reserve(rows.size());
    const uint32_t name = name_of_code(code);
    for (const PrintRow& p : rows) {
        SameEvent e = same_print(name, p.px, p.qty, p.aggressor, p.exch_us, p.exch_us);
        e.seq = p.seq;
        e.aux = p.volume;
        e.aux2 = p.turnover;
        ev.push_back(e);
    }
    if (ev.empty()) return false;
    char pe[256]{};
    if (!parquet_write_events(path.c_str(), ev.data(), ev.size(), code.c_str(), pe, sizeof pe)) {
        set_err(err, err_cap, pe[0] ? pe : "cannot write parquet prints tape");
        return false;
    }
    st.prints += static_cast<int>(ev.size());
    return true;
}

std::string parquet_sidecar(const std::string& quote_path) {
    const std::size_t n = quote_path.size();
    if (n > 8 && quote_path.compare(n - 8, 8, ".parquet") == 0) {
        return quote_path.substr(0, n - 8) + ".prints.parquet";
    }
    return quote_path + ".prints.parquet";
}

} // namespace

bool md_export(const char* src, const char* out, MdExportStats& st, char* err, int err_cap) noexcept {
    return md_export_format(src, out, 0, st, err, err_cap);
}

bool md_export_format(const char* src, const char* out, int format, MdExportStats& st, char* err,
                      int err_cap) noexcept {
    if (err && err_cap > 0) err[0] = 0;
    if (!src || !src[0] || !out || !out[0]) {
        set_err(err, err_cap, "source and output are required");
        return false;
    }
    bool parquet_out = format == 2;
    if (format == 0) {
        const std::string os(out);
        parquet_out = !out_is_dir(out) && ends_with(os, ".parquet");
    }
    if (parquet_out && !parquet_available()) {
        set_err(err, err_cap, "Apache Parquet backend is not built");
        return false;
    }
    std::vector<std::string> files;
    collect_files(src, files);
    if (files.empty()) {
        set_err(err, err_cap, "no .plmd files found");
        return false;
    }
    std::sort(files.begin(), files.end());

    ByCode by_code;
    PrintsByCode prints;
    for (const std::string& path : files) {
        if (!read_file(path, by_code, prints, st)) ++st.skipped;
    }
    if (by_code.empty()) {
        set_err(err, err_cap, "no event rows in .plmd input");
        return false;
    }
    st.instruments = static_cast<int>(by_code.size());

    const bool dir_out = out_is_dir(out);
    if (dir_out && !mkdir_p(out)) {
        set_err(err, err_cap, "cannot create output directory");
        return false;
    }
    if (!dir_out && by_code.size() > 1) {
        set_err(err, err_cap, "multiple instruments need an output directory");
        return false;
    }

    for (auto& kv : by_code) {
        std::string path = out;
        if (dir_out) {
            if (!path.empty() && path.back() != '/') path += '/';
            path += kv.first + (parquet_out ? ".parquet" : ".csv");
        }
        const bool wrote = parquet_out ? write_parquet_quotes(path, kv.second, kv.first, st, err, err_cap)
                                       : write_csv(path, kv.second, st);
        if (!wrote) {
            if (!err || err_cap <= 0 || !err[0]) {
                char buf[256];
                std::snprintf(buf, sizeof buf, "no valid rows for %s", kv.first.c_str());
                set_err(err, err_cap, buf);
            }
            return false;
        }
        auto it = prints.find(kv.first);
        if (it != prints.end() && !it->second.empty()) {
            const bool prints_ok =
                parquet_out ? write_prints_parquet(parquet_sidecar(path), it->second, kv.first, st, err, err_cap)
                            : write_prints_csv(prints_path(path), it->second, st);
            if (!prints_ok) {
                if (!err || err_cap <= 0 || !err[0]) {
                    char buf[256];
                    std::snprintf(buf, sizeof buf, "cannot write prints for %s", kv.first.c_str());
                    set_err(err, err_cap, buf);
                }
                return false;
            }
        }
    }
    return true;
}

} // namespace pitlane
