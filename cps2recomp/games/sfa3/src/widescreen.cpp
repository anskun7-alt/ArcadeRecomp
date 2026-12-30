// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy
//
// Street Fighter Alpha 3: widescreen, as the other Alpha games have it. A fight is shown 512 columns wide where the
// board shows 384 (16:9 for 4:3, the height and the size of everything as they were): more of the stage on each side.
// The fight is played in that picture too: the players can go to its edges, and the camera stops where its edges come
// to the stage's art's ends (64 nearer the middle at each end, and on most stages a little further in:
// fight/wide_ends.h). With the feature off none of that is there and the game is the board's. It is off in every
// preset: it changes how the game plays.
//
// With "Invisible walls" (widescreen_walls) as well, the fight is shown in the wide picture but played as on the board:
// nothing here touches the rules (the margin is 0), so the players are stopped where the board's picture ends and the
// camera goes as far as the board's does. Only the picture is wider, and near a stage's end the view is kept inside
// the stage, so the board's picture is then off the middle of the wide one.
//
// The rules the wide picture changes are written again here as readable C++ (rewrites: lift.h), each with the margin
// as a line in it: the camera's place across and up (its ends 64 nearer the middle; a mode's wanted place: battle.h; a
// fighter off the stage not followed), and keeping the players inside the picture (64 further out on each side; the
// ring out lets one over an end; a fighter of the tag style off the stage let out).
#include "alternative.h"
#include "battle.h"
#include "beside.h"
#include "court.h"
#include "sfa3.h"
#include "state.h"
#include "wide_behind.h"
#include "wide_ends.h"
#include "wide_near.h"
#include "wide_tests.h"
#include "wide_text.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace cps2recomp {

int BattleStage(); // fight/battle.cpp

bool TagIsOff(uint32_t player); // livetag.cpp

namespace {
    using namespace sfa3;

    constexpr int kWideSide = Video::kWideSide;
    // The camera's record (the stage's own scroll screen, FF8280), and in it: where it is to be (the picture's left
    // edge and bottom, before its shake), its shake, its ends
    constexpr uint32_t kCamera = 0xFF8280;
    constexpr uint32_t kCameraPlaceX = 0x20, kCameraPlaceY = 0x24, kCameraShakeX = 0x50, kCameraShakeY = 0x54;
    constexpr uint32_t kCameraEndTop = 0x40, kCameraEndBottom = 0x42, kCameraEndLeft = 0x44, kCameraEndRight = 0x46;
    constexpr uint32_t kCameraHeld = 0xFF214A; // byte (A5-5EB6): set, the camera stays where it is
    constexpr uint32_t kAtEdge = 0xAC;         // a player's: 1 at the picture's left edge, 2 at its right
    constexpr uint32_t kNotKeptIn = 0x2AF;     // a player's: set, it is not kept inside the picture
    // Routines the rewrites call
    constexpr uint32_t kOuterEdges = At(0x018654); // D0: the players' left edge, D1 their right (the camera follows these;
                                               // a player with +263 set is left out, 018700)
    constexpr uint32_t kHeights = At(0x01877C);    // D1: the higher player's height (D0 the lower)
    constexpr uint32_t kCameraOf = At(0x01BD5C);   // A3: the camera record of the object at A6 (by its +0E)
    constexpr uint16_t kPicture = 0x180;       // the board's picture across

    bool g_play = false;  // fights are played in the wide picture
    bool g_shown = false; // fights are shown in the wide picture (played in it, or played as on the board)
    int g_side = 0, g_shift = 0, g_cameraBefore = 0;

    // The court's (fight/court.h): the wide picture forced, the camera held in the stage's middle, and as much of the
    // stage to each side of the board's picture as all its planes are painted there (each stage's own, kStageNames'
    // order, the same both ways: measured from the court's picture at Video::kMaxSide with SFA3_NO_FILL, and kept
    // within the planes' ranges), so the court
    // is as wide as the stage is drawn. (Another game's stage is drawn by that game, to 64 a side.)
    // (the less of: where a plane's picture ends, unfilled, and half of each plane's range in kPlaneEnds, past which a
    // plane that is a map going round shows its picture again)
    constexpr int kCourtSides[kStages] = {64, 72, 64, 112, 80, 168, 64, 64, 64, 64, 160, 64, 64,
                                          64, 128, 64, 152, 128, 160, 64, 152, 88, 112, 160, 64, 128};
    int Side() {
        if (!court::On()) {
            return kWideSide;
        }
        if (const char *forced = getenv("SFA3_COURT_SIDE")) { // (for measuring a stage: its court at that side)
            return std::clamp(atoi(forced), 0, static_cast<int>(Video::kMaxSide));
        }
        const int stage = StageOfNumber(Ram16(kStage) / 2) - 1;
        return BattleStage() > kStages || stage < 0 || stage >= kStages ? kWideSide : kCourtSides[stage];
    }

