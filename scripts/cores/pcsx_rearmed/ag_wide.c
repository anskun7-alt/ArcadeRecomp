/* ArcadeRecomp addition (not PCSX ReARMed's), GPL-2.0-or-later: see ag_wide.h.
   The middle of the picture is always the video memory as the PlayStation has it. The two sides cannot lie there (art begins
   right beside the picture), so they have a place of their own here: each drawing command is carried out a second time, only
   for the dots beside the old picture. The game itself has to place something there. That is what the tables are for: numbers
   in its program, changed in memory only, each with what was there before. */
#include <string.h>
#include <stdlib.h>
#include "gpu.h"
#include "ag_wide.h"
#include "../../libpcsxcore/r3000a.h"
#include "../../libpcsxcore/psxmem.h"

#define M AG_WIDE_MARGIN
#define S (2 * M + 16)                  /* what is drawn at each side: twice what is shown, as the picture moves aside at the end of a stage */
#define W (320 + 2 * S)
#define H 240

int ag_wide_on, ag_wide_known, ag_wide_active;
static uint16_t s_side[2][H][W];        /* the picture's two buffers, at lines 0 and 240 of the video memory */
static uint8_t s_mark[2][H][W];         /* 0: nothing drawn there, 1: drawn, 2: the mirror image of a layer that has nothing there, 3: a piece of the stage, 4: of its foremost layer,
                                            5: of a boss that is built like the stage */
static uint8_t s_of[2][H][W];           /* which layer's piece it is (its number + 1), also in the old picture's outer columns */
static uint16_t s_is[2][H][W];          /* and its colour, whatever stands before it */
static unsigned s_turn[8], s_turns; /* which layer was drawn last: it is the nearer one */
static int s_first[2][15], s_last[2][15];  /* where the first piece of the stage begins and the last one ends, in each row of 16 lines */
static int s_aside[2];                  /* how far the picture is moved to the right */
static int s_shown;
static int s_end = 1023;                /* the column where the part of the stage ends that is ready (1023: beyond the picture) */
/* The next part's art comes over the last part's as soon as that one has left the old picture. It can still be seen here at the
   left. So each block of 16 x 16 of the video memory is kept as it was before (s_old), with how far the player had walked then. */
#define BLOCK(x, y) (((y) >> 4 & 31) * 64 + ((x) >> 4 & 63))
static uint16_t s_old[1024 * 512];
#define LAYERS 8
static struct { int walked, when, often, saved, x[LAYERS], y[LAYERS]; } s_kept[2048];     /* x, y: how far each layer of the stage had come, and how high */
static struct { uint32_t at; int x, before, y; } s_layer[LAYERS];          /* the layers now, and one step ago (what is drawn is mostly from then) */
/* A layer that begins anew for ever, but whose beginning is only a plain colour, as something stands in front of it: seen once. */
static const struct { uint32_t map, by, with; } s_once[] = {
  { 0x169808, 0x16981c, 0x024b022a },   /* Metal Slug X, the last boss: the clouds */
};
/* A boss that is built like the stage, but flies about: known by its colours (the column of their place and the lines), only where the word
   at "by" is "with". Nothing of it is ever the art of before. It waits just beyond the old picture, at the right before its art is there (its
   first colours' place then still holds a, b, c), and at the left once it is beaten (at column "gone"): not seen there. */
static const struct { uint32_t by, with; int x, from, to; uint16_t a, b, c; uint32_t at; int gone; } s_flies[] = {
  { 0x16981c, 0x024b022a, 0x27, 0xf2, 0xf7, 0x3333, 0x4432, 0x7655, 0x166ef0, -160 },   /* Metal Slug X, the last boss: its ships */
};
/* What each layer has: from which place of the stage on, and up to where. Beyond that it goes on as its own mirror image.
   lost: before that place its art is not known (a game saved without it, or the wide picture was switched on in the middle). */
#define NEVER -32768
static struct { int from, to, cut; } s_has[LAYERS];          /* cut: what the game lays beyond "to" is not meant to be seen */
static int s_foremost = -1;              /* which layer is the foremost */
static int s_stage;                      /* there is a stage: at least one layer wider than the old picture (a title or a loading picture has none) */
static int s_lost[LAYERS];
static int s_unknown = 1;                /* the art of before is not known: from the next picture on */
static struct { uint32_t art; int layer; } s_whose[1024];               /* whose piece it was the last time only one could be meant */
static int s_walked, s_when;
static struct { uint32_t t, more; int place, first, last; } seen[1024][4];
static int s_begin = -1023;             /* the column where the stage begins now: the memory of what was before that holds something else */
static int s_start = -1023;             /* the column where the foremost layer begins: nothing of it lies before that, only what is behind it */
#define CUT ((240 - AG_WIDE_LINES) / 2)    /* lines at the top and at the bottom that this game leaves black */
#define HIDDEN 16                       /* as much of the scene before it is never shown, but goes on as this one's mirror image */
static int s_scene = -1023;             /* the column where the last scene of a stage begins, once the camera has come to its end */
static int s_tower;                      /* the stage goes upwards: its parts lie on top of each other */
static int s_climbs;                     /* the end (s_end) is one of a stage that climbs */
static int s_framed;                     /* a fight for which the picture stands aside, so that it fills it: how far */
static int s_panned;                     /* that scene moves back again (the last boss, once the hut is broken): the picture then stays on the scene as it is */
static int s_from[2], s_to[2] = { 319, 319 };   /* the columns the game itself draws in, for each */

/* ---- the games ---- */
typedef struct { uint32_t at, was, is; } Patch;
typedef struct { uint32_t from, to; } Room;       /* more room for the commands of the pieces: 16 bytes each, made once */
#include "ag_wide_games.h"
static const struct { uint32_t at, was, is, by, with; } s_marks[] = {   /* pieces of a stage's map; only if the word at "by" is "with" */
  { 0x149944, 0x01ff01ff, 0x01b501c9, 0x149948, 0x010d0081 },           /* Metal Slug X, mission 4, by the fence: the wall goes on there */
  { 0x1499b0, 0x01ff01ff, 0x01b601ca, 0x1499b4, 0x010e0082 },
  { 0x147138, 0x00000000, 0x009d008f, 0x147130, 0x008f00ab },           /* mission 6, the first wall: its two lowest rows go on */
  { 0x14713c, 0x00000000, 0x008f00ab, 0x147130, 0x008f00ab },
  { 0x147140, 0x00000000, 0x00ab009d, 0x147130, 0x008f00ab },
  { 0x147144, 0x00000000, 0x009d008f, 0x147130, 0x008f00ab },
  { 0x147148, 0x00000000, 0x008f00ab, 0x147130, 0x008f00ab },
  { 0x147160, 0x00000000, 0x01fc01fb, 0x147158, 0x01fc01fb },
  { 0x147164, 0x00000000, 0x01fe01fd, 0x147158, 0x01fc01fb },
  { 0x147168, 0x00000000, 0x01fc01fb, 0x147158, 0x01fc01fb },
  { 0x14716c, 0x00000000, 0x01fe01fd, 0x147158, 0x01fc01fb },
};

#define RAM(a) ((a) >> 21 == 0x80000000u >> 21)
static uint32_t *word(uint32_t at) { return (uint32_t *)(psxRegs.ptrs.psxM + (at & 0x1ffffc)); }
/* Each stage brings a piece of program of its own, which asks how far the player has walked ("walked": the low half of that
   number's address, 800Fxxxx) and puts things up, or takes them away. It does so by the old picture's edge: 56 dots earlier, or
   later when it takes away. The place for that is the empty instruction between reading the number and comparing it. */
static int own_program(uint16_t walked, uint32_t from, uint32_t to, int on)
{
  uint32_t *p = word(from), *end = word(to) - 8;
  int changed = 0, i;
  for (; p < end; p++) {
    const uint32_t v = LE32TOH(*p);
    if ((v & 0xffff) != walked || (v >> 26 != 0x21 && v >> 26 != 0x25)) continue;     /* lh, lhu */
    const int base = v >> 21 & 31, now = v >> 16 & 31;
    for (i = 1; i < 7 && LE32TOH(p[-i]) != (0x3c00800f | base << 16); i++) ;
    if (i == 7) continue;
    for (i = 1; i < 3; i++) {           /* the empty instruction is the next one, or the one after another reading */
      const uint32_t gap = LE32TOH(p[i]), cmp = LE32TOH(p[i + 1]);
      const int a = cmp >> 21 & 31, b = cmp >> 16 & 31, other = a == now ? b : a;
      if ((cmp & 0xfc0007fe) != 0x2a || (a != now && b != now) || a == b) continue;   /* slt, sltu */
      int away = 0, k, reg = i == 1 ? other : now, by;
      for (k = 2; k < 6; k++) { const uint32_t w = LE32TOH(p[i + k]); away |= w >> 26 == 9 && ((w & 0xffff) == 0x515c || (w & 0xffff) == 0x51dc); }
      by = (reg == now) != away ? M + 3 : -(M + 3);
      if (!reg) break;
      const uint32_t is = 0x24000000 | reg << 21 | reg << 16 | (by & 0xffff);
      if (gap == (on ? 0 : is)) { p[i] = HTOLE32(on ? is : 0); changed++; }
      break;
    }
  }
  return changed;
}
/* The list of the camera's way: "until the player has walked X" and then what happens there. A layer of the stage that begins there
   (7: which, column, row, picture, speed) begins at the old picture's edge, so X becomes 56 less. X is a multiple of 16 before that. */
/* Art for the next part of the stage (26, two numbers) is brought in early, and once more at its old place. For that a short
   list of its own lies at EARLY, in memory the game does not use: that line alone, then one that is never reached. Behind it is noted
   where the game's own list goes on. */
#define EARLY 0xf8e0
static struct { uint32_t line; } s_twice;       /* the line whose art has been brought already */
static int s_awaits;                     /* the place of a part whose art comes with the next line, behind a call of the stage's own program that prepares it */
/* Much of that art comes from the disc on the way, and may not be there yet when a player runs. So only the lines that are listed here,
   only if the beginning of their data is what it must be, and only once nothing has moved there for a third of a second (it is filled from
   its beginning to its end). Everything else comes at its old place. */
static const struct { uint32_t line, data, sum; } s_early[] = {
  { 0xa8d66, 0x13d670, 0x07adfe71 },   /* Metal Slug X, mission 2 */
  { 0xa8da6, 0x1456d0, 0x70f8aa7a },
  { 0xa8dd8, 0x13d160, 0xfb044f25 },
  { 0xa8e00, 0x14d260, 0x2be44fa6 },
  { 0xa8e24, 0x148358, 0xb5738a8f },
  { 0x118836, 0x146000, 0xdaf8b9e2 },   /* Metal Slug X, mission 4 */
  { 0x11885e, 0x14e1c0, 0x4e3aad52 },
  { 0x118876, 0x14e1e0, 0x67eac9e5 },
  { 0x1188b0, 0x14b9f4, 0x6a330ee6 },
  { 0x118a2e, 0x14b9f4, 0xa54db8f9 },
  { 0x118b8a, 0x140000, 0x66f8f6de },
  { 0x122826, 0x14feb4, 0x64399c3e },   /* Metal Slug X, mission 6 */
};
static uint32_t sum_of(uint32_t at, int n)
{
  uint32_t h = 2166136261u;
  for (; n > 0; n -= 4, at += 4) h = (h ^ LE32TOH(*word(at))) * 16777619u;
  return h;
}
static int art_ready(uint32_t line, uint32_t data)
{
  static struct { uint32_t line, sum; int still; } s_seen;
  int i;
  if ((data & 0x1fffff) > 0x1e0000) return 0;
  for (i = 0; i < (int)(sizeof(s_early) / sizeof(s_early[0])); i++) if (s_early[i].line == (line & 0x1fffff) && s_early[i].data == (data & 0x1fffff)) break;
  if (i == (int)(sizeof(s_early) / sizeof(s_early[0]))) return 0;
  const uint32_t sum = sum_of(data, 0x18000);
  if (s_seen.line != line || s_seen.sum != sum) { s_seen.line = line; s_seen.sum = sum; s_seen.still = 0; }
  return ++s_seen.still > 20 && sum_of(data, 0x2000) == s_early[i].sum;
}
static void path_back(uint32_t at)              /* the wide picture is turned off meanwhile, or a game was saved then */
{
  const uint32_t from = LE32TOH(*word(at));
  if (from >= 0x80000000u + EARLY && from <= 0x80000000u + EARLY + 12) *word(at) = *word(EARLY + 16);
}
/* The enemies' lines. A stage's own program holds its soldiers between two lines a little inside the old picture ("until x is below 32",
   "or not below 289"), and sends them to one of the two (288, 32 or 48). All of these lie as much further out as the picture does now. */
