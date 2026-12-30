/* LSPC model: line-based renderer for sprites (incl. zoom, sticky chains, auto animation) and the FIX layer,
 * plus VRAM port and raster timer. VRAM layout:
 *   $0000-$6FFF SCB1  tile numbers/attributes (64 words per sprite)
 *   $7000-$74FF FIX map (40 columns x 32 rows, column-wise)
 *   $8000       SCB2  zoom ($8000+n: bits 11-8 horizontal, 7-0 vertical)
 *   $8200       SCB3  Y/sticky/height
 *   $8400       SCB4  X */
#include "ngcd.h"
#include "button_art.h"
#include <string.h>
#include <stdlib.h>
static int watch_vram = -1;
static int raster_writes;      /* sprites changed while the middle of the picture was drawn (see wide_v) */
/* diagnostics: NGL_LSPCLOG=prefix:F[:N] records frame F (and the next N-1) for the LSPC simulation (tools/lspc_sim): prefix.vram
   (VRAM at the start of the frame), prefix.lo (zoom table), prefix.wr (LSPC register writes with line and
   pixel) and prefix.spr (the sprites drawn per line) */
static FILE *lspclog_wr, *lspclog_spr, *lspclog_pix;
static long lspclog_frame = -1, lspclog_frames = 1;
static char lspclog_prefix[512];
static int lspclog_vpos(void) { return ng->vpos + 264 * (int)((long)ng->frame - lspclog_frame); }
static int vram_log(uint16_t a, int pos);
static void vram_retime(int idx, int pos);

#define MAX_SPRITES      381
#define MAX_PER_LINE     96

/* byte k of a tile row -> bit plane spr_plane[k]; can be overridden via NGL_SPR_PLANES (diagnostics) */
static int spr_plane[4] = { 1, 0, 3, 2 };  /* NGCD: words byte-swapped compared to the cartridge format */

static uint64_t plane_bits[4][256];        /* byte k of a tile row -> its eight pixels, a byte each (pixel 0 lowest) */
static void build_planes(void)
{
    for (int k = 0; k < 4; k++)
        for (int v = 0; v < 256; v++) {
            uint64_t r = 0;
            for (int s = 0; s < 8; s++) r |= (uint64_t)(((v >> s) & 1) << spr_plane[k]) << (8 * s);
            plane_bits[k][v] = r;
        }
}

static uint32_t color_lut[0x10000];
static uint8_t  hzoom_mask[16][16];  /* [zoom][source pixel] = visible? */

/* order in which pixels are added when zooming horizontally. */
static const uint8_t hzoom_order[16] = { 8, 4, 12, 2, 14, 6, 10, 0, 9, 3, 15, 7, 13, 1, 11, 5 };

uint32_t video_color(uint16_t c)
{
    return color_lut[c];
}

/* ArcadeRecomp: how far apart two colours are, 0 to 765 */
static inline int colour_apart(uint32_t a, uint32_t b)
{
    int d = 0;
    for (int k = 0; k < 24; k += 8) { const int i = (int)(a >> k & 0xFF) - (int)(b >> k & 0xFF); d += i < 0 ? -i : i; }
    return d;
}

static void build_color_lut(void)
{
    for (int c = 0; c < 0x10000; c++) {
        int r = ((c >> 8) & 0xF) << 1 | ((c >> 14) & 1);
        int g = ((c >> 4) & 0xF) << 1 | ((c >> 13) & 1);
        int b = ((c >> 0) & 0xF) << 1 | ((c >> 12) & 1);
        int dark = (c >> 15) & 1;
        /* 5 bits + dark bit -> 6-bit intensity -> 8 bits */
        r = (r << 1 | !dark); g = (g << 1 | !dark); b = (b << 1 | !dark);
        r = r * 255 / 63; g = g * 255 / 63; b = b * 255 / 63;
        color_lut[c] = 0xFF000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
    }
}

static void build_hzoom(void)
{
    memset(hzoom_mask, 0, sizeof hzoom_mask);
    for (int z = 0; z < 16; z++)
        for (int k = 0; k <= z; k++)
            hzoom_mask[z][hzoom_order[k]] = 1;
}

/* fallback if 000-lo.lo is missing: uniform line selection. */
static void build_zoomy_fallback(void)
{
    for (int z = 0; z < 256; z++)
        for (int l = 0; l < 256; l++) {
            int src = (l <= z) ? (l * 256) / (z + 1) : 255;
            ng->zoomy[z << 8 | l] = (uint8_t)src; /* high nibble = tile, low = line */
        }
}

void video_init(const char *lo_rom_path)
{
    build_color_lut();
    build_hzoom();
    if (getenv("NGL_WATCH_VRAM")) watch_vram = (int)strtol(getenv("NGL_WATCH_VRAM"), NULL, 16);
    const char *pl = getenv("NGL_SPR_PLANES");
    if (ng->sys == SYS_AES) {          /* C-ROM pairs byte-interleaved: planes 0,2,1,3 (Geolith geo_lspc.c) */
        static const int cart_planes[4] = { 0, 2, 1, 3 };
        memcpy(spr_plane, cart_planes, sizeof spr_plane);
    }
    if (pl && strlen(pl) == 4) for (int k = 0; k < 4; k++) spr_plane[k] = pl[k] - '0';
    build_planes();
    extern bool cart_have_lo;
    bool ok = ng->sys == SYS_AES && cart_have_lo;   /* cartridge: table already from the set */
    if (!ok && lo_rom_path) {
        FILE *f = fopen(lo_rom_path, "rb");
        if (f) {
            ok = fread(ng->zoomy, 1, 0x10000, f) == 0x10000;
            fclose(f);
        }
    }
    if (!ok) {
        port_log("note: 000-lo.lo not found, using a generated zoom table\n");
        build_zoomy_fallback();
    }
}

/* ---------- LSPC-Register --------------------------------------------- */
uint16_t video_lspc_read(uint32_t a)
{
    switch (a & 0xE) {
    case 0x0: case 0x2: return ng->vram[ng->vram_addr];
    case 0x4: return ng->vram_mod;
    case 0x6: case 0xE: {
        /* line counter: $F8-$FF vertical sync, $100-$10F top border, $110-$1EF picture, $1F0-$1FF bottom
           border (VBlank starts at $1F0); vpos 0 is $100, the first picture line (vpos 16) $110 */
        unsigned line = ng->vpos < 0x100 ? (unsigned)ng->vpos + 0x100 : (unsigned)ng->vpos - 8;
        return (uint16_t)(line << 7 | (ng->anim_counter & 7));
    }
    }
    return 0xFFFF;
}

void video_lspc_write(uint32_t a, uint16_t v)
{
    /* a long write (move.l) reaches the LSPC as two words; both come with the end of the instruction, but the
       68000 puts the first word on the bus 4 cycles before the second: correct its timing once the second
       arrives (only VRAM data and the timer load depend on the write time) */
    static int last_reg = -1, last_pos, last_wlog = -1, last_line = -1;
    int pos = ngl_line_pos(), reg = (int)(a & 0xE);
    if (reg == last_reg + 2 && pos == last_pos && ng->vpos == last_line) {
        if (last_reg == 0x2 && last_wlog >= 0) vram_retime(last_wlog, pos - 4);
        if (last_reg == 0xA && (ng->lspc_mode & 0x20)) ng->timer_count -= 2;
    }
    last_reg = reg; last_pos = pos; last_wlog = -1; last_line = ng->vpos;
    if (lspclog_wr) fprintf(lspclog_wr, "%d %d %x %04x\n", lspclog_vpos(), pos / 2, (unsigned)reg, v);
    switch (reg) {
    case 0x0: ng->vram_addr = v; break;
    case 0x2:
        if (ng->vram_addr == watch_vram)
            port_log("VRAM[%04x]=%04x PC=%06x frame %llu line %d\n", ng->vram_addr, v, cpu_debug_pc(), (unsigned long long)ng->frame, ng->vpos);
        last_wlog = vram_log(ng->vram_addr, pos);
        ng->vram[ng->vram_addr] = v;
        if ((ng->vram_addr & 0x8000) && ng->vpos > 110 && ng->vpos < 200) raster_writes += !ngl_quiet;
        ng->vram_addr = (uint16_t)((ng->vram_addr & 0x8000) | ((ng->vram_addr + ng->vram_mod) & 0x7FFF));
        break;
    case 0x4: ng->vram_mod = v; break;
    case 0x6: ng->lspc_mode = v; break;
    case 0x8: ng->timer_reload = (ng->timer_reload & 0xFFFF) | (uint32_t)v << 16; break;
    case 0xA:
        ng->timer_reload = (ng->timer_reload & 0xFFFF0000u) | v;
        if (ng->lspc_mode & 0x20) {     /* loaded 2 pixels after the write, see run_line_68k */
            ng->timer_count = pos / 2 + 2 + (int64_t)ng->timer_reload + 1;
            ngl_seg_request_break();
        }
        break;
    case 0xC: /* IRQ acknowledge: bit 1 = raster timer, bit 2 = VBlank */
        if (v & 2) ng->irq_pending &= ~(1 << IRQ_TIMER);
        if (v & 4) ng->irq_pending &= ~(1 << IRQ_VBLANK);
        cpu_update_irq();
        break;
    }
}

void video_end_frame(void)
{
    if (!(ng->lspc_mode & 0x08)) {
        if (ng->anim_timer == 0) {
            ng->anim_counter++;
            ng->anim_timer = (uint8_t)(ng->lspc_mode >> 8);
        } else {
            ng->anim_timer--;
        }
    }
}

/* ---------- pixel decoding -------------------------------------------- */
/* row y of a sprite's tile into the line buffer from screen x on (blocks of 8x8: right half first, then the left) */
static inline void spr_row(uint16_t *line, int x, int zoom_x, const uint8_t *tile, int y, bool hflip, uint16_t pbase)
{
    const uint8_t *r = tile + (y >= 8 ? 32 : 0) + (y & 7) * 4, *l = r + 64;
    const uint64_t a = plane_bits[0][l[0]] | plane_bits[1][l[1]] | plane_bits[2][l[2]] | plane_bits[3][l[3]],
                   b = plane_bits[0][r[0]] | plane_bits[1][r[1]] | plane_bits[2][r[2]] | plane_bits[3][r[3]];
    if (!(a | b)) return;
    const uint8_t *mask = hzoom_mask[zoom_x];
    pbase |= 0x8000;
    for (int i = 0; i < 16; i++) {
        if (!mask[i]) continue;
        const int sx = hflip ? 15 - i : i;
        const int c = (int)((sx < 8 ? a >> (8 * sx) : b >> (8 * (sx - 8))) & 15);
        if (c) line[x & 0x1FF] = (uint16_t)(pbase | c);
        x++;
    }
}

static inline int fix_pixel(const uint8_t *tile, int x, int y)
{
    static const uint8_t col_off[4] = { 0x10, 0x18, 0x00, 0x08 };
    uint8_t v = tile[col_off[x >> 1] + y];
    return (x & 1) ? v >> 4 : v & 15;
}

/* ---------- line renderer -----------------------------------------------
 * The LSPC works on a sprite line in three steps (measured in a Verilator simulation of the MiSTer core's
 * LSPC2, transcribed from the chip by Furrtek; tools/lspc_sim):
 *   line D-2: parse - SCB3 (Y, size, sticky bit) of sprites 1, 2, ... in turn, from about pixel 1 of the line
 *             (lines start where the line counter steps), 0.8 pixels per sprite, 1.6 for a sprite that goes
 *             into the list of active sprites (up to 96);
 *   line D-1: render - list entry k reads SCB2/SCB3/SCB4 at pixel 4k and its SCB1 tile at pixel 4k+6, and
 *             draws into the line buffer (palette indexes);
 *   line D:   output - the line buffer through the palette, with the FIX layer.
 * The VRAM is read as it is at those moments: writes of the current line are logged with their pixel, and
 * vram_at() undoes the ones that come later. All three steps run at the end of a line, so a write in line L
 * reaches the parse of line L+2 or L+3 and the render of line L+1 or L+2, depending on its pixel. */
static uint16_t sprbuf[2][512];          /* palette index | $8000, 0 = empty; 512 wide because of overflow */
static uint16_t act_list[4][97];         /* active sprites per line (by vpos & 3), 0-terminated */

#define WLOG_MAX 1024
static struct { uint16_t addr, old; int px; } wlog[WLOG_MAX];
static int nwlog;
static uint32_t wstamp[0x8800], wline = 1;   /* written in the current line if wstamp == wline */

void video_log_irq(int px) { if (lspclog_wr) fprintf(lspclog_wr, "# irq %d %d\n", lspclog_vpos(), px); }

/* palette writes of the current line: the palette is read while the line is shown, pixel x of the picture at
   pixel 14 + x of the line (CHBL in the simulation: picture from pixel counter $10E to $0CD) */
#define PLOG_MAX 1024
static struct { uint16_t idx, old; uint8_t bank; int px; } plog[PLOG_MAX];
static int nplog;
static uint32_t pstamp[2][0x1000];

void video_pal_log(int bank, int idx)
{
    if (nplog >= PLOG_MAX) return;
    plog[nplog].idx = (uint16_t)idx; plog[nplog].bank = (uint8_t)bank; plog[nplog].old = ng->pal[bank][idx];
    plog[nplog].px = ngl_line_pos() / 2;
    nplog++;
    pstamp[bank][idx] = wline;
}

static inline uint16_t pal_at(int bank, int idx, int px)
{
    uint16_t v = ng->pal[bank][idx];
    if (pstamp[bank][idx] != wline) return v;
    for (int i = nplog - 1; i >= 0; i--)
        if (plog[i].idx == idx && plog[i].bank == bank && plog[i].px > px) v = plog[i].old;
    return v;
}

void video_line_begin(void)
{
    {   /* palette writes running over the end of the previous line belong to this line (stamped below) */
        int keep = 0;
        for (int i = 0; i < nplog; i++) if (plog[i].px >= 384) { plog[keep] = plog[i]; plog[keep].px -= 384; keep++; }
        nplog = keep;
    }
    /* writes that land after the end of the previous line (the last instruction ran over it) belong to
       this line */
    int keep = 0; wline++;
    for (int i = 0; i < nwlog; i++)
        if (wlog[i].px >= 384) { wlog[keep] = wlog[i]; wlog[keep].px -= 384; wstamp[wlog[keep].addr] = wline; keep++; }
    nwlog = keep;
    for (int i = 0; i < nplog; i++) pstamp[plog[i].bank][plog[i].idx] = wline;
    if (lspclog_frame < 0 && !lspclog_prefix[0]) {
        const char *e = getenv("NGL_LSPCLOG"); const char *c = e ? strrchr(e, ':') : NULL;
        const char *c2 = c; if (c) { while (c2 > e && c2[-1] != ':') c2--; }
        if (c && c2 > e && c2 - 1 > e && strchr(e, ':') != c) {   /* prefix:F:N */
            snprintf(lspclog_prefix, sizeof lspclog_prefix, "%.*s", (int)(c2 - 1 - e), e);
            lspclog_frame = atol(c2); lspclog_frames = atol(c + 1); if (lspclog_frames < 1) lspclog_frames = 1;
        } else if (c) { snprintf(lspclog_prefix, sizeof lspclog_prefix, "%.*s", (int)(c - e), e); lspclog_frame = atol(c + 1); }
        else lspclog_prefix[0] = 1;
    }
    if (ng->vpos == 0 && lspclog_frame >= 0 && (long)ng->frame == lspclog_frame && !lspclog_wr) {
        char p[600]; FILE *f;
        snprintf(p, sizeof p, "%s.vram", lspclog_prefix);
        if ((f = fopen(p, "wb"))) { fwrite(ng->vram, 2, 0x8800, f); fclose(f); }
        snprintf(p, sizeof p, "%s.lo", lspclog_prefix);
        if ((f = fopen(p, "wb"))) { fwrite(ng->zoomy, 1, 0x10000, f); fclose(f); }
        snprintf(p, sizeof p, "%s.wr", lspclog_prefix); lspclog_wr = fopen(p, "w");
        snprintf(p, sizeof p, "%s.spr", lspclog_prefix); lspclog_spr = fopen(p, "w");
        snprintf(p, sizeof p, "%s.pix", lspclog_prefix); lspclog_pix = fopen(p, "wb");
        {   /* graphics for the simulation: sprite tiles with their plane order, FIX tiles (unbanked part) */
            bool cart = ng->sys == SYS_AES && ng->crom;
            snprintf(p, sizeof p, "%s.gfx", lspclog_prefix);
            if ((f = fopen(p, "wb"))) {
                uint32_t n = cart ? ng->crom_size : (uint32_t)sizeof ng->spr;
                fwrite(spr_plane, sizeof spr_plane, 1, f); fwrite(&n, 4, 1, f);
                fwrite(cart ? ng->crom : ng->spr, 1, n, f); fclose(f);
            }
            snprintf(p, sizeof p, "%s.fix", lspclog_prefix);
            const uint8_t *bf = hle_board_fix();
            if ((f = fopen(p, "wb"))) {
                uint32_t n = bf ? 0x20000 : (ng->sys == SYS_AES && ng->fix_size > 0x20000 ? ng->fix_size : 0x20000);
                fwrite(bf ? bf : ng->fix, 1, n, f); fclose(f);
            }
        }
        if (lspclog_wr) fprintf(lspclog_wr, "regs %04x %04x %04x %04x %08x %02x\n", ng->vram_addr, ng->vram_mod, ng->lspc_mode, ng->anim_counter, ng->timer_reload, ng->anim_timer);
    }
    if (ng->vpos == 0 && lspclog_wr && (long)ng->frame == lspclog_frame + lspclog_frames) {
        fclose(lspclog_wr); lspclog_wr = NULL;
        if (lspclog_spr) fclose(lspclog_spr);
        lspclog_spr = NULL;
        if (lspclog_pix) fclose(lspclog_pix);
        lspclog_pix = NULL;
        lspclog_frame = -2;
    }
}

/* the LSPC carries a CPU write out in its next CPU slot: fast VRAM (SCB2-4) at pixels 1 mod 4, slow VRAM
   (SCB1, FIX) at pixels 0 mod 4 and at least one pixel later (measured in the simulation) */
static int vram_land(uint16_t a, int pos)
{
    int px = pos / 2;
    return a >= 0x8000 ? px + ((1 - px) & 3) : px + 1 + ((-(px + 1)) & 3);
}

static void vram_retime(int idx, int pos) { wlog[idx].px = vram_land(wlog[idx].addr, pos); }

static int vram_log(uint16_t a, int pos)
{
    if (a >= 0x8800 || nwlog >= WLOG_MAX) return -1;
    wlog[nwlog].addr = a; wlog[nwlog].old = ng->vram[a]; wlog[nwlog].px = vram_land(a, pos);
    wstamp[a] = wline;
    return nwlog++;
}

/* VRAM word as it was at pixel px of the current line */
static inline uint16_t vram_at(uint16_t a, int px)
{
    if (wstamp[a] != wline) return ng->vram[a];
    uint16_t v = ng->vram[a];
    for (int i = nwlog - 1; i >= 0; i--)
        if (wlog[i].addr == a && wlog[i].px > px) v = wlog[i].old;
    return v;
}

/* parse for line vpos (runs at the end of line vpos-2) */
static void parse_line(int vpos)
{
    uint16_t *list = act_list[vpos & 3];
    int nact = 0, y = 0, rows = 0, t5 = 5;          /* t5: time in 1/5 pixel */
    for (int n = 1; n < MAX_SPRITES && nact < MAX_PER_LINE; n++) {
        uint16_t scb3 = vram_at((uint16_t)(0x8200 + n), t5 / 5);
        if (!(scb3 & 0x40)) { y = 0x200 - (scb3 >> 7); rows = scb3 & 0x3F; }
        bool on = false;
        if (rows) {
            int sline = (vpos - y) & 0x1FF;
            on = rows > 0x20 || sline < rows * 16;
        }
        if (on) list[nact++] = (uint16_t)n;
        t5 += on ? 8 : 4;
    }
    list[nact] = 0;
}

/* ---------- ArcadeRecomp, the wider view ---------------------------------
 * More of the stage at the left and right of the picture, for a wide screen, without touching the game: the
 * picture of 320 columns, the game's memory, save states and online play stay exactly as they are.
 *
 * A game of The King of Fighters' kind builds each layer of a stage from 32 single sprite columns of 16 pixels,
 * a ring of 512 pixels that it scrolls as a whole. It switches the columns beside the screen off (height 0) and
 * loads a column's tiles only shortly before it comes into the picture, so the far side of the ring still shows
 * the stage from 512 pixels away. For the wider view:
 *   - every such ring is followed frame by frame: where it is (unwrapped), which column of the stage each of the
 *     32 sprites holds, and the tiles of every column the game has loaded so far (kept after the game loads
 *     another column into that sprite);
 *   - a column beside the screen is drawn with the height of the ring's columns, from the sprite if it holds the
 *     right column, else from the kept tiles; a column the game has not loaded yet (or the end of the stage) is
 *     not drawn, and the wider picture is moved sideways instead (wide_shift) so that it shows known stage only;
 *   - everything else (fighters, objects) is drawn where the game put it;
 *   - a layer need not use all 32 places of its ring: one of 24 to 32 columns is followed the same way (a far
 *     layer of 28 columns, say), the places without a sprite simply never hold a column.
 * The game's own display over the stage (the HUD: life bars, timer, names, portraits) is not part of the stage and
 * does not move with it: see "the HUD in the wider view" below.
 * Own lists and line buffers; nothing here writes to the game's memory. */
#define WIDE_PER_LINE 256
#define RING_MAX 8
#define RING_MIN 24                      /* fewer single columns in a row are not taken for a layer of a stage */
#define RING_COLS 256                    /* columns of a stage that are kept: 4096 pixels */
#define RING_NONE (-0x40000000)
#define RING_KEEP 240
#define RING_WRAPS 3
#define WIDE_HOLD 40
#define WIDE_BLANK 8                      /* a picture of one colour for longer than this: the scene is over */
#define OWN_MAX 48
typedef struct {
    int base;                            /* first of the layer's sprites, 0 = unused */
    int was;                             /* the base its tiles[] are of, also when it is not used now */
    int lost;                            /* frames for which it is not to be found (kept for RING_KEEP) */
    uint16_t y;                          /* the shown columns' height on the screen, as in SCB3 */
    int n;                               /* how many sprites it has: RING_MIN to 32 */
    bool found, periodic;                /* periodic: the game lets the ring wrap in the picture (an endless layer) */
    bool fresh;                          /* loaded anew with nothing in it that was known, and not scrolled since */
    int wraps;                           /* so many columns came in at the other side as they were since the game last loaded others */
    int scroll;                          /* unwrapped: the stage column c is at screen x = c * 16 - scroll */
    int rows;                            /* height of the columns the game shows, 0 = none shown */
    int reach_l, reach_r;                /* this frame: pixels beside the screen that are known (ring_reach) */
    int own;                             /* and how far it is moved against the other layers: a layer of fewer than 32
                                            sprites is a far one that the game loads whole. It is hardly wider than the
                                            wider picture and would hold that at the stage's middle; it scrolls slower
                                            than the ground anyway, so some pixels more or less are not to be seen */
    int front;                           /* a layer that lies before the fighters: for so many frames more it counts as one that shows something */
    int origin;                          /* the stage column kept in tiles[0] */
    int held[32];                        /* the stage column a sprite holds */
    bool doubt[32];                      /* held[] was a guess (a write beside the screen that looked like an animation) */
    uint16_t seen[32][64];               /* the sprite's tiles as last looked at */
    uint16_t tiles[RING_COLS][64];
    uint8_t known[RING_COLS];            /* 0 no, 1 seen, 2 assumed, 3 only seen with the camera moved (side_learn) */
    uint8_t told[RING_COLS];             /* tiles[] are what the picture with the moved camera shows: rather those than the sprite's own */
    uint8_t shown[RING_COLS];            /* the game had it in its own picture (ring_shown): 1; 2 the picture with the moved camera had it (side_learn) */
    uint8_t looked[RING_COLS];           /* a picture with the moved camera had it as it is kept: no guess any more */
    uint8_t fits[RING_COLS][2];          /* seen from its right [0] or left [1] neighbour, does the stage go on with it: 0 not asked, 1 yes, 2 no (ring_ends) */
    int end_l, end_r;                    /* this frame: pixels beside the screen at which the stage ends, 512 = no end is seen */
} Ring;
static Ring rings[RING_MAX];
/* what is known of the stage, for a saved moment (savestate.c); NULL: nothing is */
void *video_wide_known(size_t *bytes, bool saving)
{
    bool any = !saving;
    for (int k = 0; k < RING_MAX; k++) any |= rings[k].base != 0;
    *bytes = sizeof rings;
    return any ? rings : NULL;
}
static uint16_t widebuf[2][512];
static uint16_t wide_y[MAX_SPRITES];      /* the height of a column that is shown in the wider picture only */
static uint16_t wide_list[4][WIDE_PER_LINE + 1];
static uint8_t wide_rows[MAX_SPRITES];            /* height for a column the game switched off, 0 = leave it off */
static const uint16_t *wide_src[MAX_SPRITES];     /* its tiles if not the sprite's own */
static int8_t wide_own[MAX_SPRITES];              /* moved by so much more (Ring.own) */
static int wide_shift, wide_m;                    /* this frame: sideways move, columns more at each side */
static bool wide_was_live;
int video_wide_w = SCREEN_W;
bool video_wide_live = false;
/* the picture of the frame about to be drawn, looked at before (wide_side.c); NULL: the VRAM as it is while the lines are
   drawn. A game that changes its sprites in the middle of the picture is drawn from the VRAM in any case. */
static const uint16_t *wide_v;
static bool wide_ready;                           /* wide_stage and wide_rest are done for this frame */
static int wide_raster;
static const uint16_t *fix_v;                     /* the FIX map that is looked at: NULL = the VRAM */
#define WV(a) ((wide_v ? wide_v : ng->vram)[a])
#define FV(a) ((fix_v ? fix_v : ng->vram)[a])

/* ---------- ArcadeRecomp, the HUD in the wider view -----------------------
 * The stage may be shown moved sideways (wide_shift) and reaches further than the picture of 320. What the game
 * shows OVER the stage belongs to the screen, not to the stage: it must not move with it, and on a wider screen it
 * belongs at that screen's edges. Two kinds, both found from how they behave, not from a game's addresses:
 *   - the FIX layer (life bars, timer, names, power bars, credits in The King of Fighters): all of it;
 *   - sprites that stay where they are on the screen while the stage scrolls by (portraits): a chain that kept
 *     its place while the stage moved HUD_TRAVEL pixels, and that lies above every layer of the stage. Once found
 *     it is remembered for HUD_KEEP frames with a stage, so the next round has it from its first frame;
 *   - of these at once, before the stage has moved: a flat chain (3 tiles high at most) at the edge beside a life
 *     bar, in the bar's lines, that keeps its place for HUD_STILL frames;
 *   - a line of single letters across the middle of the screen ("MISSION 1"), once all of them rest while the stage moves on:
 *     LETTERS or more as tall and at one height, and not on one grid of 16 pixels like the columns that make up a thing. With
 *     one letter of such a line all of them are the HUD's, also those that still fly or creep to their place, and with a line
 *     the next one. The letters are remembered by their tiles: the next time they are known one by one, from the first frame on;
 *   - a chain HUD_BANNER pixels wide or more that lies about the very middle of the screen (what a game writes
 *     across the screen when a round ends), a strip of at most 3 tiles' height at full size: in the middle for
 *     as long as it lies there. A fighter is narrower or taller, a shadow is not at full size;
 *   - the same written in several pieces: see text_frame.
 * Each piece is of the left half, the right half or the middle of the screen. With video_wide_hud the left pieces
 * are drawn hud_e columns further left and the right ones further right (hud_e = the columns more at each side, so
 * they keep their distance to the edge whatever the window's shape); the middle stays in the middle. A bar that
 * runs through the middle (a life bar into the timer) is cut beside its middle piece, and the cut is filled with
 * the bar's own last column. Without video_wide_hud everything stays in the middle, at rest. */
#define HUD_KEYS MAX_SPRITES               /* a chain each (a text may be some thirty of them) */
#define HUD_TRAVEL 24
#define HUD_KEEP 3600
#define HUD_BANNER 144
#define HUD_GROUND 184                     /* lower down, a wide flat thing in the middle is a fighter on the ground */
#define HUD_EDGE 32
#define HUD_STILL 4
#define HUD_STAY 60
#define LETTERS 5
typedef struct { uint32_t key, last, since; int cam0, cam1; bool used, hud; } HudKey;   /* a chain by place, height and length */
static HudKey hud_keys[HUD_KEYS];
static uint32_t hud_now;                          /* frames with a stage, counted */
static int hud_cam, hud_e;
static uint8_t wide_hud[MAX_SPRITES];             /* 0: of the stage. Of the HUD: 1 left, 2 middle, 3 right, 4 middle moved by
                                                     vs_move; figures of a screen without a stage: 5 left, 6 right by back_d;
                                                     what lies beside the pair of names: 7 left, 8 right (vs_place);
                                                     9 a text across the screen (text_frame) */
static bool wide_of_ring[MAX_SPRITES];
static int hud_top_ring;                          /* the last sprite of the stage's layers */
/* the first sprite of a layer that lies before the fighters and shows something (bushes, a wall): what is drawn under it is of
   the stage, whatever it does with the camera moved (Metal Slug's soldiers who ride on a boat stay where they are). 0: none.
   Not in a game that has pieces of its display under such a layer (hud_under: one stood there for HUD_UNDER frames) */
static int hud_front; static bool hud_under;
#define FRONT_KEEP 1800
#define FRONT_MIN 8                        /* so many of its columns on the screen show something */
#define HUD_UNDER 300
static uint16_t fixline[SCREEN_W];                /* the FIX layer's pixels of the line just made, 0 = none */
static uint8_t fx_grp[32][40];                    /* its cells: 0 empty, 1 left, 2 middle, 3 right, 4 not shown */
static int8_t fx_off[32][40];                     /* and how many pixels further right than that (the pair of names) */
static short fx_cut[32][2];                       /* a bar ends towards the middle at these screen x (-1: none) */
/* A bar that goes from a piece at the edge to one in the middle (a life bar beside the clock) is made longer, evenly: what it
   tells stays true, a quarter full is a quarter full. Its dots x0 to x1 (x1 0: none), and for each dot of the longer one which of these */