    int Margin() {
        return g_play ? Side() : 0;
    }
    // How much further in than 64 the camera stops at each end of each stage (kStageNames' order), for the stage's own
    // plane (the 16-pixel scroll screen) and its floor: where the wide picture would show them past what the board
    // shows (their lines going slower than the camera). At most 36: the few lines of a perspective floor that would
    // need more, near its horizon, are left as they were. Measured by tools/stage_ends.sh (REACH=36:2).
    constexpr wide::Ends kEnds[kStages] = {
        {14, 14}, {14, 14}, {17, 17}, {32, 32}, {28, 35}, {0, 0}, {0, 0},   {0, 0},   {8, 8},   {7, 7},   {4, 4},   {18, 35}, {7, 7},
        {5, 5},   {0, 0},   {22, 22}, {15, 15}, {6, 6},   {4, 4}, {0, 0},   {6, 6},   {4, 3},   {17, 17}, {3, 3},   {33, 32}, {5, 5}};
    wide::Ends StageEnds() {
        const int stage = StageOfNumber(Ram16(kStage) / 2) - 1;
        return stage >= 0 && stage < kStages && !court::On() ? kEnds[stage] : wide::Ends{}; // (the court's sides are its own)
    }
    // How far short of the board's ends the camera stops, at each end, in the picture played in
    int LeftMargin() {
        return g_play ? Side() + StageEnds().left : 0;
    }
    int RightMargin() {
        return g_play ? Side() + StageEnds().right : 0;
    }

    // --- the camera ---

    // The players' edges the camera follows (018654), but with a fighter of the tag style off the stage left out: then
    // the other's own edges (as the game's 018750 and 018760 give one player's)
    void OuterEdges(M68K &c) {
        Call(c, kOuterEdges);
        for (int n = 0; n < 2; n++) {
            const uint32_t off = Player(n), on = Player(1 - n);
            if (TagIsOff(off) && !TagIsOff(on)) {
                const uint16_t x = Ram16(on + kX), half = Ram16(on + kHalfWidth);
                SetLow16(c.d[0], static_cast<uint16_t>(x - half));
                SetLow16(c.d[1], static_cast<uint16_t>(x + half));
            }
        }
    }
    void Heights(M68K &c) {
        Call(c, kHeights);
        for (int n = 0; n < 2; n++) {
            const uint32_t off = Player(n), on = Player(1 - n);
            if (TagIsOff(off) && !TagIsOff(on)) {
                SetLow16(c.d[0], Ram16(on + kY));
                SetLow16(c.d[1], Ram16(on + kY));
            }
        }
    }

    // The step's most: what is beyond it is cut to it, in D2 (an unsigned compare, as the game's `bls`)
    uint16_t Step(M68K &c, uint16_t by, uint16_t most) {
        if (by > most) {
            c.d[2] = most;
        } else {
            SetLow16(c.d[2], by);
        }
        return static_cast<uint16_t>(c.d[2]);
    }

    // 017F56: the camera's place across kept, with its shake
    void AcrossDone(M68K &c, uint32_t camera) {
        SetLow16(c.d[0], static_cast<uint16_t>(c.d[0] + Ram16(camera + kCameraShakeX)));
        SetRam16(camera + kCameraPlaceX, static_cast<uint16_t>(c.d[0]));
    }

    // 017E7E. The camera's place across: it follows the players' middle when they are far apart (C0 or more), and
    // otherwise moves only when one of them comes near the picture's edge; at most 5 a frame, and not past its ends (in
    // the wide picture, 64 nearer the middle). Then its shake.
    void CameraAcross(M68K &c) {
        const uint32_t camera = c.a[6] & 0xFFFFFF;
        if (Ram8(kCameraHeld)) {
            SetLow16(c.d[0], Ram16(camera + kCameraPlaceX));
            AcrossDone(c, camera);
            return;
        }
        OuterEdges(c);
        if (modes::CameraAt().x >= 0) {
            // (a mode wants the camera at a place of its own: it goes there, as far as its ends let it)
            const int end0 = Ram16(camera + kCameraEndLeft) + LeftMargin(), end1 = Ram16(camera + kCameraEndRight) - RightMargin();
            // (the court's: the stage's middle, its ends there or crossed)
            SetLow16(c.d[0], static_cast<uint16_t>(court::On() ? modes::CameraAt().x : std::clamp(modes::CameraAt().x, end0, end1)));
            SetLow16(c.d[2], 0);
            AcrossDone(c, camera);
            return;
        }
        const uint16_t left = static_cast<uint16_t>(c.d[0]), right = static_cast<uint16_t>(c.d[1]);
        const uint16_t place = Ram16(camera + kCameraPlaceX);
        int16_t by = 0;
        int way = 0; // 1 right, -1 left, 0 stays
        if (static_cast<uint16_t>(right - left) >= 0xC0) {
            // (far apart: their middle in the middle)
            by = static_cast<int16_t>(static_cast<uint16_t>(static_cast<uint16_t>(right + left) >> 1) - place - 0xC0);
            way = by < 0 ? -1 : 1;
        } else if ((by = static_cast<int16_t>(right - place - 0x120)) >= 0) {
            way = 1;
        } else if ((by = static_cast<int16_t>(left - place - 0x60)) <= 0) {
            way = -1;
        }
        SetLow16(c.d[2], static_cast<uint16_t>(by));
        if (way == 0) {
            SetLow16(c.d[0], place);
        } else if (way > 0) {
            const uint16_t moved = static_cast<uint16_t>(place + Step(c, static_cast<uint16_t>(by), 5));
            SetRam16(camera + kCameraPlaceX, moved);
            // (the right end: in the wide picture 64 nearer the middle, or more: kEnds)
            const uint16_t end = static_cast<uint16_t>(Ram16(camera + kCameraEndRight) - RightMargin());
            SetLow16(c.d[0], static_cast<int16_t>(end) <= static_cast<int16_t>(moved) ? end : moved);
        } else {
            const uint16_t moved = static_cast<uint16_t>(place - Step(c, static_cast<uint16_t>(-by), 5));
            SetRam16(camera + kCameraPlaceX, moved);
            const uint16_t end = static_cast<uint16_t>(Ram16(camera + kCameraEndLeft) + LeftMargin());
            SetLow16(c.d[0], static_cast<int16_t>(end) >= static_cast<int16_t>(moved) ? end : moved);
        }
        AcrossDone(c, camera);
    }

