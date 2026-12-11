// 股票期权适配器工厂。实现复用 adapters/ctp 的源码：期权 SDK 只是把同样的
// 类与结构体放进 namespace ctp_sopt，构建时通过强制包含和类名改写生成
// CtpOptionMdEngine / CtpOptionTdClient。

#include "../ctp/config.hpp"
#include "../ctp/md_engine.hpp"
#include "../ctp/td_client.hpp"

#include "../registry.hpp"

#include <new>

namespace pitlane {
namespace trading {

bool sopt_conf_common(const char* conf_path, AdapterCfg& out, std::string& err) {
    CtpCfg cfg{};
    if (!ctp_conf_load(conf_path, cfg, err)) return false;
    ctp_apply_env(cfg);
    if (const char* miss = ctp_missing(cfg)) {
        err = std::string("missing ") + miss;
        return false;
    }
    out.adapter = "ctp_sopt";
    out.account = cfg.investor_id;
    out.acct = cfg.acct > 0 ? cfg.acct : 1;
    out.recover_cancel_orphans = cfg.recover_cancel_orphans;
    out.recover_timeout_ms = cfg.recover_timeout_ms;
    out.recover_orphan_grace_ms = cfg.recover_orphan_grace_ms;
    out.catalog = cfg.catalog;
    return true;
}

std::unique_ptr<LiveMd> sopt_make_md(const char* conf_path, const Account& acct, std::string& err) {
    CtpCfg cfg{};
    if (!ctp_conf_load(conf_path, cfg, err)) return nullptr;
    ctp_apply_env(cfg);
    auto* md = new (std::nothrow) CtpMdEngine(acct, cfg);
    if (!md) err = "out of memory";
    return std::unique_ptr<LiveMd>(md);
}

std::unique_ptr<LiveTd> sopt_make_td(const char* conf_path, const Account& acct, std::string& err) {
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
