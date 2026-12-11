#pragma once

// Roles, funding accounts, and the app version log, as files.
//
// Three more tables the reference deployment kept in its database, each of which is
// deployment configuration rather than trading data:
//
//   * `sys_roles_table` — the role a user may hold and the permission bits it grants.
//     Kept as a file so a desk can add a narrow role (say a read-only ops auditor)
//     without a rebuild, which the compiled five-role ladder cannot express.
//   * `account_table` — the funding accounts. `accounts.conf` already exists and is
//     read by every component, so the console edits that same file instead of a copy;
//     the writer lives here so both sides agree on the line format.
//   * `app_update_record` — which app was upgraded to what, by whom. The console shows
//     it beside the process inventory so "this process is on an older build" is
//     answerable instead of assumed.
//
// The permission bits are the same ones `ops/auth.hpp` defines; the role table names
// them so a file is readable without knowing the constants.

#include "pitlane/ops/accounts.hpp"
#include "pitlane/ops/auth.hpp"
#include "pitlane/ops/table_file.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pitlane {

// ---- roles ------------------------------------------------------------------

inline constexpr int kMaxRoles = 16;

// Maps a permission name to its bit, and back. A file writes names, not numbers, so a
// role row reads as a list of capabilities.
struct PermName {
    const char* name;
    uint32_t bit;
};

inline const PermName* perm_names(int& n) noexcept {
    static const PermName kNames[] = {
        {"market", kPermMarket},   {"trade", kPermTrade},     {"risk_view", kPermRiskView},
        {"risk_control", kPermRiskControl}, {"ops_view", kPermOpsView}, {"gateway", kPermGateway},
        {"users", kPermUsers},     {"audit", kPermAudit},     {"clear", kPermClear},
    };
    n = static_cast<int>(sizeof kNames / sizeof kNames[0]);
    return kNames;
}

// Parses `market,trade,clear` or `all` or `none`. Returns the mask.
inline uint32_t perm_parse(const char* v) noexcept {
    if (!v) return 0;
    if (std::strcmp(v, "all") == 0) return 0xffffffffu;
    if (std::strcmp(v, "none") == 0) return 0;
    int n = 0;
    const PermName* names = perm_names(n);
    uint32_t mask = 0;
    const char* p = v;
    while (*p) {
        while (*p == ',' || *p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        const char* begin = p;
        while (*p && *p != ',' && *p != ' ' && *p != '\t') ++p;
        const std::size_t len = static_cast<std::size_t>(p - begin);
        for (int i = 0; i < n; ++i) {
            if (std::strlen(names[i].name) != len) continue;
            if (std::strncmp(names[i].name, begin, len) == 0) {
                mask |= names[i].bit;
                break;
            }
        }
    }
    return mask;
}

// Writes a mask back as names, so a saved file stays readable.
inline void perm_write(uint32_t mask, char* out, int cap) noexcept {
    if (!out || cap <= 0) return;
    out[0] = 0;
    if (mask == 0xffffffffu) {
        tbl_set(out, cap, "all");
        return;
    }
    if (mask == 0) {
        tbl_set(out, cap, "none");
        return;
    }
    int n = 0;
    const PermName* names = perm_names(n);
    int len = 0;
    for (int i = 0; i < n; ++i) {
        if ((mask & names[i].bit) == 0) continue;
        const int w = std::snprintf(out + len, static_cast<std::size_t>(cap - len), "%s%s",
                                    len ? "," : "", names[i].name);
        if (w <= 0 || len + w >= cap) break;
        len += w;
    }
}

struct RoleRow {
    char id[16]{};
    char label[32]{};
    uint32_t perms{0};
};

class RoleTable {
public:
    void clear() noexcept {
        n_ = 0;
        for (int i = 0; i < kMaxRoles; ++i) rows_[i] = RoleRow{};
    }
    int count() const noexcept { return n_; }
    const RoleRow& at(int i) const noexcept { return rows_[i < 0 ? 0 : (i >= n_ ? n_ - 1 : i)]; }
    int find(const char* id) const noexcept {
        if (!id || !id[0]) return -1;
        for (int i = 0; i < n_; ++i)
            if (std::strcmp(rows_[i].id, id) == 0) return i;
        return -1;
    }
    uint32_t perms_of(const char* id) const noexcept {
        const int i = find(id);
        return i >= 0 ? rows_[i].perms : 0;
    }
    bool upsert(const RoleRow& row) noexcept {
        if (!row.id[0]) return false;
        const int i = find(row.id);
        if (i >= 0) {
            rows_[i] = row;
            return true;
        }
        if (n_ >= kMaxRoles) return false;
        rows_[n_++] = row;
        return true;
    }
    bool remove(const char* id) noexcept {
        const int i = find(id);
        if (i < 0) return false;
        for (int k = i; k + 1 < n_; ++k) rows_[k] = rows_[k + 1];
        --n_;
        rows_[n_] = RoleRow{};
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
            if (std::strcmp(p, "role") != 0) continue;
            RoleRow row{};
            char id[16]{}, label[32]{}, perms[128]{};
            const char* q = tbl_token(eq + 1, id, sizeof id);
            q = tbl_token(q, label, sizeof label);
            if (!id[0]) continue;
            tbl_set(row.id, sizeof row.id, id);
            tbl_set(row.label, sizeof row.label, label[0] ? label : id);
            if (tbl_str(q, "perms=", perms, sizeof perms)) row.perms = perm_parse(perms);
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
                                 "# Roles and the permission bits they grant (re-read on reload).\n"
                                 "#\n"
                                 "# A role is what a user account holds. The built-in five (viewer, trader,\n"
                                 "# risk, ops, admin) are seeded when the file is first written; add a\n"
                                 "# narrower one here rather than widening a built-in role.\n"
                                 "#\n"
                                 "# role = <id> <label> perms=<name>[,<name>...]|all|none\n"
                                 "#\n"
                                 "# Permission names: market, trade, risk_view, risk_control, ops_view,\n"
                                 "# gateway, users, audit, clear.\n\n");
        for (int i = 0; i < n_; ++i) {
            const RoleRow& r = rows_[i];
            char perms[160]{};
            perm_write(r.perms, perms, sizeof perms);
            bytes += std::fprintf(f, "role = %s %s perms=%s\n", r.id, r.label, perms);
        }
        return tbl_commit(f, path, tmp, bytes);
    }

private:
    RoleRow rows_[kMaxRoles]{};
    int n_{0};
};

