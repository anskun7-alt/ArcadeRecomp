/* Neo Geo Launcher - native Neo Geo port core (Neo Geo CD and cartridges). Shared machine state. All game
 * data is loaded at runtime from the user's disc or set; the repository contains no game data. */
#ifndef NGCD_H
#define NGCD_H
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --- Timing ---------------------------------------------------------------
 * All clocks derive from one master clock: 68000 = /2, Z80 = /6, YM2610 = /3, pixel = /4. Home systems (AES,
 * Neo Geo CD/CDZ) run at 24.167829 MHz -> 59.599484 Hz, the MVS at 24.000000 MHz -> 59.185606 Hz (1536 master
 * clocks/line x 264 lines). Per frame the emulation is independent of this (same cycle count per line); the
 * master clock only determines the real-time speed, the pitch of the YM2610 and the ratio to CD-DA (fixed
 * 44.1 kHz). It is chosen at start (arcade mode = MVS clock) and does not change while a game runs. */
#define MASTER_CLOCK_HOME 24167829.0   /* AES, Neo Geo CD/CDZ */
#define MASTER_CLOCK_MVS  24000000.0
extern double ngl_master_clock;
#define MASTER_CLOCK      ngl_master_clock
#define M68K_CLOCK        (MASTER_CLOCK / 2)
#define Z80_CLOCK         (MASTER_CLOCK / 6)
#define YM_CLOCK          (MASTER_CLOCK / 3)
#define LINES_PER_FRAME   264
#define M68K_CYC_PER_LINE 768          /* 384 Pixel * 2 */
/* optional 68000 overclock (per game setting, off = 100 %): the 68000 gets ngl_cyc_line cycles per line, video,
   timer, sound and Z80 keep the real timing. Positions handed to them are line positions in real 68000 cycles
   (0..767); ngl_pos_of / ngl_raw_of convert from / to the 68000's own cycles. */
extern int ngl_cyc_line;
static inline int ngl_pos_of(int raw)
{
    if (ngl_cyc_line == M68K_CYC_PER_LINE) return raw;
    int64_t n = (int64_t)raw * M68K_CYC_PER_LINE;
    return (int)(n >= 0 ? n / ngl_cyc_line : -((-n + ngl_cyc_line - 1) / ngl_cyc_line));
}
static inline int ngl_raw_of(int pos)   /* first own cycle at or after line position pos (pos >= 0) */
{
    if (ngl_cyc_line == M68K_CYC_PER_LINE) return pos;
    return (int)(((int64_t)pos * ngl_cyc_line + M68K_CYC_PER_LINE - 1) / M68K_CYC_PER_LINE);
}
void ngl_set_cpu_speed(int percent);   /* 100 = original; takes effect at the next line */
#define Z80_CYC_PER_LINE  256
#define SCREEN_W          320
#define SCREEN_H          224
#define FIRST_VIS_LINE    16           /* first visible raster line */
#define VBLANK_LINE       (FIRST_VIS_LINE + SCREEN_H)

/* --- input bits (active high, internal) ---------------------------------- */
enum { IN_UP = 1, IN_DOWN = 2, IN_LEFT = 4, IN_RIGHT = 8,
       IN_A = 16, IN_B = 32, IN_C = 64, IN_D = 128 };
enum { ST_P1START = 1, ST_P1SELECT = 2, ST_P2START = 4, ST_P2SELECT = 8,
       ST_P3START = 0x10, ST_P4START = 0x40 };

enum { SYS_CD = 0, SYS_AES = 1 };   /* Neo Geo CD or cartridge (HLE AES, or HLE MVS in arcade mode) */

/* --- arcade mode (MVS, cartridges only) ------------------------------------
 * Settings, chosen at start and kept out of save states like the soft DIP overrides. The MVS state itself
 * (backup RAM with the credits, BIOS timers) is saved by hle_state() when the arcade mode is on. */
extern bool    ngl_mvs;            /* cartridge runs as on an MVS board: coins, credits, title screen */
extern bool    ngl_free_play;      /* hardware DIP 7: start without credits */
extern bool    ngl_ftc1b;          /* four-player JAMMA splitter attached to the MVS board */
extern uint8_t ngl_ftc1b_ctrlsel;  /* controller output latch */
extern uint8_t ngl_in_p3, ngl_in_p4;
extern uint8_t ngl_in_coin;        /* bit 0 coin slot 1, bit 1 coin slot 2 (active high, like in_p1) */
extern uint8_t ngl_sram[0x10000];  /* MVS backup RAM $D00000-$D0FFFF */
extern bool    ngl_sram_locked;    /* $3A000D locks it against writes, $3A001D unlocks */
extern char    ngl_game_name[128]; /* set name of the cartridge (file name of the backup data) */

