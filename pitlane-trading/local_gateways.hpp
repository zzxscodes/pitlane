#pragma once

// Local multi-gateway configuration helpers.
//
// A single-machine deployment declares every market-data and trading gateway in
// run/gateways.conf and binds each instrument to a trading gateway through the
// existing `gw=` token in run/instruments.conf. The host process owns the core
// desk; gateway processes are launched with `--role md|td --gw-id <id>` and get
// a slice of the global instrument list while preserving the desk-wide numeric
// names from the system conf.

#include "adapters/adapter.hpp"
#include "adapters/registry.hpp"
#include "ops_util.hpp"
#include "pitlane/ops/accounts.hpp"
#include "pitlane/ops/gateway.hpp"
#include "pitlane/ops/instruments.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace trading_mp {

// Lightweight file stamp used by the hot-reload watchers in the supervisor,
// the engine, the host bridge, and the app/collector hosts. The config files are
// small; stat is cheaper than reparsing on every control tick.
struct FileStamp {
    int64_t mtime_ns{-1};
    int64_t size{-1};
};

inline bool file_stamp(const char* path, FileStamp& out) noexcept {
    out = FileStamp{};
    if (!path || !path[0]) return false;
    struct stat st{};
    if (::stat(path, &st) != 0) return false;
    out.mtime_ns = static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000000ll + st.st_mtim.tv_nsec;
    out.size = static_cast<int64_t>(st.st_size);
    return true;
}

inline bool same_stamp(const FileStamp& a, const FileStamp& b) noexcept {
    return a.mtime_ns == b.mtime_ns && a.size == b.size;
}

inline bool write_file_atomic(const char* path, const std::string& body) noexcept {
    if (!path || !path[0]) return false;
    char tmp[640];
    std::snprintf(tmp, sizeof tmp, "%s.tmp.%ld", path, static_cast<long>(::getpid()));
    std::FILE* f = std::fopen(tmp, "wb");
    if (!f) return false;
    const std::size_t n = body.size();
    const bool ok = n == 0 || std::fwrite(body.data(), 1, n, f) == n;
    if (std::fclose(f) != 0 || !ok) {
        ::unlink(tmp);
        return false;
    }
    if (::rename(tmp, path) != 0) {
        ::unlink(tmp);
        return false;
    }
    return true;
}

inline bool read_file_text(const char* path, std::string& out) noexcept {
    out.clear();
    std::FILE* f = path && path[0] ? std::fopen(path, "rb") : nullptr;
    if (!f) return false;
    char buf[4096];
    for (;;) {
        const std::size_t n = std::fread(buf, 1, sizeof buf, f);
        if (n == 0) break;
        out.append(buf, n);
    }
    const bool err = std::ferror(f) != 0;
    std::fclose(f);
    return !err;
}

inline void split_text_lines(const std::string& body, std::vector<std::string>& out) noexcept {
    out.clear();
    std::size_t pos = 0;
    while (pos < body.size()) {
        std::size_t end = body.find('\n', pos);
        if (end == std::string::npos) end = body.size();
        std::string line = body.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(std::move(line));
        pos = end < body.size() ? end + 1 : body.size();
    }
}

inline std::string join_text_lines(const std::vector<std::string>& lines) {
    std::string body;
    for (const std::string& line : lines) {
        body += line;
        body += '\n';
    }
    return body;
}

inline bool read_lines(const char* path, std::vector<std::string>& out) noexcept {
    std::string body;
    if (!read_file_text(path, body)) return false;
    split_text_lines(body, out);
    return true;
}

inline bool line_key_is(const std::string& line, const char* key, const char** val) noexcept {
    const char* p = line.c_str();
    while (*p == ' ' || *p == '\t') ++p;
    if (*p == '#' || *p == ';' || !*p) return false;
    const char* eq = std::strchr(p, '=');
    if (!eq) return false;
    const std::size_t kl = std::strlen(key);
    if (static_cast<std::size_t>(eq - p) < kl || std::strncmp(p, key, kl) != 0) return false;
    const char* kend = eq;
    while (kend > p && (kend[-1] == ' ' || kend[-1] == '\t')) --kend;
    if (static_cast<std::size_t>(kend - p) != kl) return false;
    *val = eq + 1;
    return true;
}

