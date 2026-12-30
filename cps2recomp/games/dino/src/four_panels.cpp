// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 cps2recomp contributors. Part of cps2recomp.
//
// Cadillacs and Dinosaurs' fourth player (four.cpp): the four panels, put together.
//
// The game draws its panels in the text screen (8-pixel tiles, a map of 64 x 64 at A5+2A's place, 908000; MAME's
// cps1.cpp has its layout): 16 columns for each of three players across the 48 the picture shows, at the top (the
// portrait, the lives and the score, the name, the health; under it the enemy last hit, its name and health) and at the
// bottom (the weapon held). The fourth's is drawn by the game the same, 16 columns on: columns 48-63, past the picture
// (the tables of places in the text screen by place, four.cpp). At the start of each frame (000572, when the board is
// given the text screen's place for it) the map is copied to video memory the game never uses (928000) with those rows
// made four panels of 12 columns, and the board given the copy's place. The game's own map is not changed: what it
// draws there a little at a time stays.
#include "four.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace cps2recomp::dino::four {

namespace {
    constexpr uint32_t kCopy = 0x928000;
    constexpr uint16_t kCopyPlace = 0x9280;
    constexpr int kWide = 12, kFrom = 16;

    struct Cell {
        uint16_t code = 0x0020, attributes = 0;
        bool Blank() const {
            return code == 0x0020; // (not 0000: the digit 0 of a place among the best scores)
        }
        bool Bar() const {
            return code >= 0x0900 && code < 0x0A00;
        }
    };
    uint32_t CellAt(int column, int row) {
        return static_cast<uint32_t>((row & 0x1F) + (column << 5) + ((row & 0x20) << 6)) * 4;
    }
    Cell Get(uint32_t map, int column, int row) {
        const uint32_t at = map + CellAt(column, row);
        return {Ram16(at), Ram16(at + 2)};
    }
    void Set(uint32_t map, int column, int row, Cell cell) {
        const uint32_t at = map + CellAt(column, row);
        SetRam16(at, cell.code);
        SetRam16(at + 2, cell.attributes);
    }

    // Words (letters, the small digits, the score's and the quotes' fonts), as against pictures (a portrait, an icon, the
    // big letters of two rows, a bar)
    bool Text(const Cell &cell) {
        return !cell.Blank() && (cell.code < 0x0080 || (cell.code >= 0x0120 && cell.code < 0x0200));
    }

