#include "pitlane/clear/clearing.hpp"
#include "pitlane/clear/report.hpp"
#include "pitlane/clear/statement.hpp"
#include "pitlane/ops/accounts.hpp"
#include "pitlane/ops/alarm.hpp"
#include "pitlane/ops/app_list.hpp"
#include "pitlane/ops/role_beat.hpp"
#include "pitlane/ops/auth.hpp"
#include "pitlane/ops/canary.hpp"
#include "pitlane/ops/command.hpp"
#include "pitlane/ops/control.hpp"
#include "pitlane/ops/data_fuse.hpp"
#include "pitlane/ops/data_quality.hpp"
#include "pitlane/ops/gateway.hpp"
#include "pitlane/ops/group_risk.hpp"
#include "pitlane/ops/health.hpp"
#include "pitlane/ops/host.hpp"
#include "pitlane/ops/http.hpp"
#include "pitlane/ops/instruments.hpp"
#include "pitlane/ops/logsearch.hpp"
#include "pitlane/ops/monitor_board.hpp"
#include "pitlane/ops/replayctl.hpp"
#include "pitlane/ops/risk_axis.hpp"
#include "pitlane/ops/seats.hpp"
#include "pitlane/ops/series.hpp"
#include "pitlane/ops/session_board.hpp"
#include "pitlane/ops/session_gate.hpp"
#include "pitlane/ops/sha256.hpp"
#include "pitlane/ops/status.hpp"
#include "pitlane/ops/strategy.hpp"
#include "pitlane/ops/breaker.hpp"
#include "pitlane/order/risk_guard.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <thread>

static int g_fails = 0;

static void expect(bool cond, const char* what) {
    if (cond)
        return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++g_fails;
}

// Tests can run concurrently (ctest -j), so every scratch file carries the pid.
static void ci_path(char* out, int cap, const char* base) {
    std::snprintf(out, static_cast<std::size_t>(cap), "%s.%ld", base, static_cast<long>(::getpid()));
}

static void check_status() {
    pitlane::StatusBoard<4> board;
    pitlane::StatusSnapshot in{};
    in.seq = 1;
    in.state = 1;
    in.fills = 42;
    std::snprintf(in.note, sizeof in.note, "hello");
    board.publish(in);
    pitlane::StatusSnapshot out{};
    expect(board.read(out), "status read");
    expect(out.seq == 1 && out.state == 1 && out.fills == 42 && std::strcmp(out.note, "hello") == 0,
           "status roundtrip");
    expect(board.version() == 2, "status version");

    in.seq = 2;
    in.fills = 43;
    in.ack_timeouts = 3;
    in.life_timeouts = 4;
    in.pull_timeouts = 5;
    board.publish(in);
    expect(board.read(out) && out.seq == 2 && out.fills == 43, "status second publish");
    expect(out.ack_timeouts == 3 && out.life_timeouts == 4 && out.pull_timeouts == 5, "status timeouts");
    expect(sizeof(pitlane::StatusSnapshot) < 1024, "status stays compact");
    expect(board.version() == 4, "status version monotonic");

    std::atomic<int> ok{0};
    std::atomic<int> seen{0};
    std::atomic<bool> done{false};
    auto reader = [&]() {
        bool got = false;
        while (!done.load(std::memory_order_acquire)) {
            pitlane::StatusSnapshot s{};
            if (board.read(s) && s.seq > 0) {
                ok.fetch_add(1, std::memory_order_relaxed);
                got = true;
            }
        }
        if (got)
            seen.fetch_add(1, std::memory_order_release);
    };
    std::thread r1(reader);
    std::thread r2(reader);
    for (int i = 0; i < 4000; ++i) {
        pitlane::StatusSnapshot s{};
        s.seq = static_cast<uint64_t>(i + 10);
        s.fills = i;
        board.publish(s);
    }
    // The board keeps a valid snapshot published, so a reader that gets
    // scheduled late still observes one. Wait (bounded) for both of them
    // before tearing the threads down.
    for (int spin = 0; spin < 4000000 && seen.load(std::memory_order_acquire) < 2; ++spin) {
        std::this_thread::yield();
    }
    done.store(true, std::memory_order_release);
    r1.join();
    r2.join();
    expect(ok.load() > 0, "status concurrent readers");
}

static void check_channel() {
    pitlane::OpsChannel<8> ch;
    expect(ch.alloc_seq() == 1 && ch.alloc_seq() == 2, "channel seq");
    pitlane::OpsCommand c{};
    c.seq = 7;
    c.id = 9;
    c.kind = static_cast<uint8_t>(pitlane::OpsKind::Direct);
    expect(ch.submit(c), "channel submit");
    pitlane::OpsCommand got{};
    expect(ch.take(got) && got.seq == 7 && got.kind == c.kind, "channel take");

    pitlane::OpsResult r{};
    r.seq = 7;
    r.id = 9;
    r.code = pitlane::kOpsOk;
    ch.ack(r, 123);
    pitlane::OpsResult rout{};
    expect(ch.result(7, rout) && rout.code == pitlane::kOpsOk && rout.id == 9, "channel result");
    expect(!ch.result(8, rout), "channel missing result");

    pitlane::OpsAuditRec recs[4]{};
    expect(ch.recent_audit(recs, 4) == 1 && recs[0].seq == 7 && recs[0].kind == 0, "channel audit");

    // The send ring keeps one slot open; Cap - 1 entries fit.
    pitlane::OpsChannel<8> full;
    int accepted = 0;
    for (int i = 0; i < 16; ++i) {
        pitlane::OpsCommand x{};
        x.seq = static_cast<uint64_t>(i + 1);
        x.kind = 1;
        if (full.submit(x))
            ++accepted;
    }
    expect(accepted == 7, "channel full rejects");
}

namespace {

int64_t g_net1 = 0;
int64_t g_net2 = 0;
int g_sent = 0;
int g_send_rc = 0;
int g_resume_risk_calls = 0;
uint64_t g_cancel_tag = 0;
pitlane::Intent g_last{};

int cancel_one_cb(void*, uint64_t tag) {
    g_cancel_tag = tag;
    return tag == 9 ? 1 : 0;
}

void resume_risk_cb(void*) { ++g_resume_risk_calls; }

int send_cb(void*, const pitlane::Intent& in) {
    ++g_sent;
    g_last = in;
    if (g_send_rc != 0)
        return g_send_rc;
    int64_t& net = in.name == 2 ? g_net2 : g_net1;
    net += in.side == 1 ? in.qty : -in.qty;
    return 0;
}

// Stands in for the strategy side of the short restriction.
const char* short_reason_cb(void*) {
    return "short not allowed on 1 (0 available)";
}

void top_cb(void*, uint32_t, pitlane::ManualQuote& q) {
    q.bid = 1000;
    q.ask = 1001;
}

int64_t net_cb(void*, uint32_t, uint32_t name) {
    return name == 2 ? g_net2 : g_net1;
}

bool reload_cb(void* user, pitlane::OpsPolicy& out) {
    auto* pol = static_cast<pitlane::OpsPolicy*>(user);
    out = *pol;
    return true;
}

int run_control();

} // namespace

static void check_control() {
    expect(run_control() == 0, "control plane");
}

namespace {

pitlane::OpsResult drain(pitlane::ControlPlane& cp, pitlane::OpsChannel<256>& ch, uint64_t seq, int64_t now) {
    pitlane::RiskInputs in{};
    in.now_us = now;
    in.last_tick_us = now;
    in.md_up = true;
    in.td_up = true;
    pitlane::StatusSnapshot snap{};
    cp.on_beat(now, in, snap);
    pitlane::OpsResult r{};
    (void)ch.result(seq, r);
    return r;
}

int run_control() {
    pitlane::OpsChannel<256> ch;
    pitlane::Rms rms;
    pitlane::OpsPolicy pol{};
    pol.max_manual_qty = 10;
    pol.max_manual_notional = 100000000;
    pol.max_manual_per_min = 100;
    pitlane::ControlPlane cp;
    cp.open(&ch, &rms, pol);
    pitlane::IdMint mint(1, 1);
    cp.set_mint(&mint);
    cp.set_account(1);
    cp.set_send(send_cb, nullptr);
    cp.set_top(top_cb, nullptr);
    cp.set_net(net_cb, nullptr);

    g_net1 = 0;
    g_net2 = 0;
    g_sent = 0;
    int64_t now = 1000000;

    pitlane::OpsCommand d{};
    d.seq = ch.alloc_seq();
    d.id = 1;
    d.kind = static_cast<uint8_t>(pitlane::OpsKind::Direct);
    d.side = 1;
    d.name = 1;
    d.qty = 2;
    expect(ch.submit(d), "control submit direct");
    pitlane::OpsResult r = drain(cp, ch, d.seq, now);
    expect(r.code == pitlane::kOpsOk && g_sent == 1, "control direct accepted");
    expect(g_last.name == 1 && g_last.qty == 2 && g_last.px == 1001 && g_last.style == 3, "control direct intent");
    expect(g_last.tag != 0, "control direct tag");

    // A strategy-side rejection reason must reach the ticket ack.
    cp.set_reason(short_reason_cb, nullptr);
    g_send_rc = 1;
    d.seq = ch.alloc_seq();
    d.qty = 1;
    expect(ch.submit(d), "control submit rejected direct");
    r = drain(cp, ch, d.seq, now);
    expect(r.code == pitlane::kOpsRisk && std::strstr(r.msg, "short not allowed") != nullptr, "control reject reason");
    g_send_rc = 0;

    d.seq = ch.alloc_seq();
    d.qty = 1;
    d.acct = 2;
    expect(ch.submit(d), "control submit acct");
    r = drain(cp, ch, d.seq, now);
    expect(r.code == pitlane::kOpsOk && g_last.acct == 2, "control account override");
    d.acct = 0;

    // A direct close carries its offset and an unknown offset is refused.
    d.seq = ch.alloc_seq();
    d.off = static_cast<uint8_t>(pitlane::Off::CloseToday);
    expect(ch.submit(d), "control submit close today");
    r = drain(cp, ch, d.seq, now);
    expect(r.code == pitlane::kOpsOk && g_last.off == pitlane::Off::CloseToday, "control offset forwarded");
    d.seq = ch.alloc_seq();
    d.off = 9;
    expect(ch.submit(d), "control submit bad offset");
    r = drain(cp, ch, d.seq, now);
    expect(r.code == pitlane::kOpsBadReq, "control bad offset refused");
    d.off = 0;

    d.seq = ch.alloc_seq();
    d.qty = 11;
    expect(ch.submit(d), "control submit over limit");
    r = drain(cp, ch, d.seq, now);
    expect(r.code == pitlane::kOpsRisk, "control qty limit");
    expect(r.msg[0] != 0 && std::strstr(r.msg, "qty") != nullptr, "control reject reason");

    pitlane::OpsCommand pause{};
    pause.seq = ch.alloc_seq();
    pause.kind = static_cast<uint8_t>(pitlane::OpsKind::Pause);
    expect(ch.submit(pause), "control submit pause");
    r = drain(cp, ch, pause.seq, now);
    expect(r.code == pitlane::kOpsOk && cp.paused(), "control pause");

    d.seq = ch.alloc_seq();
    d.qty = 1;
    expect(ch.submit(d), "control submit paused direct");
    r = drain(cp, ch, d.seq, now);
    expect(r.code == pitlane::kOpsHalted, "control paused rejects");

    pitlane::OpsCommand resume{};
    resume.seq = ch.alloc_seq();
    resume.kind = static_cast<uint8_t>(pitlane::OpsKind::Resume);
    expect(ch.submit(resume), "control submit resume");
    r = drain(cp, ch, resume.seq, now);
    expect(r.code == pitlane::kOpsOk && !cp.paused(), "control resume");

    cp.set_cancel_tag(cancel_one_cb, nullptr);
    g_cancel_tag = 0;
    pitlane::OpsCommand one{};
    one.seq = ch.alloc_seq();
    one.kind = static_cast<uint8_t>(pitlane::OpsKind::CancelOne);
    one.id = 9;
    expect(ch.submit(one), "control submit cancel one");
    r = drain(cp, ch, one.seq, now);
    expect(r.code == pitlane::kOpsOk && g_cancel_tag == 9, "control cancel one");
    one.seq = ch.alloc_seq();
    one.id = 8;
    expect(ch.submit(one), "control submit missing cancel one");
    r = drain(cp, ch, one.seq, now);
    expect(r.code == pitlane::kOpsBadReq, "control cancel one missing");
    one.seq = ch.alloc_seq();
    one.id = 0;
    expect(ch.submit(one), "control submit cancel one zero");
    r = drain(cp, ch, one.seq, now);
    expect(r.code == pitlane::kOpsBadReq, "control cancel one zero tag");
    cp.set_cancel_tag(nullptr, nullptr);

    pitlane::OpsCommand halt{};
    halt.seq = ch.alloc_seq();
    halt.kind = static_cast<uint8_t>(pitlane::OpsKind::Halt);
    expect(ch.submit(halt), "control submit halt");
    r = drain(cp, ch, halt.seq, now);
    expect(r.code == pitlane::kOpsOk && cp.halted() && rms.halted(), "control halt");

    d.seq = ch.alloc_seq();
    d.qty = 1;
    expect(ch.submit(d), "control submit halted direct");
    r = drain(cp, ch, d.seq, now);
    expect(r.code == pitlane::kOpsHalted, "control halted rejects");

    g_resume_risk_calls = 0;
    cp.set_resume_risk(resume_risk_cb, nullptr);
    pitlane::OpsCommand rr{};
    rr.seq = ch.alloc_seq();
    rr.kind = static_cast<uint8_t>(pitlane::OpsKind::ResumeRisk);
    expect(ch.submit(rr), "control submit resume risk");
    r = drain(cp, ch, rr.seq, now);
    expect(r.code == pitlane::kOpsOk && !cp.halted() && !rms.halted(), "control resume risk");
    expect(g_resume_risk_calls == 1, "control resume risk hook");
    cp.set_resume_risk(nullptr, nullptr);

    pitlane::OpsCommand rl{};
    rl.seq = ch.alloc_seq();
    rl.kind = static_cast<uint8_t>(pitlane::OpsKind::RiskLimits);
    rl.limits.max_order_qty = 3;
    expect(ch.submit(rl), "control submit risk limits");
    r = drain(cp, ch, rl.seq, now);
    expect(r.code == pitlane::kOpsOk && rms.limits().max_order_qty == 3, "control risk limits applied");
    rl.seq = ch.alloc_seq();
    rl.limits.max_order_qty = 0;
    expect(ch.submit(rl), "control submit risk limits reset");
    r = drain(cp, ch, rl.seq, now);
    expect(r.code == pitlane::kOpsOk && rms.limits().max_order_qty == 0, "control risk limits reset");

    pitlane::OpsPolicy next = pol;
    next.max_manual_qty = 5;
    cp.set_reload(reload_cb, &next);
    pitlane::OpsCommand reload{};
    reload.seq = ch.alloc_seq();
    reload.kind = static_cast<uint8_t>(pitlane::OpsKind::Reload);
    expect(ch.submit(reload), "control submit reload");
    const uint32_t before = cp.config_version();
    r = drain(cp, ch, reload.seq, now);
    expect(r.code == pitlane::kOpsOk && cp.config_version() == before + 1, "control reload version");

    d.seq = ch.alloc_seq();
    d.qty = 6;
    expect(ch.submit(d), "control submit reloaded limit");
    r = drain(cp, ch, d.seq, now);
    expect(r.code == pitlane::kOpsRisk, "control reloaded limit");

    // Basket converges to a target position and retires itself.
    g_net1 = 0;
    g_net2 = 0;
    g_sent = 0;
    cp.set_reload(nullptr, nullptr);
    pitlane::OpsCommand bk{};
    bk.seq = ch.alloc_seq();
    bk.id = 77;
    bk.kind = static_cast<uint8_t>(pitlane::OpsKind::Basket);
    bk.legs = 2;
    bk.basket[0].name = 1;
    bk.basket[0].target = 3;
    bk.basket[1].name = 2;
    bk.basket[1].target = -2;
    expect(ch.submit(bk), "control submit basket");
    r = drain(cp, ch, bk.seq, now);
    expect(r.code == pitlane::kOpsOk, "control basket accepted");
    expect(cp.manual().baskets_active() == 1, "control basket active");
    now += 300000;
    pitlane::RiskInputs in{};
    in.now_us = now;
    in.last_tick_us = now;
    pitlane::StatusSnapshot snap{};
    cp.on_beat(now, in, snap);
    expect(g_sent == 2 && g_net1 == 3 && g_net2 == -2, "control basket children");
    now += 300000;
    cp.on_beat(now, in, snap);
    expect(cp.manual().baskets_active() == 0, "control basket done");

    // TWAP slices the parent over the horizon.
    g_net1 = 0;
    g_net2 = 0;
    g_sent = 0;
    pitlane::OpsCommand al{};
    al.seq = ch.alloc_seq();
    al.id = 88;
    al.kind = static_cast<uint8_t>(pitlane::OpsKind::Algo);
    al.name = 1;
    al.side = 2;
    al.qty = 4;
    al.horizon_us = 4000000;
    al.slice_us = 1000000;
    expect(ch.submit(al), "control submit algo");
    r = drain(cp, ch, al.seq, now);
    expect(r.code == pitlane::kOpsOk && cp.manual().algos_active() == 1, "control algo accepted");
    int slices = 0;
    for (int i = 0; i < 4; ++i) {
        now += 1000000;
        cp.on_beat(now, in, snap);
        if (g_last.side == 2)
            ++slices;
    }
    expect(g_sent == 4 && cp.manual().algos_active() == 0, "control algo slices");
    (void)slices;

    pitlane::OpsCommand stop{};
    stop.seq = ch.alloc_seq();
    stop.kind = static_cast<uint8_t>(pitlane::OpsKind::Stop);
    expect(ch.submit(stop), "control submit stop");
    r = drain(cp, ch, stop.seq, now);
    expect(r.code == pitlane::kOpsOk && cp.stopping() && cp.state() == 4, "control stop");
    return 0;
}

} // namespace

