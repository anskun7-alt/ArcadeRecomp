// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// Putting the picture on the screen. With SDL's GPU API (Metal, Vulkan, Direct3D 12) where there is a
// device for it; with SDL's renderer otherwise, or when asked (--renderer sdl); through a shader preset, with
// OpenGL, when one is chosen (shading.h).
#pragma once

#include "shading.h"

#include "ag_lines.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace port {

// How the picture is fitted to the window: the Display page's "Scaling" and "Picture shape" (the port's
// display_scaling and display_shape features, in the order of their choices)
enum class Scaling {
    Sharp,       // as large as fits; each pixel a sharp block, only the edges between blocks blended
    WholePixels, // as tall as a whole number of the picture's rows fits (a border round it); across, the shape
    Smooth,      // as large as fits, blended all over
    Lines,       // as large as fits, the steps of slanted lines drawn as lines (ArcadeRecomp: ag_lines.h)
};
enum class Shape {
    Arcade,       // 4:3 for the board's 384 columns, as its monitor showed them (the pixels narrower than tall)
    SquarePixels, // each pixel as wide as it is tall (384 x 224 is 12:7)
    Fill,         // the whole window
};
// Where in a `width` x `height` window (in its pixels) a picture `columns` across and `rows` down goes
SDL_FRect FitPicture(int width, int height, int columns, int rows, Shape shape, Scaling scaling);
// The picture's shape (width over height) for a window of the given shape
float PictureShape(int columns, int rows, Shape shape, float window);

// Of the picture, the part shown larger (the port's camera, zoom.h). The picture given is then twice as tall: the
// game's own above, and below it the same with the readout over it. `view`, in the pixels of the one above, fills
// the rectangle the whole picture would; and `keep`, rectangles of the one below (in the pixels of its own size,
// not counting the one above) are shown where they are and at their size all the same: the readout's panels,
// which are not part of the game's picture.
// With `panel`, the one below is laid over all of what is shown where its alpha is set, at its own size, and is clear
// elsewhere: the game's panel, which is not zoomed either (zoom.h, by distance), with the readout's panels.
struct Zoomed {
    SDL_FRect view;
    std::vector<SDL_Rect> keep;
    bool panel = false;
    // A framed picture (runtime/game.h, Game::framedColumns): made at its own size, shown so and not zoomed; and the
    // columns of the shape it is shown in (0: not framed)
    int width = 0, height = 0, columns = 0;
};

class Presenter {
public:
    ~Presenter();
    // False with the reason in `error` if the window cannot be drawn to either way
    bool Open(SDL_Window *window, bool gpu, std::string &error);
    // Through the shader preset `preset` (a .slangp), in an OpenGL window (shading.h); false with the reason, and
    // the window is then not drawn to (it is an OpenGL window, which Open does not draw to either)
    bool OpenShaded(SDL_Window *window, const std::string &preset, std::string &error);
    void Close();
    bool Shaded() const {
        return m_shading != nullptr;
    }
    Shading *Shader() {
        return m_shading.get();
    }
    // Another preset, while shaded; false with the reason, and the one before is kept
    bool SetPreset(const std::string &preset, std::string &error) {
        return m_shading && m_shading->Load(preset, error);
    }
    bool UsesGpu() const {
        return m_device != nullptr;
    }
    SDL_GPUDevice *Device() const {
        return m_device;
    }
    SDL_Renderer *Renderer() const {
        return m_renderer;
    }
    // The window's size in pixels
    void Size(int &width, int &height) const;
    // Shows a picture (`width` x `height` pixels, each red, green, blue and a spare byte in memory) in the
    // rectangle `where` of the window, the rest black (zoomed: part of it larger, as `zoomed` says). Shaded, through
    // the preset unless `shade` is false (the menu, drawn larger than the game's picture: only fitted to `where`)
    void Show(const uint32_t *pixels, int width, int height, const SDL_FRect &where, const Zoomed *zoomed = nullptr, bool shade = true);
    // The same with a picture drawn on the GPU (gpu_picture.h): `draw` draws it in the frame's command buffer and gives
    // its texture (`width` x `height`, twice as tall zoomed), or none, and then nothing is shown; false when the
    // picture is not drawn with SDL_GPU here (SDL's renderer, a shader preset): Show the CPU's then
    bool ShowDrawn(const std::function<SDL_GPUTexture *(SDL_GPUCommandBuffer *)> &draw, int width, int height, const SDL_FRect &where,
                   const Zoomed *zoomed = nullptr);
    // Vsync (the Display page's VSync, issue #185): each picture shown when the screen next refreshes, so never
    // torn, and none left out for want of a free one of the window's. Off unless set (frames are paced by the port,
    // and shown as soon as made). The same after the presenter is opened again.
    void SetVsync(bool on);
    bool Vsync() const {
        return m_vsync;
    }
    // How the picture's pixels are drawn (FitPicture says where): Sharp unless set
    void SetScaling(Scaling scaling) {
        m_scaling = scaling;
    }
    // What is drawn over the whole window with each picture after this (the touch controls: touch.h): `width` x
    // `height` pixels, red in the low byte, each colour already multiplied by its alpha; stretched to the window.
    // None (nullptr) draws nothing over it.
    void SetOverlay(const uint32_t *pixels, int width, int height);
    // What is drawn under the picture, over the whole window (the bezels, bezel.h, and Side art, side_art.h), as the
    // overlay is over it but opaque: `width` x `height` pixels, red in the low byte, stretched to the window. Through a
    // shader preset too. None (nullptr): black there
    void SetBackdrop(const uint32_t *pixels, int width, int height);
    // Side art's Blurred game (backdrop.h): in place of the backdrop's pixels, the game's own picture, much smaller,
    // blurred, dimmed and stretched to cover the window, under the picture and what is over it, each frame, in every way
    // the picture is shown (SDL's GPU API, a shader preset's OpenGL, SDL's renderer). Made on the GPU in a few tiny
    // passes, nothing read back and no pixel blurred on the processor. Off: the backdrop's pixels again. `strength`:
    // Side art blur's choice (backdrop.h, BackdropDivisor)
    void SetBlurredBackdrop(bool on, int strength = 0);
    // The blurred backdrop stays as the last picture made it while this is on (ArcadeRecomp: the menu is shown as a picture of its own,
    // and a blur of its words and buttons beside it is only restless)
    void HoldBlurredBackdrop(bool on);

