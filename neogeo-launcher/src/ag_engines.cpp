// SPDX-License-Identifier: GPL-3.0-only
#include "ag_engines.h"
#include "ag_adventures.h"
#include "ag_bios.h"
#include "ag_discs.h"
#include "ag_machines.h"
#include "ag_n64.h"
#include "ag_options.h"
#include "ag_parts.h"
#include "ag_paths.h"
#include "ag_program_buttons.h"
#include "ag_psp.h"
#include "devices.h"
#include "miniz.h"
#include <libchdr/chd.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>

namespace ag::engines {
namespace fs = std::filesystem;
const std::vector<Engine> all = {
    { "mame", "MAME", "mame.exe" },
    { "dolphin", "Dolphin", "Dolphin.exe" },
    { "nds", "melonDS", "melonDS.exe" },
    { "psp", "PPSSPP", "PPSSPPWindows64.exe" },
    /* (these are machines of ag_machines.h as well: their names, their covers and their places in the library are there) */
    { "dc", "Flycast", "flycast.exe" },
    { "naomi", "Flycast", "flycast.exe", "dc" },   /* (arcade games: they stand beside MAME's in the library) */
    { "ps2", "PCSX2", "pcsx2-qt.exe" },
    { "scummvm", "ScummVM", "scummvm.exe" },
    { "msx", "openMSX", "openmsx.exe" },
};
const Engine *find(const std::string &id)
{
    for (const auto &e : all) if (id == e.id) return &e;
    return nullptr;
}
static std::string root() { return paths::data() + "/engines"; }   /* what they save */
static std::string where(const Engine &e) { return e.with ? e.with : e.id; }
static std::string beside(const Engine &e) { return paths::package() + "/engines/" + where(e); }   /* its lists and licences, which are never packed */
std::string folder(const Engine &e) { const std::string p = parts::engine(where(e)); return p.empty() ? beside(e) : p; }
bool arcade_board(const std::string &id) { return id == "mame" || id == "naomi"; }
static bool there(const std::string &p) { std::error_code x; return fs::exists(fs::u8path(p), x); }
static std::string list_file(const Engine &e) { return beside(e) + (e.with ? "/arcade-sets.tsv" : "/arcade-games.tsv"); }
bool installed(const Engine &e) { return (!parts::mark(where(e)).empty() || there(folder(e) + "/" + e.program)) && (!arcade_board(e.id) || there(list_file(e))); }

static std::string core(const machines::Machine &m) { return parts::core(m.file); }
bool ready(const std::string &id) { const auto *e = find(id); const auto *m = machines::find(id); return e ? installed(*e) : m && (parts::waits(core(*m)) || there(core(*m))); }
std::string part(const std::string &id) { const auto *e = find(id); const auto *m = machines::find(id); return e ? folder(*e) : m ? core(*m) : ""; }
std::string name(const std::string &id) { const auto *e = find(id); const auto *m = machines::find(id); return e ? e->name : m ? m->engine : id; }
bool in_our_player(const std::string &id) { return !find(id) && machines::find(id); }
static std::string home(const std::string &id) { const auto *e = find(id); return root() + "/" + (e ? where(*e) : id) + "-saves"; }
std::string saves(const std::string &id) { return home(id); }
std::string log(const std::string &id) { std::error_code x; fs::create_directories(fs::u8path(home(id)), x); return home(id) + "/last game.log"; }
/* the newest file of a folder whose name ends so; "": none */
static std::string newest(const std::string &dir, const std::string &ending)
{
    std::error_code x;
    std::string best;
    fs::file_time_type at{};
    for (const auto &p : fs::directory_iterator(fs::u8path(dir), x)) {
        const std::string n = p.path().filename().u8string();
        if (n.size() <= ending.size() || n.compare(n.size() - ending.size(), ending.size(), ending)) continue;
        std::error_code y;
        const auto t = p.last_write_time(y);
        if (best.empty() || t > at) { best = p.path().u8string(); at = t; }
    }
    return best;
}
static std::string ps2_state(const std::string &set);
static std::string msx_name(const std::string &set);
static bool played_behind(const std::string &id) { return id == "mame" || id == "dolphin" || id == "psp"; }
bool reads_controllers(const std::string &id) { return find(id) && !played_behind(id); }
std::string start_log(const std::string &id) { return played_behind(id) ? log(id).substr(0, log(id).rfind('/')) + "/last start.log" : log(id); }
bool kept(const std::string &id, const std::string &set)
{
    if (id == "psp") return psp::kept(set);
    if (id == "msx") return there(home(id) + "/savestates/" + msx_name(set) + ".resume.oms");   /* (what openMSX saves when the game is closed) */
    if (id == "dc" || id == "naomi") return !newest(home(id) + "/states/" + set, ".state").empty();   /* (what Flycast saves when the game is closed) */
    if (id == "ps2") return !ps2_state(set).empty();                                 /* (and PCSX2) */
    if (id == "scummvm") return adventures::kept(set);                               /* (ScummVM saves by itself once a minute) */
    return id == "mame" ? there(home(id) + "/states/" + set + "/auto.sta") : !find(id) && machines::find(id) && there(home(id) + "/" + set + "/auto.state");
}

/* ---- the arcade games. MAME's own list, made short by scripts/mame_list.py when the package is made: one line for each
   game: set, title, year, maker, players, state, the set whose files it also uses, the checksums of its own files and of
   those, and 1 when MAME can save the game where it is.
   Flycast's, by scripts/flycast_list.py, for the boards it is made for: set, title, the set whose files it also uses, the
   BIOS its board starts with, the disc that belongs to it, and the checksums. MAME knows most of these too, but says
   itself that it does not play them well yet: so they are Flycast's, and only their names are MAME's */
struct Set { std::string title, year, maker, also, bios, disc; int players = 0; bool weak = false, keeps = false; std::vector<uint32_t> own, others; };
struct List {
    std::unordered_map<std::string, Set> sets;
    std::unordered_multimap<uint32_t, const std::pair<const std::string, Set> *> by_crc;
    std::unordered_map<uint32_t, std::string> bios;   /* a file of a board's BIOS -> its ZIP: "awbios" */
};
static std::mutex g_list_lock;
static List g_mame, g_flycast;
static void load(const Engine &e, List &to)
{
    if (!to.sets.empty() || !installed(e)) return;
    std::ifstream in(fs::u8path(list_file(e)));
    std::string line;
    auto crcs = [](const std::string &s, std::vector<uint32_t> &to) {
        for (const char *c = s.c_str(); *c;) { char *end; to.push_back((uint32_t)strtoul(c, &end, 16)); if (end == c) { to.pop_back(); break; } c = *end ? end + 1 : end; }
    };
    while (std::getline(in, line)) {
        std::vector<std::string> f(1);
        for (char c : line) { if (c == '\t') f.emplace_back(); else if (c != '\r') f.back() += c; }
        Set s;
        s.title = f.size() > 1 ? f[1] : "";
        if (e.with && f.size() == 3 && f[0] == ":bios") {
            std::vector<uint32_t> files;
            crcs(f[2], files);
            for (const uint32_t c : files) to.bios.emplace(c, f[1]);
            continue;
        }
        if (e.with && f.size() == 7) { s.also = f[2]; s.bios = f[3]; s.disc = f[4]; crcs(f[5], s.own); crcs(f[6], s.others); s.players = 2; }
        else if (!e.with && f.size() == 10) {
            s.year = f[2]; s.maker = f[3]; s.players = atoi(f[4].c_str()); s.weak = f[5] == "preliminary"; s.also = f[6];
            crcs(f[7], s.own); crcs(f[8], s.others); s.keeps = f[9] == "1";
        } else continue;
        to.sets.emplace(f[0], std::move(s));
    }
    for (const auto &s : to.sets) for (const uint32_t c : s.second.own) to.by_crc.emplace(c, &s);
}
static bool load_list()   /* (g_list_lock held) */
{
    load(*find("mame"), g_mame);
    load(*find("naomi"), g_flycast);
    return !g_mame.sets.empty();
}
static std::set<uint32_t> checksums(const std::string &zip)
{
    std::set<uint32_t> r;
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (!mz_zip_reader_init_file(&z, zip.c_str(), 0)) return r;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z); i++) {
        mz_zip_archive_file_stat s;
        if (mz_zip_reader_file_stat(&z, i, &s) && !s.m_is_directory) r.insert(s.m_crc32);
    }
    mz_zip_reader_end(&z);
    return r;
}
static std::string lower(std::string s) { for (auto &c : s) c = (char)tolower((unsigned char)c); return s; }
/* how much of each set is in the ZIP: all of its own files first, then the ZIP's name, then the most files.
   (The name alone does not say it: a ZIP called as the main set is may hold the whole of another version, its two
   own files and the main set's. It is that version then, not a main set with parts missing.) */
static const std::pair<const std::string, Set> *best_of(const List &list, const std::set<uint32_t> &has, const std::string &called)
{
    std::map<const std::pair<const std::string, Set> *, int> found;
    for (const uint32_t c : has) for (auto [a, b] = list.by_crc.equal_range(c); a != b; ++a) found[a->second]++;
    const std::pair<const std::string, Set> *best = nullptr;
    double most = 0;
    for (const auto &[s, n] : found) {
        const auto &own = s->second.own;
        const std::set<uint32_t> need(own.begin(), own.end());
        const double part = (double)n / (double)need.size();
        if (part < 0.5) continue;
        const double score = (part >= 1 ? 5000 : part * 100) + n + (s->first == called ? 2000 : 0) + (s->second.also.empty() ? 0.5 : 0);
        if (score > most) { most = score; best = s; }
    }
    return best;
}
static bool lacks(const std::vector<uint32_t> &want, const std::set<uint32_t> &in) { for (uint32_t c : want) if (!in.count(c)) return true; return false; }
/* the game's ZIP, or one beside it that it also uses, is not whole: which. all: what they have together */
static std::string lacks_files(const List &list, const std::pair<const std::string, Set> &set, const std::string &zip, std::set<uint32_t> &all)
{
    const Set &s = set.second;
    if (lacks(s.own, all)) return "whole " + set.first + ".zip (parts are missing in this one)";
    if (!lacks(s.others, all)) return "";
    for (std::string up = s.also; !up.empty();) {   /* the rest is in the main set's ZIP, beside this one */
        const auto part = checksums((fs::u8path(zip).parent_path() / fs::u8path(up + ".zip")).u8string());
        all.insert(part.begin(), part.end());
        const auto it = list.sets.find(up);
        up = it == list.sets.end() ? "" : it->second.also;
    }
    return lacks(s.others, all) ? s.also + ".zip" : "";
}
/* a game of a board that Flycast plays. It opens the set by the name of its ZIP, and looks for the board's BIOS in that
   ZIP, beside it, and in its own folder, where the launcher puts the one it keeps (program()) */
static std::string bios_file(const std::string &bios) { return bios::folder() + "/" + bios + ".zip"; }
static bool flycast_set(const std::string &zip, const std::set<uint32_t> &has, const std::string &called, Match &m)
{
    const auto *best = best_of(g_flycast, has, called);
    if (!best) return false;
    const Set &s = best->second;
    m = {};
    m.engine = "naomi"; m.set = best->first; m.title = m.cover = s.title; m.players = s.players;
    if (const auto it = g_mame.sets.find(best->first); it != g_mame.sets.end()) {
        const Set &same = it->second;
        m.title = m.cover = same.title; m.year = same.year; m.maker = same.maker; m.players = same.players;
        if (const size_t at = m.title.rfind(" (GD"); at != std::string::npos && at) m.title.resize(at);   /* "Border Down (Rev A) (GDL-0023A)": the number of its disc */
    }
    const fs::path at = fs::u8path(zip).parent_path();
    auto all = has;
    m.need = lacks_files(g_flycast, *best, zip, all);
    if (m.need.empty() && !s.disc.empty()) {
        if (fs::u8path(zip).stem().u8string() != best->first) m.need = "name " + best->first + ".zip, with its disc beside it in " + best->first + "/" + s.disc + ".chd";
        else if (!there((at / fs::u8path(best->first) / fs::u8path(s.disc + ".chd")).u8string()) && (s.also.empty() || !there((at / fs::u8path(s.also) / fs::u8path(s.disc + ".chd")).u8string())))
            m.need = "disc of this game, " + best->first + "/" + s.disc + ".chd beside its ZIP";
    }
    bool starts = there(bios_file(s.bios)) || there((at / fs::u8path(s.bios + ".zip")).u8string()) || there((at / fs::u8path(s.bios + ".7z")).u8string());
    for (const uint32_t c : all) if (const auto it = g_flycast.bios.find(c); it != g_flycast.bios.end()) starts = true;   /* (it came with the game) */
    if (m.need.empty() && !starts) m.need = s.bios + ".zip (the BIOS of its arcade board)";
    return true;
}
bool arcade(const std::string &zip, Match &m)
{
    const std::lock_guard<std::mutex> lock(g_list_lock);
    if (!load_list()) return false;
    const auto has = checksums(zip);
    if (has.empty()) return false;
    const std::string called = lower(fs::u8path(zip).stem().u8string());
    if (flycast_set(zip, has, called, m)) return true;
    const auto *best = best_of(g_mame, has, called);
    if (!best) return false;
    const Set &s = best->second;
    m = {};
    m.engine = "mame"; m.set = best->first; m.title = s.title; m.year = s.year; m.maker = s.maker; m.players = s.players; m.weak = s.weak;
    auto all = has;
    m.need = lacks_files(g_mame, *best, zip, all);
    return true;
}
std::string board_bios(const std::string &zip)
{
    const std::lock_guard<std::mutex> lock(g_list_lock);
    if (!load_list() || g_flycast.bios.empty()) return "";
    const auto has = checksums(zip);
    std::string is;
    for (const uint32_t c : has) if (const auto it = g_flycast.bios.find(c); it != g_flycast.bios.end() && is.empty()) is = it->second;
    if (is.empty() || best_of(g_flycast, has, "") || best_of(g_mame, has, "")) return "";   /* (a game with its board's BIOS in its ZIP) */
    return is;
}