static uint32_t own_place(const uint32_t *p, const uint32_t *start)        /* a number that is kept as the place to go to: where in the thing (0: it is not) */
{
  const uint32_t reg = LE32TOH(*p) >> 16 & 31, before = LE32TOH(p[-1]);
  const uint32_t *q = before >> 26 == 2 ? word(before << 2) : p + 1;       /* (behind a jump: it goes on there) */
  int i;
  if (before >> 26 == 2 && (q < start || q > p + 0x1000)) return 0;
  for (i = 0; i < 5; i++) {
    const uint32_t v = LE32TOH(q[i]), op = v >> 26, at = v & 0xffff;
    if (op == 0x29 && (v >> 16 & 31) == reg && at >= 204 && at <= 220) return at;
    if ((op == 9 || op == 13 || op == 15 || op == 33 || op == 35 || op == 37) && (v >> 16 & 31) == reg) return 0;
  }
  return 0;
}
/* How far out the lines lie follows what is shown. Both amounts are odd, so that a number tells by itself whether it was moved already
   (the original ones differ by even numbers); they are noted in the game's own memory, so a saved game brings them along. */
typedef struct { int was[2], is[2]; } Lines;         /* at the left, at the right */
#define NUMBER(v) ((int)(short)((v) & 0xffff))
static int own_left(int v, const Lines *l)           /* is this a line at the left? */
{
  static const short left[] = { 16, 24, 32, 48, 64 };
  int i;
  for (i = 0; i < 5; i++) if (v == left[i] || v == left[i] - l->was[0] || v == left[i] - l->is[0]) return left[i];
  return 0;
}
static int line_to(uint32_t *q, int to)
{
  const uint32_t v = LE32TOH(*q), n = (v & 0xffff0000) | (to & 0xffff);
  if (v == n) return 0;
  *q = HTOLE32(n);
  return 1;
}
static int own_lines(uint32_t from, uint32_t to, const Lines *l)
{
  uint32_t *start = word(from) + 64, *p = start, *end = word(to) - 64;
  int changed = 0, i;
  for (; p < end; p++) {
    const uint32_t v = LE32TOH(*p);
    int n = NUMBER(v), old;
    if (n < 288 || n > 305 + 2 * M + 1 || (v >> 26 != 10 && (v & 0xffe00000) != 0x24000000)) continue;
    for (old = 288; old <= 305; old += old == 288 ? 1 : 8) if (n == old || n == old + l->was[1] || n == old + l->is[1]) break;
    if (old > 305 || (v >> 26 == 10) != (old != 288)) continue;
    if (old != 288) {
      int pair = 0;
      for (i = -10; i <= 10; i++) {
        const uint32_t w = LE32TOH(p[i]);
        const int at = w >> 26 == 10 && (w >> 21 & 31) != 29 ? own_left(NUMBER(w), l) : 0;
        if (at) { pair = 1; changed += line_to(p + i, at - l->is[0]); }
      }
      if (pair) changed += line_to(p, old + l->is[1]);
    }
    else {
      const uint32_t at = own_place(p, start);
      if (!at) continue;
      for (i = -47; i < 48; i++) {
        const uint32_t w = LE32TOH(p[i]);
        const int left = (w & 0xffe00000) == 0x24000000 ? own_left(NUMBER(w), l) : 0;
        if ((left == 32 || left == 48) && own_place(p + i, start) == at) changed += line_to(p + i, left - l->is[0]);
      }
      changed += line_to(p, old + l->is[1]);
    }
  }
  return changed;
}
/* the same lines in the program itself: an enemy may shoot from 17 to 303 */
static int main_lines(const Lines *l)
{
  static const struct { uint32_t at; short was, side; } s[] = { { 0x3f0a4, 17, 0 }, { 0x3f0ac, 304, 1 }, { 0xb3ac8, 17, 0 }, { 0xb3ad8, 304, 1 },
    { 0x22324, 28, 0 }, { 0x2240c, 292, 1 } };        /* (and the player is pushed along no further than from 28 to 292) */
  int i, changed = 0;
  for (i = 0; i < 6; i++) {
    const int n = NUMBER(LE32TOH(*word(s[i].at))), k = s[i].side, sign = k ? 1 : -1;
    if (LE32TOH(*word(s[i].at)) >> 26 == 10 && (n == s[i].was || n == s[i].was + sign * l->was[k])) changed += line_to(word(s[i].at), s[i].was + sign * l->is[k]);
  }
  return changed;
}
#define NOTE 0xf200
static int lines(uint32_t from, uint32_t to, int on)
{
  static int still, last;
  uint32_t *note = word(NOTE);
  const uint32_t n = LE32TOH(*note);
  Lines l;
  int changed;
  l.was[0] = n & 0xff; l.was[1] = n >> 8 & 0xff;
  still = s_shown == last ? still + 1 : 0; last = s_shown;
  if (!on) l.is[0] = l.is[1] = 0;
  else if (n && still < 20) { l.is[0] = l.was[0]; l.is[1] = l.was[1]; }       /* (once the picture stands) */
  else { l.is[0] = (M - s_shown) | 1; l.is[1] = (M + s_shown) | 1; if (l.is[0] < 1) l.is[0] = 1; if (l.is[1] < 1) l.is[1] = 1; }
  changed = own_lines(from, to, &l) + main_lines(&l);
  if (n != (uint32_t)(l.is[0] | l.is[1] << 8)) *note = HTOLE32(l.is[0] | l.is[1] << 8);
  return changed;
}
enum { NOBODY = 0x7fff };
static int s_whale;
static int s_player_at[2] = { NOBODY, NOBODY };        /* (where they stand, see ag_wide_frame) */
/* Where a player may walk: 28..292 of the old picture (20 dots inside its edges), kept as left, top, width, height. Now 20 dots inside the
   edges of the picture as it is shown. */
static void walk_area(uint32_t at, int on)
{
  static const uint32_t top[] = { 0xff00, 0x20 }, high[] = { 480, 160 };
  int i;
  for (i = 0; i < 2; i++) {
    uint32_t *to = word(at + 8 * i);
    if (LE32TOH(to[0]) >> 16 != top[i] || LE32TOH(to[1]) >> 16 != high[i]) continue;
    to[0] = HTOLE32(top[i] << 16 | ((on ? 20 - M + s_shown : 28) & 0xffff));
    to[1] = HTOLE32(high[i] << 16 | (on ? 280 + 2 * M : 264));
  }
}
static void path(uint32_t at, uint32_t halt)
{
  static const signed char args[] = { -1, -1, -1, -1, -1, 1, -1, 5, -1, 4, 1, 1, 1, 4, 2, 1, 2, 1, 1, 5, -1, 1, -1, -1, -1, 1 };
  const uint32_t from = LE32TOH(*word(at));
  uint16_t *p, *q;
  int gone = -1, i, k;
  if (from >> 21 != 0x80000000u >> 21 || ((from & 0x1fffff) < 0x10000 && ((from & 0x1fffff) < EARLY || (from & 0x1fffff) > EARLY + 12)) || (from & 0x1fffff) > 0x1fff00) return;
  p = (uint16_t *)(psxRegs.ptrs.psxM + (from & 0x1ffffe));
  if ((from & 0x1fffff) >= EARLY && (from & 0x1fffff) <= EARLY + 12) {
    if (LE16TOH(p[1]) == 0x7fff) path_back(at);         /* (done) */
    return;
  }
  if (from != s_twice.line) s_twice.line = 0;
  s_awaits = 0;
  if (LE16TOH(p[0]) != 0 || (LE16TOH(p[1]) & 15) || LE16TOH(p[1]) < 64) return;
  /* (only if nothing else is on that line: the rest belongs to its place. And not while a halt of the camera is set: the art itself may
     still be on its way from the disc) */
  q = LE16TOH(p[2]) == 22 ? p + 4 : p + 2;
  k = LE16TOH(q[0]) == 26 && LE16TOH(q[2]) >> 5 == 0x8000 >> 5 ? 3 : 0;      /* (never 25: that art comes from the disc, and may not be there yet) */
  if (k && LE16TOH(q[k]) == 0 && LE16TOH(q[k + 1]) >= LE16TOH(p[1])) {
    if (q != p + 2) s_awaits = LE16TOH(p[1]) + 320;
    else if (!s_twice.line && LE32TOH(*word(halt)) >> 16 == 0xffff && art_ready(from, LE16TOH(q[1]) | (uint32_t)LE16TOH(q[2]) << 16)) {
      uint16_t *to = (uint16_t *)(psxRegs.ptrs.psxM + EARLY);
      to[0] = 0; to[1] = HTOLE16(LE16TOH(p[1]) - (M + 3));
      for (i = 0; i < k; i++) to[2 + i] = q[i];
      to[2 + k] = 0; to[3 + k] = HTOLE16(0x7fff);
      *word(EARLY + 16) = HTOLE32(from);
      s_twice.line = from;
      *word(at) = HTOLE32(0x80000000u + EARLY);
    }
    return;
  }
  for (q = p + 2; q < p + 40; q += 1 + args[LE16TOH(q[0])]) {
    /* (18: a layer is taken away. If its successor stands in the middle of the picture at once, it is a new sky, put there behind a tower:
       that stays at its place, its height depends on it) */
    if (LE16TOH(q[0]) == 18) gone = LE16TOH(q[1]);
    if (LE16TOH(q[0]) == 7 && LE16TOH(q[1]) == gone && LE16TOH(q[2]) * 16 < LE16TOH(p[1]) + 64) return;
    if (LE16TOH(q[0]) == 7) { p[1] = HTOLE16(LE16TOH(p[1]) - (M + 3)); return; }
    if (LE16TOH(q[0]) >= sizeof(args) || args[LE16TOH(q[0])] < 0) return;
  }
}
/* A stage is made of parts side by side, each with pieces of its own; the next part's pieces are brought in only when the game goes
   on there. Until then the camera halts where that part would come into the old picture. Where does it begin? */
