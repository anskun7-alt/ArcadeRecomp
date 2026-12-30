// SPDX-License-Identifier: GPL-3.0-only
// See ag_n64.h. mupen64plus plays a game from its start to its end in one call. It runs on a stack of its own here (a fiber),
// and hands over after each picture of the television. It asks its parts (picture, sound, controls) by the names of the
// functions of a library. The sound, the controls and a thin layer over GLideN64 are in this program itself, which exports
// those names (at the end of this file).
#include "ag_n64.h"
#include "ag_n64_sides.h"
#include "platform.h"
#include <SDL_opengl.h>
#include <SDL_opengl_glext.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {
namespace fs = std::filesystem;
// ---- mupen64plus's own words (its headers m64p_types.h, m64p_frontend.h and m64p_plugin.h; GPL-2.0-or-later)
enum { RSP = 1, GFX, AUDIO, INPUT };                                                        // m64p_plugin_type
enum { ROM_OPEN = 1, ROM_CLOSE, ROM_SETTINGS = 4, EXECUTE, STOP, STATE_LOAD = 10, STATE_SAVE, STATE_SET = 17, RESET = 19 };   // m64p_command
enum { SPEED_LIMITER = 5, VIDEO_SIZE, LOAD_COMPLETE = 10, SAVE_COMPLETE };                  // m64p_core_param
enum { AS_INT = 1, AS_FLOAT, AS_BOOL, AS_TEXT };                                            // m64p_type
enum { OK = 0, UNSUPPORTED = 13 };                                                          // m64p_error
enum { NO_PAK = 1, MEMORY_PAK, RUMBLE_PAK };                                                    // PLUGIN_...
struct Control { int present, raw, pak, type; };
struct ControlInfo { Control *controls; };
struct AudioInfo { uint8_t *rdram, *dmem, *imem; uint32_t *mi_intr, *address, *length, *control, *status, *rate, *bits; void (*check)(); };
struct GfxInfo { uint8_t *header, *rdram; void *more[26]; uint32_t version; void *status; const uint32_t *rdram_size; };
struct RomSettings { char name[256], md5[33]; uint8_t savetype, status, players, rumble, transferpak, mempak, biopak, disableextramem; uint32_t countperop, sidmaduration, aidmamodifier; };
struct Size { uint32_t w, h; };
struct VideoCalls {   // m64p_video_extension_functions
    uint32_t functions;
    int (*init)(), (*quit)(), (*modes)(Size *, int *), (*rates)(Size, int *, int *), (*mode)(int, int, int, int, int), (*mode_rate)(int, int, int, int, int, int);
    void (*(*proc)(const char *))();
    int (*set)(int, int), (*get)(int, int *), (*swap)(), (*caption)(const char *), (*full)(), (*resize)(int, int);
    uint32_t (*framebuffer)();
    int (*init_as)(int), (*vk_surface)(void **, void *), (*vk_extensions)(const char ***, uint32_t *);
};
struct {
    int (*startup)(int, const char *, const char *, void *, void (*)(void *, int, const char *), void *, void (*)(void *, int, int));
    int (*shutdown)(), (*attach)(int, HMODULE), (*detach)(int), (*order)(int, int, void *), (*video)(VideoCalls *);
    int (*section)(const char *, void **), (*set)(void *, const char *, int, const void *), (*places)(const char *, const char *);
} mupen;
struct {   // GLideN64
    int (*version)(int *, int *, int *, const char **, int *), (*startup)(HMODULE, void *, void (*)(void *, int, const char *)), (*shutdown)();
    int (*initiate)(GfxInfo), (*open)();
    void (*closed)(), (*window)(), (*move)(int, int), (*dlist)(), (*rdplist)(), (*cfb)(), (*update)(), (*status)(), (*width)(), (*screen)(void *, int *, int *, int), (*rendering)(void (*)(int)),
        (*size)(int, int), (*fb_read)(uint32_t), (*fb_write)(uint32_t, uint32_t), (*fb_info)(void *);
} glide;
struct { int (*startup)(HMODULE, void *, void (*)(void *, int, const char *)), (*shutdown)(); } rsp;

retro_environment_t env;
retro_video_refresh_t show;
retro_audio_sample_batch_t sound;
retro_system_av_info av;
ag::n64::Start with;
std::string engine;                  // the folder engines/n64
HMODULE lib, gfx_lib, rsp_lib;
bool started, opened;                // CoreStartup, the game
void *here, *there;                  // the launcher's stack and the game's
bool over = true, stopped;           // the game's call has come back; it was told to
std::atomic<uint32_t> turns;         // one more each time the game gets its turn, and gives it back: odd while it runs
std::atomic<bool> watching, no_show; // it never came to a picture
std::thread watch;
int attaching, opens, closes;        // whose turn it is: the parts here share the names PluginGetVersion, RomOpen, RomClosed
Control *pads_of;
AudioInfo ai;
GfxInfo gi;
uint32_t held[4];
bool there_is[4] = { true }, shakes[4];
int pak = MEMORY_PAK;
std::atomic<int> state_saved, state_loaded;
std::vector<char> state;             // of the game, as mupen64plus wrote it

void said(void *, int level, const char *text)
{
    static const bool all = getenv("AG_CORE_TEST_LOG") != nullptr;
    if (level <= 2 || all) { printf("n64: %s\n", text); fflush(stdout); }
}
void changed(void *, int what, int value) { if (what == SAVE_COMPLETE) state_saved = value ? 1 : -1; if (what == LOAD_COMPLETE) state_loaded = value ? 1 : -1; }
template <class T> bool take(HMODULE from, T &to, const char *name) { to = (T)(void *)GetProcAddress(from, name); if (!to) printf("n64: no %s\n", name); return to != nullptr; }
HMODULE library(const std::string &file)   // what it needs lies beside it
{
    std::wstring w = fs::u8path(file).make_preferred().wstring();
    HMODULE m = LoadLibraryExW(w.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m) printf("n64: %s does not load (%lu)\n", file.c_str(), GetLastError());
    return m;
}

