// SPDX-License-Identifier: GPL-3.0-only
// Part of cps2recomp, added by ArcadeRecomp.
//
// Widescreen: "is it in the picture?", asked by the game itself.
//
// Capcom's games ask it in one way, at many places: an object's place less the camera's, plus a margin M, compared with the
// board's 384 columns and twice that margin:
//
//     sub.w camera,Dn ; (bmi out) ; addi.w #M,Dn ; cmpi.w #$180+2M,Dn ; bhi out
//
// or, for one that keeps between two places in it:
//
//     move.w camera,Dn ; addi.w #A,Dn ; cmp.w x,Dn ; bhi ; addi.w #B,Dn ; cmp.w x,Dn ; bcs     (2A + B = $180)
//
// A shot ends there, an enemy starts to fight there, a thrown thing is taken away there. Played in the wide picture all of it
// has to happen at the wide picture's edges. The places are found in the game's own program by that pattern (the first time the
// picture is played wide), and each then counts the added columns. With both margins 0 (the board's picture, or invisible walls)
// the game's own code runs and nothing is changed.
#pragma once

#include <cstdint>
#include <initializer_list>

namespace cps2recomp::wide {

// Before every frame: how many columns the picture played in has beside the board's, left and right (0, 0: the board's)
void TestsReach(int left, int right);
// Places (the cmpi.w) the pattern does not find, or finds and which are something else: from a game's Register
void AlsoTests(std::initializer_list<uint32_t> places);
void NotTests(std::initializer_list<uint32_t> places);
// Single instructions with an edge as their number (addi.w, subi.w or cmpi.w #,Dn), or that take the camera's place for the left
// edge (move.w d(A5),Dn), for a game's clamps: what they leave (cmpi: say by the flags) is that much more, `left` and `right`
// times the added columns of each side
struct Moved {
    uint32_t place;
    int left, right;
};
void MoveEdges(std::initializer_list<Moved> places);

} // namespace cps2recomp::wide
