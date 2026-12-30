/*
 * emit.c — lowers decoded 68000 instructions to C.
 *
 * Every instruction becomes one C block: cycle accounting, operand
 * fetches in the 68000's order (source EA before destination EA, so
 * (An)+/-(An) side effects land exactly as on hardware), the operation
 * through the flag-correct helpers in <neogeorecomp/cpu.h>, then the
 * store. Control flow that leaves the routine sets CPU.pc and returns to
 * the dispatcher (see src/exec.c for why control flow is flat).
 */
#include "recomp.h"
#include <stdio.h>
#include <string.h>

static const char *k_cc[16] = {
    "CC_T", "CC_F", "CC_HI", "CC_LS", "CC_CC", "CC_CS", "CC_NE", "CC_EQ",
    "CC_VC", "CC_VS", "CC_PL", "CC_MI", "CC_GE", "CC_LT", "CC_GT", "CC_LE",
};

/* NGL: limits of the game (rc_limit). `lim` is what the table says of the instruction being emitted. At run time each group
 * has a margin at the left (ngl_limits[2 * group]) and one at the right (.. + 1); both 0 = the original. The cycles do not
 * depend on them.
 *   R L S  the number in the instruction: + right, - left, + left + right (the width of a zone)
 *   W      cmpi or cmp #, an unsigned range test 0 <= x < number: the operand + left, the number + left + right
 *   r l s  the value read (the source of move, movea, add, sub, cmp; the operand of tst, cmpi): + right, - left, + left + right
 *   z      the same, + left (tst x, bmi: the left edge at 0)
 *   m n    add, sub with a register as destination: it is brought to at most / at least a number first (a grid's last cell)
 *   f      a move whose flags are tested (bmi): the flags of the value + left; the value itself unchanged
 * An instruction with a long (cmpi.l #$200000,d0) means a place kept as 16.16: the margin counts in its upper word. */
static rc_limit_t *lim;
static int lim_long;
static int lim_is(const char *kinds) { return lim && strchr(kinds, lim->kind); }
static const char *lim_margin(char kind)
{
    static char m[80];
    const int l = 2 * lim->group;
    const char *k = lim_long ? " * 65536" : "";
    if (strchr("SsN", kind)) snprintf(m, sizeof m, "+ (ngl_limits[%d] + ngl_limits[%d])%s", l, l + 1, k);
    else if (strchr("Ll", kind)) snprintf(m, sizeof m, "- ngl_limits[%d]%s", l, k);
    else snprintf(m, sizeof m, "+ ngl_limits[%d]%s", strchr("Rr", kind) ? l + 1 : l, k);
    lim->used = 1;
    return m;
}
/* a number of the instruction, as C */
static const char *num(char *buf, size_t n, const char *t, uint32_t value)
{
    if (lim_is("RLSW")) snprintf(buf, n, "(%s)(0x%Xu %s)", t, value, lim_margin(lim->kind == 'W' ? 'N' : lim->kind));
    else snprintf(buf, n, "(%s)0x%Xu", t, value);
    return buf;
}
/* a value that was read into `var` */
static void lim_value(FILE *o, const char *kinds, const char *t, const char *var)
{
    if (lim_is(kinds)) fprintf(o, "%s = (%s)(%s %s); ", var, t, var, lim_margin(lim->kind));
}

static const char *utype(int size) { return size == 1 ? "uint8_t" : size == 2 ? "uint16_t" : "uint32_t"; }
static int bits(int size) { return size * 8; }

static void xreg_expr(char *buf, size_t n, const ea_t *e) {
    const char *r = e->xreg < 8 ? "CPU.d" : "CPU.a";
    int idx = e->xreg & 7;
    if (e->xlong) snprintf(buf, n, "%s[%d]", r, idx);
    else snprintf(buf, n, "SX16(%s[%d])", r, idx);
}

/* Emits `uint32_t var = <address>;`, applying (An)+ / -(An) side effects.
 * Byte accesses through A7 step by 2 to keep the stack word-aligned. */
