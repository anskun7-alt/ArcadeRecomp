/*
 * recomp.c — m68krecomp: discovers the 68000 code in a Neo Geo program and
 * system ROM and writes it out as C.
 *
 * Discovery is recursive descent from seeds: the reset/exception vectors
 * of both the system ROM and the cartridge, the four cartridge header
 * entry points the BIOS calls, every static JSR/BSR/JMP target found on
 * the way, and any addresses passed with --entries (typically the list a
 * run wrote with --dump-misses, i.e. targets of computed jumps that only
 * show up at runtime).
 *
 * Each seed becomes one routine: all code reachable from it without
 * leaving through a call, return or jump. A routine can be entered at its
 * seed and at its "resume points": return addresses after calls, loop
 * heads, and the instruction after an SR write. Every such address goes in
 * the dispatch table. Code shared by several routines is emitted in each
 * of them; that costs size, never correctness, because the same address
 * always decodes to the same instructions.
 *
 * docs/recompiler.md describes the output and the execution model.
 */
#include "recomp.h"
#include "romload.h"
#include <neogeorecomp/recomp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { F_SEED = 1, F_LABEL = 2, F_WEAK = 4, F_DATA = 8, F_PTRSCAN = 16 };   /* NGL: F_WEAK = entry only from the linear sweep,
                                                               F_DATA = target of a data access ($xxxx.l) */

typedef struct {
    const char    *name;
    uint32_t       base, size;
    const uint8_t *data;           /* 68k byte order */
    uint8_t       *flags;          /* per 16-bit word */
    int32_t       *owner;          /* routine that the dispatch table maps the word to */
    insn_t       **cache;
    uint32_t      *visit;
    uint16_t      *ptr_hits;       /* NGL: pointer scan hits per target word (F_PTRSCAN seeds) */
} region_t;

static region_t s_reg[8];
static int s_nreg;
static const char *s_prefix = "";   /* prepended to every emitted symbol */
static int s_exact = 0;
static int s_sweep = 0;     /* NGL: linear sweep behind function ends */
static int s_ram = 0;       /* NGL: RAM snapshot - only from the entries, no scans; also emit the code bytes */
static int s_copy_targets;  /* NGL: follow internal absolute LEA targets in statically copied routines */
static int s_split_writable; /* NGL: separate disjoint spans of writable code */
#define ROUTINE_MAX 16384   /* default maximum number of instructions per exact-mode function */
static int s_block_limit = ROUTINE_MAX;
extern int rc_exact;             /* NGL: budget check after every instruction (exact time slices like Musashi) */

/* NGL: code of other modules that calls may enter (--callee FILE@BASE): only visible while a callee is analysed
 * for inline parameters (World Heroes 2: jsr $202194 in the fixed ROM prints the string behind the call and
 * returns past it; the routine lies in the bank). Never translated, never seeded. */
static region_t s_freg[4];
static int s_nfreg, s_foreign;

static region_t *find(uint32_t a) {
    a &= 0xFFFFFF;
    for (int i = 0; i < s_nreg; i++)
        if (a >= s_reg[i].base && a < s_reg[i].base + s_reg[i].size) return &s_reg[i];
    for (int i = 0; s_foreign && i < s_nfreg; i++)
        if (a >= s_freg[i].base && a < s_freg[i].base + s_freg[i].size) return &s_freg[i];
    return NULL;
}
static int in_own(uint32_t a) { int f = s_foreign; s_foreign = 0; int r = find(a) != NULL; s_foreign = f; return r; }

static uint16_t img_read16(uint32_t a, int *ok) {
    region_t *r = find(a);
    if (!r || (a & 1) || a + 1 >= r->base + r->size) { *ok = 0; return 0; }
    const uint8_t *p = r->data + (a - r->base);
    return (uint16_t)((p[0] << 8) | p[1]);
}

/* NGL: immediates the program overwrites (Cyber-Lip CD $0722C8: move.w #$50,$B8E0 changes the operand of
   move.b #imm,d16(a5) at $B8DE; World Heroes 2 $2092C4: move.w d0,$10EA0A into code copied to $10EA00).
   --patched-list FILE names the bytes the program stores to with MOVE to an absolute address (address and
   size per line, from tools/recomp_ngcd.py over all program modules, for RAM code only); a MOVE whose
   immediate overlaps them reads the immediate from
   program RAM, and those bytes no longer count as code. */
static uint8_t *s_patched;            /* one bit per byte of program RAM ($000000-$1FFFFF) */
static long s_patched_moves;
static int patched_byte(uint32_t a) { return s_patched && a < 0x200000 && (s_patched[a >> 3] >> (a & 7) & 1); }

static const insn_t *decode_at(uint32_t a) {
    region_t *r = find(a);
    if (!r || (a & 1)) return NULL;
    uint32_t i = (a - r->base) >> 1;
    if (!r->cache[i]) {
        insn_t in;
        if (m68k_decode(a, img_read16, &in)) return NULL;
        if (s_patched && in.op == OP_MOVE && in.src.mode == EA_IMM)
            for (uint32_t b = in.src.imm_at; b < in.src.imm_at + (in.size == 4 ? 4u : 2u); b++)
                if (patched_byte(b)) { in.src.patched = 1; s_patched_moves++; break; }
        /* NGL: jmp/jsr abs.l whose target the program rewrites (Cyber-Lip CD $0729E0: move.l #$00D9C8,$0729E2
         * and six more targets): the target is read from program RAM */
        if (s_patched && (in.op == OP_JMP || in.op == OP_JSR) && in.src.mode == EA_ABS && in.src.imm_at)
            for (uint32_t b = in.src.imm_at; b < in.src.imm_at + 4u; b++)
                if (patched_byte(b)) { in.src.patched = 1; s_patched_moves++; break; }
        r->cache[i] = (insn_t *)malloc(sizeof(insn_t));
        *r->cache[i] = in;
    }
    return r->cache[i];
}

#include "ngl_cycles.h"
int rc_base_cycles(uint16_t opcode) {
    static uint8_t cycles[65536] = {
#include "m68k_cycles.inc"
    };
    static int corrected;
    if (!corrected) { ngl_correct_timings(cycles); corrected = 1; }
    return cycles[opcode];
}


/* ---- discovery ---- */

static size_t s_inline_calls;
static size_t s_inline_ptrs;     /* NGL: code pointers in inline data */
static size_t s_ret_const;       /* NGL: continuation from constant addi/addq #n,(a7) */
static size_t s_noreturn;        /* NGL: calls that never return */
static size_t s_interior;        /* NGL: entries in the middle of instructions of strong routines */
static size_t s_unrolled_back;
static size_t s_selfrel;         /* NGL: targets from self-relative offset tables */   /* NGL: backward jumps into unrolled
                                                                                           sequences */
static uint32_t *s_work;
static size_t s_nwork, s_capwork;

static int s_in_ptrscan;          /* NGL: seeds come from the pointer scan of generate() */

static void add_seed(uint32_t a) {
    a &= 0xFFFFFF;
    region_t *r = find(a);
    if (!r || (a & 1)) return;
    uint8_t *f = &r->flags[(a - r->base) >> 1];
    /* NGL: a real reference to an already weak entry makes it strong (KOF '99: the linear sweep marked $A6000
     * weak before `move.l #$A6000,(a4)` was explored; a misdecode inside its operand then owned its code).
     * Weak sources call add_seed only for new entries. */
    if (*f & F_SEED) { if (!s_in_ptrscan) *f &= (uint8_t)~(F_WEAK | F_PTRSCAN); return; }
    *f |= F_SEED | (s_in_ptrscan ? F_PTRSCAN : 0);
    if (s_nwork == s_capwork) {
        s_capwork = s_capwork ? s_capwork * 2 : 4096;
        s_work = (uint32_t *)realloc(s_work, s_capwork * sizeof(uint32_t));
    }
    s_work[s_nwork++] = a;
}

static void mark_label(uint32_t a) {
    region_t *r = find(a);
    if (r && !(a & 1)) r->flags[(a - r->base) >> 1] |= F_LABEL;
}

typedef struct { uint32_t seed; uint32_t *addrs; int n; } routine_t;
static routine_t *s_rt;
static int s_nrt, s_caprt;
static uint32_t s_gen;

