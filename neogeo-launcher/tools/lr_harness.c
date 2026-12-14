/* lr_harness - minimal libretro frontend for comparison runs (e.g. against Geolith)
 *   cc -O2 -o build/lr_harness tools/lr_harness.c -ldl
 *   build/lr_harness <core.so> <game> --sys <bios-dir> --frames N [--press F:keys]... [--shot F:file.ppm]...
 *                    [--every K:prefix] [--hashlog file] [--opt key=value]...
 * Keys as in the launcher (--press): s=start, a b c d, u/d/l/r (directions: u d l r only after a '+', e.g.
 * 700:+r), each held for 6 frames. Images as PPM (RGB, unscaled). --hashlog writes "frame width height fnv1a"
 * per frame (FNV-1a over the RGB pixels). Only a tool for local tests: loads the user's core, BIOS and game,
 * stores none of them. */
#include <dlfcn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- excerpt from libretro.h (only what we need) ---- */
#define RETRO_ENVIRONMENT_GET_CAN_DUPE 3
#define RETRO_ENVIRONMENT_SET_PIXEL_FORMAT 10
#define RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY 9
#define RETRO_ENVIRONMENT_GET_VARIABLE 15
#define RETRO_ENVIRONMENT_SET_VARIABLES 16
#define RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE 17
#define RETRO_ENVIRONMENT_GET_LOG_INTERFACE 27
#define RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY 31
#define RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION 52
#define RETRO_DEVICE_JOYPAD 1
enum { PF_0RGB1555 = 0, PF_XRGB8888 = 1, PF_RGB565 = 2 };
enum { J_B = 0, J_Y, J_SELECT, J_START, J_UP, J_DOWN, J_LEFT, J_RIGHT, J_A, J_X };
struct retro_variable { const char *key; const char *value; };
struct retro_game_info { const char *path; const void *data; size_t size; const char *meta; };
struct retro_log_callback { void (*log)(int level, const char *fmt, ...); };
struct retro_system_av_info { struct { unsigned bw, bh, mw, mh; float aspect; } g; struct { double fps, rate; } t; };

typedef bool (*env_t)(unsigned, void *);
static void   (*r_init)(void), (*r_deinit)(void), (*r_run)(void);
static void   (*r_set_env)(env_t), (*r_set_video)(void *), (*r_set_audio)(void *), (*r_set_audio_batch)(void *);
static void   (*r_set_poll)(void *), (*r_set_state)(void *), (*r_get_av)(struct retro_system_av_info *);
static bool   (*r_load)(const struct retro_game_info *);
static void  *(*r_mem_data)(unsigned); static size_t (*r_mem_size)(unsigned);

static const char *sysdir = ".";
static int pixfmt = PF_0RGB1555;
static struct { char k[64], v[64]; } opts[64]; static int nopts;
static struct { int frame; unsigned mask; } presses[64]; static int npresses;
static struct { int frame; const char *path; } shots[64]; static int nshots;
static struct { int frame; const char *path; } dumps[16]; static int ndumps;
static int every = 0; static const char *every_prefix;
static FILE *hashlog; static int cur_frame;
static uint8_t rgb[640 * 512 * 3]; static unsigned last_w, last_h;

static void core_log(int level, const char *fmt, ...)
{
    if (level < (getenv("LR_DEBUG") ? 0 : 2)) return;   /* LR_DEBUG=1: everything */
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
}

static bool env(unsigned cmd, void *data)
{
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_CAN_DUPE: *(bool *)data = true; return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: pixfmt = *(int *)data; return true;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char **)data = sysdir; return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: ((struct retro_log_callback *)data)->log = core_log; return true;
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION: *(unsigned *)data = 0; return true;   /* old variables API */
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *(bool *)data = false; return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:        /* "description; default|value2|...": take the default */
        for (const struct retro_variable *v = data; v->key; v++) {
            bool set = false;
            for (int i = 0; i < nopts; i++) if (!strcmp(v->key, opts[i].k)) set = true;
            const char *d = strchr(v->value, ';');
            if (set || !d || nopts >= 64) continue;
            for (d++; *d == ' '; d++) {}
            snprintf(opts[nopts].k, 64, "%s", v->key);
            snprintf(opts[nopts].v, 64, "%.*s", (int)strcspn(d, "|"), d);
            if (getenv("LR_DEBUG")) fprintf(stderr, "Option %s = %s\n", opts[nopts].k, opts[nopts].v);
            nopts++;
        }
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = data;
        for (int i = 0; i < nopts; i++) if (!strcmp(v->key, opts[i].k)) { v->value = opts[i].v; return true; }
        v->value = NULL; return false;
    }
    }
    return false;
}

