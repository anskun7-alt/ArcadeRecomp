/* CONTROLS pages (see controls_ui.h). */
#include "controls_ui.h"
#include "ag_program_buttons.h"
#include "arcade_look.h"

#include <SDL.h>

#include <cstring>
#include <memory>
#include <vector>

namespace controls {

using neoui::Row;

static const char *const INPUT_NAMES[NGI_COUNT] = { "UP", "DOWN", "LEFT", "RIGHT", "A", "B", "C", "D", "START", "SELECT",
                                                    "A+B", "C+D", "B+C", "A+B+C", "COIN", "A+B+C+D" };

struct Ctx {
    Set s;
    int cap_player = -1, cap_pad = 0, cap_input = -1;   /* the row waiting for input */
    int count() const { return (int)s.names.size(); }
    bool sticks(int i) const { return s.key_only && s.key_only(i); }
};

/* what a player has now: the controller, and whose keys (0 for one with a keyboard of their own) */
static SDL_GameController *pad_of(int player)
{
    SDL_GameController *all[NGI_PLAYERS] = {};
    ngl_devices_pads(NGI_PLAYERS, all);
    return all[player];
}
static int keys_of(int player)
{
    int layout = player;
    ngl_devices_keys(player, SDL_GetKeyboardState(nullptr), &layout);
    return layout;
}
static std::string pad_name(int player)
{
    SDL_GameController *c = pad_of(player);
    const char *name = c ? SDL_GameControllerName(c) : nullptr;
    return !c ? "" : name && *name ? name : "GAMEPAD";
}

/* A button of the Neo Geo's pages is SDL's number. The other machines' are places on the controller (ag_pads.h), the same on
   every make: SDL's A is the lowest of the four, but on Nintendo's the one at the right, where A is printed */
static const struct { int sdl; ag::pads::Button place, letters; } PLACES[] = {
    { SDL_CONTROLLER_BUTTON_A, ag::pads::SOUTH, ag::pads::EAST }, { SDL_CONTROLLER_BUTTON_B, ag::pads::EAST, ag::pads::SOUTH },
    { SDL_CONTROLLER_BUTTON_X, ag::pads::WEST, ag::pads::NORTH }, { SDL_CONTROLLER_BUTTON_Y, ag::pads::NORTH, ag::pads::WEST },
    { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, ag::pads::L1, ag::pads::L1 }, { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, ag::pads::R1, ag::pads::R1 },
    { NGI_PAD_LT, ag::pads::L2, ag::pads::L2 }, { NGI_PAD_RT, ag::pads::R2, ag::pads::R2 },
    { SDL_CONTROLLER_BUTTON_LEFTSTICK, ag::pads::L3, ag::pads::L3 }, { SDL_CONTROLLER_BUTTON_RIGHTSTICK, ag::pads::R3, ag::pads::R3 },
    { SDL_CONTROLLER_BUTTON_BACK, ag::pads::SELECT, ag::pads::SELECT }, { SDL_CONTROLLER_BUTTON_START, ag::pads::START, ag::pads::START },
    { SDL_CONTROLLER_BUTTON_GUIDE, ag::pads::GUIDE, ag::pads::GUIDE },
    { SDL_CONTROLLER_BUTTON_DPAD_UP, ag::pads::UP, ag::pads::UP }, { SDL_CONTROLLER_BUTTON_DPAD_DOWN, ag::pads::DOWN, ag::pads::DOWN },
    { SDL_CONTROLLER_BUTTON_DPAD_LEFT, ag::pads::LEFT, ag::pads::LEFT }, { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, ag::pads::RIGHT, ag::pads::RIGHT } };
static int sdl_button(int place, SDL_GameController *c)
{
    const bool letters = c && ngl_devices_letters(c);
    for (const auto &p : PLACES) if ((letters ? p.letters : p.place) == place) return p.sdl;
    return NGI_PAD_NONE;
}
static int place_of(int sdl, SDL_GameController *c)
{
    const bool letters = c && ngl_devices_letters(c);
    for (const auto &p : PLACES) if (p.sdl == sdl) return letters ? p.letters : p.place;
    return NGI_PAD_NONE;
}

std::string key_name(int sc)
{
    if (sc <= 0 || sc >= SDL_NUM_SCANCODES) return "-";
    const char *n = SDL_GetKeyName(SDL_GetKeyFromScancode((SDL_Scancode)sc));   /* as labelled in the current layout */
    if (!n || !*n) n = SDL_GetScancodeName((SDL_Scancode)sc);
    return n && *n ? neoui::upper(n) : "KEY " + std::to_string(sc);
}

bool is_playstation_pad(const std::string &name)
{
    std::string n = neoui::upper(name);
    for (const char *k : { "PS3", "PS4", "PS5", "DUALSENSE", "DUALSHOCK", "PLAYSTATION" })
        if (n.find(k) != std::string::npos) return true;
    return false;
}

/* what is printed on a controller: SDL knows most of them, any other says it with its name */
enum class Brand { XBOX, PS3, PS4, PS5, NINTENDO };
static Brand brand_of(SDL_GameController *c)
{
    switch (SDL_GameControllerGetType(c)) {
    case SDL_CONTROLLER_TYPE_PS3: return Brand::PS3;
    case SDL_CONTROLLER_TYPE_PS4: return Brand::PS4;
    case SDL_CONTROLLER_TYPE_PS5: return Brand::PS5;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return Brand::NINTENDO;
    default: break;
    }
    const char *text = SDL_GameControllerName(c);
    const std::string n = neoui::upper(text ? text : "");
    auto has = [&](const char *k) { return n.find(k) != std::string::npos; };
    if (is_playstation_pad(n)) return has("PS3") ? Brand::PS3 : has("PS4") || has("DUALSHOCK 4") ? Brand::PS4 : Brand::PS5;
    return has("NINTENDO") || has("SWITCH") ? Brand::NINTENDO : Brand::XBOX;
}
static std::string brand_button(int button, Brand brand)
{
    if (button == SDL_CONTROLLER_BUTTON_BACK && brand == Brand::PS4) return "SHARE";
    if (brand == Brand::PS3 && (button == SDL_CONTROLLER_BUTTON_BACK || button == SDL_CONTROLLER_BUTTON_START)) return button == SDL_CONTROLLER_BUTTON_BACK ? "SELECT" : "START";
    if (brand == Brand::NINTENDO)              /* (A, B, X and Y are where they are printed: SDL sees to it) */
        switch (button) {
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return "L";
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return "R";
        case NGI_PAD_LT: return "ZL";
        case NGI_PAD_RT: return "ZR";
        case SDL_CONTROLLER_BUTTON_START: return "+";
        case SDL_CONTROLLER_BUTTON_BACK: return "-";
        case SDL_CONTROLLER_BUTTON_GUIDE: return "HOME";
        default: break;
        }
    return pad_button_name(button, brand != Brand::XBOX && brand != Brand::NINTENDO);
}

std::string pad_key(const std::vector<SDL_GameController *> &pads, SDL_JoystickID used, int button)
{
    static Brand brand = Brand::XBOX;          /* (a game has the controllers now: as it was) */
    SDL_GameController *pad = nullptr;
    for (auto *c : pads) if (c && (!pad || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(c)) == used)) pad = c;
    if (pad) brand = brand_of(pad);
    arcade::plain_buttons = brand == Brand::NINTENDO;
    std::string k = brand_button(button, brand);
    if (k.size() > 2) for (size_t i = 1; i < k.size(); i++) k[i] = (char)tolower((unsigned char)k[i]);
    return k;
}