static void check_risk_guard() {
    pitlane::OpsPolicy pol{};
    pitlane::RiskGuard g;
    pol.max_daily_loss = 1000;
    pol.max_drawdown_ppm = 100000;
    pol.max_reject_ppm = 300000;
    pol.stale_tick_us = 5000000;
    g.set(pol);

    pitlane::RiskInputs in{};
    in.now_us = 10000000;
    in.last_tick_us = in.now_us;
    in.peak_equity = 1000;
    in.equity = 1000;
    pitlane::RiskEvent ev{};
    expect(g.evaluate(in, ev) == pitlane::RiskAction::Ok, "risk ok");

    in.daily_pnl = -1000;
    expect(g.evaluate(in, ev) == pitlane::RiskAction::Halt && ev.code == pitlane::kRiskDailyLoss, "risk daily loss");
    in.daily_pnl = 0;
    expect(g.evaluate(in, ev) == pitlane::RiskAction::Halt, "risk halt sticky");
    g.resume();
    expect(g.evaluate(in, ev) == pitlane::RiskAction::Ok, "risk resume");

    in.equity = 800;
    expect(g.evaluate(in, ev) == pitlane::RiskAction::Halt && ev.code == pitlane::kRiskDrawdown, "risk drawdown");
    g.resume();
    in.equity = 1000;

    in.orders = 100;
    in.rejects = 40;
    expect(g.evaluate(in, ev) == pitlane::RiskAction::BlockNew && ev.code == pitlane::kRiskRejectRate, "risk rejects");
    in.rejects = 0;
    expect(g.evaluate(in, ev) == pitlane::RiskAction::Ok, "risk rejects cleared");

    in.md_up = false;
    expect(g.evaluate(in, ev) == pitlane::RiskAction::BlockNew && ev.code == pitlane::kRiskMdDown, "risk md down");
    in.md_up = true;
    in.td_up = false;
    expect(g.evaluate(in, ev) == pitlane::RiskAction::BlockNew && ev.code == pitlane::kRiskTdDown, "risk td down");
    in.td_up = true;

    in.last_tick_us = in.now_us - 6000000;
    expect(g.evaluate(in, ev) == pitlane::RiskAction::BlockNew && ev.code == pitlane::kRiskStaleTick, "risk stale");

    // The master switch disables the automatic guard, clears its latches, and
    // leaves manual halt/resume independent.
    pol.risk_guard = 0;
    g.set(pol);
    in.last_tick_us = 0;
    in.md_up = false;
    in.td_up = false;
    in.daily_pnl = -999999;
    in.equity = 1;
    expect(g.evaluate(in, ev) == pitlane::RiskAction::Ok, "risk guard switch off");
    in.now_us += 1000;
    expect(g.evaluate(in, ev) == pitlane::RiskAction::Ok, "risk guard stays off");
    pol.risk_guard = 1;
    g.set(pol);
    in.daily_pnl = 0;
    in.equity = 1000;
    in.orders = 0;
    in.rejects = 0;
    in.md_up = true;
    in.td_up = true;
    in.last_tick_us = in.now_us;
    expect(g.evaluate(in, ev) == pitlane::RiskAction::Ok, "risk guard switch on");
}

static void check_strategy_breaker() {
    pitlane::StrategyBreaker b;
    expect(!b.on_result(true, true, 3, 1000000, 100), "breaker reject 1");
    expect(b.streak() == 1 && b.trips() == 0, "breaker streak 1");
    expect(!b.on_result(false, true, 3, 1000000, 101), "breaker accept resets");
    expect(b.streak() == 0, "breaker accept reset value");
    expect(!b.on_result(true, true, 3, 1000000, 102), "breaker reject 1 again");
    expect(!b.on_result(true, true, 3, 1000000, 103), "breaker reject 2");
    expect(b.on_result(true, true, 3, 1000000, 104), "breaker trips at limit");
    expect(b.trips() == 1 && b.pause_until_us() == 1000104, "breaker trip state");
    expect(b.paused(true, 1000103), "breaker paused before end");
    expect(!b.paused(true, 1000104), "breaker resumes at cooldown end");
    expect(!b.paused(false, 1000103), "breaker disabled ignores pause");
    // A disabled breaker never trips and resets any accumulated streak.
    expect(!b.on_result(true, false, 1, 1000000, 105), "breaker disabled reject");
    b.reset();
    expect(b.on_result(true, true, 1, 0, 106), "breaker zero cooldown trips");
    expect(b.trips() == 1 && b.paused(true, 106) == false, "breaker zero cooldown immediate resume");
    expect(!b.on_result(true, true, 100, 500, 200), "breaker higher limit accepts early");
    expect(b.streak() == 1, "breaker higher limit streak");
}

namespace {

bool http_handler(void*, const pitlane::HttpReq& req, pitlane::HttpResp& resp) {
    if (std::strcmp(req.path, "/api/status") == 0) {
        static const char kJson[] = "{\"ok\":1}";
        resp.json(200, kJson, sizeof kJson - 1);
        return true;
    }
    if (std::strcmp(req.path, "/api/echo") == 0 && req.body_len == 4 && std::strncmp(req.body, "abcd", 4) == 0 &&
        req.body[4] == '\0') {
        resp.json(200, req.body, req.body_len);
        return true;
    }
    return false;
}

int http_get(uint16_t port, const char* req, char* out, int cap) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        ::close(fd);
        return -1;
    }
    const std::size_t n = std::strlen(req);
    if (::send(fd, req, n, 0) != static_cast<ssize_t>(n)) {
        ::close(fd);
        return -1;
    }
    int total = 0;
    for (;;) {
        const ssize_t got = ::recv(fd, out + total, static_cast<std::size_t>(cap - 1 - total), 0);
        if (got <= 0)
            break;
        total += static_cast<int>(got);
        if (total >= cap - 1)
            break;
    }
    out[total] = 0;
    ::close(fd);
    return total;
}

// Sends the head, waits so the body lands in a second segment, then sends it.
int http_post_split(uint16_t port, const char* head, const char* body, char* out, int cap) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        ::close(fd);
        return -1;
    }
    const std::size_t nh = std::strlen(head);
    const std::size_t nb = std::strlen(body);
    if (::send(fd, head, nh, 0) != static_cast<ssize_t>(nh)) {
        ::close(fd);
        return -1;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (::send(fd, body, nb, 0) != static_cast<ssize_t>(nb)) {
        ::close(fd);
        return -1;
    }
    int total = 0;
    for (;;) {
        const ssize_t got = ::recv(fd, out + total, static_cast<std::size_t>(cap - 1 - total), 0);
        if (got <= 0)
            break;
        total += static_cast<int>(got);
        if (total >= cap - 1)
            break;
    }
    out[total] = 0;
    ::close(fd);
    return total;
}

} // namespace

static void check_http() {
    pitlane::HttpServer srv;
    expect(srv.start(0, http_handler, nullptr, nullptr), "http start");
    expect(srv.port() != 0, "http ephemeral port");
    char buf[2048];
    const int n = http_get(srv.port(), "GET /api/status HTTP/1.1\r\nHost: x\r\n\r\n", buf, sizeof buf);
    expect(n > 0 && std::strstr(buf, "200 OK") && std::strstr(buf, "{\"ok\":1}"), "http status");
    const int m =
        http_get(srv.port(), "POST /api/echo HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\n\r\nabcd", buf, sizeof buf);
    expect(m > 0 && std::strstr(buf, "200 OK") && std::strstr(buf, "abcd"), "http post body");
    const int e =
        http_get(srv.port(), "POST /api/status HTTP/1.1\r\nHost: x\r\nContent-Length: 0\r\n\r\n", buf, sizeof buf);
    expect(e > 0 && std::strstr(buf, "200 OK") && std::strstr(buf, "{\"ok\":1}"), "http empty post");
    const int s = http_post_split(srv.port(), "POST /api/echo HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\n\r\n", "abcd",
                                  buf, sizeof buf);
    expect(s > 0 && std::strstr(buf, "200 OK") && std::strstr(buf, "abcd"), "http split body terminated");
    const int b = http_get(srv.port(), "GET / HTTP/1.1\r\nHost: x\r\n\r\n", buf, sizeof buf);
    expect(b > 0 && std::strstr(buf, "503"), "http missing document");
    const int bad = http_get(srv.port(), "BROKEN\r\n\r\n", buf, sizeof buf);
    expect(bad > 0 && std::strstr(buf, "400"), "http bad request");
    srv.stop();
    expect(!srv.running(), "http stopped");
}

static void check_host() {
    pitlane::HostSample s{};
    expect(pitlane::host_sample(s), "host sample");
    expect(s.cpu_ppm >= 0 && s.cpu_ppm <= 1000000, "host cpu range");
    expect(s.mem_ppm >= 0 && s.mem_ppm <= 1000000, "host mem range");
    expect(s.load_1m_ppm >= 0 && s.threads >= 1, "host load and threads");
}

