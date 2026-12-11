#pragma once

// Per-instrument signal history beside the signal ring.
// Each claimed instrument keeps three named series: factors, samples, and
// open bars. Name budgets match a full indicator set (20 / 100 / 10).
// The shelf is fixed, allocation-free, and indexed by instrument number.

#include "pitlane/desk/wire.hpp"
#include "pitlane/study/faces.hpp"
#include "pitlane/study/span.hpp"

#include <cstdint>

namespace pitlane {

inline constexpr uint32_t kSignalSlots = 512;
inline constexpr int kFactorNames = 20;
inline constexpr int kSampleNames = 100;
inline constexpr int kOpenNames = 10;
inline constexpr uint32_t kSignalDepth = 32;

// One point on a factor or sample series.
struct HistCell {
    int64_t stamp_us{0};
    int64_t value{0};
    int32_t scale_ppm{kCorpPpm};
    uint8_t filled{0};
    uint8_t pad[3]{};
};
static_assert(sizeof(HistCell) == 24, "history cell");

// One open bar: frequency, three clocks, and the primary value.
struct OpenBar {
    char freq[16]{};
    char label[24]{};
    int64_t computed_us{0};
    int64_t produced_us{0};
    int64_t sent_us{0};
    int64_t value{0};
    int32_t scale_ppm{kCorpPpm};
    uint8_t filled{0};
    uint8_t pad[3]{};
};

template <class Cell, uint32_t Depth, int N>
inline bool shelf_push(NamedRing<Cell, Depth> (&rings)[N], const char* key, const Cell& cell, int limit) noexcept {
    if (!key || !key[0] || limit <= 0) return false;
    if (limit > N) limit = N;
    int free_slot = -1;
    for (int i = 0; i < limit; ++i) {
        if (rings[i].same_key(key)) return rings[i].push(cell);
        if (free_slot < 0 && !rings[i].used()) free_slot = i;
    }
    if (free_slot < 0) return false;
    if (!rings[free_slot].open(key)) return false;
    return rings[free_slot].push(cell);
}

template <class Cell, uint32_t Depth, int N>
inline bool shelf_latest(const NamedRing<Cell, Depth> (&rings)[N], const char* key, Cell& out) noexcept {
    if (!key || !key[0]) return false;
    for (int i = 0; i < N; ++i) {
        if (!rings[i].same_key(key)) continue;
        return rings[i].latest(out);
    }
    return false;
}

struct SignalShelf {
    struct Slot {
        uint32_t name{0};
        uint8_t used{0};
        uint8_t pad[3]{};
        NamedRing<HistCell, kSignalDepth> factor[kFactorNames]{};
        NamedRing<HistCell, kSignalDepth> sample[kSampleNames]{};
        NamedRing<OpenBar, kSignalDepth> open_bar[kOpenNames]{};
        int32_t corp_ppm{kCorpPpm};
        uint8_t corp_pad[4]{};
        SpanKeep span{};
    };

    Slot* at(uint32_t name) noexcept {
        if (name == 0 || name >= slot_cap_ || name >= kSignalSlots) return nullptr;
        Slot& s = slot_[name];
        if (!s.used) {
            s.used = 1;
            s.name = name;
        }
        return &s;
    }

    const Slot* find(uint32_t name) const noexcept {
        if (name == 0 || name >= slot_cap_ || name >= kSignalSlots) return nullptr;
        const Slot& s = slot_[name];
        return s.used ? &s : nullptr;
    }

    bool push_factor(uint32_t name, const char* key, const HistCell& cell) noexcept {
        Slot* s = at(name);
        return s && shelf_push(s->factor, key, cell, factor_n_);
    }

    bool push_sample(uint32_t name, const char* key, const HistCell& cell) noexcept {
        Slot* s = at(name);
        return s && shelf_push(s->sample, key, cell, sample_n_);
    }

    bool push_open(uint32_t name, const char* key, const OpenBar& bar) noexcept {
        Slot* s = at(name);
        return s && shelf_push(s->open_bar, key, bar, open_n_);
    }

