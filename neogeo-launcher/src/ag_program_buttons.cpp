// SPDX-License-Identifier: GPL-3.0-only
// The keys and buttons of the programs that read them themselves (see ag_program_buttons.h)
#include "ag_program_buttons.h"
#include "ag_buttons.h"
#include "platform.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>

namespace ag::program_buttons {
namespace fs = std::filesystem;
using namespace pads;

/* what a program's settings file says about them: [section], name = value; a name may be there more than once */
struct Line { std::string section, name, value; };
using Lines = std::vector<Line>;

/* ---- the keys ---- */
/* What a key types, 0: nothing. PCSX2 and melonDS go by that, so a key is another one on a French keyboard than on an
   American one: the player chose it by its place */
static int types(int key, bool american)
{
    const SDL_Keycode c = american ? SDLK_UNKNOWN : SDL_GetKeyFromScancode((SDL_Scancode)key);
    if (!c) { const char *n = SDL_GetScancodeName((SDL_Scancode)key); return n[0] && !n[1] ? n[0] : 0; }
    return c >= 'a' && c <= 'z' ? c - 32 : c >= 0xe0 && c <= 0xfe && c != 0xf7 ? c - 32 : c > 0x20 && c < 0x100 ? c : 0;
}
/* A key as Qt knows it, which PCSX2 and melonDS are made with: its number, and the name that PCSX2 has for it */
enum : unsigned { KEYPAD = 0x20000000, RIGHT_ONE = 0x80000000 };
struct Key { unsigned number = 0; std::string name; };
static Key qt(int key, bool american)
{
    static const struct { int key; unsigned number; const char *name; } others[] = {
        { SDL_SCANCODE_RETURN, 0x1000004, "Return" }, { SDL_SCANCODE_BACKSPACE, 0x1000003, "Backspace" }, { SDL_SCANCODE_SPACE, 0x20, "Space" },
        { SDL_SCANCODE_UP, 0x1000013, "Up" }, { SDL_SCANCODE_DOWN, 0x1000015, "Down" }, { SDL_SCANCODE_LEFT, 0x1000012, "Left" }, { SDL_SCANCODE_RIGHT, 0x1000014, "Right" },
        { SDL_SCANCODE_INSERT, 0x1000006, "Insert" }, { SDL_SCANCODE_DELETE, 0x1000007, "Delete" }, { SDL_SCANCODE_HOME, 0x1000010, "Home" }, { SDL_SCANCODE_END, 0x1000011, "End" },
        { SDL_SCANCODE_PAGEUP, 0x1000016, "PageUp" }, { SDL_SCANCODE_PAGEDOWN, 0x1000017, "PageDown" }, { SDL_SCANCODE_PAUSE, 0x1000008, "Pause" }, { SDL_SCANCODE_PRINTSCREEN, 0x1000009, "Print" },
        { SDL_SCANCODE_CAPSLOCK, 0x1000024, "CapsLock" }, { SDL_SCANCODE_NUMLOCKCLEAR, 0x1000025, "NumLock" }, { SDL_SCANCODE_SCROLLLOCK, 0x1000026, "ScrollLock" }, { SDL_SCANCODE_APPLICATION, 0x1000055, "Menu" },
        { SDL_SCANCODE_LSHIFT, 0x1000020, "Shift" }, { SDL_SCANCODE_LCTRL, 0x1000021, "Control" }, { SDL_SCANCODE_LGUI, 0x1000022, "Meta" }, { SDL_SCANCODE_LALT, 0x1000023, "Alt" },
        { SDL_SCANCODE_RSHIFT, RIGHT_ONE | 0x1000020, "Shift" }, { SDL_SCANCODE_RCTRL, RIGHT_ONE | 0x1000021, "Control" }, { SDL_SCANCODE_RGUI, 0x1000022, "Meta" }, { SDL_SCANCODE_RALT, RIGHT_ONE | 0x1000023, "Alt" },
        { SDL_SCANCODE_KP_DIVIDE, KEYPAD | '/', "NumpadSlash" }, { SDL_SCANCODE_KP_MULTIPLY, KEYPAD | '*', "NumpadAsterisk" }, { SDL_SCANCODE_KP_MINUS, KEYPAD | '-', "NumpadMinus" },
        { SDL_SCANCODE_KP_PLUS, KEYPAD | '+', "NumpadPlus" }, { SDL_SCANCODE_KP_PERIOD, KEYPAD | '.', "NumpadPeriod" }, { SDL_SCANCODE_KP_ENTER, KEYPAD | 0x1000005, "NumpadEnter" }, { SDL_SCANCODE_KP_0, KEYPAD | '0', "Numpad0" } };
    static const struct { int sign; const char *name; } signs[] = {
        { '-', "Minus" }, { '=', "Equal" }, { '[', "BracketLeft" }, { ']', "BracketRight" }, { '\\', "Backslash" }, { ';', "Semicolon" }, { '\'', "Apostrophe" }, { '`', "QuoteLeft" }, { ',', "Comma" }, { '.', "Period" }, { '/', "Slash" },
        { '<', "Less" }, { '+', "Plus" }, { '#', "NumberSign" }, { '*', "Asterisk" }, { '^', "AsciiCircum" }, { '!', "Exclam" }, { '"', "QuoteDbl" }, { '$', "Dollar" }, { '%', "Percent" }, { '&', "Ampersand" }, { '(', "ParenLeft" }, { ')', "ParenRight" },
        { ':', "Colon" }, { '>', "Greater" }, { '?', "Question" }, { '@', "At" }, { '_', "Underscore" }, { '{', "BraceLeft" }, { '|', "Bar" }, { '}', "BraceRight" }, { '~', "AsciiTilde" },
        { 0xc0, "Agrave" }, { 0xc4, "Adiaeresis" }, { 0xc5, "Aring" }, { 0xc6, "AE" }, { 0xc7, "Ccedilla" }, { 0xc8, "Egrave" }, { 0xc9, "Eacute" }, { 0xd1, "Ntilde" }, { 0xd6, "Odiaeresis" }, { 0xd8, "Ooblique" }, { 0xd9, "Ugrave" }, { 0xdc, "Udiaeresis" }, { 0xdf, "ssharp" } };
    for (const auto &o : others) if (o.key == key) return { o.number, o.name };
    if (key >= SDL_SCANCODE_KP_1 && key <= SDL_SCANCODE_KP_9) { const int n = '1' + key - SDL_SCANCODE_KP_1; return { KEYPAD | (unsigned)n, std::string("Numpad") + (char)n }; }
    if (key >= SDL_SCANCODE_F1 && key <= SDL_SCANCODE_F12) { const int n = key - SDL_SCANCODE_F1; return { 0x1000030 + (unsigned)n, "F" + std::to_string(n + 1) }; }
    if (key >= SDL_SCANCODE_F13 && key <= SDL_SCANCODE_F24) { const int n = 12 + key - SDL_SCANCODE_F13; return { 0x1000030 + (unsigned)n, "F" + std::to_string(n + 1) }; }
    const int c = key ? types(key, american) : 0;
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return { (unsigned)c, std::string(1, (char)c) };
    for (const auto &s : signs) if (s.sign == c) return { (unsigned)c, s.name };
    return { (unsigned)c, "" };
}
int key_in(const std::string &kind, int key)
{
    if (kind == "nds") return qt(key, false).number ? key : 0;
    if (kind != "ps2") return key;
    static const int same[][2] = { { SDL_SCANCODE_RSHIFT, SDL_SCANCODE_LSHIFT }, { SDL_SCANCODE_RCTRL, SDL_SCANCODE_LCTRL }, { SDL_SCANCODE_RALT, SDL_SCANCODE_LALT }, { SDL_SCANCODE_RGUI, SDL_SCANCODE_LGUI } };
    for (const auto &s : same) if (s[0] == key) return s[1];
    return qt(key, false).name.empty() ? 0 : key;
}

/* ---- the programs ---- */
struct Said { const buttons::Kind &kind; const buttons::Map &map; bool american; int controllers; };
static int input(const Said &s, const char *id) { for (size_t i = 0; i < s.kind.inputs.size(); i++) if (s.kind.inputs[i].id == id) return (int)i; return -1; }
static int key(const Said &s, int player, const char *id) { const int i = input(s, id); return i < 0 ? 0 : s.map.key[player][i]; }
static int pad(const Said &s, int player, const char *id) { const int i = input(s, id); return i < 0 ? -1 : s.map.pad[player][i]; }
static bool used(const Said &s, int k) { for (int p = 0; p < s.kind.players; p++) for (size_t i = 0; i < s.kind.inputs.size(); i++) if (s.map.key[p][i] == k) return true; return false; }

/* PCSX2: "Cross = Keyboard/A" and "Cross = SDL-0/FaceSouth". P is its pause key until it is a button */
static Lines pcsx2(const Said &s)
{
    static const char *const at[kButtons] = { "FaceSouth", "FaceWest", "Back", "Start", "DPadUp", "DPadDown", "DPadLeft", "DPadRight", "FaceEast", "FaceNorth", "LeftShoulder", "RightShoulder", "+LeftTrigger", "+RightTrigger", "LeftStick", "RightStick", "Guide" };
    static const char *const names[][3] = {
        { "up", "Up" }, { "right", "Right" }, { "down", "Down" }, { "left", "Left" }, { "south", "Cross" }, { "east", "Circle" }, { "l1", "L1" }, { "west", "Square" }, { "north", "Triangle" }, { "r1", "R1" }, { "l2", "L2" }, { "r2", "R2" },
        { "start", "Start" }, { "select", "Select" }, { "l3", "L3" }, { "r3", "R3" }, { "left_up", "LUp", "-LeftY" }, { "left_right", "LRight", "+LeftX" }, { "left_down", "LDown", "+LeftY" }, { "left_left", "LLeft", "-LeftX" },
        { "right_up", "RUp", "-RightY" }, { "right_right", "RRight", "+RightX" }, { "right_down", "RDown", "+RightY" }, { "right_left", "RLeft", "-RightX" } };
    Lines l;
    if (!used(s, SDL_SCANCODE_P)) l.push_back({ "Hotkeys", "TogglePause", "Keyboard/P" });
    for (int p = 0; p < s.kind.players; p++) {
        const std::string section = "Pad" + std::to_string(p + 1), controller = "SDL-" + std::to_string(p) + "/";
        for (const auto &n : names) {
            const std::string k = qt(key(s, p, n[0]), s.american).name;
            const int b = pad(s, p, n[0]);
            if (!k.empty()) l.push_back({ section, n[1], "Keyboard/" + k });
            if (!p && !strcmp(n[0], "start") && !used(s, SDL_SCANCODE_RETURN)) l.push_back({ section, n[1], "Keyboard/Return" });
            if (n[2]) l.push_back({ section, n[1], controller + n[2] });
            else if (b >= 0 && b < kButtons) l.push_back({ section, n[1], controller + at[b] });
        }
    }
    return l;
}
/* melonDS: Qt's numbers, -1 for none (the controller's: ds_pad) */
static const char *const kDs[12][2] = { { "A", "east" }, { "B", "south" }, { "X", "north" }, { "Y", "west" }, { "L", "l1" }, { "R", "r1" }, { "Select", "select" }, { "Start", "start" }, { "Up", "up" }, { "Down", "down" }, { "Left", "left" }, { "Right", "right" } };
static Lines melonds(const Said &s)
{
    Lines l;
    auto number = [&s](int k) { const unsigned n = qt(k, s.american).number; return std::to_string(n ? (int)n : -1); };
    for (const auto &n : kDs) l.push_back({ "Instance0.Keyboard", n[0], number(key(s, 0, n[1])) });
    l.push_back({ "Instance0.Keyboard", "HK_Pause", used(s, SDL_SCANCODE_P) ? "-1" : number(SDL_SCANCODE_P) });
    return l;
}
bool ds_pad(const std::string &game, int (&places)[12])
{
    const auto *k = buttons::find("nds");
    const auto usual = buttons::usual(*k), now = buttons::load(*k, game);
    const Said was{ *k, usual, true, 0 }, is{ *k, now, true, 0 };
    bool chosen = false;
    for (int i = 0; i < 12; i++) { places[i] = pad(is, 0, kDs[i][1]); chosen |= places[i] != pad(was, 0, kDs[i][1]); }
    return chosen;
}
/* Flycast: "bind0 = 4:btn_a", a key by its place, one for each button. Tab is its menu, F5 and F9 save and load */
static Lines flycast(const Said &s)
{
    static const char *const console[][2] = {
        { "south", "btn_a" }, { "east", "btn_b" }, { "west", "btn_x" }, { "north", "btn_y" }, { "l2", "btn_trigger_left" }, { "r2", "btn_trigger_right" }, { "start", "btn_start" },
        { "up", "btn_dpad1_up" }, { "down", "btn_dpad1_down" }, { "left", "btn_dpad1_left" }, { "right", "btn_dpad1_right" },
        { "left_up", "btn_analog_up" }, { "left_down", "btn_analog_down" }, { "left_left", "btn_analog_left" }, { "left_right", "btn_analog_right" } };
    /* (its own names for an arcade board's: A B C X Y Z, D for a coin, and up and down of a second cross for service and test) */
    static const char *const arcade[][2] = {
        { "button1", "btn_a" }, { "button2", "btn_b" }, { "button3", "btn_c" }, { "button4", "btn_x" }, { "button5", "btn_y" }, { "button6", "btn_z" }, { "start", "btn_start" },
        { "up", "btn_dpad1_up" }, { "down", "btn_dpad1_down" }, { "left", "btn_dpad1_left" }, { "right", "btn_dpad1_right" },
        { "left_up", "btn_analog_up" }, { "left_down", "btn_analog_down" }, { "left_left", "btn_analog_left" }, { "left_right", "btn_analog_right" },
        { "coin", "btn_d" }, { "service", "btn_dpad2_up" }, { "test", "btn_dpad2_down" }, { "l2", "btn_trigger_left" }, { "r2", "btn_trigger_right" } };
    Lines l;
    auto bind = [&l](int k, const char *to) { if (k) l.push_back({ "digital", "bind" + std::to_string(l.size()), std::to_string(k) + ":" + to }); };
    if (s.kind.id == "naomi") for (const auto &n : arcade) bind(key(s, 0, n[0]), n[1]);
    else for (const auto &n : console) bind(key(s, 0, n[0]), n[1]);
    bind(SDL_SCANCODE_TAB, "btn_menu"); bind(SDL_SCANCODE_F5, "btn_quick_save_ram"); bind(SDL_SCANCODE_F9, "btn_jump_state_ram");
    return l;
}

/* ---- the file ---- */
static std::string text_of(const std::string &file) { std::ifstream f(fs::u8path(file), std::ios::binary); return { std::istreambuf_iterator<char>(f), {} }; }
static bool put_text(const std::string &file, const std::string &text)   /* whole or not at all */
{
    if (text_of(file) == text) return true;
    { std::ofstream f(fs::u8path(file + ".part"), std::ios::binary); if (!(f << text).flush()) return false; }
    if (!plat_rename((file + ".part").c_str(), file.c_str())) return true;
    std::error_code x;
    fs::remove(fs::u8path(file + ".part"), x);
    return false;
}
/* the same words in any order; a "bind" is only numbered */
static std::string words(const Lines &lines)
{
    std::vector<std::string> all;
    for (const auto &l : lines) all.push_back("[" + l.section + "] " + (l.name.rfind("bind", 0) ? l.name + " = " : "") + l.value + "\n");
    std::sort(all.begin(), all.end());
    std::string t;
    for (const auto &a : all) t += a;
    return t;
}
static std::string trim(const std::string &s) { const size_t a = s.find_first_not_of(" \t\r"), z = s.find_last_not_of(" \t\r"); return a == s.npos ? "" : s.substr(a, z - a + 1); }

/* chosen: the player has other ones than the usual. false: what is in the file is the player's own, and stays */
static bool put(const std::string &file, const std::string &note, const Lines (&usual)[4], const Lines &now, bool chosen)
{
    std::set<std::string> names, sections;
    for (const auto *lines : { &usual[0], &now }) for (const auto &l : *lines) { names.insert(l.section + "\n" + l.name); sections.insert(l.section); }
    std::vector<std::string> rest;                    /* the file without ours, */
    std::vector<std::pair<std::string, size_t>> at;   /* and where in it each section's are to be */
    Lines there;
    auto place = [&at](const std::string &s) { return std::find_if(at.begin(), at.end(), [&s](const auto &a) { return a.first == s; }); };
    std::string section;
    std::set<std::string> found;
    {
        std::ifstream in(fs::u8path(file), std::ios::binary);
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const std::string t = trim(line);
            const size_t is = t.find('=');
            if (!t.empty() && t[0] == '[' && t.back() == ']') {
                section = t.substr(1, t.size() - 2);
                rest.push_back(line);
                if (sections.count(section) && place(section) == at.end()) at.push_back({ section, rest.size() });
                continue;
            }
            const std::string name = is == t.npos ? "" : trim(t.substr(0, is));
            if (names.count(section + "\n" + name) || (section == "digital" && name.rfind("bind", 0) == 0)) {
                there.push_back({ section, name, trim(t.substr(is + 1)) });
                if (found.insert(section).second) place(section)->second = rest.size();
            } else rest.push_back(line);
        }
    }
    const std::string is = words(there), to = words(now);
    bool ours = there.empty() || is == text_of(note);
    for (const auto &u : usual) ours |= is == words(u);
    if (!chosen && !ours) return false;
    if (is != to) {
        for (const auto &s : sections) if (place(s) == at.end()) { if (!rest.empty() && !rest.back().empty()) rest.push_back(""); rest.push_back("[" + s + "]"); at.push_back({ s, rest.size() }); }
        std::string text;
        for (size_t i = 0; i <= rest.size(); i++) {
            for (const auto &a : at) if (a.second == i) for (const auto &l : now) if (l.section == a.first) text += l.name + " = " + l.value + "\n";
            if (i < rest.size()) text += rest[i] + "\n";
        }
        if (!put_text(file, text)) return true;       /* (as it was, then) */
    }
    put_text(note, to);
    return true;
}
void write(const std::string &kind, const std::string &game, const std::string &file, const std::string &note, int controllers)
{
    const auto *k = buttons::find(kind);
    if (!k || !k->program) return;
    const auto usual = buttons::usual(*k), now = buttons::load(*k, game);
    const auto lines = [&](const buttons::Map &m, bool american) {
        const Said s{ *k, m, american, controllers };
        return kind == "ps2" ? pcsx2(s) : kind == "nds" ? melonds(s) : flycast(s);
    };
    /* (what is in the file may be the usual ones of before keys went by their place) */
    bool keys = false;
    for (int p = 0; p < k->players; p++) for (size_t i = 0; i < k->inputs.size(); i++) keys |= usual.key[p][i] != now.key[p][i] || (kind != "nds" && usual.pad[p][i] != now.pad[p][i]);
    const auto before = buttons::usual_before(*k);
    if (!put(file, note, { lines(usual, false), lines(usual, true), lines(before, false), lines(before, true) }, lines(now, false), keys)) printf("%s's keys and buttons are as the player set them there.\n", k->program);
}
}
