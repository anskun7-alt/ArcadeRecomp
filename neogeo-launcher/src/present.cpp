/* Game window: picture output through OpenGL, optional RetroArch slang shader presets via librashader, and the
 * in-game menu (Dear ImGui).
 *
 * - The emulated frame (ARGB8888) is uploaded into a texture. Without a shader it is copied into the window
 *   with glBlitFramebuffer (sharp or smooth); with a shader, librashader renders the preset into a texture of the
 *   target rectangle's size, which is then copied into the window.
 * - librashader (MPL-2.0) is a separate shared library, opened at run time (tools/build_librashader.sh builds it
 *   into build/deps/librashader/). Without it, or with a preset it cannot load, the picture is shown unshaded.
 * - The menu (Select+Start on a gamepad, Esc or F1 on the keyboard) pauses the game and offers shader, video,
 *   audio and game settings; settings are shared with the library frontend (settings.h). */
#define GL_GLEXT_PROTOTYPES 1
#ifdef __APPLE__
/* NGL macOS: GL lives in the OpenGL framework; silencing the 10.14 deprecation notices keeps
 * the build output readable (OpenGL still works on every macOS that runs SDL2) */
#define GL_SILENCE_DEPRECATION 1
#include <OpenGL/gl3.h>
#else
#include <GL/gl.h>
#include <GL/glext.h>
#endif
#ifdef _WIN32
/* Windows' opengl32.dll exports only OpenGL 1.1; the framebuffer functions come from the driver */
static PFNGLGENFRAMEBUFFERSPROC p_glGenFramebuffers;
static PFNGLDELETEFRAMEBUFFERSPROC p_glDeleteFramebuffers;
static PFNGLBINDFRAMEBUFFERPROC p_glBindFramebuffer;
static PFNGLFRAMEBUFFERTEXTURE2DPROC p_glFramebufferTexture2D;
static PFNGLBLITFRAMEBUFFERPROC p_glBlitFramebuffer;
#define glGenFramebuffers p_glGenFramebuffers
#define glDeleteFramebuffers p_glDeleteFramebuffers
#define glBindFramebuffer p_glBindFramebuffer
#define glFramebufferTexture2D p_glFramebufferTexture2D
#define glBlitFramebuffer p_glBlitFramebuffer
#endif
#include <SDL.h>

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"
#include "settings.h"
#include "ag_lines_draw.h"
#include "fullscreen.h"
#include "ngcd.h"
#include "neoui.h"
#include "arcade_look.h"
#include "lobby_ui.h"
#include "controls_ui.h"

#define LIBRA_RUNTIME_OPENGL
#include "librashader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <functional>
#include <memory>
#include "platform.h"
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "savestate.h"

extern "C" {
int present_state_slot(void);
void present_state_slot_step(int d);
void present_state_done(int action, bool ok, const char *msg);
void present_auto_load_state(void);
void present_continue(void);
void present_notify(const char *msg);
void present_wait(const char *line);
bool present_wait_event(const SDL_Event *e);
bool present_wait_left(void);
bool ngl_net_hosting(void);      /* ngl_net.h */
bool ngl_net_active(void);
void ngl_net_kick(void);
size_t hle_dips_text(char *buf, size_t n);
const char *cart_title(const char *set, const char **year, const char **maker);
bool cart_borrowed_name(const char *zip_path, const char *set);
int present_open(const char *game_path, int scale, bool fullscreen);
void present_event(const SDL_Event *e);
bool present_menu_active(void);
void present_cursor_sync(void);
void present_toggle_menu(void);
void present_toggle_fullscreen(void);
int present_frame(const uint32_t *fb, int w, int h);
int present_volume(void);
void present_close(void);
void present_game_settings(const char *game_path, int *region, int dip[10], int count[2], int *mvs, int *free_play,
                           int *cpu_speed);
const NglInputMap *present_input_map(void);
int present_frame_rate_mode(void);
int present_wide_margin(void);
int present_wide_hud(void);
int present_wide_limits(void);
bool ngl_limits_there(void);
double present_refresh_hz(void);
bool present_set_vsync(bool on);
}

