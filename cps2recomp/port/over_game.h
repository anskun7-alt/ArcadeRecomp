// SPDX-License-Identifier: GPL-3.0-only
// ArcadeRecomp addition (not cps2recomp's): what is written over a game while it runs (its messages, a match's names, score,
// ping and chat, a replay's bar, the training readouts), in the launcher's font and colours and on the window's own pixels,
// as over every other engine's games. Everything there is written with an Ink, in lines of the game's picture (224 of them),
// and an OverGame draws it; where the font is not there (menu_font.h) the Ink is the dot font's, on the game's picture.
#pragma once
#include "../recomp-common/menu_look.h"
#include "../recomp-common/text.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace arcaderecomp {
using recomp::text::Color;

// A message as the launcher writes them: "FAST FORWARD x4  CODE ABC-DEF" is "Fast forward x4  Code ABC-DEF". Words with a
// small letter or a number in them, codes and a few that are written so are left as they are
inline std::string Sentence(const std::string &text) {
    std::string out;
    bool first = true;
    for (size_t at = 0; at < text.size();) {
        if (text[at] == ' ') {
            first |= at + 1 < text.size() && text[at + 1] == ' ';
            out += text[at++];
            continue;
        }
        const size_t end = std::min(text.find(' ', at), text.size());
        std::string word = text.substr(at, end - at);
        at = end;
        int capitals = 0;
        bool small = false, digit = false;
        for (size_t i = 0; i < word.size(); i++) {
            const unsigned char c = static_cast<unsigned char>(word[i]), next = i + 1 < word.size() ? static_cast<unsigned char>(word[i + 1]) : 0;
            small |= (c >= 'a' && c <= 'z') || (c == 0xC3 && next >= 0xA0);
            digit |= c >= '0' && c <= '9';
            capitals += (c >= 'A' && c <= 'Z') || (c == 0xC3 && next >= 0x80 && next < 0xA0);
        }
        static constexpr const char *kOwn[] = {"CPU", "FPS", "RTT", "CRT", "SVG", "LP", "MP", "HP", "LK", "MK", "HK"};
        const bool code = word.size() == 7 && word[3] == '-', own = std::find(std::begin(kOwn), std::end(kOwn), word) != std::end(kOwn);
        if (word == "MS") {
            word = "ms";
        } else if (!small && !digit && !code && !own && (capitals > 1 || (word == "A" && !first))) {
            size_t i = 0;
            if (first) { // (the first letter stays)
                while (i < word.size() && !((word[i] >= 'A' && word[i] <= 'Z') || static_cast<unsigned char>(word[i]) >= 0xC3)) {
                    i++;
                }
                i += i < word.size() && static_cast<unsigned char>(word[i]) >= 0xC3 ? 2 : 1;
            }
            for (; i < word.size(); i++) {
                if (word[i] >= 'A' && word[i] <= 'Z') {
                    word[i] = static_cast<char>(word[i] + ('a' - 'A'));
                } else if (static_cast<unsigned char>(word[i]) == 0xC3 && i + 1 < word.size()) {
                    const unsigned char next = static_cast<unsigned char>(word[++i]);
                    word[i] = static_cast<char>(next >= 0x80 && next < 0x9F && next != 0x97 ? next + 0x20 : next);
                }
            }
        }
        first = !word.empty() && (word.back() == '.' || word.back() == '?' || word.back() == '!');
        out += word;
    }
    return out;
}

// A line of the training readouts, or of a game mode, which the games write in their own way: "TEAM 1 WINS" as a message is,
// but the buttons' names ("5 LP MK") as they are; and the spaces before a number as wide as its digits are, so that
// numbers of lines under each other stay in their column
inline std::string ReadoutLine(const std::string &text) {
    int row = 0, most = 0;
    for (const char c : text) {
        row = c >= 'A' && c <= 'Z' ? row + 1 : 0;
        most = std::max(most, row);
    }
    const std::string said = most > 3 ? Sentence(text) : text;
    std::string out;
    for (size_t at = 0; at < said.size();) {
        const size_t end = std::min(said.find_first_not_of(' ', at), said.size());
        const bool number = end < said.size() && said[end] >= '0' && said[end] <= '9';
        for (size_t n = 0; at < end; at++, n++) {
            out += number && (at == n || n >= 2) ? "\xE2\x80\x87" : " "; // (U+2007, a space as wide as a digit)
        }
        while (at < said.size() && said[at] != ' ') {
            out += said[at++];
        }
    }
    return out;
}

