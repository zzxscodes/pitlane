#pragma once

// 网关适配器的公共契约。角色层与 main 只依赖这里的 LiveMd / LiveTd，
// 不依赖任何一家柜台的 SDK 类型；每个适配器在 adapters/<name>/ 下实现它们，
// 由 adapters/registry.cpp 按系统 conf 里的 adapter 名字创建。

#include "book_view.hpp"
#include "instrument_catalog.hpp"
#include "market_view.hpp"
#include "seat_board.hpp"

#include "pitlane/desk/instmap.hpp"
#include "pitlane/desk/td_engine.hpp"
#include "pitlane/desk/types.hpp"
#include "pitlane/desk/wire.hpp"
#include "pitlane/order/ledger_view.hpp"
#include "pitlane/time/cycle.hpp"
#include "pitlane/time/hops.hpp"

#include <cstdint>

namespace pitlane {

class Desk;
class WireLog;

// 网关在发单前为每一笔订单保留的本地信息。适配器只填自己需要的字段，
// 回报时把 tag、name、acct 原样带回。
struct LiveOrder {
    uint64_t tag{0};
    uint64_t t0_cycles{0};
    int64_t t0_us{0};
    uint64_t local_ns{0};
    uint64_t gate_ns{0};
    uint32_t name{0};
    uint32_t acct{1};
    uint8_t cause{0};  // force-close reason from the Intent
    uint8_t side{0};
    uint8_t off{0};
    uint8_t style{0};
    int32_t order_ref{0};
    int32_t front_id{0};
    int32_t session_id{0};
    int32_t rec_row{-1};  // durable row this order owns, -1 for an adopted one
    int64_t qty{0};
    char instrument[32]{};
    char exchange[9]{};
    char sys_id[21]{};
};

// 重启对账的统计。柜台没有本地 tag 的在途单会被计数并升级告警。
struct RecoveryStats {
    int32_t day{0};
    int adopted{0};    // working rows matched to a local tag
    int orphans{0};    // working rows with no local tag
    int cancelled{0};  // orphan cancels handed to the counter
    int finished{0};   // local rows the counter no longer works
    int gaps{0};       // rows whose counter fill total exceeds the local one
    int overflowed{0};
    bool done{false};
    bool orphan_alarm{false};  // unresolved orphans have been escalated
};

using MdTickFn = void (*)(void* user, uint32_t name, const Quote& q, uint64_t t0_cycles);
using MdQuoteSinkFn = bool (*)(void* user, const Quote& q);
using MdLadderSinkFn = bool (*)(void* user, const LadderNote& ladder);
// Raw frame hook for collector roles: receives the vendor-neutral raw fields,
// the decoded snapshot, the reconstructed prints, and the receive timestamp.
using RawTapFn = void (*)(void* user, const RawFrame& raw, const DepthSnap& s, const PrintEvent* prints, int np,
                          int64_t recv_mono_us);

class LiveMd {
public:
    virtual ~LiveMd() = default;

    virtual bool set_up() = 0;
    virtual void pre_run() = 0;
    virtual void post_run() = 0;
    virtual void request_stop() = 0;
    virtual void loop_task() = 0;
    virtual bool failed() const = 0;
    virtual bool logged_in() const = 0;

    virtual bool request_subscribe(const char* code) = 0;
    virtual bool request_unsubscribe(const char* code) = 0;
    virtual bool request_unsubscribe_name(uint32_t name) = 0;
    virtual void expire_retired(int64_t now_us) = 0;
    virtual void set_focus(uint32_t name) = 0;

    virtual void bind_desk(Desk* desk) = 0;
    virtual void set_log(WireLog* log) = 0;
    virtual void set_seats(SeatBoard* seats) = 0;
    virtual void set_quote_mask(unsigned mask) = 0;
    virtual void set_publish_desk_quotes(bool on) = 0;
    virtual void set_tick_fn(MdTickFn fn, void* user) = 0;
    virtual void set_quote_sink(MdQuoteSinkFn, void*) {}
    virtual void set_ladder_sink(MdLadderSinkFn, void*) {}

