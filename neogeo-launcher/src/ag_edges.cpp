// SPDX-License-Identifier: GPL-3.0-only
// See ag_edges.h.
#include "ag_edges.h"
#include <SDL.h>
#include <SDL_opengl.h>
#include <SDL_opengl_glext.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace {
#define AG_GL(X) X(GLGENFRAMEBUFFERS, GenFramebuffers) X(GLBINDFRAMEBUFFER, BindFramebuffer) X(GLFRAMEBUFFERTEXTURE2D, FramebufferTexture2D) X(GLBLITFRAMEBUFFER, BlitFramebuffer) \
    X(GLGENBUFFERS, GenBuffers) X(GLBINDBUFFER, BindBuffer) X(GLBUFFERDATA, BufferData) X(GLGETBUFFERSUBDATA, GetBufferSubData)
#define X(T, N) PFN##T##PROC ag##N;
AG_GL(X)
#undef X
enum { ALONG = 64, MOST = 512, EVERY = 10 };   // places along each edge; so many points in at most; one of so many pictures
}

namespace ag::edges {
Part Finder::shown() const
{
    static const char *no = SDL_getenv("AG_EDGES");   // test: 0: all of the picture, however black its edge is
    if (no && *no == '0') return {};
    return { side[0].cut, side[2].cut, 1 - side[0].cut - side[1].cut, 1 - side[2].cut - side[3].cut };
}
void Finder::shown(const Part &p)
{
    const double cut[4] = { p.x, 1 - p.x - p.w, p.y, 1 - p.y - p.h };
    for (int i = 0; i < 4; i++) { side[i] = {}; side[i].cut = std::clamp(cut[i], 0.0, 0.1); if (side[i].cut < 0.0002) side[i].cut = 0; }
}
void Finder::look(unsigned framebuffer, int w, int h)
{
    if (count++ % EVERY) return;
    if (!own.fbo) {
        bool all = true;
#define X(T, N) all &= (ag##N = (PFN##T##PROC)SDL_GL_GetProcAddress("gl" #N)) != nullptr;
        AG_GL(X)
#undef X
        if (!all) { count = 1; return; }
        glGenTextures(1, &own.tex); glBindTexture(GL_TEXTURE_2D, own.tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, MOST, 2 * ALONG + MOST, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        agGenFramebuffers(1, &own.fbo); agBindFramebuffer(GL_FRAMEBUFFER, own.fbo);
        agFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, own.tex, 0);
        agGenBuffers(1, &own.buf); agBindBuffer(GL_PIXEL_PACK_BUFFER, own.buf);
        agBufferData(GL_PIXEL_PACK_BUFFER, MOST * (2 * ALONG + MOST) * 4, nullptr, GL_STREAM_READ);
    }
    agBindBuffer(GL_PIXEL_PACK_BUFFER, own.buf);
    if (own.asked && own.w == w && own.h == h) {   // (what was asked for some pictures ago has long been there)
        const int across = std::max(own.in, 2 * (int)ALONG);
        std::vector<unsigned char> v((size_t)across * (size_t)(2 * ALONG + own.down) * 4);
        agGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)v.size(), v.data());
        judge(v.data(), across);
    }
    own.w = w; own.h = h; own.in = std::clamp(w / 12, 8, (int)MOST); own.down = std::clamp(h / 12, 8, (int)MOST); own.asked = true;
    agBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer); agBindFramebuffer(GL_DRAW_FRAMEBUFFER, own.fbo);
    // (each strip so that its outermost line comes first)
    agBlitFramebuffer(0, 0, own.in, h, 0, 0, own.in, ALONG, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    agBlitFramebuffer(w, 0, w - own.in, h, 0, ALONG, own.in, 2 * ALONG, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    agBlitFramebuffer(0, h, w, h - own.down, 0, 2 * ALONG, ALONG, 2 * ALONG + own.down, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    agBlitFramebuffer(0, 0, w, own.down, ALONG, 2 * ALONG, 2 * ALONG, 2 * ALONG + own.down, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    agBindFramebuffer(GL_READ_FRAMEBUFFER, own.fbo);
    glReadPixels(0, 0, std::max(own.in, 2 * (int)ALONG), 2 * ALONG + own.down, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    agBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
}
void Finder::judge(const unsigned char *points, int across)
{
    bool any = false;
    for (int s = 0; s < 4; s++) {
        Side &e = side[s];
        const int deep = s < 2 ? own.in : own.down;
        const double all = s < 2 ? own.w : own.h, about = std::max(1.5 / all, 1.0 / 300);   // (a television's filter makes the first lines darker: in a dark scene they are black too)
        auto bright = [&](int at) {                    // how many places of this line are not black
            int n = 0;
            for (int k = 0; k < ALONG; k++) {
                const unsigned char *p = points + ((size_t)(s < 2 ? s * ALONG + k : 2 * ALONG + at) * (size_t)across + (size_t)(s < 2 ? at : (s - 2) * ALONG + k)) * 4;
                n += p[0] > 6 || p[1] > 6 || p[2] > 6;
            }
            return n;
        };
        int at = 0;
        while (at < deep && !bright(at)) at++;
        if (at == deep) continue;                      // (dark here: that says nothing)
        any = true;
        const double is = at / all;
        // (between two scenes there can be a picture of another kind: a single one does not count)
        if (is < (e.low >= 0 ? e.low : e.cut - 1 / all) - about && ++e.nearer < 3) continue;
        e.nearer = 0;
        bool sharp = false;
        for (int k = at; k < std::min(at + 4, deep) && !sharp; k++) sharp = bright(k) >= ALONG / 2;
        if (is < e.cut - 2 / all - about) {            // something is outside of what is shown
            if (SDL_getenv("AG_CORE_TEST_LOG")) SDL_Log("edges: at picture %d something is outside, side %d: %.4f, cut %.4f", count, s, is, e.cut);
            e.cut = 0; changes++;
        }
        if (e.low < 0 || is < e.low - about) { e = { is, is, -1, e.cut }; settled = 0; }
        else if (is <= e.low + about) { e.at = std::max(e.at, is); e.times += sharp; e.deeper = 0; }
        else if (sharp && changes < 4) {               // (another scene of the game may have wider ones: a long one counts)
            if (std::fabs(is - e.deep) > about) { e.deep = is; e.deeper = 0; }
            if (++e.deeper == 40) { e = { is, is, -1, e.cut }; settled = 0; }
        }
    }
    if (!any || ++settled < 14 || changes > 8) return;
    bool other = false;
    for (int s = 0; s < 4; s++) {
        Side &e = side[s];
        const double all = s < 2 ? own.w : own.h, cut = e.at * all < 0.5 ? 0 : e.at + 1 / all;   // (one point more: the first one is often half dark)
        if (e.times >= 10 && std::fabs(cut - e.cut) > 1 / all + 1.0 / 300) { e.cut = cut; other = true; }
    }
    if (other) { changes++; settled = 0; }
    static const bool say = SDL_getenv("AG_CORE_TEST_LOG") != nullptr;
    if (other && say) { const Part p = shown(); SDL_Log("edges: at picture %d, of %d x %d: %.4f %.4f %.4f %.4f", count, own.w, own.h, p.x, p.y, p.w, p.h); }
}
}
