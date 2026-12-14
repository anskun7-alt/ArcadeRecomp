/* Musashi configuration for the launcher: instruction hook for the BIOS HLE. */
#ifndef M68KCONF_NGL_H
#define M68KCONF_NGL_H
void hle_instr_hook(unsigned int pc);
#define M68K_INSTRUCTION_HOOK       M68K_OPT_SPECIFY_HANDLER
#define M68K_INSTRUCTION_CALLBACK(pc) hle_instr_hook(pc)
/* NGCD: interrupt vectors are not the autovectors (VBlank L1 -> $68, timer L3 -> $64) */
int ngl_int_ack(int level);
#define M68K_EMULATE_INT_ACK        M68K_OPT_SPECIFY_HANDLER
#define M68K_INT_ACK_CALLBACK(A)    ngl_int_ack(A)
#include "m68kconf.h"
#endif
