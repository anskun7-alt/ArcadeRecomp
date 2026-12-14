/* Included once by the generated modules.c of a Windows game library (NGL_HOST_TABLE, see ngl_host.h):
 * the pointer variables behind the cpu.h / bus.h macros, wrappers for the launcher's functions, and the two
 * exported entry points ngl_bind and ngl_lookup (the latter is completed by modules.c: NGL_LOOKUP_TABLE). */
#ifndef NGL_HOST_IMPL_H
#define NGL_HOST_IMPL_H
#include <string.h>
#include <neogeorecomp/bus.h>
#include "ngl_host.h"

#ifdef _WIN32
#define NGL_EXPORT __declspec(dllexport)
#else
#define NGL_EXPORT __attribute__((visibility("default")))
#endif

static const ngl_host_t *ngl_h;
ng_cpu_t *ngl_p_cpu;
int64_t *ngl_p_cycles, *ngl_p_next_event;
uint64_t *ngl_p_icount;
uint32_t *ngl_p_pc_hi;
uint8_t **ngl_p_ram;
uint8_t *ngl_p_code_page;
int *ngl_p_verify, *ngl_p_cart;

uint8_t  bus_read8(uint32_t a) { return ngl_h->bus_read8(a); }
uint16_t bus_read16(uint32_t a) { return ngl_h->bus_read16(a); }
void     bus_write8(uint32_t a, uint8_t v) { ngl_h->bus_write8(a, v); }
void     bus_write16(uint32_t a, uint16_t v) { ngl_h->bus_write16(a, v); }
void     ngl_code_write(uint32_t a) { ngl_h->code_write(a); }
void     ngl_verify_write(uint32_t a, int size, uint32_t v) { ngl_h->verify_write(a, size, v); }
void     ngl_verify_io(void) { ngl_h->verify_io(); }
void     ng_set_sr(uint16_t sr) { ngl_h->set_sr(sr); }
void     ng_exception(int vector, uint32_t ret_pc) { ngl_h->exception(vector, ret_pc); }
void     ng_bad_dispatch(uint32_t pc) { ngl_h->bad_dispatch(pc); }
#ifdef NGL_STATIC_CALLBACKS
uint8_t *ngl_p_callback_pages;
void ngl_callback_invalidate(uint32_t a) { ngl_h->callback_invalidate(a); }
void ngl_bind_pointer(uint32_t a, unsigned offset, uint32_t value, uint32_t writer, uint32_t source)
{ ngl_h->bind_pointer(a, offset, value, writer, source); }
void ngl_bind_skip(uint32_t a, unsigned offset, uint32_t value, uint32_t writer) { ngl_h->bind_skip(a, offset, value, writer); }
void ngl_bind_branch(uint32_t a, unsigned offset, uint32_t value, uint32_t writer) { ngl_h->bind_branch(a, offset, value, writer); }
#endif

NGL_EXPORT int ngl_bind(const ngl_host_t *h)
{
    if (!h || h->version != NGL_HOST_VERSION) return -1;
    ngl_h = h;
    ngl_p_cpu = h->cpu; ngl_p_cycles = h->cycles; ngl_p_next_event = h->next_event; ngl_p_icount = h->icount;
    ngl_p_pc_hi = h->pc_hi; ngl_p_ram = h->ram; ngl_p_code_page = h->code_page;
    ngl_p_verify = h->verify; ngl_p_cart = h->cart;
#ifdef NGL_STATIC_CALLBACKS
    ngl_p_callback_pages = h->callback_pages;
#endif
    return 0;
}

typedef struct { const char *name; const void *addr; } ngl_sym_t;
#endif
