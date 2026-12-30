// SPDX-License-Identifier: GPL-3.0-only
// Clean lines: a game's picture four times as large each way, closer to what its artists had in mind. The dots with which
// they mixed two colours become the colour between them. Where the shades of one material follow each other in steps (skin,
// cloth, metal, sky) the steps become a slope; a fold, a line or a spot, darker or lighter than both its sides, stays. Then
// the picture is made twice as large, two times over, each new point taken along the edge there and not across it (the idea
// of Hyllian's Super-xBR). And where two materials meet, the border between them is followed from point to point, as a line
// or a curve, and drawn again along its course. Nothing of the game changes, only how it is shown. The steps: ag_lines_steps.h.
// For present.cpp alone, in neogeo-launcher/src (Neo Geo, consoles) and in cps2recomp/port (Capcom): the same files in both.
#pragma once

#include "ag_lines.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>
#include <immintrin.h>

namespace ag::lines {
// the same work by so many threads: each starts the next, and waits for it at the end
inline void together(int hands, void (*work)(void *, int), void *on, int k = 0)
{
    std::thread next; if (k + 1 < hands) next = std::thread([=] { together(hands, work, on, k + 1); });
    work(on, k);
    if (next.joinable()) next.join();
}
}

#define AG_LINES_BYTES 16
#define AG_LINES_NAME eight
#include "ag_lines_steps.h"
#undef AG_LINES_BYTES
#undef AG_LINES_NAME
#pragma GCC push_options
#pragma GCC target("avx2")
#define AG_LINES_BYTES 32
#define AG_LINES_NAME sixteen
#include "ag_lines_steps.h"
#undef AG_LINES_BYTES
#undef AG_LINES_NAME
#pragma GCC pop_options

namespace ag::lines {

struct Picture::Inside {
    std::unique_ptr<eight::Maker> eight;       // one of the two, for this PC's processor
    std::unique_ptr<sixteen::Maker> sixteen;
    std::vector<uint32_t> before, out;         // the game's picture that was drawn last, and what became of it
    int w = 0, h = 0;
    double took = 0;                           // milliseconds for a picture, of late
    int drawn = 0, rest = 0, tries = 0;        // pictures drawn; so many still without (the PC had no time for it); how often that was
};
Picture::Picture() : in_(std::make_unique<Inside>()) {}
Picture::~Picture() = default;

const uint32_t *Picture::draw(const uint32_t *from, int w, int h, int pitch)
{
    Inside &in = *in_;
    if (in.rest > 0) { in.rest--; return nullptr; }
    const size_t row = (size_t)w;
    bool same = in.w == w && in.h == h;        // (many games change their picture only every second time)
    for (int y = 0; same && y < h; y++) same = !std::memcmp(&in.before[(size_t)y * row], from + (size_t)y * (size_t)pitch, row * 4);
    if (same) return in.out.data();
    const auto began = std::chrono::steady_clock::now();
    in.before.resize(row * (size_t)h); in.out.resize(row * (size_t)h * kBy * kBy); in.w = w; in.h = h;
    for (int y = 0; y < h; y++) std::memcpy(&in.before[(size_t)y * row], from + (size_t)y * (size_t)pitch, row * 4);
    if (!in.eight && !in.sixteen) { if (__builtin_cpu_supports("avx2")) in.sixteen = std::make_unique<sixteen::Maker>(); else in.eight = std::make_unique<eight::Maker>(); }
    const int hands = std::clamp((int)std::thread::hardware_concurrency() / 2, 1, 4);
    if (!(in.sixteen ? in.sixteen->draw(in.before.data(), w, h, w, hands, in.out.data()) : in.eight->draw(in.before.data(), w, h, w, hands, in.out.data()))) { in.w = 0; in.rest = 600; return nullptr; }
    const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    in.took += (std::min(took, 40.0) - in.took) / 64;
    if (++in.drawn > (in.tries ? 40 : 300) && in.took > 9) { in.rest = 600 << std::min(in.tries++, 5); in.drawn = 0; in.took = 0; in.w = 0; }
    return in.out.data();
}

} // namespace ag::lines