static int part_end(uint32_t layers, uint32_t front, uint32_t halt, uint32_t walked_at)
{
  const int stop = LE32TOH(*word(halt)) >> 16, walked = LE32TOH(*word(walked_at)) >> 16;
  uint32_t n = LE32TOH(*word(layers));
  int i, k, end = 1023;
  s_begin = s_start = s_scene = -1023; s_panned = s_climbs = s_tower = 0;
/* (its list of things to draw is often over 90 long: the layers stand near the end) */
  for (i = 0; i < 256 && RAM(n); i++, n = LE32TOH(*word(n + 4))) {
    if (LE32TOH(*word(n + 8)) >> 16 != 4) continue;            /* (4: a layer of the stage) */
    const uint32_t at = LE32TOH(*word(n + 12));
    if (!RAM(at)) continue;
    const int x = LE32TOH(*word(at + 16)) >> 16;
    uint32_t p = LE32TOH(*word(at + 36)), pieces = 0;
    if (at == front && x >= 0 && x < M && RAM(LE32TOH(*word(p)))) s_start = -x;
    if (at == front && RAM(p) && RAM(LE32TOH(*word(p)))) s_tower = LE32TOH(*word(p + 8)) >> 16 != 0;   /* (a part has a height only there) */
    int from = 0;
    /* a layer that ends where the camera halts: its next part is put there later (one that goes on for ever has a last part of 64000 or so) */
    const int own = x == walked;
    int last = 0, before = 0;
    for (k = 0; k < 32 && RAM(p); k++, p += 16) {
      const uint32_t map = LE32TOH(*word(p)), its = LE32TOH(*word(p + 4));
      const int wide = LE32TOH(*word(p + 8)) & 0xffff;
      if (!RAM(map) || wide == 0 || wide == 0xffff) { last = 1; break; }
      if (own && from + wide <= x && (LE32TOH(*word(map)) & 0xffff) != 0x23) s_begin = from + wide - x;     /* (each map begins with 0x23) */
      if (own && k && its != pieces && from >= stop + 320 && from <= stop + 336 && stop != 0xffff) return from - x;       /* (its art comes when the player goes on) */
      pieces = its; before = from; from += wide;
      /* a stage that climbs: its next part lies lower down and is not there yet; this one's last column is empty */
      if (LE32TOH(*word(p + 8)) >> 16 && !(LE32TOH(*word(p + 12)) & 0xffff) && RAM(LE32TOH(*word(p + 16))) && LE32TOH(*word(p + 28)) & 0xffff
          && from - 16 - x >= 304 && from - 16 - x < 320 + M) { end = from - 16 - x; s_climbs = 1; }
    }
    if (last && k > 1 && at == front && from - x >= 304 && from - x <= 320) s_scene = before - x;
    if (last && k > 1 && at == front && stop == 0xffff && x < walked && x >= walked - 64 && from - walked >= 304 && from - walked <= 320 && from - before == 416) { s_scene = before - x; s_panned = 1; }
    if (last && k > 1 && stop != 0xffff && walked <= stop) {
      const int then = from - x - (stop - walked);
      if (then >= 304 && then < 320 + M) end = from - x < end ? from - x : end;
    }
    /* (no halt, and still nothing after it: the way out at the end of a stage) */
    if (last && k > 1 && stop == 0xffff && from - x >= 304 && from - x < 320 + M && from - x < end) end = from - x;
  }
  return end;
}
/* from where to where a layer has parts, around what is shown now (x: how far it has come) */
static int extent(uint32_t p, int x, int *first, int *end)     /* (gives back "cut") */
{
  int k, i, from = 0;
  *first = 0; *end = 32767;
  for (k = 0; k < 32 && RAM(p); k++, p += 16) {
    const uint32_t map = LE32TOH(*word(p));
    const int wide = LE32TOH(*word(p + 8)) & 0xffff;
    if (LE32TOH(*word(p + 8)) >> 16) { *first = NEVER; *end = 32767; return 0; }     /* (parts on top of each other: not here) */
    if (RAM(map) && wide && (LE32TOH(*word(map)) & 0xffff) != 0x23) {
      if (wide != 0xffff && from + wide <= x + 16) *first = from + wide;            /* (gone already) */
      else if (from >= x + 304) { *end = from; return 0; }                          /* (not there yet) */
    }
    if (from && from == s_awaits && x == s_walked && from >= x + 304) { *end = from; return 1; }     /* (its art is not) */
    if (!RAM(map) || !wide) { if (from >= x + 304) *end = from; return 0; }
    if (wide == 0xffff) {
      for (i = 0; i < (int)(sizeof(s_once) / sizeof(s_once[0])); i++)
        if ((map & 0x1fffff) == s_once[i].map && LE32TOH(*word(s_once[i].by)) == s_once[i].with) { *end = from + (LE32TOH(*word(map + 4)) & 255) * 16; return 1; }
      return 0;
    }
    from += wide;
  }
  return 0;
}
/* where each layer of the stage is */
static void layers_now(uint32_t layers, uint32_t front)
{
  uint32_t n = LE32TOH(*word(layers));
  int i, k, b, there[LAYERS] = { 0 };
  s_foremost = -1;
  if (s_unknown) { memset(s_layer, 0, sizeof(s_layer)); memset(s_kept, 0, sizeof(s_kept)); memset(seen, 0, sizeof(seen)); }
  for (i = 0; i < 256 && RAM(n); i++, n = LE32TOH(*word(n + 4))) {
    const uint32_t at = LE32TOH(*word(n + 12));
    if (LE32TOH(*word(n + 8)) >> 16 != 4 || !RAM(at)) continue;
    const int x = LE32TOH(*word(at + 16)) >> 16;
    for (k = 0; k < LAYERS && s_layer[k].at != at; k++) ;
    if (k == LAYERS) {
      for (k = 0; k < LAYERS && s_layer[k].at; k++) ;
      if (k == LAYERS) continue;
      s_layer[k].at = at; s_layer[k].x = s_layer[k].before = x;
      s_lost[k] = s_unknown && x > 0 ? (x + 15) & ~15 : NEVER;
      for (b = 0; b < 2048; b++) s_kept[b].x[k] = -32768;
    }
    if (x < s_layer[k].x - 64 || x > s_layer[k].x + 64) {      /* (a layer can begin to count anew in the middle of a stage) */
      for (b = 0; b < 2048; b++) if (s_kept[b].x[k] != -32768) s_kept[b].x[k] += x - s_layer[k].x;
      if (s_lost[k] != NEVER) s_lost[k] += x - s_layer[k].x;
      s_layer[k].x = s_layer[k].before = x;
    }
    if (s_lost[k] != NEVER && x <= s_lost[k] - 16) s_lost[k] = (x + 15) & ~15;     /* (back again: the game has brought it once more) */
    s_has[k].cut = extent(LE32TOH(*word(at + 36)), x, &s_has[k].from, &s_has[k].to);
    if (x != s_layer[k].x) { s_layer[k].before = s_layer[k].x; s_layer[k].x = x; }
    s_layer[k].y = (int16_t)LE32TOH(*word(at + 20));
    there[k] = 1;
    if (at == front) s_foremost = k;
  }
  for (k = 0; k < LAYERS; k++) if (!there[k]) s_layer[k].at = 0;
  s_unknown = 0;
  for (k = s_stage = 0; k < LAYERS; k++) s_stage |= s_layer[k].at && s_has[k].to - s_has[k].from > 352;
}
/* whose piece is this? Each layer's pieces lie 16 apart from where it begins. If that fits two, it is the one that had this art before. */
/* does this layer's map have that piece (its place in the art: t, its page: tp) in the column that is drawn at x now?
   (not its colours: the game exchanges them for light and dark. Gives back where in the map, or 0) */
static struct { uint32_t its; int row; } s_found;          /* where that piece was found: the list of pieces, the row in the map */
static uint32_t on_map(int k, int x, uint32_t t, uint32_t tp)
{
  int now, i, r;
  for (now = 0; now < 2; now++) {
    const int place = x + (now ? s_layer[k].x : s_layer[k].before);
    uint32_t p = LE32TOH(*word(s_layer[k].at + 36));
    int from = 0;
    if (place & 15 || place < 0) continue;
    for (i = 0; i < 32 && RAM(p); i++, p += 16) {
      const uint32_t map = LE32TOH(*word(p)), its = LE32TOH(*word(p + 4)), size = LE32TOH(*word(p + 8));
      const int wide = size & 0xffff;
      if (!RAM(map) || !wide || size >> 16) break;
      if (wide != 0xffff && place >= from + wide) { from += wide; continue; }        /* (its map may be gone already) */
      if ((LE32TOH(*word(map)) & 0xffff) != 0x23) break;
      {
        const uint8_t *has = (const uint8_t *)word(map + 4);
        const int w = has[0], h = has[1];
        if (!w || !RAM(its)) break;
        for (r = 0; r < h; r++) {
          const uint32_t cell = map + 8 + 2 * (r * w + ((place - from) >> 4) % w), n = LE32TOH(*word(cell)) >> (cell & 2) * 8 & 0xffff;
          if (n && !((LE32TOH(*word(its + n * 8)) ^ t) & 0xffff) && (LE32TOH(*word(its + n * 8 + 4)) >> 16 & 31) == (tp & 31)) { s_found.its = its; s_found.row = r; return cell & 0x1fffff; }
        }
        break;
      }
    }
  }
  return 0;
}
/* the other way round: which piece has this layer at that place of the stage, in that row? Gives back where in the map, or 0 */
static uint32_t piece_at(int k, int place, int row, uint32_t *its)
{
  uint32_t p = LE32TOH(*word(s_layer[k].at + 36));
  int from = 0, i;
  for (i = 0; place >= 0 && i < 32 && RAM(p); i++, p += 16) {
    const uint32_t map = LE32TOH(*word(p)), size = LE32TOH(*word(p + 8));
    const int wide = size & 0xffff;
    if (!RAM(map) || !wide || size >> 16) break;
    if (wide != 0xffff && place >= from + wide) { from += wide; continue; }
    const uint8_t *has = (const uint8_t *)word(map + 4);
    *its = LE32TOH(*word(p + 4));
    if ((LE32TOH(*word(map)) & 0xffff) != 0x23 || !has[0] || row >= has[1] || !RAM(*its)) break;
    return (map + 8 + 2 * (row * has[0] + ((place - from) >> 4) % has[0])) & 0x1fffff;
  }
  return 0;
}
static int whose(int x, uint32_t art, uint32_t t)
{
  const uint32_t h = (art * 2654435761u) >> 22;
  int k, one = -1, n = 0, same = 0, sure = 0, its = -1;
  for (k = 0; k < LAYERS; k++) {
    if (!s_layer[k].at || (((x + s_layer[k].x) & 15) && ((x + s_layer[k].before) & 15))) continue;
    same |= s_whose[h].art == art && s_whose[h].layer == k;
    one = k; n++;
  }
  if (n > 1) for (k = 0; k < LAYERS; k++) if (s_layer[k].at && on_map(k, x, t, art >> 16)) { its = k; sure++; }
  if (sure == 1) { s_whose[h].art = art; s_whose[h].layer = its; return its; }     /* (two layers that move together: remembered for when its map is gone) */
  if (n == 1) { s_whose[h].art = art; s_whose[h].layer = one; return one; }
  return n > 1 && same ? s_whose[h].layer : -1;
}
/* The stage's list: lines of (kind, length) and their numbers. A line "until the player has walked X" (0, 2) comes 56 dots earlier
   here. But where a new part begins, with a halt of its own (0, 6), art is exchanged: that must stay at its old place, or the last
   part would lose its art while it is still in the old picture. So 56 is put on top there, once. */
static struct { uint32_t at, now; } s_line;    /* the line that has it already */
static void part_line(uint32_t things, uint32_t runs)
{
  int i, k;
  for (i = 0; i < 24; i++) {
    const uint32_t at = LE32TOH(*word(things + i * 332 + 204));
    if (LE32TOH(*word(things + i * 332)) != runs || at >> 21 != 0x80000000u >> 21 || (at & 0x1fffff) > 0x1fff00) continue;
    uint16_t *l = (uint16_t *)(psxRegs.ptrs.psxM + (at & 0x1ffffe)), *q = l + 3;
    if (LE16TOH(l[0]) != 0x0200 || (s_line.at == at && s_line.now == LE16TOH(l[1]))) continue;
    for (k = 0; k < 12 && q < l + 100; k++, q += (LE16TOH(q[0]) >> 8) + 1) {
      if (LE16TOH(q[0]) == 0x0600) { s_line.at = at; s_line.now = LE16TOH(l[1]) + M + 3; l[1] = HTOLE16(s_line.now); break; }
      if ((LE16TOH(q[0]) & 255) < 7) break;
    }
  }
}
/* Where the picture halts, the stage often waits until no enemy is left. One that stands still just left of the old picture was gone there;
   here it is still seen, and the stage would wait for it for ever (the well with the rockets in mission 4). After a second and a half it does
   not count any more, but goes on living. (group 0 to 7: enemies the stage waits for; 255: not counted) */
