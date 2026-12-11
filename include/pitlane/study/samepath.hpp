#pragma once

// One strategy, four run modes.
//
// Live, paper, historical replay, and fast backtest call the same callbacks
// and the same order entry. The strategy reads an injected clock and never
// calls the matcher. Fast backtest forces both order delays to zero. Replay
// keeps exchange time and local arrival time on one clock. An order reaches
// the exchange at the local send time plus the outbound delay, and the
// response is due at that arrival plus the return delay. Those delays come
// from feed latency, from one recorded live sample, or from four and three
// times the feed delay. A later send cannot overtake an earlier one. Play
// speed stays in the tape: the strategy follows RunClock and does not keep a
// second speed. The tape must not step backwards in either time.
//
// The book is strategy-local. SameBooks applies MboNote and snapshots into an
// OrderBook the strategy can read. The matcher reads that book and does not
// write it, so a simulated fill cannot move the historical queue.
//
// A resting fill uses the risk-averse queue (hftbacktest): a print consumes
// quantity ahead, a cancel does not pull the order forward, and a trade
// through the price fills it. Quantity is an integer. The floating-point Gap
// model stays on the paper venue; this path does not call libm.
//
// Orders that pass the same Oms / Rms / PreTradeGuard checks as live update
// the same Pms row. Cash moves by side, fees included. Nothing on this path
// allocates, locks, or throws.

#include "pitlane/desk/plane.hpp"
#include "pitlane/order/oms.hpp"
#include "pitlane/order/pms.hpp"
#include "pitlane/order/precheck.hpp"
#include "pitlane/order/rms.hpp"
#include "pitlane/study/mbo_book.hpp"
#include "pitlane/study/strat_engine.hpp"
#include "pitlane/util/hint.hpp"

#include <cstdint>
#include <type_traits>

namespace pitlane {

enum class RunMode : uint8_t { Live = 1, LiveSim = 2, HistReplay = 3, FastBacktest = 4 };
enum class FillMode : uint8_t { Instant = 1, FullMatcher = 2 };
enum class SameKind : uint8_t { Mbo = 1, Quote = 2, Print = 3, Snap = 4, Timer = 5 };

inline int64_t same_scale(int64_t v, int64_t k) noexcept {
    if (v <= 0 || k <= 0) return 0;
    if (v > INT64_MAX / k) return INT64_MAX;
    return v * k;
}

inline bool same_add(int64_t a, int64_t b, int64_t& out) noexcept {
    if (b > 0 && a > INT64_MAX - b) return false;
    if (b < 0 && a < INT64_MIN - b) return false;
    out = a + b;
    return true;
}

inline bool same_mul(int64_t a, int64_t b, int64_t& out) noexcept {
    if (a < 0 || b < 0) return false;
    if (a == 0 || b == 0) {
        out = 0;
        return true;
    }
    if (a > INT64_MAX / b) return false;
    out = a * b;
    return true;
}

// Strategy-visible time. The tape is the only writer. Local times are shifted
// together, before replay, by same_shift_local; exchange times stay put.
struct RunClock {
    int64_t local_us{0};
    int64_t exch_us{0};

    void follow(int64_t exch, int64_t local) noexcept {
        exch_us = exch;
        local_us = local;
    }
    int64_t now_us() const noexcept { return local_us; }
};

// One recorded event. A snapshot is a run of Snap rows; last == 1 commits it.
// aux carries the ask on a quote and the tick size on a snapshot row.
struct SameEvent {
    int64_t exch_us{0};
    int64_t local_us{0};
    uint64_t seq{0};
    uint64_t id{0};
    int64_t px{0};
    int64_t qty{0};
    int64_t aux{0};
    int64_t aux2{0};
    int64_t aux3{0};
    int64_t aux4{0};
    uint32_t name{0};
    uint8_t kind{0};
    uint8_t last{0};
    uint8_t side{0};
    uint8_t act{0};
};

static_assert(std::is_trivially_copyable<SameEvent>::value, "tape row");
static_assert(sizeof(SameEvent) == 88, "tape row stays compact");

inline bool same_shift_local(SameEvent* ev, int n, int64_t delta_us) noexcept {
    if (!ev || n < 0) return false;
    for (int i = 0; i < n; ++i) {
        int64_t x = 0;
        if (!same_add(ev[i].local_us, delta_us, x)) return false;
    }
    for (int i = 0; i < n; ++i) ev[i].local_us += delta_us;
    return true;
}

inline SameEvent same_mbo(const MboNote& m, int64_t exch_us, int64_t local_us) noexcept {
    SameEvent e{};
    e.exch_us = exch_us;
    e.local_us = local_us;
    e.seq = m.seq;
    e.id = m.id;
    e.px = m.px;
    e.qty = m.qty;
    e.name = m.name;
    e.kind = static_cast<uint8_t>(SameKind::Mbo);
    e.side = m.side;
    e.act = m.act;
    e.aux4 = static_cast<int64_t>(m.venue); // tape rows carry the venue in aux4
    return e;
}

inline SameEvent same_quote(uint32_t name, int64_t bid, int64_t bq, int64_t ask, int64_t aq, int64_t last, int64_t exch,
                            int64_t local) noexcept {
    SameEvent e{};
    e.kind = static_cast<uint8_t>(SameKind::Quote);
    e.name = name;
    e.px = bid;
    e.qty = bq;
    e.aux = ask;
    e.aux2 = aq;
    e.aux3 = last;
    e.exch_us = exch;
    e.local_us = local;
    return e;
}

inline SameEvent same_print(uint32_t name, int64_t px, int64_t qty, uint8_t aggressor, int64_t exch, int64_t local) noexcept {
    SameEvent e{};
    e.kind = static_cast<uint8_t>(SameKind::Print);
    e.name = name;
    e.px = px;
    e.qty = qty;
    e.side = aggressor;
    e.exch_us = exch;
    e.local_us = local;
    return e;
}

inline SameEvent same_snap(uint32_t name, uint64_t id, int64_t px, int64_t qty, uint8_t side, uint64_t seq, int last,
                           int64_t exch, int64_t local) noexcept {
    SameEvent e{};
    e.kind = static_cast<uint8_t>(SameKind::Snap);
    e.name = name;
    e.id = id;
    e.px = px;
    e.qty = qty;
    e.side = side;
    e.seq = seq;
    e.last = last ? 1 : 0;
    e.exch_us = exch;
    e.local_us = local;
    return e;
}

inline SameEvent same_timer(int64_t exch, int64_t local) noexcept {
    SameEvent e{};
    e.kind = static_cast<uint8_t>(SameKind::Timer);
    e.exch_us = exch;
    e.local_us = local;
    return e;
}

inline MboNote same_as_mbo(const SameEvent& e) noexcept {
    MboNote m{};
    m.id = e.id;
    m.seq = e.seq;
    m.px = e.px;
    m.qty = e.qty;
    m.stamp_us = e.local_us;
    m.name = e.name;
    m.side = e.side;
    m.act = e.act;
    return m;
}

inline Quote same_as_quote(const SameEvent& e) noexcept {
    Quote q{};
    q.name = e.name;
    q.exch_us = e.exch_us;
    q.local_us = e.local_us;
    q.bid_px = e.px;
    q.bid_qty = e.qty;
    q.ask_px = e.aux;
    q.ask_qty = e.aux2;
    q.last_px = e.aux3;
    q.last_qty = e.aux4;
    q.phase = e.side;
    return q;
}

inline TapePrint same_as_print(const SameEvent& e) noexcept {
    TapePrint p{};
    p.name = e.name;
    p.px = e.px;
    p.qty = e.qty;
    p.exch_us = e.exch_us;
    p.aggressor = e.side;
    return p;
}

struct SameCfg {
    RunMode mode{RunMode::FastBacktest};
    FillMode fill{FillMode::FullMatcher};
    uint8_t delay_mode{0};
    uint8_t allow_short{1};
    uint8_t t_plus_1{0};
    int64_t live_us{0};
    int64_t cash{1000000};
    int64_t fee_ppm{0};
    int64_t min_fee{0};
    int64_t slip_ticks{0};
    int64_t tick{1};
    int64_t max_part_ppm{1000000};
    RmsLimits rms{};
    PreLimits pre{};
};

struct SameStats {
    int64_t orders{0};
    int64_t rejects{0};
    int64_t fills{0};
    int64_t fill_qty{0};
    int64_t fees{0};
    int64_t cash{0};
    int64_t realized{0};
    int64_t net_qty{0};
    int64_t equity{0};
};

// Fixed per-name books. Linear scan: a strategy subscribes a handful of names.
template <int Names = 4, int Ticks = 1024, int BookOrders = 512, int Levels = 128>
class SameBooks {
public:
    static constexpr int kNames = Names;
    using Book = OrderBook<Ticks, BookOrders, Levels>;

