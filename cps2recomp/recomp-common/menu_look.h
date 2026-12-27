// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of recomp-common: https://github.com/tmcleroy/recomp-common
//
// The tabbed menu's look (its window look and its CRT look: sizes, colours, the host's font or the dot font), shared
// with what draws over the game in the menu's place (button_panel.h) so that it looks like the menu. Header only.
#pragma once

#include "menu.h"
#include "text.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace recomp::menu_look {
using text::Canvas;
using text::Color;

inline uint32_t Packed(Color c) {
    return static_cast<uint32_t>(c.a) << 24 | static_cast<uint32_t>(c.b) << 16 | static_cast<uint32_t>(c.g) << 8 | c.r;
}

// A rectangle with its corners rounded by r
inline void FillRound(const Canvas &canvas, float x, float y, float w, float h, float r, Color c) {
    // (on whole pixels, each corner's by how much of it the round covers: a smooth edge)
    const float x1 = std::round(x + w), y1 = std::round(y + h);
    x = std::round(x), y = std::round(y), w = x1 - x, h = y1 - y;
    r = std::min({r, w / 2, h / 2});
    const int n = static_cast<int>(std::ceil(r));
    if (r < 1) {
        canvas.Fill(x, y, w, h, c);
        return;
    }
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < n; k++) {
            const float dx = r - (k + 0.5f), dy = r - (i + 0.5f);
            Color part = c;
            part.a = static_cast<uint8_t>(c.a * std::clamp(r - std::sqrt(dx * dx + dy * dy) + 0.5f, 0.0f, 1.0f));
            if (!part.a) {
                continue;
            }
            // (a round as wide as the shape: its middle column or row once)
            const bool right = w - k - 1 > k, below = h - i - 1 > i;
            canvas.Fill(x + k, y + i, 1, 1, part);
            if (right) {
                canvas.Fill(x + w - k - 1, y + i, 1, 1, part);
            }
            if (below) {
                canvas.Fill(x + k, y + h - i - 1, 1, 1, part);
            }
            if (right && below) {
                canvas.Fill(x + w - k - 1, y + h - i - 1, 1, 1, part);
            }
        }
    }
    canvas.Fill(x + n, y, w - 2 * n, n, c);
    canvas.Fill(x + n, y + h - n, w - 2 * n, n, c);
    canvas.Fill(x, y + n, w, h - 2 * n, c);
}

// A frame of thickness t inside the rectangle
inline void Ring(const Canvas &canvas, float x, float y, float w, float h, float t, Color c) {
    canvas.Fill(x, y, w, t, c);
    canvas.Fill(x, y + h - t, w, t, c);
    canvas.Fill(x, y + t, t, h - 2 * t, c);
    canvas.Fill(x + w - t, y + t, t, h - 2 * t, c);
}

// (ArcadeRecomp) Arcade Games' slanted AG, 47 * s wide and 27 * s high from x, y: the launcher's points
// (neogeo-launcher/src/arcade_look.cpp, ag_mark)
inline void AgMark(const Canvas &canvas, float x, float y, float s, Color c) {
    const auto part = [&](float px, float py, float w, float h, float slant) {
        const float top = y + (py - 22) * s;
        for (float row = std::round(top); row < std::round(top + h * s); row++) {
            const float l = x + (px - 18 - slant * std::clamp((row + 0.5f - top) / (h * s), 0.0f, 1.0f)) * s, r = l + w * s;
            Color edge = c;
            canvas.Fill(std::floor(l) + 1, row, std::floor(r) - std::floor(l) - 1, 1, edge);
            edge.a = static_cast<uint8_t>(255 * (std::floor(l) + 1 - l));
            canvas.Fill(std::floor(l), row, 1, 1, edge);
            edge.a = static_cast<uint8_t>(255 * (r - std::floor(r)));
            canvas.Fill(std::floor(r), row, 1, 1, edge);
        }
    };
    part(34, 22, 7, 27, 16);
    const float bars[][4] = {{36, 22, 6, 27}, {29, 38, 9, 5}, {45, 22, 20, 6}, {45, 22, 6, 27}, {41, 43, 19, 6}, {51, 33, 11, 5}, {56, 33, 6, 16}};
    for (const auto &bar : bars) {
        part(bar[0], bar[1], bar[2], bar[3], bar[3] * 0.2f);
    }
}