    // A panel's row of 16 made 12, or two rows of big letters together (the same columns kept in both). In turn, till
    // 4 are gone, from the right: blanks at its end; the middle of a bar (a run of 4 or more of one picture's tile, or
    // of the health's: its end pieces stay); all but one of a run of blanks; a blank not between two words' letters. If two
    // words still do not fit (a name and its place among the best scores, the lives and a long score, a weapon's count
    // and its name), they are shown in turn (phase): the first, then the last at the row's end. Else what is last goes.
    void Squeeze(const Cell (*in)[kFrom], int rows, Cell (*out)[kWide], bool phase) {
        auto blank = [&](int n) {
            for (int r = 0; r < rows; r++) {
                if (!in[r][n].Blank()) {
                    return false;
                }
            }
            return true;
        };
        // (a word's letters: of big letters, any of them)
        auto text = [&](int n) { return n >= 0 && n < kFrom && (rows == 1 ? Text(in[0][n]) : !blank(n)); };
        // (a run of one picture's tile: not of letters or digits, a score's 0000 or 9999)
        auto same = [&](int a, int b) {
            return rows == 1 && !in[0][a].Blank() && !Text(in[0][a]) && in[0][a].code == in[0][b].code;
        };
        bool keep[kFrom];
        std::fill(std::begin(keep), std::end(keep), true);
        int need = kFrom - kWide;
        for (int n = kFrom - 1; n >= 0 && need > 0 && blank(n); n--) {
            keep[n] = false, need--;
        }
        for (int n = 0; rows == 1 && n < kFrom && need > 0;) {
            int end = n + 1;
            if (in[0][n].Bar()) {
                while (end < kFrom && in[0][end].Bar()) {
                    end++;
                }
            } else {
                while (end < kFrom && same(n, end)) {
                    end++;
                }
            }
            const int inside = end - n - 2; // (its middle: not its first and last)
            if ((in[0][n].Bar() || end - n >= 4) && inside >= 4) {
                const int drop = std::min(need, inside - 2);
                for (int k = 0; k < drop; k++) {
                    keep[n + 1 + (2 * k + 1) * inside / (2 * drop)] = false;
                }
                need -= drop;
            }
            n = end;
        }
        for (int n = kFrom - 1; n > 0 && need > 0; n--) {
            if (keep[n] && blank(n) && blank(n - 1) && keep[n - 1]) {
                keep[n] = false, need--;
            }
        }
        for (int n = kFrom - 1; n >= 0 && need > 0; n--) {
            if (keep[n] && blank(n)) {
                int left = n - 1, right = n + 1;
                while (left >= 0 && !keep[left]) {
                    left--;
                }
                while (right < kFrom && !keep[right]) {
                    right++;
                }
                if (!(text(left) && text(right))) {
                    keep[n] = false, need--;
                }
            }
        }
        bool turn = false; // (the last word shown alone, at the row's end)
        if (need > 0) {
            // (the words after what pictures begin the row: the last, and those before it; of big letters, the place
            // among the best scores and the letters entered)
            int first = 0;
            while (first < kFrom && (!keep[first] || (rows == 1 ? !text(first) : blank(first)))) {
                first++;
            }
            int last = kFrom - 1;
            while (last >= first && (!keep[last] || blank(last))) {
                last--;
            }
            int lastStart = last;
            while (lastStart > first && keep[lastStart - 1] && !blank(lastStart - 1)) {
                lastStart--;
            }
            if (lastStart > first) {
                for (int n = first; n < kFrom; n++) {
                    const bool inLast = n >= lastStart && n <= last;
                    if (keep[n] && (phase ? !inLast : inLast || n > last)) {
                        keep[n] = false;
                    }
                }
                if (!phase) {
                    // (and the blank before it)
                    for (int n = lastStart - 1; n >= first && keep[n] && blank(n); n--) {
                        keep[n] = false;
                    }
                }
                turn = phase && rows == 1; // (big letters: what is left, from the left)
                need = 0;
            }
        }
        for (int n = kFrom - 1; n >= 0 && need > 0; n--) {
            if (keep[n]) {
                keep[n] = false, need--;
            }
        }
        for (int r = 0; r < rows; r++) {
            Cell row[kWide];
            int k = 0;
            for (int n = 0; n < kFrom && k < kWide; n++) {
                if (keep[n]) {
                    row[k++] = in[r][n];
                }
            }
            for (int n = 0; n < kWide; n++) {
                out[r][n] = Cell{0x0020, in[r][kFrom - 1].attributes};
            }
            if (turn) {
                // (what pictures begin it, then the word at the end)
                int pictures = 0;
                while (pictures < k && !Text(row[pictures]) && !row[pictures].Blank()) {
                    pictures++;
                }
                for (int n = 0; n < pictures; n++) {
                    out[r][n] = row[n];
                }
                for (int n = pictures; n < k; n++) {
                    out[r][kWide - k + n] = row[n];
                }
            } else {
                for (int n = 0; n < k; n++) {
                    out[r][n] = row[n];
                }
            }
        }
    }

    // Whether the panels are what the top and bottom rows show: in play and between stages (and the stage's end), and as
    // a game ends (the best scores' entry where a panel was); not the stage's map before it (08: its picture and words
    // are in those rows) nor the best scores' table after a game (18)
    bool Panels() {
        const uint8_t step = Ram8(kStep);
        return step == 0x0C || (step >= 0x10 && step <= 0x16) || step == 0x1C;
    }
    // (the map's rows the picture shows of the panels, the text screen being 2 rows down: the top's, 34-38, and the
    // weapon's at the bottom; the rows above that, 56-59, are the game's band for words across the screen. Row 38, the
    // last enemy's health, is the top of the stage's end tally's portraits while that is on, A5+4E2.)
    constexpr const int (&kTop)[2] = kPanelTop, (&kBottom)[2] = kPanelBottom;
    constexpr int kTallyRow = 38;

    // Whether the panels are up: in play some panel has a portrait (0800-08FF), a choosing player's (0480-04BF), or big
    // letters (JOIN-IN, PUSH START, INSERT COIN: 0500-067F) in rows 34-37. Step 0C is the stages' story screens too
    // (the attract's opening, "Science had progressed...", and the scenes between stages), their words in those rows
    // (and their bands, 0680-069F) and nothing of the panels': left as they are.
    bool PanelsShown(uint32_t map) {
        for (int row = 34; row <= 37; row++) {
            for (int n = 0; n < 4 * kFrom; n++) {
                const uint16_t code = Get(map, n, row).code;
                if ((code >= 0x0480 && code < 0x04C0) || (code >= 0x0500 && code < 0x0680) || (code >= 0x0800 && code < 0x0900)) {
                    return true;
                }
            }
        }
        return false;
    }