    struct Slot {
        uint32_t name{0};
        uint8_t used{0};
        uint8_t dirty{0};
        uint8_t l3{0};
        SeqWatch watch{};
        int64_t bid_px{0};
        int64_t ask_px{0};
        int64_t last_px{0};
        int64_t bid_qty{0};
        int64_t ask_qty{0};
        Book book{};
    };

    static_assert(Names >= 1 && Names <= 64, "names");

    Slot* find(uint32_t name) noexcept { return const_cast<Slot*>(static_cast<const SameBooks*>(this)->find(name)); }

    const Slot* find(uint32_t name) const noexcept {
        if (name == 0) return nullptr;
        for (int i = 0; i < Names; ++i) {
            if (slot_[i].used && slot_[i].name == name) return &slot_[i];
        }
        return nullptr;
    }

    bool ok(uint32_t name) const noexcept {
        const Slot* s = find(name);
        return s && !s->dirty;
    }

    const Book* book(uint32_t name) const noexcept {
        const Slot* s = find(name);
        return s ? &s->book : nullptr;
    }

    int64_t qty_at(uint32_t name, uint8_t side, int64_t px) const noexcept {
        const Slot* s = find(name);
        if (!s || s->dirty) return 0;
        return s->book.qty_at(side, px);
    }

    bool top(uint32_t name, int64_t* bid, int64_t* bq, int64_t* ask, int64_t* aq) const noexcept {
        const Slot* s = find(name);
        if (!s) return false;
        int64_t b = 0, bqty = 0, a = 0, aqty = 0;
        touch(*s, b, bqty, a, aqty);
        if (bid) *bid = b;
        if (bq) *bq = bqty;
        if (ask) *ask = a;
        if (aq) *aq = aqty;
        return true;
    }

    // False leaves the previous book untouched and marks the name dirty.
    bool apply(const MboNote& m) noexcept {
        if (m.name == 0) return false;
        Slot* s = open(m.name);
        if (!s || s->dirty) return false;
        if (!mbo_apply(s->book, s->watch, m)) {
            s->dirty = 1;
            return false;
        }
        s->l3 = 1;
        if (m.act == static_cast<uint8_t>(BookAct::Trade) && m.px > 0) s->last_px = m.px;
        refresh(*s);
        return true;
    }

    bool load_snap(uint32_t name, const BookSnapRow* rows, int n, int64_t tick, uint64_t seq) noexcept {
        Slot* s = open(name);
        if (!s) return false;
        if (!s->book.load(rows, n, tick, seq, &s->watch)) {
            s->dirty = 1;
            s->l3 = 1;
            return false;
        }
        s->dirty = 0;
        s->l3 = 1;
        refresh(*s);
        return true;
    }

    bool quote(const Quote& q) noexcept {
        Slot* s = open(q.name);
        if (!s) return false;
        s->bid_px = q.bid_px;
        s->bid_qty = q.bid_qty;
        s->ask_px = q.ask_px;
        s->ask_qty = q.ask_qty;
        if (q.last_px > 0) s->last_px = q.last_px;
        return true;
    }

    static void touch(const Slot& s, int64_t& bid, int64_t& bq, int64_t& ask, int64_t& aq) noexcept {
        if (s.l3) {
            bid = 0;
            bq = 0;
            ask = 0;
            aq = 0;
            int64_t px = 0, q = 0;
            if (s.book.best(1, px, q)) {
                bid = px;
                bq = q;
            }
            if (s.book.best(2, px, q)) {
                ask = px;
                aq = q;
            }
            return;
        }
        bid = s.bid_px;
        bq = s.bid_qty;
        ask = s.ask_px;
        aq = s.ask_qty;
    }

private:
    Slot* open(uint32_t name) noexcept {
        if (name == 0) return nullptr;
        if (Slot* s = find(name)) return s;
        for (int i = 0; i < Names; ++i) {
            if (slot_[i].used) continue;
            slot_[i] = Slot{};
            slot_[i].used = 1;
            slot_[i].name = name;
            return &slot_[i];
        }
        return nullptr;
    }

    static void refresh(Slot& s) noexcept {
        if (s.book.live() <= 0) return;
        int64_t px = 0, q = 0;
        if (s.book.best(1, px, q)) {
            s.bid_px = px;
            s.bid_qty = q;
        } else {
            s.bid_px = 0;
            s.bid_qty = 0;
        }
        if (s.book.best(2, px, q)) {
            s.ask_px = px;
            s.ask_qty = q;
        } else {
            s.ask_px = 0;
            s.ask_qty = 0;
        }
        if (s.last_px <= 0) {
            if (s.bid_px > 0 && s.ask_px > 0) s.last_px = (s.bid_px + s.ask_px) / 2;
            else s.last_px = s.bid_px > 0 ? s.bid_px : s.ask_px;
        }
    }

    Slot slot_[Names]{};
};

// Callbacks only. The host installs the clock, the book, and the order port.
class SameStrategy {
public:
    RunClock* clock{nullptr};
    void* host{nullptr};
    bool (*insert_fn)(void*, const Intent&) noexcept {nullptr};
    bool (*cancel_fn)(void*, uint64_t, uint32_t, uint32_t, int64_t) noexcept {nullptr};
    bool (*top_fn)(void*, uint32_t, int64_t*, int64_t*, int64_t*, int64_t*) noexcept {nullptr};
    int64_t (*qty_fn)(void*, uint32_t, uint8_t, int64_t) noexcept {nullptr};
    bool (*ok_fn)(void*, uint32_t) noexcept {nullptr};
    bool (*net_fn)(void*, uint32_t, uint32_t, int64_t*) noexcept {nullptr};
    bool (*cash_fn)(void*, uint32_t, int64_t*) noexcept {nullptr};

    int64_t now_us() const noexcept { return clock ? clock->now_us() : 0; }

    bool insert_order(const Intent& in) noexcept { return insert_fn && insert_fn(host, in); }

    bool cancel_order(uint64_t tag, uint32_t name, uint32_t acct, int64_t stamp_us) noexcept {
        return cancel_fn && cancel_fn(host, tag, name, acct, stamp_us);
    }