// Text in the host's font or the dot font: sizes are the dot font's dots (a capital is 7 of them)
struct Type {
    const Canvas &canvas;
    const recomp::MenuFont *font;
    float Width(const std::string &s, float dot) const {
        return font ? font->Width(s.c_str(), 7 * dot) : text::TextWidth(s.c_str(), dot);
    }
    void Draw(float x, float y, float dot, Color c, const std::string &s) const {
        if (font) {
            font->Draw(canvas.pixels, canvas.width, canvas.height, x, y, 7 * dot, Packed(c), s.c_str());
        } else {
            canvas.Chars(std::round(x), std::round(y), dot, s.c_str(), s.size(), c);
        }
    }
    // Lines of at most `width`, broken at spaces
    std::vector<std::string> Wrap(const std::string &s, float dot, float width) const {
        std::vector<std::string> lines;
        std::string line;
        size_t at = 0;
        while (at < s.size()) {
            size_t end = s.find(' ', at);
            if (end == std::string::npos) {
                end = s.size();
            }
            const std::string word = s.substr(at, end - at);
            const std::string longer = line.empty() ? word : line + " " + word;
            if (!line.empty() && Width(longer, dot) > width) {
                lines.push_back(line);
                line = word;
            } else {
                line = longer;
            }
            at = end + 1;
        }
        if (!line.empty()) {
            lines.push_back(line);
        }
        return lines;
    }
    // Cut short with ".." to fit `width`
    std::string Fit(std::string s, float dot, float width) const {
        if (Width(s, dot) <= width) {
            return s;
        }
        while (s.size() > 1 && Width(s + "..", dot) > width) {
            s.pop_back();
            while (s.size() > 1 && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) {
                s.pop_back();
            }
        }
        return s + "..";
    }
    // Alpha-blend a scratch buffer into `canvas` at (dstX, dstY), clipped to canvas bounds
    void Composite(const std::vector<uint32_t> &buf, int bw, int bh, int dstX, int dstY) const {
        const int x0 = std::max(0, -dstX), y0 = std::max(0, -dstY);
        const int x1 = std::min(bw, canvas.width - dstX), y1 = std::min(bh, canvas.height - dstY);
        for (int py = y0; py < y1; py++) {
            uint32_t *dst = canvas.pixels + static_cast<size_t>(dstY + py) * canvas.width + dstX;
            const uint32_t *src = buf.data() + static_cast<size_t>(py) * bw;
            for (int px = x0; px < x1; px++) {
                const uint32_t s = src[px];
                const uint32_t a = s >> 24;
                if (!a) {
                    continue;
                }
                if (a == 255) {
                    dst[px] = s;
                    continue;
                }
                const uint32_t d = dst[px];
                const uint32_t inv = 255 - a;
                const uint32_t r = ((s & 0xFF) * a + (d & 0xFF) * inv) / 255;
                const uint32_t g = (((s >> 8) & 0xFF) * a + ((d >> 8) & 0xFF) * inv) / 255;
                const uint32_t b = (((s >> 16) & 0xFF) * a + ((d >> 16) & 0xFF) * inv) / 255;
                dst[px] = 0xFF000000u | (b << 16) | (g << 8) | r;
            }
        }
    }
    // Single-line text clipped to [x, x + maxWidth], horizontally scrolled by `elapsed` seconds when wider than
    // `maxWidth` (pauses at start and end so both ends are readable). Fits: drawn normally.
    void DrawMarquee(float x, float y, float maxWidth, float dot, Color c, const std::string &s, double elapsed, float speedPx = 0) const {
        if (maxWidth <= 0) {
            return;
        }
        const float full = Width(s, dot);
        if (full <= maxWidth) {
            Draw(x, y, dot, c, s);
            return;
        }
        const float overflow = full - maxWidth;
        const float speed = speedPx > 0 ? speedPx : std::max(24.0f, 22.0f * dot);
        constexpr double kPauseStart = 1.0, kPauseEnd = 1.0;
        const double travel = overflow / speed;
        const double cycle = kPauseStart + travel + kPauseEnd;
        const double t = elapsed > 0 ? std::fmod(elapsed, cycle) : 0.0;
        float offset = 0;
        if (t > kPauseStart) {
            offset = t < kPauseStart + travel ? static_cast<float>((t - kPauseStart) * speed) : overflow;
        }
        const int clipW = std::max(1, static_cast<int>(std::ceil(maxWidth)));
        const int padTop = std::max(2, static_cast<int>(std::ceil(3 * dot)));
        const int clipH = std::max(1, static_cast<int>(std::ceil(text::kLineHeight * dot)) + padTop + 2);
        std::vector<uint32_t> buf(static_cast<size_t>(clipW) * clipH, 0u);
        const Canvas sub{buf.data(), clipW, clipH};
        const Type subType{sub, font};
        subType.Draw(-offset, static_cast<float>(padTop), dot, c, s);
        Composite(buf, clipW, clipH, static_cast<int>(std::round(x)), static_cast<int>(std::round(y)) - padTop);
    }
    // Multi-line text clipped vertically to [y, y + maxHeight], scrolling smoothly from top to bottom when taller
    // than `maxHeight`. Returns true if the text overflowed (and therefore scrolls).
    bool DrawScrolledLines(float x, float y, float maxWidth, float maxHeight, float dot, float lineStep, Color c,
                           const std::vector<std::string> &lines, double elapsed, float speedPx = 0) const {
        if (lines.empty() || maxWidth <= 0 || maxHeight <= 0) {
            return false;
        }
        const float totalH = static_cast<float>(lines.size() - 1) * lineStep + text::kLineHeight * dot;
        if (totalH <= maxHeight) {
            float yy = y;
            for (const std::string &line : lines) {
                Draw(x, yy, dot, c, line);
                yy += lineStep;
            }
            return false;
        }
        const float overflow = totalH - maxHeight;
        const float speed = speedPx > 0 ? speedPx : std::max(14.0f, 10.0f * dot);
        constexpr double kPauseStart = 2.0, kPauseEnd = 1.5;
        const double travel = overflow / speed;
        const double cycle = kPauseStart + travel + kPauseEnd;
        const double t = elapsed > 0 ? std::fmod(elapsed, cycle) : 0.0;
        float offset = 0;
        if (t > kPauseStart) {
            offset = t < kPauseStart + travel ? static_cast<float>((t - kPauseStart) * speed) : overflow;
        }
        const int padTop = std::max(2, static_cast<int>(std::ceil(3 * dot)));
        const int clipW = std::max(1, static_cast<int>(std::ceil(maxWidth)));
        const int clipH = std::max(1, static_cast<int>(std::ceil(maxHeight))) + padTop;
        std::vector<uint32_t> buf(static_cast<size_t>(clipW) * clipH, 0u);
        const Canvas sub{buf.data(), clipW, clipH};
        const Type subType{sub, font};
        float yy = static_cast<float>(padTop) - offset;
        for (const std::string &line : lines) {
            if (yy + lineStep >= 0 && yy <= static_cast<float>(clipH) + 4 * dot) {
                subType.Draw(0, yy, dot, c, line);
            }
            yy += lineStep;
        }
        Composite(buf, clipW, clipH, static_cast<int>(std::round(x)), static_cast<int>(std::round(y)) - padTop);
        return true;
    }
};

