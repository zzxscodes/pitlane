#pragma once

// ETF creation and redemption expansion from a basket file.
//
// One creation unit delivers or receives the listed component quantities.
// cash_sub_sign: 0 forbid (must deliver shares), 1 allow, 2 must substitute
// cash, 3 refund later. Cross-market names and missing delivery become cash
// substitution at the component mark, with premium on creation and discount
// on redemption. Same-market shortfalls become a T cash-sub quantity and a
// T+2 cover quantity. Estimate cash is booked on T; the next-day cash
// difference replaces it when supplied. Transfer fee on delivered shares is
// 250 ppm of quantity at a 1.00 cash unit.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pitlane {

inline constexpr int kEtfMaxLegs = 64;
inline constexpr int64_t kEtfPxScale = 10000;
inline constexpr int64_t kEtfTransferPpm = 250;

enum EtfCashSub : uint8_t {
    kEtfSubForbid = 0,
    kEtfSubAllow = 1,
    kEtfSubMust = 2,
    kEtfSubRefund = 3,
};

struct EtfBasket {
    uint32_t name{0};
    int64_t min_units{0};
    int64_t estimate_cash{0};  // cash units
    int64_t cash_dif{0};
    int64_t next_cash_dif{0};
    uint8_t has_next_dif{0};
};

struct EtfComp {
    uint32_t name{0};
    int64_t qty{0};
    uint8_t cash_sub{kEtfSubAllow};
    int64_t premium_ppm{0};
    int64_t discount_ppm{0};
    int64_t purchase_sub{0};
    int64_t redemption_sub{0};
    int64_t px{0};
    int64_t delivered{0};  // shares already delivered, 0 means full delivery
    uint8_t cross_market{0};
};

struct EtfLeg {
    uint32_t name{0};
    uint8_t side{0};  // 1 buy, 2 sell
    int64_t qty{0};
    int64_t px{0};
    int64_t cash{0};
    int64_t fee{0};
    uint8_t cash_sub{0};
    uint8_t t2_cover{0};
};

struct EtfPrOut {
    int baskets{0};
    int64_t etf_qty{0};
    int64_t estimate_cash{0};
    int64_t cash_dif_used{0};
    int64_t cash_sub{0};
    int64_t transfer_fee{0};
    int64_t net_cash{0};
    int legs{0};
    EtfLeg leg[kEtfMaxLegs]{};
};

namespace etf_detail {

inline int64_t sat_mul(int64_t a, int64_t b) noexcept {
    if (a == 0 || b == 0) return 0;
    const bool neg = (a < 0) != (b < 0);
    const uint64_t ua = a < 0 ? static_cast<uint64_t>(-(a + 1)) + 1u : static_cast<uint64_t>(a);
    const uint64_t ub = b < 0 ? static_cast<uint64_t>(-(b + 1)) + 1u : static_cast<uint64_t>(b);
    if (ua > static_cast<uint64_t>(INT64_MAX) / ub) return neg ? INT64_MIN : INT64_MAX;
    const int64_t v = static_cast<int64_t>(ua * ub);
    return neg ? -v : v;
}

inline void trim(char* s) noexcept {
    if (!s) return;
    char* b = s;
    while (*b == ' ' || *b == '\t' || *b == '\r' || *b == '\n') ++b;
    if (b != s) std::memmove(s, b, std::strlen(b) + 1);
    std::size_t n = std::strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
}

inline int split(char* line, char** cells, int cap) noexcept {
    int n = 0;
    char* p = line;
    while (n < cap) {
        cells[n++] = p;
        char* c = std::strchr(p, ',');
        if (!c) break;
        *c = 0;
        p = c + 1;
    }
    return n;
}

}  // namespace etf_detail

