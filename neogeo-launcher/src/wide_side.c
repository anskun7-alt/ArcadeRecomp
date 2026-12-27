/* ArcadeRecomp, the wider view: what lies beside the screen.
 *
 * A game hands the video chip only what touches its own picture of 320 columns. The layers of a stage can be followed
 * (video.c), but an object made of single columns of 16 pixels (Metal Slug's machines, boats, soldiers) is cut in
 * half at the old edge, and one that stands beyond it is not there at all.
 *
 * The game itself can draw it. Before a frame is drawn, its machine is put back to where it began to work out this
 * picture, the camera is moved sideways, and it runs up to the picture again - the 68000 alone, without sound, without
 * drawing, with nothing written to disk. What it then hands to the chip is what lies beside the screen; video.c takes
 * the columns the screen's own picture does not have. Then the machine is put back exactly as it was: the picture of
 * 320, the sound, save states and online play are the same with and without this.
 *
 * What is needed is the word of work RAM that holds the camera. It is found while the game is played:
 *   - the words that keep in step with a layer of the stage as it scrolls (find_sample) are few after some seconds;
 *   - each is tried out: moved by TRY_BY for one picture, unseen. The camera is the one with which the stage AND what
 *     stands on it move, while the display stays (find_try).
 * It is kept in the cache folder for the next time. A game without one (nothing scrolls) stays as it was.
 *
 * Some games work the camera out anew in every picture and write it down (The King of Fighters: from where the two
 * fighters stand). So the word is held: whenever the game writes to it, it is put to the value it had in the real run
 * at that time, plus the move (ngl_hold_cell; noticed after the one instruction that wrote it).
 *
 * Test: NGL_WIDE_SIDES=0 off; NGL_WIDE_CELL=10d3bc the word is given (- before it: it falls as the stage moves on);
 * NGL_WIDE_FIND=1 looks for it though it is known, and does not keep it; NGL_WIDE_SAY=1 tells what every try saw;
 * NGL_WIDE_PACE=0-4 how much it may cost (see pace), whatever time a frame takes. */
#include "ngcd.h"
#include "savestate.h"
#include "recomp_rt.h"
#include "platform.h"
#include "ag_paths.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define KEPT 8                           /* moments kept: a frame each */
#define SETTLED 100                      /* the line at which a picture is complete: some games write until line 50 */
#define VRAM_WORDS 0x8800
#define WORK 0x100000
#define TRY_BY 21                        /* (no multiple of 8: equal pieces side by side are not taken for each other) */
#define BACK_MOST 5
#define LATE 2                           /* so many frames later than the game itself the picture may come */

typedef struct { uint8_t p1, p2, st, p3, p4, coin; } Controls;
typedef struct {
    uint8_t *buf; size_t len, cap;       /* the machine just before the VBlank interrupt of this frame */
    uint64_t frame; bool ok;
    Controls in;
    uint8_t work[0x10000];
} Moment;
static Moment kept[KEPT];
static struct { uint64_t frame; bool known, fresh; } pics[KEPT];   /* the pictures shown: did the game make a new one? */
static uint8_t *here; static size_t here_len, here_cap;           /* the machine at the start of the frame to be drawn */
static uint16_t pic[VRAM_WORDS], pic_was[VRAM_WORDS], pic_moved[VRAM_WORDS];
static uint16_t pic_pal[0x1000];                                   /* and its colours */
static uint64_t pic_frame; static bool pic_ok;
/* the newest picture of the game: it is shown for two frames or more by many games, and one side is looked at in each */
static struct { uint64_t frame, from, early; Controls in; uint8_t work[0x10000]; bool todo[2], told[2]; } shown;   /* early: where the one before began; told: that side was looked at */

uint32_t ngl_hold_cell;
bool ngl_hold_hit;
static uint16_t hold_value;

