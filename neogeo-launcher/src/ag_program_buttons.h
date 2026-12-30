// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The keys and buttons of a program that reads them itself: PCSX2, melonDS (DS) and Flycast. They are
// chosen on the launcher's pages like all others (ag_buttons.h, Kind::program), and written into the program's own settings
// file before every start. As long as nothing is chosen there, what the player set in the program's own window stays.
#include <string>

namespace ag::program_buttons {
// kind: "ps2", "nds", "dc", "naomi". note: a file beside it, which remembers what was written there last.
// controllers: how many are connected
void write(const std::string &kind, const std::string &game, const std::string &file, const std::string &note, int controllers);
// a key (SDL's scancode) as the program knows it: another one that is the same to it, or 0 when it does not know it
int key_in(const std::string &kind, int key);
// melonDS has a controller's plain numbers (devices.h, PlainPad), so ag_engines.cpp writes those: which button of the
// controller (pads::Button, below 0: none) is A B X Y L R Select Start Up Down Left Right. true: they are chosen ones
bool ds_pad(const std::string &game, int (&places)[12]);
}
