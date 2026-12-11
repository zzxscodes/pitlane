// Application checks for the two core integrations added for out-of-box use:
// the passive maker strategy driven by order/queue_policy.hpp, and the
// consolidated venue view in book/venue_book.hpp that the paper SOR reads.
#include "../jobs.hpp"
#include "../maker_strat.hpp"
#include "../paper_router.hpp"
#include "../venue_hub.hpp"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <unistd.h>
#include <vector>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++failures;
    }
}

pitlane::SameEvent snap(uint32_t name, uint64_t id, int64_t px, int64_t qty, uint8_t side, uint64_t seq, int last,
                        int64_t ts) {
    pitlane::SameEvent e = pitlane::same_snap(name, id, px, qty, side, seq, last, ts, ts);
    e.aux = 1;
    return e;
}

pitlane::SameEvent mbo(uint32_t name, uint64_t id, uint64_t seq, int64_t px, int64_t qty, uint8_t side, uint8_t act,
                       int64_t ts) {
    pitlane::MboNote n{};
    n.name = name;
    n.id = id;
    n.seq = seq;
    n.px = px;
    n.qty = qty;
    n.side = side;
    n.act = act;
    n.stamp_us = ts;
    return pitlane::same_mbo(n, ts, ts);
}

constexpr int64_t kBase = 1700000000000000ll;

void check_venue_hub() {
    trading_venue::VenueHub hub;
    check(hub.attach(7, 2), "attach venue 7");
    check(hub.attach(9, 0), "attach venue 9");
    check(hub.venues() == 2 && hub.live() == 2, "two live venues");

    // Venue 9 owns the best bid and ask; venue 7 is one tick worse on each side.
    check(hub.on_quote(7, 1000000, 5, 1000010, 5, kBase), "venue 7 quote");
    check(hub.on_quote(9, 1000001, 4, 1000009, 4, kBase), "venue 9 quote");
    pitlane::VenueTop tops[4]{};
    int n = hub.tops(tops, 4);
    check(n == 2, "two venue tops");
    check(n == 2 && tops[0].venue == 7 && tops[1].venue == 9, "venue order");

    pitlane::ConsolidLevel lv[8]{};
    const auto& books = hub.books();
    int64_t px = 0;
    int64_t qty = 0;
    uint32_t venue = 0;
    check(books.best(1, px, qty, venue) && px == 1000001 && venue == 9, "consolidated best bid");
    const int depth = books.depth(1, lv, 8);
    check(depth == 2 && lv[0].px == 1000001 && lv[1].px == 1000000, "merged ladder");

    pitlane::SorSlice slices[4]{};
    const int bs = hub.plan_buy(6, slices, 4);
    check(bs == 2, "buy split across venues");
    check(bs == 2 && slices[0].venue == 9 && slices[0].px == 1000009 && slices[1].venue == 7, "fee-aware first leg");

    check(hub.set_up(9, false), "venue 9 down");
    check(hub.live() == 1, "one live venue");
    check(hub.tops(tops, 4) == 1 && tops[0].venue == 7, "down venue skipped");
    check(hub.set_up(9, true), "venue 9 up");

    // A real market-by-order note lands in the same consolidated view.
    pitlane::MboNote note{};
    note.name = 1;
    note.id = 77;
    note.seq = 1;
    note.px = 1000008;
    note.qty = 3;
    note.side = 2;
    note.act = static_cast<uint8_t>(pitlane::BookAct::Add);
    note.stamp_us = kBase + 1;
    check(hub.on_mbo(9, note), "venue 9 mbo add");
    check(books.best(2, px, qty, venue) && px == 1000008 && venue == 9, "mbo updates best ask");
}

