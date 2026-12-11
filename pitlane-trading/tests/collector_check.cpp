// Round-trip check for the raw market-data tape: header, per-file instrument
// map, day rotation, sequence numbering, counters, and close semantics.

#include "adapters/adapter.hpp"
#include "adapters/registry.hpp"
#include "collector/md_export.hpp"
#include "collector/md_raw.hpp"
#include "mp_share.hpp"
#include "pitlane/ops/gateway.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <filesystem>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace {

int g_fail = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_fail;                                                      \
        }                                                                  \
    } while (0)

void copy(char* dst, std::size_t cap, const char* src) {
    std::snprintf(dst, cap, "%s", src);
}

// Synthetic collector tree for the CLI pipeline test. One instrument, one
// trading day, enough rows for the research sweep.
int make_fixture(const char* dir) {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    pitlane::MdRawTape tape;
    if (!tape.open(dir, "ctp", 10)) return 1;
    const char* day = "20261204";
    for (int i = 0; i < 3000; ++i) {
        pitlane::MdRawRecord e{};
        e.kind = pitlane::kMdRawEvent;
        e.name = 1;
        e.recv_us = 34200000000ll + static_cast<int64_t>(i) * 10000;
        e.recv_mono_us = static_cast<int64_t>(i) * 10000;
        e.exch_us = e.recv_us;
        e.local_us = e.recv_us;
        copy(e.instrument, sizeof e.instrument, "au2602");
        copy(e.exchange, sizeof e.exchange, "SHFE");
        copy(e.trading_day, sizeof e.trading_day, day);
        copy(e.action_day, sizeof e.action_day, day);
        copy(e.update_time, sizeof e.update_time, "09:30:00");
        e.update_ms = i % 1000;
        e.status = 1;
        e.n_bid = 1;
        e.n_ask = 1;
        const double mid = 3500.0 + 8.0 * std::sin(static_cast<double>(i) / 40.0) +
                           0.02 * static_cast<double>(i % 13);
        e.last_px = mid;
        e.open_px = 3500.0;
        e.high_px = mid + 2.0;
        e.low_px = mid - 2.0;
        e.volume = static_cast<double>(i + 1);
        e.turnover = e.volume * mid;
        e.open_interest = 100000.0;
        e.upper_limit = 3800.0;
        e.lower_limit = 3200.0;
        e.bid_px[0] = mid - 0.2;
        e.bid_qty[0] = 5.0 + (i % 7);
        e.ask_px[0] = mid + 0.2;
        e.ask_qty[0] = 6.0 + (i % 5);
        if (!tape.note(e)) return 1;
        pitlane::MdRawRecord p{};
        p.kind = pitlane::kMdRawPrint;
        p.name = 1;
        p.recv_us = e.recv_us;
        p.recv_mono_us = e.recv_mono_us;
        p.exch_us = e.exch_us;
        p.local_us = e.local_us;
        copy(p.instrument, sizeof p.instrument, "au2602");
        copy(p.trading_day, sizeof p.trading_day, day);
        p.print_px = static_cast<int64_t>(mid * 10000.0 + 0.5);
        p.print_qty = 1;
        p.print_volume = static_cast<int64_t>(i + 1);
        p.print_turnover = static_cast<int64_t>(e.turnover);
        p.aggressor = 1;
        (void)tape.note(p);
    }
    tape.close();
    std::printf("fixture: %s events=%llu prints=%llu\n", dir,
                static_cast<unsigned long long>(tape.events()),
                static_cast<unsigned long long>(tape.prints()));
    return tape.events() > 0 ? 0 : 1;
}

