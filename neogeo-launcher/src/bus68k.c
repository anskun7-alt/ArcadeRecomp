/* 68000 address space of the Neo Geo CD.
 *   $000000-$1FFFFF  RAM (program + work RAM)
 *   $300000          P1 input / watchdog
 *   $320000          sound command (W) / sound reply (R)
 *   $340000          P2 input
 *   $380000          start/select status
 *   $3A0000-$3A001F  system latches (palette bank, shadow)
 *   $3C0000-$3C000F  LSPC (VRAM, timer, IRQ acknowledge)
 *   $400000-$401FFF  palette RAM (mirrored up to $7FFFFF)
 *   $800000-$803FFF  memory card (odd bytes only)
 *   $C00000-$C7FFFF  BIOS (HLE, see hle_bios.c)
 *   $E00000-$EFFFFF  upload window into sprite/PCM/Z80/FIX RAM
 *   $FF0000-$FF01FF  CD controller registers
 * Cartridge (ng->sys == SYS_AES) differs:
 *   $000000-$0FFFFF  P-ROM, first MiB (copy in ram[], write-protected)
 *   $100000-$10FFFF  work RAM 64 KiB, mirrored up to $1FFFFF
 *   $200000-$2FFFFF  P-ROM bank window; writing to $2FFFF0-$2FFFFF selects the bank
 *   $E00000/$FF0000  (CD upload/controller) not present */
#include "ngcd.h"
#ifndef NGL_AOT_ONLY_68K
#include "m68k.h"
#endif
#include "recomp_rt.h"
#ifdef NGL_STATIC_CALLBACKS
#include <neogeorecomp/bus.h>
#endif
#include "savestate.h"
#include <string.h>
#include <stdlib.h>

/* diagnostics: NGL_WATCH=addr (RAM, word) logs reads/writes with PC */
static uint32_t watch_addr = 0xFFFFFFFF;
static int watch_init;
static unsigned long long watch_from, watch_to = ~0ull;
static void watch_hit(const char *k, uint32_t a, uint32_t v)
{
    if (ng->frame >= watch_from && ng->frame <= watch_to)
        port_log("WATCH %s %06x=%04x PC=%06x f%llu\n", k, a, v, cpu_debug_pc(), (unsigned long long)ng->frame);
}
#define WATCH(k, a, v) do { if (!watch_init) { const char *e = getenv("NGL_WATCH"); watch_init = 1; if (e) watch_addr = (uint32_t)strtoul(e, NULL, 16); \
    const char *fr = getenv("NGL_WATCH_FRAMES"); if (fr) { watch_from = strtoull(fr, (char **)&fr, 10); if (*fr == '-') watch_to = strtoull(fr + 1, NULL, 10); } } \
    if (((a) & ~1u) == watch_addr) watch_hit(k, a, v); } while (0)

/* NGCD interrupts: level 1 = VBlank (vector $68), level 3 = raster timer (vector $64), level 2 = CD
   interrupts. Returns the vector number for an accepted level. */
int ngl_irq_vector(int level)
{
    if (ng->sys == SYS_AES) return 24 + level;   /* cartridge: autovectors (VBlank L1 $64, timer L2 $68) */
    switch (level) {
    case 1: return 0x68 / 4;
    case 3: return 0x64 / 4;
    default: return 24 + level;
    }
}
#ifndef NGL_AOT_ONLY_68K
int ngl_irq_boundary_pos(void);
int ngl_irq_wait_cycles(int pos);
void ngl_musashi_use_cycles(int c);
int ngl_int_ack(int level)
{
    ngl_musashi_use_cycles(ngl_irq_wait_cycles(ngl_irq_boundary_pos()));   /* E clock sync (main.c) */
    return ngl_irq_vector(level);
}

#endif

void cpu_update_irq(void)
{
#ifndef NGL_AOT_ONLY_68K
    int lvl = 0;
    for (int i = 3; i >= 1; i--)
        if (ng->irq_pending & (1 << i)) { lvl = i; break; }
    m68k_set_irq(lvl);
#endif
}

