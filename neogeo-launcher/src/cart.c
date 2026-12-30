/* Load cartridge sets (MAME/FBNeo ZIP) - Neo Geo AES/MVS games in home mode. The ROM files are read at
 * runtime from the user's set; the repository contains no game data.
 * Assignment by file extension (MAME naming "<NGH>-<type><n>.<type><n>"):
 *   p1..p5, sp2, ep1..ep4   P-ROM (68k program), concatenated in numeric order
 *   s1                      S-ROM (FIX layer, 128 KiB)
 *   m1                      M1-ROM (Z80 program)
 *   v1..v4                  V-ROM, ADPCM-A and -B share the area
 *   v11..v14 / v21..v24     separate V-ROMs for ADPCM-A and -B
 *   c1..c8                  C-ROM pairs (c1/c2 = bit planes 0-1 / 2-3), byte-interleaved
 * BIOS files in the same ZIP (sp1, sfix, sm1, lo, rom, bin, 1024) are skipped. P-ROMs are stored word-wise
 * byte-swapped in MAME sets, with a 2 MiB P1 often also with swapped halves (ROM_CONTINUE). Instead of a
 * table per game the loader checks the header: "NEO-GEO" at $100 of the first MB (68k view) must match,
 * otherwise the halves are swapped.
 * .neo files (NeoBuilder format: 4 KiB header, then P S M V1 V2 C, decrypted, P-ROM byte-swapped per word) are
 * matched to a MAME set by the CRC32 of the files in the MAME load table, otherwise by NGH (encrypted sets). */
#include "ngcd.h"
#include "platform.h"
#include "miniz.h"
#include "recomp_rt.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>

typedef struct { char name[64]; int kind, num; uint8_t *data; size_t size; uint32_t crc; } Part;
enum { K_NONE, K_P, K_S, K_M, K_V, K_VA, K_VB, K_C, K_SMA };

static int classify(const char *name, int *num)
{
    const char *dot = strrchr(name, '.');
    if (!dot) return K_NONE;
    if (dot - name >= 3 && dot[-3] == '-' && strcasecmp(dot, ".bin") == 0) {   /* Homebrew: "dig-s1.bin", "...-m1.bin" */
        char t = (char)tolower((unsigned char)dot[-2]);
        if (dot[-1] == '1' && t == 's') { *num = 1; return K_S; }
        if (dot[-1] == '1' && t == 'm') { *num = 1; return K_M; }
    }
    /* ArcadeRecomp: bootleg sets name these with one more letter ("kf97-s1p.bin", kof97pls) */
    if (dot - name >= 4 && dot[-4] == '-' && dot[-2] == '1' && isalpha((unsigned char)dot[-1]) && strcasecmp(dot, ".bin") == 0) {
        char t = (char)tolower((unsigned char)dot[-3]);
        if (t == 's') { *num = 1; return K_S; }
        if (t == 'm') { *num = 1; return K_M; }
    }
    /* ArcadeRecomp: copies whose files were all given one ending: "kof97_s1.rom", "kof97-p1.bin", "kof97_v11.rom".
       The last piece of the name says what the file is, exactly as the ending does in a normal set */
    if (!strcasecmp(dot, ".rom") || !strcasecmp(dot, ".bin")) {
        const char *at = dot;
        while (at > name && isalnum((unsigned char)at[-1])) at--;
        const size_t len = (size_t)(dot - at);
        if (at > name && (at[-1] == '_' || at[-1] == '-') && len >= 2 && len <= 3) {
            const char t = (char)tolower((unsigned char)at[0]);
            const bool one = isdigit((unsigned char)at[1]) && len == 2, two = len == 3 && isdigit((unsigned char)at[1]) && isdigit((unsigned char)at[2]);
            if (one) {
                *num = at[1] - '0';
                if (t == 'p') return K_P;
                if (t == 's' && *num == 1) return K_S;
                if (t == 'm' && *num == 1) return K_M;
                if (t == 'v') return K_V;
                if (t == 'c') return K_C;
            } else if (two && t == 'v' && (at[1] == '1' || at[1] == '2')) { *num = at[2] - '0'; return at[1] == '1' ? K_VA : K_VB; }
        }
        *num = 0;
    }
    char ext[16]; int n = 0;
    for (const char *p = dot + 1; *p && n < 15; p++) ext[n++] = (char)tolower((unsigned char)*p);
    ext[n] = 0;
    *num = 0;
    if (!strcmp(ext, "neo-sma")) return K_SMA;
    if (!strcmp(ext, "sp2")) { *num = 2; return K_P; }
    if (ext[0] == 'e' && ext[1] == 'p' && isdigit((unsigned char)ext[2]) && !ext[3]) { *num = ext[2] - '0'; return K_P; }   /* EPROM variant (samsho3) */
    if (ext[0] && isdigit((unsigned char)ext[1]) && !ext[2]) {
        *num = ext[1] - '0';
        switch (ext[0]) {
        case 'p': return K_P;
        case 's': return *num == 1 ? K_S : K_NONE;
        case 'm': return *num == 1 ? K_M : K_NONE;
        case 'v': return K_V;
        case 'c': return K_C;
        }
    }
    if (ext[0] == 'v' && isdigit((unsigned char)ext[1]) && isdigit((unsigned char)ext[2]) && !ext[3]) {
        *num = ext[2] - '0';
        return ext[1] == '1' ? K_VA : ext[1] == '2' ? K_VB : K_NONE;
    }
    return K_NONE;
}