static void ea_addr(FILE *o, const ea_t *e, int size, const char *var) {
    int step = (size == 1 && e->reg == 7) ? 2 : size;
    char x[48];
    switch (e->mode) {
    case EA_IND: fprintf(o, "uint32_t %s = CPU.a[%d]; ", var, e->reg); break;
    case EA_POSTINC: fprintf(o, "uint32_t %s = CPU.a[%d]; CPU.a[%d] += %d; ", var, e->reg, e->reg, step); break;
    case EA_PREDEC: fprintf(o, "CPU.a[%d] -= %d; uint32_t %s = CPU.a[%d]; ", e->reg, step, var, e->reg); break;
    case EA_D16: fprintf(o, "uint32_t %s = CPU.a[%d] + (uint32_t)(%d); ", var, e->reg, e->disp); break;
    case EA_IDX:
        xreg_expr(x, sizeof(x), e);
        fprintf(o, "uint32_t %s = CPU.a[%d] + (uint32_t)(%d) + %s; ", var, e->reg, e->disp, x);
        break;
    /* Keep all 32 bits: LEA/PEA of a sign-extended .w address must see
     * $FFFFxxxx; the bus masks to 24 bits on access. */
    case EA_ABS:
        if (e->patched) {           /* NGL: jump target the program rewrites, fetched from program RAM */
            fprintf(o, "uint32_t %s = (uint32_t)ngl_ram[ngl_mirror(0x%06Xu)] << 24 | (uint32_t)ngl_ram[ngl_mirror(0x%06Xu)] << 16 | (uint32_t)ngl_ram[ngl_mirror(0x%06Xu)] << 8 | ngl_ram[ngl_mirror(0x%06Xu)]; ",
                    var, e->imm_at, e->imm_at + 1, e->imm_at + 2, e->imm_at + 3);
            break;
        }
        fprintf(o, "uint32_t %s = 0x%08Xu; ", var, e->value); break;
    case EA_PCD16: fprintf(o, "uint32_t %s = 0x%08Xu + ng_pc_hi; ", var, e->value); break;   /* NGL: PC-relative with upper byte */
    case EA_PCIDX:
        xreg_expr(x, sizeof(x), e);
        fprintf(o, "uint32_t %s = 0x%08Xu + ng_pc_hi + %s; ", var, e->value, x);
        break;
    default: fprintf(o, "uint32_t %s = 0; /* bad ea */ ", var); break;
    }
}

static int is_mem(const ea_t *e) {
    return e->mode != EA_DN && e->mode != EA_AN && e->mode != EA_IMM && e->mode != EA_NONE;
}

/* Emits `T var = <value>;`; for memory operands the address goes to `avar`. */
static void ea_read(FILE *o, const ea_t *e, int size, const char *var, const char *avar) {
    const char *t = utype(size);
    switch (e->mode) {
    case EA_DN: fprintf(o, "%s %s = (%s)CPU.d[%d]; ", t, var, t, e->reg); return;
    case EA_AN: fprintf(o, "%s %s = (%s)CPU.a[%d]; ", t, var, t, e->reg); return;
    case EA_IMM:
        if (e->patched) {           /* NGL: self-modified immediate, read without a bus cycle (it is fetched) */
            uint32_t at = e->imm_at + (size == 1 ? 1u : 0u);
            if (size == 1) fprintf(o, "%s %s = ngl_ram[ngl_mirror(0x%06Xu)]; ", t, var, at);
            else if (size == 2) fprintf(o, "%s %s = (%s)(ngl_ram[ngl_mirror(0x%06Xu)] << 8 | ngl_ram[ngl_mirror(0x%06Xu)]); ", t, var, t, at, at + 1);
            else fprintf(o, "%s %s = (uint32_t)ngl_ram[ngl_mirror(0x%06Xu)] << 24 | (uint32_t)ngl_ram[ngl_mirror(0x%06Xu)] << 16 | (uint32_t)ngl_ram[ngl_mirror(0x%06Xu)] << 8 | ngl_ram[ngl_mirror(0x%06Xu)]; ", t, var, at, at + 1, at + 2, at + 3);
            return;
        }
        { char n[120]; fprintf(o, "%s %s = %s; ", t, var, num(n, sizeof n, t, e->value)); } return;
    default:
        ea_addr(o, e, size, avar);
        fprintf(o, "%s %s = ng_r%d(%s); ", t, var, bits(size), avar);
    }
}

static void write_dn(FILE *o, int reg, int size, const char *val) {
    if (size == 4) fprintf(o, "CPU.d[%d] = %s; ", reg, val);
    else if (size == 2) fprintf(o, "CPU.d[%d] = (CPU.d[%d] & 0xFFFF0000u) | (uint16_t)(%s); ", reg, reg, val);
    else fprintf(o, "CPU.d[%d] = (CPU.d[%d] & 0xFFFFFF00u) | (uint8_t)(%s); ", reg, reg, val);
}

/* Stores to an operand whose address (if memory) is already in `avar`. */
static void ea_store(FILE *o, const ea_t *e, int size, const char *val, const char *avar) {
    if (e->mode == EA_DN) write_dn(o, e->reg, size, val);
    else if (e->mode == EA_AN) fprintf(o, "CPU.a[%d] = %s; ", e->reg, val);
    else fprintf(o, "ng_w%d(%s, %s); ", bits(size), avar, val);
}

/* Computes the address then stores (destination-only operands). */
static void ea_write(FILE *o, const ea_t *e, int size, const char *val, const char *avar) {
    if (is_mem(e)) ea_addr(o, e, size, avar);
    ea_store(o, e, size, val, avar);
}

int rc_exact = 0;   /* NGL: exact time slices (--exact) */

/* NGL: ng_pc_hi = upper PC byte (32 bits wide like Musashi; the bus uses 24). Static targets inherit it,
 * return addresses and exception frames contain it (Gowcaizer jumps through pointers with flag bit $80 and
 * later reads the stacked address back). */
