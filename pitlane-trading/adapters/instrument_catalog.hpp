#pragma once

// Counter instrument catalog shared with the console.
//
// The catalog is filled once from the trading counter (CTP ReqQryInstrument)
// right after the gateway has reconciled its book, so the console can search
// contracts by code, product, exchange, or (UTF-8) name without shipping a
// static instrument file. Market data alone is not enough to enumerate the
// universe: the feed only ticks instruments that were subscribed in advance.
//
// Layout: a fixed array plus a publish flag. The gateway thread writes rows and
// then stores `ready` with release semantics; the HTTP thread checks `ready`
// before reading, so it never sees a half-filled catalog. `seq` makes a reader
// restart if a later republish starts while it is scanning.
//
// This is a cold-path structure: no allocation, no locks, one memcpy per row at
// startup, and a bounded linear scan on the console thread. The tick path never
// touches it.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace pitlane {

inline constexpr int kCatalogCap = 131072;

enum : uint8_t {
    kCatOther = 0,
    kCatFuture = 1,
    kCatOption = 2,
    kCatStock = 3,
    kCatFund = 4,
    kCatBond = 5,
    kCatSpot = 6
};

struct CatalogEntry {
    char code[48]{};
    char name[36]{};
    char product[16]{};
    char exchange[9]{};
    int32_t tick4{0};  // PriceTick x 10000, 0 when the counter did not report one
    int32_t mult{0};   // VolumeMultiple
    uint8_t klass{kCatOther};
    uint8_t opt_type{0};  // 0 none, 1 call, 2 put
    uint8_t pad[2]{};
    char underlying[24]{};  // option underlying contract code
    char expiry[10]{};      // option expiry date, YYYYMMDD
    int32_t strike4{0};     // StrikePrice x 10000
    int32_t pad2{0};
};

inline const char* catalog_opt_type_name(uint8_t t) noexcept {
    return t == 1 ? "call" : t == 2 ? "put" : "";
}

// An instrument is exercisable only when the counter catalog says option or
// the configured instrument spec does. Either authority is enough; an unknown
// code in both is not an option.
inline bool catalog_or_spec_is_option(const CatalogEntry* ce, bool spec_is_option) noexcept {
    return (ce && ce->klass == kCatOption) || spec_is_option;
}

class InstrumentCatalog {
public:
    void begin() noexcept {
        seq_.fetch_add(1, std::memory_order_acq_rel);
        count_.store(0, std::memory_order_relaxed);
        dropped_.store(0, std::memory_order_relaxed);
        ready_.store(0, std::memory_order_relaxed);
    }

