// Hot configuration helpers: gateway/account/instrument on-disk edits and the
// quoted args form used when a role process is added to apps.conf at runtime.

#include "local_gateways.hpp"
#include "cluster/roles_conf.hpp"

#include "pitlane/ops/app_list.hpp"
#include "pitlane/ops/gateway.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++failures;
}

std::string tmp_dir() {
    char dir[] = "/tmp/pitlane_hot_conf_XXXXXX";
    const char* got = ::mkdtemp(dir);
    return got ? std::string(got) : std::string("/tmp");
}

void write_text(const std::string& path, const char* body) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f) {
        std::fwrite(body, 1, std::strlen(body), f);
        std::fclose(f);
    }
}

std::string read_text(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return "";
    std::string out;
    char buf[512];
    for (;;) {
        const std::size_t n = std::fread(buf, 1, sizeof buf, f);
        if (n == 0) break;
        out.append(buf, n);
    }
    std::fclose(f);
    return out;
}

void check_gateway_conf() {
    const std::string dir = tmp_dir();
    const std::string gw = dir + "/gateways.conf";
    write_text(gw, "# deployment header\ngateway = a-md md paper acct1 1 live\ngateway = a-td td paper acct1 1 live\n");
    pitlane::GwSpec s{};
    std::snprintf(s.id, sizeof s.id, "%s", "b-md");
    s.kind = pitlane::kGwMd;
    std::snprintf(s.adapter, sizeof s.adapter, "%s", "paper");
    std::snprintf(s.acct, sizeof s.acct, "%s", "acct2");
    s.auto_start = true;
    s.env_bit = pitlane::kEnvLive;
    std::snprintf(s.env, sizeof s.env, "%s", "live");
    check(trading_mp::gateway_conf_upsert(gw.c_str(), s, false), "gateway append");
    {
        pitlane::GatewayRegistry g;
        check(g.load(gw.c_str()) && g.count() == 3, "three gateway rows after append");
        check(g.index_of("a-md") == 0 && g.index_of("b-md") == 2, "append keeps order and id");
        check(std::strcmp(g.spec(2).acct, "acct2") == 0, "new row fields");
    }
    pitlane::GwSpec up = s;
    std::snprintf(up.acct, sizeof up.acct, "%s", "acct3");
    up.auto_start = false;
    bool replaced = false;
    check(trading_mp::gateway_conf_upsert(gw.c_str(), up, true, &replaced) && replaced, "gateway update");
    {
        pitlane::GatewayRegistry g;
        check(g.load(gw.c_str()) && g.count() == 3, "update keeps count");
        check(std::strcmp(g.spec(2).acct, "acct3") == 0 && !g.spec(2).auto_start, "update fields applied");
        check(std::strcmp(g.spec(0).id, "a-md") == 0 && std::strcmp(g.spec(1).id, "a-td") == 0, "update keeps order");
    }
    check(read_text(gw).find("# deployment header") != std::string::npos, "comment preserved");
    check(trading_mp::gateway_conf_remove(gw.c_str(), "b-md"), "gateway remove");
    {
        pitlane::GatewayRegistry g;
        check(g.load(gw.c_str()) && g.count() == 2 && g.index_of("b-md") < 0, "removed row gone");
    }
}

void check_account_instrument_conf() {
    const std::string dir = tmp_dir();
    const std::string acc = dir + "/accounts.conf";
    write_text(acc, "account = a1 First astock CNY 1000 live\n");
    pitlane::AccountSpec a{};
    std::snprintf(a.id, sizeof a.id, "%s", "a2");
    std::snprintf(a.name, sizeof a.name, "%s", "Second");
    std::snprintf(a.klass, sizeof a.klass, "%s", "astock");
    std::snprintf(a.ccy, sizeof a.ccy, "%s", "CNY");
    a.cash = 2000;
    a.env = pitlane::kEnvLive;
    check(trading_mp::account_conf_upsert(acc.c_str(), a, false), "account append");
    {
        pitlane::AccountRegistry ar;
        check(ar.load(acc.c_str()) && ar.count() == 2 && ar.resolve("a2") == 2, "account row appended");
    }

    const std::string ins = dir + "/instruments.conf";
    write_text(ins, "instrument = 1 astock CNY 100 1 0 23 lot=100 min_qty=100 gw=a-td\n");
    check(trading_mp::next_instrument_name_on_disk(ins.c_str()) == 2, "next instrument name");
    const std::string line = trading_mp::format_instrument_line(2, "astock", "CNY", 100, 1, 23, 100, "b-td");
    check(trading_mp::instrument_conf_upsert(ins.c_str(), 2, line), "instrument append");
    pitlane::InstrumentRegistry ir;
    check(ir.load(ins.c_str()) && ir.count() == 2 && ir.by_name(2) != nullptr, "instrument reloaded");

    const std::string sys = dir + "/live.conf";
    write_text(sys, "mode = live\ninstruments = SYN1\nwork_dir = ./w\n");
    std::vector<std::string> codes;
    check(trading_mp::conf_instrument_list(sys.c_str(), codes) && codes.size() == 1 && codes[0] == "SYN1",
          "read instruments list");
    codes.push_back("SYN2");
    check(trading_mp::conf_instrument_list_set(sys.c_str(), codes), "write instruments list");
    std::vector<std::string> back;
    check(trading_mp::conf_instrument_list(sys.c_str(), back) && back.size() == 2 && back[1] == "SYN2",
          "round-trip instruments list");
    check(read_text(sys).find("mode = live") != std::string::npos, "other conf lines kept");

    trading_mp::FileStamp s1{}, s2{};
    (void)trading_mp::file_stamp(sys.c_str(), s1);
    check(trading_mp::same_stamp(s1, s1), "same stamp");
    check(trading_mp::file_stamp(sys.c_str(), s2) && trading_mp::same_stamp(s1, s2), "stable stamp");
    write_text(sys, "mode = live\ninstruments = SYN1,SYN2,SYN3\n");
    check(trading_mp::file_stamp(sys.c_str(), s2) && !trading_mp::same_stamp(s1, s2), "stamp changes");
}

