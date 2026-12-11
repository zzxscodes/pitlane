#pragma once

#include "pitlane/util/hint.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace pitlane {

// Fixed name table filled at startup. The hot path is an open-addressed lookup,
// so a full instrument universe stays one probe away instead of a linear scan.
// Removed seats leave a tombstone in the probe chain and return their name slot
// to a small free list, so an upstream that subscribes and unsubscribes through
// the day does not exhaust the table.
struct InstMap {
    static constexpr int kMax = 1024;
    static constexpr int kSlots = 2048;
    static_assert((kSlots & (kSlots - 1)) == 0, "slots");
    static constexpr uint32_t kTomb = 0xffffffffu;

    char code[kMax][32]{};
    uint32_t name[kMax]{};
    uint32_t slot[kSlots]{};
    uint32_t free_idx[kMax]{};
    int n{0};
    int n_free{0};
    // Seqlock for cold-path writers (connect/reconnect, seat recycling) while
    // the market-data callback keeps probing. Builtins keep the struct plain
    // old data, so it stays copyable for adapters that snapshot the startup map.
    uint32_t ver{0};

    void begin_write() noexcept { __atomic_fetch_add(&ver, 1, __ATOMIC_ACQ_REL); }
    void end_write() noexcept { __atomic_fetch_add(&ver, 1, __ATOMIC_RELEASE); }

    static uint32_t hash(const char* c) noexcept {
        uint32_t h = 2166136261u;
        while (*c) {
            h ^= static_cast<uint8_t>(*c++);
            h *= 16777619u;
        }
        return h;
    }

    static int index_of(uint32_t slot_value) noexcept { return static_cast<int>(slot_value) - 1; }

    bool add(const char* c, uint32_t id) noexcept {
        if (!c || !c[0]) return false;
        const std::size_t len = std::strlen(c);
        if (len >= 32) return false;
        begin_write();
        uint32_t i = hash(c) & static_cast<uint32_t>(kSlots - 1);
        int tomb = -1;
        while (slot[i] != 0) {
            if (slot[i] == kTomb) {
                if (tomb < 0) tomb = static_cast<int>(i);
            } else if (std::strcmp(code[index_of(slot[i])], c) == 0) {
                name[index_of(slot[i])] = id;
                end_write();
                return true;
            }
            i = (i + 1) & static_cast<uint32_t>(kSlots - 1);
        }
        int idx = -1;
        if (n_free > 0) idx = static_cast<int>(free_idx[--n_free]);
        else if (n < kMax) idx = n++;
        else {
            end_write();
            return false;
        }
        std::memcpy(code[idx], c, len + 1);
        name[idx] = id;
        slot[tomb >= 0 ? static_cast<uint32_t>(tomb) : i] = static_cast<uint32_t>(idx) + 1;
        end_write();
        return true;
    }

    // Removes one code. The probe slot becomes a tombstone so lookups past it
    // keep working, and the index is recycled by the next add.
    bool remove(const char* c) noexcept {
        if (!c || !c[0]) return false;
        begin_write();
        uint32_t i = hash(c) & static_cast<uint32_t>(kSlots - 1);
        while (slot[i] != 0) {
            if (slot[i] != kTomb && std::strcmp(code[index_of(slot[i])], c) == 0) {
                const int idx = index_of(slot[i]);
                code[idx][0] = 0;
                name[idx] = 0;
                slot[i] = kTomb;
                if (n_free < kMax) free_idx[n_free++] = static_cast<uint32_t>(idx);
                end_write();
                return true;
            }
            i = (i + 1) & static_cast<uint32_t>(kSlots - 1);
        }
        end_write();
        return false;
    }

    PITLANE_HOT uint32_t find(const char* c) const noexcept {
        if (!c || !c[0]) return 0;
        for (;;) {
            const uint32_t v = __atomic_load_n(&ver, __ATOMIC_ACQUIRE);
            if (v & 1u) {
                cpu_relax();
                continue;
            }
            uint32_t found = 0;
            uint32_t i = hash(c) & static_cast<uint32_t>(kSlots - 1);
            while (slot[i] != 0) {
                if (slot[i] != kTomb) {
                    const int idx = index_of(slot[i]);
                    if (std::strcmp(code[idx], c) == 0) {
                        found = name[idx];
                        break;
                    }
                }
                i = (i + 1) & static_cast<uint32_t>(kSlots - 1);
            }
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            if (__atomic_load_n(&ver, __ATOMIC_ACQUIRE) == v) return found;
        }
    }
};

} // namespace pitlane
