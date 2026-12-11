// FIX 港股适配器工厂。

#include "config.hpp"
#include "md_engine.hpp"
#include "td_client.hpp"

#include "../registry.hpp"

#include <cstring>
#include <new>

namespace pitlane {
namespace trading {

bool fix_conf_common(const char* conf_path, AdapterCfg& out, std::string& err) {
    FixCfg cfg{};
    if (!fix_conf_load(conf_path, cfg, err)) return false;
    fix_apply_env(cfg);
    out.adapter = "fix";
    out.account = cfg.account;
    out.acct = cfg.acct > 0 ? cfg.acct : 1;
    out.recover_cancel_orphans = cfg.recover_cancel_orphans;
    out.recover_timeout_ms = cfg.recover_timeout_ms;
    out.recover_orphan_grace_ms = cfg.recover_orphan_grace_ms;
    out.catalog = cfg.catalog;
    return true;
}

namespace {
void resolve_session(const char* conf_path, FixCfg& cfg) {
    if (!cfg.session_conf.empty()) return;
    std::string dir;
    if (conf_path) {
        const char* slash = std::strrchr(conf_path, '/');
        if (slash) dir.assign(conf_path, static_cast<std::size_t>(slash - conf_path));
    }
    cfg.session_conf = dir.empty() ? "fix_session.cfg" : dir + "/fix_session.cfg";
}
}  // namespace

std::unique_ptr<LiveMd> fix_make_md(const char* conf_path, const Account& acct, std::string& err) {
    FixCfg cfg{};
    if (!fix_conf_load(conf_path, cfg, err)) return nullptr;
    resolve_session(conf_path, cfg);
    auto* md = new (std::nothrow) FixMdEngine(acct, cfg.session_conf.c_str());
    if (!md) err = "out of memory";
    return std::unique_ptr<LiveMd>(md);
}

std::unique_ptr<LiveTd> fix_make_td(const char* conf_path, const Account& acct, std::string& err) {
    FixCfg cfg{};
    if (!fix_conf_load(conf_path, cfg, err)) return nullptr;
    resolve_session(conf_path, cfg);
    auto* td = new (std::nothrow) FixTdClient(acct, cfg);
    if (!td) err = "out of memory";
    return std::unique_ptr<LiveTd>(td);
}

}  // namespace trading
}  // namespace pitlane
