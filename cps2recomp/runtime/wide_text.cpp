// SPDX-License-Identifier: GPL-3.0-only
// Part of cps2recomp, added by ArcadeRecomp.
#include "wide_text.h"

#include <cstdlib>
#include <cstring>

namespace cps2recomp::wide {

bool PanelToEdges(bool lookedAt) {
    static const char *const said = getenv("AG_CPS_BARS");
    return lookedAt ? !said || strcmp(said, "middle") != 0 : said && strcmp(said, "edges") == 0;
}

void SpreadText(uint8_t *map, int firstColumn, int firstRow, uint16_t blank, std::initializer_list<TextRows> rows) {
    // (the map's columns go down first, 32 rows of four bytes)
    constexpr int kColumns = 48, kOut = 8;
    const auto at = [](int column, int row) { return ((row & 0x1F) + ((column & 0x3F) << 5) + ((row & 0x20) << 6)) * 4; };
    for (const TextRows &r : rows) {
        for (int row = r.top + firstRow; row < r.bottom + firstRow; row++) {
            uint8_t line[kColumns][4];
            for (int c = 0; c < kColumns; c++) {
                memcpy(line[c], &map[at(c + firstColumn, row)], 4);
            }
            for (int c = 0; c < 64; c++) {
                uint8_t *to = &map[at(c, row)];
                to[0] = static_cast<uint8_t>(blank >> 8);
                to[1] = static_cast<uint8_t>(blank);
                to[2] = to[3] = 0;
            }
            for (int c = 0; c < kColumns; c++) {
                memcpy(&map[at(c + firstColumn + (c < r.left ? -kOut : c >= r.right ? kOut : 0), row)], line[c], 4);
            }
        }
    }
}

void PlaceText(uint8_t *map, int firstColumn, int firstRow, uint16_t blank, std::initializer_list<TextPiece> pieces) {
    constexpr int kColumns = 48, kRows = 28;
    const auto at = [](int column, int row) { return ((row & 0x1F) + ((column & 0x3F) << 5) + ((row & 0x20) << 6)) * 4; };
    for (int r = 0; r < kRows; r++) {
        int by[kColumns] = {};
        bool any = false;
        for (const TextPiece &p : pieces) {
            for (int c = p.from; r >= p.top && r < p.bottom && c < p.to; c++) {
                by[c] = p.by;
                any = true;
            }
        }
        if (!any) {
            continue;
        }
        const int row = r + firstRow;
        uint8_t line[kColumns][4];
        for (int c = 0; c < kColumns; c++) {
            memcpy(line[c], &map[at(c + firstColumn, row)], 4);
        }
        const auto empty = [blank](const uint8_t *tile) { return (tile[0] << 8 | tile[1]) == blank; };
        for (int c = 0; c < 64; c++) {
            uint8_t *to = &map[at(c, row)];
            to[0] = static_cast<uint8_t>(blank >> 8);
            to[1] = static_cast<uint8_t>(blank);
            to[2] = to[3] = 0;
        }
        for (int c = 0; c < kColumns; c++) {
            if (!empty(line[c])) { // (pieces may go over another's empty columns)
                memcpy(&map[at(c + firstColumn + by[c], row)], line[c], 4);
            }
        }
    }
}

} // namespace cps2recomp::wide
