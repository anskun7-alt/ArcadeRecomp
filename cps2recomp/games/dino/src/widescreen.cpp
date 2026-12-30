// SPDX-License-Identifier: GPL-3.0-only
// Part of cps2recomp, added by ArcadeRecomp.
//
// Cadillacs and Dinosaurs: widescreen, 64 columns more on each side, played in it. The game paints its scenery ahead of the
// camera by itself (to 200 right of it; to the left one column more is asked for: 021336, 022F9E). At a part's two ends the
// view stays inside the part. The players may walk to the new edges (004FCE), and what the game asks of an object's place,
// whether it is in the picture, counts the added columns (runtime/wide_tests.h).
#include "dino.h"
#include "beat.h"
#include "game.h"
#include "machine.h"
#include "places.h"
#include "wide_tests.h"
#include "wide_text.h"
#include "four.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace cps2recomp {

bool PartEnds(int episode, int part, int &first, int &last); // viewer.cpp

namespace {
    using namespace dino;

    // The places here are the World release's: the Japanese one's are not known
    constexpr bool kOffered = family::kPlaces.size() == 0;
    constexpr int kSide = Video::kWideSide;
    constexpr uint32_t kCameraX = kVars + 0x744, kFarCameraX = kVars + 0x7E4, kFarSlower = kVars + 0x83B, kNoCamera = kVars + 0x4DC, kPart = kVars + 0x786; // (4DC: a scene without a camera)
    constexpr uint8_t kStepPlayed = 0x0C, kStepEnded = 0x1C;
    int g_side = 0, g_shift = 0; // worked out from the board before every frame, frames run again among them

    int Left() {
        return g_side - g_shift;
    }
    int Right() {
        return g_side + g_shift;
    }

    // Four panels: the wide picture has room for all 64 columns of them, as the game draws them (four_panels.cpp keeps them)
    void WholePanels(uint8_t *map, int column) {
        const auto at = [map](int c, int r) { return map + ((r & 0x1F) + ((c & 0x3F) << 5) + ((r & 0x20) << 6)) * 4; };
        for (const auto &rows : {four::kPanelTop, four::kPanelBottom}) {
            for (int r = rows[0]; r <= rows[1]; r++) {
                const uint8_t *mark = at(r - four::kWholeUp, four::kWholeMarks);
                for (int c = 0; c < 64 && (mark[0] << 8 | mark[1]) == four::kWholeMark; c++) {
                    memcpy(at(column + c - kSide / 8, r), at(c, r - four::kWholeUp), 4);
                }
            }
        }
    }
    // The three players' panels (four: all four, whole), and what the first or the third holds, at the bottom
    void Panel(uint8_t *map, int column, int row) {
        if (four::FourthIn()) {
            WholePanels(map, column);
            return;
        }
        // (at the bottom what each holds; a sentence there goes on over their borders, and stays whole)
        const auto goesOver = [&](int border) {
            int written = 0;
            for (int c = border - 3; c < border + 3; c++) {
                written += wide::TextTile(map, column, row, c, 26) != 0x0020 || wide::TextTile(map, column, row, c, 27) != 0x0020;
            }
            return written >= 5;
        };
        const int held = goesOver(16) || goesOver(32) ? 0 : 8;
        // (three of the same width across the picture; in the top line each one's score at its right end)
        wide::PlaceText(map, column, row, 0x0020,
                        {{0, 1, 0, 7, -8}, {0, 1, 7, 16, -3}, {0, 1, 16, 23, -3}, {0, 1, 23, 32, 3}, {0, 1, 32, 39, 3}, {0, 1, 39, 48, 8},
                         {1, 5, 0, 16, -8}, {1, 5, 16, 32, -3}, {1, 5, 32, 48, 3}, {26, 28, 0, 16, -held}, {26, 28, 32, 48, held}});
    }
    constexpr native_video::PanelBar kBars[] = {{16, 24, -40, 64, -32, 56, -32, 96, 0x0900, 0x0990},
                                                {16, 24, 128, 232, 136, 224, 136, 272, 0x0900, 0x0990},
                                                {16, 24, 304, 408, 312, 400, 312, 440, 0x0900, 0x0990}};
    constexpr native_video::PanelShape kPanel = {kBars, 3};

