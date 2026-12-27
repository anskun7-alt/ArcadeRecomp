// SPDX-License-Identifier: GPL-3.0-only
#include "ag_pads.h"
#include "ag_keyboards.h"
#include "devices.h"
#include <SDL_syswm.h>
#include <algorithm>
#include <cstdlib>

namespace ag::pads {
static Pad now[kPlayers];
static ag::keyboards::Owners owners;
static ag::keyboards::Keys all{};
static bool from_behind = false;

bool Pad::way(int b) const
{
    const int x = stick[0][0], y = stick[0][1];
    return on(b) || (b == LEFT && x < -16000) || (b == RIGHT && x > 16000) || (b == UP && y < -16000) || (b == DOWN && y > 16000);
}

void start(SDL_Window *behind)
{
    ngl::PlayerDevices d;
    owners = ag::keyboards::parse_owners(getenv("AG_PLAYER_KEYBOARDS"));
    const auto chosen = ag::keyboards::parse_owners(getenv("AG_PLAYER_PADS"));
    for (int p = 0; p < kPlayers; p++) { d.keyboard[p] = owners[(size_t)p]; d.pad[p] = chosen[(size_t)p]; }
    ngl::set_player_devices(d);
    from_behind = behind != nullptr;
#ifdef _WIN32
    if (behind) {
        SDL_SysWMinfo wm;
        SDL_VERSION(&wm.version);
        if (SDL_GetWindowWMInfo(behind, &wm)) ag::keyboards::start(wm.info.win.window);
    }
#endif
    ngl_devices_start();
}
bool event(const SDL_Event &e) { return ngl_devices_event(&e); }

void update()
{
    ngl_devices_test_frame((long)(SDL_GetTicks() / 16));
    if (from_behind) {   /* (SDL knows only the keys of its own windows) */
        all = ag::keyboards::loose();
        for (const auto &d : ag::keyboards::devices()) for (size_t k = 0; k < all.size(); k++) all[k] |= d.down[k];
    }
    SDL_GameController *c[kPlayers] = {};
    ngl_devices_pads(kPlayers, c);
    static const struct { SDL_GameControllerButton sdl; Button b; } map[] = {
        { SDL_CONTROLLER_BUTTON_A, SOUTH }, { SDL_CONTROLLER_BUTTON_B, EAST }, { SDL_CONTROLLER_BUTTON_X, WEST }, { SDL_CONTROLLER_BUTTON_Y, NORTH },
        { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, L1 }, { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, R1 }, { SDL_CONTROLLER_BUTTON_LEFTSTICK, L3 }, { SDL_CONTROLLER_BUTTON_RIGHTSTICK, R3 },
        { SDL_CONTROLLER_BUTTON_BACK, SELECT }, { SDL_CONTROLLER_BUTTON_START, START }, { SDL_CONTROLLER_BUTTON_GUIDE, GUIDE },
        { SDL_CONTROLLER_BUTTON_DPAD_UP, UP }, { SDL_CONTROLLER_BUTTON_DPAD_DOWN, DOWN }, { SDL_CONTROLLER_BUTTON_DPAD_LEFT, LEFT }, { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, RIGHT } };
    for (int p = 0; p < kPlayers; p++) {
        Pad &to = now[p];
        to = {};
        if (!c[p]) continue;
        to.there = true;
        const bool letters = ngl_devices_letters(c[p]);              /* (Nintendo's A is on the right) */
        for (const auto &m : map) if (SDL_GameControllerGetButton(c[p], m.sdl))
            to.held |= 1u << (!letters ? m.b : m.b == SOUTH ? EAST : m.b == EAST ? SOUTH : m.b == WEST ? NORTH : m.b == NORTH ? WEST : m.b);
        static const SDL_GameControllerAxis axis[2][2] = { { SDL_CONTROLLER_AXIS_LEFTX, SDL_CONTROLLER_AXIS_LEFTY }, { SDL_CONTROLLER_AXIS_RIGHTX, SDL_CONTROLLER_AXIS_RIGHTY } };
        for (int s = 0; s < 2; s++) for (int a = 0; a < 2; a++) to.stick[s][a] = SDL_GameControllerGetAxis(c[p], axis[s][a]);
        for (int t = 0; t < 2; t++) {
            const int v = SDL_GameControllerGetAxis(c[p], t ? SDL_CONTROLLER_AXIS_TRIGGERRIGHT : SDL_CONTROLLER_AXIS_TRIGGERLEFT);
            to.trigger[t] = (uint8_t)std::clamp(v >> 7, 0, 255);
            if (v > 12000) to.held |= 1u << (t ? R2 : L2);
        }
    }
}
const Pad &pad(int player) { return now[player]; }
const unsigned char *keys(int player, int &layout)
{
    return ngl_devices_keys(player, from_behind ? all.data() : SDL_GetKeyboardState(nullptr), &layout);
}
bool own_keyboard(int player) { return !owners[(size_t)player].empty(); }
bool plays(int player) { return now[player].there || own_keyboard(player); }
bool holds(int player, SDL_GameController *c)
{
    SDL_GameController *all_of[kPlayers] = {};
    ngl_devices_pads(kPlayers, all_of);
    return c && all_of[player] == c;
}
const std::vector<SDL_GameController *> &open() { return ngl::open_pads(); }
void rumble(int player, uint16_t strong, uint16_t weak)
{
    SDL_GameController *c[kPlayers] = {};
    ngl_devices_pads(kPlayers, c);
    if (c[player]) SDL_GameControllerRumble(c[player], strong, weak, 1000);
}

Pad hands(int player, const Keymap (&layout)[2], const unsigned char *typed)
{
    Pad p = now[player];
    int half = player;
    const unsigned char *k = typed ? typed : keys(player, half);
    if (half > 1) return p;
    const Keymap &m = layout[half];
    for (int b = 0; b < 16; b++) if (m.button[b] && k[m.button[b]]) p.held |= 1u << b;
    for (int s = 0; s < 2; s++) {
        auto on = [&](int way) { return m.stick[s][way] && k[m.stick[s][way]] ? 32767 : 0; };
        const int y = on(1) - on(0), x = on(3) - on(2);
        if (x) p.stick[s][0] = (int16_t)x;
        if (y) p.stick[s][1] = (int16_t)y;
    }
    for (int t = 0; t < 2; t++) if (p.on(t ? R2 : L2) && !now[player].on(t ? R2 : L2)) p.trigger[t] = 255;
    return p;
}

/* Keys: arrows and A S D / Z X C for player 1, I J K L and F G H / V B N for player 2, on one keyboard; start 1 2 3 4,
   coin 5 6 7 8. With two sticks the second one is W S A D (T G F H) and the buttons are the lower row. */
uint16_t cabinet(int player, int has)
{
    uint16_t v = 0;
    auto set = [&v](int bit, bool on) { if (on) v |= (uint16_t)(1u << bit); };
    // a cabinet's stick cannot be pushed both ways at once, and some games go wrong when it is
    auto one_way = [&v, has]() {
        for (int at : { (int)CUP, (int)CLEFT, CB1 + 4, CB1 + 6 }) if ((at < CB1 || has & TWO_STICKS) && (v >> at & 3) == 3) v &= (uint16_t)~(3u << at);
        return v;
    };
    const Pad &p = now[player];
    static const Button four[8] = { SOUTH, EAST, WEST, NORTH, L1, R1, L2, R2 }, six[8] = { WEST, NORTH, R1, SOUTH, EAST, R2, L1, L2 };   /* (six: punches above kicks) */
    for (int i = 0; i < 4; i++) set(CUP + i, p.way(UP + i));
    if (has & TWO_STICKS) {
        for (int i = 0; i < 4; i++) set(CB1 + i, p.on(four[i]) || (i < 2 && p.on(i ? R1 : L1)) || (i > 1 && p.on(i == 3 ? R2 : L2)));
        set(CB1 + 4, p.stick[1][1] < -16000); set(CB1 + 5, p.stick[1][1] > 16000); set(CB1 + 6, p.stick[1][0] < -16000); set(CB1 + 7, p.stick[1][0] > 16000);
    } else for (int i = 0; i < 8; i++) set(CB1 + i, p.on((has & SIX_BUTTONS ? six : four)[i]));
    set(CSTART, p.on(START)); set(CCOIN, p.on(SELECT));

    int half = 0;
    const unsigned char *k = keys(player, half);
    set(CSTART, k[SDL_SCANCODE_1 + half]); set(CCOIN, k[SDL_SCANCODE_5 + half]);
    if (half > 1) return one_way();
    static const SDL_Scancode way[2][4] = { { SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT }, { SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L } },
        second[2][4] = { { SDL_SCANCODE_W, SDL_SCANCODE_S, SDL_SCANCODE_A, SDL_SCANCODE_D }, { SDL_SCANCODE_T, SDL_SCANCODE_G, SDL_SCANCODE_F, SDL_SCANCODE_H } },
        rows[2][8] = { { SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_C, SDL_SCANCODE_Q, SDL_SCANCODE_W },
                       { SDL_SCANCODE_F, SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_V, SDL_SCANCODE_B, SDL_SCANCODE_N, SDL_SCANCODE_R, SDL_SCANCODE_T } };
    for (int i = 0; i < 4; i++) set(CUP + i, k[way[half][i]]);
    if (has & TWO_STICKS) {
        for (int i = 0; i < 3; i++) set(CB1 + i, k[rows[half][3 + i]]);
        for (int i = 0; i < 4; i++) set(CB1 + 4 + i, k[second[half][i]]);
    } else for (int i = 0; i < 8; i++) set(CB1 + i, k[rows[half][i]]);
    return one_way();
}
}