static int cmp_u32(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

/* Would `a` make sense as the start of code? Follows fall-through for up
 * to 256 instructions and accepts on reaching a return or jump. Rejects
 * illegal/line-A/line-F opcodes and `ori.b #0,d0` (the decode of zeroed
 * data, which no assembler emits). Used to vet addresses that code only
 * takes the address of, which may be data. */
static int ret_modifier(uint32_t t);
static int inline_continuation(uint32_t t, uint32_t next, uint32_t *r, int *by_const);
static int static_target(const ea_t *e, uint32_t *t);
static int rom_pointer_call(uint32_t at, const insn_t *in, uint32_t *t);

/* NGL: routine does not return to its caller - the first instruction removes the return address (movem.l
 * (a7)+,<one register> / addq.l #4,a7 / move.l (a7)+,Dn) and it is not an inline-parameter case; the routine
 * returns via rts to the caller's caller (Ragnagard $0E8E: task end, data behind it; verified with REA/Rizin
 * and the plausible diagnostics). */
static int noreturn_call_own(uint32_t t);
static int noreturn_call(uint32_t t) {
    if (in_own(t) || !s_nfreg) return noreturn_call_own(t);
    s_foreign = 1;
    int r = noreturn_call_own(t);
    s_foreign = 0;
    return r;
}
static int noreturn_call_own(uint32_t t) {
    const insn_t *in = decode_at(t);
    if (!in) return 0;
    /* NGL: up to four plain data instructions may come first if none touches A7 (Blazing Star $3888: movea.l
     * $1014AE,a0; addq.l #4,a7; ... bra scheduler - task end, data follows the jsr at $06498A) */
    uint32_t t0 = t;
    for (int k = 0; k < 4; k++) {
        int plain = in->op == OP_MOVE || in->op == OP_MOVEA || in->op == OP_MOVEQ || in->op == OP_LEA ||
                    in->op == OP_CLR || in->op == OP_TST;
        const ea_t *e[2] = { &in->src, &in->dst };
        for (int i = 0; i < 2 && plain; i++)
            if (e[i]->mode >= EA_AN && e[i]->mode <= EA_IDX && (e[i]->reg & 7) == 7) plain = 0;
        if (!plain) break;
        t += (uint32_t)in->len;
        if (!(in = decode_at(t))) return 0;
    }
    int pops = 0;
    if (in->op == OP_MOVEM_TO_REG && in->size == 4 && in->src.mode == EA_POSTINC && in->src.reg == 7) {
        uint16_t m = in->reglist; int n = 0; while (m) { n += m & 1; m >>= 1; }
        pops = n == 1;
    } else if (in->op == OP_ADDQ && in->size == 4 && in->dst.mode == EA_AN && in->dst.reg == 7 && in->data == 4) pops = 1;
    else if (in->op == OP_MOVE && in->size == 4 && in->src.mode == EA_POSTINC && in->src.reg == 7 && in->dst.mode == EA_DN) pops = 1;
    return pops && !ret_modifier(t0);
}

static long s_zero_runs;   /* NGL: skipped zero runs (diagnostics) */

static int plausible_code(uint32_t a) {
    /* NGL: 2048 instead of 256 instructions up to the first rts/jmp/bra - AoF3 $042558 is a straight
     * initialisation block of 356 instructions, reachable only through an object pointer. Diagnostics:
     * NGL_PLAUSIBLE_DEBUG=addr reports where and why addr is rejected. */
    static long dbg = -2;
    if (dbg == -2) { const char *e = getenv("NGL_PLAUSIBLE_DEBUG"); dbg = e ? strtol(e, NULL, 16) : -1; }
    int dz = (long)a == dbg;
    for (int i = 0; i < 2048; i++) {
        const insn_t *in = decode_at(a);
        if (!in) { if (dz) fprintf(stderr, "[plausible] not decodable at %06X\n", a); return 0; }
        if (in->op == OP_ILLEGAL || in->op == OP_LINEA || in->op == OP_LINEF) { if (dz) fprintf(stderr, "[plausible] illegal/line-A/F at %06X\n", a); return 0; }
        if (in->opcode == 0x0000 && in->src.value == 0) { if (dz) fprintf(stderr, "[plausible] ori.b #0,d0 at %06X\n", a); return 0; }
        switch (in->op) {
        case OP_RTS: case OP_RTE: case OP_RTR: case OP_JMP: case OP_BRA: return 1;
        /* NGL: a trap enters its handler; what follows can be inline data (Metal Slug 2 $059856: trap #15
         * with a message string, code pointer $80059844 in the table at $090318) */
        case OP_TRAP: return 1;
        default: break;
        }
        if (in->op == OP_JSR || in->op == OP_BSR) {    /* NGL: keep checking past inline parameters */
            uint32_t t, r, nx = a + (uint32_t)in->len;
            int known = in->op == OP_BSR ? (t = in->target, 1) : (static_target(&in->src, &t) || rom_pointer_call(a, in, &t));
            int bc;
            if (known && inline_continuation(t, nx, &r, &bc) && r != nx) { a = r; continue; }
            if (known && (bc < 0 || noreturn_call(t))) return 1;      /* NGL: a call that never returns ends the path */
        }
        a += (uint32_t)in->len;
    }
    if (dz) fprintf(stderr, "[plausible] 2048 instructions without an end, last %06X\n", a);
    return 0;
}

/* Candidate code pointers: the task/coroutine style Neo Geo games use
 * stores resume addresses with `lea (next,pc),a1` or `move.l #next,...`
 * and later reaches them with `jmp (a0)`. */
/* NGL: pcrel is set for an address the code computes itself (lea/pea d16(pc)); such a target may lie in
 * $100-$1FF after the header (Power Spikes II CD $000514: pea $188(pc); jsr $128c registers the empty
 * handler $000188 as a callback), only vectors stay excluded. Immediates and pointer scans keep $0-$1FF
 * out. */
static void note_code_pointer_at(uint32_t t, int pcrel);
static void note_code_pointer(uint32_t t) { note_code_pointer_at(t, 0); }
static void note_code_pointer_at(uint32_t t, int pcrel) {
    t &= 0xFFFFFF;
    region_t *r = find(t);
    if (!r || (t & 1)) return;
    if (r->flags[(t - r->base) >> 1] & F_SEED) {           /* NGL: a real reference makes a weak entry strong */
        if (!s_in_ptrscan) r->flags[(t - r->base) >> 1] &= (uint8_t)~(F_WEAK | F_PTRSCAN);
        return;
    }
    if (t < (pcrel ? 0x100u : 0x200u) && r->base == 0) return;    /* vectors and cartridge header */
    if (plausible_code(t)) add_seed(t);
}

/* ---- jump tables ----
 * The three shapes 68000 code uses for switch statements; every entry is
 * vetted by plausible_code(), and a scan stops at the first entry that is
 * not code, so a misread table costs nothing. */

static uint16_t rd16(uint32_t a) { int ok = 1; return img_read16(a, &ok); }
static uint32_t rd32(uint32_t a);

/* movea.l tbl(pc,d0.w),a0 ; jmp (a0)   -- absolute pointers */
static void scan_long_table(uint32_t t) {
    for (int k = 0; k < 256; k++) {
        uint32_t v = rd32(t + 4u * k) & 0xFFFFFF;
        region_t *r = find(v);
        if (!r || (v & 1) || !plausible_code(v)) break;
        add_seed(v);
    }
}

/* NGL: lea tbl(pc),a1 ; move.l (a1)+,...   -- a list of code pointers read in sequence; weak entries */
static long s_long_list;
static void scan_long_list(uint32_t t) {
    for (int k = 0; k < 256; k++) {
        uint32_t v = rd32(t + 4u * k) & 0xFFFFFF;
        region_t *r = find(v);
        if (!r || (v & 1) || v < 0x200 || !find(t + 4u * k) || !plausible_code(v)) break;
        if (r->flags[(v - r->base) >> 1] & F_SEED) continue;
        add_seed(v);
        r->flags[(v - r->base) >> 1] |= F_WEAK;
        s_long_list++;
    }
}

/* NGL: records with a self-relative word: lea T(pc),a1; move.w d(a1,d2.w),d2; lea (a1,d2.w),a0; jsr (a0)
 * (Breakers Revenge $0128C4: records of key word + offset word, stride 4, key 0 ends). The stride comes from
 * index arithmetic the scan does not follow, so strides 2..8 are tried; each run stops at the first word whose
 * target is not behind its slot, odd or not plausible code. Weak entries. */
static long s_record_seeds;
static void scan_record_run(uint32_t t, uint32_t d, uint32_t st) {
    for (uint32_t s = t + d, k = 0; k < 64; k++, s += st) {
        if (!find(s)) break;
        uint32_t v = (t + (uint32_t)(int32_t)(int16_t)rd16(s)) & 0xFFFFFF;
        region_t *r = find(v);
        if (!r || (v & 1) || v <= s || !plausible_code(v)) break;
        if (r->flags[(v - r->base) >> 1] & F_SEED) continue;
        add_seed(v);
        r->flags[(v - r->base) >> 1] |= F_WEAK;
        s_record_seeds++;
    }
}
static void scan_record_table(uint32_t t, uint32_t d) {
    for (uint32_t st = 2; st <= 8; st += 2) scan_record_run(t, d, st);
}

/* move.w tbl(pc,d0.w),d0 ; jmp base(pc,d0.w)   -- 16-bit offsets from base */
static void scan_word_table(uint32_t t, uint32_t base) {
    for (int k = 0; k < 256; k++) {
        uint32_t v = (base + (uint32_t)(int32_t)(int16_t)rd16(t + 2u * k)) & 0xFFFFFF;
        if (k == 0 && (v & 1)) continue;   /* NGL: unused index 0 holds an odd placeholder (ST2 $1D862) */
        /* NGL: indices start at 1 and the table begins inside the jmp: T = B - 2 (Minna-san no Okage-sama Desu
         * $00B088: move.w $B08E(pc,d0.w),d0; jmp $B090(pc,d0.w), index 0 is the jmp's extension word) */
        if (t < base && base - t <= 2 && t + 2u * k < base) continue;
        if (!find(v) || (v & 1) || !plausible_code(v)) break;
        add_seed(v);
    }
}

/* NGL: move.l tbl(pc,d0.w),d0 ; jsr base(pc,d0.l)   -- signed 32-bit offsets from base (Bomberman: Panic
 * Bomber $003EF0, table $003F1C, handlers before and after it) */
static void scan_long_offset_table(uint32_t t, uint32_t base) {
    for (int k = 0; k < 256; k++) {
        uint32_t v = (base + rd32(t + 4u * k)) & 0xFFFFFF;
        if (!find(t + 4u * k) || !find(v) || (v & 1) || !plausible_code(v)) break;
        add_seed(v);
    }
}

/* move.w table(pc,Dn.w),Dn; lea base(pc,Dn.w),An; jsr/jmp (An).
 * In the inline form, the handlers follow the word offsets at base. */
static void scan_selfrel_table(uint32_t t);
static void scan_pc_indexed_call(const insn_t *load, uint32_t next) {
    if (load->src.mode != EA_PCIDX || load->src.xlong || load->src.xreg != load->dst.reg) return;
    const insn_t *lea = decode_at(next);
    if (!lea || lea->op != OP_LEA || lea->src.mode != EA_PCIDX ||
        lea->src.xlong || lea->src.xreg != load->dst.reg) return;
    const insn_t *call = decode_at(next + (uint32_t)lea->len);
    /* NGL: registers may be saved between lea and call (Ragnagard CD $029504: movem.l d0-d7/a0-a3,-(a7)) */
    for (int k = 0; k < 2 && call && call->op == OP_MOVEM_TO_MEM; k++) call = decode_at(call->addr + (uint32_t)call->len);
    if (!call || (call->op != OP_JSR && call->op != OP_JMP) ||
        call->src.mode != EA_IND || call->src.reg != lea->dst.reg) return;
    uint32_t table = load->src.value & 0xFFFFFF, base = lea->src.value & 0xFFFFFF;
    /* NGL: table and base the same: a self-relative table (Breakers CD $033BAA) */
    if (table == base) { scan_selfrel_table(table); return; }
    region_t *region = find(table);
    if (!region || find(base) != region || table < call->addr + (uint32_t)call->len ||
        base <= table || base - table > 512 || ((table | base) & 1)) return;
    for (uint32_t a = table; a < base; a += 2) {
        uint32_t target = (base + (uint32_t)(int32_t)(int16_t)rd16(a)) & 0xFFFFFF;
        if (target < base || find(target) != region || (target & 1) || !plausible_code(target)) break;
        add_seed(target);
    }
}

/* jmp tbl(pc,d0.w) into a run of bra/jmp instructions -- the landing
 * addresses are the branch instructions themselves */
static void scan_branch_table(uint32_t t) {
    /* NGL: fixed-size slots (size of the first bra/jmp entry). Empty slots are often encoded as `rts` (+
     * `nop` padding) and also appear in the middle of the table (AoF2 $021362) - they count as an entry
     * instead of ending the scan. */
    uint32_t slot = 0, first = 0;
    for (int k = 0; k < 4 && !slot; k++) {
        const insn_t *in = decode_at(t + 2u * k);
        if (in && (in->op == OP_BRA || in->op == OP_JMP)) { slot = (uint32_t)in->len; first = 2u * k; }
    }
    uint32_t jlen = slot;
    if (slot) {
        /* NGL: slots padded to a power of two (League Bowling $004AB4: jmp abs.l + one filler word, $0000 or
         * $0100, index scaled by 8) - the stride is the distance at which the next two jumps of the same length
         * follow */
        const insn_t *n1 = decode_at(t + first + slot);
        if (!n1 || (n1->op != OP_BRA && n1->op != OP_JMP))
            for (uint32_t pad = 2; pad <= 6; pad += 2) {
                const insn_t *a1 = decode_at(t + first + slot + pad), *a2 = decode_at(t + first + 2 * (slot + pad));
                if (a1 && a2 && (a1->op == OP_BRA || a1->op == OP_JMP) && (a2->op == OP_BRA || a2->op == OP_JMP) &&
                    (uint32_t)a1->len == slot && (uint32_t)a2->len == slot) { slot += pad; break; }
            }
    }
    if (slot && first) {
        /* Slots before the first bra/jmp contain code (AoF2 $0F601A: `movea.l (a7)+,a6; rts`): seed the base,
           keep scanning the table from the first jump slot */
        if (plausible_code(t)) add_seed(t);
        t += first;
    }
    if (slot) {
        for (int k = 0; k < 256; k++, t += slot) {
            const insn_t *in = decode_at(t);
            if (!in) break;
            {   /* NGL: an all-zero slot is unused when a jump slot follows (Prehistoric Isle 2 $00A008 in the
                 * table at $009FF4, reached with `jmp (a1,d0.w)`, d0 from script data) */
                int zero = 1, run = 0;
                for (uint32_t f = 0; f < slot && zero; f += 2) zero = rd16(t + f) == 0;
                while (zero && run < 16) {                     /* a run of up to 16 empty slots ($00A6F6) */
                    run++;
                    for (uint32_t f = 0; f < slot && zero; f += 2) zero = rd16(t + run * slot + f) == 0;
                }
                const insn_t *nx = run ? decode_at(t + run * slot) : NULL;
                if (nx && (nx->op == OP_BRA || nx->op == OP_JMP) && (uint32_t)nx->len == jlen) {
                    t += (run - 1) * slot; k += run - 1;
                    continue;
                }
            }
            if (in->op == OP_BRA || in->op == OP_JMP) {
                if ((uint32_t)in->len != jlen) break;
            }
            else if ((in->op == OP_RTS || in->op == OP_NOP) && in->len <= slot) {
                /* empty slot: rts or nop, the rest is padding (nop) - Street Slam $12250: `nop; nop` */
                int ok = 1;
                for (uint32_t f = (uint32_t)in->len; f < slot && ok; f += 2) {
                    const insn_t *pad = decode_at(t + f);
                    ok = pad && pad->op == OP_NOP;
                }
                if (!ok) break;
            } else break;
            add_seed(t);
        }
        return;
    }
    /* NGL: no bra/jmp grid - computed jump into an instruction sequence (e.g. unrolled loop, "Duff's device",
     * AoF2 $005760). Seeding the base is enough: in exact mode every instruction of the traversed sequence
     * becomes an entry point. */
    if (plausible_code(t)) add_seed(t);
}

/* NGL: `lea X(pc),An; suba.w Dn,An; jsr/jmp (An)` - backward jump from X into an unrolled sequence of
 * identical instructions ending at X (3 Count Bout $032F1C: `move.w d2,(a0)+` x 8, then `rts` at X). Data
 * often precedes the sequence, so only go back as far as identical instructions of equal length continue (at
 * least two) and seed their start - in exact mode every instruction of the sequence becomes an entry point. */
static int same_words(uint32_t a, uint32_t b, uint32_t len) {
    for (uint32_t k = 0; k < len; k += 2) if (rd16(a + k) != rd16(b + k)) return 0;
    return 1;
}
static void scan_unrolled_back(uint32_t t) {
    if (plausible_code(t)) add_seed(t);
    for (uint32_t L = 2; L <= 6; L += 2) {
        const insn_t *x = decode_at(t - L), *y = decode_at(t - 2 * L);
        if (!x || !y || (uint32_t)x->len != L || (uint32_t)y->len != L || !same_words(t - L, t - 2 * L, L)) continue;
        uint32_t e = t;
        for (int k = 0; k < 1024 && find(e - L); k++) {
            const insn_t *in = decode_at(e - L);
            if (!in || (uint32_t)in->len != L || !same_words(e - L, t - L, L)) break;
            e -= L;
        }
        add_seed(e);
        s_unrolled_back++;
        return;
    }
}

/* NGL: self-relative word offset table - target = table start + offset. Forms (KOF '98 and others):
 *   lea T(pc),a0; adda.w (a0,d0.w),a0; jsr (a0)                                ($0353E2)
 *   lea T(pc),a0; move.w (a0,d0.w),d0; lea (a0,d0.w),a0; jmp (a0)              ($0318D8)
 *   lea T(pc),a0; adda.w T(pc,d0.w),a0; jmp (a0)                               (Ironclad $009E9C)
 *   lea T(pc),a1; moveq #0,d1; move.w 0(a1,d0.w),d1; adda.l d1,a1; jsr (a1)    (KOF '95 $0520CA)
 * The handlers usually follow the table directly: it ends at the smallest target at the latest. */
static void scan_selfrel_table(uint32_t t) {
    uint32_t end = t + 2u * 256;
    for (uint32_t a = t; a + 2 <= end; a += 2) {
        uint32_t v = (t + (uint32_t)(int32_t)(int16_t)rd16(a)) & 0xFFFFFF;
        if (a == t && (v & 1)) continue;   /* NGL: odd placeholder at the unused index 0 */
        /* NGL: handlers can also lie before the table (Samurai Shodown RPG $03888E, $03B53A: negative
         * offsets); a target inside the table ends it */
        if (!find(v) || (v & 1) || (v >= t && v <= a) || !plausible_code(v)) break;
        if (v > a && v < end) end = v;
        add_seed(v);
        s_selfrel++;
    }
}

/* NGL: a self-relative word table passed in by the caller: the routine does move.w (a0,d0.w),d0;
 * lea (a0,d0.w),a0; jsr (a0) without setting a0, the callers do lea T.l,a0; bsr routine (Samurai Shodown II
 * $0200F2, tables at $020136, $0202CE, ...). Every call site with such a lea right before scans T. */
typedef struct { uint32_t routine; int reg; } ptab_t;
static ptab_t s_ptab[256]; static int s_nptab;
static void note_param_table(uint32_t routine, int reg) {
    for (int i = 0; i < s_nptab; i++) if (s_ptab[i].routine == routine && s_ptab[i].reg == reg) return;
    if (s_nptab < 256) s_ptab[s_nptab++] = (ptab_t){ routine, reg };
}
static size_t s_ptab_tables;
static void scan_param_tables(void) {
    if (!s_nptab) return;
    for (int ri = 0; ri < s_nreg; ri++) {
        region_t *r = &s_reg[ri];
        for (uint32_t off = 0; off + 6 <= r->size; off += 2) {
            uint32_t at = r->base + off, t;
            uint16_t op = rd16(at);
            if ((op & 0xFF00) == 0x6100 && (op & 0xFF) && (op & 0xFF) != 0xFF) t = at + 2 + (uint32_t)(int32_t)(int8_t)(op & 0xFF);
            else if (op == 0x6100 || op == 0x4EBA) t = at + 2 + (uint32_t)(int32_t)(int16_t)rd16(at + 2);
            else if (op == 0x4EB9) t = rd32(at + 2);
            else continue;
            t &= 0xFFFFFF;
            for (int i = 0; i < s_nptab; i++) {
                if (s_ptab[i].routine != t) continue;
                for (uint32_t back = 4; back <= 12 && back <= off; back += 2) {
                    uint32_t l = at - back; uint16_t lop = rd16(l);
                    uint32_t tab = 0, len = 0;
                    if (lop == (0x41F9 | s_ptab[i].reg << 9)) { tab = rd32(l + 2) & 0xFFFFFF; len = 6; }
                    else if (lop == (0x41FA | s_ptab[i].reg << 9)) { tab = (l + 2 + (uint32_t)(int32_t)(int16_t)rd16(l + 2)) & 0xFFFFFF; len = 4; }
                    if (!tab || l + len > at || !find(tab)) continue;
                    scan_selfrel_table(tab);
                    s_ptab_tables++;
                    break;
                }
            }
        }
    }
}

/* NGL: a helper that only does one self-relative step on An and returns: move.w (An,Dk.w),Dk; [ext.l Dk;]
 * adda Dk,An; rts (Magical Drop III $043352, called as lea T(pc),a0; jsr helper; jsr (a0)). Returns An + 1. */
static int selfrel_helper(uint32_t t) {
    int dk = -1, an = -1;
    for (int i = 0; i < 8; i++) {
        const insn_t *in = decode_at(t);
        if (!in) return 0;
        if (in->op == OP_MOVE && in->size == 2 && in->dst.mode == EA_DN && in->src.mode == EA_IDX && in->src.disp == 0 &&
            in->src.xreg == (in->dst.reg & 7)) { dk = in->dst.reg & 7; an = in->src.reg & 7; }
        else if (in->op == OP_EXT && dk >= 0 && in->dst.mode == EA_DN && (in->dst.reg & 7) == dk) {}
        else if (in->op == OP_ADDA && dk >= 0 && in->src.mode == EA_DN && (in->src.reg & 7) == dk &&
                 (in->dst.reg & 7) == an) {
            const insn_t *nx = decode_at(t + (uint32_t)in->len);
            return nx && nx->op == OP_RTS ? an + 1 : 0;
        }
        else if (dk < 0 && (in->op == OP_MOVE || in->op == OP_ADD || in->op == OP_LSL || in->op == OP_ASL) &&
                 in->dst.mode == EA_DN) {}       /* index computation */
        else return 0;
        t += (uint32_t)in->len;
    }
    return 0;
}

/* NGL: tables in this module that code of another module (--callee) dispatches through: lea T.l,An;
 * [add.w Dk,Dk;] move.w (An,Dk.w),Dk; jsr/jmp (An,Dk.w) (Waku Waku 7 $03F892: fixed ROM code, table at
 * $2F0886 in the bank) */
static size_t s_foreign_tables;
static void scan_foreign_tables(void) {
    for (int fi = 0; fi < s_nfreg; fi++) {
        region_t *fr = &s_freg[fi];
        for (uint32_t off = 0; off + 6 <= fr->size; off += 2) {
            uint32_t a = fr->base + off;
            const uint8_t *p = fr->data + off;
            uint16_t op = (uint16_t)(p[0] << 8 | p[1]);
            if ((op & 0xF1FF) != 0x41F9) continue;
            uint32_t t = ((uint32_t)p[2] << 24 | (uint32_t)p[3] << 16 | (uint32_t)p[4] << 8 | p[5]) & 0xFFFFFF;
            if (!in_own(t) || (t & 1)) continue;
            int an = (op >> 9) & 7, dk = -1;
            s_foreign = 1;
            uint32_t x = a + 6;
            int hit = 0;
            for (int i = 0; i < 4 && !hit; i++) {
                const insn_t *in = decode_at(x);
                if (!in) break;
                if (in->op == OP_MOVE && in->size == 2 && in->dst.mode == EA_DN && in->src.mode == EA_IDX &&
                    (in->src.reg & 7) == an && in->src.disp == 0) dk = in->dst.reg & 7;
                else if ((in->op == OP_JSR || in->op == OP_JMP) && in->src.mode == EA_IDX && (in->src.reg & 7) == an &&
                         dk >= 0 && in->src.xreg == dk && in->src.disp == 0) hit = 1;
                else if (in->dst.mode == EA_AN && (in->dst.reg & 7) == an) break;
                else if (in->op == OP_BRA || in->op == OP_BCC || in->op == OP_JMP || in->op == OP_JSR || in->op == OP_RTS) break;
                x += (uint32_t)in->len;
            }
            s_foreign = 0;
            if (hit) { scan_selfrel_table(t); s_foreign_tables++; }
        }
    }
}

/* NGL: code pointers with bit 0 as a flag: bclr #0,Dn; movea.l Dn,An; ... jsr (An) (Pop'n Bounce $001C76: object
 * scripts hold $00008BD5 for a native call of $008BD4). Seen once in the program, every odd long whose even
 * address is plausible code becomes a weak entry. */
static const char *s_patched_list;
static int collect_patched_imm(void) {
    if (!s_patched_list) return 0;
    FILE *f = fopen(s_patched_list, "r");
    if (!f) { fprintf(stderr, "error: cannot open %s\n", s_patched_list); return 1; }
    s_patched = (uint8_t *)calloc(0x200000 / 8, 1);
    unsigned d, size;
    while (fscanf(f, "%x %u", &d, &size) == 2)
        for (uint32_t b = d; b < d + size && b < 0x200000; b++) s_patched[b >> 3] |= (uint8_t)(1u << (b & 7));
    fclose(f);
    return 0;
}

/* NGL: keyed lists {key.w, offset.w} ending with $FFFF, the offset relative to the list start, reached through
   a long pointer in a record (Ragnagard $01D39A: movea.l 2(a1),a2; movea.l a2,a3; ... move.w 2(a2),d0;
   lea (a3,d0.w),a2; the result is stored and called later, $02D002 + 8 = $02D00A). Enabled by the
   move.w 2(An),Dk / lea (Am,Dk.w) pair; every long in the ROM that points at such a list is a candidate. */
static int s_keyed_lists;
static long s_keyed_seeds;
static void scan_keyed_lists(void) {
    if (!s_keyed_lists) return;
    for (int ri = 0; ri < s_nreg; ri++)
        for (uint32_t off = 0; off + 4 <= s_reg[ri].size; off += 2) {
            uint32_t p = rd32(s_reg[ri].base + off);
            if ((p & 1) || p >> 24 || !find(p)) continue;
            int n = 0, ok = 0;
            for (uint32_t e = p; n < 32 && find(e + 2); e += 4, n++) {
                if (rd16(e) == 0xFFFF) { ok = n > 0; break; }
                uint32_t o = rd16(e + 2);
                if ((o & 1) || o < 4 || o >= 0x8000) break;
            }
            if (!ok) continue;
            for (int k = 0; k < n; k++) {
                uint32_t v = (p + rd16(p + 4u * (uint32_t)k + 2)) & 0xFFFFFF;
                region_t *r = find(v);
                if (!r || (r->flags[(v - r->base) >> 1] & F_SEED) || !plausible_code(v)) continue;
                add_seed(v);
                r->flags[(v - r->base) >> 1] |= F_WEAK;
                s_keyed_seeds++;
            }
        }
}

static int s_bit0_ptrs;
static long s_bit0_seeds;
static void scan_bit0_pointers(void) {
    if (!s_bit0_ptrs) return;
    for (int ri = 0; ri < s_nreg; ri++)
        for (uint32_t off = 0; off + 4 <= s_reg[ri].size; off += 2) {
            uint32_t v = rd32(s_reg[ri].base + off);
            if (!(v & 1) || v >> 24) continue;
            v &= 0xFFFFFE;
            region_t *r = find(v);
            if (!r || v < 0x200 || (r->flags[(v - r->base) >> 1] & F_SEED) || !plausible_code(v)) continue;
            add_seed(v);
            r->flags[(v - r->base) >> 1] |= F_WEAK;
            s_bit0_seeds++;
        }
}

/* NGL: two-level self-relative tables: T0 holds offsets of sub-tables T1 = T0 + w, each holding offsets of
 * handlers T1 + w (Magical Drop III $0267D0). The first level ends at the lowest sub-table. */
static void scan_two_level(uint32_t t0) {
    uint32_t end = t0 + 2u * 64;
    for (uint32_t a = t0; a < end; a += 2) {
        uint32_t t1 = (t0 + (uint32_t)(int32_t)(int16_t)rd16(a)) & 0xFFFFFF;
        if (!find(t1) || (t1 & 1) || t1 <= a) break;
        if (t1 < end) end = t1;
        scan_selfrel_table(t1);
    }
}

/* NGL: threaded code - `lea B(pc),An` ... `move.w (Am)+,Dn; jmp (An,Dn.w)`: the handlers live at B + a word
 * from script data (Ironclad: B = $4DE6, scripts via the pointer at $25000, verified with REA/Ghidra). The
 * scripts cannot be parsed statically (operands differ per handler), hence brute force: every 16-bit word of
 * the image is a possible offset; B + word only becomes an entry if the code from there ends in exactly the
 * same dispatch instruction. Such entries are weak (F_WEAK) and own no code that a real routine also
 * contains. */
typedef struct { uint32_t base; uint16_t w0, w1; } thr_t;
static thr_t s_thr[64]; static int s_nthr;
static size_t s_thr_seeds;
static void note_threaded(uint32_t base, uint32_t at) {
    uint16_t w0 = rd16(at), w1 = rd16(at + 2);
    for (int i = 0; i < s_nthr; i++) if (s_thr[i].base == base && s_thr[i].w0 == w0 && s_thr[i].w1 == w1) return;
    if (s_nthr < 64) s_thr[s_nthr++] = (thr_t){ base, w0, w1 };
}
/* Addresses of confirmed handler code: every instruction on the straight path of a handler accepted by the
 * first pass and every conditional branch target seen there. A handler that leaves through a shared tail
 * (yield, wait) reaches such code instead of the dispatch itself. */
static uint32_t *s_thr_code; static size_t s_nthr_code, s_cap_thr_code;
static void thr_code_add(uint32_t v) {
    if (s_nthr_code == s_cap_thr_code) {
        s_cap_thr_code = s_cap_thr_code ? 2 * s_cap_thr_code : 1024;
        s_thr_code = realloc(s_thr_code, s_cap_thr_code * sizeof *s_thr_code);
        if (!s_thr_code) { perror("realloc"); exit(1); }
    }
    s_thr_code[s_nthr_code++] = v;
}
static int thr_code_has(uint32_t v) {
    return s_nthr_code && bsearch(&v, s_thr_code, s_nthr_code, sizeof v, cmp_u32) != NULL;
}
/* First pass: the straight path (bra and jmp abs followed) ends in exactly the dispatch instruction. With
 * collect set, the path and its untaken branch targets are recorded as confirmed handler code. */
static int ends_in_dispatch(uint32_t v, const thr_t *t, int collect) {
    for (int i = 0; i < 96; i++) {
        if (!find(v) || (v & 1)) return 0;
        if (rd16(v) == t->w0 && rd16(v + 2) == t->w1) return 1;
        const insn_t *in = decode_at(v);
        if (!in) return 0;
        if (collect) thr_code_add(v);
        switch (in->op) {
        case OP_BRA: v = in->target; continue;           /* shared tail of a handler */
        case OP_JMP:                                     /* NGL: jmp abs.l back into the loop (Prehistoric Isle 2 $01A0C2) */
            if (in->src.mode == EA_ABS || in->src.mode == EA_PCD16) { v = in->src.value & 0xFFFFFF; continue; }
            return 0;
        case OP_BCC: case OP_DBCC: if (collect) thr_code_add(in->target); break;
        case OP_RTS: case OP_RTE: case OP_RTR: case OP_ILLEGAL: case OP_LINEA: case OP_LINEF:
        case OP_STOP: return 0;
        default: break;
        }
        if (in->opcode == 0x0000 && in->src.value == 0) return 0;
        v += (uint32_t)in->len;
    }
    return 0;
}
/* Second pass: some branch path (conditional branches followed both ways) reaches the dispatch or, by a
 * branch or jump, confirmed handler code (falling into it is what a misaligned start does); a path ending in a computed jump proves nothing, one ending in rts or an invalid word rejects
 * the candidate (Shock Troopers: the handler $0052FC, base $2146 + script word $31B6, waits through
 * `beq.w` / `jmp $530C(pc,d0.w)` and always leaves through the shared tail $5750 that the handler $534E
 * also branches to). */
static uint32_t s_reach_seen[96]; static int s_reach_n;   /* instructions decoded by the last call */
static int reaches_handler(uint32_t v0, const thr_t *t) {
    uint32_t todo[32], *seen = s_reach_seen; int nt = 0, ns = 0, hit = 0;
    s_reach_n = 0;
    todo[nt++] = v0;
    while (nt) {
        uint32_t v = todo[--nt];
        int jumped = v != v0;
        for (;;) {
            if (!find(v) || (v & 1)) return 0;
            if (rd16(v) == t->w0 && rd16(v + 2) == t->w1) { hit = 1; break; }
            if (jumped && thr_code_has(v)) { hit = 1; break; }
            jumped = 0;
            int dup = 0;
            for (int i = 0; i < ns; i++) if (seen[i] == v) { dup = 1; break; }
            if (dup) break;
            if (ns == 96) return 0;
            seen[ns++] = v;
            const insn_t *in = decode_at(v);
            if (!in || (in->opcode == 0x0000 && in->src.value == 0)) return 0;
            if (in->op == OP_BRA) { v = in->target; jumped = 1; continue; }
            if (in->op == OP_JMP) {
                if (in->src.mode == EA_ABS || in->src.mode == EA_PCD16) { v = in->src.value & 0xFFFFFF; jumped = 1; continue; }
                break;                                   /* computed jump: path proves nothing */
            }
            if (in->op == OP_BCC || in->op == OP_DBCC) { if (nt == 32) return 0; todo[nt++] = in->target; }
            if (in->op == OP_RTS || in->op == OP_RTE || in->op == OP_RTR || in->op == OP_ILLEGAL ||
                in->op == OP_LINEA || in->op == OP_LINEF || in->op == OP_STOP)
                return 0;
            v += (uint32_t)in->len;
        }
    }
    s_reach_n = ns;
    return hit;
}
/* Pass 0 runs with the other scans; pass 1 after everything found so far is explored, so that operand words
 * of explored code are known and cannot start a misaligned candidate. */
static void scan_threaded(int pass) {
    uint8_t *inside[8] = {0};
    {
        if (pass == 1) {
            if (!s_nthr_code) return;
            qsort(s_thr_code, s_nthr_code, sizeof *s_thr_code, cmp_u32);
            /* words of explored instructions: their starts are dispatch entries already, their operand words
             * are misaligned starts that merely fall back into the handler code */
            for (int ri = 0; ri < s_nreg; ri++)
                if (!(inside[ri] = calloc(s_reg[ri].size / 2 + 1, 1))) { perror("calloc"); exit(1); }
            for (int i = 0; i < s_nrt; i++)
                for (int j = 0; j < s_rt[i].n; j++) {
                    uint32_t a = s_rt[i].addrs[j];
                    region_t *ar = find(a);
                    const insn_t *in = ar ? decode_at(a) : NULL;
                    if (!in) continue;
                    for (uint32_t w = a; w < a + (uint32_t)in->len && w < ar->base + ar->size; w += 2)
                        inside[ar - s_reg][(w - ar->base) >> 1] = 1;
                }
            for (size_t i = 0; i < s_nthr_code; i++) {   /* handlers of the first pass, not explored yet */
                uint32_t a = s_thr_code[i];
                region_t *ar = find(a);
                const insn_t *in = ar && !(a & 1) ? decode_at(a) : NULL;
                if (!in) continue;
                for (uint32_t w = a; w < a + (uint32_t)in->len && w < ar->base + ar->size; w += 2)
                    inside[ar - s_reg][(w - ar->base) >> 1] = 1;
            }
        }
        for (int k = 0; k < s_nthr; k++) {
            const thr_t *t = &s_thr[k];
            uint32_t *cand = NULL; size_t ncand = 0, capcand = 0;
            for (int ri = 0; ri < s_nreg; ri++) {
                region_t *r = &s_reg[ri];
                for (uint32_t off = 0; off + 2 <= r->size; off += 2) {
                    uint32_t v = (t->base + (uint32_t)(int32_t)(int16_t)rd16(r->base + off)) & 0xFFFFFF;
                    region_t *vr = find(v);
                    if (!vr || (v & 1)) continue;
                    int seeded = (vr->flags[(v - vr->base) >> 1] & F_SEED) != 0;
                    if (pass == 1) {                     /* candidates, taken in address order below */
                        if (seeded || inside[vr - s_reg][(v - vr->base) >> 1]) continue;
                        if (ncand == capcand) {
                            capcand = capcand ? 2 * capcand : 256;
                            if (!(cand = realloc(cand, capcand * sizeof *cand))) { perror("realloc"); exit(1); }
                        }
                        cand[ncand++] = v;
                        continue;
                    }
                    if (!ends_in_dispatch(v, t, 0)) continue;
                    ends_in_dispatch(v, t, 1);
                    if (seeded) continue;
                    add_seed(v);
                    vr->flags[(v - vr->base) >> 1] |= F_WEAK;
                    s_thr_seeds++;
                }
            }
            /* lowest address first; the code a taken candidate decodes is covered, so the other starts
             * inside it (mostly misaligned ones in code nothing explored yet) are not taken */
            if (ncand) qsort(cand, ncand, sizeof *cand, cmp_u32);
            for (size_t i = 0; i < ncand; i++) {
                uint32_t v = cand[i];
                region_t *vr = find(v);
                if (inside[vr - s_reg][(v - vr->base) >> 1] || (vr->flags[(v - vr->base) >> 1] & F_SEED) ||
                    !reaches_handler(v, t)) continue;
                add_seed(v);
                vr->flags[(v - vr->base) >> 1] |= F_WEAK;
                s_thr_seeds++;
                for (int j = 0; j < s_reach_n; j++) {
                    uint32_t a = s_reach_seen[j];
                    region_t *ar = find(a);
                    const insn_t *in = ar ? decode_at(a) : NULL;
                    if (!in) continue;
                    for (uint32_t w = a; w < a + (uint32_t)in->len && w < ar->base + ar->size; w += 2)
                        inside[ar - s_reg][(w - ar->base) >> 1] = 1;
                }
            }
            free(cand);
        }
    }
    for (int ri = 0; ri < s_nreg; ri++) free(inside[ri]);
}

/* NGL: native fragments inside script data. A script interpreter calls `jsr d(An)` with An = its script
 * pointer; the fragment there returns the next script position with `lea 4(pc),An; rts`, i.e. the address
 * right behind its own rts (Metal Slug $043AA4 calls into script $09196C; 191 such fragments on cartridge
 * and CD). The script layout is per game, hence brute force: every `lea 4(pc),An; rts` with an An that some
 * `jsr d(An)` uses ends a fragment; every even start up to 128 bytes before it whose straight-line decode
 * (forward branches inside the fragment allowed) lands exactly on the lea is a weak entry. Starts on the same
 * instruction chain share one seed. */
static unsigned s_script_regs;
static size_t s_script_seeds;
static int fragment_reaches(uint32_t p, uint32_t e, uint8_t *chain, uint32_t lo) {
    uint32_t v = p;
    for (int i = 0; i < 64 && v <= e; i++) {
        if (v == e) return 1;
        if (!find(v)) return 0;
        const insn_t *in = decode_at(v);
        if (!in || (in->opcode == 0 && rd16(v + 2) == 0)) return 0;
        switch (in->op) {
        case OP_BCC: case OP_DBCC:
            if (in->target < p || in->target > e) return 0;
            break;
        case OP_ILLEGAL: case OP_LINEA: case OP_LINEF: case OP_STOP: case OP_TRAP: case OP_RTS: case OP_RTE:
        case OP_RTR: case OP_BRA: case OP_BSR: case OP_JSR: case OP_JMP: case OP_RESET:
            return 0;
        default: break;
        }
        if (chain) chain[(v - lo) >> 1] = 1;
        v += (uint32_t)in->len;
    }
    return 0;
}
static void scan_script_fragments(void) {
    if (!s_script_regs) return;
    for (int ri = 0; ri < s_nreg; ri++) {
        region_t *r = &s_reg[ri];
        for (uint32_t off = 0; off + 6 <= r->size; off += 2) {
            uint32_t e = r->base + off;
            uint16_t lea = rd16(e);
            if ((lea & 0xF1FF) != 0x41FA || !(s_script_regs & (1u << ((lea >> 9) & 7))) ||
                rd16(e + 2) != 4 || rd16(e + 4) != 0x4E75) continue;
            uint32_t lo = e >= r->base + 128 ? e - 128 : r->base;
            uint8_t chain[64] = {0};
            for (uint32_t p = lo; p <= e; p += 2) {
                if (chain[(p - lo) >> 1] || !fragment_reaches(p, e, NULL, lo)) continue;
                fragment_reaches(p, e, chain, lo);
                region_t *pr = find(p);
                if (pr->flags[(p - pr->base) >> 1] & F_SEED) continue;
                add_seed(p);
                pr->flags[(p - pr->base) >> 1] |= F_WEAK;
                s_script_seeds++;
            }
        }
    }
}

/* NGL: code addresses stored as 16-bit words with a constant high word: moveq #H,d0; swap d0; move.w 2(a1),d0;
 * movea.l d0,a2; jsr (a2) (Ragnagard $01CE2A: script records "00 00 xxxx" call $1xxxx). Every word w behind a
 * zero word whose target H:w starts right after a routine end (rts, rte or $FFFF) and is plausible code
 * becomes a weak entry. */
static uint32_t s_seg_hi;          /* bit H: a segment dispatch with high word H was seen */
static long s_seg_seeds;
static void scan_segment_words(void) {
    for (int h = 0; h < 32; h++) {
        if (!(s_seg_hi >> h & 1)) continue;
        for (int ri = 0; ri < s_nreg; ri++) {
            region_t *r = &s_reg[ri];
            for (uint32_t off = 0; off + 4 <= r->size; off += 2) {
                uint32_t p = r->base + off;
                /* Repeated records with a common tag can also carry low
                   words of code pointers, followed by a byte terminator. */
                int tag = off >= 8 && off + 10 <= r->size ? rd16(p - 2) >> 8 : 0;
                int prev = tag && (rd16(p - 8) >> 8) == tag, next = tag && (rd16(p + 4) >> 8) == tag;
                /* NGL: the first record of a list has neighbours on one side only (Ragnagard $018B80 and
                 * Ragnagard CD $02279C: the list follows jmp abs.l, its first record calls $018BB2 /
                 * $0227B2). Two records after it and a routine end right before it (jmp abs.l, rts, rte,
                 * bra.w) count like neighbours on both sides; otherwise a record with one neighbour needs a
                 * routine end before its target like a zero-word target. */
                int next2 = next && off + 16 <= r->size && (rd16(p + 10) >> 8) == tag;
                int first = next2 && (rd16(p - 8) == 0x4EF9 || rd16(p - 4) == 0x4E75 || rd16(p - 4) == 0x4E73 ||
                                      rd16(p - 6) == 0x6000);
                int records = (prev && next) || first;
                if (rd16(p) && !prev && !next) continue;
                uint32_t t = (uint32_t)h << 16 | rd16(p + 2);
                region_t *tr = find(t);
                if (!tr || (t & 1) || t < tr->base + 2) continue;
                uint16_t before = rd16(t - 2);
                if (before != 0x4E75 && before != 0x4E73 && (before & 255) != 255 && !records) continue;
                if (tr->flags[(t - tr->base) >> 1] & F_SEED) continue;
                if (!plausible_code(t)) continue;
                add_seed(t);
                tr->flags[(t - tr->base) >> 1] |= F_WEAK;
                s_seg_seeds++;
            }
        }
    }
}

/* NGL: native code addressed by a self-relative word in script data. The interpreter reads the word with
 * `lea (a0),a1; adda.w (a0)+,a1; jmp (a1)`; the code there returns with an absolute jmp into the
 * interpreter loop (Samurai Shodown RPG $03B6DC -> $048520 -> jmp $03B48C). Brute force over every word:
 * x + word(x) is an entry if every path from it (both branch sides, calls allowed) ends in jmp/bra to an
 * address from which the interpreter reaches an indirect jump. */
static int s_selfword_dispatch;
static size_t s_selfword_seeds;
static int reaches_indirect(uint32_t x) {
    uint32_t todo[64]; int n = 0, head = 0, steps = 0;   /* breadth first: short paths first */
    todo[n++] = x;
    while (head < n && steps < 1024) {
        uint32_t v = todo[head++];
        for (int i = 0; i < 64; i++, steps++) {
            if (!find(v) || (v & 1)) break;
            const insn_t *in = decode_at(v);
            if (!in) break;
            if (in->op == OP_JMP && (in->src.mode == EA_IND || in->src.mode == EA_IDX)) return 1;
            if (in->op == OP_BRA || (in->op == OP_JMP && (in->src.mode == EA_ABS || in->src.mode == EA_PCD16))) {
                v = in->op == OP_BRA ? in->target : in->src.value & 0xFFFFFF; continue;
            }
            if (in->op == OP_BCC || in->op == OP_DBCC) { if (n < 64) todo[n++] = in->target; }
            else if (in->op == OP_RTS || in->op == OP_RTE || in->op == OP_RTR || in->op == OP_JMP ||
                     in->op == OP_ILLEGAL || in->op == OP_STOP) break;
            v += (uint32_t)in->len;
        }
    }
    return 0;
}
static int returns_to_interpreter(uint32_t v0) {
    uint32_t todo[32]; int n = 0, steps = 0, exits = 0;
    todo[n++] = v0;
    while (n) {
        uint32_t v = todo[--n];
        for (;;) {
            if (++steps > 96 || !find(v) || (v & 1)) return 0;
            const insn_t *in = decode_at(v);
            if (!in || (in->opcode == 0 && rd16(v + 2) == 0)) return 0;
            if (in->op == OP_BRA || (in->op == OP_JMP && (in->src.mode == EA_ABS || in->src.mode == EA_PCD16))) {
                uint32_t x = in->op == OP_BRA ? in->target : in->src.value & 0xFFFFFF;
                if (x >= v0 && x < v + 2) return 0;            /* loops back into the fragment */
                if (x > v && x < v0 + 192) { v = x; continue; } /* forward inside the fragment */
                if (!reaches_indirect(x)) return 0;
                exits++; break;
            }
            switch (in->op) {
            case OP_BCC: case OP_DBCC:
                if (in->target < v0 || in->target > v0 + 192) return 0;
                if (in->target > v && n < 32) todo[n++] = in->target;
                break;
            case OP_RTS: case OP_RTE: case OP_RTR: case OP_JMP: case OP_ILLEGAL: case OP_LINEA: case OP_LINEF:
            case OP_STOP: case OP_TRAP: case OP_RESET:
                return 0;
            default: break;
            }
            v += (uint32_t)in->len;
        }
    }
    return exits > 0;
}
static void scan_selfword_code(void) {
    if (!s_selfword_dispatch) return;
    for (int ri = 0; ri < s_nreg; ri++) {
        region_t *r = &s_reg[ri];
        for (uint32_t off = 0; off + 2 <= r->size; off += 2) {
            uint32_t x = r->base + off;
            uint32_t v = (x + (uint32_t)(int32_t)(int16_t)rd16(x)) & 0xFFFFFF;
            region_t *vr = find(v);
            if (!vr || (v & 1) || v == x || (vr->flags[(v - vr->base) >> 1] & F_SEED)) continue;
            if (!returns_to_interpreter(v)) continue;
            add_seed(v);
            vr->flags[(v - vr->base) >> 1] |= F_WEAK;
            s_selfword_seeds++;
        }
    }
}

/* NGL: jump tables with 4-byte slots whose base the caller passes in An (Pleasure Goal $0BD23E: `jmp
 * 0(a1,d1.w)`, a1 from the caller, variant a1 + $100; verified with REA/Rizin). The base is unknown at the
 * jump site, hence brute force: runs of at least four valid slots (`rts; nop`, `jmp d16(pc)`, `bra.w`)
 * anywhere in the image - every slot becomes a weak entry. */
static size_t s_slot_seeds;
static int slot_ok(uint32_t a) {
    uint16_t w = rd16(a), w2 = rd16(a + 2);
    if (w == 0x4E75 && w2 == 0x4E71) return 1;            /* rts; nop */
    if ((w == 0x4EFA || w == 0x6000) && !(w2 & 1)) {       /* jmp d16(pc) / bra.w */
        uint32_t t = (a + 2 + (uint32_t)(int32_t)(int16_t)w2) & 0xFFFFFF;
        return find(t) != NULL;
    }
    return 0;
}
static void scan_slot_tables(void) {
    for (int ri = 0; ri < s_nreg; ri++) {
        region_t *r = &s_reg[ri];
        for (uint32_t off = 0; off + 4 <= r->size; ) {
            uint32_t a = r->base + off, n = 0;
            while (off + 4 * (n + 1) <= r->size && slot_ok(a + 4 * n)) n++;
            if (n >= 4) {
                for (uint32_t k = 0; k < n; k++) {
                    uint32_t v = a + 4 * k;
                    if (r->flags[(v - r->base) >> 1] & F_SEED) continue;
                    add_seed(v);
                    r->flags[(v - r->base) >> 1] |= F_WEAK;
                    s_slot_seeds++;
                }
                off += 4 * n;
            } else off += 2;
        }
    }
}

/* NGL: offset table T with a separate base B, the result is stored instead of jumped to (Samurai Shodown III
 * $069FB2: lea $85DA2.l,a0; move.w 0(a0,d0.w),d0; lea $6A056(pc),a0; adda.w d0,a0; jsr $12BA2 - object with
 * handler B + T[i]; verified with REA/Rizin and a runtime watch). */
static size_t s_offtab_seeds;
static void scan_offset_table(uint32_t t, uint32_t b, int bounded) {
    for (int k = 0; k < 256 && (!bounded || t + 2u * k < b); k++) {
        if (!find(t + 2u * k)) break;
        uint32_t v = (b + (uint32_t)(int32_t)(int16_t)rd16(t + 2u * k)) & 0xFFFFFF;
        region_t *vr = find(v);
        if (!vr || (v & 1) || !plausible_code(v)) {
            if (bounded) continue;  /* unused slots may precede a valid handler */
            break;
        }
        if (vr->flags[(v - vr->base) >> 1] & F_SEED) continue;
        add_seed(v);
        vr->flags[(v - vr->base) >> 1] |= F_WEAK;
        s_offtab_seeds++;
    }
}

/* An indexed word can be relative to a different base. Match the producer
 * chain through the object store, even when the eventual call is elsewhere.
 * MOVE.W (At,Xn),Dm / LEA B,Ab / LEA (Ab,Dm.W),Ac / MOVE.L Ac,d(Aobj).
 * The distance from T to B bounds the candidate table. */
static void scan_stored_offset(const insn_t *load, uint32_t next, uint32_t table) {
    if (!table || (table & 1) || load->src.mode != EA_IDX) return;
    const insn_t *base = decode_at(next);
    uint32_t b;
    if (!base || base->op != OP_LEA || base->src.patched || !static_target(&base->src, &b) ||
        (b & 1) || b <= table || b - table > 512 || !find(b)) return;
    const insn_t *sum = decode_at(next + base->len);
    if (!sum || sum->op != OP_LEA || sum->src.mode != EA_IDX || sum->src.disp || sum->src.xlong ||
        sum->src.reg != base->dst.reg || sum->src.xreg != load->dst.reg) return;
    const insn_t *store = decode_at(sum->addr + sum->len);
    if (!store || store->op != OP_MOVE || store->size != 4 || store->src.mode != EA_AN ||
        store->src.reg != sum->dst.reg || store->dst.mode != EA_D16) return;
    scan_offset_table(table, b, 1);
}

/* NGL: table of absolute 16-bit addresses - `movea.w T(pc,d0.w),An; jsr/jmp (An)`; movea.w sign-extends, so
 * code below $8000 (Street Slam $4554, $2BB8; verified with REA/Rizin). */
static size_t s_absw_seeds;
static void scan_absword_table(uint32_t t) {
    for (int k = 0; k < 256; k++) {
        if (!find(t + 2u * k)) break;
        uint32_t v = (uint32_t)(int32_t)(int16_t)rd16(t + 2u * k) & 0xFFFFFF;
        region_t *vr = find(v);
        if (!vr || (v & 1) || !plausible_code(v)) break;
        if (vr->flags[(v - vr->base) >> 1] & F_SEED) continue;
        add_seed(v);
        vr->flags[(v - vr->base) >> 1] |= F_WEAK;
        s_absw_seeds++;
    }
}

static int static_target(const ea_t *e, uint32_t *t) {
    if (e->mode == EA_ABS || e->mode == EA_PCD16) { *t = e->value & 0xFFFFFF; return 1; }
    return 0;
}
/* NGL: call through a code pointer constant in the ROM: movea.l P.l,An; jsr (An) right before (Shogi no Tatsujin
 * $02D178: P = $0281FC holds the text routine $0289D0, whose string follows the jsr) */
static int rom_pointer_call(uint32_t at, const insn_t *in, uint32_t *t) {
    if (in->op != OP_JSR || in->src.mode != EA_IND || at < 6) return 0;
    if (rd16(at - 6) != (0x2079 | (in->src.reg & 7) << 9)) return 0;
    uint32_t p = rd32(at - 4) & 0xFFFFFF;
    if (!in_own(p) || (p & 1)) return 0;
    uint32_t v = rd32(p) & 0xFFFFFF;
    if (!in_own(v) || (v & 1)) return 0;
    *t = v;
    return 1;
}

/* ---- NGL: subroutines with inline parameters ---- Some routines read data behind their call site and return
 * past it (AoF2 $0007E8: list of offset/value pairs up to a negative word, 89 call sites). Statically this
 * looks like code after the jsr. Detection: the routine reads a longword from (A7)/d(A7) and later writes one
 * back there. Track the return slot and address registers statically to locate the continuation. */
static int is_sp_slot(const ea_t *e) { return (e->mode == EA_D16 || e->mode == EA_IND) && e->reg == 7; }

/* NGL: constant shift of the return address (addi/addq #n,(a7) as the only change) - Ragnagard $0BD4: movea.l
 * (a7),a1 ... addi.l #$E,(a7); 0 = no such constant */
static uint32_t s_ret_adj_t = 0xFFFFFFFF; static int32_t s_ret_adj;
/* NGL: change of the stack depth (bytes pushed since the callee's entry) by one instruction. Returns 0 and sets
 * *unknown when A7 gets a value the scan cannot follow (move to A7, adda Dn, unlk). */
#define NGL_DEPTH_UNKNOWN (-0x40000000)
static int32_t stack_delta(const insn_t *in, int *unknown) {
    int32_t d = 0;
    *unknown = 0;
    const ea_t *e[2] = { &in->src, &in->dst };
    if (in->op == OP_MOVEM_TO_MEM || in->op == OP_MOVEM_TO_REG) {
        uint16_t m = in->reglist; int n = 0; while (m) { n += m & 1; m >>= 1; }
        if (in->op == OP_MOVEM_TO_MEM && in->dst.mode == EA_PREDEC && in->dst.reg == 7) return n * in->size;
        if (in->op == OP_MOVEM_TO_REG && in->src.mode == EA_POSTINC && in->src.reg == 7)
            return (in->reglist >> 15 & 1) ? (*unknown = 1, 0) : -n * in->size;   /* bit 15 = A7 itself */
        return 0;
    }
    if (in->op == OP_PEA) return 4;
    if (in->op == OP_LINK) { if (in->src.reg == 7) *unknown = 1; return 4 - in->data; }
    if (in->op == OP_UNLK) { *unknown = 1; return 0; }
    if (in->op == OP_JSR || in->op == OP_BSR || in->op == OP_RTS || in->op == OP_RTE || in->op == OP_RTR) return 0;
    for (int k = 0; k < 2; k++) {
        if (e[k]->reg != 7) continue;
        int sz = in->size == 1 ? 2 : in->size;
        if (e[k]->mode == EA_PREDEC) d += sz;
        else if (e[k]->mode == EA_POSTINC) d -= sz;
    }
    if (in->dst.mode == EA_AN && in->dst.reg == 7) {
        if (in->op == OP_ADDQ) return d - in->data;
        if (in->op == OP_SUBQ) return d + in->data;
        if (in->op == OP_ADDA && in->src.mode == EA_IMM) return d - (int32_t)in->src.value;
        if (in->op == OP_SUBA && in->src.mode == EA_IMM) return d + (int32_t)in->src.value;
        if (in->op == OP_LEA && in->src.reg == 7 && (in->src.mode == EA_D16 || in->src.mode == EA_IND))
            return d - (in->src.mode == EA_D16 ? in->src.disp : 0);
        if (in->op != OP_CMPA) *unknown = 1;
    }
    if (in->op == OP_EXG && ((in->src.mode == EA_AN && in->src.reg == 7) || (in->dst.mode == EA_AN && in->dst.reg == 7)))
        *unknown = 1;
    return d;
}

static int ret_modifier(uint32_t t) {
    static uint32_t cache_a[4096]; static int8_t cache_v[4096]; static int32_t cache_adj[4096];
    uint32_t h = (t >> 1) & 4095;
    if (cache_a[h] == t + 1) { s_ret_adj_t = t; s_ret_adj = cache_adj[h]; return cache_v[h]; }
    int rd = 0, wr = 0, adj_ok = 1; int32_t adj = 0;
    /* NGL: only the slot that holds the return address counts. Track the stack depth since the callee's entry
     * per path, and address registers set by lea d(a7),An (ADK $03D510). Stakes Winner 2 $001888 saves eight
     * registers, reads an argument with movea.l $24(a7),a1 and advances another one with addq.l #2,$28(a7);
     * both are argument slots, the return address is at $20(a7). */
    typedef struct { uint32_t a; int32_t depth; uint8_t alias; int32_t alias_off[8]; } ret_work_t;
    /* NGL: bounded search across both arms of conditional branches instead of only linearly - Ninja Commando
     * $C080 branches via beq.w into the actual routine $A68E (movea.l (sp)+,a0 ... jmp (a0)). This is a pre-filter for continuation analysis. */
    ret_work_t work[64]; uint32_t seen[256]; int nw = 0, ns = 0;
    memset(&work[0], 0, sizeof work[0]);
    work[nw++].a = t;
#define SLOT(e) ((((e)->mode == EA_IND || (e)->mode == EA_D16) && w.depth != NGL_DEPTH_UNKNOWN) && \
    (((e)->reg == 7 && ((e)->mode == EA_D16 ? (e)->disp : 0) == w.depth) || \
     ((e)->reg != 7 && (w.alias >> ((e)->reg & 7) & 1) && ((e)->mode == EA_D16 ? (e)->disp : 0) == w.alias_off[(e)->reg & 7])))
    while (nw && ns < 256 && !(rd && wr)) {
        ret_work_t w = work[--nw];
        uint32_t a = w.a;
        for (int i = 0; i < 64 && ns < 256; i++) {
            int dup = 0;
            for (int k = 0; k < ns && !dup; k++) dup = seen[k] == a;
            if (dup) break;
            seen[ns++] = a;
            const insn_t *in = decode_at(a);
            if (!in) break;
            if ((in->op == OP_MOVE || in->op == OP_MOVEA) && in->size == 4 &&
                (SLOT(&in->src) || (in->src.mode == EA_POSTINC && in->src.reg == 7 && w.depth == 0))) rd = 1;
            if (rd && (in->op == OP_MOVE || in->op == OP_ADDQ || in->op == OP_ADD || in->op == OP_ADDA ||
                       in->op == OP_ADDI) &&
                in->size == 4 && SLOT(&in->dst)) {
                wr = 1;
                int32_t v = (in->op == OP_ADDQ || in->op == OP_ADDI) && in->src.mode == EA_IMM ? (int32_t)in->src.value :
                            in->op == OP_ADDQ ? (int32_t)in->data : 0;
                if (!v || (adj && adj != v)) adj_ok = 0; else adj = v;
            }
            /* variant "pop the return address, jump past it" (AoF2 $000768) */
            if (rd && in->op == OP_JMP && (in->src.mode == EA_IND || in->src.mode == EA_D16) && in->src.reg != 7) { wr = 1; adj_ok = 0; }
            if (in->op == OP_LEA && (in->src.mode == EA_D16 || in->src.mode == EA_IND) && in->src.reg == 7 &&
                (in->dst.reg & 7) != 7) {
                int r = in->dst.reg & 7;
                if (w.depth != NGL_DEPTH_UNKNOWN) {
                    w.alias |= (uint8_t)(1u << r);
                    w.alias_off[r] = w.depth - (in->src.mode == EA_D16 ? in->src.disp : 0);
                } else w.alias &= (uint8_t)~(1u << r);
            } else if ((in->op == OP_LEA || in->op == OP_MOVEA) && (in->dst.reg & 7) != 7)
                w.alias &= (uint8_t)~(1u << (in->dst.reg & 7));
            if (w.depth != NGL_DEPTH_UNKNOWN) {
                int unknown;
                int32_t dd = stack_delta(in, &unknown);
                w.depth = unknown ? NGL_DEPTH_UNKNOWN : w.depth + dd;
            }
            /* follow static jmp targets like bra (Over Top: jsr $3648 -> vector jmp $3DD2.l -> text routine) */
            if (in->op == OP_JMP) { uint32_t jt; if (static_target(&in->src, &jt)) { a = jt; continue; } break; }
            if (in->op == OP_RTS || in->op == OP_RTE) break;
            if (in->op == OP_BRA) { a = in->target; continue; }
            if ((in->op == OP_BCC || in->op == OP_DBCC) && nw < 64) { work[nw] = w; work[nw++].a = in->target; }
            a += (uint32_t)in->len;
        }
    }
#undef SLOT
    s_ret_adj_t = t; s_ret_adj = (rd && wr && adj_ok && adj > 0 && adj < 0x400 && !(adj & 1)) ? adj : 0;
    cache_a[h] = t + 1; cache_v[h] = (int8_t)(rd && wr); cache_adj[h] = s_ret_adj;
    return rd && wr;
}

