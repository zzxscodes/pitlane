#include "app/pipeline.hpp"

#include "adapters/adapter.hpp"
#include "cluster/config.hpp"
#include "collector/md_export.hpp"
#include "tape_io.hpp"
#include "parquet_recorder.hpp"
#include "full_flow.hpp"
#include "maker_strat.hpp"
#include "mp_roles.hpp"
#include "mp_share.hpp"
#include "mp_supervisor.hpp"
#include "ops.hpp"
#include "ops/data_catalog.hpp"
#include "paper_router.hpp"
#include "research.hpp"
#include "same_strat.hpp"
#include "study/backtest_report.hpp"
#include "study/portfolio_backtest.hpp"
#include "study_conf.hpp"
#include "pitlane/book/kernel_lane.hpp"
#include "pitlane/book/tradelane.hpp"
#include "pitlane/book/venue.hpp"
#include "pitlane/desk/center.hpp"
#include "pitlane/desk/config.hpp"
#include "pitlane/desk/session.hpp"
#include "pitlane/desk/tape_md.hpp"
#include "pitlane/desk/tape_rec.hpp"
#include "pitlane/study/block_tape.hpp"
#include "pitlane/util/wirelog.hpp"
#include "pitlane/desk/ids.hpp"
#include "pitlane/desk/region.hpp"
#include "pitlane/desk/td_engine.hpp"
#include "pitlane/host/affinity.hpp"
#include "pitlane/time/cycle.hpp"
#include "pitlane/util/spin.hpp"
#include "pitlane/version.hpp"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>
#include <string>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace trading_app {

namespace {

// The paper/backtest web loop stops on Ctrl-C. The live loop keeps its own
// handler in main.cpp because it also has to stop the App state machine.
std::atomic<bool> g_sim_stop{false};

void on_sig_sim(int) { g_sim_stop.store(true, std::memory_order_release); }

// FlowStrat, paper_send, and build_synth_tape are paper-only helpers.
struct FlowStrat : pitlane::StratEngine {
    pitlane::FullFlow* flow{nullptr};
    trading_io::TapeRecorder* rec{nullptr};

    void on_quote(const pitlane::Quote& q) override {
        if (rec) (void)rec->note(q);
        if (!flow) return;
        flow->on_tick(q.name, q, 0, 0);
        flow->on_beat(q.local_us > 0 ? q.local_us : 1);
    }

    void on_report(const pitlane::Report& r) override {
        if (flow) flow->on_report(r, r.stamp_us > 0 ? r.stamp_us : 1);
    }
};

int paper_send(void* user, const pitlane::Intent& in) {
    return static_cast<FlowStrat*>(user)->insert_order(in) ? 0 : 1;
}

int build_synth_tape(pitlane::Quote* tape, int cap) {
    uint32_t rng = 0x12345u;
    int64_t px = 1000000;
    static const int kOffset[8] = {0, 100, 200, 300, 200, 100, 0, -100};
    int n = 0;
    // 名称 1 留给内置示例流；名称 3/4 组成一条会均值回归的配对价差，
    // 两者都允许双向持仓，避免示例策略占用同一合约。名称 9/2 组成一条
    // A/H 比价示例，让跨市面板开箱有行情。
    for (int i = 0; n + 5 <= cap; ++i) {
        rng = rng * 1664525u + 1013904223u;
        const int dir = static_cast<int>((rng >> 16) % 3u) - 1;
        px += dir * 100;
        if (px < 900000 || px > 1100000) px = 1000000;
        const int64_t ts = 1000000 + static_cast<int64_t>(i) * 1000000;
        const int64_t off = kOffset[i % 8];
        pitlane::Quote* rows[5] = {&tape[n], &tape[n + 1], &tape[n + 2], &tape[n + 3], &tape[n + 4]};
        const uint32_t names[5] = {1, 3, 4, 9, 2};
        const int64_t mids[5] = {px, px, px + off, px + 20000, 800000 + off};
        for (int k = 0; k < 5; ++k) {
            *rows[k] = pitlane::Quote{};
            rows[k]->name = names[k];
            rows[k]->bid_px = mids[k] - 10;
            rows[k]->ask_px = mids[k] + 10;
            rows[k]->last_px = mids[k];
            rows[k]->bid_qty = 5;
            rows[k]->ask_qty = 5;
            rows[k]->exch_us = ts + k;
            rows[k]->local_us = ts + k;
        }
        n += 5;
    }
    return n;
}

}

int64_t wall_us() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
}

// The cash gate uses the account conf's `cash` field, which is in the same
// px*qty units as the RMS notional. Paper/backtest fall back to capital.
int64_t flow_cash(const pitlane::StratCfg& cfg) noexcept {
    return cfg.cash > 0 ? cfg.cash : cfg.capital;
}

uint64_t to_ns(const pitlane::CycleScale& scale, uint64_t cycles) noexcept {
    uint64_t ns = 0;
    if (!pitlane::scale_ns(scale, cycles, ns)) return 0;
    return ns;
}

bool warm_scale(pitlane::CycleScale& scale) {
    uint64_t c0 = 0, c1 = 0;
    timespec a{}, b{};
    if (!pitlane::cycles_ordered(c0) || clock_gettime(CLOCK_MONOTONIC, &a) != 0) return false;
    timespec deadline = a;
    deadline.tv_nsec += 20000000;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec += 1;
        deadline.tv_nsec -= 1000000000L;
    }
    for (;;) {
        timespec now{};
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (now.tv_sec > deadline.tv_sec || (now.tv_sec == deadline.tv_sec && now.tv_nsec >= deadline.tv_nsec)) break;
        pitlane::cpu_relax();
    }
    if (clock_gettime(CLOCK_MONOTONIC, &b) != 0 || !pitlane::cycles_ordered(c1) || c1 <= c0) return false;
    uint64_t ns = 0;
    if (b.tv_nsec >= a.tv_nsec)
        ns = static_cast<uint64_t>(b.tv_sec - a.tv_sec) * 1000000000ull + static_cast<uint64_t>(b.tv_nsec - a.tv_nsec);
    else
        ns = static_cast<uint64_t>(b.tv_sec - a.tv_sec - 1) * 1000000000ull +
             static_cast<uint64_t>(1000000000L + b.tv_nsec - a.tv_nsec);
    return pitlane::scale_set(scale, c1 - c0, ns);
}

