/* Save states - see savestate.h. File: header + miniz-compressed stream of all module states. */
#include "savestate.h"
#include "ngcd.h"
#ifndef NGL_AOT_ONLY_68K
#include "m68k.h"
#endif
#include "miniz.h"
#include "recomp_rt.h"
#include "platform.h"
#include "ag_paths.h"
#include <neogeorecomp/cpu.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define STATE_MAGIC   "NGLSTATE"
#define STATE_VERSION 1u
#define STATE_ARCADE  0x100u   /* added to the version: saved in arcade mode (its layout has the MVS part) */

void ngl_mus_restore_context(const void *src);
void ngl_mus_reset_bridge(void);

struct ngstate {
    uint8_t *buf;
    size_t pos, cap;
    bool saving, err, has_interpreter_context, unsupported_mode;
    uint8_t native;              /* the state was saved with translated code active */
    bool small;                  /* ArcadeRecomp: rollback state of a cartridge, see ng_small() */
    bool quiet;                  /* ArcadeRecomp: without the sound half, see state_quiet_save() */
    bool mem; uint64_t gen;      /* ArcadeRecomp: kept in memory; recomp_map_gen() when it was saved */
};

/* after a load: convert between the run modes. In native mode ng_cpu holds the registers and the line
   overhang is ng_cycles - line_target, in the interpreter Musashi holds them and the overhang is
   ngl_int_carry. A state from the other mode is converted, so it can be loaded either way. */
static void adopt_run_mode(const ngstate_t *s)
{
    if (s->mem) recomp_state_loaded_mem(s->gen); else recomp_state_loaded();
#ifndef NGL_AOT_ONLY_68K
    extern int ngl_int_carry;
    if (!s->has_interpreter_context) ngl_mus_reset_bridge();
    if (recomp_active() && !s->native) {
        recomp_sync_from_musashi();
        recomp_set_overshoot(ngl_int_carry);
    } else if (!recomp_active() && s->native) {
        recomp_sync_to_musashi();
        ngl_int_carry = recomp_overshoot();
    }
#endif
    cpu_update_irq();
}

typedef struct {
    char     magic[8];
    uint32_t version, game_id;
    uint64_t time, frame;
    uint64_t raw_size, comp_size;
} FileHeader;

static uint32_t *s_framebuf;
static size_t s_framebuf_bytes;
static uint32_t s_game_id;
static char s_error[160];
static char s_path[1024];

bool st_saving(const ngstate_t *s) { return s->saving; }
void st_fail(ngstate_t *s) { s->err = true; }

bool st_more(const ngstate_t *s) { return s->saving || (!s->err && s->pos < s->cap); }

void st_io(ngstate_t *s, void *p, size_t n)
{
    if (s->err) return;
    if (s->saving) {
        if (s->pos + n > s->cap) {
            size_t c = s->cap ? s->cap : 1 << 20;
            while (c < s->pos + n) c *= 2;
            uint8_t *nb = realloc(s->buf, c);
            if (!nb) { s->err = true; return; }
            s->buf = nb; s->cap = c;
        }
        memcpy(s->buf + s->pos, p, n);
    } else {
        if (s->pos + n > s->cap) { s->err = true; return; }
        memcpy(p, s->buf + s->pos, n);
    }
    s->pos += n;
}

/* a value that must be identical on load (structure sizes of this build) */
static void st_check(ngstate_t *s, uint32_t v)
{
    uint32_t r = v;
    st_io(s, &r, sizeof r);
    if (!s->saving && r != v) s->err = true;
}

static void set_error(const char *msg) { snprintf(s_error, sizeof s_error, "%s", msg); }
const char *state_error(void) { return s_error; }

void state_init(uint32_t *framebuf, size_t framebuf_bytes, uint32_t game_id)
{
    s_framebuf = framebuf;
    s_framebuf_bytes = framebuf_bytes;
    s_game_id = game_id;
}

/* $XDG_DATA_HOME/neogeo-launcher/states/<game id>/slotN.state */
const char *state_slot_path(int slot)
{
    const AgPath path = ag_storage_path(AG_DATA_ROOT, "/tmp");
    char base[900];
    snprintf(base, sizeof base, "%s%s" AG_STORAGE AG_STATES "/%08x", path.base, path.suffix, s_game_id);
    snprintf(s_path, sizeof s_path, "%s/slot%d.state", base, slot);
    return s_path;
}

static void make_parent_dirs(const char *path)
{
    char d[1024];
    snprintf(d, sizeof d, "%s", path);
    for (char *p = d + 1; *p; p++)
        if (*p == '/' && p[-1] != ':') { *p = 0; plat_mkdir(d); *p = '/'; }
}

