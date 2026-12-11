#pragma once

// 港股 FIX 会话配置。连接参数、CompID 等留在 QuickFIX 的 session cfg 里；
// 本文件只保存宿主需要的账号信息。

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace pitlane {
namespace trading {

struct FixCfg {
    std::string session_conf;  // QuickFIX session cfg；空则用 adapter conf 同目录的 fix_session.cfg
    std::string account;       // FIX Account / SenderSubID
    std::string broker_code{"CITICS"};
    std::string currency{"HKD"};
    int acct{1};
    bool recover_cancel_orphans{false};
    int recover_timeout_ms{15000};
    int recover_orphan_grace_ms{0};
    bool catalog{false};
};

namespace detail {
inline char* fix_trim(char* s) noexcept {
    while (*s == ' ' || *s == '\t') ++s;
    if (!*s) return s;
    char* e = s + std::strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) --e;
    *e = 0;
    return s;
}
}  // namespace detail

inline bool fix_conf_load(const char* path, FixCfg& cfg, std::string& err) noexcept {
    err.clear();
    std::FILE* f = path && *path ? std::fopen(path, "rb") : nullptr;
    if (!f) {
        err = "open failed";
        return false;
    }
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        char* p = detail::fix_trim(line);
        if (!*p || *p == '#' || *p == ';' || *p == '[') continue;
        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* key = detail::fix_trim(p);
        char* val = detail::fix_trim(eq + 1);
        if (std::strcmp(key, "session_conf") == 0) cfg.session_conf = val;
        else if (std::strcmp(key, "account") == 0) cfg.account = val;
        else if (std::strcmp(key, "broker_code") == 0) cfg.broker_code = val;
        else if (std::strcmp(key, "currency") == 0) cfg.currency = val;
        else if (std::strcmp(key, "acct") == 0) {
            const int a = std::atoi(val);
            if (a > 0) cfg.acct = a;
        }
        else if (std::strcmp(key, "recover_cancel_orphans") == 0) cfg.recover_cancel_orphans = std::atoi(val) != 0;
        else if (std::strcmp(key, "recover_orphan_grace_ms") == 0) {
            const int ms = std::atoi(val);
            if (ms > 0) cfg.recover_orphan_grace_ms = ms;
        }
        else if (std::strcmp(key, "recover_timeout_ms") == 0) {
            const int ms = std::atoi(val);
            if (ms > 0) cfg.recover_timeout_ms = ms;
        }
        else if (std::strcmp(key, "catalog") == 0) cfg.catalog = std::atoi(val) != 0;
    }
    std::fclose(f);
    if (cfg.account.empty()) cfg.account = "ZhongLiangTouKaiMan";
    return true;
}

inline void fix_apply_env(FixCfg& cfg) noexcept {
    if (const char* p = std::getenv("PITLANE_FIX_ACCOUNT")) {
        if (*p) cfg.account = p;
    }
}

inline const char* fix_missing(const FixCfg&) noexcept { return nullptr; }

}  // namespace trading
}  // namespace pitlane