static void left_behind(uint32_t things, uint32_t halt, uint32_t walked_at)
{
  static struct { uint32_t x; int since; } s_still[100];
  const int stands = LE32TOH(*word(halt)) >> 16 == LE32TOH(*word(walked_at)) >> 16;
  int i;
  for (i = 0; i < 100; i++) {
    const uint32_t at = things + i * 332, x = LE32TOH(*word(at + 120));
    const int seen_at = (int32_t)LE32TOH(*word(at + 140)) >> 16;
    uint8_t *group = (uint8_t *)word(at + 196) + 3;
    if (!stands || LE32TOH(*word(at)) == 0x80014be4 || *group > 7 || seen_at >= -8 || seen_at < -112 || x != s_still[i].x) { s_still[i].x = x; s_still[i].since = 0; continue; }
    if (++s_still[i].since == 90) *group = 255;
  }
}
void ag_wide_frame(void)
{
  int g, i, found = 0;
  for (g = 0; g < (int)(sizeof(s_games) / sizeof(s_games[0])); g++) {
    const Patch *p = s_games[g].patches;
    int n = s_games[g].n, was = 0, is = 0, whole = 1;
    for (i = 0; i < n; i++) {
      const uint32_t v = LE32TOH(*word(p[i].at));
      if (v != p[i].was && v != p[i].is) { if (p[i].at < s_games[g].part) break; whole = 0; }
    }
    if (i < n) continue;                /* (another program, or this one is not loaded yet) */
#define OUT(i) (!whole && p[i].at >= s_games[g].part)       /* (from "part" on: a piece of the program that some missions do without) */
    for (i = 0; i < n; i++) if (OUT(i)) { was++; is++; } else { const uint32_t v = LE32TOH(*word(p[i].at)); was += v == p[i].was; is += v == p[i].is; }
    if (ag_wide_on ? is < n : was < n) {
      for (i = 0; i < n; i++) if (!OUT(i)) *word(p[i].at) = HTOLE32(ag_wide_on ? p[i].is : p[i].was);
      psxCpu->Clear(0, 0x200000 / 4);   /* (all of it: a translated piece is known by its first word only, and a changed word is mostly in the middle of one) */
    }
    /* places in a stage's map that its makers marked as not used: they lie outside the old picture */
    for (i = 0; i < (int)(sizeof(s_marks) / sizeof(s_marks[0])); i++)
      if (LE32TOH(*word(s_marks[i].by)) == s_marks[i].with && LE32TOH(*word(s_marks[i].at)) == (ag_wide_on ? s_marks[i].was : s_marks[i].is)) *word(s_marks[i].at) = HTOLE32(ag_wide_on ? s_marks[i].is : s_marks[i].was);
    if (own_program(s_games[g].walked, s_games[g].own_from, s_games[g].own_to, ag_wide_on) + lines(s_games[g].own_from, s_games[g].own_to, ag_wide_on)) psxCpu->Clear(0, 0x200000 / 4);
    walk_area(s_games[g].area, ag_wide_on);
    for (i = 0; i < 2; i++) {           /* (the two players' things: 6 and 7. Not one who is not there, or waits to come in) */
      const uint32_t at = s_games[g].things + (6 + i) * 332, its = LE32TOH(*word(at));
      const int x = (int32_t)LE32TOH(*word(at + 140)) >> 16;
      s_player_at[i] = its >= 0x80030000 && its < 0x80038000 && its != 0x80037d88 ? x : NOBODY;
    }
    s_whale = LE32TOH(*word(s_games[g].walked_at)) >> 16 == 2352 && *(const uint8_t *)word(0xedb30) == 5;
    s_framed = 0;                       /* (mission 1: the armoured lorry, as long as it is there) */
    if (LE32TOH(*word(s_games[g].walked_at)) >> 16 == 3376 && *(const uint8_t *)word(0xedb30) == 0)
      for (i = 0; i < 100; i++) { const uint32_t its = LE32TOH(*word(s_games[g].things + i * 332)); if (its >= 0x80124784 && its < 0x80125500) s_framed = -M; }
    if (!ag_wide_on) path_back(s_games[g].path);
    if (ag_wide_on) {
      int k;
      i = LE32TOH(*word(s_games[g].walked_at)) >> 16;
      if (i < s_walked - 64) { memset(s_kept, 0, sizeof(s_kept)); for (k = 0; k < LAYERS; k++) s_lost[k] = NEVER; }     /* (another stage) */
      s_walked = i;
      path(s_games[g].path, s_games[g].halt);
      s_end = part_end(s_games[g].layers, s_games[g].front, s_games[g].halt, s_games[g].walked_at);
      layers_now(s_games[g].layers, s_games[g].front);
      part_line(s_games[g].things, s_games[g].list);
      left_behind(s_games[g].things, s_games[g].halt, s_games[g].walked_at);
      s_when++;
    }
    for (i = 0; ag_wide_on && i < 2; i++) {
      uint32_t at = s_games[g].room[i].from;
      if (*word(at + 4) == HTOLE32(0x7d808080)) continue;
      for (; at < s_games[g].room[i].to; at += 16) { *word(at) = HTOLE32(0x03000000); *word(at + 4) = HTOLE32(0x7d808080); *word(at + 8) = *word(at + 12) = 0; }
    }
    if (ag_wide_on) {                   /* how far out things live at the left; where newcomers begin at the right, at the left */
      uint32_t *to = word(s_games[g].limits);
      to[0] = HTOLE32(M + 3 - s_shown); to[1] = HTOLE32(M + 3 + s_shown); to[2] = HTOLE32((uint32_t)-(M + 3 - s_shown));
    }
    found = ag_wide_on;
    if (!ag_wide_known) ag_wide_known = 1;
  }
  if (found && !ag_wide_active) { memset(s_side, 0, sizeof(s_side)); memset(s_mark, 0, sizeof(s_mark)); s_unknown = 1; gpu.state.fb_dirty_display_area = 1; }
  if (found != ag_wide_active) gpu.state.dims_changed = 1;
  ag_wide_active = found;
}

/* ---- drawing at the sides ---- */
typedef struct { int x0, y0, x1, y1, slot, ox, oy; uint32_t tp, tw; const uint16_t *vram; int end, away, since, layer, high, piece; } At;   /* the area, and how it is drawn there */
typedef struct { int x, y, u, v, r, g, b; } Point;

static int flies(const uint16_t *vram, int clut, int x)      /* 1: a piece of it, 2: one that is not to be seen */
{
  int i;
  for (i = 0; i < (int)(sizeof(s_flies) / sizeof(s_flies[0])); i++) {
    const uint16_t *c = vram + s_flies[i].from * 1024 + s_flies[i].x * 16;
    if ((clut & 63) != s_flies[i].x || clut >> 6 < s_flies[i].from || clut >> 6 > s_flies[i].to || LE32TOH(*word(s_flies[i].by)) != s_flies[i].with) continue;
    if (x >= 304 && LE16TOH(c[1]) == s_flies[i].a && LE16TOH(c[2]) == s_flies[i].b && LE16TOH(c[3]) == s_flies[i].c) return 2;
    return x < 16 && (int32_t)LE32TOH(*word(s_flies[i].at)) >> 16 == s_flies[i].gone ? 2 : 1;
  }
  return 0;
}
static void setup(At *a, const uint32_t *ex)
{
  a->x0 = ex[3] & 0x3ff; a->y0 = ex[3] >> 10 & 0x1ff; a->x1 = ex[4] & 0x3ff; a->y1 = ex[4] >> 10 & 0x1ff;
  a->ox = (int32_t)(ex[5] << 21) >> 21; a->oy = (int32_t)(ex[5] << 10) >> 21;
  a->tp = ex[1]; a->tw = ex[2];
  a->slot = a->y0 >= H;
  a->y0 -= a->slot * H; a->y1 -= a->slot * H;
  if (a->y1 > H - 1) a->y1 = H - 1;
  /* (only what is drawn into the picture's full width goes on at its sides, not a window in it or a texture) */
  if (a->x0 > 16 || a->x1 < 303 || a->x1 > 319 || a->y0 > a->y1) a->slot = -1;
  else { s_from[a->slot] = a->x0; s_to[a->slot] = a->x1; }
}
/* a word of the art: as it was, for a piece of the stage that had left the old picture when something else came there (end: where the
   piece ends in the stage). Art that changes all the time is water or the like: that goes on. */
/* (on a tower the view goes to and fro and up: only what stood at that place then, at the left of the old picture and at a height that was shown) */
static int was_there(const At *a, int b)
{
  const int k = a->layer, y = k < 0 ? 0 : a->high - (s_layer[k].y - s_kept[b].y[k]);
  return !s_tower || (k >= 0 && s_kept[b].x[k] != -32768 && a->end > s_kept[b].x[k] - S && y > -16 && y < H);
}
static inline int art(const At *a, int x, int y)
{
  const int b = BLOCK(x, y), old = a->since ? s_kept[b].saved > a->since && s_kept[b].often < 3 : a->end && s_kept[b].walked > 16 && (a->layer < 0 || s_kept[b].x[a->layer] == -32768 ? a->away <= s_kept[b].walked + 4 : a->end <= s_kept[b].x[a->layer] + 32) && s_kept[b].often < 3 && was_there(a, b);
  return LE16TOH((old ? s_old : a->vram)[y * 1024 + x]);
}
/* A thing that stands still in the stage (a sign, sand bags) can lose its art in the same way once it has left the old picture. It
   had the art that was there when it was first seen: since when, for a piece of art u, v that is drawn at the column x? 0: only now. */
static int since(const At *a, int x, int right, uint32_t t, int size)
{
  const uint32_t more = (a->tp & 0x1ff) | (uint32_t)size << 9;
  const int place = s_walked + x;
  int i, to = 0;
  const uint32_t h = (t * 2654435761u ^ more * 40503u) >> 7 & 1023;
  for (i = 0; i < 4; i++) {
    if (seen[h][i].t == t && seen[h][i].more == more && abs(seen[h][i].place - place) <= 8 && s_when - seen[h][i].last <= 4 && s_when >= seen[h][i].last) {
      seen[h][i].last = s_when;
      return right <= 16 ? seen[h][i].first : 0;     /* (in the old picture the game itself takes care of it) */
    }
    if (seen[h][i].last < seen[h][to].last) to = i;
  }
  seen[h][to].t = t; seen[h][to].more = more; seen[h][to].place = place; seen[h][to].first = seen[h][to].last = s_when;
  return 0;
}
void ag_wide_keep(int x, int y, int w, int h)
{
  int i, j, k;
  if (!ag_wide_active || (x < 320 && y < 2 * H)) return;
  for (j = y & ~15; j < y + h; j += 16)
    for (i = x & ~15; i < x + w; i += 16) {
      const int b = BLOCK(i, j);
      int away = s_walked - s_kept[b].walked;
      /* (on a tower the player goes to and fro while "walked" stands still: how far the stage itself has moved counts there) */
      for (k = 0; k < LAYERS; k++) if (s_layer[k].at && s_kept[b].x[k] != -32768 && abs(s_layer[k].x - s_kept[b].x[k]) > away) away = abs(s_layer[k].x - s_kept[b].x[k]);
      if (s_tower) for (k = 0; k < LAYERS; k++) if (s_layer[k].at && s_kept[b].x[k] != -32768 && abs(s_layer[k].y - s_kept[b].y[k]) > away) away = abs(s_layer[k].y - s_kept[b].y[k]);
      if (s_kept[b].when == s_when) continue;
      s_kept[b].often = s_when - s_kept[b].when < 40 ? s_kept[b].often + 1 : 0;
      s_kept[b].when = s_when;
      if (s_kept[b].walked > 16 && away >= 0 && away < S && s_kept[b].often < 3) continue;      /* (what was there before that can still be seen) */
      for (k = 0; k < 16; k++) memcpy(s_old + ((j + k) & 511) * 1024 + (i & 1023), gpu.vram + ((j + k) & 511) * 1024 + (i & 1023), 32);
      s_kept[b].walked = s_walked;
      s_kept[b].saved = s_when;
      for (k = 0; k < LAYERS; k++) { s_kept[b].x[k] = s_layer[k].at ? s_layer[k].x : -32768; s_kept[b].y[k] = s_layer[k].y; }
    }
}
/* Pieces whose art comes only when they are already seen here at the right, or is gone while they are still seen at the left: their place in
   the map and in the art, and the sum of the art that belongs there. With any other art they are not drawn. (found by play: test/late.py) */
