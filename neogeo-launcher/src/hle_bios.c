/* High-level emulation of the Neo Geo CD BIOS functions used by games. No BIOS code is executed: every jump
 * to $C00xxx is intercepted in the instruction hook and handled here in C.
 * Entries used by games (found by scanning P056.PRG):
 *   $C00444 SYSTEM_RETURN        $C0044A SYSTEM_IO          $C00450 CREDIT_CHECK
 *   $C0045C READ_CALENDAR        $C00468 SYS_CARD           $C0046E SYS_CARD_ERROR
 *   $C00552 load file list (a0)  $C0055E return to CD menu  $C0056A CD-DA command (d0: high = command, low =
 * track)
 * Semantics of the NGCD entries: see docs/bios-hle.md. */
#include "ngcd.h"
#include <stdarg.h>
#ifndef NGL_AOT_ONLY_68K
#include "m68k.h"
#endif
#include <neogeorecomp/cpu.h>
#include "recomp_rt.h"
#include "savestate.h"
#include "platform.h"
#include "miniz.h"
void ngl_mus_set_stopped(int s);
void ngl_mus_set_hle_sr(uint16_t sr);
#include <string.h>
#include <ctype.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>
#include <sys/stat.h>
#include <errno.h>
#include <dirent.h>

/* BIOS variables in work RAM */
#define BIOS_SYSTEM_MODE  0x10FD80
#define BIOS_MVS_FLAG     0x10FD82
#define BIOS_COUNTRY      0x10FD83
#define BIOS_P1STATUS     0x10FD94
#define BIOS_STATCURNT    0x10FDAC
#define BIOS_STATCHANGE   0x10FDAD
#define BIOS_USER_REQUEST 0x10FDAE
#define BIOS_USER_MODE    0x10FDAF
#define BIOS_START_FLAG   0x10FDB4
#define BIOS_PLAYER_MOD1  0x10FDB6   /* 0 never played, 1 playing, 2 continue, 3 game over */
#define BIOS_GAME_DIP     0x10FD84   /* soft DIPs: 2x time, 2x count, 10x list option */
#define BIOS_DATE         0x10FDD2
#define BIOS_CRDF         0x10FDC4   /* card command */
#define BIOS_CRDRESULT    0x10FDC6   /* 0 = OK, $80 no card, $82 not found, $84 write error */
#define BIOS_CRDPTR       0x10FDC8   /* buffer pointer */
#define BIOS_CRDSIZE      0x10FDCC   /* length */
#define BIOS_CRDNGH       0x10FDCE   /* NGH number of the game */
#define BIOS_CRDFILE      0x10FDD0   /* sub-number (byte, 0-15) or bit mask after "search" */
#define BIOS_STATCURNT_RAW 0x10FEDC
#define BIOS_STATCHANGE_RAW 0x10FEDD
#define BIOS_4P_REQUESTED  0x10FEF8   /* cartridge: active-low hard DIP 2 sampled on boot */
#define BIOS_4P_MODE       0x10FEFA
#define BIOS_4P_PLUGGED    0x10FEFB
#define BIOS_CREDIT_DEC   0x10FDB0   /* MVS: credits a game asks for, P1-P4 (BCD) */
#define BIOS_COMP_TIMER   0x10FDDA   /* MVS: game start compulsion, seconds (BCD) and frames */
#define BIOS_TITLE_SHOWN  0x10FEC5   /* MVS: the demo already ended for credits ($BC5), no second switch */
#define SRAM_CREDITS      0x0034     /* MVS backup RAM: credits (BCD, one counter for both players) */
#define SRAM_COIN1        0x003A     /* coins needed / credits given, slot 1; slot 2 at $3C */
#define SRAM_NO_COMPULSION 0x0043    /* 1 = game start compulsion off */
#define SRAM_COMPULSION   0x0044     /* compulsion time: seconds (BCD), frames */

/* game entry points in the cartridge header */
#define GAME_USER         0x122
#define GAME_PLAYER_START 0x128
#define GAME_DEMO_END     0x12E
#define GAME_COIN_SOUND   0x134
#define GAME_EYECATCH     0x114   /* header byte: 0 the BIOS shows the eye-catcher, 1 the game, 2 none */
/* return addresses in the BIOS area for game routines the HLE calls (handled in hle_instr_hook) */
#define HLE_RET_PLAYER_START 0xC0FF00
#define HLE_RET_DEMO_END     0xC0FF06
#define HLE_RET_COIN_SOUND   0xC0FF0C

#define RAM(a) ng->ram[(a) & 0x1FFFFF]

static uint8_t prev_in[2], rep_timer[2];
static uint8_t cdda_last_track;
static int cdda_mailbox = -1;   /* Z80 address of the CD-DA mailbox, -1 = none */

/* Like the BIOS: header byte $107 (without bit 7) 0/1 -> fixed address $FEF8, otherwise the word at $13A (0 =
   game uses no mailbox). */
static void cdda_mailbox_init(void)
{
    uint8_t v = ng->ram[0x107] & 0x7F;
    if (v <= 1) cdda_mailbox = 0xFEF8;
    else {
        uint16_t w = rd16(&ng->ram[0x13A]);
        cdda_mailbox = w ? w : -1;
    }
    if (ng->trace) port_log("CD-DA mailbox: %s%04X\n", cdda_mailbox < 0 ? "none " : "Z80 $", cdda_mailbox < 0 ? 0 : cdda_mailbox);
}

/* ---------- helpers ------------------------------------------------------ */
static void hle_restart(bool native_cpu);
static void hle_boot_cart(bool reset_cpu, bool native_cpu);
static uint8_t bcd(int v);

typedef enum { HLE_D0, HLE_D1, HLE_D2, HLE_D3, HLE_D4, HLE_D5, HLE_D6, HLE_D7,
               HLE_A0, HLE_A1, HLE_A2, HLE_A3, HLE_A4, HLE_A5, HLE_A6, HLE_A7 } HleReg;

static uint32_t cpu_reg(bool native_cpu, HleReg reg)
{
#ifndef NGL_AOT_ONLY_68K
    if (!native_cpu) return m68k_get_reg(NULL, M68K_REG_D0 + reg);
#endif
    return reg < HLE_A0 ? CPU.d[reg - HLE_D0] : CPU.a[reg - HLE_A0];
}

static void cpu_set_reg(bool native_cpu, HleReg reg, uint32_t value)
{
#ifndef NGL_AOT_ONLY_68K
    if (!native_cpu) { m68k_set_reg(M68K_REG_D0 + reg, value); return; }
#endif
    if (reg < HLE_A0) CPU.d[reg - HLE_D0] = value;
    else CPU.a[reg - HLE_A0] = value;
}

static void cpu_set_pc(bool native_cpu, uint32_t pc)
{
#ifndef NGL_AOT_ONLY_68K
    if (!native_cpu) { m68k_set_reg(M68K_REG_PC, pc); return; }
#endif
    CPU.pc = pc;
    ng_pc_hi = pc & 0xFF000000u;
}

static void cpu_set_sr(bool native_cpu, uint16_t sr)
{
#ifndef NGL_AOT_ONLY_68K
    if (!native_cpu) {
        ngl_mus_set_hle_sr(sr);
        return;
    }
#endif
    /* HLE writes do not complete a guest instruction. The dispatcher checks
       interrupts at the next boundary, just as on the interpreter path. */
    int sr_written = ng_sr_written;
    ng_set_sr(sr);
    ng_sr_written = sr_written;
}

static void cpu_set_stopped(bool native_cpu, bool stopped)
{
#ifndef NGL_AOT_ONLY_68K
    if (!native_cpu) { ngl_mus_set_stopped(stopped); return; }
#endif
    CPU.stopped = stopped;
}

static void do_rts(bool native_cpu)
{
    uint32_t sp = cpu_reg(native_cpu, HLE_A7);
    cpu_set_pc(native_cpu, bus_read32(sp));
    cpu_set_reg(native_cpu, HLE_A7, sp + 4);
}

static void do_rte(bool native_cpu)
{
    uint32_t sp = cpu_reg(native_cpu, HLE_A7);
    uint16_t sr = bus_read16(sp);
    uint32_t pc = bus_read32(sp + 2);
    /* Pop the exception frame from the supervisor stack before restoring S. */
    cpu_set_reg(native_cpu, HLE_A7, sp + 6);
    cpu_set_sr(native_cpu, sr);
    cpu_set_pc(native_cpu, pc);
}

static void enter_bios_user(bool native_cpu, uint32_t pc)
{
    cpu_set_sr(native_cpu, 0x2700);
    cpu_set_reg(native_cpu, HLE_A7, 0x10F300);
    cpu_set_pc(native_cpu, pc);
}

static void call_user(uint8_t request, bool native_cpu)
{
    RAM(BIOS_USER_REQUEST) = request;
    RAM(BIOS_SYSTEM_MODE) = 0x80;
    enter_bios_user(native_cpu, 0x122);
}

/* ---------- loading files ------------------------------------------------- */
static void apply_pat(const uint8_t *p, long n, int bank, uint32_t offset)
{
    uint16_t base = (uint16_t)((((uint32_t)bank << 20) | offset) >> 8);
    for (long i = 0; i + 10 <= n; i += 10) {
        uint16_t z = rd16(p + i);
        if (!z) break;
        uint16_t v[4];
        int cnt = (rd32(p + i + 6) != 0) ? 4 : 2;
        for (int k = 0; k < cnt; k++) {
            v[k] = (uint16_t)((uint16_t)(rd16(p + i + 2 + 2 * k) + base) >> 1);
            if (k & 1) v[k]--;
        }
        for (int k = 0; k < cnt; k++) {
            uint16_t za = (uint16_t)(z + 2 * k + (k >= 2 ? 1 : 0));
            ng->z80ram[za] = (uint8_t)v[k];
            ng->z80ram[(uint16_t)(za + 1)] = v[k] >> 8;
        }
    }
}

/* Target types as in the BIOS: 0 PRG (also .TXT), 1 FIX, 2 SPR, 3 Z80, 4 PCM, 5 PAT, 7 OBJ (=SPR), 8 = "A"
   variant (.ARG/.AIX/.APR/.A80/.ACM/.AAT/.AXT/.ABJ): copy into 68k RAM that the BIOS keeps as a cache for the
   file of the same name with the actual type. */
enum { T_PRG = 0, T_FIX = 1, T_SPR = 2, T_Z80 = 3, T_PCM = 4, T_PAT = 5, T_OBJ = 7, T_CACHE = 8 };

static int ext_type(const char *ext)
{
    static const char *names[] = { "PRG", "FIX", "SPR", "Z80", "PCM", "PAT", "", "OBJ" };
    for (int t = 0; t < 8; t++) if (names[t][0] && !strcasecmp(ext, names[t])) return t;
    if (!strcasecmp(ext, "TXT")) return T_PRG;
    return -1;
}

static int file_type(const char *name)
{
    const char *ext = strrchr(name, '.');
    ext = ext ? ext + 1 : "";
    int t = ext_type(ext);
    if (t >= 0) return t;
    if (strlen(ext) == 3 && (ext[0] == 'A' || ext[0] == 'a')) {
        static const char *cache_ext[] = { "RG", "IX", "PR", "80", "CM", "AT", "XT", "BJ" };
        for (int k = 0; k < 8; k++) if (!strcasecmp(ext + 1, cache_ext[k])) return T_CACHE;
    }
    return -1;
}

/* cache of type-8 files: base name + last two characters of the extension -> RAM copy */
typedef struct { char base[16]; char tail[3]; uint32_t ram; long size; } CacheEnt;
static CacheEnt cache_tab[32]; static int ncache;

static void cache_add(const char *name, uint32_t ram, long size)
{
    const char *dot = strrchr(name, '.');
    if (!dot || ncache >= 32) return;
    CacheEnt *c = NULL;
    for (int i = 0; i < ncache; i++)
        if (!strncasecmp(cache_tab[i].base, name, (size_t)(dot - name)) && cache_tab[i].base[dot - name] == 0 &&
            !strcasecmp(cache_tab[i].tail, dot + 2)) c = &cache_tab[i];
    if (!c) c = &cache_tab[ncache++];
    snprintf(c->base, sizeof c->base, "%.*s", (int)(dot - name), name);
    snprintf(c->tail, sizeof c->tail, "%s", dot + 2);
    c->ram = ram; c->size = size;
}

static CacheEnt *cache_find(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot || strlen(dot) != 4) return NULL;
    for (int i = 0; i < ncache; i++)
        if (strlen(cache_tab[i].base) == (size_t)(dot - name) && !strncasecmp(cache_tab[i].base, name, (size_t)(dot - name)) &&
            !strcasecmp(cache_tab[i].tail, dot + 2)) return &cache_tab[i];
    return NULL;
}

/* .OBJ: run-length encoded sprite data, unpacked as in the CD BIOS ($C09E64, verified with REA/Rizin): one
   block per 2 KB sector. d7 = first longword (0: empty); then d7.w+1 elements (dbra counts only the low
   word): copy a longword; if it was 0, a longword n follows and n.w more zero longwords. Target: sprite RAM
   from bank*1 MiB + offset, continuous across sectors (no bank switch as with SPR). Returns the end (offset). */
static uint32_t obj_unpack(int bank, uint32_t offset, const uint8_t *src, long size)
{
    uint32_t d = (uint32_t)(bank & 3) * 0x100000 + offset;
    for (long sec = 0; sec < size; sec += 0x800) {
        long p = sec, end = sec + 0x800 < size ? sec + 0x800 : size;
#define RD32(q) ((q) + 4 <= end ? (uint32_t)src[q] << 24 | (uint32_t)src[(q) + 1] << 16 | (uint32_t)src[(q) + 2] << 8 | src[(q) + 3] : 0u)
        uint32_t d7 = RD32(p); p += 4;
        if (!d7) continue;
        for (uint32_t k = 0; k <= (d7 & 0xFFFF) && p + 4 <= end; k++) {
            uint32_t v = RD32(p); p += 4;
            for (int b = 0; b < 4; b++) ng->spr[(d + (uint32_t)b) & 0x3FFFFF] = (uint8_t)(v >> (24 - 8 * b));
            d += 4;
            if (v == 0) {
                uint32_t n = RD32(p) & 0xFFFF; p += 4;
                for (uint32_t z = 0; z < n; z++, d += 4)
                    for (int b = 0; b < 4; b++) ng->spr[(d + (uint32_t)b) & 0x3FFFFF] = 0;
            }
        }
#undef RD32
    }
    return d;
}