std::string pad_button_name(int b, bool ps)
{
    if (ps) {   /* SDL names buttons by position: A = bottom, B = right, X = left, Y = top */
        switch (b) {
        case NGI_PAD_LT: return "L2";
        case NGI_PAD_RT: return "R2";
        case SDL_CONTROLLER_BUTTON_A: return "CROSS";
        case SDL_CONTROLLER_BUTTON_B: return "CIRCLE";
        case SDL_CONTROLLER_BUTTON_X: return "SQUARE";
        case SDL_CONTROLLER_BUTTON_Y: return "TRIANGLE";
        case SDL_CONTROLLER_BUTTON_BACK: return "CREATE";
        case SDL_CONTROLLER_BUTTON_GUIDE: return "PS";
        case SDL_CONTROLLER_BUTTON_START: return "OPTIONS";
        case SDL_CONTROLLER_BUTTON_LEFTSTICK: return "L3";
        case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return "R3";
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return "L1";
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return "R1";
        case SDL_CONTROLLER_BUTTON_TOUCHPAD: return "TOUCHPAD";
        default: break;
        }
    }
    switch (b) {
    case NGI_PAD_NONE: return "-";
    case NGI_PAD_LT: return "LT";
    case NGI_PAD_RT: return "RT";
    case SDL_CONTROLLER_BUTTON_A: return "A";
    case SDL_CONTROLLER_BUTTON_B: return "B";
    case SDL_CONTROLLER_BUTTON_X: return "X";
    case SDL_CONTROLLER_BUTTON_Y: return "Y";
    case SDL_CONTROLLER_BUTTON_BACK: return "BACK";
    case SDL_CONTROLLER_BUTTON_GUIDE: return "GUIDE";
    case SDL_CONTROLLER_BUTTON_START: return "START";
    case SDL_CONTROLLER_BUTTON_LEFTSTICK: return "LEFT STICK";
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return "RIGHT STICK";
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return "LB";
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return "RB";
    case SDL_CONTROLLER_BUTTON_DPAD_UP: return "D-PAD UP";
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return "D-PAD DOWN";
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return "D-PAD LEFT";
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return "D-PAD RIGHT";
    default: {
        const char *n = SDL_GameControllerGetStringForButton((SDL_GameControllerButton)b);
        return n ? neoui::upper(n) : "BUTTON " + std::to_string(b);
    }
    }
}

