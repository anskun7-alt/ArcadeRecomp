// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.

#include "present.h"
#include "ag_lines_draw.h"   // (ArcadeRecomp: the look "Clean lines")

#include "backdrop.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace port {

namespace {
#include "shaders.inc"

    SDL_GPUShader *MakeShader(SDL_GPUDevice *device, SDL_GPUShaderStage stage, const unsigned char *spirv, size_t spirvSize,
                              const char *msl, int samplers, int uniforms) {
        SDL_GPUShaderCreateInfo info = {};
        if (SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_MSL) {
            info.format = SDL_GPU_SHADERFORMAT_MSL;
            info.code = reinterpret_cast<const Uint8 *>(msl);
            info.code_size = strlen(msl);
            info.entrypoint = "main0";
        } else {
            info.format = SDL_GPU_SHADERFORMAT_SPIRV;
            info.code = spirv;
            info.code_size = spirvSize;
            info.entrypoint = "main";
        }
        info.stage = stage;
        info.num_samplers = static_cast<Uint32>(samplers);
        info.num_uniform_buffers = static_cast<Uint32>(uniforms);
        return SDL_CreateGPUShader(device, &info);
    }

    struct Sizes {
        float size[2], scale[2], view[4], shown[2], laid[2];
    };

    // Zoomed (present.h, Zoomed: `pixels` two pictures, one above the other), what the camera shows, at the
    // picture's size: of the one above, the part `view` blended up to the whole (past its edges, black), and the
    // rectangles `keep` of the one below over it where they are
    void Compose(const uint32_t *pixels, int width, int height, const Zoomed &zoomed, std::vector<uint32_t> &out) {
        out.assign(static_cast<size_t>(width) * height, 0);
        auto at = [&](int x, int y) -> uint32_t {
            return x < 0 || y < 0 || x >= width || y >= height ? 0 : pixels[static_cast<size_t>(y) * width + x];
        };
        auto mix = [](uint32_t a, uint32_t b, float by) {
            uint32_t mixed = 0;
            for (int shift = 0; shift < 24; shift += 8) {
                const float from = static_cast<float>((a >> shift) & 0xFF), to = static_cast<float>((b >> shift) & 0xFF);
                mixed |= static_cast<uint32_t>(std::lround(from + (to - from) * by)) << shift;
            }
            return mixed;
        };
        const SDL_FRect &view = zoomed.view;
        for (int y = 0; y < height; y++) {
            const float down = view.y + (y + 0.5f) * view.h / height - 0.5f;
            const int row = static_cast<int>(std::floor(down));
            const float below = down - row;
            for (int x = 0; x < width; x++) {
                const float across = view.x + (x + 0.5f) * view.w / width - 0.5f;
                const int column = static_cast<int>(std::floor(across));
                const float right = across - column;
                out[static_cast<size_t>(y) * width + x] = mix(mix(at(column, row), at(column + 1, row), right),
                                                              mix(at(column, row + 1), at(column + 1, row + 1), right), below);
            }
        }
        if (zoomed.panel) {
            for (size_t n = 0; n < out.size(); n++) {
                const uint32_t laid = pixels[static_cast<size_t>(width) * height + n];
                if (laid >> 24) {
                    out[n] = laid & 0xFFFFFFu;
                }
            }
        }
        for (const SDL_Rect &keep : zoomed.keep) {
            for (int y = std::max(keep.y, 0); y < std::min(keep.y + keep.h, height); y++) {
                for (int x = std::max(keep.x, 0); x < std::min(keep.x + keep.w, width); x++) {
                    out[static_cast<size_t>(y) * width + x] = pixels[static_cast<size_t>(y + height) * width + x];
                }
            }
        }
    }
} // namespace

float PictureShape(int columns, int rows, Shape shape, float window) {
    switch (shape) {
    case Shape::SquarePixels: return static_cast<float>(columns) / rows;
    case Shape::Fill: return window;
    case Shape::Arcade: break;
    }
    // (4:3 for the board's 384 columns, and as much wider as a wider picture has more of them: 16:9 for 512; a picture
    // stood on end, its 224 lines across: 3:4, and as much taller as it has more rows)
    if (rows > columns) {
        return 3.0f / 4.0f * 384.0f / rows;
    }
    return 4.0f / 3.0f * columns / 384.0f;
}

SDL_FRect FitPicture(int width, int height, int columns, int rows, Shape shape, Scaling scaling) {
    const float ratio = PictureShape(columns, rows, shape, height > 0 ? static_cast<float>(width) / height : 1.0f);
    SDL_FRect where;
    if (scaling == Scaling::WholePixels) {
        // As many of the window's rows to one of the picture's as fits with the picture's width too (a
        // picture as wide as the window across, if it fills it); with none that fits, as large as fits
        for (int by = height / rows; by >= 1; by--) {
            where.h = static_cast<float>(by * rows);
            where.w = shape == Shape::Fill ? static_cast<float>(width) : std::round(where.h * ratio);
            if (where.w <= width) {
                where.x = std::floor((width - where.w) / 2);
                where.y = std::floor((height - where.h) / 2);
                return where;
            }
        }
    }
    // (a wide picture in a window of nearly its shape, one as large as the screen with its title bar: the whole window,
    // without thin black edges)
    const float window = height > 0 ? static_cast<float>(width) / height : ratio;
    if (scaling != Scaling::WholePixels && shape == Shape::Arcade && ratio > 1.6f && window > ratio * 0.92f && window < ratio * 1.09f) {
        return {0, 0, static_cast<float>(width), static_cast<float>(height)};
    }
    where.w = std::min<float>(static_cast<float>(width), height * ratio);
    where.h = shape == Shape::Fill ? static_cast<float>(height) : where.w / ratio;
    where.x = (width - where.w) / 2;
    where.y = (height - where.h) / 2;
    return where;
}

Presenter::~Presenter() {
    Close();
}

