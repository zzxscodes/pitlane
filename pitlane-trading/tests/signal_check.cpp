// Signal path: one producer publishes integer factor bars on the desk
// broadcast lane, and a strategy seat consumes them into an order. The role
// loop is exercised separately over the shared quote ring.

#include "../roles/roles_signal.hpp"
#include "../same_strat.hpp"
#include "../signal_producer.hpp"

#include "pitlane/desk/ids.hpp"
#include "pitlane/desk/region.hpp"
#include "pitlane/order/manual.hpp"
#include "pitlane/pitlane.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>
#include <string>
#include <thread>
#include <unistd.h>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++failures;
    }
}

int64_t wall_us() {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
}

struct TempDir {
    char path[256]{};
    TempDir() {
        std::snprintf(path, sizeof path, "/tmp/pitlane_signal_XXXXXX");
        if (!mkdtemp(path)) path[0] = 0;
    }
};

pitlane::Desk* open_desk(const char* path, pitlane::MapInfo* map) {
    if (pitlane::map_create(path, pitlane::desk_bytes(), map) != 0) return nullptr;
    return pitlane::desk_view(map, 1);
}

// Feeds a rising quote into the producer and publishes the bar the same way the
// signal role does.
bool pump(int i, pitlane::Desk& desk, trading_same::SignalProducer& producer, int64_t& now) {    now = 1000000 + static_cast<int64_t>(i) * 100000;
    const int64_t mid = 100000 + static_cast<int64_t>(i) * 100;
    pitlane::Quote q{};
    q.name = 1;
    q.bid_px = mid - 10;
    q.ask_px = mid + 10;
    q.last_px = mid;
    q.bid_qty = 10;
    q.ask_qty = 10;
    q.exch_us = now;
    q.local_us = now;
    pitlane::QuoteLite lite{};
    lite.name = q.name;
    lite.bid_px = q.bid_px;
    lite.ask_px = q.ask_px;
    lite.last_px = q.last_px;
    desk.quote_lites.publish(lite);
    pitlane::SigNote note{};
    if (!producer.on_quote(q, note)) return false;
    const int32_t corp = desk.signal_book.corp(note.name);
    note.corp_ppm = corp;
    for (int k = 0; k < note.n_read && k < pitlane::kSigReadings; ++k) note.read[k].corp_ppm = corp;
    desk.signal_book.file(note);
    desk.signals.publish(note);
    return true;
}

// Signal-style parent used by the console: it reads the desk shelf and posts
// or takes according to the same integer policy.
struct SigExecFake {
    int sent{0};
    int64_t px{0};
    uint8_t style{0};
    int64_t net{0};
};

int sig_send(void* user, const pitlane::Intent& in) {
    auto* f = static_cast<SigExecFake*>(user);
    ++f->sent;
    f->px = in.px;
    f->style = in.style;
    f->net += in.side == static_cast<uint8_t>(pitlane::Side::Buy) ? in.qty : -in.qty;
    return 0;
}

int64_t sig_net(void* user, uint32_t, uint32_t) {
    return static_cast<SigExecFake*>(user)->net;
}

void sig_top(void*, uint32_t, pitlane::ManualQuote& q) {
    q.bid = 99;
    q.ask = 101;
}

bool shelf_signal(void* user, uint32_t name, pitlane::ManualSignal& out) {
    auto* desk = static_cast<pitlane::Desk*>(user);
    pitlane::HistCell cell{};
    if (!desk->signal_book.latest_factor(name, "sig", cell) || cell.stamp_us <= 0) return false;
    out.factor_ppm = static_cast<int32_t>(cell.value);
    out.tick = 1;
    out.on = 1;
    return true;
}

}  // namespace

