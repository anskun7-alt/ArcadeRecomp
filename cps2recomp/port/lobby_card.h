// SPDX-License-Identifier: GPL-3.0-only
// ArcadeRecomp addition (not cps2recomp's): the lobby of an online match over a game's window. What it shows and what the
// buttons do is neogeo-launcher/src/ag_lobby.h's, the same as over every other engine's games (lobby_ui.cpp there); this
// file only draws it with the menu's tools (recomp-common/menu_look.h, pad_look.h) and hears SDL3's keys, controllers and mouse.
#pragma once
#include "../../neogeo-launcher/src/ag_lobby.h"
#include "pad_look.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace arcaderecomp {
class LobbyCard {
public:
    using Now = std::function<ag::lobby::View()>;
    using Act = std::function<void(const ag::lobby::Choice &)>;
    bool Event(const SDL_Event &ev); // true: it was the lobby's
    bool Pressed() const { return click || !keys.empty(); } // (to be drawn at once)
    bool News() { const bool news = hand.news; hand.news = false; return news; } // somebody asks, or the match can start
    void Over() { hand.hold(1200); keys.clear(); click = false; } // it comes up over a game that is being played
    // The picture of the whole window, `across` and `down` of its pixels to one of the window's points. `pad`: the
    // controller, if one is used. `now` says how the lobby is, `act` does what the player has chosen; false: the player
    // leaves it. tiny: a picture of an arcade monitor's few lines and dots
    bool Draw(std::vector<uint32_t> &pixels, int width, int height, float across, float down, const recomp::MenuFont *font, bool tiny, const PadUsed &pad, const Now &now, const Act &act);

private:
    ag::lobby::Hand hand;
    std::vector<ag::lobby::Key> keys;
    float mouseX = -1, mouseY = -1; // (in the window's points; -1: not over it)
    float clickX = 0, clickY = 0;   // (where it was clicked: it can have left the window again by the time this is drawn)
    bool click = false;
    int pushed[2] = {}; // (the left stick: which way it is held, across and down)
    std::string seen;   // (tests: AG_ONLINE_TEST_SHOT keeps a picture of every look it has had)
    int looks = 0;
};
// To the clipboard; tests: into the file NGL_TEST_CLIPBOARD, and the player's own is left alone
void CopyText(const std::string &text);
}
