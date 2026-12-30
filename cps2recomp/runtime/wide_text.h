// SPDX-License-Identifier: GPL-3.0-only
// Part of cps2recomp, added by ArcadeRecomp.
//
// The bars, names, scores and the clock of a game that writes them on its text screen (scroll 1), in a wide picture: the
// left player's go to the left edge and the right one's to the right, the clock stays in the middle. Only the copy the
// picture is drawn from changes (Video::Wide::text).
#pragma once

#include "../video/records.h"

#include <cstdint>
#include <initializer_list>

namespace cps2recomp::wide {

// In the picture's rows of 8 lines from `top` up to `bottom`, the board's columns of 8 (0-47) before `left` are drawn 64
// further left, and those from `right` on 64 further right
struct TextRows {
    int top, bottom, left, right;
};
// Whether the panel goes to the wide picture's edges: in a game it was looked at in, unless AG_CPS_BARS=middle; in one it was
// not (no copy was at hand), only with AG_CPS_BARS=edges. PanelPlace: what a game's Video::Wide::object says of its panel
bool PanelToEdges(bool lookedAt);
inline int PanelPlace(bool lookedAt) {
    return PanelToEdges(lookedAt) ? native_video::kToEdges : 0;
}
// The same with a place for each piece: the board's columns `from` up to `to` go `by` columns to the right (less than 0: to the
// left), those not named stay
struct TextPiece {
    int top, bottom, from, to, by;
};
// The tile at one of the board's columns and rows of 8
inline int TextTile(const uint8_t *map, int column, int row, int c, int r) {
    const uint8_t *tile = &map[(((r + row) & 0x1F) + (((c + column) & 0x3F) << 5) + (((r + row) & 0x20) << 6)) * 4];
    return tile[0] << 8 | tile[1];
}
void PlaceText(uint8_t *map, int column, int row, uint16_t blank, std::initializer_list<TextPiece> pieces);
// The panel's longer bars (`shape`), where the panel goes to the edges
inline const native_video::PanelShape *PanelBars(const native_video::PanelShape &shape) {
    return PanelToEdges(true) ? &shape : nullptr;
}
void SpreadText(uint8_t *map, int column, int row, uint16_t blank, std::initializer_list<TextRows> rows);

} // namespace cps2recomp::wide