static int cmp_part(const void *a, const void *b)
{
    const Part *x = a, *y = b;
    return x->kind != y->kind ? x->kind - y->kind : x->num - y->num;
}

/* load table from MAME (tools/mame_layouts.py): region 0 P, 1 C, 2 V-A, 3 V-B */
typedef struct { const char *file; uint8_t region; uint32_t src, dst, len, crc; } CartLoad;
typedef struct { const char *name; uint32_t size[4]; int first, count; } CartLayout;
#include "cart_layouts.inc"

/* Kizuna's two board configurations share the same ROMs. Accept the descriptive
   ZIP name as an alias for the separate 4-player set. */
const char *cart_canonical_set(const char *set)
{
    return strcasecmp(set, "kizuna4way") == 0 ? "kizuna4p" : set;
}

static bool cart_uses_ftc1b(const char *set)
{
    return strcasecmp(cart_canonical_set(set), "kizuna4p") == 0;
}

static const CartLayout *find_layout(const char *set)
{
    for (size_t i = 0; i < sizeof cart_layouts / sizeof *cart_layouts; i++)
        if (!strcasecmp(cart_layouts[i].name, set)) return &cart_layouts[i];
    return NULL;
}

/* ArcadeRecomp: the set a ZIP with any name really is ("King of Fighters 97.zip"): the one all of whose files are in
   it by checksum. NULL: none. crcs: the checksums of the ZIP's files */
static const char *layout_by_crc(const uint32_t *crcs, int n)
{
    const CartLayout *best = NULL;
    for (size_t i = 0; i < sizeof cart_layouts / sizeof *cart_layouts; i++) {
        const CartLayout *L = &cart_layouts[i];
        bool all = L->count > 0;
        for (int k = 0; k < L->count && all; k++) {
            const uint32_t want = cart_loads[L->first + k].crc;
            bool have = false;
            for (int j = 0; want && j < n && !have; j++) have = crcs[j] == want;
            all = have;
        }
        if (all && (!best || L->count > best->count)) best = L;
    }
    return best ? best->name : NULL;
}
bool cart_prot_known(const char *set);
const char *cart_identify(const char *zip_path)
{
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (!mz_zip_reader_init_file(&z, zip_path, 0)) return NULL;
    uint32_t crcs[256];
    int n = 0;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z) && n < 256; i++) {
        mz_zip_archive_file_stat st;
        if (mz_zip_reader_file_stat(&z, i, &st) && !st.m_is_directory) crcs[n++] = st.m_crc32;
    }
    mz_zip_reader_end(&z);
    return layout_by_crc(crcs, n);
}

/* ArcadeRecomp: a game of its own in a ZIP named after a known set (homebrew that borrows "neodrift.zip"): the set's
   checksums are known and not one of its files is in the ZIP. It must not be shown under the known game's title */
bool cart_borrowed_name(const char *zip_path, const char *set)
{
    const CartLayout *L = find_layout(cart_canonical_set(set));
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (!L || !mz_zip_reader_init_file(&z, zip_path, 0)) return false;
    int known = 0, files = 0;
    bool any = false;
    for (int k = 0; k < L->count; k++) known += cart_loads[L->first + k].crc != 0;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z) && !any; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st) || st.m_is_directory) continue;
        files++;
        for (int k = 0; k < L->count && !any; k++) any = st.m_crc32 && cart_loads[L->first + k].crc == st.m_crc32;
    }
    mz_zip_reader_end(&z);
    return known && files && !any;
}

/* Kizuna's shared program ROM, in the two layouts used by ZIP and NeoBuilder. */
#define KIZUNA_P_SIZE 0x200000
#define KIZUNA_ZIP_P_CRC 0x75d2b3deu
#define KIZUNA_NEO_P_CRC 0x4b14a16fu

static bool kizuna_zip_program(uint64_t size, uint32_t crc)
{
    return size == KIZUNA_P_SIZE && crc == KIZUNA_ZIP_P_CRC;
}

static const char *cart_stem(const char *path, char stem[64])
{
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    const char *backslash = strrchr(base, '\\');
    if (backslash) base = backslash + 1;
    const char *dot = strrchr(base, '.');
    snprintf(stem, 64, "%.*s", dot ? (int)(dot - base) : (int)strlen(base), base);
    return cart_canonical_set(stem);
}