    // 017F60: the camera's place up kept, with its shake
    void UpDone(M68K &c, uint32_t camera) {
        SetLow16(c.d[0], static_cast<uint16_t>(c.d[0] + Ram16(camera + kCameraShakeY)));
        SetRam16(camera + kCameraPlaceY, static_cast<uint16_t>(c.d[0]));
    }

    // 017EFC. The camera's place up and down: it follows the higher player when that one is more than 96 above its
    // bottom (or below), at most 1 a frame, and not past its ends; then its shake. (A mode can want it at a place of its
    // own.)
    void CameraUp(M68K &c) {
        const uint32_t camera = c.a[6] & 0xFFFFFF;
        if (Ram8(kCameraHeld)) {
            SetLow16(c.d[0], Ram16(camera + kCameraPlaceY));
            UpDone(c, camera);
            return;
        }
        Heights(c);
        if (modes::CameraAt().y >= 0) {
            const CameraWanted &wanted = modes::CameraAt();
            SetLow16(c.d[0], static_cast<uint16_t>(wanted.beyondEnds ? wanted.y :
                                                   std::clamp<int>(wanted.y, Ram16(camera + kCameraEndBottom), Ram16(camera + kCameraEndTop))));
            SetLow16(c.d[2], 0);
            UpDone(c, camera);
            return;
        }
        const uint16_t high = static_cast<uint16_t>(c.d[1]);
        const uint16_t place = Ram16(camera + kCameraPlaceY);
        const int16_t by = static_cast<int16_t>(high - place - 0x60);
        SetLow16(c.d[2], static_cast<uint16_t>(by));
        if (by > 0) {
            const uint16_t moved = static_cast<uint16_t>(place + Step(c, static_cast<uint16_t>(by), 1));
            SetRam16(camera + kCameraPlaceY, moved);
            const uint16_t end = Ram16(camera + kCameraEndTop);
            SetLow16(c.d[0], static_cast<int16_t>(end) <= static_cast<int16_t>(moved) ? end : moved);
        } else if (by < 0) {
            const uint16_t moved = static_cast<uint16_t>(place - Step(c, static_cast<uint16_t>(-by), 1));
            SetRam16(camera + kCameraPlaceY, moved);
            const uint16_t end = Ram16(camera + kCameraEndBottom);
            SetLow16(c.d[0], static_cast<int16_t>(end) >= static_cast<int16_t>(moved) ? end : moved);
        } else {
            SetLow16(c.d[0], place);
        }
        UpDone(c, camera);
    }

    // --- the players inside the picture ---

    // 02AE32: a player held at an edge while knocked up into the air is marked for it (+270)
    void HeldAtEdge(uint32_t player) {
        if (Ram8(player + kAtEdge) && (Ram8(player + kInAir) & 0x80) && !Ram8(player + 0x270)) {
            SetRam8(player + 0x270, 1);
        }
    }

    // 02ADA2. The player at A6 kept inside the picture (in the wide picture, its edges); a player pressed against an edge
    // while reeling passes the push back to the other.
    void KeepIn(M68K &c) {
        const uint32_t player = c.a[6] & 0xFFFFFF;
        SetRam8(player + kAtEdge, 0);
        if (Ram8(player + kNotKeptIn)) {
            return;
        }
        c.a[4] = static_cast<uint32_t>(static_cast<int16_t>(Ram16(player + kOpponent)));
        const uint32_t other = c.a[4] & 0xFFFFFF;
        uint16_t apart = static_cast<uint16_t>(Ram16(other + kX) - Ram16(player + kX));
        if (apart & 0x8000) {
            apart = static_cast<uint16_t>(0u - apart);
        }
        SetLow16(c.d[1], apart);
        Call(c, kCameraOf);
        // (the ring out: a player knocked about at an end of the stage goes over it; the tag style's fighter off the
        // stage goes out of the picture)
        if (RingOutLetsOut(player) || TagIsOff(player)) {
            return;
        }
        const uint32_t camera = c.a[3] & 0xFFFFFF;
        const uint16_t half = Ram16(player + kHalfWidth);
        SetLow16(c.d[2], half);
        const uint16_t shown = static_cast<uint16_t>(Ram16(camera + kX) - Margin());
        const uint16_t x = Ram16(player + kX);
        uint16_t over = static_cast<uint16_t>(x - half - shown);
        if (static_cast<uint16_t>(x - half) <= shown) {
            // (left: over is how far past, nothing or below)
            SetRam16(player + kX, static_cast<uint16_t>(x - over));
            SetRam8(player + kAtEdge, 1);
        } else {
            SetLow16(c.d[2], static_cast<uint16_t>(2 * half));
            over = static_cast<uint16_t>(over + 2 * half - (kPicture + 2 * Margin()));
            SetLow16(c.d[0], over);
            if (over & 0x8000) {
                return;
            }
            SetRam16(player + kX, static_cast<uint16_t>(x - over));
            SetRam8(player + kAtEdge, 2);
        }
        SetLow16(c.d[0], over);
        if (Ram16(player + kState) == 0x0202 && !Ram8(player + 0x239)) {
            bool pass = true;
            if (Ram8(player + kInAir)) {
                if (!Ram8(player + 0x23D)) {
                    pass = false;
                } else {
                    over = static_cast<uint16_t>(over - Ram16(player + kSpeedX));
                    SetLow16(c.d[0], over);
                }
            }
            if (pass && !Ram8(player + 0xAD) && (Ram8(other + 0x2D9) || (!Ram8(other + kInAir) && !Ram8(other + 0x274)))) {
                SetRam16(other + kX, static_cast<uint16_t>(Ram16(other + kX) - over));
            }
        }
        HeldAtEdge(player);
    }

