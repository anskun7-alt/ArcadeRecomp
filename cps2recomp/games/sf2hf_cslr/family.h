// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy
//
// Street Fighter II': Hyper Fighting as one of the games built from Super Street Fighter II Turbo's sources
// (games/ssf2t/src; places.h there): where the places those sources name are in this game, and what is this game's
// own. Hyper Fighting is Champion Edition's program changed (tools/portmap.py places 92% of its instructions here), and
// its places were carried from Champion Edition's family.h through that map; its memory is Champion Edition's.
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
    // places: begin (from Champion Edition's list through tools/portmap.py's map of the two programs; checked by hand)
    {0x002EE2, 0x0040EC}, // Champion Edition's 0022D8, placed by portmap (an instruction) by hand
    {0x002F50, 0x00415A}, // Champion Edition's 002346, placed by portmap (an instruction) by hand
    {0x0043F4, 0x007026}, // Champion Edition's 003224, placed by portmap (an instruction) by hand
    {0x004634, 0x00719E}, // the throw test where its ways in meet (move.b 0x281(a6),...; tst.b 0x191(a6)) (the court) by hand
    {0x0047D0, 0x0072D4}, // the throw test's no (moveq #0,d0; rts) (the court) by hand
    {0x00490A, 0x007652}, // Champion Edition's 003810, placed by portmap (an instruction) by hand
    {0x0049B0, 0x007354}, // Champion Edition's 003512, placed by portmap (an instruction) by hand
    {0x004A58, 0x0073EE}, // Champion Edition's 0035AC, placed by portmap (an instruction) by hand
    {0x004BDA, 0x000000}, // none: a classic throw's damage has no random part by hand
    {0x004BDC, 0x000000}, // none: a classic throw's damage has no random part by hand
    {0x004F36, 0x0076AE}, // a throw's stun about to be added, its random part drawn by hand
    {0x00502A, 0x00778E}, // Champion Edition's 00394C, placed by portmap (named so) by hand
    {0x008FFC, 0x000000}, // none: the Board page is the DIP switches (game.cfg) by hand
    {0x00D69C, 0x0B99D0}, // Champion Edition's 00796A, placed by portmap (an instruction) by hand
    {0x00D714, 0x0B9A48}, // Champion Edition's 0079E2, placed by portmap (an instruction) by hand
    {0x00E316, 0x0BA3FA}, // the select opens: who has just joined is asked (addq.b #2; tst.b of the byte below) by hand
    {0x00E93A, 0x000000}, // none: no hidden characters to choose (choosing.cpp) by hand
    {0x00EA5C, 0x000000}, // none: as above by hand
    {0x00FCE2, 0x0BB33E}, // Champion Edition's 0092DE, placed by portmap (an instruction) by hand
    {0x00FCE6, 0x0BB342}, // Champion Edition's 0092E2, placed by portmap (an instruction) by hand
    {0x00FD62, 0x0BB3E2}, // Champion Edition's 009382, placed by portmap (an instruction) by hand
    {0x00FD66, 0x0BB3E6}, // Champion Edition's 009386, placed by portmap (an instruction) by hand
    {0x00FDEE, 0x0BB492}, // Champion Edition's 009432, placed by portmap (an instruction) by hand
    {0x00FE0C, 0x0BB4A4}, // Champion Edition's 009444, placed by portmap (an instruction) by hand
    {0x00FE74, 0x0BB506}, // Champion Edition's 0094A6, placed by portmap (an instruction) by hand
    {0x0102F2, 0x004E40}, // Champion Edition's 009A2A, placed by portmap (an instruction) by hand
    {0x0104B2, 0x000000}, // none: the panel has no faces by hand
    {0x078030, 0x081178}, // Champion Edition's 0379F0, placed by portmap (an instruction) by hand
    {0x07804A, 0x0811A6}, // Champion Edition's 037A1E, placed by portmap (an instruction) by hand
    {0x078052, 0x0811AE}, // Champion Edition's 037A26, placed by portmap (an instruction) by hand
    {0x078270, 0x013A32}, // Champion Edition's 037CC2, placed by portmap (an instruction) by hand
    {0x0782D4, 0x013A84}, // Champion Edition's 037D14, placed by portmap (an instruction) by hand
    {0x07AC78, 0x015992}, // the hit looked for at the end of the step (cmpi.b #2,2(a6); tst.b 0x49(a6)) (the court) by hand
    {0x07BB82, 0x081952}, // Champion Edition's 03A5A8, placed by portmap (an instruction) by hand
    {0x07BC12, 0x0819C0}, // Champion Edition's 03A612, placed by portmap (an instruction) by hand
    {0x07D6F4, 0x0832B8}, // Champion Edition's 03BD90, placed by portmap (an instruction) by hand
    {0x07E274, 0x083D18}, // the computer's throw test (tst.b 0x191(a6) after its jsr) (the court) by hand
    {0x07E36A, 0x083DF2}, // its no (moveq #0,d0; rts) (the court) by hand
    {0x07E36E, 0x083DF6}, // Champion Edition's 03C714, placed by portmap (an instruction) by hand
    {0x07F1C6, 0x0F00F2}, // the Remix's own stun table (30, 34, 35: Super Turbo's), read at 0F00D4 by hand
    {0x07F1EA, 0x084A0C}, // a hit's stun about to be added, its random part drawn by hand
    {0x090F6A, 0x045720}, // Vega's jump to the wall (the same code, found by its instructions) by hand
    {0x0A3472, 0x000000}, // none: Vega's jump to the wall has one copy (090F6A's) by hand
    {0x0B3156, 0x000000}, // none: as above by hand
    {0x0BE646, 0x09C37A}, // Champion Edition's 09502A, placed by portmap (an instruction) by hand
    {0x0BE678, 0x09C392}, // Champion Edition's 095042, placed by portmap (an instruction) by hand
    {0x0BEBA6, 0x09C536}, // Champion Edition's 0951D2, placed by portmap (an instruction) by hand
    {0x0BEBDA, 0x09C558}, // Champion Edition's 0951E6, placed by portmap (an instruction) by hand
    {0x0BEE72, 0x09C8E6}, // moveq #1,d6 after a hit's random part is added (0BEE40's code alike) by hand
    {0x0BEE74, 0x09C8E8}, // mulu d6,d5 after it, where both ways meet by hand
    {0x0BEED8, 0x000000}, // none: the classic guard decision goes by a table of rows (family.h, kGuardRows) by hand
    {0x0BEF66, 0x000000}, // none: the classic guard decision goes by a table of rows (family.h, kGuardRows) by hand
    {0x0BEF7C, 0x000000}, // none: the classic guard decision goes by a table of rows (family.h, kGuardRows) by hand
    {0x0BEF82, 0x000000}, // none: the classic guard decision goes by a table of rows (family.h, kGuardRows) by hand
    {0x0BEF88, 0x000000}, // none: the classic guard decision goes by a table of rows (family.h, kGuardRows) by hand
    {0x0BEF8A, 0x000000}, // none: the classic guard decision goes by a table of rows (family.h, kGuardRows) by hand
    {0x0BF662, 0x09D5DC}, // the players pushed apart (its clr.w; lea of player 1) (the court) by hand
    {0x0CC4E4, 0x0A516A}, // Champion Edition's 09C77C, placed by portmap (an instruction) by hand
    {0x0CC630, 0x0A526E}, // Champion Edition's 09C880, placed by portmap (an instruction) by hand
    {0x0CCC5C, 0x0A57B0}, // Champion Edition's 09CDC2, placed by portmap (an instruction) by hand
    {0x100000, 0x100000}, // Champion Edition's 100000, placed by portmap (named so) by hand
    {0x24EAE8, 0x0C68B8}, // Champion Edition's 0C6698, placed by portmap (named so) by hand
    {0xFF0A7A, 0xFF8022}, // Champion Edition's FF8022, placed by portmap (named so) by hand
    {0xFF0A7E, 0xFF819E}, // Champion Edition's FF819E, placed by portmap (named so) by hand
    {0xFF8004, 0xFF8004}, // Champion Edition's FF8004, placed by portmap (named so) by hand
    {0xFF8008, 0xFF8008}, // Champion Edition's FF8008, placed by portmap (named so) by hand
    {0xFF800C, 0xFF800C}, // Champion Edition's FF800C, placed by portmap (named so) by hand
    {0xFF8086, 0xFF807A}, // Champion Edition's FF807A, placed by portmap (named so) by hand
    {0xFF808A, 0xFF807E}, // Champion Edition's FF807E, placed by portmap (named so) by hand
    {0xFF82AE, 0xFF82A2}, // Champion Edition's FF82A2 here (the same bytes found, or the same variable) by hand
    {0xFF82B6, 0xFF82AA}, // Champion Edition's FF82AA here (the same bytes found, or the same variable) by hand
    {0xFF82D0, 0xFF82C0}, // Champion Edition's FF82C0, placed by portmap (named so) by hand
    {0xFF82D3, 0xFF82C3}, // Champion Edition's FF82C3 here (the same bytes found, or the same variable) by hand
    {0xFF82DA, 0xFF82CA}, // Champion Edition's FF82CA, placed by portmap (named so) by hand
    {0xFF82DD, 0x000000}, // none: demo sound is a DIP switch by hand
    {0xFF82DF, 0xFF82CF}, // Champion Edition's FF82CF, placed by portmap (named so) by hand
    {0xFF82E9, 0xFF82D9}, // Champion Edition's FF82D9, placed by portmap (named so) by hand
    {0xFF82F0, 0xFF82E0}, // Champion Edition's FF82E0, placed by portmap (named so) by hand
    {0xFF8342, 0x000000}, // none: the coins are DIP switches by hand
    {0xFF83A9, 0x000000}, // none: no speeds by hand
    {0xFF844E, 0xFF83BE}, // Champion Edition's FF83BE, placed by portmap (named so) by hand
    {0xFF8C4E, 0xFF89BE}, // Champion Edition's FF89BE, placed by portmap (named so) by hand
    {0xFF8C54, 0xFF89C4}, // Champion Edition's FF89C4, placed by portmap (named so) by hand
    {0xFF8C56, 0xFF89C6}, // Champion Edition's FF89C6, placed by portmap (named so) by hand
    {0xFF8C58, 0xFF89C8}, // Champion Edition's FF89C8, placed by portmap (named so) by hand
    {0xFF8C5A, 0xFF89CA}, // Champion Edition's FF89CA, placed by portmap (named so) by hand
    {0xFF8C5E, 0xFF89CE}, // who has just joined, a bit a player (the select's start reads it) by hand
    {0xFF8DCE, 0xFF8ABE}, // Champion Edition's FF8ABE, placed by portmap (named so) by hand
    {0xFF8DCF, 0xFF8ABF}, // Champion Edition's FF8ABF, placed by portmap (named so) by hand
    {0xFF8DD2, 0xFF8AC2}, // Champion Edition's FF8AC2, placed by portmap (named so) by hand
    {0xFF8DDC, 0xFF8ACC}, // Champion Edition's FF8ACC, placed by portmap (named so) by hand
    {0xFF8DDE, 0xFF8ACE}, // Champion Edition's FF8ACE, placed by portmap (named so) by hand
    {0xFF8DEE, 0x000000}, // none: no first attack (the court) by hand
    {0xFF8ECE, 0xFF8BBE}, // Champion Edition's FF8BBE, placed by portmap (named so) by hand
    {0xFF8ED4, 0xFF8BC4}, // Champion Edition's FF8BC4, placed by portmap (named so) by hand
    {0xFF8ED8, 0xFF8BC8}, // Champion Edition's FF8BC8, placed by portmap (named so) by hand
    {0xFF8F90, 0x000000}, // none: the camera up has no flag of its own by hand
    {0xFF954C, 0xFF914C}, // Champion Edition's FF914C, placed by portmap (named so) by hand
    {0xFF9580, 0xFF9168}, // Champion Edition's FF9168, placed by portmap (named so) by hand
    {0xFF97A2, 0xFF9376}, // Champion Edition's FF9376, placed by portmap (named so) by hand
    {0xFFA9A2, 0xFFA576}, // Champion Edition's FFA576, placed by portmap (named so) by hand
    // places: end
};
inline constexpr auto kPlaces = std::to_array(kPlaceList);

