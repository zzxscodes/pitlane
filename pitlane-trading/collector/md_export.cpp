#include "collector/md_export.hpp"

#include "collector/md_raw.hpp"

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
    return n > 0 && out[n - 1] == '/';
}

} // namespace

bool md_export(const char* src, const char* out, MdExportStats& st, char* err, int err_cap) noexcept {
    if (!src || !src[0] || !out || !out[0]) {
        set_err(err, err_cap, "source and output are required");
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
            path += kv.first + ".csv";
        }
        if (!write_csv(path, kv.second, st)) {
            char buf[256];
            std::snprintf(buf, sizeof buf, "no valid rows for %s", kv.first.c_str());
            set_err(err, err_cap, buf);
            return false;
        }
        auto it = prints.find(kv.first);
        if (it != prints.end() && !it->second.empty()) {
            if (!write_prints_csv(prints_path(path), it->second, st)) {
                char buf[256];
                std::snprintf(buf, sizeof buf, "cannot write prints for %s", kv.first.c_str());
                set_err(err, err_cap, buf);
                return false;
            }
        }
    }
    return true;
}

} // namespace pitlane
