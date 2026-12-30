// SPDX-License-Identifier: GPL-3.0-only
#include "ag_buttons.h"
#include "ag_engines.h"
#include "ag_machines.h"
#include "ag_paths.h"
#include "platform.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace ag::buttons {
namespace fs = std::filesystem;
using namespace pads;

/* ---- the kinds ---- */
static const SDL_Scancode no = SDL_SCANCODE_UNKNOWN;
/* the keys of this launcher: arrows for player 1, I J K L for player 2 at the same keyboard; start 1 2 3 4, coin or select 5 6 7 8.
   A machine with six buttons in two rows has them as they lie: A S D over Z X C, and Q W; the second player F G H over V B N, and R T */
static const SDL_Scancode kWays[2][4] = { { SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT }, { SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L } };
static const SDL_Scancode kRows[2][8] = { { SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_C, SDL_SCANCODE_Q, SDL_SCANCODE_W },
                                          { SDL_SCANCODE_F, SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_V, SDL_SCANCODE_B, SDL_SCANCODE_N, SDL_SCANCODE_R, SDL_SCANCODE_T } };
/* a machine with up to four buttons and shoulders: A S D F, and over them Q W E R; the second player at the same keyboard has G H B N and T Y V M */
static const SDL_Scancode kFours[2][8] = { { SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F, SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_E, SDL_SCANCODE_R },
                                           { SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_B, SDL_SCANCODE_N, SDL_SCANCODE_T, SDL_SCANCODE_Y, SDL_SCANCODE_V, SDL_SCANCODE_M } };
/* a cross or a second stick beside them, which few games need: T over G, and V B */
static const SDL_Scancode kBeside[4] = { SDL_SCANCODE_T, SDL_SCANCODE_G, SDL_SCANCODE_V, SDL_SCANCODE_B };
static const char *const kWay[4] = { "UP", "DOWN", "LEFT", "RIGHT" };
static const char *const kPlace[kButtons] = { "south", "west", "select", "start", "up", "down", "left", "right", "east", "north", "l1", "r1", "l2", "r2", "l3", "r3", "guide" };

static Input ways(int i, const char *before = "") { return { kPlace[UP + i], std::string(before) + kWay[i], UP + i, { kWays[0][i], kWays[1][i], no, no }, UP + i }; }
static Input button(const std::string &name, int id, SDL_Scancode one = no, SDL_Scancode two = no) { return { kPlace[id], name, id, { one, two, no, no }, id }; }
static Input start(const char *name) { return button(name, START, SDL_SCANCODE_1, SDL_SCANCODE_2); }
static Input select(const char *name) { return button(name, SELECT, SDL_SCANCODE_5, SDL_SCANCODE_6); }
/* a stick's four ways on the keyboard: a controller has the stick itself. name: "STICK" (its ways are UP and so on), or the four of them */
static void stick(std::vector<Input> &to, int which, const std::string &name, const SDL_Scancode (&one)[4], const SDL_Scancode (&two)[4])
{
    std::vector<std::string> is;
    std::stringstream s(name);
    for (std::string n; std::getline(s, n, '|');) is.push_back(n);
    for (int i = 0; i < 4; i++) to.push_back({ std::string(which ? "right_" : "left_") + kPlace[UP + i], is.size() == 4 ? is[(size_t)i] : name + " " + kWay[i], STICK + 4 * which + i, { one[i], two[i], no, no }, KEY_ONLY });
}
static Kind console(const machines::Machine &m)
{
    Kind k{ m.id, m.name, {}, !strcmp(m.id, "ps1") ? 4 : m.players };   /* (a PlayStation has an adapter for four) */
    k.enter = true;
    for (int i = 0; i < 4; i++) k.inputs.push_back(ways(i));
    const bool four = strstr(" ps1 nes snes gb gbc gba vectrex ", (" " + k.id + " ").c_str()) != nullptr;
    size_t main = 0;
    for (size_t i = 0; i < m.buttons.size() && i < 8; i++) if (*m.buttons[i].name) {
        const int id = m.buttons[i].id;
        const size_t at = !four ? i : id == L1 ? 4 : id == R1 ? 5 : id == L2 ? 6 : id == R2 ? 7 : main++;
        const auto &keys = four ? kFours : kRows;
        k.inputs.push_back(button(m.buttons[i].name, id, keys[0][at], keys[1][at]));
    }
    if (k.id == "ps1") { k.inputs.push_back(button("L3", L3)); k.inputs.push_back(button("R3", R3)); }
    if (*m.start) k.inputs.push_back(start(m.start));
    if (*m.select) k.inputs.push_back(select(m.select));
    return k;
}
/* An arcade game's, by what it has. A fighting game has its punches above its kicks, on a controller as well. In a game with a
   second stick both thumbs are on the sticks, so its buttons are the ones at the front */