/* ---- keys and buttons in a message ---- */
std::string key_cap(int sc)
{
    static const struct { int sc; const char *name; } caps[] = {
        { SDL_SCANCODE_RETURN, "Enter" }, { SDL_SCANCODE_ESCAPE, "Esc" }, { SDL_SCANCODE_LSHIFT, "Shift" }, { SDL_SCANCODE_RSHIFT, "Right Shift" }, { SDL_SCANCODE_LCTRL, "Ctrl" }, { SDL_SCANCODE_RCTRL, "Right Ctrl" },
        { SDL_SCANCODE_LALT, "Alt" }, { SDL_SCANCODE_RALT, "Right Alt" }, { SDL_SCANCODE_KP_ENTER, "Num Enter" }, { SDL_SCANCODE_BACKSPACE, "Backspace" } };
    for (const auto &c : caps) if (c.sc == sc) return std::string("{key:") + c.name + "}";
    std::string n = key_name(sc);
    if (!n.compare(0, 7, "KEYPAD ")) n = "NUM " + n.substr(7);
    for (size_t i = 1; i < n.size(); i++) if (n[i - 1] != ' ' && !(n[0] == 'F' && isdigit((unsigned char)n[1]))) n[i] = (char)tolower((unsigned char)n[i]);
    return "{key:" + n + "}";
}
CapSign cap_sign(const NglInputMap &map, const Used &used, int input)
{
    static const struct { const char *name; uint8_t colour; const char *sign; } pad[] = {
        { "Square", CAP_PINK, "[]" }, { "Cross", CAP_BLUE, "><" }, { "Triangle", CAP_GREEN, "/\\" }, { "Circle", CAP_RED, "()" } }, xbox[] = {
        { "X", CAP_BLUE, "X" }, { "Y", CAP_YELLOW, "Y" }, { "A", CAP_GREEN, "A" }, { "B", CAP_RED, "B" } };
    static const struct { const char *name, *sign; } keys[] = {
        { "SPACE", "SPC" }, { "ENTER", "ENT" }, { "RETURN", "ENT" }, { "BACKSPACE", "BSP" }, { "SHIFT", "SHF" }, { "RIGHT SHIFT", "SHF" }, { "CTRL", "CTL" }, { "RIGHT CTRL", "CTL" }, { "RIGHT ALT", "ALT" },
        { "DELETE", "DEL" }, { "INSERT", "INS" }, { "HOME", "HOM" }, { "PAGE UP", "PGU" }, { "PAGE DOWN", "PGD" }, { "CAPS LOCK", "CAP" }, { "NUM ENTER", "ENT" }, { "UP", "^" }, { "DOWN", "v" }, { "LEFT", "<-" }, { "RIGHT", "->" } };
    CapSign s = { CAP_OWN, "" };
    std::string n;
    if (used.pad) {
        if (map.pad[0][input] == NGI_PAD_NONE) return s;
        n = pad_key(used.pads, used.id, map.pad[0][input]);
        for (const auto &p : pad) if (n == p.name) { s.colour = p.colour; n = p.sign; }
        if (!arcade::plain_buttons) for (const auto &p : xbox) if (n == p.name) s.colour = p.colour;
    } else {
        if (!map.key[0][input]) return s;
        n = neoui::upper(key_cap(map.key[0][input]).substr(5));
        n.pop_back();
        for (const auto &k : keys) if (n == k.name) n = k.sign;
        if (!n.compare(0, 4, "NUM ")) n = "N" + n.substr(4);
    }
    if (n.size() < sizeof s.sign) memcpy(s.sign, n.c_str(), n.size() + 1);
    return s;
}
std::string menu_keys(const Used &used, int key)
{
    return used.pad ? "{" + pad_key(used.pads, used.id, SDL_CONTROLLER_BUTTON_BACK) + "} + {" + pad_key(used.pads, used.id, SDL_CONTROLLER_BUTTON_START) + "}" : key_cap(key);
}

