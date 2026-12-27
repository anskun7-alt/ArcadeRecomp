// SPDX-License-Identifier: GPL-3.0-only
// ArcadeRecomp addition (not cps2recomp's): a controller's buttons as they look in the launcher (neogeo-launcher/src/
// arcade_look.cpp, pad: the same shapes and colours, a change there belongs here as well), drawn into the pictures of the
// in-game menu (recomp-common/menu_page.inc) and of the lobby (lobby_card.cpp); and whether a controller is what the player
// uses now, or the keyboard and the mouse. Header only.
#pragma once
#include "../recomp-common/menu_look.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace arcaderecomp {
using recomp::menu_look::Canvas;
using recomp::menu_look::Color;
using recomp::menu_look::Type;

struct PadLook {
    Canvas canvas;
    Type heavy;
    float capital = 0.526f; // (how high a capital is in a line one high; the launcher's: 0.526)
    bool plain = false;     // (Nintendo's have no colours)
    PadLook(uint32_t *pixels, int width, int height, const recomp::MenuFont *font)
        : canvas{pixels, width, height}, heavy{canvas, font ? font->Bold() : nullptr} {}
    // (a line's letters in the menu's dots, 7 to a capital; the dot font's own are whole ones)
    float Dot(float size) const { return heavy.font ? capital * size / 7 : std::max(1.0f, std::round(size / 10)); }

    // Every pixel of a box by how far it is from a shape's edge (inside: less than nothing), so that edges are smooth
    template <class Distance> void Shape(float x, float y, float w, float h, Color colour, Distance distance) const {
        const float whole = colour.a;
        for (int py = static_cast<int>(std::floor(y)); py < static_cast<int>(std::ceil(y + h)); py++) {
            for (int px = static_cast<int>(std::floor(x)); px < static_cast<int>(std::ceil(x + w)); px++) {
                const float in = std::clamp(0.5f - distance(px + 0.5f, py + 0.5f), 0.0f, 1.0f);
                if (in > 0) {
                    colour.a = static_cast<uint8_t>(whole * in);
                    canvas.Fill(static_cast<float>(px), static_cast<float>(py), 1, 1, colour);
                }
            }
        }
    }
    void Disc(float mx, float my, float r, Color c) const {
        Shape(mx - r - 1, my - r - 1, 2 * r + 2, 2 * r + 2, c, [=](float x, float y) { return std::hypot(x - mx, y - my) - r; });
    }
    void Ring(float mx, float my, float r, float thick, Color c) const {
        const float o = r + thick / 2 + 1;
        Shape(mx - o, my - o, 2 * o, 2 * o, c, [=](float x, float y) { return std::fabs(std::hypot(x - mx, y - my) - r) - thick / 2; });
    }
    // Lines from point to point (and back to the first)
    void Path(const std::vector<std::pair<float, float>> &points, bool closed, float thick, Color c) const {
        float x0 = points[0].first, x1 = x0, y0 = points[0].second, y1 = y0;
        for (const auto &[x, y] : points) x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
        const float o = thick / 2 + 1;
        Shape(x0 - o, y0 - o, x1 - x0 + 2 * o, y1 - y0 + 2 * o, c, [&](float x, float y) {
            float least = 1e9f;
            for (size_t i = 0; i + (closed ? 0 : 1) < points.size(); i++) {
                const auto &[ax, ay] = points[i];
                const auto &[bx, by] = points[(i + 1) % points.size()];
                const float dx = bx - ax, dy = by - ay, along = std::clamp(((x - ax) * dx + (y - ay) * dy) / std::max(1e-6f, dx * dx + dy * dy), 0.0f, 1.0f);
                least = std::min(least, std::hypot(x - ax - dx * along, y - ay - dy * along));
            }
            return least - thick / 2;
        });
    }