static const struct { uint32_t cell, t, sum; } s_late[] = {
#include "ag_wide_late.h"
};
static uint32_t art_sum(const At *a, uint32_t t)
{
  const int deep = a->tp >> 7 & 3 ? 1 : 2, x = (a->tp & 15) * 64 + ((t & 255) >> deep), y = (a->tp >> 4 & 1) * 256 + (t >> 8 & 255);
  uint32_t h = 2166136261u;
  int i, j;
  for (j = 0; j < 16; j++) for (i = 0; i < 16 >> deep; i++) h = (h ^ art(a, x + i, y + j)) * 16777619u;
  return h;
}
static int is_late(const At *a, uint32_t cell, uint32_t t)
{
  int found = 0, lo = 0, hi = (int)(sizeof(s_late) / sizeof(s_late[0])) - 1;
  const uint32_t key = (t & 0xffff) | (a->tp & 31) << 16;
  if (!cell) return 0;
  while (lo < hi) { const int m = (lo + hi) / 2; if (s_late[m].cell < cell) lo = m + 1; else hi = m; }
  for (; lo < (int)(sizeof(s_late) / sizeof(s_late[0])) && s_late[lo].cell == cell; lo++) if (s_late[lo].t == key) { if (art_sum(a, t) == s_late[lo].sum) return 0; found = 1; }
  return found;   /* (it has other art than ever in the middle) */
}
static inline int texel(const At *a, int u, int v, int clut)
{
  const int bx = (a->tp & 15) * 64, by = (a->tp >> 4 & 1) * 256, mode = a->tp >> 7 & 3;
  const int mx = (a->tw & 31) * 8, my = (a->tw >> 5 & 31) * 8, wx = (a->tw >> 10 & 31) * 8, wy = (a->tw >> 15 & 31) * 8;
  int t;
  u = ((u & 255) & ~mx) | (wx & mx); v = ((v & 255) & ~my) | (wy & my);
  const int line = by + v;
  if (mode == 0) t = art(a, (bx + (u >> 2)) & 1023, line) >> (u & 3) * 4 & 15;
  else if (mode == 1) t = art(a, (bx + (u >> 1)) & 1023, line) >> (u & 1) * 8 & 255;
  else return art(a, (bx + u) & 1023, line);
  return art(a, ((clut & 63) * 16 + t) & 1023, clut >> 6 & 511);
}
static inline int top(int v) { return v > 31 ? 31 : v < 0 ? 0 : v; }
/* one dot: c its colour (15 bits, bit 15: may let through), or lit by r g b */
static inline void dot(const At *a, int x, int y, int c, int textured, int raw, int semi, int r, int g, int b)
{
  uint16_t *to = &s_side[a->slot][y][x + S];
  int cr, cg, cb;
  if (textured) {
    if (!c) return;
    cr = c & 31; cg = c >> 5 & 31; cb = c >> 10 & 31;
    if (!raw) { cr = top(cr * r >> 7); cg = top(cg * g >> 7); cb = top(cb * b >> 7); }
    semi = semi && c & 0x8000;
  } else { cr = r >> 3; cg = g >> 3; cb = b >> 3; }
  if (semi) {
    const int o = LE16TOH(*to), pr = o & 31, pg = o >> 5 & 31, pb = o >> 10 & 31;
    switch (a->tp >> 5 & 3) {
      case 0: cr = (pr + cr) >> 1; cg = (pg + cg) >> 1; cb = (pb + cb) >> 1; break;
      case 1: cr = top(pr + cr); cg = top(pg + cg); cb = top(pb + cb); break;
      case 2: cr = top(pr - cr); cg = top(pg - cg); cb = top(pb - cb); break;
      default: cr = top(pr + (cr >> 2)); cg = top(pg + (cg >> 2)); cb = top(pb + (cb >> 2));
    }
  }
  else s_mark[a->slot][y][x + S] = a->piece ? 2 + a->piece : 1;
  *to = HTOLE16(cr | cg << 5 | cb << 10);
}
static void rect(const At *a, int x, int y, int w, int h, int u, int v, int clut, uint32_t col, int cmd)
{
  int part, i, j;
  if (a->slot < 0) return;
  y -= a->slot * H;
  for (part = 0; part < 2; part++) {
    int xa = part ? a->x1 + 1 : -S, xb = part ? 319 + S : a->x0 - 1, ya = a->y0, yb = a->y1;
    if (xa < x) xa = x;
    if (xb > x + w - 1) xb = x + w - 1;
    if (ya < y) ya = y;
    if (yb > y + h - 1) yb = y + h - 1;
    if (xa > xb) continue;
    for (j = ya; j <= yb; j++)
      for (i = xa; i <= xb; i++)
        dot(a, i, j, cmd & 4 ? texel(a, u + i - x, v + j - y, clut) : 0, cmd & 4, cmd & 1, cmd & 2, col & 255, col >> 8 & 255, col >> 16 & 255);
  }
}
/* notes whose piece it is */
static void note(const At *a, int k, int x, int y, int u, int v, int clut, uint32_t col, int cmd)
{
  int i, j, c;
  const int r = col & 255, g = col >> 8 & 255, b = col >> 16 & 255;
  if (a->slot < 0) return;
  y -= a->slot * H; s_turn[k] = ++s_turns;
  for (j = y < 0 ? 0 : y; j < y + 16 && j < H; j++) for (i = x < -S ? -S : x; i < x + 16 && i < 320 + S; i++) {
    if (!(c = texel(a, u + i - x, v + j - y, clut))) continue;
    if (!(cmd & 1)) c = top((c & 31) * r >> 7) | top((c >> 5 & 31) * g >> 7) << 5 | top((c >> 10 & 31) * b >> 7) << 10;
    s_of[a->slot][j][i + S] = k + 1; s_is[a->slot][j][i + S] = c & 0x7fff;
  }
}
/* a piece of the stage once more, as its mirror image, at the column x. over: 0 only where nothing is,
   1 also over what is there, 2 also over the layers behind */
static void mirror(const At *a, int x, int y, int u, int v, int clut, uint32_t col, int cmd, int over)
{
  int i, j;
  if (a->slot < 0) return;
  y -= a->slot * H;
  for (j = y < a->y0 ? a->y0 : y; j <= a->y1 && j < y + 16; j++)
    for (i = x < -S ? -S : x; i < x + 16 && i < 320 + S; i++) {
      uint8_t *m = &s_mark[a->slot][j][i + S];
      int c;
      if ((i >= a->x0 && i <= a->x1) || (*m && *m != 2 && !over) || (over == 2 && *m == 4) || !(c = texel(a, u + 15 - (i - x), v + j - y, clut))) continue;
      dot(a, i, j, c, 1, cmd & 2, cmd & 1, col & 255, col >> 8 & 255, col >> 16 & 255);
      if (!over) *m = 2;
    }
}
/* mission 6, the whale: such mirror images of the water, kept until the wall is drawn (it comes in any order), then put over it */
static struct { At a; int x, y, cmd; uint32_t t, col; } s_wet[24];
static int s_wets, s_wet_when;
static void wet(const At *a, int x, int y, uint32_t t, uint32_t col, int cmd)
{
  if (s_wet_when != s_when) { s_wets = 0; s_wet_when = s_when; }
  if (s_wets == 24) return;
  s_wet[s_wets].a = *a; s_wet[s_wets].a.end = 0; s_wet[s_wets].x = x; s_wet[s_wets].y = y; s_wet[s_wets].t = t; s_wet[s_wets].col = col; s_wet[s_wets++].cmd = cmd;
}
static void wet_now(void)
{
  int i;
  for (i = 0; s_wet_when == s_when && i < s_wets; i++) {
    const uint32_t t = s_wet[i].t;
    mirror(&s_wet[i].a, s_wet[i].x, s_wet[i].y, t & 255, t >> 8 & 255, t >> 16, s_wet[i].col, s_wet[i].cmd, 1);
  }
  s_wets = 0;
}
/* A piece at the right whose art has not come yet: until then the stage goes on there as the mirror image of what is beside it. cell: as from
   on_map() just now; place: its place in the stage */
static void instead(const At *a, int k, int x, int y, int place, uint32_t cell, uint32_t t, uint32_t col, int cmd)
{
  static struct { int when, first, last; } s[LAYERS];         /* where such pieces began in this picture and in the last one */
  uint32_t its;
  if (s[k].when != s_when) { s[k].last = s_when - s[k].when <= 4 ? s[k].first : place; s[k].first = place; s[k].when = s_when; }
  if (place < s[k].first) s[k].first = place;
  const int first = place < s[k].last ? place : s[k].last;
  const uint32_t from = piece_at(k, 2 * first - 16 - place, s_found.row, &its);
  if (!from) return;
  const uint32_t n = LE32TOH(*word(from & ~3u)) >> (from & 2) * 8 & 0xffff, now = LE32TOH(*word(cell & ~3u)) >> (cell & 2) * 8 & 0xffff;
  if (!n) return;
  const uint32_t u = LE32TOH(*word(its + n * 8)), clut = (u >> 16) + (t >> 16) - (LE32TOH(*word(s_found.its + now * 8)) >> 16);     /* (as light or dark as this one) */
  At b = *a;
  b.tp = (a->tp & ~0x1ffu) | (LE32TOH(*word(its + n * 8 + 4)) >> 16 & 0x1ff);
  b.end = 0;
  if (is_late(&b, from, u)) return;
  mirror(&b, x, y, u & 255, u >> 8 & 255, clut & 0xffff, col, cmd, 1);
}
static int before(int dx, int dy) { return dy < 0 || (dy == 0 && dx > 0); }   /* (a dot on this edge does not belong to it: right and lower edges) */
static void triangle(const At *a, const Point *p, const Point *q, const Point *s, int clut, int cmd)
{
  int part, x, y;
  int64_t d = (int64_t)(q->x - p->x) * (s->y - p->y) - (int64_t)(s->x - p->x) * (q->y - p->y);
  int xl = p->x, xr = p->x, yt = p->y, yb = p->y;
  const Point *t;
  if (a->slot < 0 || !d) return;
  if (d < 0) { t = q; q = s; s = t; d = -d; }
#define GROW(k) do { if (k->x < xl) xl = k->x; if (k->x > xr) xr = k->x; if (k->y < yt) yt = k->y; if (k->y > yb) yb = k->y; } while (0)
  GROW(q); GROW(s);
  if (xr - xl > 1023 || yb - yt > 511) return;
  {
    const int e0 = !before(s->x - q->x, s->y - q->y), e1 = !before(p->x - s->x, p->y - s->y), e2 = !before(q->x - p->x, q->y - p->y);
    const int by = a->slot * H, gouraud = cmd & 0x10;
    if (yt < a->y0 + by) yt = a->y0 + by;
    if (yb > a->y1 + by) yb = a->y1 + by;
    for (part = 0; part < 2; part++) {
      int xa = part ? a->x1 + 1 : -S, xb = part ? 319 + S : a->x0 - 1;
      if (xa < xl) xa = xl;
      if (xb > xr) xb = xr;
      for (y = yt; y <= yb; y++)
        for (x = xa; x <= xb; x++) {
          const int64_t w0 = (int64_t)(s->x - q->x) * (y - q->y) - (int64_t)(s->y - q->y) * (x - q->x);
          const int64_t w1 = (int64_t)(p->x - s->x) * (y - s->y) - (int64_t)(p->y - s->y) * (x - s->x);
          const int64_t w2 = d - w0 - w1;
          if (w0 < e0 || w1 < e1 || w2 < e2) continue;
#define MIX(f) (int)((w0 * p->f + w1 * q->f + w2 * s->f) / d)
          dot(a, x, y - by, cmd & 4 ? texel(a, MIX(u), MIX(v), clut) : 0, cmd & 4, cmd & 1, cmd & 2, gouraud ? MIX(r) : p->r, gouraud ? MIX(g) : p->g, gouraud ? MIX(b) : p->b);
        }
    }
  }
}
static inline int s11(uint32_t v) { return (int32_t)(v << 21) >> 21; }
static void line(const At *a, Point p, Point q, int cmd)
{
  int dx = q.x - p.x, dy = q.y - p.y, n = abs(dx) > abs(dy) ? abs(dx) : abs(dy), i;
  if (a->slot < 0 || abs(dx) > 1023 || abs(dy) > 511) return;
  for (i = 0; i <= n; i++) {
    const int x = p.x + (n ? dx * i / n : 0), y = p.y + (n ? dy * i / n : 0) - a->slot * H;
    if (x < -S || x > 319 + S || (x >= a->x0 && x <= a->x1) || y < a->y0 || y > a->y1) continue;
    dot(a, x, y, 0, 0, 1, cmd & 2, n ? p.r + (q.r - p.r) * i / n : p.r, n ? p.g + (q.g - p.g) * i / n : p.g, n ? p.b + (q.b - p.b) * i / n : p.b);
  }
}
static void colour(Point *p, uint32_t c) { p->r = c & 255; p->g = c >> 8 & 255; p->b = c >> 16 & 255; }

/* the sides of whole lines of the picture become one colour */
static void clear(int y, int h, int c)
{
  int i, x;
  for (i = y; i < y + h; i++)
    if (i >= 0 && i < 2 * H)
      { for (x = 0; x < W; x++) s_side[i / H][i % H][x] = HTOLE16(c); memset(s_mark[i / H][i % H], c != 0, W); memset(s_of[i / H][i % H], 0, W); }
}
void ag_wide_upload(int x, int y, int w, int h) { if (ag_wide_active && x < 32 && x + w >= 288 && y < 2 * H) clear(y, h, 0); }
void ag_wide_copy(int sx, int sy, int dx, int dy, int w, int h)
{
  int i;
  if (!ag_wide_active || dx > 16 || dx + w < 304 || dy >= 2 * H) return;
  if (sx != dx || sy + h > 2 * H || dy + h > 2 * H) { clear(dy, h, 0); return; }
  for (i = 0; i < h; i++) {
    const int k = sy < dy ? h - 1 - i : i;
    memmove(s_side[(dy + k) / H][(dy + k) % H], s_side[(sy + k) / H][(sy + k) % H], sizeof(s_side[0][0]));
    memmove(s_mark[(dy + k) / H][(dy + k) % H], s_mark[(sy + k) / H][(sy + k) % H], W);
  }
}

