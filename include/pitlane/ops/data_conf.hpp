#pragma once

// Reference data the desk's original tool kept in separate tables, here as files.
//
// Each of these answers one question the console has to show and an operator has to
// edit, and each was a table in the reference deployment: the product book, the
// trader roster, the FX table used to price a cross-currency book, the indicator
// dictionary that turns a risk code into a human name, and the app version log that
// records who installed what. None of it is trading data, so none of it belongs in a
// database: it is deployment configuration, it is small, and it is worth being able
// to read and diff by hand.
//
// Every table follows the shape in `table_file.hpp`: one row per line, positional
// fields for identity, `name=value` for the rest, and a rewrite that goes through a
// temporary file and a rename.

#include "pitlane/ops/table_file.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pitlane {

// ---- products ---------------------------------------------------------------

// A product is the desk's reporting unit above an account: one book, one NAV, one
// set of limits. `code` is what every other table references.
struct ProductRow {
    char code[24]{};
    char name[48]{};     // short display name
    char full_name[64]{}; // legal name
    char klass[12]{"fund"};  // fund, sma, prop, other
    char custodian[32]{};
    char ccy[8]{"CNY"};
    uint8_t disabled{0};
    char note[64]{};
};

inline constexpr int kMaxProducts = 64;
inline constexpr int kProductLen = 24;

class ProductTable {
public:
    void clear() noexcept {
        n_ = 0;
        for (int i = 0; i < kMaxProducts; ++i) rows_[i] = ProductRow{};
    }
    int count() const noexcept { return n_; }
    const ProductRow& at(int i) const noexcept { return rows_[i < 0 ? 0 : (i >= n_ ? n_ - 1 : i)]; }
    int find(const char* code) const noexcept {
        if (!code || !code[0]) return -1;
        for (int i = 0; i < n_; ++i)
            if (std::strcmp(rows_[i].code, code) == 0) return i;
        return -1;
    }
    bool upsert(const ProductRow& row) noexcept {
        if (!row.code[0]) return false;
        const int i = find(row.code);
        if (i >= 0) {
            rows_[i] = row;
            return true;
        }
        if (n_ >= kMaxProducts) return false;
        rows_[n_++] = row;
        return true;
    }
    bool remove(const char* code) noexcept {
        const int i = find(code);
        if (i < 0) return false;
        for (int k = i; k + 1 < n_; ++k) rows_[k] = rows_[k + 1];
        --n_;
        rows_[n_] = ProductRow{};
        return true;
    }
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
            if (std::strcmp(p, "product") != 0) continue;
            char* v = eq + 1;
            char* ve = v + std::strlen(v);
            while (ve > v && (ve[-1] == '\n' || ve[-1] == '\r')) *--ve = 0;
            ProductRow row{};
            const char* q = v;
            char code[24]{};
            q = tbl_token(q, code, sizeof code);
            if (!code[0]) continue;
            tbl_set(row.code, sizeof row.code, code);
            // The second positional token is the short name, which is how a hand-written
            // row reads; `name=` overrides it for a name that needs a form the token
            // splitter cannot hold.
            // The saved form writes `name=` as the second token, so the positional
            // read must not swallow it: a token carrying `=` is an option, and `q`
            // rewinds so the `name=` lookup below still sees it.
            const char* before = q;
            char positional[64]{};
            const char* after = tbl_token(q, positional, sizeof positional);
            if (positional[0] && std::strchr(positional, '=') == nullptr) {
                tbl_set(row.name, sizeof row.name, positional);
                q = after;
            } else {
                q = before;
            }
            // Everything after the code is optional: a row that names only a code is
            // a valid product, which keeps a minimal file usable.
            char tmp[64]{};
            if (tbl_str(q, "name=", tmp, sizeof tmp)) tbl_set(row.name, sizeof row.name, tmp);
            if (!row.name[0]) tbl_set(row.name, sizeof row.name, code);
            if (tbl_str(q, "full=", tmp, sizeof tmp)) tbl_set(row.full_name, sizeof row.full_name, tmp);
            if (tbl_str(q, "class=", tmp, sizeof tmp)) tbl_set(row.klass, sizeof row.klass, tmp);
            if (tbl_str(q, "custodian=", tmp, sizeof tmp))
                tbl_set(row.custodian, sizeof row.custodian, tmp);
            if (tbl_str(q, "ccy=", tmp, sizeof tmp)) tbl_set(row.ccy, sizeof row.ccy, tmp);
            if (tbl_str(q, "note=", tmp, sizeof tmp)) tbl_set(row.note, sizeof row.note, tmp);
            row.disabled = tbl_flag(q, "disabled=", false) ? 1 : 0;
            (void)upsert(row);
        }
        std::fclose(f);
        return n_;
    }
    int save(const char* path) const noexcept {
        char tmp[512];
        std::FILE* f = tbl_begin(path, tmp, sizeof tmp);
        if (!f) return -1;
        int bytes = std::fprintf(f,
                                 "# Product book (loaded with --web, re-read on reload).\n"
                                 "#\n"
                                 "# A product is the reporting unit above a funding account: one book,\n"
                                 "# one NAV, one set of limits. `code` is what other tables reference.\n"
                                 "#\n"
                                 "# product = <code> [name=<short>] [full=<legal name>] [class=fund|sma|prop|other]\n"
                                 "#           [custodian=<name>] [ccy=<code>] [disabled=0|1] [note=<text>]\n\n");
        for (int i = 0; i < n_; ++i) {
            const ProductRow& r = rows_[i];
            bytes += std::fprintf(f, "product = %s name=%s", r.code, r.name);
            if (r.full_name[0]) bytes += std::fprintf(f, " full=%s", r.full_name);
            bytes += std::fprintf(f, " class=%s", r.klass);
            if (r.custodian[0]) bytes += std::fprintf(f, " custodian=%s", r.custodian);
            if (r.ccy[0]) bytes += std::fprintf(f, " ccy=%s", r.ccy);
            if (r.disabled) bytes += std::fprintf(f, " disabled=1");
            if (r.note[0]) bytes += std::fprintf(f, " note=%s", r.note);
            bytes += std::fprintf(f, "\n");
        }
        return tbl_commit(f, path, tmp, bytes);
    }