    // A panel's rows while its player chooses a character in play: a portrait of 4 columns (0480-04BF), and beside it
    // in its columns 4-15 the name (its first letter of two rows) and the time left, a band and the character's words,
    // or a picture: 12 columns, all of it with the portrait left out
    bool Choosing(uint32_t map, int p) {
        const uint16_t code = Get(map, p * kFrom, 34).code;
        return code >= 0x0480 && code < 0x04C0;
    }

    // A choosing panel's row: its columns 4-15 (each keeping its evenness)
    void Choose(const Cell (&in)[kFrom], Cell (&out)[kWide]) {
        for (int n = 0; n < kWide; n++) {
            out[n] = in[kFrom - kWide + n];
        }
    }

    // A choosing panel's band (row 36: 0680 in its columns 4-15) over the character's words (row 37: letters and a
    // space)
    bool SkillWords(const Cell (&in)[2][kFrom]) {
        bool letter = false;
        for (int n = kFrom - kWide; n < kFrom; n++) {
            const uint16_t band = in[0][n].code, ch = in[1][n].code;
            if (band != 0x0680 || ch < 0x0020 || ch > 0x005A) {
                return false;
            }
            letter = letter || (ch >= 0x0041);
        }
        return letter;
    }
    void PutSkill(const Cell (&in)[2][kFrom], int p) {
        const Cell *words = in[1];
        int first = kFrom - kWide, last = kFrom - 1;
        while (first <= last && words[first].Blank()) {
            first++;
        }
        while (last >= first && words[last].Blank()) {
            last--;
        }
        int split = -1; // (the space nearest the middle)
        for (int n = first + 1; n < last; n++) {
            if (words[n].Blank() && (split < 0 || std::abs(2 * n - first - last) < std::abs(2 * split - first - last))) {
                split = n;
            }
        }
        // (the words' runs: the first over the second; one word alone on the lower row)
        int runs[2][2] = {{0, -1}, {first, last}};
        if (split >= 0) {
            runs[0][0] = first, runs[0][1] = split - 1;
            runs[1][0] = split + 1, runs[1][1] = last;
        }
        for (int r = 0; r < 2; r++) {
            Cell out[kWide];
            std::fill(std::begin(out), std::end(out), r == 0 ? in[0][kFrom - 1] : Cell{0x0020, words[kFrom - 1].attributes});
            const int from = runs[r][0], length = runs[r][1] - runs[r][0] + 1;
            // (from the panel's first column, under the name's big letter, as the game has them after the portrait;
            // the font's letters are the same in either column of a pair: the game's own words have them in both)
            for (int n = 0; n < length; n++) {
                out[n] = words[from + n];
            }
            for (int n = 0; n < kWide; n++) {
                Set(kCopy, p * kWide + n, 36 + r, out[n]);
            }
        }
    }