/* NGL: a call that keeps its continuation in An: movea.l (a7)+,An; inline operands read through (An)+ or skipped with
 * adda.w #n,An; then either move.l An,-(a7) (returns there later, Samurai Shodown V $01B186) or move.l An,<memory>
 * and a return to the caller's caller, resumed later by a jmp through the stored address (Samurai Shodown V
 * $01B3F0: wait with a frame count, resumed by movea.l $C0(a4),a0; jmp (a0)). Forward conditional branches are
 * stepped over. The continuation is the call's next address plus the inline bytes. */
static int saved_continuation(uint32_t t, uint32_t next, uint32_t *r) {
    const insn_t *in = decode_at(t);
    if (!in || !((in->op == OP_MOVEA || in->op == OP_MOVE) && in->size == 4 && in->src.mode == EA_POSTINC &&
                 in->src.reg == 7 && in->dst.mode == EA_AN && (in->dst.reg & 7) != 7)) return 0;
    int an = in->dst.reg & 7, stored = 0;
    uint32_t used = 0, a = t + (uint32_t)in->len, at_store = 0;
    for (int i = 0; i < 24; i++) {
        if (!(in = decode_at(a))) break;
        if (in->op == OP_MOVE && in->size == 4 && in->src.mode == EA_AN && (in->src.reg & 7) == an) {
            if (in->dst.mode == EA_PREDEC && (in->dst.reg & 7) == 7) {
                if (used & 1) return 0;
                *r = next + used;
                return 1;
            }
            if (in->dst.mode >= EA_IND && in->dst.mode <= EA_ABS && (in->dst.reg & 7) != 7) { stored = 1; at_store = used; }
            a += (uint32_t)in->len;
            continue;
        }
        if (in->op == OP_BCC && in->target > a) { a += (uint32_t)in->len; continue; }
        if (in->op == OP_BRA && in->target > a) { a = in->target; continue; }
        if (in->op == OP_RTS) break;
        switch (in->op) {
        case OP_BRA: case OP_BCC: case OP_DBCC: case OP_JMP: case OP_JSR: case OP_BSR: case OP_RTE:
        case OP_RTR: case OP_TRAP: case OP_ILLEGAL: case OP_LINEA: case OP_LINEF: case OP_STOP:
            i = 24;                                   /* end of the straight path: a stored An decides */
            continue;
        default: break;
        }
        if ((in->op == OP_ADDA || in->op == OP_ADDQ) && in->dst.mode == EA_AN && (in->dst.reg & 7) == an &&
            (in->src.mode == EA_IMM || in->op == OP_ADDQ)) {
            used += in->op == OP_ADDQ ? (uint32_t)in->data : in->src.value;
            a += (uint32_t)in->len;
            continue;
        }
        const ea_t *e[2] = { &in->src, &in->dst };
        for (int k = 0; k < 2; k++) {
            if (k == 1 && e[k]->mode == EA_AN && (e[k]->reg & 7) == an) return 0;          /* An overwritten */
            if ((e[k]->mode == EA_POSTINC || e[k]->mode == EA_PREDEC) && (e[k]->reg & 7) == an) {
                if (e[k]->mode == EA_PREDEC || in->size == 1) return 0;
                used += (uint32_t)in->size;
            }
            if (e[k]->mode >= EA_AN && e[k]->mode <= EA_IDX && (e[k]->reg & 7) == 7) return 0;
        }
        a += (uint32_t)in->len;
    }
    if (!stored || !at_store || (at_store & 1)) return 0;
    *r = next + at_store;
    return 1;
}

