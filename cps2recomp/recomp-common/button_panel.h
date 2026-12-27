// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of recomp-common: https://github.com/tmcleroy/recomp-common
//
// "Set up buttons" in the game, at any time from its menu: an arcade panel drawn as the menu draws (arrow keys for the
// lever, two rows of three buttons LP MP HP over LK MK HK, Coin and Start) over the stopped game, one lit at a time, and the player presses whatever button on
// their own stick or pad they want for it. What matters is where the button is on their panel, not what the stick's
// maker printed on it (or didn't): a player sets "Light punch" by pressing the top left button, not by finding out
// which of a pad's names that button is.
//
// It sets the game's own actions (the port's bindings: settings.ini's [gamepadN] and [keyboardN], as the launcher's
// Controllers page does), on the gamepad's inputs as SDL already knows them: a stick SDL can't read right at all wants
// the launcher's controller-level Set up buttons first (pad_setup.h). Steps:
//
//   Pick     "Press any button on the controller to set up": the gamepad pressed is the player's whose gamepad it is
//            (the port's playerOf); a keyboard's 1 to 4 sets up that player's keys
//   Buttons  each of the port's steps in turn, its button lit on the panel; any button or trigger (a key) is taken for
//            it. One already taken in this setup skips the step (it stays as it was, unless that was the button now
//            taken). The directions first (a gamepad's d-pad or buttons; its left stick always moves, and pushed the way
//            asked for keeps that direction as it was).
//   Test     the panel lights what is pressed, the lever too: Start keeps it all, Coin sets them up again
//
// Esc, a gamepad's Guide button, or its Start and Select together leave at any time with nothing changed, as does the
// mouse's right button, a click off the card or on Back; Keep and Again are Start's and Coin's; a key clicked sets
// that one alone. The port opens it from a menu command,
// gives it every event while it is open (none go to the game, which doesn't run), draws it over the game's picture
// each frame and, on Done, puts Given() into its bindings (ApplyButtonSetup) and settings.ini. Header only, SDL 3.
#pragma once

#include <SDL3/SDL.h>

#include "i18n.h"
#include "menu_look.h"
#include "menu_sdl.h"
#include "text.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace recomp::sdl {

// Where a step's button is on the panel
enum class PanelPlace { Button, Start, Coin, Up, Down, Left, Right };

// One thing to press for: the port's action (its place in the port's table), what it is called, the few letters on its
// button, and where the button is (Button: `slot` 0 to 5, the top row 0 1 2 left to right, the bottom row 3 4 5)
struct ButtonStep {
    int action = 0;
    std::string title; // "Light punch" (as shown, through the port's Tr)
    std::string label; // "LP"
    PanelPlace place = PanelPlace::Button;
    int slot = 0;
};

// How the buttons are laid out: `rows` rows of `columns`, slot 0 first in the top row, left to right (the default, two
// rows of three, is a six-button stick's; one row of four is a Neo Geo control panel's A B C D). The panel's buttons
// share the width of three, so more columns make narrower buttons, not a wider card.
struct PanelLayout {
    int columns = 3;
    int rows = 2;
};

// An input: a gamepad's button or trigger (button, axis as the port's PadInput) or a key
struct PanelInput {
    int button = -1;
    int axis = -1;
    SDL_Scancode key = SDL_SCANCODE_UNKNOWN;
    bool Any() const { return button >= 0 || axis >= 0 || key != SDL_SCANCODE_UNKNOWN; }
    bool operator==(const PanelInput &other) const { return button == other.button && axis == other.axis && key == other.key; }
    bool operator!=(const PanelInput &other) const { return !(*this == other); }
};

// What was set: the step's action and its input now
struct ButtonGiven {
    int action;
    PanelInput input;
};

constexpr int kPanelTriggerPressed = 16000; // (bindings.h's kTriggerPressed: a trigger past halfway is pressed)

class ButtonSetup {
public:
    enum class Result { Open, Done, Cancelled };
    enum class Stage { Pick, Buttons, Test };

    // `steps`: the buttons in the order asked, then Start and Coin (any can be left out), and, for a keyboard, the four
    // directions (PanelPlace Up..Right, asked first). `layout`: where the buttons' slots are. `players`: how many the game has. `playerOf`: whose a gamepad is
    // (0 to 3; -1 nobody's). `current`: what an action is now for a player, on a gamepad (true) or the keyboard.
    void Start(std::vector<ButtonStep> steps, int players, std::function<int(SDL_JoystickID)> playerOf,
               std::function<PanelInput(int player, bool gamepad, int action)> current, PanelLayout layout = {}) {
        m_layout = {std::clamp(layout.columns, 1, 6), std::clamp(layout.rows, 1, 3)};
        m_steps = std::move(steps);
        m_players = std::clamp(players, 1, 4);
        m_playerOf = std::move(playerOf);
        m_current = std::move(current);
        m_open = true;
        m_stage = Stage::Pick;
        m_note.clear();
        m_held = PanelInput();
        m_pad = 0;
        m_player = 0;
        m_gamepad = false;
    }
    bool IsOpen() const { return m_open; }
    Stage stage() const { return m_stage; }
    int Player() const { return m_player; }
    bool Gamepad() const { return m_gamepad; }
    SDL_JoystickID Pad() const { return m_pad; }
    // The step being asked for (Buttons), its place in the steps
    int Step() const { return m_step; }
    const std::vector<ButtonStep> &Steps() const { return m_steps; }
    // What the steps' actions are now (those this setup didn't reach or skipped: as they were)
    std::vector<ButtonGiven> Given() const {
        std::vector<ButtonGiven> given;
        for (size_t i = 0; i < m_steps.size(); i++) {
            if (Asked(static_cast<int>(i))) {
                given.push_back({m_steps[i].action, m_now[i]});
            }
        }
        return given;
    }
    // ... of those, the ones this setup changed
    std::vector<ButtonGiven> Changed() const {
        std::vector<ButtonGiven> changed;
        for (size_t i = 0; i < m_steps.size(); i++) {
            if (Asked(static_cast<int>(i)) && m_now[i] != m_was[i]) {
                changed.push_back({m_steps[i].action, m_now[i]});
            }
        }
        return changed;
    }

