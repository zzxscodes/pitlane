// Public interface of the ops console adapter for pitlane-trading.
//
// The implementation lives in ops/ops_impl.hpp and is compiled once into
// ops/sim_ops.cpp. Keeping the 6k-line implementation out of this header means
// the trading entry point and the role processes only compile against this
// small surface.

#pragma once

#include "adapters/book_view.hpp"
#include "adapters/instrument_catalog.hpp"
#include "adapters/market_view.hpp"
#include "adapters/seat_board.hpp"
#include "full_flow.hpp"
#include "mp_share.hpp"
#include "ops_util.hpp"
#include "pitlane/desk/instmap.hpp"
#include "pitlane/ops/control.hpp"
#include "pitlane/ops/accounts.hpp"
#include "pitlane/ops/gateway.hpp"
#include "pitlane/ops/instruments.hpp"
#include "pitlane/ops/policy.hpp"
#include "pitlane/order/ledger_feed.hpp"
#include "pitlane/order/ledger_view.hpp"

#include <cstdint>
#include <memory>

namespace trading_ops {

// Console adapter: command channel, status board, risk guard, host sampling,
// and the HTTP handler. The trading thread only touches this object through
// on_beat; the HTTP thread only reads the status board and writes commands.
//
// This is a pimpl wrapper. The full implementation (SimOpsImpl) stays in
// ops/ops_impl.hpp so it is compiled once instead of in every translation
// unit that includes this header.
class SimOps {
public:
    SimOps() noexcept;
    ~SimOps() noexcept;
    SimOps(const SimOps&) = delete;
    SimOps& operator=(const SimOps&) = delete;

    bool open(pitlane::FullFlow& flow, bool paper, uint16_t port, const char* doc_root, const char* ops_conf,
              const char* bind_addr = nullptr, const char* tape_path = nullptr,
              const GwHooks* hooks = nullptr) noexcept;
    void close() noexcept;

    bool web() const noexcept;
    uint16_t port() const noexcept;
    const char* bind_addr() const noexcept;

    // The live client logs in directly instead of through a hub-spawned process.
    // Reflect that connection in the registry so the console shows it running.
    void note_direct_gateway(bool on) noexcept;

    pitlane::ControlPlane& control() noexcept;
    const pitlane::OpsPolicy& policy() const noexcept;

    // Work directory the console shares with the local consensus daemon. Remote
    // process config edits travel through <work_dir>/conf-rpc.
    void set_work_dir(const char* dir) noexcept;
    // Cluster runtime identity: the node this console runs on, the configured
    // node count and the cluster conf path. node_count 0/1 means no cluster.
    void set_cluster_runtime(uint32_t node, uint32_t nodes, const char* cluster_conf) noexcept;
    // The system conf (live.conf) path lets the console update the product list
    // on disk when it onboards a gateway pair.
    void set_system_conf(const char* path) noexcept;
    // Hot-applied gateway/account/instrument configuration; runs on the trading
    // thread after the engine has validated the new files.
    void apply_hot_config(const pitlane::GatewayRegistry& gw, const pitlane::AccountRegistry& accs,
                          const pitlane::InstrumentRegistry& instr, int old_accounts) noexcept;

    void set_market(const pitlane::MarketBoard* live, const pitlane::HopLedger* hops) noexcept;
    void add_proc_hops(const char* name, const pitlane::HopLedger* hops) noexcept;
    void set_counter_catalog(const pitlane::InstMap* inst, const pitlane::BookSet* books) noexcept;
    const char* code_of(uint32_t name) const noexcept;
    uint32_t name_of_code(const char* code) const noexcept;

    void set_catalog(const pitlane::InstrumentCatalog* cat) noexcept;
    void set_seats(const pitlane::SeatBoard* seats) noexcept;
    void set_subs(pitlane::SubQueue* subs) noexcept;
    bool request_subscribe(const char* code) noexcept;
    bool request_unsubscribe_code(const char* code) noexcept;
    bool request_unsubscribe(uint32_t name) noexcept;
    bool request_focus(uint32_t name) noexcept;

    using LedgerPollFn = void (*)(void* user);
    void set_ledger_poll(LedgerPollFn fn, void* user) noexcept;
    static void ledger_cb(void* user, int kind, const pitlane::LedgerAsset* assets, int n_assets,
                          const pitlane::LedgerPosition* positions, int n_positions, int64_t stamp_us) noexcept;
    const pitlane::LedgerFeed& ledger() const noexcept;

    // True once the counter account and position halves both replied and the
    // positions were seeded; the engine holds new orders until this flips.
    bool book_synced() const noexcept;
    bool paper_book() const noexcept;
    void set_account(uint32_t acct) noexcept;
    void set_cluster_share(trading_mp::MpShare* share) noexcept;
    void record_exec(const pitlane::ExecNote& note, uint8_t phase, int code, const char* msg,
                     int64_t now_us) noexcept;

    bool overlay_status(int i, pitlane::GwStatus& out) const noexcept;
    uint8_t effective_state(int i) const noexcept;
    int64_t instrument_mult(uint32_t name) const noexcept;
    int64_t instrument_margin(uint32_t name) const noexcept;
    bool has_account(uint32_t num) const noexcept;

    // 恢复结果告警。柜台对账发现无本地 tag 的在途委托（孤儿单）时由引擎调用，
    // 使控制台在告警和日志里都能看到，而不是只留在网关日志中。
    void note_recovery(const char* text, bool critical, int64_t now_us) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace trading_ops