namespace {

/* ---------- librashader (opened at run time) ------------------------------------ */
struct Libra {
    bool tried = false, ok = false;
    std::string error;
    PFN_libra_instance_abi_version abi_version = nullptr;
    PFN_libra_preset_create preset_create = nullptr;
    PFN_libra_preset_free preset_free = nullptr;
    PFN_libra_preset_get_runtime_params get_params = nullptr;
    PFN_libra_preset_free_runtime_params free_params = nullptr;
    PFN_libra_gl_filter_chain_create chain_create = nullptr;
    PFN_libra_gl_filter_chain_frame chain_frame = nullptr;
    PFN_libra_gl_filter_chain_set_param chain_set_param = nullptr;
    PFN_libra_gl_filter_chain_free chain_free = nullptr;
    PFN_libra_error_write error_write = nullptr;
    PFN_libra_error_free_string error_free_string = nullptr;
    PFN_libra_error_free error_free = nullptr;
} libra;

std::string exe_dir() { return plat_exe_dir(); }

bool libra_open()
{
    if (libra.tried) return libra.ok;
    libra.tried = true;
    std::vector<std::string> cands;
    if (const char *e = getenv("NGL_LIBRASHADER")) cands.push_back(e);
#ifdef _WIN32
    cands.push_back(exe_dir() + "/librashader.dll");                         /* Windows package */
#endif
    cands.push_back(exe_dir() + "/librashader.so");
    cands.push_back(exe_dir() + "/../deps/librashader/librashader.so");
    cands.push_back(exe_dir() + "/../lib/neogeo-launcher/librashader.so");   /* installed / AppImage */
    cands.push_back("librashader.so");
    void *h = nullptr;
    for (auto &c : cands) if ((h = plat_dlopen(c.c_str()))) break;
    if (!h) { libra.error = "librashader.dll, which draws them, is not in this package"; return false; }
#define SYM(field, name) libra.field = reinterpret_cast<decltype(libra.field)>(plat_dlsym(h, name))
    SYM(abi_version, "libra_instance_abi_version");
    SYM(preset_create, "libra_preset_create");
    SYM(preset_free, "libra_preset_free");
    SYM(get_params, "libra_preset_get_runtime_params");
    SYM(free_params, "libra_preset_free_runtime_params");
    SYM(chain_create, "libra_gl_filter_chain_create");
    SYM(chain_frame, "libra_gl_filter_chain_frame");
    SYM(chain_set_param, "libra_gl_filter_chain_set_param");
    SYM(chain_free, "libra_gl_filter_chain_free");
    SYM(error_write, "libra_error_write");
    SYM(error_free_string, "libra_error_free_string");
    SYM(error_free, "libra_error_free");
#undef SYM
    if (!libra.preset_create || !libra.chain_create || !libra.chain_frame || !libra.chain_free || !libra.abi_version) {
        libra.error = "librashader.so lacks the OpenGL runtime";
        return false;
    }
    if (libra.abi_version() != LIBRASHADER_CURRENT_ABI) {
        libra.error = "librashader.so has an incompatible ABI version";
        return false;
    }
    libra.ok = true;
    return true;
}

std::string libra_message(libra_error_t err)
{
    if (!err) return "";
    std::string msg = "unknown error";
    char *s = nullptr;
    if (libra.error_write && libra.error_write(err, &s) == 0 && s) { msg = s; libra.error_free_string(&s); }
    if (libra.error_free) libra.error_free(&err);
    return msg;
}

const void *gl_loader(const char *name) { return SDL_GL_GetProcAddress(name); }

struct Param { std::string name, desc; float value, initial, minimum, maximum, step; };

/* ---------- state ----------------------------------------------------------------- */
SDL_Window *win = nullptr;
SDL_GLContext glctx = nullptr;
GLuint tex_src = 0, fbo_src = 0, tex_out = 0, fbo_out = 0;
/* ArcadeRecomp, SIDES: GLOW. The empty sides beside a 4:3 picture on a wide screen are filled with the game's own
   picture, very blurred and dimmed (never the picture itself stretched) */
GLuint tex_glow1 = 0, fbo_glow1 = 0, tex_glow2 = 0, fbo_glow2 = 0;
int glow1_w = 0, glow1_h = 0, glow2_w = 0, glow2_h = 0;
float side_left = 0, side_right = 1, side_top = 0, side_bottom = 1;   /* the picture's edges, as parts of the window */
bool side_glow = false;
int src_w = 0, src_h = 0, out_w = 0, out_h = 0;
bool window_multisampled = false;
size_t frame_count = 0;

ngl::Settings cfg;
ngl::GameSettings gcfg;
bool auto_crop = false;
std::string game_name, game_title, game_path_s;

libra_gl_filter_chain_t chain = nullptr;
std::string chain_preset, shader_error;
std::vector<Param> params;
int shader_scope = 0;             /* 0 = all games, 1 = this game */

bool menu_open = false;
/* play time: real time while the game runs (menu closed), saved every minute and when the game ends */
ngl::PlayStats play_stats;
Uint32 play_tick = 0, play_ms = 0, play_saved_ms = 0;

void play_time_save()
{
    ngl::PlayStats ps = ngl::load_play_stats(game_name);   /* keep the start time written at the beginning */
    ps.seconds = play_stats.seconds + play_ms / 1000;
    if (!ps.last_played) ps.last_played = play_stats.last_played;
    ngl::save_play_stats(game_name, ps);
    play_saved_ms = play_ms;
}

void play_time_tick()
{
    Uint32 now = SDL_GetTicks();
    if (play_tick && !menu_open) play_ms += std::min<Uint32>(now - play_tick, 250);   /* gaps (hangs, sleep) count at most 1/4 s */
    play_tick = now;
    if (play_ms - play_saved_ms >= 60000) play_time_save();
}

int menu_action = 0;              /* 1 quit, 2 restart, 3 save state, 4 load state (slot: state_slot), 5 quit all */
int state_slot = 1;               /* 1..STATE_SLOTS; also used by F5/F9 */
std::vector<std::string> slot_desc;   /* "2026-11-30 11:42" or "EMPTY", refreshed when the pages open */
bool menu_dirty = false;          /* settings changed while the menu was open */
std::string toast;
Uint32 toast_since = 0, toast_until = 0;

/* soft DIPs of the running game (from the HLE, labels from the ROM) */
struct DipOpt { int index, def; std::string label; std::vector<std::string> choices; };
std::vector<DipOpt> dips;
bool dips_loaded = false;
bool game_dirty = false;          /* region/DIPs changed: needs a restart */

void say(const std::string &s) { toast = s; toast_since = SDL_GetTicks(); toast_until = toast_since + arcade::note_ms(s); }

bool game_is_fullscreen()
{
    return (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
}

void set_game_fullscreen(bool enabled)
{
    if (const char *message = set_window_fullscreen(win, enabled, cfg.exclusive_fullscreen)) say(message);
    arcade::title_bar(win);                       /* (no coloured edge around the whole screen) */
}

void free_chain()
{
    if (chain) libra.chain_free(&chain);
    chain = nullptr;
    chain_preset.clear();
    params.clear();
}

bool load_preset(const std::string &stored, const ngl::ShaderParams &overrides)
{
    free_chain();
    shader_error.clear();
    const std::string path = ngl::preset_from_setting(stored);
    if (path.empty()) { if (!stored.empty()) shader_error = "bundled shaders not found"; return false; }
    if (!libra_open()) { shader_error = libra.error; return false; }
    libra_shader_preset_t preset = nullptr;
    libra_error_t err = libra.preset_create(path.c_str(), &preset);
    if (err) { shader_error = libra_message(err); return false; }
    std::vector<Param> ps;
    if (libra.get_params) {
        libra_preset_param_list_t list{};
        if (!libra.get_params(&preset, &list)) {
            for (uint64_t i = 0; i < list.length; i++) {
                const libra_preset_param_t &p = list.parameters[i];
                ps.push_back({ p.name ? p.name : "", p.description ? p.description : "", p.initial, p.initial,
                               p.minimum, p.maximum, p.step });
            }
            libra.free_params(list);
        }
    }
    filter_chain_gl_opt_t opt{};
    opt.version = LIBRASHADER_CURRENT_VERSION;
    opt.glsl_version = 330;
    opt.use_dsa = false;
    opt.disable_cache = true;                     /* the shader cache needs OpenGL 4.5 DSA */
    err = libra.chain_create(&preset, gl_loader, &opt, &chain);
    if (preset && libra.preset_free) libra.preset_free(&preset);
    if (err) { chain = nullptr; shader_error = libra_message(err); return false; }
    chain_preset = path;
    params = ps;
    for (auto &p : params) {
        auto it = overrides.find(p.name);
        if (it != overrides.end()) {
            p.value = it->second;
            if (libra.chain_set_param) libra.chain_set_param(&chain, p.name.c_str(), p.value);
        }
    }
    return true;
}

/* the preset that applies to this game: own setting, else the global one */
void apply_shader_settings()
{
    if (gcfg.shader_mode == 1) { free_chain(); shader_scope = 1; return; }
    if (gcfg.shader_mode == 2) { shader_scope = 1; load_preset(gcfg.shader, gcfg.shader_params); return; }
    shader_scope = 0;
    if (cfg.shader_on && !cfg.shader.empty()) load_preset(cfg.shader, cfg.shader_params);
    else free_chain();
    if (!shader_error.empty()) say("Shader: " + shader_error);
}

ngl::ShaderParams current_params()
{
    ngl::ShaderParams m;
    for (auto &p : params) if (std::fabs(p.value - p.initial) > 1e-6f) m[p.name] = p.value;
    return m;
}

void save_all()
{
    if (shader_scope == 0) {
        cfg.shader_on = chain != nullptr;
        if (chain) { cfg.shader = ngl::preset_to_setting(chain_preset); cfg.shader_params = current_params(); }
        if (gcfg.shader_mode != 0) { gcfg.shader_mode = 0; gcfg.shader.clear(); gcfg.shader_params.clear(); }
    } else {
        gcfg.shader_mode = chain ? 2 : 1;
        gcfg.shader = chain ? ngl::preset_to_setting(chain_preset) : "";
        gcfg.shader_params = chain ? current_params() : ngl::ShaderParams();
    }
    /* re-read the global file first: the library frontend may have changed other entries meanwhile */
    ngl::Settings disk = ngl::load_settings();
    disk.game_fullscreen = cfg.game_fullscreen;
    disk.exclusive_fullscreen = cfg.exclusive_fullscreen;
    disk.scale_mode = cfg.scale_mode; disk.aspect = cfg.aspect; disk.smooth = cfg.smooth; disk.volume = cfg.volume;
    disk.sides = cfg.sides; disk.wide_hud = cfg.wide_hud; disk.wide_limits = cfg.wide_limits;
    disk.fullscreen_integer_scale = cfg.fullscreen_integer_scale;
    disk.picture_width = cfg.picture_width;
    disk.shader_on = cfg.shader_on; disk.shader = cfg.shader; disk.shader_params = cfg.shader_params;
    disk.shader_dir = cfg.shader_dir;
    disk.input = cfg.input;
    disk.devices = cfg.devices;
    disk.text_size = cfg.text_size;
    disk.frame_rate = cfg.frame_rate;
    ngl::save_settings(disk);
    ngl::save_game_settings(game_name, game_title, gcfg);
}

void load_dips()
{
    dips.clear();
    dips_loaded = true;
    static char buf[8192];
    hle_dips_text(buf, sizeof buf);
    char *save = nullptr;
    for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(nullptr, "\n", &save)) {
        if (strncmp(line, "OPT ", 4)) continue;
        DipOpt o; int nch, n = 0;
        if (sscanf(line + 4, "%d %d %d %n", &o.index, &o.def, &nch, &n) < 3) continue;
        std::string rest = line + 4 + n;
        std::vector<std::string> parts;
        size_t a = 0, b;
        while ((b = rest.find('|', a)) != std::string::npos) { parts.push_back(rest.substr(a, b - a)); a = b + 1; }
        parts.push_back(rest.substr(a));
        o.label = parts[0];
        o.choices.assign(parts.begin() + 1, parts.end());
        if (o.label.find("NEXT PAGE") != std::string::npos || o.choices.size() < 2) continue;
        dips.push_back(o);
    }
}

/* ---------- picture ------------------------------------------------------------------ */
/* Neo Geo CD, Auto width (issue #45): taken from the game's own picture. Games made for 304 pixels keep the
   outer 8 pixels left and right black (masked) apart from the first and last tile row; Auto shows 304
   pixels until the game draws anything there, then 320 pixels, and remembers that for the game. */
static int cd_uses_edges = -1;   /* -1 not loaded yet */
static void cd_auto_crop(const uint32_t *fb, int w, int h)
{
    if (cd_uses_edges < 0) {
        cd_uses_edges = ngl::load_picture_uses_edges(game_name);
        port_log("picture: CD game %s, auto width %d\n", game_name.c_str(), cd_uses_edges ? 320 : 304);
    }
    auto_crop = !cd_uses_edges;
    if (cd_uses_edges || w != 320 || h < 32) return;
    for (int y = 8; y < h - 8; y++)
        for (int x : { 0, 1, 2, 3, 4, 5, 6, 7, 312, 313, 314, 315, 316, 317, 318, 319 }) {
            uint32_t p = fb[y * w + x];
            if ((p >> 16 & 0xFF) + (p >> 8 & 0xFF) + (p & 0xFF) < 30) continue;   /* black */
            cd_uses_edges = 1;
            auto_crop = false;
            ngl::save_picture_uses_edges(game_name);
            port_log("picture: CD game draws at x=%d y=%d (frame %llu), auto width 320\n", x, y,
                     (unsigned long long)ng->frame);
            return;
        }
}

void ensure_tex(GLuint &tex, GLuint &fbo, int &cw, int &ch, int w, int h, bool linear)
{
    if (!tex) { glGenTextures(1, &tex); glGenFramebuffers(1, &fbo); cw = ch = 0; }
    glBindTexture(GL_TEXTURE_2D, tex);
    if (cw != w || ch != h) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        /* one level only: librashader's samplers use mipmap filters, which see an incomplete texture
           (black) unless the texture says it has no further levels */
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_ONE);   /* the 4th byte is not opacity */
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        cw = w; ch = h;
    }
    GLint f = linear ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, f);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f);
}

/* ArcadeRecomp, 16:9 MORE OF THE STAGE: this frame is shown wider (the game's video made it so: video_wide_fb);
   a frame without a stage for it is shown as with 16:9 STRETCHED EDGES */
static bool true_wide_now = false;
static int shape() { return cfg.aspect == ngl::ASPECT_MORE ? (true_wide_now ? ngl::ASPECT_MORE : ngl::ASPECT_WIDE) : cfg.aspect; }

int wide_margin_for_window()
{
    if (cfg.aspect != ngl::ASPECT_MORE || !win) return 0;
    int dw = 0, dh = 0;
    SDL_GL_GetDrawableSize(win, &dw, &dh);
    if (dw <= 0 || dh <= 0) return 0;
    double ar = std::min((double)dw / dh, 16.0 / 9.0);
    return std::clamp((int)std::lround((SCREEN_W * ar / (4.0 / 3.0) - SCREEN_W) / 2.0), 0, 53);
}

/* target rectangle in the window (pixels, origin top left) */
void target_rect(int dw, int dh, int w, int h, int &x, int &y, int &rw, int &rh)
{
    const int aspect = shape();
    double ar = aspect == ngl::ASPECT_4_3 ? 4.0 / 3.0 : (double)w / h;
    if (aspect == ngl::ASPECT_STRETCH) { x = 0; y = 0; rw = dw; rh = dh; return; }
    if (aspect == ngl::ASPECT_MORE) {
        /* the game's pixels keep their shape (320 across is 4:3): w across is that much wider. A window of nearly the
           same shape is filled whole, without thin black edges: one as large as the screen with its title bar too. */
        ar = w / (double)SCREEN_W * 4.0 / 3.0;
        rh = dh; rw = (int)std::lround(dh * ar);
        if (rw > dw) { rw = dw; rh = (int)std::lround(dw / ar); }
        if (rw * 100 >= dw * 91 && rh * 100 >= dh * 91) { rw = dw; rh = dh; }
        x = (dw - rw) / 2; y = (dh - rh) / 2;
        return;
    }
    if (aspect == ngl::ASPECT_WIDE || aspect == ngl::ASPECT_ZOOM) {
        /* fills a wide window whole (as far as 21:9); a window that is not wider than 4:3 shows the plain 4:3 picture */
        ar = 4.0 / 3.0;
        if ((double)dw / dh > ar) {
            rh = dh; rw = std::min(dw, (int)std::lround(dh * 21.0 / 9.0));
            x = (dw - rw) / 2; y = 0;
            return;
        }
    }
    if (cfg.scale_mode == ngl::SCALE_INTEGER && dh >= h && dw >= std::lround(h * ar)) {
        int k = dh / h;
        if (cfg.fullscreen_integer_scale && (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN))
            k = std::min(k, cfg.fullscreen_integer_scale);
        while (k > 1 && (int)std::lround(k * h * ar) > dw) k--;
        rh = k * h;
        rw = (int)std::lround(rh * ar);
    } else {
        rh = dh; rw = (int)std::lround(dh * ar);
        if (rw > dw) { rw = dw; rh = (int)std::lround(dw / ar); }
    }
    x = (dw - rw) / 2; y = (dh - rh) / 2;
}

/* the last step of a wide picture: `fbo` holds the whole 4:3 picture, pw x ph, row 0 the top line.
   ZOOM (ph > rh): the middle rows, 1:1. WIDE (pw < rw): the middle keeps nearly its shape and the edges are
   stretched more, in strips of 16 window pixels (source x = a*u + (1-a)*u^3 for u from -1 to 1) */