const char *arcade_kind(int has) { return has & TWO_STICKS ? "mame2" : has & SIX_BUTTONS ? "mame6" : "mame"; }
static Kind cabinet(int has, const char *name)
{
    static const int four[8] = { SOUTH, EAST, WEST, NORTH, L1, R1, L2, R2 }, six[8] = { WEST, NORTH, R1, SOUTH, EAST, R2, L1, L2 }, front[4] = { L1, R1, L2, R2 };
    static const SDL_Scancode second[2][4] = { { SDL_SCANCODE_W, SDL_SCANCODE_S, SDL_SCANCODE_A, SDL_SCANCODE_D }, { SDL_SCANCODE_T, SDL_SCANCODE_G, SDL_SCANCODE_F, SDL_SCANCODE_H } };
    const bool two = has & TWO_STICKS;
    const auto &keys = two || has & SIX_BUTTONS ? kRows : kFours;
    Kind k{ arcade_kind(has), name, {}, 4 };
    for (int i = 0; i < 4; i++) { auto w = ways(i); w.to = CUP + i; k.inputs.push_back(w); }
    for (int i = 0; i < (two ? 4 : 8); i++) {
        const int key = two ? 3 + i : i;         /* (the upper row is the second stick then) */
        const bool has_key = !two || i < 3;
        k.inputs.push_back({ "button" + std::to_string(i + 1), "BUTTON " + std::to_string(i + 1), CB1 + i, { has_key ? keys[0][key] : no, has_key ? keys[1][key] : no, no, no }, two ? front[i] : has & SIX_BUTTONS ? six[i] : four[i] });
    }
    if (two) for (int i = 0; i < 4; i++) k.inputs.push_back({ std::string("right_") + kPlace[UP + i], std::string("SECOND STICK ") + kWay[i], CB1 + 4 + i, { second[0][i], second[1][i], no, no }, KEY_ONLY });
    k.inputs.push_back({ "start", "START", CSTART, { SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4 }, START });
    k.inputs.push_back({ "coin", "COIN", CCOIN, { SDL_SCANCODE_5, SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8 }, SELECT });
    return k;
}
/* cps2recomp's own names and usual layout (cps2recomp/port/bindings.h: the two must agree) */
Kind capcom(const std::string &names, int players)
{
    static const struct { const char *id, *name; int six, few; } b[6] = {
        { "lp", "LIGHT PUNCH", WEST, WEST }, { "mp", "MEDIUM PUNCH", NORTH, SOUTH }, { "hp", "HARD PUNCH", R1, EAST },
        { "lk", "LIGHT KICK", SOUTH, NORTH }, { "mk", "MEDIUM KICK", EAST, R1 }, { "hk", "HARD KICK", R2, R2 } };
    std::vector<std::string> own;
    std::stringstream s(names);
    for (std::string one; std::getline(s, one, '|');) {
        one.erase(0, one.find_first_not_of(' '));
        one.erase(one.find_last_not_of(' ') + 1);
        for (auto &c : one) c = (char)toupper((unsigned char)c);
        own.push_back(one);
    }
    const bool few = !own.empty();
    Kind k{ few ? "cpsfew" : "cps", few ? "Other Capcom games" : "Capcom fighters", {}, std::clamp(players, 1, kPlayers), true };
    for (int i = 0; i < 4; i++) k.inputs.push_back(ways(i));
    for (size_t i = 0; i < (few ? std::min<size_t>(own.size(), 6) : 6); i++)
        k.inputs.push_back({ b[i].id, few ? own[i] : b[i].name, 0, { kRows[0][i], kRows[1][i], no, no }, few ? b[i].few : b[i].six });
    k.inputs.push_back({ "start", "START", 0, { SDL_SCANCODE_1, SDL_SCANCODE_2, no, no }, START });
    k.inputs.push_back({ "coin", "COIN", 0, { SDL_SCANCODE_5, SDL_SCANCODE_6, no, no }, SELECT });
    if (!few) for (int i = 0; i < 2; i++) k.inputs.push_back({ i ? "kkk" : "ppp", i ? "ALL THREE KICKS" : "ALL THREE PUNCHES", 0, { no, no, no, no }, -1 });
    return k;
}
/* what a GameCube or Wii controller has, by where Dolphin was told it is (ag_engines.cpp, dolphin_pads) */
static Kind nintendo(const char *id, const char *name, const std::vector<std::pair<const char *, int>> &is, const char *stick1, const char *stick2, bool cross)
{
    static const SDL_Scancode none4[4] = { no, no, no, no };
    Kind k{ id, name, {}, 4 };
    k.enter = true;
    if (stick1) stick(k.inputs, 0, stick1, kWays[0], kWays[1]);
    for (const auto &b : is) {
        /* the keys for the places as they lie on a controller */
        static const int order[8] = { SOUTH, WEST, EAST, NORTH, L1, R1, L2, R2 };
        const int at = (int)(std::find(order, order + 8, b.second) - order);
        k.inputs.push_back(b.second == START ? start(b.first) : b.second == SELECT ? select(b.first) : at < 8 ? button(b.first, b.second, kFours[0][at], kFours[1][at]) : button(b.first, b.second));
    }
    if (cross) for (int i = 0; i < 4; i++) { auto w = ways(i, "CROSS "); w.key[0] = stick1 ? kBeside[i] : kWays[0][i]; w.key[1] = stick1 ? no : kWays[1][i]; k.inputs.push_back(w); }
    if (stick2) stick(k.inputs, 1, stick2, kWays[1], none4);
    return k;
}
static Kind psp()
{
    Kind k{ "psp", "PSP", {}, 4 };
    k.enter = true;
    for (int i = 0; i < 4; i++) k.inputs.push_back(ways(i));
    static const struct { const char *name; int id, key; } b[] = { { "CROSS", SOUTH, 0 }, { "CIRCLE", EAST, 1 }, { "SQUARE", WEST, 2 }, { "TRIANGLE", NORTH, 3 }, { "L", L1, 4 }, { "R", R1, 5 } };
    for (const auto &i : b) k.inputs.push_back(button(i.name, i.id, kFours[0][i.key], kFours[1][i.key]));
    k.inputs.push_back(start("START"));
    k.inputs.push_back(select("SELECT"));
    stick(k.inputs, 0, "STICK", kWays[1], kWays[1]);
    return k;
}
/* The machines whose program reads the keys and the controllers itself. Only player 1 has usual keys there */
static Kind other(const char *id, const char *name, const char *program, int players, std::initializer_list<Input> inputs)
{
    Kind k{ id, name, inputs, players };
    k.program = program;
    for (auto &i : k.inputs) i.key[1] = no;
    return k;
}
/* (the right stick is the four C buttons, which may be on others too) */
static Kind n64()
{
    static const SDL_Scancode none4[4] = { no, no, no, no };
    Kind k{ "n64", "Nintendo 64", { button("A", SOUTH, SDL_SCANCODE_A), button("B", WEST, SDL_SCANCODE_S), button("Z", L2, SDL_SCANCODE_D), button("L", L1, SDL_SCANCODE_Q), button("R", R1, SDL_SCANCODE_F), start("START") }, 4 };
    k.enter = true;
    stick(k.inputs, 0, "STICK", kWays[0], none4);
    for (int i = 0; i < 4; i++) k.inputs.push_back({ std::string("c_") + kPlace[UP + i], std::string("C ") + kWay[i], STICK + 4 + i, { kWays[1][i], no, no, no }, -1, "RIGHT STICK" });
    for (int i = 0; i < 4; i++) { auto w = ways(i, "CROSS "); w.key[0] = kBeside[i]; k.inputs.push_back(w); }
    for (auto &i : k.inputs) i.key[1] = no;   /* (all of these are player 1's: another player has a controller, a keyboard of their own, or keys they choose) */
    return k;
}
static Input only_key(const char *id, const char *name, int number, SDL_Scancode key) { return { id, name, number, { key, no, no, no }, KEY_ONLY }; }
static std::vector<Kind> others()
{
    static const SDL_Scancode none4[4] = { no, no, no, no };
    Kind ps2 = other("ps2", "PlayStation 2", "PCSX2", 2, {
        ways(0), ways(1), ways(2), ways(3), button("CROSS", SOUTH, SDL_SCANCODE_A), button("CIRCLE", EAST, SDL_SCANCODE_S), button("SQUARE", WEST, SDL_SCANCODE_D), button("TRIANGLE", NORTH, SDL_SCANCODE_F),
        button("L1", L1, SDL_SCANCODE_Q), button("R1", R1, SDL_SCANCODE_W), button("L2", L2, SDL_SCANCODE_E), button("R2", R2, SDL_SCANCODE_R), button("L3", L3, SDL_SCANCODE_3), button("R3", R3, SDL_SCANCODE_4), start("START"), select("SELECT") });
    ps2.enter = true;
    stick(ps2.inputs, 0, "LEFT STICK", kWays[1], none4);
    stick(ps2.inputs, 1, "RIGHT STICK", kBeside, none4);
    const Kind nds = other("nds", "Nintendo DS", "melonDS", 1, { ways(0), ways(1), ways(2), ways(3), button("A", EAST, SDL_SCANCODE_A), button("B", SOUTH, SDL_SCANCODE_S), button("X", NORTH, SDL_SCANCODE_D), button("Y", WEST, SDL_SCANCODE_F),
                                                                   button("L", L1, SDL_SCANCODE_Q), button("R", R1, SDL_SCANCODE_W), start("START"), select("SELECT") });
    /* Flycast has a file for each make of controller, which it writes itself: only the keys are chosen here */
    Kind dc = other("dc", "Dreamcast", "Flycast", 1, { only_key("south", "A", SOUTH, SDL_SCANCODE_A), only_key("east", "B", EAST, SDL_SCANCODE_S), only_key("west", "X", WEST, SDL_SCANCODE_D), only_key("north", "Y", NORTH, SDL_SCANCODE_F),
                                                         only_key("l2", "LEFT TRIGGER", L2, SDL_SCANCODE_Q), only_key("r2", "RIGHT TRIGGER", R2, SDL_SCANCODE_W), only_key("start", "START", START, SDL_SCANCODE_1) });
    Kind naomi = other("naomi", "Sega NAOMI, Sammy Atomiswave", "Flycast", 1, {});
    static const SDL_Scancode six[6] = { SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_C };
    for (int i = 0; i < 6; i++) naomi.inputs.push_back(only_key(("button" + std::to_string(i + 1)).c_str(), ("BUTTON " + std::to_string(i + 1)).c_str(), CB1 + 100 + i, six[i]));
    for (const auto &i : { only_key("l2", "LEFT PEDAL", L2, SDL_SCANCODE_Q), only_key("r2", "RIGHT PEDAL", R2, SDL_SCANCODE_W), only_key("start", "START", START, SDL_SCANCODE_1), only_key("coin", "COIN", SELECT, SDL_SCANCODE_5),
                           only_key("service", "SERVICE BUTTON", 98, SDL_SCANCODE_9), only_key("test", "TEST MENU", 99, SDL_SCANCODE_F2) }) naomi.inputs.push_back(i);
    for (Kind *k : { &dc, &naomi }) {
        std::vector<Input> four;
        for (int i = 0; i < 4; i++) { four.push_back(ways(i)); four.back().key[1] = no; four.back().pad = KEY_ONLY; }
        k->inputs.insert(k->inputs.begin(), four.begin(), four.end());
        stick(k->inputs, 0, "STICK", kWays[1], none4);
    }
    return { ps2, nds, dc, naomi };
}
const std::vector<Kind> &all()
{
    static const std::vector<Kind> kinds = [] {
        std::vector<Kind> v = { capcom("", 4), capcom("BUTTON 1|BUTTON 2|BUTTON 3|BUTTON 4", 4),
                                cabinet(0, "Other arcade games"), cabinet(SIX_BUTTONS, "Other arcade games, six buttons"), cabinet(TWO_STICKS, "Other arcade games, two sticks") };
        for (const auto &m : machines::all) if (*m.file && !m.computer) v.push_back(strcmp(m.id, "n64") ? console(m) : n64());
        v.push_back(nintendo("gc", "GameCube", { { "A", SOUTH }, { "B", WEST }, { "X", EAST }, { "Y", NORTH }, { "Z", R1 }, { "L", L2 }, { "R", R2 }, { "START", START } }, "STICK", "C STICK", true));
        v.push_back(nintendo("wii", "Wii, Remote and Nunchuk", { { "A", SOUTH }, { "B", EAST }, { "1", WEST }, { "2", NORTH }, { "SHAKE IT", R1 }, { "C", L1 }, { "Z", L2 }, { "B, THE TRIGGER", R2 },
                                                                 { "+", START }, { "-", SELECT }, { "HOME", GUIDE }, { "SHAKE THE NUNCHUK", L3 } }, "NUNCHUK STICK", "POINTER", true));
        /* (tilted to the front and the back: the right stick's, which is to the sides what L2 and R2 are) */
        v.push_back(nintendo("wiis", "Wii, Remote held sideways", { { "2", SOUTH }, { "1", WEST }, { "A", EAST }, { "B", NORTH }, { "SHAKE IT", R1 }, { "SHAKE IT TOO", L1 }, { "TILT LEFT", L2 }, { "TILT RIGHT", R2 },
                                                                    { "+", START }, { "-", SELECT }, { "HOME", GUIDE } }, nullptr, "TILT FORWARD|TILT BACK|TILT LEFT TOO|TILT RIGHT TOO", true));
        v.push_back(nintendo("wiic", "Wii, Classic Controller", { { "B", SOUTH }, { "A", EAST }, { "Y", WEST }, { "X", NORTH }, { "L", L1 }, { "R", R1 }, { "ZL", L2 }, { "ZR", R2 },
                                                                  { "+", START }, { "-", SELECT }, { "HOME", GUIDE } }, "LEFT STICK", "RIGHT STICK", true));
        v.push_back(psp());
        for (const auto &k : others()) v.push_back(k);
        return v;
    }();
    return kinds;
}
/* wii: a game of the Wii, and what it is played with (engines::wii_controller) */
const char *dolphin_kind(bool wii, int with) { return !wii ? "gc" : with == engines::WII_SIDEWAYS ? "wiis" : with == engines::WII_CLASSIC ? "wiic" : with == engines::WII_GAMECUBE ? "gc" : "wii"; }
const Kind *find(const std::string &id)
{
    for (const auto &k : all()) if (k.id == id) return &k;
    return nullptr;
}