/* keys the launcher itself uses while a game runs */
static bool reserved_key(int sc)
{
    switch (sc) {
    case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_F1: case SDL_SCANCODE_F5: case SDL_SCANCODE_F6: case SDL_SCANCODE_F7:
    case SDL_SCANCODE_F8: case SDL_SCANCODE_F9: case SDL_SCANCODE_F11: case SDL_SCANCODE_F12: case SDL_SCANCODE_TAB:
        return true;
    default:
        return false;
    }
}

static std::string who(const Ctx &c, int player, int input)
{
    return (c.s.players > 1 ? "P" + std::to_string(player + 1) + " " : "") + c.s.names[(size_t)input];
}
/* a button as it is printed on this player's controller */
static std::string button_name(const Ctx &c, int player, int button)
{
    SDL_GameController *pad = pad_of(player);
    if (c.s.places) button = sdl_button(button, pad);
    return pad ? brand_button(button, brand_of(pad)) : pad_button_name(button);
}

static void set_key(neoui::Menu &menu, Ctx &c, int p, int i, int sc)
{
    std::string moved;
    if (sc)
        for (int q = 0; q < c.s.players; q++)
            for (int j = 0; j < c.count(); j++)
                if ((q != p || j != i) && c.s.key(q, j) == sc) { c.s.key(q, j) = 0; moved = who(c, q, j); }
    c.s.key(p, i) = sc;
    c.s.changed();
    if (!moved.empty()) menu.say(key_name(sc) + " TAKEN FROM " + moved);
}

static void set_pad(neoui::Menu &menu, Ctx &c, int p, int i, int b)
{
    std::string moved;
    if (b != NGI_PAD_NONE)
        for (int j = 0; j < c.count(); j++)
            if (j != i && !c.sticks(j) && c.s.pad(p, j) == b) { c.s.pad(p, j) = NGI_PAD_NONE; moved = who(c, p, j); }
    c.s.pad(p, i) = b;
    c.s.changed();
    if (!moved.empty()) menu.say(button_name(c, p, b) + " TAKEN FROM " + moved);
}

/* the usual ones again. Another player's keys that are this one's now go, but not one that both have by the usual layout */
static void set_usual(Ctx &c, int p)
{
    for (int i = 0; i < c.count(); i++) {
        const auto u = c.s.usual(p, i);
        c.s.key(p, i) = u.first;
        if (!c.sticks(i)) c.s.pad(p, i) = u.second;
    }
    for (int q = 0; q < c.s.players; q++)
        for (int j = 0; q != p && j < c.count(); j++)
            for (int i = 0; i < c.count(); i++)
                if (c.s.key(q, j) == c.s.key(p, i) && c.s.key(q, j) != c.s.usual(q, j).first) c.s.key(q, j) = 0;
}

