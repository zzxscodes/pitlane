#pragma once

// Per-host role manifest for a consensus cluster node.
//
// One manifest lives in every node's work directory (default
// <work_dir>/cluster_roles.conf). The consensus daemon on that host watches it
// and owns the listed roles as child processes, so a role can be added, changed,
// stopped, started or removed at runtime by editing one small file (the console
// does this through the host config RPC). A host without a manifest keeps the
// historical manual launch path: the daemon bridges the desk and does not spawn
// anything.
//
//   role = <role> [gw=<gateway-id>] [seat=N] [name=<name>] [auto=0|1]
//                  [args="--web 8080 ..."] [params="K=V;K=V"]
//
// `gw=` names a gateways.conf row and is how md/td/collector processes are
// keyed: the gateway id is both the shared-board row and the command name.
// `name=` overrides the role name for other processes; by default a strategy
// seat is strat<N> and every other role uses its role name. `auto=0` creates
// the process in the stopped state until the console starts it.

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

namespace trading_cluster {

inline constexpr int kRolesMax = 64;

struct RoleSpec {
    char role[16]{};
    char gw[24]{};
    int seat{0};
    char name[24]{};
    char args[192]{};
    char params[192]{};
    bool auto_start{true};
    bool enabled{true};
};

inline bool role_is_gateway(const RoleSpec& s) noexcept {
    return std::strcmp(s.role, "md") == 0 || std::strcmp(s.role, "td") == 0 ||
           std::strcmp(s.role, "collector") == 0;
}

inline bool role_keyed_by_gateway(const RoleSpec& s) noexcept {
    return role_is_gateway(s) && s.gw[0] != 0;
}

// Stable key used to match one manifest row across reloads and edits.
inline void role_spec_key(const RoleSpec& s, char* out, int cap) noexcept {
    if (!out || cap <= 0) return;
    if (role_keyed_by_gateway(s)) {
        std::snprintf(out, static_cast<std::size_t>(cap), "%s", s.gw);
    } else if (s.name[0]) {
        std::snprintf(out, static_cast<std::size_t>(cap), "%s", s.name);
    } else if (std::strcmp(s.role, "strat") == 0) {
        std::snprintf(out, static_cast<std::size_t>(cap), "strat%d", s.seat);
    } else {
        std::snprintf(out, static_cast<std::size_t>(cap), "%s", s.role);
    }
}

// Name of the shared-board row and command for a process on node N. A gateway
// keyed row uses the gateway id directly (gateway ids are unique across the
// cluster); a node above zero appends @N to other roles so two hosts can run
// the same role without colliding in the shared board.
inline void role_runtime_name(const RoleSpec& s, int node, char* out, int cap) noexcept {
    if (!out || cap <= 0) return;
    char base[32]{};
    if (role_keyed_by_gateway(s)) {
        std::snprintf(out, static_cast<std::size_t>(cap), "%s", s.gw);
        return;
    }
    if (s.name[0]) {
        std::snprintf(base, sizeof base, "%s", s.name);
    } else if (std::strcmp(s.role, "strat") == 0) {
        std::snprintf(base, sizeof base, "strat%d", s.seat);
    } else {
        std::snprintf(base, sizeof base, "%s", s.role);
    }
    if (node > 0) {
        std::snprintf(out, static_cast<std::size_t>(cap), "%s@%d", base, node);
    } else {
        std::snprintf(out, static_cast<std::size_t>(cap), "%s", base);
    }
}

inline bool role_same_identity(const RoleSpec& a, const RoleSpec& b) noexcept {
    char ka[32]{};
    char kb[32]{};
    role_spec_key(a, ka, sizeof ka);
    role_spec_key(b, kb, sizeof kb);
    return std::strcmp(ka, kb) == 0 && std::strcmp(a.role, b.role) == 0;
}

inline bool role_same_launch(const RoleSpec& a, const RoleSpec& b) noexcept {
    return role_same_identity(a, b) && a.seat == b.seat && std::strcmp(a.gw, b.gw) == 0 &&
           std::strcmp(a.name, b.name) == 0 && std::strcmp(a.args, b.args) == 0 &&
           std::strcmp(a.params, b.params) == 0 && a.auto_start == b.auto_start && a.enabled == b.enabled;
}

namespace roles_detail {

inline std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

inline void tokenize(const char* text, std::vector<std::string>& out) {
    out.clear();
    if (!text) return;
    const char* p = text;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        if (!*p) break;
        std::string tok;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
            if (*p == '"' || *p == '\'') {
                const char q = *p++;
                while (*p && *p != q) {
                    if (*p == '\\' && p[1]) ++p;
                    tok.push_back(*p++);
                }
                if (*p == q) ++p;
            } else {
                tok.push_back(*p++);
            }
        }
        out.push_back(std::move(tok));
    }
}