static bool asked, off;                  /* NGL_WIDE_SIDES */
static uint32_t cell; static int cell_sign; /* the camera, 0 = not known (yet) */
static bool cell_given, cell_saved, find_always, say;
static int good, bad[2];                 /* pictures for which the camera moved as asked, or not, in a row (at that side) */
static int sooner, sooner_good;          /* the game began a frame sooner with its picture than begun() says */
static double last_ms, run_ms;           /* run_ms: what one side costs */
static unsigned turn;
/* How much of this the PC has time for: 0 both sides as soon as a picture is there; 1 one side in a frame, the other in the next
   if that shows the same picture (else with the next picture); 2, 3 only every second, every fourth picture; 4 nothing. In
   between, what stands beside the screen moves on with what it belongs to (side_go_on). Set by wide_side_load */
#define PACE_OFF 4
static int pace, pace_fixed = -1;
static int rest[2];                      /* pictures in a row without anything beside that edge */
static int vain[2];                      /* looks for the sake of new things (video_wide_doubt) that were not taken, in a row */

static double now_ms(void)
{
    struct timespec ts; timespec_get(&ts, TIME_UTC);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}
double wide_side_ms(void) { double t = last_ms; last_ms = 0; return t; }

/* a frame took so long, all in all (without the window). A screen's frame is 16.9 ms, and the window wants its part: with one
   frame in ten over FRAME_MS there is less of this; more again if there has been room for it for ten seconds */
#define FRAME_MS 12.5
void wide_side_load(double ms)
{
    static int frames, over, calm; static double mean;
    if (pace_fixed >= 0 || video_wide_margin <= 0 || off) return;
    mean += (ms - mean) / 30;
    over += ms > FRAME_MS;
    if (++frames < 60) return;
    if (over >= 6 && pace < PACE_OFF) { pace++; calm = 0; }
    else if (over || mean + run_ms > FRAME_MS - 2) calm = 0;
    else if (++calm >= 10 && pace) { pace--; calm = 0; }
    frames = over = 0;
}

static Controls controls(void) { return (Controls){ ng->in_p1, ng->in_p2, ng->in_status, ngl_in_p3, ngl_in_p4, ngl_in_coin }; }
static void set_controls(const Controls *c)
{
    ng->in_p1 = c->p1; ng->in_p2 = c->p2; ng->in_status = c->st; ngl_in_p3 = c->p3; ngl_in_p4 = c->p4; ngl_in_coin = c->coin;
}

static const Moment *moment(uint64_t frame)
{
    const Moment *k = &kept[frame % KEPT];
    return k->ok && k->frame == frame ? k : NULL;
}

void wide_side_lost(void)
{
    for (int i = 0; i < KEPT; i++) kept[i].ok = pics[i].known = false;
    pic_ok = false;
}

void wide_side_hold(void)
{
    ngl_hold_hit = false;
    if (ngl_hold_cell) wr16(&ng->ram[ngl_hold_cell], hold_value);
}

void wide_side_vblank(void)
{
    if (video_wide_margin <= 0 || off || ng->sys != SYS_AES) return;
    const double t0 = now_ms();
    Moment *k = &kept[ng->frame % KEPT];
    k->ok = state_quiet_save(&k->buf, &k->len, &k->cap);
    k->frame = ng->frame;
    k->in = controls();
    memcpy(k->work, ng->ram + WORK, sizeof k->work);
    last_ms += now_ms() - t0;
}

/* does a picture show something else than the one before? Only what is seen counts: Metal Slug writes its objects to
   sprites that are switched off, and in the next frame it switches those on and the ones shown before off */
static bool differs(const uint16_t *a, const uint16_t *b)
{
    int rows = 0;
    for (int n = 1; n < 381; n++) {
        const uint16_t s3 = a[0x8200 + n];
        if (s3 != b[0x8200 + n]) return true;
        if (!(s3 & 0x40)) rows = s3 & 0x3F;
        if (rows && (a[0x8400 + n] != b[0x8400 + n] || a[0x8000 + n] != b[0x8000 + n])) return true;
    }
    return false;
}