    bool book_top(uint32_t name, int64_t& bid, int64_t& bq, int64_t& ask, int64_t& aq) const noexcept {
        return top_fn && top_fn(host, name, &bid, &bq, &ask, &aq);
    }

    int64_t book_qty(uint32_t name, uint8_t side, int64_t px) const noexcept {
        return qty_fn ? qty_fn(host, name, side, px) : -1;
    }

    bool book_ok(uint32_t name) const noexcept { return ok_fn && ok_fn(host, name); }

    bool net_qty(uint32_t acct, uint32_t name, int64_t& out) const noexcept {
        return net_fn && net_fn(host, acct, name, &out);
    }

    bool cash(uint32_t acct, int64_t& out) const noexcept { return cash_fn && cash_fn(host, acct, &out); }

    virtual void on_mbo(const MboNote&) {}
    virtual void on_quote(const Quote&) {}
    virtual void on_print(const TapePrint&) {}
    virtual void on_report(const Report&) {}
    virtual void on_signal(const SigNote&) {}
    virtual void on_timer(int64_t) {}
    virtual void on_book(uint32_t) {}
};

// Replays one tape into one strategy. The caller owns the session (it holds
// the books) and the event array. A zero-latency order sent from a callback
// rests after that event, so it cannot trade against the event that caused it.
template <int Names = 4, int Ticks = 1024, int BookOrders = 512, int Levels = 128, int Slots = 128>
class SameSession {
public:
    using Books = SameBooks<Names, Ticks, BookOrders, Levels>;
    static constexpr int kSlots = Slots;
    static constexpr int kReps = Slots * 2;

    static_assert(Slots >= 2 && Slots <= 4096 && (Slots & (Slots - 1)) == 0, "slots");

    explicit SameSession(const SameCfg& cfg) noexcept : cfg_(cfg), cash_(cfg.cash) {
        rms_.set(cfg_.rms);
        pre_.set_limits(cfg_.pre);
    }

    SameSession(const SameSession&) = delete;
    SameSession& operator=(const SameSession&) = delete;

    void bind(SameStrategy& s) noexcept {
        strat_ = &s;
        s.clock = &clock_;
        s.host = this;
        s.insert_fn = &insert_thunk;
        s.cancel_fn = &cancel_thunk;
        s.top_fn = &top_thunk;
        s.qty_fn = &qty_thunk;
        s.ok_fn = &ok_thunk;
        s.net_fn = &net_thunk;
        s.cash_fn = &cash_thunk;
    }

    bool seed_pos(uint32_t acct, uint32_t name, int64_t long_qty, int64_t long_yday, int64_t short_qty,
                  int64_t short_yday, int64_t avg_long_px, int64_t avg_short_px) noexcept {
        return pms_.seed(acct, name, long_qty, long_yday, short_qty, short_yday, avg_long_px, avg_short_px);
    }

    bool run(const SameEvent* ev, int n) noexcept {
        if (!ev || n < 0) return false;
        for (int i = 0; i < n; ++i) {
            if (!step(ev[i])) return false;
        }
        return pump();
    }

    const typename Books::Book* book(uint32_t name) const noexcept { return books_.book(name); }
    bool ok(uint32_t name) const noexcept { return books_.ok(name); }
    const Oms<Slots>& oms() const noexcept { return oms_; }
    const Pms<Slots>& pms() const noexcept { return pms_; }
    int64_t cash_now() const noexcept { return cash_; }
    const RunClock& clock() const noexcept { return clock_; }

    SameStats stats(uint32_t acct) const noexcept {
        SameStats s;
        s.orders = orders_;
        s.rejects = rejects_;
        s.fills = fills_;
        s.fill_qty = fill_qty_;
        s.cash = cash_;
        int64_t eq = cash_;
        for (int i = 0; i < pms_.size(); ++i) {
            const PmsPos& p = pms_.at(i);
            if (p.acct != acct) continue;
            s.realized += p.realized;
            s.fees += p.fees;
            s.net_qty += p.long_qty - p.short_qty;
            int64_t mark = mark_of(p.name);
            if (mark <= 0) mark = p.long_qty > 0 ? p.avg_long_px : p.avg_short_px;
            int64_t lv = 0, sv = 0;
            if (p.long_qty > 0 && !same_mul(p.long_qty, mark, lv)) continue;
            if (p.short_qty > 0 && !same_mul(p.short_qty, mark, sv)) continue;
            if (!same_add(eq, lv, eq)) continue;
            if (!same_add(eq, -sv, eq)) continue;
        }
        s.equity = eq;
        return s;
    }

private:
    struct Live {
        uint64_t tag{0};
        uint32_t name{0};
        uint32_t acct{0};
        int64_t px{0};
        int64_t qty{0};
        int64_t leaves{0};
        int64_t ahead{0};
        int64_t born_exch{0};
        int64_t born_local{0};
        int64_t exch_ready{0};
        int64_t ack_local{0};
        int64_t pull_exch{0};
        int64_t pull_local{0};
        uint8_t side{0};
        uint8_t style{0};
        uint8_t off{0};
        uint8_t biz{0};
        uint8_t used{0};
        uint8_t admitted{0};
        uint8_t acked{0};
        uint8_t ack_sent{0};
        uint8_t pull{0};
    };
    struct Lot {
        int64_t px{0};
        int64_t qty{0};
    };
    struct Queued {
        Report r{};
        int64_t ready{0};
    };

    static bool insert_thunk(void* p, const Intent& in) noexcept { return static_cast<SameSession*>(p)->insert(in); }
    static bool cancel_thunk(void* p, uint64_t tag, uint32_t name, uint32_t acct, int64_t stamp) noexcept {
        return static_cast<SameSession*>(p)->cancel(tag, name, acct, stamp);
    }
    static bool top_thunk(void* p, uint32_t name, int64_t* bid, int64_t* bq, int64_t* ask, int64_t* aq) noexcept {
        return static_cast<SameSession*>(p)->books_.top(name, bid, bq, ask, aq);
    }
    static int64_t qty_thunk(void* p, uint32_t name, uint8_t side, int64_t px) noexcept {
        return static_cast<SameSession*>(p)->books_.qty_at(name, side, px);
    }
    static bool ok_thunk(void* p, uint32_t name) noexcept { return static_cast<SameSession*>(p)->books_.ok(name); }
    static bool net_thunk(void* p, uint32_t acct, uint32_t name, int64_t* out) noexcept {
        if (!out) return false;
        *out = static_cast<SameSession*>(p)->pms_.net_qty(acct, name);
        return true;
    }
    static bool cash_thunk(void* p, uint32_t, int64_t* out) noexcept {
        if (!out) return false;
        *out = static_cast<SameSession*>(p)->cash_;
        return true;
    }

    void delays(int64_t& submit, int64_t& ack) const noexcept {
        if (cfg_.mode == RunMode::FastBacktest) {
            submit = 0;
            ack = 0;
            return;
        }
        const DelayPair d = order_delay(cfg_.delay_mode, feed_us_, cfg_.live_us);
        submit = d.submit_ns > 0 ? d.submit_ns : 0;
        ack = d.ack_ns > 0 ? d.ack_ns : 0;
    }

    // A match at the exchange is visible locally one return leg later.
    int64_t match_resp() const noexcept {
        int64_t submit = 0, ack = 0, t = 0;
        delays(submit, ack);
        if (!same_add(clock_.exch_us, ack, t)) return clock_.exch_us;
        return t;
    }

    int find_tag(uint64_t tag) const noexcept {
        for (int i = 0; i < Slots; ++i) {
            if (live_[i].used && live_[i].tag == tag) return i;
        }
        return -1;
    }

