// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Black lines around a console's picture. A television hid them behind its frame, but a window shows them. So what is shown
// begins behind them. How wide they are is seen in the finished picture, so it is the same for every engine that draws with
// OpenGL: thin strips of the four edges are looked at now and then, and the graphics card never has to be waited for.
namespace ag::edges {
struct Part { double x = 0, y = 0, w = 1, h = 1; };   // of the picture, 0 to 1, from its left and its top
class Finder {
public:
    // After each picture, in the OpenGL it was drawn with. Framebuffers, the 2D texture and GL_PIXEL_PACK_BUFFER are other ones
    // after it, and GL_SCISSOR_TEST must be off
    void look(unsigned framebuffer, int w, int h);
    void gone() { own = {}; }                         // together with that OpenGL
    Part shown() const;                               // it changes some seconds into a game, and at once when something shows up outside
    void shown(const Part &p);                        // as it was known the last time
private:
    struct Side {
        double low = -1, at = -1;                     // how wide the black is, from and to (-1: nothing bright was near this edge yet)
        double deep = -1, cut = 0;                    // wider for a while; what is not shown
        int times = 0, deeper = 0, nearer = 0;        // so often it was just as wide, with the picture beginning sharply behind it; wider; less wide
    } side[4];                                        // left, right, top, bottom
    struct { unsigned fbo = 0, tex = 0, buf = 0; int in = 0, down = 0, w = 0, h = 0; bool asked = false; } own;
    int count = 0, settled = 0, changes = 0;
    void judge(const unsigned char *points, int across);
};
}