    static bool Round(const std::string &name) {
        return name.size() == 1 ? name[0] >= 'A' && name[0] <= 'Z' && name != "L" && name != "R"
                                : name == "Cross" || name == "Circle" || name == "Square" || name == "Triangle" || name == "^v" || name == "<>";
    }
    float Width(const std::string &name, float h) const {
        return Round(name) ? h : std::max(1.45f * h, heavy.Width(name, Dot(0.72f * h)) + 0.7f * h);
    }
    void Draw(float x, float y, float h, const std::string &name) const {
        const float w = Width(name, h), r = h / 2, mx = x + r, my = y + r;
        const auto letter = [&](const std::string &s, float size, Color c) {
            heavy.Draw(std::round(x + (w - heavy.Width(s, Dot(size))) / 2), std::round(y + (h - 7 * Dot(size)) / 2), Dot(size), c, s);
        };
        const Color light{226, 235, 230, 255}, dark{14, 23, 19, 255}, white{255, 255, 255, 255};
        if (!Round(name)) { // (a cap: L1 and R1 rounder at their outer side)
            const bool left = name == "LB" || name == "L1" || name == "L", right = name == "RB" || name == "R1" || name == "R";
            const float tight = 0.22f * h, outer = 0.55f * h;
            Shape(x, y, w, h, light, [&](float px, float py) {
                const float a = py < my ? left ? outer : tight : tight, b = py < my ? right ? outer : tight : tight, q = px < x + w / 2 ? a : b;
                const float dx = std::fabs(px - (x + w / 2)) - w / 2 + q, dy = std::fabs(py - my) - h / 2 + q;
                return std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f)) + std::min(std::max(dx, dy), 0.0f) - q;
            });
            letter(name, 0.72f * h, dark);
            return;
        }
        if (name == "^v" || name == "<>") { // (the D-pad, with the two directions that count lit)
            const float half = 0.17f * h, reach = 0.5f * h;
            const bool across = name == "<>";
            Color dim{180, 198, 188, 0x70};
            canvas.Fill(mx - reach, my - half, reach - half, 2 * half, across ? light : dim);
            canvas.Fill(mx + half, my - half, reach - half, 2 * half, across ? light : dim);
            canvas.Fill(mx - half, my - half, 2 * half, 2 * half, dim);
            canvas.Fill(mx - half, my - reach, 2 * half, reach - half, across ? dim : light);
            canvas.Fill(mx - half, my + half, 2 * half, reach - half, across ? dim : light);
            return;
        }
        if (name.size() == 1 && !plain) { // Xbox: A green, B red, X blue, Y yellow
            Disc(mx, my, r, name == "A" ? Color{34, 145, 46, 255} : name == "B" ? Color{222, 32, 36, 255} : name == "X" ? Color{24, 104, 216, 255} : Color{252, 196, 0, 255});
            letter(name, 0.78f * h, name == "Y" ? Color{24, 20, 8, 255} : white);
            return;
        }
        Disc(mx, my, r, {36, 41, 52, 255});
        Ring(mx, my, r - 0.5f, 1, {120, 128, 144, 255});
        if (name.size() == 1) {
            letter(name, 0.74f * h, white);
            return;
        }
        // PlayStation: the cross blue, the circle red, the square pink, the triangle green
        const float q = 0.23f * h, fine = std::max(1.4f, 0.09f * h);
        if (name == "Cross") {
            Path({{mx - q, my - q}, {mx + q, my + q}}, false, fine, {64, 138, 255, 255});
            Path({{mx - q, my + q}, {mx + q, my - q}}, false, fine, {64, 138, 255, 255});
        } else if (name == "Circle") {
            Ring(mx, my, 0.27f * h, fine, {244, 38, 38, 255});
        } else if (name == "Square") {
            Path({{mx - q, my - q}, {mx + q, my - q}, {mx + q, my + q}, {mx - q, my + q}}, true, fine, {255, 105, 190, 255});
        } else {
            Path({{mx, my - 0.33f * h}, {mx + 0.3f * h, my + 0.19f * h}, {mx - 0.3f * h, my + 0.19f * h}}, true, fine, {30, 200, 110, 255});
        }
    }
};

