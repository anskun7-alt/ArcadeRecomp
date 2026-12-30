// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// What each of four players holds, the same for every engine (ag_core.cpp, ag_play.cpp, ag_online.cpp): their
// controller, and the keys they play with. Whose is whose is chosen on the launcher's Controls page (devices.h).
#include <SDL.h>
#include <cstdint>
#include <vector>

namespace ag::pads {
// a pad's buttons by their place, numbered as libretro numbers them
enum Button { SOUTH, WEST, SELECT, START, UP, DOWN, LEFT, RIGHT, EAST, NORTH, L1, R1, L2, R2, L3, R3, GUIDE, kButtons };
constexpr int kPlayers = 4;
inline long test_frame = -1;       // tests: made-up controllers (AG_TEST_PADS) go by the game's pictures, not by the clock

struct Pad {
    bool there = false;            // a controller is connected and this player's
    uint32_t held = 0;             // 1 << Button
    int16_t stick[2][2] = {};      // left and right; x and y, right and down are positive
    uint8_t trigger[2] = {};
    bool on(int b) const { return held >> b & 1; }
    bool way(int b) const;         // UP, DOWN, LEFT, RIGHT: the cross or the left stick
};

// After SDL_Init with video and controllers. The launcher's choices are in AG_PLAYER_KEYBOARDS and AG_PLAYER_PADS.
// behind: the game is another program's window, and this program hears the keys from behind it, for this window of its own
void start(SDL_Window *behind = nullptr);
bool event(const SDL_Event &e);    // every event; true: a controller came or went
void update();                     // once a frame, after the events
const Pad &pad(int player);
const std::vector<SDL_GameController *> &open();   // all controllers, for a menu
// the keys a player plays with, by SDL's scancodes, and whose layout they are (0 for one with a keyboard of their own)
const unsigned char *keys(int player, int &layout);
bool own_keyboard(int player);
bool holds(int player, SDL_GameController *c);
bool plays(int player);            // has something of their own to play with: a controller or a keyboard
void rumble(int player, uint16_t strong, uint16_t weak);

// What a game gets from its players' controllers and keys, as chosen for it (ag_buttons.h): one line for each thing it has
enum { STICK = 32 };               // Control::to for the ways of a stick: up, down, left, right of the left one, then of the right one
struct Control {
    int to;                        // a Button, STICK + a way, or a bit of Cabinet
    SDL_Scancode key[kPlayers];    // who has a keyboard of their own plays with the first player's
    int pad[kPlayers];             // the Button of the controller that does it; below 0: none
};
using Controls = std::vector<Control>;
// The player's controller and keys as one. A button that the game has not got and that does nothing else here goes through as it
// is. beside: somebody else at the same keyboard, whose keys are not this player's then. typed: a test's keys
Pad hands(int player, const Controls &controls, int beside = -1, const unsigned char *typed = nullptr);
bool uses(const Controls &controls, SDL_Scancode key);

// The controls of an arcade cabinet: 1 << these. Buttons 1 to 8 are CB1 + n; a game with a second stick has it in the
// place of 5 to 8
enum Cabinet { CUP, CDOWN, CLEFT, CRIGHT, CB1, CSTART = 12, CCOIN };
enum { SIX_BUTTONS = 1, TWO_STICKS = 2 };           // what the game has
uint16_t cabinet(int player, int has, const Controls &controls);
}
