#pragma once

// Console federation: the browser console remains one UI, while a console
// host can proxy operations and monitoring to other complete trading systems
// over their existing HTTP APIs. Trading systems still run independently on
// their own machines, each with its own shared-memory desk and gateways.
//
// Configuration is a plain file beside ops.conf (usually run/systems.conf):
//
//   system = nodeA 上海主节点 http://10.0.0.11:8080 live user=admin password=***
//   system = nodeB 深圳节点   http://10.0.0.12:8080 test token=...
//
// Only one machine needs a systems file: the machine whose console backend the
// operator opens. The browser talks to that backend; the backend forwards the
// selected system's /api/* calls. Plain HTTP is used so the default deployment
// stays isolated (use SSH tunnel/VPN/TLS reverse proxy across untrusted networks).

#include "pitlane/ops/auth.hpp"

#include <arpa/inet.h>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <fstream>
#include <netdb.h>
#include <poll.h>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#include <vector>

namespace trading_ops {

struct FedSystem {
    std::string id;
    std::string name;
    std::string url;
    std::string env;      // live or test
    std::string user;
    std::string password;
    std::string token;    // configured static token, or cached login token
    bool configured_token{false};
};

inline std::string fed_trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

inline bool load_federation_conf(const char* path, std::vector<FedSystem>& out) {
    out.clear();
    if (!path || !path[0]) return false;
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        const std::size_t hash = line.find('#');
        if (hash != std::string::npos) line.erase(hash);
        line = fed_trim(line);
        if (line.empty()) continue;
        std::istringstream ss(line);
        std::string key;
        ss >> key;
        if (key != "system") continue;
        std::vector<std::string> toks;
        std::string tok;
        while (ss >> tok) toks.push_back(tok);
        std::size_t i = 0;
        if (i < toks.size() && toks[i] == "=") ++i;
        FedSystem s;
        if (i + 2 >= toks.size()) continue;
        s.id = toks[i++];
        s.name = toks[i++];
        s.url = toks[i++];
        if (i < toks.size() && toks[i].find('=') == std::string::npos) s.env = toks[i++];
        if (s.env.empty()) s.env = "live";
        for (; i < toks.size(); ++i) {
            const std::string& kv = toks[i];
            const std::size_t eq = kv.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = kv.substr(0, eq);
            const std::string v = kv.substr(eq + 1);
            if (k == "user") s.user = v;
            else if (k == "password") s.password = v;
            else if (k == "token") {
                s.token = v;
                s.configured_token = true;
            }
        }
        if (s.name.empty()) s.name = s.id;
        if (s.env != "test") s.env = "live";
        out.push_back(s);
    }
    return !out.empty();
}

// Local permission required before the local console may forward a call to a
// remote system. Mirrors the local route permissions so the configured service
// account never grants an operator more than their own role, and inspects the
// body only for the single multi-action control endpoint.
inline uint32_t fed_required_perm(const char* method, const char* rest, const char* body = nullptr,
                                  uint32_t body_len = 0) noexcept {
    const bool post = method && std::strcmp(method, "POST") == 0;
    if (!rest || !rest[0]) return pitlane::kPermMarket;
    const auto pre = [rest](const char* p) noexcept {
        return std::strncmp(rest, p, std::strlen(p)) == 0;
    };
    const auto body_has = [&](const char* needle) noexcept {
        if (!body || body_len == 0) return false;
        const std::size_t n = std::strlen(needle);
        if (n > body_len) return false;
        for (std::size_t i = 0; i + n <= body_len; ++i) {
            if (std::memcmp(body + i, needle, n) == 0) return true;
        }
        return false;
    };
    if (pre("/api/user")) return pitlane::kPermUsers;
    if (pre("/api/data")) return post ? pitlane::kPermClear : pitlane::kPermMarket;
    if (pre("/api/following")) return post ? pitlane::kPermOpsView : pitlane::kPermMarket;
    if (pre("/api/clearing")) return pitlane::kPermClear;
    if (pre("/api/alarms/confirm")) return pitlane::kPermRiskControl;
    if (pre("/api/alarms")) return pitlane::kPermRiskView;
    if (pre("/api/risk")) return post ? pitlane::kPermRiskControl : pitlane::kPermRiskView;
    if (pre("/api/ledger") || pre("/api/host/health")) return pitlane::kPermRiskView;
    if (pre("/api/ops/attention")) return pitlane::kPermOpsView;
    if (pre("/api/monitor/bands") || pre("/api/monitor/history") || pre("/api/monitor/export"))
        return pitlane::kPermRiskView;
    if (pre("/api/monitor/conf")) return post ? pitlane::kPermGateway : pitlane::kPermOpsView;
    if (pre("/api/table/")) return post ? pitlane::kPermGateway : pitlane::kPermOpsView;
    if (post && pre("/api/research/apply")) return pitlane::kPermGateway;
    if (pre("/api/research") || pre("/api/backtest") || pre("/api/replay") || pre("/api/md-export"))
        return post ? pitlane::kPermOpsView : pitlane::kPermMarket;
    if (pre("/api/credit")) return post ? pitlane::kPermRiskControl : pitlane::kPermMarket;
    if (pre("/api/borrow"))
        return post ? pitlane::kPermRiskControl : pitlane::kPermMarket;
    if (pre("/api/file-order")) return post ? pitlane::kPermTrade : pitlane::kPermOpsView;
    if (pre("/api/control")) {
        if (body_has("\"reload\"") || body_has("\"stop\"")) return pitlane::kPermGateway;
        if (body_has("\"action\":\"cancel\"") || body_has("\"action\": \"cancel\""))
            return pitlane::kPermTrade;
        return pitlane::kPermRiskControl;
    }
    if (std::strcmp(rest, "/api/gateways") == 0 || pre("/api/sites") ||
        std::strcmp(rest, "/api/apps") == 0)
        return pitlane::kPermOpsView;
    if (pre("/api/gateway") || pre("/api/site") || pre("/api/app")) return pitlane::kPermGateway;
    if (pre("/api/ops/seats") || pre("/api/canary") || pre("/api/perf/baseline"))
        return post ? pitlane::kPermGateway : pitlane::kPermMarket;
    if (pre("/api/events") || pre("/api/groups") || pre("/api/roles") || pre("/api/monitor") ||
        pre("/api/logs") || pre("/api/audit"))
        return post ? pitlane::kPermGateway : pitlane::kPermOpsView;
    return post ? pitlane::kPermTrade : pitlane::kPermMarket;
}