// ---- the picture: a window nobody sees has the OpenGL that GLideN64 draws with, into a picture as large as it is shown
struct {
    SDL_Window *win; SDL_GLContext context;
    GLuint fbo, color, depth, out;   // where it draws; out: where the finished picture goes
    int w, h;
    SDL_Texture *tex; GLuint tex_id; int tw, th;   // of the window's renderer
    int told;                                      // its size, as the engine has taken it
    bool shared, drawn;
    int asked[16];
} gl;
#define AG_GL(X) X(GLGENFRAMEBUFFERS, GenFramebuffers) X(GLDELETEFRAMEBUFFERS, DeleteFramebuffers) X(GLBINDFRAMEBUFFER, BindFramebuffer) X(GLFRAMEBUFFERTEXTURE2D, FramebufferTexture2D) \
    X(GLFRAMEBUFFERRENDERBUFFER, FramebufferRenderbuffer) X(GLGENRENDERBUFFERS, GenRenderbuffers) X(GLDELETERENDERBUFFERS, DeleteRenderbuffers) X(GLBINDRENDERBUFFER, BindRenderbuffer) \
    X(GLRENDERBUFFERSTORAGE, RenderbufferStorage) X(GLBLITFRAMEBUFFER, BlitFramebuffer) X(GLCHECKFRAMEBUFFERSTATUS, CheckFramebufferStatus) X(GLBINDBUFFER, BindBuffer) \
    X(GLGENQUERIES, GenQueries) X(GLDELETEQUERIES, DeleteQueries) X(GLQUERYCOUNTER, QueryCounter) X(GLGETQUERYOBJECTIV, GetQueryObjectiv) X(GLGETQUERYOBJECTI64V, GetQueryObjecti64v) X(GLGETINTEGER64V, GetInteger64v)
#define X(T, N) PFN##T##PROC ag##N;
AG_GL(X)
#undef X
ag::edges::Finder edge;                              // what of the picture is shown (ag_n64.h, shown())