static Part *find_part(Part *pt, int np, const char *file)
{
    for (int i = 0; i < np; i++) if (!strcasecmp(pt[i].name, file)) return &pt[i];
    return NULL;
}
static Part *find_load(Part *pt, int np, const CartLoad *e)   /* name, otherwise CRC32 (different naming) */
{
    Part *p = find_part(pt, np, e->file);
    for (int i = 0; !p && e->crc && i < np; i++) if (pt[i].crc == e->crc) p = &pt[i];
    return p;
}

/* Fills P/C/V from the table; false (nothing assigned) if a file is missing or too short */
static bool apply_layout(const CartLayout *L, Part *pt, int np)
{
    for (int i = 0; i < L->count; i++) {
        const CartLoad *e = &cart_loads[L->first + i];
        Part *p = find_load(pt, np, e);
        if (!p || e->src + e->len > p->size) { port_log("cart: %s missing or too short - assigning by extension\n", e->file); return false; }
        uint32_t span = e->region == 1 ? (e->dst & ~1u) + 2 * e->len : e->region == 4 ? (e->dst & ~3u) + 2 * e->len : e->dst + e->len;
        if (span > L->size[e->region == 4 ? 0 : e->region]) { port_log("cart: load entry %s outside the region\n", e->file); return false; }
    }
    ng->prom = calloc(1, L->size[0]); ng->prom_size = L->size[0];
    ng->crom = calloc(1, L->size[1]); ng->crom_size = L->size[1];
    ng->vroma = calloc(1, L->size[2] ? L->size[2] : 1); ng->vroma_size = L->size[2];
    if (L->size[3]) { ng->vromb = calloc(1, L->size[3]); ng->vromb_size = L->size[3]; }
    else { ng->vromb = ng->vroma; ng->vromb_size = ng->vroma_size; }
    for (int i = 0; i < L->count; i++) {
        const CartLoad *e = &cart_loads[L->first + i];
        const uint8_t *d = find_load(pt, np, e)->data + e->src;
        switch (e->region) {
        case 0: for (uint32_t k = 0; k < e->len; k++) ng->prom[e->dst + (k ^ 1)] = d[k]; break;   /* word-swapped */
        case 4: for (uint32_t k = 0; k < e->len; k++) ng->prom[e->dst + ((k >> 1) << 2) + ((k & 1) ^ 1)] = d[k]; break;
        case 1: for (uint32_t k = 0; k < e->len; k++) ng->crom[(e->dst & ~1u) + 2 * k + (e->dst & 1)] = d[k]; break;
        case 2: memcpy(ng->vroma + e->dst, d, e->len); break;
        case 3: memcpy(ng->vromb + e->dst, d, e->len); break;
        }
    }
    return true;
}

static bool header_ok(const uint8_t *p, size_t n)
{
    return n >= 0x108 && !memcmp(p + 0x100, "NEO-GEO", 7);
}

static uint8_t *concat(Part *pt, int np, int kind, uint32_t *size)
{
    size_t tot = 0;
    for (int i = 0; i < np; i++) if (pt[i].kind == kind) tot += pt[i].size;
    if (!tot) { *size = 0; return NULL; }
    uint8_t *d = malloc(tot), *w = d;
    for (int i = 0; i < np; i++) if (pt[i].kind == kind) { memcpy(w, pt[i].data, pt[i].size); w += pt[i].size; }
    *size = (uint32_t)tot;
    return d;
}

static bool is_neo(const char *path)
{
    size_t n = strlen(path);
    return n > 4 && !strcasecmp(path + n - 4, ".neo");
}
static bool neo_header(FILE *f, uint32_t sz[6], uint32_t *ngh, char *name);

typedef struct { const char *name, *parent, *year, *maker, *title; } CartTitle;
#include "cart_titles.inc"

/* Library view: metadata of a set (MAME GAME() line); NULL if unknown. */
const char *cart_title(const char *set, const char **year, const char **maker)
{
    set = cart_canonical_set(set);
    for (size_t i = 0; i < sizeof cart_titles / sizeof cart_titles[0]; i++)
        if (!strcasecmp(cart_titles[i].name, set)) {
            if (year) *year = cart_titles[i].year;
            if (maker) *maker = cart_titles[i].maker;
            return cart_titles[i].title;
        }
    return NULL;
}

/* Library view: cheap check whether a ZIP is a Neo Geo cartridge set (central directory only, nothing is
 * unpacked): known MAME layout, or at least one P-ROM and one C-ROM file. BIOS archives are rejected. */
/* Title fields of a .neo header (as written by NeoBuilder): name and manufacturer, trailing
   blanks removed (empty when the header leaves them out), and the year (0 when not given). */