/* ---------- upload window $E00000 ----------------------------------- */
static uint8_t *upload_ptr8(uint32_t a)
{
    a &= 0xFFFFF;
    switch (ng->upload_area) {
    case 0: return &ng->spr[(ng->spr_bank & 3) * 0x100000 + a];
    case 1: return (a & 1) ? &ng->pcm[(ng->pcm_bank & 1) * 0x80000 + (a >> 1)] : NULL;
    case 4: return (a & 1) ? &ng->z80ram[(a >> 1) & 0xFFFF] : NULL;
    case 5: return (a & 1) ? &ng->fix[(a >> 1) & 0x1FFFF] : NULL;
    }
    return NULL;
}

static uint8_t upload_read8(uint32_t a)
{
    uint8_t *p = upload_ptr8(a);
    return p ? *p : 0xFF;
}
static void upload_write8(uint32_t a, uint8_t v)
{
    uint8_t *p = upload_ptr8(a);
    if (p) *p = v;
}

/* ---------- CD-Controller $FF0000 ------------------------------------ */
static uint16_t cd_dma_regs[8];  /* source, destination, fill value, word count */
static uint16_t cd_dma_mode;

void cd_dma_reset(void)
{
    memset(cd_dma_regs, 0, sizeof cd_dma_regs);
    cd_dma_mode = 0;
}

void cd_dma_state_tail(ngstate_t *s)
{
    if (!st_more(s)) { cd_dma_reset(); return; }
    ST_IO(s, cd_dma_regs);
    ST_IO(s, cd_dma_mode);
}

static void cd_dma_write_word(uint32_t addr, uint16_t value)
{
    addr &= 0xFFFFFE;
    if (addr < sizeof ng->ram) {
        if (rd16(ng->ram + addr) == value) return;
        ngl_code_write(addr);
        ngl_code_write(addr + 1);
    }
    /* DMA writes to the program RAM and the graphics/audio upload window. */
    if (addr < sizeof ng->ram || (addr >= 0xE00000 && addr < 0xF00000))
        bus_write16(addr, value);
}

static void cd_dma_start(void)
{
    uint32_t src = (uint32_t)cd_dma_regs[0] << 16 | cd_dma_regs[1];
    uint32_t dst = (uint32_t)cd_dma_regs[2] << 16 | cd_dma_regs[3];
    uint32_t count = (uint32_t)cd_dma_regs[6] << 16 | cd_dma_regs[7];
    if (ng->trace) port_log("CD DMA %04x %06x -> %06x %x words\n", cd_dma_mode, src, dst, count);
    if (count > 0x100000) return;
    switch (cd_dma_mode) {
    case 0xFE3D: case 0xFE6D:                         /* copy words */
        for (uint32_t k = 0; k < count; k++, src += 2, dst += 2)
            cd_dma_write_word(dst, bus_read16(src));
        break;
    case 0xE2DD:                                      /* two bytes to two low byte lanes */
        for (uint32_t k = 0; k < count; k++, src += 2, dst += 4) {
            cd_dma_write_word(dst, bus_read8(src));
            cd_dma_write_word(dst + 2, bus_read8(src + 1));
        }
        break;
    case 0xFFCD: case 0xFFDD:                         /* fill words */
        for (uint32_t k = 0; k < count; k++, src += 2)
            cd_dma_write_word(src, cd_dma_regs[4]);
        break;
    }
}

static void cdc_write8(uint32_t a, uint8_t v)
{
    switch (a & 0x1FF) {
    case 0x000F: /* IRQ acknowledge (CD) */ break;
    case 0x0061: if (v & 0x40) cd_dma_start(); break;
    case 0x0105: ng->upload_area = v; break;
    case 0x0111: ng->spr_disable = v != 0; break;
    case 0x0115: ng->fix_disable = v != 0; break;
    case 0x0119: ng->video_enable = v != 0; break;
    case 0x0183:
        if (v == 0) ng->z80_reset = true;
        else if (ng->z80_reset) { ng->z80_reset = false; sound_reset_z80(); }
        break;
    case 0x01A1: ng->spr_bank = v; break;
    case 0x01A3: ng->pcm_bank = v; break;
    default:
        if (ng->trace) port_log("cdc w8 %06x=%02x\n", a, v);
    }
}