typedef struct { short x0, x1, n; uint16_t src[VIDEO_WIDE_MAX]; } FixBar;
static FixBar fx_bar[32][2], fx_last_bar[32][2];
/* the plan before this one: a game that is late with its work clears a text when its line is already drawn */
static uint8_t fx_last_grp[32][40]; static int8_t fx_last_off[32][40]; static bool fx_empty[32];
static uint16_t fx_fill[32][2];                   /* a row blank from its edge on: this goes on to the wider picture's edge */
/* A curtain: to fade its picture in or out a game covers the screen with a pattern of the FIX layer, each column of cells alike from
   top to bottom (it opens from side to side) or each row from side to side. It goes over the whole wider picture: these columns
   spread over it, or this one cell from edge to edge */
#define CURTAIN 4                          /* columns that show something: a narrower one is a frame */
typedef struct { const uint8_t *td; uint8_t pal; } FixCell;
static FixCell cu_col[40], cu_cell[32];
static uint8_t cu_row[32];                        /* 0 no curtain in this row, 1 the columns, 2 the one cell */
static int cu_from, cu_to, cu_rows;               /* cu_rows: how many rows it covers */
#define CURTAIN_ROWS 20                    /* so many of 28: there is little else to be seen */
int video_wide_hud = 1;

/* A screen without a stage (choosing fighters, their order): the screen's background goes on to the sides, and
 * what the game shows stays as it is, in the middle, but for two things (both only with video_wide_hud):
 *   - a FIX row with a piece at each edge (the credits of both players): the two go to the wider screen's edges,
 *     where they are in a fight. Any other text stays whole and in place: on such a screen it can be anything;
 *   - figures (chains 5 tiles high or more) that stand wholly in one half of the screen step BACK_APART tenths of
 *     the columns more at a side away from the middle, with what is drawn over or under them in that half (their
 *     numbers), so two teams facing each other get some of the room the wider screen has. What lies across the
 *     middle (a VS between them, a heading) stays; so does a grid of single columns (portraits to choose from).
 * The background: BACK_MIN sprite columns or more side by side
 * from the screen's left edge on, with all sprites under them; beside the screen each line gets one colour of
 * the background in that line: of its larger colours the one nearest to the line above's (a gradient changes
 * little from line to line, so it goes on to the screen's edges; what is written or drawn on it does not, and
 * nothing is shown twice or mirrored). Only for a plain background (a colour, a gradient, a pattern:
 * few colours in a line's outer columns, measured the frame before) - a drawn picture has no such colour, a
 * screen with one stays as the game made it. */
#define BACK_MIN 20
#define BACK_PER_LINE 96
#define BACK_APART 3
#define BACK_EDGE 64                      /* the colours beside the picture are those of its outer columns */
static int back_top;                              /* the background's last sprite, 0: none */
/* A layer of the stage that ends inside the wider picture (a far layer no wider than the game needs for its own
   screen, at one end of the stage; or a stage just begun, of which little is known yet): the picture is moved
   sideways as far as the other layers allow, and what is still left open is not left black: each line goes on in
   the colour the layer has where it ends. For each side ([0] left, [1] right) the layer that lacks most there:
   its sprites hole_n0..hole_n1 are drawn once more into holebuf; hole_x: the screen x of its last column on that
   side. hole_n0 = 0: none. */
static int hole_n0[2], hole_n1[2], hole_x[2];
/* test: NGL_WIDE_LOG=file - a line per frame, see wide_log */
static FILE *test_log; static bool test_asked;
static int test_torn;                             /* pieces of the FIX layer torn apart */
/* Of the picture being drawn, for wide_decide: dots left open at each side in lines in which the game's own picture shows
   something all along that edge; how many such lines there are, and how many of them the FIX layer does not cover from the
   edge on (only those tell whether the stage goes on there); dots at the outer edge of a plain background that have
   another colour than the one that goes on beside it; with nothing to show wider, lines that are not plain at that edge.
   seen_*: what the last whole picture was like */
static int open_dots[2], edge_lines[2], told_lines[2], seam_dots, seam_lines[2];
static bool wide_draw, seen_plain, seen_edges;
/* A sky that stands still on the screen behind the stage (the last team's stage of The King of Fighters '97): the first sprites, 20 columns
   from edge to edge. It has nothing beside it and goes on as its own mirror image. Its outermost columns are left out: behind the
   edge of the arcade's screen the first one has a wrong piece. The number of its last sprite, 0: none */
static int sky_last;
/* A picture as wide as the arcade's screen that a game lays over the stage for a moment (Orochi's flash): it goes on at the sides
   in the same way. The first and last of its 20 sprites, two chains at the most; 0: none */
static int flash_first, flash_last;
static bool wide_dark;                            /* only because of the curtain: nothing is known of what is beside the screen */
#define SEAM_EDGE 16
static uint16_t holebuf[2][2][512];
static uint16_t hole_list[2][4][33];
static int back_d;                                /* how far the figures step apart */
static bool back_plain;
static int back_busy, back_lines;                 /* this frame: colours in the outer columns, summed over the lines */
static uint16_t backbuf[2][512];
static uint16_t back_list[4][BACK_PER_LINE + 1];

static inline int floor16(int a) { return a >= 0 ? a / 16 : -((15 - a) / 16); }
static inline int ring_x(int x, int from) { return ((x - from) & 0x1FF) + from; }   /* x mod 512 in [from, from + 512) */

/* single sprite columns of full width side by side from sprite n on, all at one height: how many. ring_at: as a
   layer of the stage (0: none). A column that is not shown may stand at another height: the game does not always
   move those along. */
static int cols_at(const uint16_t *v, int n)
{
    uint16_t s3 = v[0x8200 + n], s2 = v[0x8000 + n];
    int x = v[0x8400 + n] >> 7, len = 0; bool shown = s3 & 0x3F;
    if ((s3 & 0x40) || ((s2 >> 8) & 0xF) != 0xF) return 0;
    while (len < 32 && n + len < MAX_SPRITES) {
        uint16_t m3 = v[0x8200 + n + len];
        uint16_t m2 = v[0x8000 + n + len];
        if ((m3 & 0x40) || ((m2 >> 8) & 0xF) != 0xF) break;
        if (m3 & 0x3F) {
            if (!shown) { shown = true; s3 = m3; s2 = m2; }
            else if ((m3 >> 7) != (s3 >> 7) || (m2 & 0xFFF) != (s2 & 0xFFF)) break;
        }
        if ((v[0x8400 + n + len] >> 7) != ((x + 16 * len) & 0x1FF)) break;
        len++;
    }
    /* the last one heads a chain: not a column. But 32 of them are a whole ring, whatever stands behind it (Metal Slug:
       a chain that is not in use) */
    if (len < 32 && n + len < MAX_SPRITES && (v[0x8200 + n + len] & 0x40)) len--;
    return len;
}
static int ring_at(const uint16_t *v, int n)
{
    int len = cols_at(v, n);
    if (len < RING_MIN) return 0;
    /* 33 columns: the ring has 32, and the first of them, not shown and at another height, only looks like one */
    if (len == 32 && !(v[0x8200 + n] & 0x3F) && cols_at(v, n + 1) == 32) {
        int j = 1;
        while (j < 32 && !(v[0x8200 + n + j] & 0x3F)) j++;
        if (j < 32 && (v[0x8200 + n + j] >> 7) != (v[0x8200 + n] >> 7)) return 0;
    }
    return len;
}

/* column i holds something else now: what was found out about it is to be asked again, about its neighbours too */
static void ring_other(Ring *r, int i)
{
    r->looked[i] = 0;
    for (int k = i ? i - 1 : 0; k <= i + 1 && k < RING_COLS; k++) r->fits[k][0] = r->fits[k][1] = 0;
}

/* other tiles than the ones that are kept, more than an animation changes */
static bool ring_differs(const Ring *r, int i, const uint16_t *t)
{
    int rows = r->rows && r->rows < 32 ? r->rows : 32, other = 0;
    if (!r->known[i]) return true;
    for (int k = 0; k < rows; k++) other += r->tiles[i][2 * k] != t[2 * k];
    return other * 4 > rows;
}

static void ring_store(Ring *r, int c, const uint16_t *t, bool seen)
{
    int i = c - r->origin;
    if (i < 0 || i >= RING_COLS) return;
    if (ring_differs(r, i, t)) ring_other(r, i);
    memcpy(r->tiles[i], t, sizeof r->tiles[0]);
    r->told[i] = 0;
    if (seen || !r->known[i]) r->known[i] = seen ? 1 : 2;
}

static bool ring_has(const Ring *r, int c)
{
    if (r->periodic || ((c & 31) < r->n && r->held[c & 31] == c)) return true;
    int i = c - r->origin;
    return i >= 0 && i < RING_COLS && r->known[i];
}

/* the tiles of a column of the stage for the picture v: the sprite's that holds it, or what was kept of it; NULL: not known */
static const uint16_t *ring_tiles(const Ring *r, const uint16_t *v, int c)
{
    const int j = c & 31, i = c - r->origin, n = r->base + j;
    const bool kept = i >= 0 && i < RING_COLS && r->known[i];
    if ((r->periodic && r->n == 32) || (j < r->n && r->held[j] == c)) {
        if (!kept || !r->told[i] || (v[0x8200 + n] & 0x3F)) return &v[n * 64];
    }
    return kept ? r->tiles[i] : NULL;
}

/* a new scene: the ring as it is, taken as the stage from 96 pixels left of the screen to 96 right of it (what the
   game loads when a stage begins). If its columns are ones known from before (the next round on the same stage),
   everything that was known of that stage is kept: a sprite holds only columns 32 apart, so few places are to be
   tried, and more than half of the columns must be the same (the others may be animated), eight at least that
   differ from their neighbour. */
static void ring_reset(Ring *r, const uint16_t *v)
{
    static uint16_t old[RING_COLS][64];
    static uint8_t old_known[RING_COLS], old_shown[RING_COLS], old_looked[RING_COLS], old_fits[RING_COLS][2];
    int old_origin = r->origin; bool again = r->was == r->base;
    if (again) { memcpy(old, r->tiles, sizeof old); memcpy(old_known, r->known, sizeof old_known); memcpy(old_shown, r->shown, sizeof old_shown); memcpy(old_looked, r->looked, sizeof old_looked); memcpy(old_fits, r->fits, sizeof old_fits); }
    r->was = r->base;
    r->scroll = (-(v[0x8400 + r->base] >> 7)) & 0x1FF;
    r->periodic = false; r->fresh = true; r->wraps = 0;
    r->origin = floor16(r->scroll + 160) - RING_COLS / 2;
    memset(r->known, 0, sizeof r->known);
    memset(r->told, 0, sizeof r->told);
    memset(r->shown, 0, sizeof r->shown);
    memset(r->looked, 0, sizeof r->looked);
    memset(r->fits, 0, sizeof r->fits);
    for (int j = 0; j < r->n; j++) {
        int sx = ring_x(j * 16 - r->scroll, -96), c = floor16(r->scroll + sx);
        r->held[j] = c;
        r->doubt[j] = sx < 0 || sx > SCREEN_W - 16;     /* only assumed: at an end of the stage it is the other side's */
        memcpy(r->seen[j], &v[(r->base + j) * 64], sizeof r->seen[0]);
        ring_store(r, c, r->seen[j], !r->doubt[j]);
    }
    if (!again) return;
    int best = 0, by = 0;
    for (int d = -RING_COLS; d <= RING_COLS; d += 32) {
        int both = 0, same = 0, sure = 0;          /* (columns at the place assumed for them) */
        for (int j = 0; j < r->n; j++) {
            int c = r->held[j], i = c + d - old_origin;
            if (i < 0 || i >= RING_COLS || !old_known[i]) continue;
            both++;
            if (memcmp(old[i], r->seen[j], sizeof old[0])) continue;
            same++;
            if (memcmp(r->seen[j], r->seen[j ? j - 1 : 1], sizeof old[0])) sure++;
        }
        if (sure >= 8 && same * 2 > both && same > best) { best = same; by = d; }
    }
    if (!best) return;
    r->fresh = false;
    /* a column that is not the one assumed, but just the known one 32 further on or back: the sprite holds that */
    for (int j = 0; j < r->n; j++) {
        int c = r->held[j], i = c + by - old_origin;
        if (i >= 0 && i < RING_COLS && old_known[i] && !memcmp(old[i], r->seen[j], sizeof old[0])) { r->doubt[j] = false; continue; }
        for (int o = -32; o <= 32; o += 64)
            if (i + o >= 0 && i + o < RING_COLS && old_known[i + o] && !memcmp(old[i + o], r->seen[j], sizeof old[0])) {
                if (c - r->origin >= 0 && c - r->origin < RING_COLS) r->known[c - r->origin] = 0;
                r->held[j] = c + o; r->doubt[j] = false; ring_store(r, c + o, r->seen[j], true);
                break;
            }
    }
    for (int i = 0; i < RING_COLS; i++) {
        int o = r->origin + i + by - old_origin;
        if (o >= 0 && o < RING_COLS) r->shown[i] = old_shown[o];
        if (r->known[i] == 1 || o < 0 || o >= RING_COLS || !old_known[o] || (r->known[i] && old_known[o] == 2)) continue;
        memcpy(r->tiles[i], old[o], sizeof old[0]);
        r->known[i] = old_known[o];
    }
    for (int i = 0; i < RING_COLS; i++) {
        const int o = r->origin + i + by - old_origin;
        if (o < 0 || o >= RING_COLS || !old_known[o] || !r->known[i] || memcmp(r->tiles[i], old[o], sizeof old[0])) continue;
        r->looked[i] = old_looked[o]; r->fits[i][0] = old_fits[o][0]; r->fits[i][1] = old_fits[o][1];
    }
}

/* the 4096 pixels of the stage that are kept follow the screen */
static void ring_follow(Ring *r)
{
    const int at = floor16(r->scroll + 160) - r->origin, by = at < 40 ? -96 : at > RING_COLS - 40 ? 96 : 0;
    if (!by) return;
    const int from = by > 0 ? by : 0, to = by > 0 ? 0 : -by, n = RING_COLS - 96, rest = by > 0 ? n : 0;
#define FOLLOW(a) (memmove(r->a[to], r->a[from], (size_t)n * sizeof r->a[0]), memset(r->a[rest], 0, 96 * sizeof r->a[0]))
    FOLLOW(tiles); FOLLOW(fits);
#undef FOLLOW
#define FOLLOW(a) (memmove(&r->a[to], &r->a[from], (size_t)n * sizeof r->a[0]), memset(&r->a[rest], 0, 96 * sizeof r->a[0]))
    FOLLOW(known); FOLLOW(told); FOLLOW(shown); FOLLOW(looked);
#undef FOLLOW
    r->origin += by;
}

/* sprite j has a column of other tiles now, more than an animation changes: of the rows that show something, before or now */
static bool tile_filled(uint32_t tile);
static bool ring_loaded(const Ring *r, const uint16_t *v, int j)
{
    const int rows = r->rows && r->rows < 32 ? r->rows : 32; int used = 0, other = 0;
    for (int k = 0; k < rows; k++) {
        const uint16_t *a = &r->seen[j][2 * k], *b = &v[(r->base + j) * 64 + 2 * k];
        if (!tile_filled(a[0] | (uint32_t)(a[1] & 0xF0) << 12) && !tile_filled(b[0] | (uint32_t)(b[1] & 0xF0) << 12)) continue;
        used++; other += a[0] != b[0];
    }
    return other * 2 > used;
}

/* where that new column of sprite j is, as a screen x. sx: the place nearest to the screen. One that stands as far out as the ring
   goes touches both its ends there. If the sprite held just that place already, it is the next one of the other side now (Metal
   Slug loads a column when it is still 96 pixels beside the screen) */
static struct { int last[5], n, at; } load_x[2];     /* where the game loaded the last ones on the left and the right, as screen x; at: the middle one of these, 0 not known */
static void ring_load_x(int right, int x)
{
    int s[5], n;
    load_x[right].last[load_x[right].n++ % 5] = x;
    n = load_x[right].n < 5 ? load_x[right].n : 5;
    for (int i = 0, k; i < n; i++) { for (k = i; k && s[k - 1] > load_x[right].last[i]; k--) s[k] = s[k - 1]; s[k] = load_x[right].last[i]; }
    load_x[right].at = s[n / 2];
}
static int ring_new_x(const Ring *r, int j, int sx)
{
    if (r->n != 32 || (sx > -80 && sx < 384) || r->held[j] != floor16(r->scroll + sx)) return sx;
    if (sx < 0 ? load_x[1].at && load_x[1].at < 384 : load_x[0].at && load_x[0].at > -96) return sx;     /* (this game loads them nearer) */
    return sx < 0 ? sx + 512 : sx - 512;
}

/* one frame later: where the ring is now, what the game wrote into it. Returns how far it moved (to the right
   positive); *anew: taken as a new scene instead. */
static int ring_update(Ring *r, const uint16_t *v, bool *anew)
{
    int now = (-(v[0x8400 + r->base] >> 7)) & 0x1FF;
    int d = ((now - r->scroll + 256) & 0x1FF) - 256;
    r->scroll += d;
    if (d) { r->fresh = false; ring_follow(r); }
    bool wr[32]; int nwr = 0;
    *anew = false;
    for (int j = 0; j < r->n; j++) { wr[j] = memcmp(r->seen[j], &v[(r->base + j) * 64], sizeof r->seen[0]) != 0; nwr += wr[j]; }
    if (nwr >= 12) {
        /* a new scene, if that many columns hold other tiles; else a large animation, or other colours */
        int other = 0;
        for (int j = 0; j < r->n; j++) {
            const uint16_t *t = &v[(r->base + j) * 64]; int diff = 0;
            if (wr[j]) for (int k = 0; k < 64; k += 2) diff += t[k] != r->seen[j][k];
            other += diff * 2 > r->rows;
        }
        if (other >= 12) { ring_reset(r, v); *anew = true; return 0; }
    }

    /* the columns the game shows, untouched: they tell whether the count is still right */
    int off = 0, cnt = 0; bool same = true;
    for (int j = 0; j < r->n; j++) {
        if (wr[j] || !(v[0x8200 + r->base + j] & 0x3F)) continue;
        int sx = ring_x(j * 16 - r->scroll, -96);
        if (sx < 0 || sx > SCREEN_W - 16) continue;
        int c = floor16(r->scroll + sx);
        if (r->doubt[j]) {
            int was = r->held[j] - r->origin;
            if (r->held[j] != c && was >= 0 && was < RING_COLS && r->known[was] == 2 && !memcmp(r->tiles[was], r->seen[j], sizeof r->tiles[0])) {
                r->known[was] = 0;                /* taken for a column it is not; so are its neighbours still in doubt */
                for (int k = 0; k < r->n; k++) {
                    int o = r->held[k] - r->origin;
                    if (k == j || !r->doubt[k] || (r->held[k] < c) != (r->held[j] < c)) continue;
                    if (o >= 0 && o < RING_COLS && r->known[o] == 2) r->known[o] = 0;
                    r->held[k] += c - r->held[j];
                    ring_store(r, r->held[k], r->seen[k], false);
                }
            }
            r->held[j] = c; r->doubt[j] = false; ring_store(r, c, r->seen[j], true); continue;
        }
        int dd = c - r->held[j];
        if (!cnt) off = dd; else if (dd != off) same = false;
        cnt++;
    }
    if (cnt && (off != 0 || !same)) {
        if (same) r->scroll -= off * 16;      /* the camera jumped more than half a ring: counted the wrong way round */
        else {
            /* a column that left at one side came in at the other as it was: the stage has the same there. Some in a row, and the
               game shows the ring wrapped: an endless layer */
            for (int j = 0; j < r->n; j++) {
                const int sx = ring_x(j * 16 - r->scroll, -96), c = floor16(r->scroll + sx);
                if (wr[j] || !(v[0x8200 + r->base + j] & 0x3F) || sx < 0 || sx > SCREEN_W - 16 || r->held[j] == c) continue;
                r->held[j] = c; ring_store(r, c, r->seen[j], true);
                if (++r->wraps >= RING_WRAPS) r->periodic = true;
            }
        }
    }

    /* a column of other tiles beside the screen, and none on it: the game loads more of the stage, so the layer is no endless one
       (any more). And so far beside the screen it loads all of them, in every layer */
    int loads = 0, came[2] = { 0, 0 };
    for (int j = 0; j < r->n && nwr && loads >= 0; j++) {
        if (!wr[j] || !ring_loaded(r, v, j)) continue;
        const int x = ring_new_x(r, j, ring_x(j * 16 - r->scroll, -96));
        if (x > -16 && x < SCREEN_W) { loads = -1; break; }
        loads++;
        if (floor16(r->scroll + x) != r->held[j]) came[x > 0] = x;     /* (else it changed where it was) */
    }
    if (loads > 0 && loads <= 4) {
        r->periodic = false; r->wraps = 0;
        for (int e = 0; e < 2; e++) if (came[e]) ring_load_x(e, came[e]);
    }
    /* one that is nearer than that holds what lies at its place, also if it looks as it did on the other side: the stage has the
       same there (24: how fast the stage moves makes some pixels) */
    for (int j = 0; j < r->n && r->n == 32; j++) {
        const int sx = ring_x(j * 16 - r->scroll, -96), c = floor16(r->scroll + sx), i = c - r->origin;
        if (wr[j] || r->held[j] == c || i < 0 || i >= RING_COLS || (sx > 0 ? sx < SCREEN_W || sx > load_x[1].at - 24 : sx > -16 || !load_x[0].at || sx < load_x[0].at + 24)) continue;
        if (r->known[i] && memcmp(r->tiles[i], r->seen[j], sizeof r->tiles[0])) continue;
        r->held[j] = c; r->doubt[j] = true;
        if (!r->known[i]) ring_store(r, c, r->seen[j], false);
    }

    for (int j = 0; j < r->n; j++) {
        if (!wr[j]) continue;
        const uint16_t *t = &v[(r->base + j) * 64];
        int sx = ring_x(j * 16 - r->scroll, -96), c = floor16(r->scroll + sx), h = r->held[j];
        bool guess = false;
        if (h != c && !(v[0x8200 + r->base + j] & 0x3F)) {
            /* a column the game does not show, and the sprite held the stage from the other side: either the game
               loads the near column now, or it only moves on an animation of the far one it still holds */
            int i = h - r->origin, o = c - r->origin, rows = r->rows && r->rows < 32 ? r->rows : 32, far_diff = 99, near_diff = 99;
            if (i >= 0 && i < RING_COLS && r->known[i]) { far_diff = 0; for (int k = 0; k < rows; k++) far_diff += r->tiles[i][2 * k] != t[2 * k]; }
            if (o >= 0 && o < RING_COLS && r->known[o]) { near_diff = 0; for (int k = 0; k < rows; k++) near_diff += r->tiles[o][2 * k] != t[2 * k]; }
            /* (an animation changes a quarter of a column's tiles at most, another column more than half) */
            if (far_diff * 3 <= rows && far_diff < near_diff) { c = h; guess = true; }
        }
        else if (h == c && !r->periodic && ring_loaded(r, v, j)) c = floor16(r->scroll + ring_new_x(r, j, sx));
        r->held[j] = c; r->doubt[j] = guess;
        ring_store(r, c, t, !guess);
        memcpy(r->seen[j], t, sizeof r->seen[0]);
    }
    return d;
}

/* The layer has more columns than it was taken for: it was found while the game was still setting it up, some of its
   sprites not in place yet. */
static void ring_grow(Ring *r, const uint16_t *v, int n)
{
    for (int j = r->n; j < n; j++) {
        int sx = ring_x(j * 16 - r->scroll, -96);
        r->held[j] = floor16(r->scroll + sx);
        r->doubt[j] = sx < 0 || sx > SCREEN_W - 16 || !(v[0x8200 + r->base + j] & 0x3F);
        memcpy(r->seen[j], &v[(r->base + j) * 64], sizeof r->seen[0]);
        ring_store(r, r->held[j], r->seen[j], !r->doubt[j]);
    }
    r->n = n;
}

/* how many pixels beside the screen the layer is known, left and right */
static void ring_reach(const Ring *r, int *left, int *right)
{
    *left = *right = 0;
    for (int c = floor16(r->scroll - 1); *left < 160 && ring_has(r, c); c--) *left = r->scroll - c * 16;
    for (int c = floor16(r->scroll + SCREEN_W); *right < 160 && ring_has(r, c); c++) *right = c * 16 + 16 - r->scroll - SCREEN_W;
}

/* The same without the outermost column, if the game itself never showed that one. At an end of the stage it loads a
   column more than there is (the map begins again there, or anything follows): nobody sees that in its own picture,
   whose outer 8 pixels it covers. */
static void ring_shown(Ring *r, int *left, int *right)
{
    int a = floor16(r->scroll + 8) - r->origin, b = floor16(r->scroll + SCREEN_W - 9) - r->origin;
    for (int i = a; i <= b; i++) if (i >= 0 && i < RING_COLS) r->shown[i] = 1;
    if (r->periodic) return;
    a = floor16(r->scroll - *left) - r->origin; b = floor16(r->scroll + SCREEN_W + *right - 1) - r->origin;
    if (*left < 160 && a >= 0 && a < RING_COLS && !r->shown[a]) *left -= 16;
    if (*right < 160 && b >= 0 && b < RING_COLS && !r->shown[b]) *right -= 16;
}

/* is a sprite tile more than a few dots? (Metal Slug's empty tile has one, in a corner) */
static bool tile_filled(uint32_t tile)
{
    static uint8_t *seen; static uint32_t tiles; static const uint8_t *of;
    const bool cart = ng->sys == SYS_AES;
    const uint32_t count = cart ? ng->crom_size / 128 : 0x8000;
    const uint8_t *all = cart ? ng->crom : ng->spr;
    if (!all || !count) return true;
    if (tile >= count) { uint32_t mask = 1; while (mask < count) mask <<= 1; tile &= mask - 1; if (tile >= count) return false; }
    if (cart && (of != all || tiles != count)) { free(seen); seen = calloc(count, 1); tiles = count; of = all; }
    if (cart && seen && seen[tile]) return seen[tile] == 2;
    int dots = 0;
    for (int i = 0; i < 128; i += 4) { const uint8_t *b = &all[tile * 128 + i]; dots += __builtin_popcount((unsigned)(b[0] | b[1] | b[2] | b[3])); }
    if (cart && seen) seen[tile] = dots >= 48 ? 2 : 1;
    return dots >= 48;
}

/* how many of the columns of the layer at v[] that are on the screen show anything there */
static int ring_filled(const uint16_t *v, int n, int len)
{
    int full = 0;
    for (int j = 0; j < len; j++) {
        const int rows = v[0x8200 + n + j] & 0x3F, y = (0x200 - (v[0x8200 + n + j] >> 7)) & 0x1FF, x = v[0x8400 + n + j] >> 7;
        if (x >= SCREEN_W && x < 0x1F8) continue;
        for (int l = FIRST_VIS_LINE + 8; l < FIRST_VIS_LINE + SCREEN_H; l += 16) {
            const int row = ((l - y) & 0x1FF) >> 4;
            const uint16_t *t = &v[(n + j) * 64];
            if ((row < rows || rows > 32) && tile_filled(t[row * 2] | (uint32_t)(t[row * 2 + 1] & 0xF0) << 12)) { full++; break; }
        }
    }
    return full;
}

/* How far the stage as a whole goes on beside the screen: up to where more than a third of what the picture shows at that
   edge has nothing beside it, in none of the layers. (At the end of a stage, and in a picture that is no wider than the
   screen, some games fill the rest of a layer with empty tiles.) A layer that is not known further out is no end here
   (ring_reach), nor is one of fewer than 32 columns (Ring.own). To the dot: the edge of the layer that ends there. */
#define COVER_N 80                        /* 8 dots each, from screen x -160 on; a bit for each 16 lines */
static void stage_cover(const uint16_t *v, int *left, int *right)
{
    static uint16_t cov[RING_MAX][COVER_N], all[COVER_N];
    memset(cov, 0, sizeof cov); memset(all, 0, sizeof all);
    *left = *right = 160;
    for (int k = 0; k < RING_MAX; k++) {
        const Ring *r = &rings[k];
        if (!r->base || !r->found || !r->rows) continue;
        const int y = 0x200 - r->y;
        for (int c = floor16(r->scroll - 160); c * 16 - r->scroll < 480; c++) {
            const int x = c * 16 - r->scroll;
            const uint16_t *t = ring_tiles(r, v, c);
            uint16_t m = t ? 0 : 0x3FFF;
            for (int j = 0; t && j < SCREEN_H / 16; j++) {
                const int row = ((FIRST_VIS_LINE + 16 * j + 8 - y) & 0x1FF) >> 4;
                if ((row < r->rows || r->rows > 32) && tile_filled(t[row * 2] | (uint32_t)(t[row * 2 + 1] & 0xF0) << 12)) m |= (uint16_t)(1 << j);
            }
            for (int at = x + 160 + 3 >= 0 ? (x + 160 + 3) / 8 : 0; at < COVER_N && at * 8 - 156 < x + 16; at++) if (at * 8 - 156 >= x) cov[k][at] = m;
        }
        if (r->n != 32 && !r->periodic) {
            for (int at = 0; at < 21; at++) cov[k][at] = cov[k][21] | cov[k][22];
            for (int at = 59; at < COVER_N; at++) cov[k][at] = cov[k][57] | cov[k][58];
        }
        for (int at = 0; at < COVER_N; at++) all[at] |= cov[k][at];
    }
    for (int e = 0; e < 2; e++) {
        const uint16_t ref = e ? all[57] | all[58] : all[21] | all[22];
        const int total = __builtin_popcount(ref), step = e ? 1 : -1;
        if (total < 4) continue;
        for (int at = e ? 59 : 20; at >= 0 && at < COVER_N; at += step) {
            if (__builtin_popcount(ref & ~all[at]) * 3 <= total) continue;
            const int in = (at - step) * 8 - 156;                     /* the last place where it is still there */
            int most = -1, edge = in + 4 * step;
            for (int k = 0; k < RING_MAX; k++) {
                const Ring *r = &rings[k];
                const int lost = __builtin_popcount(ref & cov[k][at - step] & ~cov[k][at]);
                if (r->base && r->found && r->rows && lost > most) { most = lost; edge = floor16(r->scroll + in) * 16 - r->scroll + (e ? 16 : 0); }
            }
            if (e) *right = edge - SCREEN_W; else *left = -edge;
            break;
        }
    }
}