bool Presenter::MakePipeline(SDL_GPUTextureFormat target, std::string &error) {
    SDL_GPUShader *vertex = MakeShader(m_device, SDL_GPU_SHADERSTAGE_VERTEX, k_present_vert_spirv, sizeof(k_present_vert_spirv),
                                       k_present_vert_msl, 0, 0);
    SDL_GPUShader *fragment = MakeShader(m_device, SDL_GPU_SHADERSTAGE_FRAGMENT, k_present_frag_spirv, sizeof(k_present_frag_spirv),
                                         k_present_frag_msl, 1, 1);
    // (and the overlay's: its texture over the whole window, blended, its alpha premultiplied)
    SDL_GPUShader *overlay = MakeShader(m_device, SDL_GPU_SHADERSTAGE_FRAGMENT, k_overlay_frag_spirv, sizeof(k_overlay_frag_spirv),
                                        k_overlay_frag_msl, 1, 0);
    // (and the blurred backdrop's: one pass of it, backdrop.h)
    SDL_GPUShader *blur = MakeShader(m_device, SDL_GPU_SHADERSTAGE_FRAGMENT, k_backdrop_frag_spirv, sizeof(k_backdrop_frag_spirv),
                                     k_backdrop_frag_msl, 1, 1);
    m_targetFormat = target;
    if (vertex && fragment && overlay) {
        SDL_GPUColorTargetDescription colour = {};
        colour.format = target;
        SDL_GPUGraphicsPipelineCreateInfo info = {};
        info.vertex_shader = vertex;
        info.fragment_shader = fragment;
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.target_info.num_color_targets = 1;
        info.target_info.color_target_descriptions = &colour;
        m_pipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info);
        info.fragment_shader = overlay;
        colour.blend_state.enable_blend = true;
        colour.blend_state.src_color_blendfactor = colour.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        colour.blend_state.dst_color_blendfactor = colour.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        colour.blend_state.color_blend_op = colour.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        m_overlayPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info);
        if (blur) {
            colour.blend_state = {};
            info.fragment_shader = blur;
            m_blurPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info); // (none: no blurred backdrop)
        }
    }
    for (SDL_GPUShader *shader : {vertex, fragment, overlay, blur}) {
        if (shader) {
            SDL_ReleaseGPUShader(m_device, shader);
        }
    }
    SDL_GPUSamplerCreateInfo sampler = {};
    sampler.min_filter = sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
    sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    sampler.address_mode_u = sampler.address_mode_v = sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    m_sampler = SDL_CreateGPUSampler(m_device, &sampler);
    if (!m_pipeline || !m_overlayPipeline || !m_sampler) {
        error = SDL_GetError();
        return false;
    }
    return true;
}

bool Presenter::OpenGpu(SDL_Window *window, std::string &error) {
    m_device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL, false, nullptr);
    if (!m_device) {
        error = SDL_GetError();
        return false;
    }
    SDL_GPUTextureFormat target = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    if (window) {
        if (!SDL_ClaimWindowForGPUDevice(m_device, window)) {
            error = SDL_GetError();
            SDL_DestroyGPUDevice(m_device);
            m_device = nullptr;
            return false;
        }
        ApplyVsync();
        target = SDL_GetGPUSwapchainTextureFormat(m_device, window);
    }
    if (!MakePipeline(target, error)) {
        Close();
        return false;
    }
    return true;
}

void Presenter::SetBlurredBackdrop(bool on, int strength) {
    m_blur = on;
    m_blurStrength = strength;
    if (m_shading) {
        m_shading->SetBackdrop(on, strength);
    }
}

void Presenter::HoldBlurredBackdrop(bool on) {
    m_blurHeld = on;
    if (m_shading) {
        m_shading->HoldBackdrop(on);
    }
}

void Presenter::SetVsync(bool on) {
    if (on != m_vsync) {
        m_vsync = on;
        ApplyVsync();
    }
}

void Presenter::ApplyVsync() {
    if (m_shading) {
        m_shading->SetVsync(m_vsync);
    } else if (m_device && m_window) {
        // Off: frames are paced by the port, to the board's rate, and the picture is shown as soon as it is made,
        // where the window lets it be (no waiting for the screen, which would hold the game's controls back too).
        // On: at the screen's refresh (VSYNC, which every window has)
        // With vsync, one frame in flight: the picture made is the next shown, none queued behind another (input lag);
        // without, the port paces the frames and the queue is empty anyway (two: a slow GPU's frame not left out)
        SDL_SetGPUAllowedFramesInFlight(m_device, m_vsync ? 1 : 2);
        if (m_vsync) {
            SDL_SetGPUSwapchainParameters(m_device, m_window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_VSYNC);
        } else {
            for (const SDL_GPUPresentMode mode : {SDL_GPU_PRESENTMODE_IMMEDIATE, SDL_GPU_PRESENTMODE_MAILBOX}) {
                if (SDL_WindowSupportsGPUPresentMode(m_device, m_window, mode)) {
                    SDL_SetGPUSwapchainParameters(m_device, m_window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode);
                    break;
                }
            }
        }
    } else if (m_renderer) {
        SDL_SetRenderVSync(m_renderer, m_vsync ? 1 : 0);
    }
}

bool Presenter::OpenShaded(SDL_Window *window, const std::string &preset, std::string &error) {
    m_window = window;
    m_shading = std::make_unique<Shading>();
    if (!m_shading->Open(window, error) || !m_shading->Load(preset, error)) {
        m_shading.reset();
        return false;
    }
    m_shading->SetBackdrop(m_blur, m_blurStrength);
    m_overlay.changed = !m_overlay.pixels.empty(); // (the overlay and backdrop, to the new window's OpenGL)
    m_backdrop.changed = !m_backdrop.pixels.empty();
    ApplyVsync();
    return true;
}

