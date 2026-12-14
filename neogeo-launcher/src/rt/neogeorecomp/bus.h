/* Bus binding for recompiled 68k code in the Neo Geo Launcher. Replaces neogeorecomp's bus.h: same interface
 * (ng_r8 ... ng_pop32), but mapped onto the launcher's bus. RAM accesses are direct, everything else goes
 * through bus_read8/16 or bus_write8/16 (I/O, palettes, upload window). */
#ifndef NGL_RECOMP_BUS_H
#define NGL_RECOMP_BUS_H
#include <stdint.h>
#include <neogeorecomp/cpu.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef NGL_HOST_TABLE             /* Windows game library: addresses from the launcher (ngl_host.h) */
extern uint8_t **ngl_p_ram, *ngl_p_code_page;
extern int *ngl_p_verify, *ngl_p_cart;
#define ngl_ram       (*ngl_p_ram)
#define ngl_code_page (ngl_p_code_page)
#define ngl_verify    (*ngl_p_verify)
#define ngl_cart      (*ngl_p_cart)
#else
extern uint8_t *ngl_ram;          /* 2 MiB 68k RAM of the NGCD */
#endif
uint8_t  bus_read8(uint32_t a);
uint16_t bus_read16(uint32_t a);
void     bus_write8(uint32_t a, uint8_t v);
void     bus_write16(uint32_t a, uint16_t v);
void     ngl_code_write(uint32_t a);   /* report a write to translated code */
#ifndef NGL_HOST_TABLE
extern uint8_t ngl_code_page[32];      /* 64 KiB pages with active translated code */
extern int ngl_verify;                 /* verify mode: log writes */
extern int ngl_cart;                   /* cartridge: $0-$FFFFF P-ROM (write-protected), $100000-$1FFFFF 64 KiB
                                          mirrored */
#endif
static inline uint32_t ngl_mirror(uint32_t a) { return (ngl_cart && a >= 0x110000) ? (0x100000 | (a & 0xFFFF)) : a; }
void ngl_verify_write(uint32_t a, int size, uint32_t v);
void ngl_verify_io(void);

/* Bus wait states (cartridge ROMWAIT / PWAIT, memory card; Musashi m68kcpu.c has the same rules): wait clocks
   per bus cycle. A game library gets them as constants (-DNGL_WAIT_ROM=... from tools/recomp_ngcd.py, 0 = the
   code disappears), the launcher itself reads Musashi's table. */
#if defined(NGL_WAIT_ROM) || defined(NGL_HOST_TABLE)
#ifndef NGL_WAIT_ROM
#define NGL_WAIT_ROM 0
#endif
#ifndef NGL_WAIT_PORT
#define NGL_WAIT_PORT 0
#endif
#ifndef NGL_WAIT_CARD
#define NGL_WAIT_CARD 0
#endif
#define NGL_WZD(a) (((a) & 0xF00000u) == 0 ? NGL_WAIT_ROM : ((a) & 0xF00000u) == 0x200000u ? NGL_WAIT_PORT : \
                    ((a) & 0xC00000u) == 0x800000u ? NGL_WAIT_CARD : 0)
#else
extern unsigned char ngl_wz[16];
#define NGL_WZD(a) ngl_wz[((a) >> 20) & 15]
#endif
/* instruction stream: n words fetched in the zone of a; refill (2 words) at a jump target */
#define NGL_FW(n, a) (ng_cycles += (n) * NGL_WZD((uint32_t)(a)))
static inline void ngl_refill(uint32_t t) { ng_cycles += NGL_WZD(t) + NGL_WZD(t + 2); }

static inline uint8_t ng_r8(uint32_t a) {
    a &= 0xFFFFFF;
    ng_cycles += NGL_WZD(a);
    if (a < 0x200000) return ngl_ram[ngl_mirror(a)];
    if (ngl_verify) ngl_verify_io();
    return bus_read8(a);
}
static inline uint16_t ng_r16(uint32_t a) {
    a &= 0xFFFFFE;
    ng_cycles += NGL_WZD(a);
    if (a < 0x200000) { a = ngl_mirror(a); return (uint16_t)(ngl_ram[a] << 8 | ngl_ram[a + 1]); }
    if (ngl_verify) ngl_verify_io();
    return bus_read16(a);
}
static inline uint32_t ng_r32(uint32_t a) { return (uint32_t)ng_r16(a) << 16 | ng_r16(a + 2); }
#ifdef NGL_STATIC_CALLBACKS
#ifdef NGL_HOST_TABLE
extern uint8_t *ngl_p_callback_pages;
#define ngl_callback_pages (ngl_p_callback_pages)
#else
extern uint8_t ngl_callback_pages[32];
#endif
void ngl_callback_invalidate(uint32_t address);
void ngl_bind_pointer(uint32_t address, unsigned offset, uint32_t value, uint32_t writer, uint32_t source);
void ngl_bind_skip(uint32_t address, unsigned offset, uint32_t value, uint32_t writer);
void ngl_bind_branch(uint32_t address, unsigned offset, uint32_t value, uint32_t writer);
#endif
static inline void ng_w8(uint32_t a, uint8_t v) {
    a &= 0xFFFFFF;
    ng_cycles += NGL_WZD(a);
    if (ngl_verify) ngl_verify_write(a, 1, v);
    if (a < 0x200000) {
        if (ngl_cart) { if (a < 0x100000) return; a = 0x100000 | (a & 0xFFFF); }
#ifdef NGL_STATIC_CALLBACKS
        if (ngl_callback_pages[a >> 16]) ngl_callback_invalidate(a);
#endif
        if (ngl_code_page[a >> 16]) ngl_code_write(a);
        ngl_ram[a] = v;
    }
    else if (!ngl_verify) bus_write8(a, v);
}
static inline void ng_w16(uint32_t a, uint16_t v) {
    a &= 0xFFFFFE;
    ng_cycles += NGL_WZD(a);
    if (ngl_verify) ngl_verify_write(a, 2, v);
    if (a < 0x200000) {
        if (ngl_cart) { if (a < 0x100000) return; a = 0x100000 | (a & 0xFFFF); }
#ifdef NGL_STATIC_CALLBACKS
        if (ngl_callback_pages[a >> 16]) ngl_callback_invalidate(a);
#endif
        if (ngl_code_page[a >> 16]) ngl_code_write(a);
        ngl_ram[a] = (uint8_t)(v >> 8); ngl_ram[a + 1] = (uint8_t)v;
    }
    else if (!ngl_verify) bus_write16(a, v);
}
static inline void ng_w32(uint32_t a, uint32_t v) { ng_w16(a, (uint16_t)(v >> 16)); ng_w16(a + 2, (uint16_t)v); }

static inline void ng_push16(uint16_t v) { CPU.a[7] -= 2; ng_w16(CPU.a[7], v); }
static inline void ng_push32(uint32_t v) { CPU.a[7] -= 4; ng_w32(CPU.a[7], v); }
static inline uint16_t ng_pop16(void) { uint16_t v = ng_r16(CPU.a[7]); CPU.a[7] += 2; return v; }
static inline uint32_t ng_pop32(void) { uint32_t v = ng_r32(CPU.a[7]); CPU.a[7] += 4; return v; }

#ifdef __cplusplus
}
#endif
#endif
