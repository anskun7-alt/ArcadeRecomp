// SPDX-License-Identifier: GPL-3.0-only
// PSP games (ArcadeRecomp): see ag_psp.h
#include "ag_psp.h"
#include "ag_padlink.h"
#include "ag_pads.h"
#include "ag_paths.h"
#include "miniz.h"
#include "platform.h"
#include <SDL.h>
#include <libchdr/chd.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

namespace ag::psp {
namespace fs = std::filesystem;
static std::string saves() { return engines::saves("psp"); }
static bool there(const std::string &p) { std::error_code x; return fs::exists(fs::u8path(p), x); }
static std::string text_of(const std::string &file) { std::ifstream f(fs::u8path(file), std::ios::binary); return { std::istreambuf_iterator<char>(f), {} }; }
static bool write(const std::string &file, const std::string &text)
{
    if (there(file) && text_of(file) == text) return true;
    std::error_code x;
    fs::create_directories(fs::u8path(file).parent_path(), x);
    return !!(std::ofstream(fs::u8path(file), std::ios::binary) << text);
}

/* ---- what a file is ---- */
static uint32_t get32(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
/* the sectors (2048 bytes) of a disc image: as it is, packed as .cso, or a .chd */
struct Image {
    std::ifstream f;
    chd_file *chd = nullptr;
    std::vector<uint8_t> hunk;
    uint32_t have = ~0u, unit = 0;
    uint32_t block = 0, shift = 0;       /* .cso */
    uint64_t size = 0;

    explicit Image(const std::string &file)
    {
        f.open(fs::u8path(file), std::ios::binary);
        uint8_t h[24] = {};
        if (!f.read((char *)h, sizeof h)) return;
        if (!memcmp(h, "MComprHD", 8)) {
            f.close();
            if (chd_open(file.c_str(), CHD_OPEN_READ, nullptr, &chd) != CHDERR_NONE) { chd = nullptr; return; }
            const chd_header *c = chd_get_header(chd);
            if (c && c->unitbytes >= 2048 && c->hunkbytes >= c->unitbytes && c->hunkbytes % c->unitbytes == 0) { unit = c->unitbytes; hunk.resize(c->hunkbytes); }
        } else if (!memcmp(h, "CISO", 4)) {
            size = get32(h + 8) | (uint64_t)get32(h + 12) << 32;
            block = get32(h + 16);
            shift = h[21];
            if (h[20] > 1 || block < 2048 || block > 1u << 20 || (block & (block - 1)) || shift > 20 || !size || size > 1ull << 34) block = size = 0;   /* (another machine's file with the same first letters) */
            hunk.resize(block);
        }
    }
    ~Image() { if (chd) chd_close(chd); }
    bool sector(uint32_t n, uint8_t *to)
    {
        if (chd) {
            if (hunk.empty()) return false;
            const uint32_t per = (uint32_t)hunk.size() / unit, one = n / per;
            if (one != have) { if (chd_read(chd, one, hunk.data()) != CHDERR_NONE) return false; have = one; }
            memcpy(to, hunk.data() + (size_t)(n % per) * unit, 2048);
            return true;
        }
        f.clear();
        if (!block) return size == 0 && f.seekg((std::streamoff)n * 2048) && f.read((char *)to, 2048);
        const uint64_t at = (uint64_t)n * 2048;
        const uint32_t one = (uint32_t)(at / block);
        if (at >= size) return false;
        if (one != have) {
            uint8_t e[8];
            if (!f.seekg(24 + (std::streamoff)one * 4) || !f.read((char *)e, 8)) return false;
            const uint64_t from = (uint64_t)(get32(e) & 0x7FFFFFFF) << shift, to_ = (uint64_t)(get32(e + 4) & 0x7FFFFFFF) << shift;
            if (to_ <= from || to_ - from > block + (1u << shift) + 64) return false;
            std::vector<uint8_t> in((size_t)(to_ - from));
            if (!f.seekg((std::streamoff)from) || !f.read((char *)in.data(), (std::streamsize)in.size())) return false;
            have = ~0u;
            if (get32(e) >> 31) memcpy(hunk.data(), in.data(), std::min<size_t>(in.size(), block));
            else if (tinfl_decompress_mem_to_mem(hunk.data(), block, in.data(), in.size(), 0) == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) return false;
            have = one;
        }
        memcpy(to, hunk.data() + at % block, 2048);
        return true;
    }
    std::string bytes(uint32_t from, uint32_t many)
    {
        std::string r;
        uint8_t b[2048];
        for (; r.size() < many; from++) { if (!sector(from, b)) return ""; r.append((const char *)b, std::min<size_t>(2048, many - r.size())); }
        return r;
    }
    /* a file of the disc by its path; "" when it is not there, or larger than `most` */
    std::string file(const std::string &path, uint32_t most)
    {
        uint8_t b[2048];
        if (!sector(16, b) || memcmp(b, "\1CD001", 6)) return "";
        uint32_t at = get32(b + 158), many = get32(b + 166);
        for (size_t i = 0; i <= path.size();) {
            const size_t e = std::min(path.find('/', i), path.size());
            const std::string name = path.substr(i, e - i), dir = bytes(at, std::min(many, 65536u));
            const bool last = e == path.size();
            bool found = false;
            for (size_t s = 0; !found && s < dir.size(); s += 2048) for (size_t r = s; r + 33 < s + 2048 && r + 33 < dir.size();) {
                const auto *d = (const uint8_t *)dir.data() + r;
                if (d[0] < 34 || r + d[0] > dir.size()) break;
                std::string n((const char *)d + 33, std::min<size_t>(d[32], d[0] - 33u));
                n = n.substr(0, n.find(';'));
                for (auto &c : n) c = (char)toupper((unsigned char)c);
                if (n == name && !(d[25] & 2) == last) { at = get32(d + 2); many = get32(d + 10); found = true; break; }
                r += d[0];
            }
            if (!found) return "";
            if (last) return many <= most ? bytes(at, many) : "";
            i = e + 1;
        }
        return "";
    }
};
/* the words of a PARAM.SFO */
static std::map<std::string, std::string> words(const std::string &s)
{
    std::map<std::string, std::string> r;
    const auto *b = (const uint8_t *)s.data();
    if (s.size() < 20 || memcmp(b, "\0PSF", 4)) return r;
    const uint32_t names = get32(b + 8), values = get32(b + 12), n = std::min(get32(b + 16), 200u);
    for (uint32_t i = 0; i < n && 20 + i * 16 + 16 <= s.size(); i++) {
        const uint8_t *e = b + 20 + i * 16;
        const uint64_t name = (uint64_t)names + (e[0] | e[1] << 8), value = (uint64_t)values + get32(e + 12);
        const uint32_t kind = e[2] | e[3] << 8, size = get32(e + 4);
        if (name >= s.size() || value + size > s.size() || kind == 0x0404) continue;
        const std::string v = s.substr((size_t)value, size);
        r[std::string(s.c_str() + name)] = v.substr(0, v.find('\0'));
    }
    return r;
}
/* a title as the launcher shows it: one line, without the small marks. "": letters the launcher's font has not */
static std::string clean(const std::string &s)
{
    std::string r;
    for (size_t i = 0; i < s.size();) {
        const auto c = (unsigned char)s[i];
        const size_t n = c < 0x80 ? 1 : c >> 5 == 6 ? 2 : c >> 4 == 14 ? 3 : 4;
        const std::string one = s.substr(i, n);
        i += n;
        if (one == "\xE2\x84\xA2" || one == "\xC2\xAE" || one == "\xC2\xA9") continue;   /* TM, (R), (C) */
        if (one == "\xE2\x80\x99" || one == "\xE2\x80\x98") { r += '\''; continue; }
        if (one == "\xE2\x80\x93" || one == "\xE2\x80\x94") { r += '-'; continue; }
        if (n > 2 || (n == 2 && c > 0xC9)) return "";
        if (n == 1 && (c <= ' ' || c == 127)) { if (!r.empty() && r.back() != ' ') r += ' '; } else r += one;
    }
    while (!r.empty() && r.back() == ' ') r.pop_back();
    return r;
}
static std::string picture_file(const std::string &set) { return saves() + "/pictures/" + set; }
bool game(const std::string &file, engines::Match &m)
{
    const fs::path p = fs::u8path(file);
    std::string x = p.extension().u8string();
    for (auto &c : x) c = (char)tolower((unsigned char)c);
    std::map<std::string, std::string> say;
    std::function<std::string(const char *)> part;
    Image disc(x == ".pbp" ? "" : file);
    std::string pbp;
    if (x == ".pbp") {   /* 8 places: the description, pictures, the program, and its data */
        std::ifstream f(p, std::ios::binary);
        uint8_t h[40] = {};
        std::string name = p.filename().u8string();
        for (auto &c : name) c = (char)toupper((unsigned char)c);
        if (name == "PBOOT.PBP" || !f.read((char *)h, sizeof h) || memcmp(h, "\0PBP", 4)) return false;   /* (PBOOT: only a newer part of a game) */
        std::error_code e;
        const uint64_t size = fs::file_size(p, e);
        auto piece = [p, size, h](int i, uint64_t most) {
            uint32_t at[9];
            for (int k = 0; k < 8; k++) at[k] = get32(h + 8 + k * 4);
            const uint64_t end = i < 7 ? at[i + 1] : size;
            std::string r;
            if (end <= at[i] || end > size) return r;
            r.resize((size_t)std::min<uint64_t>(end - at[i], most));
            std::ifstream g(p, std::ios::binary);
            if (!g.seekg(at[i]) || !g.read(r.data(), (std::streamsize)r.size())) r.clear();
            return r;
        };
        const std::string data = piece(7, 16);
        if (data.rfind("PSISOIMG", 0) == 0 || data.rfind("PSTITLEIMG", 0) == 0) return false;   /* PlayStation */
        say = words(piece(0, 65536));
        if (piece(6, 16).empty() || say.empty()) return false;
        part = [piece](const char *n) { return piece(!strcmp(n, "PIC1.PNG") ? 4 : 1, 4 << 20); };
    } else if (x == ".iso" || x == ".cso" || x == ".chd") {
        say = words(disc.file("PSP_GAME/PARAM.SFO", 65536));
        part = [&disc](const char *n) { return disc.file(std::string("PSP_GAME/") + n, 4 << 20); };
    }
    if (say.empty()) return false;
    m = {};
    m.engine = "psp";
    m.title = clean(say["TITLE"]);
    if (m.title.empty()) { m.title = p.stem().u8string(); std::replace(m.title.begin(), m.title.end(), '_', ' '); }
    const std::string number = say["DISC_ID"];
    const bool official = number.size() == 9 && (x != ".pbp" || (say["CATEGORY"] != "MG" && number != "UCJS10041"));   /* (programs players made have no number of their own) */
    if (official) m.set = number;
    else { m.set = "own-"; for (const char c : m.title) if (isalnum((unsigned char)c)) m.set += c; }
    for (auto &c : m.set) c = (char)tolower((unsigned char)c);
    if (!std::all_of(m.set.begin(), m.set.end(), [](unsigned char c) { return isalnum(c) || c == '-'; })) return false;
    m.players = 1;
    if (const std::string to = picture_file(m.set) + ".png"; !there(to))
        for (const char *n : { "PIC1.PNG", "ICON0.PNG" }) if (const std::string png = part(n); png.size() > 64 && !memcmp(png.data(), "\x89PNG", 4)) { write(to, png); break; }
    return true;
}

/* ---- what is remembered of a game ---- */
static std::string about(const std::string &set) { return saves() + "/games/" + set + ".txt"; }
int players(const std::string &set)
{
    const std::string t = text_of(about(set));
    return t.rfind("players=", 0) == 0 ? std::clamp(atoi(t.c_str() + 8), 1, 4) : 1;
}
void set_players(const std::string &set, int many) { write(about(set), "players=" + std::to_string(many)); }
static std::string state_file(const std::string &set) { return saves() + "/kept/" + set + ".ppst"; }
bool kept(const std::string &set) { return players(set) == 1 && there(state_file(set)); }
std::string picture(const std::string &set)
{
    for (const char *x : { ".jpg", ".png" }) if (there(picture_file(set) + x)) return picture_file(set) + x;   /* (where it was closed; the game's own) */
    return "";
}

#ifdef _WIN32
/* ---- PPSSPP's settings ---- the file stays the player's: only these lines are changed. always: at each start */
struct Setting { const char *section, *name; std::string value; bool always = true; };
static std::string setting(const std::string &text, const std::string &section, const std::string &name)
{
    std::string in, line;
    for (const char c : text + "\n") {
        if (c == '\r') continue;
        if (c != '\n') { line += c; continue; }
        if (!line.empty() && line[0] == '[') in = line.substr(1, line.find(']') - 1);
        else if (const size_t e = line.find('='); in == section && e != std::string::npos && line.substr(0, line.find_last_not_of(" \t", e - 1) + 1) == name) {
            const size_t v = line.find_first_not_of(" \t", e + 1);
            return v == std::string::npos ? "" : line.substr(v);
        }
        line.clear();
    }
    return "";
}
static std::string settled(const std::string &text, const std::vector<Setting> &all)
{
    std::vector<std::string> lines(1);
    for (const char c : text) { if (c == '\n') lines.emplace_back(); else if (c != '\r') lines.back() += c; }
    if (lines.back().empty()) lines.pop_back();
    for (const auto &s : all) {
        const std::string head = std::string("[") + s.section + "]", now = std::string(s.name) + " = " + s.value;
        size_t at = 0;
        while (at < lines.size() && lines[at].find(head) == std::string::npos) at++;
        if (at == lines.size()) { lines.push_back(head); lines.push_back(now); continue; }
        size_t i = at + 1;
        for (; i < lines.size() && (lines[i].empty() || lines[i][0] != '['); i++) {
            const size_t e = lines[i].find('=');
            if (e == std::string::npos || !e || lines[i].substr(0, lines[i].find_last_not_of(" \t", e - 1) + 1) != s.name) continue;
            if (s.always) lines[i] = now;
            break;
        }
        if (i == lines.size() || (!lines[i].empty() && lines[i][0] == '[')) lines.insert(lines.begin() + (std::ptrdiff_t)at + 1, now);
    }
    std::string r;
    for (const auto &l : lines) r += l + "\n";
    return r;
}
/* PPSSPP's own menu in the launcher's dark colours (arcade_look.cpp, set_theme): a theme of ours among its own ones. Chosen
   once, when it comes there: another one the player chooses afterwards stays */
static const char theme[] =
    "[Arcade Games]\nName = \"Arcade Games\"\n"
    "ItemStyleFg = \"#E2EBE6FF\"\nItemStyleBg = \"#15221CE0\"\nItemFocusedStyleFg = \"#FFFFFFFF\"\nItemFocusedStyleBg = \"#F33340FF\"\n"
    "ItemDownStyleFg = \"#FFFFFFFF\"\nItemDownStyleBg = \"#FF6068FF\"\nItemDisabledStyleFg = \"#B4C6BC80\"\nItemDisabledStyleBg = \"#15221C80\"\n"
    "HeaderStyleFg = \"#E2EBE6FF\"\nHeaderStyleBg = \"#00000000\"\nCollapsibleHeaderStyleFg = \"#E2EBE6FF\"\nCollapsibleHeaderStyleBg = \"#15221CC0\"\n"
    "InfoStyleFg = \"#E2EBE6FF\"\nInfoStyleBg = \"#00000000\"\nTooltipStyleFg = \"#E2EBE6FF\"\nTooltipStyleBg = \"#2A3D34F0\"\n"
    "PopupStyleFg = \"#E2EBE6FF\"\nPopupStyleBg = \"#0E1713FF\"\nPopupTitleStyleFg = \"#E2EBE6FF\"\nPopupTitleStyleBg = \"#15221CFF\"\n"
    "PopupSliderColor = \"#E2EBE6FF\"\nPopupSliderFocusedColor = \"#F33340FF\"\nBackgroundColor = \"#0E1713FF\"\nScrollbarColor = \"#374A41FF\"\n";
static std::string stick(int player) { return saves() + "/player" + std::to_string(player + 1); }
/* PPSSPP's numbers: device 20 is the controller of pad_link.c, 1 the keyboard (Esc and F1 the menu, F5 and F9 save and load).
   plain: the library could not be put in its place, PPSSPP reads the keys itself */
static std::string controls(bool plain)
{
    static const struct { const char *name, *pad, *key; } all[] = {
        { "Up", "20-19", "1-19" }, { "Down", "20-20", "1-20" }, { "Left", "20-21", "1-21" }, { "Right", "20-22", "1-22" },
        { "Cross", "20-96", "1-29" }, { "Circle", "20-97", "1-47" }, { "Square", "20-99", "1-54" }, { "Triangle", "20-100", "1-52" },
        { "L", "20-102", "1-32" }, { "R", "20-103", "1-31" }, { "Start", "20-108", "1-8" }, { "Select", "20-109", "1-12" },
        { "An.Up", "20-4002", "1-37" }, { "An.Down", "20-4003", "1-39" }, { "An.Left", "20-4001", "1-38" }, { "An.Right", "20-4000", "1-40" },
        { "Pause", "1-131,1-111,20-3", "" }, { "Save State", "1-135", "" }, { "Load State", "1-139", "" } };
    std::string s = "[ControlMapping]\n";
    for (const auto &c : all) s += std::string(c.name) + " = " + c.pad + (plain && *c.key ? std::string(",") + c.key : "") + "\n";
    return s;
}
static void own_controls(const std::string &file, bool plain)   /* (changed in PPSSPP's own menu, they stay as they are) */
{
    const std::string last = file + ".arcade-games", now = text_of(file);
    auto lines = [](const std::string &t) {
        std::vector<std::string> r(1);
        for (const char c : t) { if (c == '\n') r.emplace_back(); else if (c > ' ') r.back() += c; }
        r.erase(std::remove_if(r.begin(), r.end(), [](const std::string &l) { return l.find('=') == std::string::npos || l.back() == '='; }), r.end());
        std::sort(r.begin(), r.end());
        return r;
    };
    if (!now.empty() && lines(now) != lines(text_of(last))) { printf("PPSSPP's controls are as the player set them in PPSSPP.\n"); return; }
    write(file, controls(plain));
    write(last, controls(plain));
}

/* ---- the windows ---- */
constexpr int kKeepSlot = 5;                                 /* PPSSPP's sixth place for a state, used by the launcher only */
constexpr UINT kSlot = 45000, kSaveState = 40034, kPlaying = 0xB119;   /* (its menu's numbers; whether it plays or shows a menu) */
struct Window {
    plat_proc *p = nullptr;
    HANDLE map = nullptr;
    AgPadLink *pad = nullptr;
    std::atomic<HWND> at{ nullptr };
    std::wstring title;                              /* several PSPs: which player's window it is */
    std::atomic<bool> playing{ false }, over{ false };
    std::atomic<unsigned> press{ 0 };                /* buttons pressed for the player (pads::Button bits) */
    uint32_t shakes = 0;
    int code = 0;
    ~Window() { if (p) plat_free(p); if (pad) UnmapViewOfFile(pad); if (map) CloseHandle(map); }
};
struct Look { DWORD pid; const wchar_t *kind; HWND found; };
static BOOL CALLBACK look(HWND w, LPARAM l)
{
    Look &k = *(Look *)l;
    DWORD pid = 0;
    wchar_t kind[64] = L"";
    GetWindowThreadProcessId(w, &pid);
    if (pid != k.pid || !IsWindowVisible(w)) return TRUE;
    GetClassNameW(w, kind, 64);
    if (wcscmp(kind, k.kind)) return TRUE;
    k.found = w;
    return FALSE;
}
static HWND window_of(Window &w, const wchar_t *kind) { Look k = { plat_proc_id(w.p), kind, nullptr }; EnumWindows(look, (LPARAM)&k); return k.found; }
static void watch(Window &w)
{
    if (!w.at) w.at = window_of(w, L"PPSSPPWnd");
    if (wchar_t now[256] = L""; w.at && !w.title.empty() && GetWindowTextW(w.at, now, 256) >= 0 && w.title != now) SetWindowTextW(w.at, w.title.c_str());
    DWORD_PTR r = 0;
    w.playing = w.at && SendMessageTimeoutW(w.at, kPlaying, 0, 0, SMTO_ABORTIFHUNG, 100, &r) && r == 1;
}
static fs::path states() { return fs::u8path(stick(0) + "/PSP/PPSSPP_STATE"); }
/* a state the player saved in the place that is used here lies aside meanwhile */
static void own_states(bool aside)
{
    std::error_code x;
    std::vector<fs::path> all;
    for (const auto &f : fs::directory_iterator(states(), x)) all.push_back(f.path());
    for (const auto &p : all) {
        const std::string n = p.u8string(), slot = "_" + std::to_string(kKeepSlot) + ".";
        for (const char *kind : { "ppst", "jpg" }) {
            const std::string plain_ = slot + kind, away = plain_ + ".own", &now = aside ? plain_ : away;
            if (n.size() > now.size() && !n.compare(n.size() - now.size(), now.size(), now)) fs::rename(p, fs::u8path(n.substr(0, n.size() - now.size()) + (aside ? away : plain_)), x);
        }
    }
}
/* closed as with its X. keep: where the game is, for Continue */
static void close(Window &w, const Way &way, bool keep)
{
    std::error_code x;
    const fs::path folder = states();
    /* closed in its pause menu, or in a page of it: back to the game for a moment. The guide button leaves the menu, "back" a page */
    const unsigned leave = setting(text_of(stick(0) + "/PSP/SYSTEM/ppsspp.ini"), "SystemParam", "ButtonPreference") == "0" ? pads::SOUTH : pads::EAST;
    for (int i = 0; keep && !w.playing && i < 120 && !plat_poll(w.p, nullptr); i++) {
        w.press = i % 10 < 4 ? 1u << (i / 10 % 2 ? leave : (unsigned)pads::GUIDE) : 0;
        Sleep(25);
        watch(w);
    }
    if (w.press) { w.press = 0; Sleep(60); }
    if (keep && w.playing) {
        own_states(true);
        const auto began = fs::file_time_type::clock::now() - std::chrono::seconds(2);
        const std::string ends = "_" + std::to_string(kKeepSlot) + ".ppst";
        PostMessageW(w.at, WM_COMMAND, kSlot + kKeepSlot, 0);
        PostMessageW(w.at, WM_COMMAND, kSaveState, 0);
        fs::path state;
        uintmax_t size = 0;
        int calm = 0;
        for (int i = 0; i < 400 && calm < 4 && !plat_poll(w.p, nullptr); i++) {
            Sleep(25);
            if (state.empty()) {
                for (const auto &f : fs::directory_iterator(folder, x)) {
                    const std::string n = f.path().filename().u8string();
                    if (n.size() > ends.size() && !n.compare(n.size() - ends.size(), ends.size(), ends) && f.last_write_time(x) > began) state = f.path();
                }
                if (state.empty() && i > 100) break;       /* (it does not save now: while it talks to other PSPs, for one) */
                continue;
            }
            const uintmax_t now = fs::file_size(state, x);
            calm = !x && now && now == size ? calm + 1 : 0;
            size = x ? 0 : now;
        }
        if (calm >= 4) {
            const fs::path to = fs::u8path(state_file(way.set));
            fs::create_directories(to.parent_path(), x);
            for (int i = 0; i < 40; i++) { x.clear(); fs::remove(to, x); x.clear(); fs::rename(state, to, x); if (!x) break; Sleep(50); }   /* (still open for a moment) */
            printf(x ? "The game's place could not be kept: %s\n" : "The game's place is kept.%s\n", x ? x.message().c_str() : "");
            const fs::path shot = fs::path(state).replace_extension(".jpg"), seen = fs::u8path(picture_file(way.set) + ".jpg");
            fs::create_directories(seen.parent_path(), x);
            for (int i = 0; i < 20 && fs::exists(shot, x); i++) { fs::remove(seen, x); x.clear(); fs::rename(shot, seen, x); if (!x) break; Sleep(50); }
        } else printf("The game's place was not kept.\n");
        own_states(false);
    }
    w.pad->hold = 0;
    if (w.at) PostMessageW(w.at, WM_CLOSE, 0, 0); else plat_close(w.p);
    for (int i = 0; i < 160 && !plat_poll(w.p, nullptr); i++) {   /* PPSSPP asks once more while the game is connected to others */
        Sleep(50);
        const HWND ask = i > 2 ? window_of(w, L"#32770") : nullptr;
        if (ask && GetDlgItem(ask, IDYES)) PostMessageW(ask, WM_COMMAND, IDYES, 0);
    }
    if (!plat_poll(w.p, nullptr)) { printf("PPSSPP did not close: it was ended.\n"); plat_stop(w.p); }
}

/* the keys: arrows, A S Z X (cross, circle, square, triangle), D C (L, R), 1 or Enter (Start), 5 (Select), I J K L the small
   stick. Two players on one keyboard: the second has I J K L, F G V B, H N, 2, 6, and the ways are the small stick too */
static const pads::Keymap kKeys[2] = {
    { { SDL_SCANCODE_A, SDL_SCANCODE_Z, SDL_SCANCODE_5, SDL_SCANCODE_1, SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT,
        SDL_SCANCODE_S, SDL_SCANCODE_X, SDL_SCANCODE_D, SDL_SCANCODE_C, SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN },
      { { SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L }, {} } },
    { { SDL_SCANCODE_F, SDL_SCANCODE_V, SDL_SCANCODE_6, SDL_SCANCODE_2, SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L,
        SDL_SCANCODE_G, SDL_SCANCODE_B, SDL_SCANCODE_H, SDL_SCANCODE_N, SDL_SCANCODE_R, SDL_SCANCODE_T, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN },
      { { SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L }, {} } } };
static pads::Pad hands(int player, bool shared)
{
    pads::Keymap keys[2] = { kKeys[0], kKeys[1] };
    if (shared) { const SDL_Scancode ways[4] = { SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT }; std::copy(ways, ways + 4, keys[0].stick[0]); }
    pads::Pad d = pads::hands(player, keys);
    int half = 0;
    const unsigned char *k = pads::keys(player, half);
    if (!player && !half && k[SDL_SCANCODE_RETURN] && !k[SDL_SCANCODE_LALT] && !k[SDL_SCANCODE_RALT]) d.held |= 1u << pads::START;
    return d;
}
static void hold(AgPadLink &l, const pads::Pad &d)
{
    using namespace pads;
    static const struct { int button, bit; } map[] = { { UP, 1 }, { DOWN, 2 }, { LEFT, 4 }, { RIGHT, 8 }, { START, 0x10 }, { SELECT, 0x20 }, { L3, 0x40 }, { R3, 0x80 }, { L1, 0x100 }, { L2, 0x100 },
        { R1, 0x200 }, { R2, 0x200 }, { GUIDE, 0x400 }, { SOUTH, 0x1000 }, { EAST, 0x2000 }, { WEST, 0x4000 }, { NORTH, 0x8000 } };
    uint16_t buttons = 0;
    for (const auto &m : map) if (d.on(m.button)) buttons |= (uint16_t)m.bit;
    const int16_t s[4] = { d.stick[0][0], (int16_t)std::min(32767, -(int)d.stick[0][1]), d.stick[1][0], (int16_t)std::min(32767, -(int)d.stick[1][1]) };
    if (l.buttons == buttons && !memcmp(l.stick, s, sizeof s)) return;
    InterlockedIncrement((volatile LONG *)&l.count);
    l.buttons = buttons;
    memcpy(l.stick, s, sizeof s);
    InterlockedIncrement((volatile LONG *)&l.count);
}
/* the library with the controllers lies beside PPSSPP. It comes there with the package; put there again when it is gone */
static bool pads_there()
{
    const auto *e = engines::find("psp");
    const std::string to = engines::folder(*e) + "/XInput1_4.dll", from = paths::package() + "/cores/psp_pads.dll", ours = text_of(from);
    if (!ours.empty() && text_of(to) != ours) write(to, ours);
    return there(to) && (ours.empty() || text_of(to) == ours);
}
static std::string address()   /* a PSP's own, made once */
{
    std::random_device chance;
    char b[20];
    snprintf(b, sizeof b, "%02x:%02x:%02x:%02x:%02x:%02x", chance() & 0xFC, chance() & 255, chance() & 255, chance() & 255, chance() & 255, 1 + chance() % 254);
    return b;
}

int play(Way &way)
{
    const auto *engine = engines::find("psp");
    if (!engine || !engines::installed(*engine)) { printf("PPSSPP is not there.\n"); return 1; }
    const bool online = !!way.turn;
    const int many = online ? 1 : std::clamp(way.players, 1, 4);
    bool plain = !pads_there();
    std::error_code x;

    adhoc::Server server;
    adhoc::Door door;
    const bool net = online || many > 1;
    if (net && !door.open(online ? way.come : [&server](adhoc::WireP w, bool post) { server.come(std::move(w), post); })) {
        printf("The PSPs cannot be connected: no free place on this PC for their network.\n");
        return 1;
    }
    own_states(false);
    const bool go_on = way.go_on && !net && there(state_file(way.set));
    if (!net && !go_on) { fs::remove(fs::u8path(state_file(way.set) + ".before"), x); fs::rename(fs::u8path(state_file(way.set)), fs::u8path(state_file(way.set) + ".before"), x); }   /* (a new start; what was kept stays beside it) */

    /* where the windows are: beside each other, or two above two */
    SDL_Rect all = { 0, 0, 1280, 720 };
    SDL_GetDisplayUsableBounds(0, &all);
    const int across = 2, down = many > 2 ? 2 : 1, wide = all.w / across, high = std::min(all.h / down, wide * 272 / 480 + 40);
    const std::string first = stick(0) + "/PSP/SYSTEM/ppsspp.ini", before = text_of(first);
    std::vector<Setting> place;                      /* player 1's own window, put back afterwards */
    for (const char *n : { "WindowX", "WindowY", "WindowWidth", "WindowHeight" }) {
        const std::string v = setting(before, "General", n);
        place.push_back({ "General", n, !v.empty() ? v : n[6] == 'X' || n[6] == 'Y' ? "-1" : "0" });   /* (PPSSPP finds a place itself) */
    }

    int code = 0;
    for (int attempt = 0; attempt < 2; attempt++) {
        std::vector<std::unique_ptr<Window>> w;
        std::string failed;
        for (int p = 0; p < many; p++) {
            const std::string own = stick(p), file = own + "/PSP/SYSTEM/ppsspp.ini";
            std::string text = text_of(file);
            if (text.empty() && p) text = settled(text_of(first), { { "SystemParam", "MacAddress", "" } });   /* (the look and the sound as player 1 has them) */
            const std::string mac = setting(text, "SystemParam", "MacAddress");
            std::vector<Setting> s = {
                { "General", "FirstRun", "False" }, { "General", "CheckForNewVersion", "False" }, { "General", "DiscordRichPresence", "False" },
                { "General", "PauseOnLostFocus", "False" }, { "General", "AskForExitConfirmationAfterSeconds", "0" },
                { "General", "SaveStateSlotCount", std::to_string(kKeepSlot + 1) }, { "General", "StateSlot", "0" }, { "General", "ShowMenuBar", "False", false },
                { "Sound", "MuteOnLostFocus", "False" },
                { "Control", "AllowDInput", "False" }, { "Control", "AllowHIDInput", "False" }, { "Control", "AllowXInput", "True" },
                { "SystemParam", "NickName", p ? "Player " + std::to_string(p + 1) : way.name.empty() ? "Player 1" : way.name },
                { "SystemParam", "MacAddress", mac.size() == 17 ? mac : address() } };
            const std::vector<Setting> wire = {      /* (without other PSPs nothing goes on the network at all) */
                { "Network", "EnableWlan", net ? "True" : "False" }, { "Network", "EnableAdhocServer", "False" }, { "Network", "proAdhocServer", net ? door.address() : "127.0.0.1" },
                { "Network", "AdhocServerRelayMode", "1" }, { "Network", "AdhocUseUdp", "False" }, { "Network", "EnableUPnP", "False" } };
            s.insert(s.end(), wire.begin(), wire.end());
            if (many > 1) s.insert(s.end(), { { "General", "WindowX", std::to_string(all.x + p % 2 * wide) }, { "General", "WindowY", std::to_string(all.y + p / 2 * (all.h / down) + (down == 1 ? (all.h - high) / 2 : 0)) },
                                              { "General", "WindowWidth", std::to_string(wide) }, { "General", "WindowHeight", std::to_string(high) } });
            if (const std::string ours = own + "/PSP/THEMES/arcade-games.ini"; !there(ours)) {
                write(ours, theme);
                if (const std::string now = setting(text, "Theme", "ThemeName"); now.empty() || now == "Default") s.push_back({ "Theme", "ThemeName", "Arcade Games" });
            }
            write(file, settled(text, s));
            for (const auto &f : fs::directory_iterator(fs::u8path(own + "/PSP/SYSTEM"), x))   /* settings the player made for one game: they come after the others */
                if (const std::string n = f.path().filename().u8string(); n.size() > 11 && n.find("_ppsspp.ini") == n.size() - 11) write(f.path().u8string(), settled(text_of(f.path().u8string()), wire));
            own_controls(own + "/PSP/SYSTEM/controls.ini", plain);

            auto one = std::make_unique<Window>();
            if (const char *game = getenv("AG_GAME_TITLE"); many > 1) one->title = fs::u8path("Arcade Games - " + (game ? game + std::string(" - ") : "") + "Player " + std::to_string(p + 1)).wstring();
            const std::string name = "Local\\ArcadeGames-pad-" + std::to_string(plat_pid()) + "-" + std::to_string(p + 1);
            one->map = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(AgPadLink), name.c_str());
            one->pad = one->map ? (AgPadLink *)MapViewOfFile(one->map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(AgPadLink)) : nullptr;
            if (!one->pad) { failed = "The controllers' memory could not be made."; break; }
            one->pad->magic = AG_PAD_LINK_MAGIC;
            one->pad->hold = !net && !plain;
            plat_setenv("AG_PAD_LINK", name.c_str());
            std::vector<std::string> a = { engines::folder(*engine) + "/" + engine->program, "--memstick=" + own, "--no-recent", "--pause-menu-exit", way.full && many == 1 ? "--fullscreen" : "--windowed" };
            if (go_on) a.push_back("--state=" + state_file(way.set));
            if (const char *t = getenv("AG_TEST_PSP")) {   /* test: more words, spaces between */
                std::string word;
                for (const char *c = t;; c++) { if (*c && *c != ' ') { word += *c; continue; } if (!word.empty()) a.push_back(word); word.clear(); if (!*c) break; }
            }
            a.push_back(way.file);
            std::vector<const char *> av;
            for (auto &v : a) av.push_back(v.c_str());
            av.push_back(nullptr);
            one->p = plat_spawn(av.data(), engines::log("psp").c_str(), PLAT_GAME_WINDOW | PLAT_NO_WINDOW);
            if (!one->p) { failed = plat_spawn_error(); break; }
            plat_steady(one->p);
            w.push_back(std::move(one));
        }
        plat_unsetenv("AG_PAD_LINK");
        if (!failed.empty()) { printf("%s\n", failed.c_str()); for (auto &one : w) plat_stop(one->p); return 1; }

        /* what asks other programs, and may have to wait for them, is not in the way of the players */
        std::atomic<bool> stop{ false }, keep{ false }, done{ false };
        std::thread watcher([&]() {
            while (!done && !stop) { for (auto &one : w) if (!one->over) watch(*one); Sleep(25); }
            std::vector<std::thread> closers;
            if (stop) for (auto &one : w) if (!one->over) closers.emplace_back([&, o = one.get()]() { watch(*o); close(*o, way, keep); });
            for (auto &c : closers) c.join();
        });
        const bool test = getenv("AG_PLAY_TEST_FRONT") != nullptr;   /* (as in ag_play.cpp) */
        const Uint32 test_close = getenv("AG_PLAY_TEST_CLOSE") ? (Uint32)atol(getenv("AG_PLAY_TEST_CLOSE")) : 0, began = SDL_GetTicks();
        Uint32 both_since = 0, played = 0;
        bool raised = many == 1 && !way.shown, again = false;
        for (size_t left = w.size(); left;) {
            if (net) { door.wait(1); for (int i = 0; i < 2; i++) { door.run(); if (online) way.turn(); else server.run(); } door.run(); }
            else SDL_Delay(2);
            SDL_Event e;
            while (SDL_PollEvent(&e)) pads::event(e);
            pads::update();
            const Uint32 now = SDL_GetTicks();
            bool front = test, playing = false, both = false;
            for (auto &one : w) {
                if (one->over) continue;
                if (plat_poll(one->p, &one->code)) {     /* one is closed: the others go too */
                    one->over = true;
                    left--;
                    if (one->code) code = one->code;
                    if (left && !stop) stop = true;
                    continue;
                }
                front |= plat_game_in_front(one->p);
                playing |= one->playing;
            }
            const bool shared = many > 1 && !pads::plays(1);
            for (int p = 0; p < many; p++) {
                Window &one = *w[(size_t)p];
                pads::Pad d;
                if (front && one.playing) d = hands(p, shared);
                else if (front) {                        /* in PPSSPP's own menus it reads the keys itself, but the arrows only if they are the game's */
                    d = pads::pad(p);
                    d.held |= hands(p, shared).held & (1u << pads::UP | 1u << pads::DOWN | 1u << pads::LEFT | 1u << pads::RIGHT);
                }
                both |= d.on(pads::START) && d.on(pads::SELECT);
                d.held |= one.press;
                hold(*one.pad, d);
                InterlockedIncrement((volatile LONG *)&one.pad->beat);
                if (one.pad->leaving && !stop) { keep = many == 1 && !online; stop = true; }
                if (const uint32_t s = one.pad->shakes; s != one.shakes) { one.shakes = s; pads::rumble(p, one.pad->shake[0], one.pad->shake[1]); }
            }
            if (!both) both_since = 0;
            else if (!both_since) both_since = now;
            else if (now - both_since > 2000 && !stop) { keep = many == 1 && !online; stop = true; }
            if (test_close && now - began > test_close && !stop) { keep = many == 1 && !online; stop = true; }
            if (!raised && std::all_of(w.begin(), w.end(), [](const auto &one) { return one->at.load() != nullptr; })) { raised = true; SetForegroundWindow(w[0]->at); if (way.shown) way.shown(); }
            if (playing && !played) played = now;
            if (played && now - played > 6000 && !plain && !w[0]->pad->asked && !stop) { again = stop = true; }   /* it never asked for its controller: something keeps the library away */
        }
        done = true;
        watcher.join();
        if (!again || attempt) break;
        printf("PPSSPP does not take the launcher's controllers: started again, it reads its own.\n");
        plain = true;
        code = 0;
    }
    if (many > 1) write(first, settled(text_of(first), place));
    return code;
}
#else
int play(Way &) { return 1; }
#endif
}
