/* Neo Geo Launcher - frontend + frame loop (Neo Geo CD and cartridge sets).
 * Usage: neogeo-launcher                     library frontend (gui.cpp)
 *        neogeo-launcher <disc.cue|disc.chd|set.zip|game.neo> [options]
 *   --bios <file>        CD BIOS data tables; auto-detected near CD images by default
 *   --save-dir <dir>     memory card directory (default: ~/.local/share/neogeo-launcher)
 *   --no-card            start without a memory card
 *   --lo <000-lo.lo>     exact zoom table (generated otherwise)
 *   --scale N            window scale (default 3)
 *   --fullscreen         start in fullscreen (F11 and Alt+Enter toggle)
 *   In the window: Esc/F1 or Select+Start on a gamepad opens the menu (shader, video, audio, game settings).
 *   --trace              HLE/hardware log
 *   --headless N         run N frames without a window
 *   --shot F:file.ppm    screenshot at frame F (may be repeated)
 *   NGL_POKE=addr@frame[=value16]  test: write through the CPU path (code overwrite)
 *   NGL_RANDOM_INPUT=seed  test: reproducible random input (coverage); r<seed>: a player who gets on, see random_input
 *   --shot-every K:prefix  screenshot of every K-th frame to prefixNNNNNN.ppm (comparison runs)
 *   --wav file.wav       record audio in headless mode
 *   --dip I=V            set any soft DIP list option I (0-9) to value V
 *   --count I=V          set soft DIP count setting I (0-1) to value V
 *   --region jp|us|eu    BIOS region (language, censorship; default jp)
 *   --print-dips         print the game's soft DIP settings (names from the ROM) and exit
 *   Windowed games also read region and soft DIPs from the launcher settings (settings.h).
 *   --dump F:prefix      at frame F save RAM (prefix.ram), VRAM (.vram), sprite RAM (.spr), palette (.pal)
 *   --recomp <lib.so>    load statically recompiled game code (see tools/recomp_ngcd.py); without it
 *                        ~/.cache/neogeo-launcher/recomp/<disc-id>/game.so is used
 *   --interpreter        ignore translated code (reference mode)
 *   --no-auto-recomp     do not build a missing game library in the background and do not learn
 *   --learn <dir>        collect interpreter entries and unknown program files in dir/learned.txt
 *                        (automatic in windowed mode with a cached library)
 *   --print-id           print the disc/set id and exit
 *   --print-wait         print the bus wait states (P-ROM, bank window, card) and exit (translator)
 *   --verify             check every native block against the interpreter (slow)
 *   --aot-strict-68k     headless only: require an AOT entry for every game 68000 instruction
 *   --profile <file>     log loads and interpreter entries for the recompiler
 *   --export-prg <dir>   store loaded program files for the recompiler
 *   --extract-prg <dir>  store all program files (*.PRG, *.ACM) and IPL.TXT of the disc and exit
 *   --extract-disc-file <name> <path>  copy a named CD file without booting the game
 *   --list-disc-files    print the names and sizes of the files on the disc and exit
 *   --extract-cart-program <path>    write decoded P-ROM and list static bank windows
 *   --extract-z80-program <path>     write the cartridge Z80 program (whole M1 ROM as loaded)
 *   --export-neo <file>  write the loaded cartridge as a .neo file (reference runs with Geolith) and exit
 *   --press F:KEYS       press keys from frame F for 6 frames (s=start, a,b,c,d, U,D,L,R, o=coin)
 *   --mvs / --aes        cartridge in arcade mode (MVS: coins, credits, title) or home mode (default: settings)
 *   --four-player / --two-player  select the board for Kizuna Encounter
 *   --free-play 0|1      arcade mode: start without credits (default: settings, on)
 *   --cpu-speed PERCENT  68000 overclock, 100-400 (default: game settings, 100 = original) */
#include "ngcd.h"
#include "savestate.h"
#ifndef NGL_AOT_ONLY_68K
#include "m68k.h"
#endif
#include "recomp_rt.h"
#include "input.h"
#include "ag_ways.h"
#include "platform.h"
#include "ag_paths.h"
#include "ngl_net.h"

#define NGL_EXIT_QUIT_ALL 10   /* exit status: the library (gui.cpp) quits as well */
#include "side_helper.h"
#define SDL_MAIN_HANDLED       /* our own main() on Windows too (no SDL2main) */
#include <SDL.h>
#include "devices.h"
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <sys/wait.h>
#endif
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static NGCD machine;
int ngl_int_carry;
static int ngl_int_seg;                  /* interpreter: start of the running segment in the line */
int ngl_seg_break;
int ngl_cyc_line = M68K_CYC_PER_LINE;   /* the 68000's own cycles per line (overclock), see ngcd.h */
void ngl_set_cpu_speed(int percent)
{
    if (percent < 100) percent = 100;
    if (percent > 400) percent = 400;
    ngl_cyc_line = M68K_CYC_PER_LINE * percent / 100;
}
/* Interrupt acknowledge on cartridge systems: the board answers with VPA (autovector), so the 68000 waits for its
   E clock (clock / 10, free running since reset); the handler starts on a fixed E phase. Measured on fx68k (the
   cycle exact 68000 of the MiSTer cores): 44 + ((5 - b) mod 10) cycles, b = instruction boundary in cycles since
   reset. The Neo Geo CD answers with a vector (DTACK): always 44. pos = boundary within the line in the 68000's
   own cycles. */
int ngl_irq_wait_cycles(int pos)
{
    if (ng->sys != SYS_AES) return 0;
    int64_t b = ((int64_t)ng->frame * LINES_PER_FRAME + ng->vpos) * ngl_cyc_line + pos;
    int w = (int)((5 - b) % 10);
    return w < 0 ? w + 10 : w;
}
/* Bus wait states of the cartridge (C1: ROMWAIT for the P-ROM $000000-$0FFFFF, PWAIT for the bank window
   $200000-$2FFFFF, memory card $800000-$BFFFFF always 1). The boards differ; values per set as in the MiSTer
   core's romsets.xml (rom_wait / p_wait), all other sets full speed. Counted per bus cycle by Musashi
   (m68kcpu.c) and the translated code (bus.h, emit.c), checked against fx68k with wait states. */
static const struct { const char *set; unsigned char rom, port; } cart_waits[] = {
    { "kof94", 1, 1 }, { "ncombat", 1, 0 }, { "ncommand", 1, 0 },
    { "fatfury3", 0, 1 }, { "kof95h", 0, 1 }, { "kof96h", 0, 1 }, { "kof97", 0, 1 }, { "rbff2", 0, 1 },
    { "kof98h", 0, 1 }, { "kof99", 0, 1 }, { "kof2000", 0, 1 }, { "kof2000n", 0, 1 }, { "kof2001h", 0, 1 },
};
int ngl_wait_rom, ngl_wait_port, ngl_wait_card;
#ifdef NGL_AOT_ONLY_68K
unsigned char ngl_wz[16];   /* wait table used by the translated bus helpers */
#else
void ngl_wait_set(const unsigned char wz[16]);
#endif
static void ngl_wait_setup(const char *set, bool cart)
{
    unsigned char wz[16] = { 0 };
    ngl_wait_rom = ngl_wait_port = 0;
    ngl_wait_card = cart ? 1 : 0;
    for (size_t i = 0; cart && i < sizeof cart_waits / sizeof cart_waits[0]; i++)
        if (!strcasecmp(set, cart_waits[i].set)) { ngl_wait_rom = cart_waits[i].rom; ngl_wait_port = cart_waits[i].port; }
    wz[0] = (unsigned char)ngl_wait_rom; wz[2] = (unsigned char)ngl_wait_port;
    for (int i = 8; i < 12; i++) wz[i] = (unsigned char)ngl_wait_card;
#ifdef NGL_AOT_ONLY_68K
    memcpy(ngl_wz, wz, sizeof ngl_wz);
#else
    ngl_wait_set(wz);   /* also updates the interpreter's fast-path flag */
#endif
}
#ifndef NGL_AOT_ONLY_68K
int ngl_musashi_boundary_pos(void);
int ngl_irq_boundary_pos(void)   /* Musashi is taking an interrupt (interpreter, or a section of it) */
{
    return (recomp_active() ? recomp_line_now() : ngl_int_seg + ngl_int_carry) + ngl_musashi_boundary_pos();
}
#endif

/* ngl_int_seg / ngl_int_carry and the recompiler's line counters are in the 68000's own cycles */
int ngl_line_pos(void)
{
#ifndef NGL_AOT_ONLY_68K
    if (!recomp_active()) return ngl_pos_of(ngl_int_seg + ngl_int_carry + ngl_musashi_insn_pos());
#endif
    return ngl_pos_of(recomp_line_pos());
}
void ngl_seg_request_break(void)
{
    ngl_seg_break = 1;
#ifndef NGL_AOT_ONLY_68K
    if (!recomp_active()) { m68k_end_timeslice(); return; }
#endif
    recomp_request_exit();
}
NGCD *ng = &machine;
double ngl_master_clock = MASTER_CLOCK_HOME;
bool ngl_mvs, ngl_free_play = true;
bool ngl_ftc1b;
uint8_t ngl_in_coin, ngl_in_p3, ngl_in_p4;
uint8_t ngl_sram[0x10000];
bool ngl_sram_locked;
char ngl_game_name[128];

void port_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

static uint32_t framebuf[SCREEN_W * SCREEN_H];

/* ---------- automation (tests) ------------------------------------------ */
typedef struct { uint64_t frame; char path[256]; } Shot;
typedef struct { uint64_t frame; uint8_t p1, st, coin; } Press;
static Shot shots[32]; static int nshots;
static unsigned shot_every; static char shot_prefix[256];
static Shot dumps[16]; static int ndumps;
static Press presses[64]; static int npresses;

static void save_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    if (video_wide_margin > 0) {   /* ArcadeRecomp, the wider view: the picture with its extra columns */
        int w = video_wide_w;
        fprintf(f, "P6\n%d %d\n255\n", w, SCREEN_H);
        for (int y = 0; y < SCREEN_H; y++)
            for (int x = 0; x < w; x++) {
                /* (a picture the window shows as the game made it: that one, between two plain sides) */
                const int own = x - (w - SCREEN_W) / 2;
                uint32_t c = video_wide_live ? video_wide_fb[y * w + x] : own >= 0 && own < SCREEN_W ? framebuf[y * SCREEN_W + own] : 0x404058;
                uint8_t px[3] = { (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c };
                fwrite(px, 1, 3, f);
            }
        fclose(f);
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
        uint8_t px[3] = { (uint8_t)(framebuf[i] >> 16), (uint8_t)(framebuf[i] >> 8), (uint8_t)framebuf[i] };
        fwrite(px, 1, 3, f);
    }
    fclose(f);
}

static void parse_press(const char *s)
{
    if (npresses >= 64) return;
    Press *p = &presses[npresses++];
    p->frame = strtoull(s, NULL, 10);
    const char *k = strchr(s, ':');
    for (k = k ? k + 1 : ""; *k; k++) {
        switch (*k) {
        case 's': p->st |= ST_P1START; break;
        case 'o': p->coin |= 1; break;   /* coin slot 1 (arcade mode) */
        case 'a': p->p1 |= IN_A; break;
        case 'b': p->p1 |= IN_B; break;
        case 'c': p->p1 |= IN_C; break;
        case 'd': p->p1 |= IN_D; break;
        case 'U': p->p1 |= IN_UP; break;
        case 'D': p->p1 |= IN_DOWN; break;
        case 'L': p->p1 |= IN_LEFT; break;
        case 'R': p->p1 |= IN_RIGHT; break;
        }
    }
}

/* ---------- background recompilation ------------------------------------
 * Starts tools/recomp_ngcd.py as a separate process; the result is used automatically on the next start.
 * Script: source tree ../../tools, installed ../share/neogeo-launcher/tools, Windows package tools/ next to the
 * .exe. Python: python3 from the system, on Windows the bundled python/python.exe. A lock file prevents double
 * starts (removed by the script, and on Linux also by the helper process). */
static void mkdirs(const char *path)
{
    char d[1100];
    snprintf(d, sizeof d, "%s", path);
    for (char *p = d + 1; *p; p++)
        if (*p == '/' && p[-1] != ':') { *p = 0; plat_mkdir(d); *p = '/'; }
    plat_mkdir(d);
}

/* the translator's script (or a file beside it: ngl_library_fresh) */
static bool translator_script(char *out, size_t n)
{
    const char *cand[] = { "%s/../../tools/recomp_ngcd.py", "%s" AG_INSTALLED AG_TOOLS "/recomp_ngcd.py",
                           "%s" AG_TOOLS "/recomp_ngcd.py" };
    for (int i = 0; i < 3; i++) {
        snprintf(out, n, cand[i], plat_exe_dir());
        FILE *f = fopen(out, "r");
        if (f) { fclose(f); return true; }
    }
    out[0] = 0;
    return false;
}

/* Is the prepared game in dir (".../recomp/<id>") of today's rules? A game with a table of its own limits (tools/limits/<id>.txt)
   is prepared anew when that table is another one, the others are not. */