std::vector<std::pair<std::string, std::string>> arcade_games(const std::string &engine)
{
    const std::lock_guard<std::mutex> lock(g_list_lock);
    std::vector<std::pair<std::string, std::string>> all;
    if (load_list()) for (const auto &[set, s] : (engine == "naomi" ? g_flycast : g_mame).sets) all.emplace_back(s.title, set + ".zip" + (s.disc.empty() ? "" : ", and its disc"));
    std::sort(all.begin(), all.end());
    return all;
}
std::string arcade_covers(const std::string &engine, const std::string &set)
{
    if (engine != "naomi") return "MAME";
    const std::lock_guard<std::mutex> lock(g_list_lock);
    const auto it = load_list() ? g_flycast.sets.find(set) : g_flycast.sets.end();
    const std::string bios = it == g_flycast.sets.end() ? "" : it->second.bios;
    return bios == "awbios" ? "Atomiswave" : bios == "naomi2" ? "Sega - Naomi 2" : "Sega - Naomi";
}

std::string save_keys(const std::string &id, const std::string &set)
{
    if (id == "scummvm") return "Ctrl+F5: ScummVM's menu";   /* (its games save through a menu: their own, or ScummVM's for all of them) */
    if (id == "msx") return "F5 and F9. The MSX's own F5 key is F6";
    return id == "dolphin" || id == "nds" ? "SHIFT+F1 AND F1" : can_save(id, set) ? "F5 AND F9" : "MAME CANNOT SAVE THIS GAME";
}
static std::string windows(std::string p);
std::vector<std::string> environment(const std::string &id)
{
    if (id == "scummvm") return adventures::environment();
    /* openMSX keeps what it saves and its settings where these two say: without them, in the player's own documents */
    if (id == "msx") return { "OPENMSX_HOME=" + windows(home(id)), "OPENMSX_USER_DATA=" + windows(home(id) + "/share") };
    return {};
}
bool can_save(const std::string &id, const std::string &set)
{
    if (id != "mame") return true;
    const std::lock_guard<std::mutex> lock(g_list_lock);
    const auto s = load_list() ? g_mame.sets.find(set) : g_mame.sets.end();
    return s != g_mame.sets.end() && s->second.keeps;
}
bool nintendo_disc(const std::string &file, Match &m)
{
    std::ifstream f(fs::u8path(file), std::ios::binary);
    uint8_t b[0x8100] = {};
    f.read((char *)b, sizeof b);
    const std::streamsize n = f.gcount();
    auto big = [&](size_t at) { return (uint32_t)b[at] << 24 | b[at + 1] << 16 | b[at + 2] << 8 | b[at + 3]; };
    if (lower(fs::u8path(file).extension().u8string()) == ".dol") {   /* a program without a disc, as players make them */
        if (n < 0x100 || big(0) < 0x100 || big(0) >= 0x1000 || big(0x48) >> 28 != 8 || big(0xe0) >> 28 != 8) return false;
        m = {};
        m.engine = "dolphin";
        m.title = fs::u8path(file).stem().u8string();
        std::replace(m.title.begin(), m.title.end(), '_', ' ');
        for (const char c : m.title) if (isalnum((unsigned char)c)) m.set += (char)tolower((unsigned char)c);
        m.maker = "Wii and GameCube";
        return !m.set.empty();
    }
    size_t at = 0;                                          /* the disc's own header */
    if (n >= 0x100 && (!memcmp(b, "RVZ\1", 4) || !memcmp(b, "WIA\1", 4))) at = 0x58;
    else if (n >= 0x300 && !memcmp(b, "WBFS", 4)) at = (size_t)1 << b[8];   /* one sector in */
    else if (n >= 0x8100 && !memcmp(b, "CISO", 4)) at = 0x8000;
    if (at + 0x80 > (size_t)n) return false;
    const bool wii = big(at + 0x18) == 0x5d1c9ea3, cube = big(at + 0x1c) == 0xc2339f3d;
    if (!wii && !cube) return false;
    m = {};
    m.engine = "dolphin";
    for (int i = 0; i < 6; i++) if (isalnum(b[at + i])) m.set += (char)b[at + i];
    for (int i = 0; i < 0x40 && b[at + 0x20 + i]; i++) if (b[at + 0x20 + i] >= 32 && b[at + 0x20 + i] < 127) m.title += (char)b[at + 0x20 + i];
    while (!m.title.empty() && m.title.back() == ' ') m.title.pop_back();
    if (m.title.empty()) m.title = fs::u8path(file).stem().u8string();
    m.maker = wii ? "Wii" : "GameCube";
    return !m.set.empty();
}

/* "PLAYSTATION" is the system's name in the disc's own first page (sector 16) */
static bool is_playstation(const uint8_t *page) { return !memcmp(page, "\1CD001", 6) && !memcmp(page + 8, "PLAYSTATION", 11); }
static bool playstation_track(const std::string &file)
{
    std::ifstream f(fs::u8path(file), std::ios::binary);
    uint8_t b[64];
    for (const long at : { 16 * 2352L + 24, 16 * 2048L, 16 * 2352L + 16, 16 * 2448L + 24 }) {
        f.clear();
        if (f.seekg(at) && f.read((char *)b, sizeof b) && is_playstation(b)) return true;
    }
    return false;
}
bool playstation_disc(const std::string &file, Match &m)
{
    const fs::path p = fs::u8path(file);
    const std::string x = lower(p.extension().u8string());
    bool is = false;
    if (x == ".cue") {
        std::ifstream f(p);
        std::string line;
        while (!is && std::getline(f, line)) {
            const size_t a = line.find("FILE"), b = line.find('"'), c = line.rfind('"');
            if (a == std::string::npos) continue;
            std::string of = b != std::string::npos && c > b ? line.substr(b + 1, c - b - 1) : line.substr(a + 5, line.rfind(' ') - a - 5);
            is = playstation_track((p.parent_path() / fs::u8path(of)).u8string());
            break;   /* (the first track) */
        }
    } else if (x == ".chd") {
        chd_file *chd = nullptr;
        if (chd_open(file.c_str(), CHD_OPEN_READ, nullptr, &chd) == CHDERR_NONE) {
            const chd_header *h = chd_get_header(chd);
            const uint32_t at = 16 * 2448;
            if (h && h->hunkbytes >= 2448 && h->hunkbytes % 2448 == 0) {
                std::vector<uint8_t> hunk(h->hunkbytes);
                if (chd_read(chd, at / h->hunkbytes, hunk.data()) == CHDERR_NONE) {
                    const uint8_t *s = hunk.data() + at % h->hunkbytes;
                    is = is_playstation(s + 24) || is_playstation(s + 16) || is_playstation(s);
                }
            }
            chd_close(chd);
        }
    } else if (x == ".pbp") {   /* (a PSP file: a PlayStation game when its last part is a PlayStation disc) */
        std::ifstream f(p, std::ios::binary);
        uint8_t b[40] = {};
        char part[12] = {};
        f.read((char *)b, sizeof b);
        if (!memcmp(b, "\0PBP", 4) && f.seekg(b[36] | b[37] << 8 | b[38] << 16 | (uint32_t)b[39] << 24) && f.read(part, sizeof part - 1))
            is = !memcmp(part, "PSISOIMG", 8) || !memcmp(part, "PSTITLEIMG", 10);
    } else {
        if (discs::part(file) || (x != ".iso" && there(fs::path(p).replace_extension(".cue").u8string()))) return false;   /* (its .cue is the game) */
        is = playstation_track(file);
    }
    if (!is || discs::machine(file) == "ps2") return false;   /* (the second PlayStation's discs start the same way) */
    m = {};
    m.engine = "ps1";
    m.title = m.cover = p.stem().u8string();
    std::replace(m.title.begin(), m.title.end(), '_', ' ');
    for (unsigned char c : m.title) m.set += isalnum(c) || c >= 0x80 ? (char)c : '_';
    m.players = 2;
    return true;
}
/* the first 0x160 bytes of a game: the file's own, or those of the one such game in a ZIP. name: its file name */
static bool cartridge_head(const std::string &file, uint8_t *b, size_t size, std::string &name)
{
    static const std::set<std::string> kinds = { ".z64", ".n64", ".v64", ".nds" };
    const fs::path p = fs::u8path(file);
    const std::string x = lower(p.extension().u8string());
    if (kinds.count(x)) {
        std::ifstream f(p, std::ios::binary);
        name = p.stem().u8string();
        return !!f.read((char *)b, (std::streamsize)size);
    }
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (x != ".zip" || !mz_zip_reader_init_file(&z, file.c_str(), 0)) return false;
    int at = -1, more = 0;
    mz_zip_archive_file_stat s;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z); i++)
        if (mz_zip_reader_file_stat(&z, i, &s) && !s.m_is_directory && kinds.count(lower(fs::path(s.m_filename).extension().string()))) {
            if (at < 0) { at = (int)i; name = p.stem().u8string(); } else more++;
        }
    size_t n = 0;
    if (at >= 0 && !more)
        if (auto *in = mz_zip_reader_extract_iter_new(&z, (mz_uint)at, 0)) { n = mz_zip_reader_extract_iter_read(in, b, size); mz_zip_reader_extract_iter_free(in); }
    mz_zip_reader_end(&z);
    return n == size;
}
/* those bytes as the console has them: the files differ in their order (.v64, .n64) */
enum { NEITHER, IS_N64, IS_NDS };
static int in_order(uint8_t *b, size_t size)
{
    static const uint8_t swapped[] = { 0x37, 0x80, 0x40, 0x12 }, turned[] = { 0x40, 0x12, 0x37, 0x80 }, plain64[] = { 0x80, 0x37, 0x12, 0x40 };
    if (!memcmp(b, swapped, 4)) for (size_t i = 0; i < size; i += 2) std::swap(b[i], b[i + 1]);
    else if (!memcmp(b, turned, 4)) for (size_t i = 0; i < size; i += 4) { std::swap(b[i], b[i + 3]); std::swap(b[i + 1], b[i + 2]); }
    return !memcmp(b, plain64, 4) ? IS_N64 : (b[0x15c] | b[0x15d] << 8) == 0xcf56 ? IS_NDS : NEITHER;   /* (the checksum of the logo in every DS game) */
}
bool cartridge(const std::string &file, Match &m)
{
    uint8_t b[0x160];
    std::string name;
    if (!cartridge_head(file, b, sizeof b, name)) return false;
    const int is = in_order(b, sizeof b);
    const bool n64 = is == IS_N64;
    if (is == NEITHER) return false;
    m = {};
    m.engine = n64 ? "n64" : "nds";
    std::string inside;   /* the name in the game itself */
    for (int i = 0; i < (n64 ? 20 : 12); i++) if (const uint8_t c = b[(n64 ? 0x20 : 0) + i]; c >= 32 && c < 127) inside += (char)c;
    while (!inside.empty() && inside.back() == ' ') inside.pop_back();
    for (unsigned char c : lower(inside)) m.set += isalnum(c) ? (char)c : '_';
    m.title = name.substr(0, name.find_first_of("(["));   /* "Name (USA) (En,Fr)" */
    std::replace(m.title.begin(), m.title.end(), '_', ' ');
    while (!m.title.empty() && m.title.back() == ' ') m.title.pop_back();
    if (m.title.empty()) m.title = inside;
    if (m.set.empty()) m.set = m.engine;
    m.cover = name;
    m.players = n64 ? 4 : 1;
    return true;
}
/* a disc of another machine of ag_machines.h: what is on it says which (ag_discs.h) */
static bool console_disc(const std::string &file, Match &m)
{
    if (discs::part(file)) return false;   /* (the list beside it is the game) */
    const discs::Disc d = discs::read(file);
    const machines::Machine *machine = d.machine == "ps1" ? nullptr : machines::find(d.machine);
    if (!machine) return false;
    /* It is called as its file is. A file's name that says nothing ("disc.gdi" in the folder "Game Name"): as its folder
       is, and as the disc calls itself when that says nothing either. */
    static const std::set<std::string> nothing = { "game", "disc", "disk", "disc1", "disc 1", "image", "img", "track", "track01", "track1", "cd", "cdrom", "iso", "rom" };
    const fs::path p = fs::u8path(file);
    std::string called = p.stem().u8string();
    if (nothing.count(lower(called))) {
        std::error_code x;
        const std::string in = fs::absolute(p, x).parent_path().filename().u8string();
        called = !in.empty() && !nothing.count(lower(in)) ? in : !d.name.empty() ? d.name : called;
    }
    m = {};
    m.engine = d.machine;
    m.title = machines::title(called);
    m.cover = called;
    /* its saves go by that name and by a mark of the disc itself: two games in files of the same name stay two */
    for (const unsigned char c : called) m.set += isalnum(c) || c >= 0x80 ? (char)c : '_';
    size_t cut = std::min<size_t>(m.set.size(), 54);
    while (cut && cut < m.set.size() && ((unsigned char)m.set[cut] & 0xc0) == 0x80) cut--;   /* (not in the middle of a letter) */
    char mark[12];
    snprintf(mark, sizeof mark, "_%08x", (unsigned)d.mark);
    m.set = m.set.substr(0, cut) + mark;
    m.players = machine->players;
    return true;
}
bool disc(const std::string &file, Match &m)
{
    const std::string x = lower(fs::u8path(file).extension().u8string());
    static const std::set<std::string> wii = { ".iso", ".gcm", ".rvz", ".wia", ".wbfs", ".ciso", ".dol" }, ps = { ".cue", ".bin", ".img", ".iso", ".chd", ".pbp" },
        psp = { ".iso", ".cso", ".chd", ".pbp" }, other = { ".cue", ".bin", ".img", ".iso", ".chd", ".gdi", ".cdi", ".ccd" };
    return (wii.count(x) && nintendo_disc(file, m)) || (ps.count(x) && playstation_disc(file, m)) || (psp.count(x) && psp::game(file, m)) || (other.count(x) && console_disc(file, m)) || cartridge(file, m);
}