static void start_capture(neoui::Menu &menu, std::shared_ptr<Ctx> c, int p, bool pad, int i)
{
    c->cap_player = p; c->cap_pad = pad; c->cap_input = i;
    neoui::Menu *m = &menu;
    menu.capture([m, c, p, pad, i](const SDL_Event *e) {
        auto take = [&](int button, SDL_JoystickID from) {
            const int b = c->s.places ? place_of(button, SDL_GameControllerFromInstanceID(from)) : button;
            if (b == NGI_PAD_NONE) { m->say("THIS BUTTON CANNOT BE USED"); return false; }
            set_pad(*m, *c, p, i, b);
            return true;
        };
        bool done = false;
        if (e->type == SDL_KEYDOWN) {
            int sc = e->key.keysym.scancode;
            if (sc == SDL_SCANCODE_ESCAPE) done = true;
            else if (sc == SDL_SCANCODE_DELETE) {
                if (pad) set_pad(*m, *c, p, i, NGI_PAD_NONE); else set_key(*m, *c, p, i, 0);
                done = true;
            } else if (!pad) {
                const int as = c->s.key_in ? c->s.key_in(sc) : sc;
                if (reserved_key(sc)) m->say(key_name(sc) + " IS USED BY THE LAUNCHER");
                else if (!as) m->say(key_name(sc) + " CANNOT BE USED IN THESE GAMES");
                else { set_key(*m, *c, p, i, as); done = true; }
            }
        } else if (e->type == SDL_CONTROLLERBUTTONDOWN) {
            if (pad) done = take(e->cbutton.button, e->cbutton.which);
            else if (e->cbutton.button == SDL_CONTROLLER_BUTTON_B) done = true;   /* gamepad B cancels a key */
        } else if (e->type == SDL_CONTROLLERAXISMOTION && pad && e->caxis.value > 16000) {
            if (e->caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) done = take(NGI_PAD_LT, e->caxis.which);
            if (e->caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) done = take(NGI_PAD_RT, e->caxis.which);
        }
        return done;
    });
}

/* what to press, as it is called on what is used */
struct Words { bool by_pad; std::string set, none, back; };
static Words words(const neoui::Menu &m)
{
    const auto &pads = ngl::open_pads();
    if (!m.pad_used || pads.empty()) return { false, "Enter", "Del", "Esc" };
    return { true, pad_key(pads, m.used_pad, SDL_CONTROLLER_BUTTON_A), pad_key(pads, m.used_pad, SDL_CONTROLLER_BUTTON_Y), pad_key(pads, m.used_pad, SDL_CONTROLLER_BUTTON_B) };
}

/* what is before and after the players on one page of their own: whose layout it is, and back to that of all games */
static void layout_row(std::vector<Row> &rows, const Set &s)
{
    if (s.own) rows.push_back(neoui::info("LAYOUT", s.own() ? "THIS GAME'S OWN" : "THE SAME AS ALL GAMES"));
}
static void share_row(std::vector<Row> &rows, const Set &s)
{
    if (s.share) rows.push_back(neoui::action("USE THOSE OF ALL GAMES", s.share, "Forgets the ones that are only for this game.", !s.own || s.own()));
}

