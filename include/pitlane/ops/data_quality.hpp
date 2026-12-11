#pragma once

// Data operations: quote quality, cleaning, multi-source merge, minute bars
// and file freshness checks.
//
// The quality gate is a fixed sequence of checks over one quote row: positive
// prices, an uncrossed book, non-negative size, a strictly increasing timestamp,
// a bounded spread, and an optional price-jump and zero-volume check. Each
// failure sets a bit so a caller can count causes without string matching; a
// cleaner drops the offending rows and keeps bounded statistics.
//
// Multi-source merge compares the usable sources of one instrument within a
// tolerance of the leading last price and requires an agreement quorum. When
// no quorum exists it falls back to the freshest source and flags divergence.
//
// Minute bars aggregate trades into one-minute OHLC, volume, turnover, and
// VWAP, fill interior/head/tail gaps deterministically, mark suspension gaps as
// untradable, derive buy/sell tradability against the price limits, and roll
// 5/10/30/60-minute volume and VWAP. All tables are fixed capacity and every
// step is allocation-free after the caller supplies storage.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/stat.h>

namespace pitlane {

inline constexpr int64_t kDqPpm = 1000000;
inline constexpr int64_t kDqMinuteUs = 60000000;

enum DqReason : uint32_t {
    kDqOk = 0,
    kDqBadPrice = 1u << 0,
    kDqCrossed = 1u << 1,
    kDqBadQty = 1u << 2,
    kDqNonMono = 1u << 3,
    kDqDup = 1u << 4,
    kDqJump = 1u << 5,
    kDqWideSpread = 1u << 6,
    kDqZeroVol = 1u << 7,
};

struct DqCfg {
    int64_t max_jump_ppm{200000};     // last to last move, 20%
    int64_t max_spread_ppm{200000};   // (ask - bid) / mid, 20%
    int64_t gap_us{5000000};          // timestamp gap that counts as a hole
    uint8_t check_jump{1};
    uint8_t check_spread{1};
    uint8_t check_zero_vol{0};        // zero volume is normal for a quiet quote
};

struct DqQuote {
    int64_t ts_us{0};
    int64_t bid{0};
    int64_t ask{0};
    int64_t last{0};
    int64_t bid_qty{0};
    int64_t ask_qty{0};
    int64_t volume{0};
};

namespace dq_detail {

inline int64_t abs64(int64_t v) noexcept { return v == INT64_MIN ? INT64_MAX : (v < 0 ? -v : v); }

inline int64_t sat_add(int64_t a, int64_t b) noexcept {
    if (b > 0 && a > INT64_MAX - b) return INT64_MAX;
    if (b < 0 && a < INT64_MIN - b) return INT64_MIN;
    return a + b;
}

inline int64_t sat_mul(int64_t a, int64_t b) noexcept {
    if (a == 0 || b == 0) return 0;
    const bool neg = (a < 0) != (b < 0);
    const uint64_t ua = a < 0 ? static_cast<uint64_t>(-(a + 1)) + 1u : static_cast<uint64_t>(a);
    const uint64_t ub = b < 0 ? static_cast<uint64_t>(-(b + 1)) + 1u : static_cast<uint64_t>(b);
    if (ua > static_cast<uint64_t>(INT64_MAX) / ub) return neg ? INT64_MIN : INT64_MAX;
    const int64_t p = static_cast<int64_t>(ua * ub);
    return neg ? -p : p;
}

inline int64_t mul_div(int64_t a, int64_t b, int64_t c) noexcept {
    if (c == 0) return 0;
    // Split to keep intermediate values inside 64 bits for ordinary inputs.
    const int64_t q = a / c;
    const int64_t r = a % c;
    return sat_add(sat_mul(q, b), sat_mul(r, b) / c);
}

}  // namespace dq_detail

// Evaluates one row against the previous accepted row. Returns a reason mask;
// zero means the row passed every enabled check. `prev` may be null for the
// first row, in which case order/jump checks are skipped.
inline uint32_t dq_check(const DqQuote& q, const DqQuote* prev, const DqCfg& cfg) noexcept {
    using namespace dq_detail;
    uint32_t r = kDqOk;
    if (q.bid <= 0 || q.ask <= 0 || q.last <= 0) r |= kDqBadPrice;
    if (q.bid > 0 && q.ask > 0 && q.bid > q.ask) r |= kDqCrossed;
    if (q.bid_qty < 0 || q.ask_qty < 0 || q.volume < 0) r |= kDqBadQty;
    if (prev) {
        if (q.ts_us < prev->ts_us) r |= kDqNonMono;
        else if (q.ts_us == prev->ts_us) r |= kDqDup;
        if (cfg.check_jump && prev->last > 0 && q.last > 0) {
            const int64_t diff = q.last - prev->last;
            const int64_t move = mul_div(abs64(diff), kDqPpm, prev->last);
            if (move > cfg.max_jump_ppm) r |= kDqJump;
        }
    }
    if (cfg.check_spread && q.bid > 0 && q.ask > 0 && q.bid <= q.ask) {
        const int64_t mid = (q.bid + q.ask) / 2;
        if (mid > 0) {
            const int64_t spread = mul_div((q.ask - q.bid) * 2, kDqPpm, q.bid + q.ask);
            if (spread > cfg.max_spread_ppm) r |= kDqWideSpread;
        }
    }
    if (cfg.check_zero_vol && q.volume == 0) r |= kDqZeroVol;
    return r;
}

inline const char* dq_reason_name(uint32_t bit) noexcept {
    switch (bit) {
        case kDqBadPrice: return "bad_price";
        case kDqCrossed: return "crossed";
        case kDqBadQty: return "bad_qty";
        case kDqNonMono: return "non_mono";
        case kDqDup: return "duplicate_ts";
        case kDqJump: return "jump";
        case kDqWideSpread: return "wide_spread";
        case kDqZeroVol: return "zero_vol";
        default: return "ok";
    }
}

struct DqCleanStats {
    int64_t total{0};
    int64_t kept{0};
    int64_t dropped{0};
    int64_t gaps{0};
    int64_t first_ts{0};
    int64_t last_ts{0};
    int64_t last_min{0};
    int64_t last_max{0};
    int64_t volume{0};
    int64_t reason[9]{};  // indexed by bit position
};

class DqCleaner {
public:
    void reset(const DqCfg& cfg = DqCfg{}) noexcept {
        cfg_ = cfg;
        stats_ = DqCleanStats{};
        has_prev_ = false;
        prev_ = DqQuote{};
    }

