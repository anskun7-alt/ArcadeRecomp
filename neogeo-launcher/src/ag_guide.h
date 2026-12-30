// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The guide in the launcher (ArcadeRecomp): for every kind of game what you need, how to add it, and what happens then,
// on every page in this order. The launcher comes without games, system files and covers: these pages are how a player
// learns what to get ready, so they say what a file is called, not where to get one.
//
// Only words are here; gui.cpp draws them (guides_page). What the launcher's tables know is taken from them: the names of
// the machines and the endings of their files (ag_machines.h), the system files and whether they are there (ag_bios.h),
// who plays online (ag_engines.h). So the guide says what the launcher does. A machine without a page of its own, or a
// page that says too little, is found by "arcade-launcher --ag-core guide", which prints them all.
#include <string>
#include <utility>
#include <vector>

namespace ag::guide {
struct Need {              // a system file
    std::string what;      // "PlayStation 2 BIOS"
    bool must = false;     // the games wait for it; else they start without it
    int files = 1, here = 0;
    std::string called;    // how the file is usually called: "syscard3.pce" (it may have any name)
};
struct Page {
    std::string id;        // "start"; "neogeo", "cps", "mame", "naomi", "dolphin"; or of ag_machines.h and ag_engines.h: "ps2"
    std::string group;     // the heading it stands under: "ARCADE"
    std::string name;      // "PlayStation 2"
    std::string lead;      // what it is, in a sentence
    std::vector<std::string> machines;   // whose guide it is: "gb", "gbc", "gba"
    std::vector<std::string> files;      // ".iso", ".chd"
    std::string packed;                  // how they may come
    std::vector<std::string> steps;
    std::vector<std::pair<std::string, std::string>> then;   // what happens when the file is there: "Ready", "First start", "Play", "Save"; after them comes online
    std::vector<Need> needs;
    std::string without;                 // said where no system file is needed
    std::vector<std::string> notes;
    std::string online;                  // "": a machine for one player
    std::string buttons;                 // of ag_buttons.h: the kind whose keys and buttons can be looked up
};
std::vector<Page> pages();               // as things are now: a system file may have come meanwhile
std::string of(const std::string &machine);   // whose page it is: "gbc" -> "gb"; "": none
}