/* Writes a block into the target memory. Offsets in units of the 68k upload window (byte-wide targets
   FIX/Z80/PCM: offset/2). */
static void write_area(int type, int bank, uint32_t offset, const uint8_t *src, long size)
{
    switch (type) {
    case T_OBJ: obj_unpack(bank, offset, src, size); break;
    case T_PRG: case T_CACHE: for (long i = 0; i < size; i++) ng->ram[(offset + i) & 0x1FFFFF] = src[i]; break;
    case T_FIX: for (long i = 0; i < size; i++) ng->fix[((offset >> 1) + i) & 0x1FFFF] = src[i]; break;
    case T_SPR: {
        uint32_t d = (uint32_t)(bank & 3) * 0x100000 + offset;
        for (long i = 0; i < size; i++) ng->spr[(d + i) & 0x3FFFFF] = src[i];
        break;
    }
    case T_Z80: for (long i = 0; i < size; i++) ng->z80ram[((offset >> 1) + i) & 0xFFFF] = src[i]; break;
    case T_PCM: {
        uint32_t d = (uint32_t)(bank & 1) * 0x80000 + (offset >> 1);
        for (long i = 0; i < size; i++) ng->pcm[(d + i) & 0xFFFFF] = src[i];
        break;
    }
    case T_PAT: apply_pat(src, size, bank, offset); break;
    }
}

bool hle_load_file(const char *name, int bank, uint32_t offset)
{
    long size = disc_file_size(name);
    static uint8_t buf[0x400000];
    int type = file_type(name);
    if (size < 0) {
        CacheEnt *c = cache_find(name);   /* like the BIOS: serve from the RAM copy of a type-8 file */
        if (!c || type < 0) { port_log("HLE: file %s missing\n", name); return false; }
        size = c->size;
        for (long i = 0; i < size; i++) buf[i] = ng->ram[(c->ram + i) & 0x1FFFFF];
        if (ng->trace) port_log("HLE: %s from RAM cache $%06x\n", name, c->ram);
        write_area(type, bank, offset, buf, size);
        if (type == T_PRG) recomp_on_load(name, offset, buf, (size_t)size);   /* activate the module here too */
        return true;
    }
    if (size > (long)sizeof buf) size = sizeof buf;
    disc_read_file(name, buf, size);
    if (ng->trace) port_log("HLE: lade %-12s bank=%d off=%06x size=%06lx\n", name, bank, offset, size);
    if (type < 0) { port_log("HLE: unknown file type %s\n", name); return false; }
    write_area(type, bank, offset, buf, size);
    if (type == T_CACHE) cache_add(name, offset, size);
    /* program files and type-8 copies in 68k RAM (.ACM etc.: Double Dragon executes code there) */
    if (type == T_PRG || type == T_CACHE) recomp_on_load(name, offset, buf, (size_t)size);
    return true;
}

/* Load list in RAM (like the BIOS): name NUL-terminated (upper case, .OBJ -> .SPR), bank byte, round up to an
   even address, offset (32 bits). Ends at an empty name. */
static void cd_ready(void)
{
    RAM(0x10F6D9) = 1;   /* BIOS: drive ready / loading finished */
    RAM(0x10F6C3) = 1;
}

/* The BIOS counts, while it reads, the drive status reports whose position agrees with the expected one:
   $10FE84 counts reports, $10FE85 the agreeing ones (both cleared when a read starts, BIOS $EB8A). A drive
   that reads correctly leaves $10FE85 non-zero. Last Blade 2 checks this after every 8th load list (game code
   $28468) and shows "DISK I/O ERROR (ID = 0003)" when a test load of 000000CN.PRG leaves it at zero. */
#define BIOS_READ_REPORTS 0x10FE84
#define BIOS_READ_GOOD    0x10FE85

/* screen: $C00552 (with loading screen). The CD BIOS shows its loading screen when a file of the list is
   not in its RAM cache ($C0D99C) and, when the load ends, restores the screen it saved and turns FIX,
   sprites and video on ($C0DC3A -> $C0DAEC -> $C0DB46). Games rely on it: Karnov's Revenge turns the
   sprites off ($C00570, d0 = 5) before it loads a stage and only turns them on again after a pause. Without
   a drawn loading screen there is nothing to restore; the layers are turned on as the BIOS leaves them. */
static void layer_control(uint32_t d0);
static void load_file_list(uint32_t a0, bool screen)
{
    bool from_disc = false;
    RAM(BIOS_READ_REPORTS) = 1;
    RAM(BIOS_READ_GOOD) = 1;
    for (int guard = 0; guard < 128 && bus_read8(a0); guard++) {
        char name[32];
        int k = 0;
        uint8_t c;
        while ((c = bus_read8(a0++)) != 0)
            if (k < 31) name[k++] = (char)(c >= 'a' ? c - 0x20 : c);
        name[k] = 0;
        char *semi = strchr(name, ';');          /* ignore the ISO version suffix ";1" */
        if (semi) { *semi = 0; k = (int)(semi - name); }
        if (k >= 4 && !strcmp(name + k - 4, ".OBJ")) strcpy(name + k - 4, ".SPR");
        int bank = bus_read8(a0++);
        a0 = (a0 + 1) & ~1u;
        uint32_t off = bus_read32(a0);
        a0 += 4;
        from_disc = from_disc || disc_file_size(name) >= 0;
        hle_load_file(name, bank, off);
    }
    cd_ready();
    if (screen && from_disc) layer_control(7);
}

/* $C00546: upload a memory block. Parameters: $10FEDA type, $10FEDB bank, $10FEF4 target offset, $10FEF8
   source address, $10FEFC length. Offset/bank are advanced. */
static void upload_block(void)
{
    int type = RAM(0x10FEDA) & 0x0F;
    int bank = RAM(0x10FEDB);
    uint32_t off = rd32(&ng->ram[0x10FEF4 & 0x1FFFFF]);
    uint32_t src = rd32(&ng->ram[0x10FEF8 & 0x1FFFFF]);
    uint32_t len = rd32(&ng->ram[0x10FEFC & 0x1FFFFF]);
    if (ng->trace) port_log("HLE: Upload typ=%d bank=%d off=%06x src=%06x len=%06x\n", type, bank, off, src, len);
    static uint8_t tmp[0x100000];
    if (len > sizeof tmp) len = sizeof tmp;
    for (uint32_t i = 0; i < len; i++) tmp[i] = bus_read8(src + i);
    write_area(type, bank, off, tmp, (long)len);
    off += len;
    if (type == T_SPR || type == T_OBJ) {
        while (off >= 0x100000) { off -= 0x100000; bank++; }
        RAM(0x10FEDB) = (uint8_t)bank;
        ng->spr_bank = (uint8_t)bank;
    }
    wr32(&ng->ram[0x10FEF4 & 0x1FFFFF], off);
}

/* ---------- cartridge BIOS functions that CD games use too -------------- */
static void vram_fill(uint16_t addr, uint16_t val, int count)
{
    bus_write16(0x3C0004, 1);
    bus_write16(0x3C0000, addr);
    for (int i = 0; i < count; i++) bus_write16(0x3C0002, val);
}

/* $C004C2: FIX layer clear. CD BIOS (neocd_z $C0923C) from $701E; cartridge BIOS (AES neo-epo $C169A0, MVS
   sp-s2 $C1835E, identical) from $7020: $FF in $7020-$74DF, $20 in $74E0-$74FF and $7000-$701F (columns 0 and
   39), leaving d0.w = $0020, d1.w = $FFFF, a0 = $3C0002. */
static void fix_clear(bool native_cpu)
{
    if (ng->sys == SYS_AES) {
        vram_fill(0x7020, 0x00FF, 0x4C0);
        for (int i = 0; i < 0x20; i++) bus_write16(0x3C0002, 0x0020);
        vram_fill(0x7000, 0x0020, 0x20);
        uint32_t d0 = cpu_reg(native_cpu, HLE_D0);
        cpu_set_reg(native_cpu, HLE_D0, (d0 & 0xFFFF0000u) | 0x0020);
        cpu_set_reg(native_cpu, HLE_D1, cpu_reg(native_cpu, HLE_D1) | 0xFFFF);
        cpu_set_reg(native_cpu, HLE_A0, 0x3C0002);
        return;
    }
    vram_fill(0x701E, 0x00FF, 0x4C0);
    for (int i = 0; i < 0x20; i++) bus_write16(0x3C0002, 0x0020);
    vram_fill(0x6FFE, 0x0020, 0x20);
}

/* $C004C8: all sprites off, with the registers the BIOS leaves behind (games rely on them: KOF 2000 divides
   d0 with only its low byte loaded, and with a stale upper word its demo crashed after the title).
   Cartridge BIOS (AES neo-epo $C169DC, MVS sp-s2 $C1839A, identical): SCB2 $0FFF, SCB3 0, SCB4 $BE00, then
   $00FF into VRAM $0000-$003E (modulo 2); d0 = $000000FF, d1 = $0000FFFF, a0 = $3C0002.
   CD BIOS (neocd_z $C091C8): SCB2 $0FFF, SCB3 0, SCB4 $B000; d0.w = $B000, d7.w = $FFFF, a0 = $3C0002. */
static void lsp_1st(bool native_cpu)
{
    vram_fill(0x8000, 0x0FFF, 0x200);
    vram_fill(0x8200, 0x0000, 0x200);
    if (ng->sys == SYS_AES) {
        vram_fill(0x8400, 0xBE00, 0x200);
        bus_write16(0x3C0000, 0x0000);
        bus_write16(0x3C0004, 2);
        for (int i = 0; i < 0x20; i++) bus_write16(0x3C0002, 0x00FF);
        cpu_set_reg(native_cpu, HLE_D0, 0xFF);
        cpu_set_reg(native_cpu, HLE_D1, 0xFFFF);
    } else {
        vram_fill(0x8400, 0xB000, 0x200);
        uint32_t d0 = cpu_reg(native_cpu, HLE_D0);
        uint32_t d7 = cpu_reg(native_cpu, HLE_D7);
        cpu_set_reg(native_cpu, HLE_D0, (d0 & 0xFFFF0000u) | 0xB000);
        cpu_set_reg(native_cpu, HLE_D7, d7 | 0xFFFF);
    }
    cpu_set_reg(native_cpu, HLE_A0, 0x3C0002);
}

/* $C004CE MESS_OUT: processes the pointer list $10FF00..[$10FDBE]. Every command list consists of pairs
   (parameter, command). See docs/bios-hle.md. */
static uint32_t mo_fmt;              /* bit 16: count mode, bit 17: word data, low word: end code/count */
static uint16_t mo_addr;
static uint32_t mo_src;              /* data pointer of the last output */

static void mo_put(uint16_t w) { bus_write16(0x3C0002, w); }

static void mo_output(void)
{
    if (mo_fmt & 0x20000) {          /* word data */
        uint16_t endc = (uint16_t)mo_fmt;
        if (mo_fmt & 0x10000) { uint16_t n = endc; do { mo_put(bus_read16(mo_src)); mo_src += 2; } while (--n); }
        else for (;;) { uint16_t w = bus_read16(mo_src); mo_src += 2; if (w == endc) break; mo_put(w); }
    } else {                         /* byte data, upper byte from the format */
        uint16_t hi = (uint16_t)(mo_fmt & 0xFF00);
        uint8_t endc = (uint8_t)mo_fmt;
        if (mo_fmt & 0x10000) { uint8_t n = endc; do { mo_put(hi | bus_read8(mo_src++)); } while (--n); }
        else for (;;) { uint8_t b = bus_read8(mo_src++); if (b == endc) break; mo_put(hi | b); }
    }
}

static uint32_t mo_text(uint32_t a, uint8_t pal, bool mapped)
{
    for (int row = 0; row < 2; row++) {
        uint16_t hi = (uint16_t)((pal << 8) + row * 0x100);
        uint32_t p = a;
        for (;;) {
            uint8_t c = bus_read8(p++);
            if (c == 0xFF) break;
            if (!mapped || (c >= 0x20 && c < 0x60) || c >= 0x80) { mo_put((uint16_t)(hi | c)); continue; }
            uint8_t c2 = (uint8_t)((c < 0x20 ? c : c - 0x40) + 0x80);
            uint16_t w = (uint16_t)(hi | c2);
            uint16_t out = w & 0xF0FF;
            if (!(w & 0x100)) out = (uint16_t)((out & 0xFF00) | ((out + 0x40) & 0xFF));
            mo_put(out);
        }
        if (row == 0) { mo_addr++; bus_write16(0x3C0000, mo_addr); }
        else a = p;
    }
    return (a + 1) & ~1u;
}

static void mess_out(void)
{
    if (RAM(0x10FDC2)) return;
    RAM(0x10FDC2) = 1;
    uint32_t stack = 0x10FECA;
    uint32_t a0 = 0x10FF00;
    while (a0 < rd32(&ng->ram[0x10FDBE & 0x1FFFFF])) {
        uint32_t ptr = bus_read32(a0); a0 += 4;
        uint32_t a1 = ptr ? ptr : a0;
        for (int guard = 0; guard < 100000; guard++) {
            uint8_t par = bus_read8(a1), cmd = bus_read8(a1 + 1);
            a1 += 2;
            if (cmd >= 14) { a0 = 0xFFFFFFFF; break; }
            if (cmd == 0) { if (!ptr) a0 = a1; break; }
            switch (cmd) {
            case 1: mo_fmt = (uint32_t)par << 16 | bus_read16(a1); a1 += 2; break;
            case 2: bus_write16(0x3C0004, (uint16_t)(int16_t)(int8_t)par); break;
            case 3: mo_addr = bus_read16(a1); a1 += 2; bus_write16(0x3C0000, mo_addr); break;
            case 4: mo_src = bus_read32(a1); a1 += 4; mo_output(); break;
            case 5: mo_addr = (uint16_t)(mo_addr + bus_read16(a1)); a1 += 2; bus_write16(0x3C0000, mo_addr); break;
            case 6: mo_output(); break;
            case 7: mo_src = a1; mo_output(); a1 = (mo_src + 1) & ~1u; break;
            case 8: bus_write16(0x3C0004, 0x20); a1 = mo_text(a1, par, false); break;
            case 9: bus_write16(0x3C0004, 0x20); a1 = mo_text(a1, par, true); break;
            case 10: { uint32_t t = bus_read32(a1); a1 += 4; bus_write32(stack, a1); stack += 4; a1 = t; break; }
            case 11: stack -= 4; a1 = bus_read32(stack); break;
            case 12: { uint16_t w = bus_read16(a1); a1 += 2; uint8_t n = par; do mo_put(w); while (--n); break; }
            case 13: { uint16_t w = bus_read16(a1); a1 += 2; uint8_t n = par;
                       do { mo_put(w); w = (uint16_t)((w & 0xFF00) | ((w + 1) & 0xFF)); } while (--n); break; }
            }
        }
    }
    wr32(&ng->ram[0x10FDBE & 0x1FFFFF], 0x10FF00);
    wr32(&ng->ram[0x10FEC6 & 0x1FFFFF], 0x10FECA);
    RAM(0x10FDC2) = 0;
}

