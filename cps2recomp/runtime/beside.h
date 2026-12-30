// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// Widescreen with invisible walls: what stands beside the board's picture.
//
// The fighting games hand the board only the objects near its own picture: a routine of theirs compares an object's
// place with the board's 384 columns and 64 more on each side (fight/wide_near.h). Played wide, a game's sources ask
// with the wide picture's columns as well. With invisible walls they may not: the routine leaves its answer in the
// object, so the game's memory would no longer be the board's, and that it is the board's is what the walls are for.
//
// So such a frame is run twice. First a copy of it, there for its object list only, in which the games' routines count
// Reach() columns more on each side. Then the machine is put back and the frame runs as the board runs it. When the
// board takes the frame's list for a picture, the copy's list of the same frame is drawn in its place (Video::fuller):
// it has all of the board's objects, in the board's order, and between them those that stand beside the board's picture.
// Nothing else of the copy is kept. The game, its memory, its sound, save states and online play do not know of it.
#pragma once

#include <cstdint>

namespace cps2recomp {
class Machine;

namespace beside {

// --- a game's sources ---

// Before every frame, once the picture's place is chosen: a fight is shown in the wide picture, but played as on the
// board. `shift`: how far the view is moved near a stage's end (wide::ViewShift)
void Want(bool on, int shift = 0);
// How many columns more on each side the game's routine counts: `margin` where fights are played in the wide picture;
// where they are played as on the board none, but in the copy as many as can come to be seen (the wide picture's 64, and
// 64 more where the view is moved near a stage's end)
int Reach(int margin);
// The same for a piece that is there only while the camera is left or right of a place: no further than the view goes
int ReachLeft(int margin);
int ReachRight(int margin);

// --- the port (port/main.cpp, LookBeside) ---

bool Wanted();
// The copy runs now, from the machine as it is; and it has run: its object lists are taken
void Start(const Machine &machine);
void Done(const Machine &machine);
// The frame itself has run, from the same machine: the lists it made, which the copy's are drawn in place of
void FrameRan(const Machine &machine);
// Video::fuller: the list the board has taken, changed to the copy's where the copy of its frame has one
void Fuller(uint16_t *list, int &last);

} // namespace beside
} // namespace cps2recomp
