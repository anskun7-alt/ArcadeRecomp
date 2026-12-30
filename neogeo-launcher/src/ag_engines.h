// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Games of other machines (ArcadeRecomp): this launcher lists and starts them, another free program plays them.
//
//   MAME      arcade games of other boards, and Neo Geo and Capcom sets the launcher has no part of its own for
//   Dolphin   Wii and GameCube discs
//   melonDS   Nintendo DS
//   PPSSPP    PSP (ag_psp.h)
//   Flycast   Dreamcast, and the arcade boards that are its relatives: Sega NAOMI, NAOMI 2, System SP, Sammy Atomiswave
//   PCSX2     PlayStation 2
//   ScummVM   adventure games, each a folder of files (ag_adventures.h)
//   and the engines of ag_machines.h, each a library in "cores": PlayStation, and the consoles with cartridges. The
//   Nintendo 64's (mupen64plus, ag_n64.h) lies in engines/n64
//
// All come with the launcher (scripts/get_engines.sh, build_ps1.sh, build_cores.sh). The player
// fetches nothing. What they save goes to user/data/neogeo-launcher/engines. A game is known by its contents; the
// player's files are read, never changed.
#include <string>
#include <vector>

namespace ag::engines {
struct Engine {
    const char *id, *name, *program;   // program: inside its folder
    const char *with = nullptr;        // the engine whose folder and saves it shares: the same program for other machines
};
extern const std::vector<Engine> all;
const Engine *find(const std::string &id);
std::string folder(const Engine &e);          // of its files. In a package it may still be packed: ag_parts.h opens it
std::string part(const std::string &id);      // what ag::parts::open wants before a game of it starts; also of a machine
bool arcade_board(const std::string &id);     // its games are arcade games
bool installed(const Engine &e);
bool ready(const std::string &id);            // also of a machine: "ps1", "nes"
bool in_our_player(const std::string &id);    // a library of ours plays it, in this program, so it has the AG Menu; false: a program of its own
bool reads_controllers(const std::string &id);   // a program of its own that nobody stands beside (ag_play.cpp, ag_psp.cpp): the library closes it
std::string saves(const std::string &id);     // the folder of what it saves
std::string name(const std::string &id);

struct Match {
    std::string engine, set, title, year, maker;
    std::string need;      // a file that is missing ("neogeo.zip"); "": complete
    std::string cover;     // the name of its picture in the collection of covers of its machine
    int players = 0;
    bool weak = false;     // the engine itself says it does not play well yet
    bool named = false;    // a cartridge: the ending of its file says so (a ZIP that holds a .nes is no arcade set)
};
// a ZIP by the checksums in it. Needs MAME's own list, made short, which is beside it. false: not a game it knows.
// A game of a board that Flycast is made for is Flycast's: it has such a list too
bool arcade(const std::string &zip, Match &m);
// a ZIP that is the BIOS of such a board and no game: "awbios" ("": it is none)
std::string board_bios(const std::string &zip);
std::string arcade_covers(const std::string &engine, const std::string &set);   // the collection that has its cover: "MAME", "Atomiswave"
// every game of an engine's list, by title: "Metal Slug 6", "mslug6.zip"
std::vector<std::pair<std::string, std::string>> arcade_games(const std::string &engine);
// a disc image by its header (.iso .gcm .rvz .wia .wbfs .ciso), or a .dol program: Wii or GameCube
bool nintendo_disc(const std::string &file, Match &m);
// a PlayStation disc (.cue .bin .iso .chd .pbp)
bool playstation_disc(const std::string &file, Match &m);
// a Nintendo 64 (.z64 .n64 .v64) or Nintendo DS (.nds) game by its header, also when it is the only one in a ZIP
bool cartridge(const std::string &file, Match &m);
bool disc(const std::string &file, Match &m);   // one of these three or a PSP game, for a file with such a name
// a cartridge of a console of ag_machines.h, alone or in a ZIP. added: the player chose this file, so a good guess is enough
bool console(const std::string &file, Match &m, bool added);

// the words that start the game; "" in front when the engine is not there
std::vector<std::string> command(const std::string &engine, const std::string &set, const std::string &file, bool fullscreen, bool go_on);
// "NAME=value" words for the program's own environment; {}: the launcher's. For a program that would write into the
// player's profile otherwise (plat_spawn_env)
std::vector<std::string> environment(const std::string &engine);
// Wii and GameCube games are played online only by Dolphin itself, in its own window: these words open it with the player's
// name, the game's folder and joining by code filled in
std::vector<std::string> own_online(const std::string &engine, const std::string &set, const std::string &file, const std::string &nickname);
// The program itself. command() starts this launcher once more, which starts the program and gives it the players'
// controllers and keys (ag_play.cpp). Linked: how the program reaches them; port 0: it reads keys and controllers itself
struct Linked {
    int port = 0;                                  // of this PC
    bool wii = false, mouse = false;               // Dolphin: a Wii game; player 1 points with the mouse
    bool plays[4] = { true, false, false, false }; // who has something to play with
    int rumble[4] = { -1, -1, -1, -1 };            // the player's controller as Windows numbers Xbox controllers
    bool online = false;                           // Dolphin: its own window opens instead of the game, ready for its own online play
    std::string nickname;                          // the player's name there
};
std::vector<std::string> program(const std::string &engine, const std::string &set, const std::string &file, bool fullscreen, bool go_on, const Linked &link = {});
// what a Wii game is played with, for each game
enum { WII_NUNCHUK, WII_SIDEWAYS, WII_CLASSIC, WII_GAMECUBE, WII_KINDS };
int wii_controller(const std::string &set);
void set_wii_controller(const std::string &set, int kind);

// An online match (ag_online.cpp): whether the game has one, and what both players must have the same of; then the words
// that start it, on a clean board of its own (its settings, saves and scores are not the player's own)
bool match_can(const std::string &engine);   // whether this machine's games can have one at all
bool match_ready(const std::string &engine, const std::string &set, const std::string &file, std::string &same);
int match_most(const std::string &engine, const std::string &set, const std::string &file);   // the most players it can be for: 2 to 4
// the game's name for a match code, the same on both sides: "mame-<set>", "ps1-<the number of its disc>", "psp-<the same>",
// "snes-<the sum of its start>-<the sum of all>" (at most 32 letters: the match service keeps no more)
std::string match_id(const std::string &engine, const std::string &set, const std::string &file);
bool is_match(const std::string &engine, const std::string &set, const std::string &file, const std::string &id);   // (reads the file only when the rest fits)
// the title that the friend and the list of public matches see. A file name that is the player's own is not shown to others
std::string match_title(const std::string &engine, const std::string &set, const std::string &file);
std::vector<std::string> match_command(const std::string &engine, const std::string &set, const std::string &file, bool fullscreen, int port, const std::string &room = "match");
// was the game played twice at once to see that it stays the same? why: "" it does, else what is in the way
bool match_tested(const std::string &engine, const std::string &set, std::string &why);
void match_note(const std::string &engine, const std::string &set, const std::string &why);
bool kept(const std::string &engine, const std::string &set);   // it can go on where it was closed
bool can_save(const std::string &engine, const std::string &set);   // F5 and F9 work in it
std::string save_keys(const std::string &engine, const std::string &set);   // for the game's page
std::string log(const std::string &engine);
std::string start_log(const std::string &engine);   // of the program between the launcher and the engine, where there is one
std::string arcade_title(const std::string &set);   // "" when MAME has no such game
// what a game that ended by itself said, in plain words ("" = nothing useful)
std::string why(const std::string &engine, const std::string &log);
// the newest picture the engine took of the game, "" = none
std::string picture(const std::string &engine, const std::string &set);
}
