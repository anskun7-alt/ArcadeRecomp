// SPDX-License-Identifier: GPL-3.0-only
// ArcadeRecomp: connection codes, the check of the internet line, and the small local service (online_code.h).
#include "online_code.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define CLOSESOCK closesocket
static void net_init()
{
    static bool done = false;
    if (!done) { WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); done = true; }
}
static void set_timeout(sock_t s, int ms)
{
    DWORD t = (DWORD)ms;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&t, sizeof t);
}
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
typedef int sock_t;
#define INVALID_SOCKET (-1)
#define CLOSESOCK close
static void net_init() {}
static void set_timeout(sock_t s, int ms)
{
    timeval t{ms / 1000, (ms % 1000) * 1000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
}
#endif

namespace online {
namespace {

uint64_t now_ms()
{
    return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string ip_text(uint32_t host_order_ip, int port)
{
    char b[40];
    snprintf(b, sizeof b, "%u.%u.%u.%u:%d", host_order_ip >> 24, (host_order_ip >> 16) & 255, (host_order_ip >> 8) & 255, host_order_ip & 255, port);
    return b;
}

bool parse_ip(const std::string &text, uint32_t &ip, int &port)
{
    unsigned a, b, c, d, p;
    char end;
    if (sscanf(text.c_str(), "%u.%u.%u.%u:%u%c", &a, &b, &c, &d, &p, &end) != 5) return false;
    if (a > 255 || b > 255 || c > 255 || d > 255 || p == 0 || p > 65535) return false;
    ip = a << 24 | b << 16 | c << 8 | d;
    port = (int)p;
    return true;
}

bool resolve4(const char *host, int port, sockaddr_in &out)
{
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, std::to_string(port).c_str(), &hints, &res) != 0 || !res) return false;
    memcpy(&out, res->ai_addr, sizeof out);
    freeaddrinfo(res);
    return true;
}

// This PC's address on its own network: the one a packet to the internet would leave from (nothing is sent)
std::string local_ip(int port)
{
    sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET) return "";
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(53);
    to.sin_addr.s_addr = htonl(0x01010101);
    std::string out;
    if (connect(s, (sockaddr *)&to, sizeof to) == 0) {
        sockaddr_in me{};
        socklen_t len = sizeof me;
        if (getsockname(s, (sockaddr *)&me, &len) == 0 && me.sin_addr.s_addr != 0) out = ip_text(ntohl(me.sin_addr.s_addr), port);
    }
    CLOSESOCK(s);
    return out;
}

// ---- the code's text: 5 bits a character, letters and digits that are hard to mix up ------------------------
const char kAlphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

uint16_t crc16(const std::vector<uint8_t> &d)
{
    uint16_t c = 0xFFFF;
    for (uint8_t b : d) {
        c ^= (uint16_t)(b << 8);
        for (int i = 0; i < 8; i++) c = (uint16_t)(c & 0x8000 ? (c << 1) ^ 0x1021 : c << 1);
    }
    return c;
}

std::string to_text(const std::vector<uint8_t> &d)
{
    std::string out;
    uint32_t acc = 0;
    int bits = 0;
    for (uint8_t b : d) {
        acc = acc << 8 | b;
        bits += 8;
        while (bits >= 5) { out += kAlphabet[(acc >> (bits - 5)) & 31]; bits -= 5; }
    }
    if (bits) out += kAlphabet[(acc << (5 - bits)) & 31];
    return out;
}

bool from_text(const std::string &t, std::vector<uint8_t> &out)
{
    uint32_t acc = 0;
    int bits = 0;
    for (char ch : t) {
        char c = (char)toupper((unsigned char)ch);
        if (c == 'O') c = '0';
        if (c == 'I' || c == 'L') c = '1';
        if (c == 'U') c = 'V';
        const char *at = strchr(kAlphabet, c);
        if (!at || !c) return false;
        acc = acc << 5 | (uint32_t)(at - kAlphabet);
        bits += 5;
        if (bits >= 8) { out.push_back((uint8_t)(acc >> (bits - 8))); bits -= 8; }
    }
    return true;
}

} // namespace

