/*
 * recomp.h — shared between the recompiler's analysis (recomp.c) and its
 * C emitter (emit.c).
 */
#ifndef M68KRECOMP_RECOMP_H
#define M68KRECOMP_RECOMP_H

#include <stdio.h>
#include "decode.h"

/* One routine being emitted: its instructions, sorted by address. */
typedef struct {
    uint32_t  seed;
    uint32_t *addrs;
    int       n;
} rc_ctx_t;

int  rc_in_routine(const rc_ctx_t *ctx, uint32_t addr);
#ifdef NGL_STATIC_CALLBACKS
int rc_callback_offset(const insn_t *in);
#endif
int  rc_base_cycles(uint16_t opcode);
/* NGL: the game's own limits, moved while it runs (--limits FILE, see tools/limits/README.txt) */
typedef struct { uint32_t addr; char kind; int group, used; unsigned number; } rc_limit_t;
rc_limit_t *rc_limit(uint32_t addr);   /* what the table says of this instruction, or NULL */
void rc_emit_insn(FILE *o, const rc_ctx_t *ctx, const insn_t *in);
int  rc_raw_main(int argc, char **argv);

#endif