bool ensure_dir(const char* path) {
    if (!path || !path[0]) return false;
    char tmp[512];
    std::snprintf(tmp, sizeof tmp, "%s", path);
    const std::size_t n = std::strlen(tmp);
    if (n == 0) return false;
    if (tmp[n - 1] == '/') tmp[n - 1] = 0;
    for (char* p = tmp + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = 0;
        ::mkdir(tmp, 0755);
        *p = '/';
    }
    return ::mkdir(tmp, 0755) == 0 || errno == EEXIST;
}

// Resolves the strategy config: explicit --study, else work_dir/research.conf,
// else the built-in default. Prints which source was used.
bool load_study(const char* study_path, const pitlane::Account& acct, pitlane::FlowCfg& fc) {
    char def[600];
    std::snprintf(def, sizeof def, "%s/research.conf", acct.work_dir.c_str());
    const char* p = study_path ? study_path : def;
    pitlane::StudyCfg sc{};
    if (!pitlane::study_conf_load(p, sc)) {
        if (study_path) {
            std::fprintf(stderr, "study: load %s failed\n", study_path);
            return false;
        }
        std::printf("[study] %s unavailable; default kind=%u window=%u signal_ppm=%lld\n", def,
                    static_cast<unsigned>(fc.kind), static_cast<unsigned>(fc.window),
                    static_cast<long long>(fc.signal_ppm));
        return true;
    }
    fc.kind = sc.kind;
    fc.window = sc.window;
    fc.sign = sc.sign;
    fc.signal_ppm = sc.signal_ppm;
    std::printf("[study] %s kind=%u window=%u sign=%d signal_ppm=%lld horizon=%d samples=%lld rank_ic=%lld\n", p,
                static_cast<unsigned>(sc.kind), static_cast<unsigned>(sc.window), static_cast<int>(sc.sign),
                static_cast<long long>(sc.signal_ppm), sc.horizon_bars, static_cast<long long>(sc.samples),
                static_cast<long long>(sc.rank_ic_ppm));
    return true;
}