inline bool gateway_line_id(const std::string& line, char* out, std::size_t cap) noexcept {
    const char* v = nullptr;
    if (!line_key_is(line, "gateway", &v) || !v) return false;
    char id[32]{};
    if (std::sscanf(v, " %31s", id) != 1) return false;
    std::snprintf(out, cap, "%s", id);
    return true;
}

inline std::string format_gateway_line(const pitlane::GwSpec& s) {
    char line[512];
    std::snprintf(line, sizeof line, "gateway = %s %s %s %s %d %s%s%s", s.id, pitlane::gw_kind_name(s.kind),
                  s.adapter, s.acct, s.auto_start ? 1 : 0, s.env[0] ? s.env : "test", s.conf[0] ? " conf=" : "",
                  s.conf[0] ? s.conf : "");
    return std::string(line);
}

// Inserts or replaces one gateway row in place, keeping every comment and the
// order of the other rows stable. Row position is the shard slot, so callers
// must only append new ids; updates replace an existing row at its own line.
inline bool gateway_conf_upsert_text(std::string& text, const pitlane::GwSpec& spec, bool replace_existing,
                                     bool* replaced = nullptr) {
    if (replaced) *replaced = false;
    std::vector<std::string> lines;
    split_text_lines(text, lines);
    bool found = false;
    for (std::string& line : lines) {
        char id[32]{};
        if (!gateway_line_id(line, id, sizeof id) || std::strcmp(id, spec.id) != 0) continue;
        found = true;
        if (!replace_existing) return false;
        line = format_gateway_line(spec);
        break;
    }
    if (!found) lines.push_back(format_gateway_line(spec));
    if (replaced) *replaced = found;
    text = join_text_lines(lines);
    return true;
}

inline bool gateway_conf_upsert(const char* path, const pitlane::GwSpec& spec, bool replace_existing,
                                bool* replaced = nullptr) noexcept {
    std::string body;
    if (!read_file_text(path, body)) return false;
    if (!gateway_conf_upsert_text(body, spec, replace_existing, replaced)) return false;
    return write_file_atomic(path, body);
}

inline bool gateway_conf_remove_text(std::string& text, const char* id) {
    if (!id || !id[0]) return false;
    std::vector<std::string> lines;
    split_text_lines(text, lines);
    std::vector<std::string> keep;
    bool removed = false;
    for (const std::string& line : lines) {
        char gid[32]{};
        if (gateway_line_id(line, gid, sizeof gid) && std::strcmp(gid, id) == 0) {
            removed = true;
            continue;
        }
        keep.push_back(line);
    }
    if (!removed) return false;
    text = join_text_lines(keep);
    return true;
}

inline bool gateway_conf_remove(const char* path, const char* id) noexcept {
    std::string body;
    if (!read_file_text(path, body)) return false;
    if (!gateway_conf_remove_text(body, id)) return false;
    return write_file_atomic(path, body);
}

inline std::string format_account_line(const pitlane::AccountSpec& a) {
    char line[320];
    std::snprintf(line, sizeof line, "account = %s %s %s %s %lld %s", a.id, a.name, a.klass, a.ccy,
                  static_cast<long long>(a.cash), pitlane::acc_env_name(a.env));
    return std::string(line);
}

// Appends an account row while preserving existing lines. Existing account
// positions define the stable numeric account ids, so updates are in-place by
// id and removal is intentionally not offered here.
inline bool account_conf_upsert_text(std::string& text, const pitlane::AccountSpec& spec, bool replace_existing,
                                     bool* replaced = nullptr) {
    if (replaced) *replaced = false;
    std::vector<std::string> lines;
    split_text_lines(text, lines);
    bool found = false;
    for (std::string& line : lines) {
        const char* v = nullptr;
        if (!line_key_is(line, "account", &v) || !v) continue;
        char id[32]{};
        if (std::sscanf(v, " %31s", id) != 1 || std::strcmp(id, spec.id) != 0) continue;
        found = true;
        if (!replace_existing) return false;
        line = format_account_line(spec);
        break;
    }
    if (!found) lines.push_back(format_account_line(spec));
    if (replaced) *replaced = found;
    text = join_text_lines(lines);
    return true;
}

inline bool account_conf_upsert(const char* path, const pitlane::AccountSpec& spec, bool replace_existing,
                                bool* replaced = nullptr) noexcept {
    std::string body;
    if (!read_file_text(path, body)) return false;
    if (!account_conf_upsert_text(body, spec, replace_existing, replaced)) return false;
    return write_file_atomic(path, body);
}

