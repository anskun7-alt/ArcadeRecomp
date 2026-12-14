/* Host table for game libraries on Windows.
 *
 * On Linux a game library (game.so) uses the launcher's variables and functions (ng_cpu, bus_read8, ...)
 * directly; the dynamic linker resolves them against the executable. A Windows DLL cannot import from the
 * .exe that loads it without an import library, so there the generated code is compiled with
 * -DNGL_HOST_TABLE: the variables become pointers (macros in cpu.h / bus.h), the functions small wrappers
 * (ngl_host_impl.h, included by the generated modules.c), and the launcher hands over all addresses with
 * ngl_bind() right after loading. ngl_lookup() returns the library's own tables by name. */
#ifndef NGL_HOST_H
#define NGL_HOST_H
#include <stdint.h>
#include <neogeorecomp/cpu.h>

#ifdef NGL_STATIC_CALLBACKS
#define NGL_HOST_VERSION 4   /* 4: version 3 plus the static callback pilot (library generation 6) */
#else
#define NGL_HOST_VERSION 3   /* 2: exact 68000 timing (the translated code holds the cycle counts), 3: bus wait states */
#endif

typedef struct {
    int version;
    ng_cpu_t *cpu;
    int64_t *cycles, *next_event;
    uint64_t *icount;
    uint32_t *pc_hi;
    uint8_t **ram;
    uint8_t *code_page;
    int *verify, *cart;
    uint8_t  (*bus_read8)(uint32_t a);
    uint16_t (*bus_read16)(uint32_t a);
    void     (*bus_write8)(uint32_t a, uint8_t v);
    void     (*bus_write16)(uint32_t a, uint16_t v);
    void     (*code_write)(uint32_t a);
    void     (*verify_write)(uint32_t a, int size, uint32_t v);
    void     (*verify_io)(void);
    void     (*set_sr)(uint16_t sr);
    void     (*exception)(int vector, uint32_t ret_pc);
    void     (*bad_dispatch)(uint32_t pc);
#ifdef NGL_STATIC_CALLBACKS
    uint8_t *callback_pages;
    void     (*callback_invalidate)(uint32_t a);
    void     (*bind_pointer)(uint32_t a, unsigned offset, uint32_t value, uint32_t writer, uint32_t source);
    void     (*bind_skip)(uint32_t a, unsigned offset, uint32_t value, uint32_t writer);
    void     (*bind_branch)(uint32_t a, unsigned offset, uint32_t value, uint32_t writer);
#endif
} ngl_host_t;

typedef int (*ngl_bind_fn)(const ngl_host_t *h);            /* 0 = ok */
typedef const void *(*ngl_lookup_fn)(const char *name);

#endif