typedef struct {
    int      sys;               /* SYS_CD or SYS_AES */
    /* Cartridge (SYS_AES only): ROM regions, loaded at runtime from the user's ZIP set. The first MB of the
     * P-ROM is also in ram[0..0xFFFFF] (68k view), work RAM in ram[0x100000..0x10FFFF]; from $200000 the bank
     * window (prom_bank). */
    uint8_t *prom;  uint32_t prom_size, prom_bank, prom_bank_base;   /* base = P-ROM offset of the window
                                                                        $200000 */
    uint8_t *crom;  uint32_t crom_size;   /* C-ROM pairs byte-interleaved */
    uint8_t *vroma; uint32_t vroma_size;  /* ADPCM-A */
    uint8_t *vromb; uint32_t vromb_size;  /* ADPCM-B (without separate files = vroma) */
    uint8_t *m1;    uint32_t m1_size;     /* Z80 program */
    uint8_t  z80_bank[4];                 /* windows $F000/$E000/$C000/$8000 (2/4/8/16 KiB) */
    uint16_t ngh;
    /* memory */
    uint8_t  ram[0x200000];     /* 68k-RAM 2 MiB, big endian */
    uint8_t  spr[0x400000];     /* Sprite-RAM 4 MiB */
    uint8_t  fix[0x80000];      /* FIX RAM 128 KiB (CD) or S-ROM up to 512 KiB (cartridge, CMC50) */
    uint32_t fix_size;
    uint8_t  pcm[0x100000];     /* ADPCM-RAM 1 MiB */
    uint8_t  z80ram[0x10000];   /* Z80-RAM 64 KiB */
    uint8_t  memcard[0x2000];   /* memory card 8 KiB */
    uint8_t  bios[0x80000];     /* optional: CD BIOS (reference/data reads only) */
    bool     have_bios;
    uint8_t  zoomy[0x10000];    /* vertical zoom table (000-lo.lo or generated) */

    /* LSPC / Video */
    uint16_t vram[0x10000];
    uint16_t vram_addr, vram_mod;
    uint16_t lspc_mode;         /* 0x3C0006 */
    uint8_t  anim_counter, anim_timer;
    uint32_t timer_reload;      /* 0x3C0008/0A */
    int64_t  timer_count;
    uint16_t pal[2][0x1000];
    int      pal_bank;
    bool     shadow;
    int      vpos;              /* current raster line 0..263 */
    bool     spr_disable, fix_disable, video_enable;

    /* Interrupts */
    int      irq_pending;       /* bit mask level 1..3 */
    uint16_t irq_mask;          /* 0xFF0002 */
    uint16_t irq_cfg;           /* 0xFF0004 */

    /* CD controller / upload window */
    uint8_t  upload_area;       /* 0xFF0105 */
    uint8_t  spr_bank, pcm_bank;
    bool     z80_reset;

    /* sound communication */
    uint8_t  sound_cmd, sound_reply;
    bool     sound_nmi;

    /* input */
    uint8_t  in_p1, in_p2, in_status;

    /* CD-DA */
    int      cdda_track;        /* 0 = off */
    bool     cdda_loop, cdda_paused;
    uint32_t cdda_pos, cdda_start, cdda_len; /* in frames (1/75 s), relative to the track */

    /* soft DIP overrides (-1 = game default) */
    int      dip_count[2];
    int      dip_opt[10];
    int      region;          /* BIOS_COUNTRY: 0 Japan, 1 USA, 2 Europe */
    char     save_dir[512];   /* empty = no memory card */

    bool     fixed_time;      /* fixed clock time (reproducible test runs) */
    uint64_t frame;
    bool     trace;
} NGCD;

extern NGCD *ng;

/* bus68k.c */
void     bus_init(void);
uint16_t bus_read16(uint32_t a);
void     bus_write16(uint32_t a, uint16_t v);
uint8_t  bus_read8(uint32_t a);
void     bus_write8(uint32_t a, uint8_t v);
uint32_t bus_read32(uint32_t a);
void     bus_write32(uint32_t a, uint32_t v);
void     cpu_write8(uint32_t a, uint8_t v);      /* includes code invalidation */
void     cpu_write16(uint32_t a, uint16_t v);
uint32_t cpu_debug_pc(void);
void     cpu_update_irq(void);
int      ngl_irq_vector(int level);
#define  IRQ_VBLANK 1   /* Level */
#define  IRQ_TIMER  (ng->sys == SYS_AES ? 2 : 3)   /* cartridge: level 2 (autovector $68), CD: level 3 ($64) */