/* A game for DOS: a ZIP with DOS programs in it and no Windows ones, or a .dosz, which is such a ZIP. Its engine opens
   the ZIP itself, and what the game writes goes to the saves folder: the player's file stays as it is. */
static bool dos_game(const std::string &file, Match &m)
{
    const fs::path p = fs::u8path(file);
    const std::string x = lower(p.extension().u8string());
    if ((x != ".zip" && x != ".dosz") || !machines::find("dos")) return false;
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (!mz_zip_reader_init_file(&z, file.c_str(), 0)) return false;
    int dos = 0, windows = 0;
    bool packed = false;                 /* with the settings of DOSBox in it: packed as a DOS game, whatever else is there */
    uint32_t mark = 2166136261u;         /* of what is in it: two games in ZIPs of the same name stay two */
    mz_zip_archive_file_stat s;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z) && i < 20000; i++) {
        if (!mz_zip_reader_file_stat(&z, i, &s) || s.m_is_directory) continue;
        mark = (mark ^ (uint32_t)s.m_crc32) * 16777619u;
        mark = (mark ^ (uint32_t)s.m_uncomp_size) * 16777619u;
        const std::string name = lower(s.m_filename), e = name.size() > 4 ? name.substr(name.size() - 4) : "";
        if (e == ".com" && s.m_uncomp_size > 2 && s.m_uncomp_size < 65280) dos++;
        else if (e == "conf" && name.find("dosbox") != name.npos) packed = true;
        else if (e == ".exe" && s.m_uncomp_size > 64 && dos + windows < 60) {
            /* both begin with "MZ"; a Windows program says "PE" or "NE" where its newer part begins */
            uint8_t b[4096];
            size_t n = 0;
            if (auto *in = mz_zip_reader_extract_iter_new(&z, i, 0)) { n = mz_zip_reader_extract_iter_read(in, b, sizeof b); mz_zip_reader_extract_iter_free(in); }
            if (n < 64 || !((b[0] == 'M' && b[1] == 'Z') || (b[0] == 'Z' && b[1] == 'M'))) continue;
            const uint32_t at = b[0x3c] | b[0x3d] << 8 | b[0x3e] << 16 | (uint32_t)b[0x3f] << 24;
            const bool newer = b[0x18] >= 0x40 && at >= 0x40 && at + 2 <= n && ((b[at] == 'P' && b[at + 1] == 'E') || (b[at] == 'N' && b[at + 1] == 'E'));
            newer ? windows++ : dos++;
        }
    }
    mz_zip_reader_end(&z);
    if (x != ".dosz" && (!dos || (windows && !packed))) return false;
    const std::string stem = p.stem().u8string();
    m = {};
    m.engine = "dos";
    m.title = machines::title(stem);
    m.cover = stem;
    m.named = true;                      /* (no arcade set has programs for DOS in it) */
    m.players = machines::find("dos")->players;
    for (const unsigned char l : stem) m.set += isalnum(l) || l >= 0x80 ? (char)l : '_';
    size_t cut = std::min<size_t>(m.set.size(), 54);
    while (cut && cut < m.set.size() && ((unsigned char)m.set[cut] & 0xc0) == 0x80) cut--;
    char end[12];
    snprintf(end, sizeof end, "_%08x", (unsigned)mark);
    m.set = m.set.substr(0, cut) + end;
    return true;
}
bool console(const std::string &file, Match &m, bool added)
{
    if (dos_game(file, m)) return true;
    machines::Cartridge c;
    if (!machines::cartridge(file, c) || (c.guess && !added)) return false;
    if (!strcmp(c.machine->id, "n64") || !strcmp(c.machine->id, "nds")) return cartridge(file, m);   /* (these go by what the game calls itself, and so does what they saved) */
    m = {};
    m.engine = c.machine->id;
    m.title = machines::title(c.stem);
    m.players = c.machine->players;
    m.named = c.named;
    m.cover = c.stem;
    /* its saves go by the name of the game's file, in a ZIP or not: not too long for a folder */
    for (const unsigned char l : c.stem) m.set += isalnum(l) || l >= 0x80 ? (char)l : '_';
    size_t cut = std::min<size_t>(m.set.size(), 54);
    while (cut && cut < m.set.size() && ((unsigned char)m.set[cut] & 0xc0) == 0x80) cut--;   /* (not in the middle of a letter) */
    m.set = m.set.substr(0, cut) + "_" + c.mark;
    return true;
}

/* ---- playing ---- */
static void write_once(const std::string &file, const std::string &text)   /* (the player may change it: written when it is not there) */
{
    if (there(file)) return;
    std::error_code x;
    fs::create_directories(fs::u8path(file).parent_path(), x);
    std::ofstream(fs::u8path(file), std::ios::binary) << text;
}
static std::string mame_keys()
{
    std::string s = "<?xml version=\"1.0\"?>\n<!-- the keys of Arcade Games -->\n<mameconfig version=\"10\">\n  <system name=\"default\">\n    <input>\n";
    auto port = [&s](const std::string &type, const std::string &keys) { s += "      <port type=\"" + type + "\"><newseq type=\"standard\">" + keys + "</newseq></port>\n"; };
    static const char *first[] = { "A", "S", "D", "Z", "X", "C" }, *second[] = { "F", "G", "H", "V", "B", "N" };
    for (int p = 1; p <= 4; p++) {
        const std::string P = "P" + std::to_string(p) + "_", J = "JOYCODE_" + std::to_string(p) + "_";
        static const char *way[] = { "UP", "DOWN", "LEFT", "RIGHT" }, *arrows[] = { "UP", "DOWN", "LEFT", "RIGHT" }, *letters[] = { "I", "K", "J", "L" };
        for (int i = 0; i < 4; i++) {
            const std::string pad = J + (i < 2 ? "YAXIS_" : "XAXIS_") + way[i] + "_SWITCH OR " + J + "HAT1" + way[i];
            port(P + "JOYSTICK_" + way[i], p == 1 ? std::string("KEYCODE_") + arrows[i] + " OR " + pad : p == 2 ? std::string("KEYCODE_") + letters[i] + " OR " + pad : pad);
        }
        for (int i = 0; i < 6; i++) {
            const std::string pad = J + "BUTTON" + std::to_string(i + 1);
            port(P + "BUTTON" + std::to_string(i + 1), p == 1 ? std::string("KEYCODE_") + first[i] + " OR " + pad : p == 2 ? std::string("KEYCODE_") + second[i] + " OR " + pad : pad);
        }
        const std::string n = std::to_string(p);
        port("START" + n, "KEYCODE_" + n + " OR " + J + "START"); port("COIN" + n, "KEYCODE_" + std::to_string(p + 4) + " OR " + J + "SELECT");
    }
    port("UI_MENU", "KEYCODE_F1 OR KEYCODE_TAB"); port("UI_SAVE_STATE_QUICK", "KEYCODE_F5"); port("UI_LOAD_STATE_QUICK", "KEYCODE_F9");
    port("UI_SAVE_STATE", "KEYCODE_F6"); port("UI_LOAD_STATE", "KEYCODE_F7"); port("UI_PAUSE", "KEYCODE_P");
    for (const char *off : { "UI_FRAMESKIP_INC", "UI_FRAMESKIP_DEC", "UI_TOGGLE_CHEAT", "UI_ON_SCREEN_DISPLAY" }) port(off, "NONE");
    return s + "    </input>\n  </system>\n</mameconfig>\n";
}
/* melonDS and Flycast keep what they save beside themselves. So each runs from its folder of saved games: its files are linked
   there (copied where Windows cannot link), and brought up to date when the package has other ones. */
static bool lay_out(const std::string &base, const std::string &own)
{
    std::error_code x;
    fs::create_directories(fs::u8path(own), x);
    for (const auto &f : fs::recursive_directory_iterator(fs::u8path(base), x)) {
        const fs::path to = fs::u8path(own) / f.path().lexically_relative(fs::u8path(base));
        std::error_code y;
        if (f.is_directory(y)) { fs::create_directories(to, y); continue; }
        const auto size = f.file_size(y);
        std::error_code none;
        if (fs::exists(to, none) && fs::file_size(to, none) == size && !none && fs::last_write_time(to, none) == f.last_write_time(y)) continue;
        fs::remove(to, y);
        y.clear();
        fs::create_hard_link(f.path(), to, y);
        if (!y) continue;
        y.clear();
        if (!fs::copy_file(f.path(), to, fs::copy_options::overwrite_existing, y)) return false;
        fs::last_write_time(to, f.last_write_time(none), y);
    }
    return !x;
}
/* Up to version 0.7 a program of its own played the Nintendo 64 games. It ran from this folder, where the launcher had put its
   files: they go. What the games saved, its settings and its pictures stay */
static void without_old_n64(const std::string &own, const std::string &base)
{
    if (!there(own + "/RMG.exe")) return;
    std::error_code x;
    std::vector<fs::path> gone;
    for (const auto &f : fs::directory_iterator(fs::u8path(own), x)) {
        const std::string e = lower(f.path().extension().u8string());
        std::error_code y;
        if (f.is_regular_file(y) && (e == ".dll" || e == ".exe")) gone.push_back(f.path());
    }
    for (const auto &f : fs::recursive_directory_iterator(fs::u8path(base + "/Data"), x)) if (std::error_code y; f.is_regular_file(y)) gone.push_back(fs::u8path(own) / "Data" / f.path().lexically_relative(fs::u8path(base + "/Data")));
    for (const auto &p : gone) fs::remove(p, x);
    for (const char *d : { "Core", "Plugin", "iconengines", "imageformats", "networkinformation", "platforms", "styles", "tls" }) fs::remove_all(fs::u8path(own + "/" + d), x);
}
/* Nintendo DS: the numbers are the buttons of an Xbox controller (nds_buttons); the mouse is the pen */
static std::string nds_settings()
{
    return "PauseLostFocus = true\n\n[Instance0]\nSaveFilePath = \"\"\nSavestatePath = \"\"\n\n[Instance0.Joystick]\nA = 1\nB = 0\nX = 3\nY = 2\nL = 4\nR = 5\nSelect = 6\nStart = 7\n"
           "Up = 257\nRight = 258\nDown = 260\nLeft = 264\n";
}
/* the player's file stays alone: saved games go to the launcher's folder, wherever that is now */
static void nds_places(const std::string &file, const std::string &to)
{
    std::ifstream in(fs::u8path(file), std::ios::binary);
    std::string text, line, place = to;
    std::replace(place.begin(), place.end(), '\\', '/');
    while (std::getline(in, line)) {
        if (line.rfind("SaveFilePath =", 0) == 0) line = "SaveFilePath = \"" + place + "/saves\"";
        else if (line.rfind("SavestatePath =", 0) == 0) line = "SavestatePath = \"" + place + "/states\"";
        text += line + "\n";
    }
    in.close();
    std::ofstream(fs::u8path(file), std::ios::binary) << text;
    std::error_code x;
    fs::create_directories(fs::u8path(to + "/saves"), x);
    fs::create_directories(fs::u8path(to + "/states"), x);
}
/* In both scripts inside MAME: some games have switches of their own on keys that mean something here (Penguin Brothers: F1
   is its test mode, and F1 opens the menu). They lose those keys; the test mode is on F2 then, MAME's usual key for it. In a
   match (`match`) no key does anything in the game: it would be pressed on one side only, and the two games would come apart */
#define MAME_GAME_KEYS R"lua(
do
    local input, ours = m.input, { F1 = true, TAB = true, ESC = true, F5 = true, F6 = true, F7 = true, F9 = true, P = true }
    local none, taken, test = input:seq_from_tokens("NONE"), false, nil
    for _, port in pairs(m.ioport.ports) do
        for _, field in pairs(port.fields) do
            for _, kind in ipairs({ "standard", "increment", "decrement" }) do
                local keys = input:seq_to_tokens(field:input_seq(kind))
                local off = match and keys ~= "" and keys ~= "NONE"
                for key in keys:gmatch("KEYCODE_(%w+)") do off = off or ours[key] taken = taken or key == "F2" end
                if off then
                    field:set_input_seq(kind, none)
                    if not match and m.ioport:input_type_to_token(field.type, field.player) == "SERVICE" then test = field end
                end
            end
        end
    end
    if test and not taken then test:set_input_seq("standard", input:seq_from_tokens("KEYCODE_F2")) end
end
)lua"
/* the game's last screen is its picture in the library: taken a while after the start, and when the game is closed */
static const char mame_picture[] =
    "local m, match = manager.machine, false\n" MAME_GAME_KEYS
    "local function take()\n"
    "    for _, s in pairs(manager.machine.screens) do s:snapshot(\"last/\" .. manager.machine.system.name .. \".png\") return end\n"
    "end\n"
    "at_the_end = emu.add_machine_stop_notifier(take)\n"
    "emu.wait(20)\n"
    "take()\n";
