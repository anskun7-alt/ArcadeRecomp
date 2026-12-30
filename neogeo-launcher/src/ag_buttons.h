// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Which key and which button does what in a game, for every kind of machine but the Neo Geo (input.h has that one's).
//
// A kind is one table: what the machine has, and its usual keys and buttons. The player's own are chosen in AG Settings
// (Controls), on a game's page, or in the AG Menu, all with one page (controls_ui.h). A game has its own only when some were
// chosen for it; else it goes by its kind's. They are kept in <settings>/buttons.ini, only what was changed:
//   [snes]                for all games of the machine;  [snes/name of the game]: for one
//   keyboard1.south = A   a key by SDL's name for it, or none
//   gamepad1.south = b    a button by SDL's name for its place ("a": the lowest of the four, whatever is printed on it), or none
// A Capcom game reads its own itself, in cps2recomp's words ([keyboard1] lp = A): first <settings>/cps/buttons-fighters.ini,
// or buttons-others.ini for a game that names its buttons, then its settings.ini, where its own "Set up buttons" writes too.
#include "ag_pads.h"
#include <string>
#include <vector>

namespace ag::buttons {
enum { KEY_ONLY = -2, kMost = 32 };
struct Input {
    std::string id, name;                   // in the file; on the page
    int to;                                 // what it is in the game: a pads::Button, pads::STICK + a way, or a bit of pads::Cabinet
    SDL_Scancode key[pads::kPlayers];       // the usual keys, of the players at one keyboard
    int pad;                                // the usual button (pads::Button), -1: none. KEY_ONLY: a stick, which a controller has by itself
    const char *stick = nullptr;            // a controller's stick does it as well: "RIGHT STICK"
};
struct Kind {
    std::string id, name;                   // "snes", "Super Nintendo"
    std::vector<Input> inputs;
    int players = 4;
    bool capcom = false;
    bool enter = false;                     // Enter is player 1's start too, until it is given something else to do
    const char *program = nullptr;          // the program that reads the keys and controllers itself (ag_program_buttons.h): "PCSX2"
};
struct Map { int key[pads::kPlayers][kMost], pad[pads::kPlayers][kMost]; };   // for each player and input

const std::vector<Kind> &all();             // in the order of the page
const Kind *find(const std::string &id);
const char *dolphin_kind(bool wii, int with);
// one Capcom game's: its names for its buttons ("Attack | Jump", none: a fighting game's six) and how many play it
Kind capcom(const std::string &names, int players);
// An arcade game in MAME. What it has shows when it runs, and is remembered: pads::SIX_BUTTONS and TWO_STICKS, and the names
// of its buttons ("": it has not got this one)
void arcade_is(const std::string &set, int has, const std::vector<std::string> &names);
bool arcade_known(const std::string &set);
Kind arcade(const std::string &set);        // before it has run once: as any arcade game
const char *arcade_kind(int has);

Map usual(const Kind &k, const std::string &game = "");
Map usual_before(const Kind &k);            // what they were up to version 0.8
Map load(const Kind &k, const std::string &game = "");
bool own(const Kind &k, const std::string &game);                        // this game has some of its own; "": the kind has other ones than the usual
bool save(const Kind &k, const std::string &game, const Map &m);         // game "": for all games of the kind
bool share(const Kind &k, const std::string &game);                      // it goes by its kind's again
std::string capcom_files();                 // where the Capcom games' are, without "-fighters.ini": a game gets it as AG_CPS_BUTTONS

pads::Controls controls(const std::string &kind, const std::string &game);   // for a game that starts
}
