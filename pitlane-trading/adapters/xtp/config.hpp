#pragma once

// XTP Pro 柜台自己的配置。系统 conf 只写 adapter = xtp 和 adapter_conf（可省），
// 资金账号、密码、认证 Key、交易/行情网关与股东账户都留在本适配器的 conf 文件里，
// 核心库不认识这些键。
//
// 默认路径：系统 conf 同目录下的 adapters/xtp.conf。示例见
// conf/adapters/xtp.conf.example。

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace pitlane {
namespace trading {

struct XtpCfg {
    std::string fund_account;  // 资金账号
    std::string password;      // 登录密码
    std::string auth_key;      // 认证 Key
    std::string td_ip;         // 交易网关地址
    int td_port{0};
    std::string md_ip;         // 行情网关地址
    int md_port{0};
    std::string sh_account;    // 上海股东账户（可省，默认主股卡）
    std::string sz_account;    // 深圳股东账户（可省，默认主股卡）
    std::string local_ip;      // 本地网卡地址（可省）
    std::string md_config;     // 行情配置文件，缺省取适配器 conf 同目录的 xtp_quote.ini
    int client_id{1};          // 交易客户端编号 1..24
    int md_client_id{2};       // 行情客户端编号，同一资金账号不能与交易重复
    int log_level{3};          // XTP_LOG_LEVEL_INFO
    int acct{1};
    bool recover_cancel_orphans{false};
    int recover_timeout_ms{15000};
    int recover_orphan_grace_ms{0};
    bool catalog{true};
};

namespace detail {

inline char* xtp_trim(char* s) noexcept {
    while (*s == ' ' || *s == '\t') ++s;
    if (!*s) return s;
    char* e = s + std::strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) --e;
    *e = 0;
    return s;
}

} // namespace detail

// 读 XTP 配置。文件打不开时返回 false 并写 err；未知键忽略。
inline bool xtp_conf_load(const char* path, XtpCfg& cfg, std::string& err) noexcept {
    err.clear();
    std::FILE* f = path && *path ? std::fopen(path, "rb") : nullptr;
    if (!f) {
        err = "open failed";
        return false;
    }
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        char* p = detail::xtp_trim(line);
        if (!*p || *p == '#' || *p == ';' || *p == '[') continue;
        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* key = detail::xtp_trim(p);
        char* val = detail::xtp_trim(eq + 1);
        if (std::strcmp(key, "fund_account") == 0) cfg.fund_account = val;
        else if (std::strcmp(key, "password") == 0) cfg.password = val;
        else if (std::strcmp(key, "auth_key") == 0) cfg.auth_key = val;
        else if (std::strcmp(key, "td_ip") == 0) cfg.td_ip = val;
        else if (std::strcmp(key, "md_ip") == 0) cfg.md_ip = val;
        else if (std::strcmp(key, "sh_account") == 0) cfg.sh_account = val;
        else if (std::strcmp(key, "sz_account") == 0) cfg.sz_account = val;
        else if (std::strcmp(key, "local_ip") == 0) cfg.local_ip = val;
        else if (std::strcmp(key, "md_config") == 0) cfg.md_config = val;
        else if (std::strcmp(key, "td_port") == 0) {
            const int v = std::atoi(val);
            if (v > 0 && v < 65536) cfg.td_port = v;
        } else if (std::strcmp(key, "md_port") == 0) {
            const int v = std::atoi(val);
            if (v > 0 && v < 65536) cfg.md_port = v;
        } else if (std::strcmp(key, "client_id") == 0) {
            const int v = std::atoi(val);
            if (v > 0 && v < 25) cfg.client_id = v;
        } else if (std::strcmp(key, "md_client_id") == 0) {
            const int v = std::atoi(val);
            if (v > 0 && v < 25) cfg.md_client_id = v;
        } else if (std::strcmp(key, "log_level") == 0) {
            const int v = std::atoi(val);
            if (v >= 0 && v <= 5) cfg.log_level = v;
        } else if (std::strcmp(key, "acct") == 0) {
            const int a = std::atoi(val);
            if (a > 0) cfg.acct = a;
        } else if (std::strcmp(key, "recover_cancel_orphans") == 0) cfg.recover_cancel_orphans = std::atoi(val) != 0;
        else if (std::strcmp(key, "recover_orphan_grace_ms") == 0) {
            const int ms = std::atoi(val);
            if (ms > 0) cfg.recover_orphan_grace_ms = ms;
        } else if (std::strcmp(key, "recover_timeout_ms") == 0) {
            const int ms = std::atoi(val);
            if (ms > 0) cfg.recover_timeout_ms = ms;
        } else if (std::strcmp(key, "catalog") == 0) cfg.catalog = std::atoi(val) != 0;
    }
    std::fclose(f);
    return true;
}

// PITLANE_XTP_PASSWORD / PITLANE_XTP_FUND_ACCOUNT / PITLANE_XTP_AUTH_KEY 覆盖配置。
inline void xtp_apply_env(XtpCfg& cfg) noexcept {
    if (const char* p = std::getenv("PITLANE_XTP_PASSWORD")) {
        if (*p) cfg.password = p;
    }
    if (const char* p = std::getenv("PITLANE_XTP_FUND_ACCOUNT")) {
        if (*p) cfg.fund_account = p;
    }
    if (const char* p = std::getenv("PITLANE_XTP_AUTH_KEY")) {
        if (*p) cfg.auth_key = p;
    }
}

// 返回第一个缺失的必填键，全部就绪时返回 nullptr。
inline const char* xtp_missing(const XtpCfg& cfg) noexcept {
    if (cfg.fund_account.empty()) return "fund_account";
    if (cfg.password.empty()) return "password";
    if (cfg.auth_key.empty()) return "auth_key";
    if (cfg.td_ip.empty()) return "td_ip";
    if (cfg.td_port <= 0) return "td_port";
    if (cfg.md_ip.empty()) return "md_ip";
    if (cfg.md_port <= 0) return "md_port";
    return nullptr;
}

// 行情配置文件缺省放在适配器 conf 同目录：xtp_quote.ini。
inline void xtp_md_config_path(const char* conf_path, const XtpCfg& cfg, char* out, std::size_t cap) noexcept {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!cfg.md_config.empty()) {
        std::snprintf(out, cap, "%s", cfg.md_config.c_str());
        return;
    }
    char dir[384];
    dir[0] = 0;
    if (conf_path && *conf_path) {
        const char* slash = std::strrchr(conf_path, '/');
        if (slash) {
            std::size_t n = static_cast<std::size_t>(slash - conf_path);
            if (n >= sizeof dir) n = sizeof(dir) - 1;
            std::memcpy(dir, conf_path, n);
            dir[n] = 0;
        }
    }
    if (dir[0]) std::snprintf(out, cap, "%s/xtp_quote.ini", dir);
    else std::snprintf(out, cap, "xtp_quote.ini");
}

} // namespace trading
} // namespace pitlane
