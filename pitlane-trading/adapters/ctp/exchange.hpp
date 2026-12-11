#pragma once

// CTP exchange id for an instrument code.
//
// CThostFtdcInputOrderField.ExchangeID is validated by the counter (error 148
// when missing), so every order carries the venue of its product. The table is
// sorted by product prefix and searched in seven comparisons; it covers futures,
// their options (same prefix, e.g. au2602C600), and the new GFEX/INE products.
// A code outside the table yields an empty id and is left for the counter to
// reject explicitly instead of being guessed.

#include <cstring>

namespace pitlane {
namespace trading {

inline char ctp_exchange_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

struct CtpProductExchange {
    const char* product;
    const char* exchange;
};

inline constexpr CtpProductExchange kCtpProductExchanges[] = {
    {"a", "DCE"},   {"ad", "SHFE"},  {"ag", "SHFE"},  {"al", "SHFE"},  {"ao", "SHFE"},  {"ap", "CZCE"},
    {"au", "SHFE"}, {"b", "DCE"},    {"bb", "DCE"},   {"bc", "INE"},   {"br", "SHFE"},  {"bu", "SHFE"},
    {"c", "DCE"},   {"cf", "CZCE"},  {"cj", "CZCE"},  {"cs", "DCE"},   {"cu", "SHFE"},  {"cy", "CZCE"},
    {"eb", "DCE"},  {"ec", "INE"},   {"eg", "DCE"},   {"fb", "DCE"},   {"fg", "CZCE"},  {"fu", "SHFE"},
    {"hc", "SHFE"}, {"ho", "CFFEX"}, {"i", "DCE"},    {"ic", "CFFEX"}, {"if", "CFFEX"}, {"ih", "CFFEX"},
    {"im", "CFFEX"},{"io", "CFFEX"}, {"j", "DCE"},    {"jd", "DCE"},   {"jm", "DCE"},   {"jr", "CZCE"},
    {"l", "DCE"},   {"lc", "GFEX"},  {"lg", "DCE"},   {"lh", "DCE"},   {"lr", "CZCE"},  {"lu", "INE"},
    {"m", "DCE"},   {"ma", "CZCE"},  {"mo", "CFFEX"}, {"ni", "SHFE"},  {"nr", "INE"},   {"oi", "CZCE"},
    {"p", "DCE"},   {"pb", "SHFE"},  {"pf", "CZCE"},  {"pg", "DCE"},   {"pk", "CZCE"},  {"pl", "CZCE"},
    {"pm", "CZCE"}, {"pp", "DCE"},   {"pr", "CZCE"},  {"ps", "GFEX"},  {"px", "CZCE"},  {"rb", "SHFE"},
    {"ri", "CZCE"}, {"rm", "CZCE"},  {"rr", "DCE"},   {"rs", "CZCE"},  {"ru", "SHFE"},  {"sa", "CZCE"},
    {"sc", "INE"},  {"sf", "CZCE"},  {"sh", "CZCE"},  {"si", "GFEX"},  {"sm", "CZCE"},  {"sn", "SHFE"},
    {"sp", "SHFE"}, {"sr", "CZCE"},  {"ss", "SHFE"},  {"t", "CFFEX"},  {"ta", "CZCE"},  {"tf", "CFFEX"},
    {"tl", "CFFEX"},{"ts", "CFFEX"}, {"ur", "CZCE"},  {"v", "DCE"},    {"wh", "CZCE"},  {"wr", "SHFE"},
    {"y", "DCE"},   {"zc", "CZCE"},  {"zn", "SHFE"},
};

inline const char* ctp_exchange_of(const char* code) noexcept {
    if (!code || !code[0]) return "";
    char prod[4]{};
    int n = 0;
    while (n < 3 && code[n]) {
        const char c = code[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) break;
        prod[n] = ctp_exchange_lower(c);
        ++n;
    }
    if (n == 0) return "";
    prod[n] = 0;
    int lo = 0;
    int hi = static_cast<int>(sizeof kCtpProductExchanges / sizeof kCtpProductExchanges[0]) - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const int cmp = std::strcmp(prod, kCtpProductExchanges[mid].product);
        if (cmp == 0) return kCtpProductExchanges[mid].exchange;
        if (cmp < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return "";
}

} // namespace trading
} // namespace pitlane
