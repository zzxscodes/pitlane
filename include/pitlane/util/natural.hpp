#pragma once

#include <cstdint>
#include <cstddef>

namespace pitlane {

// Natural ordering for instrument codes: digit runs compare as numbers, so
// "au2602" sorts after "au1002" and "a2" before "a10". Non-digit bytes compare
// bytewise. Leading zeros do not change the value; the shorter run wins a tie.
inline int natural_compare(const char* a, const char* b) noexcept {
    if (a == b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    std::size_t i = 0;
    std::size_t j = 0;
    while (a[i] && b[j]) {
        const unsigned char ca = static_cast<unsigned char>(a[i]);
        const unsigned char cb = static_cast<unsigned char>(b[j]);
        const bool da = ca >= '0' && ca <= '9';
        const bool db = cb >= '0' && cb <= '9';
        if (da && db) {
            const std::size_t sa = i;
            const std::size_t sb = j;
            while (a[i] == '0') ++i;
            while (b[j] == '0') ++j;
            std::size_t ea = i;
            std::size_t eb = j;
            while (a[ea] >= '0' && a[ea] <= '9') ++ea;
            while (b[eb] >= '0' && b[eb] <= '9') ++eb;
            const std::size_t la = ea - i;
            const std::size_t lb = eb - j;
            if (la != lb) return la < lb ? -1 : 1;
            for (std::size_t k = 0; k < la; ++k) {
                if (a[i + k] != b[j + k]) return a[i + k] < b[j + k] ? -1 : 1;
            }
            // Equal numeric value: fewer leading zeros sorts first.
            if (i - sa != j - sb) return (i - sa) < (j - sb) ? -1 : 1;
            i = ea;
            j = eb;
            continue;
        }
        if (ca != cb) return ca < cb ? -1 : 1;
        ++i;
        ++j;
    }
    if (a[i]) return 1;
    if (b[j]) return -1;
    return 0;
}

// Parses "YYYY-MM-DD[ T]HH:MM[:SS[.frac]]" as UTC microseconds since the Unix
// epoch. Returns false on malformed input or an out-of-range field. Missing
// seconds default to zero; up to six fractional digits are accepted.
inline bool parse_datetime_us(const char* s, int64_t& out_us) noexcept {
    if (!s) return false;
    auto digits = [](const char* p, int n, int& v) noexcept {
        v = 0;
        for (int k = 0; k < n; ++k) {
            const char c = p[k];
            if (c < '0' || c > '9') return false;
            v = v * 10 + (c - '0');
        }
        return true;
    };
    auto leap = [](int y) noexcept {
        return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
    };
    int y = 0;
    int mo = 0;
    int d = 0;
    int h = 0;
    int mi = 0;
    int se = 0;
    if (!digits(s, 4, y) || s[4] != '-' || !digits(s + 5, 2, mo) || s[7] != '-' || !digits(s + 8, 2, d)) return false;
    const char sep = s[10];
    if (sep != ' ' && sep != 'T') return false;
    if (!digits(s + 11, 2, h) || s[13] != ':' || !digits(s + 14, 2, mi)) return false;
    const char* p = s + 16;
    if (*p == ':') {
        if (!digits(p + 1, 2, se)) return false;
        p += 3;
    }
    int64_t frac_us = 0;
    if (*p == '.') {
        ++p;
        int nd = 0;
        while (nd < 6 && p[nd] >= '0' && p[nd] <= '9') {
            frac_us = frac_us * 10 + (p[nd] - '0');
            ++nd;
        }
        if (nd == 0) return false;
        while (nd < 6) {
            frac_us *= 10;
            ++nd;
        }
        p += nd;
    }
    if (*p) return false;
    if (y < 1 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 59) return false;
    static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const int dim = mo == 2 && leap(y) ? 29 : kDays[mo - 1];
    if (d > dim) return false;

    // Days from civil (Howard Hinnant's algorithm), 1970-01-01 == 0.
    int yy = y;
    const int mm = mo;
    yy -= mm <= 2 ? 1 : 0;
    const int era = (yy >= 0 ? yy : yy - 399) / 400;
    const int yoe = yy - era * 400;
    const int doy = (153 * (mm + (mm > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const int64_t days = static_cast<int64_t>(era) * 146097 + doe - 719468;

    const int64_t secs = days * 86400 + h * 3600 + mi * 60 + se;
    out_us = secs * 1000000 + frac_us;
    return true;
}

// Parses a signed decimal into millionths: "12.3456" -> 12345600. Up to six
// fractional digits are accepted; extra digits must be zero or parsing fails.
inline bool parse_decimal_ppm(const char* s, int64_t& out_ppm) noexcept {
    if (!s || !*s) return false;
    bool neg = false;
    std::size_t i = 0;
    if (s[0] == '+' || s[0] == '-') {
        neg = s[0] == '-';
        i = 1;
    }
    if (s[i] < '0' || s[i] > '9') return false;
    __extension__ typedef __int128 dec_i128;
    dec_i128 whole = 0;
    std::size_t digits = 0;
    while (s[i] >= '0' && s[i] <= '9') {
        whole = whole * 10 + (s[i] - '0');
        ++i;
        if (++digits > 18) return false;
    }
    dec_i128 frac = 0;
    int fd = 0;
    if (s[i] == '.') {
        ++i;
        while (s[i] >= '0' && s[i] <= '9') {
            if (fd < 6) {
                frac = frac * 10 + (s[i] - '0');
                ++fd;
            } else if (s[i] != '0') {
                return false;
            }
            ++i;
        }
        if (fd == 0) return false;
    }
    if (s[i]) return false;
    while (fd < 6) {
        frac *= 10;
        ++fd;
    }
    dec_i128 v = whole * 1000000 + frac;
    if (neg) v = -v;
    if (v > static_cast<dec_i128>(INT64_MAX) || v < static_cast<dec_i128>(INT64_MIN)) return false;
    out_ppm = static_cast<int64_t>(v);
    return true;
}

}  // namespace pitlane
