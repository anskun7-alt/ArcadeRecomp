/* access to Musashi's internal STOP state (for comparison with translated code). */
#include "m68kcpu.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

void ngl_mus_restore_context(const void *src)
{
    /* Save states keep Musashi's context layout. Its cycle table and callback
       pointers at the end belong to the current process. */
    memcpy(&m68ki_cpu, src, offsetof(m68ki_cpu_core, cyc_instruction));
}

int  ngl_mus_stopped(void) { return CPU_STOPPED != 0; }
void ngl_mus_set_stopped(int s) { if (s) CPU_STOPPED |= STOP_LEVEL_STOP; else CPU_STOPPED &= ~STOP_LEVEL_STOP; }

void ngl_mus_set_hle_sr(uint16_t sr) { m68ki_set_sr_noint(sr); }

void ngl_mus_reset_bridge(void)
{
    /* The AOT runtime has reset the live CPU. Clear the interpreter's private
       state so a later HLE, verification or fallback handoff starts cleanly. */
    CPU_STOPPED = 0;
    SET_CYCLES(0);
    m68ki_clear_trace();
    CPU_INT_LEVEL = 0;
    m68ki_cpu.virq_state = 0;
    RESET_CYCLES = 0;
    CPU_RUN_MODE = RUN_MODE_NORMAL;
    CPU_INSTR_MODE = INSTRUCTION_YES;
}

/* cycles of the running Musashi time slice up to the end of the current instruction (Musashi counts an
   instruction's cycles after its handler, the translated code before its body) */
int ngl_musashi_insn_pos(void) { return m68k_cycles_run() + CYC_INSTRUCTION[REG_IR]; }

/* instruction boundary where an interrupt is taken: at the start of m68k_execute, or after the instruction
   whose SR change let it in (its cycles are counted after the handler) */
extern int ngl_mus_in_insn;
int ngl_musashi_boundary_pos(void) { return m68k_cycles_run() + (ngl_mus_in_insn ? CYC_INSTRUCTION[REG_IR] : 0); }
void ngl_musashi_use_cycles(int c) { USE_CYCLES(c); }