// What Super Turbo has and this game has not: the super combo gauge, the hidden characters, the speeds, a fighter's reach
inline constexpr bool kTurbo = false;

// The guest whose stages are this game's own, left out of its list of other games' stages (fight/all_guests.h): Hyper Fighting's: they are this game's own
inline constexpr const char *kGuestId = "sf2hf";

// The sound program (the classic board's, on its Z80 with the YM2151 and the OKI): its table of songs is at 1106, two
// bytes a song (the place in the ROM, high byte first: 01EC and 002D read it so), 0x8E of them (the byte at 1100); a song
// whose data starts with 0 is music (01FA: the others are effects, by priority, and the OKI's samples, bit 7)
inline constexpr uint32_t kSongTable = 0x1106, kSongAddresses = 0, kSongCount = 0x8E, kSongEntry = 2;
inline constexpr uint16_t kTuneTitle = 0, kTuneChoose = 0x0E, kTuneFinal = 0, kTuneBonus = 0;
// The music's names (CPS2RECOMP_SOUNDTRACK_LOG over attract mode with its sound and the smoke movie's ladder, pictures
// where each starts): each stage's tune (the table at 0063BE) and its faster version once a fighter's health is low (79
// on, by stage), and the tunes between the fights
inline std::vector<cps2recomp::Song> Songs() {
    return {
        {0x01, "ryu", "Ryu's stage"},           {0x02, "honda", "E. Honda's stage"},
        {0x03, "blanka", "Blanka's stage"},     {0x05, "guile", "Guile's stage"},
        {0x04, "ken", "Ken's stage"},           {0x06, "chunli", "Chun-Li's stage"},
        {0x07, "zangief", "Zangief's stage"},   {0x08, "dhalsim", "Dhalsim's stage"},
        {0x0C, "bison", "M. Bison's stage"},    {0x0B, "sagat", "Sagat's stage"},
        {0x09, "balrog", "Balrog's stage"},     {0x0A, "vega", "Vega's stage"},
        {0x79, "ryu_later", "Ryu's stage, faster (a fighter's health low)"},
        {0x7A, "honda_later", "E. Honda's stage, faster (a fighter's health low)"},
        {0x7B, "blanka_later", "Blanka's stage, faster (a fighter's health low)"},
        {0x7C, "guile_later", "Guile's stage, faster (a fighter's health low)"},
        {0x7D, "ken_later", "Ken's stage, faster (a fighter's health low)"},
        {0x7E, "chunli_later", "Chun-Li's stage, faster (a fighter's health low)"},
        {0x7F, "zangief_later", "Zangief's stage, faster (a fighter's health low)"},
        {0x80, "dhalsim_later", "Dhalsim's stage, faster (a fighter's health low)"},
        {0x84, "bison_later", "M. Bison's stage, faster (a fighter's health low)"},
        {0x81, "balrog_later", "Balrog's stage, faster (a fighter's health low)"},
        {0x82, "vega_later", "Vega's stage, faster (a fighter's health low)"},
        {0x83, "sagat_later", "Sagat's stage, faster (a fighter's health low)"},
        {0x16, "title", "The introduction and the title", true},
        {0x0E, "player_select", "Player select"},
        {0x0F, "versus", "Versus screen", true},
        {0x10, "winner", "A match won", true},
        {0x0D, "bonus", "A bonus stage"},
    };
}

