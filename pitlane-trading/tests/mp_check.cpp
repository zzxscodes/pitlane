// Multi-process wiring checks: the desk is reused rather than unlinked, the
// shared block keeps its cursors across attaches, and two processes exchange
// ring messages without loss.
#include "../mp_share.hpp"
#include "../same_strat.hpp"

#include "pitlane/desk/runtime.hpp"
#include "pitlane/pitlane.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <sys/wait.h>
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

// Three processes on one desk: market data -> strategy book -> paper trading
// gateway -> fill report back to the strategy.
bool mbo_flow(const char* desk_path) {
    pitlane::MapInfo pmap{};
    pitlane::Desk* parent_desk = trading_mp::desk_open(desk_path, false, &pmap);
    if (!parent_desk) return false;

    const std::string tape_path = std::string(desk_path) + ".mbo";
    pitlane::MboTapeWriter tape;
    if (!tape.open(tape_path.c_str())) {
        pitlane::map_release(&pmap);
        return false;
    }

    struct Hot : pitlane::StratEngine {
        pitlane::OrderBook<> book;
        pitlane::SeqWatch watch;
        pitlane::MboTapeWriter* tape{nullptr};
        int notes{0};
        int fills{0};
        bool sent{false};
        bool sent_ok{false};
        void on_mbo(const pitlane::MboNote& n) override {
            if (tape) {
                const int64_t now = wall_us();
                (void)tape->append(n, now, now);
            }
            ++notes;
            if (!pitlane::mbo_apply(book, watch, n)) return;
            int64_t bp = 0;
            int64_t bq = 0;
            int64_t ap = 0;
            int64_t aq = 0;
            if (sent || !book.best(1, bp, bq) || !book.best(2, ap, aq) || bq <= 0) return;
            pitlane::Intent in{};
            in.tag = 100;
            in.name = 7;
            in.acct = 1;
            in.px = bp;
            in.qty = 1;
            in.stamp_us = 1000;
            in.side = static_cast<uint8_t>(pitlane::Side::Buy);
            in.act = static_cast<uint8_t>(pitlane::Act::Enter);
            sent = true;
            sent_ok = insert_order(in);
        }
        void on_report(const pitlane::Report& r) override {
            if (r.phase == static_cast<uint8_t>(pitlane::Phase::Filled) && r.tag == 100) ++fills;
        }
    } hot;
    hot.tape = &tape;
    hot.bind_desk(parent_desk);
    hot.intent_mask = 1ull << pitlane::kGateReader;
    if (!hot.set_up()) return false;

    const pid_t md_pid = ::fork();
    if (md_pid == 0) {
        pitlane::MapInfo kmap{};
        pitlane::Desk* d = trading_mp::desk_open(desk_path, false, &kmap);
        if (!d) _exit(2);
        struct Md : pitlane::MdEngine {
            bool subscribe(const char* const*, int) override { return true; }
            bool push(const pitlane::MboNote& n) { return write_mbo(n); }
        } md;
        md.bind_desk(d);
        if (!md.set_up()) _exit(3);
        auto note = [](uint64_t id, uint64_t seq, int64_t px, int64_t qty, uint8_t side) {
            pitlane::MboNote n{};
            n.id = id;
            n.seq = seq;
            n.px = px;
            n.qty = qty;
            n.side = side;
            n.act = static_cast<uint8_t>(pitlane::BookAct::Add);
            n.name = 7;
            return n;
        };
        if (!md.push(note(1, 1, 100, 10, 1))) _exit(4);
        if (!md.push(note(2, 2, 101, 10, 2))) _exit(5);
        if (!md.push(note(3, 3, 99, 5, 1))) _exit(6);
        pitlane::map_release(&kmap);
        _exit(0);
    }

    const pid_t td_pid = ::fork();
    if (td_pid == 0) {
        pitlane::MapInfo kmap{};
        pitlane::Desk* d = trading_mp::desk_open(desk_path, false, &kmap);
        if (!d) _exit(2);
        struct Cli : pitlane::TdClient {
            int inserts{0};
            pitlane::Intent last{};
            int insert(const pitlane::Intent& in) override {
                ++inserts;
                last = in;
                return 0;
            }
            int cancel(uint64_t, uint32_t) override { return 0; }
            bool ready() const noexcept override { return true; }
        } cli;
        struct Gate : pitlane::TdEngine {} gate;
        gate.client = &cli;
        gate.intent_reader = pitlane::kGateReader;
        gate.report_mask = 1ull << pitlane::kStratReader;
        gate.bind_desk(d);
        if (!gate.set_up()) _exit(3);
        const int64_t deadline = wall_us() + 5000000;
        while (wall_us() < deadline && cli.inserts == 0) {
            gate.loop_task();
            usleep(500);
        }
        if (cli.inserts == 0) _exit(4);
        pitlane::Report fill{};
        fill.tag = cli.last.tag;
        fill.name = cli.last.name;
        fill.px = cli.last.px;
        fill.qty = cli.last.qty;
        fill.left = 0;
        fill.stamp_us = 2000;
        fill.phase = static_cast<uint8_t>(pitlane::Phase::Filled);
        fill.side = cli.last.side;
        if (!gate.write_report(fill)) _exit(5);
        pitlane::map_release(&kmap);
        _exit(0);
    }

    if (md_pid <= 0 || td_pid <= 0) {
        pitlane::map_release(&pmap);
        return false;
    }

    const int64_t deadline = wall_us() + 5000000;
    while (wall_us() < deadline && (hot.fills == 0 || hot.notes < 3)) {
        hot.loop_task();
        usleep(500);
    }

    int md_status = 0;
    int td_status = 0;
    (void)::waitpid(md_pid, &md_status, 0);
    (void)::waitpid(td_pid, &td_status, 0);

    // The console bridge recorded the same notes it applied. Replaying that
    // file through the strategy host must rebuild the desk-side book.
    const bool recorded = hot.notes == 3 && tape.commit();
    tape.close();
    bool tape_ok = recorded;
    if (recorded) {
        pitlane::MboTapeReader reader;
        pitlane::SameCfg cfg;
        static pitlane::SameSession<2, 256, 64, 32, 128> sim(cfg);
        pitlane::SameStrategy sink;
        sim.bind(sink);
        tape_ok = reader.open(tape_path.c_str()) && reader.replay(0, sim);
        const auto* rb = sim.book(7);
        tape_ok = tape_ok && rb && rb->invariant() && rb->qty_at(1, 100) == 10 && rb->qty_at(1, 99) == 5 &&
                  rb->qty_at(2, 101) == 10;
    }
    ::unlink(tape_path.c_str());

    const bool ok = hot.sent && hot.sent_ok && hot.fills == 1 && tape_ok && WIFEXITED(md_status) &&
                    WEXITSTATUS(md_status) == 0 && WIFEXITED(td_status) &&
                    WEXITSTATUS(td_status) == 0;
    pitlane::map_release(&pmap);
    return ok;
}

}  // namespace