/* the picture of frame f as the game makes it when word c of its work RAM is `by` higher from frame `from` on, into
   pic_moved. The machine is left as it is then: put_back(). The 68000 runs faster than the real one here: with its
   camera moved a game has more to draw (new columns of the stage), would miss its frame and show the picture before */
static bool run_moved(uint64_t from, uint64_t f, uint32_t c, int by)
{
    const double t0 = now_ms();
    const Moment *k = moment(from);
    if (!k || !state_quiet_load(k->buf, k->len)) return false;
    const uint32_t o = c & 0xFFFF;
    const int speed = ngl_cyc_line;
    ngl_cyc_line = speed * 4 / 3;
    ngl_hold_cell = c; ngl_hold_hit = false;
    recomp_hold_page(true);
    ngl_quiet = true;
    wr16(&ng->ram[c], (uint16_t)(rd16(&k->work[o]) + by));
    /* the picture wanted is the one after as many new ones as the game showed since: in a slow moment of the game it may
       come sooner here, or a frame or two later */
    int wanted = 0;
    for (uint64_t g = from + 1; g <= f; g++) wanted += pics[g % KEPT].frame != g || pics[g % KEPT].fresh;
    static uint16_t was[VRAM_WORDS];
    memcpy(was + 0x8000, ng->vram + 0x8000, 0x600 * sizeof was[0]);
    for (uint64_t g = from; g < f + LATE; g++) {
        const Moment *a = g < f ? moment(g) : NULL, *b = g + 1 < f ? moment(g + 1) : NULL;
        hold_value = (uint16_t)(rd16(b ? &b->work[o] : &shown.work[o]) + by);
        set_controls(a ? &a->in : &shown.in);
        ngl_quiet_lines(VBLANK_LINE, LINES_PER_FRAME);
        set_controls(b ? &b->in : &shown.in);
        ngl_quiet_lines(0, SETTLED);
        if (differs(ng->vram, was)) {
            if (!--wanted) break;
            memcpy(was + 0x8000, ng->vram + 0x8000, 0x600 * sizeof was[0]);
        }
        if (g + 1 < f + LATE) ngl_quiet_lines(SETTLED, VBLANK_LINE);
    }
    ngl_quiet = false;
    ngl_cyc_line = speed;
    recomp_hold_page(false);
    ngl_hold_cell = 0; ngl_hold_hit = false;
    memcpy(pic_moved, ng->vram, sizeof pic_moved);
    run_ms += (now_ms() - t0 - run_ms) * 0.1;
    return true;
}

static void put_back(const Controls *now, const uint8_t *card)
{
    if (!state_quiet_load(here, here_len)) { fprintf(stderr, "wide view: the machine could not be put back\n"); abort(); }
    set_controls(now);
    if (memcmp(ng->memcard, card, sizeof ng->memcard)) memcpy(ng->memcard, card, sizeof ng->memcard);
}

/* where the game began to work out the picture of frame f: at the VBlank before the picture shown before it was handed
   over. A game that needs two frames for a picture (Metal Slug) began two frames ago, one that takes longer longer. */
static uint64_t begun(uint64_t f)
{
    for (uint64_t g = f - 1; g + BACK_MOST > f; g--) {
        if (!pics[g % KEPT].known || pics[g % KEPT].frame != g) break;
        if (pics[g % KEPT].fresh) return g - 1;
    }
    return f - 3;
}

