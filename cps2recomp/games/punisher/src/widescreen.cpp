// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Cyberbonzo
#include "punisher.h"
#include "wide_tests.h"
#include "wide_text.h"

#include <algorithm>
#include <initializer_list>

namespace cps2recomp {
namespace {
using namespace punisher;
constexpr int kSide = Video::kWideSide;
constexpr uint32_t kCameraX = kVars - 0xC8A;

int cameraShift = 0; // recalculated from the board before every frame, including replayed frames

bool WideStage() {
    const uint16_t step = Ram16(kStep);
    return FeatureOn("widescreen") && (step == kStepPlay || step == 0x0c);
}

// The sprite writer rejects objects before they reach the board's object list. Only
// override a taken branch when the rejected object falls within the added columns.
bool Admit(M68K &cpu, bool extra) {
    if (!extra || !WideStage()) return false;
    cpu.pc += Program(cpu.pc)[1] ? 2 : 4; // fall through the short or word branch
    return true;
}

// The object queue first tests the actor as a whole. Some actors use a table of
// bounding boxes; keep its margins and vertical test when opening the wide view.
template<int Reg>
bool ActorEdge(M68K &cpu) {
    const int x = static_cast<int16_t>(cpu.d[Reg]);
    const int right = Reg == 0 ? 512 : static_cast<int>((Program(cpu.a[1] - 2)[0] << 8) | Program(cpu.a[1] - 2)[1]);
    return Admit(cpu, (x < 0 && x >= -kSide - cameraShift) ||
                      (x > right && x <= right + kSide - cameraShift));
}

template<int Reg, int Right>
bool UnsignedEdge(M68K &cpu) {
    const auto x = static_cast<int16_t>(cpu.d[Reg]);
    return Admit(cpu, (x < 0 && x > -16 - cameraShift) || (x > Right && x <= Right + kSide - cameraShift));
}

template<int First>
bool LeftEdge(M68K &cpu) {
    const auto x = static_cast<int16_t>(cpu.d[3]);
    return Admit(cpu, x < First && x >= First - kSide - cameraShift);
}

bool RightEdge(M68K &cpu) {
    const auto x = static_cast<int16_t>(cpu.d[3]);
    return Admit(cpu, x >= 448 && x < 448 + kSide - cameraShift);
}

bool FlippedRightEdge(M68K &cpu) {
    const auto x = static_cast<int16_t>(cpu.d[3]);
    const int limit = static_cast<int16_t>(cpu.d[5]);
    const bool inclusive = Program(cpu.pc)[0] == 0x62; // BHI rather than BGE
    const int firstOutside = limit + inclusive;
    return Admit(cpu, x >= firstOutside && x < firstOutside + kSide - cameraShift);
}

void ObjectEdges(HookFn fn, std::initializer_list<uint32_t> addresses) {
    for (auto address : addresses) AddHook(address, "WideObjectEdge", fn);
}

// Retain the board's character margin, reaction to collisions, depth limits
// and special moves. Only change the two horizontal bounds.
// (In step 0x0C too: the board runs this clamp there, and a player standing in an added strip
// when that step begins would be pulled back inside the 4:3 bounds.)
bool PlayerBounds(M68K &cpu) {
    if (!WideStage()) return false;
    const uint32_t player = cpu.a[6] & 0xffffff;
    const int x = static_cast<int16_t>(Ram16(player + 0x20) - Ram16(kCameraX));
    const int bound = std::clamp(x, 32 - kSide - cameraShift, Video::kWidth - 32 + kSide - cameraShift);
    if (bound == x) {
        cpu.pc = At(0x0207A0);
    } else {
        cpu.d[1] = (cpu.d[1] & 0xffff0000) | static_cast<uint16_t>(bound);
        cpu.pc = At(0x02077A);
    }
    return true;
}
// The barrel round uses a sight actor with its own clamp (world X 0150-02B0, which keeps
// the sight a little inside the 4:3 view). Its world position also drives hit detection,
// so widen that clamp by the added strips and keep its margin.
bool BonusSightBounds(M68K &cpu) {
    if (!WideStage() || Ram8(kStage) != 7) return false;
    const uint32_t position = (cpu.a[6] + 0x20) & 0xffffff;
    const int x = static_cast<int16_t>(Ram16(position));
    const int bound = std::clamp(x, 0x150 - kSide - cameraShift, 0x2B0 + kSide - cameraShift);
    if (bound != x) SetRam16(position, static_cast<uint16_t>(bound));
    cpu.pc = At(0x02654E); // retain the original vertical clamp
    return true;
}

// The world ends with empty columns in some rooms (the bar and the laboratory).
// Inspect the two scenery planes, ignoring the fixed text and life bars on scroll 1.
// If the other side has scenery, shift the view by just the missing width.
bool EmptyColumn(const Machine &m, int plane, int x, uint16_t blank) {
    const int size = 8 << plane;
    const unsigned base = (m.cpsA[1 + plane] << 8) & 0x3c000;
    if (base + 0x4000 > m.videoRam.size()) return false;
    const int col = ((static_cast<uint16_t>(x + m.cpsA[6 + 2 * plane])) / size) & 63;
    const int group = 32 >> plane;
    const int top = Video::kFirstLine + m.cpsA[7 + 2 * plane];
    for (int y = top / size; y <= (top + Video::kHeight - 1) / size; ++y) {
        const int row = y & 63;
        const int tile = (row % group) + col * group + (row / group) * 64 * group;
        const uint8_t *at = &m.videoRam[base + 4 * tile];
        const int code = (at[0] << 8) | at[1];
        if (code != blank && (code || at[2] || at[3])) return false;
    }
    return true;
}

int EmptySide(const Machine &m, bool right) {
    int n = 0;
    while (n < kSide) {
        const int x = right ? Video::kFirstColumn + Video::kWidth + kSide - 1 - n : n;
        if (!EmptyColumn(m, 1, x, 0x5400) || !EmptyColumn(m, 2, x, 0x1b80)) break;
        // Advance to the nearest tile boundary on either plane.
        const int x2 = (x + m.cpsA[8]) & 15, x3 = (x + m.cpsA[10]) & 31;
        n += right ? std::min(x2 + 1, x3 + 1) : std::min(16 - x2, 32 - x3);
    }
    return std::min(n, kSide);
}

// On the continue screen the two scenery planes share a fixed map. The game
// never writes its outer columns; tile zero is lettering on this graphics set.
bool FixedScreenSide(int which, int, int, int, uint16_t &code, uint16_t &attr) {
    constexpr uint16_t blanks[] = {0x0020, 0x5400, 0x1b80};
    code = blanks[which];
    attr = 0;
    return true;
}

// The bars, names and grenades of the two players, and the clock between them
void Panel(uint8_t *map, int column, int row) {
    // (at the bottom only the grenades' signs and numbers: what is said is written between them, and stays whole)
    constexpr int kSign = 0x07EC, kNought = 0x01BC;
    const auto sign = [&](int c) { return wide::TextTile(map, column, row, c, 26) == kSign; };
    const int second = wide::TextTile(map, column, row, 5, 26) - kNought; // (a number's second digit)
    const int first = !sign(1) ? 0 : second >= 0 && second <= 9 ? 6 : 5, last = sign(43) ? 43 : sign(42) ? 42 : 48;
    wide::PlaceText(map, column, row, 0x0020,
                    {{0, 1, 0, 14, -8}, {1, 3, 0, 14, -8}, {1, 3, 39, 48, 8}, {3, 7, 0, 22, -8}, {26, 28, 0, first, -8}, {26, 28, last, 48, 8}});
}
// (the first player's from the picture's edge to the clock, the second's from the clock to the other edge; the scores at their ends)
constexpr native_video::PanelBar kBars[] = {{24, 32, -40, 112, -32, 104, -32, 168, 0x0160, 0x016C}, {24, 32, 232, 448, 232, 368, 232, 432, 0x0160, 0x016C}};
constexpr native_video::PanelShape kPanel = {kBars, 2};

int ObjectShift(uint32_t, uint16_t, int) {
    return -cameraShift;
}

// The barrel arena repeats one tile across the roof above its scoreboard,
// but the map stops at the original screen edges in that row.
bool BarrelRoof(int plane, int col, int row, int, uint16_t &code, uint16_t &attr) {
    if (plane != 2 || row != 39 || (col != 8 && col != 9 && col != 22 && col != 23)) return false;
    code = 0x1e40;
    attr = 0x0002;
    return true;
}

bool HasBarrelRoof(const Machine &m) {
    if (Ram8(kStage) != 7 || !WideStage()) return false;
    const unsigned base = (m.cpsA[3] << 8) & 0x3c000;
    constexpr int index = (39 % 8) + 10 * 8 + (39 / 8) * 512;
    if (base + index * 4 + 4 > m.videoRam.size()) return false;
    const uint8_t *tile = &m.videoRam[base + index * 4];
    return tile[0] == 0x1e && tile[1] == 0x40 && tile[2] == 0 && tile[3] == 2;
}
} // namespace

void PunisherWideFrame(Machine &machine) {
    auto &wide = machine.video.wide;
    const bool fixedMap = machine.cpsA[2] == machine.cpsA[3];
    // (the show's story is painted for 4:3, with strips of its other pictures beside them)
    wide.side = FeatureOn("widescreen") && (fixedMap || WideStage() || Ram8(kGameOn)) ? kSide : 0;
    wide.tile = (wide.side && fixedMap) ? FixedScreenSide : nullptr;
    if (wide.side && !fixedMap && HasBarrelRoof(machine)) wide.tile = BarrelRoof;
    cameraShift = (wide.side && !fixedMap) ? EmptySide(machine, true) - EmptySide(machine, false) : 0;
    wide.scroll[1] = wide.scroll[2] = cameraShift;
    wide.object = wide.side ? ObjectShift : nullptr;
    wide.signedCps1X = wide.side != 0;
    // (what the game asks of an object's place, whether it is in the picture: enemies fight, shots fly and end by the wide one)
    const bool played = wide.side && WideStage();
    wide.text = played && wide::PanelToEdges(true) ? Panel : nullptr;
    wide.panel = wide.text ? &kPanel : nullptr;
    wide::TestsReach(played ? kSide + cameraShift : 0, played ? kSide - cameraShift : 0);
}

void RegisterPunisherWide() {
    Game &game = TheGame();
    game.features.push_back({"widescreen", "Display", "Widescreen",
        "Draw the stage in 16:9 and extend the horizontal playing area.", kFeatureFirstPage});
    game.widestPicture = [] { return Video::kWidth + (FeatureOn("widescreen") ? 2 * kSide : 0); };
    AddHook(HookAt(At(0x02075E)), "WidePlayerBounds", PlayerBounds);
    AddHook(HookAt(At(0x02652E)), "WideBonusSight", BonusSightBounds);
    AddHook(HookAt(At(0x000FA8)), "WideActorEdge", ActorEdge<0>);
    AddHook(HookAt(At(0x000FEC)), "WideActorBox", ActorEdge<1>);
    ObjectEdges(UnsignedEdge<3, 448>, {
        HookAt(At(0x0150D0)), HookAt(At(0x0151BE)), HookAt(At(0x015272)), HookAt(At(0x015588)), HookAt(At(0x01582C)),
        HookAt(At(0x015902)), HookAt(At(0x015920)), HookAt(At(0x01593A)), HookAt(At(0x016036)), HookAt(At(0x016144)),
        HookAt(At(0x0161BC)), HookAt(At(0x016274)), HookAt(At(0x0162F8)), HookAt(At(0x01684E)), HookAt(At(0x0168D8)),
        HookAt(At(0x016C3C)), HookAt(At(0x016C5E)), HookAt(At(0x016C78)), HookAt(At(0x016D12)), HookAt(At(0x016D34)),
        HookAt(At(0x016D4E))
    });
    ObjectEdges(UnsignedEdge<3, 464>, {
        HookAt(At(0x0151EC)), HookAt(At(0x0152A6)), HookAt(At(0x015600)), HookAt(At(0x01595C)), HookAt(At(0x01597A)),
        HookAt(At(0x015994)), HookAt(At(0x016172)), HookAt(At(0x0161EA)), HookAt(At(0x0162A8)), HookAt(At(0x01632C)),
        HookAt(At(0x016C9A)), HookAt(At(0x016CBC)), HookAt(At(0x016CD6)), HookAt(At(0x016D70)), HookAt(At(0x016D92)),
        HookAt(At(0x016DAC))
    });
    ObjectEdges(LeftEdge<-64>, {
        HookAt(At(0x015320)), HookAt(At(0x0153E0)), HookAt(At(0x015436)), HookAt(At(0x0154C2)), HookAt(At(0x0156AE)),
        HookAt(At(0x0163AA)), HookAt(At(0x016438)), HookAt(At(0x0164F8)), HookAt(At(0x01654E)), HookAt(At(0x0165AC)),
        HookAt(At(0x016616)), HookAt(At(0x0166A6)), HookAt(At(0x016776)), HookAt(At(0x01698E)),
        HookAt(At(0x016A6A))
    });
    ObjectEdges(RightEdge, {
        HookAt(At(0x015328)), HookAt(At(0x0153E8)), HookAt(At(0x01543E)), HookAt(At(0x0154CA)), HookAt(At(0x0156B6)),
        HookAt(At(0x0163B2)), HookAt(At(0x01643E)), HookAt(At(0x016500)), HookAt(At(0x016556)), HookAt(At(0x0165B4)),
        HookAt(At(0x01661E)), HookAt(At(0x0166AE)), HookAt(At(0x01677E)), HookAt(At(0x016996)),
        HookAt(At(0x016A72))
    });
    ObjectEdges(LeftEdge<49>, {
        HookAt(At(0x015354)), HookAt(At(0x015522)), HookAt(At(0x015706)), HookAt(At(0x0163DE)), HookAt(At(0x016468)),
        HookAt(At(0x016706)), HookAt(At(0x0167DA)), HookAt(At(0x0169E6)),
        HookAt(At(0x016AC2))
    });
    ObjectEdges(FlippedRightEdge, {
        HookAt(At(0x015362)), HookAt(At(0x015530)), HookAt(At(0x015714)), HookAt(At(0x015896)), HookAt(At(0x0163EA)),
        HookAt(At(0x016476)), HookAt(At(0x016714)), HookAt(At(0x0167E8)), HookAt(At(0x0169F4)),
        HookAt(At(0x016AD0))
    });
    ObjectEdges(UnsignedEdge<0, 448>, {
        HookAt(At(0x015A24)), HookAt(At(0x015A8E)), HookAt(At(0x015AF8)), HookAt(At(0x015B30))
    });
    ObjectEdges(UnsignedEdge<0, 464>, {
        HookAt(At(0x015A58)), HookAt(At(0x015AC2))
    });
}
} // namespace cps2recomp