/* ---------- cartridge: addresses below $300000 ------------------------------ */
static inline uint32_t cart_ram_addr(uint32_t a) { return a < 0x100000 ? a : 0x100000 | (a & 0xFFFF); }
static inline uint8_t cart_bank_read8(uint32_t a)
{
    uint16_t pv;
    if (cart_prot_read16(a & ~1u, &pv)) return (a & 1) ? (uint8_t)pv : pv >> 8;
    uint32_t o = cart_bank_offset() + (a & 0xFFFFF);
    return ng->prom_size > 0x100000 && o < ng->prom_size ? ng->prom[o] : 0xFF;
}
static inline void cart_bank_write(uint32_t a, uint8_t v)
{
    if (a >= 0x2FFFF0) cart_set_bank(v & 7);
}

/* The NEO-FTC1B multiplexes the two pairs of controls. Output 3 pulls down
   A or B on both inputs so the MVS BIOS can detect the splitter. */
uint8_t ngl_ftc1b_ctrlsel;

static uint8_t controller_read(uint8_t primary, uint8_t secondary)
{
    if (!ngl_ftc1b) return (uint8_t)~primary;
    bool second_pair = (ngl_ftc1b_ctrlsel & 1) != 0;
    uint8_t buttons = second_pair ? secondary : primary;
    if (ngl_ftc1b_ctrlsel & 4) buttons |= second_pair ? IN_B : IN_A;
    return (uint8_t)~buttons;
}

/* ---------- byte accesses ---------------------------------------------- */
uint8_t bus_read8(uint32_t a)
{
    a &= 0xFFFFFF;
    if (ng->sys == SYS_AES && a < 0x300000) {
        if (a >= 0x200000) return cart_bank_read8(a);
        a = cart_ram_addr(a); WATCH("r8", a, ng->ram[a]); return ng->ram[a];
    }
    if (a < 0x200000) { WATCH("r8", a, ng->ram[a]); return ng->ram[a]; }
    switch (a >> 16) {
    case 0x30:   /* REG_P1CNT; REG_DIPSW (active low): arcade mode only DIP 7 free play, $300081 test button off */
        if (!(a & 1)) return controller_read(ng->in_p1, ngl_in_p3);
        if (!ngl_mvs || (a & 0xFF) != 0x01) return 0xFF;
        return (uint8_t)(0xFF & ~(ngl_free_play ? 0x40 : 0) & ~(ngl_ftc1b ? 0x02 : 0));
    case 0x32:   /* REG_STATUS_A: coin slots 1/2 (active low, arcade mode), service, RTC bits 0 */
        return (a & 1) ? (uint8_t)(ngl_mvs ? 0x3F & ~(ngl_in_coin & 3) : 0x3F) : ng->sound_reply;
    case 0x34: return (a & 1) ? 0xFF : controller_read(ng->in_p2, ngl_in_p4);
    case 0x38: /* bit 7 0 home system / 1 MVS, bit 4/5=0 card inserted, bit 6 write protection off */
        if (a & 1) return 0xFF;
        {
            uint8_t start = ng->in_status;
            if (ngl_ftc1b) start = (ngl_ftc1b_ctrlsel & 1 ? start >> 4 : start) & 0x05;
            return (uint8_t)((ngl_mvs ? 0x80 : 0) | (ng->save_dir[0] ? 0x40 : 0x70) | (~start & 0x0F));
        }
    case 0x3C: { uint16_t w = video_lspc_read(a & ~1); return (a & 1) ? (uint8_t)w : w >> 8; }
    }
    if (a >= 0x400000 && a < 0x800000) {
        uint16_t w = ng->pal[ng->pal_bank][(a >> 1) & 0xFFF];
        return (a & 1) ? (uint8_t)w : w >> 8;
    }
    if (a >= 0x800000 && a < 0x804000) return (a & 1) ? ng->memcard[(a >> 1) & 0x1FFF] : 0xFF;
    if (a >= 0xC00000 && a < 0xC80000) return ng->have_bios ? ng->bios[a & 0x7FFFF] : 0;
    if (ngl_mvs && a >= 0xD00000 && a < 0xE00000) return ngl_sram[a & 0xFFFF];   /* MVS backup RAM */
    if (ng->sys == SYS_AES && a >= 0xC00000) return 0xFF;   /* BIOS (HLE) / no CD hardware */
    if (a >= 0xE00000 && a < 0xF00000) return upload_read8(a);
    if (a >= 0xFF0000) return 0;
    if (ng->trace) port_log("r8 unmapped %06x\n", a);
    return 0xFF;
}

