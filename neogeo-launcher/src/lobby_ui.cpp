// SPDX-License-Identifier: GPL-3.0-only
#include "lobby_ui.h"
#include "arcade_look.h"
#include "ngl_net.h"
#include <cctype>

namespace ag::lobby {
namespace {
struct Screen final : Painter {
    ImDrawList *dl;
    explicit Screen(ImDrawList *list) : dl(list) {}
    static ImU32 colour(Tone t)
    {
        switch (t) {
        case CARD: return arcade::BG;
        case ROW: return arcade::SURFACE;
        case FIELD: return arcade::FIELD;
        case FIELD_HOT: return arcade::SURFACE_HI;
        case LINE: return arcade::LINE;
        case ACCENT: return arcade::ACCENT;
        case ACCENT_HOT: return arcade::ACCENT_HOVER;
        case ON_ACCENT: return arcade::ON_ACCENT;
        case SECOND: return arcade::SECOND;
        case THIRD: return arcade::THIRD;
        case GOOD: return arcade::SUCCESS;
        case WARN: return arcade::WARN;
        case BAD: return arcade::DANGER;
        default: return arcade::TEXT;
        }
    }
    static ImFont *font(bool bold) { return bold ? arcade::semibold() : arcade::regular(); }
    void box(float x, float y, float w, float h, float round, Tone t) override { dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), colour(t), round); }
    void frame(float x, float y, float w, float h, float round, float thick, Tone t) override { dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), colour(t), round, 0, thick); }
    void text(float x, float y, float size, bool bold, Tone t, const std::string &s) override { arcade::text(dl, font(bold), size, x, y, colour(t), s); }
    float width(float size, bool bold, const std::string &s) override { return arcade::text_w(font(bold), size, s); }
    void mark(float x, float y, float h, Tone t) override { arcade::ag_mark(dl, ImVec2(x, y), h / 27, colour(t)); }
    void pad(float x, float y, float h, const std::string &name) override { arcade::pad(dl, name, x, y, h); }
    float pad_width(float h, const std::string &name) override { return arcade::pad_w(name, h); }
};
Key of_key(SDL_Scancode k)
{
    switch (k) {
    case SDL_SCANCODE_UP: return Key::UP;
    case SDL_SCANCODE_DOWN: return Key::DOWN;
    case SDL_SCANCODE_LEFT: return Key::LEFT;
    case SDL_SCANCODE_RIGHT: return Key::RIGHT;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_Y: return Key::OK;
    case SDL_SCANCODE_DELETE: case SDL_SCANCODE_BACKSPACE: case SDL_SCANCODE_N: return Key::AWAY;
    case SDL_SCANCODE_ESCAPE: return Key::BACK;
    default: return Key::NONE;
    }
}
Key of_button(int b)
{
    switch (b) {
    case SDL_CONTROLLER_BUTTON_DPAD_UP: return Key::UP;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return Key::DOWN;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return Key::LEFT;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return Key::RIGHT;
    case SDL_CONTROLLER_BUTTON_A: return Key::OK;
    case SDL_CONTROLLER_BUTTON_X: return Key::AWAY;
    case SDL_CONTROLLER_BUTTON_B: return Key::BACK;
    case SDL_CONTROLLER_BUTTON_START: return Key::START;
    default: return Key::NONE;
    }
}
}

bool Wait::event(const SDL_Event &e)
{
    Key k = Key::NONE;
    switch (e.type) {
    case SDL_KEYDOWN:
        k = of_key(e.key.keysym.scancode);
        if (k == Key::NONE) return false;
        if (!e.key.repeat || k == Key::UP || k == Key::DOWN) keys.push_back(k);
        return true;
    case SDL_CONTROLLERBUTTONDOWN:
        k = of_button(e.cbutton.button);
        if (k != Key::NONE) keys.push_back(k);
        return true;
    case SDL_CONTROLLERAXISMOTION: {
        if (e.caxis.axis != SDL_CONTROLLER_AXIS_LEFTX && e.caxis.axis != SDL_CONTROLLER_AXIS_LEFTY) return false;
        const bool down = e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY;
        const int v = e.caxis.value, now = v < -20000 ? -1 : v > 20000 ? 1 : v > -12000 && v < 12000 ? 0 : pushed[down];
        if (now && now != pushed[down]) keys.push_back(down ? now < 0 ? Key::UP : Key::DOWN : now < 0 ? Key::LEFT : Key::RIGHT);
        pushed[down] = now;
        return true;
    }
    case SDL_MOUSEMOTION: mx = (float)e.motion.x; my = (float)e.motion.y; return true;
    case SDL_MOUSEBUTTONDOWN:
        if (e.button.button != SDL_BUTTON_LEFT) return true;
        cx = mx = (float)e.button.x; cy = my = (float)e.button.y;
        click = true;
        return true;
    case SDL_WINDOWEVENT: if (e.window.event == SDL_WINDOWEVENT_LEAVE) mx = my = -1; return false;
    default: return false;
    }
}

bool Wait::draw(ImDrawList *dl, ImVec2 pos, ImVec2 size, float s, const std::string &line, const std::function<std::string(int)> &button)
{
    View v;
    auto now = [&]() {
        v = ngl_net_lobby();
        v.title = title;
        v.line = line;
        for (char &l : v.line) l = (char)toupper((unsigned char)l);
        v.line = arcade::nice(v.line);
        while (!v.line.empty() && v.line.back() == '.') v.line.pop_back();
    };
    bool stay = true;
    auto want = [&](const Choice &c) {
        if (c.what == Choice::LEAVE) stay = false;
        else if (c.what != Choice::NONE) { ngl_net_lobby_do(c); now(); }
    };
    now();
    for (const Key k : keys) want(hand.press(k, v));
    keys.clear();
    Screen p(dl);
    p.s = std::min({ s, (size.y - 12) / Hand::height(v, 1), size.x / 830 });   /* (all of it is always there, however small the window) */
    if (button) p.button = [&](Key k) { return button(k == Key::OK ? SDL_CONTROLLER_BUTTON_A : k == Key::AWAY ? SDL_CONTROLLER_BUTTON_X : k == Key::BACK ? SDL_CONTROLLER_BUTTON_B : SDL_CONTROLLER_BUTTON_START); };
    else { p.mx = click ? cx : mx; p.my = click ? cy : my; p.click = click; }
    click = false;
    want(hand.draw(p, pos.x, pos.y, size.x, size.y, v));
    std::string looks = hand.state() + std::to_string(v.places) + (v.complete ? "c" : "") + (button ? "p" : "") + v.code;
    for (const Person &one : v.people) looks += "|" + one.name + std::to_string((int)one.is) + (one.ready ? "r" : "");
    if (looks != seen) { seen = looks; changes++; }
    return stay;
}
}