    const DqCfg& cfg() const noexcept { return cfg_; }
    void set_cfg(const DqCfg& cfg) noexcept { cfg_ = cfg; }

    // Returns true when the row is kept; `cleaned` receives the accepted row
    // and `reason` the zero-or-mask outcome. A rejected row never updates the
    // previous-row anchor, so one bad print cannot drag the jump reference.
    bool push(const DqQuote& q, DqQuote* cleaned, uint32_t* reason = nullptr) noexcept {
        const uint32_t r = dq_check(q, has_prev_ ? &prev_ : nullptr, cfg_);
        ++stats_.total;
        if (reason) *reason = r;
        if (r != 0) {
            ++stats_.dropped;
            for (int i = 0; i < 8; ++i) {
                if (r & (1u << i)) ++stats_.reason[i];
            }
            return false;
        }
        if (has_prev_ && cfg_.gap_us > 0 && q.ts_us - prev_.ts_us > cfg_.gap_us) ++stats_.gaps;
        if (!has_prev_ || stats_.kept == 0) {
            stats_.first_ts = q.ts_us;
        }
        stats_.last_ts = q.ts_us;
        if (stats_.kept == 0) {
            stats_.last_min = q.last;
            stats_.last_max = q.last;
        } else {
            if (q.last < stats_.last_min) stats_.last_min = q.last;
            if (q.last > stats_.last_max) stats_.last_max = q.last;
        }
        stats_.volume = dq_detail::sat_add(stats_.volume, q.volume);
        ++stats_.kept;
        prev_ = q;
        has_prev_ = true;
        if (cleaned) *cleaned = q;
        return true;
    }