    // Big letters of two rows (JOIN-IN; PUSH START and INSERT COIN, pictures of 14; the best scores' place and the
    // letters entered): as near the panel's middle as its tiles' evenness lets, and as high as it can be: from its row
    // 34 where 34-35 have nothing (no score: the panel's player is not playing), else 36. Wider than a panel, the words
    // one under the other, both at once (rows 34-37, or 36-39). The next row to make, or 0 if there is nothing.
    int TwoLines(uint32_t map, const Cell (&in)[2][kFrom], int p) {
        auto blank = [&](int n) { return in[0][n].Blank() && in[1][n].Blank(); };
        int first = 0, last = kFrom - 1;
        while (first < kFrom && blank(first)) {
            first++;
        }
        while (last > first && blank(last)) {
            last--;
        }
        if (first >= kFrom) {
            return 0;
        }
        const bool fits = last - first + 1 <= kWide;
        // (where the second word begins: after the blank column nearest the middle; PUSH START has none, "START"
        // begins at its 7th)
        int split = -1;
        for (int n = first + 1; n < last; n++) {
            if (blank(n) && (split < 0 || std::abs(2 * n - first - last) < std::abs(2 * split - first - last))) {
                split = n;
            }
        }
        int end1, start2;
        if (fits) {
            end1 = last, start2 = -1;
        } else if (split >= 0) {
            end1 = split - 1, start2 = split + 1;
            while (end1 > first && blank(end1)) {
                end1--;
            }
            while (start2 < last && blank(start2)) {
                start2++;
            }
        } else if (in[0][1].code == 0x05CC || in[1][1].code == 0x05DC) {
            end1 = 6, start2 = 7;
        } else {
            return 0;
        }
        int top = 34;
        for (int n = 0; n < kFrom; n++) {
            if (!Get(map, p * kFrom + n, 34).Blank() || !Get(map, p * kFrom + n, 35).Blank()) {
                top = 36;
            }
        }
        const int lines[2][2] = {{first, end1}, {start2, last}};
        for (int l = 0; l < (fits ? 1 : 2); l++) {
            const int from = lines[l][0], length = lines[l][1] - from + 1;
            int at = (kWide - length) / 2;
            if ((at & 1) != (from & 1)) {
                at += at + length < kWide ? 1 : -1;
            }
            for (int r = 0; r < 2; r++) {
                for (int n = 0; n < kWide; n++) {
                    const int k = n - at;
                    const Cell cell = k >= 0 && k < length ? in[r][from + k] : Cell{0x0020, in[r][kFrom - 1].attributes};
                    Set(kCopy, p * kWide + n, top + 2 * l + r, cell);
                }
            }
        }
        if (fits) {
            // (the rows under it, if it went up, made blank)
            for (int r = top + 2; r <= 37; r++) {
                for (int n = 0; n < kWide; n++) {
                    Set(kCopy, p * kWide + n, r, Cell{0x0020, in[1][kFrom - 1].attributes});
                }
            }
        }
        return fits ? 38 : top + 4;
    }

