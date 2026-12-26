// High-performance live trading console on the pitlane kernel. The venue
// adapter is selected by name in the system conf.
// MD callback thread: Quote publish → strategy → Intent → TdClient::insert (IOC).
// Measures local / gate / roundtrip T2T with TSC conversion.

#include "adapters/adapter.hpp"
#include "adapters/registry.hpp"
#include "cluster/config.hpp"
#include "collector/md_export.hpp"
#include "parquet_recorder.hpp"
#include "full_flow.hpp"
#include "mp_roles.hpp"
#include "mp_share.hpp"
#include "mp_supervisor.hpp"
#include "local_gateways.hpp"
#include "ops.hpp"
#include "paper_router.hpp"
#include "research.hpp"
#include "study_conf.hpp"
#include "pitlane/book/venue.hpp"
#include "pitlane/desk/center.hpp"
#include "pitlane/desk/config.hpp"
#include "pitlane/desk/session.hpp"
#include "pitlane/desk/tape_md.hpp"
#include "pitlane/desk/tape_rec.hpp"
#include "pitlane/study/block_tape.hpp"
#include "pitlane/study/mbo_tape.hpp"
#include "pitlane/util/wirelog.hpp"
#include "pitlane/desk/ids.hpp"
#include "pitlane/desk/region.hpp"
#include "pitlane/desk/td_engine.hpp"
#include "pitlane/host/affinity.hpp"
#include "pitlane/time/cycle.hpp"
#include "pitlane/util/spin.hpp"
#include "pitlane/version.hpp"

#include "app/cli.hpp"
#include "app/pipeline.hpp"

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <new>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

using trading_app::ensure_dir;
using trading_app::flow_cash;
using trading_app::kHorizonUs;
using trading_app::kParentGapUs;
using trading_app::kSliceIntervalUs;
using trading_app::kStudyBarUs;
using trading_app::load_study;
using trading_app::run_backtest;
using trading_app::run_paper;
using trading_app::run_paper_flow;
using trading_app::to_ns;
using trading_app::wall_us;
using trading_app::warm_scale;

namespace {


// 客户端与交易程序同目录（pitlane-trading/client）。源码内运行时优先用
// CMake 写入的路径，其次按常见相对位置查找，最后回退到 client。
const char* web_root_default() noexcept {
#ifdef PITLANE_CLIENT_DIR
    if (::access(PITLANE_CLIENT_DIR "/index.html", R_OK) == 0) return PITLANE_CLIENT_DIR;
#endif
    static const char* kCandidates[] = {"client", "../pitlane-trading/client", "../client", "web"};
    for (const char* c : kCandidates) {
        char probe[512];
        std::snprintf(probe, sizeof probe, "%s/index.html", c);
        if (::access(probe, R_OK) == 0) return c;
    }
    return "client";
}

struct T2TSample {
    uint64_t local_ns;
    uint64_t gate_ns;
    uint64_t roundtrip_ns;
};

struct App {
    static constexpr int kSamples = 4096;

    pitlane::StratCfg cfg{};
    pitlane::LiveTd* td{nullptr};
    uint32_t td_acct{0};  // funding account of the primary counter
    // Additional counters in the same process. Intents route by `acct`.
    static constexpr int kMoreTd = 8;
    pitlane::LiveTd* td_more[kMoreTd]{};
    uint32_t td_more_acct[kMoreTd]{};
    int td_more_n{0};
    pitlane::TdEngine td_eng_more[kMoreTd];
    pitlane::Desk* desk{nullptr};
    pitlane::FullFlow* flow{nullptr};
    trading_ops::SimOps* ops{nullptr};
    trading_io::TapeRecorder* rec{nullptr};
    // --record-block: one block tape per subscribed instrument, so the web
    // console's data tab can load the recorded session after the fact.
    static constexpr int kBlockCap = 8;
    pitlane::BlockTapeWriter block[kBlockCap];
    uint32_t block_name[kBlockCap]{};
    int block_n{0};
    std::atomic<bool> block_commit_req{false};
    pitlane::CycleScale scale{};
    pitlane::IdMint mint{1, 1};
    bool full{false};
    bool serve{false};
    bool bench{false};  // --bench-hot: latency measurement only, never with --web

    T2TSample samples[kSamples]{};
    std::atomic<int> n_samples{0};
    std::atomic<int> live{0};
    std::atomic<int64_t> last_order_us{0};
    std::atomic<bool> done{false};
    std::atomic<bool> stop{false};
};

App* g_app = nullptr;
std::atomic<bool> g_stop_flag{false};

void on_sig(int) {
    g_stop_flag.store(true, std::memory_order_release);
    if (g_app) g_app->stop.store(true, std::memory_order_release);
}


void on_accept(void* user, const pitlane::LiveOrder& lo, int64_t now_us, uint64_t roundtrip_ns) {
    auto* app = static_cast<App*>(user);
    if (app->flow) {
        uint64_t c1 = 0;
#ifdef PITLANE_LATENCY_PROBES
        (void)pitlane::cycles_ordered(c1);
#endif
        app->flow->push_ack(lo.tag, c1, lo.gate_ns, now_us);
        return;
    }
    const int i = app->n_samples.fetch_add(1, std::memory_order_relaxed);
    if (i < App::kSamples) {
        app->samples[i] = T2TSample{lo.local_ns, lo.gate_ns, roundtrip_ns};
    }
    app->live.fetch_sub(1, std::memory_order_relaxed);
    if (app->cfg.t2t_samples > 0 && i + 1 >= app->cfg.t2t_samples) {
        app->done.store(true, std::memory_order_release);
        app->stop.store(true, std::memory_order_release);
    }
}

void on_trade_cb(void* user, uint64_t tag, uint32_t, int64_t px, int64_t qty, int64_t now_us) {
    auto* app = static_cast<App*>(user);
    if (app->flow) app->flow->push_trade(tag, px, qty, now_us);
}

void on_done_cb(void* user, uint64_t tag, int64_t filled, int status, int64_t now_us) {
    auto* app = static_cast<App*>(user);
    if (app->flow) app->flow->push_done(tag, filled, status, now_us);
}

void on_reject_cb(void* user, uint64_t tag, int err_id, int64_t now_us) {
    auto* app = static_cast<App*>(user);
    if (app->flow) app->flow->push_reject(tag, err_id, now_us);
}

void live_exec_result(void* user, const pitlane::ExecNote& note, uint8_t phase, int code, const char* msg,
                      int64_t now_us) {
    auto* app = static_cast<App*>(user);
    if (app && app->ops) app->ops->record_exec(note, phase, code, msg, now_us);
}

pitlane::LiveTd* td_for(void* user, uint32_t acct) {
    auto* app = static_cast<App*>(user);
    if (!acct || acct == app->td_acct) return app->td;
    for (int i = 0; i < app->td_more_n; ++i) {
        if (app->td_more_acct[i] == acct) return app->td_more[i];
    }
    return nullptr;
}

// Single-process exercise sink: route by funding account just like intents.
int live_exec(void* user, const pitlane::ExecNote& note) {
    auto* app = static_cast<App*>(user);
    if (!app) return 1;
    pitlane::LiveTd* t = td_for(user, note.acct ? note.acct : app->td_acct);
    return t ? t->exercise(note) : 1;
}

// A process can hold several live counters. The intent carries the funding
// account, so the order goes to the client that logged in with it.
int send_live(void* user, const pitlane::Intent& in) {
    pitlane::LiveTd* td = td_for(user, in.acct);
    if (!td) return 1;
    uint64_t c = 1;
#ifdef PITLANE_LATENCY_PROBES
    if (!pitlane::cycles_ordered(c) || c < 2) c = 1;
#endif
    td->note_t0(in.tag, c, in.stamp_us, 0);
    return td->insert(in);
}

// Withdraws a resting order at the counter that owns it. The flow calls this
// on cancel-all and on the market-watch pull so a GFD day order does not stay
// live.
int cancel_live(void* user, uint64_t tag, uint32_t, uint32_t acct) {
    pitlane::LiveTd* td = td_for(user, acct);
    if (!td) return 1;
    return td->cancel(tag, 0);
}

// Only a connected, trading counter may take new orders. An extra counter that
// is still recovering or was stopped from the console fails closed.
bool gate_live(void* user, uint32_t acct) {
    auto* app = static_cast<App*>(user);
    if (!app->td) return false;
    if (!acct || acct == app->td_acct) return true;
    pitlane::LiveTd* td = td_for(user, acct);
    return td && td->can_trade();
}

// Bridges the ops gateway registry to the live trading client so the web
// console can start and stop it like any other configured gateway.
struct LiveGwCtx {
    pitlane::LiveTd* td{nullptr};
    bool td_on{false};
    // Console auto-start fires while the hub loads gateways, before the
    // clients are bound to the desk. Acknowledge those commands and let the
    // process start its own clients at the normal point.
    bool armed{false};
    char primary_id[24]{};
    struct Extra {
        char id[24]{};
        pitlane::LiveTd* td{nullptr};
        bool on{false};
        bool auto_start{false};
    };
    Extra extra[8]{};
    int n_extra{0};