bool cart_neo_info(const char *path, char name[34], char maker[18], unsigned *year)
{
    FILE *f = plat_fopen(path, "rb");
    uint8_t h[0x5E];
    bool ok = f && fread(h, 1, sizeof h, f) == sizeof h && !memcmp(h, "NEO\1", 4);
    if (f) fclose(f);
    if (!ok) return false;
    memcpy(name, h + 0x2C, 33); name[33] = 0;
    memcpy(maker, h + 0x4D, 17); maker[17] = 0;
    char *fields[2] = { name, maker };
    for (int k = 0; k < 2; k++) {
        char *s = fields[k];
        for (char *c = s; *c; c++) if ((unsigned char)*c < 0x20) *c = ' ';
        size_t n = strlen(s);
        while (n && s[n - 1] == ' ') s[--n] = 0;
    }
    *year = h[0x1C] | h[0x1D] << 8 | h[0x1E] << 16 | (uint32_t)h[0x1F] << 24;
    return true;
}

bool cart_probe(const char *zip_path, bool *kizuna)
{
    *kizuna = false;
    if (is_neo(zip_path)) {
        FILE *f = plat_fopen(zip_path, "rb");
        uint32_t sz[6], ngh;
        bool ok = f && neo_header(f, sz, &ngh, NULL);
        if (ok && ngh == 0x216 && sz[0] == KIZUNA_P_SIZE) {
            uint8_t buf[8192];
            mz_ulong crc = MZ_CRC32_INIT;
            size_t remaining = sz[0];
            while (remaining && fread(buf, 1, sizeof buf, f) == sizeof buf) {
                crc = mz_crc32(crc, buf, sizeof buf);
                remaining -= sizeof buf;
            }
            *kizuna = remaining == 0 && crc == KIZUNA_NEO_P_CRC;
        }
        if (f) fclose(f);
        return ok;
    }
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (!mz_zip_reader_init_file(&z, zip_path, 0)) return false;
    bool have_p = false, have_c = false, have_neo = false;
    uint32_t crcs[256];
    int nc = 0;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z); i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st) || st.m_is_directory) continue;
        *kizuna |= kizuna_zip_program(st.m_uncomp_size, st.m_crc32);
        if (nc < 256) crcs[nc++] = st.m_crc32;
        have_neo |= is_neo(st.m_filename);
        int num, k = classify(st.m_filename, &num);
        if (k == K_P && num >= 1) have_p = true;
        if (k == K_C) have_c = true;
    }
    mz_zip_reader_end(&z);
    char stem[64];
    const char *set = cart_stem(zip_path, stem);
    if (*kizuna) return true;
    if (!strcasecmp(set, "neogeo") || !strcasecmp(set, "neocdz") || !strcasecmp(set, "aes")) return false;
    /* (ArcadeRecomp: a download with a .neo in it, often beside the same game for other machines: not a set itself) */
    return find_layout(set) || (have_p && have_c && !have_neo) || layout_by_crc(crcs, nc);
}

bool cart_have_lo;   /* 000-lo.lo loaded from the set (video_init then keeps ng->zoomy) */
static char cart_set[64];
static bool cart_kizuna;
const char *cart_set_name(void) { return cart_set; }
const char *cart_settings_set(void)
{
    return cart_kizuna ? (ngl_ftc1b ? "kizuna4way" : "kizuna") : NULL;
}
static bool neo_load(const char *path, int four_player);
static bool cart_finish(const char *how);