/* A return address used as a data cursor. Follow only the address-register
 * increments, never the callee's arithmetic or machine state. Branches may
 * have multiple exits (e.g. skip an entire record if no slot was free).
 * A backwards edge with no cursor movement cannot change the extent. */
static int cursor_continuation(uint32_t t, uint32_t next, uint32_t *result, int *speculative) {
    typedef struct { uint32_t pc; int reg, slot, used; } cursor_t;
    cursor_t work[96] = {{t, -1, 0, 0}};
    int count = 1, head = 0, length = -1;
    while (head < count && count < 94) {
        cursor_t c = work[head++];
        int seen = 0;
        for (int i = 0; i < head - 1; i++)
            if (work[i].pc == c.pc && work[i].reg == c.reg && work[i].used == c.used &&
                work[i].slot == c.slot) { seen = 1; break; }
        if (seen) continue;
        const insn_t *in = decode_at(c.pc);
        if (!in) continue;
        uint32_t pc = c.pc;
        c.pc += in->len;
        const ea_t *src = &in->src, *dst = &in->dst;
        if (in->op == OP_BRA || in->op == OP_BCC || in->op == OP_DBCC) {
            if (in->op != OP_BRA) work[count++] = c;
            if (in->target > pc || c.reg < 0) {
                c.pc = in->target;
                work[count++] = c;
            }
            continue;
        }
        if (in->op == OP_JMP && static_target(src, &c.pc)) {
            work[count++] = c;
            continue;
        }
        /* Helpers may preserve the cursor. Keep both possible continuations
           when the data flow crosses a call with unknown register effects. */
        if (in->op == OP_JSR || in->op == OP_BSR) {
            if (c.reg >= 0) { *speculative = 1; work[count++] = c; }
            continue;
        }
        if (in->op == OP_RTS || in->op == OP_RTE || in->op == OP_TRAP ||
            in->op == OP_ILLEGAL || in->op == OP_LINEA || in->op == OP_LINEF) continue;
        if (c.reg < 0) {
            if (in->op == OP_JMP) continue;
            if (in->op == OP_MOVEA && in->size == 4 && (is_sp_slot(src) ||
                (src->mode == EA_POSTINC && src->reg == 7))) {
                c.reg = dst->reg;
                c.slot = src->mode == EA_POSTINC ? -1 : src->disp;
            }
        } else if ((in->op == OP_JMP && (src->mode == EA_IND || src->mode == EA_D16) && src->reg == c.reg) ||
                   (in->op == OP_MOVE && in->size == 4 && src->mode == EA_AN && src->reg == c.reg &&
                    is_sp_slot(dst) && dst->disp == c.slot)) {
            int n = c.used + (in->op == OP_JMP ? src->disp : 0);
            if (length != -1 && length != n) return 0;
            if (n <= 0 || n > 0x2000 || (n & 1)) return 0;
            length = n;
            continue;
        } else if (in->op == OP_JMP) continue;
        else if (dst->mode == EA_AN && dst->reg == c.reg) {
            if (in->op == OP_ADDQ) c.used += in->data;
            else if (in->op == OP_ADDA && src->mode == EA_IMM && src->value <= 0x2000) c.used += src->value;
            else if (in->op == OP_LEA && src->mode == EA_D16 && src->reg == c.reg) c.used += src->disp;
            else continue;
        } else if (src->mode == EA_POSTINC && src->reg == c.reg) {
            c.used += in->size;
            /* A list of fixed-size records terminated by a negative or zero
             * word. Infer the stride from the straight path back to the read. */
            const insn_t *branch = decode_at(c.pc);
            /* A string scanned by MOVE.W (An)+,Dn / BNE back to the
               same read includes the terminating word in the cursor. */
            if (in->op == OP_MOVE && in->size == 2 && branch && branch->op == OP_BCC &&
                branch->cond == 6 && branch->target == pc) {
                while (c.used <= 0x2000) {
                    uint32_t at = next + c.used - 2;
                    if (!find(at)) return 0;
                    if (!rd16(at)) break;
                    c.used += 2;
                }
                c.pc += branch->len;
            }
            if (in->op == OP_MOVE && in->size == 2 && branch && branch->op == OP_BCC &&
                (branch->cond == 11 || branch->cond == 7) && branch->target > c.pc) {
                uint32_t a = c.pc + branch->len;
                int stride = 2;
                for (int i = 0; i < 32 && a < branch->target; i++) {
                    const insn_t *body = decode_at(a);
                    if (!body) break;
                    if (body->op == OP_BRA && body->target == pc) {
                        while (c.used <= 0x2000 && c.used >= 2) {
                            uint32_t at = next + c.used - 2;
                            if (!find(at)) return 0;
                            if (branch->cond == 11 ? (rd16(at) & 0x8000) : !rd16(at)) break;
                            c.used += stride;
                        }
                        c.pc = branch->target;
                        break;
                    }
                    if (body->op != OP_MOVE || body->src.mode != EA_POSTINC || body->src.reg != c.reg) break;
                    stride += body->size;
                    a += body->len;
                }
            }
        }
        if (c.used >= 0 && c.used <= 0x2000) work[count++] = c;
    }
    if (length <= 0 || head < count || !find(next + length)) return 0;
    *result = next + length;
    return 1;
}

