#pragma once

// Per-order venue phase lookup for the live adapters.
//
// A call auction and the after-hours fixed-price tail accept only a priced day
// limit order. The engines normalize manual tickets through the console's
// SessionBook; strategy seats and direct desk writers bypass that gate, so each
// counter also needs to know the phase of the instrument at the moment the
// order is sent. This cache derives that phase from the venue-neutral session
// ladder with fixed memory and no locks:
//
//   * localtime_r runs at most once per second;
//   * one SessionDay pair is built per distinct profile and calendar day;
//   * an order is a small integer scan over that day's spans.
//
// Holidays are not loaded here; the console still gates manual tickets and the
// counter rejects a closed day. A holiday-eve night session therefore looks
// open locally and is still refused by the venue.

#include "pitlane/book/session_frame.hpp"
#include "pitlane/book/session_profiles.hpp"

#include <cstdint>
#include <cstdlib>

namespace pitlane {
namespace trading {

class VenuePhaseCache {
public:
    static constexpr int kMaxRows = 24;
    static constexpr uint32_t kNameCap = 1025;  // instrument names are 1..1024
    static constexpr int kMaxOverrides = 256;

    // Loads named custom profiles from sessions.conf. Called at adapter start.
    bool load_sessions(const char* path) noexcept { return profiles_.load(path); }

    // Registers an explicit ladder for one numeric instrument name. A new
    // gateway adapter can use this for its own venue-specific profiles.
    void bind_profile(uint32_t name, const SessionProfileSpec& spec) noexcept {
        if (name == 0) return;
        uint16_t slot = name < kNameCap ? override_idx_[name] : 0;
        if (slot != 0) {
            overrides_[slot - 1].spec = spec;
        } else {
            if (override_n_ >= kMaxOverrides) return;
            slot = static_cast<uint16_t>(++override_n_);
            overrides_[slot - 1].name = name;
            overrides_[slot - 1].spec = spec;
            if (name < kNameCap) override_idx_[name] = slot;
        }
        if (name < kNameCap) {
            name_[name].row = kUnset;
            name_[name].ymd = 0;
        }
    }

