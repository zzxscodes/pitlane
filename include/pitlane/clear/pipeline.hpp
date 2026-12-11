#pragma once

// Day-end clearing pipeline.
//
// The day runs as five ordered steps: import, clear, evaluate, verify, and
// report. A request names the steps it wants; the pipeline closes the request
// over the prerequisites it still needs (evaluate pulls in clear, verify and
// report pull in evaluate). A step can only start when every requested
// prerequisite is done or skipped. A failure leaves the rest blocked instead of
// running on stale numbers. Completing a step again resets its downstream
// results, so a corrected import or clear is recomputed rather than mixed with
// the previous run.
//
// The pipeline stores fixed step slots. It owns no data and calls no callback;
// the caller drives begin/complete/skip around its own work and keeps the
// filters and option switches that the steps read.

#include <cstdint>

namespace pitlane {

enum ClearStep : uint8_t {
    kClearStepImport = 0,
    kClearStepClear = 1,
    kClearStepEval = 2,
    kClearStepVerify = 3,
    kClearStepReport = 4,
    kClearStepCount = 5,
};

inline constexpr uint16_t kClearStepBit(int step) {
    return static_cast<uint16_t>(1u << static_cast<unsigned>(step));
}
inline constexpr uint16_t kClearStepsAll = (1u << kClearStepCount) - 1u;

enum ClearStepState : uint8_t {
    kClearStepIdle = 0,
    kClearStepPending = 1,
    kClearStepRunning = 2,
    kClearStepOk = 3,
    kClearStepFailed = 4,
    kClearStepSkipped = 5,
    kClearStepBlocked = 6,
};

struct ClearStepSlot {
    uint8_t state{kClearStepIdle};
    uint16_t code{0};
    uint32_t runs{0};
    int64_t started_us{0};
    int64_t ended_us{0};
};

struct ClearPipelineOut {
    int ok{0};
    int failed{0};
    int skipped{0};
    int blocked{0};
    int pending{0};
    int64_t elapsed_us{0};
    uint16_t failed_mask{0};
};

class ClearPipeline {
public:
    void reset() noexcept {
        requested_ = 0;
        for (int i = 0; i < kClearStepCount; ++i) slots_[i] = ClearStepSlot{};
    }

    // Adds the prerequisites the request still needs. Earlier successful steps
    // that are not requested stay visible in their slots.
    bool request(uint16_t steps) noexcept {
        if (steps == 0 || (steps & ~kClearStepsAll) != 0) return false;
        const uint16_t explicit_steps = steps;
        uint16_t m = steps;
        if (m & (kClearStepBit(kClearStepEval) | kClearStepBit(kClearStepVerify) |
                 kClearStepBit(kClearStepReport)))
            m |= kClearStepBit(kClearStepClear);
        if (m & (kClearStepBit(kClearStepVerify) | kClearStepBit(kClearStepReport)))
            m |= kClearStepBit(kClearStepEval);
        requested_ = m;
        for (int i = 0; i < kClearStepCount; ++i) {
            const uint16_t bit = kClearStepBit(i);
            if (m & bit) {
                // A step pulled in only to satisfy a prerequisite keeps an
                // already successful result; an explicitly requested step
                // always reruns.
                if (!(explicit_steps & bit) &&
                    (slots_[i].state == kClearStepOk || slots_[i].state == kClearStepSkipped))
                    continue;
                slots_[i].state = kClearStepPending;
                slots_[i].code = 0;
                slots_[i].started_us = 0;
                slots_[i].ended_us = 0;
            } else if (slots_[i].state != kClearStepOk && slots_[i].state != kClearStepSkipped) {
                slots_[i].state = kClearStepIdle;
                slots_[i].code = 0;
            }
        }
        return true;
    }

    uint16_t requested() const noexcept { return requested_; }
    bool requested(int step) const noexcept {
        return step >= 0 && step < kClearStepCount && (requested_ & kClearStepBit(step)) != 0;
    }

    const ClearStepSlot& slot(int step) const noexcept { return slots_[clamp(step)]; }
    uint8_t state(int step) const noexcept { return slots_[clamp(step)].state; }

    // Marks pending steps whose prerequisites failed as blocked.
    void refresh() noexcept {
        for (int i = 0; i < kClearStepCount; ++i) {
            if (slots_[i].state != kClearStepPending) continue;
            uint16_t missing = 0;
            uint16_t failed = 0;
            prereqs(i, missing, failed);
            (void)missing;
            if (failed) {
                slots_[i].state = kClearStepBlocked;
                slots_[i].code = 1;
            }
        }
    }

    // Next step that can start now, or -1.
    int next() noexcept {
        refresh();
        for (int i = 0; i < kClearStepCount; ++i) {
            if (slots_[i].state != kClearStepPending) continue;
            if (ready(i)) return i;
        }
        return -1;
    }

    bool begin(int step, int64_t now_us) noexcept {
        if (step < 0 || step >= kClearStepCount) return false;
        ClearStepSlot& s = slots_[step];
        if (!requested(step) || (s.state != kClearStepPending && s.state != kClearStepFailed &&
                                 s.state != kClearStepBlocked))
            return false;
        s.state = kClearStepRunning;
        s.code = 0;
        s.started_us = now_us;
        s.ended_us = 0;
        ++s.runs;
        return true;
    }

