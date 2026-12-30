// SPDX-License-Identifier: GPL-3.0-only
// See ag_3d.h.
#include "ag_3d.h"
#include <SDL_opengl.h>
#include <SDL_opengl_glext.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ag::card {
namespace {
retro_hw_render_callback wants;                  // as the engine asked
bool asked, running;                             // running: it was told that its OpenGL is there
std::string reason;
Plug real;                                       // the engine's own functions, behind plug()
struct {
    SDL_Window *win, *window; SDL_GLContext context, windows;   // window, windows: the launcher's window and its renderer's
    GLuint fbo, color, depth; int w, h;          // where the engine draws, as large as it may ever want
    GLuint from, to;                             // for copying, one picture to another
    GLuint last; int lw, lh;                     // its last picture, the right way up and just as large as it is
    SDL_Texture *tex; GLuint tex_id; int tw, th; // the same, where the window's renderer can use it
    bool share, fresh;                           // fresh: `last` is newer than `tex`
} gl;

#define AG_GL(X) X(GLGENFRAMEBUFFERS, GenFramebuffers) X(GLDELETEFRAMEBUFFERS, DeleteFramebuffers) X(GLBINDFRAMEBUFFER, BindFramebuffer) X(GLFRAMEBUFFERTEXTURE2D, FramebufferTexture2D) \
    X(GLFRAMEBUFFERRENDERBUFFER, FramebufferRenderbuffer) X(GLGENRENDERBUFFERS, GenRenderbuffers) X(GLBINDRENDERBUFFER, BindRenderbuffer) \
    X(GLRENDERBUFFERSTORAGE, RenderbufferStorage) X(GLBLITFRAMEBUFFER, BlitFramebuffer) X(GLCHECKFRAMEBUFFERSTATUS, CheckFramebufferStatus) X(GLBINDBUFFER, BindBuffer)
#define X(T, N) PFN##T##PROC c##N;
AG_GL(X)
#undef X

void own() { if (gl.context && SDL_GL_GetCurrentContext() != gl.context) SDL_GL_MakeCurrent(gl.win, gl.context); }
// The engine's turn; after it the window's OpenGL is the current one again. (SDL sets some things of a texture in whichever is
// the current one, and the engine would find them changed)
void windows_turn() { if (gl.windows) SDL_GL_MakeCurrent(gl.window, gl.windows); }
struct Turn {
    const bool back = SDL_GL_GetCurrentContext() != gl.context;   // (no: the engine called, and its turn goes on)
    Turn() { own(); }
    ~Turn() { if (back) windows_turn(); }
};
// The engine remembers what it has bound: it finds everything as it left it
struct Keep {
    GLint draw = 0, read = 0, texture = 0, buffer = 0, pack = 0, unpack = 0, row = 0, align = 4, rows = 0, points = 0;
    GLboolean scissor;
    GLfloat clear[4];
    Keep()
    {
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw); glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read); glGetIntegerv(GL_RENDERBUFFER_BINDING, &buffer);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture); glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack); glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack);
        glGetIntegerv(GL_PACK_ROW_LENGTH, &row); glGetIntegerv(GL_PACK_ALIGNMENT, &align); glGetIntegerv(GL_PACK_SKIP_ROWS, &rows); glGetIntegerv(GL_PACK_SKIP_PIXELS, &points);
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
        scissor = glIsEnabled(GL_SCISSOR_TEST);
        if (scissor) glDisable(GL_SCISSOR_TEST);
        if (pack) cBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        if (unpack) cBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        glPixelStorei(GL_PACK_ROW_LENGTH, 0); glPixelStorei(GL_PACK_ALIGNMENT, 4); glPixelStorei(GL_PACK_SKIP_ROWS, 0); glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    }
    ~Keep()
    {
        cBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)draw); cBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read); cBindRenderbuffer(GL_RENDERBUFFER, (GLuint)buffer);
        glBindTexture(GL_TEXTURE_2D, (GLuint)texture);
        if (pack) cBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)pack);
        if (unpack) cBindBuffer(GL_PIXEL_UNPACK_BUFFER, (GLuint)unpack);
        glPixelStorei(GL_PACK_ROW_LENGTH, row); glPixelStorei(GL_PACK_ALIGNMENT, align); glPixelStorei(GL_PACK_SKIP_ROWS, rows); glPixelStorei(GL_PACK_SKIP_PIXELS, points);
        glClearColor(clear[0], clear[1], clear[2], clear[3]);
        if (scissor) glEnable(GL_SCISSOR_TEST);
    }
};
void close()
{
    if (gl.context) { SDL_GL_MakeCurrent(gl.win, nullptr); SDL_GL_DeleteContext(gl.context); }
    if (gl.win) SDL_DestroyWindow(gl.win);
    gl = {};                                     // (tex goes with the window's renderer)
}
bool open(bool share)   // an OpenGL as the engine asked for; share: with the one that is the current one
{
    const bool core = wants.context_type == RETRO_HW_CONTEXT_OPENGL_CORE;
    if (!gl.win) {
        gl.win = SDL_CreateWindow("Arcade Games", 0, 0, 64, 64, SDL_WINDOW_HIDDEN | SDL_WINDOW_OPENGL);
        if (!gl.win) { printf("3d: %s\n", SDL_GetError()); return false; }
    }
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, share);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, core ? SDL_GL_CONTEXT_PROFILE_CORE : SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
    if (core) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, (int)std::max(3u, wants.version_major));
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, wants.version_major > 3 ? (int)wants.version_minor : (int)std::max(wants.version_major == 3 ? wants.version_minor : 0u, 2u));
    }
    gl.context = SDL_GL_CreateContext(gl.win);
    SDL_GL_ResetAttributes();
    gl.share = share && gl.context;
    return gl.context != nullptr;
}
bool canvas(int w, int h)
{
    const Keep keep;
    GLint limit = 4096;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    if (!gl.fbo) { cGenFramebuffers(1, &gl.fbo); cGenFramebuffers(1, &gl.from); cGenFramebuffers(1, &gl.to); cGenRenderbuffers(1, &gl.depth); glGenTextures(1, &gl.color); glGenTextures(1, &gl.last); }
    gl.w = std::clamp(w, 64, (int)limit); gl.h = std::clamp(h, 64, (int)limit);
    glBindTexture(GL_TEXTURE_2D, gl.color);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, gl.w, gl.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    cBindFramebuffer(GL_FRAMEBUFFER, gl.fbo);
    cFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl.color, 0);
    if (wants.depth) {                           // (depth and stencil together: a card always has the two as one)
        cBindRenderbuffer(GL_RENDERBUFFER, gl.depth);
        cRenderbufferStorage(GL_RENDERBUFFER, wants.stencil ? GL_DEPTH24_STENCIL8 : GL_DEPTH_COMPONENT24, gl.w, gl.h);
        cFramebufferRenderbuffer(GL_FRAMEBUFFER, wants.stencil ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gl.depth);
    }
    const bool ok = cCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (!ok) printf("3d: the graphics card gives no picture of %d x %d\n", gl.w, gl.h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    return ok;
}
uintptr_t RETRO_CALLCONV framebuffer() { return gl.fbo; }
retro_proc_address_t RETRO_CALLCONV address(const char *name)
{
    auto f = (retro_proc_address_t)SDL_GL_GetProcAddress(name);
#ifdef _WIN32
    // (Windows gives the oldest functions, those of OpenGL 1.1, only from its own library)
    static void *const old = SDL_LoadObject("opengl32.dll");
    if (!f && old) f = (retro_proc_address_t)SDL_LoadFunction(old, name);
#endif
    return f;
}
}

