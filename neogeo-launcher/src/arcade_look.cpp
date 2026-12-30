/* SPDX-License-Identifier: GPL-3.0-only
 * Arcade Launcher's look: see arcade_look.h */
#include "arcade_look.h"
#include "ag_machines.h"
#include "neoui.h"
#include "../../cps2recomp/recomp-common/tab_row.h"
#include "imgui_internal.h"   /* ShadeVertsLinearColorGradientKeepAlpha */

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <sstream>
#include <strings.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#include <wincodec.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <urlmon.h>
#include <SDL_syswm.h>
#endif

namespace arcade {

static ImFont *g_regular = nullptr, *g_semibold = nullptr;

static bool there(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0; }

void load_fonts()
{
    ImGuiIO &io = ImGui::GetIO();
    std::string dir = "C:/Windows/Fonts";
    if (const char *w = getenv("WINDIR")) dir = std::string(w) + "/Fonts";
    const std::string reg = dir + "/segoeui.ttf", semi = dir + "/seguisb.ttf", bold = dir + "/segoeuib.ttf";
    if (there(reg)) g_regular = io.Fonts->AddFontFromFileTTF(reg.c_str(), 18.0f);
    if (there(semi)) g_semibold = io.Fonts->AddFontFromFileTTF(semi.c_str(), 18.0f);
    else if (there(bold)) g_semibold = io.Fonts->AddFontFromFileTTF(bold.c_str(), 18.0f);
    if (!g_regular) g_regular = neoui::font();
    if (!g_semibold) g_semibold = g_regular;
}
ImFont *regular() { return g_regular ? g_regular : neoui::font(); }
ImFont *semibold() { return g_semibold ? g_semibold : regular(); }

float scale(ImVec2 window, int text_size)
{
    static const float more[] = { 1.0f, 1.12f, 1.28f };   /* (a step bigger than at first: the user asked) */
    float s = std::min(window.x / 1180.0f, window.y / 700.0f);
    return std::clamp(s, 0.8f, 3.0f) * more[std::clamp(text_size, 0, 2)];
}

float text_w(ImFont *f, float size, const std::string &t)
{
    return f->CalcTextSizeA(size, FLT_MAX, 0.0f, t.c_str(), t.c_str() + t.size()).x;
}
float text_h(ImFont *f, float size) { return f->CalcTextSizeA(size, FLT_MAX, 0.0f, "Ag").y; }

std::string fit_end(ImFont *f, float size, const std::string &t, float max_w)
{
    if (max_w <= 0) return "";
    if (text_w(f, size, t) <= max_w) return t;
    std::string s = t;
    while (!s.empty()) {
        s.pop_back();
        while (!s.empty() && ((unsigned char)s.back() & 0xC0) == 0x80) s.pop_back();   /* whole UTF-8 characters */
        if (text_w(f, size, s + "...") <= max_w) return s + "...";
    }
    return "";
}
std::string fit_start(ImFont *f, float size, const std::string &t, float max_w)
{
    if (max_w <= 0) return "";
    if (text_w(f, size, t) <= max_w) return t;
    size_t i = 0;
    while (i < t.size()) {
        i++;
        while (i < t.size() && ((unsigned char)t[i] & 0xC0) == 0x80) i++;
        std::string s = "..." + t.substr(i);
        if (text_w(f, size, s) <= max_w) return s;
    }
    return "";
}

void text(ImDrawList *dl, ImFont *f, float size, float x, float y, ImU32 col, const std::string &t)
{
    dl->AddText(f, size, ImVec2(std::floor(x), std::floor(y)), col, t.c_str(), t.c_str() + t.size());
}

void ag_mark(ImDrawList *dl, ImVec2 at, float s, ImU32 col)
{
    auto p = [&](float x, float y) { return ImVec2(at.x + (x - 18) * s, at.y + (y - 22) * s); };
    auto bar = [&](float x, float y, float w, float h) { dl->AddQuadFilled(p(x, y), p(x + w, y), p(x + w - h * .2f, y + h), p(x - h * .2f, y + h), col); };
    dl->AddQuadFilled(p(18, 49), p(34, 22), p(41, 22), p(25, 49), col);
    bar(36, 22, 6, 27); bar(29, 38, 9, 5);
    bar(45, 22, 20, 6); bar(45, 22, 6, 27); bar(41, 43, 19, 6); bar(51, 33, 11, 5); bar(56, 33, 6, 16);
}
std::string nice(const std::string &label)
{
    bool has_lower = false, has_upper = false;
    for (unsigned char c : label) { has_lower |= islower(c) != 0; has_upper |= isupper(c) != 0; }
    if (has_lower || !has_upper) return label;
    if ((label.find('/') != std::string::npos && (label.find(':') != std::string::npos || label[0] == '/' || label[0] == '.')) || label.find('\\') != std::string::npos || label.find('_') != std::string::npos)
        return label;
    if (label.find(' ') == std::string::npos && label.find('-') != std::string::npos) return label;   /* a code */
    static const std::map<std::string, std::string> names = {
        { "CPS", "CPS" }, { "MSX", "MSX" }, { "OPENMSX", "openMSX" }, { "DOS", "DOS" }, { "SNES", "SNES" }, { "GB", "GB" }, { "GBA", "GBA" }, { "32X", "32X" }, { "GW", "GW" }, { "PCSX2", "PCSX2" },
        { "MAME", "MAME" }, { "DOLPHIN", "Dolphin" }, { "WII", "Wii" }, { "GAMECUBE", "GameCube" }, { "PLAYSTATION", "PlayStation" }, { "PCSX", "PCSX" }, { "MUPEN64PLUS", "Mupen64Plus" }, { "AG", "AG" }, { "PSP", "PSP" }, { "PSPS", "PSPs" }, { "PPSSPP", "PPSSPP" }, { "FLYCAST", "Flycast" }, { "MELONDS", "melonDS" }, { "NETPLAY", "NetPlay" }, { "MELONDS", "melonDS" }, { "DS", "DS" }, { "NES", "NES" }, { "SG", "SG" }, { "REARMED", "ReARMed" }, { "DUALSHOCK", "DualShock" }, { "DUALSENSE", "DualSense" }, { "PS1", "PS1" }, { "PS2", "PS2" }, { "PS3", "PS3" }, { "PS4", "PS4" }, { "PS5", "PS5" }, { "XBOX", "Xbox" }, { "NINTENDO", "Nintendo" }, { "SEGA", "Sega" }, { "8BITDO", "8BitDo" }, { "USB", "USB" }, { "NUNCHUK", "Nunchuk" }, { "CD", "CD" }, { "MVS", "MVS" }, { "AES", "AES" }, { "USA", "USA" }, { "VRR", "VRR" },
        { "CRT", "CRT" }, { "UDP", "UDP" }, { "LAN", "LAN" }, { "ID", "ID" }, { "PC", "PC" }, { "ROM", "ROM" },
        { "ROMS", "ROMs" }, { "BIOS", "BIOS" }, { "DIP", "DIP" }, { "DIPS", "DIPs" }, { "HZ", "Hz" }, { "FPS", "FPS" },
        { "OK", "OK" }, { "NEO", "Neo" }, { "GEO", "Geo" }, { "CAPCOM", "Capcom" }, { "JAPAN", "Japan" },
        { "EUROPE", "Europe" }, { "UPNP", "UPnP" }, { "WINDOWS", "Windows" }, { "ESC", "Esc" }, { "ENTER", "Enter" },
        { "TAB", "Tab" }, { "LB", "LB" }, { "RB", "RB" }, { "LT", "LT" }, { "RT", "RT" }, { "SEL", "Select" },
        { "I", "I" }, { "II", "II" }, { "III", "III" }, { "IV", "IV" }, { "VI", "VI" }, { "P1", "P1" }, { "P2", "P2" }, { "X", "X" }, { "Y", "Y" },
        { "A", "A" }, { "B", "B" }, { "CPU", "CPU" }, { "ARH", "ARH" }, { "ARJ", "ARJ" }, { "F1", "F1" }, { "F2", "F2" }, { "VSYNC", "vsync" }, { "KB", "KB" }, { "MB", "MB" }, { "GB", "GB" },
    };
    std::string out;
    bool sentence = true;
    size_t i = 0;
    while (i < label.size()) {
        unsigned char c = (unsigned char)label[i];
        if (!isalnum(c)) {
            out += (char)c;
            if (c == '.' || c == ':' || c == '?' || c == '!') sentence = true;
            i++;
            continue;
        }
        size_t j = i;
        while (j < label.size() && isalnum((unsigned char)label[j])) j++;
        std::string word = label.substr(i, j - i);
        if (j < label.size() && label[j] == '-' && word.size() == 3) {   /* a match code in a sentence (K7Q-M2X) stays as it is */
            size_t k = j + 1;
            while (k < label.size() && isalnum((unsigned char)label[k])) k++;
            const std::string both = word + label.substr(j + 1, k - j - 1);
            if (both.size() == 6 && both.find_first_of("0123456789") != std::string::npos) {
                out += label.substr(i, k - i);
                sentence = false;
                i = k;
                continue;
            }
        }
        auto it = names.find(word);
        /* the names of keys and buttons: "A:OK", "A+B", "A, S, Z", "PRESS Q", "L1", "F9" */
        const bool ending = i > 1 && label[i - 1] == '\'' && isalpha((unsigned char)label[i - 2]);   /* DOLPHIN'S */
        const bool key = ending ? false : word.size() == 1 ? isalpha(c) && (!strchr("AI", c) || j == label.size() || strchr(":+,", label[j]) || (i && label[i - 1] == '+') || (i > 1 && label[i - 2] == ','))
                                          : word.size() < 4 && isalpha(c) && word.find_first_not_of("0123456789", 1) == std::string::npos;   /* (F9, F11, L1) */
        if (key) out += word;
        else if (!ending && it != names.end() && (word.size() > 1 || word == "I")) out += it->second;
        else {
            for (auto &ch : word) ch = (char)tolower((unsigned char)ch);
            if (sentence) word[0] = (char)toupper((unsigned char)word[0]);
            out += word;
        }
        sentence = false;
        i = j;
    }
    return out;
}

std::string message(const std::string &text)
{
    int up = 0, low = 0;
    for (unsigned char ch : text) up += isupper(ch) != 0, low += islower(ch) != 0;
    return low > up ? text : nice(neoui::upper(text));
}
/* ---- a controller's buttons ---- */
static bool round_button(const std::string &n)
{
    for (const char *r : { "A", "B", "X", "Y", "Cross", "Circle", "Square", "Triangle", "RS", "LS", "<>", "^v" }) if (n == r) return true;
    return false;
}
bool plain_buttons = false;
/* a key of the keyboard: "key:F1" */
static bool key_cap(const std::string &n) { return n.compare(0, 4, "key:") == 0; }
float pad_w(const std::string &name, float h)
{
    if (key_cap(name)) return std::max(1.08f * h, text_w(semibold(), .6f * h, name.substr(4)) + .66f * h);
    return round_button(name) ? h : std::max(1.45f * h, text_w(semibold(), .72f * h, name) + .7f * h);
}
void pad(ImDrawList *dl, const std::string &name, float x, float y, float h)
{
    const float r = h / 2, w = pad_w(name, h);
    const ImVec2 m(x + r, y + r);
    auto letter = [&](const std::string &t, float size, ImU32 col) {
        text(dl, semibold(), size, x + (w - text_w(semibold(), size, t)) / 2, y + (h - text_h(semibold(), size)) / 2, col, t);
    };
    if (key_cap(name)) {                       /* a key as it stands on the keyboard: its top, and under it a little of its side */
        const std::string k = name.substr(4);
        const float round = .2f * h, side = std::max(1.5f, .1f * h);
        dl->AddRectFilled(ImVec2(x, y + side), ImVec2(x + w, y + h), IM_COL32(96, 110, 103, 255), round);
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h - side), IM_COL32(34, 40, 38, 255), round);
        dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h - side), IM_COL32(128, 146, 137, 255), round, 0, std::max(1.f, .045f * h));
        const float f = .6f * h;
        text(dl, semibold(), f, x + (w - text_w(semibold(), f, k)) / 2, y + (h - side - text_h(semibold(), f)) / 2, IM_COL32(236, 242, 239, 255), k);
        return;
    }
    if (!round_button(name)) {                 /* a cap: LB and RB rounder at their outer side, LT and RT at the top */
        const bool left = name == "LB" || name == "L1" || name == "L", right = name == "RB" || name == "R1" || name == "R", trigger = name == "LT" || name == "RT" || name == "L2" || name == "R2";
        const float tight = .22f * h, outer = .55f * h, top = .42f * h, turn = 1.5707964f;
        const float r1 = left ? outer : trigger ? top : tight, r2 = right ? outer : trigger ? top : tight;
        dl->PathArcTo(ImVec2(x + r1, y + r1), r1, 2 * turn, 3 * turn);
        dl->PathArcTo(ImVec2(x + w - r2, y + r2), r2, 3 * turn, 4 * turn);
        dl->PathArcTo(ImVec2(x + w - tight, y + h - tight), tight, 0, turn);
        dl->PathArcTo(ImVec2(x + tight, y + h - tight), tight, turn, 2 * turn);
        dl->PathFillConvex(TEXT);
        letter(name, .72f * h, BG);
        return;
    }
    const float line = std::max(1.2f, .11f * h);
    if (name == "<>" || name == "^v") {        /* the D-pad, with the two directions that count */
        const float half = .17f * h, reach = .5f * h;
        const bool across = name == "<>";
        const ImU32 dim = (SECOND & 0xffffff) | 0x70000000;
        auto arm = [&](int dx, int dy) {       /* one of its four arms, from the middle outwards */
            const ImVec2 from(m.x + dx * half, m.y + dy * half), to(m.x + dx * reach, m.y + dy * reach);
            const ImVec2 a(std::min(from.x, to.x) - (dy ? half : 0), std::min(from.y, to.y) - (dx ? half : 0)), b(std::max(from.x, to.x) + (dy ? half : 0), std::max(from.y, to.y) + (dx ? half : 0));
            dl->AddRectFilled(a, b, (dx != 0) == across ? TEXT : dim);
        };
        for (int d : { -1, 1 }) { arm(d, 0); arm(0, d); }
        dl->AddRectFilled(ImVec2(m.x - half, m.y - half), ImVec2(m.x + half, m.y + half), dim);
        return;
    }
    if (name == "RS" || name == "LS") {        /* a stick: a ring round its top */
        dl->AddCircle(m, r - line / 2, SECOND, 32, line);
        dl->AddCircleFilled(m, .34f * h, TEXT, 32);
        letter(name.substr(0, 1), .56f * h, BG);
        return;
    }
    if (name.size() == 1 && !plain_buttons) {  /* Xbox: A green, B red, X blue, Y yellow */
        const ImU32 col = name == "A" ? IM_COL32(34, 145, 46, 255) : name == "B" ? IM_COL32(222, 32, 36, 255) : name == "X" ? IM_COL32(24, 104, 216, 255) : IM_COL32(252, 196, 0, 255);
        dl->AddCircleFilled(m, r, col, 32);
        letter(name, .78f * h, name == "Y" ? IM_COL32(24, 20, 8, 255) : IM_COL32_WHITE);
        return;
    }
    dl->AddCircleFilled(m, r, IM_COL32(36, 41, 52, 255), 32);
    dl->AddCircle(m, r - .5f, IM_COL32(120, 128, 144, 255), 32, 1);
    if (name.size() == 1) { letter(name, .74f * h, IM_COL32_WHITE); return; }
    const float q = .23f * h, fine = std::max(1.4f, .09f * h);   /* PlayStation: the cross blue, the circle red, the square pink, the triangle green */
    if (name == "Cross") for (int d : { -1, 1 }) dl->AddLine(ImVec2(m.x - q, m.y - q * d), ImVec2(m.x + q, m.y + q * d), IM_COL32(64, 138, 255, 255), fine);
    else if (name == "Circle") dl->AddCircle(m, .27f * h, IM_COL32(244, 38, 38, 255), 28, fine);
    else if (name == "Square") dl->AddRect(ImVec2(m.x - q, m.y - q), ImVec2(m.x + q, m.y + q), IM_COL32(255, 105, 190, 255), 0, 0, fine);
    else dl->AddTriangle(ImVec2(m.x, m.y - .33f * h), ImVec2(m.x + .3f * h, m.y + .19f * h), ImVec2(m.x - .3f * h, m.y + .19f * h), IM_COL32(30, 200, 110, 255), fine);
}
/* the parts of a line with buttons in it, one after the other */
template <class Text, class Button> static void key_parts(const std::string &t, Text words, Button button)
{
    for (size_t a = 0; a < t.size();) {
        const size_t open = std::min(t.find('{', a), t.size()), shut = t.find('}', open);
        if (open > a) words(t.substr(a, open - a));
        if (open == t.size() || shut == std::string::npos) break;
        button(t.substr(open + 1, shut - open - 1));
        a = shut + 1;
    }
}
float keys_w(ImFont *f, float size, const std::string &t)
{
    float w = 0;
    key_parts(t, [&](const std::string &s) { w += text_w(f, size, s); }, [&](const std::string &n) { w += pad_w(n, 1.4f * size) + .25f * size; });
    return w;
}
void keys(ImDrawList *dl, ImFont *f, float size, float x, float y, ImU32 col, const std::string &t)
{
    const float h = 1.4f * size, up = (h - text_h(f, size)) / 2;
    key_parts(t, [&](const std::string &s) { text(dl, f, size, x, y, col, s); x += text_w(f, size, s); },
              [&](const std::string &n) { pad(dl, n, x, y - up, h); x += pad_w(n, h) + .25f * size; });
}