/* ---------- the camera ------------------------------------------------------ */
#define CELLS 0x7980                     /* words of work RAM below the BIOS's own, from $10F300 on */
#define LAYERS 4
#define CANDS 96
static uint16_t first_val[CELLS];
static uint8_t alive[CELLS];             /* bit l: rises in step with layer l; bit 4 + l: falls */
static int lay_base[LAYERS], lay_first[LAYERS], lay_was[LAYERS][4], nlay, lay_most[LAYERS], lay_last[LAYERS];
static bool find_on, lay_ok;
static int samples;
static struct { uint32_t c; int sign, score, moved; } cand[CANDS]; static int ncand, cand_at, cand_round;
#define FINAL 4                          /* the best so many are compared over FINAL_ROUNDS more pictures */
#define FINAL_ROUNDS 4
static int find_rounds; static uint64_t find_from;

static void find_restart(void)
{
    memset(alive, 0xFF, sizeof alive);
    memset(lay_most, 0, sizeof lay_most);
    lay_ok = false; samples = 0; ncand = cand_at = cand_round = 0; find_on = true;
}

static void find_scene(int n, const int base[], const int place[], const uint8_t *work)
{
    nlay = n; lay_ok = true;
    for (int l = 0; l < n; l++) { lay_base[l] = base[l]; lay_first[l] = lay_last[l] = place[l]; for (int h = 0; h < 4; h++) lay_was[l][h] = place[l]; }
    for (int i = 0; i < CELLS; i++) first_val[i] = rd16(work + 2 * i);
}

/* one picture: which words still keep in step with a layer. work: work RAM as the picture was handed over */
static void find_sample(const uint8_t *work)
{
    int base[LAYERS], place[LAYERS], n = video_wide_layers(base, place, LAYERS), slack = 1, most = 0;
    if (!n) return;
    bool same = lay_ok && n == nlay;
    for (int l = 0; l < n && same; l++) same = base[l] == lay_base[l] && abs(place[l] - lay_was[l][0]) < 64;
    if (!same) { find_scene(n, base, place, work); return; }
    /* a word may be a picture or two ahead of what is shown: by so much as the stage moved lately */
    for (int l = 0; l < n; l++) {
        for (int h = 0; h < 4; h++) { int d = abs(place[l] - lay_was[l][h]) + 1; if (d > slack) slack = d; }
        memmove(&lay_was[l][1], &lay_was[l][0], 3 * sizeof lay_was[l][0]);
        lay_was[l][0] = place[l];
        int d = abs(place[l] - lay_last[l]);
        if (d > most) most = d;
    }
    if (slack > 10 || most < 12) return;
    int m[LAYERS];
    for (int l = 0; l < n; l++) {
        m[l] = place[l] - lay_first[l]; lay_last[l] = place[l];
        if (abs(m[l]) > lay_most[l]) lay_most[l] = abs(m[l]);
    }
    for (int i = 0; i < CELLS; i++) {
        uint8_t a = alive[i];
        if (!a) continue;
        int d = (int16_t)(uint16_t)(rd16(work + 2 * i) - first_val[i]);
        for (int l = 0; l < n; l++) {
            if (a & 1 << l && abs(d - m[l]) > slack) a &= (uint8_t)~(1 << l);
            if (a & 16 << l && abs(d + m[l]) > slack) a &= (uint8_t)~(16 << l);
        }
        alive[i] = a;
    }
    samples++;
    int far = 0;
    for (int l = 0; l < n; l++) if (lay_most[l] > far) far = lay_most[l];
    if (samples < 4 || far < 64) return;
    /* few enough? those of the layer that moves most first (what stands on the stage moves with the ground) */
    ncand = cand_at = cand_round = 0;
    int order[LAYERS];
    for (int l = 0; l < n; l++) order[l] = l;
    for (int a = 0; a < n; a++) for (int b = a + 1; b < n; b++) if (lay_most[order[b]] > lay_most[order[a]]) { int t = order[a]; order[a] = order[b]; order[b] = t; }
    for (int sign = 1; sign >= -1; sign -= 2)
        for (int q = 0; q < n; q++) {
            int l = order[q];
            if (lay_most[l] < 48) continue;
            for (int i = 0; i < CELLS; i++) {
                if (!(alive[i] & (sign > 0 ? 1 : 16) << l)) continue;
                uint32_t c = WORK + 2 * (uint32_t)i; bool have = false;
                for (int k = 0; k < ncand && !have; k++) have = cand[k].c == c && cand[k].sign == sign;
                if (have) continue;
                if (ncand == CANDS) { ncand = 0; return; }        /* too many still: wait for more of the stage */
                cand[ncand].c = c; cand[ncand].score = cand[ncand].moved = 0; cand[ncand++].sign = sign;
            }
        }
}

