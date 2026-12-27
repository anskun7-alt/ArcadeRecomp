/* SPDX-License-Identifier: GPL-3.0-only */
/* XInput1_4.dll for a program the launcher starts (ArcadeRecomp, ag_padlink.h): PPSSPP reads its controllers with the
   library of this name in its own folder. Started by the launcher (AG_PAD_LINK is there) it has one controller, the
   player's of that window: any controller or keyboard, by the choices on the launcher's Controls page. And when the player
   closes the window, the launcher's helper hears of it first: it keeps the game's place for "Continue", then closes it.
   Started by hand, it only passes everything on to Windows' own library. Nothing else is done here. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include "ag_padlink.h"

typedef struct { WORD buttons; BYTE left, right; SHORT lx, ly, rx, ry; } Gamepad;
typedef struct { DWORD packet; Gamepad pad; } State;
typedef struct { WORD strong, weak; } Motors;
typedef struct { BYTE type, sub; WORD flags; Gamepad pad; Motors motors; } Caps;
typedef struct { Caps caps; WORD vendor, product, version, w; DWORD d; } CapsEx;
#define API DWORD WINAPI
#define GONE ERROR_DEVICE_NOT_CONNECTED

static AgPadLink *s_link;
static HMODULE s_real;
static LONG s_ready;                    /* 0 not yet, 1 somebody is at it, 2 done */
static WNDPROC s_before;
static volatile LONG s_window;
static volatile DWORD s_beat, s_beat_at;

/* PPSSPP's own ways out: the X, File > Exit, and "Exit" in its pause menu (its message WM_USER_DESTROY) */
static LRESULT CALLBACK window(HWND w, UINT m, WPARAM a, LPARAM b)
{
    if ((m == WM_CLOSE || (m == WM_COMMAND && LOWORD(a) == 40000) || m == WM_USER + 109) && s_link->hold && GetTickCount() - s_beat_at < 1500) {
        InterlockedIncrement((volatile LONG *)&s_link->leaving);
        return 0;
    }
    return CallWindowProcW(s_before, w, m, a, b);
}
static BOOL CALLBACK look(HWND w, LPARAM l)
{
    DWORD pid = 0;
    WCHAR kind[16] = L"";
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId() || !GetClassNameW(w, kind, 16) || lstrcmpW(kind, L"PPSSPPWnd")) return TRUE;
    *(HWND *)l = w;
    return FALSE;
}
static void beat(void)
{
    if (s_link->beat != s_beat || !s_beat_at) { s_beat = s_link->beat; s_beat_at = GetTickCount(); }
    if (s_before || !s_link->hold || InterlockedCompareExchange(&s_window, 1, 0)) return;
    HWND w = NULL;
    HMODULE stay;
    EnumWindows(look, (LPARAM)&w);
    if (w && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)(void *)window, &stay) &&   /* (PPSSPP lets go of this library before its window is gone) */
        (s_before = (WNDPROC)GetWindowLongPtrW(w, GWLP_WNDPROC)) != NULL) SetWindowLongPtrW(w, GWLP_WNDPROC, (LONG_PTR)window);
    InterlockedExchange(&s_window, 0);
}

static void begin(void)
{
    WCHAR name[128], path[MAX_PATH];
    if (InterlockedCompareExchange(&s_ready, 1, 0) != 0) { while (s_ready != 2) Sleep(0); return; }
    DWORD n = GetEnvironmentVariableW(L"AG_PAD_LINK", name, 128);
    if (n && n < 128) {
        HANDLE h = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
        AgPadLink *l = h ? (AgPadLink *)MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, sizeof *l) : NULL;
        if (l && l->magic == AG_PAD_LINK_MAGIC) s_link = l;
    } else {
        n = GetSystemDirectoryW(path, MAX_PATH);
        if (n && n < MAX_PATH - 20) { lstrcpyW(path + n, L"\\XInput1_4.dll"); s_real = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH); }
    }
    InterlockedExchange(&s_ready, 2);
}
static FARPROC real(const char *name) { if (s_ready != 2) begin(); return s_real ? GetProcAddress(s_real, name) : NULL; }
static int linked(DWORD who) { if (s_ready != 2) begin(); return s_link && who == 0; }