    const DqCleanStats& stats() const noexcept { return stats_; }

private:
    DqCfg cfg_{};
    DqCleanStats stats_{};
    DqQuote prev_{};
    bool has_prev_{false};
};

// Multi-source quote merge. Sources are supplied in priority order and `source`
// is an opaque id echoed in the result. A source is stale when its timestamp is
// older than `stale_us` (0 disables the check).
struct DqSourceQuote {
    uint32_t source{0};
    int64_t ts_us{0};
    int64_t bid{0};
    int64_t ask{0};
    int64_t last{0};
    int64_t bid_qty{0};
    int64_t ask_qty{0};
};

struct DqMergeCfg {
    int64_t px_tol_ppm{100000};  // 10% agreement band on last
    int64_t stale_us{5000000};
    uint32_t min_agree{2};
};

struct DqMergeOut {
    int64_t bid{0};
    int64_t ask{0};
    int64_t last{0};
    int64_t ts_us{0};
    uint32_t source{0};
    uint32_t agree{0};
    uint32_t usable{0};
    bool stale{false};
    bool divergence{false};
};

inline bool dq_merge(const DqSourceQuote* in, int n, int64_t now_us, const DqMergeCfg& cfg,
                     DqMergeOut& out) noexcept {
    using namespace dq_detail;
    out = DqMergeOut{};
    if (!in || n <= 0) return false;
    const int max_src = 32;
    if (n > max_src) n = max_src;
    bool fresh[32]{};
    int fresh_n = 0;
    int last_valid = -1;
    for (int i = 0; i < n; ++i) {
        const DqSourceQuote& q = in[i];
        if (q.bid <= 0 || q.ask <= 0 || q.last <= 0 || q.bid > q.ask) continue;
        if (last_valid < 0 || q.ts_us > in[last_valid].ts_us) last_valid = i;
        ++out.usable;
        const bool is_stale = cfg.stale_us > 0 && now_us > 0 && q.ts_us < now_us - cfg.stale_us;
        if (!is_stale) {
            fresh[i] = true;
            ++fresh_n;
        }
    }
    if (out.usable == 0) return false;
    out.stale = fresh_n == 0;
    // Prefer fresh sources; if every source is stale, still report the best
    // available one with stale=1 so the caller can alarm on age.
    const uint32_t need = cfg.min_agree == 0 ? 1 : cfg.min_agree;
    int best = -1;
    uint32_t best_agree = 0;
    for (int i = 0; i < n; ++i) {
        const DqSourceQuote& q = in[i];
        if (q.bid <= 0 || q.ask <= 0 || q.last <= 0 || q.bid > q.ask) continue;
        if (fresh_n > 0 && !fresh[i]) continue;
        uint32_t agree = 0;
        for (int j = 0; j < n; ++j) {
            const DqSourceQuote& p = in[j];
            if (p.bid <= 0 || p.ask <= 0 || p.last <= 0 || p.bid > p.ask) continue;
            if (fresh_n > 0 && !fresh[j]) continue;
            const int64_t d = mul_div(abs64(p.last - q.last), kDqPpm, q.last);
            if (d <= cfg.px_tol_ppm) ++agree;
        }
        if (agree > best_agree) {
            best_agree = agree;
            best = i;
        }
    }
    if (best < 0 || best_agree < need) {
        // Fallback: freshest usable source, priority breaks ties.
        best = last_valid;
        best_agree = 1;
        out.divergence = true;
    }
    if (best < 0) return false;
    const DqSourceQuote& q = in[best];
    out.bid = q.bid;
    out.ask = q.ask;
    out.last = q.last;
    out.ts_us = q.ts_us;
    out.source = q.source;
    out.agree = best_agree;
    return true;
}

// ---- minute bars ------------------------------------------------------------

enum DqFill : uint8_t {
    kDqFillReal = 0,
    kDqFillHead = 1,
    kDqFillTail = 2,
    kDqFillSuspended = 3,
    kDqFillInterior = 4,
};

struct DqBar {
    int64_t minute{0};        // epoch minute
    int64_t open{0};
    int64_t high{0};
    int64_t low{0};
    int64_t close{0};
    int64_t volume{0};
    int64_t turnover{0};      // sum(px * qty), px in 1e-4
    int64_t vwap{0};
    int64_t prev_close{0};
    int64_t up_limit{0};
    int64_t down_limit{0};
    int64_t roll_volume[4]{};
    int64_t roll_vwap[4]{};
    uint8_t filled{kDqFillReal};
    uint8_t suspended{0};
    uint8_t buy_ok{1};
    uint8_t sell_ok{1};
};

struct DqBarCfg {
    int64_t limit_eps{100};   // 0.01 in 1e-4 price units
    int64_t prev_close{0};
    int64_t up_limit{0};
    int64_t down_limit{0};
};

inline constexpr int kDqRollWindows[4] = {5, 10, 30, 60};

template <int Cap = 512>
class DqBarBuilder {
public:
    static_assert(Cap >= 64, "minute capacity");

    void clear() noexcept {
        n_ = 0;
        has_last_ = false;
        last_min_ = 0;
        cfg_ = DqBarCfg{};
    }