bool Presenter::Open(SDL_Window *window, bool gpu, std::string &error) {
    m_window = window;
    if (gpu && !getenv("AG_TEST_WINDOW") && OpenGpu(window, error)) { // (tests: KeepShown)
        return true;
    }
    m_renderer = SDL_CreateRenderer(window, nullptr);
    if (!m_renderer) {
        error = SDL_GetError();
        return false;
    }
    ApplyVsync(); // (frames are paced by the port, to the board's rate, unless vsync is on)
    return true;
}

void Presenter::Close() {
    m_shading.reset();
    if (m_device) {
        if (m_transfer) {
            SDL_ReleaseGPUTransferBuffer(m_device, m_transfer);
        }
        if (m_picture) {
            SDL_ReleaseGPUTexture(m_device, m_picture);
        }
        if (m_sampler) {
            SDL_ReleaseGPUSampler(m_device, m_sampler);
        }
        if (m_pipeline) {
            SDL_ReleaseGPUGraphicsPipeline(m_device, m_pipeline);
        }
        if (m_overlayPipeline) {
            SDL_ReleaseGPUGraphicsPipeline(m_device, m_overlayPipeline);
        }
        ReleaseBlur();
        if (m_blurPipeline) {
            SDL_ReleaseGPUGraphicsPipeline(m_device, m_blurPipeline);
        }
        ReleaseLayer(m_overlay);
        ReleaseLayer(m_backdrop);
        if (m_window) {
            SDL_ReleaseWindowFromGPUDevice(m_device, m_window);
        }
        SDL_DestroyGPUDevice(m_device);
    }
    m_device = nullptr;
    m_pipeline = m_overlayPipeline = m_blurPipeline = nullptr;
    for (SDL_Texture *texture : m_blurTextures) {
        SDL_DestroyTexture(texture);
    }
    m_blurTextures.clear();
    m_blurFromW = m_blurFromH = 0;
    ReleaseLayer(m_overlay); // (sent again to whatever draws next)
    ReleaseLayer(m_backdrop);
    m_sampler = nullptr;
    m_picture = nullptr;
    m_transfer = nullptr;
    for (SDL_Texture *texture : {m_texture, m_enlarged}) {
        if (texture) {
            SDL_DestroyTexture(texture);
        }
    }
    m_texture = m_enlarged = nullptr;
    if (m_renderer) {
        SDL_DestroyRenderer(m_renderer);
    }
    m_renderer = nullptr;
    m_width = m_height = m_enlargedBy = 0;
}

void Presenter::Size(int &width, int &height) const {
    if (m_shading) {
        m_shading->Size(width, height);
    } else if (m_renderer) {
        SDL_GetRenderOutputSize(m_renderer, &width, &height);
    } else {
        SDL_GetWindowSizeInPixels(m_window, &width, &height);
    }
}

bool Presenter::Upload(SDL_GPUCommandBuffer *commands, const uint32_t *pixels, int width, int height) {
    if (width != m_width || height != m_height) {
        if (m_picture) {
            SDL_ReleaseGPUTexture(m_device, m_picture);
        }
        if (m_transfer) {
            SDL_ReleaseGPUTransferBuffer(m_device, m_transfer);
        }
        SDL_GPUTextureCreateInfo texture = {};
        texture.type = SDL_GPU_TEXTURETYPE_2D;
        texture.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        texture.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        texture.width = static_cast<Uint32>(width);
        texture.height = static_cast<Uint32>(height);
        texture.layer_count_or_depth = 1;
        texture.num_levels = 1;
        m_picture = SDL_CreateGPUTexture(m_device, &texture);
        SDL_GPUTransferBufferCreateInfo transfer = {};
        transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transfer.size = static_cast<Uint32>(width * height * 4);
        m_transfer = SDL_CreateGPUTransferBuffer(m_device, &transfer);
        m_width = width;
        m_height = height;
    }
    if (!m_picture || !m_transfer) {
        return false;
    }
    void *to = SDL_MapGPUTransferBuffer(m_device, m_transfer, true);
    if (!to) {
        return false;
    }
    memcpy(to, pixels, static_cast<size_t>(width) * height * 4);
    SDL_UnmapGPUTransferBuffer(m_device, m_transfer);
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
    SDL_GPUTextureTransferInfo from = {};
    from.transfer_buffer = m_transfer;
    from.pixels_per_row = static_cast<Uint32>(width);
    from.rows_per_layer = static_cast<Uint32>(height);
    SDL_GPUTextureRegion region = {};
    region.texture = m_picture;
    region.w = static_cast<Uint32>(width);
    region.h = static_cast<Uint32>(height);
    region.d = 1;
    SDL_UploadToGPUTexture(copy, &from, &region, true);
    SDL_EndGPUCopyPass(copy);
    return true;
}

void Presenter::Layer::Set(const uint32_t *from, int w, int h) {
    if (!from) {
        changed = changed || !pixels.empty();
        pixels.clear();
        return;
    }
    pixels.assign(from, from + static_cast<size_t>(w) * h);
    width = w;
    height = h;
    changed = true;
}

void Presenter::SetOverlay(const uint32_t *pixels, int width, int height) {
    m_overlay.Set(pixels, width, height);
}

void Presenter::SetBackdrop(const uint32_t *pixels, int width, int height) {
    m_backdrop.Set(pixels, width, height);
}

void Presenter::ReleaseLayer(Layer &layer) {
    if (m_device) {
        if (layer.texture) {
            SDL_ReleaseGPUTexture(m_device, layer.texture);
        }
        if (layer.transfer) {
            SDL_ReleaseGPUTransferBuffer(m_device, layer.transfer);
        }
    }
    if (layer.rendered) {
        SDL_DestroyTexture(layer.rendered);
    }
    layer.texture = nullptr;
    layer.transfer = nullptr;
    layer.rendered = nullptr;
    layer.textureWidth = layer.textureHeight = 0;
    layer.changed = !layer.pixels.empty();
}