// What a message is, for the mark at its left, as over every other game (neogeo-launcher/src/arcade_look.cpp, mark_of)
enum class Mark : uint8_t { Say, Good, Busy, Bad };
inline Mark MarkOf(const std::string &text) {
    std::string t = " ";
    for (const char c : text) {
        t += c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
    }
    const auto has = [&](std::initializer_list<const char *> words) { return std::any_of(words.begin(), words.end(), [&](const char *w) { return t.find(w) != std::string::npos; }); };
    if (has({"could not", "did not", " cannot", "no answer", " error", " failed", "not enough", " not saved", "disconnected", "connection lost", "stopped responding", " left the"})) {
        return Mark::Bad;
    }
    if (has({" starting", " waiting", " hosting", " connecting", " recording", " saving", " being ", " is coming", " is changing", " loading"})) {
        return Mark::Busy;
    }
    return has({" saved", " loaded", " copied", " continued", " is ready", " are set"}) ? Mark::Good : Mark::Say;
}

class OverGame {
public:
    // The picture written on: width x height pixels, the game's at x, y in it, w x h of them, which has `lines` lines and
    // `columns` columns (0: as many as make its dots square). few: an arcade monitor's few dots, or the game's own picture
    void Begin(const recomp::MenuFont *font, int width, int height, float x, float y, float w, float h, int lines, int columns = 0, bool few = false) {
        m_font = font;
        m_lines = std::max(1, lines);
        const float down = std::max(0.01f, h / static_cast<float>(m_lines));
        m_columns = columns ? columns : std::max(1, static_cast<int>(std::lround(w / down)));
        const float where[4] = {x, y, std::max(0.01f, w / static_cast<float>(m_columns)), down};
        few |= down < 1.6f;
        if (width != m_width || height != m_height || few != m_heavy || !std::equal(where, where + 4, m_where)) {
            m_width = width, m_height = height;
            std::copy_n(where, 4, m_where);
            m_forget = true;
        }
        // (as large as the launcher's messages are over any game, and never too small to read)
        const float s = std::clamp(std::min(static_cast<float>(width) / 1180, static_cast<float>(height) / 700), 0.8f, 3.0f) * 1.12f;
        const float k = std::max(1.0f, std::floor(down));
        m_capital = few ? 7 * k : 16 * s * kCapital;
        m_smallCapital = few ? 7 * k : std::max(7.0f, 13.5f * s * kCapital);
        m_round = few ? k : 3 * s;
        m_unit = few ? 0 : s / 1.12f;
        m_strip = few ? 2 * k : 3 * s;
        m_heavy = few;
        m_smallHeight = few ? std::ceil(10 * k / down) : std::max(7.0f, (m_smallCapital + 4) / down);
        m_items.clear();
    }
    int Columns() const { return m_columns; }
    int Lines() const { return m_lines; }
    bool Few() const { return m_heavy; } // (large letters: a line of them takes half the picture)

    // ---- what is written, in the game's lines (see Ink)
    float Width(const std::string &s, bool small, bool strong = false) const {
        return Font(strong)->Width(s.c_str(), small ? m_smallCapital : m_capital) / m_where[2] + 1; // (and a dot after it, as the dot font's has)
    }
    float SmallHeight() const { return m_smallHeight; }
    // How far to the right a message's text stands of the middle, for the mark at its left: with it the card is in the middle
    float Beside(float tall) const { return m_unit > 0 ? (MarkRoom(tall * m_where[3]) - kEnd * m_unit) / 2 / m_where[2] : 0; }
    enum class What : uint8_t { Fill, Box, Note, Text, Strong, Small, Right, Left }; // (Strong: a message's text; Right, Left: a triangle that points there)
    // (Note: s is what it says, for its mark; nothing: a card without one)
    void Add(What what, float x, float y, float w, float h, Color c, const std::string &s = std::string()) {
        m_items.push_back({what, x, y, w, h, Ours(c), s});
        if (what == What::Note && !s.empty()) {
            const Mark mark = MarkOf(s);
            m_items.back().s.assign(1, static_cast<char>('0' + static_cast<int>(mark)));
            if (mark == Mark::Busy) { // (its ring turns: drawn again for every step)
                const auto now = std::chrono::steady_clock::now().time_since_epoch() / std::chrono::milliseconds(1);
                m_items.back().s += static_cast<char>('a' + now % 900 / 50);
            }
        }
    }

