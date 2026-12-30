// SPDX-License-Identifier: GPL-3.0-only
#include "ag_bios.h"
#include "ag_engines.h"
#include "ag_machines.h"
#include "ag_paths.h"
#include "miniz.h"
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

namespace ag::bios {
namespace fs = std::filesystem;
/* The sizes and checksums are the ones the engines themselves know their files by (the place is named at each). */
const std::vector<File> all = {
    /* Gearcoleco, src/Adam.cpp: "OS-7" */
    { "coleco", "colecovision.rom", 8192, 0x3aa93ef3, true, "ColecoVision BIOS" },
    /* a free one that takes its place (ColecoJam BIOS 4, MIT licence): the engine takes any, and says so in its log.
       Of several lines with one name the upper one is the better file: it is not given up for a lower one */
    { "coleco", "colecovision.rom", 8192, 0x5b26d420, true, "ColecoJam BIOS, a free one for the ColecoVision" },
    /* vecx: the three it was built with before (bios/system.bin, fast.bin, skip.bin); scripts/cores/vecx */
    { "vectrex", "vectrex.bin", 8192, 0xba13fb57, true, "Vectrex system ROM" },
    { "vectrex", "vectrex.bin", 8192, 0xa6e4dac4, true, "Vectrex system ROM" },
    { "vectrex", "vectrex.bin", 8192, 0x9bfab37d, true, "Vectrex system ROM" },
    /* Handy, lynx/system.cpp: without it the engine starts the game itself */
    { "lynx", "lynxboot.img", 512, 0x0d973c9d, false, "Atari Lynx boot ROM" },
    /* BlastEm, 32x.c and libblastem.c: the three of the 32X (MAME 0.289 knows them by the same sizes and checksums) */
    { "32x", "32X_M_BIOS.bin", 2048, 0xdd9c46b8, true, "32X BIOS" },
    { "32x", "32X_S_BIOS.bin", 1024, 0xbfda1fe5, true, "32X BIOS" },
    { "32x", "32X_G_BIOS.bin", 256, 0x5c12eae8, true, "32X BIOS" },
    /* Beetle PCE: the System Card 3, of Japan or of the USA (MAME 0.289, hash/pce.xml and tg16.xml: scdsys) */
    { "pcecd", "syscard3.pce", 262144, 0x6d9a73ef, true, "PC Engine Super System Card 3" },
    { "pcecd", "syscard3.pce", 262144, 0x2b5b75fe, true, "PC Engine Super System Card 3" },
    /* Yabause, libretro.c: with one the games start as on the machine, without it the engine starts them itself
       (MAME 0.289: saturn, saturnjp) */
    { "saturn", "saturn_bios.bin", 524288, 0x224b752c, false, "Saturn BIOS" },
    { "saturn", "saturn_bios.bin", 524288, 0x4afcf0fa, false, "Saturn BIOS" },
    { "saturn", "saturn_bios.bin", 524288, 0xf90f0089, false, "Saturn BIOS" },
    { "saturn", "saturn_bios.bin", 524288, 0x2aba43c2, false, "Saturn BIOS" },
    { "saturn", "saturn_bios.bin", 524288, 0xb3c63c25, false, "Saturn BIOS" },
    /* PCSX2, pcsx2/ps2/BiosTools.cpp: any of its many versions, 4 to 8 MB, known the way PCSX2 knows one (version(),
       below). The name is ours: PCSX2 is told it (ag_engines.cpp). It writes two small files beside it (.nvm, .mec:
       the console's own settings, made for that BIOS). */
    { "ps2", "ps2-bios.bin", 4u << 20, 0, true, "PlayStation 2 BIOS", 8u << 20 },
};

std::string folder() { return paths::data() + "/engines/system"; }
static std::string place(const File &f) { return folder() + "/" + f.name; }
/* A BIOS that is known by what is in it. The PlayStation 2's has a list of its parts, 16 bytes each: a name of 10, 2
   more, the part's size. The list begins with the part "RESET", and the parts lie one after the other from the start
   of the file, each on a line of 16 bytes. The part "ROMVER" says the version: "0160AC20020207" is 1.60.
   The version as a number (160), or 0: this is none.
   The list comes right after the first part, the small program the console starts with: 10 KB in, in the versions
   1.00, 1.60 and 2.00 that were looked at. So a look at the first 64 KB says if a file is worth reading whole: a
   folder of games has many files of this size, and none of them is read for nothing. */
static const size_t list_within = 64 * 1024;
static size_t list(const uint8_t *b, size_t n)
{
    for (size_t at = 0; at + 16 <= n && at < list_within; at += 16) if (!memcmp(b + at, "RESET", 6)) return at;
    return n;
}
static int version(const File &f, const uint8_t *b, size_t n)
{
    if (strcmp(f.machine, "ps2")) return 0;
    uint64_t part = 0;
    for (size_t at = list(b, n); at + 16 <= n && b[at] && memchr(b + at, 0, 10); at += 16) {
        if (!memcmp(b + at, "ROMVER", 7)) {
            if (part + 14 > n) return 0;
            int v = 0;
            for (int i = 0; i < 4; i++) { if (b[part + i] < '0' || b[part + i] > '9') return 0; v = v * 10 + (b[part + i] - '0'); }
            return v ? v : 1;
        }
        const uint32_t size = b[at + 12] | b[at + 13] << 8 | b[at + 14] << 16 | (uint32_t)b[at + 15] << 24;
        part += ((uint64_t)size + 15) & ~(uint64_t)15;
    }
    return 0;
}
/* is a file of this size and name worth a look inside? (one that is called as a console's game is, is not) */
static bool may_tell(const std::string &name, uint64_t size)
{
    bool fits = false;
    for (const auto &f : all) fits = fits || (f.most && size >= f.size && size <= f.most);
    if (!fits) return false;
    const size_t dot = name.rfind('.'), slash = name.find_last_of("/\\");
    std::string x = dot == name.npos || (slash != name.npos && dot < slash) ? "" : name.substr(dot + 1);
    for (auto &c : x) c = (char)tolower((unsigned char)c);
    return !machines::by_ending(x);
}
static const File *told(const uint8_t *b, size_t n)
{
    for (const auto &f : all) if (f.most && n >= f.size && n <= f.most && version(f, b, n)) return &f;
    return nullptr;
}
static bool there(const File &f)
{
    std::error_code x;
    const auto n = fs::file_size(fs::u8path(place(f)), x);
    if (x) return false;
    if (f.most) return n >= f.size && n <= f.most;
    for (const auto &o : all) if (!strcmp(o.machine, f.machine) && !strcmp(o.name, f.name) && o.size == n) return true;
    return false;
}
bool have(const File &f) { return there(f); }
static const File *known(uint64_t size, uint32_t crc)
{
    for (const auto &f : all) if (f.size == size && f.crc == crc) return &f;
    return nullptr;
}
static bool keep(const File &f, const void *data, size_t n)
{
    if (there(f)) {   /* (one is kept already: it stays, unless this one is the better file) */
        std::ifstream in(fs::u8path(place(f)), std::ios::binary);
        const std::vector<char> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (f.most) {   /* (of two the later version) */
            if (version(f, (const uint8_t *)b.data(), b.size()) >= version(f, (const uint8_t *)data, n)) return true;
        } else {
            const File *has = known(b.size(), (uint32_t)mz_crc32(MZ_CRC32_INIT, (const unsigned char *)b.data(), b.size()));
            if (!has || strcmp(has->machine, f.machine) || has <= &f) return true;
        }
    }
    std::error_code x;
    const fs::path to = fs::u8path(place(f)), part = fs::u8path(place(f) + ".part");
    fs::create_directories(to.parent_path(), x);
    { std::ofstream o(part, std::ios::binary); if (!o.write((const char *)data, (std::streamsize)n)) return false; }
    fs::remove(to, x);
    x.clear();
    fs::rename(part, to, x);
    if (x) { fs::remove(part, x); return false; }
    /* (what the engine wrote beside the one before was made for that one: it makes them anew for this one) */
    if (f.most) for (const char *made : { ".nvm", ".mec" }) fs::remove(fs::path(to).replace_extension(made), x);
    return true;
}

/* the files of a ZIP that are of these: kept, and counted. others: how many files are none. most: a ZIP with more files
   than that is not looked into */
static int from_zip(const std::string &file, mz_uint most, int &others, std::string *what)
{
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (!mz_zip_reader_init_file(&z, file.c_str(), 0)) return 0;
    const mz_uint files = mz_zip_reader_get_num_files(&z);
    int kept = 0;
    for (mz_uint i = 0; i < files && files <= most; i++) {
        mz_zip_archive_file_stat s;
        if (!mz_zip_reader_file_stat(&z, i, &s) || s.m_is_directory) continue;
        const File *f = known(s.m_uncomp_size, s.m_crc32);   /* (as the ZIP's own list says: nothing is unpacked to find out) */
        bool look = false;
        if (!f && may_tell(s.m_filename, s.m_uncomp_size)) {   /* (one known by what is in it: first only its beginning is unpacked) */
            std::vector<uint8_t> head(list_within);
            if (auto *in = mz_zip_reader_extract_iter_new(&z, i, 0)) {
                const size_t got = mz_zip_reader_extract_iter_read(in, head.data(), head.size());
                mz_zip_reader_extract_iter_free(in);
                look = list(head.data(), got) < got;
            }
        }
        if (!f && !look) { others++; continue; }
        std::vector<uint8_t> b((size_t)s.m_uncomp_size);
        if (!mz_zip_reader_extract_to_mem(&z, i, b.data(), b.size(), 0)) { others++; continue; }
        if (look) f = told(b.data(), b.size());
        if (!f || (f->crc && (uint32_t)mz_crc32(MZ_CRC32_INIT, b.data(), b.size()) != f->crc) || !keep(*f, b.data(), b.size())) { others++; continue; }
        if (what && !kept) *what = f->what;
        kept++;
    }
    mz_zip_reader_end(&z);
    return kept;
}
int take_beside(const std::string &zip)
{
    int others = 0;
    return from_zip(zip, 4096, others, nullptr);
}

bool take(const std::string &file, uint64_t size, std::string *what)
{
    const std::string name = fs::u8path(file).filename().u8string();
    const size_t dot = name.rfind('.');
    std::string x = dot == name.npos ? "" : name.substr(dot + 1);
    for (auto &c : x) c = (char)tolower((unsigned char)c);
    if (x == "zip") {
        if (size > 64u << 20) return false;      /* (the biggest of them is 8 MB) */
        int others = 0;
        const int kept = from_zip(file, 64, others, what);
        if (kept) return !others;                /* (with other files in it, it may be a game as well: the list goes on with it) */
        const std::string board = engines::board_bios(file);
        if (board.empty()) return false;
        std::error_code e;
        const fs::path to = fs::u8path(folder() + "/" + board + ".zip"), part = fs::u8path(folder() + "/" + board + ".zip.part");
        fs::create_directories(to.parent_path(), e);
        if (e.clear(); fs::file_size(to, e) != size) {   /* (one that was kept before is taken again only when it is another) */
            e.clear();
            fs::copy_file(fs::u8path(file), part, fs::copy_options::overwrite_existing, e);
            if (!e) fs::remove(to, e);
            e.clear();
            fs::rename(part, to, e);
            if (e) { fs::remove(part, e); return false; }
        }
        if (what) *what = "BIOS of an arcade board";
        return true;
    }
    bool may = false;
    for (const auto &f : all) may = may || (!f.most && f.size == size);
    const bool look = !may && may_tell(name, size);
    if (!may && !look) return false;
    std::ifstream in(fs::u8path(file), std::ios::binary);
    if (look) {   /* (first its beginning only: nearly every file of this size is a game) */
        std::vector<uint8_t> head(list_within);
        in.read((char *)head.data(), (std::streamsize)head.size());
        const size_t got = (size_t)in.gcount();
        if (list(head.data(), got) >= got) return false;
        in.clear();
        in.seekg(0);
    }
    std::vector<uint8_t> b((size_t)size);
    if (!in.read((char *)b.data(), (std::streamsize)b.size())) return false;
    const File *f = look ? told(b.data(), b.size()) : known(size, (uint32_t)mz_crc32(MZ_CRC32_INIT, b.data(), b.size()));
    if (!f || !keep(*f, b.data(), b.size())) return false;
    if (what) *what = f->what;
    return true;
}

std::string lack(const std::string &machine)
{
    std::string what, names;   /* "32X BIOS (32X_M_BIOS.bin, 32X_G_BIOS.bin)": every file that is still missing, each name once */
    for (const auto &f : all) {
        if (!f.needed || machine != f.machine || there(f) || (", " + names + ",").find(std::string(", ") + f.name + ",") != std::string::npos) continue;
        if (what.empty()) what = f.what;
        /* (one that has no name of its own: the name here is ours, and the player's file may be called anything) */
        names += (names.empty() ? "" : ", ") + std::string(f.most ? "any version, from your own console" : f.name);
    }
    return what.empty() ? "" : what + " (" + names + ")";
}
/* A player who has PCSX2 on this PC has a BIOS already, where PCSX2 keeps them: Documents\PCSX2\bios. It is looked for
   there, once, when a game waits for it. (PCSX2's own files are only read) */
static void look_at_pcsx2()
{
#ifdef _WIN32
    static std::once_flag once;
    std::call_once(once, [] {
        std::string documents;
        if (const char *test = getenv("AG_TEST_DOCUMENTS")) documents = test;
        else {
            PWSTR at = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &at)) && at) documents = fs::path(at).u8string();
            CoTaskMemFree(at);
        }
        std::error_code x;
        int files = 0;
        if (!documents.empty()) for (const auto &f : fs::directory_iterator(fs::u8path(documents + "/PCSX2/bios"), x)) {
            std::error_code y;
            if (++files > 200) break;
            if (f.is_regular_file(y)) take(f.path().u8string(), f.file_size(y));
        }
    });
#endif
}
void mark(const std::string &machine, std::string &need)
{
    if (machine == "ps2" && !lack(machine).empty()) look_at_pcsx2();
    for (const auto &f : all) if (f.needed && machine == f.machine) { need = lack(machine); return; }
}
}