bool ngl_library_fresh(const char *dir)
{
    char path[1200], script[1100];
    int gen = 1; unsigned have = 0; uint32_t want = 0;
    snprintf(path, sizeof path, "%s/generation.txt", dir);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    if (fscanf(f, "%d limits %x", &gen, &have) < 1) gen = 1;
    fclose(f);
    if (gen != NGL_LIB_GENERATION) return false;
    const char *id = dir;
    for (const char *p = dir; *p; p++) if ((*p == '/' || *p == '\\') && p[1]) id = p + 1;
    if (translator_script(script, sizeof script) && strrchr(script, '/')) {
        snprintf(path, sizeof path, "%.*s/limits/%s.txt", (int)(strrchr(script, '/') - script), script, id);
        if ((f = fopen(path, "rb"))) {
            want = 2166136261u;                                  /* (as limits_table in recomp_ngcd.py) */
            for (int c; (c = fgetc(f)) != EOF; ) if (c != '\r') want = (want ^ (uint32_t)c) * 16777619u;
            fclose(f);
        }
    }
    return have == want;
}

/* argv of the translator for disc (learn: incremental); buf holds the strings. NULL if not installed. */
const char **ngl_translator_argv(const char *disc, bool learn, const char *board, char buf[2][1100], const char *argv[8])
{
    const char *ed = plat_exe_dir();
    plat_setenv("NGL_LAUNCHER_EXE", plat_exe_path());   /* ArcadeRecomp: the translator starts THIS program, whatever its file is called */
    if (!translator_script(buf[1], sizeof buf[1])) return NULL;
    plat_setenv("NGL_BIN_DIR", ed);  /* use the matching launcher and translator in out-of-tree builds */
#ifdef _WIN32
    snprintf(buf[0], 1100, "%s" AG_PYTHON, ed);
#else
    snprintf(buf[0], 1100, "python3");
#endif
    int n = 0;
    argv[n++] = buf[0]; argv[n++] = "-I"; argv[n++] = buf[1]; argv[n++] = disc;
    if (learn) argv[n++] = "--learn";
    else argv[n++] = "--media-only";
    if (board) argv[n++] = board;
    argv[n] = NULL;
    return argv;
}

#ifdef NGL_AOT_ONLY_68K
static bool current_library(const char *lib)
{
    char dir[1100];
    snprintf(dir, sizeof dir, "%.*s", (int)(strrchr(lib, '/') - lib), lib);
    return ngl_library_fresh(dir) && !access(lib, F_OK);
}

/* A direct launch (e.g. from Steam) has no library window to manage the queue. */
static bool translate_before_play(const char *disc, const char *lib)
{
    char dir[1024], lock[1100], logp[1100], buf[2][1100];
    const char *argv[8];
    const char *board = cart_settings_set() ? (ngl_ftc1b ? "--four-player" : "--two-player") : NULL;
    if (!ngl_translator_argv(disc, false, board, buf, argv)) {
        fprintf(stderr, "Cannot find the translator\n");
        return false;
    }
    snprintf(dir, sizeof dir, "%.*s", (int)(strrchr(lib, '/') - lib), lib);
    mkdirs(dir);
    snprintf(lock, sizeof lock, "%s/.running", dir);
    snprintf(logp, sizeof logp, "%s/recomp.log", dir);
    FILE *lf = fopen(lock, "wx");
    if (!lf) {
        fprintf(stderr, "Translation already running or cache not writable: %s\n", dir);
        return false;
    }
    fclose(lf);
    port_log("Translating before launch (log: %s)\n", logp);
    plat_proc *proc = plat_spawn(argv, logp, PLAT_NO_WINDOW);
    int status = -1;
    if (proc) { if (!plat_wait(proc, &status)) status = -1; plat_free(proc); }
    remove(lock);
    if (status) fprintf(stderr, "Translation failed, see %s\n", logp);
    return !status;
}
#else
static void start_background_recomp(const char *disc, const char *lib_path, bool learn)
{
    char lock[1100], dir[1024], logp[1100], buf[2][1100];
    const char *argv[8];
    const char *board = cart_settings_set() ? (ngl_ftc1b ? "--four-player" : "--two-player") : NULL;
    if (!ngl_translator_argv(disc, learn, board, buf, argv)) return;
    snprintf(dir, sizeof dir, "%s", lib_path);
    char *slash = strrchr(dir, '/');
    if (!slash) return;
    *slash = 0;
    mkdirs(dir);
    snprintf(lock, sizeof lock, "%s/.running", dir);
    if (!access(lock, F_OK)) { port_log("recompilation already running\n"); return; }
    FILE *lf = fopen(lock, "w"); if (lf) fclose(lf);
    snprintf(logp, sizeof logp, "%s/recomp.log", dir);
#ifdef _WIN32
    plat_proc *p = plat_spawn(argv, logp, PLAT_DETACH | PLAT_NO_WINDOW);   /* keeps running after the game */
    if (!p) { remove(lock); return; }
    plat_free(p);
#else
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (!freopen(logp, "w", stdout) || !freopen(logp, "a", stderr)) _exit(1);
        pid_t c = fork();
        if (c == 0) { execvp(argv[0], (char *const *)argv); _exit(127); }
        int st; waitpid(c, &st, 0);
        remove(lock);
        _exit(0);
    }
#endif
    port_log("%s started in the background (log: %s)\n", learn ? "Incremental translation" : "Recompilation", logp);
}

#endif

/* Test: NGL_RANDOM_INPUT=seed - reproducible random input (new every 8 frames), for coverage tests of the
 * recompiled code beyond the training scenario (headless and windowed). */
static uint32_t rnd, rin; static uint8_t rst; static int rinit; static bool rrun;
void main_state(ngstate_t *s)   /* save states: the test input generator, so a loaded run gets the same input */
{
    ST_IO(s, rnd); ST_IO(s, rin); ST_IO(s, rst); ST_IO(s, rinit);
}

static void random_input(void)
{
    if (!rinit) {
        rinit = 1;
        const char *e = getenv("NGL_RANDOM_INPUT");
        rrun = e && *e == 'r';
        rnd = e ? (uint32_t)strtoul(e + rrun, NULL, 0) : 0;
        /* xorshift needs rnd != 0; spread even values instead of "| 1" (otherwise 2/3, 4/5 ... would be the
         * same sequence); odd values stay unchanged */
        if (rnd && !(rnd & 1)) rnd = rnd * 0x9E3779B9u | 1;
    }
    if (!rnd) return;
    if (ng->frame % 8 == 0) {
        rnd ^= rnd << 13; rnd ^= rnd >> 17; rnd ^= rnd << 5;
        rin = rnd & 0xFF;                               /* directions + A-D */
        if ((rin & 0x03) == 0x03) rin &= ~0x03u;        /* not up+down */
        if ((rin & 0x0C) == 0x0C) rin &= ~0x0Cu;        /* not left+right */
        rst = (rnd >> 8) % 16 == 0 ? ST_P1START : 0;    /* start now and then */
        if (rrun) {                                     /* to the right most of the time, jumping, sometimes back or up */
            int d = (rnd >> 12) % 16;
            rin = (uint32_t)((d < 11 ? IN_RIGHT : d < 13 ? IN_LEFT : 0) | (d == 5 || d == 14 ? IN_UP : d == 15 ? IN_DOWN : 0)
                             | ((rnd >> 16) % 3 == 0 ? IN_B : 0) | ((rnd >> 20) % 8 == 0 ? IN_C : 0) | ((rnd >> 24) % 8 == 0 ? IN_D : 0));
        }
    }
    ng->in_p1 = (uint8_t)rin; ng->in_status = rst;
    if (rrun && ng->frame % 8 < 4) ng->in_p1 |= IN_A;       /* and shooting */
}

/* ---------- raster timer ---------------------------------------------------
 * The LSPC counts the timer with the 6 MHz pixel clock, whether its interrupt is enabled or not, and raises
 * the interrupt R+1 pixels after loading the reload value R (lspc_timer.v of the MiSTer core, transcribed
 * from the LSPC2 die by Furrtek: counter loaded with ~R counts up, the carry raises the interrupt and, in
 * mode bit 7, reloads). Lines start where the line counter steps (pixel counter $100), which is also where
 * VBlank starts (BNK, line $1F0). Reloads: writing REG_TIMERLOW (mode bit 5) loads 2 pixels after the write
 * (E10/E20/E32); at VBlank (mode bit 6) at the next fall of pixel counter bit 8 plus the K18/E16/E36/E46
 * stages, 271 pixels into the first VBlank line. The interrupt reaches the 68000 one pixel after the counter
 * expires (IPL latch). Checked against a Verilator simulation of the core (tools/lspc_sim). ng->timer_count holds the pixels from the start of the
 * current line until the counter expires; the 68000 runs up to each expiry, so the interrupt arrives
 * within the line as on the hardware (12 MHz: 2 cycles per pixel). */
#define TIMER_VBL_RELOAD_PX 271

/* 68000 up to line position pos; the interpreter splits like recomp_run_to */
static void run_68k_to(int pos)
{
    pos = ngl_raw_of(pos);
#ifndef NGL_AOT_ONLY_68K
    if (!recomp_active()) {
        int run = pos - ngl_int_seg - ngl_int_carry;
        int used = run > 0 ? m68k_execute(run) : 0;
        int p = ngl_int_seg + ngl_int_carry + used;
        if (p >= pos) { ngl_int_seg = pos; ngl_int_carry = p - pos; }
        else { ngl_int_seg = p; ngl_int_carry = 0; }        /* stopped early (ngl_seg_break) */
        return;
    }
#endif
    recomp_run_to(pos);
}

static uint32_t current_68k_pc(void)
{
#ifndef NGL_AOT_ONLY_68K
    if (!recomp_active()) return m68k_get_reg(NULL, M68K_REG_PC);
#endif
    return recomp_current_pc();
}

static int line_now_raw(void) { return recomp_active() ? recomp_line_now() : ngl_int_seg + ngl_int_carry; }
static int line_now(void) { return ngl_pos_of(line_now_raw()); }

static void run_line_68k(int line)
{
    if (recomp_active()) recomp_line_begin();
    ngl_int_seg = 0;
    video_line_begin();
    bool vbl_reload = line == VBLANK_LINE;
    for (;;) {
        int ev = M68K_CYC_PER_LINE;
        int64_t t = (ng->timer_count + 1) * 2;     /* the interrupt line follows one pixel later */
        if (t < ev) ev = t < 0 ? 0 : (int)t;
        if (vbl_reload && TIMER_VBL_RELOAD_PX * 2 < ev) ev = TIMER_VBL_RELOAD_PX * 2;
        ngl_seg_break = 0;
        run_68k_to(ev);
        ngl_seg_break = 0;
        if (ngl_hold_hit) wide_side_hold();
        int now = line_now();
        if (vbl_reload && TIMER_VBL_RELOAD_PX * 2 <= now) {
            vbl_reload = false;
            if (ng->lspc_mode & 0x40) ng->timer_count = TIMER_VBL_RELOAD_PX + (int64_t)ng->timer_reload + 1;
        }
        if ((ng->timer_count + 1) * 2 <= now) {
            if (ng->lspc_mode & 0x10) {
                video_log_irq((int)ng->timer_count + 1);
                ng->irq_pending |= 1 << IRQ_TIMER;  /* raster timer: level 3, vector $64 */
                cpu_update_irq();
            }
            /* without auto reload the 32-bit counter wraps and expires again after 2^32 pixels */
            ng->timer_count += (ng->lspc_mode & 0x80) ? (int64_t)ng->timer_reload + 1 : (int64_t)1 << 32;
        }
        if (now >= M68K_CYC_PER_LINE && (ng->timer_count + 1) * 2 > now && !vbl_reload) break;
    }
    /* the overhang into the next line counts from the line end, also when the last segment ended earlier */
    if (!recomp_active()) ngl_int_carry = line_now_raw() - ngl_cyc_line;
    ng->timer_count -= 384;
}

/* ---------- one frame ---------------------------------------------------- */
/* ArcadeRecomp. ngl_no_draw: a frame that is only run again after a rollback is not drawn (the picture is no
   part of the machine's state: sprite lists and line buffers are made anew within every frame).
   NGL_PROFILE=1: where a frame's time goes - 68000, sound (Z80 and YM2610), drawing. */