int run_paper(const pitlane::Account& acct, const pitlane::StratCfg& cfg, const pitlane::VenueCfg& vc,
              const char* record_path, const pitlane::PitConf* desk_conf) {
    if (!ensure_dir(acct.work_dir.c_str())) return 2;
    pitlane::WireLog wlog(acct.log_path.c_str(), 3);
    wlog.log(2, pitlane::lit("trading paper center"));

    trading_io::TapeRecorder rec;
    if (record_path && !rec.open(record_path)) {
        std::fprintf(stderr, "record: open %s failed\n", record_path);
        return 2;
    }

    pitlane::MapInfo map{};
    // A paper replay owns its desk for this run; reset it explicitly instead of
    // unlinking, so a sharing process never loses the file underneath it.
    pitlane::Desk* desk = trading_mp::desk_open(acct.desk_path.c_str(), true, &map, desk_conf);
    if (!desk) return 1;

    pitlane::CycleScale scale{};
    if (!warm_scale(scale)) return 1;

    constexpr int kTape = 32;
    pitlane::Quote tape[kTape]{};
    for (int i = 0; i < kTape; ++i) {
        tape[i].name = 1;
        tape[i].bid_px = 1000000;
        tape[i].ask_px = 1000200;
        tape[i].last_px = 1000100;
        tape[i].bid_qty = 8;
        tape[i].ask_qty = 8;
        tape[i].local_us = 1000 + i;
    }
    pitlane::TapeMd md;
    md.src = tape;
    md.n = kTape;
    md.burst = 1;
    md.quote_mask = (1ull << pitlane::kBookReader) | (1ull << pitlane::kLoopReader);

    struct Hot : pitlane::StratEngine {
        pitlane::StratCfg cfg{};
        trading_io::TapeRecorder* rec{nullptr};
        pitlane::CycleScale scale{};
        pitlane::IdMint mint{1, 1};
        int orders{0};
        int fills{0};
        int live{0};
        int64_t last_us{0};
        uint64_t t0[64]{};
        uint64_t local_ns[64]{};
        uint64_t round_ns[64]{};
        uint64_t tags[64]{};

        void on_quote(const pitlane::Quote& q) override {
            if (rec) (void)rec->note(q);
            if (cfg.t2t_samples > 0 && orders >= cfg.t2t_samples) return;
            if (q.ask_qty <= 0 || q.ask_px < q.bid_px) return;
            if (q.ask_px - q.bid_px > cfg.max_spread_x10000) return;
            if (q.ask_px > cfg.buy_px_x10000) return;
            const int64_t now = q.local_us > 0 ? q.local_us : 1;
            if (cfg.min_order_gap_us > 0 && now - last_us < cfg.min_order_gap_us) return;
            if (live >= cfg.max_live_orders) return;
            uint64_t c0 = 0;
            (void)pitlane::cycles_ordered(c0);
            pitlane::Intent in{};
            in.tag = mint.next(1, 10);
            in.name = q.name;
            in.acct = 1;
            in.px = q.ask_px;
            in.qty = cfg.order_qty > 0 ? cfg.order_qty : 1;
            in.stamp_us = now;
            in.side = static_cast<uint8_t>(pitlane::Side::Buy);
            in.act = static_cast<uint8_t>(pitlane::Act::Enter);
            in.style = static_cast<uint8_t>(pitlane::Style::Immediate);
            if (!insert_order(in)) return;
            uint64_t c1 = 0;
            (void)pitlane::cycles_ordered(c1);
            const int i = orders;
            if (i < 64) {
                tags[i] = in.tag;
                t0[i] = c0;
                uint64_t ns = 0;
                if (c1 > c0) (void)pitlane::scale_ns(scale, c1 - c0, ns);
                local_ns[i] = ns;
            }
            ++orders;
            ++live;
            last_us = now;
        }

        void on_report(const pitlane::Report& r) override {
            if (r.phase != static_cast<uint8_t>(pitlane::Phase::Filled) || r.qty <= 0) return;
            uint64_t c1 = 0;
            (void)pitlane::cycles_ordered(c1);
            for (int i = 0; i < orders && i < 64; ++i) {
                if (tags[i] != r.tag || round_ns[i] != 0) continue;
                uint64_t ns = 0;
                if (c1 > t0[i]) (void)pitlane::scale_ns(scale, c1 - t0[i], ns);
                round_ns[i] = ns;
                ++fills;
                if (live > 0) --live;
                break;
            }
        }
    } hot;
    hot.cfg = cfg;
    hot.scale = scale;
    hot.rec = record_path ? &rec : nullptr;

    auto* venue = new (std::nothrow) pitlane::PaperVenue(
        vc, desk_conf ? pitlane::conf_paper_caps(*desk_conf) : pitlane::PaperVenue::Caps{});
    if (!venue) return 1;
    pitlane::TradeLane lane{};
    lane.venue = venue;
    lane.report_mask = 1ull << pitlane::kLoopReader;

    pitlane::Center center{};
    center.desk = desk;
    center.md = &md;
    center.strat = &hot;
    center.paper = &lane;
    center.book = venue;
    center.log = &wlog;
    center.heartbeat_us = 1000000;
    if (!center.set_up()) return 1;

    const int want = cfg.t2t_samples > 0 ? cfg.t2t_samples : 8;
    for (int i = 0; i < kTape + want + 4 && hot.fills < want; ++i) center.step(1000 + i);
    if (record_path) {
        rec.close();
        std::printf("[record] %s written=%llu dropped=%llu\n", record_path, static_cast<unsigned long long>(rec.written()),
                    static_cast<unsigned long long>(rec.dropped()));
    }

    uint64_t local[64];
    uint64_t rt[64];
    int nl = 0, nr = 0;
    for (int i = 0; i < hot.orders && i < 64; ++i) {
        if (hot.local_ns[i]) local[nl++] = hot.local_ns[i];
        if (hot.round_ns[i]) rt[nr++] = hot.round_ns[i];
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
    std::printf("\n=== pitlane %s trading paper center ===\n", pitlane::kVersion);
    std::printf("orders=%d fills=%d beats=%llu\n", hot.orders, hot.fills, static_cast<unsigned long long>(center.beats));
    if (nl)
        std::printf("local_path_ns p50=%llu p99=%llu\n", static_cast<unsigned long long>(pct(local, nl, 50)),
                    static_cast<unsigned long long>(pct(local, nl, 99)));
    if (nr)
        std::printf("roundtrip_ns  p50=%llu p99=%llu\n", static_cast<unsigned long long>(pct(rt, nr, 50)),
                    static_cast<unsigned long long>(pct(rt, nr, 99)));
    std::printf("============================================\n");
    wlog.log(2, pitlane::lit("paper fills="), hot.fills);
    wlog.flush();
    delete venue;
    pitlane::map_release(&map);
    return hot.fills > 0 ? 0 : 1;
}

int run_sim_flow(const pitlane::Account& acct, const pitlane::StratCfg& cfg, const pitlane::VenueCfg& vc,
                 const pitlane::Quote* tape, int tape_n, bool replay_all, int mode, const pitlane::FlowCfg& fcfg,
                 const char* record_path, bool web, uint16_t web_port, const char* web_root, const char* ops_conf,
                 const char* web_bind, const char* tape_file, bool kernel_match, bool hub_only = false,
                 const pitlane::PitConf* desk_conf = nullptr, const char* sys_conf = nullptr) {
    (void)cfg;
    if (!tape || tape_n <= 0) return 2;
    if (!ensure_dir(acct.work_dir.c_str())) return 2;
    pitlane::WireLog wlog(acct.log_path.c_str(), 3);
    wlog.log(2, pitlane::lit("trading full flow paper"));

    trading_io::TapeRecorder rec;
    if (record_path && !rec.open(record_path)) {
        std::fprintf(stderr, "record: open %s failed\n", record_path);
        return 2;
    }

    pitlane::MapInfo map{};
    // Simulation owns its desk for this run. Reset it under the lock; never
    // unlink a path another process might still have mapped.
    pitlane::Desk* desk = trading_mp::desk_open(acct.desk_path.c_str(), true, &map, desk_conf);
    if (!desk) return 1;

    pitlane::FlowCfg effective = fcfg;
    if (desk_conf) {
        effective.venue_hub_venues = static_cast<int>(desk_conf->venue_hub_venues);
        effective.venue_hub_ticks = static_cast<int>(desk_conf->venue_hub_ticks);
        effective.venue_hub_orders = static_cast<int>(desk_conf->venue_hub_orders);
        effective.venue_hub_levels = static_cast<int>(desk_conf->venue_hub_levels);
        effective.venue_hub_depth = static_cast<int>(desk_conf->venue_hub_depth);
        if (effective.mbo_slots == 8) effective.mbo_slots = static_cast<int>(desk_conf->mbo_slots);
    }
    pitlane::FullFlow flow;
    if (!flow.open(acct, mode, &wlog, effective)) {
        pitlane::map_release(&map);
        return 1;
    }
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
    flow.set_signal_desk(desk);
    // Console FactorStrategy owns factor orders when the hub is up; FullFlow
    // stays the OMS host. Headless --full keeps autotrade for EMS integration.
    if (hub_only || web) flow.set_autotrade(false);
    flow.set_timing(kParentGapUs, kHorizonUs, kSliceIntervalUs);
    flow.set_capital(cfg.capital);
    flow.set_free_cash(flow_cash(cfg));

    pitlane::TapeMd md;
    md.src = tape;
    md.n = tape_n;
    md.burst = 1;
    md.quote_mask = (1ull << pitlane::kBookReader) | (1ull << pitlane::kLoopReader);

    pitlane::KernelLane klane{};
    klane.report_mask = 1ull << pitlane::kLoopReader;
    if (desk_conf) {
        klane.caps = pitlane::conf_match_caps(*desk_conf);
        (void)klane.set_slots(static_cast<int>(desk_conf->kernel_lane_slots));
    }

    // Multi-counter paper deployment: gateways.conf names one trading gateway
    // per funding account. Each gets its own venue; the router dispatches by
    // account and a stopped gateway really stops. Without such a config the
    // historical single venue handles every account.
    const pitlane::PaperVenue::Caps pcaps =
        desk_conf ? pitlane::conf_paper_caps(*desk_conf) : pitlane::PaperVenue::Caps{};
    trading_paper::PaperRouter router;
    if (desk_conf) (void)router.set_cap(static_cast<int>(desk_conf->paper_legs));
    trading_paper::PaperRouter::CancelCtx cancel_ctx{desk};
    bool use_router = false;
    if (!kernel_match) {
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
            for (int i = 0; i < gwr.count(); ++i) {
                const pitlane::GwSpec& s = gwr.spec(i);
                if (s.kind != pitlane::kGwTd || s.env_bit != pitlane::kEnvTest) continue;
                uint32_t num = have_acc ? ar.resolve(s.acct) : 0;
                if (num == 0) num = static_cast<uint32_t>(std::strtoul(s.acct, nullptr, 10));
                if (num == 0) continue;
                if (router.add(num, s.id, vc, s.auto_start, pcaps)) use_router = true;
            }
        }
    }

    // Each routed account needs its own opening cash gate; the global value
    // above only seeds account 1.
    for (int i = 0; i < router.count(); ++i) {
        flow.set_free_cash(router.leg(i).acct, flow_cash(cfg));
    }

    if (use_router) std::printf("[paper] routing %d counter gateways by account\n", router.count());
    auto* venue = (kernel_match || use_router) ? nullptr : new (std::nothrow) pitlane::PaperVenue(vc, pcaps);
    if (!kernel_match && !use_router && !venue) {
        flow.close();
        pitlane::map_release(&map);
        return 1;
    }
    pitlane::TradeLane lane{};
    lane.venue = venue;
    lane.report_mask = 1ull << pitlane::kLoopReader;

    FlowStrat strat;
    strat.flow = &flow;
    strat.rec = record_path ? &rec : nullptr;
    flow.set_send(paper_send, &strat);
    if (use_router) {
        flow.set_cancel(trading_paper::PaperRouter::cancel_cb, &cancel_ctx);
        flow.set_trade_gate(trading_paper::PaperRouter::gate_cb, &router);
    }

    pitlane::Center center{};
    center.desk = desk;
    center.md = &md;
    center.strat = &strat;
    center.paper = (kernel_match || use_router) ? nullptr : &lane;
    center.kernel = kernel_match ? &klane : nullptr;
    center.book = venue;
    if (use_router) {
        center.paper_router = &router;
        center.paper_beat = +[](void* user, pitlane::Desk& d, int64_t now) noexcept {
            return static_cast<trading_paper::PaperRouter*>(user)->beat(d, now);
        };
    }
    center.log = &wlog;
    center.heartbeat_us = 1000000;
    if (!center.set_up()) {
        flow.close();
        delete venue;
        pitlane::map_release(&map);
        return 1;
    }

    trading_ops::SimOps* ops = nullptr;
    trading_ops::GwHooks paper_hooks{};
    if (use_router) {
        paper_hooks.start = trading_paper::PaperRouter::start_cb;
        paper_hooks.stop = trading_paper::PaperRouter::stop_cb;
        paper_hooks.user = &router;
    }
    if (web) {
        ops = new (std::nothrow) trading_ops::SimOps();
        if (ops && ops->open(flow, true, web_port, web_root, ops_conf, web_bind, tape_file,
                             use_router ? &paper_hooks : nullptr) &&
            ops->web()) {
            ops->set_work_dir(acct.work_dir.c_str());
            ops->set_system_conf(sys_conf);
            std::printf("[web] ops console http://%s:%u/\n", ops->bind_addr(), static_cast<unsigned>(ops->port()));
        } else if (ops) {
            ops->close();
            delete ops;
            ops = nullptr;
        }
    }

    // 网页控制台在线时把整段磁带放完：否则示例策略一成交就提前结束回放，
    // 剩余行情会在服务阶段以旧时间戳继续涌入，令策略节拍与撮合时钟错乱。
    const bool keep_tape = ops && ops->web();
    for (int i = 0; i < tape_n && (replay_all || keep_tape || !flow.complete()); ++i)
        center.step(tape[i].local_us);
    if (replay_all) {
        // Let the last parent finish its slices and fills after the tape ends.
        const int64_t end_us = tape[tape_n - 1].local_us;
        for (int k = 1; k <= 64; ++k) {
            const int64_t t = end_us + static_cast<int64_t>(k) * 1000000;
            center.step(t);
            flow.on_beat(t);
        }
    }
    if (ops && ops->web()) {
        // Keep the hub alive so the browser can drive manual orders and controls.
        std::signal(SIGINT, on_sig_sim);
        std::signal(SIGTERM, on_sig_sim);
        g_sim_stop.store(false, std::memory_order_release);
        const int64_t sim_base = tape[tape_n - 1].local_us + 65000000ll;
        const int64_t wall_base = wall_us();
        std::printf("[web] replay done; serving until Ctrl-C (manual orders match at the last top)\n");
        while (!g_sim_stop.load(std::memory_order_acquire)) {
            const int64_t now = sim_base + (wall_us() - wall_base);
            center.step(now);
            flow.on_beat(now);
            timespec ts{0, 5000000};
            nanosleep(&ts, nullptr);
        }
    }
    if (record_path) {
        rec.close();
        std::printf("[record] %s written=%llu dropped=%llu\n", record_path, static_cast<unsigned long long>(rec.written()),
                    static_cast<unsigned long long>(rec.dropped()));
    }

    if (hub_only) {
        std::printf("[web] ops hub stopped (same-path result was printed before the hub)\n");
    } else {
        flow.summarize(&wlog);
    }
    const bool ok = hub_only ? true : flow.pass();
    if (ops) {
        ops->close();
        delete ops;
    }
    flow.close();
    wlog.flush();
    delete venue;
    pitlane::map_release(&map);
    return ok ? 0 : 1;
}

