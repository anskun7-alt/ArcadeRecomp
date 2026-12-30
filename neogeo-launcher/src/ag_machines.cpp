// SPDX-License-Identifier: GPL-3.0-only
#include "ag_machines.h"
#include "libretro.h"
#include "miniz.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace ag::machines {
namespace fs = std::filesystem;
enum { B = RETRO_DEVICE_ID_JOYPAD_B, Y = RETRO_DEVICE_ID_JOYPAD_Y, A = RETRO_DEVICE_ID_JOYPAD_A, X = RETRO_DEVICE_ID_JOYPAD_X,
       L = RETRO_DEVICE_ID_JOYPAD_L, R = RETRO_DEVICE_ID_JOYPAD_R, L2 = RETRO_DEVICE_ID_JOYPAD_L2, R2 = RETRO_DEVICE_ID_JOYPAD_R2,
       L3 = RETRO_DEVICE_ID_JOYPAD_L3, R3 = RETRO_DEVICE_ID_JOYPAD_R3 };
static const Button none = { "", -1 };
/* The button a game uses most is always on key A, the next one on S. A controller keeps its own places: what is at the
   right on the console's controller is at the right on the player's (the engines' own order). */
const std::vector<Machine> all = {
    { "ps1", "PlayStation", "PS1", "PCSX ReARMed", "pcsx_rearmed_libretro.dll", "", "Sony - PlayStation", 2, "START", "SELECT",
      { { "CROSS", B }, { "CIRCLE", A }, { "L1", L }, { "SQUARE", Y }, { "TRIANGLE", X }, { "R1", R }, { "L2", L2 }, { "R2", R2 } } },
    { "nes", "NES", "NES", "Mesen", "mesen_libretro.dll", " nes unf unif ", "Nintendo - Nintendo Entertainment System", 2, "START", "SELECT",
      { { "A", A }, { "B", B }, none, { "A, AGAIN AND AGAIN", X }, { "B, AGAIN AND AGAIN", Y } } },
    { "snes", "Super Nintendo", "SNES", "bsnes", "bsnes_libretro.dll", " sfc smc swc fig ", "Nintendo - Super Nintendo Entertainment System", 2, "START", "SELECT",
      { { "B", B }, { "A", A }, { "L", L }, { "Y", Y }, { "X", X }, { "R", R } } },
    /* (its engine is not a libretro library, but ag_n64.h plays it here. Its buttons: ag_buttons.cpp) */
    { "n64", "Nintendo 64", "N64", "mupen64plus", "../engines/n64/Core/mupen64plus.dll", " z64 n64 v64 ", "Nintendo - Nintendo 64", 4, "START", "", {} },
    { "nds", "Nintendo DS", "DS", "melonDS", "", " nds ", "Nintendo - Nintendo DS", 1, "", "", {} },   /* (a program of its own: ag_engines.h) */
    { "gb", "Game Boy", "GB", "mGBA", "mgba_libretro.dll", " gb sgb ", "Nintendo - Game Boy", 1, "START", "SELECT",
      { { "A", A }, { "B", B }, none, { "A, AGAIN AND AGAIN", X }, { "B, AGAIN AND AGAIN", Y } } },
    { "gbc", "Game Boy Color", "GB Color", "mGBA", "mgba_libretro.dll", " gbc cgb ", "Nintendo - Game Boy Color", 1, "START", "SELECT",
      { { "A", A }, { "B", B }, none, { "A, AGAIN AND AGAIN", X }, { "B, AGAIN AND AGAIN", Y } } },
    { "gba", "Game Boy Advance", "GBA", "mGBA", "mgba_libretro.dll", " gba agb ", "Nintendo - Game Boy Advance", 1, "START", "SELECT",
      { { "A", A }, { "B", B }, { "L", L }, { "A, AGAIN AND AGAIN", X }, { "B, AGAIN AND AGAIN", Y }, { "R", R } } },
    { "md", "Mega Drive", "Mega Drive", "BlastEm", "blastem_libretro.dll", " md gen smd ", "Sega - Mega Drive - Genesis", 2, "START", "MODE",
      { { "A", B }, { "B", A }, { "C", R }, { "X", Y }, { "Y", X }, { "Z", L } } },
    { "sms", "Master System", "Master System", "Gearsystem", "gearsystem_libretro.dll", " sms ", "Sega - Master System - Mark III", 2, "PAUSE", "RESET",
      { { "1", B }, { "2", A } } },
    { "gg", "Game Gear", "Game Gear", "Gearsystem", "gearsystem_libretro.dll", " gg ", "Sega - Game Gear", 1, "START", "",
      { { "1", B }, { "2", A } } },
    { "sg1000", "SG-1000", "SG-1000", "Gearsystem", "gearsystem_libretro.dll", " sg ", "Sega - SG-1000", 2, "PAUSE", "RESET",
      { { "1", B }, { "2", A } } },
    { "ngp", "Neo Geo Pocket", "NG Pocket", "Beetle NeoPop", "mednafen_ngp_libretro.dll", " ngp ", "SNK - Neo Geo Pocket", 1, "OPTION", "",
      { { "A", B }, { "B", A } } },
    { "ngpc", "Neo Geo Pocket Color", "NGP Color", "Beetle NeoPop", "mednafen_ngp_libretro.dll", " ngc ngpc npc ", "SNK - Neo Geo Pocket Color", 1, "OPTION", "",
      { { "A", B }, { "B", A } } },
    { "ws", "WonderSwan", "WonderSwan", "Beetle WonderSwan", "mednafen_wswan_libretro.dll", " ws ", "Bandai - WonderSwan", 1, "START", "TURN THE SCREEN",
      { { "A", A }, { "B", B }, { "Y2", R }, { "Y4", L }, { "Y1", R2 }, { "Y3", L2 }, { "X2 (UPRIGHT GAMES)", X }, { "X1 (UPRIGHT GAMES)", Y } } },
    { "wsc", "WonderSwan Color", "WS Color", "Beetle WonderSwan", "mednafen_wswan_libretro.dll", " wsc ", "Bandai - WonderSwan Color", 1, "START", "TURN THE SCREEN",
      { { "A", A }, { "B", B }, { "Y2", R }, { "Y4", L }, { "Y1", R2 }, { "Y3", L2 }, { "X2 (UPRIGHT GAMES)", X }, { "X1 (UPRIGHT GAMES)", Y } } },
    { "pce", "PC Engine", "PC Engine", "Beetle PCE", "mednafen_pce_libretro.dll", " pce sgx ", "NEC - PC Engine - TurboGrafx 16", 2, "RUN", "SELECT",
      { { "I", A }, { "II", B }, { "III", Y }, { "IV", X }, { "V", L }, { "VI", R }, { "2 OR 6 BUTTONS", L2 } } },
    { "a2600", "Atari 2600", "Atari 2600", "Stella", "stella_libretro.dll", " a26 ", "Atari - 2600", 2, "RESET (STARTS)", "SELECT",
      { { "FIRE", B }, { "SECOND BUTTON", A }, { "LEFT LEVEL: HARD", L }, none, none, { "RIGHT LEVEL: HARD", R }, { "LEFT LEVEL: EASY", L2 }, { "RIGHT LEVEL: EASY", R2 } } },
    { "a7800", "Atari 7800", "Atari 7800", "ProSystem", "prosystem_libretro.dll", " a78 ", "Atari - 7800", 2, "PAUSE", "SELECT",
      { { "1", B }, { "2", A }, { "LEFT LEVEL", L }, { "RESET (STARTS)", X }, none, { "RIGHT LEVEL", R } } },
    { "lynx", "Atari Lynx", "Lynx", "Handy", "handy_libretro.dll", " lnx lyx o ", "Atari - Lynx", 1, "PAUSE", "TURN THE SCREEN",
      { { "A", A }, { "B", B }, { "OPTION 1", L }, none, none, { "OPTION 2", R } } },
    { "jaguar", "Atari Jaguar", "Jaguar", "Virtual Jaguar", "virtualjaguar_libretro.dll", " j64 jag ", "Atari - Jaguar", 2, "OPTION", "PAUSE",
      { { "B", B }, { "A", A }, { "NUMBER 1", L }, { "C", Y }, { "NUMBER 0", X }, { "NUMBER 2", R }, { "NUMBER 3", L2 }, { "NUMBER 4", R2 } } },
    { "coleco", "ColecoVision", "ColecoVision", "Gearcoleco", "gearcoleco_libretro.dll", " col cv ", "Coleco - ColecoVision", 2, "KEYPAD *", "KEYPAD #",
      { { "LEFT BUTTON", B }, { "RIGHT BUTTON", A }, { "KEYPAD 3", L }, { "KEYPAD 1", Y }, { "KEYPAD 2", X }, { "KEYPAD 4", R }, { "KEYPAD 5", L2 }, { "KEYPAD 6", R2 } } },
    { "vectrex", "Vectrex", "Vectrex", "vecx", "vecx_libretro.dll", " vec ", "GCE - Vectrex", 2, "", "",
      { { "1", A }, { "2", B }, { "3", X }, { "4", Y } } },
    { "vb", "Virtual Boy", "Virtual Boy", "Beetle VB", "mednafen_vb_libretro.dll", " vb vboy ", "Nintendo - Virtual Boy", 1, "START", "SELECT",
      { { "A", A }, { "B", B }, { "L", L }, { "RIGHT PAD: LEFT", R2 }, { "RIGHT PAD: DOWN", L3 }, { "R", R }, { "RIGHT PAD: UP", L2 }, { "RIGHT PAD: RIGHT", R3 } } },
    { "pokemini", "Pok\u00e9mon mini", "Pok\u00e9mon mini", "PokeMini", "pokemini_libretro.dll", " min ", "Nintendo - Pokemon Mini", 1, "", "POWER",
      { { "A", A }, { "B", B }, { "SHAKE IT", L }, none, none, { "C", R } } },
    { "gw", "Game & Watch", "Game & Watch", "GW", "gw_libretro.dll", " mgw ", "Handheld Electronic Game", 1, "PRESS THE CHOSEN BUTTON", "NEXT BUTTON OF THE GAME",
      { { "A", A }, { "B", B }, { "L", L }, { "Y", Y }, { "X", X }, { "R", R } } },
    /* the Mega Drive's engine plays what was put on top of that machine too, with the player's BIOS of it (ag_bios.h) */
    { "32x", "Sega 32X", "32X", "BlastEm", "blastem_libretro.dll", " 32x ", "Sega - 32X", 2, "START", "MODE",
      { { "A", B }, { "B", A }, { "C", R }, { "X", Y }, { "Y", X }, { "Z", L } } },
    /* games on discs: known by what is on the disc (ag_discs.h), so no endings */
    { "segacd", "Sega CD", "Sega CD", "ClownMDEmu", "clownmdemu_libretro.dll", "", "Sega - Mega-CD - Sega CD", 2, "START", "MODE",
      { { "A", Y }, { "B", B }, { "C", A }, { "X", L }, { "Y", X }, { "Z", R } } },
    { "saturn", "Sega Saturn", "Saturn", "Yabause", "yabause_libretro.dll", "", "Sega - Saturn", 2, "START", "",
      { { "A", B }, { "B", A }, { "C", R }, { "X", Y }, { "Y", X }, { "Z", L }, { "L", L2 }, { "R", R2 } } },
    { "pcecd", "PC Engine CD", "PC Engine CD", "Beetle PCE", "mednafen_pce_libretro.dll", "", "NEC - PC Engine CD - TurboGrafx-CD", 2, "RUN", "SELECT",
      { { "I", A }, { "II", B }, { "III", Y }, { "IV", X }, { "V", L }, { "VI", R }, { "2 OR 6 BUTTONS", L2 } } },
    /* computers: the keys are the computer's own, and its engine opens the player's file itself (a ZIP is the whole game) */
    { "dos", "DOS", "DOS", "DOSBox Pure", "dosbox_pure_libretro.dll", "", "DOS", 2, "", "", {}, 1 },
    /* machines that a program of its own plays (ag_engines.h): no library, so the file is "" */
    { "dc", "Dreamcast", "Dreamcast", "Flycast", "", "", "Sega - Dreamcast", 4, "", "", {} },
    { "ps2", "PlayStation 2", "PS2", "PCSX2", "", "", "Sony - PlayStation 2", 2, "", "", {} },
    /* (a game of it is a folder of files, known by ScummVM itself: ag_adventures.h) */
    { "scummvm", "Adventure games", "Adventure", "ScummVM", "", "", "ScummVM", 1, "", "", {} },
    /* (a computer. Its cartridges play with the free BIOS that openMSX has in it; most are called .rom, and say what they are) */
    { "msx", "MSX", "MSX", "openMSX", "", " mx1 mx2 ", "Microsoft - MSX", 2, "", "", {} },
};
const Machine *find(const std::string &id)
{
    for (const auto &m : all) if (id == m.id) return &m;
    return nullptr;
}