    int alloc_slot() noexcept {
        for (int i = 0; i < Slots; ++i) {
            if (!live_[i].used) return i;
        }
        return -1;
    }

    int orders_in_window() const noexcept {
        int n = 0;
        for (int i = 0; i < win_n_; ++i) {
            if (clock_.local_us >= win_[i] && clock_.local_us - win_[i] <= 1000000) ++n;
        }
        return n;
    }

    void note_order_time() noexcept {
        if (win_n_ == 64) {
            int w = 0;
            for (int i = 0; i < 64; ++i) {
                if (clock_.local_us >= win_[i] && clock_.local_us - win_[i] <= 1000000) win_[w++] = win_[i];
            }
            win_n_ = w;
        }
        if (win_n_ < 64) win_[win_n_++] = clock_.local_us;
    }

    int64_t cap_part(int64_t shown) const noexcept {
        if (shown <= 0) return 0;
        if (cfg_.max_part_ppm >= 1000000) return shown;
        if (cfg_.max_part_ppm <= 0) return 0;
        if (shown > INT64_MAX / cfg_.max_part_ppm) return shown;
        return shown * cfg_.max_part_ppm / 1000000;
    }

    int64_t hit_px(bool buy, int64_t level, int64_t limit) const noexcept {
        if (cfg_.slip_ticks <= 0 || cfg_.tick <= 0 || level <= 0) return level;
        const int64_t slip = same_scale(cfg_.tick, cfg_.slip_ticks);
        if (buy) {
            int64_t px = level;
            if (level <= INT64_MAX - slip) px = level + slip;
            if (px > limit) px = limit;
            return px > 0 ? px : level;
        }
        int64_t px = level > slip ? level - slip : limit;
        if (px < limit) px = limit;
        return px > 0 ? px : limit;
    }

    int64_t fee_of(int64_t px, int64_t qty) const noexcept {
        if (px <= 0 || qty <= 0) return -1;
        int64_t notional = 0;
        if (!same_mul(px, qty, notional)) return -1;
        int64_t fee = 0;
        if (cfg_.fee_ppm > 0) {
            if (notional > INT64_MAX / cfg_.fee_ppm) return -1;
            fee = (notional * cfg_.fee_ppm + 999999) / 1000000;
        }
        if (fee < cfg_.min_fee) fee = cfg_.min_fee;
        return fee;
    }

    int64_t mark_of(uint32_t name) const noexcept {
        const typename Books::Slot* s = books_.find(name);
        if (!s) return 0;
        if (s->last_px > 0) return s->last_px;
        int64_t bid = 0, bq = 0, ask = 0, aq = 0;
        Books::touch(*s, bid, bq, ask, aq);
        if (bid > 0 && ask > 0) return (bid + ask) / 2;
        return bid > 0 ? bid : ask;
    }

    uint16_t why_rms(RmsCode c) const noexcept {
        switch (c) {
            case RmsCode::Ok: return static_cast<uint16_t>(Why::None);
            case RmsCode::Qty:
            case RmsCode::Lot:
            case RmsCode::Tick: return static_cast<uint16_t>(Why::Qty);
            case RmsCode::Notional: return static_cast<uint16_t>(Why::Notional);
            case RmsCode::Rate: return static_cast<uint16_t>(Why::Rate);
            case RmsCode::Halted: return static_cast<uint16_t>(Why::Closed);
            case RmsCode::OpenOrders: return static_cast<uint16_t>(Why::Full);
            default: return static_cast<uint16_t>(Why::Band);
        }
    }

    uint16_t why_pre(PreCode c) const noexcept {
        switch (c) {
            case PreCode::Ok: return static_cast<uint16_t>(Why::None);
            case PreCode::Notional: return static_cast<uint16_t>(Why::Notional);
            case PreCode::SelfTrade: return static_cast<uint16_t>(Why::Wash);
            case PreCode::Halted: return static_cast<uint16_t>(Why::Closed);
            case PreCode::ActiveFull: return static_cast<uint16_t>(Why::Full);
            case PreCode::BadInput: return static_cast<uint16_t>(Why::Qty);
            default: return static_cast<uint16_t>(Why::Rate);
        }
    }

    bool push_report(const Report& r, int64_t ready) noexcept {
        if (rep_n_ >= kReps) return false;
        rep_[rep_n_].r = r;
        rep_[rep_n_].ready = ready;
        ++rep_n_;
        return true;
    }

    bool emit(const Live& o, int64_t px, int64_t qty, int64_t left, Phase phase, Why why, int64_t ready) noexcept {
        if (ready < back_tail_) ready = back_tail_;
        Report r{};
        r.tag = o.tag;
        r.name = o.name;
        r.px = px;
        r.qty = qty;
        r.left = left;
        r.stamp_us = ready;
        r.why = static_cast<uint16_t>(why);
        r.phase = static_cast<uint8_t>(phase);
        r.side = o.side;
        r.biz = o.biz;
        if (!push_report(r, ready)) return false;
        back_tail_ = ready;
        return true;
    }

    bool deny(const Intent& in, uint16_t why) noexcept {
        ++rejects_;
        Report r{};
        r.tag = in.tag;
        r.name = in.name;
        r.px = in.px;
        r.qty = 0;
        r.left = in.qty;
        r.stamp_us = clock_.local_us;
        r.why = why;
        r.phase = static_cast<uint8_t>(Phase::Denied);
        r.side = in.side;
        r.biz = in.biz;
        return push_report(r, clock_.local_us);
    }

    bool deliver() noexcept {
        for (;;) {
            Report due[32];
            int nd = 0;
            int w = 0;
            bool more = false;
            const int n = rep_n_;
            for (int i = 0; i < n; ++i) {
                if (rep_[i].ready <= clock_.local_us) {
                    if (nd < 32) due[nd++] = rep_[i].r;
                    else {
                        more = true;
                        rep_[w++] = rep_[i];
                    }
                } else {
                    rep_[w++] = rep_[i];
                }
            }
            rep_n_ = w;
            for (int i = 0; i < nd; ++i) {
                if (strat_) strat_->on_report(due[i]);
            }
            if (!more) break;
        }
        return true;
    }