    Extra* find(const char* id) {
        if (!id) return nullptr;
        for (int i = 0; i < n_extra; ++i) {
            if (std::strcmp(extra[i].id, id) == 0) return &extra[i];
        }
        return nullptr;
    }
};

int live_gw_start(void* user, const char* id) {
    auto* ctx = static_cast<LiveGwCtx*>(user);
    if (!ctx || !ctx->td) return 1;
    if (!ctx->armed) return 0;
    if (id && ctx->primary_id[0] && std::strcmp(ctx->primary_id, id) != 0) {
        if (LiveGwCtx::Extra* e = ctx->find(id)) {
            if (e->on) return 0;
            if (!e->td || !e->td->start()) return 1;
            e->on = true;
            return 0;
        }
    }
    if (ctx->td_on) return 0;
    if (!ctx->td->start()) return 1;
    ctx->td_on = true;
    return 0;
}

int live_gw_stop(void* user, const char* id) {
    auto* ctx = static_cast<LiveGwCtx*>(user);
    if (!ctx || !ctx->td) return 1;
    if (!ctx->armed) return 0;
    if (id && ctx->primary_id[0] && std::strcmp(ctx->primary_id, id) != 0) {
        if (LiveGwCtx::Extra* e = ctx->find(id)) {
            if (!e->on) return 0;
            if (e->td) e->td->stop();
            e->on = false;
            return 0;
        }
    }
    if (!ctx->td_on) return 0;
    ctx->td->stop();
    ctx->td_on = false;
    return 0;
}

void on_tick_hot(void* user, uint32_t name, const pitlane::Quote& q, uint64_t t0_cycles) {
    auto* app = static_cast<App*>(user);
    if (app->rec) (void)app->rec->note(q);
    if (app->block_n > 0) {
        for (int i = 0; i < app->block_n; ++i) {
            if (app->block_name[i] != name) continue;
            pitlane::TapeTick t{};
            t.exch_us = q.exch_us;
            t.local_us = q.local_us;
            t.bid_px = q.bid_px;
            t.ask_px = q.ask_px;
            t.last_px = q.last_px;
            t.bid_qty = q.bid_qty;
            t.ask_qty = q.ask_qty;
            t.last_qty = q.last_qty;
            (void)app->block[i].append(&t, 1);
            break;
        }
        // Publishing from the feed thread keeps every byte touching one writer.
        if (app->block_commit_req.exchange(false, std::memory_order_relaxed)) {
            for (int i = 0; i < app->block_n; ++i) (void)app->block[i].commit();
        }
    }
    if (app->stop.load(std::memory_order_relaxed)) return;
    if (app->serve) {
        if (app->flow) app->flow->on_market_tick(name, q);
        return;
    }
    if (app->flow) {
        uint64_t t1 = 0;
#ifdef PITLANE_LATENCY_PROBES
        (void)pitlane::cycles_ordered(t1);
#endif
        app->flow->on_tick(name, q, t0_cycles, t1);
        return;
    }
    // Collection mode: --record without --full taps quotes but sends no orders.
    if (app->rec) return;
    // The direct insert below is the latency-measurement path only. Production
    // live runs returned through FullFlow above and never reach this point.
    if (!app->bench) return;
    if (!app->td || !app->td->ready()) return;
    if (q.bid_px <= 0 || q.ask_px < q.bid_px || q.ask_qty <= 0) return;
    const int64_t spread = q.ask_px - q.bid_px;
    if (spread <= 0 || spread > app->cfg.max_spread_x10000) return;
    if (q.ask_px > app->cfg.buy_px_x10000) return;

    const int64_t now = wall_us();
    int64_t last = app->last_order_us.load(std::memory_order_relaxed);
    if (now - last < app->cfg.min_order_gap_us) return;
    if (!app->last_order_us.compare_exchange_weak(last, now, std::memory_order_relaxed)) return;
    if (app->live.load(std::memory_order_relaxed) >= app->cfg.max_live_orders) return;

    time_t sec = static_cast<time_t>(now / 1000000);
    std::tm tm{};
    localtime_r(&sec, &tm);
    const int sod = tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec;
    const uint64_t tag = app->mint.next(tm.tm_yday, sod);

    pitlane::Intent in{};
    in.tag = tag;
    in.name = name;
    in.acct = 1;
    in.px = q.ask_px;
    in.qty = app->cfg.order_qty;
    in.stamp_us = now;
    in.side = static_cast<uint8_t>(pitlane::Side::Buy);
    in.act = static_cast<uint8_t>(pitlane::Act::Enter);
    in.style = static_cast<uint8_t>(pitlane::Style::Immediate);

    uint64_t t_intent = 0;
    (void)pitlane::cycles_ordered(t_intent);
    const uint64_t local_ns = to_ns(app->scale, t_intent > t0_cycles ? t_intent - t0_cycles : 0);
    app->td->note_t0(tag, t0_cycles, now, local_ns);
    app->live.fetch_add(1, std::memory_order_relaxed);

    // Benchmark only: insert immediately on the MD thread for minimum gate
    // latency. This bypasses OMS/PMS/RMS by design and is never the live path.
    if (app->td->insert(in) != 0) {
        app->live.fetch_sub(1, std::memory_order_relaxed);
    }
}


void summarize(App& app) {
    const int n = app.n_samples.load(std::memory_order_acquire);
    const int use = n < app.cfg.t2t_samples || app.cfg.t2t_samples <= 0 ? n : app.cfg.t2t_samples;
    if (use <= 0) {
        std::printf("no T2T samples\n");
        return;
    }
    uint64_t local[App::kSamples];
    uint64_t gate[App::kSamples];
    uint64_t rt[App::kSamples];
    int nl = 0, ng = 0, nr = 0;
    for (int i = 0; i < use && i < App::kSamples; ++i) {
        if (app.samples[i].local_ns) local[nl++] = app.samples[i].local_ns;
        if (app.samples[i].gate_ns) gate[ng++] = app.samples[i].gate_ns;
        if (app.samples[i].roundtrip_ns) rt[nr++] = app.samples[i].roundtrip_ns;
    }
    auto sortn = [](uint64_t* a, int n) {
        for (int i = 1; i < n; ++i) {
            uint64_t v = a[i];
            int j = i;
            while (j > 0 && a[j - 1] > v) {
                a[j] = a[j - 1];
                --j;
            }
            a[j] = v;
        }
    };
    auto pct = [&](uint64_t* a, int n, int p) -> uint64_t {
        if (n <= 0) return 0;
        sortn(a, n);
        return a[(n - 1) * p / 100];
    };
    std::printf("\n=== pitlane %s trading T2T (hot MD→insert) ===\n", pitlane::kVersion);
    std::printf("samples=%d\n", use);
    if (nl)
        std::printf("local_path_ns p50=%llu p99=%llu\n", static_cast<unsigned long long>(pct(local, nl, 50)),
                    static_cast<unsigned long long>(pct(local, nl, 99)));
    if (ng)
        std::printf("gate_path_ns  p50=%llu p99=%llu\n", static_cast<unsigned long long>(pct(gate, ng, 50)),
                    static_cast<unsigned long long>(pct(gate, ng, 99)));
    if (nr)
        std::printf("roundtrip_ns  p50=%llu p99=%llu\n", static_cast<unsigned long long>(pct(rt, nr, 50)),
                    static_cast<unsigned long long>(pct(rt, nr, 99)));
    std::printf("============================================\n");
}

} // namespace