    // Reads `instrument = <name> ... [session=<id>]` from instruments.conf and
    // binds the resolved profile. Built-in ids and sessions.conf ids both work.
    bool load_instrument_overrides(const char* path) noexcept {
        if (!path || !path[0]) return false;
        std::FILE* f = std::fopen(path, "r");
        if (!f) return false;
        char line[512];
        while (std::fgets(line, sizeof line, f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (std::strncmp(p, "instrument", 10) != 0) continue;
            char* eq = std::strchr(p, '=');
            if (!eq) continue;
            char* end = nullptr;
            const unsigned long nm = std::strtoul(eq + 1, &end, 10);
            if (end == eq + 1 || nm == 0 || nm >= kNameCap) continue;
            const char* sess = std::strstr(eq + 1, "session=");
            if (!sess) continue;
            sess += 8;
            char id[24]{};
            int n = 0;
            while (sess[n] && sess[n] != ' ' && sess[n] != '\t' && sess[n] != '\r' && sess[n] != '\n' &&
                   sess[n] != '#' && n < static_cast<int>(sizeof id) - 1) {
                id[n] = sess[n];
                ++n;
            }
            id[n] = 0;
            if (!id[0]) continue;
            const SessionProfileSpec* spec = profiles_.find(id);
            SessionProfileSpec builtin{};
            if (!spec && session_profile_parse(id, builtin)) spec = &builtin;
            if (spec && spec->kind != SessionProfile::Unknown && spec->kind != SessionProfile::UsStock)
                bind_profile(static_cast<uint32_t>(nm), *spec);
        }
        std::fclose(f);
        return true;
    }

    // Phase for one instrument at `unix_us`. `klass` is the session_profile_for
    // class ("future" for CTP, "astock" for XTP cash). When `modelled` is set it
    // reports whether a ladder exists; an unmodelled profile is never gated.
    PhaseKind phase_for(const char* klass, const char* code, uint32_t name, int64_t unix_us,
                        bool* modelled = nullptr) noexcept {
        if (modelled) *modelled = false;
        tick(unix_us);
        if (ymd_ == 0) return PhaseKind::Closed;
        int row = -1;
        NameRef* ref = name != 0 && name < kNameCap ? &name_[name] : nullptr;
        if (ref && ref->ymd == ymd_ && ref->row != kUnset) {
            row = ref->row;
        } else {
            SessionProfileSpec spec{};
            const SessionProfileSpec* ov = override_of(name);
            if (ov) {
                spec = *ov;
            } else if (klass && code && code[0]) {
                spec = session_profile_for(klass, code);
            }
            if (spec.kind != SessionProfile::Unknown && spec.kind != SessionProfile::UsStock)
                row = find_or_build(spec, ymd_);
            if (ref) {
                ref->name = name;
                ref->row = static_cast<int8_t>(row);
                ref->ymd = ymd_;
            }
        }
        if (row < 0) return PhaseKind::Closed;
        if (modelled) *modelled = true;
        const Row& r = row_[row];
        const PhaseSpan* span = session_phase_lookup(r.prev, r.today, sec_);
        return span ? span->kind : PhaseKind::Closed;
    }

private:
    static constexpr int8_t kUnset = -2;

    struct Override {
        uint32_t name{0};
        SessionProfileSpec spec{};
    };

    const SessionProfileSpec* override_of(uint32_t name) const noexcept {
        if (name == 0 || name >= kNameCap) return nullptr;
        const uint16_t slot = override_idx_[name];
        return slot != 0 ? &overrides_[slot - 1].spec : nullptr;
    }

    struct Row {
        SessionProfileSpec spec{};
        SessionDay prev{};
        SessionDay today{};
        int32_t ymd{0};
    };

    struct NameRef {
        uint32_t name{0};
        int32_t ymd{0};
        int8_t row{kUnset};
    };

    void tick(int64_t unix_us) noexcept {
        const int64_t sec = unix_us / 1000000;
        if (sec == last_sec_) return;
        last_sec_ = sec;
        if (!session_clock(unix_us, ymd_, sec_)) {
            ymd_ = 0;
            sec_ = 0;
        }
    }

    int find_or_build(const SessionProfileSpec& spec, int32_t ymd) noexcept {
        int slot = -1;
        for (int i = 0; i < rows_; ++i) {
            if (!session_profile_same(row_[i].spec, spec)) continue;
            slot = i;
            break;
        }
        if (slot < 0) {
            if (rows_ >= kMaxRows) return -1;
            slot = rows_++;
            row_[slot] = Row{};
            row_[slot].spec = spec;
        }
        Row& r = row_[slot];
        if (r.ymd != ymd) {
            r.spec = spec;
            r.ymd = ymd;
            (void)session_day_build_server(shift_ymd(ymd, -1), spec, nullptr, r.prev);
            (void)session_day_build_server(ymd, spec, nullptr, r.today);
        }
        return slot;
    }

    Row row_[kMaxRows]{};
    NameRef name_[kNameCap]{};
    SessionProfileTable profiles_{};
    Override overrides_[kMaxOverrides]{};
    uint16_t override_idx_[kNameCap]{};
    int override_n_{0};
    int rows_{0};
    int64_t last_sec_{0};
    int32_t ymd_{0};
    int32_t sec_{0};
};

// Adapter startup helper: reads sessions.conf and the session= pins from
// instruments.conf under `work_dir` (the deployment's run directory). The env
// variables PITLANE_SESSIONS_CONF and PITLANE_INSTRUMENTS_CONF override the
// paths; a missing file simply leaves built-in profiles and code derivation.
inline void load_adapter_session_overrides(VenuePhaseCache& cache, const char* work_dir) noexcept {
    char sessions_path[600];
    const char* sessions = std::getenv("PITLANE_SESSIONS_CONF");
    if (!sessions || !sessions[0]) {
        if (work_dir && work_dir[0]) {
            std::snprintf(sessions_path, sizeof sessions_path, "%s/sessions.conf", work_dir);
            sessions = sessions_path;
        }
    }
    if (sessions && sessions[0]) (void)cache.load_sessions(sessions);
    char instr_path[600];
    const char* instruments = std::getenv("PITLANE_INSTRUMENTS_CONF");
    if (!instruments || !instruments[0]) {
        if (work_dir && work_dir[0]) {
            std::snprintf(instr_path, sizeof instr_path, "%s/instruments.conf", work_dir);
            instruments = instr_path;
        }
    }
    if (instruments && instruments[0]) (void)cache.load_instrument_overrides(instruments);
}

} // namespace trading
} // namespace pitlane
