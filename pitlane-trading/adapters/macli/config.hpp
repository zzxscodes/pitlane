#pragma once

// 金证 maCli 股票柜台配置。系统 conf 只写 adapter = macli，连接参数、账号、
// 认证数据和行情主题都留在 adapters/macli.conf 里。

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace pitlane {
namespace trading {

struct MacliCfg {
    // 交易/行情前置
    std::string server_ip;
    int server_port{0};
    std::string md_ip;
    int md_port{0};
    // 渠道与登录
    std::string channel{"0"};
    std::string account;
    std::string auth_data;
    std::string mark_info{"pitlane"};
    // 行情订阅：主题名和过滤条件由柜台配置给出。
    std::string md_topic{"MKT"};
    std::string md_filter;
    int md_channel{' '};

    int acct{1};
    bool recover_cancel_orphans{false};
    int recover_timeout_ms{15000};
    int recover_orphan_grace_ms{0};
    bool catalog{false};

    // 交易板块：登录回报会覆盖，配置只作为兜底。
    std::string stkbd_sh{"10"};
    std::string stkbd_sz{"00"};
};

namespace detail {
inline char* macli_trim(char* s) noexcept {
    while (*s == ' ' || *s == '\t') ++s;
    if (!*s) return s;
    char* e = s + std::strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) --e;
    *e = 0;
    return s;
}
}  // namespace detail

inline bool macli_conf_load(const char* path, MacliCfg& cfg, std::string& err) noexcept {
    err.clear();
    std::FILE* f = path && *path ? std::fopen(path, "rb") : nullptr;
    if (!f) {
        err = "open failed";
        return false;
    }
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        char* p = detail::macli_trim(line);
        if (!*p || *p == '#' || *p == ';' || *p == '[') continue;
        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* key = detail::macli_trim(p);
        char* val = detail::macli_trim(eq + 1);
        if (std::strcmp(key, "server_ip") == 0) cfg.server_ip = val;
        else if (std::strcmp(key, "server_port") == 0) cfg.server_port = std::atoi(val);
        else if (std::strcmp(key, "md_ip") == 0) cfg.md_ip = val;
        else if (std::strcmp(key, "md_port") == 0) cfg.md_port = std::atoi(val);
        else if (std::strcmp(key, "channel") == 0) cfg.channel = val;
        else if (std::strcmp(key, "account") == 0) cfg.account = val;
        else if (std::strcmp(key, "auth_data") == 0) cfg.auth_data = val;
        else if (std::strcmp(key, "mark_info") == 0) cfg.mark_info = val;
        else if (std::strcmp(key, "md_topic") == 0) cfg.md_topic = val;
        else if (std::strcmp(key, "md_filter") == 0) cfg.md_filter = val;
        else if (std::strcmp(key, "md_channel") == 0) cfg.md_channel = val[0] ? val[0] : ' ';
        else if (std::strcmp(key, "stkbd_sh") == 0) cfg.stkbd_sh = val;
        else if (std::strcmp(key, "stkbd_sz") == 0) cfg.stkbd_sz = val;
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
    if (cfg.md_ip.empty()) cfg.md_ip = cfg.server_ip;
    if (cfg.md_port == 0) cfg.md_port = cfg.server_port;
    return true;
}

inline void macli_apply_env(MacliCfg& cfg) noexcept {
    if (const char* p = std::getenv("PITLANE_MACLI_AUTH")) {
        if (*p) cfg.auth_data = p;
    }
    if (const char* p = std::getenv("PITLANE_MACLI_ACCOUNT")) {
        if (*p) cfg.account = p;
    }
}

inline const char* macli_missing(const MacliCfg& cfg) noexcept {
    if (cfg.server_ip.empty()) return "server_ip";
    if (cfg.server_port <= 0) return "server_port";
    if (cfg.account.empty()) return "account";
    if (cfg.auth_data.empty()) return "auth_data";
    return nullptr;
}

}  // namespace trading
}  // namespace pitlane
