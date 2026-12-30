// SPDX-License-Identifier: GPL-3.0-only
#include "ag_pads.h"
#include "ag_ways.h"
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
    ngl_devices_test_frame(test_frame >= 0 ? test_frame : (long)(SDL_GetTicks() / 16));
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

/* a key of this line is down, and it is this player's */
static bool pressed(const Controls &all_of, const Control &c, const unsigned char *k, int half, int beside)
{
    const SDL_Scancode key = c.key[half];
    if (!key || !k[key]) return false;
    if (beside >= 0) for (const auto &o : all_of) if (o.key[beside] == key) return false;
    return true;
}
Pad hands(int player, const Controls &controls, int beside, const unsigned char *typed)
{
    const Pad &is = now[player];
    Pad p = is;
    int half = player;
    const unsigned char *k = typed ? typed : keys(player, half);
    uint32_t known = 0;                          /* what the game has, and what does something here */
    for (const auto &c : controls) {
        if (c.to < kButtons) known |= 1u << c.to;
        if (c.pad[player] >= 0) known |= 1u << c.pad[player];
    }
    p.held &= ~known;
    int force[2] = {}, way[2][4] = {};
    for (const auto &c : controls) {
        const int b = c.pad[player];
        const bool key = pressed(controls, c, k, half, beside), button = b >= 0 && is.on(b);
        if (c.to >= STICK) { way[(c.to - STICK) / 4][(c.to - STICK) % 4] |= key || button; continue; }
        if (key || button) p.held |= 1u << c.to;
        if (c.to == L2 || c.to == R2) force[c.to == R2] = std::max(force[c.to == R2], key ? 255 : b == L2 ? is.trigger[0] : b == R2 ? is.trigger[1] : button ? 255 : 0);
    }
    for (int t = 0; t < 2; t++) if (known >> (t ? R2 : L2) & 1) p.trigger[t] = (uint8_t)force[t];
    // never two opposite ways at once, the one pressed last counts (ag_ways.h)
    static AgWays cross[kPlayers], by_keys[kPlayers][2];
    p.held = ag_ways(&cross[player], p.held, UP);
    for (int s = 0; s < 2; s++) {
        const unsigned w = ag_ways(&by_keys[player][s], (unsigned)(way[s][0] | way[s][1] << 1 | way[s][2] << 2 | way[s][3] << 3), 0);
        const int x = (int)(w >> 3 & 1) - (int)(w >> 2 & 1), y = (int)(w >> 1 & 1) - (int)(w & 1);
        if (x) p.stick[s][0] = (int16_t)(x * 32767);
        if (y) p.stick[s][1] = (int16_t)(y * 32767);
    }
    return p;
}
bool uses(const Controls &controls, SDL_Scancode key)
{
    for (const auto &c : controls) for (const auto k : c.key) if (k == key) return true;
    return false;
}

uint16_t cabinet(int player, int has, const Controls &controls)
{
    uint16_t v = 0;
    auto set = [&v](int bit, bool on) { if (on) v |= (uint16_t)(1u << bit); };
    const Pad &p = now[player];
    int half = 0;
    const unsigned char *k = keys(player, half);
    uint32_t busy = 0;
    for (const auto &c : controls) {
        const int b = c.pad[player];
        if (b >= 0) busy |= 1u << b;
        set(c.to, (b >= 0 && p.on(b)) || pressed(controls, c, k, half, -1));
    }
    const int x = p.stick[0][0], y = p.stick[0][1];
    set(CUP, y < -16000); set(CDOWN, y > 16000); set(CLEFT, x < -16000); set(CRIGHT, x > 16000);
    if (has & TWO_STICKS) {                      /* (both thumbs are on the sticks: the buttons at the front, and those above do the same) */
        static const Button also[4] = { SOUTH, EAST, WEST, NORTH };
        for (int i = 0; i < 4; i++) set(CB1 + i, !(busy >> also[i] & 1) && p.on(also[i]));
        set(CB1 + 4, p.stick[1][1] < -16000); set(CB1 + 5, p.stick[1][1] > 16000); set(CB1 + 6, p.stick[1][0] < -16000); set(CB1 + 7, p.stick[1][0] > 16000);
    }
    // a cabinet's stick cannot be pushed both ways at once, and some games go wrong when it is: the one pressed last counts (ag_ways.h)
    static AgWays first[kPlayers], second[kPlayers];
    v = (uint16_t)ag_ways(&first[player], v, CUP);
    return has & TWO_STICKS ? (uint16_t)ag_ways(&second[player], v, CB1 + 4) : v;
}
}