static bool ngl_no_draw;
extern int ngl_prof_sound; extern double ngl_prof_ym_ms;   /* sound.cpp */
static int prof_on = -1;
static double prof_ms[3], prof_side;
static long prof_frames;
static inline double prof_now(void)
{
    struct timespec ts; timespec_get(&ts, TIME_UTC);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

/* ArcadeRecomp, the wider view (wide_side.c): lines from..to-1 of a frame with the 68000 alone. Nothing is drawn, the
   sound half stands still and nothing is written to disk; the caller puts the machine back afterwards. */
bool ngl_quiet;
void ngl_quiet_lines(int from, int to)
{
    bool waits = recomp_waits(true);
    for (int line = from; line < to; line++) {
        ng->vpos = line;
        /* the game waits for its next interrupt, and there is none in this line: nothing would happen in it */
        if (waits && line != VBLANK_LINE && line != VBLANK_LINE + 1 && !ng->irq_pending && (ng->timer_count + 1) * 2 > M68K_CYC_PER_LINE) {
            video_line_begin();
            recomp_skip_line();
            ng->timer_count -= 384;
            hle_watchdog_line();
            continue;
        }
        if (line == VBLANK_LINE) {
            ng->irq_pending |= 1 << IRQ_VBLANK;
            if (ng->lspc_mode & 0x40) ng->timer_count = ng->timer_reload + 1;
            cpu_update_irq();
        }
        run_line_68k(line);
        hle_watchdog_line();
        waits = recomp_waits(false);
    }
    if (to < LINES_PER_FRAME) return;
    video_end_frame();
    hle_frame();
    ng->frame++;
}

/* the game's own limits, moved outwards by what the wider view shows (recomp_rt.h). They belong to a frame as its controls
   do: set before it, the same when it is run again.
   NGL_LIMITS: a test. A number: always so much at both sides; a,b,c,d: each group its own; view: what the wider picture shows */
static int limits_now[NGL_LIMITS];           /* what this program's picture asks for */
static void limits_all(int left, int right) { for (int i = 0; i < NGL_LIMITS; i += 2) { limits_now[i] = left; limits_now[i + 1] = right; } }

/* Games whose stage ends where the arcade's camera stops: there the wider picture stands still at the end and shows more at the
   other side. How far that is, the game's own words say (its camera, and the least and the most of it on this stage), so it goes
   dot by dot with the camera and is the same for both sides of a match: only the columns themselves are agreed.
   scene: this word is 0 while there is neither a stage nor a menu (what runs the camera has no address in the game's program): in the
   opening and the title, drawn for the screen of 320 and with nothing to show beside it (video_wide_scene). */
static const struct { uint32_t game, at, least, most, scene; } limits_ends[] = {
    { 0xA074C03D, 0x10B082, 0x10B156, 0x10B15A, 0x10B0B2 },   /* The King of Fighters '97 */
    { 0xF289A3F0, 0x10B082, 0x10B156, 0x10B15A, 0x10B0B2 },   /* The King of Fighters '97 Plus */
};
static int limits_end(void)
{
    static int k = -2;
    if (k == -2) { k = -1; for (int i = 0; i < (int)(sizeof limits_ends / sizeof *limits_ends); i++) if (limits_ends[i].game == cart_id()) k = i; }
    return k;
}
extern uint8_t *ngl_ram;                      /* (recomp_rt.c) */
static int limits_word(uint32_t a) { return (int16_t)(ngl_ram[a] << 8 | ngl_ram[a + 1]); }
int video_wide_scene(void) { const int k = limits_end(); return k < 0 ? 1 : limits_word(limits_ends[k].scene) ? 2 : 0; }
static void limits_set(const int *m)
{
    const int k = limits_end();
    if (k < 0 || !(m[0] + m[1])) { ngl_limits_set(m); return; }
    const int at = limits_word(limits_ends[k].at);
    int l = at - limits_word(limits_ends[k].least), r = limits_word(limits_ends[k].most) - at, both = m[0] + m[1], out[NGL_LIMITS];
    if (l < 0) l = 0;
    if (r < 0) r = 0;
    if (l < both / 2) r = r < both - l ? r : both - l;
    else if (r < both / 2) l = l < both - r ? l : both - r;
    else l = r = both / 2;
    for (int i = 0; i < NGL_LIMITS; i += 2) { out[i] = l; out[i + 1] = r; }
    ngl_limits_set(out);
}

/* Before a frame: as far as the stage is shown at each side. The picture may be the old one for a moment (a flash, a door):
   what is out there then stays for so long */
#define LIMITS_KEEP 180
static void limits_view(bool wanted)
{
    static int without;
    int left = 0, right = 0;
    if (wanted && ngl_limits_there()) video_wide_sides(&left, &right);
    if (limits_end() >= 0) left = right = (left + right) / 2;
    if (left || right || !wanted || ++without > LIMITS_KEEP) { limits_all(left, right); without = 0; }
}

static int limits_given = -1;                /* NGL_LIMITS: 1 numbers, 2 view */
static bool limits_agreed;                   /* a match: what both sides agreed on counts, for the test too */
static void limits_test(void)
{
    if (limits_given < 0) {
        const char *e = getenv("NGL_LIMITS");
        int m[4];
        limits_given = e && *e ? *e == 'v' ? 2 : 1 : 0;
        if (limits_given == 1) {
            const int n = sscanf(e, "%d,%d,%d,%d", &m[0], &m[1], &m[2], &m[3]);
            for (int g = 0; g < 4; g++) limits_now[2 * g] = limits_now[2 * g + 1] = m[g < n ? g : 0];
        }
    }
    if (limits_given == 2 && !ngl_no_draw) limits_view(true);
    if (limits_given && !limits_agreed) limits_set(limits_now);
}

/* A match: both sides must move the limits by the same in the same frame. Each says with its controls what its picture shows
   (four bits that no control uses), and the smaller of the two holds; one that shows the old picture, or keeps the
   arcade's limits, says nothing: then they are the arcade's. */
#define NET_LIMITS_SHIFT NGI_AB                                  /* (the keys for two and three buttons are resolved before: player_bits) */
#define NET_LIMITS_BITS (15u << NET_LIMITS_SHIFT)
static const uint8_t net_limits[4] = { 0, 39, 53, 106 };
static unsigned net_limits_say(void)
{
    unsigned level[2] = { 0, 0 };
    for (int e = 0; e < 2; e++) while (level[e] < 3 && limits_now[e] >= net_limits[level[e] + 1]) level[e]++;
    return (level[0] | level[1] << 2) << NET_LIMITS_SHIFT;
}
static void net_limits_set(unsigned b1, unsigned b2)
{
    int m[NGL_LIMITS];
    for (int e = 0; e < 2; e++) {
        const unsigned l1 = b1 >> (NET_LIMITS_SHIFT + 2 * e) & 3, l2 = b2 >> (NET_LIMITS_SHIFT + 2 * e) & 3;
        for (int g = 0; g < NGL_LIMITS; g += 2) m[g + e] = net_limits[l1 < l2 ? l1 : l2];
    }
    limits_agreed = true;
    limits_set(m);
}

static void run_frame(void)
{
    limits_test();
    if (prof_on < 0) { prof_on = getenv("NGL_PROFILE") != NULL; ngl_prof_sound = prof_on; }
    double t0 = 0, t1 = 0, t2 = 0;
    const double began = prof_now();
    wide_side_frame(!ngl_no_draw);
    if (prof_on) prof_side += wide_side_ms();
    for (int line = 0; line < LINES_PER_FRAME; line++) {
        ng->vpos = line;
        if (line == VBLANK_LINE) {
            wide_side_vblank();
            ng->irq_pending |= 1 << IRQ_VBLANK; /* VBlank: level 1, vector $68 */
            if (ng->lspc_mode & 0x40) ng->timer_count = ng->timer_reload + 1;
            cpu_update_irq();
        }
        if (prof_on) t0 = prof_now();
        run_line_68k(line);
        {   /* diagnostics: NGL_LINELOG=file logs the PC at the end of each line */
            static FILE *ll; static int ll_init;
            if (!ll_init) { ll_init = 1; const char *e = getenv("NGL_LINELOG"); if (e) ll = fopen(e, "w"); }
            if (ll) fprintf(ll, "%llu %d %06x %d\n", (unsigned long long)ng->frame, line,
                            current_68k_pc(),
                            recomp_active() ? recomp_overshoot() : ngl_int_carry);
        }
        if (hle_watchdog_line()) {
#ifndef NGL_AOT_ONLY_68K
            if (!recomp_active()) ngl_int_carry += m68k_execute(1);
#endif
        }
        if (prof_on) t1 = prof_now();
        sound_run_line();
        if (prof_on) t2 = prof_now();
        if (!ngl_no_draw) video_line_end(line, framebuf);
        if (prof_on) { prof_ms[0] += t1 - t0; prof_ms[1] += t2 - t1; prof_ms[2] += prof_now() - t2; }
    }
    video_end_frame();
    hle_frame();
    if (prof_on) t1 = prof_now();
    sound_end_frame();
    if (prof_on) { prof_ms[1] += prof_now() - t1; prof_frames++; }
    if (!ngl_no_draw) wide_side_load(prof_now() - began);
    ng->frame++;
}

/* ArcadeRecomp, online play (ngl_net.h): one frame with both players' controls as bits NGI_UP.. (input.h), as the
   main loop makes them from the keyboard and the gamepads. A frame run again in a rollback is not drawn. */
void ngl_net_step(const uint16_t *players, bool draw)
{
    const unsigned b1 = players[0], b2 = players[1];
    const unsigned coin = 1u << NGI_COIN | (ngl_mvs ? 1u << NGI_SELECT : 0);
    ng->in_p1 = (uint8_t)b1; ng->in_p2 = (uint8_t)b2;
    ngl_in_p3 = ngl_in_p4 = 0;
    ng->in_status = 0;
    if (b1 & 1u << NGI_START) ng->in_status |= ST_P1START;
    if (b1 & 1u << NGI_SELECT) ng->in_status |= ST_P1SELECT;
    if (b2 & 1u << NGI_START) ng->in_status |= ST_P2START;
    if (b2 & 1u << NGI_SELECT) ng->in_status |= ST_P2SELECT;
    ngl_in_coin = (uint8_t)((b1 & coin ? 1 : 0) | (b2 & coin ? 2 : 0));
    net_limits_set(b1, b2);
    ngl_no_draw = !draw;
    run_frame();
    ngl_no_draw = false;
}

/* Tests, --net-auto SEED: a player's controls made up, new every few frames (not random_input's generator: that
   one is part of the state, which the joining side takes from the host) */
/* Why a match could not be made, for the launcher that started the game (--net-result) */
static void net_write_result(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (f) { fputs(text, f); fclose(f); }
}

static unsigned net_auto_controls(uint32_t *rng, unsigned *held, uint64_t frame)
{
    if (frame % 6 == 0) {
        *rng ^= *rng << 13; *rng ^= *rng >> 17; *rng ^= *rng << 5;
        unsigned b = *rng & 0xFF;
        if ((b & 0x03) == 0x03) b &= ~0x03u;
        if ((b & 0x0C) == 0x0C) b &= ~0x0Cu;
        if ((*rng >> 8) % 12 == 0) b |= 1u << NGI_START;
        *held = b;
    }
    return *held;
}

static int cmp_double(const void *a, const void *b)
{
    const double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

/* the Guide button opens the menu unless the player has mapped it to a Neo Geo button */
static bool guide_bound(const NglInputMap *m, int p)
{
    for (int i = 0; i < NGI_COUNT; i++) if (m->pad[p][i] == SDL_CONTROLLER_BUTTON_GUIDE) return true;
    return false;
}

/* ArcadeRecomp: 1 starts player 1's game here too, as in every other arcade game, next to Enter: while Enter is still
   the start key and nobody has given 1 another job */
static bool one_starts(const NglInputMap *m)
{
    if (m->key[0][NGI_START] != SDL_SCANCODE_RETURN) return false;
    for (int p = 0; p < NGI_PLAYERS; p++)
        for (int i = 0; i < NGI_COUNT; i++) if (m->key[p][i] == SDL_SCANCODE_1) return false;
    return true;
}

/* ArcadeRecomp: Alt+Enter is full screen, as everywhere in Windows, unless the player plays with Alt. The Enter of it is
   not the game's START: it counts again once it was let go */
static bool alt_enter;
static bool alt_enter_pressed(const SDL_Event *e, const NglInputMap *m)
{
    if (e->type != SDL_KEYDOWN || e->key.keysym.scancode != SDL_SCANCODE_RETURN || !(e->key.keysym.mod & KMOD_ALT)) return false;
    for (int p = 0; p < NGI_PLAYERS; p++)
        for (int i = 0; i < NGI_COUNT; i++) if (m->key[p][i] == SDL_SCANCODE_LALT || m->key[p][i] == SDL_SCANCODE_RALT) return false;
    return true;
}

/* what a player still holds since the menu was open is the game's only when let go and pressed again */
static unsigned not_yet[4];
static unsigned fresh(int p, unsigned bits) { not_yet[p] &= bits; return bits & ~not_yet[p]; }

/* the Neo Geo inputs of one player from the keyboard and that player's gamepad (input.h); bit i = NGI_UP..NGI_SELECT,
   so the low byte is the joystick and A-D as in REG_P1CNT, bit 8 start, bit 9 select; the combinations are
   folded into the buttons they press */
static unsigned player_bits(const NglInputMap *m, int p, const Uint8 *k, SDL_GameController *c)
{
    unsigned v = 0;
    int kp;                                       /* whose keys: player 1's on a keyboard of one's own (devices.h) */
    k = ngl_devices_keys(p, k, &kp);
    for (int i = 0; i < NGI_COUNT; i++) {
        int sc = m->key[kp][i], b = m->pad[p][i];
        bool on = sc > 0 && sc < SDL_NUM_SCANCODES && k[sc];
        if (c && !on) {
            if (b == NGI_PAD_LT) on = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000;
            else if (b == NGI_PAD_RT) on = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000;
            else if (b >= 0 && b < SDL_CONTROLLER_BUTTON_MAX) on = SDL_GameControllerGetButton(c, (SDL_GameControllerButton)b);
        }
        if (on) v |= 1u << i;
    }
    if (kp == 0 && k[SDL_SCANCODE_1] && one_starts(m)) v |= 1u << NGI_START;
    if (c) {                                      /* the left stick always moves */
        int ax = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX);
        int ay = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY);
        if (ay < -16000) v |= 1u << NGI_UP;
        if (ay > 16000) v |= 1u << NGI_DOWN;
        if (ax < -16000) v |= 1u << NGI_LEFT;
        if (ax > 16000) v |= 1u << NGI_RIGHT;
    }
    static AgWays ways[NGI_PLAYERS];              /* never left and right at once: a game can hang then (ag_ways.h) */
    v = ag_ways(&ways[p], v, NGI_UP);
    if (v & 1u << NGI_AB) v |= IN_A | IN_B;
    if (v & 1u << NGI_CD) v |= IN_C | IN_D;
    if (v & 1u << NGI_BC) v |= IN_B | IN_C;
    if (v & 1u << NGI_ABC) v |= IN_A | IN_B | IN_C;
    if (v & 1u << NGI_ABCD) v |= IN_A | IN_B | IN_C | IN_D;
    return v & (0x3FFu | (1u << NGI_COIN));
}

