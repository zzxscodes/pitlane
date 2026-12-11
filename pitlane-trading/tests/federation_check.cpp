// Console federation client/config checks: systems.conf parsing, HTTP request
// framing, remote login token caching semantics and authenticated forwarding to
// a mock remote console. The real multi-process usage is exercised separately.

#include "../ops/federation.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "fail: %s\n", what);
    ++failures;
}

struct MockServer {
    int fd{-1};
    uint16_t port{0};
    std::atomic<bool> stop{false};
    std::thread th;
    int requests{0};
    std::string last_path;
    std::string last_body;
    std::string last_auth;

    bool start() {
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return false;
        int one = 1;
        (void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) return false;
        socklen_t alen = sizeof a;
        if (::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &alen) != 0) return false;
        port = ntohs(a.sin_port);
        if (::listen(fd, 8) != 0) return false;
        ::fcntl(fd, F_SETFL, O_NONBLOCK);
        th = std::thread([this]() { loop(); });
        return true;
    }

    void loop() {
        while (!stop.load()) {
            sockaddr_in c{};
            socklen_t clen = sizeof c;
            int s = ::accept(fd, reinterpret_cast<sockaddr*>(&c), &clen);
            if (s < 0) {
                timespec ts{0, 1000000};
                nanosleep(&ts, nullptr);
                continue;
            }
            handle(s);
            ::close(s);
        }
    }

    static void send_resp(int s, int status, const std::string& body) {
        char head[256];
        const char* reason = status == 200 ? "OK" : (status == 401 ? "Unauthorized" : "Error");
        const int n = std::snprintf(head, sizeof head,
                                    "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\n"
                                    "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                                    status, reason, body.size());
        std::string msg(head, static_cast<std::size_t>(n));
        msg += body;
        (void)::send(s, msg.data(), msg.size(), MSG_NOSIGNAL);
    }

    void handle(int s) {
        std::string raw;
        char buf[4096];
        timeval tv{2, 0};
        (void)::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        for (;;) {
            const ssize_t n = ::recv(s, buf, sizeof buf, 0);
            if (n <= 0) break;
            raw.append(buf, static_cast<std::size_t>(n));
            const std::size_t hdr = raw.find("\r\n\r\n");
            if (hdr == std::string::npos) continue;
            std::string headers = raw.substr(0, hdr);
            std::size_t clen = 0;
            std::size_t p = headers.find("Content-Length:");
            if (p == std::string::npos) p = headers.find("content-length:");
            if (p != std::string::npos) clen = static_cast<std::size_t>(std::strtoull(headers.c_str() + p + 15, nullptr, 10));
            if (raw.size() >= hdr + 4 + clen) break;
        }
        if (raw.empty()) return;
        const std::size_t eol = raw.find("\r\n");
        const std::string first = raw.substr(0, eol);
        const std::size_t sp1 = first.find(' ');
        last_path = sp1 == std::string::npos ? "" : first.substr(sp1 + 1, first.find(' ', sp1 + 1) - sp1 - 1);
        const std::size_t hdr_end = raw.find("\r\n\r\n");
        const std::size_t hdr_end_pos = hdr_end == std::string::npos ? raw.size() : hdr_end;
        const std::string headers = raw.substr(0, hdr_end_pos);
        last_auth = "";
        std::size_t ap = headers.find("Authorization: Bearer ");
        if (ap != std::string::npos) {
            ap += 22;
            last_auth = headers.substr(ap, headers.find("\r\n", ap) - ap);
        }
        last_body = hdr_end == std::string::npos ? "" : raw.substr(hdr_end + 4);
        ++requests;
        if (last_path == "/api/login") {
            if (last_body.find("\"user\":\"admin\"") != std::string::npos &&
                last_body.find("\"password\":\"secret\"") != std::string::npos)
                send_resp(s, 200, "{\"code\":0,\"token\":\"tok-local-1\",\"mode\":\"live\"}");
            else
                send_resp(s, 401, "{\"code\":2,\"msg\":\"bad credentials\"}");
            return;
        }
        if (last_auth != "tok-local-1") {
            send_resp(s, 401, "{\"code\":3,\"msg\":\"unauthorized\"}");
            return;
        }
        if (last_path == "/api/status")
            send_resp(s, 200, "{\"state\":1,\"md_up\":1,\"td_up\":1,\"halted\":0}");
        else if (last_path == "/api/order")
            send_resp(s, 200, "{\"code\":0,\"msg\":\"remote order ok\"}");
        else
            send_resp(s, 200, "{\"code\":0,\"msg\":\"ok\"}");
    }

    void close() {
        stop.store(true);
        if (th.joinable()) th.join();
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
};

}  // namespace