void check_maker_depth() {
    char dir[] = "/tmp/pitlane_maker_check_XXXXXX";
    if (!::mkdtemp(dir)) {
        std::fprintf(stderr, "mkdtemp failed\n");
        return;
    }
    char path[512];
    std::snprintf(path, sizeof path, "%s/maker.mbo", dir);
    std::vector<pitlane::SameEvent> ev;
    ev.push_back(snap(1, 1001, 1000000, 10, 1, 1, 0, kBase));
    ev.push_back(snap(1, 1002, 1000010, 3, 2, 1, 1, kBase));
    // Ask update gives the maker its first callback; it rests a passive buy at
    // the bid, behind ten lots.
    ev.push_back(mbo(1, 1003, 2, 1000010, 2, 2, static_cast<uint8_t>(pitlane::BookAct::Add), kBase + 1000000));
    // The queue in front is consumed, then the next trade reaches our order.
    ev.push_back(mbo(1, 1001, 3, 1000000, 10, 1, static_cast<uint8_t>(pitlane::BookAct::Trade), kBase + 2000000));
    ev.push_back(mbo(1, 1004, 4, 1000000, 2, 1, static_cast<uint8_t>(pitlane::BookAct::Add), kBase + 3000000));
    ev.push_back(mbo(1, 1004, 5, 1000000, 2, 1, static_cast<uint8_t>(pitlane::BookAct::Trade), kBase + 4000000));
    // The fill flips the maker to the ask; these trades consume the five lots
    // ahead of it and then fill the sell.
    ev.push_back(mbo(1, 1002, 6, 1000010, 3, 2, static_cast<uint8_t>(pitlane::BookAct::Trade), kBase + 5000000));
    ev.push_back(mbo(1, 1003, 7, 1000010, 2, 2, static_cast<uint8_t>(pitlane::BookAct::Trade), kBase + 6000000));
    ev.push_back(mbo(1, 1005, 8, 1000010, 1, 2, static_cast<uint8_t>(pitlane::BookAct::Add), kBase + 7000000));
    ev.push_back(mbo(1, 1005, 9, 1000010, 1, 2, static_cast<uint8_t>(pitlane::BookAct::Trade), kBase + 8000000));

    pitlane::MboTapeWriter w;
    check(w.open(path), "open maker writer");
    check(w.append(ev.data(), static_cast<int>(ev.size())), "append maker events");
    check(w.commit(), "commit maker tape");
    w.close();

    trading_maker::MakerSpec spec{};
    spec.name = 1;
    spec.qty = 1;
    spec.max_ahead_ppm = 0; // hold at the touch so queue depletion drives the fill
    spec.max_ahead = 0;
    spec.cash = 1000000;
    trading_maker::MakerRun run{};
    check(trading_maker::run_maker_mbo_tape(path, spec, run), "maker mbo run");
    check(run.ok, "maker ok");
    check(run.fills >= 2, "maker fills both sides");
    check(run.orders >= 2, "maker placed both sides");
    check(run.max_ahead == 10, "maker tracked the queue ahead");
    check(run.round_trips >= 2, "maker round trips");
    check(run.first_us == kBase, "maker first ts");

    // Console job path: kind 3 is a maker backtest on the same file.
    trading_jobs::JobWorker worker;
    check(worker.start(), "job worker start");
    trading_jobs::JobReq req{};
    req.kind = 3;
    std::snprintf(req.tape, sizeof req.tape, "%s", path);
    req.name = 1;
    req.qty = 1;
    req.cash = 1000000;
    req.fee_ppm = 0;
    req.maker_max_ahead_ppm = 0;
    check(worker.submit(req), "maker job submit");
    trading_jobs::BacktestResult out{};
    const int64_t deadline = [] {
        timespec ts{};
        clock_gettime(CLOCK_REALTIME, &ts);
        return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
    }() + 5000000;
    for (;;) {
        const bool got = worker.backtest(out);
        if (got && out.id == req.id &&
            (out.state == trading_jobs::kJobDone || out.state == trading_jobs::kJobFailed))
            break;
        timespec wait{0, 1000000};
        nanosleep(&wait, nullptr);
        timespec now{};
        clock_gettime(CLOCK_REALTIME, &now);
        if (static_cast<int64_t>(now.tv_sec) * 1000000ll + now.tv_nsec / 1000 > deadline) break;
    }
    worker.stop();
    check(out.id == req.id, "maker job id");
    check(out.state == trading_jobs::kJobDone, "maker job done");
    check(out.trades >= 2, "maker job fills");
    check(out.max_ahead == 10, "maker job queue stat");
    check(std::strstr(out.note, "maker") != nullptr, "maker job note");

    ::unlink(path);
}

