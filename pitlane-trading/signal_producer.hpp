#pragma once

// Signal production shared by the dedicated `--role signal` process and the
// single-process harness. One fixed slot per subscribed instrument holds the
// same integer FactorPipeline the engine uses, so research, backtest, paper,
// and live all publish the same bar shape. The producer never allocates after
// configuration and never touches the order path.

#include "pitlane/desk/types.hpp"
#include "pitlane/desk/wire.hpp"
#include "pitlane/study/factor.hpp"
#include "pitlane/study/pipeline.hpp"

#include <cstdint>

namespace trading_same {

struct SignalSpecIn {
    uint32_t name{0};
    uint8_t kind{static_cast<uint8_t>(pitlane::FactorKind::Momentum)};
    uint16_t window{16};
    // Minimum spacing between bars for one instrument. The factor still sees
    // every quote; only the broadcast write is throttled.
    int64_t gap_us{10000};
};

// Up to kMaxSlots instruments, two factors each (the selected factor plus the
// OFI confirmation reading). The usable count is chosen before the first add;
// fixed arrays keep the hot path off the heap.
class SignalProducer {
public:
    static constexpr int kMaxSlots = 64;
    static constexpr int kDefaultSlots = 8;
    using Pipe = pitlane::FactorPipeline<2, 256, 1024>;

    bool set_slots(int slots) noexcept {
        if (n_ != 0) return false;
        if (slots < 1) slots = 1;
        if (slots > kMaxSlots) slots = kMaxSlots;
        slots_ = slots;
        return true;
    }
    int slots() const noexcept { return slots_; }

    bool add(const SignalSpecIn& in) noexcept {
        if (in.name == 0 || n_ >= slots_) return false;
        for (int i = 0; i < n_; ++i) {
            if (slot_[i].name == in.name) return false;
        }
        Slot& s = slot_[n_];
        s = Slot{};
        s.name = in.name;
        s.kind = in.kind;
        s.gap_us = in.gap_us > 0 ? in.gap_us : 0;
        pitlane::FactorSpec sig{};
        sig.kind = s.kind;
        sig.window = in.window == 0 ? 2 : in.window;
        if (sig.window > 256) sig.window = 256;
        sig.scale = 1000000;
        if (!s.pipe.add(sig)) return false;
        s.confirm = -1;
        if (s.kind != static_cast<uint8_t>(pitlane::FactorKind::Ofi)) {
            pitlane::FactorSpec ofi{};
            ofi.kind = static_cast<uint8_t>(pitlane::FactorKind::Ofi);
            ofi.window = 2;
            ofi.scale = 1000000;
            if (!s.pipe.add(ofi)) return false;
            s.confirm = 1;
        }
        if (!s.pipe.set_stage(pitlane::PipeStage::Paper)) return false;
        ++n_;
        return true;
    }

    int size() const noexcept { return n_; }

    uint32_t name_at(int i) const noexcept { return i >= 0 && i < n_ ? slot_[i].name : 0; }

    // Feeds one quote. Returns true and fills `out` when a new bar is due for
    // this instrument; the caller owns filing and publishing it.
    bool on_quote(const pitlane::Quote& q, pitlane::SigNote& out) noexcept {
        Slot* s = find(q.name);
        if (!s) return false;
        if (q.bid_px > 0 && q.ask_px > 0 && q.bid_px > q.ask_px) return false;
        int64_t mid = 0;
        if (q.bid_px > 0 && q.ask_px > 0) mid = (q.bid_px + q.ask_px) / 2;
        else if (q.last_px > 0) mid = q.last_px;
        if (mid <= 0) return false;
        const int64_t now = q.local_us > 0 ? q.local_us : q.exch_us;
        if (now <= 0) return false;
        int64_t fwd = 0;
        if (s->prev_px > 0) fwd = (mid - s->prev_px) * 1000000 / s->prev_px;
        if (!s->pipe.on_sample(mid, now, fwd)) return false;
        s->prev_px = mid;
        (void)s->pipe.on_quote(q.bid_px, q.ask_px, q.bid_qty, q.ask_qty, now);
        if (s->gap_us > 0 && s->last_emit > 0 && now - s->last_emit < s->gap_us) return false;
        const char* topic = s->kind == static_cast<uint8_t>(pitlane::FactorKind::Ofi) ? "ofi" : "sig";
        if (!s->pipe.signal(0, 0, out, s->name, topic, now)) return false;
        if (s->confirm >= 0) {
            pitlane::SigNote ofi{};
            if (s->pipe.signal(s->confirm, 0, ofi, s->name, "ofi", now)) {
                (void)pitlane::sig_add_reading(out, "ofi", ofi.value, ofi.scale_ppm, ofi.filled);
            }
        }
        s->last_emit = now;
        ++s->bars;
        return true;
    }

    int64_t bars(int i) const noexcept { return i >= 0 && i < n_ ? slot_[i].bars : 0; }

private:
    struct Slot {
        Pipe pipe{};
        uint32_t name{0};
        uint8_t kind{static_cast<uint8_t>(pitlane::FactorKind::Momentum)};
        int8_t confirm{-1};
        int64_t gap_us{0};
        int64_t prev_px{0};
        int64_t last_emit{0};
        int64_t bars{0};
    };

    Slot* find(uint32_t name) noexcept {
        if (name == 0) return nullptr;
        for (int i = 0; i < n_; ++i) {
            if (slot_[i].name == name) return &slot_[i];
        }
        return nullptr;
    }

    Slot slot_[kMaxSlots]{};
    int n_{0};
    int slots_{kDefaultSlots};
};

}  // namespace trading_same