/* $C00570: layer control, d0 bit 0 = FIX on, bit 1 = sprites on, bit 2 = video on */
static void layer_control(uint32_t d0)
{
    ng->fix_disable = !(d0 & 1);
    ng->spr_disable = !(d0 & 2);
    ng->video_enable = (d0 & 4) != 0;
}

static bool load_ipl(void)
{
    static char txt[4096];
    long n = disc_read_file("IPL.TXT", (uint8_t *)txt, sizeof txt - 1);
    if (n <= 0) return false;
    txt[n] = 0;
    for (char *line = strtok(txt, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        char name[32]; int bank = 0; unsigned off = 0;
        char *c1 = strchr(line, ','); if (!c1) continue;
        char *c2 = strchr(c1 + 1, ','); if (!c2) continue;
        snprintf(name, sizeof name, "%.*s", (int)(c1 - line), line);
        bank = (int)strtol(c1 + 1, NULL, 16);
        off = (unsigned)strtoul(c2 + 1, NULL, 16);
        hle_load_file(name, bank, off);
    }
    return true;
}

/* ---------- arcade mode (MVS) ---------------------------------------------------
 * Follows the MVS BIOS sp-s2 (read with the disassembler, docs/bios-hle.md "MVS"): credits in backup RAM
 * $D00034, coins counted by SYSTEM_IO, start only with credits (or free play), a coin during the demo ends it
 * and shows the title (USER request 3) with the game start compulsion timer, the game's backup data (header
 * $10E pointer, $112 size) is restored at boot and saved at SYSTEM_RETURN. One cartridge slot, no BIOS menus,
 * no memory card handling of the MVS BIOS, no SYSTEM_HOW_TO_PLAY screen. */
static uint8_t mvs_delay;        /* $10FEE1: frames after a USER call before starts and coins count ($BE1) */
static uint8_t mvs_forced;       /* compulsion timer started the game ($BE0) */
static uint8_t mvs_coin_sounds;  /* coins whose COIN_SOUND is still due ($BE2) */
static uint8_t mvs_prev_coin;
static uint8_t mvs_coin_count[2];/* coins inserted towards the next credit, per slot */
static uint8_t mvs_game_started; /* BIOS state 3 ($10FD81): PLAYER_START or CREDIT_DOWN went through */
static uint8_t mvs_slot[0x10000];/* the slot's backup data as the backup RAM keeps it (and the file on disk) */
static uint32_t mvs_slot_size;   /* 0 = none yet */
static bool mvs_warm;            /* next boot is a watchdog reset: backup RAM and credits stay */
static unsigned wd_lines;        /* raster lines since the 68000 last wrote $300001 */

static uint8_t bcd_add(uint8_t a, uint8_t b)   /* BCD, saturates at 99 like the BIOS */
{
    int v = (a >> 4) * 10 + (a & 15) + (b >> 4) * 10 + (b & 15);
    return v > 99 ? 0x99 : bcd(v);
}
static uint8_t bcd_sub(uint8_t a, uint8_t b, bool *borrow)
{
    int v = (a >> 4) * 10 + (a & 15) - ((b >> 4) * 10 + (b & 15));
    if (borrow) *borrow = v < 0;
    return v < 0 ? 0 : bcd(v);
}

static void mvs_backup_path(char *out, size_t n)
{
    snprintf(out, n, "%s/mvs/%s.bin", ng->save_dir, ngl_game_name[0] ? ngl_game_name : "game");
}

/* the game's backup data in work RAM: pointer at $10E, size at $112 (BIOS $C12350/$C12442) */
static bool mvs_backup_area(uint32_t *addr, uint32_t *size)
{
    *addr = rd32(&ng->ram[0x10E]) & 0xFFFFFF;
    *size = rd16(&ng->ram[0x112]);
    return *size && *addr >= 0x100000 && *addr + *size <= 0x110000;
}

/* BIOS $C12322 copies it to the slot's backup RAM at every SYSTEM_RETURN (the game may do it itself, e.g.
   kof97 $AE1C before it waits for the watchdog). Here: the copy in mvs_slot, and a file per game (written
   only when it changed). */
static void mvs_save_backup(void)
{
    uint32_t a, n;
    if (ngl_quiet || !mvs_backup_area(&a, &n)) return;
    memcpy(mvs_slot, &ng->ram[a & 0x1FFFFF], n);
    mvs_slot_size = n;
    if (!ng->save_dir[0]) return;
    char p[700];
    mvs_backup_path(p, sizeof p);
    static uint8_t old[0x10000];
    FILE *f = fopen(p, "rb");
    if (f) {
        size_t got = fread(old, 1, sizeof old, f);
        fclose(f);
        if (got == n && !memcmp(old, mvs_slot, n)) return;
    }
    plat_mkdir(ng->save_dir);
    char d[620]; snprintf(d, sizeof d, "%s/mvs", ng->save_dir); plat_mkdir(d);
    char tmp[720]; snprintf(tmp, sizeof tmp, "%s.tmp", p);
    f = fopen(tmp, "wb");
    if (!f) return;
    bool ok = fwrite(mvs_slot, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    if (ok && plat_rename(tmp, p) == 0) { if (ng->trace) port_log("MVS: backup data saved (%u bytes)\n", n); }
    else remove(tmp);
}

/* BIOS $C1241E: restore it when the slot starts; false if there is none yet (the game then gets USER request
   0, which initialises it, as on a fresh MVS) */
static bool mvs_load_backup(void)
{
    uint32_t a, n;
    if (!mvs_backup_area(&a, &n)) return false;
    if (mvs_slot_size != n && ng->save_dir[0]) {   /* first start of this session: from the file */
        char p[700];
        mvs_backup_path(p, sizeof p);
        FILE *f = fopen(p, "rb");
        if (f) {
            size_t got = fread(mvs_slot, 1, sizeof mvs_slot, f);
            fclose(f);
            if (got == n) mvs_slot_size = n;
            else port_log("MVS: %s has %zu bytes, the game expects %u - ignored\n", p, got, n);
        }
    }
    if (mvs_slot_size != n) return false;
    memcpy(&ng->ram[a & 0x1FFFFF], mvs_slot, n);
    return true;
}

/* backup RAM after the BIOS's factory initialisation ($C12606): signature, coin settings from $C1F000 (slot 1:
   1 coin 1 credit, slot 2: 1 coin 2 credits, compulsion 30 s), no credits */
static void mvs_init_sram(void)
{
    static const uint8_t defaults[13] = { 1, 1, 1, 2, 1, 1, 1, 3, 0, 0, 0x30, 0x3B, 0 };
    memset(ngl_sram, 0, sizeof ngl_sram);
    memcpy(&ngl_sram[0x10], "BACKUP RAM OK !\x80", 16);
    memcpy(&ngl_sram[SRAM_COIN1], defaults, sizeof defaults);
    mvs_coin_count[0] = mvs_coin_count[1] = 0;
}

/* arcade mode: the watchdog resets the board when the 68000 has not written $300001 for 8 frames (3244030
   master clocks, as in Geolith: 2112 lines). The backup RAM keeps the slot's data and the credits; the BIOS
   then starts the game without USER request 0. Geolith resets the same way. The HLE BIOS kicks it where the
   BIOS writes $300001 (VBlank $C1164E, SYSTEM_RETURN $C112EA). Home mode: no watchdog (unchanged). */
void hle_watchdog_kick(void) { wd_lines = 0; }

bool hle_watchdog_line(void)
{
    if (!ngl_mvs || ng->sys != SYS_AES || ++wd_lines < 8 * LINES_PER_FRAME) return false;
    wd_lines = 0;
    if (ngl_quiet) return false;
    port_log("MVS: watchdog reset (frame %llu)\n", (unsigned long long)ng->frame);
    mvs_save_backup();
    mvs_warm = true;
    hle_boot_cart(true, recomp_active());
    return true;
}

static bool mvs_credits(void) { return ngl_sram[SRAM_CREDITS] || ngl_sram[SRAM_CREDITS + 1]; }

static void mvs_set_credits(int station, uint8_t amount)
{
    ngl_sram[SRAM_CREDITS + station] = amount;
    if (ngl_ftc1b) ngl_sram[SRAM_CREDITS + 2 + station] = amount;
}

/* coins ($C12768/$C128A6): each slot counts coins up to its "coins needed" and then adds its credits; the
   compulsion timer restarts and COIN_SOUND is due once per coin. Free play counts coins as well. */
static void mvs_coins(void)
{
    uint8_t now = ngl_in_coin & 3, pressed = (uint8_t)(now & ~mvs_prev_coin);
    mvs_prev_coin = now;
    for (int k = 0; k < 2; k++) {
        if (!(pressed & (1 << k))) continue;
        const uint8_t *set = &ngl_sram[SRAM_COIN1 + 2 * k];
        if (++mvs_coin_count[k] >= set[0]) {
            mvs_coin_count[k] = 0;
            int station = ngl_ftc1b ? k : 0;
            mvs_set_credits(station, bcd_add(ngl_sram[SRAM_CREDITS + station], set[1]));
        }
        RAM(BIOS_COMP_TIMER) = ngl_sram[SRAM_COMPULSION];
        RAM(BIOS_COMP_TIMER + 1) = ngl_sram[SRAM_COMPULSION + 1];
        mvs_coin_sounds++;
        if (ng->trace) port_log("MVS: coin %d, credits %02x (frame %llu)\n", k + 1,
                                ngl_sram[SRAM_CREDITS + (ngl_ftc1b ? k : 0)], (unsigned long long)ng->frame);
    }
}

/* which players may start ($C1177A): bit 0 P1, bit 1 P2. On the title P2's start begins a game for two;
   without free play the credits must cover it. */
static uint8_t mvs_start_filter(uint8_t want)
{
    static const uint8_t need[4] = { 2, 1, 1, 2 }, grant[8] = { 3, 1, 2, 3, 0, 0, 0, 0 };
    int i = want & 3;
    if (!i) return 0;
    if (ngl_ftc1b) {   /* sp-45 $C108C8 checks the two stations independently */
        if (!ngl_free_play) {
            if (!ngl_sram[SRAM_CREDITS]) i &= ~1;
            if (!ngl_sram[SRAM_CREDITS + 1]) i &= ~2;
        }
        return (uint8_t)i;
    }
    if ((i & 2) && RAM(BIOS_USER_MODE) == 1) i = 0;
    if (!ngl_free_play && ngl_sram[SRAM_CREDITS] < need[i]) i += 4;
    return grant[i];
}

/* after PLAYER_START ($C11756/$C12912): one credit per started player, unless free play */
static void mvs_after_player_start(void)
{
    uint8_t f = RAM(BIOS_START_FLAG);
    if (!(f & 0x0F)) return;
    mvs_delay = 1;
    mvs_game_started = 1;
    RAM(BIOS_COMP_TIMER) = RAM(BIOS_COMP_TIMER + 1) = 0;
    mvs_forced = 0;
    if (!ngl_free_play)
        for (int p = 0; p < 2; p++)
            if (f & (1 << p)) {
                int station = ngl_ftc1b ? p : 0;
                if (ngl_ftc1b && !ngl_sram[SRAM_CREDITS + station]) station ^= 1;
                mvs_set_credits(station, bcd_sub(ngl_sram[SRAM_CREDITS + station], 1, NULL));
            }
    ngl_sram_locked = true;   /* $C12912 ends with $C121C6 */
}

/* CREDIT_CHECK ($C117CE): clears the request of a player the credits do not cover. Free play: unchanged. */
static void mvs_credit_check(void)
{
    RAM(BIOS_CREDIT_DEC + 2) = RAM(BIOS_CREDIT_DEC + 3) = 0;
    if (ngl_free_play) return;
    if (ngl_ftc1b) {   /* sp-45 $C10904: one credit balance per station */
        for (int p = 0; p < 2; p++)
            if (ngl_sram[SRAM_CREDITS + p] < RAM(BIOS_CREDIT_DEC + p)) RAM(BIOS_CREDIT_DEC + p) = 0;
        return;
    }
    uint8_t c = ngl_sram[SRAM_CREDITS];
    bool borrow;
    if (RAM(BIOS_USER_MODE) == 1 && !RAM(BIOS_CREDIT_DEC)) {   /* title: P2 alone asks for a game for two */
        uint8_t d = bcd_add(RAM(BIOS_CREDIT_DEC + 1), RAM(BIOS_CREDIT_DEC + 1));
        bcd_sub(c, d, &borrow);
        if (borrow) RAM(BIOS_CREDIT_DEC + 1) = 0;
        return;
    }
    for (int p = 0; p < 2; p++) {
        c = bcd_sub(c, RAM(BIOS_CREDIT_DEC + p), &borrow);
        if (borrow) RAM(BIOS_CREDIT_DEC + p) = 0;
    }
}

/* CREDIT_DOWN ($C11820/$C1299A): subtracts the requested credits (not with free play) */
static void mvs_credit_down(void)
{
    if (ng->trace) port_log("HLE MVS: CREDIT_DOWN %02x/%02x credits %02x (frame %llu)\n", RAM(BIOS_CREDIT_DEC),
                            RAM(BIOS_CREDIT_DEC + 1), ngl_sram[SRAM_CREDITS], (unsigned long long)ng->frame);
    mvs_forced = 0;
    mvs_game_started = 1;
    ngl_sram_locked = true;   /* $C1299A ends with $C121C6 */
    if (ngl_free_play) return;
    for (int p = 0; p < 2; p++)
        if (RAM(BIOS_CREDIT_DEC + p)) {
            int station = ngl_ftc1b ? p : 0;
            mvs_set_credits(station, bcd_sub(ngl_sram[SRAM_CREDITS + station], RAM(BIOS_CREDIT_DEC + p), NULL));
        }
}

/* calls a game routine from inside a BIOS call: it returns to ret (an HLE address), which finishes the BIOS
   call; the stack still holds the caller's return address for the final RTS */
static void call_game(bool native_cpu, uint32_t entry, uint32_t ret)
{
    uint32_t sp = cpu_reg(native_cpu, HLE_A7) - 4;
    bus_write32(sp, ret);
    cpu_set_reg(native_cpu, HLE_A7, sp);
    cpu_set_pc(native_cpu, entry);
}

/* ---------- input (SYSTEM_IO) ----------------------------------------------- */
static void update_player(int p, uint8_t cur)
{
    uint32_t base = BIOS_P1STATUS + 6 * p;
    uint8_t prev = prev_in[p];
    RAM(base + 0) = 1;                     /* standard joystick */
    RAM(base + 1) = prev;                  /* PREVIOUS */
    RAM(base + 2) = cur;                   /* CURRENT */
    RAM(base + 3) = (uint8_t)(cur & ~prev);/* CHANGE */
    uint8_t rep = (uint8_t)(cur & ~prev);
    if (cur && cur == prev) {
        if (++rep_timer[p] >= 16) { rep = cur; rep_timer[p] = 12; }
    } else rep_timer[p] = 0;
    RAM(base + 4) = rep;                   /* REPEAT */
    RAM(base + 5) = rep_timer[p];          /* TIMER */
    prev_in[p] = cur;
}

static uint8_t ftc1b_read_inputs(void)
{
    uint8_t start = 0;
    for (unsigned pair = 0; pair < 2; pair++) {
        bus_write8(0x380001, (uint8_t)pair);
        start |= (uint8_t)((~bus_read8(0x380000) & 0x05) << (pair * 4));
        for (unsigned side = 0; side < 2; side++) {
            uint32_t base = BIOS_P1STATUS + 6 * (2 * pair + side);
            uint8_t prev = RAM(base + 2), cur = (uint8_t)~bus_read8(0x300000 + 0x40000 * side);
            uint8_t timer = RAM(base + 5), repeat = cur;
            /* sp-45 $C176A4: the repeat timer starts at 16, then reloads at 8. */
            if (cur != prev) timer = 16;
            else if ((int8_t)--timer < 0) timer = 8;
            else repeat = 0;
            RAM(base + 1) = prev;
            RAM(base + 2) = cur;
            RAM(base + 3) = (uint8_t)(cur & ~prev);
            RAM(base + 4) = repeat;
            RAM(base + 5) = timer;
        }
    }
    bus_write8(0x380001, 0);
    return start;
}

/* controllers and start/select (first half of SYSTEM_IO); arcade mode: coins as well */
static void read_inputs(void)
{
    /* Cartridge SYSTEM_IO starts by advancing the 32-bit BIOS frame counter
       (sp-s2 $C11680, neo-epo $C113B4). Games can use its low byte as a random stride. */
    if (ng->sys == SYS_AES) {
        uint8_t *counter = &ng->ram[0x10FE88];
        wr32(counter, rd32(counter) + 1);
    }
    uint8_t st = ng->in_status;
    if (ngl_ftc1b) {
        st = ftc1b_read_inputs();
        RAM(BIOS_STATCHANGE_RAW) = (uint8_t)(st & ~RAM(BIOS_STATCURNT_RAW));
    } else {
        update_player(0, ng->in_p1);
        update_player(1, ng->in_p2);
        if (ngl_mvs) st &= ST_P1START | ST_P2START;   /* an MVS has no select buttons */
    }
    uint8_t old = RAM(BIOS_STATCURNT_RAW);
    RAM(BIOS_STATCURNT) = st;
    RAM(BIOS_STATCHANGE) = (uint8_t)(st & ~old);
    RAM(BIOS_STATCURNT_RAW) = st;
    if (ngl_mvs) {
        mvs_coins();
        /* $C126B4 unlocks the backup RAM for the credits and locks it again at the end ($C121C6). Games depend
           on it: kof95/kof97 init their backup data in USER request 0, and a write to $D00100 that would show
           the "original SNK boards only" warning lands only after the BIOS VBlank locked the RAM again. */
        ngl_sram_locked = true;
    }
}

/* arcade mode, second half of SYSTEM_IO ($C11696): starts, the compulsion timer and the switch from the demo
   to the title. Returns true if it jumped to a game routine (which returns to the HLE). */
static bool mvs_system_io_tail(bool native_cpu)
{
    if (mvs_delay) { mvs_delay--; return false; }
    if (!(RAM(BIOS_SYSTEM_MODE) & 0x80)) return false;
    uint8_t mode = RAM(BIOS_USER_MODE);
    if (mode) {
        uint8_t ch = RAM(BIOS_STATCHANGE), want = (uint8_t)((ch & ST_P1START ? 1 : 0) | (ch & ST_P2START ? 2 : 0));
        if (!want && mode == 1 && mvs_credits() && !ngl_sram[SRAM_NO_COMPULSION] && RAM(BIOS_COMP_TIMER)) {
            /* title: count the compulsion time down (BCD seconds, 60 frames each); at 0 the game starts */
            if ((int8_t)--RAM(BIOS_COMP_TIMER + 1) < 0) {
                RAM(BIOS_COMP_TIMER + 1) = 0x3B;
                RAM(BIOS_COMP_TIMER) = bcd_sub(RAM(BIOS_COMP_TIMER), 1, NULL);
                if (!RAM(BIOS_COMP_TIMER)) { mvs_forced = 1; want = ngl_sram[SRAM_CREDITS] ? 1 : 2; }
            }
        }
        if (want) {
            uint8_t f = mvs_start_filter(want);
            RAM(BIOS_START_FLAG) = f;
            if (f) {
                if (ng->trace) port_log("HLE MVS: PLAYER_START flag=%d mode=%d credits=%02x (frame %llu)\n", f, mode,
                                        ngl_sram[SRAM_CREDITS], (unsigned long long)ng->frame);
                call_game(native_cpu, GAME_PLAYER_START, HLE_RET_PLAYER_START);
                return true;
            }
        }
    }
    /* a coin during the demo ($C1183C): DEMO_END, then the title (USER request 3) */
    if (mode == 1 && !mvs_forced && mvs_credits() && !RAM(BIOS_TITLE_SHOWN) && !ngl_sram[SRAM_NO_COMPULSION]) {
        if (ng->trace) port_log("HLE MVS: coin in the demo -> DEMO_END, title (frame %llu)\n", (unsigned long long)ng->frame);
        RAM(BIOS_TITLE_SHOWN) = 1;
        call_game(native_cpu, GAME_DEMO_END, HLE_RET_DEMO_END);
        return true;
    }
    return false;
}

/* arcade mode SYSTEM_IO: COIN_SOUND for a coin first ($C129D4), then the tail */
static bool mvs_system_io(bool native_cpu)
{
    read_inputs();
    if (!mvs_delay && RAM(BIOS_USER_MODE) && mvs_coin_sounds) {
        mvs_coin_sounds--;
        call_game(native_cpu, GAME_COIN_SOUND, HLE_RET_COIN_SOUND);
        return true;
    }
    return mvs_system_io_tail(native_cpu);
}

static bool system_io(void)
{
    read_inputs();
    /* Home system (no coins): start calls PLAYER_START - always in title/demo, in game only for players not
       currently playing (join/continue). */
    uint8_t pressed = RAM(BIOS_STATCHANGE);
    uint8_t mode = RAM(BIOS_USER_MODE);
    uint8_t flag = 0;
    if ((pressed & ST_P1START) && (mode != 2 || RAM(BIOS_PLAYER_MOD1) != 1)) flag |= 1;
    if ((pressed & ST_P2START) && (mode != 2 || RAM(BIOS_PLAYER_MOD1 + 1) != 1)) flag |= 2;
    if (flag) {
        RAM(BIOS_START_FLAG) = flag;
        if (ng->trace) port_log("HLE: PLAYER_START flag=%d mode=%d pmod=%d/%d (frame %llu)\n", flag, mode,
                                RAM(BIOS_PLAYER_MOD1), RAM(BIOS_PLAYER_MOD1 + 1), (unsigned long long)ng->frame);
        return true;  /* caller jumps to PLAYER_START */
    }
    return false;
}

/* ---------- CD-DA ----------------------------------------------------------- */
/* track is BCD like everything the BIOS keeps about the disc: $10 = track 10, $28 = track 28 (BIOS $B73C turns
   it into a table index with hi*10+lo). Last Blade 2 asks for $10-$28. */
static void cdda_command(uint8_t cmd, uint8_t track)
{
    if (ng->trace) port_log("CDDA cmd=%02x track=$%02x (frame %llu)\n", cmd, track, (unsigned long long)ng->frame);
    if (!(cmd & 2)) cdda_last_track = (uint8_t)((track >> 4) * 10 + (track & 15));
    switch (cmd & 3) {
    case 0: case 1: {
        uint32_t lba, frames;
        if (cdda_last_track && disc_track_info(cdda_last_track, &lba, &frames)) {
            ng->cdda_track = cdda_last_track;
            ng->cdda_start = lba;
            ng->cdda_len = frames;
            ng->cdda_pos = 0;
            ng->cdda_loop = (cmd & 3) == 0;
            ng->cdda_paused = false;
        }
        break;
    }
    case 2: ng->cdda_paused = true; break;
    case 3: ng->cdda_paused = false; break;
    }
}

static void eye_frame(void);
static uint8_t eye_active;

#define CD_DRIVE_READ_CURSOR  0x10F650
#define CD_DRIVE_WRITE_CURSOR 0x10F651
#define CD_DRIVE_QUEUE        0x10F472
#define CD_SECTOR_PENDING     0x10F657
#define CD_SECTOR_COUNT       0x10F688
#define CD_DECODER_BUSY       0x10F6B6
#define CD_READ_MSF           0x10F6C8
#define CD_SECTOR_HEADER      0x10F6D0
#define CD_SECTOR_BUFFER      0x111204

static void cd_lba_to_msf(uint8_t *out, uint32_t lba)
{
    uint64_t frame = (uint64_t)lba + 150;
    out[0] = bcd((int)(frame / 4500 % 100));
    out[1] = bcd((int)(frame / 75 % 60));
    out[2] = bcd((int)(frame % 75));
}

/* The BIOS normally services this work-RAM command ring from the drive interrupt.
   The TOC entries are available directly from the mounted image. */
static void cd_drive_commands(void)
{
    if (!(ng->irq_mask & 0x10)) return;
    uint8_t cursor = RAM(CD_DRIVE_READ_CURSOR);
    if (cursor == RAM(CD_DRIVE_WRITE_CURSOR)) return;
    uint8_t cmd = RAM(CD_DRIVE_QUEUE + cursor);
    if (cmd != 5 && cmd != 6 && cmd != 9) return;
    if (ng->trace) port_log("CD drive queue command %02x cursor %02x (frame %llu)\n", cmd, cursor,
                            (unsigned long long)ng->frame);
    if (cmd == 5) {                        /* pause, C0C506 */
        ng->cdda_paused = true;
        RAM(0x10F649) = 1;
        RAM(CD_DRIVE_READ_CURSOR)++;
        return;
    }
    if (cmd == 6) {                        /* stop, C0C566 */
        ng->cdda_track = 0;
        ng->cdda_paused = false;
        RAM(0x10F649) = 1;
        RAM(0x10F64B) = 1;
        RAM(CD_DRIVE_READ_CURSOR)++;
        return;
    }
    int tracks = disc_track_count();
    for (int t = 1; t <= tracks; t++) {
        uint8_t msf[3];
        cd_lba_to_msf(msf, disc_track_lba(t));
        memcpy(&RAM(0x10F572 + (t - 1) * 2), msf, 2);
        memcpy(&RAM(0x10F798 + (t - 1) * 3), msf, 3);
    }
    uint8_t leadout[3];
    cd_lba_to_msf(leadout, disc_track_lba(tracks + 1));
    memcpy(&RAM(0x10F572 + tracks * 2), leadout, 2);
    RAM(0x10F64A) = bcd(tracks);
    RAM(0x10F797) = 1;                    /* track 1 contains data */
    RAM(0x10FEBB) = 1;                    /* TOC ready */
    RAM(CD_DRIVE_READ_CURSOR)++;
}

/* Service BIOS decoder mode $F, where the game consumes one sector at a time
   from the BIOS scratch buffer. Leave the buffer alone until it requests more. */
static void cd_decoder_frame(void)
{
    if (!(ng->irq_mask & 0x400) || !RAM(CD_DECODER_BUSY) ||
        !(RAM(CD_SECTOR_PENDING) & 1) || (RAM(0x10FE0F) & 15) != 15) return;
    uint16_t sectors = rd16(&RAM(CD_SECTOR_COUNT));
    if (!sectors) {
        RAM(CD_DECODER_BUSY) = 0;
        return;
    }
    uint8_t *msf = &RAM(CD_READ_MSF);
    unsigned position[3];
    for (int i = 0; i < 3; i++)
        position[i] = (msf[i] >> 4) * 10 + (msf[i] & 15);
    uint32_t frame = position[0] * 4500 + position[1] * 75 + position[2];
    uint32_t data_start = 150 + disc_track_lba(1);
    if (frame < data_start || !disc_read_sector(frame - data_start, &RAM(CD_SECTOR_BUFFER))) return;
    if (ng->trace) port_log("CD decoder read LBA %u, %u sectors left (frame %llu)\n",
                           frame - data_start, sectors - 1, (unsigned long long)ng->frame);
    memcpy(&RAM(CD_SECTOR_HEADER), msf, 3);
    RAM(CD_SECTOR_HEADER + 3) = 1;
    cd_lba_to_msf(msf, frame - 149);
    wr16(&RAM(CD_SECTOR_COUNT), --sectors);
    if (!sectors) RAM(CD_DECODER_BUSY) = 0;
    RAM(0x10FDC2) = 0;
}

static void cd_init_low_level(void)
{
    uint32_t lba, sectors;
    disc_root_info(&lba, &sectors);
    wr16(&RAM(0x10F6A6), sectors <= UINT16_MAX ? (uint16_t)sectors : 0);
    cd_lba_to_msf(&RAM(0x10F6A8), disc_track_lba(1) + lba);
    cd_dma_reset();
    /* The BIOS stages the first program sector before publishing the game vectors. */
    memcpy(&RAM(0x110004), ng->ram, 2048);
    wr32(&RAM(0x11C808), 0xC0C760);
    wr32(&RAM(0x11C80C), 0xC0C814);
}

void hle_frame(void)
{
    if (eye_active) eye_frame();
    if (ng->sys == SYS_CD) {
        cd_drive_commands();
        cd_decoder_frame();
    }
    if (ng->trace && ng->frame % 300 == 0)
        port_log("CDDA state track=%d paused=%d loop=%d pos=%u/%u (frame %llu)\n", ng->cdda_track, ng->cdda_paused,
                 ng->cdda_loop, ng->cdda_pos, ng->cdda_len, (unsigned long long)ng->frame);
    if (cdda_mailbox < 0) return;
    uint16_t mb = (uint16_t)cdda_mailbox;
    uint8_t cmd = ng->z80ram[mb];
    uint8_t trk = ng->z80ram[(uint16_t)(mb + 1)];
    /* like the BIOS ($B0BE): a command that takes a track waits until the track byte is there (the Z80 writes the
       command first), otherwise both bytes are consumed */
    if (!(cmd & 2) && !trk) return;
    {
        ng->z80ram[mb] = 0;
        ng->z80ram[(uint16_t)(mb + 1)] = 0;
        if (cmd != 0xFF && (cmd & 0x7F) <= 7) cdda_command(cmd & 0x7F, trk);
    }
}

/* ---------- memory card (SYS_CARD) ---------------------------------------
 * Instead of reproducing the file system of the real card, the port stores every entry as its own file
 * <save_dir>/card/<NGH>_<subnumber>.bin. Commands: 0 format, 1 search, 2 load, 3 save, 4 delete, 5 read
 * title, 6 write user name, 7 read user name. */
static void card_path(char *out, size_t n, uint16_t ngh, int sub)
{
    snprintf(out, n, "%s/card/%04X_%X.bin", ng->save_dir, ngh, sub & 15);
}

static void card_mkdir(void)
{
    char p[600];
    plat_mkdir(ng->save_dir);
    snprintf(p, sizeof p, "%s/card", ng->save_dir);
    plat_mkdir(p);
}

static uint8_t card_command(void)
{
    if (!ng->save_dir[0]) return 0x80;
    uint8_t cmd = RAM(BIOS_CRDF);
    uint16_t ngh = rd16(&ng->ram[BIOS_CRDNGH & 0x1FFFFF]);
    int sub = RAM(BIOS_CRDFILE) & 15;
    uint32_t ptr = rd32(&ng->ram[BIOS_CRDPTR & 0x1FFFFF]);
    uint16_t size = rd16(&ng->ram[BIOS_CRDSIZE & 0x1FFFFF]);
    char path[600];
    if (ngl_quiet && (cmd == 0 || cmd == 3 || cmd == 4 || cmd == 6)) return 0;   /* (what writes: not in a quiet run) */
    if (ng->trace) port_log("SYS_CARD cmd=%d ngh=%04x sub=%d ptr=%06x size=%d\n", cmd, ngh, sub, ptr, size);
    card_mkdir();
    switch (cmd) {
    case 0: { /* format: delete all card entries (triggered by the game) */
        char dir[560];
        snprintf(dir, sizeof dir, "%s/card", ng->save_dir);
        DIR *d = opendir(dir);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d))) {
                size_t l = strlen(e->d_name);
                if (l > 4 && !strcmp(e->d_name + l - 4, ".bin")) {
                    snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
                    remove(path);
                }
            }
            closedir(d);
        }
        return 0;
    }
    case 1: { /* search: bit mask of the existing sub-numbers */
        uint16_t mask = 0;
        for (int k = 0; k < 16; k++) {
            card_path(path, sizeof path, ngh, k);
            FILE *f = fopen(path, "rb");
            if (f) { mask |= (uint16_t)(1 << k); fclose(f); }
        }
        wr16(&ng->ram[BIOS_CRDFILE & 0x1FFFFF], mask);
        return 0;
    }
    case 2: { /* load */
        card_path(path, sizeof path, ngh, sub);
        FILE *f = fopen(path, "rb");
        if (!f) return 0x82;
        for (uint16_t i = 0; i < size; i++) {
            int c = fgetc(f);
            bus_write8(ptr + i, (uint8_t)(c == EOF ? 0 : c));
        }
        fclose(f);
        return 0;
    }
    case 3: { /* save (atomically via a temporary file) */
        char tmp[620];
        card_path(path, sizeof path, ngh, sub);
        snprintf(tmp, sizeof tmp, "%s.tmp", path);
        FILE *f = fopen(tmp, "wb");
        if (!f) return 0x84;
        for (uint16_t i = 0; i < size; i++) fputc(bus_read8(ptr + i), f);
        bool ok = fclose(f) == 0;
        if (!ok || plat_rename(tmp, path)) return 0x84;
        return 0;
    }
    case 4: /* delete */
        card_path(path, sizeof path, ngh, sub);
        remove(path);
        return 0;
    case 6: case 7: { /* user name (16 bytes) */
        snprintf(path, sizeof path, "%s/card/username.bin", ng->save_dir);
        FILE *f = fopen(path, cmd == 6 ? "wb" : "rb");
        if (!f) { if (cmd == 7) for (int i = 0; i < 16; i++) bus_write8(ptr + i, ' '); return 0; }
        for (int i = 0; i < 16; i++) {
            if (cmd == 6) fputc(bus_read8(ptr + i), f);
            else { int c = fgetc(f); bus_write8(ptr + i, (uint8_t)(c == EOF ? ' ' : c)); }
        }
        fclose(f);
        return 0;
    }
    default:
        return 0;
    }
}