bool Presenter::UploadLayer(SDL_GPUCommandBuffer *commands, Layer &layer) {
    if (layer.pixels.empty()) {
        return false;
    }
    if (!layer.changed) {
        return layer.texture != nullptr;
    }
    layer.changed = false;
    if (layer.width != layer.textureWidth || layer.height != layer.textureHeight) {
        if (layer.texture) {
            SDL_ReleaseGPUTexture(m_device, layer.texture);
        }
        if (layer.transfer) {
            SDL_ReleaseGPUTransferBuffer(m_device, layer.transfer);
        }
        SDL_GPUTextureCreateInfo texture = {};
        texture.type = SDL_GPU_TEXTURETYPE_2D;
        texture.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        texture.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        texture.width = static_cast<Uint32>(layer.width);
        texture.height = static_cast<Uint32>(layer.height);
        texture.layer_count_or_depth = 1;
        texture.num_levels = 1;
        layer.texture = SDL_CreateGPUTexture(m_device, &texture);
        SDL_GPUTransferBufferCreateInfo transfer = {};
        transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transfer.size = static_cast<Uint32>(layer.width * layer.height * 4);
        layer.transfer = SDL_CreateGPUTransferBuffer(m_device, &transfer);
        layer.textureWidth = layer.width;
        layer.textureHeight = layer.height;
    }
    if (!layer.texture || !layer.transfer) {
        return false;
    }
    void *to = SDL_MapGPUTransferBuffer(m_device, layer.transfer, true);
    if (!to) {
        return false;
    }
    memcpy(to, layer.pixels.data(), layer.pixels.size() * 4);
    SDL_UnmapGPUTransferBuffer(m_device, layer.transfer);
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
    SDL_GPUTextureTransferInfo from = {};
    from.transfer_buffer = layer.transfer;
    from.pixels_per_row = static_cast<Uint32>(layer.width);
    from.rows_per_layer = static_cast<Uint32>(layer.height);
    SDL_GPUTextureRegion region = {};
    region.texture = layer.texture;
    region.w = static_cast<Uint32>(layer.width);
    region.h = static_cast<Uint32>(layer.height);
    region.d = 1;
    SDL_UploadToGPUTexture(copy, &from, &region, true);
    SDL_EndGPUCopyPass(copy);
    return true;
}

void Presenter::RenderLayer(Layer &layer) {
    if (layer.pixels.empty()) {
        return;
    }
    if (layer.changed || !layer.rendered) {
        layer.changed = false;
        float w = 0, h = 0;
        if (!layer.rendered || !SDL_GetTextureSize(layer.rendered, &w, &h) || w != layer.width || h != layer.height) {
            if (layer.rendered) {
                SDL_DestroyTexture(layer.rendered);
            }
            layer.rendered = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, layer.width, layer.height);
            if (!layer.rendered) {
                return;
            }
            SDL_SetTextureBlendMode(layer.rendered, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
            SDL_SetTextureScaleMode(layer.rendered, SDL_SCALEMODE_LINEAR);
        }
        SDL_UpdateTexture(layer.rendered, nullptr, layer.pixels.data(), layer.width * static_cast<int>(sizeof(uint32_t)));
    }
    SDL_RenderTexture(m_renderer, layer.rendered, nullptr, nullptr);
}

void Presenter::ReleaseBlur() {
    for (int i = 0; i < 4; i++) {
        if (m_bd[i] && m_device) {
            SDL_ReleaseGPUTexture(m_device, m_bd[i]);
        }
        m_bd[i] = nullptr;
        m_bdW[i] = m_bdH[i] = 0;
    }
    m_bdShown = nullptr;
}

// One pass of backdrop.frag from `from` into `target` (all of it), or, with `pass`, into the window's pass as it is (its
// viewport set); `stepX`, `stepY`: the taps' distance in `from`'s uv (none: a plain copy), `map` the part of `from` drawn
void Presenter::BlurPass(SDL_GPUCommandBuffer *commands, SDL_GPURenderPass *pass, SDL_GPUTexture *target, SDL_GPUTexture *from, float stepX, float stepY,
                         float bright, const float *map) {
    const bool own = pass == nullptr;
    if (own) {
        SDL_GPUColorTargetInfo info = {};
        info.texture = target;
        info.load_op = SDL_GPU_LOADOP_DONT_CARE;
        info.store_op = SDL_GPU_STOREOP_STORE;
        pass = SDL_BeginGPURenderPass(commands, &info, 1, nullptr);
    }
    SDL_BindGPUGraphicsPipeline(pass, m_blurPipeline);
    const SDL_GPUTextureSamplerBinding binding = {from, m_sampler};
    SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
    const float uniforms[8] = {stepX, stepY, bright, 0, map[0], map[1], map[2], map[3]};
    SDL_PushGPUFragmentUniformData(commands, 0, uniforms, sizeof uniforms);
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    if (own) {
        SDL_EndGPURenderPass(pass);
    }
}