private:
    ProductRow rows_[kMaxProducts]{};
    int n_{0};
};

// ---- traders ----------------------------------------------------------------

// A trader is the person an order is attributed to. `id` is what a strategy or a
// ticket carries; `name` is what an operator reads.
struct TraderRow {
    char id[24]{};
    char name[32]{};
    char group[24]{};   // desk or team
    char role[16]{"trader"};
    char macs[64]{};    // allowed terminals, comma separated
    uint8_t disabled{0};
    char note[64]{};
};

inline constexpr int kMaxTraders = 64;

class TraderTable {
public:
    void clear() noexcept {
        n_ = 0;
        for (int i = 0; i < kMaxTraders; ++i) rows_[i] = TraderRow{};
    }
    int count() const noexcept { return n_; }
    const TraderRow& at(int i) const noexcept { return rows_[i < 0 ? 0 : (i >= n_ ? n_ - 1 : i)]; }
    int find(const char* id) const noexcept {
        if (!id || !id[0]) return -1;
        for (int i = 0; i < n_; ++i)
            if (std::strcmp(rows_[i].id, id) == 0) return i;
        return -1;
    }
    bool upsert(const TraderRow& row) noexcept {
        if (!row.id[0]) return false;
        const int i = find(row.id);
        if (i >= 0) {
            rows_[i] = row;
            return true;
        }
        if (n_ >= kMaxTraders) return false;
        rows_[n_++] = row;
        return true;
    }
    bool remove(const char* id) noexcept {
        const int i = find(id);
        if (i < 0) return false;
        for (int k = i; k + 1 < n_; ++k) rows_[k] = rows_[k + 1];
        --n_;
        rows_[n_] = TraderRow{};
        return true;
    }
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
            if (std::strcmp(p, "trader") != 0) continue;
            char* v = eq + 1;
            TraderRow row{};
            char id[24]{}, name[32]{};
            const char* q = tbl_token(v, id, sizeof id);
            q = tbl_token(q, name, sizeof name);
            if (!id[0]) continue;
            tbl_set(row.id, sizeof row.id, id);
            tbl_set(row.name, sizeof row.name, name[0] ? name : id);
            char tmp[64]{};
            if (tbl_str(q, "group=", tmp, sizeof tmp)) tbl_set(row.group, sizeof row.group, tmp);
            if (tbl_str(q, "role=", tmp, sizeof tmp)) tbl_set(row.role, sizeof row.role, tmp);
            if (tbl_str(q, "macs=", tmp, sizeof tmp)) tbl_set(row.macs, sizeof row.macs, tmp);
            if (tbl_str(q, "note=", tmp, sizeof tmp)) tbl_set(row.note, sizeof row.note, tmp);
            row.disabled = tbl_flag(q, "disabled=", false) ? 1 : 0;
            (void)upsert(row);
        }
        std::fclose(f);
        return n_;
    }
    int save(const char* path) const noexcept {
        char tmp[512];
        std::FILE* f = tbl_begin(path, tmp, sizeof tmp);
        if (!f) return -1;
        int bytes = std::fprintf(f,
                                 "# Trader roster (loaded with --web, re-read on reload).\n"
                                 "#\n"
                                 "# A trader is who an order is attributed to; `id` is what a strategy or\n"
                                 "# a ticket carries and `name` is what an operator reads.\n"
                                 "#\n"
                                 "# trader = <id> <name> [group=<desk>] [role=trader|manager|risk]\n"
                                 "#          [macs=<list>] [disabled=0|1] [note=<text>]\n\n");
        for (int i = 0; i < n_; ++i) {
            const TraderRow& r = rows_[i];
            bytes += std::fprintf(f, "trader = %s %s", r.id, r.name);
            if (r.group[0]) bytes += std::fprintf(f, " group=%s", r.group);
            if (r.role[0]) bytes += std::fprintf(f, " role=%s", r.role);
            if (r.macs[0]) bytes += std::fprintf(f, " macs=%s", r.macs);
            if (r.disabled) bytes += std::fprintf(f, " disabled=1");
            if (r.note[0]) bytes += std::fprintf(f, " note=%s", r.note);
            bytes += std::fprintf(f, "\n");
        }
        return tbl_commit(f, path, tmp, bytes);
    }

