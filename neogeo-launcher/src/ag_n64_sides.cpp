// SPDX-License-Identifier: GPL-3.0-only
// See ag_n64_sides.h.
#include "ag_n64_sides.h"
#include <SDL.h>
#include <SDL_opengl.h>
#include <SDL_opengl_glext.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

namespace {
#define AG_GL(X) X(GLGENFRAMEBUFFERS, GenFramebuffers) X(GLDELETEFRAMEBUFFERS, DeleteFramebuffers) X(GLFRAMEBUFFERTEXTURE2D, FramebufferTexture2D) X(GLBLITFRAMEBUFFER, BlitFramebuffer) \
    X(GLGETFRAMEBUFFERATTACHMENTPARAMETERIV, GetFramebufferAttachmentParameteriv) X(GLACTIVETEXTURE, ActiveTexture) X(GLCREATESHADER, CreateShader) X(GLSHADERSOURCE, ShaderSource) \
    X(GLCOMPILESHADER, CompileShader) X(GLGETSHADERIV, GetShaderiv) X(GLCREATEPROGRAM, CreateProgram) X(GLATTACHSHADER, AttachShader) X(GLLINKPROGRAM, LinkProgram) X(GLGETPROGRAMIV, GetProgramiv) \
    X(GLDELETESHADER, DeleteShader) X(GLUSEPROGRAM, UseProgram) X(GLGETUNIFORMLOCATION, GetUniformLocation) X(GLUNIFORM1I, Uniform1i) X(GLUNIFORM4F, Uniform4f) \
    X(GLGENVERTEXARRAYS, GenVertexArrays) X(GLBINDVERTEXARRAY, BindVertexArray) X(GLGETUNIFORMFV, GetUniformfv) X(GLGETATTRIBLOCATION, GetAttribLocation) \
    X(GLGETVERTEXATTRIBIV, GetVertexAttribiv) X(GLGETVERTEXATTRIBPOINTERV, GetVertexAttribPointerv) X(GLBINDBUFFER, BindBuffer) X(GLGETBUFFERPOINTERV, GetBufferPointerv)
#define X(T, N) PFN##T##PROC ag##N;
AG_GL(X)
#undef X
struct { decltype(&glDrawArrays) arrays; decltype(&glScissor) scissor; decltype(&glViewport) viewport; decltype(&wglGetProcAddress) proc; PFNGLBINDFRAMEBUFFERPROC bind; } real;   // where the engine's calls went before

struct Buffer {             // one the engine draws on
    GLuint tex = 0;
    int w = 0, h = 0, size = 0;
    bool picture = false;   // as large as the screen
    bool shown = false;     // it was, since it was drawn on the last time: the next thing drawn on it starts a new picture
    unsigned list = 0;      // the last list that drew on it
    int nth = 0, flat = 0;  // of that list's buffers; its rectangles so far
    bool solid = false;     // the picture has a 3D scene, over its whole width
    bool parts = false;     // ...or several, side by side
};
std::map<GLuint, Buffer> buffers;
GLuint on_id, last_id;
Buffer *on, *last;          // drawn on now; the last one with a scene
unsigned lists;
int W, H, sizes, seen;      // seen: buffers of this list so far
double scale = 1;           // how wide the console's picture is in this one
bool wide, listing, updating, able, tried;
bool narrow;                // what is drawn now is only for a part of the width
const bool said = getenv("AG_CORE_TEST_LOG") != nullptr;
struct { int x0 = 1 << 20, y0 = 1 << 20, x1 = 0, y1 = 0; } area;   // of a picture W wide and so high: what the game draws on
std::vector<std::vector<uint8_t>> pieces;   // for each buffer of the list: which of its first rectangles make up a background
// Several scenes side by side are that many players at one screen. The engine draws each as narrow as it was on a television, near
// the middle, and cuts off what it has beyond that. Here each gets its share of the whole width, so it shows more at both sides, as
// a single scene does
struct View { double x0, y0, x1, y1; };     // in the console's points
std::vector<View> views;                    // of this list
bool split;                                 // it has several
int across_all;                             // so many points is the picture wide
struct Rect { int x, y, w, h; bool operator==(const Rect &r) const { return x == r.x && y == r.y && w == r.w && h == r.h; } };
struct { Rect scissor, viewport; } told, is;   // as the engine has asked for them; as they are
struct { GLuint program, vao, fbo[2], tex[2]; int w, h; GLint now, middle, size, edge; } own;
const float NONE[3] = { 2 / 255.f, 0, 1 / 255.f };   // stands at the sides where nothing was drawn. As good as black, and no colour of the console's
enum { MW = 768, MH = 576 };                         // a smaller copy of the middle

// ---- everything as the engine left it: it remembers what it has set, and does not set it again
struct Keep {
    GLint draw, read, program, vao, unit, tex[2], view[4], box[4];
    GLfloat clear[4];
    GLboolean mask[4], on[5];
    static constexpr GLenum what[5] = { GL_SCISSOR_TEST, GL_BLEND, GL_DEPTH_TEST, GL_CULL_FACE, GL_CLIP_DISTANCE0 };
    explicit Keep(bool all) : all(all)
    {
        glGetIntegerv(GL_SCISSOR_BOX, box); glGetFloatv(GL_COLOR_CLEAR_VALUE, clear); glGetBooleanv(GL_COLOR_WRITEMASK, mask);
        for (int i = 0; i < 5; i++) on[i] = i < (all ? 5 : 1) ? glIsEnabled(what[i]) : GL_FALSE;
        if (!all) return;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw); glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read); glGetIntegerv(GL_CURRENT_PROGRAM, &program); glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_VIEWPORT, view); glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
        for (int i = 0; i < 2; i++) { agActiveTexture(GL_TEXTURE0 + (GLenum)i); glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex[i]); }
        for (int i = 1; i < 5; i++) if (on[i]) glDisable(what[i]);
    }
    ~Keep()
    {
        glScissor(box[0], box[1], box[2], box[3]); glClearColor(clear[0], clear[1], clear[2], clear[3]); glColorMask(mask[0], mask[1], mask[2], mask[3]);
        for (int i = 0; i < (all ? 5 : 1); i++) if (on[i]) glEnable(what[i]); else glDisable(what[i]);
        if (!all) return;
        for (int i = 0; i < 2; i++) { agActiveTexture(GL_TEXTURE0 + (GLenum)i); glBindTexture(GL_TEXTURE_2D, (GLuint)tex[i]); }
        agActiveTexture((GLenum)unit); agUseProgram((GLuint)program); agBindVertexArray((GLuint)vao);
        glViewport(view[0], view[1], view[2], view[3]);
        real.bind(GL_DRAW_FRAMEBUFFER, (GLuint)draw); real.bind(GL_READ_FRAMEBUFFER, (GLuint)read);
    }
    bool all;
};
GLuint shader(GLenum kind, const char *text)
{
    const GLuint s = agCreateShader(kind);
    agShaderSource(s, 1, &text, nullptr); agCompileShader(s);
    GLint ok = 0;
    agGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    return ok ? s : 0;
}
// Where nothing was drawn at the sides, the edge of the middle goes on: the sky, the dark, the lines of a film
bool tools(int w, int h)
{
    if (!own.program) {
        const GLuint v = shader(GL_VERTEX_SHADER, "#version 330 core\nvoid main() { gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0); }\n");
        const GLuint f = shader(GL_FRAGMENT_SHADER, "#version 330 core\nuniform sampler2D now, middle;\nuniform vec4 size;\nuniform vec4 edge;\nout vec4 color;\nconst vec3 nothing = vec3(2.0, 0.0, 1.0) / 255.0;\nvoid main()\n{\n"
            "    vec3 is = texelFetch(now, ivec2(gl_FragCoord.xy), 0).rgb;\n    if (any(greaterThan(abs(is - nothing), vec3(0.002)))) discard;\n"
            "    float y = gl_FragCoord.y / size.y;\n    vec3 sum = vec3(0.0);\n"
            "    for (int i = 0; i < 6; i++) sum += texture(middle, vec2(edge.x + edge.y * (0.006 + 0.004 * float(i)), y + (float(i % 3) - 1.0) * 0.003)).rgb;\n    color = vec4(sum / 6.0, 1.0);\n}\n");
        if (!v || !f) return false;
        own.program = agCreateProgram();
        agAttachShader(own.program, v); agAttachShader(own.program, f); agLinkProgram(own.program); agDeleteShader(v); agDeleteShader(f);
        GLint ok = 0;
        agGetProgramiv(own.program, GL_LINK_STATUS, &ok);
        if (!ok) return false;
        own.now = agGetUniformLocation(own.program, "now"); own.middle = agGetUniformLocation(own.program, "middle"); own.size = agGetUniformLocation(own.program, "size"); own.edge = agGetUniformLocation(own.program, "edge");
        agGenVertexArrays(1, &own.vao); agGenFramebuffers(2, own.fbo); glGenTextures(2, own.tex);
    }
    if (own.w == w && own.h == h) return true;
    for (int i = 0; i < 2; i++) {
        glBindTexture(GL_TEXTURE_2D, own.tex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, i ? MW : w, i ? MH : h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, i ? GL_LINEAR : GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, i ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        real.bind(GL_DRAW_FRAMEBUFFER, own.fbo[i]);
        agFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, own.tex[i], 0);
    }
    own.w = w; own.h = h;
    return true;
}
int left_of(const Buffer &b) { return (int)std::lround(b.w * (1 - scale) / 2); }
void fill(GLuint id, const Buffer &b)
{
    const Keep keep(true);
    if (!tools(b.w, b.h)) { able = false; return; }
    const int l = split ? 0 : left_of(b), r = b.w - l;
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    real.bind(GL_READ_FRAMEBUFFER, id);
    real.bind(GL_DRAW_FRAMEBUFFER, own.fbo[0]);
    if (split) agBlitFramebuffer(0, 0, b.w, b.h, 0, 0, b.w, b.h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    else {
        agBlitFramebuffer(0, 0, l, b.h, 0, 0, l, b.h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        agBlitFramebuffer(r, 0, b.w, b.h, r, 0, b.w, b.h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    real.bind(GL_DRAW_FRAMEBUFFER, own.fbo[1]);
    agBlitFramebuffer(l, 0, r, b.h, 0, 0, MW, MH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    real.bind(GL_DRAW_FRAMEBUFFER, id);
    agUseProgram(own.program); agBindVertexArray(own.vao);
    agActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, own.tex[0]); agActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, own.tex[1]);
    agUniform1i(own.now, 0); agUniform1i(own.middle, 1); agUniform4f(own.size, (float)b.w, (float)b.h, 0, 0);
    glViewport(0, 0, b.w, b.h);
    glEnable(GL_SCISSOR_TEST);
    // (from .. to: the strip; edge: where in the copy its colours are, and which way the picture lies from there)
    auto strip = [&](int from, int to, int y, int h, double edge, float way) {
        if (to <= from || h <= 0) return;
        agUniform4f(own.edge, (float)edge, way, 0, 0);
        glScissor(from, y, to - from, h); real.arrays(GL_TRIANGLES, 0, 3);
    };
    if (split) {
        const double k = (double)b.w / across_all;
        for (const View &v : views) {
            const int x0 = (int)std::lround(v.x0 * k), x1 = (int)std::lround(v.x1 * k), y = (int)std::lround(v.y0 * k), h = (int)std::lround(v.y1 * k) - y, side = (int)std::lround((x1 - x0) * (1 - scale) / 2);
            strip(x0, x0 + side, y, h, (double)(x0 + side) / b.w, 1);
            strip(x1 - side, x1, y, h, (double)(x1 - side) / b.w, -1);
        }
        return;
    }
    // (the console's own edge is black: the picture begins behind it)
    const bool known = area.x1 > area.x0;
    const int y = known ? area.y0 : 0, high = known ? area.y1 - area.y0 : b.h;
    strip(known ? std::min(area.x0, l) : 0, l, y, high, known ? (double)area.x0 / b.w : 0, 1);
    strip(r, known ? std::max(area.x1, r) : b.w, y, high, known ? (double)area.x1 / b.w : 1, -1);
}

// ---- what a list of the game draws, read before the engine does it
// Its words lie in the console's memory as this computer writes them. Three families of programs draw for the games, and give
// their commands different numbers; the RDP's own (rectangles, pictures) are the same everywhere
struct Reader {
    const uint8_t *ram;
    uint32_t seg[16] = {}, stack[18] = {};
    int depth = 0;
    uint32_t word(uint32_t at) const { uint32_t v; memcpy(&v, ram + (at & 0x7ffffc), 4); return v; }
    uint8_t byte(uint32_t at) const { return ram[(at ^ 3) & 0x7fffff]; }
    uint32_t place(uint32_t a) const { return (seg[a >> 24 & 15] + (a & 0xffffff)) & 0x7ffffc; }
};
int family(const Reader &r, uint32_t data)   // 1: Fast3D and F3DEX 1, 2: F3DEX 2; 0: not known
{
    static uint32_t known; static int is;
    if (data == known) return is;
    known = data; is = 0;
    static const char name[] = "RSP ";
    for (uint32_t i = 0; i < 0x1000 && !is; i++) {
        uint32_t n = 0;
        while (n < 4 && r.byte(data + i + n) == (uint8_t)name[n]) n++;
        if (n < 4) continue;
        char text[64] = "";
        for (n = 0; n < 60; n++) text[n] = (char)r.byte(data + i + n);
        if (strncmp(text, "RSP Gfx ucode", 13) && strncmp(text, "RSP SW Version", 14)) continue;
        is = strstr(text, " 2.0") && text[4] == 'G' ? 2 : 1;
        if (said) printf("n64: %.60s: %d\n", text, is);
    }
    return is;
}
struct Scene { View v; int things; };       // the scenes of a list that do not fill the picture, and of how many triangles they are
void apart(const std::vector<Scene> &all, int across)   // is it for several players at one screen?
{
    if (!real.viewport || !across) return;
    auto meet = [](const View &a, const View &b) { return std::min(a.x1, b.x1) - std::max(a.x0, b.x0) > 3 && std::min(a.y1, b.y1) - std::max(a.y0, b.y0) > 3; };
    double area = 0;
    int narrow_ones = 0;
    for (const Scene &s : all) {
        if (s.things < 8) continue;         // (only something small)
        for (const View &v : views) if (meet(v, s.v)) { views.clear(); return; }
        views.push_back(s.v);
        area += (s.v.x1 - s.v.x0) * (s.v.y1 - s.v.y0);
        narrow_ones += s.v.x1 - s.v.x0 < across * 0.9;
    }
    if (narrow_ones < 2 || area < 0.6 * across * across * 0.75) { views.clear(); return; }
    for (size_t i = 0, n = views.size(); i < n; i++) for (size_t j = 0; j < n; j++) {   // (three players: what is in the fourth corner has its place too)
        const View free{ views[i].x0, views[j].y0, views[i].x1, views[j].y1 };
        if (std::none_of(views.begin(), views.end(), [&](const View &v) { return meet(v, free); })) views.push_back(free);
    }
    split = true; across_all = across;
    if (said) { static size_t was; if (views.size() != was) printf("n64: list %u: %d scenes side by side, %zu parts\n", lists, narrow_ones, was = views.size()); }
}
bool same(const View &a, const View &b) { return std::abs(a.x0 - b.x0) < 2 && std::abs(a.y0 - b.y0) < 2 && std::abs(a.x1 - b.x1) < 2 && std::abs(a.y1 - b.y1) < 2; }
void look(const uint8_t *rdram, const uint8_t *dmem)
{
    pieces.clear(); views.clear();
    split = false;
    Reader r{ rdram };
    auto task = [&](int at) { uint32_t v; memcpy(&v, dmem + at, 4); return v & 0x1fffffff; };
    const int f = family(r, task(0xfd8));
    if (!f) return;
    const uint8_t LIST = f == 2 ? 0xde : 0x06, END = f == 2 ? 0xdf : 0xb8, WORD = f == 2 ? 0xdb : 0xbc, OTHER = f == 2 ? 0xdd : 0xaf, MEMORY = f == 2 ? 0xdc : 0x03;
    std::vector<uint32_t> images;
    std::vector<uint8_t> now;                   // the rectangles on this one: 1 for each small piece of a picture
    uint8_t cells[30][40] = {};
    int free = 36 * 26, across = 0;             // (counted without the outermost ones: televisions did not show them)
    size_t nth = 0;
    bool done = false;                          // no background any more: it is whole, or a scene has begun
    std::vector<Scene> scenes;                  // those that do not fill the picture
    size_t scene = 99;                          // what comes now belongs to this one
    auto end = [&] {
        static size_t was;
        if (!done && free <= 18) {
            pieces.resize(nth + 1);
            pieces[nth] = now;
            if (said && now.size() != was) printf("n64: list %u: a background of %zu rectangles\n", lists, now.size());
            was = now.size();
        }
        done = true;
    };
    uint32_t at = task(0xff0) & 0x7ffffc;
    for (int n = 0; n < 60000; n++, at += 8) {
        const uint32_t a = r.word(at), b = r.word(at + 4);
        const uint8_t c = (uint8_t)(a >> 24);
        if (c == LIST) {
            if (!(a >> 16 & 0xff)) { if (r.depth == 18) return; r.stack[r.depth++] = at; }
            at = r.place(b) - 8;
        } else if (c == END) {
            if (!r.depth) break;
            at = r.stack[--r.depth];
        } else if (c == WORD && (f == 2 ? a >> 16 & 0xff : a & 0xff) == 6) r.seg[(f == 2 ? a & 0xffff : a >> 8 & 0xffff) / 4 & 15] = b & 0xffffff;
        else if (c == OTHER) break;
        else if (c == 0xff) {                   // draw on this one
            const uint32_t image = r.place(b);
            if (!images.empty() && images[nth] == image) continue;
            end();
            const auto found = std::find(images.begin(), images.end(), image);
            nth = (size_t)(found - images.begin());
            across = (int)(a & 0xfff) + 1;
            if (found != images.end()) continue;    // (back to an earlier one)
            images.push_back(image); now.clear(); memset(cells, 0, sizeof cells); free = 36 * 26; done = false;
        } else if (c == MEMORY && (f == 2 ? (a & 0xff) == 8 : (a >> 16 & 0xff) == 0x80)) {   // the scene lies here
            const uint32_t p = r.place(b), s = r.word(p), t = r.word(p + 8);
            const double w = std::abs((int16_t)(s >> 16)) / 2.0, h = std::abs((int16_t)s) / 2.0, x = (int16_t)(t >> 16) / 4.0 - w / 2, y = (int16_t)t / 4.0 - h / 2;
            const View v{ x, y, x + w, y + h };
            scene = 99;
            if (across < 300 || w < 1 || h < 1 || (w >= across * 0.9 && h >= across * 0.75 * 0.9)) continue;
            scene = (size_t)(std::find_if(scenes.begin(), scenes.end(), [&](const Scene &s) { return same(s.v, v); }) - scenes.begin());
            if (scene == scenes.size() && scene < 12) scenes.push_back({ v, 0 });
        } else if ((c == 0xe4 || c == 0xe5 || c == 0xf6) && !done && across) {
            const double k = 40.0 / across, x0 = (b >> 12 & 0xfff) / 4.0 * k, y0 = (b & 0xfff) / 4.0 * k, x1 = (a >> 12 & 0xfff) / 4.0 * k, y1 = (a & 0xfff) / 4.0 * k;
            const bool small = c != 0xf6 && x1 - x0 < 36;
            int more = 0;
            for (int y = std::max(0, (int)std::ceil(y0 - 0.5)); c != 0xf6 && y < 30 && y + 0.5 < y1 + k; y++)
                for (int x = std::max(0, (int)std::ceil(x0 - 0.5)); x < 40 && x + 0.5 < x1 + k; x++)
                    if (!cells[y][x]) { cells[y][x] = 1; more++; free -= x > 1 && x < 38 && y > 1 && y < 28; }
            if (free <= 18 && !more) end();     // (what lies upon it is not a part of it)
            else now.push_back(small);
        } else if (f == 2 ? c >= 0x05 && c <= 0x07 : c == 0xbf || c == 0xb1 || c == 0xb5) {
            end();                              // (the scene: what comes now is not behind it)
            if (scene < scenes.size()) scenes[scene].things++;
        }
    }
    end();
    apart(scenes, across);
}
void empty(const Buffer &b, int more = 0)   // both sides, of the one it draws on now, and so much of the middle
{
    const Keep keep(false);
    glClearColor(NONE[0], NONE[1], NONE[2], 1); glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); glEnable(GL_SCISSOR_TEST);
    if (split) {                            // (of each scene of several)
        for (const View &v : views) {
            const double k = (double)b.w / across_all, side = (v.x1 - v.x0) * (1 - scale) / 2 * k;
            for (const double x : { v.x0 * k, v.x1 * k - side }) { glScissor((int)std::lround(x), 0, (int)std::lround(side), b.h); glClear(GL_COLOR_BUFFER_BIT); }
        }
        return;
    }
    const int l = left_of(b) + more;
    glScissor(0, 0, l, b.h); glClear(GL_COLOR_BUFFER_BIT);
    glScissor(b.w - l, 0, l, b.h); glClear(GL_COLOR_BUFFER_BIT);
}

// ---- the engine's calls
// Several scenes side by side. The engine makes everything narrower around the picture's middle, and so brings the scenes together:
// here they go back to where they were, each with its own middle. view: the one that this is for, or -1; scene: it is cut off where
// the view ends; whole: a rectangle as wide as the view
void set(const Rect &scissor, const Rect &viewport)
{
    if (scissor.w > 0 && !(is.scissor == scissor)) real.scissor(scissor.x, scissor.y, scissor.w, std::max(0, scissor.h));
    if (viewport.w > 0 && !(is.viewport == viewport)) real.viewport(viewport.x, viewport.y, viewport.w, viewport.h);
    is.scissor = scissor; is.viewport = viewport;
}
void place(int view, bool scene, bool whole)
{
    const Rect &c = told.scissor, &p = told.viewport;
    if (view < 0) { set(c, p); return; }
    const View &v = views[(size_t)view];
    const double k = (double)on->w / across_all, half = on->w / 2.0, middle = (v.x0 + v.x1) / 2 * k, x0 = half + (c.x - half) / scale, x1 = half + (c.x + c.w - half) / scale;
    const int left = (int)std::lround(x0 <= (v.x0 + 1.5) * k ? scene ? v.x0 * k : std::max(0.0, x0) : middle + (x0 - middle) * scale);
    const int right = (int)std::lround(x1 >= (v.x1 - 1.5) * k ? scene ? v.x1 * k : std::min((double)on->w, x1) : middle + (x1 - middle) * scale);
    const int top = scene ? std::max(c.y, (int)std::lround(v.y0 * k)) : c.y, bottom = scene ? std::min(c.y + c.h, (int)std::lround(v.y1 * k)) : c.y + c.h;
    set({ left, top, std::max(1, right - left), bottom - top },
        whole ? Rect{ (int)std::lround(half + (p.x - half) / scale), p.y, (int)std::lround(p.w / scale), p.h } : Rect{ p.x + (int)std::lround((middle - half) * (1 - scale)), p.y, p.w, p.h });
}
// Where that lies which the engine draws now. For a scene its program says it; for anything else its points do
bool points(GLuint program, bool flat, GLint first, GLsizei n, const float *move, const float *grow, View &box)
{
    const GLint at = agGetAttribLocation(program, flat ? "aRectPosition" : "aPosition");
    if (at < 0 || n > 200) return false;
    GLint stride = 0, buffer = 0, was = 0;
    void *p = nullptr, *data = nullptr;
    agGetVertexAttribiv((GLuint)at, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride); agGetVertexAttribiv((GLuint)at, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &buffer);
    agGetVertexAttribPointerv((GLuint)at, GL_VERTEX_ATTRIB_ARRAY_POINTER, &p);
    if (buffer) {                           // (the engine keeps it open to write into it)
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &was);
        if (was != buffer) agBindBuffer(GL_ARRAY_BUFFER, (GLuint)buffer);
        agGetBufferPointerv(GL_ARRAY_BUFFER, GL_BUFFER_MAP_POINTER, &data);
        if (was != buffer) agBindBuffer(GL_ARRAY_BUFFER, (GLuint)was);
        if (!data) return false;
    }
    if (!stride) stride = 16;
    const char *from = (const char *)data + (size_t)p + (size_t)first * (size_t)stride;
    const double half = across_all / 2.0;
    box = { 1e9, 1e9, -1e9, -1e9 };
    for (GLsizei i = 0; i < n; i++) {
        float q[4];
        memcpy(q, from + i * stride, sizeof q);
        if (!(q[3] > 0)) return false;
        const double x = move[0] + grow[0] * q[0] / q[3], y = move[1] + grow[1] * q[1] / q[3];
        box = { std::min(box.x0, x), std::min(box.y0, y), std::max(box.x1, x), std::max(box.y1, y) };
    }
    // (the engine has already brought a rectangle nearer to the middle, if it is not as wide as the picture)
    if (flat && box.x1 - box.x0 < across_all * 0.9 * scale + 1) { box.x0 = half + (box.x0 - half) / scale; box.x1 = half + (box.x1 - half) / scale; }
    return true;
}
int whose(bool flat, GLint first, GLsizei n, bool &scene, bool &whole)
{
    GLint program = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    float move[4] = {}, grow[4] = { 1, 1 };   // (a rectangle's points are the console's already)
    if (!flat) {
        const GLint a = agGetUniformLocation((GLuint)program, "uVTrans"), b = agGetUniformLocation((GLuint)program, "uVScale");
        if (a < 0 || b < 0) return -1;
        agGetUniformfv((GLuint)program, a, move); agGetUniformfv((GLuint)program, b, grow);
        const double w = std::abs(grow[0]), h = std::abs(grow[1]);
        for (size_t i = 0; i < views.size(); i++) if (same(views[i], { move[0] - w, move[1] - h, move[0] + w, move[1] + h })) { scene = true; return (int)i; }
    }
    View box;
    if (!points((GLuint)program, flat, first, n, move, grow, box)) return -1;
    const double y = (box.y0 + box.y1) / 2;
    for (size_t i = 0; i < views.size(); i++) {
        const View &v = views[i];
        if (box.y1 - box.y0 > (v.y1 - v.y0) * (box.x1 - box.x0 < 8 ? 0.8 : 1.05)) continue;   // (the line between them)
        if (y < v.y0 || y >= v.y1 || box.x1 <= v.x0 || box.x0 >= v.x1 || (box.x0 < v.x0 - 2 && v.x0 > 1) || (box.x1 > v.x1 + 2 && v.x1 < across_all - 1)) continue;
        whole = flat && box.x1 - box.x0 >= (v.x1 - v.x0) * 0.9 && v.x1 - v.x0 < across_all * 0.9;   // (as wide as the picture: the engine has done it)
        return (int)i;
    }
    return -1;                              // (it is for all of them)
}
void enter(GLuint id)
{
    on = nullptr; on_id = id;
    if (!id || !able) return;
    GLint kind = 0, tex = 0;
    agGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &kind);
    if (kind != GL_TEXTURE) return;
    agGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &tex);
    Buffer &b = buffers[id];
    if (b.tex != (GLuint)tex || b.size != sizes) {
        b = Buffer{};
        GLint was = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &was);
        glBindTexture(GL_TEXTURE_2D, (GLuint)tex);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &b.w); glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &b.h);
        glBindTexture(GL_TEXTURE_2D, (GLuint)was);
        b.tex = (GLuint)tex; b.size = sizes; b.shown = true;
        b.picture = std::abs(b.w - W) <= 2 && b.h > b.w / 2;
    }
    on = &b;
    if (b.list == lists) return;
    b.list = lists; b.nth = seen++; b.flat = 0;
    if (!b.shown || !b.picture) return;
    b.shown = b.solid = b.parts = false;
    if (wide) empty(b);
}
void APIENTRY my_bind(GLenum target, GLuint id)
{
    real.bind(target, id);
    if (listing && target != GL_READ_FRAMEBUFFER && (id != on_id || !on || on->list != lists)) enter(id);
}
void APIENTRY my_scissor(GLint x, GLint y, GLsizei w, GLsizei h)
{
    told.scissor = is.scissor = { x, y, w, h };
    real.scissor(x, y, w, h);
    narrow = area.x1 > area.x0 && w < (area.x1 - area.x0) * 9 / 10;
    if (listing && on && on->picture && w > 0 && h > 0) {
        area.x0 = std::min(area.x0, std::max(0, x)); area.y0 = std::min(area.y0, std::max(0, y));
        area.x1 = std::max(area.x1, std::min(on->w, x + w)); area.y1 = std::max(area.y1, std::min(on->h, y + h));
        if (said) { static int was[4]; const int is[4] = { area.x0, area.y0, area.x1, area.y1 }; if (memcmp(was, is, sizeof was)) { memcpy(was, is, sizeof was); printf("n64: list %u draws on %d,%d - %d,%d of %d x %d\n", lists, is[0], is[1], is[2], is[3], on->w, on->h); } }
    }
}
void APIENTRY my_viewport(GLint x, GLint y, GLsizei w, GLsizei h) { told.viewport = is.viewport = { x, y, w, h }; real.viewport(x, y, w, h); }
void APIENTRY my_arrays(GLenum how, GLint first, GLsizei n)
{
    if (updating && agActiveTexture) {
        GLint unit = 0, tex = 0;
        glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
        agActiveTexture(GL_TEXTURE0); glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex); agActiveTexture((GLenum)unit);
        for (auto &b : buffers) if (b.second.tex == (GLuint)tex) b.second.shown = true;
    }
    if (listing && on && split) {
        const bool flat = how == GL_TRIANGLE_STRIP && n == 4;
        bool scene = false, whole = false;
        const int view = on->picture ? whose(flat, first, n, scene, whole) : -1;
        place(view, scene, whole);
        if (scene) { last = on; last_id = on_id; }
    } else if (listing && on) {
        if (how == GL_TRIANGLE_STRIP && n == 4) {
            const size_t i = (size_t)on->flat++;
            if (wide && on->picture && (size_t)on->nth < pieces.size() && i < pieces[(size_t)on->nth].size() && pieces[(size_t)on->nth][i]) {
                // (a piece of the background: the engine has put it into the middle, and here the middle becomes the whole width.
                // The engine's viewport for flat things is far wider than the picture, so it is not its own middle that counts)
                GLint v[4];
                glGetIntegerv(GL_VIEWPORT, v);
                const double middle = on->w / 2.0;
                glViewport((GLint)std::lround(middle + (v[0] - middle) / scale), v[1], (GLsizei)std::lround(v[2] / scale), v[3]);
                real.arrays(how, first, n);
                glViewport(v[0], v[1], v[2], v[3]);
                return;
            }
        } else if (on->picture) {
            (narrow ? on->parts : on->solid) = true; last = on; last_id = on_id;
        }
    }
    real.arrays(how, first, n);
}
// ---- In a match nothing that a graphics card drew may come into the console's memory: another card draws it a little differently, and
// as wide as its own player has it, and then the two consoles are not the same any more. The settings say so already (ag_n64.cpp,
// picture_settings), but for some games the engine reads its picture whatever they say. It finds it black then, on every side
struct { decltype(&glReadPixels) read; PFNGLBUFFERDATAPROC data; PFNGLBUFFERSTORAGEPROC storage; bool there, closed; } eyes;
void APIENTRY my_read(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void *to)
{
    if (!eyes.closed) { eyes.read(x, y, w, h, format, type, to); return; }
    GLint buffer = 0, align = 4, row = 0;
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &buffer);
    if (buffer || !to || w <= 0 || h <= 0) return;   // (a buffer of the card's was black when it was made, below)
    glGetIntegerv(GL_PACK_ALIGNMENT, &align); glGetIntegerv(GL_PACK_ROW_LENGTH, &row);
    const size_t parts = format == GL_RGBA || format == GL_BGRA ? 4 : format == GL_RGB || format == GL_BGR ? 3 : format == GL_RG ? 2 : 1;
    const size_t point = type == GL_UNSIGNED_BYTE || type == GL_BYTE ? parts : type == GL_UNSIGNED_SHORT || type == GL_SHORT || type == GL_HALF_FLOAT ? parts * 2
        : type == GL_FLOAT || type == GL_UNSIGNED_INT || type == GL_INT ? parts * 4 : type == GL_UNSIGNED_INT_8_8_8_8 || type == GL_UNSIGNED_INT_8_8_8_8_REV || type == GL_UNSIGNED_INT_24_8 ? 4 : 2;
    const size_t step = ((size_t)(row > 0 ? row : w) * point + (size_t)align - 1) / (size_t)align * (size_t)align;
    for (GLsizei i = 0; i < h; i++) memset((uint8_t *)to + step * (size_t)i, 0, (size_t)w * point);
}
std::vector<uint8_t> black(GLenum target, GLsizeiptr n, const void *data) { return std::vector<uint8_t>(eyes.closed && !data && target == GL_PIXEL_PACK_BUFFER ? (size_t)n : 0); }
void APIENTRY my_data(GLenum target, GLsizeiptr n, const void *data, GLenum use) { const auto b = black(target, n, data); eyes.data(target, n, b.empty() ? data : b.data(), use); }
void APIENTRY my_storage(GLenum target, GLsizeiptr n, const void *data, GLbitfield how) { const auto b = black(target, n, data); eyes.storage(target, n, b.empty() ? data : b.data(), how); }

