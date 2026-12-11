// 适配器工厂分派。每个适配器在自己的 factory.cpp 里实现同名函数；
// 未编入二进制的适配器在这里被拒绝，不会静默回退到 CTP。

#include "registry.hpp"

#include "adapter.hpp"

#include <cstring>

namespace pitlane {
namespace trading {

bool ctp_conf_common(const char* conf_path, AdapterCfg& out, std::string& err);
std::unique_ptr<LiveMd> ctp_make_md(const char* conf_path, const Account& acct, std::string& err);
std::unique_ptr<LiveTd> ctp_make_td(const char* conf_path, const Account& acct, std::string& err);

#ifdef PITLANE_TRADING_HAVE_OPTION
bool sopt_conf_common(const char* conf_path, AdapterCfg& out, std::string& err);
std::unique_ptr<LiveMd> sopt_make_md(const char* conf_path, const Account& acct, std::string& err);
std::unique_ptr<LiveTd> sopt_make_td(const char* conf_path, const Account& acct, std::string& err);
#endif
#ifdef PITLANE_TRADING_HAVE_MACLI
bool macli_conf_common(const char* conf_path, AdapterCfg& out, std::string& err);
std::unique_ptr<LiveMd> macli_make_md(const char* conf_path, const Account& acct, std::string& err);
std::unique_ptr<LiveTd> macli_make_td(const char* conf_path, const Account& acct, std::string& err);
#endif
#ifdef PITLANE_TRADING_HAVE_FIX
bool fix_conf_common(const char* conf_path, AdapterCfg& out, std::string& err);
std::unique_ptr<LiveMd> fix_make_md(const char* conf_path, const Account& acct, std::string& err);
std::unique_ptr<LiveTd> fix_make_td(const char* conf_path, const Account& acct, std::string& err);
#endif

bool adapter_conf_common(const char* adapter, const char* conf_path, AdapterCfg& out, std::string& err) {
    err.clear();
    out = AdapterCfg{};
    if (!adapter || !*adapter) adapter = kDefaultAdapter;
    out.adapter = adapter;
    if (std::strcmp(adapter, "paper") == 0 || std::strcmp(adapter, "tape") == 0) return true;
    if (std::strcmp(adapter, "ctp") == 0) return ctp_conf_common(conf_path, out, err);
#ifdef PITLANE_TRADING_HAVE_OPTION
    if (std::strcmp(adapter, "ctp_sopt") == 0) return sopt_conf_common(conf_path, out, err);
#endif
#ifdef PITLANE_TRADING_HAVE_MACLI
    if (std::strcmp(adapter, "macli") == 0) return macli_conf_common(conf_path, out, err);
#endif
#ifdef PITLANE_TRADING_HAVE_FIX
    if (std::strcmp(adapter, "fix") == 0) return fix_conf_common(conf_path, out, err);
#endif
    err = std::string("adapter ") + adapter + " is not built in";
    return false;
}

std::unique_ptr<LiveMd> adapter_make_md(const char* adapter, const char* conf_path, const Account& acct,
                                        std::string& err) {
    err.clear();
    if (!adapter || !*adapter) adapter = kDefaultAdapter;
    if (std::strcmp(adapter, "ctp") == 0) return ctp_make_md(conf_path, acct, err);
#ifdef PITLANE_TRADING_HAVE_OPTION
    if (std::strcmp(adapter, "ctp_sopt") == 0) return sopt_make_md(conf_path, acct, err);
#endif
#ifdef PITLANE_TRADING_HAVE_MACLI
    if (std::strcmp(adapter, "macli") == 0) return macli_make_md(conf_path, acct, err);
#endif
#ifdef PITLANE_TRADING_HAVE_FIX
    if (std::strcmp(adapter, "fix") == 0) return fix_make_md(conf_path, acct, err);
#endif
    err = std::string("adapter ") + adapter + " has no market-data gateway";
    return nullptr;
}

std::unique_ptr<LiveTd> adapter_make_td(const char* adapter, const char* conf_path, const Account& acct,
                                        std::string& err) {
    err.clear();
    if (!adapter || !*adapter) adapter = kDefaultAdapter;
    if (std::strcmp(adapter, "ctp") == 0) return ctp_make_td(conf_path, acct, err);
#ifdef PITLANE_TRADING_HAVE_OPTION
    if (std::strcmp(adapter, "ctp_sopt") == 0) return sopt_make_td(conf_path, acct, err);
#endif
#ifdef PITLANE_TRADING_HAVE_MACLI
    if (std::strcmp(adapter, "macli") == 0) return macli_make_td(conf_path, acct, err);
#endif
#ifdef PITLANE_TRADING_HAVE_FIX
    if (std::strcmp(adapter, "fix") == 0) return fix_make_td(conf_path, acct, err);
#endif
    err = std::string("adapter ") + adapter + " has no trading gateway";
    return nullptr;
}

}  // namespace trading
}  // namespace pitlane