private:
    TraderRow rows_[kMaxTraders]{};
    int n_{0};
};

// ---- exchange rates ---------------------------------------------------------

// One rate per currency pair, in ppm: the multiplier from `from` to `to`. The desk's
// `exchange_rate` table held the same thing. Rates are quoted against the base
// currency, so a cross rate is a product of two rows; the console shows the table
// as-is and leaves the arithmetic to whoever reads it.
struct RateRow {
    char from[8]{};
    char to[8]{};
    int64_t ppm{1000000};
    char note[48]{};
};

inline constexpr int kMaxRates = 32;

class RateTable {
public:
    void clear() noexcept {
        n_ = 0;
        for (int i = 0; i < kMaxRates; ++i) rows_[i] = RateRow{};
    }
    int count() const noexcept { return n_; }
    const RateRow& at(int i) const noexcept { return rows_[i < 0 ? 0 : (i >= n_ ? n_ - 1 : i)]; }
    int find(const char* from, const char* to) const noexcept {
        if (!from || !to) return -1;
        for (int i = 0; i < n_; ++i)
            if (std::strcmp(rows_[i].from, from) == 0 && std::strcmp(rows_[i].to, to) == 0) return i;
        return -1;
    }
    bool upsert(const RateRow& row) noexcept {
        if (!row.from[0] || !row.to[0] || row.ppm <= 0) return false;
        const int i = find(row.from, row.to);
        if (i >= 0) {
            rows_[i] = row;
            return true;
        }
        if (n_ >= kMaxRates) return false;
        rows_[n_++] = row;
        return true;
    }
    bool remove(const char* from, const char* to) noexcept {
        const int i = find(from, to);
        if (i < 0) return false;
        for (int k = i; k + 1 < n_; ++k) rows_[k] = rows_[k + 1];
        --n_;
        rows_[n_] = RateRow{};
        return true;
    }
    // Rate from `from` to `to`, or 0 when the table has no path. An identity row is
    // not needed: the same currency converts at par.
    int64_t rate(const char* from, const char* to) const noexcept {
        if (!from || !to) return 0;
        if (std::strcmp(from, to) == 0) return 1000000;
        int i = find(from, to);
        if (i >= 0) return rows_[i].ppm;
        // The reverse direction is the reciprocal, which a desk expects to work
        // without a second row.
        i = find(to, from);
        if (i >= 0 && rows_[i].ppm > 0) return 1000000000000ll / rows_[i].ppm;
        return 0;
    }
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
            if (std::strcmp(p, "rate") != 0) continue;
            RateRow row{};
            char from[8]{}, to[8]{};
            const char* q = tbl_token(eq + 1, from, sizeof from);
            q = tbl_token(q, to, sizeof to);
            long long ppm = 0;
            char num[24]{};
            q = tbl_token(q, num, sizeof num);
            ppm = std::strtoll(num, nullptr, 10);
            if (!from[0] || !to[0] || ppm <= 0) continue;
            tbl_set(row.from, sizeof row.from, from);
            tbl_set(row.to, sizeof row.to, to);
            row.ppm = ppm;
            (void)tbl_str(q, "note=", row.note, sizeof row.note);
            (void)upsert(row);
        }
        std::fclose(f);
        return n_;
    }
    int save(const char* path) const noexcept {
        char tmp[512];
        std::FILE* f = tbl_begin(path, tmp, sizeof tmp);
        if (!f) return -1;
        int bytes = std::fprintf(f,
                                 "# Exchange rates (loaded with --web, re-read on reload).\n"
                                 "#\n"
                                 "# One row per currency pair, in ppm: the multiplier from <from> to <to>.\n"
                                 "# The reverse direction is the reciprocal, so one row covers both ways.\n"
                                 "#\n"
                                 "# rate = <from> <to> <ppm> [note=<text>]\n\n");
        for (int i = 0; i < n_; ++i) {
            const RateRow& r = rows_[i];
            bytes += std::fprintf(f, "rate = %s %s %lld", r.from, r.to, static_cast<long long>(r.ppm));
            if (r.note[0]) bytes += std::fprintf(f, " note=%s", r.note);
            bytes += std::fprintf(f, "\n");
        }
        return tbl_commit(f, path, tmp, bytes);
    }