bool cart_load(const char *zip_path, int four_player)
{
    if (is_neo(zip_path)) return neo_load(zip_path, four_player);
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (!mz_zip_reader_init_file(&z, zip_path, 0)) { port_log("cart: %s is not a readable ZIP\n", zip_path); return false; }
    Part pt[128]; int np = 0;
    char stem[64];
    const char *set = cart_stem(zip_path, stem);
    if (!find_layout(set) && !cart_prot_known(set)) {   /* ArcadeRecomp: a ZIP with a name of its own */
        const char *real = cart_identify(zip_path);
        if (real) { port_log("cart: %s is the set %s\n", set, real); set = real; }
    }
    /* FBNeo-style archives carry clone files in a folder named after the clone (jockeygp.zip:
       jockeygpa/008-epr_a.p1, issue #50): with files at the top level, a folder of another set is skipped */
    bool top = false;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z) && !top; i++) {
        mz_zip_archive_file_stat st;
        top = mz_zip_reader_file_stat(&z, i, &st) && !st.m_is_directory && !strchr(st.m_filename, '/');
    }
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z) && np < 128; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st) || st.m_is_directory) continue;
        const char *slash = strchr(st.m_filename, '/');
        if (top && slash && ((size_t)(slash - st.m_filename) != strlen(set) ||
                             strncasecmp(st.m_filename, set, strlen(set)))) continue;
        int num, k = classify(st.m_filename, &num);
        if (st.m_uncomp_size > 0x200000 * 8 + 1 && k == K_NONE) continue;
        Part *p = &pt[np];
        snprintf(p->name, sizeof p->name, "%s", st.m_filename);
        p->kind = k; p->num = num; p->crc = st.m_crc32;
        p->data = mz_zip_reader_extract_to_heap(&z, i, &p->size, 0);
        if (!p->data) { port_log("cart: cannot unpack %s\n", st.m_filename); continue; }
        np++;
    }
    mz_zip_reader_end(&z);
    qsort(pt, (size_t)np, sizeof *pt, cmp_part);

    for (int i = 0; i < np; i++) {
        if (!kizuna_zip_program(pt[i].size, pt[i].crc)) continue;
        bool board = four_player >= 0 ? four_player != 0 : cart_uses_ftc1b(set);
        set = board ? "kizuna4p" : "kizuna";
        cart_kizuna = true;
        ngl_ftc1b = board;
        break;
    }
    snprintf(cart_set, sizeof cart_set, "%s", set);
    bool ok = true, have_s = false, sma = false, known = cart_prot_known(set);
    for (int i = 0; i < np; i++) { have_s |= pt[i].kind == K_S; sma |= pt[i].kind == K_SMA; }
    if (known) have_s = true, sma = false;
    if (sma) { port_log("cart: SMA-protected set - not supported\n"); ok = false; }
    if (ok && !have_s) { port_log("cart: no S-ROM - an incomplete set, or a protected one that is not supported\n"); ok = false; }

    const CartLayout *lay = ok ? find_layout(set) : NULL;
    bool by_table = lay && apply_layout(lay, pt, np);
    if (ok && !by_table) {
        /* P-ROM: swap parts word-wise, swap the halves of a 2 MiB part if needed (header check) */
        for (int i = 0; i < np; i++) if (pt[i].kind == K_P) {
            uint8_t *d = pt[i].data; size_t n = pt[i].size;
            for (size_t k = 0; k + 1 < n; k += 2) { uint8_t t = d[k]; d[k] = d[k + 1]; d[k + 1] = t; }
        }
        ng->prom = concat(pt, np, K_P, &ng->prom_size);
        if (!ng->prom) { port_log("cart: no P-ROM\n"); ok = false; }
        else if (!header_ok(ng->prom, ng->prom_size)) {
            if (ng->prom_size >= 0x200000 && header_ok(ng->prom + 0x100000, ng->prom_size - 0x100000)) {
                uint8_t *t = malloc(0x100000);              /* first two MiB: swap halves */
                memcpy(t, ng->prom, 0x100000);
                memmove(ng->prom, ng->prom + 0x100000, 0x100000);
                memcpy(ng->prom + 0x100000, t, 0x100000);
                free(t);
                port_log("cart: P-ROM halves swapped (header check)\n");
            } else { port_log("cart: P-ROM without NEO-GEO header\n"); ok = false; }
        }
    }
    if (ok) {
        uint32_t s_size, m_size;
        uint8_t *s = concat(pt, np, K_S, &s_size);
        if (s && !known) {
            memset(ng->fix, 0, sizeof ng->fix);
            memcpy(ng->fix, s, s_size < sizeof ng->fix ? s_size : sizeof ng->fix);
            ng->fix_size = s_size < sizeof ng->fix ? s_size : sizeof ng->fix;
            if (s_size > sizeof ng->fix) port_log("cart: S-ROM %u KiB, only 512 KiB used\n", s_size >> 10);
        }
        free(s);
        ng->m1 = concat(pt, np, K_M, &m_size); ng->m1_size = m_size;
        if (!by_table) {
        ng->vroma = concat(pt, np, K_VA, &ng->vroma_size);
        ng->vromb = concat(pt, np, K_VB, &ng->vromb_size);
        if (!ng->vroma) {
            ng->vroma = concat(pt, np, K_V, &ng->vroma_size);
            ng->vromb = ng->vroma; ng->vromb_size = ng->vroma_size;
        }
        /* C-ROM: byte-interleave the pairs (c1,c2), (c3,c4) ... */
        size_t ctot = 0;
        for (int i = 0; i < np; i++) if (pt[i].kind == K_C) ctot += pt[i].size;
        ng->crom = calloc(1, ctot ? ctot : 1); ng->crom_size = (uint32_t)ctot;
        size_t at = 0;
        for (int i = 0; i + 1 < np; i++) {
            if (pt[i].kind != K_C || (pt[i].num & 1) == 0) continue;
            Part *a = &pt[i], *b = &pt[i + 1];
            if (b->kind != K_C || b->num != a->num + 1 || b->size != a->size) {
                port_log("cart: C-ROM pair for %s incomplete\n", a->name); ok = false; break;
            }
            for (size_t k = 0; k < a->size; k++) { ng->crom[at + 2 * k] = a->data[k]; ng->crom[at + 2 * k + 1] = b->data[k]; }
            at += a->size * 2;
        }
        }
        if (!ng->m1) { port_log("cart: no M1-ROM\n"); ok = false; }
    }
    if (ok && (by_table || known)) {                      /* decryption/protection (cart_prot.c), then the
                                                             header; a known set without a layout (jockeygp:
                                                             MAME fills its second P-ROM MiB) by extension */
        if (!ng->fix_size) ng->fix_size = 0x20000;
        cart_prot_load(set, false);
        if (!header_ok(ng->prom, ng->prom_size)) {
            port_log("cart: P-ROM without NEO-GEO header (table):");
            for (int k = 0; k < 16; k++) port_log(" %02x", ng->prom[0x100 + k]);
            port_log("\n");
            ok = false;
        }
    }
    Part *lo = find_part(pt, np, "000-lo.lo");          /* exact zoom table from the set (BIOS file) */
    if (ok && lo && lo->size >= sizeof ng->zoomy) { memcpy(ng->zoomy, lo->data, sizeof ng->zoomy); cart_have_lo = true; }
    for (int i = 0; i < np; i++) free(pt[i].data);
    if (!ok) return false;
    return cart_finish(by_table ? "MAME layout" : "layout by extension");
}