    bool add(const CatalogEntry& e) noexcept {
        const uint32_t n = count_.load(std::memory_order_relaxed);
        if (n >= static_cast<uint32_t>(kCatalogCap)) {
            dropped_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        row_[n] = e;
        count_.store(n + 1, std::memory_order_relaxed);
        return true;
    }

    // Publishes the finished catalog. Readers that already saw the old version
    // restart because seq changes.
    void finish() noexcept {
        ready_.store(1, std::memory_order_release);
        seq_.fetch_add(1, std::memory_order_acq_rel);
    }

    // Aborts an attempt that failed midway; nothing becomes visible.
    void abort() noexcept {
        count_.store(0, std::memory_order_relaxed);
        ready_.store(0, std::memory_order_relaxed);
        seq_.fetch_add(1, std::memory_order_acq_rel);
    }

    bool ready() const noexcept { return ready_.load(std::memory_order_acquire) != 0; }
    uint32_t count() const noexcept { return count_.load(std::memory_order_acquire); }
    uint32_t dropped() const noexcept { return dropped_.load(std::memory_order_relaxed); }
    uint64_t version() const noexcept { return seq_.load(std::memory_order_acquire); }
    const CatalogEntry& at(uint32_t i) const noexcept { return row_[i]; }

private:
    alignas(64) std::atomic<uint64_t> seq_{0};
    std::atomic<uint32_t> count_{0};
    std::atomic<uint32_t> dropped_{0};
    std::atomic<uint8_t> ready_{0};
    uint8_t pad_[55]{};
    alignas(64) CatalogEntry row_[kCatalogCap];
};

inline const char* catalog_class_name(uint8_t k) noexcept {
    switch (k) {
        case kCatFuture: return "future";
        case kCatOption: return "option";
        case kCatStock: return "astock";
        case kCatFund: return "etf";
        case kCatBond: return "bond";
        case kCatSpot: return "spot";
        default: return "other";
    }
}

namespace catalog_detail {

inline char lower_ascii(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

inline bool starts_with_ci(const char* s, const char* t) noexcept {
    for (; *t; ++s, ++t) {
        if (!*s || lower_ascii(*s) != lower_ascii(*t)) return false;
    }
    return true;
}

inline bool contains_ci(const char* s, const char* t) noexcept {
    if (!*t) return true;
    for (; *s; ++s) {
        if (starts_with_ci(s, t)) return true;
    }
    return false;
}

// True when both are equal ignoring ASCII case.
inline bool equal_ci(const char* a, const char* b) noexcept {
    for (; *a && *b; ++a, ++b) {
        if (lower_ascii(*a) != lower_ascii(*b)) return false;
    }
    return *a == *b;
}

struct Query {
    char text[96]{};
    char tok[4][24]{};
    int ntok{0};
};

inline void parse_query(const char* in, Query& q) noexcept {
    int n = 0;
    while (in && *in == ' ') ++in;
    while (in && *in && n + 1 < static_cast<int>(sizeof q.text)) q.text[n++] = *in++;
    q.text[n] = 0;
    int ti = 0;
    const char* p = q.text;
    while (*p && ti < 4) {
        while (*p == ' ') ++p;
        if (!*p) break;
        int k = 0;
        while (*p && *p != ' ' && k + 1 < static_cast<int>(sizeof q.tok[0])) q.tok[ti][k++] = *p++;
        q.tok[ti][k] = 0;
        ++ti;
    }
    q.ntok = ti;
}

// Lower score ranks first. Exact code beats code prefix, prefix beats a
// substring, and a product/exchange/name hit comes last.
inline int score_entry(const CatalogEntry& e, const Query& q) noexcept {
    if (q.ntok == 0) return -1;
    const char* code = e.code;
    const char* product = e.product;
    const char* exchange = e.exchange;
    const char* name = e.name;
    if (q.ntok == 1) {
        const char* t = q.tok[0];
        if (equal_ci(code, t)) return 0;
        // A product query ("au", "m", "rb") should lead with that product's
        // contracts, not with another product whose code merely starts with it.
        if (equal_ci(product, t)) return 1;
        if (starts_with_ci(code, t)) return 2;
        if (contains_ci(code, t)) return 3;
        if (starts_with_ci(product, t)) return 4;
        if (contains_ci(product, t)) return 5;
        if (contains_ci(name, t)) return 6;
        if (contains_ci(exchange, t)) return 7;
        return -1;
    }
    char hay[160];
    int n = 0;
    const char* parts[4] = {code, product, exchange, name};
    for (const char* part : parts) {
        for (const char* s = part; *s && n + 1 < static_cast<int>(sizeof hay); ++s) hay[n++] = *s;
        if (n + 1 < static_cast<int>(sizeof hay)) hay[n++] = ' ';
    }
    hay[n] = 0;
    for (int i = 0; i < q.ntok; ++i) {
        if (!contains_ci(hay, q.tok[i])) return -1;
    }
    return 7;
}

// Insertion keeps the best `cap` indices; cap is small (the HTTP limit).
inline int compare_ci(const char* a, const char* b) noexcept {
    for (; *a && *b; ++a, ++b) {
        const char ca = lower_ascii(*a);
        const char cb = lower_ascii(*b);
        if (ca != cb) return ca < cb ? -1 : 1;
    }
    if (*a == *b) return 0;
    return *a ? 1 : -1;
}

inline bool better(const CatalogEntry& a, int sa, const CatalogEntry& b, int sb) noexcept {
    if (sa != sb) return sa < sb;
    const std::size_t la = std::strlen(a.code);
    const std::size_t lb = std::strlen(b.code);
    if (la != lb) return la < lb;
    return compare_ci(a.code, b.code) < 0;
}

}  // namespace catalog_detail

// Returns up to `cap` row indices, best match first. `out` maps a row index to
// the caller's numeric name; unchanged when the catalog is not published yet.
inline int catalog_search(const InstrumentCatalog& cat, const char* query, int* out, int cap) noexcept {
    if (!out || cap <= 0 || !query) return 0;
    catalog_detail::Query q{};
    catalog_detail::parse_query(query, q);
    if (q.ntok == 0) return 0;
    for (int attempt = 0; attempt < 3; ++attempt) {
        const uint64_t s1 = cat.version();
        if ((s1 & 1u) != 0) continue;
        if (!cat.ready()) return 0;
        const uint32_t total = cat.count();
        int bn = 0;
        int score[64];
        const int keep = cap < 64 ? cap : 64;
        for (uint32_t i = 0; i < total; ++i) {
            const CatalogEntry& e = cat.at(i);
            const int sc = catalog_detail::score_entry(e, q);
            if (sc < 0) continue;
            int pos = bn;
            if (bn < keep) {
                ++bn;
            } else {
                if (!catalog_detail::better(e, sc, cat.at(static_cast<uint32_t>(out[bn - 1])), score[bn - 1]))
                    continue;
                pos = bn - 1;
            }
            while (pos > 0) {
                const CatalogEntry& prev = cat.at(static_cast<uint32_t>(out[pos - 1]));
                if (!catalog_detail::better(e, sc, prev, score[pos - 1])) break;
                out[pos] = out[pos - 1];
                score[pos] = score[pos - 1];
                --pos;
            }
            out[pos] = static_cast<int>(i);
            score[pos] = sc;
        }
        (void)keep;
        if (cat.version() == s1) return bn;
    }
    return 0;
}

}  // namespace pitlane