static void exit_to(FILE *o, uint32_t pc) { fprintf(o, "CPU.pc = 0x%06Xu | ng_pc_hi; return; ", pc & 0xFFFFFF); }

/* A branch inside the routine. Back-edges yield to the scheduler once an
 * event is due, resuming at the target (which is always a table entry). */
static void branch(FILE *o, const rc_ctx_t *ctx, const insn_t *in, uint32_t target) {
    if (!rc_in_routine(ctx, target)) { exit_to(o, target); return; }
    if (target <= in->addr || rc_exact)
        fprintf(o, "if (ng_cycles >= ng_next_event) { CPU.pc = 0x%06Xu | ng_pc_hi; return; } ", target);
    fprintf(o, "goto L_%06X; ", target);
}

static const char *alu_name(op_t op) {
    switch (op) {
    case OP_ADD: case OP_ADDI: case OP_ADDQ: return "add";
    case OP_SUB: case OP_SUBI: case OP_SUBQ: return "sub";
    case OP_AND: case OP_ANDI: return "and";
    case OP_OR: case OP_ORI: return "or";
    case OP_EOR: case OP_EORI: return "eor";
    case OP_ASL: return "asl"; case OP_ASR: return "asr";
    case OP_LSL: return "lsl"; case OP_LSR: return "lsr";
    case OP_ROL: return "rol"; case OP_ROR: return "ror";
    case OP_ROXL: return "roxl"; case OP_ROXR: return "roxr";
    default: return "?";
    }
}

/* s OP d for the logical ops, via the flag helper. */
static void logic(FILE *o, op_t op, int size, const char *s, const char *d, const char *res) {
    const char *c = op == OP_AND || op == OP_ANDI ? "&" : op == OP_OR || op == OP_ORI ? "|" : "^";
    fprintf(o, "%s %s = ng_logic%d((%s)(%s %s %s)); ", utype(size), res, bits(size), utype(size), d, c, s);
}

/* The body of a two-operand ALU instruction: src into dst (RMW). */
static void alu_rmw(FILE *o, const insn_t *in, op_t op, const char *src_expr) {
    int sz = in->size, b = bits(sz);
    ea_read(o, &in->dst, sz, "d", "ad");
    if (op == OP_AND || op == OP_ANDI || op == OP_OR || op == OP_ORI || op == OP_EOR || op == OP_EORI)
        logic(o, op, sz, src_expr, "d", "r");
    else
        fprintf(o, "%s r = ng_%s%d(%s, d); ", utype(sz), alu_name(op), b, src_expr);
    ea_store(o, &in->dst, sz, "r", "ad");
}

static int movem_count(uint16_t m) { int n = 0; while (m) { n += m & 1; m >>= 1; } return n; }

/* NGL: a taken exception costs exactly the exception cycles on the 68000; the instruction cycles (NG_INSN)
 * are taken back, as in Musashi (CYC_EXCEPTION - CYC_INSTRUCTION). ng_exception() itself counts 34. */
static int exc_cycles(int vec) { return vec == 5 ? 38 : vec == 6 ? 40 : 34; }
static const insn_t *cur_in;   /* NGL: instruction being emitted (wait states of its fetches) */
static void emit_exception(FILE *o, int vec, unsigned ret, int cyc)
{
    int adj = exc_cycles(vec) - 34 - cyc;
    if (adj) fprintf(o, "ng_cycles += %d; ", adj);
    /* NGL: wait states: its extension words except the prefetched one; ng_exception counts the refill */
    if (cur_in->len / 2 > 1) fprintf(o, "NGL_FW(%d, 0x%06Xu); ", cur_in->len / 2 - 1, cur_in->addr);
    fprintf(o, "ng_exception(%d, 0x%06Xu | ng_pc_hi); return; ", vec, ret);
}