// The characters' colours: two sets each, one palette a set. The normal colours are the common block of object
// palettes the game copies to the board as a round is set up (0ADA80, as Champion Edition's 0A4268 at 001B66: set n+1 is character n's), and the other
// colours, for the same character twice, a table by character (09E676, Champion Edition's 096804: a word a character, to a count and its
// palettes), copied over the next set (a fighter is drawn in set character + 1 + its colours byte: object dumps of
// E. Honda against E. Honda, 2 and 3, set 3 the palette at 096858). PalMod's file for the game is the second program file.
inline constexpr bool kColours = true;
inline constexpr const char *kColourSetNames[] = {"Normal", "Other"};
inline constexpr int kPalettesInSet = 1;
inline constexpr int (*kPalettesOf)(int) = nullptr;
inline uint32_t ColourSet(int who, int set, int &count) {
    count = 1;
    if (set == 0) {
        return 0x0ADA80 + static_cast<uint32_t>(who + 1) * 0x20;
    }
    constexpr uint32_t kOther = 0x09E676;
    const auto word = [](uint32_t at) { return static_cast<uint32_t>((cps2recomp::Program(at)[0] << 8) | cps2recomp::Program(at)[1]); };
    const uint32_t first = kOther + word(kOther + static_cast<uint32_t>(who) * 2);
    count = static_cast<int>(word(first));
    return first + 2;
}
inline uint32_t ColourShown(int, int who, int choice) {
    return 0x900000 + static_cast<uint32_t>(who + 1 + (choice ? 1 : 0)) * 0x20;
}
inline constexpr uint32_t kColourRanges[][2] = {{0x0ADAA0, 0x0ADC20}, {0x09E6A6, 0x09E95E}};
inline constexpr const char *kColourFile = "s2te_22.7f";
inline constexpr uint32_t kColourFileAt = 0x080000, kColourFileSize = 0x80000, kColourFileSameFrom = 0x080000, kColourFileSameTo = 0x090000;
inline constexpr const char *kColourFileWhose = "Hyper Fighting's, World 921209";
inline constexpr const char *kColourFeatureWords =
    "Characters in the colours of the files in the \"palettes\" folder in the game's data folder: a s2te_22.7f changed "
    "with PalMod, and text files, one a character (Ryu.txt), which go before it. With no files the game's own colours. "
    "They are taken when the colours are next copied to the board: at the next round.";