inline bool etf_expand(const EtfBasket& basket, const EtfComp* comps, int ncomp, int64_t units, bool purchase,
                       EtfPrOut& out) noexcept {
    using namespace etf_detail;
    out = EtfPrOut{};
    if (basket.min_units <= 0 || units <= 0 || units % basket.min_units != 0 || !comps || ncomp <= 0)
        return false;
    const int64_t baskets = units / basket.min_units;
    out.baskets = static_cast<int>(baskets);
    out.etf_qty = units;
    const bool use_dif = basket.has_next_dif != 0;
    const int64_t cash_piece = use_dif ? basket.next_cash_dif : basket.estimate_cash;
    out.cash_dif_used = use_dif ? basket.next_cash_dif : 0;
    out.estimate_cash = purchase ? -cash_piece * baskets : cash_piece * baskets;
    for (int i = 0; i < ncomp && out.legs < kEtfMaxLegs; ++i) {
        const EtfComp& c = comps[i];
        if (c.name == 0 || c.qty <= 0) continue;
        const int64_t need = c.qty * baskets;
        const bool force_cash = c.cross_market || c.cash_sub == kEtfSubMust || c.cash_sub == kEtfSubRefund;
        int64_t deliver = force_cash ? 0 : need;
        if (!force_cash && c.delivered > 0 && c.delivered < need) deliver = c.delivered;
        if (!force_cash && c.cash_sub == kEtfSubForbid) deliver = need;
        const int64_t shortfall = need - deliver;
        if (deliver > 0) {
            EtfLeg& lg = out.leg[out.legs++];
            lg.name = c.name;
            lg.side = purchase ? 2 : 1;  // creation delivers shares out; redemption receives them
            lg.qty = deliver;
            lg.px = 0;
            lg.fee = deliver * kEtfTransferPpm / 1000000;  // 0.00025 * qty at 1.00
            out.transfer_fee += lg.fee;
        }
        if (shortfall > 0) {
            int64_t cash = 0;
            if (c.px > 0) {
                cash = sat_mul(shortfall, c.px) / kEtfPxScale;
            } else if (purchase && c.purchase_sub > 0) {
                cash = c.purchase_sub * baskets;
            } else if (!purchase && c.redemption_sub > 0) {
                cash = c.redemption_sub * baskets;
            }
            const int64_t adj = purchase ? c.premium_ppm : c.discount_ppm;
            if (adj != 0) cash = cash + cash * adj / 1000000;
            EtfLeg& lg = out.leg[out.legs++];
            lg.name = c.name;
            lg.side = purchase ? 2 : 1;
            lg.qty = shortfall;
            lg.px = c.px;
            lg.cash = purchase ? -cash : cash;
            lg.cash_sub = 1;
            out.cash_sub += lg.cash;
            if (purchase && !c.cross_market && c.cash_sub != kEtfSubMust && out.legs < kEtfMaxLegs) {
                EtfLeg& t2 = out.leg[out.legs++];
                t2.name = c.name;
                t2.side = 1;
                t2.qty = shortfall;
                t2.px = c.px;
                t2.t2_cover = 1;
                t2.cash_sub = 1;
            }
        }
    }
    out.net_cash = out.estimate_cash + out.cash_sub - out.transfer_fee;
    return out.legs > 0 || out.estimate_cash != 0;
}

inline int etf_load_basket(const char* path, EtfBasket& basket, EtfComp* comps, int cap) noexcept {
    basket = EtfBasket{};
    if (!path || !path[0] || !comps || cap <= 0) return 0;
    std::FILE* f = std::fopen(path, "r");
    if (!f) return 0;
    char line[1024];
    int n = 0;
    bool header = false;
    while (std::fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '\n' || *p == '\r' || *p == '#') continue;
        char* eq = std::strchr(p, '=');
        char* comma = std::strchr(p, ',');
        if (eq && (!comma || eq < comma)) {
            *eq = 0;
            char* key = p;
            char* val = eq + 1;
            etf_detail::trim(key);
            etf_detail::trim(val);
            const int64_t v = std::strtoll(val, nullptr, 10);
            if (std::strcmp(key, "name") == 0) basket.name = static_cast<uint32_t>(v);
            else if (std::strcmp(key, "min_units") == 0) basket.min_units = v;
            else if (std::strcmp(key, "estimate_cash") == 0) basket.estimate_cash = v;
            else if (std::strcmp(key, "cash_dif") == 0) basket.cash_dif = v;
            else if (std::strcmp(key, "next_cash_dif") == 0) {
                basket.next_cash_dif = v;
                basket.has_next_dif = 1;
            }
            continue;
        }
        char buf[1024];
        std::snprintf(buf, sizeof buf, "%s", p);
        char* cells[16]{};
        const int nc = etf_detail::split(buf, cells, 16);
        for (int c = 0; c < nc; ++c) etf_detail::trim(cells[c]);
        if (!header) {
            header = true;
            char* e = nullptr;
            (void)std::strtoll(cells[0], &e, 10);
            if (e == cells[0] || *e != 0) continue;
        }
        if (n >= cap || nc < 2) continue;
        EtfComp& c = comps[n];
        c = EtfComp{};
        c.name = static_cast<uint32_t>(std::strtoul(cells[0], nullptr, 10));
        c.qty = std::strtoll(cells[1], nullptr, 10);
        if (nc > 2) c.cash_sub = static_cast<uint8_t>(std::strtol(cells[2], nullptr, 10));
        if (nc > 3) c.premium_ppm = std::strtoll(cells[3], nullptr, 10);
        if (nc > 4) c.discount_ppm = std::strtoll(cells[4], nullptr, 10);
        if (nc > 5) c.purchase_sub = std::strtoll(cells[5], nullptr, 10);
        if (nc > 6) c.redemption_sub = std::strtoll(cells[6], nullptr, 10);
        if (nc > 7) c.px = std::strtoll(cells[7], nullptr, 10);
        if (nc > 8) c.delivered = std::strtoll(cells[8], nullptr, 10);
        if (nc > 9) c.cross_market = cells[9][0] == '1' ? 1 : 0;
        if (c.name && c.qty > 0) ++n;
    }
    std::fclose(f);
    return n;
}

}  // namespace pitlane
