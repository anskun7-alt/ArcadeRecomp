// SPDX-License-Identifier: GPL-3.0-only
// Part of cps2recomp, added by ArcadeRecomp.
//
// Final Fight: widescreen, 64 columns more on each side, played in it. The game keeps its two scenery planes painted from
// 90 left of the camera to 210 right of it (062B00, 062AD4), so the street is there; past a stage's two ends nothing is
// painted or another scene is, and there the picture is moved over by the columns that are not this scene's. The players may walk to the new edges (008DCC), and
// what the game asks of an object's place, whether it is in the picture, counts the added columns (runtime/wide_tests.h).
#include "beat.h"
#include "ffight.h"
#include "game.h"
#include "lift.h"
#include "machine.h"
#include "wide_tests.h"
#include "wide_text.h"

#include <algorithm>

namespace cps2recomp {

namespace {
    using namespace ffight;

    constexpr int kSide = Video::kWideSide;
    int g_side = 0, g_shift = 0; // worked out from the board before every frame, frames run again among them

    // A stage is shown: a game's, or one of the attract show's fights (the other screens are painted for 4:3)
    bool StageShown() {
        const uint16_t step = Ram16(kStep);
        return step == 6 || step == 8 || step == 0xA || step == 0xE || (step == 0 && Ram8(kDemo));
    }

    // Whether a scenery plane has nothing painted in the column at this x of the picture
    bool Empty(const Machine &m, int plane, int x, uint16_t blank) {
        const int size = 8 << plane, group = 32 >> plane;
        const unsigned base = (m.cpsA[1 + plane] << 8) & 0x3C000;
        const int column = (static_cast<uint16_t>(x + m.cpsA[6 + 2 * plane]) / size) & 63;
        const int top = Video::kFirstLine + m.cpsA[7 + 2 * plane];
        for (int y = 0; y < Video::kHeight; y += size) {
            const int row = (static_cast<uint16_t>(top + y) / size) & 63;
            const uint8_t *at = &m.videoRam[base + 4 * ((row % group) + column * group + (row / group) * 64 * group)];
            const int code = at[0] << 8 | at[1];
            if (code != blank && (code || at[2] || at[3])) {
                return false;
            }
        }
        return true;
    }

    int EmptySide(const Machine &m, bool right) {
        int n = 0;
        while (n < kSide) {
            const int x = right ? Video::kFirstColumn + Video::kWidth + kSide - 1 - n : Video::kFirstColumn - kSide + n;
            if (!Empty(m, 1, x, 0x3000)) {
                break;
            }
            const int in = (x + m.cpsA[8]) & 15; // (on to the next tile)
            n += right ? in + 1 : 16 - in;
        }
        return std::min(n, kSide);
    }

    // The camera's own two ends in the scene played (06278E: a list for each stage, four words for each scene of it)
    constexpr uint32_t kEnds = 0x06278E, kEndsAre = 0x062872;
    // (and where the two cameras start in it, the near plane's and the far one's: 062872)
    constexpr uint32_t kStarts = 0x062872, kFarCameraX = 0xFF8492;
    bool SceneEnds(int &first, int &last) {
        const uint8_t stage = Ram8(kStage), area = Ram8(kArea);
        if (stage > 5) {
            return false; // (the bonus games': one screen)
        }
        const auto word = [](uint32_t at) { return ProgramOpcodes(at)[0] << 8 | ProgramOpcodes(at)[1]; };
        const uint32_t at = kEnds + word(kEnds + 2 * stage) + 8 * area;
        if (at + 8 > kEndsAre) {
            return false;
        }
        first = word(at);
        last = word(at + 2);
        return true;
    }

    // How far the view goes right (left: less than 0) to keep to the scene
    int Shift(const Machine &m) {
        int first = 0, last = 0;
        if (!SceneEnds(first, last)) {
            return EmptySide(m, false) - EmptySide(m, true);
        }
        const int camera = static_cast<int16_t>(Ram16(kCameraX));
        return std::clamp(first - (camera - kSide), 0, kSide) - std::clamp(camera + kSide - last, 0, kSide);
    }