    // An event while it is open (every one is its own; the port gives the game none). Done: Given() is to be kept.
    // `window` and `place`: where the picture it is drawn on is shown (menu_sdl.h's MenuPlace, as the menu's mouse
    // has it), for the mouse; without them the mouse does nothing.
    Result Event(const SDL_Event &ev, SDL_Window *window = nullptr, const MenuPlace *place = nullptr) {
        if (!m_open) {
            return Result::Open;
        }
        if (ev.type == SDL_EVENT_MOUSE_MOTION || ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            return Mouse(ev, window, place);
        }
        PanelInput input;
        bool down = false, up = false;
        SDL_JoystickID from = 0;
        switch (ev.type) {
        case SDL_EVENT_KEY_DOWN:
            if (ev.key.repeat) {
                return Result::Open;
            }
            if (ev.key.scancode == SDL_SCANCODE_ESCAPE || ev.key.scancode == SDL_SCANCODE_AC_BACK) {
                return Close(Result::Cancelled);
            }
            input.key = ev.key.scancode;
            down = true;
            break;
        case SDL_EVENT_KEY_UP:
            input.key = ev.key.scancode;
            up = true;
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE) {
                return Close(Result::Cancelled);
            }
            // (Start and Select together, as they open the menu: where Steam takes Guide, a Steam Deck's way out)
            if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_START || ev.gbutton.button == SDL_GAMEPAD_BUTTON_BACK) {
                SDL_Gamepad *pad = SDL_GetGamepadFromID(ev.gbutton.which);
                const SDL_GamepadButton other = ev.gbutton.button == SDL_GAMEPAD_BUTTON_START ? SDL_GAMEPAD_BUTTON_BACK : SDL_GAMEPAD_BUTTON_START;
                if (pad && SDL_GetGamepadButton(pad, other)) {
                    return Close(Result::Cancelled);
                }
            }
            input.button = ev.gbutton.button;
            from = ev.gbutton.which;
            down = true;
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            input.button = ev.gbutton.button;
            from = ev.gbutton.which;
            up = true;
            break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            if (ev.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX || ev.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {
                return Stick(ev.gaxis.which, ev.gaxis.axis, ev.gaxis.value);
            }
            if (ev.gaxis.axis != SDL_GAMEPAD_AXIS_LEFT_TRIGGER && ev.gaxis.axis != SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
                return Result::Open; // (the right stick: nothing of the game's)
            }
            input.axis = ev.gaxis.axis;
            from = ev.gaxis.which;
            down = ev.gaxis.value >= kPanelTriggerPressed;
            up = ev.gaxis.value < kPanelTriggerPressed / 2;
            if (down && m_held == input) {
                return Result::Open; // (still held: one press)
            }
            break;
        default:
            return Result::Open;
        }
        if (up) {
            if (m_held == input) {
                m_held = PanelInput();
            }
            return Result::Open;
        }
        if (!down) {
            return Result::Open;
        }
        switch (m_stage) {
        case Stage::Pick:
            return Pick(input, from);
        case Stage::Buttons:
            return Press(input, from);
        case Stage::Test:
            return Try(input, from);
        }
        return Result::Open;
    }

    // Over a picture of 32-bit pixels (red in the low byte), the game's as it was: the panel and what to do, in the
    // in-game menu's look (`crt`: its CRT look, the menu's Compact(); `font`: the menu's, nullptr the dot font). Drawn
    // each frame while open (trying them, what is held lights up); `ticks` SDL_GetTicks().
    void Draw(uint32_t *pixels, int width, int height, uint64_t ticks, bool crt = false, const MenuFont *font = nullptr) const;