static int inline_continuation_own(uint32_t t, uint32_t next, uint32_t *r, int *by_const) {
    *by_const = 0;
    if (saved_continuation(t, next, r)) return 1;
    if (!ret_modifier(t)) return 0;
    int32_t cadj = s_ret_adj;
    int speculative = 0;
    if (cursor_continuation(t, next, r, &speculative)) {
        if (speculative) *by_const = 2;
        return 1;
    }
    if (cadj) { *r = next + (uint32_t)cadj; *by_const = 1; return 1; }
    /* The displacement of a variable length string is unknown. A call
       consuming its return address can still terminate a plausible path. */
    *by_const = -1;
    return 0;
}
static int inline_continuation(uint32_t t, uint32_t next, uint32_t *r, int *by_const) {
    if (in_own(t)) return inline_continuation_own(t, next, r, by_const);
    if (!s_nfreg) { *by_const = 0; return 0; }
    s_foreign = 1;                                   /* NGL: callee in another module (--callee) */
    int ok = inline_continuation_own(t, next, r, by_const);
    s_foreign = 0;
    return ok && in_own(*r);
}

static void explore(uint32_t seed) {
    s_gen++;
    uint32_t *stack = NULL, *list = NULL;
    size_t nstack = 0, capstack = 0, nlist = 0, caplist = 0;
#define PUSH(v) do { if (nstack == capstack) { capstack = capstack ? capstack * 2 : 256; \
    stack = (uint32_t *)realloc(stack, capstack * 4); } stack[nstack++] = (v); } while (0)
    /* Table bases seen in this routine: what `lea tbl(pc),An` left in each
     * address register, and the last `move.w tbl(pc,Xn),Dn` offset table. */
    uint32_t lea_pc[8] = {0};
    uint32_t lea_seen[8][8] = {{0}};                /* NGL: every PC-relative lea per An in this routine */
    int idx_word[8];                                /* NGL: Dn = word from (An,Xn): An + 1, else 0 */
    uint32_t ptr_tab[8] = {0};
    uint8_t rec_size[8] = {0};                      /* NGL: Dn = index * record size (mulu.w #k,Dn) */
    int selfword[8] = {0};                          /* NGL: An = Am + word read by adda.w (Am)+,An */                      /* NGL: An = long from table T (movea.l T(pc,Dn),An) */
    for (int k = 0; k < 8; k++) idx_word[k] = 0;
    uint32_t lea_back[8] = {0}, lea_fwd[8] = {0};   /* NGL: lea base after suba/adda Dn,An */
    uint32_t self_rel[8] = {0};                     /* NGL: An = T + word from T (self-relative table) */
    uint32_t two_level[8] = {0};                    /* NGL: An = T1 + word from T1, T1 = T0 + word from T0 */
    uint32_t absw_tab[8] = {0};                     /* NGL: An = word from T (movea.w T(pc,Dn),An) */
    uint32_t dword_tab[8] = {0}, dself_rel[8] = {0}; /* NGL: Dn = word from T or T + word from T */
    uint32_t word_table = 0;
    uint32_t long_table = 0;                        /* NGL: last move.l tbl(pc,Xn),Dn */
    uint8_t seg_st[8] = {0}, seg_h[8] = {0}, seg_a[8] = {0};   /* NGL: moveq #H,Dn; swap Dn; move.w ..,Dn */
    uint8_t prm[8] = {0};                           /* NGL: An = table passed in + word from it */
    uint32_t dptab[8] = {0}, ptab_rel[8] = {0};     /* NGL: Dn = word via a table pointer; An = that pointer + Dn */
    region_t *sr = find(seed);
    const int weak_seed = sr && (sr->flags[(seed - sr->base) >> 1] & (F_WEAK | F_DATA));
    PUSH(seed);
    while (nstack) {
        uint32_t a = stack[--nstack];
        region_t *r = find(a);
        if (!r || (a & 1)) continue;
        uint32_t w = (a - r->base) >> 1;
        if (r->visit[w] == s_gen) continue;
        const insn_t *in = decode_at(a);
        if (!in) continue;
        /* NGL: a zero run (8 zero bytes = ori.b #0,d0 twice) is not code but empty memory - do not include
         * it; the path ends there with a return to the dispatcher (interpreter). KOF 2000: the SMA bank base
         * $62D000 extends past the end of the P-ROM, otherwise one routine ran over ~241000 zero instructions
         * (81 MB of C). Only for weak entries (pointer hit/sweep); entries from the profile stay unchanged. */
        if (weak_seed && in->opcode == 0x0000 && in->src.value == 0 && a + 8 <= r->base + r->size &&
            rd16(a + 4) == 0 && rd16(a + 6) == 0) { s_zero_runs++; continue; }
        r->visit[w] = s_gen;
        if (nlist == caplist) { caplist = caplist ? caplist * 2 : 256; list = (uint32_t *)realloc(list, caplist * 4); }
        list[nlist++] = a;
        uint32_t next = a + (uint32_t)in->len, t;
        if (((in->op == OP_LEA || in->op == OP_PEA) && in->src.mode == EA_PCD16) ||
            (s_copy_targets && in->op == OP_LEA && in->src.mode == EA_ABS))
            note_code_pointer_at(in->src.value, in->src.mode == EA_PCD16);
        if (in->src.mode == EA_IMM && in->size == 4 && (in->op == OP_MOVE || in->op == OP_MOVEA))
            note_code_pointer(in->src.value);
        /* NGL: remember absolute data accesses - such a target is more likely a variable than an entry */
        if (in->op != OP_JMP && in->op != OP_JSR && in->op != OP_LEA && in->op != OP_PEA) {
            const ea_t *eas[2] = { &in->src, &in->dst };
            for (int e = 0; e < 2; e++)
                if (eas[e]->mode == EA_ABS) {
                    region_t *dr = find(eas[e]->value);
                    if (dr) dr->flags[((eas[e]->value & 0xFFFFFF) - dr->base) >> 1] |= F_DATA;
                }
        }
        if (in->op == OP_LEA && in->src.mode == EA_PCD16) {
            lea_pc[in->dst.reg] = in->src.value; lea_back[in->dst.reg] = lea_fwd[in->dst.reg] = self_rel[in->dst.reg] = two_level[in->dst.reg & 7] = 0;
            for (int k = 0; k < 8; k++) {
                if (lea_seen[in->dst.reg & 7][k] == in->src.value) break;
                if (!lea_seen[in->dst.reg & 7][k]) { lea_seen[in->dst.reg & 7][k] = in->src.value; break; }
            }
        }
        if (in->op == OP_ADDA && in->size == 2 && in->src.mode == EA_POSTINC) selfword[in->dst.reg & 7] = 1;
        else if ((in->op == OP_LEA || in->op == OP_MOVEA) && in->src.mode != EA_IND) selfword[in->dst.reg & 7] = 0;
        if (in->op == OP_JMP && in->src.mode == EA_IND && selfword[in->src.reg & 7]) s_selfword_dispatch = 1;
        if (in->op == OP_MOVEA && (in->dst.reg & 7) < 8)
            ptr_tab[in->dst.reg & 7] = in->size == 4 && in->src.mode == EA_PCIDX ? (in->src.value & 0xFFFFFF) :
                                       in->size == 4 && in->src.mode == EA_IDX && lea_pc[in->src.reg & 7] ?
                                       ((lea_pc[in->src.reg & 7] + in->src.disp) & 0xFFFFFF) : 0;
        /* NGL: movea.l An,Am copies a table base (Super Dodge Ball $010C84: lea T,a0; move.w (a0,d1.w),d2;
         * movea.l a0,a1; adda.l d2,a1) */
        if (in->op == OP_MOVEA && in->size == 4 && in->src.mode == EA_AN && (in->dst.reg & 7) != (in->src.reg & 7)) {
            lea_pc[in->dst.reg & 7] = lea_pc[in->src.reg & 7];
            self_rel[in->dst.reg & 7] = two_level[in->dst.reg & 7] = 0;
            lea_back[in->dst.reg & 7] = lea_fwd[in->dst.reg & 7] = 0;
        }
        if (in->op == OP_MOVEA && in->size == 2) {
            uint32_t tb = in->src.mode == EA_PCIDX ? (in->src.value & 0xFFFFFF) :
                          (in->src.mode == EA_IDX && lea_pc[in->src.reg & 7]) ? lea_pc[in->src.reg & 7] + in->src.disp : 0;
            absw_tab[in->dst.reg & 7] = tb;
        }
        /* NGL: remember absolute table addresses (lea $xxxx.l,An / movea.l #imm,An) like PC-relative ones */
        if ((in->op == OP_LEA && in->src.mode == EA_ABS) ||
            (in->op == OP_MOVEA && in->size == 4 && in->src.mode == EA_IMM && find(in->src.value))) {
            lea_pc[in->dst.reg & 7] = in->src.value & 0xFFFFFF;
            lea_back[in->dst.reg & 7] = lea_fwd[in->dst.reg & 7] = self_rel[in->dst.reg & 7] = 0;
        }
        if (in->op == OP_ADDA && in->size == 2 && in->src.mode == EA_IDX && (in->dst.reg & 7) == in->src.reg &&
            lea_pc[in->src.reg])
            self_rel[in->src.reg] = lea_pc[in->src.reg] + in->src.disp;
        /* NGL: the index is a record number times the record size: mulu.w #k,Dn; adda.w d(An,Dn.w),An;
         * jmp (An) (Waku Waku 7 $04532C: records of 10 bytes, offset word first) */
        if (in->op == OP_ADDA && in->size == 2 && in->src.mode == EA_IDX && (in->dst.reg & 7) == in->src.reg &&
            lea_pc[in->src.reg] && in->src.xreg < 8 && rec_size[in->src.xreg])
            scan_record_run(lea_pc[in->src.reg], (uint32_t)in->src.disp, rec_size[in->src.xreg]);
        if (in->dst.mode == EA_DN)
            rec_size[in->dst.reg & 7] = in->op == OP_MULU && in->src.mode == EA_IMM && in->src.value >= 4 &&
                                        in->src.value <= 64 && !(in->src.value & 1) ? (uint8_t)in->src.value : 0;
        /* lea T(pc),a0; adda.w T(pc,d0.w),a0; jmp (a0)   (Ironclad $009E9C) */
        if (in->op == OP_ADDA && in->size == 2 && in->src.mode == EA_PCIDX &&
            lea_pc[in->dst.reg & 7] == (in->src.value & 0xFFFFFF))
            self_rel[in->dst.reg & 7] = in->src.value & 0xFFFFFF;
        if (in->op == OP_LEA && in->src.mode == EA_IDX && in->src.disp == 0 && in->src.xreg < 8 && !in->src.xlong &&
            lea_pc[in->src.reg & 7] && dword_tab[in->src.xreg] &&
            dword_tab[in->src.xreg] - lea_pc[in->src.reg & 7] < 16)
            for (int k = 0; k < 8 && lea_seen[in->src.reg & 7][k]; k++)
                scan_record_table(lea_seen[in->src.reg & 7][k], dword_tab[in->src.xreg] - lea_pc[in->src.reg & 7]);
        if (in->op == OP_LEA && in->src.mode == EA_IDX && lea_pc[in->src.reg] && word_table &&
            word_table == lea_pc[in->src.reg] + in->src.disp)
            self_rel[in->dst.reg & 7] = word_table;
        if (in->op == OP_ADDA && in->size == 2 && in->src.mode == EA_DN && lea_pc[in->dst.reg & 7] &&
            dword_tab[in->src.reg & 7] && dword_tab[in->src.reg & 7] != lea_pc[in->dst.reg & 7])
            scan_offset_table(dword_tab[in->src.reg & 7], lea_pc[in->dst.reg & 7], 0);
        /* self-relative via a data register: move.w 0(a1,d0.w),d1; adda.l d1,a1; jsr (a1) (KOF '95 $0520D2) */
        /* NGL: An = pointer from table P, Dn = word from (An,Xn), adda Dn,An: each pointer of P is a
         * self-relative table (Super Dodge Ball $010264) */
        if (in->op == OP_MOVE && in->size == 2 && in->dst.mode == EA_DN)
            dptab[in->dst.reg & 7] = in->src.mode == EA_IDX && ptr_tab[in->src.reg & 7] ? ptr_tab[in->src.reg & 7] : 0;
        if (in->op == OP_ADDA && in->src.mode == EA_DN && dptab[in->src.reg & 7] &&
            dptab[in->src.reg & 7] == ptr_tab[in->dst.reg & 7])
            ptab_rel[in->dst.reg & 7] = ptr_tab[in->dst.reg & 7];
        else if (in->dst.mode == EA_AN && in->op != OP_ADDA) ptab_rel[in->dst.reg & 7] = 0;
        if ((in->op == OP_JSR || in->op == OP_JMP) && in->src.mode == EA_IND && ptab_rel[in->src.reg & 7]) {
            uint32_t pt = ptab_rel[in->src.reg & 7];
            for (int k = 0; k < 64; k++) {
                uint32_t t0 = rd32(pt + 4u * (uint32_t)k) & 0xFFFFFF;
                if (!find(pt + 4u * (uint32_t)k) || !find(t0) || (t0 & 1)) break;
                scan_selfrel_table(t0);
            }
        }
        if (in->op == OP_MOVE && in->size == 2 && in->src.mode == EA_D16 && in->src.disp == 2 && in->dst.mode == EA_DN) {
            const insn_t *nx = decode_at(next);
            if (nx && nx->op == OP_LEA && nx->src.mode == EA_IDX && nx->src.disp == 0 && !nx->src.xlong &&
                nx->src.xreg == (in->dst.reg & 7) && (nx->src.reg & 7) != (in->src.reg & 7)) s_keyed_lists = 1;
        }
        if (in->op == OP_BCLR && in->src.mode == EA_IMM && in->src.value == 0 && in->dst.mode == EA_DN) {
            const insn_t *nx = decode_at(next);
            if (nx && nx->op == OP_MOVEA && nx->size == 4 && nx->src.mode == EA_DN &&
                (nx->src.reg & 7) == (in->dst.reg & 7)) s_bit0_ptrs = 1;
        }
        if ((in->op == OP_JSR || in->op == OP_BSR)) {
            uint32_t ht; int hk;
            if ((in->op == OP_BSR ? (ht = in->target, 1) : static_target(&in->src, &ht)) &&
                (hk = selfrel_helper(ht))) {
                if (ptr_tab[hk - 1]) {
                    /* NGL: An from a pointer table, then the helper: every pointer is a self-relative table
                     * (Magical Drop III $036CAA: lea P(pc),a0; movea.l (a0,d0.w),a0; jsr $043352; jsr (a0)) */
                    ptab_rel[hk - 1] = ptr_tab[hk - 1];
                } else if (lea_pc[hk - 1]) {
                    if (self_rel[hk - 1] == lea_pc[hk - 1]) two_level[hk - 1] = lea_pc[hk - 1];
                    self_rel[hk - 1] = lea_pc[hk - 1];
                }
            }
        }
        if (in->op == OP_ADDA && in->src.mode == EA_DN && lea_pc[in->dst.reg & 7] &&
            dword_tab[in->src.reg & 7] == lea_pc[in->dst.reg & 7]) {
            /* NGL: a second self-relative step on the same register: T0 lists sub-tables T0 + w, each a
             * self-relative table of handlers (Magical Drop III $0267D0) */
            if (self_rel[in->dst.reg & 7] == lea_pc[in->dst.reg & 7]) two_level[in->dst.reg & 7] = lea_pc[in->dst.reg & 7];
            self_rel[in->dst.reg & 7] = lea_pc[in->dst.reg & 7];
        }
        if ((in->op == OP_SUBA || in->op == OP_ADDA) && in->src.mode == EA_DN && lea_pc[in->dst.reg & 7]) {
            int an = in->dst.reg & 7;
            if (in->op == OP_SUBA) lea_back[an] = lea_pc[an]; else lea_fwd[an] = lea_pc[an];
        }
        if ((in->op == OP_MOVE || in->op == OP_MOVEA) && in->size == 4) {
            if (in->src.mode == EA_PCIDX) scan_long_table(in->src.value);
            if (in->src.mode == EA_IDX && lea_pc[in->src.reg]) scan_long_table(lea_pc[in->src.reg] + in->src.disp);
            /* NGL: lea T(pc),An; move.l (An)+,X in a loop - a list of code pointers copied into a task table
             * (Blazing Star $0037D0: 48 task entries from $0038A2, resumed later by move.l 4(a0),-(a7); rts).
             * Weak entries: every pointer is vetted by plausible_code(), the scan stops at the first that is not. */
            if ((in->src.mode == EA_POSTINC || in->src.mode == EA_IND) && lea_pc[in->src.reg & 7])
                scan_long_list(lea_pc[in->src.reg & 7]);
        }
        if (in->op == OP_MOVE && in->size == 4 && in->dst.mode == EA_DN)
            long_table = in->src.mode == EA_PCIDX ? in->src.value & 0xFFFFFF :
                         in->src.mode == EA_IDX && lea_pc[in->src.reg & 7] ? lea_pc[in->src.reg & 7] + in->src.disp : 0;
        if (in->op == OP_MOVE && in->size == 2 && in->dst.mode == EA_DN) {
            scan_pc_indexed_call(in, next);
            if (in->src.mode == EA_PCIDX) word_table = in->src.value;
            if (in->src.mode == EA_IDX && lea_pc[in->src.reg]) word_table = lea_pc[in->src.reg] + in->src.disp;
            dword_tab[in->dst.reg & 7] = (in->src.mode == EA_IDX && lea_pc[in->src.reg]) ? word_table : 0;
            scan_stored_offset(in, next, dword_tab[in->dst.reg & 7]);
            dself_rel[in->dst.reg & 7] = 0;
            idx_word[in->dst.reg & 7] = in->src.mode == EA_IDX && in->src.disp == 0 ? (in->src.reg & 7) + 1 : 0;
        }
        /* NGL: the offset loaded into An: movea.w tbl(pc,d4.l),a0; jmp tbl(pc,a0.w) (Xeno Crisis CD $06DECE) */
        if (in->op == OP_MOVEA && in->size == 2 && in->src.mode == EA_PCIDX) word_table = in->src.value & 0xFFFFFF;
        /* NGL: move.w (a0,d0.w),d1; add.l a0,d1; movea.l d1,a0; jmp (a0)  (KOF '98 $016DDE) */
        if (in->op == OP_ADD && in->src.mode == EA_AN && in->dst.mode == EA_DN && dword_tab[in->dst.reg & 7] &&
            lea_pc[in->src.reg & 7] == dword_tab[in->dst.reg & 7])
            dself_rel[in->dst.reg & 7] = dword_tab[in->dst.reg & 7];
        if (in->op == OP_MOVEA && in->size == 4 && in->src.mode == EA_DN && dself_rel[in->src.reg & 7])
            self_rel[in->dst.reg & 7] = dself_rel[in->src.reg & 7];
        if (in->op == OP_MOVEQ && in->dst.mode == EA_DN) {
            seg_st[in->dst.reg & 7] = in->data >= 0 && in->data < 32; seg_h[in->dst.reg & 7] = (uint8_t)in->data;
        } else if (in->op == OP_SWAP) {
            seg_st[in->dst.reg & 7] = seg_st[in->dst.reg & 7] == 1 ? 2 : 0;
        } else if (in->dst.mode == EA_DN && !(in->op == OP_MOVE && in->size == 2 && seg_st[in->dst.reg & 7] == 2)) {
            seg_st[in->dst.reg & 7] = 0;
        }
        if (in->dst.mode == EA_AN && (in->op == OP_MOVEA || in->op == OP_LEA))
            seg_a[in->dst.reg & 7] = in->op == OP_MOVEA && in->size == 4 && in->src.mode == EA_DN &&
                                     seg_st[in->src.reg & 7] == 2 ? (uint8_t)(seg_h[in->src.reg & 7] + 1) : 0;
        if (in->dst.mode == EA_AN && (in->op == OP_MOVEA || in->op == OP_LEA))
            prm[in->dst.reg & 7] = in->op == OP_LEA && in->src.mode == EA_IDX && in->src.disp == 0 && in->src.xreg < 8 &&
                                   idx_word[in->src.xreg] == (in->src.reg & 7) + 1 && !lea_pc[in->src.reg & 7] &&
                                   !lea_seen[in->src.reg & 7][0] ? (uint8_t)((in->src.reg & 7) + 1) : 0;
        if ((in->op == OP_JMP || in->op == OP_JSR) && in->src.mode == EA_IND && prm[in->src.reg & 7])
            note_param_table(seed, prm[in->src.reg & 7] - 1);
        if ((in->op == OP_JMP || in->op == OP_JSR) && in->src.mode == EA_IDX && in->src.disp == 0 && in->src.xreg < 8 &&
            idx_word[in->src.xreg] == (in->src.reg & 7) + 1 && !lea_pc[in->src.reg & 7] && !lea_seen[in->src.reg & 7][0])
            note_param_table(seed, in->src.reg & 7);
        if ((in->op == OP_JMP || in->op == OP_JSR) && in->src.mode == EA_IND && seg_a[in->src.reg & 7])
            s_seg_hi |= 1u << (seg_a[in->src.reg & 7] - 1);
        if (in->op == OP_JMP || in->op == OP_JSR) {
            uint32_t base = 0;
            if (in->src.mode == EA_PCIDX) base = in->src.value;
            if (in->src.mode == EA_IDX && lea_pc[in->src.reg]) base = lea_pc[in->src.reg] + in->src.disp;
            if (base) {
                if (word_table) scan_word_table(word_table, base);
                if (long_table && in->src.xlong) scan_long_offset_table(long_table, base);
                scan_branch_table(base);
            }
            if (in->src.mode == EA_IDX && in->src.disp == 0 && in->src.xreg < 8 && !in->src.xlong &&
                lea_pc[in->src.reg & 7] && in->op == OP_JMP)
                note_threaded(lea_pc[in->src.reg & 7], a);
            /* NGL: also jsr (An) - Fight Fever $040D92: jsr (a3) runs code inside the script, which continues
             * the script with lea 4(pc),a3; rts */
            if (in->op == OP_JSR && (in->src.mode == EA_D16 || in->src.mode == EA_IND)) s_script_regs |= 1u << (in->src.reg & 7);
            /* NGL: move.w (An,Xn),Dn; jmp (An,Dn.w): self-relative word table at An; An can come from any lea
             * of the routine on another path, and a byte index can be negative (Shock Troopers 2nd Squad $A5F4:
             * a6 = $A608 or $A5FE, index ext.w of a byte) */
            if (in->src.mode == EA_IDX && in->src.disp == 0 && in->src.xreg < 8 &&
                idx_word[in->src.xreg] == (in->src.reg & 7) + 1)
                for (int k = 0; k < 8 + 64; k++) {
                    uint32_t t0;
                    if (k < 8) {
                        if (!(t0 = lea_seen[in->src.reg & 7][k])) continue;
                    } else {                                  /* tables listed in a pointer table (ST2 $1DA68) */
                        uint32_t pt = ptr_tab[in->src.reg & 7];
                        if (!pt) break;
                        t0 = rd32(pt + 4u * (uint32_t)(k - 8)) & 0xFFFFFF;
                        if (!find(t0) || (t0 & 1) || !find(pt + 4u * (uint32_t)(k - 8))) break;
                    }
                    scan_selfrel_table(t0);
                    for (uint32_t b = t0 - 2; b + 128 >= t0; b -= 2) {        /* negative indices */
                        uint32_t v = (t0 + (uint32_t)(int32_t)(int16_t)rd16(b)) & 0xFFFFFF;
                        if (!find(b) || !find(v) || (v & 1) || v <= t0 || !plausible_code(v)) break;
                        add_seed(v); s_selfrel++;
                    }
                }
            if (in->src.mode == EA_IND && lea_back[in->src.reg & 7]) scan_unrolled_back(lea_back[in->src.reg & 7]);
            if (in->src.mode == EA_IND && two_level[in->src.reg & 7]) scan_two_level(two_level[in->src.reg & 7]);
            else if (in->src.mode == EA_IND && self_rel[in->src.reg & 7]) {
                scan_selfrel_table(self_rel[in->src.reg & 7]);
                /* NGL: the table base can come from another lea on another path (Magical Drop III $044D42 /
                 * $044D4C, both followed by the same step) */
                for (int k = 0; k < 8 && lea_seen[in->src.reg & 7][k]; k++)
                    if (lea_seen[in->src.reg & 7][k] != self_rel[in->src.reg & 7]) scan_selfrel_table(lea_seen[in->src.reg & 7][k]);
            }
            if (in->src.mode == EA_IND && absw_tab[in->src.reg & 7]) scan_absword_table(absw_tab[in->src.reg & 7]);
            if (in->src.mode == EA_IND && lea_fwd[in->src.reg & 7]) scan_branch_table(lea_fwd[in->src.reg & 7]);
        }
        switch (in->op) {
        case OP_BRA:
            if (in->target <= a) mark_label(in->target);
            PUSH(in->target);
            break;
        case OP_BCC: case OP_DBCC:
            if (in->target <= a) mark_label(in->target);
            PUSH(in->target);
            PUSH(next);
            break;
        case OP_BSR: case OP_JSR: {
            int known = in->op == OP_BSR ? (t = in->target, 1) : (static_target(&in->src, &t) || rom_pointer_call(a, in, &t));
            if (known) add_seed(t);
            uint32_t r;
            int bc = 0;
            int sim = known && inline_continuation(t, next, &r, &bc);
            if (sim && bc == 1) s_ret_const++;
            if (!sim && bc < 0) {
                /* A byte string may end with FF in either byte of the final
                   word. Keep the normal continuation too. Candidates from
                   delimiters are weak, like linear sweep results. */
                int ends = 0;
                for (uint32_t p = next; p < next + 0x2000 && ends < 3 && find(p); p += 2) {
                    uint16_t w = rd16(p);
                    if ((w & 255) != 255 && (w >> 8) != 255) continue;
                    ends++;
                    uint32_t v = p + 2;
                    region_t *tr = find(v);
                    if (!tr || (tr->flags[(v - tr->base) >> 1] & F_SEED) || !plausible_code(v)) continue;
                    add_seed(v);
                    tr->flags[(v - tr->base) >> 1] |= F_WEAK;
                }
            }
            if (sim && r != next) {
                add_seed(r);                         /* continuation past the inline data */
                s_inline_calls++;
                /* NGL: code pointers in the inline data (Ragnagard: jsr $0BD4.w; dc.w $3200,$1FC4,$2000;
                 * "fixFOLR " - task registration with a 16-bit function address; REA/Rizin + breakpoint) */
                for (uint32_t q = next; q + 2 <= r && q + 2 - next <= 0x100; q += 2) {
                    uint32_t w = (uint32_t)(int32_t)(int16_t)rd16(q) & 0xFFFFFF, l = q + 4 <= r ? rd32(q) & 0xFFFFFF : 1;
                    uint32_t cand[2] = { w, l };
                    for (int c = 0; c < 2; c++) {
                        region_t *cr = find(cand[c]);
                        if (!cr || (cand[c] & 1) || cand[c] < 0x200 || (cr->flags[(cand[c] - cr->base) >> 1] & F_SEED)) continue;
                        if (!plausible_code(cand[c])) continue;
                        add_seed(cand[c]);
                        cr->flags[(cand[c] - cr->base) >> 1] |= F_WEAK;
                        s_inline_ptrs++;
                    }
                }
                if (bc != 2) break;                  /* skip only confirmed inline data */
            }
            /* NGL: do not stop at calls that remove the return address - task switches (yield, Ragnagard
             * $0D6A) save it and resume there later; only plausible_code ends there */
            if (known && noreturn_call(t)) s_noreturn++;
            mark_label(next); PUSH(next);
            break;
        }
        case OP_JMP:
            if (static_target(&in->src, &t)) add_seed(t);
            break;
        case OP_RTS: case OP_RTE: case OP_RTR: case OP_ILLEGAL: case OP_LINEA: case OP_LINEF:
            break;
        case OP_TRAP: case OP_TRAPV: case OP_CHK: case OP_DIVU: case OP_DIVS:
        case OP_MOVE_TO_SR: case OP_ANDI_SR: case OP_ORI_SR: case OP_EORI_SR: case OP_STOP:
            mark_label(next); PUSH(next);
            break;
        default:
            PUSH(next);
            break;
        }
    }