inline constexpr const char *kColourHelp =
    "# To change them, copy this file to the palettes folder and change the colours there. [Normal] is the\n"
    "# character's own, [Other] its colours when both players have chosen it; each has one line of 16\n"
    "# colours. The 16th colour of a line is never seen. A colour is #RRGGBB or #RGB, rounded to the board's\n"
    "# 16 levels of each; - keeps the game's. Sets and lines that are left out keep the game's colours.\n";

// --- What differs between the games built from these sources ---

// The players' records, 0x300 apart from FF83BE (the low part laid out as Super Turbo's: every offset to +1FF the
// sources use compared over the instructions portmap paired); the bytes after it are Super Turbo's 0x100 lower but the
// colours (+2B4: 0 or 1, the other colours for the same character twice, 00865E/00868A) and "has chosen" (+2B5, set at
// 0085E6 when a button chose)
inline constexpr uint32_t kPlayerSize = 0x300;
inline constexpr uint32_t kChosen = 0x2B5, kSide = 0x281, kPerson = 0x28E, kTagged = 0x290, kCharacter = 0x291,
                          kButtonsNow = 0x292, kButtonsBefore = 0x294, kOpponent = 0x29E, kOpponentCharacter = 0x2A2,
                          kColourChoice = 0x2B4;
// (whether a player's record has a choice of colours, kColourChoice: it has)
inline constexpr bool kOtherColours = true;
// A stage chosen at the character select by the game itself, apart from the stage word (modes.cpp, PutStage): the CSL
// patch's. A button pressed on a character's portrait keeps that character's stage + 1 here (0FF500, from 0BA5F6), and
// as the match is set up its code writes it into the stage word (0FF180, from 0B9A94; 0FF5A0, from 0BA708), after the
// match's first step (0B9A48) and before the stage is built (6394)
inline constexpr uint32_t kStagePick = 0xFF7F80;
// None of these here: one thing thrown at a time, no being seen from the other player, keeping in always (003224 has
// no tests first); a round's start clears the records to +280 (0028C2, 0xA0 longs each)
inline constexpr uint32_t kThrownToo = 0, kSeenAsOther = 0, kNotKeptIn = 0, kClearedTo = 0x280;
// The computer's plan for the character, a long the computer's set-up writes (its sign of having been set up); 0:
// none kept in the record (the set-up's +273, 2, is the sign then)
inline constexpr uint32_t kPlanTable = 0x1E0;