inline bool conf_instrument_list_text(const std::string& text, std::vector<std::string>& out) {
    out.clear();
    std::vector<std::string> lines;
    split_text_lines(text, lines);
    for (const std::string& line : lines) {
        const char* v = nullptr;
        if (!line_key_is(line, "instruments", &v) || !v) continue;
        const char* p = v;
        while (*p) {
            while (*p == ' ' || *p == '\t' || *p == ',') ++p;
            if (!*p) break;
            const char* b = p;
            while (*p && *p != ',' && *p != ' ' && *p != '\t') ++p;
            if (p > b) out.emplace_back(b, static_cast<std::size_t>(p - b));
        }
        break;
    }
    return true;
}

inline bool conf_instrument_list(const char* path, std::vector<std::string>& out) noexcept {
    std::string body;
    if (!read_file_text(path, body)) return false;
    return conf_instrument_list_text(body, out);
}

inline bool conf_instrument_list_set_text(std::string& text, const std::vector<std::string>& codes) {
    std::vector<std::string> lines;
    split_text_lines(text, lines);
    std::string joined;
    for (std::size_t i = 0; i < codes.size(); ++i) {
        if (i) joined += ',';
        joined += codes[i];
    }
    std::string replacement = "instruments = " + joined;
    bool found = false;
    for (std::string& line : lines) {
        const char* v = nullptr;
        if (!line_key_is(line, "instruments", &v)) continue;
        line = replacement;
        found = true;
        break;
    }
    if (!found) lines.push_back(replacement);
    text = join_text_lines(lines);
    return true;
}

// Rewrites the `instruments =` line of the system conf and leaves every other
// line untouched, so a hot-added product keeps its stable numeric name.
inline bool conf_instrument_list_set(const char* path, const std::vector<std::string>& codes) noexcept {
    std::string body;
    if (!read_file_text(path, body)) return false;
    (void)conf_instrument_list_set_text(body, codes);
    return write_file_atomic(path, body);
}

inline bool instrument_name_of_line(const std::string& line, unsigned& name) noexcept {
    const char* v = nullptr;
    if (!line_key_is(line, "instrument", &v) || !v) return false;
    return std::sscanf(v, " %u", &name) == 1 && name > 0;
}

inline std::string format_instrument_line(unsigned name, const char* klass, const char* ccy, long long tick,
                                          long long mult, long long fee, long long lot, const char* gw) {
    char line[320];
    std::snprintf(line, sizeof line,
                  "instrument = %u %s %s %lld %lld 0 %lld lot=%lld min_qty=%lld gw=%s", name, klass, ccy, tick,
                  mult, fee, lot, lot, gw && gw[0] ? gw : "");
    return std::string(line);
}

inline bool instrument_conf_upsert_text(std::string& text, unsigned name, const std::string& line_text) {
    std::vector<std::string> lines;
    split_text_lines(text, lines);
    bool found = false;
    for (std::string& line : lines) {
        unsigned n = 0;
        if (!instrument_name_of_line(line, n) || n != name) continue;
        line = line_text;
        found = true;
        break;
    }
    if (!found) lines.push_back(line_text);
    text = join_text_lines(lines);
    return true;
}

inline bool instrument_conf_upsert(const char* path, unsigned name, const std::string& line_text) noexcept {
    std::string body;
    if (!read_file_text(path, body)) return false;
    (void)instrument_conf_upsert_text(body, name, line_text);
    return write_file_atomic(path, body);
}

inline int next_instrument_name_in_text(const std::string& text) {
    std::vector<std::string> lines;
    split_text_lines(text, lines);
    int max_n = 0;
    for (const std::string& line : lines) {
        unsigned n = 0;
        if (!instrument_name_of_line(line, n)) continue;
        if (static_cast<int>(n) > max_n) max_n = static_cast<int>(n);
    }
    return max_n + 1;
}

inline int next_instrument_name_on_disk(const char* instruments_conf) noexcept {
    std::string body;
    if (!read_file_text(instruments_conf, body)) return -1;
    return next_instrument_name_in_text(body);
}

struct GatewaySlice {
    std::vector<std::string> codes;
    std::vector<uint32_t> names;
};

inline bool gw_id_list_has(const char* list, const char* id) noexcept {
    if (!list || !id || !id[0]) return false;
    const char* p = list;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') ++p;
        if (!*p) break;
        const char* b = p;
        while (*p && *p != ',' && *p != ' ' && *p != '\t') ++p;
        const std::size_t n = static_cast<std::size_t>(p - b);
        if (std::strlen(id) == n && std::strncmp(id, b, n) == 0) return true;
    }
    return false;
}