// How finely it is drawn: each point of the window is one of the picture, or the picture has fewer while the PC needs too long
// for them. (A window shares the graphics card with all that is on the screen. When pictures come late, the game gets slow and the
// sound breaks off, which is much worse than a slightly softer picture.) What tells: how long a picture takes altogether, and how
// long after its last order the card has finished it
struct Fine {
    static constexpr int kSteps = 4, kAsked = 4, kMany = 30;
    static constexpr double kPart[kSteps] = { 1, 0.8, 0.64, 0.5 };
    GLuint ask[kAsked] = {}; GLint64 sent[kAsked] = {}; bool out[kAsked] = {};
    int at = 0, n = 0, step = 0, calm = 0, wait = 1200, since = 0, changes = 0, over = 0;
    double behind = 0, fixed = 0, work = 0, lag = 0, w[kMany] = {}, l[kMany] = {};
    bool tried = false;                              // it is finer again for a try
    double part() const { return fixed > 0 ? fixed : kPart[step]; }
    void go(int to) { if (SDL_getenv("AG_CORE_TEST_LOG")) printf("n64: a picture takes %.1f ms, the card %.1f behind: drawn at %.0f %%\n", work, lag, kPart[to] * 100); changes++; since = 0; calm = 0; n = 0; over = 0; step = to; }
    void picture()                                   // its last order is given
    {
        if (!ask[0]) { agGenQueries(kAsked, ask); const char *t = std::getenv("AG_N64_FINE"); fixed = t ? atof(t) : 0; }
        for (int i = 0; i < kAsked; i++) {
            GLint there_now = 0; GLint64 done = 0;
            if (out[i]) agGetQueryObjectiv(ask[i], GL_QUERY_RESULT_AVAILABLE, &there_now);
            if (!there_now) continue;
            agGetQueryObjecti64v(ask[i], GL_QUERY_RESULT, &done);
            out[i] = false; behind = std::clamp((double)(done - sent[i]) / 1e6, 0.0, 100.0);
        }
        if (out[at]) behind = 50;                    // (four pictures behind)
        else { agQueryCounter(ask[at], GL_TIMESTAMP); agGetInteger64v(GL_TIMESTAMP, &sent[at]); out[at] = true; }
        at = (at + 1) % kAsked;
    }
    void took(double ms, double turn)                // so long for a picture, of the time it stays
    {
        if (++since < 20) return;                    // (the first ones after a change say nothing)
        w[n] = ms; l[n] = behind; over += behind > 0.85 * turn || (behind > 0.5 * turn && ms > 0.92 * turn);   // (long and the card not behind: it only makes its programs ready for something new)
        if (++n < kMany) return;
        const int late = over;
        n = over = 0;
        std::nth_element(w, w + kMany / 2, w + kMany); std::nth_element(l, l + kMany / 2, l + kMany);
        work = w[kMany / 2]; lag = l[kMany / 2];
        if (late >= kMany / 3) {                     // (a game that loads something has a few long ones: those do not count)
            if (step + 1 == kSteps) { calm = 0; return; }
            if (tried && since < 3600) wait = std::min(wait * 2, 36000);
            tried = false;
            go(late >= kMany * 2 / 3 && work > 1.3 * turn && step + 2 < kSteps ? step + 2 : step + 1);
            return;
        }
        const double more = step ? kPart[step - 1] * kPart[step - 1] / (kPart[step] * kPart[step]) : 0;
        if (step && late < 2 && work * more < 0.75 * turn && lag * more < 0.6 * turn) { if ((calm += kMany) >= wait) { go(step - 1); tried = true; } }
        else calm = 0;
    }
    void gone() { if (ask[0]) agDeleteQueries(kAsked, ask); for (auto &a : ask) a = 0; for (auto &o : out) o = false; since = 0; n = 0; }
} fine;
SDL_Rect points()                                    // that, in points of the picture as it is drawn, from its top
{
    const ag::edges::Part p = edge.shown();
    SDL_Rect r = { (int)std::lround(p.x * gl.w), (int)std::lround(p.y * gl.h), (int)std::lround(p.w * gl.w), (int)std::lround(p.h * gl.h) };
    if (std::abs(r.w - gl.tw) <= 2 && std::abs(r.h - gl.th) <= 2) { r.w = gl.tw; r.h = gl.th; }   // (then each point of it is one of the window)
    r.x = std::clamp(r.x, 0, std::max(0, gl.w - r.w)); r.y = std::clamp(r.y, 0, std::max(0, gl.h - r.h));
    return r;
}
void own_context() { if (gl.context && SDL_GL_GetCurrentContext() != gl.context) SDL_GL_MakeCurrent(gl.win, gl.context); }
struct Keep {   // GLideN64 remembers what it has bound: it finds everything as it left it
    GLint draw, read, color, pack, row, align;
    GLboolean scissor;
    Keep()
    {
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw); glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read); glGetIntegerv(GL_TEXTURE_BINDING_2D, &color); glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack);
        glGetIntegerv(GL_PACK_ROW_LENGTH, &row); glGetIntegerv(GL_PACK_ALIGNMENT, &align);
        scissor = glIsEnabled(GL_SCISSOR_TEST);
        if (scissor) glDisable(GL_SCISSOR_TEST);
        if (pack) agBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glPixelStorei(GL_PACK_ROW_LENGTH, 0); glPixelStorei(GL_PACK_ALIGNMENT, 4);
    }
    ~Keep()
    {
        agBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)draw); agBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read); glBindTexture(GL_TEXTURE_2D, (GLuint)color);
        if (pack) agBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)pack);
        glPixelStorei(GL_PACK_ROW_LENGTH, row); glPixelStorei(GL_PACK_ALIGNMENT, align);
        if (scissor) glEnable(GL_SCISSOR_TEST);
    }
};
bool canvas(int w, int h)
{
    const Keep keep;
    if (!gl.fbo) { agGenFramebuffers(1, &gl.fbo); agGenFramebuffers(1, &gl.out); agGenRenderbuffers(1, &gl.depth); glGenTextures(1, &gl.color); }
    gl.w = std::clamp(w, 64, 8192); gl.h = std::clamp(h, 48, 8192);
    glBindTexture(GL_TEXTURE_2D, gl.color);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, gl.w, gl.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    agBindRenderbuffer(GL_RENDERBUFFER, gl.depth);
    agRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, gl.w, gl.h);
    agBindRenderbuffer(GL_RENDERBUFFER, 0);
    agBindFramebuffer(GL_FRAMEBUFFER, gl.fbo);
    agFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl.color, 0);
    agFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, gl.depth);
    const bool ok = agCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (!ok) printf("n64: the graphics card gives no picture of %d x %d\n", gl.w, gl.h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    ag::n64::sides::size(gl.w, gl.h);
    return ok;
}
int video_mode(int w, int h, int, int, int)
{
    if (!gl.context) {
        if (!SDL_WasInit(SDL_INIT_VIDEO) && SDL_InitSubSystem(SDL_INIT_VIDEO)) { printf("n64: %s\n", SDL_GetError()); return UNSUPPORTED; }
        // (the window's renderer is an OpenGL one: its context is the current one, and shares its textures)
        const bool share = gl.tex_id && SDL_GL_GetCurrentContext();
        for (int tries = share ? 2 : 1; tries && !gl.context; tries--) {
            gl.shared = tries == 2;
            SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, gl.shared);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, std::max(3, gl.asked[11])); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, gl.asked[11] > 3 ? gl.asked[12] : std::max(3, gl.asked[12]));
            if (!gl.win) gl.win = SDL_CreateWindow("Nintendo 64", 0, 0, 64, 64, SDL_WINDOW_HIDDEN | SDL_WINDOW_OPENGL);
            gl.context = gl.win ? SDL_GL_CreateContext(gl.win) : nullptr;
        }
        SDL_GL_ResetAttributes();
        if (!gl.context) { printf("n64: the graphics card has no OpenGL 3.3: %s\n", SDL_GetError()); return UNSUPPORTED; }
        SDL_GL_SetSwapInterval(0);
        bool all = true;
#define X(T, N) all &= (ag##N = (PFN##T##PROC)SDL_GL_GetProcAddress("gl" #N)) != nullptr;
        AG_GL(X)
#undef X
        if (!all) return UNSUPPORTED;
        printf("n64: %s, OpenGL %s%s\n", (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION), gl.shared ? ", straight to the window" : "");
        fflush(stdout);
    }
    return canvas(w, h) ? OK : UNSUPPORTED;
}
bool read_back()
{
    static std::vector<uint8_t> up, down;
    const SDL_Rect r = points();
    const size_t row = (size_t)r.w * 4;
    up.resize(row * (size_t)r.h); down.resize(up.size());
    {
        const Keep keep;
        agBindFramebuffer(GL_READ_FRAMEBUFFER, gl.fbo);
        glReadPixels(r.x, gl.h - r.y - r.h, r.w, r.h, GL_BGRA, GL_UNSIGNED_BYTE, up.data());
    }
    for (int y = 0; y < r.h; y++) memcpy(&down[row * (size_t)y], &up[row * (size_t)(r.h - 1 - y)], row);
    show(down.data(), (unsigned)r.w, (unsigned)r.h, row);
    return true;
}
int video_swap()
{
    gl.drawn = true;
    { const Keep keep; edge.look(gl.fbo, gl.w, gl.h); }
    if (!gl.shared) { read_back(); return OK; }
    const Keep keep;
    const SDL_Rect r = points();
    agBindFramebuffer(GL_READ_FRAMEBUFFER, gl.fbo);
    agBindFramebuffer(GL_DRAW_FRAMEBUFFER, gl.out);
    agFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl.tex_id, 0);
    // (upside down: OpenGL counts from the bottom, the renderer from the top)
    agBlitFramebuffer(r.x, gl.h - r.y - r.h, r.x + r.w, gl.h - r.y, 0, gl.th, gl.tw, 0, GL_COLOR_BUFFER_BIT, r.w == gl.tw && r.h == gl.th ? GL_NEAREST : GL_LINEAR);
    fine.picture();
    glFlush();
    return OK;
}
void no_picture()
{
    ag::n64::sides::gone(); edge.gone();
    if (gl.context) { own_context(); fine.gone(); SDL_GL_DeleteContext(gl.context); }
    if (gl.win) SDL_DestroyWindow(gl.win);
    gl.win = nullptr; gl.context = nullptr; gl.fbo = gl.out = gl.color = gl.depth = 0; gl.drawn = false; gl.told = 0;
}
VideoCalls video = {
    17, [] { return (int)OK; }, [] { return (int)OK; }, [](Size *, int *n) { *n = 0; return (int)UNSUPPORTED; }, [](Size, int *n, int *) { *n = 0; return (int)UNSUPPORTED; }, video_mode,
    [](int w, int h, int, int, int, int) { return video_mode(w, h, 0, 0, 0); }, [](const char *n) { return (void (*)())SDL_GL_GetProcAddress(n); },
    [](int what, int v) { if (what > 0 && what < 16) gl.asked[what] = v; return (int)OK; }, [](int what, int *v) { *v = what > 0 && what < 16 ? gl.asked[what] : 0; return (int)OK; },
    video_swap, [](const char *) { return (int)OK; }, [] { return (int)OK; }, [](int w, int h) { return canvas(w, h) ? (int)OK : (int)UNSUPPORTED; }, [] { return (uint32_t)gl.fbo; },
    [](int how) { return how ? (int)UNSUPPORTED : (int)OK; }, [](void **, void *) { return (int)UNSUPPORTED; }, [](const char ***, uint32_t *) { return (int)UNSUPPORTED; } };