void blit_wide(GLuint fbo, int pw, int ph, int x, int gy, int rw, int rh)
{
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    int cy = ph > rh ? (ph - rh) / 2 : 0, sh = std::min(ph, rh);
    if (pw >= rw) {
        glBlitFramebuffer(0, cy, pw, cy + sh, x, gy + rh, x + rw, gy, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    } else {
        /* (wider than 16:9: a little more of the stretch goes to the middle, so the edges stay readable) */
        const double a = std::clamp(1.15 + ((double)rw / pw - 4.0 / 3.0) * 0.5, 1.15, 1.32);
        auto src = [&](int dx) {
            double u = 2.0 * dx / rw - 1.0, s = a * u + (1.0 - a) * u * u * u;
            return (int)std::lround((s + 1.0) / 2.0 * pw);
        };
        for (int dx = 0; dx < rw; dx += 16) {
            int dx1 = std::min(rw, dx + 16), sx0 = src(dx), sx1 = src(dx1);
            if (sx1 <= sx0) sx1 = sx0 + 1;
            glBlitFramebuffer(sx0, cy, sx1, cy + sh, x + dx, gy + rh, x + dx1, gy, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

/* ArcadeRecomp: the last screen of the game, written when the game ends to the file the launcher named
   (ARCADE_LAST_PICTURE): the game's picture on the launcher's home screen. A copy is taken every half second. */
std::vector<uint32_t> last_screen;
int last_screen_w = 0, last_screen_h = 0;
void save_last_screen()
{
    const char *path = getenv("ARCADE_LAST_PICTURE");
    if (!path || !*path || last_screen.empty() || frame_count < 600) return;   /* not the start-up screens */
    SDL_Surface *sf = SDL_CreateRGBSurfaceWithFormatFrom(last_screen.data(), last_screen_w, last_screen_h, 32, last_screen_w * 4, SDL_PIXELFORMAT_XRGB8888);
    if (!sf) return;
    const std::string tmp = std::string(path) + ".tmp";
    if (SDL_SaveBMP(sf, tmp.c_str()) == 0) { remove(path); rename(tmp.c_str(), path); }
    SDL_FreeSurface(sf);
}

/* ArcadeRecomp: many games cover the first and last 8 columns with black (they were made for 304). On a wide screen that is
   filled whole they would be two thin bars, so such a screen is shown without them. Said by the picture itself: covered means
   both are of one colour from top to bottom (without the lines at the very top and bottom, where some write) and the column
   beside them is not; a screen that says nothing (all black) stays as the one before. */
int edges_say(const uint32_t *fb, int w, int h)   /* 1 covered, -1 drawn on, 0 nothing */
{
    const uint32_t c = fb[(size_t)16 * w] & 0xffffff;
    bool beside = false;
    for (int y = 16; y < h - 16; y++) {
        const uint32_t *r = fb + (size_t)y * w;
        for (int x = 0; x < 8; x++)
            if ((r[x] & 0xffffff) != c || (r[w - 1 - x] & 0xffffff) != c) return -1;
        beside |= (r[8] & 0xffffff) != c || (r[w - 9] & 0xffffff) != c;
    }
    return beside && (c & 0xf0f0f0) == 0;
}

bool covered_edges(const uint32_t *fb, int w, int h)
{
    static bool covered = false;
    if (const int say = edges_say(fb, w, h)) covered = say > 0;
    return covered;
}

/* ArcadeRecomp: cartridges, Auto width: also taken from the game's own picture, but what most of it says counts. Some games
   cover the edges in a stage and draw on them in a title. It is found after some seconds, and kept for the game. */
void cart_auto_crop(const uint32_t *fb, int w, int h)
{
    constexpr int full = 600, turn = 300;   /* pictures: ten seconds and five */
    static int score = full + 1;            /* not begun */
    if (score > full) {
        const int kept = ngl::load_picture_covered(game_name);
        score = kept * full;
        auto_crop = kept > 0;
    }
    if (w != 320 || h < 40) return;
    score = std::clamp(score + edges_say(fb, w, h), -full, full);
    const bool crop = auto_crop ? score > -turn : score >= turn;
    if (crop == auto_crop) return;
    auto_crop = crop;
    ngl::save_picture_covered(game_name, crop);
    port_log("picture: cartridge %s, auto width %d (frame %llu)\n", game_name.c_str(), crop ? 304 : 320, (unsigned long long)ng->frame);
}

void draw_picture(const uint32_t *fb, int w, int h)
{
    int dw, dh;
    if (frame_count % 30 == 0 && !menu_open && w > 0 && h > 0) {
        last_screen.assign(fb, fb + (size_t)w * h);
        last_screen_w = w; last_screen_h = h;
    }
    if (frame_count % 1800 == 900) save_last_screen();   /* and every half minute, should the game be closed hard */
    SDL_GL_GetDrawableSize(win, &dw, &dh);
    true_wide_now = cfg.aspect == ngl::ASPECT_MORE && w == SCREEN_W && h == SCREEN_H && video_wide_live && video_wide_w > SCREEN_W;
    if (true_wide_now) { fb = video_wide_fb; w = video_wide_w; }
    int source_width = w;
    int width_mode = gcfg.picture_width == ngl::WIDTH_GLOBAL ? cfg.picture_width : gcfg.picture_width;
    if (ng->sys == SYS_CD) cd_auto_crop(fb, w, h);
    else cart_auto_crop(fb, w, h);
    const bool bars = w == 320 && shape() == ngl::ASPECT_WIDE && gcfg.picture_width != ngl::WIDTH_320 && covered_edges(fb, w, h);
    if (w == 320 && (bars || width_mode == ngl::WIDTH_304 || (width_mode == ngl::WIDTH_AUTO && auto_crop))) {
        fb += 8;
        w = 304;
    }
    const int points_w = w, points_h = h;         /* the game's own points: the picture's shape comes from them */
    static ag::lines::Picture lines;
    if (const uint32_t *fine = cfg.smooth == 2 && !chain ? lines.draw(fb, w, h, source_width) : nullptr) {
        fb = fine; w *= ag::lines::kBy; h *= ag::lines::kBy; source_width = w;
    }
    ensure_tex(tex_src, fbo_src, src_w, src_h, w, h, cfg.smooth && !chain);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, source_width == w ? 0 : source_width);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, fb);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    int x, y, rw, rh;
    target_rect(dw, dh, points_w, points_h, x, y, rw, rh);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, dw, dh);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (rw <= 0 || rh <= 0) return;
    side_glow = false;
    if (cfg.sides == 1 && (rw < dw || rh < dh) && !window_multisampled) {
        ensure_tex(tex_glow1, fbo_glow1, glow1_w, glow1_h, 64, 48, true);
        ensure_tex(tex_glow2, fbo_glow2, glow2_w, glow2_h, 12, 9, true);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo_src);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_glow1);
        glBlitFramebuffer(0, 0, w, h, 0, 0, 64, 48, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo_glow1);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_glow2);
        glBlitFramebuffer(0, 0, 64, 48, 0, 0, 12, 9, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo_glow2);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glBlitFramebuffer(0, 0, 12, 9, 0, dh, dw, 0, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        side_glow = true;
        side_left = (float)x / dw; side_right = (float)(x + rw) / dw;
        side_top = (float)y / dh; side_bottom = (float)(y + rh) / dh;
    }
    int gy = dh - y - rh;                         /* GL window coordinates: origin bottom left */
    /* wide pictures: the whole 4:3 picture is made at pw x ph first, then blit_wide puts it into the window */
    int pw = rw, ph = rh;
    if (shape() == ngl::ASPECT_ZOOM) ph = std::max(rh, (int)std::lround(rw * 3.0 / 4.0));
    if (shape() == ngl::ASPECT_WIDE && !window_multisampled) pw = std::min(rw, (int)std::lround(rh * 4.0 / 3.0));
    bool wide = pw != rw || ph != rh;
    if (wide && !chain) {
        ensure_tex(tex_out, fbo_out, out_w, out_h, pw, ph, false);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo_src);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_out);
        glBlitFramebuffer(0, 0, w, h, 0, 0, pw, ph, GL_COLOR_BUFFER_BIT, cfg.smooth ? GL_LINEAR : GL_NEAREST);
        blit_wide(fbo_out, pw, ph, x, gy, rw, rh);
        return;
    }
    if (chain) {
        ensure_tex(tex_out, fbo_out, out_w, out_h, pw, ph, false);
        libra_image_gl_t in{ tex_src, GL_RGBA8, (uint32_t)w, (uint32_t)h };
        libra_image_gl_t out{ tex_out, GL_RGBA8, (uint32_t)pw, (uint32_t)ph };
        libra_viewport_t vp{ 0, 0, (uint32_t)pw, (uint32_t)ph };
        frame_gl_opt_t opt{};
        opt.version = LIBRASHADER_CURRENT_VERSION;
        opt.frame_direction = 1;
        opt.total_subframes = 1;
        opt.current_subframe = 1;
        opt.frames_per_second = 59.6f;
        opt.frametime_delta = 17;
        opt.brightness_nits = 200;               /* SDR reference white; 0 would render black */
        libra_error_t err = libra.chain_frame(&chain, frame_count, in, out, &vp, nullptr, &opt);
        if (err) {
            shader_error = libra_message(err);
            say("Shader: " + shader_error);
            free_chain();
        } else {
            /* librashader keeps the input's row order (row 0 = top line): flip like the unshaded path */
            glDisable(GL_SCISSOR_TEST);
            if (wide) { blit_wide(fbo_out, pw, ph, x, gy, rw, rh); return; }
            glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo_out);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            glBlitFramebuffer(0, 0, rw, rh, x, gy + rh, x + rw, gy, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            return;
        }
    }
    /* unshaded: texture row 0 is the top line, so flip vertically while copying */
    GLenum filter = cfg.smooth ? GL_LINEAR : GL_NEAREST;
    GLuint read_fbo = fbo_src;
    if (window_multisampled && (w != rw || h != rh)) {
        /* A blit involving the multisampled window framebuffer cannot scale.
         * Scale in a single-sample framebuffer first, then use a same-size blit
         * into the window, as for the output of a shader preset. */
        ensure_tex(tex_out, fbo_out, out_w, out_h, rw, rh, false);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo_src);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_out);
        glBlitFramebuffer(0, 0, w, h, 0, 0, rw, rh, GL_COLOR_BUFFER_BIT, filter);
        read_fbo = fbo_out;
        w = rw;
        h = rh;
        filter = GL_NEAREST;
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, read_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, w, h, x, gy + rh, x + rw, gy, GL_COLOR_BUFFER_BIT, filter);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

/* ---------- in-game menu (neoui.h) -------------------------------------------------------
 * Drawn over the paused game: black at 75 % opacity, so the game stays visible under the white text. */