inline bool gw_looks_like_stock(const char* code) noexcept {
    if (!code || !code[0]) return false;
    int n = 0;
    for (const char* p = code; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        ++n;
    }
    return n == 6;
}

// Reads the `gw=` binding of each instrument name from instruments.conf.
// Missing entries stay empty and fall back to adapter-type matching.
inline int load_instrument_gateway_map(const char* ops_conf, char out_gw[][24], int cap) noexcept {
    if (!out_gw || cap <= 0) return 0;
    for (int i = 0; i < cap; ++i) out_gw[i][0] = 0;
    char path[512];
    trading_ops::conf_sibling(ops_conf && ops_conf[0] ? ops_conf : "run/ops.conf", "instruments.conf", path,
                              sizeof path);
    std::FILE* f = std::fopen(path, "r");
    if (!f) return 0;
    char line[512];
    int got = 0;
    while (std::fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '#' || *p == '\n' || *p == '\r') continue;
        if (std::strncmp(p, "instrument", 10) != 0) continue;
        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        unsigned name = 0;
        if (std::sscanf(eq + 1, " %u", &name) != 1 || name == 0 || name > static_cast<unsigned>(cap)) continue;
        const char* g = std::strstr(eq + 1, "gw=");
        if (!g) continue;
        g += 3;
        std::size_t n = 0;
        while (g[n] && g[n] != ' ' && g[n] != '\t' && g[n] != '\r' && g[n] != '\n' && n + 1 < 24) ++n;
        if (n == 0) continue;
        std::memcpy(out_gw[name - 1], g, n);
        out_gw[name - 1][n] = 0;
        ++got;
    }
    std::fclose(f);
    return got;
}

// Which gateway owns instrument `name` (1-based). Returns empty when not bound.
inline void instrument_owner(const pitlane::GatewayRegistry& gwr, const char out_gw[][24], int cap, uint32_t name,
                             const char* code, char* out, std::size_t out_cap) noexcept {
    if (out && out_cap) out[0] = 0;
    if (name == 0 || !out || out_cap == 0) return;
    if (name <= static_cast<uint32_t>(cap) && out_gw[name - 1][0]) {
        std::snprintf(out, out_cap, "%s", out_gw[name - 1]);
        return;
    }
    // Legacy configs without gw=: bind stocks to an xtp gateway and everything
    // else to a ctp gateway when such a row exists; otherwise leave unbound so
    // the primary gateway keeps its historical scope.
    const bool stock = gw_looks_like_stock(code);
    for (int i = 0; i < gwr.count(); ++i) {
        const pitlane::GwSpec& s = gwr.spec(i);
        if (s.kind != pitlane::kGwTd) continue;
        if (stock != (std::strcmp(s.adapter, "xtp") == 0)) continue;
        std::snprintf(out, out_cap, "%s", s.id);
        return;
    }
}

// Builds the code/name slice belonging to one gateway row. A market-data role
// follows the adapter of its matching trading gateway (same adapter family).
inline bool gateway_instrument_slice(const pitlane::GatewayRegistry& gwr, const char out_gw[][24], int gw_cap,
                                     const pitlane::Account& base, int gw_index, GatewaySlice& out,
                                     std::string& err) {
    out = GatewaySlice{};
    if (gw_index < 0 || gw_index >= gwr.count()) {
        err = "gateway index out of range";
        return false;
    }
    const pitlane::GwSpec& self = gwr.spec(gw_index);
    const bool self_td = self.kind == pitlane::kGwTd;
    for (std::size_t i = 0; i < base.instruments.size(); ++i) {
        const uint32_t name = static_cast<uint32_t>(i + 1);
        char owner[24]{};
        instrument_owner(gwr, out_gw, gw_cap, name, base.instruments[i].c_str(), owner, sizeof owner);
        bool take = false;
        if (owner[0]) {
            if (std::strcmp(owner, self.id) == 0) {
                take = true;
            } else if (!self_td) {
                // MD gateway: take instruments whose trading gateway uses the
                // same venue adapter.
                const int oi = gwr.index_of(owner);
                if (oi >= 0 && gwr.spec(oi).kind == pitlane::kGwTd &&
                    std::strcmp(gwr.spec(oi).adapter, self.adapter) == 0) {
                    take = true;
                }
            }
        }
        if (!take) continue;
        out.codes.push_back(base.instruments[i]);
        out.names.push_back(name);
    }
    return true;
}