    bool insert(const Intent& in) noexcept {
        if (order_precheck(in, 0) != Why::None) return false;
        if (in.act != static_cast<uint8_t>(Act::Enter)) return false;
        if (in.px <= 0 || in.name == 0 || in.acct == 0) return false;
        if (find_tag(in.tag) >= 0 || oms_.find_local(in.tag)) return false;
        uint8_t style = in.style;
        if (style == 0) style = static_cast<uint8_t>(Style::Day);
        if (style < static_cast<uint8_t>(Style::Day) || style > static_cast<uint8_t>(Style::Gtc)) {
            return deny(in, static_cast<uint16_t>(Why::Mode));
        }

        int64_t notional = 0;
        if (!same_mul(in.px, in.qty, notional)) return deny(in, static_cast<uint16_t>(Why::Notional));

        RmsReq req{};
        req.acct = in.acct;
        req.name = in.name;
        req.side = in.side;
        req.biz = in.biz;
        req.off = static_cast<uint8_t>(in.off);
        req.px = in.px;
        req.qty = in.qty;
        req.last_px = mark_of(in.name);
        req.daily_notional = daily_;
        req.orders_in_window = orders_in_window();
        req.live_orders = oms_.active();
        req.free_cash = cash_;
        req.pos = pms_.find(in.acct, in.name);
        req.allow_short = cfg_.allow_short != 0;
        if (cfg_.t_plus_1) req.sellable = req.pos ? req.pos->long_yday : 0;
        else req.sellable = -1;
        const RmsCode rc = rms_.check(req);
        if (rc != RmsCode::Ok) return deny(in, why_rms(rc));

        const bool may_rest = style == static_cast<uint8_t>(Style::Day) || style == static_cast<uint8_t>(Style::Gtc) ||
                              style == static_cast<uint8_t>(Style::Passive);
        PreReq pr{};
        pr.acct = in.acct;
        pr.name = in.name;
        pr.side = in.side;
        pr.is_open = static_cast<uint8_t>(in.off) == 0 ? 1 : 0;
        pr.rest = may_rest ? 1 : 0;
        pr.px = in.px;
        pr.qty = in.qty;
        pr.now_us = clock_.local_us;
        const PreCode pc = pre_.check(pr);
        if (pc != PreCode::Ok) return deny(in, why_pre(pc));

        OmsOrder draft{};
        draft.local = in.tag;
        draft.client = in.tag;
        draft.name = in.name;
        draft.acct = in.acct;
        draft.px = in.px;
        draft.qty = in.qty;
        draft.side = in.side;
        draft.phase = static_cast<uint8_t>(Phase::Staged);
        draft.created_us = clock_.local_us;
        draft.updated_us = clock_.local_us;
        if (!oms_.submit(draft)) return deny(in, static_cast<uint16_t>(Why::Full));
        const int sl = alloc_slot();
        if (sl < 0) {
            (void)oms_.reject(in.tag, clock_.local_us);
            return deny(in, static_cast<uint16_t>(Why::Full));
        }
        if (!pre_.on_submit(pr, in.tag)) {
            (void)oms_.reject(in.tag, clock_.local_us);
            return deny(in, static_cast<uint16_t>(Why::Full));
        }

        int64_t submit = 0, ack = 0, ready_exch = 0, ready_local = 0;
        delays(submit, ack);
        // Outbound delay is added to the local send time. Both clocks share one timeline.
        if (!same_add(clock_.local_us, submit, ready_exch)) {
            (void)oms_.reject(in.tag, clock_.local_us);
            pre_.on_done(in.tag);
            return deny(in, static_cast<uint16_t>(Why::Stamp));
        }
        if (ready_exch < out_tail_) ready_exch = out_tail_;
        if (!same_add(ready_exch, ack, ready_local)) {
            (void)oms_.reject(in.tag, clock_.local_us);
            pre_.on_done(in.tag);
            return deny(in, static_cast<uint16_t>(Why::Stamp));
        }
        if (ready_local < back_tail_) ready_local = back_tail_;
        int64_t next_daily = 0;
        if (!same_add(daily_, notional, next_daily)) {
            (void)oms_.reject(in.tag, clock_.local_us);
            pre_.on_done(in.tag);
            return deny(in, static_cast<uint16_t>(Why::Notional));
        }
        daily_ = next_daily;
        note_order_time();
        out_tail_ = ready_exch;
        back_tail_ = ready_local;

        Live& o = live_[sl];
        o = Live{};
        o.tag = in.tag;
        o.name = in.name;
        o.acct = in.acct;
        o.px = in.px;
        o.qty = in.qty;
        o.leaves = in.qty;
        o.born_exch = clock_.exch_us;
        o.born_local = clock_.local_us;
        o.exch_ready = ready_exch;
        o.ack_local = ready_local;
        o.side = in.side;
        o.style = style;
        o.off = static_cast<uint8_t>(in.off);
        o.biz = in.biz;
        o.used = 1;
        ++orders_;
        return true;
    }

    bool cancel(uint64_t tag, uint32_t name, uint32_t acct, int64_t stamp) noexcept {
        if (tag == 0 || name == 0 || stamp == 0) return false;
        const int i = find_tag(tag);
        if (i < 0) return false;
        Live& o = live_[i];
        if (o.name != name || o.acct != acct || o.pull) return false;
        int64_t submit = 0, ack = 0, pull_exch = 0, pull_local = 0;
        delays(submit, ack);
        if (!same_add(clock_.local_us, submit, pull_exch)) return false;
        if (pull_exch < out_tail_) pull_exch = out_tail_;
        if (!same_add(pull_exch, ack, pull_local)) return false;
        if (pull_local < back_tail_) pull_local = back_tail_;
        out_tail_ = pull_exch;
        back_tail_ = pull_local;
        o.pull = 1;
        o.pull_exch = pull_exch;
        o.pull_local = pull_local;
        return true;
    }

    bool reach(Live& o, int64_t ready) noexcept {
        if (o.acked) return true;
        if (!oms_.ack(o.tag, o.tag, 0, clock_.local_us)) return false;
        o.acked = 1;
        o.admitted = 1;
        if (o.ack_sent) return true;
        o.ack_sent = 1;
        return emit(o, o.px, 0, o.leaves, Phase::Working, Why::None, ready);
    }

    bool expire_order(Live& o, int64_t ready, Why why) noexcept {
        if (!o.acked) {
            if (!oms_.ack(o.tag, o.tag, 0, clock_.local_us)) return false;
            o.acked = 1;
        }
        if (!oms_.expire(o.tag, clock_.local_us)) return false;
        if (!emit(o, o.px, 0, o.leaves, Phase::Expired, why, ready)) return false;
        pre_.on_done(o.tag);
        o = Live{};
        return true;
    }

    bool finish_pull(Live& o) noexcept {
        const int64_t ready = o.pull_local;
        const bool was_acked = o.acked != 0;
        bool ok = false;
        if (!was_acked) ok = oms_.pull_staged(o.tag, clock_.local_us);
        else ok = oms_.cancel(o.tag, clock_.local_us) && oms_.confirm_cancel(o.tag, clock_.local_us);
        if (!ok) return false;
        pre_.on_cancel(o.acct, 0, o.px, o.leaves, clock_.local_us);
        if (!emit(o, o.px, 0, o.leaves, Phase::Cancelled, Why::None, ready)) return false;
        pre_.on_done(o.tag);
        o = Live{};
        return true;
    }

    bool cash_take(bool buy, int64_t notional, int64_t fee) noexcept {
        if (buy) {
            int64_t cost = 0;
            if (!same_add(notional, fee, cost) || cash_ < cost) return false;
            cash_ -= cost;
            return true;
        }
        int64_t next = 0;
        if (!same_add(cash_, notional, next) || next < fee) return false;
        cash_ = next - fee;
        return true;
    }

