/* See button_art.h. */
#include "button_art.h"
#include <string.h>

/* ---- the signs ---------------------------------------------------------------------------------------------------------------- */
/* on a low button five rows of dots high, on a higher one seven; the pictures look at the panel from the front, so they are flat */
static const struct { char sign[4]; const char *low, *high; } signs[] = {
    { "[]",  "########### #.........# #.........# #.........# ###########",
             "############# ############# ##.........## ##.........## ##.........## ############# #############" },
    { "><",  "##.......## ..##...##.. ....###.... ..##...##.. ##.......##",
             "####.....#### ..####.####.. ....#####.... .....###..... ....#####.... ..####.####.. ####.....####" },
    { "/\\", ".....#..... ...##.##... ..#.....#.. .#.......#. ###########",
             "......#...... .....###..... ....#####.... ...##...##... ..##.....##.. .###########. #############" },
    { "()",  "...#####... .##.....##. #.........# .##.....##. ...#####...",
             "...#######... .###########. ###.......### ##.........## ###.......### .###########. ...#######..." },
    { "^",   "....#.... ..#####.. ######### ...###... ...###...", "....#.... ...###... .#######. ######### ...###... ...###... ...###..." },
    { "v",   "...###... ...###... ######### ..#####.. ....#....", "...###... ...###... ...###... ######### .#######. ...###... ....#...." },
    { "<-",  "...#..... .###..... ######### .###..... ...#.....", "...#..... ..##..... .######## ######### .######## ..##..... ...#....." },
    { "->",  ".....#... .....###. ######### .....###. .....#...", ".....#... .....##.. ########. ######### ########. .....##.. .....#..." },
};
/* letters and figures: wide ones, and narrow ones for three beside each other */
static const char *const wide[36] = {
    "..###.. .##.##. ####### ##...## ##...##", "######. ##...## ######. ##...## ######.", ".#####. ##...## ##..... ##...## .#####.", "#####.. ##..##. ##...## ##..##. #####..",
    "####### ##..... #####.. ##..... #######", "####### ##..... #####.. ##..... ##.....", ".#####. ##..... ##..### ##...## .#####.", "##...## ##...## ####### ##...## ##...##",
    "#### .##. .##. .##. ####",               "....## ....## ....## ##..## .####.",      "##..##. ##.##.. ####... ##.##.. ##..##.", "##.... ##.... ##.... ##.... ######",
    "##...## ###.### ####### ##.#.## ##...##", "##...## ####.## ##.#### ##..### ##...##", ".#####. ##...## ##...## ##...## .#####.", "######. ##...## ######. ##..... ##.....",
    ".#####. ##...## ##.#.## ##..##. .###.##", "######. ##...## ######. ##..##. ##...##", ".###### ##..... .#####. .....## ######.", "###### ..##.. ..##.. ..##.. ..##..",
    "##...## ##...## ##...## ##...## .#####.", "##...## ##...## .##.##. .##.##. ..###..", "##...## ##.#.## ####### ###.### ##...##", "##...## .##.##. ..###.. .##.##. ##...##",
    "##..## ##..## .####. ..##.. ..##..",      "####### ....##. ..###.. .##.... #######",
    ".#####. ##...## ##...## ##...## .#####.", ".##. ###. .##. .##. ####", "#####. ....## .####. ##.... ######", "#####. ....## .####. ....## #####.", "##..## ##..## ###### ....## ....##",
    "###### ##.... #####. ....## #####.", ".####. ##.... #####. ##..## .####.", "###### ....## ...##. ..##.. ..##..", ".####. ##..## .####. ##..## .####.", ".####. ##..## .##### ....## .####.",
};
static const char *const narrow[36] = {
    ".##. #..# #### #..# #..#", "###. #..# ###. #..# ###.", ".### #... #... #... .###", "###. #..# #..# #..# ###.", "#### #... ###. #... ####", "#### #... ###. #... #...", ".### #... #.## #..# .###",
    "#..# #..# #### #..# #..#", "### .#. .#. .#. ###", "...# ...# ...# #..# .##.", "#..# #.#. ##.. #.#. #..#", "#... #... #... #... ####", "#...# ##.## #.#.# #...# #...#", "#..# ##.# #.## #..# #..#",
    ".##. #..# #..# #..# .##.", "###. #..# ###. #... #...", ".##. #..# #..# #.## .###", "###. #..# ###. #.#. #..#", ".### #... .##. ...# ###.", "### .#. .#. .#. .#.", "#..# #..# #..# #..# .##.",
    "#..# #..# #..# .##. .##.", "#...# #...# #.#.# ##.## #...#", "#..# #..# .##. #..# #..#", "#.# #.# .#. .#. .#.", "#### ..#. .#.. #... ####",
    ".##. #..# #..# #..# .##.", ".#. ##. .#. .#. ###", "###. ...# .##. #... ####", "###. ...# .##. ...# ###.", "#..# #..# #### ...# ...#", "#### #... ###. ...# ###.", ".##. #... ###. #..# .##.",
    "#### ...# ..#. .#.. .#..", ".##. #..# .##. #..# .##.", ".##. #..# .### ...# .##.",
};
typedef struct { int w, h; bool dot[7][24]; } Sign;
/* put a drawing (its rows parted by spaces) into s from column x on; its width */
static int put(Sign *s, int x, const char *rows, bool stretch)
{
    static const uint8_t from[7] = { 0, 0, 1, 2, 3, 4, 4 };       /* five rows drawn as seven */
    const int w = (int)(strchr(rows, ' ') - rows);
    for (int y = 0; y < s->h; y++)
        for (int i = 0; i < w && x + i < 24; i++) s->dot[y][x + i] = rows[(stretch ? from[y] : y) * (w + 1) + i] == '#';
    return w;
}
static bool sign_of(Sign *s, const char *t, bool high)
{
    memset(s, 0, sizeof *s);
    s->h = high ? 7 : 5;
    if (!*t) return false;
    for (size_t i = 0; i < sizeof signs / sizeof *signs; i++)
        if (!strcmp(signs[i].sign, t)) { s->w = put(s, 0, high ? signs[i].high : signs[i].low, false); return true; }
    const size_t n = strlen(t);
    for (size_t i = 0; i < n; i++) {
        const int k = t[i] >= 'A' && t[i] <= 'Z' ? t[i] - 'A' : t[i] >= '0' && t[i] <= '9' ? t[i] - '0' + 26 : -1;
        if (k < 0) return false;
        s->w += (i > 0) + put(s, s->w + (i > 0), (n > 2 ? narrow : wide)[k], high);
    }
    return true;
}