static void cell_file(char *out, size_t n, bool make)
{
    const AgPath path = ag_storage_path(AG_CACHE_ROOT, NULL);
    out[0] = 0;
    if (!path.base) return;
    char d[900];
    snprintf(d, sizeof d, "%s%s" AG_STORAGE, path.base, path.suffix);
    if (make) plat_mkdir(d);
    snprintf(d, sizeof d, "%s%s" AG_STORAGE "/wide", path.base, path.suffix);
    if (make) plat_mkdir(d);
    snprintf(out, n, "%s/%08x.txt", d, cart_id());
}

static void cell_load(void)
{
    char p[1000]; unsigned c = 0; int s = 0, version = 0;
    cell_file(p, sizeof p, false);
    FILE *f = p[0] ? plat_fopen(p, "r") : NULL;
    if (!f) return;
    if (fscanf(f, "%d %x %d", &version, &c, &s) == 3 && version == 1 && c >= WORK && c < WORK + 2 * CELLS && !(c & 1) && (s == 1 || s == -1)) {
        cell = c; cell_sign = s; cell_saved = true;
    }
    fclose(f);
}

static void cell_save(void)
{
    char p[1000];
    if (cell_given || find_always) return;
    cell_file(p, sizeof p, true);
    FILE *f = p[0] ? plat_fopen(p, "w") : NULL;
    if (!f) return;
    fprintf(f, "1 %x %d\n", cell, cell_sign);
    fclose(f);
}

static void found(uint32_t c, int sign)
{
    cell = c; cell_sign = sign; good = bad[0] = bad[1] = 0; find_on = false; cell_saved = false;
    port_log("wide view: the camera is at $%06X%s (frame %llu)\n", c, sign < 0 ? ", falling" : "", (unsigned long long)ng->frame);
}

/* the next word is tried out: does the stage move with it, and what stands on it? */
static void find_try(uint64_t from, uint64_t f)
{
    VideoSide s;
    if (!run_moved(from, f, cand[cand_at].c, TRY_BY * cand[cand_at].sign)) return;
    video_wide_judge(pic, pic_moved, -TRY_BY, &s);
    if (say)
        port_log("wide view: $%06X%s: the stage moved %d, %d layers; moved %d, partly %d, still %d, otherwise %d, gone %d, new %d (frame %llu)\n", cand[cand_at].c,
                 cand[cand_at].sign < 0 ? "-" : "", s.got, s.layers, s.moved, s.partly, s.still, s.other, s.lost, s.fresh, (unsigned long long)f);
    if (s.got == -TRY_BY && s.moved) {
        cand[cand_at].score += 4 * s.moved + 2 * s.partly + 4 * s.layers - 6 * (s.other + s.lost) - s.still;
        cand[cand_at].moved += s.moved;
    } else cand[cand_at].score -= cand_round ? 20 : 1000;
    if (++cand_at < ncand) return;
    if (++cand_round <= FINAL_ROUNDS) {
        /* the best of them once more, with the next pictures */
        for (int a = 0; a < ncand; a++) for (int b = a + 1; b < ncand; b++) if (cand[b].score > cand[a].score) { __typeof__(cand[0]) t = cand[a]; cand[a] = cand[b]; cand[b] = t; }
        if (ncand > FINAL) ncand = FINAL;
        while (ncand && cand[ncand - 1].score <= -500) ncand--;
        cand_at = 0;
        if (ncand) return;
    } else {
        int best = 0;
        for (int a = 1; a < ncand; a++) if (cand[a].score > cand[best].score) best = a;
        if (cand[best].score > 0 && cand[best].moved >= 2 * FINAL_ROUNDS) { found(cand[best].c, cand[best].sign); return; }
    }
    /* none of them: again later, with more of the stage and with something standing on it */
    find_restart();
    find_rounds++;
    find_from = f + (find_rounds < 4 ? 300 : 3000);
}

