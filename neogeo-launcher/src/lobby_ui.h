// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The wait for an online match (ArcadeRecomp): the lobby of ag_lobby.h in the launcher's look, used with the keyboard, the
// mouse or a controller. One for all: over a Neo Geo game (present.cpp), and before the games of the other engines
// (ag_online.cpp).
#include "ag_lobby.h"
#include "imgui.h"
#include <SDL.h>
#include <functional>
#include <string>
#include <vector>

namespace ag::lobby {
class Wait {
public:
    std::string title;                      // the game's
    bool event(const SDL_Event &e);         // true: it was for the lobby
    // Drawn in the middle of this box, and what the host wants is done. line: what is waited for, as the network says it;
    // button: what a controller's buttons are called while one is used, else empty. false: the player leaves
    bool draw(ImDrawList *dl, ImVec2 pos, ImVec2 size, float s, const std::string &line, const std::function<std::string(int)> &button);
    bool news() { const bool n = hand.news; hand.news = false; return n; }   // somebody asks, or the match can start
    int looks() const { return changes; }   // tests: goes up whenever the card shows something else
private:
    Hand hand;
    std::vector<Key> keys;
    float mx = -1, my = -1;                 // the mouse, -1: not over the window
    float cx = 0, cy = 0;                   // where it was clicked (it can have left the window again by the time this is drawn)
    bool click = false;
    int pushed[2] = { 0, 0 };               // the left stick: across, down
    int changes = 0;
    std::string seen;
};
}