    int size() const noexcept { return n_; }
    const DqBar& at(int i) const noexcept { return bars_[i < 0 ? 0 : (i >= n_ ? n_ - 1 : i)]; }
    bool empty() const noexcept { return n_ == 0; }
    int64_t first_minute() const noexcept { return n_ > 0 ? bars_[0].minute : 0; }
    int64_t last_minute() const noexcept { return n_ > 0 ? bars_[n_ - 1].minute : 0; }

    // Aggregates one trade. Prices are 1e-4 fixed point, quantity is positive.
    // Out-of-order minutes are rejected; a later minute opens a new bar (a gap
    // stays explicit until the fill steps run).
    bool push(int64_t ts_us, int64_t px, int64_t qty) noexcept {
        using namespace dq_detail;
        if (ts_us <= 0 || px <= 0 || qty <= 0) return false;
        const int64_t m = ts_us / kDqMinuteUs;
        if (has_last_ && m < last_min_) return false;
        if (!has_last_ || m != last_min_) {
            if (n_ >= Cap) {
                for (int i = 1; i < n_; ++i) bars_[i - 1] = bars_[i];
                --n_;
            }
            DqBar& b = bars_[n_++];
            b = DqBar{};
            b.minute = m;
            b.open = b.high = b.low = b.close = px;
            b.volume = qty;
            b.turnover = sat_mul(px, qty);
            b.filled = kDqFillReal;
            has_last_ = true;
            last_min_ = m;
            return true;
        }
        DqBar& b = bars_[n_ - 1];
        if (px > b.high) b.high = px;
        if (px < b.low) b.low = px;
        b.close = px;
        b.volume = sat_add(b.volume, qty);
        b.turnover = sat_add(b.turnover, sat_mul(px, qty));
        return true;
    }

    // Adds missing minutes from `start_min` up to the first real bar, using
    // `prev_close` for every filled bar. Returns how many bars were inserted.
    int fill_head(int64_t start_min, int64_t prev_close) noexcept {
        if (n_ <= 0 || start_min <= 0 || prev_close <= 0 || start_min >= bars_[0].minute) return 0;
        int64_t missing = bars_[0].minute - start_min;
        if (missing > Cap - n_) missing = Cap - n_;
        if (missing <= 0) return 0;
        for (int i = n_ - 1; i >= 0; --i) bars_[i + static_cast<int>(missing)] = bars_[i];
        for (int i = 0; i < static_cast<int>(missing); ++i) {
            DqBar& b = bars_[i];
            b = DqBar{};
            b.minute = start_min + i;
            b.open = b.high = b.low = b.close = prev_close;
            b.volume = 0;
            b.turnover = 0;
            b.filled = kDqFillHead;
        }
        n_ += static_cast<int>(missing);
        return static_cast<int>(missing);
    }

    // Adds missing minutes after the last bar up to and including `end_min`,
    // all at the close-auction price. Returns how many bars were appended.
    int fill_tail(int64_t end_min, int64_t close_px) noexcept {
        if (n_ <= 0 || end_min <= 0 || close_px <= 0 || end_min <= bars_[n_ - 1].minute) return 0;
        int added = 0;
        int64_t m = bars_[n_ - 1].minute + 1;
        while (m <= end_min && n_ < Cap) {
            DqBar& b = bars_[n_++];
            b = DqBar{};
            b.minute = m;
            b.open = b.high = b.low = b.close = close_px;
            b.volume = 0;
            b.turnover = 0;
            b.filled = kDqFillTail;
            ++added;
            ++m;
        }
        return added;
    }

    // Marks a whole range as suspended (no day bar): every bar in the window
    // is priced at `last_close`, filled as suspended and not tradable.
    int fill_suspended(int64_t start_min, int64_t end_min, int64_t last_close) noexcept {
        if (start_min <= 0 || end_min <= 0 || start_min > end_min || last_close <= 0) return 0;
        clear();
        for (int64_t m = start_min; m <= end_min && n_ < Cap; ++m) {
            DqBar& b = bars_[n_++];
            b = DqBar{};
            b.minute = m;
            b.open = b.high = b.low = b.close = last_close;
            b.volume = 0;
            b.turnover = 0;
            b.filled = kDqFillSuspended;
            b.suspended = 1;
            has_last_ = true;
            last_min_ = m;
        }
        return n_;
    }