void bus_write8(uint32_t a, uint8_t v)
{
    a &= 0xFFFFFF;
#ifdef NGL_STATIC_CALLBACKS
    if (a < 0x200000) {
        uint32_t dest = ng->sys == SYS_AES ? cart_ram_addr(a) : a;
        if (ngl_callback_pages[dest >> 16]) ngl_callback_invalidate(dest);
    }
#endif
    if (ng->sys == SYS_AES && a < 0x300000) {
        if (a >= 0x200000) { if (!cart_prot_write8(a, v)) cart_bank_write(a, v); }
        else if (a >= 0x100000) {
            a = cart_ram_addr(a); WATCH("w8", a, v); ng->ram[a] = v;
            if (ngl_hold_cell && (a & ~1u) == ngl_hold_cell) { ngl_hold_hit = true; ngl_seg_request_break(); }
        }
        return;                                           /* P-ROM: writes have no effect */
    }
    if (a < 0x200000) { WATCH("w8", a, v); ng->ram[a] = v; return; }
    switch (a >> 16) {
    case 0x30: if ((a & 0xFF) == 0x01) hle_watchdog_kick(); return; /* $300001: watchdog */
    case 0x32: if (!(a & 1)) sound_write_cmd_at(v, ngl_line_pos()); return;
    case 0x38:
        if (ngl_ftc1b && (a & 0xFF) == 1) ngl_ftc1b_ctrlsel = v & 0x3F;
        return;
    case 0x3A:
        switch (a & 0x1F) {
        case 0x01: ng->shadow = false; break;
        case 0x11: ng->shadow = true; break;
        case 0x0F: ng->pal_bank = 1; break;
        case 0x1F: ng->pal_bank = 0; break;
        case 0x0D: ngl_sram_locked = true; break;    /* MVS backup RAM write protection */
        case 0x1D: ngl_sram_locked = false; break;
        case 0x0B: if (ng->sys == SYS_AES) ngl_fix_board = true; break;    /* REG_BRDFIX */
        case 0x1B: ngl_fix_board = false; break;                           /* REG_CRTFIX */
        }
        return;
    case 0x3C: video_lspc_write(a & ~1, (uint16_t)(v << 8 | v)); return;
    }
    if (a >= 0x400000 && a < 0x800000) {
        video_pal_log(ng->pal_bank, (int)((a >> 1) & 0xFFF));
        uint16_t *p = &ng->pal[ng->pal_bank][(a >> 1) & 0xFFF];
        *p = (a & 1) ? (uint16_t)((*p & 0xFF00) | v) : (uint16_t)((*p & 0xFF) | v << 8);
        return;
    }
    if (a >= 0x800000 && a < 0x804000) { if (a & 1) ng->memcard[(a >> 1) & 0x1FFF] = v; return; }
    if (ngl_mvs && a >= 0xD00000 && a < 0xE00000) { if (!ngl_sram_locked) ngl_sram[a & 0xFFFF] = v; return; }
    if (ng->sys == SYS_AES && a >= 0xC00000) return;
    if (a >= 0xE00000 && a < 0xF00000) { upload_write8(a, v); return; }
    if (a >= 0xFF0000) { cdc_write8(a, v); return; }
    if (ng->trace) port_log("w8 unmapped %06x=%02x\n", a, v);
}