static bool cart_finish(const char *how)
{
    ng->sys = SYS_AES;
    ng->ngh = rd16(ng->prom + 0x108);
    memset(ng->ram, 0, sizeof ng->ram);
    memcpy(ng->ram, ng->prom, ng->prom_size < 0x100000 ? ng->prom_size : 0x100000);
    cart_set_bank(0);
    port_log("cart: %s, NGH %03x, P %u KiB, C %u KiB, V-A %u KiB, V-B %u KiB, M1 %u KiB\n", how, ng->ngh,
             ng->prom_size >> 10, ng->crom_size >> 10, ng->vroma_size >> 10,
             ng->vromb == ng->vroma ? 0 : ng->vromb_size >> 10, ng->m1_size >> 10);
    return true;
}

/* ArcadeRecomp, a helper of the wider view (side_helper.h): the cartridge the game has loaded, without what only the picture and the
   sound need. prom: decrypted and in order, it is only read */
void cart_guest(const char *set, uint8_t *prom, uint32_t size)
{
    snprintf(cart_set, sizeof cart_set, "%s", set);
    ng->prom = prom; ng->prom_size = size;
    ng->crom = ng->vroma = ng->vromb = NULL; ng->crom_size = ng->vroma_size = ng->vromb_size = 0;
    ng->m1 = calloc(1, 0x80000); ng->m1_size = 0x80000;
    cart_prot_load(set, true);
    cart_finish("a helper's");
}

/* ---------- .neo files ---------------------------------------------------------------------------------------
 * The data of a MAME file is put back together from the loaded regions (the inverse of apply_layout) and compared
 * with the CRC32 of the load table. Results are cached per (region, segments): most sets share their layout. */
typedef struct { uint8_t region; uint32_t src[8], dst[8], len[8]; int n; uint32_t crc; bool ok; } NeoCrc;
static NeoCrc neo_cache[256];
static int neo_ncache;

static bool region_byte(int region, uint32_t dst, uint32_t k, uint8_t *b)
{
    uint32_t a;
    switch (region) {
    case 0: a = dst + (k ^ 1); if (a >= ng->prom_size) return false; *b = ng->prom[a]; return true;
    case 4: a = dst + ((k >> 1) << 2) + ((k & 1) ^ 1); if (a >= ng->prom_size) return false; *b = ng->prom[a]; return true;
    case 1: a = (dst & ~1u) + 2 * k + (dst & 1); if (a >= ng->crom_size) return false; *b = ng->crom[a]; return true;
    case 2: a = dst + k; if (a >= ng->vroma_size) return false; *b = ng->vroma[a]; return true;
    case 3: a = dst + k; if (a >= ng->vromb_size || ng->vromb == ng->vroma) return false; *b = ng->vromb[a]; return true;
    }
    return false;
}

/* one MAME file of layout L (all its load entries); true if the loaded data has its CRC32 */
static bool neo_file_ok(const CartLayout *L, int first)
{
    const CartLoad *e0 = &cart_loads[L->first + first];
    NeoCrc c; memset(&c, 0, sizeof c);
    c.region = e0->region; c.crc = e0->crc;
    uint32_t size = 0;
    for (int i = first; i < L->count; i++) {
        const CartLoad *e = &cart_loads[L->first + i];
        if (strcmp(e->file, e0->file) || e->crc != e0->crc) continue;
        if (c.n == 8 || e->region != e0->region) return false;
        c.src[c.n] = e->src; c.dst[c.n] = e->dst; c.len[c.n] = e->len; c.n++;
        if (e->src + e->len > size) size = e->src + e->len;
    }
    for (int i = 0; i < neo_ncache; i++) {
        NeoCrc *x = &neo_cache[i];
        if (x->region == c.region && x->crc == c.crc && x->n == c.n && !memcmp(x->src, c.src, sizeof c.src) &&
            !memcmp(x->dst, c.dst, sizeof c.dst) && !memcmp(x->len, c.len, sizeof c.len)) return x->ok;
    }
    uint8_t *buf = calloc(1, size ? size : 1);
    bool ok = buf != NULL;
    for (int j = 0; ok && j < c.n; j++)
        for (uint32_t k = 0; k < c.len[j]; k++) if (!region_byte(c.region, c.dst[j], k, &buf[c.src[j] + k])) { ok = false; break; }
    c.ok = ok && (uint32_t)mz_crc32(MZ_CRC32_INIT, buf, size) == c.crc;
    free(buf);
    if (neo_ncache < (int)(sizeof neo_cache / sizeof *neo_cache)) neo_cache[neo_ncache++] = c;
    return c.ok;
}

