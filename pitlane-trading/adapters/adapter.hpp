#pragma once

// Adapter selection and configuration location. The trading system knows
// adapters only by name; each adapter's implementation lives under
// adapters/<name>/ and its own connection parameters/credentials live in its
// own conf file.
//
// Adding an adapter:
//   1. implement the market-data/trading callbacks under adapters/<name>/ and
//      add a config.hpp that parses that venue's own keys;
//   2. register it in adapters/registry.cpp (adapter_registered / factories)
//      and expose its display name in adapter_names;
//   3. set `adapter = <name>` in the system conf. The adapter conf defaults to
//      adapters/<name>.conf next to the system conf; override with
//      `adapter_conf = FILE`.
// The host only reads adapter / adapter_conf and never interprets venue-private
// keys. An adapter that was not built in is rejected at startup with the list
// of available names; there is no silent fallback.

#include <cstddef>
#include <cstdio>
#include <cstring>

namespace pitlane {
namespace trading {

// Host-side virtual adapters: no broker session and no adapter conf file, used
// offline for paper/replay runs of the same protocol. A cross-host role can
// therefore run the same deployment shape without a live venue.
inline bool adapter_virtual(const char* name) noexcept {
    if (name == nullptr) return false;
    return std::strcmp(name, "paper") == 0 || std::strcmp(name, "tape") == 0;
}

// Default location of an adapter's conf: adapters/<name>.conf under the same
// directory as the system conf. A system conf without a directory prefix
// resolves to adapters/<name>.conf under the current working directory.
inline void adapter_conf_default(const char* system_conf, const char* name, char* out, std::size_t cap) noexcept {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!name || !*name) return;
    char dir[384];
    dir[0] = '\0';
    if (system_conf && *system_conf) {
        const char* slash = std::strrchr(system_conf, '/');
        if (slash) {
            std::size_t n = static_cast<std::size_t>(slash - system_conf);
            if (n >= sizeof dir) n = sizeof dir - 1;
            std::memcpy(dir, system_conf, n);
            dir[n] = '\0';
        }
    }
    if (dir[0]) std::snprintf(out, cap, "%s/adapters/%s.conf", dir, name);
    else std::snprintf(out, cap, "adapters/%s.conf", name);
}

namespace detail {

// Parse `key = value`, trimming whitespace and trailing comments; on a match
// copy the value into out.
inline bool adapter_kv(const char* line, const char* key, char* out, std::size_t cap) noexcept {
    if (!line || !key || !out || cap == 0) return false;
    const char* p = line;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p == '#' || *p == ';' || *p == '[' || !*p) return false;
    const std::size_t n = std::strlen(key);
    if (std::strncmp(p, key, n) != 0) return false;
    p += n;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p != '=') return false;
    ++p;
    while (*p == ' ' || *p == '\t') ++p;
    const char* end = p;
    while (*end && *end != '#' && *end != '\r' && *end != '\n') ++end;
    while (end > p && (end[-1] == ' ' || end[-1] == '\t')) --end;
    const std::size_t len = static_cast<std::size_t>(end - p);
    if (len == 0) return false;
    const std::size_t w = len < cap - 1 ? len : cap - 1;
    std::memcpy(out, p, w);
    out[w] = '\0';
    return true;
}

} // namespace detail

// Read `adapter` (and optional `adapter_conf`) from the system conf. conf_out
// may be null; when `adapter_conf` is absent it stays empty and the caller
// fills it with adapter_conf_default. When `adapter` is absent, a paper-mode
// conf resolves to the host-side `paper` adapter; a live conf must name one.
inline void adapter_read_conf(const char* path, char* out, std::size_t cap, char* conf_out = nullptr,
                              std::size_t conf_cap = 0) noexcept {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (conf_out && conf_cap > 0) conf_out[0] = '\0';
    char mode[16]{};
    std::FILE* f = path ? std::fopen(path, "rb") : nullptr;
    if (!f) return;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        if (detail::adapter_kv(line, "adapter", out, cap)) continue;
        if (detail::adapter_kv(line, "mode", mode, sizeof mode)) continue;
        if (conf_out && conf_cap > 0) detail::adapter_kv(line, "adapter_conf", conf_out, conf_cap);
    }
    std::fclose(f);
    if (!out[0] && std::strcmp(mode, "paper") == 0) std::snprintf(out, cap, "paper");
}

} // namespace trading
} // namespace pitlane