using neoui::Row;
using neoui::upper;
using neoui::trim;
neoui::Menu menu;
/* a controller is used, and not the keyboard or the mouse: its buttons are named, as they are called on it */
bool pad_shown() { return menu.pad_used && !ngl::open_pads().empty(); }
std::string pad_key(int button) { return controls::pad_key(ngl::open_pads(), menu.used_pad, button); }

void close_menu();

std::string short_name(const std::string &p)
{
    size_t s = p.rfind('/');
    std::string n = s == std::string::npos ? p : p.substr(s + 1);
    if (n.size() > 7 && n.compare(n.size() - 7, 7, ".slangp") == 0) n.resize(n.size() - 7);
    return n;
}
std::string fmt_num(float v, float step)
{
    char b[32];
    if (step >= 1.0f && std::fabs(v - std::round(v)) < 1e-4f) snprintf(b, sizeof b, "%d", (int)std::lround(v));
    else if (step >= 0.1f) snprintf(b, sizeof b, "%.1f", v);
    else if (step >= 0.01f) snprintf(b, sizeof b, "%.2f", v);
    else snprintf(b, sizeof b, "%.3f", v);
    return b;
}

/* parameters of the loaded preset */
Param *find_param(const std::string &name)
{
    for (auto &p : params) if (p.name == name) return &p;
    return nullptr;
}
void set_param(Param &p, float v)
{
    if (p.step > 0) v = p.minimum + std::round((v - p.minimum) / p.step) * p.step;
    p.value = std::clamp(v, std::min(p.minimum, p.maximum), std::max(p.minimum, p.maximum));
    if (libra.chain_set_param) libra.chain_set_param(&chain, p.name.c_str(), p.value);
    menu_dirty = true;
}
Row param_row(Param &p, const std::string &label)
{
    Param *pp = &p;
    return neoui::number(label, [pp]() { return fmt_num(pp->value, pp->step); },
                         [pp](int d) { set_param(*pp, pp->value + d * (pp->step > 0 ? pp->step : 0.01f)); }, p.name);
}
std::string param_label(const Param &p) { return upper(trim(p.desc.empty() ? p.name : p.desc)); }

/* "Subpixel layout" of the display panel: the shaders name it differently (all checked in RetroArch's
 * shaders_slang); values are the shader's own */
struct LayoutParam { const char *name; std::vector<std::string> values; };
const LayoutParam layout_params[] = {
    { "mask_layout", { "RGB", "BGR" } },                     /* crt-guest-advanced (Sonkun presets) */
    { "MONITOR_SUBPIXELS", { "RGB", "BGR" } },               /* koko-aio and others */
    { "CN_MONITOR_SUBPIXELS", { "RGB", "BGR" } },
    { "SubpixelPattern", { "RGB", "BGR" } },
    { "BGR", { "BGR", "RGB" } },
    { "PIX_AA_SUBPX_ORIENTATION", { "RGB", "RGB VERTICAL", "BGR", "BGR VERTICAL" } },
    { "AUTH_GBC_SUBPX_ORIENTATION", { "RGB", "RGB VERTICAL", "BGR", "BGR VERTICAL" } },
};

/* Preset browser. The first page lists the collections (the bundled Sonkun, guest and crt-royale presets, plus an own folder
   if one is set); below them the folders are walked like a file browser, so Sonkun's
   mask / flat or curved screen / 1080p, 1440p, 4k layout becomes nested pages. */
struct Collection { std::string name, dir, desc; bool files_only; std::string only; };   /* only: file-name prefix the
    presets must have, "-prefix" = must not have (two collections share crt/) */
static bool name_in(const std::string &only, const std::string &file)
{
    if (only.empty()) return true;
    bool neg = only[0] == '-';
    std::string pre = neg ? only.substr(1) : only;
    bool has = strncasecmp(file.c_str(), pre.c_str(), pre.size()) == 0;
    return neg ? !has : has;
}
/* the preset at path belongs to collection c */
static bool in_collection(const Collection &c, const std::string &path)
{
    if (path.compare(0, c.dir.size() + 1, c.dir + "/") != 0) return false;
    std::string rel = path.substr(c.dir.size() + 1);
    if (c.files_only && rel.find('/') != std::string::npos) return false;
    return name_in(c.only, rel);
}