// The picture (the top left `width` x `height` of `picture`, a texture `textureW` x `textureH`, drawn over `where`) into
// a quarter of its size as the window shows it, then halved to the size Side art blur blurs it at (BackdropDivisor: a
// quarter, an eighth or a sixteenth), blurred there in two rounds across and down
void Presenter::BuildBlur(SDL_GPUCommandBuffer *commands, SDL_GPUTexture *picture, float textureW, float textureH, float width, float height,
                          const SDL_FRect &where) {
    if (m_blurHeld && m_bd[2]) {
        port::BackdropCover(where.w, where.h, static_cast<float>(m_targetWidth), static_cast<float>(m_targetHeight), m_bdMap);
        m_bdShown = m_bd[2];
        return;
    }
    const int at = port::BackdropDivisor(m_blurStrength);
    const int div[4] = {4, std::min(8, at), at, at}; // (one the same size as the one before it: a plain copy)
    int w[4], h[4];
    for (int i = 0; i < 4; i++) {
        w[i] = std::max(8, static_cast<int>(where.w / static_cast<float>(div[i])));
        h[i] = std::max(8, static_cast<int>(where.h / static_cast<float>(div[i])));
        if (!m_bd[i] || m_bdW[i] != w[i] || m_bdH[i] != h[i]) {
            if (m_bd[i]) {
                SDL_WaitForGPUIdle(m_device); // (a size change, as the window is resized: not each frame)
                SDL_ReleaseGPUTexture(m_device, m_bd[i]);
            }
            SDL_GPUTextureCreateInfo info = {};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = m_targetFormat;
            info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            info.width = static_cast<Uint32>(w[i]);
            info.height = static_cast<Uint32>(h[i]);
            info.layer_count_or_depth = 1;
            info.num_levels = 1;
            m_bd[i] = SDL_CreateGPUTexture(m_device, &info);
            m_bdW[i] = w[i];
            m_bdH[i] = h[i];
            if (!m_bd[i]) {
                return;
            }
        }
    }
    const float part[4] = {width / textureW, height / textureH, 0, 0};
    const float all[4] = {1, 1, 0, 0};
    BlurPass(commands, nullptr, m_bd[0], picture, 0, 0, 1, part);
    BlurPass(commands, nullptr, m_bd[1], m_bd[0], 0, 0, 1, all); // (each a plain halving: the mean of four texels)
    BlurPass(commands, nullptr, m_bd[2], m_bd[1], 0, 0, 1, all);
    // (two rounds of across and down, the taps a texel apart: at an eighth, 1440 pixels across are 180 texels)
    const float sx = 1.0f / static_cast<float>(w[2]), sy = 1.0f / static_cast<float>(h[2]);
    BlurPass(commands, nullptr, m_bd[3], m_bd[2], sx, 0, 1, all);
    BlurPass(commands, nullptr, m_bd[2], m_bd[3], 0, sy, 1, all);
    BlurPass(commands, nullptr, m_bd[3], m_bd[2], sx, 0, 1, all);
    BlurPass(commands, nullptr, m_bd[2], m_bd[3], 0, sy, 1, all);
    port::BackdropCover(where.w, where.h, static_cast<float>(m_targetWidth), static_cast<float>(m_targetHeight), m_bdMap);
    m_bdShown = m_bd[2];
}

// SDL's renderer: the picture (`sourceW` x `sourceH`, the top left of `picture`) halved with linear filtering into
// small textures, down to about BackdropSmallest across (80 at Medium), and the last stretched to cover the window,
// dimmed; nothing is read back
void Presenter::RenderBlur(SDL_Texture *picture, float sourceW, float sourceH, const SDL_FRect &where) {
    const bool held = m_blurHeld && !m_blurTextures.empty();
    if (!held && (m_blurTextures.empty() || static_cast<int>(sourceW) != m_blurFromW || static_cast<int>(sourceH) != m_blurFromH ||
                  m_blurStrength != m_blurMadeStrength)) {
        for (SDL_Texture *t : m_blurTextures) {
            SDL_DestroyTexture(t);
        }
        m_blurTextures.clear();
        m_blurFromW = static_cast<int>(sourceW);
        m_blurFromH = static_cast<int>(sourceH);
        m_blurMadeStrength = m_blurStrength;
        // (each halving twice as blurred: down to about 160 across (Light), 80 (Medium) or 40 (Heavy))
        const int smallest = port::BackdropSmallest(m_blurStrength);
        for (int bw = m_blurFromW / 2, bh = m_blurFromH / 2; bw >= smallest && bh >= smallest * 3 / 5; bw /= 2, bh /= 2) {
            SDL_Texture *t = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, bw, bh);
            if (!t) {
                break;
            }
            SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
            m_blurTextures.push_back(t);
        }
    }
    if (m_blurTextures.empty()) {
        return;
    }
    SDL_Texture *from = held ? m_blurTextures.back() : picture;
    if (!held) {
        SDL_ScaleMode was = SDL_SCALEMODE_NEAREST;
        SDL_GetTextureScaleMode(picture, &was);
        SDL_SetTextureScaleMode(picture, SDL_SCALEMODE_LINEAR);
        SDL_FRect source = {0, 0, sourceW, sourceH};
        for (SDL_Texture *t : m_blurTextures) {
            SDL_SetRenderTarget(m_renderer, t);
            SDL_RenderTexture(m_renderer, from, from == picture ? &source : nullptr, nullptr);
            from = t;
        }
        SDL_SetRenderTarget(m_renderer, nullptr);
        SDL_SetTextureScaleMode(picture, was);
    }
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(m_renderer, &ow, &oh);
    float map[4];
    port::BackdropCover(where.w, where.h, static_cast<float>(ow), static_cast<float>(oh), map);
    const SDL_FRect crop = {map[2] * static_cast<float>(from->w), map[3] * static_cast<float>(from->h), map[0] * static_cast<float>(from->w),
                            map[1] * static_cast<float>(from->h)};
    const Uint8 level = static_cast<Uint8>(port::kBackdropBright * 255.0f + 0.5f);
    SDL_SetTextureColorMod(from, level, level, level);
    SDL_RenderTexture(m_renderer, from, &crop, nullptr);
    SDL_SetTextureColorMod(from, 255, 255, 255);
}