// In capitals (the CRT look's): ASCII's letters and Latin-1's accented ones (UTF-8 C3 A0-BE, but for the sign of
// division, F7)
inline std::string Capitals(std::string s) {
    for (size_t i = 0; i < s.size(); i++) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 'a' && c <= 'z') {
            s[i] = static_cast<char>(c - 'a' + 'A');
        } else if (c == 0xC3 && i + 1 < s.size()) {
            const unsigned char next = static_cast<unsigned char>(s[i + 1]);
            if (next >= 0xA0 && next <= 0xBE && next != 0xB7) {
                s[i + 1] = static_cast<char>(next - 0x20);
            }
            i++;
        }
    }
    return s;
}

// A look: its sizes and colours. Everything else is the same in both.
struct Look {
    bool crt;
    float u;          // a unit: a pixel of the window look at 720 lines, a board pixel of the CRT look
    float dot, small; // the dot font's dot for the rows and for the small text
    float rowHeight, headingHeight, barHeight, tabsHeight, footHeight;
    Color shade, panel, strip, line, textColor, dim, accent, onAccent, value, changed, danger, dangerFill, focusFill, pane;
};

inline Look WindowLook(int width, int height) {
    // (as the height allows, and no larger than a narrow width allows: a stood-up picture's narrow one)
    const float u = std::max(std::min(height / 720.0f, width / 800.0f), 0.5f);
    Look look{};
    look.crt = false;
    look.u = u;
    look.dot = std::max(1.0f, std::round(2 * u));
    look.small = look.dot;
    look.rowHeight = 38 * u;
    look.headingHeight = 30 * u;
    look.barHeight = 60 * u;
    look.tabsHeight = 48 * u;
    look.footHeight = 40 * u;
    // (ArcadeRecomp: Arcade Launcher's jade and red, neogeo-launcher/src/gui.cpp, draw_shell)
    look.shade = {4, 8, 6, 110};
    look.panel = {14, 23, 19, 250};
    look.strip = {21, 34, 28, 255};
    look.line = {55, 74, 65, 255};
    look.textColor = {226, 235, 230, 255};
    look.dim = {180, 198, 188, 255};
    look.accent = {243, 51, 64, 255};
    look.onAccent = {0, 0, 0, 255};
    look.value = {226, 235, 230, 255};
    look.changed = {243, 51, 64, 255};
    look.danger = {255, 128, 132, 255};
    look.dangerFill = {122, 22, 34, 255};
    look.focusFill = {42, 61, 52, 255};
    look.pane = {21, 34, 28, 255};
    return look;
}