static SDL_GameController *s_pad[NGI_PLAYERS];   /* each player's (devices.h) */

/* ---------- frame pacing and audio rate (see docs: FRAME RATE) ---------------------------------
 * ORIGINAL: the game's own rate (59.60 Hz), paced by a precise timer, presented with vsync (with VRR the
 *           monitor follows the game; on a fixed 60 Hz screen a frame repeats about every 2.5 s).
 * 60 HZ:    one emulated frame per vsync of a 60 Hz screen (N per vsync at 120/180/240 Hz; other rates
 *           through an accumulator at 60 Hz). The game runs 0.7 % faster, the sound is resampled to match.
 * Without working vsync (offscreen, some drivers) both fall back to the timer. */
static double now_ms(void) { return (double)SDL_GetPerformanceCounter() * 1000.0 / (double)SDL_GetPerformanceFrequency(); }

static void wait_until(double t)
{
    for (;;) {
        double d = t - now_ms();
        if (d <= 0) return;
        if (d > 1.0) {                            /* sleep most of it, spin the last fraction of a millisecond */
            plat_sleep_us((long)((d - 0.5) * 1000));
        }
    }
}

/* linear resampler for the stereo output: in n frames -> out (returns frames), step = input frames per output
   frame; keeps the last frame and the fractional position between calls */
static int resample(const int16_t *in, int n, int16_t *out, int max_out, double step)
{
    static int16_t prev[2];
    static double pos = -1.0;                    /* -1 = prev, 0..n-1 = in[] */
    int m = 0;
    if (n <= 0) return 0;
    while (pos < n - 1 && m < max_out) {
        int i = (int)floor(pos);
        double f = pos - i;
        for (int c = 0; c < 2; c++) {
            double a = i < 0 ? prev[c] : in[i * 2 + c], b = in[(i + 1) * 2 + c];
            out[m * 2 + c] = (int16_t)lrint(a + (b - a) * f);
        }
        m++;
        pos += step;
    }
    pos -= n;
    if (pos < -1.0) pos = -1.0;
    prev[0] = in[(n - 1) * 2]; prev[1] = in[(n - 1) * 2 + 1];
    return m;
}

/* Use the existing BIOS data loader to validate each candidate. */
static void load_bios_data(const char *explicit_path, const char *disc, bool cart)
{
    if (explicit_path) {
        hle_load_bios_data(explicit_path);
        return;
    }

    if (!cart) {
        static const char *const names[] = { "neocd_z.rom", "neocd.bin" };
        static const char *const parents[] = { "", "../", "../../" };
        const char *slash = strrchr(disc, '/');
#ifdef _WIN32
        const char *backslash = strrchr(disc, '\\');
        if (backslash && (!slash || backslash > slash)) slash = backslash;
#endif
        int dir_len = slash ? (int)(slash - disc + 1) : 0;
        size_t path_len = (size_t)dir_len + sizeof "../../neocd_z.rom";
        char *path = malloc(path_len);
        if (path) {
            for (size_t up = 0; up < sizeof parents / sizeof *parents; up++)
                for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
                    snprintf(path, path_len, "%.*s%s%s", dir_len, disc, parents[up], names[i]);
                    FILE *f = plat_fopen(path, "rb");
                    if (!f) continue;
                    fclose(f);
                    if (hle_load_bios_data(path)) {
                        free(path);
                        return;
                    }
                }
            free(path);
        }
    }

    static const char *const legacy[] = { "neocd_z.rom", "neocd.bin", "build/bios/neocd.bin", "bios/neocd_z.rom" };
    for (size_t i = 0; i < sizeof legacy / sizeof *legacy; i++) {
        FILE *f = plat_fopen(legacy[i], "rb");
        if (!f) continue;
        fclose(f);
        if (hle_load_bios_data(legacy[i]) || cart) return;
    }
    hle_load_bios_data(NULL);
}

int gui_main(const char *argv0);   /* gui.cpp: library frontend */
int online_cli(int argc, char **argv);   /* online_code.cpp: tests of the connection codes; -1: not one */
/* present.cpp: game window (OpenGL, slang shaders via librashader, in-game menu) */
int  present_open(const char *game_path, int scale, bool fullscreen);
void present_event(const SDL_Event *e);
bool present_menu_active(void);
void present_cursor_sync(void);
void present_toggle_menu(void);
void present_toggle_fullscreen(void);
int  present_frame(const uint32_t *fb, int w, int h);
int  present_wide_margin(void);   /* ArcadeRecomp: columns more at each side that the window can show (0: none) */
int  present_wide_limits(void);   /* ArcadeRecomp: the setting: shots, enemies and players go as far as the wider picture */
int  present_wide_hud(void);      /* ArcadeRecomp: the setting, see video_wide_hud */
int  present_volume(void);
void present_close(void);
void present_game_settings(const char *game_path, int *region, int dip[10], int count[2], int *mvs, int *free_play,
                           int *cpu_speed);
int  present_state_slot(void);
void present_state_slot_step(int d);
void present_state_done(int action, bool ok, const char *msg);
void present_auto_load_state(void);
void present_continue(void);
void present_notify(const char *msg);
void present_wait(const char *line);           /* the wait for an online match, kept on screen: the lobby (lobby_ui.h); NULL: over */
bool present_wait_event(const SDL_Event *e);   /* ... its keys, buttons and clicks. true: it was for the lobby */
bool present_wait_left(void);                  /* ... the player does not wait any longer */
const NglInputMap *present_input_map(void);
int  present_frame_rate_mode(void);   /* 0 original, 1 60 Hz (AUTO resolved) */
double present_refresh_hz(void);      /* refresh rate of the window's display, 0 = unknown */
bool present_set_vsync(bool on);      /* true if vsync is active */

#include "ag_core.h"
#include "ag_online.h"
#include "ag_play.h"
#include "ag_parts.h"
/* ArcadeRecomp, the wider view's helpers (side_helper.h): how this game was started, and the same machine once more */
static const char *side_lib;
extern bool hle_same_for_all;
bool ngl_side_start(void *start)
{
    SideStart *s = start;
    if (!side_lib || strlen(side_lib) >= sizeof s->lib) return false;
    *s = (SideStart){ .mvs = ngl_mvs, .free_play = ngl_free_play, .four = ngl_ftc1b, .cpu = ngl_cyc_line * 100 / M68K_CYC_PER_LINE, .same = hle_same_for_all,
                      .clock = ngl_master_clock, .prom_size = ng->prom_size, .machine_size = sizeof machine };
    snprintf(s->set, sizeof s->set, "%s", cart_set_name());
    snprintf(s->lib, sizeof s->lib, "%s", side_lib);
    return true;
}
static int side_main(const char *name, int e)
{
    const uint8_t *prom; const void *from;
    const SideStart *s = sides_open(name, e, &prom, &from);
    if (!s || s->machine_size != sizeof machine) return 1;
    memcpy(ng, from, sizeof machine);
    ng->save_dir[0] = 0; ng->trace = false;
    cart_guest(s->set, (uint8_t *)prom, s->prom_size);
    { extern int ngl_cart; ngl_cart = 1; }
    ngl_ftc1b = s->four; ngl_mvs = s->mvs; ngl_free_play = s->free_play; ngl_master_clock = s->clock; hle_same_for_all = s->same;
    if (s->cpu > 100) ngl_set_cpu_speed(s->cpu);
    snprintf(ngl_game_name, sizeof ngl_game_name, "%s", s->set);
    ngl_wait_setup(ngl_game_name, true);
    bus_init();
    sound_init();
#ifndef NGL_AOT_ONLY_68K
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
#endif
    recomp_init();
    if (!recomp_load_library(s->lib) || !recomp_active()) return 1;
    recomp_on_load("PROM", 0, ng->prom, ng->prom_size < 0x100000 ? ng->prom_size : 0x100000);
    hle_boot();
    memcpy(ng->bios, ((const NGCD *)from)->bios, sizeof ng->bios); ng->have_bios = ((const NGCD *)from)->have_bios;
    state_init(framebuf, sizeof framebuf, cart_id());
    return wide_side_help();
}