/* ArcadeRecomp, rollback. A cartridge's part of NGCD that changes while the game runs: work RAM, Z80 RAM, video
   RAM and palettes, the registers. Left out: the first MiB of ram (a copy of the P-ROM), the rest of the 2 MiB,
   sprite RAM and ADPCM RAM (Neo Geo CD only), and what a load keeps from the session anyway (ROM pointers, S-ROM,
   BIOS, memory card, zoom table, settings, controls). state_mem_unsaved() checks the left-out memory. */
#define NG_RANGE(s, from, to) st_io(s, (uint8_t *)ng + offsetof(NGCD, from), offsetof(NGCD, to) - offsetof(NGCD, from))
static void ng_small(ngstate_t *s)
{
    ST_IO(s, ng->prom_bank); ST_IO(s, ng->prom_bank_base); ST_IO(s, ng->z80_bank);
    st_io(s, ng->ram + 0x100, 4);        /* KOF '98's board swaps these two words of the P-ROM's view while it runs */
    st_io(s, ng->ram + 0x100000, 0x10000);
    if (!s->quiet) ST_IO(s, ng->z80ram);
    NG_RANGE(s, vram, in_p1);            /* video, interrupts, CD controller latches, sound communication */
    NG_RANGE(s, cdda_track, dip_count);
    ST_IO(s, ng->region);
    ST_IO(s, ng->frame);
}

uint32_t state_mem_unsaved(void)
{
    uint32_t h = recomp_hash(ng->ram, 0x100000);
    h = h * 31 + recomp_hash(ng->ram + 0x110000, sizeof ng->ram - 0x110000);
    h = h * 31 + recomp_hash(ng->spr, sizeof ng->spr);
    h = h * 31 + recomp_hash(ng->pcm, sizeof ng->pcm);
    return h;
}

/* the whole machine, in a fixed order */
static void machine_state(ngstate_t *s)
{
    st_check(s, (uint32_t)sizeof(NGCD));
    st_check(s, (uint32_t)sizeof(ng_cpu_t));
    uint32_t context_bytes = 0;
#ifndef NGL_AOT_ONLY_68K
    const uint32_t context_size = m68k_context_size();
    if (s->saving) context_bytes = context_size;
#endif
    st_io(s, &context_bytes, sizeof context_bytes);
    st_check(s, (uint32_t)s_framebuf_bytes);
    if (s->err) return;
#ifndef NGL_AOT_ONLY_68K
    if (context_bytes && context_bytes != context_size) { st_fail(s); return; }
#endif
    s->has_interpreter_context = context_bytes != 0;

    /* NGCD: memory, video, interrupts, sound latches, CD-DA. ROM pointers and data (incl. a cartridge's S-ROM),
       the BIOS data, the memory card
       (kept on disk by the game itself) and the user's settings stay as they are in the running session. */
    NGCD *keep = NULL;
    if (s->small) ng_small(s);
    else {
    if (!s->saving) {
        keep = malloc(sizeof *keep);
        if (!keep) { s->err = true; return; }
        memcpy(keep, ng, sizeof *keep);
    }
    st_io(s, ng, sizeof *ng);
    if (keep) {
        if (!s->err) {
            ng->sys = keep->sys;
            ng->prom = keep->prom; ng->prom_size = keep->prom_size;
            ng->crom = keep->crom; ng->crom_size = keep->crom_size;
            ng->vroma = keep->vroma; ng->vroma_size = keep->vroma_size;
            ng->vromb = keep->vromb; ng->vromb_size = keep->vromb_size;
            ng->m1 = keep->m1; ng->m1_size = keep->m1_size;
            ng->ngh = keep->ngh;
            if (ng->sys == SYS_AES) {   /* cartridge: the FIX data is S-ROM (CD: FIX RAM, part of the state) */
                memcpy(ng->fix, keep->fix, sizeof ng->fix);
                ng->fix_size = keep->fix_size;
            }
            memcpy(ng->memcard, keep->memcard, sizeof ng->memcard);
            memcpy(ng->bios, keep->bios, sizeof ng->bios);
            ng->have_bios = keep->have_bios;
            memcpy(ng->zoomy, keep->zoomy, sizeof ng->zoomy);
            memcpy(ng->dip_count, keep->dip_count, sizeof ng->dip_count);
            memcpy(ng->dip_opt, keep->dip_opt, sizeof ng->dip_opt);
            memcpy(ng->save_dir, keep->save_dir, sizeof ng->save_dir);
            ng->fixed_time = keep->fixed_time;
            ng->trace = keep->trace;
            ng->in_p1 = keep->in_p1; ng->in_p2 = keep->in_p2; ng->in_status = keep->in_status;
        }
        free(keep);
    }
    }

    /* 68000: the translated code's register set and the interpreter's context */
    ST_IO(s, ng_cpu);
    ST_IO(s, ng_cycles);
    ST_IO(s, ng_pc_hi);
    if (context_bytes) {
#ifdef NGL_AOT_ONLY_68K
        /* A legacy AOT snapshot already has the authoritative CPU registers.
           Its interpreter context is an opaque, length-delimited record. */
        if (s->err || context_bytes > s->cap - s->pos) { st_fail(s); return; }
        s->pos += context_bytes;
#else
        uint8_t *ctx = malloc(context_bytes);
        if (!ctx) { s->err = true; return; }
        if (s->saving) m68k_get_context(ctx);
        st_io(s, ctx, context_bytes);
        if (!s->saving && !s->err) ngl_mus_restore_context(ctx);
        free(ctx);
#endif
    }
    { extern int ngl_int_carry; ST_IO(s, ngl_int_carry); }
    /* which register set was authoritative: the translated code's (ng_cpu) or the interpreter's */
    s->native = recomp_active();
    ST_IO(s, s->native);
#ifdef NGL_AOT_ONLY_68K
    if (!s->err && !s->native && s->has_interpreter_context) {
        s->unsupported_mode = true;
        st_fail(s);
        return;
    }
#endif
    if (s->native > 1 || (!s->native && !s->has_interpreter_context)) { st_fail(s); return; }
    if (!s->small) st_io(s, s_framebuf, s_framebuf_bytes);   /* small: every frame shown is drawn in full */

    main_state(s);
    cart_prot_state(s);
    hle_state(s);
    if (!s->quiet) sound_state(s);
    recomp_state(s);
    hle_state_tail(s);   /* optional tail (0.15): BIOS eye-catcher */
    if (!s->quiet) sound_state_tail(s); /* optional tail (0.16): Z80 NMI gate */
    if (ng->sys == SYS_CD) cd_dma_state_tail(s);
#ifdef NGL_STATIC_CALLBACKS
    /* Leave the existing optional Z80 record untouched on legacy saves. */
    uint32_t next_tag = 0;
    if (!s->saving && !s->err && s->cap - s->pos >= sizeof next_tag)
        memcpy(&next_tag, s->buf + s->pos, sizeof next_tag);
    recomp_callback_state(s, next_tag == NGL_CALLBACK_TAG);
#endif
    if (!s->quiet) sound_z80_aot_state(s);
}

