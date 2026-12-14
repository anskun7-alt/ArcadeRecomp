/* Standalone Linux pilot tests. No game media or emulator cores required. */
#include <assert.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <neogeorecomp/bus.h>
#include "recomp_rt.h"

ng_cpu_t ng_cpu;
int64_t ng_cycles;
uint32_t ng_pc_hi;
int ngl_cart = 1, ngl_verify;
uint8_t ngl_code_page[32], ram[0x200000], *ngl_ram = ram;
unsigned char ngl_wz[16];
static jmp_buf stopped;
static bool mapped = true;

static void producer(void) {}
static void entry(void) {}
static uint64_t callback_map_version = 1;
static const ngl_callback_edge_t edges[] = {
    {8, 2, UINT32_MAX, 0x400, producer, entry},
    {10, 8, 0x200, 0x400, producer, entry},
    {12, 14, UINT32_MAX, 0x400, producer, entry}
};
static const size_t count = sizeof edges / sizeof *edges;
static const ngl_module_t modules[] = {{.size=0x1000, .edges=edges, .edge_count=&count}};
static const int nmodules = 1;
static ng_func_t lookup(uint32_t address)
{
    if (address == 8 || address == 10 || address == 12) return producer;
    return mapped && address == 0x400 ? entry : NULL;
}
static void strict_stop(uint32_t address, const char *reason) { (void)address; (void)reason; longjmp(stopped, 1); }
static void port_log(const char *format, ...) { (void)format; }
void ngl_code_write(uint32_t a) { (void)a; abort(); }
void ngl_verify_write(uint32_t a, int size, uint32_t v) { (void)a; (void)size; (void)v; abort(); }
void bus_write8(uint32_t a, uint8_t v) { (void)a; (void)v; abort(); }
void bus_write16(uint32_t a, uint16_t v) { (void)a; (void)v; abort(); }

#include "static_callbacks.h"

static CallbackTransfer pending;
static bool transfer(uint32_t pc) { return run_callback(pc, &pending); }
static const uint32_t base = 0x102020;

static void branch(unsigned offset)
{
    uint16_t v = offset == 12 ? 0x4ef9 : 0x4eb9;
    ng_w16(base + offset, v);
    ngl_bind_branch(base + offset, offset, v, 4);
}

static void pointer(unsigned offset, uint32_t target)
{
    ng_w32(base + offset, target);
    ngl_bind_pointer(base + offset, offset, target, offset == 2 ? 8 : offset == 8 ? 10 : 12,
                     offset == 8 ? 0x200 : UINT32_MAX);
}

static void padding(unsigned offset)
{
    ng_w16(base + offset, 0x4e71);
    ngl_bind_skip(base + offset, offset, 0x4e71, 12);
}

static void reject(unsigned offset)
{
    int64_t before = ng_cycles;
    uint32_t sp = CPU.a[7];
    if (!setjmp(stopped)) assert(!transfer(base + offset));
    assert(ng_cycles == before && CPU.a[7] == sp);
}

int main(void)
{
    clear_callbacks();
    CPU.a[7] = 0x108000;
    ng_pc_hi = 0xab000000;
    ng_w16(base, 0x4eb9);
    ng_w32(base + 2, 0x400);
    reject(0);  /* matching bytes alone never create a callback */
    branch(0);
    reject(0);
    pointer(2, 0x400);
    assert(transfer(base) && CPU.pc == 0x400 && CPU.a[7] == 0x107ffc);
    assert(!memcmp(ram + CPU.a[7], "\xab\x10\x20\x26", 4));
    assert(cb_cycles == 20);
    assert(take_transfer(&pending, 0x400) == entry);
    assert(!take_transfer(&pending, 0x400));
    assert(resolve_edge(10, 8, 0x200, 0x400, false));
    assert(!resolve_edge(10, 8, 0x202, 0x400, false));
    assert(!resolve_edge(10, 2, 0x200, 0x400, false));
    assert(!resolve_edge(10, 8, 0x200, 0x402, false));
    assert(resolve_edge(10, 8, 0, 0x400, true));
    assert(!resolve_edge(10, 8, 0, 0x402, true));
    ng_w8(base + 0x10001, 0xb9);  /* mirrored same-value byte write */
    reject(0);
    branch(0);
    ng_w16(base + 4, 0x400);
    reject(0);
    pointer(2, 0x400);
    ram[base] ^= 1;
    reject(0);
    branch(0);
    callback_map_version++;
    mapped = false;
    reject(0);
    mapped = true;
    padding(6);
    padding(8);
    reject(6);
    padding(10);
    for (unsigned i = 6; i < 12; i += 2)
        assert(transfer(base + i) && CPU.pc == (ng_pc_hi | (base + i + 2)));
    branch(6);
    reject(6);
    pointer(8, 0x400);
    assert(transfer(base + 6));
    assert(!take_transfer(&pending, 0x500));  /* IRQ diverted control */
    assert(!take_transfer(&pending, 0x400));
    reject(8);
    padding(6);
    padding(10);
    reject(6);
    padding(8);
    assert(transfer(base + 6));
    pointer(14, 0x401);
    branch(12);
    reject(12);
    pointer(14, 0x400);
    assert(transfer(base + 12) && CPU.pc == 0x400 && CPU.a[7] == 0x107ff8);
    callback_map_version++;
    assert(!take_transfer(&pending, 0x400));
    mapped = false;
    reject(12);
    mapped = true;
    invalidate_loaded_callbacks(base + 17, 1);
    reject(12);
    branch(0);
    pointer(2, 0x400);
    scheduled_callback = (CallbackTransfer){entry, 0x400, callback_map_version};
    clear_callbacks();
    assert(!take_transfer(&scheduled_callback, 0x400));
    reject(0);
    return 0;
}
