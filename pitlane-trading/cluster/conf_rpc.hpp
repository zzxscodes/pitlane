#pragma once

// Per-process configuration RPC between the console host and the host that
// owns a process.
//
// The console resolves a process row to the node that runs it and the exact
// config path that process reads. When the row is remote, the console cannot
// touch that path: the same relative path on the console host may name a
// different file, and writing it there would change the wrong deployment.
//
// Instead the console drops one request file in <work_dir>/conf-rpc. The
// consensus daemon on that host forwards it to the owning node over the
// cluster mesh; the daemon there writes or reads the path on its own
// filesystem, restarts the process through the shared command board, and sends
// the result back. The console polls for <work_dir>/conf-rpc/r-<seq>.
//
// The files are small, fixed-layout records so both sides agree without a
// parser. Only the process that owns the work directory writes here, so a
// regular temp + rename is enough.

#include "pitlane/net/frame.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace trading_conf {

// One file's worth of text. The console caps a save at 7 KB; this leaves room
// for a slightly larger hand-edited file while keeping the relay bounded.
inline constexpr int kTextCap = 12288;
inline constexpr int kPathCap = 512;
inline constexpr int kMsgCap = 96;

// Request operations.
enum : uint8_t {
    kSave = 1,     // write `path` with `text`
    kFetch = 2,    // read `path` (key=extra derives the adapter conf)
    kRestart = 3,  // restart the process through the owner's command board
};

// `key` selects which file of a process a request names, or which host-level
// configuration file a request with id "@host" names.
enum : uint8_t {
    kMain = 0,
    kExtra = 1,  // adapter conf derived from the system conf in `path`
    // Host-level keys for id "@host". The owning daemon resolves each key to a
    // fixed path on its own filesystem so a requester can never name an
    // arbitrary file.
    kHostSys = 8,
    kHostGateways = 9,
    kHostAccounts = 10,
    kHostInstruments = 11,
    kHostApps = 12,
    kHostRoles = 13,
};

inline bool host_conf_key(uint8_t key) noexcept { return key >= kHostSys && key <= kHostRoles; }
inline bool host_conf_id(const char* id) noexcept { return id && std::strncmp(id, "@host", 5) == 0; }

struct Req {
    char magic[4];
    uint8_t op;
    uint8_t key;
    uint8_t pad[2];
    uint32_t seq;
    uint32_t node;  // owning cluster node
    uint32_t total;
    uint32_t crc;
    char id[24];
    char path[kPathCap];
    uint32_t len;
    char text[kTextCap];
};

struct Rsp {
    char magic[4];
    uint32_t seq;
    uint8_t status;  // 0 ok, 1 error
    uint8_t pad[3];
    char msg[kMsgCap];
    char path[kPathCap];
    uint32_t len;
    char text[kTextCap];
};

inline constexpr char kReqMagic[4] = {'P', 'L', 'Q', '1'};
inline constexpr char kRspMagic[4] = {'P', 'L', 'R', '1'};

inline void rpc_dir(const char* work_dir, char* out, int cap) noexcept {
    if (!out || cap <= 0) return;
    out[0] = 0;
    if (!work_dir || !work_dir[0]) return;
    std::snprintf(out, static_cast<std::size_t>(cap), "%s/conf-rpc", work_dir);
}

inline void rpc_mkdir(const char* dir) noexcept {
    if (dir && dir[0]) (void)::mkdir(dir, 0755);
}

inline void req_path(const char* dir, uint32_t seq, char* out, int cap) noexcept {
    std::snprintf(out, static_cast<std::size_t>(cap), "%s/q-%u", dir, static_cast<unsigned>(seq));
}

inline void rsp_path(const char* dir, uint32_t seq, char* out, int cap) noexcept {
    std::snprintf(out, static_cast<std::size_t>(cap), "%s/r-%u", dir, static_cast<unsigned>(seq));
}

// Reads a whole file. Returns -1 when it cannot be opened; otherwise the byte
// count, which is capped at `cap` and marked truncated by the caller comparing
// against the file size.
inline int read_file(const char* path, char* out, int cap) noexcept {
    if (!out || cap <= 0) return -1;
    std::FILE* f = path && path[0] ? std::fopen(path, "rb") : nullptr;
    if (!f) return -1;
    const std::size_t n = std::fread(out, 1, static_cast<std::size_t>(cap), f);
    const bool more = std::fgetc(f) != EOF;
    std::fclose(f);
    return more ? cap : static_cast<int>(n);
}

// Writes through a sibling temp file so a reader never sees a half record.
inline bool write_file(const char* path, const void* data, int len) noexcept {
    if (!path || !path[0] || len < 0) return false;
    // Replacing the inode must not widen a credential file's permissions.
    struct stat st {};
    const bool have_mode = ::stat(path, &st) == 0;
    char tmp[600];
    std::snprintf(tmp, sizeof tmp, "%s.tmp", path);
    std::FILE* f = std::fopen(tmp, "wb");
    if (!f) return false;
    bool ok = len == 0 || std::fwrite(data, 1, static_cast<std::size_t>(len), f) ==
                               static_cast<std::size_t>(len);
    if (std::fclose(f) != 0) ok = false;
    if (ok && have_mode) (void)::chmod(tmp, st.st_mode & 07777);
    if (ok && std::rename(tmp, path) == 0) return true;
    std::remove(tmp);
    return false;
}

inline bool write_req(const char* dir, const Req& r) noexcept {
    char path[600];
    req_path(dir, r.seq, path, sizeof path);
    const bool ok = write_file(path, &r, static_cast<int>(sizeof r));
    // The record carries the full config text, including credentials.
    if (ok) (void)::chmod(path, 0600);
    return ok;
}

inline bool write_rsp(const char* dir, const Rsp& r) noexcept {
    char path[600];
    rsp_path(dir, r.seq, path, sizeof path);
    const bool ok = write_file(path, &r, static_cast<int>(sizeof r));
    if (ok) (void)::chmod(path, 0600);
    return ok;
}

inline uint32_t crc_of(const char* text, int len) noexcept {
    return len > 0 ? pitlane::net_crc32c(text, static_cast<std::size_t>(len)) : 0;
}

}  // namespace trading_conf