private:
    // (a step this setup asks for: every one, a gamepad's directions too)
    bool Asked(int step) const {
        return step >= 0 && step < static_cast<int>(m_steps.size());
    }
    static bool Way(PanelPlace place) {
        return place == PanelPlace::Up || place == PanelPlace::Down || place == PanelPlace::Left || place == PanelPlace::Right;
    }
    // The left stick: it always moves the character (bindings can't hold one of its ways), so pushed the way asked for
    // it leaves that direction as it was and goes on
    Result Stick(SDL_JoystickID from, int axis, int value) {
        if (std::abs(value) < kPanelTriggerPressed / 2) {
            m_stickHeld = false;
            return Result::Open;
        }
        if (m_stage != Stage::Buttons || !m_gamepad || from != m_pad || m_stickHeld || std::abs(value) < kPanelTriggerPressed ||
            !Asked(m_step)) {
            return Result::Open;
        }
        const PanelPlace way = axis == SDL_GAMEPAD_AXIS_LEFTX ? (value < 0 ? PanelPlace::Left : PanelPlace::Right)
                                                             : (value < 0 ? PanelPlace::Up : PanelPlace::Down);
        const ButtonStep &step = m_steps[static_cast<size_t>(m_step)];
        if (step.place != way) {
            return Result::Open;
        }
        m_stickHeld = true;
        m_note = i18n::TrFormat("{}: the stick always moves it, so it is kept as it was.", {i18n::Tr(step.title)});
        Next();
        return Result::Open;
    }
    // The mouse: a left click on Back (or off the card) leaves, on Keep or Again does what Start or Coin does, on a key
    // sets that one alone; a right click leaves
    Result Mouse(const SDL_Event &ev, SDL_Window *window, const MenuPlace *place) {
        if (!place || place->w <= 0 || place->h <= 0) {
            return Result::Open;
        }
        const bool motion = ev.type == SDL_EVENT_MOUSE_MOTION;
        if ((motion ? ev.motion.which : ev.button.which) == SDL_TOUCH_MOUSEID) {
            return Result::Open;
        }
        const float density = window ? SDL_GetWindowPixelDensity(window) : 1.0f;
        const float d = density > 0 ? density : 1.0f;
        float x = 0, y = 0;
        place->ToMenu((motion ? ev.motion.x : ev.button.x) * d, (motion ? ev.motion.y : ev.button.y) * d, x, y);
        m_mouseX = x;
        m_mouseY = y;
        if (motion) {
            return Result::Open;
        }
        if (ev.button.button == SDL_BUTTON_RIGHT) {
            return Close(Result::Cancelled);
        }
        if (ev.button.button != SDL_BUTTON_LEFT) {
            return Result::Open;
        }
        const Hit *hit = HitAt(x, y);
        if (!hit) {
            const bool onCard = x >= m_card[0] && y >= m_card[1] && x < m_card[0] + m_card[2] && y < m_card[1] + m_card[3];
            return onCard ? Result::Open : Close(Result::Cancelled);
        }
        switch (hit->kind) {
        case HitKind::Back: return Close(Result::Cancelled);
        case HitKind::Keep: return Close(Result::Done);
        case HitKind::Again: Again(); return Result::Open;
        case HitKind::Key:
            if (m_stage != Stage::Pick && Asked(hit->step)) {
                m_stage = Stage::Buttons;
                m_step = hit->step;
                m_single = true;
                m_held = PanelInput();
                m_note.clear();
            }
            return Result::Open;
        }
        return Result::Open;
    }
    void Again() {
        const std::vector<PanelInput> was = m_was;
        Begin();
        m_was = was; // (Changed() is against what the game had)
    }
    Result Close(Result result) {
        m_open = false;
        return result;
    }
    bool Ours(const PanelInput &input, SDL_JoystickID from) const {
        return m_gamepad ? (input.key == SDL_SCANCODE_UNKNOWN && from == m_pad) : input.key != SDL_SCANCODE_UNKNOWN;
    }
    void Begin() {
        m_now.assign(m_steps.size(), PanelInput());
        for (size_t i = 0; i < m_steps.size(); i++) {
            m_now[i] = m_current ? m_current(m_player, m_gamepad, m_steps[i].action) : PanelInput();
        }
        m_was = m_now;
        m_taken.assign(m_steps.size(), false);
        m_stage = Stage::Buttons;
        m_step = -1;
        m_single = false;
        Next();
    }
    void Next() {
        if (m_single) { // (a key clicked: that one alone, then trying them again)
            m_single = false;
            m_stage = Stage::Test;
            return;
        }
        do {
            m_step++;
        } while (m_step < static_cast<int>(m_steps.size()) && !Asked(m_step));
        if (m_step >= static_cast<int>(m_steps.size())) {
            m_stage = Stage::Test;
        }
    }
    Result Pick(const PanelInput &input, SDL_JoystickID from) {
        if (input.key != SDL_SCANCODE_UNKNOWN) {
            const int player = input.key >= SDL_SCANCODE_1 && input.key <= SDL_SCANCODE_4 ? input.key - SDL_SCANCODE_1 : -1;
            if (player < 0 || player >= m_players) {
                return Result::Open;
            }
            m_gamepad = false;
            m_player = player;
        } else {
            const int player = m_playerOf ? m_playerOf(from) : 0;
            if (player < 0 || player >= m_players) {
                m_note = i18n::Tr("That controller plays for nobody: choose its player on the launcher's Controllers page.");
                return Result::Open;
            }
            m_gamepad = true;
            m_pad = from;
            m_player = player;
        }
        m_held = input; // (let go before it counts for the first button)
        m_note.clear();
        Begin();
        return Result::Open;
    }
    Result Press(const PanelInput &input, SDL_JoystickID from) {
        if (!Ours(input, from) || m_held == input) {
            return Result::Open;
        }
        m_held = input;
        for (size_t i = 0; i < m_steps.size(); i++) {
            if (m_taken[i] && m_now[i] == input) {
                m_note = i18n::TrFormat("Skipped {1}: that button is {2}.", {i18n::Tr(m_steps[static_cast<size_t>(m_step)].title),
                                                                             i18n::Tr(m_steps[i].title)});
                Next();
                return Result::Open;
            }
        }
        m_note.clear();
        m_now[static_cast<size_t>(m_step)] = input;
        m_taken[static_cast<size_t>(m_step)] = true;
        // (a step skipped earlier that had this input: it no longer has, as the game will see it)
        for (size_t i = 0; i < m_steps.size(); i++) {
            if (static_cast<int>(i) != m_step && !m_taken[i] && m_now[i] == input) {
                m_now[i] = PanelInput();
            }
        }
        Next();
        return Result::Open;
    }
    Result Try(const PanelInput &input, SDL_JoystickID from) {
        if (!Ours(input, from)) {
            return Result::Open;
        }
        int start = -1, coin = -1;
        for (size_t i = 0; i < m_steps.size(); i++) {
            start = m_steps[i].place == PanelPlace::Start && m_now[i].Any() ? static_cast<int>(i) : start;
            coin = m_steps[i].place == PanelPlace::Coin && m_now[i].Any() ? static_cast<int>(i) : coin;
        }
        // (with no Start: the gamepad's own, or Enter)
        const bool keep = start >= 0 ? m_now[static_cast<size_t>(start)] == input
                                     : input.button == SDL_GAMEPAD_BUTTON_START || input.key == SDL_SCANCODE_RETURN;
        if (keep || input.key == SDL_SCANCODE_RETURN || input.key == SDL_SCANCODE_KP_ENTER) {
            return Close(Result::Done);
        }
        if (coin >= 0 && m_now[static_cast<size_t>(coin)] == input) {
            m_held = input;
            Again();
            return Result::Open;
        }
        return Result::Open;
    }
    // Whether the step's input (Test), or the lever's way, is held now
    bool Held(size_t step) const;
    bool LeverHeld(PanelPlace way) const;

    std::vector<ButtonStep> m_steps;
    int m_players = 2;
    std::function<int(SDL_JoystickID)> m_playerOf;
    std::function<PanelInput(int, bool, int)> m_current;
    bool m_open = false;
    Stage m_stage = Stage::Pick;
    int m_step = 0;
    int m_player = 0;
    bool m_gamepad = false;
    SDL_JoystickID m_pad = 0;
    PanelLayout m_layout;
    std::vector<PanelInput> m_now, m_was;
    std::vector<bool> m_taken;
    PanelInput m_held; // (pressed last, until let go: a press, not a hold, is taken)
    std::string m_note; // (translated)
    bool m_single = false;    // (a key clicked: only it is asked for)
    bool m_stickHeld = false; // (the stick pushed, until it is back)
    // What the mouse can click, as last drawn (in the picture's pixels), and where it is
    enum class HitKind { Back, Keep, Again, Key };
    struct Hit {
        float x, y, w, h;
        HitKind kind;
        int step;
    };
    mutable std::vector<Hit> m_hits;
    mutable float m_card[4] = {0, 0, 0, 0};
    float m_mouseX = -1, m_mouseY = -1;
    const Hit *HitAt(float x, float y) const {
        for (const Hit &hit : m_hits) {
            if (x >= hit.x && y >= hit.y && x < hit.x + hit.w && y < hit.y + hit.h) {
                return &hit;
            }
        }
        return nullptr;
    }
};

