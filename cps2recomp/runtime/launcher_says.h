// SPDX-License-Identifier: GPL-3.0-only
// Part of cps2recomp, added by ArcadeRecomp.
//
// The launcher's own settings for all Capcom games (its Shape and its Sides of the screen). A game follows them until the
// player changes the same in the game's own menu, and again once they are put back (game.cpp: TakeLaunchers, SetFeatureValue).
#pragma once

#include <vector>

namespace cps2recomp {

// What each option of the game is while the player has chosen nothing (in FeatureList's order): as the Enhanced preset has it,
// and as the launcher says
std::vector<int> DefaultFeatureValues();

} // namespace cps2recomp