Probe probe(int port, int wait_ms)
{
    net_init();
    Probe p;
    sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET) { p.why = "could not open a network socket"; return p; }
    bool bound = false;
    for (int tryPort = port; tryPort < port + 10 && !bound; tryPort++) {
        sockaddr_in me{};
        me.sin_family = AF_INET;
        me.sin_port = htons((uint16_t)tryPort);
        me.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(s, (sockaddr *)&me, sizeof me) == 0) { bound = true; p.port = tryPort; }
    }
    if (!bound) { CLOSESOCK(s); p.why = "the UDP port is in use by another program"; return p; }
    p.local = local_ip(p.port);

    const char *hosts[2] = {"stun.cloudflare.com", "stun.l.google.com"};
    const int ports[2] = {3478, 19302};
    sockaddr_in servers[2];
    bool have[2];
    for (int i = 0; i < 2; i++) have[i] = resolve4(hosts[i], ports[i], servers[i]);
    if (!have[0] && !have[1]) { CLOSESOCK(s); p.why = "no internet (the address check servers were not found)"; return p; }

    // (RFC 5389 binding request: what address and port the server sees this socket's packets come from)
    uint8_t req[2][20];
    for (int i = 0; i < 2; i++) {
        memset(req[i], 0, 20);
        req[i][1] = 1;
        req[i][4] = 0x21; req[i][5] = 0x12; req[i][6] = 0xA4; req[i][7] = 0x42;
        for (int k = 8; k < 20; k++) req[i][k] = (uint8_t)(rand() ^ (now_ms() >> (k % 7)));
        req[i][8] = (uint8_t)i;
    }
    std::string seen[2];
    const uint64_t began = now_ms();
    uint64_t sent = 0;
    set_timeout(s, 150);
    while (now_ms() - began < (uint64_t)wait_ms && (seen[0].empty() || seen[1].empty())) {
        if (now_ms() - sent > 500 || !sent) {
            for (int i = 0; i < 2; i++)
                if (have[i] && seen[i].empty()) sendto(s, (const char *)req[i], 20, 0, (sockaddr *)&servers[i], sizeof servers[i]);
            sent = now_ms();
        }
        uint8_t in[512];
        sockaddr_in from{};
        socklen_t fl = sizeof from;
        int n = (int)recvfrom(s, (char *)in, sizeof in, 0, (sockaddr *)&from, &fl);
        if (n < 20 || in[0] != 1 || in[1] != 1 || in[4] != 0x21 || in[5] != 0x12) continue;
        const int which = in[8] == 1 ? 1 : 0;
        for (int at = 20; at + 4 <= n;) {
            const int type = in[at] << 8 | in[at + 1], len = in[at + 2] << 8 | in[at + 3];
            if (at + 4 + len > n) break;
            if ((type == 0x0020 || type == 0x0001) && len >= 8 && in[at + 5] == 1) {
                int prt = in[at + 6] << 8 | in[at + 7];
                uint32_t ip = (uint32_t)in[at + 8] << 24 | in[at + 9] << 16 | in[at + 10] << 8 | in[at + 11];
                if (type == 0x0020) { prt ^= 0x2112; ip ^= 0x2112A442; }
                if (type == 0x0020 || seen[which].empty()) seen[which] = ip_text(ip, prt);
            }
            at += 4 + (len + 3) / 4 * 4;
        }
    }
    CLOSESOCK(s);
    p.seen = !seen[0].empty() ? seen[0] : seen[1];
    p.ok = !p.seen.empty();
    if (!seen[0].empty() && !seen[1].empty()) p.strict = seen[0] == seen[1] ? 0 : 1;
    if (!p.ok) p.why = "no answer from the address check servers (is this PC on the internet?)";
    return p;
}