#undef PUSH
    free(stack);
    qsort(list, nlist, sizeof(uint32_t), cmp_u32);
    if (s_nrt == s_caprt) { s_caprt = s_caprt ? s_caprt * 2 : 1024; s_rt = (routine_t *)realloc(s_rt, (size_t)s_caprt * sizeof(routine_t)); }
    s_rt[s_nrt].seed = seed;
    s_rt[s_nrt].addrs = list;
    s_rt[s_nrt].n = (int)nlist;
    s_nrt++;
}

int rc_in_routine(const rc_ctx_t *ctx, uint32_t a) {
    int lo = 0, hi = ctx->n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (ctx->addrs[mid] == a) return 1;
        if (ctx->addrs[mid] < a) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

static int falls_through(op_t op) {
    switch (op) {
    case OP_BRA: case OP_JMP: case OP_JSR: case OP_BSR: case OP_RTS: case OP_RTE: case OP_RTR:
    case OP_ILLEGAL: case OP_LINEA: case OP_LINEF: case OP_TRAP: case OP_STOP:
    case OP_MOVE_TO_SR: case OP_ANDI_SR: case OP_ORI_SR: case OP_EORI_SR:
        return 0;
    default: return 1;
    }
}

static int32_t *owner_slot(uint32_t a) {
    region_t *r = find(a);
    return r ? &r->owner[(a - r->base) >> 1] : NULL;
}
static uint8_t flags_at(uint32_t a) {
    region_t *r = find(a);
    return r ? r->flags[(a - r->base) >> 1] : 0;
}

/* NGL: --limits FILE: a line for each instruction, "ADDRESS KIND GROUP": hexadecimal, a letter (emit.c), 0-3 */
static rc_limit_t s_limits[4096];
static int s_nlimits;
rc_limit_t *rc_limit(uint32_t addr)
{
    for (int i = 0; i < s_nlimits; i++) if (s_limits[i].addr == addr) return &s_limits[i];
    return NULL;
}
static int load_limits(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "error: cannot open %s\n", path); return 1; }
    char line[256];
    while (fgets(line, sizeof line, f)) {
        unsigned a, number = 0; char k; int g;
        const int n = sscanf(line, "%x %c %d %x", &a, &k, &g, &number);
        if (n < 3 || !strchr("RLSWrlszfmn", k) || (n == 4) != (k == 'm' || k == 'n') || g < 0 || g > 3 || s_nlimits == 4096) {
            fprintf(stderr, "error: limits: %s", line); fclose(f); return 1;
        }
        s_limits[s_nlimits++] = (rc_limit_t){ a, k, g, 0, number };
    }
    fclose(f);
    return 0;
}
/* a line that changed nothing is a mistake in the table: not a word is left out silently */
static int limits_unused(void)
{
    int bad = 0;
    for (int i = 0; i < s_nlimits; i++)
        if (!s_limits[i].used) { fprintf(stderr, "error: limits: %06X %c fits no instruction there\n", s_limits[i].addr, s_limits[i].kind); bad = 1; }
    return bad;
}

/* ---- output ---- */

static void emit_routine(FILE *o, int idx) {
    const routine_t *rt = &s_rt[idx];
    rc_ctx_t ctx = {rt->seed, rt->addrs, rt->n};
    fprintf(o, "\n/* routine $%06X: %d instructions */\nvoid %sr_%06X(void) {\n    switch (CPU.pc) {\n",
            rt->seed, rt->n, s_prefix, rt->seed);
    for (int i = 0; i < rt->n; i++) {
        int32_t *ow = owner_slot(rt->addrs[i]);
        if (ow && *ow == idx) fprintf(o, "    case 0x%06Xu: goto L_%06X;\n", rt->addrs[i], rt->addrs[i]);
    }
    fprintf(o, "    default: ng_bad_dispatch(CPU.pc); return;\n    }\n");
    for (int i = 0; i < rt->n; i++) {
        uint32_t a = rt->addrs[i];
        const insn_t *in = decode_at(a);
        fprintf(o, "L_%06X: /* %04X %s */\n    ", a, in->opcode, op_name(in->op));
        rc_emit_insn(o, &ctx, in);
        uint32_t next = a + (uint32_t)in->len;
        if (s_exact && (in->op == OP_MOVE_TO_SR || in->op == OP_ANDI_SR || in->op == OP_ORI_SR || in->op == OP_EORI_SR)) {
            /* mask changed: back to the dispatcher so that a pending interrupt is taken immediately */
            fprintf(o, "    CPU.pc = 0x%06Xu | ng_pc_hi; return;\n", next);
            continue;
        }
        if (s_exact && falls_through(in->op))
            fprintf(o, "    if (ng_cycles >= ng_next_event) { CPU.pc = 0x%06Xu | ng_pc_hi; return; }\n", next);
        if (falls_through(in->op) && (i + 1 >= rt->n || rt->addrs[i + 1] != next)) {
            if (rc_in_routine(&ctx, next)) fprintf(o, "    goto L_%06X;\n", next);
            else fprintf(o, "    CPU.pc = 0x%06Xu | ng_pc_hi; return;\n", next);
        }
    }
    fprintf(o, "}\n");
}

static FILE *open_out(const char *dir, const char *name) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "w");
    if (!f) fprintf(stderr, "error: cannot write %s\n", path);
    return f;
}

static const char k_banner[] =
    "/* Generated by m68krecomp from your own ROM dump. Derived from copyrighted\n"
    " * code: never commit or distribute this file. */\n";


/* NGL: bytes covered by translated instructions, without immediates the program overwrites (--patched-list):
   the code ranges and the guarded bytes of RAM modules both come from here */
static uint8_t *code_cover(const region_t *r) {
    uint8_t *cov = (uint8_t *)calloc(r->size, 1);
    for (int i = 0; i < s_nrt; i++)
        for (int k = 0; k < s_rt[i].n; k++) {
            uint32_t a = s_rt[i].addrs[k];
            const insn_t *in = decode_at(a);
            if (!in || a < r->base || a >= r->base + r->size) continue;
            for (uint32_t b = a; b < a + (uint32_t)in->len && b < r->base + r->size; b++)
                if (!(in->src.patched && b >= in->src.imm_at &&
                      b < in->src.imm_at + (in->size == 4 || in->src.mode == EA_ABS ? 4u : 2u)))
                    cov[b - r->base] = 1;
        }
    return cov;
}

#ifdef NGL_STATIC_CALLBACKS
/* Collect only decoded stores in this module. Require a complete layout on the
 * same address register. Actual object identity is checked at each write. */
enum { CALL_WORD = 1, SKIP_WORD = 2, TAIL_WORD = 4, POINTER = 8 };
static uint8_t fields[8][65536];

static int field_kind(const insn_t *in) {
    if (in->op != OP_MOVE || in->dst.mode != EA_D16) return 0;
    if (in->size == 4) return POINTER;
    if (in->size != 2 || in->src.mode != EA_IMM || in->src.patched) return 0;
    switch (in->src.value) {
    case 0x4EB9: return CALL_WORD;
    case 0x4E71: return SKIP_WORD;
    case 0x4EF9: return TAIL_WORD;
    default: return 0;
    }
}

int rc_callback_offset(const insn_t *in) {
    int kind = field_kind(in), result = -1;
    if (!kind) return -1;
    const uint8_t *f = fields[in->dst.reg];
    static const int layout[] = {CALL_WORD, POINTER, 0, CALL_WORD | SKIP_WORD,
                                 POINTER | SKIP_WORD, SKIP_WORD, TAIL_WORD, POINTER};
    for (int i = 0; i < 8; i++) {
        int base = in->dst.disp + 32768 - 2*i;
        if (!(layout[i] & kind) || base < 0 || base + 14 >= 65536) continue;
        int j = 0;
        while (j < 8 && (f[base + 2*j] & layout[j]) == layout[j]) j++;
        if (j != 8) continue;
        if (result >= 0) return -1;  /* ambiguous overlapping layouts */
        result = 2*i;
    }
    return result;
}

/* Find a local address calculation feeding MOVE.L (An),d(Am). The scan
 * bounds a candidate domain, not a proof of which paths reach the store.
 * A runtime binding must match both the source address and its literal. */
static int callback_table(const insn_t *store, uint32_t *base) {
    if (store->src.mode != EA_IND) return 0;
    int reg = store->src.reg;
    for (unsigned back = 2; back <= 64 && back <= store->addr; back += 2) {
        uint32_t a = store->addr - back;
        int32_t *owner = owner_slot(a);
        if (!owner || *owner < 0) continue;
        const insn_t *lea = decode_at(a);
        if (!lea || lea->op != OP_LEA || lea->dst.reg != reg || lea->src.patched ||
            !static_target(&lea->src, base)) continue;
        int indexed = 0;
        uint32_t pc = a + lea->len;
        while (pc < store->addr) {
            const insn_t *op = decode_at(pc);
            if (!op || !op->len) return 0;
            if (op->dst.mode == EA_AN && op->dst.reg == reg) {
                if (indexed || op->op != OP_ADDA || op->size != 2 || op->src.mode != EA_DN) return 0;
                indexed = 1;
            }
            pc += op->len;
        }
        return pc == store->addr && indexed;
    }
    return 0;
}

static int emit_edge(FILE *out, const insn_t *in, int offset, int producer,
                     uint32_t source, uint32_t target) {
    if ((target & 1) || target >= 0x200000) return 0;
    int32_t *owner = owner_slot(target);
    if (!owner || *owner < 0) return 0;
    fprintf(out, "    {0x%06Xu, %d, 0x%08Xu, 0x%06Xu, %sr_%06X, %sr_%06X},\n",
            in->addr, offset, source, target, s_prefix, s_rt[producer].seed, s_prefix, s_rt[*owner].seed);
    return 1;
}