    bool MakeCopy() {
        if (!Panels()) {
            return false;
        }
        const uint32_t map = static_cast<uint32_t>(Ram16(kVars + 0x2A)) << 8;
        if (map < kVideoRamLow || map + 0x4000 > kVideoRamHigh || map == kCopy) {
            return false;
        }
        if (Ram8(kStep) == 0x0C && !PanelsShown(map)) {
            return false;
        }
        std::memcpy(Ram(kCopy), Ram(map), 0x4000);
        TagPalette();
        // (words in turn about two seconds each; big letters' last, the letters entered, three of every four)
        const bool phase = (Ram16(kVars) >> 7) & 1, letters = ((Ram16(kVars) >> 6) & 3) != 0;
        const bool tally = Ram8(kVars + 0x4E2) != 0;
        const bool whole = FeatureOn("widescreen"); // (the rows kept whole as well)
        for (const int *rows : {kTop, kBottom}) {
            const int last = rows == kTop && tally ? kTallyRow - 1 : rows[1];
            for (int p = 0; p < 4; p++) {
                const bool choosing = rows == kTop && Choosing(map, p);
                for (int row = rows[0]; row <= last;) {
                    Cell in[2][kFrom], out[2][kWide];
                    for (int r = 0; r < 2; r++) {
                        for (int n = 0; n < kFrom; n++) {
                            in[r][n] = Get(map, p * kFrom + n, row + r);
                        }
                    }
                    if (rows == kTop && row == 36 && !tally && Ram8(Record(p) + kState) == 0x0A) {
                        // (the best scores' entry, its player's +A2 0A: its place in columns 0-5 and the letters in
                        // 8-13, 14 in all, each blinking: put where they are whatever is shown, so that nothing moves
                        // as they blink. The place over the letters, both in the middle, where rows 34-35 are blank
                        // (the game's over); else side by side, the two blank between left out.)
                        bool above = true;
                        for (int n = 0; n < kFrom; n++) {
                            above = above && Get(map, p * kFrom + n, 34).Blank() && Get(map, p * kFrom + n, 35).Blank();
                        }
                        for (int r = 0; r < 2; r++) {
                            for (int n = 0; n < kWide; n++) {
                                if (above) {
                                    const int k = n - 4;
                                    const Cell blank{0x0020, in[r][kFrom - 1].attributes};
                                    Set(kCopy, p * kWide + n, 34 + r, k >= 0 && k < 6 ? in[r][k] : blank);
                                    Set(kCopy, p * kWide + n, 36 + r, k >= 0 && k < 6 ? in[r][8 + k] : blank);
                                } else {
                                    Set(kCopy, p * kWide + n, row + r, in[r][n < 6 ? n : n + 2]);
                                }
                            }
                        }
                        row += 2;
                        continue;
                    }
                    if (choosing && row == 36 && SkillWords(in)) {
                        // (the character's words, two of twelve letters at most on row 37 under a band (row 36,
                        // 0680): one over the other, from the panel's left, so that panels side by side do not run
                        // into each other)
                        PutSkill(in, p);
                        row += 2;
                        continue;
                    }
                    if (choosing && row <= 37) {
                        // (the portrait left out)
                        Choose(in[0], out[0]);
                        for (int n = 0; n < kWide; n++) {
                            Set(kCopy, p * kWide + n, row, out[0][n]);
                        }
                        row++;
                        continue;
                    }
                    // (rows 36-37 together when they are big letters of two rows: no health bar, no words under it;
                    // the best scores' entry where the panel was, JOIN-IN, PUSH START, INSERT COIN)
                    bool bar = false, words = false;
                    for (int n = 0; n < kFrom; n++) {
                        bar = bar || in[0][n].Bar();
                        words = words || Text(in[1][n]);
                    }
                    const int count = row == 36 && row + 1 <= last && !bar && !words ? 2 : 1;
                    if (count == 2 && !tally) {
                        const int next = TwoLines(map, in, p);
                        if (next != 0) {
                            row = next;
                            continue;
                        }
                    }
                    Squeeze(in, count, out, count == 2 ? letters : phase);
                    for (int r = 0; r < count; r++) {
                        for (int n = 0; n < kWide; n++) {
                            Set(kCopy, p * kWide + n, row + r, out[r][n]);
                        }
                    }
                    row += count;
                }
            }
            for (int row = rows[0]; row <= rows[1]; row++) {
                if (!whole) {
                    break;
                }
                Set(kCopy, row - kWholeUp, kWholeMarks, Cell{static_cast<uint16_t>(row <= last ? kWholeMark : 0), 0});
            }
            for (int row = rows[0]; row <= last; row++) {
                for (int n = 0; whole && n < 4 * kFrom; n++) { // (for the wide picture)
                    Set(kCopy, n, row - kWholeUp, Get(map, n, row));
                }
                for (int n = 4 * kWide; n < 64; n++) {
                    Set(kCopy, n, row, Cell{});
                }
            }
        }
        return true;
    }
    // --- The opening's character select: a box for each player under the screen (rows 52-61, 16 columns each, the
    // fourth's drawn by the game 16 columns on, all but its frame and header). Made four of 12 columns: each its frame,
    // its header (its band, digit and "P": 10 of its 16), its name and its three skills (the words and the bars: 10),
    // and its words under them on two rows (the portrait left out); a box saying "PUSH START" (a picture of 14) says
    // it on two rows. The fourth's frame and header are the third's in its own palette, with a "4". Every tile keeps
    // its column's evenness (a tile of the text screen is drawn from one half of its graphics or the other by it).
    constexpr int kBoxes = 52, kBoxesEnd = 61;
    bool Boxes(uint32_t map) {
        return Ram8(kStep) == 0x04 && Get(map, 0, kBoxes).code == 0x0500 && Get(map, 32, kBoxes).code == 0x0500;
    }
    Cell Blank(Cell like) {
        return Cell{0x0020, like.attributes};
    }
    // A run of cells (from, its length) put in a row of the box (columns 1-10) as near its middle as its evenness lets
    void PutRun(Cell (&out)[12], const Cell *row, int from, int length) {
        length = std::min(length, 10);
        int at = 1 + (10 - length) / 2;
        if ((at & 1) != (from & 1)) {
            at += at + length <= 10 ? 1 : -1;
        }
        for (int n = 0; n < length; n++) {
            out[at + n] = row[from + n];
        }
    }
    void MakeBox(uint32_t map, int p) {
        const int from = p * 16, frame = p < 3 ? from : 32, to = p * 12;
        Cell in[kBoxesEnd + 1][16], fr[kBoxesEnd + 1][16];
        for (int row = kBoxes; row <= kBoxesEnd; row++) {
            for (int n = 0; n < 16; n++) {
                in[row][n] = Get(map, from + n, row);
                fr[row][n] = Get(map, frame + n, row);
                if (p == 3 && (fr[row][n].attributes & 0x1F) == 2) {
                    fr[row][n].attributes = static_cast<uint16_t>((fr[row][n].attributes & ~0x1F) | kBoxPalette);
                }
            }
        }
        if (p == 3 && BoxDigit()) {
            fr[53][5].code = fr[53][6].code = BoxDigitCode(), fr[53][7].code = 0x0FAA;
            fr[54][5].code = fr[54][6].code = static_cast<uint16_t>(BoxDigitCode() + 1), fr[54][7].code = 0x0FBA;
        }
        const bool pushStart = in[58][1].code == 0x05CC;
        // (a coin chute for each: one with no credits says "INSERT COIN", a picture of 13: INSERT 8, COIN 4)
        const bool insertCoin = in[58][1].code == 0x04C0;
        // (which blinks with another "INSERT COIN", of 10 from its column 3, 0620 on: on one line)
        const bool insertCoin2 = in[58][3].code == 0x0620;
        for (int row = kBoxes; row <= kBoxesEnd; row++) {
            Cell out[12];
            out[0] = fr[row][0];
            out[11] = fr[row][15];
            for (int k = 1; k <= 10; k++) {
                if (row == kBoxes || row == kBoxesEnd) {
                    out[k] = fr[row][k];
                } else if (row <= 54) {
                    out[k] = fr[row][k + 2];
                } else {
                    out[k] = Blank(in[row][k]);
                }
            }
            if (insertCoin2) {
                if (row == 57 || row == 58) { // (a row up: in the middle of the other's four)
                    PutRun(out, in[row + 1], 3, 10);
                }
            } else if (pushStart || insertCoin) {
                // ("PUSH" and its dot, 6 of the picture's 14, over "START", 8; "INSERT", 8, over "COIN", 4)
                if (row >= 56 && row <= 59) {
                    const Cell *line = in[row >= 58 ? row : row + 2];
                    if (row < 58) {
                        PutRun(out, line, 1, pushStart ? 6 : 8);
                    } else {
                        PutRun(out, line, pushStart ? 7 : 10, pushStart ? 8 : 4);
                    }
                }
            } else if (row >= 55 && row <= 58) {
                for (int k = 1; k <= 10; k++) {
                    out[k] = in[row][k + 4];
                }
            } else if (row == 59 || row == 60) {
                // (the words: the run of row 60, on one row if they fit, else broken at a space)
                const Cell *words = in[60];
                int first = 1, last = 14;
                while (first <= 14 && words[first].Blank()) {
                    first++;
                }
                while (last >= first && words[last].Blank()) {
                    last--;
                }
                const int length = last - first + 1;
                if (length > 0 && length <= 10) {
                    if (row == 60) {
                        PutRun(out, words, first, length);
                    }
                } else if (length > 10) {
                    int split = -1; // (the space nearest the middle that leaves both parts 10 or fewer)
                    for (int n = first + 1; n < last; n++) {
                        if (words[n].Blank() && n - first <= 10 && last - n <= 10 &&
                            (split < 0 || std::abs(2 * n - first - last) < std::abs(2 * split - first - last))) {
                            split = n;
                        }
                    }
                    if (split < 0) {
                        if (row == 60) {
                            PutRun(out, words, first, 10);
                        }
                    } else if (row == 59) {
                        PutRun(out, words, first, split - first);
                    } else {
                        PutRun(out, words, split + 1, last - split);
                    }
                }
            }
            for (int k = 0; k < 12; k++) {
                Set(kCopy, to + k, row, out[k]);
            }
        }
    }
    bool MakeBoxes() {
        const uint32_t map = static_cast<uint32_t>(Ram16(kVars + 0x2A)) << 8;
        if (map < kVideoRamLow || map + 0x4000 > kVideoRamHigh || map == kCopy || !Boxes(map)) {
            return false;
        }
        std::memcpy(Ram(kCopy), Ram(map), 0x4000);
        for (int p = 0; p < 4; p++) {
            MakeBox(map, p);
        }
        for (int row = kBoxes; row <= kBoxesEnd; row++) {
            for (int n = 48; n < 64; n++) {
                Set(kCopy, n, row, Cell{});
            }
        }
        return true;
    }