/* ---- messages, and a game's buttons at its start ---- */
/* words and buttons in lines of at most `most`: how wide the widest is */
struct Bit { std::string t; bool press; float x; int line; };
static float flow(ImFont *f, float size, const std::string &t, float most, std::vector<Bit> &out)
{
    const float space = text_w(f, size, " "), h = 1.4f * size;
    float x = 0, widest = 0;
    int line = out.empty() ? 0 : out.back().line + 1;
    bool gap = false, press = false;
    auto put = [&](const std::string &w, bool is) {
        const float wide = is ? pad_w(w, h) : text_w(f, size, w);
        float before = x <= 0 ? 0 : gap ? (is || press ? 1.5f : 1.f) * space : is || press ? .2f * size : 0;
        if (x > 0 && gap && x + before + wide > most) { line++; x = before = 0; }
        out.push_back({ w, is, x + before, line });
        x += before + wide;
        widest = std::max(widest, x);
        gap = false; press = is;
    };
    key_parts(t, [&](const std::string &s) {
        for (size_t a = 0; a < s.size();) {
            if (s[a] == ' ') { gap = true; a++; continue; }
            const size_t e = std::min(s.find(' ', a), s.size());
            put(s.substr(a, e - a), false);
            a = e;
        }
    }, [&](const std::string &n) { put(n, true); });
    return widest;
}
static void flow_draw(ImDrawList *dl, ImFont *f, float size, float x, float y, float step, ImU32 col, const std::vector<Bit> &bits)
{
    const float h = 1.4f * size, up = (h - text_h(f, size)) / 2;
    for (const Bit &b : bits) {
        const float top = y + step * (float)b.line;
        if (b.press) pad(dl, b.t, x + b.x, top - up, h); else text(dl, f, size, x + b.x, top, col, b.t);
    }
}
/* the first sentence, when another one follows: its end. Names have points too: "Super Mario Bros. 3", "Dr. Mario" */
static size_t title_end(const std::string &t)
{
    for (size_t i = 1; i + 1 < t.size(); i++) {
        if (!strchr(".!?", t[i]) || t[i + 1] != ' ') continue;
        const size_t next = t.find_first_not_of(' ', i + 1), word = t.rfind(' ', i) == std::string::npos ? 0 : t.rfind(' ', i) + 1;
        if (next == std::string::npos) break;
        const std::string last = t.substr(word, i - word);
        bool name = false;
        for (const char *n : { "Dr", "Mr", "Mrs", "St", "Jr", "vs", "Vs", "Bros", "No", "Capcom" }) name |= last == n;
        if (!name && (isupper((unsigned char)t[next]) || t[next] == '{')) return i + 1;
    }
    return t.size();
}
Mark mark_of(const std::string &text)
{
    std::string t = " ";
    for (unsigned char ch : text) t += (char)tolower(ch);
    auto has = [&](std::initializer_list<const char *> words) { for (const char *w : words) if (t.find(w) != std::string::npos) return true; return false; };
    auto begins = [&](std::initializer_list<const char *> words) { for (const char *w : words) if (!t.compare(1, strlen(w), w)) return true; return false; };
    if (begins({ "nothing" })) return Mark::SAY;
    if (has({ "could not", "did not", " cannot", "no answer", " error", " failed", "not enough", "still needs", " is not ", "not tested", "no longer", "no match", "in use", "not ready", "invalid", "stopped", "expired",
              "strict router", " needs ", "have no ", " no name", "ended" })) return Mark::BAD;
    if (begins({ "getting", "checking", "looking", "starting", "adding", "making", "asking", "waiting", "trying", "preparing", "one moment", "still looking", "opening", "rewinding" }) ||
        has({ "making your", " is starting", "waiting to get ready", " is being " })) return Mark::BUSY;
    if (has({ "copied", " saved", " added", "loaded", "restored", " done", "folder set", "match is on", "continued", "match starts", " queued", " is ready", " are ready", "are set", "reply code taken", "point set", "prepared already" })) return Mark::GOOD;
    return Mark::SAY;
}
Uint32 note_ms(const std::string &text) { return std::clamp<Uint32>(2200 + 45 * (Uint32)text.size(), 3000, 12000); }