void ag_wide_list(const uint32_t *list, int n, const uint32_t *ex_before, const uint16_t *vram)
{
  uint32_t ex[8];
  At a;
  int pos, len, i;
  if (!ag_wide_active) return;
  memcpy(ex, ex_before, sizeof(ex));
  a.vram = vram; a.end = a.since = a.piece = 0;
  setup(&a, ex);
  for (pos = 0; pos < n; pos += len) {
    const uint32_t *l = list + pos, c0 = LE32TOH(l[0]);
    const int cmd = c0 >> 24;
    len = 1 + cmd_lengths[cmd];
    if (pos + len > n) break;
    if (cmd == 2) {
      const uint32_t at = LE32TOH(l[1]), size = LE32TOH(l[2]);
      if ((at & 0x3f0) == 0 && ((((size & 0x3ff) + 15) & ~15)) >= 304) clear(at >> 16 & 511, size >> 16 & 511, (c0 >> 3 & 31) | (c0 >> 11 & 31) << 5 | (c0 >> 19 & 31) << 10);
    } else if (cmd >= 0x20 && cmd < 0x40) {
      Point p[4];
      const int points = cmd & 8 ? 4 : 3;
      int k = 0, clut = 0;
      for (i = 0; i < points; i++) {
        if (i == 0 || cmd & 0x10) colour(&p[i], LE32TOH(l[k++])); else { p[i].r = p[0].r; p[i].g = p[0].g; p[i].b = p[0].b; }
        const uint32_t xy = LE32TOH(l[k++]);
        p[i].x = s11(xy) + a.ox; p[i].y = s11(xy >> 16) + a.oy; p[i].u = p[i].v = 0;
        if (cmd & 4) {
          const uint32_t t = LE32TOH(l[k++]);
          p[i].u = t & 255; p[i].v = t >> 8 & 255;
          if (i == 0) clut = t >> 16;
          if (i == 1) { ex[1] = (ex[1] & ~0x1ff) | (t >> 16 & 0x1ff); a.tp = ex[1]; }
        }
      }
      /* a plain area over the whole width (a fade, the darker picture of a pause) goes over the sides as well */
      if (points == 4 && !(cmd & 4) && a.slot >= 0) {
        int lefts = 0, rights = 0;
        for (i = 0; i < 4; i++) { lefts += p[i].x <= a.x0; rights += p[i].x >= a.x1; }
        if (lefts == 2 && rights == 2) for (i = 0; i < 4; i++) p[i].x = p[i].x <= a.x0 ? -S : 320 + S;
      }
      if (cmd & 4 && a.slot >= 0) {
        int left = p[0].x, right = left;
        for (i = 1; i < points; i++) { if (p[i].x < left) left = p[i].x; if (p[i].x > right) right = p[i].x; }
        a.since = since(&a, left, right, (uint32_t)clut << 16 | p[0].v << 8 | p[0].u, right - left);
      }
      triangle(&a, &p[0], &p[1], &p[2], clut, cmd);
      if (points == 4) triangle(&a, &p[1], &p[3], &p[2], clut, cmd);
      a.since = 0;
    } else if (cmd >= 0x40 && cmd < 0x60) {
      Point p, q;
      const int step = cmd & 0x10 ? 2 : 1;
      int k = 2;
      colour(&p, c0); p.x = s11(LE32TOH(l[1])) + a.ox; p.y = s11(LE32TOH(l[1]) >> 16) + a.oy;
      for (;;) {
        if (cmd & 8 && (pos + k >= n || (LE32TOH(l[k]) & 0xf000f000) == 0x50005000)) { len = k + 1; break; }
        if (pos + k + step > n) return;
        q = p;
        if (step == 2) colour(&q, LE32TOH(l[k]));
        q.x = s11(LE32TOH(l[k + step - 1])) + a.ox; q.y = s11(LE32TOH(l[k + step - 1]) >> 16) + a.oy;
        line(&a, p, q, cmd);
        p = q; k += step;
        if (!(cmd & 8)) { len = k; break; }
      }
    } else if (cmd >= 0x60 && cmd < 0x80) {
      const uint32_t xy = LE32TOH(l[1]), t = cmd & 4 ? LE32TOH(l[2]) : 0;
      const int kind = cmd >> 3 & 3;
      int w = kind == 1 ? 1 : kind == 2 ? 8 : 16, h = w;
      if (!kind) { const uint32_t size = LE32TOH(l[cmd & 4 ? 3 : 2]); w = size & 0x3ff; h = size >> 16 & 0x1ff; }
      int x = s11(s11(xy) + a.ox);
      if (!(cmd & 4) && a.slot >= 0 && h >= 224) {   /* (the same; also when the dark comes in as upright bars: a side is as dark as the old picture's outermost column) */
        int right = x + w;
        if (right <= a.x0 || x > a.x1) continue;
        if (x <= a.x0) x = -S;
        if (right > a.x1) right = 320 + S;
        w = right - x;
      } else if (!(cmd & 4) && a.slot >= 0 && x <= a.x0 && x + w > a.x1) { x = -S; w = W; }
      if (s_wets && cmd != 0x7d) wet_now();
      const int boss = cmd == 0x7d ? flies(a.vram, t >> 16, x) : 0;
      if (boss == 2) continue;
      if (boss) a.piece = 3;
      if (cmd == 0x7d && !boss && a.slot >= 0 && x > -S - 16 && x < 320 + S) {   /* a piece of the stage */
        const int row = (s11(s11(xy >> 16) + a.oy) - a.slot * H + 8) >> 4;
        if (row >= 0 && row < 15) {
          if (x < s_first[a.slot][row]) s_first[a.slot][row] = x;
          if (x + 16 > s_last[a.slot][row]) s_last[a.slot][row] = x + 16;
        }
        if (x < 0) { a.layer = whose(x, a.tp << 16 | t >> 16, t); a.away = s_walked + x + 16; a.end = a.layer < 0 ? a.away : s_layer[a.layer].x + x + 16; a.high = s11(s11(xy >> 16) + a.oy) - a.slot * H; }
        const int py = s11(s11(xy >> 16) + a.oy), k = x < 0 ? a.layer : x <= M + 16 || x >= 304 - M - 16 ? whose(x, a.tp << 16 | t >> 16, t) : -1;
        a.piece = !s_stage ? 0 : k >= 0 && k == s_foremost ? 2 : 1;
        if (s_wets && k != 1 && k >= 0) wet_now();
        if (k >= 0 && (x < 0 || x > 304)) {
          const uint32_t cell = on_map(k, x, t, a.tp);
          if (is_late(&a, cell, t)) {
            if (x > 304) instead(&a, k, x, py, x + ((x + s_layer[k].before) & 15 ? s_layer[k].x : s_layer[k].before), cell, t, c0, cmd);
            a.end = a.piece = 0; continue;
          }
        }
        /* mission 6, the whale: the water is painted on the wall and begins at the old picture's edge. It goes on to the left, mirrored */
        if (s_whale && k == 1 && x >= 0 && x < M && t >> 16 == 0x7c3c) {
          const uint32_t cell = on_map(k, x, t, a.tp);
          if (cell >= 0x142710 && cell < 0x1427b0) wet(&a, -x - 16, py, t, c0, cmd);
        }
        if (k >= 0 && s_tower && s_climbs && k == s_foremost) {     /* (its next part is not there yet: ledges go on to the picture's edge) */
          const int end = s_end + s_layer[k].x - ((x + s_layer[k].before) & 15 ? s_layer[k].x : s_layer[k].before);
          if (x + 16 <= end && x >= end - 2 * M) mirror(&a, 2 * end - x - 16, py, t & 255, t >> 8 & 255, t >> 16, c0, cmd, 2);
        }
        if (k >= 0 && !s_tower && s_stage) {
          const int lx = (x + s_layer[k].before) & 15 ? s_layer[k].x : s_layer[k].before, at = x + lx;     /* (its place in the stage) */
          const int lost = s_lost[k] > s_has[k].from, first = lost ? s_lost[k] : s_has[k].from, end = s_has[k].to;
          if (first - lx > -M - 24 && first - lx <= 16 && at >= first && at < first + 2 * M) {
            At b = a;
            b.end = 0;
            mirror(&b, 2 * first - at - 16 - lx, py, t & 255, t >> 8 & 255, t >> 16, c0, cmd, lost);
          }
          if (end - lx >= 304 && end - lx < 320 + M + 24 && at < end && at >= end - 2 * M) mirror(&a, 2 * end - at - 16 - lx, py, t & 255, t >> 8 & 255, t >> 16, c0, cmd, 0);
          if (at >= end && s_has[k].cut) { a.piece = 0; continue; }
          if (k == s_foremost && s_scene > -1023 && s_scene + M - s_shown <= HIDDEN && at < s_scene + s_layer[k].x) { a.end = a.piece = 0; continue; }     /* (see ag_wide_picture) */
          if (lost && at < s_lost[k]) { a.end = a.piece = 0; continue; }
        }
        if (k >= 0) note(&a, k, x, py, t & 255, t >> 8 & 255, t >> 16, c0, cmd);
      } else if (cmd & 4 && !boss && a.slot >= 0) a.since = since(&a, x, x + w, t, w);
      rect(&a, x, s11(s11(xy >> 16) + a.oy), w, h, t & 255, t >> 8 & 255, t >> 16, c0, cmd);
      a.end = a.since = a.piece = 0;
    } else if (cmd >= 0xe1 && cmd <= 0xe6) {
      ex[cmd & 7] = c0;
      setup(&a, ex);
    }
  }
}

/* ---- a saved game ---- */
/* The art that the game has thrown away is not in its saved game: it goes behind that. So do the changed numbers of the program, each
   with what was there before: a later version with other numbers can put them back first. */
#define MOST 512                        /* (numbers) */
static struct { void *what; unsigned size; } const s_state[] = { { s_old, sizeof(s_old) }, { s_kept, sizeof(s_kept) }, { s_layer, sizeof(s_layer) }, { &s_line, sizeof(s_line) }, { &s_twice, sizeof(s_twice) }, { s_whose, sizeof(s_whose) }, { seen, sizeof(seen) },
  { &s_walked, sizeof(s_walked) }, { &s_when, sizeof(s_when) }, { &s_shown, sizeof(s_shown) }, { s_aside, sizeof(s_aside) }, { s_lost, sizeof(s_lost) } };
#define PARTS (sizeof(s_state) / sizeof(s_state[0]))
typedef struct { char mark[4]; uint32_t size, numbers; Patch number[MOST]; } Head;
unsigned ag_wide_state_size(void)
{
  unsigned i, size = sizeof(Head);
  for (i = 0; i < PARTS; i++) size += s_state[i].size;
  return ag_wide_active ? size : 0;
}
void ag_wide_save(void *to)
{
  Head *h = to;
  uint8_t *p = (uint8_t *)(h + 1);
  unsigned i;
  int g, k;
  memset(h, 0, sizeof(*h));
  memcpy(h->mark, "AGW1", 4);
  h->size = ag_wide_state_size();
  for (g = 0; g < (int)(sizeof(s_games) / sizeof(s_games[0])); g++)
    for (k = 0; k < s_games[g].n && h->numbers < MOST; k++) {
      const Patch *q = &s_games[g].patches[k];
      if (LE32TOH(*word(q->at)) == q->is) h->number[h->numbers++] = *q;
    }
  for (i = 0; i < PARTS; i++) { memcpy(p, s_state[i].what, s_state[i].size); p += s_state[i].size; }
}
/* after the game's own memory is back; size: how much there is behind it (0: a game saved without this) */
void ag_wide_load(const void *from, unsigned size)
{
  const Head *h = from;
  const uint8_t *p = (const uint8_t *)(h + 1);
  unsigned i, whole = sizeof(Head);
  for (i = 0; i < PARTS; i++) whole += s_state[i].size;
  if (!ag_wide_on && size < sizeof(Head)) return;
  s_end = 1023; s_begin = s_start = s_scene = -1023; s_panned = s_climbs = 0;
  if (size >= sizeof(Head) && !memcmp(h->mark, "AGW1", 4) && h->numbers <= MOST) {
    for (i = 0; i < h->numbers; i++)
      if (h->number[i].at < 0x200000 && LE32TOH(*word(h->number[i].at)) == h->number[i].is) *word(h->number[i].at) = HTOLE32(h->number[i].was);
    psxCpu->Clear(0, 0x200000 / 4);
    if (h->size == whole && size >= whole) {
      for (i = 0; i < PARTS; i++) { memcpy(s_state[i].what, p, s_state[i].size); p += s_state[i].size; }
      s_unknown = 0;
      return;
    }
  }
  s_unknown = 1;
}

