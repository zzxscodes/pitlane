// XTP Pro 股票适配器的工厂。角色层通过 adapters/registry.hpp 创建它，
// 不直接包含 XTP 头文件。

#include "config.hpp"
#include "md_engine.hpp"
#include "td_client.hpp"

#include "../registry.hpp"

#include <new>

namespace pitlane {
namespace trading {

bool xtp_conf_common(const char* conf_path, AdapterCfg& out, std::string& err) {
    XtpCfg cfg{};
    if (!xtp_conf_load(conf_path, cfg, err)) return false;
    xtp_apply_env(cfg);
    if (const char* miss = xtp_missing(cfg)) {
        err = std::string("missing ") + miss;
        return false;
    }
    out.adapter = "xtp";
    out.account = cfg.fund_account;
    out.acct = cfg.acct > 0 ? cfg.acct : 1;
    out.recover_cancel_orphans = cfg.recover_cancel_orphans;
    out.recover_timeout_ms = cfg.recover_timeout_ms;
    out.recover_orphan_grace_ms = cfg.recover_orphan_grace_ms;
    out.catalog = cfg.catalog;
    return true;
}

std::unique_ptr<LiveMd> xtp_make_md(const char* conf_path, const Account& acct, std::string& err) {
    XtpCfg cfg{};
    if (!xtp_conf_load(conf_path, cfg, err)) return nullptr;
    xtp_apply_env(cfg);
    if (const char* miss = xtp_missing(cfg)) {
        err = std::string("missing ") + miss;
        return nullptr;
    }
    char md_conf[512];
    xtp_md_config_path(conf_path, cfg, md_conf, sizeof md_conf);
    cfg.md_config = md_conf;
    auto* md = new (std::nothrow) XtpMdEngine(acct, cfg);
    if (!md) err = "out of memory";
    return std::unique_ptr<LiveMd>(md);
}

std::unique_ptr<LiveTd> xtp_make_td(const char* conf_path, const Account& acct, std::string& err) {
    XtpCfg cfg{};
    if (!xtp_conf_load(conf_path, cfg, err)) return nullptr;
    xtp_apply_env(cfg);
    if (const char* miss = xtp_missing(cfg)) {
        err = std::string("missing ") + miss;
        return nullptr;
    }
    auto* td = new (std::nothrow) XtpTdClient(acct, cfg);
    if (!td) err = "out of memory";
    return std::unique_ptr<LiveTd>(td);
}

}  // namespace trading
}  // namespace pitlane