// The box tables' kinds (src/ssf2t.h's kTable...: head +0, body +2, legs +4 in every game): an attack's and the pushing
// box's places in the tables, and the bytes of an attack box (Hyper Fighting's hit test (09D498, 09D502): an attack's
// table at +8, twelve bytes a box, the pushing box's at +A)
inline constexpr uint32_t kTableAttack = 0x8, kTablePush = 0xA, kAttackBoxSize = 0x0C;

// The guard decision as a hit lands (src/guard.cpp): a table of rows by the guarding pose, at 09C9EE (read at 09C99E).
// Super Turbo's kind of it goes by the attack's +0B through the table's routines (the bytes of the table:
// kGuardTypeBytes, 0 for none); the classic games' by the attack's +07 through a row of bytes for each guarding pose
// (kGuardRows: where the rows' table is, 0 for none)
inline constexpr uint32_t kGuardTypeBytes = 0, kGuardRows = 0x09C9EE;

// The loop with no coin in (--watch FF8000-FF8007, pictures every 250 frames): the board's start steps 2 to 10 and ends
// at frame 898 here (Champion Edition's steps, --watch FF8000); 2 the introduction and the title (the title from FF8004 = 8), 4 and 8 a fade, 0A the demonstration (the
// player select and a fight the computer plays for both), 0C to 12 the rankings, then 0 again
inline constexpr uint16_t kIntro = 0x02, kTitleStep = 0x08, kDemo = 0x0A, kLoopEnd = 0x14, kBooted = 0x10;
inline constexpr int kBootFrames = 905; // (its board's start ends at frame 898)