static bool g_light = false;
static void mark(ImDrawList *dl, ImVec2 m, float r, Mark kind)
{
    const ImU32 col = kind == Mark::GOOD ? SUCCESS : kind == Mark::BAD ? WARN : kind == Mark::BUSY ? SUCCESS : TEXT;
    auto faint = [&](int a) { return (col & ~IM_COL32_A_MASK) | (ImU32)a << IM_COL32_A_SHIFT; };
    const float line = std::max(1.6f, .17f * r);
    if (kind == Mark::BUSY) {                  /* a ring, and a third of it goes round */
        const float turn = (float)(SDL_GetTicks() % 900) / 900 * 6.2831853f;
        dl->AddCircle(m, .74f * r, faint(56), 36, line);
        dl->PathArcTo(m, .74f * r, turn, turn + 2.1f, 20);
        dl->PathStroke(col, 0, line);
        return;
    }
    dl->AddCircleFilled(m, r, faint(38), 36);
    if (kind == Mark::GOOD) {
        const ImVec2 p[3] = { { m.x - .42f * r, m.y + .02f * r }, { m.x - .1f * r, m.y + .34f * r }, { m.x + .44f * r, m.y - .32f * r } };
        dl->AddPolyline(p, 3, col, 0, 1.15f * line);
        return;
    }
    const float up = kind == Mark::BAD ? 1.f : -1.f, half = .6f * line;     /* "!", and "i": the same the other way up */
    dl->AddRectFilled(ImVec2(m.x - half, m.y - (up > 0 ? .52f : .14f) * r), ImVec2(m.x + half, m.y + (up > 0 ? .14f : .52f) * r), col, half);
    dl->AddCircleFilled(ImVec2(m.x, m.y + up * .42f * r), .72f * line, col, 12);
}
/* the card: from a to b. What is drawn from here on, and until fade(), comes and goes with it */
static void card(ImDrawList *dl, ImVec2 a, ImVec2 b, float s)
{
    glow(dl, ImVec2(a.x, a.y + 3 * s), ImVec2(b.x, b.y + 3 * s), g_light ? IM_COL32(18, 34, 26, 40) : IM_COL32(0, 0, 0, 120), 12 * s, 9 * s);
    dl->AddRectFilled(a, b, ((g_light ? FIELD : SURFACE) & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 248), 12 * s);
    dl->AddRect(a, b, LINE, 12 * s, 0, std::max(1.f, s));
}
static void fade(ImDrawList *dl, int from, float k)
{
    if (k >= 1) return;
    for (int i = from; i < dl->VtxBuffer.Size; i++) {
        ImU32 &c = dl->VtxBuffer[i].col;
        c = (c & ~IM_COL32_A_MASK) | (ImU32)((float)((c & IM_COL32_A_MASK) >> IM_COL32_A_SHIFT) * k + .5f) << IM_COL32_A_SHIFT;
    }
}
/* it slides in from below in 180 ms and goes in 220 */
static float here(Uint32 age, Uint32 left) { const float k = std::min({ 1.f, (float)age / 180, (float)left / 220 }); return 1 - (1 - k) * (1 - k); }