std::vector<Collection> collections()
{
    std::vector<Collection> v;
    const std::string b = ngl::bundled_shader_dir();
    if (!b.empty()) {
        v.push_back({ "SONKUN", b + "/sonkun", "Sonkun's crt-guest-advanced-hd presets: mask, screen, resolution", false });
        v.push_back({ "GUEST", b + "/crt", "guest(r)'s own crt-guest-advanced presets", true, "crt-guest" });
        v.push_back({ "CRT-ROYALE", b + "/presets", "TroggleMonkey's crt-royale: full presets, fake-bloom and crt-royale-fast (with 4k)", false });
        v.push_back({ "MORE CRT", b + "/crt", "EasyMode's crt-aperture", true, "-crt-guest" });
    }
    struct stat st;
    if (!cfg.shader_dir.empty() && stat(cfg.shader_dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
        v.push_back({ "MY PRESETS", cfg.shader_dir, cfg.shader_dir, false });
    return v;
}

/* true if dir or a folder below it holds a .slangp preset */
static bool has_presets(const std::string &dir, int depth = 0)
{
    DIR *d = opendir(dir.c_str());
    if (!d) return false;
    bool found = false;
    while (!found) {
        dirent *e = readdir(d);
        if (!e) break;
        if (e->d_name[0] == '.') continue;
        std::string n = e->d_name, p = dir + "/" + n;
        struct stat st;
        if (stat(p.c_str(), &st)) continue;
        if (S_ISDIR(st.st_mode)) found = depth < 4 && has_presets(p, depth + 1);
        else found = n.size() > 7 && strcasecmp(n.c_str() + n.size() - 7, ".slangp") == 0;
    }
    closedir(d);
    return found;
}

/* folders and .slangp files of a directory; flat-screen folders before curved ones. Folders without presets
   (shader passes, textures) and "refs" (fragments other presets include) are left out. */
void list_dir(const std::string &dir, bool files_only, std::vector<std::string> &dirs, std::vector<std::string> &files,
              const std::string &only = "")
{
    DIR *d = opendir(dir.c_str());
    if (!d) return;
    while (dirent *e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        std::string n = e->d_name, low = n;
        for (auto &c : low) c = (char)tolower((unsigned char)c);
        struct stat st;
        if (stat((dir + "/" + n).c_str(), &st)) continue;
        if (S_ISDIR(st.st_mode)) { if (!files_only && low != "refs" && has_presets(dir + "/" + n)) dirs.push_back(n); }
        else if (low.size() > 7 && low.compare(low.size() - 7, 7, ".slangp") == 0 && name_in(only, n)) files.push_back(n);
    }
    closedir(d);
    auto key = [](const std::string &a) { return plat_strcasestr(a.c_str(), "flat") ? "0" + a : "1" + a; };
    std::sort(dirs.begin(), dirs.end(), [&](const std::string &a, const std::string &b) {
        return strcasecmp(key(a).c_str(), key(b).c_str()) < 0; });
    std::sort(files.begin(), files.end(), [](const std::string &a, const std::string &b) {
        return strcasecmp(a.c_str(), b.c_str()) < 0; });
}

std::string pretty(std::string s)
{
    for (auto &c : s) if (c == '-' || c == '_') c = ' ';
    return upper(s);
}

/* menu labels for the presets of one folder: a leading number is kept, a long prefix that all names share
   (e.g. "1080p-crt-guest-advanced-hd-aperture-grille-") is dropped: "01 U NORMAL RF" */
std::vector<std::string> preset_labels(const std::vector<std::string> &files)
{
    std::vector<std::string> num, rest;
    for (auto &f : files) {
        std::string n = short_name(f);
        size_t i = 0;
        while (i < n.size() && isdigit((unsigned char)n[i])) i++;
        bool numbered = i > 0 && i < n.size() && (n[i] == '-' || n[i] == '_');
        num.push_back(numbered ? n.substr(0, i) : "");
        rest.push_back(numbered ? n.substr(i + 1) : n);
    }
    size_t common = 0;
    if (rest.size() > 1) {
        common = rest[0].size();
        for (auto &r : rest) {
            size_t j = 0;
            while (j < common && j < r.size() && tolower((unsigned char)r[j]) == tolower((unsigned char)rest[0][j])) j++;
            common = j;
        }
        size_t dash = rest[0].find_last_of("-_", common ? common - 1 : 0);
        common = dash == std::string::npos ? 0 : dash + 1;
        if (common < 12) common = 0;
        for (auto &r : rest) if (r.size() <= common) common = 0;
    }
    std::vector<std::string> out;
    for (size_t i = 0; i < files.size(); i++)
        out.push_back((num[i].empty() ? "" : num[i] + " ") + pretty(rest[i].substr(common)));
    return out;
}

/* readable name of a preset ("01 U NORMAL RF") and where it is ("SONKUN / SHADOW MASK / FLAT SCREEN / 4K") */
std::string preset_label(const std::string &path)
{
    static std::string last_path, last_label;   /* rows are rebuilt every frame: list the folder once */
    if (path == last_path) return last_label;
    last_path = path;
    last_label = upper(short_name(path));
    size_t s = path.rfind('/');
    if (s == std::string::npos) return last_label;
    std::vector<std::string> dirs, files;
    list_dir(path.substr(0, s), true, dirs, files);
    auto labels = preset_labels(files);
    for (size_t i = 0; i < files.size(); i++)
        if (files[i] == path.substr(s + 1)) last_label = labels[i];
    return last_label;
}
std::string preset_where(const std::string &path)
{
    for (auto &c : collections()) {
        if (!in_collection(c, path)) continue;
        std::string t = c.name, rel = path.substr(c.dir.size() + 1);
        for (size_t s; (s = rel.find('/')) != std::string::npos; rel = rel.substr(s + 1)) t += " / " + pretty(rel.substr(0, s));
        return t;
    }
    return path;
}

void open_browser(const std::string &dir, const std::string &title, bool files_only, const std::string &only = "")
{
    auto dirs = std::make_shared<std::vector<std::string>>(), files = std::make_shared<std::vector<std::string>>();
    list_dir(dir, files_only, *dirs, *files, only);
    auto labels = std::make_shared<std::vector<std::string>>(preset_labels(*files));
    menu.push(title, [dir, title, dirs, files, labels]() {
        std::vector<Row> rows;
        rows.push_back(neoui::action("..", []() { menu.pop(); }, "one level up"));
        if (dirs->empty() && files->empty()) rows.push_back(neoui::header("NO PRESETS HERE"));
        for (auto &d : *dirs) {
            std::string sub = dir + "/" + d, t = title + " / " + pretty(d);
            bool here = chain && chain_preset.compare(0, sub.size() + 1, sub + "/") == 0;
            rows.push_back(neoui::page_row(pretty(d), [sub, t]() { open_browser(sub, t, false); }, "", true,
                                           [here]() { return std::string(here ? "*" : ""); }));
        }
        for (size_t i = 0; i < files->size(); i++) {
            std::string full = dir + "/" + (*files)[i];
            Row r = neoui::action((*labels)[i], [full]() {
                if (load_preset(full, {})) {
                    menu.say("SHADER: " + upper(short_name(full)));
                    menu_dirty = true;
                    while (menu.pages.size() > 1) menu.pages.pop_back();   /* back to the display page */
                } else menu.say("SHADER ERROR: " + shader_error, 8000);
            }, short_name(full));
            if (full == chain_preset) r.label = "* " + r.label;
            rows.push_back(r);
        }
        return rows;
    });
    /* start on the folder or preset in use, else on the first entry below ".." */
    int sel = 1;
    for (size_t i = 0; i < dirs->size(); i++)
        if (chain && chain_preset.compare(0, dir.size() + (*dirs)[i].size() + 2, dir + "/" + (*dirs)[i] + "/") == 0) sel = 1 + (int)i;
    for (size_t i = 0; i < files->size(); i++)
        if (chain && chain_preset == dir + "/" + (*files)[i]) sel = 1 + (int)(dirs->size() + i);
    if (!dirs->empty() || !files->empty()) menu.pages.back().sel = sel;
}

/* the collection list; with walk_to_current the pages down to the loaded preset's folder are opened as well,
   so B walks back up through them */
void shader_check_dir(const std::string &dir, int every, int &ok, int &bad)
{
    std::vector<std::string> dirs, files;
    list_dir(dir, false, dirs, files);
    for (auto &d : dirs) shader_check_dir(dir + "/" + d, every, ok, bad);
    for (size_t i = 0; i < files.size(); i += (size_t)every) {
        std::string p = dir + "/" + files[i];
        if (load_preset(p, {}) && params.size() > 0) ok++;
        else { bad++; fprintf(stderr, "FAIL %s: %s\n", p.c_str(), shader_error.c_str()); }
    }
}
void shader_check(int every)
{
    int ok = 0, bad = 0;
    for (auto &c : collections()) {
        if (c.files_only) {
            std::vector<std::string> dirs, files;
            list_dir(c.dir, true, dirs, files, c.only);
            for (auto &f : files) { if (load_preset(c.dir + "/" + f, {})) ok++; else { bad++; fprintf(stderr, "FAIL %s: %s\n", f.c_str(), shader_error.c_str()); } }
        } else shader_check_dir(c.dir, every, ok, bad);
    }
    fprintf(stderr, "shader check: %d ok, %d failed\n", ok, bad);
    free_chain();
}

void open_presets(bool walk_to_current)
{
    auto cols = std::make_shared<std::vector<Collection>>(collections());
    menu.push("PRESETS", [cols]() {
        std::vector<Row> rows;
        if (cols->empty()) rows.push_back(neoui::header("BUNDLED SHADERS NOT FOUND"));
        for (auto &c : *cols) {
            bool here = chain && in_collection(c, chain_preset);
            Collection cc = c;
            rows.push_back(neoui::page_row(c.name, [cc]() { open_browser(cc.dir, cc.name, cc.files_only, cc.only); }, c.desc, true,
                                           [here]() { return std::string(here ? "*" : ""); }));
        }
        return rows;
    });
    if (!walk_to_current || !chain) return;
    for (auto &c : *cols) {
        if (!in_collection(c, chain_preset)) continue;
        std::string t = c.name;
        open_browser(c.dir, t, c.files_only, c.only);
        std::string rel = chain_preset.substr(c.dir.size() + 1), dir = c.dir;
        for (size_t s; !c.files_only && (s = rel.find('/')) != std::string::npos; rel = rel.substr(s + 1)) {
            dir += "/" + rel.substr(0, s);
            t += " / " + pretty(rel.substr(0, s));
            open_browser(dir, t, false);
        }
        break;
    }
}

void params_page()
{
    menu.push("SHADER PARAMETERS", []() {
        std::vector<Row> rows;
        if (params.empty()) rows.push_back(neoui::header("THIS PRESET HAS NO PARAMETERS"));
        for (auto &p : params) {
            std::string l = param_label(p);
            /* "[ SECTION ]" entries with a 0..1 range are the shaders' own section headings */
            if (!l.empty() && l[0] == '[' && p.minimum == 0.0f && p.maximum <= 1.0f && p.step >= 1.0f) {
                size_t e = l.find(']');
                rows.push_back(neoui::header(e != std::string::npos ? l.substr(0, e + 1) : l));
                continue;
            }
            rows.push_back(param_row(p, l));
        }
        rows.push_back(neoui::action("RESET ALL PARAMETERS", []() { for (auto &p : params) set_param(p, p.initial); },
                                     "back to the preset's own values"));
        return rows;
    });
}

/* the preset the PRESET row stands for: the loaded one, else the one stored for this game or all games */
std::string current_preset()
{
    if (chain) return chain_preset;
    return ngl::preset_from_setting(shader_scope == 1 && !gcfg.shader.empty() ? gcfg.shader : cfg.shader);
}

/* Left/Right on PRESET: previous/next preset in the same folder (wraps). The row shows the new name at once;
   the preset is loaded only when no further step came for 400 ms (compiling takes a moment, and loading on
   every step made held keys pile up and skip entries). */
std::string pending_preset;
Uint32 pending_at = 0;

void load_pending_preset()
{
    if (pending_preset.empty() || SDL_GetTicks() < pending_at) return;
    std::string p = pending_preset;
    pending_preset.clear();
    if (p == chain_preset && chain) return;
    if (load_preset(p, {})) { menu_dirty = true; menu.say("SHADER: " + preset_label(p)); }
    else menu.say("SHADER ERROR: " + shader_error, 8000);
}

void step_preset(int d)
{
    std::string cur = !pending_preset.empty() ? pending_preset : current_preset();
    size_t sl = cur.rfind('/');
    if (cur.empty() || sl == std::string::npos) { menu.say("CHOOSE A PRESET WITH A FIRST"); return; }
    std::string dir = cur.substr(0, sl);
    std::vector<std::string> dirs, files;
    list_dir(dir, true, dirs, files);
    if (files.empty()) return;
    int n = (int)files.size(), i = 0;
    for (int k = 0; k < n; k++) if (files[(size_t)k] == cur.substr(sl + 1)) i = k;
    pending_preset = dir + "/" + files[(size_t)((i + d + n) % n)];
    pending_at = SDL_GetTicks() + 400;
}

/* mask, subpixel layout and all parameters of the loaded preset */
void shader_settings_page()
{
    menu.push("SHADER SETTINGS", []() {
        std::vector<Row> rows;
        if (!chain) { rows.push_back(neoui::header("NO SHADER ACTIVE")); return rows; }
        rows.push_back(neoui::header("PANEL & MASK"));
        bool any = false;
        for (auto &lp : layout_params) {
            Param *p = find_param(lp.name);
            if (!p) continue;
            auto names = std::make_shared<std::vector<std::string>>(lp.values);
            Row r = neoui::number("SUBPIXEL LAYOUT", [p, names]() {
                int i = (int)std::lround(p->value - p->minimum);
                return i >= 0 && i < (int)names->size() ? (*names)[(size_t)i] : fmt_num(p->value, 1);
            }, [p](int d) {
                float v = p->value + d * (p->step > 0 ? p->step : 1.0f);
                if (v > p->maximum) v = p->minimum;
                if (v < p->minimum) v = p->maximum;
                set_param(*p, v);
            }, "match your LCD/OLED panel's subpixel order (" + p->name + ")");
            r.kind = neoui::ROW_CHOICE;
            rows.push_back(r);
            any = true;
            break;
        }
        const char *mask_params[][2] = { { "shadowMask", "MASK TYPE" }, { "maskstr", "MASK STRENGTH" },
                                         { "masksize", "MASK SIZE" }, { "mask_gamma", "MASK GAMMA" },
                                         { "slotmask", "SLOT MASK BRIGHT" }, { "slotmask1", "SLOT MASK DARK" } };
        for (auto &mp : mask_params)
            if (Param *p = find_param(mp[0])) { rows.push_back(param_row(*p, mp[1])); any = true; }
        if (!any) rows.push_back(neoui::header("NO PANEL OPTIONS IN THIS PRESET"));
        rows.push_back(neoui::page_row("ALL PARAMETERS", []() { params_page(); },
                                       std::to_string(params.size()) + " parameters of this preset", !params.empty()));
        rows.push_back(neoui::action("RESET PARAMETERS", []() { for (auto &p : params) set_param(p, p.initial); }));
        return rows;
    }, nullptr, "", []() { return chain ? preset_label(chain_preset) : std::string(); });
}

std::vector<Row> display_rows()
{
        std::vector<Row> rows;
        if (libra_open()) {   /* (a package without librashader draws no shader: no choices that do nothing) */
        rows.push_back(neoui::header("SHADER"));
        rows.push_back(neoui::choice("SHADER", { "OFF", "ON" }, []() { return chain ? 1 : 0; }, [](int v) {
            if (v) {
                std::string p = shader_scope == 1 && !gcfg.shader.empty() ? gcfg.shader : cfg.shader;
                if (p.empty() || !load_preset(p, shader_scope == 1 ? gcfg.shader_params : cfg.shader_params)) {
                    if (!shader_error.empty()) menu.say("SHADER ERROR: " + shader_error, 8000);
                    open_presets(false);
                }
            } else free_chain();
            menu_dirty = true;
        }, "RetroArch slang preset through librashader"));
        Row pr = neoui::page_row("PRESET", []() { open_presets(true); },
                                 chain ? "</>: next in " + preset_where(chain_preset) : "A: Sonkun, guest, crt-royale or your own",
                                 true, []() {
                                     std::string c = !pending_preset.empty() ? pending_preset : current_preset();
                                     return c.empty() ? std::string("NONE") : preset_label(c);
                                 });
        pr.change = [](int d) { step_preset(d); };
        if (!pending_preset.empty()) pr.value_col = neoui::COL_YELLOW;   /* shown, not loaded yet */
        rows.push_back(pr);
        rows.push_back(neoui::page_row("SHADER SETTINGS", []() { shader_settings_page(); },
                                       "mask, subpixel layout, all parameters", chain != nullptr));
        rows.push_back(neoui::choice("SAVE FOR", { "ALL GAMES", "THIS GAME" }, []() { return shader_scope; },
                                     [](int v) { shader_scope = v; menu_dirty = true; }, "where the shader choice is stored"));
        if (!shader_error.empty()) rows.push_back(neoui::header("ERROR: " + upper(shader_error)));
        }
        rows.push_back(neoui::header("PICTURE"));
        rows.push_back(neoui::choice("DEFAULT PICTURE WIDTH", { "AUTO", "304 PIXELS", "320 PIXELS" },
                                     []() { return cfg.picture_width; },
                                     [](int v) { cfg.picture_width = v; menu_dirty = true; },
                                     "auto: taken from the game's own picture"));
        rows.push_back(neoui::choice("THIS GAME WIDTH", { "GLOBAL", "AUTO", "304 PIXELS", "320 PIXELS" },
                                     []() { return gcfg.picture_width + 1; },
                                     [](int v) { gcfg.picture_width = v - 1; menu_dirty = true; },
                                     "304 pixels crops 8 pixels on each side before shaders"));
        rows.push_back(neoui::choice("SCALING", { "FIT", "INTEGER" }, []() { return cfg.scale_mode; },
                                     [](int v) { cfg.scale_mode = v; menu_dirty = true; }));
        rows.push_back(neoui::number("FULLSCREEN SCALE", []() {
            return cfg.fullscreen_integer_scale ? std::to_string(cfg.fullscreen_integer_scale) + "X" : "AUTO";
        }, [](int d) {
            cfg.fullscreen_integer_scale = std::clamp(cfg.fullscreen_integer_scale + d, 0, ngl::MAX_FULLSCREEN_INTEGER_SCALE);
            menu_dirty = true;
        }, "Integer scaling only. Auto uses the largest scale that fits"));
        rows.push_back(neoui::choice("ASPECT RATIO", { "4:3", "SQUARE PIXELS", "STRETCH", "16:9 STRETCHED EDGES", "16:9 ZOOM", "16:9 MORE OF THE STAGE" }, []() { return cfg.aspect; },
                                     [](int v) { cfg.aspect = v; menu_dirty = true; },
                                     "16:9 wide: fills a wide screen, the middle keeps its shape, the edges are stretched. 16:9 zoom: fills it and cuts the top and bottom"));
        rows.push_back(neoui::choice("SIDES OF THE SCREEN", { "BLACK", "GLOW" }, []() { return cfg.sides; },
                                     [](int v) { cfg.sides = v; menu_dirty = true; }, "beside a 4:3 picture on a wide screen: black bars, or a soft glow of the game's colours"));
        rows.push_back(neoui::choice("LIFE BARS ON A WIDE SCREEN", { "IN THE MIDDLE", "AT THE EDGES" }, []() { return cfg.wide_hud; },
                                     [](int v) { cfg.wide_hud = v; menu_dirty = true; },
                                     "16:9 more of the stage: life bars, portraits and power bars at the edges of the screen, whatever its shape, or in the middle as on a 4:3 screen"));
        if (ngl_limits_there())
            rows.push_back(neoui::choice("PLAY ON A WIDE SCREEN", { "AS FAR AS THE ARCADE'S", "TO THE NEW EDGES" }, []() { return cfg.wide_limits; },
                                         [](int v) { cfg.wide_limits = v; menu_dirty = true; },
                                         "16:9 more of the stage: shots, enemies and players go as far as the picture, or stop where the 4:3 screen of the arcade ended. In an online match both players need the new edges"));
        rows.push_back(neoui::choice("LOOK", { "SHARP PIXELS", "SMOOTH" }, []() { return cfg.smooth == 1 ? 1 : 0; },
                                     [](int v) { cfg.smooth = v; menu_dirty = true; }, "sharp pixels: the original picture. used when no shader is active"));
        rows.push_back(neoui::choice("FULLSCREEN", { "OFF", "ON" },
                                     []() { return game_is_fullscreen() ? 1 : 0; },
                                     [](int v) {
                                         set_game_fullscreen(v != 0);
                                         cfg.game_fullscreen = game_is_fullscreen();
                                         menu_dirty = true;
                                     }, "kept for all games. F11 and Alt+Enter do the same"));
        rows.push_back(neoui::choice("FULLSCREEN MODE", { "BORDERLESS", "EXCLUSIVE" },
                                     []() { return cfg.exclusive_fullscreen ? 1 : 0; },
                                     [](int v) {
                                         cfg.exclusive_fullscreen = v != 0;
                                         if (game_is_fullscreen()) set_game_fullscreen(true);
                                         menu_dirty = true;
                                     }, "shared by the library and games; uses the desktop resolution and refresh rate"));
        rows.push_back(neoui::choice("FRAME RATE", { "ORIGINAL (VRR)", "60 HZ (VSYNC)", "AUTO (EXPERIMENTAL)" },
                                     []() { return cfg.frame_rate; }, [](int v) { cfg.frame_rate = v; menu_dirty = true; },
                                     cfg.frame_rate == 0 ? (ngl_mvs ? "59.19 Hz as on the arcade board; for VRR" : "59.60 Hz as on the console; for VRR")
                                     : cfg.frame_rate == 1 ? (ngl_mvs ? "no tearing; game 1.4 % faster" : "no tearing; game 0.7 % faster")
                                     : "original from 100 Hz up, else 60 Hz"));
        rows.push_back(neoui::header("MENU"));
        rows.push_back(neoui::choice("TEXT SIZE", { "SMALL", "MEDIUM", "LARGE" }, []() { return cfg.text_size; },
                                     [](int v) { cfg.text_size = v; menu_dirty = true; }, "menus here and in the library"));
        return rows;
}

std::vector<Row> game_rows()
{
        if (!dips_loaded) load_dips();
        std::vector<Row> rows;
        rows.push_back(neoui::choice("REGION", { "DEFAULT", "JAPAN", "USA", "EUROPE" }, []() { return gcfg.region + 1; },
                                     [](int v) { gcfg.region = v - 1; game_dirty = true; }, "language, texts and censorship"));
        rows.push_back(neoui::choice("CPU SPEED", ngl::cpu_speed_names(), []() { return ngl::cpu_speed_index(gcfg.cpu_speed); },
                                     [](int v) { gcfg.cpu_speed = ngl::cpu_speed_values()[(size_t)v]; ngl_set_cpu_speed(gcfg.cpu_speed); menu_dirty = true; },
                                     "overclock against slowdown; not as on the hardware, takes effect at once"));
        if (dips.empty()) rows.push_back(neoui::header("NO SOFT DIP SETTINGS"));
        for (auto &o : dips) {
            DipOpt *op = &o;
            Row r = neoui::number(upper(o.label), [op]() {
                int v = gcfg.dip[op->index] >= 0 ? gcfg.dip[op->index] : op->def;
                if (v >= (int)op->choices.size()) v = op->def;
                return upper(trim(op->choices[(size_t)v]));
            }, [op](int d) {
                int n = (int)op->choices.size();
                int v = gcfg.dip[op->index] >= 0 ? gcfg.dip[op->index] : op->def;
                v = ((v + d) % n + n) % n;
                gcfg.dip[op->index] = v == op->def ? -1 : v;
                game_dirty = true;
            }, "game setting (soft DIP)");
            r.kind = neoui::ROW_CHOICE;
            r.names = std::make_shared<std::vector<std::string>>();
            for (auto &c : op->choices) r.names->push_back(upper(trim(c)));
            r.index = [op]() { int v = gcfg.dip[op->index] >= 0 ? gcfg.dip[op->index] : op->def; return v >= (int)op->choices.size() ? op->def : v; };
            rows.push_back(r);
        }
        rows.push_back(neoui::action("APPLY AND RESTART", []() { menu_dirty = true; menu_action = 2; },
                                     "settings take effect when the game restarts", game_dirty));
        return rows;
}

void refresh_slots()
{
    slot_desc.assign(STATE_SLOTS + 1, "EMPTY");
    for (int i = 1; i <= STATE_SLOTS; i++) {
        time_t t;
        if (!state_info(state_slot_path(i), &t)) continue;
        char b[32];
        strftime(b, sizeof b, "%Y-%m-%d %H:%M", localtime(&t));
        slot_desc[(size_t)i] = b;
    }
}

/* save: an occupied slot asks first; load: an empty slot cannot be chosen */
void states_page(bool save)
{
    refresh_slots();
    menu.push(save ? "SAVE STATE" : "LOAD STATE", [save]() {
        std::vector<Row> rows;
        for (int i = 1; i <= STATE_SLOTS; i++) {
            bool empty = slot_desc[(size_t)i] == "EMPTY";
            std::string label = "SLOT " + std::to_string(i);
            Row r = neoui::action(label, [save, i, empty, label]() {
                state_slot = i;
                if (!save) { menu_action = 4; return; }
                if (empty) { menu_action = 3; return; }
                menu.push("OVERWRITE " + label + "?", [i]() {
                    std::vector<Row> rr;
                    rr.push_back(neoui::action("NO", []() { menu.pop(); }));
                    rr.push_back(neoui::action("YES, OVERWRITE", [i]() { state_slot = i; menu_action = 3; menu.pop(); },
                                               "saved " + slot_desc[(size_t)i]));
                    return rr;
                });
            }, save ? (empty ? "save into this slot" : "overwrite (asks first)") : (empty ? "nothing saved here" : "continue from here"),
               save || !empty);
            r.value = [i]() { return slot_desc[(size_t)i]; };
            if (empty) r.value_col = neoui::COL_GREY;
            if (i == state_slot) r.label = "* " + r.label;
            rows.push_back(r);
        }
        return rows;
    }, nullptr, "", []() { return std::string("F5: save     F9: load     F6 / F7: slot"); });
    menu.pages.back().sel = state_slot - 1;
}

void devices_changed() { ngl::set_player_devices(cfg.devices); menu_dirty = true; }

/* the wait for an online match: the lobby (draw_wait) */
ag::lobby::Wait lobby;
std::string lobby_line;
bool lobby_on = false, lobby_left = false;
/* the menu over a game, laid out as the CPS games' is (neoui.h, draw_game): the commands at the top, a category for each
   kind of setting, each system's own in them */
void main_page()
{
    menu.clear();
    menu.on_close = []() { close_menu(); };
    auto saved = [](int slot) { time_t t; return state_info(state_slot_path(slot), &t); };
    auto run = [](int action) { return [action](int) { menu_action = action; }; };
    menu.commands = {
        { "Save", "Saves the game in the slot shown, over what is in it. F5 does the same.", run(3), nullptr },
        { "Load", "Goes back to what is saved in the slot shown. F9 does the same.", [saved](int) {
            if (saved(state_slot)) menu_action = 4; else menu.say("Nothing is saved in slot " + std::to_string(state_slot) + ".");
        }, nullptr },
        { "Slot", "The slot that Save and Load use.", [](int d) { state_slot = (state_slot - 1 + d + STATE_SLOTS) % STATE_SLOTS + 1; },
          []() { return "Slot " + std::to_string(state_slot); } },
        { "Reset", "Starts the game again from the beginning.", run(2), nullptr, false, true },
        { "Quit", "Closes the game and goes back to the library.", run(1), nullptr, false, true },
        { "Resume", "Back to the game.", [](int) { close_menu(); }, nullptr, true },
    };
    menu.tabs = {
        { "Game", []() {
            std::vector<Row> rows;
            /* ArcadeRecomp: the host of a match can put the other player out */
            if (ngl_net_hosting() && !lobby_on)
                rows.push_back(neoui::page_row("REMOVE THE OTHER PLAYER", []() {
                    menu.push("REMOVE THE OTHER PLAYER?", []() {
                        return std::vector<Row>{
                            neoui::action("NO, KEEP PLAYING", []() { menu.pop(); }),
                            neoui::action("YES, REMOVE THEM", []() { ngl_net_kick(); close_menu(); },
                                          "the match ends. they are told that the host removed them")
                        };
                    });
                }, "you are the host: this ends the match for the other player"));
            rows.push_back(neoui::page_row("SAVE IN A SLOT", []() { states_page(true); }, "all the slots, with the day and time of what is saved"));
            rows.push_back(neoui::page_row("LOAD FROM A SLOT", []() { states_page(false); }, "all the slots, with the day and time of what is saved"));
            rows.push_back(neoui::header("THIS GAME"));
            for (auto &row : game_rows()) rows.push_back(row);
            rows.push_back(neoui::header("LAUNCHER"));
            rows.push_back(neoui::action("QUIT LAUNCHER", []() { menu_action = 5; }, "close the game and the library"));
            return rows;
        } },
        { "Display", display_rows },
        { "Sound", []() {
            return std::vector<Row>{ neoui::number("VOLUME", []() { return std::to_string(cfg.volume) + "%"; },
                                                   [](int d) { cfg.volume = std::clamp(cfg.volume + d * 5, 0, 100); menu_dirty = true; },
                                                   "how loud the games are; the same for all of them") };
        } },
        { "Controls", []() {
            return std::vector<Row>{
                neoui::page_row("CONTROLLERS AND KEYBOARDS", []() { controls::open_players(menu, cfg.devices, devices_changed); }, "Who plays with which controller and keyboard. The same in every game."),
                neoui::page_row("THIS GAME", []() {
                    controls::open(menu, controls::neo_geo(cfg.input, gcfg.input, []() { ngl::save_game_controls(game_name, game_title, gcfg.input); }));
                }, "keyboard and gamepad buttons for this game only"),
                neoui::page_row("ALL NEO GEO GAMES", []() { controls::open(menu, controls::neo_geo(cfg.input, []() { menu_dirty = true; })); },
                                "the buttons of every game that has none of its own")
            };
        } },
    };
    menu.open_tabs();
}

void close_menu()
{
    menu_open = false;
    menu.clear();
    if (menu_dirty) { save_all(); menu_dirty = false; }
}

void draw_menu()
{
    if (menu.empty()) main_page();
    ImGuiViewport *vp = ImGui::GetMainViewport();
    neoui::Style st;
    st.heading = game_title;
    st.fit_width = true;                         /* as narrow as the text: more of the game stays visible */
    st.text_size = cfg.text_size;                /* same setting and size as the library */
    st.scale_ref = vp->Size;
    /* 44 columns; SMALL keeps the width of MEDIUM and fits more text into it */
    st.max_cols = 44;
    if (st.text_size == 0)
        st.max_cols = (int)(44 * neoui::pixel_scale(1, vp->Size) / neoui::pixel_scale(0, vp->Size));
    /* a box inside the window, so the paused game stays visible around it (at most 84 % of the width) */
    ImVec2 size(std::floor(vp->Size.x * 0.84f), std::floor(vp->Size.y * 0.86f));
    ImVec2 pos(vp->Pos.x + std::floor((vp->Size.x - size.x) / 2), vp->Pos.y + std::floor((vp->Size.y - size.y) / 2));
    if (getenv("NGL_OLD_MENU")) { menu.draw(ImGui::GetForegroundDrawList(), pos, size, st); return; }
    neoui::Style ms;
    ms.heading = game_title;
    ms.text_size = cfg.text_size;
    ms.help = "Enter: select     Backspace: back";
    if (pad_shown()) ms.pad = pad_key;
    menu.draw_game(ImGui::GetForegroundDrawList(), vp->Pos, vp->Size, ms);
}

/* ArcadeRecomp, online play: the lobby that every game has (lobby_ui.h), over the game dimmed */
bool draw_wait()
{
    if (!lobby_on) return false;
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y), IM_COL32(4, 8, 6, 175));
    lobby.title = game_title;
    if (!lobby.draw(dl, vp->Pos, vp->Size, arcade::scale(vp->Size, cfg.text_size), lobby_line, pad_shown() ? pad_key : std::function<std::string(int)>())) lobby_left = true;
    if (lobby.news()) SDL_FlashWindow(win, SDL_FLASH_UNTIL_FOCUSED);   /* the host may be in another window */
    return true;
}