static void write_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); return; }
    fprintf(f, "P6\n%u %u\n255\n", last_w, last_h);
    fwrite(rgb, 3, (size_t)last_w * last_h, f);
    fclose(f);
}

static void video(const void *fb, unsigned w, unsigned h, size_t pitch)
{
    if (fb && w <= 640 && h <= 512) {           /* NULL = image unchanged (dupe) */
        last_w = w; last_h = h;
        for (unsigned y = 0; y < h; y++) {
            const uint8_t *row = (const uint8_t *)fb + y * pitch;
            for (unsigned x = 0; x < w; x++) {
                uint8_t *o = &rgb[(y * w + x) * 3];
                if (pixfmt == PF_XRGB8888) {
                    uint32_t p = ((const uint32_t *)row)[x];
                    o[0] = p >> 16; o[1] = p >> 8; o[2] = p;
                } else {
                    uint16_t p = ((const uint16_t *)row)[x];
                    if (pixfmt == PF_RGB565) { o[0] = (p >> 11) << 3; o[1] = ((p >> 5) & 63) << 2; o[2] = (p & 31) << 3; }
                    else { o[0] = ((p >> 10) & 31) << 3; o[1] = ((p >> 5) & 31) << 3; o[2] = (p & 31) << 3; }
                }
            }
        }
    }
    if (hashlog) {
        uint32_t hsh = 2166136261u;
        for (size_t i = 0; i < (size_t)last_w * last_h * 3; i++) { hsh ^= rgb[i]; hsh *= 16777619u; }
        uint32_t rh = 2166136261u;               /* the core's work RAM (RETRO_MEMORY_SYSTEM_RAM) */
        uint8_t *ram = r_mem_data ? r_mem_data(2) : NULL; size_t rs = r_mem_size ? r_mem_size(2) : 0;
        for (size_t i = 0; ram && i < rs; i++) { rh ^= ram[i]; rh *= 16777619u; }
        fprintf(hashlog, "%d %u %u %08x %08x\n", cur_frame, last_w, last_h, hsh, rh);
    }
    for (int i = 0; i < nshots; i++) if (shots[i].frame == cur_frame) write_ppm(shots[i].path);
    /* --dump F:prefix: raw core memory (Geolith diagnostic IDs 0x100+GEO_MEMTYPE_*: .ram main RAM, .vram
       VRAM, .pal palette, .nvram MVS backup RAM); byte order as in the core (words host-endian) */
    for (int i = 0; i < ndumps; i++) if (dumps[i].frame == cur_frame && r_mem_data && r_mem_size) {
        static const struct { unsigned id; const char *ext; } ids[] = { {0x100, "ram"}, {0x102, "vram"}, {0x103, "pal"}, {0x104, "nvram"} };
        for (int k = 0; k < 4; k++) {
            void *m = r_mem_data(ids[k].id); size_t n = r_mem_size(ids[k].id);
            char p[512]; snprintf(p, sizeof p, "%s.%s", dumps[i].path, ids[k].ext);
            FILE *f = m && n ? fopen(p, "wb") : NULL;
            if (f) { fwrite(m, 1, n, f); fclose(f); }
        }
    }
    if (every && cur_frame % every == 0) {
        char p[512]; snprintf(p, sizeof p, "%s%06d.ppm", every_prefix, cur_frame); write_ppm(p);
    }
}
static FILE *wavf;   /* --raw file: interleaved s16 stereo at the core's rate */
static void audio(int16_t l, int16_t r) { if (wavf) { int16_t b[2] = { l, r }; fwrite(b, 2, 2, wavf); } }
static size_t audio_batch(const int16_t *d, size_t n) { if (wavf) fwrite(d, 4, n, wavf); return n; }
static void poll(void) {}
static int16_t state(unsigned port, unsigned dev, unsigned idx, unsigned id)
{
    if (port != 0 || dev != RETRO_DEVICE_JOYPAD || idx != 0) return 0;
    unsigned m = 0;
    for (int i = 0; i < npresses; i++)
        if (cur_frame >= presses[i].frame && cur_frame < presses[i].frame + 6) m |= presses[i].mask;
    return (m >> id) & 1;
}