/* video.c */
void video_init(const char *lo_rom_path);
void video_line_begin(void);              /* start of a raster line (VRAM write log) */
void video_line_end(int vpos, uint32_t *framebuf);   /* output vpos, render vpos+1, parse vpos+2 */
void video_log_irq(int px);                /* diagnostics (NGL_LSPCLOG): timer interrupt raised */
void video_pal_log(int bank, int idx);     /* before a palette write: time it within the line */
void video_render_line(int vpos, uint32_t *fb);
/* ArcadeRecomp, the wider view (video.c): with video_wide_margin > 0 every frame is also made with that many
   columns more at each side, into video_wide_fb: rows of video_wide_w pixels. video_wide_live says whether the
   frame has a stage that can be shown wider (else the sides hold nothing worth showing: use the picture of 320).
   The picture of 320 columns, the game's memory, save states and online play are not touched by it. */
#define VIDEO_WIDE_MAX 512
extern uint32_t video_wide_fb[VIDEO_WIDE_MAX * SCREEN_H];
extern int video_wide_margin, video_wide_w;
extern bool video_wide_live;
void video_wide_sides(int *left, int *right);   /* how much of the stage is shown beyond the screen's own 320 at each side (0, 0: not wider) */
int video_wide_scene(void);        /* main.c: 0: the game shows its opening or title, pictures as wide as its own screen; 2: surely a stage or a menu; 1: not known */
extern bool video_wide_always;     /* test: the sides are also filled where no stage is found */
extern int video_wide_hud;         /* the game's own display over the stage: 1 at the wider picture's edges, 0 in its middle */
/* what lies beside the screen (wide_side.c): the picture of the frame about to be drawn, looked at before; how far the
   wider picture reaches beyond the screen; the same picture with the game's camera moved to that side; the rest */
bool video_wide_picture(const uint16_t *v, bool anew, int need[2]);   /* false: no stage. need: [0] left, [1] right, 0 = nothing */
typedef struct { int got, layers;               /* how far the stage moved on the screen; how many of its layers moved */
                 int moved, partly, still, other, lost, fresh; } VideoSide;   /* columns of 16 pixels that are no layer of the stage:
                                                                moved with it; less far (farther back); not at all; otherwise; gone;
                                                                not in the screen's own picture */
void video_wide_judge(const uint16_t *v, const uint16_t *moved, int want, VideoSide *s);
bool video_wide_side(int right, const uint16_t *moved, const uint16_t *now, const uint16_t *pal, int want, VideoSide *s);   /* now: the colours of the moved one, pal: the picture's; false: not taken */
bool video_wide_again(int need[2]);             /* a side told more of the stage: true, with what is needed now */
void video_wide_finish(void);
void video_wide_none(void);                     /* nothing was looked at before: the picture is taken as it is drawn */
int  video_wide_layers(int base[], int place[], int max);   /* the stage's layers: first sprite, place counted in pixels */
bool video_wide_touched(int right);             /* something that is not of the display lies at that edge */
bool video_wide_doubt(int right, bool any);     /* something new stands in that half: of the stage or of the display? */
uint16_t video_lspc_read(uint32_t a);
void video_lspc_write(uint32_t a, uint16_t v);
void video_end_frame(void);
uint32_t video_color(uint16_t c);

/* disc.c */
bool   disc_open(const char *cue_or_bin);
bool   disc_archive_is_cd(const char *zip, char *title, size_t size); /* ZIP with a CUE sheet or ISO, not a cartridge set */
long   disc_file_size(const char *name);
long   disc_read_file(const char *name, uint8_t *dst, long max);
bool   disc_read_sector(uint32_t lba, uint8_t *out);
void   disc_root_info(uint32_t *lba, uint32_t *sectors);
int    disc_track_count(void);
uint32_t disc_track_lba(int track);            /* logical INDEX 01; track count + 1 is the lead-out */
void   cd_dma_reset(void);
bool   disc_track_info(int track, uint32_t *lba, uint32_t *frames);
size_t disc_read_audio(uint32_t lba, uint32_t nframes, int16_t *out);
uint32_t disc_id(void);
int    disc_file_count(void);
const char *disc_file_name(int i);