    // 02AE4C. Both players (one holding the other: a throw) kept inside the picture together
    void KeepBothIn(M68K &c) {
        const uint32_t player = c.a[6];
        if (Ram8((player & 0xFFFFFF) + kNotKeptIn)) {
            return;
        }
        c.a[4] = c.a[0] = static_cast<uint32_t>(static_cast<int16_t>(Ram16((player & 0xFFFFFF) + kOpponent)));
        c.a[1] = player;
        const uint32_t other = c.a[4] & 0xFFFFFF;
        SetRam8(other + kAtEdge, 0);
        SetLow16(c.d[1], Ram16(other + kX));
        if (!(Ram16(other + kX) < Ram16((player & 0xFFFFFF) + kX))) {
            c.a[0] = player;
            c.a[1] = c.a[4];
        }
        Call(c, kCameraOf);
        const uint32_t leftOne = c.a[0] & 0xFFFFFF, rightOne = c.a[1] & 0xFFFFFF;
        const uint16_t shown = static_cast<uint16_t>(Ram16((c.a[3] & 0xFFFFFF) + kX) - Margin());
        uint16_t half = Ram16(leftOne + kHalfWidth);
        SetLow16(c.d[2], half);
        uint16_t over = static_cast<uint16_t>(Ram16(leftOne + kX) - half - shown);
        SetLow16(c.d[0], over);
        if (over & 0x8000) {
            SetRam16((player & 0xFFFFFF) + kX, static_cast<uint16_t>(Ram16((player & 0xFFFFFF) + kX) - over));
            SetRam16(other + kX, static_cast<uint16_t>(Ram16(other + kX) - over));
            SetRam8(other + kAtEdge, 1);
            return;
        }
        half = Ram16(rightOne + kHalfWidth);
        SetLow16(c.d[2], half);
        over = static_cast<uint16_t>(Ram16(rightOne + kX) - shown + half - (kPicture + 2 * Margin()));
        SetLow16(c.d[0], over);
        if (over & 0x8000) {
            return;
        }
        SetRam16((player & 0xFFFFFF) + kX, static_cast<uint16_t>(Ram16((player & 0xFFFFFF) + kX) - over));
        SetRam16(other + kX, static_cast<uint16_t>(Ram16(other + kX) - over));
        SetRam8(other + kAtEdge, 2);
    }

    // Moves that go by the picture's edges themselves, played wide by the wide picture's
    // 05D17C: right of the picture's right edge? (D1: 0x180), and 05D190: left of its left one? (D0, by its sign)
    bool PastRight(M68K &c) {
        SetLow16(c.d[1], static_cast<uint16_t>(c.d[1] + Margin()));
        return false;
    }
    bool PastLeft(M68K &c) {
        if (const int margin = Margin()) {
            const auto place = static_cast<int16_t>(c.d[0] + margin);
            SetLow16(c.d[0], static_cast<uint16_t>(place));
            c.flagN = place < 0, c.flagZ = place == 0, c.flagV = c.flagC = false;
        }
        return false;
    }
    // 06DB88, 0715EA: one held at arm's length is kept in the picture (D0: its left side less the camera; the game's next is what
    // is done at the left edge, and `right` the test at the right one)
    template <uint32_t Left, uint32_t Right>
    bool HeldIn(M68K &c) {
        const int margin = Margin(), place = static_cast<int16_t>(c.d[0]);
        if (!margin) {
            return false;
        }
        const bool left = place + margin <= 0;
        SetLow16(c.d[0], static_cast<uint16_t>(left ? place + margin : place - margin));
        c.pc = left ? Left : Right;
        return true;
    }
    // 0986A8, 0986BA: a beam goes from its fighter to the picture's edge (D2: how far that is)
    bool BeamToEdge(M68K &c) {
        if (const int margin = Margin()) {
            const auto far = static_cast<int16_t>(c.d[2] + margin);
            SetLow16(c.d[2], static_cast<uint16_t>(far));
            c.flagN = far < 0, c.flagZ = far == 0, c.flagV = c.flagC = false;
        }
        return false;
    }

    // --- the picture ---

    int CameraLeftEnd() {
        return Ram16(kCamera + kCameraEndLeft);
    }
    int CameraRightEnd() {
        return Ram16(kCamera + kCameraEndRight);
    }
    bool InFight() {
        return Ram16(kMode) == 2 && Ram16(kGameStep) == kGameMatch && Ram16(kMatchStep) == kMatchRound;
    }
    bool OnStage(int camera) {
        return CameraRightEnd() >= CameraLeftEnd() + 2 * kWideSide && camera >= CameraLeftEnd() && camera <= CameraRightEnd();
    }

