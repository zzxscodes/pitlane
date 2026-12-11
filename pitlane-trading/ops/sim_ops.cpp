// Compiled implementation of the trading_ops::SimOps pimpl wrapper.
//
// The real console lives in ops/ops_impl.hpp: this translation unit is the only
// one that includes it, so the class body and its helpers are compiled once for
// the whole project.

#include "ops.hpp"

#include "ops/ops_impl.hpp"

namespace trading_ops {

struct SimOps::Impl : SimOpsImpl {};

SimOps::SimOps() noexcept : impl_(new Impl()) {}
SimOps::~SimOps() noexcept = default;

bool SimOps::open(pitlane::FullFlow& flow, bool paper, uint16_t port, const char* doc_root, const char* ops_conf,
                  const char* bind_addr, const char* tape_path, const GwHooks* hooks) noexcept {
    return impl_->open(flow, paper, port, doc_root, ops_conf, bind_addr, tape_path, hooks);
}

void SimOps::close() noexcept { impl_->close(); }

bool SimOps::web() const noexcept { return impl_->web(); }
uint16_t SimOps::port() const noexcept { return impl_->port(); }
const char* SimOps::bind_addr() const noexcept { return impl_->bind_addr(); }

void SimOps::note_direct_gateway(bool on) noexcept { impl_->note_direct_gateway(on); }

pitlane::ControlPlane& SimOps::control() noexcept { return impl_->control(); }
const pitlane::OpsPolicy& SimOps::policy() const noexcept { return impl_->policy(); }

void SimOps::set_work_dir(const char* dir) noexcept { impl_->set_work_dir(dir); }
void SimOps::set_cluster_runtime(uint32_t node, uint32_t nodes, const char* cluster_conf) noexcept {
    impl_->set_cluster_runtime(node, nodes, cluster_conf);
}
void SimOps::set_system_conf(const char* path) noexcept { impl_->set_system_conf(path); }
void SimOps::apply_hot_config(const pitlane::GatewayRegistry& gw, const pitlane::AccountRegistry& accs,
                              const pitlane::InstrumentRegistry& instr, int old_accounts) noexcept {
    impl_->apply_hot_config(gw, accs, instr, old_accounts);
}

void SimOps::set_market(const pitlane::MarketBoard* live, const pitlane::HopLedger* hops) noexcept {
    impl_->set_market(live, hops);
}

void SimOps::add_proc_hops(const char* name, const pitlane::HopLedger* hops) noexcept {
    impl_->add_proc_hops(name, hops);
}

void SimOps::set_counter_catalog(const pitlane::InstMap* inst, const pitlane::BookSet* books) noexcept {
    impl_->set_counter_catalog(inst, books);
}

const char* SimOps::code_of(uint32_t name) const noexcept { return impl_->code_of(name); }
uint32_t SimOps::name_of_code(const char* code) const noexcept { return impl_->name_of_code(code); }

void SimOps::set_catalog(const pitlane::InstrumentCatalog* cat) noexcept { impl_->set_catalog(cat); }
void SimOps::set_seats(const pitlane::SeatBoard* seats) noexcept { impl_->set_seats(seats); }
void SimOps::set_subs(pitlane::SubQueue* subs) noexcept { impl_->set_subs(subs); }
bool SimOps::request_subscribe(const char* code) noexcept { return impl_->request_subscribe(code); }
bool SimOps::request_unsubscribe_code(const char* code) noexcept { return impl_->request_unsubscribe_code(code); }
bool SimOps::request_unsubscribe(uint32_t name) noexcept { return impl_->request_unsubscribe(name); }
bool SimOps::request_focus(uint32_t name) noexcept { return impl_->request_focus(name); }

void SimOps::set_ledger_poll(LedgerPollFn fn, void* user) noexcept { impl_->set_ledger_poll(fn, user); }

void SimOps::ledger_cb(void* user, int kind, const pitlane::LedgerAsset* assets, int n_assets,
                       const pitlane::LedgerPosition* positions, int n_positions, int64_t stamp_us) noexcept {
    auto* self = static_cast<SimOps*>(user);
    if (!self) return;
    SimOpsImpl::ledger_cb(self->impl_.get(), kind, assets, n_assets, positions, n_positions, stamp_us);
}

const pitlane::LedgerFeed& SimOps::ledger() const noexcept { return impl_->ledger(); }

bool SimOps::book_synced() const noexcept { return impl_->book_synced(); }
bool SimOps::paper_book() const noexcept { return impl_->paper_book(); }
void SimOps::set_account(uint32_t acct) noexcept { impl_->set_account(acct); }
void SimOps::set_cluster_share(trading_mp::MpShare* share) noexcept { impl_->set_cluster_share(share); }

void SimOps::record_exec(const pitlane::ExecNote& note, uint8_t phase, int code, const char* msg,
                         int64_t now_us) noexcept {
    impl_->record_exec(note, phase, code, msg, now_us);
}

bool SimOps::overlay_status(int i, pitlane::GwStatus& out) const noexcept { return impl_->overlay_status(i, out); }
uint8_t SimOps::effective_state(int i) const noexcept { return impl_->effective_state(i); }
int64_t SimOps::instrument_mult(uint32_t name) const noexcept { return impl_->instrument_mult(name); }
int64_t SimOps::instrument_margin(uint32_t name) const noexcept { return impl_->instrument_margin(name); }
bool SimOps::has_account(uint32_t num) const noexcept { return impl_->has_account(num); }

void SimOps::note_recovery(const char* text, bool critical, int64_t now_us) noexcept {
    impl_->note_recovery(text, critical, now_us);
}

}  // namespace trading_ops