int main(int argc, char **argv)
{
    plat_init();
    if (argc >= 2 && !strcmp(argv[1], "--ag-parts")) return ag_parts_main(argc, argv);
    if (argc == 4 && !strcmp(argv[1], "--sides-for")) return side_main(argv[2], atoi(argv[3]));
#ifdef AG_CPS_PILOT
    if (argc >= 2 && !strcmp(argv[1], "--ag-cps")) {
        extern int ag_cps_worker(int argc, char **argv);
        return ag_cps_worker(argc, argv);
    }
#endif
    SDL_SetMainReady();
    if (argc >= 2 && !strcmp(argv[1], "--ag-core")) return ag_core_main(argc, argv);
    if (argc >= 2 && !strcmp(argv[1], "--ag-play")) return ag_play_main(argc, argv);
    if (argc >= 2 && !strcmp(argv[1], "--ag-online")) return ag_online_main(argc, argv);
    bool restarting = getenv("NGL_GAME_RESTART") != NULL, go_on = false;
    if (getenv("NGL_WIDE")) { video_wide_margin = atoi(getenv("NGL_WIDE")); video_wide_always = true; }   /* test: the wider view, columns more at each side */
    if (getenv("NGL_WIDE_HUD")) video_wide_hud = atoi(getenv("NGL_WIDE_HUD"));   /* test, with NGL_WIDE: 0 keeps the game's display in the middle */
    if (restarting) plat_unsetenv("NGL_GAME_RESTART");
    if (argc == 1 || (argc == 2 && !strcmp(argv[1], "--gui"))) {
        return gui_main(argv[0]);
    }
    if (argc == 2 && !strcmp(argv[1], "--version")) { printf("Arcade Launcher %s (Neo Geo Launcher with online play)\n", NGL_VERSION); return 0; }
    { int online = online_cli(argc, argv); if (online >= 0) return online; }
    bool fullscreen = false;
    int region_cli = 0, mvs_cli = -1, free_play_cli = -1, cpu_cli = -1, four_player = -1;
    const char *disc = NULL, *lo = NULL, *bios = NULL, *recomp_lib = NULL, *profile_path = NULL;
    bool print_wait = false;
    bool force_interp = false, print_id = false, print_dips = false, auto_recomp = true, list_files = false;
    bool strict_68k = false, verify = false;
    const char *extract_dir = NULL, *learn_dir = NULL, *export_neo = NULL;
    const char *extract_name = NULL, *extract_path = NULL, *extract_cart = NULL, *extract_z80 = NULL;
    int scale = 3;
    long headless = 0;
    const char *wav = NULL;
    /* ArcadeRecomp, online play (ngl_net.h) */
    NglNetSettings net_set = { 0 };
    net_set.delay = -1;                           /* the usual one, unless --net-delay says otherwise */
    net_set.ask = true;                           /* hosting: the host says who comes in, unless --net-ask off */
    bool net_on = false;
    const char *net_auto = NULL, *net_replay = NULL, *net_result = NULL;
    ng->dip_count[0] = ng->dip_count[1] = -1;
    for (int i = 0; i < 10; i++) ng->dip_opt[i] = -1;
    {
        const AgPath path = ag_storage_path(AG_DATA_ROOT, NULL);
        if (path.base) snprintf(ng->save_dir, sizeof ng->save_dir, "%s%s" AG_STORAGE, path.base, path.suffix);
    }
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dip") && i + 1 < argc) {
            const char *a = argv[++i], *eq = strchr(a, '=');
            int k = atoi(a);
            if (eq && k >= 0 && k < 10) ng->dip_opt[k] = atoi(eq + 1);
        }
        else if (!strcmp(argv[i], "--bios") && i + 1 < argc) bios = argv[++i];
        else if (!strcmp(argv[i], "--recomp") && i + 1 < argc) recomp_lib = argv[++i];
        else if (!strcmp(argv[i], "--profile") && i + 1 < argc) profile_path = argv[++i];
        else if (!strcmp(argv[i], "--verify")) verify = true;
        else if (!strcmp(argv[i], "--aot-strict-68k")) strict_68k = true;
        else if (!strcmp(argv[i], "--interpreter")) force_interp = true;
        else if (!strcmp(argv[i], "--no-auto-recomp")) auto_recomp = false;
        else if (!strcmp(argv[i], "--continue")) go_on = true;   /* where the game was when it was closed */
        else if (!strcmp(argv[i], "--learn") && i + 1 < argc) learn_dir = argv[++i];
        else if (!strcmp(argv[i], "--print-id")) print_id = true;
        else if (!strcmp(argv[i], "--list-disc-files")) list_files = true;
        else if (!strcmp(argv[i], "--print-wait")) print_wait = true;
        else if (!strcmp(argv[i], "--print-dips")) print_dips = true;
        else if (!strcmp(argv[i], "--export-neo") && i + 1 < argc) export_neo = argv[++i];
        else if (!strcmp(argv[i], "--mvs")) mvs_cli = 1;
        else if (!strcmp(argv[i], "--four-player")) four_player = 1;
        else if (!strcmp(argv[i], "--two-player")) four_player = 0;
        else if (!strcmp(argv[i], "--cpu-speed") && i + 1 < argc) cpu_cli = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--aes")) mvs_cli = 0;
        else if (!strcmp(argv[i], "--free-play") && i + 1 < argc) free_play_cli = atoi(argv[++i]) != 0;
        else if (!strcmp(argv[i], "--region") && i + 1 < argc) {
            const char *r = argv[++i];
            region_cli = 1;
            ng->region = !strcasecmp(r, "us") || !strcasecmp(r, "usa") ? 1 : !strcasecmp(r, "eu") || !strcasecmp(r, "europe") ? 2 : 0;
        }
        else if (!strcmp(argv[i], "--count") && i + 1 < argc) {
            const char *a = argv[++i], *eq = strchr(a, '=');
            int k = atoi(a);
            if (eq && k >= 0 && k < 2) ng->dip_count[k] = atoi(eq + 1);
        }
        else if (!strcmp(argv[i], "--export-prg") && i + 1 < argc) recomp_set_export_dir(argv[++i]);
        else if (!strcmp(argv[i], "--extract-prg") && i + 1 < argc) extract_dir = argv[++i];
        else if (!strcmp(argv[i], "--extract-disc-file")) {
            if (i + 2 >= argc) {
                fprintf(stderr, "--extract-disc-file requires a disc filename and output path\n");
                return 2;
            }
            extract_name = argv[++i];
            extract_path = argv[++i];
        }
        else if (!strcmp(argv[i], "--extract-z80-program")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "--extract-z80-program requires an output path\n");
                return 2;
            }
            extract_z80 = argv[++i];
        }
        else if (!strcmp(argv[i], "--extract-cart-program")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "--extract-cart-program requires an output path\n");
                return 2;
            }
            extract_cart = argv[++i];
        }
        else if (!strcmp(argv[i], "--save-dir") && i + 1 < argc) snprintf(ng->save_dir, sizeof ng->save_dir, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--no-card")) ng->save_dir[0] = 0;
        else if (!strcmp(argv[i], "--lo") && i + 1 < argc) lo = argv[++i];
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) scale = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--fullscreen")) fullscreen = true;
        else if (!strcmp(argv[i], "--trace")) ng->trace = true;
        else if (!strcmp(argv[i], "--headless") && i + 1 < argc) { headless = atol(argv[++i]); ng->fixed_time = true; }
        else if (!strcmp(argv[i], "--shot-every") && i + 1 < argc) {
            const char *s = argv[++i], *c = strchr(s, ':');
            if (c) { shot_every = (unsigned)strtoul(s, NULL, 10); snprintf(shot_prefix, sizeof shot_prefix, "%s", c + 1); }
        }
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc && nshots < 32) {
            const char *s = argv[++i], *c = strchr(s, ':');
            if (c) { shots[nshots].frame = strtoull(s, NULL, 10); snprintf(shots[nshots].path, 256, "%s", c + 1); nshots++; }
        }
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) wav = argv[++i];
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc && ndumps < 16) {
            const char *s2 = argv[++i], *c = strchr(s2, ':');
            if (c) { dumps[ndumps].frame = strtoull(s2, NULL, 10); snprintf(dumps[ndumps].path, 256, "%s", c + 1); ndumps++; }
        }
        else if (!strcmp(argv[i], "--press") && i + 1 < argc) parse_press(argv[++i]);
        else if (!strcmp(argv[i], "--host")) {
            net_on = true; net_set.hosting = true;
            if (i + 1 < argc && atoi(argv[i + 1]) > 0) net_set.port = atoi(argv[++i]);
        }
        else if (!strcmp(argv[i], "--join") && i + 1 < argc) { net_on = true; net_set.hosting = false; net_set.address = argv[++i]; }
        else if (!strcmp(argv[i], "--net-delay") && i + 1 < argc) net_set.delay = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--net-name") && i + 1 < argc) net_set.name = argv[++i];
        else if (!strcmp(argv[i], "--net-list")) net_set.listed = true;
        else if (!strcmp(argv[i], "--net-ask") && i + 1 < argc) net_set.ask = strcmp(argv[++i], "off") != 0;
        else if (!strcmp(argv[i], "--net-door") && i + 1 < argc) {
            const char *d = argv[++i];
            net_set.ask = strcmp(d, "open") != 0;
            net_set.door = !strcmp(d, "known") ? 2 : !strcmp(d, "only") ? 3 : 0;
        }
        else if (!strcmp(argv[i], "--net-known") && i + 1 < argc) net_set.known = argv[++i];
        else if (!strcmp(argv[i], "--net-lobby")) net_set.lobby = true;
        else if (!strcmp(argv[i], "--net-peer") && i + 1 < argc) net_set.peers = argv[++i];
        else if (!strcmp(argv[i], "--net-local") && i + 1 < argc) net_set.local_port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--net-forward") && i + 1 < argc) net_set.forward = strcmp(argv[++i], "off") != 0;
        else if (!strcmp(argv[i], "--net-service") && i + 1 < argc) net_set.service = argv[++i];
        else if (!strcmp(argv[i], "--net-result") && i + 1 < argc) net_result = argv[++i];
        else if (!strcmp(argv[i], "--net-fake") && i + 1 < argc)
            sscanf(argv[++i], "%d:%d:%d", &net_set.fake_lag, &net_set.fake_jitter, &net_set.fake_loss);
        else if (!strcmp(argv[i], "--net-auto") && i + 1 < argc) net_auto = argv[++i];
        else if (!strcmp(argv[i], "--net-hash") && i + 1 < argc) net_set.hash_log = argv[++i];
        else if (!strcmp(argv[i], "--net-pads") && i + 1 < argc) net_set.pads_log = argv[++i];
        else if (!strcmp(argv[i], "--net-replay") && i + 1 < argc) net_replay = argv[++i];
        else disc = argv[i];
    }
    if (net_on || net_replay) {
        /* a match: no memory card and a fixed clock on both sides (neither is in the state the host sends), and
           no saved state loaded by itself */
        ng->save_dir[0] = 0;
        ng->fixed_time = true;
        restarting = true;
    }
    if (!disc) {
        fprintf(stderr, "usage: %s <disc.cue|disc.chd|set.zip|game.neo> [--lo 000-lo.lo] [--scale N] [--trace] [--headless N] [--shot F:x.ppm] [--press F:keys]\n", argv[0]);
        return 1;
    }
#ifdef NGL_AOT_ONLY_68K
    if (force_interp || verify || learn_dir) {
        fprintf(stderr, "Interpreter, verify and learn require a developer build with NGL_REFERENCE_CPUS=ON\n");
        return 2;
    }
    strict_68k = !print_dips;
#else
    if (strict_68k) {
        if (headless <= 0 || force_interp || verify || learn_dir || print_id || print_wait ||
            print_dips || extract_dir || extract_name || extract_cart || extract_z80 || export_neo) {
            fprintf(stderr, "--aot-strict-68k requires a positive --headless run without interpreter, verify, learn or query modes\n");
            return 2;
        }
        auto_recomp = false;
        recomp_enable_strict_68k();
    }
    if (verify) recomp_enable_verify();
#endif
    size_t dl = strlen(disc);
    bool cart = dl > 4 && ((!strcasecmp(disc + dl - 4, ".zip") && !disc_archive_is_cd(disc, NULL, 0)) ||
                           !strcasecmp(disc + dl - 4, ".neo"));
    if (extract_name) {
        if (cart || !disc_open(disc)) {
            fprintf(stderr, "--extract-disc-file requires a readable CD image\n");
            return 1;
        }
        static uint8_t bytes[0x400000];
        long size = disc_file_size(extract_name);
        if (size <= 0 || size > (long)sizeof bytes || disc_read_file(extract_name, bytes, size) != size) {
            fprintf(stderr, "Cannot read disc file %s\n", extract_name);
            return 1;
        }
        FILE *output = plat_fopen(extract_path, "wb");
        if (!output) {
            fprintf(stderr, "Cannot open the disc extraction output\n");
            return 1;
        }
        bool complete = fwrite(bytes, 1, (size_t)size, output) == (size_t)size;
        if (fclose(output) || !complete) {
            fprintf(stderr, "Cannot write the extracted disc file\n");
            return 1;
        }
        return 0;
    }
    if (cart && !cart_load(disc, four_player)) { fprintf(stderr, "could not load cartridge set\n"); return 1; }
    if (four_player == 1 && !ngl_ftc1b) {
        fprintf(stderr, "Four-player board is unavailable for this ROM\n");
        return 1;
    }
    if (extract_z80) {
        if (!cart || !ng->m1_size) {
            fprintf(stderr, "--extract-z80-program requires a cartridge with an M1 ROM\n");
            return 1;
        }
        FILE *output = plat_fopen(extract_z80, "wb");
        if (output == NULL) {
            fprintf(stderr, "Cannot open the Z80 program output\n");
            return 1;
        }
        bool complete = fwrite(ng->m1, 1, ng->m1_size, output) == ng->m1_size;
        if (fclose(output) || !complete) {
            fprintf(stderr, "Cannot write the Z80 program\n");
            return 1;
        }
        return 0;
    }
    if (extract_cart) {
        if (!cart) {
            fprintf(stderr, "--extract-cart-program requires a cartridge image\n");
            return 1;
        }
        uint32_t offsets[CART_MAX_MEDIA_BANKS];
        size_t count = cart_media_banks(offsets);
        FILE *output = plat_fopen(extract_cart, "wb");
        if (!output) {
            fprintf(stderr, "Cannot open the cartridge program output\n");
            return 1;
        }
        bool complete = fwrite(ng->prom, 1, ng->prom_size, output) == ng->prom_size;
        if (fclose(output) || !complete) {
            fprintf(stderr, "Cannot write the extracted cartridge program\n");
            return 1;
        }
        if (count == SIZE_MAX) {               /* the program is written: the driver finds the windows itself */
            fprintf(stderr, "Media-only extraction does not support dynamic PVC bank addresses\n");
            return 1;
        }
        for (size_t i = 0; i < count; i++) {
            char name[32];
            cart_bank_name(offsets[i], name, sizeof name);
            printf("%s %06x\n", name, offsets[i]);
        }
        return 0;
    }
    if (!headless && !print_id && !print_wait && !print_dips && !extract_dir && !profile_path) {
        /* windowed play: region and soft DIPs from the launcher settings (settings.h), unless given here */
        int reg, dip[10], cnt[2], mvs, free_play, cpu;
        present_game_settings(disc, &reg, dip, cnt, &mvs, &free_play, &cpu);
        if (net_on) { reg = 0; mvs = 0; free_play = 1; cpu = 100; }   /* a match: both players' machines set up the same (these are not sent) */
        if (cpu_cli < 0) cpu_cli = cpu;
        if (!region_cli) ng->region = reg;
        if (mvs_cli < 0) mvs_cli = mvs;
        if (free_play_cli < 0) free_play_cli = free_play;
        for (int i = 0; i < 10; i++) if (ng->dip_opt[i] < 0 && dip[i] >= 0) ng->dip_opt[i] = dip[i];
        for (int i = 0; i < 2; i++) if (ng->dip_count[i] < 0 && cnt[i] >= 0) ng->dip_count[i] = cnt[i];
    }
    if (cpu_cli > 0) ngl_set_cpu_speed(cpu_cli);
    static char auto_lib[1024];
    if (cart) {                                   /* cartridge set (AES/MVS game, home or arcade mode) */
        ngl_mvs = mvs_cli > 0 || ngl_ftc1b;
        if (free_play_cli >= 0) ngl_free_play = free_play_cli != 0;
        if (ngl_mvs) ngl_master_clock = MASTER_CLOCK_MVS;   /* 59.19 Hz, YM2610 at 8 MHz */
        /* set name (wait states, backup data file of the arcade mode): the ZIP's name, or the set a .neo file was
           identified as */
        snprintf(ngl_game_name, sizeof ngl_game_name, "%s", cart_set_name());
        ngl_wait_setup(ngl_game_name, true);
        if (print_id) { printf("%08x\n", cart_id()); return 0; }
        if (print_wait) { printf("%d %d %d\n", ngl_wait_rom, ngl_wait_port, ngl_wait_card); return 0; }
        if (export_neo) {   /* reference runs with Geolith, which loads .neo files (stays local) */
            FILE *f = fopen(export_neo, "wb");
            if (!f) { fprintf(stderr, "cannot write %s\n", export_neo); return 1; }
            uint8_t h[4096] = { 'N', 'E', 'O', 1 };
            /* line-banked FIX (MAME type 1) without a bank selected shows bank 3, the last 128 KiB. Geolith
               banks lines only for Garou, Metal Slug 3 and 4 (NGH $253/$256/$263) and reads the first 128 KiB
               of everything else, so those sets get only bank 3 (samsho5, samsh5sp, kof2001, rotd never select
               another bank; mslug5 does, its other banks are lost in the export) */
            extern int cart_fix_banktype;
            const uint8_t *fix = ng->fix; uint32_t fix_size = ng->fix_size;
            if ((cart_fix_banktype == 1 || cart_fix_banktype == 3) && fix_size > 0x20000 && ng->ngh != 0x253 && ng->ngh != 0x256 && ng->ngh != 0x263) {
                fix += fix_size - 0x20000; fix_size = 0x20000;
            }
            uint32_t sz[6] = { ng->prom_size, fix_size, ng->m1_size, ng->vroma_size,
                               ng->vromb == ng->vroma ? 0 : ng->vromb_size, ng->crom_size };
            for (int k = 0; k < 6; k++) for (int b = 0; b < 4; b++) h[4 + 4 * k + b] = (uint8_t)(sz[k] >> (8 * b));
            h[40] = (uint8_t)ng->ngh; h[41] = (uint8_t)(ng->ngh >> 8);
            snprintf((char *)h + 44, 33, "%s", ngl_game_name);
            fwrite(h, 1, sizeof h, f);
            for (uint32_t k = 0; k + 1 < ng->prom_size; k += 2) {   /* .neo keeps the P-ROM byte-swapped per word */
                uint8_t w[2] = { ng->prom[k + 1], ng->prom[k] };
                fwrite(w, 1, 2, f);
            }
            fwrite(fix, 1, fix_size, f);
            fwrite(ng->m1, 1, ng->m1_size, f); fwrite(ng->vroma, 1, ng->vroma_size, f);
            if (sz[4]) fwrite(ng->vromb, 1, ng->vromb_size, f);
            fwrite(ng->crom, 1, ng->crom_size, f);
            fclose(f);
            return 0;
        }
        extern int ngl_cart; ngl_cart = 1;
    } else {
    if (!disc_open(disc)) { fprintf(stderr, "could not read disc\n"); return 1; }
    if (print_id) { printf("%08x\n", disc_id()); return 0; }
    if (list_files) {
        for (int i = 0; i < disc_file_count(); i++)
            printf("%s %ld\n", disc_file_name(i), disc_file_size(disc_file_name(i)));
        return 0;
    }
    if (print_wait) { printf("0 0 0\n"); return 0; }
    if (extract_dir) {   /* for the static recompilation of all program files (stays local) */
        static uint8_t buf[0x200000]; int n = 0;
        for (int i = 0; i < disc_file_count(); i++) {
            const char *nm = disc_file_name(i);
            size_t l = strlen(nm);
            if (!(l > 4 && (!strcasecmp(nm + l - 4, ".PRG") || !strcasecmp(nm + l - 4, ".ACM"))) &&
                strcasecmp(nm, "IPL.TXT")) continue;
            long sz = disc_read_file(nm, buf, sizeof buf);
            if (sz <= 0) continue;
            char p[700]; snprintf(p, sizeof p, "%s/%s", extract_dir, nm);
            FILE *f = fopen(p, "wb");
            if (f) { fwrite(buf, 1, (size_t)sz, f); fclose(f); n++; }
        }
        printf("%d files to %s\n", n, extract_dir);
        return 0;
    }
    }
    /* only a game that is played translates; queries (--print-dips from the library's game settings,
       --print-id, exports) must not start a translation outside the library's queue */
    if (print_id || print_wait || print_dips || extract_dir || profile_path || export_neo) auto_recomp = false;
    if (!recomp_lib && !force_interp && !print_dips) {   /* look for the game library in the cache */
        uint32_t game_id = cart ? cart_id() : disc_id();
        const AgPath path = ag_storage_path(AG_CACHE_ROOT, NULL);
        if (path.base) snprintf(auto_lib, sizeof auto_lib, "%s%s" AG_STORAGE AG_RECOMP "/%08x/game.so", path.base, path.suffix, game_id);
#ifdef NGL_AOT_ONLY_68K
        if (auto_recomp && !headless && auto_lib[0] && !current_library(auto_lib)) {
            if (!translate_before_play(disc, auto_lib)) return 2;
        }
        if (auto_lib[0] && !access(auto_lib, F_OK)) recomp_lib = auto_lib;
#else
        FILE *f = auto_lib[0] ? fopen(auto_lib, "rb") : NULL;
        if (f) {
            fclose(f); recomp_lib = auto_lib;
            if (auto_recomp && !headless && !learn_dir) {          /* learn during normal play */
                static char ldir[1024];
                snprintf(ldir, sizeof ldir, "%s", auto_lib);
                char *sl = strrchr(ldir, '/');
                if (sl) { *sl = 0; learn_dir = ldir; }
            }
        }
        else {
            if (!strict_68k) port_log("note: no game library found (%s) - interpreter mode\n", auto_lib);
            if (auto_recomp && !headless) start_background_recomp(disc, auto_lib, false);
        }
#endif
    }
    if (force_interp) recomp_lib = NULL;

    extern bool hle_same_for_all;
    hle_same_for_all = net_on || net_replay;   /* (a match played again offline begins as the match did) */
    if (hle_same_for_all) hle_load_bios_data(NULL); else
    load_bios_data(bios, disc, cart);
    if (ng->sys == SYS_AES) hle_load_cart_bios(disc);
    hle_bios_set_header();
    if (!lo) {
        static const char *cand[] = { "000-lo.lo", "build/bios/000-lo.lo", "bios/000-lo.lo" };
        for (unsigned k = 0; k < sizeof cand / sizeof *cand && !lo; k++) {
            FILE *f = fopen(cand[k], "rb");
            if (f) { fclose(f); lo = cand[k]; }
        }
    }
    video_init(lo);
    bus_init();
    sound_init();
