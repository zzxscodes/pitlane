// C ABI implementation over the cold-path study tools. Kept deliberately thin:
// no exceptions, no RTTI; heap use is confined to pl_tape_open and pl_backtest.
// Every entry point validates its arguments and turns any failure into 0 / NULL.

#include "pitlane/capi/pitlane_c.h"

#include "pitlane/study/backtest.hpp"
#include "pitlane/study/block_tape.hpp"
#include "pitlane/desk/region.hpp"
#include "pitlane/desk/runtime.hpp"
#include "pitlane/desk/types.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>
#include <vector>

#ifndef PITLANE_VERSION_STR
#define PITLANE_VERSION_STR "unknown"
#endif

struct pl_tape {
    pitlane::BlockTapeReader reader;
};

// One out-of-process strategy attachment. Cursors belong to the strategy side;
// no lock is needed because one strategy thread owns this handle.
struct pl_desk {
    pitlane::Desk* desk{nullptr};
    pitlane::MapInfo map{};
    uint32_t seat{0};
    pitlane::BroadcastRing<pitlane::QuoteLite, pitlane::kQuoteLiteCap>::Reader quote_reader{};
    pitlane::BroadcastRing<pitlane::Report, pitlane::kReportCap>::Reader report_reader{};
};

// Two single-producer/single-consumer rings, plus a strategy-side log ring.
// Each side owns one cursor: the engine writes events and reads commands, the
// strategy does the opposite. The log ring runs strategy -> engine.
struct pl_bridge {
    pl_event* events{nullptr};
    pl_cmd* cmds{nullptr};
    pl_log* logs{nullptr};
    uint32_t event_mask{0};
    uint32_t cmd_mask{0};
    uint32_t log_mask{0};
    alignas(64) std::atomic<uint32_t> ev_head{0};
    alignas(64) std::atomic<uint32_t> ev_tail{0};
    alignas(64) std::atomic<uint32_t> cmd_head{0};
    alignas(64) std::atomic<uint32_t> cmd_tail{0};
    alignas(64) std::atomic<uint32_t> log_head{0};
    alignas(64) std::atomic<uint32_t> log_tail{0};
    alignas(64) std::atomic<uint64_t> ev_lost{0};
    alignas(64) std::atomic<uint64_t> cmd_lost{0};
    alignas(64) std::atomic<uint64_t> log_lost{0};
};