    // The picture, if something else is written now than when it was last drawn: true then
    bool Draw() {
        if (!m_forget && m_items == m_drawn) {
            return false;
        }
        m_forget = false;
        m_drawn = m_items;
        const size_t all = static_cast<size_t>(m_width) * static_cast<size_t>(m_height);
        if (m_pixels.size() != all) {
            m_pixels.assign(all, 0);
        } else { // (only where something was)
            for (int y = m_used[1]; y < m_used[3]; y++) {
                std::fill_n(m_pixels.begin() + static_cast<ptrdiff_t>(y) * m_width + m_used[0], m_used[2] - m_used[0], 0u);
            }
        }
        m_used[0] = m_width, m_used[1] = m_height, m_used[2] = m_used[3] = 0;
        for (const Item &item : m_drawn) {
            Put(item);
        }
        if (m_used[2] <= m_used[0] || m_used[3] <= m_used[1]) {
            std::fill_n(m_used, 4, 0);
        }
        return true;
    }
    bool Empty() const { return m_drawn.empty(); }
    void Forget() { m_forget = true; } // (something else was shown in its place: it is drawn and given again)
    const uint32_t *Pixels() const { return m_pixels.data(); } // (red in the low byte, the colours times their alpha)
    int PixelWidth() const { return m_width; }
    int PixelHeight() const { return m_height; }
    const int *Used() const { return m_used; } // (where something is on it: from x, y to x, y)
    // Over a picture of the same size
    void Lay(uint32_t *pixels) const {
        for (int y = m_used[1]; y < m_used[3]; y++) {
            for (int x = m_used[0]; x < m_used[2]; x++) {
                const size_t n = static_cast<size_t>(y) * m_width + x;
                if (const uint32_t over = m_pixels[n], left = 255 - (over >> 24); left < 255) {
                    const auto mix = [&](int shift) { return std::min(255u, ((pixels[n] >> shift & 255) * left + 127) / 255 + (over >> shift & 255)) << shift; };
                    pixels[n] = 0xFF000000u | mix(0) | mix(8) | mix(16);
                }
            }
        }
    }

private:
    static constexpr float kCapital = 0.526f; // (a capital's height in a line of the launcher's)
    struct Item {
        What what;
        float x, y, w, h;
        Color c;
        std::string s;
        bool operator==(const Item &o) const {
            return what == o.what && x == o.x && y == o.y && w == o.w && h == o.h && c.r == o.c.r && c.g == o.c.g && c.b == o.c.b && c.a == o.c.a && s == o.s;
        }
    };
    const recomp::MenuFont *Font(bool strong = false) const { return m_heavy || strong ? m_font->Bold() : m_font; }
    // The launcher's colours (neogeo-launcher/src/arcade_look.cpp, set_theme) for those cps2recomp writes with
    static Color Ours(Color c) {
        static constexpr uint8_t kOurs[][6] = {
            {20, 22, 30, 21, 34, 28},      {12, 14, 22, 14, 23, 19},      {70, 74, 88, 55, 74, 65},      // the boxes, the bar and its line
            {255, 255, 255, 226, 235, 230}, {150, 150, 160, 160, 180, 169}, {150, 156, 170, 160, 180, 169}, {170, 170, 170, 160, 180, 169}, // text, and dim
            {255, 210, 80, 255, 200, 87},  {255, 214, 64, 255, 200, 87},  {0, 220, 220, 110, 231, 160},  {170, 200, 255, 110, 231, 160},  // to be seen; good
            {110, 200, 255, 110, 231, 160}, {80, 150, 255, 110, 231, 160},
            {235, 64, 64, 243, 51, 64},    {200, 30, 40, 243, 51, 64},    {255, 130, 120, 255, 107, 122}, // red
        };
        for (const auto &o : kOurs) {
            if (c.r == o[0] && c.g == o[1] && c.b == o[2]) {
                return {o[3], o[4], o[5], c.a};
            }
        }
        return c;
    }
    void Over(int x, int y, Color c, unsigned a) {
        uint32_t &p = m_pixels[static_cast<size_t>(y) * m_width + x];
        const unsigned left = 255 - a;
        const auto mix = [&](unsigned v, int shift) { return ((p >> shift & 255) * left + v * a + 127) / 255 << shift; };
        p = mix(c.r, 0) | mix(c.g, 8) | mix(c.b, 16) | mix(255, 24);
    }
    // Every pixel from x0, y0 to x1, y1 by how much of it is covered (0 to 1)
    template <class Covered> void Shape(float x0, float y0, float x1, float y1, Color c, Covered covered) {
        const int left = std::max(0, static_cast<int>(std::floor(x0))), top = std::max(0, static_cast<int>(std::floor(y0)));
        const int right = std::min(m_width, static_cast<int>(std::ceil(x1))), bottom = std::min(m_height, static_cast<int>(std::ceil(y1)));
        if (left >= right || top >= bottom) {
            return;
        }
        m_used[0] = std::min(m_used[0], left), m_used[1] = std::min(m_used[1], top), m_used[2] = std::max(m_used[2], right), m_used[3] = std::max(m_used[3], bottom);
        for (int y = top; y < bottom; y++) {
            for (int x = left; x < right; x++) {
                if (const unsigned a = static_cast<unsigned>(std::clamp(covered(x, y), 0.0f, 1.0f) * static_cast<float>(c.a) + 0.5f)) {
                    Over(x, y, c, a);
                }
            }
        }
    }
    void Put(const Item &item) {
        float x0 = m_where[0] + item.x * m_where[2], y0 = m_where[1] + item.y * m_where[3];
        float x1 = x0 + item.w * m_where[2], y1 = y0 + item.h * m_where[3];
        switch (item.what) {
        case What::Text:
        case What::Strong:
        case What::Small: {
            // (in the middle of the box it is in: a line of the large letters has 2 above it and 3 under, the small ones' 1 above)
            const bool small = item.what == What::Small;
            const float capital = small ? m_smallCapital : m_capital, middle = y0 + (small ? m_smallHeight / 2 - 1 : 4) * m_where[3];
            const float top = std::round(middle - capital / 2) - std::ceil(capital / 2), left = std::floor(x0) - 2;
            const recomp::MenuFont *const font = Font(item.what == What::Strong);
            const int w = static_cast<int>(std::ceil(font->Width(item.s.c_str(), capital))) + 6, h = static_cast<int>(std::ceil(2.2f * capital));
            m_mask.assign(static_cast<size_t>(w) * h, 0xFF000000u);
            font->Draw(m_mask.data(), w, h, x0 - left, std::ceil(capital / 2), capital, 0xFFFFFFFFu, item.s.c_str());
            Shape(left, top, left + static_cast<float>(w), top + static_cast<float>(h), item.c, [&](int x, int y) {
                return static_cast<float>(m_mask[static_cast<size_t>(y - static_cast<int>(top)) * w + (x - static_cast<int>(left))] & 255) / 255;
            });
            return;
        }
        case What::Right:
        case What::Left: {
            const float across = std::max(0.01f, x1 - x0), half = (y1 - y0) / 2, middle = y0 + half;
            Shape(x0, y0, x1, y1, item.c, [&](int x, int y) {
                const float along = (item.what == What::Right ? static_cast<float>(x) + 0.5f - x0 : x1 - static_cast<float>(x) - 0.5f) / across;
                return along < 0 ? 0 : half * (1 - along) - std::fabs(static_cast<float>(y) + 0.5f - middle) + 0.5f;
            });
            return;
        }
        default: break;
        }
        const bool note = item.what == What::Note;
        if (note && m_unit > 0) {
            Card(item.s, x0, y0, x1, y1);
            return;
        }
        if (note) {
            x0 -= 2 * m_strip, x1 += 2 * m_strip; // (a message has more room beside it)
        }
        x0 = std::round(x0), y0 = std::round(y0), x1 = std::max(x0 + 1, std::round(x1)), y1 = std::max(y0 + 1, std::round(y1));
        const float r = item.what == What::Fill ? 0 : std::min({m_round, (x1 - x0) / 2, (y1 - y0) / 2});
        const auto box = [&](int x, int y) {
            if (r <= 0) {
                return 1.0f;
            }
            const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
            const float dx = std::max({x0 + r - px, px - x1 + r, 0.0f}), dy = std::max({y0 + r - py, py - y1 + r, 0.0f});
            return r - std::hypot(dx, dy) + 0.5f;
        };
        Shape(x0, y0, x1, y1, item.c, box);
        if (note) {
            Shape(x0, y0, x0 + std::max(2.0f, std::round(m_strip)), y1, {243, 51, 64, 255}, box);
        }
    }