static void player_page(neoui::Menu &menu, std::shared_ptr<Ctx> c, int p)
{
    neoui::Menu *m = &menu;
    /* which input a row of this page is, and whether it is the controller's: filled with the page */
    auto where = std::make_shared<std::vector<std::pair<int, bool>>>();
    const bool alone = c->s.players == 1;
    menu.push(alone ? c->s.title : "PLAYER " + std::to_string(p + 1), [m, c, p, where, alone]() {
        std::vector<Row> rows;
        where->clear();
        auto add = [&](Row r, int input = -1, bool pad = false) { rows.push_back(std::move(r)); where->resize(rows.size(), { -1, false }); where->back() = { input, pad }; };
        auto waiting = [m, c, p](bool pad, int i) {
            return m->capturing() && c->cap_player == p && c->cap_pad == pad && c->cap_input == i;
        };
        const Words w = words(*m);
        if (alone) layout_row(rows, c->s);
        const int kp = c->s.program.empty() ? keys_of(p) : p;   /* on a keyboard of one's own: player 1's keys */
        bool enter = c->s.enter >= 0 && !p;
        for (int q = 0; q < c->s.players; q++) for (int i = 0; i < c->count(); i++) enter &= c->s.key(q, i) != SDL_SCANCODE_RETURN;
        add(neoui::header("KEYBOARD"));
        if (kp != p) add(neoui::info("KEYS", "PLAYER 1'S: THIS PLAYER HAS A KEYBOARD OF THEIR OWN"));
        for (int i = 0; i < c->count(); i++) {
            const bool too = enter && i == c->s.enter;
            Row r = neoui::action(c->s.names[(size_t)i], [m, c, p, i]() { start_capture(*m, c, p, false, i); },
                                  w.set + ", then the new key. " + w.back + " cancels. " + w.none + ": no key." + (too ? " Enter does the same until it is given something else to do." : ""), kp == p);
            r.value = [m, c, kp, i, waiting, too]() {
                return waiting(false, i) ? "PRESS A KEY " + std::to_string(m->capture_seconds_left()) : key_name(c->s.key(kp, i)) + (too ? " OR ENTER" : "");
            };
            if (!c->s.key(kp, i)) r.value_col = neoui::COL_GREY;
            if (waiting(false, i)) r.value_col = neoui::COL_YELLOW;
            add(r, i, false);
        }
        add(neoui::header("GAMEPAD"));
        const std::string name = pad_name(p);
        add(neoui::info("CONTROLLER", name.empty() ? "NONE CONNECTED" : neoui::upper(name)));
        bool any = false;
        for (int i = 0; i < c->count(); i++) any |= !c->sticks(i);
        if (!any) add(neoui::info("BUTTONS", "IN " + neoui::upper(c->s.program) + "'S OWN MENU, WHILE A GAME RUNS: TAB"));
        for (int i = 0; i < c->count(); i++) {
            if (c->sticks(i)) continue;
            const std::string stick = c->s.stick ? c->s.stick(i) : "";
            Row r = neoui::action(c->s.names[(size_t)i], [m, c, p, i]() { start_capture(*m, c, p, true, i); },
                                  w.set + ", then the new button or trigger. " + (w.by_pad ? "Press nothing for 5 seconds: it stays as it was. " : "Esc cancels. ") + w.none + ": no button.");
            r.value = [m, c, p, i, waiting, stick]() {
                if (waiting(true, i)) return "PRESS A BUTTON " + std::to_string(m->capture_seconds_left());
                return c->s.pad(p, i) == NGI_PAD_NONE && !stick.empty() ? stick : button_name(*c, p, c->s.pad(p, i)) + (stick.empty() ? "" : " OR " + stick);
            };
            if (c->s.pad(p, i) == NGI_PAD_NONE && stick.empty()) r.value_col = neoui::COL_GREY;
            if (waiting(true, i)) r.value_col = neoui::COL_YELLOW;
            add(r, i, true);
        }
        add(neoui::action(alone ? "RESET TO DEFAULTS" : "RESET PLAYER " + std::to_string(p + 1), [c, p]() { set_usual(*c, p); c->s.changed(); },
                          "the default keys and buttons" + std::string(alone ? "" : " of this player")));
        if (alone) share_row(rows, c->s);
        return rows;
    }, [m, c, p, where](int key, int sel) {
        if (key != neoui::K_Y) return false;
        if (sel < 0 || sel >= (int)where->size() || (*where)[(size_t)sel].first < 0) return true;
        const auto [input, pad] = (*where)[(size_t)sel];
        if (pad) set_pad(*m, *c, p, input, NGI_PAD_NONE);
        else if (!c->s.program.empty() || keys_of(p) == p) set_key(*m, *c, p, input, 0);
        return true;
    }, "A:SET  Y:CLEAR  B:BACK");
}

void open(neoui::Menu &menu, Set set)
{
    auto c = std::make_shared<Ctx>();
    c->s = std::move(set);
    if (c->s.players == 1) { player_page(menu, c, 0); return; }
    neoui::Menu *m = &menu;
    menu.push(c->s.title, [m, c]() {
        std::vector<Row> rows;
        layout_row(rows, c->s);
        for (int p = 0; p < c->s.players; p++) {
            rows.push_back(neoui::page_row("PLAYER " + std::to_string(p + 1), [m, c, p]() { player_page(*m, c, p); }, "Keyboard and gamepad", true, [c, p]() {
                const std::string n = pad_name(p);
                const bool own = p && c->s.program.empty() && !keys_of(p);
                bool keys = false;
                for (int i = 0; i < c->count(); i++) keys |= c->s.key(p, i) > 0;
                return (n.empty() ? std::string() : neoui::upper(n) + (own ? " + " : "")) + (own ? "OWN KEYBOARD" : !n.empty() ? "" : keys ? "KEYBOARD" : "NO CONTROLLER");
            }));
        }
        rows.push_back(neoui::action("RESET ALL TO DEFAULTS", [c]() { for (int p = 0; p < c->s.players; p++) set_usual(*c, p); c->s.changed(); }, "the default keys and buttons of all players"));
        share_row(rows, c->s);
        return rows;
    });
}

