// SPDX-License-Identifier: GPL-3.0-only
// A small engine that draws with the graphics card, for scripts/test_3d_core.sh: a turning shape, a square for each of two
// players, settings with groups, a saved state. It is as untidy with OpenGL as engines are, and says "SPOILT" when it finds
// something else than it left. AG_T3D says what it asks for: "core 3 3", "core 4 5", "old", "vulkan", and "top" when its
// picture begins at the top.
#include "libretro.h"
#include <GL/gl.h>
#include <GL/glext.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#define API extern "C" __declspec(dllexport)

static retro_environment_t env;
static retro_video_refresh_t video;
static retro_audio_sample_batch_t sound;
static retro_input_poll_t poll;
static retro_input_state_t state;
static retro_log_printf_t say;
static retro_hw_render_callback hw;
static struct { int frame; float turn, x[2], y[2]; } now;
static bool old_gl, top, there;
static int fine = 1, resets, spoilt;
static GLuint program, array, buffer;
static float colour[3] = { 1, .8f, 0 };
#define FUNCTIONS(X) X(GLBINDFRAMEBUFFER, BindFramebuffer) X(GLCREATESHADER, CreateShader) X(GLSHADERSOURCE, ShaderSource) X(GLCOMPILESHADER, CompileShader) X(GLCREATEPROGRAM, CreateProgram) \
    X(GLATTACHSHADER, AttachShader) X(GLLINKPROGRAM, LinkProgram) X(GLUSEPROGRAM, UseProgram) X(GLGENVERTEXARRAYS, GenVertexArrays) X(GLBINDVERTEXARRAY, BindVertexArray) X(GLGENBUFFERS, GenBuffers) \
    X(GLBINDBUFFER, BindBuffer) X(GLBUFFERDATA, BufferData) X(GLVERTEXATTRIBPOINTER, VertexAttribPointer) X(GLENABLEVERTEXATTRIBARRAY, EnableVertexAttribArray)
#define X(T, N) static PFN##T##PROC t##N;
FUNCTIONS(X)
#undef X
static void line(const char *t) { if (say) say(RETRO_LOG_WARN, "t3d: %s\n", t); }

static const char *choice(const char *key) { retro_variable v = { key, nullptr }; return env(RETRO_ENVIRONMENT_GET_VARIABLE, &v) && v.value ? v.value : ""; }
static void sizes(retro_system_av_info *a)
{
    *a = {};
    a->geometry.base_width = 320 * fine; a->geometry.base_height = 240 * fine;
    a->geometry.max_width = 320 * fine; a->geometry.max_height = 240 * fine;
    a->geometry.aspect_ratio = 4.0f / 3;
    a->timing.fps = 60; a->timing.sample_rate = 48000;
}
static void choices(bool first)
{
    const char *c = choice("t3d_colour");
    const float *to = !strcmp(c, "green") ? (const float[]){ 0, 1, 0 } : (const float[]){ 1, .8f, 0 };
    memcpy(colour, to, sizeof colour);
    const int f = atoi(choice("t3d_fine"));
    if (f > 0 && f != fine) {
        fine = f;
        retro_system_av_info a;
        sizes(&a);
        if (!first) env(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &a);
    }
}
static void reset_context()
{
    resets++;
#define X(T, N) t##N = (PFN##T##PROC)hw.get_proc_address("gl" #N);
    FUNCTIONS(X)
#undef X
    there = tBindFramebuffer && hw.get_proc_address("glClear");   // (one of the oldest functions too)
    if (!there) { line("FUNCTIONS MISSING"); return; }
    if (old_gl) return;
    const char *v = "#version 330 core\nlayout(location=0) in vec3 p; layout(location=1) in vec3 c; out vec3 k; void main() { k = c; gl_Position = vec4(p, 1); }";
    const char *f = "#version 330 core\nin vec3 k; out vec4 o; void main() { o = vec4(k, 0.25); }";   // (what is see-through is no colour)
    program = tCreateProgram();
    for (int i = 0; i < 2; i++) { const GLuint s = tCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER); tShaderSource(s, 1, i ? &f : &v, nullptr); tCompileShader(s); tAttachShader(program, s); }
    tLinkProgram(program);
    tGenVertexArrays(1, &array); tGenBuffers(1, &buffer);
}
static void destroy_context() { line("its OpenGL goes"); there = false; }