    bool latest_factor(uint32_t name, const char* key, HistCell& out) const noexcept {
        const Slot* s = find(name);
        return s && shelf_latest(s->factor, key, out);
    }

    bool latest_sample(uint32_t name, const char* key, HistCell& out) const noexcept {
        const Slot* s = find(name);
        return s && shelf_latest(s->sample, key, out);
    }

    bool latest_open(uint32_t name, const char* key, OpenBar& out) const noexcept {
        const Slot* s = find(name);
        return s && shelf_latest(s->open_bar, key, out);
    }

    // Files one published bar into the factor series and the open-bar series.
    void file(const SigNote& note) noexcept {
        if (note.name == 0 || note.name >= slot_cap_ || note.name >= kSignalSlots) return;
        HistCell cell{};
        cell.stamp_us = note.stamp_us;
        const int n = note.n_read < kSigReadings ? note.n_read : kSigReadings;
        for (int i = 0; i < n; ++i) {
            const SigReading& r = note.read[i];
            if (!r.label[0]) continue;
            cell.value = r.value;
            cell.scale_ppm = r.scale_ppm;
            cell.filled = r.filled;
            (void)push_factor(note.name, r.label, cell);
        }
        if (!note.topic[0] && !note.freq[0]) return;
        OpenBar bar{};
        sig_copy(bar.freq, static_cast<int>(sizeof bar.freq), note.freq);
        sig_copy(bar.label, static_cast<int>(sizeof bar.label), note.topic);
        bar.computed_us = note.computed_us;
        bar.produced_us = note.produced_us;
        bar.sent_us = note.stamp_us;
        bar.value = note.value;
        bar.scale_ppm = note.scale_ppm;
        bar.filled = note.filled;
        const char* key = note.topic[0] ? note.topic : note.freq;
        (void)push_open(note.name, key, bar);
    }

    bool set_corp(uint32_t name, int32_t corp_ppm) noexcept {
        Slot* s = at(name);
        if (!s || corp_ppm <= 0) return false;
        s->corp_ppm = corp_ppm;
        return true;
    }

    int32_t corp(uint32_t name) const noexcept {
        const Slot* s = find(name);
        return s && s->corp_ppm > 0 ? s->corp_ppm : kCorpPpm;
    }

    bool poke_span(uint32_t name, int64_t bid, int64_t ask, int64_t bid_qty, int64_t ask_qty, int64_t last,
                   int64_t now_us) noexcept {
        Slot* s = at(name);
        return s && span_poke(s->span, bid, ask, bid_qty, ask_qty, last, now_us);
    }

    bool read_span(uint32_t name, SpanRow& out) const noexcept {
        const Slot* s = find(name);
        if (!s || !s->span.seen) return false;
        out = span_row(s->span);
        return true;
    }

    // Startup only, before any name is opened. Depth is a power of two.
    bool tune(uint32_t slots, int factors, int samples, int opens, uint32_t depth) noexcept {
        if (slots < 1u || slots > kSignalSlots) return false;
        if (factors < 1 || factors > kFactorNames) return false;
        if (samples < 1 || samples > kSampleNames) return false;
        if (opens < 1 || opens > kOpenNames) return false;
        if (depth < 2u || depth > kSignalDepth || (depth & (depth - 1u)) != 0u) return false;
        for (uint32_t n = 0; n < kSignalSlots; ++n) {
            Slot& s = slot_[n];
            for (int i = 0; i < kFactorNames; ++i)
                if (!s.factor[i].tune(depth)) return false;
            for (int i = 0; i < kSampleNames; ++i)
                if (!s.sample[i].tune(depth)) return false;
            for (int i = 0; i < kOpenNames; ++i)
                if (!s.open_bar[i].tune(depth)) return false;
        }
        slot_cap_ = slots;
        factor_n_ = factors;
        sample_n_ = samples;
        open_n_ = opens;
        return true;
    }

    uint32_t slot_cap() const noexcept { return slot_cap_; }

    Slot slot_[kSignalSlots]{};
    uint32_t slot_cap_{kSignalSlots};
    int factor_n_{kFactorNames};
    int sample_n_{kSampleNames};
    int open_n_{kOpenNames};
};

}  // namespace pitlane