static std::string lower(std::string s) { for (auto &c : s) c = (char)tolower((unsigned char)c); return s; }
/* the name of a file in a ZIP may have either slash, and folders in front */
static std::string last_part(std::string n) { std::replace(n.begin(), n.end(), '\\', '/'); return n.substr(n.rfind('/') + 1); }
static std::string ending_of(const std::string &name) { const size_t d = name.rfind('.'); return d == std::string::npos ? "" : lower(name.substr(d + 1)); }
static std::string stem_of(const std::string &name) { const size_t d = name.rfind('.'); return d ? name.substr(0, d) : name; }
const Machine *by_ending(const std::string &x)
{
    if (!x.empty()) for (const auto &m : all) if (strstr(m.endings, (" " + x + " ").c_str())) return &m;
    return nullptr;
}

int version(const std::string &name)
{
    auto has = [&](const char *w) { return name.find(w) != name.npos; };
    return (has("(World") || has("(USA") || has("(U)") ? 2 : has("(Europe") || has("(E)") ? 1 : 0) * 2 + has("[!]");
}

/* ---- what the contents say. b: the first n bytes of a file of this size ---- */
/* as far as any of these looks: when the ending says nothing, up to the end of 32 K */
static size_t front(const std::string &ending) { return by_ending(ending) ? 0x2400 : 0x8010; }   /* (and the few bytes an MSX game may have there) */
static std::string mark(const uint8_t *b, size_t n, size_t size)
{
    uint32_t h = 2166136261u ^ (uint32_t)size;
    for (size_t i = 0; i < std::min<size_t>(n, 0x2000); i++) h = (h ^ b[i]) * 16777619u;
    char t[12];
    snprintf(t, sizeof t, "%08x", (unsigned)h);
    return t;
}
static const Machine *by_contents(const std::string &x, const uint8_t *b, size_t n, size_t size, bool &guess)
{
    auto has = [&](size_t at, const char *text) { const size_t l = strlen(text); return at + l <= n && !memcmp(b + at, text, l); };
    if (has(0, "NES\x1a") || has(0, "UNIF")) return find("nes");
    if (n > 0x40 && (has(0, "\x80\x37\x12\x40") || has(0, "\x37\x80\x40\x12") || has(0, "\x40\x12\x37\x80"))) return find("n64");
    if (x == "nds") return n > 0x15d && b[0x15c] == 0x56 && b[0x15d] == 0xcf ? find("nds") : nullptr;   /* (the checksum of the logo in every DS game) */
    if (n > 0x143 && has(0x104, "\xce\xed\x66\x66\xcc\x0d")) return find(b[0x143] & 0x80 ? "gbc" : "gb");   /* the logo every Game Boy game has to have */
    if (n > 0xc0 && has(4, "\x24\xff\xae\x51\x69\x9a\xa2\x21")) return find("gba");
    if (has(0x100, "SEGA 32X")) return find("32x");
    if (has(0, "SEGADISCSYSTEM")) return nullptr;   /* (a track of a disc: ag_discs.h) */
    if (has(0x100, "SEGA") || has(0x101, "SEGA")) return find("md");
    if (n > 0x2282 && b[8] == 0xaa && b[9] == 0xbb && has(0x280, "EA") && has(0x2280, "SG")) return find("md");   /* (.smd: the even and the odd bytes apart) */
    if (has(1, "ATARI7800")) return find("a7800");
    if (has(0, "LYNX") || (n > 10 && b[0] == 0x80 && b[1] == 0x08 && has(6, "BS93"))) return find("lynx");   /* (the second: a game as its maker built it, .o) */
    if (has(0, "g GCE ")) return find("vectrex");
    if (n > 0x408 && has(0x400, "\4\4\4\4") && b[0x404] == 0 && b[0x405] >= 0x80 && b[0x405] < 0xe0) return find("jaguar");   /* (32 bits wide, and where it starts: in the cartridge) */
    if (has(0, "COPYRIGHT BY SNK CORPORATION") || has(0, " LICENSED BY SNK CORPORATION")) return find(n > 0x23 && b[0x23] == 0x10 ? "ngpc" : "ngp");
    for (const size_t at : { 0x7ff0, 0x3ff0, 0x1ff0 }) if (n > at + 15 && has(at, "TMR SEGA")) return find(b[at + 15] >> 4 >= 5 ? "gg" : "sms");
    /* A ColecoVision game starts with one of two pairs of bytes, and so may another file: with a name that says nothing it
       is taken when the player adds it */
    if ((x == "rom" || x == "bin" || x == "col" || x == "cv") && n > 16 && size >= 2048 && size <= 1u << 20 &&
        ((b[0] == 0xaa && b[1] == 0x55) || (b[0] == 0x55 && b[1] == 0xaa))) { guess = x == "rom" || x == "bin"; return find("coleco"); }
    /* An MSX cartridge says "AB" where the machine looks for it: at its start, or 16 K or 32 K further in one that is in
       the memory from the bottom. After it comes where its program starts, which is where the machine shows a cartridge.
       (One without that is a part of the machine itself, or a program in BASIC, which the free BIOS cannot run.) */
    if (x == "rom" && size >= 8192 && size <= 64u << 20)
        for (const size_t at : { (size_t)0, (size_t)0x4000, (size_t)0x8000 }) {
            if (size < at + 0x2000 || n < at + 16 || !has(at, "AB")) continue;
            const unsigned start = b[at + 2] | b[at + 3] << 8;
            if (start >= 0x4000 && start < 0xc000) return find("msx");
        }
    /* Atari 2600 games say nothing about themselves. A .bin of such a size whose last bytes point to a start in itself, and
       which starts as those games do, may be one: taken when the player adds it, not when it only lies in a folder */
    if (x == "bin" && size <= n && (size == 2048 || size == 4096 || size == 8192 || size == 16384 || size == 32768)) {
        const unsigned start = b[size - 4] | b[size - 3] << 8, page = size < 4096 ? (unsigned)size : 4096;
        const bool atari7800 = (b[size - 7] & 3) == 3 && b[size - 8] >= 0xf0 && size >= 16384;
        if (start & 0x1000 && !atari7800 && memchr("\x78\xd8\xa2\xa9\xa0\x4c\x20\xad\x2c\x18\x38", b[size - page + (start & (page - 1))], 11)) { guess = true; return find("a2600"); }
    }
    return nullptr;
}
/* the machine for a file of this name, contents and size; nullptr: not a cartridge */
static const Machine *which(const std::string &name, const uint8_t *b, size_t n, size_t size, bool &guess)
{
    const std::string x = ending_of(name);
    const Machine *says = by_contents(x, b, n, size, guess), *named = by_ending(x);
    if (!named) return says;
    const std::string id = named->id;
    /* these always say it themselves: without it the file is something else (a .md is a text as often), or broken */
    if (id == "nes" || id == "gb" || id == "gbc" || id == "md" || id == "32x" || id == "ngp" || id == "ngpc" || id == "n64" || id == "nds") return says;
    if (id == "lynx") return says ? says : x == "lyx" && size >= 0x10000 ? named : nullptr;   /* (.lyx: the chip alone, without the few bytes that say so) */
    if (id == "gba") return says ? says : n > 0xb2 && b[3] == 0xea && b[0xb2] == 0x96 ? named : nullptr;
    if (id == "snes") return size >= 0x8000 && (x == "sfc" || x == "smc" || size % 0x8000 == 0 || size % 0x8000 == 512) ? named : nullptr;
    if (id == "ws" || id == "wsc") return size >= 0x10000 && size % 0x10000 == 0 ? named : nullptr;
    return size >= 2048 ? named : nullptr;
}