/* ---------- word accesses ---------------------------------------------- */
uint16_t bus_read16(uint32_t a)
{
    a &= 0xFFFFFE;
    if (ng->sys == SYS_AES && a < 0x300000) {
        if (a >= 0x200000) {
            uint16_t pv;
            if (cart_prot_read16(a, &pv)) return pv;
            return (uint16_t)(cart_bank_read8(a) << 8 | cart_bank_read8(a + 1));
        }
        a = cart_ram_addr(a); WATCH("r16", a, rd16(&ng->ram[a])); return rd16(&ng->ram[a]);
    }
    if (a < 0x200000) { WATCH("r16", a, rd16(&ng->ram[a])); return rd16(&ng->ram[a]); }
    if (a >= 0x400000 && a < 0x800000) return ng->pal[ng->pal_bank][(a >> 1) & 0xFFF];
    if ((a >> 16) == 0x3C) return video_lspc_read(a);
    if (ngl_mvs && a >= 0xD00000 && a < 0xE00000) return rd16(&ngl_sram[a & 0xFFFF]);
    /* BIOS data tables before the cartridge's "nothing here": games read them as words too (Prehistoric Isle 2:
       the sine table at $C04000 for the player's movement - with $FFFF it drifted down and off the screen) */
    if (a >= 0xC00000 && a < 0xC80000) return ng->have_bios ? rd16(&ng->bios[a & 0x7FFFF]) : 0;
    if (ng->sys == SYS_AES && a >= 0xC00000) return 0xFFFF;
    if (a >= 0xE00000 && a < 0xF00000 && ng->upload_area == 0)
        return rd16(&ng->spr[(ng->spr_bank & 3) * 0x100000 + (a & 0xFFFFF)]);
    return (uint16_t)(bus_read8(a) << 8 | bus_read8(a + 1));
}

void bus_write16(uint32_t a, uint16_t v)
{
    a &= 0xFFFFFE;
#ifdef NGL_STATIC_CALLBACKS
    if (a < 0x200000) {
        uint32_t dest = ng->sys == SYS_AES ? cart_ram_addr(a) : a;
        if (ngl_callback_pages[dest >> 16]) ngl_callback_invalidate(dest);
    }
#endif
    if (ng->sys == SYS_AES && (a < 0x300000 || a >= 0xE00000)) {
        if (a >= 0x200000 && a < 0x300000) { if (!cart_prot_write16(a, v)) cart_bank_write(a, (uint8_t)v); }
        else if (a >= 0x100000 && a < 0x200000) {
            a = cart_ram_addr(a); WATCH("w16", a, v); wr16(&ng->ram[a], v);
            if (ngl_hold_cell && a == ngl_hold_cell) { ngl_hold_hit = true; ngl_seg_request_break(); }
        }
        return;
    }
    if (a < 0x200000) { WATCH("w16", a, v); wr16(&ng->ram[a], v); return; }
    if (ngl_mvs && a >= 0xD00000 && a < 0xE00000) { if (!ngl_sram_locked) wr16(&ngl_sram[a & 0xFFFF], v); return; }
    if (a >= 0x400000 && a < 0x800000) { video_pal_log(ng->pal_bank, (int)((a >> 1) & 0xFFF)); ng->pal[ng->pal_bank][(a >> 1) & 0xFFF] = v; return; }
    if ((a >> 16) == 0x3C) { video_lspc_write(a, v); return; }
    if (a >= 0xE00000 && a < 0xF00000 && ng->upload_area == 0) {
        wr16(&ng->spr[(ng->spr_bank & 3) * 0x100000 + (a & 0xFFFFF)], v);
        return;
    }
    if (a >= 0xFF0000) {
        if (a >= 0xFF0064 && a <= 0xFF0072) {
            cd_dma_regs[(a - 0xFF0064) / 2] = v;
            return;
        }
        switch (a & 0x1FE) {
        case 0x0002: ng->irq_mask = v; if (ng->trace) port_log("cdc w16 ff0002=%04x (frame %llu)\n", v, (unsigned long long)ng->frame); return;
        case 0x0004: ng->irq_cfg = v;  if (ng->trace) port_log("cdc w16 ff0004=%04x (frame %llu)\n", v, (unsigned long long)ng->frame); return;
        case 0x007E: cd_dma_mode = v; return;
        }
        cdc_write8(a + 1, (uint8_t)v);
        return;
    }
    if ((a >> 16) == 0x32) { sound_write_cmd_at(v >> 8, ngl_line_pos()); return; }
    bus_write8(a, v >> 8);
    bus_write8(a + 1, (uint8_t)v);
}