void check_venue_capacity() {
    trading_venue::VenueHub hub;
    check(hub.attach(11, 0), "attach capacity venue");
    check(hub.on_quote(11, 1000000, 5, 1000010, 5, kBase), "capacity quote");
    // 600 live orders over 200 prices exercise the enlarged node pool while
    // staying inside the level pool. The old 128-order hub would reject these.
    for (int i = 0; i < 600; ++i) {
        pitlane::MboNote n{};
        n.name = 1;
        n.id = 20000ull + static_cast<uint64_t>(i);
        n.seq = static_cast<uint64_t>(i + 1);
        n.px = 1000011 + (i % 200);
        n.qty = 1;
        n.side = 2;
        n.act = static_cast<uint8_t>(pitlane::BookAct::Add);
        n.stamp_us = kBase + i;
        check(hub.on_mbo(11, n), "capacity mbo add");
    }
    const trading_venue::VenueHub::Books::Book* b = hub.books().book(11);
    check(b != nullptr && b->live() >= 600, "capacity node pool");
    pitlane::ConsolidLevel lv[64]{};
    check(hub.books().depth(2, lv, 64) == trading_venue::VenueHub::kDepth, "capacity depth cap");
}

void check_maker_cooldown() {
    pitlane::Quote tape[48]{};
    for (int i = 0; i < 48; ++i) {
        tape[i].name = 1;
        tape[i].bid_px = 1000000;
        tape[i].bid_qty = 50;
        tape[i].ask_px = 1000002;
        tape[i].ask_qty = 50;
        tape[i].last_px = 1000001;
        tape[i].exch_us = kBase + static_cast<int64_t>(i) * 1000;
        tape[i].local_us = tape[i].exch_us;
    }
    trading_maker::MakerSpec spec{};
    spec.name = 1;
    spec.qty = 1;
    spec.join_ticks = 1;
    spec.min_edge_ticks = 1;
    spec.max_ahead_ppm = 1000000;
    spec.cooldown_us = 5000;
    spec.cash = 1000000;
    trading_maker::MakerRun run{};
    check(trading_maker::run_maker_tape(tape, 48, spec, run), "maker cooldown run");
    check(run.ok, "maker cooldown ok");
    check(run.reprices >= 1, "cooldown still reprices");
    check(run.orders >= 2 && run.orders <= 12, "cooldown bounds the order rate");
}

void check_strict_tape() {
    trading_jobs::JobWorker worker;
    check(worker.start(), "strict job worker start");
    trading_jobs::JobReq req{};
    req.kind = 2;
    std::snprintf(req.tape, sizeof req.tape, "/tmp/pitlane_missing_tape_%ld.mbo", static_cast<long>(::getpid()));
    req.name = 1;
    req.qty = 1;
    req.cash = 1000000;
    check(worker.submit(req), "strict job submit");
    trading_jobs::BacktestResult out{};
    bool failed = false;
    for (int i = 0; i < 2000; ++i) {
        if (worker.backtest(out) && out.id == req.id &&
            (out.state == trading_jobs::kJobDone || out.state == trading_jobs::kJobFailed)) {
            failed = out.state == trading_jobs::kJobFailed;
            break;
        }
        timespec wait{0, 1000000};
        nanosleep(&wait, nullptr);
    }
    worker.stop();
    check(failed, "missing tape is a failed job");
    check(std::strstr(out.note, "tape") != nullptr, "missing tape note");
}

void check_maker_queue_policy() {
    // 50 lots ahead of a 1 lot order with a two tick spread: the rule must
    // reprice one tick toward the touch instead of waiting behind the queue.
    pitlane::Quote tape[48]{};
    for (int i = 0; i < 48; ++i) {
        tape[i].name = 1;
        tape[i].bid_px = 1000000;
        tape[i].bid_qty = 50;
        tape[i].ask_px = 1000002;
        tape[i].ask_qty = 50;
        tape[i].last_px = 1000001;
        tape[i].exch_us = kBase + static_cast<int64_t>(i) * 1000;
        tape[i].local_us = tape[i].exch_us;
    }
    trading_maker::MakerSpec spec{};
    spec.name = 1;
    spec.qty = 1;
    spec.join_ticks = 1;
    spec.min_edge_ticks = 1;
    spec.max_ahead_ppm = 1000000;
    spec.cash = 1000000;
    trading_maker::MakerRun run{};
    check(trading_maker::run_maker_tape(tape, 48, spec, run), "maker quote run");
    check(run.ok, "maker quote ok");
    check(run.reprices >= 1, "queue policy repriced");
    check(run.orders >= 2, "queue policy replaced the order");
    check(run.max_ahead == 50, "queue policy saw the queue");
}

void check_venue_hub_cap() {
    trading_venue::VenueHub hub;
    check(hub.set_venue_cap(1), "venue hub cap set");
    check(hub.attach(1, 2, 0, 0), "venue hub first attach");
    check(!hub.attach(2, 0, 0, 0), "venue hub cap rejects second");
    check(hub.venue_cap() == 1 && hub.venues() == 1, "venue hub cap state");
}