/* ---- the picture ---- */
int ag_wide_shown(const struct psx_gpu *g) { return ag_wide_active && g->screen.hres > 300 && g->screen.hres <= 320 && g->screen.vres <= 256; }
/* is the column x black, in these rows of 16 lines? */
static uint8_t s_known[256][2 * HIDDEN];
static int nothing(int slot, int x, int row, int rows)
{
  int y;
  for (y = row * 16; y < (row + rows) * 16; y++) if (s_side[slot][y][x + S] && s_mark[slot][y][x + S] != 2) return 0;
  return 1;
}
/* where a stage begins or ends inside the shown part, the picture moves aside until its end is at the edge. Its layers may end at
   places of their own: an end is one if it is at least three rows high and black beyond. */
/* (a layer behind can begin or end there too, seen between things in front: a straight edge of 40 lines or more, all black beyond) */
static int edge(int slot, int x, int dir)
{
  int y, n = 0, there = 0, i;
  for (y = 16; y < 224; y++) {
    const uint16_t *p = s_side[slot][y] + S;
    const uint8_t *m = s_mark[slot][y] + S;
    for (i = x + dir; i >= -M - 1 && i <= 320 + M && (!(p[i] & 0x7fff) || m[i] == 2); i += dir) ;
    if (i >= -M - 1 && i <= 320 + M) { n = there = 0; continue; }
    n++; there += (p[x] & 0x7fff) != 0 && m[x] != 2;
    if (n >= 40 && there * 4 >= n * 3) return 1;
  }
  return 0;
}
/* The view never glides away from a player who stands at its edge: it waits until they come along. */
static int players_in(int by)
{
  int i;
  for (i = 0; i < 2; i++) {
    const int x = s_player_at[i];
    if (x == NOBODY || x < s_shown - M || x > 319 + M + s_shown) continue;
    if (by > s_shown && x - 20 + M < by) by = x - 20 + M > s_shown ? x - 20 + M : s_shown;
    if (by < s_shown && x - 299 - M > by) by = x - 299 - M < s_shown ? x - 299 - M : s_shown;
  }
  return by;
}
static int aside(int slot)
{
  int *f = s_first[slot], *e = s_last[slot], first = 1023, last = -1023, l = 0, r = 0, i, by;
  if (!s_stage) return s_aside[slot] = 0;              /* (a title, a loading picture: in the middle again) */
  for (i = 0; i < 15; i++) { if (f[i] < first) first = f[i]; if (e[i] > last) last = e[i]; }
  if (first < last) {
    for (i = 1; i < 14; i++) {
      if (f[i] == f[i - 1] && f[i] == f[i + 1] && f[i] <= s_from[slot] && f[i] + M > l && nothing(slot, f[i] - 1, i - 1, 3)) l = f[i] + M;
      if (e[i] == e[i - 1] && e[i] == e[i + 1] && e[i] > s_to[slot] && 320 + M - e[i] > r && nothing(slot, e[i], i - 1, 3)) r = 320 + M - e[i];
    }
    for (i = -1; i > -M && i + M > l; i--) if (edge(slot, i, -1)) { l = i + M; break; }
    for (i = 320; i < 320 + M - 1 && 319 + M - i > r; i++) if (edge(slot, i, 1)) { r = 319 + M - i; break; }
    if (s_start + M > l) l = s_start + M;
    if (320 + M - s_end > r) r = 320 + M - s_end;
    /* (on a tower a scrap of a ledge can lie far out at the left with nothing above it: only as far as 11 of the 15 rows go) */
    if (s_climbs) for (; first < 0; first++) { int n = 0; for (i = 0; i < 15; i++) n += f[i] <= first; if (n >= 11) break; }
    if (first < s_begin) first = s_begin;
    first = -(first + M); last -= 320 + M;     /* (how much there is beyond the shown part) */
    by = l > 0 && last > 0 ? (l < last ? l : last) : r > 0 && first > 0 ? -(r < first ? r : first) : 0;
    /* (as far as the old picture's own edge: this game leaves 8 columns black there) */
    l = M + (s_from[slot] < 16 ? s_from[slot] : 16); r = M + (s_to[slot] > 303 && s_to[slot] < 320 ? 319 - s_to[slot] : 0);
    by = by > l ? l : by < -r ? -r : by;
    /* (back again no faster than 2 dots for each picture: a part that is ready at once would make it jump) */
    if (s_walked > 16) {                /* (where a stage begins it stands right at once) */
      if (s_shown > 0 && by < s_shown - 2) by = s_shown - 2;
      if (s_shown < 0 && by > s_shown + 2) by = s_shown + 2;
    }
    /* (nor further aside in one jump, but where a stage begins) */
    if (s_walked > 16) { if (by > s_shown + 8 && by > 0) by = s_shown + 8; if (by < s_shown - 8 && by < 0) by = s_shown - 8; }
    if (s_panned) by = s_scene + M - 13;
    else if (s_framed && first >= -s_framed && by > s_framed) by = s_shown - 1 < by ? s_shown - 1 > s_framed ? s_shown - 1 : s_framed : by;      /* (a boss that comes up to the old picture's right edge) */
    if (s_walked > 16 && !s_framed && !s_panned) by = players_in(by);
    s_aside[slot] = by;
    for (i = 0; i < 15; i++) { f[i] = 1023; e[i] = -1023; }
  }
  return s_aside[slot];
}
/* A picture without a stage (a title, a menu, one while it loads) is as wide as the old screen. What goes on beside it:
   - an even ground (all lines, for some dots from the end): each line, to and fro in those dots
   - anything else, and a painting with black around it, smaller than the screen: a soft dark image of what is at its edge, on all its sides */
