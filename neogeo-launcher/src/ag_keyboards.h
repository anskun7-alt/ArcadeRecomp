/* Arcade Games: more than one keyboard at one PC, each told apart.
 * Windows and SDL join all keyboards into one. Raw Input says which one a key came from: it is asked for here without a
 * window of its own, so Windows sends it only to the window that has the keyboard, never while another program is used.
 * The keys are SDL's scancodes (their numbers are the same in SDL2 and SDL3), so the Neo Geo side (SDL2) and the Capcom
 * games (SDL3) share this file. Each side hands its window messages to message() from SDL's message hook.
 *
 * A keyboard is named by Windows' own device path: the same after a restart, as long as it stays in the same socket.
 * The launcher tells a Capcom game who has which in AG_PLAYER_KEYBOARDS: one for each player, "|" between, empty for a
 * player who has none of their own. */
#pragma once

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ag::keyboards {

constexpr int kKeys = 512;                     /* SDL_NUM_SCANCODES */
constexpr int kPlayers = 4;
using Keys = std::array<unsigned char, kKeys>;

struct Device {
    std::string id, name;
    void *handle = nullptr;
    Keys down{};
};

inline std::vector<Device> &devices() { static std::vector<Device> list; return list; }
/* keys that no keyboard pressed (an on-screen keyboard): everybody's, where SDL's own state is not there to ask */
inline Keys &loose() { static Keys k{}; return k; }
inline std::string &last_pressed() { static std::string id; return id; }   /* the keyboard of the last key pressed */

/* a PC keyboard's make code (set 1) as SDL's scancode; e0: with the E0 prefix */
inline int scancode(int make, bool e0)
{
    static const unsigned char plain[128] = {
        0, 41, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 45, 46, 42, 43,             /* Esc 1..0 - = Backspace Tab */
        20, 26, 8, 21, 23, 28, 24, 12, 18, 19, 47, 48, 40, 224, 4, 22,             /* Q..P [ ] Enter Ctrl A S */
        7, 9, 10, 11, 13, 14, 15, 51, 52, 53, 225, 49, 29, 27, 6, 25,              /* D..L ; ' ` Shift \ Z X C V */
        5, 17, 16, 54, 55, 56, 229, 85, 226, 44, 57, 58, 59, 60, 61, 62,           /* B N M , . / Shift * Alt Space Caps F1.. */
        63, 64, 65, 66, 67, 83, 71, 95, 96, 97, 86, 92, 93, 94, 87, 89,            /* F6..F10 Num Scroll 7 8 9 - 4 5 6 + 1 */
        90, 91, 98, 99, 70, 0, 100, 68, 69, 103, 0, 0, 0, 0, 0, 0,                 /* 2 3 0 . SysRq <> F11 F12 = */
    };
    if (make <= 0 || make > 127) return 0;
    if (!e0) return plain[make];
    switch (make) {
    case 0x1C: return 88;   /* keypad Enter */
    case 0x1D: return 228;  /* right Ctrl */
    case 0x35: return 84;   /* keypad / */
    case 0x37: return 70;   /* Print Screen */
    case 0x38: return 230;  /* right Alt */
    case 0x46: return 72;   /* Pause with Ctrl */
    case 0x47: return 74;  case 0x48: return 82;  case 0x49: return 75;             /* Home Up PgUp */
    case 0x4B: return 80;  case 0x4D: return 79;                                    /* Left Right */
    case 0x4F: return 77;  case 0x50: return 81;  case 0x51: return 78;             /* End Down PgDn */
    case 0x52: return 73;  case 0x53: return 76;                                    /* Insert Delete */
    case 0x5B: return 227; case 0x5C: return 231; case 0x5D: return 101;            /* Windows keys, Menu */
    default: return 0;      /* (among them the shifts a keyboard makes up around the arrows) */
    }
}

inline Device *find(const std::string &id)
{
    for (auto &d : devices()) if (d.id == id) return &d;
    return nullptr;
}
inline Device &open(const std::string &id, const std::string &name = "")
{
    if (Device *d = find(id)) return *d;
    devices().push_back({ id, name, nullptr, {} });
    return devices().back();
}
inline void key(Device &d, int sc, bool down)
{
    if (sc <= 0 || sc >= kKeys) return;
    d.down[(size_t)sc] = down;
    if (down) last_pressed() = d.id;
}
/* the window lost the keyboard: the keys let go meanwhile are not heard of */
inline void release_all() { for (auto &d : devices()) d.down.fill(0); loose().fill(0); }

/* who has a keyboard of their own (AG_PLAYER_KEYBOARDS) */
using Owners = std::array<std::string, kPlayers>;
inline Owners parse_owners(const char *text)
{
    Owners o;
    size_t player = 0;
    for (const char *c = text ? text : ""; *c && player < o.size(); c++) {
        if (*c == '|') player++;
        else o[player] += *c;
    }
    return o;
}
inline std::string owners_text(const Owners &o)
{
    std::string t;
    for (size_t i = 0; i < o.size(); i++) t += (i ? "|" : "") + o[i];
    return t;
}
inline bool any(const Owners &o) { for (auto &x : o) if (!x.empty()) return true; return false; }

/* the keys one player plays with. `all`: SDL's state of all keyboards together. With a keyboard of their own: that one's
   (none while it is not connected). Without: every keyboard that is nobody's; and `all` itself while nobody has one. */
inline const unsigned char *keys_of(const Owners &o, int player, const unsigned char *all, Keys &made)
{
    if (!any(o)) return all;
    made.fill(0);
    if (!o[(size_t)player].empty()) {
        if (const Device *d = find(o[(size_t)player])) made = d->down;
        return made.data();
    }
    /* what SDL has and only someone's own keyboard holds is not this player's; keys from no known keyboard (an on-screen
       keyboard, a remote desktop) stay everybody's */
    for (int k = 0; k < kKeys; k++) {
        if (!all[k]) continue;
        bool owned = false, free_one = false;
        for (const auto &d : devices()) {
            if (!d.down[(size_t)k]) continue;
            (std::find(o.begin(), o.end(), d.id) != o.end() ? owned : free_one) = true;
        }
        made[(size_t)k] = free_one || !owned;
    }
    return made.data();
}

#ifdef _WIN32
inline std::string utf8(const wchar_t *w)
{
    char b[600];
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, b, sizeof b, nullptr, nullptr);
    return n > 1 ? std::string(b, (size_t)n - 1) : std::string();
}
/* what its maker calls it, "" if it does not say (a notebook's own keyboard has no name) */
inline std::string product_name(const wchar_t *path)
{
    std::string name;
    HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return name;
    static const HMODULE hid = LoadLibraryExW(L"hid.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    using Get = BOOLEAN(__stdcall *)(HANDLE, PVOID, ULONG);
    static const Get get = hid ? reinterpret_cast<Get>(reinterpret_cast<void *>(GetProcAddress(hid, "HidD_GetProductString"))) : nullptr;
    wchar_t text[128] = L"";
    if (get && get(h, text, sizeof text - sizeof *text)) name = utf8(text);
    CloseHandle(h);
    return name;
}
inline Device *of_handle(HANDLE h)
{
    if (!h) return nullptr;                    /* made by a program, not by a keyboard */
    for (auto &d : devices()) if (d.handle == h) return &d;
    wchar_t path[512] = L"";
    UINT n = 511;
    if (GetRawInputDeviceInfoW(h, RIDI_DEVICENAME, path, &n) == (UINT)-1 || !path[0]) return nullptr;
    std::string id = utf8(path);
    for (char &c : id) if (c == '|' || c == '\n' || c == '\r') c = '_';
    Device &d = open(id, product_name(path));  /* (plugged in again: a new handle, the same path) */
    d.handle = h;
    return &d;
}
/* the keyboards connected now */
inline void list_connected()
{
    UINT n = 0;
    if (GetRawInputDeviceList(nullptr, &n, sizeof(RAWINPUTDEVICELIST)) || !n) return;
    std::vector<RAWINPUTDEVICELIST> all(n);
    n = GetRawInputDeviceList(all.data(), &n, sizeof(RAWINPUTDEVICELIST));
    if (n == (UINT)-1) return;
    for (UINT i = 0; i < n; i++) if (all[i].dwType == RIM_TYPEKEYBOARD) of_handle(all[i].hDevice);
}
/* call once, on the thread of the window. behind: a window of this program that hears the keys while another program's
   window is used (a game this launcher started, ag_play.cpp: it passes them on only while that game is in front) */
inline bool start(HWND behind = nullptr)
{
    static int started = -1;
    if (started < 0) {
        RAWINPUTDEVICE want{ 1, 6, (DWORD)(behind ? RIDEV_INPUTSINK : 0), behind };   /* keyboards; else to the window that has the keyboard */
        started = RegisterRawInputDevices(&want, 1, sizeof want) ? 1 : 0;
        if (!started) fprintf(stderr, "keyboards cannot be told apart: error %lu\n", GetLastError());
        list_connected();
    }
    return started == 1;
}
/* every message of the window, before SDL has it */
inline void message(UINT msg, LPARAM lparam)
{
    if (msg == WM_KILLFOCUS) { release_all(); return; }
    if (msg != WM_INPUT) return;
    RAWINPUT in;
    UINT size = sizeof in;
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT, &in, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1 ||
        in.header.dwType != RIM_TYPEKEYBOARD) return;
    const RAWKEYBOARD &k = in.data.keyboard;
    if (k.MakeCode == KEYBOARD_OVERRUN_MAKE_CODE) return;
    Device *d = of_handle(in.header.hDevice);
    int sc = k.Flags & RI_KEY_E1 ? (k.MakeCode == 0x1D ? 72 : 0) : scancode(k.MakeCode, (k.Flags & RI_KEY_E0) != 0);
    if (!d) {
        if (!(k.Flags & RI_KEY_BREAK)) last_pressed().clear();
        loose()[(size_t)sc] = sc && !(k.Flags & RI_KEY_BREAK);
        return;
    }
    key(*d, sc, !(k.Flags & RI_KEY_BREAK));
}
#else
inline bool start() { return false; }
#endif

/* test: AG_TEST_KEYBOARDS="name:scancode@from-to;..." holds keys on keyboards that are not there, from one frame to
   another. Nothing is done unless it is set. */
inline bool test_keys(long frame)
{
    static const char *const text = getenv("AG_TEST_KEYBOARDS");
    if (!text) return false;
    release_all();
    for (const char *c = text; *c;) {
        char name[32];
        int sc = 0, used = 0;
        long from = 0, to = 0;
        if (sscanf(c, "%31[^:]:%d@%ld-%ld%n", name, &sc, &from, &to, &used) != 4) break;
        Device &d = open(name, name);
        if (frame >= from && frame < to) key(d, sc, true);
        c += used;
        if (*c == ';') c++;
    }
    return true;
}

} // namespace ag::keyboards