    // For tests: the GPU path with no window. The picture is drawn into `outWidth` x `outHeight` at `where`
    // as Show would draw it, and read back. False (with the reason) where there is no GPU device.
    static bool Render(const uint32_t *pixels, int width, int height, int outWidth, int outHeight, const SDL_FRect &where,
                       Scaling scaling, std::vector<uint32_t> &out, std::string &error, const Zoomed *zoomed = nullptr,
                       int blur = -1, // (`blur`: over the blurred backdrop, this strong: SetBlurredBackdrop; -1: none)
                       const uint32_t *backdrop = nullptr, int backdropWidth = 0, int backdropHeight = 0); // (SetBackdrop's)

private:
    // (the blurred backdrop, GPU: textures a quarter, an eighth and two the size it is blurred at (BackdropDivisor) of the
    // picture as the window shows it, its shader's pipeline, and what the window's pass stretches from them)
    bool m_blur = false;
    int m_blurStrength = 0;
    bool m_blurHeld = false;
    SDL_GPUTextureFormat m_targetFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUGraphicsPipeline *m_blurPipeline = nullptr;
    SDL_GPUTexture *m_bd[4] = {};
    int m_bdW[4] = {}, m_bdH[4] = {};
    SDL_GPUTexture *m_bdShown = nullptr;
    float m_bdMap[4] = {1, 1, 0, 0};
    Uint32 m_targetWidth = 0, m_targetHeight = 0; // (the window pass being built for)
    void BlurPass(SDL_GPUCommandBuffer *commands, SDL_GPURenderPass *pass, SDL_GPUTexture *target, SDL_GPUTexture *from, float stepX, float stepY,
                  float bright, const float *map);
    void BuildBlur(SDL_GPUCommandBuffer *commands, SDL_GPUTexture *picture, float textureW, float textureH, float width, float height,
                   const SDL_FRect &where);
    void ReleaseBlur();
    // (SDL's renderer: the picture halved with linear filtering down to about BackdropSmallest across)
    std::vector<SDL_Texture *> m_blurTextures;
    int m_blurFromW = 0, m_blurFromH = 0, m_blurMadeStrength = 0;
    void RenderBlur(SDL_Texture *picture, float sourceW, float sourceH, const SDL_FRect &where);
    bool OpenGpu(SDL_Window *window, std::string &error);
    bool MakePipeline(SDL_GPUTextureFormat target, std::string &error);
    bool Upload(SDL_GPUCommandBuffer *commands, const uint32_t *pixels, int width, int height);
    void Draw(SDL_GPUCommandBuffer *commands, SDL_GPUTexture *target, const SDL_FRect &where, const Zoomed *zoomed, Uint32 targetWidth,
              Uint32 targetHeight);

    SDL_Window *m_window = nullptr;
    Scaling m_scaling = Scaling::Sharp;
    ag::lines::Picture m_lines;
    bool m_vsync = false;
    void ApplyVsync();
    // GPU
    SDL_GPUDevice *m_device = nullptr;
    SDL_GPUGraphicsPipeline *m_pipeline = nullptr;
    SDL_GPUSampler *m_sampler = nullptr;
    SDL_GPUTexture *m_picture = nullptr;
    SDL_GPUTransferBuffer *m_transfer = nullptr;
    int m_width = 0, m_height = 0;
    // What is drawn over (the overlay: SetOverlay) or under (the backdrop: SetBackdrop) the picture, the whole window:
    // its pixels, waiting to be sent to the GPU's texture or the renderer's when changed
    struct Layer {
        std::vector<uint32_t> pixels;
        int width = 0, height = 0;
        bool changed = false;
        SDL_GPUTexture *texture = nullptr;
        SDL_GPUTransferBuffer *transfer = nullptr;
        int textureWidth = 0, textureHeight = 0;
        SDL_Texture *rendered = nullptr;
        void Set(const uint32_t *from, int w, int h);
    };
    Layer m_overlay, m_backdrop;
    SDL_GPUGraphicsPipeline *m_overlayPipeline = nullptr;
    // (sent to the GPU's texture in a copy pass of `commands`; false: none to draw)
    bool UploadLayer(SDL_GPUCommandBuffer *commands, Layer &layer);
    // (drawn over the whole window through SDL's renderer)
    void RenderLayer(Layer &layer);
    // (its GPU texture and renderer texture let go; its pixels kept, to be sent to whatever draws next)
    void ReleaseLayer(Layer &layer);
    // SDL's renderer
    SDL_Renderer *m_renderer = nullptr;
    SDL_Texture *m_texture = nullptr, *m_enlarged = nullptr;
    int m_enlargedBy = 0;
    // A shader preset's
    std::unique_ptr<Shading> m_shading;
    std::vector<uint32_t> m_composed;
};

} // namespace port