void Presenter::Draw(SDL_GPUCommandBuffer *commands, SDL_GPUTexture *target, const SDL_FRect &where, const Zoomed *zoomed, Uint32 targetWidth,
                     Uint32 targetHeight) {
    const bool overlay = UploadLayer(commands, m_overlay);
    // (the blurred backdrop in place of the backdrop's pixels: made from the picture before the window's pass; zoomed, from
    // the upper of the texture's two pictures, the game's own)
    m_bdShown = nullptr;
    m_targetWidth = targetWidth;
    m_targetHeight = targetHeight;
    if (m_blur && m_blurPipeline && targetWidth && targetHeight && where.w >= 1 && where.h >= 1) {
        BuildBlur(commands, m_picture, static_cast<float>(m_width), static_cast<float>(m_height), static_cast<float>(m_width),
                  static_cast<float>(zoomed ? m_height / 2 : m_height), where);
    }
    const bool backdrop = !m_bdShown && UploadLayer(commands, m_backdrop);
    SDL_GPUColorTargetInfo colour = {};
    colour.texture = target;
    colour.clear_color = {0, 0, 0, 1};
    colour.load_op = SDL_GPU_LOADOP_CLEAR;
    colour.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(commands, &colour, 1, nullptr);
    // (a layer, the backdrop or the overlay, over the whole window)
    auto layer = [&](SDL_GPUTexture *texture) {
        const SDL_Rect all = {0, 0, static_cast<int>(targetWidth), static_cast<int>(targetHeight)};
        SDL_SetGPUScissor(pass, &all);
        const SDL_GPUViewport whole = {0, 0, static_cast<float>(targetWidth), static_cast<float>(targetHeight), 0, 1};
        SDL_SetGPUViewport(pass, &whole);
        SDL_BindGPUGraphicsPipeline(pass, m_overlayPipeline);
        const SDL_GPUTextureSamplerBinding over = {texture, m_sampler};
        SDL_BindGPUFragmentSamplers(pass, 0, &over, 1);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    };
    if (m_bdShown) {
        const SDL_Rect all = {0, 0, static_cast<int>(targetWidth), static_cast<int>(targetHeight)};
        SDL_SetGPUScissor(pass, &all);
        const SDL_GPUViewport whole = {0, 0, static_cast<float>(targetWidth), static_cast<float>(targetHeight), 0, 1};
        SDL_SetGPUViewport(pass, &whole);
        BlurPass(commands, pass, nullptr, m_bdShown, 0, 0, port::kBackdropBright, m_bdMap);
    } else if (backdrop && targetWidth && targetHeight) {
        layer(m_backdrop.texture);
    }
    SDL_BindGPUGraphicsPipeline(pass, m_pipeline);
    const SDL_GPUViewport viewport = {where.x, where.y, where.w, where.h, 0, 1};
    SDL_SetGPUViewport(pass, &viewport);
    const SDL_GPUTextureSamplerBinding binding = {m_picture, m_sampler};
    SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
    // (zoomed, the texture is two pictures, one above the other: present.h, Zoomed)
    const float width = static_cast<float>(m_width), height = static_cast<float>(zoomed ? m_height / 2 : m_height);
    const float tall = static_cast<float>(m_height);
    // The part `view` of the texture (its pixels) over the whole of `where`, drawn only inside `clip` (the window's pixels);
    // `laid`, only where its alpha is set
    auto part = [&](const SDL_FRect &view, const SDL_Rect &clip, bool laid = false) {
        SDL_SetGPUScissor(pass, &clip);
        // (blended all over: as if each of the picture's pixels took one of the screen's, which the shader blends
        // from edge to edge)
        const bool smooth = m_scaling == Scaling::Smooth || m_scaling == Scaling::Lines;
        const Sizes sizes = {{width, tall},
                             {smooth ? 1.0f : std::floor(where.w / view.w + 0.999f), smooth ? 1.0f : std::floor(where.h / view.h + 0.999f)},
                             {view.x / width, view.y / tall, view.w / width, view.h / tall},
                             {width, view.y >= height ? tall : height}, {laid ? 1.0f : 0.0f, 0}};
        SDL_PushGPUFragmentUniformData(commands, 0, &sizes, sizeof(sizes));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    };
    // (a rectangle of the picture's pixels, where it is in the window)
    auto inWindow = [&](float x, float y, float w, float h) {
        const int left = static_cast<int>(std::lround(where.x + x * where.w / width));
        const int top = static_cast<int>(std::lround(where.y + y * where.h / height));
        return SDL_Rect{left, top, static_cast<int>(std::lround(where.x + (x + w) * where.w / width)) - left,
                        static_cast<int>(std::lround(where.y + (y + h) * where.h / height)) - top};
    };
    part(zoomed ? zoomed->view : SDL_FRect{0, 0, width, height}, inWindow(0, 0, width, height));
    if (zoomed && zoomed->panel) {
        part({0, height, width, height}, inWindow(0, 0, width, height), true);
    }
    if (zoomed) {
        for (const SDL_Rect &keep : zoomed->keep) {
            part({0, height, width, height}, inWindow(static_cast<float>(keep.x), static_cast<float>(keep.y), static_cast<float>(keep.w), static_cast<float>(keep.h)));
        }
    }
    if (overlay && targetWidth && targetHeight) {
        layer(m_overlay.texture);
    }
    SDL_EndGPURenderPass(pass);
}

bool Presenter::ShowDrawn(const std::function<SDL_GPUTexture *(SDL_GPUCommandBuffer *)> &draw, int width, int height,
                          const SDL_FRect &where, const Zoomed *zoomed) {
    if (m_shading || !m_device) {
        return false;
    }
    SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(m_device);
    if (!commands) {
        return true;
    }
    SDL_GPUTexture *screen = nullptr;
    Uint32 screenWidth = 0, screenHeight = 0;
    if ((m_vsync ? SDL_WaitAndAcquireGPUSwapchainTexture(commands, m_window, &screen, &screenWidth, &screenHeight)
                 : SDL_AcquireGPUSwapchainTexture(commands, m_window, &screen, &screenWidth, &screenHeight)) &&
        screen) {
        if (SDL_GPUTexture *picture = draw(commands)) {
            // (the drawn picture in the uploaded one's place for this frame: Draw samples m_picture, m_width x m_height)
            SDL_GPUTexture *const kept = m_picture;
            const int keptWidth = m_width, keptHeight = m_height;
            m_picture = picture;
            m_width = width;
            m_height = zoomed ? 2 * height : height;
            Draw(commands, screen, where, zoomed, screenWidth, screenHeight);
            m_picture = kept;
            m_width = keptWidth;
            m_height = keptHeight;
        }
    }
    SDL_SubmitGPUCommandBuffer(commands);
    return true;
}