// The console-facing half: a collector row carries kind and live counters
// through the shared gateway board.
void share_check() {
    char base[256];
    std::snprintf(base, sizeof base, "/tmp/pitlane_collector_share_%d", static_cast<int>(::getpid()));
    ::mkdir(base, 0755);
    char path[320];
    std::snprintf(path, sizeof path, "%s/mp_share.bin", base);
    pitlane::MapInfo map{};
    trading_mp::MpShare* sh = trading_mp::mp_share_open(path, true, &map);
    CHECK(sh != nullptr);
    if (sh) {
        trading_mp::mp_gw_state(sh, "simnow", 7, pitlane::kGwCollector, pitlane::kGwRunning, 11, 22, 33, 44);
        trading_mp::GwShare rows[4]{};
        const int n = sh->local_gw.snapshot(rows, 4);
        CHECK(n >= 1);
        if (n >= 1) {
            CHECK(std::strcmp(rows[0].id, "simnow") == 0);
            CHECK(rows[0].kind == pitlane::kGwCollector);
            CHECK(rows[0].state == pitlane::kGwRunning);
            CHECK(rows[0].events == 11);
            CHECK(rows[0].prints == 22);
            CHECK(rows[0].dropped == 33);
            CHECK(rows[0].bytes == 44);
        }
        pitlane::map_release(&map);
    }
    std::remove(path);
    ::rmdir(base);
}

// Operator-side helpers used by the live SimNow smoke test. They open the
// shared block exactly like the console does.
int gw_dump(const char* work_dir, const char* id) {
    char path[600];
    std::snprintf(path, sizeof path, "%s/mp_share.bin", work_dir);
    pitlane::MapInfo map{};
    trading_mp::MpShare* sh = trading_mp::mp_share_open(path, false, &map);
    if (!sh) {
        std::fprintf(stderr, "share open failed\n");
        return 2;
    }
    trading_mp::GwShare rows[16]{};
    const int n = sh->local_gw.snapshot(rows, 16);
    int rc = 1;
    for (int i = 0; i < n; ++i) {
        if (std::strcmp(rows[i].id, id) != 0) continue;
        std::printf("kind=%u state=%u events=%llu prints=%llu dropped=%llu bytes=%llu\n",
                    static_cast<unsigned>(rows[i].kind), static_cast<unsigned>(rows[i].state),
                    static_cast<unsigned long long>(rows[i].events),
                    static_cast<unsigned long long>(rows[i].prints),
                    static_cast<unsigned long long>(rows[i].dropped),
                    static_cast<unsigned long long>(rows[i].bytes));
        rc = 0;
        break;
    }
    pitlane::map_release(&map);
    return rc;
}

int gw_cmd(const char* work_dir, const char* id, uint8_t action) {    char path[600];
    std::snprintf(path, sizeof path, "%s/mp_share.bin", work_dir);
    pitlane::MapInfo map{};
    trading_mp::MpShare* sh = trading_mp::mp_share_open(path, false, &map);
    if (!sh) {
        std::fprintf(stderr, "share open failed\n");
        return 2;
    }
    trading_mp::mp_gw_cmd_send(sh, id, action);
    pitlane::map_release(&map);
    return 0;
}

void registry_check() {
    char path[256];
    std::snprintf(path, sizeof path, "/tmp/pitlane_gw_registry_%d.conf", static_cast<int>(::getpid()));
    std::FILE* f = std::fopen(path, "wb");
    CHECK(f != nullptr);
    if (f) {
        std::fputs("gateway = simnow collector ctp sim-live 0 live\n", f);
        std::fclose(f);
        pitlane::GatewayRegistry r;
        CHECK(r.load(path));
        const int i = r.index_of("simnow");
        CHECK(i >= 0);
        if (i >= 0) {
            CHECK(r.spec(i).kind == pitlane::kGwCollector);
            CHECK(std::strcmp(r.spec(i).adapter, "ctp") == 0);
        }
        std::remove(path);
    }
}