static const uint16_t *wide_looked;               /* the picture wide_stage looked at */

/* ---------- ArcadeRecomp, beside the screen --------------------------------
 * wide_side.c lets the game make the same picture once more with its camera moved to one side. Both pictures are taken
 * apart into columns of 16 pixels (all that is no layer of the stage) and compared: a column with the same tiles at the
 * same height that lies as far off as the stage moved belongs to the stage; one at the same place is of the game's
 * display. One that only the moved picture has stands beside the screen: moved back it is drawn there, right after the
 * column drawn before it (extra). And a column that lies beside the screen in the game's own picture, but not in the
 * moved one, is something put aside, not to be seen: hidden. */
#define EXTRA_MAX 128
#define EXTRA_AGE 8
enum { SIDE_LOST, SIDE_MOVED, SIDE_STILL, SIDE_OTHER, SIDE_PARTLY };
typedef struct { short n, x, to, next, dx; uint16_t y; uint8_t rows, zx, zy, how; bool on, with, plain; uint32_t hash, look; } SideCol;   /* x: 0..511; on: of the same chain as the one before; with: of the same thing: of its chain, or as high and right beside it (Metal Slug's things are no chains); plain: its tiles are all alike, or show nothing; look: its tiles alone, hash: with its size */
typedef struct {
    uint16_t t[64]; short x, after, next, group, rx, ry; uint16_t y; uint8_t rows, zx, zy, age; bool mine; uint32_t hash;
       /* group: the pieces of one thing have the same; rx, ry: the way of its own its thing went in the last picture, beside the stage's; age: pictures since it was seen; mine: the game drew it itself (side_left) */
    bool tied, own_plain; uint8_t own_rows; uint32_t own_hash; short own_x; uint16_t own_y;   /* the column of the game's own picture it belongs to (side_moves) */
} Extra;
static SideCol side_a[MAX_SPRITES], side_b[MAX_SPRITES];
static int side_na;
static uint8_t side_kind[MAX_SPRITES]; static bool side_known;   /* this picture's sprites, if a moved one was compared */
static bool side_sure[MAX_SPRITES], side_seen[2];                /* the kind is from a comparison of these very tiles; that half was compared */
static Extra extra[2][EXTRA_MAX]; static int nextra[2], extra_age[2], extra_ground[2], extra_place[2];
static short extra_first[MAX_SPRITES];            /* the first of those drawn after sprite n (0: before all): 1 + e * EXTRA_MAX + i, 0 none */
/* the colours of what stands beside each edge, as the game had them when it was there (it loads an object's colours only when
   it comes in): the sixteens that are others than in its own picture (side_own), drawn as 0x1000 (left) or 0x2000 | index */
static uint16_t side_pal[2][0x1000]; static bool side_own[2][256];
static uint32_t hide_hash[2][32]; static int nhide[2];
static uint8_t wide_hide[MAX_SPRITES];
static int side_need[2];

static inline int side_diff(int d) { return ((d + 256) & 0x1FF) - 256; }
static inline int side_x(int x) { return x >= 0x1A0 ? x - 0x200 : x; }          /* (a chain may begin far left of the screen) */

static int side_cols(const uint16_t *v, SideCol *c)
{
    int nc = 0, x = 0, y = 0, rows = 0, zx = 0, zy = 0;
    for (int n = 1; n < MAX_SPRITES; n++) {
        const uint16_t s3 = v[0x8200 + n], s2 = v[0x8000 + n];
        if (s3 & 0x40) x += zx + 1;
        else { x = v[0x8400 + n] >> 7; y = (0x200 - (s3 >> 7)) & 0x1FF; rows = s3 & 0x3F; zy = s2 & 0xFF; }
        zx = (s2 >> 8) & 0xF;
        if (!rows || wide_of_ring[n]) continue;
        const uint16_t *t = &v[n * 64];
        uint32_t h = (uint32_t)(rows << 12 | zx << 8 | zy) * 2654435761u, look = (uint32_t)rows;
        bool alike = rows > 1, filled = false;
        for (int j = 0; j < (rows > 32 ? 64 : rows * 2); j += 2) {
            const uint32_t tile = t[j] | (uint32_t)t[j + 1] << 16;
            h = (h ^ (h >> 15) ^ tile) * 2246822519u; look = (look ^ (look >> 15) ^ tile) * 2246822519u;
            alike = alike && t[j] == t[0]; filled = filled || tile_filled(t[j] | (uint32_t)(t[j + 1] & 0xF0) << 12);
        }
        const SideCol *p = nc && c[nc - 1].n == n - 1 ? &c[nc - 1] : NULL;
        const int step = p ? side_diff(x - p->x) : 0;
        const bool with = p && (s3 & 0x40 || (p->y == y && p->rows == rows && p->zy == zy && (abs(step - p->zx - 1) <= 1 || abs(step + zx + 1) <= 1)));
        c[nc++] = (SideCol){ .n = (short)n, .with = with, .plain = alike || !filled, .x = (short)(x & 0x1FF), .to = -1, .y = (uint16_t)y, .rows = (uint8_t)rows, .zx = (uint8_t)zx, .zy = (uint8_t)zy, .on = s3 & 0x40 && nc && c[nc - 1].n == n - 1, .hash = h ^ (h >> 16), .look = look };
    }
    return nc;
}

static short side_head[1024];
static void side_hash(int na)
{
    memset(side_head, 0xFF, sizeof side_head);
    for (int i = na - 1; i >= 0; i--) { SideCol *a = &side_a[i]; a->how = SIDE_LOST; a->to = -1; a->next = side_head[a->hash & 1023]; side_head[a->hash & 1023] = (short)i; }
}

/* how far the stage moved from the one picture to the other, if it was to move by want: as one of its layers did, and as
   most of what stands on it. *ground: that layer's first sprite; side_dy: how far down (where the way goes up or down, the
   game's camera follows it) */
#define SIDE_UP 64
static int side_dy, side_layers;
static int side_moved(const uint16_t *v, const uint16_t *m, int na, int nb, int want, int *ground)
{
    static short vote[RING_MAX + 5][2 * SIDE_UP + 1];
    memset(vote, 0, sizeof vote); side_dy = side_layers = 0;
    int dx[RING_MAX + 5], base[RING_MAX + 5], n = 0, best = 0;
    for (int k = 0; k < RING_MAX; k++) {
        const Ring *r = &rings[k];
        if (!r->base || !r->found || !r->rows) continue;
        dx[n] = side_diff((m[0x8400 + r->base] >> 7) - (v[0x8400 + r->base] >> 7)); base[n++] = r->base;
    }
    *ground = 0;
    if (!n) return 0;
    const int layers = n;
    for (int k = 0; k < n; k++) side_layers += dx[k] * want > 0;
    for (int k = 0; k < n; k++) if (!*ground || abs(dx[k] - want) < abs(dx[best] - want)) { best = k; *ground = base[k]; }
    for (int k = 0; k < 5; k++) { dx[n] = want + (k & 1 ? -1 : 1) * ((k + 1) / 2); base[n++] = *ground; }   /* (rounded: a dot or two) */
    side_hash(na);
    for (int j = 0; j < nb; j++) {
        const SideCol *b = &side_b[j];
        int hits = 0;
        for (int i = side_head[b->hash & 1023]; i >= 0 && hits < 8; i = side_a[i].next) {     /* (a piece that is there many times tells little) */
            const SideCol *a = &side_a[i];
            if (a->hash != b->hash) continue;
            hits++;
            const int d = side_diff(b->x - a->x), up = side_diff(b->y - a->y);
            if (!d || up < -SIDE_UP || up > SIDE_UP) continue;
            for (int k = 0; k < n; k++) if (d == dx[k]) vote[k][up + SIDE_UP]++;
        }
    }
    int most = 0, down = 0;
    for (int k = 0; k < n; k++)
        for (int u = -SIDE_UP; u <= SIDE_UP; u++) {
            const int c = vote[k][u + SIDE_UP];
            if (!c || c < most) continue;
            if (c > most || abs(dx[k] - want) < abs(dx[best] - want) || (abs(dx[k] - want) == abs(dx[best] - want) && abs(u) < abs(down))) { most = c; best = k; down = u; }
        }
    if (!most) {                                            /* nothing stands on the stage: as its layers moved */
        best = 0;
        for (int k = 1; k < layers; k++) if (abs(dx[k] - want) < abs(dx[best] - want)) best = k;
    }
    *ground = base[best]; side_dy = down;
    return dx[best];
}

static void side_match(int na, int nb, int got, VideoSide *s)
{
    side_hash(na);
    for (int pass = 0; pass < 3; pass++)
        for (int j = 0; j < nb; j++) {
            SideCol *b = &side_b[j];
            if (b->how) continue;
            int hit = -1, near = 40;
            for (int i = side_head[b->hash & 1023]; i >= 0; i = side_a[i].next) {
                const SideCol *a = &side_a[i];
                if (a->how || a->hash != b->hash) continue;
                const int dx = side_diff(b->x - a->x), dy = side_diff(b->y - a->y), off = side_diff(dx - got);
                if (pass < 2) { if (dy == (pass ? 0 : side_dy) && dx == (pass ? 0 : got)) { hit = i; break; } continue; }
                const int d1 = abs(off) + 2 * abs(side_diff(dy - side_dy)), d2 = abs(dx) + 2 * abs(dy), d = d1 < d2 ? d1 : d2;
                if (d < near) { near = d; hit = i; }
            }
            if (hit < 0) continue;
            b->to = (short)hit; side_a[hit].to = (short)j;
            b->dx = side_a[hit].dx = (short)side_diff(b->x - side_a[hit].x);
            /* (a pixel or two off: the ground and what stands on it are not rounded alike) */
            b->how = side_a[hit].how = (uint8_t)(pass == 0 || (pass == 2 && abs(b->dx - got) <= 2 && abs(got) > 8) ? SIDE_MOVED : pass == 1 ? SIDE_STILL : SIDE_OTHER);
        }
    /* what is left with other tiles or colours (a ball that turns in coloured light): the same sprite in both pictures, as big, at
       its height, and somewhere between where it was and where the stage would have it */
    for (int i = 0, j = 0; i < na && j < nb; ) {
        SideCol *a = &side_a[i], *b = &side_b[j];
        if (a->n != b->n) { if (a->n < b->n) i++; else j++; continue; }
        i++; j++;
        if (a->how || b->how || a->rows != b->rows || a->zx != b->zx || a->zy != b->zy) continue;
        const int dx = side_diff(b->x - a->x), dy = side_diff(b->y - a->y);
        if (dx * (got < 0 ? -1 : 1) < -2 || abs(dx) > abs(got) + 2 || abs(dy) > abs(side_dy) + 2) continue;
        b->to = (short)(a - side_a); a->to = (short)(b - side_b);
        b->dx = a->dx = (short)dx;
        b->how = a->how = (uint8_t)(abs(dx - got) <= 2 ? SIDE_MOVED : abs(dx) <= 2 ? SIDE_STILL : SIDE_OTHER);
    }
    /* and whole chains of which nothing was found (a figure that took its next step, or walks away and gets smaller): one as large
       about where the stage would have it, or just where it was */
    for (int i = 0, end; i < na; i = end) {
        bool found = false;
        for (end = i; end < na && (end == i || side_a[end].on); end++) found |= side_a[end].how != 0;
        int hit = -1, near = 9;
        for (int j = 0, till; j < nb && !found; j = till) {
            bool taken = false;
            for (till = j; till < nb && (till == j || side_b[till].on); till++) taken |= side_b[till].how != 0;
            if (taken || till - j != end - i || side_b[j].rows != side_a[i].rows) continue;
            const int dx = side_diff(side_b[j].x - side_a[i].x), dy = side_diff(side_b[j].y - side_a[i].y);
            const int with = abs(side_diff(dx - got)) + abs(side_diff(dy - side_dy)), still = abs(dx) + abs(dy) <= 2 ? abs(dx) + abs(dy) : 9;
            if (with < near || still < near) { near = with < still ? with : still; hit = j; }
        }
        for (int q = 0; hit >= 0 && q < end - i; q++) {
            SideCol *a = &side_a[i + q], *b = &side_b[hit + q];
            b->to = (short)(i + q); a->to = (short)(hit + q);
            b->dx = a->dx = (short)side_diff(b->x - a->x);
            b->how = a->how = (uint8_t)(abs(side_diff(side_b[hit].x - side_a[i].x)) <= 2 ? SIDE_STILL : SIDE_MOVED);
        }
    }
    *s = (VideoSide){ .got = got, .layers = side_layers };
    for (int i = 0; i < na; i++) {
        SideCol *a = &side_a[i];
        if (a->how == SIDE_OTHER && a->dx * got > 0 && abs(a->dx) < abs(got) && abs(side_diff(side_b[a->to].y - a->y)) <= abs(side_dy)) { a->how = SIDE_PARTLY; s->partly++; continue; }
        const int x = a->x >= 0x1F0 ? a->x - 0x200 : a->x;
        if (a->how == SIDE_MOVED) s->moved++;
        else if (a->how == SIDE_STILL) s->still++;
        else if (a->how == SIDE_OTHER) s->other++;
        else if (x + got > 0 && x + got < SCREEN_W - 16 && x < SCREEN_W) s->lost++;       /* (one that left the screen is no loss) */
    }
    for (int j = 0; j < nb; j++) s->fresh += !side_b[j].how;
}

void video_wide_judge(const uint16_t *v, const uint16_t *moved, int want, VideoSide *s)
{
    int ground;
    const int na = side_cols(v, side_a), nb = side_cols(moved, side_b), got = side_moved(v, moved, na, nb, want, &ground);
    side_match(na, nb, got, s);
}

int video_wide_layers(int base[], int place[], int max)
{
    int n = 0;
    for (int k = 0; k < RING_MAX && n < max; k++)
        if (rings[k].base && rings[k].found && rings[k].rows) { base[n] = rings[k].base; place[n++] = rings[k].scroll; }
    return n;
}

static int ground_place(int base)
{
    for (int k = 0; k < RING_MAX; k++) if (rings[k].base == base && rings[k].found && rings[k].rows) return rings[k].scroll;
    return RING_NONE;
}

/* How far each column of the moved picture moved, side_go. A new one as the one it touches, a few places on or back in the
   sprites' order (a boat that drives by itself does not move as the ground does), or as another new one that was settled so */
static struct { short dx, dy, own; bool has; } side_go[MAX_SPRITES];          /* own: the column of the own picture at the end of that chain */
#define SIDE_NEAR 8
static bool side_touch(const SideCol *a, const SideCol *b)
{
    const int ax = side_diff(a->x - b->x), ah = a->rows > 32 ? 512 : a->rows * 16 * (a->zy + 1) / 256, bh = b->rows > 32 ? 512 : b->rows * 16 * (b->zy + 1) / 256, ay = side_diff(a->y - b->y);
    return ax <= b->zx + 2 && ax >= -(a->zx + 2) && ay <= bh && ay >= -ah && (ay < bh && ay > -ah ? true : ax <= b->zx && ax >= -a->zx);
}
#define EDGE_MAX 96
#define EDGE_NEAR 40
#define EDGE_IN 10
#define EDGE_STRIP 8
static void side_moves(const uint16_t *moved, int nb)
{
    for (int j = 0; j < nb; j++) {
        const SideCol *b = &side_b[j];
        side_go[j].has = b->how && b->how != SIDE_STILL;
        side_go[j].dx = b->dx; side_go[j].dy = (short)(b->how ? side_diff(b->y - side_a[b->to].y) : 0); side_go[j].own = b->to;
    }
    for (bool more = true; more; ) {
        static short from[MAX_SPRITES];
        more = false;
        for (int j = 0; j < nb; j++) {
            const SideCol *b = &side_b[j];
            int most = -1;
            from[j] = -1;
            if (b->how || side_go[j].has) continue;
            for (int q = j - SIDE_NEAR < 0 ? 0 : j - SIDE_NEAR; q < nb && q <= j + SIDE_NEAR; q++) {
                const SideCol *c = &side_b[q];
                if (!side_go[q].has || !side_touch(b, c)) continue;
                const int far = q < j ? j - q : q - j;
                const int score = (c->rows == b->rows && c->y == b->y ? 40 : 0) + (moved[c->n * 64 + 1] >> 8 == moved[b->n * 64 + 1] >> 8 ? 20 : 0) + SIDE_NEAR - far;
                if (score > most) { most = score; from[j] = (short)q; }
            }
        }
        for (int j = 0; j < nb; j++) if (from[j] >= 0) { side_go[j] = side_go[from[j]]; more = true; }
    }
}

static bool side_came(int n, int x, int y);
static int side_step[2];                          /* how far the stage beside that edge went from the last picture to this one */
static void side_way(Extra *o, int n, int step);
static double side_flown[2];
static bool side_told; static int side_learnt;    /* something of the stage was told; test: how many columns */
static int column_seam(const uint16_t *a, const uint16_t *b, int y, int rows, int zy, const uint16_t *pal, int *light);

/* What a layer looks like in the own picture (its columns: own[17] and on), so that a column that is no part of this stage is
   noticed: how badly two columns go on in each other at most, which sixteens of colours and which numbers of tiles it has */
typedef struct { int limit, light; uint32_t low, high; bool pal[256]; } SideStage;
static uint32_t stage_tile(const uint16_t *t, int row) { return t[row * 2] | (uint32_t)(t[row * 2 + 1] & 0xF0) << 12; }
static void side_stage(SideStage *s, const uint16_t *const own[64], int y, int rows, int zy, const uint16_t *pal, uint32_t seen)
{
    int sum = 0, n = 0, most = 0, light = 0, l;
    memset(s->pal, 0, sizeof s->pal);
    s->low = ~0u; s->high = 0;
    for (int a = 17; a < 16 + SCREEN_W / 16; a++) {
        if (!own[a]) continue;
        for (int q = 0; q < 32; q++) {
            const uint32_t t = stage_tile(own[a], q);
            if (!(seen >> q & 1) || !tile_filled(t)) continue;
            s->pal[own[a][2 * q + 1] >> 8] = true;
            if (t < s->low) s->low = t;
            if (t > s->high) s->high = t;
        }
        if (a == 15 + SCREEN_W / 16 || !own[a + 1]) continue;
        const int d = column_seam(own[a], own[a + 1], y, rows, zy, pal, &l);
        sum += d; light += l; n++;
        if (d > most) most = d;
    }
    s->light = n ? light / n : 0;
    s->limit = n ? (5 * sum / 2 + light / 4) / n : 0;
    if (s->limit < most * 5 / 4) s->limit = most * 5 / 4;
}
/* column a on the left of b, t the new one of the two */
#define STAGE_NEAR 0x800
static bool side_goes_on(const SideStage *s, const uint16_t *a, const uint16_t *b, const uint16_t *t, int y, int rows, int zy, const uint16_t *pal, uint32_t seen)
{
    int all = 0, other = 0, l;
    for (int q = 0; q < 32; q++) {
        const uint32_t k = stage_tile(t, q);
        if (!(seen >> q & 1) || !tile_filled(k)) continue;
        all++;
        other += !s->pal[t[2 * q + 1] >> 8] && (k + STAGE_NEAR < s->low || k > s->high + STAGE_NEAR);
    }
    return other * 2 <= all && column_seam(a, b, y, rows, zy, pal, &l) <= s->limit;
}

/* THE END OF A STAGE. Near it a game loads two or three columns more than there are: they hold what lies next to the stage in its
   memory, often the stage's other end. Its own camera stops before that and nobody ever sees it; the wider picture would show
   it, cut off by a straight line. Two things together tell it. The line itself: it goes down the picture between a column and
   the next, longer than most things have a straight edge just there. And the dots on its two sides have nothing to do with each other:
   with one side moved up or down a little they fit no worse (column_apart: 100). The edge of a wall or the letters on a sign make
   long lines too, but there the two sides still go on from line to line. The less they have to do with each other, the less hard
   the change has to be, compared with what the columns on the screen have between them (side_stage).
   Measured with 39 sessions of The King of Fighters '97 and Metal Slug 5: every end that is to be seen has 170 or more of the two
   together, and of 12,071 columns that the games showed themselves none was taken for one.
   A column is asked about from the screen outwards, not while it is only a guess, and now and then again: a low layer has more or
   fewer lines on the screen as the camera goes up and down. One that the game has shown itself is of the stage whatever it looks like. */
#define END_RUN 7                         /* so many lines one under the other, and so many altogether */
#define END_LINES 20
#define END_SHARE 4                       /* a quarter at least of the lines that show something there, and for a low layer that is enough */
#define END_FEW 10                        /* but never fewer than this */
#define END_APART 88                      /* nothing to do with each other, and how much that and the change make together */
#define END_BOTH 160
#define END_APART2 70                     /* the same for a harder change */
#define END_BOTH2 180
#define END_LIGHT 24                      /* darker than this nothing is to be told: a stage that is faded in */
static int column_apart(const uint16_t *a, const uint16_t *b, int y, int rows, int zy, const uint16_t *pal);
static bool ring_guess(const Ring *r, int i) { return i < 0 || i >= RING_COLS || !r->known[i] || (r->known[i] == 2 && !r->looked[i] && !r->shown[i]); }
/* does the stage end before column c, coming from the screen (right: c lies beyond its right edge)? t: the column as the picture with
   the moved camera has it, NULL: as it is kept */
static bool ring_ends(Ring *r, const uint16_t *v, const uint16_t *pal, int c, int right, const uint16_t *t)
{
    static SideStage stage[RING_MAX]; static uint64_t at[RING_MAX]; static const uint16_t *with[RING_MAX];
    const int i = c - r->origin, o = right ? i - 1 : i + 1, k = (int)(r - rings);
    if (i < 1 || i >= RING_COLS - 1 || r->shown[i] == 1) return false;
    if (c * 16 > r->scroll - 16 && c * 16 < r->scroll + SCREEN_W) return false;     /* the game's own picture has some dots of it */
    /* (one that is not kept, because the stage ended there: now and then again) */
    const bool again = !((ng->frame ^ (uint64_t)i) & 63);
    if ((r->fits[i][right] == 1 && !again) || (r->fits[i][right] == 2 && (r->known[i] || !again))) return r->fits[i][right] == 2;
    if (ring_guess(r, o) || (!t && ring_guess(r, i))) return false;
    const uint16_t *u = ring_tiles(r, v, r->origin + o);
    if (!t) t = ring_tiles(r, v, c);
    if (!u || !t) return false;
    const int y = (0x200 - r->y) & 0x1FF, rows = r->rows, zy = v[0x8000 + r->base] & 0xFF;
    if (at[k] != ng->frame + 1 || with[k] != pal) {
        const uint16_t *own[64] = { 0 }; uint32_t seen = 0; const int first = floor16(r->scroll);
        for (int q = 0; q < 32; q++) if (((q * 16 * (zy + 1) / 256 + y - (FIRST_VIS_LINE - 15)) & 0x1FF) < SCREEN_H + 15) seen |= 1u << q;
        for (int n = 16; n <= 16 + SCREEN_W / 16; n++) own[n] = ring_tiles(r, v, first + n - 16);
        side_stage(&stage[k], own, y, rows, zy, pal, seen);
        at[k] = ng->frame + 1; with[k] = pal;
    }
    if (stage[k].light < END_LIGHT) return false;
    int light;
    const uint16_t *a = right ? u : t, *b = right ? t : u;
    const int apart = column_apart(a, b, y, rows, zy, pal);
    const int both = apart < END_APART2 ? 0 : apart + column_seam(a, b, y, rows, zy, pal, &light) * 100 / (stage[k].limit > 0 ? stage[k].limit : 1);
    const bool end = both >= (apart >= END_APART ? END_BOTH : END_BOTH2);
    r->fits[i][right] = end ? 2 : 1;
    return end;
}

/* how many pixels beside the screen the stage goes on, as far as that layer tells: end_l, end_r; the wider picture glides to stay inside */
static void ring_stop(Ring *r, const uint16_t *v, const uint16_t *pal, int *left, int *right)
{
    r->end_l = r->end_r = 512;
    if (r->periodic || r->n != 32) return;
    for (int c = floor16(r->scroll + SCREEN_W - 9) + 1; c * 16 < r->scroll + SCREEN_W + 160 && ring_has(r, c); c++)
        if (ring_ends(r, v, pal, c, 1, NULL)) { r->end_r = c * 16 - r->scroll - SCREEN_W; break; }
    for (int c = floor16(r->scroll + 8) - 1; (c + 1) * 16 > r->scroll - 160 && ring_has(r, c); c--)
        if (ring_ends(r, v, pal, c, 0, NULL)) { r->end_l = r->scroll - (c + 1) * 16; break; }
    if (r->end_l < *left) *left = r->end_l;
    if (r->end_r < *right) *right = r->end_r;
}

/* The stage beside the screen, as the picture m with the moved camera has it. A game loads a layer's columns for its own picture:
   when a level begins, or its camera jumps, often no more than that, and of a new row of tiles only what it shows. With its
   camera moved it loads the others. Taken is what lies beside the own picture v and is not known, or known to be otherwise in the
   rows that are shown; only if both pictures have the same stage where both show it, and only as long as a column goes on where the
   last one ends: beyond a level's end there may be anything. */
static void side_learn(int right, const uint16_t *v, const uint16_t *m, const uint16_t *pal)
{
    for (int k = 0; k < RING_MAX; k++) {
        Ring *r = &rings[k];
        if (!r->base || !r->found || !r->rows || r->n != 32 || r->periodic || ring_at(m, r->base) != 32) continue;
        const int dx = side_diff((m[0x8400 + r->base] >> 7) - (v[0x8400 + r->base] >> 7));
        if (!dx || (dx < 0) != right) continue;
        const uint16_t *own[64] = { 0 }, *his[64] = { 0 };     /* by place: from 16 columns left of the own picture's first */
        const int first = floor16(r->scroll), zy = m[0x8000 + r->base] & 0xFF;
        int y = -1, rows = 0;
        for (int j = 0; j < 32; j++) {
            const int n = r->base + j, h = m[0x8200 + n] & 0x3F, x = ring_x(j * 16 - (r->scroll - dx), -96);
            if (!h || x <= -16 || x >= SCREEN_W) continue;
            const int at = floor16(r->scroll - dx + x) - first + 16;
            if (at >= 0 && at < 64) his[at] = &m[n * 64];
            y = (0x200 - (m[0x8200 + n] >> 7)) & 0x1FF; rows = h;
        }
        if (y < 0) continue;
        uint32_t seen = 0;                                          /* the rows of tiles that the moved picture shows */
        for (int q = 0; q < 32; q++) if (((q * 16 * (zy + 1) / 256 + y - (FIRST_VIS_LINE - 15)) & 0x1FF) < SCREEN_H + 15) seen |= 1u << q;
        int both = 0, same = 0;
        for (int at = 0; at < 64; at++) {
            own[at] = ring_tiles(r, v, first + at - 16);
            if (!his[at] || !own[at] || at < 17 || at >= 16 + SCREEN_W / 16) continue;
            bool eq = true;
            for (int q = 0; q < 32 && eq; q++) if (seen >> q & 1) eq = own[at][2 * q] == his[at][2 * q] && own[at][2 * q + 1] == his[at][2 * q + 1];
            both++; same += eq;
        }
        if (both < 4 || same * 3 < both * 2) continue;
        SideStage of = { .limit = -1 };
        for (int at = right ? 16 + SCREEN_W / 16 : 15, step = right ? 1 : -1; at >= 0 && at < 64; at += step) {
            const int c = first + at - 16, i = c - r->origin, x = c * 16 - r->scroll;
            if (x > -16 && x < SCREEN_W) continue;
            if (!his[at] || i < 0 || i >= RING_COLS) break;
            uint16_t t[64];
            memcpy(t, own[at] ? own[at] : his[at], sizeof t);
            for (int q = 0; q < 32; q++) if (seen >> q & 1) { t[2 * q] = his[at][2 * q]; t[2 * q + 1] = his[at][2 * q + 1]; }
            if (own[at] && !memcmp(own[at], t, sizeof t)) {
                if (own[at] != r->tiles[i]) own[at] = &v[(r->base + (c & 31)) * 64];
                if (!r->looked[i]) { if (ring_guess(r, i)) side_told = true; r->looked[i] = 1; }
                continue;
            }
            const uint16_t *before = own[at - step];
            const bool sure = own[at] && r->known[i] != 3 && !((c & 31) < r->n && r->held[c & 31] == c && r->doubt[c & 31]);
            if (ring_differs(r, i, t)) ring_other(r, i);
            if (!sure && before) {
                if (ring_ends(r, v, pal, c, right, t)) break;
                if (of.limit < 0) side_stage(&of, own, y, rows, zy, pal, seen);
                if (!side_goes_on(&of, right ? before : t, right ? t : before, t, y, rows, zy, pal, seen)) break;
            }
            memcpy(r->tiles[i], t, sizeof t);
            if (!own[at]) { r->known[i] = 3; if (!r->shown[i]) r->shown[i] = 2; }
            else if (!r->known[i]) r->known[i] = 1;
            r->told[i] = r->looked[i] = 1;
            own[at] = r->tiles[i];
            side_told = true; side_learnt++;
        }
    }
}