/* ---------- calendar / soft DIPs ------------------------------------------ */
static uint8_t bcd(int v) { return (uint8_t)((v / 10) << 4 | (v % 10)); }

static void read_calendar(void)
{
    time_t t = ng->fixed_time ? (time_t)946684800 /* 2000-01-01 */ : time(NULL);
    struct tm *tm = ng->fixed_time ? gmtime(&t) : localtime(&t);
    RAM(BIOS_DATE + 0) = bcd(tm->tm_year % 100);
    RAM(BIOS_DATE + 1) = bcd(tm->tm_mon + 1);
    RAM(BIOS_DATE + 2) = bcd(tm->tm_mday);
    RAM(BIOS_DATE + 3) = (uint8_t)tm->tm_wday;
    RAM(BIOS_DATE + 4) = bcd(tm->tm_hour);
    RAM(BIOS_DATE + 5) = bcd(tm->tm_min);
    RAM(BIOS_DATE + 6) = bcd(tm->tm_sec);
}

/* Reads the soft DIP table like the BIOS does, through the 68k bus: some tables lie in the cartridge bank
 * window (Metal Slug: $278018, bank 0 at boot), which ram[] does not mirror. */
static void dip_table(int region, uint8_t *out, size_t n)
{
    uint32_t tab = rd32(&ng->ram[0x116 + 4 * region]) & 0xFFFFFF;
    for (size_t i = 0; i < n; i++) out[i] = bus_read8(tab + (uint32_t)i);
}

