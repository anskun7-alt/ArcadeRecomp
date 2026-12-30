// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Engines that draw with the graphics card, in the launcher's own console player (ag_core.cpp).
//
// An engine asks for its OpenGL when it loads a game (libretro's "hardware rendering") and says which one. It gets an OpenGL
// of its own, in a window that nobody sees, and draws into a picture of ours. The launcher's window has another one, for the
// menu and the messages: so neither finds the other's settings changed. When the window is drawn with OpenGL too, the two
// share their pictures, and the engine's never leaves the graphics card. Where that does not work, or in a test without
// a window, it is read back and comes the way every engine's picture does.
//
//   ask()       when the engine asks. No: there is no such OpenGL here, and why() says so in words for the player
//   plug()      after the game has loaded: from then on the engine finds its own OpenGL whenever it is called
//   start()     once the window is there (or without one), before the first picture
//   size()      the engine has said another size than before
//   drawn()     from the engine's picture call: was it one of the graphics card's?
//   picture()   what the window draws; nullptr: use read()'s
//   read()      the last picture as points, for the library, the tests, and a window without OpenGL
#include "ag_plug.h"
#include <SDL.h>
#include <cstdint>
#include <string>
#include <vector>

namespace ag::card {
bool ask(retro_hw_render_callback &engine);
bool on();                                      // the engine of this game draws with the graphics card
const std::string &why();
void plug(Plug &engine);
bool start(SDL_Renderer *ren, const retro_game_geometry &most);
void size(const retro_game_geometry &most);
bool drawn(const void *data, unsigned w, unsigned h);
bool straight();                                // the window and the engine share their pictures
SDL_Texture *picture(SDL_Renderer *ren, int &w, int &h);
bool read(std::vector<uint8_t> &points, int &w, int &h);   // from the top, 4 bytes each: blue, green, red, nothing
}
