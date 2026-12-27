// SPDX-License-Identifier: GPL-3.0-only
// ArcadeRecomp addition (not cps2recomp's): the lobby of an online match over a game's window. See lobby_card.h.
#include "lobby_card.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace arcaderecomp {
using ag::lobby::Choice;
using ag::lobby::Key;
using ag::lobby::Tone;
using ag::lobby::View;
using recomp::menu_look::Canvas;
using recomp::menu_look::Color;
using recomp::menu_look::Type;

namespace {
// The launcher's colours (neogeo-launcher/src/arcade_look.cpp, set_theme)
Color Colour(Tone tone) {
    switch (tone) {
    case ag::lobby::CARD: return {14, 23, 19, 255};
    case ag::lobby::ROW: return {21, 34, 28, 255};
    case ag::lobby::FIELD: return {8, 16, 12, 255};
    case ag::lobby::FIELD_HOT: return {42, 61, 52, 255};
    case ag::lobby::LINE: return {55, 74, 65, 255};
    case ag::lobby::ACCENT: return {243, 51, 64, 255};
    case ag::lobby::ACCENT_HOT: return {255, 96, 104, 255};
    case ag::lobby::ON_ACCENT: return {0, 0, 0, 255};
    case ag::lobby::SECOND: case ag::lobby::THIRD: return {180, 198, 188, 255};
    case ag::lobby::GOOD: return {110, 231, 160, 255};
    case ag::lobby::WARN: return {255, 200, 87, 255};
    case ag::lobby::BAD: return {255, 107, 122, 255};
    default: return {226, 235, 230, 255};
    }
}

struct Screen final : ag::lobby::Painter {
    Canvas canvas;
    Type plain, heavy;
    PadLook pads;
    // (dots: an arcade monitor's few, where a letter 10 high has 7 of them in a capital, and all are the heavier ones)
    Screen(uint32_t *pixels, int width, int height, const recomp::MenuFont *font, bool dots)
        : canvas{pixels, width, height}, plain{canvas, font && dots ? font->Bold() : font}, heavy{canvas, font ? font->Bold() : nullptr}, pads(pixels, width, height, font) {
        few = dots;
        if (few) key = 1.1f, pads.capital = 0.7f;
    }
    const Type &Hand(bool bold) const { return bold ? heavy : plain; }
    float Dot(float size) const { return !few ? 0.0752f * size : heavy.font ? size / 10 : std::max(1.0f, std::round(size / 10)); } // (a capital is 7 of them, and 0.526 of the launcher's line)

    void box(float x, float y, float w, float h, float round, Tone t) override {
        recomp::menu_look::FillRound(canvas, x, y, w, std::max(1.0f, h), round, Colour(t));
    }
    void frame(float x, float y, float w, float h, float round, float thick, Tone t) override {
        const float x1 = std::round(x + w), y1 = std::round(y + h), line = std::max(1.0f, std::round(thick)), r = std::ceil(round);
        x = std::round(x), y = std::round(y), w = x1 - x, h = y1 - y;
        const Color c = Colour(t);
        canvas.Fill(x + r, y, w - 2 * r, line, c);
        canvas.Fill(x + r, y1 - line, w - 2 * r, line, c);
        canvas.Fill(x, y + r, line, h - 2 * r, c);
        canvas.Fill(x1 - line, y + r, line, h - 2 * r, c);
        for (const float cx : {x + r, x1 - r}) {
            for (const float cy : {y + r, y1 - r}) {
                pads.Shape(cx < x + w / 2 ? x : cx, cy < y + h / 2 ? y : cy, r, r, c,
                           [=](float px, float py) { return std::fabs(std::hypot(px - cx, py - cy) - (r - line / 2)) - line / 2; });
            }
        }
    }
    void text(float x, float y, float size, bool bold, Tone t, const std::string &s) override {
        Hand(bold).Draw(std::round(x), std::round(few ? y + (size - 7 * Dot(size)) / 2 : y + 0.286f * size), Dot(size), Colour(t), s);
    }
    float width(float size, bool bold, const std::string &s) override { return Hand(bold).Width(s, Dot(size)); }
    void mark(float x, float y, float h, Tone t) override { recomp::menu_look::AgMark(canvas, x, y, h / 27, Colour(t)); }
    float pad_width(float h, const std::string &name) override { return pads.Width(name, h); }
    void pad(float x, float y, float h, const std::string &name) override { pads.Draw(std::round(x), std::round(y), std::round(h), name); }
};

Key OfKey(SDL_Scancode key) {
    switch (key) {
    case SDL_SCANCODE_UP: return Key::UP;
    case SDL_SCANCODE_DOWN: return Key::DOWN;
    case SDL_SCANCODE_LEFT: return Key::LEFT;
    case SDL_SCANCODE_RIGHT: return Key::RIGHT;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_Y: return Key::OK;
    case SDL_SCANCODE_DELETE: case SDL_SCANCODE_BACKSPACE: case SDL_SCANCODE_N: return Key::AWAY;
    case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_AC_BACK: return Key::BACK;
    default: return Key::NONE;
    }
}
// What is printed on a controller's button (on Nintendo's, A and B are the other way round than Xbox's)
Key OfButton(SDL_Gamepad *pad, SDL_GamepadButton button) {
    switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return Key::UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return Key::DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return Key::LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return Key::RIGHT;
    case SDL_GAMEPAD_BUTTON_START: return Key::START;
    default: break;
    }
    switch (SDL_GetGamepadButtonLabel(pad, button)) {
    case SDL_GAMEPAD_BUTTON_LABEL_A: case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return Key::OK;
    case SDL_GAMEPAD_BUTTON_LABEL_B: case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return Key::BACK;
    case SDL_GAMEPAD_BUTTON_LABEL_X: case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return Key::AWAY;
    case SDL_GAMEPAD_BUTTON_LABEL_Y: case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return Key::NONE;
    default: break;
    }
    return button == SDL_GAMEPAD_BUTTON_SOUTH ? Key::OK : button == SDL_GAMEPAD_BUTTON_EAST ? Key::BACK : button == SDL_GAMEPAD_BUTTON_WEST ? Key::AWAY : Key::NONE;
}
// The button for it, as it is printed on the controller used
std::string Button(const PadUsed &pad, Key key) {
    const SDL_GamepadType type = pad.Kind();
    return key == Key::START  ? Printed(type, SDL_GAMEPAD_BUTTON_START)
           : key == Key::AWAY ? Printed(type, Nintendo(type) ? SDL_GAMEPAD_BUTTON_NORTH : SDL_GAMEPAD_BUTTON_WEST)
                              : pad.Name(key == Key::OK ? PadUsed::Confirm : PadUsed::Back);
}
}