// ---- the game on its own stack
void CALLBACK whole_game(void *)
{
    const int e = mupen.order(EXECUTE, 0, nullptr);
    if (no_show) printf("The game shows no picture\n");
    else if (e || !stopped) printf("The engine stopped by itself: %d\n", e);
    over = true;
    for (;;) SwitchToFiber(here);
}
// Its turn ends with a picture. A game that never comes to one would never end it, and nobody could close its window: after
// twenty seconds the engine is told to stop (which it lets another thread do)
void watch_it()
{
    uint32_t seen = 0;
    int same = 0;
    while (watching) {
        SDL_Delay(100);
        const uint32_t t = turns;
        same = t == seen && t & 1 ? same + 1 : 0;
        seen = t;
        if (same == 200) { no_show = true; mupen.order(STOP, 0, nullptr); }
    }
}
void one_picture()
{
    if (over) return;
    own_context();
    turns++;
    SwitchToFiber(there);
    turns++;
    if (over && !stopped) env(RETRO_ENVIRONMENT_SHUTDOWN, nullptr);
}
void n64_run()
{
    if (!there && opened) {
        if (!here) here = ConvertThreadToFiber(nullptr);
        there = CreateFiberEx(1 << 20, 16 << 20, 0, whole_game, nullptr);
        over = stopped = false;
        no_show = false;
        opens = closes = 0;
        if (!watching.exchange(true)) watch = std::thread(watch_it);
    }
    one_picture();
}
// The engine does it between two pictures, and a thread of its own writes the file. So the game gets its turn once, and then
// waits: else it would be a good half second further when the file is there
bool until(std::atomic<int> &done)
{
    const Uint64 a = SDL_GetPerformanceCounter();
    int turns_given = 0;
    for (int i = 0; i < 300 && !done && !over; i++) {
        one_picture(); turns_given++;
        for (int t = 0; t < (i < 2 ? 1500 : 5) && !done; t++) SDL_Delay(1);
    }
    if (getenv("AG_CORE_TEST_LOG")) printf("n64: a state took %.0f ms and %d pictures\n", (double)(SDL_GetPerformanceCounter() - a) * 1000 / (double)SDL_GetPerformanceFrequency(), turns_given);
    return done == 1;
}

