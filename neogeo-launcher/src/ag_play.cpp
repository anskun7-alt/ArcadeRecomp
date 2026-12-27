// SPDX-License-Identifier: GPL-3.0-only
// Plays a game with another program (ArcadeRecomp): arcade-launcher.exe --ag-play mame|dolphin|psp set game [--fullscreen] [--continue]
// or [--online name]: Dolphin's own window, for its own online play
// It starts the program and stays behind it, without a window: the four players' controllers and keyboards are read here,
// as they are for every other game (ag_pads.h), and given to the program while its window is the one in front.
//   MAME      its script asks for them at a socket (ag_link.h)
//   Dolphin   reads them from a "DSU" controller server, as it reads a phone's or another PC's. This one is on this PC only
//   PPSSPP    has its own part (ag_psp.cpp): there can be several PSPs, each with its own window
// Start and Select together, held for two seconds, close the game.
#include "ag_play.h"
#include "ag_engines.h"
#include "ag_link.h"
#include "ag_pads.h"
#include "ag_psp.h"
#include "miniz.h"
#include "platform.h"
#include <SDL.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
// ---- the DSU protocol (Cemuhook's, version 1001), as Dolphin's DualShockUDPProto.h has it
struct Dsu {
    ag::Sock s = INVALID_SOCKET;
    struct Asker { sockaddr_in at; Uint32 heard[4]; };
    std::vector<Asker> askers;
    uint32_t id = 0, count[4] = {};
    bool there[4] = {};
    ag::pads::Pad last[4];
    Uint32 sent[4] = {};

    int open() { id = (uint32_t)SDL_GetPerformanceCounter(); return ag::sock_here(s, SOCK_DGRAM); }
    static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (i * 8)); }
    static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
    void answer(uint8_t *b, int n, uint32_t type, const sockaddr_in &to)
    {
        memcpy(b, "DSUS", 4);
        b[4] = 0xE9; b[5] = 0x03;   // 1001
        b[6] = (uint8_t)(n - 16); b[7] = 0;
        put32(b + 8, 0); put32(b + 12, id); put32(b + 16, type);
        put32(b + 8, (uint32_t)mz_crc32(MZ_CRC32_INIT, b, (size_t)n));
        sendto(s, (const char *)b, n, 0, (const sockaddr *)&to, sizeof to);
    }
    void about(uint8_t *b, int p) const   // 12 bytes on a controller: its number, whether it is there, what it is, its name
    {
        const uint8_t mac[6] = { 0x02, 0x41, 0x47, 0x00, 0x00, (uint8_t)(p + 1) };
        b[0] = (uint8_t)p; b[1] = there[p] ? 2 : 0; b[2] = there[p] ? 2 : 0; b[3] = there[p] ? 1 : 0;
        memcpy(b + 4, mac, 6);
        b[10] = there[p] ? 0x05 : 0;
    }
    void poll()
    {
        uint8_t in[256];
        sockaddr_in from;
        socklen_t len = sizeof from;
        for (int n; (n = (int)recvfrom(s, (char *)in, sizeof in, 0, (sockaddr *)&from, &len)) != 0; len = sizeof from) {
            if (n < 0) {
#ifdef _WIN32
                if (WSAGetLastError() == WSAECONNRESET) continue;   // (an asker that is gone; the next message may be there)
#endif
                break;
            }
            if (n < 20 || memcmp(in, "DSUC", 4)) continue;
            const uint32_t type = get32(in + 16);
            uint8_t b[100] = {};
            if (type == 0x100000) { b[20] = 0xE9; b[21] = 0x03; answer(b, 24, type, from); }
            else if (type == 0x100001 && n >= 24) {
                const int many = (int)std::min<uint32_t>(get32(in + 20), 4);
                for (int i = 0; i < many && 24 + i < n; i++) if (in[24 + i] < 4) { memset(b, 0, sizeof b); about(b + 20, in[24 + i]); answer(b, 32, type, from); }
            } else if (type == 0x100002 && n >= 28) {
                Asker *a = nullptr;
                for (auto &x : askers) if (x.at.sin_port == from.sin_port && x.at.sin_addr.s_addr == from.sin_addr.s_addr) a = &x;
                if (!a) { askers.push_back({ from, {} }); a = &askers.back(); }
                for (int p = 0; p < 4; p++) if (!in[20] || in[21] == p) a->heard[p] = std::max<Uint32>(1, SDL_GetTicks());
            }
        }
    }
    void pad(int p, const ag::pads::Pad &d)
    {
        using namespace ag::pads;
        const Uint32 now = SDL_GetTicks();
        const bool same = d.held == last[p].held && !memcmp(d.stick, last[p].stick, sizeof d.stick) && !memcmp(d.trigger, last[p].trigger, sizeof d.trigger);
        if (!there[p] || (same && now - sent[p] < 100)) return;
        last[p] = d; sent[p] = now;
        uint8_t b[100] = {};
        about(b + 20, p);
        b[31] = 1;
        put32(b + 32, ++count[p]);
        auto bits = [&d](std::initializer_list<int> buttons) { int v = 0, i = 0; for (int x : buttons) { if (d.on(x)) v |= 1 << i; i++; } return (uint8_t)v; };
        b[36] = bits({ SELECT, L3, R3, START, UP, RIGHT, DOWN, LEFT });
        b[37] = bits({ L2, R2, L1, R1, NORTH, EAST, SOUTH, WEST });
        b[38] = d.on(GUIDE);
        auto axis = [](int v) { return (uint8_t)std::clamp((v + 32768) >> 8, 0, 255); };
        b[40] = axis(d.stick[0][0]); b[41] = axis(-d.stick[0][1]); b[42] = axis(d.stick[1][0]); b[43] = axis(-d.stick[1][1]);
        static const int full[10] = { LEFT, DOWN, RIGHT, UP, WEST, SOUTH, EAST, NORTH, R1, L1 };
        for (int i = 0; i < 10; i++) b[44 + i] = d.on(full[i]) ? 255 : 0;
        b[54] = d.trigger[1]; b[55] = d.trigger[0];
        put32(b + 68, now * 1000);   // (when: the motion's time; there is none. 1 g downwards, as a pad on a table)
        const float g = -1.0f;
        memcpy(b + 80, &g, 4);
        for (const auto &a : askers) if (a.heard[p] && now - a.heard[p] < 5000) answer(b, 100, 0x100002, a.at);
    }
};