int run_paper_flow(const pitlane::Account& acct, const pitlane::StratCfg& cfg, const pitlane::VenueCfg& vc,
                   const pitlane::FlowCfg& fcfg, const char* record_path, bool web, uint16_t web_port,
                   const char* web_root, const char* ops_conf, const char* web_bind, const char* tape_file,
                   const pitlane::PitConf* desk_conf, const char* sys_conf) {
    constexpr int kTape = 1024;
    static pitlane::Quote tape[kTape]{};
    return run_sim_flow(acct, cfg, vc, tape, build_synth_tape(tape, kTape), false, 2, fcfg, record_path, web, web_port,
                        web_root, ops_conf, web_bind, tape_file, /*kernel_match=*/false, /*hub_only=*/false,
                        desk_conf, sys_conf);
}

int run_backtest(const pitlane::Account& acct, const pitlane::StratCfg& cfg, const pitlane::VenueCfg& vc,
                 const char* tape_path, const char* study_path, const char* record_path, uint32_t name_filter,
                 const MakerOpts& maker, const PortfolioOpts& portfolio, int64_t fee_ppm, bool web,
                 uint16_t web_port, const char* web_root, const char* ops_conf, const char* web_bind,
                 const pitlane::PitConf* desk_conf, const char* sys_conf) {
    std::vector<pitlane::Quote> tape;
    trading_study::TapeStats st{};
    // A recorded market-by-order tape is not a quote tape: the research rows
    // come from replaying the same book the strategy seat builds, and the
    // backtest below runs the queue matcher on the raw events. Quote tapes
    // (CSV, block .plt or Apache Parquet) share the auto-detecting loader.
    const bool have_tape = tape_path && tape_path[0];
    const bool mbo_tape = have_tape && pitlane::mbo_tape_detail::is_mbo_tape(tape_path);
    char src_kind[16]{};
    if (have_tape) {
        if (!trading_io::load_quotes(tape_path, name_filter, tape, st, src_kind, sizeof src_kind)) {
            // A path on the command line must be honoured. Falling back to the
            // demo tape here would turn a typo into a successful backtest.
            std::fprintf(stderr, "backtest: %s tape %s unusable (%d rows, %d skipped)\n",
                         src_kind[0] ? src_kind : "quote", tape_path, st.rows, st.skipped);
            return 2;
        }
        std::printf("[backtest] %s tape %s rows=%zu skipped=%d span_us=%lld\n", src_kind, tape_path, tape.size(),
                    st.skipped, static_cast<long long>(st.last_us - st.first_us));
    } else {
        std::printf("[backtest] no --tape, using synthetic tape\n");
        tape.resize(512);
        build_synth_tape(tape.data(), static_cast<int>(tape.size()));
    }
    pitlane::FlowCfg fcfg{};
    if (!maker.on && !load_study(study_path, acct, fcfg)) return 2;

    if (record_path) {
        trading_io::TapeRecorder rec;
        if (!rec.open(record_path)) {
            std::fprintf(stderr, "record: open %s failed\n", record_path);
            return 2;
        }
        for (const pitlane::Quote& q : tape) (void)rec.note(q);
        rec.close();
        std::printf("[record] %s written=%llu dropped=%llu\n", record_path,
                    static_cast<unsigned long long>(rec.written()),
                    static_cast<unsigned long long>(rec.dropped()));
    }

    if (maker.on) {
        trading_maker::MakerSpec spec{};
        spec.name = name_filter;
        spec.qty = maker.qty > 0 ? maker.qty : (cfg.strategy_qty > 0 ? cfg.strategy_qty : 1);
        spec.join_ticks = maker.join_ticks;
        spec.min_edge_ticks = maker.min_edge_ticks;
        spec.adverse_ticks = maker.adverse_ticks;
        spec.max_ahead_ppm = maker.max_ahead_ppm;
        spec.max_net = maker.max_net;
        spec.cooldown_us = maker.cooldown_us;
        spec.fee_ppm = fee_ppm >= 0 ? fee_ppm : 2;
        spec.cash = flow_cash(cfg);
        if (spec.cash < 1) spec.cash = 1000000;
        trading_maker::MakerRun run{};
        const int n = static_cast<int>(tape.size());
        const bool same = mbo_tape ? (trading_maker::run_maker_mbo_tape(tape_path, spec, run) && run.ok)
                                   : (n >= 2 && trading_maker::run_maker_tape(tape.data(), n, spec, run) && run.ok);
        const int64_t net = same ? (run.equity - spec.cash) : 0;
        const int64_t ret_ppm = (same && spec.cash > 0) ? net * 1000000 / spec.cash : 0;
        std::printf("\n=== pitlane %s trading maker backtest ===\n", pitlane::kVersion);
        std::printf("maker   qty=%lld join=%lld min_edge=%lld adverse=%lld max_ahead_ppm=%lld cooldown_us=%lld\n",
                    static_cast<long long>(spec.qty), static_cast<long long>(spec.join_ticks),
                    static_cast<long long>(spec.min_edge_ticks), static_cast<long long>(spec.adverse_ticks),
                    static_cast<long long>(spec.max_ahead_ppm), static_cast<long long>(spec.cooldown_us));
        if (same) {
            std::printf("result  fills=%lld orders=%lld cancels=%lld reprices=%lld fees=%lld net=%lld "
                        "return_ppm=%lld equity=%lld\n",
                        static_cast<long long>(run.fills), static_cast<long long>(run.orders),
                        static_cast<long long>(run.cancels), static_cast<long long>(run.reprices),
                        static_cast<long long>(run.fees), static_cast<long long>(net), static_cast<long long>(ret_ppm),
                        static_cast<long long>(run.equity));
            std::printf("note    passive queue path rows=%d%s\n", n,
                        mbo_tape ? " (mbo depth, queue matcher)" : " (quote last price as print)");
            std::printf("result  PASS\n");
        } else {
            std::printf("result  maker path rejected (rows=%d)\n", n);
            std::printf("result  FAIL\n");
        }
        std::printf("==============================================\n");
        if (!web) return same ? 0 : 1;
        return run_sim_flow(acct, cfg, vc, tape.data(), n, true, 3, fcfg, record_path, true, web_port, web_root,
                            ops_conf, web_bind, tape_path, /*kernel_match=*/true, /*hub_only=*/true, desk_conf, sys_conf);
    }

    if (portfolio.on) {
        trading_study::PortfolioSpec spec{};
        spec.name = name_filter;
        spec.kind = fcfg.kind;
        spec.window = fcfg.window;
        spec.sign = fcfg.sign;
        spec.threshold_ppm = fcfg.signal_ppm > 0 ? fcfg.signal_ppm : 10;
        spec.cash = flow_cash(cfg);
        if (spec.cash < 1) spec.cash = 1000000;
        spec.fee_ppm = fee_ppm >= 0 ? fee_ppm : 2;
        spec.slippage_ppm = portfolio.slippage_ppm;
        spec.exec_mode = portfolio.exec_mode;
        spec.exec_bars = portfolio.exec_bars;
        spec.rebalance_bars = portfolio.rebalance_bars;
        spec.buckets = portfolio.buckets;
        spec.rebalance_threshold_ppm = portfolio.rebalance_threshold_ppm;
        spec.max_spread_ppm = portfolio.max_spread_ppm;
        spec.min_top_qty = portfolio.min_top_qty;
        spec.allow_short = portfolio.allow_short;
        spec.skip_locked = portfolio.skip_locked;
        trading_study::PortfolioRun run{};
        const int n = static_cast<int>(tape.size());
        std::vector<trading_study::PortfolioPoint> pts;
        pts.reserve(static_cast<std::size_t>(n > 4096 ? 4096 : n));
        const bool same = n >= 2 && trading_study::run_portfolio_tape(tape.data(), n, spec, run, &pts) && run.ok;
        std::vector<int64_t> ts, eq, bench;
        trading_study::BacktestReport report{};
        if (same) {
            ts.resize(pts.size());
            eq.resize(pts.size());
            bench.resize(pts.size());
            for (std::size_t i = 0; i < pts.size(); ++i) {
                ts[i] = pts[i].ts_us;
                eq[i] = pts[i].equity;
                bench[i] = pts[i].benchmark;
            }
            (void)trading_study::summarize(ts.data(), eq.data(), bench.data(), static_cast<int>(pts.size()),
                                           spec.cash, report);
        }
        const int64_t net = same ? (run.final_equity - spec.cash) : 0;
        const int64_t ret_ppm = (same && spec.cash > 0) ? net * 1000000 / spec.cash : 0;
        std::printf("\n=== pitlane %s trading portfolio backtest ===\n", pitlane::kVersion);
        std::printf("study   kind=%u window=%u sign=%d signal_ppm=%lld\n", static_cast<unsigned>(spec.kind),
                    static_cast<unsigned>(spec.window), static_cast<int>(spec.sign),
                    static_cast<long long>(spec.threshold_ppm));
        std::printf("exec    mode=%u bars=%u rebalance_bars=%d buckets=%u threshold_ppm=%lld max_spread_ppm=%lld "
                    "min_top_qty=%lld slippage_ppm=%lld allow_short=%u skip_locked=%u\n",
                    static_cast<unsigned>(spec.exec_mode), static_cast<unsigned>(spec.exec_bars),
                    spec.rebalance_bars, static_cast<unsigned>(spec.buckets),
                    static_cast<long long>(spec.rebalance_threshold_ppm),
                    static_cast<long long>(spec.max_spread_ppm), static_cast<long long>(spec.min_top_qty),
                    static_cast<long long>(spec.slippage_ppm), static_cast<unsigned>(spec.allow_short),
                    static_cast<unsigned>(spec.skip_locked));
        if (same) {
            std::printf("result  trades=%lld rebalances=%lld blocked=%lld threshold_skips=%lld cancels=%lld "
                        "fees=%lld turnover=%lld net=%lld return_ppm=%lld equity=%lld\n",
                        static_cast<long long>(run.trades), static_cast<long long>(run.rebalances),
                        static_cast<long long>(run.blocked), static_cast<long long>(run.threshold_skips),
                        static_cast<long long>(run.cancels), static_cast<long long>(run.fees),
                        static_cast<long long>(run.turnover), static_cast<long long>(net),
                        static_cast<long long>(ret_ppm), static_cast<long long>(run.final_equity));
            std::printf("report  benchmark_ppm=%lld excess_ppm=%lld info_ratio_milli=%lld years=%d months=%d "
                        "drawdowns=%d\n",
                        static_cast<long long>(report.benchmark_return_ppm),
                        static_cast<long long>(report.excess_ppm),
                        static_cast<long long>(report.info_ratio_milli), report.year_n, report.month_n,
                        report.dd_n);
            for (int i = 0; i < report.dd_n && i < 3; ++i) {
                const auto& d = report.dd[i];
                std::printf("drawdown #%d depth_ppm=%lld peak=%d trough=%d recover=%d length=%d to_trough=%d "
                            "recovery=%d\n",
                            i + 1, static_cast<long long>(d.depth_ppm), d.peak_idx, d.trough_idx,
                            d.recover_idx, d.length_bars, d.to_trough_bars, d.recovery_bars);
            }
            std::printf("note    realizable portfolio rows=%d%s\n", n, mbo_tape ? " (quote projection)" : "");
            std::printf("result  PASS\n");
        } else {
            std::printf("result  portfolio path rejected (rows=%d)\n", n);
            std::printf("result  FAIL\n");
        }
        std::printf("==============================================\n");
        if (!web) return same ? 0 : 1;
        return run_sim_flow(acct, cfg, vc, tape.data(), n, true, 3, fcfg, record_path, true, web_port, web_root,
                            ops_conf, web_bind, tape_path, /*kernel_match=*/true, /*hub_only=*/true, desk_conf, sys_conf);
    }

    // CLI backtest and the console /api/backtest job share FactorStrategy.
    trading_same::FactorSpecIn spec{};
    spec.name = name_filter;
    spec.kind = fcfg.kind;
    spec.window = fcfg.window;
    spec.sign = fcfg.sign;
    spec.threshold_ppm = fcfg.signal_ppm > 0 ? fcfg.signal_ppm : 10;
    spec.qty = cfg.strategy_qty > 0 ? cfg.strategy_qty : 1;
    spec.fee_ppm = fee_ppm >= 0 ? fee_ppm : 2;
    spec.cash = flow_cash(cfg);
    if (spec.cash < 1) spec.cash = 1000000;
    trading_same::FactorRun path{};
    const int n = static_cast<int>(tape.size());
    const bool same = mbo_tape ? (trading_same::run_factor_mbo_tape(tape_path, spec, path) && path.ok)
                               : (n >= 2 && trading_same::run_factor_tape(tape.data(), n, spec, path) && path.ok);
    const int64_t net = same ? (path.equity - spec.cash) : 0;
    const int64_t ret_ppm = (same && spec.cash > 0) ? net * 1000000 / spec.cash : 0;
    std::printf("\n=== pitlane %s trading same-path backtest ===\n", pitlane::kVersion);
    std::printf("study   kind=%u window=%u sign=%d signal_ppm=%lld\n", static_cast<unsigned>(spec.kind),
                static_cast<unsigned>(spec.window), static_cast<int>(spec.sign),
                static_cast<long long>(spec.threshold_ppm));
    if (same) {
        std::printf("result  fills=%lld orders=%lld fees=%lld net=%lld return_ppm=%lld equity=%lld\n",
                    static_cast<long long>(path.fills), static_cast<long long>(path.orders),
                    static_cast<long long>(path.fees), static_cast<long long>(net),
                    static_cast<long long>(ret_ppm), static_cast<long long>(path.equity));
        std::printf("note    same path rows=%d%s\n", n, mbo_tape ? " (mbo queue matcher)" : "");
        std::printf("result  PASS\n");
    } else {
        std::printf("result  same path rejected (rows=%d)\n", n);
        std::printf("result  FAIL\n");
    }
    std::printf("==============================================\n");
    if (!web) return same ? 0 : 1;

    // Ops hub only: research/backtest page jobs already use FactorStrategy.
    // FullFlow here is the OMS host, not the backtest result.
    std::printf("[web] same-path result above; opening ops console (OMS host)\n");
    return run_sim_flow(acct, cfg, vc, tape.data(), n, true, 3, fcfg, record_path, true, web_port, web_root,
                        ops_conf, web_bind, tape_path, /*kernel_match=*/true, /*hub_only=*/true, desk_conf, sys_conf);
}