// (ArcadeRecomp, for tests: AG_TEST_WINDOW=NAME@FROM-TO/STEP: what the window shows, its pictures from FROM to TO, one in STEP,
// kept as NAME_n.bmp; the window is then drawn with SDL's renderer, which can be read)
static const char *const kKept = getenv("AG_TEST_WINDOW");
static void KeepShown(SDL_Renderer *renderer) {
    static int shown = 0, from = 0, to = 0, step = 1;
    const char *at = kKept ? strrchr(kKept, '@') : nullptr;
    if (!at || (!shown++ && sscanf(at, "@%d-%d/%d", &from, &to, &step) != 3) || shown < from || shown > to || (shown - from) % std::max(1, step)) {
        return;
    }
    if (SDL_Surface *picture = SDL_RenderReadPixels(renderer, nullptr)) {
        SDL_SaveBMP(picture, (std::string(kKept, at) + "_" + std::to_string(shown) + ".bmp").c_str());
        SDL_DestroySurface(picture);
    }
}

void Presenter::Show(const uint32_t *pixels, int width, int height, const SDL_FRect &where, const Zoomed *zoomed, bool shade) {
    if (m_shading) {
        // Zoomed, the preset draws the whole picture and the camera closes in on what it drew, scanlines and all,
        // as on a monitor (shading.h); the menu, not through the preset, is given what the camera sees
        if (zoomed && !shade) {
            Compose(pixels, width, height, *zoomed, m_composed);
            pixels = m_composed.data();
        }
        for (Layer *layer : {&m_overlay, &m_backdrop}) {
            if (layer->changed) {
                layer->changed = false;
                m_shading->SetLayer(layer == &m_overlay ? Shading::kOverlay : Shading::kBackdrop, layer->pixels.empty() ? nullptr : layer->pixels.data(),
                                    layer->width, layer->height);
            }
        }
        m_shading->Show(pixels, width, height, where, shade, shade ? zoomed : nullptr);
        return;
    }
    // (clean lines: the game's own picture, four times as large; not the menu's, which is drawn for the window already)
    if (m_scaling == Scaling::Lines && !zoomed && width * height <= 640 * 256) {
        if (const uint32_t *fine = m_lines.draw(pixels, width, height, width)) {
            pixels = fine;
            width *= ag::lines::kBy;
            height *= ag::lines::kBy;
        }
    }
    if (m_device) {
        SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(m_device);
        if (!commands) {
            return;
        }
        SDL_GPUTexture *screen = nullptr;
        Uint32 screenWidth = 0, screenHeight = 0;
        // (without vsync, not the call that waits for a free picture of the window's: a frame that cannot be shown
        // is left out; with it, the wait is the screen's refresh, and every frame is shown)
        if ((m_vsync ? SDL_WaitAndAcquireGPUSwapchainTexture(commands, m_window, &screen, &screenWidth, &screenHeight)
                     : SDL_AcquireGPUSwapchainTexture(commands, m_window, &screen, &screenWidth, &screenHeight)) &&
            screen &&
            Upload(commands, pixels, width, zoomed ? 2 * height : height)) {
            Draw(commands, screen, where, zoomed, screenWidth, screenHeight);
        }
        SDL_SubmitGPUCommandBuffer(commands);
        return;
    }
    if (zoomed && zoomed->panel) {
        // (SDL's renderer: with the panel laid over, what the camera shows is put together at the picture's size first)
        Compose(pixels, width, height, *zoomed, m_composed);
        pixels = m_composed.data();
        zoomed = nullptr;
    }
    // (zoomed, the texture is two pictures, one above the other: present.h, Zoomed)
    const int tall = zoomed ? 2 * height : height;
    if (!m_texture || width != m_width || tall != m_height) {
        if (m_texture) {
            SDL_DestroyTexture(m_texture);
        }
        m_texture = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_XBGR8888, SDL_TEXTUREACCESS_STREAMING, width, tall);
        SDL_SetTextureScaleMode(m_texture, SDL_SCALEMODE_NEAREST);
        m_width = width;
        m_height = tall;
        m_enlargedBy = 0;
    }
    SDL_UpdateTexture(m_texture, nullptr, pixels, width * static_cast<int>(sizeof(uint32_t)));
    // Zoomed: the part shown, then each rectangle kept as it is, from a texture `by` times the picture's size
    auto draw = [&](SDL_Texture *texture, float by) {
        const SDL_FRect whole = {0, 0, static_cast<float>(width), static_cast<float>(height)};
        const SDL_FRect &view = zoomed ? zoomed->view : whole;
        // (of the view, only what is on the picture: past its edges is black)
        const float left = std::max(view.x, 0.0f), top = std::max(view.y, 0.0f);
        const float right = std::min(view.x + view.w, whole.w), bottom = std::min(view.y + view.h, whole.h);
        if (right > left && bottom > top) {
            const SDL_FRect from = {left * by, top * by, (right - left) * by, (bottom - top) * by};
            const float across = where.w / view.w, down = where.h / view.h;
            const SDL_FRect to = {where.x + (left - view.x) * across, where.y + (top - view.y) * down, (right - left) * across, (bottom - top) * down};
            SDL_RenderTexture(m_renderer, texture, &from, &to);
        }
        if (zoomed) {
            const float across = where.w / width, down = where.h / height;
            for (const SDL_Rect &keep : zoomed->keep) {
                const SDL_FRect part = {keep.x * by, (keep.y + height) * by, keep.w * by, keep.h * by};
                const SDL_FRect to = {where.x + keep.x * across, where.y + keep.y * down, keep.w * across, keep.h * down};
                SDL_RenderTexture(m_renderer, texture, &part, &to);
            }
        }
    };
    // (the overlay over all of it: SetOverlay)
    auto overlay = [&] {
        RenderLayer(m_overlay);
        KeepShown(m_renderer);
    };
    if (m_scaling == Scaling::Smooth || m_scaling == Scaling::Lines) {
        // (blended all over: the picture as it is, fitted smoothly)
        SDL_SetTextureScaleMode(m_texture, SDL_SCALEMODE_LINEAR);
        SDL_SetRenderDrawColor(m_renderer, 0, 0, 0, 255);
        SDL_RenderClear(m_renderer);
        if (m_blur) {
            RenderBlur(m_texture, static_cast<float>(width), static_cast<float>(height), where);
        } else {
            RenderLayer(m_backdrop);
        }
        draw(m_texture, 1);
        overlay();
        SDL_RenderPresent(m_renderer);
        return;
    }
    SDL_SetTextureScaleMode(m_texture, SDL_SCALEMODE_NEAREST);
    // The picture's pixels are not square, so it never fits the window a whole number of times across. To keep
    // the pixels crisp and even it is first enlarged a whole number of times (each pixel a sharp block), and
    // that is then fitted to the window smoothly.
    const int by = std::clamp(static_cast<int>(where.h / (zoomed ? zoomed->view.h : static_cast<float>(height)) + 0.999f), 1, 8);
    if (by != m_enlargedBy) {
        if (m_enlarged) {
            SDL_DestroyTexture(m_enlarged);
        }
        m_enlarged = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_XBGR8888, SDL_TEXTUREACCESS_TARGET, width * by, tall * by);
        if (m_enlarged) {
            SDL_SetTextureScaleMode(m_enlarged, SDL_SCALEMODE_LINEAR);
        }
        m_enlargedBy = by;
    }
    if (m_enlarged) {
        SDL_SetRenderTarget(m_renderer, m_enlarged);
        SDL_RenderTexture(m_renderer, m_texture, nullptr, nullptr);
        SDL_SetRenderTarget(m_renderer, nullptr);
    }
    SDL_SetRenderDrawColor(m_renderer, 0, 0, 0, 255);
    SDL_RenderClear(m_renderer);
    if (m_blur) {
        RenderBlur(m_texture, static_cast<float>(width), static_cast<float>(height), where);
    } else {
        RenderLayer(m_backdrop);
    }
    draw(m_enlarged ? m_enlarged : m_texture, m_enlarged ? static_cast<float>(by) : 1.0f);
    overlay();
    SDL_RenderPresent(m_renderer);
}