static void parse_press(const char *s)
{
    if (npresses >= 64) return;
    int f = atoi(s); const char *k = strchr(s, ':'); if (!k) return;
    unsigned m = 0; bool dir = false;
    for (k++; *k; k++) {
        if (*k == '+') { dir = true; continue; }
        if (dir) switch (*k) {
            case 'u': m |= 1u << J_UP; break;   case 'd': m |= 1u << J_DOWN; break;
            case 'l': m |= 1u << J_LEFT; break; case 'r': m |= 1u << J_RIGHT; break;
        } else switch (*k) {                     /* Neo Geo keys as in the Geolith mapping */
            case 's': m |= 1u << J_START; break; case 'a': m |= 1u << J_B; break;
            case 'b': m |= 1u << J_A; break;     case 'c': m |= 1u << J_Y; break;
            case 'd': m |= 1u << J_X; break;     case 'e': m |= 1u << J_SELECT; break;
        }
    }
    presses[npresses].frame = f; presses[npresses].mask = m; npresses++;
}

#define SYM(v, n) do { *(void **)&v = dlsym(h, n); if (!v) { fprintf(stderr, "symbol missing: %s\n", n); return 1; } } while (0)

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <core.so> <game> --sys DIR --frames N [--press F:k] [--shot F:x.ppm] "
                        "[--every K:prefix] [--dump F:prefix] [--hashlog file] [--opt k=v]\n", argv[0]);
        return 2;
    }
    int frames = 600;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--sys") && i + 1 < argc) sysdir = argv[++i];
        else if (!strcmp(argv[i], "--raw") && i + 1 < argc) wavf = fopen(argv[++i], "wb");
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--press") && i + 1 < argc) parse_press(argv[++i]);
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc && nshots < 64) {
            char *a = argv[++i], *c = strchr(a, ':'); if (!c) continue;
            shots[nshots].frame = atoi(a); shots[nshots].path = c + 1; nshots++;
        } else if (!strcmp(argv[i], "--dump") && i + 1 < argc && ndumps < 16) {
            char *a = argv[++i], *c = strchr(a, ':'); if (!c) continue;
            dumps[ndumps].frame = atoi(a); dumps[ndumps].path = c + 1; ndumps++;
        } else if (!strcmp(argv[i], "--every") && i + 1 < argc) {
            char *a = argv[++i], *c = strchr(a, ':'); if (!c) continue;
            every = atoi(a); every_prefix = c + 1;
        } else if (!strcmp(argv[i], "--hashlog") && i + 1 < argc) hashlog = fopen(argv[++i], "w");
        else if (!strcmp(argv[i], "--opt") && i + 1 < argc && nopts < 64) {
            char *a = argv[++i], *e = strchr(a, '='); if (!e) continue;
            snprintf(opts[nopts].k, 64, "%.*s", (int)(e - a), a); snprintf(opts[nopts].v, 64, "%s", e + 1); nopts++;
        }
    }
    void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "%s\n", dlerror()); return 1; }
    SYM(r_init, "retro_init"); SYM(r_deinit, "retro_deinit"); SYM(r_run, "retro_run");
    SYM(r_set_env, "retro_set_environment"); SYM(r_set_video, "retro_set_video_refresh");
    SYM(r_set_audio, "retro_set_audio_sample"); SYM(r_set_audio_batch, "retro_set_audio_sample_batch");
    SYM(r_set_poll, "retro_set_input_poll"); SYM(r_set_state, "retro_set_input_state");
    SYM(r_get_av, "retro_get_system_av_info"); SYM(r_load, "retro_load_game");
    *(void **)&r_mem_data = dlsym(h, "retro_get_memory_data"); *(void **)&r_mem_size = dlsym(h, "retro_get_memory_size");

    r_set_env(env); r_init();
    r_set_video((void *)video); r_set_audio((void *)audio); r_set_audio_batch((void *)audio_batch);
    r_set_poll((void *)poll); r_set_state((void *)state);
    struct retro_game_info gi = { argv[2], NULL, 0, NULL };
    if (!r_load(&gi)) { fprintf(stderr, "could not load game: %s\n", argv[2]); return 1; }
    struct retro_system_av_info av; r_get_av(&av);
    fprintf(stderr, "lr_harness: %ux%u, %.4f Hz\n", av.g.bw, av.g.bh, av.t.fps);
    for (cur_frame = 0; cur_frame < frames; cur_frame++) r_run();
    if (hashlog) fclose(hashlog);
    r_deinit();
    return 0;
}
