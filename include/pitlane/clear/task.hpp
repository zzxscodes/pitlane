#pragma once

// Clearing task requests and state machine.
//
// A clearing request names an action (start/cancel), a process mode
// (real-subscription intraday or end-of-day daily task), the step mask, an
// optional date range, and optional filters by trader, product, strategy,
// account, and symbol list. The board keeps a fixed set of task slots, each
// owning a ClearPipeline, and rejects malformed requests up front so the
// console never shows a task that could not run.
//
// The console drives begin/complete/skip around its own pipeline work; the
// board records timing, summary counters, failure masks, and history in place.

#include "pitlane/clear/pipeline.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pitlane {

enum ClearTaskAction : uint8_t {
    kTaskActionStart = 1,
    kTaskActionCancel = 2,
};

enum ClearTaskMode : uint8_t {
    kTaskModeRealSub = 1,
    kTaskModeDaily = 2,
};

enum ClearTaskState : uint8_t {
    kTaskPending = 0,
    kTaskRunning = 1,
    kTaskDone = 2,
    kTaskFailed = 3,
    kTaskCancelled = 4,
};

inline const char* clear_task_state_name(uint8_t s) noexcept {
    switch (s) {
        case kTaskPending: return "pending";
        case kTaskRunning: return "running";
        case kTaskDone: return "done";
        case kTaskFailed: return "failed";
        case kTaskCancelled: return "cancelled";
        default: return "unknown";
    }
}

inline const char* clear_task_mode_name(uint8_t m) noexcept {
    switch (m) {
        case kTaskModeRealSub: return "realsub";
        case kTaskModeDaily: return "daily";
        default: return "unknown";
    }
}

struct ClearTaskReq {
    uint32_t id{0};  // cancel target
    uint8_t action{kTaskActionStart};
    uint8_t mode{kTaskModeDaily};
    uint16_t steps{kClearStepsAll};
    int32_t date_from{0};  // yyyymmdd, 0 means open
    int32_t date_to{0};
    char trader_id[24]{};
    char product_id[24]{};
    char strategy_id[24]{};
    char account[24]{};
    char symbols[128]{};
    uint32_t acct{0};
};

struct ClearTaskMeta {
    int32_t date{0};
    uint32_t acct{0};
    uint32_t symbol{0};
    char symbol_code[32]{};
    char trader_id[24]{};
    char product_id[24]{};
    char strategy_id[24]{};
    char account[24]{};
};

inline bool clear_task_symbol_match(const char* list, const ClearTaskMeta& meta) noexcept {
    if (!list || !list[0]) return true;
    char want[32]{};
    if (meta.symbol != 0) std::snprintf(want, sizeof want, "%u", meta.symbol);
    const char* p = list;
    while (*p) {
        while (*p == ',' || *p == ' ' || *p == ';' || *p == '\t') ++p;
        if (!*p) break;
        const char* start = p;
        while (*p && *p != ',' && *p != ' ' && *p != ';' && *p != '\t') ++p;
        const std::size_t len = static_cast<std::size_t>(p - start);
        if (meta.symbol_code[0] && std::strlen(meta.symbol_code) == len &&
            std::strncmp(meta.symbol_code, start, len) == 0)
            return true;
        if (want[0] && std::strlen(want) == len && std::strncmp(want, start, len) == 0) return true;
    }
    return false;
}

inline bool clear_task_match(const ClearTaskReq& req, const ClearTaskMeta& meta) noexcept {
    auto str_ok = [](const char* want, const char* got) -> bool {
        if (!want || !want[0]) return true;
        return std::strcmp(want, got ? got : "") == 0;
    };
    if (!str_ok(req.trader_id, meta.trader_id)) return false;
    if (!str_ok(req.product_id, meta.product_id)) return false;
    if (!str_ok(req.strategy_id, meta.strategy_id)) return false;
    if (!str_ok(req.account, meta.account)) return false;
    if (req.acct != 0 && meta.acct != 0 && req.acct != meta.acct) return false;
    if (meta.date != 0) {
        if (req.date_from > 0 && meta.date < req.date_from) return false;
        if (req.date_to > 0 && meta.date > req.date_to) return false;
    }
    if (!clear_task_symbol_match(req.symbols, meta)) return false;
    return true;
}

struct ClearTaskSlot {
    uint32_t id{0};
    uint8_t state{kTaskPending};
    uint8_t mode{kTaskModeDaily};
    uint16_t steps{kClearStepsAll};
    int32_t date_from{0};
    int32_t date_to{0};
    uint32_t acct{0};
    char trader_id[24]{};
    char product_id[24]{};
    char strategy_id[24]{};
    char account[24]{};
    char symbols[128]{};
    int64_t created_us{0};
    int64_t started_us{0};
    int64_t ended_us{0};
    int ok{0};
    int failed{0};
    int skipped{0};
    int blocked{0};
    int pending{0};
    uint16_t failed_mask{0};
    uint32_t rows{0};
    uint32_t breaks{0};
    char note[128]{};
    ClearPipeline pipeline{};
};

template <int Cap = 16>
class ClearTaskBoard {
public:
    static_assert(Cap >= 2, "task capacity");

    void reset() noexcept {
        n_ = 0;
        next_id_ = 1;
        for (int i = 0; i < Cap; ++i) slots_[i] = ClearTaskSlot{};
    }

    int count() const noexcept { return n_; }
    const ClearTaskSlot& at(int i) const noexcept { return slots_[i < 0 ? 0 : (i >= n_ ? n_ - 1 : i)]; }
    uint32_t next_id() const noexcept { return next_id_; }