PROC WINAPI my_proc(LPCSTR name)
{
    PROC p = real.proc(name);
    if (p && !strcmp(name, "glBindFramebuffer")) { real.bind = (PFNGLBINDFRAMEBUFFERPROC)p; return (PROC)my_bind; }
    if (p && !strcmp(name, "glBufferData")) { eyes.data = (PFNGLBUFFERDATAPROC)p; return (PROC)my_data; }
    if (p && !strcmp(name, "glBufferStorage")) { eyes.storage = (PFNGLBUFFERSTORAGEPROC)p; return (PROC)my_storage; }
    return p;
}
// A call of the engine's to another library goes to a function here. -> where it went before
bool bend(HMODULE in, const char *name, void *to, void **was)
{
    auto *base = (uint8_t *)in;
    const auto *head = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    const auto &d = head->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (auto *i = (IMAGE_IMPORT_DESCRIPTOR *)(base + d.VirtualAddress); d.Size && i->Name; i++) {
        if (_stricmp((char *)base + i->Name, "opengl32.dll") || !i->OriginalFirstThunk) continue;
        auto *names = (IMAGE_THUNK_DATA *)(base + i->OriginalFirstThunk), *calls = (IMAGE_THUNK_DATA *)(base + i->FirstThunk);
        for (; names->u1.AddressOfData; names++, calls++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) || strcmp((char *)((IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData))->Name, name)) continue;
            DWORD old = 0;
            if (!VirtualProtect(&calls->u1.Function, sizeof(void *), PAGE_READWRITE, &old)) return false;
            *was = (void *)calls->u1.Function;
            calls->u1.Function = (ULONG_PTR)to;
            VirtualProtect(&calls->u1.Function, sizeof(void *), old, &old);
            return true;
        }
    }
    return false;
}
}

