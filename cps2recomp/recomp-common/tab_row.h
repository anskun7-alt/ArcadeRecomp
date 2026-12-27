// SPDX-License-Identifier: GPL-3.0-only
// (ArcadeRecomp) A page's tabs in one row, between the two buttons of a controller that go through them: how far apart they are, and
// which of them are shown when there is no room for all. One and the same for the launcher's pages, the menu over its games
// (neogeo-launcher/src/arcade_look.cpp, tab_row) and the Capcom games' menu (menu_page.inc). Nothing here draws.
#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

namespace recomp {

struct TabRow {
    int first = 0, end = 0; // those that are shown
    float gap = 0;          // between two of them
    // wide: what each of them needs; shown: the one whose page it is, which always has its place; room: for the whole row; most and
    // least: the gap; mark: how wide the mark is that stands at an end where some are left out
    static TabRow Fit(const std::vector<float> &wide, int shown, float room, float most, float least, float mark) {
        const int count = static_cast<int>(wide.size());
        float all = 0;
        for (const float w : wide) {
            all += w;
        }
        const float gap = count > 1 ? std::min(most, (room - all) / static_cast<float>(count - 1)) : most;
        if (count < 2 || gap >= least) {
            return {0, count, gap};
        }
        // (those round the one shown, a side after the other)
        TabRow row{std::clamp(shown, 0, count - 1), 0, least};
        row.end = row.first + 1;
        float used = wide[static_cast<size_t>(row.first)];
        const auto fits = [&](int from, int to, float w) {
            return w + (from > 0 ? mark + least : 0) + (to < count ? mark + least : 0) <= room;
        };
        for (bool grows = true; grows;) {
            grows = false;
            if (row.end < count) {
                const float w = used + least + wide[static_cast<size_t>(row.end)];
                if (fits(row.first, row.end + 1, w)) {
                    used = w;
                    row.end++;
                    grows = true;
                }
            }
            if (row.first > 0) {
                const float w = used + least + wide[static_cast<size_t>(row.first - 1)];
                if (fits(row.first - 1, row.end, w)) {
                    used = w;
                    row.first--;
                    grows = true;
                }
            }
        }
        return row;
    }
};

} // namespace recomp
