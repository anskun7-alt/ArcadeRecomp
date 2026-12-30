/* Save states: the complete machine state between two frames, in numbered slots per game.
 *
 * Every module with run-time state has a function X_state(ngstate_t *s) that passes each field through
 * ST_IO(); the same function saves and restores, so both directions always cover the same fields. The file
 * is compressed (miniz) and carries a header with a format version and the sizes of the raw structures it
 * contains: a state from an incompatible build is rejected instead of being misread.
 *
 * Translated code is not stored as such: the run time records which program files were activated and which
 * translated routines were invalidated by writes, and replays that log on load. A state therefore stays
 * valid when the game is translated again later. */
#ifndef SAVESTATE_H
#define SAVESTATE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STATE_SLOTS 10
#define STATE_AUTO  0    /* kept when the game is closed (the launcher's Continue) */

typedef struct ngstate ngstate_t;
void st_io(ngstate_t *s, void *p, size_t n);
bool st_saving(const ngstate_t *s);
bool st_more(const ngstate_t *s);         /* saving, or data left to load (optional tails) */
void st_fail(ngstate_t *s);               /* the data does not fit: abort the load */
#define ST_IO(s, v) st_io((s), &(v), sizeof(v))

/* module hooks */
void recomp_state(ngstate_t *s);
#ifdef NGL_STATIC_CALLBACKS
#define NGL_CALLBACK_TAG 0x3542434eu  /* NCB5 */
void recomp_callback_state(ngstate_t *s, bool present);
#endif
void recomp_state_loaded(void);           /* after everything else is restored: rebuild the dispatch tables */
void sound_state(ngstate_t *s);
void sound_state_tail(ngstate_t *s);
void sound_z80_aot_state(ngstate_t *s);
void hle_state(ngstate_t *s);
void hle_state_tail(ngstate_t *s);
void cd_dma_state_tail(ngstate_t *s);
void cart_prot_state(ngstate_t *s);
void main_state(ngstate_t *s);

/* front end */
void state_init(uint32_t *framebuf, size_t framebuf_bytes, uint32_t game_id);
const char *state_slot_path(int slot);    /* slot 1..STATE_SLOTS, or STATE_AUTO */
bool state_save(const char *path);
bool state_load(const char *path);
int state_load_latest(void);             /* slot number, 0 if no matching slot, -1 if loading failed */
bool state_info(const char *path, time_t *when);   /* false: empty slot or unusable file */
const char *state_error(void);            /* reason of the last failure */
/* ArcadeRecomp, Phase 0: in memory, uncompressed (rollback); the buffer is reused between saves */
bool state_mem_save(uint8_t **buf, size_t *len, size_t *cap);
bool state_mem_load(const uint8_t *buf, size_t len);
bool state_mem_load_other(const uint8_t *buf, size_t len);   /* a state another machine kept (online play) */
bool state_quiet_save(uint8_t **buf, size_t *len, size_t *cap);   /* without the sound half (wide_side.c) */
bool state_quiet_load(const uint8_t *buf, size_t len);
bool state_quiet_load_other(const uint8_t *buf, size_t len);               /* one that the game kept, in its helper (side_helper.h) */
uint32_t state_mem_unsaved(void);   /* hash of the memory a small rollback state leaves out: must never change */

#ifdef __cplusplus
}
#endif
#endif