// Resolves gateway role context from gateways.conf/accounts.conf and the live
// system conf. `out` keeps the main work_dir/desk_path so the gateway attaches
// the shared desk, while adapter scratch/log paths are kept per gateway.
inline bool load_gateway_role_context(const pitlane::Account& base, const char* sys_conf, const char* ops_conf,
                                      const char* gw_id, pitlane::Account& out, char* adapter, std::size_t adapter_cap,
                                      char* adapter_conf, std::size_t adapter_conf_cap,
                                      pitlane::trading::AdapterCfg& acfg, int& gw_index, uint8_t& kind,
                                      uint32_t& acct_num, std::string& err) {
    if (!gw_id || !gw_id[0]) {
        err = "gateway role needs --gw-id";
        return false;
    }
    char gw_path[512];
    char acc_path[512];
    trading_ops::conf_sibling(ops_conf && ops_conf[0] ? ops_conf : "run/ops.conf", "gateways.conf", gw_path,
                              sizeof gw_path);
    trading_ops::conf_sibling(ops_conf && ops_conf[0] ? ops_conf : "run/ops.conf", "accounts.conf", acc_path,
                              sizeof acc_path);
    pitlane::GatewayRegistry gwr;
    if (!gwr.load(gw_path)) {
        err = std::string("load ") + gw_path + " failed";
        return false;
    }
    gw_index = gwr.index_of(gw_id);
    if (gw_index < 0) {
        err = std::string("gateway ") + gw_id + " not in " + gw_path;
        return false;
    }
    const pitlane::GwSpec& s = gwr.spec(gw_index);
    kind = s.kind;
    pitlane::AccountRegistry ar;
    const bool have_acc = ar.load(acc_path);
    acct_num = have_acc ? ar.resolve(s.acct) : 0;
    if (acct_num == 0) acct_num = static_cast<uint32_t>(std::strtoul(s.acct, nullptr, 10));
    if (acct_num == 0) {
        err = std::string("gateway ") + gw_id + " has no account";
        return false;
    }
    std::snprintf(adapter, adapter_cap, "%s", s.adapter[0] ? s.adapter : "");
    if (!adapter[0]) {
        err = std::string("gateway ") + gw_id + " has no adapter";
        return false;
    }
    if (s.conf[0]) {
        std::snprintf(adapter_conf, adapter_conf_cap, "%s", s.conf);
    } else {
        pitlane::trading::adapter_conf_default(sys_conf, adapter, adapter_conf, adapter_conf_cap);
    }
    if (!pitlane::trading::adapter_conf_common(adapter, adapter_conf, acfg, err)) return false;
    acfg.acct = static_cast<int>(acct_num);

    const pitlane::Account orig = base;
    char map_gw[256][24]{};
    const int map_cap = 256;
    (void)load_instrument_gateway_map(ops_conf, map_gw, map_cap);
    GatewaySlice slice;
    if (!gateway_instrument_slice(gwr, map_gw, map_cap, orig, gw_index, slice, err)) return false;
    out = orig;
    out.instruments = slice.codes;
    out.instrument_names = slice.names;
    out.dyn_name_base = 100u + static_cast<uint32_t>(gw_index) * 100u;
    // Keep the shared desk mapping path but isolate SDK scratch dirs and logs.
    out.flow_md_dir = orig.flow_md_dir;
    out.flow_td_dir = orig.flow_td_dir;
    if (!out.flow_md_dir.empty() && out.flow_md_dir.back() == '/') out.flow_md_dir.pop_back();
    out.flow_md_dir += "/";
    out.flow_md_dir += gw_id;
    out.log_path = orig.work_dir + "/wire-" + gw_id + ".log";
    return true;
}

inline std::size_t local_gateway_slot(const char* gw_id, const char* ops_conf) noexcept {
    char gw_path[512];
    trading_ops::conf_sibling(ops_conf && ops_conf[0] ? ops_conf : "run/ops.conf", "gateways.conf", gw_path,
                              sizeof gw_path);
    pitlane::GatewayRegistry gwr;
    if (!gwr.load(gw_path) || !gw_id) return 0;
    const int i = gwr.index_of(gw_id);
    return i < 0 ? 0 : static_cast<std::size_t>(i);
}

} // namespace trading_mp