// Seeds the file with the compiled ladder, so an operator starts from the behaviour
// they already know instead of an empty table.
inline void role_seed_builtin(RoleTable& t) noexcept {
    for (uint8_t r = 0; r < kRoleCount; ++r) {
        RoleRow row{};
        tbl_set(row.id, sizeof row.id, ops_role_name(r));
        tbl_set(row.label, sizeof row.label, ops_role_name(r));
        row.perms = ops_role_perms(r);
        (void)t.upsert(row);
    }
}

// ---- app version log --------------------------------------------------------

// One upgrade event. `sn` makes the row idempotent: replaying the same record must not
// append a second line, which is why the reference table keyed on it too.
struct AppUpdateRow {
    char sn[32]{};
    int sub_id{0};
    long long app_id{0};
    char app[32]{};
    char from_version[24]{};
    char to_version[24]{};
    char operator_name[24]{};
    int64_t stamp_us{0};
    char result[16]{"ok"};
    char note[64]{};
};

inline constexpr int kMaxAppUpdates = 128;

class AppUpdateLog {
public:
    void clear() noexcept {
        n_ = 0;
        for (int i = 0; i < kMaxAppUpdates; ++i) rows_[i] = AppUpdateRow{};
    }
    int count() const noexcept { return n_; }
    const AppUpdateRow& at(int i) const noexcept { return rows_[i < 0 ? 0 : (i >= n_ ? n_ - 1 : i)]; }
    int find(const char* sn) const noexcept {
        if (!sn || !sn[0]) return -1;
        for (int i = 0; i < n_; ++i)
            if (std::strcmp(rows_[i].sn, sn) == 0) return i;
        return -1;
    }
    // Newest first is what a reader wants, so a new row is prepended. Replaying the
    // same `sn` updates in place, keeping the log free of duplicates.
    bool add(const AppUpdateRow& row) noexcept {
        if (!row.sn[0] || !row.app[0]) return false;
        const int i = find(row.sn);
        if (i >= 0) {
            rows_[i] = row;
            return true;
        }
        if (n_ >= kMaxAppUpdates) {
            // Drop the oldest so a long-running deployment keeps logging.
            for (int k = 0; k + 1 < n_; ++k) rows_[k] = rows_[k + 1];
            --n_;
        }
        for (int k = n_; k > 0; --k) rows_[k] = rows_[k - 1];
        rows_[0] = row;
        ++n_;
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
            if (std::strcmp(p, "update") != 0) continue;
            AppUpdateRow row{};
            char sn[32]{}, app[32]{}, fv[24]{}, tv[24]{};
            const char* q = tbl_token(eq + 1, sn, sizeof sn);
            q = tbl_token(q, app, sizeof app);
            q = tbl_token(q, fv, sizeof fv);
            q = tbl_token(q, tv, sizeof tv);
            if (!sn[0] || !app[0]) continue;
            tbl_set(row.sn, sizeof row.sn, sn);
            tbl_set(row.app, sizeof row.app, app);
            tbl_set(row.from_version, sizeof row.from_version, fv);
            tbl_set(row.to_version, sizeof row.to_version, tv);
            row.sub_id = static_cast<int>(tbl_ll(q, "sub=", 0));
            row.app_id = tbl_ll(q, "app_id=", 0);
            row.stamp_us = tbl_ll(q, "ts=", 0);
            char tmp[64]{};
            if (tbl_str(q, "by=", tmp, sizeof tmp)) tbl_set(row.operator_name, sizeof row.operator_name, tmp);
            if (tbl_str(q, "result=", tmp, sizeof tmp)) tbl_set(row.result, sizeof row.result, tmp);
            if (tbl_str(q, "note=", tmp, sizeof tmp)) tbl_set(row.note, sizeof row.note, tmp);
            // Appended rather than `add`ed: the file is already newest-first, so
            // prepending each row during a load would reverse the whole log. A
            // duplicate serial still collapses onto the first row that claimed it.
            if (find(row.sn) < 0 && n_ < kMaxAppUpdates) rows_[n_++] = row;
        }
        std::fclose(f);
        return n_;
    }
    int save(const char* path) const noexcept {
        char tmp[512];
        std::FILE* f = tbl_begin(path, tmp, sizeof tmp);
        if (!f) return -1;
        int bytes = std::fprintf(f,
                                 "# App upgrade log (appended by the console, read on load).\n"
                                 "#\n"
                                 "# One row per upgrade event, newest first. `sn` makes a row idempotent:\n"
                                 "# replaying the same serial number updates in place instead of appending.\n"
                                 "#\n"
                                 "# update = <sn> <app> <from-version> <to-version> [sub=<n>] [app_id=<n>]\n"
                                 "#          [ts=<us>] [by=<user>] [result=ok|failed] [note=<text>]\n\n");
        for (int i = 0; i < n_; ++i) {
            const AppUpdateRow& r = rows_[i];
            bytes += std::fprintf(f, "update = %s %s %s %s", r.sn, r.app,
                                  r.from_version[0] ? r.from_version : "-",
                                  r.to_version[0] ? r.to_version : "-");
            if (r.sub_id) bytes += std::fprintf(f, " sub=%d", r.sub_id);
            if (r.app_id) bytes += std::fprintf(f, " app_id=%lld", r.app_id);
            if (r.stamp_us) bytes += std::fprintf(f, " ts=%lld", static_cast<long long>(r.stamp_us));
            if (r.operator_name[0]) bytes += std::fprintf(f, " by=%s", r.operator_name);
            if (r.result[0] && std::strcmp(r.result, "ok") != 0) bytes += std::fprintf(f, " result=%s", r.result);
            if (r.note[0]) bytes += std::fprintf(f, " note=%s", r.note);
            bytes += std::fprintf(f, "\n");
        }
        return tbl_commit(f, path, tmp, bytes);
    }