/* what lies beside edge e of the picture of frame f: need pixels */
static bool look(int e, int need)
{
    /* Begun one picture earlier than the game itself: what stands on something else (Metal Slug: soldiers on a boat) is drawn
       where that was in the picture before, and would be left behind by one */
    const uint64_t f = shown.frame, from = shown.early;
    VideoSide s;
    int by = need + 8;                                           /* (what only touches its covered edge a game leaves out) */
    if (by % 8 == 0) by += 3;                                    /* (see TRY_BY) */
    if (!e) by = -by;
    for (int try = 0; try < 2; try++) {
        const uint64_t start = from - (uint64_t)sooner;
        if (f - start > KEPT || !run_moved(start, f, cell, by * cell_sign)) break;
        const bool taken = video_wide_side(e, pic_moved, pic_pal, -by, &s);
        if (say)
            port_log("wide view: frame %llu from %llu, %s %d: the stage moved %d; moved %d, still %d, otherwise %d, gone %d, new %d%s\n",
                     (unsigned long long)f, (unsigned long long)start, e ? "right" : "left", by, s.got, s.moved, s.still, s.other, s.lost,
                     s.fresh, taken ? "" : " - not taken");
        if (taken) {
            if (sooner && ++sooner_good > 30) sooner = sooner_good = 0;
            rest[e] = s.fresh ? 0 : rest[e] + 1;
            return true;
        }
        if (sooner || bad[e] > 8) break;
        sooner = 1; sooner_good = 0;
    }
    sooner = 0;
    return false;
}

/* ---------- a frame that is drawn begins ------------------------------------- */
static void ask(void)
{
    const char *e = getenv("NGL_WIDE_SIDES"), *c = getenv("NGL_WIDE_CELL");
    asked = true;
    off = e && *e == '0';
    find_always = getenv("NGL_WIDE_FIND") != NULL;
    say = getenv("NGL_WIDE_SAY") != NULL;
    const char *p = getenv("NGL_WIDE_PACE");
    pace_fixed = p && *p ? atoi(p) : video_wide_always ? 0 : -1;
    if (pace_fixed >= 0) pace = pace_fixed;
    if (c && *c) { cell_sign = *c == '-' ? -1 : 1; cell = (uint32_t)strtoul(c + (*c == '-'), NULL, 16) & 0x1FFFFE; cell_given = true; }
    else if (!find_always) cell_load();
    find_restart();
}