static void triangle(const float (*p)[6])   // three points: place and colour
{
    if (old_gl) { glBegin(GL_TRIANGLES); for (int i = 0; i < 3; i++) { glColor4f(p[i][3], p[i][4], p[i][5], .25f); glVertex3f(p[i][0], p[i][1], p[i][2]); } glEnd(); return; }
    tBufferData(GL_ARRAY_BUFFER, 18 * sizeof(float), p, GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}
static void square(float x, float y, float r, float z, float red, float green, float blue)
{
    const float up = top ? -1.f : 1.f;
    const float a[3][6] = { { x - r, (y - r) * up, z, red, green, blue }, { x + r, (y - r) * up, z, red, green, blue }, { x + r, (y + r) * up, z, red, green, blue } };
    const float b[3][6] = { { x - r, (y - r) * up, z, red, green, blue }, { x + r, (y + r) * up, z, red, green, blue }, { x - r, (y + r) * up, z, red, green, blue } };
    triangle(a); triangle(b);
}
static void check_state()   // is everything as it was left after the last picture?
{
    if (now.frame < 1 || !resets) return;
    static bool left = false;
    if (left) {
        GLint row, align, draw, tex; GLfloat c[4];
        glGetIntegerv(GL_PACK_ROW_LENGTH, &row); glGetIntegerv(GL_PACK_ALIGNMENT, &align); glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw); glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex); glGetFloatv(GL_COLOR_CLEAR_VALUE, c);
        const GLenum wrong = glGetError();
        if (row != 7 || align != 1 || draw != (GLint)hw.get_current_framebuffer() || tex != 0 || c[1] != 0.5f || !glIsEnabled(GL_SCISSOR_TEST) || wrong) {
            char t[120];
            snprintf(t, sizeof t, "SPOILT: row %d, align %d, drawing to %d, texture %d, clear %.2f, scissor %d, error %x", row, align, draw, tex, c[1], glIsEnabled(GL_SCISSOR_TEST), wrong);
            if (!spoilt++) line(t);
        }
    }
    left = true;
}
API void retro_run()
{
    poll();
    bool changed = false;
    if (env(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &changed) && changed) choices(false);
    for (unsigned p = 0; p < 2; p++) {
        now.x[p] += .02f * (state(p, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT) - state(p, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT));
        now.y[p] += .02f * (state(p, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP) - state(p, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN));
    }
    now.turn += .03f; now.frame++;
    int16_t s[1600];
    for (int i = 0; i < 800; i++) s[2 * i] = s[2 * i + 1] = (int16_t)(3000 * sin((now.frame * 800 + i) * 440 * 6.2831853 / 48000));
    sound(s, 800);
    if (!there) { video(nullptr, 320 * fine, 240 * fine, 0); return; }
    check_state();
    const int w = 320 * fine, h = 240 * fine;
    tBindFramebuffer(GL_FRAMEBUFFER, (GLuint)hw.get_current_framebuffer());
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, w, h);
    glClearColor(.1f, .1f, .3f, 0); glClearDepth(1); glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    if (!old_gl) {
        tUseProgram(program); tBindVertexArray(array); tBindBuffer(GL_ARRAY_BUFFER, buffer);
        for (GLuint i = 0; i < 2; i++) { tVertexAttribPointer(i, 3, GL_FLOAT, GL_FALSE, 24, (void *)(size_t)(i * 12)); tEnableVertexAttribArray(i); }
    }
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS);
    float p[3][6];
    for (int i = 0; i < 3; i++) { const float a = now.turn + i * 2.0943951f; p[i][0] = .7f * cosf(a); p[i][1] = .7f * sinf(a); p[i][2] = 0; for (int c = 0; c < 3; c++) p[i][3 + c] = colour[c]; }
    triangle(p);
    square(0, 0, .15f, .5f, 1, 0, 1);              // behind it: never seen when there is a depth
    glEnable(GL_STENCIL_TEST);                     // a cross: the stencil keeps the second square out of the first
    glStencilFunc(GL_ALWAYS, 1, 255); glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    square(-.9f, .9f, .05f, -.5f, 1, 0, 0);        // red: the corner at the top left
    glStencilFunc(GL_NOTEQUAL, 1, 255); glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    square(-.9f, .9f, .08f, -.6f, 1, 1, 1);        // with a white frame
    glDisable(GL_STENCIL_TEST);
    square(.9f, -.9f, .08f, -.5f, 0, 0, 1);        // blue: at the bottom right
    square(now.x[0] - .5f, now.y[0], .05f, -.7f, 0, 1, 1);
    square(now.x[1] + .5f, now.y[1], .05f, -.7f, 1, 0, 1);
    // everything is left as it should not be
    glEnable(GL_SCISSOR_TEST); glScissor(3, 3, 5, 5); glPixelStorei(GL_PACK_ROW_LENGTH, 7); glPixelStorei(GL_PACK_ALIGNMENT, 1); glClearColor(1, .5f, 0, 1);
    video(RETRO_HW_FRAME_BUFFER_VALID, (unsigned)w, (unsigned)h, 0);
}
API bool retro_load_game(const retro_game_info *)
{
    choices(true);
    const char *what = getenv("AG_T3D");
    if (!what) what = "core 3 3";
    top = strstr(what, "top") != nullptr; old_gl = strstr(what, "old") != nullptr;
    hw = {};
    unsigned a = 3, b = 3;
    if (!strncmp(what, "core", 4)) sscanf(what, "core %u %u", &a, &b);
    if (strstr(what, "vulkan")) {   // (what the player has not got: then the next one, as engines do)
        hw.context_type = RETRO_HW_CONTEXT_VULKAN;
        if (env(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw)) { line("VULKAN?"); return false; }
    }
    hw.context_type = old_gl ? RETRO_HW_CONTEXT_OPENGL : RETRO_HW_CONTEXT_OPENGL_CORE;
    hw.version_major = old_gl ? 0 : a; hw.version_minor = old_gl ? 0 : b;
    hw.depth = hw.stencil = true; hw.bottom_left_origin = !top;
    hw.context_reset = reset_context; hw.context_destroy = destroy_context;
    if (!env(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw)) { line("no OpenGL"); return false; }
    return true;
}
API void retro_set_environment(retro_environment_t e)
{
    env = e;
    static retro_core_option_v2_category groups[] = { { "look", "Look", "What it looks like" }, { nullptr, nullptr, nullptr } };
    static retro_core_option_v2_definition all[] = {
        { "t3d_colour", "Look > Colour", "Colour", "The colour of the shape.", nullptr, "look", { { "yellow", nullptr }, { "green", nullptr }, { nullptr, nullptr } }, "yellow" },
        { "t3d_fine", "Look > How fine", "How fine", "How finely it is drawn.", nullptr, "look", { { "1", "320 x 240" }, { "2", "640 x 480" }, { "4", "1280 x 960" }, { nullptr, nullptr } }, "1" },
        { "t3d_start", "Beginning (Restart)", nullptr, "Does nothing.", nullptr, nullptr, { { "enabled", nullptr }, { "disabled", nullptr }, { nullptr, nullptr } }, "enabled" },
        {} };
    static retro_core_options_v2 both = { groups, all };
    unsigned version = 0;
    if (!env(RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION, &version) || version < 2 || !env(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2, &both)) printf("t3d: NO SETTINGS\n");
}
API void retro_init() { retro_log_callback l{}; if (env(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &l)) say = l.log; }
API void retro_deinit() { char t[80]; snprintf(t, sizeof t, "over: %d start(s) of OpenGL, spoilt %d times", resets, spoilt); line(t); }
API void retro_reset() { now = {}; }
API unsigned retro_api_version() { return RETRO_API_VERSION; }
API void retro_get_system_info(retro_system_info *i) { *i = {}; i->library_name = "3D test"; i->library_version = "1"; i->valid_extensions = "t3d"; i->need_fullpath = true; }
API void retro_get_system_av_info(retro_system_av_info *a) { sizes(a); }
API void retro_set_controller_port_device(unsigned, unsigned) {}
API void retro_set_video_refresh(retro_video_refresh_t f) { video = f; }
API void retro_set_audio_sample(retro_audio_sample_t) {}
API void retro_set_audio_sample_batch(retro_audio_sample_batch_t f) { sound = f; }
API void retro_set_input_poll(retro_input_poll_t f) { poll = f; }
API void retro_set_input_state(retro_input_state_t f) { state = f; }
API void retro_unload_game() {}
API size_t retro_serialize_size() { return sizeof now; }
API bool retro_serialize(void *to, size_t n) { if (n < sizeof now) return false; memcpy(to, &now, sizeof now); return true; }
API bool retro_unserialize(const void *from, size_t n) { if (n < sizeof now) return false; memcpy(&now, from, sizeof now); return true; }
API size_t retro_get_memory_size(unsigned what) { return what == RETRO_MEMORY_SYSTEM_RAM ? sizeof now / 4 * 4 : 0; }
API void *retro_get_memory_data(unsigned what) { return what == RETRO_MEMORY_SYSTEM_RAM ? &now : nullptr; }