static int parse_format(const char* format) noexcept {
    if (!format || !format[0] || std::strcmp(format, "auto") == 0) return 0;
    if (std::strcmp(format, "csv") == 0) return 1;
    if (std::strcmp(format, "parquet") == 0) return 2;
    return -1;
}

int run_md_export(const char* src, const char* out, const char* format) {
    if (!out) {
        std::fprintf(stderr, "--md-export needs --out FILE|DIR\n");
        return 2;
    }
    const int fmt = parse_format(format);
    if (fmt < 0) {
        std::fprintf(stderr, "--format must be csv or parquet\n");
        return 2;
    }
    pitlane::MdExportStats st{};
    char err_buf[256]{};
    if (!pitlane::md_export_format(src, out, fmt, st, err_buf, sizeof err_buf)) {
        std::fprintf(stderr, "md-export %s: %s\n", src, err_buf[0] ? err_buf : "export failed");
        return 1;
    }
    std::printf("[md-export] %s -> %s format=%s files=%d instruments=%d rows=%d prints=%d skipped=%d\n", src, out,
                fmt == 2 ? "parquet" : "csv", st.files, st.instruments, st.rows, st.prints, st.skipped);
    return 0;
}

int run_convert(const char* src, const char* out, const char* format, uint32_t name_filter) {
    if (!src || !out) {
        std::fprintf(stderr, "--convert needs SRC and --out DST\n");
        return 2;
    }
    const int fmt = parse_format(format);
    if (fmt < 0) {
        std::fprintf(stderr, "--format must be csv or parquet\n");
        return 2;
    }
    char dst[1024]{};
    std::snprintf(dst, sizeof dst, "%s", out);
    if (fmt == 2) {
        if (trading_io::format_of_path(dst)[0] && std::strcmp(trading_io::format_of_path(dst), "parquet") != 0) {
            std::fprintf(stderr, "--format parquet conflicts with destination extension\n");
            return 2;
        }
        if (!trading_io::format_of_path(dst)[0]) {
            const std::size_t n = std::strlen(dst);
            if (n + 9 < sizeof dst) std::strncat(dst, ".parquet", sizeof dst - n - 1);
        }
    } else if (fmt == 1) {
        if (!trading_io::format_of_path(dst)[0]) {
            const std::size_t n = std::strlen(dst);
            if (n + 5 < sizeof dst) std::strncat(dst, ".csv", sizeof dst - n - 1);
        } else if (std::strcmp(trading_io::format_of_path(dst), "csv") != 0) {
            std::fprintf(stderr, "--format csv conflicts with destination extension\n");
            return 2;
        }
    }
    trading_io::ConvertResult res{};
    char err[256]{};
    if (!trading_io::convert_file(src, dst, name_filter, res, err, sizeof err)) {
        std::fprintf(stderr, "convert %s -> %s: %s\n", src, dst, err[0] ? err : "conversion failed");
        return 1;
    }
    std::printf("[convert] %s (%s) -> %s (%s) rows=%llu\n", src, res.src_kind, dst, res.dst_kind,
                static_cast<unsigned long long>(res.rows));
    return 0;
}