// The setup's inputs into the port's bindings (recomp-common/launcher/src/bindings.h's Bindings and BindTable, as
// templates here so this header needs neither): each given action's input for the player, and any other action of the
// player's (on the keyboard: of any player's) that had one of those inputs loses it, as a button does one thing.
// Returns each (player, action) changed, for the port to write to settings.ini.
template <typename Bindings, typename Table>
std::vector<std::pair<int, int>> ApplyButtonSetup(Bindings &b, const Table &table, int player, bool gamepad,
                                                  const std::vector<ButtonGiven> &given) {
    std::vector<std::pair<int, int>> changed;
    auto padOf = [&](int p, int action) { return PanelInput{b.pad[p][action].button, b.pad[p][action].axis, SDL_SCANCODE_UNKNOWN}; };
    auto keyOf = [&](int p, int action) { return PanelInput{-1, -1, b.key[p][action]}; };
    auto set = [&](int p, int action, const PanelInput &input) {
        if (gamepad) {
            if (padOf(p, action) == PanelInput{input.button, input.axis, SDL_SCANCODE_UNKNOWN}) {
                return;
            }
            b.pad[p][action].button = input.button;
            b.pad[p][action].axis = input.axis;
        } else {
            if (b.key[p][action] == input.key) {
                return;
            }
            b.key[p][action] = input.key;
        }
        changed.emplace_back(p, action);
    };
    for (const ButtonGiven &g : given) {
        if (g.action >= 0 && g.action < table.count) {
            set(player, g.action, gamepad ? PanelInput{g.input.button, g.input.axis, SDL_SCANCODE_UNKNOWN} : PanelInput{-1, -1, g.input.key});
        }
    }
    for (int p = 0; p < table.players; p++) {
        if (gamepad && p != player) {
            continue;
        }
        for (int action = 0; action < table.count; action++) {
            const bool mine = p == player && std::any_of(given.begin(), given.end(), [&](const ButtonGiven &g) { return g.action == action; });
            if (mine) {
                continue;
            }
            const PanelInput now = gamepad ? padOf(p, action) : keyOf(p, action);
            if (!now.Any()) {
                continue;
            }
            for (const ButtonGiven &g : given) {
                const PanelInput theirs = gamepad ? PanelInput{g.input.button, g.input.axis, SDL_SCANCODE_UNKNOWN} : PanelInput{-1, -1, g.input.key};
                if (theirs.Any() && theirs == now) {
                    set(p, action, PanelInput());
                    break;
                }
            }
        }
    }
    return changed;
}

