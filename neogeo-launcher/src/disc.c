/* Disc access for Neo Geo CD images: CHD (libchdr), CUE sheets (BIN, ISO, MP3 and WAV files), single ISO/BIN
 * images and ZIP archives holding one of these. Track 1 = MODE1 with ISO9660, further
 * tracks = CD-DA. Internally the image's "physical frames" are used (2352 bytes per frame). */
#include "ngcd.h"
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <libchdr/chd.h>
#include "platform.h"
#include "miniz.h"
#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "dr_mp3.h"

#define RAW 2352
#define MAX_TRACKS 99

/* source */
static chd_file *chd;
static uint8_t *hunkbuf;
static uint32_t hunk_bytes, frames_per_hunk, cached_hunk = 0xFFFFFFFF;

/* CUE sheets, ISO files and ZIP archives: a virtual disc whose "physical frames" are disc positions. Each track
   reads from one source file: raw sectors (2352 or 2048 bytes) or an audio file (MP3, WAV) that is decoded
   when it plays. Frames outside every track (pregaps not in a file) read as silence. */
enum { SRC_BIN, SRC_MP3, SRC_WAV };
typedef struct {
    FILE *f;                     /* file on disk, or */
    uint8_t *mem; size_t size;   /* file bytes in memory (ZIP entry, or audio file) */
    int kind;
    uint32_t frames;             /* length in CD frames */
    uint32_t wav_data, wav_bytes;/* WAV: data chunk */
    int16_t *pcm;                /* decoded audio, frames * 588 stereo samples */
} Src;
#define MAX_SRC (MAX_TRACKS + 1)
static Src src[MAX_SRC];
static int nsrc, decoded_src = -1;
static int track_src[MAX_TRACKS + 2];
static uint32_t track_off[MAX_TRACKS + 2];   /* first frame of the track in its source */
static int track_sector[MAX_TRACKS + 2];     /* bytes per frame in the source (BIN) */

/* tracks: physical start (INDEX 01) and length in frames */
static int ntracks;
static uint32_t track_start[MAX_TRACKS + 2], track_len[MAX_TRACKS + 2];
static uint32_t track_lba[MAX_TRACKS + 2];   /* disc positions, without CHD hunk padding */
static bool track_audio[MAX_TRACKS + 2];

typedef struct { char name[16]; uint32_t lba, size; } DirEnt;
static DirEnt *dir;
static int ndir, dircap;
static uint32_t root_lba, root_size;

/* ---------- sources ---------------------------------------------------- */
static bool src_read(Src *s, uint64_t off, void *dst, size_t n)
{
    if (s->mem) {
        if (off > s->size || n > s->size - off) return false;
        memcpy(dst, s->mem + off, n);
        return true;
    }
#ifdef _WIN32
    if (_fseeki64(s->f, (long long)off, SEEK_SET)) return false;
#else
    if (fseeko(s->f, (off_t)off, SEEK_SET)) return false;
#endif
    return fread(dst, 1, n, s->f) == n;
}

static uint64_t src_size(Src *s)
{
    if (s->mem) return s->size;
#ifdef _WIN32
    if (_fseeki64(s->f, 0, SEEK_END)) return 0;
    long long n = _ftelli64(s->f);
#else
    if (fseeko(s->f, 0, SEEK_END)) return 0;
    long long n = (long long)ftello(s->f);
#endif
    return n > 0 ? (uint64_t)n : 0;
}

static bool src_load(Src *s)     /* audio files are decoded from memory */
{
    if (s->mem) return true;
    uint64_t n = src_size(s);
    if (!n || n > 0x40000000u || !(s->mem = malloc((size_t)n))) return false;
    s->size = (size_t)n;
    if (!src_read(&(Src){ .f = s->f }, 0, s->mem, s->size)) { free(s->mem); s->mem = NULL; return false; }
    fclose(s->f);
    s->f = NULL;
    return true;
}

