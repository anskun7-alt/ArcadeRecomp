// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy
//
// Widescreen: the scroll screen furthest back, beyond the board's own columns. A stage is painted for what the board can show of it, and
// no further: where a house or a tree always hides the sky the sky is left out, and past the painting's ends there is nothing at all. The
// wide picture's added columns look past both. What shows through such a hole is always what is furthest back, so that screen is carried
// on there: its own picture, mirrored at the row's nearest whole tile (Behind, from a game's Video::wide.tile). It is hidden wherever
// something nearer is drawn, as it is on the board. (What is left after that, Video::wide.fillHoles fills from the finished line.)
//
// Only tiles wholly outside the board's columns are given, so the board's picture stays as it is; and only where the screen is whole at
// the board's edge: what the board itself shows empty is meant to be.
#pragma once

#include "machine.h"

#include <cstdint>
#include <vector>

namespace cps2recomp::wide {

// Which scroll screen (0-2) is drawn first, behind the others, and is on; -1: none (a CPS-2's: the layer control register, Video::DrawLine)
inline int BackScreen(const Machine &machine) {
    const uint16_t control = machine.cpsB[machine.Roms().board.layerControl / 2], videoControl = machine.cpsA[0x22 / 2];
    for (int shift = 6; shift <= 12; shift += 2) {
        const int screen = (control >> shift) & 3;
        if (screen && (control & (1 << screen)) && (screen == 1 || (videoControl & (1 << screen)))) {
            return screen - 1;
        }
    }
    return -1;
}

// Is every pixel of a scroll screen's tile painted? (pen 15 is the one that is not: all four of its bits set, a byte a bit for each eight
// pixels; an 8-pixel tile is the half of its strip that its column says)
inline bool WholeTile(const Machine &machine, int which, uint16_t code, int column) {
    static std::vector<uint8_t> known; // (0 not looked at yet, 1 whole, 2 not)
    static const uint8_t *whose = nullptr;
    const std::vector<uint8_t> &graphics = machine.Roms().graphics;
    if (whose != graphics.data()) {
        whose = graphics.data();
        known.assign(0x40000, 0);
    }
    const uint32_t number = which == 2 ? code & 0x3FFFu : code;
    uint8_t &answer = known[which == 0 ? number + (column & 1) * 0x10000u : 0x10000u + number + which * 0x10000u];
    if (!answer) {
        const uint32_t size = 8u << which, row = which == 2 ? 16 : 8;
        const uint32_t at = 0x800000 + number * (which == 0 ? 64 : which == 1 ? 128 : 512) + (which == 0 && (column & 1) ? 4 : 0);
        answer = at + size * row > graphics.size() ? 2 : 1;
        for (uint32_t line = 0; line < size && answer == 1; line++) {
            for (uint32_t part = 0; part < size / 8; part++) {
                const uint8_t *eight = &graphics[at + line * row + part * 4];
                if (eight[0] & eight[1] & eight[2] & eight[3]) {
                    answer = 2;
                }
            }
        }
    }
    return answer == 1;
}

// A tile of a scroll screen's map
inline void MapTile(const Machine &machine, int which, int column, int row, uint16_t &code, uint16_t &attributes) {
    const uint32_t base = (static_cast<uint32_t>(machine.cpsA[1 + which]) * 256) & 0x3C000;
    const uint32_t c = static_cast<uint32_t>(column) & 63, r = static_cast<uint32_t>(row) & 63;
    const uint32_t index = which == 0 ? (r & 0x1F) + (c << 5) + ((r & 0x20) << 6) : which == 1 ? (r & 0x0F) + (c << 4) + ((r & 0x30) << 6) : (r & 0x07) + (c << 3) + ((r & 0x38) << 6);
    if (base + index * 4 + 3 >= machine.videoRam.size()) {
        code = attributes = 0;
        return;
    }
    const uint8_t *entry = &machine.videoRam[base + index * 4];
    code = static_cast<uint16_t>(entry[0] << 8 | entry[1]);
    attributes = static_cast<uint16_t>(entry[2] << 8 | entry[3]);
}

// The tile to draw for the back screen at `column` of its map, whose left edge is at the picture's column `at`, when the board's own
// columns are from `ownLeft` on: true, and the tile, if the screen's own has a hole in it and there is a whole one to carry on from.
// `tile(column, code, attributes)` gives the screen's own tiles in the row (columns going on past the map's ends)
template <typename Tile>
bool Behind(const Machine &machine, int which, int column, int at, int ownLeft, Tile tile, uint16_t &code, uint16_t &attributes) {
    const int size = 8 << which, ownRight = ownLeft + Video::kWidth;
    if ((at + size > ownLeft && at < ownRight) || !machine.scrollFromExtra.empty() || machine.Roms().board.cps1) {
        return false;
    }
    tile(column, code, attributes);
    if (WholeTile(machine, which, code, column)) {
        return false;
    }
    const int way = at < ownLeft ? 1 : -1; // (towards the board's picture)
    // (the whole tile no further in than the first one the board shows whole)
    const int most = (way > 0 ? ownLeft - at : at + size - ownRight) / size + 1;
    for (int by = 1; by <= most; by++) {
        tile(column + way * by, code, attributes);
        if (!WholeTile(machine, which, code, column + way * by)) {
            continue;
        }
        // (mirrored at the whole tile's edge; the 8-pixel ones at its middle: which half of its strip such a tile shows goes by whether its
        // column is odd, so it can only be taken to a column as odd as its own)
        const int from = way * (which == 0 ? 2 * by : 2 * by - 1);
        uint16_t itsCode = 0, itsAttributes = 0;
        tile(column + from, itsCode, itsAttributes);
        if (WholeTile(machine, which, itsCode, column + from)) {
            code = itsCode;
            attributes = itsAttributes;
        } else if (which == 0 && (by & 1)) {
            return false;
        }
        attributes = static_cast<uint16_t>(attributes ^ 0x20); // (flipped across)
        return true;
    }
    return false;
}

} // namespace cps2recomp::wide