#ifndef NGL_AOT_ONLY_68K
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
#endif
    recomp_init();
    if (profile_path) recomp_open_profile(profile_path);
    if (recomp_lib == auto_lib && auto_lib[0]) {
        /* Leave load failures next to the library so the frontend can show the cause. */
        char ep[1100];
        snprintf(ep, sizeof ep, "%s.load_error", auto_lib);
        if (!recomp_load_library(recomp_lib)) {
            if (strstr(recomp_load_error(), "another launcher version")) {
                /* translated by an older launcher (other cycle counts or interface): translate again */
                remove(ep);
#ifndef NGL_AOT_ONLY_68K
                if (auto_recomp && !headless) start_background_recomp(disc, auto_lib, false);
#endif
            } else {
                FILE *f = fopen(ep, "w");
                if (f) { fprintf(f, "%s\n", recomp_load_error()); fclose(f); }
            }
            recomp_lib = NULL;
            learn_dir = NULL;
        } else remove(ep);
    } else if (recomp_lib && !recomp_load_library(recomp_lib)) {
        if (strict_68k) fprintf(stderr, "AOT 68000 requires a compatible game library: %s\n", recomp_load_error());
        return strict_68k ? 2 : 1;
    }
    side_lib = recomp_lib;
    if (strict_68k && !recomp_active()) {
        fprintf(stderr, "AOT requires a current game library. Translate this game in the library first.\n");
        return 2;
    }
    if (learn_dir && recomp_active()) recomp_enable_learning(learn_dir);
    if (cart)     /* report the P-ROM like a loaded program file; recomp_bank_changed reports banks when
                     switching */
        recomp_on_load("PROM", 0, ng->prom, ng->prom_size < 0x100000 ? ng->prom_size : 0x100000);
    hle_boot();
    if (print_dips) { hle_print_dips(); return 0; }
    state_init(framebuf, sizeof framebuf, cart ? cart_id() : disc_id());

    if (headless && net_replay) {
        /* ArcadeRecomp, test: a match's confirmed controls (--net-pads) played straight through, offline. Its
           --net-hash must be the same as each side's of the match. */
        if (!ngl_net_replay_open(net_replay, net_set.hash_log)) { fprintf(stderr, "replay: could not read %s\n", net_replay); return 1; }
        long n = 0;
        while (n < headless && ngl_net_replay_frame()) n++;
        ngl_net_replay_close();
        port_log("replay: %ld frames\n", n);
        return 0;
    }
    if (headless && net_on) {
        /* ArcadeRecomp, test: a match without a window, at the game's speed. --net-auto makes this side's controls. */
        char text[512] = "";
        if (!getenv("NGL_NET_TEST_ANSWERS") && !getenv("AG_LOBBY_TEST") && net_set.door == 0) net_set.ask = false;   /* nobody is there to answer (a test can: ngl_net.cpp) */
        if (!ngl_net_begin(&net_set, text, sizeof text)) { fprintf(stderr, "online: %s\n", text); return 1; }
        int st;
        bool net_code_said = false;
        const double began = now_ms();
        while ((st = ngl_net_waiting(text, sizeof text)) == 0) {
            SDL_Delay(2);
            if (ngl_net_code()[0] && !net_code_said) { net_code_said = true; fprintf(stderr, "online: match code %s\n", ngl_net_code()); fflush(stderr); }
            if (now_ms() - began > (net_set.peers || net_set.service ? 330000 : 60000)) { st = -1; snprintf(text, sizeof text, "nobody came in time"); break; }
        }
        if (st < 0) { fprintf(stderr, "online: %s\n", text); ngl_net_end(); return 1; }
        uint32_t rng = (net_auto ? (uint32_t)strtoul(net_auto, NULL, 0) : 1) * 0x9E3779B9u | 1;
        unsigned held = 0;
        const double tick_ms = 1000.0 / 59.185;
        double next = now_ms();
        int16_t snd[4096 * 2];
        while ((long)ngl_net_frames() < headless) {
            next += tick_ms;
            double now = now_ms();
            if (next > now) wait_until(next);
            else if (now - next > 200) next = now;
            if (!ngl_net_ready()) {
                if (ngl_net_ended()) break;
                continue;
            }
            ngl_net_frame(net_auto ? net_auto_controls(&rng, &held, ngl_net_frames()) : 0);
            while (ngl_net_take_sound(snd, 4096) > 0) { }
        }
        /* a moment more, so that the other side has this side's last controls and the last frames are confirmed */
        for (double until = now_ms() + 1500; now_ms() < until && !ngl_net_ended(); SDL_Delay(5)) ngl_net_ready();
        const char *why = ngl_net_ended();
        const bool failed = ngl_net_failed();
        port_log("online: %llu frames run%s%s\n", (unsigned long long)ngl_net_frames(), why ? "; ended: " : "", why ? why : "");
        ngl_net_end();
        return failed ? 1 : 0;
    }
    if (headless) {
        int16_t dump[4096 * 2];
        /* Tests: NGL_STATE_LOAD=file loads a state before the first frame, NGL_STATE_SAVE=file@N saves one
           once N frames have run (compare both runs with NGL_HASHLOG) */
        const char *st_save = getenv("NGL_STATE_SAVE"), *st_load = getenv("NGL_STATE_LOAD");
        long st_save_at = st_save && strchr(st_save, '@') ? atol(strchr(st_save, '@') + 1) : -1;
        char st_save_path[1024] = "";
        if (st_save) snprintf(st_save_path, sizeof st_save_path, "%.*s", (int)strcspn(st_save, "@"), st_save);
        if (st_load && !state_load(st_load)) { fprintf(stderr, "state: %s\n", state_error()); return 1; }
        FILE *wf = wav ? fopen(wav, "wb") : NULL;
        uint32_t wbytes = 0;
        if (wf) fwrite("RIFF\0\0\0\0WAVEfmt \x10\0\0\0\1\0\2\0\x44\xac\0\0\x10\xb1\x02\0\4\0\x10\0data\0\0\0\0", 1, 44, wf);
        /* ArcadeRecomp, Phase 0. Test: NGL_ROLLBACK_TEST=seed runs every frame as online play's rollback would:
           first with wrong controls, then the machine is put back up to 7 frames and those frames are run again
           with the real ones. A run with it must give the same NGL_HASHLOG and --wav as a run without it. */
#define HEADLESS_INPUT() do { \
            ng->in_p1 = 0; ng->in_status = 0; ngl_in_coin = 0; \
            random_input(); \
            for (int k = 0; k < npresses; k++) \
                if (ng->frame >= presses[k].frame && ng->frame < presses[k].frame + 6) { \
                    ng->in_p1 |= presses[k].p1; ng->in_status |= presses[k].st; ngl_in_coin |= presses[k].coin; \
                } } while (0)