bool note(ImDrawList *dl, ImVec2 at, ImVec2 size, float s, const std::string &t, Uint32 age, Uint32 left)
{
    size_t cut = title_end(t);
    std::string head = t.substr(0, cut), more = cut < t.size() ? t.substr(t.find_first_not_of(' ', cut)) : "";
    if (!more.empty() && head.size() > 1 && head.back() == '.' && head[head.size() - 2] != '.') head.pop_back();
    const Mark kind = mark_of(t);
    const float f1 = 15.5f * s, f2 = 14 * s, step1 = 22 * s, step2 = 21 * s, r = 13 * s, in = 14 * s, gap = 12 * s, room = std::max(120 * s, std::min(size.x - 40 * s, 620 * s) - 2 * in - 2 * r - gap);
    std::vector<Bit> a, b;
    float w = flow(semibold(), f1, head, room, a);
    if (!more.empty()) w = std::max(w, flow(regular(), f2, more, room, b));
    const float n1 = a.empty() ? 0 : (float)a.back().line + 1, n2 = b.empty() ? 0 : (float)b.back().line + 1;
    const float text_height = n1 * step1 + (n2 ? n2 * step2 + 2 * s : 0), h = std::max(text_height, 2 * r) + 22 * s, k = here(age, left);
    const ImVec2 p(std::floor(at.x + (size.x - (w + 2 * in + 2 * r + gap + 4 * s)) / 2), std::floor(at.y + size.y - 28 * s - h + (1 - k) * 16 * s)), q(p.x + std::ceil(w + 2 * in + 2 * r + gap + 4 * s), p.y + std::ceil(h));
    const int from = dl->VtxBuffer.Size;
    card(dl, p, q, s);
    mark(dl, ImVec2(p.x + in + r, p.y + (n1 + n2 > 1 ? 11 * s + step1 / 2 + 2 * s : h / 2)), r, kind);
    const float x = p.x + in + 2 * r + gap, y = p.y + (h - text_height) / 2;
    flow_draw(dl, semibold(), f1, x, y + (step1 - text_h(semibold(), f1)) / 2, step1, TEXT, a);
    flow_draw(dl, regular(), f2, x, y + n1 * step1 + 2 * s + (step2 - text_h(regular(), f2)) / 2, step2, SECOND, b);
    fade(dl, from, k);
    return kind == Mark::BUSY || k < 1;
}