    // --- The title, one coin chute: "UP TO THREE PLAYERS" and a token for each (the text screen's rows 53-54, letters
    // of 2 x 2 tiles: the top's code, the bottom's 10 on; the tokens 0520 over 0530, a tile each, columns 42-44, two after the words) made
    // "UP TO FOUR PLAYERS" and four tokens, from the font's own letters, when the credits start four. Every tile keeps
    // its column's evenness.
    constexpr int kTitleRow = 53;
    bool MakeTitle() {
        const uint32_t map = static_cast<uint32_t>(Ram16(kVars + 0x2A)) << 8;
        // (the title in the attract, 00, and after a game is over, 18: its best scores, then the title)
        if ((Ram8(kStep) != 0x00 && Ram8(kStep) != 0x18) || map < kVideoRamLow || map + 0x4000 > kVideoRamHigh || map == kCopy) {
            return false;
        }
        // (09D7DA: one, two or three by how many the credits start, A5+46A, half of them when two coins start one,
        // A5+46C; three for three or more: four only for four or more)
        const int start = Ram8(kVars + 0x46C) != 0 ? Ram8(kVars + 0x46A) / 2 : Ram8(kVars + 0x46A);
        if (Ram8(kOneChute) == 0 || start < 4) {
            return false;
        }
        // ("THREE" at columns 14-23)
        constexpr uint16_t kThree[5] = {0x00EC, 0x00C2, 0x00E8, 0x00AC, 0x00AC};
        for (int n = 0; n < 5; n++) {
            if (Get(map, 14 + 2 * n, kTitleRow).code != kThree[n]) {
                return false;
            }
        }
        std::memcpy(Ram(kCopy), Ram(map), 0x4000);
        constexpr uint16_t kFour[4] = {0x00AE, 0x00E2, 0x00EE, 0x00E8}; // (F, O, U, R)
        for (int r = 0; r < 2; r++) {
            const int row = kTitleRow + r;
            Cell line[48];
            for (int n = 0; n < 48; n++) {
                line[n] = Get(map, n, row);
            }
            const Cell blank = line[0], token = line[42];
            Cell out[48];
            std::fill(std::begin(out), std::end(out), blank);
            for (int n = 2; n < 14; n++) { // ("UP TO ")
                out[n] = line[n];
            }
            for (int k = 0; k < 4; k++) {
                for (int half = 0; half < 2; half++) {
                    out[14 + 2 * k + half] = Cell{static_cast<uint16_t>(kFour[k] + half + 0x10 * r), line[14].attributes};
                }
            }
            for (int n = 24; n < 40; n++) { // (" PLAYERS")
                out[n - 2] = line[n];
            }
            for (int k = 0; k < 4; k++) {
                out[40 + k] = token; // (two after the words, as with three)
            }
            for (int n = 0; n < 48; n++) {
                Set(kCopy, n, row, out[n]);
            }
        }
        return true;
    }