inline bool PlayStation(SDL_GamepadType type) { return type == SDL_GAMEPAD_TYPE_PS3 || type == SDL_GAMEPAD_TYPE_PS4 || type == SDL_GAMEPAD_TYPE_PS5; }
inline bool Nintendo(SDL_GamepadType type) {
    return type >= SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO && type <= SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR;
}
// What is printed on a button of such a controller, for the four round ones by where they are
inline std::string Printed(SDL_GamepadType type, SDL_GamepadButton button) {
    const bool sony = PlayStation(type), nintendo = Nintendo(type);
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return sony ? "Cross" : nintendo ? "B" : "A";
    case SDL_GAMEPAD_BUTTON_EAST: return sony ? "Circle" : nintendo ? "A" : "B";
    case SDL_GAMEPAD_BUTTON_WEST: return sony ? "Square" : nintendo ? "Y" : "X";
    case SDL_GAMEPAD_BUTTON_NORTH: return sony ? "Triangle" : nintendo ? "X" : "Y";
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return sony ? "L1" : nintendo ? "L" : "LB";
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return sony ? "R1" : nintendo ? "R" : "RB";
    case SDL_GAMEPAD_BUTTON_START: return type == SDL_GAMEPAD_TYPE_PS4 || type == SDL_GAMEPAD_TYPE_PS5 ? "Options" : nintendo ? "+" : "Start";
    case SDL_GAMEPAD_BUTTON_BACK:
        return type == SDL_GAMEPAD_TYPE_PS4 ? "Share" : type == SDL_GAMEPAD_TYPE_PS5 ? "Create" : sony ? "Select" : nintendo ? "-" : "Back";
    case SDL_GAMEPAD_BUTTON_GUIDE: return sony ? "PS" : nintendo ? "Home" : "Guide";
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return sony ? "L3" : "Left stick";
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return sony ? "R3" : "Right stick";
    default: return "";
    }
}
// (a trigger, which SDL has as an axis)
inline std::string PrintedTrigger(SDL_GamepadType type, int axis) {
    const bool left = axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
    if (!left && axis != SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) return "";
    return PlayStation(type) ? left ? "L2" : "R2" : Nintendo(type) ? left ? "ZL" : "ZR" : left ? "LT" : "RT";
}

// What the player uses now. The controller's buttons are shown only while it is one, and by the names printed on that one
struct PadUsed final : recomp::MenuPad {
    bool now = false;
    SDL_JoystickID which = 0;
    float x = -1, y = -1; // (the mouse was last here)
    PadUsed() {
        const char *pad = std::getenv("AG_BY_PAD"); // (the launcher was used with a controller, or not)
        now = pad && *pad == '1';
    }
    void Heard(const SDL_Event &ev) {
        switch (ev.type) {
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: now = true, which = ev.gbutton.which; break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            if (ev.gaxis.value > 16000 || ev.gaxis.value < -16000) now = true, which = ev.gaxis.which;
            break;
        case SDL_EVENT_KEY_DOWN: case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_WHEEL: now = false; break;
        case SDL_EVENT_MOUSE_MOTION:
            if (x >= 0 && std::fabs(ev.motion.x - x) + std::fabs(ev.motion.y - y) > 6) now = false; // (more than a knock on the table)
            if (x < 0 || !now) x = ev.motion.x, y = ev.motion.y;
            break;
        default: break;
        }
    }
    SDL_GamepadType Kind() const {
        if (which && SDL_IsGamepad(which)) return SDL_GetGamepadTypeForID(which);
        int count = 0;
        SDL_JoystickID *pads = SDL_GetGamepads(&count);
        const SDL_GamepadType type = pads && count > 0 ? SDL_GetGamepadTypeForID(pads[0]) : SDL_GAMEPAD_TYPE_UNKNOWN;
        SDL_free(pads);
        return type;
    }
    // (A confirms and B goes back wherever they are: on Nintendo's they are the other way round)
    std::string Name(Button button) const override {
        if (button == Change) return "<>";
        const SDL_GamepadType type = Kind();
        const bool swapped = Nintendo(type);
        return Printed(type, button == Confirm    ? swapped ? SDL_GAMEPAD_BUTTON_EAST : SDL_GAMEPAD_BUTTON_SOUTH
                             : button == Back     ? swapped ? SDL_GAMEPAD_BUTTON_SOUTH : SDL_GAMEPAD_BUTTON_EAST
                             : button == Previous ? SDL_GAMEPAD_BUTTON_LEFT_SHOULDER
                             : button == Next     ? SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER
                                                  : swapped ? SDL_GAMEPAD_BUTTON_WEST : SDL_GAMEPAD_BUTTON_NORTH);
    }
    static PadLook Look(uint32_t *pixels, int width, int height, float size, const recomp::MenuFont *font) {
        PadLook look(pixels, width, height, font);
        look.capital = size < 15 ? 0.7f : 0.526f; // (a small one's letter as large as fits)
        return look;
    }
    float Width(const recomp::MenuFont *font, const std::string &name, float size) const override { return Look(nullptr, 0, 0, size, font).Width(name, size); }
    void Draw(uint32_t *pixels, int width, int height, const recomp::MenuFont *font, float px, float py, float size, const std::string &name) const override {
        PadLook look = Look(pixels, width, height, size, font);
        look.plain = Nintendo(Kind());
        look.Draw(px, py, size, name);
    }
};
}