float tab_row_w(float size, const std::vector<std::string> &names, const std::string &previous, const std::string &next)
{
    const float k = size / 14;                 /* (all of it by the library's measures: 14 is its letters) */
    float w = pad_w(previous, 17 * k) + pad_w(next, 17 * k) + 14 * k + 16 * k * (float)(names.empty() ? 0 : names.size() - 1);
    for (auto &n : names) w += text_w(semibold(), size, n) + 10 * k;
    return w;
}
void tab_row(ImDrawList *dl, ImVec2 at, float width, float h, float size, const std::vector<std::string> &names, int shown, bool focused,
             const std::string &previous, const std::string &next, const std::function<bool(int, ImVec2, ImVec2)> &each)
{
    const float k = size / 14, cap = 17 * k, middle = at.y + (h - 3 * k) / 2, before = pad_w(previous, cap) + 7 * k, mark = text_w(semibold(), size, "...");
    std::vector<float> wide;
    for (auto &n : names) wide.push_back(text_w(semibold(), size, n) + 10 * k);
    const recomp::TabRow row = recomp::TabRow::Fit(wide, shown, width - before - pad_w(next, cap) - 7 * k, 16 * k, 8 * k, mark);
    float x = at.x + before;
    auto left_out = [&]() { text(dl, semibold(), size, x, middle - text_h(semibold(), size) / 2, SECOND, "..."); x += mark + row.gap; };
    pad(dl, previous, at.x, middle - cap / 2, cap);
    if (row.first > 0) left_out();
    for (int i = row.first; i < row.end; i++) {
        const ImVec2 a(x, at.y), b(x + wide[(size_t)i], at.y + h);
        const bool on = i == shown, hot = each(i, a, b);
        ImFont *f = on ? semibold() : regular();
        if (on && focused) dl->AddRectFilled(a, b, SURFACE_HI);
        text(dl, f, size, x + (wide[(size_t)i] - text_w(f, size, names[(size_t)i])) / 2, middle - text_h(f, size) / 2, on || hot ? TEXT : SECOND, names[(size_t)i]);
        if (on) dl->AddRectFilled(ImVec2(a.x, b.y - 3 * k), b, ACCENT);
        x = b.x + row.gap;
    }
    if (row.end < (int)names.size()) left_out();
    pad(dl, next, x - row.gap + 7 * k, middle - cap / 2, cap);
}

bool over(ImVec2 a, ImVec2 b)
{
    ImVec2 m = ImGui::GetIO().MousePos;
    return m.x >= a.x && m.x < b.x && m.y >= a.y && m.y < b.y;
}
bool clicked(ImVec2 a, ImVec2 b) { return ImGui::GetIO().MouseClicked[0] && over(a, b); }

ImU32 BG, BG_TOP, BAR, SURFACE, SURFACE_HI, TEXT, SECOND, THIRD, LINE, CONTROL, CONTROL_HOVER, CONTROL_ACTIVE,
      ACCENT, ACCENT_HOVER, ON_ACCENT, ACCENT_SOFT, HOT1, HOT2, DANGER, SUCCESS, WARN, ROW_LINE, FIELD, DISABLED;
