// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// The native interface's records (docs/NATIVE_VIDEO.md; native.h has how they are made and compared)
#pragma once

#include "../machine/romset.h"

#include <cstdint>
#include <cstdio>

namespace cps2recomp {

namespace native_video {

    // A pixel's marks (PictureOptions: markObjects with panelObject, markFront): the panel's, in front of the fighters
    constexpr uint8_t kPanelPixel = 1, kFrontPixel = 2;

    // The palette has six pages of 512 colours: objects, scroll screens 1-3, and two for stars
    constexpr int kPages = 6, kPageColours = 0x200;

    // An upload of the palette: the board takes these pages of colours (a colour is 4 bits each of brightness,
    // red, green, blue) from the game's buffer; the pages not taken keep the colours they had
    struct PaletteUpload {
        uint8_t pages = 0;   // bit n: page n is taken
        uint32_t source = 0; // where the buffer is (the 68000's address)
        uint16_t colours[kPages][kPageColours] = {};
        bool operator==(const PaletteUpload &) const = default;
        // (what of it differs from another, for a report)
        void Describe(const PaletteUpload &other, FILE *out) const;
    };

    // The object list the board draws a frame from: 1,024 entries of four words (x, with the entry's priority in
    // its top bits; y; tile; attributes), as the game's code put them, and what the game's code said of all of them:
    // the priority control and the offsets across and down
    constexpr int kObjectWords = 0x1000;
    // CPS+ (machine/romset.h, Board::plus): the bit of an entry's y word, which the board does not use, that the lists kept
    // here have the entry's extra tile bit in; the bit of a scroll tile's attributes; and the half of the graphics both name
    constexpr uint16_t kSecondHalf = 0x1000, kScrollSecondHalf = 0x200;
    constexpr uint32_t kHalfBytes = 0x2000000;
    inline uint16_t WithSecondHalf(uint16_t y, uint8_t second) {
        return static_cast<uint16_t>((y & ~kSecondHalf) | (second ? kSecondHalf : 0));
    }
    // An entry's first tile: its tile word and the two bits in its y word (a CPS+'s three)
    inline uint32_t FirstTile(uint16_t tile, uint16_t y, bool plus) {
        return tile + ((y & 0x6000u) << 3) + (plus ? (static_cast<uint32_t>(y) & kSecondHalf) << 6 : 0);
    }
    // The tile `cx` across and `cy` down in an entry's block: a plain block wraps within its row of sixteen tiles, flipped
    // ones do not; on a CPS+ all do, and no block leaves its 65,536 tiles (cps2plus.cpp's cps2_sprite_code)
    inline uint32_t BlockTile(uint32_t first, int cx, int cy, bool flipped, bool plus) {
        const uint32_t down = 0x10u * static_cast<uint32_t>(cy);
        if (plus) {
            const uint32_t row = (first + down) & 0xFFFF;
            return (first & ~0xFFFFu) | (row & 0xFFF0) | ((row + static_cast<uint32_t>(cx)) & 0xF);
        }
        return !flipped ? (first & ~0xFu) + ((first + static_cast<uint32_t>(cx)) & 0xF) + down : first + static_cast<uint32_t>(cx) + down;
    }
    // What PictureOptions::object says of a piece of the panel that is to go to the wide picture's edges: above and below the
    // fight, what is left of the board's middle goes left and what is right of it right; the clock, and the words in the
    // middle of the screen, stay. PanelSide: which way (-1, 0, 1), from the middle of the entry's block in the picture.
    // kToEdgesHigh: in a game with the high score between the players' own in the top row: it stays too (PanelSide: -2, 2).
    // kToEdgesHalf: a word on a bar that is drawn longer: it goes half as far, to the bar's middle.
    constexpr int kToEdges = 0x4000, kToEdgesHigh = 0x4001, kToEdgesHalf = 0x4002;
    // A bar of the panel, drawn longer in the wide picture so that it goes from the picture's edge to the clock as the board's
    // does. In the board's lines and columns (the picture's edges are -64 and 448) once its pieces are where the panel's go:
    // on the lines `top` up to `bottom`, columns `from` up to `fromEnd` are drawn over `to` up to `toEnd`; what is beside
    // them, from `area` up to `areaEnd`, stays beside them. `tile` up to `tileEnd`: a bar on the text screen, its tiles.
    struct PanelBar {
        int16_t top, bottom, area, areaEnd, from, fromEnd, to, toEnd;
        uint16_t tile = 0, tileEnd = 0;
    };
    // Pieces beside the clock, which stay there: those with their middle on these lines, no further than `reach` from the
    // picture's middle
    struct PanelInner {
        int16_t top, bottom, reach;
    };
    struct PanelShape {
        const PanelBar *bars;
        int count;
        const PanelInner *inner = nullptr;
        int inners = 0;
    };
    inline const PanelBar *BarAt(const PanelShape *shape, int line, int column) {
        for (int n = 0; shape && n < shape->count; n++) {
            const PanelBar &b = shape->bars[n];
            if (line >= b.top && line < b.bottom && column >= b.area && column < b.areaEnd) {
                return &b;
            }
        }
        return nullptr;
    }
    // Where a bar's column starts in the longer one (the next one's start is its end)
    inline int BarColumn(const PanelBar &b, int column) {
        return column < b.from      ? column + b.to - b.from
               : column >= b.fromEnd ? column + b.toEnd - b.fromEnd
                                     : b.to + (column - b.from) * (b.toEnd - b.to) / (b.fromEnd - b.from);
    }
    // The picture's columns that column `px` of a piece on a bar goes over, first and last + 1 (`side`: the added columns)
    inline void BarPixel(const PanelShape *shape, int line, int side, int px, int &first, int &end) {
        const PanelBar *b = BarAt(shape, line, px - side);
        first = b ? BarColumn(*b, px - side) + side : px;
        end = b ? BarColumn(*b, px - side + 1) + side : px + 1;
    }
    inline int PanelSide(int x, int y, const PanelShape *shape) {
        constexpr int kTop = 84, kBottom = 176, kMiddle = 192, kClock = 24, kHigh = 70, kHighRow = 20;
        x = ((x + 256) & 0x3FF) - 256;
        y = ((y + 256) & 0x3FF) - 256;
        if ((y >= kTop && y < kBottom) || (y < kTop && x > kMiddle - kClock && x < kMiddle + kClock)) {
            return 0;
        }
        for (int n = 0; shape && n < shape->inners; n++) {
            const PanelInner &i = shape->inner[n];
            if (y >= i.top && y < i.bottom && x > kMiddle - i.reach && x < kMiddle + i.reach) {
                return 0;
            }
        }
        const int way = y < kHighRow && x > kMiddle - kHigh && x < kMiddle + kHigh ? 2 : 1;
        return x < kMiddle ? -way : way;
    }
    inline int PanelShift(int shift, int panelSide, int pictureSide) {
        if (shift != kToEdges && shift != kToEdgesHigh && shift != kToEdgesHalf) {
            return shift;
        }
        const bool stays = panelSide == 0 || (shift == kToEdgesHigh && (panelSide == 2 || panelSide == -2));
        const int most = (pictureSide < 64 ? pictureSide : 64) / (shift == kToEdgesHalf ? 2 : 1);
        return stays ? 0 : panelSide < 0 ? -most : most;
    }
    // Whether a piece's pixels follow the longer bars (`shift`: what the game's sources said of it)
    inline bool OnBars(const PanelShape *shape, int shift, int moved) {
        return shape && moved != 0 && (shift == kToEdges || shift == kToEdgesHigh);
    }