    // Fills interior holes with the previous bar close, derives VWAP, rolling
    // windows and limit tradability. Safe to call once after all pushes/fills.
    void finalize(const DqBarCfg& cfg) noexcept {
        using namespace dq_detail;
        cfg_ = cfg;
        if (n_ <= 0) return;
        for (int read = 0; read < n_; ++read) {
            DqBar& b = bars_[read];
            if (b.volume > 0) {
                b.vwap = b.turnover / b.volume;
                if (b.filled == kDqFillReal) b.suspended = 0;
            } else {
                // Filled bars already carry their deterministic price: previous
                // close for a head fill, close-auction price for a tail fill,
                // last close for a suspension.
                b.vwap = b.close;
                if (b.filled == kDqFillReal) {
                    b.filled = kDqFillInterior;
                    b.open = b.high = b.low = b.close = b.vwap;
                }
            }
            b.prev_close = cfg.prev_close;
            b.up_limit = cfg.up_limit;
            b.down_limit = cfg.down_limit;
            if (b.suspended) {
                b.buy_ok = 0;
                b.sell_ok = 0;
            } else {
                b.buy_ok = (cfg.up_limit <= 0 || b.close + cfg.limit_eps < cfg.up_limit) ? 1 : 0;
                b.sell_ok = (cfg.down_limit <= 0 || b.close - cfg.limit_eps > cfg.down_limit) ? 1 : 0;
            }
        }
        // Fill interior holes where minute jumps by more than one.
        int out_n = 0;
        DqBar tmp[Cap]{};
        for (int i = 0; i < n_ && out_n < Cap; ++i) {
            if (out_n > 0) {
                const int64_t prev_m = tmp[out_n - 1].minute;
                int64_t m = prev_m + 1;
                while (m < bars_[i].minute && out_n < Cap) {
                    DqBar f{};
                    f.minute = m;
                    f.open = f.high = f.low = f.close = tmp[out_n - 1].close;
                    f.vwap = f.close;
                    f.volume = 0;
                    f.turnover = 0;
                    f.filled = kDqFillInterior;
                    f.buy_ok = tmp[out_n - 1].buy_ok;
                    f.sell_ok = tmp[out_n - 1].sell_ok;
                    tmp[out_n++] = f;
                    ++m;
                }
            }
            if (out_n < Cap) tmp[out_n++] = bars_[i];
        }
        n_ = out_n;
        for (int i = 0; i < n_; ++i) bars_[i] = tmp[i];
        // Rolling windows.
        for (int i = 0; i < n_; ++i) {
            for (int w = 0; w < 4; ++w) {
                const int win = kDqRollWindows[w];
                int64_t v = 0;
                int64_t t = 0;
                for (int j = i; j >= 0 && j > i - win; --j) {
                    v = sat_add(v, bars_[j].volume);
                    t = sat_add(t, bars_[j].turnover);
                }
                bars_[i].roll_volume[w] = v;
                bars_[i].roll_vwap[w] = v > 0 ? t / v : bars_[i].close;
            }
        }
    }

    const DqBarCfg& cfg() const noexcept { return cfg_; }

private:
    DqBar bars_[Cap]{};
    int n_{0};
    DqBarCfg cfg_{};
    bool has_last_{false};
    int64_t last_min_{0};
};

// ---- CSV loaders -------------------------------------------------------------

enum DqCol {
    kDqColTs = 0,
    kDqColBid,
    kDqColAsk,
    kDqColLast,
    kDqColBidQty,
    kDqColAskQty,
    kDqColVolume,
    kDqColCount,
};

inline void dq_trim(char* s) noexcept {
    if (!s) return;
    char* b = s;
    while (*b == ' ' || *b == '\t' || *b == '\r' || *b == '\n') ++b;
    if (b != s) std::memmove(s, b, std::strlen(b) + 1);
    std::size_t n = std::strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
}

inline int dq_col_of(const char* name) noexcept {
    char low[48]{};
    int i = 0;
    for (; name && name[i] && i < 47; ++i) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        low[i] = c;
    }
    low[i] = 0;
    auto eq = [&](const char* a) { return std::strcmp(low, a) == 0; };
    if (eq("ts") || eq("ts_us") || eq("exch_us") || eq("time") || eq("timestamp") || eq("datetime") ||
        eq("时间") || eq("fs"))
        return kDqColTs;
    if (eq("bid") || eq("bid_px") || eq("bid1") || eq("b1") || eq("买一价")) return kDqColBid;
    if (eq("ask") || eq("ask_px") || eq("ask1") || eq("a1") || eq("卖一价")) return kDqColAsk;
    if (eq("last") || eq("last_px") || eq("px") || eq("price") || eq("close") || eq("最新价") || eq("价格"))
        return kDqColLast;
    if (eq("bid_qty") || eq("bid_vol") || eq("bqty") || eq("买一量")) return kDqColBidQty;
    if (eq("ask_qty") || eq("ask_vol") || eq("aqty") || eq("卖一量")) return kDqColAskQty;
    if (eq("volume") || eq("vol") || eq("qty") || eq("trade_qty") || eq("成交量") || eq("数量"))
        return kDqColVolume;
    return -1;
}