void fill_event(pitlane::MdRawRecord& r, uint32_t name, const char* code, const char* exchange,
                const char* day, int64_t recv_us) {
    r = pitlane::MdRawRecord{};
    r.kind = pitlane::kMdRawEvent;
    r.name = name;
    r.recv_us = recv_us;
    r.recv_mono_us = recv_us + 7;
    r.exch_us = 34200000000ll + recv_us;
    r.local_us = recv_us;
    copy(r.instrument, sizeof r.instrument, code);
    copy(r.exchange, sizeof r.exchange, exchange);
    copy(r.trading_day, sizeof r.trading_day, day);
    copy(r.action_day, sizeof r.action_day, day);
    copy(r.update_time, sizeof r.update_time, "09:30:00");
    r.update_ms = static_cast<int32_t>(recv_us % 1000);
    r.status = 1; // kCtpTrading
    r.n_bid = 1;
    r.n_ask = 1;
    r.last_px = 3500.0;
    r.volume = 12345.0;
    r.turnover = 43210000.0;
    r.bid_px[0] = 3499.0;
    r.bid_qty[0] = 10.0;
    r.ask_px[0] = 3501.0;
    r.ask_qty[0] = 12.0;
}

void fill_print(pitlane::MdRawRecord& r, uint32_t name, const char* code, const char* day, int64_t recv_us) {
    r = pitlane::MdRawRecord{};
    r.kind = pitlane::kMdRawPrint;
    r.name = name;
    r.recv_us = recv_us;
    r.recv_mono_us = recv_us + 7;
    r.exch_us = 34200000000ll + recv_us;
    r.local_us = recv_us;
    copy(r.instrument, sizeof r.instrument, code);
    copy(r.trading_day, sizeof r.trading_day, day);
    r.print_px = 35000000;
    r.print_qty = 3;
    r.print_volume = 12348;
    r.print_turnover = 43220500;
    r.aggressor = 1;
}

std::string find_tape(const std::string& dir) {
    DIR* d = ::opendir(dir.c_str());
    if (!d) return std::string();
    std::string found;
    while (dirent* e = ::readdir(d)) {
        const std::size_t n = std::strlen(e->d_name);
        if (n > 5 && std::strcmp(e->d_name + n - 5, ".plmd") == 0) {
            found = dir + "/" + e->d_name;
            break;
        }
    }
    ::closedir(d);
    return found;
}

// Exercises the offline export the console runs: quote CSV plus one prints
// sidecar per instrument, both non-empty.
int export_check(const char* src) {
    char out[256];
    std::snprintf(out, sizeof out, "/tmp/pitlane_export_check_%d", static_cast<int>(::getpid()));
    std::error_code ec;
    std::filesystem::remove_all(out, ec);
    std::filesystem::create_directories(out, ec);
    pitlane::MdExportStats st{};
    char err[192]{};
    if (!pitlane::md_export(src, out, st, err, sizeof err)) {
        std::fprintf(stderr, "export failed: %s\n", err);
        return 1;
    }
    CHECK(st.rows > 0);
    CHECK(st.prints > 0);
    int found = 0;
    for (const auto& e : std::filesystem::directory_iterator(out, ec)) {
        const std::string name = e.path().filename().string();
        const std::size_t n = name.size();
        if (n < 11 || name.compare(n - 11, 11, ".prints.csv") != 0) continue;
        CHECK(e.file_size() > 48);
        ++found;
    }
    CHECK(found == st.instruments);
    std::filesystem::remove_all(out, ec);
    return g_fail == 0 ? 0 : 1;
}
struct Counts {
    int inst{0};
    int event{0};
    int print{0};
    uint32_t last_event_seq{0};
    uint32_t last_print_seq{0};
    char first_inst[32]{};
};

