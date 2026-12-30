// SPDX-License-Identifier: GPL-3.0-only
// Clean lines: a game's picture four times as large each way, closer to what its artists had in mind (how: ag_lines_draw.h).
// Both files are the same in neogeo-launcher/src (Neo Geo, consoles) and in cps2recomp/port (Capcom).
#pragma once

#include <cstdint>
#include <memory>

namespace ag::lines {

constexpr int kBy = 4;

class Picture {
public:
    Picture();
    ~Picture();
    // `from`: w x h points of four bytes, green the second one, `pitch` points from row to row. What it gives back is
    // kBy * w wide and kBy * h high and stays until the next call. Nothing while the PC is too slow for it: then the
    // game goes before, and its picture is drawn without.
    const uint32_t *draw(const uint32_t *from, int w, int h, int pitch);

private:
    struct Inside;
    std::unique_ptr<Inside> in_;
};

} // namespace ag::lines