bool Presenter::Render(const uint32_t *pixels, int width, int height, int outWidth, int outHeight, const SDL_FRect &where,
                       Scaling scaling, std::vector<uint32_t> &out, std::string &error, const Zoomed *zoomed, int blur,
                       const uint32_t *backdrop, int backdropWidth, int backdropHeight) {
    Presenter p;
    p.SetBackdrop(backdrop, backdropWidth, backdropHeight);
    p.SetBlurredBackdrop(blur >= 0, std::max(blur, 0));
    p.m_scaling = scaling;
    if (!p.OpenGpu(nullptr, error)) {
        return false;
    }
    SDL_GPUDevice *device = p.m_device;
    SDL_GPUTextureCreateInfo texture = {};
    texture.type = SDL_GPU_TEXTURETYPE_2D;
    texture.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    texture.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    texture.width = static_cast<Uint32>(outWidth);
    texture.height = static_cast<Uint32>(outHeight);
    texture.layer_count_or_depth = 1;
    texture.num_levels = 1;
    SDL_GPUTexture *target = SDL_CreateGPUTexture(device, &texture);
    SDL_GPUTransferBufferCreateInfo transfer = {};
    transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transfer.size = static_cast<Uint32>(outWidth * outHeight * 4);
    SDL_GPUTransferBuffer *download = SDL_CreateGPUTransferBuffer(device, &transfer);
    SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(device);
    bool ok = target && download && commands && p.Upload(commands, pixels, width, zoomed ? 2 * height : height);
    if (ok) {
        p.Draw(commands, target, where, zoomed, static_cast<Uint32>(outWidth), static_cast<Uint32>(outHeight));
        SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
        SDL_GPUTextureRegion region = {};
        region.texture = target;
        region.w = static_cast<Uint32>(outWidth);
        region.h = static_cast<Uint32>(outHeight);
        region.d = 1;
        SDL_GPUTextureTransferInfo to = {};
        to.transfer_buffer = download;
        to.pixels_per_row = static_cast<Uint32>(outWidth);
        to.rows_per_layer = static_cast<Uint32>(outHeight);
        SDL_DownloadFromGPUTexture(copy, &region, &to);
        SDL_EndGPUCopyPass(copy);
        SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
        ok = fence && SDL_WaitForGPUFences(device, true, &fence, 1);
        if (fence) {
            SDL_ReleaseGPUFence(device, fence);
        }
        if (ok) {
            const void *from = SDL_MapGPUTransferBuffer(device, download, false);
            ok = from != nullptr;
            if (ok) {
                out.resize(static_cast<size_t>(outWidth) * outHeight);
                memcpy(out.data(), from, out.size() * 4);
                SDL_UnmapGPUTransferBuffer(device, download);
            }
        }
    } else if (commands) {
        SDL_SubmitGPUCommandBuffer(commands);
    }
    if (!ok) {
        error = SDL_GetError();
    }
    if (download) {
        SDL_ReleaseGPUTransferBuffer(device, download);
    }
    if (target) {
        SDL_ReleaseGPUTexture(device, target);
    }
    return ok;
}

} // namespace port
