#pragma once

// Three day-end verifications: position, trade cost, and unit NAV.
//
// Position compares the clearing book with the broker's position API at
// account, symbol, and long/short granularity; the difference is broker minus
// clearing. Trade cost compares the commission booked by clearing with the
// broker settlement statement at account and symbol. Unit NAV compares the
// clearing unit NAV, cumulative NAV, and share count with custody, in ppm and
// share units.
//
// Each table is fixed open addressing. A caller adds its own side and the
// counterpart, then asks for the differences against a tolerance. Missing
// counterpart rows are reported rather than silently treated as equal, so an
// incomplete broker or custody file fails the check. Nothing allocates.

#include <cstdint>

namespace pitlane {

struct VerifySum {
    int checked{0};
    int bad{0};
    int missing{0};
    int64_t abs_diff{0};
    int64_t worst{0};
};

namespace verify_detail {

inline int64_t abs64(int64_t v) noexcept {
    return v == INT64_MIN ? INT64_MAX : (v < 0 ? -v : v);
}

inline int64_t sat_add(int64_t a, int64_t b) noexcept {
    if (b > 0 && a > INT64_MAX - b) return INT64_MAX;
    if (b < 0 && a < INT64_MIN - b) return INT64_MIN;
    return a + b;
}

inline uint64_t mix(uint64_t h, uint64_t v) noexcept {
    v ^= v >> 33;
    v *= 0xff51afd7ed558ccdull;
    v ^= v >> 33;
    v *= 0xc4ceb9fe1a85ec53ull;
    v ^= v >> 33;
    return h ^ (v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2));
}

inline int64_t hash3(uint32_t a, uint32_t b, uint32_t c, uint8_t d = 0) noexcept {
    uint64_t h = a;
    h = mix(h, b);
    h = mix(h, c);
    h = mix(h, d);
    return static_cast<int64_t>(h & 0x7fffffffffffffffull);
}

inline void note(VerifySum& s, int64_t diff, bool bad) noexcept {
    const int64_t a = abs64(diff);
    s.abs_diff = sat_add(s.abs_diff, a);
    if (a > s.worst) s.worst = a;
    if (bad) ++s.bad;
}

}  // namespace verify_detail

enum VerifyDir : uint8_t {
    kVerifyLong = 1,
    kVerifyShort = 2,
    kVerifyNet = 3,
};

struct PositionKey {
    uint32_t product{0};
    uint32_t account{0};
    uint32_t name{0};
    uint8_t dir{kVerifyLong};
};

inline bool operator==(const PositionKey& a, const PositionKey& b) noexcept {
    return a.product == b.product && a.account == b.account && a.name == b.name && a.dir == b.dir;
}

struct PositionDiff {
    PositionKey key{};
    int64_t clearing_qty{0};
    int64_t broker_qty{0};
    int64_t diff{0};
    bool has_clearing{false};
    bool has_broker{false};
    bool bad{false};
};

template <int Cap = 256>
class PositionVerify {
public:
    static_assert(Cap >= 2 && (Cap & (Cap - 1)) == 0, "position verify capacity");

    void clear() noexcept {
        n_ = 0;
        for (int i = 0; i < Cap; ++i) slot_[i] = -1;
    }

    int size() const noexcept { return n_; }

    bool add_clearing(uint32_t product, uint32_t account, uint32_t name, uint8_t dir, int64_t qty) noexcept {
        return add(product, account, name, dir, qty, true);
    }

    bool add_broker(uint32_t product, uint32_t account, uint32_t name, uint8_t dir, int64_t qty) noexcept {
        return add(product, account, name, dir, qty, false);
    }

    // Writes mismatched rows (or every row when `only_bad` is false).
    int diff(int64_t tol, PositionDiff* out, int cap, VerifySum* sum = nullptr,
             bool only_bad = true) const noexcept {
        VerifySum local{};
        int k = 0;
        for (int i = 0; i < n_; ++i) {
            const Row& r = rows_[i];
            PositionDiff d{};
            d.key = r.key;
            d.clearing_qty = r.clearing;
            d.broker_qty = r.broker;
            d.diff = r.broker - r.clearing;
            d.has_clearing = r.has_clearing;
            d.has_broker = r.has_broker;
            d.bad = !r.has_clearing || !r.has_broker || verify_detail::abs64(d.diff) > tol;
            ++local.checked;
            verify_detail::note(local, d.diff, d.bad);
            if (d.bad && (!d.has_clearing || !d.has_broker)) ++local.missing;
            if (out && k < cap && (!only_bad || d.bad)) out[k++] = d;
        }
        if (sum) *sum = local;
        return k;
    }

private:
    struct Row {
        PositionKey key{};
        int64_t clearing{0};
        int64_t broker{0};
        bool has_clearing{false};
        bool has_broker{false};
    };