bool video_wide_side(int right, const uint16_t *moved, const uint16_t *now, const uint16_t *pal, int want, VideoSide *s)
{
    int ground;
    const uint16_t *v = wide_looked;
    const int nb = side_cols(moved, side_b), got = side_moved(v, moved, side_na, nb, want, &ground);
    *s = (VideoSide){ .got = got };
    /* the way as far as asked, or a good part of it (at the end of a stage the game's camera stops) */
    if (want > 0 ? got < want / 4 + 3 || got > want + 2 : got > want / 4 - 3 || got < want - 2) return false;
    side_match(side_na, nb, got, s);
    if (s->lost + s->other > s->moved + s->still + 4) return false;     /* another picture altogether */

    /* A chain is one thing, and it is judged by the run to its own side: with the camera moved away from it some games pull an
       enemy along, that it stays on the screen */
    if (!side_known) { memset(side_kind, 0, sizeof side_kind); memset(side_sure, 0, sizeof side_sure); }
    side_known = side_seen[right] = true;
    side_flown[0] *= 0.99; side_flown[1] *= 0.99;
    for (int i = 0, end; i < side_na; i = end) {
        int with = 0, still = 0;
        for (end = i; end < side_na && (end == i || side_a[end].on); end++) {
            const SideCol *a = &side_a[end];
            if (a->how == SIDE_MOVED || a->how == SIDE_PARTLY) { with++; side_flown[1]++; }
            else if (a->how == SIDE_STILL) { still++; if (side_came(a->n, a->x, a->y)) side_flown[0]++; }
        }
        const SideCol *a = &side_a[i], *z = &side_a[end - 1];
        const int n = end - i, x0 = z->x < a->x ? a->x - 0x200 : side_x(a->x), x1 = x0 + ((z->x - a->x) & 0x1FF) + z->zx + 1;
        const bool stage = 4 * with >= n && (with > 1 || n <= 3), own = (x0 + x1 > SCREEN_W) == right;
        /* (one that would still be on the screen, and not near its edge, there was no reason to pull along) */
        const bool stays = !stage && 2 * still >= n && (own || (!side_sure[a->n] && (right ? x0 - abs(got) >= 64 : x1 + abs(got) <= SCREEN_W - 64)));
        for (int j = i; j < end; j++) {
            const int k = side_a[j].n;
            if (stage || stays) { side_kind[k] = (uint8_t)(stays ? SIDE_STILL : side_a[j].how == SIDE_PARTLY ? SIDE_PARTLY : SIDE_MOVED); side_sure[k] = true; }
            /* (not found, or moved in a way of its own: this tells nothing, it stays what it was) */
            else if (own && !side_kind[k]) side_kind[k] = side_a[j].how;
        }
    }

    /* beside the screen in the game's own picture, but not in this one */
    nhide[right] = 0;
    for (int i = 0; i < side_na; i++) {
        const SideCol *a = &side_a[i];
        const bool there = right ? a->x >= SCREEN_W && a->x < SCREEN_W + side_need[1] + 16 : a->x <= 0x1F0 && a->x > 0x1F0 - side_need[0] - 16;
        if (there && (a->how == SIDE_LOST || a->how == SIDE_STILL) && nhide[right] < 32) hide_hash[right][nhide[right]++] = a->hash;
    }

    int n = 0, after = 0, ring = 0, thing = 0;
    s->fresh = 0;
    side_moves(moved, nb);
    /* A figure that looks otherwise with the camera moved: a game may have an enemy do something else then (Metal Slug 5's masked
       runner begins his run anew). What of it would stand inside the own picture tells: is it not there with these tiles, nothing
       of it is taken, or a slice of another step would stand beside it. Large things (a machine, a wall) are not left cut for that */
    static bool side_else[MAX_SPRITES];
    for (int j = 0, end; j < nb; j = end) {
        int in = 0, found = 0;
        for (end = j; end < nb && (end == j || side_b[end].with); end++) {
            const SideCol *b = &side_b[end];
            const int x = side_x(b->x) - (side_go[end].has ? side_go[end].dx : got);
            if (x < EDGE_STRIP || x + b->zx + 1 > SCREEN_W - EDGE_STRIP) continue;
            in++; found += b->how && side_a[b->to].hash == b->hash;
        }
        for (int k = j; k < end; k++) side_else[k] = in && !found && end - j <= 5 && side_b[j].rows <= 7;
    }
    for (int j = 0; j < nb; j++) {
        const SideCol *b = &side_b[j];
        for (; ring < b->n; ring++) if (wide_of_ring[ring] && ring > after) after = ring;
        if (!b->with) thing = j;
        if (b->how) { after = side_a[b->to].n; continue; }
        if (side_else[j]) continue;
        const int xb = b->x >= 0x1F0 ? b->x - 0x200 : b->x, w = b->zx + 1;
        if (xb >= SCREEN_W || xb + w <= 0) continue;
        /* it moved as the one it touches, or as its neighbours before and behind it, if they agree, or as the stage did */
        int dx = got, dy = side_dy, p = j - 1, q = j + 1;
        while (p >= 0 && !side_b[p].how) p--;
        while (q < nb && !side_b[q].how) q++;
        if (side_go[j].has) { dx = side_go[j].dx; dy = side_go[j].dy; }
        else if (p >= 0 && q < nb && side_b[p].dx == side_b[q].dx && side_b[p].dx && j - p <= 8 && q - j <= 8) dx = side_b[p].dx;
        const int x = xb - dx;                              /* (the games leave out what only touches the edge, too) */
        if (right ? x + w <= SCREEN_W || x > SCREEN_W + side_need[1] + 8 : x >= 0 || x + w < -side_need[0] - 8) continue;
        if (n == EXTRA_MAX) break;
        Extra *o = &extra[right][n++];
        memcpy(o->t, &moved[b->n * 64], sizeof o->t); o->hash = b->hash; o->age = 0; o->mine = false; o->group = (short)(1 + thing); o->rx = o->ry = 0;
        o->x = (short)x; o->y = (uint16_t)((b->y - dy) & 0x1FF); o->rows = b->rows; o->zx = b->zx; o->zy = b->zy; o->after = (short)after;
        o->tied = side_go[j].has;
        if (o->tied) { const SideCol *a = &side_a[side_go[j].own]; o->own_hash = a->hash; o->own_x = a->x; o->own_y = a->y; o->own_rows = a->rows; o->own_plain = a->plain; side_way(o, a->n, side_step[right]); }
    }
    s->fresh = nextra[right] = n;
    if (n) {
        memcpy(side_pal[right], now, sizeof side_pal[right]);
        for (int k = 0; k < 256; k++) side_own[right][k] = memcmp(&pal[k * 16], &now[k * 16], 16 * sizeof pal[0]) != 0;
    }
    extra_age[right] = 0; extra_ground[right] = ground; extra_place[right] = ground_place(ground);
    side_learn(right, v, moved, pal);
    return true;
}

/* something over the stage in that half of the picture is new: whether it is of the stage or of the display only the game tells.
   any: also what is only taken to be what stood there before */
bool video_wide_doubt(int right, bool any)
{
    for (int i = 0; i < side_na; i++) {
        const SideCol *a = &side_a[i];
        const int x = a->x >= 0x1F0 ? a->x - 0x200 : a->x;
        if (a->n > hud_top_ring && x < SCREEN_W && (x + 8 > SCREEN_W / 2) == right && !(any ? side_sure[a->n] : side_kind[a->n] != 0)) return true;
    }
    return false;
}

bool video_wide_touched(int right)
{
    for (int i = 0; i < side_na; i++) {
        const SideCol *a = &side_a[i];
        if (side_kind[a->n] == SIDE_STILL) continue;
        if (right ? a->x > SCREEN_W - 24 && a->x < SCREEN_W + 16 : a->x < 8 || a->x > 0x1E0) return true;
    }
    return false;
}

/* the columns beside the screen, each at its place in the order the sprites are drawn in */
static void side_order(void)
{
    static short last[MAX_SPRITES];
    memset(extra_first, 0, sizeof extra_first);
    for (int e = 0; e < 2; e++)
        for (int i = 0; i < nextra[e]; i++) {
            Extra *o = &extra[e][i];
            const short id = (short)(1 + e * EXTRA_MAX + i);
            o->next = 0;
            if (!extra_first[o->after]) extra_first[o->after] = id;
            else extra[(last[o->after] - 1) / EXTRA_MAX][(last[o->after] - 1) % EXTRA_MAX].next = id;
            last[o->after] = id;
        }
    memset(wide_hide, 0, sizeof wide_hide);
    for (int i = 0; i < side_na; i++)
        for (int e = 0; e < 2; e++)
            for (int k = 0; k < nhide[e]; k++)
                if (side_a[i].hash == hide_hash[e][k] && side_a[i].x >= SCREEN_W && side_a[i].x <= 0x1F0) wide_hide[side_a[i].n] = 1;
}

/* the new picture's columns, side_a. What is known of the last one's is taken over for the same ones: what they were
   (side_kind), until this picture is compared itself - else the display would jump on a PC that has no time to compare each -,
   where they were seen first and how far off the display had them (side_from). The same: with the same tiles, SIDE_STEP pixels
   off at most (first as large, then a letter that turns), or anywhere (one that flies: only where it came from is taken over
   then); or else (a face that moves) of the same size, half as far */
#define SIDE_STEP 24
static struct { short x, y, off, went, dx, dy; bool known, shown, way; } side_from[MAX_SPRITES];   /* shown: with the display, moved by off; went: how fast it goes sideways, less from picture to picture once it rests */
/* Where the things of the last picture are now in the order the sprites are drawn in, by the number they had there; 0 gone.
   Games number anew from picture to picture, King of Fighters has two sets of sprites for its fighters and takes them in turn */
static short side_where[MAX_SPRITES], side_ring[RING_MAX];
/* What the game leaves out at its own edges. It draws a thing's columns only as far as its own picture shows them (Metal Slug has a black
   strip of 8 pixels at both edges and leaves out what lies behind it). Between two looks a thing that goes out would so lose one column
   after the other, and only its other half, beside the screen, went on. So the columns near the edges are kept, with their tiles, until
   the next picture, and one that is gone in that one goes on beside the screen as well (side_left): if its chain is still there and
   by now it lies behind the edge; if pieces beside the screen hang on to it (half); or if all of it went the way it last went.
   Not if there is something new in its place: then the thing only looks otherwise now. And if some of it would have to be seen inside
   and is not, it is gone altogether, with what hangs on to it */
static struct { short at, first, end; uint16_t t[64]; } side_edge[EDGE_MAX]; static int side_nedge;        /* at, first, end: its place in side_a, and its chain's */
static struct { Extra o; short n, dx, dy, x0, x1; bool half, way; } side_gone[EDGE_MAX]; static int side_ngone;    /* dx, dy: how far it went; way: all of it is gone; x0, x1: where all of it was */
static short side_ids = 1000;                     /* the last group's number */
static bool side_fresh[MAX_SPRITES];              /* by its place in side_a: nothing of the last picture is taken to be this one */
static short side_pace(int d) { return (short)(abs(d) <= 1 || abs(d) > 32 ? 0 : d); }        /* (a dot is only rounded otherwise; and nothing flies that fast) */
static void side_way(Extra *o, int n, int step)
{
    const int x = side_from[n].way ? side_from[n].dx + step : 0, y = side_from[n].way ? side_from[n].dy : 0;
    o->rx = side_pace(x); o->ry = side_pace(y);
}
static bool side_over(const SideCol *a, int x, int y, int rows, int zx, int zy)
{
    const SideCol b = { .x = (short)(x & 0x1FF), .y = (uint16_t)(y & 0x1FF), .rows = (uint8_t)rows, .zx = (uint8_t)zx, .zy = (uint8_t)zy };
    return side_touch(a, &b);
}
static void side_new(const uint16_t *v)
{
    static struct { uint32_t hash, look; short n, x, y, fx, fy, off, went, next, dx, dy; uint8_t rows, zx, zy, kind; bool taken, shown, sure, here, way, plain; } was[MAX_SPRITES];
    static short head[256], to[MAX_SPRITES], now_at[MAX_SPRITES], now_off[MAX_SPRITES];
    int nw = 0;
    memset(head, 0xFF, sizeof head);
    for (int i = 0; i < side_na; i++, nw++) {
        const SideCol *a = &side_a[i];
        was[nw].n = a->n; was[nw].hash = a->hash; was[nw].look = a->look; was[nw].x = a->x; was[nw].y = (short)a->y; was[nw].rows = a->rows; was[nw].zx = a->zx; was[nw].zy = a->zy; was[nw].taken = false;
        was[nw].kind = side_known ? side_kind[a->n] : 0; was[nw].off = side_from[a->n].off; was[nw].shown = side_from[a->n].shown; was[nw].went = side_from[a->n].went; was[nw].dx = side_from[a->n].dx; was[nw].dy = side_from[a->n].dy; was[nw].way = side_from[a->n].way; was[nw].plain = a->plain;
        was[nw].sure = side_known && side_sure[a->n]; was[nw].here = false;
        was[nw].fx = side_from[a->n].known ? side_from[a->n].x : a->x; was[nw].fy = side_from[a->n].known ? side_from[a->n].y : (short)a->y;
        was[nw].next = head[a->hash & 255]; head[a->hash & 255] = (short)nw;
    }
    side_na = side_cols(v, side_a);
    memset(side_kind, 0, sizeof side_kind);
    memset(side_sure, 0, sizeof side_sure);
    memset(side_from, 0, sizeof side_from);
    side_known = side_seen[0] = side_seen[1] = false;
    for (int pass = 0; pass < 4; pass++)
        for (int i = 0; nw && i < side_na; i++) {
            const SideCol *a = &side_a[i];
            int near = pass < 2 ? SIDE_STEP + 1 : pass == 2 ? 1024 : SIDE_STEP / 2 + 1;
            if (!pass) to[i] = -1; else if (to[i] >= 0) continue;
            for (int k = pass & 1 ? 0 : head[a->hash & 255]; k >= 0 && k < nw; k = pass & 1 ? k + 1 : was[k].next) {
                if (pass && was[k].taken) continue;
                if (pass == 1 ? was[k].look != a->look : pass == 3 ? was[k].rows != a->rows || was[k].zx != a->zx : was[k].hash != a->hash) continue;
                const int off = abs(side_diff(a->x - was[k].x)) + abs(side_diff(a->y - was[k].y));
                if (off < near) { near = off; to[i] = (short)k; }
            }
            if (to[i] < 0) continue;
            const int k = to[i];
            was[k].taken = true;
            if (!pass) { side_kind[a->n] = was[k].kind; side_sure[a->n] = was[k].sure; side_known |= was[k].kind != 0; was[k].here = true; }
            side_from[a->n].x = was[k].fx; side_from[a->n].y = was[k].fy; side_from[a->n].off = was[k].off;
            side_from[a->n].known = true; side_from[a->n].shown = was[k].shown;
            const int went = abs(side_diff(a->x - was[k].x)), before = was[k].went * 3 / 4;
            side_from[a->n].went = (short)(went > before ? went : before);
            side_from[a->n].dx = (short)side_diff(a->x - was[k].x); side_from[a->n].dy = (short)side_diff(a->y - was[k].y);
        }
    /* (a thing went as most of its columns did) */
    for (int i = 0, end; nw && i < side_na; i = end) {
        int most = 0, dx = 0, dy = 0;
        for (end = i + 1; end < side_na && side_a[end].with; end++) { }
        for (int q = i; q < end; q++) {
            const int x = side_from[side_a[q].n].dx, y = side_from[side_a[q].n].dy; int same = 0;
            if (to[q] < 0 || side_a[q].plain) continue;
            for (int r = i; r < end; r++) same += to[r] >= 0 && !side_a[r].plain && side_from[side_a[r].n].dx == x && side_from[side_a[r].n].dy == y;
            if (same > most || (same == most && abs(x) + abs(y) < abs(dx) + abs(dy))) { most = same; dx = x; dy = y; }
        }
        for (int q = i; most && q < end; q++) { side_from[side_a[q].n].dx = (short)dx; side_from[side_a[q].n].dy = (short)dy; side_from[side_a[q].n].way = true; }
    }
    memset(side_where, 0, sizeof side_where);
    for (int i = 0; nw && i < side_na; i++) if (to[i] >= 0) side_where[was[to[i]].n] = side_a[i].n;
    for (int k = 0; k < RING_MAX; k++) {
        const int now = rings[k].found && rings[k].rows ? rings[k].base : 0;
        for (int j = 0; side_ring[k] && now && j < 32 && side_ring[k] + j < MAX_SPRITES && now + j < MAX_SPRITES; j++) side_where[side_ring[k] + j] = (short)(now + j);
        side_ring[k] = (short)now;
    }
    /* what was near an edge and is gone now; now_at: where a column of the last picture is in this one */
    side_ngone = 0;
    for (int k = 0; k < nw; k++) now_at[k] = -1;
    for (int i = 0; i < side_na; i++) {
        const int k = nw ? to[i] : -1, off = k < 0 ? 0 : abs(side_diff(side_a[i].x - was[k].x)) + abs(side_diff(side_a[i].y - was[k].y));
        side_fresh[i] = k < 0 || off > EDGE_NEAR || (now_at[k] >= 0 && off >= now_off[k]);
        if (side_fresh[i]) continue;
        if (now_at[k] >= 0) side_fresh[now_at[k]] = true;
        now_at[k] = (short)i; now_off[k] = (short)off;
    }
    for (int j = 0, thing = -1, id = 0; j < side_nedge; j++) {
        const int k = side_edge[j].at, first = side_edge[j].first, end = side_edge[j].end < nw ? side_edge[j].end : nw;
        if (k >= nw || now_at[k] >= 0 || was[k].plain || wide_hide[was[k].n] || wide_hud[was[k].n]) continue;
        if (was[k].kind != SIDE_MOVED && was[k].kind != SIDE_PARTLY && was[k].n >= hud_front) continue;       /* (of the stage, or not known to be: letters fly out as well) */
        int by = -1;                                      /* the one of its thing next to it that is there still */
        const Extra *on = NULL;                           /* a piece beside the screen that hangs on to it */
        bool turned = false;                              /* what is there of it looks otherwise now, its next step: this column belonged to the last one */
        for (int q = first; q < end; q++) if (now_at[q] >= 0 && !was[q].plain && (by < 0 || abs(q - k) < abs(by - k))) by = q;
        for (int q = first; q < end && end - first <= 5; q++) turned |= now_at[q] >= 0 && !was[q].plain && side_a[now_at[q]].hash != was[q].hash;
        if (turned) continue;
        for (int q = first; !on && q < end; q++)
            for (int e = was[q].plain ? 2 : 0; e < 2 && !on; e++)
                for (int i = 0; i < nextra[e] && !on; i++) {
                    const Extra *x = &extra[e][i];
                    if (x->tied && x->own_hash == was[q].hash && abs(side_diff(x->own_x - was[q].x)) <= 3 && abs(side_diff(x->own_y - was[q].y)) <= 3) on = x;
                }
        if (first != thing) { thing = first; side_ids = side_ids < 30000 ? side_ids + 1 : 1000; id = side_ids; }
        Extra *o = &side_gone[side_ngone].o;
        *o = (Extra){ .x = (short)side_x(was[k].x), .y = (uint16_t)was[k].y, .rows = was[k].rows, .zx = was[k].zx, .zy = was[k].zy, .after = (short)(was[k].n - 1), .mine = true, .hash = was[k].hash, .group = on ? on->group : (short)id };
        memcpy(o->t, side_edge[j].t, sizeof o->t);
        side_gone[side_ngone].n = was[k].n; side_gone[side_ngone].dx = was[k].dx; side_gone[side_ngone].dy = was[k].dy;
        side_gone[side_ngone].half = by < 0 && on; side_gone[side_ngone].way = by < 0;
        side_gone[side_ngone].x0 = SCREEN_W; side_gone[side_ngone].x1 = -SCREEN_W;
        for (int q = first; q < end; q++) {
            if (side_x(was[q].x) < side_gone[side_ngone].x0) side_gone[side_ngone].x0 = (short)side_x(was[q].x);
            if (side_x(was[q].x) + was[q].zx + 1 > side_gone[side_ngone].x1) side_gone[side_ngone].x1 = (short)(side_x(was[q].x) + was[q].zx + 1);
        }
        if (by >= 0) {
            const SideCol *a = &side_a[now_at[by]];
            o->tied = true; o->own_hash = a->hash; o->own_rows = a->rows; o->own_x = was[by].x; o->own_y = (uint16_t)was[by].y;
            side_gone[side_ngone].dx = (short)side_diff(a->x - was[by].x); side_gone[side_ngone].dy = (short)side_diff(a->y - was[by].y);
        } else if (on) { o->tied = true; o->own_hash = on->own_hash; o->own_rows = on->own_rows; o->own_plain = on->own_plain; o->own_x = on->own_x; o->own_y = on->own_y; o->rx = on->rx; o->ry = on->ry; }
        side_ngone++;
    }
    side_nedge = 0;
    for (int i = 0, first = 0, end = 0; i < side_na && side_nedge < EDGE_MAX; i++) {
        const SideCol *a = &side_a[i];
        const int x = side_x(a->x);
        if (i >= end) for (first = i, end = i + 1; end < side_na && side_a[end].with; end++) { }
        if (x >= EDGE_NEAR && x + a->zx + 1 <= SCREEN_W - EDGE_NEAR) continue;
        side_edge[side_nedge].at = (short)i; side_edge[side_nedge].first = (short)first; side_edge[side_nedge].end = (short)end;
        memcpy(side_edge[side_nedge++].t, &v[a->n * 64], sizeof side_edge[0].t);
    }
    /* the others are, until they are compared themselves, what stood in their place and is gone now: a fighter's next step, about
       there; the next digit of a clock, just there and as large */
    for (int i = 0; nw && i < side_na; i++) {
        const SideCol *a = &side_a[i];
        int least = SIDE_STEP * 2, hit = -1;
        if (side_kind[a->n] || (to[i] >= 0 && was[to[i]].here && was[to[i]].hash == a->hash)) continue;
        for (int k = 0; k < nw; k++) {
            if (was[k].here || !was[k].kind) continue;
            const int dx = abs(side_diff(a->x - was[k].x)), dy = side_diff(a->y - was[k].y);
            if (dx > SIDE_STEP || dy >= was[k].rows * 16 || -dy >= a->rows * 16) continue;
            if (was[k].kind == SIDE_STILL && (was[k].rows != a->rows || dx > 4 || abs(dy) > 4)) continue;
            const int off = dx + abs(dy) / 4 + 2 * abs(a->rows - was[k].rows);
            if (off < least) { least = off; hit = k; }
        }
        if (hit >= 0) { side_kind[a->n] = was[hit].kind; side_known = true; }
    }
}

/* sprite n is not where it was first seen: it came from elsewhere (a letter of a title that flies in, a ship). HUD_SHAKE: a
   face that shakes stays where it is */
#define HUD_SHAKE 12
static bool side_came(int n, int x, int y)
{
    return side_from[n].known && abs(side_diff(x - side_from[n].x)) + abs(side_diff(y - side_from[n].y)) > HUD_SHAKE;
}

/* side_kind for the HUD, side_is: a column of which nothing is known (its side of the screen was not looked at) in a line of
   text is as the nearest one of that line in the sprites' order. In a game that keeps everything by its place on the screen (a
   ship in space: only the background moves with the camera) this tells nothing of what the HUD is: side_flown counts the
   columns that went about on the screen and stayed with the camera moved, against those that moved with it */
static uint8_t side_is[MAX_SPRITES];
static double side_flown[2];
static void side_spread(void)
{
    memset(side_is, 0, sizeof side_is);
    if (!side_known || (side_flown[0] > 200 && side_flown[0] > 2 * side_flown[1])) return;
    for (int i = 0; i < side_na; i++) side_is[side_a[i].n] = side_kind[side_a[i].n];
    /* A chain is one thing. A fighter who stands on both halves of the screen may be pulled along in the run to one side, that he
       stays on the screen: he is of the stage if a good part of him went with it in the run to his other side */
    for (int i = 0, end; i < side_na; i = end) {
        int with = side_is[side_a[i].n] == SIDE_MOVED || side_is[side_a[i].n] == SIDE_PARTLY, still = side_is[side_a[i].n] == SIDE_STILL;
        for (end = i + 1; end < side_na && side_a[end].n == side_a[end - 1].n + 1 && (wide_looked[0x8200 + side_a[end].n] & 0x40); end++) {
            const uint8_t kind = side_is[side_a[end].n];
            with += kind == SIDE_MOVED || kind == SIDE_PARTLY; still += kind == SIDE_STILL;
        }
        if (end - i < 2 || !with || !still) continue;
        const bool stage = 4 * with >= end - i && (with > 1 || end - i <= 3);
        for (int j = i; j < end; j++) if (side_is[side_a[j].n] != SIDE_PARTLY || !stage) side_is[side_a[j].n] = stage ? SIDE_MOVED : SIDE_STILL;
    }
    for (bool more = true; more; ) {                      /* (from letter to letter) */
        more = false;
        for (int i = 0; i < side_na; i++) {
            const SideCol *a = &side_a[i];
            if (side_is[a->n] || a->rows > 4 || side_seen[side_x(a->x) + 8 > SCREEN_W / 2]) continue;
            for (int d = 2; d < 2 + 2 * 8; d++) {
                const int k = d & 1 ? i + d / 2 : i - d / 2;
                if (k < 0 || k >= side_na || !side_is[side_a[k].n]) continue;
                const SideCol *c = &side_a[k];
                if (c->rows != a->rows || abs(side_diff(c->y - a->y)) > 8 || abs(side_diff(c->x - a->x)) > 40) continue;
                if (side_is[c->n] == SIDE_STILL) { side_is[a->n] = SIDE_STILL; more = true; }
                break;
            }
        }
    }
}

/* a new picture for which that side was not looked at (yet): what stands there moves on, for some pictures. As the piece of
   the game's own picture it belongs to, if that is there again; else as the stage. Drawn right after the thing it was drawn after
   before, or if that is gone after the last one before it that is still there */
#define EDGE_AGE 40                       /* so many pictures ago that side was looked at, at most */
static void side_left(int e, int d)
{
    for (int g = 0; g < side_ngone; g++) {
        Extra *o = &side_gone[g].o;
        const bool half = side_gone[g].half, way = side_gone[g].way;
        const int dx = half ? o->rx - d : side_gone[g].dx, x = o->x + dx, y = o->y + (half ? o->ry : side_gone[g].dy), w = o->zx + 1, in = half ? 24 : EDGE_IN;
        if (e ? o->x + w <= SCREEN_W - EDGE_NEAR : o->x >= EDGE_NEAR) continue;           /* (the other edge) */
        bool other = false;
        for (int i = 0; i < side_na && !other && way; i++)
            other = side_fresh[i] && side_a[i].hash != o->hash && side_over(&side_a[i], x, y, o->rows, o->zx, o->zy);
        if (other) continue;
        if (way && (e ? side_gone[g].x0 + dx < SCREEN_W - in - 1 : side_gone[g].x1 + dx > in + 1)) {
            for (int i = 0; half && i < nextra[e]; i++) if (extra[e][i].group == o->group) extra[e][i].age = EXTRA_AGE;
            continue;
        }
        if (nextra[e] == EXTRA_MAX) break;
        if (e ? x + w <= SCREEN_W - EDGE_STRIP || x < SCREEN_W - in || x > SCREEN_W + side_need[1] + 8 : x >= EDGE_STRIP || x + w > in || x + w < -side_need[0] - 8) continue;
        if (way && !half) { o->rx = side_pace(side_gone[g].dx + d); o->ry = side_pace(side_gone[g].dy); }
        int at = 0;                                       /* (its place among the others, still by the last picture's numbers) */
        while (at < nextra[e] && extra[e][at].after < side_gone[g].n) at++;
        memmove(&extra[e][at + 1], &extra[e][at], (size_t)(nextra[e]++ - at) * sizeof extra[0][0]);
        extra[e][at] = *o;
    }
}
static void side_go_on(void)
{
    bool hashed = false;
    for (int e = 0; e < 2; e++) {
        const int now = ground_place(extra_ground[e]), d = now == RING_NONE || extra_place[e] == RING_NONE ? 0 : now - extra_place[e];
        extra_place[e] = now; side_step[e] = d;
        if (extra_age[e] < 1000) extra_age[e]++;
        if (now == RING_NONE || d > 64 || d < -64) { nextra[e] = 0; continue; }
        if (extra_age[e] <= EDGE_AGE) side_left(e, d);
        if (!nextra[e]) continue;
        if (!hashed) { side_hash(side_na); hashed = true; }
        /* how far each thing went: as that of its columns in the game's own picture that is found again best; else its own way */
        static struct { short id, mx, my, near; } go[EXTRA_MAX]; static uint8_t of[EXTRA_MAX];
        int ngo = 0, kept = 0;
        for (int i = 0; i < nextra[e]; i++) {
            Extra *o = &extra[e][i];
            int g = 0;
            while (g < ngo && go[g].id != o->group) g++;
            if (g == ngo) { go[g].id = o->group; go[g].mx = (short)(o->rx - d); go[g].my = o->ry; go[g].near = 25; ngo++; }
            of[i] = (uint8_t)g;
            for (int k = o->tied ? side_head[o->own_hash & 1023] : -1; k >= 0; k = side_a[k].next) {
                const SideCol *a = &side_a[k];
                const int ax = side_diff(a->x - o->own_x), ay = side_diff(a->y - o->own_y);
                const int off = o->own_plain ? 12 + (abs(ax + d) + 2 * abs(ay)) / 2 : abs(ax + d - o->rx) + 2 * abs(ay - o->ry);
                if (a->hash == o->own_hash && off < go[g].near) { go[g].near = (short)off; go[g].mx = (short)ax; go[g].my = (short)ay; }
            }
        }
        for (int g = 0; g < ngo; g++) if (go[g].near == 25) go[g].near = 100;
        for (int i = 0; i < nextra[e]; i++) {
            Extra *o = &extra[e][i];
            const int g = of[i];
            if (!o->tied || go[g].near < 25) continue;       /* it looks otherwise now (a boat being paddled): one of that size at that height */
            for (int k = 0; k < side_na; k++) {
                const SideCol *a = &side_a[k];
                const int ax = side_diff(a->x - o->own_x), ay = side_diff(a->y - o->own_y), off = abs(ax + d - o->rx) + 2 * abs(ay - o->ry);
                if (a->rows == o->own_rows && off < 9 && off + 50 < go[g].near) { go[g].near = (short)(off + 50); go[g].mx = (short)ax; go[g].my = (short)ay; o->own_hash = a->hash; o->own_plain = a->plain; }
            }
        }
        for (int i = 0; i < nextra[e]; i++) {
            Extra *o = &extra[e][i];
            const int mx = go[of[i]].mx, my = go[of[i]].my;
            if (++o->age > EXTRA_AGE) continue;
            while (o->after > 0 && !side_where[o->after]) o->after--;
            o->after = side_where[o->after];
            o->x = (short)(o->x + mx); o->y = (uint16_t)((o->y + my) & 0x1FF);
            o->own_x = (short)((o->own_x + mx) & 0x1FF); o->own_y = (uint16_t)((o->own_y + my) & 0x1FF);
            if (go[of[i]].near < 100) { o->rx = side_pace(mx + d); o->ry = side_pace(my); }
            if (o->x < -side_need[0] - 64 || o->x > SCREEN_W + side_need[1] + 64) continue;      /* (out of sight) */
            bool again = false;                       /* (the game draws it itself, or something else in its place) */
            for (int k = 0; o->mine && k < side_na && !again; k++)
                again = side_a[k].rows == o->rows && side_a[k].zx == o->zx && abs(side_diff(side_a[k].x - o->x)) <= 3 && abs(side_diff(side_a[k].y - o->y)) <= 3;
            if (!again) { if (kept != i) extra[e][kept] = *o; kept++; }
        }
        nextra[e] = kept;
        /* a piece that came into the game's own picture: a new column there, with its tiles, the nearest to it */
        for (int k = 0; k < side_na && nextra[e]; k++) {
            const SideCol *a = &side_a[k];
            const int x = side_x(a->x);
            int hit = -1, near = EDGE_NEAR;
            if (!side_fresh[k] || (e ? x + a->zx < SCREEN_W - EDGE_NEAR : x > EDGE_NEAR)) continue;
            for (int i = 0; i < nextra[e]; i++) {
                const Extra *o = &extra[e][i];
                const int off = abs(side_diff(a->x - o->x)) + abs(side_diff(a->y - o->y));
                if (o->hash == a->hash && off < near) { near = off; hit = i; }
            }
            if (hit >= 0) memmove(&extra[e][hit], &extra[e][hit + 1], (size_t)(--nextra[e] - hit) * sizeof extra[0][0]);
        }
    }
}

