#pragma once

// Published session frames for the console and the pre-trade gate.
//
// One row per session profile. A publisher (the trading thread, once a minute
// or after a reload) rebuilds today's and yesterday's frames and stores them
// with a seqlock; readers copy a row and re-check the generation, so an HTTP
// thread never sees a half-written ladder. Rows are fixed-size and hold no
// pointers, which keeps the copy a short run of cache lines.
//
// Nothing here reads a clock. The caller passes the second of the day it holds,
// so a replay, a paper run and a live run share one code path.

#include "pitlane/book/session_frame.hpp"
#include "pitlane/time/cycle.hpp"
#include "pitlane/util/hint.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace pitlane {

inline constexpr int kSessionRows = 16;

struct SessionRowView {
    char id[24]{}; ///< session_profile_id, e.g. `hkstock` or `future-night-2300`
    SessionProfileSpec spec{};
    SessionDay prev{};
    SessionDay today{};
};

struct SessionPhaseView {
    int32_t ymd{0};
    int32_t sec{0};
    uint8_t session{0}; ///< 0 when the venue has no session today
    uint8_t half{0};
    uint8_t order{0};    ///< new orders accepted now
    uint8_t cancel{0};   ///< cancels accepted now
    uint8_t known{0};    ///< 1 once a span covers this second
    uint8_t modelled{0}; ///< 1 when a ladder exists, so "closed" is authoritative
    PhaseKind kind{PhaseKind::Closed};
    char id[24]{};
    int32_t next_begin_sec{-1}; ///< next span begin today, -1 when the day is done
    int32_t span_end_sec{-1};   ///< end of the covering span, -1 when unknown
};

class SessionBook {
public:
    // Publishes one row. A writer that reuses an id replaces the row in place;
    // a new id takes the next free slot. Returns the slot, or -1 when full.
    int put(const char* id, const SessionProfileSpec& spec, const SessionDay& prev, const SessionDay& today) noexcept {
        if (!id || !id[0])
            return -1;
        const uint32_t gen = gen_.load(std::memory_order_relaxed);
        gen_.store(gen + 1, std::memory_order_release);
        int slot = find_unlocked(id);
        if (slot < 0) {
            if (count_ >= kSessionRows) {
                gen_.store(gen + 2, std::memory_order_release);
                return -1;
            }
            slot = count_++;
        }
        SessionRowView& r = row_[slot];
        r = SessionRowView{};
        std::snprintf(r.id, sizeof r.id, "%s", id);
        r.spec = spec;
        r.prev = prev;
        r.today = today;
        gen_.store(gen + 2, std::memory_order_release);
        return slot;
    }

    // Drops every row; the publisher calls this before a rebuild so a profile
    // that disappeared from the config stops being reported.
    void clear() noexcept {
        const uint32_t gen = gen_.load(std::memory_order_relaxed);
        gen_.store(gen + 1, std::memory_order_release);
        count_ = 0;
        gen_.store(gen + 2, std::memory_order_release);
    }

    int count() const noexcept { return count_; }

    bool at(int i, SessionRowView& out) const noexcept {
        if (i < 0 || i >= count_)
            return false;
        for (int spin = 0; spin < 1024; ++spin) {
            const uint32_t g = gen_.load(std::memory_order_acquire);
            if (g & 1u) {
                cpu_relax();
                continue;
            }
            out = row_[i];
            std::atomic_thread_fence(std::memory_order_acquire);
            if (gen_.load(std::memory_order_relaxed) == g)
                return true;
        }
        return false;
    }

    // Phase for one second of the day. Unknown ids report known = 0 so the
    // caller can fall back to "no gate" instead of blocking a product it does
    // not model.
    bool phase(const char* id, int32_t sec, SessionPhaseView& out) const noexcept {
        out = SessionPhaseView{};
        out.sec = sec;
        const int slot = find_unlocked(id);
        if (slot < 0)
            return false;
        SessionRowView row{};
        if (!at(slot, row))
            return false;
        // A profile with no ladder (US stocks) keeps today.session = 1 with no
        // spans; it is unmodelled, so the gate must stay open instead of
        // treating every second as closed.
        if (row.today.session != 0 && row.today.n == 0) {
            std::snprintf(out.id, sizeof out.id, "%s", row.id);
            out.session = row.today.session;
            return false;
        }
        std::snprintf(out.id, sizeof out.id, "%s", row.id);
        out.modelled = 1;
        out.session = row.today.session;
        out.half = row.today.half;
        out.ymd = row.today.ymd;
        const PhaseSpan* span = session_phase_lookup(row.prev, row.today, sec);
        if (!span) {
            out.kind = PhaseKind::Closed;
            out.next_begin_sec = session_next_begin(row.today, sec);
            return true;
        }
        out.known = 1;
        out.kind = span->kind;
        out.order = span->order;
        out.cancel = span->cancel;
        out.span_end_sec = span->end_sec;
        out.next_begin_sec = session_next_begin(row.today, sec);
        return true;
    }

private:
    int find_unlocked(const char* id) const noexcept {
        if (!id || !id[0])
            return -1;
        for (int i = 0; i < count_; ++i) {
            if (std::strcmp(row_[i].id, id) == 0)
                return i;
        }
        return -1;
    }

    SessionRowView row_[kSessionRows]{};
    std::atomic<uint32_t> gen_{0};
    int count_{0};
};

// Fills `book` with one row per distinct profile used by the configured
// instruments. `spec_of` returns the profile for instrument `i`, so a caller
// that pinned a ladder in its config reports that ladder instead of re-deriving
// one from the class. Cold path, called at startup, on reload and at midnight.
template <typename SpecOf>
int session_book_build(SessionBook& book, int instruments, SpecOf spec_of, const SessionCal& cal,
                       int32_t ymd) noexcept {
    book.clear();
    const int32_t prev_ymd = shift_ymd(ymd, -1);
    int rows = 0;
    for (int i = 0; i < instruments; ++i) {
        const SessionProfileSpec spec = spec_of(i);
        if (spec.kind == SessionProfile::Unknown)
            continue;
        char id[24]{};
        (void)session_profile_id(spec, id, sizeof id);
        SessionRowView existing{};
        bool seen = false;
        for (int k = 0; k < book.count(); ++k) {
            if (book.at(k, existing) && std::strcmp(existing.id, id) == 0) {
                seen = true;
                break;
            }
        }
        if (seen)
            continue;
        SessionDay prev{};
        SessionDay today{};
        (void)session_day_build_server(prev_ymd, spec, cal, prev);
        (void)session_day_build_server(ymd, spec, cal, today);
        if (book.put(id, spec, prev, today) >= 0)
            ++rows;
    }
    return rows;
}

} // namespace pitlane