    bool add(uint32_t product, uint32_t account, uint32_t name, uint8_t dir, int64_t qty,
             bool clearing) noexcept {
        if (product == 0 || account == 0 || name == 0 || dir == 0) return false;
        const PositionKey key{product, account, name, dir};
        int idx = find(key);
        if (idx < 0) {
            if (n_ >= Cap) return false;
            idx = n_++;
            rows_[idx] = Row{};
            rows_[idx].key = key;
            store(idx);
        }
        Row& r = rows_[idx];
        if (clearing) {
            r.clearing = qty;
            r.has_clearing = true;
        } else {
            r.broker = qty;
            r.has_broker = true;
        }
        return true;
    }

    int find(const PositionKey& key) const noexcept {
        const uint32_t start =
            static_cast<uint32_t>(verify_detail::hash3(key.product, key.account, key.name, key.dir)) & (Cap - 1);
        for (int step = 0; step < Cap; ++step) {
            const uint32_t s = (start + static_cast<uint32_t>(step)) & (Cap - 1);
            const int idx = slot_[s];
            if (idx < 0) return -1;
            if (rows_[idx].key == key) return idx;
        }
        return -1;
    }

    void store(int idx) noexcept {
        const PositionKey& key = rows_[idx].key;
        const uint32_t start =
            static_cast<uint32_t>(verify_detail::hash3(key.product, key.account, key.name, key.dir)) & (Cap - 1);
        for (int step = 0; step < Cap; ++step) {
            const uint32_t s = (start + static_cast<uint32_t>(step)) & (Cap - 1);
            if (slot_[s] < 0) {
                slot_[s] = idx;
                return;
            }
        }
    }

    Row rows_[Cap]{};
    int slot_[Cap]{};
    int n_{0};
};

struct CostKey {
    uint32_t product{0};
    uint32_t account{0};
    uint32_t name{0};
};

inline bool operator==(const CostKey& a, const CostKey& b) noexcept {
    return a.product == b.product && a.account == b.account && a.name == b.name;
}

struct CostDiff {
    CostKey key{};
    int64_t clearing{0};
    int64_t broker{0};
    int64_t diff{0};
    bool has_clearing{false};
    bool has_broker{false};
    bool bad{false};
};

template <int Cap = 256>
class CostVerify {
public:
    static_assert(Cap >= 2 && (Cap & (Cap - 1)) == 0, "cost verify capacity");

    void clear() noexcept {
        n_ = 0;
        for (int i = 0; i < Cap; ++i) slot_[i] = -1;
    }

    int size() const noexcept { return n_; }

    bool add_clearing(uint32_t product, uint32_t account, uint32_t name, int64_t money) noexcept {
        return add(product, account, name, money, true);
    }
    bool add_broker(uint32_t product, uint32_t account, uint32_t name, int64_t money) noexcept {
        return add(product, account, name, money, false);
    }

    int diff(int64_t tol, CostDiff* out, int cap, VerifySum* sum = nullptr,
             bool only_bad = false) const noexcept {
        VerifySum local{};
        int k = 0;
        for (int i = 0; i < n_; ++i) {
            const Row& r = rows_[i];
            CostDiff d{};
            d.key = r.key;
            d.clearing = r.clearing;
            d.broker = r.broker;
            d.diff = r.broker - r.clearing;
            d.has_clearing = r.has_clearing;
            d.has_broker = r.has_broker;
            d.bad = !r.has_clearing || !r.has_broker || verify_detail::abs64(d.diff) > tol;
            ++local.checked;
            verify_detail::note(local, d.diff, d.bad);
            if (d.bad && (!d.has_clearing || !d.has_broker)) ++local.missing;
            if (out && k < cap && (!only_bad || d.bad)) out[k++] = d;
        }
        if (sum) *sum = local;
        return k;
    }

private:
    struct Row {
        CostKey key{};
        int64_t clearing{0};
        int64_t broker{0};
        bool has_clearing{false};
        bool has_broker{false};
    };

    bool add(uint32_t product, uint32_t account, uint32_t name, int64_t money, bool clearing) noexcept {
        if (product == 0 || account == 0) return false;
        const CostKey key{product, account, name};
        int idx = find(key);
        if (idx < 0) {
            if (n_ >= Cap) return false;
            idx = n_++;
            rows_[idx] = Row{};
            rows_[idx].key = key;
            store(idx);
        }
        Row& r = rows_[idx];
        if (clearing) {
            r.clearing = money;
            r.has_clearing = true;
        } else {
            r.broker = money;
            r.has_broker = true;
        }
        return true;
    }

    int find(const CostKey& key) const noexcept {
        const uint32_t start = static_cast<uint32_t>(verify_detail::hash3(key.product, key.account, key.name)) &
                               (Cap - 1);
        for (int step = 0; step < Cap; ++step) {
            const uint32_t s = (start + static_cast<uint32_t>(step)) & (Cap - 1);
            const int idx = slot_[s];
            if (idx < 0) return -1;
            if (rows_[idx].key == key) return idx;
        }
        return -1;
    }

    void store(int idx) noexcept {
        const CostKey& key = rows_[idx].key;
        const uint32_t start = static_cast<uint32_t>(verify_detail::hash3(key.product, key.account, key.name)) &
                               (Cap - 1);
        for (int step = 0; step < Cap; ++step) {
            const uint32_t s = (start + static_cast<uint32_t>(step)) & (Cap - 1);
            if (slot_[s] < 0) {
                slot_[s] = idx;
                return;
            }
        }
    }