void rc_emit_insn(FILE *o, const rc_ctx_t *ctx, const insn_t *in) {
    uint32_t next = in->addr + (uint32_t)in->len;
    int sz = in->size, b = bits(sz);
    const char *t = utype(sz);
    int cyc = rc_base_cycles(in->opcode);

    fprintf(o, "{ NG_INSN(%d); ", cyc);
    /* NGL: bus wait states of the instruction stream (as Musashi m68kcpu.c ngl_insn_waits, checked against
       fx68k): a sequential instruction fetches as many words as it is long (fw, added at its end), a jump
       fetches 2 words at the target (ngl_refill) */
    cur_in = in;
    lim = rc_limit(in->addr);
    lim_long = in->size == 4 && in->op != OP_MOVEQ && in->op != OP_ADDQ && in->op != OP_SUBQ;
    int fw = in->len / 2;
    char rf[64];
    snprintf(rf, sizeof rf, "ngl_refill(0x%06Xu); ", in->target & 0xFFFFFF);
    switch (in->op) {
    case OP_ILLEGAL: emit_exception(o, 4, in->addr, cyc); fw = 0; break;
    case OP_LINEA: emit_exception(o, 10, in->addr, cyc); fw = 0; break;
    case OP_LINEF: emit_exception(o, 11, in->addr, cyc); fw = 0; break;

    case OP_MOVE:
        ea_read(o, &in->src, sz, "v", "as");
        lim_value(o, "rlsz", t, "v");
        if (lim_is("f")) fprintf(o, "ng_logic%d((%s)(v %s)); ", b, t, lim_margin('f'));
        else
        fprintf(o, "ng_logic%d(v); ", b);
        if (sz == 4 && in->dst.mode == EA_PREDEC) {
            /* MOVE.L to -(An) stores the low word first on a 68000. */
            ea_addr(o, &in->dst, 4, "ad");
            fprintf(o, "ng_w16(ad + 2, (uint16_t)v); ng_w16(ad, (uint16_t)(v >> 16)); ");
        } else {
            ea_write(o, &in->dst, sz, "v", "ad");
#ifdef NGL_STATIC_CALLBACKS
            int offset = rc_callback_offset(in);
            if (offset >= 0) {
                const char *field = sz == 4 ? "pointer" : in->src.value == 0x4E71 ? "skip" : "branch";
                if (sz == 4)
                    fprintf(o, "ngl_bind_pointer(ad, %d, v, 0x%06Xu, %s); ", offset, in->addr,
                            in->src.mode == EA_IND ? "as & 0xFFFFFFu" : "0xFFFFFFFFu");
                else fprintf(o, "ngl_bind_%s(ad, %d, v, 0x%06Xu); ", field, offset, in->addr);
            }
#endif
        }
        break;
    case OP_MOVEA:
        ea_read(o, &in->src, sz, "v", "as");
        lim_value(o, "rlsz", t, "v");
        fprintf(o, "CPU.a[%d] = %s; ", in->dst.reg, sz == 2 ? "SX16(v)" : "v");
        break;
    case OP_MOVEQ:
        fprintf(o, "CPU.d[%d] = ng_logic32(%s); ", in->dst.reg, num((char[120]){ 0 }, 120, "uint32_t", (uint32_t)in->data));
        break;
    case OP_LEA:
        ea_addr(o, &in->src, 4, "a");
        fprintf(o, "CPU.a[%d] = a; ", in->dst.reg);
        break;
    case OP_PEA:
        ea_addr(o, &in->src, 4, "a");
        fprintf(o, "ng_push32(a); ");
        break;
    case OP_CLR:
        fprintf(o, "CPU.n = 0; CPU.z = 1; CPU.v = 0; CPU.c = 0; ");
        ea_write(o, &in->dst, sz, "0", "ad");
        if (is_mem(&in->dst)) fprintf(o, "ng_cycles += %d * NGL_WZD(ad); ", sz == 4 ? 2 : 1);   /* NGL: the 68000 reads first */
        break;
    case OP_EXT:
        if (sz == 2) fprintf(o, "uint16_t r = ng_logic16((uint16_t)SX8(CPU.d[%d])); ", in->dst.reg);
        else fprintf(o, "uint32_t r = ng_logic32(SX16(CPU.d[%d])); ", in->dst.reg);
        write_dn(o, in->dst.reg, sz, "r");
        break;
    case OP_SWAP:
        fprintf(o, "CPU.d[%d] = ng_logic32((CPU.d[%d] >> 16) | (CPU.d[%d] << 16)); ",
                in->dst.reg, in->dst.reg, in->dst.reg);
        break;
    case OP_EXG: {
        const char *a = in->src.mode == EA_DN ? "CPU.d" : "CPU.a";
        const char *c = in->dst.mode == EA_DN ? "CPU.d" : "CPU.a";
        fprintf(o, "uint32_t x = %s[%d]; %s[%d] = %s[%d]; %s[%d] = x; ",
                a, in->src.reg, a, in->src.reg, c, in->dst.reg, c, in->dst.reg);
        break;
    }
    case OP_LINK:
        if (in->src.reg == 7) fprintf(o, "CPU.a[7] -= 4; ng_w32(CPU.a[7], CPU.a[7]); ");
        else fprintf(o, "ng_push32(CPU.a[%d]); CPU.a[%d] = CPU.a[7]; ", in->src.reg, in->src.reg);
        fprintf(o, "CPU.a[7] += (uint32_t)(%d); ", in->data);
        break;
    case OP_UNLK:
        fprintf(o, "CPU.a[7] = CPU.a[%d]; CPU.a[%d] = ng_pop32(); ", in->src.reg, in->src.reg);
        break;
    case OP_MOVE_TO_USP: fprintf(o, "ng_set_usp(CPU.a[%d]); ", in->src.reg); break;
    case OP_MOVE_FROM_USP: fprintf(o, "CPU.a[%d] = ng_get_usp(); ", in->dst.reg); break;

    case OP_MOVE_FROM_SR:
        ea_write(o, &in->dst, 2, "ng_get_sr()", "ad");
        if (is_mem(&in->dst)) fprintf(o, "ng_cycles += NGL_WZD(ad); ");   /* NGL: the 68000 reads first */
        break;
    /* NGL: SR/CCR writes fetch one word more (the prefetch is refilled) */
    case OP_MOVE_TO_CCR:
        ea_read(o, &in->src, 2, "v", "as");
        fprintf(o, "ng_set_ccr(v); ");
        fw++;
        break;
    case OP_MOVE_TO_SR:
        ea_read(o, &in->src, 2, "v", "as");
        fprintf(o, "ng_set_sr(v); NGL_FW(%d, 0x%06Xu); ", fw + 1, in->addr); fw = 0;
        exit_to(o, next);          /* the mask may have dropped: let the dispatcher look */
        break;
    case OP_ORI_CCR: fprintf(o, "ng_set_ccr(ng_get_ccr() | 0x%02Xu); ", in->src.value & 0x1F); fw++; break;
    case OP_ANDI_CCR: fprintf(o, "ng_set_ccr(ng_get_ccr() & 0x%02Xu); ", in->src.value & 0xFF); fw++; break;
    case OP_EORI_CCR: fprintf(o, "ng_set_ccr(ng_get_ccr() ^ 0x%02Xu); ", in->src.value & 0x1F); fw++; break;
    case OP_ORI_SR: case OP_ANDI_SR: case OP_EORI_SR:
        fprintf(o, "ng_set_sr((uint16_t)(ng_get_sr() %s 0x%04Xu)); NGL_FW(%d, 0x%06Xu); ",
                in->op == OP_ORI_SR ? "|" : in->op == OP_ANDI_SR ? "&" : "^", in->src.value, fw + 1, in->addr);
        fw = 0;
        exit_to(o, next);
        break;

    case OP_ADD: case OP_SUB: case OP_AND: case OP_OR:
        if (in->dst.mode == EA_DN) {          /* <ea>,Dn */
            ea_read(o, &in->src, sz, "s", "as");
            lim_value(o, "rlsz", t, "s");
            if (lim_is("mn")) {               /* the register is brought to at most (m) or at least (n) the table's number first */
                fprintf(o, "if ((int%d_t)CPU.d[%d] %c (int%d_t)0x%Xu) CPU.d[%d] = (CPU.d[%d] & ~(uint32_t)(%s)-1) | (%s)0x%Xu; ", b, in->dst.reg,
                        lim->kind == 'm' ? '>' : '<', b, lim->number, in->dst.reg, in->dst.reg, t, t, lim->number);
                lim->used = 1;
            }
            alu_rmw(o, in, in->op, "s");
        } else {                              /* Dn,<ea> */
            fprintf(o, "%s s = (%s)CPU.d[%d]; ", t, t, in->src.reg);
            alu_rmw(o, in, in->op, "s");
        }
        break;
    case OP_EOR:
        fprintf(o, "%s s = (%s)CPU.d[%d]; ", t, t, in->src.reg);
        alu_rmw(o, in, in->op, "s");
        break;
    case OP_ADDI: case OP_SUBI: case OP_ANDI: case OP_ORI: case OP_EORI: {
        char imm[120];
        num(imm, sizeof(imm), t, in->src.value);
        alu_rmw(o, in, in->op, imm);
        break;
    }
    case OP_ADDQ: case OP_SUBQ:
        if (in->dst.mode == EA_AN) {
            fprintf(o, "CPU.a[%d] %s= %s; ", in->dst.reg, in->op == OP_ADDQ ? "+" : "-", num((char[120]){ 0 }, 120, "uint32_t", (uint32_t)in->data));
        } else {
            char imm[120];
            num(imm, sizeof(imm), t, (uint32_t)in->data);
            alu_rmw(o, in, in->op, imm);
        }
        break;
    case OP_ADDA: case OP_SUBA:
        ea_read(o, &in->src, sz, "s", "as");
        fprintf(o, "CPU.a[%d] %s= %s; ", in->dst.reg, in->op == OP_ADDA ? "+" : "-", sz == 2 ? "SX16(s)" : "s");
        break;
    case OP_CMP:
        ea_read(o, &in->src, sz, "s", "as");
        lim_value(o, "rlsz", t, "s");
        if (lim_is("W")) fprintf(o, "ng_cmp%d(s, (%s)(CPU.d[%d] %s)); ", b, t, in->dst.reg, lim_margin('W'));
        else
        fprintf(o, "ng_cmp%d(s, (%s)CPU.d[%d]); ", b, t, in->dst.reg);
        break;
    case OP_CMPA:
        ea_read(o, &in->src, sz, "s", "as");
        fprintf(o, "ng_cmp32(%s, CPU.a[%d]); ", sz == 2 ? "SX16(s)" : "s", in->dst.reg);
        break;
    case OP_CMPI:
        ea_read(o, &in->dst, sz, "d", "ad");
        lim_value(o, "rlszW", t, "d");
        fprintf(o, "ng_cmp%d(%s, d); ", b, num((char[120]){ 0 }, 120, t, in->src.value));
        break;
    case OP_CMPM:
        ea_read(o, &in->src, sz, "s", "as");
        ea_read(o, &in->dst, sz, "d", "ad");
        fprintf(o, "ng_cmp%d(s, d); ", b);
        break;
    case OP_ADDX: case OP_SUBX:
        ea_read(o, &in->src, sz, "s", "as");
        ea_read(o, &in->dst, sz, "d", "ad");
        fprintf(o, "%s r = ng_%s%d(s, d); ", t, in->op == OP_ADDX ? "addx" : "subx", b);
        ea_store(o, &in->dst, sz, "r", "ad");
        break;
    case OP_NEG: case OP_NEGX: case OP_NOT:
        ea_read(o, &in->dst, sz, "d", "ad");
        if (in->op == OP_NOT) fprintf(o, "%s r = ng_logic%d((%s)~d); ", t, b, t);
        else fprintf(o, "%s r = ng_%s%d(d); ", t, in->op == OP_NEG ? "neg" : "negx", b);
        ea_store(o, &in->dst, sz, "r", "ad");
        break;
    case OP_TST:
        ea_read(o, &in->dst, sz, "d", "ad");
        lim_value(o, "rlsz", t, "d");
        fprintf(o, "ng_logic%d(d); ", b);
        break;
    case OP_TAS:
        ea_read(o, &in->dst, 1, "d", "ad");
        fprintf(o, "ng_logic8(d); ");
        ea_store(o, &in->dst, 1, "(uint8_t)(d | 0x80)", "ad");
        if (is_mem(&in->dst)) fprintf(o, "ng_cycles -= NGL_WZD(ad); ");   /* NGL: one bus cycle (read-modify-write) */
        break;
    case OP_MULU: case OP_MULS:
        ea_read(o, &in->src, 2, "s", "as");
        fprintf(o, "CPU.d[%d] = ng_%s(s, (uint16_t)CPU.d[%d]); ng_cycles += ng_%s_cycles((uint16_t)s); ", in->dst.reg,
                in->op == OP_MULU ? "mulu" : "muls", in->dst.reg, in->op == OP_MULU ? "mulu" : "muls");
        break;
    case OP_DIVU: case OP_DIVS: {
        /* NGL: exact 68000 timing (base cycles 140/158 + EA in NG_INSN); the divide-by-zero trap keeps the
           EA time (fx68k) */
        int du = in->op == OP_DIVU, base = du ? 140 : 158;
        ea_read(o, &in->src, 2, "s", "as");
        fprintf(o, "uint32_t dd = CPU.d[%d]; if (!ng_%s(s, &CPU.d[%d])) { ", in->dst.reg, du ? "divu" : "divs", in->dst.reg);
        emit_exception(o, 5, next, base); fprintf(o, "} ");
        fprintf(o, "ng_cycles += ng_%s_cycles(dd, s) - %d; ", du ? "divu" : "divs", base);
        break;
    }
    case OP_CHK:
        /* NGL: the trap keeps the EA time and costs 38 instead of 40 cycles when the upper bound test fails
           first (fx68k) */
        ea_read(o, &in->src, 2, "s", "as");
        fprintf(o, "if (ng_chk(s, (uint16_t)CPU.d[%d])) { if (ng_chk_trap_fast(s, (uint16_t)CPU.d[%d])) ng_cycles -= 2; ",
                in->dst.reg, in->dst.reg);
        emit_exception(o, 6, next, 10); fprintf(o, "} ");
        break;
    case OP_ABCD: case OP_SBCD:
        ea_read(o, &in->src, 1, "s", "as");
        ea_read(o, &in->dst, 1, "d", "ad");
        fprintf(o, "uint8_t r = ng_%s(s, d); ", in->op == OP_ABCD ? "abcd" : "sbcd");
        ea_store(o, &in->dst, 1, "r", "ad");
        break;
    case OP_NBCD:
        ea_read(o, &in->dst, 1, "d", "ad");
        fprintf(o, "uint8_t r; if (ng_nbcd(d, &r)) { ");
        ea_store(o, &in->dst, 1, "r", "ad");
        fprintf(o, "} ");
        break;

    case OP_ASL: case OP_ASR: case OP_LSL: case OP_LSR:
    case OP_ROL: case OP_ROR: case OP_ROXL: case OP_ROXR:
        if (is_mem(&in->dst)) {
            ea_read(o, &in->dst, 2, "d", "ad");
            fprintf(o, "uint16_t r = ng_%s16(d, 1); ", alu_name(in->op));
            ea_store(o, &in->dst, 2, "r", "ad");
        } else if (in->shift_reg) {
            fprintf(o, "unsigned n = CPU.d[%d] & 63; ng_cycles += 2 * n; ", in->src.reg);
            fprintf(o, "%s r = ng_%s%d((%s)CPU.d[%d], n); ", t, alu_name(in->op), b, t, in->dst.reg);
            write_dn(o, in->dst.reg, sz, "r");
        } else {
            fprintf(o, "ng_cycles += %d; ", 2 * in->data);
            fprintf(o, "%s r = ng_%s%d((%s)CPU.d[%d], %d); ", t, alu_name(in->op), b, t, in->dst.reg, in->data);
            write_dn(o, in->dst.reg, sz, "r");
        }
        break;

    case OP_BTST: case OP_BCHG: case OP_BCLR: case OP_BSET: {
        int mask = in->dst.mode == EA_DN ? 31 : 7;
        if (in->src.mode == EA_DN) fprintf(o, "unsigned bit = CPU.d[%d] & %d; ", in->src.reg, mask);
        else fprintf(o, "unsigned bit = %u; ", in->src.value & (unsigned)mask);
        int s = in->dst.mode == EA_DN ? 4 : 1;
        ea_read(o, &in->dst, s, "d", "ad");
        fprintf(o, "CPU.z = !((d >> bit) & 1); ");
        if (in->op != OP_BTST && in->dst.mode == EA_DN) {   /* NGL: 68000: 2 cycles less for bits 0-15 (fx68k) */
            if (in->src.mode == EA_DN) fprintf(o, "if (bit < 16) ng_cycles -= 2; ");
            else if ((in->src.value & 31u) < 16) fprintf(o, "ng_cycles -= 2; ");
        }
        if (in->op != OP_BTST) {
            const char *f = in->op == OP_BCHG ? "d ^ (1u << bit)" : in->op == OP_BCLR ? "d & ~(1u << bit)" : "d | (1u << bit)";
            char val[64];
            snprintf(val, sizeof(val), "(%s)(%s)", utype(s), f);
            ea_store(o, &in->dst, s, val, "ad");
        }
        break;
    }
    case OP_MOVEP:
        fprintf(o, "uint32_t a = CPU.a[%d] + (uint32_t)(%d); ", in->dst.reg, in->dst.disp);
        if (in->data) {       /* register to memory */
            if (sz == 4) fprintf(o, "ng_w8(a, (uint8_t)(CPU.d[%d] >> 24)); ng_w8(a + 2, (uint8_t)(CPU.d[%d] >> 16)); "
                                    "ng_w8(a + 4, (uint8_t)(CPU.d[%d] >> 8)); ng_w8(a + 6, (uint8_t)CPU.d[%d]); ",
                                 in->src.reg, in->src.reg, in->src.reg, in->src.reg);
            else fprintf(o, "ng_w8(a, (uint8_t)(CPU.d[%d] >> 8)); ng_w8(a + 2, (uint8_t)CPU.d[%d]); ",
                         in->src.reg, in->src.reg);
        } else {
            if (sz == 4) fprintf(o, "CPU.d[%d] = ((uint32_t)ng_r8(a) << 24) | ((uint32_t)ng_r8(a + 2) << 16) | "
                                    "((uint32_t)ng_r8(a + 4) << 8) | ng_r8(a + 6); ", in->src.reg);
            else fprintf(o, "CPU.d[%d] = (CPU.d[%d] & 0xFFFF0000u) | ((uint32_t)ng_r8(a) << 8) | ng_r8(a + 2); ",
                         in->src.reg, in->src.reg);
        }
        break;

    case OP_MOVEM_TO_MEM: {
        int n = movem_count(in->reglist), step = sz;
        fprintf(o, "ng_cycles += %d; ", n * (sz == 2 ? 4 : 8));
        if (in->dst.mode == EA_PREDEC) {
            /* Mask bit 0 is A7 here; registers are stored from A7 down to D0
             * and An is written back once, so a stored An is its old value. */
            fprintf(o, "uint32_t a = CPU.a[%d]; ", in->dst.reg);
            for (int i = 0; i < 16; i++) {
                if (!(in->reglist & (1 << i))) continue;
                int r = 15 - i;
                char c = r < 8 ? 'd' : 'a';
                if (sz == 4)   /* the 68000 stores the low word first in this mode */
                    fprintf(o, "a -= 4; ng_w16(a + 2, (uint16_t)CPU.%c[%d]); ng_w16(a, (uint16_t)(CPU.%c[%d] >> 16)); ",
                            c, r & 7, c, r & 7);
                else
                    fprintf(o, "a -= 2; ng_w16(a, (uint16_t)CPU.%c[%d]); ", c, r & 7);
            }
            fprintf(o, "CPU.a[%d] = a; ", in->dst.reg);
        } else {
            ea_addr(o, &in->dst, sz, "a");
            for (int i = 0; i < 16; i++) {
                if (!(in->reglist & (1 << i))) continue;
                fprintf(o, "ng_w%d(a, (%s)CPU.%c[%d]); a += %d; ", b, t, i < 8 ? 'd' : 'a', i & 7, step);
            }
        }
        break;
    }
    case OP_MOVEM_TO_REG: {
        int n = movem_count(in->reglist);
        fprintf(o, "ng_cycles += %d; ", n * (sz == 2 ? 4 : 8));
        if (in->src.mode == EA_POSTINC) fprintf(o, "uint32_t a = CPU.a[%d]; ", in->src.reg);
        else ea_addr(o, &in->src, sz, "a");
        for (int i = 0; i < 16; i++) {
            if (!(in->reglist & (1 << i))) continue;
            fprintf(o, "CPU.%c[%d] = %s; a += %d; ", i < 8 ? 'd' : 'a', i & 7,
                    sz == 2 ? "SX16(ng_r16(a))" : "ng_r32(a)", sz);
        }
        if (in->src.mode == EA_POSTINC) fprintf(o, "CPU.a[%d] = a; ", in->src.reg);
        if (in->reglist) fprintf(o, "ng_cycles += NGL_WZD(a); ");   /* NGL: the 68000 reads one word more */
        break;
    }

    case OP_SCC: {
        char val[48];
        snprintf(val, sizeof(val), "(uint8_t)(%s ? 0xFF : 0x00)", k_cc[in->cond]);
        ea_write(o, &in->dst, 1, val, "ad");
        if (is_mem(&in->dst)) fprintf(o, "ng_cycles += NGL_WZD(ad); ");   /* NGL: the 68000 reads first */
        if (in->dst.mode == EA_DN && in->cond > 1)   /* NGL: 68000 Scc Dn costs 6 instead of 4 cycles when
                                                        true (ST/SF have fixed table values 6/4) */
            fprintf(o, "if (%s) ng_cycles += 2; ", k_cc[in->cond]);
        break;
    }

    case OP_BRA:
        fprintf(o, "%s", rf); fw = 0;
        branch(o, ctx, in, in->target);
        break;
    case OP_BCC:
        fprintf(o, "if (%s) { %s", k_cc[in->cond], rf);
        branch(o, ctx, in, in->target);
        fprintf(o, "} ng_cycles += %d; ", (in->opcode & 0xFF) ? -2 : 2);
        break;
    case OP_DBCC:
        fprintf(o, "if (!%s) { uint16_t cnt = (uint16_t)(CPU.d[%d] - 1); ", k_cc[in->cond], in->dst.reg);
        write_dn(o, in->dst.reg, 2, "cnt");
        fprintf(o, "if (cnt != 0xFFFF) { ng_cycles -= 2; %s", rf);
        branch(o, ctx, in, in->target);
        /* NGL: +2 only when the counter expired (14 cycles); condition true = 12 cycles (68000).
           Wait states: expired = one discarded fetch at the target + 2 words */
        fprintf(o, "} ng_cycles += 2; NGL_FW(1, 0x%06Xu); } ", in->target & 0xFFFFFF);
        break;
    case OP_BSR:
        fprintf(o, "ng_push32(0x%06Xu | ng_pc_hi); %s", next, rf); fw = 0;
        exit_to(o, in->target);
        break;
    case OP_JSR: case OP_JMP:
        ea_addr(o, &in->src, 4, "t");
        fprintf(o, "ngl_refill(t); ");
        if ((in->opcode & 0x3F) == 0x39) fprintf(o, "NGL_FW(1, 0x%06Xu); ", in->addr);   /* abs.L: its second word */
        fw = 0;
        if (in->op == OP_JSR) fprintf(o, "ng_push32(0x%06Xu | ng_pc_hi); ", next);
        fprintf(o, "CPU.pc = t; return; ");
        break;
    case OP_RTS: fprintf(o, "CPU.pc = ng_pop32(); ngl_refill(CPU.pc); return; "); fw = 0; break;
    case OP_RTR: fprintf(o, "ng_set_ccr(ng_pop16()); CPU.pc = ng_pop32(); ngl_refill(CPU.pc); return; "); fw = 0; break;
    case OP_RTE: fprintf(o, "uint16_t sr = ng_pop16(); CPU.pc = ng_pop32(); ngl_refill(CPU.pc); ng_set_sr(sr); return; "); fw = 0; break;
    case OP_TRAP: emit_exception(o, 32 + in->data, next, cyc); fw = 0; break;
    case OP_TRAPV: fprintf(o, "if (CPU.v) { "); emit_exception(o, 7, next, cyc); fprintf(o, "} "); break;
    case OP_STOP:
        fprintf(o, "ng_set_sr(0x%04Xu); CPU.stopped = 1; ", (unsigned)in->data & 0xFFFF);
        fw = 0;                    /* no fetch until the interrupt */
        exit_to(o, next);
        break;
    case OP_RESET: fprintf(o, "ng_cycles += 128; "); break;
    case OP_NOP: break;
    default: fprintf(o, "/* unhandled */ CPU.pc = 0x%06Xu | ng_pc_hi; return; ", in->addr); fw = 0; break;
    }
    if (fw) fprintf(o, "NGL_FW(%d, 0x%06Xu); ", fw, in->addr);
    fprintf(o, "}\n");
}
