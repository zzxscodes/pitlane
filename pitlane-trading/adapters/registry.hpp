#pragma once

// Adapter registry and factory. The adapter name in the system conf selects
// which venue's LiveMd / LiveTd to create; venue-private configuration is
// still parsed by the adapter's own config.hpp.
//
// Adding an adapter only needs an entry in this registry's factory dispatch
// and a make function under adapters/<name>/factory.cpp; the role layer and
// main never refer to a specific venue type.

#include "gateway.hpp"

#include "pitlane/desk/session.hpp"

#include <memory>
#include <string>

namespace pitlane {
namespace trading {

// Host-facing common configuration. Venue connection parameters, accounts,
// and credentials are not here; each factory reads its own conf when creating
// the client.
struct AdapterCfg {
    std::string adapter;
    std::string account;  // display account id (investor/account/fund account)
    int acct{1};
    bool recover_cancel_orphans{false};
    int recover_timeout_ms{15000};
    int recover_orphan_grace_ms{0};
    bool catalog{true};
};

// True when a built-in adapter factory with this name was compiled in. A
// build configured with `PITLANE_TRADING_CTP=OFF` has no registered adapters,
// only the host-side virtual adapters, and every caller derives its behaviour
// from these queries instead of assuming any venue.
bool adapter_registered(const char* name) noexcept;
// True when the name is either built in or a host-side virtual adapter
// (`paper`/`tape`, see adapters/adapter.hpp).
bool adapter_supported(const char* name) noexcept;
// Comma-separated list of available adapter names, for error messages.
const char* adapter_names() noexcept;

// Read the common keys from an adapter conf; returns false when the file
// cannot be opened, the adapter is unknown, or a required key is missing.
bool adapter_conf_common(const char* adapter, const char* conf_path, AdapterCfg& out, std::string& err);

// Create market-data / trading clients. On failure returns nullptr and sets
// err to the reason.
std::unique_ptr<LiveMd> adapter_make_md(const char* adapter, const char* conf_path, const Account& acct,
                                        std::string& err);
std::unique_ptr<LiveTd> adapter_make_td(const char* adapter, const char* conf_path, const Account& acct,
                                        std::string& err);

}  // namespace trading
}  // namespace pitlane
