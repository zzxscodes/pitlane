#pragma once

// Raw-market-data collector roles: tap the feed into a .plmd tape and run the
// per-host collector process that reports liveness through the shared board.

#include "roles_common.hpp"

namespace trading_mp {

struct CollectorSink {
    pitlane::MdRawTape* tape{nullptr};
    const std::atomic<uint8_t>* capture{nullptr};
};

inline void raw_copy(char* dst, std::size_t cap, const char* src) noexcept {
    if (!dst || cap == 0) return;
    std::size_t n = 0;
    while (src && src[n] && n + 1 < cap) {
        dst[n] = src[n];
        ++n;
    }
    dst[n] = 0;
}

inline void collector_tap(void* user, const pitlane::RawFrame& raw, const pitlane::DepthSnap& s,
                          const pitlane::PrintEvent* prints, int np, int64_t recv_mono_us) {
    auto* sink = static_cast<CollectorSink*>(user);
    if (!sink || !sink->tape) return;
    // The console's stop command only pauses capture; the feed keeps its
    // subscription so a start resumes without a reconnect.
    if (sink->capture && sink->capture->load(std::memory_order_relaxed) == 0) return;

    pitlane::MdRawRecord r{};
    r.kind = pitlane::kMdRawEvent;
    r.name = s.name;
    r.recv_us = s.local_us;
    r.recv_mono_us = recv_mono_us;
    r.exch_us = s.exch_us;
    r.local_us = s.local_us;
    raw_copy(r.instrument, sizeof r.instrument, raw.instrument);
    raw_copy(r.exchange, sizeof r.exchange, raw.exchange);
    raw_copy(r.trading_day, sizeof r.trading_day, raw.trading_day);
    raw_copy(r.action_day, sizeof r.action_day, raw.action_day);
    raw_copy(r.update_time, sizeof r.update_time, raw.update_time);
    r.update_ms = raw.update_ms;
    r.status = s.status;
    r.n_bid = s.n_bid;
    r.n_ask = s.n_ask;
    r.crossed = s.crossed;
    r.last_px = raw.last_px;
    r.pre_settle = raw.pre_settle;
    r.pre_close = raw.pre_close;
    r.open_px = raw.open_px;
    r.high_px = raw.high_px;
    r.low_px = raw.low_px;
    r.volume = raw.volume;
    r.turnover = raw.turnover;
    r.open_interest = raw.open_interest;
    r.upper_limit = raw.upper_limit;
    r.lower_limit = raw.lower_limit;
    for (int i = 0; i < pitlane::kRawLevels; ++i) {
        r.bid_px[i] = raw.bid_px[i];
        r.bid_qty[i] = raw.bid_qty[i];
        r.ask_px[i] = raw.ask_px[i];
        r.ask_qty[i] = raw.ask_qty[i];
    }
    (void)sink->tape->note(r);

    for (int i = 0; i < np; ++i) {
        const pitlane::PrintEvent& p = prints[i];
        pitlane::MdRawRecord q{};
        q.kind = pitlane::kMdRawPrint;
        q.name = p.name;
        q.recv_us = s.local_us;
        q.recv_mono_us = recv_mono_us;
        q.exch_us = p.exch_us;
        q.local_us = s.local_us;
        raw_copy(q.instrument, sizeof q.instrument, raw.instrument);
        raw_copy(q.exchange, sizeof q.exchange, raw.exchange);
        raw_copy(q.trading_day, sizeof q.trading_day, raw.trading_day);
        raw_copy(q.action_day, sizeof q.action_day, raw.action_day);
        raw_copy(q.update_time, sizeof q.update_time, raw.update_time);
        q.update_ms = raw.update_ms;
        q.print_px = p.px;
        q.print_qty = p.qty;
        q.print_volume = p.volume;
        q.print_turnover = p.turnover;
        q.aggressor = p.aggressor;
        q.last = p.last;
        (void)sink->tape->note(q);
    }
}

inline int run_collector_role(const pitlane::Account& acct, const pitlane::trading::AdapterCfg& acfg,
                              const pitlane::PitConf& conf, const char* adapter, const char* adapter_conf,
                              uint32_t start_seq, const char* sys_conf, std::atomic<bool>* stop) {
    if (!role_mkdir(acct.work_dir.c_str())) {
        std::fprintf(stderr, "[collector] work dir %s\n", acct.work_dir.c_str());
        return 2;
    }
    char dir[512];
    if (conf.collector_dir[0]) {
        std::snprintf(dir, sizeof dir, "%s", conf.collector_dir);
    } else {
        std::snprintf(dir, sizeof dir, "%s/md_raw", acct.work_dir.c_str());
    }
    char name[64];
    if (conf.collector_name[0]) {
        std::snprintf(name, sizeof name, "%s", conf.collector_name);
    } else {
        std::snprintf(name, sizeof name, "%s", adapter && adapter[0] ? adapter : "md");
    }

    char gw_id[24];
    if (conf.collector_gateway[0]) {
        raw_copy(gw_id, sizeof gw_id, conf.collector_gateway);
    } else {
        raw_copy(gw_id, sizeof gw_id, name);
    }

    // One log per collector so several on one host do not interleave.
    char log_tag[48];
    std::snprintf(log_tag, sizeof log_tag, "collector-%s", gw_id);
    char log_path[600];
    role_log_path(acct.log_path.c_str(), log_tag, log_path, sizeof log_path);
    pitlane::WireLog log(log_path, 3);

    pitlane::MdRawTape tape;
    if (!tape.open(dir, name, static_cast<int>(conf.collector_flush_ms))) {
        std::fprintf(stderr, "[collector] tape open %s/%s failed\n", dir, name);
        return 2;
    }
    char share_path[600];
    std::snprintf(share_path, sizeof share_path, "%s/mp_share.bin", acct.work_dir.c_str());
    pitlane::MapInfo share_map{};
    MpShare* share = mp_share_open(share_path, true, &share_map);
    if (!share) log.log(1, pitlane::lit("[collector] share open failed; console control disabled"));

    std::atomic<uint8_t> capture{1};
    CollectorSink sink{&tape, &capture};
    log.log(2, pitlane::lit("[collector] start dir="), dir, pitlane::lit(" name="), name,
            pitlane::lit(" gw="), gw_id, pitlane::lit(" flush_ms="),
            static_cast<int>(conf.collector_flush_ms), pitlane::lit(" instruments="),
            static_cast<int>(acct.instruments.size()));

    // Any built-in adapter that exposes its raw feed can drive a collector;
    // the factory owns the venue-specific client, the role only binds a tap.
    std::string aerr;
    auto md_owner = pitlane::trading::adapter_make_md(adapter, adapter_conf, acct, aerr);
    if (!md_owner) {
        log.log(0, pitlane::lit("[collector] md adapter "), aerr.c_str());
        tape.close();
        if (share) pitlane::map_release(&share_map);
        return 2;
    }
    pitlane::LiveMd& md = *md_owner;
    if (!md.collector_capable()) {
        log.log(0, pitlane::lit("[collector] adapter "), adapter ? adapter : "", pitlane::lit(" has no raw feed"));
        tape.close();
        if (share) pitlane::map_release(&share_map);
        return 2;
    }
    md.set_log(&log);
    md.set_collector(true);
    md.set_raw_fn(&collector_tap, &sink);
    if (!md.set_up()) {
        log.log(0, pitlane::lit("[collector] md set_up rejected"));
        tape.close();
        if (share) pitlane::map_release(&share_map);
        return 1;
    }
    md.pre_run();

    uint32_t cmd_seen = start_seq;
    uint8_t cmd_action = 0;
    bool want = true;
    bool restart_now = false;
    int64_t last_state = 0;
    int64_t last_beat = 0;
    while (!stop->load(std::memory_order_acquire)) {
        if (share && !role_supervised() && mp_gw_cmd(share, gw_id, cmd_seen, cmd_action)) {
            if (cmd_action == 2) {
                restart_now = true;
                break;
            }
            want = cmd_action != 0;
            capture.store(want ? 1 : 0, std::memory_order_release);
            last_state = 0;
            log.log(2, pitlane::lit("[collector] capture "), want ? "on" : "off");
        }
        const int64_t now = now_us();
        if (share && (last_state == 0 || now - last_state >= 1000000)) {
            last_state = now;
            mp_gw_state(share, gw_id, static_cast<uint32_t>(acfg.acct > 0 ? acfg.acct : 0),
                        static_cast<uint8_t>(pitlane::kGwCollector),
                        static_cast<uint8_t>(want ? pitlane::kGwRunning : pitlane::kGwStopped),
                        tape.events(), tape.prints(), tape.dropped(), tape.bytes(), sys_conf);
        }
        md.loop_task();
        if (now - last_beat >= 10000000) {
            last_beat = now;
            log.log(2, pitlane::lit("[collector] events="), tape.events(), pitlane::lit(" prints="),
                    tape.prints(), pitlane::lit(" dropped="), tape.dropped(), pitlane::lit(" bytes="),
                    tape.bytes());
        }
        if (md.failed()) {
            log.log(0, pitlane::lit("[collector] md login failed"));
            break;
        }
        timespec ts{0, 200000};
        nanosleep(&ts, nullptr);
    }
    md.request_stop();
    md.post_run();
    if (share) {
        mp_gw_state(share, gw_id, static_cast<uint32_t>(acfg.acct > 0 ? acfg.acct : 0),
                    static_cast<uint8_t>(pitlane::kGwCollector),
                    static_cast<uint8_t>(pitlane::kGwStopped), tape.events(), tape.prints(),
                    tape.dropped(), tape.bytes(), sys_conf);
        pitlane::map_release(&share_map);
    }
    char last_path[1024];
    std::snprintf(last_path, sizeof last_path, "%s", tape.current_path());
    tape.close();
    std::printf("[collector] %s/%s events=%llu prints=%llu dropped=%llu bytes=%llu path=%s\n", dir, name,
                static_cast<unsigned long long>(tape.events()),
                static_cast<unsigned long long>(tape.prints()),
                static_cast<unsigned long long>(tape.dropped()),
                static_cast<unsigned long long>(tape.bytes()), last_path);
    log.log(2, pitlane::lit("[collector] stop events="), tape.events(), pitlane::lit(" prints="),
            tape.prints(), pitlane::lit(" dropped="), tape.dropped());
    log.flush();
    if (restart_now) {
        if (share) mp_gw_cmd_clear(share, gw_id);
        role_reexec("collector");
    }
    return md.failed() ? 1 : 0;
}

// Collector host. The console's start/stop command is written into the shared
// gateway board; this local agent turns it into an actual process. One host can
// run any number of collector rows: each child gets `--gw-id`, its own output
// directory (under <work_dir>/md_raw/<id>) and its own log. The host is itself
// a role, so --mp forks it whenever gateways.conf declares a collector row and
// a standalone deployment can run it under systemd.
struct CollectorHostRow {
    char id[24]{};
    char adapter_conf[512]{};
    bool autostart{false};
    pid_t pid{-1};
    bool stopping{false};
    int64_t stop_deadline_us{0};
    uint32_t seen{0};
};

inline uint32_t collector_host_seen(MpShare* sh, const char* id) noexcept {
    GwCmdShare c{};
    return sh && sh->gw_cmds.find(id, c) ? c.seq : 0;
}

// Republish a row without erasing the counters the child last reported.
inline void collector_host_state(MpShare* sh, const char* id, uint8_t state) noexcept {
    if (!sh) return;
    uint64_t ev = 0, pr = 0, dr = 0, by = 0;
    GwShare rows[kGwCap];
    const int n = sh->local_gw.snapshot(rows, kGwCap);
    for (int i = 0; i < n; ++i) {
        if (std::strcmp(rows[i].id, id) != 0) continue;
        ev = rows[i].events;
        pr = rows[i].prints;
        dr = rows[i].dropped;
        by = rows[i].bytes;
        break;
    }
    mp_gw_state(sh, id, 0, static_cast<uint8_t>(pitlane::kGwCollector), state, ev, pr, dr, by);
}

inline int run_collector_host_role(const pitlane::Account& acct, const char* conf_path,
                                   const char* gw_path, std::atomic<bool>* stop) {
    pitlane::GatewayRegistry gw;
    if (!gw_path || !gw.load(gw_path)) {
        std::fprintf(stderr, "[collector-host] load %s failed\n", gw_path ? gw_path : "(null)");
        return 2;
    }
    CollectorHostRow rows[kGwCap]{};
    int n = 0;
    for (int i = 0; i < gw.count() && n < kGwCap; ++i) {
        const pitlane::GwSpec& s = gw.spec(i);
        if (s.kind != pitlane::kGwCollector) continue;
        std::snprintf(rows[n].id, sizeof rows[n].id, "%s", s.id);
        std::snprintf(rows[n].adapter_conf, sizeof rows[n].adapter_conf, "%s", s.conf);
        rows[n].autostart = s.auto_start;
        ++n;
    }
    if (n == 0) {
        std::fprintf(stderr, "[collector-host] %s declares no collector row\n", gw_path);
        return 2;
    }
    if (!conf_path || !conf_path[0]) {
        std::fprintf(stderr, "[collector-host] missing account conf\n");
        return 2;
    }
    if (!role_mkdir(acct.work_dir.c_str())) {
        std::fprintf(stderr, "[collector-host] work dir %s\n", acct.work_dir.c_str());
        return 2;
    }
    char log_path[600];
    role_log_path(acct.log_path.c_str(), "collector-host", log_path, sizeof log_path);
    pitlane::WireLog log(log_path, 3);

    char exe[1024];
    const ssize_t link = ::readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (link > 0) {
        exe[link] = 0;
    } else {
        std::snprintf(exe, sizeof exe, "pitlane_trading");
    }

    char share_path[600];
    std::snprintf(share_path, sizeof share_path, "%s/mp_share.bin", acct.work_dir.c_str());
    pitlane::MapInfo share_map{};
    MpShare* share = mp_share_open(share_path, true, &share_map);
    if (!share) {
        std::fprintf(stderr, "[collector-host] share %s open failed\n", share_path);
        return 2;
    }

    // Absorb commands left over from an earlier run before auto-starting, so a
    // stale Stop cannot kill a collector the operator just booted.
    for (int i = 0; i < n; ++i) rows[i].seen = collector_host_seen(share, rows[i].id);

    auto spawn = [&](CollectorHostRow& r) -> bool {
        const pid_t pid = ::fork();
        if (pid < 0) {
            std::fprintf(stderr, "[collector-host] fork %s: %s\n", r.id, std::strerror(errno));
            return false;
        }
        if (pid == 0) {
            char seq_buf[16];
            std::snprintf(seq_buf, sizeof seq_buf, "%u", static_cast<unsigned>(r.seen));
            char* av[12];
            int k = 0;
            av[k++] = exe;
            av[k++] = const_cast<char*>("--role");
            av[k++] = const_cast<char*>("collector");
            av[k++] = const_cast<char*>("--gw-id");
            av[k++] = r.id;
            av[k++] = const_cast<char*>("--gw-seq");
            av[k++] = seq_buf;
            if (r.adapter_conf[0]) {
                av[k++] = const_cast<char*>("--adapter-conf");
                av[k++] = r.adapter_conf;
            }
            av[k++] = const_cast<char*>(conf_path);
            av[k] = nullptr;
            ::execv(exe, av);
            std::fprintf(stderr, "[collector-host] exec %s failed: %s\n", r.id, std::strerror(errno));
            ::_exit(127);
        }
        r.pid = pid;
        log.log(2, pitlane::lit("[collector-host] spawn id="), r.id, pitlane::lit(" pid="),
                static_cast<int>(pid));
        return true;
    };

    auto reap = [&]() {
        for (;;) {
            int status = 0;
            const pid_t got = ::waitpid(-1, &status, WNOHANG);
            if (got <= 0) break;
            for (int i = 0; i < n; ++i) {
                CollectorHostRow& r = rows[i];
                if (r.pid != got) continue;
                const bool intended = r.stopping;
                const bool clean = WIFEXITED(status) && WEXITSTATUS(status) == 0;
                r.pid = -1;
                r.stopping = false;
                r.stop_deadline_us = 0;
                collector_host_state(share, r.id, (intended || clean) ? pitlane::kGwStopped
                                                                      : pitlane::kGwFailed);
                log.log(2, pitlane::lit("[collector-host] reap id="), r.id, pitlane::lit(" status="),
                        status);
                break;
            }
        }
    };

    for (int i = 0; i < n; ++i) {
        if (!rows[i].autostart) continue;
        if (spawn(rows[i])) {
            collector_host_state(share, rows[i].id, pitlane::kGwStarting);
        } else {
            collector_host_state(share, rows[i].id, pitlane::kGwFailed);
        }
    }
    log.log(2, pitlane::lit("[collector-host] start rows="), n, pitlane::lit(" gw="), gw_path);

    while (!stop->load(std::memory_order_acquire)) {
        reap();
        const int64_t now = now_us();
        for (int i = 0; i < n; ++i) {
            CollectorHostRow& r = rows[i];
            uint8_t action = 0;
            if (mp_gw_cmd(share, r.id, r.seen, action)) {
                if (action) {
                    if (r.pid > 0) {
                        // The child owns capture; its Start just resumes it.
                        log.log(2, pitlane::lit("[collector-host] already running id="), r.id);
                    } else if (spawn(r)) {
                        collector_host_state(share, r.id, pitlane::kGwStarting);
                    } else {
                        collector_host_state(share, r.id, pitlane::kGwFailed);
                    }
                } else if (r.pid > 0) {
                    ::kill(r.pid, SIGTERM);
                    r.stopping = true;
                    r.stop_deadline_us = now + 10000000;
                    log.log(2, pitlane::lit("[collector-host] stop id="), r.id, pitlane::lit(" pid="),
                            static_cast<int>(r.pid));
                } else {
                    collector_host_state(share, r.id, pitlane::kGwStopped);
                }
            }
            if (r.pid > 0 && r.stopping && now >= r.stop_deadline_us) {
                log.log(0, pitlane::lit("[collector-host] kill id="), r.id, pitlane::lit(" pid="),
                        static_cast<int>(r.pid));
                ::kill(r.pid, SIGKILL);
            }
        }
        timespec ts{0, 100000000};
        nanosleep(&ts, nullptr);
    }

    for (int i = 0; i < n; ++i) {
        if (rows[i].pid <= 0) continue;
        rows[i].stopping = true;
        ::kill(rows[i].pid, SIGTERM);
    }
    const int64_t deadline = now_us() + 10000000;
    for (;;) {
        reap();
        bool alive = false;
        for (int i = 0; i < n; ++i) {
            if (rows[i].pid > 0) alive = true;
        }
        if (!alive) break;
        if (now_us() >= deadline) {
            for (int i = 0; i < n; ++i) {
                if (rows[i].pid > 0) ::kill(rows[i].pid, SIGKILL);
            }
        }
        timespec ts{0, 50000000};
        nanosleep(&ts, nullptr);
    }
    reap();
    for (int i = 0; i < n; ++i) collector_host_state(share, rows[i].id, pitlane::kGwStopped);
    log.log(2, pitlane::lit("[collector-host] stop"));
    log.flush();
    pitlane::map_release(&share_map);
    return 0;
}

}  // namespace trading_mp
