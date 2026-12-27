// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// PSP games (ArcadeRecomp), played by PPSSPP. The program is unchanged; this launcher gives it
//   its controllers     each window has one player's controls (pad_link.c, ag_padlink.h)
//   its memory stick    a folder for each player, with their saved games and PPSSPP's settings
//   the other PSPs      1 to 4 windows on this PC, or one here and one at a friend's: ag_adhoc.h
#include "ag_adhoc.h"
#include "ag_engines.h"
#include <functional>
#include <string>

namespace ag::psp {
// a PSP game by the description in it: a disc image (.iso .cso .chd) or a program (.pbp). A PlayStation game packed for
// the PSP is not one. The game's own picture is kept for the library
bool game(const std::string &file, engines::Match &m);

int players(const std::string &set);                 // the PSPs on this PC: 1 to 4, for each game
void set_players(const std::string &set, int many);
bool kept(const std::string &set);                   // it can go on where it was closed
std::string picture(const std::string &set);         // "" none

struct Way {
    std::string set, file, name;                     // name: the player's, for the others to see
    bool full = false, go_on = false;
    int players = 1;
    // an online match: one PSP here. Its connections go to `come`, and `turn` is called all the time
    adhoc::Come come;
    std::function<void()> turn;
    std::function<void()> shown;                     // its window is there
};
int play(Way &w);                                    // SDL and ag_pads have been started. Comes back when it is closed
}
