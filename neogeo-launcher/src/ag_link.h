// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The way between this launcher and the script it gives to MAME (ag_engines.cpp, link_script): a socket that only this PC
// can reach. MAME comes in, is greeted, and says what the game has (8 bytes: "AG", ag_pads.h's SIX_BUTTONS and TWO_STICKS,
// the players, 1 when it has a wheel, a gun or the like). Then
//   a game on this PC   the launcher sends the four players' controls (ag::pads::cabinet, 8 bytes) when they change
//   a match             MAME sends 8 bytes a frame (1 and a sum of the game's memory now and then), and does not go on
//                       before the controls of that frame are there
// Eight times 0xFF: MAME closes the game.
#include <cstdint>
#include <cstring>
#include <string>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace ag {
#ifdef _WIN32
using Sock = SOCKET;
inline void sock_close(Sock s) { closesocket(s); }
inline void sock_start() { static bool once = false; WSADATA w; if (!once) { once = true; WSAStartup(MAKEWORD(2, 2), &w); } }
#else
using Sock = int;
constexpr Sock INVALID_SOCKET = -1;
inline void sock_close(Sock s) { close(s); }
inline void sock_start() {}
#endif
inline void sock_no_wait(Sock s)
{
#ifdef _WIN32
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
#else
    fcntl(s, F_SETFL, O_NONBLOCK);
#endif
}
// on this PC only, any free port. type: SOCK_STREAM or SOCK_DGRAM; the port, 0: it did not go
inline int sock_here(Sock &s, int type)
{
    sock_start();
    s = socket(AF_INET, type, 0);
    sockaddr_in at = {};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof at;
    if (s == INVALID_SOCKET || bind(s, (sockaddr *)&at, sizeof at) || (type == SOCK_STREAM && listen(s, 1)) || getsockname(s, (sockaddr *)&at, &len)) return 0;
    sock_no_wait(s);
    return ntohs(at.sin_port);
}

struct Link {
    Sock door = INVALID_SOCKET, line = INVALID_SOCKET;
    std::string in;
    bool told = false;         // MAME said what the game has
    int has = 0, players = 0;
    bool special = false;

    int open() { return sock_here(door, SOCK_STREAM); }
    bool here() const { return line != INVALID_SOCKET; }
    // now and then: who comes in, and what was said
    void poll()
    {
        if (!here()) {
            line = ::accept(door, nullptr, nullptr);
            if (!here()) return;
            sock_no_wait(line);
            int yes = 1;
            setsockopt(line, IPPROTO_TCP, TCP_NODELAY, (const char *)&yes, sizeof yes);
            say("H", 1);
        }
        char b[4096];
        for (int n; (n = (int)recv(line, b, sizeof b, 0)) > 0;) in.append(b, (size_t)n);
        if (!told && in.size() >= 8) {
            told = in[0] == 'A' && in[1] == 'G';
            has = in[2]; players = in[3]; special = in[4] != 0;
            in.erase(0, 8);
        }
    }
    bool say(const void *p, int n) { return here() && ::send(line, (const char *)p, n, 0) == n; }
    bool controls(const uint16_t (&v)[4])
    {
        uint8_t b[8];
        for (int i = 0; i < 4; i++) { b[i * 2] = (uint8_t)v[i]; b[i * 2 + 1] = (uint8_t)(v[i] >> 8); }
        return say(b, 8);
    }
    void bye() { uint8_t b[8]; memset(b, 0xFF, sizeof b); say(b, 8); }
    // a frame of a match: false: none came
    bool frame(bool &summed, uint32_t &sum)
    {
        if (!told || in.size() < 8) return false;
        const uint8_t *p = (const uint8_t *)in.data();
        summed = p[0] != 0;
        sum = (uint32_t)p[4] | (uint32_t)p[5] << 8 | (uint32_t)p[6] << 16 | (uint32_t)p[7] << 24;
        in.erase(0, 8);
        return true;
    }
    ~Link() { if (here()) sock_close(line); if (door != INVALID_SOCKET) sock_close(door); }
};
}