void check_app_quoted_args() {
    const std::string dir = tmp_dir();
    const std::string path = dir + "/apps.conf";
    pitlane::AppSpec a{};
    std::snprintf(a.name, sizeof a.name, "%s", "strat1");
    std::snprintf(a.role, sizeof a.role, "%s", "strat");
    std::snprintf(a.args, sizeof a.args, "%s", "--role strat --seat 1 --name 2 --acct 2 --qty 1 run/live.conf");
    std::snprintf(a.params, sizeof a.params, "%s", "A=1;B=two words");
    a.order = 9;
    check(pitlane::save_apps(path.c_str(), &a, 1) > 0, "save quoted app");
    const std::string txt = read_text(path);
    check(txt.find("args=\"--role strat") != std::string::npos, "args written quoted");
    pitlane::AppSpec back[4]{};
    const int n = pitlane::load_apps(path.c_str(), back, 4);
    check(n == 1, "reload app row");
    check(std::strcmp(back[0].args, a.args) == 0, "quoted args round-trip");
    check(std::strcmp(back[0].params, "A=1;B=two words") == 0, "quoted params round-trip");
    // Text helpers used by cluster host-config RPC round-trip the same rows.
    char out[8192]{};
    const int len = pitlane::save_apps_text(back, 1, out, sizeof out);
    check(len > 0, "apps text save");
    pitlane::AppSpec text_back[4]{};
    const int tn = pitlane::load_apps_text(out, len, text_back, 4);
    check(tn == 1 && std::strcmp(text_back[0].name, "strat1") == 0 &&
              std::strcmp(text_back[0].args, a.args) == 0 &&
              std::strcmp(text_back[0].params, "A=1;B=two words") == 0,
          "apps text round-trip");
    check(pitlane::remove_app(text_back, tn, "strat1") == 0, "apps text remove row");
}

void check_roles_manifest() {
    std::string text = "# host roles\nrole = engine args=\"--web 8080 --serve\" auto=1\n";
    trading_cluster::RoleSpec td{};
    std::snprintf(td.role, sizeof td.role, "%s", "td");
    std::snprintf(td.gw, sizeof td.gw, "%s", "ctp-td");
    td.auto_start = false;
    bool replaced = false;
    check(trading_cluster::roles_conf_upsert_text(text, td, true, &replaced) && !replaced, "role append");
    trading_cluster::RoleSpec strat{};
    std::snprintf(strat.role, sizeof strat.role, "%s", "strat");
    strat.seat = 1;
    std::snprintf(strat.args, sizeof strat.args, "%s", "--acct 2 --qty 50");
    check(trading_cluster::roles_conf_upsert_text(text, strat, true), "role strat append");
    std::vector<trading_cluster::RoleSpec> rows;
    check(trading_cluster::roles_conf_parse(text, rows), "role parse");
    check(rows.size() == 3, "three role rows");
    check(std::strcmp(rows[0].role, "engine") == 0 && std::strcmp(rows[0].args, "--web 8080 --serve") == 0,
          "quoted role args round-trip");
    check(std::strcmp(rows[1].gw, "ctp-td") == 0 && !rows[1].auto_start, "gateway role fields");
    check(rows[2].seat == 1 && std::strcmp(rows[2].args, "--acct 2 --qty 50") == 0, "strat role fields");
    char name[32]{};
    trading_cluster::role_runtime_name(rows[2], 1, name, sizeof name);
    check(std::strcmp(name, "strat1@1") == 0, "node suffix for non-gateway role");
    trading_cluster::role_runtime_name(rows[1], 1, name, sizeof name);
    check(std::strcmp(name, "ctp-td") == 0, "gateway role keeps gateway id");
    // Update one row in place and remove another.
    td.auto_start = true;
    check(trading_cluster::roles_conf_upsert_text(text, td, true, &replaced) && replaced, "role update");
    bool removed = false;
    check(trading_cluster::roles_conf_remove_text(text, "strat1", &removed) && removed, "role remove");
    rows.clear();
    trading_cluster::roles_conf_parse(text, rows);
    check(rows.size() == 2, "two roles after remove");
    td.auto_start = false;
    check(rows.size() == 2 && rows[1].auto_start, "role update applied");
}

}  // namespace

int main() {
    check_gateway_conf();
    check_account_instrument_conf();
    check_app_quoted_args();
    check_roles_manifest();
    if (failures != 0) {
        std::fprintf(stderr, "%d hot-conf check(s) failed\n", failures);
        return 1;
    }
    std::printf("hot conf: ok\n");
    return 0;
}