/* Like the BIOS: table of the region (pointers from $116) -> defaults to $10FD84. Then overrides from the
   port configuration. */
static void init_soft_dips(void)
{
    uint8_t tabbuf[32];
    dip_table(RAM(BIOS_COUNTRY), tabbuf, sizeof tabbuf);
    const uint8_t *src = &tabbuf[16];
    for (int i = 0; i < 6; i++) RAM(BIOS_GAME_DIP + i) = src[i];
    for (int i = 0; i < 10; i++) RAM(BIOS_GAME_DIP + 6 + i) = src[6 + i] >> 4;
    for (int i = 0; i < 2; i++)
        if (ng->dip_count[i] >= 0 && src[4 + i] != 0xFF) RAM(BIOS_GAME_DIP + 4 + i) = (uint8_t)ng->dip_count[i];
    for (int i = 0; i < 10; i++) {
        int nchoices = src[6 + i] & 0x0F;
        if (ng->dip_opt[i] >= 0 && ng->dip_opt[i] < nchoices) RAM(BIOS_GAME_DIP + 6 + i) = (uint8_t)ng->dip_opt[i];
    }
    if (ng->trace) {
        port_log("Soft-DIPs:");
        for (int i = 0; i < 16; i++) port_log(" %02x", RAM(BIOS_GAME_DIP + i));
        port_log("\n");
    }
}

/* --print-dips: the game's soft DIP settings for the library frontend, from the user's own ROM. Labels come
 * from the USA table (the Japanese table uses the BIOS character set), defaults from the active region.
 *   NAME <title>
 *   COUNT <i> <default> <label>                 (special setting: count, BCD)
 *   OPT <i> <default> <choices> <label>|<choice 0>|<choice 1>...
 * Time settings (BCD mm:ss) are listed as TIME <i> <mmss> <label> for information. */
static void dip_text(const uint8_t *p, char *out)
{
    int n = 0;
    for (int i = 0; i < 12; i++) out[n++] = (p[i] >= 0x20 && p[i] < 0x7F && p[i] != '|') ? (char)p[i] : '?';
    while (n > 0 && out[n - 1] == ' ') n--;
    out[n] = 0;
}

static char *dips_buf; static size_t dips_len, dips_cap;
static void dips_out(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(dips_buf + dips_len, dips_cap > dips_len ? dips_cap - dips_len : 0, fmt, ap);
    va_end(ap);
    if (n > 0) dips_len += (size_t)n;
}

/* the same text into buf (for the in-game menu); returns its length (truncated to n-1) */
size_t hle_dips_text(char *buf, size_t bufsize)
{
    dips_buf = buf; dips_len = 0; dips_cap = bufsize;
    if (bufsize) buf[0] = 0;

    uint8_t lab[0x400], def[32];
    dip_table(1, lab, sizeof lab);
    dip_table(RAM(BIOS_COUNTRY), def, sizeof def);
    char t[16];
    int n = 0;
    for (int i = 0; i < 16; i++) t[n++] = (lab[i] >= 0x20 && lab[i] < 0x7F) ? (char)lab[i] : '?';
    while (n > 0 && t[n - 1] == ' ') n--;
    t[n] = 0;
    dips_out("NAME %s\n", t);
    const uint8_t *s = lab + 32;
    for (int i = 0; i < 2; i++) {
        uint16_t tv = (uint16_t)(def[16 + 2 * i] << 8 | def[17 + 2 * i]);
        if ((lab[16 + 2 * i] << 8 | lab[17 + 2 * i]) == 0xFFFF) continue;
        char l[16]; dip_text(s, l); s += 12;
        dips_out("TIME %d %04x %s\n", i, tv, l);
    }
    for (int i = 0; i < 2; i++) {
        if (lab[20 + i] == 0xFF) continue;
        char l[16]; dip_text(s, l); s += 12;
        dips_out("COUNT %d %d %s\n", i, def[20 + i], l);
    }
    for (int i = 0; i < 10; i++) {
        uint8_t v = lab[22 + i];
        if (!v) break;
        int nch = v & 0x0F;
        if (s + 12 * (nch + 1) > lab + sizeof lab) break;
        char l[16]; dip_text(s, l); s += 12;
        dips_out("OPT %d %d %d %s", i, def[22 + i] >> 4, nch, l);
        for (int c = 0; c < nch; c++) { dip_text(s, l); s += 12; dips_out("|%s", l); }
        dips_out("\n");
    }
    if (dips_len >= bufsize && bufsize) dips_len = bufsize - 1;
    return dips_len;
}

void hle_print_dips(void)
{
    static char buf[8192];
    hle_dips_text(buf, sizeof buf);
    fputs(buf, stdout);
}

/* ---------- BIOS eye-catcher (header byte $114 = 0) -------------------------
 * The "NEO-GEO MAX 330 MEGA PRO-GEAR SPEC" logo that the BIOS draws for games whose header byte $114 is 0.
 * Optional: it needs the data of a cartridge BIOS (palettes, sprite layouts, MESS_OUT lists), which the
 * launcher does not ship; it is read from the user's files (hle_load_cart_bios). The logo tiles themselves
 * are in the game's C-ROM (tile numbers $115 << 8) and S-ROM.
 * The step machine is rebuilt in C from the MVS BIOS sp-s2 ($C17E26, steps at $C17EC8; the AES BIOS neo-epo
 * has the same code at $C16468), read with capstone; no BIOS code runs. The game CPU is parked meanwhile
 * (STOP with interrupts masked, as no game code runs during the BIOS's own loop) and hle_frame() does what
 * the BIOS's main loop does after each VBlank. Variables live where the BIOS keeps them ($10F300 + offset). */
#define EYE_PARK 0xC0FF12                 /* STOP #$2700, put into the BIOS buffer by the loaders */
#define A5(o) (0x10F300 + (o))
static uint8_t eye_wait;                  /* frames the BIOS spends in the Z80 handshake ($C11FB2) */
static bool eye_bios_ok;                  /* a cartridge BIOS with the known data layout is loaded */
static uint8_t eye_sfix[0x20000];         /* the BIOS's FIX ROM (US screen) */
static bool eye_have_sfix;
bool ngl_fix_board;                       /* $3A000B/$3A001B: FIX layer from the BIOS's sfix */

const uint8_t *hle_board_fix(void) { return ngl_fix_board && eye_have_sfix ? eye_sfix : NULL; }

static void system_return_ex(bool native_cpu, bool demo_end, bool after_eye);