/* The HUD's sprites of this frame (see "the HUD in the wider view"). step: how far the stage moved since the last
   frame. A chain is known by its place, height and length, so one that stays put is found again the next frame
   whatever sprite numbers the game gives it; a fighter's chain changes with every step it takes. */
static int fix_bar_row(void);

/* A text across the screen in several pieces (a word or a letter each): the last chains the game draws but for the
 * portraits, in lines - chains of one height and size after each other - that each lie about the middle of the
 * screen, TEXT_ROWS tiles high at most, one of them HUD_BANNER pixels wide at least, all at rest for HUD_STILL
 * frames. The pieces are remembered by their tiles: the next time they are known one by one, from the first frame on,
 * also while they grow or move, and a new line beside a known one is at its place at once. The very first time the text slides to the middle in TEXT_GLIDE frames. */
#define TEXT_ROWS 4
#define TEXT_KEYS 64
#define TEXT_GLIDE 12
static uint32_t text_key[TEXT_KEYS];
static int text_next, text_glide = TEXT_GLIDE;
static uint32_t text_hash(const uint16_t *v, int n, int k, int rows)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < k; i++) for (int j = 0; j < rows; j++) h = (h ^ v[(n + i) * 64 + 2 * j]) * 16777619u;
    return h ? h : 1;
}
static void text_frame(const uint16_t *v)
{
    typedef struct { short n, k, x0, x1, ty, rows; bool known, still, done; uint32_t key; } Piece;
    static Piece pc[MAX_SPRITES];
    int np = 0; bool any = false;
    for (int n = hud_top_ring + 1; n < MAX_SPRITES; ) {
        uint16_t s3 = v[0x8200 + n];
        int k = 1, w = ((v[0x8000 + n] >> 8) & 0xF) + 1, rows = s3 & 0x3F;
        while (n + k < MAX_SPRITES && (v[0x8200 + n + k] & 0x40)) { w += ((v[0x8000 + n + k] >> 8) & 0xF) + 1; k++; }
        if (!(s3 & 0x40) && rows && !wide_of_ring[n] && n >= hud_front && wide_hud[n] != 1 && wide_hud[n] != 3 && side_is[n] != SIDE_MOVED && side_is[n] != SIDE_PARTLY) {
            int x = v[0x8400 + n] >> 7;
            Piece *c = &pc[np++];
            c->n = (short)n; c->k = (short)k; c->rows = (short)rows; c->ty = (short)((0x200 - (s3 >> 7)) & 0x1FF);
            c->x0 = (short)(x >= 0x1C0 ? x - 0x200 : x); c->x1 = (short)(c->x0 + w);
            c->done = wide_hud[n] != 0; c->known = c->still = false; c->key = 0;
            if (rows <= TEXT_ROWS && k >= 2 && !c->done) {
                c->key = text_hash(v, n, k, rows);
                for (int i = 0; i < TEXT_KEYS && !c->known; i++) c->known = text_key[i] == c->key;
                uint32_t key = (uint32_t)x | (uint32_t)(s3 >> 7) << 9 | (uint32_t)rows << 18 | (uint32_t)(k > 63 ? 63 : k) << 24;
                for (int i = 0; i < HUD_KEYS && !c->still; i++) c->still = hud_keys[i].used && hud_keys[i].key == key && hud_now - hud_keys[i].since >= HUD_STILL;
            }
            if (c->known) { any = true; for (int i = 0; i < k; i++) wide_hud[n + i] = 9; }
        }
        n += k;
    }
    /* the lines, from the last one back */
    int first = np; bool wide = false, with = false;      /* with: there is a known text already */
    for (int i = 0; i < np; i++) with |= pc[i].known || pc[i].done;
    for (int e = np - 1; e >= 0; ) {
        int b = e, x0 = pc[e].x0, x1 = pc[e].x1; bool still = pc[e].still || pc[e].done, all = pc[e].known || pc[e].done;
        while (b > 0 && pc[b - 1].ty == pc[e].ty && pc[b - 1].rows == pc[e].rows) {
            b--;
            if (pc[b].x0 < x0) x0 = pc[b].x0;
            if (pc[b].x1 > x1) x1 = pc[b].x1;
            still = still && (pc[b].still || pc[b].done); all = all && (pc[b].known || pc[b].done);
        }
        int off = x0 + x1 - SCREEN_W;
        if (all) { e = b - 1; first = b; continue; }          /* (wherever it is: it may only be coming in) */
        if (!(still || with) || pc[e].rows > TEXT_ROWS || pc[e].ty < 32 || pc[e].ty + pc[e].rows * 16 > HUD_GROUND || off < -32 || off > 32) break;
        wide = wide || x1 - x0 >= HUD_BANNER;
        first = b; e = b - 1;
    }
    bool fresh = false;
    for (int i = first; (wide || with) && i < np; i++) {
        if (pc[i].done || pc[i].known || !pc[i].key) continue;
        text_key[text_next] = pc[i].key; text_next = (text_next + 1) % TEXT_KEYS;
        for (int j = 0; j < pc[i].k; j++) wide_hud[pc[i].n + j] = 9;
        any = fresh = true;
    }
    if (fresh && !with) text_glide = 0;
    if (any && text_glide < TEXT_GLIDE) text_glide++;
}

/* the letters of such lines, each a sprite of its own. (Not one of equal tiles: that may be anything) */
#define LETTER_KEYS 256
static uint32_t letter_key[LETTER_KEYS];
static int letter_next;
static uint32_t letter_hash(const uint16_t *v, int n, int rows)
{
    bool plain = true;
    for (int j = 1; j < rows && plain; j++) plain = v[n * 64 + 2 * j] == v[n * 64];
    return plain ? 0 : text_hash(v, n, 1, rows);
}
static bool letter_known(uint32_t key)
{
    for (int i = 0; key && i < LETTER_KEYS && letter_key[i]; i++) if (letter_key[i] == key) return true;
    return false;
}

#define HUD_PIECES 128
#define HUD_GAP 20
#define HUD_GLIDE 4
static short hud_off[MAX_SPRITES];                /* how far the HUD's sprites are moved (wide_hud 1 to 3) */
typedef struct { short n, k, x0, x1, y0, y1, home; bool done, old; } HudPiece;   /* home: where its left edge was first, if it is not there; old: at rest for HUD_STAY frames */
static inline uint8_t hud_edge(int x0, int x1) { return x1 <= SCREEN_W / 2 && x0 <= HUD_EDGE ? 1 : x0 >= SCREEN_W / 2 && x1 >= SCREEN_W - HUD_EDGE ? 3 : 2; }
/* two pieces are of one thing: they touch, or are of a line of text (as tall, at one height, a space between them at most). But
   not something that has been there for a while (a portrait) and what flies by (a letter of the round's end) */
static bool hud_same(const HudPiece *p, const HudPiece *q)
{
    if ((p->old && side_from[q->n].went > 2) || (q->old && side_from[p->n].went > 2)) return false;
    const int gx = p->x0 > q->x0 ? p->x0 - q->x1 : q->x0 - p->x1, gy = p->y0 > q->y0 ? p->y0 - q->y1 : q->y0 - p->y1;
    return (gx <= 0 && gy <= 0) || (gx <= HUD_GAP && p->y1 - p->y0 == q->y1 - q->y0 && abs(p->y0 - q->y0) <= 8);
}
static void hud_frame(const uint16_t *v, bool live, int step)
{
    memset(wide_hud, 0, sizeof wide_hud);
    hud_e = video_wide_hud ? wide_m : 0;
    if (!live) { memset(hud_off, 0, sizeof hud_off); return; }
    hud_now++;
    hud_cam += step;
    static HudPiece piece[HUD_PIECES];
    static struct { short n, k, x0, w, ty, rows; bool stage, rest, flat, hud; HudKey *h; } ch[MAX_SPRITES];
    int np = 0, nc = 0;
    side_spread();
    int bar = fix_bar_row() * 8;                                  /* the life bar's first line, < 0: none */
    for (int n = 1; n < MAX_SPRITES; ) {
        uint16_t s3 = v[0x8200 + n];
        int k = 1, w = ((v[0x8000 + n] >> 8) & 0xF) + 1, rows = s3 & 0x3F;
        while (n + k < MAX_SPRITES && (v[0x8200 + n + k] & 0x40)) { w += ((v[0x8000 + n + k] >> 8) & 0xF) + 1; k++; }
        if (!(s3 & 0x40) && rows && !wide_of_ring[n] && n > hud_top_ring) {
            int x = v[0x8400 + n] >> 7;
            uint32_t key = (uint32_t)x | (uint32_t)(s3 >> 7) << 9 | (uint32_t)rows << 18 | (uint32_t)(k > 63 ? 63 : k) << 24;
            HudKey *h = NULL, *spare = NULL;
            for (int i = 0; i < HUD_KEYS && !h; i++) {
                if (hud_keys[i].used && hud_keys[i].key == key) h = &hud_keys[i];
                else if (!hud_keys[i].used && !spare) spare = &hud_keys[i];
            }
            /* (what only comes by at a place of the HUD - as large as a letter that stood there - is not of it) */
            const bool guest = h && h->hud && k == 1 && side_from[n].known && !side_from[n].shown && side_from[n].went > 0;
            if (guest) { n += k; continue; }
            if (!h && spare) { h = spare; h->key = key; h->cam0 = h->cam1 = hud_cam; h->since = hud_now; h->hud = false; h->used = true; }
            const int kind = side_is[n];                              /* seen with the camera moved: no guess any more */
            if (h) {
                if (hud_front && n < hud_front && kind != SIDE_MOVED && hud_now - h->since >= HUD_UNDER && abs(hud_cam - h->cam1) >= 2 * HUD_TRAVEL) { hud_under = true; hud_front = 0; }
                const bool of_stage = kind == SIDE_MOVED || kind == SIDE_PARTLY || n < hud_front;
                if (of_stage) { h->hud = false; h->cam0 = hud_cam; }
                int gone = hud_cam - h->cam0;
                if (!of_stage && (gone >= HUD_TRAVEL || gone <= -HUD_TRAVEL || kind == SIDE_STILL)) h->hud = true;
                if (!h->hud && !of_stage && k == 1 && rows > 1 && rows <= TEXT_ROWS && letter_key[0] && letter_known(letter_hash(v, n, rows))) h->hud = true;
                h->last = hud_now;
                int x0 = x >= 0x1C0 ? x - 0x200 : x;              /* begins left of the picture */
                int off = 2 * x0 + w - SCREEN_W;                  /* twice its middle's distance from the screen's */
                int ty = (0x200 - (s3 >> 7)) & 0x1FF;
                if (!h->hud && !of_stage && bar >= 0 && k >= 2 && rows <= 3 && ty < bar + 8 && ty + rows * 16 > bar && hud_now - h->since >= HUD_STILL
                    && ((x0 >= 0 && x0 <= HUD_EDGE && x0 + w <= SCREEN_W / 2) || (x0 >= SCREEN_W / 2 && x0 + w <= SCREEN_W && x0 + w >= SCREEN_W - HUD_EDGE)))
                    h->hud = true;
                ch[nc].n = (short)n; ch[nc].k = (short)k; ch[nc].x0 = (short)x0; ch[nc].w = (short)w; ch[nc].ty = (short)ty; ch[nc].rows = (short)rows;
                ch[nc].hud = h->hud;                              /* (another one may be at the same place) */
                ch[nc].stage = of_stage; ch[nc].rest = hud_now - h->since >= HUD_STILL; ch[nc].h = h;
                ch[nc++].flat = !of_stage && w >= HUD_BANNER && rows <= 3 && (v[0x8000 + n] & 0xFF) == 0xFF && off >= -16 && off <= 16 && ty + rows * 16 <= HUD_GROUND;
            }
        }
        n += k;
    }
    int text = -1;                                                /* where the last line of letters ended: one beside it may be shorter */
    for (int i = 0, end; i < nc; i = end) {
        int x0 = ch[i].x0, x1 = x0 + ch[i].w, grids = 0; uint32_t grid = 0;
        bool rest = true, stage = false, any = false;
        for (end = i; end < nc && ch[end].rows == ch[i].rows; end++) {
            const int a = ch[end].x0, b = a + ch[end].w;
            if (end > i && (abs(ch[end].ty - ch[end - 1].ty) > 2 || a - x1 > 2 * HUD_GAP || x0 - b > 2 * HUD_GAP)) break;
            if (a < x0) x0 = a;
            if (b > x1) x1 = b;
            grid |= 1u << (a & 15);
            stage |= ch[end].stage; any |= ch[end].hud;
            rest = rest && ch[end].rest && (ch[end].hud || abs(hud_cam - ch[end].h->cam0) >= 2);
        }
        for (; grid; grid &= grid - 1) grids++;
        const int off = x0 + x1 - SCREEN_W;
        if (stage || end - i < LETTERS || grids < 3 || ch[i].rows > TEXT_ROWS) continue;
        if (!any && (text != i || x1 - x0 < HUD_BANNER / 2) && (!rest || off < -32 || off > 32 || ch[i].ty < 32
            || ch[i].ty + ch[i].rows * 16 > HUD_GROUND || x1 - x0 < HUD_BANNER)) continue;
        for (int j = i; j < end; j++) {
            ch[j].hud = ch[j].h->hud = true;
            const uint32_t key = ch[j].k == 1 ? letter_hash(v, ch[j].n, ch[j].rows) : 0;
            if (key && !letter_known(key)) { letter_key[letter_next] = key; letter_next = (letter_next + 1) % LETTER_KEYS; }
        }
        text = end;
    }
    for (int c = 0; c < nc; c++) {
        const int n = ch[c].n, k = ch[c].k, x0 = ch[c].x0, x = v[0x8400 + n] >> 7, ty = ch[c].ty >= 0x180 ? ch[c].ty - 0x200 : ch[c].ty;
        const HudKey *h = ch[c].h;
        if (ch[c].hud || ch[c].flat) for (int i = 0; i < k; i++) wide_hud[n + i] = 2;
        if (!ch[c].hud || np == HUD_PIECES) continue;
        const int hx = side_from[n].x, home = hud_now - h->since >= HUD_STAY || !side_came(n, x, ty) ? x0 : hx >= 0x1C0 ? hx - 0x200 : hx;
        piece[np++] = (HudPiece){ (short)n, (short)k, (short)x0, (short)(x0 + ch[c].w), (short)ty, (short)(ty + ch[c].rows * 16), (short)home, false, hud_now - h->since >= HUD_STAY };
    }
    /* Pieces of one thing (an emblem in its ring, a word) go together. It is of an edge if it lies there as a whole (a portrait);
       further in (a name of the round's opening) it stays with the middle, at its distance from what is beside it. So does what
       came to the edge from further in, until it has been there for a while. What changes its place glides there */
    memset(hud_off, 0, sizeof hud_off);
    for (int i = 0; i < np; i++) {
        if (piece[i].done) continue;
        short list[HUD_PIECES]; int nl = 0, x0 = SCREEN_W, x1 = 0, from = SCREEN_W, till = 0, off = 0, known = 0, there = 0;
        int fast = 0;
        list[nl++] = (short)i; piece[i].done = true;
        for (int a = 0; a < nl; a++) {
            const HudPiece *p = &piece[list[a]];
            if (p->x0 < x0) x0 = p->x0;
            if (p->x1 > x1) x1 = p->x1;
            if (p->home < from) from = p->home;
            if (p->home + p->x1 - p->x0 > till) till = p->home + p->x1 - p->x0;
            if (side_from[p->n].shown && !known++) off = side_from[p->n].off;
            there += side_from[p->n].known;
            if (side_from[p->n].went > fast) fast = side_from[p->n].went;
            for (int j = 0; j < np; j++) if (!piece[j].done && hud_same(p, &piece[j])) { piece[j].done = true; list[nl++] = (short)j; }
        }
        uint8_t g = hud_edge(x0, x1);
        if ((g == 1 && from > HUD_EDGE + HUD_SHAKE) || (g == 3 && till < SCREEN_W - HUD_EDGE - HUD_SHAKE)) g = 2;
        /* (what goes about, and has not come in over that edge just now, is not put there: a figure; what is there already may shake) */
        if (((g == 1 && from > 0) || (g == 3 && till < SCREEN_W)) && fast > 2 && known && off != (g == 1 ? -hud_e : hud_e)) g = 2;
        const int to = g == 1 ? -hud_e : g == 3 ? hud_e : 0;
        for (int a = 0; a < nl; a++) {
            const HudPiece *p = &piece[list[a]];
            /* (what stood there as a part of the stage until now goes to its place from there) */
            int o = side_from[p->n].shown ? side_from[p->n].off : known ? off : 2 * there > nl ? -wide_shift : to;
            /* (a letter that flies in from the edge is in its place when it lands, not after) */
            const int by = HUD_GLIDE + side_from[p->n].went / 2;
            o = to > o + by ? o + by : to < o - by ? o - by : to;
            for (int j = 0; j < p->k; j++) { wide_hud[p->n + j] = g; hud_off[p->n + j] = (short)o; }
        }
    }
    /* a chain that is gone: forgotten at once if it was not of the HUD, else after HUD_KEEP frames - if it stayed there for a
       while: not every place a letter flew by */
    for (int i = 0; i < HUD_KEYS; i++)
        if (hud_keys[i].used && hud_keys[i].last != hud_now
            && (!hud_keys[i].hud || hud_now - hud_keys[i].last > (hud_keys[i].last - hud_keys[i].since >= HUD_STAY ? HUD_KEEP : HUD_STILL)))
            hud_keys[i].used = false;
    text_frame(v);
}

static void fix_plan(const uint16_t *v, const uint16_t *pal);
static void sky_find(const uint16_t *v);
static void vs_frame(const uint16_t *v);

/* a screen without a stage: its figures of each half (see there) */
static void back_figures(const uint16_t *v)
{
    back_d = hud_e * BACK_APART / 10;
    if (back_d <= 0) return;
    int ext[2][2] = { { 512, -512 }, { 512, -512 } };          /* where the figures of the left and right half stand */
    for (int pass = 0; pass < 2; pass++)
        for (int n = back_top + 1; n < MAX_SPRITES; ) {
            uint16_t s3 = v[0x8200 + n];
            int k = 1, w = ((v[0x8000 + n] >> 8) & 0xF) + 1, rows = s3 & 0x3F;
            while (n + k < MAX_SPRITES && (v[0x8200 + n + k] & 0x40)) { w += ((v[0x8000 + n + k] >> 8) & 0xF) + 1; k++; }
            if (!(s3 & 0x40) && rows) {
                int x = v[0x8400 + n] >> 7, x0 = x >= 0x1C0 ? x - 0x200 : x;
                int side = x0 + w <= SCREEN_W / 2 ? 0 : x0 >= SCREEN_W / 2 ? 1 : -1;
                if (side >= 0 && !pass && k >= 2 && rows >= 5 && rows <= 0x20) {
                    if (x0 < ext[side][0]) ext[side][0] = x0;
                    if (x0 + w > ext[side][1]) ext[side][1] = x0 + w;
                }
                if (side >= 0 && pass && x0 < ext[side][1] && x0 + w > ext[side][0])
                    for (int i = 0; i < k; i++) wide_hud[n + i] = (uint8_t)(5 + side);
            }
            n += k;
        }
}

/* how far sprite n is drawn from where the game has it, seen from the stage */
static int vs_top, vs_move;
static inline int wide_move(int n)
{
    const uint8_t g = wide_hud[n];
    if (!g) return wide_own[n];
    return wide_shift + (g == 9 ? -wide_shift * (TEXT_GLIDE - text_glide) / TEXT_GLIDE : g == 4 ? vs_move : g < 4 || g >= 7 ? hud_off[n] : (g & 1 ? -1 : 1) * back_d);
}

static struct { bool any, held; int step, left, right, moved, from; } wf;    /* (moved, from: how much the stage scrolled, where it was shown before) */
/* test: a line per frame: frame, stage found, sideways move, known stage left and right, shown wider; the dots left open at
   the left and right (open_dots), places where a piece of the FIX layer was torn apart; the layers as first
   sprite:columns:move of its own; beside the screen: pieces left/right/hidden:looked at; what the picture is for (w1 wider,
   w0 not, w-1 either), why it changed (1 a new scene, 2 a cut, 3 after a while, 4 a scene's first pictures), lines with
   something all along each edge, dots at the seam of a background, lines not plain at each edge; how far each layer is known
   left and right; how many columns the pictures with the moved camera told; where the stage ends; pieces of one line (as tall, at
   one height, side by side) that are not moved alike, and the first of them */
static void wide_log_apart(const uint16_t *v)
{
    static struct { short n, x0, x1, ty, rows; } p[MAX_SPRITES];
    int np = 0, apart = 0, first = 0;
    for (int n = 1; n < MAX_SPRITES; ) {
        const uint16_t s3 = v[0x8200 + n];
        int k = 1, w = ((v[0x8000 + n] >> 8) & 0xF) + 1;
        while (n + k < MAX_SPRITES && (v[0x8200 + n + k] & 0x40)) { w += ((v[0x8000 + n + k] >> 8) & 0xF) + 1; k++; }
        if (!(s3 & 0x40) && (s3 & 0x3F) && !wide_of_ring[n] && !wide_hide[n]) {
            const int x = v[0x8400 + n] >> 7, x0 = x >= 0x1C0 ? x - 0x200 : x, y = (0x200 - (s3 >> 7)) & 0x1FF;
            if ((s3 & 0x3F) <= 4 && x0 < SCREEN_W && x0 + w > 0 && y < SCREEN_H + 16 && side_from[n].went <= 3) {
                p[np].n = (short)n; p[np].x0 = (short)x0; p[np].x1 = (short)(x0 + w); p[np].ty = (short)y; p[np++].rows = (short)(s3 & 0x3F);
            }
        }
        n += k;
    }
    for (int a = 0; a < np; a++)
        for (int b = a + 1; b < np; b++)
            if (p[b].n - p[a].n <= 12 && p[a].rows == p[b].rows && abs(p[a].ty - p[b].ty) <= 2 && p[b].x0 - p[a].x1 <= 16 && p[a].x0 - p[b].x1 <= 16 && (wide_hud[p[a].n] || wide_hud[p[b].n])
                && abs(wide_move(p[a].n) - wide_move(p[b].n)) > 1 && !apart++) first = p[a].n;
    if (apart) fprintf(test_log, " t%d/%d", apart, first);
}
static void wide_log(int want, int why)
{
    fprintf(test_log, "%llu %d %d %d %d %d %d %d %d", (unsigned long long)ng->frame, wf.any, wide_shift, wf.any ? wf.left : 0, wf.any ? wf.right : 0,
            (int)video_wide_live, open_dots[0], open_dots[1], test_torn);
    for (int k = 0; k < RING_MAX; k++) if (rings[k].base && rings[k].found && rings[k].rows) fprintf(test_log, " %d:%d:%d", rings[k].base, rings[k].n, rings[k].own);
    fprintf(test_log, " b%d/%d/%d:%d:0", nextra[0], nextra[1], nhide[0] + nhide[1], side_known);
    fprintf(test_log, " w%d/%d/%d/%d/%d/%d/%d r", want, why, edge_lines[0], edge_lines[1], seam_dots, seam_lines[0], seam_lines[1]);
    for (int k = 0; k < RING_MAX; k++) if (rings[k].base && rings[k].found && rings[k].rows) fprintf(test_log, "%d/%d/", rings[k].reach_l, rings[k].reach_r);
    fprintf(test_log, " l%d", side_learnt); side_learnt = 0;
    for (int k = 0; k < RING_MAX; k++) if (rings[k].base && rings[k].found && rings[k].rows && rings[k].n == 32 && (rings[k].end_l < 512 || rings[k].end_r < 512)) fprintf(test_log, " e%d:%d/%d", rings[k].base, rings[k].end_l, rings[k].end_r);
    if (wf.any && video_wide_live) wide_log_apart(wide_looked);
    fprintf(test_log, "\n");
    test_torn = 0;
}

/* once a frame, before its first line is parsed: first the stage (wide_stage), then, with what the pictures of both sides
   told, what is shown over it (wide_rest) */