/* ---- the files ---- */
/* SDL's names for the buttons, of the places they have on an Xbox controller: the same words in SDL2 and SDL3 */
static const char *const kPadText[kButtons] = { "a", "x", "back", "start", "dpup", "dpdown", "dpleft", "dpright", "b", "y", "leftshoulder", "rightshoulder", "lefttrigger", "righttrigger", "leftstick", "rightstick", "guide" };
static std::string pad_text(int b) { return b >= 0 && b < kButtons ? kPadText[b] : "none"; }
static bool pad_of(const std::string &t, int &b)
{
    if (t == "none") { b = -1; return true; }
    for (int i = 0; i < kButtons; i++) if (t == kPadText[i]) { b = i; return true; }
    return false;
}
static std::string key_text(int k) { const char *n = k > 0 ? SDL_GetScancodeName((SDL_Scancode)k) : ""; return n && *n ? n : "none"; }
static bool key_of(const std::string &t, int &k)
{
    if (t == "none") { k = 0; return true; }
    const SDL_Scancode s = SDL_GetScancodeFromName(t.c_str());
    if (s == SDL_SCANCODE_UNKNOWN) return false;
    k = s;
    return true;
}
/* "name = value" under [headings]. What else is in the file stays as it is: others write to it too */
struct Ini {
    fs::path path;
    std::vector<std::string> lines;
    bool changed = false;
    explicit Ini(const std::string &file) : path(fs::u8path(file))
    {
        std::ifstream f(path, std::ios::binary);
        for (std::string l; std::getline(f, l);) { if (!l.empty() && l.back() == '\r') l.pop_back(); lines.push_back(l); }
    }
    static std::string trim(const std::string &s)
    {
        const size_t a = s.find_first_not_of(" \t"), z = s.find_last_not_of(" \t");
        return a == s.npos ? "" : s.substr(a, z - a + 1);
    }
    static bool heading(const std::string &l, std::string &name)
    {
        const std::string t = trim(l);
        const size_t z = t.rfind(']');
        if (t.empty() || t[0] != '[' || z == t.npos) return false;
        name = t.substr(1, z - 1);
        return true;
    }
    /* each line of a section with a value: its number, name and value; the function may say to stop (false) */
    template <class F> void each(const std::string &section, F f) const
    {
        std::string in, h;
        for (size_t i = 0; i < lines.size(); i++) {
            if (heading(lines[i], h)) { in = h; continue; }
            const size_t is = lines[i].find('=');
            const std::string t = trim(lines[i]);
            if (in != section || is == std::string::npos || t.empty() || t[0] == ';' || (t[0] == '#')) continue;
            f(i, trim(lines[i].substr(0, is)), trim(lines[i].substr(is + 1)));
        }
    }
    void remove(const std::string &section, const std::string &name = "")   /* name "": all of them */
    {
        std::vector<size_t> gone;
        each(section, [&](size_t i, const std::string &n, const std::string &) { if (name.empty() || n == name) gone.push_back(i); });
        for (size_t i = gone.size(); i--;) lines.erase(lines.begin() + (long)gone[i]);
        changed |= !gone.empty();
    }
    void set(const std::string &section, const std::string &name, const std::string &value)
    {
        size_t at = lines.size(), last = lines.size();
        bool is = false, there = false;
        each(section, [&](size_t i, const std::string &n, const std::string &v) { if (n == name) { at = i; there = true; is = v == value; } });
        if (is) return;
        changed = true;
        if (there) { lines[at] = name + " = " + value; return; }
        std::string h;
        bool in = false, found = false;
        for (size_t i = 0; i < lines.size(); i++) {
            if (heading(lines[i], h)) { in = h == section; if (in) { found = true; last = i + 1; } }
            else if (in && !trim(lines[i]).empty()) last = i + 1;
        }
        if (!found) {
            if (!lines.empty() && !trim(lines.back()).empty()) lines.push_back("");
            lines.push_back("[" + section + "]");
            last = lines.size();
        }
        lines.insert(lines.begin() + (long)last, name + " = " + value);
    }
    void tidy()   /* headings with nothing under them */
    {
        for (size_t i = 0; i < lines.size(); i++) {
            std::string h;
            if (!heading(lines[i], h)) continue;
            size_t z = i + 1;
            while (z < lines.size() && trim(lines[z]).empty()) z++;
            if (z < lines.size() && !heading(lines[z], h)) continue;
            lines.erase(lines.begin() + (long)i, lines.begin() + (long)z);
            i--;
        }
    }
    bool write()   /* whole or not at all */
    {
        if (!changed) return true;
        std::error_code x;
        fs::create_directories(path.parent_path(), x);
        const fs::path part = fs::u8path(path.u8string() + ".part");
        {
            std::ofstream f(part, std::ios::binary);
            for (const auto &l : lines) f << l << "\n";
            if (!f.flush()) return false;
        }
        changed = false;
        for (int i = 0; i < 20; i++) {           /* (a game or the launcher may be reading it at this moment) */
            if (!plat_rename(part.u8string().c_str(), path.u8string().c_str())) return true;
            SDL_Delay(10);
        }
        fs::remove(part, x);
        return false;
    }
};
static std::string file_of(const Kind &k, const std::string &game)
{
    if (!k.capcom) return ag::paths::config() + "/buttons.ini";
    return game.empty() ? capcom_files() + (k.id == "cps" ? "-fighters.ini" : "-others.ini") : ag::paths::cps_settings() + "/" + game + "/settings.ini";
}
std::string capcom_files() { return ag::paths::cps_settings() + "/buttons"; }
/* where a player's key or button is written: the heading and the word */
static std::string section_of(const Kind &k, const std::string &game, bool pad, int p)
{
    return k.capcom ? (pad ? "gamepad" : "keyboard") + std::to_string(p + 1) : game.empty() ? k.id : k.id + "/" + game;
}
static std::string word_of(const Kind &k, const Input &i, bool pad, int p) { return k.capcom ? i.id : (pad ? "gamepad" : "keyboard") + std::to_string(p + 1) + "." + i.id; }

