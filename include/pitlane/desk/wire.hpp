#pragma once

#include "pitlane/desk/ring.hpp"
#include "pitlane/order/ledger_view.hpp"
#include "pitlane/util/numeric.hpp"

#include <cstdint>
#include <cstring>
#include <type_traits>

namespace pitlane {

// Bounded records carried on the extra desk lanes.
// Prices and quantities are integers. Times are microseconds.

// One fixed price rung of an algo order. Quantities are integers.
struct AlgoRung {
    int64_t px{0};
    int64_t qty{0};  // <=0 takes the remaining parent size
};

struct AlgoJob {
    uint64_t tag{0};
    uint32_t name{0};
    uint32_t acct{0};
    int64_t px{0};
    int64_t qty{0};
    int64_t cont_begin_us{0};
    int64_t cont_end_us{0};
    int64_t call_begin_us{0};
    int64_t born_us{0};
    int64_t impact_bid{0};
    int64_t impact_ask{0};
    int32_t slip_ticks{0};
    int32_t call_slip{0};
    uint8_t side{0};
    uint8_t chase{0};       // 0 unset, 1 bid, 2 ask, 3 mid, 4 limit
    uint8_t call_chase{0};
    uint8_t roll_left{0};   // leftover call size continues into the continuous session
    uint8_t stop_up_sell{0};
    uint8_t stop_down_buy{0};
    uint8_t sparse{0};      // 0 front, 1 middle, 2 tail
    uint8_t phase{0};       // 1 running, 2 paused
    uint8_t saved_phase{0};
    char style_name[16]{};
    uint8_t rung_n{0};  // 0 uses px/qty; 1..8 walk rungs in order
    uint8_t pad[7]{};
    AlgoRung rungs[8]{};
};

// Counter order snapshot published by the sheet owner. Times are microseconds.
struct ExtOrder {
    uint64_t tag{0};
    uint64_t counter{0};
    uint32_t name{0};
    uint32_t acct{0};
    int64_t px{0};
    int64_t qty{0};
    int64_t filled{0};
    int64_t left{0};
    int64_t send_us{0};
    int64_t ack_us{0};
    int64_t done_us{0};
    uint8_t side{0};
    uint8_t phase{0};
    uint8_t cause{0};
    uint8_t off{0};
    uint8_t hedge{0};
    uint8_t pad[3]{};
};

struct ControlNote {
    uint64_t tag{0};
    uint32_t name{0};
    int64_t stamp_us{0};
    uint8_t kind{0};  // 1 stop, 2 reload, 3 pause, 4 resume, 5 new date, 6 new parameter
    char text[48]{};
};

// Reply for one control note. code 0 means the engine applied it; any other
// value is the refusal reason. tag and name echo the request.
struct ControlAck {
    uint64_t tag{0};
    uint32_t name{0};
    int32_t code{0};
    int64_t stamp_us{0};
    uint8_t kind{0};
    uint8_t applied{0};
    uint16_t pad{0};
    char text[48]{};
};

// Option exercise / abandon request. kind 1 exercises, kind 2 abandons.
struct ExecNote {
    uint64_t tag{0};
    uint32_t name{0};
    uint32_t acct{0};
    int64_t qty{0};
    int64_t stamp_us{0};
    uint8_t kind{0};
    uint8_t hedge{0};  // Hedge; 0 speculates
    uint8_t pad[2]{};
};

struct Pulse {
    uint32_t name{0};
    int64_t stamp_us{0};
    int64_t value{0};
    char topic[24]{};
    uint8_t dense{0};
};

struct TapePrint {
    uint32_t name{0};
    int64_t px{0};
    int64_t qty{0};
    int64_t exch_us{0};
    uint8_t aggressor{0};  // 0 unknown, 1 buy, 2 sell
};

// Ten price rungs. The one-touch quote stays the order path; this note is the
// snapshot a strategy copies when it wants the ladder and the day figures.
inline constexpr int kLadderRungs = 10;

struct LadderRung {
    int64_t px{0};
    int64_t qty{0};
};

struct LadderNote {
    uint32_t name{0};
    uint8_t n_bid{0};
    uint8_t n_ask{0};
    uint8_t phase{0};
    uint8_t pad{0};
    int64_t exch_us{0};
    int64_t local_us{0};
    int64_t last_px{0};
    int64_t last_qty{0};
    int64_t volume{0};
    int64_t turnover{0};
    int64_t open_interest{0};
    int64_t upper_limit{0};
    int64_t lower_limit{0};
    int64_t pre_close{0};
    int64_t open_px{0};
    int64_t high_px{0};
    int64_t low_px{0};
    int64_t iopv{0};
    LadderRung bid[kLadderRungs]{};
    LadderRung ask[kLadderRungs]{};
};

static_assert(std::is_trivially_copyable<LadderNote>::value, "ladder note");
static_assert(sizeof(LadderRung) == 16, "ladder rung");
static_assert(sizeof(LadderNote) == 440, "ladder note stays a fixed snapshot");

struct QueryNote {
    uint64_t req{0};
    uint32_t acct{0};
    uint32_t engine{0};
    int64_t cursor{0};
    uint8_t kind{0};  // 1 position, 2 asset. last==0 is a request, last==1 is the reply
    uint8_t last{0};
    char locate[24]{};
};

// Full ledger row for a cross-process query reply. The request travels on the
// query lane; each note carries the echoed request, a batch sequence, and a
// last flag. Assets and positions use separate rings so neither frame has to
// hold a union of the two large rows.
struct LedgerAssetNote {
    uint64_t req{0};
    uint32_t acct{0};
    uint32_t seq{0};
    uint8_t last{0};
    uint8_t pad[7]{};
    LedgerAsset row{};
};

struct LedgerPositionNote {
    uint64_t req{0};
    uint32_t acct{0};
    uint32_t seq{0};
    uint8_t last{0};
    uint8_t pad[7]{};
    LedgerPosition row{};
};

// Market-data subscribe lane. code is the instrument text.
enum class SubKind : uint8_t {
    Quote = 1,
    Unquote = 2,
    Signal = 3,
    Rebuild = 4,
    MktOrder = 5,
    MktTrade = 6,
    DropSignals = 7
};

inline constexpr int kSigFreqs = 8;
inline constexpr int kSigWant = 16;

struct SubNote {
    uint32_t name{0};
    uint32_t engine{0};
    uint64_t req{0};
    uint8_t kind{0};
    uint8_t n_freq{0};
    uint8_t n_want{0};
    uint8_t pad_sub{0};
    char code[32]{};
    char topic[24]{};
    // Empty lists mean every frequency and every name for this instrument.
    char freq[kSigFreqs][16]{};
    char want[kSigWant][16]{};
};

// One named reading inside a signal bar. scale_ppm is 1000000 when the value
// is already in the caller's units. filled is 1 when the value was carried
// forward from the previous bar. corp_ppm is the corporate-action price
// multiplier in parts per million; 1000000 leaves the raw value unchanged.
inline constexpr int kSigReadings = 20;
inline constexpr int32_t kCorpPpm = 1000000;

struct SigReading {
    char label[16]{};
    int64_t value{0};
    int32_t scale_ppm{kCorpPpm};
    int32_t corp_ppm{kCorpPpm};
    uint8_t filled{0};
    uint8_t pad[7]{};
};
static_assert(sizeof(SigReading) == 40, "one signal reading stays 40 bytes");

// One signal bar on the strategy lane. stamp_us is when the bar was sent.
// computed_us and produced_us stay separate so a reader can see compute time
// apart from send time. freq is a short token such as "tick" or "1m".
// topic and value mirror the first reading so older callers keep working.
// read[] holds up to twenty names from the same bar.
struct SigNote {
    uint32_t name{0};
    int32_t seq{0};
    int64_t stamp_us{0};
    int64_t computed_us{0};
    int64_t produced_us{0};
    int64_t value{0};
    int32_t scale_ppm{kCorpPpm};
    int32_t corp_ppm{kCorpPpm};
    uint8_t last{0};
    uint8_t n_read{0};
    uint8_t filled{0};
    uint8_t pad0{0};
    char freq[16]{};
    char topic[24]{};
    SigReading read[kSigReadings]{};
};
static_assert(sizeof(SigNote) == 896, "signal bar stays a fixed slot");

inline void sig_copy(char* dst, int cap, const char* src) noexcept {
    if (!dst || cap <= 0) return;
    int i = 0;
    if (src) {
        for (; src[i] && i < cap - 1; ++i) dst[i] = src[i];
    }
    for (int j = i; j < cap; ++j) dst[j] = 0;
}

// Appends one reading. The first reading also fills topic, value, scale, and filled.
inline bool sig_add_reading(SigNote& s, const char* label, int64_t value, int32_t scale_ppm,
                            uint8_t filled, int32_t corp_ppm = kCorpPpm) noexcept {
    if (s.n_read >= kSigReadings) return false;
    if (corp_ppm <= 0) corp_ppm = kCorpPpm;
    SigReading& r = s.read[s.n_read++];
    r = SigReading{};
    sig_copy(r.label, static_cast<int>(sizeof r.label), label);
    r.value = value;
    r.scale_ppm = scale_ppm;
    r.corp_ppm = corp_ppm;
    r.filled = filled;
    if (s.n_read == 1) {
        s.value = value;
        s.scale_ppm = scale_ppm;
        s.corp_ppm = corp_ppm;
        s.filled = filled;
        sig_copy(s.topic, static_cast<int>(sizeof s.topic), label);
    }
    return true;
}

// raw * corp_ppm / 1000000. A zero or identity multiplier leaves raw unchanged.
// The product uses a 128-bit intermediate so a large price does not overflow.
PITLANE_HOT inline int64_t apply_corp(int64_t raw, int32_t corp_ppm) noexcept {
    if (raw == 0 || raw == INT64_MIN || corp_ppm == 0 || corp_ppm == kCorpPpm) return raw;
    if (corp_ppm < 0) return raw;
    const bool neg = raw < 0;
    const uint64_t mag = static_cast<uint64_t>(neg ? -raw : raw);
    const Wide prod = mul_wide(mag, static_cast<uint64_t>(corp_ppm));
    uint64_t q = 0;
    if (!div_wide(prod, static_cast<uint64_t>(kCorpPpm), q)) return raw;
    if (q > static_cast<uint64_t>(INT64_MAX)) return raw;
    const int64_t out = static_cast<int64_t>(q);
    return neg ? -out : out;
}

// Running corporate-action product. Both factors are parts per million.
PITLANE_HOT inline int32_t chain_corp(int32_t acc_ppm, int32_t step_ppm) noexcept {
    if (acc_ppm <= 0) acc_ppm = kCorpPpm;
    if (step_ppm <= 0) return acc_ppm;
    if (step_ppm == kCorpPpm) return acc_ppm;
    const int64_t out = apply_corp(acc_ppm, step_ppm);
    if (out <= 0 || out > INT32_MAX) return acc_ppm;
    return static_cast<int32_t>(out);
}

// Public order on the tape. act 1 new, 2 cancel.
struct MktNote {
    uint32_t name{0};
    uint64_t seq{0};
    int64_t px{0};
    int64_t qty{0};
    int64_t stamp_us{0};
    uint8_t side{0};
    uint8_t act{0};
    char code[32]{};
};

// One market-by-order message for the strategy-side depth book. act follows
// BookAct: 1 add, 2 modify, 3 cancel, 4 trade. seq is the venue sequence for
// this instrument; a gap means the strategy must reload that instrument's
// snapshot before applying more notes.
struct MboNote {
    uint64_t id{0};
    uint64_t seq{0};
    int64_t px{0};
    int64_t qty{0};
    int64_t stamp_us{0};
    uint32_t name{0};
    uint16_t venue{0};     // 0 means the primary counter; was the old pad slot
    uint8_t side{0};
    uint8_t act{0};
};

inline void slot_text(char* dst, int cap, const char* src) noexcept {
    if (!dst || cap <= 0) return;
    int i = 0;
    if (src) {
        for (; src[i] && i + 1 < cap; ++i) dst[i] = src[i];
    }
    dst[i] = 0;
}

// Package lane (local). Body capped; oversized payloads stay on Parcel rings.
struct PackageNote {
    uint64_t id{0};
    uint32_t len{0};
    uint16_t kind{0}; // 1 req, 2 rsp
    uint16_t pad{0};
    uint8_t data[240]{};
};

// Log lane: cold/async drain; hot path only publishes the note.
struct LogNote {
    int32_t level{0};
    int32_t pad{0};
    int64_t stamp_us{0};
    char line[112]{};
};

struct ParcelHead {
    uint64_t id{0};
    uint32_t len{0};
};

template <uint32_t Bytes>
struct Parcel {
    ParcelHead head{};
    uint8_t data[Bytes]{};
};

static_assert(std::is_trivially_copyable<AlgoJob>::value, "AlgoJob");
static_assert(sizeof(AlgoJob) == 256, "AlgoJob stays four cache lines");
static_assert(std::is_trivially_copyable<AlgoRung>::value, "AlgoRung");
static_assert(std::is_trivially_copyable<ExtOrder>::value, "ExtOrder");
static_assert(std::is_trivially_copyable<ControlNote>::value, "ControlNote");
static_assert(std::is_trivially_copyable<ControlAck>::value, "ControlAck");
static_assert(std::is_trivially_copyable<ExecNote>::value, "ExecNote");
static_assert(std::is_trivially_copyable<Pulse>::value, "Pulse");
static_assert(std::is_trivially_copyable<TapePrint>::value, "TapePrint");
static_assert(std::is_trivially_copyable<QueryNote>::value, "QueryNote");
static_assert(std::is_trivially_copyable<LedgerAssetNote>::value, "LedgerAssetNote");
static_assert(std::is_trivially_copyable<LedgerPositionNote>::value, "LedgerPositionNote");
static_assert(std::is_trivially_copyable<SubNote>::value, "SubNote");
static_assert(std::is_trivially_copyable<SigNote>::value, "SigNote");
static_assert(std::is_trivially_copyable<MktNote>::value, "MktNote");
static_assert(std::is_trivially_copyable<MboNote>::value, "MboNote");
static_assert(sizeof(MboNote) == 48, "MboNote stays one compact slot");
static_assert(std::is_trivially_copyable<PackageNote>::value, "PackageNote");
static_assert(std::is_trivially_copyable<LogNote>::value, "LogNote");
static_assert(std::is_trivially_copyable<Parcel<32>>::value, "Parcel");

template <uint32_t Bytes, uint32_t Cap>
bool publish_parcel(FanRing<Parcel<Bytes>, Cap>& ring, uint64_t id, const void* data, uint32_t len, uint64_t need) noexcept {
    if (len > Bytes) return false;
    Parcel<Bytes> item{};
    item.head.id = id;
    item.head.len = len;
    if (data && len > 0) std::memcpy(item.data, data, len);
    return ring.publish(item, need);
}

}  // namespace pitlane
