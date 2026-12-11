#pragma once

// Upstream-driven subscription state.
//
// The market-data gateway owns the CTP subscription set, but the caller decides
// what must be subscribed: the console when an operator selects a search hit, a
// strategy when it needs another instrument. Requests cross into the feed
// through a bounded queue, and the feed publishes each assigned seat into a
// fixed board. A removed seat becomes a tombstone and the next subscription
// reuses that row, so `n_` is a high-water mark rather than an active count.
//
// Writers are single-threaded (the feed); readers spin on a sequence counter,
// never a lock. This is cold-path plumbing: the quote and order paths only
// carry the numeric name.

#include "pitlane/time/cycle.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace pitlane {

inline constexpr int kSeatCap = 1024;

struct SeatEntry {
    uint32_t name{0};
    char code[32]{};
};

class SeatBoard {
public:
    // Single writer: the market-data thread that owns the InstMap.
    bool add(uint32_t name, const char* code) noexcept {
        if (name == 0 || !code || !code[0]) return false;
        const std::size_t len = std::strlen(code);
        if (len >= sizeof(SeatEntry::code)) return false;
        begin_write();
        uint32_t n = n_.load(std::memory_order_relaxed);
        int slot = -1;
        for (uint32_t i = 0; i < n; ++i) {
            if (rows_[i].name == name && std::strcmp(rows_[i].code, code) == 0) {
                end_write();
                return true;
            }
            if (slot < 0 && rows_[i].name == 0) slot = static_cast<int>(i);
        }
        if (slot < 0) {
            if (n >= static_cast<uint32_t>(kSeatCap)) {
                end_write();
                return false;
            }
            slot = static_cast<int>(n);
            n = n + 1;
            n_.store(n, std::memory_order_release);
        }
        SeatEntry& row = rows_[slot];
        row.name = name;
        std::memcpy(row.code, code, len + 1);
        end_write();
        return true;
    }

    // Retires one seat. The row stays as a tombstone until add() reuses it, so
    // a name is never silently handed to a different code while readers hold
    // it. The feed calls this only after the counter confirmed the withdraw.
    bool remove(uint32_t name) noexcept {
        if (name == 0) return false;
        begin_write();
        const uint32_t n = n_.load(std::memory_order_relaxed);
        for (uint32_t i = 0; i < n; ++i) {
            if (rows_[i].name != name) continue;
            rows_[i].name = 0;
            rows_[i].code[0] = 0;
            end_write();
            return true;
        }
        end_write();
        return false;
    }

    uint32_t count() const noexcept { return n_.load(std::memory_order_acquire); }

    uint32_t find_name(const char* code) const noexcept {
        if (!code || !code[0]) return 0;
        for (;;) {
            const uint32_t v = ver_.load(std::memory_order_acquire);
            if (v & 1u) {
                cpu_relax();
                continue;
            }
            uint32_t found = 0;
            const uint32_t n = n_.load(std::memory_order_acquire);
            for (uint32_t i = 0; i < n; ++i) {
                if (rows_[i].name != 0 && std::strcmp(rows_[i].code, code) == 0) {
                    found = rows_[i].name;
                    break;
                }
            }
            std::atomic_thread_fence(std::memory_order_acquire);
            if (ver_.load(std::memory_order_acquire) == v) return found;
        }
    }

    // The returned pointer is only stable until the feed next mutates the
    // board (seat remove/reuse). Callers copy it into their own fixed buffer
    // before doing anything else; no caller keeps it across a queue hop.
    const char* find_code(uint32_t name) const noexcept {
        if (name == 0) return "";
        for (;;) {
            const uint32_t v = ver_.load(std::memory_order_acquire);
            if (v & 1u) {
                cpu_relax();
                continue;
            }
            const char* found = "";
            const uint32_t n = n_.load(std::memory_order_acquire);
            for (uint32_t i = 0; i < n; ++i) {
                if (rows_[i].name == name) {
                    found = rows_[i].code;
                    break;
                }
            }
            std::atomic_thread_fence(std::memory_order_acquire);
            if (ver_.load(std::memory_order_acquire) == v) return found;
        }
    }

    const SeatEntry& at(uint32_t i) const noexcept { return rows_[i]; }

    void clear() noexcept {
        begin_write();
        n_.store(0, std::memory_order_release);
        end_write();
    }

private:
    void begin_write() noexcept { ver_.fetch_add(1, std::memory_order_acq_rel); }
    void end_write() noexcept { ver_.fetch_add(1, std::memory_order_release); }

    alignas(64) std::atomic<uint32_t> n_{0};
    alignas(64) std::atomic<uint32_t> ver_{0};
    SeatEntry rows_[kSeatCap]{};
};

// One request from the console or a strategy to the feed. Actions: 1 subscribe
// by code, 2 focus a known name, 3 unsubscribe by name, 4 unsubscribe by code.
struct SubReq {
    uint32_t name{0};
    uint8_t action{0};
    uint8_t pad[3]{};
    char code[32]{};
};

class SubQueue {
public:
    static constexpr int kCap = 64;

    bool push(uint32_t name, uint8_t action, const char* code) noexcept {
        if (code && std::strlen(code) >= sizeof(SubReq::code)) return false;
        while (lock_.test_and_set(std::memory_order_acquire)) cpu_relax();
        const uint32_t h = head_.load(std::memory_order_relaxed);
        const uint32_t t = tail_.load(std::memory_order_relaxed);
        if (h - t >= static_cast<uint32_t>(kCap)) {
            lock_.clear(std::memory_order_release);
            return false;
        }
        SubReq& r = slot_[h % kCap];
        r.name = name;
        r.action = action;
        std::snprintf(r.code, sizeof r.code, "%s", code ? code : "");
        head_.store(h + 1, std::memory_order_release);
        lock_.clear(std::memory_order_release);
        return true;
    }

    bool pop(SubReq& out) noexcept {
        const uint32_t h = head_.load(std::memory_order_acquire);
        const uint32_t t = tail_.load(std::memory_order_relaxed);
        if (h == t) return false;
        out = slot_[t % kCap];
        tail_.store(t + 1, std::memory_order_release);
        return true;
    }

private:
    SubReq slot_[kCap]{};
    std::atomic<uint32_t> head_{0};
    std::atomic<uint32_t> tail_{0};
    std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
};

}  // namespace pitlane
