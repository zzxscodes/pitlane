#pragma once

#include "pitlane/desk/engine.hpp"
#include "pitlane/desk/feed.hpp"
#include "pitlane/desk/runtime.hpp"
#include "pitlane/desk/types.hpp"
#include "pitlane/desk/wire.hpp"
#include "pitlane/util/hint.hpp"

#include <utility>

#include <cstdint>

namespace pitlane {

// Copied subscription ids. The copy is what a later send walks.
struct SubSnap {
    static constexpr int kCap = 128;
    uint32_t id[kCap]{};
    int n{0};

    bool add(uint32_t name) noexcept {
        if (name == 0) return false;
        for (int i = 0; i < n; ++i)
            if (id[i] == name) return true;
        if (n >= kCap) return false;
        id[n++] = name;
        return true;
    }

    int copy_to(uint32_t* dst, int cap) const noexcept {
        if (!dst || cap <= 0 || n <= 0) return 0;
        const int w = n < cap ? n : cap;
        for (int i = 0; i < w; ++i) dst[i] = id[i];
        return w;
    }
};

// Market-data gateway.
// The subclass supplies feed frames. This class only moves notes on the desk.
// Five subscribe failures in a row stop further sends until one succeeds.

class MdEngine : public Engine {
public:
    static constexpr int kSubFailMax = 5;
    using QuoteSinkFn = bool (*)(void*, const Quote&);
    using LadderSinkFn = bool (*)(void*, const LadderNote&);

    // A local multi-gateway deployment runs one MD process per venue. Each
    // process publishes into its own shared-memory shard so the host remains
    // the single writer of the desk quote/ladder broadcast rings.
    void set_quote_sink(QuoteSinkFn fn, void* user) noexcept {
        quote_sink_ = fn;
        quote_sink_user_ = user;
    }
    void set_ladder_sink(LadderSinkFn fn, void* user) noexcept {
        ladder_sink_ = fn;
        ladder_sink_user_ = user;
    }

    unsigned quote_mask{0};
    // Single-process live hosts pass every tick straight to FullFlow and bind
    // no desk quote consumer; publishing into the FanRing would eventually fill
    // its 8192 slots and block new ticks, so they turn this off.
    bool publish_desk_quotes{true};
    unsigned print_mask{0};
    unsigned mkt_mask{1ull << kStratReader};
    unsigned rebuild_mask{1ull << kStratReader};
    unsigned sub_reader{kMdReader};
    WantMask* want{nullptr};

    bool set_up() override { return Engine::set_up(); }

    void loop_task() override { process_subs(); housekeep(); }

    virtual bool subscribe(const char* const* codes, int n) = 0;
    virtual bool unsubscribe(const char* const* codes, int n) {
        (void)codes;
        (void)n;
        return true;
    }
    virtual bool subscribe_signal(const SubNote& note) {
        (void)note;
        return true;
    }
    virtual bool on_sub(const SubNote& note) {
        (void)note;
        return true;
    }

    int sub_fails() const noexcept { return sub_fails_; }
    const SubSnap& subs() const noexcept { return snap_; }
    int copy_subs(uint32_t* dst, int cap) const noexcept { return snap_.copy_to(dst, cap); }

protected:
    PITLANE_HOT bool write_quote(const Quote& q) noexcept {
        if (want && !want->accept(q.name)) return false;
        if (quote_sink_) return quote_sink_(quote_sink_user_, q);
        if (!desk_) return false;
        return desk_->quotes.publish(q, quote_mask);
    }

    // Fills the depth slot in place. A full ring never blocks this writer.
    template <class Fn>
    PITLANE_HOT bool write_ladder(Fn&& fill) noexcept {
        if (ladder_sink_) {
            LadderNote d{};
            fill(d);
            return ladder_sink_(ladder_sink_user_, d);
        }
        if (!desk_) return false;
        desk_->ladders.publish_with(std::forward<Fn>(fill));
        return true;
    }

    PITLANE_HOT bool write_print(const TapePrint& p) noexcept {
        if (!desk_) return false;
        if (want && !want->accept(p.name)) return false;
        return desk_->prints.publish(p, print_mask);
    }

    PITLANE_HOT bool write_signal(const SigNote& s) noexcept {
        if (!desk_) return false;
        desk_->signal_book.file(s);
        desk_->signals.publish(s);
        return true;
    }

    bool set_corp(uint32_t name, int32_t corp_ppm) noexcept {
        return desk_ && desk_->signal_book.set_corp(name, corp_ppm);
    }

    PITLANE_HOT bool write_span(uint32_t name, int64_t bid, int64_t ask, int64_t bid_qty, int64_t ask_qty,
                               int64_t last, int64_t now_us) noexcept {
        return desk_ && desk_->signal_book.poke_span(name, bid, ask, bid_qty, ask_qty, last, now_us);
    }

    PITLANE_HOT bool write_sample(uint32_t name, const char* key, int64_t value, int64_t stamp_us) noexcept {
        if (!desk_) return false;
        HistCell cell{};
        cell.stamp_us = stamp_us;
        cell.value = value;
        cell.scale_ppm = 1000000;
        return desk_->signal_book.push_sample(name, key, cell);
    }

    PITLANE_HOT bool write_factor(uint32_t name, const char* topic, int64_t value, int64_t stamp_us) noexcept {
        SigNote s{};
        s.name = name;
        s.stamp_us = stamp_us;
        s.computed_us = stamp_us;
        s.produced_us = stamp_us;
        s.last = 1;
        sig_copy(s.freq, static_cast<int>(sizeof s.freq), "tick");
        if (!sig_add_reading(s, topic, value, 1000000, 0)) return false;
        return write_signal(s);
    }

    PITLANE_HOT bool write_mkt(const MktNote& m) noexcept {
        if (!desk_) return false;
        return desk_->mkt_ords.publish(m, mkt_mask);
    }

    PITLANE_HOT bool write_mbo(const MboNote& m) noexcept {
        if (!desk_) return false;
        if (want && !want->accept(m.name)) return false;
        desk_->mbo.publish(m);
        return true;
    }

    PITLANE_HOT bool write_rebuild(const Quote& q) noexcept {
        if (!desk_) return false;
        return desk_->rebuilds.publish(q, rebuild_mask);
    }

    void process_subs() noexcept {
        if (!desk_) return;
        ring_take(desk_->subs, sub_cur_, sub_reader, true, [&](const SubNote& n) {
            if (sub_fails_ >= kSubFailMax && n.kind != static_cast<uint8_t>(SubKind::Unquote)) return;
            const char* code = n.code;
            bool ok = true;
            const auto kind = static_cast<SubKind>(n.kind);
            if (kind == SubKind::Unquote) {
                ok = unsubscribe(&code, 1);
            } else if (kind == SubKind::Signal) {
                ok = subscribe_signal(n);
            } else if (kind == SubKind::Quote || n.kind == 0) {
                ok = subscribe(&code, 1);
                if (ok) snap_.add(n.name);
            } else if (kind == SubKind::DropSignals) {
                ok = true;
            } else {
                ok = on_sub(n);
            }
            if (ok) sub_fails_ = 0;
            else ++sub_fails_;
        });
    }

private:
    uint64_t sub_cur_{0};
    int sub_fails_{0};
    SubSnap snap_{};
    QuoteSinkFn quote_sink_{nullptr};
    void* quote_sink_user_{nullptr};
    LadderSinkFn ladder_sink_{nullptr};
    void* ladder_sink_user_{nullptr};
};

} // namespace pitlane