static void check_sha() {
    char hex[65];
    uint8_t d[32];
    pitlane::sha256("abc", 3, d);
    pitlane::hex_encode(d, 32, hex);
    expect(std::strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0, "sha256 abc");

    pitlane::hmac_sha256("Jefe", 4, "what do ya want for nothing?", 28, d);
    pitlane::hex_encode(d, 32, hex);
    expect(std::strcmp(hex, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843") == 0, "hmac rfc4231");

    pitlane::pbkdf2_sha256("password", 8, reinterpret_cast<const uint8_t*>("salt"), 4, 1, d);
    pitlane::hex_encode(d, 32, hex);
    expect(std::strcmp(hex, "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b") == 0,
           "pbkdf2 one round");

    pitlane::pbkdf2_sha256("password", 8, reinterpret_cast<const uint8_t*>("salt"), 4, 4096, d);
    pitlane::hex_encode(d, 32, hex);
    expect(std::strcmp(hex, "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a") == 0,
           "pbkdf2 4096 rounds");
}

static void check_auth() {
    pitlane::OpsUserStore users;
    expect(users.add("alice", "secret1", pitlane::kRoleTrader, false, nullptr), "auth add user");
    expect(!users.add("alice", "secret1", pitlane::kRoleTrader, false, nullptr), "auth duplicate rejected");
    expect(!users.add("bob", "short", pitlane::kRoleViewer, false, nullptr), "auth weak password rejected");
    expect(!users.add("bad name", "secret1", pitlane::kRoleViewer, false, nullptr), "auth bad name rejected");

    uint8_t role = 0;
    uint32_t perms = 0;
    expect(users.verify("alice", "secret1", role, perms), "auth verify");
    expect(role == pitlane::kRoleTrader && pitlane::ops_has(perms, pitlane::kPermTrade), "auth trader perms");
    expect(!users.verify("alice", "secret2", role, perms), "auth wrong password");
    expect(!users.verify("nobody", "secret1", role, perms), "auth unknown user");

    expect(users.set_role("alice", pitlane::kRoleRisk, false, nullptr), "auth set role");
    expect(users.verify("alice", "secret1", role, perms) && role == pitlane::kRoleRisk, "auth role applied");
    expect(pitlane::ops_has(perms, pitlane::kPermRiskControl), "auth risk control perm");
    expect(!pitlane::ops_has(perms, pitlane::kPermTrade), "auth risk cannot trade");

    char path[96];
    ci_path(path, sizeof path, "ops_auth_ci.conf");
    expect(users.save(path), "auth save");
    pitlane::OpsUserStore reloaded;
    expect(reloaded.load(path) && reloaded.count() == 1, "auth load");
    expect(reloaded.verify("alice", "secret1", role, perms) && role == pitlane::kRoleRisk, "auth reloaded verify");
    std::remove(path);

    pitlane::OpsSessionStore sessions;
    const int idx = sessions.create(reloaded.at(0), 1000, nullptr);
    expect(idx >= 0, "auth session create");
    expect(sessions.find(reloaded.at(0).salt, 1000) < 0, "auth session rejects junk");
    const char* tok = sessions.at(idx).token;
    expect(sessions.find(tok, 1000) == idx, "auth session find");
    expect(sessions.find(tok, 1000 + pitlane::OpsSessionStore::kTtlUs + 1) < 0, "auth session expiry");
    sessions.drop(tok);
    expect(sessions.find(tok, 1000) < 0, "auth session drop");

    char out[65];
    expect(pitlane::ops_token_from("Bearer 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", nullptr,
                                   out, sizeof out),
           "auth token header");
    expect(std::strcmp(out, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef") == 0,
           "auth token value");
    expect(pitlane::ops_token_from(
               nullptr, "a=1; pitlane_token=abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789; b=2", out,
               sizeof out),
           "auth token cookie");
    expect(!pitlane::ops_token_from("Bearer short", nullptr, out, sizeof out), "auth token rejects short");
}

static void check_gateway() {
    char path[96];
    ci_path(path, sizeof path, "ops_gateway_ci.conf");
    std::FILE* f = std::fopen(path, "w");
    expect(f != nullptr, "gateway conf open");
    if (f) {
        std::fprintf(f, "# comment\n");
        std::fprintf(f, "gateway = md-tape md tape 1 1\n");
        std::fprintf(f, "gateway = td-paper td paper 1 0\n");
        std::fclose(f);
    }
    pitlane::GatewayRegistry reg;
    expect(reg.load(path), "gateway load");
    expect(reg.count() == 2, "gateway count");
    expect(std::strcmp(reg.spec(0).id, "md-tape") == 0 && reg.spec(0).kind == pitlane::kGwMd, "gateway md spec");
    expect(reg.spec(0).auto_start, "gateway auto start");
    expect(reg.spec(1).kind == pitlane::kGwTd, "gateway td spec");
    expect(reg.index_of("td-paper") == 1 && reg.index_of("nope") < 0, "gateway index");
    reg.mark(0, pitlane::kGwRunning, "ok", 5);
    reg.mark(1, pitlane::kGwFailed, "boom", 6);
    expect(reg.running_count() == 1 && reg.failed_count() == 1, "gateway counters");
    expect(std::strcmp(pitlane::gw_state_name(reg.status(1).state), "failed") == 0, "gateway state name");
    reg.set_available(1, true);
    expect(reg.spec(1).available, "gateway availability");
    std::remove(path);
}

static void check_series() {
    pitlane::SeriesRing<8> ring;
    for (int i = 0; i < 5; ++i) {
        pitlane::SeriesTick t{};
        t.ts_us = static_cast<int64_t>(i) * 1000000ll;
        t.last = 100 + i;
        ring.push(t);
    }
    expect(ring.size() == 5 && ring.at(0).last == 100 && ring.at(4).last == 104, "series order");
    pitlane::SeriesBar bars[8]{};
    expect(ring.bars(5000000, 8, bars) == 1 && bars[0].open == 100 && bars[0].close == 104, "series one bar");
    expect(ring.bars(1000000, 8, bars) == 5 && bars[4].high == 104, "series per second");

    for (int i = 0; i < 10; ++i)
        ring.push(pitlane::SeriesTick{static_cast<int64_t>(i) * 1000000ll, 0, 0, i, 0, 0});
    expect(ring.size() == 8 && ring.at(0).last == 2, "series overwrite");

    char path[96];
    ci_path(path, sizeof path, "ops_series_ci.csv");
    std::FILE* f = std::fopen(path, "w");
    expect(f != nullptr, "series csv open");
    if (f) {
        std::fprintf(f, "1000000,7,100,101,100,1,2\n");
        std::fprintf(f, "2000000,7,101,102,101,1,2\n");
        std::fprintf(f, "3000000,8,200,201,200,1,2\n");
        std::fprintf(f, "4000000,7,0,0,0,0,0\n");
        std::fclose(f);
    }
    pitlane::SeriesTick out[8]{};
    expect(pitlane::series_read_tape(path, 7, 0, 9000000, 8, out) == 2, "series tape read");
    expect(out[1].last == 101, "series tape value");
    pitlane::SeriesSet set;
    expect(pitlane::series_seed_tape(set, path) == 3 && set.count() == 2, "series seed");
    expect(set.find(7) != nullptr && set.find(7)->size() == 2, "series seed ring");
    std::remove(path);

    // 夜盘跨 00:00：回退的日内时间应接成连续会话时钟，而不是被丢弃。
    constexpr int64_t kDayUs = 86400ll * 1000000;
    std::FILE* nf = std::fopen(path, "w");
    expect(nf != nullptr, "series night csv open");
    if (nf) {
        std::fprintf(nf, "75600000000,7,100,101,100,1,2\n");
        std::fprintf(nf, "86399000000,7,101,102,101,1,2\n");
        std::fprintf(nf, "1000000,7,102,103,102,1,2\n");
        std::fprintf(nf, "9000000000,7,103,104,103,1,2\n");
        std::fclose(nf);
    }
    expect(pitlane::series_read_tape(path, 7, 0, INT64_MAX, 8, out) == 4, "series night tape read");
    expect(out[2].ts_us == kDayUs + 1000000ll && out[3].ts_us == kDayUs + 9000000000ll, "series night rollover");
    pitlane::SeriesSet nset;
    expect(pitlane::series_seed_tape(nset, path) == 4 && nset.find(7) != nullptr && nset.find(7)->size() == 4,
           "series night seed");
    expect(nset.find(7) != nullptr && nset.find(7)->at(3).ts_us == kDayUs + 9000000000ll, "series night seed clock");
    std::remove(path);
}

static void check_accounts() {
    char path[96];
    ci_path(path, sizeof path, "ops_accounts_ci.conf");
    std::FILE* f = std::fopen(path, "w");
    expect(f != nullptr, "accounts open");
    if (f) {
        std::fprintf(f, "# accounts\n");
        std::fprintf(f, "account = sim-test PitPaper astock CNY 1000 test\n");
        std::fprintf(f, "account = sim-live PitLive future CNY 2000 live\n");
        std::fprintf(f, "account = broken only-four-fields\n");
        std::fprintf(f, "account = sim-test Duplicate astock CNY 1 test\n");
        std::fclose(f);
    }
    pitlane::AccountRegistry reg;
    expect(reg.load(path), "accounts load");
    expect(reg.count() == 2, "accounts count");
    expect(std::strcmp(reg.spec(0).id, "sim-test") == 0 && reg.spec(0).num == 1, "accounts first num");
    expect(reg.spec(0).env == pitlane::kEnvTest && reg.spec(1).env == pitlane::kEnvLive, "accounts env");
    expect(reg.spec(1).num == 2 && reg.spec(1).cash == 2000, "accounts second");
    expect(reg.resolve("2") == 2 && reg.resolve("sim-test") == 1, "accounts resolve");
    expect(reg.resolve("nope") == 0, "accounts resolve unknown");
    expect(reg.index_of_num(2) == 1 && reg.index_of_num(9) < 0, "accounts by num");
    expect(reg.count_env(pitlane::kEnvTest) == 1 && reg.count_env(pitlane::kEnvLive) == 1, "accounts env count");
    std::remove(path);
}

static void check_session_gate() {
    pitlane::SessionBook book;
    pitlane::SessionProfileSpec a = pitlane::session_profile_for("astock", "600519.SH");
    a.tz_offset_min = pitlane::kTzServerLocal;  // raw checks below use server-local seconds
    pitlane::SessionDay prev{};
    pitlane::SessionDay today{};
    (void)pitlane::session_day_build(20261207, a, nullptr, prev);
    (void)pitlane::session_day_build(20261208, a, nullptr, today);
    expect(book.put("astock", a, prev, today) == 0, "gate book");

    pitlane::OpsPolicy pol{}; // the gate and the auction price rule are on
    const auto at = [&](int32_t sec, uint8_t px_mode) {
        return pitlane::session_check_entry(book, "astock", sec, px_mode, pol);
    };

    // Continuous trading accepts a touch-priced ticket.
    pitlane::SessionVerdict v = at(10 * 3600, 0);
    expect(v.ok() && v.kind == pitlane::PhaseKind::Continuous && v.modelled, "gate continuous");
    // The lunch break is refused, and the operator gets the afternoon open.
    v = at(12 * 3600, 0);
    expect(!v.ok() && v.code == pitlane::kSessionBreak, "gate lunch refuses");
    expect(v.next_begin_sec == 13 * 3600, "gate lunch next open");
    char why[96]{};
    expect(v.text(why, sizeof why) > 0 && std::strstr(why, "break") != nullptr &&
               std::strstr(why, "13:00:00") != nullptr,
           "gate lunch text");
    // Before the auction there is nothing to join.
    v = at(9 * 3600, 0);
    expect(!v.ok() && v.code == pitlane::kSessionClosed && v.next_begin_sec == 9 * 3600 + 15 * 60,
           "gate before the auction");
    // Inside the auction a market or best-price order is refused while a limit
    // passes, and a limit at the touch counts as a limit.
    v = at(9 * 3600 + 16 * 60, 1);
    expect(!v.ok() && v.code == pitlane::kSessionNeedsPrice && v.kind == pitlane::PhaseKind::Auction,
           "gate auction refuses a market order");
    v = at(9 * 3600 + 16 * 60, 2);
    expect(!v.ok() && v.code == pitlane::kSessionNeedsPrice, "gate auction refuses an opponent-best order");
    v = at(9 * 3600 + 16 * 60, 3);
    expect(!v.ok() && v.code == pitlane::kSessionNeedsPrice, "gate auction refuses an own-best order");
    v = at(9 * 3600 + 16 * 60, 0);
    expect(v.ok() && v.kind == pitlane::PhaseKind::Auction, "gate auction takes a touch limit");
    // The frozen window after the match refuses everything.
    v = at(9 * 3600 + 26 * 60, 0);
    expect(!v.ok() && v.code == pitlane::kSessionPreOpen, "gate frozen after the match");
    // The after-hours fixed-price tail accepts limit orders (market refused),
    // then the venue shuts for the day.
    v = at(15 * 3600 + 5 * 60, 0);
    expect(v.ok() && v.kind == pitlane::PhaseKind::AfterHours, "gate after hours takes a limit");
    v = at(15 * 3600 + 5 * 60, 1);
    expect(!v.ok() && v.code == pitlane::kSessionNeedsPrice, "gate after hours refuses a market order");
    v = at(15 * 3600 + 31 * 60, 0);
    expect(!v.ok() && v.code == pitlane::kSessionClosed, "gate closed after the after-hours tail");

    // Turning the gate off lets everything through: a paper run that ignores
    // venue hours must still be able to trade.
    pol.session_gate = 0;
    expect(at(12 * 3600, 0).ok() && at(15 * 3600, 0).ok(), "gate disabled");
    pol.session_gate = 1;
    pol.session_auction_price = 0;
    expect(at(9 * 3600 + 16 * 60, 1).ok(), "auction price rule disabled");

    // An unmodelled profile carries no row, so it is never refused.
    expect(at(12 * 3600, 0).ok() == false, "modelled profile still gates");
    pitlane::SessionVerdict unknown = pitlane::session_check_entry(book, "us", 3 * 3600, 0, pol);
    expect(unknown.ok() && !unknown.modelled, "unknown profile is never gated");

    // A night tail after midnight is reachable through the previous frame.
    pitlane::SessionProfileSpec n = pitlane::session_profile_for("future", "au2612");
    n.tz_offset_min = pitlane::kTzServerLocal;  // raw checks below use server-local seconds
    pitlane::SessionDay nprev{};
    pitlane::SessionDay nday{};
    (void)pitlane::session_day_build(20261208, n, nullptr, nprev);
    (void)pitlane::session_day_build(20261209, n, nullptr, nday);
    pitlane::SessionBook night;
    expect(night.put("future-night-0230", n, nprev, nday) == 0, "night book");
    pitlane::SessionVerdict nv = pitlane::session_check_entry(night, "future-night-0230", 3600, 0, pol);
    expect(nv.ok() && nv.kind == pitlane::PhaseKind::Continuous, "night tail trades at 01:00");
    nv = pitlane::session_check_entry(night, "future-night-0230", 3 * 3600, 0, pol);
    expect(!nv.ok() && nv.next_begin_sec == 8 * 3600 + 55 * 60, "night tail ends and the day auction is next");
    nv = pitlane::session_check_entry(night, "future-night-0230", 8 * 3600 + 56 * 60, 0, pol);
    expect(nv.ok() && nv.kind == pitlane::PhaseKind::Auction, "future day auction takes a limit");
    nv = pitlane::session_check_entry(night, "future-night-0230", 8 * 3600 + 59 * 60 + 30, 0, pol);
    expect(!nv.ok() && nv.code == pitlane::kSessionMatching, "future auction matching refuses orders");

    // The early-morning tail of Friday's night session is reached through the
    // previous day's wrapping span even though Saturday itself has no session.
    pitlane::SessionDay fri{};
    pitlane::SessionDay sat{};
    (void)pitlane::session_day_build(20261211, n, nullptr, fri);
    (void)pitlane::session_day_build(20261212, n, nullptr, sat);
    pitlane::SessionBook wk;
    expect(wk.put("future-night-0230", n, fri, sat) == 0, "weekend tail book");
    pitlane::SessionVerdict sv = pitlane::session_check_entry(wk, "future-night-0230", 3600, 0, pol);
    expect(sv.ok() && sv.kind == pitlane::PhaseKind::Continuous, "Saturday tail of Friday night trades");
}

static void check_instruments() {
    char path[96];
    ci_path(path, sizeof path, "ops_instruments_ci.conf");
    std::FILE* f = std::fopen(path, "w");
    expect(f != nullptr, "instruments open");
    if (f) {
        std::fprintf(f, "instrument = 1 astock CNY 100 1 0 250 min_fee=500 stamp_ppm=500\n");
        std::fprintf(f, "instrument = 3 future CNY 200 10 100000 23 short=1 gw=sim-td\n");
        std::fprintf(f, "instrument = 4 option CNY 10 100 120000 30\n");
        std::fprintf(f, "instrument = 5 future CNY 1 10 0 0 lot=100 min_qty=200 max_qty=5000"
                        " tickb=0:100:1,100:500:5,500:0:10\n");
        std::fprintf(f, "instrument = 6 astock CNY 1 1 0 0 lot=0\n");
        std::fprintf(f, "instrument = 7 astock CNY 1 1 0 0 lot=100 min_qty=500 max_qty=100\n");
        std::fprintf(f, "instrument = 8 astock CNY 1 1 0 0 tickb=bad,0:100:0\n");
        std::fprintf(f, "instrument = 9 nonsense CNY 1 1 0 0\n");
        std::fprintf(f, "instrument = 1 astock CNY 1 1 0 0\n");
        std::fclose(f);
    }
    pitlane::InstrumentRegistry reg;
    expect(reg.load(path), "instruments load");
    expect(reg.count() == 5, "instruments count");
    const pitlane::InstrSpec* a = reg.by_name(1);
    expect(a && a->klass == pitlane::kInstrAStock && a->min_fee == 500 && a->stamp_ppm == 500, "instrument astock");
    expect(a && !a->allow_short, "instrument astock no short");
    expect(a && a->lot == 1 && a->min_qty == 1 && a->max_qty == 0, "instrument default order size");
    const pitlane::InstrSpec* fut = reg.by_name(3);
    expect(fut && fut->klass == pitlane::kInstrFuture && fut->mult == 10 && fut->allow_short, "instrument future");
    expect(fut && std::strcmp(fut->gw, "sim-td") == 0, "instrument gateway");
    expect(reg.by_name(4) && reg.by_name(4)->allow_short, "instrument option short");
    const pitlane::InstrSpec* sized = reg.by_name(5);
    expect(sized && sized->lot == 100 && sized->min_qty == 200 && sized->max_qty == 5000, "instrument order size");
    expect(sized && sized->px_step(50) == 1 && sized->px_step(150) == 5 && sized->px_step(900) == 10,
           "instrument tick bands");
    expect(reg.px_step(5, 150) == 5 && reg.px_step(99, 150) == 0, "instrument registry tick");
    expect(sized && sized->qty_ok(200) && sized->qty_ok(5000) && !sized->qty_ok(100) && !sized->qty_ok(250) &&
               !sized->qty_ok(5100),
           "instrument order quantity");
    expect(reg.qty_ok(5, 300) && !reg.qty_ok(5, 150) && !reg.qty_ok(99, 100), "instrument registry quantity");
    expect(reg.by_name(6) == nullptr && reg.by_name(7) == nullptr, "instrument bad size skipped");
    expect(reg.by_name(8) && reg.by_name(8)->band_n == 0 && reg.by_name(8)->px_step(900) == 1,
           "instrument bad bands fall back");
    expect(reg.by_name(9) == nullptr, "instrument invalid skipped");
    std::remove(path);
}

static void check_instrument_capacity() {
    char path[96];
    ci_path(path, sizeof path, "ops_instruments_cap_ci.conf");
    std::FILE* f = std::fopen(path, "w");
    expect(f != nullptr, "instrument capacity open");
    if (f) {
        for (int i = 1; i <= 64; ++i)
            std::fprintf(f, "instrument = %d astock CNY 1 1 0 0\n", i);
        std::fclose(f);
    }
    pitlane::InstrumentRegistry reg;
    expect(reg.load(path), "instrument capacity load");
    expect(reg.count() == 64, "instrument capacity count");
    expect(reg.by_name(64) != nullptr && reg.by_name(65) == nullptr, "instrument capacity lookup");
    std::remove(path);
}

static void check_gateway_env() {
    char path[96];
    ci_path(path, sizeof path, "ops_gateway_env_ci.conf");
    std::FILE* f = std::fopen(path, "w");
    expect(f != nullptr, "gateway env open");
    if (f) {
        std::fprintf(f, "gateway = sim-md md tape 1 1 test\n");
        std::fprintf(f, "gateway = ctp-td td ctp 2 0 live\n");
        std::fprintf(f, "gateway = legacy-td td paper 1 0\n");
        std::fclose(f);
    }
    pitlane::GatewayRegistry reg;
    expect(reg.load(path), "gateway env load");
    expect(reg.count() == 3, "gateway env count");
    expect(reg.spec(0).env_bit == pitlane::kEnvTest && reg.spec(1).env_bit == pitlane::kEnvLive, "gateway env bits");
    expect(std::strcmp(reg.spec(1).env, "live") == 0, "gateway live env");
    expect(reg.spec(2).env_bit == pitlane::kEnvTest, "gateway legacy defaults to test");
    expect(reg.count_env(pitlane::kEnvTest) == 2 && reg.count_env(pitlane::kEnvLive) == 1, "gateway env count");
    reg.set_account_num(1, 2);
    expect(reg.spec(1).acct_num == 2, "gateway account num");
    std::remove(path);
}

static void check_alarms() {
    pitlane::AlarmBoard board;
    expect(board.claimed() == 0, "alarm empty");
    const int64_t s1 = board.push(pitlane::kAlarmReject, pitlane::kAlarmWarn, pitlane::kEnvTest, 10, "bad %d", 1);
    const int64_t s2 = board.push(pitlane::kAlarmJump, pitlane::kAlarmCritical, pitlane::kEnvLive, 20, "jump");
    const int64_t s3 = board.push(pitlane::kAlarmGateway, pitlane::kAlarmInfo, pitlane::kEnvTest, 30, "gw");
    expect(s1 == 1 && s2 == 2 && s3 == 3, "alarm seq");
    pitlane::Alarm out[8]{};
    expect(board.recent(out, 8, 0, pitlane::kEnvTest, true) == 2, "alarm env filter");
    expect(out[0].seq == 1 && out[1].seq == 3, "alarm filtered seq");
    expect(std::strcmp(out[0].text, "bad 1") == 0 && out[1].sev == pitlane::kAlarmInfo, "alarm text/sev");
    expect(board.recent(out, 8, 1, pitlane::kEnvLive, true) == 1 && out[0].seq == 2, "alarm since");
    expect(board.recent(out, 1, 0, pitlane::kEnvTest, false) == 1 && out[0].seq == 3, "alarm cap keeps newest");
    expect(board.claimed() == 3, "alarm claimed");
}

static void check_clearing() {
    pitlane::ClearingBook b;
    b.reset(1, pitlane::kEnvTest);
    pitlane::ClrFillIn f{};
    f.acct = 1;
    f.name = 1;
    f.side = 1;
    f.qty = 10;
    f.px = 1000000;
    pitlane::ClrFillOut o = b.apply(f);
    expect(o.opened_qty == 10 && o.realized == 0, "clearing open long");

    f.side = 2;
    f.qty = 4;
    f.px = 1100000;
    o = b.apply(f);
    expect(o.realized == 40 && o.closed_qty == 4, "clearing fifo close");
    expect(b.net_qty(1) == 6, "clearing net qty");

    uint32_t names[1] = {1};
    int64_t marks[1] = {900000};
    int64_t unreal = 0;
    b.unrealized(names, marks, 1, unreal);
    expect(unreal == -60, "clearing unrealized long");

    pitlane::ClearingBook s;
    s.reset(2, pitlane::kEnvTest);
    pitlane::ClrFillIn g{};
    g.acct = 2;
    g.name = 3;
    g.side = 2;
    g.qty = 5;
    g.px = 2000000;
    g.mult = 10;
    g.margin_ppm = 100000;
    g.allow_short = true;
    o = s.apply(g);
    expect(o.opened_qty == 5 && s.net_qty(3) == -5, "clearing open short");
    g.side = 1;
    g.qty = 2;
    g.px = 1900000;
    o = s.apply(g);
    expect(o.realized == 200, "clearing short pnl");
    int64_t marks2[1] = {2000000};
    uint32_t names2[1] = {3};
    expect(s.margin(names2, marks2, 1) == 600, "clearing margin");

    pitlane::ClearingBook fb;
    fb.reset(1, pitlane::kEnvTest);
    pitlane::ClrFillIn h{};
    h.acct = 1;
    h.name = 1;
    h.side = 2;
    h.qty = 1000;
    h.px = 1000000;
    h.fee_ppm = 250;
    h.stamp_ppm = 500;
    h.allow_short = true;
    o = fb.apply(h);
    expect(o.fee == 75, "clearing fee plus stamp");

    pitlane::ClrFillIn m{};
    m.acct = 1;
    m.name = 1;
    m.side = 1;
    m.qty = 1;
    m.px = 100;
    m.fee_ppm = 250;
    m.min_fee = 500;
    o = fb.apply(m);
    expect(o.fee == 500, "clearing minimum fee");

    // Commission and stamp duty are tracked apart, with equity and availability.
    pitlane::ClearingBook cb;
    cb.reset(1, pitlane::kEnvTest);
    cb.set_cash(1000000);
    pitlane::ClrFillIn c1{};
    c1.acct = 1;
    c1.name = 2;
    c1.side = 1;
    c1.qty = 10;
    c1.px = 1000000;
    c1.fee_ppm = 250;
    c1.stamp_ppm = 1000;
    c1.min_fee = 500;
    pitlane::ClrFillOut co = cb.apply(c1, 111);
    expect(co.commission == 500 && co.stamp == 0 && co.fee == 500, "clearing commission split");
    pitlane::ClrTrade blot[8]{};
    expect(cb.trades_since(0, blot, 8) == 1 && blot[0].name == 2 && blot[0].qty == 10 && blot[0].stamp_us == 111,
           "clearing blotter");
    expect(cb.trades_since(1, blot, 8) == 0, "clearing blotter since");
    pitlane::ClrFillIn c2 = c1;
    c2.side = 2;
    co = cb.apply(c2, 222);
    expect(co.commission == 500 && co.stamp == 1 && co.fee == 501, "clearing stamp on sell");
    expect(co.realized == 0, "clearing flat round trip");
    uint32_t cnames[1] = {2};
    int64_t cmarks[1] = {1000000};
    pitlane::ClearingReport crep{};
    cb.report(cnames, cmarks, 1, pitlane::kEnvTest, crep);
    expect(crep.trades == 2 && crep.turnover == 2000 && crep.commission == 1000 && crep.stamp == 1, "clearing totals");
    expect(crep.cash_in == 1000000 && crep.cash_flow == -1001 && crep.equity == 998999 && crep.available == 998999,
           "clearing equity");
    expect(crep.day_trades == 2 && crep.day_fees == 1001, "clearing day totals");
    cb.settle(333);
    cb.report(cnames, cmarks, 1, pitlane::kEnvTest, crep);
    expect(crep.day_trades == 0 && crep.day_fees == 0 && crep.settle_us == 333 && crep.day_seq == 1,
           "clearing settle resets day");
    expect(crep.trades == 2 && crep.fees == 1001 && crep.realized == 0, "clearing carries after settle");

    pitlane::Pms<64> pms;
    pitlane::PmsFill pf{};
    pf.acct = 1;
    pf.name = 1;
    pf.side = 1;
    pf.qty = 10;
    pf.px = 1000000;
    expect(pms.apply(pf), "clearing pms open");
    pitlane::ClearingReport rep{};
    b.report(names, marks, 1, pitlane::kEnvTest, rep);
    expect(rep.rows == 1 && rep.realized == 40 && rep.unrealized == -60, "clearing report totals");
    b.reconcile(pms, 1, rep);
    expect(rep.recon_rows == 1 && rep.recon_diff_rows == 1 && rep.recon[0].diff == -4, "clearing reconcile diff");

    char csv[96];
    ci_path(csv, sizeof csv, "ops_clear_ci.csv");
    expect(b.snapshot_csv(csv, 0), "clearing csv");
    std::FILE* cf = std::fopen(csv, "r");
    expect(cf != nullptr, "clearing csv reopen");
    if (cf) {
        char line[256];
        int lines = 0;
        while (std::fgets(line, sizeof line, cf))
            ++lines;
        std::fclose(cf);
        expect(lines == 2, "clearing csv rows");
    }
    std::remove(csv);

    // Cash ledger, today/yesterday lots, close-today fees, dual valuation, NAV,
    // and the day history, following the fund-clearing reference model.
    pitlane::ClearingBook nb;
    nb.reset(9, pitlane::kEnvTest);
    nb.set_cash(1000000);
    nb.set_shares(1000000);
    pitlane::ClrCashMove dep = nb.deposit(50000, 0, 900);
    expect(dep.seq == 1 && dep.base_amount == 50000 && nb.cash_balance() == 1050000, "clearing deposit");
    pitlane::ClrCashMove wd = nb.withdraw(20000, 0, 901);
    expect(wd.seq == 2 && wd.base_amount == 20000 && nb.cash_balance() == 1030000, "clearing withdraw");
    pitlane::ClrCashMove over = nb.withdraw(99999999, 0, 902);
    expect(over.seq == 0 && nb.cash_balance() == 1030000, "clearing withdraw guard");
    pitlane::ClrCashMove moves[4]{};
    expect(nb.cash_moves_since(0, moves, 4) == 2 && moves[0].seq == 1 && moves[1].amount == 20000,
           "clearing cash ledger");
    expect(nb.cash_moves_since(1, moves, 4) == 1 && moves[0].seq == 2, "clearing cash ledger since");

    pitlane::ClrFillIn q{};
    q.name = 5;
    q.side = 1;
    q.qty = 10000;
    q.px = 1000000;
    q.fee_ppm = 100;
    q.close_fee_ppm = 100;
    q.close_today_fee_ppm = 300;
    q.margin_ppm = 100000;
    nb.apply(q, 1000);
    q.side = 2;
    q.qty = 4000;
    q.px = 1100000;
    pitlane::ClrFillOut qo = nb.apply(q, 1001);
    expect(qo.closed_today == 4000 && qo.closed_yday == 0, "clearing today lots close first");
    expect(qo.commission == 132 && qo.open_fee == 0, "clearing close today fee");

    pitlane::ClrMark sm[1]{};
    sm[0].name = 5;
    sm[0].last = 1200000;
    sm[0].settle = 1150000;
    pitlane::ClearingReport nrep{};
    nb.report(sm, 1, pitlane::kEnvTest, nrep);
    expect(nrep.row[0].long_today == 6000 && nrep.row[0].long_yday == 0, "clearing today qty");
    expect(nrep.unrealized == 120000 && nrep.unrealized_settle == 90000, "clearing dual unrealized");
    const int64_t pre = nrep.equity;
    nb.settle(2000, sm, 1);
    nb.report(sm, 1, pitlane::kEnvTest, nrep);
    expect(nb.realized_settle() == 130000, "clearing settled pnl");
    expect(nrep.row[0].long_yday == 6000 && nrep.row[0].long_today == 0, "clearing lots roll to yesterday");
    expect(nrep.unrealized == 120000 && nrep.unrealized_settle == 0, "clearing settle rebase");
    expect(nrep.equity == pre && nrep.today_pnl == 0, "clearing settle keeps equity");
    expect(nrep.cash_balance == 1030000 && nrep.total_pnl == nrep.equity - nrep.cash_balance, "clearing total pnl");
    expect(nrep.unit_nav == nrep.equity && nrep.peak_nav >= nrep.unit_nav, "clearing unit nav");
    expect(nb.day_count() == 1 && nb.day_at(0).day_seq == 1 && nb.day_at(0).settled == 90000 &&
               nb.day_at(0).realized == 40000,
           "clearing day history");
    expect(nrep.days == 1 && nrep.day[0].equity == pre && nrep.day[0].fees == 232, "clearing report days");

    q.side = 2;
    q.qty = 6000;
    q.px = 1150000;
    qo = nb.apply(q, 2001);
    expect(qo.realized == 90000 && qo.realized_settle == 0 && qo.closed_yday == 6000, "clearing yday close basis");

    // Foreign-currency rows convert to the base currency for the totals.
    pitlane::ClearingBook fx;
    fx.reset(11, pitlane::kEnvTest);
    fx.set_cash(1000000);
    const int usd = fx.ccy_id("USD");
    expect(usd > 0, "clearing ccy register");
    fx.set_rate(static_cast<uint8_t>(usd), 7000000);
    pitlane::ClrFillIn u{};
    u.name = 6;
    u.side = 1;
    u.qty = 10;
    u.px = 1000000;
    u.ccy = static_cast<uint8_t>(usd);
    fx.apply(u, 1);
    pitlane::ClrMark um[1]{};
    um[0].name = 6;
    um[0].last = 1100000;
    um[0].settle = 1100000;
    pitlane::ClearingReport frep{};
    fx.report(um, 1, pitlane::kEnvTest, frep);
    expect(frep.row[0].ccy == static_cast<uint8_t>(usd) && frep.row[0].fx_ppm == 7000000, "clearing row ccy");
    expect(frep.unrealized == 700 && frep.fx_missing == 0, "clearing fx conversion");

    pitlane::ClearingBoard board;
    expect(!board.read(rep) || rep.acct == 0, "clearing board empty");
    pitlane::ClearingReport pub{};
    pub.acct = 7;
    pub.realized = 12;
    board.publish(pub);
    pitlane::ClearingReport got{};
    for (int i = 0; i < 8 && !board.read(got); ++i) {
    }
    expect(got.acct == 7 && got.realized == 12, "clearing board roundtrip");
}

static void check_rms_short() {
    pitlane::Rms rms;
    pitlane::RmsLimits lim{};
    rms.set(lim);
    pitlane::Pms<8> pms;
    pitlane::PmsFill pf{};
    pf.acct = 1;
    pf.name = 1;
    pf.side = 1;
    pf.qty = 5;
    pf.px = 1000;
    expect(pms.apply(pf), "rms short pms open");

    pitlane::RmsReq r{};
    r.acct = 1;
    r.name = 1;
    r.side = 2;
    r.qty = 3;
    r.px = 1000;
    r.free_cash = 100000000;
    r.pos = pms.find(1, 1);
    r.allow_short = false;
    expect(rms.check(r) == pitlane::RmsCode::Ok, "rms sell covers long");
    r.qty = 6;
    expect(rms.check(r) == pitlane::RmsCode::Short, "rms sell over long");
    r.allow_short = true;
    expect(rms.check(r) == pitlane::RmsCode::Ok, "rms short product allows short");
    r.pos = nullptr;
    r.allow_short = false;
    expect(rms.check(r) == pitlane::RmsCode::Short, "rms short without position");
    expect(std::strcmp(pitlane::rms_code_name(pitlane::RmsCode::Short), "short not allowed") == 0, "rms short reason");
}

// Indicator bands and the risk table: a disabled band never trips, a warning is
// one that reaches warn but not critical, and the six axes sort together.
// A restart is a stop then a start when the host provides no single-call sink, and
// one call when it does. Both orders matter: a gateway that half-restarted must read
// as failed, not as untouched.
namespace gw_restart {
struct Counts {
    int starts{0};
    int stops{0};
    int restarts{0};
    int start_rc{0};
    int stop_rc{0};
};
int on_start(void* u, const char*) {
    auto* c = static_cast<Counts*>(u);
    ++c->starts;
    return c->start_rc;
}
int on_stop(void* u, const char*) {
    auto* c = static_cast<Counts*>(u);
    ++c->stops;
    return c->stop_rc;
}
int on_restart(void* u, const char*) {
    ++static_cast<Counts*>(u)->restarts;
    return 0;
}
}  // namespace gw_restart

static void check_gateway_restart() {
    using namespace gw_restart;
    pitlane::OpsChannel<256> ch;
    pitlane::Rms rms;
    pitlane::OpsPolicy pol{};
    pitlane::ControlPlane cp;
    cp.open(&ch, &rms, pol);

    Counts c{};
    cp.set_gateway(on_start, on_stop, &c);
    // The control plane drains its command ring on the beat, so the test does what
    // the trading thread does: submit, beat, read the answer.
    pitlane::RiskInputs in{};
    in.md_up = true;
    in.td_up = true;
    in.now_us = 1000;
    auto run = [&](pitlane::OpsKind kind, const char* target) {
        pitlane::OpsCommand cmd{};
        cmd.seq = ch.alloc_seq();
        cmd.id = cmd.seq;
        cmd.kind = static_cast<uint8_t>(kind);
        std::snprintf(cmd.target, sizeof cmd.target, "%s", target);
        expect(ch.submit(cmd), "submit");
        pitlane::StatusSnapshot snap{};
        (void)cp.on_beat(1000, in, snap);
        pitlane::OpsResult r{};
        expect(ch.result(cmd.seq, r), "result recorded");
        return r;
    };

    // No single-call sink: a restart issues a stop and then a start.
    pitlane::OpsResult r = run(pitlane::OpsKind::GatewayRestart, "sim-td");
    expect(r.code == pitlane::kOpsOk, "restart ok");
    expect(c.stops == 1 && c.starts == 1, "restart stops then starts");

    // A failing stop ends the restart there: no start is attempted, so a gateway is
    // never brought up on top of one that did not go down.
    c = Counts{};
    c.stop_rc = 1;
    r = run(pitlane::OpsKind::GatewayRestart, "sim-td");
    expect(r.code != pitlane::kOpsOk, "failing stop fails the restart");
    expect(c.stops == 1 && c.starts == 0, "a failed stop does not start");

    // A failing start leaves the restart failed after the stop succeeded.
    c = Counts{};
    c.start_rc = 1;
    r = run(pitlane::OpsKind::GatewayRestart, "sim-td");
    expect(r.code != pitlane::kOpsOk, "failing start fails the restart");
    expect(c.stops == 1 && c.starts == 1, "both halves were attempted");

    // With a single-call sink the host owns the cycle, so neither callback runs.
    c = Counts{};
    cp.set_gateway_restart(on_restart, &c);
    r = run(pitlane::OpsKind::GatewayRestart, "sim-td");
    expect(r.code == pitlane::kOpsOk && c.restarts == 1, "restart sink is used");
    expect(c.starts == 0 && c.stops == 0, "restart sink does not double up");

    // An unknown gateway name is refused before any callback.
    c = Counts{};
    r = run(pitlane::OpsKind::GatewayRestart, "");
    expect(r.code == pitlane::kOpsBadReq, "empty target is refused");
    expect(c.restarts == 0 && c.starts == 0 && c.stops == 0, "no callback for a bad target");
}

static void check_monitor_board() {
    using pitlane::IndicatorMode;
    expect(pitlane::indicator_level(50, 80, 90, IndicatorMode::Below) == 0, "indicator ok");
    expect(pitlane::indicator_level(80, 80, 90, IndicatorMode::Below) == 1, "indicator warn at the band");
    expect(pitlane::indicator_level(90, 80, 90, IndicatorMode::Below) == 2, "indicator critical at the band");
    expect(pitlane::indicator_level(95, 0, 0, IndicatorMode::Below) == 0, "disabled bands never trip");
    // A floor indicator: `critical` is the higher bar, so falling under it is
    // worse than falling under only the warn bar. A value between the two is
    // critical, and one at or above both is fine.
    expect(pitlane::indicator_level(5, 15, 20, IndicatorMode::Above) == 2, "above-floor far below");
    expect(pitlane::indicator_level(18, 15, 20, IndicatorMode::Above) == 2, "above-floor under critical");
    expect(pitlane::indicator_level(16, 0, 20, IndicatorMode::Above) == 2, "above-floor under critical");
    expect(pitlane::indicator_level(12, 15, 0, IndicatorMode::Above) == 1, "above-floor warn with no critical");
    expect(pitlane::indicator_level(25, 15, 20, IndicatorMode::Above) == 0, "above-floor ok");

    // Host rows carry the health sample's values and default warn at 80%.
    pitlane::HealthSample hs{};
    hs.cpu_ppm = 850000;
    hs.mem_ppm = 100000;
    hs.disk_used_ppm = 950000;
    hs.fds = 10;
    hs.heartbeat_us = 100;
    pitlane::HealthLimits hl{};
    pitlane::IndicatorRow rows[16]{};
    const int n = pitlane::indicators_from_health(hs, hl, rows, 16);
    expect(n == 9, "host indicator count");
    expect(rows[0].level == 1 && std::strcmp(rows[0].name, "cpu_ppm") == 0, "cpu warn band");
    expect(rows[2].level == 2 && std::strcmp(rows[2].name, "disk_used_ppm") == 0, "disk critical band");
    expect(rows[1].level == 0, "mem ok");
    // Iowait has no compiled default, so an unset limit reports ok even at a
    // high share, and setting one turns the same sample into a breach.
    hs.cpu_iowait_ppm = 700000;
    expect(pitlane::indicators_from_health(hs, hl, rows, 16) == 9, "iowait row present");
    expect(rows[5].level == 0 && std::strcmp(rows[5].name, "cpu_iowait_ppm") == 0, "iowait off by default");
    hl.iowait_ppm = 500000;
    expect(pitlane::indicators_from_health(hs, hl, rows, 16) == 9, "iowait row with a limit");
    expect(rows[5].level == 2, "iowait critical at the limit");
    hl.iowait_ppm = 0;
    hs.cpu_iowait_ppm = 0;
    // Rebuild the rows with iowait off, or the board below would carry the
    // breach the previous call computed.
    expect(pitlane::indicators_from_health(hs, hl, rows, 16) == 9, "rows rebuilt after iowait reset");

    // The board publishes under a seqlock that stays even between publishes.
    pitlane::MonitorBoard board;
    board.begin();
    for (int i = 0; i < n; ++i)
        (void)board.add(rows[i]);
    board.finish();
    expect((board.generation() & 1u) == 0, "generation even after publish");
    pitlane::IndicatorRow got{};
    expect(board.at(0, got) && std::strcmp(got.name, "cpu_ppm") == 0, "board row reads back");
    expect(board.count() == 9 && board.tripped() == 2 && board.worst_level() == 2, "board summary");

    // Risk buckets fold into one row per indicator and sort by axis then key.
    pitlane::RiskBucketIn b[2]{};
    b[0].axis = pitlane::RiskAxis::AccountMarket;
    std::snprintf(b[0].key, sizeof b[0].key, "acct=1;mkt=1");
    b[0].place_cnt = 4;
    b[0].cancel_cnt = 1;
    b[0].place_amount = 1000;
    b[0].cancel_amount = 250;
    b[1].axis = pitlane::RiskAxis::Account;
    std::snprintf(b[1].key, sizeof b[1].key, "acct=1");
    b[1].place_cnt = 10;
    b[1].cancel_cnt = 5;
    int64_t limits[pitlane::kRiskIndicatorCount]{};
    pitlane::IndicatorRow rr[32]{};
    int rn = 0;
    rn += pitlane::risk_fold_bucket(b[0], limits, rr + rn, 32 - rn);
    rn += pitlane::risk_fold_bucket(b[1], limits, rr + rn, 32 - rn);
    expect(rn == 2 * pitlane::kRiskIndicatorCount, "two buckets fold every indicator");
    pitlane::risk_sort(rr, rn);
    expect(static_cast<int>(rr[0].axis) == static_cast<int>(pitlane::RiskAxis::Account),
           "account sorts before account&market");
    // The ratio row is ppm of cancels over places.
    bool ratio_ok = false;
    for (int i = 0; i < rn; ++i) {
        if (std::strcmp(rr[i].name, "count_cancel_ratio") == 0 && std::strcmp(rr[i].key, "acct=1") == 0) {
            ratio_ok = rr[i].current == 500000;
        }
    }
    expect(ratio_ok, "cancel ratio is ppm");
    expect(std::strcmp(pitlane::risk_axis_name(pitlane::RiskAxis::AccountStrategy), "account&strategy") == 0,
           "axis name");
}

// The operator audit row keeps who asked, what they asked for, and the reply, so
// the events view can show a real operator log instead of only a code.
static void check_audit_detail() {
    pitlane::OpsChannel<8> ch;
    pitlane::OpsResult r{};
    r.seq = ch.alloc_seq();
    r.id = 7;
    r.code = 3;
    std::snprintf(r.msg, sizeof r.msg, "rejected: lot size on 1");
    ch.ack(r, 1234567, static_cast<uint8_t>(pitlane::OpsKind::Direct));
    pitlane::OpsAuditRec out[4]{};
    expect(ch.recent_audit(out, 4) == 1, "audit row recorded");
    expect(out[0].code == 3 && out[0].kind == static_cast<uint8_t>(pitlane::OpsKind::Direct), "audit code/kind");
    // The reply text now travels with the row rather than living only in the
    // transient result slot.
    expect(std::strstr(out[0].rsp, "lot size") != nullptr, "audit keeps the reply text");
    expect(out[0].user[0] == 0 && out[0].req[0] == 0, "operator fields start empty");
}

// Confirming an alarm clears it: one seq acknowledges that entry, an empty
// request clears everything raised so far, and a later alarm still raises.
static void check_alarm_confirm() {
    pitlane::AlarmBoard b;
    const int64_t s1 = b.push(pitlane::kAlarmRisk, pitlane::kAlarmWarn, pitlane::kEnvTest, 1000, "first");
    const int64_t s2 = b.push(pitlane::kAlarmReject, pitlane::kAlarmWarn, pitlane::kEnvTest, 2000, "second");
    pitlane::Alarm out[8]{};
    expect(b.recent(out, 8, 0, pitlane::kEnvTest, true) == 2, "two alarms raised");
    expect(s1 > 0 && s2 > s1, "alarm seq advances");

    expect(!b.confirm(0), "confirm refuses a zero seq");
    expect(!b.confirm(999999), "confirm refuses an unknown seq");
    expect(b.confirm(s1), "confirm one alarm");
    expect(b.recent(out, 8, 0, pitlane::kEnvTest, true) == 1, "confirmed alarm is cleared");
    expect(std::strcmp(out[0].text, "second") == 0, "the other alarm remains");
    expect(b.confirm(s1), "confirming twice is harmless");

    const int64_t upto = b.clear_all();
    expect(upto == s2, "clear_all covers what was raised");
    expect(b.recent(out, 8, 0, pitlane::kEnvTest, true) == 0, "clear_all removes everything");
    expect(b.cleared_upto() == s2, "cleared_upto reports the watermark");

    // A cleared watermark is not a mute: anything raised afterwards reports.
    const int64_t s3 = b.push(pitlane::kAlarmLink, pitlane::kAlarmCritical, pitlane::kEnvTest, 3000, "later");
    expect(s3 > upto, "a later alarm gets a new seq");
    expect(b.recent(out, 8, 0, pitlane::kEnvTest, true) == 1, "later alarm is visible");
    expect(std::strcmp(out[0].text, "later") == 0, "later alarm is the right one");
}

// The risk history ring keeps the trend the console draws.
static void check_risk_history() {
    pitlane::RiskHistory<8> h;
    expect(h.size() == 0, "history starts empty");
    for (int i = 1; i <= 5; ++i) {
        pitlane::RiskPoint p{};
        p.stamp_us = i * 1000;
        p.place_cnt = i;
        h.add(p);
    }
    expect(h.size() == 5, "history rows");
    pitlane::RiskPoint p0{};
    h.at(0, p0);
    expect(p0.place_cnt == 1, "history oldest first");
    pitlane::RiskPoint out[8]{};
    expect(h.since(2000, out, 8) == 3, "history since trims");
    expect(out[0].place_cnt == 3, "history since keeps order");
    // Overflow drops the oldest rather than growing.
    for (int i = 6; i <= 12; ++i) {
        pitlane::RiskPoint p{};
        p.stamp_us = i * 1000;
        p.place_cnt = i;
        h.add(p);
    }
    expect(h.size() == 8, "history capped");
    h.at(0, p0);
    expect(p0.place_cnt == 5, "history dropped the first four");
}

// The CPU split is a share of the same delta, so each part stays in range. This
// guards the width bug: a ppm value does not fit in int16, and truncating it
// produced a negative idle share. Iowait is read apart from idle, so a box
// blocked on its disk no longer reports as idle.
static void check_cpu_split() {
    pitlane::HealthSample hs{};
    pitlane::health_sample(hs, 1000000);
    expect(hs.cpu_idle_ppm >= 0 && hs.cpu_idle_ppm <= 1000000, "idle share is a sane ppm");
    expect(hs.cpu_user_ppm >= 0 && hs.cpu_user_ppm <= 1000000, "user share is a sane ppm");
    expect(hs.cpu_sys_ppm >= 0 && hs.cpu_sys_ppm <= 1000000, "sys share is a sane ppm");
    expect(hs.cpu_iowait_ppm >= 0 && hs.cpu_iowait_ppm <= 1000000, "iowait share is a sane ppm");
    expect(hs.cpu_count > 0, "core count sampled");
    // idle and iowait are disjoint slices of the same delta, so they cannot add
    // past a full core-second set.
    expect(hs.cpu_idle_ppm + hs.cpu_iowait_ppm <= 1000000, "idle and iowait do not overlap");
}

// role_beat.hpp: a role that stamped and went quiet is stalled, which is the case
// a pid check cannot see. A role that never stamped is absent, not broken, so it
// is Unknown and does not count against the deployment.
static void check_role_beat() {
    using pitlane::RoleState;
    expect(pitlane::role_beat_state(0, 10000000, 5000000) == RoleState::Unknown, "role never stamped");
    expect(pitlane::role_beat_state(9000000, 10000000, 5000000) == RoleState::Live, "role fresh");
    // At exactly the limit the role is still live; only a longer silence stalls.
    expect(pitlane::role_beat_state(5000000, 10000000, 5000000) == RoleState::Live, "role exactly at the limit");
    expect(pitlane::role_beat_state(4999999, 10000000, 5000000) == RoleState::Stale, "role past the limit");
    expect(pitlane::role_beat_state(5000000, 10000000, 0) == RoleState::Live, "no limit means any stamp is live");

    pitlane::RoleBeat r{};
    pitlane::role_beat_fill(r, "md", 9000000, 10000000, 5000000);
    expect(std::strcmp(r.name, "md") == 0 && r.age_us == 1000000 && r.state == RoleState::Live, "fill live");
    // A stamp slightly ahead of the reader must not produce a negative age, or a
    // "worst first" table would sort a healthy role to the top.
    pitlane::role_beat_fill(r, "td", 10500000, 10000000, 5000000);
    expect(r.age_us == 0 && r.state == RoleState::Live, "future stamp clamps");

    pitlane::RoleBeat rows[3]{};
    pitlane::role_beat_fill(rows[0], "md", 9900000, 10000000, 5000000);
    pitlane::role_beat_fill(rows[1], "td", 1000000, 10000000, 5000000);
    pitlane::role_beat_fill(rows[2], "engine", 0, 10000000, 5000000);
    expect(pitlane::role_beat_live(rows, 3) == 1, "one live role");
    expect(pitlane::role_beat_stalled(rows, 3) == 1, "one stalled role");
    // The engine never stamped: absent, and not counted as stalled.
    expect(rows[2].state == RoleState::Unknown, "unstamped role unknown");
    expect(std::strcmp(pitlane::role_slot_name(0), "md") == 0, "slot md");
    expect(std::strcmp(pitlane::role_slot_name(1), "td") == 0, "slot td");
    expect(std::strcmp(pitlane::role_slot_name(2), "engine") == 0, "slot engine");
    expect(std::strcmp(pitlane::role_state_name(RoleState::Stale), "stale") == 0, "role state name");
}

// app_list.hpp: the expected process inventory, read from a file.
static void check_app_list() {
    char path[96];
    ci_path(path, sizeof path, "ops_apps_ci.conf");
    std::FILE* f = std::fopen(path, "w");
    if (f) {
        std::fprintf(f, "# comment\n");
        std::fprintf(f, "app = engine engine order=1 path=./run config=live.conf\n");
        std::fprintf(f, "app = strat strat order=2 depends=engine python=1 window=0900-1500\n");
        std::fprintf(f, "app = td td order=1 depends=engine enabled=0\n");
        std::fprintf(f, "not_an_app = x y\n");
        std::fclose(f);
    }
    pitlane::AppSpec apps[8]{};
    const int n = pitlane::load_apps(path, apps, 8);
    expect(n == 3, "app list count");
    pitlane::sort_apps(apps, n);
    expect(std::strcmp(apps[0].name, "engine") == 0 && apps[0].order == 1, "engine starts first");
    expect(std::strcmp(apps[1].name, "td") == 0, "same order sorts by name");
    expect(apps[1].enabled == 0, "disabled row parses");
    expect(std::strcmp(apps[2].depends, "engine") == 0, "depends parses");
    expect(apps[2].python == 1, "python flag parses");
    expect(apps[2].begin_min == 540 && apps[2].end_min == 900, "window becomes minutes");
    expect(pitlane::load_apps("/nonexistent/apps.conf", apps, 8) == -1, "missing file returns -1");
    ::unlink(path);
}

// app_list.hpp: the expected-vs-running join behind the process inventory table.
static void check_app_health() {
    pitlane::AppSpec spec[4]{};
    std::strcpy(spec[0].name, "engine");
    spec[0].enabled = 1;
    std::strcpy(spec[1].name, "td");
    spec[1].enabled = 1;
    std::strcpy(spec[2].name, "ghost");
    spec[2].enabled = 1;
    std::strcpy(spec[3].name, "off");
    spec[3].enabled = 0;

    pitlane::AppLive live[3]{};
    std::strcpy(live[0].name, "engine");
    live[0].running = 1;
    std::strcpy(live[1].name, "td");
    // Known to the host and not up: no running or failed flag set.
    std::strcpy(live[2].name, "off");
    live[2].failed = 1;

    expect(pitlane::app_health(spec[0], live, 3) == pitlane::AppHealth::Running, "health running");
    expect(pitlane::app_health(spec[1], live, 3) == pitlane::AppHealth::Stopped, "health stopped");
    // A name the live set never mentions is a config typo, not a stopped app.
    expect(pitlane::app_health(spec[2], live, 3) == pitlane::AppHealth::Missing, "health missing");
    // enabled=0 wins even though the host lists the process as failed.
    expect(pitlane::app_health(spec[3], live, 3) == pitlane::AppHealth::Disabled, "health disabled");
    expect(pitlane::app_health(spec[0], nullptr, 0) == pitlane::AppHealth::Unknown, "health unknown");
    // A failed process that is not disabled reports Failed.
    spec[3].enabled = 1;
    expect(pitlane::app_health(spec[3], live, 3) == pitlane::AppHealth::Failed, "health failed");
    spec[3].enabled = 0;

    expect(std::strcmp(pitlane::app_health_name(pitlane::AppHealth::Missing), "missing") == 0, "health name missing");
    expect(std::strcmp(pitlane::app_health_name(pitlane::AppHealth::Unknown), "unknown") == 0, "health name unknown");

    int running = -1;
    int missing = -1;
    const int bad = pitlane::app_health_tally(spec, 4, live, 3, &running, &missing);
    expect(running == 1, "tally running");
    expect(missing == 1, "tally missing");
    // td (stopped) and ghost (missing) need attention; disabled does not.
    expect(bad == 2, "tally not-running");
    expect(pitlane::app_health_tally(spec, 4, nullptr, 0, &running, &missing) == 0, "tally unknown is neutral");
    expect(running == 0 && missing == 0, "tally unknown counts nothing");
}

// The risk-exemption matcher behind `risk_exempt` in the ops conf. Exact ids,
// so `mm` must not exempt `mm2`, and an empty list or id exempts nothing.
static void check_risk_exempt() {
    expect(!pitlane::risk_exempt_has(nullptr, "mm"), "exempt null list");
    expect(!pitlane::risk_exempt_has("", "mm"), "exempt empty list");
    expect(!pitlane::risk_exempt_has("mm", nullptr), "exempt null id");
    expect(!pitlane::risk_exempt_has("mm", ""), "exempt empty id");
    expect(pitlane::risk_exempt_has("mm", "mm"), "exempt single");
    expect(pitlane::risk_exempt_has(" mm ", "mm"), "exempt padded");
    expect(pitlane::risk_exempt_has("a,mm,b", "mm"), "exempt middle");
    expect(pitlane::risk_exempt_has("a mm b", "mm"), "exempt space separated");
    expect(pitlane::risk_exempt_has("a,,mm,", "mm"), "exempt empty fields");
    expect(!pitlane::risk_exempt_has("mm2", "mm"), "exempt prefix does not match");
    expect(!pitlane::risk_exempt_has("mm", "mm2"), "exempt longer id does not match");
    expect(!pitlane::risk_exempt_has("mm22,x", "mm2"), "exempt suffix does not match");
    expect(pitlane::risk_exempt_has("MM,mm", "mm"), "exempt exact among others");
}

// Board lot and settlement rules a cash equity needs. Futures and HK names use
// the same gate with the lot left at zero and the settlement axis off.
static void check_rms_lot_and_settle() {
    pitlane::Rms rms;
    rms.set(pitlane::RmsLimits{});
    pitlane::Pms<8> pms;
    pitlane::PmsFill pf{};
    pf.acct = 1;
    pf.name = 1;
    pf.side = 1;
    pf.qty = 300;
    pf.px = 1000;
    expect(pms.apply(pf), "lot pms open");

    pitlane::RmsReq r{};
    r.acct = 1;
    r.name = 1;
    r.side = 1;
    r.px = 1000;
    r.lot = 100;
    r.lot_min = 100;
    r.pos = pms.find(1, 1);
    r.free_cash = 1000000000;

    r.qty = 200;
    expect(rms.check(r) == pitlane::RmsCode::Ok, "lot whole board lot");
    r.qty = 250;
    expect(rms.check(r) == pitlane::RmsCode::Lot, "lot partial board lot refused");
    r.qty = 50;
    expect(rms.check(r) == pitlane::RmsCode::Lot, "lot below one board lot refused");
    r.lot_max = 100;
    r.qty = 200;
    expect(rms.check(r) == pitlane::RmsCode::Qty, "lot above the maximum refused");
    r.lot_max = 0;
    r.lot = 0;
    r.qty = 250;
    expect(rms.check(r) == pitlane::RmsCode::Ok, "no board lot leaves quantity free");

    // T+1: a sell may only use what was held before this session. A buy that
    // reduces a short is not a settlement question.
    r.lot = 100;
    r.qty = 100;
    r.off = 1;
    r.side = 2;
    r.free_cash = 1000000000;
    r.sellable = 100;
    expect(rms.check(r) == pitlane::RmsCode::Ok, "settle carries a settled lot");
    r.qty = 200;
    expect(rms.check(r) == pitlane::RmsCode::Settle, "settle refuses today's lot");
    expect(std::strcmp(pitlane::rms_code_name(pitlane::RmsCode::Settle), "not settled (T+1)") == 0, "settle reason");
    r.sellable = -1;
    expect(rms.check(r) == pitlane::RmsCode::Ok, "settle axis off for T+0");
    r.sellable = 0;
    r.off = 0;
    r.side = 2;
    expect(rms.check(r) == pitlane::RmsCode::Ok, "short open skips settlement");
    r.side = 1;
    r.qty = 100;
    expect(rms.check(r) == pitlane::RmsCode::Ok, "buy skips settlement");

    // Which classes settle T+1.
    expect(pitlane::t1_settles(pitlane::kInstrAStock) && pitlane::t1_settles(pitlane::kInstrEtf), "t+1 classes");
    expect(!pitlane::t1_settles(pitlane::kInstrHkStock) && !pitlane::t1_settles(pitlane::kInstrFuture) &&
               !pitlane::t1_settles(pitlane::kInstrOption),
           "t+0 classes");

    // instruments.conf carries the board lot into the registry.
    char path[96];
    ci_path(path, sizeof path, "ops_lot_ci.conf");
    std::FILE* f = std::fopen(path, "w");
    if (f) {
        std::fprintf(f, "instrument = 1 astock CNY 1 1 0 0 lot=100 min_qty=100 max_qty=100000\n");
        std::fprintf(f, "instrument = 2 future CNY 1 10 0 0\n");
        std::fclose(f);
    }
    pitlane::InstrumentRegistry reg;
    expect(reg.load(path), "lot registry load");
    const pitlane::InstrSpec* a = reg.by_name(1);
    expect(a && a->lot == 100 && a->qty_ok(200) && !a->qty_ok(150) && !a->qty_ok(50), "lot registry qty");
    const pitlane::InstrSpec* fut = reg.by_name(2);
    expect(fut && fut->lot == 1 && fut->qty_ok(1) && fut->qty_ok(3), "future has no board lot");
    ::unlink(path);
}

static void check_session_mode() {
    pitlane::OpsUserStore users;
    expect(users.add("risk1", "secret1", pitlane::kRoleRisk, false, nullptr), "session user");
    expect(pitlane::ops_has(pitlane::ops_role_perms(pitlane::kRoleRisk), pitlane::kPermClear), "risk has clearing");
    pitlane::OpsSessionStore sessions;
    const int idx = sessions.create(users.at(0), 1000, nullptr, pitlane::kEnvLive);
    expect(idx >= 0 && sessions.at(idx).mode == pitlane::kEnvLive, "session live mode");
    const int idx2 = sessions.create(users.at(0), 1000, nullptr);
    expect(idx2 >= 0 && sessions.at(idx2).mode == pitlane::kEnvTest, "session default test mode");
}

static void fill_spec(pitlane::StratSpec& s, const char* id) {
    std::snprintf(s.id, sizeof s.id, "%s", id);
    s.acct = 1;
    s.instrument = 1;
    s.kind = 2;
    s.window = 16;
    s.sign = 1;
    s.threshold_ppm = 10;
    s.qty = 1;
    s.cooldown_us = 1000000;
    s.env = 0;
}

static pitlane::StratCmd make_strat_cmd(uint8_t kind, const char* id, uint8_t env, uint64_t seq) {
    pitlane::StratCmd c{};
    c.seq = seq;
    c.kind = kind;
    c.env = env;
    std::snprintf(c.id, sizeof c.id, "%s", id);
    return c;
}

static void check_strategy_registry() {
    pitlane::StrategyRegistry reg;
    pitlane::StratSpec spec{};
    fill_spec(spec, "s1");
    const int slot = reg.apply_add(spec, 1000);
    expect(slot == 0 && reg.used(slot) && reg.state(slot) == pitlane::kStratIdle, "strat add");
    expect(reg.apply_add(spec, 1001) < 0, "strat duplicate rejected");
    expect(reg.find("s1") == slot && reg.find("nope") < 0, "strat find");

    pitlane::StratCmd c = make_strat_cmd(pitlane::kStratCmdStart, "s1", 0, 1);
    expect(reg.apply(c, 2000) == slot && reg.state(slot) == pitlane::kStratRunning, "strat start");
    c.kind = pitlane::kStratCmdPause;
    expect(reg.apply(c, 3000) == slot && reg.state(slot) == pitlane::kStratPaused, "strat pause");
    c.kind = pitlane::kStratCmdResume;
    expect(reg.apply(c, 4000) == slot && reg.state(slot) == pitlane::kStratRunning, "strat resume");
    c.kind = pitlane::kStratCmdStop;
    expect(reg.apply(c, 5000) == slot && reg.state(slot) == pitlane::kStratStopped, "strat stop");

    const pitlane::StratCmd queued = make_strat_cmd(pitlane::kStratCmdStart, "s1", 0, 42);
    expect(reg.submit(queued), "strat submit");
    pitlane::StratCmd taken{};
    expect(reg.take(taken) && taken.seq == 42 && taken.kind == queued.kind && std::strcmp(taken.id, "s1") == 0,
           "strat take roundtrip");

    pitlane::StratRow row{};
    std::snprintf(row.id, sizeof row.id, "s2");
    row.state = pitlane::kStratRunning;
    row.kind = 2;
    row.window = 16;
    row.sign = -1;
    row.env = 0;
    row.acct = 2;
    row.instrument = 3;
    row.threshold_ppm = 77;
    row.qty = 5;
    row.factor = 123;
    row.position = -2;
    row.signals = 9;
    row.orders = 8;
    row.rejects = 1;
    row.realized = 40;
    row.unrealized = -7;
    row.last_sig_us = 111;
    row.started_us = 222;
    std::snprintf(row.note, sizeof row.note, "hello");
    reg.publish(1, row);
    pitlane::StratRow got{};
    expect(reg.read(1, got), "strat read");
    expect(std::strcmp(got.id, row.id) == 0 && got.state == row.state && got.kind == row.kind &&
               got.window == row.window && got.sign == row.sign && got.env == row.env && got.acct == row.acct &&
               got.instrument == row.instrument && got.threshold_ppm == row.threshold_ppm && got.qty == row.qty &&
               got.factor == row.factor && got.position == row.position && got.signals == row.signals &&
               got.orders == row.orders && got.rejects == row.rejects && got.realized == row.realized &&
               got.unrealized == row.unrealized && got.last_sig_us == row.last_sig_us &&
               got.started_us == row.started_us && std::strcmp(got.note, row.note) == 0,
           "strat row roundtrip");

    const pitlane::StratCmd wrong = make_strat_cmd(pitlane::kStratCmdStart, "s1", 1, 2);
    expect(reg.apply(wrong, 6000) < 0 && reg.state(slot) == pitlane::kStratStopped, "strat env mismatch");

    for (int i = 2; i <= pitlane::StrategyRegistry::kMaxStrategies; ++i) {
        pitlane::StratSpec extra{};
        char id[24];
        std::snprintf(id, sizeof id, "s%d", i);
        fill_spec(extra, id);
        expect(reg.apply_add(extra, 7000 + i) >= 0, "strat fill slot");
    }
    expect(reg.active_count() == pitlane::StrategyRegistry::kMaxStrategies, "strat full count");

    pitlane::StratSpec over{};
    fill_spec(over, "s9");
    expect(reg.apply_add(over, 9000) < 0, "strat full rejected");
}

static void check_group_risk() {
    pitlane::GroupRiskBook b{};
    b.clear(0);
    pitlane::GroupCaps caps{};
    caps.max_gross = 1000;
    caps.max_net = 600;
    caps.max_acct = 400;
    expect(b.set_caps(0, caps), "group caps");
    expect(b.add(0, 1, 5, 100), "group add long");
    expect(b.add(0, 2, -2, 100), "group add short");
    expect(!b.add(0, 33, 1, 1), "group bad account");
    expect(!b.add(9, 1, 1, 1), "group bad group");
    b.evaluate(1000);
    const pitlane::GroupRow& r = b.row(0);
    expect(r.gross == 700, "group gross");
    expect(r.net == 300, "group net");
    expect(r.largest == 500, "group largest");
    expect(r.accounts == 2, "group accounts");
    expect((r.breach & pitlane::kGroupAcct) != 0, "group account breach");
    expect(b.blocked(0), "group blocked");
    expect(b.gross_headroom(0) == 300, "group gross headroom");
    expect(b.net_headroom(0) == 300, "group net headroom");
    b.halt(0, true);
    b.evaluate(2000);
    expect((b.row(0).breach & pitlane::kGroupHalted) != 0, "group halt keeps");
    b.halt(0, false);
    b.evaluate(3000);
    expect((b.row(0).breach & pitlane::kGroupHalted) == 0, "group halt clears");

    pitlane::GroupRiskBook z{};
    z.clear(0);
    z.add(0, 1, 100, 1000000);
    z.evaluate(0);
    expect(!z.blocked(0), "group caps off");
    expect(z.gross_headroom(0) == INT64_MAX, "group headroom off");
    expect(z.row(0).gross > 0, "group gross large");
}

static void check_parity() {
    // --- income and expense ledger ---------------------------------------
    {
        pitlane::ClearingBook b;
        b.reset(1, pitlane::kEnvTest);
        b.set_cash(1000000);
        b.set_shares(1000000);
        b.accrue_expense(pitlane::kClrMgmtFee, 100, 1000);
        b.accrue_expense(pitlane::kClrCustodyFee, 40, 1001);
        b.accrue_expense(pitlane::kClrMgmtFee, -40, 1002); // reversal
        b.accrue_interest(25, 1003);
        pitlane::ClearingReport r{};
        b.report(nullptr, 0, pitlane::kEnvTest, r);
        expect(r.expense == 125 && r.mgmt_fee == 60 && r.custody_fee == 40, "accrual buckets");
        expect(r.fin_interest == 25 && r.income == 0, "accrual interest");
        expect(r.cash_balance == 999875 && r.equity == r.cash_balance, "accrual cash");
        expect(r.today_pnl == -125 && r.total_pnl == -125, "accrual pnl");
        b.deposit(500, 0, 1004);
        b.withdraw(200, 0, 1005);
        b.report(nullptr, 0, pitlane::kEnvTest, r);
        expect(r.cash_balance == 1000175 && r.net_flow == 300, "flow cash");
        expect(r.today_pnl == -125 && r.total_pnl == -125, "flow excluded from pnl");

        char csv[96];
        ci_path(csv, sizeof csv, "ops_parity_ci.csv");
        expect(b.snapshot_csv(csv, 0), "parity csv");
        std::FILE* cf = std::fopen(csv, "r");
        expect(cf != nullptr, "parity csv reopen");
        if (cf) {
            char line[512];
            expect(std::fgets(line, sizeof line, cf) != nullptr, "parity csv header");
            expect(std::strstr(line, "cum_nav,income,expense,net_flow") != nullptr, "parity csv columns");
            std::fclose(cf);
        }
        std::remove(csv);
    }

    // --- cash dividend, withholding, idempotency, shorts ------------------
    {
        pitlane::ClearingBook b;
        b.reset(3, pitlane::kEnvTest);
        b.set_cash(0);
        b.set_shares(1000000);
        pitlane::ClrFillIn f{};
        f.name = 10;
        f.side = 1;
        f.qty = 1000;
        f.px = 100000;
        b.apply(f, 1);
        pitlane::ClrCorp c{};
        c.name = 10;
        c.event_id = 7;
        c.kind = pitlane::kClrCashDiv;
        c.per10_cash = 5000;
        c.tax_ppm = 100000;
        const pitlane::ClrCorpOut o = b.apply_corp(c, 2);
        expect(o.applied && o.cash == 45 && o.tax == 5, "cash dividend net of tax");
        expect(b.income() == 45 && b.cash_balance() == 45, "cash dividend books income");
        const pitlane::ClrCorpOut again = b.apply_corp(c, 3);
        expect(!again.applied && b.income() == 45 && b.cash_balance() == 45, "cash dividend idempotent");
        expect(b.distributions_ppm() == 50, "dividend distribution ppm");
        expect(b.cumulative_nav() == b.unit_nav() + b.distributions_ppm(), "cumulative nav");

        pitlane::ClearingBook s;
        s.reset(4, pitlane::kEnvTest);
        s.set_cash(1000);
        s.set_shares(1000);
        pitlane::ClrFillIn g{};
        g.name = 11;
        g.side = 2;
        g.qty = 100;
        g.px = 100000;
        g.allow_short = true;
        s.apply(g, 1);
        pitlane::ClrCorp sc = c;
        sc.name = 11;
        const pitlane::ClrCorpOut so = s.apply_corp(sc, 2);
        expect(so.applied && so.cash == -5 && so.tax == 0, "short dividend payable");
        expect(s.income() == -5 && s.cash_balance() == 995, "short dividend cash");
    }

    // --- stock dividend, short block, split and merge ---------------------
    {
        pitlane::ClearingBook b;
        b.reset(5, pitlane::kEnvTest);
        b.set_cash(0);
        b.set_shares(1000);
        pitlane::ClrFillIn f{};
        f.name = 12;
        f.side = 1;
        f.qty = 1000;
        f.px = 100000;
        b.apply(f, 1);
        pitlane::ClrCorp c{};
        c.name = 12;
        c.event_id = 1;
        c.kind = pitlane::kClrStockDiv;
        c.per10_stock = 3;
        const pitlane::ClrCorpOut o = b.apply_corp(c, 2);
        expect(o.applied && o.qty_added == 300 && b.net_qty(12) == 1300, "stock dividend shares");
        pitlane::ClrMark m[1]{};
        m[0].name = 12;
        m[0].last = 100000;
        pitlane::ClearingReport r{};
        b.report(m, 1, pitlane::kEnvTest, r);
        expect(r.unrealized == 3000, "stock dividend zero cost");

        pitlane::ClrCorp sp{};
        sp.name = 12;
        sp.event_id = 2;
        sp.kind = pitlane::kClrSplit;
        sp.num = 2;
        sp.den = 1;
        const pitlane::ClrCorpOut so = b.apply_corp(sp, 3);
        expect(so.applied && so.qty_added == 1300 && b.net_qty(12) == 2600, "split doubles quantity");
        m[0].last = 50000;
        b.report(m, 1, pitlane::kEnvTest, r);
        expect(r.unrealized == 3000, "split keeps value");
        sp.event_id = 3;
        sp.num = 0;
        const pitlane::ClrCorpOut bad = b.apply_corp(sp, 4);
        expect(!bad.applied && b.net_qty(12) == 2600, "invalid split rejected");
        sp.num = 1;
        sp.den = 2;
        sp.event_id = 4;
        sp.kind = pitlane::kClrMerge;
        const pitlane::ClrCorpOut mo = b.apply_corp(sp, 5);
        expect(mo.applied && mo.qty_removed == 1300 && b.net_qty(12) == 1300, "merge halves quantity");
        m[0].last = 100000;
        b.report(m, 1, pitlane::kEnvTest, r);
        expect(r.row[0].avg_long == 76923, "merge keeps cost basis");
        const pitlane::ClrCorpOut replay = b.apply_corp(sp, 6);
        expect(!replay.applied && b.net_qty(12) == 1300, "merge replay idempotent");
        sp.event_id = 7;
        sp.num = 2;
        sp.den = 1;
        expect(!b.apply_corp(sp, 7).applied && b.net_qty(12) == 1300, "merge requires a shrinking ratio");

        pitlane::ClearingBook shorted;
        shorted.reset(6, pitlane::kEnvTest);
        pitlane::ClrFillIn sh{};
        sh.name = 13;
        sh.side = 2;
        sh.qty = 100;
        sh.px = 100000;
        sh.allow_short = true;
        shorted.apply(sh, 1);
        pitlane::ClrCorp sd{};
        sd.name = 13;
        sd.event_id = 9;
        sd.kind = pitlane::kClrStockDiv;
        sd.per10_stock = 2;
        const pitlane::ClrCorpOut blocked = shorted.apply_corp(sd, 2);
        expect(!blocked.applied && blocked.short_blocked && shorted.net_qty(13) == -100, "stock dividend blocks short");

        pitlane::ClearingBook round;
        round.reset(7, pitlane::kEnvTest);
        pitlane::ClrFillIn rf{};
        rf.name = 14;
        rf.side = 1;
        rf.qty = 10;
        rf.px = 100000;
        round.apply(rf, 1);
        pitlane::ClrCorp rev{};
        rev.name = 14;
        rev.event_id = 1;
        rev.kind = pitlane::kClrSplit;
        rev.num = 1;
        rev.den = 3;
        expect(round.apply_corp(rev, 2).applied && round.net_qty(14) == 3, "split rounds down");
    }

    // --- shares, unit NAV, and period sums --------------------------------
    {
        pitlane::ClearingBook b;
        b.reset(8, pitlane::kEnvTest);
        b.set_cash(1000000);
        b.set_shares(1000000);
        pitlane::ClearingReport r{};
        b.report(nullptr, 0, pitlane::kEnvTest, r);
        expect(r.unit_nav == 1000000, "unit nav at par");
        expect(b.subscribe(500, 1), "subscribe accepted");
        b.report(nullptr, 0, pitlane::kEnvTest, r);
        expect(r.cash_balance == 1000500 && r.shares == 1000500 && r.shares_in == 500, "subscribe books shares");
        expect(r.today_pnl == 0 && r.net_flow == 500, "subscribe moves cash");
        expect(!b.redeem(2000000, 2), "redeem above balance rejected");
        expect(b.redeem(500, 3), "redeem accepted");
        b.report(nullptr, 0, pitlane::kEnvTest, r);
        expect(r.cash_balance == 1000000 && r.shares == 1000000 && r.shares_out == 500, "redeem retires shares");
        expect(r.today_pnl == 0 && r.net_flow == 0, "redeem moves cash");

        pitlane::ClearingBook p;
        p.reset(9, pitlane::kEnvTest);
        p.set_cash(1000000);
        p.set_shares(1000000);
        pitlane::ClrFillIn f{};
        f.name = 20;
        f.side = 1;
        f.qty = 1000;
        f.px = 100000;
        p.apply(f, 1);
        pitlane::ClrMark m[1]{};
        m[0].name = 20;
        m[0].last = 110000;
        m[0].settle = 110000;
        p.report(m, 1, pitlane::kEnvTest, r);
        const int64_t now = 1767225600000000ll; // 2026-01-01T00:00:00Z
        p.settle(now, m, 1);
        pitlane::ClearingReport pr{};
        p.report(m, 1, pitlane::kEnvTest, pr);
        expect(pr.days == 1 && pr.day[0].pnl == 1000, "day pnl recorded");
        expect(pr.today_pnl == 0, "settled day is flat");
        const pitlane::ClrPeriod per = pitlane::clr_period(pr, now + 1000);
        expect(per.today == 0 && per.d7 == 1000 && per.d30 == 1000 && per.ytd == 1000, "period sums");
        expect(pitlane::clr_year_of(now) == 2026 && pitlane::clr_year_of(now - 1000000) == 2025,
               "period year boundary");
    }

    // --- custodian statements and three-way reconciliation -----------------
    {
        char pa[128];
        char pb[128];
        ci_path(pa, sizeof pa, "ops_stmt_a.csv");
        ci_path(pb, sizeof pb, "ops_stmt_b.csv");
        std::FILE* f = std::fopen(pa, "w");
        expect(f != nullptr, "statement write");
        if (f) {
            std::fprintf(f, "name,qty,equity,realized,unrealized\r\n# comment\r\n1,100,25,10,20\r\n2,40\r\n\r\n");
            std::fclose(f);
        }
        pitlane::StmtBook a;
        expect(a.load_csv(pa) && a.count() == 2, "statement parse rows");
        const pitlane::StmtRow* r1 = a.find(1);
        expect(r1 && r1->qty == 100 && r1->equity == 25 && r1->unrealized == 20, "statement row values");
        const pitlane::StmtRow* r2 = a.find(2);
        expect(r2 && r2->qty == 40 && r2->equity == 0, "statement optional money columns");

        pitlane::StmtBook b;
        expect(!b.load_csv(pb), "statement missing file");

        pitlane::ClearingReport rep{};
        rep.rows = 2;
        rep.row[0].name = 1;
        rep.row[0].long_qty = 100;
        rep.row[0].realized = 10;
        rep.row[0].unrealized = 20;
        rep.row[0].fees = 5;
        rep.row[1].name = 2;
        rep.row[1].long_qty = 50;

        pitlane::ReconOut out{};
        expect(pitlane::recon_three_way(rep, &a, nullptr, 0, 0, out), "recon runs");
        expect(out.count == 2 && out.qty_breaks == 1 && out.money_breaks == 0, "recon qty break");
        expect(out.line[0].present == 3 && !out.line[0].qty_bad && !out.line[0].money_bad, "recon clean name");
        expect(out.line[1].dqty[0] == 10 && out.line[1].qty_bad, "recon difference value");
        expect(out.line[1].dqty[1] == pitlane::kReconMissing, "recon missing source");

        pitlane::ReconOut tol{};
        pitlane::recon_three_way(rep, &a, nullptr, 10, 0, tol);
        expect(tol.qty_breaks == 0, "recon inclusive tolerance");

        // Statement B adds a name and disagrees on equity for name 1.
        f = std::fopen(pb, "w");
        if (f) {
            std::fprintf(f, "name,qty,equity,realized,unrealized\n1,100,30,10,20\n3,7,70,0,70\n");
            std::fclose(f);
        }
        pitlane::StmtBook b2;
        expect(b2.load_csv(pb) && b2.count() == 2, "statement b parse");
        pitlane::ReconOut three{};
        pitlane::recon_three_way(rep, &a, &b2, 0, 0, three);
        expect(three.count == 3, "recon union of names");
        expect(three.line[0].present == 7 && three.line[0].money_bad, "recon money break");
        expect(three.line[0].dequity[1] == -5, "recon internal to b");
        expect(three.line[2].present == 4 && !three.line[2].qty_bad, "recon b-only name");

        char pc[160];
        ci_path(pc, sizeof pc, "ops_recon_ci.csv");
        expect(pitlane::recon_csv(three, pc), "recon csv");
        std::FILE* cf = std::fopen(pc, "r");
        expect(cf != nullptr, "recon csv reopen");
        if (cf) {
            char line[512];
            expect(std::fgets(line, sizeof line, cf) != nullptr && std::strncmp(line, "name,present,qty_i", 18) == 0,
                   "recon csv header");
            std::fclose(cf);
        }
        std::remove(pc);
        std::remove(pa);
        std::remove(pb);
    }

    // --- host health ------------------------------------------------------
    {
        pitlane::HealthSample hs{};
        pitlane::HealthLimits lim{};
        pitlane::HealthState st{};
        hs.cpu_ppm = 800000;
        pitlane::health_eval(hs, lim, st);
        expect(st.level == 1 && (st.bits & pitlane::kHealthCpu) != 0, "health warn at eighty percent");
        hs.cpu_ppm = 900000;
        pitlane::health_eval(hs, lim, st);
        expect(st.level == 2, "health critical at limit");
        hs.cpu_ppm = 0;
        hs.mem_ppm = 950000;
        pitlane::health_eval(hs, lim, st);
        expect(st.level == 2 && (st.bits & pitlane::kHealthMem) != 0 && (st.bits & pitlane::kHealthCpu) == 0,
               "health bits follow the sample");
        hs = pitlane::HealthSample{};
        hs.fds = 4096;
        pitlane::health_eval(hs, lim, st);
        expect(st.level == 2 && (st.bits & pitlane::kHealthFds) != 0, "health fd limit");
        hs = pitlane::HealthSample{};
        hs.heartbeat_us = 1600000;
        pitlane::health_eval(hs, lim, st);
        expect(st.level == 1 && (st.bits & pitlane::kHealthHeartbeat) != 0, "health heartbeat warn");
        hs.heartbeat_us = 2000000;
        pitlane::health_eval(hs, lim, st);
        expect(st.level == 2, "health heartbeat critical");
        hs = pitlane::HealthSample{};
        pitlane::health_eval(hs, lim, st);
        expect(st.level == 0 && st.bits == 0, "health recovers");

        pitlane::HealthSample live{};
        pitlane::health_beat(1000000);
        expect(pitlane::health_sample(live, 2000000), "health sample reads proc");
        expect(live.threads >= 1 && live.fds > 0, "health sample counters");
        expect(live.mem_ppm >= 0 && live.mem_ppm <= 1000000 && live.disk_used_ppm >= 0 && live.disk_used_ppm <= 1000000,
               "health sample ratios");
        pitlane::HealthSample live2{};
        expect(pitlane::health_sample(live2, 3000000), "health sample second");
        expect(live2.heartbeat_us == 2000000, "health heartbeat age");
        expect(live2.uptime_s >= 0, "health uptime");
    }
}

static pitlane::SeatSpec seat_of(uint32_t id, const char* name, const char* channel, int32_t cap) {
    pitlane::SeatSpec s{};
    s.id = id;
    std::snprintf(s.name, sizeof s.name, "%s", name);
    std::snprintf(s.channel, sizeof s.channel, "%s", channel);
    std::snprintf(s.exchange, sizeof s.exchange, "SHFE");
    s.max_orders_per_sec = cap;
    return s;
}

static void check_seats() {
    pitlane::SeatRegistry reg;
    expect(reg.add(seat_of(1, "s1", "ch-a", 2)) == 0, "seat add");
    expect(reg.add(seat_of(1, "dup", "ch-a", 0)) == -1, "seat dup");
    expect(reg.add(seat_of(2, "s2", "ch-a", 2)) == 1, "seat add 2");
    expect(reg.channels() == 1 && reg.channel_seats(0) == 2, "seat channel");
    expect(reg.start(1, 10) && reg.start(2, 10), "seat start");

    const int a = reg.pick("ch-a", 20);
    expect(a == 0 || a == 1, "seat pick");
    reg.note_order(a, true, 20);
    const int b = reg.pick("ch-a", 21);
    expect(b >= 0 && b != a, "seat pick least loaded");

    expect(reg.fault(2, 30), "seat fault");
    expect(reg.pick("ch-a", 31) == 0, "seat skip fault");
    expect(reg.pick("no-such", 32) == -1, "seat unknown channel");

    reg.tick_window();
    reg.note_order(0, false, 40);
    expect(reg.at(0).window_orders == 1 && reg.at(0).rejects == 1, "seat counters");
}

static void check_logsearch() {
    pitlane::LogIndex log;
    log.add(1000, pitlane::kLogInfo, pitlane::kLogOrder, "order accepted rb2601");
    log.add(2000, pitlane::kLogWarn, pitlane::kLogRisk, "risk reject: band");
    log.add(3000, pitlane::kLogError, pitlane::kLogOrder, "ORDER timeout tag=7");
    expect(log.count() == 3, "log count");

    pitlane::LogLine out[8]{};
    expect(log.search("order", 0, pitlane::kLogDebug, 0xff, out, 8) == 2, "log ci search");
    expect(out[0].ts_us == 3000 && out[1].ts_us == 1000, "log newest first");
    expect(log.search("ORDER", 1500, pitlane::kLogDebug, 0xff, out, 8) == 1, "log since");
    expect(log.search("", 0, pitlane::kLogWarn, 0xff, out, 8) == 2, "log level");
    expect(log.search("", 0, pitlane::kLogDebug, pitlane::kLogRisk, out, 8) == 1, "log kind");
    expect(log.search("missing", 0, pitlane::kLogDebug, 0xff, out, 8) == 0, "log miss");

    char dump[512];
    const int n = log.dump(dump, sizeof dump);
    expect(n > 0 && std::strstr(dump, "risk reject") != nullptr, "log dump");
}

static void check_canary() {
    pitlane::Canary c;
    pitlane::CanaryPlan p{};
    p.id = 7;
    std::snprintf(p.version, sizeof p.version, "v2");
    p.pct_ppm = 500000;
    p.min_samples = 5;
    p.max_reject_ppm = 50000;
    p.max_slip = 2;
    expect(c.plan(p), "canary plan");
    expect(c.state() == pitlane::kCanaryLive, "canary live");
    const bool b1 = c.pick(12345);
    expect(b1 == c.pick(12345), "canary stable bucket");

    for (int i = 0; i < 5; ++i)
        c.note(true, true, 1);
    expect(c.evaluate(), "canary gate ok");
    expect(c.promote() && c.state() == pitlane::kCanaryPromoted, "canary promote");
    expect(c.pick(99), "canary promoted routes all");

    pitlane::Canary r;
    expect(r.plan(p), "canary2 plan");
    for (int i = 0; i < 5; ++i)
        r.note(true, false, 5);
    expect(!r.evaluate() && !r.promote(), "canary gate reject");
    expect(r.rollback() && r.state() == pitlane::kCanaryRolledBack, "canary rollback");
}

static void check_replayctl() {
    pitlane::ReplayCtl rc;
    rc.load(0, 1000, 2000000);
    expect(rc.play(100), "replay play");
    int64_t tape = 0;
    expect(rc.advance(300, tape) && tape == 400, "replay 2x");
    expect(rc.pause() && rc.state() == pitlane::kReplayPaused, "replay pause");
    expect(!rc.advance(400, tape), "replay paused");
    expect(rc.step(100) && rc.cursor() == 500, "replay step");
    expect(rc.seek(1000, 0) && rc.report().progress_ppm == 1000000, "replay seek end");
    expect(rc.set_speed(500000) && rc.speed() == 500000, "replay speed");
    expect(rc.play(200), "replay play end");
    expect(rc.advance(300, tape) && tape == 1000 && rc.state() == pitlane::kReplayDone, "replay done");
}

static void check_nav_report() {
    using namespace pitlane;
    NavTrack<8> track;
    expect(!track.push(RptPoint{}), "report rejects a zero stamp");
    RptPoint p{};
    p.ts_us = 1000000;
    p.nav_ppm = 1000000;
    p.benchmark_ppm = 1000000;
    p.equity = 100000;
    p.fees = 10;
    expect(track.push(p), "report first point");
    p.ts_us = 86401000000;
    p.nav_ppm = 1100000;
    p.benchmark_ppm = 1050000;
    expect(track.push(p), "report second point");
    p.ts_us = 172801000000;
    p.nav_ppm = 990000;
    p.benchmark_ppm = 1060000;
    p.fees = 40;
    expect(track.push(p), "report third point");
    expect(track.size() == 3, "report retains three points");

    // A repeat timestamp replaces the tail instead of double counting.
    p.nav_ppm = 990000;
    expect(track.push(p) && track.size() == 3, "report replaces a repeated stamp");

    RptStats s{};
    expect(report_fold(track, 0, s), "report folds");
    expect(s.points == 3 && s.intervals == 2, "report interval count");
    expect(s.return_ppm == -10000, "report return");
    expect(s.benchmark_ppm == 60000, "report benchmark");
    expect(s.excess_ppm == -70000, "report excess");
    expect(s.max_drawdown_ppm == 100000, "report drawdown");
    expect(s.realtime_drawdown_ppm == 100000, "report live drawdown");
    expect(s.win_ppm == 500000, "report hit rate");
    expect(s.best_ppm == 100000 && s.worst_ppm == -100000, "report extremes");
    expect(s.volatility_ppm == 100000, "report volatility");
    expect(s.mean_ppm == 0 && s.sharpe_ppm == 0, "report flat mean");
    expect(s.tracking_ppm == 79761, "report tracking error");
    expect(s.info_ppm < 0, "report negative information ratio");
    expect(s.annual_ppm == -1825000, "report annualised");
    expect(s.fees == 40, "report fees");

    // Period starts: 2026-11-17 12:00 UTC.
    const int64_t noon = 1794916800ll * 1000000;
    expect(rpt_since(static_cast<uint8_t>(RptPeriod::Daily), noon) == 1794873600ll * 1000000, "daily start");
    expect(rpt_since(static_cast<uint8_t>(RptPeriod::Weekly), noon) == 1794787200ll * 1000000, "weekly start");
    expect(rpt_since(static_cast<uint8_t>(RptPeriod::Monthly), noon) == 1793491200ll * 1000000, "monthly start");
    expect(rpt_since(static_cast<uint8_t>(RptPeriod::Yearly), noon) == 1767225600ll * 1000000, "yearly start");

    RptStats empty{};
    expect(!report_fold(track, noon + 1000000, empty), "report before the first point");
    expect(std::strcmp(rpt_period_name(static_cast<uint8_t>(RptPeriod::Weekly)), "weekly") == 0, "period name");
}

static void check_data_quality() {
    pitlane::DqCleaner cleaner;
    cleaner.reset(pitlane::DqCfg{});
    pitlane::DqQuote ok1{1000000, 100000, 100100, 100050, 10, 20, 100};
    pitlane::DqQuote cleaned{};
    uint32_t reason = 0;
    expect(cleaner.push(ok1, &cleaned, &reason) && reason == 0 && cleaned.bid == 100000, "dq keep first");
    pitlane::DqQuote q = ok1;
    q.ts_us = 1000001;
    q.bid = 100200;
    expect(!cleaner.push(q, &cleaned, &reason) && (reason & pitlane::kDqCrossed), "dq crossed");
    q = ok1;
    expect(!cleaner.push(q, &cleaned, &reason) && (reason & pitlane::kDqDup), "dq duplicate ts");
    q.ts_us = 900000;
    expect(!cleaner.push(q, &cleaned, &reason) && (reason & pitlane::kDqNonMono), "dq non monotonic");
    q.ts_us = 1100000;
    q.last = 0;
    expect(!cleaner.push(q, &cleaned, &reason) && (reason & pitlane::kDqBadPrice), "dq bad price");
    q = ok1;
    q.ts_us = 1100000;
    q.last = 150000;
    q.ask = 150100;
    q.bid = 150000;
    expect(!cleaner.push(q, &cleaned, &reason) && (reason & pitlane::kDqJump), "dq jump");
    q = ok1;
    q.ts_us = 1100000;
    q.bid = 100000;
    q.ask = 130000;
    q.last = 110000;
    expect(!cleaner.push(q, &cleaned, &reason) && (reason & pitlane::kDqWideSpread), "dq wide spread");
    q = ok1;
    q.ts_us = 1100000;
    q.bid_qty = -1;
    expect(!cleaner.push(q, &cleaned, &reason) && (reason & pitlane::kDqBadQty), "dq bad qty");
    pitlane::DqCfg zcfg{};
    zcfg.check_zero_vol = 1;
    cleaner.set_cfg(zcfg);
    q = ok1;
    q.ts_us = 1100000;
    q.volume = 0;
    expect(!cleaner.push(q, &cleaned, &reason) && (reason & pitlane::kDqZeroVol), "dq zero volume");
    pitlane::DqQuote ok2 = ok1;
    ok2.ts_us = 1000000 + 6000000;
    ok2.last = 100200;
    ok2.bid = 100150;
    ok2.ask = 100250;
    ok2.volume = 50;
    expect(cleaner.push(ok2, &cleaned, &reason) && reason == 0, "dq keep after gap");
    const pitlane::DqCleanStats st = cleaner.stats();
    expect(st.total == 10 && st.kept == 2 && st.dropped == 8 && st.gaps == 1, "dq stats counts");
    expect(st.reason[0] == 1 && st.reason[1] == 1 && st.reason[2] == 1 && st.reason[3] == 1 &&
               st.reason[4] == 1 && st.reason[5] == 1 && st.reason[6] == 1 && st.reason[7] == 1,
           "dq reason histogram");
    expect(st.volume == 150 && st.first_ts == ok1.ts_us && st.last_ts == ok2.ts_us, "dq stats range");
    const pitlane::DqCfg zoff{};
    expect(cleaner.cfg().check_zero_vol == 1 && zoff.check_zero_vol == 0, "dq config");

    const int64_t now = 100000000;
    pitlane::DqSourceQuote src[3]{};
    src[0] = {1, now - 1000000, 100000, 100100, 100050, 10, 20};
    src[1] = {2, now, 100100, 100200, 100500, 10, 20};
    src[2] = {3, now, 200000, 200100, 200050, 10, 20};
    pitlane::DqMergeCfg mcfg{};
    pitlane::DqMergeOut mout{};
    expect(pitlane::dq_merge(src, 3, now, mcfg, mout), "dq merge");
    expect(mout.source == 1 && mout.agree == 2 && mout.usable == 3 && !mout.stale && !mout.divergence,
           "dq merge consensus");
    expect(mout.last == 100050 && mout.bid == 100000, "dq merge price");
    mcfg.min_agree = 3;
    expect(pitlane::dq_merge(src, 3, now, mcfg, mout), "dq merge fallback");
    expect(mout.divergence && mout.source == 2 && mout.agree == 1 && mout.last == 100500, "dq merge freshest fallback");
    mcfg.min_agree = 2;
    mcfg.stale_us = 1000;
    pitlane::DqSourceQuote old[2]{};
    old[0] = {1, now - 2000000, 100000, 100100, 100050, 1, 1};
    old[1] = {2, now - 3000000, 100000, 100100, 100050, 1, 1};
    expect(pitlane::dq_merge(old, 2, now, mcfg, mout) && mout.stale && mout.source == 1, "dq merge stale");
    pitlane::DqSourceQuote invalid[1]{};
    invalid[0] = {1, now, 100200, 100100, 100050, 1, 1};
    expect(!pitlane::dq_merge(invalid, 1, now, mcfg, mout), "dq merge invalid");

    pitlane::DqBarBuilder<64> bb;
    bb.clear();
    const int64_t m = 1000;
    const int64_t mu = pitlane::kDqMinuteUs;
    expect(bb.push(m * mu + 1000, 100000, 100) && bb.push(m * mu + 2000, 102000, 100), "dq bar push");
    expect(bb.push((m + 2) * mu + 1000, 104000, 50), "dq bar push gap");
    expect(!bb.push((m - 1) * mu, 100000, 10), "dq bar reject old minute");
    expect(bb.fill_head(m - 1, 99000) == 1, "dq bar head fill");
    expect(bb.fill_tail(m + 4, 105000) == 2, "dq bar tail fill");
    pitlane::DqBarCfg bcfg{};
    bcfg.prev_close = 99000;
    bcfg.up_limit = 105000;
    bcfg.down_limit = 90000;
    bcfg.limit_eps = 100;
    bb.finalize(bcfg);
    expect(bb.size() == 6, "dq bar size after fills");
    expect(bb.at(0).minute == m - 1 && bb.at(0).filled == pitlane::kDqFillHead && bb.at(0).close == 99000,
           "dq bar head content");
    expect(bb.at(1).vwap == 101000 && bb.at(1).volume == 200, "dq bar first minute vwap");
    expect(bb.at(2).minute == m + 1 && bb.at(2).filled == pitlane::kDqFillInterior && bb.at(2).close == 102000,
           "dq bar interior fill");
    expect(bb.at(3).minute == m + 2 && bb.at(3).vwap == 104000, "dq bar third minute");
    expect(bb.at(5).filled == pitlane::kDqFillTail && bb.at(5).close == 105000, "dq bar tail fill");
    expect(bb.at(5).buy_ok == 0 && bb.at(5).sell_ok == 1, "dq bar limit flags");
    expect(bb.at(3).roll_volume[0] == 250 && bb.at(3).roll_vwap[0] == 101600, "dq bar rolling 5");
    expect(bb.at(5).roll_volume[2] == 250 && bb.at(5).roll_vwap[3] == 101600, "dq bar rolling 30/60");
    pitlane::DqBarBuilder<64> sb;
    sb.clear();
    expect(sb.fill_suspended(10, 12, 99000) == 3, "dq bar suspended fill");
    sb.finalize(bcfg);
    expect(sb.size() == 3 && sb.at(0).suspended == 1 && sb.at(0).buy_ok == 0 && sb.at(0).sell_ok == 0 &&
               sb.at(0).close == 99000,
           "dq bar suspended flags");

    char path[96]{};
    std::snprintf(path, sizeof path, "/tmp/pitlane_ops_%ld_quotes.csv", static_cast<long>(::getpid()));
    std::FILE* f = std::fopen(path, "w");
    expect(f != nullptr, "dq csv create");
    if (f) {
        std::fputs("ts_us,bid,ask,last,bid_qty,ask_qty,volume\n"
                   "1000000,100000,100100,100050,10,20,5\n"
                   "2000000,100100,100200,100150,11,21,6\n",
                   f);
        std::fclose(f);
    }
    pitlane::DqQuote rows[8]{};
    expect(pitlane::dq_load_quotes_csv(path, rows, 8) == 2, "dq csv load count");
    expect(rows[0].ts_us == 1000000 && rows[0].bid == 100000 && rows[1].volume == 6, "dq csv load fields");
    char tpath[96]{};
    std::snprintf(tpath, sizeof tpath, "/tmp/pitlane_ops_%ld_ticks.csv", static_cast<long>(::getpid()));
    f = std::fopen(tpath, "w");
    if (f) {
        std::fputs("ts,px,qty\n60000000000,100000,100\n60000001000,102000,200\n", f);
        std::fclose(f);
    }
    expect(pitlane::dq_load_ticks_csv(tpath, rows, 8) == 2 && rows[1].last == 102000 && rows[1].volume == 200,
           "dq ticks csv load");
    expect(pitlane::dq_file_rows(path) == 3, "dq file rows");

    char cpath[96]{};
    std::snprintf(cpath, sizeof cpath, "/tmp/pitlane_ops_%ld_checks.conf", static_cast<long>(::getpid()));
    f = std::fopen(cpath, "w");
    if (f) {
        std::fprintf(f,
                     "check = 1 quotes %s max_age_sec=60 same_day=1 min_rows=10 trading_day=1 enabled=1\n"
                     "check = 2 tiny /tmp/pitlane_no_such_file min_rows=1\n",
                     path);
        std::fclose(f);
    }
    pitlane::DqCheckTable table;
    expect(table.load(cpath) && table.count() == 2, "dq check table load");
    expect(table.at(0).id == 1 && table.at(0).max_age_us == 60000000 && table.at(0).min_rows == 10 &&
               table.at(0).same_day == 1 && table.at(0).trading_day == 1,
           "dq check table fields");
    pitlane::DqCheckOut cout{};
    const int64_t file_now = pitlane::dq_now_us();
    cout = pitlane::dq_check_path(table.at(0), file_now, 1, 1);
    expect(cout.ok == 0 && (cout.reasons & pitlane::kDqCheckRows), "dq check min rows fails");
    expect(pitlane::dq_file_rows(path) == 3 && cout.rows == 3, "dq check row count");
    cout = pitlane::dq_check_path(table.at(0), file_now, 0, 0);
    expect((cout.reasons & pitlane::kDqCheckNonTrading) && !(cout.reasons & pitlane::kDqCheckRows),
           "dq check trading day");
    cout = pitlane::dq_check_path(table.at(1), file_now, 1, 1);
    expect(!cout.ok && (cout.reasons & pitlane::kDqCheckMissing), "dq check missing");
    std::remove(path);
    std::remove(tpath);
    std::remove(cpath);

    pitlane::DqDayBar srcb[2]{};
    pitlane::DqDayBar refb[2]{};
    srcb[0] = {1, 100000, 101000, 99000, 100500, 1000, 100500000, 0};
    refb[0] = srcb[0];
    srcb[1] = {2, 200000, 201000, 199000, 200000, 800, 160000000, 0};
    refb[1] = srcb[1];
    srcb[1].close = 210000;
    expect(pitlane::dq_bar_err_ppm(srcb[0], refb[0]) == 0, "dq bar equal score");
    expect(pitlane::dq_bar_err_ppm(srcb[1], refb[1]) > 10000, "dq bar drift score");
    pitlane::DqScoreRow sc[4]{};
    expect(pitlane::dq_score_bars(srcb, 2, refb, 2, 1, sc, 4) == 2, "dq score count");
    expect(sc[0].err_ppm == 0 && sc[1].err_ppm > 10000, "dq score rows");
    pitlane::DqScoreRow sc2[4]{};
    pitlane::DqDayBar src2[1]{{1, 100000, 101000, 99000, 100500, 1000, 100500000, 0}};
    pitlane::dq_score_bars(srcb, 2, refb, 2, 1, sc, 4);
    pitlane::dq_score_bars(src2, 1, refb, 2, 2, sc2, 4);
    sc[2] = sc2[0];
    pitlane::DqPickRow picks[4]{};
    expect(pitlane::dq_pick_sources(sc, 3, picks, 4) == 2, "dq pick count");
    expect(picks[0].name == 1 && picks[0].source == 1, "dq pick first source");

    pitlane::DqQuote qrows[3]{};
    std::tm tm{};
    tm.tm_year = 126;
    tm.tm_mon = 0;
    tm.tm_mday = 5;
    tm.tm_hour = 10;
    tm.tm_min = 0;
    tm.tm_isdst = -1;
    qrows[0].ts_us = static_cast<int64_t>(std::mktime(&tm)) * 1000000;
    tm.tm_hour = 21;
    qrows[1].ts_us = static_cast<int64_t>(std::mktime(&tm)) * 1000000;
    tm.tm_hour = 12;
    qrows[2].ts_us = static_cast<int64_t>(std::mktime(&tm)) * 1000000;
    expect(pitlane::dq_in_session(qrows[0].ts_us, "astock"), "dq session morning");
    expect(!pitlane::dq_in_session(qrows[2].ts_us, "astock"), "dq session lunch drop");
    expect(pitlane::dq_in_session(qrows[1].ts_us, "future-night-2300"), "dq session night keep");
    expect(!pitlane::dq_in_session(qrows[1].ts_us, "astock"), "dq session night drop");
    expect(pitlane::dq_filter_session(qrows, 3, "astock") == 1, "dq session filter");

    const int64_t minutes[3] = {100, 101, 103};
    pitlane::DqCompleteOut co{};
    expect(pitlane::dq_complete_minutes(minutes, 3, 100, 103, co) && co.expect == 4 && co.missing == 1 &&
               co.miss_min[0] == 102,
           "dq completeness gap");
}

// Exhaustive model check over every second of a trading day for every session
// profile: spans must be disjoint, order/cancel flags must match the phase,
// lookup and next-open agree with the table, and the gate must accept exactly
// the seconds the venue accepts a priced limit (or the configured mode).
static void check_session_model_exhaustive() {
    struct Case {
        const char* klass;
        const char* code;
        pitlane::SessionProfile expect;
    };
    const Case cases[] = {
        {"astock", "600519", pitlane::SessionProfile::AStock},
        {"astock", "688981", pitlane::SessionProfile::AStockAfterHours},
        {"etf", "510300", pitlane::SessionProfile::AStock},
        {"option", "10007231.SH", pitlane::SessionProfile::CnOption},
        {"hkstock", "00700", pitlane::SessionProfile::HkStock},
        {"future", "ec2612", pitlane::SessionProfile::FutureDay},
        {"future", "au2612", pitlane::SessionProfile::FutureNight},
        {"future", "IF2612", pitlane::SessionProfile::IndexFuture},
        {"future", "T2612", pitlane::SessionProfile::BondFuture},
        {"usstock", "AAPL", pitlane::SessionProfile::UsStock},
    };
    pitlane::OpsPolicy pol{};
    const int32_t day = 20261208;
    for (const Case& c : cases) {
        const pitlane::SessionProfileSpec spec = pitlane::session_profile_for(c.klass, c.code);
        expect(spec.kind == c.expect, "exhaustive profile selection");
        pitlane::SessionDay prev{};
        pitlane::SessionDay today{};
        (void)pitlane::session_day_build(20261207, spec, nullptr, prev);
        (void)pitlane::session_day_build(day, spec, nullptr, today);
        const bool us_like = spec.kind == pitlane::SessionProfile::UsStock;
        expect(us_like || today.n > 0, "exhaustive ladder spans");
        if (!us_like) {
            // A wrapping span owns only its late part in this day's frame; its
            // early-morning tail belongs to the next day through `prev`.
            int8_t cover[86400];
            std::memset(cover, -1, sizeof cover);
            for (int i = 0; i < today.n; ++i) {
                const pitlane::PhaseSpan& s = today.span[i];
                expect(s.begin_sec >= 0 && s.begin_sec < 86400 && s.end_sec >= 0 && s.end_sec < 86400 &&
                           s.begin_sec != s.end_sec,
                       "exhaustive span bounds");
                expect((s.kind == pitlane::PhaseKind::Continuous || s.kind == pitlane::PhaseKind::Auction ||
                        s.kind == pitlane::PhaseKind::AuctionNoCancel || s.kind == pitlane::PhaseKind::CloseAuction ||
                        s.kind == pitlane::PhaseKind::AfterHours)
                           ? (s.order == 1)
                           : (s.order == 0),
                       "exhaustive order flag");
                const int b = s.begin_sec;
                const int e = s.end_sec;
                for (int k = 0; k < 86400; ++k) {
                    const bool in = b < e ? (k >= b && k < e) : (k >= b);
                    if (!in) continue;
                    expect(cover[k] == -1, "exhaustive spans disjoint");
                    if (cover[k] == -1) cover[k] = static_cast<int8_t>(i + 1);
                }
            }
            char id[24]{};
            (void)pitlane::session_profile_id(spec, id, sizeof id);
            pitlane::SessionBook book;
            expect(book.put(id, spec, prev, today) == 0, "exhaustive book put");
            for (int sec = 0; sec < 86400; ++sec) {
                // Effective span: today's own span, else the early tail of a
                // wrapping night span that began on the previous day.
                const pitlane::PhaseSpan* eff = nullptr;
                const int ci = cover[sec];
                if (ci >= 0) {
                    eff = &today.span[ci - 1];
                    expect(pitlane::session_phase_at(today, sec) == eff, "exhaustive span lookup");
                } else {
                    expect(pitlane::session_phase_at(today, sec) == nullptr, "exhaustive no own span");
                    for (int i = 0; i < prev.n; ++i) {
                        const pitlane::PhaseSpan& ps = prev.span[i];
                        if (ps.begin_sec >= ps.end_sec && sec < ps.end_sec) {
                            eff = &ps;
                            break;
                        }
                    }
                }
                expect(pitlane::session_phase_lookup(prev, today, sec) == eff, "exhaustive lookup");
                if (eff) {
                    expect(eff->kind == pitlane::PhaseKind::Continuous
                               ? (eff->order == 1 && eff->cancel == 1)
                               : (eff->kind == pitlane::PhaseKind::Auction
                                      ? (eff->order == 1 && eff->cancel == 1)
                                      : (eff->kind == pitlane::PhaseKind::AuctionNoCancel
                                             ? (eff->order == 1 && eff->cancel == 0)
                                             : (eff->kind == pitlane::PhaseKind::CloseAuction
                                                    ? (eff->order == 1 && eff->cancel == 0)
                                                    : (eff->kind == pitlane::PhaseKind::AfterHours
                                                           ? (eff->order == 1 && eff->cancel == 1)
                                                           : (eff->order == 0 && eff->cancel == 0))))),
                           "exhaustive flags match kind");
                }
                for (uint8_t mode = 0; mode < 4; ++mode) {
                    const pitlane::SessionVerdict v = pitlane::session_check_entry(book, id, sec, mode, pol);
                    const bool allow =
                        eff && eff->order != 0 && !(pitlane::phase_limit_only(eff->kind) && mode != 0);
                    expect(v.ok() == allow, "exhaustive gate verdict");
                    expect(v.kind == (eff ? eff->kind : pitlane::PhaseKind::Closed) &&
                               v.cancel == (eff ? eff->cancel : 0),
                           "exhaustive gate kind");
                }
                if (sec % 613 == 0) {
                    int expect_next = -1;
                    for (int i = 0; i < today.n; ++i) {
                        const int b = today.span[i].begin_sec;
                        if (b > sec && (expect_next < 0 || b < expect_next)) expect_next = b;
                    }
                    expect(pitlane::session_next_begin(today, sec) == expect_next, "exhaustive next begin");
                }
                if (eff) {
                    const int left = pitlane::session_span_remaining(*eff, sec);
                    // A wrap lookup lands either in today's late part or in
                    // yesterday's early tail; both are inside the span.
                    expect(eff == nullptr || left >= 0, "exhaustive remaining");
                }
            }
        } else {
            // An unmodelled profile never gates.
            char id[24]{};
            (void)pitlane::session_profile_id(spec, id, sizeof id);
            pitlane::SessionBook book;
            expect(book.put(id, spec, prev, today) == 0, "exhaustive us book");
            for (int sec = 0; sec < 86400; sec += 97) {
                const pitlane::SessionVerdict v = pitlane::session_check_entry(book, id, sec, 0, pol);
                expect(v.ok() && !v.modelled, "exhaustive us never gated");
            }
        }
    }

    // Friday night's wrap is accepted through Saturday's early hours while all
    // of Saturday after the close and all of Sunday stay shut.
    pitlane::SessionProfileSpec n = pitlane::session_profile_for("future", "au2612");
    n.tz_offset_min = pitlane::kTzServerLocal;  // weekend checks use server-local seconds
    pitlane::SessionDay fri{}, sat{}, sun{};
    (void)pitlane::session_day_build(20261211, n, nullptr, fri);
    (void)pitlane::session_day_build(20261212, n, nullptr, sat);
    (void)pitlane::session_day_build(20261213, n, nullptr, sun);
    pitlane::SessionBook wk;
    expect(wk.put("future-night-0230", n, fri, sat) == 0, "exhaustive weekend book");
    for (int sec = 0; sec < 2 * 3600 + 30 * 60; sec += 17) {
        const pitlane::SessionVerdict v = pitlane::session_check_entry(wk, "future-night-0230", sec, 0, pol);
        expect(v.ok() && v.kind == pitlane::PhaseKind::Continuous, "exhaustive saturday tail");
    }
    for (int sec = 2 * 3600 + 30 * 60; sec < 86400; sec += 61) {
        const pitlane::SessionVerdict v = pitlane::session_check_entry(wk, "future-night-0230", sec, 0, pol);
        expect(!v.ok(), "exhaustive saturday closed later");
    }
    pitlane::SessionBook sunbook;
    expect(sunbook.put("future-night-0230", n, sat, sun) == 0, "exhaustive sunday book");
    for (int sec = 0; sec < 86400; sec += 997) {
        const pitlane::SessionVerdict v = pitlane::session_check_entry(sunbook, "future-night-0230", sec, 0, pol);
        expect(!v.ok(), "exhaustive sunday closed");
    }
}

int main() {
    check_status();
    check_channel();
    check_control();
    check_risk_guard();
    check_strategy_breaker();
    check_http();
    check_host();
    check_sha();
    check_auth();
    check_gateway();
    check_series();
    check_accounts();
    check_instruments();
    check_session_gate();
    check_session_model_exhaustive();
    check_instrument_capacity();
    check_gateway_env();
    check_alarms();
    check_rms_short();
    check_rms_lot_and_settle();
    check_risk_exempt();
    check_gateway_restart();
    check_monitor_board();
    check_audit_detail();
    check_app_list();
    check_app_health();
    check_role_beat();
    check_alarm_confirm();
    check_risk_history();
    check_cpu_split();
    check_clearing();
    check_parity();
    check_session_mode();
    check_strategy_registry();
    check_group_risk();
    check_seats();
    check_logsearch();
    check_canary();
    check_replayctl();
    check_nav_report();
    check_data_quality();
    if (g_fails == 0)
        std::printf("ops: all checks passed\n");
    return g_fails == 0 ? 0 : 1;
}