    bool do_fill(Live& o, int64_t px, int64_t qty, int64_t ready) noexcept {
        if (qty <= 0 || qty > o.leaves || px <= 0) return false;
        const int64_t fee = fee_of(px, qty);
        int64_t notional = 0;
        if (fee < 0 || !same_mul(px, qty, notional)) return false;
        const bool buy = o.side == static_cast<uint8_t>(Side::Buy);
        if (buy) {
            int64_t cost = 0;
            if (!same_add(notional, fee, cost) || cash_ < cost) return false;
        } else {
            int64_t next = 0;
            if (!same_add(cash_, notional, next) || next < fee) return false;
        }

        const PmsPos* pos = pms_.find(o.acct, o.name);
        int64_t close = 0, yday = 0;
        if (o.side == static_cast<uint8_t>(Side::Buy) && pos && pos->short_qty > 0) {
            close = qty < pos->short_qty ? qty : pos->short_qty;
            yday = pos->short_yday < close ? pos->short_yday : close;
        } else if (o.side == static_cast<uint8_t>(Side::Sell) && pos && pos->long_qty > 0) {
            close = qty < pos->long_qty ? qty : pos->long_qty;
            yday = pos->long_yday < close ? pos->long_yday : close;
        }
        OmsFill of{};
        if (!oms_.fill(o.tag, ++fill_id_, qty, px, clock_.local_us, of)) return false;
        PmsFill pf{};
        pf.acct = o.acct;
        pf.name = o.name;
        pf.side = o.side;
        pf.qty = qty;
        pf.px = px;
        pf.fee = fee;
        pf.close_qty = close;
        pf.close_yday = yday;
        if (!pms_.apply(pf)) return false;
        if (!cash_take(buy, notional, fee)) return false;
        o.leaves = of.leaves;
        ++fills_;
        fill_qty_ += qty;
        const Phase phase = o.leaves == 0 ? Phase::Filled : Phase::Partial;
        if (!emit(o, px, qty, o.leaves, phase, Why::None, ready)) return false;
        if (o.leaves == 0) {
            pre_.on_done(o.tag);
            o = Live{};
        }
        return true;
    }

    bool price_cross(bool buy, int64_t level, int64_t limit) const noexcept {
        if (level <= 0) return false;
        return buy ? level <= limit : level >= limit;
    }

    void plan(const Live& o, const typename Books::Slot& s, Lot* lots, int cap, int& n, int64_t& got, bool& rest,
              bool& drop) const noexcept {
        n = 0;
        got = 0;
        rest = false;
        drop = false;
        const bool buy = o.side == static_cast<uint8_t>(Side::Buy);
        int64_t bid = 0, bq = 0, ask = 0, aq = 0;
        Books::touch(s, bid, bq, ask, aq);
        const bool cross = buy ? (ask > 0 && o.px >= ask) : (bid > 0 && o.px <= bid);
        const uint8_t st = o.style;
        const bool ioc = st == static_cast<uint8_t>(Style::Immediate) || st == static_cast<uint8_t>(Style::All) ||
                         st == static_cast<uint8_t>(Style::BestFive);
        if (!cross) {
            if (ioc) drop = true;
            else rest = true;
            return;
        }
        if (st == static_cast<uint8_t>(Style::Passive)) {
            drop = true;
            return;
        }

        BookLevelView lv[16];
        int nd = 0;
        const uint8_t opp = buy ? 2 : 1;
        if (s.l3) nd = s.book.depth(opp, lv, 16);
        if (nd == 0 && !s.l3) {
            const int64_t px = buy ? ask : bid;
            const int64_t q = buy ? aq : bq;
            if (px > 0 && q > 0) {
                lv[0].px = px;
                lv[0].qty = q;
                nd = 1;
            }
        }
        int limit_n = nd;
        if ((st == static_cast<uint8_t>(Style::BestFive) || st == static_cast<uint8_t>(Style::BestFiveRest)) &&
            limit_n > 5)
            limit_n = 5;

        if (cfg_.fill == FillMode::Instant) {
            const int64_t px = buy ? ask : bid;
            int64_t shown = buy ? aq : bq;
            if (shown <= 0) shown = o.leaves;
            int64_t q = o.leaves;
            const int64_t room = cap_part(shown);
            if (q > room) q = room;
            if (q > 0 && cap > 0) {
                lots[0].px = hit_px(buy, px, o.px);
                lots[0].qty = q;
                n = 1;
                got = q;
            }
            if ((st == static_cast<uint8_t>(Style::Day) || st == static_cast<uint8_t>(Style::Gtc) ||
                 st == static_cast<uint8_t>(Style::BestFiveRest)) &&
                got < o.leaves)
                rest = true;
            return;
        }

        if (st == static_cast<uint8_t>(Style::All)) {
            int64_t sum = 0;
            for (int i = 0; i < limit_n; ++i) {
                if (!price_cross(buy, lv[i].px, o.px)) break;
                const int64_t avail = cap_part(lv[i].qty);
                if (sum > INT64_MAX - avail) {
                    sum = INT64_MAX;
                    break;
                }
                sum += avail;
            }
            if (sum < o.leaves) {
                drop = true;
                return;
            }
        }

        int64_t left = o.leaves;
        for (int i = 0; i < limit_n && left > 0 && n < cap; ++i) {
            if (!price_cross(buy, lv[i].px, o.px)) break;
            int64_t avail = cap_part(lv[i].qty);
            if (avail <= 0) continue;
            if (avail > left) avail = left;
            lots[n].px = hit_px(buy, lv[i].px, o.px);
            lots[n].qty = avail;
            ++n;
            got += avail;
            left -= avail;
        }
        if ((st == static_cast<uint8_t>(Style::Day) || st == static_cast<uint8_t>(Style::Gtc) ||
             st == static_cast<uint8_t>(Style::BestFiveRest)) &&
            left > 0)
            rest = true;
    }

    bool rest_order(Live& o) noexcept {
        const typename Books::Slot* s = books_.find(o.name);
        int64_t ahead = 0;
        if (s && !s->dirty) ahead = s->book.qty_at(o.side, o.px);
        if (ahead < 0) ahead = 0;
        o.ahead = ahead;
        o.admitted = 1;
        return true;
    }

    bool admit(Live& o) noexcept {
        const typename Books::Slot* s = books_.find(o.name);
        if (!s || s->dirty) return expire_order(o, o.ack_local, Why::Book);
        Lot lots[16];
        int n = 0;
        int64_t got = 0;
        bool rest = false, drop = false;
        plan(o, *s, lots, 16, n, got, rest, drop);
        if (drop && got == 0) return expire_order(o, o.ack_local, Why::None);
        if (!reach(o, o.ack_local)) return false;
        for (int i = 0; i < n; ++i) {
            if (!o.used) return true;
            if (!do_fill(o, lots[i].px, lots[i].qty, o.ack_local)) return false;
        }
        if (!o.used) return true;
        if (rest) return rest_order(o);
        if (o.leaves > 0) return expire_order(o, o.ack_local, Why::None);
        return true;
    }

    int used_orders() const noexcept {
        int n = 0;
        for (int i = 0; i < Slots; ++i) n += live_[i].used ? 1 : 0;
        return n;
    }

    // A pull that reaches the exchange at or before the order does cancels it
    // in release_pulls. A later pull still lets the order rest first.
    bool release_pulls() noexcept {
        for (int i = 0; i < Slots; ++i) {
            Live& o = live_[i];
            if (!o.used || !o.pull || o.pull_exch > lane_exch_) continue;
            if (!o.admitted && o.pull_exch > o.exch_ready) continue;
            if (!finish_pull(o)) return false;
        }
        return true;
    }

    bool release_orders() noexcept {
        for (int i = 0; i < Slots; ++i) {
            Live& o = live_[i];
            if (!o.used || o.admitted || o.exch_ready > lane_exch_) continue;
            if (o.pull && o.pull_exch <= o.exch_ready) continue;
            if (!admit(o)) return false;
        }
        return true;
    }

    bool pump() noexcept {
        for (int pass = 0; pass < 8; ++pass) {
            const int before_rep = rep_n_;
            const int before_used = used_orders();
            if (!deliver()) return false;
            if (!release_pulls()) return false;
            if (!release_orders()) return false;
            if (!deliver()) return false;
            if (rep_n_ == before_rep && used_orders() == before_used) break;
        }
        return true;
    }