static uint16_t er16(uint32_t o) { return bus_read16(A5(o)); }
static void ew16(uint32_t o, uint16_t v) { bus_write16(A5(o), v); }
static void eye_push(uint32_t list)       /* a pointer into the MESS_OUT queue ($10FDBE) */
{
    uint32_t q = bus_read32(0x10FDBE);
    bus_write32(q, list);
    bus_write32(0x10FDBE, q + 4);
}
static void eye_palette(uint8_t n)        /* $C18346 */
{
    bus_write32(A5(0x9E8), 0xC1F03E + 12u * n);
    ew16(0x9E6, 1);
}
static void eye_fix_clear20(void)         /* $C13A3C: FIX layer to tile $20, MESS_OUT queue emptied */
{
    bus_write32(0x10FDBE, 0x10FF00);
    bus_write16(0x3C0004, 1);
    bus_write16(0x3C0000, 0x7000);
    for (int i = 0; i < 0x500; i++) bus_write16(0x3C0002, 0x0020);
}
static void eye_sprites(uint32_t tab, uint16_t vaddr, uint16_t attr, uint16_t *d2)   /* $C1830A */
{
    bus_write16(0x3C0004, 1);
    for (int sp = 0; sp < 18; sp++, vaddr += 0x40) {
        bus_write16(0x3C0000, vaddr);
        for (int k = 0; k < 4; k++) {
            *d2 = (uint16_t)((*d2 & 0xFF00) | bus_read8(tab++));
            bus_write16(0x3C0002, *d2);
            bus_write16(0x3C0002, attr);
        }
        *d2 = (uint16_t)((*d2 & 0xFF00) | 0xFF);
        for (int k = 0; k < 28; k++) { bus_write16(0x3C0002, *d2); bus_write16(0x3C0002, 0); }
    }
}

static void eye_step0(bool native_cpu)               /* $C17F0E: set up */
{
    for (int bank = 1; bank >= 0; bank--) {
        bus_write8(bank ? 0x3A000F : 0x3A001F, 0);
        for (uint32_t a = 0x400000; a < 0x402000; a += 2) bus_write16(a, 0);
    }
    fix_clear(native_cpu);
    lsp_1st(native_cpu);
    bus_write32(0x400002, 0x0DDD0000);
    uint16_t d2 = (uint16_t)(bus_read8(0x115) << 8);
    eye_sprites(0xC1F27E, 0x0040, 0x0F01, &d2);
    eye_sprites(0xC1F2C6, 0x04C0, 0x0F00, &d2);
    bus_write16(0x3C0000, 0x0000);
    bus_write16(0x3C0004, 2);
    for (int i = 0; i < 32; i++) bus_write16(0x3C0002, d2);
    eye_push(0xC1F30E);
    ew16(0x948, 0xE404);
    for (int i = 0; i < 35; i++) ew16(0x94A + 2 * i, 0x0044);
    ew16(0x96C, 0);
    ew16(0x900, 0x4B80);
    for (int i = 0; i < 18; i++) ew16(0x990 + 2 * i, 0x00FF);
    for (int i = 0; i < 18; i++) ew16(0x9B4 + 2 * i, 0x0FFF);
    eye_palette(0);
    ew16(0x9DC, 0);
    ew16(0x9D8, 1);
}

/* the US ("Winners don't use drugs") and Japan screens after the logo ($C18208), and their end ($C182AE) */
static bool eye_region_end(void)          /* true: SYSTEM_RETURN follows */
{
    if (er16(0x9D8) == 9 && RAM(BIOS_COUNTRY)) {
        bus_write32(0x400002, 0);
        eye_fix_clear20();
        sound_write_cmd(1);
        sound_write_cmd(3);
        ngl_fix_board = false;            /* $3A001B */
    }
    return true;
}

static bool eye_step(bool native_cpu)                /* one step of $C17EC8; true: the eye-catcher is over */
{
    uint16_t st = er16(0x9D8), c;
    switch (st) {
    case 0: eye_step0(native_cpu); break;
    case 1:                               /* $C18012: slide in */
        c = (uint16_t)(er16(0x9DC) + 1); ew16(0x9DC, c);
        if (c == 5 && !(ngl_mvs && ngl_sram[0x46])) sound_write_cmd(2);   /* jingle of the game's M1 */
        if (c & 1) break;
        ew16(0x900, (uint16_t)(er16(0x900) - 0x480));
        c = (uint16_t)(er16(0x990) + 0x100);
        for (int i = 0; i < 18; i++) ew16(0x990 + 2 * i, c);
        if (c == 0x0FFF) { ew16(0x9DA, 0); ew16(0x9DC, 0x0A); ew16(0x9D8, 2); }
        break;
    case 2: case 6:                       /* $C18074 / $C18194: wait */
        c = (uint16_t)(er16(0x9DC) - 1); ew16(0x9DC, c);
        if (!c) { ew16(0x9D8, st + 1); if (st == 6) { ew16(0x9DC, 0); ew16(0x9DA, 0); } }
        break;
    case 3:                               /* $C18082 */
        c = (uint16_t)(er16(0x9DC) + 1); ew16(0x9DC, c);
        if (c & 1) break;
        c = er16(0x9DA); eye_palette(bus_read8(0xC1F00E + c)); ew16(0x9DA, (uint16_t)(c + 1));
        ew16(0x948, (uint16_t)(er16(0x948) - 0x100));
        { uint8_t b = bus_read8(A5(0x991)); bus_write8(A5(0x991), (uint8_t)(b - 0x10)); if (b >= 0x10) break; }
        ew16(0x9B4, 0x0F00);
        ew16(0x96C, er16(0x948));
        ew16(0x948, 0x6404);
        ew16(0x924, 0x0800);
        ew16(0x9D8, 4); ew16(0x9DC, 0); ew16(0x9DE, 0); ew16(0x9E0, 0x71B0);
        bus_write32(A5(0x9E2), 0xC1F34A);
        break;
    case 4: {                             /* $C180DC */
        c = (uint16_t)(er16(0x9DC) + 1); ew16(0x9DC, c);
        if (c & 1) break;
        c = er16(0x9DA); eye_palette(bus_read8(0xC1F00E + c)); ew16(0x9DA, (uint16_t)(c + 1));
        ew16(0x96C, (uint16_t)(er16(0x96C) + 0x100));
        uint8_t b = bus_read8(A5(0x9B5));
        if (!b) b = 0xFF;
        b = (uint8_t)(b + 0x10);
        bus_write8(A5(0x9B5), b);
        if (b == 0xFF) { ew16(0x9DC, 0); ew16(0x9D8, 5); }
        break;
    }
    case 5: {                             /* $C1811A: "MAX 330 MEGA / PRO-GEAR SPEC", one column per 4 frames */
        c = (uint16_t)(er16(0x9DC) + 1); ew16(0x9DC, c);
        if (c & 3) break;
        uint32_t q = bus_read32(0x10FDBE);
        bus_write32(q, 0); bus_write32(q + 4, 0x03010002); bus_write16(q + 8, 0x0102); bus_write16(q + 10, 0x0003);
        bus_write16(q + 12, er16(0x9E0)); bus_write16(q + 14, 0x0004); bus_write32(q + 16, bus_read32(A5(0x9E2)));
        bus_write16(q + 20, 0x0000);
        bus_write32(0x10FDBE, q + 22);
        bus_write32(A5(0x9E2), bus_read32(A5(0x9E2)) + 4);
        ew16(0x9E0, (uint16_t)(er16(0x9E0) + 0x20));
        c = (uint16_t)(er16(0x9DE) + 1); ew16(0x9DE, c);
        if (c == 0x0F) ew16(0x9E0, 0x7192);
        if (c == 0x20) { ew16(0x9D8, 6); ew16(0x9DC, 0x14); }
        break;
    }
    case 7: {                             /* $C181AE: fade */
        c = (uint16_t)(er16(0x9DC) + 1); ew16(0x9DC, c);
        if (c & 1) break;
        c = er16(0x9DA); eye_palette(bus_read8(0xC1F02E + c)); ew16(0x9DA, (uint16_t)(c + 1));
        if (c + 1 == 0x10) {
            bus_write16(0x3C0000, 0x7469);
            bus_write16(0x3C0002, 0x007B);
            ew16(0x9DC, 0xB4);
            ew16(0x9D8, 8);
        }
        break;
    }
    case 8:                               /* $C18208: hold, then the region screen */
        c = (uint16_t)(er16(0x9DC) - 1); ew16(0x9DC, c);
        if (c) break;
        if (ngl_mvs && RAM(BIOS_COUNTRY) == 1) {          /* $C1822C */
            sound_write_cmd(1);
            eye_wait = 2;                 /* $C11FB2 handshake and $C1870C */
            ngl_fix_board = true;         /* $3A000B */
            bus_write32(0x400002, 0);
            for (int i = 0; i < 8; i++) bus_write32(0x400020 + 4 * i, bus_read32(0xC1F58A + 4 * i));
            eye_fix_clear20();
            eye_push(0xC1F5AA);
        } else if (RAM(BIOS_COUNTRY) == 0) {              /* $C18288 */
            bus_write32(0x400002, 0x0EEE0000);
            eye_fix_clear20();
            eye_push(0xC1F652);
        } else return true;
        ew16(0x9DC, 0x12C);
        ew16(0x9D8, 9);
        break;
    case 9:                               /* $C182A6 */
        c = (uint16_t)(er16(0x9DC) - 1); ew16(0x9DC, c);
        if (!c) return eye_region_end();
        break;
    default: return true;
    }
    return false;
}

static void eye_finish(void)
{
    eye_active = 0;
    bool native_cpu = recomp_active();
    cpu_set_stopped(native_cpu, false);
    /* the BIOS's SYSTEM_RETURN ($C112D2) clears the palettes, the FIX layer and the sprites */
    for (uint32_t a = 0x400000; a < 0x402000; a += 2) bus_write16(a, 0);
    eye_fix_clear20();
    lsp_1st(native_cpu);
    system_return_ex(native_cpu, false, true);
}

/* once per frame (VBlank) while the eye-catcher runs: what the BIOS VBlank does (MESS_OUT, inputs and coins,
   watchdog), then its main loop ($C17E4C): exit checks, palette, one step, the sprite list for the next VBlank */
static void eye_frame(void)
{
    hle_watchdog_kick();
    mess_out();
    read_inputs();
    if (eye_wait) { eye_wait--; return; }
    if (eye_active == 2) { eye_active = 1; eye_push(0xC17EF0); return; }
    if (ngl_mvs) {
        if (mvs_credits()) { eye_region_end(); eye_finish(); return; }          /* $C17E72 -> $C182AE */
    } else if ((RAM(0x10FDEB) & 0xF0) || (RAM(BIOS_STATCHANGE) & ST_P1START)) {   /* $C17E84: skip */
        eye_finish();
        return;
    }
    if (er16(0x9E6)) {
        uint32_t src = bus_read32(A5(0x9E8));
        for (int i = 0; i < 5; i++) bus_write16(0x4001E2 + 2 * i, bus_read16(src + 2 * i));
        bus_write16(0x401FFE, bus_read16(src + 10));
        ew16(0x9E6, 0);
    }
    if (eye_step(recomp_active())) { eye_finish(); return; }
    eye_push(0xC17EF0);
}

static bool eye_start(bool native_cpu)
{
    if (!eye_bios_ok || ng->sys != SYS_AES || bus_read8(GAME_EYECATCH) != 0) return false;
    sound_write_cmd(3);
    ew16(0x9D8, 0);
    ew16(0x9E6, 0);
    ng->shadow = false;                   /* $3A0001 */
    eye_active = 2;
    eye_wait = 0;
    enter_bios_user(native_cpu, EYE_PARK);
    cpu_set_stopped(native_cpu, true);
    if (ng->trace) port_log("HLE: BIOS eye-catcher (frame %llu)\n", (unsigned long long)ng->frame);
    return true;
}

/* the cartridge BIOS for the eye-catcher and the data tables: from the game's ZIP (FBNeo sets carry the
   BIOS files), else neogeo.zip or aes.zip next to it, else a loose file (loose_find). Only versions whose eye-catcher data sits at
   $C1F000-$C1F6FF as in sp-s2 (checked: sp-s2, sp-s, sp-e, the AES neo-epo). */
static bool zip_find(const char *zip, uint32_t crc, uint8_t *out, size_t n)
{
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (!mz_zip_reader_init_file(&z, zip, 0)) return false;
    bool ok = false;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z) && !ok; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st) || st.m_crc32 != crc || st.m_uncomp_size != n) continue;
        ok = mz_zip_reader_extract_to_mem(&z, i, out, n, 0);
    }
    mz_zip_reader_end(&z);
    return ok;
}

/* a loose BIOS file (.neo collections keep them in the ROM folder, the games in sub folders): dir and up to two
   folders above it, any of the given names, checked by size and CRC32 */
static bool loose_find(const char *dir, const char *const *names, uint32_t crc, uint8_t *out, size_t n)
{
    char d[1024];
    snprintf(d, sizeof d, "%s", dir);
    for (int up = 0; up < 3; up++) {
        for (int i = 0; names[i]; i++) {
            char p[1200];
            snprintf(p, sizeof p, "%s%s", d, names[i]);
            FILE *f = plat_fopen(p, "rb");
            if (!f) continue;
            bool ok = fread(out, 1, n, f) == n && fgetc(f) == EOF && (uint32_t)mz_crc32(MZ_CRC32_INIT, out, n) == crc;
            fclose(f);
            if (ok) { port_log("BIOS: loose file %s\n", p); return true; }
        }
        size_t l = strlen(d);                       /* one folder up: cut "name/" */
        if (l < 2) break;
        d[l - 1] = 0;
        char *sl = strrchr(d, '/');
#ifdef _WIN32
        char *bs = strrchr(d, '\\'); if (bs && (!sl || bs > sl)) sl = bs;
#endif
        if (!sl) break;
        sl[1] = 0;
    }
    return false;
}