uint32_t bus_read32(uint32_t a) { return (uint32_t)bus_read16(a) << 16 | bus_read16(a + 2); }
void bus_write32(uint32_t a, uint32_t v) { bus_write16(a, v >> 16); bus_write16(a + 2, (uint16_t)v); }

/* ---------- CPU writes with translated-code invalidation ---------------- */
extern int ngl_verify;
void ngl_verify_write(uint32_t a, int size, uint32_t v);
extern uint8_t ngl_code_page[32];
void ngl_code_write(uint32_t a);
/* cartridge: writes below $100000 hit ROM (no code report), above that the mirrored work RAM; returns the RAM
   address or 0xFFFFFFFF */
static inline uint32_t code_addr(uint32_t a)
{
    a &= 0xFFFFFF;
    if (a >= 0x200000) return 0xFFFFFFFF;
    if (ng->sys == SYS_AES) return a < 0x100000 ? 0xFFFFFFFF : (0x100000 | (a & 0xFFFF));
    return a;
}
void cpu_write8(uint32_t a, uint8_t v)
{
    if (ngl_verify) { ngl_verify_write(a, 1, v); if ((a & 0xFFFFFF) >= 0x200000) return; }
    uint32_t ca = code_addr(a);
    if (ca != 0xFFFFFFFF && ngl_code_page[ca >> 16]) ngl_code_write(ca);   /* code overwritten? */
    bus_write8(a, v);
}
void cpu_write16(uint32_t a, uint16_t v)
{
    if (ngl_verify) { ngl_verify_write(a & ~1u, 2, v); if ((a & 0xFFFFFF) >= 0x200000) return; }
    uint32_t ca = code_addr(a & ~1u);
    if (ca != 0xFFFFFFFF && ngl_code_page[ca >> 16]) { ngl_code_write(ca); ngl_code_write(ca | 1); }
    bus_write16(a, v);
}

#ifndef NGL_AOT_ONLY_68K
/* ---------- Musashi callbacks ------------------------------------------ */
unsigned int m68k_read_memory_8(unsigned int a)  { return bus_read8(a); }
unsigned int m68k_read_memory_16(unsigned int a) { return bus_read16(a); }
unsigned int m68k_read_memory_32(unsigned int a) { return bus_read32(a); }
void m68k_write_memory_8(unsigned int a, unsigned int v) { cpu_write8(a, (uint8_t)v); }
void m68k_write_memory_16(unsigned int a, unsigned int v) { cpu_write16(a, (uint16_t)v); }
void m68k_write_memory_32(unsigned int a, unsigned int v) { m68k_write_memory_16(a, v >> 16); m68k_write_memory_16(a + 2, v & 0xFFFF); }
unsigned int m68k_read_disassembler_16(unsigned int a) { return bus_read16(a); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return bus_read32(a); }
#endif

void bus_init(void)
{
    ng->video_enable = true;
}