static void wide_lay(const uint16_t *v, int need[2]);
static void stage_cut(void);
bool ngl_limits_camera(int *stop, int *left);      /* recomp_rt.c */
/* the chain of columns that begins with sprite n: its width and last sprite; 0: none, or not at full size */
static int chain_wide(const uint16_t *v, int n, int *last)
{
    int k = n;
    if (n >= MAX_SPRITES || (v[0x8200 + n] & 0x40) || (v[0x8200 + n] & 0x3F) < 14 || (v[0x8000 + n] & 0xFFF) != 0xFFF) return 0;
    while (k + 1 < MAX_SPRITES && (v[0x8200 + k + 1] & 0x40)) if ((v[0x8000 + ++k] >> 8 & 0xF) != 0xF) return 0;
    *last = k;
    return (k - n + 1) * 16;
}
static void flash_find(const uint16_t *v)
{
    flash_first = flash_last = 0;
    if (video_wide_scene() != 2) return;
    for (int n = 1; n < MAX_SPRITES; n++) {
        int a = 0, b = 0;
        const int w = chain_wide(v, n, &a);
        if (w < 64 || w > SCREEN_W) continue;
        const int x = v[0x8400 + n] >> 7;
        if (w == SCREEN_W) { if (x) continue; b = a; }
        else {
            const int m = a + 1, w2 = chain_wide(v, m, &b);
            if (w + w2 != SCREEN_W || v[0x8200 + m] != v[0x8200 + n]) continue;
            const int x2 = v[0x8400 + m] >> 7;
            if (!(x == 0 && x2 == w) && !(x2 == 0 && x == w2)) continue;
        }
        flash_first = n; flash_last = b;
        return;
    }
}
static bool wide_stage(const uint16_t *v, int need[2])
{
    wide_looked = v;
    wide_m = video_wide_margin > (VIDEO_WIDE_MAX - SCREEN_W) / 2 ? (VIDEO_WIDE_MAX - SCREEN_W) / 2 : video_wide_margin;
    video_wide_w = SCREEN_W + 2 * wide_m;
    for (int k = 0; k < RING_MAX; k++) rings[k].found = false;
    memset(wide_of_ring, 0, sizeof wide_of_ring);
    hud_top_ring = hud_front = 0;

    int moved = 0, step = 0; bool any = false;
    for (int n = 1; n + RING_MIN <= MAX_SPRITES; n++) {
        int len = ring_at(v, n);
        if (!len) continue;
        Ring *r = NULL;
        for (int k = 0; k < RING_MAX; k++) if (rings[k].base == n) r = &rings[k];
        if (!r) {
            /* a layer known to begin a little further on: these columns are its own, with a stray one before it */
            bool later = false;
            for (int k = 0; k < RING_MAX; k++) later |= rings[k].base > n && rings[k].base <= n + 4 && ring_at(v, rings[k].base) == rings[k].n;
            if (later) continue;
        }
        int rows = 0;
        for (int j = 0; j < len; j++) { int h = v[0x8200 + n + j] & 0x3F; if (h > rows) rows = h; wide_of_ring[n + j] = true; }
        if (!rows) {
            /* hidden (between two rounds, in a flash): what the game does to it meanwhile is not looked at - it
               may empty the columns and load them again, still at the old place. It is compared with what is
               known once it is shown again. */
            if (r && r->n <= len) { r->found = true; r->lost = 0; r->rows = 0; if (r->front > 0 && !hud_front && !hud_under) hud_front = n; }
            n += len - 1; continue;
        }
        int more = 0;
        if (r && len > r->n) {
            /* a stray sprite right behind it, or the layer is longer than it looked: a whole ring, or a column the game shows */
            for (int j = r->n; j < len; j++) if (len == 32 || (v[0x8200 + n + j] & 0x3F)) more = j + 1;
            len = r->n;
        }
        if (r && r->n == len) {
            bool back = !r->rows;
            bool anew = false; int d = 0, a;
            if (back || r->fresh) d = (((-(v[0x8400 + n] >> 7)) - r->scroll + 256) & 0x1FF) - 256;
            int loaded = 0;
            if (back) for (int j = 0; j < len; j++) loaded += memcmp(r->seen[j], &v[(n + j) * 64], sizeof r->seen[0]) != 0;
            /* set anew while hidden: recognized by its columns. Or a scene just loaded, still in the dark: its columns came before
               its camera, and were taken for what lies at the last scene's place */
            if (d > 32 || d < -32) { if (!back) r->was = 0; ring_reset(r, v); anew = true; }
            else if (loaded >= 3) { ring_reset(r, v); d = 0; }             /* the same with the camera where it was */
            else d = ring_update(r, v, &anew);
            a = d < 0 ? -d : d;
            if (anew) moved = 256;
            else if (back) ;                                  /* shown again after a flash: no movement of the camera */
            else { if (a > moved) moved = a; if (a > (step < 0 ? -step : step)) step = d; }
            if (more) { ring_grow(r, v, more); len = more; }
        } else {
            for (int k = 0; k < RING_MAX && !r; k++) if (!rings[k].base && rings[k].was == n) r = &rings[k];
            for (int k = 0; k < RING_MAX && !r; k++) if (!rings[k].base && !rings[k].was) r = &rings[k];
            for (int k = 0; k < RING_MAX && !r; k++) if (!rings[k].base || rings[k].lost) r = &rings[k];
            if (!r) { n += len - 1; continue; }
            if (r->was != n) r->front = 0;
            r->base = n; r->n = len; ring_reset(r, v); moved = 256;
        }
        r->found = true; r->lost = 0; r->rows = 0;
        for (int j = 0; j < len; j++) { int h = v[0x8200 + n + j] & 0x3F; if (h > r->rows) { r->rows = h; r->y = v[0x8200 + n + j] >> 7; } }
        if (r->rows) {
            any = true;
            /* a layer far on in the sprites' order lies before the fighters (they are drawn between): not counted */
            if (!hud_top_ring || n - hud_top_ring < 128) hud_top_ring = n + len - 1;
            else {
                if (ring_filled(v, n, len) >= FRONT_MIN) r->front = FRONT_KEEP;
                if (r->front > 0) { r->front--; if (!hud_front && !hud_under) hud_front = n; }
            }
        }
        n += len - 1;
    }
    /* gone: kept for a while (a flash hides the stage, or shows it otherwise, and it comes back as it was), then
       a new scene will begin anew */
    for (int k = 0; k < RING_MAX; k++)
        if (rings[k].base && !rings[k].found) { rings[k].rows = 0; if (++rings[k].lost > RING_KEEP) rings[k].base = 0; }

    /* the stage hidden for a moment: the picture stays wide, with what is over the stage where it was */
    static int hold, last_top;
    bool plain_screen = false;
    if (any) { hold = WIDE_HOLD; last_top = hud_top_ring; flash_first = flash_last = 0; }
    else {
        for (int n = 1; n + BACK_MIN <= MAX_SPRITES && !plain_screen; n++)
            plain_screen = (v[0x8200 + n] & 0x3F) && (v[0x8400 + n] >> 7) == 0 && cols_at(v, n) >= BACK_MIN;
        flash_find(v);
        if (plain_screen) hold = 0;
        if (flash_last && hold > 0) hold = WIDE_HOLD;
        else if (seen_plain && hold > WIDE_BLANK) hold = WIDE_BLANK;
        if (hold > 0) { if (seen_plain || seen_edges) hold--; hud_top_ring = last_top; }
    }
    wf.any = any; wf.held = !any && hold > 0; wf.step = step; wf.moved = moved;
    wf.from = wide_was_live && moved < 256 ? wide_shift : 0;
    stage_cut();
    wide_lay(v, need);
    wide_was_live = any || wf.held;
    return any;
}

/* The end of a stage's part, where the game says how far its camera still goes (ngl_limits_camera): the arcade never showed what
   comes after the last screen, and in Metal Slug 5 the floor or a wall is cut off there in a straight line. It is looked for in
   the wider picture as soon as that place comes into it: where the colours change from one column of dots to the next on
   nearly half of the lines. Then the stage ends there for the wider picture, and it moves sideways. */
#define CUT_SURE 3                               /* pictures */
static int cut_x = -1, cut_seen, cut_stop, cut_right = 512;      /* where that place was in the last picture; pictures with a cut there; the camera's stop; how far the stage is good at the right, 512: no such end is known */
static bool cut_here(int x)
{
    const int w = video_wide_w, at = wide_m - wide_shift + x; int hard = 0;
    if (at < 1 || at > w - 2) return false;
    for (int y = 34; y < SCREEN_H - 14; y++) {
        const uint32_t a = video_wide_fb[y * w + at - 1], b = video_wide_fb[y * w + at];
        hard += abs((int)(a >> 16 & 255) - (int)(b >> 16 & 255)) + abs((int)(a >> 8 & 255) - (int)(b >> 8 & 255)) + abs((int)(a & 255) - (int)(b & 255)) > 60;
    }
    return hard * 20 > (SCREEN_H - 48) * 9;
}
/* once a picture, before it is laid out */
static void stage_cut(void)
{
    int stop, left, x = -1;
    cut_right = 512;
    if (!ngl_limits_camera(&stop, &left) || left < 0 || left > 512) { cut_x = -1; cut_seen = 0; return; }
    for (int k = 0; k < RING_MAX && x < 0; k++) {            /* to the dot: where a column of the stage begins */
        const Ring *r = &rings[k];
        if (r->base && r->found && r->rows && r->n == 32 && !r->periodic) x = floor16(r->scroll + SCREEN_W + left + 8) * 16 - r->scroll;
    }
    if (x < 0 || abs(x - SCREEN_W - left) > 8) x = SCREEN_W + left;
    if (cut_stop != stop) { cut_stop = stop; cut_seen = 0; cut_x = -1; }
    if (cut_seen < CUT_SURE) cut_seen = video_wide_live && cut_x >= SCREEN_W && cut_here(cut_x) ? cut_seen + 1 : 0;
    cut_x = x;
    if (cut_seen >= CUT_SURE) cut_right = x - SCREEN_W;
}

void video_wide_sides(int *left, int *right)
{
    const bool on = video_wide_live && video_wide_margin > 0;
    *left = on && wide_m > wide_shift ? wide_m - wide_shift : 0;
    *right = on && wide_m > -wide_shift ? wide_m + wide_shift : 0;
}

/* where the stage is shown (wide_shift), and every column from which tiles: once a picture, and once more if the pictures with
   the moved camera told more of the stage (side_learn) */
static void wide_lay(const uint16_t *v, int need[2])
{
    const int moved = wf.moved; int left = 512, right = 512, left_s = 512, right_s = 512, end[2] = { 512, 512 };
    memset(wide_rows, 0, sizeof wide_rows);
    memset(wide_src, 0, sizeof wide_src);
    if (wf.any) {
        for (int k = 0; k < RING_MAX; k++) {
            Ring *r = &rings[k];
            if (!r->base || !r->found || !r->rows) continue;
            int l, rr; ring_reach(r, &l, &rr);
            r->reach_l = l; r->reach_r = rr;
            if (r->n != 32 && !r->periodic) continue;         /* (a smaller one moves by itself, see r->own) */
            if (l < left) left = l;
            if (rr < right) right = rr;
            ring_shown(r, &l, &rr);
            ring_stop(r, v, ng->pal[ng->pal_bank], &l, &rr);
            if (l < left_s) left_s = l;
            if (rr < right_s) right_s = rr;
            if (r->end_l < end[0]) end[0] = r->end_l;
            if (r->end_r < end[1]) end[1] = r->end_r;
        }
        int cl, cr;
        stage_cover(v, &cl, &cr);
        if (cl < end[0]) end[0] = cl;
        if (cr < end[1]) end[1] = cr;
        if (cl < left) left = cl;
        if (cl < left_s) left_s = cl;
        if (cr < right) right = cr;
        if (cr < right_s) right_s = cr;
        if (cut_right < right_s) right_s = cut_right;
        if (cut_right < end[1]) end[1] = cut_right;
        /* the wider picture shows screen x from -m + shift to 320 + m + shift: only known stage, as near the
           middle as that allows; it moves back to the middle only while the game scrolls, and with 16 pixels of
           play so that the loading of single columns does not make it go to and fro. The
           outermost columns are only used if there is no other way: the picture glides off them (ring_shown) */
        int low = wide_m - left, high = right - wide_m, s = wf.from;
        if (low > high) s = s < high ? high : s > low ? low : s;        /* too little is known: as it was, if it can be */
        else {
            if (s < low) s = low;
            if (s > high) s = high;
            int ls = wide_m - left_s, hs = right_s - wide_m, go = moved ? moved : 1;
            if (ls < low) ls = low;
            if (hs > high) hs = high;
            if (ls <= hs) {
                low = ls; high = hs;
                if (s < low) s += go < low - s ? go : low - s;
                else if (s > high) s -= go < s - high ? go : s - high;
            }
            if (s > 0) { int fl = low + 16 > 0 ? low + 16 : 0; if (s > fl) s -= moved < s - fl ? moved : s - fl; }
            else if (s < 0) { int ce = high - 16 < 0 ? high - 16 : 0; if (s < ce) s += moved < ce - s ? moved : ce - s; }
        }
        if (s > wide_m + 8) s = wide_m + 8;
        if (s < -wide_m - 8) s = -wide_m - 8;
        wide_shift = s;
        memset(wide_own, 0, sizeof wide_own);
        for (int k = 0; k < RING_MAX; k++) {
            Ring *r = &rings[k];
            r->own = 0;
            if (!r->base || !r->found || !r->rows || r->n == 32 || r->periodic) continue;
            int lo = wide_m + s - r->reach_r, hi = r->reach_l - wide_m + s;       /* from lo to hi it fills the picture */
            int o = lo > hi ? (lo + hi) / 2 : lo > 0 ? lo : hi < 0 ? hi : 0;
            r->own = o > OWN_MAX ? OWN_MAX : o < -OWN_MAX ? -OWN_MAX : o;
            r->reach_l -= r->own; r->reach_r += r->own;
            for (int j = 0; j < r->n; j++) wide_own[r->base + j] = (int8_t)r->own;
        }
        for (int e = 0; e < 2; e++) {
            hole_n0[e] = 0;
            for (int k = 0, worst = 0; k < RING_MAX; k++) {
                const Ring *r = &rings[k];
                if (!r->base || !r->found || !r->rows) continue;
                int lack = e ? wide_m + s - r->reach_r : wide_m - s - r->reach_l;
                if (lack <= worst) continue;
                worst = lack; hole_n0[e] = r->base; hole_n1[e] = r->base + r->n - 1;
                hole_x[e] = e ? SCREEN_W + r->reach_r - 1 : -r->reach_l;
            }
        }
        for (int k = 0; k < RING_MAX; k++) {
            const Ring *r = &rings[k];
            if (!r->base || !r->found || !r->rows) continue;
            int from = -wide_m + s - 16 - r->own;
            for (int j = 0; j < r->n; j++) {
                int n = r->base + j;
                if (v[0x8200 + n] & 0x3F) continue;                    /* the game shows it */
                wide_y[n] = r->y;
                int x = ring_x(j * 16 - r->scroll, from);
                if (x + r->own >= SCREEN_W + wide_m + s) continue;              /* not in the wider picture */
                if (r->n == 32 && !r->periodic && (x >= SCREEN_W + r->end_r || x + 16 <= -r->end_l)) continue;     /* beyond the stage's end */
                const uint16_t *t = r->periodic ? &v[n * 64] : ring_tiles(r, v, floor16(r->scroll + x));
                if (!t) continue;
                bool set = false;                                      /* one the game has only wiped is nothing to see, also where its tile 0 has a dot */
                for (int q = 0; q < 2 * r->rows && q < 64 && !set; q++) set = t[q];
                if (!set) continue;
                wide_rows[n] = (uint8_t)r->rows;
                if (t != &v[n * 64]) wide_src[n] = t;
            }
        }
    } else { if (!wf.held) wide_shift = 0; memset(wide_own, 0, sizeof wide_own); hole_n0[0] = hole_n0[1] = 0; }
    wf.left = left; wf.right = right;
    /* what has to be known at each side: what is shown there; and where the stage does not end there, what would be shown with
       the picture in the middle, or as far from it as the stage's end at the other side asks for */
    for (int e = 0; e < 2; e++) {
        need[e] = wf.any ? wide_m + (e ? wide_shift : -wide_shift) : 0;
        const int all = wide_m + (end[!e] < wide_m ? wide_m - end[!e] : 0), most = all < end[e] ? all : end[e];
        if (wf.any && need[e] < most) need[e] = most;
    }
}

static void wide_rest(void)
{
    const uint16_t *v = wide_looked;
    const bool any = wf.any, held = wf.held;
    fix_v = v;
    hud_frame(v, any || held, wf.step);
    if (any || held) {
        vs_frame(v);
        for (int n = 1; n < MAX_SPRITES; n++) { side_from[n].shown = wide_hud[n] != 0; side_from[n].off = hud_off[n]; }
    } else vs_top = -1;

    back_top = 0;
    if (!any) {
        for (int n = 1; n + BACK_MIN <= MAX_SPRITES && !back_top; n++) {
            if (!(v[0x8200 + n] & 0x3F) || (v[0x8400 + n] >> 7) != 0) continue;
            int len = cols_at(v, n);
            if (len >= BACK_MIN) back_top = n + len - 1;
        }
        back_plain = back_top && back_lines >= SCREEN_H / 2 && back_busy <= (back_plain ? 6 : 4) * back_lines;
        if (back_top) back_figures(v);
    } else back_plain = false;
    back_busy = back_lines = 0;
    sky_find(v);
    fix_plan(v, ng->pal[ng->pal_bank]);
    fix_v = NULL;

    /* the dark between two scenes: what is written on the curtain stays at its place until the next one is there */
    static bool of_stage;
    if (any || held) of_stage = true; else if (cu_rows < CURTAIN_ROWS) of_stage = false;
    wide_dark = !any && !held && !back_top && of_stage && cu_rows >= CURTAIN_ROWS;
    wide_draw = any || held || (back_top && back_plain) || wide_dark;
    open_dots[0] = open_dots[1] = edge_lines[0] = edge_lines[1] = told_lines[0] = told_lines[1] = seam_dots = seam_lines[0] = seam_lines[1] = 0;
}

/* Which picture is shown (video_wide_live): the wider one if it goes on to both sides, else the game's own of 320. It is
   decided with a picture's last line, for this picture. In the middle of a scene a change is a jump, so there it comes only
   after WIDE_WAIT pictures that would all have it otherwise (twice as many the next time); at once when another scene begins:
   the picture was of one colour all over just before, or most of its colours are others than in the picture before. (The
   first pictures of a scene, still dark, may tell the wrong thing: for WIDE_YOUNG pictures three others are enough, once.)
   A picture with nothing at its edges (a text on black) looks the same either way: nothing is changed for it.
   Where it is known that the game shows its opening (video_wide_scene), its own picture is shown all the time. */
#define WIDE_WAIT 45                      /* (three times as many without a stage: there only the colours beside it are at stake) */
#define WIDE_YOUNG 20
static void wide_decide(const uint32_t *fb)
{
    static uint16_t hist[2][512];
    static int at, other, wait = WIDE_WAIT, young;
    static bool anew = true;
    uint16_t *h = hist[at ^= 1]; const uint16_t *was = hist[at ^ 1];
    int n = 0, most = 0, diff = 0;
    memset(h, 0, sizeof hist[0]);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i += 3, n++) { const uint32_t c = fb[i]; h[(c >> 21 & 7) << 6 | (c >> 13 & 7) << 3 | (c >> 5 & 7)]++; }
    for (int k = 0; k < 512; k++) { const int d = h[k] - was[k]; if (h[k] > most) most = h[k]; diff += d < 0 ? -d : d; }
    const bool plain = most * 200 >= n * 199, cut = diff * 10 >= n * 12;
    const int area = wide_m * SCREEN_H;
    int want;                                     /* 1 wider, 0 not, -1 either */
    if (plain) want = -1;
    else if (wf.any || wf.held) want = told_lines[0] < 16 && told_lines[1] < 16 ? -1 : open_dots[0] * 5 <= area * 2 && open_dots[1] * 5 <= area * 2;
    else if (back_top && back_plain) want = seam_dots * 50 <= 2 * SEAM_EDGE * SCREEN_H;
    else want = seam_lines[0] > 10 && seam_lines[1] > 10 ? 0 : -1;
    int why = 0;
    if (young) young--;
    if (!video_wide_scene()) { video_wide_live = false; anew = true; other = young = 0; }
    else if (plain) { anew = true; other = young = 0; }
    else if (want >= 0) {
        if (anew || cut) { why = video_wide_live != want ? anew ? 1 : 2 : 0; video_wide_live = want; anew = false; other = 0; wait = WIDE_WAIT; young = WIDE_YOUNG; }
        else if (want == (int)video_wide_live) other = 0;
        else if (++other >= (young ? 3 : wf.any || wf.held ? wait : 3 * wait)) { why = young ? 4 : 3; video_wide_live = want; other = 0; if (!young && wait < 1000) wait *= 2; young = 0; }
    }
    seen_plain = plain;
    seen_edges = edge_lines[0] > 40 && edge_lines[1] > 40;
    if (!test_asked) { const char *e = getenv("NGL_WIDE_LOG"); test_asked = true; if (e && *e) test_log = fopen(e, "w"); }
    if (test_log) wide_log(want, why);
}

/* ---------- from wide_side.c ---------- */
bool video_wide_picture(const uint16_t *v, bool anew, int need[2])
{
    if (raster_writes) wide_raster = 60; else if (wide_raster) wide_raster--;
    raster_writes = 0;
    wide_v = wide_raster ? NULL : v;
    const bool any = wide_stage(v, need);
    side_need[0] = need[0]; side_need[1] = need[1];
    wide_ready = true;
    if (!any) { nextra[0] = nextra[1] = nhide[0] = nhide[1] = 0; side_na = 0; side_known = false; memset(side_from, 0, sizeof side_from); return false; }
    if (anew) { side_new(v); side_go_on(); }
    return true;
}

/* the pictures of the sides told more of the stage: it is laid out anew */
bool video_wide_again(int need[2])
{
    if (!side_told) return false;
    side_told = false;
    wide_lay(wide_looked, need);
    side_need[0] = need[0]; side_need[1] = need[1];
    return true;
}

void video_wide_finish(void)
{
    side_order();
    wide_rest();
}

void video_wide_none(void)
{
    wide_v = NULL; wide_ready = false; side_known = false; side_na = 0;
    memset(side_from, 0, sizeof side_from);
    if (nextra[0] || nextra[1] || nhide[0] || nhide[1]) { nextra[0] = nextra[1] = nhide[0] = nhide[1] = 0; side_order(); }
}

/* the background of a screen without a stage goes into a list of its own */
static void wide_parse_line(int vpos)
{
    uint16_t *list = wide_list[vpos & 3], *back = back_list[vpos & 3];
    int nact = 0, nback = 0, nhole[2] = { 0, 0 }, y = 0, rows = 0;
    for (int n = 0; n < MAX_SPRITES; n++) {
        for (int i = n ? extra_first[n - 1] : 0; i; ) {                /* beside the screen, drawn after the sprite before */
            const Extra *o = &extra[(i - 1) / EXTRA_MAX][(i - 1) % EXTRA_MAX];
            if ((o->rows > 0x20 || ((vpos - o->y) & 0x1FF) < o->rows * 16) && nact < WIDE_PER_LINE) list[nact++] = (uint16_t)(0x8000 | (i - 1));
            i = o->next;
        }
        if (!n) continue;
        uint16_t scb3 = WV(0x8200 + n);
        if (!(scb3 & 0x40)) { y = 0x200 - (scb3 >> 7); rows = scb3 & 0x3F; if (!rows && wide_rows[n]) { rows = wide_rows[n]; y = 0x200 - wide_y[n]; } }
        if (!rows || !(rows > 0x20 || ((vpos - y) & 0x1FF) < rows * 16)) continue;
        for (int e = 0; e < 2; e++) if (hole_n0[e] && n >= hole_n0[e] && n <= hole_n1[e] && nhole[e] < 32) hole_list[e][vpos & 3][nhole[e]++] = (uint16_t)n;
        if (!wide_hud[n] && n <= back_top) { if (nback < BACK_PER_LINE) back[nback++] = (uint16_t)n; }
        else if (nact < WIDE_PER_LINE && !(sky_last && !flash_last && (n == 1 || n == sky_last))) list[nact++] = (uint16_t)n;
    }
    list[nact] = 0; back[nback] = 0;
    for (int e = 0; e < 2; e++) hole_list[e][vpos & 3][nhole[e]] = 0;
}

/* wide: the wider view's line, in the stage's place (wide_line); the HUD's sprites each at its own */
static void render_list(int vpos, uint16_t *line, const uint16_t *list, int max_list, bool wide);

/* render the list of line vpos into the line buffer (runs at the end of line vpos-1) */
static void render_sprites(int vpos)
{
    render_list(vpos, sprbuf[vpos & 1], act_list[vpos & 3], MAX_PER_LINE, false);
    if (video_wide_margin > 0) {
        render_list(vpos, widebuf[vpos & 1], wide_list[vpos & 3], WIDE_PER_LINE, true);
        render_list(vpos, backbuf[vpos & 1], back_list[vpos & 3], BACK_PER_LINE, true);
        for (int e = 0; e < 2; e++) if (hole_n0[e]) render_list(vpos, holebuf[e][vpos & 1], hole_list[e][vpos & 3], 32, true);
    }
}

/* line vpos of one sprite column with the tiles t (tile number and attribute in turn), as render_list does it */
static void spr_column(uint16_t *line, int vpos, int x, int y, int rows, int zoom_x, int zoom_y, const uint16_t *t, bool anim_off, uint8_t anim,
                       uint32_t crom_tiles, uint32_t crom_mask, const bool *own, uint16_t mark)          /* own, mark: see side_own */
{
    const int sline = (vpos - y) & 0x1FF;
    int zline = sline & 0xFF;
    bool invert = sline & 0x100;
    if (invert) zline ^= 0xFF;
    if (rows > 0x20) {
        const int period = (zoom_y + 1) << 1;
        zline %= period;
        if (zline > zoom_y) { zline = period - 1 - zline; invert = !invert; }
    }
    const uint8_t zy = ng->zoomy[zoom_y << 8 | zline];
    int tile_row = zy >> 4, pix_row = zy & 0xF;
    if (invert) { tile_row ^= 0x1F; pix_row ^= 0xF; }
    const uint16_t attr = t[tile_row * 2 + 1];
    uint32_t tile = t[tile_row * 2] | (uint32_t)(attr & 0xF0) << 12;
    if (!anim_off) {
        if (attr & 0x08) tile = (tile & ~7u) | (anim & 7);
        else if (attr & 0x04) tile = (tile & ~3u) | (anim & 3);
    }
    const uint8_t *td;
    if (ng->sys == SYS_AES) {
        if (tile >= crom_tiles) { tile &= crom_mask; if (tile >= crom_tiles) return; }
        td = &ng->crom[tile * 128];
    } else td = &ng->spr[(tile & 0x7FFF) * 128];
    if (attr & 2) pix_row ^= 0xF;
    const uint8_t *const cap = button_art_on && !own && !(attr & 3) ? button_art_tile(tile, attr >> 8, ng->pal[ng->pal_bank]) : NULL;   /* 0x4000: see button_art.h */
    spr_row(line, x, zoom_x, cap ? cap : td, pix_row, attr & 1, (uint16_t)((attr >> 8) << 4 | (own && own[attr >> 8] ? mark : 0) | (cap ? 0x4000 : 0)));
}

/* Is there a long straight line down the picture where column b goes on beside column a, lines at which the colour changes hard just
   there and not beside it? 0: no. If there is, how little the dots on its two sides have to do with each other: how far apart their
   colours are, in hundredths of how far apart they are with one side moved 12 to 28 lines up or down. 100: nothing (ring_ends). */
static int column_apart(const uint16_t *a, const uint16_t *b, int y, int rows, int zy, const uint16_t *pal)
{
    static const int8_t by[] = { 12, 20, 28 };
    static uint16_t line[512];
    uint32_t left[SCREEN_H], right[SCREEN_H]; bool solid[SCREEN_H];
    const uint32_t tiles = ng->crom_size / 128; uint32_t mask = 1;
    while (mask < tiles) mask <<= 1;
    int hard = 0, run = 0, most = 0, miss = 2, n = 0, m = 0;
    for (int l = 0; l < SCREEN_H; l++) {
        uint32_t c[4];
        memset(line, 0, 32 * sizeof line[0]);
        spr_column(line, FIRST_VIS_LINE + l, 0, y, rows, 15, zy, a, false, ng->anim_counter, tiles, mask - 1, NULL, 0);
        spr_column(line, FIRST_VIS_LINE + l, 16, y, rows, 15, zy, b, false, ng->anim_counter, tiles, mask - 1, NULL, 0);
        for (int i = 0; i < 4; i++) c[i] = line[14 + i] ? color_lut[pal[line[14 + i] & 0xFFF]] : 0;
        left[l] = c[1]; right[l] = c[2]; solid[l] = line[15] && line[16];
        const int d = solid[l] ? colour_apart(c[1], c[2]) : 0;
        if (d >= 60 && d >= 2 * colour_apart(c[0], c[1]) && d >= 2 * colour_apart(c[2], c[3])) { hard++; miss = 0; if (++run > most) most = run; }
        else if (++miss > 1) run = 0;
    }
    int lines = 0;
    for (int l = 0; l < SCREEN_H; l++) lines += solid[l];
    const int share = lines / END_SHARE, least = share < END_FEW ? END_FEW : share < END_LINES ? share : END_LINES;
    if (most < END_RUN || hard < least || hard * END_SHARE < lines) return 0;
    double here = 0, moved = 0;
    for (int l = 0; l < SCREEN_H; l++) {
        if (!solid[l]) continue;
        here += colour_apart(left[l], right[l]); n++;
        for (int k = 0; k < (int)(sizeof by / sizeof by[0]); k++) {
            if (l + by[k] >= SCREEN_H || !solid[l + by[k]]) continue;
            moved += colour_apart(left[l], right[l + by[k]]) + colour_apart(left[l + by[k]], right[l]); m += 2;
        }
    }
    return m && moved > 0 ? (int)(100 * (here / n) / (moved / m)) : 0;
}

/* how far apart the colours of the dots are where column b goes on beside column a, and how light those dots, both on average,
   0 to 765 */
static int column_seam(const uint16_t *a, const uint16_t *b, int y, int rows, int zy, const uint16_t *pal, int *light)
{
    static uint16_t line[512];
    const uint32_t tiles = ng->crom_size / 128; uint32_t mask = 1;
    while (mask < tiles) mask <<= 1;
    int sum = 0, n = 0;
    *light = 0;
    for (int l = FIRST_VIS_LINE + 1; l < FIRST_VIS_LINE + SCREEN_H; l += 3, n++) {
        memset(line, 0, 32 * sizeof line[0]);
        spr_column(line, l, 0, y, rows, 15, zy, a, false, ng->anim_counter, tiles, mask - 1, NULL, 0);
        spr_column(line, l, 16, y, rows, 15, zy, b, false, ng->anim_counter, tiles, mask - 1, NULL, 0);
        const uint16_t p = line[15], q = line[16];
        const uint32_t cp = color_lut[pal[p & 0xFFF]], cq = color_lut[pal[q & 0xFFF]];
        sum += !p != !q ? colour_apart(p ? cp : cq, 0) / 2 : p ? colour_apart(cp, cq) : 0;
        if (p) *light += colour_apart(cp, 0);
    }
    *light /= n;
    return sum / n;
}