    // `code` zero means success. Success invalidates every later result so a
    // dependent step is recomputed against the new output.
    bool complete(int step, uint16_t code, int64_t now_us) noexcept {
        if (step < 0 || step >= kClearStepCount) return false;
        ClearStepSlot& s = slots_[step];
        if (s.state != kClearStepRunning) return false;
        s.ended_us = now_us;
        s.code = code;
        if (code == 0) {
            s.state = kClearStepOk;
            invalidate_after(step);
        } else {
            s.state = kClearStepFailed;
            block_after(step);
        }
        return true;
    }

    bool skip(int step, uint16_t code, int64_t now_us) noexcept {
        if (step < 0 || step >= kClearStepCount) return false;
        ClearStepSlot& s = slots_[step];
        if (!requested(step) || s.state == kClearStepRunning) return false;
        s.state = kClearStepSkipped;
        s.code = code;
        s.started_us = s.started_us == 0 ? now_us : s.started_us;
        s.ended_us = now_us;
        invalidate_after(step);
        return true;
    }

    bool cancel() noexcept {
        bool any = false;
        for (int i = 0; i < kClearStepCount; ++i) {
            if (slots_[i].state == kClearStepPending || slots_[i].state == kClearStepRunning ||
                slots_[i].state == kClearStepBlocked) {
                slots_[i].state = kClearStepIdle;
                slots_[i].code = 0;
                any = true;
            }
        }
        requested_ = 0;
        return any;
    }

    bool done() noexcept {
        refresh();
        if (requested_ == 0) return true;
        for (int i = 0; i < kClearStepCount; ++i) {
            if (!requested(i)) continue;
            const uint8_t st = slots_[i].state;
            if (st != kClearStepOk && st != kClearStepSkipped) return false;
        }
        return true;
    }

    bool failed() noexcept {
        refresh();
        for (int i = 0; i < kClearStepCount; ++i) {
            if (requested(i) && slots_[i].state == kClearStepFailed) return true;
        }
        return false;
    }

    ClearPipelineOut summary() const noexcept {
        ClearPipelineOut out{};
        int64_t first = 0;
        int64_t last = 0;
        for (int i = 0; i < kClearStepCount; ++i) {
            const ClearStepSlot& s = slots_[i];
            if (!requested(i)) continue;
            switch (s.state) {
                case kClearStepOk: ++out.ok; break;
                case kClearStepFailed:
                    ++out.failed;
                    out.failed_mask = static_cast<uint16_t>(out.failed_mask | kClearStepBit(i));
                    break;
                case kClearStepSkipped: ++out.skipped; break;
                case kClearStepBlocked: ++out.blocked; break;
                case kClearStepPending: ++out.pending; break;
                default: break;
            }
            if (s.started_us > 0 && (first == 0 || s.started_us < first)) first = s.started_us;
            if (s.ended_us > last) last = s.ended_us;
        }
        out.elapsed_us = first > 0 && last >= first ? last - first : 0;
        return out;
    }

    // Clears the stored results of one step and every later step that depends
    // on it, leaving them pending.
    void invalidate_from(int step) noexcept {
        invalidate_after(step - 1);
    }

private:
    static int clamp(int step) noexcept {
        return step < 0 ? 0 : (step >= kClearStepCount ? kClearStepCount - 1 : step);
    }

    void prereqs(int step, uint16_t& missing, uint16_t& failed) const noexcept {
        missing = 0;
        failed = 0;
        const int dep = step == kClearStepClear
                            ? kClearStepImport
                            : (step == kClearStepEval || step == kClearStepReport) ? kClearStepClear
                              : step == kClearStepVerify                             ? kClearStepEval
                                                                                    : -1;
        if (dep < 0) return;
        if (!requested(dep)) return;
        const uint8_t st = slots_[dep].state;
        if (st == kClearStepOk || st == kClearStepSkipped) return;
        if (st == kClearStepFailed || st == kClearStepBlocked)
            failed = kClearStepBit(dep);
        else
            missing = kClearStepBit(dep);
    }

    bool ready(int step) const noexcept {
        uint16_t missing = 0;
        uint16_t failed = 0;
        prereqs(step, missing, failed);
        return missing == 0 && failed == 0;
    }

    void invalidate_after(int step) noexcept {
        for (int i = step + 1; i < kClearStepCount; ++i) {
            if (!requested(i)) continue;
            if (slots_[i].state == kClearStepRunning) continue;
            slots_[i].state = kClearStepPending;
            slots_[i].code = 0;
            slots_[i].started_us = 0;
            slots_[i].ended_us = 0;
        }
    }

    void block_after(int step) noexcept {
        for (int i = step + 1; i < kClearStepCount; ++i) {
            if (!requested(i)) continue;
            if (slots_[i].state == kClearStepRunning) continue;
            slots_[i].state = kClearStepBlocked;
            slots_[i].code = 1;
        }
    }

    ClearStepSlot slots_[kClearStepCount]{};
    uint16_t requested_{0};
};

}  // namespace pitlane