    // The two other scroll screens' places across with the camera at each of the board's ends, by stage (kStageNames'
    // order; measured by tools/stage_ends.sh: the board's picture with the players in each corner). A plane is painted
    // for what the board shows of it at those places and the 384 columns from them; in the wide picture, near a stage's
    // end, more of it would show than that. So each is drawn moved (fight/wide_ends.h, FarScroll): over the camera's
    // range it goes a little slower than on the board, and comes to its painting's ends as the camera comes to its own
    // (a picture-only change: nothing the game works out is touched), as Alpha 2's are. Planes that move by themselves
    // are left as they are ({0, 0}), and so are Sagat's and Dhalsim's back planes: fixed maps of 512 pixels that barely
    // move (37 to 90, 53 to 90), painted narrower than the wide picture, whose holes at their ends are filled instead
    // (Video::wide.fillHoles).
    struct PlaneEnds {
        int16_t back[2], far[2]; // the 8-pixel and the 32-pixel scroll screens
    };
    constexpr PlaneEnds kPlaneEnds[kStages] = {
        {{24, 103}, {330, 566}},  {{309, 587}, {289, 606}}, {{25, 102}, {371, 524}},  {{335, 561}, {318, 577}},
        {{363, 531}, {299, 596}}, {{256, 640}, {280, 616}}, {{256, 640}, {256, 640}}, {{280, 616}, {304, 592}},
        {{297, 599}, {383, 512}}, {{273, 622}, {200, 375}}, {{265, 630}, {265, 630}}, {{0, 0}, {341, 554}},
        {{295, 601}, {382, 513}}, {{267, 628}, {313, 583}}, {{0, 0}, {280, 616}},     {{0, 0}, {340, 556}},
        {{290, 605}, {290, 605}}, {{270, 625}, {315, 581}}, {{265, 630}, {265, 630}}, {{16, 112}, {352, 544}},
        {{263, 632}, {289, 611}}, {{402, 494}, {356, 540}}, {{314, 582}, {333, 563}}, {{263, 632}, {287, 609}},
        {{284, 612}, {256, 384}}, {{267, 628}, {313, 583}}};
    // (the planes' places a frame ago, kept in a save state as they were before: FarScroll goes by the camera)
    constexpr uint32_t kPlanes[2] = {0xFF8200, 0xFF8300};
    int g_planeBefore[2] = {0, 0};

    // --- the back plane's map ---
    //
    // The 8-pixel scroll screen's map is 512 pixels across, and most stages' painting of it is wider: the game draws it into the map as
    // the camera goes, a strip of 32 pixels at a time, from 64 left of the board's picture to 64 right of it. The wide picture shows
    // more than that, and there the map still has (or already has) what belongs 512 pixels away: blocks of another part of the stage.
    // Their tiles are asked from the game's own plan of the stage instead (Video::wide.tile), where it takes the strips from:
    // up to eight screens of 256 pixels, each 8 x 8 cells of 32, each cell 4 x 4 tiles (018B1E and 018B50, a strip's place in it).
    constexpr uint32_t kBackKind = kPlanes[0] + 0x03; // byte: how the screens lie: 0 two across and two down (the whole map, drawn once), 2 four across
    constexpr uint32_t kBackPlan = 0xFF214C;          // (A5-5EB4) a byte a screen
    Machine *g_machine = nullptr;
    int g_backShown = 0, g_backStage = -1; // (the back plane's place in the picture being made, and the stage, kStageNames' order)

    // The screens' cells and the cells' tiles, as the game's own code names them (its two instructions looked for in its program: the
    // Japanese release has them, and the tables, at other places); 0 if they are not there
    void PlanTables(uint32_t &screens, uint32_t &cells) {
        static uint32_t found[2] = {0, 0};
        static bool looked = false;
        if (!looked) {
            looked = true;
            Machine &m = *g_machine;
            for (uint32_t at = 0x010000; at < 0x020000 && (!found[0] || !found[1]); at += 2) {
                const uint16_t op = m.Fetch16(at);
                // (lsl.l #7,d0; lea screens,a0; adda.l d0,a0 and lsl.l #6,d0; lea cells,a2; adda.l d0,a2; bsr)
                if (op == 0xEF88 && m.Fetch16(at + 2) == 0x41F9 && m.Fetch16(at + 8) == 0xD1C0 && m.Fetch16(at + 10) == 0x3006) {
                    found[0] = static_cast<uint32_t>(m.Fetch16(at + 4)) << 16 | m.Fetch16(at + 6);
                } else if (op == 0xED88 && m.Fetch16(at + 2) == 0x45F9 && m.Fetch16(at + 8) == 0xD5C0 && m.Fetch16(at + 10) == 0x6100) {
                    found[1] = static_cast<uint32_t>(m.Fetch16(at + 4)) << 16 | m.Fetch16(at + 6);
                }
            }
        }
        screens = found[0];
        cells = found[1];
    }

    // The tile the stage's plan has at a place of the painting, in pixels
    bool StagePlanTile(uint32_t x, uint32_t y, uint16_t &code, uint16_t &attributes) {
        uint32_t screens = 0, cells = 0;
        PlanTables(screens, cells);
        if (!screens || !cells) {
            return false;
        }
        unsigned screen = 0;
        switch (Ram8(kBackKind)) {
        case 0: screen = ((x & 0x100) >> 8) + ((y & 0x100) >> 7); break;
        case 2: screen = ((x & 0x300) >> 8) + ((y & 0x100) >> 6); break;
        default: return false;
        }
        const uint32_t which = Ram8(kBackPlan + screen);
        const uint32_t cell = g_machine->Read16(screens + which * 128u + ((x & 0xE0) >> 1) + ((y & 0xE0) >> 4));
        const uint32_t tile = cells + cell * 64u + (((x >> 3) & 3) * 4 + ((y >> 3) & 3)) * 4;
        code = g_machine->Read16(tile);
        attributes = g_machine->Read16(tile + 2);
        return true;
    }