/* ---- Dreamcast: Flycast ----
   It keeps what it saves beside itself, so it runs from its folder of saved games, as melonDS does. Nothing is sent to anybody.
   The four controllers are plugged in, each with a memory card: the first real controller is player 1 (with the keys),
   the second player 2, and so on.
   It draws on the thread that plays (rend.ThreadedRendering = no): with a thread of its own for drawing, Flycast 2.7 often
   stood still for good after a saved game was loaded while the game ran (F9), on the PC this was made on. So it did not
   in any of the runs with one thread. A player with a slow PC may switch it back in Flycast's own settings. */
static const char dc_settings[] =
    "[config]\nDiscordPresence = no\nFetchBoxart = no\nUploadCrashLogs = no\nrend.ThreadedRendering = no\n\n"
    "[input]\ndevice2 = 0\ndevice2.1 = 1\ndevice3 = 0\ndevice3.1 = 1\ndevice4 = 0\ndevice4.1 = 1\n";
/* Its keyboard, for the first player: which key is what comes from ag_program_buttons.h. It takes one key for one button.
   F5 and F9 are its quick save and load, which are a file of their own (not the one it writes at the end). An arcade board
   has a file of its own */
static const char dc_keys[] =
    "[analog]\n\n[combo]\n\n[digital]\n\n"
    "[emulator]\ndead_zone = 10\nmapping_name = Keyboard\nrumble_power = 100\nsaturation = 100\nversion = 4\n";
/* the player's file under another name: a link to it, or a copy where the drive has no links */
static void link_file(const std::string &from, const std::string &to)
{
    std::error_code x;
    const fs::path t = fs::u8path(to);
    fs::create_directories(t.parent_path(), x);
    fs::remove(t, x);
    x.clear();
    fs::create_hard_link(fs::u8path(from), t, x);
    if (x) { x.clear(); fs::copy_file(fs::u8path(from), t, fs::copy_options::overwrite_existing, x); }
}
/* Flycast knows an arcade game by the name of its ZIP, and looks for the ZIP it shares files with beside it: one that is
   called otherwise gets a link with the right name. The BIOS that the launcher keeps goes where Flycast looks for one */
static std::string flycast_file(const std::string &own, const std::string &set, const std::string &file)
{
    std::string also, bios;
    {
        const std::lock_guard<std::mutex> lock(g_list_lock);
        const auto it = load_list() ? g_flycast.sets.find(set) : g_flycast.sets.end();
        if (it != g_flycast.sets.end()) { also = it->second.also; bios = it->second.bios; }
    }
    std::error_code x, y;
    if (const std::string kept = bios_file(bios), to = own + "/data/" + bios + ".zip"; !bios.empty() && there(kept) && fs::file_size(fs::u8path(to), x) != fs::file_size(fs::u8path(kept), y)) link_file(kept, to);
    const fs::path p = fs::u8path(file);
    if (p.stem().u8string() == set) return file;
    const std::string more = (p.parent_path() / fs::u8path(also + ".zip")).u8string();
    if (!also.empty() && there(more)) link_file(more, own + "/roms/" + also + ".zip");
    link_file(file, own + "/roms/" + set + ".zip");
    return own + "/roms/" + set + ".zip";
}
/* It puts a picture of the screen into what it saves: "FLYSAVE1", a date, a version, the picture's size, the picture (PNG) */
static std::string dc_picture(const std::string &dir)
{
    const std::string state = newest(dir, ".state"), to = dir + "/picture.png";
    if (state.empty()) return "";
    std::error_code x;
    if (there(to) && fs::last_write_time(fs::u8path(to), x) >= fs::last_write_time(fs::u8path(state), x)) return to;
    std::ifstream in(fs::u8path(state), std::ios::binary);
    uint8_t h[24];
    if (!in.read((char *)h, sizeof h) || memcmp(h, "FLYSAVE1", 8)) return "";
    const uint32_t size = h[20] | h[21] << 8 | h[22] << 16 | (uint32_t)h[23] << 24;
    if (size < 64 || size > 16u << 20) return "";
    std::vector<char> png(size);
    if (!in.read(png.data(), size) || memcmp(png.data(), "\x89PNG", 4)) return "";
    { std::ofstream o(fs::u8path(to + ".part"), std::ios::binary); if (!o.write(png.data(), size)) return ""; }
    fs::remove(fs::u8path(to), x);
    x.clear();
    fs::rename(fs::u8path(to + ".part"), fs::u8path(to), x);
    return x ? "" : to;
}
/* ---- PlayStation 2: PCSX2 ----
   It keeps everything below the folder it is told (in a folder "PCSX2" there), so it runs where it is in the package.
   Its own paths are Windows paths: with "/" in them it does not find its files.
   Its settings are written once, and are the player's after that. What is not in them is as PCSX2 has it by itself.
     - No questions at the start or the end: the first-time pages are done, closing the window does not ask.
     - When the game's window is closed PCSX2 saves where the game is, and Continue starts there. (So it has its main
       window, with the game in it: with the game in a window of its own, closing that one saves nothing.)
     - F5 and F9 save and load, as everywhere here. F11 is full screen, P pauses, Esc is PCSX2's own menu (Esc again:
       back to the game). A disc without a game number cannot be saved so: F5 brings PCSX2's notice, Enter goes on.
     - Nothing is fetched or sent: no look for updates, no achievements, no Discord.
     - The BIOS is the player's: the one that ag_bios.h keeps, in its folder.
     - Player 1: the keys that are chosen in this launcher (ag_program_buttons.h), and the first controller. Player 2: the
       second controller, and keys where some are chosen. */
static std::string ps2_settings()
{
    std::string bios;
    for (const auto &f : bios::all) if (!strcmp(f.machine, "ps2")) bios = f.name;
    std::string t =
        "[UI]\nSettingsVersion = 1\nInhibitScreensaver = true\nConfirmShutdown = false\nStartPaused = false\nPauseOnFocusLoss = false\n"
        "StartFullscreen = false\nDoubleClickTogglesFullscreen = true\nHideMouseCursor = true\nRenderToSeparateWindow = false\n"
        "HideMainWindowWhenRunning = false\nDisableWindowResize = false\nPreferEnglishGameList = false\nTheme = darkfusionblue\n"
        "SetupWizardIncomplete = false\n\n"
        "[AutoUpdater]\nCheckAtStartup = false\n\n"
        "[Folders]\nBios = ..\\..\\system\n\n"
        "[Filenames]\nBIOS = " + bios + "\n\n"
        "[EmuCore]\nSaveStateOnShutdown = true\nEnableDiscordPresence = false\n\n"
        "[Achievements]\nEnabled = false\n\n"
        "[InputSources]\nKeyboard = true\nMouse = true\nSDL = true\nDInput = false\nXInput = false\nSDLControllerEnhancedMode = true\nSDLPS5PlayerLED = true\n\n"
        "[Hotkeys]\nToggleFullscreen = Keyboard/F11\nToggleFullscreen = Keyboard/Alt & Keyboard/Return\nSaveStateToSlot = Keyboard/F5\n"
        "LoadStateFromSlot = Keyboard/F9\nOpenPauseMenu = Keyboard/Escape\nToggleTurbo = Keyboard/Tab\nScreenshot = Keyboard/F8\n\n"
        "[Pad]\nMultitapPort1 = false\nMultitapPort2 = false\nPointerXScale = 8\nPointerYScale = 8\n\n";
    for (int player = 0; player < 2; player++) {
        const std::string n = std::to_string(player + 1), c = "SDL-" + std::to_string(player) + "/";
        t += "[Pad" + n + "]\nType = DualShock2\nInvertL = 0\nInvertR = 0\nDeadzone = 0\nAxisScale = 1.33\nLargeMotorScale = 1\nSmallMotorScale = 1\n"
             "ButtonDeadzone = 0\nPressureModifier = 0.5\n";
        t += "LargeMotor = " + c + "LargeMotor\nSmallMotor = " + c + "SmallMotor\n\n";
    }
    return t;
}
static std::string windows(std::string p) { std::replace(p.begin(), p.end(), '/', '\\'); return p; }
/* What PCSX2 saved when a game was closed, "": nothing. It calls that file by the game's own number and a checksum of
   its program ("SLUS-20328 (833FE0A4).resume.p2s"), which only PCSX2 works out. So each game has a log of its own (told
   at its start), and PCSX2 says both in it: the last time it says them is the disc that is in. A game without such a
   number (some that players made) is not saved by it.
   The log is read again when it has changed, and not more often than every two seconds: PCSX2 writes to it while the
   game runs. */
static std::string ps2_state(const std::string &set)
{
    struct Known { fs::file_time_type at{}; std::chrono::steady_clock::time_point read{}; std::string file; };
    static std::mutex lock;
    static std::map<std::string, Known> known;
    const std::string own = home("ps2"), log = own + "/games/" + set + ".txt";
    std::error_code x;
    const auto at = fs::last_write_time(fs::u8path(log), x);
    if (x) return "";
    std::lock_guard<std::mutex> hold(lock);
    Known &k = known[set];
    const auto now = std::chrono::steady_clock::now();
    if (k.at != at && (k.read == std::chrono::steady_clock::time_point{} || now - k.read >= std::chrono::seconds(2))) {
        k.at = at;
        k.read = now;
        k.file.clear();
        std::ifstream in(fs::u8path(log), std::ios::binary);
        std::string line, serial, crc;
        auto said = [&](const char *word, std::string &to) {   /* "[    0.1923]   Serial: XUMP-00110" */
            const size_t w = line.find(word);
            if (w == line.npos || line.find_first_not_of(' ', line.find(']') + 1) != w) return;
            to = line.substr(w + strlen(word));
            while (!to.empty() && (to.back() == '\r' || to.back() == ' ')) to.pop_back();
        };
        while (std::getline(in, line)) { said("Serial: ", serial); said("CRC: ", crc); }
        const bool hex = crc.size() == 8 && crc.find_first_not_of("0123456789ABCDEF") == crc.npos;
        if (!serial.empty() && hex && serial.find_first_of("/\\:*?\"<>|") == serial.npos) k.file = own + "/PCSX2/sstates/" + serial + " (" + crc + ").resume.p2s";
    }
    return !k.file.empty() && there(k.file) ? k.file : "";
}
/* the picture of the screen that PCSX2 puts into what it saves (a ZIP; the picture is in it as it is) */
static std::string ps2_picture(const std::string &set)
{
    const std::string state = ps2_state(set), to = home("ps2") + "/games/" + set + ".png";
    if (state.empty()) return "";
    std::error_code x;
    if (there(to) && fs::last_write_time(fs::u8path(to), x) >= fs::last_write_time(fs::u8path(state), x)) return to;
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (!mz_zip_reader_init_file(&z, state.c_str(), 0)) return "";
    size_t size = 0;
    void *png = mz_zip_reader_extract_file_to_heap(&z, "Screenshot.png", &size, 0);
    mz_zip_reader_end(&z);
    bool ok = png && size > 64 && !memcmp(png, "\x89PNG", 4);
    if (ok) { std::ofstream o(fs::u8path(to + ".part"), std::ios::binary); ok = !!o.write((const char *)png, (std::streamsize)size); }
    mz_free(png);
    if (!ok) return "";
    fs::remove(fs::u8path(to), x);
    x.clear();
    fs::rename(fs::u8path(to + ".part"), fs::u8path(to), x);
    return x ? "" : to;
}
/* ---- MSX: openMSX ----
   Its free BIOS (C-BIOS) is in it and runs cartridges, so these need nothing from the player. A disk or a tape needs an
   MSX's own BIOS, which is not in it: those are not taken yet.
   What it saves and its settings are below the folder that its environment names (environment() above).
   A game is told to it by a script in its own language, written anew at each start:
     - F5 and F9 save and load, as everywhere here. The MSX has a key F5 of its own, and some games ask for it: that
       one is F6 here.
     - When the window is closed it saves where the game is, and Continue starts there.
   Its own keys stay: F10 its console, F11 full screen, F12 no sound, Page Up a second back in time, Pause; and its menu
   at the top of the window when the mouse goes there. The keyboard is the MSX's keyboard (most games: the arrows and
   Space). A controller is the MSX's joystick by itself.
   Its small windows over the picture (the setup at the first start, the bar of the time, the lamps) are off at first:
   that file is written once, and is the player's after that. */
