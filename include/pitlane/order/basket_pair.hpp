#pragma once

#include "pitlane/order/netting.hpp"

#include <cstdint>

namespace pitlane {

// Two-basket pairing: walks basket A in order and pairs each line with the
// first unmatched opposite-side line in basket B that shares account, counter
// and name. Matched quantity is the min of the two remainders; both sides
// shrink in place. Same-side counterparts are skipped. Nothing is allocated,
// and nothing is sent to a venue — remainders are what an operator exports.

struct BasketMatch {
    uint32_t acct{0};
    uint32_t counter{0};
    uint32_t name{0};
    uint8_t side_a{0};  // 1 buy, 2 sell
    uint8_t side_b{0};
    int64_t qty{0};
};

struct BasketPairReport {
    int64_t matched_qty{0};
    int matches{0};
    int remainder_a{0};
    int remainder_b{0};
    int same_side{0};
    int unpaired_a{0};
    int unpaired_b{0};
    int invalid{0};
};

template <int Cap>
class BasketPairBook {
public:
    static_assert(Cap >= 2 && Cap <= 256, "cap");

    void clear() noexcept {
        na_ = nb_ = 0;
        invalid_ = 0;
        for (int i = 0; i < Cap; ++i) {
            a_[i] = NetOrder{};
            b_[i] = NetOrder{};
            qa_[i] = 0;
            qb_[i] = 0;
        }
    }

    // Copies up to Cap rows. A bad side, zero quantity, or missing name/account
    // is skipped and counted in `invalid` of the next run. Returns how many
    // rows were accepted into the working set.
    int load_a(const NetOrder* rows, int n) noexcept { return load(a_, qa_, na_, rows, n); }
    int load_b(const NetOrder* rows, int n) noexcept { return load(b_, qb_, nb_, rows, n); }

    int rows_a() const noexcept { return na_; }
    int rows_b() const noexcept { return nb_; }

    // Writes matches in A-walk order, then the positive remainders of each
    // basket. Returns the number of matches written, or -1 when a buffer is
    // too small.
    int run(BasketMatch* matches, int mcap, NetOrder* rem_a, int rem_a_cap, int& rem_a_n, NetOrder* rem_b,
            int rem_b_cap, int& rem_b_n, BasketPairReport& report) const noexcept {
        report = BasketPairReport{};
        rem_a_n = 0;
        rem_b_n = 0;
        int64_t qa[Cap]{};
        int64_t qb[Cap]{};
        for (int i = 0; i < na_; ++i) qa[i] = qa_[i];
        for (int i = 0; i < nb_; ++i) qb[i] = qb_[i];

        int nmatch = 0;
        for (int i = 0; i < na_; ++i) {
            if (qa[i] <= 0) continue;
            int j = -1;
            for (int k = 0; k < nb_; ++k) {
                if (qb[k] <= 0) continue;
                if (!same_key(a_[i], b_[k])) continue;
                if (a_[i].side == b_[k].side) {
                    ++report.same_side;
                    continue;
                }
                j = k;
                break;
            }
            if (j < 0) continue;
            const int64_t m = qa[i] < qb[j] ? qa[i] : qb[j];
            if (m <= 0) continue;
            if (nmatch >= mcap || !matches) return -1;
            BasketMatch& hit = matches[nmatch++];
            hit = BasketMatch{};
            hit.acct = a_[i].acct;
            hit.counter = a_[i].counter;
            hit.name = a_[i].name;
            hit.side_a = a_[i].side;
            hit.side_b = b_[j].side;
            hit.qty = m;
            qa[i] -= m;
            qb[j] -= m;
            report.matched_qty += m;
        }
        report.matches = nmatch;

        for (int i = 0; i < na_; ++i) {
            if (qa[i] <= 0) continue;
            if (rem_a_n >= rem_a_cap || !rem_a) return -1;
            rem_a[rem_a_n] = a_[i];
            rem_a[rem_a_n].qty = qa[i];
            ++rem_a_n;
            ++report.unpaired_a;
        }
        for (int i = 0; i < nb_; ++i) {
            if (qb[i] <= 0) continue;
            if (rem_b_n >= rem_b_cap || !rem_b) return -1;
            rem_b[rem_b_n] = b_[i];
            rem_b[rem_b_n].qty = qb[i];
            ++rem_b_n;
            ++report.unpaired_b;
        }
        report.remainder_a = rem_a_n;
        report.remainder_b = rem_b_n;
        report.invalid = invalid_;
        return nmatch;
    }

private:
    static bool same_key(const NetOrder& x, const NetOrder& y) noexcept {
        return x.name == y.name && x.acct == y.acct && x.counter == y.counter;
    }

    int load(NetOrder* dst, int64_t* qty, int& n, const NetOrder* rows, int rn) noexcept {
        n = 0;
        if (!rows || rn <= 0) return 0;
        for (int i = 0; i < rn; ++i) {
            const NetOrder& o = rows[i];
            if (o.name == 0 || o.acct == 0 || o.qty <= 0 || (o.side != 1 && o.side != 2)) {
                ++invalid_;
                continue;
            }
            if (n >= Cap) {
                ++invalid_;
                continue;
            }
            dst[n] = o;
            qty[n] = o.qty;
            ++n;
        }
        return n;
    }

    NetOrder a_[Cap]{};
    NetOrder b_[Cap]{};
    int64_t qa_[Cap]{};
    int64_t qb_[Cap]{};
    int na_{0};
    int nb_{0};
    mutable int invalid_{0};
};

}  // namespace pitlane
