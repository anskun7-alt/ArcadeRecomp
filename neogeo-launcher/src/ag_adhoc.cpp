// SPDX-License-Identifier: GPL-3.0-only
// The PSPs' wireless network (ArcadeRecomp): see ag_adhoc.h
#include "ag_adhoc.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#ifndef _WIN32
#include <cerrno>
#include <poll.h>
#endif

namespace ag::adhoc {
uint64_t clock_ms()
{
    return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
static uint32_t get32(const char *p) { const auto *b = (const uint8_t *)p; return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
static std::string put32(uint32_t v) { return { (char)v, (char)(v >> 8), (char)(v >> 16), (char)(v >> 24) }; }
static std::string words(const std::string &field) { return field.substr(0, field.find('\0')); }
static std::string plain(const std::string &s) { std::string r; for (const char c : s) r += c >= 32 && c < 127 ? c : '?'; return r; }

/* ---- who is in which group ---- */
void Server::come(WireP w, bool post)
{
    if (post) {
        posts.push_back(std::make_unique<Post>());
        posts.back()->w = std::move(w);
        posts.back()->came = clock_ms();
    } else {
        users.push_back(std::make_unique<User>());
        users.back()->w = std::move(w);
        users.back()->number = 0x0A000000u | (++numbers & 0xFFFFFF);
    }
}
int Server::together() const
{
    int most = 0;
    for (const auto &a : users) {
        int n = 0;
        for (const auto &b : users) n += !a->group.empty() && b->group == a->group && b->game == a->game;
        most = std::max(most, n);
    }
    return most;
}
void Server::out_of_group(User &u)
{
    if (u.group.empty()) return;
    const std::string group = u.group;
    u.group.clear();
    int left = 0;
    for (auto &o : users) if (o->group == group && o->game == u.game && !o->leave) { left++; o->w->out += '\3' + put32(u.number); }
    if (!left) bssid.erase(u.game + group);
    printf("wireless: %s left %s, %d there\n", plain(u.name).c_str(), plain(group).c_str(), left);
}
void Server::into_group(User &u, const std::string &name)
{
    const std::string group = "/" + name;   /* (a name may be empty) */
    if (u.group == group) return;
    out_of_group(u);
    std::string &own = bssid[u.game + group];
    if (own.empty()) {
        static std::random_device chance;
        for (int i = 0; i < 6; i++) own += (char)chance();
        own[0] = (char)((own[0] & 0xFC) | 2);
    }
    auto about = [](const User &o) { std::string n = o.name; n.resize(128); return '\2' + n + o.mac + put32(o.number); };
    int there = 1;
    for (auto &o : users) if (o->group == group && o->game == u.game && !o->leave) {
        there++;
        o->w->out += about(u);
        u.w->out += about(*o);
    }
    u.group = group;
    u.w->out += '\6' + own;
    printf("wireless: %s came into %s, %d there\n", plain(u.name).c_str(), plain(group).c_str(), there);
}
void Server::user(User &u)
{
    std::string &in = u.w->in;
    size_t at = 0;
    while (at < in.size() && !u.leave) {
        const int what = (uint8_t)in[at];
        static const size_t sizes[8] = { 1, 144, 9, 1, 1, 0, 0, 65 };
        const size_t n = what < 8 ? sizes[what] : 0;
        if (!n || (!u.in && what > 1) || (u.in && what == 1)) { printf("wireless: a player said something wrong (%d)\n", what); u.leave = true; break; }
        if (in.size() - at < n) break;
        const std::string said = in.substr(at + 1, n - 1);
        at += n;
        if (what == 1) {
            u.mac = said.substr(0, 6);
            u.name = words(said.substr(6, 127));
            u.game = words(said.substr(134, 9));
            u.in = true;
            for (auto &o : users) if (o.get() != &u && o->in && o->mac == u.mac) o->leave = true;   /* (the same PSP again: its old connection is a dead one) */
            printf("wireless: %s is here, %s\n", plain(u.name).c_str(), plain(u.game).c_str());
        } else if (what == 2) into_group(u, words(said));
        else if (what == 3) out_of_group(u);
        else if (what == 4) {
            std::map<std::string, bool> seen;
            for (const auto &o : users) if (!o->group.empty() && o->game == u.game && !o->leave && !seen[o->group]) {
                seen[o->group] = true;
                std::string name = o->group.substr(1);
                name.resize(8);
                u.w->out += '\4' + name + bssid[u.game + o->group];
            }
            u.w->out += '\5';
        } else if (what == 7 && !u.group.empty()) {
            std::string name = u.name;
            name.resize(128);
            for (auto &o : users) if (o->group == u.group && o->game == u.game && o.get() != &u) o->w->out += '\7' + said + name;
        }
    }
    in.erase(0, at);
    if (u.w->gone || u.w->out.size() > kFull) u.leave = true;
}

/* ---- what the games say to each other ---- */
static std::string place(const char *address, const char *port) { return std::string(address, 6) + std::string(port, 2); }
void Server::end(Post &p)
{
    if (p.leave) return;
    p.leave = p.w->close = true;
    for (auto it = known.begin(); it != known.end();) it = it->second == &p ? known.erase(it) : std::next(it);
    if (p.peer) { Post *o = p.peer; p.peer = o->peer = nullptr; end(*o); }   /* (what is on its way to the other one still arrives) */
}
bool Server::post(Post &p)
{
    enum { PDP, LISTEN, CONNECT, ACCEPT, PDP_LOOSE };
    std::string &in = p.w->in;
    if (p.leave) return false;
    if (p.kind < 0) {   /* what it wants to be */
        if (in.size() < 24) { if (p.w->gone || clock_ms() - p.came > 20000) end(p); return false; }
        const uint32_t kind = get32(in.data());
        p.from = place(in.data() + 4, in.data() + 12);
        p.to = place(in.data() + 14, in.data() + 22);
        in.erase(0, 24);
        if (kind > PDP_LOOSE) { end(p); return false; }
        p.kind = kind == PDP_LOOSE ? PDP : (int)kind;
        if (p.kind == ACCEPT) {
            const auto it = known.find("c" + p.to + p.from);
            if (it == known.end() || it->second->state != 1) { end(p); return false; }
            Post &o = *it->second;
            p.peer = &o; o.peer = &p;
            p.state = o.state = 2;
            auto names = [](const std::string &whose) { return whose.substr(0, 6) + std::string(2, '\0') + whose.substr(6, 2); };
            o.w->out += names(p.from);
            p.w->out += names(o.from);
        } else {
            const std::string key = (p.kind == PDP ? "p" : p.kind == LISTEN ? "l" : "c") + p.from + (p.kind == CONNECT ? p.to : "");
            if (const auto it = known.find(key); it != known.end()) end(*it->second);   /* (opened again: the old one is dead) */
            known[key] = &p;
        }
        return true;
    }
    if (p.kind == LISTEN) { in.clear(); if (p.w->gone) end(p); return false; }
    if (p.kind == CONNECT && p.state == 0) {
        const auto it = known.find("l" + p.to);
        if (it != known.end()) {
            it->second->w->out += p.from.substr(0, 6) + std::string(2, '\0') + p.from.substr(6, 2);
            p.state = 1;
        }
    }
    if (p.kind == CONNECT && p.state < 2) {
        if (p.w->gone || clock_ms() - p.came > 20000) end(p);
        return false;
    }
    const size_t head = p.kind == PDP ? 14 : 4;
    if (in.size() >= head) {
        const uint32_t size = get32(in.data() + head - 4);
        if (size > (p.kind == PDP ? 20480u : 102400u)) { end(p); return false; }
        if (in.size() >= head + size) {
            if (p.kind == PDP) {
                const auto it = known.find("p" + place(in.data(), in.data() + 8));
                if (it != known.end() && it->second->w->out.size() < 4 * kFull)   /* (as in the air: one that does not listen misses it) */
                    it->second->w->out += p.from.substr(0, 6) + std::string(2, '\0') + p.from.substr(6, 2) + put32(size) + in.substr(head, size);
            } else {
                if (p.peer->w->out.size() >= kFull) return false;   /* (it has to read first) */
                if (size) p.peer->w->out.append(in, 0, head + size);
            }
            in.erase(0, head + size);
            return true;
        }
    }
    if (p.w->gone) end(p);
    return false;
}
void Server::run()
{
    for (size_t i = 0; i < users.size(); i++) user(*users[i]);
    for (auto &u : users) if (u->leave) { out_of_group(*u); if (u->in) printf("wireless: %s is gone\n", plain(u->name).c_str()); u->w->close = true; }
    users.erase(std::remove_if(users.begin(), users.end(), [](const auto &u) { return u->leave; }), users.end());
    for (size_t i = 0; i < posts.size(); i++) while (post(*posts[i])) {}
    posts.erase(std::remove_if(posts.begin(), posts.end(), [](const auto &p) { return p->leave; }), posts.end());
}

/* ---- the two ports ---- */
bool Door::open(Come c)
{
    sock_start();
    come = std::move(c);
    for (int n = 20; n < 250; n++) {
        const std::string ip = "127.0.0." + std::to_string(n);
        bool good = true;
        for (int i = 0; i < 2 && good; i++) {
            sockaddr_in a = {};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(0x7F000000u + (unsigned)n);
            a.sin_port = htons((uint16_t)(i ? kPost : kGroups));
            door[i] = socket(AF_INET, SOCK_STREAM, 0);
#ifdef _WIN32
            int yes = 1;
            setsockopt(door[i], SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&yes, sizeof yes);
#endif
            good = door[i] != INVALID_SOCKET && !bind(door[i], (sockaddr *)&a, sizeof a) && !listen(door[i], 32);
            if (good) sock_no_wait(door[i]);
        }
        if (good) { at = ip; return true; }
        for (auto &d : door) if (d != INVALID_SOCKET) { sock_close(d); d = INVALID_SOCKET; }
    }
    return false;
}
Door::~Door()
{
    for (auto &l : lines) sock_close(l.s);
    for (auto &d : door) if (d != INVALID_SOCKET) sock_close(d);
}
static bool would_wait()
{
#ifdef _WIN32
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EWOULDBLOCK || errno == EAGAIN;
#endif
}
void Door::run()
{
    static char b[65536];
    for (int i = 0; i < 2; i++) {
        if (door[i] == INVALID_SOCKET) continue;
        for (Sock s; (s = ::accept(door[i], nullptr, nullptr)) != INVALID_SOCKET;) {
            sock_no_wait(s);
            int yes = 1;
            setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&yes, sizeof yes);
            lines.push_back({ s, std::make_shared<Wire>() });
            come(lines.back().w, i == 1);
        }
    }
    for (size_t i = 0; i < lines.size();) {
        Line &l = lines[i];
        Wire &w = *l.w;
        while (!w.gone && (l.ending || w.in.size() < kFull)) {
            const int n = (int)recv(l.s, b, sizeof b, 0);
            if (n > 0) { if (!l.ending) w.in.append(b, (size_t)n); continue; }
            if (n == 0 || !would_wait()) w.gone = true;
            break;
        }
        while (!w.gone && !w.out.empty()) {
            const int n = (int)send(l.s, w.out.data(), (int)std::min<size_t>(w.out.size(), 65536), 0);
            if (n <= 0) { if (!would_wait()) w.gone = true; break; }
            w.out.erase(0, (size_t)n);
        }
        if (w.gone) w.out.clear();
        /* this end is done: all it said still arrives when the socket is closed only after the other end is done too */
        if (w.close && w.out.empty() && !l.ending) { l.ending = std::max<uint64_t>(1, clock_ms()); shutdown(l.s, 1); }
        if (l.ending && (w.gone || clock_ms() - l.ending > 2000)) {
            sock_close(l.s);
            w.gone = true;
            lines.erase(lines.begin() + (std::ptrdiff_t)i);
        } else i++;
    }
}
void Door::wait(int ms)
{
#ifdef _WIN32
    std::vector<WSAPOLLFD> p;
#else
    std::vector<pollfd> p;
#endif
    for (const auto &d : door) if (d != INVALID_SOCKET) p.push_back({ d, POLLIN, 0 });
    for (const auto &l : lines) {
        const short what = (short)((!l.w->gone && (l.ending || l.w->in.size() < kFull) ? POLLIN : 0) | (!l.w->gone && !l.w->out.empty() ? POLLOUT : 0));
        if (what) p.push_back({ l.s, what, 0 });
    }
#ifdef _WIN32
    if (p.empty()) Sleep((DWORD)ms);
    else WSAPoll(p.data(), (ULONG)p.size(), ms);
#else
    ::poll(p.data(), (nfds_t)p.size(), ms);
#endif
}

/* ---- all of it in order ---- a packet: what has come (4), where its data begins (4), how many pieces are missing here
   (1), where each of them begins and ends (4 and 4), the data */
static uint64_t near_to(uint64_t what, uint32_t low) { return what + (uint64_t)(int64_t)(int32_t)(low - (uint32_t)what); }
void Stream::came(const uint8_t *p, size_t n, uint64_t now)
{
    if (n < 9 || n < 9u + 8u * p[8]) return;
    const char *c = (const char *)p;
    const uint64_t has = near_to(base, get32(c)), at = near_to(got, get32(c + 4));
    if (has > base && has <= sent) {
        const double more = (double)(has - base);
        keep.erase(0, (size_t)(has - base));
        base = has;
        moved = now;
        patience = 1;
        window = std::min<double>(kFull, window + (window < calm ? more : more * kPiece / window));
        mended.erase(mended.begin(), mended.lower_bound(base));
    }
    for (int i = 0; i < p[8]; i++) {   /* lost on the way: again, but not before the last try can have arrived */
        const uint64_t to = std::min(near_to(base, get32(c + 13 + 8 * i)), sent);
        for (uint64_t from = near_to(base, get32(c + 9 + 8 * i)); from >= base && from < to; from += kPiece) {
            uint64_t &last = mended[from];
            if (last && now - last < (uint64_t)(ping + 12)) continue;
            last = now;
            lost.push_back({ from, std::min(to, from + kPiece) });
        }
    }
    const size_t head = 9 + 8u * p[8];
    std::string data(c + head, n - head);
    if (data.empty()) return;
    owe = true;
    if (at + data.size() <= got) return;
    if (at > got) {
        if (at - got < 2 * kFull && early_bytes < 2 * kFull && !early.count(at)) { early_bytes += data.size(); early[at] = { std::move(data), now }; }
        return;
    }
    ready.append(data, (size_t)(got - at), std::string::npos);
    got = at + data.size();
    while (!early.empty() && early.begin()->first <= got) {
        const auto it = early.begin();
        const std::string &d = it->second.data;
        if (it->first + d.size() > got) {
            ready.append(d, (size_t)(got - it->first), std::string::npos);
            got = it->first + d.size();
        }
        early_bytes -= d.size();
        early.erase(it);
    }
}
bool Stream::next(std::string &packet, uint64_t now)
{
    const uint64_t end = base + keep.size(), away = sent - base;
    uint64_t from = sent, to = sent;
    auto less = [&]() { if (now - slowed > (uint64_t)ping) { slowed = now; window = calm = std::max(window * 0.7, 48.0 * 1024); } };
    while (!lost.empty() && lost.front().first < base) lost.pop_front();
    if (!lost.empty()) {
        from = lost.front().first;
        to = lost.front().second;
        lost.pop_front();
        less();
        again++;
    } else if (away && now - moved > (uint64_t)(std::clamp(ping * 1.4 + 14, 28.0, 400.0) * patience)) {
        patience = std::min(patience * 1.5, 6.0);
        from = base;
        to = std::min(sent, base + kPiece);
        if (end - base > kPiece) less();
        moved = now;
        again++;
    } else if (end > sent) {
        if (end - base <= kPiece) {      /* little is on its way: every packet has all of it, so one that is lost does no harm */
            if (!away || now - said >= 3) { from = base; to = end; }
        } else if ((double)away < window) to = std::min(end, sent + kPiece);
    }
    /* what is missing here: a piece that only comes a little late is not lost */
    std::string gaps;
    if (!early.empty() && now - told >= 8) {
        uint64_t have = got;
        for (const auto &[at, e] : early) {
            if (at > have && now - e.when >= (uint64_t)std::max(4, ping / 6) && gaps.size() < 8 * 20) gaps += put32((uint32_t)have) + put32((uint32_t)at);
            have = std::max(have, at + e.data.size());
        }
        if (!gaps.empty()) told = now;
    }
    if (from == to && !owe && gaps.empty()) return false;
    if (from != to && !away) moved = now;
    packet = put32((uint32_t)got) + put32((uint32_t)from) + (char)(gaps.size() / 8) + gaps + keep.substr((size_t)(from - base), (size_t)(to - from));
    sent = std::max(sent, to);
    said = now;
    owe = false;
    return true;
}

/* ---- many connections in one ---- a frame: the channel (2), what (1), the length (2), and so many bytes */
enum { OPEN = 1, DATA, CLOSE, PASSED_ON };
void Tunnel::frame(std::string &out, int channel, int what, const char *p, size_t n)
{
    out += { (char)channel, (char)(channel >> 8), (char)what, (char)n, (char)(n >> 8) };
    out.append(p, n);
}
void Tunnel::come(WireP w, bool post)
{
    if (channels.size() >= 1000) { w->close = true; return; }
    do last = (last + 1) & 0xFFFF; while (channels.count(last));
    Channel c;
    c.w = std::move(w);
    c.post = post;
    channels.emplace(last, std::move(c));
}
void Tunnel::end()
{
    for (auto &c : channels) (server ? c.second.w->gone : c.second.w->close) = true;
    channels.clear();
    broken = true;
}
void Tunnel::run(Stream &line)
{
    if (broken) return;
    in += line.take();
    size_t at = 0;
    while (in.size() - at >= 5) {
        const auto *h = (const uint8_t *)in.data() + at;
        const int id = h[0] | h[1] << 8, what = h[2];
        const size_t n = (size_t)(h[3] | h[4] << 8);
        if (in.size() - at < 5 + n) break;
        const char *p = in.data() + at + 5;
        at += 5 + n;
        const auto it = channels.find(id);
        if (what == OPEN && server && n == 1 && it == channels.end() && channels.size() < 1000) {
            Channel c;
            c.w = std::make_shared<Wire>();
            c.said_open = true;
            server->come(c.w, *p != 0);
            channels.emplace(id, std::move(c));
            continue;
        }
        if (it == channels.end()) { broken = true; return; }
        Channel &c = it->second;
        if (what == DATA) {
            c.got += n;
            if (c.got - c.told > 2 * kFull) { broken = true; return; }   /* (more than it was allowed) */
            to(c).append(p, n);
        } else if (what == CLOSE) {
            c.heard_close = true;
            (server ? c.w->gone : c.w->close) = true;
        } else if (what == PASSED_ON && n == 4) {
            c.taken += get32(p);
            if (c.taken > c.sent) { broken = true; return; }
        } else { broken = true; return; }
    }
    in.erase(0, at);
    std::string out;
    for (auto it = channels.begin(); it != channels.end();) {
        Channel &c = it->second;
        if (!c.said_open) { c.said_open = true; const char post = c.post ? 1 : 0; frame(out, it->first, OPEN, &post, 1); }
        std::string &mine = from(c);
        for (size_t n; !mine.empty() && !c.said_close && line.room() > out.size() + 9000 && (n = (size_t)std::min<uint64_t>({ mine.size(), 8192, kFull - (c.sent - c.taken) })) > 0;) {
            frame(out, it->first, DATA, mine.data(), n);
            mine.erase(0, n);
            c.sent += n;
        }
        if (!server && c.w->close && c.w->gone) to(c).clear();
        const uint64_t passed = c.got - to(c).size() - c.told;
        if (passed >= 16384 && !c.said_close) { const std::string n = put32((uint32_t)passed); frame(out, it->first, PASSED_ON, n.data(), 4); c.told += passed; }
        if ((server ? c.w->close : c.w->gone) && mine.empty() && !c.said_close) { c.said_close = true; frame(out, it->first, CLOSE, nullptr, 0); }
        if (c.said_close && !c.heard_close) (server ? c.w->in : c.w->out).clear();
        it = c.said_close && c.heard_close ? channels.erase(it) : std::next(it);
    }
    if (!out.empty()) line.put(out);
}
}