/* bytes of the region an entry fills: [*a, *b) */
static void entry_span(const CartLoad *e, uint32_t *a, uint32_t *b)
{
    *a = e->region == 1 ? e->dst & ~1u : e->region == 4 ? e->dst & ~3u : e->dst;
    *b = *a + (e->region == 1 || e->region == 4 ? 2 * e->len : e->len);
}
/* a later entry of another file writes over entry i (a patch EPROM loaded over the program, rbff1a) */
static bool overwritten(const CartLayout *L, int i)
{
    const CartLoad *e = &cart_loads[L->first + i];
    uint32_t a, b, c, d;
    entry_span(e, &a, &b);
    int ra = e->region == 4 ? 0 : e->region;
    for (int k = i + 1; k < L->count; k++) {
        const CartLoad *x = &cart_loads[L->first + k];
        if ((x->region == 4 ? 0 : x->region) != ra || (!strcmp(x->file, e->file) && x->crc == e->crc)) continue;
        entry_span(x, &c, &d);
        if (c < b && a < d) return true;
    }
    return false;
}

/* all files of the given regions (bit mask) match; at least one file was checked */
static bool neo_layout_ok(const CartLayout *L, unsigned regions)
{
    int checked = 0;
    for (int i = 0; i < L->count; i++) {
        const CartLoad *e = &cart_loads[L->first + i];
        if (!(regions >> e->region & 1)) continue;
        bool seen = false;                          /* first entry of this file only */
        for (int j = 0; j < i && !seen; j++)
            seen = !strcmp(cart_loads[L->first + j].file, e->file) && cart_loads[L->first + j].crc == e->crc;
        if (seen) continue;
        bool over = false;                          /* not comparable if part of it was overwritten */
        for (int j = i; j < L->count && !over; j++)
            over = !strcmp(cart_loads[L->first + j].file, e->file) && cart_loads[L->first + j].crc == e->crc && overwritten(L, j);
        if (over) continue;
        if (!neo_file_ok(L, i)) return false;
        checked++;
    }
    return checked > 0;
}

/* sets whose P-ROM a MAME set holds encrypted (SMA, kof2002 type, PVC, kof98): the .neo file has it decrypted */
static const char *neo_by_ngh(uint32_t ngh)
{
    static const struct { uint16_t ngh; const char *set; } t[] = {
        { 0x242, "kof98" }, { 0x250, "mslugx" }, { 0x251, "kof99" }, { 0x253, "garou" }, { 0x256, "mslug3" },
        { 0x257, "kof2000" }, { 0x265, "kof2002" }, { 0x266, "matrim" }, { 0x268, "mslug5" }, { 0x269, "svc" },
        { 0x270, "samsho5" }, { 0x271, "kof2003" }, { 0x272, "samsh5sp" },
    };
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) if (t[i].ngh == ngh) return t[i].set;
    return NULL;
}