bool light_theme() { return g_light; }
void set_theme(bool light)
{
    g_light = light;
    /* the library's jade and red (gui.cpp, draw_shell), so that what is drawn over a game looks like the launcher */
    if (!light) {
        BG = BG_TOP = IM_COL32(14, 23, 19, 255); BAR = SURFACE = IM_COL32(21, 34, 28, 255);
        SURFACE_HI = CONTROL_HOVER = CONTROL_ACTIVE = IM_COL32(42, 61, 52, 255);
        TEXT = IM_COL32(226, 235, 230, 255); SECOND = THIRD = IM_COL32(180, 198, 188, 255);
        LINE = ROW_LINE = IM_COL32(55, 74, 65, 255); CONTROL = FIELD = IM_COL32(8, 16, 12, 255);
        ACCENT = HOT1 = HOT2 = IM_COL32(243, 51, 64, 255); ACCENT_HOVER = IM_COL32(255, 96, 104, 255);
        ON_ACCENT = IM_COL32(0, 0, 0, 255); DISABLED = IM_COL32(21, 34, 28, 255);
        DANGER = IM_COL32(255, 107, 122, 255); SUCCESS = IM_COL32(110, 231, 160, 255); WARN = IM_COL32(255, 200, 87, 255);
    } else {
        BG = BG_TOP = IM_COL32(218, 228, 222, 255); BAR = SURFACE = IM_COL32(201, 216, 207, 255);
        SURFACE_HI = CONTROL_HOVER = CONTROL_ACTIVE = IM_COL32(184, 205, 193, 255);
        TEXT = IM_COL32(18, 34, 26, 255); SECOND = THIRD = IM_COL32(55, 78, 65, 255);
        LINE = ROW_LINE = IM_COL32(153, 175, 163, 255); CONTROL = FIELD = IM_COL32(235, 242, 238, 255);
        ACCENT = HOT1 = HOT2 = IM_COL32(174, 19, 40, 255); ACCENT_HOVER = IM_COL32(144, 12, 33, 255);
        ON_ACCENT = IM_COL32(255, 255, 255, 255); DISABLED = IM_COL32(201, 216, 207, 255);
        DANGER = IM_COL32(204, 44, 66, 255); SUCCESS = IM_COL32(20, 146, 88, 255); WARN = IM_COL32(184, 112, 0, 255);
    }
    ACCENT_SOFT = IM_COL32(243, 51, 64, 32);
}
static const bool g_theme_ready = (set_theme(false), true);

void title_bar(SDL_Window *win)
{
#ifdef _WIN32
    using Set = HRESULT (WINAPI *)(HWND, DWORD, LPCVOID, DWORD);
    static const Set set = []() {
        const HMODULE m = LoadLibraryExA("dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return m ? reinterpret_cast<Set>(reinterpret_cast<void *>(GetProcAddress(m, "DwmSetWindowAttribute"))) : nullptr;
    }();
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!win || !set || !SDL_GetWindowWMInfo(win, &info)) return;
    const HWND h = info.info.win.window;
    const BOOL dark = !g_light;
    const COLORREF back = BG & 0xffffff, words = TEXT & 0xffffff, edge = SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN ? 0xfffffffe : LINE & 0xffffff;   /* (full screen: DWMWA_COLOR_NONE) */
      /* (ImU32 without its alpha is a COLORREF) */
    if (FAILED(set(h, 20, &dark, sizeof dark))) set(h, 19, &dark, sizeof dark);   /* DWMWA_USE_IMMERSIVE_DARK_MODE; 19 before Windows 10 2004 */
    set(h, 35, &back, sizeof back);          /* DWMWA_CAPTION_COLOR, _TEXT_COLOR, _BORDER_COLOR: Windows 11 */
    set(h, 36, &words, sizeof words);
    set(h, 34, &edge, sizeof edge);
#else
    (void)win;
#endif
}

void grad_rect(ImDrawList *dl, ImVec2 a, ImVec2 b, ImU32 c0, ImU32 c1, float rounding, ImDrawFlags corners, bool down)
{
    const int v0 = dl->VtxBuffer.Size;
    dl->AddRectFilled(a, b, c0, rounding, corners);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, a, down ? ImVec2(a.x, b.y) : ImVec2(b.x, a.y), c0, c1);
}
void glow(ImDrawList *dl, ImVec2 a, ImVec2 b, ImU32 col, float rounding, float spread)
{
    const int alpha = (int)((col >> IM_COL32_A_SHIFT) & 0xFF);
    for (int i = 4; i >= 1; i--) {
        float d = spread * i / 4;
        ImU32 c = (col & ~IM_COL32_A_MASK) | ((ImU32)(alpha / (i * 2 + 1)) << IM_COL32_A_SHIFT);
        dl->AddRectFilled(ImVec2(a.x - d, a.y - d), ImVec2(b.x + d, b.y + d), c, rounding + d);
    }
}

bool button(ImDrawList *dl, ImVec2 a, ImVec2 b, const std::string &label, ButtonKind kind, float s, bool enabled)
{
    bool hot = enabled && over(a, b);
    float h = b.y - a.y, size = (h >= 44 * s ? 16.0f : 14.0f) * s, r = 4 * s;
    ImU32 fg = TEXT;
    if (!enabled) {
        if (kind != GHOST) { dl->AddRectFilled(a, b, DISABLED, r); dl->AddRect(a, b, LINE, r, 0, 1.0f); }
        fg = THIRD;
    } else if (kind == PRIMARY) {
        dl->AddRectFilled(a, b, hot ? ACCENT_HOVER : ACCENT, r);
        fg = ON_ACCENT;
    } else if (kind == SECONDARY) {
        grad_rect(dl, a, b, hot ? CONTROL_ACTIVE : CONTROL_HOVER, hot ? CONTROL_HOVER : CONTROL, r, 0, true);
        dl->AddRect(a, b, hot ? ACCENT : LINE, r, 0, 1.2f * s);
    } else {
        if (hot) dl->AddRectFilled(a, b, CONTROL, r);
        fg = hot ? TEXT : SECOND;
    }
    ImFont *f = semibold();
    std::string t = label.find('{') == std::string::npos ? fit_end(f, size, label, b.x - a.x - 16 * s) : label;
    keys(dl, f, size, a.x + (b.x - a.x - keys_w(f, size, t)) / 2, a.y + (h - text_h(f, size)) / 2, fg, t);
    return hot && ImGui::GetIO().MouseClicked[0];
}