    ClearTaskSlot* find(uint32_t id) noexcept {
        for (int i = 0; i < n_; ++i) {
            if (slots_[i].id == id) return &slots_[i];
        }
        return nullptr;
    }
    const ClearTaskSlot* find(uint32_t id) const noexcept {
        for (int i = 0; i < n_; ++i) {
            if (slots_[i].id == id) return &slots_[i];
        }
        return nullptr;
    }

    // Validates and submits a request. A cancel action targets `req.id` and
    // returns true only when that task existed and was still cancellable.
    bool submit(const ClearTaskReq& req, int64_t now_us, uint32_t* out_id = nullptr) noexcept {
        if (req.action == kTaskActionCancel) return cancel_id(req.id, now_us);
        if (req.action != kTaskActionStart) return false;
        if (req.mode != kTaskModeRealSub && req.mode != kTaskModeDaily) return false;
        if (req.date_from > 0 && req.date_to > 0 && req.date_from > req.date_to) return false;
        const uint16_t steps = req.steps == 0 ? kClearStepsAll : req.steps;
        if ((steps & ~kClearStepsAll) != 0) return false;
        if (n_ >= Cap && !evict_one()) return false;
        ClearTaskSlot& s = slots_[n_++];
        s = ClearTaskSlot{};
        s.id = next_id_++;
        s.state = kTaskPending;
        s.mode = req.mode;
        s.steps = steps;
        s.date_from = req.date_from;
        s.date_to = req.date_to;
        s.acct = req.acct;
        std::snprintf(s.trader_id, sizeof s.trader_id, "%s", req.trader_id);
        std::snprintf(s.product_id, sizeof s.product_id, "%s", req.product_id);
        std::snprintf(s.strategy_id, sizeof s.strategy_id, "%s", req.strategy_id);
        std::snprintf(s.account, sizeof s.account, "%s", req.account);
        std::snprintf(s.symbols, sizeof s.symbols, "%s", req.symbols);
        s.created_us = now_us;
        s.pipeline.reset();
        s.pipeline.request(steps);
        if (out_id) *out_id = s.id;
        return true;
    }

    bool start(uint32_t id, int64_t now_us) noexcept {
        ClearTaskSlot* s = find(id);
        if (!s || s->state != kTaskPending) return false;
        s->state = kTaskRunning;
        s->started_us = now_us;
        return true;
    }

    bool begin_step(uint32_t id, int step, int64_t now_us) noexcept {
        ClearTaskSlot* s = find(id);
        if (!s || s->state != kTaskRunning) return false;
        return s->pipeline.begin(step, now_us);
    }

    bool complete_step(uint32_t id, int step, uint16_t code, int64_t now_us) noexcept {
        ClearTaskSlot* s = find(id);
        if (!s || s->state != kTaskRunning) return false;
        if (!s->pipeline.complete(step, code, now_us)) return false;
        sync(*s, now_us);
        return true;
    }

    bool skip_step(uint32_t id, int step, uint16_t code, int64_t now_us) noexcept {
        ClearTaskSlot* s = find(id);
        if (!s || s->state != kTaskRunning) return false;
        if (!s->pipeline.skip(step, code, now_us)) return false;
        sync(*s, now_us);
        return true;
    }

    // Stores the task's row/break counters and settles the state if the
    // pipeline is finished or failed.
    bool finalize(uint32_t id, int64_t now_us, uint32_t rows = 0, uint32_t breaks = 0,
                  const char* note = nullptr) noexcept {
        ClearTaskSlot* s = find(id);
        if (!s) return false;
        s->rows = rows;
        s->breaks = breaks;
        if (note) std::snprintf(s->note, sizeof s->note, "%s", note);
        if (s->state == kTaskRunning) sync(*s, now_us);
        return true;
    }

    bool cancel_id(uint32_t id, int64_t now_us) noexcept {
        ClearTaskSlot* s = find(id);
        if (!s) return false;
        if (s->state == kTaskDone || s->state == kTaskFailed || s->state == kTaskCancelled) return false;
        s->pipeline.cancel();
        s->state = kTaskCancelled;
        s->ended_us = now_us;
        std::snprintf(s->note, sizeof s->note, "cancelled");
        return true;
    }

    // Removes the oldest terminal slot so a new task can be admitted.
    bool evict_one() noexcept {
        for (int i = 0; i < n_; ++i) {
            if (slots_[i].state == kTaskDone || slots_[i].state == kTaskFailed ||
                slots_[i].state == kTaskCancelled) {
                for (int k = i; k + 1 < n_; ++k) slots_[k] = slots_[k + 1];
                --n_;
                slots_[n_] = ClearTaskSlot{};
                return true;
            }
        }
        return false;
    }

private:
    static void sync(ClearTaskSlot& s, int64_t now_us) noexcept {
        const ClearPipelineOut sum = s.pipeline.summary();
        s.ok = sum.ok;
        s.failed = sum.failed;
        s.skipped = sum.skipped;
        s.blocked = sum.blocked;
        s.pending = sum.pending;
        s.failed_mask = sum.failed_mask;
        if (sum.failed > 0 || s.pipeline.failed()) {
            s.state = kTaskFailed;
            s.ended_us = now_us;
        } else if (s.pipeline.done()) {
            s.state = kTaskDone;
            s.ended_us = now_us;
        }
    }

    ClearTaskSlot slots_[Cap]{};
    int n_{0};
    uint32_t next_id_{1};
};

}  // namespace pitlane