private:
    AppUpdateRow rows_[kMaxAppUpdates]{};
    int n_{0};
};

// ---- funding accounts, writable --------------------------------------------

// Writes `accounts.conf` back in the format `AccountRegistry::load` reads. The console
// edits the same file every component reads, so there is one source of truth: a
// second copy would drift the moment one side was edited.
inline int accounts_save(const char* path, const AccountSpec* rows, int n) noexcept {
    if (!path || !path[0]) return -1;
    char tmp[512];
    std::FILE* f = tbl_begin(path, tmp, sizeof tmp);
    if (!f) return -1;
    int bytes = std::fprintf(f,
                             "# Funding accounts. One row per account; a gateway binds to exactly one.\n"
                             "# account = <id> <display> <class> <ccy> <cash, 1e-6 currency units> <test|live>\n"
                             "#\n"
                             "# The numeric account id used by the core is the file order plus one, so the\n"
                             "# first row is acct 1 (the strategy default). Keep test rows first. A live\n"
                             "# deployment must set `acct` in the selected adapter's conf to the live row's number.\n\n");
    for (int i = 0; i < n; ++i) {
        const AccountSpec& a = rows[i];
        bytes += std::fprintf(f, "account = %s %s %s %s %lld %s\n", a.id, a.name, a.klass, a.ccy,
                              static_cast<long long>(a.cash), acc_env_name(a.env));
    }
    return tbl_commit(f, path, tmp, bytes);
}

} // namespace pitlane