inline Look CrtLook(int width, int height) {
    // (whole board pixels: a 224 or 240 line screen has 1, a picture made twice the board's 2; a stood-up
    // picture's narrow width counts too)
    const float u = std::max(1.0f, std::floor(std::min(height / 224.0f, width / 288.0f)));
    Look look{};
    look.crt = true;
    look.u = u;
    look.dot = u;
    look.small = u;
    look.rowHeight = 11 * u;
    look.headingHeight = 9 * u;
    look.barHeight = 14 * u;
    look.tabsHeight = 16 * u;
    look.footHeight = 13 * u;
    look.shade = {0, 0, 0, 110};
    // (ArcadeRecomp: the window look's jade and red, as in the launcher: dark, since a white field blooms on a CRT)
    look.panel = {14, 23, 19, 255};
    look.strip = {21, 34, 28, 255};
    look.line = {55, 74, 65, 255};
    look.textColor = {226, 235, 230, 255};
    look.dim = {160, 180, 169, 255};
    look.accent = {243, 51, 64, 255};
    look.onAccent = {0, 0, 0, 255};
    look.value = {110, 231, 160, 255};
    look.changed = {243, 51, 64, 255};
    look.danger = {255, 128, 132, 255};
    look.dangerFill = {122, 22, 34, 255};
    look.focusFill = {243, 51, 64, 255};
    look.pane = {14, 23, 19, 255};
    return look;
}

} // namespace recomp::menu_look