    // Collector support is optional: an adapter that can expose its raw feed
    // for archiving reports true and accepts the raw tap and collector mode;
    // the rest keep the no-op defaults and the collector role rejects them.
    virtual bool collector_capable() const noexcept { return false; }
    virtual void set_collector(bool) noexcept {}
    virtual void set_raw_fn(RawTapFn, void*) noexcept {}

    virtual const MarketBoard& live() const = 0;
    virtual const HopLedger& hops() const = 0;
    virtual const BookSet& books() const = 0;
    virtual const InstMap& inst() const = 0;
};

using TdAcceptFn = void (*)(void* user, const LiveOrder& lo, int64_t now_us, uint64_t roundtrip_ns);
using TdTradeFn = void (*)(void* user, uint64_t tag, uint32_t name, int64_t px, int64_t qty, int64_t now_us);
using TdDoneFn = void (*)(void* user, uint64_t tag, int64_t filled, int status, int64_t now_us);
using TdRejectFn = void (*)(void* user, uint64_t tag, int err_id, int64_t now_us);
using TdLedgerFn = void (*)(void* user, int kind, const LedgerAsset* assets, int n_assets,
                            const LedgerPosition* positions, int n_positions, int64_t stamp_us);
using TdRecoveryFn = void (*)(void* user, const RecoveryStats& stats, int64_t now_us);
using TdMultFn = int64_t (*)(void* user, uint32_t name);

// Exercise/abandon progress reported by a trading gateway.
enum : uint8_t { kExecSubmitted = 1, kExecWorking = 2, kExecDone = 3, kExecRejected = 4 };
using TdExecFn = void (*)(void* user, const ExecNote& note, uint8_t phase, int code, const char* msg,
                          int64_t now_us);

class LiveTd : public TdClient {
public:
    virtual ~LiveTd() = default;

    virtual bool start() = 0;
    virtual void stop() = 0;
    virtual bool can_trade() const = 0;
    virtual bool failed() const = 0;
    virtual bool recovered() const = 0;
    virtual const RecoveryStats& recovery_stats() const = 0;

    virtual int insert(const Intent& in) = 0;
    virtual int cancel(uint64_t tag, uint32_t name) = 0;
    virtual void note_t0(uint64_t tag, uint64_t t0_cycles, int64_t t0_us, uint64_t local_ns) = 0;

    virtual void recovery_poll(int64_t now_us) = 0;
    virtual void qry_expire(int64_t now_us) = 0;
    virtual void query_ledger() = 0;
    virtual void catalog_poll(int64_t now_us) = 0;

    virtual void bind_inst(const InstMap& map) = 0;
    virtual void set_seats(const SeatBoard* seats) = 0;
    virtual void set_scale(const CycleScale* scale) = 0;
    virtual void set_log(WireLog* log) = 0;
    virtual void set_catalog(InstrumentCatalog* cat) = 0;
    virtual void set_report_sink(TdEngine* eng) = 0;

    virtual void set_accept(TdAcceptFn fn, void* user) = 0;
    virtual void set_trade(TdTradeFn fn, void* user) = 0;
    virtual void set_done(TdDoneFn fn, void* user) = 0;
    virtual void set_reject(TdRejectFn fn, void* user) = 0;
    virtual void set_ledger(TdLedgerFn fn, void* user) = 0;
    virtual void set_ledger_acct(uint32_t acct) = 0;
    virtual void set_instrument_mult(TdMultFn fn, void* user) = 0;

    virtual void set_recovery_policy(bool cancel_orphans) = 0;
    virtual void set_recovery_timeout(int ms) = 0;
    virtual void set_orphan_grace(int ms) = 0;
    virtual void set_recovery(TdRecoveryFn fn, void* user) = 0;

    // Option exercise result sink. Adapters that do not support exercise keep
    // the no-op default and simply never report a result.
    virtual void set_exec_result(TdExecFn fn, void* user) {
        (void)fn;
        (void)user;
    }

    // Order-path histograms for this gateway process. Adapters that time a hop
    // call note(); the rest stay empty and the console shows no samples.
    const HopLedger& hops() const noexcept { return hops_; }

protected:
    HopLedger hops_{};
};

}  // namespace pitlane