bool ask(retro_hw_render_callback &e)
{
    if (e.context_type != RETRO_HW_CONTEXT_OPENGL && e.context_type != RETRO_HW_CONTEXT_OPENGL_CORE) {   // (it may ask for another one next)
        printf("3d: the engine asks for a kind of 3D that is not here (%d)\n", (int)e.context_type);
        return false;
    }
    close();
    wants = e;
    const bool core = e.context_type == RETRO_HW_CONTEXT_OPENGL_CORE;
    const std::string version = core && e.version_major >= 3 ? std::to_string(e.version_major) + "." + std::to_string(e.version_minor) : "3.0";
    static const char *const without = getenv("AG_CORE_TEST_NO_3D");   // test: a PC without a usable graphics card
    bool ok = !without && (SDL_WasInit(SDL_INIT_VIDEO) || !SDL_InitSubSystem(SDL_INIT_VIDEO)) && open(false);
    if (ok) {
#define X(T, N) ok &= (c##N = (PFN##T##PROC)SDL_GL_GetProcAddress("gl" #N)) != nullptr;
        AG_GL(X)
#undef X
        printf("3d: %s, OpenGL %s\n", (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION));
    }
    if (!ok) {
        close();
        asked = false;
        reason = "This game needs a graphics card with OpenGL " + version + ". This PC has none, or its graphics driver is too old: a new driver from the maker of the graphics card may help.";
        printf("%s\n", reason.c_str());
        return false;
    }
    reason.clear();
    e.get_current_framebuffer = framebuffer;
    e.get_proc_address = address;
    wants = e;
    return asked = true;
}
bool on() { return asked; }
bool straight() { return gl.share; }
const std::string &why() { return reason; }