inline int dq_split(char* line, char** cells, int cap) noexcept {
    int n = 0;
    char* p = line;
    while (n < cap) {
        cells[n++] = p;
        char* comma = std::strchr(p, ',');
        if (!comma) break;
        *comma = 0;
        p = comma + 1;
    }
    return n;
}

// Loads quote rows from a CSV with a header carrying at least ts/bid/ask/last.
// A headerless file uses the default order ts,bid,ask,last,bid_qty,ask_qty,volume.
// Prices are read as integer 1e-4 units, the same convention as the tape.
inline int dq_load_quotes_csv(const char* path, DqQuote* out, int cap) noexcept {
    if (!path || !path[0] || !out || cap <= 0) return 0;
    std::FILE* f = std::fopen(path, "r");
    if (!f) return 0;
    char line[1024];
    int map[kDqColCount];
    for (int i = 0; i < kDqColCount; ++i) map[i] = -1;
    bool have_header = false;
    int rows = 0;
    while (std::fgets(line, sizeof line, f) && rows < cap) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '\n' || *p == '\r') continue;
        if (*p == '#') continue;
        char* cells[32]{};
        char buf[1024];
        std::snprintf(buf, sizeof buf, "%s", p);
        const int nc = dq_split(buf, cells, 32);
        if (!have_header) {
            bool numeric = nc > 0;
            for (int c = 0; c < nc && numeric; ++c) {
                char* e = nullptr;
                dq_trim(cells[c]);
                if (!cells[c][0]) continue;
                (void)std::strtoll(cells[c], &e, 10);
                if (e == cells[c] || *e != 0) numeric = false;
            }
            have_header = true;
            if (!numeric) {
                for (int c = 0; c < nc; ++c) {
                    char name[48]{};
                    std::snprintf(name, sizeof name, "%s", cells[c]);
                    dq_trim(name);
                    const int k = dq_col_of(name);
                    if (k >= 0 && map[k] < 0) map[k] = c;
                }
                continue;
            }
            map[kDqColTs] = 0;
            map[kDqColBid] = 1;
            map[kDqColAsk] = 2;
            map[kDqColLast] = 3;
            map[kDqColBidQty] = 4;
            map[kDqColAskQty] = 5;
            map[kDqColVolume] = 6;
        }
        if (map[kDqColTs] < 0 || map[kDqColLast] < 0) continue;
        auto get = [&](int col) -> int64_t {
            if (col < 0 || col >= nc) return 0;
            return std::strtoll(cells[col], nullptr, 10);
        };
        DqQuote q{};
        q.ts_us = get(map[kDqColTs]);
        q.bid = map[kDqColBid] >= 0 ? get(map[kDqColBid]) : q.last;
        q.ask = map[kDqColAsk] >= 0 ? get(map[kDqColAsk]) : q.last;
        q.last = get(map[kDqColLast]);
        q.bid_qty = get(map[kDqColBidQty]);
        q.ask_qty = get(map[kDqColAskQty]);
        q.volume = get(map[kDqColVolume]);
        if (q.bid <= 0 && q.ask <= 0) q.bid = q.ask = q.last;
        out[rows++] = q;
    }
    std::fclose(f);
    return rows;
}

