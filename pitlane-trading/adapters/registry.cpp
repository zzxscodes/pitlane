// Adapter factory dispatch. Each adapter implements same-named functions in
// its own factory.cpp; an adapter not built in is rejected here rather than
// silently falling back to another venue.

#include "registry.hpp"

#include "adapter.hpp"

#include <cstring>

namespace pitlane {
namespace trading {

#ifdef PITLANE_TRADING_HAVE_CTP
bool ctp_conf_common(const char* conf_path, AdapterCfg& out, std::string& err);
std::unique_ptr<LiveMd> ctp_make_md(const char* conf_path, const Account& acct, std::string& err);
std::unique_ptr<LiveTd> ctp_make_td(const char* conf_path, const Account& acct, std::string& err);
#endif

#ifdef PITLANE_TRADING_HAVE_XTP
bool xtp_conf_common(const char* conf_path, AdapterCfg& out, std::string& err);
std::unique_ptr<LiveMd> xtp_make_md(const char* conf_path, const Account& acct, std::string& err);
std::unique_ptr<LiveTd> xtp_make_td(const char* conf_path, const Account& acct, std::string& err);
#endif

bool adapter_registered(const char* name) noexcept {
    if (!name || !*name) return false;
#ifdef PITLANE_TRADING_HAVE_CTP
    if (std::strcmp(name, "ctp") == 0) return true;
#endif
#ifdef PITLANE_TRADING_HAVE_XTP
    if (std::strcmp(name, "xtp") == 0) return true;
#endif
    return false;
}

bool adapter_supported(const char* name) noexcept {
    return adapter_registered(name) || adapter_virtual(name);
}

const char* adapter_names() noexcept {
#if defined(PITLANE_TRADING_HAVE_CTP) && defined(PITLANE_TRADING_HAVE_XTP)
    return "ctp, xtp, paper, tape";
#elif defined(PITLANE_TRADING_HAVE_XTP)
    return "xtp, paper, tape";
#elif defined(PITLANE_TRADING_HAVE_CTP)
    return "ctp, paper, tape";
#else
    return "paper, tape";
#endif
}

bool adapter_conf_common(const char* adapter, const char* conf_path, AdapterCfg& out, std::string& err) {
    err.clear();
    out = AdapterCfg{};
    if (!adapter || !*adapter) {
        err = "no adapter configured";
        return false;
    }
    out.adapter = adapter;
    if (adapter_virtual(adapter)) return true;
#ifdef PITLANE_TRADING_HAVE_CTP
    if (std::strcmp(adapter, "ctp") == 0) return ctp_conf_common(conf_path, out, err);
#endif
#ifdef PITLANE_TRADING_HAVE_XTP
    if (std::strcmp(adapter, "xtp") == 0) return xtp_conf_common(conf_path, out, err);
#endif
    err = std::string("adapter ") + adapter + " is not built in (available: " + adapter_names() + ")";
    return false;
}

std::unique_ptr<LiveMd> adapter_make_md(const char* adapter, const char* conf_path, const Account& acct,
                                        std::string& err) {
    err.clear();
    if (!adapter || !*adapter) {
        err = "no adapter configured";
        return nullptr;
    }
#ifdef PITLANE_TRADING_HAVE_CTP
    if (std::strcmp(adapter, "ctp") == 0) return ctp_make_md(conf_path, acct, err);
#endif
#ifdef PITLANE_TRADING_HAVE_XTP
    if (std::strcmp(adapter, "xtp") == 0) return xtp_make_md(conf_path, acct, err);
#endif
    if (adapter_virtual(adapter)) {
        err = std::string("adapter ") + adapter + " is host-side only and has no gateway factory";
        return nullptr;
    }
    err = std::string("adapter ") + adapter + " has no market-data gateway (available: " + adapter_names() + ")";
    return nullptr;
}

std::unique_ptr<LiveTd> adapter_make_td(const char* adapter, const char* conf_path, const Account& acct,
                                        std::string& err) {
    err.clear();
    if (!adapter || !*adapter) {
        err = "no adapter configured";
        return nullptr;
    }
#ifdef PITLANE_TRADING_HAVE_CTP
    if (std::strcmp(adapter, "ctp") == 0) return ctp_make_td(conf_path, acct, err);
#endif
#ifdef PITLANE_TRADING_HAVE_XTP
    if (std::strcmp(adapter, "xtp") == 0) return xtp_make_td(conf_path, acct, err);
#endif
    if (adapter_virtual(adapter)) {
        err = std::string("adapter ") + adapter + " is host-side only and has no gateway factory";
        return nullptr;
    }
    err = std::string("adapter ") + adapter + " has no trading gateway (available: " + adapter_names() + ")";
    return nullptr;
}

}  // namespace trading
}  // namespace pitlane