/* cart.c */
bool     cart_load(const char *path, int four_player);   /* -1: use the conventional set name for board selection */
const char *cart_set_name(void);               /* MAME set name of the loaded cartridge (.neo: identified) */
const char *cart_settings_set(void);           /* canonical settings key for a recognized board variant, or NULL */
const char *cart_canonical_set(const char *set); /* canonical name for a known ZIP alias */
uint32_t cart_bank_offset(void);
uint32_t cart_standard_bank_base(uint32_t n);
void     cart_bank_name(uint32_t base, char *name, size_t size);
enum { CART_MAX_MEDIA_BANKS = 72 };           /* 64 SMA and 8 standard selector values */
size_t   cart_media_banks(uint32_t offsets[CART_MAX_MEDIA_BANKS]); /* SIZE_MAX for dynamic PVC selects */
void     cart_set_bank(uint32_t n);
void     cart_set_bank_base(uint32_t base);
uint32_t cart_id(void);
void     hle_print_dips(void);
size_t   hle_dips_text(char *buf, size_t n);
const char *cart_title(const char *set, const char **year, const char **maker);
bool     cart_probe(const char *path, bool *kizuna);
bool     cart_neo_info(const char *path, char name[34], char maker[18], unsigned *year);
/* cart_prot.c */
bool     cart_prot_known(const char *set);
void     cart_prot_load(const char *set, bool decrypted);
extern int cart_fix_banktype;
void     cart_prot_reset(void);
bool     cart_prot_read16(uint32_t a, uint16_t *v);
bool     cart_prot_write16(uint32_t a, uint16_t v);
bool     cart_prot_write8(uint32_t a, uint8_t v);

/* hle_bios.c */
void hle_boot(void);
bool hle_load_file(const char *name, int bank, uint32_t offset);
void hle_frame(void);
void hle_aot_instr_hook(unsigned int pc);
void hle_aot_break_check(unsigned int pc);
void hle_watchdog_kick(void);              /* the 68000 wrote $300001 */
bool hle_watchdog_line(void);              /* once per raster line; true after a watchdog reset */
void hle_load_cart_bios(const char *game_zip);   /* optional cartridge BIOS from the user's files */
void hle_bios_set_header(void);
const uint8_t *hle_board_fix(void);             /* the BIOS's sfix while $3A000B selects it, else NULL */
extern bool ngl_fix_board;
bool hle_load_bios_data(const char *path); /* NULL/invalid -> generate tables */   /* once per frame (CD-DA mailbox) */

/* main.c, ArcadeRecomp, for the wider view: the 68000 alone, without sound, picture and files */
extern bool ngl_quiet;
void ngl_quiet_lines(int from, int to);
/* wide_side.c */
extern uint32_t ngl_hold_cell;             /* a word of work RAM that is held at a value while the game runs; 0: none */
extern bool ngl_hold_hit;                  /* the game wrote to it */
void wide_side_hold(void);
void wide_side_frame(bool drawn);          /* as a frame begins */
void wide_side_vblank(void);               /* before its VBlank interrupt */
void wide_side_lost(void);                 /* another state was loaded */
double wide_side_ms(void);                 /* test: how long the last frame's part took */
void wide_side_told(const char *path);     /* the game ends: how the wider view went, for whoever tries it */
void wide_side_load(double ms);            /* a frame that was drawn took so long: a slow PC does less of this */
int  wide_side_help(void);                 /* a helper's life (side_helper.h) */
bool ngl_side_start(void *start);   /* main.c: how this game was started, a SideStart */
void cart_guest(const char *set, uint8_t *prom, uint32_t size);   /* cart.c: the same cartridge for a helper: the program alone */

/* sound.cpp */
void sound_init(void);
void sound_reset_z80(void);
void sound_run_line(void);              /* one raster line of Z80 + YM */
void sound_write_cmd(uint8_t cmd);
void sound_write_cmd_at(uint8_t cmd, int pos68k);   /* 68000 write: reaches the Z80 at that point of the line */
int  ngl_line_pos(void);                           /* 68000 cycle position in the current line (end of the
                                                      current instruction), the same in both execution modes */
int  ngl_musashi_insn_pos(void);
extern int ngl_seg_break;                          /* set: the 68000 run stops after the current instruction */
void ngl_seg_request_break(void);                  /* the next line event changed (raster timer write) */
int  sound_fetch(int16_t *out, int max_frames); /* 44.1 kHz Stereo */
int  sound_output_rate(void);
void sound_end_frame(void);

/* main.c */
void port_log(const char *fmt, ...);

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = (uint8_t)v; }
static inline void wr32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = (uint8_t)v; }

#ifdef __cplusplus
}
#endif
#endif