// Dolphin's: a GameCube pad on the keys. Player 1: arrows, A S D Z (A B X Y), C (Z), Q W (L R), 1 or Enter (Start), I J K L
// (C stick), T F G H (cross). Player 2 on the same keyboard, after pressing 2: I J K L, F G H V, N, R T, 2
const ag::pads::Keymap kDolphin[2] = {
    { { SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_5, SDL_SCANCODE_1, SDL_SCANCODE_T, SDL_SCANCODE_G, SDL_SCANCODE_F, SDL_SCANCODE_H, SDL_SCANCODE_D, SDL_SCANCODE_Z,
        SDL_SCANCODE_X, SDL_SCANCODE_C, SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN },
      { { SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT }, { SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L } } },
    { { SDL_SCANCODE_F, SDL_SCANCODE_G, SDL_SCANCODE_6, SDL_SCANCODE_2, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_H, SDL_SCANCODE_V,
        SDL_SCANCODE_B, SDL_SCANCODE_N, SDL_SCANCODE_R, SDL_SCANCODE_T, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN },
      { { SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L }, { SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN } } } };
}

int ag_play_main(int argc, char **argv)
{
    if (argc < 5) { printf("--ag-play engine set game\n"); return 2; }
    const std::string engine = argv[2], set = argv[3], game = argv[4];
    bool full = false, go_on = false;
    ag::engines::Linked how;
    for (int i = 5; i < argc; i++) {
        full |= !strcmp(argv[i], "--fullscreen"); go_on |= !strcmp(argv[i], "--continue");
        if (!strcmp(argv[i], "--online") && i + 1 < argc) { how.online = true; how.nickname = argv[++i]; }
    }
    const bool dolphin = engine == "dolphin";
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");   /* (the window in front is the program's) */
    plat_steady(nullptr);
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER)) { printf("%s\n", SDL_GetError()); return 2; }
    SDL_EventState(SDL_DROPFILE, SDL_DISABLE);
    SDL_Window *behind = SDL_CreateWindow("Arcade Games", 0, 0, 64, 64, SDL_WINDOW_HIDDEN);
    ag::pads::start(behind);
    { SDL_Event e; while (SDL_PollEvent(&e)) ag::pads::event(e); }
    ag::pads::update();
    if (engine == "psp") {
        ag::psp::Way w;
        w.set = set; w.file = game; w.full = full; w.go_on = go_on;
        w.players = ag::psp::players(set);
        if (const char *name = getenv("AG_PLAYER_NAME")) w.name = name;
        const int code = ag::psp::play(w);
        SDL_Quit();
        fflush(stdout);
        return code;
    }

    ag::Link link;
    Dsu dsu;
    bool joined[4] = { true, false, false, false };
    how.port = dolphin ? dsu.open() : link.open();
    if (dolphin) {
        ag::engines::Match m;
        how.wii = ag::engines::nintendo_disc(game, m) && m.maker == "Wii";
        how.mouse = !ag::pads::pad(0).there;
        for (int p = 0; p < 4; p++) {
            how.plays[p] = joined[p] = !p || ag::pads::plays(p);
            how.rumble[p] = -1;
        }
        for (auto *c : ag::pads::open()) {   /* an Xbox controller: Windows' number of it is Dolphin's too */
            const int n = c ? SDL_GameControllerGetPlayerIndex(c) : -1;
            const char *path = c ? SDL_GameControllerPath(c) : nullptr;
            if (n < 0 || n > 3 || !path || strncmp(path, "XInput#", 7)) continue;
            for (int p = 0; p < 4; p++) if (ag::pads::pad(p).there && ag::pads::holds(p, c)) how.rumble[p] = atoi(path + 7);
        }
    }
    if (!how.port) printf("The controllers cannot be passed on: the game reads its own.\n");
    plat_setenv("AG_LINK_PORT", std::to_string(how.port).c_str());
    plat_setenv("AG_LINK_MATCH", "0");

    int code = -1;
    for (int attempt = 0; attempt < 2; attempt++) {
        const std::vector<std::string> words = ag::engines::program(engine, set, game, full, go_on, how);
        if (words.empty()) { printf("%s is not there.\n", ag::engines::name(engine).c_str()); break; }
        std::vector<const char *> av;
        for (auto &w : words) av.push_back(w.c_str());
        av.push_back(nullptr);
        plat_proc *p = plat_spawn(av.data(), ag::engines::log(engine).c_str(), PLAT_GAME_WINDOW | PLAT_NO_WINDOW);
        if (!p) { printf("%s\n", plat_spawn_error()); break; }
        plat_steady(p);
        const bool test = getenv("AG_PLAY_TEST_FRONT") != nullptr;   /* test: as if the game were in front; and closed after so many ms */
        const Uint32 test_close = getenv("AG_PLAY_TEST_CLOSE") ? (Uint32)atol(getenv("AG_PLAY_TEST_CLOSE")) : 0;
        const Uint32 began = SDL_GetTicks();
        Uint32 both_since = 0, said_at = 0;
        uint16_t last[4] = {};
        bool closing = false, plain = false;
        while (!plat_poll(p, &code)) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) ag::pads::event(e);
            ag::pads::update();
            const bool front = test || plat_game_in_front(p);
            const Uint32 now = SDL_GetTicks();
            bool both = false;
            for (int i = 0; i < 4; i++) both |= ag::pads::pad(i).on(ag::pads::START) && ag::pads::pad(i).on(ag::pads::SELECT);
            if (!front || !both) both_since = 0;
            else if (!both_since) both_since = now;
            else if (now - both_since > 2000 && !closing) { closing = true; plat_close(p); }
            if (test_close && now - began > test_close && !closing) { closing = true; plat_close(p); }
            if (dolphin && how.port) {
                dsu.poll();
                for (int i = 0; i < 4; i++) {
                    int half = 0;
                    const unsigned char *k = ag::pads::keys(i, half);
                    joined[i] = !i || ag::pads::plays(i) || (joined[i] && !how.wii) || (i == 1 && half == 1 && front && k[SDL_SCANCODE_2]);
                    dsu.there[i] = joined[i];
                    ag::pads::Pad d;
                    if (front) {
                        d = ag::pads::hands(i, kDolphin);
                        if (!i && half == 0 && k[SDL_SCANCODE_RETURN] && !k[SDL_SCANCODE_LALT] && !k[SDL_SCANCODE_RALT]) d.held |= 1u << ag::pads::START;
                        if (!i && joined[1] && !ag::pads::plays(1)) {   /* a second player on this keyboard: these keys are theirs */
                            d.stick[1][0] = ag::pads::pad(0).stick[1][0]; d.stick[1][1] = ag::pads::pad(0).stick[1][1];
                            d.held &= ~(1u << ag::pads::UP | 1u << ag::pads::DOWN | 1u << ag::pads::LEFT | 1u << ag::pads::RIGHT) | ag::pads::pad(0).held;
                        }
                    }
                    dsu.pad(i, d);
                }
            } else if (how.port) {
                link.poll();
                if (link.told) {
                    uint16_t v[4] = {};
                    if (front) for (int i = 0; i < 4; i++) v[i] = ag::pads::cabinet(i, link.has);
                    if (memcmp(v, last, sizeof v) || now - said_at > 1000) { link.controls(v); memcpy(last, v, sizeof v); said_at = now; }
                } else if (now - began > 90000) { plain = true; plat_stop(p); break; }   /* its script never came */
            }
            SDL_Delay(2);
        }
        plat_free(p);
        if (!dolphin && how.port && !link.told && !plain) {   /* (something on this PC does not let the two talk) */
            std::ifstream f(std::filesystem::u8path(ag::engines::log(engine)));
            for (std::string line; std::getline(f, line);) plain |= line.find("link: no way") != std::string::npos;
        }
        if (!plain) break;
        printf("The game did not ask for the controllers: started again, it reads its own.\n");
        how.port = 0;
    }
    SDL_Quit();
    fflush(stdout);
    return code;
}