/* Sorted by writer and source. A signed word index can reach either side
 * of the base. Holes do not truncate sparse tables. Never read a replay. */
static void emit_callback_edges(FILE *out) {
    size_t count = 0;
    fprintf(out, "\n#include \"recomp_rt.h\"\nconst ngl_callback_edge_t %scallback_edges[] = {\n", s_prefix);
    for (int ri = 0; ri < s_nreg; ri++) {
        region_t *r = &s_reg[ri];
        for (uint32_t w = 0; w < r->size / 2; w++) {
            if (r->owner[w] < 0) continue;
            const insn_t *in = decode_at(r->base + w * 2);
            if (!in || in->size != 4) continue;
            int offset = rc_callback_offset(in);
            if (offset < 0) continue;
            uint32_t base;
            if (in->src.mode == EA_IMM && !in->src.patched) {
                count += emit_edge(out, in, offset, r->owner[w], UINT32_MAX, in->src.value);
            } else if (callback_table(in, &base) && !(base & 1)) {
                for (int d = -32768; d <= 32766; d += 2) {
                    uint32_t source = base + d;
                    if (source < r->base || source >= r->base + r->size ||
                        r->base + r->size - source < 4) continue;
                    count += emit_edge(out, in, offset, r->owner[w], source, rd32(source));
                }
            }
        }
    }
    if (!count) fprintf(out, "    {0},\n");
    fprintf(out, "};\nconst size_t %scallback_count = %zu;\n", s_prefix, count);
}
#endif

static int write_output(const char *dir, int nfiles, const char *game) {
#ifdef NGL_STATIC_CALLBACKS
    memset(fields, 0, sizeof fields);
    for (int i = 0; i < s_nrt; i++)
        for (int j = 0; j < s_rt[i].n; j++) {
            const insn_t *in = decode_at(s_rt[i].addrs[j]);
            int kind = field_kind(in);
            if (kind) fields[in->dst.reg][in->dst.disp + 32768] |= kind;
        }
#endif
    char hname[96];
    snprintf(hname, sizeof(hname), "%srecomp_common.h", s_prefix);
    FILE *h = open_out(dir, hname);
    if (!h) return -1;
    fprintf(h, "%s#pragma once\n#include <neogeorecomp/bus.h>\n#include <neogeorecomp/cpu.h>\n"
               "void ng_bad_dispatch(uint32_t pc);\n"
               "#ifdef _MSC_VER\n#pragma warning(disable: 4102 4189 4244 4146 4018)\n#endif\n"
               "#if defined(__GNUC__)\n#pragma GCC diagnostic ignored \"-Wunused-label\"\n"
               "#pragma GCC diagnostic ignored \"-Wunused-variable\"\n#endif\n", k_banner);
    if (s_nlimits) fprintf(h, "extern int ngl_limits[8];   /* the game's limits moved by so much (tools/limits) */\n");
#ifdef NGL_STATIC_CALLBACKS
    fprintf(h, "#define NGL_CALLBACK_ABI 6\n");
#endif
    fclose(h);

    for (int f = 0; f < nfiles; f++) {
        char name[64];
        snprintf(name, sizeof(name), "%srecomp_%02d.c", s_prefix, f);
        FILE *o = open_out(dir, name);
        if (!o) return -1;
        fprintf(o, "%s/* %s, part %d of %d */\n#include \"%s\"\n", k_banner, game, f + 1, nfiles, hname);
        for (int i = f; i < s_nrt; i += nfiles)
            if (s_rt[i].n || (!s_split_writable && s_block_limit == ROUTINE_MAX)) emit_routine(o, i);
        fclose(o);
    }

    char tname[96];
    snprintf(tname, sizeof(tname), "%srecomp_table.c", s_prefix);
    FILE *t = open_out(dir, tname);
    if (!t) return -1;
    fprintf(t, "%s#include <neogeorecomp/neogeo.h>\n\n", k_banner);
    for (int i = 0; i < s_nrt; i++)
        if (s_rt[i].n || (!s_split_writable && s_block_limit == ROUTINE_MAX))
            fprintf(t, "void %sr_%06X(void);\n", s_prefix, s_rt[i].seed);
    fprintf(t, "\nconst ng_func_entry_t %sng_recomp_table[] = {\n", s_prefix);
    size_t count = 0;
    for (int ri = 0; ri < s_nreg; ri++) {
        region_t *r = &s_reg[ri];
        for (uint32_t w = 0; w < r->size / 2; w++) {
            if (r->owner[w] < 0) continue;
            fprintf(t, "    {0x%06Xu, %sr_%06X},\n", r->base + w * 2, s_prefix, s_rt[r->owner[w]].seed);
            count++;
        }
    }
    fprintf(t, "};\nconst size_t %sng_recomp_count = %zu;\n", s_prefix, count);

#ifdef NGL_STATIC_CALLBACKS
    emit_callback_edges(t);
#endif
    /* NGL: bytes covered by translated instructions as ranges [start, end). The runtime uses them to detect
     * writes into translated code (self-modifying/overwritten code). */
    fprintf(t, "\nconst uint32_t %sng_code_ranges[][2] = {\n", s_prefix);
    size_t nranges = 0;
    for (int ri = 0; ri < s_nreg; ri++) {
        region_t *r = &s_reg[ri];
        uint8_t *cov = code_cover(r);
        for (uint32_t o = 0; o < r->size; ) {
            if (!cov[o]) { o++; continue; }
            uint32_t e = o;
            while (e < r->size && cov[e]) e++;
            fprintf(t, "    {0x%06Xu, 0x%06Xu},\n", r->base + o, r->base + e);
            nranges++;
            o = e;
        }
        free(cov);
    }
    if (!nranges) fprintf(t, "    {0u, 0u},\n");
    fprintf(t, "};\nconst size_t %sng_code_nranges = %zu;\n", s_prefix, nranges);
    if (s_ram) {
        /* NGL: bytes under the code ranges - the runtime only activates a RAM module if the RAM content there
         * matches exactly (code copied at runtime, several variants per address) */
        fprintf(t, "const uint8_t %sng_code_bytes[] = {", s_prefix);
        size_t nb = 0;
        for (int ri = 0; ri < s_nreg; ri++) {
            region_t *r = &s_reg[ri];
            uint8_t *cov = code_cover(r);
            for (uint32_t o = 0; o < r->size; o++)
                if (cov[o]) { fprintf(t, "%s0x%02X", !nb ? "\n    " : nb % 16 ? "," : ",\n    ", r->data[o]); nb++; }
            free(cov);
        }
        fprintf(t, "%s};\n", nb ? "\n" : "0");
    }
    fclose(t);
    if (s_zero_runs) fprintf(stderr, "[m68krecomp] zero runs not translated: %ld\n", s_zero_runs);
    fprintf(stderr, "[m68krecomp] %d routines, %zu dispatch entries -> %s\n", s_nrt, count, dir);
    return 0;
}

static void add_region(const char *name, uint32_t base, uint32_t size, const uint8_t *data) {
    region_t *r = &s_reg[s_nreg++];
    r->name = name; r->base = base; r->size = size; r->data = data;
    r->flags = (uint8_t *)calloc(size / 2, 1);
    r->owner = (int32_t *)malloc(size / 2 * sizeof(int32_t));
    for (uint32_t i = 0; i < size / 2; i++) r->owner[i] = -1;
    r->cache = (insn_t **)calloc(size / 2, sizeof(insn_t *));
    r->visit = (uint32_t *)calloc(size / 2, sizeof(uint32_t));
}

static uint32_t rd32(uint32_t a) {
    int ok = 1;
    return ((uint32_t)img_read16(a, &ok) << 16) | img_read16(a + 2, &ok);
}

static int load_entries(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "error: cannot open %s\n", path); return -1; }
    char line[64];
    int n = 0;
    while (fgets(line, sizeof(line), f)) {
        char *end;
        unsigned long v = strtoul(line, &end, 16);
        if (end != line) { add_seed((uint32_t)v); n++; }
    }
    fclose(f);
    fprintf(stderr, "[m68krecomp] %d extra entry points from %s\n", n, path);
    return 0;
}

/* NGL (ArcadeRecomp): code that hands on its own next address: lea d16(pc),An  jmp d16(Am). A program built that way
 * (Scorpion Engine: Blue And Red) reaches the start of such a chain only through an address made at runtime, so the
 * piece right behind a data table has no reference. The pair is code beyond doubt: the pair itself and every word
 * before it from which the CPU would run straight into it become entries. */
static void scan_handover_code(void) {
    size_t before = s_nwork;
    for (int ri = 0; ri < s_nreg; ri++) {
        region_t *r = &s_reg[ri];
        /* only starts of instructions count: a table in front can read as an instruction that swallows the real start */
        uint8_t *cov = (uint8_t *)calloc(r->size, 1);
        for (int i = 0; i < s_nrt; i++)
            for (int k = 0; k < s_rt[i].n; k++)
                if (s_rt[i].addrs[k] >= r->base && s_rt[i].addrs[k] < r->base + r->size) cov[s_rt[i].addrs[k] - r->base] = 1;
        for (uint32_t off = 0; off + 8 <= r->size; off += 2) {
            const uint8_t *p = r->data + off;
            if ((p[0] & 0xf1) != 0x41 || p[1] != 0xfa || p[4] != 0x4e || (p[5] & 0xf8) != 0xe8) continue;
            const uint32_t next = off + 2 + (uint32_t)(int32_t)(int16_t)(p[2] << 8 | p[3]);
            if ((next & 1) || next >= r->size || !plausible_code(r->base + off)) continue;
            for (uint32_t back = 0; back <= 64 && back <= off; back += 2) {
                if (cov[off - back]) continue;
                uint32_t a = r->base + off - back;
                const insn_t *in;
                while (a < r->base + off && (in = decode_at(a)) && in->len > 0 && in->op != OP_ILLEGAL && in->op != OP_LINEA && in->op != OP_LINEF) a += (uint32_t)in->len;
                if (a == r->base + off && !(r->flags[(off - back) >> 1] & F_SEED) && plausible_code(r->base + off - back)) add_seed(r->base + off - back);
            }
            if (!cov[next] && plausible_code(r->base + next)) add_seed(r->base + next);
            /* parameters behind the jump (small numbers): the code goes on after them */
            if (r->data[next] < 0x10)
                for (uint32_t c = next + 2; c <= next + 16 && c < r->size; c += 2)
                    if (!cov[c] && plausible_code(r->base + c)) add_seed(r->base + c);
        }
        free(cov);
    }
    if (s_nwork > before) fprintf(stderr, "[m68krecomp] code that hands on its next address: %zu entries\n", s_nwork - before);
}

static int generate(const char *out, int nfiles, const char *name, int scan_pointers) {
    if (scan_pointers) {
        /* Code reached only through data (task tables, state pointers):
         * any aligned 32-bit value in the program that points at plausible
         * code becomes a seed. */
        size_t before = s_nwork;
        s_in_ptrscan = 1;
        for (int ri = 0; ri < s_nreg; ri++)
            for (uint32_t off = 0; off + 4 <= s_reg[ri].size; off += 2) {
                uint32_t v = rd32(s_reg[ri].base + off) & 0xFFFFFF;
                note_code_pointer(v);
                region_t *vr = find(v);
                if (vr && !(v & 1) && (vr->flags[(v - vr->base) >> 1] & F_PTRSCAN)) {
                    if (!vr->ptr_hits) vr->ptr_hits = (uint16_t *)calloc(vr->size / 2 + 1, sizeof(uint16_t));
                    if (vr->ptr_hits[(v - vr->base) >> 1] < 0xFFFF) vr->ptr_hits[(v - vr->base) >> 1]++;
                }
            }
        s_in_ptrscan = 0;
        fprintf(stderr, "[m68krecomp] pointer scan: %zu seeds\n", s_nwork - before);
    }

    while (s_nwork) explore(s_work[--s_nwork]);
    if (!s_ram) {
        scan_threaded(0);                            /* NGL: handlers of threaded code */
        scan_slot_tables();                          /* NGL: jump tables with a base from the caller */
        scan_script_fragments();                     /* NGL: native fragments in script data */
        scan_segment_words();                        /* NGL: 16-bit code words with a constant high word */
        scan_param_tables();                         /* NGL: self-relative tables passed in by the caller */
        scan_foreign_tables();                       /* NGL: tables used by code of another module */
        scan_bit0_pointers();                        /* NGL: code pointers with a flag in bit 0 */
        scan_keyed_lists();                          /* NGL: keyed self-relative lists */
        scan_selfword_code();                        /* NGL: code addressed by self-relative script words */
    }
    while (s_nwork) explore(s_work[--s_nwork]);
    if (!s_ram) {
        scan_threaded(1);                            /* NGL: threaded handlers that leave through a shared tail */
        while (s_nwork) explore(s_work[--s_nwork]);
    }
    if (!s_ram) for (int pass = 0; pass < 16; pass++) {
        scan_handover_code();
        if (!s_nwork) break;
        while (s_nwork) explore(s_work[--s_nwork]);
    }
    if (s_absw_seeds) fprintf(stderr, "[m68krecomp] tables of absolute 16-bit addresses: %zu entries\n", s_absw_seeds);
    if (s_selfword_seeds) fprintf(stderr, "[m68krecomp] code from self-relative script words: %zu entries\n", s_selfword_seeds);
    if (s_script_seeds) fprintf(stderr, "[m68krecomp] native fragments in script data: %zu entries\n", s_script_seeds);
    if (s_record_seeds) fprintf(stderr, "[m68krecomp] self-relative record tables: %ld entries\n", s_record_seeds);
    if (s_patched_moves) fprintf(stderr, "[m68krecomp] immediates and jump targets overwritten by the program: %ld\n", s_patched_moves);
    if (s_keyed_seeds) fprintf(stderr, "[m68krecomp] keyed self-relative lists: %ld entries\n", s_keyed_seeds);
    if (s_bit0_seeds) fprintf(stderr, "[m68krecomp] code pointers with a flag in bit 0: %ld entries\n", s_bit0_seeds);
    if (s_foreign_tables) fprintf(stderr, "[m68krecomp] tables used by other modules: %zu\n", s_foreign_tables);
    if (s_ptab_tables) fprintf(stderr, "[m68krecomp] self-relative tables passed by callers: %zu tables\n", s_ptab_tables);
    if (s_seg_seeds) fprintf(stderr, "[m68krecomp] code words with a constant high word: %ld entries\n", s_seg_seeds);
    if (s_long_list) fprintf(stderr, "[m68krecomp] code pointers from sequential lists: %ld entries\n", s_long_list);
    if (s_offtab_seeds) fprintf(stderr, "[m68krecomp] offset tables with base: %zu entries\n", s_offtab_seeds);
    if (s_slot_seeds) fprintf(stderr, "[m68krecomp] jump table slots (runs >= 4): %zu entries\n", s_slot_seeds);
    if (s_thr_seeds) fprintf(stderr, "[m68krecomp] Threaded Code: %d Basis(en), %zu Handler\n", s_nthr, s_thr_seeds);

    /* NGL: linear sweep. Code without a recognisable reference (doubly indirect calls, return addresses
     * computed at runtime, KOF '98) usually sits right behind known functions. Every uncovered location
     * immediately after rts/rte/jmp/bra (nop padding skipped) that decodes plausibly as code becomes an
     * entry. Safe: an entry decodes like the CPU at that address; misdetected junk only costs code size.
     * Repeated until nothing new is added. */
    /* NGL: until nothing new is added (previously 16 passes; chains of small handlers behind bra.w need one
     * pass per link - Samurai Shodown III $06A384..., verified with REA/Rizin) */
    for (int pass = 0; s_sweep && !s_ram && pass < 4096; pass++) {
        size_t added = 0;
        for (int ri = 0; ri < s_nreg; ri++) {
            region_t *r = &s_reg[ri];
            /* NGL: only instruction starts count, not covered bytes - an offset-decoded instruction from an
             * operand (KOF '99 $1A010 inside jsr $25B0.l) otherwise hid the real handler $1A014 behind the
             * rts; an overlapping strand decodes like the CPU at that address and is correct. */
            uint8_t *cov = (uint8_t *)calloc(r->size, 1);
            for (int i = 0; i < s_nrt; i++)
                for (int k = 0; k < s_rt[i].n; k++) {
                    uint32_t a = s_rt[i].addrs[k];
                    if (a >= r->base && a < r->base + r->size) cov[a - r->base] = 1;
                }
            for (int i = 0; i < s_nrt; i++)
                for (int k = 0; k < s_rt[i].n; k++) {
                    uint32_t a = s_rt[i].addrs[k];
                    const insn_t *in = decode_at(a);
                    if (!in || (in->op != OP_RTS && in->op != OP_RTE && in->op != OP_JMP && in->op != OP_BRA)) continue;
                    uint32_t c = a + (uint32_t)in->len;
                    for (int g = 0; g < 8; g++) {                 /* skip padding */
                        const insn_t *pad = decode_at(c);
                        if (!pad || pad->op != OP_NOP) break;
                        c += 2;
                    }
                    if (c < r->base || c >= r->base + r->size || cov[c - r->base]) continue;
                    if (r->flags[(c - r->base) >> 1] & F_SEED) continue;
                    if (plausible_code(c)) {
                        add_seed(c); added++;
                        r->flags[(c - r->base) >> 1] |= F_WEAK;
                    }
                }
            free(cov);
        }
        if (!added) break;
        if (pass < 8 || !(pass & 63)) fprintf(stderr, "[m68krecomp] linear sweep %d: %zu new entries\n", pass + 1, added);
        while (s_nwork) explore(s_work[--s_nwork]);
    }
    /* A text reader can resume at the next aligned word after an FF
     * terminator. A standalone RTS there is a complete one-word continuation.
     * Add it after the sweep so a weak hit never starts another data scan. */
    if (!s_ram) {
        for (int ri = 0; ri < s_nreg; ri++) {
            region_t *r = &s_reg[ri];
            for (uint32_t off = 4; off + 2 <= r->size; off += 2) {
                const uint8_t *p = r->data + off;
                if (p[-1] != 0xff || p[0] != 0x4e || p[1] != 0x75 || (r->flags[off >> 1] & F_SEED)) continue;
                int j = 2;
                while (j <= 4 && p[-j] >= 0x20 && p[-j] <= 0x7e) j++;
                if (j != 5) continue;
                add_seed(r->base + off);
                r->flags[off >> 1] |= F_WEAK;
            }
        }
        while (s_nwork) explore(s_work[--s_nwork]);
    }
    if (s_noreturn) fprintf(stderr, "[m68krecomp] %zu calls that remove their return address (path end for plausible_code)\n", s_noreturn);
    if (s_ret_const) fprintf(stderr, "[m68krecomp] %zu inline calls with a constant return shift\n", s_ret_const);
    if (s_inline_ptrs) fprintf(stderr, "[m68krecomp] %zu code pointers in inline data\n", s_inline_ptrs);
    if (s_inline_calls) fprintf(stderr, "[m68krecomp] %zu calls with inline parameters\n", s_inline_calls);
    if (s_selfrel) fprintf(stderr, "[m68krecomp] %zu targets from self-relative offset tables\n", s_selfrel);
    if (s_unrolled_back) fprintf(stderr, "[m68krecomp] %zu backward jumps into unrolled sequences\n", s_unrolled_back);

    /* NGL: a pointer scan hit whose every source is an operand inside an instruction of a strong routine,
     * and that no real reference confirmed, is weak. Shinsetsu Samurai Spirits PROG.PRG: `lea $1D250.l,a6` at
     * $7B688 loads the base of a variable block; as a strong entry, the misdecode at $1D250 owned the real
     * code from $1D260 (reached by `move.l #$1D25C,(a2)`), and the game's write to $1D250 invalidated it. */
    {
        size_t nweak = 0;
        for (int ri = 0; ri < s_nreg; ri++) {
            region_t *r = &s_reg[ri];
            if (!r->ptr_hits) continue;
            uint16_t *op_hits = (uint16_t *)calloc(r->size / 2 + 1, sizeof(uint16_t));
            for (int i = 0; i < s_nrt; i++) {
                if (flags_at(s_rt[i].seed) & (F_WEAK | F_DATA | F_PTRSCAN)) continue;
                for (int k = 0; k < s_rt[i].n; k++) {
                    uint32_t a = s_rt[i].addrs[k];
                    const insn_t *in = decode_at(a);
                    if (!in) continue;
                    for (uint32_t b = a + 2; b + 4 <= a + (uint32_t)in->len; b += 2) {
                        uint32_t v = rd32(b) & 0xFFFFFF;
                        if (v < r->base || v >= r->base + r->size || (v & 1)) continue;
                        if ((r->flags[(v - r->base) >> 1] & F_PTRSCAN) && op_hits[(v - r->base) >> 1] < 0xFFFF)
                            op_hits[(v - r->base) >> 1]++;
                    }
                }
            }
            for (uint32_t w = 0; w < r->size / 2; w++)
                if ((r->flags[w] & F_PTRSCAN) && !(r->flags[w] & F_WEAK) && op_hits[w] && op_hits[w] >= r->ptr_hits[w]) {
                    r->flags[w] |= F_WEAK;
                    nweak++;
                }
            free(op_hits);
        }
        if (nweak) fprintf(stderr, "[m68krecomp] %zu pointer scan entries only from instruction operands (weak)\n", nweak);
    }

    /* NGL: entries in the middle of an instruction of a strong routine (pointer scan hit an operand, Fatal
     * Fury 2: $2112 inside the operand of jsr $54C8.l at $210E; verified with REA/Rizin) are weak. Otherwise
     * the misdecode owns real code ($2120, $2130) together with adjacent data ($5178), and a write to the
     * data drags the real code into the interpreter. */
    for (int ri = 0; ri < s_nreg; ri++) {
        region_t *r = &s_reg[ri];
        uint8_t *inner = (uint8_t *)calloc(r->size / 2 + 1, 1);
        for (int i = 0; i < s_nrt; i++) {
            if (flags_at(s_rt[i].seed) & (F_WEAK | F_DATA)) continue;
            for (int k = 0; k < s_rt[i].n; k++) {
                uint32_t a = s_rt[i].addrs[k];
                const insn_t *in = decode_at(a);
                if (!in || a < r->base || a >= r->base + r->size) continue;
                for (uint32_t b = a + 2; b < a + (uint32_t)in->len && b < r->base + r->size; b += 2) {
                    inner[(b - r->base) >> 1] = 1;
                    static long od2 = -2;
                    if (od2 == -2) { const char *e = getenv("NGL_OWNER_DEBUG"); od2 = e ? strtol(e, NULL, 16) : -1; }
                    if ((long)b == od2 || (long)b + 6 == od2 || (long)b + 10 == od2)
                        fprintf(stderr, "[owner] %06X lies inside instruction %06X (length %d) of routine %06X (flags %x)\n",
                                (unsigned)b, a, in->len, s_rt[i].seed, flags_at(s_rt[i].seed));
                }
            }
        }
        for (int i = 0; i < s_nrt; i++) {
            uint32_t sd = s_rt[i].seed;
            if (sd < r->base || sd >= r->base + r->size || !inner[(sd - r->base) >> 1]) continue;
            if (!(r->flags[(sd - r->base) >> 1] & F_WEAK)) { r->flags[(sd - r->base) >> 1] |= F_WEAK; s_interior++; }
        }
        free(inner);
    }
    if (s_interior) fprintf(stderr, "[m68krecomp] %zu entries in the middle of instructions (weak)\n", s_interior);

    /* Seeds own themselves; other entry points go to the first routine
     * that contains them. */
    for (int i = 0; i < s_nrt; i++) {
        int32_t *ow = owner_slot(s_rt[i].seed);
        if (ow && s_rt[i].n > 0) *ow = i;
    }
    for (int i = 0; i < s_nrt; i++)
        for (int k = 0; k < s_rt[i].n; k++) {
            uint32_t a = s_rt[i].addrs[k];
            int32_t *ow = owner_slot(a);
            if (!ow) continue;
            if (*ow < 0) { if (s_exact || (flags_at(a) & (F_SEED | F_LABEL))) *ow = i; continue; }
            /* NGL: in exact mode a weak routine - entry only from the linear sweep (F_WEAK) or target of
             * absolute data accesses (F_DATA, i.e. more likely a variable that the pointer scan took for a
             * code pointer) - loses ownership to a routine from a real reference. Otherwise e.g. the variable
             * $07212C in front of a function (Cyber-Lip, `btst d0,$7212C.l`) owns its body, and a write to
             * the variable drags the whole function into the interpreter. (A pure proximity rule made KOF '98
             * worse: data word with a real pointer.) */
            uint32_t cur = s_rt[*ow].seed, mine = s_rt[i].seed;
            {   /* diagnostics: NGL_OWNER_DEBUG=addr reports the ownership decision including flags */
                static long od = -2;
                if (od == -2) { const char *e = getenv("NGL_OWNER_DEBUG"); od = e ? strtol(e, NULL, 16) : -1; }
                if ((long)a == od) fprintf(stderr, "[owner] %06X: owner %06X (flags %x), candidate %06X (flags %x)\n",
                                           a, cur, flags_at(cur), mine, flags_at(mine));
            }
            if (s_exact && cur != a && (flags_at(cur) & (F_WEAK | F_DATA)) && !(flags_at(mine) & (F_WEAK | F_DATA))) *ow = i;
        }

    if (s_exact) {
        /* NGL: partition - every instruction only in the routine that owns it. Without this, shared code was
         * copied into every routine that reaches it (Power Spikes II: 28 times, 700 MB of C). In exact mode
         * every instruction address is a re-entry point; jumps into foreign code go through the dispatcher
         * (same semantics, no timing effect). */
        size_t before = 0, after = 0;
        for (int i = 0; i < s_nrt; i++) {
            int k = 0;
            before += (size_t)s_rt[i].n;
            for (int j = 0; j < s_rt[i].n; j++) {
                int32_t *ow = owner_slot(s_rt[i].addrs[j]);
                if (ow && *ow == i) s_rt[i].addrs[k++] = s_rt[i].addrs[j];
            }
            s_rt[i].n = k;
            after += (size_t)k;
        }
        fprintf(stderr, "[m68krecomp] partition: %zu -> %zu emitted instructions\n", before, after);

        /* Bound compiler cost for large routines. For writable code, also separate spans interrupted
         * by data or by instructions owned by a different routine. Each span then has its own function
         * identity for write invalidation. Transfers between spans return through the dispatcher. */
        int nsplit = 0, original_count = s_nrt;
        for (int i = 0; i < original_count; i++) {
            routine_t original = s_rt[i];
            if (!original.n || (!s_split_writable && s_block_limit == ROUTINE_MAX && original.n <= s_block_limit))
                continue;
            for (int start = 0; start < original.n; ) {
                int end = start + 1;
                while (end < original.n && end - start < s_block_limit) {
                    if (s_split_writable) {
                        const insn_t *prev = decode_at(original.addrs[end - 1]);
                        if (original.addrs[end] != prev->addr + (uint32_t)prev->len) break;
                    }
                    end++;
                }
                routine_t part = { original.addrs[start], original.addrs + start, end - start };
                if (!start) {
                    if (!s_split_writable && s_block_limit == ROUTINE_MAX) part.seed = original.seed;
                    s_rt[i] = part;
                    start = end;
                    continue;
                }
                if (s_nrt == s_caprt) { s_caprt *= 2; s_rt = (routine_t *)realloc(s_rt, (size_t)s_caprt * sizeof(routine_t)); }
                for (int j = 0; j < part.n; j++) { int32_t *ow = owner_slot(part.addrs[j]); if (ow) *ow = s_nrt; }
                s_rt[s_nrt++] = part;
                nsplit++;
                start = end;
            }
        }
        if (nsplit) fprintf(stderr, "[m68krecomp] %d additional routine fragments\n", nsplit);
    }

    size_t insns = 0;
    for (int i = 0; i < s_nrt; i++) insns += (size_t)s_rt[i].n;
    fprintf(stderr, "[m68krecomp] %s: %zu instructions emitted across routines\n", name, insns);
    return write_output(out, nfiles, name) ? 1 : 0;
}