Counts read_tape(const std::string& path) {
    Counts c{};
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return c;
    pitlane::MdRawHeader h{};
    if (std::fread(&h, sizeof h, 1, f) == 1) {
        CHECK(std::memcmp(h.magic, "PLMD", 4) == 0);
        CHECK(h.version == pitlane::kMdRawVersion);
        CHECK(h.record_bytes == sizeof(pitlane::MdRawRecord));
        CHECK(h.header_bytes == sizeof(pitlane::MdRawHeader));
    } else {
        CHECK(false);
    }
    pitlane::MdRawRecord r{};
    while (std::fread(&r, sizeof r, 1, f) == 1) {
        if (r.kind == pitlane::kMdRawInst) {
            ++c.inst;
            if (c.inst == 1) std::snprintf(c.first_inst, sizeof c.first_inst, "%s", r.instrument);
        } else if (r.kind == pitlane::kMdRawEvent) {
            ++c.event;
            c.last_event_seq = r.seq;
            CHECK(std::strcmp(r.instrument, "rb2601") == 0 || std::strcmp(r.instrument, "au2602") == 0);
        } else if (r.kind == pitlane::kMdRawPrint) {
            ++c.print;
            c.last_print_seq = r.seq;
            CHECK(r.print_qty == 3);
            CHECK(r.exch_us == 34200000000ll + r.recv_us);
        } else {
            CHECK(false);
        }
    }
    std::fclose(f);
    return c;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--fixture") == 0) return make_fixture(argv[2]);
    if (argc == 3 && std::strcmp(argv[1], "--export-check") == 0) return export_check(argv[2]);
    if (argc == 4 && std::strcmp(argv[1], "--gw-dump") == 0) return gw_dump(argv[2], argv[3]);
    if (argc == 5 && std::strcmp(argv[1], "--gw-cmd") == 0)
        return gw_cmd(argv[2], argv[3], static_cast<uint8_t>(std::strtoul(argv[4], nullptr, 10)));

    char base[256];
    std::snprintf(base, sizeof base, "/tmp/pitlane_collector_test_%d", static_cast<int>(::getpid()));
    ::mkdir(base, 0755);

    pitlane::MdRawTape tape;
    CHECK(tape.open(base, "ctp", 10));
    CHECK(tape.active());

    pitlane::MdRawRecord e{};
    fill_event(e, 1, "rb2601", "SHFE", "20261204", 1000);
    CHECK(tape.note(e));
    pitlane::MdRawRecord p{};
    fill_print(p, 1, "rb2601", "20261204", 1000);
    CHECK(tape.note(p));

    fill_event(e, 2, "au2602", "SHFE", "20261204", 2000);
    CHECK(tape.note(e));
    fill_event(e, 1, "rb2601", "SHFE", "20261204", 3000);
    CHECK(tape.note(e));

    // 夜盘跨交易日：同一采集器自动切到新的一天。
    fill_event(e, 1, "rb2601", "SHFE", "20261205", 9000);
    CHECK(tape.note(e));
    fill_print(p, 1, "rb2601", "20261205", 9000);
    CHECK(tape.note(p));

    tape.close();
    CHECK(!tape.active());
    CHECK(!tape.note(e));
    CHECK(tape.events() == 4);
    CHECK(tape.prints() == 2);
    CHECK(tape.dropped() == 0);

    const std::string day1 = std::string(base) + "/ctp/20261204";
    const std::string day2 = std::string(base) + "/ctp/20261205";
    const std::string f1 = find_tape(day1);
    const std::string f2 = find_tape(day2);
    CHECK(!f1.empty());
    CHECK(!f2.empty());

    const Counts c1 = read_tape(f1);
    CHECK(c1.inst == 2);   // rb2601, au2602
    CHECK(c1.event == 3);
    CHECK(c1.print == 1);
    CHECK(c1.last_event_seq == 2);
    CHECK(c1.last_print_seq == 1);

    const Counts c2 = read_tape(f2);
    CHECK(c2.inst == 1);   // 新文件重新写一次映射
    CHECK(c2.event == 1);
    CHECK(c2.print == 1);
    CHECK(c2.last_event_seq == 1);
    CHECK(c2.last_print_seq == 1);

    if (!f1.empty()) std::remove(f1.c_str());
    if (!f2.empty()) std::remove(f2.c_str());
    ::rmdir(day1.c_str());
    ::rmdir(day2.c_str());
    char name_dir[300];
    std::snprintf(name_dir, sizeof name_dir, "%s/ctp", base);
    ::rmdir(name_dir);
    ::rmdir(base);

    // Adapter registry and conf selection: names come from the registry, the
    // virtual adapters have no conf, and a live conf must name a built adapter.
#if defined(PITLANE_TRADING_HAVE_CTP) && defined(PITLANE_TRADING_HAVE_XTP)
    CHECK(pitlane::trading::adapter_registered("ctp"));
    CHECK(pitlane::trading::adapter_registered("xtp"));
    CHECK(std::strcmp(pitlane::trading::adapter_names(), "ctp, xtp, paper, tape") == 0);
    CHECK(pitlane::trading::adapter_virtual("paper") && !pitlane::trading::adapter_virtual("ctp") &&
          !pitlane::trading::adapter_virtual("xtp"));
#elif defined(PITLANE_TRADING_HAVE_CTP)
    CHECK(pitlane::trading::adapter_registered("ctp"));
    CHECK(!pitlane::trading::adapter_registered("xtp"));
    CHECK(std::strcmp(pitlane::trading::adapter_names(), "ctp, paper, tape") == 0);
    CHECK(pitlane::trading::adapter_virtual("paper") && !pitlane::trading::adapter_virtual("ctp"));
#elif defined(PITLANE_TRADING_HAVE_XTP)
    CHECK(!pitlane::trading::adapter_registered("ctp"));
    CHECK(pitlane::trading::adapter_registered("xtp"));
    CHECK(std::strcmp(pitlane::trading::adapter_names(), "xtp, paper, tape") == 0);
    CHECK(pitlane::trading::adapter_virtual("paper") && !pitlane::trading::adapter_virtual("xtp"));
#else
    CHECK(!pitlane::trading::adapter_registered("ctp"));
    CHECK(!pitlane::trading::adapter_registered("xtp"));
    CHECK(std::strcmp(pitlane::trading::adapter_names(), "paper, tape") == 0);
    CHECK(pitlane::trading::adapter_virtual("paper"));
#endif
    CHECK(!pitlane::trading::adapter_registered("paper"));
    CHECK(pitlane::trading::adapter_supported("paper") && pitlane::trading::adapter_supported("tape"));
    CHECK(!pitlane::trading::adapter_supported("missing"));
    CHECK(std::strstr(pitlane::trading::adapter_names(), "paper") != nullptr);
    {
        char path[160];
        std::snprintf(path, sizeof path, "/tmp/pitlane_adapter_%d.conf", static_cast<int>(::getpid()));
        std::FILE* f = std::fopen(path, "wb");
        CHECK(f != nullptr);
        if (f) {
            std::fputs("mode = live\nadapter = ctp\nadapter_conf = /tmp/x.conf\n", f);
            std::fclose(f);
            char adapter[32]{};
            char ac[128]{};
            pitlane::trading::adapter_read_conf(path, adapter, sizeof adapter, ac, sizeof ac);
            CHECK(std::strcmp(adapter, "ctp") == 0 && std::strcmp(ac, "/tmp/x.conf") == 0);

            f = std::fopen(path, "wb");
            std::fputs("mode = live\n", f);
            std::fclose(f);
            pitlane::trading::adapter_read_conf(path, adapter, sizeof adapter, ac, sizeof ac);
            CHECK(adapter[0] == 0 && ac[0] == 0);

            f = std::fopen(path, "wb");
            std::fputs("mode = paper\n", f);
            std::fclose(f);
            pitlane::trading::adapter_read_conf(path, adapter, sizeof adapter, ac, sizeof ac);
            CHECK(std::strcmp(adapter, "paper") == 0);
            std::remove(path);
        }
    }
    {
        pitlane::trading::AdapterCfg cfg{};
        std::string err;
        CHECK(!pitlane::trading::adapter_conf_common("missing", "x", cfg, err));
        CHECK(err.find("not built in") != std::string::npos);
        CHECK(pitlane::trading::adapter_conf_common("paper", "x", cfg, err));
        CHECK(!pitlane::trading::adapter_make_md("missing", "x", pitlane::Account{}, err));
        CHECK(std::strstr(err.c_str(), "paper") != nullptr);
    }

    share_check();
    registry_check();

    if (g_fail) {
        std::fprintf(stderr, "collector_check: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("collector_check: ok\n");
    return 0;
}