namespace ag::n64::sides {
bool into(HMODULE engine)
{
    if (tried) return able;
    tried = true;
    const char *no = getenv("AG_N64_SIDES");   // test: 0: the engine's own picture
    eyes.there = bend(engine, "wglGetProcAddress", (void *)my_proc, (void **)&real.proc) && bend(engine, "glReadPixels", (void *)my_read, (void **)&eyes.read);
    able = !(no && *no == '0') && eyes.there && bend(engine, "glDrawArrays", (void *)my_arrays, (void **)&real.arrays) &&
        bend(engine, "glScissor", (void *)my_scissor, (void **)&real.scissor);
    if (able && !bend(engine, "glViewport", (void *)my_viewport, (void **)&real.viewport)) real.viewport = nullptr;
    return able;
}
bool blind(bool on) { eyes.closed = on && eyes.there; return eyes.there || !on; }
void size(int w, int h)
{
    W = w; H = h; sizes++;
    wide = w * 3 > h * 4 + 8;
    scale = wide ? h * 4.0 / 3 / w : 1;
    area = {};
    on = last = nullptr;
    buffers.clear();
}
void list(const uint8_t *rdram, const uint8_t *dmem)
{
    if (!able || !W) return;
    if (!agGenFramebuffers) {
        bool all = real.bind != nullptr;
#define X(T, N) all &= (ag##N = (PFN##T##PROC)SDL_GL_GetProcAddress("gl" #N)) != nullptr;
        AG_GL(X)
#undef X
        if (!all) { able = false; return; }
    }
    lists++; seen = 0; last = nullptr; on = nullptr; on_id = 0;
    split = false;
    if (wide) look(rdram, dmem);
    listing = true;
}
void list_end()
{
    if (!listing) return;
    listing = false;
    if (split) place(-1, false, false);     // (what comes now is the engine's own)
    if (wide && last && (split || last->solid)) fill(last_id, *last);
    else if (wide && last && last->parts) {   // (several scenes side by side fill the middle: what is behind them is not for the eye)
        GLint was = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &was);
        real.bind(GL_DRAW_FRAMEBUFFER, last_id);
        empty(*last, area.x1 > area.x0 ? (int)std::lround(std::max(0, std::min(area.x0, last->w - area.x1)) * scale) : 0);
        real.bind(GL_DRAW_FRAMEBUFFER, (GLuint)was);
    }
    last = on = nullptr;
}
void update(bool begins) { updating = begins; }
void gone()
{
    own = {};
    buffers.clear();
    on = last = nullptr;
    W = H = 0;
    wide = false;
}
}