bool pill(ImDrawList *dl, ImVec2 a, float h, const std::string &label, bool active, float s, float *w)
{
    ImFont *f = active ? semibold() : regular();
    float size = 13.5f * s, tw = text_w(f, size, label), pw = tw + 28 * s;
    ImVec2 b(a.x + pw, a.y + h);
    bool hot = over(a, b);
    if (active) grad_rect(dl, a, b, HOT1, HOT2, h / 2);
    else {
        if (hot) dl->AddRectFilled(a, b, CONTROL, h / 2);
        dl->AddRect(a, b, hot ? ACCENT : LINE, h / 2, 0, 1.2f * s);
    }
    text(dl, f, size, a.x + 14 * s, a.y + (h - text_h(f, size)) / 2, active ? ON_ACCENT : hot ? TEXT : SECOND, label);
    if (w) *w = pw;
    return hot && ImGui::GetIO().MouseClicked[0];
}

void star(ImDrawList *dl, ImVec2 c, float r, ImU32 col)
{
    ImVec2 p[10];
    for (int i = 0; i < 10; i++) {
        float ang = -1.5707963f + i * 0.6283185f, rr = i % 2 ? r * 0.42f : r;
        p[i] = ImVec2(c.x + std::cos(ang) * rr, c.y + std::sin(ang) * rr);
    }
    dl->AddConcavePolyFilled(p, 10, col);
}

#ifdef _WIN32
static std::wstring wide(const char *utf8)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    std::wstring w((size_t)std::max(n, 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, &w[0], n);
    return w;
}

SDL_Surface *picture_load(const char *path)
{
    size_t n = strlen(path);
    if (n > 4 && !strcasecmp(path + n - 4, ".bmp")) return SDL_LoadBMP(path);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);   /* again on the same thread is fine */
    IWICImagingFactory *factory = nullptr;
    IWICBitmapDecoder *decoder = nullptr;
    IWICBitmapFrameDecode *frame = nullptr;
    IWICFormatConverter *conv = nullptr;
    SDL_Surface *out = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, (void **)&factory)) &&
        SUCCEEDED(factory->CreateDecoderFromFilename(wide(path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(factory->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        UINT w = 0, h = 0;
        conv->GetSize(&w, &h);
        if (w && h && w <= 8192 && h <= 8192 &&
            (out = SDL_CreateRGBSurfaceWithFormat(0, (int)w, (int)h, 32, SDL_PIXELFORMAT_ARGB8888)) &&
            FAILED(conv->CopyPixels(nullptr, (UINT)out->pitch, (UINT)out->pitch * h, (BYTE *)out->pixels))) {
            SDL_FreeSurface(out);
            out = nullptr;
        }
    }
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    return out;
}

bool pick_folder_native(void *owner, std::string &folder)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IFileOpenDialog *d = nullptr;
    bool ok = false;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, (void **)&d))) return false;
    DWORD opt = 0;
    d->GetOptions(&opt);
    d->SetOptions(opt | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    d->SetTitle(L"Choose the folder your games are in");
    if (SUCCEEDED(d->Show((HWND)owner))) {
        IShellItem *item = nullptr;
        if (SUCCEEDED(d->GetResult(&item))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                int n = WideCharToMultiByte(CP_UTF8, 0, p, -1, nullptr, 0, nullptr, nullptr);
                std::string s((size_t)std::max(n, 1), '\0');
                WideCharToMultiByte(CP_UTF8, 0, p, -1, &s[0], n, nullptr, nullptr);
                s.resize(strlen(s.c_str()));
                for (auto &c : s) if (c == '\\') c = '/';
                while (s.size() > 3 && s.back() == '/') s.pop_back();
                folder = s;
                ok = !s.empty();
                CoTaskMemFree(p);
            }
            item->Release();
        }
    }
    d->Release();
    return ok;
}