struct FedHttpResult {
    int status{0};
    std::string body;
    std::string content_type;
    std::string error;
};

struct FedUrl {
    std::string host;
    uint16_t port{80};
    std::string base;
};

inline bool fed_parse_url(const std::string& url, FedUrl& out) {
    std::string u = url;
    if (u.rfind("http://", 0) == 0) u.erase(0, 7);
    else if (u.rfind("https://", 0) == 0) {
        // TLS is intentionally terminated by an SSH tunnel or reverse proxy.
        u.erase(0, 8);
    }
    const std::size_t slash = u.find('/');
    std::string hostport = slash == std::string::npos ? u : u.substr(0, slash);
    out.base = slash == std::string::npos ? "" : u.substr(slash);
    while (!out.base.empty() && out.base.back() == '/') out.base.pop_back();
    if (hostport.empty()) return false;
    const std::size_t colon = hostport.rfind(':');
    if (colon != std::string::npos) {
        out.host = hostport.substr(0, colon);
        out.port = static_cast<uint16_t>(std::strtoul(hostport.c_str() + colon + 1, nullptr, 10));
        if (out.port == 0) out.port = 80;
    } else {
        out.host = hostport;
        out.port = 80;
    }
    return !out.host.empty();
}

// The console HTTP server is single-threaded: a federation call to an offline
// machine must fail promptly instead of freezing the whole console. Keep the
// connect deadline short and bound the complete response read by one absolute
// deadline.
inline constexpr int kFedConnectMs = 1000;
inline constexpr int kFedIoMs = 10000;

inline int64_t fed_mono_ms() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

inline bool fed_poll_io(int fd, short events, int timeout_ms) {
    if (timeout_ms < 0) timeout_ms = 0;
    pollfd p{};
    p.fd = fd;
    p.events = events;
    for (;;) {
        const int rc = ::poll(&p, 1, timeout_ms);
        if (rc < 0 && errno == EINTR) continue;
        if (rc <= 0) return false;
        return (p.revents & (events | POLLERR | POLLHUP)) != 0;
    }
}

