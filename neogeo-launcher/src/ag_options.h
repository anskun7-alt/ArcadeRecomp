// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The settings that a console's engine has of its own (ag_core.cpp plays the games).
//
// An engine says itself what can be chosen, in one of three older and newer ways of libretro. So what is here is always what
// the engine in the package really has: its names, its descriptions, its groups and its values. ag_options.cpp has a table
// for what the engines say badly: which settings come first, plainer names, and which are not shown at all because the
// launcher does it already or because they would break something.
//
// What a player has chosen is kept for each console in <settings>/consoles.ini, only what is not the usual:
//   [snes]
//   bsnes_ppu_fast = OFF
// What the engines have is remembered in <cache>/consoles/<library>.txt, so the launcher can show it without a game running.
// An online match goes without any of these: both sides are the same console there.
//
// A machine that a program of its own plays (ag_engines.h) has a short table of what a player needs of that program's settings
// (ag_program_options.inc). They are chosen on the same pages and kept in the same file, under "ps2", "psp", "dolphin" ...,
// and given to the program before each start. What was never chosen here stays as the program has it.
#include "ag_machines.h"
#include "libretro.h"
#include <functional>
#include <string>
#include <vector>

namespace neoui { class Menu; struct Row; }
namespace ag::options {
struct Value { std::string id, name; };
struct Option {
    std::string id, name, about, group;     // group: its heading among the others ("" none)
    std::vector<Value> values;
    std::string usual;                      // the value it has as long as the player chooses none
    bool first = false;                     // at the top of the page
    bool plain = false;                     // it has a name for players; the others are at the end, under "For experts"
    bool later = false;                     // counts from the next start of a game
    bool shown = true;                      // the engine says that it does something now
};

// ---- for the launcher, without a game
bool has(const machines::Machine &m);                             // an engine of ours plays it, and it has settings to show
std::vector<Option> of(const machines::Machine &m);               // what this console's engine has, for the player
std::string chosen(const std::string &machine, const std::string &id);          // "" none: the usual
bool choose(const std::string &machine, const std::string &id, const std::string &value);   // "" the usual again
bool changed(const std::string &machine);                         // the player has chosen something there
bool usual(const std::string &machine);                           // everything as it was
bool has(const std::string &machine);                             // the same for a program's machine: "ps2"
// Which libraries have not been asked yet, or are others than they were? The launcher starts itself with these words, without
// a window (--ag-core options), and the settings are there when it has ended: a second or two, once for each new version
bool to_learn(const machines::Machine *one = nullptr);
std::vector<std::string> learn_command();

// ---- for the start of such a program (ag_engines.cpp)
struct Line { std::string section, name, value; };
std::vector<Line> lines(const std::string &machine, bool all = false);          // what the player has chosen; all: the usual of the others too
void settle(const std::string &machine, const std::string &file);              // puts it into the program's own file, and takes back what is not chosen any more

// ---- for the player of the games (ag_core.cpp)
struct Engine {                             // what the running engine has said
    std::vector<Option> all;
    bool told(unsigned what, const void *data);     // one of the calls for settings; false: it is not one
    std::function<bool()> look_again;               // the engine's: after a change it says anew what does something
};
std::vector<Option> for_player(const machines::Machine &m, std::vector<Option> all);   // as the table has it
void remember(const machines::Machine &m, const Engine &e);
const std::vector<Value> &ours();           // what we have chosen for a reason, whatever the player says: id, value

// ---- the pages, the same in the AG Menu and in AG Settings. live: what the running engine has; now: a change goes to it
struct Live { const std::vector<Option> *all = nullptr; std::function<void(const std::string &id, const std::string &value)> now; };
std::vector<neoui::Row> rows(neoui::Menu &menu, const machines::Machine &m, const Live &live = {});
std::vector<neoui::Row> rows(neoui::Menu &menu, const std::string &machine);          // without a game: "snes", "ps2"
std::vector<neoui::Row> picture_rows(neoui::Menu &menu, const machines::Machine &m);  // its shape and look, for all games of the console
}