    // The far plane goes slower: at a scene's start it has nothing to its left for longer
    int FarShift() {
        const uint32_t at = kStarts + ((ProgramOpcodes(kStarts + 2 * Ram8(kStage))[0] << 8) | ProgramOpcodes(kStarts + 2 * Ram8(kStage))[1]) + 8 * Ram8(kArea) + 4;
        const int first = ProgramOpcodes(at)[0] << 8 | ProgramOpcodes(at)[1], camera = static_cast<int16_t>(Ram16(kFarCameraX));
        return Ram8(kStage) > 5 ? g_shift : std::max(g_shift, std::clamp(first - (camera - kSide), 0, kSide));
    }

    // The bars and names, and the clock between them
    void Panel(uint8_t *map, int column, int row) {
        wide::PlaceText(map, column, row, 0x4420, {{1, 5, 0, 22, -8}});
    }
    // (the first player's from the picture's edge to the clock, the second's from the clock to the other edge)
    constexpr native_video::PanelBar kBars[] = {{16, 24, -64, 112, -32, 96, -32, 160, 0x4540, 0x45A0}, {16, 24, 232, 448, 240, 368, 240, 432, 0x4540, 0x45A0}};
    constexpr native_video::PanelShape kPanel = {kBars, 2};

    int Left() {
        return g_side - g_shift;
    }
    int Right() {
        return g_side + g_shift;
    }

    // 008DCC. How far a player is past the picture's edges, D2 (18 in from each: 0018 to 0168), which he is then put back by
    bool PlayerBounds(M68K &c) {
        if (!g_side) {
            return false;
        }
        const int x = static_cast<int16_t>(Ram16((c.a[6] & 0xFFFFFF) + kX) - Ram16(kCameraX));
        const int in = std::clamp(x, 0x18 - Left(), 0x168 + Right());
        c.d[2] = (c.d[2] & 0xFFFF0000u) | static_cast<uint16_t>(x - in);
        c.pc = 0x008DEA;
        return true;
    }
} // namespace

void WideFrame(Machine &machine) {
    auto &wide = machine.video.wide;
    g_side = FeatureOn("widescreen") && StageShown() && !beat::StageViewer() ? kSide : 0;
    int first = 0, last = 2 * kSide;
    if (g_side && SceneEnds(first, last) && last - first < 2 * kSide) {
        g_side = 0; // (a scene of one screen, no wider than the board's picture)
    }
    g_shift = g_side ? Shift(machine) : 0;
    wide.side = g_side;
    wide.scroll[1] = -g_shift;
    wide.scroll[2] = g_side ? -FarShift() : 0;
    wide.text = g_side && wide::PanelToEdges(true) ? Panel : nullptr;
    wide.object = g_side ? +[](uint32_t, uint16_t, int) { return g_shift; } : nullptr;
    wide.panel = wide.text ? &kPanel : nullptr;
    wide.signedCps1X = g_side != 0;
    wide::TestsReach(g_side ? Left() : 0, g_side ? Right() : 0);
}

void RegisterWide() {
    Game &g = TheGame();
    g.features.push_back({"widescreen", "Display", "Widescreen",
                          "Stages are shown and played in 16:9: more of the street on each side, and room to walk there.", kFeatureFirstPage});
    g.widestPicture = [] { return Video::kWidth + (FeatureOn("widescreen") ? 2 * kSide : 0); };
    AddHook(0x008DCC, "WidePlayerBounds", PlayerBounds);
    // (what has the board's edges in numbers of its own)
    wide::MoveEdges({
        {0x057D92, 1, 0}, {0x057D9E, 0, -1}, {0x05852C, 1, 0}, {0x058538, 0, -1}, {0x058DBE, 1, 0}, {0x058DCA, 0, -1}, // (who holds a player is kept in)
        {0x046AC4, 1, 0}, {0x046AC8, -1, -1}, {0x046AD0, -1, -1}, {0x04C8B2, 1, 0}, {0x04C8B6, -1, -1}, {0x04C8BE, -1, -1}, // (two bosses)
        {0x035416, 1, 0}, {0x035420, -1, -1}, {0x035B04, 1, 0}, {0x035B0E, -1, -1}, // (too far away to go on)
        {0x01E290, 0, 1}, {0x01ECF0, 0, 1}, {0x021392, 0, 1}, {0x053704, 0, 1},     // (things that wait until the camera is near)
    });
}

} // namespace cps2recomp