static std::string path_of(IShellItem *item)
{
    PWSTR p = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) || !p) return "";
    std::string s((size_t)std::max(WideCharToMultiByte(CP_UTF8, 0, p, -1, nullptr, 0, nullptr, nullptr), 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, p, -1, &s[0], (int)s.size(), nullptr, nullptr);
    CoTaskMemFree(p);
    s.resize(strlen(s.c_str()));
    for (auto &c : s) if (c == '\\') c = '/';
    while (s.size() > 3 && s.back() == '/') s.pop_back();
    return s;
}
/* "Add the whole folder" in the window for game files: the folders that are marked there, or else the one that is open */
struct FolderButton : IFileDialogEvents, IFileDialogControlEvents {
    std::vector<std::string> folders;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
    {
        *out = id == IID_IFileDialogControlEvents ? (void *)static_cast<IFileDialogControlEvents *>(this)
             : id == IID_IFileDialogEvents || id == IID_IUnknown ? (void *)static_cast<IFileDialogEvents *>(this) : nullptr;
        return *out ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }   /* (it lives on the stack, longer than the window) */
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE OnFileOk(IFileDialog *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnFolderChanging(IFileDialog *, IShellItem *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnFolderChange(IFileDialog *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnSelectionChange(IFileDialog *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnShareViolation(IFileDialog *, IShellItem *, FDE_SHAREVIOLATION_RESPONSE *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnTypeChange(IFileDialog *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnOverwrite(IFileDialog *, IShellItem *, FDE_OVERWRITE_RESPONSE *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnItemSelected(IFileDialogCustomize *, DWORD, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnCheckButtonToggled(IFileDialogCustomize *, DWORD, BOOL) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnControlActivating(IFileDialogCustomize *, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnButtonClicked(IFileDialogCustomize *c, DWORD) override
    {
        IFileOpenDialog *d = nullptr;
        if (FAILED(c->QueryInterface(IID_IFileOpenDialog, (void **)&d))) return S_OK;
        auto take = [this](IShellItem *item) {
            SFGAOF is = 0;
            if (FAILED(item->GetAttributes(SFGAO_FOLDER | SFGAO_STREAM | SFGAO_FILESYSTEM, &is))) return;   /* (a ZIP is a folder with a stream) */
            if ((is & SFGAO_FOLDER) && (is & SFGAO_FILESYSTEM) && !(is & SFGAO_STREAM)) if (auto p = path_of(item); !p.empty()) folders.push_back(p);
        };
        IShellItemArray *marked = nullptr;
        if (SUCCEEDED(d->GetSelectedItems(&marked)) && marked) {
            DWORD n = 0;
            marked->GetCount(&n);
            for (DWORD i = 0; i < n; i++) { IShellItem *item = nullptr; if (SUCCEEDED(marked->GetItemAt(i, &item))) { take(item); item->Release(); } }
            marked->Release();
        }
        IShellItem *open = nullptr;
        if (folders.empty() && SUCCEEDED(d->GetFolder(&open)) && open) { take(open); open->Release(); }
        if (!folders.empty()) d->Close(S_OK);
        d->Release();
        return S_OK;
    }
};

std::vector<std::pair<std::string, std::string>> usual_folders(bool pictures)
{
    std::vector<std::pair<std::string, std::string>> all;
    const std::pair<const char *, const KNOWNFOLDERID *> known[] = { { "Downloads", &FOLDERID_Downloads }, { "Desktop", &FOLDERID_Desktop }, { "Documents", &FOLDERID_Documents }, { "Pictures", &FOLDERID_Pictures } };
    for (const auto &k : known) {
        wchar_t *at = nullptr;
        if ((pictures || k.second != &FOLDERID_Pictures) && SUCCEEDED(SHGetKnownFolderPath(*k.second, 0, nullptr, &at)) && at) {
            char path[1024];
            if (WideCharToMultiByte(CP_UTF8, 0, at, -1, path, sizeof path, nullptr, nullptr) > 0) {
                for (char *c = path; *c; c++) if (*c == '\\') *c = '/';
                all.push_back({ k.first, path });
            }
        }
        CoTaskMemFree(at);
    }
    return all;
}
bool pick_files_native(void *owner, const std::string &title, int which, std::vector<std::string> &files)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IFileOpenDialog *d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, (void **)&d))) return false;
    DWORD opt = 0;
    d->GetOptions(&opt);
    d->SetOptions(opt | (which == 3 ? 0 : FOS_ALLOWMULTISELECT) | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
    std::wstring wt((size_t)MultiByteToWideChar(CP_UTF8, 0, title.c_str(), -1, nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, title.c_str(), -1, &wt[0], (int)wt.size());
    d->SetTitle(wt.c_str());
    static const std::wstring kinds = []() {
        std::wstring k;
        for (const auto &x : file_endings(0)) k += (k.empty() ? L"*." : L";*.") + std::wstring(x.begin(), x.end());
        return k;
    }();
    static const COMDLG_FILTERSPEC games[] = { { L"Games", kinds.c_str() }, { L"All files", L"*.*" } },
                                   sets[] = { { L"ROM sets (.zip)", L"*.zip" }, { L"All files", L"*.*" } },
                                   programs[] = { { L"Game programs (.exe)", L"*.exe" }, { L"All files", L"*.*" } };
    static const COMDLG_FILTERSPEC images[] = { { L"Profile pictures (PNG, JPEG)", L"*.png;*.jpg;*.jpeg" } };
    if (which == 3) d->SetFileTypes(1, images);
    else d->SetFileTypes(2, which == 1 ? sets : which == 2 ? programs : games);
    FolderButton whole;
    DWORD told = 0;
    if (IFileDialogCustomize *more = nullptr; which == 0 && SUCCEEDED(d->QueryInterface(IID_IFileDialogCustomize, (void **)&more))) {
        more->AddPushButton(1, L"Add the whole folder");
        more->MakeProminent(1);
        more->Release();
        d->Advise(&whole, &told);
    }
    const HRESULT shown = d->Show((HWND)owner);
    if (told) d->Unadvise(told);
    if (!whole.folders.empty()) files = whole.folders;
    else if (SUCCEEDED(shown)) {
        IShellItemArray *items = nullptr;
        if (SUCCEEDED(d->GetResults(&items))) {
            DWORD n = 0;
            items->GetCount(&n);
            for (DWORD i = 0; i < n; i++) {
                IShellItem *item = nullptr;
                if (FAILED(items->GetItemAt(i, &item))) continue;
                if (auto s = path_of(item); !s.empty()) files.push_back(s);
                item->Release();
            }
            items->Release();
        }
    }
    d->Release();
    return !files.empty();
}
#else
SDL_Surface *picture_load(const char *path)
{
    size_t n = strlen(path);
    return n > 4 && !strcasecmp(path + n - 4, ".bmp") ? SDL_LoadBMP(path) : nullptr;
}
std::vector<std::pair<std::string, std::string>> usual_folders(bool pictures)
{
    std::vector<std::pair<std::string, std::string>> all;
    if (const char *home = getenv("HOME"); home && *home) {
        for (const char *name : { "Downloads", "Desktop", "Documents", "Pictures" })
            if (pictures || strcmp(name, "Pictures")) all.push_back({ name, std::string(home) + "/" + name });
        all.push_back({ "Home folder", home });
    }
    return all;
}
bool pick_folder_native(void *, std::string &) { return false; }
bool pick_files_native(void *, const std::string &, int, std::vector<std::string> &) { return false; }
#endif

const std::vector<std::string> &file_endings(int which)
{
    static const auto words = [](const std::string &text) {
        std::vector<std::string> out;
        std::istringstream in(text);
        for (std::string w; in >> w;) out.push_back(w);
        return out;
    };
    static const std::vector<std::string> games = words([]() {
        std::string k = "zip neo chd cue iso exe 7z rar rvz wbfs gcm wia ciso dol pbp cso z64 n64 v64 nds";
        for (const auto &m : ag::machines::all) k += std::string(" ") + m.endings;
        return k;
    }()), sets = { "zip" }, programs = { "exe" }, images = { "png", "jpg", "jpeg" };
    return which == 1 ? sets : which == 2 ? programs : which == 3 ? images : games;
}

int fetch_png(const char *url, const char *file)
{
#ifdef _WIN32
    const std::string part = std::string(file) + ".part";
    HRESULT hr = URLDownloadToFileA(nullptr, url, part.c_str(), 0, nullptr);
    if (FAILED(hr)) { remove(part.c_str()); return hr == (HRESULT)0x800C0006L ? 0 : -1; }
    unsigned char m[8] = {};
    if (FILE *f = fopen(part.c_str(), "rb")) { if (fread(m, 1, 8, f) != 8) m[0] = 0; fclose(f); }
    if (memcmp(m, "\x89PNG\r\n\x1a\n", 8)) { remove(part.c_str()); return 0; }
    remove(file);
    return rename(part.c_str(), file) == 0 ? 1 : -1;
#else
    (void)url; (void)file;
    return -1;
#endif
}

} // namespace arcade