void check_venue_hub_caps() {
    using Hub = trading_venue::VenueHub;
    Hub hub;
    Hub::Books::Caps c{};
    c.venues = 2;
    c.ticks = 128;
    c.orders = 16;
    c.levels = 4;
    c.depth = 2;
    check(hub.set_caps(c), "hub set caps");
    const Hub::Books::Caps got = hub.caps();
    check(got.venues == 2 && got.ticks == 128 && got.orders == 16 && got.levels == 4 && got.depth == 2,
          "hub caps stored");
    check(hub.attach(1, 2), "hub caps attach one");
    check(hub.attach(2, 0), "hub caps attach two");
    check(!hub.attach(3, 0), "hub caps rejects third");

    auto note = [](uint64_t id, int64_t px) {
        pitlane::MboNote n{};
        n.name = 1;
        n.id = id;
        n.seq = id;
        n.px = px;
        n.qty = 1;
        n.side = 1;
        n.act = static_cast<uint8_t>(pitlane::BookAct::Add);
        n.stamp_us = kBase + static_cast<int64_t>(id);
        return n;
    };
    for (int i = 0; i < 4; ++i) check(hub.on_mbo(1, note(10 + static_cast<uint64_t>(i), 100 + i)), "hub caps level add");
    check(!hub.on_mbo(1, note(20, 104)), "hub caps level full");
    const pitlane::OrderBook<Hub::kTicks, Hub::kOrders, Hub::kLevels>* b1 = hub.books().book(1);
    check(b1 && b1->live() == 4 && b1->levels(1) == 4, "hub caps level refusal keeps book");

    // Order-cap refusal must also keep the existing book instead of recentering.
    Hub hub2;
    Hub::Books::Caps c2{};
    c2.venues = 1;
    c2.orders = 4;
    c2.levels = 4;
    c2.ticks = 128;
    check(hub2.set_caps(c2) && hub2.attach(1, 0), "hub order cap setup");
    for (int i = 0; i < 4; ++i)
        check(hub2.on_mbo(1, note(30 + static_cast<uint64_t>(i), 100 + (i % 2))), "hub order cap add");
    check(!hub2.on_mbo(1, note(40, 100)), "hub order cap full");
    const auto* b2 = hub2.books().book(1);
    check(b2 && b2->live() == 4 && b2->invariant(), "hub order cap refusal keeps book");

    // An out-of-window price still recenters the book as before.
    Hub hub3;
    Hub::Books::Caps c3{};
    c3.venues = 1;
    c3.ticks = 64;
    check(hub3.set_caps(c3) && hub3.attach(1, 0), "hub window setup");
    check(hub3.on_mbo(1, note(50, 100)), "hub window first");
    check(hub3.on_mbo(1, note(51, 500)), "hub window recenter");
    const auto* b3 = hub3.books().book(1);
    int64_t bp = 0, bq = 0;
    check(b3 && b3->live() == 1 && b3->best(1, bp, bq) && bp == 500, "hub window recentered");

    // reset keeps the configured caps.
    hub2.reset();
    check(hub2.caps().orders == 4 && hub2.attach(1, 0), "hub reset preserves caps");
}

void check_paper_router_cap() {
    trading_paper::PaperRouter router;
    check(router.cap() == trading_paper::PaperRouter::kDefaultCap, "router default cap");
    check(router.set_cap(2) && router.cap() == 2, "router cap set");
    pitlane::VenueCfg vc{};
    vc.lag.go_us[0] = 1000;
    vc.lag.pull_us[0] = 500;
    check(router.add(1, "paper-a", vc, true), "router leg one");
    check(router.add(2, "paper-b", vc, true), "router leg two");
    check(!router.add(3, "paper-c", vc, true), "router cap rejects third");
    check(router.count() == 2 && router.index_of_acct(2) == 1, "router cap state");
    check(!router.set_cap(3), "router cap late rejected");
}

} // namespace

int main() {
    check_venue_hub();
    check_venue_hub_cap();
    check_venue_hub_caps();
    check_paper_router_cap();
    check_venue_capacity();
    check_maker_depth();
    check_maker_cooldown();
    check_maker_queue_policy();
    check_strict_tape();
    if (failures == 0) {
        std::printf("maker and venue hub ok\n");
        return 0;
    }
    std::fprintf(stderr, "%d failure(s)\n", failures);
    return 1;
}