inline void copy_field(char* dst, std::size_t cap, const std::string& v) noexcept {
    if (!dst || cap == 0) return;
    std::snprintf(dst, cap, "%s", v.c_str());
}

inline std::string quoted(const char* value) {
    std::string out;
    bool need = false;
    for (const char* p = value; p && *p; ++p) {
        if (*p == ' ' || *p == '\t' || *p == '"' || *p == '\'') need = true;
    }
    if (!need) return value ? value : "";
    out.push_back('"');
    for (const char* p = value; p && *p; ++p) {
        if (*p == '"' || *p == '\\') out.push_back('\\');
        out.push_back(*p);
    }
    out.push_back('"');
    return out;
}

}  // namespace roles_detail

inline std::string format_role_line(const RoleSpec& s) {
    using namespace roles_detail;
    std::string line = "role = ";
    line += s.role;
    if (s.gw[0]) line += " gw=" + std::string(s.gw);
    if (std::strcmp(s.role, "strat") == 0) line += " seat=" + std::to_string(s.seat);
    if (s.name[0]) line += " name=" + std::string(s.name);
    if (!s.auto_start) line += " auto=0";
    if (!s.enabled) line += " enabled=0";
    if (s.args[0]) line += " args=" + quoted(s.args);
    if (s.params[0]) line += " params=" + quoted(s.params);
    return line;
}

inline bool roles_conf_parse(const std::string& text, std::vector<RoleSpec>& out) {
    out.clear();
    std::size_t pos = 0;
    while (pos < text.size() && static_cast<int>(out.size()) < kRolesMax) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = roles_detail::trim(text.substr(pos, end - pos));
        pos = end < text.size() ? end + 1 : text.size();
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        if (roles_detail::trim(line.substr(0, eq)) != "role") continue;
        const std::string value = line.substr(eq + 1);
        std::vector<std::string> toks;
        roles_detail::tokenize(value.c_str(), toks);
        if (toks.empty()) continue;
        RoleSpec s{};
        roles_detail::copy_field(s.role, sizeof s.role, toks[0]);
        if (!s.role[0]) continue;
        for (std::size_t i = 1; i < toks.size(); ++i) {
            const std::string& tok = toks[i];
            const std::size_t k = tok.find('=');
            if (k == std::string::npos) continue;
            const std::string key = tok.substr(0, k);
            const std::string val = tok.substr(k + 1);
            if (key == "gw" || key == "gw-id") roles_detail::copy_field(s.gw, sizeof s.gw, val);
            else if (key == "name") roles_detail::copy_field(s.name, sizeof s.name, val);
            else if (key == "seat") s.seat = std::atoi(val.c_str());
            else if (key == "args") roles_detail::copy_field(s.args, sizeof s.args, val);
            else if (key == "params") roles_detail::copy_field(s.params, sizeof s.params, val);
            else if (key == "auto") s.auto_start = !(val == "0" || val == "false" || val == "off");
            else if (key == "enabled") s.enabled = !(val == "0" || val == "false" || val == "off");
        }
        if (std::strcmp(s.role, "md") != 0 && std::strcmp(s.role, "td") != 0 &&
            std::strcmp(s.role, "engine") != 0 && std::strcmp(s.role, "strat") != 0 &&
            std::strcmp(s.role, "signal") != 0 && std::strcmp(s.role, "collector") != 0 &&
            std::strcmp(s.role, "collector-host") != 0 && std::strcmp(s.role, "app-host") != 0)
            continue;
        out.push_back(s);
    }
    return true;
}