static uint32_t rd32le(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* WAV: 16-bit stereo 44.1 kHz PCM only (the CD-DA format) */
static bool wav_parse(Src *s)
{
    if (!src_load(s) || s->size < 12 || memcmp(s->mem, "RIFF", 4) || memcmp(s->mem + 8, "WAVE", 4)) return false;
    bool fmt_ok = false;
    for (size_t pos = 12; pos + 8 <= s->size;) {
        uint32_t len = rd32le(s->mem + pos + 4);
        const uint8_t *c = s->mem + pos + 8;
        if (!memcmp(s->mem + pos, "fmt ", 4) && len >= 16)
            fmt_ok = (c[0] | c[1] << 8) == 1 && (c[2] | c[3] << 8) == 2 && rd32le(c + 4) == 44100 && (c[14] | c[15] << 8) == 16;
        else if (!memcmp(s->mem + pos, "data", 4)) {
            if (!fmt_ok) return false;
            s->wav_data = (uint32_t)(pos + 8);
            s->wav_bytes = len <= s->size - s->wav_data ? len : (uint32_t)(s->size - s->wav_data);
            s->frames = (s->wav_bytes + RAW - 1) / RAW;
            return true;
        }
        pos += 8 + (size_t)len + (len & 1);
    }
    return false;
}

static bool mp3_open(Src *s, drmp3 *mp3)
{
    if (!src_load(s) || !drmp3_init_memory(mp3, s->mem, s->size, NULL)) return false;
    if (mp3->channels < 1 || mp3->channels > 2 || !mp3->sampleRate) { drmp3_uninit(mp3); return false; }
    return true;
}

static bool mp3_length(Src *s)
{
    drmp3 mp3;
    if (!mp3_open(s, &mp3)) return false;
    uint64_t n = drmp3_get_pcm_frame_count(&mp3);
    uint64_t at44 = n * 44100 / mp3.sampleRate;
    drmp3_uninit(&mp3);
    if (!n || at44 > 0xFFFFFFFFull * 588 / 2) return false;
    s->frames = (uint32_t)((at44 + 587) / 588);
    return true;
}

/* decodes one MP3 source to 44.1 kHz stereo; only one decoded track is kept */
static bool mp3_decode(int i)
{
    if (decoded_src == i) return true;
    if (decoded_src >= 0) { free(src[decoded_src].pcm); src[decoded_src].pcm = NULL; decoded_src = -1; }
    Src *s = &src[i];
    drmp3 mp3;
    if (!mp3_open(s, &mp3)) return false;
    uint64_t n = drmp3_get_pcm_frame_count(&mp3);
    drmp3_seek_to_pcm_frame(&mp3, 0);
    int16_t *raw = malloc((size_t)n * mp3.channels * sizeof *raw + 16);
    s->pcm = calloc((size_t)s->frames * 588 * 2, sizeof *s->pcm);
    if (!raw || !s->pcm) { free(raw); free(s->pcm); s->pcm = NULL; drmp3_uninit(&mp3); return false; }
    n = drmp3_read_pcm_frames_s16(&mp3, n, raw);
    uint64_t out = (uint64_t)s->frames * 588;
    for (uint64_t k = 0; k < out; k++) {
        uint64_t from = k * mp3.sampleRate / 44100;   /* nearest earlier sample for other rates */
        if (from >= n) break;
        int16_t l = raw[from * mp3.channels], r = raw[from * mp3.channels + mp3.channels - 1];
        s->pcm[k * 2] = l;
        s->pcm[k * 2 + 1] = r;
    }
    free(raw);
    drmp3_uninit(&mp3);
    decoded_src = i;
    return true;
}

/* ---------- raw access ------------------------------------------------- */
static bool read_frame(uint32_t frame, uint8_t *out /* 2352 */)
{
    if (chd) {
        uint32_t h = frame / frames_per_hunk;
        if (h != cached_hunk) {
            if (chd_read(chd, h, hunkbuf) != CHDERR_NONE) return false;
            cached_hunk = h;
        }
        memcpy(out, hunkbuf + (frame % frames_per_hunk) * (RAW + 96), RAW);
        return true;
    }
    memset(out, 0, RAW);
    for (int t = 1; t <= ntracks; t++) {
        if (frame < track_start[t] || frame - track_start[t] >= track_len[t]) continue;
        int i = track_src[t];
        Src *s = &src[i];
        uint32_t rel = frame - track_start[t] + track_off[t];
        if (s->kind == SRC_BIN) {
            if (track_sector[t] == 2048) return src_read(s, (uint64_t)rel * 2048, out + 16, 2048);
            return src_read(s, (uint64_t)rel * RAW, out, RAW);
        }
        if (s->kind == SRC_WAV) {
            uint64_t off = (uint64_t)rel * RAW;
            if (off >= s->wav_bytes) return true;
            size_t n = s->wav_bytes - off < RAW ? (size_t)(s->wav_bytes - off) : RAW;
            memcpy(out, s->mem + s->wav_data + off, n);
            return true;
        }
        if (!mp3_decode(i)) return false;
        const int16_t *p = s->pcm + (size_t)rel * 588 * 2;
        for (int k = 0; k < 588 * 2; k++) { out[k * 2] = (uint8_t)p[k]; out[k * 2 + 1] = (uint8_t)(p[k] >> 8); }
        return true;
    }
    return true;                                  /* pregap: silence */
}

bool disc_read_sector(uint32_t lba, uint8_t *out /* 2048 */)
{
    uint8_t f[RAW];
    if (lba >= track_len[1] || !read_frame(track_start[1] + lba, f)) return false;
    memcpy(out, f + 16, 2048);
    return true;
}

/* ---------- CUE sheets --------------------------------------------------- */
static uint32_t msf_to_lba(int m, int s, int f) { return (uint32_t)((m * 60 + s) * 75 + f); }

/* where the files of a CUE sheet come from: a folder, or a ZIP archive */
static mz_zip_archive zip;
static bool zip_open;
static char base_dir[1024];

static bool ends_with(const char *s, const char *ext)
{
    size_t l = strlen(s), e = strlen(ext);
    return l >= e && !strcasecmp(s + l - e, ext);
}

static int add_source(const char *name, int kind)
{
    if (nsrc >= MAX_SRC) return -1;
    Src *s = &src[nsrc];
    memset(s, 0, sizeof *s);
    s->kind = kind;
    char path[2048];
    snprintf(path, sizeof path, "%s%s", base_dir, name);
    if (zip_open) {
        int idx = mz_zip_reader_locate_file(&zip, path, NULL, 0);
        if (idx < 0) {                    /* case differences: compare names without case */
            for (mz_uint k = 0; k < mz_zip_reader_get_num_files(&zip) && idx < 0; k++) {
                char n[1024];
                mz_zip_reader_get_filename(&zip, k, n, sizeof n);
                if (!strcasecmp(n, path)) idx = (int)k;
            }
        }
        if (idx < 0 || !(s->mem = mz_zip_reader_extract_to_heap(&zip, (mz_uint)idx, &s->size, 0))) return -1;
    } else if (!(s->f = plat_fopen(path, "rb"))) return -1;
    return nsrc++;
}

static bool parse_cue(const char *text)
{
    int file = -1, kind = SRC_BIN, cur = 0;
    int t_file[MAX_TRACKS + 2] = { 0 };
    uint32_t t_index[MAX_TRACKS + 2] = { 0 }, t_pregap[MAX_TRACKS + 2] = { 0 };
    bool t_has_index[MAX_TRACKS + 2] = { false };
    const char *p = text;
    while (*p) {
        char line[1024];
        size_t n = strcspn(p, "\r\n");
        snprintf(line, sizeof line, "%.*s", (int)(n < sizeof line - 1 ? n : sizeof line - 1), p);
        p += n;
        while (*p == '\r' || *p == '\n') p++;
        char *l = line;
        while (isspace((unsigned char)*l)) l++;
        if (!strncasecmp(l, "FILE", 4) && isspace((unsigned char)l[4])) {
            char name[1024];
            l += 4;
            while (isspace((unsigned char)*l)) l++;
            char *end;
            if (*l == '"') { l++; end = strchr(l, '"'); }
            else end = strpbrk(l, " \t");
            if (!end) return false;
            snprintf(name, sizeof name, "%.*s", (int)(end - l), l);
            const char *type = end + 1;
            kind = ends_with(name, ".mp3") || strstr(type, "MP3") ? SRC_MP3 :
                   ends_with(name, ".wav") ? SRC_WAV : SRC_BIN;
            if ((file = add_source(name, kind)) < 0) { port_log("disc: cannot open %s\n", name); return false; }
        } else if (!strncasecmp(l, "TRACK", 5)) {
            cur = atoi(l + 5);
            if (cur < 1 || cur > MAX_TRACKS || file < 0) return false;
            track_audio[cur] = strstr(l, "AUDIO") != NULL;
            track_sector[cur] = strstr(l, "/2048") ? 2048 : RAW;
            t_file[cur] = file;
            if (cur > ntracks) ntracks = cur;
        } else if (!strncasecmp(l, "PREGAP", 6) && cur > 0) {
            int m, s, fr;
            if (sscanf(l + 6, "%d:%d:%d", &m, &s, &fr) == 3) t_pregap[cur] = msf_to_lba(m, s, fr);
        } else if (!strncasecmp(l, "INDEX 01", 8) && cur > 0) {
            int m, s, fr;
            if (sscanf(l + 8, "%d:%d:%d", &m, &s, &fr) == 3) { t_index[cur] = msf_to_lba(m, s, fr); t_has_index[cur] = true; }
        }
    }
    if (!ntracks) return false;
    /* file lengths in frames */
    for (int i = 0; i < nsrc; i++) {
        Src *s = &src[i];
        if (s->kind == SRC_MP3 && !mp3_length(s)) return false;
        if (s->kind == SRC_WAV && !wav_parse(s)) return false;
        if (s->kind == SRC_BIN) {
            int sector = RAW;
            for (int t = 1; t <= ntracks; t++) if (t_file[t] == i) { sector = track_sector[t]; break; }
            s->frames = (uint32_t)(src_size(s) / (uint64_t)sector);
        }
    }
    /* disc positions: files follow each other, PREGAP adds silence before INDEX 01 */
    uint32_t base = 0, shift = 0;
    int last_file = -1;
    for (int t = 1; t <= ntracks; t++) {
        if (!t_has_index[t]) return false;
        int f = t_file[t];
        if (f != last_file) {
            if (last_file >= 0) base += shift + src[last_file].frames;
            shift = 0;
            last_file = f;
        }
        shift += t_pregap[t];
        uint32_t end = t < ntracks && t_file[t + 1] == f ? t_index[t + 1] : src[f].frames;
        if (end <= t_index[t]) return false;
        track_src[t] = f;
        track_off[t] = t_index[t];
        track_start[t] = track_lba[t] = base + shift + t_index[t];
        track_len[t] = end - t_index[t];
    }
    return true;
}

static void set_base_dir(const char *path)
{
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    const char *bs = strrchr(path, '\\');
    if (bs && (!slash || bs > slash)) slash = bs;
#endif
    size_t dl = slash ? (size_t)(slash - path + 1) : 0;
    snprintf(base_dir, sizeof base_dir, "%.*s", (int)dl, path);
}

static bool open_cue(const char *path)
{
    FILE *f = plat_fopen(path, "rb");
    if (!f) return false;
    static char text[65536];
    size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = 0;
    set_base_dir(path);
    return parse_cue(text);
}

/* a single data file: .iso (2048-byte sectors) or a raw 2352-byte image */
static bool open_single(const char *name, int sector)
{
    int i = add_source(name, SRC_BIN);
    if (i < 0) return false;
    ntracks = 1;
    track_src[1] = i;
    track_sector[1] = sector;
    track_len[1] = (uint32_t)(src_size(&src[i]) / (uint64_t)sector);
    return track_len[1] > 0;
}

/* the first .cue (or else .iso) entry of a ZIP archive */
static bool zip_find(const char *ext, char *name, size_t size)
{
    for (mz_uint k = 0; k < mz_zip_reader_get_num_files(&zip); k++) {
        mz_zip_reader_get_filename(&zip, k, name, (mz_uint)size);
        if (ends_with(name, ext) && !mz_zip_reader_is_file_a_directory(&zip, k)) return true;
    }
    return false;
}

static FILE *zip_file;
static bool open_zip_archive(const char *path)
{
    memset(&zip, 0, sizeof zip);
    if (!(zip_file = plat_fopen(path, "rb"))) return false;
    if (!mz_zip_reader_init_cfile(&zip, zip_file, 0, 0)) { fclose(zip_file); zip_file = NULL; return false; }
    zip_open = true;
    return true;
}

static void close_zip_archive(void)
{
    if (!zip_open) return;
    mz_zip_reader_end(&zip);
    fclose(zip_file);
    zip_file = NULL;
    zip_open = false;
}

bool disc_archive_is_cd(const char *path, char *title, size_t size)
{
    if (!ends_with(path, ".zip") || !open_zip_archive(path)) return false;
    char name[1024];
    bool cd = zip_find(".cue", name, sizeof name) || zip_find(".iso", name, sizeof name);
    close_zip_archive();
    if (cd && title && size) {                    /* the image's file name without folder and extension */
        const char *b = strrchr(name, '/');
        b = b ? b + 1 : name;
        size_t n = strlen(b) - 4;
        snprintf(title, size, "%.*s", (int)n, b);
    }
    return cd;
}

static bool open_zip(const char *path)
{
    if (!open_zip_archive(path)) return false;
    char name[1024];
    bool ok = false;
    if (zip_find(".cue", name, sizeof name)) {
        size_t n = 0;
        char *text = mz_zip_reader_extract_file_to_heap(&zip, name, &n, 0);
        if (text) {
            char *t = realloc(text, n + 1);
            if (t) {
                t[n] = 0;
                set_base_dir(name);
                ok = parse_cue(t);
                text = t;
            }
            free(text);
        }
    } else if (zip_find(".iso", name, sizeof name)) {
        base_dir[0] = 0;
        ok = open_single(name, 2048);
    }
    close_zip_archive();                          /* every source is in memory now */
    return ok;
}

/* ---------- CHD ---------------------------------------------------------- */
static bool open_chd(const char *path)
{
    if (chd_open(path, CHD_OPEN_READ, NULL, &chd) != CHDERR_NONE) { chd = NULL; return false; }
    const chd_header *h = chd_get_header(chd);
    hunk_bytes = h->hunkbytes;
    frames_per_hunk = hunk_bytes / (RAW + 96);
    hunkbuf = malloc(hunk_bytes);

    uint32_t phys = 0, lba = 0;
    for (int idx = 0; idx < MAX_TRACKS; idx++) {
        char meta[256];
        uint32_t len = 0;
        if (chd_get_metadata(chd, CDROM_TRACK_METADATA2_TAG, (uint32_t)idx, meta, sizeof meta - 1, &len, NULL, NULL) != CHDERR_NONE &&
            chd_get_metadata(chd, CDROM_TRACK_METADATA_TAG, (uint32_t)idx, meta, sizeof meta - 1, &len, NULL, NULL) != CHDERR_NONE)
            break;
        meta[len < sizeof meta ? len : sizeof meta - 1] = 0;
        int tn = 0, frames = 0, pregap = 0;
        char type[32] = "", pgtype[32] = "";
        const char *p;
        if ((p = strstr(meta, "TRACK:"))) tn = atoi(p + 6);
        if ((p = strstr(meta, "FRAMES:"))) frames = atoi(p + 7);
        if ((p = strstr(meta, "PREGAP:"))) pregap = atoi(p + 7);
        if ((p = strstr(meta, " TYPE:"))) sscanf(p + 6, "%31s", type);
        if ((p = strstr(meta, "PGTYPE:"))) sscanf(p + 7, "%31s", pgtype);
        if (tn != idx + 1 || frames <= 0 || pregap < 0) return false;
        int in_image_pregap = (pgtype[0] == 'V') ? pregap : 0;   /* pregap is in the image */
        uint32_t padded = ((uint32_t)frames + 3) & ~3u;
        if (in_image_pregap >= frames || padded > UINT32_MAX - phys ||
            (uint64_t)lba + pregap + frames - in_image_pregap > UINT32_MAX) return false;
        track_start[tn] = phys + (uint32_t)in_image_pregap;
        track_lba[tn] = lba + (uint32_t)pregap;
        track_len[tn] = (uint32_t)(frames - in_image_pregap);
        track_audio[tn] = !strcmp(type, "AUDIO");
        if (tn > ntracks) ntracks = tn;
        phys += padded;                                           /* tracks padded to 4 frames */
        lba = track_lba[tn] + track_len[tn];
    }
    return ntracks > 0;
}

/* ---------- ISO9660 ------------------------------------------------------ */
static void read_root_dir(void)
{
    uint8_t s[2048];
    if (!disc_read_sector(16, s) || memcmp(s + 1, "CD001", 5)) {
        port_log("error: no ISO9660 in track 1\n");
        return;
    }
    root_lba = s[156 + 2] | s[156 + 3] << 8 | s[156 + 4] << 16 | (uint32_t)s[156 + 5] << 24;
    root_size = s[156 + 10] | s[156 + 11] << 8 | s[156 + 12] << 16 | (uint32_t)s[156 + 13] << 24;
    uint32_t sectors = root_size / 2048 + (root_size % 2048 != 0);
    if (root_lba > track_len[1] || sectors > track_len[1] - root_lba) return;
    for (uint32_t sector = 0; sector < sectors; sector++) {
        if (!disc_read_sector(root_lba + sector, s)) break;
        for (int pos = 0; pos < 2048;) {
            int len = s[pos];
            if (len < 34 || len > 2048 - pos) break;
            uint8_t *r = s + pos;
            int nlen = r[32];
            if (!(r[25] & 2) && nlen > 1 && nlen <= len - 33) {
                if (ndir == dircap) { dircap = dircap ? dircap * 2 : 256; dir = realloc(dir, (size_t)dircap * sizeof *dir); }
                DirEnt *e = &dir[ndir++];
                int k = 0;
                for (; k < nlen && k < 15 && r[33 + k] != ';'; k++) e->name[k] = (char)r[33 + k];
                e->name[k] = 0;
                e->lba = r[2] | r[3] << 8 | r[4] << 16 | (uint32_t)r[5] << 24;
                e->size = r[10] | r[11] << 8 | r[12] << 16 | (uint32_t)r[13] << 24;
            }
            pos += len;
        }
    }
}

bool disc_open(const char *path)
{
    bool ok;
    if (ends_with(path, ".chd")) ok = open_chd(path);
    else if (ends_with(path, ".cue")) ok = open_cue(path);
    else if (ends_with(path, ".zip")) ok = open_zip(path);
    else {
        set_base_dir(path);
        ok = open_single(path + strlen(base_dir), ends_with(path, ".iso") ? 2048 : RAW);
    }
    if (!ok) { port_log("cannot open %s\n", path); return false; }
    read_root_dir();
    port_log("Disc: %d tracks, %d files (%s)\n", ntracks, ndir, chd ? "CHD" : "image");
    return ndir > 0;
}

int disc_file_count(void) { return ndir; }
const char *disc_file_name(int i) { return i >= 0 && i < ndir ? dir[i].name : NULL; }

static DirEnt *find(const char *name)
{
    for (int i = 0; i < ndir; i++)
        if (!strcasecmp(dir[i].name, name)) return &dir[i];
    return NULL;
}

long disc_file_size(const char *name)
{
    DirEnt *e = find(name);
    return e ? (long)e->size : -1;
}

long disc_read_file(const char *name, uint8_t *dst, long max)
{
    DirEnt *e = find(name);
    if (!e) return -1;
    uint8_t s[2048];
    long n = e->size < (uint32_t)max ? (long)e->size : max;
    for (long off = 0; off < n; off += 2048) {
        if (!disc_read_sector(e->lba + (uint32_t)(off / 2048), s)) return -1;
        long c = n - off < 2048 ? n - off : 2048;
        memcpy(dst + off, s, (size_t)c);
    }
    return n;
}

int disc_track_count(void) { return ntracks; }

void disc_root_info(uint32_t *lba, uint32_t *sectors)
{
    *lba = root_lba;
    *sectors = root_size / 2048 + (root_size % 2048 != 0);
}
uint32_t disc_track_lba(int track)
{
    if (!ntracks || track < 1 || track > ntracks + 1) return 0;
    if (track > ntracks) return track_lba[ntracks] + track_len[ntracks];
    return track_lba[track];
}

bool disc_track_info(int t, uint32_t *lba, uint32_t *frames)
{
    if (t < 1 || t > ntracks || !track_audio[t]) return false;
    *lba = track_start[t];
    *frames = track_len[t];
    return true;
}

/* Reads nframes CD-DA frames from physical frame lba as 16-bit LE stereo. */
size_t disc_read_audio(uint32_t lba, uint32_t nframes, int16_t *out)
{
    uint8_t f[RAW];
    size_t got = 0;
    for (uint32_t i = 0; i < nframes; i++) {
        if (!read_frame(lba + i, f)) break;
        uint8_t *o = (uint8_t *)out + i * RAW;
        if (chd)   /* CHD stores CD-DA big endian */
            for (int k = 0; k < RAW; k += 2) { o[k] = f[k + 1]; o[k + 1] = f[k]; }
        else
            memcpy(o, f, RAW);
        got++;
    }
    return got;
}

/* disc id (for cache paths): FNV-1a over sectors 16..79 of track 1 */
uint32_t disc_id(void)
{
    uint32_t h = 2166136261u;
    uint8_t s[2048];
    for (uint32_t i = 16; i < 80; i++) {
        if (!disc_read_sector(i, s)) break;
        for (int k = 0; k < 2048; k++) { h ^= s[k]; h *= 16777619u; }
    }
    return h;
}