    // A message's card, as arcade::note draws it over every other game: dark, with a fine line round it and a soft shadow, and
    // at its left a round mark: a tick, a ring that turns, "!" or "i"
    static constexpr float kEnd = 5; // (right of the text, more than its box has)
    float MarkRoom(float tall) const { return 2 * MarkRadius(tall) + 7 * m_unit; }
    float MarkRadius(float tall) const { return std::min(13 * m_unit, 0.36f * tall); }
    void Card(const std::string &mark, float x0, float y0, float x1, float y1) {
        const float u = m_unit, r = MarkRadius(y1 - y0), more = std::min(2.5f * u, m_where[3]);
        if (!mark.empty()) {
            x0 -= MarkRoom(y1 - y0), x1 += kEnd * u;
        }
        x0 = std::round(x0), y0 = std::round(y0 - more), x1 = std::round(x1), y1 = std::round(y1 + more);
        const float round = std::min(12 * u, (y1 - y0) / 2.6f), line = std::max(1.0f, std::round(u));
        // (how far a pixel is outside the card, made larger by `by` and moved down by `down`; within: below 0)
        const auto outside = [&](int x, int y, float by, float down) {
            const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f - down, q = round + by;
            const float dx = std::max(x0 - by + q - px, px - x1 - by + q), dy = std::max(y0 - by + q - py, py - y1 - by + q);
            return std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f)) + std::min(std::max(dx, dy), 0.0f) - q;
        };
        const float soft = 8 * u;
        Shape(x0 - soft, y0 - soft, x1 + soft, y1 + 2 * soft, {0, 0, 0, 120}, [&](int x, int y) {
            const float shade = std::clamp(1 - outside(x, y, 0, 2.5f * u) / soft, 0.0f, 1.0f);
            return shade * shade;
        });
        Shape(x0, y0, x1, y1, {55, 74, 65, 255}, [&](int x, int y) { return 0.5f - outside(x, y, 0, 0); });
        Shape(x0, y0, x1, y1, {21, 34, 28, 255}, [&](int x, int y) { return 0.5f - outside(x, y, -line, 0); });
        if (mark.empty()) {
            return;
        }
        const Mark kind = static_cast<Mark>(mark[0] - '0');
        const Color full = kind == Mark::Bad ? Color{255, 200, 87, 255} : kind == Mark::Say ? Color{226, 235, 230, 255} : Color{110, 231, 160, 255};
        const float mx = x0 + (y1 - y0) / 2, my = (y0 + y1) / 2, w = std::max(1.6f, 0.17f * r);
        const auto from = [&](int x, int y, float cx, float cy) { return std::hypot(static_cast<float>(x) + 0.5f - cx, static_cast<float>(y) + 0.5f - cy); };
        const float left = mx - r - 1, top = my - r - 1, right = mx + r + 1, bottom = my + r + 1;
        if (kind == Mark::Busy) {
            const float at = 0.74f * r, turn = static_cast<float>(mark.size() > 1 ? mark[1] - 'a' : 0) / 18 * 6.2831853f;
            const auto ring = [&](int x, int y) { return w / 2 + 0.5f - std::fabs(from(x, y, mx, my) - at); };
            Shape(left, top, right, bottom, {full.r, full.g, full.b, 56}, ring);
            Shape(left, top, right, bottom, full, [&](int x, int y) {
                float along = std::atan2(static_cast<float>(y) + 0.5f - my, static_cast<float>(x) + 0.5f - mx) - turn;
                along -= std::floor(along / 6.2831853f) * 6.2831853f;
                return along < 2.1f ? ring(x, y) : std::min(ring(x, y), 0.5f - std::min(along - 2.1f, 6.2831853f - along) * at);
            });
            return;
        }
        Shape(left, top, right, bottom, {full.r, full.g, full.b, 38}, [&](int x, int y) { return r + 0.5f - from(x, y, mx, my); });
        // (a line between two points, `half` thick at each side)
        const auto stroke = [&](int x, int y, float ax, float ay, float bx, float by, float half) {
            const float px = static_cast<float>(x) + 0.5f - ax, py = static_cast<float>(y) + 0.5f - ay, vx = bx - ax, vy = by - ay;
            const float t = std::clamp((px * vx + py * vy) / std::max(0.001f, vx * vx + vy * vy), 0.0f, 1.0f);
            return half + 0.5f - std::hypot(px - t * vx, py - t * vy);
        };
        if (kind == Mark::Good) {
            Shape(left, top, right, bottom, full, [&](int x, int y) {
                return std::max(stroke(x, y, mx - 0.42f * r, my + 0.02f * r, mx - 0.1f * r, my + 0.34f * r, 0.57f * w),
                                stroke(x, y, mx - 0.1f * r, my + 0.34f * r, mx + 0.44f * r, my - 0.32f * r, 0.57f * w));
            });
            return;
        }
        const float up = kind == Mark::Bad ? 1.0f : -1.0f; // ("!", and "i": the same the other way up)
        Shape(left, top, right, bottom, full, [&](int x, int y) {
            return std::max(stroke(x, y, mx, my - up * 0.46f * r, mx, my + up * 0.08f * r, 0.6f * w), 0.72f * w + 0.5f - from(x, y, mx, my + up * 0.42f * r));
        });
    }

    const recomp::MenuFont *m_font = nullptr;
    int m_width = 0, m_height = 0, m_lines = 224, m_columns = 384;
    float m_where[4] = {}; // (the game's picture: where it begins, and how many pixels one of its dots is)
    float m_capital = 7, m_smallCapital = 7, m_round = 0, m_strip = 0, m_smallHeight = 7;
    float m_unit = 0; // (the launcher's scale over this window; 0: too few dots for a card)
    bool m_heavy = false, m_forget = true;
    std::vector<Item> m_items, m_drawn;
    std::vector<uint32_t> m_pixels, m_mask;
    int m_used[4] = {}; // (what of the picture has something on it: from, to)
};