    // 021336 022F9E. subi.w #40,D0: where the column painted as the camera goes left is, two further out
    bool PaintsLeft(M68K &c) {
        if (!g_side) {
            return false;
        }
        c.d[0] = (c.d[0] & 0xFFFF0000u) | static_cast<uint16_t>(c.d[0] - 0x80);
        c.pc += 4;
        return true;
    }
} // namespace

void WideFrame(Machine &machine) {
    if (!kOffered) {
        return;
    }
    auto &wide = machine.video.wide;
    const uint8_t step = Ram8(kStep);
    int first = 0, last = 0;
    // (a part no wider than the board's picture, and the menus, painted for 4:3, stay as they are)
    g_side = FeatureOn("widescreen") && (step == kStepPlayed || step == kStepEnded) && !beat::Viewing() && !Ram8(kNoCamera) &&
                     PartEnds(Ram8(kStage), Ram8(kPart), first, last) && last - first >= 2 * kSide
                 ? kSide
                 : 0;
    const int camera = Ram16(kCameraX);
    // (how far the view goes right, or left, to stay inside the part)
    g_shift = g_side ? std::clamp(first - (camera - kSide), 0, kSide) - std::clamp(camera + kSide - last, 0, kSide) : 0;
    wide.side = g_side;
    // (the far plane goes slower, the camera's place halved so many times: at a part's start it has nothing to its left for longer,
    // and at the part's end nothing to its right)
    const int far = static_cast<int16_t>(Ram16(kFarCameraX)), slower = Ram8(kFarSlower) & 7;
    const bool follows = std::abs(far - (camera >> slower)) <= 1;
    const int noLeft = first == 0 && far >= 0 ? std::clamp(kSide - far, 0, kSide) : 0;
    const int noRight = follows ? std::clamp(far + kSide - (last >> slower), 0, kSide) : 0;
    wide.scroll[1] = -g_shift;
    wide.scroll[2] = !g_side ? 0 : noRight > noLeft ? std::max(-g_shift, noRight) : -std::max(g_shift, noLeft);
    wide.text = g_side && wide::PanelToEdges(true) ? Panel : nullptr;
    wide.object = g_side ? +[](uint32_t, uint16_t, int) { return g_shift; } : nullptr;
    wide.panel = wide.text && !four::FourthIn() ? &kPanel : nullptr;
    wide.signedCps1X = g_side != 0;
    wide::TestsReach(g_side ? Left() : 0, g_side ? Right() : 0);
}