bool LobbyCard::Event(const SDL_Event &ev) {
    Key key = Key::NONE;
    switch (ev.type) {
    case SDL_EVENT_KEY_DOWN:
        if (ev.key.mod & (SDL_KMOD_ALT | SDL_KMOD_CTRL)) return false; // (Alt+Enter: full screen)
        key = OfKey(ev.key.scancode);
        if (key == Key::NONE) return false;
        if (!ev.key.repeat || key == Key::UP || key == Key::DOWN) keys.push_back(key);
        return true;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        key = OfButton(SDL_GetGamepadFromID(ev.gbutton.which), static_cast<SDL_GamepadButton>(ev.gbutton.button));
        if (key != Key::NONE) keys.push_back(key);
        return true;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        if (ev.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTX && ev.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTY) return false;
        const bool down = ev.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY;
        const int v = ev.gaxis.value, now = v < -20000 ? -1 : v > 20000 ? 1 : v > -12000 && v < 12000 ? 0 : pushed[down];
        if (now && now != pushed[down]) {
            keys.push_back(down ? now < 0 ? Key::UP : Key::DOWN : now < 0 ? Key::LEFT : Key::RIGHT);
        }
        pushed[down] = now;
        return true;
    }
    case SDL_EVENT_MOUSE_MOTION:
        mouseX = ev.motion.x, mouseY = ev.motion.y;
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (ev.button.button != SDL_BUTTON_LEFT) return true;
        clickX = mouseX = ev.button.x, clickY = mouseY = ev.button.y;
        click = true;
        return true;
    case SDL_EVENT_MOUSE_BUTTON_UP: case SDL_EVENT_MOUSE_WHEEL: return true;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE: mouseX = mouseY = -1; return false;
    default: return false;
    }
}

bool LobbyCard::Draw(std::vector<uint32_t> &pixels, int width, int height, float across, float down, const recomp::MenuFont *font, bool tiny, const PadUsed &pad, const Now &now, const Act &act) {
    View view = now();
    bool stay = true;
    for (const Key key : keys) {
        const Choice c = hand.press(key, view);
        if (c.what == Choice::LEAVE) stay = false;
        else if (c.what != Choice::NONE) {
            act(c);
            view = now();
        }
    }
    keys.clear();
    pixels.assign(static_cast<size_t>(width) * height, recomp::menu_look::Packed(Colour(ag::lobby::CARD)));
    Screen screen(pixels.data(), width, height, font, tiny);
    const float w = static_cast<float>(width), h = static_cast<float>(height);
    // (as large as the launcher's, and always all of it, however small the window)
    screen.s = tiny ? std::max(1.0f, std::floor(std::min(h / 224, w / 384)))
                    : std::min({std::clamp(std::min(w / 1180, h / 700), 0.8f, 3.0f) * 1.12f, (h - 12) / ag::lobby::Hand::height(view, 1), w / 830});
    if (pad.now) {
        screen.button = [&pad](Key key) { return Button(pad, key); };
        screen.pads.plain = Nintendo(pad.Kind());
    } else {
        screen.mx = (click ? clickX : mouseX) * across, screen.my = (click ? clickY : mouseY) * down, screen.click = click;
    }
    click = false;
    if (!tiny) {
        screen.canvas.Fill(0, 0, 5 * screen.s, h, Colour(ag::lobby::ACCENT));
    }
    if (const Choice c = hand.draw(screen, 0, 0, w, h, view); c.what == Choice::LEAVE) {
        stay = false;
    } else if (c.what != Choice::NONE) {
        act(c);
    }
    if (static const char *const shot = std::getenv("AG_ONLINE_TEST_SHOT"); shot) { // (tests)
        std::string is = hand.state() + std::to_string(view.places) + (view.complete ? "c" : "") + (pad.now ? "p" : "") + view.code + view.note;
        for (const ag::lobby::Person &one : view.people) is += "|" + one.name + std::to_string(static_cast<int>(one.is)) + (one.ready ? "r" : "");
        if (is != seen && looks < 60) {
            seen = is;
            if (SDL_Surface *all = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_ABGR8888, pixels.data(), width * 4)) {
                SDL_SaveBMP(all, (std::string(shot) + ".l" + std::to_string(++looks) + ".bmp").c_str());
                SDL_DestroySurface(all);
            }
        }
    }
    return stay;
}

void CopyText(const std::string &text) {
    const char *file = std::getenv("NGL_TEST_CLIPBOARD");
    if (!file) {
        SDL_SetClipboardText(text.c_str());
    } else if (FILE *f = std::fopen(file, "wb")) {
        std::fputs(text.c_str(), f);
        std::fclose(f);
    }
}
}