// What the port writes over a game with: x and y in the game's lines
struct Ink {
    uint32_t *pixels = nullptr; // the game's picture, for the dot font
    int width = 0, height = 0;
    OverGame *over = nullptr; // or this
    Ink(uint32_t *picture, int w, int h) : pixels(picture), width(w), height(h) {}
    explicit Ink(OverGame &game) : width(game.Columns()), height(game.Lines()), over(&game) {}

    float TextWidth(const std::string &s) const { return over ? over->Width(s, false) : recomp::text::TextWidth(s.c_str(), 1); }
    float SmallTextWidth(const std::string &s) const { return over ? over->Width(s, true) : recomp::text::SmallTextWidth(s.c_str(), 1); }
    float SmallHeight() const { return over ? over->SmallHeight() : 7; } // (a line of the small letters, in its box)
    // A message in the launcher's way of writing (Sentence); the dot font's as it is
    std::string Said(const std::string &s) const { return over ? Sentence(s) : s; }
    // As much of a text in the small letters as there is room for
    std::string Cut(std::string s, float room) const {
        if (!over) {
            s.resize(recomp::text::Bytes(s.data(), s.size(), static_cast<size_t>(std::max(0.0f, room) / recomp::text::kSmallCharWidth)));
            return s;
        }
        while (!s.empty() && SmallTextWidth(s) > room) {
            size_t last = s.size() - 1;
            while (last > 0 && (static_cast<unsigned char>(s[last]) & 0xC0) == 0x80) {
                last--;
            }
            s.resize(last);
        }
        return s;
    }