// The usual steps of a six-button game: its buttons (`names`, up to six: the top row's three then the bottom row's,
// "Light punch" and so on for a fighting game, LP and so on on the buttons), Start and Coin, and a keyboard's four
// directions; `actions` each one's place in the port's table (directions, the six buttons, Start, Coin: -1 left out)
inline std::vector<ButtonStep> SixButtonSteps(const std::vector<std::string> &names, const std::vector<std::string> &labels,
                                              const int (&directions)[4], const std::vector<int> &buttons, int start, int coin) {
    std::vector<ButtonStep> steps;
    const PanelPlace ways[4] = {PanelPlace::Up, PanelPlace::Down, PanelPlace::Left, PanelPlace::Right};
    const char *wayNames[4] = {"Up", "Down", "Left", "Right"};
    for (int i = 0; i < 4; i++) {
        if (directions[i] >= 0) {
            steps.push_back({directions[i], wayNames[i], "", ways[i], 0});
        }
    }
    for (size_t i = 0; i < buttons.size() && i < 6; i++) {
        if (buttons[i] >= 0) {
            steps.push_back({buttons[i], i < names.size() ? names[i] : "", i < labels.size() ? labels[i] : "", PanelPlace::Button,
                             static_cast<int>(i)});
        }
    }
    if (start >= 0) {
        steps.push_back({start, "Start", "START", PanelPlace::Start, 0});
    }
    if (coin >= 0) {
        steps.push_back({coin, "Coin", "COIN", PanelPlace::Coin, 0});
    }
    return steps;
}

// ---- drawing ---------------------------------------------------------------------------------

namespace panel_draw {

// A filled triangle pointing up, down, left or right, inside the square of side `size` centred on (cx, cy)
inline void Arrow(const text::Canvas &canvas, float cx, float cy, float size, PanelPlace way, text::Color c) {
    const float h = std::round(size * 0.5f), half = std::round(size * 0.5f);
    const bool across = way == PanelPlace::Left || way == PanelPlace::Right;
    for (int i = 0; i < static_cast<int>(h); i++) {
        // (row i from the point: its half-width grows to `half` at the base)
        const float reach = std::round(half * (i + 1) / h);
        const bool back = way == PanelPlace::Down || way == PanelPlace::Right;
        const float at = std::round((back ? cy + h / 2 - 1 - i : cy - h / 2 + i));
        const float atX = std::round((back ? cx + h / 2 - 1 - i : cx - h / 2 + i));
        if (across) {
            canvas.Fill(atX, std::round(cy - reach), 1, 2 * reach, c);
        } else {
            canvas.Fill(std::round(cx - reach), at, 2 * reach, 1, c);
        }
    }
}

} // namespace panel_draw

inline bool ButtonSetup::Held(size_t step) const {
    if (step >= m_now.size()) {
        return false;
    }
    const PanelInput &input = m_now[step];
    if (m_gamepad) {
        SDL_Gamepad *pad = SDL_GetGamepadFromID(m_pad);
        if (!pad) {
            return false;
        }
        return input.button >= 0 ? SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(input.button))
               : input.axis >= 0 ? SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(input.axis)) >= kPanelTriggerPressed
                                 : false;
    }
    int count = 0;
    const bool *keys = SDL_GetKeyboardState(&count);
    return input.key != SDL_SCANCODE_UNKNOWN && keys && static_cast<int>(input.key) < count && keys[input.key];
}

inline bool ButtonSetup::LeverHeld(PanelPlace way) const {
    for (size_t i = 0; i < m_steps.size(); i++) {
        if (m_steps[i].place == way && Held(i)) {
            return true;
        }
    }
    if (!m_gamepad) {
        return false;
    }
    SDL_Gamepad *pad = SDL_GetGamepadFromID(m_pad);
    if (!pad) {
        return false;
    }
    const int x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX), y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
    constexpr int kStick = 16000;
    switch (way) {
    case PanelPlace::Up: return y < -kStick;
    case PanelPlace::Down: return y > kStick;
    case PanelPlace::Left: return x < -kStick;
    case PanelPlace::Right: return x > kStick;
    default: return false;
    }
}