int main() {
    char dir[] = "/tmp/pitlane_mp_check_XXXXXX";
    if (!::mkdtemp(dir)) {
        std::fprintf(stderr, "mkdtemp failed\n");
        return 1;
    }
    char desk_path[512];
    char share_path[512];
    char flow_path[512];
    std::snprintf(desk_path, sizeof desk_path, "%s/desk.bin", dir);
    std::snprintf(share_path, sizeof share_path, "%s/mp_share.bin", dir);
    std::snprintf(flow_path, sizeof flow_path, "%s/mbo_flow.bin", dir);

    // First open formats the desk. Publish one quote and one intent so the
    // second open can prove the file was reused, not replaced.
    pitlane::MapInfo map{};
    pitlane::Desk* desk = trading_mp::desk_open(desk_path, false, &map);
    check(desk != nullptr, "first desk_open");
    if (!desk) return 1;
    pitlane::Quote q{};
    q.name = 1;
    q.bid_px = 1000;
    q.ask_px = 1001;
    q.local_us = wall_us();
    check(desk->quotes.publish(q, 1ull << pitlane::kStratReader), "publish quote");
    pitlane::Intent in{};
    in.tag = 7;
    in.name = 1;
    in.qty = 1;
    in.act = static_cast<uint8_t>(pitlane::Act::Enter);
    check(desk->intents.publish(in, 1ull << pitlane::kGateReader), "publish intent");
    const uint64_t quote_tail = desk->quotes.tail();
    const uint64_t intent_tail = desk->intents.tail();
    pitlane::map_release(&map);

    pitlane::MapInfo map2{};
    pitlane::Desk* desk2 = trading_mp::desk_open(desk_path, false, &map2);
    check(desk2 != nullptr, "second desk_open");
    if (desk2) {
        check(desk2->quotes.tail() == quote_tail, "desk reused: quote tail survives");
        check(desk2->intents.tail() == intent_tail, "desk reused: intent tail survives");
        pitlane::map_release(&map2);
    }

    // Shared block keeps the gateway cursor and the tag epoch across attaches.
    pitlane::MapInfo smap{};
    trading_mp::MpShare* share = trading_mp::mp_share_open(share_path, true, &smap);
    check(share != nullptr, "share create");
    if (share) {
        share->cur_td_order.store(42, std::memory_order_release);
        share->tag_epoch.store(7, std::memory_order_release);
        pitlane::StratRow sr{};
        std::snprintf(sr.id, sizeof sr.id, "seat3");
        sr.state = pitlane::kStratRunning;
        sr.kind = 2;
        sr.window = 4;
        sr.origin = 1;
        sr.seat = 3;
        sr.orders = 5;
        sr.fills = 4;
        sr.fill_qty = 4;
        sr.realized = 12;
        sr.unrealized = -3;
        trading_mp::mp_strat_publish(share, 3, sr, 12345);
        pitlane::StratRow got{};
        int64_t stamp = 0;
        check(trading_mp::mp_strat_load(share->seat_perf[3], got, stamp) &&
                  std::strcmp(got.id, "seat3") == 0 && got.origin == 1 && got.seat == 3 &&
                  got.fills == 4 && got.realized == 12 && got.unrealized == -3 && stamp == 12345,
              "seat strategy performance row survives share attach");
        pitlane::map_release(&smap);
    }
    {
        trading_same::FillBook fb;
        fb.on_fill(2, 100, static_cast<uint8_t>(pitlane::Side::Buy));
        fb.on_fill(1, 110, static_cast<uint8_t>(pitlane::Side::Sell));
        fb.on_mark(120);
        check(fb.net_pos == 1 && fb.avg_cost == 100 && fb.realized == 10 && fb.fill_qty == 3,
              "fill book average cost and realized");
        check(fb.unrealized() == 20 && fb.pnl() == 30, "fill book unrealized and total PnL");
        fb.on_fill(1, 90, static_cast<uint8_t>(pitlane::Side::Sell));
        check(fb.net_pos == 0 && fb.realized == 0 && fb.unrealized() == 0, "fill book closes flat");
    }
    {
        // CTP may deliver the terminal order status before the trade event.
        // The late partial must still reach the per-strategy fill ledger.
        trading_same::FactorStrategy late;
        late.name = 1;
        late.qty = 1;
        late.threshold_ppm = 1;
        late.cooldown_us = 0;
        late.sign = 1;
        check(late.arm(static_cast<uint8_t>(pitlane::FactorKind::Momentum), 4), "arm late-fill strategy");
        uint64_t tag = 0;
        late.host = &tag;
        late.insert_fn = [](void* h, const pitlane::Intent& in) noexcept -> bool {
            *static_cast<uint64_t*>(h) = in.tag;
            return true;
        };
        pitlane::Quote q{};
        q.name = 1;
        q.bid_qty = 10;
        q.ask_qty = 10;
        for (int i = 0; i < 6; ++i) {
            q.bid_px = 100 + i;
            q.ask_px = 101 + i;
            q.last_px = 100 + i;
            q.local_us = i + 1;
            late.on_quote(q);
        }
        pitlane::Report done{};
        done.tag = tag;
        done.name = 1;
        done.qty = 1;
        done.phase = static_cast<uint8_t>(pitlane::Phase::Filled);
        done.stamp_us = 9;
        late.on_report(done);
        pitlane::Report tr{};
        tr.tag = tag;
        tr.name = 1;
        tr.px = 1050000;
        tr.qty = 1;
        tr.phase = static_cast<uint8_t>(pitlane::Phase::Partial);
        tr.stamp_us = 10;
        late.on_report(tr);
        check(late.fills == 1 && late.book.fill_qty == 1 && late.book.net_pos == 1 &&
                  late.book.avg_cost == 1050000 && late.turnover == 1050000,
              "late CTP trade report books the strategy fill");
    }
    pitlane::MapInfo smap2{};
    trading_mp::MpShare* share2 = trading_mp::mp_share_open(share_path, false, &smap2);
    check(share2 != nullptr, "share attach");
    if (share2) {
        check(share2->cur_td_order.load(std::memory_order_acquire) == 42, "share cursor survives");
        check(share2->tag_epoch.load(std::memory_order_acquire) == 7, "share epoch survives");
        pitlane::map_release(&smap2);
    }

    // Cross-process exchange: the child publishes 128 quotes and the parent
    // consumes them in order.
    pitlane::MapInfo cmap{};
    pitlane::Desk* parent = trading_mp::desk_open(desk_path, false, &cmap);
    check(parent != nullptr, "parent desk_open");
    if (!parent) return 1;
    const uint64_t start = parent->quotes.tail();

    const pid_t pid = ::fork();
    if (pid == 0) {
        pitlane::MapInfo kmap{};
        pitlane::Desk* child = trading_mp::desk_open(desk_path, false, &kmap);
        if (!child) _exit(2);
        for (int i = 0; i < 128; ++i) {
            pitlane::Quote cq{};
            cq.name = 1;
            cq.bid_px = 2000 + i;
            cq.ask_px = 2001 + i;
            cq.local_us = static_cast<int64_t>(i + 1);
            int spins = 0;
            while (!child->quotes.publish(cq, 1ull << pitlane::kStratReader)) {
                if (++spins > 1000000) _exit(3);
                usleep(10);
            }
        }
        pitlane::map_release(&kmap);
        _exit(0);
    }
    check(pid > 0, "fork publisher");
    if (pid > 0) {
        uint64_t cur = start;
        int got = 0;
        int64_t expect = 1;
        bool ordered = true;
        const int64_t deadline = wall_us() + 5000000;
        while (got < 128 && wall_us() < deadline) {
            got += pitlane::ring_take(parent->quotes, cur, pitlane::kStratReader, false,
                                      [&](const pitlane::Quote& cq) {
                                          if (cq.local_us != expect) ordered = false;
                                          ++expect;
                                      });
            if (got < 128) usleep(1000);
        }
        int status = 0;
        (void)::waitpid(pid, &status, 0);
        check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "child publisher exits 0");
        check(got == 128, "parent consumed every quote");
        check(ordered, "quotes consumed in publish order");
    }
    pitlane::map_release(&cmap);

    check(mbo_flow(flow_path), "cross-process MBO flow");

    // The console backtest job and the strategy seat share FactorStrategy.
    {
        pitlane::Quote tape[40]{};
        for (int i = 0; i < 40; ++i) {
            const int64_t mid = 100000 + static_cast<int64_t>(i) * 100;
            tape[i].name = 1;
            tape[i].bid_px = mid - 10;
            tape[i].ask_px = mid + 10;
            tape[i].last_px = mid;
            tape[i].bid_qty = 5;
            tape[i].ask_qty = 5;
            tape[i].exch_us = 1000 + static_cast<int64_t>(i) * 1000;
            tape[i].local_us = tape[i].exch_us;
        }
        trading_same::FactorSpecIn spec{};
        spec.name = 1;
        spec.kind = static_cast<uint8_t>(pitlane::FactorKind::Momentum);
        spec.window = 8;
        spec.sign = 1;
        spec.threshold_ppm = 100;
        spec.qty = 1;
        spec.cash = 1000000;
        trading_same::FactorRun ran{};
        check(trading_same::run_factor_tape(tape, 40, spec, ran) && ran.ok && ran.fills >= 1 && ran.curve_n > 0 &&
                  ran.equity != 0,
              "console backtest uses the same strategy");
    }

    // Three processes, the way the console runs them: market data publishes the
    // seat mirror, the strategy seat rebuilds its book and emits an intent on
    // its own ring, and the gateway returns a fill on the report mirror.
    {
        char same_path[512];
        std::snprintf(same_path, sizeof same_path, "%s/same_flow.bin", dir);
        pitlane::MapInfo smap{};
        pitlane::Desk* sdesk = trading_mp::desk_open(same_path, true, &smap);
        check(sdesk != nullptr, "same-path desk");
        if (sdesk) {
            using Eng = pitlane::SameEngine<2, 256, 64, 32>;
            static Eng eng;
            trading_same::FactorStrategy factor;
            factor.name = 1;
            factor.acct = 1;
            factor.qty = 1;
            factor.threshold_ppm = 1;
            factor.cooldown_us = 0;
            factor.sign = 1;
            check(factor.arm(static_cast<uint8_t>(pitlane::FactorKind::Momentum), 16), "arm seat strategy");
            eng.set_seat(0);
            eng.bind(factor);
            eng.bind_desk(sdesk);
            check(eng.set_up(), "seat engine setup");
            auto qreader = sdesk->quote_lites.reader();
            auto mreader = sdesk->mbo.reader();
            auto sreader = sdesk->signals.reader();
            auto rreader = sdesk->strat_reports.reader();

            int gate_ready[2] = {-1, -1};
            const bool gate_pipe = ::pipe(gate_ready) == 0;
            check(gate_pipe, "gateway ready pipe");
            const pid_t gate = gate_pipe ? ::fork() : -1;
            if (gate == 0) {
                ::close(gate_ready[0]);
                pitlane::MapInfo gmap{};
                pitlane::Desk* d = trading_mp::desk_open(same_path, false, &gmap);
                if (!d) _exit(2);
                uint64_t cur = d->seat_intents[0].tail();
                (void)!::write(gate_ready[1], "1", 1);
                ::close(gate_ready[1]);
                pitlane::Intent got{};
                bool have = false;
                const int64_t deadline = wall_us() + 5000000;
                while (wall_us() < deadline && !have) {
                    pitlane::ring_take(d->seat_intents[0], cur, pitlane::kSeatIntentReader, false,
                                       [&](const pitlane::Intent& in) {
                                           got = in;
                                           have = true;
                                       });
                    if (!have) usleep(200);
                }
                if (!have || got.tag == 0 || got.qty <= 0) _exit(4);
                pitlane::Report fill{};
                fill.tag = got.tag;
                fill.name = got.name;
                fill.px = got.px;
                fill.qty = got.qty;
                fill.left = 0;
                fill.stamp_us = 2000;
                fill.phase = static_cast<uint8_t>(pitlane::Phase::Filled);
                fill.side = got.side;
                d->strat_reports.publish(fill);
                pitlane::map_release(&gmap);
                _exit(0);
            }
            if (gate > 0) {
                ::close(gate_ready[1]);
                char ready = 0;
                (void)!::read(gate_ready[0], &ready, 1);
                ::close(gate_ready[0]);
            }
            const pid_t md = ::fork();
            if (md == 0) {
                pitlane::MapInfo mmap{};
                pitlane::Desk* d = trading_mp::desk_open(same_path, false, &mmap);
                if (!d) _exit(2);
                pitlane::MboNote n{};
                n.id = 1;
                n.seq = 1;
                n.px = 100000;
                n.qty = 10;
                n.side = 1;
                n.act = static_cast<uint8_t>(pitlane::BookAct::Add);
                n.name = 1;
                n.stamp_us = 1000;
                d->mbo.publish(n);
                for (int i = 0; i < 24; ++i) {
                    const int64_t mid = 100000 + static_cast<int64_t>(i) * 50;
                    pitlane::QuoteLite lite{};
                    lite.name = 1;
                    lite.bid_px = mid - 1;
                    lite.ask_px = mid + 1;
                    lite.last_px = mid;
                    d->quote_lites.publish(lite);
                }
                pitlane::map_release(&mmap);
                _exit(0);
            }
            check(gate > 0 && md > 0, "fork console peers");
            const int64_t deadline = wall_us() + 5000000;
            while (wall_us() < deadline && factor.fills == 0) {
                (void)trading_same::poll_seat(*sdesk, eng, qreader, mreader, sreader, rreader, wall_us());
                if (factor.fills == 0) usleep(200);
            }
            int gate_status = 0;
            int md_status = 0;
            if (gate > 0) (void)::waitpid(gate, &gate_status, 0);
            if (md > 0) (void)::waitpid(md, &md_status, 0);
            check(factor.orders >= 1 && factor.fills == 1, "seat strategy filled through its own ring");
            check(eng.book(1) != nullptr && eng.book(1)->invariant(), "seat book stayed consistent");
            check(WIFEXITED(md_status) && WEXITSTATUS(md_status) == 0, "market-data peer exits 0");
            check(WIFEXITED(gate_status) && WEXITSTATUS(gate_status) == 0, "gateway peer exits 0");
            pitlane::map_release(&smap);
            ::unlink(same_path);
        }
    }

    ::unlink(desk_path);
    ::unlink(flow_path);
    ::unlink(share_path);
    ::rmdir(dir);
    if (failures) {
        std::fprintf(stderr, "%d checks failed\n", failures);
        return 1;
    }
    std::printf("mp checks PASS\n");
    return 0;
}