/* ---- the pictures ------------------------------------------------------------------------------------------------------------- */
/* a button as the game draws it: its pieces are one after the other in the C ROM, and all four are the same pieces in four palettes */
typedef struct { int8_t x, y, sx, sy; } Piece;                    /* where it lies in the picture, and the middle of the button's top there */
typedef struct {
    int n, key;                                                   /* how many pieces; the one that is looked for first */
    uint64_t look;                                                /* eight bytes of that one, from its row 11 on */
    uint32_t hash;                                                /* of all of them */
    const Piece *piece;
    uint8_t first, last;                                          /* the palette's numbers that have the button's colour */
    uint8_t is;                                                   /* and the one that tells which colour that is, also while it is still dark */
    uint16_t top, calm;                                           /* the numbers on its top, where the sign goes; those of a gleam, which would be in its way */
    uint8_t plain, ink, dark, under;                              /* the top's plain number; the sign's, on yellow, and what lies under it (0: nothing) */
    bool high;
} Art;
/* Metal Slug: the button, a hand over it, the hand that presses it */
static const Piece slug[16] = {
    { 0, 0, 15, 19 }, { 0, 16, 15, 19 }, { 16, 0, 15, 19 }, { 16, 16, 15, 19 },
    { 0, 0, 15, 35 }, { 0, 16, 15, 35 }, { 0, 32, 15, 35 }, { 16, 0, 15, 35 }, { 16, 16, 15, 35 }, { 16, 32, 15, 35 },
    { 0, 0, 15, 37 }, { 0, 16, 15, 37 }, { 0, 32, 15, 37 }, { 16, 0, 15, 37 }, { 16, 16, 15, 37 }, { 16, 32, 15, 37 } };
