#pragma once

// 撮合内核：连续竞价与集合竞价共用一本价格-时间簿。
//
// * 连续竞价：价格优先、同价时间优先；支持 Day / Passive / Immediate / All(FOK) /
//   BestFive / BestFiveRest（五档成交后剩余按限价挂出）。
// * 集合竞价：Call 阶段只挂单，uncross() 以最大成交量为目标选出统一价，再按时间优先成交。
// * 队列位置：新挂单记录同价档位前方已有数量；成交回报按“先吃队首排队量，再成交”推进，
//   因此仿真与回测可以使用同一套排队模型。
// * 涨跌停、停牌、撤单、改单全部在内核里判定，结果由报单链路写回。
//
// 簿结构（见 trading-system-notes“订单簿设计”）：
//   价格 -> tick 下标是一个窗口数组，下标 = px / tick - 窗口起点；
//   每个价格档保存一条按时间排序的订单链表；两侧各一张 1024 位占用位图，
//   最优价用位图字 + 摘要字两次位运算定位，O(1)。
//   价格窗口默认以第一笔价格为中点、跨 1024 个 tick；可用 set_window() 固定，
//   窗口外或非 tick 整数倍的价格挂单返回失败。档位数上限仍是 kLevels。
//
// 固定容量、无堆、无锁、无浮点。价格与数量都是整数。

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace pitlane {

enum MkPhase : uint8_t {
    kMkClosed = 0,
    kMkCall = 1,
    kMkContinuous = 2,
    kMkHalted = 3
};

enum MkWhy : uint8_t {
    kMkOk = 0,
    kMkWhyClosed = 1,
    kMkWhyHalted = 2,
    kMkWhyBand = 3,
    kMkWhyQty = 4,
    kMkWhySide = 5,
    kMkWhyDup = 6,
    kMkWhyFull = 7,
    kMkWhyMissing = 8,
    kMkWhyPrice = 9
};

inline const char* mk_why_name(uint8_t w) noexcept {
    switch (w) {
        case kMkWhyClosed: return "closed";
        case kMkWhyHalted: return "halted";
        case kMkWhyBand: return "band";
        case kMkWhyQty: return "qty";
        case kMkWhySide: return "side";
        case kMkWhyDup: return "dup";
        case kMkWhyFull: return "full";
        case kMkWhyMissing: return "missing";
        case kMkWhyPrice: return "price";
        default: return "ok";
    }
}

inline const char* mk_phase_name(uint8_t p) noexcept {
    switch (p) {
        case kMkCall: return "call";
        case kMkContinuous: return "continuous";
        case kMkHalted: return "halted";
        default: return "closed";
    }
}

struct MkIn {
    uint64_t tag{0};
    uint32_t acct{0};
    int64_t px{0};
    int64_t qty{0};
    int64_t ts_us{0};
    uint8_t side{0};  // 1 买，2 卖
    uint8_t style{1}; // 1 Day, 2 Passive, 3 Immediate, 4 All, 5 BestFive, 6 BestFiveRest, 7 Gtc
};

struct MkFill {
    uint64_t taker{0};
    uint64_t maker{0};
    int64_t px{0};
    int64_t qty{0};
    uint8_t taker_side{0};
};

struct MkAck {
    uint64_t tag{0};
    uint8_t why{kMkOk};
    uint8_t phase{0};
    int64_t px{0};
    int64_t left{0};
    int64_t queue_ahead{0};
};

struct MkStats {
    uint64_t submits{0};
    uint64_t rests{0};
    uint64_t fills{0};
    uint64_t cancels{0};
    uint64_t amends{0};
    uint64_t rejects{0};
    uint64_t print_fills{0};
    uint64_t auction_fills{0};
    int64_t matched_qty{0};
};

struct MkLevelView {
    int64_t px{0};
    int64_t qty{0};
    int32_t orders{0};
    int32_t pad{0};
};

// 统一撮合内核。单线程写，调用方负责把同一时刻的报单/行情串行送入。
class MatchingKernel {
public:
    static constexpr int kOrders = 2048;
    static constexpr int kLevels = 256; // 每侧活跃价格档上限
    static constexpr int kSlots = 1024; // 价格窗口的 tick 数
    static constexpr int kWords = kSlots / 64;
    static constexpr int kTagSlots = 8192;
    static constexpr int kDepthCap = 32;

    // Startup soft caps. The storage arrays remain at the compile-time maxima;
    // these values bound how much of each array the kernel may use.
    struct Caps {
        int orders{kOrders};
        int levels{kLevels};
        int slots{kSlots};
        int tags{kTagSlots};
        int depth{kDepthCap};
    };

    explicit MatchingKernel(const Caps& caps) noexcept : caps_(caps) {
        if (caps_.orders < 1) caps_.orders = 1;
        if (caps_.orders > kOrders) caps_.orders = kOrders;
        if (caps_.levels < 1) caps_.levels = 1;
        if (caps_.levels > kLevels) caps_.levels = kLevels;
        if (caps_.slots < 64) caps_.slots = 64;
        if (caps_.slots > kSlots) caps_.slots = kSlots;
        caps_.slots &= ~63;
        if (caps_.tags < 64) caps_.tags = 64;
        if (caps_.tags > kTagSlots) caps_.tags = kTagSlots;
        while ((caps_.tags & (caps_.tags - 1)) != 0) --caps_.tags;
        if (caps_.depth < 1) caps_.depth = 1;
        if (caps_.depth > kDepthCap) caps_.depth = kDepthCap;
        reset();
    }
    MatchingKernel() noexcept;

    const Caps& caps() const noexcept { return caps_; }

    void reset() noexcept {
        for (int i = 0; i < caps_.orders; ++i) {
            nodes_[i] = Node{};
            nodes_[i].next = (i + 1 < caps_.orders) ? i + 1 : -1;
        }
        free_ = caps_.orders > 0 ? 0 : -1;
        live_ = 0;
        bids_.clear(caps_.slots);
        asks_.clear(caps_.slots);
        base_raw_ = 0;
        hi_raw_ = INT64_MAX;
        window_set_ = false;
        for (int i = 0; i < caps_.tags; ++i) {
            tag_key_[i] = 0;
            tag_node_[i] = -1;
            tag_state_[i] = 0;
        }
        tag_live_ = 0;
        tag_tombs_ = 0;
        phase_ = kMkClosed;
        prev_phase_ = kMkClosed;
        down_ = 0;
        up_ = 0;
        seq_ = 0;
        stats_ = MkStats{};
    }

    // 价格单位（tick）。默认 1。只允许在空簿时修改；修改后窗口重新以第一笔价格定位。
    bool set_tick(int64_t tick) noexcept {
        if (tick <= 0 || live_ != 0) return false;
        tick_ = tick;
        base_raw_ = 0;
        hi_raw_ = INT64_MAX;
        window_set_ = false;
        return true;
    }
    int64_t tick() const noexcept { return tick_; }

    // 固定价格窗口 [lo, hi]，两端须是 tick 的整数倍且跨度不超过 kSlots 个 tick。
    // 只允许在空簿时设置。设置后窗口外的挂单返回失败。
    bool set_window(int64_t lo, int64_t hi) noexcept {
        if (lo <= 0 || hi < lo || tick_ <= 0 || live_ != 0) return false;
        if (lo % tick_ != 0 || hi % tick_ != 0) return false;
        const int64_t span = (hi - lo) / tick_ + 1;
        if (span > caps_.slots) return false;
        base_raw_ = lo / tick_;
        hi_raw_ = hi / tick_;
        window_set_ = true;
        return true;
    }
    int64_t window_low() const noexcept { return window_set_ ? base_raw_ * tick_ : 0; }
    int64_t window_high() const noexcept { return window_set_ ? hi_raw_ * tick_ : 0; }

    // 阶段切换。停牌会记住之前的阶段，resume() 恢复；集合竞价转连续由调用方决定。
    void set_phase(uint8_t p) noexcept {
        if (p == kMkHalted) {
            if (phase_ != kMkHalted) prev_phase_ = phase_;
            phase_ = kMkHalted;
            return;
        }
        phase_ = p;
        prev_phase_ = p;
    }
    void halt(bool on) noexcept {
        set_phase(on ? static_cast<uint8_t>(kMkHalted) : prev_phase_);
    }
    void resume() noexcept { phase_ = prev_phase_ == kMkHalted ? static_cast<uint8_t>(kMkContinuous) : prev_phase_; }
    uint8_t phase() const noexcept { return phase_; }

    // 涨跌停。任一为 0 表示不限制该方向。
    void set_limits(int64_t down, int64_t up) noexcept {
        down_ = down > 0 ? down : 0;
        up_ = up > 0 ? up : 0;
    }
    int64_t lower_limit() const noexcept { return down_; }
    int64_t upper_limit() const noexcept { return up_; }

    void set_queue_penalty(int64_t qty) noexcept { queue_penalty_ = qty > 0 ? qty : 0; }
    void set_self_trade_block(bool on) noexcept { block_self_ = on; }

    // 送单。fills 接收本次成交；ack 总会被填写。
    int submit(const MkIn& in, MkFill* fills, int cap, MkAck& ack) noexcept {
        ack = MkAck{};
        ack.tag = in.tag;
        ack.phase = phase_;
        ++stats_.submits;

        const uint8_t why = check(in);
        if (why != kMkOk) {
            ack.why = why;
            ++stats_.rejects;
            return 0;
        }
        if (tag_find(in.tag) >= 0) {
            ack.why = kMkWhyDup;
            ++stats_.rejects;
            return 0;
        }

        // 集合竞价只挂单，不撮合；连续竞价先吃掉对手盘。
        if (phase_ == kMkCall) {
            const int idx = rest(in, in.qty);
            if (idx < 0) {
                ack.why = idx == kRestPrice ? kMkWhyPrice : kMkWhyFull;
                ++stats_.rejects;
                return 0;
            }
            ack.px = in.px;
            ack.left = in.qty;
            ack.queue_ahead = nodes_[idx].queue_ahead;
            return 0;
        }

        int n = 0;
        int64_t left = in.qty;
        if (in.style == static_cast<uint8_t>(4)) {
            const int64_t avail = available(in.side == 2 ? 1 : 2, in.px, in.acct);
            if (avail < in.qty) {
                ack.why = kMkWhyQty;
                ++stats_.rejects;
                return 0;
            }
        }
        if (in.style == static_cast<uint8_t>(2) && crosses(in)) {
            ack.why = kMkWhyPrice;
            ++stats_.rejects;
            return 0;
        }
        // 先吃对手盘；市价单（px<=0）不设价格约束。
        n = match(in, left, fills, cap);

        // Day、GTC、未成交的 Passive，以及五档剩余转限价挂单；IOC/FOK 的剩余量直接撤销。
        if (left > 0 && in.px > 0 &&
            (in.style == static_cast<uint8_t>(1) || in.style == static_cast<uint8_t>(2) ||
             in.style == static_cast<uint8_t>(6) || in.style == static_cast<uint8_t>(7))) {
            const int idx = rest(in, left);
            if (idx < 0) {
                ack.why = idx == kRestPrice ? kMkWhyPrice : kMkWhyFull;
                ++stats_.rejects;
                ack.left = left;
                ack.px = in.px;
                return n;
            }
            ack.queue_ahead = nodes_[idx].queue_ahead;
        } else if (left > 0 && in.px <= 0) {
            // 市价剩余直接撤销。
        }
        ack.px = in.px;
        ack.left = left;
        return n;
    }

    // 撤单。成功时 leaves 返回剩余量。
    bool cancel(uint64_t tag, int64_t* leaves = nullptr) noexcept {
        const int idx = tag_find(tag);
        if (idx < 0) return false;
        if (leaves) *leaves = nodes_[idx].leaves;
        remove_node(idx);
        ++stats_.cancels;
        return true;
    }

    // 改单：撤旧挂新，队尾重新排队（交易所语义）。返回新增成交数。
    // 拒绝条件必须先于撤旧单检查：改单被拒时原单继续留在簿上。
    int amend(const MkIn& in, MkFill* fills, int cap, MkAck& ack) noexcept {
        ++stats_.amends;
        ack = MkAck{};
        ack.tag = in.tag;
        ack.phase = phase_;
        if (tag_find(in.tag) < 0) {
            ack.why = kMkWhyMissing;
            ++stats_.rejects;
            return 0;
        }
        const uint8_t why = check(in);
        if (why != kMkOk) {
            ack.why = why;
            ++stats_.rejects;
            return 0;
        }
        if (in.style == static_cast<uint8_t>(2) && crosses(in)) {
            ack.why = kMkWhyPrice;
            ++stats_.rejects;
            return 0;
        }
        if (in.style == static_cast<uint8_t>(4) && available(in.side == 2 ? 1 : 2, in.px, in.acct) < in.qty) {
            ack.why = kMkWhyQty;
            ++stats_.rejects;
            return 0;
        }
        // 新价可能占一个档位；先确认取消旧单后确实能腾出位置，避免撤单成功但挂新单失败。
        if (in.px > 0) {
            const int old_idx = tag_find(in.tag);
            const Node& old = nodes_[old_idx];
            const bool is_bid = in.side == 1;
            SideBook& book = is_bid ? bids_ : asks_;
            const int ni = lookup_slot(in.px);
            if (ni < 0) {
                ack.why = kMkWhyPrice;
                ++stats_.rejects;
                return 0;
            }
            if (book.lvl_[ni].n == 0 && book.nlevels >= caps_.levels) {
                bool frees = false;
                if (old.side == in.side) {
                    const int oi = lookup_slot(old.px);
                    frees = oi >= 0 && book.lvl_[oi].n == 1 && old.px != in.px;
                }
                if (!frees) {
                    ack.why = kMkWhyFull;
                    ++stats_.rejects;
                    return 0;
                }
            }
        }
        int64_t old_left = 0;
        (void)cancel(in.tag, &old_left);
        return submit(in, fills, cap, ack);
    }

    // 逐笔成交驱动排队模型：主动方为 aggressor（1 买 2 卖）时，
    // 先消耗对手方向同价位的排队量，超出部分按时间优先成交。
    int on_print(int64_t px, int64_t qty, uint8_t aggressor, MkFill* fills, int cap) noexcept {
        if (px <= 0 || qty <= 0 || (aggressor != 1 && aggressor != 2)) return 0;
        if (phase_ == kMkHalted || phase_ == kMkClosed) return 0;
        const bool rest_is_bid = aggressor == 2;
        SideBook& book = rest_is_bid ? bids_ : asks_;
        const int li = lookup_slot(px);
        if (li < 0 || book.lvl_[li].n == 0) return 0;

        int n = 0;
        int64_t left = qty;
        int idx = book.lvl_[li].head;
        while (idx >= 0 && left > 0) {
            if (fills && n >= cap) break;
            Node& nd = nodes_[idx];
            const int nxt = nd.next;
            if (nd.queue_ahead > 0) {
                const int64_t eat = nd.queue_ahead < left ? nd.queue_ahead : left;
                nd.queue_ahead -= eat;
                left -= eat;
                if (left == 0) break;
            }
            const int64_t take = nd.leaves < left ? nd.leaves : left;
            if (take > 0) {
                emit(n, fills, cap, 0, nd.tag, px, take, aggressor);
                nd.leaves -= take;
                book.lvl_[li].qty -= take;
                left -= take;
                ++stats_.print_fills;
                stats_.matched_qty += take;
            }
            if (nd.leaves <= 0) {
                remove_node(idx);
                if (book.lvl_[li].n <= 0) break;
            }
            idx = nxt;
        }
        return n;
    }

    // 集合竞价统一价：最大化成交量，平局时 tie_higher 取高价，否则取更接近 ref_px 的价。
    // 返回成交量；price_out 写入统一价（无成交写 0）。成交记录写入 fills。
    // 返回成交量；fill_count_out 非空时写入实际写入 fills 的笔数（成交量可能大于笔数）。
    int64_t uncross(int64_t ref_px, int tie_higher, MkFill* fills, int cap, int64_t* price_out,
                    int* fill_count_out = nullptr) noexcept {
        if (price_out) *price_out = 0;
        if (fill_count_out) *fill_count_out = 0;
        if (bids_.nlevels == 0 || asks_.nlevels == 0) return 0;

        int64_t best_px = 0;
        int64_t best_vol = 0;
        int64_t best_dist = INT64_MAX;
        // 候选价取两侧所有档位价，档位数最多 2*kLevels。
        for (int side = 0; side < 2; ++side) {
            const bool bid = side == 0;
            const SideBook& book = bid ? bids_ : asks_;
            for (int i = book.best(bid); i >= 0; i = book.next(i, bid)) {
                const int64_t p = book.lvl_[i].px;
                const int64_t bvol = qty_at_or_better(bids_, p, true);
                const int64_t svol = qty_at_or_better(asks_, p, false);
                const int64_t vol = bvol < svol ? bvol : svol;
                const int64_t dist = p > ref_px ? p - ref_px : ref_px - p;
                bool better = vol > best_vol;
                if (vol == best_vol && vol > 0) {
                    if (tie_higher) {
                        better = p > best_px;
                    } else {
                        better = dist < best_dist || (dist == best_dist && p > best_px);
                    }
                }
                if (better) {
                    best_vol = vol;
                    best_px = p;
                    best_dist = dist;
                }
            }
        }
        if (best_vol <= 0) return 0;

        int64_t left = best_vol;
        int64_t matched = 0;
        int n = 0;
        while (left > 0) {
            if (fills && n >= cap) break;
            const int bi = bids_.best(true);
            const int ai = asks_.best(false);
            if (bi < 0 || ai < 0) break;
            Lvl& bl = bids_.lvl_[bi];
            Lvl& al = asks_.lvl_[ai];
            if (bl.px < best_px || al.px > best_px) break;
            if (bl.head < 0 || al.head < 0) break;
            const int bnode = bl.head;
            const int anode = al.head;
            Node& bn = nodes_[bnode];
            Node& an = nodes_[anode];
            if (block_self_ && bn.acct == an.acct) {
                // 自成交对不撮合：保留双方，结束本次竞价，避免静默删单。
                break;
            }
            const int64_t take = bn.leaves < an.leaves ? bn.leaves : an.leaves;
            const int64_t q = take < left ? take : left;
            if (q <= 0) break;
            const uint64_t taker = bn.seq > an.seq ? bn.tag : an.tag;
            const uint64_t maker = bn.seq > an.seq ? an.tag : bn.tag;
            emit(n, fills, cap, taker, maker, best_px, q, static_cast<uint8_t>(bn.seq > an.seq ? 1 : 2));
            bn.leaves -= q;
            an.leaves -= q;
            bl.qty -= q;
            al.qty -= q;
            left -= q;
            matched += q;
            ++stats_.auction_fills;
            stats_.matched_qty += q;
            if (bn.leaves <= 0) remove_node(bnode);
            if (an.leaves <= 0) remove_node(anode);
        }
        if (price_out) *price_out = matched > 0 ? best_px : 0;
        if (fill_count_out) *fill_count_out = n;
        return matched;
    }

    // 只读查询。
    bool best(int64_t* bid, int64_t* ask) const noexcept {
        const int bi = bids_.best(true);
        const int ai = asks_.best(false);
        if (bid) *bid = bi >= 0 ? bids_.lvl_[bi].px : 0;
        if (ask) *ask = ai >= 0 ? asks_.lvl_[ai].px : 0;
        return bi >= 0 && ai >= 0;
    }

    int64_t queue_ahead(uint64_t tag) const noexcept {
        const int idx = tag_find(tag);
        return idx >= 0 ? nodes_[idx].queue_ahead : -1;
    }

    int64_t leaves(uint64_t tag) const noexcept {
        const int idx = tag_find(tag);
        return idx >= 0 ? nodes_[idx].leaves : -1;
    }

    bool has(uint64_t tag) const noexcept { return tag_find(tag) >= 0; }
    int resting() const noexcept { return live_; }
    int levels(uint8_t side) const noexcept {
        if (side == 1) return bids_.nlevels;
        if (side == 2) return asks_.nlevels;
        return 0;
    }
    const MkStats& stats() const noexcept { return stats_; }

    int depth(uint8_t side, MkLevelView* out, int cap) const noexcept {
        if (!out || cap <= 0 || (side != 1 && side != 2)) return 0;
        if (cap > caps_.depth) cap = caps_.depth;
        const bool bid = side == 1;
        const SideBook& book = bid ? bids_ : asks_;
        int m = cap < book.nlevels ? cap : book.nlevels;
        int i = book.best(bid);
        for (int k = 0; k < m && i >= 0; ++k, i = book.next(i, bid)) {
            out[k].px = book.lvl_[i].px;
            out[k].qty = book.lvl_[i].qty;
            out[k].orders = book.lvl_[i].n;
            out[k].pad = 0;
        }
        return m;
    }

private:
    struct Lvl {
        int64_t px{0};
        int64_t qty{0};
        int32_t head{-1};
        int32_t tail{-1};
        int32_t n{0};
        int32_t pad{0};
    };
    struct Node {
        uint64_t tag{0};
        int64_t px{0};
        int64_t leaves{0};
        int64_t queue_ahead{0};
        int64_t ts_us{0};
        uint64_t seq{0};
        uint32_t acct{0};
        int32_t next{-1};
        int32_t prev{-1};
        uint8_t side{0};
        uint8_t style{0};
        uint8_t used{0};
        uint8_t pad{0};
    };

    // 一侧的价格窗口：tick 下标直接寻址，位图找最优档。
    struct SideBook {
        Lvl lvl_[kSlots];
        uint64_t bits_[kWords];
        uint32_t summary; // bit w 表示 bits_[w] 非零
        int nlevels;

        void clear(int slots) noexcept {
            // Lvl 带默认成员初始化，GCC 11 的 -Wclass-memaccess 不接受 memset；
            // clear 只在 reset 时走，逐项赋值即可。
            for (int i = 0; i < slots; ++i) lvl_[i] = Lvl{};
            std::memset(bits_, 0, sizeof(bits_));
            summary = 0;
            nlevels = 0;
        }

        void mark(int idx, bool on) noexcept {
            const int w = idx >> 6;
            const uint64_t bit = 1ull << (idx & 63);
            if (on) {
                bits_[w] |= bit;
                summary |= 1u << w;
            } else {
                bits_[w] &= ~bit;
                if (bits_[w] == 0) summary &= ~(1u << w);
            }
        }

        int best(bool bid) const noexcept {
            if (summary == 0) return -1;
            if (bid) {
                const int w = 31 - __builtin_clz(summary);
                return (w << 6) + 63 - __builtin_clzll(bits_[w]);
            }
            const int w = __builtin_ctz(summary);
            return (w << 6) + __builtin_ctzll(bits_[w]);
        }

        // bid: 下一个更低价；ask: 下一个更高价。
        int next(int idx, bool bid) const noexcept {
            const int w = idx >> 6;
            if (bid) {
                const int off = idx & 63;
                const uint64_t mask = off == 0 ? 0 : bits_[w] & ((1ull << off) - 1ull);
                if (mask) return (w << 6) + 63 - __builtin_clzll(mask);
                const uint32_t s = summary & ((1u << w) - 1u);
                if (s == 0) return -1;
                const int ww = 31 - __builtin_clz(s);
                return (ww << 6) + 63 - __builtin_clzll(bits_[ww]);
            }
            const int off = (idx & 63) + 1;
            const uint64_t mask = off >= 64 ? 0 : bits_[w] & (~0ull << off);
            if (mask) return (w << 6) + __builtin_ctzll(mask);
            const uint32_t s = (w + 1 >= kWords) ? 0 : (summary & ~((1u << (w + 1)) - 1u));
            if (s == 0) return -1;
            const int ww = __builtin_ctz(s);
            return (ww << 6) + __builtin_ctzll(bits_[ww]);
        }
    };

    static constexpr int kRestFull = -1;
    static constexpr int kRestPrice = -2;

    uint8_t check(const MkIn& in) const noexcept {
        if (in.tag == 0 || in.qty <= 0) return kMkWhyQty;
        if (in.side != 1 && in.side != 2) return kMkWhySide;
        if (in.style < 1 || in.style > 7) return kMkWhyPrice;
        if (phase_ == kMkClosed) return kMkWhyClosed;
        if (phase_ == kMkHalted) return kMkWhyHalted;
        // 集合竞价必须有明确限价。立即成交的市价（含最优五档撤销）只在连续竞价允许。
        // 五档剩余转限价必须带限价，剩余部分按该限价挂出。
        if (in.px <= 0) {
            if (phase_ != kMkContinuous || (in.style != 3 && in.style != 5)) return kMkWhyPrice;
            return kMkOk;
        }
        if (down_ > 0 && in.px < down_) return kMkWhyBand;
        if (up_ > 0 && in.px > up_) return kMkWhyBand;
        return kMkOk;
    }

    bool crosses(const MkIn& in) const noexcept {
        const int ai = asks_.best(false);
        const int bi = bids_.best(true);
        if (in.side == 1) return ai >= 0 && in.px >= asks_.lvl_[ai].px;
        return bi >= 0 && in.px <= bids_.lvl_[bi].px;
    }

    // 对手方向、价格不劣于 in.px 的可见数量（不含自成交）。
    int64_t available(uint8_t side, int64_t px, uint32_t acct) const noexcept {
        const bool is_bid = side == 1;
        const SideBook& book = is_bid ? bids_ : asks_;
        int64_t sum = 0;
        for (int i = book.best(is_bid); i >= 0; i = book.next(i, is_bid)) {
            const Lvl& lv = book.lvl_[i];
            if (px > 0 && (is_bid ? lv.px < px : lv.px > px)) break;
            for (int idx = lv.head; idx >= 0; idx = nodes_[idx].next) {
                if (block_self_ && nodes_[idx].acct == acct) continue;
                sum += nodes_[idx].leaves;
            }
        }
        return sum;
    }

    int match(const MkIn& in, int64_t& left, MkFill* fills, int cap) noexcept {
        const bool taker_bid = in.side == 1;
        SideBook& book = taker_bid ? asks_ : bids_;
        int n = 0;
        // 最优五档（style 5 撤销剩余，style 6 剩余转限价）按价格档计数。
        int level_cap = (in.style == 5 || in.style == 6) ? 5 : (1 << 30);
        int levels_used = 0;
        while (left > 0 && levels_used < level_cap) {
            if (fills && n >= cap) break;
            const int li = book.best(!taker_bid);
            if (li < 0) break;
            Lvl& lv = book.lvl_[li];
            if (in.px > 0 && (taker_bid ? lv.px > in.px : lv.px < in.px)) break;
            const int64_t level_px = lv.px;
            int idx = lv.head;
            bool took = false;
            while (idx >= 0 && left > 0) {
                if (fills && n >= cap) break;
                Node& nd = nodes_[idx];
                const int nxt = nd.next;
                if (block_self_ && nd.acct == in.acct) {
                    idx = nxt;
                    continue;
                }
                const int64_t take = nd.leaves < left ? nd.leaves : left;
                emit(n, fills, cap, in.tag, nd.tag, nd.px, take, in.side);
                nd.leaves -= take;
                lv.qty -= take;
                left -= take;
                took = true;
                ++stats_.fills;
                stats_.matched_qty += take;
                if (nd.leaves <= 0) {
                    remove_node(idx);
                    if (book.lvl_[li].n <= 0) break;
                }
                idx = nxt;
            }
            ++levels_used;
            if (left <= 0) break;
            if (!took) break;
            // 同价档仍有余量，说明剩余委托被自成交拦截，结束本次撮合。
            if (book.lvl_[li].n > 0 && book.lvl_[li].px == level_px) break;
        }
        return n;
    }

    int rest(const MkIn& in, int64_t qty) noexcept {
        // submit/amend 已经用 tag_find 做过重复检查；这里直接分配槽位。
        if (free_ < 0) return kRestFull;
        const bool is_bid = in.side == 1;
        SideBook& book = is_bid ? bids_ : asks_;
        int li = slot_for_rest(in.px);
        if (li < 0) return kRestPrice;
        Lvl& lv = book.lvl_[li];
        if (lv.n == 0) {
            if (book.nlevels >= caps_.levels) return kRestFull;
            lv = Lvl{};
            lv.px = in.px;
            book.mark(li, true);
            ++book.nlevels;
        }
        const int64_t ahead = lv.qty + queue_penalty_;

        const int idx = free_;
        Node& nd = nodes_[idx];
        free_ = nd.next;
        nd = Node{};
        nd.tag = in.tag;
        nd.px = in.px;
        nd.leaves = qty;
        nd.queue_ahead = ahead;
        nd.ts_us = in.ts_us;
        nd.seq = ++seq_;
        nd.acct = in.acct;
        nd.side = in.side;
        nd.style = in.style;
        nd.used = 1;
        nd.next = -1;
        nd.prev = lv.tail;
        if (lv.tail >= 0) nodes_[lv.tail].next = idx;
        else lv.head = idx;
        lv.tail = idx;
        lv.qty += qty;
        ++lv.n;
        ++live_;
        if (!tag_put(in.tag, idx)) {
            remove_node(idx);
            return kRestFull;
        }
        ++stats_.rests;
        return idx;
    }

    void remove_node(int idx) noexcept {
        if (idx < 0 || !nodes_[idx].used) return;
        Node& nd = nodes_[idx];
        const bool is_bid = nd.side == 1;
        SideBook& book = is_bid ? bids_ : asks_;
        const int li = lookup_slot(nd.px);
        if (li >= 0 && book.lvl_[li].n > 0) {
            Lvl& lv = book.lvl_[li];
            if (nd.prev >= 0) nodes_[nd.prev].next = nd.next;
            else lv.head = nd.next;
            if (nd.next >= 0) nodes_[nd.next].prev = nd.prev;
            else lv.tail = nd.prev;
            lv.qty -= nd.leaves;
            if (lv.qty < 0) lv.qty = 0;
            --lv.n;
            if (lv.n <= 0) {
                lv = Lvl{};
                book.mark(li, false);
                --book.nlevels;
            }
        }
        tag_del(nd.tag);
        nd.used = 0;
        nd.next = free_;
        free_ = idx;
        --live_;
    }

    // 价格 -> tick 下标；未设置窗口时返回 -1（不会隐式改窗口）。
    int lookup_slot(int64_t px) const noexcept {
        if (px <= 0 || !window_set_ || tick_ <= 0) return -1;
        int64_t raw = px;
        if (tick_ != 1) {
            if (px % tick_ != 0) return -1;
            raw = px / tick_;
        }
        if (raw > hi_raw_) return -1;
        const int64_t i = raw - base_raw_;
        if (i < 0 || i >= caps_.slots) return -1;
        return static_cast<int>(i);
    }

    // 挂单用：空簿第一笔价格把窗口居中；随后窗口外的价格返回 -1。
    int slot_for_rest(int64_t px) noexcept {
        if (px <= 0 || tick_ <= 0) return -1;
        if (!window_set_) {
            const int64_t raw = tick_ == 1 ? px : px / tick_;
            base_raw_ = raw - caps_.slots / 2;
            hi_raw_ = base_raw_ + caps_.slots - 1;
            window_set_ = true;
        }
        return lookup_slot(px);
    }

    static int64_t qty_at_or_better(const SideBook& book, int64_t px, bool is_bid_better) noexcept {
        int64_t sum = 0;
        for (int i = book.best(is_bid_better); i >= 0; i = book.next(i, is_bid_better)) {
            const Lvl& lv = book.lvl_[i];
            if (is_bid_better ? lv.px < px : lv.px > px) break;
            sum += lv.qty;
        }
        return sum;
    }

    static void emit(int& n, MkFill* fills, int cap, uint64_t taker, uint64_t maker, int64_t px, int64_t qty,
                     uint8_t taker_side) noexcept {
        if (!fills || n >= cap) return;
        MkFill& f = fills[n++];
        f.taker = taker;
        f.maker = maker;
        f.px = px;
        f.qty = qty;
        f.taker_side = taker_side;
    }

    static uint32_t tag_hash(uint64_t x) noexcept {
        x ^= x >> 33;
        x *= 0xff51afd7ed558ccdull;
        x ^= x >> 33;
        x *= 0xc4ceb9fe1a85ec53ull;
        x ^= x >> 33;
        return static_cast<uint32_t>(x);
    }

    int tag_find(uint64_t tag) const noexcept {
        if (tag == 0) return -1;
        uint32_t h = tag_hash(tag) & (caps_.tags - 1u);
        for (int probe = 0; probe < caps_.tags; ++probe) {
            if (tag_state_[h] == 0) return -1;
            if (tag_state_[h] == 1 && tag_key_[h] == tag) return tag_node_[h];
            h = (h + 1) & (caps_.tags - 1u);
        }
        return -1;
    }

    // 插入。调用方已确认该 tag 不在簿上，所以遇到空槽或墓碑就可以直接落位，
    // 不必扫完整条探测链；否则高频撤单留下的墓碑会把每次挂单拖成 O(kTagSlots)。
    bool tag_put(uint64_t tag, int node) noexcept {
        uint32_t h = tag_hash(tag) & (caps_.tags - 1u);
        for (int probe = 0; probe < caps_.tags; ++probe) {
            if (tag_state_[h] == 0) {
                tag_key_[h] = tag;
                tag_node_[h] = node;
                tag_state_[h] = 1;
                ++tag_live_;
                return true;
            }
            if (tag_state_[h] == 2) {
                tag_key_[h] = tag;
                tag_node_[h] = node;
                tag_state_[h] = 1;
                ++tag_live_;
                --tag_tombs_;
                return true;
            }
            if (tag_key_[h] == tag) {
                tag_node_[h] = node;
                return true;
            }
            h = (h + 1) & (caps_.tags - 1u);
        }
        return false;
    }

    void tag_del(uint64_t tag) noexcept {
        uint32_t h = tag_hash(tag) & (caps_.tags - 1u);
        for (int probe = 0; probe < caps_.tags; ++probe) {
            if (tag_state_[h] == 0) return;
            if (tag_state_[h] == 1 && tag_key_[h] == tag) {
                tag_state_[h] = 2;
                tag_node_[h] = -1;
                --tag_live_;
                ++tag_tombs_;
                maybe_rehash();
                return;
            }
            h = (h + 1) & (caps_.tags - 1u);
        }
    }

    // 墓碑过半就地重排：把存活项重新散列，空槽重新变多，后续查找/插入保持短探测。
    void maybe_rehash() noexcept {
        if (tag_tombs_ < caps_.tags / 2) return;
        int n = 0;
        for (int i = 0; i < caps_.tags; ++i) {
            if (tag_state_[i] == 1) tag_scratch_[n++] = i;
        }
        std::memset(tag_state_, 0, static_cast<std::size_t>(caps_.tags));
        tag_live_ = 0;
        tag_tombs_ = 0;
        for (int k = 0; k < n; ++k) {
            const int from = tag_scratch_[k];
            const uint64_t key = tag_key_[from];
            const int node = tag_node_[from];
            uint32_t h = tag_hash(key) & (caps_.tags - 1u);
            while (tag_state_[h] == 1) h = (h + 1) & (caps_.tags - 1u);
            tag_key_[h] = key;
            tag_node_[h] = node;
            tag_state_[h] = 1;
            ++tag_live_;
        }
    }

    Node nodes_[kOrders]{};
    SideBook bids_{};
    SideBook asks_{};
    Caps caps_{};
    int free_{-1};
    int live_{0};
    uint64_t seq_{0};
    uint8_t phase_{kMkClosed};
    uint8_t prev_phase_{kMkClosed};
    int64_t down_{0};
    int64_t up_{0};
    int64_t queue_penalty_{0};
    bool block_self_{true};
    int64_t tick_{1};
    int64_t base_raw_{0};
    int64_t hi_raw_{INT64_MAX};
    bool window_set_{false};
    uint64_t tag_key_[kTagSlots]{};
    int32_t tag_node_[kTagSlots]{};
    uint8_t tag_state_[kTagSlots]{};
    int32_t tag_scratch_[kTagSlots]{};
    int tag_live_{0};
    int tag_tombs_{0};
    MkStats stats_{};
};

inline MatchingKernel::MatchingKernel() noexcept : MatchingKernel(Caps{}) {}

} // namespace pitlane
