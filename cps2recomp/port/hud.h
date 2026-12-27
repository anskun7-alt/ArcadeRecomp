// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// The readout over the picture: the lines the game's sources set (runtime/game.h, SetHud) as small panels of
// text.
#pragma once

#include "over_game.h"

#include <SDL3/SDL_rect.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace port {

struct HudPanel {
    int x, y, width, height; // where on the picture, in its pixels
    std::vector<uint32_t> pixels;
    bool pointMarker = false;
};

struct HudOpacity { uint8_t panel, ink; };

// A player's name for the small letters, which have no accents: each accented letter as its plain one
std::string SmallHudName(const std::string &name);
// Fit one top strip, in the small letters. Returns its gap in pixels. A streak too wide to keep both owner labels moves to the next row.
int FitHudNames(std::vector<std::pair<std::string, bool>> &labels, int streak, int pixels);

// A set's score along the top, in the small letters (online play's, and a replay's of an online set): "NAME  2 FT5 1  NAME",
// centred. `target` 0 is Casual ("-"); an empty name is left out. Gives the strip's left and right edges
std::pair<int, int> DrawSetStrip(const arcaderecomp::Ink &ink, const HudOpacity &opacity, int left, int target,
                                 int right, const std::string names[2], std::vector<SDL_Rect> *panels = nullptr);

// The panels for a picture of this size
std::vector<HudPanel> HudPanels(int width, int height);
// Straight onto a picture (32-bit pixels, red in the low byte); and where the panels went (the boxes are not
// kept: they are drawn over the game's picture, and zoomed with it)
// `parts`: the boxes (kHudBoxes: the hit boxes and the rest drawn, a frame meter's cells and the like), the panels of text
// (kHudText), or both (a vertical game's picture turned upright has its boxes drawn on the board's picture and its text on
// the turned one: Port::Shown). The scene export draws the hit boxes apart from the rest (port/scene.h).
enum : unsigned { kHudHitBoxes = 1, kHudText = 2, kHudDrawnBoxes = 4, kHudBoxes = kHudHitBoxes | kHudDrawnBoxes };
void DrawHud(uint32_t *pixels, int width, int height, std::vector<SDL_Rect> *panels = nullptr, unsigned parts = kHudBoxes | kHudText,
             const HudOpacity *opacity = nullptr);
// (ArcadeRecomp: with an Ink; one that writes over the picture, over_game.h, has only the text: the boxes belong to the picture)
void DrawHud(const arcaderecomp::Ink &ink, std::vector<SDL_Rect> *panels, unsigned parts, const HudOpacity &opacity);

} // namespace port