static int uneven(const uint16_t *p, int n, int dir)
{
  int i, c, k;
  for (c = 0; c < 15; c += 5) {
    int sum[4] = { 0 };                 /* (dots in a pattern of two shades are even too: four together have the same light) */
    for (i = 0; i < n; i++) {
      const int by = (p[i * dir] >> c & 31) - (p[0] >> c & 31);
      if (by > 3 || by < -3) return 1;
      sum[i * 4 / n] += by;
    }
    for (k = 1; k < 4; k++) if (sum[k] - sum[0] > n / 4 || sum[0] - sum[k] > n / 4) return 1;
  }
  return 0;
}
/* where the painting is: x0, y0, x1, y1 (the last ones in it), or 0 */
static int painting(uint16_t (*out)[1024], int rows, int *r)
{
  int x, y, n;
#define LIT(x, y) ((out[y][x] & 0x739c) != 0)      /* (4 of 31 or more: a plan in very dark lines is no painting) */
  r[0] = M; r[2] = M + 319; r[1] = CUT; r[3] = rows - CUT - 1;
  for (; r[0] < M + 40; r[0]++) { for (n = 0, y = CUT; y < rows - CUT; y++) n += LIT(r[0], y); if (n * 2 > rows) break; }
  for (; r[2] > M + 279; r[2]--) { for (n = 0, y = CUT; y < rows - CUT; y++) n += LIT(r[2], y); if (n * 2 > rows) break; }
  for (; r[1] < CUT + 24; r[1]++) { for (n = 0, x = r[0]; x <= r[2]; x++) n += LIT(x, r[1]); if (n * 4 > 240 * 3) break; }
  for (; r[3] > rows - CUT - 25; r[3]--) { for (n = 0, x = r[0]; x <= r[2]; x++) n += LIT(x, r[3]); if (n * 4 > 240 * 3) break; }
#undef LIT
  return r[0] < M + 40 && r[2] > M + 279 && r[1] < CUT + 24 && r[3] > rows - CUT - 25 && r[0] > M + 2 && r[2] < M + 317;
}
/* to and fro in the last 24 dots: a whole face would be seen as one */
static inline int back_at(int v, int from, int to)
{
  const int d = v < from ? from - 1 - v : v > to ? v - to - 1 : -1, e = d % 48, in = e < 24 ? e : 47 - e;
  return d < 0 ? v : v < from ? from + in : to - in;
}
static void backdrop(uint16_t (*out)[1024], int rows, const int *r)
{
  enum { B = 8, GW = 56, GH = 32 };
  static uint16_t mean[GH + 2][GW + 2][3];
  const int gw = (320 + 2 * M + B - 1) / B, gh = (rows - 2 * CUT + B - 1) / B;
  int gx, gy, i, j, c, x, y;
  for (gy = 0; gy < gh && gy < GH; gy++) for (gx = 0; gx < gw && gx < GW; gx++) {
    int sum[3] = { 0 }, n = 0;
    if (gx * B >= r[0] + 2 * B && gx * B < r[2] - 3 * B && gy * B + CUT >= r[1] + 2 * B && gy * B + CUT < r[3] - 3 * B) continue;       /* (never seen) */
    for (j = -B; j < 2 * B; j += 2) for (i = -B; i < 2 * B; i += 2, n++) {
      const uint16_t p = out[back_at(gy * B + j + CUT, r[1], r[3])][back_at(gx * B + i, r[0], r[2])];
      for (c = 0; c < 3; c++) sum[c] += p >> 5 * c & 31;
    }
    for (c = 0; c < 3; c++) mean[gy][gx][c] = sum[c] * 16 * 3 / (n * 4);          /* (three quarters as bright) */
  }
  for (y = CUT; y < rows - CUT; y++) for (x = 0; x < 320 + 2 * M; x++) {
    if (x == r[0] && y >= r[1] && y <= r[3]) { x = r[2]; continue; }
    {
      static const uint8_t grain[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
      int fx = x - B / 2, fy = y - CUT - B / 2, p = 0;
      if (fx < 0) fx = 0;
      if (fy < 0) fy = 0;
      gx = fx / B; gy = fy / B; fx %= B; fy %= B;
      { const int gx2 = gx + 1 < gw ? gx + 1 : gx, gy2 = gy + 1 < gh ? gy + 1 : gy;
        /* (it begins as sharp and bright as the picture and is soft 9 dots away: no line where the picture ends) */
        const int dx = x < r[0] ? r[0] - x : x > r[2] ? x - r[2] : 0, dy = y < r[1] ? r[1] - y : y > r[3] ? y - r[3] : 0, far_ = dx > dy ? dx : dy, soft = far_ < 9 ? far_ : 9;
        const uint16_t near_ = soft < 9 ? out[back_at(y, r[1], r[3])][back_at(x, r[0], r[2])] : 0;
        for (c = 0; c < 3; c++) {
          int v = (mean[gy][gx][c] * (B - fx) + mean[gy][gx2][c] * fx) * (B - fy) + (mean[gy2][gx][c] * (B - fx) + mean[gy2][gx2][c] * fx) * fy;
          v = (v / (B * B) * soft + (near_ >> 5 * c & 31) * 16 * (9 - soft)) / 9;
          p |= ((v + grain[y & 3][x & 3]) >> 4) << 5 * c;
        } }
      out[y][x] = p;
    }
  }
}
/* slot -1: not where the game shows its stages, so nothing of its own lies beside it */
static void still(int slot, int row0, int rows, uint16_t (*out)[1024])
{
  int part, y, i, r[4];
  if (painting(out, rows, r)) { backdrop(out, rows, r); return; }
  for (part = 0; part < 2; part++) {
    const int dir = part ? -1 : 1;
    int at = part ? M + 319 : M, more = 0;      /* (the old picture's last column, and the way into it) */
    int n, bad = 0;
    /* (just after a saved game was loaded, its outermost 8 columns can still be missing) */
    for (y = CUT, n = 0; y < rows - CUT; y++) {
      const uint16_t *p = out[y] + at;
      for (i = 0; i < 8 && !(p[i * dir] & 0x7fff); i++) ;
      n += i == 8 && (p[8 * dir] & 0x7fff);
    }
    if (n > (rows - 2 * CUT) * 9 / 10) { more = 8; at += 8 * dir; }
    for (n = 16; n >= 8; n /= 2) {
      for (bad = 0, y = CUT; y < rows - CUT; y++) bad += uneven(out[y] + at, n, dir);
      if (bad * 50 <= rows) break;
    }
    if (n < 8) { r[0] = M; r[1] = CUT; r[2] = M + 319; r[3] = rows - CUT - 1; backdrop(out, rows, r); return; }
    for (y = 0; y < rows; y++) {
      const uint8_t *m = slot >= 0 && y + row0 < H ? s_mark[slot][y + row0] + S - M + s_shown : 0;
      uint16_t *p = out[y] + at;
      for (i = 1; i <= M + more; i++) {
        const int d = (i - 1) % (2 * n), from = d < n ? d : 2 * n - 1 - d;
        if (!(p[-i * dir] & 0x7fff) && !(m && m[at - i * dir])) p[-i * dir] = p[from * dir];
      }
    }
  }
  /* a few black dots above or below a picture that is lit all over: it goes on there */
  for (part = 0; part < 2; part++) {
    const int at = part ? rows - CUT - 1 : CUT, dir = part ? -1 : 1;
    int lit = 0, x;
    for (x = 0; x < 320 + 2 * M; x++) lit += (out[at + 6 * dir][x] & 0x7fff) != 0;
    if (lit < 300 + 2 * M) continue;
    for (x = 0; x < 320 + 2 * M; x++) for (i = 0; i < 6 && !(out[at + i * dir][x] & 0x7fff); i++)
      if (out[at + (i + 1) * dir][x] & 0x7fff) for (; i >= 0; i--) out[at + i * dir][x] = out[at + (i + 1) * dir][x];
  }
}
/* What is still empty at the sides although there is a stage: its makers left it out, as nobody could see it. Each line goes on there as
   the mirror image of what is beside it. */
static void fill(int slot, int row0, int rows, uint16_t (*out)[1024])
{
  if (!s_stage) { still(slot, row0, rows, out); return; }
  const int wide = 320 + 2 * M, left = M - s_shown + s_from[slot], right = M - s_shown + s_to[slot];     /* (the old picture's edges) */
  int part, y, i;
  for (part = 0; part < 2; part++) {
    const int from = part ? right + 1 : 0, to = part ? wide : left;
    int drawn = 0;
    for (y = row0; y < row0 + rows && y < H; y++) for (i = from; i < to; i++) drawn += s_mark[slot][y][S - M + s_shown + i] > 2;
    if (!drawn && !part) {              /* (a stage is still there, but what is shown is something else: the combat school) */
      for (y = row0; y < row0 + rows && y < H; y++) for (i = right + 1; i < wide; i++) drawn += s_mark[slot][y][S - M + s_shown + i] != 0;
      if (!drawn) { still(slot, row0, rows, out); return; }
      drawn = 0;
    }
    if (drawn < (to - from) * rows / 10) continue;
    for (y = row0; y < row0 + rows && y < H; y++) {
      const uint8_t *m = s_mark[slot][y] + S - M + s_shown;
      uint16_t *p = out[y - row0];
      if (part) { for (i = from; i < to; i++) if (!m[i]) { const int edge = i; for (; i < to && !m[i]; i++) p[i] = p[2 * edge - 1 - i]; } }
      else for (i = to - 1; i >= 0; i--) if (!m[i]) { const int edge = i; for (; i >= 0 && !m[i]; i--) p[i] = p[2 * edge + 1 - i]; }
    }
  }
}
/* the column near the scene's beginning where a boss ends like cut off, or 0 (one with a round end just flies past) */
static int flat_end(int slot, int gap)
{
  int c, row;
  for (c = gap > 3 ? gap - 3 : 1; c <= gap + 1; c++) {
    int n = 0;
    for (row = 0; row < H; row++) { const uint8_t *m = s_mark[slot][row] + S - M + s_shown + c; n += m[0] == 5 && m[-1] != 5; }
    if (n >= 16) return c;
  }
  return 0;
}
/* The game may write new things over a part of the stage as soon as that part has left the old picture (its next boss, say): then a piece
   of a layer is gone at a side from one picture to the next. The last image of it stays there and moves along with its layer.
   What vanishes in the middle as well was taken away on purpose (a house that falls down). */
static void hold(int slot, int row0, int rows, uint16_t (*out)[1024])
{
  static uint16_t was[H][W];
  static uint8_t had[H][W];
  static uint32_t was_at[LAYERS];
  static int was_x[LAYERS], was_y[LAYERS], ok;
  static uint16_t next_is[H][W];
  static uint8_t next[H][W];
  short gone[LAYERS][W], other[LAYERS][W], all[LAYERS][W];
  uint8_t held[LAYERS][W];
  int d[LAYERS], good[LAYERS], k, c, y, any = 0, lit = 0, is = 0;
  if (!s_stage || s_tower || s_climbs || row0 < 0 || row0 + rows > H) { ok = 0; return; }
  memset(gone, 0, sizeof(gone)); memset(other, 0, sizeof(other)); memset(all, 0, sizeof(all)); memset(held, 0, sizeof(held));
  for (k = 0; k < LAYERS; k++) {                        /* how far each layer has moved: by, by + 1, by - 1 ... */
    const int by = s_layer[k].before - was_x[k];
    int most = -1, e;
    good[k] = 0; d[k] = 0;
    if (!ok || !s_layer[k].at || s_layer[k].at != was_at[k] || s_layer[k].y != was_y[k] || by < -40 || by > 40) continue;
    for (e = by; e <= by + 10; e = e <= by ? 2 * by - e + 1 : 2 * by - e) {
      int same = 0, n = 0;
      for (y = 4; y < H; y += 6)
        for (c = e < 0 ? -e : 0; c < W && c + e < W; c += 3) if (s_of[slot][y][c] == k + 1 && had[y][c + e] == k + 1) { n++; same += s_is[slot][y][c] == was[y][c + e]; }
      if (n > 24 && same * 100 / n > most) { most = same * 100 / n; d[k] = e; }
      if (most > 97) break;
    }
    good[k] = most >= 90 ? 2 : most >= 60;
  }
  for (y = 0; ok && y < H; y++) for (k = 0; k < LAYERS; k++) if (good[k])
    for (c = d[k] < 0 ? -d[k] : 0; c < W && c + d[k] < W; c++) if (had[y][c + d[k]] == k + 1) {
      const int now = s_of[slot][y][c];
      gone[k][c] += !now || (now != k + 1 && s_turn[now - 1] < s_turn[k]);
      if (c < S + 48) { all[k][c]++; other[k][c] += now == k + 1 && s_is[slot][y][c] != was[y][c + d[k]]; }
    }
  /* (or it is still there, but with the art of something else: only at the left, at the right its art comes when it is needed) */
  for (k = 0; k < LAYERS; k++) if (good[k] == 2) for (c = 0; c < S + 48; c++) if (other[k][c] >= 48 && other[k][c] * 2 > all[k][c]) gone[k][c] = 1000;
  for (k = 0; k < LAYERS; k++) for (c = 0; c < W; c++) if (gone[k][c] >= 40) {
    int to = c, i, inside = 0;
    while (to + 1 < W && gone[k][to + 1] >= 40) to++;
    for (i = c; i <= to; i++) inside |= i >= S + 16 && i < S + 304;
    if (!inside) for (i = c; i <= to; i++) held[k][i] = any = 1;
    c = to;
  }
  memcpy(next, s_of[slot], sizeof(next)); memcpy(next_is, s_is[slot], sizeof(next_is));
  if (any) {
    for (y = 4; y < rows; y += 5) for (c = 0; c < 320 + 2 * M; c += 3) {        /* (how dark a fade makes it) */
      const int at = c + S - M + s_shown;
      if (s_mark[slot][y + row0][at] >= 3 && s_of[slot][y + row0][at]) { const int a = out[y][c], b = s_is[slot][y + row0][at]; lit += (a & 31) + (a >> 5 & 31) + (a >> 10 & 31); is += (b & 31) + (b >> 5 & 31) + (b >> 10 & 31); }
    }
    const int part = is > 0 && lit < is ? lit * 64 / is : 64;
    for (k = 0; k < LAYERS; k++) for (c = 0; c < W; c++) if (held[k][c]) for (y = 0; y < H; y++) if (had[y][c + d[k]] == k + 1) {
      const int now = next[y][c], v = was[y][c + d[k]], x = c - (S - M + s_shown);
      if (now && (s_turn[now - 1] > s_turn[k] || (now == k + 1 && gone[k][c] < 1000))) continue;
      next[y][c] = k + 1; next_is[y][c] = v;
      if (s_mark[slot][y][c] == 1 || y < row0 || y >= row0 + rows || x < 0 || x >= 320 + 2 * M || (c >= S + s_from[slot] && c <= S + s_to[slot])) continue;
      out[y - row0][x] = part > 61 ? v : (v & 31) * part >> 6 | ((v >> 5 & 31) * part >> 6) << 5 | ((v >> 10 & 31) * part >> 6) << 10;
    }
  }
  memcpy(had, next, sizeof(had)); memcpy(was, next_is, sizeof(was));
  for (k = 0; k < LAYERS; k++) { was_at[k] = s_layer[k].at; was_x[k] = s_layer[k].before; was_y[k] = s_layer[k].y; }
  ok = 1;
  /*DBG*/
}
uint8_t *ag_wide_picture(const struct psx_gpu *g, int src_x, int src_y, int w, int h)
{
  static uint16_t out[256][1024], s_behind[256][2 * HIDDEN];
  int y, x, cut = 0;
  if (s_scene == -1023) memset(s_known, 0, sizeof(s_known));
  for (y = 0; y < h && y < 256; y++) {
    const int from = src_y + y, slot = src_y >= H, row = from - slot * H;
    const uint16_t *mid = g->vram + (from & 511) * 1024;
    uint16_t *to = out[y];
    if (row >= 0 && row < H && src_x == 0) {
      if (y == 0) s_shown = aside(slot);
      memcpy(to, s_side[slot][row] + S - M + s_shown, (320 + 2 * M) * 2);
      for (x = s_from[slot]; x <= s_to[slot] && x < w; x++) to[M - s_shown + x] = mid[x];
      /* a last scene a few dots smaller than the wide picture: the game needs the memory of the scene before it for the boss. Its foremost
         layer goes on there as the mirror image of what is beside it; where that ends sooner (a rock), to and fro in it */
      const int moves = s_foremost < 0 ? 0 : s_layer[s_foremost].x - s_layer[s_foremost].before;      /* (what is drawn is one step behind) */
      const int gap = s_scene + M - s_shown + (moves > 0 && moves <= 3 ? moves : 0);
      if (gap > 0 && s_scene + M - s_shown <= HIDDEN) {
        const uint8_t *m = s_mark[slot][row] + S - M + s_shown;
        const int left = M - s_shown + s_from[slot];
        const int line = s_foremost < 0 ? row : (row - s_layer[s_foremost].y) & 255;
        int n = 0;
        while (n < gap && gap + n < left && (m[gap + n] == 4 || m[gap + n] == 1)) n++;
        for (x = 0; x < gap && n; x++) {
          const int d = (gap - 1 - x) % (2 * n), from = gap + (d < n ? d : 2 * n - 1 - d);
          if (m[from] == 4) { s_behind[line][x] = to[from]; s_known[line][x] = 1; }
          if (m[x] == 1 || m[x] == 5) continue;                  /* (a thing: it is really there) */
          if (m[from] == 4 || s_known[line][x]) to[x] = s_behind[line][x];          /* (a thing stands before it: as it was) */
        }
        /* a boss as wide as the scene ends there too: it goes on in the same way */
        if (y == 0) cut = flat_end(slot, gap);
        if (cut && m[cut] == 5) for (x = 0; x < cut; x++) if (m[x] != 1 && m[2 * cut - 1 - x] == 5) to[x] = to[2 * cut - 1 - x];
      }
    } else { memset(to, 0, (320 + 2 * M) * 2); for (x = 0; x < w && x < 320; x++) to[M + x] = mid[(src_x + x) & 1023]; }
  }
  if (src_x == 0 && src_y % H + h <= H) { const int n = h < 256 ? h : 256; fill(src_y >= H, src_y % H, n, out); hold(src_y >= H, src_y % H, n, out); }
  else still(-1, 0, h < 256 ? h : 256, out);
  return (uint8_t *)out;
}