std::string make_code(const Code &code)
{
    std::vector<uint8_t> d;
    d.push_back((uint8_t)(1 << 4 | (code.strict ? 2 : 0) | (code.cps ? 1 : 0)));   // (version 1)
    std::vector<std::pair<uint32_t, int>> list;
    for (const std::string &a : code.addresses) {
        uint32_t ip;
        int port;
        if (parse_ip(a, ip, port) && list.size() < 3) list.push_back({ip, port});
    }
    d.push_back((uint8_t)list.size());
    for (auto &[ip, port] : list) {
        d.push_back((uint8_t)(ip >> 24)); d.push_back((uint8_t)(ip >> 16)); d.push_back((uint8_t)(ip >> 8)); d.push_back((uint8_t)ip);
        d.push_back((uint8_t)(port >> 8)); d.push_back((uint8_t)port);
    }
    const std::string game = code.game.substr(0, 24);
    d.push_back((uint8_t)game.size());
    for (char c : game) d.push_back((uint8_t)c);
    const uint16_t crc = crc16(d);
    d.push_back((uint8_t)(crc >> 8));
    d.push_back((uint8_t)crc);
    const std::string body = to_text(d);
    std::string out = code.host ? "ARH" : "ARJ";
    for (size_t i = 0; i < body.size(); i++) {
        if (i % 5 == 0) out += '-';
        out += body[i];
    }
    return out;
}

bool read_code(const std::string &text, Code &out, std::string &why)
{
    // (the code among whatever else was copied: from "ARH-" or "ARJ-", its letters, digits and dashes)
    std::string up;
    for (char c : text) up += (char)toupper((unsigned char)c);
    size_t at = std::string::npos;
    bool host = false;
    for (size_t i = 0; i + 4 <= up.size(); i++) {
        if (up.compare(i, 4, "ARH-") == 0 || up.compare(i, 4, "ARJ-") == 0) { at = i; host = up[i + 2] == 'H'; break; }
    }
    if (at == std::string::npos) { why = "NO CODE FOUND. COPY YOUR FRIEND'S WHOLE CODE FIRST"; return false; }
    std::string body;
    for (size_t i = at + 4; i < up.size(); i++) {
        const char c = up[i];
        if (c == '-' || c == ' ') continue;
        if (!isalnum((unsigned char)c)) break;
        body += c;
    }
    std::vector<uint8_t> d;
    if (!from_text(body, d) || d.size() < 5) { why = "THE CODE IS NOT COMPLETE. COPY ALL OF IT"; return false; }
    // (the text may carry a last part-byte of padding: the length comes from what the code says it holds)
    const size_t n = d[1];
    const size_t game_at = 2 + n * 6;
    if (n > 3 || d.size() < game_at + 1) { why = "THE CODE IS NOT COMPLETE. COPY ALL OF IT"; return false; }
    const size_t game_len = d[game_at];
    const size_t total = game_at + 1 + game_len + 2;
    if (game_len > 24 || d.size() < total) { why = "THE CODE IS NOT COMPLETE. COPY ALL OF IT"; return false; }
    d.resize(total);
    const uint16_t crc = (uint16_t)(d[total - 2] << 8 | d[total - 1]);
    d.resize(total - 2);
    if (crc16(d) != crc) { why = "THE CODE HAS A MISTAKE IN IT. COPY IT AGAIN"; return false; }
    if (d[0] >> 4 != 1) { why = "THIS CODE IS FROM ANOTHER VERSION OF THE LAUNCHER"; return false; }
    out = Code();
    out.host = host;
    out.cps = d[0] & 1;
    out.strict = d[0] & 2;
    for (size_t i = 0; i < n; i++) {
        const uint8_t *a = &d[2 + i * 6];
        out.addresses.push_back(ip_text((uint32_t)a[0] << 24 | a[1] << 16 | a[2] << 8 | a[3], a[4] << 8 | a[5]));
    }
    out.game.assign((const char *)&d[game_at + 1], game_len);
    if (out.addresses.empty()) { why = "THE CODE HOLDS NO ADDRESS. ASK FOR A NEW ONE"; return false; }
    return true;
}