    // Dhalsim's stage has two sets of colours for its front screen's last two palettes, for the carved stone at the left and for the tree
    // at the right, and puts in the one for the side the camera is on (0AF3BA: from 1C0 on the right's). The wide picture still has the
    // stone's edge at its left then: three squares of it, which take the stone's plain colours (17) that are always there.
    constexpr int kStone = 16; // (the menus' number: kStageNames)
    constexpr uint16_t kStoneCamera = 0x1C0, kStonePalette = 17;
    constexpr struct {
        uint8_t column, row;
        uint16_t code;
    } kStoneTiles[] = {{24, 52, 0x9F23}, {25, 53, 0x9F2F}, {24, 59, 0x9F76}};

    // Akuma's cave: the rock hanging in the middle (the 32-pixel screen) is painted to its map's column 27, straight up and down, where
    // the board only ever shows it behind the nearer rock. With the camera at the left the wide picture looks past that: there it goes on, mirrored.
    constexpr int kCave = 3, kCaveEnd = 27;

    // What the picture asks (Video::wide.tile) for a tile outside the board's own columns. The map's column says where in the painting
    // only within 512 pixels: the one meant is the one nearest to where that column of the picture looks.
    bool SideTile(int which, int column, int row, int at, uint16_t &code, uint16_t &attributes) {
        if (!g_machine) {
            return false;
        }
        const Machine &machine = *g_machine;
        const bool back = which == wide::BackScreen(machine);
        const int ownLeft = g_side + machine.video.wide.scroll[which];
        if (which == 0) {
            const int looksAt = g_backShown - ownLeft + at;
            const int first = column + ((looksAt - column * 8 + 256) & ~511) / 8;
            // (a painting as wide as the map goes round on some stages, before a sky; the one furthest back does not: past its ends is nothing)
            const bool ends = back && Ram8(kBackKind) == 0;
            auto tile = [&](int c, uint16_t &itsCode, uint16_t &itsAttributes) {
                if ((ends && (c < 0 || c >= 64)) || !StagePlanTile(static_cast<uint32_t>(c) * 8, static_cast<uint32_t>(row) * 8, itsCode, itsAttributes)) {
                    itsCode = 0x20; // (the game's empty tile)
                    itsAttributes = 0;
                }
            };
            if (back && wide::Behind(machine, which, first, at, ownLeft, tile, code, attributes)) {
                return true;
            }
            return StagePlanTile(static_cast<uint32_t>(first) * 8, static_cast<uint32_t>(row) * 8, code, attributes);
        }
        if (which == 1 && g_backStage + 1 == kStone && Ram16(kCameraX) >= kStoneCamera - 8 && at < ownLeft) {
            for (const auto &one : kStoneTiles) {
                if (one.column == column && one.row == row) {
                    wide::MapTile(machine, which, column, row, code, attributes);
                    attributes = static_cast<uint16_t>((attributes & ~0x1F) | kStonePalette);
                    return code == one.code;
                }
            }
        }
        if (which == 2 && g_backStage + 1 == kCave && column == kCaveEnd && at > ownLeft) {
            wide::MapTile(machine, which, kCaveEnd - 1, row, code, attributes);
            attributes = static_cast<uint16_t>(attributes ^ 0x20); // (flipped across)
            return true;
        }
        auto tile = [&](int c, uint16_t &itsCode, uint16_t &itsAttributes) { wide::MapTile(machine, which, c, row, itsCode, itsAttributes); };
        return back && wide::Behind(machine, which, column, at, ownLeft, tile, code, attributes);
    }

    // For checking StagePlanTile (SFA3_WIDE_CHECK=1): the map as the game has drawn it, where the board shows it, against the plan;
    // every 20 frames of a fight, the tiles compared and how many differ, to stderr
    void CheckPlan(Machine &machine) {
        static const bool check = getenv("SFA3_WIDE_CHECK") != nullptr;
        if (!check || !InFight() || machine.frame % 20 != 0) {
            return;
        }
        g_machine = &machine;
        const int left = static_cast<int16_t>(Ram16(kPlanes[0] + kX));
        const int top = (machine.cpsA[7] + Video::kFirstLine) & 0x1FF;
        int compared = 0, differ = 0;
        for (int x = (left + 7) & ~7; x < left + Video::kWidth - 8; x += 8) {
            for (int y = top & ~7; y < top + Video::kHeight; y += 8) {
                const int column = (x >> 3) & 63, row = (y >> 3) & 63;
                const uint8_t *map = &machine.videoRam[(static_cast<uint32_t>(machine.cpsA[1]) * 256 & 0x3C000) +
                                                       static_cast<uint32_t>((row & 0x1F) + (column << 5) + ((row & 0x20) << 6)) * 4];
                uint16_t code = 0, attributes = 0;
                StagePlanTile(static_cast<uint32_t>(x), static_cast<uint32_t>(row) * 8, code, attributes);
                compared++;
                differ += code != ((map[0] << 8) | map[1]) || attributes != ((map[2] << 8) | map[3]);
            }
        }
        fprintf(stderr, "widescreen: stage %d, kind %d, at %d, %d tiles of the plan against the map, %d differ\n", StageOfNumber(Ram16(kStage) / 2),
                Ram8(kBackKind), left, compared, differ);
    }

    // An object's place: the panel's stay in the middle or go to the edges, the stage's and the fighters' go with the view
    // The bars at the top and the gauges at the bottom, from the picture's edges to the clock and as far below; the guard
    // bars, the rounds won and the green behind them stay beside the clock
    constexpr native_video::PanelBar kBars[] = {{16, 27, -64, 128, -32, 112, -32, 176},
                                                {16, 27, 256, 448, 272, 416, 208, 416},
                                                {210, 220, -64, 128, -32, 112, -32, 176},
                                                {210, 220, 256, 448, 272, 416, 208, 416}};
    constexpr native_video::PanelInner kInner[] = {{4, 16, 67}, {30, 42, 112}};
    constexpr native_video::PanelShape kPanel = {kBars, 4, kInner, 2};