// The twelve characters (the stage word and the character byte: stage n is character n's)
inline constexpr int kCharacters = 12, kStages = 12;
inline constexpr const char *kCharacterNames[kCharacters] = {"Ryu",     "E. Honda", "Blanka",   "Guile", "Ken",    "Chun-Li",
                                                             "Zangief", "Dhalsim",  "M. Bison", "Sagat", "Balrog", "Vega"};
inline constexpr const char *kStageNames[kStages] = {
    "Ryu's (the castle)",      "E. Honda's (the bathhouse)", "Blanka's (the river)",    "Guile's (the air base)",
    "Ken's (the harbour)",     "Chun-Li's (the market)",     "Zangief's (the factory)", "Dhalsim's (the palace)",
    "M. Bison's (the temple)", "Sagat's (the Buddha)",       "Balrog's (Las Vegas)",    "Vega's (the cage)"};
// Each stage's tune: the game's own table by stage (0063BE, read at 0063B0 as a round's music is asked for)
inline constexpr uint16_t kStageTunes[kStages] = {0x01, 0x02, 0x03, 0x05, 0x04, 0x06, 0x07, 0x08, 0x0C, 0x0B, 0x09, 0x0A};
inline constexpr uint16_t kTuneVersus = 0x0F;
// The sound queue: a ring of 64 words at A5+19E, the word at A5+22 the place of the next (006342 puts one in; 006302
// gives the oldest to the sound board, its low byte the code at 800181); F0 everything stopped
inline constexpr uint16_t kSoundEntry = 2, kSoundQueueMask = 0x7E, kTuneOff = 0x00F0;

// The words holding the camera's place across (RAM dumps through a fight: the camera's own and one more)
inline constexpr uint32_t kCameraCopies[] = {0xFF8BC4, 0xFF8CE0};

// The row scroll's buffer moved on (src/row_scroll.cpp): the game's andi.b #$30,$FF802F, after the addi.b #$10 that leaves
// it 0x40 for one instruction; and the vertical blank's interrupt, which hands $FF802E to the board (800108)
inline constexpr uint32_t kRowScrollStep = 0x0A642E, kBlankInterrupt = 0x01D1E0;
// One frame less (src/early_picture.cpp): the vertical blank's interrupt, just after its first instruction (where
// row_scroll.cpp's hook is) and before its first write to the video's registers, a watch (game.cfg's watches)
inline constexpr uint32_t kEarlyFrameService = 0x01D1E6;
// ... the screen's flip byte the frame service turns the stars with (bit 7); the kept split's place (Dee Jay's stage's
// raster split, 0: none); and on a CPS-1, the object base the vertical blank hands to the video (0: a CPS-2's bank)
inline constexpr uint32_t kEarlyFlipScreen = 0xFF8089;
inline constexpr uint32_t kEarlySplitShift = 0;
inline constexpr uint32_t kEarlyListBase = 0xFF8026;
// ... and where a sprite pass has finished its list, before it names it (a watch too): run again before the vertical blank, it
// writes over the list it has named
inline constexpr uint32_t kEarlyListEnd = 0x050740;
// ... and how many bytes above Super Turbo's the cameras (FF8032) and the kept scroll values (FF805C) sit in this program
inline constexpr uint32_t kEarlyShift = 0;

// Dhalsim's stage's elephants (src/elephants.cpp): none to quiet, the patch has taken out their sound already (its rts at
// 01EDB4 and 01EDEA)
inline constexpr uint32_t kElephantSound1 = 0, kElephantSound2 = 0, kElephantSoundSkip = 0;

// The routines that have an object drawn only while it is near the board's picture (Super Turbo's 003036, 00306E and
// 0030A6, and a fourth of the World Warrior's line: 0 where a game has none): where each tests the object's place
// across, and where they all go on to have it drawn. src/widescreen.cpp widens them.
inline constexpr uint32_t kNearPicture1 = 0x004250, kNearPicture2 = 0x004288, kNearPicture3 = 0x0042BE, kNearPicture4 = 0x004308;
inline constexpr uint32_t kNearPictureDrawn = 0x0042DE;