static DWORD state(DWORD who, State *out, const char *name)
{
    if (linked(who) && out) {
        AgPadLink l;
        uint32_t c = 0;
        for (int i = 0; i < 64; i++) {      /* (not in the middle of a change) */
            c = s_link->count; MemoryBarrier();
            memcpy(&l, s_link, sizeof l); MemoryBarrier();
            if (!(c & 1) && c == s_link->count) break;
        }
        InterlockedIncrement((volatile LONG *)&s_link->asked);
        beat();
        out->packet = c;
        out->pad.buttons = l.buttons; out->pad.left = l.trigger[0]; out->pad.right = l.trigger[1];
        out->pad.lx = l.stick[0]; out->pad.ly = l.stick[1]; out->pad.rx = l.stick[2]; out->pad.ry = l.stick[3];
        return ERROR_SUCCESS;
    }
    typedef DWORD (WINAPI *F)(DWORD, State *);
    const F f = (F)(void *)real(name);
    return f ? f(who, out) : GONE;
}
API XInputGetStateEx(DWORD who, State *out) { return state(who, out, (const char *)100); }
API XInputGetState(DWORD who, State *out)
{
    const DWORD r = state(who, out, "XInputGetState");
    if (!r && s_link) out->pad.buttons &= (WORD)~0x400;
    return r;
}
API XInputSetState(DWORD who, Motors *m)
{
    if (linked(who) && m) {
        if (s_link->shake[0] != m->strong || s_link->shake[1] != m->weak) {
            s_link->shake[0] = m->strong; s_link->shake[1] = m->weak;
            InterlockedIncrement((volatile LONG *)&s_link->shakes);
        }
        return ERROR_SUCCESS;
    }
    typedef DWORD (WINAPI *F)(DWORD, Motors *);
    const F f = (F)(void *)real("XInputSetState");
    return f ? f(who, m) : GONE;
}
static void all(Caps *c)
{
    memset(c, 0, sizeof *c);
    c->type = 1; c->sub = 1; c->pad.buttons = 0xF7FF; c->pad.left = c->pad.right = 0xFF;
    c->pad.lx = c->pad.ly = c->pad.rx = c->pad.ry = (SHORT)0xFFC0; c->motors.strong = c->motors.weak = 0xFF;
}
API XInputGetCapabilities(DWORD who, DWORD flags, Caps *c)
{
    if (linked(who) && c) { all(c); return ERROR_SUCCESS; }
    typedef DWORD (WINAPI *F)(DWORD, DWORD, Caps *);
    const F f = (F)(void *)real("XInputGetCapabilities");
    return f ? f(who, flags, c) : GONE;
}
API XInputGetCapabilitiesEx(DWORD one, DWORD who, DWORD flags, CapsEx *c)
{
    if (linked(who) && c) { memset(c, 0, sizeof *c); all(&c->caps); c->vendor = 0x045E; c->product = 0x028E; return ERROR_SUCCESS; }
    typedef DWORD (WINAPI *F)(DWORD, DWORD, DWORD, CapsEx *);
    const F f = (F)(void *)real((const char *)108);
    return f ? f(one, who, flags, c) : GONE;
}
void WINAPI XInputEnable(BOOL on)
{
    typedef void (WINAPI *F)(BOOL);
    const F f = (F)(void *)real("XInputEnable");
    if (f) f(on);
}
API XInputGetKeystroke(DWORD who, DWORD zero, void *key)
{
    typedef DWORD (WINAPI *F)(DWORD, DWORD, void *);
    const F f = (F)(void *)real("XInputGetKeystroke");
    return f ? f(who, zero, key) : linked(who) ? ERROR_EMPTY : GONE;
}
API XInputGetBatteryInformation(DWORD who, BYTE what, BYTE *info)
{
    typedef DWORD (WINAPI *F)(DWORD, BYTE, BYTE *);
    const F f = (F)(void *)real("XInputGetBatteryInformation");
    if (linked(who) && info) { info[0] = 1; info[1] = 3; return ERROR_SUCCESS; }   /* (on a wire, full) */
    return f ? f(who, what, info) : GONE;
}
API XInputGetAudioDeviceIds(DWORD who, WCHAR *out, UINT *n1, WCHAR *in, UINT *n2)
{
    typedef DWORD (WINAPI *F)(DWORD, WCHAR *, UINT *, WCHAR *, UINT *);
    const F f = (F)(void *)real("XInputGetAudioDeviceIds");
    return f ? f(who, out, n1, in, n2) : GONE;
}
BOOL WINAPI DllMain(HINSTANCE dll, DWORD why, void *x)
{
    (void)x;
    if (why == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(dll);
    return TRUE;
}