bool hle_same_for_all;   /* a match over the network: the BIOS data one player has and the other may not is left out */
void hle_load_cart_bios(const char *game_zip)
{
    static const struct { uint32_t crc; const char *name; } known[] = {
        { 0x9036D879, "sp-s2.sp1" }, { 0xC7F2FA45, "sp-s.sp1" }, { 0x2723A5B5, "sp-e.sp1" }, { 0xD27A71F1, "neo-epo.bin" } };
    char dir[1024], cand[3][1100];
    snprintf(dir, sizeof dir, "%s", game_zip);
    char *sl = strrchr(dir, '/');
#ifdef _WIN32
    char *bs = strrchr(dir, '\\'); if (bs && (!sl || bs > sl)) sl = bs;
#endif
    if (sl) sl[1] = 0; else dir[0] = 0;
    snprintf(cand[0], sizeof cand[0], "%s", game_zip);
    snprintf(cand[1], sizeof cand[1], "%sneogeo.zip", dir);
    snprintf(cand[2], sizeof cand[2], "%saes.zip", dir);
    static uint8_t rom[0x20000];
    eye_bios_ok = false;
    for (unsigned k = 0; k < sizeof known / sizeof *known && !eye_bios_ok && !hle_same_for_all; k++)
        for (int c = 0; c < 4 && !eye_bios_ok; c++) {
            static const char *const loose[] = { "sp-s2.sp1", "sp-s.sp1", "sp-e.sp1", "neo-epo.sp1", "neo-epo.bin", NULL };
            if (c < 3 ? !zip_find(cand[c], known[k].crc, rom, sizeof rom) : !loose_find(dir, loose, known[k].crc, rom, sizeof rom)) continue;
            for (size_t i = 0; i < sizeof rom; i += 2) for (int m = 0; m < 4; m++) {   /* words are stored LE */
                ng->bios[m * 0x20000 + i] = rom[i + 1];
                ng->bios[m * 0x20000 + i + 1] = rom[i];
            }
            wr16(&ng->bios[EYE_PARK & 0x7FFFF], 0x4E72); wr16(&ng->bios[(EYE_PARK & 0x7FFFF) + 2], 0x2700);
            ng->have_bios = true;
            eye_bios_ok = true;
            port_log("BIOS: %s from %s (eye-catcher, data tables)\n", known[k].name, c < 3 ? cand[c] : "the ROM folder");
        }
    eye_have_sfix = false;
    for (int c = 0; c < 3 && !eye_have_sfix; c++) eye_have_sfix = zip_find(cand[c], 0xC2EA0CFD, eye_sfix, sizeof eye_sfix);
    static const char *const sfix_names[] = { "sfix.sfix", "sfix.sfx", NULL };
    if (!eye_have_sfix) eye_have_sfix = loose_find(dir, sfix_names, 0xC2EA0CFD, eye_sfix, sizeof eye_sfix);
    /* the zoom table ROM 000-lo.lo (128 KiB, the first 64 KiB are used) when the set has none: same places */
    extern bool cart_have_lo;
    if (!cart_have_lo) {
        static uint8_t lo[0x20000];
        static const char *const lo_names[] = { "000-lo.lo", NULL };
        for (int c = 1; c < 3 && !cart_have_lo; c++) cart_have_lo = zip_find(cand[c], 0x5A86CFF2, lo, sizeof lo);
        if (!cart_have_lo) cart_have_lo = loose_find(dir, lo_names, 0x5A86CFF2, lo, sizeof lo);
        if (cart_have_lo) memcpy(ng->zoomy, lo, sizeof ng->zoomy);
    }
    if (hle_same_for_all) port_log("BIOS: left out, the same for both players\n");
    else if (!eye_bios_ok) port_log("BIOS: no cartridge BIOS found (sp-s2/sp-s/sp-e/neo-epo) - no BIOS eye-catcher\n");
}

/* save states: an optional tail, so states without it (older versions) still load */
void hle_state_tail(ngstate_t *s)
{
    if (!st_more(s)) { eye_active = 0; eye_wait = 0; ngl_fix_board = false; return; }
    ST_IO(s, eye_active);
    ST_IO(s, eye_wait);
    ST_IO(s, ngl_fix_board);
}

/* ---------- Instruction-Hook ------------------------------------------------ */
/* diagnostics: NGL_PCTRACE=1 remembers the last 64 instruction addresses (printed on exception/breakpoint) */
/* SYSTEM_RETURN: back to the title/demo (user mode 1). Home system: request 2. Arcade mode ($C112D2 and the
   BIOS states 2/3/6): save the game's backup data, the title (request 3) while there are credits, else the
   demo (2); starts count again after 10 frames. After a game (state 3) the title may come again and the
   compulsion timer restarts; after DEMO_END (state 6) the timer keeps running from the coin.
   The BIOS's eye-catcher (state 1, $C111A0 -> $C17E26) comes at power on and after every title/demo for a
   slot whose header byte $114 is 0 ($D00058 = first such slot, $C11F5A; $C113F6, $C114AE); eye_start() runs
   it when a cartridge BIOS was found. Games with $114 = 1 show their own eye-catcher inside their demo in
   arcade mode, USER request 1 never comes there with one slot (docs/bios-hle.md "Eye-catcher"). */
static void system_return_ex(bool native_cpu, bool demo_end, bool after_eye)
{
    wr32(&ng->ram[0x10FDBE & 0x1FFFFF], 0x10FF00);   /* reset the MESS_OUT buffer */
    RAM(0x10FDC2) = 0;
    for (int i = 0; i < 8; i++) RAM(0x10FDB6 + i) = 0; /* player status */
    /* CD BIOS SYSTEM_RETURN $C0A92C: move.w #$4000,$3C0006 (raster timer interrupt off) before the acknowledge;
       Xeno Crisis restarts its init through USER request 2, which clears its RAM timer handler */
    if (ng->sys == SYS_CD) video_lspc_write(0x3C0006, 0x4000);
    video_lspc_write(0x3C000C, 7);                     /* acknowledge interrupts */
    sound_write_cmd(3);                                /* Sound-Reset */
    /* home mode, like the AES BIOS (neo-epo, read with capstone): SYSTEM_RETURN goes from state 0 (after USER
       request 0) to state 1 ($C11304), from every other state to 2; state 1 ($C111B0) reads header byte $114:
       1 = the game shows its own eye-catcher (USER request 1, user mode 0), 0 = the BIOS draws it ($C16468,
       eye_start()), 2 = none. So it comes once, at power on. */
    if (ng->sys == SYS_AES && !ngl_mvs && RAM(BIOS_USER_REQUEST) == 0 && bus_read8(GAME_EYECATCH) == 1) {
        RAM(BIOS_USER_MODE) = 0;
        call_user(1, native_cpu);
        return;
    }
    /* $114 = 0: the BIOS's own eye-catcher (only with a cartridge BIOS from the user's files). Home mode: at
       power on. Arcade mode: at power on and after every title/demo (state 2 -> 1 at $C1149A with one slot),
       not after a game (state 3) or DEMO_END (state 6). */
    if (!after_eye && (ngl_mvs ? RAM(BIOS_USER_REQUEST) == 0 || (!mvs_game_started && !demo_end)
                               : RAM(BIOS_USER_REQUEST) == 0) && eye_start(native_cpu))
        return;
    RAM(BIOS_USER_MODE) = 1;
    if (!ngl_mvs) { call_user(2, native_cpu); return; }
    hle_watchdog_kick();   /* $C112EA */
    mvs_save_backup();
    mvs_delay = 10;
    mvs_forced = 0;
    bool title = mvs_credits() && !ngl_sram[SRAM_NO_COMPULSION];
    if (mvs_game_started) {
        mvs_game_started = 0;
        RAM(BIOS_TITLE_SHOWN) = 0;
        if (title) {
            RAM(BIOS_COMP_TIMER) = ngl_sram[SRAM_COMPULSION];
            RAM(BIOS_COMP_TIMER + 1) = ngl_sram[SRAM_COMPULSION + 1];
        }
    }
    call_user(title ? 3 : 2, native_cpu);
}

static uint32_t pcring[64]; static unsigned pcpos; static int pctrace = -1;

/* diagnostics: NGL_BREAK=addr[,addr...] and NGL_BREAK_FRAMES=from-to log registers */
static unsigned brk[8]; static int nbrk = -1;
static unsigned long long brk_from, brk_to = ~0ull;

static void break_init(void)
{
    nbrk = 0;
    const char *e = getenv("NGL_BREAK");
    while (e && *e && nbrk < 8) { brk[nbrk++] = (unsigned)strtoul(e, (char **)&e, 16); if (*e == ',') e++; }
    const char *f = getenv("NGL_BREAK_FRAMES");
    if (f) { brk_from = strtoull(f, (char **)&f, 10); if (*f == '-') brk_to = strtoull(f + 1, NULL, 10); }
}

static void break_check(unsigned pc, bool native_cpu)
{
    for (int i = 0; i < nbrk; i++)
        if (brk[i] == pc && ng->frame >= brk_from && ng->frame <= brk_to) {
            port_log("BRK %06x f%llu l%d D:", pc, (unsigned long long)ng->frame, ng->vpos);
            for (int r = HLE_D0; r <= HLE_D7; r++) port_log(" %08x", cpu_reg(native_cpu, r));
            port_log(" A:");
            for (int r = HLE_A0; r <= HLE_A7; r++) port_log(" %08x", cpu_reg(native_cpu, r));
            port_log("\n");
            if (pctrace > 0) {
                port_log("  before:");
                for (int k = 40; k < 64; k++) port_log(" %06x", pcring[(pcpos + k) & 63]);
                port_log("\n");
            }
        }
}

static void check_break(unsigned int pc, bool native_cpu)
{
    if (nbrk < 0) break_init();
    if (nbrk) break_check(pc, native_cpu);
}

void hle_aot_break_check(unsigned int pc) { check_break(pc, true); }

static void instr_hook(unsigned int pc, bool native_cpu)
{
    if (pctrace) { if (pctrace < 0) pctrace = getenv("NGL_PCTRACE") != NULL; if (pctrace) pcring[pcpos++ & 63] = pc; }
    if (pctrace > 0) {   /* diagnostics: first place where the stack drops below $100000 */
        static int sp_reported;
        uint32_t sp = cpu_reg(native_cpu, HLE_A7);
        if (!sp_reported && sp < 0x100000 && ng->frame > 0) {
            sp_reported = 1;
            port_log("SP WARNING: A7=%06x at PC=%06x (frame %llu)\n  before:", sp, pc, (unsigned long long)ng->frame);
            for (int k = 40; k < 64; k++) port_log(" %06x", pcring[(pcpos + k) & 63]);
            port_log("\n");
        }
    }
    check_break(pc, native_cpu);
    if (pc < 0xC00000 || pc >= 0xD00000) return;
    /* the cartridge BIOS loads a5 = $10F300 in SYSTEM_IO, CREDIT_CHECK, CARD and CARD_ERROR (AES $C113AE,
       $C114AC, $C11926, $C1199A; MVS $C1167A, $C117CE, ...) and leaves it there */
    if (ng->sys == SYS_AES && (pc == 0xC0044A || pc == 0xC00450 || pc == 0xC00468 || pc == 0xC0046E))
        cpu_set_reg(native_cpu, HLE_A5, 0x10F300);
    switch (pc) {
    case 0xC0C760:
    case 0xC0C814: /* Optional CD BIOS loading display callbacks */
        if (ng->sys == SYS_CD) { do_rts(native_cpu); return; }
        break;
    case 0xC00444: /* SYSTEM_RETURN: like the CD BIOS -> user mode 1, request 2 (title/demo) */
    case HLE_RET_DEMO_END: /* arcade mode: the demo ended for a coin -> title */
        system_return_ex(native_cpu, pc == HLE_RET_DEMO_END, false);
        return;
    case EYE_PARK:         /* the CPU waits while the BIOS eye-catcher runs (hle_frame) */
        if (eye_active) cpu_set_stopped(native_cpu, true);
        return;
    case 0xC0044A:
        if (ngl_mvs) { if (!mvs_system_io(native_cpu)) do_rts(native_cpu); return; }
        if (system_io()) { cpu_set_pc(native_cpu, GAME_PLAYER_START); return; } /* RTS goes to the caller */
        do_rts(native_cpu);
        return;
    case HLE_RET_COIN_SOUND:   /* arcade mode: back from COIN_SOUND, rest of SYSTEM_IO */
        if (!mvs_system_io_tail(native_cpu)) do_rts(native_cpu);
        return;
    case HLE_RET_PLAYER_START: /* arcade mode: back from PLAYER_START, take the credits */
        mvs_after_player_start();
        do_rts(native_cpu);
        return;
    case 0xC00450: /* CREDIT_CHECK: home system, always enough credits */
        if (ngl_mvs) mvs_credit_check();
        do_rts(native_cpu);
        return;
    case 0xC0045C: /* READ_CALENDAR */
        read_calendar();
        do_rts(native_cpu);
        return;
    case 0xC00468: /* SYS_CARD */
        RAM(BIOS_CRDRESULT) = card_command();
        do_rts(native_cpu);
        return;
    case 0xC0046E: /* SYS_CARD_ERROR */
        do_rts(native_cpu);
        return;
    case 0xC00552: /* load file list (with loading screen) */
    case 0xC00564: /* load file list (without loading screen) */
        load_file_list(cpu_reg(native_cpu, HLE_A0), pc == 0xC00552);
        do_rts(native_cpu);
        return;
    case 0xC00546: upload_block(); do_rts(native_cpu); return;
    case 0xC00570: layer_control(cpu_reg(native_cpu, HLE_D0)); do_rts(native_cpu); return;
    case 0xC004C2: fix_clear(native_cpu); do_rts(native_cpu); return;
    case 0xC004C8: lsp_1st(native_cpu); do_rts(native_cpu); return;
    case 0xC004CE: mess_out(); do_rts(native_cpu); return;
    case 0xC00456: /* CREDIT_DOWN: nothing to do on a home system */
        if (ngl_mvs) mvs_credit_down();
        do_rts(native_cpu); return;
    case 0xC00474: /* SYSTEM_HOW_TO_PLAY: MVS only; the BIOS's explanation screen is not reproduced */
        do_rts(native_cpu); return;
    case 0xC0055E:
        /* Return to the CD menu: never returns on real hardware; games jump in via jmp, often after link
         * (Last Hope $C306). An rts used to run to the old A6 value and executed RAM data as code. Without a
         * CD menu the launcher restarts the game. */
        port_log("HLE: game requests return to the CD menu - restarting\n");
        hle_restart(native_cpu);
        return;
    case 0xC0056A: {
        uint32_t d0 = cpu_reg(native_cpu, HLE_D0);
        cdda_command((d0 >> 8) & 0x7F, (uint8_t)d0);
        do_rts(native_cpu);
        return;
    }
    case 0xC0A518: /* VBlank handler that the CD BIOS (and some games) installs in $68 during loading phases */
        system_io();
        mess_out();
        RAM(0x10F6D8) = 0;                                 /* frame wait flag */
        wr32(&ng->ram[0x10F746 & 0x1FFFFF], rd32(&ng->ram[0x10F746 & 0x1FFFFF]) + 1);
        wr32(&ng->ram[0x10F770 & 0x1FFFFF], rd32(&ng->ram[0x10F770 & 0x1FFFFF]) + 1);
        video_lspc_write(0x3C000C, 4);
        do_rte(native_cpu);
        return;
    case 0xC00438: /* BIOS VBlank (trap #0 in BIOS mode) */
        if (ng->sys == SYS_AES) {
            /* like MVS BIOS $C11646 (sp-s2, read with REA/Rizin): acknowledge, watchdog; without the lock
             * $10FEE3 SYSTEM_IO and clear the frame wait flag $10FE8C; counter $10FEE4. rbff2 sets
             * BIOS_SYSTEM_MODE = 0 and waits for this flag at $1916. */
            video_lspc_write(0x3C000C, 4);
            hle_watchdog_kick();   /* $C1164E writes $300001 */
            if (!RAM(0x10FEE3)) { if (ngl_mvs) read_inputs(); else system_io(); RAM(0x10FE8C) = 0; }
            RAM(0x10FEE4)++;
            do_rte(native_cpu);
            return;
        }
        video_lspc_write(0x3C000C, 4);
        system_io();
        do_rte(native_cpu);
        return;
    default:
        if (pc < 0xC00440) {   /* exception vector: SR and PC are stacked */
            static int reported;
            uint32_t sp = cpu_reg(native_cpu, HLE_A7);
            if (reported++ < 8) {
                port_log("HLE: CPU exception via vector %06x, PC=%06x SR=%04x (frame %llu)\n", pc,
                         bus_read32(sp + 2), bus_read16(sp), (unsigned long long)ng->frame);
                if (pctrace > 0 && reported == 1) {
                    port_log("  last addresses:");
                    for (int k = 48; k < 64; k++) port_log(" %06x", pcring[(pcpos + k) & 63]);
                    port_log("\n");
                }
            }
            do_rte(native_cpu);
            return;
        }
        port_log("HLE: unhandled BIOS entry %06x (caller %06x)\n", pc,
                 bus_read32(cpu_reg(native_cpu, HLE_A7)));
        do_rts(native_cpu);
        return;
    }
}