void RegisterWide() {
    if (!kOffered) {
        return;
    }
    Game &g = TheGame();
    g.features.push_back({"widescreen", "Display", "Widescreen",
                          "Stages are shown and played in 16:9: more of the street on each side, and room to walk there.", kFeatureFirstPage});
    g.widestPicture = [] { return Video::kWidth + (FeatureOn("widescreen") ? 2 * kSide : 0); };
    AddHook(0x021336, "WidePaintsLeft", PaintsLeft);
    AddHook(0x022F9E, "WidePaintsLeftFar", PaintsLeft);
    wide::MoveEdges({
        // the players are kept in the picture (004FCE), and others 50 outside it (001952)
        {0x004FDE, 1, 0}, {0x004FE4, -1, -1}, {0x001956, 1, 0}, {0x00195E, -1, -1},
        // the left edge, or so far from it
        {0x032740, -1, 0}, {0x036BD8, -1, 0}, {0x036BEA, -1, 0}, {0x036FE8, -1, 0}, {0x04A7B6, -1, 0}, {0x051842, -1, 0},
        {0x051854, -1, 0}, {0x051C9A, -1, 0}, {0x052338, -1, 0}, {0x053730, -1, 0}, {0x053F40, -1, 0}, {0x053F52, -1, 0},
        {0x053F84, -1, 0}, {0x053F96, -1, 0}, {0x0545D8, -1, 0}, {0x054FB8, -1, 0}, {0x058620, -1, 0}, {0x058632, -1, 0},
        {0x058664, -1, 0}, {0x058676, -1, 0}, {0x05AB86, -1, 0}, {0x05DE90, -1, 0}, {0x05DEA2, -1, 0}, {0x0655F8, -1, 0},
        {0x06560A, -1, 0}, {0x065A22, -1, 0}, {0x067E38, -1, 0}, {0x067E4A, -1, 0}, {0x067E7C, -1, 0}, {0x067E8E, -1, 0},
        {0x0684CE, -1, 0}, {0x068E60, -1, 0},
        // the right edge, or so far from it
        {0x032752, 0, 1}, {0x036BF6, 0, 1}, {0x036C08, 0, 1}, {0x037000, 0, 1}, {0x04A7CC, 0, 1}, {0x051860, 0, 1},
        {0x051872, 0, 1}, {0x051CB2, 0, 1}, {0x052350, 0, 1}, {0x053740, 0, 1}, {0x053F5E, 0, 1}, {0x053F70, 0, 1},
        {0x053FA2, 0, 1}, {0x053FB4, 0, 1}, {0x0545F0, 0, 1}, {0x054FD0, 0, 1}, {0x05863E, 0, 1}, {0x058650, 0, 1},
        {0x058682, 0, 1}, {0x058694, 0, 1}, {0x05AB9E, 0, 1}, {0x05DEAE, 0, 1}, {0x05DEC0, 0, 1}, {0x065616, 0, 1},
        {0x065628, 0, 1}, {0x065A3A, 0, 1}, {0x067E56, 0, 1}, {0x067E68, 0, 1}, {0x067E9A, 0, 1}, {0x067EAC, 0, 1},
        {0x0684E6, 0, 1}, {0x068E78, 0, 1},
        // between the two, asked from the middle
        {0x033B74, 0, 1}, {0x033B78, -1, -1}, {0x0395CA, 0, 1}, {0x0395CE, -1, -1}, {0x03BAF2, 0, 1}, {0x03BAF6, -1, -1},
        {0x044F24, 0, 1}, {0x044F28, -1, -1}, {0x045932, 0, 1}, {0x045936, -1, -1}, {0x045A2C, 0, 1}, {0x045A30, -1, -1},
        {0x04D42A, 0, 1}, {0x04D42E, -1, -1}, {0x050D9E, 0, 1}, {0x050DA2, -1, -1}, {0x05DCD0, 0, 1}, {0x05DCD4, -1, -1},
        // past the right one
        {0x036F18, 0, -1}, {0x051B42, 0, -1}, {0x05444E, 0, -1}, {0x06593E, 0, -1}, {0x068344, 0, -1},
    });
    // A figure is drawn in pieces, and the game leaves out each piece that is wholly beside the board's picture, so that who
    // stood in an added strip had no legs or no head. It does so in nineteen routines built alike: cmpi.w #1C0,D0 for the right
    // side, 8 further on cmpi.w #40 (from there on it is drawn), and at 12 subi.w #40, how much of its width has to reach in from
    // the left. (The Punisher's are ObjectEdges, in its own widescreen.cpp)
    for (const uint32_t at : {0x014306u, 0x014358u, 0x0143FEu, 0x014450u, 0x0144D6u, 0x01452Cu, 0x014592u, 0x0145FEu, 0x014696u, 0x0146ECu,
                              0x014752u, 0x0147BEu, 0x01484Au, 0x0148A8u, 0x014906u, 0x014972u, 0x014BF4u, 0x014C56u, 0x014F56u}) {
        wide::MoveEdges({{at, 0, -1}, {at + 8, 1, 0}, {at + 0x12, 1, 0}});
    }
}

} // namespace cps2recomp