static std::pair<int, int> neo_geo_usual(int p, int i)
{
    static const NglInputMap d = [] { NglInputMap m; ngl_input_defaults(&m); return m; }();
    return { d.key[p][i], d.pad[p][i] };
}
Set neo_geo(NglInputMap &map, std::function<void()> changed)
{
    Set s;
    s.title = "NEO GEO CONTROLS";
    s.names.assign(INPUT_NAMES, INPUT_NAMES + NGI_COUNT);
    s.key = [&map](int p, int i) -> int & { return map.key[p][i]; };
    s.pad = [&map](int p, int i) -> int & { return map.pad[p][i]; };
    s.usual = neo_geo_usual;
    s.changed = std::move(changed);
    return s;
}
Set neo_geo(const NglInputMap &global, std::optional<NglInputMap> &game, std::function<void()> changed)
{
    /* Opening the editor alone does not turn the inherited layout into a game override. */
    auto draft = std::make_shared<NglInputMap>(game.value_or(global));
    Set s = neo_geo(*draft, [draft, &game, changed]() { game = *draft; changed(); });
    s.title = "GAME CONTROLS";
    s.key = [draft](int p, int i) -> int & { return draft->key[p][i]; };
    s.pad = [draft](int p, int i) -> int & { return draft->pad[p][i]; };
    s.own = [&game]() { return game.has_value(); };
    s.share = [draft, &global, &game, changed]() { *draft = global; game.reset(); changed(); };
    return s;
}
Set machine(const ag::buttons::Kind &kind, const std::string &game, std::function<void()> changed)
{
    using namespace ag::buttons;
    struct Held { Kind kind; std::string game; Map map, usual; bool own; };
    auto h = std::make_shared<Held>(Held{ kind, game, load(kind, game), usual(kind, game), own(kind, game) });
    Set s;
    s.title = game.empty() ? kind.name : "GAME CONTROLS";
    for (size_t i = 0; i < kind.inputs.size() && i < kMost; i++) {
        s.names.push_back(kind.inputs[i].name);
        if (kind.inputs[i].id == "start") s.enter = kind.enter ? (int)i : -1;
    }
    s.players = kind.players;
    s.places = true;
    if (kind.program) { s.program = kind.program; s.key_in = [h](int key) { return ag::program_buttons::key_in(h->kind.id, key); }; }
    s.stick = [h](int i) { const char *t = h->kind.inputs[(size_t)i].stick; return std::string(t ? t : ""); };
    s.key = [h](int p, int i) -> int & { return h->map.key[p][i]; };
    s.pad = [h](int p, int i) -> int & { return h->map.pad[p][i]; };
    s.key_only = [h](int i) { return h->kind.inputs[(size_t)i].pad == KEY_ONLY; };
    s.usual = [h](int p, int i) { return std::make_pair(h->usual.key[p][i], h->usual.pad[p][i]); };
    s.changed = [h, changed]() { save(h->kind, h->game, h->map); h->own = !h->game.empty(); if (changed) changed(); };
    if (game.empty()) return s;
    s.own = [h]() { return h->own; };
    s.share = [h, changed]() { share(h->kind, h->game); h->map = load(h->kind, h->game); h->own = false; if (changed) changed(); };
    return s;
}

/* ---- whose is which ---- */
/* A keyboard of this player's own: the next key says which one it is */
static void set_keyboard(neoui::Menu &menu, ngl::PlayerDevices &d, const std::function<void()> &changed, int p, const std::string &id)
{
    if (!id.empty())
        for (int q = 0; q < NGI_PLAYERS; q++)
            if (q != p && d.keyboard[q] == id) {
                d.keyboard[q].clear();
                menu.say("THIS KEYBOARD WAS PLAYER " + std::to_string(q + 1) + "'S");
            }
    d.keyboard[p] = id;
    changed();
}

