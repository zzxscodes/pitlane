// Ops console adapter for pitlane-trading: command channel, status board,
// risk guard, host sampling, and the HTTP handler. The trading thread only
// touches this object through on_beat; the HTTP thread only reads the status
// board and writes commands.

#pragma once

#include "collector/md_export.hpp"
#include "pitlane/study/parquet.hpp"
#include "full_flow.hpp"
#include "jobs.hpp"
#include "study_conf.hpp"
#include "pitlane/clear/clearing.hpp"
#include "pitlane/clear/etf_pr.hpp"
#include "pitlane/clear/fee_split.hpp"
#include "pitlane/clear/follow_report.hpp"
#include "pitlane/clear/pipeline.hpp"
#include "pitlane/clear/report_pack.hpp"
#include "pitlane/clear/statement.hpp"
#include "pitlane/clear/statement_detail.hpp"
#include "pitlane/clear/task.hpp"
#include "pitlane/clear/verify.hpp"
#include "pitlane/ops/data_fuse.hpp"
#include "pitlane/ops/data_quality.hpp"
#include "adapters/book_view.hpp"
#include "adapters/gateway.hpp"
#include "adapters/adapter.hpp"
#include "adapters/registry.hpp"
#include "adapters/instrument_catalog.hpp"
#include "adapters/market_view.hpp"
#include "adapters/seat_board.hpp"
#include "pitlane/desk/codec.hpp"
#include "pitlane/desk/instmap.hpp"
#include "pitlane/desk/shelf.hpp"
#include "pitlane/ops/accounts.hpp"
#include "mp_share.hpp"
#include "../cluster/conf_rpc.hpp"
#include "../cluster/roles_conf.hpp"
#include "pitlane/ops/alarm.hpp"
#include "pitlane/ops/auth.hpp"
#include "pitlane/ops/canary.hpp"
#include "pitlane/ops/command.hpp"
#include "pitlane/ops/control.hpp"
#include "pitlane/ops/gateway.hpp"
#include "pitlane/ops/health.hpp"
#include "pitlane/ops/host.hpp"
#include "pitlane/ops/http.hpp"
#include "pitlane/ops/instruments.hpp"
#include "pitlane/ops/logsearch.hpp"
#include "pitlane/ops/policy.hpp"
#include "pitlane/ops/replayctl.hpp"
#include "pitlane/ops/app_list.hpp"
#include "pitlane/ops/role_beat.hpp"
#include "pitlane/ops/monitor_board.hpp"
#include "pitlane/ops/risk_axis.hpp"
#include "pitlane/ops/acct_limits.hpp"
#include "pitlane/ops/file_order.hpp"
#include "pitlane/ops/blacklist_conf.hpp"
#include "pitlane/ops/data_conf.hpp"
#include "pitlane/ops/roles_conf.hpp"
#include "pitlane/ops/table_file.hpp"
#include "pitlane/ops/monitor_conf.hpp"
#include "pitlane/ops/monitor_rollup.hpp"
#include "pitlane/ops/session_board.hpp"
#include "pitlane/ops/session_gate.hpp"
#include "pitlane/book/session_profiles.hpp"
#include "ops/data_catalog.hpp"
#include "ops/federation.hpp"
#include "ops/ops_attention.hpp"
#include "pitlane/ops/seats.hpp"
#include "pitlane/ops/series.hpp"
#include "pitlane/ops/status.hpp"
#include "pitlane/ops/strategy.hpp"
#include "pitlane/order/basket_pair.hpp"
#include "pitlane/order/credit.hpp"
#include "pitlane/order/ledger_feed.hpp"
#include "pitlane/order/netting.hpp"
#include "pitlane/order/pair_package.hpp"
#include "pitlane/order/unlock.hpp"
#include "pitlane/strat/pair.hpp"
#include "pitlane/study/ah.hpp"
#include "pitlane/study/block_tape.hpp"
#include "pitlane/time/baseline.hpp"
#include "pitlane/time/cycle.hpp"
#include "pitlane/time/hops.hpp"
#include "ops_util.hpp"
#include "../local_gateways.hpp"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

namespace trading_ops {

class SimOpsImpl {
public:
    // Strategy performance history. Fixed-size rings keep the trading thread
    // allocation-free; the HTTP thread copies at most `limit` points under the
    // same bounded spinlock used for the monitor state.
    static constexpr int kStratHistCap = 512;
    static constexpr int kStratHistStepUs = 500000;
    static constexpr int kStratHistSlots =
        pitlane::StrategyRegistry::kMaxStrategies + static_cast<int>(pitlane::kMaxStrategySeats);
    struct StratPoint {
        int64_t ts_us{0};
        int64_t pnl{0};
        int64_t realized{0};
        int64_t unrealized{0};
        int64_t position{0};
        int64_t factor{0};
        int64_t orders{0};
        int64_t fill_qty{0};
        int64_t rejects{0};
    };
    struct StratHist {
        char id[24]{};
        int64_t started_us{0};
        int64_t last_us{0};
        uint8_t env{0};
        uint8_t origin{0};
        uint8_t seat{0};
        int head{0};
        int n{0};
        StratPoint pts[kStratHistCap]{};
    };
    struct StratView {
        pitlane::StratRow row{};
        int hist_slot{0};
    };

    ~SimOpsImpl() { close(); }

    bool open(pitlane::FullFlow& flow, bool paper, uint16_t port, const char* doc_root, const char* ops_conf,
              const char* bind_addr = nullptr, const char* tape_path = nullptr, const GwHooks* hooks = nullptr) noexcept {
        flow_ = &flow;
        paper_ = paper;
        pol_ = pitlane::OpsPolicy{};
        const bool root_explicit = doc_root && doc_root[0];
        std::snprintf(root_, sizeof root_, "%s", root_explicit ? doc_root : "");
        std::snprintf(bind_, sizeof bind_, "127.0.0.1");
        std::snprintf(conf_path_, sizeof conf_path_, "%s", ops_conf ? ops_conf : "run/ops.conf");
        std::snprintf(tape_path_, sizeof tape_path_, "%s", tape_path ? tape_path : "");
        uint16_t conf_port = 0;
        char conf_root[256]{};
        const bool have_conf =
            trading_ops::load_ops_conf(conf_path_, pol_, conf_port, conf_root, sizeof conf_root, bind_, sizeof bind_);
        // An explicit --web-root or built-in client directory wins over the
        // conf file; the conf value only fills the gap.
        if (!root_explicit) std::snprintf(root_, sizeof root_, "%s", conf_root[0] ? conf_root : "web");
        if (port == 0) port = conf_port;
        if (bind_addr && bind_addr[0]) std::snprintf(bind_, sizeof bind_, "%s", bind_addr);
        if (!have_conf) {
            std::printf("[ops] %s not found, using defaults\n", conf_path_);
        }
        // Manual execution capacities are startup-only soft caps over fixed
        // compile-time arrays. Clamp here as well so a direct caller or a
        // hand-edited value can never index past the physical slot table.
        auto clamp_cap = [](int32_t v, int32_t max) noexcept -> int32_t {
            return v < 1 ? 1 : (v > max ? max : v);
        };
        pol_.basket_legs = clamp_cap(pol_.basket_legs, pitlane::kOpsBasketLegsMax);
        pol_.basket_slots = clamp_cap(pol_.basket_slots, pitlane::kOpsBasketSlotsMax);
        pol_.algo_slots = clamp_cap(pol_.algo_slots, pitlane::kOpsAlgoSlotsMax);
        pol_.algo_curve = clamp_cap(pol_.algo_curve, pitlane::kOpsCurveMax);
        pol_.cond_slots = clamp_cap(pol_.cond_slots, pitlane::kOpsCondSlotsMax);
        pol_.chase_slots = clamp_cap(pol_.chase_slots, pitlane::kOpsChaseSlotsMax);
        pol_.netting_rows = clamp_cap(pol_.netting_rows, pitlane::kOpsNetRowsMax);
        cond_cap_ = pol_.cond_slots;
        chase_cap_ = pol_.chase_slots;
        // Health bands come from the ops conf so an operator can move a ceiling
        // without a rebuild. The compiled defaults stay as the fallback.
        health_limits_.cpu_ppm = static_cast<int32_t>(pol_.limits.cpu_ppm);
        health_limits_.mem_ppm = static_cast<int32_t>(pol_.limits.mem_ppm);
        health_limits_.disk_ppm = static_cast<int32_t>(pol_.limits.disk_ppm);
        health_limits_.fds = static_cast<int32_t>(pol_.limits.fds);
        health_limits_.heartbeat_us = pol_.limits.heartbeat_us;
        health_limits_.iowait_ppm = static_cast<int32_t>(pol_.limits.iowait_ppm);
        role_stale_us_ = pol_.role_stale_us > 0 ? pol_.role_stale_us : 5000000;
        pre_.reset();
        clear_tasks_.reset();
        trading_ops::load_pre_conf(conf_path_, pre_limits_, pre_.open_blacklist(), pre_.close_blacklist());
        pre_.set_limits(pre_limits_);
        trading_ops::conf_sibling(conf_path_, "risk-acct.conf", acct_path_, sizeof acct_path_);
        load_acct_limits();
        load_tables();
        flow.set_precheck(&pre_);
        if (hooks) hooks_ = *hooks;

        json_ = static_cast<char*>(std::malloc(kJsonCap));
        if (!json_) return false;

        trading_ops::conf_sibling(conf_path_, "users.conf", users_path_, sizeof users_path_);
        trading_ops::conf_sibling(conf_path_, "gateways.conf", gw_path_, sizeof gw_path_);
        trading_ops::conf_sibling(conf_path_, "accounts.conf", acc_path_, sizeof acc_path_);
        trading_ops::conf_sibling(conf_path_, "instruments.conf", instr_path_, sizeof instr_path_);
        if (!accs_.load(acc_path_)) {
            std::printf("[ops] %s not found, using one default account\n", acc_path_);
            pitlane::AccountSpec a{};
            std::snprintf(a.id, sizeof a.id, "default");
            std::snprintf(a.name, sizeof a.name, "Default");
            std::snprintf(a.klass, sizeof a.klass, "astock");
            std::snprintf(a.ccy, sizeof a.ccy, "CNY");
            a.cash = 1000000000;
            a.env = pitlane::kEnvTest;
            a.num = 1;
            accs_.inject(a);
        }
        if (!instr_.load(instr_path_)) {
            std::printf("[ops] %s not found, instruments use defaults\n", instr_path_);
        }
        // The risk KPI starts from the account's own cash, so a live account and
        // the equity card agree. Fall back to the built-in base when none matches.
        equity_base_ = kEquityBase;
        const uint8_t want_env = paper_ ? pitlane::kEnvTest : pitlane::kEnvLive;
        for (int i = 0; i < accs_.count(); ++i) {
            const pitlane::AccountSpec& a = accs_.spec(i);
            if (a.env == want_env && a.cash > 0) {
                // Account cash is stored in 1e-6 currency units; the risk
                // snapshot publishes whole currency like the ledger and the
                // clearing report, so callers never mix scales.
                equity_base_ = a.cash / 1000000;
                break;
            }
        }
        for (int i = 0; i < accs_.count() && i < 8; ++i) {
            books_[i].reset(accs_.spec(i).num, accs_.spec(i).env);
            // Accounts hold cash in 1e-6 units; the clearing book works in whole
            // currency units, like its fees, margin, and market value.
            books_[i].set_cash(accs_.spec(i).cash / 1000000);
            // The account currency is the base; other product currencies convert
            // through the instrument's fx_ppm. Shares start at the cash balance,
            // so the unit NAV opens at 1.0.
            books_[i].set_base_ccy(accs_.spec(i).ccy);
            books_[i].set_shares(accs_.spec(i).cash / 1000000);
        }
        if (!users_.load(users_path_)) {
            if (users_.add("admin", "pitlane", pitlane::kRoleAdmin, true, users_path_, true)) {
                std::printf("[ops] created %s with a seeded admin account; a password change is required\n",
                            users_path_);
            } else {
                std::printf("[ops] no accounts in %s; the console cannot log in\n", users_path_);
            }
        }
        load_gateways();
        trading_ops::conf_sibling(conf_path_, "strategies.conf", strat_path_, sizeof strat_path_);
        load_strategies();
        trading_ops::conf_sibling(conf_path_, "ah.conf", ah_path_, sizeof ah_path_);
        load_ah();
        trading_ops::conf_sibling(conf_path_, "packages.conf", pkg_path_, sizeof pkg_path_);
        trading_ops::conf_sibling(conf_path_, "credit.conf", credit_path_, sizeof credit_path_);
        trading_ops::conf_sibling(conf_path_, "borrow.conf", borrow_path_, sizeof borrow_path_);
        load_packages();
        load_credit();
        load_borrow();
        seed_seats();
        trading_ops::conf_sibling(conf_path_, "perf-baseline.txt", base_path_, sizeof base_path_);
        load_baseline();
        trading_ops::conf_sibling(conf_path_, "calendar.conf", cal_path_, sizeof cal_path_);
        load_calendar();
        trading_ops::conf_sibling(conf_path_, "apps.conf", apps_path_, sizeof apps_path_);
        load_apps_conf();
        trading_ops::conf_sibling(conf_path_, "file-order.conf", file_order_path_, sizeof file_order_path_);
        load_file_order_conf();
        trading_ops::conf_sibling(conf_path_, "monitor.conf", mon_path_, sizeof mon_path_);
        load_monitor_conf();
        trading_ops::conf_sibling(conf_path_, "systems.conf", fed_path_, sizeof fed_path_);
        load_federation_conf();
        trading_ops::conf_sibling(conf_path_, "monitor-history.csv", mon_hist_path_, sizeof mon_hist_path_);
#ifdef PITLANE_LATENCY_PROBES
        scale_ok_ = pitlane::cycle_warm(scale_, 10);
#endif
        logs_.add(now_us(), pitlane::kLogInfo, pitlane::kLogOps, "console open");

        if (tape_path && tape_path[0]) {
            const int fed = pitlane::series_seed_tape(series_, tape_path);
            std::printf("[ops] seeded %d ticks from %s\n", fed, tape_path);
        }
        flow.set_series(&series_);
        flow.set_alarms(&alarms_);
        flow.set_clearing(&SimOpsImpl::clearing_cb, this);
        flow.set_short_ok(&SimOpsImpl::short_ok_cb, this);
        flow.set_counter_of(&SimOpsImpl::counter_of_cb, this);
        flow.set_rules(&SimOpsImpl::rules_cb, this);
        flow.set_risk_exempt(&SimOpsImpl::risk_exempt_cb, this);
        flow.set_instrument_mult(&SimOpsImpl::mult_cb, this);
        flow.set_instrument_margin(&SimOpsImpl::margin_cb, this);

        cp_.open(&ch_, &flow.rms(), pol_);
        // Risk limits changed from the console survive a restart. Load before
        // the first beat so no order sees the compiled defaults.
        trading_ops::conf_sibling(conf_path_, "risk.limits", risk_path_, sizeof risk_path_);
        pitlane::RmsLimits persisted{};
        if (trading_ops::load_risk_limits(risk_path_, persisted)) {
            flow.rms().set(persisted);
            std::printf("[ops] risk limits loaded from %s\n", risk_path_);
        }
        cp_.set_account(1);
        cp_.set_mint(&flow.mint());
        cp_.set_send(&SimOpsImpl::send_cb, this);
        cp_.set_top(&SimOpsImpl::top_cb, this);
        cp_.set_net(&SimOpsImpl::net_cb, this);
        cp_.set_close(&SimOpsImpl::close_style_cb, &SimOpsImpl::close_today_cb, this);
        cp_.set_signal(&SimOpsImpl::signal_cb, this);
        cp_.set_cancel_tag(&SimOpsImpl::cancel_tag_cb, this);
        cp_.manual().set_order_live(&SimOpsImpl::order_live_cb, this);
        cp_.manual().set_phase(&SimOpsImpl::phase_cb, this);
        cp_.set_reload(&SimOpsImpl::reload_cb, this);
        cp_.set_cancel(&SimOpsImpl::cancel_cb, this);
        cp_.set_gateway(&SimOpsImpl::gw_start_cb, &SimOpsImpl::gw_stop_cb, this);
        cp_.set_gateway_restart(&SimOpsImpl::gw_restart_cb, this);
        cp_.set_alarms(&alarms_, pitlane::kEnvTest);
        cp_.set_reason(&SimOpsImpl::reason_cb, this);
        cp_.set_cond(&SimOpsImpl::cond_hook, this);
        cp_.set_chase(&SimOpsImpl::chase_hook, this);
        cp_.set_exec(&SimOpsImpl::exec_cb, this);
        cp_.set_auto_clear(&SimOpsImpl::auto_clear_hook, this);
        cp_.set_resume_risk(&SimOpsImpl::resume_risk_cb, this);
        auto_seq_.store(0, std::memory_order_relaxed);
        last_auto_us_ = 0;
        for (int i = 0; i < kCondCap; ++i) cond_[i] = CondRec{};
        for (int i = 0; i < kChaseCap; ++i) chase_[i] = ChaseRec{};
        flow.set_control(&cp_);
        flow.set_ops(&SimOpsImpl::beat_cb, this);
        flow.set_strategy_breaker(pol_.strategy_breaker != 0, pol_.strategy_reject_limit, pol_.strategy_pause_us);
        guard_.set(pol_);
        start_us_ = now_us();
        sampler_stop_.store(false, std::memory_order_relaxed);
        sample_seq_.store(0, std::memory_order_relaxed);
        sample_seen_ = 0;
        last_risk_us_ = 0;
        last_snap_us_ = 0;
        peak_equity_ = equity_base_;
        flow_ = &flow;

        start_sampler();
        if (port == 0) {
            std::printf("[ops] web disabled\n");
            return true;
        }
        if (!jobs_.start()) {
            std::printf("[ops] job worker failed to start; research and backtest disabled\n");
        }
        if (!http_.start(port, &SimOpsImpl::http_cb, this, root_, bind_)) {
            std::printf("[ops] HTTP bind on %s:%u failed; trading continues without web\n", bind_,
                        static_cast<unsigned>(port));
        }
        return true;
    }

    void close() noexcept {
        stop_sampler();
        jobs_.stop();
        http_.stop();
        if (json_) {
            std::free(json_);
            json_ = nullptr;
        }
        flow_ = nullptr;
    }

    bool web() const noexcept { return http_.running(); }
    uint16_t port() const noexcept { return http_.port(); }
    const char* bind_addr() const noexcept { return bind_; }

    // The live client logs in directly instead of through a hub-spawned process.
    // Reflect that connection in the registry so the console shows it running.
    void note_direct_gateway(bool on) noexcept {
        const uint8_t env = paper_ ? pitlane::kEnvTest : pitlane::kEnvLive;
        const int64_t now = now_us();
        for (int i = 0; i < gw_.count(); ++i) {
            const pitlane::GwSpec& s = gw_.spec(i);
            if (s.kind != pitlane::kGwTd || s.env_bit != env) continue;
            gw_.mark(i, on ? pitlane::kGwRunning : pitlane::kGwStopped, on ? "direct" : "stopped", now);
            const uint32_t sid = static_cast<uint32_t>(i + 1);
            if (on) (void)seats_.start(sid, now);
            else (void)seats_.stop(sid);
            return;
        }
    }

    pitlane::ControlPlane& control() noexcept { return cp_; }
    const pitlane::OpsPolicy& policy() const noexcept { return pol_; }

    // 绑定行情端的实时视图与逐跳账本。两个指针都由调用方持有，生命周期覆盖本对象。
    void set_market(const pitlane::MarketBoard* live, const pitlane::HopLedger* hops) noexcept {
        market_live_ = live;
        md_hops_ = hops;
    }

    // A ledger owned by another object in this process (a trading gateway).
    // The name is the gateway id the console already shows.
    void add_proc_hops(const char* name, const pitlane::HopLedger* hops) noexcept {
        if (!name || !name[0] || !hops || n_extra_ >= kExtraHop) return;
        std::snprintf(extra_name_[n_extra_], sizeof extra_name_[n_extra_], "%s", name);
        extra_hops_[n_extra_] = hops;
        ++n_extra_;
    }

    // Counter catalog and gateway depth books. The catalog maps each numeric
    // name to the exchange code the gateway subscribed, so the console can
    // search by code instead of guessing indexes.
    void set_counter_catalog(const pitlane::InstMap* inst, const pitlane::BookSet* books) noexcept {
        inst_codes_ = inst;
        ct_books_ = books;
    }

    const char* code_of(uint32_t name) const noexcept {
        if (seat_board_) {
            const char* c = seat_board_->find_code(name);
            if (c && c[0]) return c;
        }
        if (!inst_codes_) return "";
        for (int i = 0; i < inst_codes_->n; ++i) {
            if (inst_codes_->name[i] == name) return inst_codes_->code[i];
        }
        return "";
    }

    // Reverse lookup for the search result: a catalog code maps to the numeric
    // seat the ticket and the rings use, or 0 when it was never subscribed.
    uint32_t name_of_code(const char* code) const noexcept {
        if (seat_board_) {
            const uint32_t id = seat_board_->find_name(code);
            if (id != 0) return id;
        }
        if (!inst_codes_ || !code) return 0;
        for (int i = 0; i < inst_codes_->n; ++i) {
            if (std::strcmp(inst_codes_->code[i], code) == 0) return inst_codes_->name[i];
        }
        return 0;
    }

    // Counter instrument catalog fetched by the trading gateway. Null in paper
    // mode, where the search falls back to the configured names.
    void set_catalog(const pitlane::InstrumentCatalog* cat) noexcept { catalog_ = cat; }

    // Upstream-driven subscription. The seat board is published by the feed and
    // read here for name/code translation; the queue carries console requests
    // back to the feed. Both may be null in paper mode.
    void set_seats(const pitlane::SeatBoard* seats) noexcept { seat_board_ = seats; }
    void set_subs(pitlane::SubQueue* subs) noexcept {
        subs_ = subs;
        if (flow_) flow_->set_sub_queue(subs);
    }
    bool request_subscribe(const char* code) noexcept {
        return subs_ && code && code[0] ? subs_->push(0, 1, code) : false;
    }
    bool request_unsubscribe_code(const char* code) noexcept {
        return subs_ && code && code[0] ? subs_->push(0, 4, code) : false;
    }
    bool request_unsubscribe(uint32_t name) noexcept {
        return subs_ && name ? subs_->push(name, 3, nullptr) : false;
    }
    bool request_focus(uint32_t name) noexcept {
        return subs_ && name ? subs_->push(name, 2, nullptr) : false;
    }

    // 柜台账本。适配器回调线程写入整份快照，HTTP 线程读取；未绑定轮询时（paper）
    // 由清结算报告每秒填充一份模拟柜台视图。
    using LedgerPollFn = void (*)(void* user);
    void set_ledger_poll(LedgerPollFn fn, void* user) noexcept {
        ledger_poll_ = fn;
        ledger_user_ = user;
        live_feed_ = fn != nullptr;
    }
    static void ledger_cb(void* user, int kind, const pitlane::LedgerAsset* assets, int n_assets,
                          const pitlane::LedgerPosition* positions, int n_positions, int64_t stamp_us) noexcept {
        static_cast<SimOpsImpl*>(user)->ingest_ledger(kind, assets, n_assets, positions, n_positions, stamp_us);
    }
    const pitlane::LedgerFeed& ledger() const noexcept { return ledger_; }
    // True once the counter account and position halves both replied and the
    // positions were seeded; the engine holds new orders until this flips.
    bool book_synced() const noexcept { return book_synced_; }
    bool paper_book() const noexcept { return paper_; }
    // Local account id the console books manual tickets against. A deployment
    // that runs one counter account per process forwards its `acct` here so the
    // console and the engine seed the same account.
    void set_account(uint32_t acct) noexcept { cp_.set_account(acct ? acct : 1); }

    // Cross-host deployments report gateway liveness through the shared board.
    // The console overlays it on gateways.conf so a counter on another machine
    // shows its real state and an operator command can reach its process.
    void set_cluster_share(trading_mp::MpShare* share) noexcept { cluster_share_ = share; }

    // Directory shared with this host's consensus daemon. A remote config edit
    // is written here as a request file; the daemon relays it to the owner.
    void set_work_dir(const char* dir) noexcept {
        std::snprintf(work_dir_, sizeof work_dir_, "%s", dir ? dir : "");
    }

    void set_cluster_runtime(uint32_t node, uint32_t nodes, const char* cluster_conf) noexcept {
        cluster_node_ = node;
        cluster_nodes_ = nodes;
        std::snprintf(cluster_conf_, sizeof cluster_conf_, "%s", cluster_conf ? cluster_conf : "");
    }

    void set_system_conf(const char* path) noexcept {
        std::snprintf(sys_conf_path_, sizeof sys_conf_path_, "%s", path ? path : "");
    }

    // Applies a validated gateway/account/instrument configuration from the
    // engine's hot-reload watcher. Runs on the trading thread; HTTP readers take
    // mon_lock_ where they touch the registries.
    void apply_hot_config(const pitlane::GatewayRegistry& gw, const pitlane::AccountRegistry& accs,
                          const pitlane::InstrumentRegistry& instr, int old_accounts) noexcept {
        MonGuard g(mon_lock_);
        pitlane::GatewayRegistry prev = gw_;
        gw_ = gw;
        const int nn = accs.count();
        for (int i = 0; i < nn && i < 8; ++i) {
            const pitlane::AccountSpec& a = accs.spec(i);
            if (i >= old_accounts) {
                books_[i].reset(a.num, a.env);
                books_[i].set_cash(a.cash / 1000000);
                books_[i].set_base_ccy(a.ccy);
                books_[i].set_shares(a.cash / 1000000);
            }
        }
        accs_ = accs;
        instr_ = instr;
        // Re-read calendar.conf/sessions.conf so a hot-added instrument with a
        // new session= profile republishes its frame on the next beat.
        load_calendar();
        for (int i = 0; i < gw_.count(); ++i) {
            const pitlane::GwSpec& spec = gw_.spec(i);
            gw_.set_account_num(i, accs_.resolve(spec.acct));
            const pitlane::GwSpec* old = i < prev.count() && std::strcmp(prev.spec(i).id, spec.id) == 0
                                             ? &prev.spec(i)
                                             : nullptr;
            if (old) {
                gw_.mark(i, prev.status(i).state, prev.status(i).note, prev.status(i).since_us);
            } else {
                gw_.mark(i, pitlane::kGwStopped, "added; waiting for process", now_us());
            }
            const bool collector = spec.kind == pitlane::kGwCollector;
            const bool registered = pitlane::trading::adapter_registered(spec.adapter);
            const bool supported = pitlane::trading::adapter_supported(spec.adapter);
            const bool available = collector ? registered
                                             : (spec.env_bit == pitlane::kEnvLive ? (supported && hooks_.start != nullptr)
                                                                                  : supported);
            gw_.set_available(i, available);
        }
    }

    bool overlay_status(int i, pitlane::GwStatus& out) const noexcept {
        if (!cluster_share_ || i < 0 || i >= gw_.count()) return false;
        const char* id = gw_.spec(i).id;
        trading_mp::GwShare rows[trading_mp::kGwCap];
        for (int pass = 0; pass < 2; ++pass) {
            const int n = pass == 0 ? cluster_share_->local_gw.snapshot(rows, trading_mp::kGwCap)
                                    : cluster_share_->remote_gw.snapshot(rows, trading_mp::kGwCap);
            for (int k = 0; k < n; ++k) {
                if (std::strncmp(rows[k].id, id, sizeof rows[k].id) != 0) continue;
                out.state = rows[k].state;
                out.since_us = rows[k].stamp_us;
                if (gw_.spec(i).kind == pitlane::kGwCollector) {
                    std::snprintf(out.note, sizeof out.note, "ev=%llu pr=%llu drop=%llu %lluKB",
                                  static_cast<unsigned long long>(rows[k].events),
                                  static_cast<unsigned long long>(rows[k].prints),
                                  static_cast<unsigned long long>(rows[k].dropped),
                                  static_cast<unsigned long long>((rows[k].bytes + 1023) / 1024));
                } else {
                    std::snprintf(out.note, sizeof out.note, "%s node %u", pass == 0 ? "local" : "remote",
                                  static_cast<unsigned>(rows[k].node));
                }
                return true;
            }
        }
        return false;
    }

    uint8_t effective_state(int i) const noexcept {
        pitlane::GwStatus st{};
        return overlay_status(i, st) ? st.state : gw_.status(i).state;
    }
    // 合约乘数由 instruments.conf 提供，柜台账本用它把成本的总额换算成均价。
    // A name picked from the counter catalog is not in instruments.conf, so the
    // configuration cannot answer. The catalog carries the counter's own
    // VolumeMultiple, and a cash gate or a clearing mark computed with 1 instead
    // of the real multiplier understates exposure by that factor.
    int64_t instrument_mult(uint32_t name) const noexcept {
        const pitlane::InstrSpec* s = instr_.by_name(name);
        if (s && s->mult > 0) return s->mult;
        const pitlane::CatalogEntry* ce = catalog_find(code_of(name));
        return ce && ce->mult > 0 ? ce->mult : 0;
    }
    // 初始保证金率（ppm）；0 表示未知，现金阀回退到全额名义。
    int64_t instrument_margin(uint32_t name) const noexcept {
        const pitlane::InstrSpec* s = instr_.by_name(name);
        return s ? s->margin_ppm : 0;
    }
    // True when the numeric id belongs to a configured funding account. Used
    // at startup to catch an adapter acct / accounts.conf mismatch before orders do.
    bool has_account(uint32_t num) const noexcept { return accs_.index_of_num(num) >= 0; }

    // 恢复结果告警。柜台对账发现无本地 tag 的在途委托（孤儿单）时由引擎调用，
    // 使控制台在告警和日志里都能看到，而不是只留在网关日志中。
    void note_recovery(const char* text, bool critical, int64_t now_us) noexcept {
        const uint8_t env = paper_ ? pitlane::kEnvTest : pitlane::kEnvLive;
        (void)alarms_.push(pitlane::kAlarmGateway, critical ? pitlane::kAlarmCritical : pitlane::kAlarmWarn, env,
                           now_us, "%s", text ? text : "recovery");
        logs_.add(now_us, critical ? pitlane::kLogError : pitlane::kLogWarn, pitlane::kLogOps,
                  text ? text : "recovery");
    }

private:
    static constexpr int64_t kEquityBase = 1000000000;
    static constexpr int kJsonCap = 1048576;

    static int64_t now_us() noexcept {
        timespec ts{};
        clock_gettime(CLOCK_REALTIME, &ts);
        return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
    }

    static int send_cb(void* user, const pitlane::Intent& in) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        if (!self->flow_) return 2;
        return self->flow_->submit_manual(in, in.stamp_us > 0 ? in.stamp_us : self->now_us());
    }

    // The counter an account trades through, as a 1-based gateway ordinal, which is
    // the same number the account-limit table stores. A deployment with one counter
    // returns the first gateway that carries the account, so the venue row can still
    // be written without naming it.
    static uint32_t counter_of_cb(void* user, uint32_t acct) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        if (!self || acct == 0) return 0;
        for (int i = 0; i < self->gw_.count(); ++i) {
            const pitlane::GwSpec& g = self->gw_.spec(i);
            if (g.kind != pitlane::kGwTd) continue;
            if (g.acct_num == acct) return static_cast<uint32_t>(i + 1);
        }
        return 0;
    }

    static bool short_ok_cb(void* user, uint32_t name) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        const pitlane::InstrSpec* s = self->instr_.by_name(name);
        return s ? s->allow_short : true;
    }

    // A strategy id on the exemption list skips the per-order risk gate. The
    // list lives in run/ops.conf, so an operator can lift one strategy without a
    // rebuild, and the bypass counter makes it visible in the console.
    static bool risk_exempt_cb(void* user, uint32_t acct, const char* strat_tag) noexcept {
        (void)acct;
        auto* self = static_cast<SimOpsImpl*>(user);
        return pitlane::risk_exempt_has(self->pol_.risk_exempt, strat_tag);
    }

    // Per-instrument order sizing and settlement for the pretrade gate. The
    // board lot comes from instruments.conf; the sellable quantity comes from
    // the PMS. A cash equity settles T+1, so a sell may only use the quantity
    // held from the previous session; a T+0 product reports -1 and the rule
    // stops applying.
    static void rules_cb(void* user, uint32_t acct, uint32_t name, uint8_t side, uint8_t off,
                         pitlane::FullFlow::RmsRules& out) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        out = pitlane::FullFlow::RmsRules{};
        const pitlane::InstrSpec* s = self->instr_.by_name(name);
        if (s) {
            out.lot = s->lot > 1 ? s->lot : 0;
            out.lot_min = s->min_qty;
            out.lot_max = s->max_qty;
        }
        if (!s || !pitlane::t1_settles(s->klass)) return;
        // A configured intraday name is exempt: a market maker or a special
        // programme may round-trip a lot it bought this session.
        if (self->intraday_.has(name)) return;
        // Only a sell that reduces a long is a settlement question.
        if (side != static_cast<uint8_t>(pitlane::Side::Sell) || off == 0) return;
        const pitlane::PmsPos* p = self->flow_ ? self->flow_->pms().find(acct, name) : nullptr;
        out.sellable = p ? p->long_yday : 0;
    }

    static int64_t mult_cb(void* user, uint32_t name) noexcept {
        return static_cast<SimOpsImpl*>(user)->instrument_mult(name);
    }

    static int64_t margin_cb(void* user, uint32_t name) noexcept {
        return static_cast<SimOpsImpl*>(user)->instrument_margin(name);
    }

    static const char* reason_cb(void* user) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        return self->flow_ ? self->flow_->last_reject_text() : "";
    }

    // Best bid/ask for any product: the tape the console already serves, with
    // the strategy's name-1 quote as a fallback. This is what makes px=0 mean
    // "take the opposite side" for every product, not just the strategy's.
    static void top_cb(void* user, uint32_t name, pitlane::ManualQuote& out) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        pitlane::SeriesRing<2048>* ring = self->series_.find(name);
        if (ring && ring->size() > 0) {
            const pitlane::SeriesTick t = ring->at(ring->size() - 1);
            out.bid = t.bid;
            out.ask = t.ask;
        }
        if (out.bid <= 0 || out.ask <= 0) {
            int64_t bid = 0;
            int64_t ask = 0;
            if (self->flow_) self->flow_->last_quote(name, bid, ask);
            if (out.bid <= 0) out.bid = bid;
            if (out.ask <= 0) out.ask = ask;
        }
    }

    static int64_t net_cb(void* user, uint32_t acct, uint32_t name) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        return self->flow_ ? self->flow_->net_qty(acct, name) : 0;
    }

    // The execution policy reads the same shelf the research page and the
    // strategy seat use. A missing producer leaves `on` cleared and the parent
    // keeps the plain touch behaviour.
    static bool signal_cb(void* user, uint32_t name, pitlane::ManualSignal& out) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        if (!self->flow_) return false;
        int32_t value = 0;
        if (!self->flow_->latest_signal(name, value)) return false;
        out.factor_ppm = value;
        out.tick = self->tick_size_of(name);
        if (out.tick <= 0) out.tick = 1;
        out.on = 1;
        return true;
    }

    static int cancel_tag_cb(void* user, uint64_t tag) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        return self->flow_ ? self->flow_->cancel_tag(tag, self->now_us()) : 2;
    }
    static int exec_cb(void* user, const pitlane::ExecNote& note) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        return self && self->flow_ ? self->flow_->submit_exec(note) : 1;
    }
    static bool order_live_cb(void* user, uint64_t tag, int64_t& filled, int64_t& qty) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        return self->flow_ && self->flow_->order_live(tag, filled, qty);
    }

    // Resolve the venue's close rule without any hardcoded product list:
    // an explicit per-instrument override wins, then the symbol's exchange
    // suffix, then the exchange field from the counter catalog, else plain.
    static int8_t close_style_cb(void* user, uint32_t, uint32_t name) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        const char* code = self->code_of(name);
        const pitlane::CatalogEntry* ce = code && code[0] ? self->catalog_find(code) : nullptr;
        return trading_ops::resolve_close_style(code, self->instr_.by_name(name), ce);
    }

    static int64_t close_today_cb(void* user, uint32_t acct, uint32_t name, uint8_t side) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        return self->flow_ ? self->flow_->close_today_qty(acct, name, side) : 0;
    }

    static void resume_risk_cb(void* user) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        self->guard_.resume();
    }

    static bool reload_cb(void* user, pitlane::OpsPolicy& out) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        pitlane::OpsPolicy next = self->pol_;
        // Capacity limits are fixed for the lifetime of the process: active
        // baskets/algos may already occupy slots above a smaller value.
        const int32_t basket_legs = next.basket_legs;
        const int32_t basket_slots = next.basket_slots;
        const int32_t algo_slots = next.algo_slots;
        const int32_t algo_curve = next.algo_curve;
        const int32_t cond_slots = next.cond_slots;
        const int32_t chase_slots = next.chase_slots;
        const int32_t netting_rows = next.netting_rows;
        uint16_t port = 0;
        char root[256];
        std::snprintf(root, sizeof root, "%s", self->root_);
        if (!trading_ops::load_ops_conf(self->conf_path_, next, port, root, sizeof root)) return false;
        next.basket_legs = basket_legs;
        next.basket_slots = basket_slots;
        next.algo_slots = algo_slots;
        next.algo_curve = algo_curve;
        next.cond_slots = cond_slots;
        next.chase_slots = chase_slots;
        next.netting_rows = netting_rows;
        self->pol_ = next;
        self->guard_.set(next);
        if (self->flow_)
            self->flow_->set_strategy_breaker(next.strategy_breaker != 0, next.strategy_reject_limit,
                                              next.strategy_pause_us);
        {
            MonGuard g(self->mon_lock_);
            self->load_calendar();
        }
        out = next;
        return true;
    }

    static void cancel_cb(void* user) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        if (self->flow_) self->flow_->cancel_all(self->now_us());
    }

    static int gw_start_cb(void* user, const char* id) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        return self->start_gateway(self->gw_.index_of(id), self->now_us());
    }

    static int gw_restart_cb(void* user, const char* id) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        const int gi = id ? self->gw_.index_of(id) : -1;
        if (gi < 0) return 1;
        return self->restart_gateway(gi, self->now_us());
    }

    static int gw_stop_cb(void* user, const char* id) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        return self->stop_gateway(self->gw_.index_of(id), self->now_us());
    }

    // ---- 条件单 / 追价单 -------------------------------------------------
    // Both books are owned by the trading thread: commands arrive through the
    // ops channel, the beat checks the latest tape and calls the same manual
    // path as the ticket. HTTP only reads a seqlock-published snapshot.
    static constexpr int kCondCap = pitlane::kOpsCondSlotsMax;
    static constexpr int kChaseCap = pitlane::kOpsChaseSlotsMax;

    enum : uint8_t { kAutoArmed = 0, kAutoWorking = 1, kAutoDone = 2, kAutoRejected = 3, kAutoCancelled = 4 };

    struct CondRec {
        uint64_t id{0};
        uint64_t child{0};
        uint32_t name{0};
        uint32_t acct{0};
        int64_t qty{0};
        int64_t px{0};
        int64_t trig_px{0};
        int64_t armed_us{0};
        int64_t fired_us{0};
        int32_t code{0};
        uint8_t side{0};
        uint8_t off{0};
        uint8_t biz{0};
        uint8_t hedge{0};
        uint8_t px_mode{0};
        uint8_t tif{0};
        uint8_t trig{0};
        uint8_t state{kAutoArmed};
    };

    struct ChaseRec {
        uint64_t id{0};
        uint64_t child{0};
        uint32_t name{0};
        uint32_t acct{0};
        int64_t qty{0};
        int64_t filled{0};
        int64_t px{0};
        int64_t step_px{0};
        int64_t next_us{0};
        int64_t start_us{0};
        int64_t interval_us{300000};
        int32_t code{0};
        uint8_t side{0};
        uint8_t off{0};
        uint8_t biz{0};
        uint8_t hedge{0};
        uint8_t px_mode{0};
        uint8_t tif{0};
        uint8_t take{0};
        uint8_t state{kAutoArmed};
    };

    struct AutoSnap {
        uint64_t seq{0};
        int n_cond{0};
        int n_chase{0};
        CondRec cond[kCondCap]{};
        ChaseRec chase[kChaseCap]{};
    };

    static int cond_hook(void* user, const pitlane::OpsCommand& c, int64_t now) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        return c.kind == static_cast<uint8_t>(pitlane::OpsKind::CondCreate) ? self->cond_create(c, now)
                                                                           : self->cond_cancel(c);
    }

    static int chase_hook(void* user, const pitlane::OpsCommand& c, int64_t now) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        return c.kind == static_cast<uint8_t>(pitlane::OpsKind::ChaseCreate) ? self->chase_create(c, now)
                                                                            : self->chase_cancel(c);
    }

    static void auto_clear_hook(void* user) noexcept {
        auto* self = static_cast<SimOpsImpl*>(user);
        self->cond_clear();
        self->chase_clear();
        self->publish_auto();
    }

    static bool tick_of_name(const pitlane::SeriesRing<2048>* ring, int64_t& bid, int64_t& ask, int64_t& last) noexcept {
        if (!ring || ring->size() == 0) return false;
        const pitlane::SeriesTick t = ring->at(ring->size() - 1);
        bid = t.bid;
        ask = t.ask;
        last = t.last;
        return bid > 0 || ask > 0 || last > 0;
    }

    static bool cond_hit(uint8_t trig, int64_t trig_px, int64_t bid, int64_t ask, int64_t last) noexcept {
        switch (trig) {
            case 0: return last > 0 && last >= trig_px;
            case 1: return last > 0 && last <= trig_px;
            case 2: return ask > 0 && ask >= trig_px;
            case 3: return ask > 0 && ask <= trig_px;
            case 4: return bid > 0 && bid >= trig_px;
            case 5: return bid > 0 && bid <= trig_px;
        }
        return false;
    }

    int cond_create(const pitlane::OpsCommand& c, int64_t now) noexcept {
        if (c.name == 0 || !pitlane::known_side(c.side) || c.qty <= 0 || c.trig_px <= 0 || c.trig > 5 ||
            c.off > static_cast<uint8_t>(pitlane::Off::LocalForceClose)) {
            return pitlane::kOpsBadReq;
        }
        int slot = -1;
        for (int i = 0; i < cond_cap_; ++i) {
            if (cond_[i].id == 0) {
                slot = i;
                break;
            }
        }
        // All slots hold history: recycle the oldest finished record.
        if (slot < 0) {
            int64_t oldest = 0;
            for (int i = 0; i < cond_cap_; ++i) {
                if (cond_[i].state == kAutoArmed) continue;
                if (slot < 0 || cond_[i].fired_us < oldest) {
                    slot = i;
                    oldest = cond_[i].fired_us;
                }
            }
        }
        if (slot < 0) return pitlane::kOpsBusy;
        CondRec& r = cond_[slot];
        r = CondRec{};
        r.id = c.id;
        r.name = c.name;
        r.acct = c.acct ? c.acct : 1;
        r.qty = c.qty;
        r.px = c.px;
        r.trig_px = c.trig_px;
        r.side = c.side;
        r.off = c.off;
        r.biz = c.biz;
        r.hedge = c.hedge;
        r.px_mode = c.px_mode;
        r.tif = c.tif;
        r.trig = c.trig;
        r.armed_us = now;
        r.state = kAutoArmed;
        publish_auto();
        return pitlane::kOpsOk;
    }

    int cond_cancel(const pitlane::OpsCommand& c) noexcept {
        for (int i = 0; i < cond_cap_; ++i) {
            if (cond_[i].id != c.id || cond_[i].state != kAutoArmed) continue;
            cond_[i].state = kAutoCancelled;
            publish_auto();
            return pitlane::kOpsOk;
        }
        return pitlane::kOpsBadReq;
    }

    void cond_clear() noexcept {
        for (int i = 0; i < cond_cap_; ++i) {
            if (cond_[i].id != 0 && cond_[i].state == kAutoArmed) cond_[i].state = kAutoCancelled;
        }
    }

    int chase_create(const pitlane::OpsCommand& c, int64_t now) noexcept {
        if (c.name == 0 || !pitlane::known_side(c.side) || c.qty <= 0 || c.step_px < 0 ||
            c.off > static_cast<uint8_t>(pitlane::Off::LocalForceClose)) {
            return pitlane::kOpsBadReq;
        }
        int slot = -1;
        for (int i = 0; i < chase_cap_; ++i) {
            if (chase_[i].id == 0) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            int64_t oldest = 0;
            for (int i = 0; i < chase_cap_; ++i) {
                if (chase_[i].state == kAutoArmed || chase_[i].state == kAutoWorking) continue;
                if (slot < 0 || chase_[i].start_us < oldest) {
                    slot = i;
                    oldest = chase_[i].start_us;
                }
            }
        }
        if (slot < 0) return pitlane::kOpsBusy;
        ChaseRec& r = chase_[slot];
        r = ChaseRec{};
        r.id = c.id;
        r.name = c.name;
        r.acct = c.acct ? c.acct : 1;
        r.qty = c.qty;
        r.step_px = c.step_px;
        r.side = c.side;
        r.off = c.off;
        r.biz = c.biz;
        r.hedge = c.hedge;
        r.px_mode = c.px_mode;
        r.tif = c.tif;
        r.take = c.mode ? 1 : 0;
        r.interval_us = c.slice_us >= 20000 ? c.slice_us : 300000;
        r.start_us = now;
        r.next_us = now;
        r.state = kAutoArmed;
        publish_auto();
        return pitlane::kOpsOk;
    }

    int chase_cancel(const pitlane::OpsCommand& c) noexcept {
        for (int i = 0; i < chase_cap_; ++i) {
            ChaseRec& r = chase_[i];
            if (r.id != c.id) continue;
            if (r.state != kAutoArmed && r.state != kAutoWorking) return pitlane::kOpsBadReq;
            if (r.child != 0 && flow_) (void)flow_->cancel_tag(r.child, now_us());
            r.child = 0;
            r.state = kAutoCancelled;
            publish_auto();
            return pitlane::kOpsOk;
        }
        return pitlane::kOpsBadReq;
    }

    void chase_clear() noexcept {
        for (int i = 0; i < chase_cap_; ++i) {
            ChaseRec& r = chase_[i];
            if (r.id == 0 || (r.state != kAutoArmed && r.state != kAutoWorking)) continue;
            // Children were already withdrawn by the control plane's cancel-all.
            r.child = 0;
            r.state = kAutoCancelled;
        }
    }

    void beat_cond(int64_t now) noexcept {
        for (int i = 0; i < cond_cap_; ++i) {
            CondRec& r = cond_[i];
            if (r.id == 0 || r.state != kAutoArmed) continue;
            int64_t bid = 0, ask = 0, last = 0;
            if (!tick_of_name(series_.find(r.name), bid, ask, last)) continue;
            if (!cond_hit(r.trig, r.trig_px, bid, ask, last)) continue;
            pitlane::OpsCommand d{};
            d.acct = r.acct;
            d.name = r.name;
            d.side = r.side;
            d.qty = r.qty;
            d.px = r.px;
            d.off = r.off;
            d.biz = r.biz;
            d.hedge = r.hedge;
            d.px_mode = r.px_mode;
            d.tif = r.tif;
            uint64_t tag = 0;
            const int rc = cp_.direct_now(d, now, &tag);
            r.code = rc;
            r.fired_us = now;
            r.child = tag;
            if (rc == pitlane::kOpsOk) r.state = kAutoDone;
            else if (rc == pitlane::kOpsHalted) { /* gate closed: stay armed and retry */ }
            else r.state = kAutoRejected;
        }
    }

    int64_t tick_size_of(uint32_t name) const noexcept {
        const pitlane::InstrSpec* s = instr_.by_name(name);
        return s && s->tick > 0 ? s->tick : 1;
    }

    void beat_chase(int64_t now) noexcept {
        for (int i = 0; i < chase_cap_; ++i) {
            ChaseRec& r = chase_[i];
            if (r.id == 0 || (r.state != kAutoArmed && r.state != kAutoWorking)) continue;
            if (r.child != 0) {
                int64_t live_filled = 0, live_qty = 0;
                if (flow_ && flow_->order_live(r.child, live_filled, live_qty)) {
                    r.filled = live_filled;
                    r.state = kAutoWorking;
                } else {
                    pitlane::FlowOrderRow row{};
                    if (flow_ && flow_->order_row(r.child, row)) r.filled = row.filled;
                    r.child = 0;
                }
            }
            if (r.filled >= r.qty) {
                r.state = kAutoDone;
                continue;
            }
            if (!cp_.allow_new_orders()) continue;
            int64_t bid = 0, ask = 0, last = 0;
            if (!tick_of_name(series_.find(r.name), bid, ask, last)) continue;
            const int64_t want = r.side == static_cast<uint8_t>(pitlane::Side::Buy) ? ask : bid;
            if (want <= 0) continue;
            if (r.child != 0) {
                const int64_t step = r.step_px > 0 ? r.step_px : tick_size_of(r.name);
                const int64_t moved = want > r.px ? want - r.px : r.px - want;
                if (r.take || moved < step) continue;
                if (flow_) (void)flow_->cancel_tag(r.child, now);
                r.child = 0;
                r.next_us = now;
            }
            if (now < r.next_us) continue;
            pitlane::OpsCommand d{};
            d.acct = r.acct;
            d.name = r.name;
            d.side = r.side;
            d.qty = r.qty - r.filled;
            d.px = 0;  // the manual book prices off the current top
            d.off = r.off;
            d.biz = r.biz;
            d.hedge = r.hedge;
            d.px_mode = r.px_mode;
            d.tif = r.tif;
            uint64_t tag = 0;
            const int rc = cp_.direct_now(d, now, &tag);
            r.code = rc;
            if (rc == pitlane::kOpsOk) {
                r.child = tag;
                r.px = want;
                r.state = kAutoWorking;
                r.next_us = now + r.interval_us;
            } else if (rc == pitlane::kOpsHalted) {
                r.next_us = now + r.interval_us;
            } else {
                r.state = kAutoRejected;
            }
        }
    }

    void beat_auto(int64_t now) noexcept {
        if (now - last_auto_us_ < 10000) return;
        last_auto_us_ = now;
        beat_cond(now);
        beat_chase(now);
        publish_auto();
    }

    void publish_auto() noexcept {
        const uint64_t s = auto_seq_.load(std::memory_order_relaxed);
        auto_seq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        auto_snap_.n_cond = cond_cap_;
        auto_snap_.n_chase = chase_cap_;
        for (int i = 0; i < cond_cap_; ++i) auto_snap_.cond[i] = cond_[i];
        for (int i = 0; i < chase_cap_; ++i) auto_snap_.chase[i] = chase_[i];
        std::atomic_thread_fence(std::memory_order_release);
        auto_seq_.store(s + 2, std::memory_order_release);
    }

    bool read_auto(AutoSnap& out) const noexcept {
        for (int tries = 0; tries < 8; ++tries) {
            const uint64_t s0 = auto_seq_.load(std::memory_order_acquire);
            if ((s0 & 1u) != 0) continue;
            out = auto_snap_;
            std::atomic_thread_fence(std::memory_order_acquire);
            if (auto_seq_.load(std::memory_order_relaxed) != s0) continue;
            out.seq = s0;
            return true;
        }
        return false;
    }

    static const char* auto_state_name(uint8_t s) noexcept {
        switch (s) {
            case kAutoArmed: return "armed";
            case kAutoWorking: return "working";
            case kAutoDone: return "done";
            case kAutoRejected: return "rejected";
            case kAutoCancelled: return "cancelled";
        }
        return "?";
    }

    void render_auto() noexcept {
        AutoSnap s{};
        const bool ok = read_auto(s);
        Out o{json_, kJsonCap, 0};
        o.add("{\"cond\":[");
        bool first = true;
        for (int i = 0; ok && i < s.n_cond; ++i) {
            const CondRec& r = s.cond[i];
            if (r.id == 0) continue;
            if (!first) o.add(",");
            first = false;
            o.add("{\"id\":%llu,\"name\":%u,\"code\":\"%s\",\"side\":%u,\"qty\":%lld,\"px\":%lld,"
                  "\"trig_px\":%lld,\"trig\":%u,\"state\":\"%s\",\"armed_us\":%lld,\"fired_us\":%lld,"
                  "\"child\":%llu,\"code_rc\":%d}",
                  static_cast<unsigned long long>(r.id), static_cast<unsigned>(r.name), code_of(r.name),
                  static_cast<unsigned>(r.side), static_cast<long long>(r.qty), static_cast<long long>(r.px),
                  static_cast<long long>(r.trig_px), static_cast<unsigned>(r.trig), auto_state_name(r.state),
                  static_cast<long long>(r.armed_us), static_cast<long long>(r.fired_us),
                  static_cast<unsigned long long>(r.child), r.code);
        }
        o.add("],\"chase\":[");
        first = true;
        for (int i = 0; ok && i < s.n_chase; ++i) {
            const ChaseRec& r = s.chase[i];
            if (r.id == 0) continue;
            if (!first) o.add(",");
            first = false;
            o.add("{\"id\":%llu,\"name\":%u,\"code\":\"%s\",\"side\":%u,\"qty\":%lld,\"filled\":%lld,"
                  "\"px\":%lld,\"step_px\":%lld,\"child\":%llu,\"state\":\"%s\",\"take\":%u,\"code_rc\":%d}",
                  static_cast<unsigned long long>(r.id), static_cast<unsigned>(r.name), code_of(r.name),
                  static_cast<unsigned>(r.side), static_cast<long long>(r.qty), static_cast<long long>(r.filled),
                  static_cast<long long>(r.px), static_cast<long long>(r.step_px),
                  static_cast<unsigned long long>(r.child), auto_state_name(r.state),
                  static_cast<unsigned>(r.take), r.code);
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // ---- manual pair packages -------------------------------------------
    // Desk bookkeeping the operator creates, adjusts, and cancels by hand.
    // Persisted next to the other ops files so a restart keeps the book; the
    // file is only touched by the HTTP thread.
    void load_packages() noexcept {
        packages_.reset();
        std::FILE* f = std::fopen(pkg_path_, "r");
        if (!f) return;
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (std::strncmp(p, "pkg", 3) != 0) continue;
            unsigned id = 0;
            unsigned st = 0;
            unsigned a = 0;
            unsigned b = 0;
            long long ratio = 0;
            long long qa = 0;
            long long qb = 0;
            long long fa = 0;
            long long fb = 0;
            long long fx = 0;
            char note[40]{};
            if (std::sscanf(p, "pkg = %u %u %u %u %lld %lld %lld %lld %lld %lld %39s", &id, &st, &a, &b, &ratio, &qa,
                            &qb, &fa, &fb, &fx, note) != 11) {
                continue;
            }
            pitlane::PairPackage row{};
            row.id = id;
            row.state = static_cast<uint8_t>(st);
            row.name_a = a;
            row.name_b = b;
            row.ratio_ppm = ratio;
            row.qty_a = qa;
            row.qty_b = qb;
            row.filled_a = fa;
            row.filled_b = fb;
            row.fx_ppm = fx;
            if (std::strcmp(note, "-") != 0) pitlane::pair_package_note(row.note, sizeof row.note, note);
            (void)packages_.restore(row);
        }
        std::fclose(f);
    }

    void save_packages() noexcept {
        if (!pkg_path_[0]) return;
        std::FILE* f = std::fopen(pkg_path_, "w");
        if (!f) return;
        std::fprintf(f, "# pair packages: id state name_a name_b ratio_ppm qty_a qty_b filled_a filled_b fx_ppm note\n");
        pitlane::PairPackage rows[kPkgCap]{};
        const int n = packages_.list(rows, kPkgCap);
        for (int i = 0; i < n; ++i) {
            const pitlane::PairPackage& r = rows[i];
            std::fprintf(f, "pkg = %u %u %u %u %lld %lld %lld %lld %lld %lld %s\n", r.id,
                         static_cast<unsigned>(r.state), r.name_a, r.name_b, static_cast<long long>(r.ratio_ppm),
                         static_cast<long long>(r.qty_a), static_cast<long long>(r.qty_b),
                         static_cast<long long>(r.filled_a), static_cast<long long>(r.filled_b),
                         static_cast<long long>(r.fx_ppm), r.note[0] ? r.note : "-");
        }
        std::fclose(f);
    }

    // ---- credit terms ----------------------------------------------------
    // A credit adapter fills these from the counter asset query; until one is
    // wired an operator can enter the same fields by hand.
    void load_credit() noexcept {
        credit_.reset();
        std::FILE* f = std::fopen(credit_path_, "r");
        if (!f) return;
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (std::strncmp(p, "term", 4) == 0) {
                unsigned acct = 0;
                unsigned src = 0;
                long long ab = 0;
                long long td = 0;
                long long fd = 0;
                long long sd = 0;
                long long ar = 0;
                long long fq = 0;
                long long sq = 0;
                if (std::sscanf(p, "term = %u %u %lld %lld %lld %lld %lld %lld %lld", &acct, &src, &ab, &td, &fd, &sd,
                                &ar, &fq, &sq) != 9) {
                    continue;
                }
                pitlane::CreditTerms t{};
                t.asset_balance = ab;
                t.total_debt = td;
                t.fund_debt = fd;
                t.stock_debt = sd;
                t.assure_ratio_ppm = ar;
                t.finance_quota = fq;
                t.shortsell_quota = sq;
                t.source = static_cast<uint8_t>(src);
                (void)credit_.set(acct, t);
            } else if (std::strncmp(p, "cash", 4) == 0) {
                unsigned acct = 0;
                long long lq = 0;
                long long sq = 0;
                long long sp = 0;
                if (std::sscanf(p, "cash = %u %lld %lld %lld", &acct, &lq, &sq, &sp) != 4) continue;
                pitlane::CreditCash c{};
                c.long_qty = lq;
                c.short_qty = sq;
                c.special_short = sp;
                (void)credit_.set_cash(acct, c);
            }
        }
        std::fclose(f);
    }

    void save_credit() noexcept {
        if (!credit_path_[0]) return;
        std::FILE* f = std::fopen(credit_path_, "w");
        if (!f) return;
        std::fprintf(f, "# term: acct source asset_balance total_debt fund_debt stock_debt assure_ppm finance_quota "
                        "shortsell_quota\n");
        std::fprintf(f, "# cash: acct long_qty short_qty special_short\n");
        uint32_t accts[8]{};
        pitlane::CreditTerms terms[8]{};
        pitlane::CreditCash cash[8]{};
        const int n = credit_.list(accts, terms, cash, 8);
        for (int i = 0; i < n; ++i) {
            const pitlane::CreditTerms& t = terms[i];
            std::fprintf(f, "term = %u %u %lld %lld %lld %lld %lld %lld %lld\n", accts[i],
                         static_cast<unsigned>(t.source), static_cast<long long>(t.asset_balance),
                         static_cast<long long>(t.total_debt), static_cast<long long>(t.fund_debt),
                         static_cast<long long>(t.stock_debt), static_cast<long long>(t.assure_ratio_ppm),
                         static_cast<long long>(t.finance_quota), static_cast<long long>(t.shortsell_quota));
        }
        for (int i = 0; i < n; ++i) {
            const pitlane::CreditCash& c = cash[i];
            std::fprintf(f, "cash = %u %lld %lld %lld\n", accts[i], static_cast<long long>(c.long_qty),
                         static_cast<long long>(c.short_qty), static_cast<long long>(c.special_short));
        }
        std::fclose(f);
    }

    void load_borrow() noexcept {
        borrow_n_ = 0;
        std::FILE* f = std::fopen(borrow_path_, "r");
        if (!f) return;
        char line[256];
        while (std::fgets(line, sizeof line, f) && borrow_n_ < kBorrowCap) {
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            unsigned acct = 0, name = 0, src = 2;
            long long qty = 0;
            if (std::sscanf(p, "row = %u %u %lld %u", &acct, &name, &qty, &src) < 3) continue;
            if (acct == 0 || name == 0 || qty < 0) continue;
            borrow_[borrow_n_].acct = acct;
            borrow_[borrow_n_].name = name;
            borrow_[borrow_n_].qty = qty;
            borrow_[borrow_n_].source = static_cast<uint8_t>(src == 0 ? 2 : src);
            ++borrow_n_;
        }
        std::fclose(f);
    }

    void save_borrow() noexcept {
        if (!borrow_path_[0]) return;
        std::FILE* f = std::fopen(borrow_path_, "w");
        if (!f) return;
        std::fprintf(f, "# row: acct name qty source\n");
        for (int i = 0; i < borrow_n_; ++i) {
            std::fprintf(f, "row = %u %u %lld %u\n", borrow_[i].acct, borrow_[i].name,
                         static_cast<long long>(borrow_[i].qty), static_cast<unsigned>(borrow_[i].source));
        }
        std::fclose(f);
    }

    int64_t prev_close_of(uint32_t name) const noexcept {
        if (name == 0) return 0;
        if (ct_books_) {
            const pitlane::DepthBook* b = ct_books_->find(name);
            if (b) {
                pitlane::BookView v{};
                b->copy(v);
                if (v.pre_close > 0) return v.pre_close;
            }
        }
        if (market_live_) {
            pitlane::MarketSnap snap{};
            if (market_live_->read(snap)) {
                for (int i = 0; i < pitlane::kMarketBooks; ++i) {
                    if (snap.book[i].name == name && snap.book[i].pre_close > 0) return snap.book[i].pre_close;
                }
            }
        }
        return 0;
    }

    void load_gateways() noexcept {
        if (!gw_.load(gw_path_)) {
            std::printf("[ops] %s not found, no gateways configured\n", gw_path_);
            return;
        }
        for (int i = 0; i < gw_.count(); ++i) {
            const pitlane::GwSpec& spec = gw_.spec(i);
            gw_.set_account_num(i, accs_.resolve(spec.acct));
            // The registry decides which adapters exist; nothing here names a
            // particular venue. A collector row needs a built-in adapter that
            // can expose its raw feed (capability is checked when the role
            // starts). A live row needs a built-in adapter and a host start
            // hook; a test row accepts any registered or virtual adapter.
            const bool collector = spec.kind == pitlane::kGwCollector;
            const bool registered = pitlane::trading::adapter_registered(spec.adapter);
            const bool supported = pitlane::trading::adapter_supported(spec.adapter);
            // A live-env row is startable when the host has a gateway start
            // hook and the adapter is known. Virtual adapters (paper/tape) are
            // host-supported too, so an offline multi-system demo can run the
            // same direct multi-gateway topology without a broker session.
            const bool available = collector ? registered
                                             : (spec.env_bit == pitlane::kEnvLive ? (supported && hooks_.start != nullptr)
                                                                                  : supported);
            gw_.set_available(i, available);
            if (!available) {
                gw_.mark(i, pitlane::kGwStopped, "adapter unavailable", now_us());
            } else if (spec.auto_start && spec.env_bit == (paper_ ? pitlane::kEnvTest : pitlane::kEnvLive)) {
                (void)start_gateway(i, now_us());
            } else {
                gw_.mark(i, pitlane::kGwStopped, spec.auto_start ? "other mode" : "stopped", now_us());
            }
        }
    }

    int start_gateway(int i, int64_t now) noexcept {
        if (i < 0 || i >= gw_.count()) return 1;
        if (!gw_.spec(i).available) {
            gw_.mark(i, pitlane::kGwFailed, "adapter unavailable", now);
            return 1;
        }
        if (effective_state(i) == pitlane::kGwRunning) return 0;
        gw_.mark(i, pitlane::kGwStarting, "starting", now);
        int rc = 0;
        // A paper deployment with several counters routes by account, so the
        // host supplies the same start/stop hooks as a live gateway. Without
        // hooks the flag-only paper book keeps its old behaviour.
        if (hooks_.start) {
            rc = hooks_.start(hooks_.user, gw_.spec(i).id);
        } else if (paper_) {
            gw_on_[i] = true;
        } else {
            rc = 1;
        }
        gw_.mark(i, rc == 0 ? pitlane::kGwRunning : pitlane::kGwFailed, rc == 0 ? "running" : "start failed", now);
        std::printf("[ops] gateway %s %s\n", gw_.spec(i).id, rc == 0 ? "started" : "start failed");
        (void)alarms_.push(pitlane::kAlarmGateway, rc == 0 ? pitlane::kAlarmInfo : pitlane::kAlarmWarn,
                           gw_.spec(i).env_bit, now, "gateway %s %s", gw_.spec(i).id,
                           rc == 0 ? "started" : "start failed");
        return rc;
    }

    // A restart is a stop followed by a start, run the same way an operator would
    // do it by hand. It exists because reloading an adapter's own conf is only
    // picked up by a fresh session: a gateway that was started before a config
    // edit keeps the old venue and credentials until it reconnects.
    // The two halves are reported separately, so a stop that succeeds and a start
    // that fails leaves the row `failed` with the reason rather than looking like
    // nothing happened.
    int restart_gateway(int i, int64_t now) noexcept {
        if (i < 0 || i >= gw_.count()) return 1;
        if (!gw_.spec(i).available) {
            gw_.mark(i, pitlane::kGwFailed, "adapter unavailable", now);
            return 1;
        }
        if (cluster_share_) {
            // The shared board carries a single restart command so the owning
            // process performs one stop/reap/spawn cycle. Issuing stop+start as
            // two commands races: a host that polls between them can consume
            // the start while the old pid is still alive and never restart.
            trading_mp::mp_gw_cmd_send(cluster_share_, gw_.spec(i).id, 2);
            gw_.mark(i, pitlane::kGwStarting, "restarting", now);
            std::printf("[ops] gateway %s restart queued\n", gw_.spec(i).id);
            (void)alarms_.push(pitlane::kAlarmGateway, pitlane::kAlarmInfo, gw_.spec(i).env_bit, now,
                               "gateway %s restart queued", gw_.spec(i).id);
            return 0;
        }
        const int sr = stop_gateway(i, now);
        if (sr != 0) return sr;
        return start_gateway(i, now);
    }

    int stop_gateway(int i, int64_t now) noexcept {
        if (i < 0 || i >= gw_.count()) return 1;
        if (effective_state(i) == pitlane::kGwStopped) return 0;
        int rc = 0;
        if (hooks_.stop) {
            rc = hooks_.stop(hooks_.user, gw_.spec(i).id);
        } else if (paper_) {
            gw_on_[i] = false;
        } else {
            rc = 1;
        }
        gw_.mark(i, rc == 0 ? pitlane::kGwStopped : pitlane::kGwFailed, rc == 0 ? "stopped" : "stop failed", now);
        std::printf("[ops] gateway %s %s\n", gw_.spec(i).id, rc == 0 ? "stopped" : "stop failed");
        (void)alarms_.push(pitlane::kAlarmGateway, rc == 0 ? pitlane::kAlarmInfo : pitlane::kAlarmWarn,
                           gw_.spec(i).env_bit, now, "gateway %s %s", gw_.spec(i).id,
                           rc == 0 ? "stopped" : "stop failed");
        return rc;
    }

    void audit_risk(uint8_t code, int64_t now) noexcept {
        pitlane::OpsAuditRec rec{};
        rec.seq = ch_.alloc_seq();
        rec.code = code;
        rec.kind = 0xfe;
        rec.stamp_us = now;
        ch_.audit(rec);
    }

    // Audit row for a configuration edit that does not travel through the command
    // queue. Kind 0xfd marks it apart from trade commands (0..n) and risk events
    // (0xfe), so the events view can name the operator and the request without
    // pretending the change was an order.
    void audit_op(const pitlane::OpsSession& sess, const char* what, const char* detail) noexcept {
        pitlane::OpsAuditRec rec{};
        rec.seq = ch_.alloc_seq();
        rec.code = 0;
        rec.kind = 0xfd;
        rec.stamp_us = now_us();
        std::snprintf(rec.user, sizeof rec.user, "%s", sess.user);
        std::snprintf(rec.req, sizeof rec.req, "%s %s", what ? what : "", detail ? detail : "");
        std::snprintf(rec.rsp, sizeof rec.rsp, "ok");
        ch_.audit(rec);
        note_who(rec.seq, sess.user, rec.req, what ? what : "");
    }

    static int beat_cb(void* user, int64_t now_us, pitlane::FullFlow& flow) noexcept {
        return static_cast<SimOpsImpl*>(user)->on_beat(flow, now_us);
    }

    // TSC 未标定时所有逐跳统计直接跳过，不影响交易链路。
    uint64_t ns_of(uint64_t begin, uint64_t end) const noexcept {
        uint64_t ns = 0;
        (void)pitlane::scale_span(scale_, begin, end, ns);
        return ns;
    }
    uint64_t ns_abs(uint64_t c) const noexcept { return ns_of(0, c); }

    // 把新增告警同步进日志索引，便于统一检索。
    void log_alarms() noexcept {
        pitlane::Alarm a[8]{};
        const int n = alarms_.recent(a, 8, log_alarm_seq_, 0xff, false);
        for (int i = 0; i < n; ++i) {
            logs_.add(a[i].stamp_us, a[i].sev >= pitlane::kAlarmWarn ? pitlane::kLogWarn : pitlane::kLogInfo,
                      pitlane::kLogRisk, a[i].text);
            log_alarm_seq_ = a[i].seq;
        }
    }

    // 主机采样要读 /proc 与 statfs，放到独立线程每秒做一次；交易线程只取最新一份。
    // 序号为偶数是稳定快照，与 MarketBoard 的 seqlock 用法一致。
    struct SamplerPost {
        pitlane::HostSample host{};
        pitlane::HealthSample health{};
        bool health_ok{false};
    };

    void start_sampler() noexcept {
        if (sampler_.joinable()) return;
        try {
            sampler_ = std::thread(&SimOpsImpl::sample_loop, this);
        } catch (...) {
            std::printf("[ops] host sampler thread failed to start; health telemetry disabled\n");
        }
    }

    void stop_sampler() noexcept {
        sampler_stop_.store(true, std::memory_order_relaxed);
        if (sampler_.joinable()) sampler_.join();
    }

    void sample_loop() noexcept {
        while (!sampler_stop_.load(std::memory_order_relaxed)) {
            const int64_t now = SimOpsImpl::now_us();
            SamplerPost p{};
            (void)pitlane::host_sample(p.host);
            p.health_ok = pitlane::health_sample(p.health, now);
            const uint64_t v = sample_seq_.load(std::memory_order_relaxed);
            sample_seq_.store(v + 1, std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_release);
            sample_post_ = p;
            std::atomic_thread_fence(std::memory_order_release);
            sample_seq_.store(v + 2, std::memory_order_release);

            for (int i = 0; i < 5 && !sampler_stop_.load(std::memory_order_relaxed); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
        }
    }

    void apply_sample(int64_t now_us) noexcept {
        const uint64_t s0 = sample_seq_.load(std::memory_order_acquire);
        if ((s0 & 1u) != 0 || s0 == sample_seen_) return;
        const SamplerPost p = sample_post_;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (sample_seq_.load(std::memory_order_relaxed) != s0) return;
        sample_seen_ = s0;
        host_ = p.host;
        if (!p.health_ok) return;
        health_ = p.health;
        pitlane::health_eval(health_, health_limits_, health_st_);
        // One alarm per upward transition; recovery clears silently.
        if (health_st_.level > last_health_level_) {
            (void)alarms_.push(pitlane::kAlarmLink,
                               health_st_.level >= 2 ? pitlane::kAlarmCritical : pitlane::kAlarmWarn,
                               paper_ ? pitlane::kEnvTest : pitlane::kEnvLive, now_us,
                               "host %s bits %u cpu %d mem %d disk %d fds %d",
                               health_st_.level >= 2 ? "critical" : "warn",
                               static_cast<unsigned>(health_st_.bits), health_.cpu_ppm, health_.mem_ppm,
                               health_.disk_used_ppm, health_.fds);
        }
        last_health_level_ = health_st_.level;
    }

    // Rebuilds the operator board: one indicator row per host signal with its
    // warn and critical bands, then the risk table folded over every axis the
    // console can answer from its own counters. Runs on the trading thread at
    // the sampler cadence, so the HTTP thread only reads published rows.
    // Ceilings the indicator board compares against, kept in Rms units. A zero
    // entry leaves that indicator untripped, so an unset limit never alarms.
    void sync_risk_limits() noexcept {
        const pitlane::RmsLimits& l = flow_ ? flow_->rms().limits() : pitlane::RmsLimits{};
        risk_limits_[0] = 0;                    // place count: no ceiling
        risk_limits_[1] = 0;                    // cancel count: no ceiling
        risk_limits_[2] = pol_.limits.count_cancel_ratio_ppm;
        risk_limits_[3] = l.max_daily_notional; // daily placed amount
        risk_limits_[4] = 0;
        risk_limits_[5] = pol_.limits.amount_cancel_ratio_ppm;
        risk_limits_[6] = l.max_orders_per_sec;
        risk_limits_[10] = pol_.limits.order_cnt_1m;
        risk_limits_[11] = pol_.limits.place_amount_1m;
        risk_limits_[14] = pol_.limits.cancel_cnt_1s;
        // Position and notional rows are aggregates: `position_qty` sums a whole
        // product class and `order_notional` is the mark-to-market of that book. The
        // Rms ceilings are a per-order qty/notional cap and a per-name position cap,
        // so neither describes an aggregate and comparing them would report a
        // healthy book as breached. A desk that wants to bound an aggregate states
        // the band in monitor.conf, where the axis and bucket are known.
        risk_limits_[7] = 0;
        risk_limits_[8] = 0;
        risk_limits_[9] = 0;
    }

    // Indicators folded over the risk buckets. Each band comes from monitor.conf
    // when the file states one and from the compiled ceiling otherwise, resolved
    // per indicator so a deployment can tighten one indicator of a bucket without
    // silently clearing the rest. Returns the number of rows written to `out`.
    int fold_risk_rows(const pitlane::RiskBucketIn* buckets, int nb, pitlane::IndicatorRow* out, int cap) noexcept {
        if (!out || cap <= 0) return 0;
        int rn = 0;
        for (int k = 0; k < nb && rn < cap; ++k) {
            int64_t warn[pitlane::kRiskIndicatorCount]{};
            int64_t crit[pitlane::kRiskIndicatorCount]{};
            const char* axis = pitlane::risk_axis_name(buckets[k].axis);
            for (int i = 0; i < pitlane::kRiskIndicatorCount; ++i) {
                // The compiled ceiling is the fallback, with its warning band at
                // 80% so the board and the alarm ring agree about "getting close".
                int64_t w = risk_limits_[i] > 0 ? risk_limits_[i] / 5 * 4 : 0;
                int64_t c = risk_limits_[i];
                (void)mon_conf_.resolve(axis, buckets[k].key, pitlane::risk_indicator_name(i), w, c);
                warn[i] = w;
                crit[i] = c;
            }
            rn += pitlane::risk_fold_bucket_bands(buckets[k], warn, crit, out + rn, cap - rn);
        }
        return rn;
    }

    // Buckets the flow gate cannot answer, folded from what this process owns: the
    // strategy rows carry per-strategy position and order counts, and the PMS plus
    // the instrument registry give a position per product class. A counter with no
    // source stays at zero rather than being invented, so a page reading "0 cancels"
    // means "not measured here", never "measured as zero".
    int fold_owned_buckets(const pitlane::FullFlow& flow, pitlane::RiskBucketIn* out, int cap) noexcept {
        if (!out || cap <= 0) return 0;
        int n = 0;
        const auto put = [&](pitlane::RiskAxis axis, const char* key) -> pitlane::RiskBucketIn* {
            if (n >= cap) return nullptr;
            pitlane::RiskBucketIn& b = out[n++];
            b = pitlane::RiskBucketIn{};
            b.axis = axis;
            std::snprintf(b.key, sizeof b.key, "%s", key);
            return &b;
        };

        // Product axis: one bucket per instrument class, position and notional
        // folded from the PMS at the latest mark. Class is a stable, low-cardinality
        // key, which is what a desk actually bounds.
        struct ClassAgg {
            int64_t qty{0};
            int64_t notional{0};
        };
        ClassAgg by_class[pitlane::kInstrClassCount]{};
        int64_t strat_orders[pitlane::kInstrClassCount]{};
        int prod_idx[pitlane::kInstrClassCount];
        for (int k = 0; k < pitlane::kInstrClassCount; ++k) prod_idx[k] = -1;
        for (int r = 0; r < flow.pms().size(); ++r) {
            const pitlane::PmsPos& pm = flow.pms().at(r);
            const int64_t net = pm.long_qty - pm.short_qty;
            if (net == 0) continue;
            const pitlane::InstrSpec* spec = instr_.by_name(pm.name);
            const uint8_t klass = spec ? spec->klass : pitlane::kInstrOther;
            if (klass >= pitlane::kInstrClassCount) continue;
            const int64_t mark = mark_of(pm.name);
            ClassAgg& agg = by_class[klass];
            agg.qty += net;
            if (mark > 0) {
                const int64_t mult = spec && spec->mult > 0 ? spec->mult : 1;
                agg.notional += net * mark * mult;
            }
        }
        for (uint8_t k = 0; k < pitlane::kInstrClassCount; ++k) {
            if (by_class[k].qty == 0 && by_class[k].notional == 0) continue;
            char key[pitlane::kIndicatorKeyLen];
            std::snprintf(key, sizeof key, "prod=%s", pitlane::instr_class_name(k));
            if (pitlane::RiskBucketIn* b = put(pitlane::RiskAxis::Product, key)) {
                b->position_qty = by_class[k].qty;
                b->order_notional = by_class[k].notional;
                prod_idx[k] = n - 1;
            }
        }

        // Strategy axes: in-process rows and out-of-process seat rows both carry
        // per-strategy counts and position, so the strategy, product&strategy and
        // account&strategy buckets describe every running strategy. Order counts
        // stand in for placed quantity; cancels are not kept per strategy, so the
        // ratio rows stay at zero instead of guessing.
        StratView srows[kStratHistSlots];
        const uint8_t env = paper_ ? pitlane::kEnvTest : pitlane::kEnvLive;
        const int sn = collect_strategy_rows(env, srows, kStratHistSlots);
        for (int i = 0; i < sn; ++i) {
            const pitlane::StratRow& row = srows[i].row;
            const pitlane::InstrSpec* spec = instr_.by_name(row.instrument);
            const uint8_t klass = spec ? spec->klass : pitlane::kInstrOther;
            if (klass < pitlane::kInstrClassCount) strat_orders[klass] += row.orders;

            char key[pitlane::kIndicatorKeyLen];
            std::snprintf(key, sizeof key, "strat=%s", row.id);
            if (pitlane::RiskBucketIn* b = put(pitlane::RiskAxis::Strategy, key)) {
                b->place_cnt = row.orders;
                b->position_qty = row.position;
            }

            std::snprintf(key, sizeof key, "prod=%s;strat=%s", pitlane::instr_class_name(klass), row.id);
            if (pitlane::RiskBucketIn* b = put(pitlane::RiskAxis::ProductStrategy, key)) {
                b->place_cnt = row.orders;
                b->position_qty = row.position;
            }

            if (row.acct != 0) {
                std::snprintf(key, sizeof key, "acct=%u;strat=%s", row.acct, row.id);
                if (pitlane::RiskBucketIn* b = put(pitlane::RiskAxis::AccountStrategy, key)) {
                    b->place_cnt = row.orders;
                    b->position_qty = row.position;
                }
            }
        }
        for (uint8_t k = 0; k < pitlane::kInstrClassCount; ++k) {
            if (prod_idx[k] >= 0) out[prod_idx[k]].place_cnt = strat_orders[k];
        }
        return n;
    }

    void publish_monitor(const pitlane::FullFlow& flow, int64_t now_us) noexcept {
        monitor_.begin();
        pitlane::IndicatorRow row{};
        pitlane::IndicatorRow host_rows[16]{};
        const int hn = pitlane::indicators_from_health(health_, health_limits_, host_rows, 16);
        for (int i = 0; i < hn; ++i) (void)monitor_.add(host_rows[i]);

        sync_risk_limits();
        // Flow and risk buckets. Account and account+market come from the gate's own
        // counters; product, strategy, product&strategy and account&strategy come
        // from the PMS, the instrument registry and the strategy rows. A bucket this
        // process cannot answer is simply absent rather than reported as zero.
        pitlane::IndicatorRow risk_rows[pitlane::kMonitorRows]{};
        pitlane::RiskBucketIn all[32]{};
        int bn = 0;
        for (int i = 0; i < accs_.count() && i < 8; ++i) {
            const uint32_t acct = accs_.spec(i).num;
            pitlane::RiskBucketIn tmp[4]{};
            const int nb = pitlane::risk_flow_buckets(pre_.flow(), acct, 1, now_us, tmp, 4);
            for (int k = 0; k < nb && bn < 32; ++k) all[bn++] = tmp[k];
        }
        bn += fold_owned_buckets(flow, all + bn, 32 - bn);
        // Account and account&market buckets come from the gate counters and do
        // not know book positions; fold the same PMS exposure product uses into
        // them so account and product axes report the same desk position.
        struct AcctPosAgg {
            uint32_t acct{0};
            int64_t qty{0};
            int64_t notional{0};
        };
        AcctPosAgg apos[8]{};
        int n_apos = 0;
        for (int r = 0; r < flow.pms().size(); ++r) {
            const pitlane::PmsPos& pm = flow.pms().at(r);
            const int64_t net = pm.long_qty - pm.short_qty;
            if (net == 0) continue;
            int ai = -1;
            for (int k = 0; k < n_apos; ++k)
                if (apos[k].acct == pm.acct) { ai = k; break; }
            if (ai < 0) {
                if (n_apos >= 8) continue;
                ai = n_apos++;
                apos[ai].acct = pm.acct;
            }
            apos[ai].qty += net;
            const pitlane::InstrSpec* spec = instr_.by_name(pm.name);
            const int64_t mark = mark_of(pm.name);
            if (mark > 0) {
                const int64_t mult = spec && spec->mult > 0 ? spec->mult : 1;
                apos[ai].notional += net * mark * mult;
            }
        }
        for (int i = 0; i < bn; ++i) {
            pitlane::RiskBucketIn& b = all[i];
            if (b.axis != pitlane::RiskAxis::Account && b.axis != pitlane::RiskAxis::AccountMarket) continue;
            const char* p = std::strstr(b.key, "acct=");
            if (!p) continue;
            const uint32_t an = static_cast<uint32_t>(std::strtoul(p + 5, nullptr, 10));
            for (int k = 0; k < n_apos; ++k) {
                if (apos[k].acct != an) continue;
                b.position_qty = apos[k].qty;
                b.order_notional = apos[k].notional;
                break;
            }
        }
        int rn = 0;
        {
            MonGuard g(mon_lock_);
            rn = fold_risk_rows(all, bn, risk_rows, pitlane::kMonitorRows);
            for (int i = 0; i < rn; ++i) {
                // The per-bucket series is what lets the console show a ratio
                // climbing instead of only the instant value.
                (void)hist_.add(risk_rows[i], now_us);
            }
        }
        pitlane::risk_sort(risk_rows, rn);
        for (int i = 0; i < rn; ++i) (void)monitor_.add(risk_rows[i]);
        monitor_.finish();

        // One history row per beat with the headline totals, so the console can
        // show a trend instead of only the current value.
        pitlane::RiskPoint pt{};
        pt.stamp_us = now_us;
        // Roll every account axis into one headline row: a trend line wants the
        // desk total, not one bucket. The first account bucket is enough because
        // a single-account deployment is the common case, and the counts are
        // summed below when several accounts trade.
        for (int i = 0; i < rn; ++i) {
            const pitlane::IndicatorRow& r = risk_rows[i];
            if (r.group != pitlane::IndicatorGroup::Risk) continue;
            if (r.axis != pitlane::RiskAxis::Account) continue;
            if (std::strcmp(r.name, "total_place_cnt") == 0) pt.place_cnt += r.current;
            else if (std::strcmp(r.name, "total_cancel_cnt") == 0) pt.cancel_cnt += r.current;
            else if (std::strcmp(r.name, "total_place_amount") == 0) pt.place_amount += r.current;
            else if (std::strcmp(r.name, "total_cancel_amount") == 0) pt.cancel_amount += r.current;
            else if (std::strcmp(r.name, "count_cancel_ratio") == 0) pt.count_ratio_ppm = static_cast<int32_t>(r.current);
            else if (std::strcmp(r.name, "amount_cancel_ratio") == 0) pt.amount_ratio_ppm = static_cast<int32_t>(r.current);
        }
        pt.tripped = static_cast<uint8_t>(monitor_.tripped() > 255 ? 255 : monitor_.tripped());
        pt.worst = monitor_.worst_level();
        risk_hist_.add(pt);
    }

    int on_beat(pitlane::FullFlow& flow, int64_t now_us) noexcept {
        pitlane::FlowCounters c{};
        flow.counters(c);
        // The heartbeat must be stamped on the wall clock the sampler reads. A
        // replay or paper run drives `now_us` from the tape, so beating with it
        // would make the age meaningless (an epoch-scale number that always
        // reads as a breach).
        const int64_t wall = SimOpsImpl::now_us();
        pitlane::health_beat(wall);
        apply_sample(wall);        // The operator board is rebuilt once a second so the console always has a
        // current indicator table without polling the sampler itself.
        if (wall - last_monitor_us_ >= 1000000) {
            last_monitor_us_ = wall;
            publish_monitor(flow, now_us);
            publish_groups(flow, now_us);
        }
        last_beat_us_.store(SimOpsImpl::now_us(), std::memory_order_relaxed);

        // The console selected an instrument: give it a quote ring on the
        // trading thread so the fixed series table stays single-writer. The
        // feed pins the same name in its hot-book window.
        const uint32_t focus = focus_req_.exchange(0, std::memory_order_acq_rel);
        if (focus != 0) {
            (void)series_.focus(focus);
            focus_name_.store(focus, std::memory_order_release);
        }

        refresh_live_book(flow, now_us);
        const bool live_book = !paper_ && book_synced_;
        const int64_t equity = live_book ? live_equity_ : equity_base_ + c.realized + c.unrealized;
        const int64_t day_pnl = live_book ? live_day_pnl_ : c.realized + c.unrealized;
        if (equity > peak_equity_) peak_equity_ = equity;

        pitlane::RiskInputs rin{};
        rin.equity = equity;
        rin.peak_equity = peak_equity_;
        rin.daily_pnl = day_pnl;
        rin.order_count_1s = c.rate_1s;
        // The reject-rate guard watches counterparty quality. Local RMS
        // refusals (capacity, guard, cash) never reach the venue, so mixing
        // them in latches the guard on its own rejections and cannot recover:
        // blocked orders keep the ratio high while the sample stops growing.
        rin.rejects = c.rejects;
        rin.orders = c.submitted;
        rin.now_us = now_us;
        rin.last_tick_us = paper_ ? now_us : c.last_tick_us;
        rin.md_up = paper_ || pol_.stale_tick_us <= 0
                        ? true
                        : (c.last_tick_us > 0 && now_us - c.last_tick_us <= pol_.stale_tick_us);
        rin.td_up = true;

        pitlane::StatusSnapshot snap{};
        (void)cp_.on_beat(now_us, rin, snap);
        manual_baskets_active_.store(cp_.manual().baskets_active(), std::memory_order_relaxed);
        manual_algos_active_.store(cp_.manual().algos_active(), std::memory_order_relaxed);
        beat_auto(now_us);
        scan_file_orders(wall);
        // Session frames: this is the only writer, so the HTTP threads can read
        // the rows without a lock. A rebuild happens at startup, on a reload,
        // and once when the wall-clock date rolls over.
        if (session_dirty_.load(std::memory_order_acquire) || SimOpsImpl::now_us() - last_session_us_ >= 2000000) {
            last_session_us_ = SimOpsImpl::now_us();
            int32_t ymd = 0;
            int32_t sec = 0;
            if (pitlane::session_clock(last_session_us_, ymd, sec) &&
                (session_dirty_.load(std::memory_order_acquire) ||
                 ymd != session_day_.load(std::memory_order_acquire))) {
                publish_sessions(ymd);
            }
        }

        if (now_us - last_risk_us_ >= 1000000) {
            last_risk_us_ = now_us;
            pitlane::RiskEvent ev{};
#ifdef PITLANE_LATENCY_PROBES
            uint64_t r0 = 0;
            uint64_t r1 = 0;
            if (scale_ok_) (void)pitlane::cycles_ordered(r0);
#endif
            pitlane::RiskAction act = pitlane::RiskAction::Ok;
            if (live_feed_ && !book_synced_) {
                // A half-built book must not pass pretrade limits: hold new
                // orders until the account and position halves both reply.
                ev.stamp_us = now_us;
                ev.level = static_cast<uint8_t>(pitlane::RiskAction::BlockNew);
                std::snprintf(ev.text, sizeof ev.text, "syncing broker book");
                act = pitlane::RiskAction::BlockNew;
            } else {
                act = guard_.evaluate(rin, ev);
            }
            cp_.apply_risk(act, ev, now_us);
#ifdef PITLANE_LATENCY_PROBES
            if (scale_ok_) {
                (void)pitlane::cycles_ordered(r1);
                hops_.note(pitlane::kHopRisk, ns_of(r0, r1));
            }
#endif
            if ((act == pitlane::RiskAction::BlockNew || act == pitlane::RiskAction::Halt) &&
                ev.code != last_risk_code_) {
                last_risk_code_ = ev.code;
                pitlane::OpsAuditRec rec{};
                rec.seq = ch_.alloc_seq();
                rec.code = ev.code;
                rec.kind = 0xff;
                rec.stamp_us = now_us;
                ch_.audit(rec);
                (void)alarms_.push(pitlane::kAlarmRisk, pitlane::kAlarmWarn,
                                   paper_ ? pitlane::kEnvTest : pitlane::kEnvLive, now_us,
                                   "risk action %u code %u", static_cast<unsigned>(act),
                                   static_cast<unsigned>(ev.code));
            } else if (act == pitlane::RiskAction::Ok) {
                last_risk_code_ = 0;
            }
        }

        // 逐跳计时覆盖控制台 beat 循环：行情维护 → 策略 → 清结算 → 快照发布。
#ifdef PITLANE_LATENCY_PROBES
        uint64_t c0 = 0;
        uint64_t c1 = 0;
        uint64_t c2 = 0;
        uint64_t c3 = 0;
        uint64_t c4 = 0;
        const bool tm = scale_ok_;
        if (tm) (void)pitlane::cycles_ordered(c0);
#else
        const bool tm = false;
        (void)tm;
#endif
        watch_market(now_us);
#ifdef PITLANE_LATENCY_PROBES
        if (tm) (void)pitlane::cycles_ordered(c1);
#endif
        drain_strategies(now_us);
        run_strategies(*flow_, now_us);
        sample_strategy_history(now_us);
#ifdef PITLANE_LATENCY_PROBES
        if (tm) (void)pitlane::cycles_ordered(c2);
#endif
        drain_cash(now_us);
        align_live_clearing(now_us);
        refresh_clearing(now_us);
        if (ledger_poll_ && now_us - last_ledger_us_ >= 5000000) {
            last_ledger_us_ = now_us;
            ledger_poll_(ledger_user_);
        }
#ifdef PITLANE_LATENCY_PROBES
        if (tm) (void)pitlane::cycles_ordered(c3);
#endif
        fill(snap, flow, c, now_us);
        board_.publish(snap);
#ifdef PITLANE_LATENCY_PROBES
        if (tm) {
            (void)pitlane::cycles_ordered(c4);
            hops_.note(pitlane::kHopBook, ns_of(c0, c1));
            hops_.note(pitlane::kHopSignal, ns_of(c1, c2));
            hops_.note(pitlane::kHopEncode, ns_of(c2, c3));
            hops_.note(pitlane::kHopWireOut, ns_of(c3, c4));
            hops_.note_total(ns_of(c0, c4));
        }
#endif
        // 日志索引只在 HTTP 线程写，避免交易线程与检索线程同时改环形缓冲。
        return 0;
    }

    int64_t mark_of(uint32_t name) const noexcept {
        for (int i = 0; i < series_.count(); ++i) {
            if (series_.name_at(i) != name) continue;
            const pitlane::SeriesRing<2048>& ring = series_.ring_at(i);
            if (ring.size() == 0) return 0;
            return ring.at(ring.size() - 1).last;
        }
        return 0;
    }

    // ---- strategy instances (trading thread) ----

    static bool factor_insert(void* host, const pitlane::Intent& in) noexcept {
        auto* rt = static_cast<StratRt*>(host);
        if (!rt || !rt->flow) return false;
        pitlane::Intent copy = in;
        if (rt->id[0]) rt->flow->set_next_strat_tag(rt->id);
        const int64_t now = copy.stamp_us > 0 ? copy.stamp_us : 1;
        return rt->flow->submit_manual(copy, now) == 0;
    }

    static void feed_strat(StratRt& rt, uint32_t name, const pitlane::SeriesTick& t) noexcept {
        pitlane::Quote q{};
        q.name = name;
        q.bid_px = t.bid;
        q.ask_px = t.ask;
        q.last_px = t.last;
        q.bid_qty = t.bid_qty > 0 ? t.bid_qty : 1;
        q.ask_qty = t.ask_qty > 0 ? t.ask_qty : 1;
        q.exch_us = t.ts_us > 0 ? t.ts_us : 1;
        q.local_us = q.exch_us;
        rt.factor.on_quote(q);
        rt.last_factor = rt.factor.last_signal;
        if (rt.factor.last_emit > rt.last_sig_us) {
            rt.last_sig_us = rt.factor.last_emit;
            rt.signals = rt.factor.orders;
        }
        rt.orders = rt.factor.orders;
    }

    static void config_strat(StratRt& rt, const pitlane::StratSpec& s) noexcept {
        if (s.kind == pitlane::kStratPairKind) {
            pitlane::PairCfg pc{};
            pc.name_a = s.instrument;
            pc.name_b = s.instrument_b;
            pc.acct = s.acct;
            pc.qty_a = s.qty;
            pc.ratio_ppm = s.ratio_ppm;
            pc.window = s.window;
            pc.entry_z_ppm = s.threshold_ppm;
            pc.exit_z_ppm = s.threshold_ppm / 4;
            pc.stop_z_ppm = s.threshold_ppm * 2;
            pc.cooldown_us = s.cooldown_us;
            pc.leg_timeout_us = 2000000;
            pc.max_stale_us = 5000000;
            pc.max_skew_us = 500000;
            pc.max_hold_us = 60000000;
            (void)rt.pair.open(pc);
            return;
        }
        rt.factor = trading_same::FactorStrategy{};
        rt.factor.host = &rt;
        rt.factor.insert_fn = &factor_insert;
        std::snprintf(rt.id, sizeof rt.id, "%s", s.id);
        rt.factor.name = s.instrument;
        rt.factor.acct = s.acct;
        rt.factor.qty = s.qty > 0 ? s.qty : 1;
        rt.factor.threshold_ppm = s.threshold_ppm > 0 ? s.threshold_ppm : 1;
        rt.factor.cooldown_us = s.cooldown_us;
        rt.factor.sign = s.sign < 0 ? -1 : 1;
        rt.factor.src = static_cast<uint8_t>(pitlane::Src::Auto);
        (void)rt.factor.arm(s.kind, s.window);
    }

    void sync_factor_reports(pitlane::FullFlow& flow) noexcept {
        pitlane::FlowOrderRow rows[pitlane::FullFlow::kRecentOrders]{};
        const int n = flow.recent_orders(rows, pitlane::FullFlow::kRecentOrders);
        if (n <= 0) return;
        for (int slot = 0; slot < pitlane::StrategyRegistry::kMaxStrategies; ++slot) {
            if (!strategies_.used(slot)) continue;
            if (strategies_.spec(slot).kind == pitlane::kStratPairKind) continue;
            StratRt& rt = strat_rt_[slot];
            if (rt.factor.working == 0) continue;
            for (int i = 0; i < n; ++i) {
                if (rows[i].tag != rt.factor.working) continue;
                const auto phase = static_cast<pitlane::Phase>(rows[i].phase);
                if (phase != pitlane::Phase::Filled && phase != pitlane::Phase::Denied &&
                    phase != pitlane::Phase::Cancelled && phase != pitlane::Phase::Expired) {
                    break;
                }
                pitlane::Report rep{};
                rep.tag = rows[i].tag;
                rep.name = rows[i].name;
                rep.side = rows[i].side;
                rep.phase = rows[i].phase;
                rep.px = rows[i].px;
                rep.qty = rows[i].filled > 0 ? rows[i].filled : rows[i].qty;
                rep.stamp_us = rows[i].updated_us > 0 ? rows[i].updated_us : 1;
                rt.factor.on_report(rep);
                break;
            }
        }
    }

    static void feed_pair(StratRt& rt, uint8_t leg, const pitlane::SeriesTick& t) noexcept {
        pitlane::PairTick q{};
        q.bid = t.bid;
        q.ask = t.ask;
        q.ts_us = t.ts_us;
        rt.pair.on_quote(leg, q);
    }

    void reset_strat(int slot, int64_t now) noexcept {
        StratRt& rt = strat_rt_[slot];
        rt = StratRt{};
        rt.started_us = now;
        rt.flow = flow_;
        const pitlane::StratSpec& s = strategies_.spec(slot);
        config_strat(rt, s);
        if (s.kind == pitlane::kStratPairKind) {
            link_backfill(rt, 0, s.instrument);
            link_backfill(rt, 1, s.instrument_b);
            return;
        }
        pitlane::SeriesRing<2048>* ring = series_.find(s.instrument);
        if (!ring) return;
        const int size = ring->size();
        const int from = size > 256 ? size - 256 : 0;
        for (int i = from; i < size; ++i) feed_strat(rt, s.instrument, ring->at(i));
        rt.cursor = size;
    }

    void link_backfill(StratRt& rt, uint8_t leg, uint32_t name) noexcept {
        pitlane::SeriesRing<2048>* ring = series_.find(name);
        if (!ring) return;
        const int size = ring->size();
        const int from = size > 256 ? size - 256 : 0;
        for (int i = from; i < size; ++i) feed_pair(rt, leg, ring->at(i));
        (leg == 0 ? rt.cursor : rt.cursor_b) = size;
    }

    // A registry strategy that keeps rejecting is paused for a cooldown.
    // Manual tickets and the built-in flow keep their own independent gates.
    void note_strat_result(StratRt& rt, const pitlane::StratSpec& s, bool rejected, int64_t now) noexcept {
        if (!rt.breaker.on_result(rejected, pol_.strategy_breaker != 0, pol_.strategy_reject_limit,
                                  pol_.strategy_pause_us, now))
            return;
        (void)alarms_.push(pitlane::kAlarmReject, pitlane::kAlarmCritical,
                           paper_ ? pitlane::kEnvTest : pitlane::kEnvLive, now,
                           "strategy %s breaker: %d consecutive rejects", s.id, pol_.strategy_reject_limit);
        char msg[128];
        const long long pause_ms = static_cast<long long>(pol_.strategy_pause_us / 1000);
        std::snprintf(msg, sizeof msg, "strategy %s: %d consecutive rejects; paused %lldms", s.id,
                      pol_.strategy_reject_limit, pause_ms);
        logs_.add(now, pitlane::kLogWarn, pitlane::kLogOps, msg);
    }

    // Applies queued instance commands; only this thread touches the registry state.
    void drain_strategies(int64_t now) noexcept {        pitlane::StratCmd c{};
        bool changed = false;
        while (strategies_.take(c)) {
            const int slot = strategies_.apply(c, now);
            if (slot < 0) continue;
            if (c.kind == pitlane::kStratCmdStart) reset_strat(slot, now);
            else if (c.kind == pitlane::kStratCmdRemove) {
                strat_rt_[slot] = StratRt{};
                clear_strat_hist(slot);
            }
            changed = true;
        }
        if (changed) publish_strategies(now);
    }

    void run_strategies(pitlane::FullFlow& flow, int64_t now) noexcept {
        sync_factor_reports(flow);
        const bool can_order = cp_.allow_new_orders();
        for (int slot = 0; slot < pitlane::StrategyRegistry::kMaxStrategies; ++slot) {
            if (!strategies_.used(slot)) continue;
            const uint8_t st = strategies_.state(slot);
            if (st != pitlane::kStratRunning && st != pitlane::kStratPaused) continue;
            const pitlane::StratSpec& s = strategies_.spec(slot);
            StratRt& rt = strat_rt_[slot];
            rt.flow = &flow;
            if (s.kind == pitlane::kStratPairKind) {
                run_pair(rt, s, flow, now, st, can_order);
                continue;
            }
            pitlane::SeriesRing<2048>* ring = series_.find(s.instrument);
            if (!ring) continue;
            const int size = ring->size();
            if (size < rt.cursor) {
                rt.cursor = 0;
                config_strat(rt, s);
            }
            // FactorStrategy places Immediate orders itself through submit_manual.
            // While paused or blocked, keep the factor warm but clear insert_fn.
            const bool breaker_paused = rt.breaker.paused(pol_.strategy_breaker != 0, now);
            if (st != pitlane::kStratRunning || !can_order || breaker_paused) {
                rt.factor.insert_fn = nullptr;
            } else {
                rt.factor.insert_fn = &factor_insert;
            }
            const int orders_before = rt.factor.orders;
            const int rejects_before = rt.factor.rejected;
            while (rt.cursor < size) {
                feed_strat(rt, s.instrument, ring->at(rt.cursor));
                ++rt.cursor;
            }
            rt.position = flow.net_qty(s.acct, s.instrument);
            rt.last_factor = rt.factor.last_signal;
            rt.orders = rt.factor.orders;
            if (rt.factor.orders > orders_before) {
                rt.last_sig_us = now;
                rt.signals = rt.factor.orders;
                note_strat_result(rt, s, false, now);
            } else if (rt.factor.rejected > rejects_before) {
                const int added = rt.factor.rejected - rejects_before;
                rt.rejects += added;
                for (int k = 0; k < added; ++k) {
                    note_strat_result(rt, s, true, now);
                    if (rt.breaker.paused(pol_.strategy_breaker != 0, now)) break;
                }
            }
        }
        sync_factor_reports(flow);
        if (now - last_strat_pub_us_ >= 250000) publish_strategies(now);
    }

    // 配对价差：两条腿各自只吃新到的 tick，目标数量由内核按比例给出。
    void run_pair(StratRt& rt, const pitlane::StratSpec& s, pitlane::FullFlow& flow, int64_t now, uint8_t st,
                  bool can_order) noexcept {
        pitlane::SeriesRing<2048>* ra = series_.find(s.instrument);
        pitlane::SeriesRing<2048>* rb = series_.find(s.instrument_b);
        if (!ra || !rb) return;
        const int sa = ra->size();
        const int sb = rb->size();
        if (sa < rt.cursor || sb < rt.cursor_b) {
            rt.cursor = 0;
            rt.cursor_b = 0;
            config_strat(rt, s);
        }
        while (rt.cursor < sa) {
            feed_pair(rt, 0, ra->at(rt.cursor));
            ++rt.cursor;
        }
        while (rt.cursor_b < sb) {
            feed_pair(rt, 1, rb->at(rt.cursor_b));
            ++rt.cursor_b;
        }
        if (sa == 0 || sb == 0) return;
        rt.pair.sync_position(0, flow.net_qty(s.acct, s.instrument));
        rt.pair.sync_position(1, flow.net_qty(s.acct, s.instrument_b));
        pitlane::PairReq reqs[pitlane::PairEngine::kMaxReq]{};
        const int n = rt.pair.step(now, reqs, pitlane::PairEngine::kMaxReq);
        const pitlane::PairRow row = rt.pair.row();
        rt.last_factor = row.z_ppm;
        rt.position = row.pos_a;
        rt.signals = row.signals;
        rt.last_sig_us = row.last_sig_us;
        if (st != pitlane::kStratRunning || !can_order) return;
        if (rt.breaker.paused(pol_.strategy_breaker != 0, now)) return;
        for (int i = 0; i < n; ++i) {
            const pitlane::PairReq& q = reqs[i];
            if (now < rt.next_emit_us[q.leg]) continue;
            const int64_t sec = now / 1000000;
            pitlane::Intent in{};
            in.tag = flow.mint().next(static_cast<int>(sec / 86400), static_cast<int>(sec % 86400));
            if (in.tag == 0) {
                rt.pair.on_reject(q.leg);
                note_strat_result(rt, s, true, now);
                continue;
            }
            in.name = q.name;
            in.acct = s.acct;
            in.px = q.px;
            in.qty = q.qty;
            in.side = q.side;
            in.act = static_cast<uint8_t>(pitlane::Act::Enter);
            in.style = static_cast<uint8_t>(pitlane::Style::Immediate);
            in.stamp_us = now;
            in.src = static_cast<uint8_t>(pitlane::Src::Auto);
            flow.set_next_strat_tag(s.id);
            if (flow.submit_manual(in, now) == 0) {
                rt.next_emit_us[q.leg] = now + 200000;
                note_strat_result(rt, s, false, now);
            } else {
                // 报单被拒：清掉该腿在途量，下一拍按真实持仓重新计算差额。
                rt.pair.on_reject(q.leg);
                rt.next_emit_us[q.leg] = now + 100000;
                note_strat_result(rt, s, true, now);
            }
        }
    }

    int shared_count(uint32_t acct, uint32_t instrument) const noexcept {
        int n = 0;
        for (int i = 0; i < pitlane::StrategyRegistry::kMaxStrategies; ++i) {
            if (!strategies_.used(i)) continue;
            const pitlane::StratSpec& s = strategies_.spec(i);
            if (s.acct == acct && s.instrument == instrument) ++n;
        }
        return n;
    }

    void publish_strategies(int64_t now) noexcept {
        last_strat_pub_us_ = now;
        for (int slot = 0; slot < pitlane::StrategyRegistry::kMaxStrategies; ++slot) {
            if (!strategies_.used(slot)) continue;
            const pitlane::StratSpec& s = strategies_.spec(slot);
            StratRt& rt = strat_rt_[slot];
            pitlane::StratRow row{};
            std::snprintf(row.id, sizeof row.id, "%s", s.id);
            row.state = strategies_.state(slot);
            row.kind = s.kind;
            row.window = s.window;
            row.sign = s.sign;
            row.env = s.env;
            row.acct = s.acct;
            row.instrument = s.instrument;
            row.instrument_b = s.instrument_b;
            row.threshold_ppm = s.threshold_ppm;
            row.qty = s.qty;
            row.ratio_ppm = s.ratio_ppm;
            row.factor = rt.last_factor;
            row.position = rt.position;
            row.signals = rt.signals;
            row.orders = rt.orders;
            row.rejects = rt.rejects;
            row.last_sig_us = rt.last_sig_us;
            row.started_us = rt.started_us;
            row.shared = shared_count(s.acct, s.instrument) > 1 ? 1 : 0;
            row.origin = 0;
            row.seat = 0;
            row.fills = s.kind == pitlane::kStratPairKind ? 0 : static_cast<int64_t>(rt.factor.fills);
            row.fill_qty = s.kind == pitlane::kStratPairKind ? 0 : rt.factor.book.fill_qty;
            row.turnover = s.kind == pitlane::kStratPairKind ? 0 : rt.factor.turnover;
            row.wins = s.kind == pitlane::kStratPairKind ? 0 : static_cast<int64_t>(rt.factor.wins);
            row.rounds = s.kind == pitlane::kStratPairKind ? 0 : static_cast<int64_t>(rt.factor.round_trips);
            bool pair_flat = false;
            if (s.kind == pitlane::kStratPairKind) {
                const pitlane::PairRow pr = rt.pair.row();
                row.factor = pr.z_ppm;
                row.position = pr.pos_a;
                row.signals = pr.signals;
                row.orders = pr.orders;
                row.rejects = pr.rejects + rt.rejects;
                row.last_sig_us = pr.last_sig_us;
                row.position_b = pr.pos_b;
                row.spread = pr.spread;
                row.mean = pr.mean;
                row.sd = pr.sd;
                row.rounds = pr.rounds;
                row.wins = pr.wins;
                row.losses = pr.losses;
                row.timeouts = pr.timeouts;
                row.stop_hits = pr.stop_hits;
                row.pair_ready = pr.ready;
                pair_flat = pr.pos_a == 0 && pr.pos_b == 0;
                // 配对回合盈亏由内核按双腿成本结算，账户持仓的已实现盈亏在纸面环境不维护。
                row.realized = pr.realized;
                std::snprintf(row.note, sizeof row.note, "%s", pitlane::pair_state_name(pr.state));
            } else {
                std::snprintf(row.note, sizeof row.note, "%s", strategies_.note(slot));
                row.rejects = static_cast<int64_t>(rt.factor.rejected);
                row.position = rt.factor.book.net_pos;
                row.realized = rt.factor.book.realized;
                row.unrealized = rt.factor.book.unrealized();
            }
            if (flow_ && !pair_flat) {
                const bool pair = s.kind == pitlane::kStratPairKind;
                if (const pitlane::PmsPos* p = flow_->pms().find(s.acct, s.instrument)) {
                    if (!pair) {
                        row.fees = p->fees;
                    } else {
                        row.fees += p->fees;
                        const int64_t mark = mark_of(s.instrument);
                        int64_t u = 0;
                        if (mark > 0 && flow_->pms().unrealized(s.acct, s.instrument, mark, u)) row.unrealized = u;
                    }
                }
                if (pair) {
                    if (flow_->pms().find(s.acct, s.instrument_b)) {
                        const int64_t mark_b = mark_of(s.instrument_b);
                        int64_t ub = 0;
                        if (mark_b > 0 && flow_->pms().unrealized(s.acct, s.instrument_b, mark_b, ub)) {
                            row.unrealized += ub;
                        }
                    }
                }
            }
            strategies_.publish(slot, row);
        }
    }

    // strategy = <id> <acct_id> <instrument> <kind> <window> <sign> <threshold_ppm> <qty> <cooldown_ms>
    //            [test|live] [b=<instrument_b> ratio=<ppm>] [auto]
    // `auto` 让实例在控制台启动后的第一个交易节拍自动进入 running，便于随进程部署策略。
    void load_strategies() noexcept {
        std::FILE* f = std::fopen(strat_path_, "r");
        if (!f) return;
        char line[256];
        int loaded = 0;
        while (std::fgets(line, sizeof line, f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (!*p || *p == '\n' || *p == '\r' || *p == '#') continue;
            char* eq = std::strchr(p, '=');
            if (!eq) continue;
            char* ke = eq;
            while (ke > p && (ke[-1] == ' ' || ke[-1] == '\t')) --ke;
            *ke = 0;
            if (std::strcmp(p, "strategy") != 0) continue;
            char* val = eq + 1;
            char id[24]{};
            char acct_tok[24]{};
            char env_tok[8]{};
            unsigned inst = 0;
            unsigned kind = 0;
            unsigned win = 0;
            int sign = 1;
            long long thr = 0;
            long long qty = 0;
            long long cd_ms = 0;
            const int n = std::sscanf(val, "%23s %23s %u %u %u %d %lld %lld %lld %7s", id, acct_tok, &inst,
                                      &kind, &win, &sign, &thr, &qty, &cd_ms, env_tok);
            if (n < 9) {
                std::printf("[ops] strategies: bad line near %s\n", id[0] ? id : "?");
                continue;
            }
            pitlane::StratSpec s{};
            std::snprintf(s.id, sizeof s.id, "%s", id);
            s.acct = accs_.resolve(acct_tok);
            s.instrument = inst;
            s.kind = static_cast<uint8_t>(kind);
            s.window = static_cast<uint16_t>(win);
            s.sign = static_cast<int8_t>(sign < 0 ? -1 : 1);
            s.threshold_ppm = thr;
            s.qty = qty;
            s.cooldown_us = cd_ms * 1000;
            s.env = (n >= 10 && std::strcmp(env_tok, "live") == 0) ? pitlane::kEnvLive : pitlane::kEnvTest;
            if (const char* bp = std::strstr(val, "b=")) {
                s.instrument_b = static_cast<uint32_t>(std::strtoull(bp + 2, nullptr, 10));
            }
            if (const char* rp = std::strstr(val, "ratio=")) {
                s.ratio_ppm = static_cast<int64_t>(std::strtoll(rp + 6, nullptr, 10));
            }
            if (strategies_.apply_add(s, now_us()) >= 0) {
                ++loaded;
                if (std::strstr(val, "auto") != nullptr) {
                    pitlane::StratCmd c{};
                    c.kind = pitlane::kStratCmdStart;
                    c.env = s.env;
                    std::snprintf(c.id, sizeof c.id, "%s", s.id);
                    (void)strategies_.submit(c);
                }
            } else {
                std::printf("[ops] strategies: rejected %s\n", id);
            }
        }
        std::fclose(f);
        if (loaded) std::printf("[ops] loaded %d strategy instance(s) from %s\n", loaded, strat_path_);
    }

    // A/H pairs for the cross-market panel. A line is
    //   pair = <a_name> <h_name> <a_per_h_ppm> [cash=<a_px>] [bonus=<ppm>]
    // where cash and bonus describe an H-side event applied to the A price.
    void load_ah() noexcept {
        ah_n_ = 0;
        std::FILE* f = std::fopen(ah_path_, "r");
        if (!f) return;
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (!*p || *p == '\n' || *p == '\r' || *p == '#') continue;
            char* eq = std::strchr(p, '=');
            if (!eq) continue;
            char* ke = eq;
            while (ke > p && (ke[-1] == ' ' || ke[-1] == '\t')) --ke;
            *ke = 0;
            if (std::strcmp(p, "pair") != 0) continue;
            AhSpec s{};
            unsigned a = 0;
            unsigned h = 0;
            long long fx = pitlane::kAhPpm;
            if (std::sscanf(eq + 1, "%u %u %lld", &a, &h, &fx) != 3 || a == 0 || h == 0) {
                std::printf("[ops] ah: bad pair line\n");
                continue;
            }
            s.a = a;
            s.h = h;
            s.fx = fx;
            if (const char* cp = std::strstr(eq, "cash=")) s.cash = std::strtoll(cp + 5, nullptr, 10);
            if (const char* bp = std::strstr(eq, "bonus=")) s.bonus = std::strtoll(bp + 6, nullptr, 10);
            if (ah_n_ < kAhCap) ah_specs_[ah_n_++] = s;
        }
        std::fclose(f);
        if (ah_n_) std::printf("[ops] loaded %d A/H pair(s) from %s\n", ah_n_, ah_path_);
    }

    // Safety ladder for market data: a warning at two thirds of the jump (or
    // stale) threshold, and at the threshold pull every order of the product
    // across the deployment and raise a critical alarm. The trading gateway
    // keeps running: a scheduled break such as the lunch recess is not a
    // fault, and pretrade risk already blocks new orders while the feed is
    // stale. Replays are exempt.
    void watch_market(int64_t now) noexcept {
        if (paper_ || (pol_.max_jump_ppm <= 0 && pol_.stale_tick_us <= 0)) return;
        if (now - last_watch_us_ < 1000000) return;
        last_watch_us_ = now;
        for (int i = 0; i < series_.count(); ++i) {
            const pitlane::SeriesRing<2048>& ring = series_.ring_at(i);
            const uint32_t name = series_.name_at(i);
            if (ring.size() == 0) continue;
            const pitlane::SeriesTick last = ring.at(ring.size() - 1);
            int64_t ppm = 0;
            if (ring.size() >= 2) {
                const pitlane::SeriesTick prev = ring.at(ring.size() - 2);
                if (prev.last > 0) ppm = (last.last - prev.last) * 1000000 / prev.last;
            }
            const int64_t abs_ppm = ppm < 0 ? -ppm : ppm;
            uint8_t sev = 0;
            bool stale = false;
            if (pol_.max_jump_ppm > 0) {
                if (abs_ppm >= pol_.max_jump_ppm) sev = 2;
                else if (abs_ppm >= pol_.max_jump_ppm * 2 / 3) sev = 1;
            }
            if (pol_.stale_tick_us > 0 && last.ts_us > 0) {
                const int64_t age = now - last.ts_us;
                if (age > pol_.stale_tick_us * 2) {
                    sev = 2;
                    stale = true;
                } else if (age > pol_.stale_tick_us && sev < 1) {
                    sev = 1;
                    stale = true;
                }
            }
            const int slot = i < 32 ? i : 31;
            if (sev <= watch_sev_[slot]) {
                watch_sev_[slot] = sev;
                continue;
            }
            watch_sev_[slot] = sev;
            if (sev == 2) {
                const int pulled = flow_ ? flow_->cancel_name(name, now) : 0;
                (void)alarms_.push(stale ? pitlane::kAlarmStale : pitlane::kAlarmJump, pitlane::kAlarmCritical,
                                   td_env_of(name), now, "name %u broken: pulled %d orders, idle",
                                   static_cast<unsigned>(name), pulled);
                audit_risk(sev, now);
            } else {
                (void)alarms_.push(stale ? pitlane::kAlarmStale : pitlane::kAlarmJump, pitlane::kAlarmWarn,
                                   td_env_of(name), now, "name %u near threshold: %lld ppm",
                                   static_cast<unsigned>(name), static_cast<long long>(ppm));
            }
        }
    }

    // Mode tag for a market alarm: the instrument's own trading gateway when set.
    uint8_t td_env_of(uint32_t name) const noexcept {
        const pitlane::InstrSpec* ins = instr_.by_name(name);
        if (ins && ins->gw[0]) {
            const int g = gw_.index_of(ins->gw);
            if (g >= 0) return gw_.spec(g).env_bit;
        }
        return pitlane::kEnvLive;
    }

    static void clearing_cb(void* user, uint32_t acct, uint32_t name, uint8_t side, int64_t qty, int64_t px) noexcept {
        static_cast<SimOpsImpl*>(user)->on_clearing(acct, name, side, qty, px);
    }

    void on_clearing(uint32_t acct, uint32_t name, uint8_t side, int64_t qty, int64_t px) noexcept {
        const int bi = accs_.index_of_num(acct);
        if (bi < 0 || bi >= 8) return;
        pitlane::ClrFillIn f{};
        f.acct = acct;
        f.name = name;
        f.side = side;
        f.qty = qty;
        f.px = px;
        if (const pitlane::InstrSpec* ins = instr_.by_name(name)) {
            f.mult = ins->mult;
            f.margin_ppm = ins->margin_ppm;
            f.fee_ppm = ins->fee_ppm;
            f.close_fee_ppm = ins->close_fee_ppm;
            f.close_today_fee_ppm = ins->close_today_fee_ppm;
            f.stamp_ppm = ins->stamp_ppm;
            f.min_fee = ins->min_fee;
            f.allow_short = ins->allow_short;
            const int ci = books_[bi].ccy_id(ins->ccy);
            if (ci >= 0) {
                f.ccy = static_cast<uint8_t>(ci);
                if (ins->fx_ppm > 0) books_[bi].set_rate(f.ccy, ins->fx_ppm);
            }
        } else {
            // A name subscribed from the counter catalog has no configuration
            // row. Take the multiplier the counter reported and the currency the
            // exchange implies, or the clearing value would be off by the
            // contract size.
            const int64_t mult = instrument_mult(name);
            if (mult > 0) f.mult = mult;
            const char* ccy = catalog_ccy(catalog_find(code_of(name)), code_of(name));
            const int ci = books_[bi].ccy_id(ccy);
            if (ci >= 0) f.ccy = static_cast<uint8_t>(ci);
        }
        (void)books_[bi].apply(f, now_us());
    }

    int build_marks(pitlane::ClrMark* marks, int cap) const noexcept {
        int n = 0;
        for (int k = 0; k < series_.count() && n < cap; ++k) {
            const uint32_t name = series_.name_at(k);
            const int64_t px = mark_of(name);
            marks[n].name = name;
            marks[n].last = px;
            marks[n].settle = px;
            ++n;
        }
        return n;
    }

    void ingest_ledger(int kind, const pitlane::LedgerAsset* assets, int n_assets,
                       const pitlane::LedgerPosition* positions, int n_positions, int64_t stamp_us) noexcept {
        if (kind == 1) {
            // One gateway answers for one funding account. Replace only that
            // account's rows; a second counter in this process keeps its own.
            const uint32_t acct = n_assets > 0 ? assets[0].acct : pitlane::kLedgerAny;
            if (acct == pitlane::kLedgerAny) ledger_.replace_assets(assets, n_assets, stamp_us);
            else ledger_.replace_assets_for(acct, assets, n_assets, stamp_us);
            // The counter's available cash is the authority for the RMS cash
            // gate; the configured value is only the pre-ledger fallback.
            for (int i = 0; i < n_assets; ++i) {
                if (assets[i].available_cash >= 0) {
                    if (flow_) flow_->set_counter_cash(assets[i].acct, assets[i].available_cash, now_us());
                }
            }
        } else if (kind == 2) {
            const uint32_t acct = n_positions > 0 ? positions[0].acct : pitlane::kLedgerAny;
            if (acct == pitlane::kLedgerAny) ledger_.replace_positions(positions, n_positions, stamp_us);
            else ledger_.replace_positions_for(acct, positions, n_positions, stamp_us);
            // The position half has replied; the trading thread may seed the
            // book on its next beat. An empty reply still counts as a reply.
            pos_arrived_.store(true, std::memory_order_release);
        }
    }

    // Adopts the counter book once both halves have replied. Account and
    // position queries finish at different times, so the console keeps new
    // orders blocked until the two agree with the broker; seeding early would
    // count a position twice when a fill lands in between.
    // Re-base the clearing books once all seeded positions have live marks.
    // Clearing starts from the configured cash, but seeded broker inventory
    // carries no cash outflow, so its equity would only show PnL on inherited
    // positions. Aligning cash_in once makes the clearing, risk, and account
    // views start from the same equity; it waits for every mark so a missing
    // quote at startup cannot bake in a partial valuation.
    void align_live_clearing(int64_t now) noexcept {
        if (paper_ || live_cash_aligned_ || !book_synced_ || live_asset_n_ <= 0) return;
        pitlane::ClrMark marks[16]{};
        const int mn = build_marks(marks, 16);
        const uint8_t env = pitlane::kEnvLive;
        pitlane::ClearingReport reps[8]{};
        bool have[8]{};
        int nrep = 0;
        for (int i = 0; i < accs_.count() && i < 8; ++i) {
            if (accs_.spec(i).env != env) continue;
            pitlane::ClearingReport rep{};
            books_[i].report(marks, mn, env, rep);
            bool mark_ok = true;
            for (int k = 0; k < rep.rows && k < pitlane::kClrMaxNames; ++k) {
                const pitlane::ClearingRow& row = rep.row[k];
                if (row.long_qty == 0 && row.short_qty == 0) continue;
                // Clearing falls back to the lot cost when no live mark exists,
                // so require a real quote in the series before re-basing.
                if (mark_of(row.name) <= 0) mark_ok = false;
            }
            if (!mark_ok) return;
            reps[i] = rep;
            have[i] = true;
            ++nrep;
        }
        if (nrep == 0) return;
        for (int k = 0; k < live_asset_n_; ++k) {
            const int bi = accs_.index_of_num(live_asset_acct_[k]);
            if (bi < 0 || bi >= 8 || !have[bi]) continue;
            const pitlane::ClearingReport& rep = reps[bi];
            const int64_t flows = rep.cash_balance - rep.cash_in;
            const int64_t desired =
                live_asset_eq_[k] - (rep.realized - rep.fees + rep.unrealized) - flows;
            if (desired <= 0) continue;
            books_[bi].rebase_capital(desired, live_asset_eq_[k]);
            books_[bi].set_shares(desired);
        }
        live_cash_aligned_ = true;
        (void)now;
    }

    void refresh_live_book(pitlane::FullFlow& flow, int64_t now_us) noexcept {
        if (paper_ || !live_feed_) return;
        const uint32_t ver = ledger_.version();
        if (ver == ledger_ver_) return;
        ledger_ver_ = ver;

        if (!positions_seeded_ && pos_arrived_.load(std::memory_order_acquire)) {
            pitlane::LedgerFilter f{};
            f.acct = pitlane::kLedgerAny;
            pitlane::LedgerPosition rows[pitlane::LedgerFeed::kCap]{};
            int next = 0;
            bool is_last = false;
            const int n = ledger_.query_positions(f, 0, rows, pitlane::LedgerFeed::kCap, &next, &is_last);
            // Validate the whole snapshot first. Seeding part of it and then
            // retrying would count the seeded rows twice, so nothing is applied
            // until every nonzero position has a price.
            int blocked = 0;
            for (int i = 0; i < n; ++i) {
                const pitlane::LedgerPosition& p = rows[i];
                if (p.total <= 0 || p.name == pitlane::kLedgerAny || p.name == 0) continue;
                // The counter does not carry the contract multiplier here, so a
                // row can arrive without an average open price. The settlement
                // price is the fallback; exposure must never be invisible.
                if (p.avg_open_px <= 0 && p.last_px <= 0) ++blocked;
            }
            if (blocked > 0) {
                // Keep retrying on the next snapshot instead of marking the book
                // synced with positions missing from it.
                char msg[96];
                std::snprintf(msg, sizeof msg, "position seed deferred: %d rows have no usable price", blocked);
                logs_.add(now_us, pitlane::kLogError, pitlane::kLogOps, msg);
            } else {
                int seeded = 0;
                for (int i = 0; i < n; ++i) {
                    const pitlane::LedgerPosition& p = rows[i];
                    if (p.total <= 0 || p.name == pitlane::kLedgerAny || p.name == 0) continue;
                    const int64_t px = p.avg_open_px > 0 ? p.avg_open_px : p.last_px;
                    const uint32_t acct = p.acct != pitlane::kLedgerAny && p.acct != 0 ? p.acct : 1;
                    const bool short_side = p.direction == static_cast<uint8_t>(pitlane::LedgerSide::Short);
                    const bool ok = short_side
                                        ? flow.seed_position(acct, p.name, 0, 0, p.total, px)
                                        : flow.seed_position(acct, p.name, p.total, px, 0, 0);
                    if (ok) ++seeded;
                    // The clearing book is the recon source. Seed it from the
                    // same counter snapshot, split the same way the counter
                    // reports yesterday/today, or a restart shows a phantom
                    // difference between clearing and PMS.
                    const int bi = accs_.index_of_num(acct);
                    if (bi < 0 || bi >= 8) continue;
                    const pitlane::InstrSpec* s = instr_.by_name(p.name);
                    const int64_t mult = s && s->mult > 0 ? s->mult : 1;
                    const int64_t margin = s ? s->margin_ppm : 0;
                    int ccy = s ? books_[bi].ccy_id(s->ccy) : 0;
                    if (ccy < 0) ccy = 0;
                    const int64_t today_qty = short_side ? p.today_sell : p.today_buy;
                    const int64_t today = today_qty <= 0 ? 0 : (today_qty >= p.total ? p.total : today_qty);
                    const int64_t yday = p.total - today;
                    const int8_t side = short_side ? -1 : 1;
                    if (yday > 0) books_[bi].seed_lot(p.name, side, yday, px, mult, margin, static_cast<uint8_t>(ccy), false);
                    if (today > 0) books_[bi].seed_lot(p.name, side, today, px, mult, margin, static_cast<uint8_t>(ccy), true);
                }
                positions_seeded_ = true;
                if (seeded > 0) {
                    char msg[64];
                    std::snprintf(msg, sizeof msg, "adopted %d counter positions", seeded);
                    logs_.add(now_us, pitlane::kLogInfo, pitlane::kLogOps, msg);
                }
            }
        }

        pitlane::LedgerFilter fa{};
        fa.acct = pitlane::kLedgerAny;
        pitlane::LedgerAsset a[2]{};
        int next = 0;
        bool is_last = false;
        const int na = ledger_.query_assets(fa, 0, a, 2, &next, &is_last);
        if (na > 0) {
            assets_seen_ = true;
            live_asset_n_ = 0;
            for (int k = 0; k < na && k < 8; ++k) {
                if (a[k].dynamic_equity <= 0) continue;
                live_asset_acct_[live_asset_n_] = a[k].acct;
                live_asset_eq_[live_asset_n_] = a[k].dynamic_equity;
                ++live_asset_n_;
            }
            if (a[0].dynamic_equity > 0) {
                live_equity_ = a[0].dynamic_equity;
                live_realized_ = a[0].close_pnl;
                live_unrealized_ = a[0].position_pnl;
                live_fees_ = a[0].intraday_fee;
                const int64_t open_equity = a[0].initial_equity > 0 ? a[0].initial_equity : a[0].static_equity;
                live_day_pnl_ = live_equity_ - open_equity;
                equity_base_ = live_equity_;
            }
        }

        if (!book_synced_ && assets_seen_ && positions_seeded_) {
            book_synced_ = true;
            peak_equity_ = live_equity_;
            guard_.resume();
            cp_.apply_risk(pitlane::RiskAction::Ok, pitlane::RiskEvent{}, now_us);
            logs_.add(now_us, pitlane::kLogInfo, pitlane::kLogOps, "counter book reconciled");
        }
    }

    // Paper has no counter feed, so the clearing report stands in for one. The
    // rows use the same units as the market feed: whole yuan and 1e-4 prices.
    void fill_ledger_from_clearing(int64_t now) noexcept {
        static constexpr int kMaxA = 8;
        static constexpr int kMaxP = 32;
        pitlane::LedgerAsset assets[kMaxA]{};
        pitlane::LedgerPosition positions[kMaxP]{};
        int na = 0;
        int np = 0;
        for (int i = 0; i < accs_.count() && i < 8; ++i) {
            pitlane::ClearingReport rep{};
            if (!clear_board_[i].read(rep)) continue;
            if (na < kMaxA) {
                pitlane::LedgerAsset& a = assets[na++];
                a = pitlane::LedgerAsset{};
                a.tier = static_cast<uint8_t>(pitlane::LedgerTier::Trader);
                a.acct = rep.acct;
                a.initial_equity = rep.cash_in;
                a.static_equity = rep.pre_equity;
                a.dynamic_equity = rep.equity;
                a.total_cash = rep.cash_balance;
                a.available_cash = rep.available;
                a.market_value = rep.market_value;
                a.margin = rep.margin;
                a.accumulated_fee = rep.commission;
                a.intraday_fee = rep.day_fees;
                a.realized_pnl = rep.realized;
                a.unrealized_pnl = rep.unrealized;
                a.position_pnl = rep.unrealized;
                a.close_pnl = rep.realized;
                a.asset_balance = rep.equity;
                a.fetch_balance = rep.available;
                a.send_us = now;
                a.stamp_us = now;
            }
            for (int r = 0; r < rep.rows && r < 8; ++r) {
                const pitlane::ClearingRow& row = rep.row[r];
                const int64_t total = row.long_qty + row.short_qty;
                const auto share = [total](int64_t v, int64_t qty) noexcept {
                    return total > 0 ? v * qty / total : 0;
                };
                if (row.long_qty > 0 && np < kMaxP) {
                    pitlane::LedgerPosition& p = positions[np++];
                    p = pitlane::LedgerPosition{};
                    p.tier = static_cast<uint8_t>(pitlane::LedgerTier::Trader);
                    p.acct = rep.acct;
                    p.product = row.name;
                    p.name = row.name;
                    p.direction = static_cast<uint8_t>(pitlane::LedgerSide::Long);
                    p.total = row.long_qty;
                    p.initial_yesterday = row.long_yday;
                    p.left_yesterday = row.long_yday;
                    p.sellable = row.long_qty;
                    p.yesterday_buy = row.long_yday;
                    p.today_buy = row.long_today;
                    p.avg_open_px = row.avg_long;
                    p.cost_px = row.avg_long;
                    p.last_px = row.mark;
                    p.settlement_px = row.settle_mark;
                    p.margin = share(row.margin, row.long_qty);
                    p.position_pnl = share(row.unrealized, row.long_qty);
                    p.unrealized_pnl = p.position_pnl;
                    p.close_pnl = share(row.realized, row.long_qty);
                    p.realized_pnl = p.close_pnl;
                    p.commission = share(row.commission, row.long_qty);
                    p.stamp_us = now;
                }
                if (row.short_qty > 0 && np < kMaxP) {
                    pitlane::LedgerPosition& p = positions[np++];
                    p = pitlane::LedgerPosition{};
                    p.tier = static_cast<uint8_t>(pitlane::LedgerTier::Trader);
                    p.acct = rep.acct;
                    p.product = row.name;
                    p.name = row.name;
                    p.direction = static_cast<uint8_t>(pitlane::LedgerSide::Short);
                    p.total = row.short_qty;
                    p.initial_yesterday = row.short_yday;
                    p.left_yesterday = row.short_yday;
                    p.sellable = row.short_qty;
                    p.yesterday_sell = row.short_yday;
                    p.today_sell = row.short_today;
                    p.avg_open_px = row.avg_short;
                    p.cost_px = row.avg_short;
                    p.last_px = row.mark;
                    p.settlement_px = row.settle_mark;
                    p.margin = share(row.margin, row.short_qty);
                    p.position_pnl = share(row.unrealized, row.short_qty);
                    p.unrealized_pnl = p.position_pnl;
                    p.close_pnl = share(row.realized, row.short_qty);
                    p.realized_pnl = p.close_pnl;
                    p.commission = share(row.commission, row.short_qty);
                    p.stamp_us = now;
                }
            }
        }
        ledger_.replace(assets, na, positions, np, now);
    }

    void refresh_clearing(int64_t now, bool force = false) noexcept {
        if (!force && now - last_clear_us_ < 1000000) return;
        last_clear_us_ = now;
        pitlane::ClrMark marks[16]{};
        const int n = build_marks(marks, 16);
        for (int i = 0; i < accs_.count() && i < 8; ++i) {
            pitlane::ClearingReport rep{};
            books_[i].report(marks, n, accs_.spec(i).env, rep);
            if (flow_) (void)books_[i].reconcile(flow_->pms(), accs_.spec(i).num, rep);
            rep.seq = ++clear_seq_;
            rep.stamp_us = now;
            clear_board_[i].publish(rep);
        }
        if (!ledger_poll_) fill_ledger_from_clearing(now);
    }

    // End-of-day. The snapshot carries the day's numbers, positions are marked
    // to the settlement price, today's lots become yesterday's, and the daily
    // counters restart while cash, PnL, and positions carry.
    void settle_clearing(int64_t now, uint8_t env) noexcept {
        pitlane::ClrMark marks[16]{};
        const int n = build_marks(marks, 16);
        for (int i = 0; i < accs_.count() && i < 8; ++i) {
            if (accs_.spec(i).env != env) continue;
            books_[i].settle(now, marks, n);
            clear_report_us_[i] = 0;
            clear_pipe_path_[i][0] = 0;
        }
        refresh_clearing(now, true);
    }

    // Book requests arrive on the HTTP thread; the trading thread owns the
    // clearing books, so they travel through this single-producer queue. Kinds
    // 1-2 are the cash ledger and 3-7 are corporate actions, accruals, and
    // share movements.
    enum BookJobKind : uint8_t {
        kJobDeposit = 1,
        kJobWithdraw = 2,
        kJobCorp = 3,
        kJobExpense = 4,
        kJobInterest = 5,
        kJobSubscribe = 6,
        kJobRedeem = 7,
    };

    struct CashJob {
        uint32_t acct{0};
        uint8_t kind{0};
        char ccy[8]{};
        int64_t amount{0};
        int64_t seq{0};
        uint32_t name{0};
        uint8_t corp_kind{0};
        uint8_t expense_kind{0};
        int64_t event_id{0};
        int64_t per10_cash{0};
        int64_t per10_stock{0};
        int64_t num{1};
        int64_t den{1};
        int64_t tax_ppm{0};
    };

    bool enqueue_book(CashJob& src) noexcept {
        const uint32_t head = cash_head_.load(std::memory_order_relaxed);
        const uint32_t tail = cash_tail_.load(std::memory_order_acquire);
        if (head - tail >= static_cast<uint32_t>(kCashQ)) return false;
        src.seq = ++cash_req_seq_;
        cash_q_[head % kCashQ] = src;
        cash_head_.store(head + 1, std::memory_order_release);
        return true;
    }

    bool submit_cash(uint32_t acct, uint8_t kind, const char* ccy, int64_t amount, int64_t& seq) noexcept {
        CashJob j{};
        j.acct = acct;
        j.kind = kind;
        std::snprintf(j.ccy, sizeof j.ccy, "%s", ccy && ccy[0] ? ccy : "");
        j.amount = amount;
        if (!enqueue_book(j)) return false;
        seq = cash_req_seq_;
        return true;
    }

    void drain_cash(int64_t now) noexcept {
        uint32_t tail = cash_tail_.load(std::memory_order_relaxed);
        const uint32_t head = cash_head_.load(std::memory_order_acquire);
        while (tail != head) {
            const CashJob j = cash_q_[tail % kCashQ];
            const int bi = accs_.index_of_num(j.acct);
            if (bi >= 0 && bi < 8) {
                pitlane::ClearingBook& book = books_[bi];
                int64_t ack = -j.seq;
                switch (j.kind) {
                    case kJobDeposit:
                    case kJobWithdraw: {
                        const int ci = book.ccy_id(j.ccy);
                        const uint8_t ccy = ci >= 0 ? static_cast<uint8_t>(ci) : 0;
                        const pitlane::ClrCashMove m = j.kind == pitlane::kClrWithdraw
                                                           ? book.withdraw(j.amount, ccy, now)
                                                           : book.deposit(j.amount, ccy, now);
                        ack = m.seq > 0 ? m.seq : -j.seq;
                        break;
                    }
                    case kJobCorp: {
                        pitlane::ClrCorp c{};
                        c.name = j.name;
                        c.event_id = j.event_id;
                        c.kind = j.corp_kind;
                        c.per10_cash = j.per10_cash;
                        c.per10_stock = j.per10_stock;
                        c.num = j.num;
                        c.den = j.den;
                        c.tax_ppm = j.tax_ppm;
                        const pitlane::ClrCorpOut r = book.apply_corp(c, now);
                        ack = r.applied ? j.seq : -j.seq;
                        break;
                    }
                    case kJobExpense:
                        book.accrue_expense(j.expense_kind, j.amount, now);
                        ack = j.seq;
                        break;
                    case kJobInterest:
                        book.accrue_interest(j.amount, now);
                        ack = j.seq;
                        break;
                    case kJobSubscribe:
                        ack = book.subscribe(j.amount, now) ? j.seq : -j.seq;
                        break;
                    case kJobRedeem:
                        ack = book.redeem(j.amount, now) ? j.seq : -j.seq;
                        break;
                    default:
                        break;
                }
                cash_ack_.store(ack);
            }
            ++tail;
            cash_tail_.store(tail, std::memory_order_release);
        }
    }


    void fill(pitlane::StatusSnapshot& snap, pitlane::FullFlow& flow, const pitlane::FlowCounters& c,
              int64_t now_us) noexcept {
        snap.seq = ++snap_seq_;
        snap.stamp_us = now_us;
        snap.last_tick_us = paper_ ? now_us : c.last_tick_us;
        // Uptime runs on the wall clock; `now_us` is the event stamp and may be
        // simulated time in paper, so subtracting it gives zero there.
        const int64_t wall = SimOpsImpl::now_us();
        snap.uptime_us = wall > start_us_ ? wall - start_us_ : 0;
        snap.quotes = c.quotes;
        snap.signals = c.parents_closed;
        snap.parents = c.parents_closed;
        snap.child_orders = c.submitted;
        snap.fills = c.fills;
        snap.rejects = c.rejects + c.rms_reject;
        snap.cancels = c.cancels;
        snap.net_qty = 0;
        // Risk money is published in whole currency. Equity, peak, drawdown and
        // fees follow the broker book in live (the same numbers as the account
        // ledger); realized, unrealized and session turnover follow the clearing
        // book whose rows feed the position table below, so the KPI cards and
        // the table can never disagree about PnL. Paper has no broker, so the
        // clearing book supplies every money field.
        const uint8_t env_now = paper_ ? pitlane::kEnvTest : pitlane::kEnvLive;
        int64_t clr_realized = 0, clr_unrealized = 0, clr_fees = 0, clr_turnover = 0;
        int clr_n = 0;
        pitlane::ClearingReport clr_rep[8]{};
        for (int i = 0; i < accs_.count() && i < 8; ++i) {
            if (accs_.spec(i).env != env_now) continue;
            if (!clear_board_[i].read(clr_rep[clr_n])) continue;
            clr_realized += clr_rep[clr_n].realized;
            clr_unrealized += clr_rep[clr_n].unrealized;
            clr_fees += clr_rep[clr_n].fees;
            clr_turnover += clr_rep[clr_n].day_turnover;
            ++clr_n;
        }
        const bool live_book = !paper_ && book_synced_;
        snap.realized = clr_n > 0 ? clr_realized : c.realized / 10000;
        snap.unrealized = clr_n > 0 ? clr_unrealized : c.unrealized / 10000;
        const int64_t paper_equity = equity_base_ + snap.realized - (clr_n > 0 ? clr_fees : c.fees / 10000) + snap.unrealized;
        snap.equity = live_book ? live_equity_ : paper_equity;
        snap.peak_equity = peak_equity_;
        snap.drawdown = peak_equity_ > snap.equity ? peak_equity_ - snap.equity : 0;
        snap.turnover = clr_n > 0 ? clr_turnover : c.daily_notional / 10000;
        snap.fees = live_book ? live_fees_ : (clr_n > 0 ? clr_fees : c.fees / 10000);
        snap.order_rate_1s = c.rate_1s;
        snap.risk_bypassed = flow.risk_bypassed();
        // The card mirrors the guard: only counterparty rejections over venue
        // submissions. Local refusals stay visible in the rejects count.
        snap.reject_rate_ppm = c.submitted > 0 ? c.rejects * 1000000 / c.submitted : 0;
        if (hooks_.timeouts) {
            int64_t ack = 0;
            int64_t life = 0;
            int64_t pull = 0;
            hooks_.timeouts(hooks_.user, &ack, &life, &pull);
            snap.ack_timeouts = ack;
            snap.life_timeouts = life;
            snap.pull_timeouts = pull;
        }
        snap.cpu_ppm = health_.cpu_ppm;
        snap.mem_ppm = health_.mem_ppm;
        snap.load_1m_ppm = host_.load_1m_ppm;
        snap.threads = host_.threads;
        snap.cpu_count = health_.cpu_count;
        snap.cpu_user_ppm = health_.cpu_user_ppm;
        snap.cpu_sys_ppm = health_.cpu_sys_ppm;
        snap.cpu_idle_ppm = health_.cpu_idle_ppm;
        snap.cpu_iowait_ppm = health_.cpu_iowait_ppm;
        snap.mem_total_kb = health_.mem_total_kb;
        snap.mem_used_kb = health_.mem_used_kb;
        snap.mem_cached_kb = health_.mem_cached_kb;
        snap.disk_total_kb = health_.disk_total_kb;
        snap.disk_used_kb = health_.disk_used_kb;
        snap.rx_total = health_.rx_total;
        snap.tx_total = health_.tx_total;
        snap.fds = health_.fds;
        snap.disk_used_ppm = health_.disk_used_ppm;
        snap.rx_bps = health_.rx_bps;
        snap.tx_bps = health_.tx_bps;
        snap.host_uptime_s = health_.uptime_s;
        snap.last_beat_us = last_beat_us_.load(std::memory_order_relaxed);
        snap.health_level = health_st_.level;
        snap.health_bits = health_st_.bits;
        const pitlane::RmsLimits& rl = flow.rms().limits();
        snap.risk.max_order_qty = rl.max_order_qty;
        snap.risk.max_order_notional = rl.max_order_notional;
        snap.risk.max_pos_long = rl.max_pos_long;
        snap.risk.max_pos_short = rl.max_pos_short;
        snap.risk.max_daily_notional = rl.max_daily_notional;
        snap.risk.price_band_ppm = rl.price_band_ppm;
        snap.risk.tick_size = rl.tick_size;
        snap.risk.lot_size = rl.lot_size;
        snap.risk.max_orders_per_sec = rl.max_orders_per_sec;
        snap.risk.max_live_orders = rl.max_live_orders;
        snap.risk.halted = flow.rms().halted() ? 1 : 0;
        snap.risk.precheck = flow.precheck() ? 1 : 0;

        int np = 0;
        const pitlane::Pms<64>& pms = flow.pms();
        for (int r = 0; r < clr_n && np < pitlane::kStatusPositions; ++r) {
            const pitlane::ClearingReport& rep = clr_rep[r];
            for (int k = 0; k < rep.rows && k < pitlane::kClrMaxNames && np < pitlane::kStatusPositions; ++k) {
                const pitlane::ClearingRow& row = rep.row[k];
                if (row.long_qty == 0 && row.short_qty == 0) continue;
                pitlane::StatusPosition& s = snap.pos[np++];
                s = pitlane::StatusPosition{};
                s.acct = rep.acct;
                s.name = row.name;
                s.today = row.long_today - row.short_today;
                s.yday = row.long_yday - row.short_yday;
                s.avg_px = row.long_qty > 0 ? row.avg_long : row.avg_short;
                s.realized = row.realized;
                s.unrealized = row.unrealized;
                const pitlane::PmsPos* pp = pms.find(rep.acct, row.name);
                const pitlane::InstrSpec* ins = instr_.by_name(row.name);
                s.sellable = ins && pitlane::t1_settles(ins->klass)
                                 ? (pp ? pp->long_yday : row.long_yday)
                                 : -1;
            }
        }
        // Fallback for a book that has not published a clearing report yet:
        // convert Pms rows from 1e-4 price units to whole currency and apply
        // the contract multiplier so the risk table still has a usable view.
        if (np == 0) {
            for (int i = 0; i < pms.size() && np < pitlane::kStatusPositions; ++i) {
                const pitlane::PmsPos& p = pms.at(i);
                pitlane::StatusPosition& s = snap.pos[np++];
                const pitlane::InstrSpec* ins = instr_.by_name(p.name);
                const int64_t mult = ins && ins->mult > 0 ? ins->mult : 1;
                const bool t1 = ins && pitlane::t1_settles(ins->klass);
                const int64_t today_net = (p.long_qty - p.long_yday) - (p.short_qty - p.short_yday);
                const int64_t yday_net = p.long_yday - p.short_yday;
                s = pitlane::StatusPosition{};
                s.acct = p.acct;
                s.name = p.name;
                s.today = t1 ? (p.short_qty > 0 ? -p.short_qty : p.long_qty - p.long_yday) : today_net;
                s.yday = t1 ? p.long_yday : yday_net;
                s.avg_px = p.long_qty > 0 ? p.avg_long_px : p.avg_short_px;
                s.realized = p.realized * mult / 10000;
                const int64_t mark = mark_of(p.name);
                int64_t u = 0;
                if (mark > 0 && pms.unrealized(p.acct, p.name, mark, u)) s.unrealized = u * mult / 10000;
                s.sellable = t1 ? p.long_yday : -1;
            }
        }
        snap.pos_n = np;
        snap.net_qty = 0;
        for (int i = 0; i < np; ++i) snap.net_qty += snap.pos[i].today + snap.pos[i].yday;
    }

    // ---- JSON rendering -------------------------------------------------

    struct Out {
        char* buf;
        int cap;
        int n;
        void add(const char* fmt, ...) noexcept {
            if (n >= cap) return;
            va_list ap;
            va_start(ap, fmt);
            const int w = std::vsnprintf(buf + n, static_cast<std::size_t>(cap - n), fmt, ap);
            va_end(ap);
            if (w > 0) n += w < cap - n ? w : cap - n - 1;
        }
    };

    // ---- 席位台账与性能基线 ---------------------------------------------

    // 每个网关对应一个席位，通道取网关适配器名。运行中的网关席位直接置为 active。
    void seed_seats() noexcept {
        seats_.clear();
        const uint8_t env = paper_ ? pitlane::kEnvTest : pitlane::kEnvLive;
        for (int i = 0; i < gw_.count(); ++i) {
            const pitlane::GwSpec& g = gw_.spec(i);
            if (g.env_bit != env) continue;
            pitlane::SeatSpec s{};
            s.id = static_cast<uint32_t>(i + 1);
            std::snprintf(s.name, sizeof s.name, "%s", g.id);
            std::snprintf(s.broker, sizeof s.broker, "%s", g.acct);
            std::snprintf(s.exchange, sizeof s.exchange, "%s", g.adapter);
            std::snprintf(s.channel, sizeof s.channel, "%s", g.adapter[0] ? g.adapter : "default");
            s.enabled = g.available ? 1 : 0;
            const int idx = seats_.add(s);
            if (idx >= 0 && gw_.status(i).state == pitlane::kGwRunning) {
                (void)seats_.start(s.id, now_us());
                if (s.id <= pitlane::SeatRegistry::kSeats) seat_gw_on_[s.id] = 1;
            }
        }
        // 仿真模式没有真实网关，仍然给出一条 paper 通道，席位视图不至于空着。
        if (seats_.count() == 0) {
            pitlane::SeatSpec s{};
            s.id = 1;
            std::snprintf(s.name, sizeof s.name, "%s", "paper");
            std::snprintf(s.broker, sizeof s.broker, "%s", "-");
            std::snprintf(s.exchange, sizeof s.exchange, "%s", "paper");
            std::snprintf(s.channel, sizeof s.channel, "%s", "paper");
            s.enabled = 1;
            if (seats_.add(s) >= 0) (void)seats_.start(s.id, now_us());
        }
    }

    // 按通道轮询一个还有容量的席位；控制台命令不区分通道，取第一个可用的。
    int pick_seat(int64_t now_us) noexcept {
        for (int c = 0; c < seats_.channels(); ++c) {
            const int i = seats_.pick(seats_.channel_name(c), now_us);
            if (i >= 0) return i;
        }
        return -1;
    }

    void load_baseline() noexcept {
        base_.clear();
        baseline_rev_[0] = 0;
        if (!base_path_[0]) return;
        std::FILE* f = std::fopen(base_path_, "r");
        if (!f) return;
        char text[4096];
        const std::size_t n = std::fread(text, 1, sizeof text, f);
        std::fclose(f);
        if (n == 0) return;
        (void)base_.from_text(text, static_cast<int>(n));
        // 第一行注释里带着基线对应的版本，原样回显给控制台。
        const char* p = std::strstr(text, "rev=");
        if (p) {
            p += 4;
            int i = 0;
            while (p[i] && p[i] != ' ' && p[i] != '\n' && i + 1 < static_cast<int>(sizeof baseline_rev_))
                ++i;
            std::memcpy(baseline_rev_, p, static_cast<std::size_t>(i));
            baseline_rev_[i] = 0;
        }
    }

    bool save_baseline() noexcept {
        if (!base_path_[0]) return false;
        char text[4096];
        const int n = base_.to_text(text, sizeof text, pitlane::kVersion, static_cast<int64_t>(std::time(nullptr)));
        if (n <= 0) return false;
        std::FILE* f = std::fopen(base_path_, "w");
        if (!f) return false;
        const bool ok = std::fwrite(text, 1, static_cast<std::size_t>(n), f) == static_cast<std::size_t>(n);
        std::fclose(f);
        if (ok) std::snprintf(baseline_rev_, sizeof baseline_rev_, "%s", pitlane::kVersion);
        return ok;
    }

    // ---- drop-folder file orders ------------------------------------------

    void load_file_order_conf() noexcept {
        pitlane::file_order_defaults(file_order_);
        file_order_status_ = pitlane::FileOrderStatus{};
        if (!pitlane::file_order_load(file_order_path_, file_order_)) {
            std::printf("[ops] %s not found; directory file orders stay off\n", file_order_path_);
        } else {
            std::printf("[ops] file-order conf %s enabled=%d watch=%s\n", file_order_path_, file_order_.enabled,
                        file_order_.watch_dir);
        }
        file_order_status_.enabled = file_order_.enabled;
        file_order_status_.auto_send = file_order_.auto_send;
        std::snprintf(file_order_status_.watch_dir, sizeof file_order_status_.watch_dir, "%s",
                      file_order_.watch_dir);
        std::snprintf(file_order_status_.backup_dir, sizeof file_order_status_.backup_dir, "%s",
                      file_order_.backup_dir);
        if (file_order_.enabled && file_order_.watch_dir[0]) {
            (void)pitlane::file_order_mkdir_p(file_order_.watch_dir);
            (void)pitlane::file_order_mkdir_p(file_order_.backup_dir);
            if (file_order_.clear_watch_on_start) (void)pitlane::file_order_clear_dir(file_order_.watch_dir);
        }
        last_file_order_us_ = 0;
    }

    // Poll the drop folder on the trading beat. Files use the same flat rules as
    // the portfolio paste box; auto_send posts Direct rows through the console
    // gate. Each file moves to a dated backup so a restart cannot re-fire it.
    void scan_file_orders(int64_t now_us) noexcept {
        if (!file_order_.enabled || !file_order_.watch_dir[0]) return;
        const int64_t gap = static_cast<int64_t>(file_order_.poll_ms) * 1000;
        if (last_file_order_us_ != 0 && now_us - last_file_order_us_ < gap) return;
        last_file_order_us_ = now_us;
        char names[32][pitlane::kFileOrderNameLen]{};
        const int nf = pitlane::file_order_list(file_order_.watch_dir, file_order_.patterns, names, 32);
        if (nf <= 0) return;
        for (int i = 0; i < nf; ++i) {
            char path[pitlane::kFileOrderPathLen + pitlane::kFileOrderNameLen]{};
            std::snprintf(path, sizeof path, "%s/%s", file_order_.watch_dir, names[i]);
            if (!pitlane::file_order_ready(path)) continue;
            char* buf = static_cast<char*>(std::malloc(256 * 1024));
            if (!buf) continue;
            int len = 0;
            const bool ok_read = pitlane::file_order_read(path, buf, 256 * 1024, len);
            pitlane::FileOrderRow rows[pitlane::kFileOrderRows]{};
            int errors = 0;
            const int nr = ok_read ? pitlane::file_order_parse(buf, rows, file_order_.max_rows, &errors) : -1;
            std::free(buf);
            std::snprintf(file_order_status_.last_file, sizeof file_order_status_.last_file, "%s", names[i]);
            file_order_status_.last_us = now_us;
            file_order_status_.last_rows = nr > 0 ? nr : 0;
            file_order_status_.last_errors = errors;
            file_order_status_.last_sent = 0;
            bool fatal = !ok_read || nr < 0 || nr == 0;
            if (nr > 0 && file_order_.auto_send) {
                const uint32_t acct =
                    file_order_.default_acct ? file_order_.default_acct : (accs_.count() > 0 ? accs_.spec(0).num : 0);
                const uint8_t env = paper_ ? pitlane::kEnvTest : pitlane::kEnvLive;
                if (acct == 0) {
                    fatal = true;
                    std::snprintf(file_order_status_.last_err, sizeof file_order_status_.last_err, "no default_acct");
                } else {
                    int sent = 0;
                    for (int r = 0; r < nr; ++r) {
                        if (const pitlane::SessionVerdict v = gate_entry(rows[r].name, 0, 0); !v.ok()) {
                            ++file_order_status_.last_errors;
                            continue;
                        }
                        pitlane::OpsCommand c{};
                        c.kind = static_cast<uint8_t>(pitlane::OpsKind::Direct);
                        c.acct = acct;
                        c.env = env;
                        c.name = rows[r].name;
                        c.side = rows[r].side;
                        c.qty = rows[r].qty;
                        c.px = pitlane::file_order_px_1e4(rows[r].px);
                        pitlane::OpsResult res{};
                        bool pending = false;
                        if (!send(c, res, pending) || res.code != 0) {
                            ++file_order_status_.last_errors;
                            continue;
                        }
                        ++sent;
                    }
                    file_order_status_.last_sent = sent;
                    fatal = (sent == 0);
                    if (!fatal)
                        std::snprintf(file_order_status_.last_err, sizeof file_order_status_.last_err, "%s", "");
                    else if (!file_order_status_.last_err[0])
                        std::snprintf(file_order_status_.last_err, sizeof file_order_status_.last_err, "send failed");
                }
            } else if (nr > 0) {
                std::snprintf(file_order_status_.last_err, sizeof file_order_status_.last_err, "dry-run");
                fatal = false;
            } else {
                std::snprintf(file_order_status_.last_err, sizeof file_order_status_.last_err,
                              ok_read ? "empty" : "read");
            }
            if ((!fatal) || file_order_.move_on_error)
                (void)pitlane::file_order_backup(path, file_order_.backup_dir, names[i]);
            if (fatal) ++file_order_status_.files_bad;
            else ++file_order_status_.files_ok;
            char note[160]{};
            std::snprintf(note, sizeof note, "file-order %s rows=%d sent=%d err=%d", names[i],
                          file_order_status_.last_rows, file_order_status_.last_sent,
                          file_order_status_.last_errors);
            logs_.add(now_us, fatal ? pitlane::kLogWarn : pitlane::kLogInfo, pitlane::kLogOps, note);
        }
    }

    void render_file_order() noexcept {
        Out o{json_, kJsonCap, 0};
        const pitlane::FileOrderStatus& st = file_order_status_;
        o.add("{\"code\":0,\"enabled\":%d,\"auto_send\":%d,\"watch_dir\":\"", st.enabled, st.auto_send);
        json_escape(o, st.watch_dir, static_cast<int>(std::strlen(st.watch_dir)));
        o.add("\",\"backup_dir\":\"");
        json_escape(o, st.backup_dir, static_cast<int>(std::strlen(st.backup_dir)));
        o.add("\",\"last_file\":\"");
        json_escape(o, st.last_file, static_cast<int>(std::strlen(st.last_file)));
        o.add("\",\"last_err\":\"");
        json_escape(o, st.last_err, static_cast<int>(std::strlen(st.last_err)));
        o.add("\",\"last_us\":%lld,\"last_rows\":%d,\"last_sent\":%d,\"last_errors\":%d,"
              "\"files_ok\":%d,\"files_bad\":%d,\"path\":\"",
              static_cast<long long>(st.last_us), st.last_rows, st.last_sent, st.last_errors, st.files_ok,
              st.files_bad);
        json_escape(o, file_order_path_, static_cast<int>(std::strlen(file_order_path_)));
        o.add("\"}");
        json_len_ = o.n;
    }

    // ---- expected process inventory ---------------------------------------

    // The apps.conf list is what the deployment says should be running, in start
    // order. The console shows it beside the live gateways so an operator can see
    // a process that never came up, not just one that is stopped.
    void load_apps_conf() noexcept {
        apps_n_ = 0;
        apps_loaded_ = 0;
        if (!apps_path_[0]) return;
        const int n = pitlane::load_apps(apps_path_, apps_, pitlane::kMaxApps);
        if (n < 0) return;
        pitlane::sort_apps(apps_, n);
        apps_n_ = n;
        apps_loaded_ = 1;
        std::printf("[ops] apps.conf %s: %d process(es)\n", apps_path_, n);
    }

    // Reference tables the console edits. Each is optional: a missing file leaves the
    // table empty and the console shows an empty list rather than refusing to start,
    // because a deployment only needs the tables it actually uses.
    void load_tables() noexcept {
        trading_ops::conf_sibling(conf_path_, "blacklist.conf", bl_path_, sizeof bl_path_);
        trading_ops::conf_sibling(conf_path_, "products.conf", prod_path_, sizeof prod_path_);
        trading_ops::conf_sibling(conf_path_, "traders.conf", trader_path_, sizeof trader_path_);
        trading_ops::conf_sibling(conf_path_, "rates.conf", rate_path_, sizeof rate_path_);
        trading_ops::conf_sibling(conf_path_, "indicators.conf", ind_path_, sizeof ind_path_);
        trading_ops::conf_sibling(conf_path_, "roles.conf", role_path_, sizeof role_path_);
        trading_ops::conf_sibling(conf_path_, "app-versions.conf", appver_path_, sizeof appver_path_);

        const int bl = blacklist_.load(bl_path_);
        if (bl >= 0) {
            // The pre-trade guard's two sets are the enforcement point, so a blacklist
            // file that loads must take effect before the first order is checked.
            blacklist_.apply(pre_.open_blacklist(), pre_.close_blacklist());
            std::printf("[ops] blacklist.conf %s: %d instrument(s)\n", bl_path_, bl);
        } else {
            std::printf("[ops] %s not found; blacklists come from ops.conf\n", bl_path_);
        }
        const int pr = products_.load(prod_path_);
        const int tr = traders_.load(trader_path_);
        const int rt = rates_.load(rate_path_);
        const int id = indicators_.load(ind_path_);
        const int ap = appver_.load(appver_path_);
        // Roles are seeded rather than left empty: a deployment that never touched the
        // file must keep the compiled ladder, and a new one gets it written out so it
        // can be edited.
        if (roles_.load(role_path_) <= 0) {
            pitlane::role_seed_builtin(roles_);
            (void)roles_.save(role_path_);
            std::printf("[ops] seeded %s with the built-in roles\n", role_path_);
        }
        if (pr >= 0 || tr >= 0 || rt >= 0 || id >= 0 || ap >= 0) {
            std::printf("[ops] tables: %d product(s), %d trader(s), %d rate(s), %d indicator(s), %d update(s)\n",
                        pr > 0 ? pr : 0, tr > 0 ? tr : 0, rt > 0 ? rt : 0, id > 0 ? id : 0, ap > 0 ? ap : 0);
        }
    }

    // Per-account pre-trade limits. A deployment with one account needs no file, so a
    // missing one is not an error; the global set in ops.conf then applies to every
    // account, which is the historical behaviour.
    void load_acct_limits() noexcept {
        acct_n_ = 0;
        if (!acct_path_[0]) return;
        const int n = pitlane::acct_limits_load(acct_path_, acct_rows_, pitlane::kAcctLimitRows);
        if (n < 0) {
            std::printf("[ops] %s not found; every account uses the global pre-trade rules\n", acct_path_);
            return;
        }
        acct_n_ = n;
        apply_acct_limits();
        std::printf("[ops] risk-acct.conf %s: %d account rule set(s)\n", acct_path_, n);
    }

    // Pushes the table into the guard. Called from the trading thread and from the
    // HTTP thread after an edit, so it takes the monitor lock the two share.
    void apply_acct_limits() noexcept {
        MonGuard g(mon_lock_);
        for (int i = 0; i < acct_n_; ++i)
            pre_.set_acct_limits(acct_rows_[i].acct, acct_rows_[i].lim, acct_rows_[i].counter);
    }

    // The monitoring configuration: which subsystems exist and when they should be
    // up, the bands each risk bucket carries, and the account groups. A missing
    // file is not an error; the console then shows the inventory as one site with
    // the compiled bands.
    void load_monitor_conf() noexcept {
        mon_conf_.clear();
        hist_.clear();
        if (!mon_path_[0]) return;
        const int n = mon_conf_.load(mon_path_);
        if (n < 0) {
            std::printf("[ops] %s not found; monitor uses compiled defaults\n", mon_path_);
            return;
        }
        std::printf("[ops] monitor.conf %s: %d site(s), %d limit(s), %d group(s)\n", mon_path_,
                    mon_conf_.site_count(), mon_conf_.limit_count(), mon_conf_.group_count());
    }

    // Rebuilds the group book from the PMS and the current marks. Runs on the
    // trading thread once per beat: the HTTP thread only reads the published rows.
    void publish_groups(pitlane::FullFlow& flow, int64_t now_us) noexcept {
        group_n_ = 0;
        // Everything below reads `mon_conf_` and writes the published rows, so one
        // guard covers the whole rebuild. The section is a fixed small fold at 1 Hz.
        MonGuard g(mon_lock_);
        if (mon_conf_.group_count() <= 0) return;
        // Every name any group account holds, gathered once so the fold does not
        // walk the PMS per account.
        constexpr int kGroupNameCap = 64;
        uint32_t names[kGroupNameCap]{};
        int nn = 0;
        for (int r = 0; r < flow.pms().size() && nn < kGroupNameCap; ++r) {
            const pitlane::PmsPos& pm = flow.pms().at(r);
            if (pm.acct == 0 || pm.name == 0) continue;
            if (pm.long_qty == 0 && pm.short_qty == 0) continue;
            bool dup = false;
            for (int i = 0; i < nn; ++i) {
                if (names[i] == pm.name) {
                    dup = true;
                    break;
                }
            }
            if (!dup) names[nn++] = pm.name;
        }
        const pitlane::Pms<64>& pms = flow.pms();
        const auto qty_of = [&pms](uint32_t acct, uint32_t name) -> int64_t {
            const pitlane::PmsPos* p = pms.find(acct, name);
            return p ? p->long_qty - p->short_qty : 0;
        };
        const auto mark_fn = [this](uint32_t name) -> int64_t { return mark_of(name); };
        // A configured group with nothing held still reports its caps, so an idle
        // book is visible instead of vanishing from the page; `group_fold` handles
        // an empty name set.
        group_n_ = pitlane::group_fold(mon_conf_, names, nn, qty_of, mark_fn, group_book_, group_rows_,
                                       pitlane::kMaxGroups, now_us);
        // A newly breached group raises one alarm on the upward edge, so a book
        // past its ceiling is not merely a red cell in a table nobody is watching.
        static_assert(pitlane::kMaxGroups <= sizeof(uint32_t) * 8, "one bit per group");
        uint32_t bits = 0;
        for (int i = 0; i < group_n_; ++i)
            if (group_rows_[i].breach) bits |= 1u << i;
        const uint32_t raised = bits & ~group_breach_bits_;
        for (int i = 0; i < group_n_; ++i) {
            if ((raised & (1u << i)) == 0) continue;
            (void)alarms_.push(pitlane::kAlarmRisk, pitlane::kAlarmCritical, paper_ ? pitlane::kEnvTest
                                                                                    : pitlane::kEnvLive,
                               now_us, "group %s breached (%s)", group_rows_[i].name,
                               pitlane::group_breach_name(group_rows_[i].breach));
        }
        group_breach_bits_ = bits;
    }

    // The inventory joined against live gateway state. Gateway ids in gateways.conf
    // are matched to app names, so a row reads "expected, running" rather than only
    // "expected". A name the host never mentions is `missing`, which is what makes a
    // typo in apps.conf visible instead of silent.
    // One app-host row as the agent published it. The board carries the pid in
    // `bytes` and the parameters digest in `events`, which is what lets the console
    // tell "configured" from "running with these parameters".
    struct AppHostLive {
        char name[pitlane::kAppNameLen]{};
        uint32_t pid{0};
        uint64_t params_hash{0};
        uint8_t state{0};
        uint8_t found{0};
    };

    // One supervisor-owned role process. A role row carries the system conf the
    // supervisor launched it with, so the process inventory can show and edit
    // what is actually in effect rather than a name from a static file.
    struct RoleLive {
        char name[24]{};
        char role[16]{};
        char conf[96]{};
        uint32_t pid{0};
        uint32_t node{0};
        uint8_t state{0};
    };

    static void role_base_name(const char* name, char* out, int cap) noexcept {
        if (!out || cap <= 0) return;
        int i = 0;
        while (name && name[i] && name[i] != '@' && i + 1 < cap) {
            out[i] = name[i];
            ++i;
        }
        out[i] = 0;
        // strat0, strat1, ... all name the same role.
        while (i > 0 && out[i - 1] >= '0' && out[i - 1] <= '9') out[--i] = 0;
    }

    int collect_role_live(RoleLive* out, int cap) const noexcept {
        if (!cluster_share_ || !out || cap <= 0) return 0;
        trading_mp::GwShare rows[trading_mp::kGwCap];
        const int64_t now = trading_mp::mp_wall_us();
        int n = 0;
        for (int pass = 0; pass < 2; ++pass) {
            const int got = pass == 0
                                ? cluster_share_->local_gw.snapshot(rows, trading_mp::kGwCap)
                                : cluster_share_->remote_gw.snapshot(rows, trading_mp::kGwCap);
            for (int k = 0; k < got && n < cap; ++k) {
                if (rows[k].kind != static_cast<uint8_t>(pitlane::kGwRole)) continue;
                // A hard-killed supervisor leaves its rows behind. Age them out so
                // a stale pid is not offered as a live process.
                if (now - rows[k].stamp_us > 5000000) continue;
                bool dup = false;
                for (int i = 0; i < n; ++i)
                    if (std::strcmp(out[i].name, rows[k].id) == 0) dup = true;
                if (dup) continue;
                RoleLive& v = out[n++];
                v = RoleLive{};
                std::snprintf(v.name, sizeof v.name, "%s", rows[k].id);
                role_base_name(v.name, v.role, sizeof v.role);
                std::snprintf(v.conf, sizeof v.conf, "%s", rows[k].conf);
                v.pid = static_cast<uint32_t>(rows[k].bytes);
                v.node = rows[k].node;
                v.state = rows[k].state;
            }
        }
        return n;
    }

    // A standalone role publishes its gateway row with the system conf it was
    // launched with. Finding that row gives the inventory the real path and the
    // node that owns it, so a remote process can offer the same editor.
    bool gw_live_find(const char* name, trading_mp::GwShare& out) const noexcept {
        if (!cluster_share_ || !name || !name[0]) return false;
        trading_mp::GwShare rows[trading_mp::kGwCap];
        for (int pass = 0; pass < 2; ++pass) {
            const int got = pass == 0 ? cluster_share_->local_gw.snapshot(rows, trading_mp::kGwCap)
                                      : cluster_share_->remote_gw.snapshot(rows, trading_mp::kGwCap);
            for (int k = 0; k < got; ++k) {
                if (std::strcmp(rows[k].id, name) != 0) continue;
                out = rows[k];
                return true;
            }
        }
        return false;
    }

    static const RoleLive* role_live_of(const RoleLive* rows, int n, const char* name) noexcept {
        for (int i = 0; i < n; ++i)
            if (std::strcmp(rows[i].name, name) == 0) return &rows[i];
        return nullptr;
    }

    static const char* role_health_name(uint8_t state) noexcept {
        if (state == pitlane::kGwRunning || state == pitlane::kGwStarting) return "running";
        if (state == pitlane::kGwFailed) return "failed";
        return "stopped";
    }

    int collect_app_host(AppHostLive* out, int cap) const noexcept {
        if (!cluster_share_ || !out || cap <= 0) return 0;
        trading_mp::GwShare rows[trading_mp::kGwCap];
        int n = 0;
        for (int pass = 0; pass < 2; ++pass) {
            const int got = pass == 0
                                ? cluster_share_->local_gw.snapshot(rows, trading_mp::kGwCap)
                                : cluster_share_->remote_gw.snapshot(rows, trading_mp::kGwCap);
            for (int k = 0; k < got && n < cap; ++k) {
                if (rows[k].kind != static_cast<uint8_t>(pitlane::kGwApp)) continue;
                AppHostLive& v = out[n++];
                v = AppHostLive{};
                std::snprintf(v.name, sizeof v.name, "%s", rows[k].id);
                v.pid = static_cast<uint32_t>(rows[k].bytes);
                v.params_hash = rows[k].events;
                v.state = rows[k].state;
                v.found = 1;
            }
        }
        return n;
    }

    static const AppHostLive* app_host_of(const AppHostLive* rows, int n, const char* name) noexcept {
        for (int i = 0; i < n; ++i)
            if (std::strcmp(rows[i].name, name) == 0) return &rows[i];
        return nullptr;
    }

    void collect_app_live(pitlane::AppLive* out, int cap) noexcept {
        int n = 0;
        // This process serves the console and, in a paper or single-process run,
        // the engine loop itself. Reporting it keeps the inventory from calling its
        // own host missing.
        if (n < cap) {
            pitlane::AppLive& v = out[n++];
            v = pitlane::AppLive{};
            std::snprintf(v.name, sizeof v.name, "%s", "console");
            v.running = 1;
        }
        if (flow_ && n < cap) {
            pitlane::AppLive& v = out[n++];
            v = pitlane::AppLive{};
            std::snprintf(v.name, sizeof v.name, "%s", "engine");
            v.running = 1;
        }
        for (int i = 0; i < gw_.count() && n < cap; ++i) {
            const pitlane::GwSpec& g = gw_.spec(i);
            pitlane::AppLive& v = out[n++];
            v = pitlane::AppLive{};
            std::snprintf(v.name, sizeof v.name, "%s", g.id);
            const uint8_t st = effective_state(i);
            v.running = st == pitlane::kGwRunning ? 1 : 0;
            v.failed = st == pitlane::kGwFailed ? 1 : 0;
        }
        // Supervisor-owned role processes. A name that is also a venue gateway
        // keeps the gateway's state, because the gateway is what reaches the
        // venue; a process row with no gateway id joins the role row.
        RoleLive roles[16]{};
        const int rn = collect_role_live(roles, 16);
        for (int i = 0; i < rn && n < cap; ++i) {
            bool dup = false;
            for (int k = 0; k < n; ++k)
                if (std::strcmp(out[k].name, roles[i].name) == 0) dup = true;
            if (dup) continue;
            pitlane::AppLive& v = out[n++];
            v = pitlane::AppLive{};
            std::snprintf(v.name, sizeof v.name, "%s", roles[i].name);
            v.running = roles[i].state == pitlane::kGwRunning || roles[i].state == pitlane::kGwStarting ? 1 : 0;
            v.failed = roles[i].state == pitlane::kGwFailed ? 1 : 0;
        }
        // Processes the local app host owns. A name that is also a gateway keeps the
        // gateway's state, because the gateway is what actually reaches the venue.
        AppHostLive host[32]{};
        const int hn = collect_app_host(host, 32);
        for (int i = 0; i < hn && n < cap; ++i) {
            bool dup = false;
            for (int k = 0; k < n; ++k)
                if (std::strcmp(out[k].name, host[i].name) == 0) dup = true;
            if (dup) continue;
            pitlane::AppLive& v = out[n++];
            v = pitlane::AppLive{};
            std::snprintf(v.name, sizeof v.name, "%s", host[i].name);
            v.running = host[i].state == pitlane::kGwRunning || host[i].state == pitlane::kGwStarting ? 1 : 0;
            v.failed = host[i].state == pitlane::kGwFailed ? 1 : 0;
        }
        return;
    }

    // Role liveness. The stamps live in the shared block, so this reads them
    // without touching the roles themselves. A role that never stamped is
    // Unknown, which covers both "this deployment does not run it" and "not yet
    // started"; only a stamp that went quiet is Stale, which is the case the
    // supervisor cannot see because the pid is still valid.
    int collect_role_beats(pitlane::RoleBeat* out, int cap) noexcept {
        if (!cluster_share_ || !out || cap <= 0) return 0;
        const int64_t now = trading_mp::mp_wall_us();
        const int64_t stale = role_stale_us_;
        int n = 0;
        int64_t md_beat = cluster_share_->beat_md_us.load(std::memory_order_relaxed);
        int64_t td_beat = cluster_share_->beat_td_us.load(std::memory_order_relaxed);
        // One-process-per-gateway deployments stamp each gateway shard instead
        // of the shared md/td field, so fold the shard beats back in or the role
        // table reads "unknown" while the gateway processes are healthy.
        for (int i = 0; i < trading_mp::kLocalGwCap; ++i) {
            const int64_t mb = cluster_share_->md_slots[i].beat_us.load(std::memory_order_relaxed);
            const int64_t tb = cluster_share_->td_slots[i].beat_us.load(std::memory_order_relaxed);
            if (mb > md_beat) md_beat = mb;
            if (tb > td_beat) td_beat = tb;
        }
        const int64_t beats[3] = {md_beat, td_beat,
                                  cluster_share_->beat_engine_us.load(std::memory_order_relaxed)};
        for (int i = 0; i < pitlane::kRoleBeatSlots && n < cap; ++i) {
            pitlane::role_beat_fill(out[n++], pitlane::role_slot_name(i), beats[i], now, stale);
        }
        return n;
    }

    void render_role_beats() noexcept {
        pitlane::RoleBeat rows[pitlane::kRoleBeatSlots]{};
        const int n = collect_role_beats(rows, pitlane::kRoleBeatSlots);
        Out o{json_, kJsonCap, 0};
        o.add("{\"live\":%d,\"stalled\":%d,\"stale_us\":%lld,\"roles\":[",
              pitlane::role_beat_live(rows, n), pitlane::role_beat_stalled(rows, n),
              static_cast<long long>(role_stale_us_));
        for (int i = 0; i < n; ++i) {
            o.add("%s{\"name\":\"%s\",\"state\":\"%s\",\"age_us\":%lld}",
                  i ? "," : "", rows[i].name, pitlane::role_state_name(rows[i].state),
                  static_cast<long long>(rows[i].age_us));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // Operator attention: one ranked list of what needs action, folded from the
    // same live signals the detailed tables read. The console renders this
    // instead of repeating aggregate counters on every tab.
    void render_attention(uint8_t env) noexcept {
        trading_ops::AttentionInput in{};
        pitlane::StatusSnapshot s{};
        const bool has_snap = read_snapshot(s);
        if (has_snap) {
            in.state = s.state;
            in.halted = s.halted;
            in.md_up = s.md_up;
            in.td_up = s.td_up;
        }
        for (int i = 0; i < gw_.count() && in.gw_n < trading_ops::kAttnMaxGw; ++i) {
            const pitlane::GwSpec& g = gw_.spec(i);
            if (g.env_bit != env) continue;
            pitlane::GwStatus st{};
            if (!overlay_status(i, st)) st = gw_.status(i);
            trading_ops::AttentionGateway& row = in.gw[in.gw_n++];
            row.id = g.id;
            row.state = st.state;
            row.auto_start = g.auto_start ? 1 : 0;
        }
        pitlane::AppLive live[32]{};
        collect_app_live(live, 32);
        AppHostLive hosts[32]{};
        const int hn = collect_app_host(hosts, 32);
        for (int i = 0; i < apps_n_ && in.app_n < trading_ops::kAttnMaxApps; ++i) {
            const pitlane::AppSpec& a = apps_[i];
            const pitlane::AppHealth h = pitlane::app_health(a, live, 32);
            const AppHostLive* hl = app_host_of(hosts, hn, a.name);
            const uint64_t want = pitlane::app_params_hash(a.params);
            const bool drift = hl && hl->pid > 0 && hl->params_hash != 0 && hl->params_hash != want;
            trading_ops::AttentionApp& row = in.app[in.app_n++];
            row.name = a.name;
            row.enabled = a.enabled;
            row.health = static_cast<uint8_t>(h);
            row.drift = drift ? 1 : 0;
        }
        pitlane::RoleBeat beats[pitlane::kRoleBeatSlots]{};
        const int bn = collect_role_beats(beats, pitlane::kRoleBeatSlots);
        for (int i = 0; i < bn && in.role_n < trading_ops::kAttnMaxRoles; ++i) {
            trading_ops::AttentionRole& row = in.role[in.role_n++];
            row.name = beats[i].name;
            row.state = static_cast<uint8_t>(beats[i].state);
            row.age_us = beats[i].age_us;
        }
        pitlane::Alarm alarms[32]{};
        const int an = alarms_.recent(alarms, 32, 0, env, true);
        for (int i = 0; i < an && in.alarm_n < trading_ops::kAttnMaxAlarms; ++i) {
            trading_ops::AttentionAlarm& row = in.alarm[in.alarm_n++];
            row.seq = alarms[i].seq;
            row.sev = alarms[i].sev;
            row.kind = pitlane::alarm_kind_name(alarms[i].kind);
            row.text = alarms[i].text;
        }
        if (has_snap) {
            pitlane::HealthSample hs{};
            hs.cpu_ppm = s.cpu_ppm;
            hs.mem_ppm = s.mem_ppm;
            hs.load_ppm = s.load_1m_ppm;
            hs.threads = s.threads;
            hs.fds = s.fds;
            hs.disk_used_ppm = s.disk_used_ppm;
            hs.cpu_count = s.cpu_count;
            hs.cpu_user_ppm = s.cpu_user_ppm;
            hs.cpu_sys_ppm = s.cpu_sys_ppm;
            hs.cpu_idle_ppm = s.cpu_idle_ppm;
            hs.cpu_iowait_ppm = s.cpu_iowait_ppm;
            hs.mem_total_kb = s.mem_total_kb;
            hs.mem_used_kb = s.mem_used_kb;
            hs.mem_cached_kb = s.mem_cached_kb;
            hs.disk_total_kb = s.disk_total_kb;
            hs.disk_used_kb = s.disk_used_kb;
            hs.rx_total = s.rx_total;
            hs.tx_total = s.tx_total;
            hs.rx_bps = s.rx_bps;
            hs.tx_bps = s.tx_bps;
            hs.uptime_s = s.host_uptime_s;
            const int64_t now = now_us();
            hs.heartbeat_us = s.last_beat_us > 0 && now > s.last_beat_us ? now - s.last_beat_us : 0;
            pitlane::HealthState st{};
            pitlane::health_eval(hs, health_limits_, st);
            in.host_level = st.level;
            in.host_bits = st.bits;
        }
        trading_ops::AttentionItem items[trading_ops::kAttnMaxOut]{};
        trading_ops::AttentionSummary sum{};
        const int n = trading_ops::build_attention(in, items, trading_ops::kAttnMaxOut, &sum);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"stamp_us\":%lld,\"env\":\"%s\",\"count\":%d,\"critical\":%d,\"warn\":%d,\"info\":%d,"
              "\"truncated\":%u,\"items\":[",
              static_cast<long long>(now_us()), pitlane::acc_env_name(env), sum.count, sum.critical, sum.warn, sum.info,
              static_cast<unsigned>(sum.truncated));
        for (int i = 0; i < n; ++i) {
            const trading_ops::AttentionItem& it = items[i];
            o.add("%s{\"sev\":\"%s\",\"kind\":\"%s\",\"code\":\"%s\",\"target\":\"", i ? "," : "",
                  trading_ops::attn_sev_name(it.sev), trading_ops::attn_kind_name(it.kind),
                  trading_ops::attn_code_name(it.code));
            json_escape(o, it.target, static_cast<int>(std::strlen(it.target)));
            o.add("\",\"detail\":\"");
            json_escape(o, it.detail, static_cast<int>(std::strlen(it.detail)));
            o.add("\",\"ref\":%llu}", static_cast<unsigned long long>(it.ref));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_apps(uint8_t env) noexcept {
        pitlane::AppLive live[32]{};
        collect_app_live(live, 32);
        int running = 0;
        int missing = 0;
        MonGuard g(mon_lock_);
        const int bad = pitlane::app_health_tally(apps_, apps_n_, live, 32, &running, &missing);
        // `bad` counts every enabled row that is not running, missing included;
        // report the two apart so the header does not add a missing row twice.
        int down = bad > missing ? bad - missing : 0;
        AppHostLive host[32]{};
        const int hn = collect_app_host(host, 32);
        RoleLive roles[16]{};
        const int rn = collect_role_live(roles, 16);
        const uint32_t local_node = cluster_share_ ? cluster_share_->cluster_node.load(std::memory_order_relaxed) : 0;
        const uint32_t self_pid = static_cast<uint32_t>(::getpid());
        bool self_seen = false;
        // Count supervisor roles, gateway processes, and the single-process host
        // before writing the header so the summary matches the rows below.
        bool role_counted[16]{};
        for (int i = 0; i < apps_n_; ++i) {
            const RoleLive* rl = role_live_of(roles, rn, apps_[i].name);
            if (rl) {
                for (int k = 0; k < rn; ++k)
                    if (&roles[k] == rl) role_counted[k] = true;
                if (rl->pid == self_pid) self_seen = true;
            } else {
                const AppHostLive* hl = app_host_of(host, hn, apps_[i].name);
                if (hl && hl->pid == self_pid) self_seen = true;
                else if (apps_[i].exec[0] == 0 &&
                         (std::strcmp(apps_[i].name, "console") == 0 ||
                          (!cluster_share_ && std::strcmp(apps_[i].role, "engine") == 0)))
                    self_seen = true;
            }
        }
        for (int i = 0; i < rn; ++i) {
            if (roles[i].pid == self_pid) self_seen = true;
            if (role_counted[i]) continue;
            if (roles[i].state == pitlane::kGwRunning || roles[i].state == pitlane::kGwStarting) ++running;
            else ++down;
        }
        for (int i = 0; i < gw_.count(); ++i) {
            const pitlane::GwSpec& gs = gw_.spec(i);
            if (gs.env_bit != env) continue;
            bool dup = false;
            for (int k = 0; k < apps_n_ && !dup; ++k)
                if (std::strcmp(apps_[k].name, gs.id) == 0) dup = true;
            for (int k = 0; k < rn && !dup; ++k)
                if (std::strcmp(roles[k].name, gs.id) == 0) dup = true;
            if (dup) continue;
            pitlane::GwStatus gst{};
            if (!overlay_status(i, gst)) gst = gw_.status(i);
            if (gst.state == pitlane::kGwRunning || gst.state == pitlane::kGwStarting) ++running;
            else ++down;
        }
        if (!self_seen) ++running;
        Out o{json_, kJsonCap, 0};
        o.add("{\"loaded\":%u,\"running\":%d,\"not_running\":%d,\"missing\":%d,\"apps\":[",
              static_cast<unsigned>(apps_loaded_), running, down, missing);
        bool first = true;
        bool role_listed[16]{};
        for (int i = 0; i < apps_n_; ++i) {
            const pitlane::AppSpec& a = apps_[i];
            const pitlane::AppHealth h = pitlane::app_health(a, live, 32);
            const AppHostLive* hl = app_host_of(host, hn, a.name);
            const RoleLive* rl = role_live_of(roles, rn, a.name);
            // A row is controllable when it declares `exec=` (the app host runs it)
            // or when the supervisor publishes it as a role process; a row whose
            // name matches a venue gateway gets gateway controls, and a single-
            // process console row is the built-in process itself.
            const bool managed_exec = a.exec[0] != 0;
            const bool managed_role = rl != nullptr;
            const bool console_row = std::strcmp(a.name, "console") == 0 && !managed_exec && !managed_role;
            const bool engine_builtin = !cluster_share_ && std::strcmp(a.role, "engine") == 0 &&
                                        !managed_exec && !managed_role;
            const bool builtin_row = console_row || engine_builtin;
            const int gidx = gw_.index_of(a.name);
            const bool gw_row = gidx >= 0 && gw_.spec(gidx).env_bit == env;
            pitlane::GwStatus gst{};
            if (gw_row && !overlay_status(gidx, gst)) gst = gw_.status(gidx);
            const bool managed = managed_exec || managed_role || gw_row;
            const char* control = managed_role ? "role"
                                 : (managed_exec ? "exec"
                                                 : (gw_row ? "gateway" : (builtin_row ? "builtin" : "none")));
            // `drift` is the case a config edit cannot settle by itself: the process is
            // up, but it was started with different parameters than the file now states,
            // so only a restart makes what runs match what is written.
            const uint64_t want = pitlane::app_params_hash(a.params);
            const bool drift = hl && hl->pid > 0 && hl->params_hash != 0 && hl->params_hash != want;
            trading_mp::GwShare gwl{};
            const bool have_gwl = gw_live_find(a.name, gwl);
            uint32_t pid = rl ? rl->pid : (hl ? hl->pid : 0);
            if (builtin_row) pid = self_pid;
            else if (!pid && gw_row && have_gwl &&
                     (gw_.spec(gidx).kind == pitlane::kGwMd || gw_.spec(gidx).kind == pitlane::kGwTd))
                pid = static_cast<uint32_t>(gwl.bytes);
            if (pid == self_pid) self_seen = true;
            const bool gw_remote = have_gwl && gwl.node != local_node;
            char resolved_conf[512]{};
            resolve_conf_path(a.path, a.config, resolved_conf, sizeof resolved_conf);
            const char* main_conf = builtin_row ? (sys_conf_path_[0] ? sys_conf_path_ : conf_path_)
                                     : (resolved_conf[0] ? resolved_conf
                                                    : (gw_row ? (gw_.spec(gidx).conf[0] ? gw_.spec(gidx).conf
                                                                                        : (sys_conf_path_[0] ? sys_conf_path_ : conf_path_))
                                                               : ""));
            const char* conf = rl && rl->conf[0] ? rl->conf
                              : (have_gwl && gwl.conf[0] ? gwl.conf : (gw_remote ? "" : main_conf));
            const uint32_t row_node = rl ? rl->node : (have_gwl ? gwl.node : 0u);
            const char* health_name = !a.enabled ? pitlane::app_health_name(h)
                                     : builtin_row ? "running"
                                     : (gw_row ? role_health_name(gst.state) : pitlane::app_health_name(h));
            if (!first) o.add(",");
            first = false;
            o.add("{\"name\":\"%s\",\"role\":\"%s\",\"order\":%d,\"depends\":\"%s\","
                  "\"path\":\"%s\",\"config\":\"%s\",\"site\":\"%s\",\"python\":%u,\"enabled\":%u,"
                  "\"begin_min\":%d,\"end_min\":%d,\"health\":\"%s\","
                  "\"managed\":%u,\"pid\":%u,\"params\":\"%s\",\"drift\":%u,"
                  "\"control\":\"%s\",\"node\":%u,\"local_node\":%u,\"builtin\":%u}",
                  a.name, a.role, a.order, a.depends, a.path, conf, a.site, static_cast<unsigned>(a.python),
                  static_cast<unsigned>(a.enabled), a.begin_min, a.end_min, health_name,
                  managed ? 1u : 0u, pid, a.params, drift ? 1u : 0u, control,
                  row_node, local_node, builtin_row ? 1u : 0u);
            if (rl) {
                for (int k = 0; k < rn; ++k)
                    if (&roles[k] == rl) role_listed[k] = true;
            }
        }
        // Venue gateway processes are first-class backend processes too. List
        // them beside apps.conf rows so one inventory covers every process the
        // console can start, stop, restart, and whose config it can edit.
        for (int i = 0; i < gw_.count(); ++i) {
            const pitlane::GwSpec& gs = gw_.spec(i);
            if (gs.env_bit != env) continue;
            bool dup = false;
            for (int k = 0; k < apps_n_ && !dup; ++k)
                if (std::strcmp(apps_[k].name, gs.id) == 0) dup = true;
            for (int k = 0; k < rn && !dup; ++k)
                if (std::strcmp(roles[k].name, gs.id) == 0) dup = true;
            if (dup) continue;
            pitlane::GwStatus gst{};
            if (!overlay_status(i, gst)) gst = gw_.status(i);
            const bool gw_on = gst.state == pitlane::kGwRunning || gst.state == pitlane::kGwStarting;
            trading_mp::GwShare gwl{};
            const bool have_gwl = gw_live_find(gs.id, gwl);
            const char* conf = have_gwl && gwl.conf[0] ? gwl.conf : (sys_conf_path_[0] ? sys_conf_path_ : conf_path_);
            const uint32_t row_node = have_gwl ? gwl.node : local_node;
            const uint32_t gw_pid = (have_gwl && (gs.kind == pitlane::kGwMd || gs.kind == pitlane::kGwTd))
                                        ? static_cast<uint32_t>(gwl.bytes)
                                        : 0u;
            if (!first) o.add(",");
            first = false;
            o.add("{\"name\":\"%s\",\"role\":\"%s\",\"order\":%d,\"depends\":\"\","
                  "\"path\":\"\",\"config\":\"%s\",\"site\":\"\",\"python\":0,\"enabled\":1,"
                  "\"begin_min\":0,\"end_min\":0,\"health\":\"%s\","
                  "\"managed\":1,\"pid\":%u,\"params\":\"\",\"drift\":0,"
                  "\"control\":\"gateway\",\"node\":%u,\"local_node\":%u,\"builtin\":0}",
                  gs.id, pitlane::gw_kind_name(gs.kind), 20 + i, conf, role_health_name(gst.state), gw_pid,
                  row_node, local_node);
            (void)gw_on;
        }
        // A supervisor owns roles the deployment need not list in apps.conf. Show
        // them anyway, so the console can control every process the host started.
        for (int i = 0; i < rn; ++i) {
            if (role_listed[i]) continue;
            const RoleLive& r = roles[i];
            if (!first) o.add(",");
            first = false;
            o.add("{\"name\":\"%s\",\"role\":\"%s\",\"order\":%d,\"depends\":\"\","
                  "\"path\":\"\",\"config\":\"%s\",\"site\":\"\",\"python\":0,\"enabled\":1,"
                  "\"begin_min\":0,\"end_min\":0,\"health\":\"%s\","
                  "\"managed\":1,\"pid\":%u,\"params\":\"\",\"drift\":0,"
                  "\"control\":\"role\",\"node\":%u,\"local_node\":%u,\"builtin\":0}",
                  r.name, r.role, 90 + i, r.conf, role_health_name(r.state), r.pid, r.node, local_node);
            if (r.pid == self_pid) self_seen = true;
        }
        // A single-process deployment runs the console, engine, and any paper
        // gateway in one process with no supervisor row; show that process so
        // the inventory is never empty and its config stays editable.
        if (!self_seen) {
            if (!first) o.add(",");
            first = false;
            const char* conf = sys_conf_path_[0] ? sys_conf_path_ : conf_path_;
            o.add("{\"name\":\"console\",\"role\":\"console\",\"order\":0,\"depends\":\"\","
                  "\"path\":\"\",\"config\":\"%s\",\"site\":\"\",\"python\":0,\"enabled\":1,"
                  "\"begin_min\":0,\"end_min\":0,\"health\":\"running\","
                  "\"managed\":0,\"pid\":%u,\"params\":\"\",\"drift\":0,"
                  "\"control\":\"builtin\",\"node\":%u,\"local_node\":%u,\"builtin\":1}",
                  conf, static_cast<unsigned>(self_pid), local_node, local_node);
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // ---- subsystem sites ---------------------------------------------------

    // The wall clock in the terms a site's calendar speaks: weekday 1..7 with
    // Monday first, and minute of the day. Read once per request so every row on a
    // page agrees about the time. A site window is written in local time, which is
    // what an operator reads off the wall, so this converts through the host's own
    // zone rather than using the UTC epoch arithmetic.
    static pitlane::SiteClock site_clock_now() noexcept {
        pitlane::SiteClock c{};
        const int64_t now = SimOpsImpl::now_us();
        const std::time_t secs = static_cast<std::time_t>(now / 1000000ll);
        std::tm tm{};
        if (::localtime_r(&secs, &tm) == nullptr) {
            // A host with no usable zone falls back to UTC arithmetic rather than
            // reporting every site as off-week.
            const int64_t day = now / 86400000000ll;
            c.weekday = pitlane::weekday_from_epoch_day(day);
            c.minute = static_cast<int>((now % 86400000000ll) / 60000000ll);
            return c;
        }
        c.weekday = tm.tm_wday == 0 ? 7 : tm.tm_wday; // tm_wday is Sunday = 0
        c.minute = tm.tm_hour * 60 + tm.tm_min;
        return c;
    }

    // One row per configured site, each joined against the inventory it owns and
    // the freshness of the last report that mentioned it. A site the file does not
    // describe but the inventory references is still reported, under the raw id, so
    // an app bound to a typo is visible rather than silently dropped.
    void render_sites() noexcept {
        pitlane::AppLive live[32]{};
        collect_app_live(live, 32);
        const pitlane::SiteClock clock = site_clock_now();
        const int64_t wall = SimOpsImpl::now_us();
        MonGuard g(mon_lock_);
        Out o{json_, kJsonCap, 0};
        o.add("{\"weekday\":%d,\"minute\":%d,\"stale_us\":%lld,\"sites\":[", clock.weekday, clock.minute,
              static_cast<long long>(site_stale_us_));
        int first = 1;
        int alerting = 0;
        for (int i = 0; i < mon_conf_.site_count(); ++i) {
            const pitlane::SiteSpec& s = mon_conf_.site(i);
            pitlane::SiteRow row{};
            std::snprintf(row.id, sizeof row.id, "%s", s.id);
            std::snprintf(row.name, sizeof row.name, "%s", s.name);
            std::snprintf(row.machine, sizeof row.machine, "%s", s.machine);
            row.begin_min = s.begin_min;
            row.end_min = s.end_min;
            row.week_begin = s.week_begin;
            row.week_end = s.week_end;
            row.enabled = s.enabled;
            // Apps bound to this site by `site=`.
            pitlane::AppSpec owned[pitlane::kMaxApps]{};
            int on = 0;
            for (int k = 0; k < apps_n_ && on < pitlane::kMaxApps; ++k) {
                if (std::strcmp(apps_[k].site, s.id) != 0) continue;
                owned[on++] = apps_[k];
            }
            pitlane::SiteRow tallied{};
            pitlane::site_tally(owned, on, row, live, 32, tallied, clock);
            // A site on this host reports through the console's own beat, so its
            // freshness comes from the loop; one that names another machine has no
            // local channel, so only the inventory decides and the age stays -1.
            const bool local = s.machine[0] == 0;
            const int64_t beat = last_beat_us_.load(std::memory_order_relaxed);
            int64_t age = (local && beat > 0) ? wall - beat : -1;
            // The beat thread stamps after `wall` was sampled here; a few
            // microseconds of clock skew must not turn a live site stale.
            if (local && beat > 0 && age < 0) age = 0;
            const bool fresh = local ? (age >= 0 && age <= site_stale_us_) : true;
            tallied.report_age_us = age;
            tallied.state = static_cast<uint8_t>(pitlane::site_row_state(s, clock, fresh, tallied.down));
            if (pitlane::site_state_alerting(static_cast<pitlane::SiteState>(tallied.state))) ++alerting;
            if (!first) o.add(",");
            first = 0;
            o.add("{\"id\":\"%s\",\"name\":\"%s\",\"machine\":\"%s\",\"begin_min\":%d,\"end_min\":%d,"
                  "\"week_begin\":%d,\"week_end\":%d,\"enabled\":%u,\"state\":\"%s\",\"apps\":%d,"
                  "\"expected\":%d,\"running\":%d,\"down\":%d,\"missing\":%d,\"report_age_us\":%lld,"
                  "\"members\":[",
                  tallied.id, tallied.name, tallied.machine, tallied.begin_min, tallied.end_min,
                  tallied.week_begin, tallied.week_end, static_cast<unsigned>(tallied.enabled),
                  pitlane::site_state_name(static_cast<pitlane::SiteState>(tallied.state)), tallied.apps,
                  tallied.expected, tallied.running, tallied.down, tallied.missing,
                  static_cast<long long>(tallied.report_age_us));
            for (int k = 0; k < on; ++k) {
                const pitlane::AppSpec& a = owned[k];
                // An app outside its own window reads `off-hours` instead of missing,
                // so a day-session strategy does not look broken at night.
                const char* st = pitlane::app_row_state(a, live, 32, clock);
                o.add("%s{\"name\":\"%s\",\"role\":\"%s\",\"order\":%d,\"enabled\":%u,\"python\":%u,"
                      "\"in_window\":%u,\"health\":\"%s\"}",
                      k ? "," : "", a.name, a.role, a.order, static_cast<unsigned>(a.enabled),
                      static_cast<unsigned>(a.python), pitlane::app_in_window(a, clock.minute) ? 1u : 0u, st);
            }
            o.add("]}");
        }
        // Every app whose `site=` resolves to nothing is reported under the raw id it
        // named, so a typo is visible as a subsystem of its own instead of vanishing.
        // Apps with no `site=` at all are reported once as `unbound`. Apps already
        // listed under a configured site are skipped here, or they would appear twice.
        bool orphan_done[pitlane::kMaxApps]{};
        for (int k = 0; k < apps_n_; ++k) {
            if (apps_[k].site[0] && mon_conf_.find_site(apps_[k].site) >= 0) orphan_done[k] = true;
        }
        // The key an app belongs to: its own `site=` when that names nothing in the
        // file, else "" for the `unbound` bucket.
        const auto orphan_key = [this](const pitlane::AppSpec& a) -> const char* {
            if (!a.site[0]) return "";
            return mon_conf_.find_site(a.site) < 0 ? a.site : nullptr;
        };
        for (int k = 0; k < apps_n_; ++k) {
            if (orphan_done[k]) continue;
            const char* group = orphan_key(apps_[k]);
            if (group == nullptr) continue;
            pitlane::AppSpec members[pitlane::kMaxApps]{};
            int mn = 0;
            int down = 0;
            int expected = 0;
            for (int q = 0; q < apps_n_; ++q) {
                if (orphan_done[q]) continue;
                const char* other = orphan_key(apps_[q]);
                if (other == nullptr || std::strcmp(other, group) != 0) continue;
                orphan_done[q] = true;
                if (mn < pitlane::kMaxApps) members[mn++] = apps_[q];
                if (!apps_[q].enabled || !pitlane::app_in_window(apps_[q], clock.minute)) continue;
                ++expected;
                if (pitlane::app_health(apps_[q], live, 32) != pitlane::AppHealth::Running) ++down;
            }
            if (mn == 0) continue;
            // Everything bound here is disabled or outside its window, so there is
            // nothing to be up: report `disabled` rather than claiming a healthy site.
            const char* st = expected == 0 ? "disabled" : (down > 0 ? "warn" : "up");
            if (!first) o.add(",");
            first = 0;
            o.add("{\"id\":\"\",\"name\":\"%s\",\"machine\":\"\",\"begin_min\":0,\"end_min\":0,"
                  "\"week_begin\":1,\"week_end\":7,\"enabled\":1,\"state\":\"%s\",\"apps\":%d,"
                  "\"expected\":%d,\"running\":%d,\"down\":%d,\"missing\":0,\"report_age_us\":-1,"
                  "\"members\":[",
                  group[0] ? group : "unbound", st, mn, expected, expected - down, down);
            for (int q = 0; q < mn; ++q) {
                const pitlane::AppSpec& a = members[q];
                o.add("%s{\"name\":\"%s\",\"role\":\"%s\",\"order\":%d,\"enabled\":%u,\"python\":%u,"
                      "\"in_window\":%u,\"health\":\"%s\"}",
                      q ? "," : "", a.name, a.role, a.order, static_cast<unsigned>(a.enabled),
                      static_cast<unsigned>(a.python), pitlane::app_in_window(a, clock.minute) ? 1u : 0u,
                      pitlane::app_row_state(a, live, 32, clock));
            }
            o.add("]}");
        }
        o.add("],\"alerting\":%d,\"configured\":%u}", alerting,
              static_cast<unsigned>(mon_conf_.site_count()));
        json_len_ = o.n;
    }

    // Account groups with their books, caps and headroom.
    void render_groups() noexcept {
        Out o{json_, kJsonCap, 0};
        MonGuard g(mon_lock_);
        o.add("{\"groups\":[");
        for (int i = 0; i < group_n_; ++i) {
            const pitlane::GroupView& g = group_rows_[i];
            const int spec_at = mon_conf_.find_group(g.name);
            if (i) o.add(",");
            o.add("{\"name\":\"%s\",\"accounts\":%d,\"gross\":%lld,\"net\":%lld,\"largest\":%lld,"
                  "\"max_gross\":%lld,\"max_net\":%lld,\"max_acct\":%lld,"
                  "\"gross_headroom\":%lld,\"net_headroom\":%lld,\"breach\":\"%s\",\"halted\":%u,\"members\":[",
                  g.name, static_cast<int>(g.accounts), static_cast<long long>(g.gross),
                  static_cast<long long>(g.net), static_cast<long long>(g.largest),
                  static_cast<long long>(g.max_gross), static_cast<long long>(g.max_net),
                  static_cast<long long>(g.max_acct), static_cast<long long>(g.gross_headroom),
                  static_cast<long long>(g.net_headroom), pitlane::group_breach_name(g.breach),
                  static_cast<unsigned>(g.halted));
            if (spec_at >= 0) {
                const pitlane::GroupSpec& spec = mon_conf_.group(spec_at);
                for (int k = 0; k < spec.n; ++k) o.add("%s%u", k ? "," : "", spec.acct[k]);
            }
            o.add("]}");
        }
        o.add("],\"configured\":%d}", mon_conf_.group_count());
        json_len_ = o.n;
    }

    // The configuration itself, so the console can edit what it displays without a
    // second load path: the sites, the band rows and the groups, verbatim.
    void render_monitor_conf() noexcept {
        Out o{json_, kJsonCap, 0};
        MonGuard g(mon_lock_);
        o.add("{\"path\":\"%s\",\"apps_path\":\"%s\",\"history_path\":\"%s\",\"sites\":[", mon_path_, apps_path_,
              mon_hist_path_);
        for (int i = 0; i < mon_conf_.site_count(); ++i) {
            const pitlane::SiteSpec& s = mon_conf_.site(i);
            o.add("%s{\"id\":\"%s\",\"name\":\"%s\",\"machine\":\"%s\",\"week_begin\":%d,\"week_end\":%d,"
                  "\"begin_min\":%d,\"end_min\":%d,\"enabled\":%u}",
                  i ? "," : "", s.id, s.name, s.machine, s.week_begin, s.week_end, s.begin_min, s.end_min,
                  static_cast<unsigned>(s.enabled));
        }
        o.add("],\"limits\":[");
        for (int i = 0; i < mon_conf_.limit_count(); ++i) {
            const pitlane::LimitSpec& l = mon_conf_.limit(i);
            o.add("%s{\"axis\":\"%s\",\"bucket\":\"%s\",\"name\":\"%s\",\"warn\":%lld,\"critical\":%lld}",
                  i ? "," : "", l.axis, l.bucket, l.name, static_cast<long long>(l.warn),
                  static_cast<long long>(l.critical));
        }
        o.add("],\"groups\":[");
        for (int i = 0; i < mon_conf_.group_count(); ++i) {
            const pitlane::GroupSpec& g = mon_conf_.group(i);
            o.add("%s{\"name\":\"%s\",\"max_gross\":%lld,\"max_net\":%lld,\"max_acct\":%lld,\"halt\":%u,"
                  "\"accounts\":[",
                  i ? "," : "", g.name, static_cast<long long>(g.max_gross), static_cast<long long>(g.max_net),
                  static_cast<long long>(g.max_acct), static_cast<unsigned>(g.halt));
            for (int k = 0; k < g.n; ++k) o.add("%s%u", k ? "," : "", g.acct[k]);
            o.add("]}");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // The bands the console shows beside a bucket: resolved from the file when it
    // has a row and from the compiled ceiling otherwise, so the page never has to
    // guess which source a number came from.
    // Per-account pre-trade rules, with the global set alongside so an operator can
    // see which ceiling a given account actually runs under. A row here is the
    // account's own complete set; `global` is what an account without a row gets.
    void render_acct_limits() noexcept {
        Out o{json_, kJsonCap, 0};
        MonGuard g(mon_lock_);
        o.add("{\"path\":\"%s\",\"rows\":%d,\"global\":{", acct_path_, acct_n_);
        const pitlane::PreLimits& gl = pre_limits_;
        o.add("\"max_notional\":[");
        for (int k = 0; k < 8; ++k) o.add("%s%lld", k ? "," : "", static_cast<long long>(gl.max_notional[k]));
        o.add("],\"max_orders_1s\":%d,\"max_orders_10s\":%d,\"max_market_orders_1s\":%d,"
              "\"max_cancel_ratio_ppm\":%d,\"min_orders_for_ratio\":%d,"
              "\"max_cancel_amount_ratio_ppm\":%d,\"cancel_amount_window_s\":%d,\"self_trade\":%u},",
              gl.max_orders_1s, gl.max_orders_10s, gl.max_market_orders_1s, gl.max_cancel_ratio_ppm,
              gl.min_orders_for_ratio, gl.max_cancel_amount_ratio_ppm, gl.cancel_amount_window_s,
              static_cast<unsigned>(gl.self_trade_block));
        o.add("\"accounts\":[");
        for (int i = 0; i < acct_n_; ++i) {
            const pitlane::AcctLimitRow& r = acct_rows_[i];
            char code[24]{};
            const int ai = accs_.index_of_num(r.acct);
            if (ai >= 0) std::snprintf(code, sizeof code, "%s", accs_.spec(ai).id);
            char ctr[24]{};
            if (r.counter > 0 && r.counter <= static_cast<uint32_t>(gw_.count()))
                std::snprintf(ctr, sizeof ctr, "%s", gw_.spec(static_cast<int>(r.counter) - 1).id);
            o.add("%s{\"acct\":%u,\"id\":\"", i ? "," : "", r.acct);
            json_escape(o, code, static_cast<int>(std::strlen(code)));
            o.add("\",\"counter\":%u,\"counter_id\":\"", r.counter);
            json_escape(o, ctr, static_cast<int>(std::strlen(ctr)));
            o.add("\",\"max_notional\":[");
            for (int k = 0; k < 8; ++k)
                o.add("%s%lld", k ? "," : "", static_cast<long long>(r.lim.max_notional[k]));
            o.add("],\"max_orders_1s\":%d,\"max_orders_10s\":%d,\"max_market_orders_1s\":%d,"
                  "\"max_cancel_ratio_ppm\":%d,\"min_orders_for_ratio\":%d,"
                  "\"max_cancel_amount_ratio_ppm\":%d,\"cancel_amount_window_s\":%d,\"self_trade\":%u}",
                  r.lim.max_orders_1s, r.lim.max_orders_10s, r.lim.max_market_orders_1s,
                  r.lim.max_cancel_ratio_ppm, r.lim.min_orders_for_ratio, r.lim.max_cancel_amount_ratio_ppm,
                  r.lim.cancel_amount_window_s, static_cast<unsigned>(r.lim.self_trade_block));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // Writes one account's rule set, or removes it. The file is rewritten and the
    // guard re-applied, so the next order sees the new ceiling without a restart.
    bool post_acct_limits(const pitlane::OpsSession& sess, const pitlane::HttpReq& req,
                          pitlane::HttpResp& resp) noexcept {
        char action[16]{};
        (void)trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action);
        int64_t acct = 0;
        if (!trading_ops::key_i64(req.body, req.body_len, "acct", acct) || acct <= 0 || acct > 0xffffffffll)
            return bad(resp, "acct");
        if (accs_.index_of_num(static_cast<uint32_t>(acct)) < 0) return fail(resp, "unknown account");
        // A counter narrows the row to one venue. It is looked up by gateway id first,
        // then by its numeric position, so a file can say `counter=ctp-td` or `counter=2`.
        int64_t counter = 0;
        char counter_tok[24]{};
        if (trading_ops::key_str(req.body, req.body_len, "counter", counter_tok, sizeof counter_tok) &&
            counter_tok[0]) {
            const int gi = gw_.index_of(counter_tok);
            counter = gi >= 0 ? static_cast<int64_t>(gi + 1) : std::strtoll(counter_tok, nullptr, 10);
        } else {
            (void)trading_ops::key_i64(req.body, req.body_len, "counter", counter);
        }
        if (counter < 0) counter = 0;
        if (counter > 0xffffffffll) counter = 0;

        int rc = 0;
        {
            MonGuard g(mon_lock_);
            if (std::strcmp(action, "remove") == 0) {
                if (!pitlane::acct_limits_remove(acct_rows_, acct_n_, static_cast<uint32_t>(acct),
                                                 static_cast<uint32_t>(counter)))
                    return fail(resp, "no such rule set");
                rc = pitlane::acct_limits_save(acct_path_, acct_rows_, acct_n_);
                if (rc >= 0)
                    (void)pre_.clear_acct_limits(static_cast<uint32_t>(acct), static_cast<uint32_t>(counter));
            } else {
                pitlane::AcctLimitRow row{};
                char notional[192]{};
                (void)trading_ops::key_str(req.body, req.body_len, "max_notional", notional, sizeof notional);
                (void)pitlane::acct_parse_list(notional, row.lim.max_notional, 8);
                int64_t v = 0;
                const auto take = [&](const char* key, int32_t& dst) {
                    int64_t x = 0;
                    if (!trading_ops::key_i64(req.body, req.body_len, key, x)) return;
                    if (x < 0) x = 0;
                    if (x > 0x7fffffffll) x = 0x7fffffffll;
                    dst = static_cast<int32_t>(x);
                };
                take("max_orders_1s", row.lim.max_orders_1s);
                take("max_orders_10s", row.lim.max_orders_10s);
                take("max_market_orders_1s", row.lim.max_market_orders_1s);
                take("max_cancel_ratio_ppm", row.lim.max_cancel_ratio_ppm);
                take("min_orders_for_ratio", row.lim.min_orders_for_ratio);
                take("max_cancel_amount_ratio_ppm", row.lim.max_cancel_amount_ratio_ppm);
                take("cancel_amount_window_s", row.lim.cancel_amount_window_s);
                if (row.lim.cancel_amount_window_s <= 0) row.lim.cancel_amount_window_s = 10;
                if (trading_ops::key_i64(req.body, req.body_len, "self_trade", v))
                    row.lim.self_trade_block = v != 0 ? 1 : 0;
                for (int k = 0; k < 8; ++k)
                    if (row.lim.max_notional[k] < 0) row.lim.max_notional[k] = 0;
                row.acct = static_cast<uint32_t>(acct);
                row.counter = static_cast<uint32_t>(counter);
                if (!pitlane::acct_limits_upsert(acct_rows_, acct_n_, pitlane::kAcctLimitRows, row))
                    return fail(resp, "account rule table full");
                rc = pitlane::acct_limits_save(acct_path_, acct_rows_, acct_n_);
                if (rc >= 0) (void)pre_.set_acct_limits(row.acct, row.lim, row.counter);
            }
        }
        if (rc < 0) return fail(resp, "cannot write risk-acct.conf");
        audit_op(sess, "risk-acct", action[0] ? action : "set");
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"accounts\":%d,\"bytes\":%d}", acct_n_, rc);
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    // ---- reference tables --------------------------------------------------
    // One GET per table for the page, and POST routes that edit one row at a time.
    // Each table is rendered from the in-memory copy the loader filled, and an edit
    // rewrites the file before it returns, so a restart reads what the page showed.

    void render_blacklist() noexcept {
        Out o{json_, kJsonCap, 0};
        MonGuard g(mon_lock_);
        o.add("{\"path\":\"%s\",\"rows\":%d,\"open\":%d,\"close\":%d,\"items\":[", bl_path_,
              blacklist_.count(), blacklist_.open_count(), blacklist_.close_count());
        for (int i = 0; i < blacklist_.count(); ++i) {
            const pitlane::BlacklistRow& r = blacklist_.at(i);
            o.add("%s{\"name\":%u,\"code\":\"", i ? "," : "", r.name);
            json_escape(o, code_of(r.name), static_cast<int>(std::strlen(code_of(r.name))));
            o.add("\",\"open\":%u,\"close\":%u,\"note\":\"", static_cast<unsigned>(r.open),
                  static_cast<unsigned>(r.close));
            json_escape(o, r.note, static_cast<int>(std::strlen(r.note)));
            o.add("\"}");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_products() noexcept {
        Out o{json_, kJsonCap, 0};
        MonGuard g(mon_lock_);
        o.add("{\"path\":\"%s\",\"rows\":%d,\"items\":[", prod_path_, products_.count());
        for (int i = 0; i < products_.count(); ++i) {
            const pitlane::ProductRow& r = products_.at(i);
            o.add("%s{\"code\":\"", i ? "," : "");
            json_escape(o, r.code, static_cast<int>(std::strlen(r.code)));
            o.add("\",\"name\":\"");
            json_escape(o, r.name, static_cast<int>(std::strlen(r.name)));
            o.add("\",\"full\":\"");
            json_escape(o, r.full_name, static_cast<int>(std::strlen(r.full_name)));
            o.add("\",\"class\":\"%s\",\"custodian\":\"", r.klass);
            json_escape(o, r.custodian, static_cast<int>(std::strlen(r.custodian)));
            o.add("\",\"ccy\":\"%s\",\"disabled\":%u,\"note\":\"", r.ccy, static_cast<unsigned>(r.disabled));
            json_escape(o, r.note, static_cast<int>(std::strlen(r.note)));
            o.add("\"}");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_traders() noexcept {
        Out o{json_, kJsonCap, 0};
        MonGuard g(mon_lock_);
        o.add("{\"path\":\"%s\",\"rows\":%d,\"items\":[", trader_path_, traders_.count());
        for (int i = 0; i < traders_.count(); ++i) {
            const pitlane::TraderRow& r = traders_.at(i);
            o.add("%s{\"id\":\"%s\",\"name\":\"", i ? "," : "", r.id);
            json_escape(o, r.name, static_cast<int>(std::strlen(r.name)));
            o.add("\",\"group\":\"%s\",\"role\":\"%s\",\"macs\":\"", r.group, r.role);
            json_escape(o, r.macs, static_cast<int>(std::strlen(r.macs)));
            o.add("\",\"disabled\":%u,\"note\":\"", static_cast<unsigned>(r.disabled));
            json_escape(o, r.note, static_cast<int>(std::strlen(r.note)));
            o.add("\"}");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_rates() noexcept {
        Out o{json_, kJsonCap, 0};
        MonGuard g(mon_lock_);
        o.add("{\"path\":\"%s\",\"rows\":%d,\"items\":[", rate_path_, rates_.count());
        for (int i = 0; i < rates_.count(); ++i) {
            const pitlane::RateRow& r = rates_.at(i);
            o.add("%s{\"from\":\"%s\",\"to\":\"%s\",\"ppm\":%lld,\"note\":\"", i ? "," : "", r.from, r.to,
                  static_cast<long long>(r.ppm));
            json_escape(o, r.note, static_cast<int>(std::strlen(r.note)));
            o.add("\"}");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_indicators() noexcept {
        Out o{json_, kJsonCap, 0};
        MonGuard g(mon_lock_);
        o.add("{\"path\":\"%s\",\"rows\":%d,\"items\":[", ind_path_, indicators_.count());
        for (int i = 0; i < indicators_.count(); ++i) {
            const pitlane::IndicatorMeta& r = indicators_.at(i);
            o.add("%s{\"code\":\"%s\",\"label\":\"", i ? "," : "", r.code);
            json_escape(o, r.label, static_cast<int>(std::strlen(r.label)));
            o.add("\",\"unit\":\"%s\",\"higher_worse\":%u,\"note\":\"", r.unit,
                  static_cast<unsigned>(r.higher_worse));
            json_escape(o, r.note, static_cast<int>(std::strlen(r.note)));
            o.add("\"}");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_roles() noexcept {
        Out o{json_, kJsonCap, 0};
        MonGuard g(mon_lock_);
        o.add("{\"path\":\"%s\",\"rows\":%d,\"items\":[", role_path_, roles_.count());
        for (int i = 0; i < roles_.count(); ++i) {
            const pitlane::RoleRow& r = roles_.at(i);
            char perms[192]{};
            pitlane::perm_write(r.perms, perms, sizeof perms);
            o.add("%s{\"id\":\"%s\",\"label\":\"", i ? "," : "", r.id);
            json_escape(o, r.label, static_cast<int>(std::strlen(r.label)));
            o.add("\",\"perms\":%u,\"perm_names\":\"%s\"}", static_cast<unsigned>(r.perms), perms);
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_app_versions() noexcept {
        Out o{json_, kJsonCap, 0};
        MonGuard g(mon_lock_);
        o.add("{\"path\":\"%s\",\"rows\":%d,\"items\":[", appver_path_, appver_.count());
        for (int i = 0; i < appver_.count(); ++i) {
            const pitlane::AppUpdateRow& r = appver_.at(i);
            o.add("%s{\"sn\":\"%s\",\"app\":\"%s\",\"from\":\"%s\",\"to\":\"%s\",\"sub\":%d,"
                  "\"app_id\":%lld,\"ts\":%lld,\"by\":\"",
                  i ? "," : "", r.sn, r.app, r.from_version, r.to_version, r.sub_id,
                  static_cast<long long>(r.app_id), static_cast<long long>(r.stamp_us));
            json_escape(o, r.operator_name, static_cast<int>(std::strlen(r.operator_name)));
            o.add("\",\"result\":\"%s\",\"note\":\"", r.result);
            json_escape(o, r.note, static_cast<int>(std::strlen(r.note)));
            o.add("\"}");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // Edits one row of one reference table. `table` names the file, `action` is
    // `set` (the default) or `remove`. Every table returns the same envelope so the
    // page has one editor to write rather than five.
    bool post_table(const pitlane::OpsSession& sess, const pitlane::HttpReq& req,
                    pitlane::HttpResp& resp) noexcept {
        char table[16]{}, action[12]{};
        if (!trading_ops::key_str(req.body, req.body_len, "table", table, sizeof table)) return bad(resp, "table");
        (void)trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action);
        const bool drop = std::strcmp(action, "remove") == 0;
        int rc = 0;
        int rows = 0;
        {
            MonGuard g(mon_lock_);
            if (std::strcmp(table, "blacklist") == 0) {
                int64_t name = 0;
                if (!trading_ops::key_i64(req.body, req.body_len, "name", name) || name <= 0) return bad(resp, "name");
                if (drop) {
                    if (!blacklist_.remove(static_cast<uint32_t>(name))) return fail(resp, "not listed");
                } else {
                    int64_t o = 0, c = 0;
                    char note[48]{};
                    (void)trading_ops::key_i64(req.body, req.body_len, "open", o);
                    (void)trading_ops::key_i64(req.body, req.body_len, "close", c);
                    (void)trading_ops::key_str(req.body, req.body_len, "note", note, sizeof note);
                    if (o == 0 && c == 0) return fail(resp, "open or close required");
                    blacklist_.set(static_cast<uint32_t>(name), o != 0, c != 0, note);
                }
                // The guard is the enforcement point: re-apply before returning so the
                // next order is gated by the file as it now stands.
                blacklist_.apply(pre_.open_blacklist(), pre_.close_blacklist());
                rc = blacklist_.save(bl_path_);
                rows = blacklist_.count();
            } else if (std::strcmp(table, "products") == 0) {
                char code[24]{};
                if (!trading_ops::key_str(req.body, req.body_len, "code", code, sizeof code) || !code[0])
                    return bad(resp, "code");
                if (drop) {
                    if (!products_.remove(code)) return fail(resp, "not found");
                } else {
                    pitlane::ProductRow row{};
                    pitlane::tbl_set(row.code, sizeof row.code, code);
                    char tmp[64]{};
                    if (trading_ops::key_str(req.body, req.body_len, "name", tmp, sizeof tmp))
                        pitlane::tbl_set(row.name, sizeof row.name, tmp);
                    if (!row.name[0]) pitlane::tbl_set(row.name, sizeof row.name, code);
                    if (trading_ops::key_str(req.body, req.body_len, "full", tmp, sizeof tmp))
                        pitlane::tbl_set(row.full_name, sizeof row.full_name, tmp);
                    if (trading_ops::key_str(req.body, req.body_len, "klass", tmp, sizeof tmp))
                        pitlane::tbl_set(row.klass, sizeof row.klass, tmp);
                    if (trading_ops::key_str(req.body, req.body_len, "custodian", tmp, sizeof tmp))
                        pitlane::tbl_set(row.custodian, sizeof row.custodian, tmp);
                    if (trading_ops::key_str(req.body, req.body_len, "ccy", tmp, sizeof tmp))
                        pitlane::tbl_set(row.ccy, sizeof row.ccy, tmp);
                    if (trading_ops::key_str(req.body, req.body_len, "note", tmp, sizeof tmp))
                        pitlane::tbl_set(row.note, sizeof row.note, tmp);
                    int64_t dis = 0;
                    if (trading_ops::key_i64(req.body, req.body_len, "disabled", dis)) row.disabled = dis != 0 ? 1 : 0;
                    if (!products_.upsert(row)) return fail(resp, "product table full");
                }
                rc = products_.save(prod_path_);
                rows = products_.count();
            } else if (std::strcmp(table, "traders") == 0) {
                char id[24]{};
                if (!trading_ops::key_str(req.body, req.body_len, "id", id, sizeof id) || !id[0])
                    return bad(resp, "id");
                if (drop) {
                    if (!traders_.remove(id)) return fail(resp, "not found");
                } else {
                    pitlane::TraderRow row{};
                    pitlane::tbl_set(row.id, sizeof row.id, id);
                    char tmp[64]{};
                    if (trading_ops::key_str(req.body, req.body_len, "name", tmp, sizeof tmp))
                        pitlane::tbl_set(row.name, sizeof row.name, tmp);
                    if (!row.name[0]) pitlane::tbl_set(row.name, sizeof row.name, id);
                    if (trading_ops::key_str(req.body, req.body_len, "group", tmp, sizeof tmp))
                        pitlane::tbl_set(row.group, sizeof row.group, tmp);
                    if (trading_ops::key_str(req.body, req.body_len, "role", tmp, sizeof tmp))
                        pitlane::tbl_set(row.role, sizeof row.role, tmp);
                    if (trading_ops::key_str(req.body, req.body_len, "macs", tmp, sizeof tmp))
                        pitlane::tbl_set(row.macs, sizeof row.macs, tmp);
                    if (trading_ops::key_str(req.body, req.body_len, "note", tmp, sizeof tmp))
                        pitlane::tbl_set(row.note, sizeof row.note, tmp);
                    int64_t dis = 0;
                    if (trading_ops::key_i64(req.body, req.body_len, "disabled", dis)) row.disabled = dis != 0 ? 1 : 0;
                    if (!traders_.upsert(row)) return fail(resp, "trader table full");
                }
                rc = traders_.save(trader_path_);
                rows = traders_.count();
            } else if (std::strcmp(table, "rates") == 0) {
                char from[8]{}, to[8]{};
                if (!trading_ops::key_str(req.body, req.body_len, "from", from, sizeof from) ||
                    !trading_ops::key_str(req.body, req.body_len, "to", to, sizeof to))
                    return bad(resp, "from/to");
                if (drop) {
                    if (!rates_.remove(from, to)) return fail(resp, "not found");
                } else {
                    pitlane::RateRow row{};
                    pitlane::tbl_set(row.from, sizeof row.from, from);
                    pitlane::tbl_set(row.to, sizeof row.to, to);
                    int64_t ppm = 0;
                    if (!trading_ops::key_i64(req.body, req.body_len, "ppm", ppm) || ppm <= 0)
                        return bad(resp, "ppm");
                    row.ppm = ppm;
                    char note[48]{};
                    (void)trading_ops::key_str(req.body, req.body_len, "note", note, sizeof note);
                    pitlane::tbl_set(row.note, sizeof row.note, note);
                    if (!rates_.upsert(row)) return fail(resp, "rate table full");
                }
                rc = rates_.save(rate_path_);
                rows = rates_.count();
            } else if (std::strcmp(table, "indicators") == 0) {
                char code[32]{};
                if (!trading_ops::key_str(req.body, req.body_len, "code", code, sizeof code) || !code[0])
                    return bad(resp, "code");
                if (drop) {
                    if (!indicators_.remove(code)) return fail(resp, "not found");
                } else {
                    pitlane::IndicatorMeta row{};
                    pitlane::tbl_set(row.code, sizeof row.code, code);
                    char tmp[64]{};
                    if (trading_ops::key_str(req.body, req.body_len, "label", tmp, sizeof tmp))
                        pitlane::tbl_set(row.label, sizeof row.label, tmp);
                    if (!row.label[0]) pitlane::tbl_set(row.label, sizeof row.label, code);
                    if (trading_ops::key_str(req.body, req.body_len, "unit", tmp, sizeof tmp))
                        pitlane::tbl_set(row.unit, sizeof row.unit, tmp);
                    if (trading_ops::key_str(req.body, req.body_len, "note", tmp, sizeof tmp))
                        pitlane::tbl_set(row.note, sizeof row.note, tmp);
                    int64_t hw = 1;
                    if (trading_ops::key_i64(req.body, req.body_len, "higher_worse", hw))
                        row.higher_worse = hw != 0 ? 1 : 0;
                    if (!indicators_.upsert(row)) return fail(resp, "indicator table full");
                }
                rc = indicators_.save(ind_path_);
                rows = indicators_.count();
            } else if (std::strcmp(table, "roles") == 0) {
                char id[16]{};
                if (!trading_ops::key_str(req.body, req.body_len, "id", id, sizeof id) || !id[0])
                    return bad(resp, "id");
                if (drop) {
                    if (!roles_.remove(id)) return fail(resp, "not found");
                } else {
                    pitlane::RoleRow row{};
                    pitlane::tbl_set(row.id, sizeof row.id, id);
                    char tmp[64]{};
                    if (trading_ops::key_str(req.body, req.body_len, "label", tmp, sizeof tmp))
                        pitlane::tbl_set(row.label, sizeof row.label, tmp);
                    if (!row.label[0]) pitlane::tbl_set(row.label, sizeof row.label, id);
                    char perms[160]{};
                    if (trading_ops::key_str(req.body, req.body_len, "perms", perms, sizeof perms))
                        row.perms = pitlane::perm_parse(perms);
                    if (!roles_.upsert(row)) return fail(resp, "role table full");
                }
                rc = roles_.save(role_path_);
                rows = roles_.count();
            } else if (std::strcmp(table, "appversions") == 0) {
                char sn[32]{}, app[32]{};
                if (!trading_ops::key_str(req.body, req.body_len, "sn", sn, sizeof sn) ||
                    !trading_ops::key_str(req.body, req.body_len, "app", app, sizeof app))
                    return bad(resp, "sn/app");
                pitlane::AppUpdateRow row{};
                pitlane::tbl_set(row.sn, sizeof row.sn, sn);
                pitlane::tbl_set(row.app, sizeof row.app, app);
                char tmp[64]{};
                if (trading_ops::key_str(req.body, req.body_len, "from", tmp, sizeof tmp))
                    pitlane::tbl_set(row.from_version, sizeof row.from_version, tmp);
                if (trading_ops::key_str(req.body, req.body_len, "to", tmp, sizeof tmp))
                    pitlane::tbl_set(row.to_version, sizeof row.to_version, tmp);
                if (trading_ops::key_str(req.body, req.body_len, "note", tmp, sizeof tmp))
                    pitlane::tbl_set(row.note, sizeof row.note, tmp);
                int64_t v = 0;
                if (trading_ops::key_i64(req.body, req.body_len, "sub", v)) row.sub_id = static_cast<int>(v);
                if (trading_ops::key_i64(req.body, req.body_len, "app_id", v)) row.app_id = v;
                pitlane::tbl_set(row.operator_name, sizeof row.operator_name, sess.user);
                row.stamp_us = now_us();
                if (!appver_.add(row)) return fail(resp, "app log full");
                rc = appver_.save(appver_path_);
                rows = appver_.count();
            } else {
                return bad(resp, "table");
            }
        }
        if (rc < 0) return fail(resp, "cannot write table file");
        audit_op(sess, table, action[0] ? action : "set");
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"table\":\"%s\",\"rows\":%d,\"bytes\":%d}", table, rows, rc);
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    void render_bands(const char* axis, const char* bucket) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"axis\":\"%s\",\"bucket\":\"%s\",\"bands\":[", axis ? axis : "", bucket ? bucket : "");
        sync_risk_limits();
        MonGuard g(mon_lock_);
        for (int i = 0; i < pitlane::kRiskIndicatorCount; ++i) {
            const char* nm = pitlane::risk_indicator_name(i);
            int64_t w = risk_limits_[i] > 0 ? risk_limits_[i] / 5 * 4 : 0;
            int64_t c = risk_limits_[i];
            const bool from_file = mon_conf_.resolve(axis ? axis : "default", bucket ? bucket : "default", nm, w, c);
            o.add("%s{\"name\":\"%s\",\"warn\":%lld,\"critical\":%lld,\"source\":\"%s\"}", i ? "," : "", nm,
                  static_cast<long long>(w), static_cast<long long>(c), from_file ? "conf" : "compiled");
        }
        o.add("],\"limits\":%d}", mon_conf_.limit_count());
        json_len_ = o.n;
    }

    // Per-bucket indicator history, oldest first, for the trend chart. Without a
    // bucket the whole published slot table is described so a page can offer the
    // buckets this deployment actually has.
    void render_history(const char* query) noexcept {
        char axis[24]{};
        char bucket[pitlane::kIndicatorKeyLen]{};
        char name[pitlane::kIndicatorNameLen]{};
        char path[256]{};
        int64_t since = 0;
        int64_t from = 0;
        int64_t to = 0;
        int64_t limit = 96;
        (void)trading_ops::query_str(query, "axis", axis, sizeof axis);
        (void)trading_ops::query_str(query, "bucket", bucket, sizeof bucket);
        (void)trading_ops::query_str(query, "name", name, sizeof name);
        (void)trading_ops::query_str(query, "path", path, sizeof path);
        (void)trading_ops::query_i64(query, "since", since);
        (void)trading_ops::query_i64(query, "from", from);
        (void)trading_ops::query_i64(query, "to", to);
        (void)trading_ops::query_i64(query, "limit", limit);
        if (limit <= 0) limit = 1;
        if (limit > pitlane::kHistorySamples) limit = pitlane::kHistorySamples;
        const int keep = static_cast<int>(limit);
        Out o{json_, kJsonCap, 0};

        // An explicit axis and bucket asks for one series; an empty pair asks for
        // the slot index so the page can pick one.
        if (!axis[0] || !bucket[0]) {
            o.add("{\"slots\":[");
            {
                MonGuard g(mon_lock_);
                for (int i = 0; i < hist_.count(); ++i) {
                    const pitlane::HistorySlot& s = hist_.at(i);
                    o.add("%s{\"axis\":\"%s\",\"bucket\":\"%s\",\"name\":\"%s\",\"samples\":%d}",
                          i ? "," : "", pitlane::risk_axis_name(static_cast<pitlane::RiskAxis>(s.axis)), s.bucket,
                          s.name, s.n);
                }
            }
            o.add("],\"path\":\"%s\"}", mon_hist_path_);
            json_len_ = o.n;
            return;
        }
        pitlane::RiskAxis ax = pitlane::RiskAxis::Product;
        bool axis_ok = false;
        for (int i = 0; i < 6; ++i) {
            const pitlane::RiskAxis a = static_cast<pitlane::RiskAxis>(i);
            if (std::strcmp(pitlane::risk_axis_name(a), axis) == 0) {
                ax = a;
                axis_ok = true;
                break;
            }
        }
        if (!axis_ok) {
            o.add("{\"code\":1,\"msg\":\"unknown axis\",\"points\":[]}");
            json_len_ = o.n;
            return;
        }
        // A `path` asks for the file an earlier export wrote instead of the ring,
        // which is how a previous session's series is reviewed.
        pitlane::HistorySample pts[pitlane::kHistorySamples]{};
        char names_buf[pitlane::kHistorySamples][pitlane::kIndicatorNameLen]{};
        char bucket_buf[pitlane::kHistorySamples][pitlane::kIndicatorKeyLen]{};
        int n = 0;
        const bool from_file = path[0] != 0;
        {
            MonGuard g(mon_lock_);
            if (from_file) {
                n = hist_.import_csv(path, axis, bucket, from, to, pts, bucket_buf, names_buf,
                                     pitlane::kHistorySamples);
            } else if (name[0]) {
                n = hist_.samples(ax, bucket, name, since, pts, pitlane::kHistorySamples);
            }
        }
        o.add("{\"axis\":\"%s\",\"bucket\":\"%s\",\"name\":\"%s\",\"source\":\"%s\",\"points\":[", axis, bucket,
              name, from_file ? "file" : "ring");
        int written = 0;
        for (int i = n - keep; i < n; ++i) {
            if (i < 0) continue;
            o.add("%s{\"ts\":%lld,\"current\":%lld,\"warn\":%lld,\"critical\":%lld,\"level\":%u}", written ? "," : "",
                  static_cast<long long>(pts[i].stamp_us), static_cast<long long>(pts[i].current),
                  static_cast<long long>(pts[i].warn), static_cast<long long>(pts[i].critical),
                  static_cast<unsigned>(pts[i].level));
            ++written;
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // ---- session frames ---------------------------------------------------

    // Calendar rows: `holiday` shuts every venue, `halfday` closes HKEX at noon.
    // One file carries both lists, so a deploy keeps one calendar instead of one
    // file per list. A missing file simply means "weekends and the fixed HKEX
    // short days", which is what the ladder already knows.
    void load_calendar() noexcept {
        holidays_ = pitlane::ClosedDays{};
        halfdays_ = pitlane::ClosedDays{};
        cal_loaded_ = 0;
        // Config-defined venue ladders live next to calendar.conf; a missing
        // file simply leaves only the built-in profiles available.
        custom_sessions_.clear();
        sess_path_[0] = 0;
        if (conf_path_[0]) {
            trading_ops::conf_sibling(conf_path_, "sessions.conf", sess_path_, sizeof sess_path_);
            int bad = 0;
            if (custom_sessions_.load(sess_path_, &bad)) {
                std::printf("[ops] sessions %s: %d custom profile(s)%s\n", sess_path_, custom_sessions_.count(),
                            bad ? " (some lines skipped)" : "");
            }
        }
        if (!cal_path_[0]) {
            session_dirty_.store(1, std::memory_order_release);
            return;
        }
        const int h = pitlane::load_day_list(holidays_, cal_path_, "holiday");
        const int hd = pitlane::load_day_list(halfdays_, cal_path_, "halfday");
        // Same file, one `intraday = 1,2,3` row: names that may be bought and
        // sold in one session on a market that otherwise settles T+1.
        intraday_.clear();
        trading_ops::load_name_set(cal_path_, "intraday", intraday_);
        cal_loaded_ = (h >= 0 || hd >= 0) ? 1 : 0;
        if (cal_loaded_) {
            std::printf("[ops] calendar %s: %d holiday(s), %d half-day(s)\n", cal_path_, holidays_.size(),
                        halfdays_.size());
        }
        session_dirty_.store(1, std::memory_order_release);
    }

    // Rebuilds the published frames for today. Trading thread only: the HTTP
    // threads read the published rows, so a rebuild must not run beside them.
    void publish_sessions(int32_t ymd) noexcept {
        pitlane::SessionCal cal{};
        cal.closed = &holidays_;
        cal.halfday = &halfdays_;
        session_rows_ = pitlane::session_book_build(
            frames_, instr_.count(), [this](int i) { return spec_profile(i); }, cal, ymd);
        rebuild_session_ids();
        session_day_.store(ymd, std::memory_order_release);
        session_dirty_.store(0, std::memory_order_release);
    }

    // Caches the frame id of every configured instrument so the HTTP thread
    // never derives one per request. Rebuilt with the frames.
    void rebuild_session_ids() noexcept {
        session_ids_.clear();
        for (int i = 0; i < instr_.count() && session_ids_.n < kSessionIdCap; ++i) {
            const pitlane::InstrSpec& s = instr_.spec(i);
            const pitlane::SessionProfileSpec p = spec_profile(i);
            if (p.kind == pitlane::SessionProfile::Unknown) continue;
            SessionId& row = session_ids_.row[session_ids_.n++];
            row.name = s.name;
            (void)pitlane::session_profile_id(p, row.id, sizeof row.id);
        }
    }

    // Ladder for one configured instrument: the one the config pinned, else the
    // one its class and counter code imply.
    pitlane::SessionProfileSpec spec_profile(int i) const noexcept {
        const pitlane::InstrSpec& s = instr_.spec(i);
        if (s.session_set && s.session[0]) {
            if (const pitlane::SessionProfileSpec* custom = custom_sessions_.find(s.session)) return *custom;
            pitlane::SessionProfileSpec parsed{};
            if (pitlane::session_profile_parse(s.session, parsed)) return parsed;
        }
        return pitlane::session_profile_for(pitlane::instr_class_name(s.klass), code_of(s.name));
    }

    // Frame id for one instrument. Read-only, so the HTTP thread can call it:
    // a cached row wins, and a seat picked from the counter catalog is derived
    // into the caller's buffer. Returns "" when the class has no ladder.
    const char* session_id_for(uint32_t name, char* buf, int cap) const noexcept {
        for (int i = 0; i < session_ids_.count(); ++i) {
            if (session_ids_.row[i].name == name) return session_ids_.row[i].id;
        }
        static const char kEmpty[] = "";
        if (!buf || cap <= 0) return kEmpty;
        buf[0] = 0;
        pitlane::SessionProfileSpec p{};
        const int idx = instr_.find(name);
        if (idx >= 0) {
            p = spec_profile(idx);
        } else {
            const pitlane::CatalogEntry* ce = catalog_find(code_of(name));
            const char* klass = ce ? pitlane::catalog_class_name(ce->klass) : "other";
            p = pitlane::session_profile_for(klass, code_of(name));
        }
        if (p.kind == pitlane::SessionProfile::Unknown) return kEmpty;
        (void)pitlane::session_profile_id(p, buf, cap);
        return buf;
    }

    // Gate for one new order. The frames are published by the trading thread;
    // if they are stale or missing for this date, the gate stays open so a
    // clock jump cannot wedge a trading desk.
    pitlane::SessionVerdict gate_entry(uint32_t name, uint8_t px_mode, int64_t sim_us) const noexcept {
        pitlane::SessionVerdict v{};
        if (!pol_.session_gate) return v;
        int32_t ymd = 0;
        int32_t sec = 0;
        // A replay feeds simulated stamps; a live console stamps its own wall
        // clock, because the event time of the last tick is not "now".
        const int64_t stamp = paper_ && sim_us > 0 ? sim_us : SimOpsImpl::now_us();
        if (!pitlane::session_clock(stamp, ymd, sec)) return v;
        if (ymd != session_day_.load(std::memory_order_acquire)) return v;
        char id[24]{};
        return pitlane::session_check_entry(frames_, session_id_for(name, id, sizeof id), sec, px_mode, pol_);
    }

    // Venue phase handed to the manual book on the trading thread. Returning
    // PhaseKind + 1 lets ManualBook turn an order placed in a call auction (or
    // the after-hours tail) into the priced day-limit order the venue accepts;
    // zero means no gate, no ladder, or frames not yet published for this date.
    static uint8_t phase_cb(void* user, uint32_t name, int64_t now_us) noexcept {
        return static_cast<SimOpsImpl*>(user)->order_phase(name, now_us);
    }

    uint8_t order_phase(uint32_t name, int64_t now_us) const noexcept {
        if (!pol_.session_gate || name == 0) return 0;
        // One localtime per second; the callback runs on the trading thread for
        // every manual/algo child, so a wall-clock conversion per order would
        // add avoidable work to the dispatch loop.
        const int64_t whole_sec = now_us / 1000000;
        if (whole_sec != phase_clock_sec_) {
            phase_clock_sec_ = whole_sec;
            if (!pitlane::session_clock(now_us, phase_ymd_, phase_sec_)) {
                phase_ymd_ = 0;
                phase_sec_ = 0;
            }
        }
        if (phase_ymd_ == 0 || phase_ymd_ != session_day_.load(std::memory_order_acquire)) return 0;
        char id[24]{};
        const char* sid = session_id_for(name, id, sizeof id);
        if (!sid || !sid[0]) return 0;
        pitlane::SessionPhaseView p{};
        if (!frames_.phase(sid, phase_sec_, p)) return 0;
        return static_cast<uint8_t>(p.kind) + 1;
    }

    // Phase of one instrument right now. Read-only, so any thread may call it.
    bool instrument_phase(uint32_t name, pitlane::SessionPhaseView& out) const noexcept {
        int32_t ymd = 0;
        int32_t sec = 0;
        const int64_t stamp = paper_ ? now_us() : SimOpsImpl::now_us();
        if (!pitlane::session_clock(stamp, ymd, sec)) return false;
        if (ymd != session_day_.load(std::memory_order_acquire)) return false;
        char id[24]{};
        return frames_.phase(session_id_for(name, id, sizeof id), sec, out);
    }

    // 当前一次运行的延迟画像。行情端与交易端分开命名，避免同名混淆。
    void collect_perf(pitlane::PerfBaseline& out) const noexcept {
        out.clear();
        if (md_hops_) {
            for (int i = 0; i < pitlane::kHopStages; ++i) {
                pitlane::HopStageReport r{};
                if (!md_hops_->report(static_cast<uint8_t>(i), r) || r.n == 0) continue;
                char name[pitlane::kPerfName];
                std::snprintf(name, sizeof name, "md.%s", pitlane::hop_name(static_cast<uint8_t>(i)));
                pitlane::LatReport lr{};
                lr.n = r.n;
                lr.min = r.min_ns;
                lr.p50 = r.p50_ns;
                lr.p99 = r.p99_ns;
                lr.max = r.max_ns;
                (void)out.put(name, lr);
            }
            pitlane::HopStageReport total{};
            if (md_hops_->report_total(total) && total.n > 0) {
                pitlane::LatReport lr{};
                lr.n = total.n;
                lr.min = total.min_ns;
                lr.p50 = total.p50_ns;
                lr.p99 = total.p99_ns;
                lr.max = total.max_ns;
                (void)out.put("md.total", lr);
            }
        }
        for (int i = 0; i < pitlane::kHopStages; ++i) {
            pitlane::HopStageReport r{};
            if (!hops_.report(static_cast<uint8_t>(i), r) || r.n == 0) continue;
            char name[pitlane::kPerfName];
            std::snprintf(name, sizeof name, "ops.%s", pitlane::hop_name(static_cast<uint8_t>(i)));
            pitlane::LatReport lr{};
            lr.n = r.n;
            lr.min = r.min_ns;
            lr.p50 = r.p50_ns;
            lr.p99 = r.p99_ns;
            lr.max = r.max_ns;
            (void)out.put(name, lr);
        }
    }

    static void hop_json(Out& o, const char* group, const pitlane::HopLedger& led) noexcept {
        o.add("\"%s\":{\"stages\":[", group);
        bool first = true;
        for (int i = 0; i < pitlane::kHopStages; ++i) {
            pitlane::HopStageReport r{};
            if (!led.report(static_cast<uint8_t>(i), r) || r.n == 0) continue;
            if (!first) o.add(",");
            first = false;
            o.add("{\"stage\":\"%s\",\"n\":%llu,\"min_ns\":%llu,\"p50_ns\":%llu,\"p99_ns\":%llu,"
                  "\"max_ns\":%llu,\"over\":%llu}",
                  pitlane::hop_name(static_cast<uint8_t>(i)), static_cast<unsigned long long>(r.n),
                  static_cast<unsigned long long>(r.min_ns), static_cast<unsigned long long>(r.p50_ns),
                  static_cast<unsigned long long>(r.p99_ns), static_cast<unsigned long long>(r.max_ns),
                  static_cast<unsigned long long>(r.over));
        }
        o.add("]");
        pitlane::HopStageReport t{};
        if (led.report_total(t) && t.n > 0) {
            o.add(",\"total\":{\"n\":%llu,\"min_ns\":%llu,\"p50_ns\":%llu,\"p99_ns\":%llu,\"max_ns\":%llu,"
                  "\"over\":%llu}",
                  static_cast<unsigned long long>(t.n), static_cast<unsigned long long>(t.min_ns),
                  static_cast<unsigned long long>(t.p50_ns), static_cast<unsigned long long>(t.p99_ns),
                  static_cast<unsigned long long>(t.max_ns), static_cast<unsigned long long>(t.over));
        } else {
            o.add(",\"total\":null");
        }
        o.add("}");
    }

    static void json_escape(Out& o, const char* s, int n) noexcept {
        for (int i = 0; i < n; ++i) {
            const char c = s[i];
            if (c == '"' || c == '\\') o.add("\\%c", c);
            else if (c == '\n') o.add("\\n");
            else if (c == '\r') o.add("\\r");
            else if (c == '\t') o.add("\\t");
            else if (static_cast<unsigned char>(c) >= 0x20) o.add("%c", c);
        }
    }

    void render_status(const pitlane::StatusSnapshot& s, uint8_t env) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"seq\":%llu,\"stamp_us\":%lld,\"state\":%u,\"md_up\":%u,\"td_up\":%u,\"strategy_on\":%u",
              static_cast<unsigned long long>(s.seq), static_cast<long long>(s.stamp_us),
              static_cast<unsigned>(s.state), static_cast<unsigned>(s.md_up), static_cast<unsigned>(s.td_up),
              static_cast<unsigned>(s.strategy_on));
        o.add(",\"halted\":%u,\"version\":%u,\"last_tick_us\":%lld,\"uptime_us\":%lld",
              static_cast<unsigned>(s.halted), static_cast<unsigned>(s.config_version),
              static_cast<long long>(s.last_tick_us), static_cast<long long>(s.uptime_us));
        o.add(",\"counters\":{\"quotes\":%lld,\"signals\":%lld,\"parents\":%lld,\"children\":%lld,\"fills\":%lld,"
              "\"rejects\":%lld,\"cancels\":%lld,\"orders_1s\":%lld,\"reject_ppm\":%lld,\"risk_bypassed\":%lld,"
              "\"ack_timeouts\":%lld,\"life_timeouts\":%lld,\"pull_timeouts\":%lld}",
              static_cast<long long>(s.quotes), static_cast<long long>(s.signals), static_cast<long long>(s.parents),
              static_cast<long long>(s.child_orders), static_cast<long long>(s.fills),
              static_cast<long long>(s.rejects), static_cast<long long>(s.cancels),
              static_cast<long long>(s.order_rate_1s), static_cast<long long>(s.reject_rate_ppm),
              static_cast<long long>(s.risk_bypassed),
              static_cast<long long>(s.ack_timeouts), static_cast<long long>(s.life_timeouts),
              static_cast<long long>(s.pull_timeouts));
        o.add(",\"risk\":{\"net_qty\":%lld,\"realized\":%lld,\"unrealized\":%lld,\"equity\":%lld,\"peak\":%lld,"
              "\"drawdown\":%lld,\"turnover\":%lld,\"fees\":%lld}",
              static_cast<long long>(s.net_qty), static_cast<long long>(s.realized),
              static_cast<long long>(s.unrealized), static_cast<long long>(s.equity),
              static_cast<long long>(s.peak_equity), static_cast<long long>(s.drawdown),
              static_cast<long long>(s.turnover), static_cast<long long>(s.fees));
        o.add(",\"host\":{\"cpu_ppm\":%d,\"mem_ppm\":%d,\"load_ppm\":%d,\"threads\":%d}",
              static_cast<int>(s.cpu_ppm), static_cast<int>(s.mem_ppm), static_cast<int>(s.load_1m_ppm),
              static_cast<int>(s.threads));
        o.add(",\"pos\":[");
        bool first_pos = true;
        for (int i = 0; i < s.pos_n; ++i) {
            if (!acct_env_ok(s.pos[i].acct, env)) continue;
            if (!first_pos) o.add(",");
            first_pos = false;
            o.add("{\"acct\":%u,\"name\":%u,\"today\":%lld,\"yday\":%lld,\"avg_px\":%lld,\"realized\":%lld,"
                  "\"unrealized\":%lld,\"sellable\":%lld}",
                  static_cast<unsigned>(s.pos[i].acct), static_cast<unsigned>(s.pos[i].name),
                  static_cast<long long>(s.pos[i].today), static_cast<long long>(s.pos[i].yday),
                  static_cast<long long>(s.pos[i].avg_px), static_cast<long long>(s.pos[i].realized),
                  static_cast<long long>(s.pos[i].unrealized), static_cast<long long>(s.pos[i].sellable));
        }
        o.add("],\"orders\":[");
        pitlane::FlowOrderRow rows[32]{};
        const int nr = flow_ ? flow_->recent_orders(rows, 32) : 0;
        bool first_order = true;
        for (int i = 0; i < nr; ++i) {
            if (!acct_env_ok(rows[i].acct, env)) continue;
            if (!first_order) o.add(",");
            first_order = false;
            o.add("{\"tag\":%llu,\"name\":%u,\"acct\":%u,\"side\":%u,\"phase\":%u,\"src\":%u,\"qty\":%lld,"
                  "\"filled\":%lld,\"px\":%lld,\"ts\":%lld}",
                  static_cast<unsigned long long>(rows[i].tag), static_cast<unsigned>(rows[i].name),
                  static_cast<unsigned>(rows[i].acct), static_cast<unsigned>(rows[i].side),
                  static_cast<unsigned>(rows[i].phase), static_cast<unsigned>(rows[i].src),
                  static_cast<long long>(rows[i].qty), static_cast<long long>(rows[i].filled),
                  static_cast<long long>(rows[i].px), static_cast<long long>(rows[i].updated_us));
        }
        o.add("]");
        add_rms(o);
        o.add(",\"note\":\"");
        for (const char* p = s.note; *p; ++p) {
            if (*p == '"' || *p == '\\') o.add("\\%c", *p);
            else if (static_cast<unsigned char>(*p) >= 0x20) o.add("%c", *p);
        }
        o.add("\"}");
        json_len_ = o.n;
    }

    void render_events(int64_t since) noexcept {
        pitlane::OpsAuditRec recs[32]{};
        const int n = ch_.recent_audit(recs, 32);
        Out o{json_, kJsonCap, 0};
        o.add("{\"events\":[");
        bool first = true;
        for (int i = 0; i < n; ++i) {
            if (since >= 0 && static_cast<uint64_t>(since) >= recs[i].seq) continue;
            if (!first) o.add(",");
            first = false;
            // The audit row carries the reply text; the who table carries the
            // operator and the request digest. Joining them gives the operator
            // log the desk expects: who, what, when, result.
            const WhoRow* w = who_of(recs[i].seq);
            const char* user = w ? w->user : recs[i].user;
            const char* req = w ? w->req : recs[i].req;
            const char* resp = recs[i].rsp[0] ? recs[i].rsp : pitlane::ops_code_name(recs[i].code);
            if (recs[i].kind == 0xff || recs[i].kind == 0xfe) {
                o.add("{\"seq\":%llu,\"kind\":\"risk\",\"code\":%d,\"msg\":\"risk\",\"ts\":%lld,"
                      "\"user\":\"\",\"req\":\"risk\",\"rsp\":\"%s\"}",
                      static_cast<unsigned long long>(recs[i].seq), static_cast<int>(recs[i].code),
                      static_cast<long long>(recs[i].stamp_us), pitlane::ops_code_name(recs[i].code));
            } else if (recs[i].kind == 0xfd) {
                // A configuration edit: who changed which file and what they asked
                // for. Same row shape as a command so the operator log is one table.
                o.add("{\"seq\":%llu,\"kind\":\"config\",\"code\":%d,\"msg\":\"%s\",\"ts\":%lld,\"user\":\"",
                      static_cast<unsigned long long>(recs[i].seq), static_cast<int>(recs[i].code),
                      pitlane::ops_code_name(recs[i].code), static_cast<long long>(recs[i].stamp_us));
                json_escape(o, recs[i].user, static_cast<int>(std::strlen(recs[i].user)));
                o.add("\",\"req\":\"");
                json_escape(o, recs[i].req, static_cast<int>(std::strlen(recs[i].req)));
                o.add("\",\"rsp\":\"");
                json_escape(o, recs[i].rsp, static_cast<int>(std::strlen(recs[i].rsp)));
                o.add("\"}");
            } else {
                o.add("{\"seq\":%llu,\"kind\":\"%s\",\"code\":%d,\"msg\":\"%s\",\"ts\":%lld,"
                      "\"user\":\"",
                      static_cast<unsigned long long>(recs[i].seq), pitlane::ops_kind_name(recs[i].kind),
                      static_cast<int>(recs[i].code), pitlane::ops_code_name(recs[i].code),
                      static_cast<long long>(recs[i].stamp_us));
                json_escape(o, user, static_cast<int>(std::strlen(user)));
                o.add("\",\"req\":\"");
                json_escape(o, req, static_cast<int>(std::strlen(req)));
                o.add("\",\"rsp\":\"");
                json_escape(o, resp, static_cast<int>(std::strlen(resp)));
                o.add("\"}");
            }
        }
        o.add("],\"cursor\":%lld}", static_cast<long long>(ch_.audit_claimed()));
        json_len_ = o.n;
    }

    void render_result(const pitlane::OpsResult& r, bool pending) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":%d,\"msg\":\"%s\",\"seq\":%llu,\"id\":%llu,\"pending\":%u}", static_cast<int>(r.code), r.msg,
              static_cast<unsigned long long>(r.seq), static_cast<unsigned long long>(r.id), pending ? 1u : 0u);
        json_len_ = o.n;
    }

    void render_me(const pitlane::OpsSession& s) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"user\":\"%s\",\"role\":\"%s\",\"perms\":%u,\"mode\":\"%s\"}", s.user,
              pitlane::ops_role_name(s.role), static_cast<unsigned>(s.perms), pitlane::acc_env_name(s.mode));
        json_len_ = o.n;
    }

    void render_symbols() noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"symbols\":[");
        bool first = true;
        for (int i = 0; i < series_.count(); ++i) {
            const uint32_t nm = series_.name_at(i);
            const char* code = code_of(nm);
            if (!code || !code[0]) continue;  // released seat: keep stale ring out of the board
            if (!first) o.add(",");
            first = false;
            o.add("{\"name\":%u,\"code\":\"%s\",\"ticks\":%d}", static_cast<unsigned>(nm), code,
                  series_.ring_at(i).size());
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_series(uint32_t name, int64_t tf_us, int limit) noexcept {
        if (tf_us <= 0) tf_us = 1000000;
        if (limit <= 0) limit = 1;
        if (limit > 300) limit = 300;
        pitlane::SeriesBar bars[300]{};
        pitlane::SeriesRing<2048>* ring = series_.find(name);
        const int n = ring ? ring->bars(tf_us, limit, bars) : 0;
        Out o{json_, kJsonCap, 0};
        o.add("{\"name\":%u,\"tf_us\":%lld,\"bars\":[", static_cast<unsigned>(name), static_cast<long long>(tf_us));
        for (int i = 0; i < n; ++i) {
            if (i) o.add(",");
            o.add("{\"t\":%lld,\"o\":%lld,\"h\":%lld,\"l\":%lld,\"c\":%lld,\"v\":%lld}",
                  static_cast<long long>(bars[i].ts_us), static_cast<long long>(bars[i].open),
                  static_cast<long long>(bars[i].high), static_cast<long long>(bars[i].low),
                  static_cast<long long>(bars[i].close), static_cast<long long>(bars[i].ticks));
        }
        o.add("]");
        if (ring && ring->size() > 0) {
            const pitlane::SeriesTick t = ring->at(ring->size() - 1);
            o.add(",\"last\":{\"ts\":%lld,\"bid\":%lld,\"ask\":%lld,\"px\":%lld}",
                  static_cast<long long>(t.ts_us), static_cast<long long>(t.bid), static_cast<long long>(t.ask),
                  static_cast<long long>(t.last));
        }
        o.add("}");
        json_len_ = o.n;
    }

    void render_ticks(uint32_t name, int limit) noexcept {
        if (limit <= 0) limit = 1;
        if (limit > 300) limit = 300;
        pitlane::SeriesTick buf[300]{};
        pitlane::SeriesRing<2048>* ring = series_.find(name);
        int n = 0;
        if (ring) {
            const int total = ring->size();
            const int from = total > limit ? total - limit : 0;
            for (int i = from; i < total; ++i) buf[n++] = ring->at(i);
        }
        render_tick_array(name, buf, n);
    }

    void render_history(uint32_t name, int64_t since, int64_t until, int limit) noexcept {
        if (limit <= 0) limit = 1;
        if (limit > 300) limit = 300;
        if (until <= 0) until = INT64_MAX;
        pitlane::SeriesTick buf[300]{};
        int n = 0;
        if (tape_path_[0]) {
            n = pitlane::series_read_tape(tape_path_, name, since, until, limit, buf);
        } else if (pitlane::SeriesRing<2048>* ring = series_.find(name)) {
            const int total = ring->size();
            const int from = total > limit ? total - limit : 0;
            for (int i = from; i < total && n < limit; ++i) buf[n++] = ring->at(i);
        }
        render_tick_array(name, buf, n);
    }

    void render_tick_array(uint32_t name, const pitlane::SeriesTick* buf, int n) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"name\":%u,\"ticks\":[", static_cast<unsigned>(name));
        for (int i = 0; i < n; ++i) {
            if (i) o.add(",");
            o.add("{\"t\":%lld,\"bid\":%lld,\"ask\":%lld,\"px\":%lld,\"bq\":%lld,\"aq\":%lld}",
                  static_cast<long long>(buf[i].ts_us), static_cast<long long>(buf[i].bid),
                  static_cast<long long>(buf[i].ask), static_cast<long long>(buf[i].last),
                  static_cast<long long>(buf[i].bid_qty), static_cast<long long>(buf[i].ask_qty));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_gateways(uint8_t env) noexcept {
        Out o{json_, kJsonCap, 0};
        MonGuard g(mon_lock_);
        o.add("{\"gateways\":[");
        bool first = true;
        for (int i = 0; i < gw_.count(); ++i) {
            const pitlane::GwSpec& s = gw_.spec(i);
            if (s.env_bit != env) continue;
            const pitlane::GwStatus& raw = gw_.status(i);
            pitlane::GwStatus st = raw;
            pitlane::GwStatus ov{};
            if (overlay_status(i, ov)) st = ov;
            if (!first) o.add(",");
            first = false;
            o.add("{\"id\":\"%s\",\"kind\":\"%s\",\"adapter\":\"%s\",\"acct\":\"%s\",\"env\":\"%s\","
                  "\"conf\":\"%s\",\"state\":\"%s\",\"note\":\"%s\",\"auto\":%u,\"available\":%u,\"since\":%lld}",
                  s.id, pitlane::gw_kind_name(s.kind), s.adapter, s.acct, s.env, s.conf, pitlane::gw_state_name(st.state),
                  st.note, s.auto_start ? 1u : 0u, s.available ? 1u : 0u, static_cast<long long>(st.since_us));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // Latest top-of-book copied out of the quote rings. `only` asks for one
    // instrument so the ticket can query a name instead of dumping every seat.
    // A name of 0 still lists every configured product for callers that want
    // the full board in one read.
    void render_quotes(uint32_t only) noexcept {
        MonGuard g(mon_lock_);
        Out o{json_, kJsonCap, 0};
        o.add("{\"quotes\":[");
        bool first = true;
        auto emit = [&](uint32_t name, const char* klass, const char* ccy) noexcept {
            if (!first) o.add(",");
            first = false;
            append_quote(o, name, klass, ccy);
        };
        if (only > 0) {
            const pitlane::InstrSpec* s = instr_.by_name(only);
            if (s) {
                emit(s->name, pitlane::instr_class_name(s->klass), s->ccy);
            } else {
                const char* code = code_of(only);
                const pitlane::CatalogEntry* ce = catalog_find(code);
                emit(only, ce ? pitlane::catalog_class_name(ce->klass) : "other",
                     catalog_ccy(ce, code));
            }
        } else {
            for (int i = 0; i < instr_.count(); ++i) {
                const pitlane::InstrSpec& s = instr_.spec(i);
                emit(s.name, pitlane::instr_class_name(s.klass), s.ccy);
            }
            // A name selected from the counter catalog is not in instruments.conf;
            // still publish its top-of-book so the ticket and depth agree.
            const uint32_t focus = focus_name_.load(std::memory_order_acquire);
            if (focus != 0 && !instr_.by_name(focus)) {
                const char* code = code_of(focus);
                const pitlane::CatalogEntry* ce = catalog_find(code);
                emit(focus, ce ? pitlane::catalog_class_name(ce->klass) : "other",
                     catalog_ccy(ce, code));
            }
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // Session ladders and the current phase of one instrument. One read builds
    // every row, so the console header, the ticket banner, and the product
    // lookup always agree about which phase the market is in.
    // The operator indicator board: every signal with its current value and
    // bands, plus the risk table folded over each axis. One read gives the
    // console both the header level and the drill-down rows.
    void render_monitor() noexcept {
        Out o{json_, kJsonCap, 0};
        // `stamp_us` is when the board was last rebuilt, so a row's age is the age of
        // the whole reading. A per-row timestamp would suggest each indicator was
        // sampled separately, which it is not.
        o.add("{\"level\":%u,\"rows\":%u,\"tripped\":%u,\"gen\":%u,\"stamp_us\":%lld,"
              "\"indicators\":[",
              static_cast<unsigned>(monitor_.worst_level()), static_cast<unsigned>(monitor_.count()),
              static_cast<unsigned>(monitor_.tripped()), static_cast<unsigned>(monitor_.generation()),
              static_cast<long long>(last_monitor_us_));
        pitlane::IndicatorRow r{};
        bool first = true;
        for (int i = 0; i < monitor_.count(); ++i) {
            if (!monitor_.at(i, r)) continue;
            if (!first) o.add(",");
            first = false;
            o.add("{\"name\":\"%s\",\"key\":\"%s\",\"group\":\"%s\",\"axis\":\"%s\","
                  "\"mode\":\"%s\",\"current\":%lld,\"warn\":%lld,\"critical\":%lld,\"level\":%u}",
                  r.name, r.key, pitlane::indicator_group_name(r.group), pitlane::risk_axis_name(r.axis),
                  r.mode == pitlane::IndicatorMode::Above ? "above" : "below", static_cast<long long>(r.current),
                  static_cast<long long>(r.warn), static_cast<long long>(r.critical), static_cast<unsigned>(r.level));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // Risk trend: the headline totals per beat, oldest first. `since` trims the
    // window so a page reload asks only for what it has not seen.
    void render_risk_history(int64_t since) noexcept {
        pitlane::RiskPoint pts[512]{};
        const int n = risk_hist_.since(since, pts, 512);
        Out o{json_, kJsonCap, 0};
        o.add("{\"points\":[");
        for (int i = 0; i < n; ++i) {
            const pitlane::RiskPoint& p = pts[i];
            o.add("%s{\"ts\":%lld,\"place\":%lld,\"cancel\":%lld,\"place_amt\":%lld,\"cancel_amt\":%lld,"
                  "\"count_ppm\":%d,\"amount_ppm\":%d,\"tripped\":%u,\"worst\":%u}",
                  i ? "," : "", static_cast<long long>(p.stamp_us), static_cast<long long>(p.place_cnt),
                  static_cast<long long>(p.cancel_cnt), static_cast<long long>(p.place_amount),
                  static_cast<long long>(p.cancel_amount), p.count_ratio_ppm, p.amount_ratio_ppm,
                  static_cast<unsigned>(p.tripped), static_cast<unsigned>(p.worst));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_sessions(uint32_t want) noexcept {
        int32_t ymd = 0;
        int32_t sec = 0;
        const int64_t stamp = paper_ ? now_us() : SimOpsImpl::now_us();
        if (!pitlane::session_clock(stamp, ymd, sec)) sec = 0;
        // `fresh` is 0 until the trading thread publishes this date's frames;
        // the console then shows "unknown" instead of a stale phase.
        const uint8_t fresh = ymd == session_day_.load(std::memory_order_acquire) &&
                              !session_dirty_.load(std::memory_order_acquire);
        Out o{json_, kJsonCap, 0};
        o.add("{\"ymd\":%d,\"sec\":%d,\"gate\":%u,\"auction_price\":%u,\"calendar\":%u,\"fresh\":%u,\"rows\":[",
              ymd, sec, static_cast<unsigned>(pol_.session_gate), static_cast<unsigned>(pol_.session_auction_price),
              static_cast<unsigned>(cal_loaded_), static_cast<unsigned>(fresh ? 1 : 0));
        pitlane::SessionRowView row{};
        bool first_row = true;
        for (int i = 0; i < frames_.count(); ++i) {
            if (!frames_.at(i, row)) continue;
            if (!first_row) o.add(",");
            first_row = false;
            o.add("{\"id\":\"%s\",\"profile\":%u,\"session\":%u,\"half\":%u,\"spans\":[",
                  row.id, static_cast<unsigned>(row.spec.kind), static_cast<unsigned>(row.today.session),
                  static_cast<unsigned>(row.today.half));
            for (int k = 0; k < row.today.n; ++k) {
                const pitlane::PhaseSpan& s = row.today.span[k];
                o.add("%s{\"b\":%d,\"e\":%d,\"kind\":\"%s\",\"order\":%u,\"cancel\":%u}", k ? "," : "", s.begin_sec,
                      s.end_sec, pitlane::phase_kind_name(s.kind), static_cast<unsigned>(s.order),
                      static_cast<unsigned>(s.cancel));
            }
            // The previous day's spans let the client resolve the after-midnight
            // tail of a night session without asking the server again.
            o.add("],\"prev_spans\":[");
            bool first_prev = true;
            for (int k = 0; k < row.prev.n; ++k) {
                const pitlane::PhaseSpan& s = row.prev.span[k];
                if (s.begin_sec < s.end_sec) continue;
                if (!first_prev) o.add(",");
                first_prev = false;
                o.add("{\"b\":%d,\"e\":%d,\"kind\":\"%s\",\"order\":%u,\"cancel\":%u}", s.begin_sec, s.end_sec,
                      pitlane::phase_kind_name(s.kind), static_cast<unsigned>(s.order),
                      static_cast<unsigned>(s.cancel));
            }
            o.add("]}");
        }
        o.add("]");
        if (want != 0) {
            pitlane::SessionPhaseView p{};
            char idbuf[24]{};
            const char* id = session_id_for(want, idbuf, sizeof idbuf);
            if (id[0] && frames_.phase(id, sec, p)) {
                o.add(",\"phase\":{\"name\":%u,\"session\":\"%s\",\"kind\":\"%s\",\"order\":%u,\"cancel\":%u,"
                      "\"known\":%u,\"modelled\":%u,\"next_begin_sec\":%d,\"span_end_sec\":%d}",
                      static_cast<unsigned>(want), p.id, pitlane::phase_kind_name(p.kind),
                      static_cast<unsigned>(p.order), static_cast<unsigned>(p.cancel),
                      static_cast<unsigned>(p.known), static_cast<unsigned>(p.modelled), p.next_begin_sec,
                      p.span_end_sec);
            } else {
                o.add(",\"phase\":null");
            }
        }
        o.add("}");
        json_len_ = o.n;
    }

    void append_quote(Out& o, uint32_t name, const char* klass, const char* ccy) noexcept {
        const char* code = code_of(name);
        const pitlane::CatalogEntry* ce = catalog_find(code);
        const char* label = (ce && ce->name[0]) ? ce->name : "";
        o.add("{\"name\":%u,\"code\":\"%s\",\"label\":\"", static_cast<unsigned>(name), code ? code : "");
        json_escape(o, label, static_cast<int>(std::strlen(label)));
        o.add("\",\"class\":\"%s\",\"ccy\":\"%s\"", klass, ccy);
        const int64_t prev = prev_close_of(name);
        // A released subscription keeps its history ring, but it must not show
        // as a live quote for a configured reference row that shares the name.
        const pitlane::SeriesRing<2048>* ring = (code && code[0]) ? series_.find(name) : nullptr;
        const int n = ring ? ring->size() : 0;
        if (n <= 0) {
            o.add(",\"has\":0,\"ts\":0,\"bid\":0,\"ask\":0,\"last\":0,\"bid_qty\":0,\"ask_qty\":0,"
                  "\"open\":0,\"high\":0,\"low\":0,\"ticks\":0,\"change_ppm\":0,\"prev_close\":%lld,"
                  "\"lag_us\":0}",
                  static_cast<long long>(prev));
            return;
        }
        int64_t open = 0, high = 0, low = 0;
        for (int k = 0; k < n; ++k) {
            const int64_t px = ring->at(k).last;
            if (k == 0 || px > high) high = px;
            if (k == 0 || px < low) low = px;
            if (k == 0) open = px;
        }
        const pitlane::SeriesTick t = ring->at(n - 1);
        const int64_t base = prev > 0 ? prev : open;
        const int64_t chg = base > 0 ? (t.last - base) * 1000000 / base : 0;
        const int64_t now = now_us();
        const int64_t lag = (now > t.ts_us && t.ts_us > 0) ? now - t.ts_us : 0;
        o.add(",\"has\":1,\"ts\":%lld,\"bid\":%lld,\"ask\":%lld,\"last\":%lld,\"bid_qty\":%lld,"
              "\"ask_qty\":%lld,\"open\":%lld,\"high\":%lld,\"low\":%lld,\"ticks\":%d,\"change_ppm\":%lld,"
              "\"prev_close\":%lld,\"lag_us\":%lld}",
              static_cast<long long>(t.ts_us), static_cast<long long>(t.bid), static_cast<long long>(t.ask),
              static_cast<long long>(t.last), static_cast<long long>(t.bid_qty),
              static_cast<long long>(t.ask_qty), static_cast<long long>(open), static_cast<long long>(high),
              static_cast<long long>(low), n, static_cast<long long>(chg), static_cast<long long>(prev),
              static_cast<long long>(lag));
    }

    const pitlane::CatalogEntry* catalog_find(const char* code) const noexcept {
        if (!catalog_ || !code || !code[0] || !catalog_->ready()) return nullptr;
        int idx[8];
        const int n = pitlane::catalog_search(*catalog_, code, idx, 8);
        for (int i = 0; i < n; ++i) {
            const pitlane::CatalogEntry& e = catalog_->at(static_cast<uint32_t>(idx[i]));
            if (std::strcmp(e.code, code) == 0) return &e;
        }
        return nullptr;
    }

    static const char* catalog_ccy(const pitlane::CatalogEntry* e, const char* code) noexcept {
        if (e) {
            if (std::strncmp(e->exchange, "HK", 2) == 0) return "HKD";
            if (std::strncmp(e->exchange, "NYSE", 4) == 0 || std::strncmp(e->exchange, "NASDAQ", 6) == 0)
                return "USD";
            return "CNY";
        }
        // Fall back to the exchange-code shape the counter uses.
        if (code && code[0]) {
            const std::size_t len = std::strlen(code);
            if (len >= 5 && (std::strstr(code, ".HK") || std::strstr(code, ".hk"))) return "HKD";
            if (len >= 5 && (std::strstr(code, ".US") || std::strstr(code, ".us"))) return "USD";
        }
        return "CNY";
    }

    // Cross-market panel. Pairs are rebuilt from the config and the latest
    // quote ring on every read, so a late quote or an ex-dividend adjustment is
    // reflected without a trading-thread hook.
    void render_ah() noexcept {
        pitlane::AhBook book;
        book.clear();
        for (int i = 0; i < ah_n_; ++i) {
            const AhSpec& s = ah_specs_[i];
            book.set(s.a, s.h, s.fx);
            if (s.cash != 0 || s.bonus != 0) book.set_dividend(s.a, s.cash, s.bonus);
            int64_t a_px = 0;
            int64_t h_px = 0;
            const pitlane::SeriesRing<2048>* ra = series_.find(s.a);
            const pitlane::SeriesRing<2048>* rh = series_.find(s.h);
            if (ra && ra->size() > 0) a_px = ra->at(ra->size() - 1).last;
            if (rh && rh->size() > 0) h_px = rh->at(rh->size() - 1).last;
            book.quote(s.a, a_px, h_px);
        }
        int32_t count = 0;
        int64_t avg = book.average_premium_ppm(&count);
        const int64_t now = now_us();
        if (count > 0) (void)ah_track_.push(pitlane::AhPoint{now, avg, count});
        const int64_t chg = ah_last_avg_ > 0 && avg > 0 ? avg - ah_last_avg_ : 0;
        if (avg > 0) ah_last_avg_ = avg;

        Out o{json_, kJsonCap, 0};
        o.add("{\"pairs\":[");
        for (int i = 0; i < book.size(); ++i) {
            const pitlane::AhPair* p = book.at(i);
            if (!p) continue;
            const int64_t pair_chg = ah_prev_[i] > 0 && p->premium_ppm > 0 ? p->premium_ppm - ah_prev_[i] : 0;
            if (p->premium_ppm > 0) ah_prev_[i] = p->premium_ppm;
            if (i) o.add(",");
            o.add("{\"a\":%u,\"h\":%u,\"a_px\":%lld,\"h_px\":%lld,\"fx_ppm\":%lld,"
                  "\"a_adj\":%lld,\"premium_ppm\":%lld,\"chg_ppm\":%lld,\"has\":%u}",
                  static_cast<unsigned>(p->a), static_cast<unsigned>(p->h),
                  static_cast<long long>(p->a_px), static_cast<long long>(p->h_px),
                  static_cast<long long>(p->fx_ppm), static_cast<long long>(p->a_adj),
                  static_cast<long long>(p->premium_ppm), static_cast<long long>(pair_chg),
                  (p->a_px > 0 && p->h_px > 0) ? 1u : 0u);
        }
        o.add("],\"avg_ppm\":%lld,\"chg_ppm\":%lld,\"count\":%d,\"ts\":%lld}", static_cast<long long>(avg),
              static_cast<long long>(chg), count, static_cast<long long>(now));
        json_len_ = o.n;
    }

    // Fuzzy search over the counter catalog. This runs on the HTTP thread, never
    // on the trading path: one bounded linear scan, no allocation, best matches
    // first. Rows that were not subscribed carry name 0 and are shown as
    // candidates only, because the gateway has no seat/quote for them.
    void render_instrument_search(const char* query, int limit) noexcept {
        if (limit <= 0) limit = 20;
        if (limit > 50) limit = 50;
        int idx[50];
        const int n = catalog_ ? pitlane::catalog_search(*catalog_, query, idx, limit) : 0;
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"query\":\"");
        json_escape(o, query ? query : "", query ? static_cast<int>(std::strlen(query)) : 0);
        o.add("\",\"catalog\":%u,\"ready\":%u,\"matches\":[",
              static_cast<unsigned>(catalog_ ? catalog_->count() : 0u),
              static_cast<unsigned>(catalog_ && catalog_->ready() ? 1u : 0u));
        for (int i = 0; i < n; ++i) {
            const pitlane::CatalogEntry& e = catalog_->at(static_cast<uint32_t>(idx[i]));
            const uint32_t seat = name_of_code(e.code);
            if (i) o.add(",");
            o.add("{\"name\":%u,\"subscribed\":%u,\"code\":\"", static_cast<unsigned>(seat), seat ? 1u : 0u);
            json_escape(o, e.code, static_cast<int>(std::strlen(e.code)));
            o.add("\",\"label\":\"");
            json_escape(o, e.name, static_cast<int>(std::strlen(e.name)));
            o.add("\",\"product\":\"");
            json_escape(o, e.product, static_cast<int>(std::strlen(e.product)));
            o.add("\",\"exchange\":\"");
            json_escape(o, e.exchange, static_cast<int>(std::strlen(e.exchange)));
            o.add("\",\"class\":\"%s\",\"tick\":%d,\"mult\":%d",
                  pitlane::catalog_class_name(e.klass), e.tick4, e.mult);
            if (e.klass == pitlane::kCatOption)
                o.add(",\"underlying\":\"%s\",\"strike\":%d,\"expiry\":\"%s\",\"opt_type\":\"%s\",\"exercise\":1",
                      e.underlying, e.strike4, e.expiry, pitlane::catalog_opt_type_name(e.opt_type));
            o.add("}");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // Time-in-force a ticket may offer for one instrument. A venue counter takes
    // IOC, FOK, day, and until-cancel.
    uint8_t tif_mask_of() const noexcept { return 0x27; }

    void emit_option_meta(Out& o, const pitlane::CatalogEntry* ce, uint8_t klass) noexcept {
        if (ce && ce->klass == pitlane::kCatOption) {
            o.add(",\"underlying\":\"%s\",\"strike\":%d,\"expiry\":\"%s\",\"opt_type\":\"%s\",\"exercise\":1",
                  ce->underlying, ce->strike4, ce->expiry, pitlane::catalog_opt_type_name(ce->opt_type));
            return;
        }
        o.add(",\"underlying\":\"\",\"strike\":0,\"expiry\":\"\",\"opt_type\":\"\",\"exercise\":%d",
              klass == pitlane::kInstrOption ? 1 : 0);
    }

    void render_instruments() noexcept {
        MonGuard g(mon_lock_);
        Out o{json_, kJsonCap, 0};
        o.add("{\"instruments\":[");
        bool first = true;
        for (int i = 0; i < instr_.count(); ++i) {
            const pitlane::InstrSpec& s = instr_.spec(i);
            if (!first) o.add(",");
            first = false;
            char sess[24]{};
            (void)pitlane::session_profile_id(spec_profile(i), sess, sizeof sess);
            const char* code = code_of(s.name);
            const pitlane::CatalogEntry* ce = code && code[0] ? catalog_find(code) : nullptr;
            o.add("{\"name\":%u,\"code\":\"%s\",\"class\":\"%s\",\"ccy\":\"%s\",\"tick\":%lld,\"mult\":%lld,"
                  "\"margin_ppm\":%lld,"
                  "\"fee_ppm\":%lld,\"min_fee\":%lld,\"stamp_ppm\":%lld,\"short\":%u,\"session\":\"%s\","
                  "\"tif\":%u,\"gw\":\"%s\"",
                  static_cast<unsigned>(s.name), code, pitlane::instr_class_name(s.klass), s.ccy,
                  static_cast<long long>(s.tick), static_cast<long long>(s.mult),
                  static_cast<long long>(s.margin_ppm), static_cast<long long>(s.fee_ppm),
                  static_cast<long long>(s.min_fee), static_cast<long long>(s.stamp_ppm),
                  s.allow_short ? 1u : 0u, sess, static_cast<unsigned>(tif_mask_of()), s.gw);
            emit_option_meta(o, ce, s.klass);
            o.add("}");
        }
        // Dynamically subscribed seats from the market-data feed. They are not
        // rows in instruments.conf, but the console must offer them (and their
        // option metadata) once the operator selects a search hit.
        if (seat_board_) {
            const uint32_t ns = seat_board_->count();
            for (uint32_t i = 0; i < ns; ++i) {
                const pitlane::SeatEntry& se = seat_board_->at(i);
                if (se.name == 0 || se.code[0] == 0) continue;
                bool configured = false;
                for (int k = 0; k < instr_.count(); ++k) {
                    const pitlane::InstrSpec& s = instr_.spec(k);
                    if (s.name == se.name || std::strcmp(code_of(s.name), se.code) == 0) {
                        configured = true;
                        break;
                    }
                }
                if (configured) continue;
                bool dup = false;
                for (uint32_t j = 0; j < i; ++j) {
                    const pitlane::SeatEntry& prev = seat_board_->at(j);
                    if (prev.name == se.name || (prev.name != 0 && std::strcmp(prev.code, se.code) == 0)) {
                        dup = true;
                        break;
                    }
                }
                if (dup) continue;
                const pitlane::CatalogEntry* ce = catalog_find(se.code);
                const uint8_t klass = ce ? ce->klass : pitlane::kCatOther;
                const char* cls = ce ? pitlane::catalog_class_name(klass) : "other";
                const int64_t tick = ce && ce->tick4 > 0 ? ce->tick4 : 1;
                const int64_t mult = ce && ce->mult > 0 ? ce->mult : 1;
                const bool short_ok = klass == pitlane::kCatFuture || klass == pitlane::kCatOption;
                if (!first) o.add(",");
                first = false;
                o.add("{\"name\":%u,\"code\":\"%s\",\"class\":\"%s\",\"ccy\":\"%s\",\"tick\":%lld,\"mult\":%lld,"
                      "\"margin_ppm\":0,\"fee_ppm\":0,\"min_fee\":0,\"stamp_ppm\":0,\"short\":%u,"
                      "\"session\":\"\",\"tif\":%u,\"gw\":\"\"",
                      static_cast<unsigned>(se.name), se.code, cls, catalog_ccy(ce, se.code),
                      static_cast<long long>(tick), static_cast<long long>(mult), short_ok ? 1u : 0u,
                      static_cast<unsigned>(tif_mask_of()));
                const uint8_t ik = klass == pitlane::kCatOption ? pitlane::kInstrOption : pitlane::kInstrOther;
                emit_option_meta(o, ce, ik);
                o.add("}");
            }
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // Full depth the gateway holds for one name: ten rungs per side. A shorter
    // feed leaves the tail at zero. The view is copied out so the HTTP thread
    // never reads a half-written book.
    bool render_depth(uint32_t name) noexcept {
        if (name == 0) return false;
        // The operator is looking at this name: keep a quote ring for it and ask
        // the feed to pin it in its small hot-book window.
        focus_req_.store(name, std::memory_order_release);
        focus_name_.store(name, std::memory_order_release);
        (void)request_focus(name);
        const pitlane::DepthBook* b = ct_books_ ? ct_books_->find(name) : nullptr;
        if (b) return render_depth_book(b);
        // No in-process gateway holds this book. In the multi-process host the
        // feed writes its snapshot into the shared block, so render from the
        // same ten rungs the market panel shows.
        if (!market_live_) return false;
        pitlane::MarketSnap snap{};
        if (!market_live_->read(snap)) return false;
        for (int i = 0; i < pitlane::kMarketBooks; ++i) {
            const pitlane::MarketBook& mb = snap.book[i];
            if (mb.name != name) continue;
            const char* status = mb.status == pitlane::kMarketTrading    ? "trading"
                                 : mb.status == pitlane::kMarketLimitUp  ? "limit_up"
                                 : mb.status == pitlane::kMarketLimitDown ? "limit_down"
                                 : mb.status == pitlane::kMarketAuction  ? "auction"
                                                                         : "no_quote";
            Out o{json_, kJsonCap, 0};
            o.add("{\"name\":%u,\"code\":\"%s\",\"status\":\"%s\",\"exch_us\":%lld,\"last\":%lld,"
                  "\"upper\":%lld,\"lower\":%lld,\"prev_close\":%lld,\"bids\":[",
                  static_cast<unsigned>(name), code_of(name), status, static_cast<long long>(mb.exch_us),
                  static_cast<long long>(mb.last_px), static_cast<long long>(mb.upper_limit),
                  static_cast<long long>(mb.lower_limit), static_cast<long long>(mb.pre_close));
            for (int k = 0; k < pitlane::kMarketDepth; ++k) {
                if (k) o.add(",");
                o.add("[%lld,%lld]", static_cast<long long>(mb.bid[k].px), static_cast<long long>(mb.bid[k].qty));
            }
            o.add("],\"asks\":[");
            for (int k = 0; k < pitlane::kMarketDepth; ++k) {
                if (k) o.add(",");
                o.add("[%lld,%lld]", static_cast<long long>(mb.ask[k].px), static_cast<long long>(mb.ask[k].qty));
            }
            o.add("]}");
            json_len_ = o.n;
            return true;
        }
        return false;
    }

    bool render_depth_book(const pitlane::DepthBook* b) noexcept {
        pitlane::BookView v{};
        b->copy(v);
        Out o{json_, kJsonCap, 0};
        o.add("{\"name\":%u,\"code\":\"%s\",\"status\":\"%s\",\"exch_us\":%lld,\"last\":%lld,"
              "\"upper\":%lld,\"lower\":%lld,\"prev_close\":%lld,\"bids\":[",
              static_cast<unsigned>(v.name), code_of(v.name), pitlane::book_status_name(v.status),
              static_cast<long long>(v.exch_us), static_cast<long long>(v.last_px),
              static_cast<long long>(v.upper_limit), static_cast<long long>(v.lower_limit),
              static_cast<long long>(v.pre_close));
        for (int i = 0; i < pitlane::kBookLevels; ++i) {
            if (i) o.add(",");
            o.add("[%lld,%lld]", static_cast<long long>(v.bid[i].px), static_cast<long long>(v.bid[i].qty));
        }
        o.add("],\"asks\":[");
        for (int i = 0; i < pitlane::kBookLevels; ++i) {
            if (i) o.add(",");
            o.add("[%lld,%lld]", static_cast<long long>(v.ask[i].px), static_cast<long long>(v.ask[i].qty));
        }
        o.add("]}");
        json_len_ = o.n;
        return true;
    }

public:
    // Records one exercise/abandon progress row. The multi-process engine reads
    // the shared board written by the trading gateway; the single-process host
    // keeps the same table in-process.
    void record_exec(const pitlane::ExecNote& n, uint8_t phase, int code, const char* msg, int64_t now) noexcept {
        if (!n.tag) return;
        trading_mp::ExecLogRow row{};
        row.tag = n.tag;
        row.name = n.name;
        row.acct = n.acct;
        row.qty = n.qty;
        row.stamp_us = now > 0 ? now : now_us();
        row.code = code;
        row.kind = n.kind;
        row.phase = phase;
        row.origin = trading_mp::mp_exec_origin(cluster_share_);
        trading_mp::exec_copy_msg(row.msg, sizeof row.msg, msg);
        (void)(cluster_share_ ? cluster_share_->exec_log.upsert(row) : local_exec_log_.upsert(row));
    }

private:
    void render_exec_log(uint8_t env) noexcept {
        trading_mp::ExecLogRow rows[trading_mp::kExecLogCap]{};
        const int n = cluster_share_ ? cluster_share_->exec_log.recent(rows, trading_mp::kExecLogCap)
                                     : local_exec_log_.recent(rows, trading_mp::kExecLogCap);
        Out o{json_, kJsonCap, 0};
        o.add("{\"rows\":[");
        bool first = true;
        for (int i = 0; i < n; ++i) {
            const trading_mp::ExecLogRow& r = rows[i];
            if (r.acct && !acct_env_ok(r.acct, env)) continue;
            if (!first) o.add(",");
            first = false;
            o.add("{\"tag\":%llu,\"name\":%u,\"acct\":%u,\"qty\":%lld,\"ts\":%lld,\"code\":%d,"
                  "\"kind\":%u,\"action\":\"%s\",\"phase\":%u,\"state\":\"%s\",\"msg\":\"",
                  static_cast<unsigned long long>(r.tag), static_cast<unsigned>(r.name),
                  static_cast<unsigned>(r.acct), static_cast<long long>(r.qty),
                  static_cast<long long>(r.stamp_us), r.code, static_cast<unsigned>(r.kind),
                  r.kind == 2 ? "abandon" : "exercise", static_cast<unsigned>(r.phase),
                  r.phase == static_cast<uint8_t>(pitlane::kExecSubmitted)  ? "submitted"
                  : r.phase == static_cast<uint8_t>(pitlane::kExecWorking)  ? "working"
                  : r.phase == static_cast<uint8_t>(pitlane::kExecDone)     ? "done"
                  : r.phase == static_cast<uint8_t>(pitlane::kExecRejected) ? "rejected"
                                                                            : "unknown");
            json_escape(o, r.msg, static_cast<int>(std::strlen(r.msg)));
            o.add("\"}");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_accounts(uint8_t env) noexcept {
        MonGuard g(mon_lock_);
        Out o{json_, kJsonCap, 0};
        o.add("{\"accounts\":[");
        bool first = true;
        for (int i = 0; i < accs_.count(); ++i) {
            const pitlane::AccountSpec& a = accs_.spec(i);
            if (a.env != env) continue;
            if (!first) o.add(",");
            first = false;
            o.add("{\"num\":%u,\"id\":\"%s\",\"name\":\"%s\",\"class\":\"%s\",\"ccy\":\"%s\",\"cash\":%lld,"
                  "\"env\":\"%s\",\"gateways\":[",
                  static_cast<unsigned>(a.num), a.id, a.name, a.klass, a.ccy, static_cast<long long>(a.cash),
                  pitlane::acc_env_name(a.env));
            bool first_gw = true;
            for (int g = 0; g < gw_.count(); ++g) {
                if (gw_.spec(g).acct_num != a.num) continue;
                if (!first_gw) o.add(",");
                first_gw = false;
                o.add("\"%s\"", gw_.spec(g).id);
            }
            o.add("],\"td_running\":%d}", td_running(a.num));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    int td_running(uint32_t acct_num) const noexcept {
        int n = 0;
        for (int i = 0; i < gw_.count(); ++i) {
            if (gw_.spec(i).acct_num == acct_num && gw_.spec(i).kind == pitlane::kGwTd &&
                effective_state(i) == pitlane::kGwRunning) {
                ++n;
            }
        }
        return n;
    }

    void render_alarms(int64_t since, uint8_t env) noexcept {
        pitlane::Alarm list[32]{};
        const int n = alarms_.recent(list, 32, since, env, true);
        Out o{json_, kJsonCap, 0};
        o.add("{\"alarms\":[");
        for (int i = 0; i < n; ++i) {
            if (i) o.add(",");
            o.add("{\"seq\":%lld,\"ts\":%lld,\"kind\":\"%s\",\"sev\":\"%s\",\"env\":\"%s\",\"text\":\"%s\"}",
                  static_cast<long long>(list[i].seq), static_cast<long long>(list[i].stamp_us),
                  pitlane::alarm_kind_name(list[i].kind), pitlane::alarm_sev_name(list[i].sev),
                  pitlane::acc_env_name(list[i].env), list[i].text);
        }
        o.add("],\"cursor\":%lld,\"cleared_upto\":%lld}", static_cast<long long>(alarms_.claimed()),
              static_cast<long long>(alarms_.cleared_upto()));
        json_len_ = o.n;
    }

    static const char* clr_move_name(uint8_t kind) noexcept {
        switch (kind) {
            case pitlane::kClrDeposit: return "deposit";
            case pitlane::kClrWithdraw: return "withdraw";
            case pitlane::kClrDividend: return "dividend";
            case pitlane::kClrFee: return "fee";
            case pitlane::kClrInterest: return "interest";
            case pitlane::kClrSubscribe: return "subscribe";
            case pitlane::kClrRedeem: return "redeem";
            default: return "other";
        }
    }

    static const char* ledger_tier_name(uint8_t tier) noexcept {
        switch (static_cast<pitlane::LedgerTier>(tier)) {
            case pitlane::LedgerTier::Product: return "product";
            case pitlane::LedgerTier::Broker: return "broker";
            case pitlane::LedgerTier::Trader: return "trader";
            case pitlane::LedgerTier::Strategy: return "strategy";
            case pitlane::LedgerTier::TraderMerge: return "trader_merge";
            case pitlane::LedgerTier::StrategyMerge: return "strategy_merge";
            case pitlane::LedgerTier::StrategyByProduct: return "strategy_product";
            default: return "unknown";
        }
    }

    static const char* ledger_dir_name(uint8_t dir) noexcept {
        return dir == static_cast<uint8_t>(pitlane::LedgerSide::Short) ? "short" : "long";
    }

    // Counter account and position snapshot. query may carry tier, acct, name
    // and direction (1 long, 2 short); a direction filter also hides assets.
    void render_ledger(const char* query, uint8_t env, uint32_t only_acct = 0) noexcept {
        pitlane::LedgerFilter f{};
        int64_t v = 0;
        if (query) {
            if (trading_ops::query_i64(query, "tier", v) && v > 0 && v < 8) f.tier = static_cast<uint8_t>(v);
            if (trading_ops::query_i64(query, "acct", v) && v > 0) f.acct = static_cast<uint32_t>(v);
            if (trading_ops::query_i64(query, "name", v) && v > 0) f.name = static_cast<uint32_t>(v);
            if (trading_ops::query_i64(query, "direction", v) && v > 0) f.direction = static_cast<uint8_t>(v);
        }
        if (only_acct) f.acct = only_acct;
        pitlane::LedgerAsset assets[64]{};
        pitlane::LedgerPosition positions[64]{};
        int next = 0;
        bool last = true;
        const int an = f.direction ? 0 : ledger_.query_assets(f, 0, assets, 64, &next, &last);
        const int pn = ledger_.query_positions(f, 0, positions, 64, &next, &last);
        Out o{json_, kJsonCap, 0};
        o.add("{\"version\":%u,\"stamp_us\":%lld,\"assets\":[", static_cast<unsigned>(ledger_.version()),
              static_cast<long long>(ledger_.stamp_us()));
        bool first_asset = true;
        for (int i = 0; i < an; ++i) {
            const pitlane::LedgerAsset& a = assets[i];
            if (!acct_env_ok(a.acct, env)) continue;
            if (!first_asset) o.add(",");
            first_asset = false;
            o.add("{\"acct\":%u,\"tier\":\"%s\",\"total_cash\":%lld,\"available_cash\":%lld,"
                  "\"asset_balance\":%lld,\"static_equity\":%lld,\"dynamic_equity\":%lld,"
                  "\"market_value\":%lld,\"margin\":%lld,\"frozen_cash\":%lld,\"frozen_margin\":%lld,"
                  "\"accumulated_fee\":%lld,\"intraday_fee\":%lld,\"realized_pnl\":%lld,"
                  "\"unrealized_pnl\":%lld,\"position_pnl\":%lld,\"close_pnl\":%lld,"
                  "\"credit\":%lld,\"available_credit\":%lld,\"total_debt\":%lld,\"fetch_balance\":%lld,"
                  "\"assure_ratio\":%lld,\"stamp_us\":%lld}",
                  static_cast<unsigned>(a.acct), ledger_tier_name(a.tier),
                  static_cast<long long>(a.total_cash), static_cast<long long>(a.available_cash),
                  static_cast<long long>(a.asset_balance), static_cast<long long>(a.static_equity),
                  static_cast<long long>(a.dynamic_equity), static_cast<long long>(a.market_value),
                  static_cast<long long>(a.margin), static_cast<long long>(a.frozen_cash),
                  static_cast<long long>(a.frozen_margin), static_cast<long long>(a.accumulated_fee),
                  static_cast<long long>(a.intraday_fee), static_cast<long long>(a.realized_pnl),
                  static_cast<long long>(a.unrealized_pnl), static_cast<long long>(a.position_pnl),
                  static_cast<long long>(a.close_pnl), static_cast<long long>(a.credit),
                  static_cast<long long>(a.available_credit), static_cast<long long>(a.total_debt),
                  static_cast<long long>(a.fetch_balance), static_cast<long long>(a.assure_ratio),
                  static_cast<long long>(a.stamp_us));
        }
        o.add("],\"positions\":[");
        bool first_pos = true;
        for (int i = 0; i < pn; ++i) {
            const pitlane::LedgerPosition& p = positions[i];
            if (!acct_env_ok(p.acct, env)) continue;
            if (!first_pos) o.add(",");
            first_pos = false;
            o.add("{\"acct\":%u,\"tier\":\"%s\",\"name\":%u,\"product\":%u,\"direction\":\"%s\","
                  "\"total\":%lld,\"initial_yesterday\":%lld,\"left_yesterday\":%lld,\"sellable\":%lld,"
                  "\"frozen\":%lld,\"yesterday_buy\":%lld,\"today_buy\":%lld,\"yesterday_sell\":%lld,"
                  "\"today_sell\":%lld,\"last_px\":%lld,\"avg_open_px\":%lld,\"cost_px\":%lld,"
                  "\"settlement_px\":%lld,\"pre_settlement_px\":%lld,\"margin\":%lld,"
                  "\"position_pnl\":%lld,\"close_pnl\":%lld,\"realized_pnl\":%lld,"
                  "\"unrealized_pnl\":%lld,\"commission\":%lld,\"stamp_us\":%lld}",
                  static_cast<unsigned>(p.acct), ledger_tier_name(p.tier), static_cast<unsigned>(p.name),
                  static_cast<unsigned>(p.product), ledger_dir_name(p.direction),
                  static_cast<long long>(p.total), static_cast<long long>(p.initial_yesterday),
                  static_cast<long long>(p.left_yesterday), static_cast<long long>(p.sellable),
                  static_cast<long long>(p.frozen), static_cast<long long>(p.yesterday_buy),
                  static_cast<long long>(p.today_buy), static_cast<long long>(p.yesterday_sell),
                  static_cast<long long>(p.today_sell), static_cast<long long>(p.last_px),
                  static_cast<long long>(p.avg_open_px), static_cast<long long>(p.cost_px),
                  static_cast<long long>(p.settlement_px), static_cast<long long>(p.pre_settlement_px),
                  static_cast<long long>(p.margin), static_cast<long long>(p.position_pnl),
                  static_cast<long long>(p.close_pnl), static_cast<long long>(p.realized_pnl),
                  static_cast<long long>(p.unrealized_pnl), static_cast<long long>(p.commission),
                  static_cast<long long>(p.stamp_us));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_clearing(uint8_t env, uint32_t only_acct = 0) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"accounts\":[");
        bool first = true;
        for (int i = 0; i < accs_.count() && i < 8; ++i) {
            if (accs_.spec(i).env != env) continue;
            if (only_acct && accs_.spec(i).num != only_acct) continue;
            pitlane::ClearingReport rep{};
            if (!clear_board_[i].read(rep)) continue;
            if (!first) o.add(",");
            first = false;
            o.add("{\"acct\":%u,\"id\":\"%s\",\"stamp_us\":%lld,\"base_ccy\":\"%s\",\"realized\":%lld,"
                  "\"unrealized\":%lld,\"fees\":%lld,\"margin\":%lld,\"market_value\":%lld,\"recon_diff\":%d",
                  static_cast<unsigned>(rep.acct), accs_.spec(i).id, static_cast<long long>(rep.stamp_us),
                  accs_.spec(i).ccy, static_cast<long long>(rep.realized),
                  static_cast<long long>(rep.unrealized), static_cast<long long>(rep.fees),
                  static_cast<long long>(rep.margin), static_cast<long long>(rep.market_value),
                  rep.recon_diff_rows);
            o.add(",\"cash_in\":%lld,\"deposits\":%lld,\"withdrawals\":%lld,\"cash_balance\":%lld,"
                  "\"cash_flow\":%lld,\"equity\":%lld,\"equity_settle\":%lld,\"available\":%lld",
                  static_cast<long long>(rep.cash_in), static_cast<long long>(rep.deposits),
                  static_cast<long long>(rep.withdrawals), static_cast<long long>(rep.cash_balance),
                  static_cast<long long>(rep.cash_flow), static_cast<long long>(rep.equity),
                  static_cast<long long>(rep.equity_settle), static_cast<long long>(rep.available));
            o.add(",\"commission\":%lld,\"stamp\":%lld,\"trades\":%lld,\"turnover\":%lld,"
                  "\"day_realized\":%lld,\"day_fees\":%lld,\"day_trades\":%lld,\"day_turnover\":%lld,"
                  "\"settle_us\":%lld,\"day_seq\":%u,\"day_settled\":%lld",
                  static_cast<long long>(rep.commission), static_cast<long long>(rep.stamp),
                  static_cast<long long>(rep.trades), static_cast<long long>(rep.turnover),
                  static_cast<long long>(rep.day_realized), static_cast<long long>(rep.day_fees),
                  static_cast<long long>(rep.day_trades), static_cast<long long>(rep.day_turnover),
                  static_cast<long long>(rep.settle_us), static_cast<unsigned>(rep.day_seq),
                  static_cast<long long>(rep.day_settled));
            o.add(",\"realized_settle\":%lld,\"unrealized_settle\":%lld,\"pre_equity\":%lld,"
                  "\"today_pnl\":%lld,\"total_pnl\":%lld,\"shares\":%lld,\"unit_nav\":%lld,"
                  "\"peak_nav\":%lld,\"drawdown_ppm\":%lld,\"fx_missing\":%d",
                  static_cast<long long>(rep.realized_settle), static_cast<long long>(rep.unrealized_settle),
                  static_cast<long long>(rep.pre_equity), static_cast<long long>(rep.today_pnl),
                  static_cast<long long>(rep.total_pnl), static_cast<long long>(rep.shares),
                  static_cast<long long>(rep.unit_nav), static_cast<long long>(rep.peak_nav),
                  static_cast<long long>(rep.drawdown_ppm), rep.fx_missing);
            o.add(",\"income\":%lld,\"expense\":%lld,\"net_flow\":%lld,\"cumulative_nav\":%lld,"
                  "\"distributions_ppm\":%lld,\"shares_in\":%lld,\"shares_out\":%lld,"
                  "\"mgmt_fee\":%lld,\"custody_fee\":%lld,\"sales_fee\":%lld,\"fin_interest\":%lld",
                  static_cast<long long>(rep.income), static_cast<long long>(rep.expense),
                  static_cast<long long>(rep.net_flow), static_cast<long long>(rep.cumulative_nav),
                  static_cast<long long>(rep.distributions_ppm), static_cast<long long>(rep.shares_in),
                  static_cast<long long>(rep.shares_out), static_cast<long long>(rep.mgmt_fee),
                  static_cast<long long>(rep.custody_fee), static_cast<long long>(rep.sales_fee),
                  static_cast<long long>(rep.fin_interest));
            o.add(",\"days\":[");
            const int nd = rep.days < 4 ? rep.days : 4;
            for (int d = 0; d < nd; ++d) {
                if (d) o.add(",");
                const pitlane::ClrDayStat& ds = rep.day[d];
                o.add("{\"day\":%u,\"settle_us\":%lld,\"equity\":%lld,\"cash_balance\":%lld,"
                      "\"unit_nav\":%lld,\"realized\":%lld,\"settled\":%lld,\"fees\":%lld,"
                      "\"trades\":%lld,\"turnover\":%lld,\"deposits\":%lld,\"withdrawals\":%lld,"
                      "\"pnl\":%lld,\"income\":%lld,\"expense\":%lld,\"cum_nav\":%lld}",
                      static_cast<unsigned>(ds.day_seq), static_cast<long long>(ds.settle_us),
                      static_cast<long long>(ds.equity), static_cast<long long>(ds.cash_balance),
                      static_cast<long long>(ds.unit_nav), static_cast<long long>(ds.realized),
                      static_cast<long long>(ds.settled), static_cast<long long>(ds.fees),
                      static_cast<long long>(ds.trades), static_cast<long long>(ds.turnover),
                      static_cast<long long>(ds.deposits), static_cast<long long>(ds.withdrawals),
                      static_cast<long long>(ds.pnl), static_cast<long long>(ds.income),
                      static_cast<long long>(ds.expense), static_cast<long long>(ds.cum_nav));
            }
            o.add("],\"cash\":[");
            for (int m = 0; m < rep.moves; ++m) {
                if (m) o.add(",");
                const pitlane::ClrCashMove& mv = rep.move[m];
                o.add("{\"seq\":%lld,\"ts\":%lld,\"kind\":\"%s\",\"ccy\":\"%s\",\"amount\":%lld,\"base\":%lld}",
                      static_cast<long long>(mv.seq), static_cast<long long>(mv.stamp_us),
                      clr_move_name(mv.kind), accs_.spec(i).ccy,
                      static_cast<long long>(mv.amount), static_cast<long long>(mv.base_amount));
            }
            o.add("],\"rows\":[");
            for (int r = 0; r < rep.rows; ++r) {
                if (r) o.add(",");
                const pitlane::ClearingRow& row = rep.row[r];
                const pitlane::InstrSpec* ins = instr_.by_name(row.name);
                o.add("{\"name\":%u,\"ccy\":\"%s\",\"fx_ppm\":%lld,\"long\":%lld,\"short\":%lld,"
                      "\"long_today\":%lld,\"long_yday\":%lld,\"short_today\":%lld,\"short_yday\":%lld,"
                      "\"avg_long\":%lld,\"avg_short\":%lld,\"realized\":%lld,\"realized_settle\":%lld,"
                      "\"unrealized\":%lld,\"unrealized_settle\":%lld,\"fees\":%lld,\"margin\":%lld,"
                      "\"mv\":%lld,\"mark\":%lld,\"settle_mark\":%lld,\"commission\":%lld,\"stamp\":%lld,"
                      "\"trades\":%lld,\"turnover\":%lld}",
                      static_cast<unsigned>(row.name), ins ? ins->ccy : "", static_cast<long long>(row.fx_ppm),
                      static_cast<long long>(row.long_qty), static_cast<long long>(row.short_qty),
                      static_cast<long long>(row.long_today), static_cast<long long>(row.long_yday),
                      static_cast<long long>(row.short_today), static_cast<long long>(row.short_yday),
                      static_cast<long long>(row.avg_long), static_cast<long long>(row.avg_short),
                      static_cast<long long>(row.realized), static_cast<long long>(row.realized_settle),
                      static_cast<long long>(row.unrealized), static_cast<long long>(row.unrealized_settle),
                      static_cast<long long>(row.fees), static_cast<long long>(row.margin),
                      static_cast<long long>(row.market_value), static_cast<long long>(row.mark),
                      static_cast<long long>(row.settle_mark), static_cast<long long>(row.commission),
                      static_cast<long long>(row.stamp), static_cast<long long>(row.trades),
                      static_cast<long long>(row.turnover));
            }
            o.add("],\"recon\":[");
            for (int r = 0; r < rep.recon_rows; ++r) {
                if (r) o.add(",");
                o.add("{\"name\":%u,\"clr\":%lld,\"pms\":%lld,\"diff\":%lld}",
                      static_cast<unsigned>(rep.recon[r].name), static_cast<long long>(rep.recon[r].clr_qty),
                      static_cast<long long>(rep.recon[r].pms_qty), static_cast<long long>(rep.recon[r].diff));
            }
            o.add("]}");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // Day-end pipeline for the clearing tab. The read form evaluates the
    // current books and the position check without touching disk; `run_now`
    // also writes the clearing snapshot and closes the report step. A missing
    // broker book leaves verification skipped, and a missing account leaves
    // the run pending rather than green.
    void render_clear_pipeline(uint8_t env, bool run_now) noexcept {
        char path[640]{};
        const bool wrote = run_now && write_clear_csv(env, path, sizeof path);
        Out o{json_, kJsonCap, 0};
        o.add("{\"run\":%u,\"path\":\"%s\",\"accounts\":[", run_now ? 1u : 0u, wrote ? path : "");
        bool first = true;
        for (int i = 0; i < accs_.count() && i < 8; ++i) {
            const pitlane::AccountSpec& a = accs_.spec(i);
            if (a.env != env) continue;
            pitlane::ClearingReport rep{};
            const bool have = clear_board_[i].read(rep);
            pitlane::ClearPipeline p;
            p.request(pitlane::kClearStepsAll);

            if (!first) o.add(",");
            first = false;

            // Import: no traded row and no book means there is nothing to
            // import for this account today.
            const bool activity = have && (rep.rows > 0 || rep.trades > 0);
            if (p.next() == pitlane::kClearStepImport) {
                if (activity) {
                    p.begin(pitlane::kClearStepImport, 0);
                    p.complete(pitlane::kClearStepImport, 0, 0);
                } else {
                    p.skip(pitlane::kClearStepImport, 1, 0);
                }
            }
            if (p.next() == pitlane::kClearStepClear) {
                if (have) {
                    p.begin(pitlane::kClearStepClear, 0);
                    p.complete(pitlane::kClearStepClear, 0, 0);
                } else {
                    p.skip(pitlane::kClearStepClear, 2, 0);
                }
            }
            if (p.next() == pitlane::kClearStepEval) {
                if (have && rep.unit_nav > 0) {
                    p.begin(pitlane::kClearStepEval, 0);
                    p.complete(pitlane::kClearStepEval, 0, 0);
                } else {
                    p.skip(pitlane::kClearStepEval, have ? 3 : 2, 0);
                }
            }

            // Position check: clearing long/short against the PMS book. There
            // is no broker statement in a paper run, so no PMS means skipped.
            pitlane::PositionVerify<16> pos;
            pitlane::PositionDiff diffs[16]{};
            pitlane::VerifySum vs{};
            int nd = 0;
            const bool can_verify = have && flow_ != nullptr;
            if (can_verify) {
                pos.clear();
                for (int r = 0; r < rep.rows; ++r) {
                    const pitlane::ClearingRow& row = rep.row[r];
                    const pitlane::PmsPos* pm = flow_->pms().find(rep.acct, row.name);
                    const int64_t clr_net = row.long_qty - row.short_qty;
                    const int64_t pms_net = pm ? pm->long_qty - pm->short_qty : 0;
                    pos.add_clearing(1, rep.acct, row.name, pitlane::kVerifyNet, clr_net);
                    pos.add_broker(1, rep.acct, row.name, pitlane::kVerifyNet, pms_net);
                }
                // PMS names that never reached clearing still fail the check.
                for (int r = 0; r < flow_->pms().size(); ++r) {
                    const pitlane::PmsPos& pm = flow_->pms().at(r);
                    if (pm.acct != rep.acct) continue;
                    bool seen = false;
                    for (int q = 0; q < rep.rows; ++q) {
                        if (rep.row[q].name == pm.name) {
                            seen = true;
                            break;
                        }
                    }
                    if (!seen) {
                        pos.add_clearing(1, rep.acct, pm.name, pitlane::kVerifyNet, 0);
                        pos.add_broker(1, rep.acct, pm.name, pitlane::kVerifyNet,
                                       pm.long_qty - pm.short_qty);
                    }
                }
                nd = pos.diff(0, diffs, 16, &vs, true);
            }
            if (p.next() == pitlane::kClearStepVerify) {
                if (!can_verify) {
                    p.skip(pitlane::kClearStepVerify, 9, 0);
                } else {
                    p.begin(pitlane::kClearStepVerify, 0);
                    p.complete(pitlane::kClearStepVerify, vs.bad ? 2 : 0, 0);
                }
            }

            if (run_now && p.next() == pitlane::kClearStepReport) {
                if (!have) {
                    p.skip(pitlane::kClearStepReport, 5, 0);
                } else if (!wrote) {
                    p.begin(pitlane::kClearStepReport, 0);
                    p.complete(pitlane::kClearStepReport, 4, 0);
                } else {
                    p.begin(pitlane::kClearStepReport, 0);
                    p.complete(pitlane::kClearStepReport, 0, 0);
                    clear_report_us_[i] = now_us();
                    std::snprintf(clear_pipe_path_[i], sizeof clear_pipe_path_[i], "%s", path);
                }
            } else if (p.next() == pitlane::kClearStepReport && clear_report_us_[i] > 0 &&
                       clear_pipe_path_[i][0]) {
                p.begin(pitlane::kClearStepReport, 0);
                p.complete(pitlane::kClearStepReport, 0, 0);
            }
            const pitlane::ClearPipelineOut sum = p.summary();
            const bool report_done = have && clear_report_us_[i] > 0 && clear_pipe_path_[i][0];

            o.add("{\"acct\":%u,\"id\":\"%s\",\"have\":%u,\"ok\":%d,\"failed\":%d,\"skipped\":%d,"
                  "\"pending\":%d,\"blocked\":%d,\"steps\":[",
                  static_cast<unsigned>(a.num), a.id, have ? 1u : 0u, sum.ok, sum.failed, sum.skipped,
                  sum.pending, sum.blocked);
            for (int s = 0; s < pitlane::kClearStepCount; ++s) {
                if (s) o.add(",");
                const pitlane::ClearStepSlot& slot = p.slot(s);
                o.add("{\"i\":%d,\"state\":%u,\"code\":%u}", s, static_cast<unsigned>(slot.state),
                      static_cast<unsigned>(slot.code));
            }
            o.add("],\"checked\":%d,\"bad\":%d,\"missing\":%d,\"worst\":%lld,\"diffs\":[", vs.checked,
                  vs.bad, vs.missing, static_cast<long long>(vs.worst));
            for (int d = 0; d < nd; ++d) {
                if (d) o.add(",");
                o.add("{\"name\":%u,\"dir\":%u,\"clr\":%lld,\"pms\":%lld,\"diff\":%lld,"
                      "\"has_pms\":%u}",
                      static_cast<unsigned>(diffs[d].key.name), static_cast<unsigned>(diffs[d].key.dir),
                      static_cast<long long>(diffs[d].clearing_qty),
                      static_cast<long long>(diffs[d].broker_qty), static_cast<long long>(diffs[d].diff),
                      diffs[d].has_broker ? 1u : 0u);
            }
            o.add("],\"report\":\"%s\"}", report_done ? clear_pipe_path_[i] : "");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // Day records for the clearing tab, newest last, capped by `days`.
    void render_clear_history(uint8_t env, uint32_t acct, int days) noexcept {
        if (days <= 0) days = 8;
        if (days > pitlane::kClrMaxDays) days = pitlane::kClrMaxDays;
        Out o{json_, kJsonCap, 0};
        o.add("{\"accounts\":[");
        bool first = true;
        for (int i = 0; i < accs_.count() && i < 8; ++i) {
            const pitlane::AccountSpec& a = accs_.spec(i);
            if (a.env != env) continue;
            if (acct && a.num != acct) continue;
            pitlane::ClearingReport rep{};
            if (!clear_board_[i].read(rep)) continue;
            if (!first) o.add(",");
            first = false;
            const int total = rep.days < days ? rep.days : days;
            o.add("{\"acct\":%u,\"id\":\"%s\",\"days\":[", static_cast<unsigned>(a.num), a.id);
            for (int d = rep.days - total; d < rep.days; ++d) {
                if (d != rep.days - total) o.add(",");
                const pitlane::ClrDayStat& ds = rep.day[d];
                o.add("{\"day\":%u,\"settle_us\":%lld,\"equity\":%lld,\"unit_nav\":%lld,"
                      "\"cum_nav\":%lld,\"pnl\":%lld,\"realized\":%lld,\"settled\":%lld,"
                      "\"fees\":%lld,\"income\":%lld,\"expense\":%lld,\"trades\":%lld,"
                      "\"turnover\":%lld,\"deposits\":%lld,\"withdrawals\":%lld}",
                      static_cast<unsigned>(ds.day_seq), static_cast<long long>(ds.settle_us),
                      static_cast<long long>(ds.equity), static_cast<long long>(ds.unit_nav),
                      static_cast<long long>(ds.cum_nav), static_cast<long long>(ds.pnl),
                      static_cast<long long>(ds.realized), static_cast<long long>(ds.settled),
                      static_cast<long long>(ds.fees), static_cast<long long>(ds.income),
                      static_cast<long long>(ds.expense), static_cast<long long>(ds.trades),
                      static_cast<long long>(ds.turnover), static_cast<long long>(ds.deposits),
                      static_cast<long long>(ds.withdrawals));
            }
            o.add("]}");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // Period sums: today, the last seven days, the last thirty, and YTD.
    void render_clear_period(uint8_t env, uint32_t acct) noexcept {
        const int64_t now = now_us();
        Out o{json_, kJsonCap, 0};
        o.add("{\"accounts\":[");
        bool first = true;
        for (int i = 0; i < accs_.count() && i < 8; ++i) {
            const pitlane::AccountSpec& a = accs_.spec(i);
            if (a.env != env) continue;
            if (acct && a.num != acct) continue;
            pitlane::ClearingReport rep{};
            if (!clear_board_[i].read(rep)) continue;
            const pitlane::ClrPeriod p = pitlane::clr_period(rep, now);
            if (!first) o.add(",");
            first = false;
            o.add("{\"acct\":%u,\"id\":\"%s\",\"today\":%lld,\"d7\":%lld,\"d30\":%lld,\"ytd\":%lld}",
                  static_cast<unsigned>(a.num), a.id, static_cast<long long>(p.today),
                  static_cast<long long>(p.d7), static_cast<long long>(p.d30), static_cast<long long>(p.ytd));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_recon(const pitlane::ReconOut& r, const char* path) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"path\":\"%s\",\"count\":%d,\"qty_breaks\":%d,\"money_breaks\":%d,\"rows\":[",
              path ? path : "", r.count, r.qty_breaks, r.money_breaks);
        for (int i = 0; i < r.count; ++i) {
            if (i) o.add(",");
            const pitlane::ReconLine& l = r.line[i];
            o.add("{\"name\":%u,\"present\":%u,\"qty\":[%lld,%lld,%lld],\"equity\":[%lld,%lld,%lld],"
                  "\"dqty\":[%lld,%lld,%lld],\"deq\":[%lld,%lld,%lld],\"qty_bad\":%u,\"money_bad\":%u}",
                  static_cast<unsigned>(l.name), static_cast<unsigned>(l.present),
                  static_cast<long long>(l.qty[0]), static_cast<long long>(l.qty[1]),
                  static_cast<long long>(l.qty[2]), static_cast<long long>(l.equity[0]),
                  static_cast<long long>(l.equity[1]), static_cast<long long>(l.equity[2]),
                  static_cast<long long>(l.dqty[0]), static_cast<long long>(l.dqty[1]),
                  static_cast<long long>(l.dqty[2]), static_cast<long long>(l.dequity[0]),
                  static_cast<long long>(l.dequity[1]), static_cast<long long>(l.dequity[2]),
                  static_cast<unsigned>(l.qty_bad), static_cast<unsigned>(l.money_bad));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // A sealed read can lose the race with the beat thread; retry briefly so a
    // single collision does not surface as an empty risk page.
    bool read_snapshot(pitlane::StatusSnapshot& s) noexcept {
        // The trading thread republishes a beat continuously, so a single
        // browser page with several system panels polls this board often. The
        // seqlock window is tiny but a writer can be mid-copy on every quick
        // retry; retry long enough to outlast one publish instead of returning
        // a transient 503 to the console.
        for (int i = 0; i < 128; ++i) {
            if (board_.read(s)) return true;
            if ((i & 7) == 7) std::this_thread::yield();
        }
        return false;
    }

    // Host health is re-evaluated on read so a stalled trading thread shows up
    // as heartbeat lag rather than a frozen snapshot.
    bool render_host_health(pitlane::HttpResp& resp) noexcept {
        pitlane::StatusSnapshot s{};
        const int64_t now = now_us();
        if (!read_snapshot(s)) {
            static const char kBusy[] = "{\"code\":4,\"msg\":\"busy\"}";
            resp.json(503, kBusy, sizeof kBusy - 1);
            return true;
        }
        pitlane::HealthSample hs{};
        hs.cpu_ppm = s.cpu_ppm;
        hs.mem_ppm = s.mem_ppm;
        hs.load_ppm = s.load_1m_ppm;
        hs.threads = s.threads;
        hs.fds = s.fds;
        hs.disk_used_ppm = s.disk_used_ppm;
        hs.cpu_count = s.cpu_count;
        hs.cpu_user_ppm = s.cpu_user_ppm;
        hs.cpu_sys_ppm = s.cpu_sys_ppm;
        hs.cpu_idle_ppm = s.cpu_idle_ppm;
        hs.cpu_iowait_ppm = s.cpu_iowait_ppm;
        hs.mem_total_kb = s.mem_total_kb;
        hs.mem_used_kb = s.mem_used_kb;
        hs.mem_cached_kb = s.mem_cached_kb;
        hs.disk_total_kb = s.disk_total_kb;
        hs.disk_used_kb = s.disk_used_kb;
        hs.rx_total = s.rx_total;
        hs.tx_total = s.tx_total;
        hs.rx_bps = s.rx_bps;
        hs.tx_bps = s.tx_bps;
        hs.uptime_s = s.host_uptime_s;
        hs.heartbeat_us = s.last_beat_us > 0 && now > s.last_beat_us ? now - s.last_beat_us : 0;
        pitlane::HealthState st{};
        pitlane::health_eval(hs, health_limits_, st);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"stamp_us\":%lld,\"level\":%u,\"bits\":%u,\"cpu_ppm\":%d,\"mem_ppm\":%d,"
              "\"load_ppm\":%d,\"threads\":%d,\"fds\":%d,\"disk_used_ppm\":%d,\"rx_bps\":%lld,\"tx_bps\":%lld,"
              "\"uptime_s\":%lld,\"heartbeat_us\":%lld,\"limits\":{\"cpu_ppm\":%d,\"mem_ppm\":%d,"
              "\"disk_ppm\":%d,\"fds\":%d,\"heartbeat_us\":%lld,\"iowait_ppm\":%d},"
              "\"detail\":{\"cpu_count\":%d,\"cpu_user_ppm\":%d,\"cpu_sys_ppm\":%d,\"cpu_idle_ppm\":%d,"
              "\"cpu_iowait_ppm\":%d,"
              "\"mem_total_kb\":%lld,\"mem_used_kb\":%lld,\"mem_cached_kb\":%lld,"
              "\"disk_total_kb\":%lld,\"disk_used_kb\":%lld,\"rx_total\":%lld,\"tx_total\":%lld}}",
              static_cast<long long>(now), static_cast<unsigned>(st.level), static_cast<unsigned>(st.bits),
              hs.cpu_ppm, hs.mem_ppm, hs.load_ppm, hs.threads, hs.fds, hs.disk_used_ppm,
              static_cast<long long>(hs.rx_bps), static_cast<long long>(hs.tx_bps),
              static_cast<long long>(hs.uptime_s), static_cast<long long>(hs.heartbeat_us), health_limits_.cpu_ppm,
              health_limits_.mem_ppm, health_limits_.disk_ppm, health_limits_.fds,
              static_cast<long long>(health_limits_.heartbeat_us), static_cast<int>(health_limits_.iowait_ppm),
              static_cast<int>(hs.cpu_count),
              static_cast<int>(hs.cpu_user_ppm), static_cast<int>(hs.cpu_sys_ppm), static_cast<int>(hs.cpu_idle_ppm),
              static_cast<int>(hs.cpu_iowait_ppm),
              static_cast<long long>(hs.mem_total_kb), static_cast<long long>(hs.mem_used_kb),
              static_cast<long long>(hs.mem_cached_kb), static_cast<long long>(hs.disk_total_kb),
              static_cast<long long>(hs.disk_used_kb), static_cast<long long>(hs.rx_total),
              static_cast<long long>(hs.tx_total));
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    // Trade blotter: what the clearing book actually booked, per account.
    void render_clear_trades(uint8_t env, uint32_t acct, int64_t since) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"trades\":[");
        bool first = true;
        for (int i = 0; i < accs_.count() && i < 8; ++i) {
            const pitlane::AccountSpec& a = accs_.spec(i);
            if (a.env != env) continue;
            if (acct && a.num != acct) continue;
            pitlane::ClrTrade list[64]{};
            const int n = books_[i].trades_since(since, list, 64);
            for (int k = 0; k < n; ++k) {
                if (!first) o.add(",");
                first = false;
                o.add("{\"seq\":%lld,\"ts\":%lld,\"acct\":%u,\"id\":\"%s\",\"name\":%u,\"side\":%u,"
                      "\"qty\":%lld,\"px\":%lld,\"fee\":%lld,\"realized\":%lld}",
                      static_cast<long long>(list[k].seq), static_cast<long long>(list[k].stamp_us),
                      static_cast<unsigned>(a.num), a.id, static_cast<unsigned>(list[k].name),
                      static_cast<unsigned>(list[k].side), static_cast<long long>(list[k].qty),
                      static_cast<long long>(list[k].px), static_cast<long long>(list[k].fee),
                      static_cast<long long>(list[k].realized));
            }
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_users() noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"users\":[");
        for (int i = 0; i < users_.count(); ++i) {
            if (i) o.add(",");
            o.add("{\"name\":\"%s\",\"role\":\"%s\",\"enabled\":%u}", users_.at(i).name,
                  pitlane::ops_role_name(users_.at(i).role), users_.at(i).enabled ? 1u : 0u);
        }
        o.add("]}");
        json_len_ = o.n;
    }

    bool acct_env_ok(uint32_t num, uint8_t env) const noexcept {
        const int i = accs_.index_of_num(num);
        return i >= 0 && accs_.spec(i).env == env;
    }

    // Validates an optional `?acct=` query token against the session mode.
    // Returns false after writing the HTTP error so callers can return early.
    bool query_acct(const char* query, uint8_t env, uint32_t& num, pitlane::HttpResp& resp) noexcept {
        num = 0;
        if (!query) return true;
        char tok[24]{};
        if (!trading_ops::query_str(query, "acct", tok, sizeof tok) || !tok[0]) return true;
        const uint32_t n = accs_.resolve(tok);
        const int idx = n ? accs_.index_of_num(n) : -1;
        if (idx < 0) {
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":1,\"msg\":\"unknown acct\"}");
            resp.json(400, json_, static_cast<uint32_t>(o.n));
            return false;
        }
        if (accs_.spec(idx).env != env) {
            (void)mode_denied(resp, "account not in this mode");
            return false;
        }
        num = n;
        return true;
    }

    static uint8_t sess_env(const pitlane::OpsSession& s) noexcept {
        return s.mode ? pitlane::kEnvLive : pitlane::kEnvTest;
    }

    bool mode_denied(pitlane::HttpResp& resp, const char* what) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":8,\"msg\":\"mode mismatch: %s\"}", what ? what : "target");
        resp.json(409, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    // Resolves the funding account for an order request. Missing -> first
    // account of the session's mode; a cross-mode account is rejected.
    uint32_t order_acct(const pitlane::OpsSession& s, const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        const uint8_t env = sess_env(s);
        char tok[24]{};
        uint32_t a = 0;
        if (trading_ops::key_str(req.body, req.body_len, "acct", tok, sizeof tok)) a = accs_.resolve(tok);
        if (a == 0) {
            for (int i = 0; i < accs_.count(); ++i) {
                if (accs_.spec(i).env == env) {
                    a = accs_.spec(i).num;
                    break;
                }
            }
        }
        if (a == 0 || !acct_env_ok(a, env)) {
            mode_denied(resp, "account not in this mode");
            return 0;
        }
        return a;
    }

    // Resolves the account named in a book request, defaulting to the first
    // account of the session mode. Zero means the request does not fit.
    uint32_t body_acct(const pitlane::HttpReq& req, uint8_t env) noexcept {
        char tok[24]{};
        uint32_t num = 0;
        if (trading_ops::key_str(req.body, req.body_len, "acct", tok, sizeof tok)) num = accs_.resolve(tok);
        if (num == 0) {
            for (int i = 0; i < accs_.count(); ++i) {
                if (accs_.spec(i).env == env) {
                    num = accs_.spec(i).num;
                    break;
                }
            }
        }
        if (num == 0 || !acct_env_ok(num, env)) return 0;
        return num;
    }

    bool write_clear_csv(uint8_t env, char* out, int cap) noexcept {
        char dir[512];
        trading_ops::conf_sibling(conf_path_, "", dir, sizeof dir);
        std::time_t t = std::time(nullptr);
        std::tm tm{};
        localtime_r(&t, &tm);
        char path[640];
        std::snprintf(path, sizeof path, "%sclear-%04d%02d%02d-%s.csv", dir, tm.tm_year + 1900, tm.tm_mon + 1,
                      tm.tm_mday, pitlane::acc_env_name(env));
        std::FILE* f = std::fopen(path, "w");
        if (!f) return false;
        std::fprintf(f,
                     "mode,acct,id,row,name,ccy,long,short,long_today,long_yday,short_today,short_yday,"
                     "avg_long,avg_short,realized,realized_settle,unrealized,unrealized_settle,fees,margin,mv,"
                     "commission,stamp,trades,turnover,equity,equity_settle,available,cash_balance,today_pnl,"
                     "unit_nav\n");
        for (int i = 0; i < accs_.count() && i < 8; ++i) {
            if (accs_.spec(i).env != env) continue;
            pitlane::ClearingReport rep{};
            if (!clear_board_[i].read(rep)) continue;
            std::fprintf(f,
                         "%u,%u,%s,TOTAL,0,%s,%lld,%lld,0,0,0,0,0,0,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,"
                         "%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld\n",
                         static_cast<unsigned>(env), static_cast<unsigned>(rep.acct), accs_.spec(i).id,
                         accs_.spec(i).ccy, static_cast<long long>(rep.sum_long()),
                         static_cast<long long>(rep.sum_short()), static_cast<long long>(rep.realized),
                         static_cast<long long>(rep.realized_settle), static_cast<long long>(rep.unrealized),
                         static_cast<long long>(rep.unrealized_settle), static_cast<long long>(rep.fees),
                         static_cast<long long>(rep.margin), static_cast<long long>(rep.market_value),
                         static_cast<long long>(rep.commission), static_cast<long long>(rep.stamp),
                         static_cast<long long>(rep.trades), static_cast<long long>(rep.turnover),
                         static_cast<long long>(rep.equity), static_cast<long long>(rep.equity_settle),
                         static_cast<long long>(rep.available), static_cast<long long>(rep.cash_balance),
                         static_cast<long long>(rep.today_pnl), static_cast<long long>(rep.unit_nav));
            for (int r = 0; r < rep.rows; ++r) {
                const pitlane::ClearingRow& row = rep.row[r];
                const pitlane::InstrSpec* ins = instr_.by_name(row.name);
                const int64_t pnl = row.realized + row.unrealized - row.fees;
                std::fprintf(f,
                             "%u,%u,%s,NAME,%u,%s,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,"
                             "%lld,%lld,%lld,%lld,%lld,%lld,%lld,0,0,0,0,%lld,0\n",
                             static_cast<unsigned>(env), static_cast<unsigned>(rep.acct), accs_.spec(i).id,
                             static_cast<unsigned>(row.name), ins ? ins->ccy : "",
                             static_cast<long long>(row.long_qty), static_cast<long long>(row.short_qty),
                             static_cast<long long>(row.long_today), static_cast<long long>(row.long_yday),
                             static_cast<long long>(row.short_today), static_cast<long long>(row.short_yday),
                             static_cast<long long>(row.avg_long), static_cast<long long>(row.avg_short),
                             static_cast<long long>(row.realized), static_cast<long long>(row.realized_settle),
                             static_cast<long long>(row.unrealized), static_cast<long long>(row.unrealized_settle),
                             static_cast<long long>(row.fees), static_cast<long long>(row.margin),
                             static_cast<long long>(row.market_value), static_cast<long long>(row.commission),
                             static_cast<long long>(row.stamp), static_cast<long long>(row.trades),
                             static_cast<long long>(row.turnover), static_cast<long long>(pnl));
            }
        }
        std::fclose(f);
        std::snprintf(out, static_cast<std::size_t>(cap), "%s", path);
        return true;
    }

    // ---- 行情十档、逐笔与逐跳延迟 ---------------------------------------

    void render_market() noexcept {
        pitlane::MarketSnap s{};
        const bool ok = market_live_ && market_live_->read(s);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"available\":%u,\"live_seq\":%llu,\"stamp_us\":%lld,\"decoded\":%llu,"
              "\"decode_err\":%llu,\"prints\":%llu,\"books\":%u,\"stale\":%llu,\"crossed\":%llu,"
              "\"rebuilds\":%llu,\"fan_sinks\":%u",
              ok ? 1u : 0u, static_cast<unsigned long long>(s.seq), static_cast<long long>(s.stamp_us),
              static_cast<unsigned long long>(s.decoded), static_cast<unsigned long long>(s.decode_err),
              static_cast<unsigned long long>(s.prints), static_cast<unsigned>(s.books),
              static_cast<unsigned long long>(s.stale), static_cast<unsigned long long>(s.crossed),
              static_cast<unsigned long long>(s.rebuilds), static_cast<unsigned>(s.fan_sinks));
        o.add(",\"book\":[");
        bool first = true;
        if (ok) {
            for (int i = 0; i < pitlane::kMarketBooks; ++i) {
                const pitlane::MarketBook& b = s.book[i];
                if (b.name == 0) continue;
                if (!first) o.add(",");
                first = false;
                o.add("{\"name\":%u,\"status\":%u,\"event\":%u,\"levels\":%u,\"exch_us\":%lld,"
                      "\"last\":%lld,\"upper\":%lld,\"lower\":%lld,\"imbalance_ppm\":%d,"
                      "\"snaps\":%llu,\"updates\":%llu,\"rebuilds\":%llu,\"stale\":%llu,\"crossed\":%llu",
                      static_cast<unsigned>(b.name), static_cast<unsigned>(b.status),
                      static_cast<unsigned>(b.event), static_cast<unsigned>(b.levels),
                      static_cast<long long>(b.exch_us), static_cast<long long>(b.last_px),
                      static_cast<long long>(b.upper_limit), static_cast<long long>(b.lower_limit),
                      static_cast<int>(b.imbalance_ppm), static_cast<unsigned long long>(b.snaps),
                      static_cast<unsigned long long>(b.updates), static_cast<unsigned long long>(b.rebuilds),
                      static_cast<unsigned long long>(b.stale), static_cast<unsigned long long>(b.crossed));
                o.add(",\"bid\":[");
                for (int k = 0; k < pitlane::kMarketDepth; ++k) {
                    if (k) o.add(",");
                    o.add("[%lld,%lld]", static_cast<long long>(b.bid[k].px),
                          static_cast<long long>(b.bid[k].qty));
                }
                o.add("],\"ask\":[");
                for (int k = 0; k < pitlane::kMarketDepth; ++k) {
                    if (k) o.add(",");
                    o.add("[%lld,%lld]", static_cast<long long>(b.ask[k].px),
                          static_cast<long long>(b.ask[k].qty));
                }
                o.add("]}");
            }
        }
        o.add("],\"ticks\":[");
        if (ok) {
            for (uint32_t i = 0; i < s.print_n; ++i) {
                const pitlane::MarketPrint& p = s.print[i];
                if (i) o.add(",");
                o.add("{\"name\":%u,\"aggressor\":%u,\"exch_us\":%lld,\"px\":%lld,\"qty\":%lld,\"volume\":%lld}",
                      static_cast<unsigned>(p.name), static_cast<unsigned>(p.aggressor),
                      static_cast<long long>(p.exch_us), static_cast<long long>(p.px),
                      static_cast<long long>(p.qty), static_cast<long long>(p.volume));
            }
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_hops() noexcept {
        static const pitlane::HopLedger kEmpty{};
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"scale_on\":%u,", scale_ok_ ? 1u : 0u);
        hop_json(o, "md", md_hops_ ? *md_hops_ : kEmpty);
        o.add(",");
        hop_json(o, "ops", hops_);
        o.add("}");
        json_len_ = o.n;
    }

    // 当前画像与基线对比。正 delta 表示比基线慢，超过 tolerance 记为回归。
    void render_baseline(int64_t tolerance_ppm) noexcept {
        pitlane::PerfBaseline cur;
        collect_perf(cur);
        pitlane::PerfDiff diff[pitlane::kPerfRows]{};
        const int bad = base_.compare(cur, tolerance_ppm, diff, pitlane::kPerfRows);
        int written = base_.count();
        for (int i = 0; i < cur.count(); ++i) {
            if (base_.find(cur.at(i).name) < 0) ++written;
        }
        if (written > pitlane::kPerfRows) written = pitlane::kPerfRows;
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"rev\":\"%s\",\"base_rows\":%d,\"cur_rows\":%d,\"tolerance_ppm\":%lld,"
              "\"regressed\":%d,\"diffs\":[",
              baseline_rev_, base_.count(), cur.count(), static_cast<long long>(tolerance_ppm), bad);
        for (int i = 0; i < written; ++i) {
            if (i) o.add(",");
            o.add("{\"name\":\"%s\",\"base_p99\":%llu,\"cur_p99\":%llu,\"delta_ppm\":%lld,"
                  "\"regressed\":%u,\"missing\":%u}",
                  diff[i].name, static_cast<unsigned long long>(diff[i].base_p99),
                  static_cast<unsigned long long>(diff[i].cur_p99), static_cast<long long>(diff[i].delta_ppm),
                  static_cast<unsigned>(diff[i].regressed), static_cast<unsigned>(diff[i].missing));
        }
        o.add("],\"current\":[");
        for (int i = 0; i < cur.count(); ++i) {
            const pitlane::PerfLine& l = cur.at(i);
            if (i) o.add(",");
            o.add("{\"name\":\"%s\",\"n\":%llu,\"p50\":%llu,\"p99\":%llu,\"max\":%llu}", l.name,
                  static_cast<unsigned long long>(l.n), static_cast<unsigned long long>(l.p50),
                  static_cast<unsigned long long>(l.p99), static_cast<unsigned long long>(l.max));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // One process, same stage fields as /api/perf/hops.
    static void proc_json(Out& o, const char* name, int64_t stamp_us, const pitlane::HopLedger& led) noexcept {
        o.add("{\"name\":\"");
        json_escape(o, name, static_cast<int>(std::strlen(name)));
        o.add("\",\"stamp_us\":%lld,\"stages\":[", static_cast<long long>(stamp_us));
        bool first = true;
        for (int i = 0; i < pitlane::kHopStages; ++i) {
            pitlane::HopStageReport r{};
            if (!led.report(static_cast<uint8_t>(i), r) || r.n == 0) continue;
            if (!first) o.add(",");
            first = false;
            o.add("{\"stage\":\"%s\",\"n\":%llu,\"min_ns\":%llu,\"p50_ns\":%llu,\"p99_ns\":%llu,"
                  "\"max_ns\":%llu,\"over\":%llu}",
                  pitlane::hop_name(static_cast<uint8_t>(i)), static_cast<unsigned long long>(r.n),
                  static_cast<unsigned long long>(r.min_ns), static_cast<unsigned long long>(r.p50_ns),
                  static_cast<unsigned long long>(r.p99_ns), static_cast<unsigned long long>(r.max_ns),
                  static_cast<unsigned long long>(r.over));
        }
        o.add("]");
        pitlane::HopStageReport t{};
        if (led.report_total(t) && t.n > 0) {
            o.add(",\"total\":{\"n\":%llu,\"min_ns\":%llu,\"p50_ns\":%llu,\"p99_ns\":%llu,\"max_ns\":%llu,"
                  "\"over\":%llu}",
                  static_cast<unsigned long long>(t.n), static_cast<unsigned long long>(t.min_ns),
                  static_cast<unsigned long long>(t.p50_ns), static_cast<unsigned long long>(t.p99_ns),
                  static_cast<unsigned long long>(t.max_ns), static_cast<unsigned long long>(t.over));
        } else {
            o.add(",\"total\":null");
        }
        o.add("}");
    }

    // engine is this process. md is the in-process feed when there is no shared
    // block; otherwise the market-data process publishes its own named slot.
    // Trading gateways and strategy processes publish into the shared block.
    void render_procs() noexcept {
        char seen[24][24]{};
        int nseen = 0;
        auto take = [&](const char* name) -> bool {
            if (!name || !name[0]) return false;
            for (int i = 0; i < nseen; ++i) {
                if (std::strncmp(seen[i], name, sizeof seen[i]) == 0) return false;
            }
            if (nseen >= 24) return false;
            std::snprintf(seen[nseen], sizeof seen[nseen], "%s", name);
            ++nseen;
            return true;
        };
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"procs\":[");
        bool first = true;
        auto emit = [&](const char* name, int64_t stamp, const pitlane::HopLedger* led) {
            if (!led || !take(name)) return;
            if (!first) o.add(",");
            first = false;
            proc_json(o, name, stamp, *led);
        };
        emit("engine", 0, &hops_);
        if (!cluster_share_) emit("md", 0, md_hops_);
        for (int i = 0; i < n_extra_; ++i) emit(extra_name_[i], 0, extra_hops_[i]);
        if (cluster_share_) {
            for (int i = 0; i < trading_mp::kProcHopCap; ++i) {
                trading_mp::ProcHopView view{};
                if (!trading_mp::mp_proc_hop_load(cluster_share_->proc_hop[i], view)) continue;
                emit(view.name, view.stamp_us, &view.hops);
            }
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // ---- 席位、日志、灰度、回放 -----------------------------------------

    void sync_gateway_seats() noexcept {
        for (int i = 0; i < gw_.count(); ++i) {
            const uint32_t sid = static_cast<uint32_t>(i + 1);
            if (sid > pitlane::SeatRegistry::kSeats || seats_.find(sid) < 0) continue;
            const uint8_t st = effective_state(i);
            const uint8_t on = (st == pitlane::kGwRunning || st == pitlane::kGwStarting) ? 1 : 0;
            if (seat_gw_on_[sid] == on) continue;
            seat_gw_on_[sid] = on;
            if (on) (void)seats_.start(sid, now_us());
            else (void)seats_.stop(sid);
        }
    }

    void render_seats() noexcept {
        sync_gateway_seats();
        seats_.tick_window();
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"n\":%d,\"seats\":[", seats_.count());
        for (int i = 0; i < seats_.count(); ++i) {
            const pitlane::SeatRow& s = seats_.at(i);
            if (i) o.add(",");
            o.add("{\"id\":%u,\"name\":\"%s\",\"broker\":\"%s\",\"exchange\":\"%s\",\"channel\":\"%s\","
                  "\"state\":\"%s\",\"enabled\":%u,\"orders\":%llu,\"rejects\":%llu,\"reconnects\":%llu,"
                  "\"window\":%d,\"last_us\":%lld}",
                  static_cast<unsigned>(s.spec.id), s.spec.name, s.spec.broker, s.spec.exchange,
                  s.spec.channel, pitlane::seat_state_name(s.state), static_cast<unsigned>(s.spec.enabled),
                  static_cast<unsigned long long>(s.orders), static_cast<unsigned long long>(s.rejects),
                  static_cast<unsigned long long>(s.reconnects), static_cast<int>(s.window_orders),
                  static_cast<long long>(s.last_us));
        }
        o.add("],\"channels\":[");
        for (int c = 0; c < seats_.channels(); ++c) {
            if (c) o.add(",");
            o.add("{\"name\":\"%s\",\"seats\":%d}", seats_.channel_name(c), seats_.channel_seats(c));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_logs(const char* q, int64_t since_us, uint8_t min_level, uint8_t kind, int limit) noexcept {
        log_alarms();
        if (limit <= 0) limit = 50;
        if (limit > 200) limit = 200;
        static pitlane::LogLine rows[200];
        const int n = logs_.search(q, since_us, min_level, kind, rows, limit);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"n\":%d,\"lines\":[", n);
        for (int i = 0; i < n; ++i) {
            const pitlane::LogLine& l = rows[i];
            if (i) o.add(",");
            o.add("{\"seq\":%llu,\"ts_us\":%lld,\"level\":\"%s\",\"kind\":\"%s\",\"text\":\"",
                  static_cast<unsigned long long>(l.seq), static_cast<long long>(l.ts_us),
                  pitlane::log_level_name(l.level), pitlane::log_kind_name(l.kind));
            json_escape(o, l.text, l.len);
            o.add("\"}");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_canary() noexcept {
        const pitlane::CanaryReport r = canary_.report();
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"state\":\"%s\",\"gate_ok\":%u,\"routed\":%llu,\"ok\":%llu,\"rejects\":%llu,"
              "\"reject_ppm\":%d,\"avg_slip\":%lld,\"plan\":{\"id\":%u,\"version\":\"%s\",\"pct_ppm\":%d,"
              "\"min_samples\":%d,\"max_reject_ppm\":%d,\"max_slip\":%lld}}",
              pitlane::canary_state_name(r.state), static_cast<unsigned>(r.gate_ok),
              static_cast<unsigned long long>(r.routed), static_cast<unsigned long long>(r.ok),
              static_cast<unsigned long long>(r.rejects), static_cast<int>(r.reject_ppm),
              static_cast<long long>(r.avg_slip), static_cast<unsigned>(canary_plan_.id),
              canary_plan_.version, static_cast<int>(canary_plan_.pct_ppm),
              static_cast<int>(canary_plan_.min_samples), static_cast<int>(canary_plan_.max_reject_ppm),
              static_cast<long long>(canary_plan_.max_slip));
        json_len_ = o.n;
    }

    // 回放游标指向的行情。没有录制的序列时返回空数组。
    void render_replay(int64_t at_us, int limit) noexcept {
        int64_t cursor = replay_.report().cursor_us;
        (void)replay_.advance(now_us(), cursor);
        if (at_us <= 0) at_us = cursor;
        const pitlane::ReplayReport r = replay_.report();
        if (limit <= 0) limit = 20;
        if (limit > 100) limit = 100;
        pitlane::SeriesRing<2048>* ring = series_.find(1);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"state\":\"%s\",\"from_us\":%lld,\"to_us\":%lld,\"cursor_us\":%lld,"
              "\"speed_ppm\":%lld,\"progress_ppm\":%d,\"frames\":%llu,\"at_us\":%lld,\"ticks\":[",
              pitlane::replay_state_name(r.state), static_cast<long long>(r.from_us),
              static_cast<long long>(r.to_us), static_cast<long long>(r.cursor_us),
              static_cast<long long>(r.speed_ppm), static_cast<int>(r.progress_ppm),
              static_cast<unsigned long long>(r.frames), static_cast<long long>(at_us));
        int n = 0;
        if (ring) {
            const int total = ring->size();
            int start = 0;
            while (start < total && ring->at(start).ts_us < at_us) ++start;
            for (int i = start; i < total && n < limit; ++i, ++n) {
                const pitlane::SeriesTick t = ring->at(i);
                if (n) o.add(",");
                o.add("{\"ts_us\":%lld,\"bid\":%lld,\"ask\":%lld,\"px\":%lld}", static_cast<long long>(t.ts_us),
                      static_cast<long long>(t.bid), static_cast<long long>(t.ask),
                      static_cast<long long>(t.last));
            }
        }
        o.add("]}");
        json_len_ = o.n;
    }

    bool post_seat(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char action[12]{};
        int64_t id = 0;
        (void)trading_ops::query_str(req.query, "action", action, sizeof action);
        (void)trading_ops::query_i64(req.query, "id", id);
        bool ok = false;
        if (std::strcmp(action, "start") == 0) ok = seats_.start(static_cast<uint32_t>(id), now_us());
        else if (std::strcmp(action, "stop") == 0) ok = seats_.stop(static_cast<uint32_t>(id));
        else if (std::strcmp(action, "fault") == 0) ok = seats_.fault(static_cast<uint32_t>(id), now_us());
        char line[96];
        std::snprintf(line, sizeof line, "seat %lld %s %s", static_cast<long long>(id), action,
                      ok ? "ok" : "rejected");
        logs_.add(now_us(), ok ? pitlane::kLogInfo : pitlane::kLogWarn, pitlane::kLogOps, line);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":%d}", ok ? 0 : 1);
        resp.json(ok ? 200 : 409, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    bool post_canary(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char action[12]{};
        char version[16]{};
        (void)trading_ops::query_str(req.query, "action", action, sizeof action);
        (void)trading_ops::query_str(req.query, "version", version, sizeof version);
        int64_t id = 1;
        int64_t pct = 100000;
        int64_t min_samples = 100;
        int64_t max_reject = 50000;
        int64_t max_slip = 1;
        (void)trading_ops::query_i64(req.query, "id", id);
        (void)trading_ops::query_i64(req.query, "pct_ppm", pct);
        (void)trading_ops::query_i64(req.query, "min_samples", min_samples);
        (void)trading_ops::query_i64(req.query, "max_reject_ppm", max_reject);
        (void)trading_ops::query_i64(req.query, "max_slip", max_slip);
        bool ok = false;
        if (std::strcmp(action, "plan") == 0) {
            pitlane::CanaryPlan p{};
            p.id = static_cast<uint32_t>(id);
            std::snprintf(p.version, sizeof p.version, "%s", version[0] ? version : "v1");
            p.pct_ppm = static_cast<int32_t>(pct);
            p.min_samples = static_cast<int32_t>(min_samples);
            p.max_reject_ppm = static_cast<int32_t>(max_reject);
            p.max_slip = max_slip;
            ok = canary_.plan(p);
            if (ok) canary_plan_ = canary_.config();
        } else if (std::strcmp(action, "promote") == 0) {
            ok = canary_.promote();
        } else if (std::strcmp(action, "rollback") == 0) {
            ok = canary_.rollback();
        }
        char line[112];
        std::snprintf(line, sizeof line, "canary %s id=%lld %s", action, static_cast<long long>(id),
                      ok ? "ok" : "rejected");
        logs_.add(now_us(), ok ? pitlane::kLogInfo : pitlane::kLogWarn, pitlane::kLogOps, line);
        const pitlane::CanaryReport r = canary_.report();
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":%d,\"state\":\"%s\",\"gate_ok\":%u}", ok ? 0 : 1,
              pitlane::canary_state_name(r.state), static_cast<unsigned>(r.gate_ok));
        resp.json(ok ? 200 : 409, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    // 回放控制只由 HTTP 线程改写；游标推进也在读取时完成，交易线程完全不碰。
    bool post_replay(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char action[12]{};
        (void)trading_ops::query_str(req.query, "action", action, sizeof action);
        int64_t from = 0;
        int64_t to = 0;
        int64_t at = 0;
        int64_t speed = 1000000;
        int64_t frames = 1;
        (void)trading_ops::query_i64(req.query, "from_us", from);
        (void)trading_ops::query_i64(req.query, "to_us", to);
        (void)trading_ops::query_i64(req.query, "at_us", at);
        (void)trading_ops::query_i64(req.query, "speed_ppm", speed);
        (void)trading_ops::query_i64(req.query, "delta_us", frames);
        const int64_t now = now_us();
        bool ok = false;
        if (std::strcmp(action, "load") == 0) {
            pitlane::SeriesRing<2048>* ring = series_.find(1);
            if (ring && ring->size() > 0) {
                if (from == 0) from = ring->at(0).ts_us;
                if (to == 0) to = ring->at(ring->size() - 1).ts_us;
            }
            if (to <= from) to = from + 1;
            replay_.load(from, to, speed);
            ok = true;
        } else if (std::strcmp(action, "play") == 0) {
            ok = replay_.play(now);
        } else if (std::strcmp(action, "pause") == 0) {
            ok = replay_.pause();
        } else if (std::strcmp(action, "stop") == 0) {
            ok = replay_.stop();
        } else if (std::strcmp(action, "seek") == 0) {
            ok = replay_.seek(at, now);
        } else if (std::strcmp(action, "step") == 0) {
            ok = replay_.step(frames);
        } else if (std::strcmp(action, "speed") == 0) {
            ok = replay_.set_speed(speed);
        }
        char line[112];
        std::snprintf(line, sizeof line, "replay %s %s", action, ok ? "ok" : "rejected");
        logs_.add(now, ok ? pitlane::kLogInfo : pitlane::kLogWarn, pitlane::kLogMarket, line);
        const pitlane::ReplayReport r = replay_.report();
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":%d,\"state\":\"%s\",\"cursor_us\":%lld,\"progress_ppm\":%d}", ok ? 0 : 1,
              pitlane::replay_state_name(r.state), static_cast<long long>(r.cursor_us),
              static_cast<int>(r.progress_ppm));
        resp.json(ok ? 200 : 409, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    // Submits one command and waits briefly for the control plane. Returns
    // false when the channel is full; the caller renders the response.
    bool send(const pitlane::OpsCommand& cmd, pitlane::OpsResult& r, bool& pending,
              const pitlane::OpsSession* sess = nullptr) noexcept {
        pitlane::OpsCommand c = cmd;
        c.seq = ch_.alloc_seq();
        c.id = c.id ? c.id : c.seq;
        // Record the operator and a short request digest before the command
        // leaves, so the events view can join them onto the audit row by seq.
        char digest[64]{};
        command_digest(c, digest, sizeof digest);
        note_who(c.seq, sess ? sess->user : "", digest, c.target);
        const bool canary = canary_.pick(c.seq);
        const int seat = pick_seat(now_us());
        if (!ch_.submit(c)) return false;
        for (int i = 0; i < 100; ++i) {
            if (ch_.result(c.seq, r)) {
                canary_.note(canary, r.code == 0, 0);
                if (seat >= 0) seats_.note_order(seat, r.code == 0, now_us());
                log_command(c, r);
                pending = false;
                return true;
            }
            timespec ts{0, 2000000};
            nanosleep(&ts, nullptr);
        }
        r.seq = c.seq;
        r.id = c.id;
        canary_.note(canary, false, 0);
        if (seat >= 0) seats_.note_order(seat, false, now_us());
        log_command(c, r);
        pending = true;
        return true;
    }

    bool post(const pitlane::OpsCommand& cmd, pitlane::HttpResp& resp,
              const pitlane::OpsSession* sess = nullptr) noexcept {
        pitlane::OpsResult r{};
        bool pending = false;
        if (!send(cmd, r, pending, sess)) {
            static const char kBusy[] = "{\"code\":4,\"msg\":\"busy\"}";
            resp.json(503, kBusy, sizeof kBusy - 1);
            return true;
        }
        if (cmd.kind == static_cast<uint8_t>(pitlane::OpsKind::RiskLimits) && risk_path_[0])
            (void)trading_ops::save_risk_limits(risk_path_, cmd.limits);
        render_result(r, pending);
        resp.json(pending ? 202 : 200, json_, static_cast<uint32_t>(json_len_));
        return true;
    }

    void log_command(const pitlane::OpsCommand& c, const pitlane::OpsResult& r) noexcept {
        char line[pitlane::LogIndex::kText];
        std::snprintf(line, sizeof line, "cmd kind=%u name=%u qty=%lld rc=%d%s%s", static_cast<unsigned>(c.kind),
                      static_cast<unsigned>(c.name), static_cast<long long>(c.qty), static_cast<int>(r.code),
                      r.code ? " " : "", r.code ? r.msg : "accepted");
        const uint8_t kind = c.kind == static_cast<uint8_t>(pitlane::OpsKind::Direct) ||
                                     c.kind == static_cast<uint8_t>(pitlane::OpsKind::Basket) ||
                                     c.kind == static_cast<uint8_t>(pitlane::OpsKind::Algo)
                                 ? pitlane::kLogOrder
                                 : pitlane::kLogOps;
        logs_.add(now_us(), r.code == 0 ? pitlane::kLogInfo : pitlane::kLogWarn, kind, line);
    }

    bool handle(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        const int64_t now = now_us();
        sessions_.gc(now);

        if (std::strcmp(req.path, "/api/health") == 0) {
            static const char kOk[] = "{\"ok\":1}";
            resp.json(200, kOk, sizeof kOk - 1);
            return true;
        }
        if (std::strcmp(req.path, "/api/login") == 0) {
            if (std::strcmp(req.method, "POST") != 0) return method_denied(resp);
            return do_login(req, resp, now);
        }
        if (std::strncmp(req.path, "/api/", 5) != 0) return false;

        char token[65];
        const int sidx = pitlane::ops_token_from(req.auth, req.cookie, token, sizeof token) ? sessions_.find(token, now)
                                                                                            : -1;
        if (sidx < 0) return unauthorized(resp);
        const pitlane::OpsSession& sess = sessions_.at(sidx);

        // Read the flag from the user record, not the session copy: a password
        // change during this session must unblock the same token immediately.
        const int muidx = users_.find(sess.user);
        const bool pending_change = muidx >= 0 && users_.at(muidx).must_change;
        if (pending_change && !must_change_allowed(req)) {
            static const char kPending[] = "{\"code\":8,\"msg\":\"password change required\"}";
            resp.json(403, kPending, sizeof kPending - 1);
            return true;
        }

        if (handle_session(sess, token, req, resp)) return true;
        if (handle_federation(sess, req, resp)) return true;
        if (handle_ops(sess, req, resp)) return true;
        if (handle_market(sess, req, resp)) return true;

        if (std::strcmp(req.method, "POST") != 0) return method_denied(resp);

        if (handle_clear(sess, req, resp)) return true;
        if (handle_admin(sess, req, resp)) return true;
        return handle_trade(sess, req, resp);
    }

    // ---- multi-system console federation -----------------------------------
    void load_federation_conf() noexcept {
        fed_systems_.clear();
        if (!fed_path_[0]) return;
        if (trading_ops::load_federation_conf(fed_path_, fed_systems_)) {
            std::printf("[ops] systems.conf %s: %zu remote system(s)\n", fed_path_, fed_systems_.size());
        }
    }

    trading_ops::FedSystem* find_fed(const char* id, std::size_t len) noexcept {
        for (auto& s : fed_systems_) {
            if (s.id.size() == len && std::memcmp(s.id.data(), id, len) == 0) return &s;
        }
        return nullptr;
    }

    bool fed_ensure_token(trading_ops::FedSystem& s) noexcept {
        if (!s.token.empty()) return true;
        if (s.user.empty()) return false;
        std::string body = std::string("{\"user\":\"") + trading_ops::fed_json_escape(s.user) +
                           "\",\"password\":\"" + trading_ops::fed_json_escape(s.password) +
                           "\",\"mode\":\"" + s.env + "\"}";
        const auto lr = trading_ops::fed_http_request(s, "POST", "/api/login", "", body, "", "application/json");
        if (lr.status != 200) return false;
        const std::string tok = trading_ops::fed_json_string(lr.body, "token");
        if (tok.empty()) return false;
        s.token = tok;
        return true;
    }

    bool handle_federation(const pitlane::OpsSession& sess, const pitlane::HttpReq& req,
                           pitlane::HttpResp& resp) noexcept {
        if (std::strcmp(req.path, "/api/federation/systems") == 0) {
            if (std::strcmp(req.method, "GET") != 0) return method_denied(resp);
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            std::string out = "{\"code\":0,\"msg\":\"ok\",\"local\":{\"id\":\"local\",\"name\":\"本机\",\"env\":";
            const bool live = !paper_;
            out += live ? "\"live\"" : "\"test\"";
            out += "},\"systems\":[";
            for (std::size_t i = 0; i < fed_systems_.size(); ++i) {
                const auto& s = fed_systems_[i];
                if (i) out += ",";
                out += "{\"id\":\"" + trading_ops::fed_json_escape(s.id) + "\",\"name\":\"" +
                       trading_ops::fed_json_escape(s.name) + "\",\"url\":\"" +
                       trading_ops::fed_json_escape(s.url) + "\",\"env\":\"" +
                       trading_ops::fed_json_escape(s.env) + "\"}";
            }
            out += "]}";
            fed_resp_buf_ = out;
            resp.json(200, fed_resp_buf_.data(), static_cast<uint32_t>(fed_resp_buf_.size()));
            return true;
        }
        if (std::strcmp(req.path, "/api/federation/reload") == 0) {
            if (std::strcmp(req.method, "POST") != 0) return method_denied(resp);
            if (!allow(sess, pitlane::kPermGateway, resp)) return true;
            load_federation_conf();
            fed_resp_buf_ = "{\"code\":0,\"msg\":\"ok\",\"systems\":" +
                            std::to_string(static_cast<unsigned long long>(fed_systems_.size())) + "}";
            resp.json(200, fed_resp_buf_.data(), static_cast<uint32_t>(fed_resp_buf_.size()));
            return true;
        }
        if (std::strncmp(req.path, "/api/remote/", 12) != 0) return false;
        const char* p = req.path + 12;
        const char* slash = std::strchr(p, '/');
        if (!slash || slash == p) {
            fed_resp_buf_ = "{\"code\":9,\"msg\":\"remote system id required\"}";
            resp.json(400, fed_resp_buf_.data(), static_cast<uint32_t>(fed_resp_buf_.size()));
            return true;
        }
        const std::size_t idlen = static_cast<std::size_t>(slash - p);
        const char* rest = slash;
        const uint32_t need = trading_ops::fed_required_perm(req.method, rest, req.body, req.body_len);
        if (!allow(sess, need, resp)) return true;
        trading_ops::FedSystem* sys = find_fed(p, idlen);
        if (!sys) {
            fed_resp_buf_ = "{\"code\":9,\"msg\":\"unknown remote system\"}";
            resp.json(404, fed_resp_buf_.data(), static_cast<uint32_t>(fed_resp_buf_.size()));
            return true;
        }
        if (!fed_ensure_token(*sys)) {
            fed_resp_buf_ = "{\"code\":9,\"msg\":\"remote system login failed\"}";
            resp.json(502, fed_resp_buf_.data(), static_cast<uint32_t>(fed_resp_buf_.size()));
            return true;
        }
        std::string body(req.body ? req.body : "", req.body ? req.body_len : 0);
        auto r = trading_ops::fed_http_request(*sys, req.method, rest, req.query ? req.query : "", body, sys->token,
                                               "application/json");
        if (r.status == 401 && !sys->configured_token && !sys->user.empty()) {
            sys->token.clear();
            if (fed_ensure_token(*sys)) {
                r = trading_ops::fed_http_request(*sys, req.method, rest, req.query ? req.query : "", body, sys->token,
                                                  "application/json");
            }
        }
        if (!r.error.empty() || r.status <= 0) {
            fed_resp_buf_ = "{\"code\":9,\"msg\":\"remote request failed: " +
                            trading_ops::fed_json_escape(r.error.empty() ? "no response" : r.error) + "\"}";
            resp.json(502, fed_resp_buf_.data(), static_cast<uint32_t>(fed_resp_buf_.size()));
            return true;
        }
        fed_resp_buf_ = r.body.empty() ? "{}" : std::move(r.body);
        resp.json(r.status, fed_resp_buf_.data(), static_cast<uint32_t>(fed_resp_buf_.size()));
        return true;
    }

    bool handle_session(const pitlane::OpsSession& sess, const char* token, const pitlane::HttpReq& req,
                        pitlane::HttpResp& resp) noexcept {
        if (std::strcmp(req.path, "/api/me") == 0) {
            render_me(sess);
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/logout") == 0) {
            sessions_.drop(token);
            static const char kOk[] = "{\"code\":0,\"msg\":\"ok\"}";
            resp.json(200, kOk, sizeof kOk - 1);
            return true;
        }
        return false;
    }

    bool handle_ops(const pitlane::OpsSession& sess, const pitlane::HttpReq& req,
                    pitlane::HttpResp& resp) noexcept {
        if (std::strcmp(req.path, "/api/cluster") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            const uint32_t local_node = cluster_node_;
            const bool clustered = cluster_nodes_ > 1;
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"clustered\":%u,\"node\":%u,\"nodes\":%u,\"local_node\":%u,"
                  "\"roles_conf\":\"cluster_roles.conf\"}",
                  clustered ? 1u : 0u, static_cast<unsigned>(local_node),
                  static_cast<unsigned>(cluster_nodes_ > 0 ? cluster_nodes_ : 1),
                  static_cast<unsigned>(local_node));
            json_len_ = o.n;
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/system") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_system(sess_env(sess));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/tape/meta") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            return tape_meta(req, resp);
        }
        if (std::strcmp(req.path, "/api/tape/rows") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            return tape_rows(req, resp);
        }
        if (std::strcmp(req.path, "/api/tape/describe") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            return tape_describe(req, resp);
        }
        if (std::strcmp(req.path, "/api/research/factors") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_research_factors();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/jobs/history") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_jobs_history();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/research") == 0) {
            if (std::strcmp(req.method, "POST") == 0) {
                if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
                return post_research(req, resp);
            }
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_research();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/research/apply") == 0) {
            if (std::strcmp(req.method, "POST") != 0) return method_denied(resp);
            if (!allow(sess, pitlane::kPermGateway, resp)) return true;
            return apply_research(resp);
        }
        if (std::strcmp(req.path, "/api/backtest") == 0) {
            if (std::strcmp(req.method, "POST") == 0) {
                if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
                return post_backtest(req, resp);
            }
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_backtest();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/md-export") == 0) {
            if (std::strcmp(req.method, "POST") != 0) return method_denied(resp);
            if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
            return post_md_export(req, resp);
        }
        if (std::strcmp(req.path, "/api/strategies") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_strategies(sess_env(sess));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/strategy/series") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            char id[24]{};
            int64_t limit = 160;
            (void)trading_ops::query_str(req.query, "id", id, sizeof id);
            (void)trading_ops::query_i64(req.query, "limit", limit);
            render_strategy_series(sess_env(sess), id, static_cast<int>(limit));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/pair") == 0) {
            if (std::strcmp(req.method, "POST") == 0) {
                if (!allow(sess, pitlane::kPermTrade, resp)) return true;
                return post_pair(req, resp);
            }
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_pair(sess_env(sess));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/credit") == 0) {
            if (std::strcmp(req.method, "POST") == 0) {
                if (!allow(sess, pitlane::kPermRiskControl, resp)) return true;
                return post_credit(req, resp);
            }
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_credit(sess_env(sess));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/borrow") == 0) {
            if (std::strcmp(req.method, "POST") == 0) {
                if (!allow(sess, pitlane::kPermRiskControl, resp)) return true;
                return post_borrow(req, resp);
            }
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_borrow(sess_env(sess));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/strategy") == 0) {
            if (std::strcmp(req.method, "POST") != 0) return method_denied(resp);
            if (!allow(sess, pitlane::kPermTrade, resp)) return true;
            return post_strategy(req, resp, sess_env(sess));
        }
        if (std::strcmp(req.path, "/api/status") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            pitlane::StatusSnapshot s{};
            if (!read_snapshot(s)) {
                static const char kBusy[] = "{\"code\":5,\"msg\":\"snapshot busy\"}";
                resp.json(503, kBusy, sizeof kBusy - 1);
                return true;
            }
            render_status(s, sess_env(sess));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/events") == 0) {
            if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
            int64_t since = 0;
            (void)trading_ops::query_i64(req.query, "since", since);
            render_events(since);
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/market/book") == 0 || std::strcmp(req.path, "/api/market/prints") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_market();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/perf/hops") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_hops();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/perf/baseline") == 0) {
            if (std::strcmp(req.method, "POST") == 0) {
                if (!allow(sess, pitlane::kPermGateway, resp)) return true;
                collect_perf(base_);
                const bool ok = save_baseline();
                logs_.add(now_us(), ok ? pitlane::kLogInfo : pitlane::kLogError, pitlane::kLogPerf,
                          ok ? "perf baseline captured" : "perf baseline write failed");
                Out o{json_, kJsonCap, 0};
                o.add("{\"code\":%d,\"rows\":%d,\"path\":\"%s\"}", ok ? 0 : 1, base_.count(), base_path_);
                resp.json(ok ? 200 : 500, json_, static_cast<uint32_t>(o.n));
                return true;
            }
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            int64_t tol = 200000;
            (void)trading_ops::query_i64(req.query, "tolerance_ppm", tol);
            render_baseline(tol);
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/perf/procs") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_procs();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/ops/seats") == 0) {
            if (std::strcmp(req.method, "POST") == 0) {
                if (!allow(sess, pitlane::kPermGateway, resp)) return true;
                return post_seat(req, resp);
            }
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_seats();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/logs/search") == 0) {
            if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
            char q[64]{};
            char level[12]{};
            char kind[12]{};
            int64_t since = 0;
            int64_t limit = 50;
            (void)trading_ops::query_str(req.query, "q", q, sizeof q);
            (void)trading_ops::query_str(req.query, "level", level, sizeof level);
            (void)trading_ops::query_str(req.query, "kind", kind, sizeof kind);
            (void)trading_ops::query_i64(req.query, "since", since);
            (void)trading_ops::query_i64(req.query, "limit", limit);
            const int8_t lv = pitlane::log_level_id(level);
            const int8_t kd = pitlane::log_kind_id(kind);
            render_logs(q[0] ? q : nullptr, since,
                        lv < 0 ? static_cast<uint8_t>(pitlane::kLogDebug) : static_cast<uint8_t>(lv),
                        kd < 0 ? static_cast<uint8_t>(0xff) : static_cast<uint8_t>(kd), static_cast<int>(limit));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/canary") == 0) {
            if (std::strcmp(req.method, "POST") == 0) {
                if (!allow(sess, pitlane::kPermGateway, resp)) return true;
                return post_canary(req, resp);
            }
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_canary();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/replay") == 0) {
            if (std::strcmp(req.method, "POST") == 0) {
                if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
                return post_replay(req, resp);
            }
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            int64_t at = 0;
            int64_t limit = 20;
            (void)trading_ops::query_i64(req.query, "at", at);
            (void)trading_ops::query_i64(req.query, "limit", limit);
            render_replay(at, static_cast<int>(limit));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        return false;
    }

    bool handle_market(const pitlane::OpsSession& sess, const pitlane::HttpReq& req,
                       pitlane::HttpResp& resp) noexcept {
        if (std::strcmp(req.path, "/api/symbols") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_symbols();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/series") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            int64_t name = 1, tf_ms = 1000, limit = 240;
            (void)trading_ops::query_i64(req.query, "name", name);
            (void)trading_ops::query_i64(req.query, "tf_ms", tf_ms);
            (void)trading_ops::query_i64(req.query, "limit", limit);
            render_series(static_cast<uint32_t>(name), tf_ms * 1000, static_cast<int>(limit));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/ticks") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            int64_t name = 1, limit = 120;
            (void)trading_ops::query_i64(req.query, "name", name);
            (void)trading_ops::query_i64(req.query, "limit", limit);
            render_ticks(static_cast<uint32_t>(name), static_cast<int>(limit));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/depth") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            int64_t name = 0;
            (void)trading_ops::query_i64(req.query, "name", name);
            if (!render_depth(static_cast<uint32_t>(name))) {
                static const char kNone[] = "{\"code\":1,\"msg\":\"no depth for that instrument\"}";
                resp.json(404, kNone, sizeof(kNone) - 1);
            } else {
                resp.json(200, json_, static_cast<uint32_t>(json_len_));
            }
            return true;
        }
        if (std::strcmp(req.path, "/api/history") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            int64_t name = 1, since = 0, until = INT64_MAX, limit = 300;
            (void)trading_ops::query_i64(req.query, "name", name);
            (void)trading_ops::query_i64(req.query, "since_us", since);
            (void)trading_ops::query_i64(req.query, "until_us", until);
            (void)trading_ops::query_i64(req.query, "limit", limit);
            render_history(static_cast<uint32_t>(name), since, until, static_cast<int>(limit));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/gateways") == 0) {
            if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
            render_gateways(sess_env(sess));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/instruments/search") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            char q[96]{};
            (void)trading_ops::query_str(req.query, "q", q, sizeof q);
            int64_t limit = 20;
            (void)trading_ops::query_i64(req.query, "limit", limit);
            render_instrument_search(q, static_cast<int>(limit));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/instruments") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_instruments();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/exercise") == 0) {
            if (std::strcmp(req.method, "POST") == 0) {
                if (!allow(sess, pitlane::kPermTrade, resp)) return true;
                int64_t name = 0;
                int64_t qty = 0;
                if (!trading_ops::key_i64(req.body, req.body_len, "name", name) ||
                    !trading_ops::key_i64(req.body, req.body_len, "qty", qty) || name <= 0 || qty <= 0)
                    return bad(resp, "name/qty");
                char action[16]{};
                int64_t kind = 0;
                uint8_t mode = 1;
                if (trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action) && action[0]) {
                    if (std::strcmp(action, "abandon") == 0) mode = 2;
                    else if (std::strcmp(action, "exercise") == 0 || std::strcmp(action, "exec") == 0) mode = 1;
                    else return bad(resp, "action");
                } else if (trading_ops::key_i64(req.body, req.body_len, "kind", kind)) {
                    if (kind == 2) mode = 2;
                    else if (kind == 1) mode = 1;
                    else return bad(resp, "kind");
                }
                const uint32_t nm = static_cast<uint32_t>(name);
                const char* code = code_of(nm);
                if (!code || !code[0]) return bad(resp, "unknown instrument");
                const pitlane::CatalogEntry* ce = catalog_find(code);
                const pitlane::InstrSpec* is = instr_.by_name(nm);
                const bool is_opt =
                    pitlane::catalog_or_spec_is_option(ce, is && is->klass == pitlane::kInstrOption);
                if (!is_opt) return bad(resp, "not an option");
                int64_t hedge = 0;
                (void)trading_ops::key_i64(req.body, req.body_len, "hedge", hedge);
                if (hedge < 0 || hedge > 3) return bad(resp, "hedge");
                pitlane::OpsCommand c{};
                c.kind = static_cast<uint8_t>(pitlane::OpsKind::Exercise);
                c.mode = mode;
                c.env = sess_env(sess);
                c.name = nm;
                c.qty = qty;
                c.hedge = static_cast<uint8_t>(hedge);
                c.acct = order_acct(sess, req, resp);
                if (c.acct == 0) return true;
                return post(c, resp, &sess);
            }
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_exec_log(sess_env(sess));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/quotes") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            int64_t name = 0;
            (void)trading_ops::query_i64(req.query, "name", name);
            if (name > 0) {
                focus_req_.store(static_cast<uint32_t>(name), std::memory_order_release);
                focus_name_.store(static_cast<uint32_t>(name), std::memory_order_release);
            }
            render_quotes(name > 0 ? static_cast<uint32_t>(name) : 0);
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        // Session ladder for every configured profile plus the phase of the
        // requested instrument. The console polls this once a second: it drives
        // the header pill, the ticket banner, and the disabled send button.
        if (std::strcmp(req.path, "/api/session") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            int64_t name = 0;
            (void)trading_ops::query_i64(req.query, "name", name);
            render_sessions(static_cast<uint32_t>(name > 0 ? name : 0));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/ah") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_ah();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/accounts") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_accounts(sess_env(sess));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/risk/precheck") == 0) {
            if (!allow(sess, pitlane::kPermRiskView, resp)) return true;
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0");
            add_pre(o);
            o.add("}");
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (std::strcmp(req.path, "/api/risk/breaker") == 0) {
            if (!allow(sess, pitlane::kPermRiskView, resp)) return true;
            if (std::strcmp(req.method, "POST") == 0) {
                if (!allow(sess, pitlane::kPermRiskControl, resp)) return true;
                return post_breaker_conf(sess, req, resp);
            }
            if (std::strcmp(req.method, "GET") != 0) return method_denied(resp);
            render_breaker_conf(resp);
            return true;
        }
        if (std::strcmp(req.path, "/api/risk/limits") == 0 &&
            std::strcmp(req.method, "POST") != 0) {
            if (!allow(sess, pitlane::kPermRiskView, resp)) return true;
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0");
            add_rms(o);
            o.add("}");
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (std::strcmp(req.path, "/api/alarms") == 0) {
            if (!allow(sess, pitlane::kPermRiskView, resp)) return true;
            int64_t since = 0;
            (void)trading_ops::query_i64(req.query, "since", since);
            render_alarms(since, sess_env(sess));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        // Confirming an alarm clears it: `seq` acknowledges one, no `seq` clears
        // every alarm raised so far. A later alarm still raises normally, so this
        // is an acknowledgement and not a mute. The alarm board is written by the
        // trading thread with atomics, so the HTTP thread can clear it directly.
        if (std::strcmp(req.path, "/api/alarms/confirm") == 0) {
            if (!allow(sess, pitlane::kPermRiskControl, resp)) return true;
            int64_t seq = 0;
            if (trading_ops::key_i64(req.body, req.body_len, "seq", seq) && seq > 0) {
                if (!alarms_.confirm(seq)) return fail(resp, "unknown alarm");
            } else {
                (void)alarms_.clear_all();
            }
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"ok\",\"cleared_upto\":%lld,\"cursor\":%lld}",
                  static_cast<long long>(alarms_.cleared_upto()),
                  static_cast<long long>(alarms_.claimed()));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (std::strcmp(req.path, "/api/ledger") == 0) {
            if (!allow(sess, pitlane::kPermRiskView, resp)) return true;
            uint32_t want = 0;
            if (!query_acct(req.query, sess_env(sess), want, resp)) return true;
            render_ledger(req.query, sess_env(sess), want);
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/clearing") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            const uint8_t env = sess_env(sess);
            uint32_t want = 0;
            if (!query_acct(req.query, env, want, resp)) return true;
            if (req.query && std::strstr(req.query, "run=1")) {
                char path[640]{};
                if (!write_clear_csv(env, path, sizeof path)) return bad(resp, "cannot write snapshot");
                Out o{json_, kJsonCap, 0};
                o.add("{\"code\":0,\"msg\":\"snapshot written\",\"path\":\"%s\"}", path);
                resp.json(200, json_, static_cast<uint32_t>(o.n));
                return true;
            }
            if (req.query && std::strstr(req.query, "settle=1")) {
                // End-of-day: the snapshot carries the day's numbers, then open
                // lots are marked to the settlement price, today's lots become
                // yesterday's, and the daily counters restart.
                char path[640]{};
                if (!write_clear_csv(env, path, sizeof path)) return bad(resp, "cannot write snapshot");
                const int64_t now = now_us();
                settle_clearing(now, env);
                Out o{json_, kJsonCap, 0};
                o.add("{\"code\":0,\"msg\":\"day settled\",\"path\":\"%s\",\"settle_us\":%lld}", path,
                      static_cast<long long>(now));
                resp.json(200, json_, static_cast<uint32_t>(o.n));
                return true;
            }
            render_clearing(env, want);
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/clearing/pipeline") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            const bool run_now = req.query && std::strstr(req.query, "run=1");
            render_clear_pipeline(sess_env(sess), run_now);
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/clearing/trades") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            const uint8_t env = sess_env(sess);
            int64_t since = 0;
            (void)trading_ops::query_i64(req.query, "since", since);
            uint32_t want = 0;
            if (!query_acct(req.query, env, want, resp)) return true;
            render_clear_trades(env, want, since);
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/clearing/history") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            int64_t days = 8;
            (void)trading_ops::query_i64(req.query, "days", days);
            uint32_t want = 0;
            if (!query_acct(req.query, sess_env(sess), want, resp)) return true;
            render_clear_history(sess_env(sess), want, static_cast<int>(days));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/clearing/period") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            uint32_t want = 0;
            if (!query_acct(req.query, sess_env(sess), want, resp)) return true;
            render_clear_period(sess_env(sess), want);
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/risk/history") == 0) {
            if (!allow(sess, pitlane::kPermRiskView, resp)) return true;
            int64_t since = 0;
            (void)trading_ops::query_i64(req.query, "since", since);
            render_risk_history(since);
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/sites") == 0) {
            if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
            render_sites();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/groups") == 0) {
            if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
            render_groups();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/monitor/bands") == 0) {
            if (!allow(sess, pitlane::kPermRiskView, resp)) return true;
            char axis[24]{}, bucket[pitlane::kIndicatorKeyLen]{};
            (void)trading_ops::query_str(req.query, "axis", axis, sizeof axis);
            (void)trading_ops::query_str(req.query, "bucket", bucket, sizeof bucket);
            render_bands(axis, bucket);
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/monitor/history") == 0) {
            if (!allow(sess, pitlane::kPermRiskView, resp)) return true;
            render_history(req.query);
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/monitor/conf") == 0) {
            if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
            if (std::strcmp(req.method, "POST") == 0) {
                if (!allow(sess, pitlane::kPermGateway, resp)) return true;
                return post_monitor_conf(sess, req, resp);
            }
            render_monitor_conf();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/monitor/export") == 0) {
            if (!allow(sess, pitlane::kPermRiskView, resp)) return true;
            if (std::strcmp(req.method, "POST") != 0) return method_denied(resp);
            return post_monitor_export(req, resp);
        }
        // Reference tables. Reads need only the view bit; edits need the gateway bit,
        // which is the same bar the gateway and config editors sit behind.
        if (std::strncmp(req.path, "/api/table/", 11) == 0) {
            const char* which = req.path + 11;
            const bool edit = std::strcmp(req.method, "POST") == 0;
            if (!allow(sess, edit ? pitlane::kPermGateway : pitlane::kPermOpsView, resp)) return true;
            if (edit) return post_table(sess, req, resp);
            if (std::strcmp(which, "blacklist") == 0) render_blacklist();
            else if (std::strcmp(which, "products") == 0) render_products();
            else if (std::strcmp(which, "traders") == 0) render_traders();
            else if (std::strcmp(which, "rates") == 0) render_rates();
            else if (std::strcmp(which, "indicators") == 0) render_indicators();
            else if (std::strcmp(which, "roles") == 0) render_roles();
            else if (std::strcmp(which, "appversions") == 0) render_app_versions();
            else return fail(resp, "unknown table");
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/risk/acct") == 0) {
            if (!allow(sess, pitlane::kPermRiskView, resp)) return true;
            if (std::strcmp(req.method, "POST") == 0) {
                if (!allow(sess, pitlane::kPermRiskControl, resp)) return true;
                return post_acct_limits(sess, req, resp);
            }
            render_acct_limits();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/site") == 0) {
            if (std::strcmp(req.method, "POST") != 0) return method_denied(resp);
            if (!allow(sess, pitlane::kPermGateway, resp)) return true;
            return post_site_action(sess, req, resp);
        }
        if (std::strcmp(req.path, "/api/app/config") == 0) {
            if (!allow(sess, pitlane::kPermGateway, resp)) return true;
            if (std::strcmp(req.method, "POST") == 0) return post_app_config(sess, req, resp);
            return get_app_config(req, resp);
        }
        if (std::strcmp(req.path, "/api/app") == 0) {
            if (std::strcmp(req.method, "POST") != 0) return method_denied(resp);
            if (!allow(sess, pitlane::kPermGateway, resp)) return true;
            return post_app(sess, req, resp);
        }
        if (std::strcmp(req.path, "/api/apps") == 0) {
            if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
            render_apps(sess_env(sess));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/file-order") == 0) {
            if (std::strcmp(req.method, "POST") == 0) {
                if (!allow(sess, pitlane::kPermTrade, resp)) return true;
                return post_file_order(sess, req, resp);
            }
            if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
            render_file_order();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/roles") == 0) {
            if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
            render_role_beats();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/ops/attention") == 0) {
            if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
            render_attention(sess_env(sess));
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/monitor") == 0) {
            if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
            render_monitor();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/host/health") == 0) {
            if (!allow(sess, pitlane::kPermRiskView, resp)) return true;
            return render_host_health(resp);
        }
        if (std::strcmp(req.path, "/api/users") == 0) {
            if (!allow(sess, pitlane::kPermUsers, resp)) return true;
            render_users();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if ((std::strcmp(req.path, "/api/cond") == 0 || std::strcmp(req.path, "/api/chase") == 0) &&
            std::strcmp(req.method, "GET") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            render_auto();
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strncmp(req.path, "/api/data/", 10) == 0 && std::strcmp(req.method, "GET") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            if (std::strcmp(req.path, "/api/data/catalog") == 0) {
                data_catalog_get(req, resp);
                return true;
            }
            if (std::strcmp(req.path, "/api/data/quality") == 0) {
                data_quality_get(req, resp);
                return true;
            }
            if (std::strcmp(req.path, "/api/data/minbar") == 0) {
                data_minbar_get(req, resp);
                return true;
            }
            if (std::strcmp(req.path, "/api/data/checks") == 0) {
                data_checks_get(req, resp);
                return true;
            }
            if (std::strcmp(req.path, "/api/data/score") == 0) {
                data_score_get(req, resp);
                return true;
            }
            if (std::strcmp(req.path, "/api/data/fuse") == 0) {
                data_fuse_get(req, resp);
                return true;
            }
            if (std::strcmp(req.path, "/api/data/complete") == 0) {
                data_complete_get(req, resp);
                return true;
            }
            return false;
        }
        if (std::strcmp(req.path, "/api/clearing/task") == 0 && std::strcmp(req.method, "GET") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            render_clear_task_list(resp);
            return true;
        }
        if (std::strcmp(req.path, "/api/clearing/report") == 0 && std::strcmp(req.method, "GET") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            clear_report_get(sess_env(sess), req, resp);
            return true;
        }
        if (std::strcmp(req.path, "/api/following") == 0 && std::strcmp(req.method, "GET") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            char path[512]{}, back[512]{}, live[512]{}, out[512]{}, mark[32]{}, bars[512]{}, source[16]{},
                scale[16]{};
            (void)trading_ops::query_str(req.query, "path", path, sizeof path);
            (void)trading_ops::query_str(req.query, "back_path", back, sizeof back);
            (void)trading_ops::query_str(req.query, "live_path", live, sizeof live);
            (void)trading_ops::query_str(req.query, "out", out, sizeof out);
            (void)trading_ops::query_str(req.query, "mark_mode", mark, sizeof mark);
            (void)trading_ops::query_str(req.query, "bar_path", bars, sizeof bars);
            (void)trading_ops::query_str(req.query, "source", source, sizeof source);
            (void)trading_ops::query_str(req.query, "scale", scale, sizeof scale);
            int64_t exp = 0, nmin = 0;
            const bool do_export = trading_ops::query_i64(req.query, "export", exp) && exp != 0;
            (void)trading_ops::query_i64(req.query, "nmin", nmin);
            render_following(path, back, live, do_export, out, resp, "ok", sess_env(sess), mark, bars, source,
                             static_cast<int>(nmin), scale);
            return true;
        }
        return false;
    }

    // ---- data quality / minute bars / file checks --------------------------

    static void json_str(Out& o, const char* s) noexcept {
        o.add("\"");
        if (s && s[0]) json_escape(o, s, static_cast<int>(std::strlen(s)));
        o.add("\"");
    }

    static const char* dq_reason_name(uint32_t bit) noexcept {
        switch (bit) {
            case 0: return "bad_price";
            case 1: return "crossed";
            case 2: return "bad_qty";
            case 3: return "non_mono";
            case 4: return "duplicate_ts";
            case 5: return "jump";
            case 6: return "wide_spread";
            case 7: return "zero_vol";
            default: return "ok";
        }
    }

    static void dq_out_why(Out& o, uint32_t mask) noexcept {
        o.add("[");
        bool first = true;
        for (int i = 0; i < 8; ++i) {
            if (!(mask & (1u << i))) continue;
            if (!first) o.add(",");
            first = false;
            o.add("\"%s\"", dq_reason_name(static_cast<uint32_t>(i)));
        }
        o.add("]");
    }

    static void dq_out_reasons(Out& o, const pitlane::DqCleanStats& st) noexcept {
        o.add("[");
        for (int i = 0; i < 8; ++i) {
            if (i) o.add(",");
            o.add("{\"name\":\"%s\",\"count\":%lld,\"bit\":%d}", dq_reason_name(static_cast<uint32_t>(i)),
                  static_cast<long long>(st.reason[i]), i);
        }
        o.add("]");
    }

    static void check_out_why(Out& o, uint16_t mask) noexcept {
        static const char* names[] = {"missing", "stale", "same_day", "min_rows", "non_trading_day"};
        o.add("[");
        bool first = true;
        for (int i = 0; i < 5; ++i) {
            if (!(mask & (1u << i))) continue;
            if (!first) o.add(",");
            first = false;
            o.add("\"%s\"", names[i]);
        }
        o.add("]");
    }

    bool resolve_input_path(const char* in, char* out, int cap) const noexcept {
        if (!in || !in[0] || !tape_path_ok(in)) return false;
        return resolve_tape_path(in, out, static_cast<std::size_t>(cap));
    }

    uint32_t resolve_instr_code(const char* sym) const noexcept {
        if (!sym || !sym[0]) return 0;
        char base[32]{};
        int n = 0;
        for (; sym[n] && sym[n] != '.' && n < 31; ++n) base[n] = sym[n];
        base[n] = 0;
        for (int i = 0; i < instr_.count(); ++i) {
            const uint32_t name = instr_.spec(i).name;
            const char* code = code_of(name);
            if (!code || !code[0]) continue;
            if (std::strcmp(code, sym) == 0 || std::strcmp(code, base) == 0) return name;
        }
        return 0;
    }

    int load_dq_quotes_auto(const char* path) noexcept {
        if (!path || !path[0]) return 0;
        if (pitlane::is_parquet_file(path)) {
            std::vector<pitlane::Quote> rows;
            uint64_t total = 0;
            char err[128]{};
            if (!pitlane::parquet_read_quote_page(path, INT64_MIN, INT64_MAX, 0, 4096, rows, total, err, sizeof err))
                return 0;
            const int n = static_cast<int>(rows.size() > 4096 ? 4096 : rows.size());
            for (int i = 0; i < n; ++i) {
                const pitlane::Quote& q = rows[static_cast<std::size_t>(i)];
                pitlane::DqQuote& d = dq_rows_[i];
                d.ts_us = q.exch_us;
                d.bid = q.bid_px;
                d.ask = q.ask_px;
                d.last = q.last_px;
                d.bid_qty = q.bid_qty;
                d.ask_qty = q.ask_qty;
                d.volume = q.last_qty;
            }
            return n;
        }
        if (pitlane::tape_detail::is_block_tape(path)) {
            pitlane::BlockTapeReader r;
            pitlane::TapeMeta m{};
            if (!r.open(path) || !r.meta(m)) return 0;
            pitlane::TapeTick t[4096]{};
            uint32_t n = 0;
            if (!r.rows(0, INT64_MIN, INT64_MAX, 0, 4096, pitlane::kTapeColAll, t, 4096, n)) return 0;
            for (uint32_t i = 0; i < n; ++i) {
                pitlane::DqQuote& d = dq_rows_[i];
                d.ts_us = t[i].exch_us;
                d.bid = t[i].bid_px;
                d.ask = t[i].ask_px;
                d.last = t[i].last_px;
                d.bid_qty = t[i].bid_qty;
                d.ask_qty = t[i].ask_qty;
                d.volume = t[i].last_qty;
            }
            return static_cast<int>(n);
        }
        return pitlane::dq_load_quotes_csv(path, dq_rows_, 4096);
    }

    int load_dq_ticks_auto(const char* path) noexcept {
        if (!path || !path[0]) return 0;
        if (pitlane::is_parquet_file(path)) {
            std::vector<pitlane::SameEvent> ev;
            uint64_t total = 0;
            char err[128]{};
            if (!pitlane::parquet_read_event_page(path, INT64_MIN, INT64_MAX, 0, 4096, ev, total, err, sizeof err))
                return 0;
            int n = 0;
            for (const pitlane::SameEvent& e : ev) {
                if (e.kind != static_cast<uint8_t>(pitlane::SameKind::Print)) continue;
                if (e.px <= 0 || e.qty <= 0 || n >= 4096) continue;
                pitlane::DqQuote& d = dq_rows_[n++];
                d.ts_us = e.exch_us;
                d.bid = e.px;
                d.ask = e.px;
                d.last = e.px;
                d.volume = e.qty;
            }
            return n;
        }
        return pitlane::dq_load_ticks_csv(path, dq_rows_, 4096);
    }

    void data_catalog_get(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char raw[512]{};
        if (!trading_ops::query_str(req.query, "dir", raw, sizeof raw) || !raw[0])
            std::snprintf(raw, sizeof raw, "run/data");
        char dir[512]{};
        if (!resolve_input_path(raw, dir, sizeof dir)) {
            bad(resp, "dir");
            return;
        }
        int64_t max_age_sec = 86400;
        int64_t v = 0;
        if (trading_ops::query_i64(req.query, "max_age_sec", v) && v >= 0) max_age_sec = v;
        struct Item {
            char path[512]{};
            char kind[16]{};
            char columns[256]{};
            char note[64]{};
            long long bytes{0};
            long long mtime_us{0};
            long long age_sec{0};
            long long rows{-1};
            bool fresh{false};
            bool schema_ok{false};
        };
        Item items[64]{};
        int count = 0;
        DIR* dp = ::opendir(dir);
        if (!dp) {
            fail(resp, "dir not found");
            return;
        }
        timespec now_ts{};
        clock_gettime(CLOCK_REALTIME, &now_ts);
        const int64_t now_wall_us = static_cast<int64_t>(now_ts.tv_sec) * 1000000ll + now_ts.tv_nsec / 1000;
        while (count < 64) {
            struct dirent* de = ::readdir(dp);
            if (!de) break;
            if (de->d_name[0] == '.') continue;
            char path[700]{};
            std::snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
            struct stat st{};
            if (::stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
            Item& it = items[count];
            std::snprintf(it.path, sizeof it.path, "%s/%s", raw, de->d_name);
            it.bytes = static_cast<long long>(st.st_size);
            it.mtime_us = static_cast<long long>(st.st_mtime) * 1000000ll;
            const int64_t age_us = now_wall_us > it.mtime_us ? now_wall_us - it.mtime_us : 0;
            it.age_sec = age_us / 1000000ll;
            it.fresh = it.age_sec <= max_age_sec;
            char first[256]{};
            bool read_first = false;
            if (trading_data::catalog_has_ext(de->d_name, ".csv")) {
                std::FILE* f = std::fopen(path, "r");
                if (f) {
                    if (std::fgets(first, sizeof first, f)) read_first = true;
                    if (st.st_size <= 8ll * 1024 * 1024) {
                        long long lines = 0;
                        char buf[512];
                        while (std::fgets(buf, sizeof buf, f)) ++lines;
                        it.rows = lines;
                    }
                    std::fclose(f);
                }
            } else if (trading_data::catalog_has_ext(de->d_name, ".parquet")) {
                pitlane::ParquetMeta pm{};
                char err[96]{};
                if (pitlane::parquet_read_quote_meta(path, pm, err, sizeof err) ||
                    pitlane::parquet_read_event_meta(path, pm, err, sizeof err)) {
                    it.rows = static_cast<long long>(pm.rows);
                    std::snprintf(it.note, sizeof it.note, "%s schema=%u", pm.kind, pm.schema_version);
                }
            }
            trading_data::catalog_classify(de->d_name, read_first ? first : "", it.kind,
                                           static_cast<int>(sizeof it.kind), it.columns,
                                           static_cast<int>(sizeof it.columns), it.schema_ok);
            ++count;
        }
        ::closedir(dp);
        for (int i = 1; i < count; ++i) {
            const Item key = items[i];
            int j = i - 1;
            while (j >= 0 && std::strcmp(items[j].path, key.path) > 0) {
                items[j + 1] = items[j];
                --j;
            }
            items[j + 1] = key;
        }
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"dir\":");
        json_str(o, raw);
        o.add(",\"max_age_sec\":%lld,\"count\":%d,\"items\":[", static_cast<long long>(max_age_sec), count);
        for (int i = 0; i < count; ++i) {
            const Item& it = items[i];
            if (i) o.add(",");
            o.add("{\"path\":");
            json_str(o, it.path);
            o.add(",\"kind\":\"%s\",\"bytes\":%lld,\"mtime_us\":%lld,\"age_sec\":%lld,\"fresh\":%d,"
                  "\"rows\":%lld,\"schema_ok\":%d,\"columns\":",
                  it.kind, it.bytes, it.mtime_us, it.age_sec, it.fresh ? 1 : 0, it.rows, it.schema_ok ? 1 : 0);
            json_str(o, it.columns);
            o.add(",\"note\":");
            json_str(o, it.note);
            o.add("}");
        }
        o.add("]}");
        json_len_ = o.n;
        resp.json(200, json_, static_cast<uint32_t>(json_len_));
    }

    void data_quality_get(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char raw[512]{}, path[512]{};
        if (!trading_ops::query_str(req.query, "path", raw, sizeof raw) || !resolve_input_path(raw, path, sizeof path)) {
            bad(resp, "path");
            return;
        }
        pitlane::DqCfg cfg{};
        int64_t v = 0;
        if (trading_ops::query_i64(req.query, "jump_ppm", v) && v >= 0) cfg.max_jump_ppm = v;
        if (trading_ops::query_i64(req.query, "spread_ppm", v) && v >= 0) cfg.max_spread_ppm = v;
        if (trading_ops::query_i64(req.query, "gap_us", v) && v >= 0) cfg.gap_us = v;
        if (trading_ops::query_i64(req.query, "zero_vol", v)) cfg.check_zero_vol = v != 0 ? 1 : 0;
        char kind[16]{};
        (void)trading_ops::query_str(req.query, "kind", kind, sizeof kind);
        const bool ticks = std::strcmp(kind, "trade") == 0 || std::strcmp(kind, "order") == 0;
        int n = ticks ? load_dq_ticks_auto(path) : load_dq_quotes_auto(path);
        if (n <= 0) {
            fail(resp, ticks ? "could not read tick tape" : "could not read quote tape");
            return;
        }
        if (ticks) {
            for (int i = 0; i < n; ++i) {
                if (dq_rows_[i].bid <= 0) dq_rows_[i].bid = dq_rows_[i].last;
                if (dq_rows_[i].ask <= 0) dq_rows_[i].ask = dq_rows_[i].last;
            }
        }
        char session[32]{};
        (void)trading_ops::query_str(req.query, "session", session, sizeof session);
        if (session[0]) n = pitlane::dq_filter_session(dq_rows_, n, session);
        if (n <= 0) {
            fail(resp, "no rows inside session");
            return;
        }
        pitlane::DqCleaner cleaner;
        cleaner.reset(cfg);
        int rej_idx[16]{};
        uint32_t rej_why[16]{};
        int rej_n = 0;
        for (int i = 0; i < n; ++i) {
            pitlane::DqQuote cleaned{};
            uint32_t why = 0;
            if (!cleaner.push(dq_rows_[i], &cleaned, &why) && rej_n < 16) {
                rej_idx[rej_n] = i;
                rej_why[rej_n] = why;
                ++rej_n;
            }
        }
        const pitlane::DqCleanStats st = cleaner.stats();
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"kind\":");
        json_str(o, kind[0] ? kind : "quote");
        o.add(",\"path\":");
        json_str(o, raw);
        o.add(",\"rows\":%d,\"kept\":%lld,\"dropped\":%lld,\"gaps\":%lld,\"first_ts\":%lld,"
              "\"last_ts\":%lld,\"last_min\":%lld,\"last_max\":%lld,\"volume\":%lld,"
              "\"cfg\":{\"jump_ppm\":%lld,\"spread_ppm\":%lld,\"gap_us\":%lld,\"zero_vol\":%u},\"reasons\":",
              n, static_cast<long long>(st.kept), static_cast<long long>(st.dropped),
              static_cast<long long>(st.gaps), static_cast<long long>(st.first_ts),
              static_cast<long long>(st.last_ts), static_cast<long long>(st.last_min),
              static_cast<long long>(st.last_max), static_cast<long long>(st.volume),
              static_cast<long long>(cfg.max_jump_ppm), static_cast<long long>(cfg.max_spread_ppm),
              static_cast<long long>(cfg.gap_us), static_cast<unsigned>(cfg.check_zero_vol));
        dq_out_reasons(o, st);
        o.add(",\"rejected\":[");
        for (int k = 0; k < rej_n; ++k) {
            if (k) o.add(",");
            const pitlane::DqQuote& q = dq_rows_[rej_idx[k]];
            o.add("{\"index\":%d,\"ts_us\":%lld,\"bid\":%lld,\"ask\":%lld,\"last\":%lld,"
                  "\"bid_qty\":%lld,\"ask_qty\":%lld,\"volume\":%lld,\"reason\":%u,\"why\":",
                  rej_idx[k], static_cast<long long>(q.ts_us), static_cast<long long>(q.bid),
                  static_cast<long long>(q.ask), static_cast<long long>(q.last),
                  static_cast<long long>(q.bid_qty), static_cast<long long>(q.ask_qty),
                  static_cast<long long>(q.volume), static_cast<unsigned>(rej_why[k]));
            dq_out_why(o, rej_why[k]);
            o.add("}");
        }
        o.add("]}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
    }

    void data_minbar_get(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char raw[512]{}, path[512]{};
        if (!trading_ops::query_str(req.query, "path", raw, sizeof raw) || !resolve_input_path(raw, path, sizeof path)) {
            bad(resp, "path");
            return;
        }
        int n = load_dq_ticks_auto(path);
        if (n <= 0) {
            fail(resp, "could not read tick tape");
            return;
        }
        char session[32]{};
        (void)trading_ops::query_str(req.query, "session", session, sizeof session);
        if (session[0]) n = pitlane::dq_filter_session(dq_rows_, n, session);
        if (n <= 0) {
            fail(resp, "no ticks inside session");
            return;
        }
        int64_t prev_close = 0, up_limit = 0, down_limit = 0, start_min = 0, end_min = 0, close_px = 0;
        int64_t head = 1, tail = 1, limit = 80, eps = 100;
        (void)trading_ops::query_i64(req.query, "prev_close", prev_close);
        (void)trading_ops::query_i64(req.query, "up_limit", up_limit);
        (void)trading_ops::query_i64(req.query, "down_limit", down_limit);
        (void)trading_ops::query_i64(req.query, "start_min", start_min);
        (void)trading_ops::query_i64(req.query, "end_min", end_min);
        (void)trading_ops::query_i64(req.query, "close_px", close_px);
        (void)trading_ops::query_i64(req.query, "head", head);
        (void)trading_ops::query_i64(req.query, "tail", tail);
        (void)trading_ops::query_i64(req.query, "limit", limit);
        (void)trading_ops::query_i64(req.query, "eps", eps);
        pitlane::DqBarBuilder<512> bb;
        bb.clear();
        int pushed = 0;
        for (int i = 0; i < n; ++i) {
            if (bb.push(dq_rows_[i].ts_us, dq_rows_[i].last, dq_rows_[i].volume)) ++pushed;
        }
        if (pushed <= 0) {
            fail(resp, "no valid ticks");
            return;
        }
        if (start_min <= 0) start_min = bb.first_minute();
        if (end_min <= 0) end_min = bb.last_minute();
        if (close_px <= 0) close_px = bb.at(bb.size() - 1).close;
        const int head_added = head && prev_close > 0 ? bb.fill_head(start_min, prev_close) : 0;
        const int tail_added = tail ? bb.fill_tail(end_min, close_px) : 0;
        pitlane::DqBarCfg bcfg{};
        bcfg.prev_close = prev_close;
        bcfg.up_limit = up_limit;
        bcfg.down_limit = down_limit;
        bcfg.limit_eps = eps > 0 ? eps : 0;
        bb.finalize(bcfg);
        if (limit <= 0) limit = 60;
        if (limit > 240) limit = 240;
        int start = bb.size() - static_cast<int>(limit);
        if (start < 0) start = 0;
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"path\":");
        json_str(o, raw);
        o.add(",\"ticks\":%d,\"bars\":%d,\"start_min\":%lld,\"end_min\":%lld,\"head_added\":%d,"
              "\"tail_added\":%d,\"windows\":[5,10,30,60],\"bar\":[",
              n, bb.size(), static_cast<long long>(bb.first_minute()),
              static_cast<long long>(bb.last_minute()), head_added, tail_added);
        for (int i = start; i < bb.size(); ++i) {
            if (i > start) o.add(",");
            const pitlane::DqBar& b = bb.at(i);
            o.add("{\"minute\":%lld,\"ts_us\":%lld,\"open\":%lld,\"high\":%lld,\"low\":%lld,"
                  "\"close\":%lld,\"volume\":%lld,\"turnover\":%lld,\"vwap\":%lld,"
                  "\"prev_close\":%lld,\"up_limit\":%lld,\"down_limit\":%lld,\"filled\":%u,"
                  "\"suspended\":%u,\"buy_ok\":%u,\"sell_ok\":%u,\"roll_volume\":[%lld,%lld,%lld,%lld],"
                  "\"roll_vwap\":[%lld,%lld,%lld,%lld]}",
                  static_cast<long long>(b.minute), static_cast<long long>(b.minute * pitlane::kDqMinuteUs),
                  static_cast<long long>(b.open), static_cast<long long>(b.high),
                  static_cast<long long>(b.low), static_cast<long long>(b.close),
                  static_cast<long long>(b.volume), static_cast<long long>(b.turnover),
                  static_cast<long long>(b.vwap), static_cast<long long>(b.prev_close),
                  static_cast<long long>(b.up_limit), static_cast<long long>(b.down_limit),
                  static_cast<unsigned>(b.filled), static_cast<unsigned>(b.suspended),
                  static_cast<unsigned>(b.buy_ok), static_cast<unsigned>(b.sell_ok),
                  static_cast<long long>(b.roll_volume[0]), static_cast<long long>(b.roll_volume[1]),
                  static_cast<long long>(b.roll_volume[2]), static_cast<long long>(b.roll_volume[3]),
                  static_cast<long long>(b.roll_vwap[0]), static_cast<long long>(b.roll_vwap[1]),
                  static_cast<long long>(b.roll_vwap[2]), static_cast<long long>(b.roll_vwap[3]));
        }
        o.add("]}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
    }

    void data_checks_get(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char raw[512]{}, path[512]{};
        char conf_path[512]{};
        trading_ops::conf_sibling(conf_path_, "data_checks.conf", conf_path, sizeof conf_path);
        if (trading_ops::query_str(req.query, "path", raw, sizeof raw) && raw[0]) {
            if (!resolve_input_path(raw, path, sizeof path)) {
                bad(resp, "path");
                return;
            }
        } else {
            std::snprintf(path, sizeof path, "%s", conf_path);
        }
        pitlane::DqCheckTable table;
        const bool loaded = table.load(path);
        const int64_t now = now_us();
        const bool trading = pitlane::dq_weekday_trading(now);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"path\":");
        json_str(o, path);
        o.add(",\"loaded\":%u,\"now_us\":%lld,\"trading_day\":%u,\"rows\":[", loaded ? 1u : 0u,
              static_cast<long long>(now), trading ? 1u : 0u);
        if (loaded) {
            for (int i = 0; i < table.count(); ++i) {
                if (i) o.add(",");
                const pitlane::DqCheckCfg& c = table.at(i);
                const pitlane::DqCheckOut r =
                    c.enabled ? pitlane::dq_check_path(c, now, trading ? 1 : 0, 1) : pitlane::DqCheckOut{};
                o.add("{\"id\":%u,\"name\":", static_cast<unsigned>(c.id));
                json_str(o, c.name);
                o.add(",\"path\":");
                json_str(o, c.path);
                o.add(",\"enabled\":%u,\"ok\":%u,\"reasons\":%u,\"why\":", static_cast<unsigned>(c.enabled),
                      c.enabled ? static_cast<unsigned>(r.ok) : 1u, static_cast<unsigned>(r.reasons));
                check_out_why(o, r.reasons);
                o.add(",\"age_us\":%lld,\"rows\":%lld,\"mtime_us\":%lld,\"max_age_us\":%lld,"
                      "\"min_rows\":%lld,\"same_day\":%u,\"trading_day\":%u}",
                      static_cast<long long>(r.age_us), static_cast<long long>(r.rows),
                      static_cast<long long>(r.mtime_us), static_cast<long long>(c.max_age_us),
                      static_cast<long long>(c.min_rows), static_cast<unsigned>(c.same_day),
                      static_cast<unsigned>(c.trading_day));
            }
        }
        o.add("]}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
    }

    void data_score_get(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char src_raw[512]{}, ref_raw[512]{}, src[512]{}, ref[512]{};
        if (!trading_ops::query_str(req.query, "path", src_raw, sizeof src_raw) ||
            !resolve_input_path(src_raw, src, sizeof src)) {
            bad(resp, "path");
            return;
        }
        if (!trading_ops::query_str(req.query, "ref", ref_raw, sizeof ref_raw) ||
            !resolve_input_path(ref_raw, ref, sizeof ref)) {
            bad(resp, "ref");
            return;
        }
        pitlane::DqDayBar src_rows[pitlane::kDqMaxDayBars]{};
        pitlane::DqDayBar ref_rows[pitlane::kDqMaxDayBars]{};
        const int ns = pitlane::dq_load_daybar_csv(src, src_rows, pitlane::kDqMaxDayBars);
        const int nr = pitlane::dq_load_daybar_csv(ref, ref_rows, pitlane::kDqMaxDayBars);
        if (ns <= 0 || nr <= 0) {
            fail(resp, "could not read daily bars");
            return;
        }
        pitlane::DqScoreRow scores[pitlane::kDqMaxDayBars]{};
        const int n = pitlane::dq_score_bars(src_rows, ns, ref_rows, nr, 1, scores, pitlane::kDqMaxDayBars);
        int64_t thresh = 10000;
        (void)trading_ops::query_i64(req.query, "thresh_ppm", thresh);
        int low = 0, finite = 0;
        int64_t sum = 0;
        for (int i = 0; i < n; ++i) {
            if (scores[i].missing_ref) continue;
            ++finite;
            sum += scores[i].err_ppm;
            if (scores[i].err_ppm > thresh) ++low;
        }
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"path\":");
        json_str(o, src_raw);
        o.add(",\"ref\":");
        json_str(o, ref_raw);
        const int64_t low_ppm = finite > 0 ? static_cast<int64_t>(low) * 1000000 / finite : 0;
        const uint8_t low_quality = (finite > 0 && low * 20 >= finite) ? 1 : 0;
        o.add(",\"rows\":%d,\"finite\":%d,\"low\":%d,\"low_ppm\":%lld,\"low_quality\":%u,\"mean_ppm\":%lld,\"thresh_ppm\":%lld,\"score\":[",
              n, finite, low, static_cast<long long>(low_ppm), static_cast<unsigned>(low_quality),
              static_cast<long long>(finite > 0 ? sum / finite : 0), static_cast<long long>(thresh));
        for (int i = 0; i < n; ++i) {
            if (i) o.add(",");
            o.add("{\"name\":%u,\"err_ppm\":%lld,\"missing_ref\":%u,\"low\":%u}",
                  static_cast<unsigned>(scores[i].name), static_cast<long long>(scores[i].err_ppm),
                  static_cast<unsigned>(scores[i].missing_ref),
                  (!scores[i].missing_ref && scores[i].err_ppm > thresh) ? 1u : 0u);
        }
        o.add("]}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
    }

    void data_fuse_get(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char ref_raw[512]{}, ref[512]{}, paths[1024]{}, kind[16]{};
        (void)trading_ops::query_str(req.query, "kind", kind, sizeof kind);
        const bool orders = std::strcmp(kind, "order") == 0;
        if (!orders) {
            if (!trading_ops::query_str(req.query, "ref", ref_raw, sizeof ref_raw) ||
                !resolve_input_path(ref_raw, ref, sizeof ref)) {
                bad(resp, "ref");
                return;
            }
        }
        if (!trading_ops::query_str(req.query, "paths", paths, sizeof paths) || !paths[0]) {
            bad(resp, "paths");
            return;
        }
        pitlane::DqDayBar ref_rows[pitlane::kDqMaxDayBars]{};
        const int nr = orders ? 0 : pitlane::dq_load_daybar_csv(ref, ref_rows, pitlane::kDqMaxDayBars);
        if (!orders && nr <= 0) {
            fail(resp, "could not read reference bars");
            return;
        }
        pitlane::DqScoreRow scores[pitlane::kDqMaxDayBars * 2]{};
        int nscores = 0;
        uint32_t src_id = 0;
        char* save = paths;
        while (save && *save && src_id < pitlane::kDqMaxSources) {
            char* comma = std::strchr(save, ',');
            if (comma) *comma = 0;
            char one[512]{};
            if (!resolve_input_path(save, one, sizeof one)) {
                bad(resp, "paths");
                return;
            }
            ++src_id;
            if (orders) {
                uint32_t names[pitlane::kDqMaxDayBars]{};
                int64_t counts[pitlane::kDqMaxDayBars]{};
                const int n = pitlane::dq_load_order_counts(one, names, counts, pitlane::kDqMaxDayBars);
                for (int i = 0; i < n && nscores < static_cast<int>(sizeof scores / sizeof scores[0]); ++i) {
                    scores[nscores] = pitlane::DqScoreRow{};
                    scores[nscores].name = names[i];
                    scores[nscores].source = src_id;
                    scores[nscores].err_ppm = counts[i] > 0 ? -counts[i] : 0;
                    ++nscores;
                }
            } else {
                pitlane::DqDayBar rows[pitlane::kDqMaxDayBars]{};
                const int n = pitlane::dq_load_daybar_csv(one, rows, pitlane::kDqMaxDayBars);
                nscores += pitlane::dq_score_bars(rows, n, ref_rows, nr, src_id, scores + nscores,
                                                  pitlane::kDqMaxDayBars * 2 - nscores);
            }
            save = comma ? comma + 1 : nullptr;
        }
        pitlane::DqPickRow picks[pitlane::kDqMaxDayBars]{};
        const int np = pitlane::dq_pick_sources(scores, nscores, picks, pitlane::kDqMaxDayBars);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"kind\":");
        json_str(o, kind[0] ? kind : "quote");
        o.add(",\"sources\":%u,\"rows\":%d,\"pick\":[", static_cast<unsigned>(src_id), np);
        for (int i = 0; i < np; ++i) {
            if (i) o.add(",");
            o.add("{\"name\":%u,\"source\":%u,\"err_ppm\":%lld}", static_cast<unsigned>(picks[i].name),
                  static_cast<unsigned>(picks[i].source), static_cast<long long>(picks[i].err_ppm));
        }
        o.add("]}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
    }

    void data_complete_get(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char raw[512]{}, path[512]{}, session[32]{};
        if (!trading_ops::query_str(req.query, "path", raw, sizeof raw) || !resolve_input_path(raw, path, sizeof path)) {
            bad(resp, "path");
            return;
        }
        (void)trading_ops::query_str(req.query, "session", session, sizeof session);
        int n = load_dq_ticks_auto(path);
        if (n <= 0) {
            fail(resp, "could not read tick tape");
            return;
        }
        if (session[0]) n = pitlane::dq_filter_session(dq_rows_, n, session);
        pitlane::DqBarBuilder<512> bb;
        bb.clear();
        for (int i = 0; i < n; ++i) (void)bb.push(dq_rows_[i].ts_us, dq_rows_[i].last, dq_rows_[i].volume);
        int64_t start_min = 0, end_min = 0;
        (void)trading_ops::query_i64(req.query, "start_min", start_min);
        (void)trading_ops::query_i64(req.query, "end_min", end_min);
        int64_t minutes[512]{};
        const int nb = bb.size() < 512 ? bb.size() : 512;
        for (int i = 0; i < nb; ++i) minutes[i] = bb.at(i).minute;
        pitlane::DqCompleteOut co{};
        if (!pitlane::dq_complete_minutes(minutes, nb, start_min, end_min, co)) {
            fail(resp, "no bars");
            return;
        }
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"path\":");
        json_str(o, raw);
        o.add(",\"ticks\":%d,\"bars\":%d,\"expect\":%d,\"missing\":%d,\"start_min\":%lld,\"end_min\":%lld,"
              "\"miss\":[",
              n, co.bars, co.expect, co.missing, static_cast<long long>(co.start_min),
              static_cast<long long>(co.end_min));
        for (int i = 0; i < co.missing_shown; ++i) {
            if (i) o.add(",");
            o.add("%lld", static_cast<long long>(co.miss_min[i]));
        }
        o.add("]}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
    }

    bool data_clean_post(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char raw[512]{}, path[512]{};
        if (!trading_ops::key_str(req.body, req.body_len, "path", raw, sizeof raw) ||
            !resolve_input_path(raw, path, sizeof path)) {
            return bad(resp, "path");
        }
        pitlane::DqCfg cfg{};
        int64_t v = 0;
        if (trading_ops::key_i64(req.body, req.body_len, "jump_ppm", v) && v >= 0) cfg.max_jump_ppm = v;
        if (trading_ops::key_i64(req.body, req.body_len, "spread_ppm", v) && v >= 0) cfg.max_spread_ppm = v;
        if (trading_ops::key_i64(req.body, req.body_len, "gap_us", v) && v >= 0) cfg.gap_us = v;
        if (trading_ops::key_i64(req.body, req.body_len, "zero_vol", v)) cfg.check_zero_vol = v != 0 ? 1 : 0;
        char kind[16]{};
        (void)trading_ops::key_str(req.body, req.body_len, "kind", kind, sizeof kind);
        const bool ticks = std::strcmp(kind, "trade") == 0 || std::strcmp(kind, "order") == 0;
        int n = ticks ? load_dq_ticks_auto(path) : load_dq_quotes_auto(path);
        if (n <= 0) return fail(resp, ticks ? "could not read tick tape" : "could not read quote tape");
        if (ticks) {
            for (int i = 0; i < n; ++i) {
                if (dq_rows_[i].bid <= 0) dq_rows_[i].bid = dq_rows_[i].last;
                if (dq_rows_[i].ask <= 0) dq_rows_[i].ask = dq_rows_[i].last;
            }
        }
        char session[32]{};
        (void)trading_ops::key_str(req.body, req.body_len, "session", session, sizeof session);
        if (session[0]) n = pitlane::dq_filter_session(dq_rows_, n, session);
        if (n <= 0) return fail(resp, "no rows inside session");
        char out_raw[512]{}, out[512]{};
        const bool has_out = trading_ops::key_str(req.body, req.body_len, "out", out_raw, sizeof out_raw) && out_raw[0];
        if (has_out) {
            if (!tape_path_ok(out_raw)) return bad(resp, "out");
            std::snprintf(out, sizeof out, "%s", out_raw);
        } else {
            char dir[512]{};
            trading_ops::conf_sibling(conf_path_, "", dir, sizeof dir);
            std::time_t t = std::time(nullptr);
            std::tm tm{};
            localtime_r(&t, &tm);
            std::snprintf(out, sizeof out, "%sclean-%04d%02d%02d-%02d%02d%02d.csv", dir, tm.tm_year + 1900,
                          tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
        }
        std::FILE* f = std::fopen(out, "w");
        if (!f) return fail(resp, "cannot write cleaned CSV");
        std::fprintf(f, "ts_us,bid,ask,last,bid_qty,ask_qty,volume\n");
        pitlane::DqCleaner cleaner;
        cleaner.reset(cfg);
        for (int i = 0; i < n; ++i) {
            pitlane::DqQuote c{};
            if (!cleaner.push(dq_rows_[i], &c, nullptr)) continue;
            std::fprintf(f, "%lld,%lld,%lld,%lld,%lld,%lld,%lld\n", static_cast<long long>(c.ts_us),
                         static_cast<long long>(c.bid), static_cast<long long>(c.ask),
                         static_cast<long long>(c.last), static_cast<long long>(c.bid_qty),
                         static_cast<long long>(c.ask_qty), static_cast<long long>(c.volume));
        }
        std::fclose(f);
        pitlane::DqCleanStats st = cleaner.stats();
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"cleaned\",\"path\":");
        json_str(o, raw);
        o.add(",\"out\":");
        json_str(o, out);
        o.add(",\"rows\":%d,\"kept\":%lld,\"dropped\":%lld,\"gaps\":%lld,\"reasons\":", n,
              static_cast<long long>(st.kept), static_cast<long long>(st.dropped),
              static_cast<long long>(st.gaps));
        dq_out_reasons(o, st);
        o.add("}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    // ---- clearing tasks, final table, detail statement / custody ----------

    static const char* clr_step_name(int step) noexcept {
        static const char* names[] = {"import", "clear", "eval", "verify", "report"};
        return step >= 0 && step < 5 ? names[step] : "?";
    }

    void render_clear_task_one(Out& o, const pitlane::ClearTaskSlot& s) noexcept {
        o.add("{\"id\":%u,\"state\":\"%s\",\"mode\":\"%s\",\"steps\":%u,\"date_from\":%d,\"date_to\":%d,"
              "\"acct\":%u,\"trader_id\":",
              static_cast<unsigned>(s.id), pitlane::clear_task_state_name(s.state),
              pitlane::clear_task_mode_name(s.mode), static_cast<unsigned>(s.steps), s.date_from, s.date_to,
              static_cast<unsigned>(s.acct));
        json_str(o, s.trader_id);
        o.add(",\"product_id\":");
        json_str(o, s.product_id);
        o.add(",\"strategy_id\":");
        json_str(o, s.strategy_id);
        o.add(",\"account\":");
        json_str(o, s.account);
        o.add(",\"symbols\":");
        json_str(o, s.symbols);
        o.add(",\"created_us\":%lld,\"started_us\":%lld,\"ended_us\":%lld,\"ok\":%d,\"failed\":%d,"
              "\"skipped\":%d,\"blocked\":%d,\"pending\":%d,\"failed_mask\":%u,\"rows\":%u,\"breaks\":%u,"
              "\"note\":",
              static_cast<long long>(s.created_us), static_cast<long long>(s.started_us),
              static_cast<long long>(s.ended_us), s.ok, s.failed, s.skipped, s.blocked, s.pending,
              static_cast<unsigned>(s.failed_mask), static_cast<unsigned>(s.rows), static_cast<unsigned>(s.breaks));
        json_str(o, s.note);
        o.add(",\"step_states\":[");
        for (int st = 0; st < pitlane::kClearStepCount; ++st) {
            if (st) o.add(",");
            o.add("{\"step\":%d,\"name\":\"%s\",\"requested\":%u,\"state\":%u,\"code\":%u,\"runs\":%u}",
                  st, clr_step_name(st), s.pipeline.requested(st) ? 1u : 0u,
                  static_cast<unsigned>(s.pipeline.state(st)),
                  static_cast<unsigned>(s.pipeline.slot(st).code),
                  static_cast<unsigned>(s.pipeline.slot(st).runs));
        }
        o.add("]}");
    }

    void render_clear_task_list(pitlane::HttpResp& resp) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"count\":%d,\"tasks\":[", clear_tasks_.count());
        for (int i = 0; i < clear_tasks_.count(); ++i) {
            if (i) o.add(",");
            render_clear_task_one(o, clear_tasks_.at(i));
        }
        o.add("]}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
    }

    uint32_t count_task_rows(const pitlane::ClearingReport& rep, const pitlane::ClearTaskReq& req,
                             const pitlane::AccountSpec* acct) noexcept {
        const int64_t now = now_us();
        int32_t ymd = 0, year = 0;
        pitlane::clr_ymd_of(now, ymd, year);
        uint32_t rows = 0;
        for (int i = 0; i < rep.rows; ++i) {
            const pitlane::ClearingRow& r = rep.row[i];
            pitlane::ClearTaskMeta m{};
            m.date = ymd;
            m.acct = rep.acct;
            m.symbol = r.name;
            const char* code = code_of(r.name);
            if (code && code[0]) std::snprintf(m.symbol_code, sizeof m.symbol_code, "%s", code);
            if (acct) std::snprintf(m.account, sizeof m.account, "%s", acct->id);
            if (pitlane::clear_task_match(req, m)) ++rows;
        }
        return rows;
    }

    void run_clear_task(uint32_t id, uint8_t env, const char* statement_path, int64_t now) noexcept {
        pitlane::ClearTaskSlot* s = clear_tasks_.find(id);
        if (!s) return;
        const int bi = accs_.index_of_num(s->acct);
        pitlane::ClearingReport rep{};
        const bool have = bi >= 0 && bi < 8 && clear_board_[bi].read(rep);
        uint32_t rows = 0;
        uint32_t breaks = 0;
        char note[128]{};
        char last_csv[512]{};
        for (int guard = 0; guard < 8; ++guard) {
            const int step = s->pipeline.next();
            if (step < 0) break;
            uint16_t code = 0;
            bool skip = false;
            if (step == pitlane::kClearStepImport) {
                if (have && (rep.rows > 0 || rep.trades > 0)) {
                    // Rebuild the request view from the slot for filter fidelity.
                    pitlane::ClearTaskReq rq{};
                    rq.mode = s->mode;
                    rq.date_from = s->date_from;
                    rq.date_to = s->date_to;
                    rq.acct = s->acct;
                    std::snprintf(rq.trader_id, sizeof rq.trader_id, "%s", s->trader_id);
                    std::snprintf(rq.product_id, sizeof rq.product_id, "%s", s->product_id);
                    std::snprintf(rq.strategy_id, sizeof rq.strategy_id, "%s", s->strategy_id);
                    std::snprintf(rq.account, sizeof rq.account, "%s", s->account);
                    std::snprintf(rq.symbols, sizeof rq.symbols, "%s", s->symbols);
                    rows = count_task_rows(rep, rq, bi >= 0 ? &accs_.spec(bi) : nullptr);
                } else {
                    skip = true;
                    code = 1;
                }
            } else if (step == pitlane::kClearStepClear) {
                if (!have) code = 2;
            } else if (step == pitlane::kClearStepEval) {
                if (!have) code = 3;
            } else if (step == pitlane::kClearStepVerify) {
                if (!statement_path || !statement_path[0]) {
                    skip = true;
                    code = 1;
                } else if (!have) {
                    code = 3;
                } else {
                    pitlane::StmtDetailBook book;
                    if (!book.load(statement_path)) {
                        code = 4;
                    } else {
                        book.resolve_names([this](const char* sym) { return resolve_instr_code(sym); });
                        pitlane::DetailReconOut ro{};
                        pitlane::recon_detail(rep, book, 0, 0, 0, ro);
                        breaks = static_cast<uint32_t>(ro.qty_breaks + ro.fee_breaks + ro.amount_breaks);
                        code = ro.qty_breaks || ro.fee_breaks || ro.amount_breaks ? 1 : 0;
                    }
                }
            } else if (step == pitlane::kClearStepReport) {
                if (!have) {
                    skip = true;
                    code = 1;
                } else {
                    pitlane::ClearFinalTable t{};
                    pitlane::ClearFinalCfg cfg{};
                    if (!pitlane::clear_final_build(rep, cfg, t) || t.rows <= 0) {
                        skip = true;
                        code = 1;
                    } else {
                        char dir[512]{};
                        trading_ops::conf_sibling(conf_path_, "", dir, sizeof dir);
                        std::time_t tt = std::time(nullptr);
                        std::tm tm{};
                        localtime_r(&tt, &tm);
                        std::snprintf(last_csv, sizeof last_csv,
                                      "%sfinal-%04d%02d%02d-%02d%02d%02d-%s.csv", dir, tm.tm_year + 1900,
                                      tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec,
                                      pitlane::acc_env_name(env));
                        if (!pitlane::clear_final_csv(t, last_csv)) last_csv[0] = 0;
                        std::snprintf(note, sizeof note, "report=%s", last_csv);
                    }
                }
            }
            bool ok = false;
            if (skip) {
                ok = clear_tasks_.skip_step(id, step, code, now);
            } else {
                ok = clear_tasks_.begin_step(id, step, now) &&
                     clear_tasks_.complete_step(id, step, code, now);
            }
            if (!ok) break;
            (void)bi;
        }
        if (!note[0]) {
            if (s->state == pitlane::kTaskFailed) {
                std::snprintf(note, sizeof note, "failed at %s", clr_step_name(static_cast<int>(__builtin_ctz(
                    static_cast<unsigned>(s->failed_mask) ? static_cast<unsigned>(s->failed_mask) : 1u))));
            } else if (s->state == pitlane::kTaskDone) {
                std::snprintf(note, sizeof note, "ok");
            }
        }
        clear_tasks_.finalize(id, now, rows, breaks, note);
    }

    // POST /api/clearing/task: start / run / cancel. The request carries the
    // full clearing-task shape; the synchronous run drives the account snapshot
    // through the ClearPipeline steps.
    bool clear_task_post_env(uint8_t env, const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char action[16]{};
        (void)trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action);
        if (!action[0]) std::snprintf(action, sizeof action, "start");
        if (std::strcmp(action, "cancel") == 0) {
            int64_t id = 0;
            if (!trading_ops::key_i64(req.body, req.body_len, "id", id) || id <= 0) return bad(resp, "id");
            if (!clear_tasks_.cancel_id(static_cast<uint32_t>(id), now_us()))
                return fail(resp, "task not found or already finished");
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"cancelled\",\"task\":");
            render_clear_task_one(o, *clear_tasks_.find(static_cast<uint32_t>(id)));
            o.add("}");
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (std::strcmp(action, "run") == 0) {
            int64_t id = 0;
            if (!trading_ops::key_i64(req.body, req.body_len, "id", id) || id <= 0) return bad(resp, "id");
            pitlane::ClearTaskSlot* s = clear_tasks_.find(static_cast<uint32_t>(id));
            if (!s) return fail(resp, "task not found");
            if (s->state != pitlane::kTaskPending) return fail(resp, "task is not pending");
            char sp[512]{}, resolved[512]{};
            const bool has_stmt =
                trading_ops::key_str(req.body, req.body_len, "statement", sp, sizeof sp) && sp[0] &&
                resolve_input_path(sp, resolved, sizeof resolved);
            const int64_t now = now_us();
            if (!clear_tasks_.start(static_cast<uint32_t>(id), now)) return fail(resp, "cannot start task");
            run_clear_task(static_cast<uint32_t>(id), env, has_stmt ? resolved : nullptr, now);
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"ok\",\"task\":");
            render_clear_task_one(o, *clear_tasks_.find(static_cast<uint32_t>(id)));
            o.add("}");
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (std::strcmp(action, "start") != 0) return bad(resp, "action");
        pitlane::ClearTaskReq rq{};
        rq.action = pitlane::kTaskActionStart;
        rq.mode = pitlane::kTaskModeDaily;
        char mode[16]{};
        if (trading_ops::key_str(req.body, req.body_len, "mode", mode, sizeof mode) && mode[0]) {
            if (std::strcmp(mode, "realsub") == 0 || std::strcmp(mode, "1") == 0)
                rq.mode = pitlane::kTaskModeRealSub;
            else if (std::strcmp(mode, "daily") == 0 || std::strcmp(mode, "2") == 0)
                rq.mode = pitlane::kTaskModeDaily;
            else return bad(resp, "mode");
        }
        int64_t v = 0;
        rq.steps = pitlane::kClearStepsAll;
        if (trading_ops::key_i64(req.body, req.body_len, "steps", v)) {
            if (v <= 0 || v > 0xffff) return bad(resp, "steps");
            rq.steps = static_cast<uint16_t>(v);
        }
        char steps_list[128]{};
        if (trading_ops::key_str(req.body, req.body_len, "step_list", steps_list, sizeof steps_list) && steps_list[0]) {
            uint16_t mask = 0;
            const char* p = steps_list;
            while (*p) {
                while (*p == ',' || *p == ' ' || *p == ';') ++p;
                if (!*p) break;
                const char* b = p;
                while (*p && *p != ',' && *p != ' ' && *p != ';') ++p;
                const std::size_t len = static_cast<std::size_t>(p - b);
                for (int st = 0; st < pitlane::kClearStepCount; ++st) {
                    if (std::strlen(clr_step_name(st)) == len && std::strncmp(clr_step_name(st), b, len) == 0)
                        mask = static_cast<uint16_t>(mask | pitlane::kClearStepBit(st));
                }
            }
            if (mask == 0) return bad(resp, "step_list");
            rq.steps = mask;
        }
        if (trading_ops::key_i64(req.body, req.body_len, "date_from", v)) rq.date_from = static_cast<int32_t>(v);
        if (trading_ops::key_i64(req.body, req.body_len, "date_to", v)) rq.date_to = static_cast<int32_t>(v);
        (void)trading_ops::key_str(req.body, req.body_len, "trader_id", rq.trader_id, sizeof rq.trader_id);
        (void)trading_ops::key_str(req.body, req.body_len, "product_id", rq.product_id, sizeof rq.product_id);
        (void)trading_ops::key_str(req.body, req.body_len, "strategy_id", rq.strategy_id, sizeof rq.strategy_id);
        (void)trading_ops::key_str(req.body, req.body_len, "account", rq.account, sizeof rq.account);
        (void)trading_ops::key_str(req.body, req.body_len, "symbols", rq.symbols, sizeof rq.symbols);
        const uint32_t num = body_acct(req, env);
        if (num == 0) return mode_denied(resp, "account not in this mode");
        rq.acct = num;
        char sp[512]{}, resolved[512]{};
        const bool has_stmt =
            trading_ops::key_str(req.body, req.body_len, "statement", sp, sizeof sp) && sp[0] &&
            resolve_input_path(sp, resolved, sizeof resolved);
        int64_t run = 1;
        (void)trading_ops::key_i64(req.body, req.body_len, "run", run);
        const int64_t now = now_us();
        uint32_t id = 0;
        if (!clear_tasks_.submit(rq, now, &id)) return fail(resp, "invalid clearing task");
        if (run) {
            if (!clear_tasks_.start(id, now)) return fail(resp, "cannot start task");
            run_clear_task(id, env, has_stmt ? resolved : nullptr, now);
        }
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"task\":");
        render_clear_task_one(o, *clear_tasks_.find(id));
        o.add("}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }
    void clear_report_get(uint8_t env, const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        uint32_t want = 0;
        if (!query_acct(req.query, env, want, resp)) return;
        int bi = -1;
        pitlane::ClearingReport rep{};
        if (want) {
            bi = accs_.index_of_num(want);
            if (bi < 0 || bi >= 8 || !clear_board_[bi].read(rep)) {
                fail(resp, "no clearing snapshot for account");
                return;
            }
        } else {
            for (int i = 0; i < accs_.count() && i < 8; ++i) {
                if (accs_.spec(i).env != env) continue;
                if (clear_board_[i].read(rep)) {
                    bi = i;
                    break;
                }
            }
            if (bi < 0) {
                fail(resp, "no clearing snapshot");
                return;
            }
        }
        pitlane::ClearFinalCfg cfg{};
        int64_t v = 0;
        if (trading_ops::query_i64(req.query, "warning", v)) cfg.warning_nav_ppm = v;
        if (trading_ops::query_i64(req.query, "stop", v)) cfg.stop_nav_ppm = v;
        if (trading_ops::query_i64(req.query, "initial", v) && v > 0) cfg.initial_nav_ppm = v;
        pitlane::ClearFinalTable t{};
        if (!pitlane::clear_final_build(rep, cfg, t)) {
            fail(resp, "no settled days in clearing snapshot");
            return;
        }
        char out_path[512]{};
        int64_t export_flag = 0;
        if (trading_ops::query_i64(req.query, "export", export_flag) && export_flag) {
            char dir[512]{};
            trading_ops::conf_sibling(conf_path_, "", dir, sizeof dir);
            std::time_t tt = std::time(nullptr);
            std::tm tm{};
            localtime_r(&tt, &tm);
            std::snprintf(out_path, sizeof out_path, "%sfinal-%04d%02d%02d-%02d%02d%02d-%s.csv", dir,
                          tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec,
                          pitlane::acc_env_name(env));
            if (!pitlane::clear_final_csv(t, out_path)) out_path[0] = 0;
        }
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"acct\":%u,\"id\":", static_cast<unsigned>(rep.acct));
        json_str(o, bi >= 0 ? accs_.spec(bi).id : "");
        o.add(",\"path\":");
        json_str(o, out_path);
        o.add(",\"warning_nav_ppm\":%lld,\"stop_nav_ppm\":%lld,\"initial_nav_ppm\":%lld,"
              "\"total_fees\":%lld,\"total_turnover\":%lld,\"total_trades\":%lld,"
              "\"last_unit_nav_ppm\":%lld,\"last_cum_nav_ppm\":%lld,\"last_cum_pnl\":%lld,"
              "\"last_drawdown_ppm\":%lld,\"last_max_drawdown_ppm\":%lld,\"last_warning_gap_ppm\":%lld,"
              "\"last_stop_gap_ppm\":%lld,\"rows\":[",
              static_cast<long long>(t.warning_nav_ppm), static_cast<long long>(t.stop_nav_ppm),
              static_cast<long long>(t.initial_nav_ppm), static_cast<long long>(t.total_fees),
              static_cast<long long>(t.total_turnover), static_cast<long long>(t.total_trades),
              static_cast<long long>(t.last_unit_nav_ppm), static_cast<long long>(t.last_cum_nav_ppm),
              static_cast<long long>(t.last_cum_pnl), static_cast<long long>(t.last_drawdown_ppm),
              static_cast<long long>(t.last_max_drawdown_ppm), static_cast<long long>(t.last_warning_gap_ppm),
              static_cast<long long>(t.last_stop_gap_ppm));
        for (int i = 0; i < t.rows; ++i) {
            if (i) o.add(",");
            const pitlane::ClearFinalRow& r = t.row[i];
            o.add("{\"date\":%d,\"day_seq\":%u,\"settle_us\":%lld,\"equity\":%lld,\"unit_nav_ppm\":%lld,"
                  "\"cum_nav_ppm\":%lld,\"accu_nav_ppm\":%lld,\"nav_change_ppm\":%lld,\"ytd_ppm\":%lld,"
                  "\"pnl_settle\":%lld,\"pnl_close\":%lld,\"cum_pnl\":%lld,\"scale\":%lld,"
                  "\"drawdown_ppm\":%lld,\"max_drawdown_ppm\":%lld,\"warning_gap_ppm\":%lld,"
                  "\"stop_gap_ppm\":%lld,\"fees\":%lld,\"turnover\":%lld,\"trades\":%lld}",
                  r.date, static_cast<unsigned>(r.day_seq), static_cast<long long>(r.settle_us),
                  static_cast<long long>(r.equity), static_cast<long long>(r.unit_nav_ppm),
                  static_cast<long long>(r.cum_nav_ppm), static_cast<long long>(r.accu_nav_ppm),
                  static_cast<long long>(r.nav_change_ppm), static_cast<long long>(r.ytd_ppm),
                  static_cast<long long>(r.pnl_settle), static_cast<long long>(r.pnl_close),
                  static_cast<long long>(r.cum_pnl), static_cast<long long>(r.scale),
                  static_cast<long long>(r.drawdown_ppm), static_cast<long long>(r.max_drawdown_ppm),
                  static_cast<long long>(r.warning_gap_ppm), static_cast<long long>(r.stop_gap_ppm),
                  static_cast<long long>(r.fees), static_cast<long long>(r.turnover),
                  static_cast<long long>(r.trades));
        }
        o.add("]}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
    }

    bool clear_statement_post(uint8_t env, const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char raw[512]{}, path[512]{};
        if (!trading_ops::key_str(req.body, req.body_len, "path", raw, sizeof raw) ||
            !resolve_input_path(raw, path, sizeof path))
            return bad(resp, "path");
        pitlane::StmtDetailBook book;
        if (!book.load(path)) return fail(resp, "could not read settlement detail");
        book.resolve_names([this](const char* sym) { return resolve_instr_code(sym); });
        int64_t qty_tol = 0, fee_tol = 0, amount_tol = 0;
        (void)trading_ops::key_i64(req.body, req.body_len, "qty_tol", qty_tol);
        (void)trading_ops::key_i64(req.body, req.body_len, "fee_tol", fee_tol);
        (void)trading_ops::key_i64(req.body, req.body_len, "amount_tol", amount_tol);
        char cust_raw[512]{}, cust_path[512]{};
        const bool has_cust =
            trading_ops::key_str(req.body, req.body_len, "custody", cust_raw, sizeof cust_raw) && cust_raw[0];
        if (has_cust && !resolve_input_path(cust_raw, cust_path, sizeof cust_path)) return bad(resp, "custody");
        pitlane::CustodyBook cb;
        const bool have_cust = has_cust && cb.load(cust_path);
        if (have_cust) cb.resolve_names([this](const char* sym) { return resolve_instr_code(sym); });
        const uint32_t num = body_acct(req, env);
        pitlane::ClearingReport rep{};
        int bi = -1;
        bool have_rep = false;
        if (num != 0) {
            bi = accs_.index_of_num(num);
            have_rep = bi >= 0 && bi < 8 && clear_board_[bi].read(rep);
        }
        pitlane::DetailReconOut ro{};
        if (have_rep) pitlane::recon_detail(rep, book, qty_tol, fee_tol, amount_tol, ro);
        pitlane::CustodyReconOut co{};
        if (have_rep && have_cust) pitlane::custody_reconcile(rep, cb.report(), qty_tol, amount_tol, amount_tol, co);
        char out_path[512]{};
        int64_t export_flag = 0;
        if (have_rep && trading_ops::key_i64(req.body, req.body_len, "csv", export_flag) && export_flag > 0) {
            char dir[512]{};
            trading_ops::conf_sibling(conf_path_, "", dir, sizeof dir);
            std::time_t tt = std::time(nullptr);
            std::tm tm{};
            localtime_r(&tt, &tm);
            std::snprintf(out_path, sizeof out_path, "%sdetail-recon-%04d%02d%02d-%02d%02d%02d-%s.csv", dir,
                          tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec,
                          pitlane::acc_env_name(env));
            if (!pitlane::detail_recon_csv(ro, out_path)) out_path[0] = 0;
        }
        const pitlane::StmtDetailSummary sum = book.summary();
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"path\":");
        json_str(o, raw);
        o.add(",\"acct\":%u,\"summary\":{\"rows\":%d,\"symbols\":%d,\"buy_rows\":%d,\"sell_rows\":%d,"
              "\"buy_qty\":%lld,\"sell_qty\":%lld,\"net_qty\":%lld,\"amount\":%lld,\"commission\":%lld,"
              "\"stamp\":%lld,\"transfer\":%lld,\"other_fee\":%lld,\"fee\":%lld,\"total_fee\":%lld},"
              "\"symbols\":[",
              static_cast<unsigned>(num), sum.rows, sum.symbols, sum.buy_rows, sum.sell_rows,
              static_cast<long long>(sum.buy_qty), static_cast<long long>(sum.sell_qty),
              static_cast<long long>(sum.net_qty), static_cast<long long>(sum.amount),
              static_cast<long long>(sum.commission), static_cast<long long>(sum.stamp),
              static_cast<long long>(sum.transfer), static_cast<long long>(sum.other_fee),
              static_cast<long long>(sum.fee), static_cast<long long>(sum.total_fee()));
        for (int i = 0; i < book.symbols(); ++i) {
            if (i) o.add(",");
            const pitlane::StmtSymbolAgg& a = book.symbol(i);
            o.add("{\"symbol\":");
            json_str(o, a.symbol);
            o.add(",\"name\":%u,\"rows\":%d,\"buy_qty\":%lld,\"sell_qty\":%lld,\"net_qty\":%lld,"
                  "\"buy_amount\":%lld,\"sell_amount\":%lld,\"commission\":%lld,\"stamp\":%lld,"
                  "\"transfer\":%lld,\"other_fee\":%lld,\"fee\":%lld,\"total_fee\":%lld}",
                  static_cast<unsigned>(a.name), a.rows, static_cast<long long>(a.buy_qty),
                  static_cast<long long>(a.sell_qty), static_cast<long long>(a.net_qty),
                  static_cast<long long>(a.buy_amount), static_cast<long long>(a.sell_amount),
                  static_cast<long long>(a.commission), static_cast<long long>(a.stamp),
                  static_cast<long long>(a.transfer), static_cast<long long>(a.other_fee),
                  static_cast<long long>(a.fee), static_cast<long long>(a.total_fee()));
        }
        o.add("],\"recon\":{\"have\":%u,\"checked\":%d,\"qty_breaks\":%d,\"fee_breaks\":%d,"
              "\"amount_breaks\":%d,\"path\":",
              have_rep ? 1u : 0u, ro.checked, ro.qty_breaks, ro.fee_breaks, ro.amount_breaks);
        json_str(o, out_path);
        o.add(",\"lines\":[");
        for (int i = 0; i < ro.count; ++i) {
            if (i) o.add(",");
            const pitlane::DetailReconLine& l = ro.line[i];
            o.add("{\"symbol\":");
            json_str(o, l.symbol);
            o.add(",\"name\":%u,\"present\":%u,\"clr_qty\":%lld,\"stmt_qty\":%lld,\"dqty\":%lld,"
                  "\"clr_fee\":%lld,\"stmt_fee\":%lld,\"dfee\":%lld,\"clr_amount\":%lld,"
                  "\"stmt_amount\":%lld,\"damount\":%lld,\"qty_bad\":%u,\"fee_bad\":%u,\"amount_bad\":%u}",
                  static_cast<unsigned>(l.name), static_cast<unsigned>(l.present),
                  static_cast<long long>(l.clr_qty), static_cast<long long>(l.stmt_qty),
                  static_cast<long long>(l.dqty), static_cast<long long>(l.clr_fee),
                  static_cast<long long>(l.stmt_fee), static_cast<long long>(l.dfee),
                  static_cast<long long>(l.clr_amount), static_cast<long long>(l.stmt_amount),
                  static_cast<long long>(l.damount), l.qty_bad ? 1u : 0u, l.fee_bad ? 1u : 0u,
                  l.amount_bad ? 1u : 0u);
        }
        o.add("]},\"custody\":{\"have\":%u,\"loaded\":%u,\"nav_bad\":%u,\"shares_bad\":%u,"
              "\"asset_bad\":%u,\"c_nav_ppm\":%lld,\"k_nav_ppm\":%lld,\"nav_diff_ppm\":%lld,"
              "\"c_equity\":%lld,\"k_net_asset\":%lld,\"equity_diff\":%lld,\"c_shares\":%lld,"
              "\"k_shares\":%lld,\"shares_diff\":%lld,\"breaks\":%d,\"assets\":%d,"
              "\"product\":",
              have_cust ? 1u : 0u, co.loaded ? 1u : 0u, co.nav_bad ? 1u : 0u, co.shares_bad ? 1u : 0u,
              co.asset_bad ? 1u : 0u, static_cast<long long>(co.c_nav_ppm),
              static_cast<long long>(co.k_nav_ppm), static_cast<long long>(co.nav_diff_ppm),
              static_cast<long long>(co.c_equity), static_cast<long long>(co.k_net_asset),
              static_cast<long long>(co.equity_diff), static_cast<long long>(co.c_shares),
              static_cast<long long>(co.k_shares), static_cast<long long>(co.shares_diff), co.breaks,
              cb.report().assets);
        json_str(o, cb.report().product);
        o.add(",\"class_a_shares\":%lld,\"class_b_shares\":%lld,\"class_a_nav_ppm\":%lld,\"class_b_nav_ppm\":%lld,\"lines\":[",
              static_cast<long long>(cb.report().class_a_shares),
              static_cast<long long>(cb.report().class_b_shares),
              static_cast<long long>(cb.report().class_a_nav_ppm),
              static_cast<long long>(cb.report().class_b_nav_ppm));
        for (int i = 0; i < co.count; ++i) {
            if (i) o.add(",");
            const pitlane::CustodyReconLine& l = co.line[i];
            o.add("{\"symbol\":");
            json_str(o, l.symbol);
            o.add(",\"name\":%u,\"present\":%u,\"clr_qty\":%lld,\"custody_qty\":%lld,\"dqty\":%lld,"
                  "\"bad\":%u}",
                  static_cast<unsigned>(l.name), static_cast<unsigned>(l.present),
                  static_cast<long long>(l.clr_qty), static_cast<long long>(l.custody_qty),
                  static_cast<long long>(l.dqty), l.bad ? 1u : 0u);
        }
        o.add("]},\"rows\":[");
        const int dr = book.rows() < 200 ? book.rows() : 200;
        for (int i = 0; i < dr; ++i) {
            if (i) o.add(",");
            const pitlane::StmtDetailRow& r = book.row(i);
            o.add("{\"acct\":");
            json_str(o, r.acct);
            o.add(",\"trader\":");
            json_str(o, r.trader);
            o.add(",\"product\":");
            json_str(o, r.product);
            o.add(",\"strategy\":");
            json_str(o, r.strategy);
            o.add(",\"symbol\":");
            json_str(o, r.symbol);
            o.add(",\"date\":");
            json_str(o, r.date);
            o.add(",\"name\":%u,\"side\":%u,\"qty\":%lld,\"price\":%lld,\"amount\":%lld,"
                  "\"total_fee\":%lld}",
                  static_cast<unsigned>(r.name), static_cast<unsigned>(r.side),
                  static_cast<long long>(r.qty), static_cast<long long>(r.price),
                  static_cast<long long>(r.amount),
                  static_cast<long long>(r.commission + r.stamp + r.transfer + r.other_fee + r.fee));
        }
        o.add("]}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    // ---- strategy following --------------------------------------------------

    bool follow_resolve_conf(const char* in, char* out, int cap) const noexcept {
        if (in && in[0]) return resolve_input_path(in, out, cap);
        char def[512]{};
        trading_ops::conf_sibling(conf_path_, "following.conf", def, sizeof def);
        if (::access(def, R_OK) == 0) {
            std::snprintf(out, static_cast<std::size_t>(cap), "%s", def);
            return true;
        }
        std::snprintf(out, static_cast<std::size_t>(cap), "run/following.conf");
        return ::access(out, R_OK) == 0;
    }

    void render_following(const char* path_raw, const char* back_raw, const char* live_raw, bool do_export,
                          const char* out_raw, pitlane::HttpResp& resp, const char* msg, uint8_t env = 0,
                          const char* mark_raw = nullptr, const char* bar_raw = nullptr,
                          const char* source_raw = nullptr, int nmin_raw = 0,
                          const char* scale_raw = nullptr) noexcept {
        char conf_path[512]{};
        if (!follow_resolve_conf(path_raw, conf_path, sizeof conf_path)) {
            if (path_raw && path_raw[0]) {
                fail(resp, "following.conf not found");
                return;
            }
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"following.conf not found\",\"loaded\":0,\"path\":\"\","
                  "\"trades\":[],\"report\":{\"rows\":0},\"positions\":[],\"targets\":[],\"fills\":[],\"marks\":[]}");
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return;
        }
        pitlane::FollowConf conf;
        const bool loaded = pitlane::follow_conf_load(conf_path, conf);
        if (scale_raw && scale_raw[0])
            conf.cfg.scale_mode = pitlane::follow_conf_detail::parse_scale(scale_raw);
        if (!loaded && (!back_raw || !back_raw[0]) && (!live_raw || !live_raw[0])) {
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"ok\",\"loaded\":0,\"path\":");
            json_str(o, conf_path);
            o.add(",\"trades\":[],\"report\":{\"rows\":0},\"positions\":[],\"targets\":[],\"fills\":[],\"marks\":[]}");
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return;
        }
        pitlane::FollowBackPoint back_rows[512]{};
        pitlane::FollowLivePoint live_rows[512]{};
        int nb = conf.n_back;
        int nl = conf.n_live;
        for (int i = 0; i < nb; ++i) back_rows[i] = conf.back[i];
        for (int i = 0; i < nl; ++i) live_rows[i] = conf.live[i];
        char back_path[512]{}, live_path[512]{};
        if (back_raw && back_raw[0]) {
            if (!resolve_input_path(back_raw, back_path, sizeof back_path)) {
                bad(resp, "back_path");
                return;
            }
            const int n = pitlane::follow_load_back_csv(back_path, back_rows, 512);
            if (n > 0) nb = n;
        }
        if (live_raw && live_raw[0]) {
            if (!resolve_input_path(live_raw, live_path, sizeof live_path)) {
                bad(resp, "live_path");
                return;
            }
            const int n = pitlane::follow_load_live_csv(live_path, live_rows, 512);
            if (n > 0) nl = n;
        }
        pitlane::FollowBook book;
        pitlane::follow_conf_apply(conf, book);
        const char* source = (source_raw && source_raw[0]) ? source_raw : conf.source;
        pitlane::ClearingReport live_rep{};
        bool have_live_book = false;
        if (source && std::strcmp(source, "book") == 0) {
            for (int i = 0; i < accs_.count() && i < 8; ++i) {
                if (accs_.spec(i).env != env) continue;
                if (clear_board_[i].read(live_rep)) {
                    have_live_book = true;
                    break;
                }
            }
            if (have_live_book) {
                for (int r = 0; r < live_rep.rows; ++r) {
                    const int64_t qty = live_rep.row[r].long_qty - live_rep.row[r].short_qty;
                    const int64_t cost = live_rep.row[r].long_qty > 0 ? live_rep.row[r].avg_long
                                                                     : live_rep.row[r].avg_short;
                    if (live_rep.row[r].name && qty != 0)
                        book.set_prev(live_rep.row[r].name, qty, cost > 0 ? cost : live_rep.row[r].mark, 1);
                }
            }
        }
        pitlane::FollowMark mark_mode = conf.mark_mode;
        if (mark_raw && mark_raw[0]) mark_mode = pitlane::follow_conf_detail::parse_mark(mark_raw);
        const int nmin = nmin_raw > 0 ? nmin_raw : (conf.nmin > 0 ? conf.nmin : 30);
        char bar_path[512]{};
        const char* bar_use = (bar_raw && bar_raw[0]) ? bar_raw : conf.bar_path;
        pitlane::FollowBarRow bars[1024]{};
        int nbars = 0;
        if (bar_use && bar_use[0] && resolve_input_path(bar_use, bar_path, sizeof bar_path))
            nbars = pitlane::follow_load_bars_csv(bar_path, bars, 1024);
        uint32_t names[64]{};
        int64_t marks[64]{};
        int nm = 0;
        for (int i = 0; i < conf.n_mark && nm < 64; ++i) {
            if (!book.find(conf.mark[i].name) && !(have_live_book)) continue;
            names[nm] = conf.mark[i].name;
            marks[nm] = pitlane::follow_mark_from_bars(bars, nbars, conf.mark[i].name, mark_mode, nmin,
                                                       conf.mark[i].px);
            ++nm;
        }
        if (have_live_book) {
            for (int r = 0; r < live_rep.rows && nm < 64; ++r) {
                bool seen = false;
                for (int k = 0; k < nm; ++k)
                    if (names[k] == live_rep.row[r].name) seen = true;
                if (seen || live_rep.row[r].name == 0) continue;
                names[nm] = live_rep.row[r].name;
                marks[nm] = pitlane::follow_mark_from_bars(bars, nbars, live_rep.row[r].name, mark_mode, nmin,
                                                           live_rep.row[r].mark);
                ++nm;
            }
        }
        int64_t long_mv = 0, gross_mv = 0;
        if (have_live_book) {
            for (int r = 0; r < live_rep.rows; ++r) {
                const int64_t mv = live_rep.row[r].market_value;
                if (live_rep.row[r].long_qty > 0) long_mv += mv > 0 ? mv : -mv;
                gross_mv += mv > 0 ? mv : -mv;
            }
        } else {
            for (int i = 0; i < conf.n_pos; ++i) {
                int64_t px = 0;
                for (int k = 0; k < conf.n_mark; ++k)
                    if (conf.mark[k].name == conf.pos[i].name) px = conf.mark[k].px;
                const int64_t mv = (px > 0 ? px : conf.pos[i].cost) * (conf.pos[i].qty > 0 ? conf.pos[i].qty : -conf.pos[i].qty) *
                                   (conf.pos[i].mult > 0 ? conf.pos[i].mult : 1) / pitlane::kFollowPxScale;
                if (conf.pos[i].qty > 0) long_mv += mv;
                gross_mv += mv;
            }
        }
        int64_t scale = pitlane::follow_scale_of(conf.cfg, long_mv, gross_mv);
        if (scale <= 0) scale = conf.cfg.fixed_scale > 0 ? conf.cfg.fixed_scale : 1000000;
        pitlane::FollowTradeRow trades[64]{};
        const int nt = pitlane::follow_trade_rows(book, names, marks, nm, pitlane::kFollowPpm, scale, trades, 64);
        pitlane::FollowReport rep{};
        const bool have_report = pitlane::follow_report_build(back_rows, nb, live_rows, nl, rep);
        char out_path[512]{};
        if (do_export && have_report) {
            if (out_raw && out_raw[0]) {
                if (!tape_path_ok(out_raw)) {
                    bad(resp, "out");
                    return;
                }
                std::snprintf(out_path, sizeof out_path, "%s", out_raw);
            } else {
                char dir[512]{};
                trading_ops::conf_sibling(conf_path_, "", dir, sizeof dir);
                std::time_t tt = std::time(nullptr);
                std::tm tm{};
                localtime_r(&tt, &tm);
                std::snprintf(out_path, sizeof out_path, "%sfollowing-%04d%02d%02d-%02d%02d%02d.csv", dir,
                              tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
            }
            if (!pitlane::follow_report_csv(rep, out_path)) out_path[0] = 0;
        }
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"%s\",\"loaded\":%u,\"path\":", msg ? msg : "ok", loaded ? 1u : 0u);
        json_str(o, conf_path);
        o.add(",\"name\":");
        json_str(o, conf.name);
        o.add(",\"cfg\":{\"mode\":%u,\"scale_mode\":%u,\"fixed_scale\":%lld,\"fund_shares\":%lld,"
              "\"unit_nav_ppm\":%lld,\"trade_cost_ppm\":%lld,\"stamp_ppm\":%lld,\"active_scale\":%lld,"
              "\"mark_mode\":%u,\"nmin\":%d,\"source\":",
              static_cast<unsigned>(conf.cfg.mode), static_cast<unsigned>(conf.cfg.scale_mode),
              static_cast<long long>(conf.cfg.fixed_scale), static_cast<long long>(conf.cfg.fund_shares),
              static_cast<long long>(conf.cfg.unit_nav_ppm), static_cast<long long>(conf.cfg.trade_cost_ppm),
              static_cast<long long>(conf.cfg.stamp_ppm), static_cast<long long>(scale),
              static_cast<unsigned>(mark_mode), nmin);
        json_str(o, source && source[0] ? source : "conf");
        o.add("},\"positions\":[");
        if (have_live_book) {
            int pn = 0;
            for (int r = 0; r < live_rep.rows && pn < 64; ++r) {
                const int64_t qty = live_rep.row[r].long_qty - live_rep.row[r].short_qty;
                if (!live_rep.row[r].name || qty == 0) continue;
                if (pn) o.add(",");
                const int64_t cost = live_rep.row[r].long_qty > 0 ? live_rep.row[r].avg_long
                                                                 : live_rep.row[r].avg_short;
                o.add("{\"name\":%u,\"qty\":%lld,\"cost\":%lld,\"mult\":%lld}",
                      static_cast<unsigned>(live_rep.row[r].name), static_cast<long long>(qty),
                      static_cast<long long>(cost > 0 ? cost : live_rep.row[r].mark), 1ll);
                ++pn;
            }
        } else {
            for (int i = 0; i < conf.n_pos && i < 64; ++i) {
                if (i) o.add(",");
                o.add("{\"name\":%u,\"qty\":%lld,\"cost\":%lld,\"mult\":%lld}", static_cast<unsigned>(conf.pos[i].name),
                      static_cast<long long>(conf.pos[i].qty), static_cast<long long>(conf.pos[i].cost),
                      static_cast<long long>(conf.pos[i].mult));
            }
        }
        o.add("],\"targets\":[");
        for (int i = 0; i < conf.n_target && i < 64; ++i) {
            if (i) o.add(",");
            const pitlane::FollowTarget& t = conf.target[i];
            o.add("{\"name\":%u,\"mode\":%u,\"qty\":%lld,\"weight_ppm\":%lld,\"px\":%lld,\"mult\":%lld}",
                  static_cast<unsigned>(t.name), static_cast<unsigned>(t.mode), static_cast<long long>(t.qty),
                  static_cast<long long>(t.weight_ppm), static_cast<long long>(t.px), static_cast<long long>(t.mult));
        }
        o.add("],\"fills\":[");
        for (int i = 0; i < conf.n_fill && i < 128; ++i) {
            if (i) o.add(",");
            const pitlane::FollowFill& f = conf.fill[i].fill;
            o.add("{\"name\":%u,\"side\":%u,\"qty\":%lld,\"px\":%lld,\"fee\":%lld}",
                  static_cast<unsigned>(f.name), static_cast<unsigned>(f.side), static_cast<long long>(f.qty),
                  static_cast<long long>(f.px), static_cast<long long>(f.fee));
        }
        o.add("],\"marks\":[");
        for (int i = 0; i < nm; ++i) {
            if (i) o.add(",");
            o.add("{\"name\":%u,\"px\":%lld}", static_cast<unsigned>(names[i]), static_cast<long long>(marks[i]));
        }
        o.add("],\"trades\":[");
        for (int i = 0; i < nt; ++i) {
            if (i) o.add(",");
            const pitlane::FollowTradeRow& r = trades[i];
            o.add("{\"name\":%u,\"pre_qty\":%lld,\"pre_cost\":%lld,\"qty\":%lld,\"cost_basis\":%lld,"
                  "\"target_qty\":%lld,\"mult\":%lld,\"buy_qty\":%lld,\"buy_amount\":%lld,\"avg_buy\":%lld,"
                  "\"sell_qty\":%lld,\"sell_amount\":%lld,\"avg_sell\":%lld,\"fees\":%lld,"
                  "\"holding\":%lld,\"buy\":%lld,\"sell\":%lld,\"cost\":%lld,\"floating\":%lld,"
                  "\"local_pnl\":%lld,\"base_pnl\":%lld,\"rate_ppm\":%lld,\"has_fill\":%u,\"has_trade\":%u}",
                  static_cast<unsigned>(r.name), static_cast<long long>(r.pre_qty),
                  static_cast<long long>(r.pre_cost), static_cast<long long>(r.qty),
                  static_cast<long long>(r.cost_basis), static_cast<long long>(r.target_qty),
                  static_cast<long long>(r.mult), static_cast<long long>(r.buy_qty),
                  static_cast<long long>(r.buy_amount), static_cast<long long>(r.avg_buy),
                  static_cast<long long>(r.sell_qty), static_cast<long long>(r.sell_amount),
                  static_cast<long long>(r.avg_sell), static_cast<long long>(r.fees),
                  static_cast<long long>(r.holding), static_cast<long long>(r.buy),
                  static_cast<long long>(r.sell), static_cast<long long>(r.cost),
                  static_cast<long long>(r.floating), static_cast<long long>(r.local_pnl),
                  static_cast<long long>(r.base_pnl), static_cast<long long>(r.rate_ppm),
                  r.has_fill ? 1u : 0u, r.has_trade ? 1u : 0u);
        }
        o.add("],\"report\":{\"have\":%u,\"rows\":%d,\"months\":%d,\"first_day\":%lld,\"last_day\":%lld,"
              "\"back_return_ppm\":%lld,\"live_return_ppm\":%lld,\"diff_ppm\":%lld,\"sum_diff_ppm\":%lld,"
              "\"tracking_ppm\":%lld,\"max_abs_diff_ppm\":%lld,\"back_max_dd_ppm\":%lld,"
              "\"live_max_dd_ppm\":%lld,\"back_real_dd_ppm\":%lld,\"live_real_dd_ppm\":%lld,"
              "\"win_days\":%lld,\"live_days\":%lld,\"path\":",
              have_report ? 1u : 0u, rep.rows, rep.months, static_cast<long long>(rep.first_day),
              static_cast<long long>(rep.last_day), static_cast<long long>(rep.back_return_ppm),
              static_cast<long long>(rep.live_return_ppm), static_cast<long long>(rep.diff_ppm),
              static_cast<long long>(rep.sum_diff_ppm), static_cast<long long>(rep.tracking_ppm),
              static_cast<long long>(rep.max_abs_diff_ppm), static_cast<long long>(rep.back_max_dd_ppm),
              static_cast<long long>(rep.live_max_dd_ppm), static_cast<long long>(rep.back_real_dd_ppm),
              static_cast<long long>(rep.live_real_dd_ppm), static_cast<long long>(rep.win_days),
              static_cast<long long>(rep.live_days));
        json_str(o, out_path);
        o.add(",\"month\":[");
        for (int i = 0; i < rep.months && i < 120; ++i) {
            if (i) o.add(",");
            const pitlane::FollowMonthRow& m = rep.month[i];
            o.add("{\"month\":%d,\"first_day\":%d,\"last_day\":%d,\"rows\":%d,\"back_return_ppm\":%lld,"
                  "\"live_return_ppm\":%lld,\"diff_ppm\":%lld}",
                  m.month, m.first_day, m.last_day, m.rows, static_cast<long long>(m.back_return_ppm),
                  static_cast<long long>(m.live_return_ppm), static_cast<long long>(m.diff_ppm));
        }
        o.add("],\"row\":[");
        const int rr = rep.rows < 240 ? rep.rows : 240;
        for (int i = 0; i < rr; ++i) {
            if (i) o.add(",");
            const pitlane::FollowReportRow& r = rep.row[i];
            o.add("{\"day\":%d,\"back_day_ppm\":%lld,\"back_sum_ppm\":%lld,\"live_day_ppm\":%lld,"
                  "\"live_sum_ppm\":%lld,\"diff_ppm\":%lld,\"sum_diff_ppm\":%lld,\"nav_gap_ppm\":%lld,"
                  "\"back_dd_ppm\":%lld,\"back_max_dd_ppm\":%lld,\"live_dd_ppm\":%lld,\"live_max_dd_ppm\":%lld,"
                  "\"back_real_dd_ppm\":%lld,\"live_real_dd_ppm\":%lld,\"month_back_ppm\":%lld,"
                  "\"month_live_ppm\":%lld,\"has_back\":%u,\"has_live\":%u}",
                  r.day, static_cast<long long>(r.back_day_ppm), static_cast<long long>(r.back_sum_ppm),
                  static_cast<long long>(r.live_day_ppm), static_cast<long long>(r.live_sum_ppm),
                  static_cast<long long>(r.diff_ppm), static_cast<long long>(r.sum_diff_ppm),
                  static_cast<long long>(r.nav_gap_ppm), static_cast<long long>(r.back_dd_ppm),
                  static_cast<long long>(r.back_max_dd_ppm), static_cast<long long>(r.live_dd_ppm),
                  static_cast<long long>(r.live_max_dd_ppm), static_cast<long long>(r.back_real_dd_ppm),
                  static_cast<long long>(r.live_real_dd_ppm), static_cast<long long>(r.month_back_ppm),
                  static_cast<long long>(r.month_live_ppm), static_cast<unsigned>(r.has_back),
                  static_cast<unsigned>(r.has_live));
        }
        o.add("]}}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
    }

    bool following_post(uint8_t env, const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char action[16]{};
        (void)trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action);
        if (!action[0]) std::snprintf(action, sizeof action, "evaluate");
        if (std::strcmp(action, "evaluate") != 0 && std::strcmp(action, "export") != 0 &&
            std::strcmp(action, "reload") != 0)
            return bad(resp, "action");
        char path[512]{}, back[512]{}, live[512]{}, out[512]{}, mark[32]{}, bars[512]{}, source[16]{}, scale[16]{};
        (void)trading_ops::key_str(req.body, req.body_len, "path", path, sizeof path);
        (void)trading_ops::key_str(req.body, req.body_len, "back_path", back, sizeof back);
        (void)trading_ops::key_str(req.body, req.body_len, "live_path", live, sizeof live);
        (void)trading_ops::key_str(req.body, req.body_len, "out", out, sizeof out);
        (void)trading_ops::key_str(req.body, req.body_len, "mark_mode", mark, sizeof mark);
        (void)trading_ops::key_str(req.body, req.body_len, "bar_path", bars, sizeof bars);
        (void)trading_ops::key_str(req.body, req.body_len, "source", source, sizeof source);
        (void)trading_ops::key_str(req.body, req.body_len, "scale", scale, sizeof scale);
        int64_t exp = 0, nmin = 0;
        const bool do_export = std::strcmp(action, "export") == 0 ||
                               (trading_ops::key_i64(req.body, req.body_len, "export", exp) && exp != 0);
        (void)trading_ops::key_i64(req.body, req.body_len, "nmin", nmin);
        render_following(path, back, live, do_export, out, resp,
                         std::strcmp(action, "reload") == 0 ? "reloaded" : (do_export ? "exported" : "ok"), env, mark,
                         bars, source, static_cast<int>(nmin), scale);
        return true;
    }

    bool clear_etf_post(uint8_t env, const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char raw[512]{}, path[512]{}, side[16]{};
        int64_t units = 0, apply = 0;
        if (!trading_ops::key_str(req.body, req.body_len, "path", raw, sizeof raw) ||
            !resolve_input_path(raw, path, sizeof path))
            return bad(resp, "path");
        (void)trading_ops::key_str(req.body, req.body_len, "side", side, sizeof side);
        (void)trading_ops::key_i64(req.body, req.body_len, "units", units);
        (void)trading_ops::key_i64(req.body, req.body_len, "apply", apply);
        pitlane::EtfBasket basket{};
        pitlane::EtfComp comps[pitlane::kEtfMaxLegs]{};
        const int nc = pitlane::etf_load_basket(path, basket, comps, pitlane::kEtfMaxLegs);
        if (nc <= 0 || basket.min_units <= 0) return fail(resp, "could not read basket");
        if (units <= 0) units = basket.min_units;
        const bool purchase = std::strcmp(side, "redeem") != 0 && std::strcmp(side, "redemption") != 0;
        pitlane::EtfPrOut out{};
        if (!pitlane::etf_expand(basket, comps, nc, units, purchase, out)) return fail(resp, "expand failed");
        int64_t seq = 0;
        if (apply && out.net_cash != 0) {
            const uint32_t acct = body_acct(req, env);
            if (acct == 0) return mode_denied(resp, "account not in this mode");
            const uint8_t kind = out.net_cash > 0 ? pitlane::kClrDeposit : pitlane::kClrWithdraw;
            const int64_t amt = out.net_cash > 0 ? out.net_cash : -out.net_cash;
            if (!submit_cash(acct, kind, "", amt, seq)) {
                static const char kBusy[] = "{\"code\":4,\"msg\":\"book queue full\"}";
                resp.json(503, kBusy, sizeof kBusy - 1);
                return true;
            }
        }
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"path\":");
        json_str(o, raw);
        o.add(",\"side\":\"%s\",\"units\":%lld,\"baskets\":%d,\"estimate_cash\":%lld,\"cash_dif_used\":%lld,"
              "\"cash_sub\":%lld,\"transfer_fee\":%lld,\"net_cash\":%lld,\"applied\":%u,\"seq\":%lld,\"leg\":[",
              purchase ? "purchase" : "redeem", static_cast<long long>(units), out.baskets,
              static_cast<long long>(out.estimate_cash), static_cast<long long>(out.cash_dif_used),
              static_cast<long long>(out.cash_sub), static_cast<long long>(out.transfer_fee),
              static_cast<long long>(out.net_cash), apply ? 1u : 0u, static_cast<long long>(seq));
        for (int i = 0; i < out.legs; ++i) {
            if (i) o.add(",");
            const pitlane::EtfLeg& lg = out.leg[i];
            o.add("{\"name\":%u,\"side\":%u,\"qty\":%lld,\"px\":%lld,\"cash\":%lld,\"fee\":%lld,"
                  "\"cash_sub\":%u,\"t2_cover\":%u}",
                  static_cast<unsigned>(lg.name), static_cast<unsigned>(lg.side), static_cast<long long>(lg.qty),
                  static_cast<long long>(lg.px), static_cast<long long>(lg.cash), static_cast<long long>(lg.fee),
                  static_cast<unsigned>(lg.cash_sub), static_cast<unsigned>(lg.t2_cover));
        }
        o.add("]}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    bool clear_fee_split_post(uint8_t env, const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        (void)env;
        char raw[512]{}, path[512]{};
        int64_t total = 0;
        if (!trading_ops::key_str(req.body, req.body_len, "path", raw, sizeof raw) ||
            !resolve_input_path(raw, path, sizeof path))
            return bad(resp, "path");
        (void)trading_ops::key_i64(req.body, req.body_len, "total_fee", total);
        pitlane::StmtDetailBook book;
        if (!book.load(path)) return fail(resp, "cannot read statement");
        book.resolve_names([this](const char* sym) { return resolve_instr_code(sym); });
        pitlane::FeeSplitIn in[pitlane::kFeeSplitMax]{};
        const int nsym = book.symbols() < pitlane::kFeeSplitMax ? book.symbols() : pitlane::kFeeSplitMax;
        for (int i = 0; i < nsym; ++i) {
            const pitlane::StmtSymbolAgg& a = book.symbol(i);
            in[i].name = a.name;
            in[i].amount = a.amount();
            in[i].qty = a.buy_qty + a.sell_qty;
        }
        pitlane::FeeSplitOut out[pitlane::kFeeSplitMax]{};
        const int n = pitlane::fee_split_day(in, nsym, total, out, pitlane::kFeeSplitMax);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"path\":");
        json_str(o, raw);
        o.add(",\"total_fee\":%lld,\"rows\":%d,\"split\":[", static_cast<long long>(total), n);
        for (int i = 0; i < n; ++i) {
            if (i) o.add(",");
            o.add("{\"name\":%u,\"symbol\":", static_cast<unsigned>(out[i].name));
            json_str(o, book.symbol(i).symbol);
            o.add(",\"amount\":%lld,\"qty\":%lld,\"fee\":%lld}", static_cast<long long>(in[i].amount),
                  static_cast<long long>(in[i].qty), static_cast<long long>(out[i].fee));
        }
        o.add("]}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    bool handle_clear(const pitlane::OpsSession& sess, const pitlane::HttpReq& req,
                      pitlane::HttpResp& resp) noexcept {
        if (std::strcmp(req.path, "/api/clearing/cash") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            const uint8_t env = sess_env(sess);
            char action[12]{}, acct[24]{}, ccy[8]{};
            int64_t amount = 0;
            if (!trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action) ||
                !trading_ops::key_i64(req.body, req.body_len, "amount", amount) || amount <= 0) {
                return bad(resp, "action/amount");
            }
            const bool is_deposit = std::strcmp(action, "deposit") == 0;
            const bool is_withdraw = std::strcmp(action, "withdraw") == 0;
            if (!is_deposit && !is_withdraw) return bad(resp, "action");
            (void)trading_ops::key_str(req.body, req.body_len, "acct", acct, sizeof acct);
            (void)trading_ops::key_str(req.body, req.body_len, "ccy", ccy, sizeof ccy);
            uint32_t num = acct[0] ? accs_.resolve(acct) : 0;
            if (num == 0) {
                for (int i = 0; i < accs_.count(); ++i) {
                    if (accs_.spec(i).env == env) {
                        num = accs_.spec(i).num;
                        break;
                    }
                }
            }
            if (num == 0 || !acct_env_ok(num, env)) return mode_denied(resp, "account not in this mode");
            const int ai = accs_.index_of_num(num);
            const char* code = ccy[0] ? ccy : (ai >= 0 ? accs_.spec(ai).ccy : "CNY");
            int64_t seq = 0;
            if (!submit_cash(num, is_withdraw ? pitlane::kClrWithdraw : pitlane::kClrDeposit, code, amount, seq)) {
                static const char kBusy[] = "{\"code\":4,\"msg\":\"cash queue full\"}";
                resp.json(503, kBusy, sizeof kBusy - 1);
                return true;
            }
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"queued\",\"seq\":%lld,\"acct\":%u}", static_cast<long long>(seq),
                  static_cast<unsigned>(num));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }

        if (std::strcmp(req.path, "/api/clearing/corp") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            const uint8_t env = sess_env(sess);
            int64_t name = 0;
            int64_t event_id = 0;
            int64_t kind = 0;
            if (!trading_ops::key_i64(req.body, req.body_len, "name", name) || name <= 0 ||
                !trading_ops::key_i64(req.body, req.body_len, "event_id", event_id) || event_id <= 0 ||
                !trading_ops::key_i64(req.body, req.body_len, "kind", kind) || kind < 1 || kind > 3) {
                return bad(resp, "name/event_id/kind");
            }
            CashJob j{};
            j.name = static_cast<uint32_t>(name);
            j.event_id = event_id;
            j.corp_kind = static_cast<uint8_t>(kind);
            j.per10_cash = j.per10_stock = 0;
            j.num = 1;
            j.den = 1;
            j.tax_ppm = 100000;
            (void)trading_ops::key_i64(req.body, req.body_len, "per10_cash", j.per10_cash);
            (void)trading_ops::key_i64(req.body, req.body_len, "per10_stock", j.per10_stock);
            (void)trading_ops::key_i64(req.body, req.body_len, "num", j.num);
            (void)trading_ops::key_i64(req.body, req.body_len, "den", j.den);
            (void)trading_ops::key_i64(req.body, req.body_len, "tax_ppm", j.tax_ppm);
            if (j.num <= 0 || j.den <= 0 || j.tax_ppm < 0) return bad(resp, "ratio/tax");
            j.acct = body_acct(req, env);
            if (j.acct == 0) return mode_denied(resp, "account not in this mode");
            j.kind = kJobCorp;
            if (!enqueue_book(j)) {
                static const char kBusy[] = "{\"code\":4,\"msg\":\"book queue full\"}";
                resp.json(503, kBusy, sizeof kBusy - 1);
                return true;
            }
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"queued\",\"seq\":%lld,\"acct\":%u}", static_cast<long long>(j.seq),
                  static_cast<unsigned>(j.acct));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }

        if (std::strcmp(req.path, "/api/clearing/expense") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            const uint8_t env = sess_env(sess);
            char action[16]{};
            int64_t amount = 0;
            if (!trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action) ||
                !trading_ops::key_i64(req.body, req.body_len, "amount", amount) || amount == 0) {
                return bad(resp, "action/amount");
            }
            CashJob j{};
            if (std::strcmp(action, "interest") == 0) {
                j.kind = kJobInterest;
            } else if (std::strcmp(action, "mgmt") == 0) {
                j.kind = kJobExpense;
                j.expense_kind = pitlane::kClrMgmtFee;
            } else if (std::strcmp(action, "custody") == 0) {
                j.kind = kJobExpense;
                j.expense_kind = pitlane::kClrCustodyFee;
            } else if (std::strcmp(action, "sales") == 0) {
                j.kind = kJobExpense;
                j.expense_kind = pitlane::kClrSalesFee;
            } else if (std::strcmp(action, "other") == 0) {
                j.kind = kJobExpense;
                j.expense_kind = pitlane::kClrOtherFee;
            } else {
                return bad(resp, "action");
            }
            j.amount = amount;
            j.acct = body_acct(req, env);
            if (j.acct == 0) return mode_denied(resp, "account not in this mode");
            if (!enqueue_book(j)) {
                static const char kBusy[] = "{\"code\":4,\"msg\":\"book queue full\"}";
                resp.json(503, kBusy, sizeof kBusy - 1);
                return true;
            }
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"queued\",\"seq\":%lld,\"acct\":%u}", static_cast<long long>(j.seq),
                  static_cast<unsigned>(j.acct));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }

        if (std::strcmp(req.path, "/api/clearing/shares") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            const uint8_t env = sess_env(sess);
            char action[16]{};
            int64_t shares = 0;
            if (!trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action) ||
                !trading_ops::key_i64(req.body, req.body_len, "shares", shares) || shares <= 0) {
                return bad(resp, "action/shares");
            }
            CashJob j{};
            if (std::strcmp(action, "subscribe") == 0) {
                j.kind = kJobSubscribe;
            } else if (std::strcmp(action, "redeem") == 0) {
                j.kind = kJobRedeem;
            } else {
                return bad(resp, "action");
            }
            j.amount = shares;
            j.acct = body_acct(req, env);
            if (j.acct == 0) return mode_denied(resp, "account not in this mode");
            if (!enqueue_book(j)) {
                static const char kBusy[] = "{\"code\":4,\"msg\":\"book queue full\"}";
                resp.json(503, kBusy, sizeof kBusy - 1);
                return true;
            }
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"queued\",\"seq\":%lld,\"acct\":%u}", static_cast<long long>(j.seq),
                  static_cast<unsigned>(j.acct));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }

        if (std::strcmp(req.path, "/api/clearing/reconcile") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            const uint8_t env = sess_env(sess);
            char pa[512]{}, pb[512]{};
            if (!trading_ops::key_str(req.body, req.body_len, "statement_a", pa, sizeof pa) || !tape_path_ok(pa)) {
                return bad(resp, "statement_a");
            }
            (void)trading_ops::key_str(req.body, req.body_len, "statement_b", pb, sizeof pb);
            if (pb[0] && !tape_path_ok(pb)) return bad(resp, "statement_b");
            const uint32_t num = body_acct(req, env);
            if (num == 0) return mode_denied(resp, "account not in this mode");
            const int bi = accs_.index_of_num(num);
            pitlane::ClearingReport rep{};
            if (bi < 0 || bi >= 8 || !clear_board_[bi].read(rep)) return bad(resp, "no clearing snapshot");
            pitlane::StmtBook a{};
            pitlane::StmtBook b{};
            if (!a.load_csv(pa)) return bad(resp, "cannot read statement_a");
            if (pb[0] && !b.load_csv(pb)) return bad(resp, "cannot read statement_b");
            int64_t qty_tol = 0;
            int64_t money_tol = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "qty_tol", qty_tol);
            (void)trading_ops::key_i64(req.body, req.body_len, "money_tol", money_tol);
            pitlane::ReconOut out{};
            (void)pitlane::recon_three_way(rep, &a, pb[0] ? &b : nullptr, qty_tol, money_tol, out);
            char dir[512]{};
            trading_ops::conf_sibling(conf_path_, "", dir, sizeof dir);
            std::time_t t = std::time(nullptr);
            std::tm tm{};
            localtime_r(&t, &tm);
            char path[640];
            std::snprintf(path, sizeof path, "%srecon-%04d%02d%02d-%02d%02d%02d-%s.csv", dir, tm.tm_year + 1900,
                          tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec,
                          pitlane::acc_env_name(env));
            if (!pitlane::recon_csv(out, path)) path[0] = '\0';
            render_recon(out, path);
            resp.json(200, json_, static_cast<uint32_t>(json_len_));
            return true;
        }
        if (std::strcmp(req.path, "/api/data/clean") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            return data_clean_post(req, resp);
        }
        if (std::strcmp(req.path, "/api/clearing/task") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            return clear_task_post_env(sess_env(sess), req, resp);
        }
        if (std::strcmp(req.path, "/api/clearing/statement") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            return clear_statement_post(sess_env(sess), req, resp);
        }
        if (std::strcmp(req.path, "/api/clearing/etf") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            return clear_etf_post(sess_env(sess), req, resp);
        }
        if (std::strcmp(req.path, "/api/clearing/fee-split") == 0) {
            if (!allow(sess, pitlane::kPermClear, resp)) return true;
            return clear_fee_split_post(sess_env(sess), req, resp);
        }
        if (std::strcmp(req.path, "/api/following") == 0) {
            if (!allow(sess, pitlane::kPermOpsView, resp)) return true;
            return following_post(sess_env(sess), req, resp);
        }
        return false;
    }

    static bool parse_gateway_kind(const char* k, uint8_t& out) noexcept {
        if (!k || !k[0]) return false;
        if (std::strcmp(k, "md") == 0) { out = pitlane::kGwMd; return true; }
        if (std::strcmp(k, "td") == 0) { out = pitlane::kGwTd; return true; }
        if (std::strcmp(k, "collector") == 0) { out = pitlane::kGwCollector; return true; }
        return false;
    }

    static bool valid_gateway_token(const char* s) noexcept {
        if (!s || !s[0]) return false;
        for (const char* p = s; *p; ++p)
            if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '=') return false;
        return true;
    }

    // Runtime gateway registry editing. The files stay the source of truth: this
    // writes gateways.conf (and optional account/instrument onboarding files),
    // and the supervisor/engine/host watchers apply the add/update to running
    // processes without restarting the desk.
    bool post_gateway_cfg(const pitlane::OpsSession& sess, const pitlane::HttpReq& req, pitlane::HttpResp& resp,
                          const char* action) noexcept {
        if (cluster_active()) return post_gateway_cfg_cluster(sess, req, resp, action);
        pitlane::GatewayRegistry cur;
        if (!cur.load(gw_path_)) return fail(resp, "cannot read gateways.conf");
        pitlane::AccountRegistry ar;
        (void)ar.load(acc_path_);

        auto key_s = [&](const char* k, char* dst, int cap) {
            return trading_ops::key_str(req.body, req.body_len, k, dst, cap);
        };
        auto key_i = [&](const char* k, int64_t& v) {
            return trading_ops::key_i64(req.body, req.body_len, k, v);
        };
        auto parse_action_fields = [&](pitlane::GwSpec& sp, const pitlane::GwSpec* base, bool need_all) -> const char* {
            char id[24]{}, kind[16]{}, adapter[16]{}, acct[24]{}, envtok[8]{}, conf[256]{};
            if (base) sp = *base;
            else sp = pitlane::GwSpec{};
            const bool has_id = key_s("id", id, sizeof id) && id[0];
            if (need_all && !has_id) return "id";
            if (has_id) {
                if (!valid_gateway_token(id) || std::strlen(id) >= sizeof sp.id) return "id";
                std::snprintf(sp.id, sizeof sp.id, "%s", id);
            }
            if (!sp.id[0]) return "id";
            if (key_s("kind", kind, sizeof kind) && kind[0]) {
                if (!parse_gateway_kind(kind, sp.kind)) return "kind";
            } else if (need_all && !base) {
                return "kind";
            }
            if (key_s("adapter", adapter, sizeof adapter) && adapter[0]) {
                if (!valid_gateway_token(adapter) || !pitlane::trading::adapter_supported(adapter)) return "adapter";
                std::snprintf(sp.adapter, sizeof sp.adapter, "%s", adapter);
            } else if (need_all && !base) return "adapter";
            if (!sp.adapter[0] || !pitlane::trading::adapter_supported(sp.adapter)) return "adapter";
            if (key_s("acct", acct, sizeof acct) && acct[0]) {
                if (!valid_gateway_token(acct)) return "acct";
                std::snprintf(sp.acct, sizeof sp.acct, "%s", acct);
            } else if (need_all && !base) return "acct";
            if (!sp.acct[0] || ar.resolve(sp.acct) == 0) return "unknown account";
            int64_t auto_v = sp.auto_start ? 1 : 0;
            if (key_i("auto", auto_v)) sp.auto_start = auto_v != 0;
            const char* sess_env_name = pitlane::acc_env_name(sess_env(sess));
            if (key_s("env", envtok, sizeof envtok) && envtok[0]) {
                uint8_t e = pitlane::kEnvTest;
                if (!pitlane::acc_env_from_name(envtok, e)) return "env";
                sp.env_bit = e;
                std::snprintf(sp.env, sizeof sp.env, "%s", pitlane::acc_env_name(e));
            } else if (need_all && !base) {
                std::snprintf(sp.env, sizeof sp.env, "%s", sess_env_name);
            }
            if (key_s("conf", conf, sizeof conf)) {
                if (conf[0] && (!valid_gateway_token(conf) || conf[0] == '/')) return "conf";
                std::snprintf(sp.conf, sizeof sp.conf, "%s", conf);
            }
            if (sp.kind == pitlane::kGwCollector && sp.adapter[0] &&
                !pitlane::trading::adapter_registered(sp.adapter)) return "adapter";
            return nullptr;
        };

        audit_op(sess, "gateway", action);
        if (std::strcmp(action, "reload") == 0) {
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"watched\",\"gateways\":%d}", cur.count());
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (std::strcmp(action, "remove") == 0) {
            char id[24]{};
            if (!key_s("id", id, sizeof id) || !id[0]) return bad(resp, "id");
            const int gi = cur.index_of(id);
            if (gi < 0) return fail(resp, "id not found");
            if (gi != cur.count() - 1) return fail(resp, "only the trailing gateway row can be removed");
            if (!trading_mp::gateway_conf_remove(gw_path_, id)) return fail(resp, "cannot write gateways.conf");
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"queued\",\"gateways\":%d}", cur.count() - 1);
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (std::strcmp(action, "add") == 0) {
            pitlane::GwSpec sp{};
            const char* err = parse_action_fields(sp, nullptr, true);
            if (err) return fail(resp, err);
            if (cur.index_of(sp.id) >= 0) return fail(resp, "id already exists");
            if (cur.count() >= pitlane::GatewayRegistry::kMaxGateways) return fail(resp, "gateway table full");
            if (!trading_mp::gateway_conf_upsert(gw_path_, sp, false)) return fail(resp, "cannot write gateways.conf");
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"queued\",\"gateways\":%d}", cur.count() + 1);
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (std::strcmp(action, "add_pair") == 0) {
            char md_id[24]{}, td_id[24]{};
            if (!key_s("md_id", md_id, sizeof md_id) || !md_id[0] || !key_s("td_id", td_id, sizeof td_id) || !td_id[0])
                return bad(resp, "md_id/td_id");
            if (std::strcmp(md_id, td_id) == 0) return fail(resp, "md_id and td_id must differ");
            if (cur.index_of(md_id) >= 0 || cur.index_of(td_id) >= 0) return fail(resp, "id already exists");
            if (cur.count() + 2 > pitlane::GatewayRegistry::kMaxGateways) return fail(resp, "gateway table full");

            // Optional onboarding of a new funding account and product in the
            // same operation, written before the gateway rows so the new role
            // processes find everything when the supervisor spawns them.
            char new_acct[24]{};
            const bool want_acct = key_s("new_acct", new_acct, sizeof new_acct) && new_acct[0];
            char acct[24]{};
            (void)key_s("acct", acct, sizeof acct);
            if (want_acct && !acct[0]) std::snprintf(acct, sizeof acct, "%s", new_acct);
            if (want_acct && ar.resolve(new_acct) == 0) {
                if (!valid_gateway_token(new_acct) || std::strlen(new_acct) >= 24) return fail(resp, "new_acct");
                char nm[32]{}, klass[12]{}, ccy[8]{}, envtok[8]{};
                (void)key_s("new_acct_name", nm, sizeof nm);
                (void)key_s("new_acct_class", klass, sizeof klass);
                (void)key_s("new_acct_ccy", ccy, sizeof ccy);
                (void)key_s("new_acct_env", envtok, sizeof envtok);
                pitlane::AccountSpec as{};
                std::snprintf(as.id, sizeof as.id, "%s", new_acct);
                std::snprintf(as.name, sizeof as.name, "%s", nm[0] ? nm : new_acct);
                std::snprintf(as.klass, sizeof as.klass, "%s", klass[0] ? klass : "astock");
                std::snprintf(as.ccy, sizeof as.ccy, "%s", ccy[0] ? ccy : "CNY");
                int64_t cash = 500000000000ll;
                (void)key_i("new_acct_cash", cash);
                if (cash < 0) return fail(resp, "new_acct_cash");
                as.cash = cash;
                uint8_t ae = sess_env(sess);
                if (envtok[0] && !pitlane::acc_env_from_name(envtok, ae)) return fail(resp, "new_acct_env");
                as.env = ae;
                if (!trading_mp::account_conf_upsert(acc_path_, as, false)) return fail(resp, "cannot write accounts.conf");
                (void)ar.load(acc_path_);
            }
            if (acct[0] && ar.resolve(acct) == 0) return fail(resp, "unknown account");
            if (!acct[0]) return fail(resp, "acct");

            char new_inst[32]{};
            if (key_s("new_inst_code", new_inst, sizeof new_inst) && new_inst[0]) {
                if (!valid_gateway_token(new_inst)) return fail(resp, "new_inst_code");
                if (!sys_conf_path_[0]) return fail(resp, "system conf path unknown");
                const int next_name = trading_mp::next_instrument_name_on_disk(instr_path_);
                if (next_name <= 0) return fail(resp, "cannot read instruments.conf");
                std::vector<std::string> codes;
                if (!trading_mp::conf_instrument_list(sys_conf_path_, codes)) return fail(resp, "cannot read system conf");
                if (static_cast<int>(codes.size()) != next_name - 1) return fail(resp, "instrument numbering mismatch");
                for (const std::string& c : codes)
                    if (c == new_inst) return fail(resp, "instrument already configured");
                char klass[12]{}, ccy[8]{};
                (void)key_s("new_inst_class", klass, sizeof klass);
                (void)key_s("new_inst_ccy", ccy, sizeof ccy);
                int64_t tick = 100, mult = 1, fee = 23, lot = 100;
                (void)key_i("new_inst_tick", tick);
                (void)key_i("new_inst_mult", mult);
                (void)key_i("new_inst_fee_ppm", fee);
                (void)key_i("new_inst_lot", lot);
                if (tick <= 0 || mult <= 0 || fee < 0 || lot <= 0) return fail(resp, "new_inst params");
                uint8_t kc = pitlane::kInstrAStock;
                const char* kname = klass[0] ? klass : "astock";
                if (!pitlane::instr_class_from_name(kname, kc)) return fail(resp, "new_inst_class");
                const std::string line = trading_mp::format_instrument_line(static_cast<unsigned>(next_name), kname,
                                                                ccy[0] ? ccy : "CNY", tick, mult, fee, lot, td_id);
                codes.push_back(new_inst);
                if (!trading_mp::instrument_conf_upsert(instr_path_, static_cast<unsigned>(next_name), line))
                    return fail(resp, "cannot write instruments.conf");
                if (!trading_mp::conf_instrument_list_set(sys_conf_path_, codes)) return fail(resp, "cannot write system conf");
            }

            pitlane::GwSpec md{};
            std::snprintf(md.id, sizeof md.id, "%s", md_id);
            std::snprintf(md.adapter, sizeof md.adapter, "%s", "paper");
            std::snprintf(md.acct, sizeof md.acct, "%s", acct);
            md.kind = pitlane::kGwMd;
            pitlane::GwSpec td{};
            std::snprintf(td.id, sizeof td.id, "%s", td_id);
            td.kind = pitlane::kGwTd;
            // Parse shared fields once through the normal single-row parser.
            char adapter[16]{}, envtok[8]{}, conf[256]{};
            if (!key_s("adapter", adapter, sizeof adapter) || !adapter[0] ||
                !pitlane::trading::adapter_supported(adapter)) return fail(resp, "adapter");
            int64_t auto_v = 1;
            (void)key_i("auto", auto_v);
            uint8_t envb = sess_env(sess);
            if (key_s("env", envtok, sizeof envtok) && envtok[0]) {
                if (!pitlane::acc_env_from_name(envtok, envb)) return fail(resp, "env");
            }
            (void)key_s("conf", conf, sizeof conf);
            if (conf[0] && (!valid_gateway_token(conf) || conf[0] == '/')) return fail(resp, "conf");
            const char* envs = pitlane::acc_env_name(envb);
            for (pitlane::GwSpec* sp : {&md, &td}) {
                std::snprintf(sp->adapter, sizeof sp->adapter, "%s", adapter);
                std::snprintf(sp->acct, sizeof sp->acct, "%s", acct);
                std::snprintf(sp->env, sizeof sp->env, "%s", envs);
                sp->env_bit = envb;
                sp->auto_start = auto_v != 0;
                std::snprintf(sp->conf, sizeof sp->conf, "%s", conf);
            }
            if (!trading_mp::gateway_conf_upsert(gw_path_, md, false) || !trading_mp::gateway_conf_upsert(gw_path_, td, false))
                return fail(resp, "cannot write gateways.conf");
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"queued\",\"gateways\":%d,\"md\":\"%s\",\"td\":\"%s\"}",
                  cur.count() + 2, md.id, td.id);
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (std::strcmp(action, "update") == 0) {
            char id[24]{};
            if (!key_s("id", id, sizeof id) || !id[0]) return bad(resp, "id");
            const int gi = cur.index_of(id);
            if (gi < 0) return fail(resp, "id not found");
            pitlane::GwSpec sp = cur.spec(gi);
            const char* err = parse_action_fields(sp, &sp, false);
            if (err) return fail(resp, err);
            if (!trading_mp::gateway_conf_upsert(gw_path_, sp, true)) return fail(resp, "cannot write gateways.conf");
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"queued\",\"gateways\":%d}", cur.count());
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        return false;
    }

    bool handle_admin(const pitlane::OpsSession& sess, const pitlane::HttpReq& req,
                      pitlane::HttpResp& resp) noexcept {
        if (std::strcmp(req.path, "/api/user") == 0) {
            if (!allow(sess, pitlane::kPermUsers, resp)) return true;
            return do_user(req, resp);
        }
        if (std::strcmp(req.path, "/api/gateway") == 0) {
            if (!allow(sess, pitlane::kPermGateway, resp)) return true;
            char action[16]{}, id[24]{};
            if (!trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action)) {
                return bad(resp, "action");
            }
            if (std::strcmp(action, "add") == 0 || std::strcmp(action, "update") == 0 ||
                std::strcmp(action, "remove") == 0 || std::strcmp(action, "add_pair") == 0 ||
                std::strcmp(action, "reload") == 0) {
                return post_gateway_cfg(sess, req, resp, action);
            }
            if (!trading_ops::key_str(req.body, req.body_len, "id", id, sizeof id)) return bad(resp, "id");
            pitlane::OpsCommand c{};
            if (std::strcmp(action, "start") == 0) c.kind = static_cast<uint8_t>(pitlane::OpsKind::GatewayStart);
            else if (std::strcmp(action, "stop") == 0) c.kind = static_cast<uint8_t>(pitlane::OpsKind::GatewayStop);
            else if (std::strcmp(action, "restart") == 0)
                c.kind = static_cast<uint8_t>(pitlane::OpsKind::GatewayRestart);
            else return bad(resp, "action");
            int gi = -1;
            {
                MonGuard g(mon_lock_);
                gi = gw_.index_of(id);
                if (gi < 0) return bad(resp, "id");
                if (gw_.spec(gi).env_bit != sess_env(sess)) return mode_denied(resp, "gateway in another mode");
            }
            std::snprintf(c.target, sizeof c.target, "%s", id);
            c.env = sess_env(sess);
            return post(c, resp, &sess);
        }
        return false;
    }

    bool handle_trade(const pitlane::OpsSession& sess, const pitlane::HttpReq& req,
                      pitlane::HttpResp& resp) noexcept {
        pitlane::OpsCommand c{};
        if (std::strcmp(req.path, "/api/order") == 0) {
            if (!allow(sess, pitlane::kPermTrade, resp)) return true;
            char action[16]{};
            if (trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action) &&
                std::strcmp(action, "cancel") == 0) {
                int64_t tag = 0;
                if (!trading_ops::key_i64(req.body, req.body_len, "tag", tag) || tag <= 0) return bad(resp, "tag");
                c.kind = static_cast<uint8_t>(pitlane::OpsKind::CancelOne);
                c.id = static_cast<uint64_t>(tag);
                c.env = sess_env(sess);
                return post(c, resp, &sess);
            }
            int64_t name = 0;
            int64_t side = 0;
            int64_t qty = 0;
            if (!trading_ops::key_i64(req.body, req.body_len, "name", name) ||
                !trading_ops::key_i64(req.body, req.body_len, "side", side) ||
                !trading_ops::key_i64(req.body, req.body_len, "qty", qty)) {
                return bad(resp, "name/side/qty");
            }
            c.kind = static_cast<uint8_t>(pitlane::OpsKind::Direct);
            c.acct = order_acct(sess, req, resp);
            if (c.acct == 0) return true;
            c.env = sess_env(sess);
            c.name = static_cast<uint32_t>(name);
            c.side = static_cast<uint8_t>(side);
            c.qty = qty;
            (void)trading_ops::key_i64(req.body, req.body_len, "px", c.px);
            int64_t off = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "off", off);
            c.off = static_cast<uint8_t>(off < 0 || off > 6 ? 0 : off);
            int64_t biz = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "biz", biz);
            if (biz < 0 || biz > static_cast<int64_t>(pitlane::Biz::MergeOrder)) return bad(resp, "biz");
            c.biz = static_cast<uint8_t>(biz);
            int64_t hedge = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "hedge", hedge);
            if (hedge < 0 || hedge > static_cast<int64_t>(pitlane::Hedge::Covered)) return bad(resp, "hedge");
            c.hedge = static_cast<uint8_t>(hedge);
            int64_t px_mode = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "px_mode", px_mode);
            if (px_mode < 0 || px_mode > static_cast<int64_t>(pitlane::PxMode::OwnBest)) return bad(resp, "px_mode");
            c.px_mode = static_cast<uint8_t>(px_mode);
            int64_t tif = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "tif", tif);
            if (tif < 0 || tif > 5) return bad(resp, "tif");
            c.tif = static_cast<uint8_t>(tif);
            if (const pitlane::SessionVerdict v = gate_entry(c.name, c.px_mode, 0); !v.ok()) {
                return session_refused(resp, v);
            }
            return post(c, resp, &sess);
        }
        if (std::strcmp(req.path, "/api/risk/limits") == 0) {
            if (!allow(sess, pitlane::kPermRiskControl, resp)) return true;
            c = pitlane::OpsCommand{};
            c.kind = static_cast<uint8_t>(pitlane::OpsKind::RiskLimits);
            c.env = sess_env(sess);
            pitlane::StatusSnapshot s{};
            if (!read_snapshot(s)) return bad(resp, "snapshot");
            c.limits.max_order_qty = s.risk.max_order_qty;
            c.limits.max_order_notional = s.risk.max_order_notional;
            c.limits.max_pos_long = s.risk.max_pos_long;
            c.limits.max_pos_short = s.risk.max_pos_short;
            c.limits.max_daily_notional = s.risk.max_daily_notional;
            c.limits.price_band_ppm = s.risk.price_band_ppm;
            c.limits.tick_size = s.risk.tick_size;
            c.limits.lot_size = s.risk.lot_size;
            c.limits.max_orders_per_sec = s.risk.max_orders_per_sec;
            c.limits.max_live_orders = s.risk.max_live_orders;
            int64_t per_sec = c.limits.max_orders_per_sec;
            int64_t live = c.limits.max_live_orders;
            const auto take = [&](const char* key, int64_t& dst) -> bool {
                int64_t v = 0;
                if (!trading_ops::key_i64(req.body, req.body_len, key, v)) return true;
                if (v < 0) return false;
                dst = v;
                return true;
            };
            if (!take("max_order_qty", c.limits.max_order_qty) ||
                !take("max_order_notional", c.limits.max_order_notional) ||
                !take("max_pos_long", c.limits.max_pos_long) ||
                !take("max_pos_short", c.limits.max_pos_short) ||
                !take("max_daily_notional", c.limits.max_daily_notional) ||
                !take("price_band_ppm", c.limits.price_band_ppm) ||
                !take("tick_size", c.limits.tick_size) || !take("lot_size", c.limits.lot_size) ||
                !take("max_orders_per_sec", per_sec) || !take("max_live_orders", live)) {
                return bad(resp, "risk limits");
            }
            c.limits.max_orders_per_sec = static_cast<int32_t>(per_sec > 1000000 ? 1000000 : per_sec);
            c.limits.max_live_orders = static_cast<int32_t>(live > 1000000 ? 1000000 : live);
            return post(c, resp, &sess);
        }
        if (std::strcmp(req.path, "/api/netting") == 0) {
            if (!allow(sess, pitlane::kPermTrade, resp)) return true;
            pitlane::NetOrder rows[trading_ops::kNetRows]{};
            const int rn = trading_ops::key_net_rows(req.body, req.body_len, rows, pol_.netting_rows);
            if (rn <= 0) return bad(resp, "rows");
            int64_t scope = 1;
            int64_t lot = 1;
            int64_t apply = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "scope", scope);
            (void)trading_ops::key_i64(req.body, req.body_len, "lot", lot);
            (void)trading_ops::key_i64(req.body, req.body_len, "apply", apply);
            const uint32_t def = order_acct(sess, req, resp);
            if (def == 0) return true;
            pitlane::NetCfg cfg{};
            cfg.scope = static_cast<uint8_t>(scope);
            cfg.lot = lot;
            pitlane::NetBook<trading_ops::kNetRows> book;
            if (!book.open(cfg)) return bad(resp, "scope/lot");
            for (int i = 0; i < rn; ++i) {
                if (rows[i].acct == 0) rows[i].acct = def;
                if (!acct_env_ok(rows[i].acct, sess_env(sess))) return mode_denied(resp, "account not in this mode");
                (void)book.add(rows[i]);
            }
            pitlane::NetLeg legs[trading_ops::kNetRows]{};
            pitlane::NetReport rep{};
            const int nl = book.legs(legs, pol_.netting_rows, rep);
            if (nl < 0) return bad(resp, "legs");
            int sent = 0;
            if (apply) {
                for (int i = 0; i < nl; ++i) {
                    if (const pitlane::SessionVerdict v = gate_entry(legs[i].name, 0, 0); !v.ok()) {
                        return session_refused(resp, v);
                    }
                }
                for (int i = 0; i < nl; ++i) {
                    pitlane::OpsCommand c{};
                    c.kind = static_cast<uint8_t>(pitlane::OpsKind::Direct);
                    c.acct = legs[i].acct;
                    c.env = sess_env(sess);
                    c.name = legs[i].name;
                    c.side = legs[i].side;
                    c.qty = legs[i].qty;
                    pitlane::OpsResult r{};
                    bool pending = false;
                    if (!send(c, r, pending) || r.code != 0) break;
                    ++sent;
                }
            }
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"ok\",\"gross\":%lld,\"net\":%lld,\"residual\":%lld,\"saved\":%lld,"
                  "\"rows_in\":%d,\"rows_out\":%d,\"dropped\":%d,\"invalid\":%d,\"overflow\":%d,"
                  "\"sent\":%d,\"legs\":[",
                  static_cast<long long>(rep.gross), static_cast<long long>(rep.net),
                  static_cast<long long>(rep.residual), static_cast<long long>(rep.saved), rep.rows_in,
                  rep.rows_out, rep.dropped, rep.invalid, rep.overflow, sent);
            for (int i = 0; i < nl; ++i) {
                o.add("%s{\"acct\":%u,\"counter\":%u,\"name\":%u,\"side\":%u,\"qty\":%lld}", i ? "," : "",
                      static_cast<unsigned>(legs[i].acct), static_cast<unsigned>(legs[i].counter),
                      static_cast<unsigned>(legs[i].name), static_cast<unsigned>(legs[i].side),
                      static_cast<long long>(legs[i].qty));
            }
            o.add("]}");
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (std::strcmp(req.path, "/api/basket-netting") == 0) {
            if (!allow(sess, pitlane::kPermTrade, resp)) return true;
            pitlane::NetOrder a[trading_ops::kNetRows]{};
            pitlane::NetOrder b[trading_ops::kNetRows]{};
            const int na =
                trading_ops::key_net_rows_named(req.body, req.body_len, "rows_a", a, pol_.netting_rows);
            const int nb =
                trading_ops::key_net_rows_named(req.body, req.body_len, "rows_b", b, pol_.netting_rows);
            if (na < 0 || nb < 0) return bad(resp, "rows_a/rows_b");
            if (na == 0 && nb == 0) return bad(resp, "empty");
            const uint32_t def = order_acct(sess, req, resp);
            if (def == 0) return true;
            for (int i = 0; i < na; ++i) {
                if (a[i].acct == 0) a[i].acct = def;
                if (!acct_env_ok(a[i].acct, sess_env(sess))) return mode_denied(resp, "account not in this mode");
            }
            for (int i = 0; i < nb; ++i) {
                if (b[i].acct == 0) b[i].acct = def;
                if (!acct_env_ok(b[i].acct, sess_env(sess))) return mode_denied(resp, "account not in this mode");
            }
            pitlane::BasketPairBook<trading_ops::kNetRows> book;
            book.clear();
            (void)book.load_a(a, na);
            (void)book.load_b(b, nb);
            pitlane::BasketMatch hits[trading_ops::kNetRows]{};
            pitlane::NetOrder ra[trading_ops::kNetRows]{}, rb[trading_ops::kNetRows]{};
            int rna = 0, rnb = 0;
            pitlane::BasketPairReport rep{};
            const int net_cap = pol_.netting_rows;
            const int nm = book.run(hits, net_cap, ra, net_cap, rna, rb, net_cap, rnb, rep);
            if (nm < 0) return bad(resp, "capacity");
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"ok\",\"matched_qty\":%lld,\"matches\":%d,\"remainder_a\":%d,"
                  "\"remainder_b\":%d,\"same_side\":%d,\"unpaired_a\":%d,\"unpaired_b\":%d,\"invalid\":%d,"
                  "\"match_rows\":[",
                  static_cast<long long>(rep.matched_qty), rep.matches, rep.remainder_a, rep.remainder_b,
                  rep.same_side, rep.unpaired_a, rep.unpaired_b, rep.invalid);
            for (int i = 0; i < nm; ++i) {
                o.add("%s{\"acct\":%u,\"counter\":%u,\"name\":%u,\"side_a\":%u,\"side_b\":%u,\"qty\":%lld}",
                      i ? "," : "", static_cast<unsigned>(hits[i].acct),
                      static_cast<unsigned>(hits[i].counter), static_cast<unsigned>(hits[i].name),
                      static_cast<unsigned>(hits[i].side_a), static_cast<unsigned>(hits[i].side_b),
                      static_cast<long long>(hits[i].qty));
            }
            o.add("],\"remain_a\":[");
            for (int i = 0; i < rna; ++i) {
                o.add("%s{\"acct\":%u,\"counter\":%u,\"name\":%u,\"side\":%u,\"qty\":%lld}", i ? "," : "",
                      static_cast<unsigned>(ra[i].acct), static_cast<unsigned>(ra[i].counter),
                      static_cast<unsigned>(ra[i].name), static_cast<unsigned>(ra[i].side),
                      static_cast<long long>(ra[i].qty));
            }
            o.add("],\"remain_b\":[");
            for (int i = 0; i < rnb; ++i) {
                o.add("%s{\"acct\":%u,\"counter\":%u,\"name\":%u,\"side\":%u,\"qty\":%lld}", i ? "," : "",
                      static_cast<unsigned>(rb[i].acct), static_cast<unsigned>(rb[i].counter),
                      static_cast<unsigned>(rb[i].name), static_cast<unsigned>(rb[i].side),
                      static_cast<long long>(rb[i].qty));
            }
            o.add("]}");
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (std::strcmp(req.path, "/api/unlock") == 0) {
            if (!allow(sess, pitlane::kPermTrade, resp)) return true;
            int64_t name = 0;
            int64_t long_qty = 0;
            int64_t short_qty = 0;
            if (!trading_ops::key_i64(req.body, req.body_len, "name", name) ||
                !trading_ops::key_i64(req.body, req.body_len, "long_qty", long_qty) ||
                !trading_ops::key_i64(req.body, req.body_len, "short_qty", short_qty)) {
                return bad(resp, "name/long_qty/short_qty");
            }
            int64_t lot = 1;
            int64_t clip = 0;
            int64_t px = 0;
            int64_t apply = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "lot", lot);
            (void)trading_ops::key_i64(req.body, req.body_len, "clip", clip);
            (void)trading_ops::key_i64(req.body, req.body_len, "px", px);
            (void)trading_ops::key_i64(req.body, req.body_len, "apply", apply);
            const uint32_t acct = order_acct(sess, req, resp);
            if (acct == 0) return true;
            pitlane::UnlockCfg cfg{};
            cfg.lot = lot;
            cfg.clip = clip;
            pitlane::UnlockPlan plan;
            if (!plan.open(cfg, long_qty, short_qty)) return bad(resp, "lot/long_qty/short_qty");
            pitlane::UnlockReq want[2]{};
            const int wn = plan.step(want, 2);
            int sent = 0;
            if (apply) {
                for (int i = 0; i < wn; ++i) {
                    pitlane::OpsCommand c{};
                    c.kind = static_cast<uint8_t>(pitlane::OpsKind::Direct);
                    c.acct = acct;
                    c.env = sess_env(sess);
                    c.name = static_cast<uint32_t>(name);
                    c.side = want[i].side;
                    c.qty = want[i].qty;
                    c.px = px;
                    pitlane::OpsResult r{};
                    bool pending = false;
                    if (!send(c, r, pending) || r.code != 0) break;
                    ++sent;
                }
            }
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"ok\",\"goal\":%lld,\"residual_long\":%lld,\"residual_short\":%lld,"
                  "\"sent\":%d,\"legs\":[",
                  static_cast<long long>(plan.goal()), static_cast<long long>(long_qty - plan.goal()),
                  static_cast<long long>(short_qty - plan.goal()), sent);
            for (int i = 0; i < wn; ++i) {
                o.add("%s{\"leg\":%u,\"side\":%u,\"qty\":%lld}", i ? "," : "",
                      static_cast<unsigned>(want[i].leg), static_cast<unsigned>(want[i].side),
                      static_cast<long long>(want[i].qty));
            }
            o.add("]}");
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (std::strcmp(req.path, "/api/pair/order") == 0) {
            if (!allow(sess, pitlane::kPermTrade, resp)) return true;
            int64_t an = 0, as = 0, aq = 0, ap = 0;
            int64_t bn = 0, bs = 0, bq = 0, bp = 0;
            if (!trading_ops::key_i64(req.body, req.body_len, "a_name", an) ||
                !trading_ops::key_i64(req.body, req.body_len, "a_side", as) ||
                !trading_ops::key_i64(req.body, req.body_len, "a_qty", aq) ||
                !trading_ops::key_i64(req.body, req.body_len, "b_name", bn) ||
                !trading_ops::key_i64(req.body, req.body_len, "b_side", bs) ||
                !trading_ops::key_i64(req.body, req.body_len, "b_qty", bq)) {
                return bad(resp, "a_name/a_side/a_qty/b_name/b_side/b_qty");
            }
            if (an <= 0 || bn <= 0 || aq <= 0 || bq <= 0 || (as != 1 && as != 2) || (bs != 1 && bs != 2)) {
                return bad(resp, "pair legs");
            }
            int64_t fx = 0;
            int64_t apply = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "a_px", ap);
            (void)trading_ops::key_i64(req.body, req.body_len, "b_px", bp);
            (void)trading_ops::key_i64(req.body, req.body_len, "fx_ppm", fx);
            (void)trading_ops::key_i64(req.body, req.body_len, "apply", apply);
            const uint32_t acct = order_acct(sess, req, resp);
            if (acct == 0) return true;
            int64_t spread = 0;
            if (ap > 0 && bp > 0 && fx > 0) {
                const int64_t b_in_a = (bp * fx + 500000) / 1000000;
                spread = (ap - b_in_a) * 1000000 / ap;
            }
            int sent = 0;
            if (apply) {
                const int64_t px[2] = {ap, bp};
                const int64_t name[2] = {an, bn};
                const int64_t side[2] = {as, bs};
                const int64_t qty[2] = {aq, bq};
                for (int i = 0; i < 2; ++i) {
                    pitlane::OpsCommand c{};
                    c.kind = static_cast<uint8_t>(pitlane::OpsKind::Direct);
                    c.acct = acct;
                    c.env = sess_env(sess);
                    c.name = static_cast<uint32_t>(name[i]);
                    c.side = static_cast<uint8_t>(side[i]);
                    c.qty = qty[i];
                    c.px = px[i];
                    pitlane::OpsResult r{};
                    bool pending = false;
                    if (!send(c, r, pending) || r.code != 0) break;
                    ++sent;
                }
            }
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"ok\",\"sent\":%d,\"spread_ppm\":%lld}", sent, static_cast<long long>(spread));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (std::strcmp(req.path, "/api/instruments/subscribe") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            char code[48]{};
            if (!trading_ops::key_str(req.body, req.body_len, "code", code, sizeof code) || !code[0])
                return bad(resp, "code");
            if (!subs_) return bad(resp, "no live feed");
            if (!request_subscribe(code)) return bad(resp, "subscribe queue full");
            static const char kQueued[] = "{\"code\":0,\"msg\":\"queued\"}";
            resp.json(200, kQueued, sizeof(kQueued) - 1);
            return true;
        }
        if (std::strcmp(req.path, "/api/instruments/unsubscribe") == 0) {
            if (!allow(sess, pitlane::kPermMarket, resp)) return true;
            if (!subs_) return bad(resp, "no live feed");
            int64_t name = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "name", name);
            char code[48]{};
            const bool has_code = trading_ops::key_str(req.body, req.body_len, "code", code, sizeof code) && code[0];
            const bool ok = has_code ? request_unsubscribe_code(code)
                                     : (name > 0 ? request_unsubscribe(static_cast<uint32_t>(name)) : false);
            if (!ok) return bad(resp, "not subscribed or queue full");
            static const char kQueued[] = "{\"code\":0,\"msg\":\"queued\"}";
            resp.json(200, kQueued, sizeof(kQueued) - 1);
            return true;
        }
        if (std::strcmp(req.path, "/api/basket") == 0) {
            if (!allow(sess, pitlane::kPermTrade, resp)) return true;
            const int n = trading_ops::key_legs(req.body, req.body_len, c.basket, pol_.basket_legs);
            if (n <= 0) return fail(resp, n < 0 ? "too many legs" : "legs");
            c.kind = static_cast<uint8_t>(pitlane::OpsKind::Basket);
            c.acct = order_acct(sess, req, resp);
            if (c.acct == 0) return true;
            c.env = sess_env(sess);
            c.legs = static_cast<uint16_t>(n);
            int64_t id = 0;
            if (trading_ops::key_i64(req.body, req.body_len, "id", id) && id > 0) c.id = static_cast<uint64_t>(id);
            for (int i = 0; i < n; ++i) {
                if (const pitlane::SessionVerdict v = gate_entry(c.basket[i].name, 0, 0); !v.ok()) {
                    return session_refused(resp, v);
                }
            }
            return post(c, resp, &sess);
        }
        if (std::strcmp(req.path, "/api/algo") == 0) {
            if (!allow(sess, pitlane::kPermTrade, resp)) return true;
            char action[16];
            const bool has_action = trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action);
            c.env = sess_env(sess);
            if (has_action && std::strcmp(action, "create") != 0) {
                int64_t id = 0;
                if (!trading_ops::key_i64(req.body, req.body_len, "id", id) || id <= 0) {
                    return bad(resp, "id");
                }
                c.id = static_cast<uint64_t>(id);
                if (std::strcmp(action, "pause") == 0) c.kind = static_cast<uint8_t>(pitlane::OpsKind::AlgoPause);
                else if (std::strcmp(action, "resume") == 0) c.kind = static_cast<uint8_t>(pitlane::OpsKind::AlgoResume);
                else if (std::strcmp(action, "cancel") == 0) c.kind = static_cast<uint8_t>(pitlane::OpsKind::AlgoCancel);
                else if (std::strcmp(action, "update") == 0) {
                    c.kind = static_cast<uint8_t>(pitlane::OpsKind::AlgoUpdate);
                    int64_t qty = 0;
                    int64_t horizon_ms = 0;
                    int64_t slice_ms = 0;
                    (void)trading_ops::key_i64(req.body, req.body_len, "qty", qty);
                    (void)trading_ops::key_i64(req.body, req.body_len, "horizon_ms", horizon_ms);
                    (void)trading_ops::key_i64(req.body, req.body_len, "slice_ms", slice_ms);
                    if (qty < 0 || horizon_ms < 0 || slice_ms < 0) return bad(resp, "update values");
                    c.qty = qty;
                    c.horizon_us = horizon_ms * 1000;
                    c.slice_us = slice_ms * 1000;
                } else {
                    return bad(resp, "action");
                }
                return post(c, resp, &sess);
            }
            int64_t name = 0;
            int64_t side = 0;
            int64_t qty = 0;
            int64_t horizon_ms = 0;
            int64_t slice_ms = 0;
            if (!trading_ops::key_i64(req.body, req.body_len, "name", name) ||
                !trading_ops::key_i64(req.body, req.body_len, "side", side) ||
                !trading_ops::key_i64(req.body, req.body_len, "qty", qty) ||
                !trading_ops::key_i64(req.body, req.body_len, "horizon_ms", horizon_ms)) {
                return bad(resp, "name/side/qty/horizon_ms");
            }
            if (!trading_ops::key_i64(req.body, req.body_len, "slice_ms", slice_ms)) slice_ms = horizon_ms / 10;
            if (slice_ms <= 0) slice_ms = 1;
            int64_t t0 = 0;
            char kind[16];
            (void)trading_ops::key_i64(req.body, req.body_len, "t0", t0);
            const bool t0_kind = trading_ops::key_str(req.body, req.body_len, "kind", kind, sizeof kind) &&
                                 std::strcmp(kind, "t0") == 0;
            c.kind = static_cast<uint8_t>(pitlane::OpsKind::Algo);
            c.acct = order_acct(sess, req, resp);
            if (c.acct == 0) return true;
            c.name = static_cast<uint32_t>(name);
            c.side = static_cast<uint8_t>(side);
            c.qty = qty;
            c.horizon_us = horizon_ms * 1000;
            c.slice_us = slice_ms * 1000;
            c.mode = (t0 != 0 || t0_kind) ? 1 : 0;
            char style_s[8]{};
            if (trading_ops::key_str(req.body, req.body_len, "style", style_s, sizeof style_s)) {
                if (std::strcmp(style_s, "vwap") == 0) c.style = 1;
                else if (std::strcmp(style_s, "signal") == 0) c.style = 2;
                else if (std::strcmp(style_s, "twap") != 0) return bad(resp, "style");
            }
            char curve_s[512]{};
            if (trading_ops::key_str(req.body, req.body_len, "curve", curve_s, sizeof curve_s)) {
                int64_t vals[pitlane::kOpsCurveMax]{};
                int64_t maxv = 0;
                int cn = 0;
                const char* p = curve_s;
                bool ok = true;
                while (*p) {
                    while (*p == ',' || *p == ' ' || *p == '\t') ++p;
                    if (!*p) break;
                    char* end = nullptr;
                    const long long v = std::strtoll(p, &end, 10);
                    if (end == p || v < 0 || cn >= pol_.algo_curve) {
                        ok = false;
                        break;
                    }
                    vals[cn++] = v;
                    if (v > maxv) maxv = v;
                    p = end;
                }
                if (!ok || (cn > 0 && maxv <= 0)) return bad(resp, "curve");
                if (cn > 0) {
                    // Normalize to bytes so the command stays compact; a positive
                    // weight never rounds down to zero and loses its shape.
                    for (int i = 0; i < cn; ++i) {
                        int64_t w = (vals[i] * 255 + maxv / 2) / maxv;
                        if (vals[i] > 0 && w < 1) w = 1;
                        c.curve[i] = static_cast<uint8_t>(w);
                    }
                    c.curve_n = static_cast<uint8_t>(cn);
                }
            }
            int64_t min_slice = 0;
            if (trading_ops::key_i64(req.body, req.body_len, "min_slice", min_slice)) {
                if (min_slice < 0 || min_slice > 2147483647LL) return bad(resp, "min_slice");
                c.min_slice = static_cast<int32_t>(min_slice);
            }
            // The parent is refused while the venue is shut; its children then
            // never race the session boundary.
            if (const pitlane::SessionVerdict v = gate_entry(c.name, c.px_mode, 0); !v.ok()) {
                return session_refused(resp, v);
            }
            return post(c, resp, &sess);
        }
        if (std::strcmp(req.path, "/api/cond") == 0) {
            if (!allow(sess, pitlane::kPermTrade, resp)) return true;
            char action[16];
            const bool has_action = trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action);
            c.env = sess_env(sess);
            if (has_action && std::strcmp(action, "cancel") == 0) {
                int64_t id = 0;
                if (!trading_ops::key_i64(req.body, req.body_len, "id", id) || id <= 0) return bad(resp, "id");
                c.kind = static_cast<uint8_t>(pitlane::OpsKind::CondCancel);
                c.id = static_cast<uint64_t>(id);
                return post(c, resp, &sess);
            }
            int64_t name = 0, side = 0, qty = 0, trig_px = 0;
            if (!trading_ops::key_i64(req.body, req.body_len, "name", name) ||
                !trading_ops::key_i64(req.body, req.body_len, "side", side) ||
                !trading_ops::key_i64(req.body, req.body_len, "qty", qty) ||
                !trading_ops::key_i64(req.body, req.body_len, "trig_px", trig_px)) {
                return bad(resp, "name/side/qty/trig_px");
            }
            c.kind = static_cast<uint8_t>(pitlane::OpsKind::CondCreate);
            c.acct = order_acct(sess, req, resp);
            if (c.acct == 0) return true;
            c.name = static_cast<uint32_t>(name);
            c.side = static_cast<uint8_t>(side);
            c.qty = qty;
            c.trig_px = trig_px;
            c.trig = 0;
            int64_t trig = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "trig", trig);
            if (trig < 0 || trig > 5) return bad(resp, "trig");
            c.trig = static_cast<uint8_t>(trig);
            (void)trading_ops::key_i64(req.body, req.body_len, "px", c.px);
            int64_t off = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "off", off);
            c.off = static_cast<uint8_t>(off < 0 || off > 6 ? 0 : off);
            int64_t biz = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "biz", biz);
            if (biz < 0 || biz > static_cast<int64_t>(pitlane::Biz::MergeOrder)) return bad(resp, "biz");
            c.biz = static_cast<uint8_t>(biz);
            int64_t hedge = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "hedge", hedge);
            if (hedge < 0 || hedge > static_cast<int64_t>(pitlane::Hedge::Covered)) return bad(resp, "hedge");
            c.hedge = static_cast<uint8_t>(hedge);
            int64_t px_mode = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "px_mode", px_mode);
            if (px_mode < 0 || px_mode > static_cast<int64_t>(pitlane::PxMode::OwnBest)) return bad(resp, "px_mode");
            c.px_mode = static_cast<uint8_t>(px_mode);
            int64_t tif = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "tif", tif);
            if (tif < 0 || tif > 5) return bad(resp, "tif");
            c.tif = static_cast<uint8_t>(tif);
            return post(c, resp, &sess);
        }
        if (std::strcmp(req.path, "/api/chase") == 0) {
            if (!allow(sess, pitlane::kPermTrade, resp)) return true;
            char action[16];
            const bool has_action = trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action);
            c.env = sess_env(sess);
            if (has_action && (std::strcmp(action, "cancel") == 0 || std::strcmp(action, "stop") == 0)) {
                int64_t id = 0;
                if (!trading_ops::key_i64(req.body, req.body_len, "id", id) || id <= 0) return bad(resp, "id");
                c.kind = static_cast<uint8_t>(pitlane::OpsKind::ChaseCancel);
                c.id = static_cast<uint64_t>(id);
                return post(c, resp, &sess);
            }
            int64_t name = 0, side = 0, qty = 0;
            if (!trading_ops::key_i64(req.body, req.body_len, "name", name) ||
                !trading_ops::key_i64(req.body, req.body_len, "side", side) ||
                !trading_ops::key_i64(req.body, req.body_len, "qty", qty)) {
                return bad(resp, "name/side/qty");
            }
            c.kind = static_cast<uint8_t>(pitlane::OpsKind::ChaseCreate);
            c.acct = order_acct(sess, req, resp);
            if (c.acct == 0) return true;
            c.name = static_cast<uint32_t>(name);
            c.side = static_cast<uint8_t>(side);
            c.qty = qty;
            (void)trading_ops::key_i64(req.body, req.body_len, "step_px", c.step_px);
            int64_t interval_ms = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "interval_ms", interval_ms);
            if (interval_ms < 0) return bad(resp, "interval_ms");
            c.slice_us = interval_ms * 1000;
            int64_t take = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "take", take);
            c.mode = take ? 1 : 0;
            int64_t off = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "off", off);
            c.off = static_cast<uint8_t>(off < 0 || off > 6 ? 0 : off);
            int64_t biz = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "biz", biz);
            if (biz < 0 || biz > static_cast<int64_t>(pitlane::Biz::MergeOrder)) return bad(resp, "biz");
            c.biz = static_cast<uint8_t>(biz);
            int64_t hedge = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "hedge", hedge);
            if (hedge < 0 || hedge > static_cast<int64_t>(pitlane::Hedge::Covered)) return bad(resp, "hedge");
            c.hedge = static_cast<uint8_t>(hedge);
            int64_t px_mode = 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "px_mode", px_mode);
            if (px_mode < 0 || px_mode > static_cast<int64_t>(pitlane::PxMode::OwnBest)) return bad(resp, "px_mode");
            c.px_mode = static_cast<uint8_t>(px_mode);
            int64_t tif = 2;
            (void)trading_ops::key_i64(req.body, req.body_len, "tif", tif);
            if (tif < 0 || tif > 5) return bad(resp, "tif");
            c.tif = static_cast<uint8_t>(tif);
            return post(c, resp, &sess);
        }
        if (std::strcmp(req.path, "/api/control") == 0) {
            char action[32];
            if (!trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action)) {
                return bad(resp, "action");
            }
            pitlane::OpsKind kind;
            uint32_t need = pitlane::kPermRiskControl;
            if (std::strcmp(action, "pause") == 0) kind = pitlane::OpsKind::Pause;
            else if (std::strcmp(action, "resume") == 0) kind = pitlane::OpsKind::Resume;
            else if (std::strcmp(action, "halt") == 0) kind = pitlane::OpsKind::Halt;
            else if (std::strcmp(action, "resume_risk") == 0) kind = pitlane::OpsKind::ResumeRisk;
            else if (std::strcmp(action, "reload") == 0) {
                kind = pitlane::OpsKind::Reload;
                need = pitlane::kPermGateway;
            } else if (std::strcmp(action, "stop") == 0) {
                if (sess_env(sess) != pitlane::kEnvLive) return mode_denied(resp, "stop requires live mode");
                kind = pitlane::OpsKind::Stop;
            } else if (std::strcmp(action, "cancel_all") == 0) kind = pitlane::OpsKind::CancelAll;
            else if (std::strcmp(action, "cancel") == 0) {
                int64_t tag = 0;
                if (!trading_ops::key_i64(req.body, req.body_len, "tag", tag) || tag <= 0) return bad(resp, "tag");
                kind = pitlane::OpsKind::CancelOne;
                need = pitlane::kPermTrade;
                c.id = static_cast<uint64_t>(tag);
            } else {
                Out o{json_, kJsonCap, 0};
                o.add("{\"code\":%d,\"msg\":\"unknown action\"}", static_cast<int>(pitlane::kOpsBadReq));
                resp.json(400, json_, static_cast<uint32_t>(o.n));
                return true;
            }
            if (!allow(sess, need, resp)) return true;
            c.kind = static_cast<uint8_t>(kind);
            c.env = sess_env(sess);
            return post(c, resp, &sess);
        }
        return false;
    }

    // ---- lifecycle endpoints ----

    // Pre-trade rules and rolling counters, shared by /api/system and
    // /api/risk/precheck.
    void add_pre(Out& o) noexcept {
        const pitlane::PreLimits& l = pre_.limits();
        const int64_t now = now_us();
        o.add(",\"pre\":{\"orders_1s\":%d,\"orders_10s\":%d,\"market_1s\":%d,\"cancel_ratio_ppm\":%d,"
              "\"cancel_amount_ppm\":%d,\"min_ratio_orders\":%d,\"amount_window_s\":%d,\"self_trade\":%u,"
              "\"open_list\":%d,\"close_list\":%d,\"active\":%d,\"halted\":%u,\"notional\":[",
              static_cast<int>(l.max_orders_1s), static_cast<int>(l.max_orders_10s),
              static_cast<int>(l.max_market_orders_1s), static_cast<int>(l.max_cancel_ratio_ppm),
              static_cast<int>(l.max_cancel_amount_ratio_ppm), static_cast<int>(l.min_orders_for_ratio),
              static_cast<int>(l.cancel_amount_window_s), static_cast<unsigned>(l.self_trade_block),
              pre_.open_blacklist().size(), pre_.close_blacklist().size(), pre_.active_count(),
              static_cast<unsigned>(pre_.halted()));
        for (int i = 0; i < 8; ++i) o.add("%s%lld", i ? "," : "", static_cast<long long>(l.max_notional[i]));
        o.add("],\"accts\":[");
        const int na = accs_.count();
        for (int i = 0; i < na; ++i) {
            const uint32_t a = accs_.spec(i).num;
            o.add("%s{\"acct\":%u,\"o1\":%lld,\"o10\":%lld,\"c10\":%lld,\"n10\":%lld,\"ratio\":%lld}", i ? "," : "",
                  a, static_cast<long long>(pre_.flow().orders(a, 1, now)),
                  static_cast<long long>(pre_.flow().orders(a, 10, now)),
                  static_cast<long long>(pre_.flow().cancels(a, 10, now)),
                  static_cast<long long>(pre_.flow().notional(a, 10, now)),
                  static_cast<long long>(pre_.flow().cancel_ratio_ppm(a)));
        }
        // Exemption list and how many orders skipped the gate. `bypassed` comes
        // from the published snapshot so the card agrees with /api/status.
        pitlane::StatusSnapshot snap{};
        const int64_t bypassed = read_snapshot(snap) ? snap.risk_bypassed : 0;
        o.add("],\"exempt\":\"");
        json_escape(o, pol_.risk_exempt, static_cast<int>(std::strlen(pol_.risk_exempt)));
        o.add("\",\"bypassed\":%lld}", static_cast<long long>(bypassed));
    }

    // Live Rms limits and the two in-process layer flags, shared by
    // /api/system and /api/risk/limits.
    void add_rms(Out& o) noexcept {
        pitlane::StatusSnapshot s{};
        if (!read_snapshot(s)) {
            o.add(",\"rms\":{}");
            return;
        }
        const pitlane::StatusRisk& r = s.risk;
        o.add(",\"rms\":{\"max_order_qty\":%lld,\"max_order_notional\":%lld,\"max_pos_long\":%lld,"
              "\"max_pos_short\":%lld,\"max_daily_notional\":%lld,\"price_band_ppm\":%lld,\"tick_size\":%lld,"
              "\"lot_size\":%lld,\"max_orders_per_sec\":%d,\"max_live_orders\":%d,\"halted\":%u,\"precheck\":%u}",
              static_cast<long long>(r.max_order_qty), static_cast<long long>(r.max_order_notional),
              static_cast<long long>(r.max_pos_long), static_cast<long long>(r.max_pos_short),
              static_cast<long long>(r.max_daily_notional), static_cast<long long>(r.price_band_ppm),
              static_cast<long long>(r.tick_size), static_cast<long long>(r.lot_size),
              static_cast<int>(r.max_orders_per_sec), static_cast<int>(r.max_live_orders),
              static_cast<unsigned>(r.halted), static_cast<unsigned>(r.precheck));
    }

    // Breaker policy: automatic risk guard and strategy consecutive-reject
    // breaker. The GET view reports the live effective values from ops.conf,
    // and POST rewrites only those keys, then reloads through the same
    // trading-thread OpsKind::Reload path as the operator's reload button.
    void add_breaker_fields(Out& o) noexcept {
        o.add("\"risk_guard\":%u,\"max_daily_loss\":%lld,\"max_drawdown_ppm\":%lld,"
              "\"max_reject_ppm\":%d,\"stale_tick_us\":%lld,\"strategy_breaker\":%u,"
              "\"strategy_reject_limit\":%d,\"strategy_pause_us\":%lld",
              static_cast<unsigned>(pol_.risk_guard), static_cast<long long>(pol_.max_daily_loss),
              static_cast<long long>(pol_.max_drawdown_ppm), static_cast<int>(pol_.max_reject_ppm),
              static_cast<long long>(pol_.stale_tick_us), static_cast<unsigned>(pol_.strategy_breaker),
              static_cast<int>(pol_.strategy_reject_limit), static_cast<long long>(pol_.strategy_pause_us));
    }

    void render_breaker_conf(pitlane::HttpResp& resp) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"path\":");
        json_str(o, conf_path_);
        o.add(",");
        add_breaker_fields(o);
        o.add("}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
    }

    bool post_breaker_conf(const pitlane::OpsSession& sess, const pitlane::HttpReq& req,
                           pitlane::HttpResp& resp) noexcept {
        pitlane::OpsPolicy next = pol_;
        int64_t risk_guard = next.risk_guard;
        int64_t daily_loss = next.max_daily_loss;
        int64_t drawdown_ppm = next.max_drawdown_ppm;
        int64_t reject_ppm = next.max_reject_ppm;
        int64_t stale_us = next.stale_tick_us;
        int64_t strategy_breaker = next.strategy_breaker;
        int64_t reject_limit = next.strategy_reject_limit;
        int64_t pause_us = next.strategy_pause_us;
        int64_t v = 0;
        const auto take = [&](const char* key, int64_t& dst, int64_t lo, int64_t hi, const char* err) -> bool {
            if (!trading_ops::key_i64(req.body, req.body_len, key, v)) return true;
            if (v < lo || v > hi) {
                fail(resp, err);
                return false;
            }
            dst = v;
            return true;
        };
        if (!take("risk_guard", risk_guard, 0, 1, "risk_guard must be 0 or 1")) return true;
        if (!take("max_daily_loss", daily_loss, 0, INT64_MAX, "max_daily_loss must not be negative")) return true;
        if (!take("max_drawdown_ppm", drawdown_ppm, 0, 1000000, "max_drawdown_ppm must be 0..1000000"))
            return true;
        if (!take("max_reject_ppm", reject_ppm, 0, 1000000, "max_reject_ppm must be 0..1000000")) return true;
        if (!take("stale_tick_us", stale_us, 0, INT64_MAX, "stale_tick_us must not be negative")) return true;
        if (!take("strategy_breaker", strategy_breaker, 0, 1, "strategy_breaker must be 0 or 1")) return true;
        if (!take("strategy_reject_limit", reject_limit, 1, 1000000, "strategy_reject_limit must be 1..1000000"))
            return true;
        if (!take("strategy_pause_us", pause_us, 0, 86400000000ll, "strategy_pause_us must be 0..86400000000"))
            return true;
        next.risk_guard = static_cast<uint8_t>(risk_guard);
        next.max_daily_loss = daily_loss;
        next.max_drawdown_ppm = drawdown_ppm;
        next.max_reject_ppm = static_cast<int32_t>(reject_ppm);
        next.stale_tick_us = stale_us;
        next.strategy_breaker = static_cast<uint8_t>(strategy_breaker);
        next.strategy_reject_limit = static_cast<int32_t>(reject_limit);
        next.strategy_pause_us = pause_us;
        if (!trading_ops::save_ops_breaker_conf(conf_path_, next)) return fail(resp, "cannot write ops.conf");
        pitlane::OpsCommand c{};
        c.kind = static_cast<uint8_t>(pitlane::OpsKind::Reload);
        c.env = sess_env(sess);
        pitlane::OpsResult r{};
        bool pending = false;
        if (!send(c, r, pending, &sess)) {
            static const char kBusy[] = "{\"code\":4,\"msg\":\"busy\"}";
            resp.json(503, kBusy, sizeof kBusy - 1);
            return true;
        }
        if (r.code == 0) audit_op(sess, "breaker_conf", "save");
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":%d,\"msg\":\"%s\",\"pending\":%u,\"path\":", static_cast<int>(r.code),
              r.code == 0 ? "saved and applied" : "reload failed", pending ? 1u : 0u);
        json_str(o, conf_path_);
        o.add(",");
        add_breaker_fields(o);
        o.add("}");
        resp.json(pending ? 202 : (r.code == 0 ? 200 : 400), json_, static_cast<uint32_t>(o.n));
        return true;
    }

    void render_system(uint8_t env) noexcept {
        pitlane::StatusSnapshot s{};
        const bool snapped = read_snapshot(s);
        int gw_total = 0;
        int gw_on = 0;
        int gw_bad = 0;
        for (int i = 0; i < gw_.count(); ++i) {
            if (gw_.spec(i).env_bit != env) continue;
            ++gw_total;
            const uint8_t st = effective_state(i);
            if (st == pitlane::kGwRunning) ++gw_on;
            else if (st == pitlane::kGwFailed) ++gw_bad;
        }
        StratView sv[kStratHistSlots];
        const int sn = collect_strategy_rows(env, sv, kStratHistSlots);
        int st_total = sn;
        int st_on = 0;
        for (int i = 0; i < sn; ++i) {
            if (sv[i].row.state == pitlane::kStratRunning) ++st_on;
        }
        trading_jobs::ResearchResult rr{};
        trading_jobs::BacktestResult br{};
        const bool has_rr = jobs_.research(rr);
        const bool has_br = jobs_.backtest(br);
        pitlane::Alarm al[pitlane::AlarmBoard::kCap]{};
        const int an = alarms_.recent(al, pitlane::AlarmBoard::kCap, 0, env, true);
        int a_crit = 0;
        int a_warn = 0;
        for (int i = 0; i < an; ++i) {
            if (al[i].sev == pitlane::kAlarmCritical) ++a_crit;
            else if (al[i].sev == pitlane::kAlarmWarn) ++a_warn;
        }
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"state\":%u,\"halted\":%u,\"mode\":\"%s\",\"md_up\":%u,\"td_up\":%u,"
              "\"quotes\":%lld,\"equity\":%lld,\"drawdown\":%lld,\"uptime_us\":%lld,\"snapshot\":%u,"
              "\"gateways\":{\"total\":%d,\"running\":%d,\"failed\":%d},"
              "\"strategies\":{\"total\":%d,\"running\":%d},"
              "\"research\":{\"state\":\"%s\",\"id\":%llu,\"rows\":%d},"
              "\"backtest\":{\"state\":\"%s\",\"id\":%llu},"
              "\"alarms\":{\"critical\":%d,\"warn\":%d},\"web\":{\"port\":%u}",
              static_cast<unsigned>(s.state), static_cast<unsigned>(s.halted), pitlane::acc_env_name(env),
              static_cast<unsigned>(s.md_up), static_cast<unsigned>(s.td_up),
              static_cast<long long>(s.quotes), static_cast<long long>(s.equity),
              static_cast<long long>(s.drawdown), static_cast<long long>(s.uptime_us), snapped ? 1u : 0u,
              gw_total, gw_on, gw_bad, st_total, st_on,
              has_rr ? trading_jobs::job_state_name(rr.state) : "idle",
              static_cast<unsigned long long>(has_rr ? rr.id : 0), has_rr ? rr.rows_n : 0,
              has_br ? trading_jobs::job_state_name(br.state) : "idle",
              static_cast<unsigned long long>(has_br ? br.id : 0), a_crit, a_warn,
              static_cast<unsigned>(http_.port()));
        add_pre(o);
        add_rms(o);
        o.add(",\"caps\":{\"basket_legs\":%d,\"basket_slots\":%d,\"algo_slots\":%d,\"algo_curve\":%d,"
              "\"cond_slots\":%d,\"chase_slots\":%d,\"netting_rows\":%d},"
              "\"manual\":{\"baskets_active\":%d,\"algos_active\":%d}",
              static_cast<int>(pol_.basket_legs), static_cast<int>(pol_.basket_slots),
              static_cast<int>(pol_.algo_slots), static_cast<int>(pol_.algo_curve),
              static_cast<int>(pol_.cond_slots), static_cast<int>(pol_.chase_slots),
              static_cast<int>(pol_.netting_rows),
              manual_baskets_active_.load(std::memory_order_relaxed),
              manual_algos_active_.load(std::memory_order_relaxed));
        o.add("}");
        json_len_ = o.n;
    }

    void render_research() noexcept {
        trading_jobs::ResearchResult r{};
        const bool have = jobs_.research(r);
        const uint64_t req = jobs_.research_req_id();
        if (req != 0 && (!have || r.id != req)) {
            std::snprintf(json_, kJsonCap,
                          "{\"code\":0,\"id\":%llu,\"param_hash\":0,\"state\":\"queued\",\"started_us\":0,\"done_us\":0,"
                          "\"rows_n\":0,\"note\":\"\",\"same_fills\":-1,\"best\":{\"kind\":0,\"window\":0,\"horizon\":0,"
                          "\"sign\":1,\"threshold_ppm\":0,\"n\":0,\"ic\":0,\"rank_ic\":0,\"hit\":0,"
                          "\"turnover\":0,\"score\":0,\"oos_n\":0,\"oos_rank_ic\":0,\"oos_turnover\":0,"
                          "\"oos_score\":0},\"rows\":[]}",
                          static_cast<unsigned long long>(req));
            json_len_ = static_cast<int>(std::strlen(json_));
            return;
        }
        if (!have) {
            static const char kIdle[] =
                "{\"code\":0,\"state\":\"idle\",\"id\":0,\"param_hash\":0,\"rows_n\":0,\"same_fills\":-1,\"rows\":[]}";
            std::snprintf(json_, kJsonCap, "%s", kIdle);
            json_len_ = static_cast<int>(std::strlen(json_));
            return;
        }
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"id\":%llu,\"param_hash\":%u,\"state\":\"%s\",\"started_us\":%lld,\"done_us\":%lld,"
              "\"rows_n\":%d,\"note\":\"%s\",\"same_fills\":%lld,\"best\":{\"kind\":%u,\"window\":%u,\"horizon\":%d,"
              "\"sign\":%d,\"threshold_ppm\":%lld,\"n\":%lld,\"ic\":%lld,\"rank_ic\":%lld,\"hit\":%lld,"
              "\"turnover\":%lld,\"score\":%lld,\"oos_n\":%lld,\"oos_rank_ic\":%lld,"
              "\"oos_turnover\":%lld,\"oos_score\":%lld},\"rows\":[",
              static_cast<unsigned long long>(r.id), r.param_hash, trading_jobs::job_state_name(r.state),
              static_cast<long long>(r.started_us), static_cast<long long>(r.done_us), r.rows_n, r.note,
              static_cast<long long>(r.same_fills),
              static_cast<unsigned>(r.best_kind), static_cast<unsigned>(r.best_window), r.best_horizon,
              static_cast<int>(r.best_sign), static_cast<long long>(r.best_threshold_ppm),
              static_cast<long long>(r.best_n), static_cast<long long>(r.best_ic),
              static_cast<long long>(r.best_rank_ic), static_cast<long long>(r.best_hit),
              static_cast<long long>(r.best_turnover), static_cast<long long>(r.best_score),
              static_cast<long long>(r.best_oos_n), static_cast<long long>(r.best_oos_rank_ic),
              static_cast<long long>(r.best_oos_turnover), static_cast<long long>(r.best_oos_score));
        for (int i = 0; i < r.rows_n; ++i) {
            const trading_jobs::ResearchRowOut& d = r.rows[i];
            if (i) o.add(",");
            o.add("{\"kind\":%d,\"window\":%d,\"horizon\":%d,\"n\":%lld,\"ic\":%lld,\"rank_ic\":%lld,"
                  "\"hit\":%lld,\"turnover\":%lld,\"icir\":%lld,\"score\":%lld}",
                  d.kind, d.window, d.horizon, static_cast<long long>(d.n), static_cast<long long>(d.ic),
                  static_cast<long long>(d.rank_ic), static_cast<long long>(d.hit),
                  static_cast<long long>(d.turnover), static_cast<long long>(d.icir),
                  static_cast<long long>(d.score));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_backtest() noexcept {
        trading_jobs::BacktestResult r{};
        const bool have = jobs_.backtest(r);
        const uint64_t req = jobs_.backtest_req_id();
        if (req != 0 && (!have || r.id != req)) {
            std::snprintf(json_, kJsonCap,
                          "{\"code\":0,\"id\":%llu,\"param_hash\":0,\"state\":\"queued\",\"started_us\":0,"
                          "\"done_us\":0,\"note\":\"\",\"mode\":0,\"kind\":0,\"window\":0,\"sign\":1,"
                          "\"threshold_ppm\":0,\"qty\":0,\"fee_ppm\":0,\"cash\":0,\"points\":0,\"trades\":0,"
                          "\"round_trips\":0,\"wins\":0,\"gross_pnl\":0,\"fees\":0,\"net_pnl\":0,"
                          "\"turnover\":0,\"return_ppm\":0,\"annual_ppm\":0,\"sharpe_ppm\":0,\"max_dd_ppm\":0,"
                          "\"sortino_ppm\":0,\"calmar_ppm\":0,\"benchmark_return_ppm\":0,\"win_ppm\":0,"
                          "\"exposure_ppm\":0,\"final_equity\":0,\"span_us\":0,\"exec_mode\":0,\"exec_bars\":1,"
                          "\"rebalance_bars\":1,\"buckets\":1,\"rebalance_threshold_ppm\":0,"
                          "\"max_spread_ppm\":0,\"min_top_qty\":1,\"slippage_ppm\":0,\"rebalances\":0,"
                          "\"blocked\":0,\"threshold_skips\":0,\"cancels_bt\":0,\"excess_ppm\":0,"
                          "\"info_ratio_milli\":0,\"curve_n\":0,\"dd\":[],\"years\":[],\"months\":[],\"curve\":[]}",
                          static_cast<unsigned long long>(req));
            json_len_ = static_cast<int>(std::strlen(json_));
            return;
        }
        if (!have) {
            static const char kIdle[] =
                "{\"code\":0,\"state\":\"idle\",\"id\":0,\"param_hash\":0,\"curve_n\":0,"
                "\"dd\":[],\"years\":[],\"months\":[],\"curve\":[]}";
            std::snprintf(json_, kJsonCap, "%s", kIdle);
            json_len_ = static_cast<int>(std::strlen(json_));
            return;
        }
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"id\":%llu,\"param_hash\":%u,\"state\":\"%s\",\"started_us\":%lld,"
              "\"done_us\":%lld,\"note\":\"%s\",\"mode\":%u,\"kind\":%u,\"window\":%u,\"sign\":%d,"
              "\"threshold_ppm\":%lld,\"qty\":%lld,\"fee_ppm\":%lld,\"cash\":%lld,\"points\":%lld,"
              "\"trades\":%lld,\"round_trips\":%lld,\"wins\":%lld,\"gross_pnl\":%lld,\"fees\":%lld,"
              "\"net_pnl\":%lld,\"turnover\":%lld,\"return_ppm\":%lld,\"annual_ppm\":%lld,"
              "\"sharpe_ppm\":%lld,\"max_dd_ppm\":%lld,\"sortino_ppm\":%lld,\"calmar_ppm\":%lld,"
              "\"benchmark_return_ppm\":%lld,\"win_ppm\":%lld,\"exposure_ppm\":%lld,\"final_equity\":%lld,"
              "\"span_us\":%lld,\"reprices\":%lld,\"cancels\":%lld,\"max_ahead\":%lld,"
              "\"exec_mode\":%u,\"exec_bars\":%u,\"rebalance_bars\":%d,\"buckets\":%u,"
              "\"rebalance_threshold_ppm\":%lld,\"max_spread_ppm\":%lld,\"min_top_qty\":%lld,"
              "\"slippage_ppm\":%lld,\"rebalances\":%lld,\"blocked\":%lld,\"threshold_skips\":%lld,"
              "\"cancels_bt\":%lld,\"excess_ppm\":%lld,\"info_ratio_milli\":%lld,\"curve_n\":%d,",
              static_cast<unsigned long long>(r.id), r.param_hash, trading_jobs::job_state_name(r.state),
              static_cast<long long>(r.started_us), static_cast<long long>(r.done_us), r.note,
              static_cast<unsigned>(r.mode), static_cast<unsigned>(r.kind), static_cast<unsigned>(r.window),
              static_cast<int>(r.sign), static_cast<long long>(r.threshold_ppm), static_cast<long long>(r.qty),
              static_cast<long long>(r.fee_ppm), static_cast<long long>(r.cash), static_cast<long long>(r.points),
              static_cast<long long>(r.trades), static_cast<long long>(r.round_trips),
              static_cast<long long>(r.wins), static_cast<long long>(r.gross_pnl), static_cast<long long>(r.fees),
              static_cast<long long>(r.net_pnl), static_cast<long long>(r.turnover),
              static_cast<long long>(r.return_ppm), static_cast<long long>(r.annual_ppm),
              static_cast<long long>(r.sharpe_ppm), static_cast<long long>(r.max_dd_ppm),
              static_cast<long long>(r.sortino_ppm), static_cast<long long>(r.calmar_ppm),
              static_cast<long long>(r.benchmark_return_ppm), static_cast<long long>(r.win_ppm),
              static_cast<long long>(r.exposure_ppm), static_cast<long long>(r.final_equity),
              static_cast<long long>(r.span_us), static_cast<long long>(r.reprices),
              static_cast<long long>(r.cancels), static_cast<long long>(r.max_ahead),
              static_cast<unsigned>(r.exec_mode), static_cast<unsigned>(r.exec_bars), r.rebalance_bars,
              static_cast<unsigned>(r.buckets), static_cast<long long>(r.rebalance_threshold_ppm),
              static_cast<long long>(r.max_spread_ppm), static_cast<long long>(r.min_top_qty),
              static_cast<long long>(r.slippage_ppm), static_cast<long long>(r.rebalances),
              static_cast<long long>(r.blocked), static_cast<long long>(r.threshold_skips),
              static_cast<long long>(r.cancels_bt), static_cast<long long>(r.excess_ppm),
              static_cast<long long>(r.info_ratio_milli), r.curve_n);
        o.add("\"dd\":[");
        for (int i = 0; i < r.dd_n && i < 8; ++i) {
            const trading_study::DrawdownRow& d = r.dd[i];
            if (i) o.add(",");
            o.add("{\"peak\":%d,\"trough\":%d,\"recover\":%d,\"depth\":%lld,\"length\":%d,"
                  "\"to_trough\":%d,\"recovery\":%d,\"peak_us\":%lld,\"trough_us\":%lld,"
                  "\"recover_us\":%lld}",
                  d.peak_idx, d.trough_idx, d.recover_idx, static_cast<long long>(d.depth_ppm), d.length_bars,
                  d.to_trough_bars, d.recovery_bars, static_cast<long long>(d.peak_us),
                  static_cast<long long>(d.trough_us), static_cast<long long>(d.recover_us));
        }
        o.add("],\"years\":[");
        for (int i = 0; i < r.year_n && i < 24; ++i) {
            if (i) o.add(",");
            o.add("{\"y\":%d,\"ret\":%lld}", static_cast<int>(r.years[i].year),
                  static_cast<long long>(r.years[i].return_ppm));
        }
        o.add("],\"months\":[");
        for (int i = 0; i < r.month_n && i < 96; ++i) {
            if (i) o.add(",");
            o.add("{\"y\":%d,\"m\":%d,\"ret\":%lld}", static_cast<int>(r.months[i].year),
                  static_cast<int>(r.months[i].month), static_cast<long long>(r.months[i].return_ppm));
        }
        o.add("],\"curve\":[");
        for (int i = 0; i < r.curve_n; ++i) {
            if (i) o.add(",");
            o.add("{\"t\":%lld,\"eq\":%lld,\"dd\":%lld}", static_cast<long long>(r.curve[i].ts_us),
                  static_cast<long long>(r.curve[i].equity), static_cast<long long>(r.curve[i].dd_ppm));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_research_factors() noexcept {
        struct Row {
            uint8_t kind;
            const char* name;
            uint16_t min_window;
            const char* desc;
        };
        static const Row rows[] = {
            {1, "return", 2, "last sample return"},
            {2, "momentum", 2, "window price change"},
            {3, "volatility", 3, "mean absolute sample return"},
            {4, "zscore", 3, "distance from window mean in standard deviations"},
            {5, "ema", 2, "exponential moving average level"},
            {6, "rsi", 2, "gain share over window"},
            {7, "ofi", 2, "top-of-book order-flow imbalance step"},
            {8, "imbalance", 1, "top-of-book bid/ask queue imbalance"},
            {10, "autocorr", 3, "lag-1 return autocorrelation"},
            {11, "range_pos", 2, "position inside trailing high-low range"},
            {12, "illiquidity", 2, "return per unit top-of-book depth"},
            {13, "flow_pressure", 2, "cumulative normalized order-flow pressure"},
        };
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"count\":%d,\"items\":[", static_cast<int>(sizeof rows / sizeof rows[0]));
        for (std::size_t i = 0; i < sizeof rows / sizeof rows[0]; ++i) {
            if (i) o.add(",");
            o.add("{\"kind\":%u,\"name\":\"%s\",\"min_window\":%u,\"desc\":\"%s\"}",
                  static_cast<unsigned>(rows[i].kind), rows[i].name, static_cast<unsigned>(rows[i].min_window),
                  rows[i].desc);
        }
        o.add("]}");
        json_len_ = o.n;
    }

    void render_jobs_history() noexcept {
        trading_jobs::JobHistoryBoard hb{};
        (void)jobs_.history(hb);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"count\":%d,\"items\":[", hb.count);
        for (int i = 0; i < hb.count; ++i) {
            const trading_jobs::JobHistoryEntry& e = hb.row[i];
            if (i) o.add(",");
            o.add("{\"id\":%llu,\"param_hash\":%u,\"kind\":%u,\"state\":\"%s\",\"mode\":%u,"
                  "\"factor_kind\":%u,\"window\":%u,\"sign\":%d,\"threshold_ppm\":%lld,\"fee_ppm\":%lld,"
                  "\"cash\":%lld,\"exec_mode\":%u,\"exec_bars\":%u,\"rebalance_bars\":%d,\"buckets\":%u,"
                  "\"rebalance_threshold_ppm\":%lld,\"max_spread_ppm\":%lld,\"min_top_qty\":%lld,"
                  "\"slippage_ppm\":%lld,\"allow_short\":%u,\"skip_locked\":%u,\"started_us\":%lld,"
                  "\"done_us\":%lld,\"return_ppm\":%lld,\"excess_ppm\":%lld,\"trades\":%lld,\"fees\":%lld,"
                  "\"rows_n\":%lld,\"blocked\":%lld,\"tape\":",
                  static_cast<unsigned long long>(e.id), e.param_hash, static_cast<unsigned>(e.kind),
                  trading_jobs::job_state_name(e.state), static_cast<unsigned>(e.mode),
                  static_cast<unsigned>(e.factor_kind), static_cast<unsigned>(e.window), static_cast<int>(e.sign),
                  static_cast<long long>(e.threshold_ppm), static_cast<long long>(e.fee_ppm),
                  static_cast<long long>(e.cash), static_cast<unsigned>(e.exec_mode),
                  static_cast<unsigned>(e.exec_bars), e.rebalance_bars, static_cast<unsigned>(e.buckets),
                  static_cast<long long>(e.rebalance_threshold_ppm), static_cast<long long>(e.max_spread_ppm),
                  static_cast<long long>(e.min_top_qty), static_cast<long long>(e.slippage_ppm),
                  static_cast<unsigned>(e.allow_short), static_cast<unsigned>(e.skip_locked),
                  static_cast<long long>(e.started_us), static_cast<long long>(e.done_us),
                  static_cast<long long>(e.return_ppm), static_cast<long long>(e.excess_ppm),
                  static_cast<long long>(e.trades), static_cast<long long>(e.fees),
                  static_cast<long long>(e.rows_n), static_cast<long long>(e.blocked));
            json_str(o, e.tape);
            o.add(",\"note\":");
            json_str(o, e.note);
            o.add("}");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // Tape endpoints accept only relative paths so a query cannot escape the
    // working directory.
    static bool tape_path_ok(const char* p) noexcept {
        if (!p || !p[0] || p[0] == '/') return false;
        return std::strstr(p, "..") == nullptr;
    }

    // Resolves a console tape path under the process directory first and then
    // the configured work dir, so a work dir outside the process directory is
    // still reachable. The input check keeps absolute paths and `..` out.
    bool resolve_tape_path(const char* in, char* out, std::size_t cap) const noexcept {
        if (!tape_path_ok(in) || !out || cap == 0) return false;
        if (::access(in, R_OK) == 0) {
            std::snprintf(out, cap, "%s", in);
            return true;
        }
        if (!work_dir_[0]) return false;
        char joined[512]{};
        const int n = std::snprintf(joined, sizeof joined, "%s/%s", work_dir_, in);
        if (n <= 0 || static_cast<std::size_t>(n) >= sizeof joined) return false;
        if (::access(joined, R_OK) != 0) return false;
        std::snprintf(out, cap, "%s", joined);
        return true;
    }

    bool tape_missing(pitlane::HttpResp& resp) noexcept {
        static const char kMissing[] = "{\"code\":1,\"msg\":\"missing tape\"}";
        resp.json(404, kMissing, sizeof kMissing - 1);
        return true;
    }

    bool tape_not_found(pitlane::HttpResp& resp) noexcept {
        static const char kNotFound[] = "{\"code\":1,\"msg\":\"tape not found\"}";
        resp.json(400, kNotFound, sizeof kNotFound - 1);
        return true;
    }

    bool tape_meta(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char path[512]{};
        if (!trading_ops::query_str(req.query, "path", path, sizeof path) || !tape_path_ok(path)) {
            return bad(resp, "path");
        }
        char resolved[512]{};
        if (!resolve_tape_path(path, resolved, sizeof resolved)) return tape_missing(resp);
        std::snprintf(path, sizeof path, "%s", resolved);
        if (pitlane::mbo_tape_detail::is_mbo_tape(path)) {
            pitlane::MboTapeReader r;
            pitlane::MboTapeMeta m{};
            if (!r.open(path) || !r.meta(m)) return tape_missing(resp);
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"path\":\"%s\",\"kind\":\"mbo\",\"versions\":%u,\"blocks\":%u,"
                  "\"rows\":%llu,\"bytes\":%llu,\"first_ts\":%lld,\"last_ts\":%lld,\"last_version\":%u}",
                  path, static_cast<unsigned>(m.versions), static_cast<unsigned>(m.blocks),
                  static_cast<unsigned long long>(m.rows), static_cast<unsigned long long>(m.bytes),
                  static_cast<long long>(m.first_us), static_cast<long long>(m.last_us),
                  static_cast<unsigned>(m.versions));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (pitlane::tape_detail::is_block_tape(path)) {
            pitlane::BlockTapeReader r;
            pitlane::TapeMeta m{};
            if (!r.open(path) || !r.meta(m)) return tape_missing(resp);
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"path\":\"%s\",\"kind\":\"block\",\"versions\":%u,\"blocks\":%u,\"symbol\":%u,"
                  "\"rows\":%llu,\"bytes\":%llu,\"first_ts\":%lld,\"last_ts\":%lld,\"last_version\":%u}",
                  path, static_cast<unsigned>(m.versions), static_cast<unsigned>(m.blocks),
                  static_cast<unsigned>(m.symbol), static_cast<unsigned long long>(m.rows),
                  static_cast<unsigned long long>(m.bytes), static_cast<long long>(m.first_ts),
                  static_cast<long long>(m.last_ts), static_cast<unsigned>(m.versions));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (pitlane::is_parquet_file(path)) {
            pitlane::ParquetMeta m{};
            char pe[128]{};
            if (!pitlane::parquet_read_quote_meta(path, m, pe, sizeof pe)) return bad(resp, "parquet metadata");
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"path\":\"%s\",\"kind\":\"parquet\",\"parquet_kind\":\"%s\","
                  "\"schema_version\":%u,\"versions\":0,\"blocks\":%u,\"symbol\":%u,\"instrument\":\"%s\","
                  "\"rows\":%llu,\"bytes\":%llu,\"first_ts\":%lld,\"last_ts\":%lld,\"last_version\":0}",
                  path, m.kind, static_cast<unsigned>(m.schema_version), static_cast<unsigned>(m.row_groups),
                  static_cast<unsigned>(m.symbol), m.instrument, static_cast<unsigned long long>(m.rows),
                  static_cast<unsigned long long>(m.bytes), static_cast<long long>(m.first_us),
                  static_cast<long long>(m.last_us));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        // CSV tapes are not versioned blocks, but the Data tab still wants the
        // row count and file size instead of a hard-coded zero.
        std::FILE* f = std::fopen(path, "rb");
        if (!f) return tape_missing(resp);
        uint64_t rows = 0;
        int64_t first_ts = 0, last_ts = 0;
        char line[512];
        while (std::fgets(line, sizeof line, f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (*p == '\0' || *p == '\r' || *p == '\n' || *p == '#') continue;
            char* end = nullptr;
            const long long ts = std::strtoll(p, &end, 10);
            if (end == p || ts <= 0) continue;  // header or zero padding
            if (rows == 0) first_ts = ts;
            last_ts = ts;
            ++rows;
        }
        const long bytes = std::ftell(f);
        std::fclose(f);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"path\":\"%s\",\"kind\":\"csv\",\"versions\":0,\"blocks\":0,\"rows\":%llu,"
              "\"bytes\":%lld,\"first_ts\":%lld,\"last_ts\":%lld,\"last_version\":0}",
              path, static_cast<unsigned long long>(rows), bytes > 0 ? static_cast<long long>(bytes) : 0ll,
              static_cast<long long>(first_ts), static_cast<long long>(last_ts));
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    bool tape_rows(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char path[512]{};
        if (!trading_ops::query_str(req.query, "path", path, sizeof path) || !tape_path_ok(path)) {
            return bad(resp, "path");
        }
        int64_t version = 0, since = INT64_MIN, until = INT64_MAX, offset = 0, limit = 50, cols = 255;
        (void)trading_ops::query_i64(req.query, "version", version);
        (void)trading_ops::query_i64(req.query, "since", since);
        (void)trading_ops::query_i64(req.query, "until", until);
        (void)trading_ops::query_i64(req.query, "offset", offset);
        (void)trading_ops::query_i64(req.query, "limit", limit);
        (void)trading_ops::query_i64(req.query, "cols", cols);
        if (offset < 0) offset = 0;
        if (offset > 0x7fffffffll) offset = 0x7fffffffll;
        if (limit <= 0) limit = 50;
        if (limit > 500) limit = 500; // keeps a full page well under kJsonCap
        if (cols < 1) cols = 1;
        if (cols > 255) cols = 255;
        if (since > until) return bad(resp, "since/until");
        char resolved[512]{};
        if (!resolve_tape_path(path, resolved, sizeof resolved)) return tape_missing(resp);
        std::snprintf(path, sizeof path, "%s", resolved);
        if (pitlane::mbo_tape_detail::is_mbo_tape(path)) {
            pitlane::MboTapeReader r;
            pitlane::MboTapeMeta m{};
            if (!r.open(path) || !r.meta(m)) return tape_missing(resp);
            uint32_t want_v = 0;
            if (version > 0) {
                if (version > static_cast<int64_t>(m.versions)) return bad(resp, "version");
                want_v = static_cast<uint32_t>(version);
            }
            const uint32_t shown_v = want_v ? want_v : m.versions;
            uint32_t cap = static_cast<uint32_t>(limit);
            if (cap > 300) cap = 300; // keeps one event page inside kJsonCap
            pitlane::SameEvent ev[300]{};
            uint32_t got = 0;
            if (!r.rows(want_v, static_cast<uint32_t>(offset), cap, ev, cap, got)) return bad(resp, "version");
            const uint64_t total = r.rows_of(want_v);
            static const char* kKinds[] = {"-", "mbo", "quote", "print", "snap", "timer"};
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"version\":%u,\"rows\":%u,\"total\":%llu,\"ticks\":[",
                  static_cast<unsigned>(shown_v), static_cast<unsigned>(got),
                  static_cast<unsigned long long>(total));
            bool first = true;
            for (uint32_t i = 0; i < got; ++i) {
                const pitlane::SameEvent& e = ev[i];
                if (since != INT64_MIN && e.local_us < since) continue;
                if (until != INT64_MAX && e.local_us > until) continue;
                const char* kn = e.kind <= 5 ? kKinds[e.kind] : "-";
                if (!first) o.add(",");
                first = false;
                o.add("{\"ts\":%lld,\"exch\":%lld,\"local\":%lld,\"name\":%u,\"kind\":\"%s\",\"seq\":%llu,"
                      "\"id\":%llu,\"px\":%lld,\"qty\":%lld,\"side\":%u,\"act\":%u,\"last\":%u}",
                      static_cast<long long>(e.local_us), static_cast<long long>(e.exch_us),
                      static_cast<long long>(e.local_us), static_cast<unsigned>(e.name), kn,
                      static_cast<unsigned long long>(e.seq), static_cast<unsigned long long>(e.id),
                      static_cast<long long>(e.px), static_cast<long long>(e.qty), static_cast<unsigned>(e.side),
                      static_cast<unsigned>(e.act), static_cast<unsigned>(e.last));
            }
            o.add("]}");
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (pitlane::is_parquet_file(path)) {
            pitlane::ParquetMeta pm{};
            char pe[160]{};
            if (!pitlane::parquet_read_quote_meta(path, pm, pe, sizeof pe)) return bad(resp, "parquet metadata");
            const uint32_t cap = limit > 300 ? 300 : static_cast<uint32_t>(limit);
            Out o{json_, kJsonCap, 0};
            if (std::strcmp(pm.kind, "event") == 0) {
                std::vector<pitlane::SameEvent> ev;
                uint64_t total = 0;
                if (!pitlane::parquet_read_event_page(path, since, until, static_cast<uint64_t>(offset), cap, ev,
                                                      total, pe, sizeof pe))
                    return bad(resp, "parquet rows");
                static const char* kKinds[] = {"-", "mbo", "quote", "print", "snap", "timer"};
                o.add("{\"code\":0,\"version\":0,\"rows\":%u,\"total\":%llu,\"ticks\":[",
                      static_cast<unsigned>(ev.size()), static_cast<unsigned long long>(total));
                for (std::size_t i = 0; i < ev.size(); ++i) {
                    const pitlane::SameEvent& e = ev[i];
                    const char* kn = e.kind <= 5 ? kKinds[e.kind] : "-";
                    if (i) o.add(",");
                    o.add("{\"ts\":%lld,\"exch\":%lld,\"local\":%lld,\"name\":%u,\"kind\":\"%s\","
                          "\"seq\":%llu,\"id\":%llu,\"px\":%lld,\"qty\":%lld,\"side\":%u,\"act\":%u,"
                          "\"last\":%u}",
                          static_cast<long long>(e.local_us), static_cast<long long>(e.exch_us),
                          static_cast<long long>(e.local_us), static_cast<unsigned>(e.name), kn,
                          static_cast<unsigned long long>(e.seq), static_cast<unsigned long long>(e.id),
                          static_cast<long long>(e.px), static_cast<long long>(e.qty),
                          static_cast<unsigned>(e.side), static_cast<unsigned>(e.act), static_cast<unsigned>(e.last));
                }
                o.add("]}");
                resp.json(200, json_, static_cast<uint32_t>(o.n));
                return true;
            }
            std::vector<pitlane::Quote> rows;
            uint64_t total = 0;
            if (!pitlane::parquet_read_quote_page(path, since, until, static_cast<uint64_t>(offset), cap, rows, total,
                                                  pe, sizeof pe))
                return bad(resp, "parquet rows");
            const uint8_t colbits = static_cast<uint8_t>(cols);
            o.add("{\"code\":0,\"version\":0,\"rows\":%u,\"total\":%llu,\"ticks\":[",
                  static_cast<unsigned>(rows.size()), static_cast<unsigned long long>(total));
            for (std::size_t i = 0; i < rows.size(); ++i) {
                const pitlane::Quote& k = rows[i];
                if (i) o.add(",");
                o.add("{");
                const char* sep = "";
                if (colbits & pitlane::kTapeColExch) {
                    o.add("\"ts\":%lld", static_cast<long long>(k.exch_us));
                    sep = ",";
                }
                if (colbits & pitlane::kTapeColBid) {
                    o.add("%s\"bid\":%lld", sep, static_cast<long long>(k.bid_px));
                    sep = ",";
                }
                if (colbits & pitlane::kTapeColAsk) {
                    o.add("%s\"ask\":%lld", sep, static_cast<long long>(k.ask_px));
                    sep = ",";
                }
                if (colbits & pitlane::kTapeColLast) {
                    o.add("%s\"last\":%lld", sep, static_cast<long long>(k.last_px));
                    sep = ",";
                }
                if (colbits & pitlane::kTapeColBidQty) {
                    o.add("%s\"bid_qty\":%lld", sep, static_cast<long long>(k.bid_qty));
                    sep = ",";
                }
                if (colbits & pitlane::kTapeColAskQty) {
                    o.add("%s\"ask_qty\":%lld", sep, static_cast<long long>(k.ask_qty));
                    sep = ",";
                }
                o.add("}");
            }
            o.add("]}");
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (!pitlane::tape_detail::is_block_tape(path)) return bad(resp, "block tape");

        pitlane::BlockTapeReader r;
        pitlane::TapeMeta m{};
        if (!r.open(path) || !r.meta(m)) return tape_missing(resp);
        uint32_t want_v = 0;
        if (version > 0) {
            if (version > static_cast<int64_t>(m.versions)) return bad(resp, "version");
            want_v = static_cast<uint32_t>(version);
        }
        const uint32_t shown_v = want_v ? want_v : m.versions;
        const uint8_t colbits = static_cast<uint8_t>(cols);
        pitlane::TapeTick ticks[500]{};
        uint32_t n = 0;
        if (!r.rows(want_v, since, until, static_cast<uint32_t>(offset), static_cast<uint32_t>(limit), colbits, ticks,
                    static_cast<uint32_t>(limit), n)) {
            return bad(resp, "version");
        }
        const uint64_t total = r.rows_of(want_v);

        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"version\":%u,\"rows\":%u,\"total\":%llu,\"ticks\":[", static_cast<unsigned>(shown_v),
              static_cast<unsigned>(n), static_cast<unsigned long long>(total));
        for (uint32_t i = 0; i < n; ++i) {
            const pitlane::TapeTick& k = ticks[i];
            if (i) o.add(",");
            o.add("{");
            const char* sep = "";
            if (colbits & pitlane::kTapeColExch) {
                o.add("\"ts\":%lld", static_cast<long long>(k.exch_us));
                sep = ",";
            }
            if (colbits & pitlane::kTapeColBid) {
                o.add("%s\"bid\":%lld", sep, static_cast<long long>(k.bid_px));
                sep = ",";
            }
            if (colbits & pitlane::kTapeColAsk) {
                o.add("%s\"ask\":%lld", sep, static_cast<long long>(k.ask_px));
                sep = ",";
            }
            if (colbits & pitlane::kTapeColLast) {
                o.add("%s\"last\":%lld", sep, static_cast<long long>(k.last_px));
                sep = ",";
            }
            if (colbits & pitlane::kTapeColBidQty) {
                o.add("%s\"bid_qty\":%lld", sep, static_cast<long long>(k.bid_qty));
                sep = ",";
            }
            if (colbits & pitlane::kTapeColAskQty) {
                o.add("%s\"ask_qty\":%lld", sep, static_cast<long long>(k.ask_qty));
                sep = ",";
            }
            o.add("}");
        }
        o.add("]}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    bool tape_describe(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char path[512]{};
        if (!trading_ops::query_str(req.query, "path", path, sizeof path) || !tape_path_ok(path)) {
            return bad(resp, "path");
        }
        int64_t version = 0;
        (void)trading_ops::query_i64(req.query, "version", version);
        char resolved[512]{};
        if (!resolve_tape_path(path, resolved, sizeof resolved)) return tape_missing(resp);
        std::snprintf(path, sizeof path, "%s", resolved);
        if (pitlane::mbo_tape_detail::is_mbo_tape(path)) {
            pitlane::MboTapeReader r;
            pitlane::MboTapeMeta m{};
            if (!r.open(path) || !r.meta(m)) return tape_missing(resp);
            uint32_t want_v = 0;
            if (version > 0) {
                if (version > static_cast<int64_t>(m.versions)) return bad(resp, "version");
                want_v = static_cast<uint32_t>(version);
            }
            const uint32_t shown_v = want_v ? want_v : m.versions;
            const uint64_t total = r.rows_of(want_v);
            // A describe scans a bounded prefix: an event tape can be huge and
            // this runs on the console thread.
            constexpr uint64_t kScanRows = 262144;
            struct Col {
                int64_t min{INT64_MAX};
                int64_t max{INT64_MIN};
                int64_t last{0};
                long double sum{0};
            };
            auto note = [](Col& c, int64_t v) {
                if (v < c.min) c.min = v;
                if (v > c.max) c.max = v;
                c.last = v;
                c.sum += v;
            };
            Col ex{}, loc{}, px{}, qty{}, seq{};
            int64_t counts[6]{};
            uint64_t at = 0;
            pitlane::SameEvent buf[512];
            while (at < total && at < kScanRows) {
                const uint64_t left = total - at;
                const uint32_t want = left < 512 ? static_cast<uint32_t>(left) : 512;
                uint32_t n = 0;
                if (!r.rows(want_v, static_cast<uint32_t>(at), want, buf, want, n) || n == 0) break;
                for (uint32_t i = 0; i < n; ++i) {
                    const pitlane::SameEvent& e = buf[i];
                    if (e.kind <= 5) ++counts[e.kind];
                    note(ex, e.exch_us);
                    note(loc, e.local_us);
                    if (e.px > 0) note(px, e.px);
                    if (e.qty > 0) note(qty, e.qty);
                    if (e.seq > 0) note(seq, static_cast<int64_t>(e.seq));
                }
                at += n;
            }
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"version\":%u,\"rows\":%llu,\"scanned\":%llu,\"cols\":[",
                  static_cast<unsigned>(shown_v), static_cast<unsigned long long>(total),
                  static_cast<unsigned long long>(at));
            bool first = true;
            auto emit = [&](const char* name, const Col& c) {
                const bool any = c.min != INT64_MAX;
                const int64_t lo = any ? c.min : 0;
                const int64_t hi = any ? c.max : 0;
                const double mean = at > 0 ? static_cast<double>(c.sum / static_cast<long double>(at)) : 0.0;
                if (!first) o.add(",");
                first = false;
                o.add("{\"name\":\"%s\",\"min\":%lld,\"max\":%lld,\"last\":%lld,\"mean\":%.3f}", name,
                      static_cast<long long>(lo), static_cast<long long>(hi), static_cast<long long>(c.last), mean);
            };
            emit("exch_us", ex);
            emit("local_us", loc);
            emit("px", px);
            emit("qty", qty);
            emit("seq", seq);
            static const char* kKinds[] = {"-", "mbo", "quote", "print", "snap", "timer"};
            char label[24];
            for (int k = 1; k <= 5; ++k) {
                if (counts[k] <= 0) continue;
                std::snprintf(label, sizeof label, "count.%s", kKinds[k]);
                Col c{};
                c.min = counts[k];
                c.max = counts[k];
                c.last = counts[k];
                c.sum = 0;
                if (!first) o.add(",");
                first = false;
                const double share =
                    at > 0 ? static_cast<double>(counts[k]) * 100.0 / static_cast<double>(at) : 0.0;
                o.add("{\"name\":\"%s\",\"min\":%lld,\"max\":%lld,\"last\":%lld,\"mean\":%.3f}", label,
                      static_cast<long long>(c.min), static_cast<long long>(c.max),
                      static_cast<long long>(c.last), share);
            }
            o.add("]}");
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (pitlane::is_parquet_file(path)) {
            pitlane::ParquetMeta pm{};
            char pe[160]{};
            if (!pitlane::parquet_read_quote_meta(path, pm, pe, sizeof pe)) return bad(resp, "parquet metadata");
            constexpr uint32_t kScan = 262144;
            Out o{json_, kJsonCap, 0};
            if (std::strcmp(pm.kind, "event") == 0) {
                std::vector<pitlane::SameEvent> ev;
                uint64_t total = 0;
                if (!pitlane::parquet_read_event_page(path, INT64_MIN, INT64_MAX, 0, kScan, ev, total, pe,
                                                      sizeof pe))
                    return bad(resp, "parquet describe");
                struct Col {
                    int64_t min{INT64_MAX};
                    int64_t max{INT64_MIN};
                    int64_t last{0};
                    long double sum{0};
                };
                auto note = [](Col& c, int64_t v) {
                    if (v < c.min) c.min = v;
                    if (v > c.max) c.max = v;
                    c.last = v;
                    c.sum += v;
                };
                Col ex{}, loc{}, px{}, qty{}, seq{};
                int64_t counts[6]{};
                for (const pitlane::SameEvent& e : ev) {
                    if (e.kind <= 5) ++counts[e.kind];
                    note(ex, e.exch_us);
                    note(loc, e.local_us);
                    if (e.px > 0) note(px, e.px);
                    if (e.qty > 0) note(qty, e.qty);
                    if (e.seq > 0) note(seq, static_cast<int64_t>(e.seq));
                }
                const uint64_t at = ev.size();
                o.add("{\"code\":0,\"version\":0,\"rows\":%llu,\"scanned\":%llu,\"cols\":[",
                      static_cast<unsigned long long>(total), static_cast<unsigned long long>(at));
                bool first = true;
                auto emit = [&](const char* name, const Col& c) {
                    const bool any = c.min != INT64_MAX;
                    const int64_t lo = any ? c.min : 0;
                    const int64_t hi = any ? c.max : 0;
                    const double mean = at > 0 ? static_cast<double>(c.sum / static_cast<long double>(at)) : 0.0;
                    if (!first) o.add(",");
                    first = false;
                    o.add("{\"name\":\"%s\",\"min\":%lld,\"max\":%lld,\"last\":%lld,\"mean\":%.3f}", name,
                          static_cast<long long>(lo), static_cast<long long>(hi), static_cast<long long>(c.last),
                          mean);
                };
                emit("exch_us", ex);
                emit("local_us", loc);
                emit("px", px);
                emit("qty", qty);
                emit("seq", seq);
                static const char* kKinds[] = {"-", "mbo", "quote", "print", "snap", "timer"};
                for (int k = 1; k <= 5; ++k) {
                    if (counts[k] <= 0) continue;
                    const double share = at > 0 ? static_cast<double>(counts[k]) * 100.0 / static_cast<double>(at)
                                                : 0.0;
                    if (!first) o.add(",");
                    first = false;
                    o.add("{\"name\":\"count.%s\",\"min\":%lld,\"max\":%lld,\"last\":%lld,\"mean\":%.3f}",
                          kKinds[k], static_cast<long long>(counts[k]), static_cast<long long>(counts[k]),
                          static_cast<long long>(counts[k]), share);
                }
                o.add("]}");
                resp.json(200, json_, static_cast<uint32_t>(o.n));
                return true;
            }
            std::vector<pitlane::Quote> rows;
            uint64_t total = 0;
            if (!pitlane::parquet_read_quote_page(path, INT64_MIN, INT64_MAX, 0, kScan, rows, total, pe, sizeof pe))
                return bad(resp, "parquet describe");
            struct S {
                int64_t min{INT64_MAX};
                int64_t max{INT64_MIN};
                int64_t last{0};
                long double sum{0};
                void add(int64_t v) {
                    if (v < min) min = v;
                    if (v > max) max = v;
                    last = v;
                    sum += v;
                }
            } c[8];
            for (const pitlane::Quote& q : rows) {
                c[0].add(q.exch_us);
                c[1].add(q.local_us > 0 ? q.local_us : q.exch_us);
                c[2].add(q.bid_px);
                c[3].add(q.ask_px);
                c[4].add(q.last_px);
                c[5].add(q.bid_qty);
                c[6].add(q.ask_qty);
                c[7].add(q.last_qty);
            }
            static const char* kNames[8] = {"exch_us", "local_us", "bid_px", "ask_px",
                                             "last_px", "bid_qty",  "ask_qty", "last_qty"};
            const uint64_t at = rows.size();
            o.add("{\"code\":0,\"version\":0,\"rows\":%llu,\"scanned\":%llu,\"cols\":[",
                  static_cast<unsigned long long>(total), static_cast<unsigned long long>(at));
            for (int i = 0; i < 8; ++i) {
                if (i) o.add(",");
                const bool any = c[i].min != INT64_MAX;
                const double mean = at > 0 ? static_cast<double>(c[i].sum / static_cast<long double>(at)) : 0.0;
                o.add("{\"name\":\"%s\",\"min\":%lld,\"max\":%lld,\"last\":%lld,\"mean\":%.6f}", kNames[i],
                      static_cast<long long>(any ? c[i].min : 0), static_cast<long long>(any ? c[i].max : 0),
                      static_cast<long long>(c[i].last), mean);
            }
            o.add("]}");
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (!pitlane::tape_detail::is_block_tape(path)) return bad(resp, "block tape");

        pitlane::BlockTapeReader r;
        pitlane::TapeMeta m{};
        if (!r.open(path) || !r.meta(m)) return tape_missing(resp);
        uint32_t want_v = 0;
        if (version > 0) {
            if (version > static_cast<int64_t>(m.versions)) return bad(resp, "version");
            want_v = static_cast<uint32_t>(version);
        }
        pitlane::TapeStats st{};
        if (!r.describe(want_v, st)) return bad(resp, "version");
        static const char* kNames[pitlane::kTapeColumns] = {"exch_us", "local_us", "bid_px", "ask_px",
                                                            "last_px", "bid_qty",  "ask_qty", "last_qty"};
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"version\":%u,\"rows\":%llu,\"cols\":[", static_cast<unsigned>(st.version),
              static_cast<unsigned long long>(st.rows));
        for (uint32_t c = 0; c < pitlane::kTapeColumns; ++c) {
            if (c) o.add(",");
            const pitlane::TapeColStats& s = st.col[c];
            o.add("{\"name\":\"%s\",\"min\":%lld,\"max\":%lld,\"last\":%lld,\"mean\":%.6f}", kNames[c],
                  static_cast<long long>(s.min), static_cast<long long>(s.max), static_cast<long long>(s.last),
                  s.mean);
        }
        o.add("]}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    static int64_t strat_sat_add(int64_t a, int64_t b) noexcept {
        if (b > 0 && a > INT64_MAX - b) return INT64_MAX;
        if (b < 0 && a < INT64_MIN - b) return INT64_MIN;
        return a + b;
    }

    // Collect the in-process registry rows and the out-of-process seat rows
    // that belong to `env`. The caller owns `out`; `hist_slot` selects the
    // matching fixed history ring (0..7 inline, 8..71 seats).
    int collect_strategy_rows(uint8_t env, StratView* out, int cap) noexcept {
        if (!out || cap <= 0) return 0;
        int n = 0;
        for (int i = 0; i < pitlane::StrategyRegistry::kMaxStrategies && n < cap; ++i) {
            pitlane::StratRow r{};
            if (!strategies_.read(i, r) || !r.id[0] || r.env != env) continue;
            r.origin = 0;
            r.seat = 0;
            out[n].row = r;
            out[n].hist_slot = i;
            ++n;
        }
        if (cluster_share_) {
            for (int s = 0; s < static_cast<int>(pitlane::kMaxStrategySeats) && n < cap; ++s) {
                pitlane::StratRow r{};
                int64_t stamp = 0;
                if (!trading_mp::mp_strat_load(cluster_share_->seat_perf[s], r, stamp) || !r.id[0] ||
                    r.env != env) {
                    continue;
                }
                r.origin = 1;
                r.seat = static_cast<uint8_t>(s);
                if (r.started_us == 0) r.started_us = stamp;
                out[n].row = r;
                out[n].hist_slot = pitlane::StrategyRegistry::kMaxStrategies + s;
                ++n;
            }
        }
        return n;
    }

    void clear_strat_hist(int slot) noexcept {
        if (slot < 0 || slot >= kStratHistSlots) return;
        MonGuard g(strat_hist_lock_);
        strat_hist_[slot] = StratHist{};
    }

    // Runs on the trading thread once per 500 ms. It copies only published
    // rows; no locks are held while reading the registry or shared block.
    void sample_strategy_history(int64_t now_us) noexcept {
        if (now_us <= 0) return;
        if (last_strat_sample_us_ != 0 && now_us - last_strat_sample_us_ < kStratHistStepUs) return;
        last_strat_sample_us_ = now_us;
        StratView rows[kStratHistSlots];
        const uint8_t env = paper_ ? pitlane::kEnvTest : pitlane::kEnvLive;
        const int n = collect_strategy_rows(env, rows, kStratHistSlots);
        MonGuard g(strat_hist_lock_);
        for (int i = 0; i < n; ++i) {
            const pitlane::StratRow& r = rows[i].row;
            StratHist& h = strat_hist_[rows[i].hist_slot];
            if (std::strcmp(h.id, r.id) != 0 || h.origin != r.origin || h.started_us != r.started_us) {
                h = StratHist{};
                std::snprintf(h.id, sizeof h.id, "%s", r.id);
                h.env = r.env;
                h.origin = r.origin;
                h.seat = r.seat;
                h.started_us = r.started_us;
            }
            if (h.last_us != 0 && now_us - h.last_us < kStratHistStepUs) continue;
            h.last_us = now_us;
            StratPoint p{};
            p.ts_us = now_us;
            p.realized = r.realized;
            p.unrealized = r.unrealized;
            p.pnl = strat_sat_add(r.realized, r.unrealized);
            p.position = r.position;
            p.factor = r.factor;
            p.orders = r.orders;
            p.fill_qty = r.fill_qty;
            p.rejects = r.rejects;
            h.pts[h.head] = p;
            h.head = (h.head + 1) % kStratHistCap;
            if (h.n < kStratHistCap) ++h.n;
        }
        for (int i = 0; i < pitlane::StrategyRegistry::kMaxStrategies; ++i) {
            if (!strategies_.used(i) && strat_hist_[i].id[0]) strat_hist_[i] = StratHist{};
        }
    }

    void render_strategies(uint8_t env) noexcept {
        StratView rows[kStratHistSlots];
        const int n = collect_strategy_rows(env, rows, kStratHistSlots);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"strategies\":[");
        for (int i = 0; i < n; ++i) {
            const pitlane::StratRow& r = rows[i].row;
            if (i) o.add(",");
            o.add("{\"id\":\"%s\",\"origin\":\"%s\",\"seat\":%u,\"state\":%u,\"state_name\":\"%s\","
                  "\"kind\":%u,\"window\":%u,"
                  "\"sign\":%d,\"acct\":%u,\"instrument\":%u,\"instrument_b\":%u,\"ratio_ppm\":%lld,"
                  "\"threshold_ppm\":%lld,\"qty\":%lld,\"factor\":%lld,\"position\":%lld,"
                  "\"signals\":%lld,\"orders\":%lld,\"rejects\":%lld,\"fills\":%lld,\"fill_qty\":%lld,"
                  "\"turnover\":%lld,\"fees\":%lld,\"wins\":%lld,\"rounds\":%lld,"
                  "\"realized\":%lld,\"unrealized\":%lld,\"pnl\":%lld,\"shared\":%u,"
                  "\"last_sig_us\":%lld,\"started_us\":%lld,\"app\":\"%s\",\"note\":\"%s\"}",
                  r.id, pitlane::strat_origin_name(r.origin), static_cast<unsigned>(r.seat),
                  static_cast<unsigned>(r.state), pitlane::strat_state_name(r.state),
                  static_cast<unsigned>(r.kind), static_cast<unsigned>(r.window), static_cast<int>(r.sign),
                  static_cast<unsigned>(r.acct), static_cast<unsigned>(r.instrument),
                  static_cast<unsigned>(r.instrument_b), static_cast<long long>(r.ratio_ppm),
                  static_cast<long long>(r.threshold_ppm), static_cast<long long>(r.qty),
                  static_cast<long long>(r.factor), static_cast<long long>(r.position),
                  static_cast<long long>(r.signals), static_cast<long long>(r.orders),
                  static_cast<long long>(r.rejects), static_cast<long long>(r.fills),
                  static_cast<long long>(r.fill_qty), static_cast<long long>(r.turnover),
                  static_cast<long long>(r.fees), static_cast<long long>(r.wins),
                  static_cast<long long>(r.rounds), static_cast<long long>(r.realized),
                  static_cast<long long>(r.unrealized),
                  static_cast<long long>(strat_sat_add(r.realized, r.unrealized)),
                  static_cast<unsigned>(r.shared), static_cast<long long>(r.last_sig_us),
                  static_cast<long long>(r.started_us), r.app, r.note);
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // Returns the per-strategy PnL/position/factor history as compact point
    // arrays: [ts_us, pnl, realized, unrealized, position, factor, orders,
    // fill_qty, rejects]. History is session-local, written by the trading
    // thread at 2 Hz and copied here under the bounded spinlock.
    void render_strategy_series(uint8_t env, const char* id_filter, int limit) noexcept {
        if (limit <= 0) limit = 160;
        if (limit > kStratHistCap) limit = kStratHistCap;
        struct Copy {
            char id[24]{};
            uint8_t origin{0};
            uint8_t seat{0};
            int n{0};
            StratPoint pts[kStratHistCap]{};
        };
        std::vector<Copy> copied;
        copied.reserve(kStratHistSlots);
        {
            MonGuard g(strat_hist_lock_);
            for (int i = 0; i < kStratHistSlots; ++i) {
                const StratHist& h = strat_hist_[i];
                if (h.n <= 0 || h.env != env) continue;
                if (id_filter && id_filter[0] && std::strcmp(h.id, id_filter) != 0) continue;
                Copy c;
                std::snprintf(c.id, sizeof c.id, "%s", h.id);
                c.origin = h.origin;
                c.seat = h.seat;
                const int take = h.n < limit ? h.n : limit;
                int pos = h.head - h.n;
                if (pos < 0) pos += kStratHistCap;
                int skip = h.n - take;
                pos = (pos + skip) % kStratHistCap;
                for (int k = 0; k < take; ++k) {
                    c.pts[c.n++] = h.pts[pos];
                    pos = (pos + 1) % kStratHistCap;
                }
                copied.push_back(c);
            }
        }
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"series\":[");
        for (std::size_t i = 0; i < copied.size(); ++i) {
            const Copy& c = copied[i];
            if (i) o.add(",");
            o.add("{\"id\":\"%s\",\"origin\":\"%s\",\"seat\":%u,\"n\":%d,\"points\":[", c.id,
                  pitlane::strat_origin_name(c.origin), static_cast<unsigned>(c.seat), c.n);
            for (int k = 0; k < c.n; ++k) {
                const StratPoint& p = c.pts[k];
                if (k) o.add(",");
                o.add("[%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld]", static_cast<long long>(p.ts_us),
                      static_cast<long long>(p.pnl), static_cast<long long>(p.realized),
                      static_cast<long long>(p.unrealized), static_cast<long long>(p.position),
                      static_cast<long long>(p.factor), static_cast<long long>(p.orders),
                      static_cast<long long>(p.fill_qty), static_cast<long long>(p.rejects));
            }
            o.add("]}");
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // 配对价差的实时视图：只报当前环境的 kind=9 实例。
    void render_pair(uint8_t env) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"pairs\":[");
        bool first = true;
        int n = 0;
        for (int i = 0; i < pitlane::StrategyRegistry::kMaxStrategies; ++i) {
            pitlane::StratRow r{};
            if (!strategies_.read(i, r) || !r.id[0] || r.env != env) continue;
            if (r.kind != pitlane::kStratPairKind) continue;
            if (!first) o.add(",");
            first = false;
            ++n;
            o.add("{\"id\":\"%s\",\"state\":%u,\"state_name\":\"%s\",\"name_a\":%u,\"name_b\":%u,"
                  "\"ratio_ppm\":%lld,\"spread\":%lld,\"mean\":%lld,\"sd\":%lld,\"z_ppm\":%lld,"
                  "\"pos_a\":%lld,\"pos_b\":%lld,\"qty\":%lld,\"rounds\":%lld,\"wins\":%lld,"
                  "\"losses\":%lld,\"realized\":%lld,\"unrealized\":%lld,\"signals\":%lld,"
                  "\"orders\":%lld,\"rejects\":%lld,\"timeouts\":%lld,\"stop_hits\":%lld,\"ready\":%u}",
                  r.id, static_cast<unsigned>(r.state), pitlane::pair_state_name(r.state),
                  static_cast<unsigned>(r.instrument), static_cast<unsigned>(r.instrument_b),
                  static_cast<long long>(r.ratio_ppm), static_cast<long long>(r.spread),
                  static_cast<long long>(r.mean), static_cast<long long>(r.sd),
                  static_cast<long long>(r.factor), static_cast<long long>(r.position),
                  static_cast<long long>(r.position_b), static_cast<long long>(r.qty),
                  static_cast<long long>(r.rounds), static_cast<long long>(r.wins),
                  static_cast<long long>(r.losses), static_cast<long long>(r.realized),
                  static_cast<long long>(r.unrealized), static_cast<long long>(r.signals),
                  static_cast<long long>(r.orders), static_cast<long long>(r.rejects),
                  static_cast<long long>(r.timeouts), static_cast<long long>(r.stop_hits),
                  static_cast<unsigned>(r.pair_ready));
        }
        o.add("],\"n\":%d,\"packages\":[", n);
        pitlane::PairPackage pk[kPkgCap]{};
        const int pn = packages_.list(pk, kPkgCap);
        for (int i = 0; i < (pn > 0 ? pn : 0); ++i) {
            const pitlane::PairPackage& r = pk[i];
            if (i) o.add(",");
            o.add("{\"id\":%u,\"state\":%u,\"state_name\":\"%s\",\"name_a\":%u,\"name_b\":%u,"
                  "\"ratio_ppm\":%lld,\"qty_a\":%lld,\"qty_b\":%lld,\"filled_a\":%lld,\"filled_b\":%lld,"
                  "\"remain_a\":%lld,\"remain_b\":%lld,\"fx_ppm\":%lld,\"note\":\"%s\"}",
                  r.id, static_cast<unsigned>(r.state), pitlane::pair_package_state_name(r.state), r.name_a, r.name_b,
                  static_cast<long long>(r.ratio_ppm), static_cast<long long>(r.qty_a),
                  static_cast<long long>(r.qty_b), static_cast<long long>(r.filled_a),
                  static_cast<long long>(r.filled_b), static_cast<long long>(r.qty_a - r.filled_a),
                  static_cast<long long>(r.qty_b - r.filled_b), static_cast<long long>(r.fx_ppm), r.note);
        }
        o.add("],\"pkg_n\":%d}", pn > 0 ? pn : 0);
        json_len_ = o.n;
    }

    // POST /api/pair: create, update, cancel, close, or fill a manual package.
    // Edits the monitoring configuration. Each request carries one change, and the
    // file is rewritten and re-read so what the page shows is what a restart loads.
    // The reload action re-reads both files for an operator who edited them by hand.
    bool post_monitor_conf(const pitlane::OpsSession& sess, const pitlane::HttpReq& req,
                           pitlane::HttpResp& resp) noexcept {
        char action[24]{};
        if (!trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action)) {
            return bad(resp, "action");
        }
        int64_t rc = 0;
        {
            MonGuard g(mon_lock_);
            if (std::strcmp(action, "reload") == 0) {
                load_monitor_conf();
                load_apps_conf();
                rc = mon_conf_.site_count() + mon_conf_.group_count() + mon_conf_.limit_count() + apps_n_;
            } else if (std::strcmp(action, "site") == 0) {
                pitlane::SiteSpec s{};
                char id[pitlane::kSiteIdLen]{}, name[pitlane::kSiteNameLen]{}, machine[32]{};
                if (!trading_ops::key_str(req.body, req.body_len, "id", id, sizeof id) || !id[0])
                    return bad(resp, "id");
                (void)trading_ops::key_str(req.body, req.body_len, "name", name, sizeof name);
                (void)trading_ops::key_str(req.body, req.body_len, "machine", machine, sizeof machine);
                std::snprintf(s.id, sizeof s.id, "%s", id);
                std::snprintf(s.name, sizeof s.name, "%s", name[0] ? name : id);
                std::snprintf(s.machine, sizeof s.machine, "%s", machine);
                s.week_begin = 1;
                s.week_end = 7;
                int64_t v = 0;
                if (trading_ops::key_i64(req.body, req.body_len, "week_begin", v)) s.week_begin = static_cast<int>(v);
                if (trading_ops::key_i64(req.body, req.body_len, "week_end", v)) s.week_end = static_cast<int>(v);
                if (trading_ops::key_i64(req.body, req.body_len, "begin_min", v))
                    s.begin_min = static_cast<int>(v);
                if (trading_ops::key_i64(req.body, req.body_len, "end_min", v)) s.end_min = static_cast<int>(v);
                s.enabled = 1;
                if (trading_ops::key_i64(req.body, req.body_len, "enabled", v)) s.enabled = v != 0 ? 1 : 0;
                if (s.week_begin < 1 || s.week_begin > 7 || s.week_end < 1 || s.week_end > 7)
                    return fail(resp, "week must be 1..7");
                if (s.begin_min < 0 || s.begin_min >= 1440 || s.end_min < 0 || s.end_min >= 1440)
                    return fail(resp, "minute must be 0..1439");
                if (!mon_conf_.upsert_site(s)) return fail(resp, "site table full");
                rc = mon_conf_.save(mon_path_);
            } else if (std::strcmp(action, "site_remove") == 0) {
                char id[pitlane::kSiteIdLen]{};
                if (!trading_ops::key_str(req.body, req.body_len, "id", id, sizeof id)) return bad(resp, "id");
                if (!mon_conf_.remove_site(id)) return fail(resp, "site not found");
                rc = mon_conf_.save(mon_path_);
            } else if (std::strcmp(action, "group") == 0) {
                pitlane::GroupSpec gs{};
                char name[24]{}, accts[192]{};
                if (!trading_ops::key_str(req.body, req.body_len, "name", name, sizeof name) || !name[0])
                    return bad(resp, "name");
                std::snprintf(gs.name, sizeof gs.name, "%s", name);
                (void)trading_ops::key_str(req.body, req.body_len, "accounts", accts, sizeof accts);
                const char* c = accts;
                while (*c && gs.n < pitlane::kMaxGroupAccts) {
                    while (*c == ',' || *c == ' ' || *c == '+') ++c;
                    if (!*c) break;
                    char* end = nullptr;
                    const long v = std::strtol(c, &end, 10);
                    if (end == c) break;
                    if (v > 0) gs.acct[gs.n++] = static_cast<uint32_t>(v);
                    c = end;
                }
                int64_t v = 0;
                if (trading_ops::key_i64(req.body, req.body_len, "max_gross", v)) gs.max_gross = v;
                if (trading_ops::key_i64(req.body, req.body_len, "max_net", v)) gs.max_net = v;
                if (trading_ops::key_i64(req.body, req.body_len, "max_acct", v)) gs.max_acct = v;
                if (trading_ops::key_i64(req.body, req.body_len, "halt", v)) gs.halt = v != 0 ? 1 : 0;
                if (gs.n == 0) return fail(resp, "accounts required");
                if (!mon_conf_.upsert_group(gs)) return fail(resp, "group table full");
                rc = mon_conf_.save(mon_path_);
            } else if (std::strcmp(action, "group_remove") == 0) {
                char name[24]{};
                if (!trading_ops::key_str(req.body, req.body_len, "name", name, sizeof name)) return bad(resp, "name");
                if (!mon_conf_.remove_group(name)) return fail(resp, "group not found");
                rc = mon_conf_.save(mon_path_);
            } else if (std::strcmp(action, "limit") == 0) {
                char axis[pitlane::kAxisNameLen]{}, bucket[pitlane::kBucketLen]{}, name[pitlane::kIndicatorLen]{};
                if (!trading_ops::key_str(req.body, req.body_len, "axis", axis, sizeof axis) ||
                    !trading_ops::key_str(req.body, req.body_len, "name", name, sizeof name))
                    return bad(resp, "axis/name");
                if (!trading_ops::key_str(req.body, req.body_len, "bucket", bucket, sizeof bucket))
                    std::snprintf(bucket, sizeof bucket, "%s", "default");
                int64_t warn = 0, crit = 0;
                const bool has_warn = trading_ops::key_i64(req.body, req.body_len, "warn", warn);
                const bool has_crit = trading_ops::key_i64(req.body, req.body_len, "critical", crit);
                if (!has_warn && !has_crit) return bad(resp, "warn/critical");
                if (warn < 0 || crit < 0) return fail(resp, "bands must not be negative");
                if (!mon_conf_.set_limit(axis, bucket, name, has_warn ? warn : 0, has_crit ? crit : 0))
                    return fail(resp, "limit table full");
                rc = mon_conf_.save(mon_path_);
            } else if (std::strcmp(action, "limit_remove") == 0) {
                char axis[pitlane::kAxisNameLen]{}, bucket[pitlane::kBucketLen]{}, name[pitlane::kIndicatorLen]{};
                if (!trading_ops::key_str(req.body, req.body_len, "axis", axis, sizeof axis) ||
                    !trading_ops::key_str(req.body, req.body_len, "name", name, sizeof name))
                    return bad(resp, "axis/name");
                if (!trading_ops::key_str(req.body, req.body_len, "bucket", bucket, sizeof bucket))
                    std::snprintf(bucket, sizeof bucket, "%s", "default");
                if (!mon_conf_.remove_limit(axis, bucket, name)) return fail(resp, "limit not found");
                rc = mon_conf_.save(mon_path_);
            } else {
                return bad(resp, "action");
            }
        }
        if (rc < 0) return fail(resp, "cannot write monitor.conf");
        audit_op(sess, "monitor_conf", action);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"action\":\"%s\",\"bytes\":%lld,\"sites\":%d,\"groups\":%d,"
              "\"limits\":%d,\"apps\":%d}",
              action, static_cast<long long>(rc), mon_conf_.site_count(), mon_conf_.group_count(),
              mon_conf_.limit_count(), apps_n_);
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    // Starts, stops, or restarts every gateway process bound to one subsystem.
    //
    // A subsystem is several processes, so an operator pressing "restart" on a
    // site expects the whole set to cycle in start order rather than clicking each
    // gateway in turn. Only gateways this hub owns can be acted on; an app whose
    // name matches no gateway is reported as `unmanaged` rather than failing the
    // whole request, because a deployment may list a process another host runs.
    bool post_site_action(const pitlane::OpsSession& sess, const pitlane::HttpReq& req,
                          pitlane::HttpResp& resp) noexcept {
        char action[16]{}, id[pitlane::kSiteIdLen]{};
        if (!trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action)) return bad(resp, "action");
        if (!trading_ops::key_str(req.body, req.body_len, "id", id, sizeof id) || !id[0]) return bad(resp, "id");
        if (std::strcmp(action, "start") != 0 && std::strcmp(action, "stop") != 0 &&
            std::strcmp(action, "restart") != 0)
            return bad(resp, "action");
        if (mon_conf_.find_site(id) < 0) return fail(resp, "site not found");

        const uint8_t env = sess_env(sess);
        // Collect the apps this site owns, highest start order first for a stop and
        // lowest first for a start, the way a supervisor tears down and brings up a
        // dependency chain.
        const bool down = std::strcmp(action, "stop") == 0;
        pitlane::AppSpec rows[pitlane::kMaxApps]{};
        int n = 0;
        {
            MonGuard g(mon_lock_);
            for (int i = 0; i < apps_n_ && n < pitlane::kMaxApps; ++i) {
                if (std::strcmp(apps_[i].site, id) != 0) continue;
                if (!apps_[i].enabled) continue;
                rows[n++] = apps_[i];
            }
        }
        for (int i = 1; i < n; ++i) {
            pitlane::AppSpec key = rows[i];
            int j = i - 1;
            for (; j >= 0; --j) {
                const int cmp = down ? (key.order - rows[j].order) : (rows[j].order - key.order);
                if (cmp >= 0) break;
                rows[j + 1] = rows[j];
            }
            rows[j + 1] = key;
        }

        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"action\":\"%s\",\"site\":\"%s\",\"apps\":[", action, id);
        int ok = 0;
        int unmanaged = 0;
        int failed = 0;
        bool first = true;
        for (int i = 0; i < n; ++i) {
            const pitlane::AppSpec& a = rows[i];
            const int gi = gw_.index_of(a.name);
            const char* st = "ok";
            if (gi < 0) {
                st = "unmanaged";
                ++unmanaged;
            } else if (gw_.spec(gi).env_bit != env) {
                st = "other-mode";
                ++unmanaged;
            } else {
                pitlane::OpsCommand c{};
                if (std::strcmp(action, "start") == 0)
                    c.kind = static_cast<uint8_t>(pitlane::OpsKind::GatewayStart);
                else if (std::strcmp(action, "stop") == 0)
                    c.kind = static_cast<uint8_t>(pitlane::OpsKind::GatewayStop);
                else
                    c.kind = static_cast<uint8_t>(pitlane::OpsKind::GatewayRestart);
                std::snprintf(c.target, sizeof c.target, "%s", a.name);
                c.env = env;
                pitlane::OpsResult r{};
                bool pending = false;
                if (!send(c, r, pending, &sess) || r.code != 0) {
                    st = pending ? "pending" : "failed";
                    ++failed;
                } else {
                    ++ok;
                }
            }
            if (!first) o.add(",");
            first = false;
            o.add("{\"name\":\"%s\",\"role\":\"%s\",\"status\":\"%s\"}", a.name, a.role, st);
        }
        o.add("],\"ok\":%d,\"failed\":%d,\"unmanaged\":%d}", ok, failed, unmanaged);
        audit_op(sess, "site", action);
        resp.json(failed && !ok ? 409 : 200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    // Edits the expected process inventory. The console adds, changes or removes one
    // row at a time; the file is rewritten and re-read so the health join uses the
    // new set immediately.
        // Re-read file-order.conf (watch dir, enable flag, …) without restarting the
    // console. Manual paste/import stays on the client; the drop folder is what
    // this endpoint steers.
    bool post_file_order(const pitlane::OpsSession& /*sess*/, const pitlane::HttpReq& req,
                         pitlane::HttpResp& resp) noexcept {
        char action[24]{};
        (void)trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action);
        if (action[0] && std::strcmp(action, "reload") != 0) return bad(resp, "action");
        load_file_order_conf();
        render_file_order();
        resp.json(200, json_, static_cast<uint32_t>(json_len_));
        return true;
    }

    // ---- per-process effective configuration ---------------------------------

    // The files a process actually reads: its system conf, plus the adapter conf
    // for a market-data or trading role. Resolving it from the row the supervisor
    // published is what makes the console show the live path rather than a guess.
    struct ProcConf {
        char name[32]{};
        char role[16]{};
        char main[512]{};
        char extra[512]{};
        uint32_t pid{0};
        uint32_t node{0};
        uint8_t state{0};
        bool managed{false};
        bool gateway{false};
        bool builtin{false};
    };

    static void resolve_conf_path(const char* base, const char* rel, char* out, int cap) noexcept {
        if (!out || cap <= 0) return;
        out[0] = 0;
        if (!rel || !rel[0]) return;
        if (rel[0] == '/' || !base || !base[0]) {
            std::snprintf(out, static_cast<std::size_t>(cap), "%s", rel);
            return;
        }
        std::snprintf(out, static_cast<std::size_t>(cap), "%s/%s", base, rel);
    }

    bool resolve_proc_conf(const char* name, ProcConf& pc) noexcept {
        pc = ProcConf{};
        std::snprintf(pc.name, sizeof pc.name, "%s", name ? name : "");
        const uint32_t local_node = cluster_share_ ? cluster_share_->cluster_node.load(std::memory_order_relaxed) : 0;
        auto derive_extra = [&](ProcConf& q) {
            if (q.node != local_node || !q.main[0]) return;
            if (std::strcmp(q.role, "md") != 0 && std::strcmp(q.role, "td") != 0 &&
                std::strcmp(q.role, "collector") != 0)
                return;
            // A per-gateway `conf=` in gateways.conf wins over the system
            // adapter; a deployment can mix XTP and CTP processes while the
            // system conf names only one default adapter.
            for (int i = 0; i < gw_.count(); ++i) {
                const pitlane::GwSpec& gs = gw_.spec(i);
                if (std::strcmp(gs.id, q.name) == 0 && gs.conf[0]) {
                    std::snprintf(q.extra, sizeof q.extra, "%s", gs.conf);
                    return;
                }
            }
            char adapter[32]{};
            char ac[512]{};
            pitlane::trading::adapter_read_conf(q.main, adapter, sizeof adapter, ac, sizeof ac);
            if (!ac[0]) pitlane::trading::adapter_conf_default(q.main, adapter, ac, sizeof ac);
            if (ac[0] && !pitlane::trading::adapter_virtual(adapter))
                std::snprintf(q.extra, sizeof q.extra, "%s", ac);
        };
        RoleLive roles[16]{};
        const int rn = collect_role_live(roles, 16);
        if (const RoleLive* rl = role_live_of(roles, rn, name)) {
            std::snprintf(pc.role, sizeof pc.role, "%s", rl->role);
            pc.pid = rl->pid;
            pc.node = rl->node;
            pc.state = rl->state;
            pc.managed = true;
            if (std::strcmp(rl->role, "app-host") == 0) {
                // A remote host must resolve its own apps.conf; the console's
                // path may name a different deployment.
                if (pc.node == local_node)
                    std::snprintf(pc.main, sizeof pc.main, "%s", apps_path_);
                else
                    trading_ops::conf_sibling(rl->conf, "apps.conf", pc.main, sizeof pc.main);
            } else if (std::strcmp(rl->role, "collector-host") == 0) {
                if (pc.node == local_node)
                    trading_ops::conf_sibling(conf_path_, "gateways.conf", pc.main, sizeof pc.main);
                else
                    trading_ops::conf_sibling(rl->conf, "gateways.conf", pc.main, sizeof pc.main);
            } else {
                std::snprintf(pc.main, sizeof pc.main, "%s", rl->conf[0] ? rl->conf : conf_path_);
            }
            derive_extra(pc);
            return pc.main[0] != 0;
        }

        // A standalone role process publishes its own gateway row. Its `conf`
        // field is the absolute system conf it was launched with, which is what
        // the owning daemon must write when the console edits it from here.
        {
            trading_mp::GwShare rows[trading_mp::kGwCap];
            for (int pass = 0; pass < 2; ++pass) {
                const int got = pass == 0 ? cluster_share_ ? cluster_share_->local_gw.snapshot(rows, trading_mp::kGwCap) : 0
                                          : cluster_share_ ? cluster_share_->remote_gw.snapshot(rows, trading_mp::kGwCap) : 0;
                for (int k = 0; k < got; ++k) {
                    if (std::strcmp(rows[k].id, name) != 0) continue;
                    if (rows[k].kind != static_cast<uint8_t>(pitlane::kGwMd) &&
                        rows[k].kind != static_cast<uint8_t>(pitlane::kGwTd) &&
                        rows[k].kind != static_cast<uint8_t>(pitlane::kGwCollector))
                        continue;
                    if (!rows[k].conf[0]) {
                        // A remote row without a published path is still remote:
                        // never fall back to a same-named local app config.
                        if (rows[k].node != local_node) {
                            std::snprintf(pc.role, sizeof pc.role, "%s", "gateway");
                            pc.node = rows[k].node;
                            pc.state = rows[k].state;
                            pc.managed = true;
                            return false;
                        }
                        continue;
                    }
                    if (rows[k].kind == static_cast<uint8_t>(pitlane::kGwMd))
                        std::snprintf(pc.role, sizeof pc.role, "%s", "md");
                    else if (rows[k].kind == static_cast<uint8_t>(pitlane::kGwTd))
                        std::snprintf(pc.role, sizeof pc.role, "%s", "td");
                    else
                        std::snprintf(pc.role, sizeof pc.role, "%s", "collector");
                    std::snprintf(pc.main, sizeof pc.main, "%s", rows[k].conf);
                    if (rows[k].kind == static_cast<uint8_t>(pitlane::kGwMd) ||
                        rows[k].kind == static_cast<uint8_t>(pitlane::kGwTd))
                        pc.pid = static_cast<uint32_t>(rows[k].bytes);
                    pc.node = rows[k].node;
                    pc.state = rows[k].state;
                    pc.managed = true;
                    pc.gateway = true;
                    derive_extra(pc);
                    return true;
                }
            }
        }
        // Single-process deployments have no shared gateway row for their
        // configured gateways, so resolve them straight from the local registry.
        for (int i = 0; i < gw_.count(); ++i) {
            const pitlane::GwSpec& gs = gw_.spec(i);
            if (std::strcmp(gs.id, name) != 0) continue;
            std::snprintf(pc.role, sizeof pc.role, "%s", pitlane::gw_kind_name(gs.kind));
            std::snprintf(pc.main, sizeof pc.main, "%s", sys_conf_path_[0] ? sys_conf_path_ : conf_path_);
            pc.node = local_node;
            pc.state = effective_state(i);
            pc.pid = static_cast<uint32_t>(::getpid());
            pc.managed = true;
            pc.gateway = true;
            derive_extra(pc);
            return pc.main[0] != 0;
        }
        if (std::strcmp(name, "console") == 0) {
            std::snprintf(pc.role, sizeof pc.role, "%s", "console");
            pc.main[0] = 0;
            if (sys_conf_path_[0]) std::snprintf(pc.main, sizeof pc.main, "%s", sys_conf_path_);
            else if (conf_path_[0]) std::snprintf(pc.main, sizeof pc.main, "%s", conf_path_);
            pc.pid = static_cast<uint32_t>(::getpid());
            pc.node = local_node;
            pc.state = pitlane::kGwRunning;
            pc.managed = false;
            pc.builtin = true;
            return pc.main[0] != 0;
        }
        pitlane::AppLive live[32]{};
        collect_app_live(live, 32);
        AppHostLive host[32]{};
        const int hn = collect_app_host(host, 32);
        MonGuard g(mon_lock_);
        for (int i = 0; i < apps_n_; ++i) {
            if (std::strcmp(apps_[i].name, name) != 0) continue;
            const pitlane::AppSpec& a = apps_[i];
            std::snprintf(pc.role, sizeof pc.role, "%s", a.role);
            // A single-process host runs the engine inside the console process;
            // its effective config is the system conf and it cannot restart alone.
            if (!cluster_share_ && a.exec[0] == 0 && std::strcmp(a.role, "engine") == 0) {
                if (sys_conf_path_[0]) std::snprintf(pc.main, sizeof pc.main, "%s", sys_conf_path_);
                else if (conf_path_[0]) std::snprintf(pc.main, sizeof pc.main, "%s", conf_path_);
                pc.node = local_node;
                pc.pid = static_cast<uint32_t>(::getpid());
                pc.state = pitlane::kGwRunning;
                pc.managed = false;
                pc.builtin = true;
                return pc.main[0] != 0;
            }
            char joined[512]{};
            resolve_conf_path(a.path, a.config, joined, sizeof joined);
            std::snprintf(pc.main, sizeof pc.main, "%s", joined);
            pc.node = local_node;
            pc.managed = a.exec[0] != 0;
            if (const AppHostLive* hl = app_host_of(host, hn, a.name)) {
                if (hl->pid > 0) pc.pid = hl->pid;
                if (hl->state == pitlane::kGwFailed) pc.state = pitlane::kGwFailed;
                else if (hl->state == pitlane::kGwRunning || hl->state == pitlane::kGwStarting)
                    pc.state = pitlane::kGwRunning;
                else pc.state = pitlane::kGwStopped;
            }
            // Single-process rows are not in the supervisor role table; join
            // the live registry so a running console/engine/gateway does not
            // read as stopped in the process-config editor.
            for (int k = 0; k < 32; ++k) {
                if (std::strcmp(live[k].name, name) != 0) continue;
                if (live[k].failed) pc.state = pitlane::kGwFailed;
                else if (live[k].running) pc.state = pitlane::kGwRunning;
                break;
            }
            return pc.main[0] != 0;
        }
        return false;
    }

    static int read_conf_text(const char* path, char* out, int cap, bool& truncated) noexcept {
        truncated = false;
        out[0] = 0;
        if (!path || !path[0] || cap <= 1) return -1;
        std::FILE* f = std::fopen(path, "rb");
        if (!f) return -1;
        const std::size_t n = std::fread(out, 1, static_cast<std::size_t>(cap - 1), f);
        out[n] = 0;
        truncated = std::fgetc(f) != EOF;
        std::fclose(f);
        return static_cast<int>(n);
    }

    static bool write_conf_text(const char* path, const char* text, int len) noexcept {
        if (!path || !path[0] || len < 0) return false;
        char tmp[560];
        std::snprintf(tmp, sizeof tmp, "%s.tmp", path);
        std::FILE* f = std::fopen(tmp, "wb");
        if (!f) return false;
        bool ok = len == 0 || std::fwrite(text, 1, static_cast<std::size_t>(len), f) ==
                                   static_cast<std::size_t>(len);
        if (std::fclose(f) != 0) ok = false;
        if (ok && std::rename(tmp, path) == 0) return true;
        std::remove(tmp);
        return false;
    }

    // `\n`, `\"` and friends arrive escaped inside the JSON body; writing them
    // through would corrupt the file, so the string is decoded before saving.
    static void json_unescape_str(const char* p, int len, char* out, int cap) noexcept {
        int i = 0;
        for (int k = 0; k < len && i + 1 < cap; ++k) {
            char c = p[k];
            if (c != '\\' || k + 1 >= len) {
                out[i++] = c;
                continue;
            }
            const char e = p[++k];
            if (e == 'n') out[i++] = '\n';
            else if (e == 't') out[i++] = '\t';
            else if (e == 'r') out[i++] = '\r';
            else if (e == 'b') out[i++] = '\b';
            else if (e == 'f') out[i++] = '\f';
            else if (e == 'u' && k + 4 < len) {
                const auto hex = [](char h) -> int {
                    if (h >= '0' && h <= '9') return h - '0';
                    if (h >= 'a' && h <= 'f') return h - 'a' + 10;
                    if (h >= 'A' && h <= 'F') return h - 'A' + 10;
                    return -1;
                };
                const int h0 = hex(p[k + 1]), h1 = hex(p[k + 2]), h2 = hex(p[k + 3]), h3 = hex(p[k + 4]);
                if (h0 >= 0 && h1 >= 0 && h2 >= 0 && h3 >= 0) {
                    unsigned cp = static_cast<unsigned>((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                    if (cp < 0x80) {
                        out[i++] = static_cast<char>(cp);
                    } else if (cp < 0x800 && i + 2 < cap) {
                        out[i++] = static_cast<char>(0xc0 | (cp >> 6));
                        out[i++] = static_cast<char>(0x80 | (cp & 0x3f));
                    } else if (i + 3 < cap) {
                        out[i++] = static_cast<char>(0xe0 | (cp >> 12));
                        out[i++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
                        out[i++] = static_cast<char>(0x80 | (cp & 0x3f));
                    }
                    k += 4;
                }
            } else {
                out[i++] = e;
            }
        }
        out[i] = 0;
    }

    // Locates a JSON string value without copying it, so escaped quotes inside
    // the value do not end the field early.
    static bool json_str_span(const char* s, uint32_t n, const char* key, const char*& begin, int& len) noexcept {
        const char* p = trading_ops::json_field(s, n, key);
        if (!p) return false;
        const char* end = s + n;
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
        if (p >= end || *p != '"') return false;
        ++p;
        begin = p;
        while (p < end && *p != '"') {
            if (*p == '\\' && p + 1 < end) p += 2;
            else ++p;
        }
        if (p >= end) return false;
        len = static_cast<int>(p - begin);
        return true;
    }

    // One remote configuration round trip. The local daemon forwards the
    // request to the owning node and writes the reply beside it, so the console
    // never opens a path that belongs to another host.
    bool conf_rpc_call(uint32_t node, uint8_t op, uint8_t key, const char* id, const char* path,
                       const char* text, int text_len, char* out_path, int opath_cap, char* out_text,
                       int out_cap, int& out_len, char* out_msg, int msg_cap) noexcept {
        out_len = 0;
        if (out_path && opath_cap > 0) out_path[0] = 0;
        if (out_text && out_cap > 0) out_text[0] = 0;
        if (out_msg && msg_cap > 0) out_msg[0] = 0;
        if (!work_dir_[0]) {
            std::snprintf(out_msg, static_cast<std::size_t>(msg_cap), "console has no work directory");
            return false;
        }
        char dir[600];
        trading_conf::rpc_dir(work_dir_, dir, sizeof dir);
        trading_conf::rpc_mkdir(dir);

        trading_conf::Req rq{};
        std::memcpy(rq.magic, trading_conf::kReqMagic, sizeof rq.magic);
        rq.op = op;
        rq.key = key;
        rq.seq = static_cast<uint32_t>(trading_mp::mp_wall_us() / 1000) + conf_seq_.fetch_add(1);
        rq.node = node;
        std::snprintf(rq.id, sizeof rq.id, "%s", id ? id : "");
        std::snprintf(rq.path, sizeof rq.path, "%s", path ? path : "");
        // Reject rather than silently truncate: a shortened file saved back
        // would drop the tail of the real configuration.
        if (text_len > trading_conf::kTextCap) {
            std::snprintf(out_msg, static_cast<std::size_t>(msg_cap), "config too large");
            return false;
        }
        const int copy = text_len < trading_conf::kTextCap ? text_len : trading_conf::kTextCap;
        if (text && copy > 0) std::memcpy(rq.text, text, static_cast<std::size_t>(copy));
        rq.len = static_cast<uint32_t>(copy > 0 ? copy : 0);
        char qp[600];
        trading_conf::req_path(dir, rq.seq, qp, sizeof qp);
        char rp[600];
        trading_conf::rsp_path(dir, rq.seq, rp, sizeof rp);
        // A response left by an earlier run with the same wall-clock sequence
        // must not be mistaken for this request's reply.
        ::unlink(rp);
        if (!trading_conf::write_req(dir, rq)) {
            std::snprintf(out_msg, static_cast<std::size_t>(msg_cap), "cannot write config request");
            return false;
        }

        // The daemon retransmits for up to 8 s. Waiting at least that long
        // keeps a lost-then-recovered request from being applied after the
        // console has already reported failure.
        const int64_t deadline = trading_mp::mp_wall_us() + 8500000;
        while (trading_mp::mp_wall_us() < deadline) {
            trading_conf::Rsp rs{};
            const int n = trading_conf::read_file(rp, reinterpret_cast<char*>(&rs), static_cast<int>(sizeof rs));
            if (n == static_cast<int>(sizeof rs) &&
                std::memcmp(rs.magic, trading_conf::kRspMagic, sizeof rs.magic) == 0 && rs.seq == rq.seq) {
                ::unlink(rp);
                ::unlink(qp);
                if (out_path && opath_cap > 0) std::snprintf(out_path, static_cast<std::size_t>(opath_cap), "%s", rs.path);
                if (out_text && out_cap > 0) {
                    const int take = static_cast<int>(rs.len) < out_cap ? static_cast<int>(rs.len) : out_cap - 1;
                    if (take > 0) std::memcpy(out_text, rs.text, static_cast<std::size_t>(take));
                    out_text[take > 0 ? take : 0] = 0;
                    out_len = take;
                }
                if (out_msg && msg_cap > 0) std::snprintf(out_msg, static_cast<std::size_t>(msg_cap), "%s", rs.msg);
                return rs.status == 0;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        ::unlink(qp);
        if (out_msg && msg_cap > 0) std::snprintf(out_msg, static_cast<std::size_t>(msg_cap), "remote host did not answer");
        return false;
    }

    // ---- cluster host configuration helpers --------------------------------
    //
    // In cluster mode the console runs on the engine node but a host's config
    // files live on that host. Local files are read/written directly; a remote
    // host receives the request through the consensus daemon's @host config
    // RPC, which resolves each key to a fixed path on its own filesystem.

    bool cluster_active() const noexcept { return cluster_conf_[0] != 0 && cluster_nodes_ >= 1; }
    uint32_t local_cluster_node() const noexcept { return cluster_node_; }

    bool host_conf_local_path(uint8_t key, char* out, int cap) const noexcept {
        if (!out || cap <= 0) return false;
        out[0] = 0;
        switch (key) {
            case trading_conf::kHostSys:
                std::snprintf(out, static_cast<std::size_t>(cap), "%s", sys_conf_path_);
                break;
            case trading_conf::kHostGateways:
                std::snprintf(out, static_cast<std::size_t>(cap), "%s", gw_path_);
                break;
            case trading_conf::kHostAccounts:
                std::snprintf(out, static_cast<std::size_t>(cap), "%s", acc_path_);
                break;
            case trading_conf::kHostInstruments:
                std::snprintf(out, static_cast<std::size_t>(cap), "%s", instr_path_);
                break;
            case trading_conf::kHostApps:
                std::snprintf(out, static_cast<std::size_t>(cap), "%s", apps_path_);
                break;
            case trading_conf::kHostRoles:
                if (work_dir_[0])
                    std::snprintf(out, static_cast<std::size_t>(cap), "%s/cluster_roles.conf", work_dir_);
                break;
            default:
                break;
        }
        return out[0] != 0;
    }

    bool host_conf_fetch(uint32_t node, uint8_t key, std::string& text, char* path_out, int path_cap, char* msg,
                         int msg_cap) noexcept {
        text.clear();
        if (path_out && path_cap > 0) path_out[0] = 0;
        if (msg && msg_cap > 0) msg[0] = 0;
        if (!cluster_active() || node == local_cluster_node()) {
            char path[512]{};
            if (!host_conf_local_path(key, path, sizeof path)) {
                if (msg) std::snprintf(msg, static_cast<std::size_t>(msg_cap), "host config path unavailable");
                return false;
            }
            char buf[trading_conf::kTextCap + 1]{};
            bool truncated = false;
            const int n = read_conf_text(path, buf, sizeof buf, truncated);
            if (truncated) {
                if (msg) std::snprintf(msg, static_cast<std::size_t>(msg_cap), "config too large");
                return false;
            }
            if (n < 0) {
                // A fresh host may not have apps.conf / cluster_roles.conf yet;
                // treat a missing optional file as empty rather than failing.
                if (key == trading_conf::kHostApps || key == trading_conf::kHostRoles) {
                    if (path_out && path_cap > 0)
                        std::snprintf(path_out, static_cast<std::size_t>(path_cap), "%s", path);
                    return true;
                }
                if (msg)
                    std::snprintf(msg, static_cast<std::size_t>(msg_cap), "cannot read %s", path);
                return false;
            }
            text.assign(buf, static_cast<std::size_t>(n));
            if (path_out && path_cap > 0) std::snprintf(path_out, static_cast<std::size_t>(path_cap), "%s", path);
            return true;
        }
        char buf[trading_conf::kTextCap + 1]{};
        int got = 0;
        char path[512]{};
        if (!conf_rpc_call(node, trading_conf::kFetch, key, "@host", "", nullptr, 0, path, sizeof path, buf,
                           sizeof buf, got, msg, msg_cap))
            return false;
        text.assign(buf, static_cast<std::size_t>(got > 0 ? got : 0));
        if (path_out && path_cap > 0) std::snprintf(path_out, static_cast<std::size_t>(path_cap), "%s", path);
        return true;
    }

    bool host_conf_save(uint32_t node, uint8_t key, const std::string& text, char* msg, int msg_cap) noexcept {
        if (msg && msg_cap > 0) msg[0] = 0;
        if (static_cast<int>(text.size()) > trading_conf::kTextCap) {
            if (msg) std::snprintf(msg, static_cast<std::size_t>(msg_cap), "config too large");
            return false;
        }
        if (!cluster_active() || node == local_cluster_node()) {
            char path[512]{};
            if (!host_conf_local_path(key, path, sizeof path)) {
                if (msg) std::snprintf(msg, static_cast<std::size_t>(msg_cap), "host config path unavailable");
                return false;
            }
            if (!write_conf_text(path, text.data(), static_cast<int>(text.size()))) {
                if (msg) std::snprintf(msg, static_cast<std::size_t>(msg_cap), "cannot write %s", path);
                return false;
            }
            return true;
        }
        int ignored = 0;
        return conf_rpc_call(node, trading_conf::kSave, key, "@host", "", text.data(),
                             static_cast<int>(text.size()), nullptr, 0, nullptr, 0, ignored, msg, msg_cap);
    }

    bool gateway_live_node(const char* id, uint32_t& node) const noexcept {
        if (!cluster_share_ || !id || !id[0]) return false;
        trading_mp::GwShare rows[trading_mp::kGwCap];
        for (int pass = 0; pass < 2; ++pass) {
            const int got = pass == 0 ? cluster_share_->local_gw.snapshot(rows, trading_mp::kGwCap)
                                      : cluster_share_->remote_gw.snapshot(rows, trading_mp::kGwCap);
            for (int k = 0; k < got; ++k) {
                if (std::strcmp(rows[k].id, id) == 0) {
                    node = rows[k].node;
                    return true;
                }
            }
        }
        return false;
    }

    uint32_t gateway_default_node(uint8_t kind, uint32_t local_node) const noexcept {
        if (!cluster_share_) return local_node;
        trading_mp::GwShare rows[trading_mp::kGwCap];
        for (int pass = 0; pass < 2; ++pass) {
            const int got = pass == 0 ? cluster_share_->local_gw.snapshot(rows, trading_mp::kGwCap)
                                      : cluster_share_->remote_gw.snapshot(rows, trading_mp::kGwCap);
            for (int k = 0; k < got; ++k) {
                if (rows[k].kind != kind) continue;
                if (rows[k].node >= cluster_nodes_) continue;
                return rows[k].node;
            }
        }
        return local_node;
    }

    bool role_manifest_save(uint32_t node, std::string text, char* msg, int msg_cap) noexcept {
        return host_conf_save(node, trading_conf::kHostRoles, text, msg, msg_cap);
    }

    bool post_gateway_cfg_cluster(const pitlane::OpsSession& sess, const pitlane::HttpReq& req,
                                  pitlane::HttpResp& resp, const char* action) noexcept {
        pitlane::GatewayRegistry cur;
        if (!cur.load(gw_path_)) return fail(resp, "cannot read gateways.conf");
        pitlane::AccountRegistry ar;
        (void)ar.load(acc_path_);
        const uint32_t ln = local_cluster_node();
        const uint32_t nodes = cluster_nodes_;

        auto key_s = [&](const char* k, char* dst, int cap) {
            return trading_ops::key_str(req.body, req.body_len, k, dst, cap);
        };
        auto key_i = [&](const char* k, int64_t& v) {
            return trading_ops::key_i64(req.body, req.body_len, k, v);
        };
        auto parse_action_fields = [&](pitlane::GwSpec& sp, const pitlane::GwSpec* base,
                                       bool need_all) -> const char* {
            char id[24]{}, kind[16]{}, adapter[16]{}, acct[24]{}, envtok[8]{}, conf[256]{};
            if (base) sp = *base;
            else sp = pitlane::GwSpec{};
            const bool has_id = key_s("id", id, sizeof id) && id[0];
            if (need_all && !has_id) return "id";
            if (has_id) {
                if (!valid_gateway_token(id) || std::strlen(id) >= sizeof sp.id) return "id";
                std::snprintf(sp.id, sizeof sp.id, "%s", id);
            }
            if (!sp.id[0]) return "id";
            if (key_s("kind", kind, sizeof kind) && kind[0]) {
                if (!parse_gateway_kind(kind, sp.kind)) return "kind";
            } else if (need_all && !base) {
                return "kind";
            }
            if (key_s("adapter", adapter, sizeof adapter) && adapter[0]) {
                if (!valid_gateway_token(adapter) || !pitlane::trading::adapter_supported(adapter)) return "adapter";
                std::snprintf(sp.adapter, sizeof sp.adapter, "%s", adapter);
            } else if (need_all && !base) return "adapter";
            if (!sp.adapter[0] || !pitlane::trading::adapter_supported(sp.adapter)) return "adapter";
            if (key_s("acct", acct, sizeof acct) && acct[0]) {
                if (!valid_gateway_token(acct)) return "acct";
                std::snprintf(sp.acct, sizeof sp.acct, "%s", acct);
            } else if (need_all && !base) return "acct";
            if (!sp.acct[0] || ar.resolve(sp.acct) == 0) return "unknown account";
            int64_t auto_v = sp.auto_start ? 1 : 0;
            if (key_i("auto", auto_v)) sp.auto_start = auto_v != 0;
            const char* sess_env_name = pitlane::acc_env_name(sess_env(sess));
            if (key_s("env", envtok, sizeof envtok) && envtok[0]) {
                uint8_t e = pitlane::kEnvTest;
                if (!pitlane::acc_env_from_name(envtok, e)) return "env";
                sp.env_bit = e;
                std::snprintf(sp.env, sizeof sp.env, "%s", pitlane::acc_env_name(e));
            } else if (need_all && !base) {
                std::snprintf(sp.env, sizeof sp.env, "%s", sess_env_name);
            }
            if (key_s("conf", conf, sizeof conf)) {
                if (conf[0] && (!valid_gateway_token(conf) || conf[0] == '/')) return "conf";
                std::snprintf(sp.conf, sizeof sp.conf, "%s", conf);
            }
            if (sp.kind == pitlane::kGwCollector && sp.adapter[0] &&
                !pitlane::trading::adapter_registered(sp.adapter))
                return "adapter";
            return nullptr;
        };
        auto node_from_req = [&](const char* key, bool& has, uint32_t& out) -> bool {
            int64_t v = 0;
            if (!key_i(key, v)) return true;
            if (v < 0 || v >= static_cast<int64_t>(nodes)) return false;
            has = true;
            out = static_cast<uint32_t>(v);
            return true;
        };

        audit_op(sess, "gateway", action);
        if (std::strcmp(action, "reload") == 0) {
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"watched\",\"gateways\":%d}", cur.count());
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }

        if (std::strcmp(action, "remove") == 0) {
            char id[24]{};
            if (!key_s("id", id, sizeof id) || !id[0]) return bad(resp, "id");
            const int gi = cur.index_of(id);
            if (gi < 0) return fail(resp, "id not found");
            if (gi != cur.count() - 1) return fail(resp, "only the trailing gateway row can be removed");
            bool has_node = false;
            uint32_t owner = ln;
            if (!node_from_req("node", has_node, owner)) return fail(resp, "node out of range");
            if (!has_node && !gateway_live_node(id, owner)) owner = ln;
            uint32_t targets[2] = {ln, owner};
            for (int ti = 0; ti < 2; ++ti) {
                const uint32_t node = targets[ti];
                if (ti == 1 && targets[1] == targets[0]) continue;
                std::string gw_text;
                char path[512]{}, msg[trading_conf::kMsgCap]{};
                if (!host_conf_fetch(node, trading_conf::kHostGateways, gw_text, path, sizeof path, msg, sizeof msg))
                    return fail(resp, msg[0] ? msg : "cannot fetch gateways.conf");
                // A multi-node simulation can share one config file; removing an
                // already-removed row on the second pass is idempotent.
                (void)trading_mp::gateway_conf_remove_text(gw_text, id);
                if (!host_conf_save(node, trading_conf::kHostGateways, gw_text, msg, sizeof msg))
                    return fail(resp, msg[0] ? msg : "cannot write gateways.conf");
            }
            std::string roles_text;
            char path[512]{}, msg[trading_conf::kMsgCap]{};
            if (!host_conf_fetch(owner, trading_conf::kHostRoles, roles_text, path, sizeof path, msg, sizeof msg))
                return fail(resp, msg[0] ? msg : "cannot read cluster_roles.conf");
            bool removed = false;
            if (trading_cluster::roles_conf_remove_text(roles_text, id, &removed) && removed) {
                if (!role_manifest_save(owner, roles_text, msg, sizeof msg))
                    return fail(resp, msg[0] ? msg : "cannot write cluster_roles.conf");
            }
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"queued\",\"gateways\":%d,\"node\":%u}", cur.count() - 1,
                  static_cast<unsigned>(owner));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }

        if (std::strcmp(action, "add") == 0) {
            pitlane::GwSpec sp{};
            const char* err = parse_action_fields(sp, nullptr, true);
            if (err) return fail(resp, err);
            if (cur.index_of(sp.id) >= 0) return fail(resp, "id already exists");
            if (cur.count() >= pitlane::GatewayRegistry::kMaxGateways) return fail(resp, "gateway table full");
            bool has_node = false;
            uint32_t target = gateway_default_node(sp.kind, ln);
            if (!node_from_req("node", has_node, target)) return fail(resp, "node out of range");
            uint32_t targets[2] = {ln, target};
            for (int ti = 0; ti < 2; ++ti) {
                const uint32_t node = targets[ti];
                if (ti == 1 && targets[1] == targets[0]) continue;
                std::string text;
                char path[512]{}, msg[trading_conf::kMsgCap]{};
                if (!host_conf_fetch(node, trading_conf::kHostGateways, text, path, sizeof path, msg, sizeof msg))
                    return fail(resp, msg[0] ? msg : "cannot fetch gateways.conf");
                if (!trading_mp::gateway_conf_upsert_text(text, sp, true)) return fail(resp, "cannot write gateways.conf");
                if (!host_conf_save(node, trading_conf::kHostGateways, text, msg, sizeof msg))
                    return fail(resp, msg[0] ? msg : "cannot write gateways.conf");
            }
            if (sp.kind == pitlane::kGwMd || sp.kind == pitlane::kGwTd || sp.kind == pitlane::kGwCollector) {
                std::string roles_text;
                char msg[trading_conf::kMsgCap]{};
                if (!host_conf_fetch(target, trading_conf::kHostRoles, roles_text, nullptr, 0, msg, sizeof msg))
                    return fail(resp, msg[0] ? msg : "cannot read cluster_roles.conf");
                trading_cluster::RoleSpec rs{};
                std::snprintf(rs.role, sizeof rs.role, "%s", pitlane::gw_kind_name(sp.kind));
                std::snprintf(rs.gw, sizeof rs.gw, "%s", sp.id);
                rs.auto_start = sp.auto_start;
                bool replaced = false;
                if (!trading_cluster::roles_conf_upsert_text(roles_text, rs, true, &replaced))
                    return fail(resp, "role table full");
                if (!role_manifest_save(target, roles_text, msg, sizeof msg))
                    return fail(resp, msg[0] ? msg : "cannot write cluster_roles.conf");
            }
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"queued\",\"gateways\":%d,\"node\":%u}", cur.count() + 1,
                  static_cast<unsigned>(target));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }

        if (std::strcmp(action, "add_pair") == 0) {
            char md_id[24]{}, td_id[24]{};
            if (!key_s("md_id", md_id, sizeof md_id) || !md_id[0] || !key_s("td_id", td_id, sizeof td_id) || !td_id[0])
                return bad(resp, "md_id/td_id");
            if (std::strcmp(md_id, td_id) == 0) return fail(resp, "md_id and td_id must differ");
            if (cur.index_of(md_id) >= 0 || cur.index_of(td_id) >= 0) return fail(resp, "id already exists");
            if (cur.count() + 2 > pitlane::GatewayRegistry::kMaxGateways) return fail(resp, "gateway table full");

            bool has_md_node = false, has_td_node = false;
            uint32_t md_node = gateway_default_node(static_cast<uint8_t>(pitlane::kGwMd), ln);
            uint32_t td_node = gateway_default_node(static_cast<uint8_t>(pitlane::kGwTd), ln);
            if (!node_from_req("md_node", has_md_node, md_node) ||
                !node_from_req("td_node", has_td_node, td_node))
                return fail(resp, "node out of range");
            // A single `node=` applies to both halves unless the caller named
            // the half explicitly.
            int64_t both_node = 0;
            if (key_i("node", both_node)) {
                if (both_node < 0 || both_node >= static_cast<int64_t>(nodes)) return fail(resp, "node out of range");
                if (!has_md_node) md_node = static_cast<uint32_t>(both_node);
                if (!has_td_node) td_node = static_cast<uint32_t>(both_node);
            }

            char new_acct[24]{};
            const bool want_acct = key_s("new_acct", new_acct, sizeof new_acct) && new_acct[0];
            char acct[24]{};
            (void)key_s("acct", acct, sizeof acct);
            if (want_acct && !acct[0]) std::snprintf(acct, sizeof acct, "%s", new_acct);
            const bool add_acct = want_acct && ar.resolve(new_acct) == 0;
            pitlane::AccountSpec as{};
            if (want_acct) {
                if (!valid_gateway_token(new_acct) || std::strlen(new_acct) >= 24) return fail(resp, "new_acct");
                char nm[32]{}, klass[12]{}, ccy[8]{}, envtok[8]{};
                (void)key_s("new_acct_name", nm, sizeof nm);
                (void)key_s("new_acct_class", klass, sizeof klass);
                (void)key_s("new_acct_ccy", ccy, sizeof ccy);
                (void)key_s("new_acct_env", envtok, sizeof envtok);
                std::snprintf(as.id, sizeof as.id, "%s", new_acct);
                std::snprintf(as.name, sizeof as.name, "%s", nm[0] ? nm : new_acct);
                std::snprintf(as.klass, sizeof as.klass, "%s", klass[0] ? klass : "astock");
                std::snprintf(as.ccy, sizeof as.ccy, "%s", ccy[0] ? ccy : "CNY");
                int64_t cash = 500000000000ll;
                (void)key_i("new_acct_cash", cash);
                if (cash < 0) return fail(resp, "new_acct_cash");
                as.cash = cash;
                uint8_t ae = sess_env(sess);
                if (envtok[0] && !pitlane::acc_env_from_name(envtok, ae)) return fail(resp, "new_acct_env");
                as.env = ae;
            }
            if (acct[0] && ar.resolve(acct) == 0 && !(add_acct && std::strcmp(acct, new_acct) == 0))
                return fail(resp, "unknown account");
            if (!acct[0]) return fail(resp, "acct");

            char new_inst[32]{};
            bool add_inst = key_s("new_inst_code", new_inst, sizeof new_inst) && new_inst[0];
            std::string inst_line;
            std::vector<std::string> new_codes;
            unsigned inst_name = 0;
            if (add_inst) {
                if (!valid_gateway_token(new_inst)) return fail(resp, "new_inst_code");
                if (!sys_conf_path_[0]) return fail(resp, "system conf path unknown");
                std::string local_instr_text, local_sys_text;
                char msg[trading_conf::kMsgCap]{};
                if (!host_conf_fetch(ln, trading_conf::kHostInstruments, local_instr_text, nullptr, 0, msg,
                                     sizeof msg))
                    return fail(resp, "cannot read instruments.conf");
                if (!host_conf_fetch(ln, trading_conf::kHostSys, local_sys_text, nullptr, 0, msg, sizeof msg))
                    return fail(resp, "cannot read system conf");
                const int next_name = trading_mp::next_instrument_name_in_text(local_instr_text);
                if (next_name <= 0) return fail(resp, "cannot read instruments.conf");
                if (!trading_mp::conf_instrument_list_text(local_sys_text, new_codes))
                    return fail(resp, "cannot read system conf");
                if (static_cast<int>(new_codes.size()) != next_name - 1)
                    return fail(resp, "instrument numbering mismatch");
                for (const std::string& c : new_codes)
                    if (c == new_inst) return fail(resp, "instrument already configured");
                char klass[12]{}, ccy[8]{};
                (void)key_s("new_inst_class", klass, sizeof klass);
                (void)key_s("new_inst_ccy", ccy, sizeof ccy);
                int64_t tick = 100, mult = 1, fee = 23, lot = 100;
                (void)key_i("new_inst_tick", tick);
                (void)key_i("new_inst_mult", mult);
                (void)key_i("new_inst_fee_ppm", fee);
                (void)key_i("new_inst_lot", lot);
                if (tick <= 0 || mult <= 0 || fee < 0 || lot <= 0) return fail(resp, "new_inst params");
                uint8_t kc = pitlane::kInstrAStock;
                const char* kname = klass[0] ? klass : "astock";
                if (!pitlane::instr_class_from_name(kname, kc)) return fail(resp, "new_inst_class");
                inst_name = static_cast<unsigned>(next_name);
                inst_line = trading_mp::format_instrument_line(inst_name, kname, ccy[0] ? ccy : "CNY", tick, mult, fee,
                                                               lot, td_id);
                new_codes.push_back(new_inst);
            }

            pitlane::GwSpec md{};
            std::snprintf(md.id, sizeof md.id, "%s", md_id);
            md.kind = pitlane::kGwMd;
            pitlane::GwSpec td{};
            std::snprintf(td.id, sizeof td.id, "%s", td_id);
            td.kind = pitlane::kGwTd;
            char adapter[16]{}, envtok[8]{}, conf[256]{};
            if (!key_s("adapter", adapter, sizeof adapter) || !adapter[0] ||
                !pitlane::trading::adapter_supported(adapter))
                return fail(resp, "adapter");
            int64_t auto_v = 1;
            (void)key_i("auto", auto_v);
            uint8_t envb = sess_env(sess);
            if (key_s("env", envtok, sizeof envtok) && envtok[0]) {
                if (!pitlane::acc_env_from_name(envtok, envb)) return fail(resp, "env");
            }
            (void)key_s("conf", conf, sizeof conf);
            if (conf[0] && (!valid_gateway_token(conf) || conf[0] == '/')) return fail(resp, "conf");
            const char* envs = pitlane::acc_env_name(envb);
            for (pitlane::GwSpec* sp : {&md, &td}) {
                std::snprintf(sp->adapter, sizeof sp->adapter, "%s", adapter);
                std::snprintf(sp->acct, sizeof sp->acct, "%s", acct);
                std::snprintf(sp->env, sizeof sp->env, "%s", envs);
                sp->env_bit = envb;
                sp->auto_start = auto_v != 0;
                std::snprintf(sp->conf, sizeof sp->conf, "%s", conf);
            }

            uint32_t targets[3] = {ln, md_node, td_node};
            int target_n = 0;
            uint32_t uniq[3]{};
            for (int i = 0; i < 3; ++i) {
                bool seen = false;
                for (int k = 0; k < target_n; ++k)
                    if (uniq[k] == targets[i]) seen = true;
                if (!seen) uniq[target_n++] = targets[i];
            }
            char errmsg[trading_conf::kMsgCap]{};
            for (int ti = 0; ti < target_n; ++ti) {
                const uint32_t node = uniq[ti];
                std::string gw_text, acc_text, instr_text, sys_text;
                char msg[trading_conf::kMsgCap]{};
                if (!host_conf_fetch(node, trading_conf::kHostGateways, gw_text, nullptr, 0, msg, sizeof msg))
                    return fail(resp, msg[0] ? msg : "cannot fetch gateways.conf");
                if (!host_conf_fetch(node, trading_conf::kHostAccounts, acc_text, nullptr, 0, msg, sizeof msg))
                    return fail(resp, msg[0] ? msg : "cannot fetch accounts.conf");
                if (add_inst || add_acct) {
                    if (!host_conf_fetch(node, trading_conf::kHostInstruments, instr_text, nullptr, 0, msg,
                                         sizeof msg))
                        return fail(resp, msg[0] ? msg : "cannot fetch instruments.conf");
                    if (!host_conf_fetch(node, trading_conf::kHostSys, sys_text, nullptr, 0, msg, sizeof msg))
                        return fail(resp, msg[0] ? msg : "cannot fetch system conf");
                }
                if (add_acct) {
                    bool rep = false;
                    if (!trading_mp::account_conf_upsert_text(acc_text, as, false, &rep) && !rep) {
                        // An account with the same id already on this host is fine.
                    }
                    if (!host_conf_save(node, trading_conf::kHostAccounts, acc_text, msg, sizeof msg))
                        return fail(resp, msg[0] ? msg : "cannot write accounts.conf");
                }
                if (add_inst) {
                    (void)trading_mp::instrument_conf_upsert_text(instr_text, inst_name, inst_line);
                    (void)trading_mp::conf_instrument_list_set_text(sys_text, new_codes);
                    if (!host_conf_save(node, trading_conf::kHostInstruments, instr_text, msg, sizeof msg))
                        return fail(resp, msg[0] ? msg : "cannot write instruments.conf");
                    if (!host_conf_save(node, trading_conf::kHostSys, sys_text, msg, sizeof msg))
                        return fail(resp, msg[0] ? msg : "cannot write system conf");
                }
                if (!trading_mp::gateway_conf_upsert_text(gw_text, md, true))
                    return fail(resp, "cannot write gateways.conf");
                if (!trading_mp::gateway_conf_upsert_text(gw_text, td, true))
                    return fail(resp, "cannot write gateways.conf");
                if (!host_conf_save(node, trading_conf::kHostGateways, gw_text, msg, sizeof msg))
                    return fail(resp, msg[0] ? msg : "cannot write gateways.conf");
            }

            // Update the per-host role manifests after the gateway rows exist.
            auto add_manifest = [&](uint32_t node, const char* role, const char* gw_id) -> bool {
                std::string roles_text;
                char msg[trading_conf::kMsgCap]{};
                if (!host_conf_fetch(node, trading_conf::kHostRoles, roles_text, nullptr, 0, msg, sizeof msg)) {
                    std::snprintf(errmsg, sizeof errmsg, "%s", msg[0] ? msg : "cannot read cluster_roles.conf");
                    return false;
                }
                trading_cluster::RoleSpec rs{};
                std::snprintf(rs.role, sizeof rs.role, "%s", role);
                std::snprintf(rs.gw, sizeof rs.gw, "%s", gw_id);
                rs.auto_start = auto_v != 0;
                bool replaced = false;
                if (!trading_cluster::roles_conf_upsert_text(roles_text, rs, true, &replaced)) {
                    std::snprintf(errmsg, sizeof errmsg, "role table full");
                    return false;
                }
                if (!role_manifest_save(node, roles_text, msg, sizeof msg)) {
                    std::snprintf(errmsg, sizeof errmsg, "%s", msg[0] ? msg : "cannot write cluster_roles.conf");
                    return false;
                }
                return true;
            };
            if (!add_manifest(md_node, "md", md_id)) return fail(resp, errmsg);
            if (!add_manifest(td_node, "td", td_id)) return fail(resp, errmsg);

            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"queued\",\"gateways\":%d,\"md\":\"%s\",\"td\":\"%s\","
                  "\"md_node\":%u,\"td_node\":%u}",
                  cur.count() + 2, md.id, td.id, static_cast<unsigned>(md_node),
                  static_cast<unsigned>(td_node));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }

        if (std::strcmp(action, "update") == 0) {
            char id[24]{};
            if (!key_s("id", id, sizeof id) || !id[0]) return bad(resp, "id");
            const int gi = cur.index_of(id);
            if (gi < 0) return fail(resp, "id not found");
            pitlane::GwSpec sp = cur.spec(gi);
            const char* err = parse_action_fields(sp, &sp, false);
            if (err) return fail(resp, err);
            bool has_node = false;
            uint32_t owner = ln;
            if (!node_from_req("node", has_node, owner)) return fail(resp, "node out of range");
            if (!has_node && !gateway_live_node(id, owner)) owner = ln;
            uint32_t targets[2] = {ln, owner};
            for (int ti = 0; ti < 2; ++ti) {
                const uint32_t node = targets[ti];
                if (ti == 1 && targets[1] == targets[0]) continue;
                std::string text;
                char msg[trading_conf::kMsgCap]{};
                if (!host_conf_fetch(node, trading_conf::kHostGateways, text, nullptr, 0, msg, sizeof msg))
                    return fail(resp, msg[0] ? msg : "cannot fetch gateways.conf");
                if (!trading_mp::gateway_conf_upsert_text(text, sp, true))
                    return fail(resp, "cannot write gateways.conf");
                if (!host_conf_save(node, trading_conf::kHostGateways, text, msg, sizeof msg))
                    return fail(resp, msg[0] ? msg : "cannot write gateways.conf");
            }
            std::string roles_text;
            char msg[trading_conf::kMsgCap]{};
            if (!host_conf_fetch(owner, trading_conf::kHostRoles, roles_text, nullptr, 0, msg, sizeof msg))
                return fail(resp, msg[0] ? msg : "cannot read cluster_roles.conf");
            std::vector<trading_cluster::RoleSpec> rows;
            trading_cluster::roles_conf_parse(roles_text, rows);
            bool found = false;
            for (const trading_cluster::RoleSpec& r : rows) {
                if (std::strcmp(r.gw, id) == 0) {
                    found = true;
                    break;
                }
            }
            if (found) {
                trading_cluster::RoleSpec rs{};
                std::snprintf(rs.role, sizeof rs.role, "%s", pitlane::gw_kind_name(sp.kind));
                std::snprintf(rs.gw, sizeof rs.gw, "%s", sp.id);
                rs.auto_start = sp.auto_start;
                bool replaced = false;
                (void)trading_cluster::roles_conf_upsert_text(roles_text, rs, true, &replaced);
                if (!role_manifest_save(owner, roles_text, msg, sizeof msg))
                    return fail(resp, msg[0] ? msg : "cannot write cluster_roles.conf");
            }
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"queued\",\"gateways\":%d,\"node\":%u}", cur.count(),
                  static_cast<unsigned>(owner));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        return false;
    }

    // Cluster role/process manifest edit for /api/app. A row with `exec=` lives
    // in the target host's apps.conf; a native role row (engine/td/md/strat/...)
    // goes into cluster_roles.conf so that host's daemon spawns it.
    bool post_app_cluster(const pitlane::OpsSession& sess, const pitlane::HttpReq& req, pitlane::HttpResp& resp,
                          const char* action) noexcept {
        const uint32_t ln = local_cluster_node();
        char name[pitlane::kAppNameLen]{};
        const bool is_proc = std::strcmp(action, "start") == 0 || std::strcmp(action, "stop") == 0 ||
                             std::strcmp(action, "restart") == 0;
        if (is_proc) return false;
        if (std::strcmp(action, "reload") == 0) return false;
        if (!trading_ops::key_str(req.body, req.body_len, "name", name, sizeof name) || !name[0])
            return bad(resp, "name");
        int64_t node_v = -1;
        const bool has_node = trading_ops::key_i64(req.body, req.body_len, "node", node_v);
        if (has_node && (node_v < 0 || node_v >= static_cast<int64_t>(cluster_nodes_)))
            return fail(resp, "node out of range");
        uint32_t node = has_node ? static_cast<uint32_t>(node_v) : ln;
        if (!has_node) {
            // Resolve an existing row's owner from shared-board role/gateway rows.
            trading_mp::GwShare row{};
            if (gw_live_find(name, row) && row.node < cluster_nodes_) node = row.node;
        }
        char role[16]{};
        const bool have_role = trading_ops::key_str(req.body, req.body_len, "role", role, sizeof role) && role[0];
        char launch[16]{};
        const bool have_launch =
            trading_ops::key_str(req.body, req.body_len, "launch", launch, sizeof launch) && launch[0];
        char exec[pitlane::kAppPathLen * 2]{};
        const bool have_exec = trading_ops::key_str(req.body, req.body_len, "exec", exec, sizeof exec);
        const bool prefer_role = have_launch && (std::strcmp(launch, "role") == 0 || std::strcmp(launch, "manifest") == 0);
        const bool prefer_app = have_launch && (std::strcmp(launch, "app") == 0 || std::strcmp(launch, "apps") == 0);

        char msg[trading_conf::kMsgCap]{};
        if (std::strcmp(action, "remove") == 0) {
            // Try the role manifest first; fall back to apps.conf.
            std::string roles_text;
            if (host_conf_fetch(node, trading_conf::kHostRoles, roles_text, nullptr, 0, msg, sizeof msg)) {
                bool removed = false;
                (void)trading_cluster::roles_conf_remove_text(roles_text, name, &removed);
                if (removed) {
                    if (!role_manifest_save(node, roles_text, msg, sizeof msg))
                        return fail(resp, msg[0] ? msg : "cannot write cluster_roles.conf");
                    audit_op(sess, "app", action);
                    Out o{json_, kJsonCap, 0};
                    o.add("{\"code\":0,\"msg\":\"ok\",\"action\":\"remove\",\"node\":%u,\"source\":\"role\"}",
                          static_cast<unsigned>(node));
                    resp.json(200, json_, static_cast<uint32_t>(o.n));
                    return true;
                }
            }
            std::string apps_text;
            if (!host_conf_fetch(node, trading_conf::kHostApps, apps_text, nullptr, 0, msg, sizeof msg))
                return fail(resp, msg[0] ? msg : "cannot read apps.conf");
            pitlane::AppSpec apps[pitlane::kMaxApps]{};
            const int n = pitlane::load_apps_text(apps_text.c_str(), static_cast<int>(apps_text.size()), apps,
                                                   pitlane::kMaxApps);
            const int after = pitlane::remove_app(apps, n, name);
            if (after == n) return fail(resp, "app not found");
            pitlane::sort_apps(apps, after);
            char outbuf[trading_conf::kTextCap + 1]{};
            const int len = pitlane::save_apps_text(apps, after, outbuf, sizeof outbuf);
            if (len < 0) return fail(resp, "cannot save apps.conf");
            if (!host_conf_save(node, trading_conf::kHostApps, std::string(outbuf, static_cast<std::size_t>(len)), msg,
                                sizeof msg))
                return fail(resp, msg[0] ? msg : "cannot write apps.conf");
            audit_op(sess, "app", action);
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"ok\",\"action\":\"remove\",\"node\":%u,\"source\":\"app\"}",
                  static_cast<unsigned>(node));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }
        if (std::strcmp(action, "add") != 0 && std::strcmp(action, "update") != 0)
            return bad(resp, "action");

        // Decide whether this row belongs to the native role manifest or the
        // app-host inventory. Explicit launch= wins; otherwise an exec= string
        // means app-host and an empty one means a native role.
        bool use_role = prefer_role;
        if (!have_launch) use_role = !have_exec || !exec[0];
        if (prefer_app) use_role = false;
        if (use_role) {
            if (!have_role) return bad(resp, "role");
            if (std::strcmp(role, "md") != 0 && std::strcmp(role, "td") != 0 && std::strcmp(role, "engine") != 0 &&
                std::strcmp(role, "strat") != 0 && std::strcmp(role, "signal") != 0 &&
                std::strcmp(role, "collector") != 0 && std::strcmp(role, "collector-host") != 0 &&
                std::strcmp(role, "app-host") != 0)
                return fail(resp, "invalid role");
            std::string roles_text;
            if (!host_conf_fetch(node, trading_conf::kHostRoles, roles_text, nullptr, 0, msg, sizeof msg))
                return fail(resp, msg[0] ? msg : "cannot read cluster_roles.conf");
            trading_cluster::RoleSpec rs{};
            std::snprintf(rs.role, sizeof rs.role, "%s", role);
            char gw[24]{}, args[192]{}, params[192]{}, role_name[24]{};
            (void)trading_ops::key_str(req.body, req.body_len, "gw_id", gw, sizeof gw);
            if (!gw[0]) (void)trading_ops::key_str(req.body, req.body_len, "gw", gw, sizeof gw);
            if (!gw[0] && (std::strcmp(role, "md") == 0 || std::strcmp(role, "td") == 0 ||
                           std::strcmp(role, "collector") == 0))
                std::snprintf(gw, sizeof gw, "%s", name);
            if (gw[0]) std::snprintf(rs.gw, sizeof rs.gw, "%s", gw);
            int64_t seat = 0;
            if (!trading_ops::key_i64(req.body, req.body_len, "seat", seat)) {
                const std::size_t nlen = std::strlen(name);
                if (std::strcmp(role, "strat") == 0 && nlen > 5) seat = std::atoll(name + 5);
            }
            rs.seat = static_cast<int>(seat);
            if (std::strcmp(role, "strat") == 0) {
                char def_name[24]{};
                std::snprintf(def_name, sizeof def_name, "strat%d", rs.seat);
                if (std::strcmp(name, def_name) != 0) std::snprintf(rs.name, sizeof rs.name, "%s", name);
            } else if (std::strcmp(name, role) != 0) {
                std::snprintf(rs.name, sizeof rs.name, "%s", name);
            }
            (void)trading_ops::key_str(req.body, req.body_len, "args", args, sizeof args);
            (void)trading_ops::key_str(req.body, req.body_len, "params", params, sizeof params);
            std::snprintf(rs.args, sizeof rs.args, "%s", args);
            std::snprintf(rs.params, sizeof rs.params, "%s", params);
            int64_t auto_v = rs.auto_start ? 1 : 0;
            (void)trading_ops::key_i64(req.body, req.body_len, "auto", auto_v);
            rs.auto_start = auto_v != 0;
            int64_t enabled = 1;
            (void)trading_ops::key_i64(req.body, req.body_len, "enabled", enabled);
            rs.enabled = enabled != 0;
            bool replaced = false;
            if (!trading_cluster::roles_conf_upsert_text(roles_text, rs, true, &replaced))
                return fail(resp, "role table full");
            if (!role_manifest_save(node, roles_text, msg, sizeof msg))
                return fail(resp, msg[0] ? msg : "cannot write cluster_roles.conf");
            audit_op(sess, "app", action);
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"ok\",\"action\":\"%s\",\"node\":%u,\"source\":\"role\"}", action,
                  static_cast<unsigned>(node));
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }

        // app-host inventory row on the target host's apps.conf
        std::string apps_text;
        if (!host_conf_fetch(node, trading_conf::kHostApps, apps_text, nullptr, 0, msg, sizeof msg))
            return fail(resp, msg[0] ? msg : "cannot read apps.conf");
        pitlane::AppSpec apps[pitlane::kMaxApps]{};
        int n = pitlane::load_apps_text(apps_text.c_str(), static_cast<int>(apps_text.size()), apps,
                                        pitlane::kMaxApps);
        pitlane::AppSpec a{};
        std::snprintf(a.name, sizeof a.name, "%s", name);
        char role_v[16]{}, path[pitlane::kAppPathLen]{}, config[pitlane::kAppPathLen]{};
        char depends[pitlane::kAppNameLen]{}, site[pitlane::kAppNameLen]{}, args[128]{}, params[pitlane::kAppPathLen * 2]{};
        (void)trading_ops::key_str(req.body, req.body_len, "role", role_v, sizeof role_v);
        std::snprintf(a.role, sizeof a.role, "%s", role_v[0] ? role_v : (have_role ? role : "engine"));
        (void)trading_ops::key_str(req.body, req.body_len, "path", path, sizeof path);
        (void)trading_ops::key_str(req.body, req.body_len, "config", config, sizeof config);
        (void)trading_ops::key_str(req.body, req.body_len, "depends", depends, sizeof depends);
        (void)trading_ops::key_str(req.body, req.body_len, "site", site, sizeof site);
        (void)trading_ops::key_str(req.body, req.body_len, "args", args, sizeof args);
        (void)trading_ops::key_str(req.body, req.body_len, "params", params, sizeof params);
        std::snprintf(a.exec, sizeof a.exec, "%s", exec);
        std::snprintf(a.args, sizeof a.args, "%s", args);
        std::snprintf(a.params, sizeof a.params, "%s", params);
        std::snprintf(a.path, sizeof a.path, "%s", path);
        std::snprintf(a.config, sizeof a.config, "%s", config);
        std::snprintf(a.depends, sizeof a.depends, "%s", depends);
        std::snprintf(a.site, sizeof a.site, "%s", site);
        int64_t v = 0;
        a.order = 1;
        if (trading_ops::key_i64(req.body, req.body_len, "order", v)) a.order = static_cast<int>(v);
        a.enabled = 1;
        if (trading_ops::key_i64(req.body, req.body_len, "enabled", v)) a.enabled = v != 0 ? 1 : 0;
        if (trading_ops::key_i64(req.body, req.body_len, "python", v)) a.python = v != 0 ? 1 : 0;
        if (trading_ops::key_i64(req.body, req.body_len, "begin_min", v)) a.begin_min = static_cast<int>(v);
        if (trading_ops::key_i64(req.body, req.body_len, "end_min", v)) a.end_min = static_cast<int>(v);
        if (a.begin_min < 0 || a.begin_min >= 1440 || a.end_min < 0 || a.end_min >= 1440)
            return fail(resp, "minute must be 0..1439");
        if (a.depends[0] && std::strcmp(a.depends, a.name) != 0) {
            bool found = false;
            for (int i = 0; i < n; ++i)
                if (std::strcmp(apps[i].name, a.depends) == 0) found = true;
            if (!found) return fail(resp, "depends names no app");
        }
        n = pitlane::upsert_app(apps, n, pitlane::kMaxApps, a);
        if (n < 0) return fail(resp, "app table full");
        pitlane::sort_apps(apps, n);
        char outbuf[trading_conf::kTextCap + 1]{};
        const int len = pitlane::save_apps_text(apps, n, outbuf, sizeof outbuf);
        if (len < 0) return fail(resp, "cannot save apps.conf");
        if (!host_conf_save(node, trading_conf::kHostApps, std::string(outbuf, static_cast<std::size_t>(len)), msg,
                            sizeof msg))
            return fail(resp, msg[0] ? msg : "cannot write apps.conf");
        audit_op(sess, "app", action);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"action\":\"%s\",\"apps\":%d,\"bytes\":%d,\"node\":%u,"
              "\"source\":\"app\"}",
              action, n, len, static_cast<unsigned>(node));
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    bool get_app_config(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char name[32]{};
        if (!trading_ops::query_str(req.query, "name", name, sizeof name) || !name[0]) return bad(resp, "name");
        ProcConf pc{};
        if (!resolve_proc_conf(name, pc)) return fail(resp, "app not found or has no config file");
        const uint32_t local_node = cluster_share_ ? cluster_share_->cluster_node.load(std::memory_order_relaxed) : 0;
        const bool remote = pc.node != local_node;
        char main_text[24000]{};
        char extra_text[24000]{};
        char main_shown[512];
        char extra_shown[512];
        std::snprintf(main_shown, sizeof main_shown, "%s", pc.main);
        std::snprintf(extra_shown, sizeof extra_shown, "%s", pc.extra);
        bool main_cut = false;
        bool extra_cut = false;
        int mn = -1;
        int en = -1;
        if (remote) {
            char msg[trading_conf::kMsgCap]{};
            int ml = 0;
            if (pc.main[0] &&
                conf_rpc_call(pc.node, trading_conf::kFetch, trading_conf::kMain, name, pc.main, nullptr, 0,
                              main_shown, sizeof main_shown, main_text, sizeof main_text, ml, msg, sizeof msg)) {
                mn = ml;
            } else {
                return fail(resp, msg[0] ? msg : "remote config read failed");
            }
            int el = 0;
            // A missing adapter conf is normal for paper/tape, so only the
            // system conf failing is an error.
            if (conf_rpc_call(pc.node, trading_conf::kFetch, trading_conf::kExtra, name, pc.main, nullptr, 0,
                              extra_shown, sizeof extra_shown, extra_text, sizeof extra_text, el, msg, sizeof msg)) {
                en = el;
            } else {
                extra_shown[0] = 0;
            }
        } else {
            mn = pc.main[0] ? read_conf_text(pc.main, main_text, sizeof main_text, main_cut) : -1;
            en = pc.extra[0] ? read_conf_text(pc.extra, extra_text, sizeof extra_text, extra_cut) : -1;
        }
        Out o{json_, kJsonCap, 0};
        o.add("{\"name\":\"%s\",\"role\":\"%s\",\"pid\":%u,\"state\":\"%s\",\"managed\":%u,"
              "\"node\":%u,\"local_node\":%u,\"remote\":%u,\"gateway\":%u,\"builtin\":%u,\"files\":[",
              pc.name, pc.role, pc.pid, role_health_name(pc.state), pc.managed ? 1u : 0u, pc.node, local_node,
              remote ? 1u : 0u, pc.gateway ? 1u : 0u, pc.builtin ? 1u : 0u);
        bool first = true;
        const auto add_file = [&](const char* key, const char* path, int n, bool cut, const char* text) {
            if (!path[0]) return;
            if (!first) o.add(",");
            first = false;
            o.add("{\"key\":\"%s\",\"path\":\"", key);
            json_escape(o, path, static_cast<int>(std::strlen(path)));
            o.add("\",\"exists\":%u,\"truncated\":%u,\"text\":\"", n >= 0 ? 1u : 0u, cut ? 1u : 0u);
            if (n > 0) json_escape(o, text, n);
            o.add("\"}");
        };
        add_file("main", main_shown, mn, main_cut, main_text);
        add_file("extra", extra_shown, en, extra_cut, extra_text);
        o.add("]}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    bool post_app_config(const pitlane::OpsSession& sess, const pitlane::HttpReq& req,
                         pitlane::HttpResp& resp) noexcept {
        char name[32]{};
        if (!trading_ops::key_str(req.body, req.body_len, "name", name, sizeof name) || !name[0])
            return bad(resp, "name");
        ProcConf pc{};
        if (!resolve_proc_conf(name, pc)) return fail(resp, "app not found or has no config file");
        const uint32_t local_node = cluster_share_ ? cluster_share_->cluster_node.load(std::memory_order_relaxed) : 0;
        const bool remote = pc.node != local_node;

        const char* raw = nullptr;
        int raw_len = 0;
        const bool has_main = json_str_span(req.body, req.body_len, "main", raw, raw_len);
        char main_text[48000]{};
        int main_len = 0;
        if (has_main) {
            json_unescape_str(raw, raw_len, main_text, sizeof main_text);
            main_len = static_cast<int>(std::strlen(main_text));
        }
        const bool has_extra = json_str_span(req.body, req.body_len, "extra", raw, raw_len);
        char extra_text[48000]{};
        int extra_len = 0;
        if (has_extra) {
            json_unescape_str(raw, raw_len, extra_text, sizeof extra_text);
            extra_len = static_cast<int>(std::strlen(extra_text));
        }
        if (!has_main && !has_extra) return bad(resp, "main/extra");
        if (has_main && !pc.main[0]) return fail(resp, "process has no main config file");
        if (!remote && has_extra && !pc.extra[0]) return fail(resp, "process has no adapter config file");

        int saved = 0;
        char rpc_msg[trading_conf::kMsgCap]{};
        if (remote) {
            // The owning host writes its own path; the console only sends the
            // path it resolved from that process's published row.
            if (has_main) {
                int ignored = 0;
                if (!conf_rpc_call(pc.node, trading_conf::kSave, trading_conf::kMain, name, pc.main, main_text,
                                   main_len, nullptr, 0, nullptr, 0, ignored, rpc_msg, sizeof rpc_msg))
                    return fail(resp, rpc_msg[0] ? rpc_msg : "remote config write failed");
                ++saved;
            }
            if (has_extra) {
                int ignored = 0;
                if (!conf_rpc_call(pc.node, trading_conf::kSave, trading_conf::kExtra, name, pc.main, extra_text,
                                   extra_len, nullptr, 0, nullptr, 0, ignored, rpc_msg, sizeof rpc_msg))
                    return fail(resp, rpc_msg[0] ? rpc_msg : "remote adapter config write failed");
                ++saved;
            }
        } else {
            if (has_main) {
                if (!write_conf_text(pc.main, main_text, main_len)) return fail(resp, "cannot write config file");
                ++saved;
            }
            if (has_extra) {
                if (!write_conf_text(pc.extra, extra_text, extra_len)) return fail(resp, "cannot write adapter config");
                ++saved;
            }
        }
        int64_t restart = 0;
        (void)trading_ops::key_i64(req.body, req.body_len, "restart", restart);
        bool queued = false;
        if (restart != 0) {
            if (remote) {
                int ignored = 0;
                queued = conf_rpc_call(pc.node, trading_conf::kRestart, trading_conf::kMain, name, pc.main, nullptr, 0,
                                       nullptr, 0, nullptr, 0, ignored, rpc_msg, sizeof rpc_msg);
                if (!queued) return fail(resp, rpc_msg[0] ? rpc_msg : "remote restart failed");
            } else if (cluster_share_) {
                trading_mp::mp_gw_cmd_send(cluster_share_, name, 2);
                queued = true;
            } else if (pc.gateway) {
                // Single-process gateways live in this host, so queue the same
                // command the gateway pane uses instead of a child command.
                const int gi = gw_.index_of(name);
                if (gi >= 0) {
                    pitlane::OpsCommand c{};
                    c.kind = static_cast<uint8_t>(pitlane::OpsKind::GatewayRestart);
                    std::snprintf(c.target, sizeof c.target, "%s", name);
                    c.env = sess_env(sess);
                    pitlane::OpsResult rr{};
                    bool pend = false;
                    if (send(c, rr, pend, &sess)) {
                        render_result(rr, pend);
                        queued = true;
                    }
                }
            }
        }
        audit_op(sess, "app-config", name);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"%s\",\"app\":\"%s\",\"saved\":%d,\"restarted\":%u,\"main\":\"",
              queued ? "saved and restart queued" : "saved", name, saved, queued ? 1u : 0u);
        json_escape(o, pc.main, static_cast<int>(std::strlen(pc.main)));
        o.add("\"}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    bool post_app(const pitlane::OpsSession& sess, const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char action[16]{};
        if (!trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action)) {
            return bad(resp, "action");
        }
        if (cluster_active()) {
            if (post_app_cluster(sess, req, resp, action)) return true;
        }
        char name[pitlane::kAppNameLen]{};
        const bool is_proc = std::strcmp(action, "start") == 0 || std::strcmp(action, "stop") == 0 ||
                             std::strcmp(action, "restart") == 0;
        if (std::strcmp(action, "reload") != 0) {
            if (!trading_ops::key_str(req.body, req.body_len, "name", name, sizeof name) || !name[0])
                return bad(resp, "name");
        }

        // Process control. The console does not fork: it writes the command into the
        // board the local app host reads, which is the same path a gateway start takes.
        // A row is actionable when it declares `exec=` (the app host runs it) or when
        // the supervisor publishes it as a role process; everything else stays
        // inventory only, so this cannot be used to run an undeclared command.
        if (is_proc) {
            int idx = -1;
            bool managed_exec = false;
            {
                MonGuard g(mon_lock_);
                for (int i = 0; i < apps_n_; ++i)
                    if (std::strcmp(apps_[i].name, name) == 0) idx = i;
                if (idx >= 0) managed_exec = apps_[idx].exec[0] != 0;
            }
            RoleLive roles[16]{};
            const int rn = collect_role_live(roles, 16);
            const bool managed_role = role_live_of(roles, rn, name) != nullptr;
            if (!managed_exec && !managed_role) {
                if (idx < 0) return fail(resp, "app not found");
                // Report the reason rather than a generic refusal: an operator needs
                // to know the row is unmanaged, not that the request was malformed.
                return fail(resp, "app has no exec=, not managed by this host");
            }
            if (!cluster_share_)
                return fail(resp, "no shared board: run the app host (--mp or --role app-host)");
            const uint8_t code = std::strcmp(action, "start") == 0 ? 1
                                 : std::strcmp(action, "stop") == 0 ? 0
                                                                    : 2;
            trading_mp::mp_gw_cmd_send(cluster_share_, name, code);
            audit_op(sess, "app", action);
            Out o{json_, kJsonCap, 0};
            o.add("{\"code\":0,\"msg\":\"ok\",\"action\":\"%s\",\"app\":\"%s\",\"queued\":1}", action,
                  name);
            resp.json(200, json_, static_cast<uint32_t>(o.n));
            return true;
        }

        int rc = -2;
        {
            MonGuard g(mon_lock_);
            if (std::strcmp(action, "reload") == 0) {
                load_apps_conf();
                rc = apps_n_;
            } else if (std::strcmp(action, "remove") == 0) {
                const int before = apps_n_;
                apps_n_ = pitlane::remove_app(apps_, apps_n_, name);
                if (apps_n_ == before) return fail(resp, "app not found");
                pitlane::sort_apps(apps_, apps_n_);
                rc = pitlane::save_apps(apps_path_, apps_, apps_n_);
            } else if (std::strcmp(action, "add") == 0 || std::strcmp(action, "update") == 0) {
                pitlane::AppSpec a{};
                char role[16]{}, path[pitlane::kAppPathLen]{}, config[pitlane::kAppPathLen]{};
                char depends[pitlane::kAppNameLen]{}, site[pitlane::kAppNameLen]{};
                std::snprintf(a.name, sizeof a.name, "%s", name);
                (void)trading_ops::key_str(req.body, req.body_len, "role", role, sizeof role);
                std::snprintf(a.role, sizeof a.role, "%s", role[0] ? role : "engine");
                (void)trading_ops::key_str(req.body, req.body_len, "path", path, sizeof path);
                (void)trading_ops::key_str(req.body, req.body_len, "config", config, sizeof config);
                (void)trading_ops::key_str(req.body, req.body_len, "depends", depends, sizeof depends);
                (void)trading_ops::key_str(req.body, req.body_len, "site", site, sizeof site);
                char exec[pitlane::kAppPathLen * 2]{}, params[pitlane::kAppPathLen * 2]{}, args[128]{};
                (void)trading_ops::key_str(req.body, req.body_len, "exec", exec, sizeof exec);
                (void)trading_ops::key_str(req.body, req.body_len, "args", args, sizeof args);
                (void)trading_ops::key_str(req.body, req.body_len, "params", params, sizeof params);
                std::snprintf(a.exec, sizeof a.exec, "%s", exec);
                std::snprintf(a.args, sizeof a.args, "%s", args);
                std::snprintf(a.params, sizeof a.params, "%s", params);
                std::snprintf(a.path, sizeof a.path, "%s", path);
                std::snprintf(a.config, sizeof a.config, "%s", config);
                std::snprintf(a.depends, sizeof a.depends, "%s", depends);
                std::snprintf(a.site, sizeof a.site, "%s", site);
                int64_t v = 0;
                a.order = 1;
                if (trading_ops::key_i64(req.body, req.body_len, "order", v)) a.order = static_cast<int>(v);
                a.enabled = 1;
                if (trading_ops::key_i64(req.body, req.body_len, "enabled", v)) a.enabled = v != 0 ? 1 : 0;
                if (trading_ops::key_i64(req.body, req.body_len, "python", v)) a.python = v != 0 ? 1 : 0;
                if (trading_ops::key_i64(req.body, req.body_len, "begin_min", v)) a.begin_min = static_cast<int>(v);
                if (trading_ops::key_i64(req.body, req.body_len, "end_min", v)) a.end_min = static_cast<int>(v);
                if (a.begin_min < 0 || a.begin_min >= 1440 || a.end_min < 0 || a.end_min >= 1440)
                    return fail(resp, "minute must be 0..1439");
                // A dependency on a name nobody lists would make the start order
                // wrong, so it is refused here instead of at launch.
                if (a.depends[0] && std::strcmp(a.depends, a.name) != 0) {
                    bool found = false;
                    for (int i = 0; i < apps_n_; ++i)
                        if (std::strcmp(apps_[i].name, a.depends) == 0) found = true;
                    if (!found) return fail(resp, "depends names no app");
                }
                const int n = pitlane::upsert_app(apps_, apps_n_, pitlane::kMaxApps, a);
                if (n < 0) return fail(resp, "app table full");
                apps_n_ = n;
                pitlane::sort_apps(apps_, apps_n_);
                rc = pitlane::save_apps(apps_path_, apps_, apps_n_);
            } else {
                return bad(resp, "action");
            }
        }
        if (rc == -2) return fail(resp, "unknown action");
        if (rc < 0) return fail(resp, "cannot write apps.conf");
        audit_op(sess, "app", action);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"action\":\"%s\",\"apps\":%d,\"bytes\":%d}", action, apps_n_, rc);
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    // Writes the per-bucket series to a CSV the import path can read back. An
    // explicit `path` writes there; otherwise the sibling file next to the ops conf
    // is appended to, so a daily review has one file per deployment.
    bool post_monitor_export(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char path[256]{};
        (void)trading_ops::key_str(req.body, req.body_len, "path", path, sizeof path);
        const char* target = path[0] ? path : mon_hist_path_;
        if (!target || !target[0]) return fail(resp, "no history path configured");
        int n = 0;
        {
            MonGuard g(mon_lock_);
            n = hist_.export_csv(target);
        }
        if (n < 0) return fail(resp, "cannot write history file");
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"exported\",\"rows\":%d,\"path\":\"", n);
        json_escape(o, target, static_cast<int>(std::strlen(target)));
        o.add("\"}");
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    bool post_pair(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char action[16]{};
        if (!trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action)) {
            return bad(resp, "action");
        }
        int64_t id = 0;
        int64_t qty = 0;
        int64_t leg = 0;
        int64_t qty_a = 0;
        int64_t ratio = 1000000;
        int64_t fx = 1000000;
        int64_t name_a = 0;
        int64_t name_b = 0;
        char note[24]{};
        const bool has_qty_a = trading_ops::key_i64(req.body, req.body_len, "qty_a", qty_a);
        const bool has_ratio = trading_ops::key_i64(req.body, req.body_len, "ratio_ppm", ratio);
        const bool has_fx = trading_ops::key_i64(req.body, req.body_len, "fx_ppm", fx);
        const bool has_note = trading_ops::key_str(req.body, req.body_len, "note", note, sizeof note);
        (void)trading_ops::key_i64(req.body, req.body_len, "name_a", name_a);
        (void)trading_ops::key_i64(req.body, req.body_len, "name_b", name_b);
        (void)trading_ops::key_i64(req.body, req.body_len, "qty", qty);
        (void)trading_ops::key_i64(req.body, req.body_len, "leg", leg);

        if (std::strcmp(action, "create") == 0) {
            pitlane::PairPackageCfg cfg{};
            cfg.name_a = static_cast<uint32_t>(name_a);
            cfg.name_b = static_cast<uint32_t>(name_b);
            cfg.qty_a = has_qty_a ? qty_a : qty;
            cfg.ratio_ppm = ratio;
            cfg.fx_ppm = fx;
            if (has_note) pitlane::pair_package_note(cfg.note, sizeof cfg.note, note);
            const uint32_t nid = packages_.create(cfg);
            if (nid == 0) return fail(resp, "name_a, name_b and qty_a must be valid; the book may be full");
            save_packages();
            log_pair("create", nid);
            return pair_ok(resp, nid);
        }
        if (!trading_ops::key_i64(req.body, req.body_len, "id", id) || id <= 0) return bad(resp, "id");
        const uint32_t pid = static_cast<uint32_t>(id);
        if (std::strcmp(action, "update") == 0) {
            pitlane::PairPackage cur{};
            if (!packages_.get(pid, cur)) return fail(resp, "package not found");
            pitlane::PairPackageCfg cfg{};
            cfg.name_a = cur.name_a;
            cfg.name_b = cur.name_b;
            cfg.qty_a = has_qty_a ? qty_a : cur.qty_a;
            cfg.ratio_ppm = has_ratio ? ratio : cur.ratio_ppm;
            cfg.fx_ppm = has_fx ? fx : cur.fx_ppm;
            pitlane::pair_package_note(cfg.note, sizeof cfg.note, cur.note);
            if (has_note) pitlane::pair_package_note(cfg.note, sizeof cfg.note, note);
            if (!packages_.update(pid, cfg)) return fail(resp, "update refused: closed package or target below filled");
            save_packages();
            log_pair("update", pid);
            return pair_ok(resp, pid);
        }
        if (std::strcmp(action, "cancel") == 0) {
            if (!packages_.cancel(pid)) return fail(resp, "cancel refused: not an open package");
            save_packages();
            log_pair("cancel", pid);
            return pair_ok(resp, pid);
        }
        if (std::strcmp(action, "close") == 0) {
            if (!packages_.close(pid)) return fail(resp, "package is not open or legs are incomplete");
            save_packages();
            log_pair("close", pid);
            return pair_ok(resp, pid);
        }
        if (std::strcmp(action, "fill") == 0) {
            if (!packages_.fill(pid, static_cast<int>(leg), qty)) return fail(resp, "leg, qty, or overfill");
            save_packages();
            log_pair("fill", pid);
            return pair_ok(resp, pid);
        }
        return fail(resp, "unknown action");
    }

    bool pair_ok(pitlane::HttpResp& resp, uint32_t id) noexcept {
        pitlane::PairPackage p{};
        (void)packages_.get(id, p);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"id\":%u,\"state\":\"%s\"}", id, pitlane::pair_package_state_name(p.state));
        resp.json(200, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    void log_pair(const char* what, uint32_t id) noexcept {
        char line[pitlane::LogIndex::kText];
        std::snprintf(line, sizeof line, "pair package %s id=%u", what, id);
        logs_.add(now_us(), pitlane::kLogInfo, pitlane::kLogOps, line);
    }

    // GET /api/credit: per-account credit terms and short inventory.
    void render_credit(uint8_t env) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"accounts\":[");
        bool first = true;
        for (int i = 0; i < accs_.count() && i < 8; ++i) {
            const pitlane::AccountSpec& a = accs_.spec(i);
            if (a.env != env) continue;
            pitlane::CreditTerms t{};
            pitlane::CreditCash c{};
            (void)credit_.get(a.num, t);
            (void)credit_.get_cash(a.num, c);
            int64_t long_qty = 0;
            int64_t short_qty = 0;
            pitlane::ClearingReport rep{};
            if (clear_board_[i].read(rep)) {
                long_qty = rep.sum_long();
                short_qty = rep.sum_short();
            }
            if (!first) o.add(",");
            first = false;
            o.add("{\"acct\":%u,\"id\":\"%s\",\"class\":\"%s\",\"ccy\":\"%s\",\"source\":%u,"
                  "\"asset_balance\":%lld,\"total_debt\":%lld,\"fund_debt\":%lld,\"stock_debt\":%lld,"
                  "\"assure_ratio_ppm\":%lld,\"finance_quota\":%lld,\"finance_left\":%lld,"
                  "\"shortsell_quota\":%lld,\"shortsell_left\":%lld,"
                  "\"long_qty\":%lld,\"short_qty\":%lld,\"special_short\":%lld}",
                  a.num, a.id, a.klass, a.ccy, static_cast<unsigned>(t.source),
                  static_cast<long long>(t.asset_balance), static_cast<long long>(t.total_debt),
                  static_cast<long long>(t.fund_debt), static_cast<long long>(t.stock_debt),
                  static_cast<long long>(pitlane::credit_assure_ppm(t)),
                  static_cast<long long>(t.finance_quota),
                  static_cast<long long>(pitlane::credit_finance_left(t, t.fund_debt)),
                  static_cast<long long>(t.shortsell_quota),
                  static_cast<long long>(pitlane::credit_shortsell_left(t, t.stock_debt)),
                  static_cast<long long>(long_qty), static_cast<long long>(short_qty + c.short_qty),
                  static_cast<long long>(c.special_short));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    // POST /api/credit: set or clear one account's terms. Until a credit
    // adapter exists this is how an operator or back office feeds the console.
    bool post_credit(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char action[16]{};
        if (!trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action)) {
            return bad(resp, "action");
        }
        int64_t acct = 0;
        if (!trading_ops::key_i64(req.body, req.body_len, "acct", acct) || acct <= 0) return bad(resp, "acct");
        const uint32_t num = static_cast<uint32_t>(acct);
        if (std::strcmp(action, "clear") == 0) {
            if (!credit_.erase(num)) return fail(resp, "account has no credit terms");
            save_credit();
            return ok_json(resp);
        }
        if (std::strcmp(action, "set") != 0) return fail(resp, "unknown action");
        pitlane::CreditTerms t{};
        if (!credit_.get(num, t)) t = pitlane::CreditTerms{};
        (void)trading_ops::key_i64(req.body, req.body_len, "asset_balance", t.asset_balance);
        (void)trading_ops::key_i64(req.body, req.body_len, "total_debt", t.total_debt);
        (void)trading_ops::key_i64(req.body, req.body_len, "fund_debt", t.fund_debt);
        (void)trading_ops::key_i64(req.body, req.body_len, "stock_debt", t.stock_debt);
        (void)trading_ops::key_i64(req.body, req.body_len, "assure_ratio_ppm", t.assure_ratio_ppm);
        (void)trading_ops::key_i64(req.body, req.body_len, "finance_quota", t.finance_quota);
        (void)trading_ops::key_i64(req.body, req.body_len, "shortsell_quota", t.shortsell_quota);
        t.source = pitlane::kCreditSourceManual;
        if (!credit_.set(num, t)) return fail(resp, "negative value");
        save_credit();
        return ok_json(resp);
    }

    int64_t borrow_qty(uint32_t acct, uint32_t name) const noexcept {
        for (int i = 0; i < borrow_n_; ++i) {
            if (borrow_[i].acct == acct && borrow_[i].name == name) return borrow_[i].qty;
        }
        return 0;
    }

    void render_borrow(uint8_t env) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"rows\":[");
        bool first = true;
        for (int i = 0; i < borrow_n_; ++i) {
            if (!acct_env_ok(borrow_[i].acct, env) && borrow_[i].acct != 0) continue;
            if (!first) o.add(",");
            first = false;
            o.add("{\"acct\":%u,\"name\":%u,\"code\":\"%s\",\"qty\":%lld,\"source\":%u}",
                  static_cast<unsigned>(borrow_[i].acct), static_cast<unsigned>(borrow_[i].name),
                  code_of(borrow_[i].name), static_cast<long long>(borrow_[i].qty),
                  static_cast<unsigned>(borrow_[i].source));
        }
        o.add("]}");
        json_len_ = o.n;
    }

    bool post_borrow(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char action[16]{};
        if (!trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action)) return bad(resp, "action");
        int64_t acct = 0, name = 0, qty = 0;
        if (!trading_ops::key_i64(req.body, req.body_len, "acct", acct) || acct <= 0) return bad(resp, "acct");
        if (!trading_ops::key_i64(req.body, req.body_len, "name", name) || name <= 0) return bad(resp, "name");
        const uint32_t a = static_cast<uint32_t>(acct);
        const uint32_t n = static_cast<uint32_t>(name);
        if (std::strcmp(action, "clear") == 0) {
            int w = 0;
            for (int i = 0; i < borrow_n_; ++i) {
                if (borrow_[i].acct == a && borrow_[i].name == n) continue;
                borrow_[w++] = borrow_[i];
            }
            borrow_n_ = w;
            save_borrow();
            return ok_json(resp);
        }
        if (std::strcmp(action, "set") != 0) return fail(resp, "unknown action");
        if (!trading_ops::key_i64(req.body, req.body_len, "qty", qty) || qty < 0) return bad(resp, "qty");
        for (int i = 0; i < borrow_n_; ++i) {
            if (borrow_[i].acct == a && borrow_[i].name == n) {
                borrow_[i].qty = qty;
                borrow_[i].source = 2;
                save_borrow();
                return ok_json(resp);
            }
        }
        if (borrow_n_ >= kBorrowCap) return fail(resp, "borrow book full");
        borrow_[borrow_n_].acct = a;
        borrow_[borrow_n_].name = n;
        borrow_[borrow_n_].qty = qty;
        borrow_[borrow_n_].source = 2;
        ++borrow_n_;
        save_borrow();
        return ok_json(resp);
    }

    bool ok_json(pitlane::HttpResp& resp) noexcept {
        static const char kOk[] = "{\"code\":0,\"msg\":\"ok\"}";
        resp.json(200, kOk, sizeof kOk - 1);
        return true;
    }

    bool busy(pitlane::HttpResp& resp) noexcept {
        static const char kBusy[] = "{\"code\":5,\"msg\":\"job queue busy\"}";
        resp.json(503, kBusy, sizeof kBusy - 1);
        return true;
    }

    bool post_md_export(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char src[512]{};
        char out[512]{};
        (void)trading_ops::key_str(req.body, req.body_len, "src", src, sizeof src);
        (void)trading_ops::key_str(req.body, req.body_len, "out", out, sizeof out);
        if (!src[0]) return bad(resp, "src");
        if (!out[0]) {
            const std::size_t n = std::strlen(src);
            if (n > 5 && std::strcmp(src + n - 5, ".plmd") == 0) {
                std::snprintf(out, sizeof out, "%.*s.csv", static_cast<int>(n - 5), src);
            } else {
                return bad(resp, "out");
            }
        }
        char fmt[16]{};
        (void)trading_ops::key_str(req.body, req.body_len, "format", fmt, sizeof fmt);
        int fmt_code = 0;
        if (std::strcmp(fmt, "parquet") == 0) fmt_code = 2;
        else if (std::strcmp(fmt, "csv") == 0) fmt_code = 1;
        else if (fmt[0] && std::strcmp(fmt, "auto") != 0) return bad(resp, "format");
        pitlane::MdExportStats st{};
        char err[192]{};
        if (!pitlane::md_export_format(src, out, fmt_code, st, err, sizeof err)) return bad(resp, err[0] ? err : "export");
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"files\":%d,\"instruments\":%d,\"rows\":%d,\"prints\":%d,"
              "\"skipped\":%d,\"out\":\"%s\"}",
              st.files, st.instruments, st.rows, st.prints, st.skipped, out);
        json_len_ = o.n;
        resp.json(200, json_, static_cast<uint32_t>(json_len_));
        return true;
    }

    bool post_research(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {        trading_jobs::JobReq jr{};
        jr.kind = 1;
        (void)trading_ops::key_str(req.body, req.body_len, "tape", jr.tape, sizeof jr.tape);
        int64_t name = 0;
        if (trading_ops::key_i64(req.body, req.body_len, "name", name)) jr.name = static_cast<uint32_t>(name);
        if (!jr.tape[0]) std::snprintf(jr.tape, sizeof jr.tape, "%.*s", static_cast<int>(sizeof jr.tape) - 1, tape_path_);
        if (jr.tape[0]) {
            char resolved[512]{};
            if (!resolve_tape_path(jr.tape, resolved, sizeof resolved)) return tape_not_found(resp);
            std::snprintf(jr.tape, sizeof jr.tape, "%s", resolved);
        }
        if (!jobs_.submit(jr)) return busy(resp);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"queued\",\"id\":%llu,\"param_hash\":%u,\"state\":\"queued\"}",
              static_cast<unsigned long long>(jr.id), jr.param_hash);
        json_len_ = o.n;
        resp.json(202, json_, static_cast<uint32_t>(json_len_));
        return true;
    }

    bool post_backtest(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        trading_jobs::JobReq jr{};
        jr.kind = 2;
        (void)trading_ops::key_str(req.body, req.body_len, "tape", jr.tape, sizeof jr.tape);
        int64_t v = 0;
        if (trading_ops::key_i64(req.body, req.body_len, "name", v)) jr.name = static_cast<uint32_t>(v);
        if (trading_ops::key_i64(req.body, req.body_len, "kind", v)) jr.factor_kind = static_cast<uint8_t>(v);
        if (trading_ops::key_i64(req.body, req.body_len, "window", v)) jr.window = static_cast<uint16_t>(v);
        if (trading_ops::key_i64(req.body, req.body_len, "sign", v)) jr.sign = static_cast<int8_t>(v);
        if (trading_ops::key_i64(req.body, req.body_len, "threshold_ppm", v)) jr.threshold_ppm = v;
        if (trading_ops::key_i64(req.body, req.body_len, "qty", v)) jr.qty = v;
        if (trading_ops::key_i64(req.body, req.body_len, "fee_ppm", v)) jr.fee_ppm = v;
        if (trading_ops::key_i64(req.body, req.body_len, "cash", v)) jr.cash = v;
        int64_t mode = 0;
        if (trading_ops::key_i64(req.body, req.body_len, "mode", v)) mode = v;
        if (mode == 1) jr.kind = 3;
        else if (mode == 2) jr.kind = 4;
        if (trading_ops::key_i64(req.body, req.body_len, "exec_mode", v)) jr.exec_mode = static_cast<uint8_t>(v);
        if (trading_ops::key_i64(req.body, req.body_len, "exec_bars", v)) jr.exec_bars = static_cast<uint8_t>(v);
        if (trading_ops::key_i64(req.body, req.body_len, "rebalance_bars", v))
            jr.rebalance_bars = static_cast<int32_t>(v);
        if (trading_ops::key_i64(req.body, req.body_len, "buckets", v)) jr.buckets = static_cast<uint8_t>(v);
        if (trading_ops::key_i64(req.body, req.body_len, "rebalance_threshold_ppm", v))
            jr.rebalance_threshold_ppm = v;
        if (trading_ops::key_i64(req.body, req.body_len, "max_spread_ppm", v)) jr.max_spread_ppm = v;
        if (trading_ops::key_i64(req.body, req.body_len, "min_top_qty", v)) jr.min_top_qty = v;
        if (trading_ops::key_i64(req.body, req.body_len, "slippage_ppm", v)) jr.slippage_ppm = v;
        if (trading_ops::key_i64(req.body, req.body_len, "allow_short", v)) jr.allow_short = v != 0 ? 1 : 0;
        if (trading_ops::key_i64(req.body, req.body_len, "skip_locked", v)) jr.skip_locked = v != 0 ? 1 : 0;
        if (trading_ops::key_i64(req.body, req.body_len, "maker_join", v)) jr.maker_join_ticks = v;
        if (trading_ops::key_i64(req.body, req.body_len, "maker_min_edge", v)) jr.maker_min_edge_ticks = v;
        if (trading_ops::key_i64(req.body, req.body_len, "maker_adverse", v)) jr.maker_adverse_ticks = v;
        if (trading_ops::key_i64(req.body, req.body_len, "maker_max_ahead_ppm", v)) jr.maker_max_ahead_ppm = v;
        if (trading_ops::key_i64(req.body, req.body_len, "maker_max_net", v)) jr.maker_max_net = v;
        if (trading_ops::key_i64(req.body, req.body_len, "maker_cooldown_us", v)) jr.maker_cooldown_us = v;
        if (!jr.tape[0]) std::snprintf(jr.tape, sizeof jr.tape, "%.*s", static_cast<int>(sizeof jr.tape) - 1, tape_path_);
        if (jr.tape[0]) {
            char resolved[512]{};
            if (!resolve_tape_path(jr.tape, resolved, sizeof resolved)) return tape_not_found(resp);
            std::snprintf(jr.tape, sizeof jr.tape, "%s", resolved);
        }
        if (jr.kind == 3) {
            if (jr.qty <= 0 || jr.cash <= 0 || jr.maker_join_ticks < 0 || jr.maker_min_edge_ticks < 0 ||
                jr.maker_adverse_ticks < 0 || jr.maker_max_ahead_ppm < 0 || jr.maker_max_net < 0 ||
                jr.maker_cooldown_us < 0) {
                return bad(resp, "maker params");
            }
        } else {
            if (!((jr.factor_kind >= 1 && jr.factor_kind <= 8) || (jr.factor_kind >= 10 && jr.factor_kind <= 13)) ||
                jr.window < 2 || jr.window > 256 ||
                (jr.sign != 1 && jr.sign != -1) || jr.threshold_ppm <= 0 || jr.qty <= 0 || jr.cash <= 0) {
                return bad(resp, "params");
            }
            if (jr.kind == 4) {
                if (jr.exec_mode > 3 || jr.exec_bars < 1 || jr.exec_bars > 32 || jr.rebalance_bars < 1 ||
                    jr.rebalance_bars > 256 || jr.buckets < 1 || jr.buckets > 10 ||
                    static_cast<int>(jr.buckets) > jr.rebalance_bars || jr.rebalance_threshold_ppm < 0 ||
                    jr.max_spread_ppm < 0 || jr.min_top_qty < 0 || jr.slippage_ppm < 0 || jr.slippage_ppm > 100000) {
                    return bad(resp, "portfolio params");
                }
            }
        }
        if (!jobs_.submit(jr)) return busy(resp);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"queued\",\"id\":%llu,\"param_hash\":%u,\"state\":\"queued\"}",
              static_cast<unsigned long long>(jr.id), jr.param_hash);
        json_len_ = o.n;
        resp.json(202, json_, static_cast<uint32_t>(json_len_));
        return true;
    }

    bool post_strategy(const pitlane::HttpReq& req, pitlane::HttpResp& resp, uint8_t env) noexcept {
        char action[16]{};
        char id[24]{};
        if (!trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action) ||
            !trading_ops::key_str(req.body, req.body_len, "id", id, sizeof id)) {
            return bad(resp, "action/id");
        }
        if (!id[0]) return bad(resp, "id");
        pitlane::StratCmd c{};
        c.env = env;
        std::snprintf(c.id, sizeof c.id, "%s", id);
        if (std::strcmp(action, "add") == 0) {
            char acct_tok[24]{};
            int64_t instrument = 0;
            int64_t kind = 0;
            int64_t window = 0;
            int64_t sign = 1;
            int64_t thr = 0;
            int64_t qty = 0;
            int64_t cd_ms = 0;
            int64_t instrument_b = 0;
            int64_t ratio_ppm = 1000000;
            if (!trading_ops::key_i64(req.body, req.body_len, "instrument", instrument) ||
                !trading_ops::key_i64(req.body, req.body_len, "kind", kind) ||
                !trading_ops::key_i64(req.body, req.body_len, "window", window) ||
                !trading_ops::key_i64(req.body, req.body_len, "sign", sign) ||
                !trading_ops::key_i64(req.body, req.body_len, "threshold_ppm", thr) ||
                !trading_ops::key_i64(req.body, req.body_len, "qty", qty) ||
                !trading_ops::key_i64(req.body, req.body_len, "cooldown_ms", cd_ms)) {
                return bad(resp, "instrument/kind/window/sign/threshold_ppm/qty/cooldown_ms");
            }
            (void)trading_ops::key_str(req.body, req.body_len, "acct", acct_tok, sizeof acct_tok);
            uint32_t acct = acct_tok[0] ? accs_.resolve(acct_tok) : 0;
            if (acct == 0) {
                for (int i = 0; i < accs_.count(); ++i) {
                    if (accs_.spec(i).env == env) {
                        acct = accs_.spec(i).num;
                        break;
                    }
                }
            }
            if (acct == 0) return bad(resp, "acct");
            (void)trading_ops::key_i64(req.body, req.body_len, "instrument_b", instrument_b);
            (void)trading_ops::key_i64(req.body, req.body_len, "ratio_ppm", ratio_ppm);
            if (instrument <= 0 || !((kind >= 1 && kind <= 8) || (kind >= 10 && kind <= 13) || kind == pitlane::kStratPairKind) || window < 2 ||
                window > 256 || (sign != 1 && sign != -1) || thr <= 0 || qty <= 0 || cd_ms < 0) {
                return bad(resp, "params");
            }
            if (kind == pitlane::kStratPairKind) {
                if (instrument_b <= 0 || instrument_b == instrument || ratio_ppm <= 0) {
                    return bad(resp, "instrument_b/ratio_ppm");
                }
            }
            c.kind = pitlane::kStratCmdAdd;
            std::snprintf(c.spec.id, sizeof c.spec.id, "%s", id);
            c.spec.acct = acct;
            c.spec.instrument = static_cast<uint32_t>(instrument);
            c.spec.instrument_b = static_cast<uint32_t>(instrument_b);
            c.spec.ratio_ppm = ratio_ppm;
            c.spec.kind = static_cast<uint8_t>(kind);
            c.spec.window = static_cast<uint16_t>(window);
            c.spec.sign = static_cast<int8_t>(sign);
            c.spec.threshold_ppm = thr;
            c.spec.qty = qty;
            c.spec.cooldown_us = cd_ms * 1000;
            c.spec.env = env;
        } else if (std::strcmp(action, "remove") == 0) {
            c.kind = pitlane::kStratCmdRemove;
        } else if (std::strcmp(action, "start") == 0) {
            c.kind = pitlane::kStratCmdStart;
        } else if (std::strcmp(action, "stop") == 0) {
            c.kind = pitlane::kStratCmdStop;
        } else if (std::strcmp(action, "pause") == 0) {
            c.kind = pitlane::kStratCmdPause;
        } else if (std::strcmp(action, "resume") == 0) {
            c.kind = pitlane::kStratCmdResume;
        } else {
            return bad(resp, "action");
        }
        if (!strategies_.submit(c)) return busy(resp);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"queued\"}");
        json_len_ = o.n;
        resp.json(202, json_, static_cast<uint32_t>(json_len_));
        return true;
    }

    bool apply_research(pitlane::HttpResp& resp) noexcept {
        trading_jobs::ResearchResult r{};
        if (!jobs_.research(r) || r.state != trading_jobs::kJobDone || r.rows_n <= 0) {
            return bad(resp, "no research result");
        }
        const uint64_t req = jobs_.research_req_id();
        if (req != 0 && r.id != req) return bad(resp, "research still running");
        char path[640]{};
        if (work_dir_[0]) std::snprintf(path, sizeof path, "%s/research.conf", work_dir_);
        else trading_ops::conf_sibling(conf_path_, "research.conf", path, sizeof path);
        pitlane::StudyCfg cfg{};
        cfg.kind = r.best_kind;
        cfg.window = r.best_window;
        cfg.sign = r.best_sign;
        cfg.signal_ppm = r.best_threshold_ppm > 0 ? r.best_threshold_ppm : 1;
        cfg.horizon_bars = r.best_horizon > 0 ? r.best_horizon : 1;
        cfg.samples = r.best_n;
        cfg.ic_ppm = r.best_ic;
        cfg.rank_ic_ppm = r.best_rank_ic;
        cfg.hit_rate_ppm = r.best_hit;
        cfg.turnover_ppm = r.best_turnover;
        cfg.score_ppm = r.best_score;
        if (!pitlane::study_conf_save(path, cfg)) return bad(resp, "cannot write research.conf");
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"applied\",\"path\":\"%s\",\"kind\":%u,\"window\":%u,\"sign\":%d,"
              "\"threshold_ppm\":%lld,\"horizon\":%d}",
              path, static_cast<unsigned>(cfg.kind), static_cast<unsigned>(cfg.window),
              static_cast<int>(cfg.sign), static_cast<long long>(cfg.signal_ppm), cfg.horizon_bars);
        json_len_ = o.n;
        resp.json(200, json_, static_cast<uint32_t>(json_len_));
        return true;
    }

    // A seeded account may reach logout and the password-change action until
    // the first sign-in has replaced its password; every other /api route is
    // refused while the flag is set.
    bool must_change_allowed(const pitlane::HttpReq& req) noexcept {
        if (std::strcmp(req.path, "/api/logout") == 0) return true;
        if (std::strcmp(req.path, "/api/user") != 0 || std::strcmp(req.method, "POST") != 0) return false;
        char action[16]{};
        if (!trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action)) return false;
        return std::strcmp(action, "password") == 0;
    }

    bool allow(const pitlane::OpsSession& s, uint32_t need, pitlane::HttpResp& resp) noexcept {
        if (pitlane::ops_has(s.perms, need)) return true;
        static const char kForbidden[] = "{\"code\":7,\"msg\":\"forbidden\"}";
        resp.json(403, kForbidden, sizeof kForbidden - 1);
        return false;
    }

    bool unauthorized(pitlane::HttpResp& resp) noexcept {
        static const char kNoAuth[] = "{\"code\":6,\"msg\":\"login required\"}";
        resp.json(401, kNoAuth, sizeof kNoAuth - 1);
        resp.header("WWW-Authenticate: Bearer realm=\"pitlane\"\r\n");
        return true;
    }

    bool method_denied(pitlane::HttpResp& resp) noexcept {
        static const char kDeny[] = "{\"code\":1,\"msg\":\"method not allowed\"}";
        resp.json(405, kDeny, sizeof kDeny - 1);
        return true;
    }

    bool do_login(const pitlane::HttpReq& req, pitlane::HttpResp& resp, int64_t now) noexcept {
        char user[32]{}, pass[64]{};
        if (!trading_ops::key_str(req.body, req.body_len, "user", user, sizeof user) ||
            !trading_ops::key_str(req.body, req.body_len, "password", pass, sizeof pass)) {
            return bad(resp, "user/password");
        }
        uint8_t role = 0;
        uint32_t perms = 0;
        if (!users_.verify(user, pass, role, perms)) {
            static const char kBad[] = "{\"code\":6,\"msg\":\"bad credentials\"}";
            resp.json(401, kBad, sizeof kBad - 1);
            return true;
        }
        std::memset(pass, 0, sizeof pass);
        char mode_tok[8]{};
        uint8_t mode = pitlane::kEnvTest;
        if (trading_ops::key_str(req.body, req.body_len, "mode", mode_tok, sizeof mode_tok)) {
            uint8_t parsed = pitlane::kEnvTest;
            if (pitlane::acc_env_from_name(mode_tok, parsed)) mode = parsed;
            else if (std::strcmp(mode_tok, "1") == 0) mode = pitlane::kEnvLive;
        }
        const int uidx = users_.find(user);
        if (uidx < 0) return unauthorized(resp);
        const int slot = sessions_.create(users_.at(uidx), now, nullptr, mode);
        if (slot < 0) {
            static const char kBusy[] = "{\"code\":4,\"msg\":\"session limit\"}";
            resp.json(503, kBusy, sizeof kBusy - 1);
            return true;
        }
        const pitlane::OpsSession& s = sessions_.at(slot);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":0,\"msg\":\"ok\",\"user\":\"%s\",\"role\":\"%s\",\"perms\":%u,\"mode\":\"%s\","
              "\"must_change\":%s,\"token\":\"%s\"}",
              s.user, pitlane::ops_role_name(s.role), static_cast<unsigned>(s.perms),
              pitlane::acc_env_name(s.mode), s.must_change ? "true" : "false", s.token);
        resp.header("Set-Cookie: pitlane_token=");
        std::snprintf(resp.extra + std::strlen(resp.extra), sizeof resp.extra - std::strlen(resp.extra),
                      "%s; Path=/; HttpOnly; SameSite=Strict\r\n", s.token);
        json_len_ = o.n;
        resp.json(200, json_, static_cast<uint32_t>(json_len_));
        return true;
    }

    bool do_user(const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        char action[16]{}, user[32]{}, pass[64]{}, role[16]{};
        if (!trading_ops::key_str(req.body, req.body_len, "action", action, sizeof action) ||
            !trading_ops::key_str(req.body, req.body_len, "user", user, sizeof user)) {
            return bad(resp, "action/user");
        }
        (void)trading_ops::key_str(req.body, req.body_len, "password", pass, sizeof pass);
        (void)trading_ops::key_str(req.body, req.body_len, "role", role, sizeof role);

        const int idx = users_.find(user);
        const bool target_admin = idx >= 0 && users_.at(idx).role == pitlane::kRoleAdmin && users_.at(idx).enabled;
        int admins = 0;
        for (int i = 0; i < users_.count(); ++i) {
            if (users_.at(i).role == pitlane::kRoleAdmin && users_.at(i).enabled) ++admins;
        }
        const bool removes_admin = target_admin && admins <= 1 &&
                                   (std::strcmp(action, "remove") == 0 || std::strcmp(action, "disable") == 0 ||
                                    std::strcmp(action, "role") == 0);
        if (removes_admin) {
            static const char kLast[] = "{\"code\":1,\"msg\":\"cannot change the last admin\"}";
            resp.json(409, kLast, sizeof kLast - 1);
            return true;
        }

        bool ok = false;
        if (std::strcmp(action, "add") == 0) {
            uint8_t r = 0;
            if (!pitlane::ops_role_from_name(role, r)) return bad(resp, "role");
            if (!pitlane::ops_user_name_ok(user)) return fail(resp, "invalid user name");
            if (!pitlane::ops_password_ok(pass)) return fail(resp, "password must be 6-64 characters");
            if (users_.find(user) >= 0) return fail(resp, "user already exists");
            if (users_.count() >= pitlane::OpsUserStore::kMaxUsers) return fail(resp, "too many users");
            ok = users_.add(user, pass, r, true, users_path_);
        } else if (std::strcmp(action, "remove") == 0) {
            ok = users_.remove(user, true, users_path_);
        } else if (std::strcmp(action, "role") == 0) {
            uint8_t r = 0;
            if (!pitlane::ops_role_from_name(role, r)) return bad(resp, "role");
            ok = users_.set_role(user, r, true, users_path_);
        } else if (std::strcmp(action, "password") == 0) {
            if (!pitlane::ops_password_ok(pass)) return fail(resp, "password must be 6-64 characters");
            ok = users_.set_password(user, pass, true, users_path_);
        } else if (std::strcmp(action, "enable") == 0 || std::strcmp(action, "disable") == 0) {
            ok = users_.set_enabled(user, std::strcmp(action, "enable") == 0, true, users_path_);
        } else {
            return bad(resp, "action");
        }
        if (ok) sessions_.drop_user(user);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":%d,\"msg\":\"%s\"}", ok ? 0 : 1, ok ? "ok" : "rejected");
        json_len_ = o.n;
        resp.json(ok ? 200 : 400, json_, static_cast<uint32_t>(json_len_));
        return true;
    }

    bool fail(pitlane::HttpResp& resp, const char* msg) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":1,\"msg\":\"%s\"}", msg);
        resp.json(400, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    bool bad(pitlane::HttpResp& resp, const char* key) noexcept {
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":1,\"msg\":\"missing %s\"}", key);
        resp.json(400, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    // A short human-readable digest of what a command asks for, so the events
    // view shows "direct name=1 qty=2 px=...", not just a kind number.
    static void command_digest(const pitlane::OpsCommand& c, char* out, int cap) noexcept {
        if (!out || cap <= 0) return;
        const char* k = pitlane::ops_kind_name(c.kind);
        switch (static_cast<pitlane::OpsKind>(c.kind)) {
            case pitlane::OpsKind::Direct:
                std::snprintf(out, static_cast<std::size_t>(cap), "%s name=%u %s qty=%lld px=%lld", k,
                              static_cast<unsigned>(c.name), c.side == 1 ? "buy" : "sell",
                              static_cast<long long>(c.qty), static_cast<long long>(c.px));
                break;
            case pitlane::OpsKind::Basket:
                std::snprintf(out, static_cast<std::size_t>(cap), "%s legs=%u", k,
                              static_cast<unsigned>(c.legs));
                break;
            case pitlane::OpsKind::Algo:
                std::snprintf(out, static_cast<std::size_t>(cap), "%s name=%u qty=%lld horizon=%lldms", k,
                              static_cast<unsigned>(c.name), static_cast<long long>(c.qty),
                              static_cast<long long>(c.horizon_us / 1000));
                break;
            case pitlane::OpsKind::RiskLimits:
                std::snprintf(out, static_cast<std::size_t>(cap), "%s", k);
                break;
            case pitlane::OpsKind::GatewayStart:
            case pitlane::OpsKind::GatewayStop:
                std::snprintf(out, static_cast<std::size_t>(cap), "%s %s", k, c.target);
                break;
            case pitlane::OpsKind::AlgoPause:
            case pitlane::OpsKind::AlgoResume:
            case pitlane::OpsKind::AlgoCancel:
            case pitlane::OpsKind::AlgoUpdate:
            case pitlane::OpsKind::CancelOne:
                std::snprintf(out, static_cast<std::size_t>(cap), "%s id=%llu", k,
                              static_cast<unsigned long long>(c.id));
                break;
            default:
                std::snprintf(out, static_cast<std::size_t>(cap), "%s", k);
                break;
        }
    }

    // Who sent which command, keyed by sequence. The audit ring is written by the
    // trading thread, which has no session, so the HTTP thread records the
    // operator and a short request digest here and the events view joins the two
    // by seq. The ring is bounded and the trading thread never reads it.
    static constexpr int kWhoCap = 64;
    struct WhoRow {
        uint64_t seq{0};
        char user[24]{};
        char req[64]{};
        char target[24]{};
    };
    void note_who(uint64_t seq, const char* user, const char* req, const char* target) noexcept {
        WhoRow& r = who_[static_cast<int>(seq % kWhoCap)];
        r.seq = seq;
        std::snprintf(r.user, sizeof r.user, "%s", user ? user : "");
        std::snprintf(r.req, sizeof r.req, "%s", req ? req : "");
        std::snprintf(r.target, sizeof r.target, "%s", target ? target : "");
    }
    const WhoRow* who_of(uint64_t seq) const noexcept {
        const WhoRow& r = who_[static_cast<int>(seq % kWhoCap)];
        return r.seq == seq ? &r : nullptr;
    }

    // A ticket refused by the venue's session ladder. 409 is deliberate: the
    // request was well formed and the operator may retry once the venue opens,
    // so this is a state conflict rather than a bad argument.
    bool session_refused(pitlane::HttpResp& resp, const pitlane::SessionVerdict& v) noexcept {
        char why[96]{};
        (void)v.text(why, sizeof why);
        Out o{json_, kJsonCap, 0};
        o.add("{\"code\":%d,\"msg\":\"session %s\",\"phase\":\"%s\",\"session\":\"%s\","
              "\"next_begin_sec\":%d,\"sec\":%d}",
              static_cast<int>(v.code), why, pitlane::phase_kind_name(v.kind), v.id, v.next_begin_sec,
              v.sec_of_day);
        resp.json(409, json_, static_cast<uint32_t>(o.n));
        return true;
    }

    static bool http_cb(void* user, const pitlane::HttpReq& req, pitlane::HttpResp& resp) noexcept {
        return static_cast<SimOpsImpl*>(user)->handle(req, resp);
    }

    pitlane::OpsUserStore users_{};
    pitlane::OpsSessionStore sessions_{};
    pitlane::SeriesSet series_{};
    pitlane::GatewayRegistry gw_{};
    trading_mp::MpShare* cluster_share_{nullptr};
    trading_mp::ExecLogBoard local_exec_log_{};
    char work_dir_[512]{};
    uint32_t cluster_node_{0};
    uint32_t cluster_nodes_{0};
    char cluster_conf_[512]{};
    std::atomic<uint32_t> conf_seq_{1};
    // A role stamps at least once a second, so five seconds of silence means a
    // stall rather than scheduler jitter. Configured by `role_stale_us`.
    int64_t role_stale_us_{5000000};
    pitlane::AccountRegistry accs_{};
    pitlane::InstrumentRegistry instr_{};
    const pitlane::InstMap* inst_codes_{nullptr};
    const pitlane::InstrumentCatalog* catalog_{nullptr};
    const pitlane::BookSet* ct_books_{nullptr};
    const pitlane::SeatBoard* seat_board_{nullptr};
    pitlane::SubQueue* subs_{nullptr};
    std::atomic<uint32_t> focus_req_{0};
    std::atomic<uint32_t> focus_name_{0};
    pitlane::AlarmBoard alarms_{};
    pitlane::ClearingBook books_[8]{};
    static constexpr int kPkgCap = 16;
    pitlane::PairPackageBook<kPkgCap> packages_{};
    pitlane::CreditBook<8> credit_{};
    pitlane::PreTradeGuard pre_{};
    pitlane::PreLimits pre_limits_{};
    pitlane::ClearingBoard clear_board_[8]{};
    pitlane::ClearTaskBoard<16> clear_tasks_{};
    pitlane::DqQuote dq_rows_[4096]{};
    int64_t clear_report_us_[8]{};
    char clear_pipe_path_[8][640]{};
    static constexpr int kCashQ = 16;
    CashJob cash_q_[kCashQ]{};
    std::atomic<uint32_t> cash_head_{0};
    std::atomic<uint32_t> cash_tail_{0};
    int64_t cash_req_seq_{0};
    std::atomic<int64_t> cash_ack_{0};
    trading_ops::GwHooks hooks_{};
    char users_path_[512]{};
    char gw_path_[512]{};
    char acc_path_[512]{};
    char sys_conf_path_[512]{};
    char instr_path_[512]{};
    char pkg_path_[512]{};
    char credit_path_[512]{};
    char borrow_path_[512]{};
    char risk_path_[512]{};
    struct BorrowRec {
        uint32_t acct{0};
        uint32_t name{0};
        int64_t qty{0};
        uint8_t source{0};
    };
    static constexpr int kBorrowCap = 64;
    BorrowRec borrow_[kBorrowCap]{};
    int borrow_n_{0};
    char tape_path_[512]{};
    bool gw_on_[pitlane::GatewayRegistry::kMaxGateways]{};
    pitlane::OpsChannel<256> ch_{};
    pitlane::StatusBoard<4> board_{};
    pitlane::RiskGuard guard_{};
    pitlane::HttpServer http_{};
    pitlane::ControlPlane cp_{};
    pitlane::OpsPolicy pol_{};
    pitlane::HostSample host_{};
    pitlane::MonitorBoard monitor_{};
    pitlane::RiskHistory<512> risk_hist_{};
    StratHist strat_hist_[kStratHistSlots]{};
    mutable std::atomic_flag strat_hist_lock_ = ATOMIC_FLAG_INIT;
    int64_t last_strat_sample_us_{0};
    pitlane::AppSpec apps_[pitlane::kMaxApps]{};
    char apps_path_[256]{};
    int apps_n_{0};
    uint8_t apps_loaded_{0};
    char file_order_path_[256]{};
    pitlane::FileOrderConf file_order_{};
    pitlane::FileOrderStatus file_order_status_{};
    int64_t last_file_order_us_{0};
    // Monitoring configuration: sites (subsystems and their calendars), per-bucket
    // indicator bands, and account groups. File-backed, re-read on reload.
    // Reference tables the console edits, with the paths they were read from.
    pitlane::BlacklistTable blacklist_{};
    pitlane::ProductTable products_{};
    pitlane::TraderTable traders_{};
    pitlane::RateTable rates_{};
    pitlane::IndicatorTable indicators_{};
    pitlane::RoleTable roles_{};
    pitlane::AppUpdateLog appver_{};
    char bl_path_[256]{};
    char prod_path_[256]{};
    char trader_path_[256]{};
    char rate_path_[256]{};
    char ind_path_[256]{};
    char role_path_[256]{};
    char appver_path_[256]{};
    char accounts_path_[256]{};
    // Per-account pre-trade rules: the file's rows, and the path they came from.
    pitlane::AcctLimitRow acct_rows_[pitlane::kAcctLimitRows]{};
    int acct_n_{0};
    char acct_path_[256]{};
    pitlane::MonitorConf mon_conf_{};
    char mon_path_[256]{};
    char fed_path_[320]{};
    std::vector<trading_ops::FedSystem> fed_systems_;
    std::string fed_resp_buf_;
    char mon_hist_path_[256]{};
    pitlane::BucketHistory hist_{};
    mutable std::atomic_flag mon_lock_ = ATOMIC_FLAG_INIT;
    // Guards the monitoring state (`mon_conf_`, `hist_`, the group rows) between
    // the HTTP thread, which renders and edits it, and the trading thread, which
    // publishes one row per second. The critical section is a few string copies at
    // 1 Hz, so a bounded spin is right; the order path never takes this lock.
    struct MonGuard {
        std::atomic_flag& f;
        explicit MonGuard(std::atomic_flag& flag) noexcept : f(flag) { acquire(); }
        ~MonGuard() { f.clear(std::memory_order_release); }
        MonGuard(const MonGuard&) = delete;
        MonGuard& operator=(const MonGuard&) = delete;

    private:
        void acquire() const noexcept {
            for (int i = 0; i < 200000; ++i) {
                if (!f.test_and_set(std::memory_order_acquire)) return;
                for (volatile int spin = 0; spin < 8; ++spin) {
                }
            }
            // A writer that died holding the flag must not freeze the console. The
            // worst case is one torn read of a monitoring row, which the next beat
            // replaces; trading never depends on it.
            f.clear(std::memory_order_release);
            f.test_and_set(std::memory_order_acquire);
        }
    };
    int64_t site_stale_us_{30000000};
    // Group books are rebuilt once per beat from the PMS and the marks.
    pitlane::GroupRiskBook group_book_{};
    pitlane::GroupView group_rows_[pitlane::kMaxGroups]{};
    int group_n_{0};
    uint32_t group_breach_bits_{0};
    WhoRow who_[kWhoCap]{};    // HTTP thread only
    int64_t risk_limits_[pitlane::kRiskIndicatorCount]{};
    pitlane::HealthSample health_{};
    pitlane::HealthState health_st_{};
    pitlane::HealthLimits health_limits_{};
    uint8_t last_health_level_{0};
    std::atomic<int64_t> last_beat_us_{0};
    std::thread sampler_;
    std::atomic<bool> sampler_stop_{false};
    std::atomic<uint64_t> sample_seq_{0};
    SamplerPost sample_post_{};
    uint64_t sample_seen_{0};
    std::atomic<int> manual_baskets_active_{0};
    std::atomic<int> manual_algos_active_{0};
    int cond_cap_{64};
    int chase_cap_{32};
    CondRec cond_[kCondCap]{};
    ChaseRec chase_[kChaseCap]{};
    AutoSnap auto_snap_{};
    std::atomic<uint64_t> auto_seq_{0};
    int64_t last_auto_us_{0};
    pitlane::FullFlow* flow_{nullptr};
    bool paper_{true};
    int64_t start_us_{0};
    // Per-instrument frame lookups. Filled lazily on the HTTP thread; the hot
    // path never touches it.
    static constexpr int kSessionIdCap = 2048;
    struct SessionId {
        uint32_t name{0};
        char id[24]{};
    };
    struct SessionIds {
        static constexpr int kCap = kSessionIdCap;
        SessionId row[kCap]{};
        int n{0};
        int count() const noexcept { return n; }
        void clear() noexcept { n = 0; }
    };

    pitlane::SessionBook frames_{};
    pitlane::SessionProfileTable custom_sessions_{};
    pitlane::ClosedDays holidays_{};
    pitlane::ClosedDays halfdays_{};
    pitlane::NameSet intraday_{};
    SessionIds session_ids_{};
    char cal_path_[256]{};
    char sess_path_[512]{};
    std::atomic<int32_t> session_day_{0};
    int session_rows_{0};
    uint8_t cal_loaded_{0};
    std::atomic<uint8_t> session_dirty_{1};
    // Trading-thread cache for the manual-book phase callback.
    mutable int64_t phase_clock_sec_{INT64_MIN};
    mutable int32_t phase_ymd_{0};
    mutable int32_t phase_sec_{0};

    int64_t last_risk_us_{0};
    int64_t last_session_us_{0};
    int64_t last_monitor_us_{0};
    int64_t last_snap_us_{0};
    int64_t last_watch_us_{0};
    int64_t last_clear_us_{0};
    int64_t last_ledger_us_{0};
    uint64_t clear_seq_{0};
    pitlane::LedgerFeed ledger_{};
    LedgerPollFn ledger_poll_{nullptr};
    void* ledger_user_{nullptr};
    uint8_t watch_sev_[32]{};
    int64_t peak_equity_{kEquityBase};
    int64_t equity_base_{kEquityBase};
    // Counter-book adoption. The live risk KPIs read the broker's account row
    // and the pretrade position limits start from its position rows.
    bool live_feed_{false};
    bool book_synced_{false};
    bool positions_seeded_{false};
    bool assets_seen_{false};
    uint32_t ledger_ver_{0};
    int64_t live_equity_{0};
    bool live_cash_aligned_{false};
    uint32_t live_asset_acct_[8]{};
    int64_t live_asset_eq_[8]{};
    int live_asset_n_{0};
    int64_t live_realized_{0};
    int64_t live_unrealized_{0};
    int64_t live_fees_{0};
    int64_t live_day_pnl_{0};
    std::atomic<bool> pos_arrived_{false};
    uint64_t snap_seq_{0};
    uint8_t last_risk_code_{0};
    char root_[256]{};
    char bind_[48]{};
    char conf_path_[512]{};
    trading_jobs::JobWorker jobs_{};
    pitlane::StrategyRegistry strategies_{};
    StratRt strat_rt_[pitlane::StrategyRegistry::kMaxStrategies]{};
    char strat_path_[512]{};
    int64_t last_strat_pub_us_{0};
    static constexpr int kAhCap = 16;
    struct AhSpec {
        uint32_t a{0};
        uint32_t h{0};
        int64_t fx{pitlane::kAhPpm};
        int64_t cash{0};
        int64_t bonus{0};
    };
    AhSpec ah_specs_[kAhCap]{};
    int ah_n_{0};
    int64_t ah_prev_[kAhCap]{};
    char ah_path_[512]{};
    pitlane::AhTrack<256> ah_track_{};
    int64_t ah_last_avg_{0};
    char* json_{nullptr};
    int json_len_{0};

    // ---- 运维扩展状态 ---------------------------------------------------
    const pitlane::MarketBoard* market_live_{nullptr};
    const pitlane::HopLedger* md_hops_{nullptr};
    pitlane::HopLedger hops_{};
    static constexpr int kExtraHop = 8;
    char extra_name_[kExtraHop][24]{};
    const pitlane::HopLedger* extra_hops_[kExtraHop]{};
    int n_extra_{0};
    pitlane::PerfBaseline base_{};
    char base_path_[512]{};
    char baseline_rev_[24]{};
    pitlane::SeatRegistry seats_{};
    uint8_t seat_gw_on_[pitlane::SeatRegistry::kSeats + 1]{};
    pitlane::LogIndex logs_{};
    pitlane::Canary canary_{};
    pitlane::CanaryPlan canary_plan_{};
    pitlane::ReplayCtl replay_{};
    pitlane::CycleScale scale_{};
    bool scale_ok_{false};
    int64_t log_alarm_seq_{0};
};

}  // namespace trading_ops