int main(int argc, char** argv) {
    // CLI parsing lives in app/cli.cpp; option names, defaults, and the
    // "last positional argument is the conf" rule are unchanged.
    trading_app::Options opt;
    trading_app::parse_args(argc, argv, opt);
    // A role that restarts itself after a config edit re-executes with the
    // original argv, so the launcher's exact command line is kept.
    trading_mp::role_set_argv(argc, argv);
    auto& conf_path = opt.conf_path;
    auto& tape_path = opt.tape_path;
    auto& mbo_feed = opt.mbo_feed;
    auto& mbo_feed_alt = opt.mbo_feed_alt;
    auto& mbo_snapshot = opt.mbo_snapshot;
    auto& mbo_venue = opt.mbo_venue;
    auto& mbo_tick = opt.mbo_tick;
    auto& mbo_slots = opt.mbo_slots;
    auto& record_path = opt.record_path;
    auto& record_block_path = opt.record_block_path;
    auto& record_mbo_path = opt.record_mbo_path;
    trading_app::MakerOpts maker{};
    maker.on = opt.maker;
    maker.qty = opt.maker_qty;
    maker.join_ticks = opt.maker_join;
    maker.min_edge_ticks = opt.maker_min_edge;
    maker.adverse_ticks = opt.maker_adverse;
    maker.max_ahead_ppm = opt.maker_max_ahead_ppm;
    maker.max_net = opt.maker_max_net;
    maker.cooldown_us = opt.maker_cooldown_us;
    if (maker.on && !opt.backtest) {
        std::fprintf(stderr, "--maker needs --backtest\n");
        return 2;
    }
    trading_app::PortfolioOpts portfolio{};
    portfolio.on = opt.portfolio;
    portfolio.exec_mode = static_cast<uint8_t>(opt.exec_mode);
    portfolio.exec_bars = static_cast<uint8_t>(opt.exec_bars);
    portfolio.rebalance_bars = static_cast<int32_t>(opt.rebalance_bars);
    portfolio.buckets = static_cast<uint8_t>(opt.buckets);
    portfolio.rebalance_threshold_ppm = opt.rebalance_threshold_ppm;
    portfolio.max_spread_ppm = opt.max_spread_ppm;
    portfolio.min_top_qty = opt.min_top_qty;
    portfolio.slippage_ppm = opt.slippage_ppm;
    portfolio.allow_short = opt.allow_short != 0 ? 1 : 0;
    portfolio.skip_locked = opt.skip_locked != 0 ? 1 : 0;
    auto& study_path = opt.study_path;
    auto& out_path = opt.out_path;
    auto& web_root = opt.web_root;
    auto& ops_conf = opt.ops_conf;
    auto& web_bind = opt.web_bind;
    auto& name_filter = opt.name_filter;
    auto& web_port = opt.web_port;
    auto& full = opt.full;
    auto& serve = opt.serve;
    auto& bench = opt.bench;
    auto& backtest = opt.backtest;
    auto& research = opt.research;
    auto& mp = opt.mp;
    auto& restart = opt.restart;
    auto& reset_desk = opt.reset_desk;
    auto& role = opt.role;
    auto& role_seat = opt.role_seat;
    auto& role_acct = opt.role_acct;
    auto& role_qty = opt.role_qty;
    auto& role_gw = opt.role_gw;
    auto& role_adapter_conf = opt.role_adapter_conf;
    auto& role_cmd_seq = opt.role_cmd_seq;
    auto& cluster_conf = opt.cluster_conf;
    auto& md_export_src = opt.md_export_src;
    auto& convert_src = opt.convert_src;
    auto& tape_format = opt.format;

    if (!web_root) web_root = web_root_default();

    if (opt.data_catalog_dir) return trading_app::run_data_catalog(opt.data_catalog_dir);
    if (convert_src) return trading_app::run_convert(convert_src, out_path, tape_format, name_filter);
    if (md_export_src) return trading_app::run_md_export(md_export_src, out_path, tape_format);
    

    pitlane::Account acct{};
    pitlane::StratCfg strat{};
    std::string err;
    if (!pitlane::load_account_conf(conf_path, acct, strat, err)) {
        std::fprintf(stderr, "load conf %s: %s\n", conf_path, err.c_str());
        trading_app::print_usage();
        return 2;
    }
    pitlane::apply_account_env(acct);
    pitlane::resolve_runtime_paths(acct);
    // The console edits the conf by the path the owning process reports. A
    // relative path would resolve against a different directory there, so the
    // published path is absolute whenever the file exists.
    char conf_abs[4096]{};
    const char* sys_conf = conf_path;
    if (conf_path && conf_path[0] && ::realpath(conf_path, conf_abs)) sys_conf = conf_abs;

    pitlane::PitConf pit{};
    pitlane::VenueCfg vc{};
    if (pitlane::conf_load(conf_path, pit)) vc = pitlane::conf_venue_cfg(pit);

    // Multi-process host. Either this process is one role, or it is the
    // supervisor that forks one process per role. Both need a live conf.
    if (role || mp) {
        if (strat.paper && !role) {
            std::fprintf(stderr, "--mp needs a live conf (paper = 0); run one --role at a time for a paper cluster\n");
            return 2;
        }
        // The historical single-pair --mp desk is gone: the direct multi-gateway
        // topology (gateway_processes = 1) and the consensus cluster cover every
        // supported multiprocess layout, including runtime gateway onboarding.
        if (!role && strat.gateway_processes == 0) {
            std::fprintf(stderr,
                         "--mp runs the direct multi-gateway host; set gateway_processes = 1 in the conf\n");
            return 2;
        }
        if (backtest || research || bench) {
            std::fprintf(stderr, "--mp and --role cannot run backtest/research/bench\n");
            return 2;
        }
        const std::string role_name = role ? role : "";
        if (role && role_name != "md" && role_name != "engine" && role_name != "td" && role_name != "strat" &&
            role_name != "signal" && role_name != "collector" && role_name != "collector-host" &&
            role_name != "app-host") {
            std::fprintf(stderr,
                         "--role must be md, engine, td, strat, signal, collector, collector-host, or app-host\n");
            return 2;
        }
        if (role_name == "strat" &&
            (role_seat < 0 || role_seat >= static_cast<int>(pitlane::kMaxStrategySeats))) {
            std::fprintf(stderr, "--seat must be 0..%u for --role strat\n",
                         pitlane::kMaxStrategySeats - 1u);
            return 2;
        }
        if (!ensure_dir(acct.work_dir.c_str()) || !ensure_dir(acct.flow_md_dir.c_str()) ||
            !ensure_dir(acct.flow_td_dir.c_str())) {
            std::fprintf(stderr, "mkdir work/flow failed under %s\n", acct.work_dir.c_str());
            return 2;
        }

        // Reader masks. Co-located roles keep the in-process bits; a host that
        // marked a peer remote publishes to the relay reader instead.
        uint64_t engine_order_mask = 1ull << pitlane::kGateReader;
        uint64_t td_report_mask = 1ull << pitlane::kStratReader;
        uint64_t md_quote_mask = 1ull << pitlane::kStratReader;
        // True when an out-of-process strategy writes the intent ring. The
        // engine then stops trading on its own signals, drains intents, and
        // mirrors reports back to the strategy.
        bool engine_read_intents = strat.strategy_remote != 0;
        bool engine_leader_gate = false;
        bool engine_distributed = false;
        uint32_t cluster_account = 0;
        const char* cluster_gateways = nullptr;
        int cluster_node = 0;
        int cluster_nodes = 0;
        // Engine and trading gateway share this host (and therefore the quote
        // ring). A distributed td reads quotes through the relay instead.
        bool co_located_roles = true;
        if (cluster_conf) {
            trading_cluster::ClusterCfg cluster{};
            if (!trading_cluster::cluster_conf_load(cluster_conf, cluster, err)) {
                std::fprintf(stderr, "load cluster conf %s: %s\n", cluster_conf, err.c_str());
                return 2;
            }
            engine_order_mask = 0;
            if (cluster.local_td) engine_order_mask |= 1ull << pitlane::kGateReader;
            if (cluster.order_in) engine_order_mask |= 1ull << trading_mp::kRelayReader;
            td_report_mask = 0;
            if (cluster.local_engine) td_report_mask |= 1ull << pitlane::kStratReader;
            if (cluster.report_in) td_report_mask |= 1ull << trading_mp::kRelayReader;
            md_quote_mask = 0;
            if (cluster.local_engine) md_quote_mask |= 1ull << pitlane::kStratReader;
            if (cluster.quote_out) md_quote_mask |= 1ull << trading_mp::kRelayReader;
            // The strategy report mirror is written by the engine and read on
            // the same host; a strategy on a different host than its engine is
            // not a supported deployment in this release.
            if (cluster.local_strat && !cluster.local_engine) {
                std::fprintf(stderr, "--cluster %s must run the strategy beside the engine\n", cluster_conf);
                return 2;
            }
            if (cluster.local_strat) engine_read_intents = true;
            engine_leader_gate = cluster.local_engine && cluster.engine_hosts > 1;
            engine_distributed = cluster.local_engine && !cluster.local_td;
            cluster_account = cluster.account;
            cluster_gateways = cluster.gateways;
            cluster_node = cluster.node;
            cluster_nodes = cluster.nodes;
            co_located_roles = cluster.local_engine && cluster.local_td;
            if (role) {
                const bool empty = (role_name == "engine" && engine_order_mask == 0) ||
                                   (role_name == "td" && td_report_mask == 0) ||
                                   (role_name == "md" && md_quote_mask == 0);
                if (empty) {
                    std::fprintf(stderr, "--cluster %s names no reader for --role %s\n", cluster_conf,
                                 role_name.c_str());
                    return 2;
                }
            }
        }

        if (!cluster_conf && strat.gateway_processes != 0) {
            // The dedicated local host owns the desk and bridges gateway shard
            // lanes. The engine skips the single-counter hold path and seeds
            // every live account from accounts.conf; gateway gate rows decide
            // which account may trade at any moment.
            engine_distributed = true;
            engine_read_intents = strat.strategy_remote != 0;
        }

        if (role) {
            // The collector host needs neither a counter session nor a desk; it
            // spawns one collector process per gateways.conf row on this host.
            // The app host owns every `exec=` row in apps.conf on this machine. It
            // needs no counter session and no desk: it only turns the console's
            // start/stop into a child process.
            if (role_name == "app-host") {
                char apps_path[600];
                trading_ops::conf_sibling(ops_conf ? ops_conf : "run/ops.conf", "apps.conf", apps_path,
                                          sizeof apps_path);
                g_stop_flag.store(false, std::memory_order_release);
                std::signal(SIGINT, on_sig);
                std::signal(SIGTERM, on_sig);
                return trading_mp::run_app_host_role(acct, apps_path, &g_stop_flag);
            }
            if (role_name == "collector-host") {
                char gw_path[600];
                trading_ops::conf_sibling(ops_conf ? ops_conf : "run/ops.conf", "gateways.conf", gw_path,
                                          sizeof gw_path);
                g_stop_flag.store(false, std::memory_order_release);
                std::signal(SIGINT, on_sig);
                std::signal(SIGTERM, on_sig);
                return trading_mp::run_collector_host_role(acct, conf_path, gw_path, &g_stop_flag);
            }
            pitlane::trading::AdapterCfg acfg{};
            char adapter[32]{};
            char adapter_conf[512]{};
            int local_gw_index = -1;
            uint8_t local_gw_kind = 0;
            uint32_t local_gw_acct = 0;
            const bool local_gw_role = role_gw && role_gw[0] &&
                                       (std::strcmp(role_name.c_str(), "md") == 0 ||
                                        std::strcmp(role_name.c_str(), "td") == 0);
            if (local_gw_role) {
                if (!trading_mp::load_gateway_role_context(acct, conf_path, ops_conf, role_gw, acct, adapter,
                                                           sizeof adapter, adapter_conf, sizeof adapter_conf, acfg,
                                                           local_gw_index, local_gw_kind, local_gw_acct, err)) {
                    std::fprintf(stderr, "gateway role %s: %s\n", role_gw, err.c_str());
                    return 2;
                }
                if (local_gw_kind != (std::strcmp(role_name.c_str(), "md") == 0 ? pitlane::kGwMd : pitlane::kGwTd)) {
                    std::fprintf(stderr, "gateway role --role %s does not match gateways.conf kind for %s\n",
                                 role_name.c_str(), role_gw);
                    return 2;
                }
                if (!ensure_dir(acct.flow_md_dir.c_str()) || !ensure_dir(acct.flow_td_dir.c_str())) {
                    std::fprintf(stderr, "mkdir flow dirs failed for gateway %s\n", role_gw);
                    return 2;
                }
                if (acct.instruments.empty()) {
                    std::fprintf(stderr, "gateway %s has no instruments bound (check instruments.conf gw=)\n",
                                 role_gw);
                    return 2;
                }
            } else if (role_name != "engine" && role_name != "strat" && role_name != "signal") {
                pitlane::trading::adapter_read_conf(conf_path, adapter, sizeof adapter, adapter_conf,
                                                    sizeof adapter_conf);
                if (!pitlane::trading::adapter_supported(adapter)) {
                    std::fprintf(stderr, "adapter %s is not built in (available: %s)\n",
                                 adapter[0] ? adapter : "(none)", pitlane::trading::adapter_names());
                    return 2;
                }
                if (!adapter_conf[0])
                    pitlane::trading::adapter_conf_default(conf_path, adapter, adapter_conf, sizeof adapter_conf);
                if (role_adapter_conf && role_adapter_conf[0])
                    std::snprintf(adapter_conf, sizeof adapter_conf, "%s", role_adapter_conf);
                if (!pitlane::trading::adapter_conf_common(adapter, adapter_conf, acfg, err)) {
                    std::fprintf(stderr, "adapter %s conf %s: %s\n", adapter, adapter_conf, err.c_str());
                    return 2;
                }
                if (acct.instruments.empty()) {
                    std::fprintf(stderr, "need instruments\n");
                    return 2;
                }
            }

            // 采集器只用适配器行情：不打开 desk、不挂共享块、不写任何交易环。
            if (role_name == "collector") {
                g_stop_flag.store(false, std::memory_order_release);
                std::signal(SIGINT, on_sig);
                std::signal(SIGTERM, on_sig);
                // A host-assigned id is this process's identity: it names the
                // gateway row and the per-collector tape subdirectory.
                pitlane::PitConf cconf = pit;
                if (role_gw && role_gw[0]) {
                    std::snprintf(cconf.collector_gateway, sizeof cconf.collector_gateway, "%s", role_gw);
                    std::snprintf(cconf.collector_name, sizeof cconf.collector_name, "%s", role_gw);
                }
                return trading_mp::run_collector_role(acct, acfg, cconf, adapter, adapter_conf, role_cmd_seq,
                                                     sys_conf, &g_stop_flag);
            }

            // A co-located paper gateway also reads the quote ring, so it gets
            // its own reader bit and the md publisher must address both bits.
            // A distributed paper td reads quotes through the relay instead.
            const bool co_located_paper =
                co_located_roles && pitlane::trading::adapter_virtual(adapter);
            if (role_name == "md" && co_located_paper)
                md_quote_mask |= 1ull << pitlane::kPaperReader;
            // A dedicated signal process reads the same quote ring. It is a
            // separate reader bit so stopping it never holds back the strategy.
            const bool signal_host = strat.signal_role != 0 || strat.strategy_signal != 0;
            if (role_name == "md" && signal_host) md_quote_mask |= 1ull << pitlane::kSignalReader;
            const unsigned td_quote_reader =
                co_located_paper ? pitlane::kPaperReader : pitlane::kLoopReader;

            if (role_name == "strat" && acct.instruments.empty()) {
                std::fprintf(stderr, "strategy process needs instruments\n");
                return 2;
            }
            if (role_name == "signal" && acct.instruments.empty()) {
                std::fprintf(stderr, "signal process needs instruments\n");
                return 2;
            }

            char share_path[600];
            std::snprintf(share_path, sizeof share_path, "%s/mp_share.bin", acct.work_dir.c_str());
            pitlane::MapInfo map{};
            pitlane::Desk* desk = trading_mp::desk_open(acct.desk_path.c_str(), reset_desk, &map, &pit);
            if (!desk) {
                std::fprintf(stderr, "desk %s version mismatch; rerun with --reset-desk\n", acct.desk_path.c_str());
                return 1;
            }
            if (role_name == "strat" && static_cast<uint32_t>(role_seat) >= desk->seat_count) {
                std::fprintf(stderr, "--seat %d outside configured strategy_seats=%u\n", role_seat,
                             desk->seat_count);
                return 2;
            }
            pitlane::MapInfo share_map{};
            trading_mp::MpShare* share = trading_mp::mp_share_open(share_path, true, &share_map);
            if (!share) {
                std::fprintf(stderr, "share %s open failed\n", share_path);
                pitlane::map_release(&map);
                return 1;
            }
            g_stop_flag.store(false, std::memory_order_release);
            std::signal(SIGINT, on_sig);
            std::signal(SIGTERM, on_sig);
            share->cluster_node.store(static_cast<uint32_t>(cluster_node), std::memory_order_relaxed);

            const char* role_gw_list = local_gw_role ? role_gw : cluster_gateways;
            int rc = 0;
            // The per-gateway shard lanes belong to the single-host direct
            // topology only. A cluster role always exchanges traffic over the
            // desk rings so the local consensus daemon can bridge them.
            const bool direct_shard_topo = !cluster_conf && strat.gateway_processes != 0;
            if (role_name == "md") {
                trading_mp::MdShard* shard =
                    direct_shard_topo && local_gw_index >= 0 ? &share->md_slots[local_gw_index] : nullptr;
                if (pitlane::trading::adapter_virtual(adapter)) {
                    rc = trading_mp::run_tape_md_role(acct, desk, share, md_quote_mask, role_gw_list,
                                                      cluster_node, ops_conf, sys_conf, &g_stop_flag, shard);
                } else {
                    rc = trading_mp::run_md_role(acct, adapter, adapter_conf, desk, share, record_path,
                                                 record_mbo_path, md_quote_mask, role_gw_list, cluster_node,
                                                 ops_conf, sys_conf, &g_stop_flag, shard);
                }
            } else if (role_name == "td") {
                trading_mp::TdShard* shard =
                    direct_shard_topo && local_gw_index >= 0 ? &share->td_slots[local_gw_index] : nullptr;
                rc = trading_mp::run_td_multi_role(acct, acfg, adapter, adapter_conf, vc,
                                                   pitlane::conf_paper_caps(pit), desk, share, td_report_mask,
                                                   td_quote_reader, role_gw_list, cluster_node, ops_conf, sys_conf,
                                                   &g_stop_flag, shard);
            } else if (role_name == "strat") {
                const uint32_t strat_acct =
                    cluster_account ? cluster_account : static_cast<uint32_t>(acfg.acct > 0 ? acfg.acct : 1);
                pitlane::StratCfg role_strat = strat;
                if (role_qty > 0) role_strat.strategy_qty = role_qty;
                rc = trading_mp::run_strat_role(acct, role_strat, desk, share,
                                                role_acct ? role_acct : strat_acct, role_seat, &g_stop_flag,
                                                name_filter ? name_filter : 1u);
            } else if (role_name == "signal") {
                rc = trading_mp::run_signal_role(acct, strat, desk, share, sys_conf,
                                                 static_cast<int>(pit.signal_producer_slots), &g_stop_flag,
                                                 cluster_node);
            } else {
                pitlane::FlowCfg fcfg{};
                if (!load_study(study_path, acct, fcfg)) {
                    rc = 2;
                } else {
                    fcfg.mbo_slots = static_cast<int>(pit.mbo_slots);
                    fcfg.venue_hub_venues = static_cast<int>(pit.venue_hub_venues);
                    fcfg.venue_hub_ticks = static_cast<int>(pit.venue_hub_ticks);
                    fcfg.venue_hub_orders = static_cast<int>(pit.venue_hub_orders);
                    fcfg.venue_hub_levels = static_cast<int>(pit.venue_hub_levels);
                    fcfg.venue_hub_depth = static_cast<int>(pit.venue_hub_depth);
                    const uint32_t engine_acct =
                        cluster_account ? cluster_account : static_cast<uint32_t>(acfg.acct > 0 ? acfg.acct : 1);
                    rc = trading_mp::run_engine_role(acct, strat, desk, share, fcfg, engine_acct, web_port,
                                                     web_root, ops_conf, web_bind, engine_order_mask,
                                                     engine_distributed, engine_leader_gate, strat.paper,
                                                     engine_read_intents, strat.strategy_seats, conf_path,
                                                     &g_stop_flag, cluster_node, cluster_nodes, cluster_conf);
                }
            }
            pitlane::map_release(&share_map);
            pitlane::map_release(&map);
            return rc;
        }

        char exe[1024];
        const ssize_t link = ::readlink("/proc/self/exe", exe, sizeof exe - 1);
        if (link > 0) {
            exe[link] = 0;
        } else {
            std::snprintf(exe, sizeof exe, "%s", argv[0]);
        }
        // Fork the collector host whenever this deployment declares collector
        // rows, whatever venue adapter the system conf selects; the host then
        // owns every collector process on this machine.
        bool collector_host = false;
        {
            char gw_path[600];
            trading_ops::conf_sibling(ops_conf ? ops_conf : "run/ops.conf", "gateways.conf", gw_path,
                                      sizeof gw_path);
            pitlane::GatewayRegistry gw;
            if (gw.load(gw_path)) {
                for (int i = 0; i < gw.count(); ++i) {
                    if (gw.spec(i).kind != pitlane::kGwCollector) continue;
                    collector_host = true;
                    break;
                }
            }
        }
        return trading_mp::run_mp_supervisor(argc, argv, exe, acct, reset_desk, restart,
                                             strat.strategy_remote != 0, strat.strategy_seats,
                                             strat.strategy_signal != 0 || strat.signal_role != 0,
                                             collector_host, sys_conf, cluster_node, &pit,
                                             strat.strategy_spawn, ops_conf, strat, conf_path);
    }

    if (research) return trading_app::run_research(acct, tape_path, out_path, name_filter);

    if (bench && (strat.paper || backtest || research)) {
        std::fprintf(stderr, "--bench-hot is a live latency harness; it cannot run paper/backtest/research\n");
        return 2;
    }
    if (!strat.paper && !full && !serve && !bench) {
        std::fprintf(stderr, "live needs --full or --serve; --bench-hot is only for latency measurement\n");
        return 2;
    }
    if (bench && (full || serve)) {
        std::fprintf(stderr, "--bench-hot cannot be combined with --full or --serve\n");
        return 2;
    }
    if (bench && web_port > 0) {
        std::fprintf(stderr, "--bench-hot cannot run the risk-controlled web console\n");
        return 2;
    }

    if (strat.paper) {
        if (serve) {
            std::fprintf(stderr, "--serve needs a live conf\n");
            return 2;
        }
        if (backtest) {
            return run_backtest(acct, strat, vc, tape_path, study_path, record_path, name_filter, maker, portfolio,
                                opt.fee_ppm, web_port > 0, web_port, web_root, ops_conf, web_bind, &pit, sys_conf);
        }
        if (full) {
            pitlane::FlowCfg fcfg{};
            if (!load_study(study_path, acct, fcfg)) return 2;
            if (mbo_feed) std::snprintf(fcfg.mbo_feed, sizeof fcfg.mbo_feed, "%s", mbo_feed);
            if (mbo_feed_alt) std::snprintf(fcfg.mbo_feed_alt, sizeof fcfg.mbo_feed_alt, "%s", mbo_feed_alt);
            if (mbo_snapshot) std::snprintf(fcfg.mbo_snapshot, sizeof fcfg.mbo_snapshot, "%s", mbo_snapshot);
            fcfg.mbo_venue = mbo_venue;
            fcfg.mbo_tick = mbo_tick;
            fcfg.mbo_slots = mbo_slots != 8 ? mbo_slots : static_cast<int>(pit.mbo_slots);
            fcfg.venue_hub_venues = static_cast<int>(pit.venue_hub_venues);
            fcfg.venue_hub_ticks = static_cast<int>(pit.venue_hub_ticks);
            fcfg.venue_hub_orders = static_cast<int>(pit.venue_hub_orders);
            fcfg.venue_hub_levels = static_cast<int>(pit.venue_hub_levels);
            fcfg.venue_hub_depth = static_cast<int>(pit.venue_hub_depth);
            return run_paper_flow(acct, strat, vc, fcfg, record_path, web_port > 0, web_port, web_root, ops_conf,
                                  web_bind, tape_path, &pit, sys_conf);
        }
        if (web_port > 0) std::fprintf(stderr, "--web needs --full, --serve, or --backtest\n");
        std::fprintf(stderr,
                     "paper conf needs --backtest, --full, or --research "
                     "(bare T2T demo is retired; use --backtest for FactorStrategy)\n");
        return 2;
    }
    if (backtest) {
        std::fprintf(stderr, "--backtest needs a paper conf (paper = 1)\n");
        return 2;
    }
    char adapter[32];
    char adapter_conf[512];
    pitlane::trading::adapter_read_conf(conf_path, adapter, sizeof adapter, adapter_conf, sizeof adapter_conf);
    if (!pitlane::trading::adapter_supported(adapter)) {
        std::fprintf(stderr, "adapter %s is not built in (available: %s)\n",
                     adapter[0] ? adapter : "(none)", pitlane::trading::adapter_names());
        return 2;
    }
    if (!adapter_conf[0]) pitlane::trading::adapter_conf_default(conf_path, adapter, adapter_conf, sizeof adapter_conf);
    pitlane::trading::AdapterCfg acfg{};
    if (!pitlane::trading::adapter_conf_common(adapter, adapter_conf, acfg, err)) {
        std::fprintf(stderr, "adapter %s conf %s: %s\n", adapter, adapter_conf, err.c_str());
        return 2;
    }
    if (acct.instruments.empty()) {
        std::fprintf(stderr, "need instruments\n");
        return 2;
    }
    if (!ensure_dir(acct.work_dir.c_str()) || !ensure_dir(acct.flow_md_dir.c_str()) || !ensure_dir(acct.flow_td_dir.c_str())) {
        std::fprintf(stderr, "mkdir work/flow failed under %s\n", acct.work_dir.c_str());
        return 2;
    }

    if (acct.host_cpu >= 0) (void)pitlane::pin_thread(acct.host_cpu);

    // Reuse the desk that is there. --reset-desk is the only way to blank it
    // (and to re-apply [desk] soft capacities); only an operator runs that while
    // no role is attached.
    pitlane::MapInfo map{};
    pitlane::Desk* desk = trading_mp::desk_open(acct.desk_path.c_str(), reset_desk, &map, &pit);
    if (!desk) {
        std::fprintf(stderr, "desk %s version mismatch; rerun with --reset-desk\n", acct.desk_path.c_str());
        return 1;
    }

    App app;
    app.cfg = strat;
    app.desk = desk;
    // Single-process live keeps the counter catalog in static storage (16 MB is
    // too large for the stack); the multi-process host uses mp_share instead.
    static pitlane::InstrumentCatalog live_catalog;
    g_app = &app;
    if (!warm_scale(app.scale)) return 1;

    pitlane::WireLog wlog(acct.log_path.c_str(), 3);
    wlog.log(2, pitlane::lit("live start investor="), acfg.account.c_str(), pitlane::lit(" adapter="),
             adapter, pitlane::lit(" work="), acct.work_dir.c_str());

    std::string aerr;
    auto md_owner = pitlane::trading::adapter_make_md(adapter, adapter_conf, acct, aerr);
    if (!md_owner) {
        std::fprintf(stderr, "market-data gateway: %s\n", aerr.c_str());
        return 2;
    }
    auto td_owner = pitlane::trading::adapter_make_td(adapter, adapter_conf, acct, aerr);
    if (!td_owner) {
        std::fprintf(stderr, "trading gateway: %s\n", aerr.c_str());
        return 2;
    }
    pitlane::LiveMd& md = *md_owner;
    pitlane::LiveTd& td = *td_owner;
    // Selection-driven subscription state for the single-process host: the
    // console queues a code, the role loop below subscribes it, and both the
    // gateway and the console resolve it through the same seat board.
    pitlane::SeatBoard seats;
    pitlane::SubQueue subs;
    md.set_seats(&seats);
    td.set_seats(&seats);
    md.set_log(&wlog);
    td.set_log(&wlog);
    // Report sink only: FullFlow is the sole live order writer in --full/--serve.
    // The engine is intentionally not looped, so it never inserts or cancels.
    pitlane::TdEngine td_eng;
    app.td = &td;
    app.td_acct = static_cast<uint32_t>(acfg.acct > 0 ? acfg.acct : 1);
    app.bench = bench;

    md.bind_desk(desk);
    td_eng.bind_desk(desk);
    td_eng.client = &td;
    td.set_report_sink(&td_eng);
    td.set_scale(&app.scale);
    td.set_accept(on_accept, &app);
    md.set_tick_fn(on_tick_hot, &app);
    md.set_quote_mask(0);
    // Single-process live feeds FullFlow directly through on_tick_hot; no desk
    // quote reader exists, so avoid filling the FanRing and stalling ticks.
    md.set_publish_desk_quotes(false);

    trading_io::TapeRecorder rec;
    if (record_path && !rec.open(record_path)) {
        std::fprintf(stderr, "record: open %s failed\n", record_path);
        return 2;
    }
    app.rec = record_path ? &rec : nullptr;

    if (record_block_path) {
        const size_t ninst = acct.instruments.size();
        for (size_t i = 0; i < ninst && app.block_n < App::kBlockCap; ++i) {
            std::string path(record_block_path);
            if (ninst > 1) {
                const std::string& code = acct.instruments[i];
                const size_t dot = path.rfind('.');
                const size_t slash = path.rfind('/');
                if (!path.empty() && path.back() == '/') {
                    path += code + ".plt";
                } else if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
                    path = path.substr(0, dot) + "-" + code + path.substr(dot);
                } else {
                    path += "-" + code + ".plt";
                }
            }
            const uint32_t name = static_cast<uint32_t>(i + 1);
            if (!app.block[i].open(path.c_str(), name)) {
                std::fprintf(stderr, "record-block: open %s failed\n", path.c_str());
                continue;
            }
            app.block_name[app.block_n] = name;
            ++app.block_n;
            std::printf("[record-block] %s name=%u\n", path.c_str(), static_cast<unsigned>(name));
        }
    }

    pitlane::MboTapeWriter mbo_rec;
    const bool mbo_rec_on = record_mbo_path && mbo_rec.open(record_mbo_path);
    if (record_mbo_path && !mbo_rec_on) {
        std::fprintf(stderr, "record-mbo: open %s failed\n", record_mbo_path);
        return 2;
    }
    if (mbo_rec_on) std::printf("[record-mbo] %s\n", record_mbo_path);

    pitlane::FullFlow flow;
    trading_ops::SimOps* ops = nullptr;
    LiveGwCtx live_gw{};
    live_gw.td = &td;
    if (full || serve) {
        // Extra live counters. One process can log in several trading gateways;
        // each line in gateways.conf names its own adapter conf, so routing by
        // funding account reaches a counter with that account's credentials.
        char opc[512];
        std::snprintf(opc, sizeof opc, "%s", ops_conf && ops_conf[0] ? ops_conf : "run/ops.conf");
        char gpath[512];
        trading_ops::conf_sibling(opc, "gateways.conf", gpath, sizeof gpath);
        pitlane::GatewayRegistry gwr;
        if (gwr.load(gpath)) {
            char apath[512];
            trading_ops::conf_sibling(opc, "accounts.conf", apath, sizeof apath);
            pitlane::AccountRegistry ar;
            const bool have_acc = ar.load(apath);
            for (int gi = 0; gi < gwr.count() && app.td_more_n < App::kMoreTd; ++gi) {
                const pitlane::GwSpec& s = gwr.spec(gi);
                if (s.kind != pitlane::kGwTd || s.env_bit != pitlane::kEnvLive) continue;
                uint32_t num = have_acc ? ar.resolve(s.acct) : 0;
                if (num == 0) num = static_cast<uint32_t>(std::strtoul(s.acct, nullptr, 10));
                if (num == 0) continue;
                if (num == app.td_acct) {
                    std::snprintf(live_gw.primary_id, sizeof live_gw.primary_id, "%s", s.id);
                    continue;
                }
                if (!s.conf[0]) {
                    std::fprintf(stderr, "gateway %s acct %u needs conf=<adapter.conf>\n", s.id,
                                 static_cast<unsigned>(num));
                    continue;
                }
                pitlane::trading::AdapterCfg leg_cfg{};
                std::string err2;
                const char* leg_adapter = s.adapter[0] ? s.adapter : adapter;
                if (!pitlane::trading::adapter_conf_common(leg_adapter, s.conf, leg_cfg, err2)) {
                    std::fprintf(stderr, "gateway %s conf %s: %s\n", s.id, s.conf, err2.c_str());
                    continue;
                }
                leg_cfg.acct = static_cast<int>(num);
                pitlane::Account a2 = acct;
                a2.work_dir = acct.work_dir + "/" + s.id;
                a2.flow_td_dir = acct.flow_td_dir + "/" + s.id;
                a2.log_path = a2.work_dir + "/pitlane.wire";
                if (!ensure_dir(a2.work_dir.c_str()) || !ensure_dir(a2.flow_td_dir.c_str())) {
                    std::fprintf(stderr, "gateway %s mkdir %s failed\n", s.id, a2.work_dir.c_str());
                    continue;
                }
                auto t2_owner = pitlane::trading::adapter_make_td(leg_adapter, s.conf, a2, err2);
                if (!t2_owner) {
                    std::fprintf(stderr, "gateway %s: %s\n", s.id, err2.c_str());
                    continue;
                }
                pitlane::LiveTd* t2 = t2_owner.release();
                const int k = app.td_more_n;
                app.td_more[k] = t2;
                app.td_more_acct[k] = num;
                ++app.td_more_n;
                t2->set_seats(&seats);
                t2->set_log(&wlog);
                t2->set_scale(&app.scale);
                t2->set_accept(on_accept, &app);
                t2->set_trade(on_trade_cb, &app);
                t2->set_done(on_done_cb, &app);
                t2->set_reject(on_reject_cb, &app);
                t2->set_recovery_policy(leg_cfg.recover_cancel_orphans);
                t2->set_recovery_timeout(leg_cfg.recover_timeout_ms);
                t2->set_orphan_grace(leg_cfg.recover_orphan_grace_ms);
                app.td_eng_more[k].bind_desk(desk);
                app.td_eng_more[k].client = t2;
                t2->set_report_sink(&app.td_eng_more[k]);
                std::snprintf(live_gw.extra[live_gw.n_extra].id, 24, "%s", s.id);
                live_gw.extra[live_gw.n_extra].td = t2;
                live_gw.extra[live_gw.n_extra].auto_start = s.auto_start;
                ++live_gw.n_extra;
                std::printf("[live] extra counter gw=%s acct=%u conf=%s\n", s.id,
                            static_cast<unsigned>(num), s.conf);
            }
        }
    }
    if (full || serve) {
        pitlane::FlowCfg fcfg{};
        if (!load_study(study_path, acct, fcfg)) return 2;
        fcfg.strategy_qty = strat.strategy_qty;
        if (mbo_feed) std::snprintf(fcfg.mbo_feed, sizeof fcfg.mbo_feed, "%s", mbo_feed);
        if (mbo_feed_alt) std::snprintf(fcfg.mbo_feed_alt, sizeof fcfg.mbo_feed_alt, "%s", mbo_feed_alt);
        if (mbo_snapshot) std::snprintf(fcfg.mbo_snapshot, sizeof fcfg.mbo_snapshot, "%s", mbo_snapshot);
        fcfg.mbo_venue = mbo_venue;
        fcfg.mbo_tick = mbo_tick;
        fcfg.mbo_slots = mbo_slots != 8 ? mbo_slots : static_cast<int>(pit.mbo_slots);
        fcfg.venue_hub_venues = static_cast<int>(pit.venue_hub_venues);
        fcfg.venue_hub_ticks = static_cast<int>(pit.venue_hub_ticks);
        fcfg.venue_hub_orders = static_cast<int>(pit.venue_hub_orders);
        fcfg.venue_hub_levels = static_cast<int>(pit.venue_hub_levels);
        fcfg.venue_hub_depth = static_cast<int>(pit.venue_hub_depth);
        {
            char opc[512];
            std::snprintf(opc, sizeof opc, "%s", ops_conf && ops_conf[0] ? ops_conf : "run/ops.conf");
            pitlane::OpsPolicy pol{};
            uint16_t dummy_port = 0;
            char dummy_root[256]{}, dummy_bind[64]{};
            (void)trading_ops::load_ops_conf(opc, pol, dummy_port, dummy_root, sizeof dummy_root, dummy_bind,
                                             sizeof dummy_bind);
            flow.set_strategy_breaker(pol.strategy_breaker != 0, pol.strategy_reject_limit, pol.strategy_pause_us);
        }
        if (!flow.open(acct, 1, &wlog, fcfg)) return 1;
        flow.set_signal_desk(desk);
        // Factor orders belong on the strat seat / console FactorStrategy path.
        // Headless --full keeps FullFlow autotrade as an EMS integration host.
        flow.set_autotrade(full && web_port == 0 && !serve);
        flow.set_send(send_live, &app);
        flow.set_cancel(cancel_live, &app);
        flow.set_trade_gate(gate_live, &app);
        flow.set_timing(kParentGapUs, kHorizonUs, kSliceIntervalUs);
        flow.set_capital(strat.capital);
        // The configured cash fallback applies to this process's live account,
        // not only acct 1. Without this, an account such as 2 (sim-live) has a
        // zero fallback and every opening buy is refused before the first
        // counter ledger snapshot arrives (or for the whole headless --full run,
        // which has no console ledger poll).
        const uint32_t primary_acct = static_cast<uint32_t>(acfg.acct > 0 ? acfg.acct : 1);
        flow.set_free_cash(primary_acct, flow_cash(strat));
        for (int i = 0; i < app.td_more_n; ++i) {
            flow.set_free_cash(app.td_more_acct[i], flow_cash(strat));
        }
        app.flow = &flow;
        app.full = full;
        app.serve = serve;
        td.set_trade(on_trade_cb, &app);
        td.set_done(on_done_cb, &app);
        td.set_reject(on_reject_cb, &app);
        if (web_port > 0) {
            trading_ops::GwHooks hooks{};
            hooks.start = live_gw_start;
            hooks.stop = live_gw_stop;
            hooks.user = &live_gw;
            ops = new (std::nothrow) trading_ops::SimOps();
            app.ops = ops;
            if (ops && ops->open(flow, strat.paper, web_port, web_root, ops_conf, web_bind, tape_path, &hooks) &&
                ops->web()) {
                ops->set_work_dir(acct.work_dir.c_str());
                ops->set_system_conf(sys_conf);
                flow.set_ops_gap_us(1000);
                std::printf("[web] ops console http://%s:%u/\n", ops->bind_addr(), static_cast<unsigned>(ops->port()));
            } else if (ops) {
                ops->close();
                delete ops;
                ops = nullptr;
            }
        }
    }

    if (!md.set_up()) {
        if (ops) {
            ops->close();
            delete ops;
        }
        if (full || serve) flow.close();
        return 1;
    }
    td.bind_inst(md.inst());
    for (int i = 0; i < app.td_more_n; ++i) app.td_more[i]->bind_inst(md.inst());
    if (ops) {
        ops->set_market(&md.live(), &md.hops());
        ops->add_proc_hops(live_gw.primary_id[0] ? live_gw.primary_id : "td", &td.hops());
        for (int i = 0; i < live_gw.n_extra; ++i) {
            if (live_gw.extra[i].td)
                ops->add_proc_hops(live_gw.extra[i].id, &live_gw.extra[i].td->hops());
        }
        // The console searches and displays counters by exchange code, and its
        // order ticket shows the depth the gateway already holds per name.
        // Name translation goes through the seat board, which the feed owns;
        // the HTTP thread never scans the live InstMap the callback mutates.
        ops->set_counter_catalog(nullptr, &md.books());
        ops->set_catalog(&live_catalog);
        ops->set_seats(&seats);
        ops->set_subs(&subs);
        td.set_catalog(&live_catalog);
        // The console ledger mirrors the counter: query every few seconds and
        // replace the snapshot from the market-data callback thread.
        td.set_ledger(&trading_ops::SimOps::ledger_cb, ops);
        td.set_ledger_acct(static_cast<uint32_t>(acfg.acct > 0 ? acfg.acct : 1));
        ops->set_account(static_cast<uint32_t>(acfg.acct > 0 ? acfg.acct : 1));
        td.set_instrument_mult(
            [](void* user, uint32_t name) -> int64_t {
                return static_cast<trading_ops::SimOps*>(user)->instrument_mult(name);
            },
            ops);
        for (int i = 0; i < app.td_more_n; ++i) {
            app.td_more[i]->set_ledger(&trading_ops::SimOps::ledger_cb, ops);
            app.td_more[i]->set_ledger_acct(app.td_more_acct[i]);
            app.td_more[i]->set_instrument_mult(
                [](void* user, uint32_t name) -> int64_t {
                    return static_cast<trading_ops::SimOps*>(user)->instrument_mult(name);
                },
                ops);
        }
        ops->set_ledger_poll(
            [](void* user) {
                auto* a = static_cast<App*>(user);
                if (a->td) a->td->query_ledger();
                for (int i = 0; i < a->td_more_n; ++i) a->td_more[i]->query_ledger();
            },
            &app);
        if (!ops->has_account(static_cast<uint32_t>(acfg.acct > 0 ? acfg.acct : 1))) {
            wlog.log(0, pitlane::lit("account "), acfg.acct > 0 ? acfg.acct : 1,
                     pitlane::lit(" is not a funding account in accounts.conf"));
            ops->close();
            delete ops;
            flow.close();
            return 1;
        }
    }
    if (!td.start()) {
        if (ops) {
            ops->close();
            delete ops;
        }
        if (full || serve) flow.close();
        return 1;
    }
    // The process restart is a full restart: the position snapshot is the
    // authority and the gateway never pushes synthetic fills for the gap.
    if (full || serve) {
        td.set_recovery_policy(acfg.recover_cancel_orphans);
        td.set_recovery_timeout(acfg.recover_timeout_ms);
        td.set_orphan_grace(acfg.recover_orphan_grace_ms);
        flow.set_account(static_cast<uint32_t>(acfg.acct > 0 ? acfg.acct : 1));
        flow.set_hold(true);
    }
    live_gw.armed = true;
    live_gw.td_on = true;
    for (int i = 0; i < app.td_more_n; ++i) {
        if (!live_gw.extra[i].auto_start) continue;
        if (app.td_more[i]->start()) {
            live_gw.extra[i].on = true;
        } else {
            wlog.log(0, pitlane::lit("[live] extra counter start failed gw="),
                     live_gw.extra[i].id);
        }
    }
    if (full || serve) {
        flow.set_exec(live_exec, &app);
        td.set_exec_result(live_exec_result, &app);
        for (int i = 0; i < app.td_more_n; ++i) app.td_more[i]->set_exec_result(live_exec_result, &app);
    }
    if (ops) ops->note_direct_gateway(true);
    md.pre_run();

    std::signal(SIGINT, on_sig);
    std::signal(SIGTERM, on_sig);
    timespec wait_t0{};
    clock_gettime(CLOCK_MONOTONIC, &wait_t0);
    std::printf("[trading] pitlane %s adapter=%s investor=%s n_inst=%zu samples=%d work=%s (live IOC%s)\n",
                pitlane::kVersion, adapter, acfg.account.c_str(), acct.instruments.size(), strat.t2t_samples,
                acct.work_dir.c_str(), full ? " full-flow" : serve ? " serve" : bench ? " bench-hot" : "");

    // Busy-wait for completion; no sleep on the wait path beyond cpu_relax bursts.
    uint64_t spins = 0;
    pitlane::BroadcastRing<pitlane::MboNote, pitlane::kMboCap>::Reader mbo_rd = desk->mbo.reader();
    int64_t mbo_local = 0;
    int64_t mbo_commit = 0;
    int64_t ready_wall = 0;
    int64_t last_house = 0;
    bool front_ready_once = false;
    trading_recovery::LiveOrderIndex live_index;
    char live_index_path[600];
    std::snprintf(live_index_path, sizeof live_index_path, "%s/orders.idx", acct.work_dir.c_str());
    bool adopted = false;
    while (!app.stop.load(std::memory_order_acquire)) {
        if (td.failed() || md.failed()) {
            wlog.log(0, pitlane::lit("live stop: broker login failed"));
            app.stop.store(true, std::memory_order_release);
            break;
        }
        // Drain the feed callback boxes first: on_tick_hot pushes the tick into
        // FullFlow before any control-plane work runs in this loop.
        md.loop_task();
        const int64_t now = wall_us();
        pitlane::SubReq sreq{};
        while (subs.pop(sreq)) {
            if (sreq.action == 1) {
                if (!md.request_subscribe(sreq.code)) wlog.log(1, pitlane::lit("subscribe rejected "), sreq.code);
            } else if (sreq.action == 2) {
                if (seats.find_code(sreq.name)[0]) md.set_focus(sreq.name);
            } else if (sreq.action == 3) {
                if (!md.request_unsubscribe_name(sreq.name)) wlog.log(1, pitlane::lit("unsubscribe rejected name="), sreq.name);
            } else if (sreq.action == 4) {
                if (!md.request_unsubscribe(sreq.code)) wlog.log(1, pitlane::lit("unsubscribe rejected "), sreq.code);
            }
        }
        if (last_house == 0 || now - last_house >= 1000) {
            last_house = now;
            md.expire_retired(now);
            if (td.ready()) front_ready_once = true;
            if (full || serve) {
                td.recovery_poll(now);
                td.catalog_poll(now);
            }
            if ((full || serve) && !adopted && td.recovered()) {
                if (!live_index.is_open()) (void)live_index.open(live_index_path, false);
                if (live_index.is_open()) {
                    int n = 0;
                    live_index.each([&](const trading_recovery::LiveOrderRec& r) {
                        if (r.state != static_cast<uint8_t>(trading_recovery::RecState::Working)) return;
                        if (r.tag == 0 || r.filled >= r.qty) return;
                        if (flow.adopt_order(r.acct ? r.acct : 1, r.name, r.tag, r.side, r.px, r.qty, r.filled, 1, now))
                            ++n;
                    });
                    live_index.close();
                    adopted = true;
                    wlog.log(2, pitlane::lit("live adopted working orders="), n);
                    const auto& rs = td.recovery_stats();
                    if (ops && rs.orphans > rs.cancelled) {
                        char msg[96];
                        std::snprintf(msg, sizeof msg, "counter has %d working orders with no local tag",
                                      rs.orphans - rs.cancelled);
                        ops->note_recovery(msg, rs.orphan_alarm, now);
                    }
                } else if (td.recovery_stats().adopted == 0) {
                    adopted = true;
                }
            }
            // Release new orders only once the book is reconciled and, when a
            // console is driving it, the ledger position snapshot is seeded. The
            // multi-process engine applies the same gate.
            if (adopted && flow.held() && (!ops || ops->paper_book() || ops->book_synced())) {
                flow.set_hold(false);
            }
            // The connect deadline guards only the first login. Once the front has
            // been up, a deliberate gateway stop from the console (or a reconnect)
            // must not end the session: the operator can start it again from the
            // web console, and the full-flow harness still needs its bounded run.
            const bool wait_first_login = !front_ready_once || full;
            if (!td.ready() && wait_first_login && strat.connect_timeout_s > 0) {
                timespec mono{};
                clock_gettime(CLOCK_MONOTONIC, &mono);
                if (mono.tv_sec - wait_t0.tv_sec >= strat.connect_timeout_s) {
                    wlog.log(0, pitlane::lit("live stop: front silent for "), strat.connect_timeout_s, pitlane::lit("s"));
                    app.stop.store(true, std::memory_order_release);
                    break;
                }
            }
        }
        if (full) {
            if (td.ready()) {
                if (ready_wall == 0) ready_wall = now;
                app.flow->on_beat(now);
                if (app.flow->complete()) {
                    app.done.store(true, std::memory_order_release);
                    app.stop.store(true, std::memory_order_release);
                } else if (now - ready_wall >= 240000000ll) {
                    app.flow->fail_timeout();
                    app.stop.store(true, std::memory_order_release);
                }
            }
        } else if (serve) {
            // The console keeps beating even while the trading gateway is down.
            // Operators restart it from the web, and those commands only drain
            // on the trading thread; pretrade risk stays closed until the book
            // is reconciled and the feed is fresh again.
            flow.on_beat(now);
        }
        ++spins;
        // Depth notes are broadcast on the desk ring. The bridge records them
        // with both clocks so the file replays through SameSession unchanged.
        if (mbo_rec_on) {
            pitlane::MboNote mn{};
            while (desk->mbo.read(mbo_rd, mn)) {
                const int64_t now = wall_us();
                const int64_t exch = mn.stamp_us > 0 ? mn.stamp_us : now;
                int64_t local = exch > now ? exch : now;
                if (local < mbo_local) local = mbo_local;
                mbo_local = local;
                (void)mbo_rec.append(mn, exch, local);
            }
            const int64_t now = wall_us();
            if (mbo_commit == 0) mbo_commit = now;
            if (now - mbo_commit >= 1000000) {
                (void)mbo_rec.commit();
                mbo_commit = now;
            }
        }
        // Ask the feed thread to publish a new block-tape version about once a
        // second; the writer itself never leaves that thread.
        if (app.block_n > 0 && (spins & 0x3fffffull) == 0)
            app.block_commit_req.store(true, std::memory_order_relaxed);
        pitlane::cpu_relax();
    }

    int rc = 0;
    wlog.flush();
    if (full || serve) {
        if (full) {
            flow.summarize(&wlog);
            rc = flow.pass() ? 0 : 1;
        } else {
            // A gateway the operator stopped on purpose is not a failed run.
            rc = ((front_ready_once || td.ready()) && !td.failed() && !md.failed()) ? 0 : 1;
        }
        if (ops) {
            ops->note_direct_gateway(false);
            ops->close();
            delete ops;
            ops = nullptr;
        }
        flow.close();
    } else {
        rc = (td.ready() && !td.failed() && !md.failed()) ? 0 : 1;
        summarize(app);
    }
    md.request_stop();
    md.post_run();
    td.stop();
    for (int i = 0; i < app.block_n; ++i) {
        (void)app.block[i].commit();
        const unsigned long long rows = static_cast<unsigned long long>(app.block[i].rows());
        (void)app.block[i].close();
        std::printf("[record-block] name=%u rows=%llu\n", static_cast<unsigned>(app.block_name[i]), rows);
    }
    if (mbo_rec_on) {
        (void)mbo_rec.commit();
        const unsigned long long rows = static_cast<unsigned long long>(mbo_rec.rows());
        mbo_rec.close();
        std::printf("[record-mbo] %s rows=%llu\n", record_mbo_path, rows);
    }
    if (record_path) {
        rec.close();
        std::printf("[record] %s written=%llu dropped=%llu\n", record_path, static_cast<unsigned long long>(rec.written()),
                    static_cast<unsigned long long>(rec.dropped()));
    }
    wlog.flush();
    pitlane::map_release(&map);
    return rc;
}