void plug(Plug &e)
{
    if (!asked) return;
    real = e;
    e.run = []() { const Turn t; real.run(); };
    e.reset = []() { const Turn t; real.reset(); };
    e.save = [](void *to, size_t n) { const Turn t; return real.save(to, n); };
    e.restore = [](const void *from, size_t n) { const Turn t; return real.restore(from, n); };
    e.save_size = []() { const Turn t; return real.save_size(); };
    e.unload = []() {
        const Turn t;
        if (running && wants.context_destroy) wants.context_destroy();
        running = false;
        own();                                   // (it may have put its own away)
        real.unload();
    };
    e.deinit = []() { own(); real.deinit(); close(); asked = false; };
}
bool start(SDL_Renderer *ren, const retro_game_geometry &most)
{
    if (!asked) return true;
    SDL_RendererInfo i{};
    const bool share = !getenv("AG_CORE_TEST_READ_BACK");   // (test: as if the two could not share)
    if (ren && !SDL_GetRendererInfo(ren, &i) && !strcmp(i.name, "opengl")) {
        // the window's OpenGL becomes the current one, and the engine gets one that shares its pictures
        SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 16, 16);
        if (t && !SDL_GL_BindTexture(t, nullptr, nullptr)) {
            SDL_GL_UnbindTexture(t);
            const SDL_GLContext before = gl.context;
            gl.windows = SDL_GL_GetCurrentContext();
            gl.window = SDL_RenderGetWindow(ren);
            if (gl.windows == before) gl.windows = nullptr;
            if (share && gl.windows) {
                if (open(true)) SDL_GL_DeleteContext(before);
                else gl.context = before;
            }
        }
        if (t) SDL_DestroyTexture(t);
    }
    own();
    SDL_GL_SetSwapInterval(0);                   // (its window is never shown: nothing waits for the screen there)
    if (!canvas((int)std::max(most.max_width, most.base_width), (int)std::max(most.max_height, most.base_height))) {
        reason = "The graphics card has no room for this game's picture.";
        return false;
    }
    printf("3d: the engine draws into %d x %d, %s\n", gl.w, gl.h, gl.share ? "straight to the window" : "read back");
    fflush(stdout);
    running = true;
    if (wants.context_reset) wants.context_reset();
    windows_turn();
    return true;
}
void size(const retro_game_geometry &most)
{
    const int w = (int)std::max(most.max_width, most.base_width), h = (int)std::max(most.max_height, most.base_height);
    if (!running || (w <= gl.w && h <= gl.h)) return;
    const Turn turn;
    canvas(std::max(w, gl.w), std::max(h, gl.h));   // (the same name, so the engine goes on drawing there)
}
bool drawn(const void *data, unsigned w, unsigned h)
{
    if (!asked || !running || data != RETRO_HW_FRAME_BUFFER_VALID || !w || !h) return false;
    const Turn turn;
    const int pw = std::min((int)w, gl.w), ph = std::min((int)h, gl.h);
    const Keep keep;
    glBindTexture(GL_TEXTURE_2D, gl.last);
    if (gl.lw != pw || gl.lh != ph) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, gl.lw = pw, gl.lh = ph, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    cBindFramebuffer(GL_READ_FRAMEBUFFER, gl.fbo);
    cBindFramebuffer(GL_DRAW_FRAMEBUFFER, gl.to);
    cFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl.last, 0);
    // (OpenGL counts from the bottom, the renderer from the top; some engines draw from the top themselves)
    const bool up = wants.bottom_left_origin;
    cBlitFramebuffer(0, 0, pw, ph, 0, up ? ph : 0, pw, up ? 0 : ph, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    gl.fresh = true;
    return true;
}
SDL_Texture *picture(SDL_Renderer *ren, int &w, int &h)
{
    if (!gl.share || !gl.lw) return nullptr;
    if (!gl.tex || gl.tw != gl.lw || gl.th != gl.lh) {
        SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, gl.lw, gl.lh);
        GLint id = 0;
        if (t && !SDL_GL_BindTexture(t, nullptr, nullptr)) { glGetIntegerv(GL_TEXTURE_BINDING_2D, &id); SDL_GL_UnbindTexture(t); }
        if (!id) { if (t) SDL_DestroyTexture(t); gl.share = false; return nullptr; }   // (then it is read back)
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
        if (gl.tex) SDL_DestroyTexture(gl.tex);
        glFlush();
        gl.tex = t; gl.tex_id = (GLuint)id; gl.tw = gl.lw; gl.th = gl.lh;
        gl.fresh = true;
    }
    if (gl.fresh) {
        const Turn turn;
        const Keep keep;
        cBindFramebuffer(GL_READ_FRAMEBUFFER, gl.from);
        cFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl.last, 0);
        cBindFramebuffer(GL_DRAW_FRAMEBUFFER, gl.to);
        cFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl.tex_id, 0);
        cBlitFramebuffer(0, 0, gl.lw, gl.lh, 0, 0, gl.lw, gl.lh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glFlush();
        gl.fresh = false;
    }
    w = gl.tw; h = gl.th;
    return gl.tex;
}
bool read(std::vector<uint8_t> &points, int &w, int &h)
{
    if (!gl.context || !gl.lw) return false;
    const Turn turn;
    const Keep keep;
    w = gl.lw; h = gl.lh;
    points.resize((size_t)w * (size_t)h * 4);
    cBindFramebuffer(GL_READ_FRAMEBUFFER, gl.from);
    cFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl.last, 0);
    glReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, points.data());
    for (size_t i = 3; i < points.size(); i += 4) points[i] = 0;   // (what an engine leaves there is no colour)
    return true;
}
}
