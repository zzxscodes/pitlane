#pragma once

// Open and close blacklists, kept as two plain files instead of two database tables.
//
// The desk's original tool kept a `black_list_table` and a `close_black_list_table`:
// instruments an account may not open, and instruments it may not close. Both are
// policy, not trading data, so each is a file here. Splitting them matters: refusing
// to open a name is a risk decision, while refusing to close one is a much sharper
// decision that can trap a position, so an operator needs to add to one without
// touching the other.
//
//   # instruments an account may not open
//   open  = 12
//   open  = 34
//   # instruments an account may not close
//   close = 56
//
// One instrument per row, so a diff of the file reads as one line per decision and a
// merge conflict is a line, not a list. A single file holding both lists keeps them
// in step with each other and with the guard that consumes them.

#include "pitlane/ops/table_file.hpp"
#include "pitlane/order/precheck.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pitlane {

inline constexpr int kBlacklistCap = 256;

struct BlacklistRow {
    uint32_t name{0};
    uint8_t open{0};  // 1 = may not open
    uint8_t close{0}; // 1 = may not close
    char note[48]{};
};

class BlacklistTable {
public:
    void clear() noexcept {
        n_ = 0;
        for (int i = 0; i < kBlacklistCap; ++i) rows_[i] = BlacklistRow{};
    }

    int count() const noexcept { return n_; }
    const BlacklistRow& at(int i) const noexcept { return rows_[i < 0 ? 0 : (i >= n_ ? n_ - 1 : i)]; }

    int find(uint32_t name) const noexcept {
        for (int i = 0; i < n_; ++i)
            if (rows_[i].name == name) return i;
        return -1;
    }

    int open_count() const noexcept {
        int c = 0;
        for (int i = 0; i < n_; ++i)
            if (rows_[i].open) ++c;
        return c;
    }

    int close_count() const noexcept {
        int c = 0;
        for (int i = 0; i < n_; ++i)
            if (rows_[i].close) ++c;
        return c;
    }

    // Sets one instrument's two flags. A row whose flags are both zero is removed,
    // so clearing the last rule for a name leaves no dead line behind.
    bool set(uint32_t name, bool may_not_open, bool may_not_close, const char* note) noexcept {
        if (name == 0) return false;
        int i = find(name);
        if (!may_not_open && !may_not_close) {
            if (i < 0) return false;
            for (int k = i; k + 1 < n_; ++k) rows_[k] = rows_[k + 1];
            --n_;
            rows_[n_] = BlacklistRow{};
            return true;
        }
        if (i < 0) {
            if (n_ >= kBlacklistCap) return false;
            i = n_++;
            rows_[i] = BlacklistRow{};
            rows_[i].name = name;
        }
        rows_[i].open = may_not_open ? 1 : 0;
        rows_[i].close = may_not_close ? 1 : 0;
        std::snprintf(rows_[i].note, sizeof rows_[i].note, "%s", note ? note : "");
        return true;
    }

    bool remove(uint32_t name) noexcept { return set(name, false, false, nullptr); }

    // Loads the file, replacing the table. Returns rows loaded, or -1 if unreadable.
    int load(const char* path) noexcept {
        clear();
        if (!path || !path[0]) return -1;
        std::FILE* f = std::fopen(path, "r");
        if (!f) return -1;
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
            const bool is_open = std::strcmp(p, "open") == 0;
            const bool is_close = std::strcmp(p, "close") == 0;
            if (!is_open && !is_close) continue;
            char* v = eq + 1;
            char* end = nullptr;
            const long num = std::strtol(v, &end, 10);
            if (end == v || num <= 0 || num > 0xffffffffL) continue;
            char note[48]{};
            const char* tail = end;
            (void)tbl_str(tail, "note=", note, sizeof note);
            const int i = find(static_cast<uint32_t>(num));
            const bool open_now = i >= 0 ? rows_[i].open != 0 : false;
            const bool close_now = i >= 0 ? rows_[i].close != 0 : false;
            (void)set(static_cast<uint32_t>(num), is_open ? true : open_now, is_close ? true : close_now, note);
        }
        std::fclose(f);
        return n_;
    }

    int save(const char* path) const noexcept {
        char tmp[512];
        std::FILE* f = tbl_begin(path, tmp, sizeof tmp);
        if (!f) return -1;
        int bytes = std::fprintf(f,
                                 "# Pre-trade blacklists (loaded with --web, re-read on reload).\n"
                                 "#\n"
                                 "# `open`  refuses to open the instrument; `close` refuses to close it.\n"
                                 "# One instrument per row, so a diff reads as one line per decision.\n"
                                 "# Clearing both flags for an instrument removes its row.\n"
                                 "#\n"
                                 "# open  = <instrument> [note=<text>]\n"
                                 "# close = <instrument> [note=<text>]\n\n");
        for (int i = 0; i < n_; ++i) {
            const BlacklistRow& r = rows_[i];
            if (r.open)
                bytes += r.note[0] ? std::fprintf(f, "open  = %u note=%s\n", r.name, r.note)
                                   : std::fprintf(f, "open  = %u\n", r.name);
            if (r.close)
                bytes += r.note[0] ? std::fprintf(f, "close = %u note=%s\n", r.name, r.note)
                                   : std::fprintf(f, "close = %u\n", r.name);
        }
        return tbl_commit(f, path, tmp, bytes);
    }

    // Pushes the table into the guard's two sets. Called from the trading thread and
    // after an edit, so the next order sees the new lists without a restart.
    void apply(NameSet& open, NameSet& close) const noexcept {
        open.clear();
        close.clear();
        for (int i = 0; i < n_; ++i) {
            if (rows_[i].open) (void)open.add(rows_[i].name);
            if (rows_[i].close) (void)close.add(rows_[i].name);
        }
    }

private:
    BlacklistRow rows_[kBlacklistCap]{};
    int n_{0};
};

} // namespace pitlane