int main() {
    char dir[] = "/tmp/pitlane_fed_XXXXXX";
    if (!::mkdtemp(dir)) return 1;
    const std::string root = dir;
    const std::string conf = root + "/systems.conf";
    {
        std::FILE* f = std::fopen(conf.c_str(), "w");
        if (!f) return 1;
        std::fputs("# comment\n"
                   "system = sh-main 上海主节点 http://127.0.0.1:18081 live user=admin password=secret\n"
                   "system = sz-test 深圳测试节点 http://127.0.0.1:18082 test token=static-token\n",
                   f);
        std::fclose(f);
    }
    std::vector<trading_ops::FedSystem> systems;
    check(trading_ops::load_federation_conf(conf.c_str(), systems) && systems.size() == 2,
          "systems.conf parses two systems");
    check(systems[0].id == "sh-main" && systems[0].env == "live" && systems[0].user == "admin" &&
              systems[0].password == "secret" && !systems[0].configured_token,
          "first system fields parsed");
    check(systems[1].id == "sz-test" && systems[1].env == "test" && systems[1].configured_token &&
              systems[1].token == "static-token",
          "second system static token parsed");

    check(trading_ops::fed_json_escape("a\"b\\c\n") == "a\\\"b\\\\c\\n", "json escape");
    check(trading_ops::fed_json_string("{\"token\":\"tok-local-1\",\"x\":1}", "token") == "tok-local-1",
          "json token extraction");

    // Forwarded calls carry the local route's own permission requirement, so
    // the remote service account cannot widen what the local role may do.
    check(trading_ops::fed_required_perm("GET", "/api/status") == pitlane::kPermMarket, "perm status is market");
    check(trading_ops::fed_required_perm("POST", "/api/order") == pitlane::kPermTrade, "perm order is trade");
    check(trading_ops::fed_required_perm("GET", "/api/gateways") == pitlane::kPermOpsView,
          "perm gateways is ops view");
    check(trading_ops::fed_required_perm("POST", "/api/gateway") == pitlane::kPermGateway,
          "perm gateway control is gateway");
    check(trading_ops::fed_required_perm("GET", "/api/alarms") == pitlane::kPermRiskView,
          "perm alarms is risk view");
    check(trading_ops::fed_required_perm("POST", "/api/alarms/confirm") == pitlane::kPermRiskControl,
          "perm alarms confirm is risk control");
    check(trading_ops::fed_required_perm("POST", "/api/user") == pitlane::kPermUsers, "perm user is users");
    check(trading_ops::fed_required_perm("GET", "/api/clearing") == pitlane::kPermClear, "perm clearing is clear");
    check(trading_ops::fed_required_perm("POST", "/api/risk/limits") == pitlane::kPermRiskControl,
          "perm risk limits is risk control");
    check(trading_ops::fed_required_perm("GET", "/api/risk/breaker") == pitlane::kPermRiskView &&
              trading_ops::fed_required_perm("POST", "/api/risk/breaker") == pitlane::kPermRiskControl,
          "perm risk breaker read/write");
    check(trading_ops::fed_required_perm("GET", "/api/monitor/conf") == pitlane::kPermOpsView &&
              trading_ops::fed_required_perm("POST", "/api/monitor/conf") == pitlane::kPermGateway,
          "perm monitor conf read/write");
    check(trading_ops::fed_required_perm("GET", "/api/apps") == pitlane::kPermOpsView &&
              trading_ops::fed_required_perm("POST", "/api/app") == pitlane::kPermGateway,
          "perm apps list vs app control");
    check(trading_ops::fed_required_perm("POST", "/api/research") == pitlane::kPermOpsView &&
              trading_ops::fed_required_perm("POST", "/api/research/apply") == pitlane::kPermGateway,
          "perm research run vs apply");
    const std::string cancel_body = "{\"action\":\"cancel_all\"}";
    const std::string reload_body = "{\"action\":\"reload\"}";
    check(trading_ops::fed_required_perm("POST", "/api/control", cancel_body.data(),
                                         static_cast<uint32_t>(cancel_body.size())) == pitlane::kPermRiskControl,
          "perm control cancel is risk control");
    const std::string one_body = "{\"action\":\"cancel\",\"tag\":7}";
    check(trading_ops::fed_required_perm("POST", "/api/control", one_body.data(),
                                         static_cast<uint32_t>(one_body.size())) == pitlane::kPermTrade,
          "perm control cancel one is trade");
    check(trading_ops::fed_required_perm("GET", "/api/borrow") == pitlane::kPermMarket &&
              trading_ops::fed_required_perm("POST", "/api/borrow") == pitlane::kPermRiskControl,
          "perm borrow");
    check(trading_ops::fed_required_perm("POST", "/api/control", reload_body.data(),
                                         static_cast<uint32_t>(reload_body.size())) == pitlane::kPermGateway,
          "perm control reload is gateway");

    MockServer srv;
    check(srv.start(), "mock server start");
    if (srv.fd >= 0) {
        trading_ops::FedSystem s = systems[0];
        s.url = "http://127.0.0.1:" + std::to_string(srv.port);
        const std::string login_body =
            "{\"user\":\"admin\",\"password\":\"secret\",\"mode\":\"live\"}";
        auto lr = trading_ops::fed_http_request(s, "POST", "/api/login", "", login_body, "", "application/json");
        check(lr.status == 200 && lr.error.empty(), "remote login request succeeds");
        const std::string tok = trading_ops::fed_json_string(lr.body, "token");
        check(tok == "tok-local-1", "remote login token parsed");
        s.token = tok;
        auto sr = trading_ops::fed_http_request(s, "GET", "/api/status", "", "", s.token, "application/json");
        check(sr.status == 200 && sr.body.find("\"md_up\":1") != std::string::npos,
              "authorized status proxy request succeeds");
        auto orr = trading_ops::fed_http_request(s, "POST", "/api/order", "", "{\"name\":1}", s.token,
                                                 "application/json");
        check(orr.status == 200 && orr.body.find("remote order ok") != std::string::npos,
              "authorized POST proxy request succeeds");
        auto bad = trading_ops::fed_http_request(s, "GET", "/api/status", "", "", "wrong", "application/json");
        check(bad.status == 401, "wrong token gets 401 for re-login path");
    }
    srv.close();

    // An unreachable remote must fail promptly; the console HTTP server is
    // single-threaded, so a long connect timeout would stall every local call.
    {
        trading_ops::FedSystem dead = systems[0];
        dead.url = "http://127.0.0.1:1";
        const int64_t t0 = trading_ops::fed_mono_ms();
        auto r = trading_ops::fed_http_request(dead, "GET", "/api/status", "", "", "", "application/json");
        const int64_t spent = trading_ops::fed_mono_ms() - t0;
        check(!r.error.empty() && r.status == 0, "unreachable remote reports an error");
        check(spent < 1500, "unreachable remote fails promptly");
    }

    std::remove(conf.c_str());
    ::rmdir(dir);
    if (failures) {
        std::fprintf(stderr, "%d federation check(s) failed\n", failures);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