    // --- The title, a coin chute for each: each one's words (PUSH START BUTTON or INSERT COIN, rows 52-55, on a band of
    // 0680/0690) in 15 columns from column 0, 16 and 33 (09D8AE, 09D8EE for each: its chute A6, A1 and A2 the places),
    // and its credits (row 60: 09D66A, 09D6C8, from columns 1, 17, 33). The fourth's drawn by the game the same, from
    // column 49 (past the screen's 48), from its own chute; and in the copy the four put in 12 columns each.
    constexpr int kChuteRow = 52, kChuteEnd = 60;
    constexpr int kChuteFrom[4] = {0, 16, 33, 49};
    bool WordsFour(M68K &c) { // 09D8EA, after the third's words
        if (g_four) {
            CallKeeping(c, 0x09D8EE, [&] { c.a[6] = kChute4, c.a[1] = 0x90B8D0, c.a[2] = 0x90B8E4; });
        }
        return false;
    }
    bool CreditsFour(M68K &c) { // 09D6B4 (bra to the third's credits)
        if (g_four) {
            CallKeeping(c, 0x09D6C8, [&] { c.a[1] = 0x90B8F0, c.d[0] = Ram8(kChute4 + 3), c.d[1] = Ram8(kChute4 + 1); });
        }
        return false;
    }
    bool Band(uint16_t code) {
        return code == 0x0020 || code == 0x0680 || code == 0x0690; // (not 0000: the digit 0)
    }
    bool MakeChutes() {
        const uint32_t map = static_cast<uint32_t>(Ram16(kVars + 0x2A)) << 8;
        if ((Ram8(kStep) != 0x00 && Ram8(kStep) != 0x18) || Ram8(kOneChute) != 0 || map < kVideoRamLow ||
            map + 0x4000 > kVideoRamHigh || map == kCopy) {
            return false;
        }
        // ("CREDIT" under each: its first letter at column 4, 20, 36)
        const uint16_t credit = Get(map, 4, kChuteEnd).code;
        if (Band(credit) || Get(map, 20, kChuteEnd).code != credit || Get(map, 36, kChuteEnd).code != credit) {
            return false;
        }
        std::memcpy(Ram(kCopy), Ram(map), 0x4000);
        Cell out[kChuteEnd + 1][64];
        for (int row = kChuteRow; row <= kChuteEnd; row++) {
            std::fill(std::begin(out[row]), std::end(out[row]), Cell{});
        }
        // Each block's lines: the words (big letters of two rows, 52-55; one of more than 10, START BUTTON and
        // INSERT COIN, as two, the second two rows down in rows 56-57, which have nothing, so that the four have a
        // column between) one under the other from one column, the widest in the middle; the credits' row (60) in
        // the middle. The words' letters are the same in either column of a pair (the game draws the third's from
        // an odd column, the others' from an even one); the credits' digits keep their column's evenness.
        struct Line {
            int row, count, first, length;
            Cell cells[2][15];
        };
        for (int p = 0; p < 4; p++) {
            const int to = p * 12;
            Line lines[6];
            int many = 0, widest = 0;
            for (int row = kChuteRow; row <= kChuteEnd;) {
                const int count = row < 56 ? 2 : 1;
                Cell in[2][15];
                for (int r = 0; r < count; r++) {
                    for (int n = 0; n < 15; n++) {
                        in[r][n] = Get(map, kChuteFrom[p] + n, row + r);
                    }
                    for (int n = 0; n < 12; n++) {
                        if (out[row + r][to + n].code == 0x0000 && (row + r < 56 || row + r > 57)) {
                            out[row + r][to + n] = in[r][0]; // (its band, or blank)
                        }
                    }
                }
                auto blank = [&](int n) {
                    for (int r = 0; r < count; r++) {
                        if (!Band(in[r][n].code)) {
                            return false;
                        }
                    }
                    return true;
                };
                int first = 0, last = 14;
                while (first <= 14 && blank(first)) {
                    first++;
                }
                while (last >= first && blank(last)) {
                    last--;
                }
                auto add = [&](int at, int from, int length) {
                    Line &l = lines[many++];
                    l = Line{at, count, from, std::min(length, 12), {}};
                    for (int r = 0; r < count; r++) {
                        std::copy(std::begin(in[r]), std::end(in[r]), l.cells[r]);
                    }
                    if (count == 2) {
                        widest = std::max(widest, l.length);
                    }
                };
                if (first <= last && many < 5) {
                    int split = -1;
                    if (count == 2 && last - first + 1 > 10) {
                        for (int n = first + 1; n < last; n++) {
                            if (blank(n) && (split < 0 || std::abs(2 * n - first - last) < std::abs(2 * split - first - last))) {
                                split = n;
                            }
                        }
                    }
                    if (split < 0) {
                        add(row, first, last - first + 1);
                    } else {
                        add(row, first, split - first);
                        add(row + 2, split + 1, last - split);
                    }
                }
                row += count;
            }
            for (int row = 56; row <= 57; row++) {
                for (int n = 0; n < 12; n++) {
                    out[row][to + n] = Cell{0x0020, Get(map, kChuteFrom[p], 54).attributes};
                }
            }
            const int left = (12 - widest) / 2;
            for (int k = 0; k < many; k++) {
                const Line &l = lines[k];
                int at = left;
                if (l.count == 1) {
                    at = (12 - l.length) / 2;
                    if (((to + at) & 1) != ((kChuteFrom[p] + l.first) & 1)) {
                        at += at + l.length < 12 ? 1 : -1;
                    }
                }
                for (int r = 0; r < l.count; r++) {
                    for (int n = 0; n < l.length; n++) {
                        out[l.row + r][to + at + n] = l.cells[r][l.first + n];
                    }
                }
            }
        }
        for (int row = kChuteRow; row <= kChuteEnd; row++) {
            for (int n = 0; n < 64; n++) {
                Set(kCopy, n, row, out[row][n]);
            }
        }
        return true;
    }

    bool ShowCopy(M68K &c) { // 000572, after the text screen's place is given to the board (800102)
        if (g_four && (MakeCopy() || MakeBoxes() || MakeTitle() || MakeChutes())) {
            c.nativeWrites++; // (as the game's own write: the picture drawn from the game's side is told, video/native.h)
            c.Write(0x800102, 1, kCopyPlace);
            c.nativeWrites--;
        }
        return false;
    }
} // namespace

void RegisterPanels() {
    AddHook(At(0x000572), "ShowCopy", ShowCopy);
    AddHook(At(0x09D8EA), "WordsFour", WordsFour);
    AddHook(At(0x09D6B4), "CreditsFour", CreditsFour);
}

} // namespace cps2recomp::dino::four