/* small notice outside the menu (shader errors and the like) */
void draw_toast()
{
    ImGuiViewport *vp = ImGui::GetMainViewport();
    const float s = std::max(0.75f, arcade::scale(vp->Size, 1));
    const Uint32 now = SDL_GetTicks();
    if (!toast.empty() && now < toast_until) {
        arcade::note(ImGui::GetForegroundDrawList(), vp->Pos, vp->Size, s, arcade::message(toast), now - toast_since, toast_until - now);
        return;
    }
}

/* test: NGL_PRESENT_SHOT=file.bmp@frame saves the window content */
void test_shot()
{
    static const char *spec = getenv("NGL_PRESENT_SHOT");
    if (!spec) return;
    const char *at = strchr(spec, '@');
    /* (ArcadeRecomp: several frames, file.bmp@6000,6120,6240: each saved as file_<frame>.bmp) */
    bool several = at && strchr(at, ','), now = false;
    if (!at) now = frame_count == 60;
    for (const char *t = at; t && !now; t = strchr(t + 1, ',')) now = frame_count == (size_t)atol(t + 1);
    if (!now) return;
    std::string path = at ? std::string(spec, (size_t)(at - spec)) : spec;
    if (several) {
        size_t dot = path.rfind('.');
        path.insert(dot == std::string::npos ? path.size() : dot, "_" + std::to_string(frame_count));
    }
    int dw, dh;
    SDL_GL_GetDrawableSize(win, &dw, &dh);
    std::vector<uint8_t> px((size_t)dw * dh * 4);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glReadPixels(0, 0, dw, dh, GL_BGRA, GL_UNSIGNED_BYTE, px.data());
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, dw, dh, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!s) return;
    for (int y = 0; y < dh; y++) memcpy((uint8_t *)s->pixels + (size_t)y * s->pitch, &px[(size_t)(dh - 1 - y) * dw * 4], (size_t)dw * 4);
    SDL_SaveBMP(s, path.c_str());
    SDL_FreeSurface(s);
}

} // namespace