static std::string msx_name(const std::string &set)   /* (in its script and of its files: plain letters, so nothing has to be written in a special way) */
{
    std::string n;
    for (const unsigned char c : set) n += c < 0x80 && isalnum(c) ? (char)c : '_';
    return n;
}
static std::vector<std::string> msx_command(const std::string &program, const std::string &own, const std::string &set, const std::string &file, bool fullscreen, bool go_on)
{
    const std::string name = msx_name(set);
    std::error_code x;
    fs::create_directories(fs::u8path(own + "/games"), x);
    write_once(own + "/share/imgui.ini", "[openmsx][machine]\nshowQuickSetupEditor=0\n\n[openmsx][reverse bar]\nshow=0\n\n[openmsx][OSD icons]\nshow=0\n");
    std::string game = file;
    if (lower(fs::u8path(file).extension().u8string()) == ".zip") {   /* (of a ZIP it would take the first file, whatever that is: the game is taken out for it) */
        machines::Cartridge c;
        std::vector<uint8_t> data;
        std::string ending;
        if (!machines::cartridge(file, c) || !machines::read(file, c.entry, data, ending)) return {};
        game = own + "/games/" + name + "." + (ending.empty() ? "rom" : ending);
        if (!there(game) || fs::file_size(fs::u8path(game), x) != data.size()) {
            { std::ofstream o(fs::u8path(game + ".part"), std::ios::binary); if (!o.write((const char *)data.data(), (std::streamsize)data.size())) return {}; }
            fs::remove(fs::u8path(game), x);
            x.clear();
            fs::rename(fs::u8path(game + ".part"), fs::u8path(game), x);
            if (x) return {};
        }
    }
    const std::string script = own + "/games/" + name + ".tcl";
    {
        std::ofstream o(fs::u8path(script), std::ios::binary);
        o << "# Arcade Games writes this file anew at each start of the game\n"
             "set fullscreen " << (fullscreen ? "on" : "off") << "\n"
             "bind F5 {if {[catch {savestate " << name << "}]} {catch {message {It could not be saved}}} else {catch {message {Saved}}}}\n"
             "bind F9 {if {[catch {loadstate " << name << "}]} {catch {message {Nothing is saved yet: F5 saves}}}}\n"
             "bind F6 {keymatrixdown 7 0x02}\n"
             "bind F6,release {keymatrixup 7 0x02}\n"
             "after quit {catch {savestate " << name << ".resume}}\n";
        for (const auto &l : options::lines("msx", options::changed("msx") || there(own + "/chosen.txt"))) o << "catch {" << l.section << " " << l.name << " " << l.value << "}\n";
        if (options::changed("msx")) write_once(own + "/chosen.txt", "Something was chosen in AG Settings: openMSX keeps what it is told, so it is told all of it each time\n");
        if (go_on) o << "catch {loadstate " << name << ".resume}\n";
        if (!o) return {};
    }
    return { program, "-cart", windows(game), "-script", windows(script) };
}
/* what this launcher writes for itself, each time anew */
static void write_new(const std::string &file, const std::string &text)
{
    { std::ifstream f(fs::u8path(file), std::ios::binary); if (f && std::string(std::istreambuf_iterator<char>(f), {}) == text) return; }
    std::error_code x;
    fs::create_directories(fs::u8path(file).parent_path(), x);
    std::ofstream(fs::u8path(file), std::ios::binary) << text;
}
/* MAME stops before a game to say what of it is not perfect, until a key is pressed. It does not when it has no picture,
   and this small part of ours says so once the picture is there. (The library says which games do not work well) */
static const char plugin_words[] = "{ \"plugin\": { \"name\": \"arcadegames\", \"description\": \"Arcade Games\", \"version\": \"1\", \"author\": \"Arcade Games\", \"type\": \"plugin\", \"start\": \"false\" } }\n";
static const char plugin_script[] =
    "local it = { name = \"arcadegames\", version = \"1\", description = \"Arcade Games\", license = \"GPL-3.0-only\", author = { name = \"Arcade Games\" } }\n"
    "function it.startplugin()\n"
    "    emu.register_before_load_settings(function() manager.options.entries.video:value(\"none\") end)\n"
    "end\n"
    "return it\n";
/* MAME's own menu and its messages in this launcher's font and dark colours (arcade_look.cpp, set_theme). Put in once, where
   MAME's own were still: what a player changes in MAME's menu afterwards stays */
static void mame_look(const std::string &own)
{
    struct Line { const char *file, *name, *mames, *ours; };
    static const Line look[] = {
#ifdef _WIN32
        { "mame.ini", "uifont", "default", "\"Segoe UI\"" },
#endif
        { "ui.ini", "font_rows", "30", "36" }, { "ui.ini", "ui_border_color", "ffffffff", "ff374a41" }, { "ui.ini", "ui_bg_color", "ef101030", "f50e1713" },
        { "ui.ini", "ui_text_color", "ffffffff", "ffe2ebe6" }, { "ui.ini", "ui_text_bg_color", "ef000000", "f50e1713" }, { "ui.ini", "ui_subitem_color", "ffffffff", "ffb4c6bc" },
        { "ui.ini", "ui_clone_color", "ff808080", "ff9fb3a8" }, { "ui.ini", "ui_unavail_color", "ff404040", "ff5f7369" }, { "ui.ini", "ui_dipsw_color", "ffffff00", "ffffc857" },
        { "ui.ini", "ui_slider_color", "ffffffff", "fff33340" }, { "ui.ini", "ui_gfxviewer_color", "ef101030", "f50e1713" },
        { "ui.ini", "ui_selected_color", "ffffff00", "ffffffff" }, { "ui.ini", "ui_selected_bg_color", "ef808000", "fff33340" },
        { "ui.ini", "ui_mouseover_color", "ffffff80", "ffffffff" }, { "ui.ini", "ui_mouseover_bg_color", "70404000", "ff2a3d34" },
        { "ui.ini", "ui_mousedown_color", "ffffff80", "ffffffff" }, { "ui.ini", "ui_mousedown_bg_color", "b0606000", "ff374a41" },
    };
    const std::string done = own + "/look-1.txt";
    if (there(done)) return;
    for (const std::string file : { "mame.ini", "ui.ini" }) {
        std::ifstream in(fs::u8path(own + "/" + file), std::ios::binary);
        std::string text, line;
        std::set<std::string> have;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t n = std::min(line.find(' '), line.size()), v = line.find_first_not_of(' ', n);
            for (const auto &l : look) if (file == l.file && line.substr(0, n) == l.name) {
                have.insert(l.name);
                if (v != std::string::npos && line.substr(v) == l.mames) line = std::string(l.name) + " " + l.ours;
            }
            text += line + "\n";
        }
        in.close();
        for (const auto &l : look) if (file == l.file && !have.count(l.name)) text += std::string(l.name) + " " + l.ours + "\n";
        if (!text.empty()) write_new(own + "/" + file, text);
    }
    write_new(done, "MAME's menu was given the launcher's colours. Without this file it is given them again.\n");
}
/* MAME's keys when the launcher has the players' controllers and keys: its own do nothing in the game, but it can still be
   called with F1, or Start and Select together, and its menu works with a controller. match: nothing that would stop, save
   or change one side's game alone */
static std::string link_keys(bool match)
{
    std::string s = "<?xml version=\"1.0\"?>\n<!-- Arcade Games, while the launcher has the controllers -->\n<mameconfig version=\"10\">\n  <system name=\"default\">\n    <input>\n";
    auto port = [&s](const std::string &type, const std::string &keys) { s += "      <port type=\"" + type + "\"><newseq type=\"standard\">" + keys + "</newseq></port>\n"; };
    for (int p = 1; p <= 4; p++) {
        const std::string n = std::to_string(p), P = "P" + n + "_";
        for (const char *stick : { "JOYSTICK_", "JOYSTICKLEFT_", "JOYSTICKRIGHT_" }) for (const char *way : { "UP", "DOWN", "LEFT", "RIGHT" }) port(P + stick + way, "NONE");
        for (int i = 1; i <= 8; i++) port(P + "BUTTON" + std::to_string(i), "NONE");
        for (const char *t : { "START", "COIN" }) port(t + n, "NONE");
        for (const char *t : { "START", "SELECT" }) port(P + t, "NONE");
    }
    auto pads = [](const std::string &what) { std::string t; for (int j = 1; j <= 4; j++) t += " OR JOYCODE_" + std::to_string(j) + "_" + what; return t; };
    if (match) {
        for (const char *off : { "UI_MENU", "UI_SAVE_STATE_QUICK", "UI_LOAD_STATE_QUICK", "UI_SAVE_STATE", "UI_LOAD_STATE", "UI_PAUSE", "UI_PAUSE_SINGLE", "UI_REWIND_SINGLE", "UI_RESET_MACHINE", "UI_SOFT_RESET",
                                 "UI_THROTTLE", "UI_FAST_FORWARD", "UI_SHOW_GFX", "UI_SHOW_PROFILER", "UI_TOGGLE_UI", "UI_DEBUG_BREAK" }) port(off, "NONE");
    } else {
        std::string both;
        for (int j = 1; j <= 4; j++) both += " OR JOYCODE_" + std::to_string(j) + "_START JOYCODE_" + std::to_string(j) + "_SELECT";
        port("UI_MENU", "KEYCODE_F1 OR KEYCODE_TAB" + both);
        port("UI_UP", "KEYCODE_UP" + pads("HAT1UP") + pads("YAXIS_UP_SWITCH")); port("UI_DOWN", "KEYCODE_DOWN" + pads("HAT1DOWN") + pads("YAXIS_DOWN_SWITCH"));
        port("UI_LEFT", "KEYCODE_LEFT" + pads("HAT1LEFT") + pads("XAXIS_LEFT_SWITCH")); port("UI_RIGHT", "KEYCODE_RIGHT" + pads("HAT1RIGHT") + pads("XAXIS_RIGHT_SWITCH"));
        port("UI_SELECT", "KEYCODE_ENTER NOT KEYCODE_LALT NOT KEYCODE_RALT OR KEYCODE_ENTERPAD" + pads("BUTTON1")); port("UI_BACK", "KEYCODE_ESC" + pads("BUTTON2"));
        port("UI_SAVE_STATE_QUICK", "KEYCODE_F5"); port("UI_LOAD_STATE_QUICK", "KEYCODE_F9"); port("UI_SAVE_STATE", "KEYCODE_F6"); port("UI_LOAD_STATE", "KEYCODE_F7"); port("UI_PAUSE", "KEYCODE_P");
    }
    for (const char *off : { "UI_FRAMESKIP_INC", "UI_FRAMESKIP_DEC", "UI_TOGGLE_CHEAT", "UI_ON_SCREEN_DISPLAY" }) port(off, "NONE");
    return s + "    </input>\n  </system>\n</mameconfig>\n";
}
/* The script inside MAME (ag_link.h: what is said on the way). The players' controls come from the launcher: a game on
   this PC goes on with the last ones, a match waits for those of each frame */