/* a game whose moves lie better on other keys than its machine's: attack W, special E, grab D, shield S, taunt Q. To jump: the arrow up, or Space */
static int own_key(const Kind &k, const std::string &game, const std::string &id, int key)
{
    static const struct { const char *kind, *game, *id; SDL_Scancode key; } own[] = {
        { "n64", "smash_brothers", "south", SDL_SCANCODE_W }, { "n64", "smash_brothers", "west", SDL_SCANCODE_E }, { "n64", "smash_brothers", "r1", SDL_SCANCODE_D },
        { "n64", "smash_brothers", "l2", SDL_SCANCODE_S }, { "n64", "smash_brothers", "l1", SDL_SCANCODE_Q }, { "n64", "smash_brothers", "c_up", SDL_SCANCODE_SPACE } };
    for (const auto &o : own) if (k.id == o.kind && game == o.game && id == o.id) return o.key;
    return key;
}
/* the usual keys of the programs that read them themselves, as they were up to version 0.8: what is in their files may be these */
Map usual_before(const Kind &k)
{
    static const struct { const char *kind, *id; SDL_Scancode key; } was[] = {
        { "ps2", "l1", SDL_SCANCODE_D }, { "ps2", "west", SDL_SCANCODE_Z }, { "ps2", "north", SDL_SCANCODE_X }, { "ps2", "r1", SDL_SCANCODE_C }, { "ps2", "l2", SDL_SCANCODE_Q }, { "ps2", "r2", SDL_SCANCODE_W },
        { "ps2", "right_left", SDL_SCANCODE_F }, { "ps2", "right_right", SDL_SCANCODE_H }, { "nds", "west", SDL_SCANCODE_Z }, { "dc", "north", SDL_SCANCODE_Z } };
    Map m = usual(k);
    for (const auto &w : was) if (k.id == w.kind) for (size_t i = 0; i < k.inputs.size() && i < kMost; i++) if (k.inputs[i].id == w.id) m.key[0][i] = w.key;
    return m;
}
Map usual(const Kind &k, const std::string &game)
{
    Map m;
    for (int p = 0; p < kPlayers; p++) for (size_t i = 0; i < kMost; i++) {
        m.key[p][i] = i < k.inputs.size() ? p ? k.inputs[i].key[p] : own_key(k, game, k.inputs[i].id, k.inputs[i].key[p]) : 0;
        m.pad[p][i] = i < k.inputs.size() ? k.inputs[i].pad : -1;
    }
    return m;
}
static void read(const Kind &k, const std::string &game, Map &m, bool *some = nullptr)
{
    const Ini file(file_of(k, game));
    for (int p = 0; p < k.players; p++) for (const bool pad : { false, true })
        file.each(section_of(k, game, pad, p), [&](size_t, const std::string &name, const std::string &value) {
            for (size_t i = 0; i < k.inputs.size() && i < kMost; i++) {
                if (name != word_of(k, k.inputs[i], pad, p) || (pad && k.inputs[i].pad == KEY_ONLY)) continue;
                if ((pad ? pad_of(value, m.pad[p][i]) : key_of(value, m.key[p][i])) && some) *some = true;
            }
        });
}
bool own(const Kind &k, const std::string &game)
{
    bool some = false;
    Map m = usual(k);
    read(k, game, m, &some);
    return some;
}
Map load(const Kind &k, const std::string &game)
{
    Map was = usual(k, game);
    /* (keys that the player chose for the whole machine count in every game, also in one with its own usual ones) */
    const Map plain = usual(k);
    Map m = plain;
    read(k, "", m);
    for (int p = 0; p < k.players; p++) if (memcmp(m.key[p], plain.key[p], sizeof m.key[p])) memcpy(was.key[p], plain.key[p], sizeof was.key[p]);
    m = was;
    read(k, "", m);
    if (!game.empty()) read(k, game, m);
    /* (a usual key that the player gave to another button is that one's: the usual ones may change from version to version) */
    for (int p = 0; p < k.players; p++) for (size_t i = 0; i < k.inputs.size() && i < kMost; i++) for (size_t j = 0; j < k.inputs.size() && j < kMost; j++)
        if (i != j && m.key[p][i] && m.key[p][i] == m.key[p][j] && m.key[p][i] == was.key[p][i] && m.key[p][j] != was.key[p][j]) m.key[p][i] = 0;
    return m;
}
bool save(const Kind &k, const std::string &game, const Map &m)
{
    const Map was = usual(k);
    Ini file(file_of(k, game));
    for (int p = 0; p < k.players; p++) for (size_t i = 0; i < k.inputs.size() && i < kMost; i++) for (const bool pad : { false, true }) {
        const auto &in = k.inputs[i];
        if (pad && in.pad == KEY_ONLY) continue;
        const std::string section = section_of(k, game, pad, p), word = word_of(k, in, pad, p);
        /* (a game's own are written whole, so that they stay what they are when its kind's change) */
        if (game.empty() && (pad ? m.pad[p][i] == was.pad[p][i] : m.key[p][i] == was.key[p][i])) file.remove(section, word);
        else file.set(section, word, pad ? pad_text(m.pad[p][i]) : key_text(m.key[p][i]));
    }
    if (game.empty() || !k.capcom) file.tidy();
    return file.write();
}
bool share(const Kind &k, const std::string &game)
{
    if (game.empty()) return true;
    Ini file(file_of(k, game));
    for (int p = 0; p < kPlayers; p++) for (const bool pad : { false, true }) file.remove(section_of(k, game, pad, p));
    if (!k.capcom) file.tidy();
    return file.write();
}
pads::Controls controls(const std::string &kind, const std::string &game)
{
    pads::Controls c;
    const Kind *k = find(kind);
    if (!k) return c;
    /* (an arcade game's: only what it has, as on its page) */
    const Kind its = !game.empty() && kind.rfind("mame", 0) == 0 && arcade_known(game) ? arcade(game) : *k;
    if (its.id == kind) k = &its;
    const Map m = load(*k, game);
    for (size_t i = 0; i < k->inputs.size() && i < kMost; i++) {
        pads::Control o{ k->inputs[i].to, {}, {} };
        for (int p = 0; p < kPlayers; p++) { o.key[p] = (SDL_Scancode)m.key[p][i]; o.pad[p] = m.pad[p][i]; }
        c.push_back(o);
    }
    return c;
}

