/* ArcadeRecomp addition (not PCSX ReARMed's), GPL-2.0-or-later: a wider picture for a game whose own program places what
   lies beside the old screen (ag_wide.c). Off (the start): nothing here does anything. */
#ifndef AG_WIDE_H
#define AG_WIDE_H
#include <stdint.h>
#define AG_WIDE_MARGIN 53       /* dots at each side */
#define AG_WIDE_LINES 224       /* what is shown of 240 lines: the rest is black in these games. 426x224 fills 16:9 as the arcade machine's 320x224 fills 4:3 */
struct psx_gpu;
extern int ag_wide_on;          /* the player's setting */
extern int ag_wide_known;       /* the program that runs is one this knows, on or off */
extern int ag_wide_active;      /* on, and the program that runs is one this knows */
void ag_wide_frame(void);       /* before each frame: is it a known program? its numbers are set, or set back */
void ag_wide_list(const uint32_t *list, int n, const uint32_t *ex_before, const uint16_t *vram);   /* drawing commands that were just carried out */
void ag_wide_keep(int x, int y, int w, int h);                       /* something is about to be written into the video memory */
void ag_wide_upload(int x, int y, int w, int h);                     /* a picture was put into the video memory */
void ag_wide_copy(int sx, int sy, int dx, int dy, int w, int h);     /* copied inside it */
unsigned ag_wide_state_size(void);     /* a saved game: how much more there is to keep now, */
void ag_wide_save(void *to);           /* that, */
void ag_wide_load(const void *from, unsigned size);                     /* and back again */
int ag_wide_shown(const struct psx_gpu *gpu);                        /* is what is shown now shown wide? */
uint8_t *ag_wide_picture(const struct psx_gpu *gpu, int src_x, int src_y, int w, int h);   /* the shown picture with its sides, 1024 dots a line */
#endif