// Loads trade ticks: ts,price,qty (header names ts/px/qty accepted).
inline int dq_load_ticks_csv(const char* path, DqQuote* out, int cap) noexcept {
    if (!path || !path[0] || !out || cap <= 0) return 0;
    std::FILE* f = std::fopen(path, "r");
    if (!f) return 0;
    char line[1024];
    int ts_col = -1, px_col = -1, qty_col = -1;
    bool have_header = false;
    int rows = 0;
    while (std::fgets(line, sizeof line, f) && rows < cap) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '\n' || *p == '\r' || *p == '#') continue;
        char* cells[32]{};
        char buf[1024];
        std::snprintf(buf, sizeof buf, "%s", p);
        const int nc = dq_split(buf, cells, 32);
        if (!have_header) {
            bool numeric = nc > 0;
            for (int c = 0; c < nc && numeric; ++c) {
                char* e = nullptr;
                dq_trim(cells[c]);
                if (!cells[c][0]) continue;
                (void)std::strtoll(cells[c], &e, 10);
                if (e == cells[c] || *e != 0) numeric = false;
            }
            have_header = true;
            if (!numeric) {
                for (int c = 0; c < nc; ++c) {
                    char name[48]{};
                    std::snprintf(name, sizeof name, "%s", cells[c]);
                    dq_trim(name);
                    const int k = dq_col_of(name);
                    if (k == kDqColTs && ts_col < 0) ts_col = c;
                    else if ((k == kDqColLast || k == kDqColBid) && px_col < 0) px_col = c;
                    else if (k == kDqColVolume && qty_col < 0) qty_col = c;
                }
                continue;
            }
            ts_col = 0;
            px_col = 1;
            qty_col = 2;
        }
        if (ts_col < 0 || px_col < 0 || qty_col < 0 || ts_col >= nc || px_col >= nc || qty_col >= nc) continue;
        DqQuote q{};
        q.ts_us = std::strtoll(cells[ts_col], nullptr, 10);
        q.last = std::strtoll(cells[px_col], nullptr, 10);
        q.volume = std::strtoll(cells[qty_col], nullptr, 10);
        if (q.ts_us <= 0 || q.last <= 0 || q.volume <= 0) continue;
        out[rows++] = q;
    }
    std::fclose(f);
    return rows;
}

// ---- file freshness checks ---------------------------------------------------

struct DqCheckCfg {
    uint32_t id{0};
    char name[32]{};
    char path[256]{};
    int64_t max_age_us{0};     // 0 disables age check
    int64_t min_rows{0};       // 0 disables row count check
    uint8_t same_day{0};       // mtime must fall on today's local date
    uint8_t trading_day{0};    // fail on a non-trading day
    uint8_t enabled{1};
};

struct DqFileInfo {
    uint8_t exists{0};
    int64_t mtime_us{0};
    int64_t size{0};
    int64_t rows{0};
};

struct DqCheckOut {
    uint8_t ok{0};
    uint16_t reasons{0};  // 1 missing, 2 stale, 4 same_day, 8 min_rows, 16 non_trading_day
    int64_t age_us{0};
    int64_t rows{0};
    int64_t mtime_us{0};
};

enum DqCheckReason : uint16_t {
    kDqCheckMissing = 1u << 0,
    kDqCheckStale = 1u << 1,
    kDqCheckSameDay = 1u << 2,
    kDqCheckRows = 1u << 3,
    kDqCheckNonTrading = 1u << 4,
};

// Counts non-empty lines by streaming the file in large chunks; no line buffer
// allocation and no parsing makes this suitable for multi-GB logs/feeds.
inline int64_t dq_file_rows(const char* path) noexcept {
    if (!path || !path[0]) return -1;
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return -1;
    char buf[65536];
    int64_t rows = 0;
    bool any = false;
    bool last_nl = true;
    for (;;) {
        const std::size_t n = std::fread(buf, 1, sizeof buf, f);
        if (n == 0) break;
        for (std::size_t i = 0; i < n; ++i) {
            if (buf[i] != '\n' && buf[i] != '\r' && buf[i] != ' ' && buf[i] != '\t') {
                if (!any || last_nl) ++rows;
                any = true;
                last_nl = false;
            } else if (buf[i] == '\n') {
                last_nl = true;
            }
        }
    }
    std::fclose(f);
    return rows;
}

inline int64_t dq_file_stat(const char* path, int64_t* size_out = nullptr) noexcept {
    if (!path || !path[0]) return 0;
    struct stat st {};
    if (::stat(path, &st) != 0) {
        if (size_out) *size_out = 0;
        return 0;
    }
    if (size_out) *size_out = static_cast<int64_t>(st.st_size);
    return static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000ll + static_cast<int64_t>(st.st_mtim.tv_nsec) / 1000;
}

inline int64_t dq_now_us() noexcept {
    struct timespec ts {};
    ::clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000ll + static_cast<int64_t>(ts.tv_nsec) / 1000;
}

inline int64_t dq_local_day(int64_t us) noexcept {
    const time_t sec = static_cast<time_t>(us / 1000000);
    std::tm tm{};
    localtime_r(&sec, &tm);
    return static_cast<int64_t>(tm.tm_year + 1900) * 10000 + (tm.tm_mon + 1) * 100 + tm.tm_mday;
}