namespace {

constexpr uint32_t kWriteChunk = 1024;
constexpr uint32_t kReadChunk = 512;
constexpr uint32_t kBacktestCap = 1u << 16;
constexpr uint32_t kDefaultEvents = 1u << 12;
constexpr uint32_t kDefaultCmds = 1u << 10;
constexpr uint32_t kMaxRing = 1u << 20;
constexpr uint32_t kLogCap = 1024;

int64_t mono_us() noexcept {
    timespec ts{};
    if (::clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return static_cast<int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

uint32_t ring_size(uint32_t want, uint32_t fallback) noexcept {
    uint32_t n = want ? want : fallback;
    if (n > kMaxRing) n = kMaxRing;
    uint32_t p = 1;
    while (p < n) p <<= 1;
    return p;
}

void copy_tick(const pl_tick& src, pitlane::TapeTick& dst) noexcept {
    dst.exch_us = src.exch_us;
    dst.local_us = src.local_us;
    dst.bid_px = src.bid_px;
    dst.ask_px = src.ask_px;
    dst.last_px = src.last_px;
    dst.bid_qty = src.bid_qty;
    dst.ask_qty = src.ask_qty;
    dst.last_qty = src.last_qty;
}

int pack_code_cmd(pl_cmd* cmd, const char* code, uint8_t kind) noexcept {
    if (!cmd || !code || !code[0]) return 0;
    char buf[32]{};
    const std::size_t len = std::strlen(code);
    if (len >= sizeof buf) return 0;
    std::memcpy(buf, code, len);
    std::memcpy(&cmd->px, buf, 8);
    std::memcpy(&cmd->qty, buf + 8, 8);
    std::memcpy(&cmd->a, buf + 16, 8);
    std::memcpy(&cmd->b, buf + 24, 8);
    cmd->kind = kind;
    cmd->name = 0;
    cmd->side = 0;
    cmd->status = 0;
    cmd->hedge = 0;
    return 1;
}

int unpack_code_cmd(const pl_cmd* cmd, uint8_t kind, char* out, uint32_t cap) noexcept {
    if (!cmd || !out || cap == 0 || cmd->kind != kind) return 0;
    char buf[32]{};
    std::memcpy(buf, &cmd->px, 8);
    std::memcpy(buf + 8, &cmd->qty, 8);
    std::memcpy(buf + 16, &cmd->a, 8);
    std::memcpy(buf + 24, &cmd->b, 8);
    buf[sizeof buf - 1] = 0;
    std::snprintf(out, cap, "%s", buf);
    return out[0] != 0 ? 1 : 0;
}

} // namespace

extern "C" {

pl_tape* pl_tape_open(const char* path) {
    if (!path || !path[0]) return nullptr;
    pl_tape* t = new (std::nothrow) pl_tape();
    if (!t) return nullptr;
    if (!t->reader.open(path)) {
        delete t;
        return nullptr;
    }
    return t;
}

void pl_tape_close(pl_tape* t) { delete t; }

int pl_tape_meta(const pl_tape* t, pl_meta* out) {
    if (!t || !out) return 0;
    pitlane::TapeMeta m{};
    if (!t->reader.meta(m)) return 0;
    out->versions = m.versions;
    out->blocks = m.blocks;
    out->symbol = m.symbol;
    out->rows = m.rows;
    out->bytes = m.bytes;
    out->first_ts = m.first_ts;
    out->last_ts = m.last_ts;
    return 1;
}

int pl_tape_rows(pl_tape* t, const pl_query* q, pl_tick* out, uint32_t cap, uint32_t* n) {
    if (n) *n = 0;
    if (!t || !q || !out || !n || cap == 0) return 0;
    const uint32_t total = (q->limit == 0 || q->limit > cap) ? cap : q->limit;
    pitlane::TapeTick buf[kReadChunk];
    uint32_t written = 0;
    // The reader exposes TapeTick; page through it in fixed chunks so the C
    // struct is written field by field and never aliased.
    while (written < total) {
        if (written > 0xffffffffu - q->offset) break;
        uint32_t want = total - written;
        if (want > kReadChunk) want = kReadChunk;
        uint32_t got = 0;
        if (!t->reader.rows(q->version, q->since_us, q->until_us, q->offset + written, want, q->cols, buf, want, got)) {
            return 0;
        }
        if (got == 0) break;
        for (uint32_t i = 0; i < got; ++i) {
            const pitlane::TapeTick& s = buf[i];
            out[written + i] = pl_tick{s.exch_us, s.local_us, s.bid_px, s.ask_px,
                                       s.last_px, s.bid_qty, s.ask_qty, s.last_qty};
        }
        written += got;
        if (got < want) break;
    }
    *n = written;
    return 1;
}

int pl_tape_describe(pl_tape* t, uint32_t version, pl_stats* out) {
    if (!t || !out) return 0;
    pitlane::TapeStats st{};
    if (!t->reader.describe(version, st)) return 0;
    out->version = st.version;
    out->pad = 0;
    out->rows = st.rows;
    for (uint32_t c = 0; c < PL_TAPE_COLUMNS; ++c) {
        out->min[c] = st.col[c].min;
        out->max[c] = st.col[c].max;
        out->last[c] = st.col[c].last;
        out->mean[c] = st.col[c].mean;
    }
    return 1;
}

int pl_tape_write(const char* path, uint32_t symbol, const pl_tick* ticks, uint32_t n) {
    if (!path || !path[0] || !ticks || n == 0) return 0;
    pitlane::BlockTapeWriter w;
    if (!w.open(path, symbol)) return 0;
    pitlane::TapeTick buf[kWriteChunk];
    uint32_t done = 0;
    while (done < n) {
        uint32_t take = n - done;
        if (take > kWriteChunk) take = kWriteChunk;
        for (uint32_t i = 0; i < take; ++i) copy_tick(ticks[done + i], buf[i]);
        if (!w.append(buf, static_cast<int>(take))) return 0;
        done += take;
    }
    return w.commit() ? 1 : 0;
}

int pl_backtest(const char* path, const pl_bt_cfg* cfg, pl_bt_metrics* out) {
    if (!path || !path[0] || !cfg || !out) return 0;
    pitlane::BlockTapeReader r;
    if (!r.open(path)) return 0;
    std::vector<pitlane::Quote> quotes(kBacktestCap);
    uint32_t n = 0;
    if (!r.load_quotes(0, quotes.data(), kBacktestCap, n) || n < 2) return 0;
    quotes.resize(n);

    pitlane::BtCfg bc{};
    bc.cash = cfg->cash;
    bc.qty = cfg->qty;
    bc.fee_ppm = cfg->fee_ppm;
    bc.min_fee = cfg->min_fee;
    bc.slip_ticks = cfg->slip_ticks;
    bc.tick = cfg->tick;
    bc.threshold_ppm = cfg->threshold_ppm;
    bc.cooldown_us = cfg->cooldown_us;
    bc.sign = cfg->sign;
    bc.kind = cfg->kind;
    bc.window = cfg->window;
    bc.stride = cfg->stride;

    pitlane::BtMetrics m{};
    pitlane::Backtester<1024> bt;
    if (!bt.run(quotes.data(), static_cast<int>(n), bc, m)) return 0;

    out->points = m.points;
    out->trades = m.trades;
    out->round_trips = m.round_trips;
    out->wins = m.wins;
    out->gross_pnl = m.gross_pnl;
    out->fees = m.fees;
    out->net_pnl = m.net_pnl;
    out->turnover = m.turnover;
    out->return_ppm = m.return_ppm;
    out->annual_ppm = m.annual_ppm;
    out->sharpe_ppm = m.sharpe_ppm;
    out->max_dd_ppm = m.max_dd_ppm;
    out->win_ppm = m.win_ppm;
    out->exposure_ppm = m.exposure_ppm;
    out->avg_trade_pnl = m.avg_trade_pnl;
    out->span_us = m.span_us;
    out->final_equity = m.final_equity;
    out->peak_equity = m.peak_equity;
    return 1;
}

pl_bridge* pl_bridge_open(uint32_t event_cap, uint32_t cmd_cap) {
    const uint32_t ne = ring_size(event_cap, kDefaultEvents);
    const uint32_t nc = ring_size(cmd_cap, kDefaultCmds);
    pl_bridge* b = new (std::nothrow) pl_bridge();
    if (!b) return nullptr;
    b->events = new (std::nothrow) pl_event[ne];
    b->cmds = new (std::nothrow) pl_cmd[nc];
    b->logs = new (std::nothrow) pl_log[kLogCap];
    if (!b->events || !b->cmds || !b->logs) {
        delete[] b->events;
        delete[] b->cmds;
        delete[] b->logs;
        delete b;
        return nullptr;
    }
    b->event_mask = ne - 1;
    b->cmd_mask = nc - 1;
    b->log_mask = kLogCap - 1;
    return b;
}

void pl_bridge_close(pl_bridge* b) {
    if (!b) return;
    delete[] b->events;
    delete[] b->cmds;
    delete[] b->logs;
    delete b;
}

int pl_bridge_post(pl_bridge* b, const pl_event* ev) {
    if (!b || !ev) return 0;
    const uint32_t head = b->ev_head.load(std::memory_order_relaxed);
    const uint32_t tail = b->ev_tail.load(std::memory_order_acquire);
    if (head - tail > b->event_mask) {
        b->ev_lost.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    b->events[head & b->event_mask] = *ev;
    b->ev_head.store(head + 1, std::memory_order_release);
    return 1;
}

int pl_bridge_poll(pl_bridge* b, pl_event* out, uint32_t cap, uint32_t* n) {
    if (n) *n = 0;
    if (!b || !out || !n) return 0;
    const uint32_t head = b->ev_head.load(std::memory_order_acquire);
    const uint32_t tail = b->ev_tail.load(std::memory_order_relaxed);
    uint32_t take = head - tail;
    if (take > cap) take = cap;
    for (uint32_t i = 0; i < take; ++i) out[i] = b->events[(tail + i) & b->event_mask];
    if (take) b->ev_tail.store(tail + take, std::memory_order_release);
    *n = take;
    return 1;
}

int pl_bridge_send(pl_bridge* b, const pl_cmd* cmd) {
    if (!b || !cmd) return 0;
    const uint32_t head = b->cmd_head.load(std::memory_order_relaxed);
    const uint32_t tail = b->cmd_tail.load(std::memory_order_acquire);
    if (head - tail > b->cmd_mask) {
        b->cmd_lost.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    b->cmds[head & b->cmd_mask] = *cmd;
    b->cmd_head.store(head + 1, std::memory_order_release);
    return 1;
}

int pl_bridge_take_cmd(pl_bridge* b, pl_cmd* out) {
    if (!b || !out) return 0;
    const uint32_t head = b->cmd_head.load(std::memory_order_acquire);
    const uint32_t tail = b->cmd_tail.load(std::memory_order_relaxed);
    if (head == tail) return 0;
    *out = b->cmds[tail & b->cmd_mask];
    b->cmd_tail.store(tail + 1, std::memory_order_release);
    return 1;
}

int pl_cmd_set_algo(pl_cmd* cmd, const pl_algo* plan) {
    if (!cmd || !plan) return 0;
    if (plan->total <= 0 || plan->horizon_us <= 0 || plan->slice_us <= 0 ||
        plan->slice_us > plan->horizon_us) {
        return 0;
    }
    if (plan->style > 1 || plan->curve_n > PL_ALGO_CURVE || plan->min_slice < 0 ||
        plan->min_slice > 0xffff) {
        return 0;
    }
    cmd->kind = PL_CMD_INSERT_ALGO;
    cmd->qty = plan->total;
    cmd->a = plan->horizon_us;
    cmd->b = plan->slice_us;
    cmd->status = plan->style;
    cmd->hedge = plan->curve_n;
    for (int i = 0; i < PL_ALGO_CURVE; ++i) cmd->pad[i] = plan->curve[i];
    cmd->pad[PL_ALGO_CURVE] = static_cast<uint8_t>(plan->min_slice & 0xff);
    cmd->pad[PL_ALGO_CURVE + 1] = static_cast<uint8_t>((plan->min_slice >> 8) & 0xff);
    return 1;
}

int pl_cmd_get_algo(const pl_cmd* cmd, pl_algo* out) {
    if (!cmd || !out || cmd->kind != PL_CMD_INSERT_ALGO) return 0;
    if (cmd->qty <= 0 || cmd->a <= 0 || cmd->b <= 0 || cmd->b > cmd->a) return 0;
    if (cmd->status > 1 || cmd->hedge > PL_ALGO_CURVE) return 0;
    out->total = cmd->qty;
    out->horizon_us = cmd->a;
    out->slice_us = cmd->b;
    out->min_slice = static_cast<int64_t>(cmd->pad[PL_ALGO_CURVE]) |
                     (static_cast<int64_t>(cmd->pad[PL_ALGO_CURVE + 1]) << 8);
    out->style = cmd->status;
    out->curve_n = cmd->hedge;
    out->pad[0] = 0;
    out->pad[1] = 0;
    for (int i = 0; i < PL_ALGO_CURVE; ++i) out->curve[i] = cmd->pad[i];
    return 1;
}

int pl_cmd_set_sub_code(pl_cmd* cmd, const char* code) {
    return pack_code_cmd(cmd, code, PL_CMD_SUBSCRIBE_CODE);
}

int pl_cmd_get_sub_code(const pl_cmd* cmd, char* out, uint32_t cap) {
    return unpack_code_cmd(cmd, PL_CMD_SUBSCRIBE_CODE, out, cap);
}

int pl_cmd_set_unsub_code(pl_cmd* cmd, const char* code) {
    return pack_code_cmd(cmd, code, PL_CMD_UNSUBSCRIBE_CODE);
}

int pl_cmd_get_unsub_code(const pl_cmd* cmd, char* out, uint32_t cap) {
    return unpack_code_cmd(cmd, PL_CMD_UNSUBSCRIBE_CODE, out, cap);
}

uint32_t pl_bridge_events_pending(const pl_bridge* b) {
    if (!b) return 0;
    return b->ev_head.load(std::memory_order_acquire) - b->ev_tail.load(std::memory_order_acquire);
}

uint32_t pl_bridge_cmds_pending(const pl_bridge* b) {
    if (!b) return 0;
    return b->cmd_head.load(std::memory_order_acquire) - b->cmd_tail.load(std::memory_order_acquire);
}

uint64_t pl_bridge_events_lost(const pl_bridge* b) {
    return b ? b->ev_lost.load(std::memory_order_relaxed) : 0;
}

uint64_t pl_bridge_cmds_lost(const pl_bridge* b) {
    return b ? b->cmd_lost.load(std::memory_order_relaxed) : 0;
}

int pl_bridge_log(pl_bridge* b, int32_t level, const char* text) {
    if (!b) return 0;
    const uint32_t head = b->log_head.load(std::memory_order_relaxed);
    const uint32_t tail = b->log_tail.load(std::memory_order_acquire);
    if (head - tail > b->log_mask) {
        b->log_lost.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    pl_log& slot = b->logs[head & b->log_mask];
    slot.stamp_us = mono_us();
    slot.seq = head;
    slot.level = level;
    int i = 0;
    if (text) {
        for (; text[i] && i + 1 < PL_LOG_TEXT; ++i) slot.text[i] = text[i];
    }
    slot.text[i] = 0;
    b->log_head.store(head + 1, std::memory_order_release);
    return 1;
}

uint32_t pl_bridge_logs_pending(const pl_bridge* b) {
    if (!b) return 0;
    return b->log_head.load(std::memory_order_acquire) - b->log_tail.load(std::memory_order_acquire);
}

int pl_bridge_take_log(pl_bridge* b, pl_log* out) {
    if (!b || !out) return 0;
    const uint32_t head = b->log_head.load(std::memory_order_acquire);
    const uint32_t tail = b->log_tail.load(std::memory_order_relaxed);
    if (head == tail) return 0;
    *out = b->logs[tail & b->log_mask];
    b->log_tail.store(tail + 1, std::memory_order_release);
    return 1;
}

uint64_t pl_bridge_logs_lost(const pl_bridge* b) {
    return b ? b->log_lost.load(std::memory_order_relaxed) : 0;
}

int64_t pl_now_us(void) { return mono_us(); }

namespace {

int64_t wall_us() noexcept {
    timespec ts{};
    if (::clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return static_cast<int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

}  // namespace

int64_t pl_wall_us(void) { return wall_us(); }

pl_desk* pl_desk_open(const char* path) { return pl_desk_open_seat(path, 0); }

pl_desk* pl_desk_open_seat(const char* path, uint32_t seat) {
    if (!path || !path[0]) return nullptr;
    if (seat >= pitlane::kMaxStrategySeats) return nullptr;
    pitlane::MapOpt opt{};
    opt.hugepage = 0;
    opt.lock = 0;
    opt.prefault = 1;
    auto* d = new (std::nothrow) pl_desk();
    if (!d) return nullptr;
    if (pitlane::map_attach(path, pitlane::desk_bytes(), &d->map, opt) != 0) {
        delete d;
        return nullptr;
    }
    d->seat = seat;
    d->desk = pitlane::desk_view(&d->map, 0);
    if (!d->desk || seat >= d->desk->seat_count) {
        pitlane::map_release(&d->map);
        delete d;
        return nullptr;
    }
    // Attach at the current tail: a restarted strategy never replays history.
    d->quote_reader = d->desk->quote_lites.reader();
    d->report_reader = d->desk->strat_reports.reader();
    return d;
}

void pl_desk_close(pl_desk* d) {
    if (!d) return;
    pitlane::map_release(&d->map);
    delete d;
}

int pl_desk_send(pl_desk* d, const pl_intent* src) {
    if (!d || !d->desk || !src) return 0;
    pitlane::Intent in{};
    in.tag = src->tag;
    in.name = src->name;
    in.acct = src->acct;
    in.px = src->px;
    in.qty = src->qty;
    in.stamp_us = src->stamp_us != 0 ? src->stamp_us : wall_us();
    in.side = src->side;
    in.act = src->act;
    in.style = src->style;
    in.off = static_cast<pitlane::Off>(src->off);
    in.lot = src->lot;
    in.hedge = src->hedge;
    in.biz = src->biz;
    in.px_mode = static_cast<int8_t>(src->px_mode);
    in.force_reason = src->force_reason;
    in.src = src->src;
    return d->desk->seat_intents[d->seat].publish(in, 0) ? 1 : 0;
}

int pl_desk_poll_quote(pl_desk* d, pl_quote* out) {
    if (!d || !d->desk || !out) return 0;
    pitlane::QuoteLite q{};
    if (!d->desk->quote_lites.read(d->quote_reader, q)) return 0;
    *out = pl_quote{};
    out->name = q.name;
    out->bid_px = q.bid_px;
    out->ask_px = q.ask_px;
    out->last_px = q.last_px;
    return 1;
}

int pl_desk_poll_report(pl_desk* d, pl_report* out) {
    if (!d || !d->desk || !out) return 0;
    pitlane::Report r{};
    if (!d->desk->strat_reports.read(d->report_reader, r)) return 0;
    out->tag = r.tag;
    out->contra = r.contra;
    out->px = r.px;
    out->qty = r.qty;
    out->left = r.left;
    out->stamp_us = r.stamp_us;
    out->why = r.why;
    out->phase = r.phase;
    out->side = r.side;
    out->cause = r.cause;
    out->biz = r.biz;
    out->name = r.name;
    return 1;
}

const char* pl_version(void) { return PITLANE_VERSION_STR; }

} // extern "C"