// Free play is DIP switch C's bit 2 (on at 0), which the game reads into A5+2CF (00171A)
inline constexpr bool kFreePlayDip = true;
inline constexpr int kFreePlayBank = 2, kFreePlayBit = 2;
// The Board page is game.cfg's (the DIP switches)
inline constexpr bool kBoardInSources = false;

// Objects by what they are (object dumps through fights): 01 player 1, 02 player 2, 0A the shadows, 0C the bars, 0D the
// score, the clock and the round's words, 0B, 0E and 0F the sparks of hits and what is thrown, 1A-1F the stage's pieces
// (the fighters' sets are not only 01 and 02: a fighter's colours go by its place in the game's tables, and the Ball battle
// had 02, 04, 07, 08 and 10 for player 1 and 01 and 05 for player 2. So the panel is told by its own sets, 00 (empty
// entries), 0C and 0D, and everything below the stage's pieces that is not that is the fighters', their sparks and what
// they throw: widescreen moves those with the view, and the picture without the panel (Port::Framed) keeps them)
inline bool IsFighter(uint16_t attributes) {
    const unsigned set = attributes & 0x1F;
    return set != 0x00 && set != 0x0C && set != 0x0D && set < 0x1A;
}
inline bool IsStagePiece(uint16_t attributes) {
    return (attributes & 0x1F) >= 0x1A;
}
inline constexpr unsigned kShadowSet = 0x0A, kSparkSet = 0x0E;
inline constexpr uint32_t kPlayerSets[2] = {1u << 1, 1u << 2};

// The Remix stuns as Super Turbo does: 084A16 (Hyper Fighting's one limit, cmpi.w #$1F) is a jsr to 0F00C2, which
// takes the limit from the table at 0F00F2 by a byte of the player's (2FD) that steps by two each time the player is
// stunned (to 4 at most)
#define SSF2T_FAMILY_STUN_TIMES 0x2FD
#define SSF2T_FAMILY_OWN_SOURCES 1
void RegisterOwnSources();

// The Ball battle's court, each stage's side (games/ssf2t/src/widescreen.cpp; by kStage): the classic stages' planes
// end sooner than Super Turbo's on E. Honda's and M. Bison's (black past 128), the rest as Super Turbo's
#define SSF2T_FAMILY_COURT_SIDES {128, 128, 144, 192, 128, 128, 192, 192, 128, 160, 96, 192}
// ... but a CPS-1 places its objects across in 512 columns only (games/ssf2t/src/widescreen.cpp, kCourtMost): the
// court is the widescreen picture, 64 a side, on every stage, or the fighters went undrawn in its outer columns
#define SSF2T_FAMILY_COURT_MOST 64

// The wide picture: stages whose wall behind goes slower than the floor and ends in it (black down the right side): its
// places across with the camera at the board's two ends, by scroll screen (kStage; games/ssf2t/src/widescreen.cpp):
// E. Honda's bath house and Balrog's casino. The other ten are drawn on
#define SSF2T_FAMILY_FAR_PLANES {{1, {{334, 531}, {0, 0}, {344, 502}}}, {10, {{377, 404}, {0, 0}, {341, 511}}}}
// ... and one whose wall is the floor's own screen, slowed by its row scroll: the stage, the table's row where the floor
// starts, the wall's two places
#define SSF2T_FAMILY_FAR_ROWS {{10, 0x3C0, {355, 470}}}
// ... and where only a few columns are missing the camera stops a little further in: Honda's floor, Sagat's temple
#define SSF2T_FAMILY_ENDS {{1, {0, 20}}, {9, {0, 4}}}
// The stage whose sky (scroll 1) has blank tiles beside the board's picture as a round starts (Ryu's), and the blank
#define SSF2T_FAMILY_SKY_HOLES {0, 0x4020}

// The Ball battle's hit sounds (games/ssf2t/src/court.cpp): light, medium, hard, specials and supers as hard ones
// (queued as the training's dummy was hit by each button, against the strength the hit leaves at the victim's +4C)
#define SSF2T_FAMILY_HIT_SOUNDS {0x002B, 0x002C, 0x002A, 0x002A, 0x002A}

} // namespace ssf2t::family