/* ---------- C interface for main.c --------------------------------------------------- */
void present_game_settings(const char *game_path, int *region, int dip[10], int count[2], int *mvs, int *free_play,
                           int *cpu_speed)
{
    ngl::Settings s = ngl::load_settings();
    const char *set = cart_settings_set();
    ngl::GameSettings g = ngl::load_game_settings(set ? set : ngl::game_settings_name(game_path));
    *region = g.region >= 0 ? g.region : s.region;
    *mvs = g.system >= 0 ? g.system : s.mvs;
    *free_play = s.free_play;
    *cpu_speed = g.cpu_speed;
    for (int i = 0; i < 10; i++) dip[i] = g.dip[i];
    for (int i = 0; i < 2; i++) count[i] = g.count[i];
}

int present_open(const char *game_path, int scale, bool fullscreen)
{
    game_path_s = game_path;
    const char *set = cart_settings_set();
    game_name = set ? set : ngl::game_settings_name(game_path);
    game_title = game_name;
    size_t gl = game_path_s.size();
    if (set || (gl > 4 && strcasecmp(game_path_s.c_str() + gl - 4, ".zip") == 0)) {
        if (const char *t = cart_title(game_name.c_str(), nullptr, nullptr); t && !(!set && cart_borrowed_name(game_path, game_name.c_str()))) game_title = t;
    }
    cfg = ngl::load_settings();
    ngl::set_player_devices(cfg.devices);
    menu.pad_used = neoui::began_by_pad();
    gcfg = ngl::load_game_settings(game_name);
    play_stats = ngl::load_play_stats(game_name);
    play_stats.last_played = (long long)time(nullptr);
    ngl::save_play_stats(game_name, play_stats);
    fullscreen = (fullscreen || cfg.game_fullscreen) && !getenv("NGL_PRESENT_SIZE");   /* --fullscreen or the saved setting (test: not with a size) */
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    int w = 320 * scale, h = 240 * scale;
    if (cfg.aspect >= ngl::ASPECT_WIDE) w = (h * 16 + 4) / 9;   /* a wide shape opens a wide window: in a 4:3 one it would look like the arcade's */
    const bool aside = getenv("NGL_TEST_ASIDE") != nullptr;   /* test: a window beside the screen, which takes no focus */
    if (aside) SDL_SetHint("SDL_WINDOW_NO_ACTIVATION_WHEN_SHOWN", "1");
    win = SDL_CreateWindow("Arcade Games", aside ? -6000 : (int)SDL_WINDOWPOS_CENTERED_DISPLAY(launcher_screen()), aside ? 0 : (int)SDL_WINDOWPOS_CENTERED_DISPLAY(launcher_screen()), w, h,
                           (aside ? SDL_WINDOW_SKIP_TASKBAR : 0) | SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI |
                           (fullscreen && !cfg.exclusive_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return -1; }
    SDL_SetWindowTitle(win, ("Arcade Games - " + game_title).c_str());   /* (as the CPS games' windows) */
    arcade::title_bar(win);
    if (fullscreen) set_game_fullscreen(true);
    if (const char *t = getenv("NGL_PRESENT_ASPECT")) cfg.aspect = std::clamp(atoi(t), 0, 5);   /* test: the picture's shape */
    if (const char *t = getenv("NGL_PRESENT_SIZE")) {   /* test: the window's size, "1280x540" */
        int tw = 0, th = 0;
        if (sscanf(t, "%dx%d", &tw, &th) == 2 && tw > 0 && th > 0) SDL_SetWindowSize(win, tw, th);
    }
    glctx = SDL_GL_CreateContext(win);
#ifdef _WIN32
    p_glGenFramebuffers = (PFNGLGENFRAMEBUFFERSPROC)SDL_GL_GetProcAddress("glGenFramebuffers");
    p_glDeleteFramebuffers = (PFNGLDELETEFRAMEBUFFERSPROC)SDL_GL_GetProcAddress("glDeleteFramebuffers");
    p_glBindFramebuffer = (PFNGLBINDFRAMEBUFFERPROC)SDL_GL_GetProcAddress("glBindFramebuffer");
    p_glFramebufferTexture2D = (PFNGLFRAMEBUFFERTEXTURE2DPROC)SDL_GL_GetProcAddress("glFramebufferTexture2D");
    p_glBlitFramebuffer = (PFNGLBLITFRAMEBUFFERPROC)SDL_GL_GetProcAddress("glBlitFramebuffer");
#endif
    if (!glctx) { fprintf(stderr, "OpenGL 3.3: %s\n", SDL_GetError()); return -1; }
    SDL_GL_MakeCurrent(win, glctx);
    GLint samples = 0;
    glGetIntegerv(GL_SAMPLES, &samples);
    window_multisampled = samples > 0;
    SDL_GL_SetSwapInterval(0);                    /* pacing comes from the emulation loop */
    if (getenv("NGL_SHADER_DEBUG"))
        fprintf(stderr, "GL %s / GLSL %s / %s / window samples: %d\n", (const char *)glGetString(GL_VERSION),
                (const char *)glGetString(GL_SHADING_LANGUAGE_VERSION), (const char *)glGetString(GL_RENDERER), samples);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    neoui::load_font(exe_dir());
    arcade::load_fonts();                      /* the wait for a friend is drawn in the launcher's look */
    arcade::set_theme(false);                    /* (over a game the dark colours, as in the CPS games) */
    ImGui_ImplSDL2_InitForOpenGL(win, glctx);
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;   /* the pointer is ours (hidden in fullscreen) */
    ImGui_ImplOpenGL3_Init("#version 330");
    apply_shader_settings();

    return 0;
}

void present_event(const SDL_Event *e)
{
    neoui::in_use(*e, menu.pad_used, menu.used_pad);
    /* ArcadeRecomp: the menu in the launcher's look takes the mouse too (click a row, the wheel scrolls, the right
       button goes back) */
    if (menu_open && (e->type == SDL_MOUSEMOTION || e->type == SDL_MOUSEBUTTONDOWN || e->type == SDL_MOUSEBUTTONUP || e->type == SDL_MOUSEWHEEL)) {
        ImGui_ImplSDL2_ProcessEvent(e);
        return;
    }
    if (menu_open && menu.capturing()) { menu.key_event(e); return; }   /* assigning a key or button */
    if (!menu_open || e->type != SDL_KEYDOWN) return;
    if (e->key.keysym.scancode == SDL_SCANCODE_F1) { if (!e->key.repeat) close_menu(); return; }
    menu.key_event(e);
}

bool present_menu_active(void) { return menu_open; }

/* the launcher has no mouse input: hide the pointer in fullscreen (issue #25); called once per frame */
void present_cursor_sync(void)
{
    static int shown = -1;
    int want = win && game_is_fullscreen() && !menu_open && !lobby_on ? SDL_DISABLE : SDL_ENABLE;   /* (shown for the menu and the lobby: they can be clicked) */
    if (want != shown) { SDL_ShowCursor(want); shown = want; }
}

void present_toggle_menu(void)
{
    if (menu_open) { close_menu(); return; }
    menu_open = true;
    dips_loaded = false;
    main_page();
    menu.ignore_held();
}

void present_toggle_fullscreen(void)
{
    set_game_fullscreen(!game_is_fullscreen());
    cfg.game_fullscreen = game_is_fullscreen();   /* (kept for all games, as the row in the menu) */
    ngl::remember_game_fullscreen(cfg.game_fullscreen);
}

int present_state_slot(void) { return state_slot; }
void present_state_slot_step(int d)
{
    state_slot = (state_slot - 1 + d + STATE_SLOTS) % STATE_SLOTS + 1;
    say("STATE SLOT " + std::to_string(state_slot));
}

/* called by the main loop after it carried out a save (3) or load (4) */
void present_state_done(int action, bool ok, const char *msg)
{
    if (!ok) { menu.say(msg, 6000); say(msg); return; }
    if (action == 3) {
        refresh_slots();
        std::string m = "SAVED TO SLOT " + std::to_string(state_slot);
        if (menu_open) { while (menu.pages.size() > 1) menu.pages.pop_back(); menu.say(m); }
        say(m);
    } else {
        if (menu_open) close_menu();
        say("LOADED SLOT " + std::to_string(state_slot));
    }
}

void present_notify(const char *msg) { say(msg); }
void present_wait(const char *line)
{
    lobby_on = line != nullptr;
    lobby_line = line ? line : "";
    if (!line) lobby_left = false;
}
bool present_wait_event(const SDL_Event *e) { return lobby_on && lobby.event(*e); }
bool present_wait_left(void) { return lobby_left; }

void present_auto_load_state(void)
{
    if (!cfg.auto_load_state) return;
    int slot = state_load_latest();
    if (slot >= 0) {
        if (slot == STATE_AUTO) { say("CONTINUED WHERE YOU LEFT OFF"); return; }
        state_slot = slot;
        port_log("Auto-loaded save state slot %d at frame %llu\n", slot, (unsigned long long)ng->frame);
        present_state_done(4, true, nullptr);
    } else if (slot == -1) say("COULD NOT AUTO-LOAD A SAVE STATE");
}

/* the launcher's Continue */
void present_continue(void)
{
    const bool ok = state_load(state_slot_path(STATE_AUTO));
    if (!ok) port_log("continue: %s\n", state_error());
    say(ok ? "CONTINUED WHERE YOU LEFT OFF" : "COULD NOT CONTINUE: STARTED FROM THE BEGINNING");
}

int present_volume(void) { return cfg.volume; }

const NglInputMap *present_input_map(void) { return gcfg.input ? &*gcfg.input : &cfg.input; }

/* FRAME RATE (see main.c): refresh rate of the display the window is on, re-read once a second */
double present_refresh_hz(void)
{
    static double hz = 0;
    static Uint32 when = 0;
    Uint32 now = SDL_GetTicks();
    if (when && now - when < 1000) return hz;
    when = now;
    SDL_DisplayMode m;
    int d = SDL_GetWindowDisplayIndex(win);
    hz = d >= 0 && SDL_GetCurrentDisplayMode(d, &m) == 0 ? m.refresh_rate : 0;
    return hz;
}

/* AUTO (experimental): whether a screen has VRR cannot be asked through SDL; screens from 100 Hz up usually
   have it, so they get ORIGINAL, everything else 60 Hz */
int present_wide_margin(void) { return wide_margin_for_window(); }
int present_wide_hud(void) { return cfg.wide_hud; }
int present_wide_limits(void) { return cfg.wide_limits; }

int present_frame_rate_mode(void)
{
    if (cfg.frame_rate != 2) return cfg.frame_rate;
    return present_refresh_hz() >= 100 ? 0 : 1;
}

bool present_set_vsync(bool on)
{
    static int state = -1;                        /* -1 unknown, 0 off, 1 on */
    static bool want = false;
    if (state < 0 || on != want) {
        want = on;
        state = SDL_GL_SetSwapInterval(on ? 1 : 0) == 0 ? (on ? 1 : 0) : 0;
        if (getenv("NGL_VSYNC_LOG")) fprintf(stderr, "vsync %s -> %s\n", on ? "on" : "off", state ? "active" : "off");
    }
    return state == 1;
}

/* the buttons on the game's own picture of a control panel are those the player uses */
static void name_buttons()
{
    static const bool known = ng->sys == SYS_AES && button_art_find(ng->crom, ng->crom_size);
    if (!known) return;
    button_art_next();
    static struct { NglInputMap map; int pads; SDL_JoystickID id; bool set; } was;
    const controls::Used used{ pad_shown(), ngl::open_pads(), menu.used_pad };
    const NglInputMap &map = *present_input_map();
    const int pads = used.pad ? (int)used.pads.size() : 0;
    if (was.set && was.pads == pads && was.id == used.id && !memcmp(&was.map, &map, sizeof map)) return;
    was = { map, pads, used.id, true };
    CapSign s[4];
    for (int i = 0; i < 4; i++) s[i] = controls::cap_sign(map, used, NGI_A + i);
    button_art_signs(s);
}

int present_frame(const uint32_t *fb, int w, int h)
{
    name_buttons();
    play_time_tick();
    draw_picture(fb, w, h);
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();
    if (side_glow) {   /* the glow beside the picture, dimmed so that it never takes the eye off the game */
        ImGuiViewport *vp = ImGui::GetMainViewport();
        ImDrawList *bg = ImGui::GetBackgroundDrawList();
        const ImU32 dim = IM_COL32(0, 0, 0, 165);
        float x0 = vp->Pos.x, x1 = vp->Pos.x + vp->Size.x, y0 = vp->Pos.y, y1 = vp->Pos.y + vp->Size.y;
        float l = x0 + vp->Size.x * side_left, r = x0 + vp->Size.x * side_right, t = y0 + vp->Size.y * side_top, b = y0 + vp->Size.y * side_bottom;
        if (l > x0) bg->AddRectFilled(ImVec2(x0, y0), ImVec2(l, y1), dim);
        if (r < x1) bg->AddRectFilled(ImVec2(r, y0), ImVec2(x1, y1), dim);
        if (t > y0) bg->AddRectFilled(ImVec2(l, y0), ImVec2(r, t), dim);
        if (b < y1) bg->AddRectFilled(ImVec2(l, b), ImVec2(r, y1), dim);
    }
    if (const char *t = getenv("NGL_SHADER_CHECK")) {   /* test: compile every bundled preset (or every Nth), then quit */
        plat_unsetenv("NGL_SHADER_CHECK");
        shader_check(atoi(t) > 0 ? atoi(t) : 1);
        menu_action = 1;
    }
    if (const char *t = getenv("NGL_PRESENT_MENU")) {   /* test: open the menu at frame N, then play NGL_MENU_KEYS */
        if (frame_count == (size_t)atol(t) && !menu_open) {
            present_toggle_menu();
            if (const char *keys = getenv("NGL_MENU_KEYS"))
                for (const char *c = keys; *c; c++) if (*c >= '1' && *c <= '9') menu.input(*c - '0');
        }
    }
    if (menu_open) menu.poll(ngl::open_pads());
    load_pending_preset();
    static const char *put_away = getenv("NGL_TEST_MINIMIZE");      /* test: the window put away at frame N */
    if (put_away && frame_count == (size_t)atol(put_away)) SDL_MinimizeWindow(win);
    /* put away (a host who goes to a chat to send the code): the size is 0 then, and the cards would be drawn with
       letters of a size below nothing, which ends the program */
    const ImVec2 shown = ImGui::GetMainViewport()->Size;
    if (shown.x < 16 || shown.y < 16) { }
    else if (menu_open) draw_menu();
    else if (!draw_wait()) draw_toast();
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    test_shot();
    SDL_GL_SwapWindow(win);
    frame_count++;
    if (const char *t = getenv("NGL_PRESENT_TEST_RESTART")) {   /* test: restart once at frame N */
        if (frame_count == (size_t)atol(t)) { plat_unsetenv("NGL_PRESENT_TEST_RESTART"); menu_action = 2; }
    }
    int a = menu_action;
    menu_action = 0;
    if (a && (menu_dirty || game_dirty)) { save_all(); menu_dirty = game_dirty = false; }
    return a;
}

void present_close(void)
{
    save_last_screen();
    if (menu_dirty) save_all();
    play_time_save();
    free_chain();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    if (tex_src) glDeleteTextures(1, &tex_src);
    if (tex_out) glDeleteTextures(1, &tex_out);
    if (fbo_src) glDeleteFramebuffers(1, &fbo_src);
    if (fbo_out) glDeleteFramebuffers(1, &fbo_out);
    SDL_GL_DeleteContext(glctx);
    SDL_DestroyWindow(win);
}