static void choose_keyboard(neoui::Menu &menu, ngl::PlayerDevices &d, std::function<void()> changed, std::shared_ptr<int> wanted, int p)
{
    if (!ngl::keyboards_told_apart()) { menu.say("KEYBOARDS CANNOT BE TOLD APART ON THIS PC"); return; }
    *wanted = p;
    neoui::Menu *m = &menu;
    menu.capture([m, &d, changed, p](const SDL_Event *e) {
        if (e->type == SDL_CONTROLLERBUTTONDOWN) return e->cbutton.button == SDL_CONTROLLER_BUTTON_B;
        if (e->type != SDL_KEYDOWN) return false;
        const int sc = e->key.keysym.scancode;
        if (sc == SDL_SCANCODE_ESCAPE) return true;
        if (sc == SDL_SCANCODE_DELETE) { set_keyboard(*m, d, changed, p, ""); return true; }
        const std::string id = ngl::last_keyboard();
        if (id.empty()) { m->say("THIS KEY CAME FROM NO KEYBOARD WINDOWS KNOWS"); return false; }
        set_keyboard(*m, d, changed, p, id);
        return true;
    }, 10000);
}

/* Left and Right on the controller row: automatic, then each one that is connected */
static void step_pad(ngl::PlayerDevices &devices, int p, int d)
{
    std::vector<std::string> ids = { "" };
    for (auto *pad : ngl::open_pads()) ids.push_back(ngl::pad_id(pad));
    std::string &mine = devices.pad[p];
    int at = 0;
    for (size_t i = 0; i < ids.size(); i++) if (ids[i] == mine) at = (int)i;
    const int n = (int)ids.size();
    mine = ids[(size_t)((at + d + n) % n)];
    if (!mine.empty()) for (int q = 0; q < NGI_PLAYERS; q++) if (q != p && devices.pad[q] == mine) devices.pad[q].clear();
}

void open_players(neoui::Menu &menu, ngl::PlayerDevices &devices, std::function<void()> changed)
{
    neoui::Menu *m = &menu;
    ngl::PlayerDevices *d = &devices;
    auto wanted = std::make_shared<int>(-1);
    enum { EACH = 3, KEYBOARD = 2 };               /* rows of a player: the heading, the controller, the keyboard */
    menu.push("CONTROLLERS AND KEYBOARDS", [m, d, changed, wanted]() {
        std::vector<Row> rows;
        const Words w = words(*m);
        for (int p = 0; p < NGI_PLAYERS; p++) {
            rows.push_back(neoui::header("PLAYER " + std::to_string(p + 1)));
            const std::string name = pad_name(p);
            Row ctl = neoui::number("CONTROLLER", [d, p, name]() {
                return (d->pad[p].empty() ? std::string("AUTOMATIC: ") : std::string("CHOSEN: ")) + (name.empty() ? "NONE" : neoui::upper(name));
            }, [d, changed, p](int by) { step_pad(*d, p, by); changed(); }, "Left and Right: which controller this player has. Automatic: in the order they were connected.");
            if (name.empty()) ctl.value_col = neoui::COL_GREY;
            rows.push_back(ctl);
            const bool now = m->capturing() && *wanted == p;
            Row r = neoui::action("KEYBOARD", [m, d, changed, wanted, p]() { choose_keyboard(*m, *d, changed, wanted, p); },
                                  "For two keyboards: " + w.set + ", then press a key on this player's keyboard. It plays with player 1's keys. " + w.none + ": shared again.");
            r.value = [m, d, p, now]() {
                if (now) return "PRESS A KEY ON IT " + std::to_string(m->capture_seconds_left());
                const std::string &id = d->keyboard[p];
                if (id.empty()) return std::string("SHARED");
                const std::string n = ngl::keyboard_name(id);
                return n.empty() ? std::string("OWN, NOT CONNECTED") : "OWN: " + neoui::upper(n);
            };
            if (now) r.value_col = neoui::COL_YELLOW;
            rows.push_back(r);
        }
        return rows;
    }, [m, d, changed](int key, int sel) {
        if (key != neoui::K_Y) return false;
        if (sel >= 0 && sel % EACH == KEYBOARD) set_keyboard(*m, *d, changed, sel / EACH, "");
        return true;
    }, "A:SET  Y:CLEAR  B:BACK");
}

} // namespace controls