int main() {
    TempDir dir;
    check(dir.path[0] != 0, "temp dir");
    std::string desk_path = std::string(dir.path) + "/desk.bin";

    pitlane::MapInfo map{};
    pitlane::Desk* desk = open_desk(desk_path.c_str(), &map);
    check(desk != nullptr, "desk");

    // --- producer + strategy seat -------------------------------------------
    trading_same::SignalProducer producer;
    trading_same::SignalSpecIn spec{};
    spec.name = 1;
    spec.kind = static_cast<uint8_t>(pitlane::FactorKind::Momentum);
    spec.window = 4;
    spec.gap_us = 0;
    check(producer.add(spec), "producer add");
    check(producer.size() == 1 && producer.name_at(0) == 1, "producer slot");
    auto* small = new (std::nothrow) trading_same::SignalProducer();
    check(small != nullptr && small->set_slots(1), "producer soft slots");
    check(small->add(spec), "producer first slot");
    trading_same::SignalSpecIn second = spec;
    second.name = 2;
    check(!small->add(second), "producer slot cap");
    delete small;

    pitlane::IdMint mint(2, 1);
    mint.seed_serial(1);
    using Eng = pitlane::SameEngine<2, 256, 64, 32>;
    static Eng eng;
    trading_same::SignalStrategy strat;
    strat.mint = &mint;
    strat.name = 1;
    strat.acct = 1;
    strat.qty = 1;
    strat.threshold_ppm = 100;
    strat.cooldown_us = 0;
    eng.set_seat(0);
    eng.bind(strat);
    eng.bind_desk(desk);
    check(eng.set_up(), "engine setup");

    auto qreader = desk->quote_lites.reader();
    auto mreader = desk->mbo.reader();
    auto sreader = desk->signals.reader();
    auto rreader = desk->strat_reports.reader();

    int64_t now = 0;
    int bars = 0;
    for (int i = 0; i < 48; ++i) {
        if (pump(i, *desk, producer, now)) ++bars;
        (void)trading_same::poll_seat(*desk, eng, qreader, mreader, sreader, rreader, now);
    }
    check(bars > 0, "producer emitted bars");
    check(strat.orders >= 1, "signal strategy ordered");
    pitlane::HistCell cell{};
    check(desk->signal_book.latest_factor(1, "sig", cell) && cell.value != 0, "signal shelf");

    uint64_t seat_cur = 0;
    pitlane::Intent got{};
    uint64_t got_tag = 0;
    (void)pitlane::ring_take(desk->seat_intents[0], seat_cur, pitlane::kSeatIntentReader, false,
                             [&](const pitlane::Intent& in) {
                                 got = in;
                                 got_tag = in.tag;
                             });
    check(got_tag != 0 && got.name == 1 && got.qty == 1, "seat intent published");

    pitlane::Report fill{};
    fill.tag = got_tag;
    fill.name = 1;
    fill.px = got.px;
    fill.qty = 1;
    fill.left = 0;
    fill.stamp_us = now + 1000;
    fill.phase = static_cast<uint8_t>(pitlane::Phase::Filled);
    fill.side = got.side;
    desk->strat_reports.publish(fill);
    (void)trading_same::poll_seat(*desk, eng, qreader, mreader, sreader, rreader, now + 1000);
    check(strat.fills == 1 && strat.working == 0, "signal strategy filled");

    // --- role loop over the shared quote ring -------------------------------
    pitlane::Account acct{};
    acct.instruments.emplace_back("au2612");
    acct.work_dir = dir.path;
    acct.log_path = std::string(dir.path) + "/wire.log";
    pitlane::StratCfg cfg{};
    cfg.signal_gap_us = 0;
    std::atomic<bool> stop{false};
    auto role_reader = desk->signals.reader();
    // The role attaches a WireLog, so the temp directory already exists.
    std::thread role([&] { (void)trading_mp::run_signal_role(acct, cfg, desk, nullptr, nullptr, 8, &stop); });
    int64_t role_now = now + 100000;
    int role_bars = 0;
    const int64_t deadline = wall_us() + 3000000;
    for (int i = 0; i < 64 && wall_us() < deadline; ++i) {
        const int64_t mid = 200000 + static_cast<int64_t>(i) * 100;
        role_now += 100000;
        pitlane::Quote q{};
        q.name = 1;
        q.bid_px = mid - 10;
        q.ask_px = mid + 10;
        q.last_px = mid;
        q.bid_qty = 10;
        q.ask_qty = 10;
        q.exch_us = role_now;
        q.local_us = role_now;
        (void)desk->quotes.publish(q, 1ull << pitlane::kSignalReader);
        pitlane::SigNote note{};
        if (desk->signals.read(role_reader, note)) {
            if (note.name == 1) ++role_bars;
        }
        timespec ts{0, 1000000};
        nanosleep(&ts, nullptr);
    }
    stop.store(true, std::memory_order_release);
    role.join();
    check(role_bars > 0, "signal role published bars");
    check(desk->signal_book.latest_factor(1, "sig", cell), "signal role filed shelf");

    // --- signal-style parent ------------------------------------------------
    pitlane::SigNote strong{};
    strong.name = 1;
    strong.stamp_us = now + 3000000;
    check(pitlane::sig_add_reading(strong, "sig", 10000, 1000000, 4), "strong signal");
    desk->signal_book.file(strong);
    SigExecFake exec{};
    pitlane::IdMint exec_mint(3, 1);
    exec_mint.seed_serial(7);
    pitlane::ManualBook book;
    book.open(&exec_mint, sig_send, &exec, sig_top, nullptr, sig_net, &exec);
    book.set_signal(shelf_signal, desk);
    const int64_t base = now + 1000000;
    check(book.algo_open(900, 1, static_cast<uint8_t>(pitlane::Side::Buy), 10, 10000000, 1000000, base, 0, 0, 2) ==
              pitlane::kOpsOk,
          "signal algo open");
    (void)book.on_beat(base + 1000000, 0, 0);
    check(exec.sent >= 1 && exec.px == 101 && exec.style == static_cast<uint8_t>(pitlane::Style::Immediate),
          "signal algo crosses");
    exec.net = 10;
    (void)book.on_beat(base + 2000000, 0, 0);
    check(book.algos_active() == 0, "signal algo done");

    // --- account conf keys --------------------------------------------------
    const std::string conf_path = std::string(dir.path) + "/acct.conf";
    if (std::FILE* f = std::fopen(conf_path.c_str(), "w")) {
        std::fprintf(f, "instruments = au2612\n");
        std::fprintf(f, "strategy_signal = 1\n");
        std::fprintf(f, "signal_role = 1\n");
        std::fprintf(f, "signal_gap_us = 2500\n");
        std::fclose(f);
    }
    pitlane::Account parsed{};
    pitlane::StratCfg pcfg{};
    std::string err;
    check(pitlane::load_account_conf(conf_path.c_str(), parsed, pcfg, err), "signal conf loads");
    check(pcfg.strategy_signal == 1 && pcfg.signal_role == 1 && pcfg.signal_gap_us == 2500, "signal conf keys");
    if (std::FILE* f = std::fopen(conf_path.c_str(), "w")) {
        std::fprintf(f, "signal_gap_us = -1\n");
        std::fclose(f);
    }
    pitlane::Account bad{};
    pitlane::StratCfg badcfg{};
    check(!pitlane::load_account_conf(conf_path.c_str(), bad, badcfg, err), "negative signal gap rejected");

    pitlane::map_release(&map);
    ::unlink(desk_path.c_str());
    ::rmdir(dir.path);
    if (failures) {
        std::fprintf(stderr, "%d checks failed\n", failures);
        return 1;
    }
    std::printf("signal checks PASS\n");
    return 0;
}