std::string peers_text(const Code &code)
{
    std::string out;
    for (const std::string &a : code.addresses) out += (out.empty() ? "" : ",") + a;
    return out;
}

// ---- the local service (CPS game programs) ---------------------------------------------------------------------
namespace {
std::thread g_service;
std::atomic<bool> g_service_stop{false};
sock_t g_listen = INVALID_SOCKET;
std::mutex g_service_mx;
std::vector<std::string> g_service_peers;

std::string answer_for(const std::string &method, const std::string &path, int &status)
{
    std::lock_guard<std::mutex> lk(g_service_mx);
    status = 404;
    if (path == "/v1/host" && method == "POST") { status = 200; return "{\"code\":\"ARCADE\",\"secret\":\"local\"}"; }
    if (path.rfind("/v1/host/", 0) == 0) {
        status = 200;
        std::string line = "0";
        for (const std::string &p : g_service_peers) line += " " + p;
        return "{\"joiners\":[\"" + line + "\"]}";
    }
    if (path.rfind("/v1/join/", 0) == 0) {
        status = 200;
        std::string list;
        for (const std::string &p : g_service_peers) list += (list.empty() ? "\"" : ",\"") + p + "\"";
        return "{\"addresses\":[" + list + "],\"ticket\":0}";
    }
    if (path == "/v1/report") { status = 200; return "{}"; }
    return "{}";
}

void serve()
{
    while (!g_service_stop) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(g_listen, &set);
        timeval t{0, 200000};
        if (select((int)g_listen + 1, &set, nullptr, nullptr, &t) <= 0) continue;
        sock_t c = accept(g_listen, nullptr, nullptr);
        if (c == INVALID_SOCKET) continue;
        set_timeout(c, 1500);
        std::string req;
        char buf[2048];
        size_t head_end = std::string::npos, want = 0;
        while (req.size() < 65536) {
            int n = (int)recv(c, buf, sizeof buf, 0);
            if (n <= 0) break;
            req.append(buf, (size_t)n);
            if (head_end == std::string::npos && (head_end = req.find("\r\n\r\n")) != std::string::npos) {
                std::string low;
                for (size_t i = 0; i < head_end; i++) low += (char)tolower((unsigned char)req[i]);
                const size_t cl = low.find("content-length:");
                want = head_end + 4 + (cl == std::string::npos ? 0 : (size_t)atol(low.c_str() + cl + 15));
            }
            if (head_end != std::string::npos && req.size() >= want) break;
        }
        const size_t sp1 = req.find(' '), sp2 = sp1 == std::string::npos ? sp1 : req.find(' ', sp1 + 1);
        if (sp2 != std::string::npos) {
            std::string path = req.substr(sp1 + 1, sp2 - sp1 - 1);
            const size_t q = path.find('?');
            if (q != std::string::npos) path.resize(q);
            int status = 404;
            const std::string body = answer_for(req.substr(0, sp1), path, status);
            const std::string out = "HTTP/1.1 " + std::to_string(status) + (status == 200 ? " OK" : " Not Found") +
                                    "\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) +
                                    "\r\nConnection: close\r\n\r\n" + body;
            send(c, out.data(), (int)out.size(), 0);
        }
        CLOSESOCK(c);
    }
}
} // namespace

std::string service_start(const std::vector<std::string> &peer_addresses)
{
    net_init();
    service_stop();
    { std::lock_guard<std::mutex> lk(g_service_mx); g_service_peers = peer_addresses; }
    g_listen = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen == INVALID_SOCKET) return "";
    sockaddr_in me{};
    me.sin_family = AF_INET;
    me.sin_port = 0;
    me.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // (this PC only: nothing on the network can reach it)
    socklen_t len = sizeof me;
    if (bind(g_listen, (sockaddr *)&me, sizeof me) != 0 || listen(g_listen, 8) != 0 || getsockname(g_listen, (sockaddr *)&me, &len) != 0) {
        CLOSESOCK(g_listen);
        g_listen = INVALID_SOCKET;
        return "";
    }
    g_service_stop = false;
    g_service = std::thread(serve);
    return "http://127.0.0.1:" + std::to_string(ntohs(me.sin_port));
}

