/*
 * cpu.c - the 68000 register file and the two operations recompiled code
 * cannot do inline: SR writes (which swap stacks) and exception entry.
 * Kept apart from the Neo Geo machine so the conformance harness can link
 * recompiled code against it alone.
 */
#include <neogeorecomp/cpu.h>
#include <neogeorecomp/bus.h>

ng_cpu_t ng_cpu;
int64_t  ng_cycles;
int64_t  ng_next_event;
uint64_t ng_icount;

int ng_sr_written;   /* NGL: SR write seen (the dispatcher checks interrupts after it) */

void ng_set_sr(uint16_t sr) {
    ng_sr_written = 1;
    uint8_t s = (sr >> 13) & 1;
    if (s != CPU.s) {
        uint32_t t = CPU.a[7]; CPU.a[7] = CPU.osp; CPU.osp = t;
        CPU.s = s;
    }
    CPU.t = (sr >> 15) & 1;
    CPU.ipl = (sr >> 8) & 7;
    ng_set_ccr(sr);
}

uint32_t ng_pc_hi;   /* NGL: upper PC byte, see cpu.h */

void ng_exception(int vector, uint32_t ret_pc) {
    uint16_t old = ng_get_sr();
    int written = ng_sr_written;   /* NGL: exception processing is no SR-writing instruction (interrupt latency) */
    ng_set_sr((uint16_t)((old | 0x2000) & ~0x8000));
    ng_sr_written = written;
    ng_push32(ret_pc);
    ng_push16(old);
    CPU.pc = ng_r32((uint32_t)vector * 4);
    ng_cycles += 34;
    ngl_refill(CPU.pc);   /* NGL: wait states of the 2 fetches at the handler (bus.h) */
}