inline void ButtonSetup::Draw(uint32_t *pixels, int width, int height, uint64_t ticks, bool crt, const MenuFont *font) const {
    using namespace menu_look;
    (void)ticks;
    const text::Canvas canvas{pixels, width, height};
    Look look = crt ? CrtLook(width, height) : WindowLook(width, height);
    if (font) {
        if (!crt) {
            look.dot = std::max(1.6f * look.u, 1.1f); // (a smooth font reads well smaller than the dots)
            look.small = std::max(1.35f * look.u, 1.1f);
        }
        font = font->Bold();
    }
    const Type type{canvas, font};
    const float u = look.u;
    const auto words = [capitals = crt && !font](std::string s) { return capitals ? Capitals(std::move(s)) : s; };
    const float dot = look.dot, small = look.small, big = crt ? 2 * u : std::max(2.0f, std::round(3 * u));
    const auto centred = [&](float x, float y, float d, text::Color c, const std::string &s) {
        type.Draw(std::round(x - type.Width(s, d) / 2), std::round(y), d, c, s);
    };
    const float line = text::kLineHeight;

    // The card, as the menu's: the window look's a rounded card over the darkened game, the CRT look's the screen, with
    // nothing at the edges (such a monitor hides them)
    float px, py, pw, ph;
    if (crt) {
        px = std::round(width * 0.03f);
        py = std::round(height * 0.035f);
        pw = width - 2 * px;
        ph = height - 2 * py;
    } else {
        pw = std::min(width - 32 * u, 900 * u);
        ph = std::min(height - 48 * u, 560 * u);
        px = std::round((width - pw) / 2);
        py = std::round((height - ph) / 2);
    }
    if (crt) {
        canvas.Fill(0, 0, static_cast<float>(width), static_cast<float>(height), look.panel);
    } else {
        canvas.Fill(0, 0, static_cast<float>(width), static_cast<float>(height), look.shade);
        FillRound(canvas, px, py, pw, ph, 14 * u, look.panel);
    }
    const float edge = crt ? 6 * u : 28 * u;
    const float ruleX = crt ? 0 : px + edge, ruleW = crt ? static_cast<float>(width) : pw - 2 * edge;

    // The heading row, as the menu's command row: Back at the left, what this is and whose in the middle, and, trying
    // them, Again and Keep at the right (Keep filled, as the menu's Resume)
    m_hits.clear();
    m_card[0] = crt ? 0 : px, m_card[1] = crt ? 0 : py, m_card[2] = crt ? static_cast<float>(width) : pw, m_card[3] = crt ? static_cast<float>(height) : ph;
    const float barH = look.barHeight;
    if (crt) {
        canvas.Fill(0, 0, static_cast<float>(width), py + barH, look.strip);
    }
    const float itemH = crt ? barH - 2 * u : 42 * u, itemPad = crt ? 3 * u : 14 * u, itemY = std::round(py + (barH - itemH) / 2);
    const float ring = std::max(1.0f, std::round(crt ? u : 2 * u)), corner = crt ? 0 : 8 * u;
    const auto hovered = [&](float x, float y, float w, float h) {
        return m_mouseX >= x && m_mouseY >= y && m_mouseX < x + w && m_mouseY < y + h;
    };
    const auto item = [&](float x, const std::string &label, bool filled, HitKind kind) {
        const float w = std::round(type.Width(label, dot) + 2 * itemPad);
        const bool over = hovered(x, itemY, w, itemH);
        text::Color fill = filled ? look.accent : text::Color{0, 0, 0, 0}, ink = filled ? look.onAccent : look.textColor;
        if (over && !filled) {
            fill = look.focusFill;
            ink = crt ? look.onAccent : look.textColor;
        }
        if (fill.a) {
            if (crt) {
                canvas.Fill(x, itemY, w, itemH, fill);
            } else {
                FillRound(canvas, x, itemY, w, itemH, corner, fill);
            }
        }
        if (over && !crt) {
            Ring(canvas, x, itemY, w, itemH, ring, filled ? text::Color{255, 255, 255, 255} : look.accent);
        }
        type.Draw(std::round(x + itemPad), std::round(itemY + (itemH - 7 * dot) / 2), dot, ink, label);
        m_hits.push_back({x, itemY, w, itemH, kind, -1});
        return w;
    };
    const float backW = item(px + (crt ? 2 * u : 10 * u), words("< " + std::string(i18n::Tr("Back"))), false, HitKind::Back);
    float rightEdge = px + pw - (crt ? 2 * u : 10 * u);
    if (m_stage == Stage::Test) {
        const std::string keep = words(i18n::Tr("Keep")), again = words(i18n::Tr("Again"));
        const float keepW = std::round(type.Width(keep, dot) + 2 * itemPad), againW = std::round(type.Width(again, dot) + 2 * itemPad);
        const float gapItems = crt ? 4 * u : 6 * u;
        item(rightEdge - keepW, keep, true, HitKind::Keep);
        item(rightEdge - keepW - gapItems - againW, again, false, HitKind::Again);
        rightEdge -= keepW + gapItems + againW;
    }
    const std::string who = m_stage == Stage::Pick ? words(i18n::Tr("Set up buttons"))
                                                   : words(i18n::TrFormat("Player {}: {}", {std::to_string(m_player + 1), i18n::Tr(m_gamepad ? "gamepad" : "keyboard")}));
    const float whoLeft = px + (crt ? 2 * u : 10 * u) + backW, whoRoom = rightEdge - whoLeft;
    const std::string whoShown = type.Fit(who, dot, std::max(0.0f, whoRoom - 2 * itemPad));
    centred(whoLeft + whoRoom / 2, std::round(py + (barH - 7 * dot) / 2), dot, m_stage == Stage::Pick ? look.textColor : look.dim, whoShown);
    canvas.Fill(ruleX, py + barH, ruleW, std::max(1.0f, std::round(u)), look.line);

    // What to press: the action asked for large, in the accent colour
    std::string lead, ask;
    switch (m_stage) {
    case Stage::Pick:
        ask = i18n::Tr("Press any button on the controller to set up");
        break;
    case Stage::Buttons:
        if (m_step >= 0 && m_step < static_cast<int>(m_steps.size())) {
            lead = i18n::Tr("Press the button for");
            ask = i18n::Tr(m_steps[static_cast<size_t>(m_step)].title);
        }
        break;
    case Stage::Test:
        ask = i18n::Tr("Try them: what you press lights up");
        break;
    }
    float y = py + barH + (crt ? 6 * u : 26 * u);
    if (!lead.empty()) {
        centred(px + pw / 2, y, small, look.dim, words(lead));
        y += line * small + (crt ? 2 * u : 6 * u);
    }
    const bool asking = m_stage == Stage::Buttons;
    const float askDot = type.Width(words(ask), big) <= pw - 2 * edge ? big : dot;
    centred(px + pw / 2, y, askDot, asking ? look.accent : look.textColor, words(ask));
    y += 7 * askDot + (crt ? 8 * u : 30 * u);

    // The panel: the four directions as a cross of arrow keys, the six buttons in two rows of three (punches over
    // kicks, as a stick's are), Coin and Start small under them. Each key lights in the accent colour while asked for
    // (and, trying them, while held); one set in this setup shows its letters in the accent colour; one still to come is
    // dim.
    const float key = crt ? 20 * u : 64 * u, gap = crt ? 3 * u : 10 * u, wide = crt ? 30 * u : 84 * u;
    const int cols = m_layout.columns, rows = m_layout.rows, slots = cols * rows;
    const float crossW = 3 * key + 2 * gap, buttonsW = 3 * wide + 2 * gap, between = crt ? 18 * u : 70 * u;
    const float groupW = crossW + between + buttonsW;
    const float gx = std::round(px + (pw - groupW) / 2), gy = std::round(y);
    const float bx0 = gx + crossW + between;
    const float rowsTop = gy + (crossW - (rows * key + (rows - 1) * gap)) / 2; // (the buttons' rows level with the cross's middle)
    const float slotW = cols == 3 ? wide : (buttonsW - (cols - 1) * gap) / cols; // (as wide together as three)
    bool large = true; // (the letters on the keys: large if all of them fit so)
    for (const ButtonStep &step : m_steps) {
        large &= step.place != PanelPlace::Button || type.Width(step.label, crt ? u : big) <= slotW - 4 * ring - (crt ? 0 : 14 * u);
    }
    const float pillH = crt ? 11 * u : 34 * u, pillW = crt ? 34 * u : 110 * u;
    const float pillY = gy + crossW + (crt ? 5 * u : 18 * u);

    struct Spot {
        float x, y, w, h;
    };
    const auto spotOf = [&](PanelPlace place, int slot, Spot &spot) {
        switch (place) {
        case PanelPlace::Up: spot = {gx + key + gap, gy, key, key}; return true;
        case PanelPlace::Down: spot = {gx + key + gap, gy + 2 * (key + gap), key, key}; return true;
        case PanelPlace::Left: spot = {gx, gy + key + gap, key, key}; return true;
        case PanelPlace::Right: spot = {gx + 2 * (key + gap), gy + key + gap, key, key}; return true;
        case PanelPlace::Button: spot = {bx0 + (slot % cols) * (slotW + gap), rowsTop + (slot / cols) * (key + gap), slotW, key}; return true;
        case PanelPlace::Coin: spot = {std::round(px + pw / 2 - gap / 2 - pillW), pillY, pillW, pillH}; return true;
        case PanelPlace::Start: spot = {std::round(px + pw / 2 + gap / 2), pillY, pillW, pillH}; return true;
        }
        return false;
    };
    enum class Lit { Plain, Waiting, Set, Asked, Held };
    const auto drawKey = [&](const Spot &k, Lit lit, PanelPlace place, const std::string &label, const std::string &under, int step) {
        text::Color fill = look.strip, edgeC = look.line, ink = look.textColor;
        if (step >= 0 && m_stage != Stage::Pick) {
            m_hits.push_back({k.x, k.y, k.w, k.h, HitKind::Key, step});
            if (hovered(k.x, k.y, k.w, k.h) && lit != Lit::Asked && lit != Lit::Held) {
                fill = look.focusFill;
                edgeC = look.accent;
                ink = crt ? look.onAccent : look.textColor;
                lit = Lit::Plain;
            }
        }
        switch (lit) {
        case Lit::Plain: break;
        case Lit::Waiting: ink = look.dim; break;
        case Lit::Set: ink = look.accent; edgeC = look.accent; break;
        case Lit::Asked:
        case Lit::Held: fill = look.accent; edgeC = look.accent; ink = look.onAccent; break;
        }
        if (crt) {
            canvas.Fill(k.x, k.y, k.w, k.h, fill);
            if (lit != Lit::Asked && lit != Lit::Held) {
                Ring(canvas, k.x, k.y, k.w, k.h, ring, edgeC);
            }
        } else {
            FillRound(canvas, k.x, k.y, k.w, k.h, corner, edgeC);
            FillRound(canvas, k.x + ring, k.y + ring, k.w - 2 * ring, k.h - 2 * ring, std::max(0.0f, corner - ring), fill);
        }
        const float cx = k.x + k.w / 2, cy = k.y + k.h / 2;
        if (place == PanelPlace::Up || place == PanelPlace::Down || place == PanelPlace::Left || place == PanelPlace::Right) {
            panel_draw::Arrow(canvas, cx, cy, k.h * 0.42f, place, ink);
        } else {
            const float d = place == PanelPlace::Button && under.empty() && large ? (crt ? u : big) : small;
            const float room = k.w - (crt ? 3 : 4) * ring;
            const std::string shown = type.Width(label, d) <= room ? label : type.Fit(label, small, room);
            const float dd = type.Width(label, d) <= room ? d : small;
            // (a keyboard's key under the letters, in the key: "LP" over "Z")
            const float space = crt ? u : 4 * u, tall = 7 * dd + (under.empty() ? 0 : space + 7 * small);
            centred(cx, std::round(cy - tall / 2), dd, ink, shown);
            if (!under.empty()) {
                centred(cx, std::round(cy - tall / 2 + 7 * dd + space), small, lit == Lit::Asked || lit == Lit::Held ? ink : look.dim,
                        type.Fit(under, small, room));
            }
        }
    };
    // (every place first, plain: a game with fewer buttons still shows the panel whole, the ones it lacks blank)
    bool shown[7][18] = {};
    for (size_t i = 0; i < m_steps.size(); i++) {
        const ButtonStep &step = m_steps[i];
        Spot k{};
        if (!spotOf(step.place, step.slot, k)) {
            continue;
        }
        shown[static_cast<int>(step.place)][step.place == PanelPlace::Button ? std::clamp(step.slot, 0, slots - 1) : 0] = true;
        const bool now = m_stage == Stage::Buttons && static_cast<int>(i) == m_step;
        const bool held = m_stage == Stage::Test && (Way(step.place) ? LeverHeld(step.place) : Held(i));
        const bool set = m_stage != Stage::Pick && i < m_taken.size() && m_taken[i];
        Lit lit = Lit::Plain;
        if (now) {
            lit = Lit::Asked;
        } else if (held) {
            lit = Lit::Held;
        } else if (set) {
            lit = Lit::Set;
        } else if (m_stage == Stage::Buttons && static_cast<int>(i) > m_step) {
            lit = Lit::Waiting;
        }
        std::string under;
        if (!m_gamepad && m_stage != Stage::Pick && i < m_now.size() && m_now[i].key != SDL_SCANCODE_UNKNOWN &&
            step.place == PanelPlace::Button) {
            const char *name = SDL_GetScancodeName(m_now[i].key);
            under = name ? words(name) : "";
        }
        drawKey(k, lit, step.place, step.place == PanelPlace::Start || step.place == PanelPlace::Coin ? words(i18n::Tr(step.title)) : step.label, under,
                static_cast<int>(i));
    }
    // (a game without a way among its steps: the arrow there all the same, lit while held when trying them)
    const PanelPlace ways[4] = {PanelPlace::Up, PanelPlace::Down, PanelPlace::Left, PanelPlace::Right};
    for (PanelPlace way : ways) {
        if (shown[static_cast<int>(way)][0]) {
            continue;
        }
        Spot k{};
        spotOf(way, 0, k);
        drawKey(k, m_stage == Stage::Test && LeverHeld(way) ? Lit::Held : Lit::Plain, way, "", "", -1);
    }
    for (int slot = 0; slot < slots; slot++) {
        if (!shown[static_cast<int>(PanelPlace::Button)][slot]) {
            Spot k{};
            spotOf(PanelPlace::Button, slot, k);
            if (crt) {
                Ring(canvas, k.x, k.y, k.w, k.h, ring, look.line);
            } else {
                FillRound(canvas, k.x, k.y, k.w, k.h, corner, look.line);
                FillRound(canvas, k.x + ring, k.y + ring, k.w - 2 * ring, k.h - 2 * ring, std::max(0.0f, corner - ring), look.panel);
            }
        }
    }

    // The foot: a note (what just happened), then what else can be pressed
    std::string help[3];
    switch (m_stage) {
    case Stage::Pick:
        help[0] = m_players > 2    ? i18n::TrFormat("Keyboard: 1 to {} for that player's keys", {std::to_string(m_players)})
                  : m_players == 2 ? i18n::Tr("Keyboard: 1 or 2 for that player's keys")
                                   : i18n::Tr("Keyboard: 1 for its keys");
        help[1] = i18n::Tr("Esc, Guide or Start+Select: leave");
        break;
    case Stage::Buttons:
        help[0] = i18n::Tr("A button already set skips this one");
        help[1] = i18n::Tr("Esc, Guide or Start+Select: leave, nothing changed");
        break;
    case Stage::Test:
        help[0] = i18n::Tr("Start: keep them   Coin: set them up again");
        help[2] = i18n::Tr("Click a key to set just that one");
        help[1] = i18n::Tr("Esc, Guide or Start+Select: leave, nothing changed");
        break;
    }
    const float footLines = 2 + (help[2].empty() ? 0 : 1) + (m_note.empty() ? 0 : 1);
    float fy = py + ph - (crt ? 4 * u : 22 * u) - footLines * line * small - (footLines - 1) * (crt ? u : 4 * u);
    canvas.Fill(ruleX, std::round(fy - (crt ? 4 * u : 14 * u)), ruleW, std::max(1.0f, std::round(u)), look.line);
    if (!m_note.empty()) {
        centred(px + pw / 2, fy, small, look.accent, type.Fit(words(m_note), small, pw - 2 * edge));
        fy += line * small + (crt ? u : 4 * u);
    }
    for (const std::string &h : help) {
        if (h.empty()) {
            continue;
        }
        centred(px + pw / 2, fy, small, look.dim, type.Fit(words(h), small, pw - 2 * edge));
        fy += line * small + (crt ? u : 4 * u);
    }
}

} // namespace recomp::sdl
