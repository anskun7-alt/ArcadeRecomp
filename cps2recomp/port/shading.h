// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// Shaders: the picture drawn through a RetroArch shader preset (a .slangp: CRT, scanlines, xBRZ, ScaleFX and the
// rest), by librashader (https://github.com/SnowflakePowered/librashader), through OpenGL. librashader is a library
// beside the program (librashader.dylib, .so, .dll), opened when a shader is first asked for: without it, or with
// a preset it cannot make, there is no shader and the picture goes to the window as it always did (present.h).
// librashader needs the window's own OpenGL, which SDL's GPU API keeps to itself, so a window that shows a shader
// is an OpenGL window (SDL_WINDOW_OPENGL) with nothing else drawing to it. On Android, OpenGL ES 3.
#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <string>
#include <vector>

namespace port {

struct Zoomed;

class Shading {
public:
    ~Shading();
    // True if librashader is there to be used (it is opened the first time this is asked); false with the reason
    static bool Available(std::string &error);
    // True if librashader's file is beside the program (or in a macOS app's Frameworks), without opening it: for
    // the Display page, which says when a build from source has none (on Android, always true)
    static bool Beside();
    // Takes the window's OpenGL (an OpenGL window, SDL_WINDOW_OPENGL); false with the reason
    bool Open(SDL_Window *window, std::string &error);
    void Close();
    // The preset to draw with (a .slangp file); false with the reason, and the one before is kept
    bool Load(const std::string &preset, std::string &error);
    const std::string &Preset() const {
        return m_preset;
    }
    // The window's size in pixels
    void Size(int &width, int &height) const;
    // Shows a picture (`width` x `height` pixels, each red, green, blue and a spare byte in memory) in the
    // rectangle `where` of the window, the rest black: through the preset, or (`shade` false: the menu, which
    // is drawn larger than the game's picture) only fitted, smoothly. Zoomed (present.h, Zoomed: `pixels` two
    // pictures, one above the other), the preset draws the whole of the one above, and of what it drew the part
    // `view` fills `where`, as a camera would close in on a monitor; the readout's panels over it, as they are
    void Show(const uint32_t *pixels, int width, int height, const SDL_FRect &where, bool shade, const Zoomed *zoomed = nullptr);
    // Waiting for the screen's refresh to show a picture (present.h, Presenter::SetVsync)
    void SetVsync(bool on);
    // What is drawn over the whole window after the picture (kOverlay: present.h, Presenter::SetOverlay), or before it
    // (kBackdrop: Presenter::SetBackdrop); nullptr: nothing
    enum Layer { kOverlay, kBackdrop };
    void SetLayer(Layer layer, const uint32_t *pixels, int width, int height);
    // The game's own picture, blurred and dimmed to cover the window, drawn in place of the backdrop layer under the
    // picture shown by each Show after this (Side art: Blurred game, backdrop.h): the unshaded picture made smaller and
    // smaller and blurred in a few small passes in OpenGL, never read back. Off: the backdrop layer. `strength`: Side art
    // blur's choice (backdrop.h, BackdropDivisor)
    void SetBackdrop(bool on, int strength = 0) {
        m_backdrop = on;
        m_backdropStrength = strength;
    }
    // (kept as it is while this is on: Presenter::HoldBlurredBackdrop)
    void HoldBackdrop(bool on) {
        m_backdropHeld = on;
    }
    // For the checks (CPS2RECOMP_SHADER_SHOT): each picture shown kept, and the last one, its first row its top
    bool keepLast = false;
    bool ReadBack(std::vector<uint32_t> &pixels, int &width, int &height);

private:
    SDL_Window *m_window = nullptr;
    SDL_GLContext m_context = nullptr;
    void *m_chain = nullptr; // (librashader's libra_gl_filter_chain_t)
    std::string m_preset;
    // (the picture's texture, and the one the preset draws into, of `where`'s size; zoomed, the picture with the
    // readout over it, for its panels; a framebuffer for each)
    uint32_t m_picture = 0, m_drawn = 0, m_readout = 0, m_pictureFrame = 0, m_drawnFrame = 0, m_readoutFrame = 0;
    int m_width = 0, m_height = 0, m_drawnWidth = 0, m_drawnHeight = 0;
    size_t m_frame = 0;
    std::vector<uint32_t> m_last;
    int m_lastWidth = 0, m_lastHeight = 0;
    void Keep();
    // (the overlay and the backdrop: their textures, and the program that blends one over the window)
    struct LayerTexture {
        uint32_t texture = 0;
        int width = 0, height = 0;
    };
    LayerTexture m_layers[2];
    // (the blurred backdrop: its textures with a framebuffer each, a quarter of the picture as shown, an eighth and two the
    // size it is blurred at (BackdropDivisor), and the program that draws a pass of it)
    bool m_backdrop = false;
    int m_backdropStrength = 0;
    bool m_backdropHeld = false;
    uint32_t m_bd[4] = {}, m_bdFrame[4] = {}, m_bdProgram = 0, m_bdArray = 0;
    int m_bdW[4] = {}, m_bdH[4] = {};
    void Backdrop(const SDL_FRect &where, int windowWidth, int windowHeight);
    void BackdropPass(uint32_t from, int frameIndex, int w, int h, float stepX, float stepY, float bright, const float *map);
    uint32_t m_overlayProgram = 0, m_overlayArray = 0;
    void DrawLayer(Layer layer, int windowWidth, int windowHeight);
    // A texture whose colours are premultiplied by its alpha blended over the window's rectangle at (x, y), w x h of
    // its pixels, counted from its foot (the overlay over all of it; zoomed, the game's panel over the picture)
    void Lay(uint32_t texture, int x, int y, int w, int h);
};

} // namespace port