inline bool dq_weekday_trading(int64_t us) noexcept {
    const time_t sec = static_cast<time_t>(us / 1000000);
    std::tm tm{};
    localtime_r(&sec, &tm);
    return tm.tm_wday >= 1 && tm.tm_wday <= 5;
}

inline DqCheckOut dq_check_path(const DqCheckCfg& cfg, int64_t now_us, uint8_t is_trading_day,
                                int count_rows = 1) noexcept {
    DqCheckOut out{};
    int64_t size = 0;
    out.mtime_us = dq_file_stat(cfg.path, &size);
    if (out.mtime_us <= 0) {
        out.reasons |= kDqCheckMissing;
    } else {
        out.age_us = now_us > out.mtime_us ? now_us - out.mtime_us : 0;
        if (cfg.max_age_us > 0 && out.age_us > cfg.max_age_us) out.reasons |= kDqCheckStale;
        if (cfg.same_day && dq_local_day(out.mtime_us) != dq_local_day(now_us)) out.reasons |= kDqCheckSameDay;
        if (cfg.min_rows > 0 && count_rows) {
            out.rows = dq_file_rows(cfg.path);
            if (out.rows < cfg.min_rows) out.reasons |= kDqCheckRows;
        }
    }
    if (cfg.trading_day && !is_trading_day) out.reasons |= kDqCheckNonTrading;
    out.ok = out.reasons == 0 ? 1 : 0;
    return out;
}

// ---- check table config ------------------------------------------------------

inline constexpr int kDqMaxChecks = 32;

class DqCheckTable {
public:
    void clear() noexcept { n_ = 0; }
    int count() const noexcept { return n_; }
    const DqCheckCfg& at(int i) const noexcept { return rows_[i < 0 ? 0 : (i >= n_ ? n_ - 1 : i)]; }

    bool load(const char* path) noexcept {
        clear();
        if (!path || !path[0]) return false;
        std::FILE* f = std::fopen(path, "r");
        if (!f) return false;
        char line[512];
        while (std::fgets(line, sizeof line, f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (!*p || *p == '#' || *p == ';' || *p == '\n' || *p == '\r') continue;
            if (std::strncmp(p, "check", 5) != 0) continue;
            char* eq = std::strchr(p, '=');
            if (!eq) continue;
            DqCheckCfg row{};
            const char* q = eq + 1;
            auto token = [&](char* out, int cap) -> const char* {
                while (*q == ' ' || *q == '\t') ++q;
                int i = 0;
                while (*q && *q != ' ' && *q != '\t' && *q != '\n' && *q != '\r' && i < cap - 1)
                    out[i++] = *q++;
                out[i] = 0;
                return q;
            };
            char id[24]{}, name[32]{}, path_buf[256]{};
            token(id, sizeof id);
            token(name, sizeof name);
            token(path_buf, sizeof path_buf);
            if (!id[0] || !path_buf[0]) continue;
            row.id = static_cast<uint32_t>(std::strtoul(id, nullptr, 10));
            const char* show = name[0] ? name : path_buf;
            const std::size_t show_len = std::strlen(show);
            const std::size_t name_len = show_len < sizeof row.name ? show_len : sizeof row.name - 1;
            std::memcpy(row.name, show, name_len);
            row.name[name_len] = 0;
            const std::size_t path_len = std::strlen(path_buf);
            const std::size_t copy_len = path_len < sizeof row.path ? path_len : sizeof row.path - 1;
            std::memcpy(row.path, path_buf, copy_len);
            row.path[copy_len] = 0;
            auto opt = [&](const char* key, long long dflt) -> long long {
                const std::size_t klen = std::strlen(key);
                const char* t = std::strstr(q, key);
                while (t && t != q && t[-1] != ' ' && t[-1] != '\t') t = std::strstr(t + klen, key);
                if (!t) return dflt;
                return std::strtoll(t + klen, nullptr, 10);
            };
            const long long age = opt("max_age_sec=", 0);
            row.max_age_us = age > 0 ? age * 1000000ll : 0;
            row.min_rows = opt("min_rows=", 0);
            row.same_day = opt("same_day=", 0) != 0 ? 1 : 0;
            row.trading_day = opt("trading_day=", 0) != 0 ? 1 : 0;
            row.enabled = opt("enabled=", 1) != 0 ? 1 : 0;
            if (n_ < kDqMaxChecks) rows_[n_++] = row;
        }
        std::fclose(f);
        return true;
    }

private:
    DqCheckCfg rows_[kDqMaxChecks]{};
    int n_{0};
};

}  // namespace pitlane