#define RB_NOW(t) do { struct timespec ts_; timespec_get(&ts_, TIME_UTC); (t) = ts_.tv_sec * 1e3 + ts_.tv_nsec / 1e6; } while (0)
        enum { RB_KEPT = 16 };
        static struct { uint8_t *buf; size_t len, cap; } rb[RB_KEPT];
        const char *rb_env = getenv("NGL_ROLLBACK_TEST");
        uint32_t rb_rng = rb_env ? (uint32_t)strtoul(rb_env, NULL, 0) * 0x9E3779B9u | 1 : 0;
        const bool rb_on = rb_env != NULL;
        double rb_save_ms = 0, rb_load_ms = 0, rb_frame_ms = 0, rb_t0, rb_t1;
        long rb_saves = 0, rb_loads = 0, rb_frames = 0, rb_replayed = 0;
        size_t rb_bytes = 0;
        /* Phase 1: frames run again are not drawn (NGL_ROLLBACK_DRAW=1 draws them, to compare); every tick's
           whole cost is kept (going back, the frames again with their saves, the new frame); the memory a small
           state leaves out is checked against how it was at the start */
        const bool rb_draw = getenv("NGL_ROLLBACK_DRAW") != NULL;
        double *rb_tick = rb_on ? calloc((size_t)headless + 1, sizeof *rb_tick) : NULL;
        const uint32_t rb_unsaved = rb_on ? state_mem_unsaved() : 0;
        for (long f = 0; f < headless; f++) {
            if (rb_on) {   /* the machine as it is before this frame's controls are made */
                RB_NOW(rb_t0);
                if (!state_mem_save(&rb[f % RB_KEPT].buf, &rb[f % RB_KEPT].len, &rb[f % RB_KEPT].cap)) {
                    fprintf(stderr, "rollback test: out of memory\n"); return 1;
                }
                RB_NOW(rb_t1); rb_save_ms += rb_t1 - rb_t0; rb_saves++; rb_bytes = rb[f % RB_KEPT].len;
            }
            HEADLESS_INPUT();
            {   /* Test: NGL_POKE=addr@frame writes the existing value back through the CPU write path (checks
                   detection of writes into translated code, behaviour stays the same) */
                static long poke_adr = -1, poke_frame = -1; static int poke_init;
                if (!poke_init) { poke_init = 1; const char *e = getenv("NGL_POKE");
                    if (e && strchr(e, '@')) { poke_adr = strtol(e, NULL, 16); poke_frame = atol(strchr(e, '@') + 1); } }
                if ((long)ng->frame == poke_frame) {   /* addr@frame[=value16]: without a value, the existing
                                                          value */
                    const char *v = strchr(getenv("NGL_POKE"), '=');
                    if (v) cpu_write16((unsigned)poke_adr, (uint16_t)strtoul(v + 1, NULL, 16));
                    else cpu_write8((unsigned)poke_adr, ng->ram[poke_adr & 0x1FFFFF]);
                }
            }
            if (rb_on) {
                int16_t drop[4096 * 2];
                const uint8_t real_p2 = ng->in_p2;
                rb_rng ^= rb_rng << 13; rb_rng ^= rb_rng >> 17; rb_rng ^= rb_rng << 5;
                /* the guess: both players' controls wrong */
                ng->in_p1 ^= (uint8_t)rb_rng; ng->in_p2 ^= (uint8_t)(rb_rng >> 8);
                if ((rb_rng >> 16) & 1) ng->in_status ^= ST_P1START;
                RB_NOW(rb_t0); run_frame(); RB_NOW(rb_t1); rb_frame_ms += rb_t1 - rb_t0; rb_frames++;
                while (sound_fetch(drop, 4096) > 0) { }
                /* back by 0..7 frames (as many as were kept), and those frames again with the real controls */
                long lag = (rb_rng >> 20) % 8;
                {   /* NGL_ROLLBACK_LAG=7: always that far back (the cost of the worst case) */
                    static long fix = -2;
                    if (fix == -2) { const char *e = getenv("NGL_ROLLBACK_LAG"); fix = e ? atol(e) : -1; }
                    if (fix >= 0 && fix < RB_KEPT) lag = fix;
                }
                if (lag > f) lag = f;
                double tick0; RB_NOW(tick0);
                RB_NOW(rb_t0);
                if (!state_mem_load(rb[(f - lag) % RB_KEPT].buf, rb[(f - lag) % RB_KEPT].len)) {
                    fprintf(stderr, "rollback test: the state of frame %ld could not be read back\n", f - lag); return 1;
                }
                RB_NOW(rb_t1); rb_load_ms += rb_t1 - rb_t0; rb_loads++;
                for (long g = f - lag; g <= f; g++) {
                    if (g > f - lag) {   /* as online play does: the corrected frame's state replaces the guess's */
                        RB_NOW(rb_t0);
                        if (!state_mem_save(&rb[g % RB_KEPT].buf, &rb[g % RB_KEPT].len, &rb[g % RB_KEPT].cap)) {
                            fprintf(stderr, "rollback test: out of memory\n"); return 1;
                        }
                        RB_NOW(rb_t1); rb_save_ms += rb_t1 - rb_t0; rb_saves++;
                    }
                    HEADLESS_INPUT();
                    ng->in_p2 = real_p2;
                    ngl_no_draw = g < f && !rb_draw;
                    RB_NOW(rb_t0); run_frame(); RB_NOW(rb_t1); rb_frame_ms += rb_t1 - rb_t0; rb_frames++;
                    ngl_no_draw = false;
                    if (g < f) { rb_replayed++; while (sound_fetch(drop, 4096) > 0) { } }
                }
                RB_NOW(rb_t1); rb_tick[f] = rb_t1 - tick0;
                if ((f & 511) == 511 || f + 1 == headless) {
                    if (state_mem_unsaved() != rb_unsaved) {
                        fprintf(stderr, "rollback test: FAILED, memory that the small state leaves out changed "
                                        "(seen at frame %ld)\n", f);
                        return 1;
                    }
                }
                if (f + 1 == headless) {
                    port_log("rollback test: %ld frames, state %zu KiB; save %.3f ms, load %.3f ms, one frame %.3f ms "
                             "(averages); %ld frames run again after going back\n", headless, rb_bytes / 1024,
                             rb_save_ms / rb_saves, rb_load_ms / rb_loads, rb_frame_ms / rb_frames, rb_replayed);
                    qsort(rb_tick, (size_t)headless, sizeof *rb_tick, cmp_double);
                    long over = 0;
                    for (long k = 0; k < headless; k++) over += rb_tick[k] > 1000.0 / 59.185;
                    port_log("rollback test: a frame with its rollback: half under %.2f ms, 99%% %.2f ms, 99.9%% %.2f ms, "
                             "the worst %.2f ms; %ld of %ld over a frame's time; memory outside the state unchanged\n",
                             rb_tick[headless / 2], rb_tick[headless * 99 / 100], rb_tick[headless * 999 / 1000],
                             rb_tick[headless - 1], over, headless);
                }
            } else
                run_frame();
            if (st_save_at >= 0 && (long)ng->frame == st_save_at && !state_save(st_save_path))
                fprintf(stderr, "state: %s\n", state_error());
            {   /* diagnostics: NGL_HASHLOG=file writes one RAM/VRAM hash per frame */
                static FILE *hl; static int hl_init;
                if (!hl_init) { hl_init = 1; const char *e = getenv("NGL_HASHLOG"); if (e) hl = fopen(e, "w"); }
                if (hl) {
                    uint32_t h1 = recomp_hash(ng->ram, 0x110000), h2 = recomp_hash((uint8_t *)ng->vram, sizeof ng->vram);
                    uint32_t h3 = recomp_hash(ng->z80ram, sizeof ng->z80ram);
                    fprintf(hl, "%llu %08x %08x %08x\n", (unsigned long long)ng->frame, h1, h2, h3);
                }
            }
            int got;
            while ((got = sound_fetch(dump, 4096)) > 0)
                if (wf) { fwrite(dump, 4, (size_t)got, wf); wbytes += (uint32_t)got * 4; }
            for (int k = 0; k < nshots; k++)
                if (shots[k].frame == ng->frame) save_ppm(shots[k].path);
            if (shot_every && ng->frame % shot_every == 0) {
                char p[300]; snprintf(p, sizeof p, "%s%06llu.ppm", shot_prefix, (unsigned long long)ng->frame); save_ppm(p);
            }
            for (int k = 0; k < ndumps; k++)
                if (dumps[k].frame == ng->frame) {
                    char pth[300]; FILE *df;
                    snprintf(pth, sizeof pth, "%s.ram", dumps[k].path);
                    if ((df = fopen(pth, "wb"))) { fwrite(ng->ram, 1, sizeof ng->ram, df); fclose(df); }
                    snprintf(pth, sizeof pth, "%s.vram", dumps[k].path);
                    if ((df = fopen(pth, "wb"))) { fwrite(ng->vram, 2, 0x8800, df); fclose(df); }
                    snprintf(pth, sizeof pth, "%s.spr", dumps[k].path);     /* Sprite-RAM (4 MiB) */
                    if ((df = fopen(pth, "wb"))) { fwrite(ng->spr, 1, sizeof ng->spr, df); fclose(df); }
                    snprintf(pth, sizeof pth, "%s.pal", dumps[k].path);     /* palette: active bank first */
                    if ((df = fopen(pth, "wb"))) {
                        fwrite(ng->pal[ng->pal_bank], 2, 0x1000, df); fwrite(ng->pal[ng->pal_bank ^ 1], 2, 0x1000, df); fclose(df);
                    }
                }
        }
        if (wf) {
            uint32_t riff = wbytes + 36;
            fseek(wf, 4, SEEK_SET); fwrite(&riff, 4, 1, wf);
            fseek(wf, 40, SEEK_SET); fwrite(&wbytes, 4, 1, wf);
            fclose(wf);
        }
        port_log("headless: board=%s\n", cart ? (ngl_mvs ? "MVS" : "AES") : "CD");
        { extern void sound_stats(void); sound_stats(); }
        recomp_stats();
        if (learn_dir && recomp_active()) port_log("learn: %d new entries in %s/learned.txt\n", recomp_learned_new(), learn_dir);
        if (ng->trace) {
            int used = 0;
            for (int n = 1; n < 381; n++) if (ng->vram[0x8200 + n] & 0x3F) used++;
            port_log("Video: spr_disable=%d fix_disable=%d video_enable=%d, %d sprites with height>0, palette[1][1]=%04x\n",
                     ng->spr_disable, ng->fix_disable, ng->video_enable, used, ng->pal[ng->pal_bank][17]);
        }
        if (prof_on > 0 && prof_frames)
            port_log("profile: %ld frames; per frame: 68000 %.3f ms, sound %.3f ms (of it the YM2610 %.3f ms), "
                     "drawing %.3f ms, beside the screen %.3f ms\n", prof_frames, prof_ms[0] / prof_frames, prof_ms[1] / prof_frames,
                     ngl_prof_ym_ms / prof_frames, prof_ms[2] / prof_frames, prof_side / prof_frames);
        port_log("headless: %ld Frames, PC=%06x\n", headless, current_68k_pc());
        return 0;
    }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) < 0) {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    if (present_open(disc, scale, fullscreen) != 0) return 1;   /* present.cpp: OpenGL, shaders, menu */
    sides_rank();                                 /* (ArcadeRecomp: before what else the PC does in the background) */
    if (!restarting && !net_on) { if (go_on) present_continue(); else present_auto_load_state(); }
    const uint64_t first_frame = ng->frame;

    SDL_AudioSpec want = { 0 }, have;
    want.freq = sound_output_rate();
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    SDL_AudioDeviceID adev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (adev) SDL_PauseAudioDevice(adev, 0);

    ngl_devices_start();
    SDL_GameController **pad = s_pad;
    const int players = ngl_ftc1b ? NGI_PLAYERS : 2;
    bool running = true, fast = false, restart = false, combo_held = false, quit_all = false;
    const double frame_ms = 1000.0 * LINES_PER_FRAME * M68K_CYC_PER_LINE / M68K_CLOCK;   /* 16.78 ms = 59.60 Hz, arcade mode 16.90 ms = 59.19 Hz */
    const double game_hz = 1000.0 / frame_ms;
    double next = now_ms(), last_loop = now_ms(), acc = 0;
    unsigned vsync_tick = 0;
    int16_t abuf[4096 * 2], rbuf[4200 * 2];

    /* ArcadeRecomp, online play (ngl_net.h): --host or --join. The game stands still until the other player is
       here; then each side plays with its own player 1 controls. No memory card, no save states, no fast-forward
       and no pause in a match. If it does not go, the game is played alone. */
    bool net_connecting = false;
    unsigned net_own = 0;
    uint32_t net_rng = (net_auto ? (uint32_t)strtoul(net_auto, NULL, 0) : 1) * 0x9E3779B9u | 1;
    unsigned net_held = 0;
    double net_said = 0;
    bool net_code_said = false;
    long net_waited = 0;                      /* (tests: AG_TEST_PADS goes on while the game stands still) */
    char net_text[512] = "", net_status_text[512] = "";
    if (net_on) {
        if (ngl_net_begin(&net_set, net_text, sizeof net_text)) net_connecting = true;
        else {
            fprintf(stderr, "online: %s\n", net_text);
            present_notify(net_text);
            net_on = false;
            if (net_result) { net_write_result(net_result, net_text); running = false; }
        }
    }

    while (running) {
        int state_action = 0;                     /* 3 save, 4 load: between two frames */
        SDL_Event e;
        present_cursor_sync();
        while (SDL_PollEvent(&e)) {
            bool menu_was_open = present_menu_active();   /* an open menu handles its own keys (Esc = back) */
            ngl_devices_event(&e);
            if (alt_enter_pressed(&e, present_input_map())) {
                if (!e.key.repeat) { alt_enter = true; present_toggle_fullscreen(); }
                continue;
            }
            present_event(&e);
            if (e.type == SDL_QUIT) running = false;
            else if (net_connecting && !menu_was_open && present_wait_event(&e)) continue;
            else if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                SDL_Scancode sc = e.key.keysym.scancode;
                if ((sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_F1) && !menu_was_open) present_toggle_menu();
                if (sc == SDL_SCANCODE_F11) present_toggle_fullscreen();
                if (sc == SDL_SCANCODE_F12) save_ppm("arcade-games_screenshot.ppm");
                if (!present_menu_active()) {
                    if (sc == SDL_SCANCODE_F5) state_action = 3;
                    if (sc == SDL_SCANCODE_F9 || sc == SDL_SCANCODE_F8) state_action = 4;   /* F9 as in the CPS games; F8 as before */
                    if (sc == SDL_SCANCODE_F6) present_state_slot_step(-1);
                    if (sc == SDL_SCANCODE_F7) present_state_slot_step(1);
                }
                if (sc == SDL_SCANCODE_TAB && !present_menu_active()) fast = true;
            } else if (e.type == SDL_KEYUP && e.key.keysym.scancode == SDL_SCANCODE_TAB) fast = false;
        }
        if (net_connecting && present_wait_left()) {
            fprintf(stderr, "online: gave up waiting\n");
            present_wait(NULL);
            ngl_net_end();
            net_on = false; net_connecting = false;
            running = false;
        }
        if (net_connecting) net_waited++;
        ngl_devices_test_frame((long)ng->frame + net_waited);
        ngl_devices_pads(players, pad);
        /* menu: Select (Back) + Start together, or the Guide/Home button (Xbox, PS), on any gamepad */
        bool combo = false;
        for (int k = 0; k < players; k++)
            if (pad[k] && ((SDL_GameControllerGetButton(pad[k], SDL_CONTROLLER_BUTTON_BACK) &&
                            SDL_GameControllerGetButton(pad[k], SDL_CONTROLLER_BUTTON_START)) ||
                           (SDL_GameControllerGetButton(pad[k], SDL_CONTROLLER_BUTTON_GUIDE) && !guide_bound(present_input_map(), k)))) combo = true;
        if (combo && !combo_held) present_toggle_menu();
        combo_held = combo;

        const Uint8 *k = SDL_GetKeyboardState(NULL);
        static const char *hold = (const char *)1;   /* test: NGL_TEST_HOLD=sc,sc,...@from-to holds keys, logs the inputs */
        if (hold == (const char *)1) hold = getenv("NGL_TEST_HOLD");
        static Uint8 held[SDL_NUM_SCANCODES];
        if (hold) {
            long from = 0, to = 0;
            const char *at = strchr(hold, '@');
            if (at) sscanf(at + 1, "%ld-%ld", &from, &to);
            memcpy(held, k, sizeof held);
            if ((long)ng->frame >= from && (long)ng->frame < to)
                for (const char *c = hold; *c && c != at; ) {
                    char *end; long sc = strtol(c, &end, 10);
                    if (end == c) break;
                    if (sc > 0 && sc < SDL_NUM_SCANCODES) held[sc] = 1;
                    c = *end == ',' ? end + 1 : end;
                }
            k = held;
        }
        if (alt_enter && !k[SDL_SCANCODE_RETURN]) alt_enter = false;
        if (alt_enter) {
            if (k != held) memcpy(held, k, sizeof held);
            held[SDL_SCANCODE_RETURN] = 0;
            k = held;
        }
        ng->in_p1 = ng->in_p2 = ngl_in_p3 = ngl_in_p4 = ng->in_status = ngl_in_coin = 0;
        if (present_menu_active() || combo) memset(not_yet, 0xff, sizeof not_yet);
        else {
            const NglInputMap *map = present_input_map();
            unsigned b1 = fresh(0, player_bits(map, 0, k, pad[0])), b2 = fresh(1, player_bits(map, 1, k, pad[1]));
            ng->in_p1 = (uint8_t)b1; ng->in_p2 = (uint8_t)b2;
            net_own = b1 & 0xFFFF;
            if (b1 & 1u << NGI_START) ng->in_status |= ST_P1START;
            if (b1 & 1u << NGI_SELECT) ng->in_status |= ST_P1SELECT;
            if (b2 & 1u << NGI_START) ng->in_status |= ST_P2START;
            if (b2 & 1u << NGI_SELECT) ng->in_status |= ST_P2SELECT;
            /* coins: each player's COIN; in arcade mode SELECT as well (an MVS has no select buttons) */
            unsigned coin = 1u << NGI_COIN | (ngl_mvs ? 1u << NGI_SELECT : 0);
            ngl_in_coin = (uint8_t)((b1 & coin ? 1 : 0) | (b2 & coin ? 2 : 0));
            if (ngl_ftc1b) {
                unsigned b3 = fresh(2, player_bits(map, 2, k, pad[2])), b4 = fresh(3, player_bits(map, 3, k, pad[3]));
                ngl_in_p3 = (uint8_t)b3;
                ngl_in_p4 = (uint8_t)b4;
                if (b3 & 1u << NGI_START) ng->in_status |= ST_P3START;
                if (b4 & 1u << NGI_START) ng->in_status |= ST_P4START;
                if (b3 & coin) ngl_in_coin |= 1;
                if (b4 & coin) ngl_in_coin |= 2;
            }
            random_input();
            if (hold || getenv("AG_TEST_PADS") || getenv("AG_TEST_KEYBOARDS")) fprintf(stderr, "input frame %llu p1=%02x p2=%02x st=%02x\n", (unsigned long long)ng->frame,
                              ng->in_p1, ng->in_p2, ng->in_status);
        }

        /* pacing: which rate the game runs at and whether this loop pass emulates a frame */
        int rate_mode = present_frame_rate_mode();
        bool vsync = present_set_vsync(!fast);
        double t_loop = now_ms(), dt = t_loop - last_loop;
        last_loop = t_loop;
        bool emulate = true, timer = true;
        double run_hz = game_hz;                 /* frames per second the game actually runs at */
        if (rate_mode == 1) {
            run_hz = 60.0;
            /* vsync that does not wait (offscreen, hidden windows on some compositors) would let the game race:
               if the passes come much faster than the screen refreshes, the timer paces at 60 Hz instead */
            static double ema = 16.7, retry_at = 0;
            static bool waits = true;
            double r = present_refresh_hz(), vperiod = 1000.0 / (r > 0 ? r : 60.0);
            if (!waits && t_loop >= retry_at) { waits = true; ema = vperiod; }   /* probe again every 30 s */
            if (waits && vsync && !fast) {
                ema = ema * 0.8 + (dt > 100 ? 100 : dt) * 0.2;
                if (ema < 0.6 * vperiod) { waits = false; retry_at = t_loop + 30000; }
            }
            if (vsync && !fast && waits) {
                timer = false;
                int nv = r > 0 ? (int)lround(r / 60.0) : 1;
                if (nv >= 1 && fabs(r - nv * 60.0) <= 1.5 * nv) {   /* 60/120/180/240 Hz (also 59.94 ...) */
                    emulate = vsync_tick++ % (unsigned)nv == 0;
                    run_hz = r / nv;
                } else {                         /* other rates: emulate whenever 1/60 s has passed */
                    acc += dt > 100 ? 100 : dt;
                    emulate = acc >= 1000.0 / 60.0;
                    if (emulate) acc -= 1000.0 / 60.0;
                    if (acc > 2000.0 / 60.0) acc = 0;
                }
            }
        }

        const bool net_pass = net_on;   /* this pass is the match's (or its wait): the game is not run by itself */
        bool net_ran = false;
        if (present_menu_active() || combo) net_own = 0;
        if (net_on) {
            fast = false;
            if (net_connecting) {
                int st = ngl_net_waiting(net_text, sizeof net_text);
                /* the wait stays on screen, with the match's code once the service has given one (as a CPS game) */
                if (st == 0) {
                    const char *code = ngl_net_code();
                    present_wait(net_text);
                    if (code[0] && !net_code_said) {
                        net_code_said = true;
                        fprintf(stderr, "online: match code %s\n", code);
                        plat_clipboard_set(code);   /* ready to paste in a chat */
                    }
                } else present_wait(NULL);
                if (st < 0) {
                    fprintf(stderr, "online: %s\n", net_text);
                    present_notify(net_text);
                    ngl_net_end();
                    net_on = false;
                    /* started from the launcher's Online page: back to it, which says why (not the game played alone) */
                    if (net_result) { net_write_result(net_result, net_text); running = false; }
                } else if (st > 0) {
                    net_connecting = false;
                    if (adev) SDL_ClearQueuedAudio(adev);
                    present_notify(ngl_net_player() == 0 ? "The match is on. You are player 1" : "The match is on. You are player 2");
                    net_said = t_loop;
                }
            } else if (emulate) {
                if (ngl_net_ready()) {
                    ngl_net_frame(((net_auto ? net_auto_controls(&net_rng, &net_held, ngl_net_frames()) : net_own) & ~NET_LIMITS_BITS) | net_limits_say());
                    net_ran = true;
                    if (t_loop - net_said > 20000) {   /* now and then: how the connection is */
                        net_said = t_loop;
                        ngl_net_status(net_text, sizeof net_text);
                        fprintf(stderr, "online: %s\n", net_text);
                    }
                } else if (ngl_net_ended()) {
                    snprintf(net_text, sizeof net_text, "%s", ngl_net_ended());
                    fprintf(stderr, "online: %s\n", net_text);
                    ngl_net_status(net_status_text, sizeof net_status_text);
                    fprintf(stderr, "online: at the end: %s\n", net_status_text);
                    if (net_result) { char said[700]; snprintf(said, sizeof said, "ENDED: %s", net_text); net_write_result(net_result, said); }
                    present_notify(net_text);
                    ngl_net_end();
                    net_on = false;
                }
            }
        }
        if (net_pass ? net_ran : (!present_menu_active() && emulate)) { /* the menu pauses the game (not a match) */
            int n;
            if (net_pass) n = ngl_net_take_sound(abuf, 4096);
            else { run_frame(); n = sound_fetch(abuf, 4096); }
            int vol = present_volume();
            if (vol < 100) for (int i = 0; i < n * 2; i++) abuf[i] = (int16_t)(abuf[i] * vol / 100);
            if (adev && n > 0 && !fast) {
                /* the sound is made for 59.60 frames per second: resample it to the rate the game runs at, and
                   steer the queue towards 60 ms (clock drift between the screen and the sound card) */
                double queued = SDL_GetQueuedAudioSize(adev) / 4.0, target = have.freq * 0.06;
                double ratio = game_hz / run_hz * (1.0 + 0.005 * (target - queued) / target);
                if (ratio < 0.98 * game_hz / run_hz) ratio = 0.98 * game_hz / run_hz;
                if (ratio > 1.02 * game_hz / run_hz) ratio = 1.02 * game_hz / run_hz;
                int m = resample(abuf, n, rbuf, 4200, 1.0 / ratio);
                if (queued < have.freq / 5.0) SDL_QueueAudio(adev, rbuf, (Uint32)m * 4);
            }
        }

        int act = present_frame(framebuf, SCREEN_W, SCREEN_H);
        if (!video_wide_always) { video_wide_margin = present_wide_margin(); video_wide_hud = present_wide_hud(); }   /* for the next frame */
        if (emulate) limits_view(present_wide_limits());
        if (!net_on && !limits_given) limits_set(limits_now);
        if (act == 3 || act == 4) state_action = act;
        if (net_on && state_action) { state_action = 0; present_notify("NO SAVE STATES IN A MATCH"); }
        if (state_action) {
            const char *path = state_slot_path(present_state_slot());
            bool ok = state_action == 3 ? state_save(path) : state_load(path);
            if (ok && state_action == 4 && adev) SDL_ClearQueuedAudio(adev);   /* no sound from before the load */
            char msg[200];
            snprintf(msg, sizeof msg, "%s FAILED: %s", state_action == 3 ? "SAVE" : "LOAD", state_error());
            present_state_done(state_action, ok, msg);
            if (ok && state_action == 4) next = now_ms();
        }
        if (act == 1) running = false;
        if (act == 5) { running = false; quit_all = true; }   /* QUIT LAUNCHER: the library closes as well */
        if (act == 2) { running = false; restart = true; }

        {   /* diagnostics: NGL_PACE_LOG=1 prints rates every 5 s */
            static int on = -1; static double t0; static unsigned loops, frames;
            if (on < 0) { on = getenv("NGL_PACE_LOG") != NULL; t0 = now_ms(); }
            if (on) {
                loops++; frames += emulate && !present_menu_active();
                double t = now_ms();
                if (t - t0 >= 5000) {
                    fprintf(stderr, "pace: mode=%d vsync=%d refresh=%.0f game %.2f fps, %.2f loops/s, audio queue %.0f ms\n",
                            rate_mode, vsync, present_refresh_hz(), frames * 1000.0 / (t - t0), loops * 1000.0 / (t - t0),
                            adev ? SDL_GetQueuedAudioSize(adev) / 4.0 * 1000.0 / have.freq : 0.0);
                    t0 = t; loops = frames = 0;
                }
            }
        }
        if (!fast && timer) {                    /* ORIGINAL, or no vsync: precise timer */
            next += 1000.0 / run_hz;
            double now = now_ms();
            if (next > now) wait_until(next);
            else if (now - next > 100) next = now;
        } else next = now_ms();
    }
    /* where the player is when the game is closed: for the launcher's Continue. Not a start that went straight back out */
    if (!net_on && !restart && ng->frame >= first_frame + 600 && !state_save(state_slot_path(STATE_AUTO)))
        port_log("progress was not saved: %s\n", state_error());
    if (ngl_net_active()) ngl_net_end();          /* the other player is told */
    wide_side_told(disc);
    sides_end();
    plat_focus_before_close(!restart && !quit_all);   /* Windows: back to the library window (issue #40) */
    present_close();
    if (restart) {                                /* restart the game with the same arguments (new settings apply) */
        if (adev) SDL_CloseAudioDevice(adev);
        SDL_Quit();
        plat_setenv("NGL_GAME_RESTART", "1");      /* restart from boot even when automatic state loading is enabled */
#ifdef _WIN32
        /* no exec on Windows: start the new instance and wait for it, so the library still waits for this
           process and gets its exit status */
        argv[0] = (char *)plat_exe_path();
        plat_proc *p = plat_spawn((const char *const *)argv, NULL, 0);
        int code = 1;
        if (p) { plat_wait(p, &code); plat_free(p); }
        return code;
#else
        execv(plat_exe_path(), argv);   /* NGL: plat_exe_path() is /proc/self/exe on Linux, _NSGetExecutablePath on macOS */
        return 1;
#endif
    }
    SDL_Quit();
#ifndef NGL_AOT_ONLY_68K
    if (learn_dir && recomp_learned_new() > 0 && recomp_lib == auto_lib) {
        port_log("recomp: %d new entries learned\n", recomp_learned_new());
        start_background_recomp(disc, auto_lib, true);
    }
#endif
    return quit_all ? NGL_EXIT_QUIT_ALL : 0;
}