private:
    RateRow rows_[kMaxRates]{};
    int n_{0};
};

// ---- indicator dictionary ---------------------------------------------------

// Turns a risk indicator code into the name an operator reads, and states whether a
// larger value is worse. The reference deployment kept this in `indicator_list`; the
// board publishes the code, so the dictionary is what makes the console readable.
struct IndicatorMeta {
    char code[32]{};
    char label[48]{};
    char unit[12]{};     // ppm, count, us, kb
    uint8_t higher_worse{1};
    char note[64]{};
};

inline constexpr int kMaxIndicatorMeta = 64;

class IndicatorTable {
public:
    void clear() noexcept {
        n_ = 0;
        for (int i = 0; i < kMaxIndicatorMeta; ++i) rows_[i] = IndicatorMeta{};
    }
    int count() const noexcept { return n_; }
    const IndicatorMeta& at(int i) const noexcept { return rows_[i < 0 ? 0 : (i >= n_ ? n_ - 1 : i)]; }
    int find(const char* code) const noexcept {
        if (!code || !code[0]) return -1;
        for (int i = 0; i < n_; ++i)
            if (std::strcmp(rows_[i].code, code) == 0) return i;
        return -1;
    }
    // The label for a code, or the code itself when the dictionary has no row: an
    // unknown indicator should still show its raw name rather than vanish.
    const char* label_of(const char* code) const noexcept {
        const int i = find(code);
        return i >= 0 && rows_[i].label[0] ? rows_[i].label : (code ? code : "");
    }
    bool upsert(const IndicatorMeta& row) noexcept {
        if (!row.code[0]) return false;
        const int i = find(row.code);
        if (i >= 0) {
            rows_[i] = row;
            return true;
        }
        if (n_ >= kMaxIndicatorMeta) return false;
        rows_[n_++] = row;
        return true;
    }
    bool remove(const char* code) noexcept {
        const int i = find(code);
        if (i < 0) return false;
        for (int k = i; k + 1 < n_; ++k) rows_[k] = rows_[k + 1];
        --n_;
        rows_[n_] = IndicatorMeta{};
        return true;
    }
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
            if (std::strcmp(p, "indicator") != 0) continue;
            IndicatorMeta row{};
            char code[32]{};
            const char* q = tbl_token(eq + 1, code, sizeof code);
            if (!code[0]) continue;
            tbl_set(row.code, sizeof row.code, code);
            // The label runs to the first token that contains `=`, which is where the
            // options begin. Reading to the next space instead would truncate a phrase
            // like `Cancel ratio` to `Cancel`, which is what a hand-written row reads
            // like.
            const char* p2 = q;
            while (*p2 == ' ' || *p2 == '\t') ++p2;
            const char* opt = p2;
            while (*opt && *opt != '\n' && *opt != '\r') {
                const char* tok = opt;
                while (*tok == ' ' || *tok == '\t') ++tok;
                const char* te = tok;
                while (*te && *te != ' ' && *te != '\t' && *te != '\n' && *te != '\r') ++te;
                bool has_eq = false;
                for (const char* z = tok; z < te; ++z)
                    if (*z == '=') { has_eq = true; break; }
                if (has_eq) break;
                opt = te;
            }
            char label[48]{};
            int li = 0;
            for (const char* z = p2; z < opt && li < static_cast<int>(sizeof label) - 1; ++z) {
                // Collapse the run of spaces before the options into nothing.
                if (*z == '\t') continue;
                label[li++] = *z;
            }
            while (li > 0 && label[li - 1] == ' ') --li;
            label[li] = 0;
            q = opt;
            tbl_set(row.label, sizeof row.label, label[0] ? label : code);
            (void)tbl_str(q, "unit=", row.unit, sizeof row.unit);
            row.higher_worse = tbl_flag(q, "higher_worse=", true) ? 1 : 0;
            (void)tbl_str(q, "note=", row.note, sizeof row.note);
            (void)upsert(row);
        }
        std::fclose(f);
        return n_;
    }
    int save(const char* path) const noexcept {
        char tmp[512];
        std::FILE* f = tbl_begin(path, tmp, sizeof tmp);
        if (!f) return -1;
        int bytes = std::fprintf(f,
                                 "# Indicator dictionary (loaded with --web, re-read on reload).\n"
                                 "#\n"
                                 "# The board publishes a code; this table is what makes it readable.\n"
                                 "# An indicator with no row still shows its raw code.\n"
                                 "#\n"
                                 "# indicator = <code> <label> [unit=ppm|count|us|kb] [higher_worse=0|1]\n"
                                 "#             [note=<text>]\n\n");
        for (int i = 0; i < n_; ++i) {
            const IndicatorMeta& r = rows_[i];
            bytes += std::fprintf(f, "indicator = %s %s", r.code, r.label);
            if (r.unit[0]) bytes += std::fprintf(f, " unit=%s", r.unit);
            if (!r.higher_worse) bytes += std::fprintf(f, " higher_worse=0");
            if (r.note[0]) bytes += std::fprintf(f, " note=%s", r.note);
            bytes += std::fprintf(f, "\n");
        }
        return tbl_commit(f, path, tmp, bytes);
    }

private:
    IndicatorMeta rows_[kMaxIndicatorMeta]{};
    int n_{0};
};

} // namespace pitlane