/* After the state the file may hold what the wider picture knew of the stage, so that the sides are right at once after
   loading. A launcher that does not know it reads past it; a file without it loads as ever. "NGLWIDE1", the size, its
   size compressed, the data */
void *video_wide_known(size_t *bytes, bool saving);
static bool put_known(FILE *f)
{
    size_t n; void *p = video_wide_known(&n, true);
    if (!p) return true;
    mz_ulong clen = mz_compressBound((mz_ulong)n);
    uint8_t *c = malloc(clen);
    bool ok = true;
    if (c && mz_compress2(c, &clen, p, (mz_ulong)n, 1) == MZ_OK) {
        const uint32_t size[2] = { (uint32_t)n, (uint32_t)clen };
        ok = fwrite("NGLWIDE1", 8, 1, f) == 1 && fwrite(size, sizeof size, 1, f) == 1 && fwrite(c, 1, clen, f) == clen;
    }
    free(c);
    return ok;
}
static uint8_t *get_known(FILE *f)      /* NULL: there is none that fits */
{
    char tag[8]; uint32_t size[2]; size_t n;
    video_wide_known(&n, false);
    if (fread(tag, 8, 1, f) != 1 || memcmp(tag, "NGLWIDE1", 8) || fread(size, sizeof size, 1, f) != 1 || size[0] != n || size[1] > mz_compressBound((mz_ulong)n)) return NULL;
    uint8_t *c = malloc(size[1]), *p = malloc(n);
    mz_ulong got = (mz_ulong)n;
    const bool ok = c && p && fread(c, 1, size[1], f) == size[1] && mz_uncompress(p, &got, c, size[1]) == MZ_OK && got == n;
    free(c);
    if (!ok) { free(p); p = NULL; }
    return p;
}

static bool write_file(const char *path, const FileHeader *h, const void *data, size_t n)
{
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = plat_fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(h, sizeof *h, 1, f) == 1 && fwrite(data, 1, n, f) == n && put_known(f);
    ok = fclose(f) == 0 && ok;
    if (ok) ok = plat_rename(tmp, path) == 0;   /* atomic: an old slot survives a failed save */
    if (!ok) remove(tmp);
    return ok;
}