    void Fill(float x, float y, float w, float h, Color c) const {
        if (over) {
            over->Add(OverGame::What::Fill, x, y, w, h, c);
        } else {
            recomp::text::Canvas{pixels, width, height}.Fill(x, y, w, h, c);
        }
    }
    // The dark box something is written in; Note: a message's, with the mark of what it says at its left, the text then as much
    // further to the right as Beside() says
    void Box(float x, float y, float w, float h, uint8_t alpha) const {
        if (over) {
            // (darker than behind the dot font's letters, which are thicker)
            over->Add(OverGame::What::Box, x, y, w, h, {20, 22, 30, static_cast<uint8_t>(255 - (255 - alpha) * 3 / 5)});
        } else {
            Fill(x, y, w, h, {20, 22, 30, alpha});
        }
    }
    float Beside(float tall) const { return over ? over->Beside(tall) : 0; }
    void Note(float x, float y, float w, float h, uint8_t alpha, const std::string &says = std::string()) const {
        if (over) {
            over->Add(OverGame::What::Note, x, y, w, h, {42, 61, 52, std::max<uint8_t>(alpha, 235)}, says); // (arcade::SURFACE_HI)
        } else {
            Fill(x, y, w, h, {20, 22, 30, alpha});
        }
    }
    void Text(float x, float y, Color c, const std::string &s) const {
        if (over) {
            over->Add(OverGame::What::Text, x, y, 0, 0, c, s);
        } else {
            recomp::text::Canvas{pixels, width, height}.Text(x, y, 1, 0, c, s.c_str());
        }
    }
    // A message's own text, on its card
    float SaidWidth(const std::string &s) const { return over ? over->Width(s, false, true) : TextWidth(s); }
    void SaidText(float x, float y, Color c, const std::string &s) const {
        if (over) {
            over->Add(OverGame::What::Strong, x, y, 0, 0, c, s);
        } else {
            Text(x, y, c, s);
        }
    }
    void SmallText(float x, float y, Color c, const std::string &s) const {
        if (over) {
            over->Add(OverGame::What::Small, x, y, 0, 0, c, s);
        } else {
            recomp::text::Canvas{pixels, width, height}.SmallText(x, y, 1, c, s.c_str());
        }
    }
    // A triangle 7 dots high and 4 wide, `s` pixels to a dot
    void Triangle(float x, float y, float s, bool right, Color c) const {
        if (over) {
            over->Add(right ? OverGame::What::Right : OverGame::What::Left, x, y, 4 * s, 7 * s, c);
            return;
        }
        for (int row = 0; row < 7; row++) {
            const float len = static_cast<float>((row <= 3 ? row : 6 - row) + 1);
            Fill(x + (right ? 0 : 4 - len) * s, y + static_cast<float>(row) * s, len * s, s, c);
        }
    }
};

// Names (and a streak after them) into one line of the small letters, as FitHudNames does with the dot font's (hud.h): the
// gap between them; a streak there is no room for is taken out, for the line below
inline float FitLabels(const Ink &ink, std::vector<std::pair<std::string, bool>> &labels, int streak, float room) {
    constexpr float kGap = 6;
    const auto all = [&] {
        float w = labels.empty() ? 0 : -kGap;
        for (const auto &label : labels) {
            w += ink.SmallTextWidth(label.first) + kGap;
        }
        return w;
    };
    if (streak > 0 && all() > room) {
        labels.pop_back();
    }
    while (!labels.empty() && all() > room) {
        auto longest = std::max_element(labels.begin(), labels.end(), [&](const auto &a, const auto &b) { return ink.SmallTextWidth(a.first) < ink.SmallTextWidth(b.first); });
        const std::string shorter = ink.Cut(longest->first, ink.SmallTextWidth(longest->first) - 0.5f);
        if (shorter.empty()) {
            break;
        }
        longest->first = shorter;
    }
    return kGap;
}
}