    int MoveObject(uint32_t tile, uint16_t attributes, int) {
        // (the words on the gauges: GO! and MAX; the X style's SUPER, the V style's CHARGE and FULL)
        const int palette = attributes & 0x1F;
        const bool word = (tile >= 0x19298 && tile < 0x192A0 && palette == 0x15) ||
                          ((tile == 0x19259 || tile == 0x194F2 || tile == 0x192DD) && palette >= 0x15 && palette <= 0x1C);
        if (word && wide::PanelToEdges(true)) {
            return native_video::kToEdgesHalf;
        }
        // (the round's great words, tiles 30000 on, go over the whole height: they stay whole)
        return !ThePanel(tile, attributes) ? g_shift : tile >= 0x30000 && tile < 0x50000 ? 0 : wide::PanelPlace(true);
    }

    // The wide picture's switches for the frame about to run (the port's, or a spare's): the camera's place now and
    // where it was for the picture being made (a frame behind)
    void SetWide(Machine &machine, int camera, int shown, const int planesShown[2]) {
        g_side = g_shift = 0;
        if (g_shown && OnStage(camera) && OnStage(shown)) {
            g_side = Side();
            // (the view's left edge is 64 left of the camera, and no further left than the camera's own end: nearer the
            // end than that, the stage is drawn to the side by what is missing. Played in the wide picture the camera
            // never goes there; with invisible walls it does, and the board's picture is then to one side)
            g_shift = wide::ViewShift(shown, CameraLeftEnd(), CameraRightEnd(), g_side, StageEnds());
        }
        Video::Wide &wide = machine.video.wide;
        wide.side = g_side;
        // (the panel is objects: every scroll screen is the stage's and goes with the view)
        wide.scroll[0] = wide.scroll[1] = wide.scroll[2] = g_shift;
        // (the planes behind, kept inside their painting over the camera's range in the picture played in. With invisible walls every plane
        // is where the board has it, so that the board's picture is in the wide one dot for dot, and what is drawn on two of them stays
        // together)
        const int stage = StageOfNumber(Ram16(kStage) / 2) - 1;
        if (g_side && g_play && stage >= 0 && stage < kStages) {
            const int end0 = CameraLeftEnd(), end1 = CameraRightEnd();
            const wide::Ends ends = StageEnds();
            const int from = end0 + g_side + ends.left, to = end1 - g_side - ends.right;
            for (int n = 0; n < 2; n++) {
                const int16_t *places = n == 0 ? kPlaneEnds[stage].back : kPlaneEnds[stage].far;
                if (places[1] > places[0]) {
                    wide.scroll[n == 0 ? 0 : 2] =
                        wide::FarScroll(places[1] - places[0], end1 - end0, shown, end0, end1, from, to, g_side, ends);
                }
            }
        }
        wide.object = g_side ? MoveObject : nullptr;
        wide.panel = g_side ? wide::PanelBars(kPanel) : nullptr;
        g_machine = &machine;
        g_backShown = planesShown[0];
        g_backStage = stage;
        static const bool noPlan = getenv("SFA3_NO_PLAN") != nullptr; // (for tests, to see what the map has)
        wide.tile = g_side && !noPlan ? SideTile : nullptr;
        // (what is left unpainted, mirrored from the line's own picture; SFA3_NO_FILL for tests, to see what is left)
        wide.fillHoles = g_side != 0 && !getenv("SFA3_NO_FILL");
    }

    struct Kept {
        int side, shift, backShown, backStage;
    } g_kept;
} // namespace

bool WidePlay() {
    return g_play;
}
int WideMargin() {
    return Margin();
}
void WideEnds(int &left, int &right) {
    left = LeftMargin();
    right = RightMargin();
}
int WideSide() {
    return g_side;
}
int WideStage() {
    return g_side + g_shift;
}

// The camera's place a frame ago, which the picture is drawn from (it is a frame behind), in a save state: a frame
// put back (a save state, online play's rollback) is drawn, and its players kept in, as it was the first time
void WidescreenState(Archive &ar) {
    if (ar.version == 0 || ar.version >= 8) { // (a save state from before has none)
        ar.Pod(g_cameraBefore);
        ar.Pod(g_planeBefore);
    }
}

void WidescreenBeforeFrame(Machine &machine) {
    const int camera = static_cast<int16_t>(Ram16(kCameraX)), shown = g_cameraBefore;
    g_cameraBefore = camera;
    int planesShown[2];
    for (int n = 0; n < 2; n++) {
        planesShown[n] = g_planeBefore[n];
        g_planeBefore[n] = static_cast<int16_t>(Ram16(kPlanes[n] + kX));
    }
    // (fights only, the alternative modes' too; the stage viewer keeps the board's. The modes that lay one machine's
    // picture over another's draw the other as wide: WideForSpare)
    // (the court, fight/court.h: always the wide picture, played in it, for the room)
    const bool court = court::On();
    g_shown = (FeatureOn("widescreen") || court) && InFight() && !modes::StageViewer();
    g_play = g_shown && (!FeatureOn("widescreen_walls") || court);
    wide::TestsReach(WideMargin(), WideMargin()); // (shots and the rest count its columns too: wide_tests.h)
    SetWide(machine, camera, shown, planesShown);
    beside::Want(g_shown && !g_play, g_shift); // (what stands beside the board's picture, with invisible walls)
    CheckPlan(machine);
}