    struct ObjectList {
        uint16_t words[kObjectWords] = {};
        uint16_t priority = 0, xOffset = 0, yOffset = 0;
        // (a game with another set's graphics, Vampire Savior Definitive's: which entries are drawn from them,
        // Machine::objectsFromExtra)
        uint8_t fromExtra[kObjectWords / 4] = {};
        bool operator==(const ObjectList &) const = default;
        void Describe(const ObjectList &other, FILE *out) const;
    };

    // What the CPS-2's picture is drawn from on a line, but for the palette (taken at its upload) and the object list
    // (taken as the frame starts): where the three scroll screens' maps are and where each is scrolled to; the row
    // scroll's table, the place in it and whether it is on (the video control); the layers' order and which are on
    // (the layer control); and the objects' offsets. Its words are the registers'.
    struct Layers {
        uint16_t maps[3] = {}, rows = 0, scroll[3][2] = {}, rowOffset = 0, videoControl = 0, layerControl = 0;
        uint16_t xOffset = 0, yOffset = 0;
        uint16_t masks[4] = {}; // (a CPS-1's: its four priority masks, the pens of a screen in front of the objects)
        bool operator==(const Layers &) const = default;
        void Describe(const Layers &other, FILE *out) const;
    };

    // What a game's sources set on the picture (Video's members of the same names, video.h: a wider picture, its
    // screens and objects moved, tiles beyond the board's columns, holes filled, objects hidden or changed, marks, the
    // layers drawn), which the picture drawn from the records follows as video.cpp does
    struct PictureOptions {
        int side = 0;
        int scroll[3] = {0, 0, 0};
        const int16_t *rows = nullptr;
        int (*object)(uint32_t tile, uint16_t attributes, int entry) = nullptr;
        bool (*tile)(int which, int column, int row, int at, uint16_t &code, uint16_t &attributes) = nullptr;
        bool fillHoles = false;
        const PanelShape *panel = nullptr; // (the panel's longer bars)
        const uint8_t *textMap = nullptr; // (scroll screen 0's map, drawn in place of the one in video RAM: Video::Wide::text)
        bool signedCps1X = false; // keep software sprite positions beyond the edges of the 512-column raster
        bool (*hideObject)(uint32_t tile, uint16_t attributes) = nullptr;
        void (*objectsTaken)(uint16_t *list, int &last) = nullptr;
        void (*fuller)(uint16_t *list, int &last) = nullptr;
        bool markObjects = false;
        unsigned markLayers = 0;
        unsigned layerMask = 0xF;
        bool (*panelObject)(uint32_t tile, uint16_t attributes) = nullptr;
        bool markFront = false;
        unsigned frontLevel = 0;
        // (the scene export's, port/scene.h: each pixel's front object, 1 + its entry (0 none), lines of the picture's width)
        uint16_t *objectEntries = nullptr;
    };