static const char link_script[] = R"lua(
local m = manager.machine
local match, final = os.getenv("AG_LINK_MATCH") == "1", tonumber(os.getenv("AG_LINK_LAST") or "")
local wire = emu.file("", "rw")
if wire:open("socket.127.0.0.1:" .. os.getenv("AG_LINK_PORT")) then print("link: no way to the launcher") m:exit() return end
)lua" MAME_GAME_KEYS R"lua(
local bits = { UP = 0, DOWN = 1, LEFT = 2, RIGHT = 3 }
local all, own, special, two, six, names = {}, {}, 0, 0, 0, {}
for tag, port in pairs(m.ioport.ports) do
    for name, field in pairs(port.fields) do
        local token = m.ioport:input_type_to_token(field.type, field.player)
        local p, stick, way = token:match("^P(%d+)_JOYSTICK(%a*)_(%a+)$")
        local e
        if way and bits[way] then
            e = { p = p, bit = bits[way] + (stick == "RIGHT" and 8 or 0), four = field.way == 4 and stick ~= "RIGHT" }
            if stick == "RIGHT" then two = 2 end
        else
            local n
            p, n = token:match("^P(%d+)_BUTTON(%d+)$")
            n = tonumber(n)
            if n and n <= 8 then
                e = { p = p, bit = 3 + n }
                if n == 6 then six = 1 end
                if p == "1" then names[n] = field.name:gsub("^P1 ", "") end
            elseif n then special = 1
            else
                n, p = token:match("^(%a+)(%d+)$")
                if n ~= "START" and n ~= "COIN" then p, n = token:match("^P(%d+)_(%a+)$") end
                if n == "START" then e = { p = p, bit = 12 } elseif n == "COIN" or n == "SELECT" then e = { p = p, bit = 13 } end
            end
        end
        if field.is_analog or token:find("MAHJONG") or token:find("HANAFUDA") or token:find("GAMBLE") or token:find("KEYPAD") or token:find("POKER") or token:find("SLOT") then special = 1 end
        if e then
            e.p = tonumber(e.p)
            e.field = field
            if e.p <= 4 then
                all[#all + 1] = e
                if e.bit < 12 and not field.cocktail then own[e.p] = true end
            end
        end
    end
end
if two == 2 then   -- the second stick is where buttons 5 to 8 are
    local some = {}
    for _, e in ipairs(all) do if e.bit < 8 or e.bit > 11 or e.field.way > 0 then some[#some + 1] = e end end
    all, six = some, 0
end
local players = own[4] and 4 or own[3] and 3 or own[2] and 2 or 1
local turns = not own[2]          -- one stick that the players take in turns: both have it
print(string.format("link: %d players, %d controls%s%s%s", players, #all, two == 2 and ", two sticks" or "", six == 1 and ", six buttons" or "", special == 1 and ", more than sticks and buttons" or ""))
for n = 1, 8 do if names[n] then print("link: button " .. n .. " is " .. names[n]) end end

local sticks = { {}, {}, {}, {} }
local function four(s, d)         -- a stick that knows four ways only: of two at once, the newer
    local r = d
    if d & 3 ~= 0 and d & 12 ~= 0 then
        local new = d & ~(s.last or 0)
        if new & 3 ~= 0 and new & 12 == 0 then r = d & 3
        elseif new & 12 ~= 0 and new & 3 == 0 then r = d & 12
        elseif d & (s.out or 0) ~= 0 then r = d & s.out
        else r = d & 3 end
    end
    s.last, s.out = d, r
    return r
end
local function put(v)
    if turns then local b = (v[1] | v[2]) & 0xfff v[1] = v[1] | b end
    local w = {}
    for p = 1, 4 do w[p] = v[p] & ~15 | four(sticks[p], v[p] & 15) end
    for _, e in ipairs(all) do e.field:set_value((e.four and w or v)[e.p] >> e.bit & 1) end
end

local n, inbox = 0, ""
local function more() local x = wire:read(4096) if x and #x > 0 then inbox = inbox .. x return true end end
local t0 = os.time()
repeat more() until #inbox > 0 or os.time() - t0 > 15
inbox = inbox:sub(2)
wire:write(string.pack("<c2BBBI2B", "AG", six + two, players, special, 0, 0))

local shares, words = {}, 0       -- a match: a sum of the game's memories, some of each every time when they are large
for tag, share in pairs(m.memory.shares) do shares[#shares + 1] = { tag = tag, share = share } words = words + share.size // 4 end
table.sort(shares, function(a, b) return a.tag < b.tag end)
local step = math.max(1, (words + 32767) // 32768)
local function sum()
    local h, from = 5381, n // 300 % step
    for _, s in ipairs(shares) do
        for a = from * 4, s.share.size - 4, step * 4 do h = (h * 33 + s.share:read_u32(a)) & 0xffffffff end
    end
    return h
end

frames = emu.add_machine_frame_notifier(function()
    if match then
        local summed = n > 0 and n % 300 == 0
        wire:write(string.pack("<I4I4", summed and 1 or 0, summed and sum() or 0))
        local since = os.time()
        while not (more() or #inbox >= 8) do
            if os.time() - since > (n > 0 and 15 or 90) then print("link: the launcher does not answer") m:exit() return end   -- (the other player's game may take long to start: ag_online.cpp, kStart)
        end
        while #inbox < 8 do more() end
    else while more() do end end
    n = n + 1
    local at = match and 1 or #inbox - #inbox % 8 - 7
    if at > 0 and #inbox >= 8 then
        local v = { string.unpack("<I2I2I2I2", inbox, at) }
        inbox = inbox:sub(at + 8)
        if v[1] == 0xffff and v[4] == 0xffff then m:exit() return end
        put(v)
    end
    if final and (n % 600 == 0 or n == final) then m.video:snapshot() end
    if n == final then m:exit() end
end)

-- the game's last screen is its picture in the library: taken a while after the start, and when the game is closed
if not match then
    local function take()
        for _, s in pairs(m.screens) do s:snapshot("last/" .. m.system.name .. ".png") return end
    end
    at_the_end = emu.add_machine_stop_notifier(take)
    emu.wait(20)
    take()
end
)lua";

/* ---- Dolphin's controllers: this launcher's own four, which Dolphin finds as a "DSU" server on this PC (ag_play.cpp) ----
   A file the player changed in Dolphin's own window stays theirs: `kept` beside it is what was written here last */
static const char dolphin_keys[] = "[GCPad1]\nDevice = DInput/0/Keyboard Mouse\nButtons/A = `A`\nButtons/B = `S`\nButtons/X = `D`\nButtons/Y = `Z`\nButtons/Z = `C`\n"
    "Buttons/Start = `1` | `RETURN`\nMain Stick/Up = `UP`\nMain Stick/Down = `DOWN`\nMain Stick/Left = `LEFT`\nMain Stick/Right = `RIGHT`\nTriggers/L = `Q`\nTriggers/R = `W`\n"
    "C-Stick/Up = `I`\nC-Stick/Down = `K`\nC-Stick/Left = `J`\nC-Stick/Right = `L`\nD-Pad/Up = `T`\nD-Pad/Down = `G`\nD-Pad/Left = `F`\nD-Pad/Right = `H`\n";
static std::string text_of(const std::string &file) { std::ifstream f(fs::u8path(file), std::ios::binary); return { std::istreambuf_iterator<char>(f), {} }; }
static int controllers() { int n = 0; for (auto *c : ngl::open_pads()) n += c != nullptr; return n; }
/* melonDS reads the controller itself, by its plain numbers, and every kind of controller has other ones. So player 1's are
   written before every start (devices.h, PlainPad). Where the player has set a button in melonDS, and none in this launcher,
   all stay as they are: `note` holds what was written last */
static void nds_buttons(const std::string &set, const std::string &file, const std::string &note)
{
    static const char *const names[12] = { "A", "B", "X", "Y", "L", "R", "Select", "Start", "Up", "Down", "Left", "Right" };
    static const int first[12] = { 1, 0, 3, 2, 4, 5, 6, 7, 257, 260, 264, 258 };   /* (nds_settings) */
    int places[12];
    const bool chosen = program_buttons::ds_pad(set, places);
    const auto pad = ngl::plain_pad(places);
    if (pad.place < 0) return;
    std::vector<std::string> lines;
    std::string part;
    size_t at[12] = {}, instance = 0, place = 0;   /* (the numbers of the lines, from 1) */
    int now[12] = {};
    std::ifstream in(fs::u8path(file), std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
        if (!line.empty() && line[0] == '[') {
            part = line.substr(0, line.find(']') + 1);
            if (part == "[Instance0]") instance = lines.size();
        }
        const size_t is = line.find(" = ");
        if (is == std::string::npos) continue;
        const std::string key = line.substr(0, is);
        if (part == "[Instance0]" && key == "JoystickID") place = lines.size();
        if (part == "[Instance0.Joystick]") for (int i = 0; i < 12; i++) if (key == names[i]) { at[i] = lines.size(); now[i] = atoi(line.c_str() + is + 3); }
    }
    in.close();
    for (const size_t l : at) if (!l || !instance) return;
    auto list = [](const int (&code)[12]) { std::string s; for (const int c : code) s += std::to_string(c) + " "; return s; };
    if (!chosen && list(now) != list(first) && list(now) != text_of(note)) return;
    for (int i = 0; i < 12; i++) lines[at[i] - 1] = std::string(names[i]) + " = " + std::to_string(pad.code[i]);
    const std::string which = "JoystickID = " + std::to_string(pad.place);
    if (place) lines[place - 1] = which;
    else lines.insert(lines.begin() + (std::ptrdiff_t)instance, which);
    std::string text;
    for (const auto &line : lines) text += line + "\n";
    write_new(file, text);
    write_new(note, list(pad.code));
}
static std::set<std::string> settings_in(const std::string &text)   /* (Dolphin writes them in its own order; which section is in the name) */
{
    std::set<std::string> r;
    std::string line, section;
    for (const char c : text + "\n") {
        if (c == '\r') continue;
        if (c != '\n') { line += c; continue; }
        if (!line.empty() && line[0] == '[') section = line;
        else if (line.find('=') != std::string::npos && line.find("Source") != 0) r.insert(section + line);
        line.clear();
    }
    return r;
}
static bool dolphin_own_file(const std::string &file, const std::string &text)
{
    const std::string kept = file + ".arcade-games", now = text_of(file);
    const auto is = settings_in(now);
    const std::string last = text_of(kept);
    if (!is.empty() && is != settings_in(last) && is != settings_in(dolphin_keys)) return false;
    write_new(file, text);
    write_new(kept, text);
    return true;
}
static void dolphin_controls(const std::string &own, const std::string &set, const Linked &link)
{
    std::string gc, wii;
    const int kind = wii_controller(set);
    for (int p = 0; p < 4; p++) {
        const std::string n = std::to_string(p + 1), device = "Device = DSUClient/" + std::to_string(p) + "/Arcade Games\n",
            shake = link.rumble[p] < 0 ? "" : "Rumble/Motor = `XInput/" + std::to_string(link.rumble[p]) + "/Gamepad:Motor L` | `XInput/" + std::to_string(link.rumble[p]) + "/Gamepad:Motor R`\n";
        auto stick = [](const std::string &to, const std::string &from) {
            return to + "/Up = `" + from + " Y+`\n" + to + "/Down = `" + from + " Y-`\n" + to + "/Left = `" + from + " X-`\n" + to + "/Right = `" + from + " X+`\n";
        };
        auto cross = [](const std::string &to) { return to + "/Up = `Pad N`\n" + to + "/Down = `Pad S`\n" + to + "/Left = `Pad W`\n" + to + "/Right = `Pad E`\n"; };
        gc += "[GCPad" + n + "]\n" + device + "Buttons/A = `Cross`\nButtons/B = `Square`\nButtons/X = `Circle`\nButtons/Y = `Triangle`\nButtons/Z = `R1`\nButtons/Start = `Options`\n" +
            stick("Main Stick", "Left") + stick("C-Stick", "Right") + "Triggers/L = `L2`\nTriggers/R = `R2`\nTriggers/L-Analog = `L2`\nTriggers/R-Analog = `R2`\n" + cross("D-Pad") + shake;
        wii += "[Wiimote" + n + "]\n" + device + shake;
        if (kind == WII_SIDEWAYS)   /* held across, as a small pad: 2 jumps, 1 runs */
            wii += "Options/Sideways Wiimote = True\nButtons/2 = `Cross`\nButtons/1 = `Square`\nButtons/A = `Circle`\nButtons/B = `Triangle`\nButtons/- = `Share`\nButtons/+ = `Options`\nButtons/Home = `PS`\n"
                   "D-Pad/Up = `Pad N` | `Left Y+`\nD-Pad/Down = `Pad S` | `Left Y-`\nD-Pad/Left = `Pad W` | `Left X-`\nD-Pad/Right = `Pad E` | `Left X+`\n"
                   "Shake/X = `R1` | `L1`\nShake/Y = `R1` | `L1`\nShake/Z = `R1` | `L1`\nTilt/Left = `Right X-` | `L2`\nTilt/Right = `Right X+` | `R2`\nTilt/Forward = `Right Y+`\nTilt/Backward = `Right Y-`\n";
        else if (kind == WII_CLASSIC)
            wii += "Extension = Classic\nClassic/Buttons/A = `Circle`\nClassic/Buttons/B = `Cross`\nClassic/Buttons/X = `Triangle`\nClassic/Buttons/Y = `Square`\nClassic/Buttons/ZL = `L2`\nClassic/Buttons/ZR = `R2`\n"
                   "Classic/Buttons/- = `Share`\nClassic/Buttons/+ = `Options`\nClassic/Buttons/Home = `PS`\nClassic/Triggers/L = `L1`\nClassic/Triggers/R = `R1`\nClassic/Triggers/L-Analog = `L1`\nClassic/Triggers/R-Analog = `R1`\n" +
                   stick("Classic/Left Stick", "Left") + stick("Classic/Right Stick", "Right") + cross("Classic/D-Pad");
        else
            wii += "Buttons/A = `Cross`\nButtons/B = `R2` | `Circle`\nButtons/1 = `Square`\nButtons/2 = `Triangle`\nButtons/- = `Share`\nButtons/+ = `Options`\nButtons/Home = `PS`\n" + cross("D-Pad") +
                   (link.mouse && !p ? "IR/Up = `DInput/0/Keyboard Mouse:Cursor Y-`\nIR/Down = `DInput/0/Keyboard Mouse:Cursor Y+`\nIR/Left = `DInput/0/Keyboard Mouse:Cursor X-`\nIR/Right = `DInput/0/Keyboard Mouse:Cursor X+`\n" : stick("IR", "Right")) +
                   "Shake/X = `R1`\nShake/Y = `R1`\nShake/Z = `R1`\nExtension = Nunchuk\nNunchuk/Buttons/C = `L1`\nNunchuk/Buttons/Z = `L2`\n" + stick("Nunchuk/Stick", "Left") +
                   "Nunchuk/Shake/X = `L3`\nNunchuk/Shake/Y = `L3`\nNunchuk/Shake/Z = `L3`\n";
    }
    if (!dolphin_own_file(own + "/Config/GCPadNew.ini", gc)) printf("Dolphin's GameCube controllers are as the player set them in Dolphin.\n");
    if (link.wii && !dolphin_own_file(own + "/Config/WiimoteNew.ini", wii)) printf("Dolphin's Wii Remotes are as the player set them in Dolphin.\n");
}
static std::string wii_file(const std::string &set) { return home("dolphin") + "/games/" + set + ".txt"; }
int wii_controller(const std::string &set)
{
    const std::string t = text_of(wii_file(set));
    for (int k = 0; k < WII_KINDS; k++) if (t == std::string("controller=") + std::to_string(k)) return k;
    return WII_NUNCHUK;
}
void set_wii_controller(const std::string &set, int kind) { write_new(wii_file(set), "controller=" + std::to_string(kind)); }

std::vector<std::string> command(const std::string &engine, const std::string &set, const std::string &file, bool fullscreen, bool go_on)
{
    if (!ready(engine)) return {};
#ifdef _WIN32
    if (played_behind(engine)) {   /* (ag_play.cpp: it starts the program, and gives it the players' controllers and keys) */
        std::vector<std::string> a = { plat_exe_path(), "--ag-play", engine, set, file };
        if (fullscreen) a.push_back("--fullscreen");
        if (go_on) a.push_back("--continue");
        return a;
    }
#endif
    return program(engine, set, file, fullscreen, go_on);
}
std::vector<std::string> own_online(const std::string &engine, const std::string &set, const std::string &file, const std::string &nickname)
{
    if (engine != "dolphin" || !ready(engine) || !played_behind(engine)) return {};
    return { plat_exe_path(), "--ag-play", engine, set, file, "--online", nickname };
}
std::vector<std::string> program(const std::string &engine, const std::string &set, const std::string &file, bool fullscreen, bool go_on, const Linked &link)
{
    if (!ready(engine) || engine == "psp") return {};   /* (a PSP is more than one program: ag_psp.cpp starts them) */
    std::string base = part(engine), why;
    if (!parts::open(base, why)) { printf("%s\n", why.c_str()); return {}; }
    if (const auto *m = find(engine) ? nullptr : machines::find(engine)) {
        std::vector<std::string> a = { plat_exe_path(), "--ag-core", core(*m), file, home(engine), set, "--machine", m->id, "--system", bios::folder() };
        std::error_code x;
        fs::create_directories(fs::u8path(bios::folder()), x);
        if (engine == "n64") without_old_n64(home(engine), fs::u8path(base).parent_path().parent_path().u8string());
        if (fullscreen) a.push_back("--fullscreen");
        if (go_on) a.push_back("--continue");
        return a;
    }
    const auto *e = find(engine);
    const std::string own = home(engine);
    if (engine == "dc" || engine == "naomi") {
        if (!lay_out(base, own)) return {};
        write_once(own + "/emu.cfg", dc_settings);
        options::settle("dc", own + "/emu.cfg");
        const std::string keys = own + (engine == "naomi" ? "/mappings/SDL_Keyboard_arcade.cfg" : "/mappings/SDL_Keyboard.cfg");
        write_once(keys, dc_keys);
        program_buttons::write(engine, set, keys, own + "/keys of " + engine + ".txt", controllers());
        const std::string game = engine == "naomi" ? flycast_file(own, set, file) : file;
        /* What it saves is called as the game's file is, and two games may be called the same ("disc.gdi"): each game has
           its folder. When the game is closed it saves where it is, and Continue starts there. These are told for this
           start only: its own settings file stays the player's. */
        std::string states = own + "/states/" + set;
        std::error_code x;
        fs::create_directories(fs::u8path(states), x);
        std::replace(states.begin(), states.end(), '\\', '/');
        return { own + "/" + e->program, "-config", "config:Dreamcast.SavestatePath=\"" + states + "\",config:Dreamcast.AutoSaveState=yes,config:Dreamcast.AutoLoadState="
                 + std::string(go_on ? "yes" : "no") + ",window:fullscreen=" + (fullscreen ? "yes" : "no"), game };
    }
    if (engine == "scummvm") return adventures::command(base + "/" + e->program, set, file, fullscreen, go_on);
    if (engine == "msx") return msx_command(base + "/" + e->program, own, set, file, fullscreen, go_on);
    if (engine == "ps2") {
        std::error_code x;
        fs::create_directories(fs::u8path(own + "/games"), x);
        write_once(own + "/PCSX2/inis/PCSX2.ini", ps2_settings());
        options::settle("ps2", own + "/PCSX2/inis/PCSX2.ini");
        program_buttons::write(engine, set, own + "/PCSX2/inis/PCSX2.ini", own + "/keys.txt", controllers());
        const std::string state = go_on ? ps2_state(set) : "";   /* (asked before the game's log is begun anew) */
        std::vector<std::string> a = { base + "/" + e->program, "-batch", "-datapath", windows(own), fullscreen ? "-fullscreen" : "-nofullscreen",
                                       "-logfile", windows(own + "/games/" + set + ".txt") };
        if (!state.empty()) a.insert(a.end(), { "-statefile", windows(state) });
        a.insert(a.end(), { "--", windows(file) });
        return a;
    }
    if (engine == "nds") {
        if (!lay_out(base, own)) return {};
        std::vector<std::string> a = { own + "/" + e->program };
        write_once(own + "/portable/melonDS.toml", nds_settings());
        options::settle("nds", own + "/portable/melonDS.toml");
        nds_places(own + "/portable/melonDS.toml", own);
        program_buttons::write(engine, set, own + "/portable/melonDS.toml", own + "/keys.txt", controllers());
        nds_buttons(set, own + "/portable/melonDS.toml", own + "/controller.txt");
        if (fullscreen) a.push_back("--fullscreen");
        a.push_back(file);
        return a;
    }
    std::error_code x;
    fs::create_directories(fs::u8path(own), x);
    std::vector<std::string> a = { base + "/" + e->program };
    if (engine == "mame") {
        write_once(own + "/ctrlr/arcadegames.cfg", mame_keys());
        mame_look(own);
        if (link.port) { write_new(own + "/ctrlr/arcadegames-link.cfg", link_keys(false)); write_new(own + "/link.lua", link_script); }
        else write_new(own + "/picture.lua", mame_picture);
        write_new(own + "/plugins/arcadegames/plugin.json", plugin_words);
        write_new(own + "/plugins/arcadegames/init.lua", plugin_script);
        fs::create_directories(fs::u8path(own + "/pictures/last"), x);
        const std::string state = own + "/states/" + set + "/auto.sta";
        if (!go_on) { fs::remove(fs::u8path(state + ".before"), x); fs::rename(fs::u8path(state), fs::u8path(state + ".before"), x); }   /* (a new start; what was kept stays beside it) */
        std::string roms = fs::u8path(file).parent_path().u8string();
        if (lower(fs::u8path(file).stem().u8string()) != set) {   /* MAME looks for the set's own name */
            link_file(file, own + "/roms/" + set + ".zip");
            roms = own + "/roms;" + roms;
        }
        a.insert(a.end(), { set, "-rompath", roms, "-ctrlrpath", own + "/ctrlr", "-ctrlr", link.port ? "arcadegames-link" : "arcadegames", "-inipath", own, "-homepath", own, "-cfg_directory", own + "/settings",
                            "-nvram_directory", own + "/memory", "-state_directory", own + "/states", "-snapshot_directory", own + "/pictures", "-diff_directory", own + "/discs",
                            "-input_directory", own + "/inputs", "-comment_directory", own + "/comments", "-share_directory", own + "/share",
                            "-artpath", base + "/artwork", "-languagepath", base + "/language", "-samplepath", base + "/samples", "-pluginspath", own + "/plugins;" + base + "/plugins", "-plugin", "arcadegames",
                            "-skip_gameinfo", fullscreen ? "-nowindow" : "-window", "-maximize", "-resolution", "1280x960", "-autosave", "-autoboot_script", own + (link.port ? "/link.lua" : "/picture.lua") });
        /* (the window: up to 1280x960, as large as the screen lets it be; MAME's own way would be the board's few dots. Full screen has the screen's size) */
        if (link.port) a.insert(a.end(), { "-autoboot_delay", "0" });
        for (const auto &l : options::lines("mame")) a.push_back((l.value == "0" ? "-no" : "-") + l.name);
    } else if (engine == "dolphin") {
        if (link.port) dolphin_controls(own, set, link);
        else dolphin_own_file(own + "/Config/GCPadNew.ini", dolphin_keys);
        /* a controller in port 1, or in all four when this launcher has them (one that nobody holds is not plugged in);
           nothing is sent to anybody, Discord does not show what is played */
        a.insert(a.end(), { "-u", own });
        if (!link.online) a.insert(a.end(), { "-b", "-e", file });
        else a.insert(a.end(), { "-C", "Dolphin.General.ISOPaths=1", "-C", "Dolphin.General.ISOPath0=" + fs::u8path(file).parent_path().generic_u8string(), "-C", "Dolphin.General.RecursiveISOPaths=False",
                                 "-C", "Dolphin.Interface.LanguageCode=en", "-C", "Dolphin.NetPlay.TraversalChoice=traversal", "-C", "Dolphin.NetPlay.Nickname=" + (link.nickname.empty() ? "Player" : link.nickname) });
        for (const auto &l : options::lines("dolphin")) a.insert(a.end(), { "-C", l.section + "." + l.name + "=" + l.value });
        a.insert(a.end(), { "-C", "Dolphin.Analytics.PermissionAsked=True", "-C", "Dolphin.Analytics.Enabled=False", "-C", "Dolphin.Interface.ConfirmStop=False", "-C", "Dolphin.General.UseDiscordPresence=False",
                            "-C", "Dolphin.AutoUpdate.UpdateTrack=", "-C", std::string("Dolphin.Display.Fullscreen=") + (fullscreen && !link.online ? "True" : "False") });
        if (link.port) {
            a.insert(a.end(), { "-C", "DualShockUDPClient.Server.Enabled=True", "-C", "DualShockUDPClient.Server.Entries=Arcade Games:127.0.0.1:" + std::to_string(link.port) + ";" });
            const int pad = link.wii ? wii_controller(set) : WII_GAMECUBE;
            for (int p = 0; p < 4; p++) {
                a.insert(a.end(), { "-C", "Dolphin.Core.SIDevice" + std::to_string(p) + (pad == WII_GAMECUBE ? "=6" : "=0") });
                if (link.wii) a.insert(a.end(), { "-C", "Wiimote.Wiimote" + std::to_string(p + 1) + ".Source=" + (pad != WII_GAMECUBE && link.plays[p] ? "1" : "0") });
            }
        } else a.insert(a.end(), { "-C", "Dolphin.Core.SIDevice0=6" });
        if (lower(fs::u8path(file).extension().u8string()) == ".dol") a.insert(a.end(), { "-C", "Dolphin.Core.DSPHLE=False" });   /* (games players made themselves: their sound needs the exact way) */
    }
    if (const char *t = getenv(engine == "mame" ? "AG_TEST_MAME" : "AG_TEST_DOLPHIN")) {   /* test: more words, spaces between */
        std::string w;
        for (const char *c = t;; c++) { if (*c && *c != ' ') { w += *c; continue; } if (!w.empty()) a.push_back(w); w.clear(); if (!*c) break; }
    }
    return a;
}
/* ---- online matches (ag_online.cpp) ---- */
/* a file by its size and some of what is in it: reading all of a disc or of MAME would take too long */
static void sum_file(uint64_t &h, const std::string &file)
{
    std::ifstream f(fs::u8path(file), std::ios::binary);
    std::error_code x;
    const uint64_t size = fs::file_size(fs::u8path(file), x);
    auto add = [&h](const void *p, size_t n) { for (const uint8_t *b = (const uint8_t *)p; n--; b++) h = (h ^ *b) * 0x100000001b3; };   /* (FNV-1a) */
    if (!f || x) { h = 0; return; }
    add(&size, sizeof size);
    std::vector<char> b(65536);
    for (uint64_t i = 0; i < 48; i++) {
        f.clear();
        f.seekg((std::streamoff)(size / 48 * i));
        f.read(b.data(), (std::streamsize)b.size());
        add(b.data(), (size_t)f.gcount());
    }
}
static std::string sum_of(const std::vector<std::string> &files)
{
    uint64_t h = 0xcbf29ce484222325;
    for (const auto &f : files) { sum_file(h, f); if (!h) return ""; }
    char out[20];
    snprintf(out, sizeof out, "%016llx", (unsigned long long)h);
    return files.empty() ? "" : out;
}
static std::string engine_sum(const std::string &engine)   /* (the same program on both sides) */
{
    static std::mutex lock;
    static std::map<std::string, std::string> known;
    const auto *m = machines::find(engine);
    const std::string file = m ? core(*m) : folder(*find("mame")) + "/" + find("mame")->program;
    const std::lock_guard<std::mutex> l(lock);
    auto &sum = known[file];
    if (!sum.empty()) return sum;
    sum = parts::mark(engine);   /* (a packed one: its mark is made from all of it) */
    if (sum.empty()) sum = sum_of(engine == "n64" ? std::vector<std::string>{ file, paths::package() + "/engines/n64/Plugin/GFX/mupen64plus-video-GLideN64.dll", paths::package() + "/engines/n64/Plugin/RSP/mupen64plus-rsp-hle.dll" }
                                                  : std::vector<std::string>{ file });
    if (engine == "n64" && !sum.empty()) sum += "." + std::to_string(n64::kWay);
    return sum;
}
/* a cartridge: all of it, as its engine gets it */
static std::string cartridge_sum(const std::string &file)
{
    machines::Cartridge c;
    std::vector<uint8_t> data;
    std::string ending;
    if (!machines::cartridge(file, c) || !machines::read(file, c.entry, data, ending)) return "";
    uint64_t h = 0xcbf29ce484222325;
    for (const uint8_t b : data) h = (h ^ b) * 0x100000001b3;
    char out[20];
    snprintf(out, sizeof out, "%016llx", (unsigned long long)h);
    return out;
}
/* a cartridge's machine that a library of ours plays, with controllers: a program of its own plays the MSX, and a computer has
   its keyboard. Not one that starts with a BIOS of the player's own: the two may have different ones, and no such match was tried */
static bool is_cartridge(const std::string &engine)
{
    const auto *m = find(engine) ? nullptr : machines::find(engine);
    return m && *m->endings && !m->computer && std::none_of(bios::all.begin(), bios::all.end(), [&](const bios::File &f) { return f.needed && engine == f.machine; });
}
static std::string mark_of(const std::string &set) { return set.substr(set.rfind('_') + 1); }   /* (console(): the sum of its first 8 K and of its size) */
/* the two checksums that a Nintendo 64 game has of itself in its first bytes */
static std::string n64_mark(const std::string &file)
{
    uint8_t b[0x160];
    std::string name, s;
    char t[4];
    if (!cartridge_head(file, b, sizeof b, name) || in_order(b, sizeof b) != IS_N64) return "";
    for (int i = 0x10; i < 0x18; i++) { snprintf(t, sizeof t, "%02x", b[i]); s += t; }
    return s;
}
static std::vector<std::string> disc_files(const std::string &file)   /* the tracks of a .cue, or the file itself */
{
    if (lower(fs::u8path(file).extension().u8string()) != ".cue") return { file };
    std::vector<std::string> parts;
    std::ifstream f(fs::u8path(file));
    for (std::string line; std::getline(f, line);) {
        const size_t a = line.find("FILE"), b = line.find('"'), c = line.rfind('"');
        if (a != std::string::npos && b != std::string::npos && c > b) parts.push_back((fs::u8path(file).parent_path() / fs::u8path(line.substr(b + 1, c - b - 1))).u8string());
    }
    return parts;
}
/* the number its maker gave a PlayStation disc ("slus00402", from the name of its program), "" when it has none */
static std::string disc_number(const std::string &file)
{
    std::ifstream f;
    chd_file *chd = nullptr;
    std::vector<uint8_t> hunk;
    uint32_t have = ~0u;
    long long step = 0, skip = 0;
    uint8_t b[2048];
    auto at = [&](long long sector, long long every, long long from, size_t n) {
        const long long where = sector * every + from;
        if (!chd) { f.clear(); return f.seekg(where) && f.read((char *)b, (std::streamsize)n); }
        const uint32_t size = (uint32_t)hunk.size(), one = (uint32_t)(where / size);
        if (one != have && chd_read(chd, one, hunk.data()) != CHDERR_NONE) return false;
        have = one;
        memcpy(b, hunk.data() + where % size, n);   /* (whole frames in a hunk, so a sector is never cut) */
        return true;
    };
    if (lower(fs::u8path(file).extension().u8string()) == ".chd") {
        if (chd_open(file.c_str(), CHD_OPEN_READ, nullptr, &chd) != CHDERR_NONE) return "";
        const chd_header *h = chd_get_header(chd);
        if (h && h->hunkbytes >= 2448 && h->hunkbytes % 2448 == 0) hunk.resize(h->hunkbytes);
        for (const int from : { 24, 16, 0 }) if (!step && !hunk.empty() && at(16, 2448, from, 64) && is_playstation(b)) { step = 2448; skip = from; }
    } else if (const auto parts = disc_files(file); !parts.empty()) {
        f.open(fs::u8path(parts[0]), std::ios::binary);
        static const int ways[][2] = { { 2352, 24 }, { 2048, 0 }, { 2352, 16 }, { 2448, 24 } };
        for (const auto &w : ways) if (!step && at(16, w[0], w[1], 64) && is_playstation(b)) { step = w[0]; skip = w[1]; }
    }
    auto le = [](const uint8_t *p) { return (long long)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); };
    std::string boot;
    if (step && at(16, step, skip, 2048)) {   /* the disc's first folder, its SYSTEM.CNF, and the BOOT line there */
        const long long folder_at = le(b + 158), folder_size = std::min(le(b + 166), 16 * 2048LL);
        long long text = 0;
        for (long long s = 0; !text && s * 2048 < folder_size && at(folder_at + s, step, skip, 2048); s++)
            for (int i = 0; i + 34 < 2048 && b[i] >= 34; i += b[i]) if (b[i + 32] >= 10 && i + 43 < 2048 && !memcmp(b + i + 33, "SYSTEM.CNF", 10)) { text = le(b + i + 2); break; }
        if (text && at(text, step, skip, 2048)) {
            const std::string t((const char *)b, strnlen((const char *)b, 1000));
            const size_t p = t.find("BOOT"), q = t.find('=', p == std::string::npos ? 0 : p), e = t.find_first_of(";\r\n", q == std::string::npos ? 0 : q);
            if (p != std::string::npos && q != std::string::npos) for (unsigned char c : t.substr(q + 1, e - q - 1)) { if (c == '\\' || c == ':') boot.clear(); else if (isalnum(c)) boot += (char)tolower(c); }
        }
    }
    if (chd) chd_close(chd);
    return boot.size() == 9 && isdigit((unsigned char)boot[8]) ? boot : "";
}
std::string match_id(const std::string &engine, const std::string &set, const std::string &file)
{
    if (!machines::find(engine)) return lower(engine + "-" + set);
    static std::mutex lock;
    static std::map<std::string, std::string> known;   /* (asked for every game of the library when a code comes in) */
    const std::lock_guard<std::mutex> l(lock);
    auto &id = known[file];
    if (engine == "n64") return "n64-" + (id.empty() ? id = n64_mark(file) : id);
    if (id.empty() && is_cartridge(engine)) id = mark_of(set) + "-" + cartridge_sum(file).substr(0, 8);
    else if (id.empty()) { id = disc_number(file); if (id.empty()) id = sum_of(disc_files(file)); }
    return engine + "-" + id;
}
bool is_match(const std::string &engine, const std::string &set, const std::string &file, const std::string &id)
{
    if (id.rfind(engine + "-", 0) || (is_cartridge(engine) && engine != "n64" && id.compare(engine.size() + 1, 8, mark_of(set)))) return false;
    return match_id(engine, set, file) == id;
}
std::string match_title(const std::string &engine, const std::string &set, const std::string &file)
{
    if (engine == "mame") return arcade_title(set);
    Match m;
    if (engine == "psp") return psp::game(file, m) ? m.title : "PSP game";
    const auto *machine = machines::find(engine);
    if (!machine) return "";
    /* named as the collections name their files, "Game (USA)": that is the game's name, and not only this player's */
    std::string stem = is_cartridge(engine) ? console(file, m, true) ? m.cover : "" : fs::u8path(file).stem().u8string();
    while (!stem.empty() && (stem.back() == ']' || stem.back() == ' ')) stem.resize(stem.back() == ' ' || stem.rfind('[') == stem.npos ? stem.size() - 1 : stem.rfind('['));   /* "Game (U) [!]", as older collections do */
    return stem.find(" (") != std::string::npos && stem.back() == ')' ? machines::title(stem) : std::string(machine->name) + " game";
}
bool match_can(const std::string &engine) { return engine == "mame" || engine == "psp" || engine == "ps1" || is_cartridge(engine); }
bool match_ready(const std::string &engine, const std::string &set, const std::string &file, std::string &same)
{
    Match m;
    if (!ready(engine)) return false;
    if (engine == "ps1") {
        const std::string d = playstation_disc(file, m) && m.set == set ? sum_of(disc_files(file)) : "";
        same = "tape1 ps1 " + engine_sum(engine) + " " + d;
        return !d.empty();
    }
    if (is_cartridge(engine)) {
        const std::string sum = console(file, m, true) && m.engine == engine && m.set == set && m.players > 1 ? cartridge_sum(file) : "";
        same = "tape1 " + engine + " " + engine_sum(engine) + " " + sum;
        return !sum.empty();
    }
    if (engine == "psp") {   /* (two PSPs play a game of their own each: only the game itself has to be the same) */
        same = "adhoc1 psp " + set;
        return psp::game(file, m) && m.set == set;
    }
    if (engine != "mame" || !arcade(file, m) || m.set != set || m.players < 2 || !m.need.empty()) return false;
    /* (nothing is missing, so every file has the checksum of MAME's list: the set and the program say it all) */
    same = "tape2 mame " + engine_sum(engine) + " " + set;
    return true;
}
int match_most(const std::string &engine, const std::string &set, const std::string &file)
{
    // PSPs; the Nintendo 64, which has four places; and the two consoles that had an adapter for more, for the games made for it
    if (engine == "psp" || engine == "ps1" || engine == "snes" || engine == "n64") return 4;
    Match m;
    return engine == "mame" && arcade(file, m) && m.set == set ? std::clamp(m.players, 2, 4) : 2;
}
std::vector<std::string> match_command(const std::string &engine, const std::string &set, const std::string &file, bool fullscreen, int port, const std::string &room_name)
{
    if (machines::find(engine)) return {};
    Linked link;
    link.port = port;
    std::vector<std::string> a = program(engine, set, file, fullscreen, true, link);   /* (true: what is kept of the player's own game stays) */
    if (a.empty()) return a;
    const std::string own = home(engine), room = own + "/" + room_name;
    std::error_code x;
    fs::remove_all(fs::u8path(room), x);                    /* (made by this function: the last match's) */
    write_new(room + "/ctrlr/arcadegames-link.cfg", link_keys(true));
    mame_look(room);
    std::vector<std::string> b;
    static const std::map<std::string, std::string> moved = { { "-ctrlrpath", "/ctrlr" }, { "-inipath", "" }, { "-cfg_directory", "/settings" }, { "-nvram_directory", "/memory" }, { "-state_directory", "/states" },
        { "-diff_directory", "/discs" }, { "-snapshot_directory", "/pictures" } };
    for (size_t i = 0; i < a.size(); i++) {
        if (a[i] == "-autosave") { b.push_back("-noautosave"); continue; }
        b.push_back(a[i]);
        if (const auto it = moved.find(a[i]); it != moved.end() && i + 1 < a.size()) { b.push_back(room + it->second); i++; }
    }
    b.insert(b.end(), { "-noautoframeskip", "-frameskip", "0", "-throttle", "-nocheat", "-norewind" });
    return b;
}
/* a game that was played twice at once and stayed the same: remembered, with the program it was tested with */
static std::string tested_file(const std::string &engine) { return home(engine) + "/online.txt"; }
static std::string tested_key(const std::string &engine, const std::string &set) { return set + "\t" + engine_sum(engine) + "\t"; }
bool match_tested(const std::string &engine, const std::string &set, std::string &why)
{
    if (engine == "psp") { why.clear(); return true; }   /* (nothing has to stay the same on both sides) */
    struct Kept { fs::file_time_type at{}; std::map<std::string, std::string> said; };   /* (asked for every game of a list: read again only when it changed) */
    static std::mutex lock;
    static std::map<std::string, Kept> kept;
    const std::lock_guard<std::mutex> l(lock);
    Kept &k = kept[engine];
    std::error_code x;
    const fs::path file = fs::u8path(tested_file(engine));
    const auto at = fs::last_write_time(file, x);
    if (x) return false;
    if (at != k.at) {
        k.at = at;
        k.said.clear();
        std::ifstream f(file);
        for (std::string line; std::getline(f, line);) if (const size_t t = line.rfind('\t'); t != std::string::npos) k.said[line.substr(0, t + 1)] = line.substr(t + 1);
    }
    const auto it = k.said.find(tested_key(engine, set));
    if (it == k.said.end()) return false;
    why = it->second;
    return true;
}
std::string arcade_title(const std::string &set)
{
    const std::lock_guard<std::mutex> l(g_list_lock);
    if (!load_list()) return "";
    const auto it = g_mame.sets.find(set);
    return it == g_mame.sets.end() ? "" : it->second.title;
}
void match_note(const std::string &engine, const std::string &set, const std::string &why)
{
    std::error_code x;
    fs::create_directories(fs::u8path(home(engine)), x);
    std::ofstream(fs::u8path(tested_file(engine)), std::ios::app) << tested_key(engine, set) << why << "\n";
}

std::string why(const std::string &engine, const std::string &log)
{
    std::ifstream f(fs::u8path(log));
    std::string line, first;
    if (!find(engine) && machines::find(engine)) {   /* (ag_core.cpp; what its engine said comes just before) */
        while (std::getline(f, line)) {
            if (line.rfind("The game does not load", 0) == 0) return "The game does not start. Its file is damaged, or of a kind that " + name(engine) + " does not know" + (first.empty() ? "." : ": " + first.substr(0, 160));
            if (line.rfind("This game needs a graphics card", 0) == 0) return line;   /* (ag_3d.cpp) */
            if (line.rfind("The engine stopped by itself", 0) == 0) return name(engine) + " stopped by itself in this game. The game goes on from where it was last saved. Tell us which game it was.";
            if (line.rfind("The game shows no picture", 0) == 0) return "The game starts, but never shows a picture. Its file may be damaged: get it again, or another version of it.";
            if (line.rfind("The game cannot be read", 0) == 0) return "The game cannot be read from its file any more. Press Rescan, or get the file again.";
            if (!line.empty()) first = line;
        }
        return "";
    }
    while (engine == "mame" && std::getline(f, line)) {
        if (line.find("NOT FOUND") != std::string::npos && first.empty()) first = line.substr(0, line.find(' '));
        if (line.find("required files are missing") != std::string::npos) return "Files of the game are missing" + (first.empty() ? "" : ", first " + first) + ". Its ZIP is not the whole set for this MAME, or it needs a second ZIP beside it.";
    }
    return "";
}
std::string picture(const std::string &engine, const std::string &set)
{
    if (!find(engine) && machines::find(engine)) {
        const std::string last = home(engine) + "/" + set + "/picture.bmp";
        if (engine != "n64" || there(last)) return last;
        std::string best;   /* (from before this launcher played them itself: the newest one the player took, with F3) */
        std::error_code x;
        for (const auto &p : fs::directory_iterator(fs::u8path(home(engine) + "/Screenshots"), x))
            if (const std::string n = p.path().filename().u8string(); n.rfind(set + "-", 0) == 0 && n > fs::u8path(best).filename().u8string()) best = p.path().u8string();
        return best.empty() ? last : best;
    }
    if (engine == "psp") return psp::picture(set);
    if (engine == "dc" || engine == "naomi") return dc_picture(home(engine) + "/states/" + set);
    if (engine == "ps2") return ps2_picture(set);
    if (engine == "msx") { const std::string p = home(engine) + "/savestates/" + msx_name(set) + ".resume.png"; return there(p) ? p : ""; }   /* (openMSX puts one beside what it saves) */
    std::error_code x;
    if (engine != "mame") return "";
    std::string newest = home(engine) + "/pictures/last/" + set + ".png";
    if (there(newest)) return newest;
    newest.clear();
    fs::file_time_type at{};
    for (const auto &p : fs::directory_iterator(fs::u8path(home(engine) + "/pictures/" + set), x))
        if (p.path().extension() == ".png") { const auto t = p.last_write_time(x); if (newest.empty() || t > at) { newest = p.path().u8string(); at = t; } }
    return newest;
}
}