static void render_list(int vpos, uint16_t *line, const uint16_t *list, int max_list, bool wide)
{
    memset(line, 0, sizeof sprbuf[0]);

    if (!ng->spr_disable) {
        const uint16_t *look = wide ? wide_v : NULL;       /* (the wider view: the picture as a whole, if it was looked at before) */
        int y = 0, rows = 0, zoom_y = 0xFF, x = 0, zoom_x = 0xF;
        uint8_t anim = ng->anim_counter;
        uint32_t crom_tiles = ng->crom_size / 128, crom_mask = 1;
        while (crom_mask < crom_tiles) crom_mask <<= 1;
        crom_mask--;
        bool anim_off = ng->lspc_mode & 0x08;

        for (int k = 0; k < max_list && list[k]; k++) {
            int n = list[k], ta = 4 * k, tt = 4 * k + 6;
            if (n & 0x8000) {                               /* a column beside the screen */
                const int s = (n & 0x7FFF) / EXTRA_MAX;
                const Extra *o = &extra[s][(n & 0x7FFF) % EXTRA_MAX];
                /* (one that is carried on: in its own picture the game draws all there is itself) */
                const int in = o->x < EDGE_STRIP ? EDGE_STRIP : o->x, out = o->x + 16 > SCREEN_W - EDGE_STRIP ? SCREEN_W - EDGE_STRIP : o->x + 16;
                uint16_t under[16];
                if (o->age && out > in) memcpy(under, &line[in], (size_t)(out - in) * sizeof under[0]);
                spr_column(line, vpos, o->x & 0x1FF, o->y, o->rows, o->zx, o->zy, o->t, anim_off, anim, crom_tiles, crom_mask, o->mine ? NULL : side_own[s], (uint16_t)(0x1000 << s));
                if (o->age && out > in) memcpy(&line[in], under, (size_t)(out - in) * sizeof under[0]);
                continue;
            }
            uint16_t scb2, scb3, scb4;
            if (look) { scb2 = look[0x8000 + n]; scb3 = look[0x8200 + n]; scb4 = look[0x8400 + n]; }
            else {
                scb2 = vram_at((uint16_t)(0x8000 + n), ta); scb3 = vram_at((uint16_t)(0x8200 + n), ta);
                scb4 = vram_at((uint16_t)(0x8400 + n), ta);
            }
            if (scb3 & 0x40) {
                x = (x + zoom_x + 1) & 0x1FF;
                zoom_x = (scb2 >> 8) & 0xF;
            } else {
                y = 0x200 - (scb3 >> 7);
                rows = scb3 & 0x3F;
                if (wide && !rows && wide_rows[n]) { rows = wide_rows[n]; y = 0x200 - wide_y[n]; }
                zoom_y = scb2 & 0xFF;
                x = scb4 >> 7;
                if (wide) x = (x + wide_move(n)) & 0x1FF;
                zoom_x = (scb2 >> 8) & 0xF;
            }
            if (wide && wide_hide[n]) continue;
            if (look) {
                spr_column(line, vpos, x, y, rows, zoom_x, zoom_y, wide_src[n] ? wide_src[n] : &look[n * 64], anim_off, anim, crom_tiles, crom_mask, NULL, 0);
                continue;
            }
            /* the parse decided that the sprite is on this line: the render does not check the size again
               (a size changed in between does not drop it, measured in the simulation) */
            int sline = (vpos - y) & 0x1FF;
            int zline = sline & 0xFF;
            bool invert = sline & 0x100;
            if (rows > 0x20) {
                /* endless height: the pattern repeats mirrored */
                if (invert) zline ^= 0xFF;
                int period = (zoom_y + 1) << 1;
                zline %= period;
                if (zline > zoom_y) { zline = period - 1 - zline; invert = !invert; }
            } else {
                if (invert) zline ^= 0xFF;
            }
            uint8_t zy = ng->zoomy[zoom_y << 8 | zline];
            int tile_row = zy >> 4, pix_row = zy & 0xF;
            if (invert) { tile_row ^= 0x1F; pix_row ^= 0xF; }
            tile_row &= 0x1F;

            uint16_t lo = vram_at((uint16_t)(n * 64 + tile_row * 2), tt);
            uint16_t attr = vram_at((uint16_t)(n * 64 + tile_row * 2 + 1), tt);
            if (wide && wide_src[n]) { lo = wide_src[n][tile_row * 2]; attr = wide_src[n][tile_row * 2 + 1]; }
            uint32_t tile = lo | (uint32_t)(attr & 0xF0) << 12;
            if (!anim_off) {
                if (attr & 0x08) tile = (tile & ~7u) | (anim & 7);
                else if (attr & 0x04) tile = (tile & ~3u) | (anim & 3);
            }
            if (!wide && lspclog_spr && (long)ng->frame == lspclog_frame + lspclog_frames - 1) fprintf(lspclog_spr, "%d %d %d %05x %d %d\n", vpos, k, n, (unsigned)tile, pix_row ^ ((attr & 2) ? 0xF : 0), x);
            const uint8_t *td;
            if (ng->sys == SYS_AES) {     /* cartridge: C-ROM; tile number masked like the address decoding */
                if (tile >= crom_tiles) { tile &= crom_mask; if (tile >= crom_tiles) continue; }
                td = &ng->crom[tile * 128];
            } else {
                tile &= 0x7FFF; /* 4 MiB sprite RAM = 32768 tiles */
                td = &ng->spr[tile * 128];
            }
            if (attr & 2) pix_row ^= 0xF;
            uint16_t pbase = (uint16_t)((attr >> 8) << 4);
            const uint8_t *const cap = button_art_on && !(attr & 3) ? button_art_tile(tile, attr >> 8, ng->pal[ng->pal_bank]) : NULL;
            if (cap) { td = cap; pbase |= 0x4000; }
            spr_row(line, x, zoom_x, td, pix_row, attr & 1, pbase);
        }
    }
}

/* end of line vpos: output it, render line vpos+1, parse line vpos+2 */
void video_line_end(int vpos, uint32_t *framebuf)
{
    if (vpos >= FIRST_VIS_LINE && vpos < FIRST_VIS_LINE + SCREEN_H)
        video_render_line(vpos, &framebuf[(vpos - FIRST_VIS_LINE) * SCREEN_W]);
    if (vpos == FIRST_VIS_LINE + SCREEN_H - 1) { if (video_wide_margin > 0) wide_decide(framebuf); else video_wide_live = false; }
    int r = (vpos + 1) % LINES_PER_FRAME, p = (vpos + 2) % LINES_PER_FRAME;
    if (r >= FIRST_VIS_LINE && r < FIRST_VIS_LINE + SCREEN_H) render_sprites(r);
    if (p >= FIRST_VIS_LINE && p < FIRST_VIS_LINE + SCREEN_H) {
        parse_line(p);
        if (video_wide_margin > 0) {
            if (p == FIRST_VIS_LINE && !wide_ready) { int need[2]; wide_v = NULL; wide_stage(ng->vram, need); wide_rest(); }
            if (p == FIRST_VIS_LINE) wide_ready = false;
            wide_parse_line(p);
        }
    }
}

uint32_t video_wide_fb[VIDEO_WIDE_MAX * SCREEN_H];
int video_wide_margin = 0;
bool video_wide_always = false;
static bool fix_tile_plain(const uint8_t *td)
{
    int c = fix_pixel(td, 0, 0);
    if (!c) return false;
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) if (fix_pixel(td, x, y) != c) return false;
    return true;
}

/* not empty, and the same again every two pixels across (plain, or hatched): a piece of a bar, which can be put
   side by side with itself to make the bar longer */
static bool fix_tile_bar(const uint8_t *td)
{
    bool any = false;
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            int c = fix_pixel(td, x, y);
            if (c) any = true;
            if (x < 6 && fix_pixel(td, x + 2, y) != c) return false;
        }
    return any;
}

/* one column of a FIX tile: its 8 dots */
static inline uint32_t fix_tile_col(const uint8_t *td, int x)
{
    uint32_t c = 0;
    for (int y = 0; y < 8; y++) c = c << 4 | (uint32_t)fix_pixel(td, x, y);
    return c;
}
/* 2 a piece of a bar, 1 two different ones side by side (how full it is), 0 something else, -1 a column of it is empty: a
   letter, the bar's end */
static int fix_tile_kind(const uint8_t *td)
{
    uint32_t c[8]; int other = 0;
    for (int x = 0; x < 8; x++) if (!(c[x] = fix_tile_col(td, x))) return -1;
    for (int x = 0; x < 6; x++) other += c[x] != c[x + 2];
    return !other ? 2 : other <= 2;
}

/* the same frame above and below: at least two of the 8 lines are plain and alike in both tiles */
static bool fix_same_frame(const uint8_t *a, const uint8_t *b)
{
    int same = 0;
    for (int y = 0; y < 8; y++) {
        const int c = fix_pixel(a, 0, y); int x = 0;
        while (c && x < 8 && fix_pixel(a, x, y) == c && fix_pixel(b, x, y) == c) x++;
        same += x == 8;
    }
    return same >= 2;
}

/* the FIX tile of map entry e in column col, row row. Cartridge with S data > 128 KiB: row/column banks (MAME
   neogeo_spr.cpp, BSD-3), gbank from fix_banks() */
static inline const uint8_t *fix_tile(int col, int row, uint16_t e, bool banked, const int *gbank, uint32_t fmask)
{
    uint32_t code = e & 0xFFF;
    if (banked) {
        if (cart_fix_banktype == 1) code += 0x1000 * (gbank[(row - 2) & 31] ^ 3);
        else if (cart_fix_banktype == 3) code += 0x3000;   /* no banking: the default bank */
        else code += 0x1000 * (((FV(0x7500 + ((row - 1) & 31) + 32 * (col / 6)) >> (5 - (col % 6)) * 2) & 3) ^ 3);
    }
    const uint8_t *bf = hle_board_fix();   /* the BIOS's FIX ROM (its US screen) */
    return bf ? &bf[((e & 0xFFF) * 32) & 0x1FFFF] : &ng->fix[(code * 32) & fmask];
}

/* cartridge with S data > 128 KiB: row/column banks (see fix_tile) */
static void fix_params(bool *banked, int *gbank, uint32_t *fmask)
{
    *banked = ng->sys == SYS_AES && ng->fix_size > 0x20000 && cart_fix_banktype;
    memset(gbank, 0, 34 * sizeof gbank[0]);
    if (*banked && cart_fix_banktype == 1) {
        int bank = 0, k = 0, y = 0;
        while (y < 32) {
            if (FV(0x7500 + k) == 0x0200 && (FV(0x7580 + k) & 0xff00) == 0xff00) {
                bank = FV(0x7580 + k) & 3;
                gbank[y++] = bank;
            }
            gbank[y++] = bank;
            k += 2;
        }
    }
    *fmask = (ng->sys == SYS_AES && ng->fix_size ? ng->fix_size : 0x20000) - 1;
}

/* the columns of a FIX row that show something, as bits */
static uint64_t fix_row_bits(int row, bool banked, const int *gbank, uint32_t fmask)
{
    static const uint8_t none[32];
    uint64_t bits = 0;
    if (row < 0 || row > 31) return 0;
    for (int col = 0; col < 40; col++)
        if (memcmp(fix_tile(col, row, FV(0x7000 + col * 32 + row), banked, gbank, fmask), none, 32)) bits |= 1ull << col;
    return bits;
}

/* its pieces: columns side by side, a gap of one column (a space in a text) not parting them. First and last column
   of each; returns how many */
static int fix_runs(uint64_t bits, int run[][2])
{
    int n = 0;
    for (int c = 0; c < 40; c++) {
        if (!(bits >> c & 1)) continue;
        int t = c;
        for (;;) {
            if (t + 1 < 40 && (bits >> (t + 1) & 1)) t += 1;
            else if (t + 2 < 40 && (bits >> (t + 2) & 1)) t += 2;
            else break;
        }
        run[n][0] = c; run[n][1] = t; n++;
        c = t;
    }
    return n;
}

/* Where the pieces of the FIX layer belong in the wider view (fix_plan; see "the HUD in the wider view"). A piece is what
   hangs together: cells side by side, over each other, or with one empty column between them (a space in a text).
     - a piece left of the middle goes with the left edge if it lies at that edge (begins within HUD_EDGE pixels of it), or
       if something that does lies in the same rows (Metal Slug: the box with the ammunition beside the score, however long
       the score is). One right of the middle likewise. Any other piece stays in the middle, at its distance from what is
       beside it (the fighters' names around the VS of a round's opening);
     - a piece across the middle that reaches towards an edge (a life bar running into the timer, Metal Slug's box touching
       the timer) is parted: its middle stays, its ends go with the edges. Only at a column where that tears nothing in any
       of its rows: between two colours, or in a bar, which is filled up with its own tile side by side (the tile where the
       bar's filling ends stays with the middle, so the bar still shows what it showed). There is none: it stays whole, in
       the middle;
     - rows that are blank from an edge on (one plain colour: the game covers the screen with those between two scenes) stay
       as they are, and the colour goes on to the wider picture's edge.
   The first and last 8 pixels covered with a plain dark tile (games made for 304 columns): the wider view shows the stage
   under it. */
/* the FIX row in the screen's upper part with a bar through the middle that reaches towards the edges (the life bars),
   -1: none. A row filled from edge to edge is none: the game blanks the screen with those. */
static int fix_bar_row(void)
{
    if (ng->fix_disable) return -1;
    bool banked; int gbank[34]; uint32_t fmask;
    fix_params(&banked, gbank, &fmask);
    for (int row = 2; row <= 8; row++) {
        int run[20][2], n = fix_runs(fix_row_bits(row, banked, gbank, fmask) & ~(1ull | 1ull << 39), run);
        for (int i = 0; i < n; i++)
            if (run[i][0] < 8 && run[i][1] > 31 && !(run[i][0] <= 1 && run[i][1] >= 38)) return row;
    }
    return -1;
}

/* The pair of names (a round's opening: one fighter's name, an emblem, the other's name, and a logo beside them).
 * The game sets the three to the left of the logo; on the wider screen the logo goes to the edge like the rest of
 * the HUD, and the names with their emblem into the very middle. Found by its shape: two FIX rows or more that
 * hold just two pieces, one left of the middle and one beginning at it, neither at an edge, with a gap between
 * them, and a sprite chain at full size lying in that gap (the emblem). Rows right over and under them that hold
 * only one of the names (one is written in two lines, the other in one) are of the pair too. Then
 *   - the names and the emblem move sideways until the gap's middle is the screen's (vs_move; never further than
 *     the pieces of the edges move, so nothing comes nearer to anything than the game had it), the left name
 *     VS_NUDGE pixels more: the emblem's letters do not sit in the middle of their own picture, and so both
 *     names end up as near to them;
 *   - the chains drawn next to the emblem in the sprites' order that lie in the same rows (a fighter does not:
 *     he stands far higher) go with the edge of their side. */
#define VS_NUDGE 2
#define VS_KEYS 8
#define VS_GLIDE 12
static int vs_glide;                       /* the first pair of all, not known before its names are there: it slides to
                                              its place in VS_GLIDE frames */
static int vs_top = -1, vs_bot, vs_move;   /* FIX rows of the pair (vs_top < 0: none), and how far it moves */
/* the last pair seen: where its gap was, its lines, and the pieces beside it by place and size. The game shows the
   logo and lets the emblem grow before it writes the names; with these they are at their places from the start
   the next time, and do not jump there when the names come. */
static int vs_mem_gap, vs_mem_y0, vs_mem_y1, vs_nkeys;
static uint32_t vs_key[VS_KEYS];
static uint8_t vs_key_g[VS_KEYS];
typedef struct { short n, k, x0, w; uint32_t key; bool in, mid; } VsChain;
/* chain c: g 4 in the middle, 7 or 8 what lies beside the pair, by how far its edge of the screen is off */
static void vs_place(const VsChain *c, uint8_t g)
{
    const int n = c->n, to = g == 7 ? -hud_e : g == 8 ? hud_e : 0;
    int o = side_from[n].shown ? side_from[n].off : side_from[n].known && vs_glide < VS_GLIDE ? -wide_shift : to;
    o = to > o + HUD_GLIDE ? o + HUD_GLIDE : to < o - HUD_GLIDE ? o - HUD_GLIDE : to;
    for (int j = 0; j < c->k; j++) { wide_hud[n + j] = g; hud_off[n + j] = (short)o; }
}

static void vs_frame(const uint16_t *v)
{
    vs_top = -1; vs_move = 0;
    if (hud_e <= 0 || ng->fix_disable) return;
    bool banked; int gbank[34]; uint32_t fmask;
    fix_params(&banked, gbank, &fmask);
    int top = -1, bot = -1, at = 0, bs = 40;
    for (int row = 2; row < 30; row++) {
        int run[20][2], n = fix_runs(fix_row_bits(row, banked, gbank, fmask) & ~(1ull | 1ull << 39), run);
        bool pair = n == 2 && run[0][1] < 20 && run[0][0] * 8 > HUD_EDGE && run[1][0] >= 18 && run[1][0] <= 21
                    && run[1][1] * 8 + 8 < SCREEN_W - HUD_EDGE && run[1][0] - run[0][1] >= 3;
        if (pair) {
            if (top < 0) top = row;
            bot = row;
            if (run[0][1] > at) at = run[0][1];
            if (run[1][0] < bs) bs = run[1][0];
        } else if (top >= 0) break;
    }
    bool pair = top >= 0 && bot > top;
    for (int dir = -1; pair && dir <= 1; dir += 2)
        for (int row = dir < 0 ? top - 1 : bot + 1, i = 0; i < 3 && row >= 2 && row < 30; row += dir, i++) {
            int run[20][2], n = fix_runs(fix_row_bits(row, banked, gbank, fmask) & ~(1ull | 1ull << 39), run);
            if (n != 1) break;
            bool l = run[0][1] <= at && run[0][1] >= at - 8 && run[0][0] * 8 > HUD_EDGE;
            bool r = run[0][0] >= bs && run[0][0] <= bs + 2 && run[0][1] * 8 + 8 < SCREEN_W - HUD_EDGE;
            if (!l && !r) break;
            if (dir < 0) top = row; else bot = row;
        }
    if (!pair && !vs_nkeys) return;
    int gap = pair ? ((at + 1) * 8 + bs * 8) / 2 : vs_mem_gap;
    int y0 = pair ? top * 8 : vs_mem_y0, y1 = pair ? bot * 8 + 8 : vs_mem_y1;   /* lines as the sprites count them */

    static VsChain ch[MAX_SPRITES];
    int nc = 0, em = -1;
    for (int n = 1; n < MAX_SPRITES; ) {
        uint16_t s3 = v[0x8200 + n], s2 = v[0x8000 + n];
        int k = 1, w = ((s2 >> 8) & 0xF) + 1, rows = s3 & 0x3F;
        while (n + k < MAX_SPRITES && (v[0x8200 + n + k] & 0x40)) { w += ((v[0x8000 + n + k] >> 8) & 0xF) + 1; k++; }
        if (!(s3 & 0x40) && rows && !wide_of_ring[n] && n > hud_top_ring) {
            int x = v[0x8400 + n] >> 7, ty = (0x200 - (s3 >> 7)) & 0x1FF, h = rows * 16;
            VsChain *c = &ch[nc++];
            c->n = (short)n; c->k = (short)k; c->x0 = (short)(x >= 0x1C0 ? x - 0x200 : x); c->w = (short)w;
            c->key = (uint32_t)x | (uint32_t)(s3 >> 7) << 9 | (uint32_t)rows << 18 | (uint32_t)(k > 63 ? 63 : k) << 24;
            bool band = rows <= 0x20 && ty < y1 && ty + h > y0 && ty >= y0 - 56 && ty + h <= y1 + 32;
            int off = 2 * c->x0 + w - 2 * gap;
            c->in = band && (s2 & 0xFF) == 0xFF;
            c->mid = band && w <= 96 && off >= -16 && off <= 16;        /* the emblem, at any size */
            if (c->in && c->mid && w >= 32) em = nc - 1;
        }
        n += k;
    }
    int move = SCREEN_W / 2 - gap;
    if (move > hud_e) move = hud_e;
    if (move < -hud_e) move = -hud_e;

    if (pair) {
        if (em < 0) return;
        if (vs_glide < VS_GLIDE) vs_glide++;
        vs_top = top; vs_bot = bot; vs_move = move * vs_glide / VS_GLIDE;
        uint32_t key[VS_KEYS]; uint8_t key_g[VS_KEYS]; int nkeys = 0;
        int ex0 = ch[em].x0, ex1 = ex0 + ch[em].w;
        for (int dir = -1; dir <= 1; dir += 2)
            for (int i = em + (dir > 0); i >= 0 && i < nc && ch[i].in; i += dir) {
                uint8_t g = ch[i].x0 >= ex1 - 8 ? 8 : ch[i].x0 + ch[i].w <= ex0 + 8 ? 7 : 4;
                vs_place(&ch[i], g);
                if (g != 4 && nkeys < VS_KEYS) { key[nkeys] = ch[i].key; key_g[nkeys++] = g; }
            }
        /* remembered: the fullest set of pieces seen at this place (the pieces go one by one when the pair leaves) */
        if (gap != vs_mem_gap || nkeys >= vs_nkeys) {
            memcpy(vs_key, key, sizeof key); memcpy(vs_key_g, key_g, sizeof key_g);
            vs_nkeys = nkeys; vs_mem_gap = gap; vs_mem_y0 = y0; vs_mem_y1 = y1;
        }
        return;
    }

    /* no names (yet): the pieces of the last pair, if two of them or more are there again */
    int first = -1, last = -1, hits = 0;
    for (int i = 0; i < nc; i++)
        for (int q = 0; q < vs_nkeys; q++)
            if (ch[i].key == vs_key[q]) { if (first < 0) first = i; last = i; hits++; break; }
    if (hits < (vs_nkeys < 2 ? vs_nkeys : 2)) return;
    vs_move = move * vs_glide / VS_GLIDE;
    /* with them all chains drawn next to them that lie in the pair's rows (a piece that still changes, the emblem
       while it grows), each by where it lies around the emblem's place */
    while (first > 0 && (ch[first - 1].in || ch[first - 1].mid)) first--;
    while (last + 1 < nc && (ch[last + 1].in || ch[last + 1].mid)) last++;
    for (int i = first; i <= last; i++) {
        if (!ch[i].in && !ch[i].mid) continue;
        vs_place(&ch[i], ch[i].mid ? 4 : ch[i].x0 >= gap + 24 ? 8 : ch[i].x0 + ch[i].w <= gap - 24 ? 7 : 4);
    }
}

/* The plan of the whole FIX layer for this frame (see "Where the pieces of the FIX layer belong"). v: the map */
/* a cell; lab: the piece it belongs to, rest: see fix_rest; and as they were in the last picture */
static struct { const uint8_t *td; uint8_t pal, on; short lab; bool rest; } fc[32][40], fc_last[32][40];
static int fix_cell_plain(int row, int col, const uint16_t *pal)                  /* its one colour, -1: more than one */
{
    const uint8_t *td = fc[row][col].td;
    return fix_tile_plain(td) ? (int)(color_lut[pal[fc[row][col].pal << 4 | fix_pixel(td, 0, 0)]] & 0xFFFFFF) : -1;
}
/* what it costs to part piece b left of column c: FIX_TEAR or more is a tear */
#define FIX_TEAR 10
static int fix_cut_cost(int b, int r0, int r1, int c)
{
    int cost = 0;
    for (int r = r0; r <= r1; r++) {
        const bool l = fc[r][c - 1].lab == b, q = fc[r][c].lab == b;
        if (l && q) {
            if (fc[r][c - 1].pal != fc[r][c].pal) cost += fix_tile_kind(fc[r][c - 1].td) < 0 && fix_tile_kind(fc[r][c].td) < 0;    /* (0: a bar begins there) */
            else if (fc[r][c - 1].td == fc[r][c].td) cost += fix_tile_bar(fc[r][c].td) ? 0 : 2;
            else cost += fix_tile_bar(fc[r][c - 1].td) || fix_tile_bar(fc[r][c].td) ? 1 : FIX_TEAR;
        } else if ((q && c >= 2 && fc[r][c - 2].lab == b && fc[r][c - 2].pal == fc[r][c].pal)
                   || (l && c < 39 && fc[r][c + 1].lab == b && fc[r][c + 1].pal == fc[r][c - 1].pal)) cost += FIX_TEAR;   /* a space in a text */
    }
    return cost;
}

/* A name is at an edge because of the life bar beside it, but a game may write it a frame before the bar (when a round begins, after a
   flash). So a piece without anything beside it goes where one that began or ended at the same column stood not long ago, and
   one of which nothing is known yet is shown a frame later: by then what it belongs to is there */
#define FIX_KEEP 3600
static uint32_t fix_seen[4][32][40][2];           /* by group 1-3, row and column: when a run of cells last [0] began, [1] ended there */
static bool fix_was(int g, int r, int c, int end, uint32_t keep) { const uint32_t t = fix_seen[g][r][c][end]; return t && hud_now - t <= keep; }
/* are at least half of the cells of piece i in runs that were there? g 2: or in one that was near there just now (a text that moves) */
static bool fix_known(int i, int s, int t, int r0, int r1, int g)
{
    int all = 0, known = 0;
    for (int r = r0; r <= r1; r++)
        for (int c = s, b; c <= t; c++) {
            if (fc[r][c].lab != i) continue;
            int n = 0, last = b = c;
            for (; c <= t && c <= last + 2; c++) if (fc[r][c].lab == i) { last = c; n++; }
            c = last;
            bool was = fix_was(g, r, b, 0, FIX_KEEP) || fix_was(g, r, last, 1, FIX_KEEP);
            for (int y = r - 2; g == 2 && y <= r + 2 && !was; y++)
                for (int x = -4; x <= 4 && y >= 2 && y < 30 && !was; x++)
                    was = (b + x >= 0 && b + x < 40 && fix_was(g, y, b + x, 0, 2)) || (last + x >= 0 && last + x < 40 && fix_was(g, y, last + x, 1, 2));
            all += n; if (was) known += n;
        }
    return 2 * known >= all;
}
/* does a run of piece i begin where one of the left edge did (g 1), or end where one of the right edge did (g 3)? */
static bool fix_begins(int i, int s, int t, int r0, int r1, int g)
{
    for (int r = r0; r <= r1; r++) {
        int c = g == 1 ? s : t;
        while (c >= s && c <= t && fc[r][c].lab != i) c += g == 1 ? 1 : -1;
        if (c >= s && c <= t && (g == 1 ? c < 20 : c >= 20) && fix_was(g, r, c, g == 3, FIX_KEEP)) return true;
    }
    return false;
}
/* When a game wipes its screen away, its display goes bit by bit, and what is left of a piece would belong somewhere else: the end of the
   box at the left edge to the clock, a half of the clock to the right. It stays where the whole stood. Is piece i such a rest: every
   cell of it as in the last picture, and beside it something gone, now or before? */
static bool fix_rest(int i, int s, int t, int r0, int r1)
{
    bool gone = false;
    for (int r = r0; r <= r1; r++)
        for (int c = s; c <= t; c++) {
            if (fc[r][c].lab != i) continue;
            const int g = fx_last_grp[r][c];
            if (fc_last[r][c].on != 1 || fc_last[r][c].lab < 0 || fc_last[r][c].td != fc[r][c].td || fc_last[r][c].pal != fc[r][c].pal) return false;
            if (g < 1 || g > 3 || fx_last_off[r][c]) return false;
            for (int k = 0; k < 2; k++) if (fx_last_bar[r][k].x1 > c * 8 && fx_last_bar[r][k].x0 < c * 8 + 8) return false;
            if (fc_last[r][c].rest) gone = true;
            for (int x = c - 2; x <= c + 2 && !gone; x++) gone = x >= 0 && x < 40 && fc_last[r][x].on == 1 && !fc[r][x].on;
            for (int y = r - 1; y <= r + 1 && !gone; y += 2) gone = fc_last[y][c].on == 1 && !fc[y][c].on;
        }
    return gone;
}
static void fix_note(void)
{
    for (int r = 2; r < 30; r++)
        for (int c = 0; c < 40; c++) {
            const int g = fc[r][c].on == 1 && !fc[r][c].rest ? fx_grp[r][c] & 7 : 0;
            if (!g || g > 4) continue;
            int last = c; const int b = c;
            for (; c < 40 && c <= last + 2; c++) if (fc[r][c].on == 1) { if (fx_grp[r][c] != g) break; last = c; }
            c = last;
            /* (not shown, as it is new: next time it is known) */
            fix_seen[g == 4 ? 2 : g][r][b][0] = fix_seen[g == 4 ? 2 : g][r][last][1] = hud_now;
        }
}

static bool fix_alike(int r, int c, int r2, int c2)
{
    return fc[r][c].on ? fc[r2][c2].on && fc[r][c].td == fc[r2][c2].td && fc[r][c].pal == fc[r2][c2].pal : !fc[r2][c2].on;
}
static void fix_curtain(const uint16_t *pal)
{
    memset(cu_row, 0, sizeof cu_row);
    int most[40], sure = 0, shows = 0;
    for (int c = 0; c < 40; c++) {
        int n = 0;
        most[c] = 2;
        for (int r = 2; r < 30; r++) { if (!n) { most[c] = r; n = 1; } else n += fix_alike(r, c, most[c], c) ? 1 : -1; }
        n = 0;
        for (int r = 2; r < 30; r++) n += fix_alike(r, c, most[c], c);
        if (n >= 20 && c && c < 39) { sure++; shows += fc[most[c]][c].on != 0; }
        cu_col[c] = (FixCell){ fc[most[c]][c].td, fc[most[c]][c].pal };
    }
    const bool cols = sure >= 30 && shows >= CURTAIN;
    /* (the outermost 8 dots many games keep black themselves) */
    int at_edge[2] = { fix_cell_plain(most[0], 0, pal), fix_cell_plain(most[39], 39, pal) };
    cu_from = fc[most[0]][0].on && at_edge[0] >= 0 && !(at_edge[0] & 0xF0F0F0) ? 1 : 0;
    cu_to = fc[most[39]][39].on && at_edge[1] >= 0 && !(at_edge[1] & 0xF0F0F0) ? 38 : 39;
    for (int r = 2; r < 30; r++) {
        int n = 0, m = 1;
        if (cols) for (int c = 1; c < 39; c++) n += fix_alike(r, c, most[c], c);
        if (n >= 19) {
            cu_row[r] = 1;
            for (int c = 0; c < 40; c++) if (!c || c == 39 || fix_alike(r, c, most[c], c)) { fx_grp[r][c] = 0; if (fc[r][c].on) fc[r][c].on = 2; }
            continue;
        }
        for (int c = 1; c < 39; c++) { if (!n) { m = c; n = 1; } else n += fix_alike(r, c, r, m) ? 1 : -1; }
        n = 0;
        for (int c = 1; c < 39; c++) n += fix_alike(r, c, r, m);
        if (!fc[r][m].on) continue;
        /* (a plain row goes on by itself, see fx_fill; with a text on it, which goes to its own place, it is one of these) */
        if (fix_tile_plain(fc[r][m].td) ? n < 20 || n == 38 || !fix_alike(r, 1, r, m) || !fix_alike(r, 38, r, m) : n < 36) continue;
        cu_row[r] = 2; cu_cell[r] = (FixCell){ fc[r][m].td, fc[r][m].pal };
        for (int c = 0; c < 40; c++) if (!c || c == 39 || fix_alike(r, c, r, m)) { fx_grp[r][c] = 0; if (c != m) fc[r][c].on = fc[r][c].on ? 2 : 0; }
        fc[r][m].on = 2;
    }
}

/* piece i is parted in row r, at column c or up to two columns further out (right 0: at the left of the clock, going left). Is it a
   bar there, the whole bar becomes longer; returns the column from which on the next piece goes elsewhere, -1: no bar */