    // The board's side: the upload the palette chip makes now, from its registers and video RAM
    // (as Video::CopyPalette reads them)
    PaletteUpload DecodePalette(const uint8_t *videoRam, const uint16_t *cpsA, const uint16_t *cpsB, const Board &board);
    // ... the object list it takes, from the bank of object memory it latches and the object registers
    // (`second`: a CPS+'s, a byte an entry, whose tiles are in the second 32 MB of graphics: kept in the entry as
    // kSecondHalf)
    ObjectList DecodeObjects(const uint8_t *bank, const uint16_t *objectRegs, const uint8_t *fromExtra = nullptr,
                             const uint8_t *second = nullptr);
    // ... the layers a line is drawn with, from CPS-A's and CPS-B's registers and the object registers (the game's side
    // makes them the same way, from what the game said to each)
    Layers DecodeLayers(const uint16_t *cpsA, const uint16_t *cpsB, const uint16_t *objectRegs, uint8_t layerControl,
                        const uint8_t *masks = nullptr);
    // A CPS-1's object list: 256 entries in video RAM where CPS-A's first register says (Video::LatchObjectsCps1); the
    // rest of the record's words 0
    // (base and kept: as Video::LatchObjectsCps1's)
    ObjectList DecodeObjectsCps1(const uint8_t *videoRam, const uint16_t *cpsA, int base = -1, const uint8_t *kept = nullptr);

    // The game's side: a buffer of colours in video RAM as the game left it
    // (`pages` and the buffer's place as the game's code works them out)
    PaletteUpload GamePalette(const uint8_t *videoRam, uint32_t source, uint8_t pages);

    // The registers the game's code talks to the video through: the object registers (400000-40000B), the object
    // bank (8040E0), CPS-A and CPS-B (at 8001xx, and again at 8041xx)
    bool IsVideoRegister(uint32_t address);

} // namespace native_video

} // namespace cps2recomp
