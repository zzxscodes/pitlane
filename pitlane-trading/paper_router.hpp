#pragma once

// Single-process paper counter router.
//
// A deployment can declare several paper trading gateways, one funding account
// each. Every gateway owns its own PaperVenue, so a stop is real: a stopped
// counter neither admits new orders nor matches resting ones. Intents carry
// the funding account, and the router dispatches on it. The single-consumer
// intent ring stays intact because this router is the only reader.

#include "pitlane/book/tradelane.hpp"
#include "pitlane/book/venue.hpp"
#include "pitlane/desk/runtime.hpp"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>

namespace trading_paper {

inline int64_t wall_us() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
}

class PaperRouter {
public:
    static constexpr int kDefaultCap = 8;
    static constexpr int kMaxCap = 16;
    static constexpr int kCap = kDefaultCap;
    // Center's kBookReader. It is the reader bit that owns top-of-book copies
    // when no single PaperVenue is attached.
    static constexpr unsigned kQuoteReader = 1;

    // Startup soft leg cap, applied before the first add. The leg array keeps
    // its compile-time maximum so the routing loop never allocates.
    bool set_cap(int cap) noexcept {
        if (n_ != 0) return false;
        if (cap < 1) cap = 1;
        if (cap > kMaxCap) cap = kMaxCap;
        leg_cap_ = cap;
        return true;
    }
    int cap() const noexcept { return leg_cap_; }

    struct Leg {
        uint32_t acct{0};
        char id[24]{};
        pitlane::PaperVenue* venue{nullptr};
        pitlane::TradeLane lane{};
        bool on{false};
    };

    ~PaperRouter() { clear(); }

    void clear() noexcept {
        for (int i = 0; i < n_; ++i) {
            delete legs_[i].venue;
            legs_[i].venue = nullptr;
        }
        n_ = 0;
    }

    // on: the gateway's auto_start state at construction. The ops console can
    // flip it later through start_cb/stop_cb.
    bool add(uint32_t acct, const char* id, const pitlane::VenueCfg& vc, bool on,
             const pitlane::PaperVenue::Caps& caps = pitlane::PaperVenue::Caps{}) noexcept {
        if (n_ >= leg_cap_ || acct == 0) return false;
        auto* v = new (std::nothrow) pitlane::PaperVenue(vc, caps);
        if (!v) return false;
        Leg& l = legs_[n_];
        l = Leg{};
        l.acct = acct;
        std::snprintf(l.id, sizeof l.id, "%s", id ? id : "");
        l.venue = v;
        l.lane.venue = v;
        l.lane.intent_reader = pitlane::kLoopReader;
        l.lane.report_mask = 1ull << pitlane::kLoopReader;
        l.on = on;
        ++n_;
        return true;
    }

    int count() const noexcept { return n_; }
    const Leg& leg(int i) const noexcept { return legs_[i]; }

    int index_of_id(const char* id) const noexcept {
        if (!id) return -1;
        for (int i = 0; i < n_; ++i) {
            if (std::strcmp(legs_[i].id, id) == 0) return i;
        }
        return -1;
    }

    int index_of_acct(uint32_t acct) const noexcept {
        for (int i = 0; i < n_; ++i) {
            if (legs_[i].acct == acct) return i;
        }
        return -1;
    }

    void set_on(int i, bool on) noexcept {
        if (i >= 0 && i < n_) legs_[i].on = on;
    }

    bool acct_on(uint32_t acct) const noexcept {
        const int i = index_of_acct(acct);
        return i >= 0 && legs_[i].on;
    }

    // Gateway callbacks. An id that is not a paper trading counter (the market
    // data gateway) is accepted but has no lane to start or stop.
    static int start_cb(void* user, const char* id) noexcept {
        auto* r = static_cast<PaperRouter*>(user);
        if (!r) return 1;
        const int i = r->index_of_id(id);
        if (i >= 0) r->legs_[i].on = true;
        return 0;
    }

    static int stop_cb(void* user, const char* id) noexcept {
        auto* r = static_cast<PaperRouter*>(user);
        if (!r) return 1;
        const int i = r->index_of_id(id);
        if (i >= 0) r->legs_[i].on = false;
        return 0;
    }

    static bool gate_cb(void* user, uint32_t acct) noexcept {
        auto* r = static_cast<PaperRouter*>(user);
        if (!r || r->n_ == 0) return true;
        return r->acct_on(acct);
    }