static int fix_stretch(int r, int i, int c, int right)
{
    const int out = right ? 1 : -1, lim = c + 3 * out;
    while (c != lim && c >= 0 && c < 40 && fc[r][c].lab == i && !fix_tile_bar(fc[r][c].td)) c += out;
    if (c == lim || c < 0 || c >= 40 || fc[r][c].lab != i) return -1;
    int a = c, z = c;
    for (int d = -1; d < 2; d += 2) {
        int last = c, other = 0;
        for (int k = c + d; k >= (right ? 20 : 0) && k <= (right ? 39 : 19) && fc[r][k].lab == i; k += d) {
            const int kind = fix_tile_kind(fc[r][k].td);
            /* (part of it may have another palette for a while: where a text stands beside it) */
            if (kind < 0 || (kind < 2 && fc[r][k].pal != fc[r][c].pal && !fix_same_frame(fc[r][k].td, fc[r][k - d].td))) break;
            if (kind == 2) other = 0; else if (++other > 3) break;
            if (kind) last = k;
        }
        if (d < 0) a = last; else z = last;
    }
    if (hud_e > 0) {
        FixBar *b = &fx_bar[r][right];
        const int len = (z + 1 - a) * 8;
        uint64_t col[SCREEN_W];
        for (int x = 0; x < len; x++) col[x] = (uint64_t)fc[r][a + (x >> 3)].pal << 32 | fix_tile_col(fc[r][a + (x >> 3)].td, x & 7);
        b->x0 = (short)(a * 8); b->x1 = (short)(b->x0 + len); b->n = (short)(len + hud_e);
        /* its parts (full, just lost, empty), each plain or hatched, keep their share; the hatching stays where it is while they change */
        for (int p = 0, q, to = 0; p < len; p = q) {
            q = p + 1;
            if (q < len && (col[q] == col[p] || (q + 1 < len && col[q + 1] == col[p]))) for (q++; q < len && col[q] == col[q - 2]; q++) {}
            for (const int end = (q * b->n + len / 2) / len; to < end; to++) b->src[to] = (uint16_t)(p + (q - p > 1 ? (p ^ to) & 1 : 0));
        }
    }
    return right ? a : z + 1;
}

static void fix_plan(const uint16_t *v, const uint16_t *pal)
{
    typedef struct { uint8_t s, t, r0, r1; uint32_t rows; } Block;
    static Block bl[1280]; static uint16_t stack[1280];
    static const uint8_t none[32];
    memcpy(fx_last_grp, fx_grp, sizeof fx_grp); memcpy(fx_last_off, fx_off, sizeof fx_off); memcpy(fc_last, fc, sizeof fc);
    for (int r = 0; r < 32; r++) for (int k = 0; k < 2; k++) {
        if (fx_bar[r][k].x1) fx_last_bar[r][k] = fx_bar[r][k]; else fx_last_bar[r][k].x1 = 0;
        fx_bar[r][k].x1 = 0;
    }
    memset(fx_grp, 0, sizeof fx_grp); memset(fx_off, 0, sizeof fx_off); memset(fx_empty, 0, sizeof fx_empty);
    memset(fx_cut, 0xFF, sizeof fx_cut); memset(fx_fill, 0, sizeof fx_fill); memset(cu_row, 0, sizeof cu_row);
    if (ng->fix_disable) return;
    bool banked; int gbank[34]; uint32_t fmask;
    fix_params(&banked, gbank, &fmask);
    for (int row = 2; row < 30; row++)
        for (int col = 0; col < 40; col++) {
            const uint16_t e = v[0x7000 + col * 32 + row];
            fc[row][col].td = fix_tile(col, row, e, banked, gbank, fmask);
            fc[row][col].pal = (uint8_t)(e >> 12); fc[row][col].lab = -1; fc[row][col].rest = false;
            fc[row][col].on = memcmp(fc[row][col].td, none, 32) != 0;
            if (fc[row][col].on) fx_grp[row][col] = 2;
        }
    fix_curtain(pal);
    cu_rows = 0;
    for (int row = 2; row < 30; row++) cu_rows += cu_row[row] != 0;
    for (int row = 2; row < 30; row++) {
        fx_empty[row] = !cu_row[row];
        for (int col = 1; col < 39 && fx_empty[row]; col++) fx_empty[row] = !fc[row][col].on;
    }
    for (int row = 2; row < 30; row++)
        for (int side = 0; side < 2; side++) {
            const int col = side ? 39 : 0, in = side ? -1 : 1;
            if (!fc[row][col].on || cu_row[row]) continue;
            const int a = fix_cell_plain(row, col, pal), b = a < 0 || !fc[row][col + in].on ? -1 : fix_cell_plain(row, col + in, pal);
            if (a < 0) continue;
            if (a == b) {
                fx_fill[row][side] = (uint16_t)(0x8000 | fc[row][col].pal << 4 | fix_pixel(fc[row][col].td, 0, 0));
                for (int c = col; c >= 0 && c < 40 && fc[row][c].on; c += in) fc[row][c].on = 2;
            } else if (!(a & 0xF0F0F0)) { fx_grp[row][col] = 4; fc[row][col].on = 0; }
        }

    if (back_top) {
        /* a screen without a stage: only a row's two pieces at its two edges go to the edges */
        for (int row = 2; row < 30; row++) {
            uint64_t bits = 0; int run[20][2], le = -1, re = -1;
            for (int c = 0; c < 40; c++) bits |= (uint64_t)(fc[row][c].on == 1) << c;
            const int n = fix_runs(bits, run);
            for (int i = 0; i < n; i++) {
                if (run[i][1] < 20 && run[i][0] * 8 <= HUD_EDGE) le = i;
                if (run[i][0] >= 20 && run[i][1] * 8 + 8 >= SCREEN_W - HUD_EDGE) re = i;
            }
            if (le < 0 || re < 0) continue;
            for (int c = run[le][0]; c <= run[le][1]; c++) if (fc[row][c].on) fx_grp[row][c] = 1;
            for (int c = run[re][0]; c <= run[re][1]; c++) if (fc[row][c].on) fx_grp[row][c] = 3;
        }
        return;
    }

    /* the pieces */
    int nb = 0;
    for (int r = 2; r < 30; r++)
        for (int c = 0; c < 40; c++) {
            if (fc[r][c].on != 1 || fc[r][c].lab >= 0) continue;
            Block *b = &bl[nb]; int sp = 0;
            *b = (Block){ (uint8_t)c, (uint8_t)c, (uint8_t)r, (uint8_t)r, 0 };
            fc[r][c].lab = (short)nb; stack[sp++] = (uint16_t)(r << 6 | c);
            while (sp) {
                const int q = stack[--sp], y = q >> 6, x = q & 63;
                if (x < b->s) b->s = (uint8_t)x;
                if (x > b->t) b->t = (uint8_t)x;
                if (y < b->r0) b->r0 = (uint8_t)y;
                if (y > b->r1) b->r1 = (uint8_t)y;
                b->rows |= 1u << y;
                const int to[6][2] = { { y, x - 1 }, { y, x + 1 }, { y, x - 2 }, { y, x + 2 }, { y - 1, x }, { y + 1, x } };
                for (int k = 0; k < 6; k++) {
                    const int ny = to[k][0], nx = to[k][1];
                    if (ny < 2 || ny > 29 || nx < 0 || nx > 39 || fc[ny][nx].on != 1 || fc[ny][nx].lab >= 0) continue;
                    fc[ny][nx].lab = (short)nb; stack[sp++] = (uint16_t)(ny << 6 | nx);
                }
            }
            nb++;
        }

    /* the rows with something at the left edge, at the right edge; then each piece */
    uint32_t edge[2] = { 0, 0 };
    for (int i = 0; i < nb; i++) {
        if (bl[i].s * 8 <= HUD_EDGE) edge[0] |= bl[i].rows;
        if (bl[i].t * 8 + 8 >= SCREEN_W - HUD_EDGE) edge[1] |= bl[i].rows;
    }
    for (int i = 0; i < nb; i++) {
        const Block *b = &bl[i];
        int from = 0, to = 40;                          /* columns before `from` go left, from `to` on right */
        bool late = false;
        if (fix_rest(i, b->s, b->t, b->r0, b->r1)) {
            for (int r = b->r0; r <= b->r1; r++)
                for (int c = b->s; c <= b->t; c++) if (fc[r][c].lab == i) { fx_grp[r][c] = fx_last_grp[r][c]; fc[r][c].rest = true; }
            continue;
        }
        if (b->t < 20 || b->s >= 20) {
            const int right = b->s >= 20;
            if (b->rows & edge[right] || fix_known(i, b->s, b->t, b->r0, b->r1, right ? 3 : 1)) { if (right) to = 0; else from = 40; }
            else late = !fix_known(i, b->s, b->t, b->r0, b->r1, 2);
        } else {
            const int mid = b->s + b->t;
            const bool l = b->s < 8 || (b->rows & edge[0] && mid < 35) || fix_begins(i, b->s, b->t, b->r0, b->r1, 1);
            const bool q = b->t > 31 || (b->rows & edge[1] && mid > 43) || fix_begins(i, b->s, b->t, b->r0, b->r1, 3);
            if (l || q) {
                int lc = FIX_TEAR, rc = FIX_TEAR, lat = 0, rat = 40;
                for (int c = 20; l && c > b->s && c >= 10; c--) { int k = fix_cut_cost(i, b->r0, b->r1, c); if (k < lc) { lc = k; lat = c; } }
                for (int c = 20; q && c <= b->t && c <= 30; c++) { int k = fix_cut_cost(i, b->r0, b->r1, c); if (k < rc) { rc = k; rat = c; } }
                if ((!l || lat) && (!q || rat < 40)) { from = lat; to = rat; }
            } else late = (mid < 35 || mid > 43) && !fix_known(i, b->s, b->t, b->r0, b->r1, 2);
        }
        for (int r = b->r0; r <= b->r1; r++) {
            int f = from, t = to;
            if (from > 0 && from < 40 && fc[r][from - 1].lab == i && fc[r][from].lab == i) {
                const int c = fix_stretch(r, i, from - 1, 0);
                if (c >= 0) { f = c; fx_cut[r][0] = (short)(f * 8); }
            }
            if (to > 0 && to < 40 && fc[r][to - 1].lab == i && fc[r][to].lab == i) {
                const int c = fix_stretch(r, i, to, 1);
                if (c >= 0) { t = c; fx_cut[r][1] = (short)(t * 8); }
            }
            for (int c = b->s; c <= b->t; c++) if (fc[r][c].lab == i) fx_grp[r][c] = late ? 4 : c < f ? 1 : c < t ? 2 : 3;
        }
    }
    fix_note();
    if (vs_top >= 0)                                    /* the pair of names: see vs_frame */
        for (int r = vs_top < 2 ? 2 : vs_top; r <= vs_bot && r < 30; r++) {
            fx_bar[r][0].x1 = fx_bar[r][1].x1 = 0;
            for (int c = 0; c < 40; c++)
                if (fc[r][c].lab >= 0) { fx_grp[r][c] = 2; fx_off[r][c] = (int8_t)(vs_move + (c < 20 && hud_e >= VS_NUDGE ? VS_NUDGE : 0)); }
        }
    if (test_log)
        for (int r = 2; r < 30; r++)
            for (int c = 0; c < 39; c++) {
                if (!cu_row[r] && fc[r][c].on && fc[r][c + 1].on && fc[r][c].pal == fc[r][c + 1].pal && fx_grp[r][c] != fx_grp[r][c + 1] && c * 8 + 8 != fx_cut[r][0] && c * 8 + 8 != fx_cut[r][1]) test_torn++;
                if (r < 29 && !cu_row[r] && !cu_row[r + 1] && fc[r][c].on && fc[r + 1][c].on && fc[r][c].pal == fc[r + 1][c].pal && fx_grp[r][c] != fx_grp[r + 1][c]) test_torn++;
            }
}

/* the FIX layer's pixels of line vpos, from the map that was looked at */
static void fix_line(int vpos)
{
    const int row = (vpos >> 3) & 31, py = vpos & 7;
    memset(fixline, 0, sizeof fixline);
    if (ng->fix_disable || row < 2 || row > 29) return;
    for (int col = 0; col < 40; col++) {
        if (!fx_grp[row][col]) continue;
        const uint16_t pb = (uint16_t)(0x8000 | fc[row][col].pal << 4);
        for (int k = 0; k < 8; k++) { const int c = fix_pixel(fc[row][col].td, k, py); if (c) fixline[col * 8 + k] = (uint16_t)(pb | c); }
    }
}

/* the colour of a sprite's dot (0: none) at screen x */
static inline uint32_t edge_colour(const uint16_t *pal, uint16_t p, int x)
{
    const int idx = p ? p & 0xFFF : 0xFFF;
    const uint32_t c = color_lut[nplog ? pal_at(ng->pal_bank, idx, 14 + x) : pal[idx]];
    return ng->shadow && ng->video_enable ? (c >> 1 & 0x7F7F7F) | 0xFF000000u : c;
}

/* once a frame: is there such a sky (sky_last) */
static void sky_find(const uint16_t *v)
{
    int n = 1;
    sky_last = 0;
    if (!wf.any || video_wide_scene() != 2) return;
    while (n <= 20 && !wide_of_ring[n] && !wide_hud[n] && !(v[0x8200 + n] & 0x40) && (v[0x8200 + n] & 0x3F) && v[0x8200 + n] == v[0x8201]
           && (v[0x8400 + n] >> 7) == (n - 1) * 16 && ((v[0x8000 + n] >> 8) & 0xF) == 0xF) n++;
    if (n > 20) sky_last = 20;
}

/* A place beside the screen of which nothing is known (a layer whose newest row of tiles was only set where the game shows
   it, a stage that ends there in some rows): the stage goes on there as its own mirror image, from where it is known. Only
   the stage's layers: nobody is seen twice */
static void wide_mirror(int vpos, uint16_t *px, int w, int at, int right)
{
    static uint16_t stage[512], list[WIDE_PER_LINE + 1];
    const uint16_t *all = wide_list[vpos & 3];
    int n = 0;
    for (int k = 0; k < WIDE_PER_LINE && all[k]; k++) if (!(all[k] & 0x8000) && wide_of_ring[all[k]] && !wide_hud[all[k]]) list[n++] = all[k];
    list[n] = 0;
    if (!n) return;
    render_list(vpos, stage, list, WIDE_PER_LINE, true);
    const int most = wide_m + 8;
    for (int k = 0; k < most; k++) {
        if (px[right ? w - 1 - k : k]) continue;
        int in = k + 1;
        while (in < most && !px[right ? w - 1 - in : in]) in++;
        if (in == most) return;
        for (int q = k; q < in; q++) { const int from = 2 * in - 1 - q; px[right ? w - 1 - q : q] = stage[((right ? w - 1 - from : from) - at) & 0x1FF]; }
        k = in;
    }
}

/* the sky that stands still (sky_last), where this line is open beside its columns 2 to 19: their mirror image. True: nothing is
   open at that edge any more */
static bool sky_mirror(int vpos, uint16_t *px, int w, int at, int right)
{
    static uint16_t sky[512], list[WIDE_PER_LINE + 1];
    static int of = -1;                           /* both edges take the same line */
    if (!right || of != vpos) {
        int n = 0;
        for (int k = flash_last ? flash_first : 2; k <= (flash_last ? flash_last : sky_last - 1); k++) list[n++] = (uint16_t)k;
        list[n] = 0;
        render_list(vpos, sky, list, WIDE_PER_LINE, true);
        of = right ? -1 : vpos;
    }
    const int lo = flash_last ? 0 : 16, hi = flash_last ? SCREEN_W : (sky_last - 1) * 16;  /* the screen x the sky begins and ends at */
    bool all = true;
    for (int k = 0; k < w; k++) {
        const int i = right ? w - 1 - k : k, sx = i - at;
        if (right ? sx < hi : sx >= lo) break;
        if (px[i]) continue;
        px[i] = sky[(right ? 2 * hi - 1 - sx : 2 * lo - 1 - sx) & 0x1FF];
        all &= px[i] != 0;
    }
    return all;
}

/* ArcadeRecomp, the wider view: line vpos again with video_wide_margin columns more at each side. With a stage:
   the stage's sprites (moved sideways by wide_shift) and the HUD's, in the game's order, over them the FIX layer, each piece
   at its place on the wider screen. Without one: the line of 320 as just made (fb), in the middle. */
static void wide_line(int vpos, const uint32_t *fb)
{
    int m = wide_m, w = SCREEN_W + 2 * m, at = m - wide_shift;     /* at: where the stage's screen x 0 is */
    uint32_t *out = &video_wide_fb[(vpos - FIRST_VIS_LINE) * w];
    const uint16_t *pal = ng->pal[ng->pal_bank];
    const uint16_t *back = backbuf[vpos & 1];
    if (back_top && ng->video_enable) {           /* how plain the background is where it would be mirrored */
        uint16_t seen[8]; int ns = 0;
        for (int k = 0; k < 2 * m && ns < 8; k++) {
            uint16_t p = back[k < m ? k : SCREEN_W - 2 * m + k]; int j = 0;
            while (j < ns && seen[j] != p) j++;
            if (j == ns) seen[ns++] = p;
        }
        back_busy += ns; back_lines++;
    }
    bool solid[2] = { true, true };               /* the game's own picture has nothing open at this edge */
    for (int s = 0; s < 2; s++) {
        const uint16_t *own = sprbuf[vpos & 1];
        for (int x = 8; x < 32 && solid[s]; x++) solid[s] = own[s ? SCREEN_W - 1 - x : x];
        edge_lines[s] += solid[s];
    }
    uint16_t side_p[2] = { 0, 0 };                /* the background's colour of this line, left and right */
    for (int e = 0; e < 2 && back_top; e++) {
        static uint32_t above[2]; static bool has_above[2];
        uint16_t val[12]; int cnt[12], nv = 0, best = 0, bd = 1 << 30;
        for (int x = 0; x < BACK_EDGE; x++) {
            uint16_t p = back[e ? SCREEN_W - 1 - x : x]; int j = 0;
            while (j < nv && val[j] != p) j++;
            if (j == nv) { if (nv == 12) continue; val[nv] = p; cnt[nv++] = 0; }
            cnt[j]++;
        }
        if (vpos == FIRST_VIS_LINE) has_above[e] = false;
        for (int j = 0; j < nv; j++) {
            uint32_t c = color_lut[pal[val[j] ? val[j] & 0xFFF : 0xFFF]];
            int d = 0;
            if (has_above[e]) {
                if (cnt[j] < BACK_EDGE / 8) continue;
                for (int k = 0; k < 24; k += 8) { int a = (int)(c >> k & 0xFF) - (int)(above[e] >> k & 0xFF); d += a < 0 ? -a : a; }
            }
            if (d < bd || (d == bd && cnt[j] > cnt[best])) { bd = d; best = j; }
        }
        if (bd == 1 << 30) for (int j = 1; j < nv; j++) if (cnt[j] > cnt[best]) best = j;
        side_p[e] = val[best];
        above[e] = color_lut[pal[side_p[e] ? side_p[e] & 0xFFF : 0xFFF]]; has_above[e] = true;
        /* something plain drawn over the background at the edge (the black bars of a film) goes on there itself */
        const uint16_t *own = sprbuf[vpos & 1], p0 = own[e ? SCREEN_W - 1 : 0];
        bool bar = p0 && p0 != back[e ? SCREEN_W - 1 : 0];
        for (int x = 1; x < SEAM_EDGE && bar; x++) bar = own[e ? SCREEN_W - 1 - x : x] && colour_apart(color_lut[pal[own[e ? SCREEN_W - 1 - x : x] & 0xFFF]], color_lut[pal[p0 & 0xFFF]]) <= 60;
        if (bar) { side_p[e] = p0; continue; }
        for (int x = 0; x < SEAM_EDGE; x++) {
            const uint16_t p = back[e ? SCREEN_W - 1 - x : x];
            seam_dots += colour_apart(color_lut[pal[p ? p & 0xFFF : 0xFFF]], above[e]) > 60;
        }
    }
    if (!(ng->video_enable && wide_draw)) {
        /* nothing here that could be shown wider: the game's own picture in the middle. A line that is plain at its edge goes
           on in its colour (a page of one colour, a flash) */
        const uint16_t *own = sprbuf[vpos & 1];
        const int fr = (vpos >> 3) & 31;
        uint32_t side = edge_colour(pal, 0, 0);
        memcpy(out + m, fb, SCREEN_W * sizeof *fb);
        for (int e = 0; e < 2; e++) {
            uint32_t c = side;
            if (ng->video_enable) {
                const uint16_t p = fx_fill[fr][e] ? fx_fill[fr][e] : own[e ? SCREEN_W - 1 : 0];
                bool same = true;
                c = edge_colour(pal, p, e ? SCREEN_W - 1 : 0);
                for (int x = 1; x < SEAM_EDGE && same && !fx_fill[fr][e]; x++) same = colour_apart(edge_colour(pal, own[e ? SCREEN_W - 1 - x : x], e ? SCREEN_W - 1 - x : x), c) <= 60;
                if (!same) { seam_lines[e]++; c = side; }
                if (fx_grp[fr][e ? 39 : 0] == 4) for (int x = e ? SCREEN_W - 8 : 0, k = 0; k < 8; k++, x++) out[m + x] = edge_colour(pal, own[x], x);
            }
            for (int i = 0; i < m; i++) out[e ? w - 1 - i : i] = c;
        }
        return;
    }

    /* the FIX layer's pixels of this line, each piece at its place */
    static uint16_t hf[VIDEO_WIDE_MAX];
    int e = hud_e;
    const int fr = (vpos >> 3) & 31;
    if (wide_v) fix_line(vpos);
    memset(hf, 0, (size_t)w * sizeof hf[0]);
    bool under[2] = { cu_row[fr] != 0, cu_row[fr] != 0 };                         /* the curtain hides all beside that edge */
    if (cu_row[fr])
        for (int i = 0; i < w; i++) {
            const int x = i - m, cell = x >= 0 ? x & ~7 : -((7 - x) & ~7);        /* the cell's left edge, on the screen */
            int c = cu_from + (cell + 4 + m) * (cu_to - cu_from + 1) / w;
            const FixCell *q = cu_row[fr] == 2 ? &cu_cell[fr] : &cu_col[c < cu_from ? cu_from : c > cu_to ? cu_to : c];
            const int p = fix_pixel(q->td, x - cell, vpos & 7);
            if (p) hf[i] = (uint16_t)(0x8000 | q->pal << 4 | p);
            else if (x < 0 || x >= SCREEN_W) under[x >= 0] = false;
        }
    const FixBar *bar = fx_empty[fr] ? fx_last_bar[fr] : fx_bar[fr];
    for (int x = 0; x < SCREEN_W; x++) {
        if ((x >= bar[0].x0 && x < bar[0].x1) || (x >= bar[1].x0 && x < bar[1].x1)) continue;
        uint16_t f = fixline[x];
        int g = fx_grp[fr][x >> 3], o = fx_off[fr][x >> 3];
        if (f && !g && !cu_row[fr]) { g = fx_last_grp[fr][x >> 3]; o = fx_last_off[fr][x >> 3]; }
        if (f && g != 4 && (g || !cu_row[fr])) {
            int to = m + x + (g == 1 ? -e : g == 3 ? e : 0) + o;
            if (to >= 0 && to < w) hf[to] = f;
        }
    }
    for (int s = 0; s < 2; s++) {                                                /* the bars, longer */
        const FixBar *b = &bar[s];
        for (int i = 0; b->x1 && i < b->n; i++) {
            const uint16_t f = fixline[b->x0 + b->src[i]]; const int to = m + (s ? b->x0 : b->x1 - b->n) + i;
            if (f && to >= 0 && to < w) hf[to] = f;
        }
    }
    if (fx_fill[fr][0]) for (int i = 0; i < m; i++) hf[i] = fx_fill[fr][0];
    if (fx_fill[fr][1]) for (int i = w - m; i < w; i++) hf[i] = fx_fill[fr][1];

    static uint16_t px[VIDEO_WIDE_MAX];
    const uint16_t *line = widebuf[vpos & 1];
    int bank = ng->pal_bank, open[2] = { 0, 0 };
    uint32_t bare[2] = { 0, 0 };                  /* the colour of a spot beside the screen that nothing covers (0: the backdrop's) */
    for (int i = 0; i < w; i++) {
        const int x = i - m;
        uint16_t p = wide_dark && (x < 0 || x >= SCREEN_W) ? 0 : line[(i - at) & 0x1FF];
        if (!p) {
            int sx = i - at;
            if (hole_n0[0] && sx < hole_x[0]) p = holebuf[0][vpos & 1][hole_x[0] & 0x1FF];
            else if (hole_n0[1] && sx > hole_x[1]) p = holebuf[1][vpos & 1][hole_x[1] & 0x1FF];
        }
        if (!p && back_top) p = x < 0 ? side_p[0] : x >= SCREEN_W ? side_p[1] : back[x];
        if (!p) { if (x < 8) open[0] += solid[0]; else if (x >= SCREEN_W - 8) open[1] += solid[1]; }
        px[i] = p;
    }
    for (int s = 0; s < 2; s++) {
        if ((sky_last || (flash_last && wf.held)) && sky_mirror(vpos, px, w, at, s)) open[s] = 0;
        if (fx_fill[fr][s] || under[s]) continue;
        told_lines[s] += solid[s];
        if (!open[s]) continue;
        open_dots[s] += open[s]; wide_mirror(vpos, px, w, at, s);
        /* still open, and the game's own line shows nothing of the backdrop: its colour is nothing the player should see. Black
           then, or the line's own colour where that is plain at its edge (a flash) */
        const uint16_t *own = sprbuf[vpos & 1];
        int x = 0;
        while (x < SCREEN_W && own[x]) x++;
        if (x < SCREEN_W) continue;
        uint32_t c = edge_colour(pal, own[s ? SCREEN_W - 1 : 0], s ? SCREEN_W - 1 : 0);
        for (x = 1; x < SEAM_EDGE; x++) if (colour_apart(edge_colour(pal, own[s ? SCREEN_W - 1 - x : x], s ? SCREEN_W - 1 - x : x), c) > 60) break;
        bare[s] = x < SEAM_EDGE ? 0xFF000000u : c;
    }
    for (int i = 0; i < w; i++) {
        const uint16_t p = hf[i] ? hf[i] : px[i];
        const int idx = p ? p & 0xFFF : 0xFFF, x = i - m;
        if (!p && (x < 8 || x >= SCREEN_W - 8) && bare[x >= 8]) { out[i] = bare[x >= 8]; continue; }
        /* the palette as it is at the pixel's time in the line (a pixel beside the picture: at the picture's edge) */
        uint32_t c = color_lut[p & 0x3000 ? side_pal[p >> 13 & 1][idx] : p & 0x4000 ? button_art_colour(idx, pal) : nplog ? pal_at(bank, idx, 14 + (x < 0 ? 0 : x >= SCREEN_W ? SCREEN_W - 1 : x)) : pal[idx]];
        if (ng->shadow) c = (c >> 1 & 0x7F7F7F) | 0xFF000000u;
        out[i] = c;
    }
}

static void render_line_320(int vpos, uint32_t *fb);
void video_render_line(int vpos, uint32_t *fb)
{
    render_line_320(vpos, fb);
    if (video_wide_margin > 0 && vpos >= FIRST_VIS_LINE && vpos < FIRST_VIS_LINE + SCREEN_H) wide_line(vpos, fb);
}

static void render_line_320(int vpos, uint32_t *fb)
{
    const uint16_t *pal = ng->pal[ng->pal_bank];
    uint32_t back = color_lut[pal[0xFFF]];
    for (int x = 0; x < SCREEN_W; x++) fb[x] = back;
    if (video_wide_margin > 0) memset(fixline, 0, sizeof fixline);
    if (!ng->video_enable) return;

    /* palette indexes first; colours at the end, at each pixel's time if the palette changed in this line */
    static uint16_t pix[SCREEN_W];
    const uint16_t *line = sprbuf[vpos & 1];
    for (int i = 0; i < SCREEN_W; i++) pix[i] = line[i] ? (line[i] & 0xFFF) : 0xFFF;
    if (button_art_on) for (int i = 0; i < SCREEN_W; i++) pix[i] |= line[i] & 0x4000;

    if (!ng->fix_disable) {
        int row = (vpos >> 3) & 31, py = vpos & 7;
        bool banked; int gbank[34]; uint32_t fmask;
        fix_params(&banked, gbank, &fmask);
        /* the LSPC reads the map entry of column col during the line, for the left 4 pixels at line pixel
           9 + 8 col and again for the right 4 at 13 + 8 col (simulation: FIX map latch before each S-ROM fetch) */
        for (int half = 0; half < 320 / 4; half++) {
            int col = half >> 1;
            uint16_t e = vram_at((uint16_t)(0x7000 + col * 32 + row), 9 + 4 * half);
            const uint8_t *td = fix_tile(col, row, e, banked, gbank, fmask);
            uint16_t pb = (uint16_t)((e >> 12) << 4);
            for (int k = (half & 1) * 4; k < (half & 1) * 4 + 4; k++) {
                int c = fix_pixel(td, k, py);
                if (c) { pix[col * 8 + k] = (uint16_t)(pb | c); fixline[col * 8 + k] = (uint16_t)(pb | c) | 0x8000; }
            }
        }
    }

    if (lspclog_pix && (long)ng->frame == lspclog_frame + lspclog_frames - 1) { int16_t v = (int16_t)vpos; fwrite(&v, 2, 1, lspclog_pix); fwrite(pix, 2, SCREEN_W, lspclog_pix); }
    if (nplog) for (int x = 0; x < SCREEN_W; x++) fb[x] = color_lut[pal_at(ng->pal_bank, pix[x] & 0xFFF, 14 + x)];
    else for (int x = 0; x < SCREEN_W; x++) fb[x] = color_lut[pal[pix[x] & 0xFFF]];
    if (button_art_on) for (int x = 0; x < SCREEN_W; x++) if (pix[x] & 0x4000) fb[x] = color_lut[button_art_colour(pix[x] & 0xFFF, pal)];

    if (ng->shadow)
        for (int x = 0; x < SCREEN_W; x++) fb[x] = (fb[x] >> 1 & 0x7F7F7F) | 0xFF000000u;
}
