// 金证 maCli 股票适配器工厂。

#include "config.hpp"
#include "md_engine.hpp"
#include "td_client.hpp"

#include "../registry.hpp"

#include <new>

namespace pitlane {
namespace trading {

bool macli_conf_common(const char* conf_path, AdapterCfg& out, std::string& err) {
    MacliCfg cfg{};
    if (!macli_conf_load(conf_path, cfg, err)) return false;
    macli_apply_env(cfg);
    if (const char* miss = macli_missing(cfg)) {
        err = std::string("missing ") + miss;
        return false;
    }
    out.adapter = "macli";
    out.account = cfg.account;
    out.acct = cfg.acct > 0 ? cfg.acct : 1;
    out.recover_cancel_orphans = cfg.recover_cancel_orphans;
    out.recover_timeout_ms = cfg.recover_timeout_ms;
    out.recover_orphan_grace_ms = cfg.recover_orphan_grace_ms;
    out.catalog = cfg.catalog;
    return true;
}

std::unique_ptr<LiveMd> macli_make_md(const char* conf_path, const Account& acct, std::string& err) {
    MacliCfg cfg{};
    if (!macli_conf_load(conf_path, cfg, err)) return nullptr;
    macli_apply_env(cfg);
    auto* md = new (std::nothrow) MacliMdEngine(acct, cfg);
    if (!md) err = "out of memory";
    return std::unique_ptr<LiveMd>(md);
}

std::unique_ptr<LiveTd> macli_make_td(const char* conf_path, const Account& acct, std::string& err) {
    MacliCfg cfg{};
    if (!macli_conf_load(conf_path, cfg, err)) return nullptr;
    macli_apply_env(cfg);
    if (const char* miss = macli_missing(cfg)) {
        err = std::string("missing ") + miss;
        return nullptr;
    }
    auto* td = new (std::nothrow) MacliTdClient(acct, cfg);
    if (!td) err = "out of memory";
    return std::unique_ptr<LiveTd>(td);
}

}  // namespace trading
}  // namespace pitlane