// A spare machine's frame (the modes' other machines) is drawn as wide as the port's picture is, so that the two can be
// put together: from the spare's own camera (where it is now, for want of where it was)
void WideForSpare(Machine &machine) {
    g_kept = {g_side, g_shift, g_backShown, g_backStage};
    const int camera = static_cast<int16_t>(Ram16(kCameraX));
    const int planes[2] = {static_cast<int16_t>(Ram16(kPlanes[0] + kX)), static_cast<int16_t>(Ram16(kPlanes[1] + kX))};
    SetWide(machine, camera, camera, planes);
    // (exactly as wide as the port's picture, even where the spare is not on its stage yet)
    if (g_side != g_kept.side) {
        Video::Wide &wide = machine.video.wide;
        g_side = wide.side = g_kept.side;
        g_shift = 0;
        wide.scroll[0] = wide.scroll[1] = wide.scroll[2] = 0;
        wide.object = g_side ? MoveObject : nullptr;
    }
}
void WideForPort(Machine &machine) {
    g_side = g_kept.side;
    g_shift = g_kept.shift;
    g_backShown = g_kept.backShown;
    g_backStage = g_kept.backStage;
    g_machine = &machine;
}

namespace {
    using namespace sfa3;
    // Where a player's fighter stands in the picture, for the window's zoom (fight/alternative.h, modes::Focus): the
    // middle of its feet, the wide picture's columns counted
    void FocusPlace(int player, int &x, int &y) {
        x = static_cast<int16_t>(Ram16(Player(player) + kX)) - static_cast<int16_t>(Ram16(kCameraX)) + WideStage();
        y = 239 - (static_cast<int16_t>(Ram16(Player(player) + kY)) - static_cast<int16_t>(Ram16(kCameraY)));
    }
} // namespace

void RegisterWidescreen() {
    modes::Focus(FocusPlace, 44, 112);
    TheGame().widestPicture = [] { return Video::kWidth + (FeatureOn("widescreen") ? 2 * kWideSide : 0); };
    AddRewrite(At(0x017E7E), "CameraAcross", CameraAcross, kFreeFlags, 195);
    AddRewrite(At(0x017EFC), "CameraUp", CameraUp, kFreeFlags, 178);
    AddRewrite(At(0x02ADA2), "KeepIn", KeepIn, kFreeFlags, 235);
    AddRewrite(At(0x02AE4C), "KeepBothIn", KeepBothIn, kFreeFlags, 240);
    // (a stage's pieces in the wide picture's added columns: the game draws an object only near the board's picture,
    // and played wide that counts the added columns too: fight/wide_near.h)
    // (01B4D0 and 01B4B0: A6 the object, A3 the scroll screen it rides on, D0 how far it is drawn left of its place;
    // drawn at 01B4EC, not at 01B504. 01B4B0 takes its margin from D6, its room 0x180 and twice that, kept in D6.)
    AddHook(At(0x01B4D8), "NearPicture", [](M68K &c) {
        const int across = static_cast<int16_t>(Ram16((c.a[6] & 0xFFFFFF) + 0x10) - Ram16((c.a[3] & 0xFFFFFF) + 0x10) - c.d[0]);
        const int reach = beside::Reach(Margin());
        return reach && wide::NearPicture(c, across, 0x40, 0x200, reach, At(0x01B4EC), At(0x01B504));
    });
    if (family::kPlaces.size() == 0) { // (the last revision's places: where they are in the other release is not known)
        AddHook(0x05D17C, "PastRight", PastRight);
        AddHook(0x05D190, "PastLeft", PastLeft);
        AddHook(0x06DB88, "HeldIn", HeldIn<0x06DB8A, 0x06DB90>);
        AddHook(0x0715EA, "HeldInToo", HeldIn<0x0715EC, 0x0715F2>);
        AddHook(0x0986A8, "BeamToEdge", BeamToEdge);
        AddHook(0x0986BA, "BeamToEdgeRight", BeamToEdge);
    }
    AddHook(At(0x01B4B8), "NearPictureBy", [](M68K &c) {
        const int reach = beside::Reach(Margin());
        if (!reach) {
            return false;
        }
        const int across = static_cast<int16_t>(Ram16((c.a[6] & 0xFFFFFF) + 0x10) - Ram16((c.a[3] & 0xFFFFFF) + 0x10) - c.d[0]);
        const int margin = static_cast<int16_t>(c.d[6]), room = static_cast<uint16_t>(2 * margin + 0x180);
        c.d[6] = (c.d[6] & 0xFFFF0000u) | static_cast<uint16_t>(room);
        return wide::NearPicture(c, across, margin, room, reach, At(0x01B4EC), At(0x01B504));
    });
    // (not in the Enhanced preset: it shows more of the stage than the board does, and a player who wants the game as it
    // is played in competition must not get that without asking)
    TheGame().features.push_back({"widescreen", "Display", "Widescreen",
                                  "Fights are shown and played in 16:9, with more of the stage on each side: the players can go to "
                                  "the wide picture's edges, so they can stand further apart than on the board. Off unless switched "
                                  "on here, in every preset: it changes how the game plays.",
                                  kFeatureFirstPage});
    TheGame().features.push_back({"widescreen_walls", "Display", "Invisible walls",
                                  "With widescreen: fights are still shown in 16:9, but played exactly as on the board. The players "
                                  "are stopped where the board's picture ends, by walls that are not seen, and the camera goes as far "
                                  "as the board's; near a stage's end the view stays on the stage, so the play area is then to one "
                                  "side of the picture. Nothing without widescreen.",
                                  0});
}

} // namespace cps2recomp
