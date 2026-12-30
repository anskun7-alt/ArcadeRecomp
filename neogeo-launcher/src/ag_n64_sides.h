// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// A Nintendo 64 game over a whole wide screen. GLideN64 can show more of a 3D scene at both sides than the console did, and
// keeps flat things (energy, lap times, menus) in the middle. Two things are missing there, and are done here:
// - a game draws again only what a television showed, so at the sides older pictures would stay behind the new one
// - a background that is put together from many small pictures counts as flat things too, and would end beside the middle
// For this, the few calls to OpenGL that tell it go through this file on their way from the engine to the graphics card.
#include <cstdint>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ag::n64::sides {
bool into(HMODULE engine);                      // once the engine is there, and before it starts
bool blind(bool on);                            // in a match: what the engine reads of its own picture is black. false: it cannot be done
void size(int w, int h);                        // of the picture it draws; wider than 4:3: with more at both sides
void list(const uint8_t *rdram, const uint8_t *dmem);   // the game gives the engine something to draw: before...
void list_end();                                // ...and after it
void update(bool begins);                       // the television shows a picture
void gone();                                    // together with the OpenGL it was made in
}
