// CTP 期货适配器的工厂。角色层通过 adapters/registry.hpp 创建它，
// 不直接包含 CTP 头文件。

#include "config.hpp"
#include "md_engine.hpp"
#include "td_client.hpp"

#include "../registry.hpp"

#include <new>

namespace pitlane {
namespace trading {

bool ctp_conf_common(const char* conf_path, AdapterCfg& out, std::string& err) {
    CtpCfg cfg{};
    if (!ctp_conf_load(conf_path, cfg, err)) return false;
    ctp_apply_env(cfg);
    if (const char* miss = ctp_missing(cfg)) {
        err = std::string("missing ") + miss;
        return false;
    }
    out.adapter = "ctp";
    out.account = cfg.investor_id;
    out.acct = cfg.acct > 0 ? cfg.acct : 1;
    out.recover_cancel_orphans = cfg.recover_cancel_orphans;
    out.recover_timeout_ms = cfg.recover_timeout_ms;
    out.recover_orphan_grace_ms = cfg.recover_orphan_grace_ms;
    out.catalog = cfg.catalog;
    return true;
}

std::unique_ptr<LiveMd> ctp_make_md(const char* conf_path, const Account& acct, std::string& err) {
    CtpCfg cfg{};
    if (!ctp_conf_load(conf_path, cfg, err)) return nullptr;
    ctp_apply_env(cfg);
    auto* md = new (std::nothrow) CtpMdEngine(acct, cfg);
    if (!md) err = "out of memory";
    return std::unique_ptr<LiveMd>(md);
}

std::unique_ptr<LiveTd> ctp_make_td(const char* conf_path, const Account& acct, std::string& err) {
    CtpCfg cfg{};
    if (!ctp_conf_load(conf_path, cfg, err)) return nullptr;
    ctp_apply_env(cfg);
    if (const char* miss = ctp_missing(cfg)) {
        err = std::string("missing ") + miss;
        return nullptr;
    }
    auto* td = new (std::nothrow) CtpTdClient(acct, cfg);
    if (!td) err = "out of memory";
    return std::unique_ptr<LiveTd>(td);
}

}  // namespace trading
}  // namespace pitlane