bool state_save(const char *path)
{
    ngstate_t s = { .saving = true };
    machine_state(&s);
    if (s.err) { free(s.buf); set_error("out of memory"); return false; }
    mz_ulong clen = mz_compressBound((mz_ulong)s.pos);
    uint8_t *cbuf = malloc(clen);
    if (!cbuf || mz_compress2(cbuf, &clen, s.buf, (mz_ulong)s.pos, 1) != MZ_OK) {
        free(cbuf); free(s.buf); set_error("compression failed"); return false;
    }
    FileHeader h;
    memset(&h, 0, sizeof h);
    memcpy(h.magic, STATE_MAGIC, 8);
    h.version = STATE_VERSION | (ngl_mvs ? STATE_ARCADE : 0);
    h.game_id = s_game_id;
    h.time = (uint64_t)time(NULL);
    h.frame = ng->frame;
    h.raw_size = s.pos;
    h.comp_size = clen;
    make_parent_dirs(path);
    bool ok = write_file(path, &h, cbuf, clen);
    free(cbuf); free(s.buf);
    if (!ok) { set_error(strerror(errno)); return false; }
    return true;
}

static bool read_header(FILE *f, FileHeader *h)
{
    if (fread(h, sizeof *h, 1, f) != 1) { set_error("empty slot"); return false; }
    if (memcmp(h->magic, STATE_MAGIC, 8)) { set_error("not a save state"); return false; }
    if ((h->version & ~STATE_ARCADE) != STATE_VERSION) { set_error("state from another version"); return false; }
    if (!(h->version & STATE_ARCADE) != !ngl_mvs) {
        set_error(ngl_mvs ? "state of the home mode (AES)" : "state of the arcade mode (MVS)");
        return false;
    }
    if (h->game_id != s_game_id) { set_error("state of another game"); return false; }
    return true;
}

bool state_info(const char *path, time_t *when)
{
    FILE *f = plat_fopen(path, "rb");
    if (!f) return false;
    FileHeader h;
    bool ok = read_header(f, &h);
    fclose(f);
    if (ok && when) *when = (time_t)h.time;
    return ok;
}

bool state_load(const char *path)
{
    FILE *f = plat_fopen(path, "rb");
    if (!f) { set_error("empty slot"); return false; }
    FileHeader h;
    if (!read_header(f, &h)) { fclose(f); return false; }
    if (h.comp_size > (1u << 30) || h.raw_size > (1u << 30)) { fclose(f); set_error("damaged state"); return false; }
    uint8_t *cbuf = malloc(h.comp_size), *raw = malloc(h.raw_size);
    bool ok = cbuf && raw && fread(cbuf, 1, h.comp_size, f) == h.comp_size;
    uint8_t *known = ok ? get_known(f) : NULL;
    fclose(f);
    mz_ulong rlen = (mz_ulong)h.raw_size;
    ok = ok && mz_uncompress(raw, &rlen, cbuf, (mz_ulong)h.comp_size) == MZ_OK && rlen == h.raw_size;
    free(cbuf);
    if (!ok) { free(raw); free(known); set_error("damaged state"); return false; }

    /* keep the current state: if the file turns out not to fit, nothing changes */
    ngstate_t backup = { .saving = true };
    machine_state(&backup);
    if (backup.err) { free(raw); free(known); free(backup.buf); set_error("out of memory"); return false; }

    ngstate_t s = { .buf = raw, .cap = h.raw_size, .saving = false };
    machine_state(&s);
    bool good = !s.err && s.pos == s.cap;
    free(raw);
    if (!good) {
        free(known);
        ngstate_t r = { .buf = backup.buf, .cap = backup.pos, .saving = false };
        machine_state(&r);
        adopt_run_mode(&r);
        free(backup.buf);
#ifdef NGL_AOT_ONLY_68K
        if (s.unsupported_mode) {
            set_error("interpreter save state requires the compatibility build");
            return false;
        }
#endif
        set_error("state from another version");
        return false;
    }
    free(backup.buf);
    adopt_run_mode(&s);
    if (known) { size_t n; void *p = video_wide_known(&n, false); memcpy(p, known, n); free(known); }
    wide_side_lost();
    return true;
}

/* ArcadeRecomp, Phase 0: the same machine state kept in memory, uncompressed, for rollback. The buffer is the
   caller's and is reused from one save to the next. */
