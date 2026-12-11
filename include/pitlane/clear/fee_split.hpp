#pragma once

// Splits an account-day fee total across symbols in proportion to traded
// amount, then to quantity when every amount is zero. The last symbol takes
// the residual so the allocated fees sum to the input total.

#include <cstdint>

namespace pitlane {

inline constexpr int kFeeSplitMax = 64;

struct FeeSplitIn {
    uint32_t name{0};
    int64_t amount{0};
    int64_t qty{0};
};

struct FeeSplitOut {
    uint32_t name{0};
    int64_t fee{0};
};

inline int fee_split_day(const FeeSplitIn* in, int n, int64_t total_fee, FeeSplitOut* out, int cap) noexcept {
    if (!in || n <= 0 || !out || cap <= 0) return 0;
    if (n > cap) n = cap;
    if (n > kFeeSplitMax) n = kFeeSplitMax;
    int64_t weight = 0;
    bool by_amt = false;
    for (int i = 0; i < n; ++i) {
        if (in[i].amount > 0) by_amt = true;
    }
    for (int i = 0; i < n; ++i) {
        const int64_t w = by_amt ? (in[i].amount > 0 ? in[i].amount : 0) : (in[i].qty > 0 ? in[i].qty : 0);
        weight += w;
    }
    int64_t used = 0;
    int last = -1;
    for (int i = 0; i < n; ++i) {
        out[i] = FeeSplitOut{};
        out[i].name = in[i].name;
        const int64_t w = by_amt ? (in[i].amount > 0 ? in[i].amount : 0) : (in[i].qty > 0 ? in[i].qty : 0);
        if (w > 0) last = i;
        if (weight > 0 && w > 0) {
            out[i].fee = total_fee * w / weight;
            used += out[i].fee;
        }
    }
    if (last >= 0) out[last].fee += total_fee - used;
    return n;
}

}  // namespace pitlane