struct Zip {
    mz_zip_archive z;
    bool open;
    explicit Zip(const std::string &file) { memset(&z, 0, sizeof z); open = mz_zip_reader_init_file(&z, file.c_str(), 0); }
    ~Zip() { if (open) mz_zip_reader_end(&z); }
};
bool cartridge(const std::string &file, Cartridge &c)
{
    const std::string name = fs::u8path(file).filename().u8string(), x = ending_of(name);
    c = {};
    if (x != "zip") {
        if (x != "bin" && x != "rom" && !by_ending(x)) return false;
        std::ifstream f(fs::u8path(file), std::ios::binary);
        if (!f) return false;
        std::vector<uint8_t> b(front(x));
        f.read((char *)b.data(), (std::streamsize)b.size());
        const size_t n = (size_t)f.gcount();
        f.clear();
        f.seekg(0, std::ios::end);
        const size_t size = (size_t)f.tellg();
        c.machine = which(name, b.data(), n, size, c.guess);
        c.mark = mark(b.data(), n, size);
        c.stem = stem_of(name);
        c.named = by_ending(x) != nullptr;
        return c.machine != nullptr;
    }
    Zip zip(file);
    int best = 0;
    std::string is;      /* the title of what was found; another one: several games */
    const mz_uint files = zip.open ? mz_zip_reader_get_num_files(&zip.z) : 0;
    for (mz_uint i = 0; i < files; i++) {
        mz_zip_archive_file_stat s;
        if (!mz_zip_reader_file_stat(&zip.z, i, &s) || s.m_is_directory || s.m_uncomp_size < 1024 || s.m_uncomp_size > 128u << 20) continue;
        const std::string in = last_part(s.m_filename), e = ending_of(in);
        const Machine *named = by_ending(e);
        if (!named && ((e != "bin" && e != "rom") || files > 12)) continue;   /* (many files: the parts of an arcade game) */
        std::vector<uint8_t> b(front(e));
        size_t n = 0;
        if (auto *it = mz_zip_reader_extract_iter_new(&zip.z, i, 0)) {
            n = mz_zip_reader_extract_iter_read(it, b.data(), b.size());
            mz_zip_reader_extract_iter_free(it);
        }
        bool guess = false;
        const Machine *m = which(in, b.data(), n, (size_t)s.m_uncomp_size, guess);
        if (!m || (guess && files > 4)) continue;   /* (a guess among many files: they are parts of something) */
        if (named) { const std::string t = title(stem_of(in)); if (!is.empty() && t != is) return false; is = t; }
        /* of several, one with an ending that says it; of versions of a game the one most players know */
        const int good = 2 + (named ? 8 : 0) + version(in) - (guess ? 1 : 0);
        if (good <= best) continue;
        best = good;
        c.machine = m; c.entry = s.m_filename; c.stem = stem_of(in); c.guess = guess; c.named = named != nullptr;
        c.mark = mark(b.data(), n, (size_t)s.m_uncomp_size);
    }
    return c.machine != nullptr;
}

