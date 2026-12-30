// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy
//
// Super Street Fighter II Turbo's export release (USA 940223, and the World's set, the same program but for the region) as
// one of the games made from the Japanese program, whose sources it builds (games/ssf2t/src; places.h there): where the
// places those sources name are in this game, and what is its own.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "game.h"

namespace ssf2t::family {

struct Place {
    uint32_t ssf2t, here;
};
inline constexpr Place kPlaceList[] = {
    // places: begin (tools/places.py; a line ending "by hand" is kept)
    {0x002EE2, 0x002EE2}, // an instruction, 12 on alike
    {0x002F50, 0x002F50}, // an instruction, 15 on alike
    {0x0043F4, 0x0043F4}, // an instruction, 24 on alike
    {0x004634, 0x004634}, // an instruction, 24 on alike
    {0x0047D0, 0x0047D0}, // an instruction, 2 on alike
    {0x00490A, 0x00490A}, // an instruction, 6 on alike
    {0x0049B0, 0x0049B0}, // an instruction, 6 on alike
    {0x004A58, 0x004A58}, // an instruction, 19 on alike
    {0x004BDA, 0x004BDA}, // an instruction, 10 on alike
    {0x004BDC, 0x004BDC}, // an instruction, 9 on alike
    {0x004F36, 0x004F36}, // an instruction, 16 on alike
    {0x00502A, 0x00502A}, // a place the code names so (1/1)
    {0x008FFC, 0x008FFC}, // an instruction, 10 on alike
    {0x00D69C, 0x00D69C}, // the same entry of a jump table, 9 on alike
    {0x00D714, 0x00D714}, // the same entry of a jump table, 2 on alike
    {0x00E316, 0x00E316}, // the same entry of a jump table, 24 on alike
    {0x00E93A, 0x00E93A}, // an instruction, 2 on alike
    {0x00EA5C, 0x00EA5C}, // an instruction, 7 on alike
    {0x00FCE2, 0x00FCE2}, // an instruction, 24 on alike
    {0x00FCE6, 0x00FCE6}, // an instruction, 24 on alike
    {0x00FD62, 0x00FD62}, // an instruction, 24 on alike
    {0x00FD66, 0x00FD66}, // an instruction, 24 on alike
    {0x00FDEE, 0x00FDEE}, // an instruction, 5 on alike
    {0x00FE0C, 0x00FE0C}, // an instruction, 6 on alike
    {0x00FE74, 0x00FE74}, // an instruction, 11 on alike
    {0x0102F2, 0x0102F2}, // an instruction, 24 on alike
    {0x0104B2, 0x0104B2}, // an instruction, 24 on alike
    {0x078030, 0x078030}, // an instruction, 6 on alike
    {0x07804A, 0x07804A}, // an instruction, 4 on alike
    {0x078052, 0x078052}, // an instruction, 2 on alike
    {0x078270, 0x078270}, // an instruction, 3 on alike
    {0x0782D4, 0x0782D4}, // an instruction, 4 on alike
    {0x07AC78, 0x07AC78}, // an instruction, 9 on alike
    {0x07BB82, 0x07BB82}, // an instruction, 10 on alike
    {0x07BC12, 0x07BC12}, // an instruction, 9 on alike
    {0x07D6F4, 0x07D6F4}, // an instruction, 12 on alike
    {0x07E274, 0x07E274}, // the same bytes, once only
    {0x07E36A, 0x07E36A}, // the same bytes, once only
    {0x07E36E, 0x07E36E}, // an instruction, 4 on alike
    {0x07F1C6, 0x07F1C6}, // a place the code names so (2/2)
    {0x07F1EA, 0x07F1EA}, // an instruction, 24 on alike
    {0x090F6A, 0x090F6A}, // Vega's jump to the wall: the same four instructions there, and at 0A3472 and 0B3156 by hand
    {0x0A3472, 0x0A3472}, // the Flying Barcelona's first part, as above by hand
    {0x0B3156, 0x0B3156}, // the same bytes, once only
    {0x0BE646, 0x0BE646}, // an instruction, 24 on alike
    {0x0BE678, 0x0BE678}, // an instruction, 18 on alike
    {0x0BEBA6, 0x0BEBA6}, // an instruction, 23 on alike
    {0x0BEBDA, 0x0BEBDA}, // an instruction, 10 on alike
    {0x0BEE72, 0x0BEE72}, // an instruction, 7 on alike
    {0x0BEE74, 0x0BEE74}, // an instruction, 6 on alike
    {0x0BEED8, 0x0BEED8}, // a place the code names so (2/2)
    {0x0BEF66, 0x0BEF66}, // the same entry of a jump table, 9 on alike
    {0x0BEF7C, 0x0BEF7C}, // the same entry of a jump table, 3 on alike
    {0x0BEF82, 0x0BEF82}, // the same entry of a jump table, 3 on alike
    {0x0BEF88, 0x0BEF88}, // the same entry of a jump table, 1 on alike
    {0x0BEF8A, 0x0BEF8A}, // the same entry of a jump table, 3 on alike
    {0x0BF662, 0x0BF662}, // an instruction, 22 on alike
    {0x0CC4E4, 0x0CC4E4}, // the same entry of a jump table, 24 on alike
    {0x0CC630, 0x0CC630}, // the same entry of a jump table, 24 on alike
    {0x0CCC5C, 0x0CCC5C}, // an instruction, 11 on alike
    {0x100000, 0x100000}, // a place the code names so (19/19)
    {0x24EAE8, 0x24EAE8}, // a place the code names so (1/1)
    {0xFF0A7A, 0xFF0A7A}, // a variable the code names so (4/4)
    {0xFF0A7E, 0xFF0A7E}, // a variable the code names so (3/3)
    {0xFF8004, 0xFF8004}, // a variable the code names so (87/87)
    {0xFF8008, 0xFF8008}, // a variable the code names so (97/97)
    {0xFF800C, 0xFF800C}, // a variable the code names so (156/156)
    {0xFF8086, 0xFF8086}, // a variable the code names so (17/17)
    {0xFF808A, 0xFF808A}, // a variable the code names so (17/17)
    {0xFF82AE, 0xFF82AE}, // a variable the code names so (1/1)
    {0xFF82B6, 0xFF82B6}, // a variable the code names so (1/1)
    {0xFF82D0, 0xFF82D0}, // a variable the code names so (3/3)
    {0xFF82D3, 0xFF82D3}, // a variable the code names so (1/1)
    {0xFF82DA, 0xFF82DA}, // a variable the code names so (5/5)
    {0xFF82DD, 0xFF82DD}, // a variable the code names so (2/2)
    {0xFF82DF, 0xFF82DF}, // a variable the code names so (21/21)
    {0xFF82E9, 0xFF82E9}, // a variable the code names so (35/35)
    {0xFF82F0, 0xFF82F0}, // a variable the code names so (25/25)
    {0xFF8342, 0xFF8342}, // a variable the code names so (1/1)
    {0xFF83A9, 0xFF83A9}, // a variable the code names so (1/1)
    {0xFF844E, 0xFF844E}, // a variable the code names so (68/68)
    {0xFF8C4E, 0xFF8C4E}, // a variable the code names so (54/54)
    {0xFF8C54, 0xFF8C54}, // a variable the code names so (3/3)
    {0xFF8C56, 0xFF8C56}, // a variable the code names so (3/3)
    {0xFF8C58, 0xFF8C58}, // a variable the code names so (3/3)
    {0xFF8C5A, 0xFF8C5A}, // a variable the code names so (3/3)
    {0xFF8C5E, 0xFF8C5E}, // a variable the code names so (23/23)
    {0xFF8DCE, 0xFF8DCE}, // a variable the code names so (24/24)
    {0xFF8DCF, 0xFF8DCF}, // a variable the code names so (2/2)
    {0xFF8DD2, 0xFF8DD2}, // a variable the code names so (47/47)
    {0xFF8DDC, 0xFF8DDC}, // a variable the code names so (7/7)
    {0xFF8DDE, 0xFF8DDE}, // a variable the code names so (10/10)
    {0xFF8DEE, 0xFF8DEE}, // a variable the code names so (4/4)
    {0xFF8ECE, 0xFF8ECE}, // a variable the code names so (29/29)
    {0xFF8ED4, 0xFF8ED4}, // a variable the code names so (48/48)
    {0xFF8ED8, 0xFF8ED8}, // a variable the code names so (33/33)
    {0xFF8F90, 0xFF8F90}, // a variable the code names so (3/3)
    {0xFF954C, 0xFF954C}, // a variable the code names so (4/4)
    {0xFF9580, 0xFF9580}, // a variable the code names so (5/5)
    {0xFF97A2, 0xFF97A2}, // a variable the code names so (2/2)
    {0xFFA9A2, 0xFFA9A2}, // a variable the code names so (4/4)
    // places: end
};
inline constexpr auto kPlaces = std::to_array(kPlaceList);

// What Super Turbo has and Super Street Fighter II (games/ssf2, made from the same program) has not: the super combo
// gauge, the hidden characters (Akuma, the old versions), the four speeds of the Board page
inline constexpr bool kTurbo = true;

// The guest whose stages are this game's own, left out of its list of other games' stages (fight/all_guests.h): Super Turbo's: they are this game's own
inline constexpr const char *kGuestId = "ssf2t";

// The sound program's table of songs (src/music.cpp): the entry of song 0, four bytes a song (the count, 0x1FF, the word
// six bytes before)
inline constexpr uint32_t kSongTable = 0x9006, kSongAddresses = 0, kSongCount = 0x1FF, kSongEntry = 4;
// Songs of its own: the introduction and title, player select, the final fight (and its faster version, one on)
inline constexpr uint16_t kTuneTitle = 0xD4, kTuneChoose = 0xD3, kTuneFinal = 0xD5, kTuneBonus = 0; // (no bonus stages)

// The music's names: Super Turbo's list (src/music.cpp) with the songs above; a game with a list of its own gives it here
inline std::vector<cps2recomp::Song> Songs() {
    return {};
}

// The characters' colour sets (src/colours.cpp): their names, in the game's order; five palettes in each, for every
// character; the program file they are in and the part of it that must be the game's; whose set it is
// (custom colours and the colour editor: src/colours.cpp)
inline constexpr bool kColours = true;
// A character's set of colours: where its first palette is in the ROM (the data view) and how many palettes it has, from
// the table at 0x0BFAF2 (a word a character, to its list of a word a set, to the set: its count, then its palettes); and the
// palettes the board shows a player's in (0BFA78 copies them: player 1's from set 1, player 2's from set 10)
inline uint32_t ColourSet(int who, int set, int &count) {
    constexpr uint32_t kTable = 0x0BFAF2;
    const auto word = [](uint32_t at) { return static_cast<uint32_t>((cps2recomp::Program(at)[0] << 8) | cps2recomp::Program(at)[1]); };
    const uint32_t list = kTable + word(kTable + static_cast<uint32_t>(who) * 2);
    const uint32_t first = list + word(list + static_cast<uint32_t>(set) * 2);
    count = static_cast<int>(word(first));
    return first + 2;
}
inline uint32_t ColourShown(int player, int, int) {
    return player ? 0x900200 : 0x900020;
}
// Every place of the characters' colours (custom colours put the player's over them)
inline constexpr uint32_t kColourRanges[][2] = {{0x0BFB2C, 0x0C6320}}; // (every set, Akuma's last)

inline constexpr const char *kColourSetNames[] = {"LP", "MP", "HP", "LK", "MK", "HK", "Start", "Held", "OldP", "OldK"};
inline constexpr int kPalettesInSet = 5;
inline constexpr int (*kPalettesOf)(int) = nullptr;
inline constexpr const char *kColourFile = "sfxu.04a";
inline constexpr uint32_t kColourFileAt = 0x080000, kColourFileSize = 0x80000, kColourFileSameFrom = 0x080000, kColourFileSameTo = 0x090000;
inline constexpr const char *kColourFileWhose = "Super Street Fighter II Turbo's, USA 940223";
inline constexpr const char *kColourFeatureWords =
    "Characters in the colours of the files in the \"palettes\" folder in the game's data folder: a sfxj.04a changed with "
    "PalMod, and text files, one a character (Cammy.txt), which go before it. With no files the game's own colours. They are "
    "taken when a player is coloured: at the next round.";
inline constexpr const char *kColourHelp =
    "# To change them, copy this file to the palettes folder and change the colours there. Each set is\n"
    "# chosen by the button that chose the character ([LP] to [HK]), Start, a button held ([Held]) or the\n"
    "# old version's code ([OldP], [OldK]), and has five lines of 16 colours; the character is drawn in\n"
    "# them. The 16th colour of a line is never seen. A colour is #RRGGBB or #RGB, rounded to the board's\n"
    "# 16 levels of each; - keeps the game's. Sets and lines that are left out keep the game's colours.\n";

// --- What differs between the games built from these sources (src/ssf2t.h names each) ---

// The players' records: how far apart, and the bytes after the part all the games lay out alike (to +1FF). Found in
// Super Turbo by RAM dumps and its code (src/ssf2t.h says how each); a game without one has 0 (and the sources leave it)
inline constexpr uint32_t kPlayerSize = 0x400;
inline constexpr uint32_t kChosen = 0x284, kSide = 0x381, kPerson = 0x38E, kTagged = 0x390, kCharacter = 0x391,
                          kButtonsNow = 0x392, kButtonsBefore = 0x394, kOpponent = 0x39E, kOpponentCharacter = 0x3A2,
                          kColourChoice = 0x3B1;
// (whether a player's record has a choice of colours, kColourChoice: it has)
inline constexpr bool kOtherColours = true;
// A stage chosen at the character select by the game itself, apart from the stage word (modes.cpp, PutStage): none here
inline constexpr uint32_t kStagePick = 0;
// ... and what only some have: the second thing thrown (+2AE), being seen from where the other player is (+1F5), not
// kept inside the picture (+19D), and the part of the record a round's start clears (to +380)
inline constexpr uint32_t kThrownToo = 0x2AE, kSeenAsOther = 0x1F5, kNotKeptIn = 0x19D, kClearedTo = 0x380;
// The computer's plan for the character, a long the computer's set-up writes (its sign of having been set up); 0:
// none kept in the record (the set-up's +273, 2, is the sign then)
inline constexpr uint32_t kPlanTable = 0x1E0;

// The box tables' kinds (src/ssf2t.h's kTable...: head +0, body +2, legs +4 in every game): an attack's and the pushing
// box's places in the tables, and the bytes of an attack box (Super Turbo's hit test, 0BF534 and 0BF588)
inline constexpr uint32_t kTableAttack = 0x6, kTablePush = 0x8, kAttackBoxSize = 0x10;

// The guard decision as a hit lands (src/guard.cpp): Super Turbo's: a jump table of 38 words by the attack's +0B, at
// 0BEED8 (src/ssf2t.h). Super Turbo's kind of it goes by the attack's +0B through the table's routines (the bytes of
// the table: kGuardTypeBytes, 0 for none); the classic games' by the attack's +07 through a row of bytes for each
// guarding pose (kGuardRows: where the rows' table is, 0 for none)
inline constexpr uint32_t kGuardTypeBytes = 0x4C, kGuardRows = 0;

// The game's loop with no coin in (src/ssf2t.h): the introduction and the title's step, the title's step under it, the
// demonstration fight's, the loop's end, the frame the board's start is over by, and the step the board's start ends in
inline constexpr uint16_t kIntro = 0x02, kTitleStep = 0x16, kDemo = 0x0E, kLoopEnd = 0x18, kBooted = 0x10;
inline constexpr int kBootFrames = 810;

// The characters and the stages (stage n is character n's)
inline constexpr int kCharacters = 16, kStages = 16;
inline constexpr const char *kCharacterNames[kCharacters] = {"Ryu",     "E. Honda", "Blanka", "Guile",  "Ken",      "Chun-Li",
                                                             "Zangief", "Dhalsim",  "M. Bison", "Sagat", "Balrog",  "Vega",
                                                             "Cammy",   "T. Hawk",  "Fei Long", "Dee Jay"};
inline constexpr const char *kStageNames[kStages] = {
    "Ryu's (the castle)",        "E. Honda's (the bathhouse)", "Blanka's (the river)",       "Guile's (the air base)",
    "Ken's (the harbour)",       "Chun-Li's (the market)",     "Zangief's (the factory)",    "Dhalsim's (the palace)",
    "M. Bison's (the temple)",   "Sagat's (the Buddha)",       "Balrog's (Las Vegas)",       "Vega's (the cage)",
    "Cammy's (the castle ruins)", "T. Hawk's (Mexico)",             "Fei Long's (the garden)",    "Dee Jay's (the beach)"};
// Each stage's tune (CPS2RECOMP_SOUNDTRACK_LOG over a fight on each), and the versus screen's
inline constexpr uint16_t kStageTunes[kStages] = {0x02, 0x03, 0x05, 0x07, 0x01, 0x04, 0x06, 0x08,
                                                  0x0C, 0x0B, 0x09, 0x0A, 0x0E, 0x0F, 0x0D, 0x10};
inline constexpr uint16_t kTuneVersus = 0x35;
// The sound queue's requests: sixteen bytes each, the ring 0x1000 (FF05 the music stopped)
inline constexpr uint16_t kSoundEntry = 0x10, kSoundQueueMask = 0xFF0, kTuneOff = 0xFF05;

// Every word holding the camera's place across (the first the camera's own)
inline constexpr uint32_t kCameraCopies[] = {0xFF8ED4, 0xFF8FEA, 0xFF8FEC, 0xFF8FEE, 0xFF8FF0};

// (none: this game's row scroll buffer is not moved in two steps; src/row_scroll.cpp)
inline constexpr uint32_t kRowScrollStep = 0, kBlankInterrupt = 0;
// One frame less (src/early_picture.cpp): the vertical blank's frame service, a watch (game.cfg's watches), not a
// hook: the game's blocks are the same with it
inline constexpr uint32_t kEarlyFrameService = 0x001A6C;
// ... the screen's flip byte the frame service turns the stars with (bit 7); the kept split's place (Dee Jay's stage's
// raster split, 0: none); and on a CPS-1, the object base the vertical blank hands to the video (0: a CPS-2's bank)
inline constexpr uint32_t kEarlyFlipScreen = 0xFF8095;
inline constexpr uint32_t kEarlySplitShift = 0xFF8FF4;
inline constexpr uint32_t kEarlyListBase = 0;
// ... and where a CPS-1's sprite pass has finished its list (none: the board keeps a CPS-2's waiting bank from being written)
inline constexpr uint32_t kEarlyListEnd = 0;
// ... and how many bytes above Super Turbo's the cameras (FF8032) and the kept scroll values (FF805C) sit in this program
inline constexpr uint32_t kEarlyShift = 0;

// Dhalsim's stage's elephants (src/elephants.cpp): where an elephant asks for its trumpet, after the random draw and the
// registers put by (jsr 007D24's), and past the request, where they are taken back (jsr 007D3A's)
inline constexpr uint32_t kElephantSound1 = 0x02AE50, kElephantSound2 = 0, kElephantSoundSkip = 0x02AE7A;

// The routines that have an object drawn only while it is near the board's picture (Super Turbo's 003036, 00306E and
// 0030A6, and a fourth of the World Warrior's line: 0 where a game has none): where each tests the object's place
// across, and where they all go on to have it drawn. src/widescreen.cpp widens them.
inline constexpr uint32_t kNearPicture1 = 0x003046, kNearPicture2 = 0x00307E, kNearPicture3 = 0x0030B4, kNearPicture4 = 0;
inline constexpr uint32_t kNearPictureDrawn = 0x0030D4;

// Free play: the game's own coin mode for it (src/coins.cpp), or a DIP switch's bit (bank, bit) on a board that has one
inline constexpr bool kFreePlayDip = false;
inline constexpr int kFreePlayBank = 0, kFreePlayBit = 0;
// The Board page is in the sources (src/board.cpp), not game.cfg's DIP switches
inline constexpr bool kBoardInSources = true;

// Objects by what they are (src/ssf2t.h): 01-05 player 1's and 10-14 player 2's (the character and what it throws:
// 0BFA78 copies its five palettes there), 0A the shadows, 0E the sparks of hits, 0B and 1A-1F the stage's own pieces,
// the rest the panel. Found by hiding each colour set in turn in fights on every stage.
inline bool IsFighter(uint16_t attributes) {
    const unsigned set = attributes & 0x1F;
    return (set >= 0x01 && set <= 0x05) || (set >= 0x10 && set <= 0x14);
}
inline bool IsStagePiece(uint16_t attributes) {
    const unsigned set = attributes & 0x1F;
    return set == 0x0B || set >= 0x1A;
}
inline constexpr unsigned kShadowSet = 0x0A, kSparkSet = 0x0E;
inline constexpr uint32_t kPlayerSets[2] = {0x3Eu, 0x1Fu << 16};

// The wide picture (games/ssf2t/src/widescreen.cpp): walls behind that go slower than the floor and end in it: the
// places across of their scroll screens with the camera at the board's two ends. Ryu's castle's roof (scroll screen 3) and
// Balrog's casino (1 and 3)
#define SSF2T_FAMILY_FAR_PLANES {{0, {{0, 0}, {0, 0}, {354, 472}}}, {10, {{341, 511}, {0, 0}, {341, 511}}}}
// ... and walls in the floor's own screen, slowed by its row scroll, the foot of Ryu's castle's roof and the casino's: the stage, the
// table's row where the floor starts, the wall's two places
#define SSF2T_FAMILY_FAR_ROWS {{0, 0x3C0, {344, 502}}, {10, 0x3C0, {355, 470}}}
// ... and the objects that belong to these walls (stage, tiles, palette, scroll screen from 0): the caps on the castle's wall,
// the words on the casino's sign
#define SSF2T_FAMILY_FAR_OBJECTS {{0, 0x8605, 0x8605, 0x1D, 2}, {10, 0xE840, 0xE8FF, 0x1A, 2}}
// ... and where only a few columns are missing the camera stops a little further in: Blanka's hut, T. Hawk's Mexico
#define SSF2T_FAMILY_ENDS {{2, {0, 4}}, {13, {0, 10}}}

} // namespace ssf2t::family