/* ---- what an arcade game has, as it said when it last ran: "sf2 = 1|Jab Punch|Strong Punch|..." ---- */
static std::string arcade_file() { return ag::paths::cache() + "/arcade-controls.ini"; }
void arcade_is(const std::string &set, int has, const std::vector<std::string> &names)
{
    std::string line = std::to_string(has & (SIX_BUTTONS | TWO_STICKS));
    for (std::string n : names) { std::replace(n.begin(), n.end(), '|', ' '); line += "|" + n; }
    Ini file(arcade_file());
    file.set("controls", set, line);
    file.write();
}
static std::vector<std::string> arcade_line(const std::string &set)
{
    std::vector<std::string> words;
    Ini(arcade_file()).each("controls", [&](size_t, const std::string &name, const std::string &value) {
        if (name != set) return;
        words.clear();
        std::stringstream s(value);
        for (std::string w; std::getline(s, w, '|');) words.push_back(w);
    });
    return words;
}
bool arcade_known(const std::string &set) { return !arcade_line(set).empty(); }
Kind arcade(const std::string &set)
{
    const auto is = arcade_line(set);
    Kind k = *find(arcade_kind(is.empty() ? 0 : atoi(is[0].c_str())));
    if (is.size() < 2) return k;
    for (size_t i = k.inputs.size(); i--;) {
        const int n = k.inputs[i].to - CB1 + 1;
        if (n < 1 || n > 8 || k.inputs[i].pad == KEY_ONLY) continue;
        if (n < (int)is.size() && !is[(size_t)n].empty()) { for (auto &c : k.inputs[i].name = is[(size_t)n]) c = (char)toupper((unsigned char)c); }
        else k.inputs.erase(k.inputs.begin() + (long)i);
    }
    return k;
}
}