    void cap_ahead(uint32_t name) noexcept {
        const typename Books::Slot* s = books_.find(name);
        if (!s || s->dirty) return;
        for (int i = 0; i < Slots; ++i) {
            Live& o = live_[i];
            if (!o.used || !o.admitted || o.name != name || o.leaves <= 0) continue;
            const int64_t now = s->book.qty_at(o.side, o.px);
            if (o.ahead > now) o.ahead = now < 0 ? 0 : now;
        }
    }

    bool on_hit(uint32_t name, uint8_t passive, int64_t px, int64_t qty, bool allow_through) noexcept {
        if (qty <= 0 || px <= 0) return true;
        int ix[Slots];
        int n = 0;
        for (int i = 0; i < Slots; ++i) {
            const Live& o = live_[i];
            if (!o.used || !o.admitted || o.name != name || o.side != passive || o.leaves <= 0) continue;
            const bool exact = o.px == px;
            const bool through = allow_through && (passive == 1 ? o.px > px : o.px < px);
            if (!exact && !through) continue;
            ix[n++] = i;
        }
        for (int a = 1; a < n; ++a) {
            const int v = ix[a];
            int b = a;
            while (b > 0) {
                const Live& x = live_[v];
                const Live& y = live_[ix[b - 1]];
                const bool less = x.born_exch < y.born_exch ||
                                  (x.born_exch == y.born_exch && x.born_local < y.born_local) ||
                                  (x.born_exch == y.born_exch && x.born_local == y.born_local && v < ix[b - 1]);
                if (!less) break;
                ix[b] = ix[b - 1];
                --b;
            }
            ix[b] = v;
        }
        int64_t left = qty;
        const int64_t room = cap_part(qty);
        int64_t taken = 0;
        const int64_t ready = match_resp();
        for (int k = 0; k < n; ++k) {
            Live& o = live_[ix[k]];
            if (!o.used) continue;
            const bool through = allow_through && (passive == 1 ? o.px > px : o.px < px);
            if (through) {
                const int64_t fpx = passive == 1 ? (px < o.px ? px : o.px) : (px > o.px ? px : o.px);
                if (!do_fill(o, fpx, o.leaves, ready)) return false;
                continue;
            }
            if (left <= 0) continue;
            int64_t consume = o.ahead > 0 ? o.ahead : 0;
            if (consume > left) consume = left;
            o.ahead -= consume;
            left -= consume;
            if (left <= 0 || o.leaves <= 0 || taken >= room) continue;
            int64_t want = o.leaves < left ? o.leaves : left;
            if (want > room - taken) want = room - taken;
            if (want <= 0) continue;
            if (!do_fill(o, o.px, want, ready)) return false;
            taken += want;
            left -= want;
            if (live_[ix[k]].used) live_[ix[k]].ahead = 0;
        }
        return true;
    }

    void resync(uint32_t name) noexcept {
        for (int i = 0; i < Slots; ++i) {
            Live& o = live_[i];
            if (!o.used || !o.admitted || o.name != name) continue;
            int64_t ahead = books_.qty_at(name, o.side, o.px);
            if (ahead < 0) ahead = 0;
            o.ahead = ahead;
        }
    }

    bool take_snap(const SameEvent& ev) noexcept {
        if (ev.name == 0 || ev.id == 0 || ev.px <= 0 || ev.qty <= 0) return false;
        if (snap_n_ > 0 && snap_name_ != ev.name) snap_n_ = 0;
        if (snap_n_ >= BookOrders) {
            snap_n_ = 0;
            return false;
        }
        snap_name_ = ev.name;
        if (ev.seq != 0) snap_seq_ = ev.seq;
        if (ev.aux > 0) snap_tick_ = ev.aux;
        BookSnapRow& row = snap_[snap_n_++];
        row = BookSnapRow{};
        row.id = ev.id;
        row.px = ev.px;
        row.qty = ev.qty;
        row.side = ev.side;
        if (!ev.last) return true;
        const bool ok = books_.load_snap(snap_name_, snap_, snap_n_, snap_tick_, snap_seq_);
        const uint32_t name = snap_name_;
        snap_n_ = 0;
        snap_tick_ = 0;
        snap_seq_ = 0;
        if (ok) resync(name);
        return ok;
    }

    bool apply_exch(const SameEvent& ev) noexcept {
        const uint8_t kind = ev.kind;
        if (kind == static_cast<uint8_t>(SameKind::Mbo)) {
            const MboNote m = same_as_mbo(ev);
            const bool applied = books_.apply(m);
            if (applied && m.act == static_cast<uint8_t>(BookAct::Trade)) {
                if (!on_hit(m.name, m.side, m.px, m.qty, true)) return false;
            }
            if (applied) cap_ahead(m.name);
            return true;
        }
        if (kind == static_cast<uint8_t>(SameKind::Quote)) {
            const Quote q = same_as_quote(ev);
            if (!books_.quote(q)) return false;
            if (cfg_.fill == FillMode::Instant) {
                int64_t bid = 0, bq = 0, ask = 0, aq = 0;
                (void)books_.top(q.name, &bid, &bq, &ask, &aq);
                if (!cross_instant(q.name, bid, ask)) return false;
            }
            return true;
        }
        if (kind == static_cast<uint8_t>(SameKind::Print)) {
            const TapePrint p = same_as_print(ev);
            if (p.aggressor == 1) {
                if (!on_hit(p.name, 2, p.px, p.qty, true)) return false;
            } else if (p.aggressor == 2) {
                if (!on_hit(p.name, 1, p.px, p.qty, true)) return false;
            } else {
                if (!on_hit(p.name, 1, p.px, p.qty, false)) return false;
                if (!on_hit(p.name, 2, p.px, p.qty, false)) return false;
            }
            cap_ahead(p.name);
            return true;
        }
        if (kind == static_cast<uint8_t>(SameKind::Snap)) {
            (void)take_snap(ev);
            return true;
        }
        return kind == static_cast<uint8_t>(SameKind::Timer);
    }

    void tell(const SameEvent& ev) noexcept {
        if (!strat_) return;
        const uint8_t kind = ev.kind;
        if (kind == static_cast<uint8_t>(SameKind::Mbo)) {
            const MboNote m = same_as_mbo(ev);
            strat_->on_mbo(m);
            strat_->on_book(m.name);
        } else if (kind == static_cast<uint8_t>(SameKind::Quote)) {
            const Quote q = same_as_quote(ev);
            strat_->on_quote(q);
            strat_->on_book(q.name);
        } else if (kind == static_cast<uint8_t>(SameKind::Print)) {
            const TapePrint p = same_as_print(ev);
            strat_->on_print(p);
            strat_->on_book(p.name);
        } else if (kind == static_cast<uint8_t>(SameKind::Snap)) {
            if (ev.last) strat_->on_book(ev.name);
        } else if (kind == static_cast<uint8_t>(SameKind::Timer)) {
            strat_->on_timer(ev.local_us);
        }
    }

    // Exchange work (book, orders that have arrived) runs at exch time.
    // The strategy and its reports run at local time. An order sent on the
    // callback is admitted only after that event, unless its arrival time is
    // already due — fast backtest arrival is the send time, so it rests in
    // the end release and cannot trade the event that caused it.
    bool step(const SameEvent& ev) noexcept {
        const uint8_t kind = ev.kind;
        if (kind < static_cast<uint8_t>(SameKind::Mbo) || kind > static_cast<uint8_t>(SameKind::Timer)) return false;
        if (ev.exch_us < 0 || ev.local_us < ev.exch_us) return false;
        if (seen_ && (ev.exch_us < clock_.exch_us || ev.local_us < clock_.local_us)) return false;
        seen_ = 1;
        clock_.follow(ev.exch_us, ev.local_us);
        feed_us_ = ev.local_us - ev.exch_us;

        lane_exch_ = ev.exch_us;
        if (!release_pulls() || !release_orders()) return false;
        if (!apply_exch(ev)) return false;
        if (ev.local_us > lane_exch_) lane_exch_ = ev.local_us;
        if (!release_pulls() || !release_orders()) return false;
        if (!deliver()) return false;
        tell(ev);
        if (!release_pulls() || !release_orders()) return false;
        return deliver();
    }

