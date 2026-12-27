/* runtime for statically recompiled 68k code - see recomp_rt.c */
#ifndef RECOMP_RT_H
#define RECOMP_RT_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <neogeorecomp/neogeo.h>

#ifdef NGL_STATIC_CALLBACKS
#define NGL_LIB_GENERATION 6
typedef struct {
    uint32_t writer, offset, source, target;
    ng_func_t producer, entry;
} ngl_callback_edge_t;
#else
#define NGL_LIB_GENERATION 4  /* tools/recomp_ngcd.py */
#endif

/* A translated program module (one file at a fixed load address). */
typedef struct {
    const char *file;               /* file name on the disc, e.g. "P056.PRG" */
    uint32_t base, size, hash;      /* load address, size, FNV-1a hash of the content */
    const ng_func_entry_t *table;   /* entries */
    const size_t *count;            /* number of entries (pointer, since only known at link time) */
#ifdef NGL_STATIC_CALLBACKS
    const ngl_callback_edge_t *edges;
    const size_t *edge_count;
#endif
} ngl_module_t;

void     recomp_init(void);
void     recomp_bank_changed(void);   /* cartridge: new bank base (report/activate) */
bool     recomp_load_library(const char *path);
const char *recomp_load_error(void);         /* why the last recomp_load_library failed */
bool     recomp_active(void);
void     recomp_open_profile(const char *path);
void     recomp_set_export_dir(const char *dir);
void     recomp_enable_learning(const char *dir);   /* collect fallbacks in dir/learned.txt */
int      recomp_learned_new(void);                   /* new entries in this run */
void     recomp_on_load(const char *name, uint32_t offset, const uint8_t *data, size_t size);
int      recomp_run_to(int pos);
void     recomp_line_begin(void);
bool     recomp_waits(bool anew);                /* ArcadeRecomp, the wider view: see there */
void     recomp_skip_line(void);
int      recomp_line_now(void);
void     recomp_stats(void);
void     recomp_enable_verify(void);
void     recomp_enable_strict_68k(void);
void     recomp_add_cycles(int c);
void     recomp_request_exit(void);
void     ngl_code_write(uint32_t addr);
void     recomp_reset_68k(void);
uint32_t recomp_current_pc(void);
int      recomp_overshoot(void);
int      recomp_line_pos(void);
void     recomp_sync_from_musashi(void);
void     recomp_sync_to_musashi(void);
void     recomp_set_overshoot(int c);
uint32_t recomp_hash(const uint8_t *p, size_t n);
uint64_t recomp_map_gen(void);                 /* ArcadeRecomp, rollback: see recomp_rt.c */
void     recomp_state_loaded_mem(uint64_t gen);
void     recomp_hold_page(bool on);             /* ArcadeRecomp, the wider view: see ngl_hold_cell */
#endif