// ---- its settings
void set(void *to, const char *name, int v) { mupen.set(to, name, AS_INT, &v); }
void set_bool(void *to, const char *name, int v) { mupen.set(to, name, AS_BOOL, &v); }
void set(void *to, const char *name, const std::string &v) { mupen.set(to, name, AS_TEXT, v.c_str()); }
void settings()
{
    void *c = nullptr;
    const std::string games = with.match ? with.saves : with.home + "/Save/Game";   // (where the games always kept theirs)
    std::error_code x;
    for (const std::string &d : { games, with.saves, with.home + "/Screenshots" }) fs::create_directories(fs::u8path(d), x);
    mupen.section("Core", &c);
    set_bool(c, "OnScreenDisplay", 0); set(c, "R4300Emulator", 2); set_bool(c, "NoCompiledJump", 0); set_bool(c, "DisableExtraMem", 0); set_bool(c, "EnableDebugger", 0);
    set(c, "CountPerOp", 0); set(c, "CountPerOpDenomPot", 0); set(c, "SiDmaDuration", -1); set(c, "SaveFilenameFormat", 1); set(c, "SaveDiskFormat", 1);
    set_bool(c, "AutoStateSlotIncrement", 0); set(c, "CurrentStateSlot", 0);
    set_bool(c, "RandomizeInterrupt", with.chance && !with.match);
    set(c, "SaveSRAMPath", games); set(c, "SaveStatePath", with.saves); set(c, "ScreenshotPath", with.home + "/Screenshots"); set(c, "SharedDataPath", engine + "/Data");
    mupen.section("Video-General", &c);
    set_bool(c, "Fullscreen", 0); set(c, "ScreenWidth", with.width); set(c, "ScreenHeight", with.height); set_bool(c, "VerticalSync", 0);
}
// The engine has a list of what single games need. In a match it is read here instead, without what would bring a part of the picture
// into the console's memory (below)
std::string from_list(const uint8_t *rom)
{
    const int turn = rom[0] == 0x37 ? 1 : rom[0] == 0x40 ? 3 : 0;   // (.v64, .n64: the bytes lie in another order)
    std::string name, lines, l;
    for (int i = 0x20; i < 0x34 && rom[i ^ turn]; i++) name += (char)toupper(rom[i ^ turn]);
    name.erase(name.find_last_not_of(' ') + 1);
    if (name.empty()) for (int i = 0x10; i < 0x14; i++) { char b[3]; snprintf(b, sizeof b, "%02X", rom[i ^ turn]); name += b; }
    std::ifstream f(fs::u8path(engine + "/Data/GLideN64.custom.ini"), std::ios::binary);
    for (bool here = false; std::getline(f, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (!l.empty() && l[0] == '[') {
            std::string is;
            for (size_t i = 1; i < l.size() && l[i] != ']'; i++)
                if (l[i] == '%' && i + 2 < l.size()) { is += (char)strtol(l.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; }
                else is += (char)toupper(l[i]);
            here = is == name;
        } else if (here && l.find('\\') != l.npos && l.find("ToRDRAM") == l.npos && l.find("fbInfoDisabled") == l.npos) lines += l + "\n";
    }
    return lines;
}
// GLideN64 has its own file. Nothing of the picture goes back into the console's memory in a match: two graphics cards do not draw
// exactly the same, and the scene is not as wide for everybody, which changes even what the engine works out itself (how far away
// things are: copyDepthToRDRAM 2). Games miss it for such things as the sun's glare behind a hill, or a television in the scene.
// What the engine does of its own accord for some games is stopped in ag_n64_sides.cpp, blind()
bool picture_settings(const std::string &file, const uint8_t *rom)
{
    std::string t = "[General]\nversion=29\nprofile=User\ntranslation=\n\n[User]\nversion=29\n";
    auto line = [&t](const char *name, int v) { t += std::string(name) + "=" + std::to_string(v) + "\n"; };
    line("video\\windowedWidth", with.width); line("video\\windowedHeight", with.height); line("video\\fullscreenWidth", with.width); line("video\\fullscreenHeight", with.height);
    line("video\\verticalSync", 0); line("video\\threadedVideo", 0); line("video\\multisampling", 0);
    line("generalEmulation\\enableShadersStorage", 1); line("generalEmulation\\enableCustomSettings", with.match ? 0 : 1);
    if (with.light) line("generalEmulation\\enableFragmentDepthWrite", 0);
    line("frameBufferEmulation\\enable", 1); line("frameBufferEmulation\\aspect", 3);   // (3: a picture wider than 4:3 shows more of the scene at its sides)
    line("frameBufferEmulation\\nativeResFactor", 0);
    // (2: what was drawn goes back while the card draws the next picture. 1 would wait for the card in every picture)
    line("frameBufferEmulation\\copyToRDRAM", with.match ? 0 : with.chance ? 2 : 1); line("frameBufferEmulation\\copyDepthToRDRAM", with.match ? 0 : 2);
    if (with.match) { line("frameBufferEmulation\\copyAuxToRDRAM", 0); line("frameBufferEmulation\\fbInfoDisabled", 1); t += from_list(rom); }
    if (const char *more = std::getenv("AG_N64_LINES")) for (const char *c = more; *c; c++) t += *c == ';' ? '\n' : *c;   // tests: other settings, "name=value;"
    std::ofstream f(fs::u8path(file), std::ios::binary);
    f << t;
    return !!f;
}

// ---- the plug
void nothing() {}
void n64_info(retro_system_info *i) { *i = { "mupen64plus", "RMG 0.9.1", "z64|n64|v64", false, true }; }
void n64_av(retro_system_av_info *a) { *a = av; }
void n64_port(unsigned p, unsigned device) { if (p < 4) { there_is[p] = device != RETRO_DEVICE_NONE; if (pads_of) pads_of[p].present = there_is[p]; } }
void n64_close()
{
    if (!over) {
        stopped = true;
        mupen.order(STOP, 0, nullptr);
        for (int i = 0; i < 600 && !over; i++) one_picture();
    }
    if (watching.exchange(false)) watch.join();
    if (opened) {
        for (const int part : { RSP, INPUT, AUDIO, GFX }) mupen.detach(part);
        mupen.order(ROM_CLOSE, 0, nullptr);
    }
    opened = false;
    pads_of = nullptr;
    no_picture();
}
void n64_end()
{
    if (glide.shutdown && gfx_lib) glide.shutdown();
    if (rsp.shutdown && rsp_lib) rsp.shutdown();
    if (started) mupen.shutdown();
    started = false;
    if (there) DeleteFiber(there);
    there = nullptr;
}
bool n64_load(const retro_game_info *g)
{
    if (!g || !g->data || g->size < 4096) return false;
    const std::string own = with.home + "/player";
    std::error_code x;
    fs::create_directories(fs::u8path(own), x);
    fs::create_directories(fs::u8path(with.home + "/Cache"), x);
    if (!ag::n64::sides::blind(with.match)) { printf("n64: no match with this engine\n"); return false; }
    if (!picture_settings(own + "/GLideN64.ini", (const uint8_t *)g->data)) { printf("n64: %s cannot be written\n", own.c_str()); return false; }
    if (const int e = mupen.startup(0x020106, own.c_str(), (engine + "/Data").c_str(), nullptr, said, nullptr, changed)) { printf("n64: the engine does not start (%d)\n", e); return false; }
    started = true;
    mupen.places(own.c_str(), (with.home + "/Cache").c_str());
    settings();
    if (mupen.video(&video)) return false;
    std::vector<uint8_t> rom((const uint8_t *)g->data, (const uint8_t *)g->data + g->size);
    if (mupen.order(ROM_OPEN, (int)rom.size(), rom.data())) return false;
    opened = true;
    RomSettings r{};
    mupen.order(ROM_SETTINGS, sizeof r, &r);
    // One fits into the controller: the one the game was made for. A new memory pak gets a number by the clock, which games
    // read: two sides of a match would never have the same one. Nothing is saved there anyway
    pak = r.rumble && (!r.mempak || with.match) ? RUMBLE_PAK : with.match ? NO_PAK : MEMORY_PAK;
    const uint8_t country = rom[0x3e] < 128 && rom[0] == 0x80 ? rom[0x3e] : rom[0x3f];
    const bool pal = strchr("DFIPSUXY", country) && country;
    av = {};
    av.geometry = { 320, 240, 8192, 8192, 4.f / 3 };
    av.timing = { pal ? 50.0 : 60.0, 32000 };
    if (glide.startup(lib, (void *)"GLideN64", said) || rsp.startup(lib, (void *)"RSP", said)) { printf("n64: a part of the engine does not start\n"); return false; }
    const HMODULE me = GetModuleHandleW(nullptr);
    for (const int part : { GFX, AUDIO, INPUT, RSP }) {
        attaching = part;
        if (const int e = mupen.attach(part, part == RSP ? rsp_lib : me)) { printf("n64: part %d does not fit (%d)\n", part, e); return false; }
    }
    int off = 0;
    mupen.order(STATE_SET, SPEED_LIMITER, &off);              // (the launcher keeps the time)
    return true;
}
std::string part_file() { return with.saves + "/n64 state.part"; }
size_t n64_save_size()    // it writes a file: that is the state
{
    const std::string f = part_file();
    std::error_code x;
    fs::remove(fs::u8path(f), x);
    state.clear();
    state_saved = 0;
    if (over || mupen.order(STATE_SAVE, 1, (void *)f.c_str()) || !until(state_saved)) return 0;
    { std::ifstream in(fs::u8path(f), std::ios::binary); state.assign(std::istreambuf_iterator<char>(in), {}); }
    fs::remove(fs::u8path(f), x);
    return state.size();
}
bool n64_save(void *to, size_t n) { if (state.empty() || n < state.size()) return false; memcpy(to, state.data(), state.size()); return true; }
bool n64_restore(const void *from, size_t n)
{
    const std::string f = part_file();
    { std::ofstream out(fs::u8path(f), std::ios::binary); if (!out.write((const char *)from, (std::streamsize)n)) return false; }
    state_loaded = 0;
    const bool ok = !over && !mupen.order(STATE_LOAD, 0, (void *)f.c_str()) && until(state_loaded);
    std::error_code x;
    fs::remove(fs::u8path(f), x);
    return ok;
}
void n64_reset() { mupen.order(RESET, 1, nullptr); }
size_t n64_memory_size(unsigned what) { return what == RETRO_MEMORY_SYSTEM_RAM && gi.rdram ? 8 << 20 : 0; }
void *n64_memory(unsigned what) { return what == RETRO_MEMORY_SYSTEM_RAM ? gi.rdram : nullptr; }
}

namespace ag::n64 {
void start(const Start &s) { with = s; }
bool open(const std::string &file, Plug &to)
{
    engine = fs::u8path(file).lexically_normal().parent_path().parent_path().generic_u8string();
    // (first what they share: the launcher's folder has files of the same names, which are not these)
    for (const char *f : { "SDL3.dll", "SDL3_net.dll", "libpng16-16.dll", "libminizip-1.dll", "libfreetype-6.dll", "Qt6Widgets.dll" }) if (!library(engine + "/" + f)) return false;
    lib = library(file);
    gfx_lib = lib ? library(engine + "/Plugin/GFX/mupen64plus-video-GLideN64.dll") : nullptr;
    if (gfx_lib && !sides::into(gfx_lib)) printf("n64: a wide picture stays as the engine draws it\n");
    rsp_lib = gfx_lib ? library(engine + "/Plugin/RSP/mupen64plus-rsp-hle.dll") : nullptr;
    if (!rsp_lib) return false;
    bool all = take(lib, mupen.startup, "CoreStartup") & take(lib, mupen.shutdown, "CoreShutdown") & take(lib, mupen.attach, "CoreAttachPlugin") & take(lib, mupen.detach, "CoreDetachPlugin") &
        take(lib, mupen.order, "CoreDoCommand") & take(lib, mupen.video, "CoreOverrideVidExt") & take(lib, mupen.section, "ConfigOpenSection") & take(lib, mupen.set, "ConfigSetParameter") &
        take(lib, mupen.places, "ConfigOverrideUserPaths");
    all &= take(gfx_lib, glide.version, "PluginGetVersion") & take(gfx_lib, glide.startup, "PluginStartup") & take(gfx_lib, glide.shutdown, "PluginShutdown") & take(gfx_lib, glide.initiate, "InitiateGFX") &
        take(gfx_lib, glide.open, "RomOpen") & take(gfx_lib, glide.closed, "RomClosed") & take(gfx_lib, glide.window, "ChangeWindow") & take(gfx_lib, glide.move, "MoveScreen") & take(gfx_lib, glide.dlist, "ProcessDList") &
        take(gfx_lib, glide.rdplist, "ProcessRDPList") & take(gfx_lib, glide.cfb, "ShowCFB") & take(gfx_lib, glide.update, "UpdateScreen") & take(gfx_lib, glide.status, "ViStatusChanged") &
        take(gfx_lib, glide.width, "ViWidthChanged") & take(gfx_lib, glide.screen, "ReadScreen2") & take(gfx_lib, glide.rendering, "SetRenderingCallback") & take(gfx_lib, glide.size, "ResizeVideoOutput") &
        take(gfx_lib, glide.fb_read, "FBRead") & take(gfx_lib, glide.fb_write, "FBWrite") & take(gfx_lib, glide.fb_info, "FBGetFrameBufferInfo");
    all &= take(rsp_lib, rsp.startup, "PluginStartup") & take(rsp_lib, rsp.shutdown, "PluginShutdown");
    to.init = nothing; to.deinit = n64_end; to.run = n64_run; to.reset = n64_reset; to.unload = n64_close; to.info = n64_info; to.av = n64_av; to.port = n64_port;
    to.environment = [](retro_environment_t f) { env = f; retro_pixel_format p = RETRO_PIXEL_FORMAT_XRGB8888; f(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &p); };
    to.video = [](retro_video_refresh_t f) { show = f; }; to.audio = [](retro_audio_sample_t) {}; to.audio_batch = [](retro_audio_sample_batch_t f) { sound = f; };
    to.poll = [](retro_input_poll_t) {}; to.state = [](retro_input_state_t) {};
    to.load = n64_load; to.save_size = n64_save_size; to.save = n64_save; to.restore = n64_restore; to.memory_size = n64_memory_size; to.memory = n64_memory;
    return all;
}

uint32_t hands(const pads::Pad &p)
{
    using namespace pads;
    static const Button is[14] = { RIGHT, LEFT, DOWN, UP, START, L2, WEST, SOUTH, kButtons, kButtons, kButtons, kButtons, R1, L1 };   // BUTTONS: the cross, Start, Z, B, A, four C buttons, R, L
    uint32_t v = 0;
    for (int i = 0; i < 14; i++) if (is[i] != kButtons && p.on(is[i])) v |= 1u << i;
    const int cx = p.stick[1][0], cy = p.stick[1][1];
    v |= (uint32_t)(cx > 16000) << 8 | (uint32_t)(cx < -16000) << 9 | (uint32_t)(cy > 16000) << 10 | (uint32_t)(cy < -16000) << 11;
    // The console's stick goes 85 steps out, and 69 each way in the corners of its eight-sided frame. A controller's goes
    // round in a circle, and is never quite still in the middle
    const double most = 85, corner = 69, dead = 0.09;
    double x = p.stick[0][0] / 32767.0, y = -p.stick[0][1] / 32767.0;
    const double pushed = std::hypot(x, y);
    if (pushed <= dead) return v;
    const double to = std::min(1.0, (pushed - dead) / (1 - dead)), steep = std::min(std::fabs(x), std::fabs(y)) / std::max(std::fabs(x), std::fabs(y));
    // (the frame's edge in this direction: a straight line from the end of an axis to a corner)
    const double along = most * corner / (corner + steep * (most - corner)), reach = along * std::hypot(1, steep);
    const int ix = (int)std::lround(x / pushed * to * reach), iy = (int)std::lround(y / pushed * to * reach);
    return v | (uint32_t)(uint8_t)(int8_t)std::clamp(ix, -85, 85) << 16 | (uint32_t)(uint8_t)(int8_t)std::clamp(iy, -85, 85) << 24;
}
void hold(int p, uint32_t v) { if (p >= 0 && p < 4) held[p] = v; }
bool shaking(int p) { return p >= 0 && p < 4 && shakes[p]; }

// (SDL changes texture settings in whichever OpenGL is current. If a game ever shows wrong textures, look here first: ag_3d.cpp hands
// the window's OpenGL back after every call for that reason)
SDL_Texture *picture(SDL_Window *, SDL_Renderer *ren, int w, int h)
{
    w = std::clamp(w, 64, 8192); h = std::clamp(h, 48, 8192);
    if (gl.context && !gl.shared) return nullptr;
    const double as = std::max(std::min(1.0, 480.0 / h), fine.part());   // (never coarser than twice what the console drew)
    w = std::max(64, (int)std::lround(w * as)); h = std::max(48, (int)std::lround(h * as));   // (the window's renderer makes it as large as it is shown)
    if (!gl.tex || gl.tw != w || gl.th != h) {
        SDL_RendererInfo i{};
        if (SDL_GetRendererInfo(ren, &i) || strcmp(i.name, "opengl")) return nullptr;
        SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
        GLint id = 0;
        if (!t || SDL_GL_BindTexture(t, nullptr, nullptr)) return nullptr;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &id);
        glClearColor(0, 0, 0, 1);
        SDL_GL_UnbindTexture(t);
        if (!id) { SDL_DestroyTexture(t); return nullptr; }
        const std::vector<uint32_t> black((size_t)w * (size_t)h, 0xff000000u);
        SDL_UpdateTexture(t, nullptr, black.data(), w * 4);
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE); SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
        if (gl.tex) {   // (the engine draws in the new size when the game goes on: in the menu the last picture stays, as high as the new one)
            SDL_Texture *const was = SDL_GetRenderTarget(ren);
            const int wide = (int)std::lround((double)gl.tw * h / gl.th);
            const SDL_Rect to = { (w - wide) / 2, 0, wide, h };
            if (!SDL_SetRenderTarget(ren, t)) { SDL_RenderCopy(ren, gl.tex, nullptr, &to); SDL_SetRenderTarget(ren, was); }
            SDL_DestroyTexture(gl.tex);
        }
        gl.tex = t; gl.tex_id = (GLuint)id; gl.tw = w; gl.th = h;
        gl.drawn = false;
    }
    // (the engine takes a size only while a game runs, and the first one comes before that: so it is told again until it does)
    const edges::Part part = edge.shown();
    w = std::min(8192, (int)std::lround(w / part.w)); h = std::min(8192, (int)std::lround(h / part.h));
    int size = w << 16 | h;
    if (size != gl.told && there && !over && !mupen.order(STATE_SET, VIDEO_SIZE, &size)) {
        gl.told = size;
        own_context();
        canvas(w, h);   // (GLideN64 only counts with the new size: what it draws on is ours to change)
    }
    return gl.tex;
}
edges::Part shown() { return edge.shown(); }
void took(double seconds, double turn) { fine.took(seconds * 1000, turn * 1000); }
bool weak_card()
{
    DISPLAY_DEVICEW d{}; d.cb = sizeof d;
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &d, 0); i++, d = {}, d.cb = sizeof d) {
        if (!(d.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)) continue;
        const std::wstring n = d.DeviceString;
        const auto has = [&n](const wchar_t *w) { return n.find(w) != n.npos; };
        return (has(L"Intel") && !has(L"Arc")) || (has(L"Radeon") && has(L"Graphics"));
    }
    return false;
}
int coarser() { return fine.step; }
void coarser(int step) { if (step > 0 && step < Fine::kSteps && !fine.changes) fine.step = step; }
std::string card() { char t[160]; snprintf(t, sizeof t, "a picture takes %.1f ms, the card %.1f ms behind, drawn at %.0f %%, changed %d times", fine.work, fine.lag, fine.part() * 100, fine.changes); return t; }
void shown(const edges::Part &p) { edge.shown(p); }
bool read() { if (!gl.context || !gl.fbo) return false; own_context(); return read_back(); }