/* Musashi calls the hook once per instruction and then executes at the (possibly changed) PC. A handler that
   returns into another BIOS address (VBlank HLE $C00438 interrupting a game's `jsr $C0056A`: rte to
   $C0056A) must run that HLE as well, as the translated code's loop does; otherwise Musashi executed the
   instruction there from the BIOS data (Treasure of the Caribbean CD, frame 2,182 with random input seed 2:
   the CDDA command was lost and the reference drifted by 12 cycles). */
void hle_instr_hook(unsigned int pc)
{
    for (int k = 0; k < 16; k++) {
        instr_hook(pc, false);
#ifndef NGL_AOT_ONLY_68K
        unsigned int next = m68k_get_reg(NULL, M68K_REG_PC) & 0xFFFFFF;
        if (next == (pc & 0xFFFFFF) || next < 0xC00000 || next >= 0xD00000) return;
        pc = next;
#else
        return;
#endif
    }
}
void hle_aot_instr_hook(unsigned int pc) { instr_hook(pc, true); }

/* ---------- BIOS data tables ------------------------------------------------
 * The game reads four tables directly from the BIOS ROM:
 *   $C02000  arctangent 64x64 bytes: [y*64+x] = round(atan2(y,x)*128/pi), (0,0)=64
 *   $C03000  distance 64x64 bytes: [y*64+x] = round(sqrt(x*x+y*y)) (Baseball Stars 2: pitch path)
 *   $C04000  |sine| 256 words: round(65536*|sin(pi*k/128)|), 1.0 as $0001
 *   $C04200  256-byte random table (the game's random generator at $82A)
 * With a CD BIOS its data is used; without one the tables are generated. */
static void gen_bios_tables(void)
{
    uint8_t *b = ng->bios;
    memset(b, 0, sizeof ng->bios);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++)
            b[0x2000 + y * 64 + x] = (x | y) ? (uint8_t)lround(atan2(y, x) * 128.0 / M_PI) : 64;
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++)
            b[0x3000 + y * 64 + x] = (uint8_t)lround(sqrt((double)(x * x + y * y)));
    for (int k = 0; k < 256; k++) {
        long v = lround(65536.0 * fabs(sin(M_PI * k / 128.0)));
        wr16(&b[0x4000 + 2 * k], (uint16_t)(v >= 65536 ? 1 : v));
    }
    /* reproduce the deviations of the original table (swapped hex digits) */
    wr16(&b[0x4000 + 2 * 94], 0xBDFA);  wr16(&b[0x4000 + 2 * 222], 0xBDFA);
    wr16(&b[0x4000 + 2 * 110], 0x67D4); wr16(&b[0x4000 + 2 * 238], 0x67D4);
    /* BIOS call table $C00402: "jmp $C0xxxx" entries in every BIOS (cartridge up to $C0047F, CD up to $C0058D).
       The HLE catches these addresses before they run; some games read the bytes as data (Matrimelee reads
       the opcode byte $4E of three entries). Target here: the entry itself. */
    for (int a = 0x402; a + 6 <= (ng->sys == SYS_AES ? 0x480 : 0x58E); a += 6) {
        wr16(&b[a], 0x4EF9); wr16(&b[a + 2], 0x00C0); wr16(&b[a + 4], (uint16_t)a);
    }
    if (ng->sys == SYS_CD) {
        /* Games can install handlers by reading the vector and following its jump entry. */
        wr32(&b[0x54], 0xC004F2);
        wr32(&b[0x58], 0xC004EC);
        wr32(&b[0x68], 0xC00438);
        wr32(&b[0x43A], 0xC0A518);
    }
    /* replacement random table: permutation 0..255 (xorshift, fixed seed) */
    uint8_t *r = &b[0x4200];
    for (int i = 0; i < 256; i++) r[i] = (uint8_t)i;
    uint32_t st = 0x2F6B1D3Bu;
    for (int i = 255; i > 0; i--) {
        st ^= st << 13; st ^= st >> 17; st ^= st << 5;
        int j = (int)(st % (uint32_t)(i + 1));
        uint8_t t = r[i]; r[i] = r[j]; r[j] = t;
    }
}

bool hle_load_bios_data(const char *path)
{
    if (path) {
        FILE *f = fopen(path, "rb");
        if (f) {
            size_t n = fread(ng->bios, 1, sizeof ng->bios, f);
            fclose(f);
            if (n == sizeof ng->bios) {
                if (rd16(&ng->bios[0x4002]) == 0x4806)       /* byte-swapped per word */
                    for (size_t i = 0; i < n; i += 2) { uint8_t t = ng->bios[i]; ng->bios[i] = ng->bios[i + 1]; ng->bios[i + 1] = t; }
                if (rd16(&ng->bios[0x4002]) == 0x0648) {
                    ng->have_bios = true;
                    port_log("BIOS data tables from %s\n", path);
                    return true;
                }
            }
        }
    }
    gen_bios_tables();
    ng->have_bios = true;   /* data area is valid (generated) */
    port_log("BIOS data tables generated (no CD BIOS found; own random table)\n");
    return false;
}

/* BIOS header bytes $C00400/$C00401: system (bit 7: $80 MVS, $00 AES) and region (0 Japan, 1 USA, 2 Europe);
   the CD BIOS has $FFFF. On hardware they match the console, so they follow the launcher's mode and region –
   also when a BIOS file of another region was loaded for the eye-catcher. 28 sets read $C00401 (e.g. KOF 2000:
   region 3 check at $9374), 2 read $C00400 (Crossed Swords). Called after the BIOS data is loaded. */
void hle_bios_set_header(void)
{
    for (unsigned m = 0; m < sizeof ng->bios; m += (ng->sys == SYS_AES ? 0x20000 : sizeof ng->bios)) {
        ng->bios[m + 0x400] = ng->sys == SYS_AES ? (ngl_mvs ? 0x80 : 0x00) : 0xFF;
        ng->bios[m + 0x401] = ng->sys == SYS_AES ? (uint8_t)ng->region : 0xFF;
    }
}

/* ---------- cold boot ---------------------------------------------------- */
/* Preset sprite memory like the CD BIOS does before starting a game ($C091D6, callers include $C05920,
 * $C0FAEE; read with REA/Rizin from neocd_z.rom): SCB1 $0000-$5FFF = 0, SCB2 = $0FFF (full size), SCB3 = 0,
 * SCB4 = $B000. Last Resort never sets SCB2 itself for its intro/explanation sprites; with shrink 0 they
 * appeared as narrow vertical stripes. */
static void bios_clear_sprites(bool native_cpu)
{
    vram_fill(0x0000, 0x0000, 0x6000);
    lsp_1st(native_cpu);
}

/* Reload and start the game as after power-on (without a CPU reset pulse, so that it can also be called from
 * within a running interpreter/recompiled section). */
static void hle_restart(bool native_cpu)
{
    if (ng->sys == SYS_AES) { hle_boot_cart(false, native_cpu); return; }
    memset(ng->ram, 0, sizeof ng->ram);
    bios_clear_sprites(native_cpu);
    if (!load_ipl()) port_log("HLE: IPL.TXT missing\n");
    RAM(BIOS_MVS_FLAG) = 0;
    RAM(BIOS_COUNTRY) = (uint8_t)ng->region;
    init_soft_dips();
    read_calendar();
    cdda_mailbox_init();
    cd_ready();
    cd_init_low_level();
    ng->z80_reset = false;
    sound_reset_z80();
    call_user(0, native_cpu);
}

static void ftc1b_controller_setup(void)
{
    /* sp-45 $C10136 and $C17486: hard DIP 2 requests the mode, while
       the controller output latch probes the two pairs for the adapter. */
    RAM(BIOS_4P_REQUESTED) = (uint8_t)(~bus_read8(0x300001) & 2);
    bus_write8(0x380001, 0x24);
    uint8_t first = (bus_read8(0x300000) | bus_read8(0x340000)) & IN_A;
    bus_write8(0x380001, 0x2D);
    uint8_t second = (bus_read8(0x300000) | bus_read8(0x340000)) & IN_B;
    bus_write8(0x380001, 0);
    RAM(BIOS_4P_PLUGGED) = first || second ? 0 : 0xFF;
    RAM(BIOS_4P_MODE) = RAM(BIOS_4P_REQUESTED) ? RAM(BIOS_4P_PLUGGED) : 0;
}

/* Cartridge in home mode: no IPL/CD; the P-ROM is already in ram[0..0xFFFFF] (cart_load). Like the AES BIOS:
 * clear work RAM, preset sprites, the Z80 starts from the M1 ROM, USER request 0. */
static void hle_boot_cart(bool reset_cpu, bool native_cpu)
{
    memset(ng->ram + 0x100000, 0, 0x100000);
    bios_clear_sprites(native_cpu);
    cart_set_bank(0);
    cart_prot_reset();
    RAM(BIOS_MVS_FLAG) = ngl_mvs ? 1 : 0;      /* home system (AES) or arcade board (MVS) */
    RAM(BIOS_COUNTRY) = (uint8_t)ng->region;   /* 0 Japan, 1 USA, 2 Europe */
    if (ngl_ftc1b) ftc1b_controller_setup();
    init_soft_dips();
    read_calendar();
    ng->z80_reset = false;
    sound_reset_z80();
    if (reset_cpu) {
        if (native_cpu) recomp_reset_68k();
#ifndef NGL_AOT_ONLY_68K
        else m68k_pulse_reset();
#endif
    }
    if (ngl_mvs) {
        /* MVS: a slot whose backup data exists starts with it in the demo; a fresh one gets USER request 0
           first (BIOS states 0 and 2) */
        if (!mvs_warm) mvs_init_sram();   /* power on; a watchdog reset keeps the backup RAM */
        mvs_warm = false;
        mvs_delay = mvs_forced = mvs_coin_sounds = mvs_prev_coin = mvs_game_started = 0;
        ngl_sram_locked = true;           /* the BIOS locks it after its own accesses */
        wd_lines = 0;
        if (mvs_load_backup()) {
            if (ng->trace) port_log("MVS: backup data restored\n");
            RAM(BIOS_USER_MODE) = 1;
            mvs_delay = 10;
            call_user(2, native_cpu);
            return;
        }
        RAM(BIOS_USER_MODE) = 0;
    }
    call_user(0, native_cpu);
}

void hle_boot(void)
{
    bool native_cpu = recomp_active();
    if (ng->sys == SYS_AES) { hle_boot_cart(true, native_cpu); return; }
    memset(ng->ram, 0, sizeof ng->ram);
    bios_clear_sprites(native_cpu);
    if (!load_ipl()) port_log("HLE: IPL.TXT missing\n");
    RAM(BIOS_MVS_FLAG) = 0;     /* home system */
    RAM(BIOS_COUNTRY) = (uint8_t)ng->region;   /* 0 Japan, 1 USA, 2 Europe */
    init_soft_dips();
    read_calendar();
    cdda_mailbox_init();
    cd_ready();
    cd_init_low_level();
    ng->z80_reset = false;
    sound_reset_z80();
    if (native_cpu) recomp_reset_68k();
#ifndef NGL_AOT_ONLY_68K
    else m68k_pulse_reset();
#endif
    call_user(0, native_cpu);
}

/* save states: HLE state that lives outside the 68k RAM */
void hle_state(ngstate_t *s)
{
    ST_IO(s, prev_in);
    ST_IO(s, rep_timer);
    ST_IO(s, cdda_last_track);
    ST_IO(s, cdda_mailbox);
    ST_IO(s, mo_fmt);
    ST_IO(s, mo_addr);
    ST_IO(s, mo_src);
    ST_IO(s, cache_tab);
    ST_IO(s, ncache);
    if (ngl_mvs) {   /* only in arcade mode, so states of the home mode keep their layout */
        ST_IO(s, ngl_sram);
        ST_IO(s, mvs_delay);
        ST_IO(s, mvs_forced);
        ST_IO(s, mvs_coin_sounds);
        ST_IO(s, mvs_prev_coin);
        ST_IO(s, mvs_coin_count);
        ST_IO(s, mvs_game_started);
        ST_IO(s, mvs_slot);
        ST_IO(s, mvs_slot_size);
        ST_IO(s, wd_lines);
        ST_IO(s, ngl_sram_locked);
        if (ngl_ftc1b) ST_IO(s, ngl_ftc1b_ctrlsel);
    }
}