    Row rows_[Cap]{};
    int slot_[Cap]{};
    int n_{0};
};

struct UnitNavKey {
    uint32_t product{0};
};

inline bool operator==(const UnitNavKey& a, const UnitNavKey& b) noexcept { return a.product == b.product; }

struct UnitNavDiff {
    uint32_t product{0};
    int64_t clearing_unit_ppm{0};
    int64_t clearing_accu_ppm{0};
    int64_t clearing_share{0};
    int64_t custody_unit_ppm{0};
    int64_t custody_accu_ppm{0};
    int64_t custody_share{0};
    int64_t unit_diff_ppm{0};
    int64_t accu_diff_ppm{0};
    int64_t share_diff{0};
    bool has_custody{false};
    bool bad{false};
};

template <int Cap = 128>
class UnitNavVerify {
public:
    static_assert(Cap >= 2 && (Cap & (Cap - 1)) == 0, "nav verify capacity");

    void clear() noexcept {
        n_ = 0;
        for (int i = 0; i < Cap; ++i) slot_[i] = -1;
    }

    int size() const noexcept { return n_; }

    bool add_clearing(uint32_t product, int64_t unit_ppm, int64_t accu_ppm, int64_t share) noexcept {
        return add(product, unit_ppm, accu_ppm, share, true);
    }
    bool add_custody(uint32_t product, int64_t unit_ppm, int64_t accu_ppm, int64_t share) noexcept {
        return add(product, unit_ppm, accu_ppm, share, false);
    }

    int diff(int64_t unit_tol_ppm, int64_t share_tol, UnitNavDiff* out, int cap,
             VerifySum* sum = nullptr) const noexcept {
        VerifySum local{};
        int k = 0;
        for (int i = 0; i < n_; ++i) {
            const Row& r = rows_[i];
            UnitNavDiff d{};
            d.product = r.key.product;
            d.clearing_unit_ppm = r.clearing_unit;
            d.clearing_accu_ppm = r.clearing_accu;
            d.clearing_share = r.clearing_share;
            d.custody_unit_ppm = r.custody_unit;
            d.custody_accu_ppm = r.custody_accu;
            d.custody_share = r.custody_share;
            d.unit_diff_ppm = r.custody_unit - r.clearing_unit;
            d.accu_diff_ppm = r.custody_accu - r.clearing_accu;
            d.share_diff = r.custody_share - r.clearing_share;
            d.has_custody = r.has_custody;
            d.bad = !r.has_custody || verify_detail::abs64(d.unit_diff_ppm) > unit_tol_ppm ||
                    verify_detail::abs64(d.accu_diff_ppm) > unit_tol_ppm ||
                    verify_detail::abs64(d.share_diff) > share_tol;
            ++local.checked;
            verify_detail::note(local, d.unit_diff_ppm, d.bad);
            if (!r.has_custody) ++local.missing;
            if (out && k < cap) out[k++] = d;
        }
        if (sum) *sum = local;
        return k;
    }

private:
    struct Row {
        UnitNavKey key{};
        int64_t clearing_unit{0};
        int64_t clearing_accu{0};
        int64_t clearing_share{0};
        int64_t custody_unit{0};
        int64_t custody_accu{0};
        int64_t custody_share{0};
        bool has_custody{false};
    };

    bool add(uint32_t product, int64_t unit_ppm, int64_t accu_ppm, int64_t share, bool clearing) noexcept {
        if (product == 0) return false;
        const UnitNavKey key{product};
        int idx = find(key);
        if (idx < 0) {
            if (n_ >= Cap) return false;
            idx = n_++;
            rows_[idx] = Row{};
            rows_[idx].key = key;
            store(idx);
        }
        Row& r = rows_[idx];
        if (clearing) {
            r.clearing_unit = unit_ppm;
            r.clearing_accu = accu_ppm;
            r.clearing_share = share;
        } else {
            r.custody_unit = unit_ppm;
            r.custody_accu = accu_ppm;
            r.custody_share = share;
            r.has_custody = true;
        }
        return true;
    }

    int find(const UnitNavKey& key) const noexcept {
        const uint32_t start = static_cast<uint32_t>(verify_detail::hash3(key.product, 0, 0)) & (Cap - 1);
        for (int step = 0; step < Cap; ++step) {
            const uint32_t s = (start + static_cast<uint32_t>(step)) & (Cap - 1);
            const int idx = slot_[s];
            if (idx < 0) return -1;
            if (rows_[idx].key == key) return idx;
        }
        return -1;
    }

    void store(int idx) noexcept {
        const uint32_t start = static_cast<uint32_t>(verify_detail::hash3(rows_[idx].key.product, 0, 0)) &
                               (Cap - 1);
        for (int step = 0; step < Cap; ++step) {
            const uint32_t s = (start + static_cast<uint32_t>(step)) & (Cap - 1);
            if (slot_[s] < 0) {
                slot_[s] = idx;
                return;
            }
        }
    }

    Row rows_[Cap]{};
    int slot_[Cap]{};
    int n_{0};
};

}  // namespace pitlane