int run_data_catalog(const char* dir) {
    if (!dir || !dir[0]) {
        std::fprintf(stderr, "--data-catalog needs DIR\n");
        return 2;
    }
    DIR* dp = ::opendir(dir);
    if (!dp) {
        std::fprintf(stderr, "data-catalog: open %s failed\n", dir);
        return 2;
    }
    struct Item {
        char name[256]{};
        char kind[16]{};
        char columns[256]{};
        long long bytes{0};
        long long age_sec{0};
        long long rows{-1};
        bool fresh{false};
        bool schema_ok{false};
    };
    Item items[64]{};
    int count = 0;
    const int64_t now_sec = static_cast<int64_t>(std::time(nullptr));
    while (count < 64) {
        struct dirent* de = ::readdir(dp);
        if (!de) break;
        if (de->d_name[0] == '.') continue;
        char path[700]{};
        std::snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        struct stat st{};
        if (::stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        Item& it = items[count];
        std::snprintf(it.name, sizeof it.name, "%s", de->d_name);
        it.bytes = static_cast<long long>(st.st_size);
        it.age_sec = now_sec > static_cast<int64_t>(st.st_mtime) ? now_sec - static_cast<int64_t>(st.st_mtime) : 0;
        it.fresh = it.age_sec <= 86400;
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
        while (j >= 0 && std::strcmp(items[j].name, key.name) > 0) {
            items[j + 1] = items[j];
            --j;
        }
        items[j + 1] = key;
    }
    std::printf("path\tkind\tbytes\tage_sec\tfresh\trows\tschema_ok\tcolumns\n");
    for (int i = 0; i < count; ++i) {
        const Item& it = items[i];
        std::printf("%s/%s\t%s\t%lld\t%lld\t%d\t%lld\t%d\t%s\n", dir, it.name, it.kind, it.bytes, it.age_sec,
                    it.fresh ? 1 : 0, it.rows, it.schema_ok ? 1 : 0, it.columns);
    }
    return 0;
}

int run_research(const pitlane::Account& acct, const char* tape_path, const char* out_path,
                 uint32_t name_filter) {
    if (!tape_path) {
        std::fprintf(stderr, "--research needs --tape FILE\n");
        return 2;
    }
    if (!ensure_dir(acct.work_dir.c_str())) return 2;
    std::vector<pitlane::Quote> tape;
    trading_study::TapeStats st{};
    const bool mbo_tape = pitlane::mbo_tape_detail::is_mbo_tape(tape_path);
    char src_kind[16]{};
    if (!trading_io::load_quotes(tape_path, name_filter, tape, st, src_kind, sizeof src_kind) || tape.size() < 2) {
        std::fprintf(stderr, "research: no usable rows in %s tape %s (%d skipped)\n",
                     src_kind[0] ? src_kind : "quote", tape_path, st.skipped);
        return 1;
    }
    std::printf("[research] %s tape %s rows=%zu skipped=%d span_us=%lld\n", src_kind, tape_path, tape.size(),
                st.skipped, static_cast<long long>(st.last_us - st.first_us));
    char out_buf[600];
    const char* out = out_path;
    if (!out) {
        std::snprintf(out_buf, sizeof out_buf, "%s/research.conf", acct.work_dir.c_str());
        out = out_buf;
    }
    pitlane::StudyCfg best{};
    if (!trading_study::research_run(tape, out, best)) return 1;

    // Same FactorStrategy the console research job and the strategy seat use.
    trading_same::FactorSpecIn spec{};
    spec.name = name_filter;
    spec.kind = best.kind;
    spec.window = best.window;
    spec.sign = best.sign;
    spec.threshold_ppm = best.signal_ppm > 0 ? best.signal_ppm : 1;
    spec.qty = 1;
    spec.cash = 1000000;
    trading_same::FactorRun path{};
    const int n = static_cast<int>(tape.size());
    const bool same = mbo_tape ? (trading_same::run_factor_mbo_tape(tape_path, spec, path) && path.ok)
                               : (trading_same::run_factor_tape(tape.data(), n, spec, path) && path.ok);
    if (same) {
        std::printf("same_path fills=%lld orders=%lld equity=%lld note=%s rows=%d same_fills=%lld\n",
                    static_cast<long long>(path.fills), static_cast<long long>(path.orders),
                    static_cast<long long>(path.equity), out, n, static_cast<long long>(path.fills));
    } else {
        std::printf("same_path rejected (rows=%d); research.conf still written to %s\n", n, out);
    }
    return 0;
}

}  // namespace trading_app
