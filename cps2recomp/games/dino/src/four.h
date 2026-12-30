// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 cps2recomp contributors. Part of cps2recomp.
//
// Cadillacs and Dinosaurs' fourth player (four.cpp has how it is made): what its sources share. Its places in the program
// are the World release's only (family.h's kFour): the Japanese one lists them as none.
#pragma once

#include "dino.h"
#include "hook_calls.h"

namespace cps2recomp::dino::four {

// Whether four play (the Board page's Players), set before every frame (board.cpp)
inline bool g_four = false;

constexpr uint32_t kFourth = 0xFFF800;       // the fourth record (0x180)
constexpr uint32_t kSpare = kFourth + 0x180; // FFF980-FFFFFF: the fourth's own of what the game has three of
// The fourth's controls as the board gives them (A5+16-18 are the first three's: the stick and buttons in bits 0-5, the
// coin 6, Start 7, pressed as 1), the frame before's (A5+1B-1D), and its copy for play (A5+77A4-77A6, which the attract
// mode's demonstrations fill from their recordings)
constexpr uint32_t kIn4 = kSpare + 0x00, kIn4Before = kSpare + 0x01, kIn4Play = kSpare + 0x02;
constexpr uint32_t kChute4 = kSpare + 0x10;    // its coin chute (16 bytes, as A5+47A, 48A, 49A)
constexpr uint32_t kCalled = kSpare + 0x20;    // a byte for each place a hook runs the game's code for it (RunFor4)
constexpr uint32_t kText4 = kSpare + 0x40;     // its copy of a place in the text screen (4 bytes)
constexpr uint32_t kBlock4 = kSpare + 0x60;    // its 0x20 bytes for the best scores' entry (as A5-711C, -70FC, -70DC)
constexpr uint32_t kPanel4 = kSpare + 0x80;    // its record of the stage's end (0x20, as A5+737E, 739E, 73BE)
constexpr uint32_t kSel4 = kSpare + 0xA0;      // its at the opening's character select (12, as A5+638's)
constexpr uint32_t kSelLook4 = kSpare + 0xB0;  // ... its cursor's object (8 bytes, as 00B07E's)
constexpr uint32_t kInPair4 = kSpare + 0xB8;   // ... its controls and the frame before's (two longs, as 00B10A's)
constexpr uint32_t kHitTop = kSpare + 0xD0;    // the players' list (A5+6718's): four words below this
constexpr uint32_t kRecordPtr = kSpare + 0xD4; // a long: the fourth record
constexpr uint32_t kScoreMark4 = kSpare + 0xD8; // its score to be drawn again (as A5-7133, -7132, -7131)
constexpr uint32_t kTargets = kSpare + 0xE0;   // the enemies' choice of a player: its score (as A5-7062, -7061, -7060)
constexpr uint32_t kOwn = kSpare + 0x100;      // more of the fourth's own (four_play.cpp, four_enemies.cpp)
constexpr uint32_t kSelObj4 = kOwn + 0x30;     // its cursor's object at the opening's character select (a long)

constexpr uint32_t kTwoPlayers = kVars + 0x4CF; // (byte: the board set for two players: their panels' layout)
constexpr uint32_t kOneChute = kVars + 0x472;   // (byte: one coin chute for all; its credits A5+46A)
constexpr uint32_t kFreePlay = kVars + 0x46B;   // (byte)
constexpr uint32_t kStarting = kVars + 0x4CD;   // (byte: a bit for each place in the game, or starting)
constexpr uint32_t kState = 0xA2; // (a record's byte: 0 not playing, 4 choosing, 6 playing, 8 to continue, A, C over)

inline bool IsFourth(uint32_t a) {
    return (a & 0xFFFFFF) == kFourth;
}
inline bool InPlay4() {
    return Ram8(kFourth) != 0;
}
// Whether the fourth is in the game (started at the title or joined: A5+4CD's bit 3, set at 09D2D6 and 0070E2, cleared
// when it is over): what the game's own choosing of characters is changed for. With only one to three playing the
// game runs as the board's, though the setting is Four.
inline bool FourthIn() {
    return g_four && (Ram8(kStarting) & 8) != 0;
}
// The four records
inline uint32_t Record(int n) {
    return n < 3 ? Player(n) : kFourth;
}

// ... with A6 (or another address register) the fourth record
inline Flags CallFor4(M68K &c, uint32_t address, int reg = 6) {
    return CallKeeping(c, address, [&] { c.a[reg] = kFourth; });
}
// The game's code run for the fourth as a bsr would run it (hook_calls.h's RunAsBsr), the byte kCalled + n saying it
// is back
inline bool RunFor4(M68K &c, uint32_t n, uint32_t routine) {
    return RunAsBsr(c, kCalled + n, routine);
}
inline bool Running(uint32_t n) {
    return Ram8(kCalled + n) != 0;
}
enum : uint32_t { kCalledJoin = 0 };

// The wide picture has room for four panels of 16: the rows as the game has them, kept in the copy's rows never shown (32
// up from their own), and in its row kWholeMarks a mark for each row kept (four_panels.cpp; shown by widescreen.cpp)
constexpr int kWholeMarks = 8, kWholeUp = 32;
constexpr uint16_t kWholeMark = 0x5457;
constexpr int kPanelTop[2] = {34, 38}, kPanelBottom[2] = {60, 61};

// The parts (four_*.cpp)
void RegisterPlay();
void RegisterPanels();
void RegisterEnemies();
void RegisterLabel();
void RegisterScript();
void RegisterTag();
void RegisterTally();
void TagPalette(); // (four_tag.cpp: each frame the panels are shown)
void LabelFrame(Machine &machine);
// The select screen (four_label.cpp): the fourth's palettes, made each frame of it; whether the box's "4" was made
constexpr uint16_t kBoxPalette = 0x1E; // (the text screen's: the fourth's box)
void SelectPalettes();
bool BoxDigit();
uint16_t BoxDigitCode(); // (its tile's first text screen number: the left cell over the right one)

} // namespace cps2recomp::dino::four