static const Piece king[5] = { { 0, 0, 30, 5 }, { 16, 0, 30, 5 }, { 16, 16, 30, 5 }, { 32, 0, 30, 5 }, { 32, 16, 30, 5 } };
static const Art arts[] = {
    { 16, 1, 0x00030ffc80787c47ull, 0x6ea51c0au, slug, 9, 15, 10, 0xFE00, 1 << 9 | 1 << 11, 10, 1, 1, 14, false },
    { 5, 1, 0x07fbf80400ffff00ull, 0xfa02c00bu, king, 1, 9, 4, 1 << 6 | 1 << 7 | 1 << 8, 0, 0, 10, 15, 1, true },
};
enum { MOST = 16 };                                               /* pieces in one of them */

bool button_art_on;
static const Art *art;
static const uint8_t *own;                                        /* the first of its pieces, in the game's C ROM */
static uint32_t at;                                               /* and that piece's number */
static CapSign sign[4];
static uint8_t made[4][MOST][128];                                /* the pieces with the signs on them, for A, B, C and D */
static uint8_t button_of[256];                                    /* a palette: 1 + the button that was seen in it */
static uint16_t palette_of[4];                                    /* a button: 1 + its palette */
static bool drawn;                                                /* since the last picture */

static uint32_t hash_of(const uint8_t *d, int n)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) h = (h ^ d[i]) * 16777619u;
    return h;
}
static uint8_t *row_of(uint8_t *t, int x, int y) { return t + (x < 8 ? 64 : 0) + (y >= 8 ? 32 : 0) + (y & 7) * 4; }
static int dot(const uint8_t *t, int x, int y)
{
    const uint8_t *r = row_of((uint8_t *)t, x, y);
    x &= 7;
    return (r[0] >> x & 1) | (r[2] >> x & 1) << 1 | (r[1] >> x & 1) << 2 | (r[3] >> x & 1) << 3;
}
static void set_dot(uint8_t *t, int x, int y, int c)
{
    uint8_t *r = row_of(t, x, y);
    x &= 7;
    static const uint8_t plane[4] = { 0, 2, 1, 3 };
    for (int k = 0; k < 4; k++) r[k] = (uint8_t)((r[k] & ~(1 << x)) | (c >> plane[k] & 1) << x);
}

bool button_art_find(const uint8_t *crom, uint32_t size)
{
    art = NULL; button_art_on = false;
    memset(button_of, 0, sizeof button_of); memset(palette_of, 0, sizeof palette_of); memset(sign, 0, sizeof sign);
    for (uint32_t t = 0; crom && !art && t < size / 128; t++)
        for (size_t k = 0; k < sizeof arts / sizeof *arts; k++) {
            const Art *a = &arts[k];
            uint64_t v;
            memcpy(&v, crom + t * 128u + 32 + 3 * 4, sizeof v);
            if (v != a->look || t < (uint32_t)a->key || (t - a->key + a->n) * 128u > size || hash_of(crom + (t - a->key) * 128u, a->n * 128) != a->hash) continue;
            art = a; at = t - (uint32_t)a->key; own = crom + at * 128u;
            break;
        }
    return art != NULL;
}

void button_art_next(void)
{
    if (!drawn) { memset(button_of, 0, sizeof button_of); memset(palette_of, 0, sizeof palette_of); }
    drawn = false;
}