// Reads the manifest file. A missing file is an empty manifest rather than an
// error, so a host that has never used the daemon spawner still starts cleanly.
inline bool roles_conf_load_text(const char* path, std::string& out_text, std::vector<RoleSpec>& out) {
    out.clear();
    out_text.clear();
    std::FILE* f = path && path[0] ? std::fopen(path, "rb") : nullptr;
    if (!f) return false;
    char buf[2048];
    for (;;) {
        const std::size_t n = std::fread(buf, 1, sizeof buf, f);
        if (n == 0) break;
        out_text.append(buf, n);
    }
    std::fclose(f);
    return roles_conf_parse(out_text, out);
}

inline bool roles_conf_save_text(const char* path, const std::string& text) {
    if (!path || !path[0]) return false;
    char tmp[700];
    std::snprintf(tmp, sizeof tmp, "%s.tmp.%ld", path, static_cast<long>(::getpid()));
    std::FILE* f = std::fopen(tmp, "wb");
    if (!f) return false;
    bool ok = text.empty() || std::fwrite(text.data(), 1, text.size(), f) == text.size();
    if (std::fclose(f) != 0) ok = false;
    if (ok && std::rename(tmp, path) == 0) return true;
    std::remove(tmp);
    return false;
}

// Inserts or replaces one manifest row. Returns false only when the table is
// full. `replaced` reports whether an existing row was rewritten.
inline bool roles_conf_upsert_text(std::string& text, const RoleSpec& spec, bool replace_existing,
                                   bool* replaced = nullptr) {
    if (replaced) *replaced = false;
    std::vector<std::string> lines;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        lines.push_back(text.substr(pos, end - pos));
        pos = end < text.size() ? end + 1 : text.size();
    }
    int count = 0;
    for (std::string& line : lines) {
        const std::string t = roles_detail::trim(line);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;
        std::vector<RoleSpec> one;
        if (!roles_conf_parse(t, one) || one.empty()) continue;
        ++count;
        if (!role_same_identity(one[0], spec)) continue;
        if (!replace_existing) return false;
        line = format_role_line(spec);
        if (replaced) *replaced = true;
        text.clear();
        for (const std::string& l : lines) {
            text += l;
            text += '\n';
        }
        return true;
    }
    if (count >= kRolesMax) return false;
    if (!lines.empty() && !lines.back().empty()) lines.push_back("");
    lines.push_back(format_role_line(spec));
    text.clear();
    for (const std::string& line : lines) {
        text += line;
        text += '\n';
    }
    return true;
}

inline bool roles_conf_remove_text(std::string& text, const char* key, bool* removed = nullptr) {
    if (removed) *removed = false;
    if (!key || !key[0]) return false;
    std::vector<std::string> keep;
    std::size_t pos = 0;
    bool any = false;
    while (pos < text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end < text.size() ? end + 1 : text.size();
        const std::string t = roles_detail::trim(line);
        if (!t.empty() && t[0] != '#' && t[0] != ';') {
            std::vector<RoleSpec> one;
            if (roles_conf_parse(t, one) && !one.empty()) {
                char k[32]{};
                role_spec_key(one[0], k, sizeof k);
                if (std::strcmp(k, key) == 0 || std::strcmp(one[0].gw, key) == 0) {
                    any = true;
                    if (removed) *removed = true;
                    continue;
                }
            }
        }
        keep.push_back(line);
    }
    if (!any) return false;
    text.clear();
    for (const std::string& line : keep) {
        text += line;
        text += '\n';
    }
    return true;
}

}  // namespace trading_cluster