    // Publishes a Pull intent for the counter that owns the child. A router
    // without legs lets the old single-venue path handle cancels itself.
    static int cancel_cb(void* user, uint64_t tag, uint32_t name, uint32_t acct) noexcept {
        auto* r = static_cast<CancelCtx*>(user);
        if (!r || !r->desk) return 1;
        pitlane::Intent pull{};
        pull.tag = tag;
        pull.name = name;
        pull.acct = acct;
        pull.act = static_cast<uint8_t>(pitlane::Act::Pull);
        pull.stamp_us = wall_us();
        return r->desk->intents.publish(pull, 0) ? 0 : 1;
    }

    struct CancelCtx {
        pitlane::Desk* desk{nullptr};
    };

    // One beat drains quotes, prints, and intents. Quotes fan out to every
    // venue; a stopped leg is skipped for both matching and timer work.
    int beat(pitlane::Desk& desk, int64_t now_us) noexcept {
        if (n_ == 0) return -1;

        pitlane::Quote q{};
        bool fresh = false;
        while (desk.quotes.at(quote_cur_, kQuoteReader, q, &fresh)) {
            if (!fresh) break;
            for (int i = 0; i < n_; ++i) {
                legs_[i].venue->set_top(q.name, q.bid_px, q.bid_qty, q.ask_px, q.ask_qty, q.last_px);
            }
            desk.quotes.ack(quote_cur_, kQuoteReader);
            ++quote_cur_;
        }

        const bool tape_first = legs_[0].venue->tape_first() != 0;
        if (tape_first) drain_prints(desk, now_us);
        drain_intents(desk, now_us);
        for (int i = 0; i < n_; ++i) {
            if (!legs_[i].on) continue;
            pitlane::Report buf[32]{};
            const int rn = legs_[i].venue->on_clock(now_us, buf, 32);
            for (int k = 0; k < rn; ++k) (void)desk.reports.publish(buf[k], legs_[i].lane.report_mask);
        }
        if (!tape_first) drain_prints(desk, now_us);
        return 0;
    }

private:
    void drain_prints(pitlane::Desk& desk, int64_t now_us) noexcept {
        pitlane::TapePrint pr{};
        bool pf = false;
        while (desk.prints.at(print_cur_, pitlane::kLoopReader, pr, &pf)) {
            if (!pf) break;
            for (int i = 0; i < n_; ++i) {
                if (!legs_[i].on) continue;
                pitlane::Report buf[32]{};
                const int rn = legs_[i].venue->on_tape(pr.name, pr.px, pr.qty, pr.aggressor, now_us, buf, 32);
                for (int k = 0; k < rn; ++k) (void)desk.reports.publish(buf[k], legs_[i].lane.report_mask);
            }
            desk.prints.ack(print_cur_, pitlane::kLoopReader);
            ++print_cur_;
        }
    }

    void drain_intents(pitlane::Desk& desk, int64_t now_us) noexcept {
        pitlane::Intent in{};
        bool inf = false;
        while (desk.intents.at(intent_cur_, pitlane::kLoopReader, in, &inf)) {
            if (!inf) break;
            // A child carries its funding account. Orders for an account with
            // no configured counter fail closed instead of landing on another
            // account's venue.
            const int li = index_of_acct(in.acct);
            if (li < 0 || !legs_[li].on) {
                if (in.act == static_cast<uint8_t>(pitlane::Act::Enter)) {
                    pitlane::Report r{};
                    r.tag = in.tag;
                    r.name = in.name;
                    r.px = in.px;
                    r.qty = 0;
                    r.left = in.qty;
                    r.stamp_us = now_us;
                    r.side = in.side;
                    r.phase = static_cast<uint8_t>(pitlane::Phase::Denied);
                    r.why = static_cast<uint16_t>(li < 0 ? pitlane::Why::Acct : pitlane::Why::Book);
                    (void)desk.reports.publish(r, 1ull << pitlane::kLoopReader);
                }
            } else {
                pitlane::Report buf[32]{};
                const pitlane::VenueOut out = legs_[li].venue->admit(in, now_us, buf, 32);
                for (int k = 0; k < out.reports; ++k) {
                    (void)desk.reports.publish(buf[k], legs_[li].lane.report_mask);
                }
            }
            desk.intents.ack(intent_cur_, pitlane::kLoopReader);
            ++intent_cur_;
        }
    }

    Leg legs_[kMaxCap]{};
    int n_{0};
    int leg_cap_{kDefaultCap};
    uint64_t quote_cur_{0};
    uint64_t print_cur_{0};
    uint64_t intent_cur_{0};
};

} // namespace trading_paper