inline bool fed_send_all(int fd, const std::string& s) {
    std::size_t off = 0;
    while (off < s.size()) {
        const ssize_t n = ::send(fd, s.data() + off, s.size() - off, MSG_NOSIGNAL);
        if (n > 0) {
            off += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (!fed_poll_io(fd, POLLOUT, kFedIoMs)) return false;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        return false;
    }
    return true;
}

inline std::string fed_header_case(const std::string& headers, const char* name) {
    std::string low = headers;
    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::string key(name);
    for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const std::string pat = "\r\n" + key + ":";
    std::size_t p = low.find(pat);
    if (p == std::string::npos) return "";
    p += pat.size();
    const std::size_t e = low.find("\r\n", p);
    return fed_trim(headers.substr(p, e == std::string::npos ? std::string::npos : e - p));
}

// One HTTP/1.1 request to a remote engine console. Absolute paths are appended
// to the configured base path; query is already encoded by the caller.
inline FedHttpResult fed_http_request(const FedSystem& sys, const std::string& method, const std::string& path,
                                      const std::string& query, const std::string& body,
                                      const std::string& auth_token, const char* content_type) {
    FedHttpResult res;
    FedUrl u;
    if (!fed_parse_url(sys.url, u)) {
        res.error = "bad system url";
        return res;
    }
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* ai = nullptr;
    char portbuf[16];
    std::snprintf(portbuf, sizeof portbuf, "%u", static_cast<unsigned>(u.port));
    const int grc = ::getaddrinfo(u.host.c_str(), portbuf, &hints, &ai);
    if (grc != 0 || !ai) {
        res.error = "resolve failed";
        return res;
    }
    int fd = -1;
    for (addrinfo* p = ai; p; p = p->ai_next) {
        fd = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) continue;
        const int flags = ::fcntl(fd, F_GETFL, 0);
        (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        const int crc = ::connect(fd, p->ai_addr, p->ai_addrlen);
        if (crc == 0) break;
        if (errno == EINPROGRESS && fed_poll_io(fd, POLLOUT, kFedConnectMs)) {
            int err = 0;
            socklen_t elen = sizeof err;
            if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen) == 0 && err == 0) break;
        }
        ::close(fd);
        fd = -1;
    }
    ::freeaddrinfo(ai);
    if (fd < 0) {
        res.error = "connect failed";
        return res;
    }
    std::string target = u.base + (path.empty() ? "/" : path);
    if (target.empty() || target[0] != '/') target.insert(target.begin(), '/');
    if (!query.empty()) target += "?" + query;
    std::ostringstream req;
    req << method << " " << target << " HTTP/1.1\r\n";
    req << "Host: " << u.host << ":" << u.port << "\r\n";
    req << "Connection: close\r\n";
    req << "Accept: application/json,text/plain,*/*\r\n";
    if (!auth_token.empty()) req << "Authorization: Bearer " << auth_token << "\r\n";
    if (!body.empty() || method == "POST") {
        req << "Content-Type: " << (content_type && content_type[0] ? content_type : "application/json") << "\r\n";
        req << "Content-Length: " << body.size() << "\r\n";
    }
    req << "\r\n" << body;
    if (!fed_send_all(fd, req.str())) {
        ::close(fd);
        res.error = "send failed";
        return res;
    }
    std::string raw;
    char buf[8192];
    const int64_t deadline = fed_mono_ms() + kFedIoMs;
    bool timed_out = false;
    for (;;) {
        const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n > 0) {
            raw.append(buf, static_cast<std::size_t>(n));
            if (raw.size() > 4u * 1024u * 1024u) break;
            const std::size_t hdr = raw.find("\r\n\r\n");
            if (hdr != std::string::npos) {
                const std::string headers = raw.substr(0, hdr);
                const std::string cl = fed_header_case(headers, "Content-Length");
                if (!cl.empty()) {
                    const std::size_t need = static_cast<std::size_t>(std::strtoull(cl.c_str(), nullptr, 10));
                    if (raw.size() >= hdr + 4 + need) break;
                }
            }
            continue;
        }
        if (n == 0) break;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            const int64_t left = deadline - fed_mono_ms();
            if (left <= 0 || !fed_poll_io(fd, POLLIN, static_cast<int>(left))) {
                timed_out = true;
                break;
            }
            continue;
        }
        break;
    }
    ::close(fd);
    if (timed_out) {
        const std::size_t hdr = raw.find("\r\n\r\n");
        bool complete = false;
        if (hdr != std::string::npos) {
            const std::string headers = raw.substr(0, hdr);
            const std::string cl = fed_header_case(headers, "Content-Length");
            complete = cl.empty() || raw.size() >= hdr + 4 + static_cast<std::size_t>(std::strtoull(cl.c_str(), nullptr, 10));
        }
        if (!complete) {
            res.error = "timeout";
            return res;
        }
    }
    const std::size_t hdr_end = raw.find("\r\n\r\n");
    if (hdr_end == std::string::npos) {
        res.error = "no http response";
        return res;
    }
    const std::string headers = raw.substr(0, hdr_end);
    std::string body_out = raw.substr(hdr_end + 4);
    const std::size_t sp1 = headers.find(' ');
    if (sp1 == std::string::npos) {
        res.error = "bad status line";
        return res;
    }
    res.status = std::atoi(headers.c_str() + sp1 + 1);
    res.content_type = fed_header_case(headers, "Content-Type");
    const std::string cl = fed_header_case(headers, "Content-Length");
    if (!cl.empty()) {
        const std::size_t need = static_cast<std::size_t>(std::strtoull(cl.c_str(), nullptr, 10));
        if (body_out.size() > need) body_out.resize(need);
    }
    res.body = std::move(body_out);
    if (res.status <= 0) res.error = "bad http status";
    return res;
}

inline std::string fed_json_escape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", c);
                    o += b;
                } else {
                    o.push_back(static_cast<char>(c));
                }
        }
    }
    return o;
}

inline std::string fed_json_string(const std::string& json, const char* key) {
    const std::string pat = std::string("\"") + key + "\"";
    std::size_t p = json.find(pat);
    if (p == std::string::npos) return "";
    p = json.find(':', p + pat.size());
    if (p == std::string::npos) return "";
    ++p;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) ++p;
    if (p >= json.size() || json[p] != '"') return "";
    ++p;
    std::string out;
    while (p < json.size()) {
        const char c = json[p++];
        if (c == '\\' && p < json.size()) {
            out.push_back(json[p++]);
            continue;
        }
        if (c == '"') break;
        out.push_back(c);
    }
    return out;
}

}  // namespace trading_ops
