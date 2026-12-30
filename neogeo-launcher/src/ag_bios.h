// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// What a machine needs besides the game (ArcadeRecomp): its BIOS, its system card.
//
// None of them is in the package: they are their makers'. The player adds theirs like a game: the file itself or a ZIP
// with it, under any name. It is known by its size and its contents. The launcher keeps a copy of it under the name the
// engine looks for, in one folder that every engine is shown as its "system" folder. The player's file is read, never
// changed. A game of a machine that lacks such a file says which one, and plays as soon as it is there.
// Most are known by a checksum. A machine with very many versions of its BIOS (the PlayStation 2) has no list of them:
// such a file is known by what it says about itself, as its engine knows it, and of two the later version is kept. A player
// who has PCSX2 on this PC need not add it: it is looked for in PCSX2's own folder.
// The BIOS of an arcade board is a ZIP of many files ("awbios.zip"), and Flycast opens it as that: it is kept whole.
#include <cstdint>
#include <string>
#include <vector>

namespace ag::bios {
struct File {
    const char *machine;   // "coleco": of ag_machines.h or ag_engines.h
    const char *name;      // as the engine looks for it, below the folder
    uint32_t size, crc;    // (several lines with one name: any of them will do)
    bool needed;           // false: its games start without it
    const char *what;      // "ColecoVision BIOS"
    uint32_t most = 0;     // not 0: of any size from "size" to this, and known by what is in it (no checksum)
};
extern const std::vector<File> all;
std::string folder();      // where the copies are
bool have(const File &f);  // it is there: this version or another one that will do
// true: this file is one of them (or a ZIP of nothing else), and it is kept now. what: "ColecoVision BIOS"
bool take(const std::string &file, uint64_t size, std::string *what = nullptr);
// the same for a ZIP that holds a game, of any size, with such files beside it: they are kept, and the ZIP stays a game's.
// How many there were
int take_beside(const std::string &zip);
// what a game of this machine still waits for: "ColecoVision BIOS (colecovision.rom)"; "": nothing
std::string lack(const std::string &machine);
// the same for a game in the list: its "needs" is set, or taken away, where the machine has such a file; else left alone
void mark(const std::string &machine, std::string &need);
}
