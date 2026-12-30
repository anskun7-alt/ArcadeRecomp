// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Nintendo 64 games in the launcher's own console player (ag_core.cpp). mupen64plus runs them and GLideN64 draws them, both
// as they lie in the package (engines/n64); ag_n64.cpp gives the two the plug every other engine there has. So these games
// have the launcher's menu, its messages, its saved games and its online matches.
#include "ag_edges.h"
#include "ag_pads.h"
#include "ag_plug.h"
#include <SDL.h>
#include <string>

namespace ag::n64 {
// One more whenever this part changes how a game goes: both sides of a match need the same, and games are tried again for it
inline constexpr int kWay = 3;
bool open(const std::string &library, Plug &to);     // engines/n64/Core/mupen64plus.dll
// Before the game loads. saves: the folder of this game's own things. match: an online match, or a try of one: both sides are
// the same console then, with nothing saved and nothing by chance
struct Start { std::string home, saves; bool match = false; int width = 640, height = 480; bool chance = true, light = false; };   // (chance: as on a real console, no two starts are quite the same)
void start(const Start &s);
// What a player holds, as the console sees it: 14 buttons, and how far the stick is to the right and up
uint32_t hands(const pads::Pad &p);
void hold(int player, uint32_t value);               // for the next picture
bool shaking(int player);                            // the game wants this controller to shake
// The graphics card draws the picture straight into a texture of the window's renderer, when that one is an OpenGL one too.
// nullptr: it is read back instead, and comes the way every engine's picture does
SDL_Texture *picture(SDL_Window *win, SDL_Renderer *ren, int w, int h);
// Of the picture only what is behind its black edge is shown, as large as the window: so its shape is another one from then on
void took(double seconds, double turn);   // how long a picture took, of the time it stays: when that is too long, fewer points are drawn
bool weak_card();                   // the screen's graphics chip is part of the processor
int coarser();                      // so many steps fewer now; as it was the last time
void coarser(int step);
std::string card();                 // tests: how it keeps up
edges::Part shown();
void shown(const edges::Part &p);                    // as it was known the last time this game was played
bool read();                                         // the last picture, that way: for the library
// An online match has 16 bits for each player and picture. The console needs 14 for the buttons and 15 for the stick, so
// each time only one of the two goes over: what has changed, and first the stick when both have. The game on this side gets
// its own player's controls that way too, so all sides see the same.
class Wire {
public:
    uint16_t pack(uint32_t value);                   // this player's, once for each picture
    uint32_t came(uint16_t part);                    // -> what the player holds now
private:
    static uint32_t with(uint32_t before, uint16_t part);
    uint32_t sent = 0, now = 0, tapped = 0;          // tapped: pressed since the buttons went over the last time
    bool waited = false;                             // buttons that have changed gave way to the stick
};
}
