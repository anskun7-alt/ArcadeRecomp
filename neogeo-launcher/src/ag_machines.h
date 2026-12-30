// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The machines that a plug-in engine plays (ArcadeRecomp): PlayStation, the consoles with cartridges, the ones with discs.
//
// An engine is a library in the folder "cores" of the package (scripts/build_ps1.sh, scripts/build_cores.sh). All have
// the same plug (libretro), so one player (ag_core.cpp) runs them all, and a new machine is one more line in the table.
// A cartridge is known by its contents where they name the machine, and by the ending of its file where they do not. It
// may be in a ZIP. A disc is known by what is on it (ag_discs.h). The player's files are read, never changed.
// A computer has a keyboard and a mouse besides: in its games the keys are its keys, and the launcher keeps F11 and F12.
// A machine without a library is played by a program of its own (ag_engines.h): its line here is its name, its covers and
// its place in the library.
#include <cstdint>
#include <string>
#include <vector>

namespace ag::machines {
struct Button { const char *name; int id; };   // what the machine calls it; its number in the plug
struct Machine {
    const char *id;        // of the library, and of the folder with its saved games ("nes": engines/nes-saves)
    const char *name;      // as the library shows it
    const char *brief;     // the same where there is little room
    const char *engine;    // as its makers call it
    const char *file;      // in "cores"; "": a program of its own plays it (ag_engines.h)
    const char *endings;   // of its game files: " nes unf unif "; "": its games are discs
    const char *covers;    // its name in the collection of covers
    int players;           // at one PC, with what the player has
    const char *start, *select;     // what the keys 1 and 5 are there ("": nothing)
    std::vector<Button> buttons;    // in the order of their usual keys (ag_buttons.cpp)
    int computer = 0;      // 1: a computer, the keys are its keyboard. 2: one played with a joystick: the arrow keys are that at first
};
extern const std::vector<Machine> all;
const Machine *find(const std::string &id);

struct Cartridge {
    const Machine *machine = nullptr;
    std::string entry;     // its name in the ZIP; "": the file itself is the game
    std::string stem;      // its file name without the ending
    std::string mark;      // tells games with the same file name apart
    bool named = false;    // its ending says what it is, not only its contents
    bool guess = false;    // nothing says it, it only looks like one: for a file the player adds, not for one that lies about
};
bool cartridge(const std::string &file, Cartridge &c);   // false: not a cartridge game, or a ZIP with several of them
const Machine *by_ending(const std::string &ending);     // "nes" -> the NES, as far as the ending tells
int version(const std::string &name);                    // of several versions of a game the highest is taken: (USA), (World), [!]
// the whole game, taken out of its ZIP and put in order; ending: "nes"
bool read(const std::string &file, const std::string &entry, std::vector<uint8_t> &data, std::string &ending);
// "Legend of Quest, The - Part 2 (USA) (Rev 1)" -> "The Legend of Quest - Part 2"
std::string title(const std::string &stem);
}