void service_stop()
{
    if (g_service.joinable()) {
        g_service_stop = true;
        g_service.join();
    }
    if (g_listen != INVALID_SOCKET) { CLOSESOCK(g_listen); g_listen = INVALID_SOCKET; }
}

} // namespace online

// ---- tests from the command line ---------------------------------------------------------------------------------
extern "C" int online_cli(int argc, char **argv)
{
    if (argc < 2) return -1;
    const std::string cmd = argv[1];
    if (cmd == "--online-probe") {
        const online::Probe p = online::probe(argc > 2 ? atoi(argv[2]) : 7845);
        // (the internet's address is this PC's own: its last two numbers are not printed)
        std::string shown = p.seen;
        const size_t dot = shown.find('.', shown.find('.') + 1);
        if (dot != std::string::npos) shown = shown.substr(0, dot) + ".x.x" + shown.substr(shown.find(':'));
        printf("probe: ok %d, port %d, seen %s, local %s, strict %d %s\n", p.ok, p.port, shown.c_str(), p.local.c_str(), p.strict, p.why.c_str());
        return p.ok ? 0 : 1;
    }
    if (cmd == "--online-code-test") {
        int bad = 0;
        const char *games[] = {"kof97", "kof97pls", "dino", "a", "abcdefghijklmnopqrstuvwx"};
        for (int n = 1; n <= 3; n++)
            for (const char *game : games)
                for (int flags = 0; flags < 8; flags++) {
                    online::Code c, r;
                    c.host = flags & 1; c.cps = flags & 2; c.strict = flags & 4;
                    c.game = game;
                    const char *list[] = {"203.0.113.5:7845", "192.168.1.20:7845", "10.0.0.7:65535"};
                    for (int i = 0; i < n; i++) c.addresses.push_back(list[i]);
                    const std::string text = online::make_code(c);
                    std::string why, lower;
                    for (char ch : text) lower += (char)tolower((unsigned char)ch);
                    const bool ok = online::read_code("hi, my code is  " + lower + " \n see you", r, why);
                    if (!ok || r.host != c.host || r.cps != c.cps || r.strict != c.strict || r.game != c.game || r.addresses != c.addresses) {
                        bad++;
                        printf("code test: FAILED for %s (%s)\n", text.c_str(), why.c_str());
                    }
                    // (one character changed: must be refused)
                    std::string broken = text;
                    broken[broken.size() / 2] = broken[broken.size() / 2] == '7' ? '8' : '7';
                    if (broken[broken.size() / 2] != text[text.size() / 2] && online::read_code(broken, r, why) &&
                        r.game == c.game && r.addresses == c.addresses) {
                        bad++;
                        printf("code test: a changed code was taken: %s\n", broken.c_str());
                    }
                }
        online::Code c;
        c.host = true; c.game = "kof97"; c.addresses = {"203.0.113.5:7845", "192.168.1.20:7845"};
        printf("code test: example %s (%zu characters)\n", online::make_code(c).c_str(), online::make_code(c).size());
        printf("code test: %s\n", bad ? "FAILED" : "PASSED (120 codes there and back, 120 changed codes refused)");
        return bad ? 1 : 0;
    }
    if (cmd == "--online-service-test") {
        const std::string url = online::service_start({"1.2.3.4:7845", "192.168.1.9:7845"});
        printf("service: %s\n", url.c_str());
        fflush(stdout);
        std::this_thread::sleep_for(std::chrono::seconds(argc > 2 ? atoi(argv[2]) : 20));
        online::service_stop();
        return url.empty() ? 1 : 0;
    }
    return -1;
}