/* an Atari 7800 game says its own size, and some say it wrong: its engine would believe that */
static void right_size(std::vector<uint8_t> &b)
{
    if (b.size() <= 128 || memcmp(&b[1], "ATARI7800", 9)) return;
    const size_t n = b.size() - 128, said = (size_t)b[49] << 24 | (size_t)b[50] << 16 | (size_t)b[51] << 8 | b[52];
    if (said > n) for (int i = 0; i < 4; i++) b[49 + i] = (uint8_t)(n >> (24 - 8 * i));
}
bool read(const std::string &file, const std::string &entry, std::vector<uint8_t> &data, std::string &ending)
{
    ending = ending_of(last_part(entry.empty() ? file : entry));
    if (entry.empty()) {
        std::ifstream f(fs::u8path(file), std::ios::binary | std::ios::ate);
        const std::streamoff n = f ? (std::streamoff)f.tellg() : 0;
        if (n <= 0 || n > 256 << 20) return false;
        data.resize((size_t)n);
        f.seekg(0);
        if (!f.read((char *)data.data(), n)) return false;
    } else {
        Zip zip(file);
        mz_zip_archive_file_stat s;
        const int i = zip.open ? mz_zip_reader_locate_file(&zip.z, entry.c_str(), nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE) : -1;
        if (i < 0 || !mz_zip_reader_file_stat(&zip.z, (mz_uint)i, &s) || !s.m_uncomp_size || s.m_uncomp_size > 128u << 20) return false;
        data.resize((size_t)s.m_uncomp_size);
        if (!mz_zip_reader_extract_to_mem(&zip.z, (mz_uint)i, data.data(), data.size(), 0)) return false;
    }
    if (ending == "smd" && data.size() > 0x4200 && data[8] == 0xaa && data[9] == 0xbb) {   /* blocks of 8 K odd bytes, then 8 K even bytes: put in order */
        std::vector<uint8_t> straight((data.size() - 0x200) / 0x4000 * 0x4000);
        for (size_t at = 0; at < straight.size(); at++) straight[at] = data[0x200 + (at & ~(size_t)0x3fff) + (at & 1 ? 0 : 0x2000) + (at % 0x4000) / 2];
        data.swap(straight);
        ending = "md";
    }
    if (data.size() > 0x40 && data[0] == 0x37 && data[1] == 0x80 && data[2] == 0x40 && data[3] == 0x12) {        /* a Nintendo 64 game, copied two bytes at a time, */
        for (size_t i = 0; i + 1 < data.size(); i += 2) std::swap(data[i], data[i + 1]);
        ending = "z64";
    } else if (data.size() > 0x40 && data[0] == 0x40 && data[1] == 0x12 && data[2] == 0x37 && data[3] == 0x80) { /* or four: put in order */
        for (size_t i = 0; i + 3 < data.size(); i += 4) { std::swap(data[i], data[i + 3]); std::swap(data[i + 1], data[i + 2]); }
        ending = "z64";
    }
    right_size(data);
    return true;
}

std::string title(const std::string &stem)
{
    std::string t = stem;
    if (t.find(' ') == t.npos) std::replace(t.begin(), t.end(), '_', ' ');
    for (const char *pair : { "()", "[]" })   /* the country, the version, who copied it */
        for (size_t a; (a = t.find(pair[0])) != t.npos && a;) { const size_t z = t.find(pair[1], a); t.erase(a, z == t.npos ? t.npos : z - a + 1); }
    std::string s;
    for (const char c : t) if (c != ' ' || (!s.empty() && s.back() != ' ')) s += c;
    while (!s.empty() && s.back() == ' ') s.pop_back();
    for (const char *word : { "The", "A", "An" }) {   /* "Legend of Quest, The - Part 2" */
        const std::string w = std::string(", ") + word;
        const size_t a = s.find(w), z = a + w.size();
        if (a == s.npos || !a || (z != s.size() && s.compare(z, 3, " - "))) continue;
        s = std::string(word) + " " + s.substr(0, a) + s.substr(z);
        break;
    }
    return s.empty() ? stem : s;
}
}