static uint32_t rd32le(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* reads the header of a .neo file: sizes P S M V1 V2 C, NGH; name (33 bytes) if name != NULL */
static bool neo_header(FILE *f, uint32_t sz[6], uint32_t *ngh, char *name)
{
    uint8_t h[4096];
    if (fread(h, 1, sizeof h, f) != sizeof h || memcmp(h, "NEO\1", 4)) return false;
    for (int k = 0; k < 6; k++) sz[k] = rd32le(h + 4 + 4 * k);
    *ngh = rd32le(h + 40);
    if (name) { memcpy(name, h + 44, 33); name[33] = 0; }
    return sz[0] >= 0x200 && sz[0] <= 0x1000000 && sz[1] <= 0x80000 && sz[2] <= 0x80000 && sz[2] &&
           sz[3] <= 0x4000000 && sz[4] <= 0x4000000 && sz[5] <= 0x8000000;
}

static uint8_t *read_part(FILE *f, uint32_t n)
{
    uint8_t *d = malloc(n ? n : 1);
    if (d && n && fread(d, 1, n, f) != n) { free(d); d = NULL; }
    return d;
}

static bool neo_load(const char *path, int four_player)
{
    FILE *f = plat_fopen(path, "rb");
    if (!f) { port_log("cart: cannot open %s\n", path); return false; }
    uint32_t sz[6], ngh; char name[34];
    if (!neo_header(f, sz, &ngh, name)) { fclose(f); port_log("cart: %s is not a .neo file\n", path); return false; }
    uint8_t *p = read_part(f, sz[0]), *s = read_part(f, sz[1]), *m = read_part(f, sz[2]);
    uint8_t *v1 = read_part(f, sz[3]), *v2 = sz[4] ? read_part(f, sz[4]) : NULL, *c = read_part(f, sz[5]);
    fclose(f);
    if (!p || !s || !m || !v1 || (sz[4] && !v2) || !c) {
        free(p); free(s); free(m); free(v1); free(v2); free(c);
        port_log("cart: %s is too short\n", path); return false;
    }
    bool kizuna = ngh == 0x216 && sz[0] == KIZUNA_P_SIZE && mz_crc32(MZ_CRC32_INIT, p, sz[0]) == KIZUNA_NEO_P_CRC;
    for (uint32_t k = 0; k + 1 < sz[0]; k += 2) { uint8_t t = p[k]; p[k] = p[k + 1]; p[k + 1] = t; }
    ng->prom = p; ng->prom_size = sz[0];
    memset(ng->fix, 0, sizeof ng->fix);
    memcpy(ng->fix, s, sz[1]); ng->fix_size = sz[1] ? sz[1] : 0x20000;
    free(s);
    ng->m1 = m; ng->m1_size = sz[2];
    ng->vroma = v1; ng->vroma_size = sz[3];
    if (v2) { ng->vromb = v2; ng->vromb_size = sz[4]; } else { ng->vromb = v1; ng->vromb_size = sz[3]; }
    ng->crom = c; ng->crom_size = sz[5];

    /* the MAME set: P-ROM files first, then C and V among those (sets that differ only there, e.g. kof97k) */
    const CartLayout *best = NULL, *p_only = NULL;
    neo_ncache = 0;
    for (size_t i = 0; i < sizeof cart_layouts / sizeof *cart_layouts && !best; i++) {
        const CartLayout *L = &cart_layouts[i];
        if (!neo_layout_ok(L, 1u << 0 | 1u << 4)) continue;
        if (!p_only) p_only = L;
        if (neo_layout_ok(L, 1u << 1 | 1u << 2 | 1u << 3)) best = L;
    }
    const char *set = best ? best->name : p_only ? p_only->name : neo_by_ngh(ngh);
    if (kizuna) {
        char stem[64];
        cart_kizuna = true;
        ngl_ftc1b = four_player >= 0 ? four_player != 0 : cart_uses_ftc1b(cart_stem(path, stem));
        set = ngl_ftc1b ? "kizuna4p" : "kizuna";
    }
    if (set) snprintf(cart_set, sizeof cart_set, "%s", set);
    else {                                          /* unknown (homebrew, hack): the file name */
        const char *b = strrchr(path, '/'); b = b ? b + 1 : path;
        const char *b2 = strrchr(b, '\\'); if (b2) b = b2 + 1;
        snprintf(cart_set, sizeof cart_set, "%.*s", (int)(strlen(b) - 4), b);
    }
    port_log("cart: .neo \"%s\", NGH %03x: set %s (%s)\n", name, ngh, cart_set,
             best ? "all files match" : p_only ? "P-ROM matches" : set ? "by NGH" : "unknown");
    if (set) cart_prot_load(cart_set, true);
    if (!header_ok(ng->prom, ng->prom_size)) { port_log("cart: P-ROM without NEO-GEO header\n"); return false; }
    return cart_finish(".neo file");
}

/* bank window $200000-$2FFFFF: for P-ROMs > 1 MiB bank n = offset $100000 + n * 1 MiB */
uint32_t cart_bank_offset(void)
{
    return ng->prom_size <= 0x100000 ? 0 : ng->prom_bank_base;
}

/* standard bank register ($2FFFF0): bank n = offset $100000 + n * 1 MiB, repeated like the address decoding */
void cart_set_bank_base(uint32_t base)
{
    ng->prom_bank_base = base;
    recomp_bank_changed();
}

uint32_t cart_standard_bank_base(uint32_t n)
{
    uint32_t banked = ng->prom_size > 0x100000 ? ng->prom_size - 0x100000 : 0x100000;
    return 0x100000 + (n * 0x100000) % (banked < 0x100000 ? 0x100000 : banked);
}

void cart_bank_name(uint32_t base, char *name, size_t size)
{
    if (!(base & 0xFFFFF)) snprintf(name, size, "BANK%u", (base - 0x100000) >> 20);
    else snprintf(name, size, "BANKX%06x", base);
}

void cart_set_bank(uint32_t n)
{
    ng->prom_bank = n;
    cart_set_bank_base(cart_standard_bank_base(n));
}

/* Cache and state identity: the same P-ROM can run on two different boards. */
uint32_t cart_id(void)
{
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < ng->prom_size; i++) { h ^= ng->prom[i]; h *= 16777619u; }
    if (ngl_ftc1b) h = (h ^ 1u) * 16777619u;
    return h;
}