uint32_t Wire::with(uint32_t before, uint16_t part)
{
    if (!(part & 0x8000)) return (before & 0xffff0000u) | (part & 0x3fffu);
    const int v = part & 0x7fff;
    return (before & 0xffffu) | (uint32_t)(uint8_t)(int8_t)(v / 181 - 90) << 16 | (uint32_t)(uint8_t)(int8_t)(v % 181 - 90) << 24;
}
uint16_t Wire::pack(uint32_t value)
{
    const uint16_t buttons = (uint16_t)((value & 0x3fffu) | tapped), stick = (uint16_t)(0x8000 | (((int8_t)(value >> 16) + 90) * 181 + (int8_t)(value >> 24) + 90));
    const bool moved = (with(sent, stick) ^ sent) >> 16, pressed = (sent & 0x3fffu) != buttons;
    // (buttons that had to wait for the stick go next, whatever the stick does; a button that was only tapped is not lost)
    const bool first = moved && !(pressed && waited);
    const uint16_t part = first ? stick : buttons;
    if (first) { tapped |= value & 0x3fffu; waited = pressed; } else { tapped = 0; waited = false; }
    sent = with(sent, part);
    return part;
}
uint32_t Wire::came(uint16_t part) { return now = with(now, part); }
}

// ---- what mupen64plus asks this program for, by these names
#define AG_PART __declspec(dllexport)
extern "C" {
AG_PART int PluginGetVersion(int *type, int *version, int *api, const char **name, int *can)
{
    if (attaching == GFX) return glide.version(type, version, api, name, can);
    if (type) *type = attaching;
    if (version) *version = 0x010000;
    if (api) *api = attaching == AUDIO ? 0x020000 : 0x020101;
    if (name) *name = "Arcade Games";
    if (can) *can = 0;
    return OK;
}
AG_PART int RomOpen(void) { return opens++ ? 1 : glide.open(); }                  // (the picture's comes first)
AG_PART void RomClosed(void) { if (++closes == 3) glide.closed(); }              // (and is closed last)
// the controls
AG_PART void InitiateControllers(ControlInfo i)
{
    pads_of = i.controls;
    for (int p = 0; p < 4; p++) pads_of[p] = { there_is[p], 0, pak, 0 };
}
AG_PART void GetKeys(int p, uint32_t *keys) { *keys = p >= 0 && p < 4 ? held[p] : 0; }
AG_PART void ControllerCommand(int p, uint8_t *c) { if (p >= 0 && p < 4 && c && c[2] == 3 && c[3] == 0xc0) shakes[p] = c[5] != 0; }   // (what goes to the motor)
AG_PART void ReadController(int, uint8_t *) {}
AG_PART void SDL_KeyDown(int, int) {}
AG_PART void SDL_KeyUp(int, int) {}
// the sound
AG_PART int InitiateAudio(AudioInfo i) { ai = i; return 1; }
AG_PART void AiDacrateChanged(int system)
{
    const double clock = system == 1 ? 49656530 : system == 2 ? 48628316 : 48681812, rate = std::round(clock / ((double)*ai.rate + 1));
    if (rate == av.timing.sample_rate || rate < 4000 || rate > 96000) return;
    av.timing.sample_rate = rate;
    env(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &av);
}
AG_PART void AiLenChanged(void)
{
    static std::vector<int16_t> out;
    const uint32_t from = *ai.address & 0xfffff8, n = (*ai.length & 0x3fff8) / 4;
    if (!n || from + n * 4 > 8u << 20) return;
    const auto *w = (const uint32_t *)(ai.rdram + from);
    out.resize(n * 2);
    for (uint32_t i = 0; i < n; i++) { out[2 * i] = (int16_t)(w[i] >> 16); out[2 * i + 1] = (int16_t)w[i]; }
    sound(out.data(), n);
}
AG_PART void ProcessAList(void) {}
AG_PART void SetSpeedFactor(int) {}
AG_PART void VolumeUp(void) {}
AG_PART void VolumeDown(void) {}
AG_PART int VolumeGetLevel(void) { return 100; }
AG_PART void VolumeSetLevel(int) {}
AG_PART void VolumeMute(void) {}
AG_PART const char *VolumeGetString(void) { return "100%"; }
// the picture: GLideN64's, and after each one of the television the launcher's turn
AG_PART int InitiateGFX(GfxInfo i) { gi = i; return glide.initiate(i); }
AG_PART void ChangeWindow(void) { glide.window(); }
AG_PART void MoveScreen(int x, int y) { glide.move(x, y); }
AG_PART void ProcessDList(void) { ag::n64::sides::list(gi.rdram, (const uint8_t *)gi.more[0]); glide.dlist(); ag::n64::sides::list_end(); }   // (more[0]: DMEM)
AG_PART void ProcessRDPList(void) { glide.rdplist(); }
AG_PART void ShowCFB(void) { glide.cfb(); }
AG_PART void UpdateScreen(void) { ag::n64::sides::update(true); glide.update(); ag::n64::sides::update(false); SwitchToFiber(here); }
AG_PART void ViStatusChanged(void) { glide.status(); }
AG_PART void ViWidthChanged(void) { glide.width(); }
AG_PART void ReadScreen2(void *to, int *w, int *h, int front) { glide.screen(to, w, h, front); }
AG_PART void SetRenderingCallback(void (*f)(int)) { glide.rendering(f); }
AG_PART void ResizeVideoOutput(int w, int h) { glide.size(w, h); }
AG_PART void FBRead(uint32_t at) { glide.fb_read(at); }
AG_PART void FBWrite(uint32_t at, uint32_t size) { glide.fb_write(at, size); }
AG_PART void FBGetFrameBufferInfo(void *to) { glide.fb_info(to); }
}
