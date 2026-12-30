/* ArcadeRecomp, the wider view: two programs that help a Neo Geo game with what lies beside the screen.
 *
 * What stands at the left and the right of the old picture the game itself draws, with its camera moved (wide_side.c).
 * Each side costs as much as one to two frames of the game. Done between the frames of the game it was too much for a PC that is
 * busy with something else: there were fewer such looks then, and what stood beside the screen stood still like a picture.
 *
 * So this launcher is started twice more, without a window: one for the left, one for the right. Each builds the same
 * machine (the game's program, no pictures, no sound), gets the state from which a picture begins, runs it with the camera
 * moved and hands back the video memory. The game goes on meanwhile and takes it when it is there.
 *
 * Shared memory and events, both by name; the helpers end when the game does. Elsewhere than on Windows: none (sides_start
 * says so), and the game does it itself as before. */
#ifndef SIDE_HELPER_H
#define SIDE_HELPER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define SIDE_VRAM 0x8800                 /* words of video memory that make a picture */
#define SIDE_COLOURS 0x1000
#define SIDE_STEPS 12

typedef struct { uint8_t p1, p2, st, p3, p4, coin; } SideControls;
/* one run with the camera moved: a frame each from one VBlank to the next */
typedef struct {
    uint32_t cell;                       /* the word that holds the camera, and its value at the start */
    uint16_t begin;
    int limits[8];                       /* the game's own limits moved by so much (recomp_rt.h) */
    int wanted, n;                       /* the picture wanted is the so-many-th new one; so many frames at most */
    struct { SideControls a, b; uint16_t hold; } step[SIDE_STEPS];   /* before and after the frame's end; the camera then */
} SideRun;

/* how the game was started: all that a helper's machine must have the same */
typedef struct {
    char set[64], lib[1024];             /* the set's name; the translated program */
    int mvs, free_play, four, cpu, same;
    double clock;
    uint32_t prom_size, machine_size;
} SideStart;

typedef struct { uint16_t vram[SIDE_VRAM], colours[SIDE_COLOURS]; } SidePicture;    /* what comes out, with the colours the game has loaded for it */

/* in the game */
bool sides_start(const SideStart *s, const uint8_t *prom, const void *machine);   /* false: no helpers here */
bool sides_up(int e);                    /* the helper of that side has its machine ready, and is alive */
bool sides_post(int e, const SideRun *r, const uint8_t *state, size_t len);
bool sides_done(int e, double ms);       /* waits so long at most */
const SidePicture *sides_picture(int e, double *ms);   /* NULL: it did not work out */
void sides_end(void);
void sides_rank(void);                   /* this program goes before what else the PC does in the background, and is not slowed */

/* in a helper */
const SideStart *sides_open(const char *name, int e, const uint8_t **prom, const void **machine);
void sides_ready(void);
const SideRun *sides_next(const uint8_t **state, size_t *len);      /* waits; NULL: the game has ended */
void sides_answer(const SidePicture *p, double ms);                 /* NULL: it did not work out */

#ifdef __cplusplus
}
#endif
#endif