    bool cross_instant(uint32_t name, int64_t bid, int64_t ask) noexcept {
        const int64_t ready = match_resp();
        for (int i = 0; i < Slots; ++i) {
            Live& o = live_[i];
            if (!o.used || !o.admitted || o.name != name || o.leaves <= 0) continue;
            const bool buy = o.side == static_cast<uint8_t>(Side::Buy);
            if (buy) {
                if (ask <= 0 || ask > o.px) continue;
                if (!do_fill(o, hit_px(true, ask, o.px), o.leaves, ready)) return false;
            } else {
                if (bid <= 0 || bid < o.px) continue;
                if (!do_fill(o, hit_px(false, bid, o.px), o.leaves, ready)) return false;
            }
        }
        return true;
    }

    SameCfg cfg_{};
    RunClock clock_{};
    Books books_{};
    Oms<Slots> oms_{};
    Pms<Slots> pms_{};
    Rms rms_{};
    PreTradeGuard pre_{};
    SameStrategy* strat_{nullptr};
    Live live_[Slots]{};
    Queued rep_[kReps]{};
    int rep_n_{0};
    BookSnapRow snap_[BookOrders]{};
    int snap_n_{0};
    uint32_t snap_name_{0};
    uint64_t snap_seq_{0};
    int64_t snap_tick_{0};
    int64_t cash_{0};
    int64_t daily_{0};
    int64_t feed_us_{0};
    int64_t lane_exch_{0};
    int64_t out_tail_{0};
    int64_t back_tail_{0};
    uint8_t seen_{0};
    int64_t orders_{0};
    int64_t rejects_{0};
    int64_t fills_{0};
    int64_t fill_qty_{0};
    uint64_t fill_id_{0};
    int64_t win_[64]{};
    int win_n_{0};
};

// Live and paper host. The same strategy object binds here: MboNote still
// updates the strategy-local book, and insert_order publishes on the desk ring.
template <int Names = 4, int Ticks = 1024, int BookOrders = 512, int Levels = 128>
class SameEngine : public StratEngine {
public:
    using Books = SameBooks<Names, Ticks, BookOrders, Levels>;

    void bind(SameStrategy& s) noexcept {
        strat_ = &s;
        s.clock = &clock_;
        s.host = this;
        s.insert_fn = &insert_thunk;
        s.cancel_fn = &cancel_thunk;
        s.top_fn = &top_thunk;
        s.qty_fn = &qty_thunk;
        s.ok_fn = &ok_thunk;
        s.net_fn = nullptr;
        s.cash_fn = nullptr;
    }

    const typename Books::Book* book(uint32_t name) const noexcept { return books_.book(name); }
    bool ok(uint32_t name) const noexcept { return books_.ok(name); }
    bool load_snap(uint32_t name, const BookSnapRow* rows, int n, int64_t tick, uint64_t seq) noexcept {
        return books_.load_snap(name, rows, n, tick, seq);
    }
    void replay_mbo(const MboNote& m) noexcept { on_mbo(m); }
    void replay_quote(const Quote& q) noexcept { on_quote(q); }
    void replay_signal(const SigNote& s) noexcept { on_signal(s); }
    const RunClock& clock() const noexcept { return clock_; }

    // Multi-process consoles give each strategy seat its own intent ring, so
    // several strategy processes never share one writer. Seat < 0 publishes
    // on the single desk intent ring.
    void set_seat(int seat) noexcept { seat_ = seat; }

    void replay_report(const Report& r) noexcept { on_report(r); }

protected:
    void on_mbo(const MboNote& m) override {
        const int64_t wall = get_time_now();
        const int64_t local = wall > 0 ? wall : m.stamp_us;
        const int64_t exch = m.stamp_us > 0 ? m.stamp_us : local;
        clock_.follow(exch, local);
        (void)books_.apply(m);
        if (!strat_) return;
        strat_->on_mbo(m);
        strat_->on_book(m.name);
    }

    void on_quote(const Quote& q) override {
        const int64_t local = q.local_us > 0 ? q.local_us : get_time_now();
        const int64_t exch = q.exch_us > 0 ? q.exch_us : local;
        clock_.follow(exch, local);
        (void)books_.quote(q);
        if (!strat_) return;
        strat_->on_quote(q);
        strat_->on_book(q.name);
    }

    void on_print(const TapePrint& p) override {
        if (p.exch_us > 0) clock_.follow(p.exch_us, clock_.local_us > 0 ? clock_.local_us : p.exch_us);
        if (strat_) strat_->on_print(p);
    }

    void on_report(const Report& r) override {
        const int64_t wall = get_time_now();
        if (wall > 0) clock_.local_us = wall;
        else if (r.stamp_us > 0) clock_.local_us = r.stamp_us;
        if (strat_) strat_->on_report(r);
    }

    void on_signal(const SigNote& s) override {
        const int64_t wall = get_time_now();
        if (wall > 0) clock_.local_us = wall;
        else if (s.stamp_us > 0) clock_.local_us = s.stamp_us;
        if (strat_) strat_->on_signal(s);
    }

    void on_timer(uint64_t id, int64_t now_us) override {
        StratEngine::on_timer(id, now_us);
        if (now_us > 0) clock_.local_us = now_us;
        if (strat_) strat_->on_timer(now_us);
    }

private:
    bool stage_intent(const Intent& in) noexcept {
        if (!desk_) return false;
        if (seat_ >= 0 && seat_ < static_cast<int>(kMaxStrategySeats))
            return desk_->seat_intents[seat_].publish(in, 0);
        return desk_->intents.publish(in, intent_mask);
    }

    static bool insert_thunk(void* p, const Intent& in) noexcept {
        SameEngine* e = static_cast<SameEngine*>(p);
        if (order_precheck(in, e->id_base) != Why::None) return false;
        return e->stage_intent(in);
    }
    static bool cancel_thunk(void* p, uint64_t tag, uint32_t name, uint32_t acct, int64_t stamp) noexcept {
        if (tag == 0 || stamp == 0) return false;
        SameEngine* e = static_cast<SameEngine*>(p);
        Intent in{};
        in.tag = tag;
        in.name = name;
        in.acct = acct;
        in.stamp_us = stamp;
        in.act = static_cast<uint8_t>(Act::Pull);
        return e->stage_intent(in);
    }
    static bool top_thunk(void* p, uint32_t name, int64_t* bid, int64_t* bq, int64_t* ask, int64_t* aq) noexcept {
        return static_cast<SameEngine*>(p)->books_.top(name, bid, bq, ask, aq);
    }
    static int64_t qty_thunk(void* p, uint32_t name, uint8_t side, int64_t px) noexcept {
        return static_cast<SameEngine*>(p)->books_.qty_at(name, side, px);
    }
    static bool ok_thunk(void* p, uint32_t name) noexcept { return static_cast<SameEngine*>(p)->books_.ok(name); }

    Books books_{};
    RunClock clock_{};
    SameStrategy* strat_{nullptr};
    int seat_{-1};
};

}  // namespace pitlane