static bool mem_small(void)   /* NGL_ROLLBACK_FULL=1: the whole state, to compare */
{
    static int full = -1;
    if (full < 0) full = getenv("NGL_ROLLBACK_FULL") != NULL;
    return ng->sys == SYS_AES && !full;
}

bool state_mem_save(uint8_t **buf, size_t *len, size_t *cap)
{
    ngstate_t s = { .buf = *buf, .cap = *cap, .saving = true, .mem = true, .small = mem_small() };
    s.gen = recomp_map_gen();
    ST_IO(&s, s.gen);
    ST_IO(&s, s.small);
    machine_state(&s);
    *buf = s.buf; *cap = s.cap; *len = s.pos;
    return !s.err;
}

static bool mem_load(const uint8_t *buf, size_t len, bool other)
{
    ngstate_t s = { .buf = (uint8_t *)buf, .cap = len, .saving = false, .mem = true };
    ST_IO(&s, s.gen);
    ST_IO(&s, s.small);
    if (other) s.gen = 0;   /* never this machine's count (it starts at 1): the code map is always rebuilt */
    machine_state(&s);
    if (s.err || s.pos != s.cap) return false;
    adopt_run_mode(&s);
    return true;
}

bool state_mem_load(const uint8_t *buf, size_t len) { return mem_load(buf, len, false); }

/* Online play: a state another machine kept (the host's, as the match begins). What this machine worked out for
   its own states (the code map's count) does not hold for it. A small state is only right when both machines
   started the same game the same way; netplay.cpp's game signature sees to that. */
bool state_mem_load_other(const uint8_t *buf, size_t len)
{
    if (len < sizeof(uint64_t) + sizeof(bool)) return false;
    return mem_load(buf, len, true);
}

/* The wider view (wide_side.c): a cartridge's machine without its sound half, which stands still (ngl_quiet) while the
   68000 is let run ahead and is then put back. */
bool state_quiet_save(uint8_t **buf, size_t *len, size_t *cap)
{
    ngstate_t s = { .buf = *buf, .cap = *cap, .saving = true, .mem = true, .small = true, .quiet = true };
    s.gen = recomp_map_gen();
    ST_IO(&s, s.gen);
    machine_state(&s);
    *buf = s.buf; *cap = s.cap; *len = s.pos;
    return !s.err;
}

bool state_quiet_load(const uint8_t *buf, size_t len)
{
    ngstate_t s = { .buf = (uint8_t *)buf, .cap = len, .saving = false, .mem = true, .small = true, .quiet = true };
    ST_IO(&s, s.gen);
    machine_state(&s);
    if (s.err || s.pos != s.cap) return false;
    adopt_run_mode(&s);
    return true;
}

/* The same in a helper's process, with a state the game kept. The count of the code map is the game's then: as long as it does not
   change, the map this process made for it is still right, unless its own run has changed it */
bool state_quiet_load_other(const uint8_t *buf, size_t len)
{
    static uint64_t theirs, ours;
    ngstate_t s = { .buf = (uint8_t *)buf, .cap = len, .saving = false, .mem = true, .small = true, .quiet = true };
    ST_IO(&s, s.gen);
    const uint64_t gen = s.gen;
    s.gen = ours && gen == theirs ? ours : 0;
    machine_state(&s);
    if (s.err || s.pos != s.cap) { ours = 0; return false; }
    adopt_run_mode(&s);
    theirs = gen; ours = recomp_map_gen();
    return true;
}

typedef struct {
    uint64_t saved_at, modified_at;
    int slot;
} StateSlot;

static int newest_slot_first(const void *a, const void *b)
{
    const StateSlot *left = a, *right = b;
    if (left->saved_at != right->saved_at) return left->saved_at > right->saved_at ? -1 : 1;
    if (left->modified_at != right->modified_at) return left->modified_at > right->modified_at ? -1 : 1;
    return left->slot - right->slot;
}

int state_load_latest(void)
{
    StateSlot slots[STATE_SLOTS + 1];
    int count = 0;
    for (int slot = STATE_AUTO; slot <= STATE_SLOTS; slot++) {
        FILE *file = plat_fopen(state_slot_path(slot), "rb");
        if (!file) continue;
        FileHeader header;
        if (read_header(file, &header))
            slots[count++] = (StateSlot){ header.time, plat_file_write_time(file), slot };
        fclose(file);
    }

    qsort(slots, count, sizeof *slots, newest_slot_first);
    for (int i = 0; i < count; i++) {
        int slot = slots[i].slot;
        if (state_load(state_slot_path(slot))) return slot;
        port_log("Auto-load slot %d failed: %s\n", slot, state_error());
    }
    return count ? -1 : -2;
}
