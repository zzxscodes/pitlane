// Fixed-table recovery index: day roll, tag and counter-handle lookup, attach
// after restart, and replacement of an existing tag.

#include "order_recovery.hpp"
#include "full_flow.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

using trading_recovery::LiveOrderIndex;
using trading_recovery::LiveOrderRec;
using trading_recovery::RecState;

static int failures = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);    \
            ++failures;                                                   \
        }                                                                 \
    } while (0)

static LiveOrderRec make_rec(uint64_t tag, int ref, RecState state, int64_t filled, const char* inst, int32_t day) {
    LiveOrderRec r{};
    r.tag = tag;
    r.order_ref = ref;
    r.front_id = 7;
    r.session_id = 9;
    r.state = static_cast<uint8_t>(state);
    r.qty = 10;
    r.filled = filled;
    r.px = 35000;
    r.trading_day = day;
    r.name = 3;
    r.acct = 1;
    r.updated_us = 1;
    std::snprintf(r.instrument, sizeof r.instrument, "%s", inst);
    std::snprintf(r.exchange, sizeof r.exchange, "%s", "SHFE");
    std::snprintf(r.sys_id, sizeof r.sys_id, "%s", "    12345");
    return r;
}

int main() {
    char path[256];
    std::snprintf(path, sizeof path, "/tmp/pitlane_recovery_%d.idx", static_cast<int>(getpid()));
    std::remove(path);

    {
        LiveOrderIndex idx;
        CHECK(idx.open(path, true));
        CHECK(idx.is_open());
        CHECK(idx.day() == 0);
        idx.roll(20261201);
        CHECK(idx.day() == 20261201);

        CHECK(idx.put(make_rec(11, 101, RecState::Sent, 0, "rb2601", 20261201)));
        CHECK(idx.put(make_rec(12, 102, RecState::Working, 3, "ag2606", 20261201)));
        CHECK(idx.put(make_rec(13, 103, RecState::Terminal, 10, "cu2601", 20261201)));
        CHECK(idx.used() == 3);

        LiveOrderRec out{};
        CHECK(idx.get(12, out));
        CHECK(out.order_ref == 102);
        CHECK(out.filled == 3);
        CHECK(std::strcmp(out.instrument, "ag2606") == 0);

        CHECK(idx.get_ref(101, 7, 9, out));
        CHECK(out.tag == 11);
        CHECK(!idx.get_ref(101, 8, 9, out));  // handle includes front/session
        CHECK(!idx.get(99, out));

        // Replacing the same tag updates in place, it does not consume a slot.
        CHECK(idx.put(make_rec(12, 102, RecState::Terminal, 10, "ag2606", 20261201)));
        CHECK(idx.used() == 3);
        CHECK(idx.get(12, out));
        CHECK(out.state == static_cast<uint8_t>(RecState::Terminal));
        CHECK(out.filled == 10);

        int seen = 0;
        idx.each([&](const LiveOrderRec& r) {
            (void)r;
            ++seen;
        });
        CHECK(seen == 3);

        // Hot path: the order thread keeps the row it was given, so reports do
        // not rescan the table.
        const int row = idx.put_new(make_rec(31, 301, RecState::Sent, 0, "rb2605", 20261201));
        CHECK(row >= 0);
        LiveOrderRec at{};
        CHECK(idx.get_at(row, at));
        CHECK(at.tag == 31);
        at.filled = 4;
        CHECK(idx.put_at(row, at));
        CHECK(idx.get_at(row, at));
        CHECK(at.filled == 4);
        const int row2 = idx.put_new(make_rec(32, 302, RecState::Sent, 0, "rb2605", 20261201));
        CHECK(row2 >= 0);
        CHECK(row2 != row);
        CHECK(!idx.get_at(static_cast<int>(trading_recovery::kIndexCap), at));
    }

    // Attach in a fresh object: the rows survive the process boundary.
    {
        LiveOrderIndex idx;
        CHECK(idx.open(path, false));
        CHECK(idx.day() == 20261201);
        LiveOrderRec out{};
        CHECK(idx.get(11, out));
        CHECK(std::strcmp(out.instrument, "rb2601") == 0);
        CHECK(idx.get_ref(101, 7, 9, out));
        CHECK(out.tag == 11);
        // A terminal row is reusable, so the hot-path insert may have replaced
        // one; the row still active from the first block is the sent one.
        CHECK(idx.get(31, out));
        CHECK(std::strcmp(out.instrument, "rb2605") == 0);
    }

    // New trading day: every previous row is reusable and invisible.
    {
        LiveOrderIndex idx;
        CHECK(idx.open(path, true));
        idx.roll(20261202);
        CHECK(idx.day() == 20261202);
        LiveOrderRec out{};
        CHECK(!idx.get(11, out));
        CHECK(!idx.get(12, out));
        CHECK(idx.used() == 0);
        CHECK(idx.put(make_rec(21, 201, RecState::Working, 0, "rb2605", 20261202)));
        CHECK(idx.get(21, out));
    }

    std::remove(path);

    // Engine side: adopt a working order without touching PMS, then book only
    // the counter fill gap on a live child.
    {
        char dir[128];
        std::snprintf(dir, sizeof dir, "/tmp/pitlane_flow_%d", static_cast<int>(getpid()));
        mkdir(dir, 0700);
        pitlane::Account acct;
        acct.instruments = {"rb2601"};
        acct.work_dir = dir;
        acct.desk_path = std::string(dir) + "/desk.bin";
        pitlane::FullFlow flow;
        CHECK(flow.open(acct, 1, nullptr));
        flow.set_hold(true);
        CHECK(flow.held());
        const int64_t now = 1700000000000000ll;
        const uint64_t tag = 0x123456789abULL;
        CHECK(flow.adopt_order(1, 5, tag, 1, 35000, 10, 3, 1, now));
        CHECK(!flow.adopt_order(1, 5, tag, 1, 35000, 10, 3, 1, now));
        CHECK(!flow.reconcile_child(tag, 3, 35100, now));
        CHECK(flow.reconcile_child(tag, 6, 35100, now));
        CHECK(!flow.reconcile_child(tag, 6, 35100, now));
        CHECK(flow.open_orders() == 1);
        // A terminal counter row closes a live child even with nothing to book.
        const uint64_t tag2 = 0x123456789acULL;
        CHECK(flow.adopt_order(1, 5, tag2, 1, 35000, 4, 0, 1, now));
        CHECK(flow.open_orders() == 2);
        CHECK(flow.reconcile_child(tag2, 0, 0, now, true));
        CHECK(flow.open_orders() == 1);
        flow.set_hold(false);
        CHECK(!flow.held());
        flow.close();
    }

    if (failures == 0) std::printf("recovery index ok\n");
    return failures == 0 ? 0 : 1;
}