int ng_recomp_main(int argc, char **argv, const ng_game_t *game) {
    const char *rom_path = "roms", *bios_path = NULL, *bios_name = "sp-s2.sp1", *out = "generated";
    const char *entries[16];
    int nentries = 0, nfiles = 16, scan_pointers = 1;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *next = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--rom-path") && next) { rom_path = next; i++; }
        else if (!strcmp(a, "--bios-path") && next) { bios_path = next; i++; }
        else if (!strcmp(a, "--bios") && next) { bios_name = next; i++; }
        else if (!strcmp(a, "--out") && next) { out = next; i++; }
        else if (!strcmp(a, "--files") && next) { nfiles = atoi(next); i++; }
        else if (!strcmp(a, "--no-pointer-scan")) scan_pointers = 0;
        else if (!strcmp(a, "--entries") && next && nentries < 16) { entries[nentries++] = next; i++; }
        else {
            fprintf(stderr, "usage: %s [--rom-path DIR] [--bios-path DIR] [--bios FILE] [--out DIR]\n"
                            "          [--files N] [--entries FILE]...\n", argv[0]);
            return 2;
        }
    }
    if (!bios_path) bios_path = rom_path;
    if (nfiles < 1) nfiles = 1;

    uint8_t *prom = ng_load_prom(rom_path, game);
    size_t bios_size;
    uint8_t *bios = ng_read_file(bios_path, bios_name, &bios_size);
    if (!prom || !bios || bios_size < 0x20000) { fprintf(stderr, "error: missing ROM files\n"); return 1; }
    ng_swap16(bios, 0x20000);

    uint32_t fixed = game->prom_size < 0x100000 ? game->prom_size : 0x100000;
    add_region("prom", 0x000000, fixed, prom);
    if (game->prom_size > 0x100000) {
        uint32_t banked = game->prom_size - 0x100000;
        add_region("bank", 0x200000, banked > 0x100000 ? 0x100000 : banked, prom + 0x100000);
    }
    add_region("bios", 0xC00000, 0x20000, bios);


    /* Vectors 1-63 of both tables (vector 0 is the stack pointer). */
    for (int v = 1; v < 64; v++) { add_seed(rd32(0xC00000 + v * 4)); add_seed(rd32(v * 4)); }
    /* Cartridge header entry points the BIOS calls: USER, PLAYER_START,
     * DEMO_END, COIN_SOUND. */
    add_seed(0x122); add_seed(0x128); add_seed(0x12E); add_seed(0x134);
    for (int i = 0; i < nentries; i++) if (load_entries(entries[i])) return 1;
    return generate(out, nfiles, game->name, scan_pointers);
}

/* ---- raw images ----
 * m68krecomp --raw FILE --base ADDR [--entry ADDR]... --prefix P --out DIR
 * Recompiles a flat big-endian 68000 image (the conformance corpus uses
 * this); seeds are the given entries plus the usual pointer scan. */
int rc_raw_main(int argc, char **argv) {
    const char *raw = NULL, *out = "generated", *entries_file = NULL, *xrefs[64];
    uint32_t base = 0, ents[32];
    int nents = 0, nfiles = 1, nxrefs = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *next = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--raw") && next) { raw = next; i++; }
        else if (!strcmp(a, "--base") && next) { base = (uint32_t)strtoul(next, NULL, 0); i++; }
        else if (!strcmp(a, "--entry") && next && nents < 32) { ents[nents++] = (uint32_t)strtoul(next, NULL, 0); i++; }
        else if (!strcmp(a, "--prefix") && next) { s_prefix = next; i++; }
        else if (!strcmp(a, "--out") && next) { out = next; i++; }
        else if (!strcmp(a, "--files") && next) { nfiles = atoi(next); i++; }
        else if (!strcmp(a, "--entries") && next) { entries_file = next; i++; }   /* NGL: entry list */
        else if (!strcmp(a, "--exact")) { s_exact = 1; rc_exact = 1; }              /* NGL: exact time slices */
        else if (!strcmp(a, "--block-limit") && next) {
            char *end;
            long limit = strtol(next, &end, 10);
            if (*end || limit < 1 || limit > ROUTINE_MAX) {
                fprintf(stderr, "error: --block-limit must be between 1 and %d\n", ROUTINE_MAX);
                return 2;
            }
            s_block_limit = (int)limit;
            i++;
        }
        else if (!strcmp(a, "--limits") && next) { if (load_limits(next)) return 1; i++; }   /* NGL: the game's own limits */
        else if (!strcmp(a, "--split-writable")) s_split_writable = 1;
        else if (!strcmp(a, "--patched-list") && next) { s_patched_list = next; i++; }   /* NGL: RAM code */
        else if (!strcmp(a, "--sweep")) s_sweep = 1;                                 /* NGL: linear sweep */
        else if (!strcmp(a, "--xref") && next && nxrefs < 64) { xrefs[nxrefs++] = next; i++; }   /* NGL: pointers from other modules */
        else if (!strcmp(a, "--callee") && next && s_nfreg >= 4) i++;
        else if (!strcmp(a, "--callee") && next) {                    /* NGL: FILE@BASE */
            char path[1024]; const char *at = strrchr(next, '@');
            if (!at || (size_t)(at - next) >= sizeof path) { fprintf(stderr, "error: --callee FILE@BASE\n"); return 2; }
            memcpy(path, next, (size_t)(at - next)); path[at - next] = 0;
            FILE *cf = fopen(path, "rb");
            if (!cf) { fprintf(stderr, "error: cannot open %s\n", path); return 1; }
            fseek(cf, 0, SEEK_END); long cn = ftell(cf); fseek(cf, 0, SEEK_SET);
            uint32_t csize = ((uint32_t)cn + 0xFFFF) & ~0xFFFFu;
            uint8_t *cd = (uint8_t *)calloc(1, csize);
            if (!cd || cn < 2 || fread(cd, 1, (size_t)cn, cf) != (size_t)cn) { fclose(cf); return 1; }
            fclose(cf);
            region_t *r = &s_freg[s_nfreg++];
            r->name = "callee"; r->base = (uint32_t)strtoul(at + 1, NULL, 16) & 0xFFFFFF; r->size = csize; r->data = cd;
            r->flags = (uint8_t *)calloc(csize / 2, 1);
            r->owner = (int32_t *)malloc(csize / 2 * sizeof(int32_t));
            for (uint32_t k = 0; k < csize / 2; k++) r->owner[k] = -1;
            r->cache = (insn_t **)calloc(csize / 2, sizeof(insn_t *));
            r->visit = (uint32_t *)calloc(csize / 2, sizeof(uint32_t));
            i++;
        }
        else if (!strcmp(a, "--ram")) { s_ram = 1; s_sweep = 0; }                   /* NGL: RAM snapshot */
        else if (!strcmp(a, "--copy-targets")) s_copy_targets = 1;
        else {
            fprintf(stderr, "usage: m68krecomp --raw FILE --base ADDR [--entry ADDR]... [--prefix P] [--out DIR] [--files N]\n");
            return 2;
        }
    }
    if (!raw || (!nents && !entries_file)) { fprintf(stderr, "error: --raw and at least one --entry are required\n"); return 2; }
    if ((s_split_writable || s_block_limit != ROUTINE_MAX) && !s_exact) {
        fprintf(stderr, "error: writable splitting and block limits require --exact\n");
        return 2;
    }
    if (s_copy_targets && !s_ram) { fprintf(stderr, "error: --copy-targets requires --ram\n"); return 2; }
    FILE *f = fopen(raw, "rb");
    if (!f) { fprintf(stderr, "error: cannot open %s\n", raw); return 1; }
    long n = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (n < 2 || n > 0x1000000 || fseek(f, 0, SEEK_SET)) {
        fprintf(stderr, "error: invalid raw image size\n");
        fclose(f);
        return 1;
    }
    /* Guarded RAM modules must only contain bytes from the supplied image. */
    uint32_t size = s_ram ? (uint32_t)n & ~1u : ((uint32_t)n + 0xFFFF) & ~0xFFFFu;
    size_t read_size = s_ram ? size : (size_t)n;
    uint8_t *img = (uint8_t *)calloc(1, size);
    if (!img || fread(img, 1, read_size, f) != read_size) {
        free(img);
        fclose(f);
        return 1;
    }
    fclose(f);
    add_region("raw", base, size, img);
    if (collect_patched_imm()) return 1;
    for (int i = 0; i < nents; i++) add_seed(ents[i]);
    if (entries_file && load_entries(entries_file)) return 1;
    /* NGL: pointers from other program files (Top Hunter: constructors in G046_0.PRG, pointers only in
     * G046_1.PRG; verified with a runtime watch). The files are only searched, not translated; hits go
     * through plausible_code and are weak entries. */
    size_t xseeds = 0;
    for (int k = 0; k < nxrefs && !s_ram; k++) {
        FILE *xf = fopen(xrefs[k], "rb");
        if (!xf) continue;
        uint8_t buf[4]; long pos = 0;
        fseek(xf, 0, SEEK_END); long xn = ftell(xf); fseek(xf, 0, SEEK_SET);
        uint8_t *xd = (uint8_t *)malloc((size_t)xn + 4);
        if (xd && fread(xd, 1, (size_t)xn, xf) == (size_t)xn)
            for (pos = 0; pos + 4 <= xn; pos += 2) {
                memcpy(buf, xd + pos, 4);
                uint32_t t = ((uint32_t)buf[0] << 24 | (uint32_t)buf[1] << 16 | (uint32_t)buf[2] << 8 | buf[3]) & 0xFFFFFF;
                /* NGL: jsr/jmp abs.w from another module (Goal! Goal! Goal! $20F7EE: jsr $5F06.w from the bank
                 * into the jump vectors of the fixed ROM) */
                if ((buf[0] == 0x4E && (buf[1] == 0xB8 || buf[1] == 0xF8)) && pos + 4 <= xn) {
                    uint32_t w = (uint32_t)(int32_t)(int16_t)(xd[pos + 2] << 8 | xd[pos + 3]) & 0xFFFFFF;
                    region_t *wr = find(w);
                    if (wr && !(w & 1) && !(wr->flags[(w - wr->base) >> 1] & F_SEED) && w >= 0x200 && plausible_code(w)) {
                        add_seed(w);
                        wr->flags[(w - wr->base) >> 1] |= F_WEAK;
                        xseeds++;
                    }
                }
                region_t *r = find(t);
                if (!r || (t & 1) || (r->flags[(t - r->base) >> 1] & F_SEED)) continue;
                if (t < 0x200 && r->base == 0) continue;
                if (!plausible_code(t)) continue;
                add_seed(t);
                r->flags[(t - r->base) >> 1] |= F_WEAK;
                xseeds++;
            }
        free(xd); fclose(xf);
    }
    if (xseeds) fprintf(stderr, "[m68krecomp] pointers from other modules: %zu entries\n", xseeds);
    if (nfiles < 1) nfiles = 1;
    int failed = generate(out, nfiles, raw, !s_ram);
    return failed ? failed : limits_unused();
}