void wide_side_frame(bool drawn)
{
    if (!drawn) return;
    if (!asked) ask();
    if (video_wide_margin <= 0 || off || ng->sys != SYS_AES) { video_wide_none(); return; }
    const uint64_t f = ng->frame;
    if (!moment(f - 1)) { pic_ok = false; video_wide_none(); return; }
    const double t0 = now_ms();
    static uint8_t card[sizeof ng->memcard];
    const Controls now = controls();
    if (!state_quiet_save(&here, &here_len, &here_cap)) { video_wide_none(); return; }
    memcpy(card, ng->memcard, sizeof card);

    /* the picture this frame will show */
    ngl_quiet = true; ngl_quiet_lines(0, SETTLED); ngl_quiet = false;
    memcpy(pic, ng->vram, sizeof pic);
    memcpy(pic_pal, ng->pal[ng->pal_bank], sizeof pic_pal);
    const bool next = pic_ok && pic_frame == f - 1, fresh = !next || differs(pic, pic_was);
    if (fresh) memcpy(shown.work, ng->ram + WORK, sizeof shown.work);
    put_back(&now, card);
    pics[f % KEPT].frame = f; pics[f % KEPT].known = true; pics[f % KEPT].fresh = fresh;
    memcpy(pic_was, pic, sizeof pic_was); pic_frame = f; pic_ok = true;
    if (fresh) {
        const uint64_t was = shown.from;
        shown.frame = f; shown.from = begun(f); shown.in = now; shown.todo[0] = shown.todo[1] = true; shown.told[0] = shown.told[1] = false; turn++;
        shown.early = was < shown.from && f - was <= KEPT && moment(was) ? was : shown.from;
    }

    int need[2];
    bool ran = false;
    if (video_wide_picture(pic, fresh, need) && pace < PACE_OFF) {
        if (cell) {
            /* Both sides, or one in a frame (pace); the other one waits for the next frame, if that shows the same picture, and has
               the first turn with the next. A side at which there was nothing for a while is looked at now and then, and as soon
               as something of the stage touches that edge; the same after failures. */
            const int first = (int)(turn & 1);
            const bool now_and_then = pace >= 2 && (turn >> 1) % (pace == 2 ? 2 : 4);
            /* the wider picture was not shown last: a menu, or a level of which too little is known - then the looks tell more */
            static int dull;
            if (fresh) dull = video_wide_live ? 0 : dull + 1;
            const bool idle = dull > 12 && (turn >> 1) % 16;
            int looked[2] = { 0, 0 }, rounds = 0;
          more:
            for (int k = 0, done = now_and_then || idle; k < 2 && !done; k++) {
                const int e = k ^ first;
                if (!shown.todo[e]) continue;
                shown.todo[e] = false;
                if (need[e] <= 0) continue;
                if (rest[e] > 60 && !video_wide_touched(e) && (turn >> 1) % 4) continue;
                if (bad[e] > 30 && (turn >> 1) % (bad[e] > 300 ? 32 : 4)) continue;
                ran = shown.told[e] = true;
                const bool again = bad[e] > 8;
                if (look(e, need[e])) {
                    looked[e] = need[e];
                    bad[e] = 0; if (again) bad[!e] = 0;          /* (it works again: a new scene) */
                    if (++good == 120 && !cell_saved) { cell_save(); cell_saved = true; }
                } else if (!dull && ++bad[e] > 1200 && bad[!e] > 30 && !cell_given) {
                    cell = 0; bad[0] = bad[1] = 0; find_restart(); find_from = f + 60; break;
                }
                if (pace) done = 1;
            }
            /* something new over the stage, in a half that was not looked at: is it of the display? One look tells of both halves
               what is of the stage */
            for (int k = 0; k < 2 && !now_and_then && !idle && !(pace && ran); k++) {
                const int e = k ^ first;
                if (shown.told[e] || (vain[e] > 8 && (turn >> 1) % 8) || !video_wide_doubt(e, !pace)) continue;
                ran = shown.told[e] = true;
                vain[e] = look(e, need[e] > 0 ? need[e] : TRY_BY - 8) ? 0 : vain[e] + 1;
            }
            /* more is known of the stage than before: it may be shown elsewhere now, with more needed at one side */
            if (cell && video_wide_again(need) && !pace) {
                bool on = false;
                for (int e = 0; e < 2; e++) if (looked[e] && need[e] > looked[e]) on = shown.todo[e] = true;
                if (on && ++rounds < 4) goto more;
            }
        } else if (find_on && f >= find_from) {
            if (cand_at < ncand) { if (fresh) { find_try(shown.from, f); ran = true; } }
            else { const Moment *k = moment(f - 1); if (k && fresh) find_sample(k->work); }
        }
    }
    if (ran) put_back(&now, card);
    video_wide_finish();
    last_ms += now_ms() - t0;
}