void button_art_signs(const CapSign s[4])
{
    button_art_on = false;
    if (!art) return;
    memcpy(sign, s, sizeof sign);
    for (int b = 0; b < 4; b++) {
        Sign g;
        memcpy(made[b], own, (size_t)art->n * 128);
        if (!sign_of(&g, sign[b].sign, art->high)) { sign[b].colour = CAP_OWN; continue; }
        button_art_on = true;
        const bool yellow = (sign[b].colour ? sign[b].colour : b + CAP_RED) == CAP_YELLOW;
        for (int i = 0; i < art->n; i++)
            for (int y = 0; y < 16; y++)
                for (int x = 0; x < 16; x++) {
                    const int c = dot(own + i * 128, x, y), sx = art->piece[i].x + x - art->piece[i].sx + g.w / 2, sy = art->piece[i].y + y - art->piece[i].sy + g.h / 2;
                    if (!(art->top >> c & 1)) continue;           /* (not the button's top: its side and ring, a hand before it) */
                    const bool in = sx >= 0 && sx < g.w;
                    if (in && sy >= 0 && sy < g.h && g.dot[sy][sx]) set_dot(made[b][i], x, y, yellow ? art->dark : art->ink);
                    else if (in && sy > 0 && sy <= g.h && g.dot[sy - 1][sx] && !(yellow && art->dark != art->ink)) set_dot(made[b][i], x, y, art->under);
                    else if (sx >= -1 && sx <= g.w && sy >= -1 && sy <= g.h && art->calm >> c & 1) set_dot(made[b][i], x, y, art->plain);
                }
    }
}

/* red, green and blue of a colour of the machine, 0 to 63 each */
static void parts(uint16_t c, int v[3])
{
    const int low = !(c >> 15);
    for (int i = 0; i < 3; i++) v[i] = (c >> (8 - 4 * i) & 15) << 2 | (c >> (14 - i) & 1) << 1 | low;
}

const uint8_t *button_art_tile(uint32_t tile, int palette, const uint16_t *now)
{
    if (tile < at || tile >= at + (uint32_t)art->n) return NULL;
    drawn = true;
    int v[3];
    parts(now[palette << 4 | art->is], v);                        /* A is red, B yellow, C green, D blue in all these pictures */
    const int most = v[0] > v[1] ? v[0] > v[2] ? v[0] : v[2] : v[1] > v[2] ? v[1] : v[2], least = v[0] < v[1] ? v[0] < v[2] ? v[0] : v[2] : v[1] < v[2] ? v[1] : v[2];
    if (most >= 20 && most - least >= 8) {                        /* (dark while the picture comes and goes: the one it was) */
        const int b = v[2] == most ? 3 : v[1] == most ? 2 : v[1] * 9 > v[0] * 5 ? 1 : 0;
        button_of[palette] = (uint8_t)(1 + b); palette_of[b] = (uint16_t)(1 + palette);
    }
    const int b = button_of[palette] - 1;
    return b < 0 || !*sign[b].sign ? NULL : made[b][tile - at];
}

uint16_t button_art_colour(int n, const uint16_t *now)
{
    const int b = button_of[n >> 4] - 1, c = n & 15, to = b < 0 ? CAP_OWN : sign[b].colour;
    if (to == CAP_OWN || to == b + CAP_RED || c < art->first || c > art->last) return now[n];
    if (to != CAP_PINK) return palette_of[to - CAP_RED] ? now[(palette_of[to - CAP_RED] - 1) << 4 | c] : now[n];
    int v[3];                                                     /* pink: no button of the game has it. Its red one with some white */
    parts(palette_of[0] ? now[(palette_of[0] - 1) << 4 | c] : now[n], v);
    v[1] += (v[0] - v[1]) * 5 / 16; v[2] += (v[0] - v[2]) * 10 / 16;
    return (uint16_t)((v[0] & 1 ? 0 : 0x8000) | (v[0] >> 1 & 1) << 14 | (v[1] >> 1 & 1) << 13 | (v[2] >> 1 & 1) << 12 | (v[0] >> 2) << 8 | (v[1] >> 2) << 4 | v[2] >> 2);
}
