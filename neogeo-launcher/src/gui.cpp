/* Library frontend (Dear ImGui + SDL2). Runs when neogeo-launcher is started without a game argument.
 *
 * - ROM folders from ~/.config/neogeo-launcher/launcher.ini are scanned for Neo Geo CD images (.chd/.cue)
 *   and cartridge sets (.zip and .neo, checked with cart_probe()).
 * - Every game has a cache id (neogeo-launcher <game> --print-id, computed in the background and remembered
 *   in ~/.cache/neogeo-launcher/library_ids.tsv). The status comes from the cache directory:
 *   game.so = native, .running = translation in progress, otherwise a translation is needed.
 * - Translations run one at a time (tools/recomp_ngcd.py, with a memory limit via systemd-run when
 *   available); Play queues missing libraries before launching the game.
 * - A game runs as a child process of this binary, so the frontend never shares state with it.
 * Nothing here touches game data beyond reading file names and ZIP directories.
 *
 * ArcadeRecomp additions: CPS games (game programs built with cps2recomp, in the folder "cps" beside the
 * launcher) are listed with the Neo Geo games, and both kinds are hosted and joined from here with connection
 * codes (online_code.h): GAME OPTIONS > PLAY ONLINE, MAIN MENU > ONLINE. */
#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"
#include <SDL.h>
#ifdef _WIN32
#include <SDL_syswm.h>
#include <shlobj.h>
#endif
#include "settings.h"
#include "fullscreen.h"
#include "neoui.h"
#include "arcade_look.h"
#include "controls_ui.h"
#include "datfile.h"
#include "online_code.h"
#include "net/recomp-common/launcher/src/run_program.h"   /* the match service asked (ngl_net.cpp) */
#include <future>
#include "net/port/netplay.h"
#include "../../cps2recomp/recomp-common/launcher/src/json.h"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdint>
#include <ctime>
#include <chrono>
#include <cmath>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <memory>
#include <functional>
#include <filesystem>
#include <mutex>
#include <string>
#include <sstream>
#include <random>
#include <thread>
#include <vector>

#include <dirent.h>
#include <signal.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include "platform.h"
#include "ag_buttons.h"
#include "ag_adventures.h"
#include "ag_parts.h"
#include "ag_paths.h"
#include "ag_psp.h"
#include "ag_discovery.h"
#include "ag_engines.h"
#include "ag_bios.h"
#include "ag_guide.h"
#include "ag_discs.h"
#include "ag_machines.h"
#include "ag_options.h"
#include "ag_sfx.h"
#include "miniz.h"
#ifdef AG_CPS_PILOT
#include "ag_prepare.h"
#endif

#include "ag_release.h"

extern "C" {
#include "recomp_rt.h"
const char *cart_title(const char *set, const char **year, const char **maker);
const char *cart_canonical_set(const char *set);
const char *cart_identify(const char *zip_path);
bool cart_borrowed_name(const char *zip_path, const char *set);
bool cart_probe(const char *path, bool *kizuna);
bool disc_archive_is_cd(const char *zip, char *title, size_t size);
bool cart_neo_info(const char *path, char name[34], char maker[18], unsigned *year);
int gui_main(const char *argv0);
const char **ngl_translator_argv(const char *disc, bool learn, const char *board, char buf[2][1100], const char *argv[8]);   /* main.c */
}

namespace {

/* ---------- paths ---------------------------------------------------------- */
const bool g_own_folder_said = (ag::discovery::own_folder = ag::paths::package, true);   /* (what the folders on the way to the launcher are called does not matter) */
std::string cache_dir() { return ngl::cache_dir(); }
bool exists(const std::string &p) { return ngl::file_exists(p); }
void mkdirs(const std::string &p) { ngl::make_dirs(p); }

std::string g_exe;     /* this binary */

/* AppImage runs the binary from a temporary mount. The user's launcher is the outer file. */
std::string launcher_file()
{
#ifndef _WIN32
    if (const char *image = getenv("APPIMAGE"); image && *image == '/') return image;
#endif
    return plat_exe_path();
}

std::string browser_start()
{
    auto dir = std::filesystem::u8path(launcher_file()).parent_path();
    return dir.empty() ? std::string(plat_exe_dir()) : dir.generic_u8string();
}

/* problems the library runs into (id queries, translations) go to <cache>/launcher.log, so they can be
   checked afterwards - on Windows nobody sees the program's console output */
void launcher_log(const char *fmt, ...)
{
    static std::mutex m;
    std::lock_guard<std::mutex> lk(m);
    mkdirs(cache_dir());
    FILE *f = fopen(ag::paths::log().c_str(), "a");
    if (!f) return;
    time_t t = time(nullptr);
    char ts[32];
    strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", localtime(&t));
    fprintf(f, "%s ", ts);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

/* ---------- settings (settings.h) ------------------------------------------- */
ngl::Settings g_cfg;
void load_settings() { g_cfg = ngl::load_settings(); ag::sfx::on(g_cfg.ui_sounds); }
Uint32 g_saved = 0;                       /* how often the settings were saved: a value that was changed is heard (menu_click) */
void save_settings() { g_saved++; ngl::save_settings(g_cfg); }

/* ---------- library -------------------------------------------------------- */
enum class Sys { CD, AES, CPS, Other };   /* Other: another machine, played by an engine of its own (ag_engines.h) */
enum class Status { Unknown, Untranslated, Queued, Translating, Native, Failed, Outdated,   /* Outdated: library of an older translator generation */
                    Bad, Missing };   /* ArcadeRecomp: the file cannot be read as a game (Game::why); half of a CPS game (Game::need) */

struct Game {
    std::string path, title, set, year, maker;
    Sys sys = Sys::CD;
    bool standalone = false;  // ZIP-only pilot: no external game program
    std::string engine;       /* Other: "mame", "naomi", "dolphin", "n64", "nds", "psp", or its machine: "ps1", "nes" (ag_machines.h) */
    int players = 0;          /* Other: at once, as the engine says */
    std::string cover;        /* a machine's game: its name in the collection of covers */
    std::string program;      /* CPS: the game's own program (cps/<set>.exe); path is then the ROM set */
    long long size = 0, mtime = 0;
    std::string id;           /* empty until known */
    Status status = Status::Unknown;
    bool before = false;      /* Neo Geo: it could be played once; a newer launcher gets it ready again */
    int percent = -1;         /* how far it is while it gets ready; -1: not known */
    bool favourite = false;   /* from the game settings */
    long long play_seconds = 0, last_played = 0;   /* from the play statistics */
    int order = 0;            /* scan order (ROM folders in their order): the first copy of a game wins */
    int four_player = -1;    /* Kizuna board variant, or -1 for games without a choice */
    std::string also;   /* a second game in the same ZIP (a merged set): its name, so that Play opens this one */
    std::string key() const { return four_player == 1 ? path + "\t4p" : also.empty() ? path : path + "\t" + also; }
    const char *board_arg() const { return four_player < 0 ? nullptr : four_player ? "--four-player" : "--two-player"; }
    std::string need;         /* CPS: the file that is missing ("punisheru.zip", "dino.exe"); empty: complete */
    bool checking = false;    /* ZIP-only pilot: not looked at yet (need is not known) */
    std::string why;          /* Status::Bad: what is wrong with the file, in plain words */
    bool dup = false;         /* another copy of a game listed earlier (same cartridge set or CD id): hidden */
};

/* a game the launcher prepares and plays with its own Neo Geo machine */
bool neo(const Game &g) { return g.sys == Sys::CD || g.sys == Sys::AES; }
/* one with a code for online matches (whether it may play online: offline_only) */
bool cart(const Game &g) { return g.sys == Sys::AES || g.sys == Sys::CPS || (g.sys == Sys::Other && ag::engines::match_can(g.engine) && (g.players > 1 || g.engine == "psp")); }

std::vector<Game> g_games;
/* a game of the list (not a second copy, and not one that still lacks a file) */
bool counted(const Game &g) { return !g.dup && g.need.empty(); }
std::mutex g_mx;              /* guards Game::id while the id worker runs */

std::string lower(std::string s)
{
    for (auto &c : s) c = (char)tolower((unsigned char)c);
    return s;
}
std::string ext_of(const std::string &p)
{
    size_t d = p.rfind('.');
    return d == std::string::npos ? "" : lower(p.substr(d + 1));
}
/* the same of a packed file, by its first bytes: many a .zip from the internet is a .7z or a .rar with the wrong ending */
std::string packed_kind(const std::string &p)
{
    const std::string x = ext_of(p);
    if (x != "zip" && x != "7z" && x != "rar") return x;
    char is[6] = {};
    if (FILE *f = fopen(p.c_str(), "rb")) { const size_t n = fread(is, 1, sizeof is, f); fclose(f); if (n < sizeof is) return x; }
    return !memcmp(is, "PK", 2) ? "zip" : !memcmp(is, "7z\xbc\xaf\x27\x1c", 6) ? "7z" : !memcmp(is, "Rar!", 4) ? "rar" : x;
}
std::string stem_of(const std::string &p)
{
    size_t s = p.rfind('/');
    std::string b = s == std::string::npos ? p : p.substr(s + 1);
    size_t d = b.rfind('.');
    return d == std::string::npos ? b : b.substr(0, d);
}

std::string settings_name(const Game &g)
{
    if (g.four_player >= 0) return g.four_player ? "kizuna4way" : "kizuna";
    if (g.sys == Sys::Other) return g.engine + "-" + g.set;
    if (g.standalone) return g.set;   /* the reviewed game id: a favourite and the history stay when the ZIP is moved or renamed */
    return ngl::game_settings_name(g.path);
}

void set_cart_title(Game &g, const char *set)
{
    g.set = set;
    const char *year = nullptr, *maker = nullptr;
    const char *title = cart_title(set, &year, &maker);
    g.title = title ? title : set;
    if (year) g.year = year;
    if (maker) g.maker = maker;
}

/* ArcadeRecomp: programs (.exe) and ZIPs met while the folders are looked through, in the order found, for the CPS games */
struct Found { std::vector<std::string> programs, zips, packed, loose; bool one = false; };   /* packed: .7z, .rar and ZIPs in a ZIP; loose: folders of unpacked ROM files; one: a file the player added by itself is looked at */
std::atomic<bool> g_scan_stop{false};   /* the launcher is closing: a look through a big folder ends at once */

/* a file of a kind the launcher knows: added to what was found, when it is a game */
void scan_file(const std::string &p, const struct stat &st, std::vector<Game> &out, Found &found, const std::function<void(Game &)> &use_dat);
struct CpsName;
const CpsName *cps_name(const std::string &program);
bool cps_set_name(const std::string &set);
bool zip_has_game(const std::string &zip, const CpsName &n);
void list_folder(const std::string &dir, Found &f);
std::string parent_of(const std::string &p);

/* a loose ROM file of a Neo Geo cartridge by its name (232-p1.p1, kof97_c1.rom): 'p', 'c', 's', 'm', 'v' or 0 */
char rom_kind(const std::string &path)
{
    const std::string n = lower(path.substr(path.rfind('/') + 1)), x = ext_of(n);
    auto is = [](const std::string &s) { return (s.size() == 2 || (s.size() == 3 && s[0] == 'v')) && strchr("pcsmv", s[0]) && isdigit((unsigned char)s[1]) && (s.size() == 2 || isdigit((unsigned char)s[2])); };
    if (x == "sp2") return 'p';
    if (is(x)) return x[0];
    if (x != "rom" && x != "bin") return 0;
    const std::string s = n.substr(0, n.size() - 4);
    const size_t at = s.find_last_of("-_");
    return at != std::string::npos && is(s.substr(at + 1)) ? s[at + 1] : 0;
}

/* a loose file of a Capcom game this launcher plays, by the name collections give it (cde_23a.8f, sz3u.03c) */
bool cps_part(const std::string &path)
{
#ifdef AG_CPS_PILOT
    static const std::set<std::string> names = []() {
        std::set<std::string> v;
        for (const auto &t : ag::pilot::titles) for (size_t i = 0; i < t.count; i++)
            for (size_t n = 0; n < t.sets[i].count; n++) v.insert(lower(t.sets[i].parts[n].name));
        return v;
    }();
    return names.count(lower(path.substr(path.find_last_of("/\\") + 1))) != 0;
#else
    (void)path;
    return false;
#endif
}

void scan_dir(const std::string &dir, int remaining, std::set<std::string> &visited, std::vector<Game> &out, Found &found)
{
    DIR *d = opendir(dir.c_str());
    if (!d) return;
    const auto dat = ngl::dat_load_dir(dir);   /* titles from a .dat/.xml beside the games (issue #44) */
    auto use_dat = [&dat](Game &g) {
        auto it = dat.find(lower(stem_of(g.path)));
        if (it == dat.end()) return;
        g.title = it->second.title;
        if (!it->second.year.empty()) g.year = it->second.year;
        if (!it->second.maker.empty()) g.maker = it->second.maker;
    };
    int p_roms = 0, c_roms = 0, cps_parts = 0;
    while (dirent *e = g_scan_stop ? nullptr : readdir(d)) {
        if (e->d_name[0] == '.') continue;
        std::string p = dir + "/" + e->d_name;
        if (!ag::discovery::child(p)) continue;
        struct stat st;
        if (stat(p.c_str(), &st)) continue;
        if (S_ISDIR(st.st_mode)) { if (remaining > 0) scan_dir(p, remaining - 1, visited, out, found); continue; }
        if (!visited.insert(ag::discovery::key(p)).second) continue;
        const char kind = rom_kind(p);
        p_roms += kind == 'p'; c_roms += kind == 'c'; cps_parts += cps_part(p);
        scan_file(p, st, out, found, use_dat);
    }
    closedir(d);
    if ((p_roms && c_roms > 1) || cps_parts > 5) found.loose.push_back(dir);
}

Game other_game(const std::string &p, const struct stat &st, const ag::engines::Match &m)
{
    Game g;
    g.path = p; g.size = st.st_size; g.mtime = st.st_mtime;
    g.sys = Sys::Other;
    g.engine = m.engine; g.set = m.set; g.title = m.title; g.year = m.year; g.maker = m.maker; g.need = m.need; g.players = m.players; g.cover = m.cover;
    return g;
}
void scan_file(const std::string &p, const struct stat &st, std::vector<Game> &out, Found &found, const std::function<void(Game &)> &use_dat)
{
    if (ag::bios::take(p, (uint64_t)st.st_size)) return;   /* (a machine's own file, not a game: it is kept for its games) */
    std::string x = packed_kind(p);
    if (x == "exe") {
        found.programs.push_back(p);
        /* a big one may be a download that unpacks itself: it is looked into like a .rar, and never started */
        if ((uint64_t)st.st_size > (100ull << 20)) found.packed.push_back(p);
    }
    else if (x == "zip") found.zips.push_back(p);
    else if (x == "7z" || x == "rar") found.packed.push_back(p);
    Game g;
    g.path = p; g.size = st.st_size; g.mtime = st.st_mtime;
    if (ag::engines::Match m; ag::engines::disc(p, m)) { out.push_back(other_game(p, st, m)); return; }
    /* (a ZIP whose file names do not say "a console's game" waits until the arcade sets are known: scan_all) */
    if (ag::engines::Match m; ag::engines::console(p, m, found.one && !rom_kind(p) && !cps_part(p)) && (x != "zip" || m.named)) { out.push_back(other_game(p, st, m)); return; }
    if (x == "gcm" || x == "rvz" || x == "wia" || x == "wbfs" || x == "ciso" || x == "pbp" || x == "cso") return;
    if (x == "chd" || x == "cue" || x == "iso") {
        /* what comes as far as here is a Neo Geo CD when the disc says so itself. A disc of a machine there is no part
           for, and one that is no game, are not listed: where they were added it is said what they are (add_paths) */
        if (ag::discs::read(p).other != "neocd") return;
        g.sys = Sys::CD;
        g.title = stem_of(p);
    } else if (char cd_title[256]; x == "zip" && disc_archive_is_cd(p.c_str(), cd_title, sizeof cd_title)) {
        /* a disc packed in a ZIP: a Neo Geo CD is played from there, any other one is unpacked first (unpack_game) */
        if (ag::discs::in_zip(p).disc.other != "neocd") { found.packed.push_back(p); return; }
        g.sys = Sys::CD;                     /* CD image (CUE sheet or ISO) packed in a ZIP */
        g.title = cd_title;
    } else if (x == "neo" || x == "zip") {
        bool kizuna;
        if (!cart_probe(p.c_str(), &kizuna)) { if (x == "zip") found.packed.push_back(p); return; }
        g.sys = Sys::AES;
        if (kizuna) {
            g.four_player = 0;
            set_cart_title(g, "kizuna");
            out.push_back(g);
            g.four_player = 1;
            set_cart_title(g, "kizuna4p");
        } else if (x == "zip") {
            std::string stem = stem_of(p);
            const char *set = cart_canonical_set(stem.c_str());
            if (!cart_title(set, nullptr, nullptr))   /* a ZIP with a name of its own: known by what is in it */
                if (const char *real = cart_identify(p.c_str())) set = real;
            if (!strcasecmp(set, "kizuna") || !strcasecmp(set, "kizuna4p") || cart_borrowed_name(p.c_str(), set)) g.title = stem;
            else set_cart_title(g, set);
        } else {
            /* .neo: a known set name as file name (aof2.neo), else the title in the header
               (NeoBuilder files with any name), else the file name */
            std::string stem = stem_of(p);
            const char *set = cart_canonical_set(stem.c_str());
            char name[34], maker[18]; unsigned year = 0;
            const char *year_text = nullptr, *maker_text = nullptr;
            if (const char *title = cart_title(set, &year_text, &maker_text)) {
                g.title = title;             /* g.set stays empty: duplicates by game id */
                if (year_text) g.year = year_text;
                if (maker_text) g.maker = maker_text;
            } else if (cart_neo_info(p.c_str(), name, maker, &year) && name[0]) {
                g.title = name;
                if (maker[0]) g.maker = maker;
                if (year >= 1990 && year <= 2099) g.year = std::to_string(year);
            } else g.title = stem;
        }
    } else return;
    if (g.four_player < 0 && use_dat) use_dat(g);
    out.push_back(g);
}

/* CPS games (ArcadeRecomp). A CPS game is its own program, built with cps2recomp, and the player's own ROM set:
     <launcher folder>/cps/<game>.exe       the game program, with the files it needs beside it (SDL3.dll ...)
     <launcher folder>/cps/roms/<set>.zip   the ROM set
     <launcher folder>/cps/titles.tsv       optional: "<game> TAB <title>" a line
   Extra game folders and individual files are explicit. Never look in an unselected parent
   for a matching executable. Players can add both halves or select their common game folder.
   A program is not always named after its ROM set (punisher.exe plays punisheru.zip): cps_names.inc says which belongs.
   Nothing is translated here: the program holds the game's code. A program without its ROM set, or a ROM set without its
   program, cannot be played: it is listed apart ("Missing a file"), with a button to choose what it lacks. */
struct CpsName { const char *program, *set, *parent, *title, *crcs; };
const CpsName CPS_NAMES[] = {
#include "cps_names.inc"
};
const CpsName *cps_name(const std::string &program)
{
    for (auto &n : CPS_NAMES) if (program == n.program) return &n;
    return nullptr;
}
std::string cps_dir() { return ag::paths::cps(); }
std::string games_folder() { return ag::paths::games(); }   /* ArcadeRecomp: the default place for game files */
bool cps_set_name(const std::string &set)
{
    for (auto &n : CPS_NAMES) if (set == lower(n.set) || set == n.program) return true;
    return false;
}
std::string parent_of(const std::string &p)
{
    size_t s = p.rfind('/');
    return s == std::string::npos || s == 0 ? "" : p.substr(0, s);
}

void add_games_dialog();
std::string g_cps_note;                    /* what is missing for CPS games that were found in part; empty: nothing */
std::vector<std::string> g_library_watch;      /* validated library directories only */

/* the programs and ZIPs directly in one folder */
void list_folder(const std::string &dir, Found &found)
{
    DIR *d = opendir(dir.c_str());
    if (!d) return;
    while (dirent *e = readdir(d)) {
        std::string p = dir + "/" + e->d_name, x = ext_of(p);
        if ((x != "exe" && x != "zip") || !ag::discovery::child(p)) continue;
        if (x == "zip" && packed_kind(p) != "zip") continue;
        if (x == "exe") found.programs.push_back(p);
        else if (x == "zip") found.zips.push_back(p);
    }
    closedir(d);
}

/* the checksums of the files in a ZIP, whatever the files and folders in it are called */
std::set<std::string> zip_checksums(const std::string &zip)
{
    static std::mutex m;
    std::lock_guard<std::mutex> lk(m);
    static std::map<std::string, std::set<std::string>> known;   /* path, size and time -> the checksums in it */
    struct stat st;
    if (stat(zip.c_str(), &st)) return {};
    const std::string key = zip + "\t" + std::to_string((long long)st.st_size) + "\t" + std::to_string((long long)st.st_mtime);
    auto it = known.find(key);
    if (it == known.end()) {
        std::set<std::string> crcs;
        mz_zip_archive z;
        memset(&z, 0, sizeof z);
        if (mz_zip_reader_init_file(&z, zip.c_str(), 0)) {
            for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z); i++) {
                mz_zip_archive_file_stat fs;
                if (!mz_zip_reader_file_stat(&z, i, &fs)) continue;
                char hex[16];
                snprintf(hex, sizeof hex, "%08x", (unsigned)fs.m_crc32);
                crcs.insert(hex);
            }
            mz_zip_reader_end(&z);
        }
        it = known.emplace(key, std::move(crcs)).first;
    }
    return it->second;
}
/* does the ZIP hold every program file of the game? */
bool zip_has_game(const std::string &zip, const CpsName &n)
{
    const std::string all = n.crcs;
    const auto have = zip_checksums(zip);
    for (size_t i = 0; i + 8 <= all.size(); i += 9) if (!have.count(all.substr(i, 8))) return false;
    return all.size() >= 8;
}
#ifdef AG_CPS_PILOT
/* the games a ZIP is of: every one whose own first program file it has (a merged set holds several), else the one it is
   named after */
std::vector<const ag::pilot::Title *> titles_of(const std::string &zip, bool by_name = true)
{
    std::vector<const ag::pilot::Title *> of;
    const auto have = zip_checksums(zip);
    for (const auto &t : ag::pilot::titles)
        for (size_t i = 0; i < t.count && !t.second; i++) {
            char hex[16];
            snprintf(hex, sizeof hex, "%08x", (unsigned)t.sets[i].parts[0].crc);
            if (have.count(hex)) { of.push_back(&t); break; }
        }
    if (of.empty() && by_name) if (const auto *t = ag::pilot::named(zip)) of.push_back(t);
    return of;
}
#endif

std::map<std::string, std::string> read_titles(const std::string &dir)
{
    std::map<std::string, std::string> titles;
    if (!ag::discovery::child(dir + "/titles.tsv")) return titles;
    if (FILE *f = fopen((dir + "/titles.tsv").c_str(), "r")) {
        char line[512];
        while (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (char *t = strchr(line, '\t')) { *t = 0; titles[lower(line)] = t + 1; }
        }
        fclose(f);
    }
    return titles;
}

/* found: what the walk through the game folders met. files: the files that were added one by one */
/* ---- games packed in another way: a .7z or .rar, a ZIP with the game's ZIP in it, a folder of unpacked ROM files.
   Made into a normal .zip once, in the launcher's own folder; the player's file stays as it is. "" when there is no
   game in it. */
std::string unpacked_dir() { return ag::paths::unpacked(); }
void remove_tree(const std::string &dir)       /* (only ever a working folder of our own, inside unpacked_dir()) */
{
    std::error_code ec;
    if (dir.rfind(unpacked_dir() + "/", 0) == 0) std::filesystem::remove_all(std::filesystem::u8path(dir), ec);
}
bool zip_files(const std::vector<std::string> &files, const std::string &to)
{
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    const std::string tmp = to + ".part";
    if (!mz_zip_writer_init_file(&z, tmp.c_str(), 0)) return false;
    bool ok = true;
    for (auto &f : files) ok = ok && mz_zip_writer_add_file(&z, f.substr(f.rfind('/') + 1).c_str(), f.c_str(), nullptr, 0, 1);
    ok = ok && mz_zip_writer_finalize_archive(&z);
    mz_zip_writer_end(&z);
    if (ok) { remove(to.c_str()); ok = plat_rename(tmp.c_str(), to.c_str()) == 0; }
    if (!ok) remove(tmp.c_str());
    return ok;
}
bool cartridge_file(const std::string &p) { ag::engines::Match m; return ag::engines::console(p, m, false); }
bool known_zip(const std::string &p)
{
    bool kizuna;
    if (cartridge_file(p)) return true;
    if (cart_probe(p.c_str(), &kizuna)) return true;
    for (auto &n : CPS_NAMES) if (zip_has_game(p, n)) return true;
#ifdef AG_CPS_PILOT
    if (!titles_of(p).empty()) return true;
#endif
    ag::engines::Match m;                          /* an arcade game of another board: MAME's */
    return ag::engines::ready("mame") && ag::engines::arcade(p, m);
}

/* ---- a disc in a packed file (ag_discs.h). One of a machine the launcher has a part for is unpacked whole, once, into
   the launcher's own folder; the player's file stays as it is. What cannot be played, or cannot be unpacked, is said
   where the file was added. Nothing that lies in a packed file is ever started. */
std::map<std::string, std::string> g_packed_said;   /* a packed file -> what is to be said of it (guarded by g_mx) */
std::string g_unpacking;                            /* the packed file a disc is being taken out of right now (guarded by g_mx) */
void say_of(const std::string &src, const std::string &text)
{
    std::lock_guard<std::mutex> lk(g_mx);
    if (text.empty()) g_packed_said.erase(src); else g_packed_said[src] = text;
}
void unpacking(const std::string &name) { std::lock_guard<std::mutex> lk(g_mx); g_unpacking = name; }
bool disc_plays(const ag::discs::Disc &d)
{
    return !d.machine.empty() || d.other == "neocd" || d.other == "gc" || d.other == "wii" || (d.other == "psp" && ag::engines::ready("psp"));
}
/* "a PSP game. This launcher does not play those yet." / "a film on DVD, not a game." */
std::string not_played(const std::string &is) { return is + (is.find(", not ") != std::string::npos ? "." : ". This launcher does not play those yet."); }
std::string megabytes(uint64_t bytes)
{
    char t[32];
    if (bytes >= (1000ull << 20)) snprintf(t, sizeof t, "%.1f GB", (double)bytes / 1073741824.0);
    else snprintf(t, sizeof t, "%d MB", (int)((bytes + (1u << 20) - 1) >> 20));
    return t;
}
/* is there room for that much in the launcher's folder, with a gigabyte to spare? why: what to say when there is not */
bool room_for(uint64_t bytes, const std::string &what, std::string &why)
{
    std::error_code e;
    mkdirs(unpacked_dir());
    const auto s = std::filesystem::space(std::filesystem::u8path(unpacked_dir()), e);
    uint64_t available = e ? ~0ull : (uint64_t)s.available;
    if (const char *t = getenv("NGL_GUI_TEST_FREE_MB")) available = strtoull(t, nullptr, 10) << 20;   /* test: as if the drive had this much room */
    if (available >= bytes + (1ull << 30)) return true;
    why = " holds " + what + " of " + megabytes(bytes) + ". To unpack it, the drive the launcher is on needs that much room and 1 GB more; it has " + megabytes(available) + " free. Make room and add it again.";
    return false;
}
/* What the launcher made of a packed file lies in a folder of its own, with a note of where it came from (done.txt).
   A disc lies one folder further in, and that folder is called as the disc's folder in the packed file was, or as the
   packed file is: a disc whose own file says nothing ("game.cue") is named after its folder. */
std::string disc_folder(const std::string &its, const std::string &packed)
{
    for (std::string name : { its, packed }) {
        for (auto &c : name) if ((unsigned char)c < 32 || strchr("<>:\"/\\|?*", c)) c = '_';
        while (!name.empty() && (name.back() == ' ' || name.back() == '.')) name.pop_back();
        const std::string l = lower(name);
        if (!name.empty() && name[0] != '.' && l != "in" && l.rfind("opening", 0) != 0 && !ag::discovery::reserved(name)) return name;
    }
    return "disc";
}
std::vector<std::string> made_in(const std::string &dir)   /* the games in such a folder */
{
    std::vector<std::string> made, folders;
    if (DIR *o = opendir(dir.c_str())) {
        while (dirent *e = readdir(o)) {
            const std::string x = ext_of(e->d_name), f = dir + "/" + e->d_name;
            struct stat s;
            if (e->d_name[0] == '.' || stat(f.c_str(), &s)) continue;
            if (S_ISDIR(s.st_mode)) { folders.push_back(f); continue; }
            if (ag::discs::part(f)) continue;   /* (a track of a disc: its list is the game) */
            if (x == "zip" || x == "neo" || ag::machines::by_ending(x) || ag::discs::image_name(f)) made.push_back(f);
        }
        closedir(o);
    }
    for (const auto &d : folders) if (DIR *o = opendir(d.c_str())) {   /* its discs */
        while (dirent *e = readdir(o)) if (const std::string f = d + "/" + e->d_name; ag::discs::image_name(f) && !ag::discs::part(f)) made.push_back(f);
        closedir(o);
    }
    std::sort(made.begin(), made.end());
    return made;
}
std::vector<std::pair<std::string, std::string>> unpacked_folders()   /* every such folder, and the packed file it was made from */
{
    std::vector<std::pair<std::string, std::string>> all;
    if (DIR *o = opendir(unpacked_dir().c_str())) {
        while (dirent *e = readdir(o)) {
            if (e->d_name[0] == '.') continue;
            const std::string dir = unpacked_dir() + "/" + e->d_name;
            char line[4096] = {};
            if (FILE *f = fopen((dir + "/done.txt").c_str(), "r")) { if (!fgets(line, sizeof line, f)) line[0] = 0; fclose(f); }
            std::string from = line;
            while (!from.empty() && (from.back() == '\n' || from.back() == '\r')) from.pop_back();
            if (from.rfind("made from ", 0) == 0) all.emplace_back(dir, from.substr(10));
        }
        closedir(o);
    }
    return all;
}
/* the launcher's own unpacked copy of a packed file that was taken off the list, or (folder) of every packed file in a
   folder that was. The player's files themselves stay. keep: but not this copy. A file that is being unpacked at that
   very moment is noted with the number of the look that does it, and its copy goes as soon as it is made. */
std::atomic<int> g_look{0};                         /* the number of the look through the folders that runs, or ran last */
std::map<std::string, int> g_taken_off;             /* a file, or a folder with "/" after it (guarded by g_mx) */
void forget_unpacked(const std::string &src, const std::string &keep = "", bool folder = false)
{
    const std::string k = ag::discovery::key(src);
    if (k.empty()) return;
    if (keep.empty()) { std::lock_guard<std::mutex> lk(g_mx); g_taken_off[folder ? k + "/" : k] = g_look; }
    for (const auto &[dir, from] : unpacked_folders()) {
        const std::string f = ag::discovery::key(from);
        if (dir != keep && (f == k || (folder && f.rfind(k + "/", 0) == 0))) remove_tree(dir);
    }
}
bool taken_off_now(const std::string &src)          /* ... while this look was unpacking it */
{
    const std::string k = ag::discovery::key(src);
    std::lock_guard<std::mutex> lk(g_mx);
    for (const auto &[what, look] : g_taken_off)
        if (look == g_look && (what == k || what == k + "/" || (what.back() == '/' && k.rfind(what, 0) == 0))) return true;
    return false;
}
/* a disc that could not be unpacked is not tried again and again in this run: only when the player adds the file anew */
const char UNPACK_FAILED[] = " could not be unpacked. It may be damaged or have a password, or the drive is full. Unpack it yourself and add the file that is in it.";
std::set<std::string> g_unpack_failed;              /* (guarded by g_mx) */
void unpack_failed(const std::string &src)
{
    std::lock_guard<std::mutex> lk(g_mx);
    g_unpack_failed.insert(src);
    g_packed_said[src] = UNPACK_FAILED;
}
#ifdef _WIN32
/* one line of what "tar -tv" says of a packed file: "-rw-rw-rw-  0 0      0  4100685824 Jan 01  2010 Folder/Name.iso" */
bool tar_line(const std::string &line, std::string &name, uint64_t &bytes)
{
    size_t at = 0;
    auto word = [&]() {
        at = line.find_first_not_of(' ', at);
        if (at == std::string::npos) { at = line.size(); return std::string(); }
        const size_t end = std::min(line.find(' ', at), line.size());
        const std::string w = line.substr(at, end - at);
        at = end;
        return w;
    };
    const std::string kind = word();
    word(); word(); word();                        /* links, owner, group */
    const std::string size = word();
    word(); word(); word();                        /* month, day, and the time or the year */
    at = line.find_first_not_of(' ', at);
    if (kind.size() < 10 || kind[0] != '-' || size.empty() || !isdigit((unsigned char)size[0]) || at == std::string::npos) return false;
    name = line.substr(at);
    bytes = strtoull(size.c_str(), nullptr, 10);
    return true;
}
/* a file of a packed file, named for tar so that it takes this one: what tar reads as a sign of its own ("[PAL]"), and
   every letter that is not a plain one, stands for "anything here" */
std::string tar_pattern(const std::string &name)
{
    std::string p;
    for (const unsigned char c : name) {
        if (isalnum(c) || (c && strchr(" ._/()+,'&=~", c)) || (c == '-' && !p.empty())) p += (char)c;
        else if (p.empty() || p.back() != '*') p += '*';
    }
    return p;
}
/* tar at work, with nothing shown; ended when the launcher closes, or when stop() says so. Its answer: 0 all went
   well, -1 it was ended. log: what it says (of a file it could not unpack: that file's name and why) */
int run_tar(const std::vector<std::string> &words, const std::string &log, const std::function<bool()> &stop)
{
    std::vector<const char *> argv;
    for (auto &w : words) argv.push_back(w.c_str());
    argv.push_back(nullptr);
    plat_proc *p = plat_spawn(argv.data(), log.c_str(), PLAT_NO_WINDOW);
    if (!p) return -1;
    int code = -1;
    bool over = false;
    while (!(over = plat_poll(p, &code) != 0) && !g_scan_stop && !stop()) SDL_Delay(50);
    if (!over) {
        plat_stop(p);
        for (int i = 0; i < 250 && !plat_poll(p, &code); i++) SDL_Delay(20);   /* (until it is gone: it holds the files it was writing) */
        code = -1;
    }
    plat_free(p);
    return code;
}
#endif
std::vector<std::string> unpack_game(const std::string &src, bool folder)
{
    std::vector<std::string> made;
    struct stat st;
    if (stat(src.c_str(), &st)) return made;
    unsigned h = 2166136261u;                      /* a place of its own for each file, size and date */
    for (unsigned char c : src + "|" + std::to_string((long long)st.st_size) + "|" + std::to_string((long long)st.st_mtime)) h = (h ^ c) * 16777619u;
    char hex[16];
    snprintf(hex, sizeof hex, "%08x", h);
    const std::string dir = unpacked_dir() + "/" + hex, done = dir + "/done.txt";
    /* (looked through by this release, as it looks now and with the parts it has now: no game in it. What is to be said
       of the file is written there) */
    const std::string nothing = dir + "/nothing-" ARCADE_RELEASE "-2" + (ag::engines::ready("psp") ? "p" : "") + ".txt";
    say_of(src, "");
    auto none = [&](const std::string &say) {
        if (g_scan_stop) return;
        mkdirs(dir);
        if (FILE *f = fopen(nothing.c_str(), "w")) { fputs(say.c_str(), f); fclose(f); }
        say_of(src, say);
    };
    if (exists(nothing)) {
        char line[600] = {};
        if (FILE *f = fopen(nothing.c_str(), "r")) { if (!fgets(line, sizeof line, f)) line[0] = 0; fclose(f); }
        say_of(src, line);
        return made;
    }
    if (exists(done)) return made_in(dir);
    {
        std::lock_guard<std::mutex> lk(g_mx);
        if (g_unpack_failed.count(src)) { g_packed_said[src] = UNPACK_FAILED; return made; }
    }
    const std::string x = folder ? "" : packed_kind(src), stem = folder ? src.substr(src.rfind('/') + 1) : stem_of(src);
    auto roms_of = [](const std::string &d) {
        std::vector<std::string> v;
        if (DIR *o = opendir(d.c_str())) {
            while (dirent *e = readdir(o)) if ((rom_kind(e->d_name) || cps_part(e->d_name)) && ag::discovery::child(d + "/" + e->d_name)) v.push_back(d + "/" + e->d_name);
            closedir(o);
        }
        return v;
    };
    /* the games in a ZIP: ZIPs, .neo files and consoles' games, also in a ZIP in that ZIP. Of files with the same name (the same game for
       other machines) the first is taken */
    std::set<std::string> of_disc;                 /* the files of the ZIP that are a disc's: no cartridges */
    std::function<void(const std::string &, int)> open_zip = [&](const std::string &from, int depth) {
        mz_zip_archive z;
        memset(&z, 0, sizeof z);
        if (!mz_zip_reader_init_file(&z, from.c_str(), 0)) return;
        const std::string in = dir + "/opening" + std::to_string(depth);
        for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z) && !g_scan_stop; i++) {
            mz_zip_archive_file_stat fs;
            if (!mz_zip_reader_file_stat(&z, i, &fs) || fs.m_is_directory) continue;
            const std::string kind = ext_of(fs.m_filename);
            const bool cart = ag::machines::by_ending(kind) != nullptr;
            if ((kind != "zip" && kind != "neo" && !cart) || fs.m_uncomp_size > ((kind == "neo" ? 900ull : 300ull) << 20)) continue;
            if (depth == 0 && of_disc.count(fs.m_filename)) continue;
            std::string n = fs.m_filename;
            for (auto &c : n) if (c == '\\' || c == ':') c = '/';
            n = n.substr(n.rfind('/') + 1);
            const std::string to = dir + "/" + n, tmp = in + "/" + n;
            if (std::find(made.begin(), made.end(), to) != made.end()) continue;
            mkdirs(in);
            if (mz_zip_reader_extract_to_file(&z, i, tmp.c_str(), 0)) {
                if (cart ? cartridge_file(tmp) : known_zip(tmp)) { remove(to.c_str()); if (!plat_rename(tmp.c_str(), to.c_str())) made.push_back(to); }
                else if (kind == "zip" && depth < 2) open_zip(tmp, depth + 1);
            }
            remove(tmp.c_str());
        }
        mz_zip_reader_end(&z);
        if (exists(in)) remove_tree(in);
    };
    if (folder) {
        std::vector<std::string> files = roms_of(src);
        mkdirs(dir);
        if (files.size() >= 4 && zip_files(files, dir + "/" + stem + ".zip")) made.push_back(dir + "/" + stem + ".zip");
    } else if (x == "zip") {                       /* the game's ZIP or .neo in a ZIP */
        /* a disc in the ZIP: what it is can mostly be read without unpacking it */
        const ag::discs::Packed in = ag::discs::in_zip(src);
        of_disc.insert(in.files.begin(), in.files.end());
        open_zip(src, 0);
        if (!in.image.empty() && !g_scan_stop) {
            std::string is = ag::discs::called(in.disc), why, inner = in.image.substr(0, std::min(in.image.size(), in.image.find_last_of("/\\")));
            if (inner == in.image) inner.clear();   /* (it lies in no folder of the ZIP) */
            const std::string place = dir + "/" + disc_folder(inner.substr(inner.find_last_of("/\\") + 1), stem);
            const std::string image = place + "/" + in.image.substr(in.image.find_last_of("/\\") + 1);
            if (!is.empty() && !disc_plays(in.disc)) say_of(src, " holds " + not_played(is));
            else if (is.empty() && in.bytes > (1500ull << 20)) say_of(src, " holds a disc that cannot be looked into while it is packed. Unpack it and add the file that is in it.");
            else if (!room_for(in.bytes, is.empty() ? "a disc" : is, why)) say_of(src, why);
            else {
                unpacking(stem);
                ag::bios::take_beside(src);        /* (a machine's own file that came with the game: kept for its games) */
                const bool ok = ag::discs::unpack(src, in, place, [&]() { return g_scan_stop.load() || taken_off_now(src); });
                unpacking("");
                const ag::discs::Disc d = ok ? ag::discs::read(image) : ag::discs::Disc();
                if (ok && disc_plays(d)) made.push_back(image);
                else if (ok) {                     /* (it could only be read once it was unpacked, and it is no game for this launcher) */
                    remove_tree(place);
                    is = ag::discs::called(d);
                    if (made.empty()) none(is.empty() ? "" : " holds " + not_played(is));
                } else {
                    remove_tree(place);
                    if (!g_scan_stop && !taken_off_now(src)) unpack_failed(src);
                }
            }
        }
        if (made.empty()) {                        /* (looked at again next time: cheap) */
            std::error_code e;
            std::filesystem::remove(std::filesystem::u8path(dir), e);   /* (the folder, when nothing is in it) */
            return made;
        }
    }
#ifdef _WIN32
    else {                                         /* .7z, .rar: Windows 11's own tar reads them */
        const char *win = getenv("WINDIR");
        const std::string tar = std::string(win ? win : "C:/Windows") + "/System32/tar.exe";
        const char *list[] = { tar.c_str(), "-tvf", src.c_str(), nullptr };
        char *c = exists(tar) ? plat_capture_out(list) : nullptr;   /* (without what it says of a damaged file: that would be read as a name) */
        if (!c) return made;
        struct Entry { std::string name; uint64_t bytes = 0; };
        std::vector<Entry> all, images;
        bool game = false, maybe = false, neo = false;
        int cps_parts = 0;
        uint64_t total = 0, disc_bytes = 0;
        std::stringstream lines(c);
        free(c);
        for (std::string l; std::getline(lines, l);) {
            while (!l.empty() && isspace((unsigned char)l.back())) l.pop_back();
            Entry e;
            if (!tar_line(l, e.name, e.bytes)) continue;
            all.push_back(e);
            total += e.bytes;
            const std::string &n = e.name, s = lower(stem_of(n));
            cps_parts += cps_part(n);
            game |= cps_parts > 5 || rom_kind(n) == 'c' || (ext_of(n) == "zip" && (cart_title(s.c_str(), nullptr, nullptr) || cps_set_name(s)));
            neo |= ext_of(n) == "neo";
            maybe |= (ext_of(n) == "zip" || ag::machines::by_ending(ext_of(n))) && e.bytes < (300ull << 20);   /* (a ZIP with a name of its own, or a console's game: looked into, once) */
            if (ag::discs::image_name(n)) images.push_back(e);
        }
        maybe = maybe && total <= (300ull << 20);
        /* a disc in it. One that is a single file (.iso .cso) says what it is by its beginning, and tar gives that without
           unpacking the rest. A disc of several files, a .chd and a .cdi say it only once they are unpacked */
        std::string is, why;
        bool disc = !images.empty();
        if (disc) {
            for (auto &e : all) if (ag::discs::image_name(e.name) || ag::discs::track_name(e.name)) disc_bytes += e.bytes;
            ag::discs::Disc d;
            const std::string kind = images.size() == 1 ? ext_of(images[0].name) : "";
            if (kind == "iso" || kind == "cso") {
                const std::string one = tar_pattern(images[0].name);
                const char *show[] = { tar.c_str(), "-xOf", src.c_str(), "--fast-read", one.c_str(), nullptr };
                size_t n = 0;
                if (char *b = plat_capture_some(show, 32u << 20, &n, []() -> bool { return g_scan_stop; })) { d = ag::discs::read((const uint8_t *)b, n); free(b); }
            }
            is = ag::discs::called(d);
            if (!is.empty() && !disc_plays(d)) { disc = false; why = " holds " + not_played(is); }
            else if (is.empty() && disc_bytes > (1500ull << 20)) { disc = false; why = " holds a disc that cannot be looked into while it is packed. Unpack it and add the file that is in it."; }
        }
        if (!game && !neo && !maybe && !disc) { if (!why.empty() || x == "exe") none(why); return made; }   /* (a program that is no packed file: not asked again) */
        /* unpacked: all of it; of a big file with much else in it only the disc, and what may be a machine's own file. A
           disc that is not for this launcher stays where it is */
        const std::string in = dir + "/in";
        std::vector<std::string> words = { tar, "-xf", src, "-C", in };
        /* a program that lies in the packed file is not a game of ours, and is not even unpacked */
        for (const char *program : { "*.[eE][xX][eE]", "*.[dD][lL][lL]", "*.[mM][sS][iI]", "*.[sS][cC][rR]", "*.[bB][aA][tT]", "*.[cC][mM][dD]", "*.[cC][oO][mM]", "*.[lL][nN][kK]", "*.[vV][bB][sS]", "*.[pP][sS]1" }) { words.push_back("--exclude"); words.push_back(program); }
        uint64_t need = total;
        auto of_disc = [](const Entry &e) { return ag::discs::image_name(e.name) || ag::discs::track_name(e.name); };
        if (disc && total - disc_bytes > (400ull << 20)) {
            need = disc_bytes;
            int more = 0;
            for (auto &e : all) {
                if (words.size() > 200) break;
                const std::string kind = ext_of(e.name);
                if (of_disc(e)) words.push_back(tar_pattern(e.name));
                else if (e.bytes <= (16u << 20) && more < 40 && (kind == "rom" || kind == "zip" || kind == "pce")) { words.push_back(tar_pattern(e.name)); need += e.bytes; more++; }
            }
        } else if (!disc) {
            for (auto &e : all) if (of_disc(e) && e.bytes >= (50u << 20) && words.size() < 200) { words.push_back("--exclude"); words.push_back(tar_pattern(e.name)); need -= e.bytes; }
        }
        if (std::string room; !room_for(need, disc ? (is.empty() ? "a disc" : is) : "games", room)) { say_of(src, room); return made; }   /* (looked at again when there is room) */
        if (exists(in)) remove_tree(in);           /* (what a run that was cut short left there) */
        mkdirs(in);
        if (disc) unpacking(stem);
        const std::string log = dir + "/tar.txt";
        const int done_well = run_tar(words, log, [&]() { return taken_off_now(src); });
        unpacking("");
        std::string complaints;                    /* what tar said: of a file it could not unpack, its name and why */
        if (FILE *f = fopen(log.c_str(), "rb")) { std::vector<char> b(1u << 20); complaints.assign(b.data(), fread(b.data(), 1, b.size(), f)); fclose(f); }
        remove(log.c_str());
        if (g_scan_stop || taken_off_now(src)) { remove_tree(dir); return {}; }   /* (the launcher closes, or the file was taken off the list) */
        if (done_well != 0) {
            std::string line = complaints.substr(0, 300);
            for (auto &c : line) if (c == '\n' || c == '\r') c = ' ';
            launcher_log("unpacking %s: tar ended with %d: %s", src.c_str(), done_well, line.c_str());
        }
        /* May what came out be trusted? Yes when tar ended well. When it did not: only if all it said is of single files,
           each by its name ("Folder/Read me.txt: Can't create ..."), and then the other files. Anything else (the packed
           file is cut short, a checksum is wrong) may be about any of them: tar makes such a file in its full size, with
           wrong contents. */
        auto plain = [](const std::string &n) { return n.substr(n.find_last_of("/\\") + 1); };
        std::set<std::string> named;               /* the files tar had something to say of */
        bool sound = done_well == 0;
        if (!sound && !complaints.empty() && complaints.size() < (1u << 20)) {
            sound = true;
            std::stringstream said(complaints);
            for (std::string l; sound && std::getline(said, l);) {
                while (!l.empty() && isspace((unsigned char)l.back())) l.pop_back();
                if (l.empty() || l.find("Error exit delayed from previous errors") != std::string::npos) continue;
                sound = false;
                for (auto &e : all) if (l.rfind(e.name + ": ", 0) == 0) { named.insert(plain(e.name)); sound = true; }
            }
        }
        /* a file that came out is whole: it can be trusted, and is as big as the packed file says */
        bool broken = !sound;
        auto whole = [&](const std::string &f) {
            const std::string name = plain(f);
            std::error_code e;
            const uint64_t bytes = (uint64_t)std::filesystem::file_size(std::filesystem::u8path(f), e);
            bool listed = false, same = false;
            for (auto &entry : all) if (plain(entry.name) == name) { listed = true; same = same || entry.bytes == bytes; }
            const bool ok = !e && sound && !named.count(name) && (!listed || same);
            broken = broken || !ok;
            return ok;
        };
        std::vector<std::string> discs_found;
        std::function<void(const std::string &, int)> look = [&](const std::string &d, int depth) {
            std::vector<std::string> files = roms_of(d);
            if (files.size() >= 4 && !neo && std::all_of(files.begin(), files.end(), whole)) {
                const std::string n = d == in ? stem : d.substr(d.rfind('/') + 1), to = dir + "/" + n + ".zip";
                if (zip_files(files, to)) made.push_back(to);
            }
            std::vector<std::string> subs;
            if (DIR *o = opendir(d.c_str())) {
                while (dirent *e = readdir(o)) {
                    if (e->d_name[0] == '.') continue;
                    const std::string p = d + "/" + e->d_name;
                    struct stat s;
                    if (!ag::discovery::child(p) || stat(p.c_str(), &s)) continue;
                    if (S_ISDIR(s.st_mode)) subs.push_back(p);
                    else if (named.count(plain(p)) || !sound) { broken = true; continue; }   /* (nothing is taken from it) */
                    else if (s.st_size <= (16 << 20) && ext_of(p) != "exe" && ext_of(p) != "dll" && ag::bios::take(p, (uint64_t)s.st_size)) continue;   /* (a machine's own file that came with the game: kept for its games) */
                    else if (ag::discs::image_name(p)) discs_found.push_back(p);
                    else if (const std::string kind = ext_of(p); kind == "zip" || kind == "neo" || ag::machines::by_ending(kind)) {
                        const std::string to = dir + "/" + e->d_name;
                        if (std::find(made.begin(), made.end(), to) != made.end() || !whole(p)) continue;
                        if (kind == "zip" || kind == "neo" ? known_zip(p) : cartridge_file(p)) { if (!plat_rename(p.c_str(), to.c_str())) made.push_back(to); }
                        else if (kind == "zip") open_zip(p, 1);
                    }
                }
                closedir(o);
            }
            if (depth < 4) for (auto &s : subs) look(s, depth + 1);
        };
        look(in, 0);
        /* its discs: one the launcher has a part for stays, with its tracks, beside the other games made of this file.
           Half a disc is not kept */
        for (const auto &image : discs_found) {
            if (ag::discs::part(image)) continue;
            const ag::discs::Disc d = ag::discs::read(image);
            if (!disc_plays(d)) { if (const std::string w = ag::discs::called(d); why.empty() && !w.empty()) why = " holds " + not_played(w); continue; }
            const std::vector<std::string> its = ag::discs::files_of(image);
            if (!std::all_of(its.begin(), its.end(), whole)) continue;
            /* (its folder in the packed file: the one the image lies in, when that is not the place all was unpacked to) */
            const std::string from = image.substr(0, image.rfind('/')), place = dir + "/" + disc_folder(from == in ? "" : from.substr(from.rfind('/') + 1), stem);
            std::string kept;
            bool ok = true;
            mkdirs(place);
            for (const auto &f : its) {
                const std::string to = place + "/" + f.substr(f.rfind('/') + 1);
                remove(to.c_str());
                ok = ok && !plat_rename(f.c_str(), to.c_str());
                if (f == image) kept = to;
            }
            if (ok && !kept.empty()) made.push_back(kept);
        }
        remove_tree(in);
        /* a game was to come out of it, and did not come out whole: said, and tried again when the player adds the file anew */
        if (made.empty() && broken) {
            std::error_code e;
            std::filesystem::remove(std::filesystem::u8path(dir), e);   /* (the folder, when nothing is in it) */
            unpack_failed(src);
            return made;
        }
        if (made.empty() && !game && !g_scan_stop) none(why);
    }
#endif
    /* the same game for several machines in one download: listed once, from its first .neo */
    if (std::any_of(made.begin(), made.end(), [](const std::string &p) { return ext_of(p) == "neo"; })) {
        std::set<std::string> names;
        made.erase(std::remove_if(made.begin(), made.end(), [&](const std::string &p) {
            bool twice = false;
            if (ag::machines::by_ending(ext_of(p)) || ag::discs::image_name(p)) return false;
            if (ext_of(p) == "neo") {
                char name[34], maker[18];
                unsigned year = 0;
                twice = cart_neo_info(p.c_str(), name, maker, &year) && name[0] && !names.insert(lower(name)).second;
            } else twice = !cart_title(cart_canonical_set(stem_of(p).c_str()), nullptr, nullptr) && !cart_identify(p.c_str()) && !cps_set_name(lower(stem_of(p)));
#ifdef AG_CPS_PILOT
            twice = twice && titles_of(p).empty();
#endif
            if (twice) remove(p.c_str());
            return twice;
        }), made.end());
    }
    /* a console's game in versions for several countries: the one most players know */
    std::map<std::string, std::string> best;
    for (auto &p : made) if (ag::engines::Match m; ag::machines::by_ending(ext_of(p)) && ag::engines::console(p, m, false)) {
        const auto [it, first] = best.emplace(m.engine + ":" + m.title, p);
        if (!first && ag::machines::version(stem_of(p)) > ag::machines::version(stem_of(it->second))) it->second = p;
    }
    made.erase(std::remove_if(made.begin(), made.end(), [&](const std::string &p) {
        if (!ag::machines::by_ending(ext_of(p)) || std::any_of(best.begin(), best.end(), [&](const auto &b) { return b.second == p; })) return false;
        remove(p.c_str());
        return true;
    }), made.end());
    if (!made.empty()) {
        if (taken_off_now(src)) { remove_tree(dir); return {}; }   /* (taken off the list while it was being unpacked) */
        if (FILE *f = fopen(done.c_str(), "w")) { fprintf(f, "made from %s\n", src.c_str()); fclose(f); }
        forget_unpacked(src, dir);                 /* (what was made of this file as it was before) */
        launcher_log("unpacked %s: %d game file(s)", src.c_str(), (int)made.size());
    }
    return made;
}

#ifdef AG_CPS_PILOT
ag::prepare::Index g_ready;                /* what was found complete before (user/cache; used by one scan at a time) */
std::atomic<bool> g_recheck{false};        /* asked for (Rescan, Retry, a game that did not start): nothing is taken from it */
/* does the game's module load? Asked of the launcher's own worker, in a program of its own; it does not start the game */
bool module_starts(const ag::pilot::Title &t)
{
    const char *argv[] = { g_exe.c_str(), "--ag-cps", "check", t.id, nullptr };
    if (const char *slow = getenv("NGL_GUI_TEST_SLOW_CHECK")) SDL_Delay((Uint32)atol(slow));   /* test: time to press Play meanwhile */
    plat_proc *p = plat_spawn(argv, nullptr, PLAT_OUT_NULL | PLAT_NO_WINDOW);
    if (!p) { launcher_log("%s: could not check its runtime (%s)", t.id, plat_spawn_error()); return false; }
    int code = -1, waited = 0;
    bool over = false;
    while (!(over = plat_poll(p, &code) != 0) && waited < 20000 && !g_scan_stop) { SDL_Delay(20); waited += 20; }
    if (!over) plat_stop(p);
    plat_free(p);
    if (over && code) launcher_log("%s: its runtime does not load (code %d)", t.id, code);
    return over && code == 0;
}
#endif
/* look: false = only what is known already (at the start, before the window is there); the rest is said to be "Checking" */
#ifdef AG_CPS_PILOT
/* the game's files are spread over several of the ZIPs found (a split set in two folders, a game that needs two): one
   whole ZIP of them, made in the cache. make false: only one that was made before and still holds. "": not all is there */
std::string joined_zip(const ag::pilot::Title &t, const std::vector<std::string> &zips, bool make, std::map<std::string, std::vector<std::string>> &made)
{
    std::map<std::string, std::string> where;   /* checksum -> the first ZIP with it */
    for (const auto &z : zips) if (z.rfind(unpacked_dir(), 0) != 0 || z.find("/joined-") == std::string::npos)
        for (const auto &c : zip_checksums(z)) where.emplace(c, z);
    for (size_t i = 0; i < t.count; i++) {
        std::vector<std::string> from;
        bool all = true;
        for (size_t n = 0; n < t.sets[i].count && all; n++) {
            char hex[16];
            snprintf(hex, sizeof hex, "%08x", (unsigned)t.sets[i].parts[n].crc);
            const auto at = where.find(hex);
            all = at != where.end();
            if (all) ag::discovery::append(from, at->second);
        }
        if (!all) continue;
        std::string mark = std::string(t.sets[i].name) + "\n";
        for (const auto &f : from) {
            struct stat st;
            if (stat(f.c_str(), &st)) return "";
            mark += f + "\t" + std::to_string((long long)st.st_size) + "\t" + std::to_string((long long)st.st_mtime) + "\n";
        }
        const std::string dir = unpacked_dir() + "/joined-" + t.id, zip = dir + "/" + t.sets[i].name + ".zip", list = dir + "/made from.txt";
        std::string old;
        if (FILE *f = fopen(list.c_str(), "rb")) { char b[8192]; old.assign(b, fread(b, 1, sizeof b, f)); fclose(f); }
        if (old != mark || !exists(zip)) {
            if (!make) return "";
            remove_tree(dir);
            mkdirs(dir);
            if (!ag::pilot::join(t.sets[i], from, zip)) continue;
            if (FILE *f = fopen(list.c_str(), "wb")) { fwrite(mark.data(), 1, mark.size(), f); fclose(f); }
            launcher_log("joined %s from %d files", zip.c_str(), (int)from.size());
        }
        for (const auto &f : from) made[f].push_back(zip);
        return zip;
    }
    return "";
}
#endif
void scan_cps(const Found &walked, std::vector<Game> &out, std::string &note, std::vector<std::string> &watch, bool look, std::map<std::string, std::vector<std::string>> &made)
{
#ifndef AG_CPS_PILOT
    (void)look; (void)made;
#endif
    Found all;
    for (const auto &dir : { cps_dir(), cps_dir() + "/roms" }) {
        auto d = ag::discovery::checked(dir);
        if (d.empty()) continue;
        ag::discovery::append(watch, d);
        list_folder(d, all);
    }
    all.programs.insert(all.programs.end(), walked.programs.begin(), walked.programs.end());
    all.zips.insert(all.zips.end(), walked.zips.begin(), walked.zips.end());
#ifdef AG_CPS_PILOT
    // One entry for each game, whatever its copies are called. A ZIP that holds several games is an entry for each.
    // A reviewed title ("offline") is never paired with a saved game EXE, even if the runtime is missing or the ZIP is
    // corrupt. The others use the player's own program when it is there with the ZIP it was made from.
    std::map<std::string, std::pair<const ag::pilot::Title *, std::vector<std::string>>> copies;
    std::vector<std::string> legacy;
    std::set<std::string> by_program, by_zip;
    for (const auto &t : ag::pilot::titles) {
        const auto *n = t.program ? cps_name(t.id) : nullptr;
        if (!n || std::none_of(all.programs.begin(), all.programs.end(), [&](const std::string &p) { return lower(stem_of(p)) == t.id; })) continue;
        for (const auto &zip : all.zips) if (zip_has_game(zip, *n)) { by_program.insert(t.id); break; }
    }
    for (const auto &zip : all.zips) {
        if (g_scan_stop) return;
        const auto of = titles_of(zip);
        bool old = of.empty();
        for (const auto *title : of) {
            if (!cps_name(title->id) || by_program.count(title->id)) { old = true; continue; }
            auto &c = copies[ag::prepare::identity(*title)];
            c.first = title;
            by_zip.insert(title->id);
            ag::discovery::append(c.second, zip);
        }
        if (old) legacy.push_back(zip);
    }
    ag::discovery::append(watch, ag::discovery::checked(ag::paths::runtime()));
    if (look && g_recheck.exchange(false)) g_ready.clear();
    g_ready.begin();
    std::set<std::string> taken;
    // (a game that needs the files of two: only when both are there, never as something missing)
    for (const auto &t : ag::pilot::titles) if (t.second && cps_name(t.id) && !by_program.count(t.id)) copies[ag::prepare::identity(t)].first = &t;
    for (const auto &[id, c] : copies) {
        const auto &[title, files] = c;
        auto stop = []() { return g_scan_stop.load(); };
        auto answer = ag::prepare::prepare(*title, files, g_ready, look, module_starts, stop);
        if (files.empty() || !answer.checked || (!answer.need.empty() && answer.need != ag::pilot::no_runtime)) {
            const auto whole = stop() ? "" : joined_zip(*title, all.zips, look, made);
            if (!whole.empty()) answer = ag::prepare::prepare(*title, { whole }, g_ready, look, module_starts, stop);
            else if (files.empty()) continue;
        }
        const auto *name = cps_name(title->id);
        Game g;
        g.standalone = true;
        g.sys = Sys::CPS;
        g.path = answer.path;
        g.set = name->program;
        g.id = "cps-" + g.set;
        g.title = name->title;
        if (!taken.insert(g.path).second) g.also = g.set;
        g.need = answer.need;
        g.checking = !answer.checked;
        g.status = g.checking ? Status::Unknown : g.need.empty() ? Status::Native : Status::Missing;
        struct stat st;
        if (!stat(g.path.c_str(), &st)) { g.size = st.st_size; g.mtime = st.st_mtime; }
        out.push_back(g);
    }
    if (look && !g_scan_stop) {
        g_ready.end();
        if (!g_ready.save(ag::paths::library_ready())) launcher_log("could not save %s", ag::paths::library_ready().c_str());
    }
    all.zips.swap(legacy); // A renamed pilot ZIP cannot be paired with a neighboring EXE.
#endif
    std::map<std::string, std::vector<std::string>> zips;   /* ZIP name -> where, first found first */
    for (auto &z : all.zips) zips[lower(stem_of(z))].push_back(z);

    std::map<std::string, std::map<std::string, std::string>> titles;   /* by folder */
    std::set<std::string> listed, programs, used;
    std::vector<std::pair<std::string, std::string>> no_rom;            /* title, the ZIP it needs */
    for (auto &p : all.programs) {
        const std::string name = lower(stem_of(p)), dir = parent_of(p);
#ifdef AG_CPS_PILOT
        if (const auto *t = ag::pilot::find(name); t && (!t->program || by_zip.count(name))) continue;
#endif
        const CpsName *n = cps_name(name);
        if (!n) {   /* a game cps2recomp got later: only beside its ROM set or in the launcher's own folders, by its own name */
            if (name.find("launcher") != std::string::npos || !zips.count(name)) continue;
            const bool beside = dir == cps_dir() || std::any_of(zips[name].begin(), zips[name].end(),
                [&](const std::string &z) { return parent_of(z) == dir || parent_of(z) == dir + "/roms"; });
            if (!beside) continue;
        }
        programs.insert(name);
        if (listed.count(name)) continue;             /* the first place a game is found in wins */
        std::string rom;
        if (n) {
            std::vector<std::string> names = { lower(n->set), name, lower(n->parent) };
            for (auto &zn : names) if (rom.empty() && !zn.empty() && zips.count(zn))
                for (auto &z : zips[zn]) if (zip_has_game(z, *n)) { rom = z; break; }
            for (auto &z : all.zips) if (rom.empty() && zip_has_game(z, *n)) rom = z;   /* a ZIP with a name of its own */
            /* none that is certainly right: the set by its name (its files may be shared with its parent's ZIP) */
            for (int i = 0; i < 2 && rom.empty(); i++) if (zips.count(names[(size_t)i])) rom = zips[names[(size_t)i]][0];
        } else rom = zips[name][0];
        if (rom.empty()) continue;
        listed.insert(name);
        used.insert(rom);
        if (!titles.count(dir)) titles[dir] = read_titles(dir);
        Game g;
        g.sys = Sys::CPS;
        g.program = p;
        g.path = rom;
        g.set = name;
        g.id = "cps-" + name;
        g.title = titles[dir].count(name) ? titles[dir][name] : n ? n->title : neoui::upper(name);
        g.status = Status::Native;
        struct stat st;
        if (!stat(rom.c_str(), &st)) { g.size = st.st_size; g.mtime = st.st_mtime; }
        out.push_back(g);
    }

    /* what was found only in part */
    auto half = [&](const CpsName &n, const std::string &program, const std::string &path, const std::string &need) {
        Game g;
        g.sys = Sys::CPS;
        g.program = program;
        g.path = path;
        g.set = n.program;
        g.id = "cps-" + std::string(n.program);
        g.title = n.title;
        g.need = need;
        g.status = Status::Missing;
        out.push_back(g);
    };
    note.clear();
    std::string roms_alone, programs_alone;
    int nr = 0, np = 0;
    for (auto &n : CPS_NAMES) {
#ifdef AG_CPS_PILOT
        if (const auto *t = ag::pilot::find(n.program); t && (!t->program || by_zip.count(n.program))) continue;
#endif
        const bool has = programs.count(n.program) != 0;
        if (has && !listed.count(n.program)) {
            if (np++ < 3) programs_alone += std::string(np > 1 ? ", " : "") + n.set + ".zip";
            for (auto &p : all.programs) if (lower(stem_of(p)) == n.program) { half(n, p, p, n.set + std::string(".zip")); break; }
        }
        if (!has) {
            std::string rom;
            if (zips.count(lower(n.set))) rom = zips[lower(n.set)][0];
            for (auto &z : all.zips) if (rom.empty() && zip_has_game(z, n)) rom = z;
            if (rom.empty() || used.count(rom)) continue;
            if (nr++ < 3) roms_alone += std::string(nr > 1 ? ", " : "") + n.program + ".exe";
            half(n, "", rom, n.program + std::string(".exe"));
        }
    }
    if (nr) note = std::to_string(nr) + (nr == 1 ? " Capcom CPS ROM set has" : " Capcom CPS ROM sets have") + " no game program yet. Needed: " + roms_alone
                       + (nr > 3 ? " and more" : "") + ". Choose the folder the programs are in, too.";
    else if (np && listed.empty()) note = std::to_string(np) + (np == 1 ? " Capcom CPS game program has" : " Capcom CPS game programs have") + " no ROM set yet. Needed: "
                       + programs_alone + (np > 3 ? " and more" : "") + ". Choose the folder your ROM sets are in, too.";
}

/* id cache: path \t size \t mtime \t id */
std::map<std::string, std::string> g_idcache;
std::string id_key(const Game &g) { return g.key() + (g.four_player == 0 ? "\t2p" : "") + "\t" + std::to_string(g.size) + "\t" + std::to_string(g.mtime); }

void load_idcache()
{
    FILE *f = fopen(ag::paths::library_ids().c_str(), "r");
    if (!f) return;
    char line[4096];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *t = strrchr(line, '\t');
        if (!t) continue;
        *t = 0;
        g_idcache[line] = t + 1;
    }
    fclose(f);
}

void save_idcache()
{
    mkdirs(cache_dir());
    std::string p = ag::paths::library_ids(), tmp = p + ".tmp";
    FILE *f = fopen(tmp.c_str(), "w");
    if (!f) return;
    for (auto &kv : g_idcache) fprintf(f, "%s\t%s\n", kv.first.c_str(), kv.second.c_str());
    fclose(f);
    plat_rename(tmp.c_str(), p.c_str());
}

/* the next look takes nothing from what was known */
void check_everything()
{
#ifdef AG_CPS_PILOT
    g_recheck = true;
#endif
}
const char *no_runtime()
{
#ifdef AG_CPS_PILOT
    return ag::pilot::no_runtime;
#else
    return "";
#endif
}

void mark_duplicates();
/* what a look through the folders found. Made on any thread; put in place (apply_scan) on the launcher's own */
struct Scan {
    std::vector<Game> games; std::string note; std::vector<std::string> watch;
    bool behind = false;
    std::map<std::string, std::vector<std::string>> unpacked;   /* a packed file or folder -> the ZIPs made of it */
    std::vector<std::string> unknown;   /* archives with no game in them that the launcher plays (and no part of one) */
};
std::vector<std::string> g_unknown;
std::map<std::string, std::vector<std::string>> g_unpacked;
Scan scan_all(const std::vector<std::string> &dirs, const std::vector<std::string> &files, bool behind, bool nested)
{
    Scan r;
    Found found;
    std::set<std::string> seen, ones;
    r.watch = ag::discovery::roots(games_folder(), ag::paths::roms(), dirs);
    for (const auto &d : r.watch) scan_dir(d, nested ? 3 : 0, seen, r.games, found);
    for (const auto &raw : files) {
        const auto p = ag::discovery::checked(raw);
        struct stat st;
        if (p.empty() || !seen.insert(ag::discovery::key(p)).second ||
            stat(p.c_str(), &st) || !S_ISREG(st.st_mode)) continue;
        found.one = true;
        scan_file(p, st, r.games, found, nullptr);
        ones.insert(p);
    }
    found.one = false;
    /* an archive with no game of ours in it: MAME may know it (arcade games of other boards) */
    if (ag::engines::ready("mame")) found.packed.erase(std::remove_if(found.packed.begin(), found.packed.end(), [&](const std::string &p) {
        ag::engines::Match m;
        struct stat st;
        if (g_scan_stop || packed_kind(p) != "zip" || ag::discovery::checked(p).empty() || stat(p.c_str(), &st)) return false;
        for (auto &n : CPS_NAMES) if (zip_has_game(p, n)) return false;
#ifdef AG_CPS_PILOT
        if (!titles_of(p, false).empty()) return false;
#endif
        static const std::set<std::string> parts = { "neogeo", "aes", "neocdz", "qsound", "qsound_hle" };
        if (parts.count(lower(stem_of(p))) || !ag::engines::arcade(p, m)) return false;
        r.games.push_back(other_game(p, st, m));
        return true;
    }), found.packed.end());
    /* no arcade set: a console's game in a ZIP whose file names do not say so (Sonic.bin) */
    found.packed.erase(std::remove_if(found.packed.begin(), found.packed.end(), [&](const std::string &p) {
        ag::engines::Match m;
        struct stat st;
        if (g_scan_stop || packed_kind(p) != "zip" || ag::discovery::checked(p).empty() || stat(p.c_str(), &st) || !ag::engines::console(p, m, ones.count(p) != 0)) return false;
        r.games.push_back(other_game(p, st, m));
        return true;
    }), found.packed.end());
    if (behind) {   /* (on the other thread only: unpacking takes a while) */
        g_look++;
        auto use = [&](const std::string &src, const std::string &z) {   /* z: a game file made of the packed file src */
            struct stat st;
            if (ag::discovery::checked(z).empty() || stat(z.c_str(), &st)) return;
            const size_t had = r.games.size();
            scan_file(z, st, r.games, found, nullptr);
            r.unpacked[src].push_back(z);
            /* an arcade game of another board that lay in the packed file: MAME's, as a ZIP by itself would be */
            bool ours = r.games.size() != had || ext_of(z) != "zip" || !ag::engines::ready("mame");
            for (auto &n : CPS_NAMES) ours = ours || zip_has_game(z, n);
#ifdef AG_CPS_PILOT
            ours = ours || !titles_of(z, false).empty();
#endif
            if (ag::engines::Match m; !ours && ag::engines::arcade(z, m)) r.games.push_back(other_game(z, st, m));
        };
        auto take = [&](const std::string &src, bool folder) {
            if (g_scan_stop || src.rfind(unpacked_dir(), 0) == 0 || ag::discovery::checked(src).empty()) return;
            for (auto &z : unpack_game(src, folder)) use(src, z);
        };
        const std::vector<std::string> packed = found.packed, loose = found.loose;
        for (auto &p : packed) {
            bool cps = false;                      /* (a CPS ROM set is a ZIP without a cartridge in it: nothing to unpack) */
            const bool zip = packed_kind(p) == "zip";
            if (zip) for (auto &n : CPS_NAMES) cps = cps || zip_has_game(p, n);
#ifdef AG_CPS_PILOT
            if (zip) cps = cps || !titles_of(p, false).empty();
#endif
            if (cps) continue;
            take(p, false);
            /* said by name where it was looked for (add_paths), not passed over in silence */
            static const std::set<std::string> system = { "neogeo", "aes", "neocdz", "qsound", "qsound_hle" };
            bool part = r.unpacked.count(p) || system.count(lower(stem_of(p))) || p.rfind(unpacked_dir(), 0) == 0;
#ifdef AG_CPS_PILOT
            part = part || ag::pilot::named(p);
#endif
            if (!part && ext_of(p) != "exe") r.unknown.push_back(p);
        }
        for (auto &d : loose) take(d, true);
        /* a single file that was unpacked and is gone now (deleted to make room, or its drive is not plugged in): what
           the launcher made of it is still its game, until the file is taken off the list (Settings) */
        for (const auto &raw : files) {
            struct stat gone;
            if (g_scan_stop || raw.empty() || !stat(raw.c_str(), &gone)) continue;
            for (const auto &[dir, from] : unpacked_folders())
                if (ag::discovery::key(from) == ag::discovery::key(raw)) for (auto &z : made_in(dir)) use(raw, z);
        }
    }
    scan_cps(found, r.games, r.note, r.watch, behind, r.unpacked);
    /* adventure games: a folder of files, or a ZIP of one, that ScummVM knows (ag_adventures.h). ScummVM is asked on the
       other thread only; here what it said before is enough */
    if (ag::engines::ready("scummvm")) {
        std::set<std::string> taken, twice;
        for (auto &g : r.games) if (!(g.sys == Sys::Other && g.engine == "dos")) taken.insert(g.path);   /* (a ZIP with DOS programs may be one as well) */
        std::vector<std::string> zips;
        for (auto &z : found.zips) if (!taken.count(z)) zips.push_back(z);
        for (auto &a : ag::adventures::find(r.watch, nested ? 3 : 0, zips, behind, &g_scan_stop)) {
            struct stat st;
            if (stat(a.where.c_str(), &st)) continue;
            r.games.erase(std::remove_if(r.games.begin(), r.games.end(), [&](const Game &g) { return g.path == a.where && !(g.sys == Sys::Other && g.engine == "scummvm"); }), r.games.end());
            ag::engines::Match m;
            m.engine = "scummvm"; m.set = a.set; m.title = a.title; m.cover = a.name; m.named = true; m.players = 1;
            Game g = other_game(a.where, st, m);
            if (!twice.insert(a.where).second) g.also = a.set;   /* (a second game in the same folder) */
            r.games.push_back(g);
            r.unknown.erase(std::remove(r.unknown.begin(), r.unknown.end(), a.where), r.unknown.end());
        }
    }
    r.unknown.erase(std::remove_if(r.unknown.begin(), r.unknown.end(), [&](const std::string &p) { return r.unpacked.count(p) != 0; }), r.unknown.end());
    for (size_t i = 0; i < r.games.size(); i++) r.games[i].order = (int)i;
    std::sort(r.games.begin(), r.games.end(), [](const Game &a, const Game &b) { return lower(a.title) < lower(b.title); });
    return r;
}
std::map<std::string, std::string> g_bad;   /* id_key -> why the file cannot be read as a game (this run; guarded by g_mx) */
void apply_scan(Scan &r)
{
    g_cps_note = r.note;
    g_library_watch = r.watch;
    if (r.behind) { g_unpacked = r.unpacked; g_unknown = r.unknown; }
    std::lock_guard<std::mutex> lk(g_mx);
    for (auto &g : r.games) {
        auto it = g_idcache.find(id_key(g));
        if (it != g_idcache.end()) g.id = it->second;
        if (g.sys == Sys::Other) ag::bios::mark(g.engine, g.need);   /* (a machine whose BIOS the player has not added yet) */
        if (!neo(g)) { g.status = g.checking ? Status::Unknown : g.need.empty() ? Status::Native : Status::Missing; continue; }
        for (auto &old : g_games) if (old.key() == g.key() && old.sys == g.sys && old.need == g.need) { g.status = old.status; g.before = old.before; g.percent = old.percent; break; }   /* (until the next look) */
    }
    g_games.swap(r.games);
    mark_duplicates();
    if (const char *list = getenv("NGL_GUI_TEST_LIST"))   /* test: what was found, a game a line */
        if (FILE *f = fopen(list, "w")) {
            for (auto &g : g_games) if (counted(g)) fprintf(f, "%s\t%s\t%s\t%s\n", g.checking ? "checking" : g.sys == Sys::Other ? g.engine.c_str() : g.sys == Sys::CPS ? "cps" : "neo", g.title.c_str(), g.program.c_str(), g.path.c_str());
            for (auto &g : g_games) if (!g.need.empty()) fprintf(f, "missing\t%s\t%s\t%s\n", g.title.c_str(), g.need.c_str(), g.path.c_str());
            for (auto &p : g_unknown) fprintf(f, "unknown\t%s\n", p.c_str());
            for (auto &s : g_packed_said) fprintf(f, "said\t%s\t%s\n", s.first.c_str(), s.second.c_str());
            fprintf(f, "note\t%s\n", g_cps_note.c_str());
            fclose(f);
        }
}
/* The one queue for new games (04A.1-F): + Add games, Add folder, the start of the launcher, a changed folder or file and
   Rescan all ask here. One look runs at a time, on another thread; what is asked for meanwhile becomes one more look,
   and everybody who asked is told when that one is done. */
std::future<Scan> g_scan;                   /* a look through the folders on another thread (a folder can be very big) */
bool g_scan_again = false;
std::vector<std::function<void()>> g_scan_done;   /* what to do with the new list (poll_scan) */
void rescan_behind(std::function<void()> done)
{
    if (done) g_scan_done.push_back(std::move(done));
    if (g_scan.valid()) { g_scan_again = true; return; }
    g_scan = std::async(std::launch::async, [dirs = g_cfg.rom_dirs, files = g_cfg.rom_files, find = g_cfg.find_games]() {
        Scan r = scan_all(dirs, files, true, find);
        r.behind = true;
        return r;
    });
}
void rescan()
{
    if (g_scan.valid()) { g_scan_again = true; return; }   /* one at a time: the running one is followed by another */
    Scan r = scan_all(g_cfg.rom_dirs, g_cfg.rom_files, false, g_cfg.find_games);
    apply_scan(r);
}

/* favourite flag and play statistics of every game (after a scan and when a game has ended) */
void refresh_meta()
{
    std::vector<std::string> names;
    {
        std::lock_guard<std::mutex> lk(g_mx);
        for (auto &g : g_games) names.push_back(settings_name(g));
    }
    std::vector<ngl::PlayStats> ps;
    std::vector<bool> fav;
    for (auto &n : names) { ps.push_back(ngl::load_play_stats(n)); fav.push_back(ngl::load_game_settings(n).favourite); }
    std::lock_guard<std::mutex> lk(g_mx);
    for (size_t i = 0; i < g_games.size() && i < names.size(); i++) {
        g_games[i].favourite = fav[i];
        g_games[i].play_seconds = ps[i].seconds;
        g_games[i].last_played = ps[i].last_played;
    }
}

/* background worker: compute missing ids with --print-id */
std::atomic<bool> g_id_busy{false};
std::atomic<bool> g_id_dirty{false};
std::atomic<int> g_id_todo{0};

/* the messages of a failed check in words a player can do something with */
std::string plain_reason(const std::string &raw)
{
    auto has = [&](const char *w) { return raw.find(w) != std::string::npos; };
    if (has("not a readable ZIP")) return "The .zip file is damaged, or not a real .zip. Get the game again.";
    if (has("SMA-protected")) return "This version of the game is protected in a way the launcher cannot read. Use another version of it.";
    if (has("no S-ROM")) return "A file is missing in the .zip (the game's s1 file), or this version is protected. Use a complete copy.";
    if (has("no P-ROM") || has("no M1-ROM") || has("incomplete")) return "Files are missing in the .zip. Use a complete copy of the game.";
    if (has("without NEO-GEO header")) return "The game's program files are not right. Use another copy of the game.";
    std::string last = raw;
    while (!last.empty() && isspace((unsigned char)last.back())) last.pop_back();
    if (size_t nl = last.rfind('\n'); nl != std::string::npos) last = last.substr(nl + 1);
    return "The file could not be read as a game" + (last.empty() ? std::string(".") : ": " + last.substr(0, 120));
}

std::string run_print_id(const Game &g, std::string *why)
{
    const auto &path = g.path;
    const char *argv[] = { g_exe.c_str(), path.c_str(), "--print-id", g.board_arg(), nullptr };
    char *c = plat_capture(argv);
    if (!c) { launcher_log("id of %s: could not start %s (%s)", path.c_str(), g_exe.c_str(), plat_spawn_error()); return ""; }
    std::string out = c, raw = c;
    free(c);
    while (!out.empty() && isspace((unsigned char)out.back())) out.pop_back();
    size_t nl = out.rfind('\n');                 /* the id is the last line (logs may precede it) */
    if (nl != std::string::npos) out = out.substr(nl + 1);
    if (out.empty() || out.find_first_not_of("0123456789abcdef") != std::string::npos) {
        launcher_log("id of %s: unexpected output \"%s\"", path.c_str(), raw.substr(0, 300).c_str());
        *why = plain_reason(raw);
        return "";
    }
    return out;
}

/* finds the ids of all games without one (neogeo-launcher <game> --print-id, four at a time). Asked again while
   it runs (a ROM folder was added meanwhile), it takes the new games afterwards instead of dropping the call. */
std::atomic<bool> g_id_again{false};
void start_id_worker()
{
    if (g_id_busy.exchange(true)) { g_id_again = true; return; }
    std::thread([]() {
        do {
            g_id_again = false;
            std::vector<Game> todo;
            {
                std::lock_guard<std::mutex> lk(g_mx);
                for (auto &g : g_games) if (neo(g) && g.id.empty() && !g_bad.count(id_key(g))) todo.push_back(g);
            }
            g_id_todo = (int)todo.size();
            std::mutex qm;
            size_t next = 0;
            auto work = [&]() {
                for (;;) {
                    size_t i;
                    { std::lock_guard<std::mutex> lk(qm); if (next >= todo.size()) return; i = next++; }
                    std::string why, id = run_print_id(todo[i], &why);
                    std::string key = id_key(todo[i]);
                    std::lock_guard<std::mutex> lk(g_mx);
                    if (!id.empty()) {
                        g_idcache[key] = id;
                        g_id_dirty = true;
                        for (auto &g : g_games) if (id_key(g) == key) g.id = id;
                    } else if (!why.empty()) g_bad[key] = why;
                    g_id_todo--;
                }
            };
            std::thread t[4] = { std::thread(work), std::thread(work), std::thread(work), std::thread(work) };
            for (auto &x : t) x.join();
            { std::lock_guard<std::mutex> lk(g_mx); save_idcache(); }
        } while (g_id_again.exchange(false));
        g_id_busy = false;
        if (g_id_again.exchange(false)) start_id_worker();   /* asked in the moment between the two lines above */
    }).detach();
}

std::string game_cache(const Game &g) { return ag::paths::recomp() + "/" + g.id; }

/* <game cache>/.running marks a translation in progress: created by whoever starts it, the translator writes
   its process id into it. A lock whose process is gone (computer switched off, crash, logout) is stale and
   removed - otherwise the game would stay at "translating" and no other translation would ever start. */
plat_proc *g_job = nullptr;          /* the running translation */
std::string g_job_path, g_job_lock;
bool lock_active(const std::string &dir)
{
    std::string p = dir + "/.running";
    FILE *f = fopen(p.c_str(), "r");
    if (!f) return false;
    long pid = 0;
    if (fscanf(f, "%ld", &pid) != 1) pid = 0;
    fclose(f);
    if (pid > 0 && plat_pid_alive(pid)) return true;
    if (g_job && p == g_job_lock) return true;                 /* our own job, before its id is written */
    struct stat st;
    if (pid <= 0 && stat(p.c_str(), &st) == 0 && time(nullptr) - st.st_mtime < 180) return true;   /* starting */
    remove(p.c_str());
    return false;
}

/* a translation that ended without a game library: the last line of its log says why (empty: none failed) */
std::string translation_error(const std::string &dir)
{
    if (FILE *e = fopen((dir + "/game.so.load_error").c_str(), "r")) {   /* written by the game (main.c) */
        char line[256] = "";
        if (!fgets(line, sizeof line, e)) line[0] = 0;
        fclose(e);
        line[strcspn(line, "\r\n")] = 0;
        return line[0] ? line : "cannot load the game library";
    }
    FILE *f = fopen((dir + "/recomp.log").c_str(), "rb");
    if (!f) return "";
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, n > 4096 ? n - 4096 : 0, SEEK_SET);
    std::string tail(4096, 0);
    tail.resize(fread(&tail[0], 1, tail.size(), f));
    fclose(f);
    while (!tail.empty() && isspace((unsigned char)tail.back())) tail.pop_back();
    size_t nl = tail.rfind('\n');
    std::string last = nl == std::string::npos ? tail : tail.substr(nl + 1);
    if (last.rfind("Done:", 0) == 0)   /* translated, but the library is gone */
        return exists(dir + "/game.so") ? "" : "game library missing - removed by a virus scanner?";
    return last.empty() ? "unknown error, see recomp.log" : last;
}

/* ---------- translation queue --------------------------------------------- */
std::deque<std::string> g_queue;   /* paths */
extern plat_proc *g_game;

/* Older libraries remain on disk until the translator atomically replaces them. */
static std::string play_after_translation;
static std::function<void()> g_when_ready;   /* ArcadeRecomp: what to do then instead of playing alone (host or join a match) */
static void forget_waiting() { play_after_translation.clear(); g_when_ready = nullptr; }
static std::set<std::string> g_outdated_queued;   /* paths queued for a rebuild of an outdated library */
static std::set<std::string> g_behind;            /* paths that the launcher queued by itself: they wait while a game runs, and for a game that is to be played */
static std::set<std::string> g_stopped;           /* paths that the player does not want to get ready; in a file, one a line */
static void keep_stopped()
{
    const std::string file = ag::paths::stopped_list();
    if (g_stopped.empty()) { remove(file.c_str()); return; }
    mkdirs(cache_dir());
    FILE *f = fopen((file + ".tmp").c_str(), "w");
    if (!f) return;
    for (auto &p : g_stopped) fprintf(f, "%s\n", p.c_str());
    fclose(f);
    plat_rename((file + ".tmp").c_str(), file.c_str());
}
static void load_stopped()
{
    FILE *f = fopen(ag::paths::stopped_list().c_str(), "r");
    if (!f) return;
    char line[4096];
    while (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; if (line[0]) g_stopped.insert(line); }
    fclose(f);
}

bool any_running_lock()
{
    std::lock_guard<std::mutex> lk(g_mx);
    for (auto &g : g_games) if (!g.id.empty() && lock_active(game_cache(g))) return true;
    return false;
}

std::atomic<bool> g_tools_missing{false};   /* ArcadeRecomp: what prepares Neo Geo games is not (all) beside the launcher */
std::string g_tool_named;                   /* ... the first of it that is not there */
void check_tools()
{
    g_tool_named.clear();
#ifdef _WIN32
    char buf[2][1100];
    const char *argv[8];
    const std::string root = plat_exe_dir();
    if (!ngl_translator_argv("", false, nullptr, buf, argv)) g_tool_named = "tools/recomp_ngcd.py";
    else if (strstr(buf[1], "/../../")) { g_tools_missing = false; return; }   /* started from a build folder */
    else for (const char *f : { "tools/recomp_z80.py", "m68krecomp.exe", "python/python.exe", "tcc/tcc.exe", "tcc/libtcc.dll", "src/recomp_rt.h",
                                "src/z80_game.h", "src/rt/ngl_host.h", "third_party/neogeorecomp/include/neogeorecomp/cpu.h" })
        if (g_tool_named.empty() && !exists(root + "/" + f)) g_tool_named = f;
#endif
    g_tools_missing = !g_tool_named.empty();
}
long mem_total_gb() { return (long)(plat_mem_total() >> 30); }

void start_job(const Game &g)
{
    std::string dir = game_cache(g);
    mkdirs(dir);
    char buf[2][1100];
    const char *targv[8];
    if (!ngl_translator_argv(g.path.c_str(), false, g.board_arg(), buf, targv)) {
        launcher_log("translation of %s: translator script not found next to %s", g.path.c_str(), g_exe.c_str());
        g_tools_missing = true;   /* ArcadeRecomp: said on the home screen (the launcher was copied without its folders) */
        return;
    }
    g_job_lock = dir + "/.running";
    remove((dir + "/progress.txt").c_str());
    FILE *lf = fopen(g_job_lock.c_str(), "w");
    if (lf) fclose(lf);
    std::string logp = dir + "/recomp.log";
    long limit = std::max(4L, mem_total_gb() * 3 / 4);
    std::string limit_s = "MemoryMax=" + std::to_string(limit) + "G";
    char memgb[32];
    snprintf(memgb, sizeof memgb, "%.1f", limit * 0.85);
    plat_setenv("NGL_MEM_GB", memgb);          /* inherited: the translator sizes its parallel compiles */
    std::vector<const char *> argv;
#ifndef _WIN32
    /* under a memory limit if systemd is there (generated C files need a lot of memory for gcc) */
    if (system("command -v systemd-run >/dev/null 2>&1") == 0)
        for (const char *a : { "systemd-run", "--user", "--scope", "--quiet", "-p" }) argv.push_back(a);
    if (!argv.empty()) argv.push_back(limit_s.c_str());
#endif
    for (int i = 0; targv[i]; i++) argv.push_back(targv[i]);
    argv.push_back(nullptr);
    /* own session / job: survives the library, and "Cancel" stops the translator with everything it started */
    g_job = plat_spawn(argv.data(), logp.c_str(), PLAT_DETACH | PLAT_NO_WINDOW | PLAT_QUIET);
    if (!g_job) {
        launcher_log("translation of %s: could not start %s (%s)", g.path.c_str(), argv[0], plat_spawn_error());
        remove(g_job_lock.c_str());
        return;
    }
    launcher_log("translation of %s started (log: %s)", g.path.c_str(), logp.c_str());
    g_job_path = g.key();
}

/* A part of the launcher that a game needs and that still lies packed (ag_parts.h) is opened behind the window. Then the game
   starts by itself: the one that was chosen last */
struct Opening { std::future<std::string> work; std::function<void()> then; };
Opening g_opening;
std::string part_of(const Game &g)
{
#ifdef AG_CPS_PILOT
    if (const auto *t = g.standalone ? ag::pilot::find(g.set) : nullptr) return ag::pilot::module(*t);
#endif
    return g.sys == Sys::Other ? ag::engines::part(g.engine) : "";
}
void poll_opening();

void poll_jobs()
{
    poll_opening();
    if (g_job && plat_poll(g_job, nullptr)) {
        remove(g_job_lock.c_str());
        /* what only the preparation needed (for a big game 150 MB): the player's disk gets it back */
        if (const std::string d = g_job_lock.substr(0, g_job_lock.rfind('/')); exists(d + "/game.so")) {
            std::error_code e;
            std::filesystem::remove_all(std::filesystem::u8path(d + "/gen"), e);
        } else if (g_stopped.count(g_job_path)) remove((d + "/recomp.log").c_str());   /* (stopped by the player: that is no failure) */
        plat_free(g_job);
        g_job = nullptr;
        g_job_path.clear();
    }
    if (g_job || g_queue.empty() || any_running_lock()) return;
    std::string p = g_queue.front();
    if ((g_game || !play_after_translation.empty()) && (g_outdated_queued.count(p) || g_behind.count(p))) return;   /* what nobody waits for waits while a game runs or is about to */
    std::lock_guard<std::mutex> lk(g_mx);
    for (auto &g : g_games)
        if (g.key() == p) {
            if (g.id.empty() && g_bad.count(id_key(g))) { g_queue.pop_front(); return; }   /* it never gets one */
            if (g.id.empty()) return;          /* wait for the id */
            g_queue.pop_front();
            std::string d = game_cache(g);
            if (!exists(d + "/game.so") || exists(d + "/game.so.load_error") || !ngl_library_fresh(d.c_str()))
                start_job(g);
            return;
        }
    g_queue.pop_front();                       /* game vanished from the library */
}

void cancel_job()
{
    if (play_after_translation == g_job_path) forget_waiting();
    if (g_job) plat_stop(g_job);
}

void enqueue(const std::string &path)
{
    g_behind.erase(path);
    if (g_stopped.erase(path)) keep_stopped();
    if (path == g_job_path) return;
    { std::lock_guard<std::mutex> lk(g_mx); for (auto &g : g_games) if (g.key() == path && !neo(g)) return; }
    if (std::find(g_queue.begin(), g_queue.end(), path) == g_queue.end()) g_queue.push_back(path);
}

Game game_copy(const std::string &path);
/* ---- Neo Geo games get ready by themselves, however they came into the list. Until then a game stands over the list, with how
   far it is, and it comes into the list when Play works at once. One that the player stopped stays so until it is asked for */
static std::set<std::string> g_tried;             /* paths queued by prepare_by_itself in this run: each one only once */
static bool g_disk_low = false;
bool coming(const Game &g)
{
#ifdef NGL_AOT_ONLY_68K
    if (!neo(g) || !counted(g) || g.before) return false;
    if (g.status == Status::Queued || g.status == Status::Translating) return true;
    if (g.status == Status::Unknown) return g.id.empty();
    return g.status == Status::Untranslated && !g_disk_low && !g_tools_missing && !g_stopped.count(g.key()) && !g_tried.count(g.key());
#else
    (void)g;
    return false;
#endif
}
/* it waits for the player: a file is missing, it cannot be read, it could not be made ready, or it was stopped */
bool needs_player(const Game &g)
{
    if (g.dup) return false;
    if (!g.need.empty() || g.status == Status::Bad || g.status == Status::Failed) return true;
#ifdef NGL_AOT_ONLY_68K
    return g.status == Status::Untranslated && !coming(g);
#else
    return false;
#endif
}
void prepare_by_itself()
{
#ifdef NGL_AOT_ONLY_68K
    if (g_scan.valid() || g_id_todo > 0 || g_tools_missing || g_queue.size() >= 25) return;
    std::lock_guard<std::mutex> lk(g_mx);
    std::vector<Game *> soon;
    for (auto &g : g_games)
        if (neo(g) && counted(g) && g.status == Status::Untranslated && !g_stopped.count(g.key()) && !g_tried.count(g.key())) soon.push_back(&g);
    if (soon.empty()) return;
    /* about 50 MB each: a disk that is nearly full is left alone, but for a few games there is room */
    std::error_code e;
    const auto disk = std::filesystem::space(std::filesystem::u8path(plat_exe_dir()), e);
    g_disk_low = !e && disk.available < (soon.size() > 3 ? 5ull : 1ull) << 30;
    if (g_disk_low) return;
    if (soon.size() > 25) soon.resize(25);        /* (in portions: the disk is looked at again before the next ones) */
    for (Game *g : soon) {
        const std::string key = g->key();
        g_tried.insert(key);
        g_behind.insert(key);
        if (std::find(g_queue.begin(), g_queue.end(), key) == g_queue.end()) g_queue.push_back(key);
        g->status = Status::Queued;
    }
#endif
}
/* "Cancel" of a game that gets ready */
void stop_ready(const std::string &key)
{
    if (play_after_translation == key) forget_waiting();
    g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), key), g_queue.end());
    g_stopped.insert(key);
    keep_stopped();
    if (key == g_job_path) cancel_job();
}
/* the games that get ready just now: the one at work, then in the order of the queue */
std::vector<Game> coming_games()
{
    std::vector<std::pair<int, Game>> v;
    std::lock_guard<std::mutex> lk(g_mx);
    for (auto &g : g_games) if (coming(g)) {
        const int at = g.status == Status::Translating ? -1 : (int)(std::find(g_queue.begin(), g_queue.end(), g.key()) - g_queue.begin());
        v.push_back({ g.status == Status::Queued || at < 0 ? at : 100000, g });
    }
    std::stable_sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<Game> games;
    for (auto &i : v) games.push_back(std::move(i.second));
    return games;
}
static int percent_of(const std::string &dir)
{
    int n = -1;
    if (FILE *f = fopen((dir + "/progress.txt").c_str(), "r")) { if (fscanf(f, "%d", &n) != 1) n = -1; fclose(f); }
    return n < 0 || n > 100 ? -1 : n;
}
static std::string how_far(const Game &g) { return g.status != Status::Translating ? "Next to get ready" : "Getting ready" + (g.percent < 0 ? std::string() : "  " + std::to_string(g.percent) + " %"); }

/* the same game in several files (cartridge set in two folders, a CD as CHD and CUE): one entry, the copy
   found first; the others are hidden. CDs are compared once their id is known. Called with g_mx held. */
void mark_duplicates()
{
    std::map<std::string, int> first;   /* key -> lowest scan order */
    /* ZIPs by set name (clones may share a P-ROM), .neo files and CDs by id once it is known */
    auto key = [](const Game &g) { return g.sys == Sys::Other ? g.engine + ":" + g.set : g.sys == Sys::AES && !g.set.empty() ? "set:" + lower(g.set) : g.id.empty() ? "" : (g.sys == Sys::CD ? "cd:" : "neo:") + g.id; };
    auto order = [](const Game &g) { return g.order + (g.id.empty() && g_bad.count(id_key(g)) ? 1000000 : 0); };   /* (a copy that can be read wins) */
    for (auto &g : g_games) {
        std::string k = key(g);
        if (k.empty()) continue;
        auto it = first.find(k);
        if (it == first.end() || order(g) < it->second) first[k] = order(g);
    }
    for (auto &g : g_games) { std::string k = key(g); g.dup = !k.empty() && first[k] != order(g); }
}

void refresh_status()
{
    std::vector<std::string> outdated;
    {
    std::lock_guard<std::mutex> lk(g_mx);
    mark_duplicates();
    for (auto &g : g_games) {
        if (!neo(g)) { g.status = g.checking ? Status::Unknown : g.need.empty() ? Status::Native : Status::Missing; continue; }   /* its program holds the game's code */
        if (g.id.empty()) {
            auto bad = g_bad.find(id_key(g));
            if (bad != g_bad.end()) { g.status = Status::Bad; g.why = bad->second; }
            else g.status = std::find(g_queue.begin(), g_queue.end(), g.key()) != g_queue.end() ? Status::Queued : Status::Unknown;
            continue;
        }
        std::string d = game_cache(g);
        g.before = exists(d + "/game.so");
        g.percent = -1;
        if (g.key() == g_job_path || lock_active(d)) { g.status = Status::Translating; g.percent = percent_of(d); }
        else if (std::find(g_queue.begin(), g_queue.end(), g.key()) != g_queue.end()) g.status = Status::Queued;
        else if (exists(d + "/game.so") && !exists(d + "/game.so.load_error")) {
            if (ngl_library_fresh(d.c_str())) g.status = Status::Native;
            else if (!g_cfg.auto_retranslate || g_stopped.count(g.key())) g.status = Status::Outdated;   /* rebuilt only when asked */
            else if (!g.dup && !g_outdated_queued.count(g.key())) {
                outdated.push_back(g.key());
                g.status = Status::Queued;
            } else g.status = translation_error(d).empty() ? Status::Outdated : Status::Failed;
        }
        else if (!translation_error(d).empty()) g.status = Status::Failed;
        else g.status = Status::Untranslated;
    }
    }
    for (auto &p : outdated) {
        g_outdated_queued.insert(p);
        enqueue(p);
        launcher_log("library of %s is from an older translator - rebuilding in the background", p.c_str());
    }
}

/* ---------- per-game settings (settings.h) ---------------------------------- */
using ngl::GameSettings;
GameSettings load_game_settings(const Game &g) { return ngl::load_game_settings(settings_name(g)); }
void save_game_settings(const Game &g, const GameSettings &gs) { ngl::save_game_settings(settings_name(g), g.title, gs); }

/* the game's soft DIP list, from neogeo-launcher <game> --print-dips (read from the user's ROM) */
struct DipOpt { int index, def; std::string label; std::vector<std::string> choices; };
struct DipCount { int index, def; std::string label; };
struct DipInfo { bool loaded = false; std::string name; std::vector<DipOpt> opts; std::vector<DipCount> counts; };

DipInfo read_dips(const Game &g, int region)
{
    DipInfo di;
    static const char *rn[] = { "jp", "us", "eu" };
    const char *argv[] = { g_exe.c_str(), g.path.c_str(), "--print-dips", "--region", rn[region], g.board_arg(), nullptr };
    char *out = plat_capture(argv);
    if (!out) return di;
    char *save = nullptr;
    for (char *line = strtok_r(out, "\n", &save); line; line = strtok_r(nullptr, "\n", &save)) {
        line[strcspn(line, "\r")] = 0;
        if (!strncmp(line, "NAME ", 5)) di.name = line + 5;
        else if (!strncmp(line, "COUNT ", 6)) {
            DipCount c; int n = 0;
            if (sscanf(line + 6, "%d %d %n", &c.index, &c.def, &n) >= 2) { c.label = line + 6 + n; di.counts.push_back(c); }
        } else if (!strncmp(line, "OPT ", 4)) {
            DipOpt o; int nch, n = 0;
            if (sscanf(line + 4, "%d %d %d %n", &o.index, &o.def, &nch, &n) < 3) continue;
            std::string rest = line + 4 + n;
            size_t a = 0, b;
            std::vector<std::string> parts;
            while ((b = rest.find('|', a)) != std::string::npos) { parts.push_back(rest.substr(a, b - a)); a = b + 1; }
            parts.push_back(rest.substr(a));
            o.label = parts[0];
            o.choices.assign(parts.begin() + 1, parts.end());
            /* "NEXT PAGE" entries are page separators of the BIOS menu, not settings */
            if (o.label.find("NEXT PAGE") != std::string::npos || o.choices.size() < 2) continue;
            di.opts.push_back(o);
        }
    }
    free(out);
    di.loaded = true;
    return di;
}

/* the list of a look through the folders is there: put in place (launcher's thread) */
bool poll_scan()
{
    if (!g_scan.valid() || g_scan.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    Scan r = g_scan.get();
    apply_scan(r);
    refresh_meta();
    start_id_worker();
    refresh_status();
    if (g_scan_again) { g_scan_again = false; rescan_behind(nullptr); return true; }   /* asked for again meanwhile: the callers wait for that one */
    auto done = std::move(g_scan_done);
    g_scan_done.clear();
    for (auto &f : done) f();
    return true;
}

/* ---------- playing -------------------------------------------------------- */
plat_proc *g_game = nullptr;
bool g_game_watched = false;       /* its program cannot be ended with a controller: the launcher sees to it (ngl_devices_leaving) */
std::string g_game_title;          /* another program plays it: what its window is called ("": our own players see to that themselves) */
std::string g_played_key;          /* the running (or last) game */
bool g_played_standalone = false;   /* the running (or last) game is a ZIP-only one */
// External CPS programs do not run the launcher's built-in play timer.
struct CpsSession {
    std::string name;
    long long started = 0;
    std::chrono::steady_clock::time_point tick;
    void finish(int code) {
        if (name.empty()) return;
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - tick).count();
        if ((code == 0 || code == 10) && elapsed > 0) {
            auto stats = ngl::load_play_stats(name);
            if (stats.last_played < started) {
                stats.last_played = started;
                stats.seconds += elapsed;
                ngl::save_play_stats(name, stats);
            }
        }
        name.clear();
    }
} cps_session;

SDL_Window *g_win = nullptr;   /* the library window */
#ifdef _WIN32
bool g_library_hidden = false;   /* hidden once for the running game; the game shows it again when it ends */
#endif
std::string last_picture_file(const Game &g);
/* was the game kept where it was when it was closed? (Continue) A CPS program of the player's own keeps nothing */
bool has_progress(const Game &g)
{
    if (g.sys == Sys::Other) return ag::engines::kept(g.engine, g.set);
    if (g.sys == Sys::CPS) return g.standalone && exists(ag::paths::cps_settings() + "/" + g.set + "/auto.bin");
    return !g.id.empty() && exists(ag::paths::states() + "/" + g.id + "/slot0.state");
}
/* a game played from its ZIP hosts and joins only when its online play was tested (scripts/pilot_titles.txt) */
bool offline_only(const Game &g)
{
    if (g.sys == Sys::Other) {   /* (ag_online.cpp; a game that showed there that it cannot be: why is on its own page) */
        std::string why;
        return !cart(g) || (ag::engines::match_tested(g.engine, g.set, why) && !why.empty());
    }
    if (!g.standalone) return false;
#ifdef AG_CPS_PILOT
    if (const auto *t = ag::pilot::find(g.set)) {   /* (one not tested here is tried by itself before its first match) */
        static std::map<std::string, std::pair<Uint32, bool>> asked;   /* (asked for every game of a list) */
        if (t->online) return false;
        auto &a = asked[g.path];
        std::string why;
        if (!a.first || SDL_GetTicks() - a.first > 2000) a = { SDL_GetTicks() | 1, ag::pilot::tried(*t, g.path, why) && !why.empty() };
        return a.second;
    }
#endif
    return true;
}
/* the file with a CPS game's code: its program, or its part of this launcher */
std::string cps_code(const Game &g)
{
    if (!g.standalone) return g.program;
#ifdef AG_CPS_PILOT
    if (const auto *t = ag::pilot::find(g.set)) return ag::pilot::module(*t);
#endif
    return "";
}
void pictures_look_again();
void online_options_page();
void online_name_page();
void online_people_page();
std::string online_name();
std::vector<std::string> online_people();
void online_door_args(std::vector<std::string> &extra, bool listed=false);
void online_cps_room(std::vector<std::string> &extra, bool rules, int lobby);
void online_cps_alone();
void launch(const Game &g, bool interpreter, const std::vector<std::string> &extra)
{
    if (ag::discovery::checked(g.path).empty() ||
        (g.sys == Sys::CPS && !g.standalone && ag::discovery::checked(g.program).empty())) {
        launcher_log("Game path unavailable or excluded; rescan the library.");
        return;
    }
    if (neo(g)) {   /* the game writes its last screen there when it ends: its picture on the home screen */
        mkdirs(ag::paths::pictures());
        plat_setenv("ARCADE_LAST_PICTURE", last_picture_file(g).c_str());
    }
    if (!neo(g)) ngl::tell_game(g_cfg.devices);   /* (who plays with which controller and keyboard) */
    plat_setenv("AG_LOOK", g_cfg.smooth == 2 && !g_cfg.shader_on ? "lines" : "");   /* (LOOK OF THE GAMES, for the consoles: ag_core.cpp) */
    std::vector<std::string> args = { g_exe, g.path, "--scale", std::to_string(g_cfg.scale) };
    std::string log;
    name_launcher_screen(g_win);
    if (g.sys == Sys::CPS) {
        /* Preserve the same settings location for both launch paths. */
        const std::string keep = ag::paths::cps_settings() + "/" + g.set;
        mkdirs(keep);
        /* SHAPE and SIDES OF THE SCREEN are for these games too (cps2recomp/runtime/game.cpp). Sides only where there are some: a 4:3 window has none */
        plat_setenv("AG_GAME_TITLE", g.title.c_str());
        plat_setenv("AG_CPS_LINES", g_cfg.smooth == 2 && !g_cfg.shader_on ? "1" : "0");
        plat_setenv("AG_CPS_WIDE", g_cfg.aspect == ngl::ASPECT_MORE ? "1" : "0");
        plat_setenv("AG_CPS_WALLS", g_cfg.wide_limits ? "0" : "1");      /* (a game's own AG Menu can say otherwise for that game) */
        plat_setenv("AG_CPS_BARS", g_cfg.wide_hud ? "" : "middle");      /* ("": at the edges in the games where somebody looked at it: cps2recomp/runtime/wide_text.h) */
        plat_setenv("AG_CPS_SIDES", g_cfg.sides && (g_cfg.aspect >= ngl::ASPECT_WIDE || g_cfg.game_fullscreen) ? "1" : "0");
        if (g.standalone) {
            if (!extra.empty() && extra != std::vector<std::string>{ "--continue" } && offline_only(g)) return;   // (its worker checks every word again)
            args = { g_exe, "--ag-cps", "play", g.set, g.path };
            if (extra.empty() && g_cfg.auto_load_state && has_progress(g)) args.push_back("--continue");
            if (extra.empty() || extra == std::vector<std::string>{ "--continue" }) online_cps_alone();
        } else args = { g.program, "--rom", g.path, "--eeprom", keep + "/eeprom.bin", "--settings", keep + "/settings.ini" };
        log = keep + "/game.log";
    }
    if (g.sys == Sys::Other) {
        const bool go_on = g_cfg.auto_load_state || std::find(extra.begin(), extra.end(), "--continue") != extra.end();
        const bool match = std::find_if(extra.begin(), extra.end(), [](const std::string &w) { return w == "--host" || w == "--join"; }) != extra.end();
        if (extra == std::vector<std::string>{ "--online-window" }) args = ag::engines::own_online(g.engine, g.set, g.path, g_cfg.net_name);
        else if (match) {
            args = { g_exe, "--ag-online", g.engine, g.set, g.path };
            args.insert(args.end(), extra.begin(), extra.end());
            if (g_cfg.game_fullscreen) args.push_back("--fullscreen");
        } else args = ag::engines::command(g.engine, g.set, g.path, g_cfg.game_fullscreen, go_on);
        if (args.empty()) return;
        log = match ? ag::paths::online_log() : ag::engines::start_log(g.engine);
        plat_setenv("AG_GAME_TITLE", g.title.c_str());
        plat_setenv("AG_PLAYER_NAME", g_cfg.net_name.c_str());   /* (a PSP has its owner's name) */
    } else if (g_cfg.game_fullscreen) args.push_back("--fullscreen");
    if (neo(g)) {
#ifdef NGL_AOT_ONLY_68K
    args.push_back("--no-auto-recomp");  // the library owns the queue
#else
    if (interpreter) args.push_back("--interpreter");
#endif
    if (const char *board = g.board_arg()) args.push_back(board);
    }
    if (g.sys != Sys::Other) for (auto &x : extra) args.push_back(x);
    if (const char *more = getenv("NGL_GUI_TEST_GAME_ARGS")) {   /* test: more arguments for the game, spaces between */
        std::string word;
        for (const char *c = more;; c++) {
            if (*c && *c != ' ') { word += *c; continue; }
            if (!word.empty()) args.push_back(word);
            word.clear();
            if (!*c) break;
        }
    }
    /* a match: what the game says about the connection is kept (the last match's), to find out why one lagged or ended */
    if (neo(g))
        for (auto &x : extra) if (x == "--host" || x == "--join") log = ag::paths::online_log();
    if (const char *test_log = getenv("NGL_GUI_TEST_GAME_LOG")) log = test_log;   /* test: what the game prints */
    std::vector<const char *> av;
    for (auto &a : args) av.push_back(a.c_str());
    av.push_back(nullptr);
#ifdef _WIN32
    SDL_SysWMinfo wm;
    SDL_VERSION(&wm.version);
    if (g_win && SDL_GetWindowWMInfo(g_win, &wm)) plat_note_library_window(wm.info.win.window);
    g_library_hidden = false;
#endif
    std::vector<std::string> own;   /* a profile of its own, for a program that would write into the player's */
    if (g.sys == Sys::Other) own = ag::engines::environment(g.engine);
    std::vector<const char *> ev;
    for (auto &w : own) ev.push_back(w.c_str());
    ev.push_back(nullptr);
    if (!own.empty()) plat_spawn_env(ev.data());
    g_game_watched = g.sys == Sys::Other && ag::engines::reads_controllers(g.engine);
    g_game_title = g.sys == Sys::Other ? "Arcade Games - " + g.title : "";
    ngl_devices_lend(g_game_watched ? NGL_PADS_WATCHED : NGL_PADS_LENT);
    g_game = plat_spawn(av.data(), log.empty() ? nullptr : log.c_str(), PLAT_GAME_WINDOW | (neo(g) ? 0 : PLAT_NO_WINDOW));
    if (g_game && !neo(g))
        cps_session = {settings_name(g), (long long)std::time(nullptr), std::chrono::steady_clock::now()};
    g_played_key = g.key();
    g_played_standalone = g_game && g.standalone;
    if (!g_game) {
        ngl_devices_lend(NGL_PADS_OURS);
        launcher_log("play %s: %s", g.path.c_str(), plat_spawn_error());
    }
}

/* ---------- UI (neoui.h): gamepad/keyboard only, Neo Geo look ---------------------------------------
 *   The arrow keys, the D-pad and the left stick reach everything (ag_focus.h). In the library: A play, Y game options, X search,
 *   LB/RB (Page Up/Down on a keyboard: the letters) the systems, right stick the letters. LB/RB are the tabs of every page,
 *   Start is the side menu from every page (B too, from the games); on a keyboard Esc opens More.
 *   What a controller's buttons do is only shown while one is used (pads_shown), and the side menu slides away then (Panel). */
using neoui::Row;
using neoui::Page;
using neoui::upper;
namespace focus = ag::focus;   /* what a controller and the arrow keys reach on a page (ag_focus.h) */
neoui::Menu ui;
bool g_quit = false;

void apply_library_fullscreen()
{
    if (const char *message = set_window_fullscreen(g_win, g_cfg.fullscreen, g_cfg.exclusive_fullscreen))
        ui.say(message);
}

enum Filter { F_ALL, F_FAVOURITES, F_RECENT, F_NEOGEO, F_CPS, F_CD, F_AES, F_NATIVE, F_NOT_NATIVE, F_MISSING, F_CPS1, F_CPS2, F_ARCADE, F_NINTENDO, F_PS1, F_N64, F_NDS, F_PSP, F_COUNT };
int g_filter = F_ALL;
const char *filter_names[] = { "ALL GAMES", "FAVOURITES", "RECENTLY PLAYED", "NEO GEO", "CAPCOM CPS", "NEO GEO CD", "NEO GEO AES/MVS", "READY TO PLAY",
                               "STILL GETTING READY", "NOT READY", "CPS1", "CPS2", "ARCADE", "WII AND GAMECUBE", "PLAYSTATION", "NINTENDO 64", "NINTENDO DS", "PSP" };
/* after those, one for each machine of ag_machines.h: F_COUNT + its place there */
int machine_filter(const std::string &id)
{
    for (size_t i = 0; i < ag::machines::all.size(); i++) if (id == ag::machines::all[i].id) return F_COUNT + (int)i;
    return F_NINTENDO;
}
std::string filter_name(int f) { return f < F_COUNT ? filter_names[f] : ag::machines::all[(size_t)(f - F_COUNT)].name; }
/* the machine of a filter as the tabs show it */
std::string system_name(int f, bool brief = false)
{
    if (f >= F_COUNT || f == F_PS1) { const auto &m = ag::machines::all[(size_t)(f == F_PS1 ? 0 : f - F_COUNT)]; return brief ? m.brief : m.name; }
    return f == F_ARCADE ? "Arcade" : f == F_NINTENDO ? brief ? "Wii & GC" : "Wii & GameCube" : f == F_N64 ? brief ? "N64" : "Nintendo 64" : f == F_PSP ? "PSP" : brief ? "DS" : "Nintendo DS";
}

const char *status_text(Status s)
{
    switch (s) {
    case Status::Native: return "READY";
    case Status::Translating: return "GETTING READY";
    case Status::Queued: return "NEXT TO GET READY";
    case Status::Untranslated: return "NOT READY YET";
    case Status::Failed: return "COULD NOT BE MADE READY";
    case Status::Outdated: return "HAS TO GET READY AGAIN";
    case Status::Bad: return "UNSUPPORTED";
    case Status::Missing: return "INCOMPLETE";
    default: return "CHECKING";
    }
}
ImU32 status_col(Status s)
{
    switch (s) {
    case Status::Native: return neoui::COL_GREEN;
    case Status::Translating: return neoui::COL_ORANGE;
    case Status::Queued: return neoui::COL_YELLOW;
    case Status::Untranslated: return neoui::COL_WHITE;
    case Status::Failed: case Status::Bad: return neoui::COL_RED;
    case Status::Outdated: return neoui::COL_ORANGE;
    default: return neoui::COL_GREY;
    }
}

static std::string lib_query;
int favoriteSystem=F_ALL,historyDays=0;
bool mostPlayed=false;
struct PageSearch {
    std::string query;
    bool editing=false;
    bool accepts(const std::string &text) const {
        return query.empty() || upper(text).find(upper(query))!=std::string::npos;
    }
};
PageSearch settingsSearch,friendSearch,roomSearch;
std::string roomFilter;
PageSearch *active_search(){
    if(ui.pages.empty()||ui.capturing())return nullptr;
    const auto &name=ui.pages.back().title;
    return name=="FRIENDS"?&friendSearch:name=="PUBLIC LOBBY"?&roomSearch:name=="SETTINGS"?&settingsSearch:nullptr;
}
bool search_input(const SDL_Event &e){
    auto *field=active_search();
    if(!field)return false;
    if(e.type==SDL_KEYDOWN && e.key.keysym.sym==SDLK_f && (e.key.keysym.mod&KMOD_CTRL)){
        field->editing=true;SDL_StartTextInput();return true;
    }
    if(!field->editing)return false;
    auto &q=field->query;
    if(e.type==SDL_TEXTINPUT){
        if(q.size()+strlen(e.text.text)<=80)q+=e.text.text;
    }else if(e.type==SDL_KEYDOWN){
        switch(e.key.keysym.sym){
            case SDLK_ESCAPE:q.clear();field->editing=false;break;
            case SDLK_RETURN:case SDLK_KP_ENTER:case SDLK_DOWN:field->editing=false;ui.pages.back().focus={};return true;
            case SDLK_BACKSPACE:
                if(!q.empty()){
                    size_t i=q.size()-1;
                    while(i && (q[i]&0xc0)==0x80)--i;
                    q.resize(i);
                }
                break;
            default:return true;
        }
    }else return false;
    ui.pages.back().sel=-1;ui.pages.back().top=0;
    return true;
}
static bool lib_focus=false, lib_desc=false;
static int cps_family(const Game &g)
{
    if(g.sys!=Sys::CPS)return 0;
    static const std::set<std::string> first={"1941","captcomm","daimakair","dino","dinoj","ffight","ffightae","ghouls","mbombrd","punisher","punisherj","sf2","sf2ce","sf2cej","sf2cejc","sf2hf","sf2hf_csl","sf2hf_cslr","slammast"};
    return first.count(g.set)?1:2;
}
static const char *library_system(const Game &g)
{
    if(const auto *m=ag::machines::find(g.engine);m&&g.sys==Sys::Other)return m->name;
    if(g.sys==Sys::Other)return ag::engines::arcade_board(g.engine)?"Arcade":g.engine=="n64"?"Nintendo 64":g.engine=="nds"?"Nintendo DS":g.engine=="psp"?"PSP":g.maker=="GameCube"?"GameCube":g.maker=="Wii"?"Wii":"Wii & GameCube";
    return g.sys==Sys::CPS?(cps_family(g)==1?"CPS1":"CPS2"):g.sys==Sys::CD?"Neo Geo CD":"Neo Geo";
}
static int other_system(const Game &g)
{
    return g.sys!=Sys::Other?-1:ag::engines::arcade_board(g.engine)?F_ARCADE:g.engine=="ps1"?F_PS1:g.engine=="n64"?F_N64:g.engine=="nds"?F_NDS:g.engine=="psp"?F_PSP:g.engine=="dolphin"?F_NINTENDO:machine_filter(g.engine);
}
/* the filters of the other machines the player has games of, and how many. A game that still waits for something (its
   machine's BIOS, another file) counts too: the player added it, so its machine has a tab */
static std::map<int,int> other_systems()
{
    std::map<int,int> there;
    for(const auto &g:g_games)if(!g.dup&&g.sys==Sys::Other)there[other_system(g)]++;
    return there;
}
static bool in_filter(const Game &g);
bool matches(const Game &g)
{
    if (g.dup || coming(g)) return false;         /* (what gets ready stands over the list) */
    if (g_filter == F_MISSING) return needs_player(g);
    /* only what can be played. A search finds the others too, and so do the player's own lists as long as the files are there */
    if (needs_player(g) && lib_query.empty() && ((g_filter != F_FAVOURITES && g_filter != F_RECENT) || !g.need.empty())) return false;
    return in_filter(g);
}
/* how many games of this list are left out because they wait for the player */
static int waiting_here()
{
    int n = 0;
    std::lock_guard<std::mutex> lk(g_mx);
    for (auto &g : g_games) n += needs_player(g) && in_filter(g);
    return n;
}
static bool in_filter(const Game &g)
{
    if (g_filter >= F_COUNT) return other_system(g) == g_filter;
    switch (g_filter) {
    case F_CPS1: return cps_family(g)==1;
    case F_CPS2: return cps_family(g)==2;
    case F_FAVOURITES: return g.favourite && (favoriteSystem==F_ALL ||
        (favoriteSystem==F_NEOGEO && neo(g)) ||
        (favoriteSystem==F_CPS1 && cps_family(g)==1) || (favoriteSystem==F_CPS2 && cps_family(g)==2) || other_system(g)==favoriteSystem);
    case F_ARCADE: case F_NINTENDO: case F_PS1: case F_N64: case F_NDS: case F_PSP: return other_system(g)==g_filter;
    case F_RECENT: return g.last_played > 0 && (!historyDays || g.last_played >= std::time(nullptr)-historyDays*86400LL);
    case F_NEOGEO: return neo(g);
    case F_CPS: return g.sys == Sys::CPS;
    case F_CD: return g.sys == Sys::CD;
    case F_AES: return g.sys == Sys::AES;
    case F_NATIVE: return g.status == Status::Native;
    case F_NOT_NATIVE: return g.status != Status::Native;
    default: return true;
    }
}

/* What the search compares: capitals and numbers, without what a player leaves out ("fighters 97" finds "Fighters '97",
   "pokemon" finds "Pokémon") */
static std::string search_text(const std::string &s)
{
    static const char plain[] = "AAAAAAACEEEEIIIIDNOOOOO OUUUUYTSAAAAAAACEEEEIIIIDNOOOOO OUUUUYTY";   /* U+00C0 to U+00FF */
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        const unsigned char c = (unsigned char)s[i];
        if (c == 0xc3 && i + 1 < s.size()) out += plain[(unsigned char)s[++i] & 63];
        else if (c >= 0x80) out += (char)c;
        else if (isalnum(c)) out += (char)toupper(c);
        else if (c != '\'') out += ' ';
    }
    return out;
}
std::vector<int> visible_games()
{
    std::vector<int> v;
    std::lock_guard<std::mutex> lk(g_mx);
    std::vector<std::string> words;   /* each one must be in the title or the set's name, in any order */
    std::istringstream typed(search_text(lib_query));
    for (std::string w; typed >> w;) words.push_back(w);
    auto found = [&](const Game &g) {
        const std::string in = words.empty() ? "" : search_text(g.title + " " + g.set);
        return std::all_of(words.begin(), words.end(), [&](const std::string &w) { return in.find(w) != in.npos; });
    };
    for(int i=0;i<(int)g_games.size();++i){
        const auto &g=g_games[i];
        if(matches(g)&&found(g)) v.push_back(i);
    }
    if(g_filter!=F_RECENT)std::stable_sort(v.begin(),v.end(),[](int a,int b){
        if(needs_player(g_games[a])!=needs_player(g_games[b]))return needs_player(g_games[b]);   /* (what can be played comes first) */
        auto left=neoui::upper(g_games[a].title), right=neoui::upper(g_games[b].title);
        return lib_desc?left>right:left<right;
    });
    if (g_filter == F_RECENT)   /* newest start first */
        std::stable_sort(v.begin(), v.end(), [](int a, int b) { return g_games[(size_t)a].last_played > g_games[(size_t)b].last_played; });
    return v;
}
Game game_copy(const std::string &path)
{
    std::lock_guard<std::mutex> lk(g_mx);
    for (auto &g : g_games) if (g.key() == path) return g;
    return Game();
}
std::string selected_path()
{
    if (ui.pages.empty()) return "";
    std::vector<int> v = visible_games();
    int s = ui.pages.front().sel;
    if (s < 0 || s >= (int)v.size()) return "";
    std::lock_guard<std::mutex> lk(g_mx);
    return g_games[(size_t)v[(size_t)s]].key();
}

void play(const std::string &path, bool interpreter, const std::vector<std::string> &extra = {});
/* what a game may still need before it can start, whether it is played alone or in a match; `then` goes on by itself after it */
bool looked_at(const Game &g, const std::string &say, std::function<void(const std::string &key)> then);
static bool opened_first(const Game &g, std::function<void()> then);
void online_host_page(const std::string &path);
void online_join_page();
void online_host(const std::string &path);
void online_join();
void online_pick_host_page();
void choose_missing(const Game &g);
void library_view_rows(std::vector<Row> &rows);
void ready_page();
enum class Lack { none, incomplete, unsupported, runtime };
Lack lack_of(const Game &g);
std::string lack_text(const Game &g), status_words(const Game &g);
void look_again();
void add_files_dialog();
void guides_page(const std::string &at = "");
void open_tab(int t);
void offer_engine(const std::string &id, const std::vector<std::string> &files, const std::string &play_key);
void add_paths(const std::vector<std::string> &paths);
bool get_ready(const Game &g, std::function<void()> then, const std::string &say);
std::string fit_title(const std::string &path) { return game_copy(path).title; }

void pop_to(size_t depth) { while (ui.pages.size() > depth) ui.pages.pop_back(); }

/* ---- files or a folder, chosen by the player ----
   With Windows' own window; or, while a controller is used, which cannot work that window, on pages of the launcher */
void *window_handle();
enum { PICK_GAMES, PICK_SET, PICK_PROGRAM, PICK_PICTURE, PICK_GAMES_FOLDER, PICK_FOLDER };   /* the first four: file_endings() */
struct Choosing {
    std::string title;
    int what;
    size_t depth;                              /* the pages that were open before: it closes down to them */
    std::function<void(const std::vector<std::string> &)> then;
};
static std::string g_chose_in;                 /* the folder something was chosen in last */
static std::string size_text(long long bytes)
{
    char b[32];
    if (bytes < 1000000) snprintf(b, sizeof b, "%lld KB", std::max(1LL, bytes / 1000));
    else snprintf(b, sizeof b, bytes < 10000000 ? "%.1f MB" : "%.0f MB", bytes / 1e6);
    return b;
}
static void choose_here(const std::shared_ptr<Choosing> &c, const std::string &dir)
{
    namespace fs = std::filesystem;
    struct Here { std::vector<std::string> folders; std::vector<std::pair<std::string, long long>> files; };
    auto here = std::make_shared<Here>();
    const auto &endings = arcade::file_endings(c->what == PICK_GAMES_FOLDER ? PICK_GAMES : c->what);
    std::error_code error;
    for (fs::directory_iterator it(fs::u8path(dir), fs::directory_options::skip_permission_denied, error), end; !error && it != end; it.increment(error)) {
        const std::string name = it->path().filename().u8string();
        std::error_code x;
        if (name.empty() || name[0] == '.' || name[0] == '$' || ag::discovery::reserved(name)) continue;
        if (it->is_directory(x)) here->folders.push_back(name);
        else if (c->what != PICK_FOLDER && std::find(endings.begin(), endings.end(), ext_of(name)) != endings.end()) here->files.push_back({ name, (long long)it->file_size(x) });
    }
    std::sort(here->folders.begin(), here->folders.end(), [](const std::string &a, const std::string &b) { return strcasecmp(a.c_str(), b.c_str()) < 0; });
    std::sort(here->files.begin(), here->files.end(), [](const auto &a, const auto &b) { return strcasecmp(a.first.c_str(), b.first.c_str()) < 0; });
    ui.push(c->title, [c, dir, here]() {
        const auto take = [c, dir](const std::string &path) {
            g_chose_in = dir;
            const auto then = c->then;
            pop_to(c->depth);
            then({ path });
        };
        const std::string in = dir.back() == '/' ? dir : dir + "/";
        std::vector<Row> rows;
        if (c->what == PICK_GAMES || c->what >= PICK_GAMES_FOLDER) {
            Row whole = neoui::action(c->what == PICK_FOLDER ? "Use this folder" : "Add this whole folder", [take, dir]() { take(dir); }, c->what == PICK_FOLDER ? dir : "Every game in it, and in the folders inside it. The files stay where they are.");
            if (const size_t n = here->files.size()) whole.value = [n]() { return std::to_string(n) + (n == 1 ? " game file" : " game files"); };
            rows.push_back(whole);
        }
        for (const auto &f : here->folders) {
            Row r = neoui::page_row(f, [c, at = in + f]() { choose_here(c, at); }, "A folder: opens it.");
            r.exact = true;
            rows.push_back(r);
        }
        if (c->what < PICK_GAMES_FOLDER) for (const auto &f : here->files) {
            Row r = neoui::action(f.first, [take, at = in + f.first]() { take(at); }, c->what == PICK_GAMES ? "Adds this file. It stays where it is." : "Takes this file.");
            r.exact = true;
            r.value = [size = f.second]() { return size_text(size); };
            rows.push_back(r);
        }
        if (rows.empty()) rows.push_back(neoui::info("Nothing to choose in this folder", ""));
        return rows;
    }, nullptr, "", [dir]() { return dir; });
}
static void choose(const std::string &title, int what, std::function<void(const std::vector<std::string> &)> then)
{
    static const char *const names[] = { "Add games", "Choose the ROM set", "Choose the game program", "Choose a picture", "Add a folder", "Choose a folder" };
    auto c = std::make_shared<Choosing>(Choosing{ names[what], what, ui.pages.size(), std::move(then) });
    std::vector<std::pair<std::string, std::string>> places;
    if (!g_chose_in.empty()) places.push_back({ "Where you were last", g_chose_in });
    for (const auto &p : arcade::usual_folders(what == PICK_PICTURE)) places.push_back(p);
    places.push_back({ "The launcher's games folder", games_folder() });
    places.push_back({ "The launcher's own folder", browser_start() });
    char drives[32];
    plat_drives(drives);
    for (const char *d = drives; *d; d++) places.push_back({ std::string("Drive ") + *d, std::string(1, *d) + ":/" });
    if (!*drives) places.push_back({ "The whole computer", "/" });
    places.erase(std::remove_if(places.begin(), places.end(), [](const auto &p) { return p.second.size() > 3 && !exists(p.second); }), places.end());
    const std::string asked = what == PICK_SET || what == PICK_PROGRAM ? title : "";
    ui.push(c->title, [c, places, asked]() {
        std::vector<Row> rows;
        if (!asked.empty()) { rows.push_back(neoui::info(asked, "")); rows.back().exact = true; }
        for (const auto &p : places) rows.push_back(neoui::page_row(p.first, [c, at = p.second]() { choose_here(c, at); }, "Opens this folder.", true, [at = p.second]() { return at; }));
        return rows;
    });
}
/* a controller is used now, and not the mouse or the keyboard */
static bool by_pad() { return ui.pad_used && focus::now.keys; }
void pick(const std::string &title, int what, std::function<void(const std::vector<std::string> &)> then)
{
#ifdef _WIN32
    if (!by_pad()) {
        std::vector<std::string> files;
        std::string folder;
        if (what < PICK_GAMES_FOLDER) arcade::pick_files_native(window_handle(), title, what, files);
        else if (arcade::pick_folder_native(window_handle(), folder)) files.push_back(folder);
        if (!files.empty()) then(files);
        return;
    }
#endif
    choose(title, what, std::move(then));
}

void devices_changed() { ngl::set_player_devices(g_cfg.devices); save_settings(); }
/* the keys and buttons that this game has (ag_buttons.h); nothing: a Neo Geo game, or one whose program has its own */
std::optional<ag::buttons::Kind> buttons_of(const Game &g)
{
    namespace b = ag::buttons;
    if (g.sys == Sys::CPS) {
#ifdef AG_CPS_PILOT
        const auto *t = ag::pilot::find(g.set);
        for (const auto &o : ag::pilot::titles) for (size_t i = 0; !t && i < o.count; i++) if (g.set == o.sets[i].name) t = &o;
        if (t) return b::capcom(t->buttons, t->players);
#endif
        return b::capcom("", 2);
    }
    if (g.sys != Sys::Other) return {};
    if (g.engine == "mame") return b::arcade(g.set);
    const auto *k = b::find(g.engine == "dolphin" ? b::dolphin_kind(g.maker == "Wii", ag::engines::wii_controller(g.set)) : g.engine);
    return k ? std::optional<b::Kind>(*k) : std::nullopt;
}
/* AG Settings, Controls: who plays with what, and the keys and buttons of every machine, those of the player's games first */
void controls_page()
{
    std::set<std::string> have = { "cps", "cpsfew" };
    for (const auto &g : g_games) if (counted(g)) if (const auto k = buttons_of(g)) have.insert(k->id);
    auto own = std::make_shared<std::map<std::string, bool>>();
    for (const auto &k : ag::buttons::all()) (*own)[k.id] = ag::buttons::own(k, "");
    ui.push("KEYS AND GAMEPADS", [have, own]() {
        std::vector<Row> rows;
        rows.push_back(neoui::header("PLAYERS"));
        rows.push_back(neoui::page_row("CONTROLLERS AND KEYBOARDS", []() { controls::open_players(ui, g_cfg.devices, devices_changed); },
                                       "Who plays with which controller and keyboard. The same in every game.", true, []() {
            size_t n = 0;
            for (auto *c : ngl::open_pads()) n += c != nullptr;
            return !n ? std::string("NO CONTROLLER CONNECTED") : std::to_string(n) + (n > 1 ? " CONTROLLERS" : " CONTROLLER");
        }));
        const char *const what = "Keys and buttons in all its games. One game can have its own: on the game's page, under Controls.";
        rows.push_back(neoui::header("KEYS AND BUTTONS"));
        rows.push_back(neoui::page_row("NEO GEO", []() { controls::open(ui, controls::neo_geo(g_cfg.input, []() { save_settings(); })); }, what));
        for (const bool mine : { true, false }) {
            bool any = false;
            for (const auto &k : ag::buttons::all()) {
                if (have.count(k.id) != (size_t)mine) continue;
                if (!mine && !any) rows.push_back(neoui::header("MORE MACHINES"));
                any = true;
                rows.push_back(neoui::page_row(k.name, [&k, own]() { controls::open(ui, controls::machine(k, "", [&k, own]() { (*own)[k.id] = ag::buttons::own(k, ""); })); }, what, true,
                                               [&k, own]() { return std::string((*own)[k.id] ? "YOUR OWN" : ""); }));
            }
        }
        return rows;
    });
}

void updates_page();
bool typing_key(int key);
std::string pad_key(int button);
/* AG Settings, Consoles: what every machine's engine can do, each on a page of its own, those of the player's games first */
struct Console { std::string id, name; bool mine; };
plat_proc *g_learning = nullptr;         /* this program again, which asks the engines what can be set (ag_options.h, to_learn) */
void consoles_look()
{
    if (g_learning || !ag::options::to_learn()) return;
    const auto words = ag::options::learn_command();
    std::vector<const char *> argv;
    for (const auto &w : words) argv.push_back(w.c_str());
    argv.push_back(nullptr);
    g_learning = plat_spawn(argv.data(), nullptr, PLAT_OUT_NULL | PLAT_NO_WINDOW);
}
bool consoles_known()
{
    int code = 0;
    if (g_learning && plat_poll(g_learning, &code)) { plat_free(g_learning); g_learning = nullptr; }
    return !g_learning;
}
std::vector<Console> consoles()
{
    std::set<std::string> have;
    for (const auto &g : g_games) if (counted(g)) have.insert(g.sys == Sys::CPS ? "cps" : neo(g) ? "neogeo" : g.engine == "naomi" ? "dc" : g.engine);
    std::vector<Console> all = { { "neogeo", "Neo Geo", true }, { "cps", "Capcom", true } };
    for (const auto &m : ag::machines::all) if (*m.file || ag::options::has(std::string(m.id))) all.push_back({ m.id, m.id == std::string("dc") ? "Dreamcast, NAOMI and Atomiswave" : m.name, have.count(m.id) != 0 });
    for (const auto &[id, name] : { std::pair<const char *, const char *>{ "psp", "PSP" }, { "dolphin", "Wii and GameCube" }, { "mame", "Other arcade games" } }) all.push_back({ id, name, have.count(id) != 0 });
    std::stable_sort(all.begin() + 2, all.end(), [](const Console &a, const Console &b) { return lower(a.name) < lower(b.name); });
    return all;
}
void display_rows(std::vector<Row> &rows);
Row display_page_row()
{
    return neoui::page_row("PICTURE", []() { ui.push("PICTURE", []() { std::vector<Row> r; display_rows(r); return r; }); },
                           "Look, shape, what is at the sides. The Neo Geo and Capcom's games have it together; it is also under Display.");
}
void neo_geo_rows(std::vector<Row> &rows)
{
    rows.push_back(neoui::choice("DEFAULT REGION", { "JAPAN", "USA", "EUROPE" }, []() { return g_cfg.region; },
                                 [](int v) { g_cfg.region = v; save_settings(); }, "language, texts and censorship; per game in the game options"));
    rows.push_back(neoui::choice("CARTRIDGE SYSTEM", { "HOME (AES)", "ARCADE (MVS)" }, []() { return g_cfg.mvs ? 1 : 0; },
                                 [](int v) { g_cfg.mvs = v != 0; save_settings(); },
                                 "arcade: coins, credits, attract mode and title as on an arcade board; per game in the game options"));
    rows.push_back(neoui::choice("FREE PLAY (ARCADE)", { "OFF", "ON" }, []() { return g_cfg.free_play ? 1 : 0; },
                                 [](int v) { g_cfg.free_play = v != 0; save_settings(); },
                                 "on: START begins a game; off: insert coins first (COIN, or SELECT)"));
    rows.push_back(neoui::choice("PICTURE WIDTH", { "AUTO", "304 PIXELS", "320 PIXELS" }, []() { return g_cfg.picture_width; },
                                 [](int v) { g_cfg.picture_width = v; save_settings(); }, "how many of the game's own points a line has when the wide picture is off"));
    rows.push_back(neoui::choice("GET OLDER GAMES READY AGAIN", { "OFF", "ON" },
                                 []() { return g_cfg.auto_retranslate ? 1 : 0; },
                                 [](int v) {
                                     g_cfg.auto_retranslate = v != 0; save_settings();
                                     if (!v) {   /* drop the background rebuilds; requested ones stay queued */
                                         for (auto &p : g_outdated_queued)
                                             g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), p), g_queue.end());
                                         g_outdated_queued.clear();
                                     }
                                 },
                                 "Neo Geo games that an older launcher got ready. On: by themselves, behind the window. Off: when you press Play"));
}
Row console_row(const Console &c)
{
    Row r = neoui::page_row(c.name, [c]() {
        ui.push(c.name, [id = c.id]() {
            namespace o = ag::options;
            std::vector<Row> rows;
            const auto *m = ag::machines::find(id);
            if (id == "neogeo") {
                rows.push_back(neoui::header("THE CONSOLE"));
                rows.push_back(display_page_row());
                neo_geo_rows(rows);
            } else if (id == "cps") {
                rows.push_back(neoui::header("THE BOARD"));
                rows.push_back(display_page_row());
                rows.push_back(neoui::info("SPEED, DIFFICULTY, LOOK, SOUND", "EACH GAME HAS ITS OWN: AG MENU"));
            } else if (m && *m->file) {
                rows.push_back(neoui::header("PICTURE"));
                for (auto &r : o::picture_rows(ui, *m)) rows.push_back(std::move(r));
                auto own = o::rows(ui, *m);
                if (!own.empty()) { rows.push_back(neoui::header("THE CONSOLE")); for (auto &r : own) rows.push_back(std::move(r)); }
                else if (!consoles_known()) rows.push_back(neoui::info("THE CONSOLE", "ONE MOMENT: LOOKING AT WHAT IT CAN DO"));
            } else for (auto &r : o::rows(ui, id)) rows.push_back(std::move(r));
            const auto *k = ag::buttons::find(id);
            if (id == "neogeo" || k) {
                rows.push_back(neoui::header("CONTROLS"));
                rows.push_back(neoui::page_row("KEYS AND BUTTONS", [id, k]() {
                    if (k) controls::open(ui, controls::machine(*k, "", []() {}));
                    else controls::open(ui, controls::neo_geo(g_cfg.input, []() { save_settings(); }));
                }, "In all its games. One game can have its own: on the game's page, under Controls."));
            }
            return rows;
        });
    }, "Its picture, its sound and everything else its engine can do. It counts for all its games.");
    r.exact = true;
    return r;
}
/* the picture of Neo Geo and Capcom games: under Display, and from the pages of the two */
void display_rows(std::vector<Row> &rows)
{
    rows.push_back(neoui::number("WINDOW SCALE", []() { return std::to_string(g_cfg.scale) + "X"; },
                                 [](int d) { g_cfg.scale = std::clamp(g_cfg.scale + d, 1, 8); save_settings(); }));
    rows.push_back(neoui::choice("LOOK OF THE GAMES", { "SHARP PIXELS", "SMOOTH", "OLD ARCADE SCREEN" }, []() {
        return g_cfg.shader_on ? 2 : g_cfg.smooth ? 1 : 0;   /* (another shader chosen in a game also reads as the old screen) */
    }, [](int v) {
        g_cfg.shader_on = v == 2;
        g_cfg.smooth = v == 1;
        if (v == 2) {
            g_cfg.shader = ngl::preset_to_setting(ngl::bundled_shader_dir() + "/crt/crt-guest-advanced-fast.slangp");
            g_cfg.shader_params = ngl::ShaderParams();
        }
        save_settings();
    }, "Sharp pixels: the original picture. Smooth: softened all over. Old arcade screen, with its fine dark lines: Neo Geo only. In a game, AG Menu > Display can say otherwise."));
    rows.push_back(neoui::choice("SHAPE", { "4:3 LIKE THE ARCADE", "SQUARE PIXELS", "STRETCH TO THE WINDOW", "16:9 STRETCHED EDGES", "16:9 ZOOM", "16:9 MORE OF THE STAGE" }, []() { return g_cfg.aspect; },
                                 [](int v) { g_cfg.aspect = v; save_settings(); },
                                 "16:9 more of the stage shows more at the left and right where a Neo Geo or Capcom game allows it, else the edges are stretched (Capcom: the sides below). 16:9 zoom cuts the top and bottom. 4:3 is the real shape"));
    rows.push_back(neoui::choice("SIDES OF THE SCREEN", { "BLACK", "GLOW" }, []() { return g_cfg.sides; },
                                 [](int v) { g_cfg.sides = v; save_settings(); },
                                 "a 4:3 game on a wide screen leaves the sides empty: black, or a soft glow of the game's own colours (nothing is stretched)"));
    rows.push_back(neoui::choice("LIFE BARS ON A WIDE SCREEN", { "IN THE MIDDLE", "AT THE EDGES" }, []() { return g_cfg.wide_hud; },
                                 [](int v) { g_cfg.wide_hud = v; save_settings(); },
                                 "16:9 more of the stage: life bars, portraits and power bars at the edges of the screen, whatever its shape, or in the middle as on a 4:3 screen"));
    rows.push_back(neoui::choice("PLAY ON A WIDE SCREEN", { "AS FAR AS THE ARCADE'S", "TO THE NEW EDGES" }, []() { return g_cfg.wide_limits; },
                                 [](int v) { g_cfg.wide_limits = v; save_settings(); },
                                 "16:9 more of the stage, in Metal Slug 5, The King of Fighters '97 and Capcom's games: shots, enemies and players go as far as the picture, or stop where the 4:3 screen of the arcade ended. In an online match both players need the new edges"));
    rows.push_back(neoui::choice("SIZE", { "AS BIG AS FITS", "WHOLE STEPS ONLY" }, []() { return g_cfg.scale_mode; },
                                 [](int v) { g_cfg.scale_mode = v; save_settings(); },
                                 "whole steps: every game pixel is the same size on screen (cleanest with sharp pixels)"));
    rows.push_back(neoui::choice("FULLSCREEN MODE", { "BORDERLESS", "EXCLUSIVE" },
                                 []() { return g_cfg.exclusive_fullscreen ? 1 : 0; },
                                 [](int v) {
                                     g_cfg.exclusive_fullscreen = v != 0;
                                     save_settings();
                                     if (g_cfg.fullscreen) apply_library_fullscreen();
                                 }, "shared by the library and games"));
    rows.push_back(neoui::page_row("MY PRESETS FOLDER", []() {
        pick("", PICK_FOLDER, [](const std::vector<std::string> &d) { g_cfg.shader_dir = d[0]; save_settings(); ui.say("PRESET FOLDER SET"); });
    }, "optional, next to the bundled Sonkun and guest presets (chosen in the AG Menu)", true,
       []() { std::string d = g_cfg.shader_dir; return d.empty() ? std::string("NONE") : upper(d.substr(d.rfind('/') + 1)); }));
    if (!g_cfg.shader_dir.empty())
        rows.push_back(neoui::action("CLEAR MY PRESETS FOLDER", []() { g_cfg.shader_dir.clear(); save_settings(); }));
}
void settings_page()
{
    settingsSearch={};
    consoles_look();
    const auto places = std::make_shared<const std::vector<Console>>(consoles());
    ui.push("SETTINGS", [places]() {
        std::vector<Row> rows;
        rows.push_back(neoui::header("GENERAL"));
        rows.push_back(neoui::choice("COLOURS", { "DARK", "LIGHT" }, []() { return g_cfg.theme; },
                                     [](int v) { g_cfg.theme = v; arcade::set_theme(v != 0); arcade::title_bar(g_win); save_settings(); }));
        rows.push_back(neoui::choice("TEXT SIZE", { "SMALL", "MEDIUM", "LARGE" }, []() { return g_cfg.text_size; },
                                     [](int v) { g_cfg.text_size = v; save_settings(); },
                                     "HOW BIG THE LAUNCHER'S TEXT AND BUTTONS ARE"));
        rows.push_back(neoui::choice("GAMES IN FULL SCREEN", { "OFF", "ON" }, []() { return g_cfg.game_fullscreen ? 1 : 0; },
                                     [](int v) { g_cfg.game_fullscreen = v != 0; save_settings(); },
                                     "THE WHOLE SCREEN, WITHOUT BORDERS. F11 OR ALT+ENTER SWITCHES IT IN A GAME, AND THAT IS KEPT"));
        rows.push_back(neoui::choice("LAUNCHER IN FULL SCREEN", { "OFF", "ON" }, []() { return g_cfg.fullscreen ? 1 : 0; },
                                     [](int v) { g_cfg.fullscreen = v != 0; save_settings(); apply_library_fullscreen(); }));
        rows.push_back(neoui::header("CONSOLES"));
        for (const auto &c : *places) if (c.mine) rows.push_back(console_row(c));
        if (std::any_of(places->begin(), places->end(), [](const Console &c) { return !c.mine; }))
            rows.push_back(neoui::page_row("ALL OTHER CONSOLES", [places]() {
                ui.push("ALL OTHER CONSOLES", [places]() { std::vector<Row> r; for (const auto &c : *places) if (!c.mine) r.push_back(console_row(c)); return r; });
            }, "Those you have no games of yet."));
        rows.push_back(neoui::header("GAME LIBRARY"));
        rows.push_back(neoui::choice("GAME PICTURES", { "OFFICIAL COVERS", "LAST SCREEN PLAYED" }, []() { return g_cfg.covers; },
                                     [](int v) { g_cfg.covers = v; save_settings(); pictures_look_again(); },
                                     "OFFICIAL COVERS: EACH GAME'S ARCADE FLYER, FETCHED FROM THE INTERNET ONCE (ONLY THE GAME'S NAME IS ASKED FOR). "
                                     "YOUR OWN PICTURE ALWAYS WINS: PUT <GAME>.PNG IN THE COVERS FOLDER"));
        library_view_rows(rows);
        rows.push_back(neoui::action("OPEN THE GAMES FOLDER", []() { SDL_OpenURL(("file:///" + games_folder()).c_str()); },
                                     "PASTE GAME .ZIP FILES THERE: THEY SHOW UP IN THE LIBRARY BY THEMSELVES"));
        rows.push_back(neoui::action("OPEN THE COVERS FOLDER", []() {
            mkdirs(ag::paths::covers());
            SDL_OpenURL(("file:///" + ag::paths::covers()).c_str());
        }, "YOUR OWN PICTURE FOR A GAME: SAVE IT THERE AS <GAME>.PNG, FOR EXAMPLE KOF97.PNG"));
        for (size_t i = 0; i < g_cfg.rom_dirs.size(); i++) {
            std::string d = g_cfg.rom_dirs[i];
            const auto valid = ag::discovery::checked(d);
            if (ag::discovery::key(valid) == ag::discovery::key(games_folder()) ||
                ag::discovery::key(valid) == ag::discovery::key(ag::paths::roms())) continue;
            Row r = neoui::page_row(d, [d]() {
                ui.push("ROM FOLDER", [d]() {
                    std::vector<Row> rr;
                    rr.push_back(neoui::info("PATH", upper(d)));
                    rr.push_back(neoui::action("REMOVE THIS FOLDER", [d]() {
                        g_cfg.rom_dirs.erase(std::remove(g_cfg.rom_dirs.begin(), g_cfg.rom_dirs.end(), d), g_cfg.rom_dirs.end());
                        forget_unpacked(d, "", true);   /* (discs that were unpacked from files in it: the launcher's copies, not the player's files) */
                        save_settings(); rescan_behind(nullptr);
                        ui.say("FOLDER REMOVED");
                        ui.pop();
                    }, d));
                    return rr;
                });
            }, d + (valid.empty() ? "  (EXCLUDED OR UNAVAILABLE)" : ""));
            if (valid.empty()) r.value_col = neoui::COL_RED;
            rows.push_back(r);
        }
        rows.push_back(neoui::choice("SCAN SUBFOLDERS", { "OFF", "ON" }, []() { return g_cfg.find_games ? 1 : 0; },
                                     [](int v) { g_cfg.find_games = v != 0; save_settings(); rescan_behind(nullptr); },
                                     "Search up to three levels inside the local games and roms folders and folders you add. Other locations are not searched automatically."));
        if (!g_cfg.rom_files.empty()) {
            Row r = neoui::page_row("SINGLE GAME FILES", []() {
                ui.push("SINGLE GAME FILES", []() {
                    std::vector<Row> rr;
                    rr.push_back(neoui::header(g_cfg.rom_files.empty() ? "NONE" : "PRESS ONE TO TAKE IT OFF THE LIST (THE FILE ITSELF STAYS)"));
                    for (auto &f : g_cfg.rom_files) {
                        Row one = neoui::action(f.substr(f.rfind('/') + 1), [f]() {
                            g_cfg.rom_files.erase(std::remove(g_cfg.rom_files.begin(), g_cfg.rom_files.end(), f), g_cfg.rom_files.end());
                            forget_unpacked(f);   /* (a disc that was unpacked from it: the launcher's copy, not the player's file) */
                            save_settings(); rescan_behind(nullptr);
                            ui.say("TAKEN OFF THE LIST");
                        }, f + (ag::discovery::checked(f).empty() ? "  (EXCLUDED OR UNAVAILABLE)" : ""));
                        rr.push_back(one);
                    }
                    return rr;
                });
            }, "game files added one by one with \"+ Add games\"");
            r.value = []() { return std::to_string(g_cfg.rom_files.size()); };
            rows.push_back(r);
        }
        rows.push_back(neoui::action("ADD GAME FILES", []() { add_files_dialog(); }, "choose one or more game files (.zip, .neo, CD images). they stay where they are"));
        rows.push_back(neoui::action("ADD FOLDER", []() { add_games_dialog(); }, "CD images (.chd, .cue, .iso, or packed in a .zip), cartridge sets (.zip, MAME/FBNeo naming) and .neo files"));
        rows.push_back(neoui::header("DISPLAY"));
        display_rows(rows);
        rows.push_back(neoui::header("AUDIO"));
        rows.push_back(neoui::number("SOUND VOLUME", []() { return std::to_string(g_cfg.volume) + " %"; },
                                     [](int d) { g_cfg.volume = std::clamp(g_cfg.volume + d * 5, 0, 100); save_settings(); },
                                     "HOW LOUD THE GAMES ARE (ALSO IN A GAME'S ESC MENU)"));
        rows.push_back(neoui::choice("MENU SOUNDS", { "OFF", "ON" }, []() { return g_cfg.ui_sounds ? 1 : 0; },
                                     [](int v) { g_cfg.ui_sounds = v != 0; ag::sfx::on(g_cfg.ui_sounds); save_settings(); },
                                     "A soft click in the launcher when you move, choose or go back."));
        rows.push_back(neoui::header("CONTROLS"));
        rows.push_back(neoui::page_row("KEYS AND GAMEPADS", []() { controls_page(); },
                                       "WHO HAS WHICH CONTROLLER AND KEYBOARD, AND THE KEYS AND BUTTONS OF EVERY MACHINE: NEO GEO, CAPCOM, ARCADE, PLAYSTATION, NINTENDO, SEGA, PSP"));
        rows.push_back(neoui::header("ONLINE"));
        rows.push_back(neoui::page_row("ONLINE OPTIONS", []() { online_options_page(); }, "INPUT DELAY, THE ROUTER, THE MATCH SERVICE"));
        rows.push_back(neoui::header("SAVED GAMES"));
        rows.push_back(neoui::choice("AUTO-LOAD LAST SAVE STATE", { "OFF", "ON" },
                                     []() { return g_cfg.auto_load_state ? 1 : 0; },
                                     [](int v) { g_cfg.auto_load_state = v != 0; save_settings(); },
                                     "go on from the newest save when starting a Neo Geo game, also the one made when you closed it"));
        rows.push_back(neoui::header("ABOUT"));
        rows.push_back(neoui::page_row("UPDATES",[](){updates_page();},"Check for launcher updates."));
        rows.push_back(neoui::info("ARCADE LAUNCHER",ARCADE_RELEASE));
        rows.push_back(neoui::info("NEO GEO ENGINE",NGL_VERSION));
        if(!settingsSearch.query.empty()){
            std::vector<Row> found{neoui::header("RESULTS")};
            std::string category;
            for(const auto &row:rows){
                if(row.kind==neoui::ROW_HEADER){category=row.label;continue;}
                std::string terms=category+" "+row.label+" "+row.desc;
                if(row.label=="COLOURS")terms+=" theme appearance dark light";
                if(row.label=="SHAPE")terms+=" aspect ratio";
                if(row.label=="LOOK")terms+=" filter";
                if(row.label=="KEYS AND GAMEPADS")terms+=" mapping remap binding";
                if(row.enabled && settingsSearch.accepts(terms))found.push_back(row);
            }
            if(found.size()==1)found.push_back(neoui::action("NO RESULTS - CLEAR SEARCH",[](){settingsSearch={};}));
            return found;
        }
        return rows;
    }, [](int key,int sel){
        if(key!=neoui::K_PGUP && key!=neoui::K_PGDN)return false;
        auto &page=ui.pages.back();
        const auto rows=page.build();
        std::vector<int> starts;
        int current=0;
        for(int i=0;i<(int)rows.size();++i)if(rows[i].kind==neoui::ROW_HEADER){
            if(i<sel)current=(int)starts.size();
            starts.push_back(i+1);
        }
        int n=(int)starts.size();
        if(n)page.sel=starts[(current+n+(key==neoui::K_PGUP?-1:1))%n];
        page.top=0;
        return true;
    });
}

plat_proc *update_job = nullptr;
bool update_installing = false;
bool auto_install_pending = false;
std::string update_version, update_status;

std::string update_helper()
{
#ifndef _WIN32
    if (!getenv("APPIMAGE")) return "";
#endif
    return ag::paths::updater();
}

std::string update_result_path() { return ag::paths::update_result(); }

bool updater_available()
{
    std::error_code error;
    const auto helper = update_helper();
    return !helper.empty() && std::filesystem::is_regular_file(std::filesystem::u8path(helper), error);
}

bool update_busy()
{
    return g_game || g_job || !g_queue.empty() || g_id_todo > 0 || any_running_lock();
}

std::string read_update_line(const std::string &path)
{
    FILE *f = plat_fopen(path.c_str(), "rb");
    if (!f) return "";
    char line[1024] = {};
    if (fgets(line, sizeof line, f)) line[strcspn(line, "\r\n")] = 0;
    fclose(f);
    return line;
}

std::string update_request_path()
{
    return ag::paths::update_log(getpid());
}

void start_update(bool install, bool automatic = false)
{
    if (update_job || !updater_available()) return;
    if (install && update_busy()) {
        if (!automatic) update_status = "WAIT UNTIL ALL GAMES ARE READY";
        return;
    }
    auto_install_pending = false;
#ifdef _WIN32
    std::string python = ag::paths::python();
#else
    std::string python = "python3";
#endif
    std::string helper = update_helper(), file = launcher_file(), log = update_request_path();
    std::string pid = std::to_string(getpid()), result = update_result_path();
    std::vector<const char *> args{python.c_str(), "-I", helper.c_str(), install ? "prepare" : "check",
                                   file.c_str(), NGL_VERSION};
    if (install) args.insert(args.end(), {update_version.c_str(), pid.c_str(), result.c_str()});
    args.push_back(nullptr);
    mkdirs(cache_dir());
    update_job = plat_spawn(args.data(), log.c_str(), PLAT_DETACH | PLAT_NO_WINDOW);
    update_installing = install && update_job;
    if (!install) update_version.clear();
    update_status = !update_job ? "COULD NOT START THE UPDATER" : install ? "DOWNLOADING UPDATE" : "CHECKING FOR UPDATES";
}

bool poll_update()
{
    int code;
    if (!update_job || !plat_poll(update_job, &code)) return false;
    plat_free(update_job);
    update_job = nullptr;
    update_installing = false;
    std::string output = read_update_line(update_request_path());
    if (!code && output == "STAGED") {
        g_quit = true;
    } else if (!code && output == "CURRENT") {
        update_status = "YOU HAVE THE LATEST RELEASE";
    } else if (!code && output.rfind("AVAILABLE ", 0) == 0) {
        update_version = output.substr(10);
        update_status = "UPDATE AVAILABLE";
        auto_install_pending = true;
    } else if (output.rfind("ERROR ", 0) == 0) {
        update_status = output.substr(6);
    } else {
        update_status = "UPDATE FAILED. SEE " + update_request_path();
    }
    return true;
}

void updates_page()
{
    if (update_status.empty()) {
        std::string result = read_update_line(update_result_path());
        if (result.rfind("INSTALLED ", 0) == 0) update_status = "INSTALLED VERSION " + result.substr(10);
        if (result.rfind("ERROR ", 0) == 0) update_status = result.substr(6);
    }
    ui.push("UPDATES", []() {
        std::vector<Row> rows{neoui::info("CURRENT VERSION", NGL_VERSION " (ARCADE LAUNCHER " ARCADE_RELEASE ")")};
        if (!updater_available()) {
            rows.push_back(neoui::header("THIS COPY DOES NOT UPDATE ITSELF"));
            return rows;
        }
        rows.push_back(neoui::choice("AUTO-CHECK FOR UPDATES", { "OFF", "ON" },
                                     []() { return g_cfg.auto_check_updates; }, [](int v) {
            g_cfg.auto_check_updates = v != 0;
            save_settings();
            if (v) start_update(false);
        }, "check GitHub once when the launcher starts"));
        if (g_cfg.auto_check_updates) {
            rows.push_back(neoui::choice("AUTO-INSTALL UPDATES", { "OFF", "ON" },
                                         []() { return g_cfg.auto_install_updates; }, [](int v) {
                g_cfg.auto_install_updates = v != 0;
                save_settings();
                if (v && !update_version.empty()) auto_install_pending = true;
            }, "install and restart when no game runs or gets ready"));
        }
        rows.push_back(neoui::action("CHECK FOR UPDATES", []() { start_update(false); },
                                     "checks GitHub for a newer stable release", !update_job));
        if (!update_version.empty()) {
            rows.push_back(neoui::info("AVAILABLE VERSION", update_version));
            rows.push_back(neoui::action("INSTALL AND RESTART", []() { start_update(true); },
                                         "downloads and installs the release in place", !update_job));
        }
        if (!update_status.empty()) rows.push_back(neoui::header(update_status));
        return rows;
    });
}

/* ---------- online play with connection codes (online_code.h) --------------------------------------
 * No server and no extra program: the two launchers each find out how the internet sees their PC, the players
 * pass each other a code (any chat), and both games then send to each other at once.
 *   the host:   GAME OPTIONS > PLAY ONLINE: HOST A MATCH > make my code > paste the reply code > start
 *   the friend: ONLINE: JOIN A MATCH > paste the code (it names the game) > send the reply code back > start
 * On one network, or with the host's UDP port opened in its router, the reply code is not needed. */
struct OnlineSide {
    std::string path;          /* the game (Game::key) */
    bool hosting = false;
    online::Probe probe;       /* how the internet sees this PC's port */
    std::string my_code;
    online::Code theirs;       /* the friend's code */
    bool have_theirs = false;
};
OnlineSide g_on;
bool g_net_forward = true;     /* the router asked to open the port for the match (UPnP / NAT-PMP), as a CPS game does */
bool g_online_game = false;    /* the running game was started for a match */
const int kHostPort = 7845, kJoinPort = 7846;
/* Neo Geo: the frames a player's own controls are held back. 2 hides a connection of up to about 65 ms there and
   back with no frame run again (a frame run again costs a Neo Geo game much more than a CPS one) */
int g_net_delay = 2;

std::string online_result_file() { return ag::paths::online_result(); }
std::string code_game(const Game &g) { return g.sys == Sys::Other ? ag::engines::match_id(g.engine, g.set, g.path) : lower(!g.set.empty() ? g.set : stem_of(g.path)); }
/* is it the game of a friend's match, as the match service names it? */
bool is_match(const Game &g, const std::string &id)
{
    if (!counted(g) || !cart(g)) return false;
    if (g.sys == Sys::Other) return ag::engines::is_match(g.engine, g.set, g.path, lower(id));
    return (neo(g) ? "neogeo-" : "") + code_game(g) == lower(id);
}
std::string clipboard_text()
{
    char *t = plat_clipboard_get();
    std::string out = t ? t : "";
    SDL_free(t);
    return out;
}
std::string line_text()
{
    if (g_on.my_code.empty()) return "NOT CHECKED YET";
    if (!g_on.probe.ok) return "NO INTERNET FOUND: OWN NETWORK ONLY";
    if (g_on.probe.strict == 1) return "STRICT ROUTER: MAY NOT CONNECT";
    return "GOOD FOR DIRECT PLAY";
}

/* what a CPS game program can do is looked up in its file (remembered until the file changes) */
bool cps_program_has(const std::string &program, const char *words);
/* ArcadeRecomp's change: the fixed joining port, the host's say */
bool cps_has_our_change(const std::string &program) { return cps_program_has(program, "ARCADERECOMP_NET_LOCAL_PORT"); }
/* how many people a match of this game can be for (a program built with ArcadeRecomp's online_players.h: up to four) */
int cps_online_most(const Game &g)
{
    static const struct { const char *set; int most; } kMost[] = {
        { "dino", 4 }, { "dinoj", 3 }, { "captcomm", 4 }, { "avsp", 4 }, { "armwar", 4 },
        { "slammast", 4 }, { "mbombrd", 4 }, { "ffightae", 3 },
    };
    for (const auto &m : kMost)
        if (g.set == m.set) return cps_program_has(cps_code(g), "online_players") ? m.most : 2;
    return 2;
}

/* the same for every kind of game: two, or up to four where the game and its engine can take them */
int online_most(const Game &g)
{
    if (g.sys == Sys::CPS) return cps_online_most(g);
    if (g.sys != Sys::Other) return 2;
    return g.engine == "mame" ? std::clamp(g.players, 2, 4) : ag::engines::match_most(g.engine, g.set, g.path);
}
/* whether anybody knows how many a game is made for. A PlayStation, Super Nintendo or PSP game does not say it */
bool online_most_known(const Game &g) { return g.sys != Sys::Other || g.engine == "mame"; }
/* how many places the lobby of a game opens with; the host opens and closes places there too. Two where nobody
   knows how many the game is made for, until the host says more for this game */
std::map<std::string, int> g_host_places;
int host_places(const Game &g)
{
    const auto said = g_host_places.find(g.key());
    return std::clamp(said != g_host_places.end() ? said->second : online_most_known(g) ? g_cfg.net_players : 2, 2, online_most(g));
}
/* the words for it on a game's page */
std::string online_most_text(const Game &g)
{
    const int most = online_most(g);
    if (most == 2) return "2 PLAYERS";
    return !online_most_known(g) ? "2 PLAYERS, UP TO 4 WITH A GAME MADE FOR IT" : most == 3 ? "2 OR 3 PLAYERS" : "2 TO 4 PLAYERS";
}

bool cps_program_has(const std::string &program, const char *words)
{
    static std::map<std::string, bool> known;
    struct stat st;
    if (stat(program.c_str(), &st)) return false;
    const std::string key = std::string(words) + "\t" + program + "\t" + std::to_string((long long)st.st_size) + "\t" + std::to_string((long long)st.st_mtime);
    auto it = known.find(key);
    if (it != known.end()) return it->second;
    std::string all((size_t)st.st_size, 0);
    bool has = false;
    if (FILE *f = fopen(program.c_str(), "rb")) {
        all.resize(fread(&all[0], 1, all.size(), f));
        fclose(f);
        has = all.find(words) != std::string::npos;
    }
    return known[key] = has;
}

/* this side's code made from a check of the line, and copied. false: said why */
bool online_take_probe(const online::Probe &pr)
{
    Game g = game_copy(g_on.path);
    if (g.path.empty()) return false;
    if (!pr.port) { ui.say(upper(pr.why), 8000); return false; }
    if (!pr.ok && pr.local.empty()) { ui.say(upper(pr.why), 8000); return false; }
    g_on.probe = pr;
    online::Code c;
    c.host = g_on.hosting;
    c.cps = g.sys == Sys::CPS;
    c.strict = pr.strict == 1;
    c.game = code_game(g);
    if (!pr.seen.empty()) c.addresses.push_back(pr.seen);
    if (!pr.local.empty() && pr.local != pr.seen) c.addresses.push_back(pr.local);
    g_on.my_code = online::make_code(c);
    return plat_clipboard_set(g_on.my_code.c_str()) == 0;
}
bool online_make_code(int port) { return online_take_probe(online::probe(port)); }
/* the same without holding up the window: online_direct_poll takes the answer */
std::future<online::Probe> g_probe;
std::string g_probe_path;
void online_make_code_behind()
{
    if (g_probe.valid()) return;
    g_probe_path = g_on.path;
    g_probe = std::async(std::launch::async, [port = g_on.hosting ? kHostPort : kJoinPort]() { return online::probe(port); });
}

void online_start()
{
    Game g = game_copy(g_on.path);
    if (g.path.empty()) { ui.say("NO GAME CHOSEN"); return; }
    if (!g_on.hosting && !g_on.have_theirs) { ui.say("PASTE THE CODE FROM YOUR FRIEND FIRST"); return; }
    if (g_probe.valid()) { ui.say("ONE MOMENT: YOUR CODE IS BEING MADE"); return; }
    if (offline_only(g)) { ui.say("This game does not stay the same each time it is played, so it plays on this PC only."); return; }
    if (!looked_at(g, "Checking the game first. Then the match starts by itself.", [](const std::string &key) { g_on.path = key; online_start(); })) return;
    if (!get_ready(g, []() { online_start(); }, "Getting the game ready first (a few minutes, only this once). Then the match starts by itself.")) return;
    if (opened_first(g, []() { online_start(); })) return;
    if (g_on.my_code.empty() && !online_make_code(g_on.hosting ? kHostPort : kJoinPort)) return;
    if (g_on.have_theirs) {
        /* the port must still look the same from outside as when the code was made */
        online::Probe again = online::probe(g_on.probe.port, 1500);
        if (again.port != g_on.probe.port) { ui.say("THE NETWORK PORT IS IN USE. CLOSE THE OTHER GAME AND TRY AGAIN", 8000); return; }
        if (again.ok && g_on.probe.ok && again.seen != g_on.probe.seen) {
            online_make_code(g_on.probe.port);
            ui.say("YOUR INTERNET ADDRESS CHANGED. A NEW CODE WAS COPIED: SEND IT AGAIN", 12000);
            return;
        }
    }
    const std::string port = std::to_string(g_on.probe.port);
    const std::string peers = online::peers_text(g_on.theirs);
    std::vector<std::string> extra;
    online::service_stop();
    plat_unsetenv("ARCADERECOMP_NET_LOCAL_PORT");
    if (g.sys == Sys::CPS) {
        /* the game program asks "the online service" where the other player is: here, on this PC, from the code */
        std::string service = "off";
        if (g_on.have_theirs) {
            std::vector<std::string> where = g_on.theirs.addresses;
            if (!g_on.hosting && !cps_has_our_change(cps_code(g))) {
                /* a cps2recomp build of somebody else's: the launcher holds the port the reply code named */
                const std::string at = online::bridge_start(g_on.probe.port, where);
                if (at.empty()) { ui.say("COULD NOT START THE MATCH: UDP PORT " + port + " IS IN USE. MAKE A NEW CODE", 9000); return; }
                where = { at };
            }
            service = online::service_start(where);
            if (service.empty()) { ui.say("COULD NOT START THE MATCH (LOCAL SERVICE)"); return; }
        }
        if (g_on.hosting) extra = { "--host", port, "--features", "online_players=0" };   /* (direct codes carry one friend) */
        else {
            SDL_setenv("ARCADERECOMP_NET_LOCAL_PORT", port.c_str(), 1);
            extra = { "--join", "ARCADE" };
        }
        extra.insert(extra.end(), { "--net-service", service, "--net-relay", "off", "--net-forward", g_net_forward ? "on" : "off" });
        online_cps_room(extra, false, 0);
    } else {
        if (g_on.hosting) extra = { "--host", port };
        else extra = { "--join", "code", "--net-local", port };
        if (g_on.have_theirs) extra.insert(extra.end(), { "--net-peer", peers, "--net-forward", g_net_forward ? "on" : "off" });
        extra.insert(extra.end(), { "--net-delay", std::to_string(g_net_delay) });
        online_door_args(extra);
        remove(online_result_file().c_str());
        extra.insert(extra.end(), { "--net-result", online_result_file() });
    }
    launcher_log("online: %s %s, port %s, %d of the other side's addresses", g_on.hosting ? "host" : "join", code_game(g).c_str(),
                 port.c_str(), (int)g_on.theirs.addresses.size());
    play(g_on.path, false, extra);
    g_online_game = g_game != nullptr;
    if (!g_online_game) { online::service_stop(); plat_unsetenv("ARCADERECOMP_NET_LOCAL_PORT"); }
}

/* the game of a friend's code, in this library ("" if it is not here) */
std::string online_find_game(const online::Code &c)
{
    std::lock_guard<std::mutex> lk(g_mx);
    for (auto &g : g_games)
        if ((g.sys == Sys::CPS) == c.cps && is_match(g, (neo(g) ? "neogeo-" : "") + c.game)) return g.key();
    return "";
}
/* a friend's match is for a game that is not here: which, and the file it needs. title: what the match itself says */
std::string online_not_here(bool cps, const std::string &name, std::string title = "")
{
    for (auto &c : title) if ((unsigned char)c < 32) c = ' ';
    title = title.substr(0, 80);
    if (title == name) title.clear();   /* (an older launcher's match) */
    if (name.rfind("mame-", 0) == 0) {
        const std::string set = name.substr(5), known = ag::engines::arcade_title(set);
        return "That match is " + (known.empty() ? set : known) + ", an arcade game which is not in your list. Add " + set + ".zip first (Library > + Add games), then join again.";
    }
    if (name.rfind("ps1-", 0) == 0) {
        std::string disc = upper(name.substr(4));   /* "SLUS00402", as on the disc: SLUS-00402 */
        if (disc.size() == 9) disc = "number " + disc.substr(0, 4) + "-" + disc.substr(4);
        else disc = "without a number";
        const bool said = !title.empty() && title != "PlayStation game";
        return "That match is " + (said ? title + ", a PlayStation game" : "a PlayStation game") + " which is not in your list: its disc is " + disc + ". Both players need the same version of the disc. Add it first (Library > + Add games), then join again.";
    }
    if (name.rfind("psp-", 0) == 0) {
        std::string disc = upper(name.substr(4));
        disc = disc.size() == 9 && disc.compare(0, 4, "OWN-") ? "its number is " + disc.substr(0, 4) + "-" + disc.substr(4) : "it calls itself " + disc.substr(4);
        return "That match is " + (title.empty() ? "a PSP game" : title + ", a PSP game") + " which is not in your list: " + disc + ". Add it first (Library > + Add games), then join again.";
    }
    if (const auto *m = ag::machines::find(name.substr(0, name.find('-'))); m && name.find('-') != name.npos) {
        const bool said = !title.empty() && title != std::string(m->name) + " game";
        return "That match is " + (said ? title + ", a game" : "a game") + " for the " + m->name + ". It is not in your list, or yours is another version of it: both players need the same one (USA, Europe, Japan). Add it first (Library > + Add games), then join again.";
    }
    {
        std::lock_guard<std::mutex> lk(g_mx);
        for (auto &g : g_games)
            if (!g.need.empty() && cps && g.set == name) return "That match is " + g.title + ". On this PC it still needs " + g.need + " (Library > Not ready).";
    }
    const CpsName *n = cps ? cps_name(name) : nullptr;
    const char *known = cps ? (n ? n->title : nullptr) : cart_title(name.c_str(), nullptr, nullptr);
    return "That match is " + std::string(known ? known : name) + ", which is not in your list. Add " + (n ? n->set : name) + ".zip first (Library > + Add games), then join again.";
}

Row online_router_row()
{
    return neoui::choice("ASK THE ROUTER TO OPEN THE PORT", { "NO", "YES" }, []() { return g_net_forward ? 1 : 0; },
                         [](int v) { g_net_forward = v != 0; },
                         "UPnP: the game asks your home router to let the match in, and to close the port after. try YES if you cannot connect");
}

const char *const kDirectHost = "HOST: DIRECT CODES", *const kDirectJoin = "JOIN: DIRECT CODES";
std::string g_clip_old;        /* what was on the clipboard already when the page was opened: not an answer to this match */
bool online_page_is(const char *title) { return ui.pages.size() > 1 && ui.pages.back().title == title; }

/* the friend's reply code (hosting): taken, and the match starts */
bool online_take_reply(const std::string &text, bool quiet)
{
    online::Code c;
    std::string why;
    if (!online::read_code(text, c, why)) { if (!quiet) ui.say(why, 8000); return false; }
    if (c.host) { if (!quiet) ui.say("THAT IS A HOST CODE (MAYBE YOUR OWN). COPY THE REPLY CODE YOUR FRIEND SENT", 9000); return false; }
    Game g = game_copy(g_on.path);
    if (c.game != code_game(g) || c.cps != (g.sys == Sys::CPS)) { if (!quiet) ui.say("THAT REPLY CODE IS FOR ANOTHER GAME: " + upper(c.game), 9000); return false; }
    g_on.theirs = c;
    g_on.have_theirs = true;
    ui.say(c.strict ? "REPLY CODE TAKEN. YOUR FRIEND HAS A STRICT ROUTER: IT MAY NOT CONNECT" : "REPLY CODE TAKEN. THE MATCH STARTS", 9000);
    online_start();
    return true;
}
/* the host's code (joining): taken, and this side's reply code is made and copied */
bool online_take_host_code(const std::string &text, bool quiet)
{
    online::Code c;
    std::string why;
    if (!online::read_code(text, c, why)) { if (!quiet) ui.say(why, 8000); return false; }
    if (!c.host) { if (!quiet) ui.say("THAT IS A REPLY CODE (MAYBE YOUR OWN). COPY THE CODE YOUR FRIEND SENT", 9000); return false; }
    std::string path = online_find_game(c);
    if (path.empty()) { ui.say(online_not_here(c.cps, c.game), 14000); return false; }
    g_on = OnlineSide();
    g_on.path = path;
    g_on.theirs = c;
    g_on.have_theirs = true;
    if (game_copy(path).status != Status::Native) enqueue(path);   /* (got ready meanwhile) */
    ui.say("CODE TAKEN. MAKING YOUR REPLY CODE...", 6000);
    online_make_code_behind();
    return true;
}
/* while a direct codes page is open: the code being made, and the friend's code picked up from the clipboard by itself */
bool online_direct_poll()
{
    bool changed = false;
    if (g_probe.valid() && g_probe.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        online::Probe pr = g_probe.get();
        const bool here = online_page_is(g_on.hosting ? kDirectHost : kDirectJoin);
        if (here && g_on.path == g_probe_path && g_on.my_code.empty() && online_take_probe(pr)) {
            g_clip_old = g_on.my_code;
            ui.say(g_on.hosting ? "YOUR CODE IS COPIED. PASTE IT IN A CHAT TO YOUR FRIEND" : "YOUR REPLY CODE IS COPIED. PASTE IT IN THE CHAT TO YOUR FRIEND, THEN START", 15000);
        } else if (here && g_on.path != g_probe_path && !g_on.path.empty()) online_make_code_behind();
        changed = true;
    }
    static Uint32 next = 0;
    const Uint32 now = SDL_GetTicks();
    const bool host = online_page_is(kDirectHost), join = online_page_is(kDirectJoin);
    if ((!host && !join) || g_game || g_probe.valid() || !SDL_TICKS_PASSED(now, next)) return changed;
    next = now + 600;
    if (g_on.have_theirs && host) return changed;
    const std::string clip = clipboard_text();
    if (clip == g_clip_old) return changed;
    g_clip_old = clip;
    if (clip.find(host ? "ARJ-" : "ARH-") == std::string::npos) return changed;
    if (host ? online_take_reply(clip, true) : online_take_host_code(clip, true)) changed = true;
    return changed;
}

void online_host_page(const std::string &path)
{
    g_on = OnlineSide();
    g_on.path = path;
    g_on.hosting = true;
    g_clip_old = clipboard_text();
    if (game_copy(path).status != Status::Native) enqueue(path);   /* (got ready while the codes are passed) */
    ui.push(kDirectHost, []() {
        std::vector<Row> rows;
        rows.push_back(neoui::header("1. SEND YOUR FRIEND THIS CODE (IN ANY CHAT)"));
        Row mk = neoui::action("COPY MY CODE AGAIN", []() {
            if (g_probe.valid()) { ui.say("ONE MOMENT: YOUR CODE IS BEING MADE"); return; }
            if (g_on.my_code.empty()) { online_make_code_behind(); return; }
            ui.say(plat_clipboard_set(g_on.my_code.c_str()) == 0 ? "CODE COPIED. PASTE IT IN A CHAT TO YOUR FRIEND" : "COULD NOT COPY THE CODE", 8000);
            g_clip_old = g_on.my_code;
        }, "it is copied already: just paste it. it tells your friend's launcher which game and where your PC is");
        mk.value = []() { return g_on.my_code.empty() ? std::string(g_probe.valid() ? "BEING MADE..." : "NOT MADE") : neoui::fit(g_on.my_code, 20) + ".."; };
        mk.value_col = g_on.my_code.empty() ? neoui::COL_ORANGE : neoui::COL_GREEN;
        rows.push_back(mk);
        rows.push_back(neoui::header("2. COPY THE REPLY CODE YOUR FRIEND SENDS BACK"));
        Row rp = neoui::action("PASTE THE REPLY CODE", []() { online_take_reply(clipboard_text(), false); },
                               "only copy it in your chat: it is taken from there by itself and the match starts. or press here");
        rp.value = []() { return std::string(g_on.have_theirs ? "TAKEN" : "WAITING FOR IT"); };
        rp.value_col = g_on.have_theirs ? neoui::COL_GREEN : neoui::COL_GREY;
        rows.push_back(rp);
        rows.push_back(neoui::header("MORE"));
        rows.push_back(neoui::action(g_on.have_theirs ? "START THE MATCH" : "START WITHOUT A REPLY CODE", []() { online_start(); },
                                     g_on.have_theirs ? "the game opens and waits for your friend to start too"
                                                      : "only for the same network, or an opened port (UDP 7845)"));
        rows.push_back(neoui::info("YOUR INTERNET LINE", line_text()));
        rows.push_back(online_router_row());
        return rows;
    }, nullptr, "A:OK  B:BACK", [path]() { return fit_title(path); });
    online_make_code_behind();
}

void online_join_page()
{
    g_on = OnlineSide();
    g_on.hosting = false;
    g_clip_old.clear();        /* (a code copied before the page was opened counts) */
    ui.push(kDirectJoin, []() {
        std::vector<Row> rows;
        rows.push_back(neoui::header("1. COPY THE CODE YOUR FRIEND SENT (ARH-...)"));
        Row ps = neoui::action("PASTE THE CODE FROM YOUR FRIEND", []() { online_take_host_code(clipboard_text(), false); },
                               "only copy the whole code in your chat: it is taken from there by itself. or press here");
        ps.value = []() { return g_on.have_theirs ? neoui::fit(upper(game_copy(g_on.path).title), 22) : std::string("WAITING FOR IT"); };
        ps.value_col = g_on.have_theirs ? neoui::COL_GREEN : neoui::COL_GREY;
        rows.push_back(ps);
        rows.push_back(neoui::header("2. SEND YOUR REPLY CODE BACK"));
        Row cp = neoui::action("COPY MY REPLY CODE AGAIN", []() {
            if (g_probe.valid()) { ui.say("ONE MOMENT: YOUR REPLY CODE IS BEING MADE"); return; }
            if (g_on.my_code.empty()) { ui.say("COPY THE CODE FROM YOUR FRIEND FIRST"); return; }
            g_clip_old = g_on.my_code;
            ui.say(plat_clipboard_set(g_on.my_code.c_str()) == 0 ? "REPLY CODE COPIED. PASTE IT IN THE CHAT TO YOUR FRIEND" : "COULD NOT COPY THE CODE", 8000);
        }, "it is copied by itself: paste it in the chat. it tells your friend's game where your PC is");
        cp.value = []() { return g_on.my_code.empty() ? std::string(g_probe.valid() ? "BEING MADE..." : "NOT YET") : neoui::fit(g_on.my_code, 20) + ".."; };
        cp.value_col = g_on.my_code.empty() ? neoui::COL_GREY : neoui::COL_GREEN;
        rows.push_back(cp);
        rows.push_back(neoui::header("3. WHEN IT IS SENT"));
        rows.push_back(neoui::action("START THE MATCH", []() { online_start(); },
                                     "the game opens and keeps looking for your friend for five minutes"));
        rows.push_back(neoui::info("YOUR INTERNET LINE", line_text()));
        rows.push_back(online_router_row());
        return rows;
    }, nullptr, "A:OK  B:BACK", []() { return g_on.path.empty() ? std::string() : fit_title(g_on.path); });
}

/* ---------- online play with match codes, as a cps2recomp game does it --------------------------------
 * HOST: the game opens at once and shows a short code (K7Q-M2X) it was given by the match service. JOIN: the code
 * typed or pasted here; the service says which game it is for, and the game joins. The service only introduces
 * the two players (cps2recomp's online/ Worker, on OUR OWN address: online_service.txt beside the program, never
 * its author's). Without that file the direct codes above are used instead. */
std::string online_service()
{
    if (const char *t = getenv("ARCADERECOMP_ONLINE_SERVICE")) return t;   /* test */
    static std::string found;
    static Uint32 next = 0;        /* (looked for again while there is none: it may be put there meanwhile) */
    if (!found.empty() || (next && !SDL_TICKS_PASSED(SDL_GetTicks(), next))) return found;
    next = SDL_GetTicks() + 3000;
    if (!next) next = 1;
    if (FILE *f = fopen(ag::paths::service().c_str(), "r")) {
        char line[400];
        while (fgets(line, sizeof line, f)) {
            std::string t = line;
            while (!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' ' || t.back() == '/')) t.pop_back();
            while (!t.empty() && (t[0] == ' ' || (unsigned char)t[0] >= 0x80)) t.erase(0, 1);   /* (a BOM too) */
            t = ag::paths::service_line(t);
            if (t.rfind("https://", 0) == 0 || t.rfind("http://", 0) == 0) { found = t; break; }
        }
        fclose(f);
    }
    return found;
}

const char kCodeLetters[] = "23456789ABCDEFGHJKMNPQRSTUVWXYZ";   /* the service's: no 0, O, 1, I or L */
std::string g_join_code;       /* as typed: up to six of kCodeLetters */
std::future<std::string> g_lookup;
bool g_looking = false;

std::string code_said(const std::string &c) { return c.size() > 3 ? c.substr(0, 3) + "-" + c.substr(3) : c; }
/* a match code out of any text ("K7Q-M2X", "k7q m2x", "the code is K7QM2X"): "" if there is none */
std::string code_in(const std::string &text)
{
    std::string run;
    for (size_t i = 0; i <= text.size(); i++) {
        char c = i < text.size() ? (char)toupper((unsigned char)text[i]) : ' ';
        if (c && strchr(kCodeLetters, c)) { run += c; continue; }
        if ((c == '-' || c == ' ') && run.size() == 3 && i + 1 < text.size() && strchr(kCodeLetters, toupper((unsigned char)text[i + 1]))) continue;
        if (run.size() == 6) return run;
        run.clear();
    }
    return "";
}

/* started for a match with the service: Neo Geo by this program, a CPS game by its own */
static const char no_public_rooms[] = "Public rooms stand in a list that a match service keeps, and this copy of the launcher has none. A private match works without it.";
void online_start_with_service(const std::string &path, const std::string &join_code, bool listed=false)
{
    if (listed) {
        if (!join_code.empty() || online_service().empty()) { ui.say(no_public_rooms, 12000); return; }
        if (online_name().empty()) { online_name_page(); ui.say("SET YOUR NAME THEN HOST AGAIN"); return; }
    }
    Game g = game_copy(path);
    if (g.path.empty()) { ui.say("NO GAME CHOSEN"); return; }
    if (!g.need.empty()) { ui.say(upper(g.title) + " STILL NEEDS " + upper(g.need), 9000); return; }
    if (offline_only(g)) { ui.say("This game does not stay the same each time it is played, so it plays on this PC only."); return; }
    if (!looked_at(g, join_code.empty() ? "Checking the game first. Then it hosts by itself and shows the code." : "Checking the game first. Then it joins by itself.",
                   [join_code, listed](const std::string &key) { online_start_with_service(key, join_code, listed); })) return;
    if (!get_ready(g, [path, join_code, listed]() { online_start_with_service(path, join_code, listed); },
                   join_code.empty() ? "Getting the game ready first (a few minutes, only this once). Then it hosts by itself and shows the code."
                                     : "Getting the game ready first (a few minutes, only this once). Then it joins by itself.")) return;
    if (opened_first(g, [path, join_code, listed]() { online_start_with_service(path, join_code, listed); })) return;
    const int places = join_code.empty() ? host_places(g) : 0;   /* hosting: the match begins as a lobby with this many places */
    if (places && online_most_known(g) && places < g_cfg.net_players)
        ui.say("THIS GAME PLAYS ONLINE WITH UP TO " + std::to_string(places), 9000);   /* (and hosts for that many) */
    std::vector<std::string> extra;
    if (join_code.empty()) extra = { "--host", std::to_string(kHostPort) };
    else extra = { "--join", join_code };
    if (listed) extra.push_back("--net-list");
    extra.insert(extra.end(), { "--net-service", online_service(), "--net-forward", g_net_forward ? "on" : "off" });
    online::service_stop();
    plat_unsetenv("ARCADERECOMP_NET_LOCAL_PORT");
    if (neo(g) || g.sys == Sys::Other) {
        remove(online_result_file().c_str());
        extra.insert(extra.end(), { "--net-result", online_result_file(), "--net-delay", std::to_string(g_net_delay) });
        online_door_args(extra, listed);
        if (places) extra.push_back("--net-lobby");
        if (places > 2) extra.insert(extra.end(), { "--net-players", std::to_string(places) });
    } else {
        online_cps_room(extra, !listed, places ? online_most(g) : 0);
        if (places)   /* (a game without the choice stays at two) */
            extra.insert(extra.end(), { "--features", "online_players=" + std::to_string(places - 2) + (listed ? ",-online_unlisted" : "") });
    }
    launcher_log("online: %s %s with the match service", join_code.empty() ? "host" : "join", code_game(g).c_str());
    play(path, false, extra);
    g_online_game = g_game != nullptr;
}

/* HOST: with the service the game opens and shows the code; without it, the direct codes page */
void online_host(const std::string &path)
{
    if (online_service().empty()) { online_host_page(path); return; }
    online_start_with_service(path, "");
}

/* which game a code is for: asked of the service on another thread (online_poll takes the answer) */
std::string lookup_code, lookup_game;
bool lobby_poll();
void online_lookup(const std::string &code=g_join_code, const std::string &game_id={})
{
    if (g_looking) return;
    lookup_code=code;
    lookup_game=game_id;
    if (lookup_code.size() != 6) { ui.say("THE CODE HAS SIX LETTERS AND DIGITS, LIKE K7Q-M2X"); return; }
    g_looking = true;
    ui.say("ASKING ABOUT MATCH " + code_said(lookup_code) + "...", 9000);
    g_lookup = std::async(std::launch::async, [url = online_service() + "/v1/code/" + lookup_code]() {
        std::string body;
        if (launcher::run_program(std::filesystem::path(), { "-sS", "--max-time", "8", "-w", "\n%{http_code}", url }, &body) != 0) return std::string();
        return body;
    });
}
bool online_poll()
{
    if (g_looking && !lookup_game.empty() && !online_page_is("JOIN PUBLIC MATCH")) lookup_code.clear();
    if (online_direct_poll() || lobby_poll()) return true;
    if (!g_looking || !g_lookup.valid() || g_lookup.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    g_looking = false;
    std::string body = g_lookup.get();
    if (lookup_code.empty() || g_game) return true;
    size_t line = body.rfind('\n');
    int status = line == std::string::npos ? 0 : atoi(body.c_str() + line + 1);
    if (status == 0) { ui.say("NO ANSWER FROM THE MATCH SERVICE. CHECK YOUR INTERNET AND TRY AGAIN", 9000); return true; }
    if (status != 200 && !lookup_game.empty()) { ui.say("THIS MATCH IS NO LONGER OPEN"); return true; }
    if (status != 200) { ui.say("NO MATCH WITH THE CODE " + code_said(lookup_code) + ". ASK THE HOST FOR THE CODE THEIR GAME SHOWS NOW", 10000); return true; }
    body.resize(line);
    launcher::Json match;
    if (!launcher::JsonReader(body).read(match) || match["game"].text.empty() ||
        (!lookup_game.empty() && match["game"].text != lookup_game)) {
        ui.say("MATCH DETAILS CHANGED OR INVALID. TRY AGAIN"); return true;
    }
    const std::string id=match["game"].text;
    std::string path;
    {
        std::lock_guard<std::mutex> lk(g_mx);
        for (auto &g : g_games) {
            if (is_match(g, id)) { path = g.key(); break; }
        }
    }
    if (path.empty()) {
        const std::string low = lower(id);
        const bool neo = low.rfind("neogeo-", 0) == 0;
        ui.say(online_not_here(!neo, neo ? low.substr(7) : low, match["title"].text), 14000);
        return true;
    }
    if (!lookup_game.empty()) ui.pop();
    online_start_with_service(path, lookup_code);
    return true;
}

Row online_router_row();
Row online_delay_row()
{
    return neoui::choice("INPUT DELAY (NOT FOR CAPCOM GAMES)", { "0 FRAMES", "1 FRAME", "2 FRAMES", "3 FRAMES", "4 FRAMES" }, []() { return g_net_delay; },
                         [](int v) { g_net_delay = v; },
                         "for Neo Geo, other arcade and PlayStation games. if a match stutters, set it higher (both players). more: smoother on a slow line, your moves come a little later. arcade and PlayStation games measure the line and use more by themselves when it needs it");
}
void online_options_page()
{
    ui.push("ONLINE OPTIONS", []() {
        std::vector<Row> rows;
        rows.push_back(neoui::header("YOUR ROOM"));
        Row nm = neoui::page_row("MY NAME ONLINE", []() { online_name_page(); },
                                 "what the other player sees when you join. a short tag is added (ALI#7K2Q) so nobody can pass as you with your name alone");
        nm.value = []() { return online_name().empty() ? std::string("NOT SET") : upper(online_name()); };
        rows.push_back(nm);
        rows.push_back(neoui::choice("WHO MAY JOIN MY PRIVATE MATCH", { "ASK ME EACH TIME", "ANYONE WITH THE CODE", "FRIENDS IN, OTHERS ASK", "ONLY FRIENDS" },
                                     []() { return g_cfg.net_door; }, [](int v) { g_cfg.net_door = v; ngl::save_settings(g_cfg); },
                                     "a match is private: only someone you gave the code to can reach it. friends = people you have played with (the list below). during a match the game's Esc menu can remove the other player"));
        Row pp = neoui::page_row("PEOPLE I HAVE PLAYED WITH", []() { online_people_page(); }, "added by themselves after each match. take someone off, or add a friend by the name they tell you");
        pp.value = []() { return std::to_string(online_people().size()); };
        rows.push_back(pp);
        rows.push_back(neoui::choice("PLAYERS IN MY MATCH", { "2", "3", "4" }, []() { return std::clamp(g_cfg.net_players, 2, 4) - 2; },
                                     [](int v) { g_cfg.net_players = v + 2; ngl::save_settings(g_cfg); },
                                     "how many places your lobby opens with; you can open and close places there too. 3 or 4 only for a game made for that many (Cadillacs and Dinosaurs, Alien vs. Predator, Captain Commando ...; a game's options say how many). every friend types the same code. when the lobby is full you start the match. not with direct codes"));
        rows.push_back(neoui::header("CONNECTION"));
        rows.push_back(online_delay_row());
        rows.push_back(online_router_row());
        rows.push_back(neoui::info("MATCH SERVICE", online_service().empty() ? "NOT SET UP" : "READY"));
        rows.push_back(neoui::info("LAST MATCH'S MESSAGES", "USER/CACHE/.../ONLINE_LOG.TXT"));
        return rows;
    });
}
/* the ONLINE page: one page as in cps2recomp's launcher - the game and Host, the friend's code and Join. The code is
   typed on the keyboard or pasted; a long direct code (ARH-...) is understood there too */
std::string g_host_key;        /* the game to host */
std::vector<std::pair<std::string, std::string>> online_games()   /* title, key */
{
    std::vector<std::pair<std::string, std::string>> list;
    std::lock_guard<std::mutex> lk(g_mx);
    for (auto &g : g_games)
        if (counted(g) && !offline_only(g) && cart(g) && g.status != Status::Bad) list.push_back({ g.title, g.key() });
    std::sort(list.begin(), list.end());
    return list;
}
struct PublicMatch {
    std::string game, title, name, code, ping,waiting;
};
struct LobbyResult {
    bool ok = false;
    std::vector<PublicMatch> matches;
};
LobbyResult read_lobby(const std::string &body)
{
    launcher::Json root;
    if (body.size() > 1024*1024 || !launcher::JsonReader(body).read(root) ||
        root["matches"].type != launcher::Json::Type::Array) return {};
    LobbyResult result{true, {}};
    std::set<std::string> seen;
    for (const auto &m : root["matches"].items) {
        const auto &code = m["code"].text;
        const auto &game = m["game"].text;
        if (m["watching"].boolean || game.empty() || code.size()!=6 ||
            code.find_first_not_of(kCodeLetters)!=std::string::npos || !seen.insert(code).second) continue;
        auto clean = [](std::string s) {
            for (char &c : s) if ((unsigned char)c < 32) c=' ';
            return s;
        };
        auto title = clean(m["title"].text.empty() ? game : m["title"].text);
        auto ping = m["ping"].type == launcher::Json::Type::Number ? "~"+m["ping"].text+" ms" : "";
        std::string wait;
        if(m["waiting"].type==launcher::Json::Type::Number){
            long seconds=std::clamp(std::strtol(m["waiting"].text.c_str(),nullptr,10),0L,86400L);
            wait=seconds<60?"< 1 min":std::to_string(seconds/60)+" min";
        }
        result.matches.push_back({game,title,clean(m["name"].text),code,ping,wait});
    }
    return result;
}
std::future<LobbyResult> lobby_request;
LobbyResult lobby;
bool lobby_loaded = false;
Uint32 lobby_next = 0;
bool lobby_poll()
{
    const bool active = !g_game && online_page_is("PUBLIC LOBBY");
    if (lobby_request.valid()) {
        if (lobby_request.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return false;
        lobby = lobby_request.get();
        lobby_loaded = active;
        lobby_next = active ? SDL_GetTicks()+5000 : 0;
        return active;
    }
    if (!active) { lobby_loaded=false; lobby_next=0; return false; }
    if (lobby_next && !SDL_TICKS_PASSED(SDL_GetTicks(),lobby_next)) return false;
    auto service=online_service();
    if (service.empty()) return false;
    lobby_request=std::async(std::launch::async,[service]() -> LobbyResult {
        std::string body;
        auto url=service+"/v1/lobby?protocol="+std::to_string(port::Netplay::kProtocol);
        if (launcher::run_program(std::filesystem::path(),{"-sS","--max-time","8","-w","\n%{http_code}",url},&body)!=0 ||
            body.size()<4 || body.compare(body.size()-4,4,"\n200")!=0) return {};
        body.resize(body.size()-4);
        return read_lobby(body);
    });
    return true;
}
const char public_notice[] = "Your name and game will be listed. Anyone can join without approval. Direct connections may reveal your IP address.";
/* Wii and GameCube games: only Dolphin itself plays them online, in its own window. It opens with everything filled in */
void dolphin_online(const std::string &path)
{
    ui.push("ONLINE WITH DOLPHIN", [path]() {
        std::vector<Row> rows;
        rows.push_back(neoui::action("OPEN DOLPHIN", [path]() {
            if (online_name().empty()) { online_name_page(); ui.say("SET YOUR NAME, THEN OPEN DOLPHIN AGAIN"); return; }
            play(path, false, { "--online-window" });
        }, "Its own window opens. Your name, your games and your controllers are ready in it."));
        rows.push_back(neoui::header("HOST A MATCH"));
        rows.push_back(neoui::info("1. IN DOLPHIN'S MENU", "TOOLS, START NETPLAY, HOST"));
        rows.push_back(neoui::info("2. CLICK THE GAME", "THEN HOST"));
        rows.push_back(neoui::info("3. COPY THE ROOM ID", "SEND IT TO YOUR FRIEND"));
        rows.push_back(neoui::info("4. WHEN YOUR FRIEND IS IN THE LIST", "START"));
        rows.push_back(neoui::header("JOIN A MATCH"));
        rows.push_back(neoui::info("1. IN DOLPHIN'S MENU", "TOOLS, START NETPLAY, CONNECT"));
        rows.push_back(neoui::info("2. PASTE THE CODE AS HOST CODE", "THEN CONNECT"));
        return rows;
    });
}
void host_choice(const std::string &key)
{
    ui.push("HOST MATCH",[key](){
        std::vector<Row> rows;
        rows.push_back(neoui::action("PRIVATE MATCH",[key](){online_host(key);},"Only people who have your code can ask to join."));
        rows.push_back(neoui::action("PUBLIC MATCH",[key](){online_start_with_service(key,"",true);},online_service().empty()?no_public_rooms:public_notice));
        rows.push_back(neoui::page_row("HOW IT WORKS",[](){guides_page("online");},"What goes over the line, what the match service does, and games with an online mode of their own."));
        return rows;
    });
}
bool visible_room(const PublicMatch &m){
    return (roomFilter.empty() || m.game==roomFilter) && roomSearch.accepts(m.title+" "+m.name);
}
void public_page()
{
    roomSearch={};roomFilter.clear();
    ui.push("PUBLIC LOBBY",[](){
        std::vector<Row> rows;
        if (online_service().empty()) {
            rows.push_back(neoui::action("MATCH SERVICE NOT CONFIGURED",[](){ui.pop();},"This copy of the launcher has no match service address, so there are no public rooms. You can still play with a friend: open Private match and send a direct code."));
            return rows;
        }
        rows.push_back(neoui::page_row("HOST PUBLIC MATCH",[](){
            ui.push("CHOOSE PUBLIC GAME",[](){
                std::vector<Row> games;
                games.push_back(neoui::choice("PLAYERS",{"2","3","4"},[](){return std::clamp(g_cfg.net_players,2,4)-2;},
                    [](int v){g_cfg.net_players=v+2;ngl::save_settings(g_cfg);},"How many places your lobby opens with, limited to what each game can take. You can open and close places in the lobby too."));
                for (auto &game : online_games())
                    games.push_back(neoui::action(game.first,[key=game.second](){online_start_with_service(key,"",true);},public_notice));
                if (games.size()==1) games.push_back(neoui::header("NO GAME HERE PLAYS ONLINE YET"));
                return games;
            });
        },public_notice));
        rows.push_back(neoui::action("REFRESH",[](){lobby_next=0;},"Open matches refresh automatically every five seconds."));
        if (!lobby_loaded) rows.push_back(neoui::header("CHECKING FOR MATCHES..."));
        else if (!lobby.ok) rows.push_back(neoui::header("LOBBY UNAVAILABLE - RETRYING"));
        else if (lobby.matches.empty()) rows.push_back(neoui::header("NO OPEN MATCHES"));
        else {
            rows.push_back(neoui::header("OPEN MATCHES"));
            for (const auto &m : lobby.matches) if(visible_room(m)){
                Row row=neoui::action(m.title+"  /  "+m.name,[m](){
                    ui.push("JOIN PUBLIC MATCH",[m](){
                        std::vector<Row> options;
                        options.push_back(neoui::info("GAME",m.title));
                        options.push_back(neoui::info("HOST",m.name));
                        options.push_back(neoui::action("JOIN",[m](){
                            if (!g_looking) online_lookup(m.code,m.game);
                        },"Direct connections may reveal your IP address. A compatible local game is required."));
                        return options;
                    });
                },"Review this match before joining. Ping is an estimate.");
                row.value=[m](){return m.ping.empty()?std::string("Join"):m.ping+"   Join";};
                rows.push_back(row);
            }
        }
        return rows;
    });
}

// Short-code mode: game, players, access, host, then the code and join action.
constexpr int privateJoinRow=7;
void online_paste()
{
    const std::string clip = clipboard_text();
    if (clip.find("ARH-") != std::string::npos) { online_join_page(); return; }   /* (takes the code from the clipboard) */
    const std::string c = code_in(clip);
    if (c.empty()) { ui.say("NO MATCH CODE ON THE CLIPBOARD"); return; }
    g_join_code = c;
    ui.pages.back().sel=privateJoinRow;
    ui.say("CODE PASTED: " + code_said(c) + ". NOW PRESS JOIN");
}
void online_page()
{
    auto choose = [](bool from_library) {
        auto list = online_games();
        const std::string chosen = selected_path();
        auto in = [&](const std::string &k) { for (auto &x : list) if (x.second == k) return true; return false; };
        if (from_library && in(chosen)) g_host_key = chosen;       /* the game chosen in the library */
        else if (!in(g_host_key)) g_host_key = in(chosen) ? chosen : list.empty() ? "" : list[0].second;
    };
    choose(true);
    ui.push("ONLINE", [choose]() {
        choose(false);                                             /* (games found while the page is open) */
        std::vector<Row> rows;
        const bool service = !online_service().empty();
        Game g = game_copy(g_host_key);
        rows.push_back(neoui::header("HOST A PRIVATE MATCH"));
        Row gm = neoui::page_row("GAME", []() { online_pick_host_page(); }, "left and right: the next game. OK: the whole list");
        gm.value = [title = g.title]() { return title.empty() ? std::string(g_scan.valid() ? "LOOKING FOR YOUR GAMES..." : "ADD A GAME FIRST") : neoui::fit(title, 34); };
        gm.change = [](int d) {
            auto list = online_games();
            if (list.empty()) return;
            size_t at = 0;
            for (size_t i = 0; i < list.size(); i++) if (list[i].second == g_host_key) at = i;
            g_host_key = list[(at + list.size() + (size_t)(d < 0 ? -1 : 1)) % list.size()].second;
        };
        rows.push_back(gm);
        if(service){
            int limit=online_most(g);
            rows.push_back(neoui::number("PLAYERS",[g](){return std::to_string(host_places(g));},
                [g,limit](int d){
                    int current=host_places(g);
                    int next=std::clamp(current+d,2,limit);
                    if(next==current){if(limit==2)ui.say("THIS GAME SUPPORTS TWO PLAYERS");return;}
                    g_host_places[g.key()]=next;
                    if(online_most_known(g)){g_cfg.net_players=next;ngl::save_settings(g_cfg);}
                },limit==2?"This game plays online with two players."
                 :online_most_known(g)?"How many places your lobby opens with. You can open and close places there too."
                 :"3 or 4 only for a game made for that many. You can open and close places in the lobby too."));
        }
        const bool waiting = !g_host_key.empty() && play_after_translation == g_host_key && g_when_ready;
        const bool cannot_ask = g.sys == Sys::CPS && !g.path.empty() && g_cfg.net_door != 1 && !cps_has_our_change(cps_code(g));
        const bool has_lobby = g.sys != Sys::CPS || cps_program_has(cps_code(g), "ARCADERECOMP_NET_LOBBY");
        Row ho = neoui::action("HOST THIS GAME", []() {
            if (g_host_key.empty()) { ui.say(g_scan.valid() ? "STILL LOOKING FOR YOUR GAMES. TRY AGAIN IN A MOMENT" : "No game here plays online yet. Add one with the button Add games in the Library. Games whose online play is not tested yet cannot be hosted."); return; }
            online_host(g_host_key);
        }, !service ? "Makes a code for your friend. They send one back, and the match starts"
           : g.status != Status::Native && !g.path.empty() ? "the launcher gets the game ready first (a few minutes, only once), then it opens and shows the code for your friend"
           : cannot_ask ? "the game opens and shows a code to give your friend. this game's program cannot ask you first: anyone with the code comes in"
           : has_lobby ? "Your lobby opens with a short code, like K7Q-M2X, for your friends. You see who wants to join, let them in, and start the match when everyone is there"
           : "the game opens and shows a short code, like K7Q-M2X, to give your friend");
        if (waiting) { ho.value = []() { return std::string("GETTING READY, THEN IT HOSTS"); }; ho.value_col = neoui::COL_ORANGE; }
        if (service)
            rows.push_back(neoui::choice("WHO MAY JOIN", { "ASK ME EACH TIME", "ANYONE WITH THE CODE", "FRIENDS IN, OTHERS ASK", "ONLY FRIENDS" },
                                         []() { return g_cfg.net_door; }, [](int v) { g_cfg.net_door = v; ngl::save_settings(g_cfg); },
                                         "only someone you gave the code to can reach your match. friends = people you have played with"));
        rows.push_back(ho);
        rows.push_back(neoui::header("JOIN WITH A CODE"));
        if (service) {
            Row code = neoui::action("THE CODE", []() { online_paste(); },
                                     "type it on the keyboard (Backspace takes a letter away), or copy it in your chat and press here to paste it");
            code.value = []() { return g_join_code.empty() ? std::string("___-___") : code_said(g_join_code + std::string(6 - g_join_code.size(), '_')); };
            code.value_col = neoui::COL_GREEN;
            rows.push_back(code);
            rows.push_back(neoui::action("JOIN", []() { online_lookup(); }, "the game is found from the code and joins the match"));
        } else rows.push_back(neoui::page_row("JOIN WITH THE CODE", []() { online_join_page(); }, "copy the code your friend sent (ARH-...), then open this: it is taken by itself"));
        rows.push_back(neoui::header("MORE"));
        Row nm = neoui::page_row("MY NAME", []() { online_name_page(); }, "what the other player sees when you join");
        nm.value = []() { return online_name().empty() ? std::string("NOT SET") : upper(online_name()); };
        rows.push_back(nm);
        rows.push_back(neoui::page_row("ONLINE OPTIONS", []() { online_options_page(); }, "how many players, people I have played with, input delay, the router"));
        if (service) rows.push_back(neoui::page_row("DIRECT CODES", []() {
            ui.push("ONLINE: DIRECT CODES", []() {
                std::vector<Row> r;
                r.push_back(neoui::page_row("HOST " + upper(game_copy(g_host_key).title), []() { if (!g_host_key.empty()) online_host_page(g_host_key); }, "you and your friend send each other long codes"));
                r.push_back(neoui::page_row("JOIN", []() { online_join_page(); }, "copy the code your friend sent (ARH-...) first"));
                return r;
            });
        }, "only when the match service does not answer: long codes both players send each other"));
        else {
            Row sc = neoui::info("SHORT CODES (K7Q-M2X)", "NOT SET UP YET");
            sc.value_col = neoui::COL_ORANGE;
            rows.push_back(sc);
        }
        return rows;
    }, nullptr, "A:OK  B:BACK  KEYS:TYPE THE CODE");
}
/* the Online page with the code in front */
void online_join()
{
    if (ui.pages.size() > 1) { pop_to(1); ui.pages.reserve(8); }
    online_page();
    Page &pg = ui.pages.back();
    const std::vector<Row> rows = pg.build();
    for (size_t i = 0; i < rows.size(); i++) if (rows[i].label == "THE CODE" || rows[i].label == "JOIN WITH THE CODE") pg.sel = (int)i;
}
/* ---- the room: this player's name, who may join, the people played with -------------------------------- */
std::string online_people_file() { return ag::paths::people(); }
std::vector<std::string> online_people()
{
    std::vector<std::string> out;
    if (FILE *f = fopen(online_people_file().c_str(), "r")) {
        char line[128];
        while (fgets(line, sizeof line, f)) {
            std::string one(line);
            while (!one.empty() && (one.back() == '\n' || one.back() == '\r' || one.back() == ' ')) one.pop_back();
            if (!one.empty() && out.size() < 200) out.push_back(one);
        }
        fclose(f);
    }
    return out;
}
void online_people_write(const std::vector<std::string> &people)
{
    mkdirs(ngl::config_dir());
    if (FILE *f = fopen(online_people_file().c_str(), "w")) {
        for (auto &p : people) fprintf(f, "%s\n", p.c_str());
        fclose(f);
    }
}
/* this player's name as the others see it, "Ali#7K2Q" ("" if none set). The tag is made once and kept */
std::string online_name()
{
    if (g_cfg.net_name.empty()) return "";
    if (g_cfg.net_tag.size() != 4) {
        std::random_device rd;
        g_cfg.net_tag.clear();
        for (int i = 0; i < 4; i++) g_cfg.net_tag += kCodeLetters[rd() % (sizeof kCodeLetters - 1)];
        ngl::save_settings(g_cfg);
    }
    return g_cfg.net_name + "#" + g_cfg.net_tag;
}
/* the room for a CPS game (its port/host_say.cpp reads the environment the game is started with): with the match
   service the room's rules; with direct codes, where the two players swapped codes themselves, nobody is asked */
void online_cps_room(std::vector<std::string> &extra, bool rules, int lobby)
{
    static const char *const door[] = { "ask", "open", "known", "only" };
    SDL_setenv("ARCADERECOMP_NET_LOBBY", std::to_string(lobby).c_str(), 1);   /* hosting: a lobby, for at most this many */
    SDL_setenv("ARCADERECOMP_NET_DOOR", rules ? door[std::clamp(g_cfg.net_door, 0, 3)] : "open", 1);
    SDL_setenv("ARCADERECOMP_NET_KNOWN", online_people_file().c_str(), 1);
    if (!online_name().empty()) extra.insert(extra.end(), { "--net-name", online_name() });
}
/* ... and for a game played alone, from whose own menu a match can be hosted */
void online_cps_alone()
{
    std::vector<std::string> no_words;
    online_cps_room(no_words, true, 0);
    SDL_setenv("ARCADERECOMP_NET_NAME", online_name().c_str(), 1);
}
void online_door_args(std::vector<std::string> &extra, bool listed)
{
    static const char *const door[] = { "ask", "open", "known", "only" };
    extra.insert(extra.end(), { "--net-door", listed ? "open" : door[std::clamp(g_cfg.net_door, 0, 3)], "--net-known", online_people_file() });
    if (!online_name().empty()) extra.insert(extra.end(), { "--net-name", online_name() });
}
/* a line of text typed on a page (the name, a friend's name): the page it belongs to, what is typed so far */
size_t g_type_depth = 0;
std::string g_typed;
size_t g_type_most = 10;
bool g_type_tag = false;       /* a # may be typed (a friend's whole name, ALI#7K2Q) */
bool online_type_key(const SDL_Event &e)
{
    if (!g_type_depth || ui.pages.size() != g_type_depth || (!online_page_is("ADD A FRIEND") && !online_page_is("MY NAME ONLINE"))) { if (ui.pages.size() < g_type_depth) g_type_depth = 0; return false; }
    if (e.type != SDL_KEYDOWN) return false;
    SDL_Keycode k = e.key.keysym.sym;
    const bool shift = (e.key.keysym.mod & KMOD_SHIFT) != 0;
    if (e.key.keysym.mod & (KMOD_CTRL | KMOD_ALT)) return false;
    if (k == SDLK_BACKSPACE) { if (!g_typed.empty()) g_typed.pop_back(); return true; }
    if (k >= SDLK_KP_1 && k <= SDLK_KP_9) k = SDLK_1 + (k - SDLK_KP_1);
    if (k == SDLK_KP_0) k = SDLK_0;
    char c = 0;
    if (g_type_tag && (k == SDLK_HASH || (k == SDLK_3 && shift))) c = '#';
    else if (k < 128 && isalnum((int)k)) c = (shift || g_typed.empty() || g_type_tag) ? (char)toupper((int)k) : (char)k;
    else if (k == SDLK_MINUS || k == SDLK_PERIOD) c = (char)k;
    else return false;
    if (g_typed.size() < g_type_most) g_typed += c;
    return true;
}
void online_name_page()
{
    g_typed = g_cfg.net_name;
    g_type_most = 10;
    g_type_tag = false;
    ui.push("MY NAME ONLINE", []() {
        std::vector<Row> rows;
        rows.push_back(neoui::header("TYPE YOUR NAME ON THE KEYBOARD"));
        Row nm = neoui::info("NAME", "");
        nm.value = []() { return (g_typed.empty() ? std::string("") : g_typed) + "_"; };
        nm.value_col = neoui::COL_GREEN;
        rows.push_back(nm);
        rows.push_back(neoui::action("SAVE", []() {
            g_cfg.net_name = g_typed;
            ngl::save_settings(g_cfg);
            ui.say(g_typed.empty() ? "NO NAME: THE OTHER PLAYER SEES 'A PLAYER'" : "SAVED. OTHERS SEE YOU AS " + upper(online_name()), 9000);
            ui.pop();
        }, "up to 10 letters and digits. Backspace takes a letter away"));
        if (!g_cfg.net_name.empty() && g_cfg.net_tag.size() == 4)
            rows.push_back(neoui::info("OTHERS SEE YOU AS", upper(g_cfg.net_name + "#" + g_cfg.net_tag)));
        return rows;
    }, nullptr, "A:OK  B:BACK  KEYS:TYPE");
    g_type_depth = ui.pages.size();
}
void copy_player_id(){
    auto name=online_name();
    if(name.empty()){ui.say("SET A NAME FIRST");return;}
    ui.say(plat_clipboard_set(name.c_str())==0?"PLAYER ID COPIED":"COULD NOT COPY PLAYER ID");
}
void online_people_page()
{
    friendSearch={};
    ui.push("FRIENDS", []() {
        std::vector<Row> rows;
        rows.push_back(neoui::page_row("ADD A FRIEND BY NAME", []() {
            g_typed.clear();
            g_type_most = 15;
            g_type_tag = true;
            ui.push("ADD A FRIEND", []() {
                std::vector<Row> r;
                r.push_back(neoui::header("TYPE THE NAME YOUR FRIEND SEES IN THEIR LAUNCHER, LIKE ALI#7K2Q"));
                Row nm = neoui::info("NAME", "");
                nm.value = []() { return g_typed + "_"; };
                nm.value_col = neoui::COL_GREEN;
                r.push_back(nm);
                r.push_back(neoui::action("ADD", []() {
                    size_t at = g_typed.find('#');
                    if (at == std::string::npos || at == 0 || g_typed.size() - at != 5) { ui.say("THE NAME NEEDS ITS TAG: A # AND FOUR LETTERS OR DIGITS, LIKE ALI#7K2Q", 9000); return; }
                    auto people = online_people();
                    for (auto &p : people) if (lower(p) == lower(g_typed)) { ui.say("ALREADY ON YOUR LIST"); ui.pop(); return; }
                    people.push_back(g_typed);
                    online_people_write(people);
                    ui.say(upper(g_typed) + " ADDED");
                    ui.pop();
                }, "their name is in their launcher: AG Settings > Online options > My name online"));
                r.push_back(neoui::action("Paste ID",[](){
                    auto id=neoui::trim(clipboard_text());
                    auto hash=id.find('#');
                    if(id.size()>15 || !hash || hash==std::string::npos || hash+5!=id.size() ||
                       id.find('#',hash+1)!=std::string::npos ||
                       id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-#")!=std::string::npos){
                        ui.say("COPY A FULL PLAYER ID SUCH AS ALI#7K2Q");return;
                    }
                    g_typed=id;ui.pages.back().sel=2;
                }));
                return r;
            }, nullptr, "A:OK  B:BACK  KEYS:TYPE");
            g_type_depth = ui.pages.size();
        }, "for a friend you have not played with yet"));
        rows.push_back(neoui::action("Copy player ID",copy_player_id));
        rows.push_back(neoui::header("FRIENDS"));
        for (const auto &p : online_people())if(friendSearch.accepts(p))
            rows.push_back(neoui::action(p,[p](){
                ui.push("REMOVE FRIEND?",[p](){
                    return std::vector<Row>{neoui::action("Cancel",[](){ui.pop();}),
                        neoui::action("Remove "+p,[p](){
                            auto all=online_people();
                            all.erase(std::remove(all.begin(),all.end(),p),all.end());
                            online_people_write(all);
                            ui.pop();
                            ui.say("FRIEND REMOVED");
                        },"This player will no longer have friend access to private matches.")};
                });
            }));
        return rows;
    });
}

/* a key while the Online page is in front: true if it was a letter of the friend's code */
bool online_code_key(const SDL_Event &e)
{
    if (e.type != SDL_KEYDOWN || !online_page_is("ONLINE") || online_service().empty()) return false;
    SDL_Keycode k = e.key.keysym.sym;
    if (k == SDLK_v && (e.key.keysym.mod & KMOD_CTRL)) {
        std::string c = code_in(clipboard_text());
        if (clipboard_text().find("ARH-") != std::string::npos) online_join_page();
        else if (c.empty()) ui.say("NO MATCH CODE IN WHAT YOU COPIED");
        else {g_join_code = c; ui.pages.back().sel=privateJoinRow;}
        return true;
    }
    if (k == SDLK_BACKSPACE && !g_join_code.empty()) { g_join_code.pop_back(); ui.pages.back().sel=privateJoinRow; return true; }
    if (k >= SDLK_KP_1 && k <= SDLK_KP_9) k = SDLK_1 + (k - SDLK_KP_1);
    if (k < 128 && isalnum((int)k) && !(e.key.keysym.mod & (KMOD_CTRL | KMOD_ALT))) {
        char c = (char)toupper((int)k);
        if (!strchr(kCodeLetters, c)) { ui.say(std::string("CODES HAVE NO ") + (c == '0' ? "0" : c == '1' ? "1" : std::string(1, c)) + " IN THEM"); return true; }
        if (g_join_code.size() < 6) g_join_code += c;
        ui.pages.back().sel=privateJoinRow;
        return true;
    }
    return false;
}

/* which game to host: the Online page's list */
void online_pick_host_page()
{
    ui.push("HOST A MATCH: WHICH GAME?", []() {
        std::vector<Row> rows;
        for (auto &[title, path] : online_games())
            rows.push_back(neoui::action(neoui::fit(upper(title), 40), [path = path]() { g_host_key = path; ui.pop(); }, "chooses it for your match"));
        if (rows.empty()) rows.push_back(neoui::info("NO GAMES YET", "LIBRARY > + ADD GAMES"));
        return rows;
    });
    auto list = online_games();
    for (size_t i = 0; i < list.size(); i++) if (list[i].second == g_host_key) ui.pages.back().sel = (int)i;
}

std::string play_time_text(long long s);

void edit_profile();
void profile_page()
{
    ui.push("PROFILE", []() {
        std::vector<Row> rows;
        rows.push_back(neoui::page_row("Edit profile", []() { edit_profile(); }));
        rows.push_back(neoui::page_row("Friends", []() { online_people_page(); }));
        rows.push_back(neoui::page_row("Online options", []() { online_options_page(); }));
        rows.push_back(neoui::action("Back", []() { ui.pop(); }));
        return rows;
    });
}

void main_menu_page()
{
    ui.push("MAIN MENU", []() {
        std::vector<Row> rows;
        rows.push_back(neoui::action("RESCAN FOLDERS", []() { look_again(); }));
        rows.push_back(neoui::action("OPEN THE GAMES FOLDER", []() { SDL_OpenURL(("file:///" + games_folder()).c_str()); }, "game files pasted there show up in the library by themselves"));
        rows.push_back(neoui::action("GET ALL GAMES READY", []() {
            std::vector<std::string> paths;
            { std::lock_guard<std::mutex> lk(g_mx); for (auto &g : g_games) if (!g.dup && (g.status == Status::Untranslated || g.status == Status::Unknown || g.status == Status::Failed || g.status == Status::Outdated)) paths.push_back(g.key()); }
            for (auto &p : paths) enqueue(p);
            ui.say(paths.empty() ? "Every game is ready" : paths.size() == 1 ? "1 game gets ready now" : std::to_string(paths.size()) + " games get ready now, one after another");
        }, "also the ones that you stopped, and the ones that could not be made ready"));
        rows.push_back(neoui::page_row("UPDATES", []() { updates_page(); }));
        rows.push_back(neoui::action("BACK TO THE GAMES", []() { ui.pop(); }));
        rows.push_back(neoui::page_row("PUBLIC LOBBY", [](){pop_to(1); public_page();}, "find an open match or host one"));
        rows.push_back(neoui::page_row("PRIVATE MATCH", []() { pop_to(1); online_page(); }, "play with a friend over the internet"));
        rows.push_back(neoui::page_row("PROFILE", []() { profile_page(); }));
        rows.push_back(neoui::page_row("FRIENDS", []() { online_people_page(); }));
        rows.push_back(neoui::page_row("SETTINGS", []() { settings_page(); }));
        rows.push_back(neoui::action("QUIT LAUNCHER", []() {
            ui.push("QUIT LAUNCHER?",[](){
                return std::vector<Row>{neoui::action("Cancel",[](){ui.pop();}),
                    neoui::action("Quit launcher",[](){g_quit=true;},"A game that is getting ready goes on by itself.")};
            },[](int key,int){
                if(key!=neoui::K_LEFT && key!=neoui::K_RIGHT)return false;
                ui.pages.back().sel=key==neoui::K_RIGHT?1:0;
                return true;
            });
        }));
        return rows;
    }, [](int key,int sel){
        if(key==neoui::K_START){ui.pop();return true;}
        if(sel<0 || sel>10)return false;
        const int up[]={0,1,0,1,2,2,3,4,5,6,9};
        const int down[]={2,3,4,6,7,8,9,10,10,10,10};
        int &cursor=ui.pages.back().sel;
        if(key==neoui::K_UP)cursor=up[sel];
        else if(key==neoui::K_DOWN)cursor=down[sel];
        else if(key==neoui::K_LEFT)cursor=std::max(0,sel-1);
        else if(key==neoui::K_RIGHT)cursor=std::min(10,sel+1);
        else return false;
        return true;
    });
}

/* ---- the guide (ag_guide.h) ----
   A list of all kinds of games, and beside it what to add for the chosen one, how, and what else it needs. draw_shell() draws it */
static std::vector<ag::guide::Page> g_guides;
static float g_guide_down = 0, g_guide_more = 0;   /* how far its text is moved, and how far it can be */
static void guides_fresh()
{
    static Uint32 made = 0;
    if (!g_guides.empty() && SDL_GetTicks() - made < 2000) return;   /* (a system file may have come meanwhile) */
    g_guides = ag::guide::pages();
    made = SDL_GetTicks();
#ifdef AG_CPS_PILOT
    for (auto &g : g_guides) if (g.id == "cps") {   /* which of them play online, as the launcher itself knows it */
        std::vector<std::string> names;
        for (const auto &t : ag::pilot::titles) if (t.online) if (const auto *n = cps_name(t.id)) names.push_back(std::string(n->title) + (t.players > 2 ? " (up to " + std::to_string(t.players) + ")" : ""));
        std::sort(names.begin(), names.end());
        std::string all;
        for (size_t i = 0; i < names.size(); i++) all += (!i ? "" : i + 1 < names.size() ? ", " : " and ") + names[i];
        g.online = all.empty() ? "" : all + ". Every other one is tried by itself the first time you host or join with it, and plays online for two when it passes.";
    }
#endif
}
/* whose page a game's is: "neogeo", "cps", "ps2" */
static std::string guide_of(const Game &g) { return neo(g) ? "neogeo" : g.sys == Sys::CPS ? "cps" : ag::guide::of(g.engine); }
void guides_page(const std::string &at)
{
    guides_fresh();
    ui.push("GUIDES", []() {
        std::vector<Row> rows;
        std::string group;
        for (const auto &g : g_guides) {
            if (g.group != group) rows.push_back(neoui::header(group = g.group));
            rows.push_back(neoui::action(g.name, []() { ui.pages.back().focus = { true, focus::BODY, "do 0", ImVec2() }; }));   /* (to its buttons) */
        }
        return rows;
    });
    const auto rows = ui.pages.back().build();
    for (const auto &g : g_guides) if (g.id == at) for (size_t i = 0; i < rows.size(); i++) if (rows[i].label == g.name) ui.pages.back().sel = (int)i;
}
/* every game a list names: its title and its ZIP */
static void guide_list(const char *title, std::vector<std::pair<std::string, std::string>> names)
{
    ui.push(title, [names]() {
        std::vector<Row> rows;
        for (const auto &n : names) { rows.push_back(neoui::info(n.first, n.second)); rows.back().exact = true; }
        return rows;
    });
}
struct GuideDoes { std::string label; std::function<void()> go; };
static std::vector<GuideDoes> guide_does(const ag::guide::Page &g)
{
    if (g.id == "online") return { { "Private match", []() { open_tab(1); } }, { "Public rooms", []() { open_tab(6); } } };
    if (g.id == "controllers") return { { "Controllers and keyboards", []() { controls::open_players(ui, g_cfg.devices, devices_changed); } } };
    std::vector<GuideDoes> all = { { g.id == "bios" ? "+ Add a system file" : "+ Add games", []() { add_files_dialog(); } } };
    if (g.id == "start" || g.id == "scummvm") all.push_back({ "Add folder", []() { add_games_dialog(); } });
#ifdef AG_CPS_PILOT
    if (g.id == "cps") all.push_back({ "Which games", []() {
        std::vector<std::pair<std::string, std::string>> names;
        for (const auto &t : ag::pilot::titles) if (const auto *n = cps_name(t.id)) names.emplace_back(n->title, std::string(n->set) + ".zip");
        std::sort(names.begin(), names.end());
        guide_list("CAPCOM GAMES", names);
    } });
#endif
    if (g.id == "naomi") all.push_back({ "Which games", []() { guide_list("NAOMI AND ATOMISWAVE GAMES", ag::engines::arcade_games("naomi")); } });
    if (g.buttons == "neogeo") all.push_back({ "Keys and buttons", []() { controls::open(ui, controls::neo_geo(g_cfg.input, []() { save_settings(); })); } });
    else if (const auto *k = ag::buttons::find(g.buttons)) all.push_back({ "Keys and buttons", [k]() { controls::open(ui, controls::machine(*k, "", []() {})); } });
    return all;
}

/* the game's soft DIPs (read from its ROM) and region */
void game_settings_page(const std::string &path)
{
    Game g = game_copy(path);
    auto gs = std::make_shared<GameSettings>(load_game_settings(g));
    auto di = std::make_shared<DipInfo>();
    auto region_loaded = std::make_shared<int>(-1);
    ui.push("GAME SETTINGS", [g, gs, di, region_loaded]() {
        int eff = gs->region >= 0 ? gs->region : g_cfg.region;
        if (*region_loaded != eff) { *di = read_dips(g, eff); *region_loaded = eff; }
        std::vector<Row> rows;
        rows.push_back(neoui::choice("REGION", { "DEFAULT", "JAPAN", "USA", "EUROPE" }, [gs]() { return gs->region + 1; },
                                     [g, gs](int v) { gs->region = v - 1; save_game_settings(g, *gs); }, "language, texts and censorship"));
        rows.push_back(neoui::choice("PICTURE WIDTH", { "GLOBAL", "AUTO", "304 PIXELS", "320 PIXELS" },
                                     [gs]() { return gs->picture_width + 1; },
                                     [g, gs](int v) { gs->picture_width = v - 1; save_game_settings(g, *gs); }));
        rows.push_back(neoui::choice("CPU SPEED", ngl::cpu_speed_names(), [gs]() { return ngl::cpu_speed_index(gs->cpu_speed); },
                                     [g, gs](int v) { gs->cpu_speed = ngl::cpu_speed_values()[(size_t)v]; save_game_settings(g, *gs); },
                                     "overclock against slowdown; not as on the hardware"));
        if (g.four_player == 1)
            rows.push_back(neoui::info("SYSTEM", "ARCADE (4 PLAYERS)"));
        else if (g.sys == Sys::AES)
            /* shown: the game's own choice, else the launcher setting; a choice equal to the launcher setting is
               not stored, so the game keeps following it */
            rows.push_back(neoui::choice("SYSTEM", { "HOME (AES)", "ARCADE (MVS)" },
                                         [gs]() { return gs->system >= 0 ? gs->system : (g_cfg.mvs ? 1 : 0); },
                                         [g, gs](int v) { gs->system = v == (g_cfg.mvs ? 1 : 0) ? -1 : v; save_game_settings(g, *gs); },
                                         "home console or arcade board (coins, credits, attract mode)"));
        if (di->opts.empty() && di->counts.empty()) rows.push_back(neoui::header("NO SOFT DIP SETTINGS"));
        for (auto &c : di->counts) {
            DipCount cc = c;
            rows.push_back(neoui::number(upper(c.label), [gs, cc]() { return std::to_string(gs->count[cc.index] >= 0 ? gs->count[cc.index] : cc.def); },
                                         [g, gs, cc](int d) { int v = gs->count[cc.index] >= 0 ? gs->count[cc.index] : cc.def;
                                             gs->count[cc.index] = std::clamp(v + d, 0, 99); save_game_settings(g, *gs); }));
        }
        for (auto &o : di->opts) {
            DipOpt op = o;
            Row r = neoui::number(upper(op.label), [gs, op]() {
                int v = gs->dip[op.index] >= 0 ? gs->dip[op.index] : op.def;
                if (v >= (int)op.choices.size()) v = op.def;
                return upper(neoui::trim(op.choices[(size_t)v]));
            }, [g, gs, op](int d) {
                int n = (int)op.choices.size(), v = gs->dip[op.index] >= 0 ? gs->dip[op.index] : op.def;
                v = ((v + d) % n + n) % n;
                gs->dip[op.index] = v == op.def ? -1 : v;
                save_game_settings(g, *gs);
            }, "game setting (soft DIP), saved immediately");
            r.kind = neoui::ROW_CHOICE;
            r.names = std::make_shared<std::vector<std::string>>();
            for (auto &c : op.choices) r.names->push_back(upper(neoui::trim(c)));
            r.index = [gs, op]() { int v = gs->dip[op.index] >= 0 ? gs->dip[op.index] : op.def; return v >= (int)op.choices.size() ? op.def : v; };
            rows.push_back(r);
        }
        rows.push_back(neoui::action("RESET TO DEFAULTS", [g, gs]() {
            GameSettings fresh; fresh.favourite = gs->favourite; fresh.shader_mode = gs->shader_mode; fresh.shader = gs->shader; fresh.shader_params = gs->shader_params;
            fresh.input = gs->input;
            *gs = fresh; save_game_settings(g, *gs);
        }));
        return rows;
    });
}

std::string play_time_text(long long s)
{
    if (s <= 0) return "NONE";
    if (s < 60) return "UNDER 1 MIN";
    char b[48];
    if (s < 3600) snprintf(b, sizeof b, "%lld MIN", s / 60);
    else snprintf(b, sizeof b, "%lld H %02lld MIN", s / 3600, s / 60 % 60);
    return b;
}

std::string last_played_text(long long t)
{
    if (t <= 0) return "NEVER";
    time_t tt = (time_t)t;
    struct tm lt;
#ifdef _WIN32
    localtime_s(&lt, &tt);
#else
    localtime_r(&tt, &lt);
#endif
    char b[32];
    strftime(b, sizeof b, "%Y-%m-%d %H:%M", &lt);
    return b;
}

Row leave_row(const Game &g)
{
    return neoui::info("LEAVE IT WITH A CONTROLLER", g.sys != Sys::Other || ag::engines::in_our_player(g.engine) ? "START AND SELECT TOGETHER: THE MENU, THEN QUIT" : "HOLD START AND SELECT FOR 2 SECONDS");
}
void game_art_page(const Game &g);
void game_options_page(const std::string &path)
{
    ui.push("GAME OPTIONS", [path]() {
        Game g = game_copy(path);
        std::vector<Row> rows;
        if (!g.need.empty()) {
            const Lack lack = lack_of(g);
            rows.push_back(neoui::info("Status", status_words(g)));
            rows.push_back(neoui::info("It needs", lack == Lack::runtime ? "The launcher's runtime file" : g.need));
            if (lack != Lack::runtime)
                rows.push_back(neoui::action(lack == Lack::unsupported ? "Choose its game program" : "Add its file", [g]() { choose_missing(g); }, lack_text(g)));
            rows.push_back(neoui::action(lack == Lack::runtime ? "Retry" : "Rescan", []() { look_again(); }, "Looks through all your folders again."));
            return rows;
        }
        rows.push_back(neoui::action("PLAY", [path]() { play(path, false); }));
        if (has_progress(g))
            rows.push_back(neoui::action("CONTINUE", [path]() { play(path, false, { "--continue" }); }, "Goes on from where you were when you closed the game."));
        rows.push_back(neoui::page_row("GAME ARTWORK", [g]() { game_art_page(g); },
                                       "Set a portrait cover and a separate widescreen banner for this game."));
        const auto online_rows = [&rows, path]() {
            rows.push_back(neoui::page_row("ONLINE: HOST A MATCH", [path]() { host_choice(path); },
                                           "Choose a private code or a public listing."));
            rows.push_back(neoui::page_row("ONLINE: JOIN A MATCH", []() { online_join(); }, "the code the host's game shows"));
        };
        const auto controls_row = [&rows, &g]() {
            const auto kind = buttons_of(g);
            if (!kind) return;
            rows.push_back(neoui::page_row("CONTROLS", [kind, set = g.set]() { controls::open(ui, controls::machine(*kind, set)); },
                                           g.engine == "mame" && !ag::buttons::arcade_known(g.set) ? "Keys and buttons for this game. How many it has shows here when it has been played once."
                                                                                                  : "Keys and buttons for this game only. Those of all games are in AG Settings, Controls.",
                                           true, [kind, set = g.set]() { return std::string(ag::buttons::own(*kind, set) ? "THIS GAME'S OWN" : "THE SAME AS ALL GAMES"); }));
        };
        if (g.sys == Sys::Other) {
            std::string why;
            const bool tried = cart(g) && ag::engines::match_tested(g.engine, g.set, why), online = !offline_only(g);
            if (online) online_rows();
            if (g.engine == "psp")
                rows.push_back(neoui::choice("PSPS ON THIS PC", { "1", "2", "3", "4" }, [g]() { return ag::psp::players(g.set) - 1; }, [g](int v) { ag::psp::set_players(g.set, v + 1); },
                                             "For friends beside you: each player gets a PSP, a window and a controller of their own, and the PSPs see each other. Then choose the game's own wireless mode (Ad Hoc, Multiplayer)."));
            if (g.engine == "dolphin") rows.push_back(neoui::page_row("ONLINE WITH DOLPHIN", [path]() { dolphin_online(path); }, "Dolphin plays online in its own window, with codes of its own."));
            if (g.maker == "Wii" && g.engine == "dolphin")
                rows.push_back(neoui::choice("PLAYED WITH", { "WII REMOTE AND NUNCHUK", "WII REMOTE HELD SIDEWAYS", "CLASSIC CONTROLLER", "GAMECUBE CONTROLLER" },
                                             [g]() { return ag::engines::wii_controller(g.set); }, [g](int v) { ag::engines::set_wii_controller(g.set, v); },
                                             "What the game sees when you play with your own controllers. The game's box says which ones it takes."));
            controls_row();
            rows.push_back(neoui::header("INFO"));
            rows.push_back(neoui::info("SYSTEM", library_system(g)));
            rows.push_back(neoui::info("PLAYED BY", ag::engines::name(g.engine)));
            if (!g.year.empty()) rows.push_back(neoui::info("YEAR", g.year));
            if (!g.maker.empty()) rows.push_back(neoui::info("MANUFACTURER", upper(g.maker)));
            rows.push_back(neoui::info("SET", upper(g.set)));
            rows.push_back(neoui::info("SAVE AND LOAD", ag::engines::save_keys(g.engine, g.set)));
            rows.push_back(leave_row(g));
            rows.push_back(neoui::info("ONLINE", g.engine == "dolphin" ? "IN DOLPHIN'S OWN WINDOW" : g.engine == "psp" ? "2 TO 4 PLAYERS, IF THE GAME HAS A WIRELESS MODE (AD HOC)" : !online ? "NO" : tried ? online_most_text(g) : online_most_text(g) + ". THE FIRST TIME IT IS TRIED BY ITSELF FOR A MINUTE"));
            if (tried && !online) rows.push_back(neoui::action("WHY NOT ONLINE", [why]() { ui.say(why, 12000); }, why));
            rows.push_back(neoui::info("PLAY TIME", play_time_text(g.play_seconds)));
            rows.push_back(neoui::info("LAST PLAYED", last_played_text(g.last_played)));
            return rows;
        }
        if (offline_only(g)) {
            if (g.sys == Sys::CPS) controls_row();
            rows.push_back(neoui::info("PLAY MODE", "OFFLINE"));
            return rows;
        }
        if (cart(g)) online_rows();
        if (g.sys == Sys::CPS) {
            controls_row();
            rows.push_back(neoui::header("INFO"));
            rows.push_back(neoui::info("SYSTEM", "CAPCOM CPS (CPS2RECOMP)"));
            rows.push_back(neoui::info("SET", upper(g.set)));
            rows.push_back(neoui::info("SETTINGS", "IN THE GAME ITSELF"));
            rows.push_back(leave_row(g));
            /* every program cps2recomp makes plays online for two; more: the tag games, and Cadillacs with our change */
            const std::string tag = g.set.rfind("mvsc", 0) == 0 || g.set.rfind("mshvsf", 0) == 0 || g.set.rfind("xmvsf", 0) == 0 ? "2, OR 4 IN TEAMS" : "";
            rows.push_back(neoui::info("PLAYERS ONLINE", !tag.empty() ? tag : cps_online_most(g) == 4 ? "2 TO 4" : cps_online_most(g) == 3 ? "2 OR 3" : "2"));
#ifdef AG_CPS_PILOT
            std::string why;
            if (const auto *t = g.standalone ? ag::pilot::find(g.set) : nullptr; t && !t->online && !ag::pilot::tried(*t, g.path, why))
                rows.push_back(neoui::info("BEFORE THE FIRST MATCH", "THE GAME IS TRIED BY ITSELF FOR HALF A MINUTE"));
#endif
            rows.push_back(neoui::info("ASK ME BEFORE A PLAYER JOINS", cps_has_our_change(cps_code(g)) ? "YES" : "NOT WITH THIS GAME PROGRAM"));
            return rows;
        }
        rows.push_back(neoui::page_row("GAME SETTINGS", [path]() { game_settings_page(path); }, "region, system, CPU speed and soft DIPs"));
        rows.push_back(neoui::page_row("CONTROLS", [g]() {
            auto settings = std::make_shared<GameSettings>(load_game_settings(g));
            controls::open(ui, controls::neo_geo(g_cfg.input, settings->input, [g, settings]() {
                ngl::save_game_controls(settings_name(g), g.title, settings->input);
            }));
        }, "keyboard and gamepad bindings for this game"));
        rows.push_back(neoui::choice("FAVORITE", { "NO", "YES" }, [g]() { return g.favourite ? 1 : 0; }, [path](int v) {
            Game gg = game_copy(path);
            GameSettings gs = load_game_settings(gg);
            gs.favourite = v != 0;
            save_game_settings(gg, gs);
            std::lock_guard<std::mutex> lk(g_mx);
            for (auto &x : g_games) if (x.key() == path) x.favourite = gs.favourite;
        }, "Favorites have their own page in the menu at the left."));
        if (g.status == Status::Untranslated || g.status == Status::Unknown || g.status == Status::Failed || g.status == Status::Outdated)
            rows.push_back(neoui::action(g.status == Status::Failed ? "TRY AGAIN" : g.status == Status::Outdated ? "GET IT READY AGAIN" : "GET IT READY",
                                         [path, title = g.title]() { enqueue(path); ui.say(title + " gets ready now."); },
                                         g.status == Status::Outdated ? "An older launcher got it ready. It has to be done once more." : "It takes a minute or a few, only once."));
        if (g.status == Status::Native)
            rows.push_back(neoui::action("GET IT READY AGAIN", [path, title = g.title]() {
                Game gg = game_copy(path);
                if (!gg.id.empty()) remove((game_cache(gg) + "/game.so").c_str());
                enqueue(path); ui.say(title + " gets ready now.");
            }, "Does it once more from the game's files. Use it when the game does not start."));
        if (g.status == Status::Queued && !g_queue.empty() && g_queue.front() != path)
            rows.push_back(neoui::action("DO THIS ONE FIRST", [path, title = g.title]() {
                g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), path), g_queue.end());
                g_queue.push_front(path);
                ui.say(title + " comes next.");
            }, "Before the other games that wait."));
        if (g.status == Status::Queued || path == g_job_path)
            rows.push_back(neoui::action("CANCEL", [path, title = g.title]() { stop_ready(path); ui.say(title + " is stopped. It stands under \"Not ready\"."); }, "It does not get ready now. You can start it again at any time."));
#ifndef NGL_AOT_ONLY_68K
        rows.push_back(neoui::action("PLAY IN INTERPRETER", [path]() { play(path, true); }, "reference mode without translated code"));
#endif
        rows.push_back(neoui::header("INFO"));
        Row st = neoui::info("STATUS", status_text(g.status));
        st.value_col = status_col(g.status);
        rows.push_back(st);
        if (g.status == Status::Bad) rows.push_back(neoui::action("WHY", [why = g.why]() { ui.say(why, 15000); }, g.why));
        if (g.status == Status::Failed && !g.id.empty()) {
            std::string dir = game_cache(g);
            std::string log = dir + "/recomp.log";
            Row er = neoui::action("ERROR", [log]() {
                ui.say(plat_clipboard_set(log.c_str()) == 0 ? "LOG PATH COPIED" : "COULD NOT COPY LOG PATH");
            }, "A: copy log path. " + log);
            er.value = [message = upper(translation_error(dir))]() { return message; };
            er.value_col = neoui::COL_RED;
            rows.push_back(er);
        }
        rows.push_back(neoui::info("SYSTEM", g.sys == Sys::CD ? "NEO GEO CD" : g.sys == Sys::CPS ? "CAPCOM CPS (CPS2RECOMP)" : "AES/MVS CARTRIDGE"));
        rows.push_back(leave_row(g));
        rows.push_back(neoui::info("PLAY TIME", play_time_text(g.play_seconds)));
        rows.push_back(neoui::info("LAST PLAYED", last_played_text(g.last_played)));
        if (!g.year.empty()) rows.push_back(neoui::info("YEAR", g.year));
        if (!g.maker.empty()) rows.push_back(neoui::info("MANUFACTURER", upper(g.maker)));
        if (!g.set.empty()) rows.push_back(neoui::info("SET", upper(g.set)));
        return rows;
    }, nullptr, "A:OK  B:BACK", [path]() { return fit_title(path); });
}

/* the lines of tiles of the last drawing (places in the list shown), for Up and Down */
struct HomeLines { std::vector<std::vector<int>> lines; };
HomeLines g_home;
float g_home_scroll = 0;
int g_home_seen_sel = -2;
void library_reset(){
    ui.pages.front().sel=0; ui.pages.front().top=0;
    g_home_scroll=0;g_home_seen_sel=-2;g_home.lines.clear();
}
/* the tabs over the games, in their order (the favorites have the same ones, for the favorites of each system) */
struct LibraryTab{int id;std::string name,brief;};
static int library_tab(){return g_filter==F_FAVOURITES?favoriteSystem:g_filter;}
static std::vector<LibraryTab> library_tabs()
{
    std::vector<LibraryTab> tabs={{F_ALL,"All games","All"},{F_NEOGEO,"Neo Geo","Neo Geo"},{F_CPS1,"CPS1","CPS1"},{F_CPS2,"CPS2","CPS2"}};
    const int shown=library_tab();
    auto there=other_systems();   /* the other machines: once there is a game of them */
    if(shown>=F_ARCADE&&shown!=F_COUNT)there.emplace(shown,0);
    for(const auto &f:there)tabs.push_back({f.first,system_name(f.first),system_name(f.first,true)});
    if(g_filter==F_FAVOURITES)return tabs;
    int missing=0;
    {
        std::lock_guard<std::mutex> lock(g_mx);
        for(const auto &g:g_games)missing+=needs_player(g);
    }
    const std::string lost="Not ready ("+std::to_string(missing)+")";
    if(missing||g_filter==F_MISSING)tabs.push_back({F_MISSING,lost,lost});
    if(g_filter==F_CD||g_filter==F_AES||g_filter==F_CPS||g_filter==F_NATIVE||g_filter==F_NOT_NATIVE)
        tabs.push_back({g_filter,arcade::nice(filter_names[g_filter]),arcade::nice(filter_names[g_filter])});
    return tabs;
}
static void library_show(int id)
{
    (g_filter==F_FAVOURITES?favoriteSystem:g_filter)=id;
    library_reset();
}
static void library_dates(int d=1){historyDays=d>0?(historyDays==0?7:historyDays==7?30:0):(historyDays==0?30:historyDays==30?7:0);library_reset();}
/* the next tab with games in it, or the one before; in the history the next time span */
static void library_next(int d)
{
    if(g_filter==F_RECENT){library_dates(d);return;}
    const auto tabs=library_tabs();
    const int n=(int)tabs.size(),was=library_tab();
    int at=0;
    for(int i=0;i<n;++i)if(tabs[i].id==was)at=i;
    for(int k=1;k<n;++k){
        const int id=tabs[((at+k*d)%n+n)%n].id;
        library_show(id);
        if(id==F_ALL||!visible_games().empty())return;
    }
    library_show(tabs[((at+d)%n+n)%n].id);   /* (no games at all: the tabs still answer) */
}
bool library_input(const SDL_Event &e){
    if(ui.pages.size()!=1||ui.pages.front().title!="GAMES"||ui.capturing()){lib_focus=false;return false;}
    if(e.type==SDL_KEYDOWN && e.key.keysym.sym==SDLK_f && (e.key.keysym.mod&KMOD_CTRL)){
        lib_focus=true; SDL_StartTextInput(); return true;
    }
    if(!lib_focus)return false;
    if(e.type==SDL_TEXTINPUT){
        if(lib_query.size()+strlen(e.text.text)<=100)lib_query+=e.text.text;
        library_reset();return true;
    }
    if(e.type!=SDL_KEYDOWN)return false;
    switch(e.key.keysym.sym){
        case SDLK_ESCAPE:lib_query.clear();library_reset();lib_focus=false;break;
        case SDLK_RETURN:case SDLK_KP_ENTER:case SDLK_DOWN:lib_focus=false;ui.pages.front().focus={};break;
        case SDLK_BACKSPACE:
            if(!lib_query.empty()){
                size_t i=lib_query.size()-1;
                while(i && (lib_query[i]&0xc0)==0x80)--i;
                lib_query.resize(i);library_reset();
            }
            break;
        default: break;
    }
    return true;
}

void games_page()
{
    ui.clear();
    ui.on_close = nullptr;
    ui.push("GAMES", []() {
        std::vector<Row> rows;
        std::vector<int> v = visible_games();
        std::lock_guard<std::mutex> lk(g_mx);
        if (g_games.empty() && v.empty() && g_filter != F_FAVOURITES) {
            rows.push_back(neoui::header("NO GAMES FOUND"));
            rows.push_back(neoui::action("ADD A FOLDER IN SETTINGS", []() { settings_page(); },
                                         "your own CD images and cartridge sets; nothing leaves this computer"));
            return rows;
        }
        if (v.empty()) {
            if (g_filter == F_FAVOURITES) {
                rows.push_back(neoui::header("NO FAVOURITES YET"));
                rows.push_back(neoui::info("MARK ONE WITH", "Y: OPTIONS > FAVOURITE"));
            } else if (g_filter == F_RECENT) rows.push_back(neoui::header("NO GAME PLAYED YET"));
            else rows.push_back(neoui::header("NO GAMES FOR THIS FILTER"));
        }
        for (int i : v) {
            const Game &g = g_games[(size_t)i];
            Row r;
            r.kind = neoui::ROW_ACTION;
            r.label = upper(g.title);
            /* favourites: a * in front of the system, where long titles cannot cut it off */
            std::string sys = std::string(g.favourite ? "* " : "") + (g.sys == Sys::Other ? std::string(library_system(g)) + " " : g.sys == Sys::CD ? "CD " : g.sys == Sys::CPS ? "CPS " : "MVS ");
            std::string st = status_text(g.status);
            r.value = [sys, st]() { return sys + st; };
            r.value_col = status_col(g.status);
            r.desc = g.path;
            std::string p = g.key();
            r.activate = [p]() { play(p, false); };
            rows.push_back(r);
        }
        return rows;
    }, [](int key, int sel) {
        std::vector<int> v = visible_games();
        Page &pg = ui.pages.front();
        auto letter = [&](int idx) {
            std::lock_guard<std::mutex> lk(g_mx);
            const std::string &t = g_games[(size_t)v[(size_t)idx]].title;
            return t.empty() ? ' ' : (char)toupper((unsigned char)t[0]);
        };
        /* the tiles of the home screen: Left/Right along the list, Up/Down to the line above or below */
        auto grid_move = [&](int dline, int dcol) {
            if (v.empty() || sel < 0) return;
            const int last = (int)v.size() - 1;
            int li = -1, ci = 0;
            for (size_t l = 0; l < g_home.lines.size() && li < 0; l++)
                for (size_t c = 0; c < g_home.lines[l].size(); c++) if (g_home.lines[l][c] == sel) { li = (int)l; ci = (int)c; break; }
            if (dcol || li < 0) { pg.sel = std::clamp(sel + dcol + dline, 0, last); return; }
            int l2 = std::clamp(li + dline, 0, (int)g_home.lines.size() - 1);
            if (l2 == li) return;
            const auto &line = g_home.lines[(size_t)l2];
            if (!line.empty()) pg.sel = std::clamp(line[(size_t)std::min(ci, (int)line.size() - 1)], 0, last);
        };
        switch (key) {
        case neoui::K_RIGHT: grid_move(0, 1); return true;
        case neoui::K_LEFT: grid_move(0, -1); return true;
        case neoui::K_UP: grid_move(-1, 0); return true;
        case neoui::K_DOWN: grid_move(1, 0); return true;
        case neoui::K_LT: case neoui::K_RT: grid_move(key == neoui::K_LT ? -3 : 3, 0); return true;
        case neoui::K_FAST_UP: case neoui::K_FAST_DOWN:
            if (g_filter == F_RECENT) { grid_move(key == neoui::K_FAST_UP ? -3 : 3, 0); return true; }   /* (it is in the order of the days) */
            [[fallthrough]];
        case neoui::K_PGUP: case neoui::K_PGDN: {   /* the right stick, Page Up/Down: previous/next first letter */
            if (v.empty() || sel < 0) return true;
            char cur = letter(sel);
            int i = sel;
            if (key == neoui::K_PGDN || key == neoui::K_FAST_DOWN) { while (i + 1 < (int)v.size() && letter(i) == cur) i++; }
            else {
                while (i > 0 && letter(i) == cur) i--;
                char prev = letter(i);
                while (i > 0 && letter(i - 1) == prev) i--;
                if (letter(i) == cur) i = 0;
            }
            pg.sel = i;
            return true;
        }
        case neoui::K_SELECT: library_next(1); return true;
        case neoui::K_Y: { std::string p = selected_path(); if (!p.empty()) game_options_page(p); return true; }
        case neoui::K_START: main_menu_page(); return true;
        case neoui::K_BACK: main_menu_page(); return true;
        default: return false;
        }
    }, "", []() {
        std::vector<int> v = visible_games();
        return filter_name(g_filter) + " " + std::to_string(v.size());
    });
}

std::string status_line()
{
    int total, native = 0;
    std::string unpacked_now;
    {
        std::lock_guard<std::mutex> lk(g_mx);
        total = 0;
        for (auto &g : g_games) if (counted(g)) total++, native += g.status == Status::Native;
        unpacked_now = g_unpacking;
    }
    std::string s = std::to_string(total) + (total == 1 ? " GAME  " : " GAMES  ") + std::to_string(native) + " READY";
    if (g_id_todo > 0) s += "  CHECKING " + std::to_string((int)g_id_todo);
    if (!unpacked_now.empty()) s += "  UNPACKING " + unpacked_now;
    return s;
}

/* ---- ArcadeRecomp: the Arcade Launcher look (arcade_look.h) ------------------------------------------------------
   One home screen for every game of every folder: a top bar with tabs, filters, tiles with the game's picture and a
   pane for the chosen game, laid out as cps2recomp's launcher lays out its library. Keyboard, gamepad and mouse.

   A game's picture, the first that is there:
     <user>/config/neogeo-launcher/covers/<set>.png (.jpg, .bmp)   the player's own picture
     the last screen of the game: a Neo Geo game writes it when it ends (ARCADE_LAST_PICTURE, present.cpp),
     a CPS game writes picture.png into the folder it keeps its things in
   else a plain tile in a colour made from the game's name. Nothing is downloaded. */
SDL_Renderer *g_ren = nullptr;

/* ---- official covers (ArcadeRecomp): a game's arcade flyer from the libretro project's MAME thumbnails, fetched for
   the player the first time the game is listed (as cps2recomp's launcher does); none is shipped with the launcher.
   SETTINGS > GAME PICTURES chooses between them and the game's last screen; a file of the player's own always wins. */
struct CoverName { const char *game, *cover; };
static const CoverName cover_names[] = {
#include "cover_names.inc"
};
std::string pic_key(const Game &g);
std::string cover_name_for(const Game &g)
{
    if (g.sys == Sys::Other) {   /* the collection names its pictures as MAME names the game, and a console's as collections name its file: "Game (USA)". Any other file name is the player's own and is not sent */
        std::string n = g.engine == "mame" ? g.title : g.engine == "naomi" ? g.cover : g.cover.find(" (") != std::string::npos && g.cover.back() == ')' ? g.cover : "";
        for (auto &c : n) if (strchr("&*/:`<>?\\|\"", c)) c = '_';
        return n;
    }
    const std::string k = g.sys == Sys::CPS ? "cps-" + g.set : lower(g.set.empty() ? stem_of(g.path) : g.set);
    for (auto &c : cover_names) if (k == c.game) return c.cover;
    return "";
}
std::string cover_collection(const Game &g)
{
    const auto *m = g.sys == Sys::Other ? ag::machines::find(g.engine) : nullptr;
    std::string n = m ? m->covers : g.sys == Sys::Other ? ag::engines::arcade_covers(g.engine, g.set) : "MAME";
    std::replace(n.begin(), n.end(), ' ', '_');
    return n;
}
std::string official_cover_file(const Game &g) { return ag::paths::official() + "/" + pic_key(g) + ".png"; }
std::atomic<bool> g_cover_busy{false}, g_cover_new{false};
void start_cover_worker()
{
    if (g_cfg.covers != 0 || getenv("NGL_NO_COVERS") || g_cover_busy.exchange(true)) return;
    struct Job { std::string url, file; };
    std::vector<Job> jobs;
    static std::set<std::string> tried;   /* once in a run; what had no answer is tried again at the next start */
    {
        std::lock_guard<std::mutex> lk(g_mx);
        for (auto &gm : g_games) {
            if (gm.dup || (!gm.need.empty() && g_filter != F_MISSING)) continue;
            const std::string name = cover_name_for(gm), file = official_cover_file(gm);
            if (name.empty() || exists(file) || exists(file + ".none") || !tried.insert(file).second) continue;
            std::string enc;
            for (unsigned char c : name) {
                if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') enc += (char)c;
                else { char b[4]; snprintf(b, sizeof b, "%%%02X", c); enc += b; }
            }
            jobs.push_back({ "https://raw.githubusercontent.com/libretro-thumbnails/" + cover_collection(gm) + "/HEAD/Named_Boxarts/" + enc + ".png", file });
        }
    }
    if (jobs.empty()) { g_cover_busy = false; return; }
    mkdirs(ag::paths::official());
    std::thread([jobs]() {
        for (auto &j : jobs) {
            int r = arcade::fetch_png(j.url.c_str(), j.file.c_str());
            if (r == 1) g_cover_new = true;
            else if (r == 0) { if (FILE *f = fopen((j.file + ".none").c_str(), "wb")) fclose(f); }
            else break;   /* no answer: no internet now */
        }
        g_cover_busy = false;
    }).detach();
}

struct Pic {
    SDL_Texture *tex = nullptr;
    SDL_Texture *soft = nullptr;   /* the same, a few points wide: enlarged it is a blurred backdrop */
    int w = 0, h = 0;
    float shape = 4.0f / 3.0f;     /* width : height it is shown at (a game screen is 4:3 whatever its pixels) */
    Uint32 checked = 0;
    long long mtime = -1;
    std::string file;
};
std::map<std::string, Pic> g_pics;
int g_pic_loads = 0;               /* files read in this frame: at most two, the rest in the next frames */
bool g_pic_more = false;

std::string pic_key(const Game &g)
{
    std::string k = g.sys == Sys::Other ? lower(g.engine + "-" + g.set) : g.sys == Sys::CPS ? "cps-" + g.set
                  : lower(g.set.empty() ? stem_of(g.path) : g.set) + (g.four_player == 1 ? "-4p" : "");
    for (auto &c : k) if (!isalnum((unsigned char)c) && c != '-') c = '_';
    return k;
}
std::string last_picture_file(const Game &g) { return ag::paths::pictures() + "/" + pic_key(g) + ".bmp"; }

void pictures_look_again() { for (auto &kv : g_pics) kv.second.checked = 0; }
void pictures_forget()
{
    for (auto &kv : g_pics) for (SDL_Texture *t : { kv.second.tex, kv.second.soft }) if (t) SDL_DestroyTexture(t);
    g_pics.clear();
}

// User images are separate from automatic downloads and gameplay snapshots.
std::string custom_game_file(const Game &g,bool banner)
{
    return ag::paths::artwork() + "/"+pic_key(g)+(banner?"-banner.img":"-cover.img");
}

/* a picture averaged down to a few points, and those smoothed once more */
SDL_Texture *soft_picture(SDL_Surface *from)
{
    SDL_Surface *sf = SDL_ConvertSurfaceFormat(from, SDL_PIXELFORMAT_ARGB8888, 0);
    if (!sf) return nullptr;
    const int w = 20, h = std::clamp(sf->w > 0 ? 20 * sf->h / sf->w : 20, 6, 40);
    std::vector<std::array<float, 3>> sum((size_t)(w * h)), out = sum;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        const int x0 = x * sf->w / w, x1 = std::max(x0 + 1, (x + 1) * sf->w / w), y0 = y * sf->h / h, y1 = std::max(y0 + 1, (y + 1) * sf->h / h);
        auto &c = sum[(size_t)(y * w + x)];
        for (int j = y0; j < std::min(y1, sf->h); j++) for (int i = x0; i < std::min(x1, sf->w); i++) {
            const Uint32 v = ((const Uint32 *)((const Uint8 *)sf->pixels + j * sf->pitch))[i];
            for (int k = 0; k < 3; k++) c[(size_t)k] += (float)(v >> (16 - 8 * k) & 255);
        }
        for (auto &v : c) v /= (float)((x1 - x0) * (y1 - y0));
    }
    std::vector<Uint32> px((size_t)(w * h));
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int n = 0;
        auto &c = out[(size_t)(y * w + x)];
        for (int j = std::max(0, y - 1); j <= std::min(h - 1, y + 1); j++) for (int i = std::max(0, x - 1); i <= std::min(w - 1, x + 1); i++, n++)
            for (size_t k = 0; k < 3; k++) c[k] += sum[(size_t)(j * w + i)][k];
        px[(size_t)(y * w + x)] = 0xFF000000u | (Uint32)(c[0] / n) << 16 | (Uint32)(c[1] / n) << 8 | (Uint32)(c[2] / n);
    }
    SDL_FreeSurface(sf);
    SDL_Texture *t = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (!t) return nullptr;
    SDL_UpdateTexture(t, nullptr, px.data(), w * 4);
    SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    return t;
}

const Pic *picture_for(const Game &g,bool banner=false)
{
    const std::string key = pic_key(g);
    Pic &p = g_pics[key+(banner?":banner":"")];
    Uint32 now = SDL_GetTicks();
    if (p.checked && now - p.checked < 5000) return p.tex ? &p : nullptr;
    if (g_pic_loads >= 2) { g_pic_more = true; return p.tex ? &p : nullptr; }
    std::vector<std::string> files{custom_game_file(g,banner)};
    if (!banner) {
        const std::string cover = ag::paths::covers() + "/" + key;
        for (const char *x : { ".png", ".jpg", ".jpeg", ".bmp" }) files.push_back(cover + x);
        if (g_cfg.covers == 0) files.push_back(official_cover_file(g));
    }
    const size_t covers = files.size();
    if (!banner) {
        if (g.sys == Sys::Other) files.push_back(ag::engines::picture(g.engine, g.set));
        else if (g.sys == Sys::CPS) {
            const std::string keep = ag::paths::cps_settings() + "/" + g.set;
            files.push_back(keep + "/picture.png");
            files.push_back(keep + "/saves/picture.png");
        } else files.push_back(last_picture_file(g));
    }
    std::string file;
    long long mtime = -1;
    bool is_cover = false;
    for (size_t i = 0; i < files.size(); i++) {
        if(i==0){
            std::error_code ec;
            auto modified=std::filesystem::last_write_time(std::filesystem::u8path(files[i]),ec);
            if(ec)continue;
            file=files[i];mtime=modified.time_since_epoch().count();is_cover=true;break;
        }
        struct stat st;
        if (!stat(files[i].c_str(), &st)) { file = files[i]; mtime = (long long)st.st_mtime; is_cover = i < covers; break; }
    }
    p.checked = now ? now : 1;
    if (file == p.file && mtime == p.mtime) return p.tex ? &p : nullptr;
    if (p.tex) { SDL_DestroyTexture(p.tex); p.tex = nullptr; }
    if (p.soft) { SDL_DestroyTexture(p.soft); p.soft = nullptr; }
    p.file = file;
    p.mtime = mtime;
    if (file.empty() || !g_ren) return nullptr;
    g_pic_loads++;
    if (SDL_Surface *sf = arcade::picture_load(file.c_str())) {
        p.tex = SDL_CreateTextureFromSurface(g_ren, sf);
        p.w = sf->w; p.h = sf->h;
        p.shape = is_cover && sf->h > 0 ? (float)sf->w / sf->h : 4.0f / 3.0f;
        p.soft = soft_picture(sf);
        SDL_FreeSurface(sf);
        if (p.tex) {
            SDL_SetTextureScaleMode(p.tex, SDL_ScaleModeLinear);
            SDL_SetTextureBlendMode(p.tex, SDL_BLENDMODE_BLEND);   /* (or its smoothed edges are drawn solid: a line beside the picture) */
        }
    }
    return p.tex ? &p : nullptr;
}

/* the colour a game has when it has no picture: from its name */
ImU32 game_colour(const Game &g, bool usable)
{
    unsigned h = 2166136261u;
    for (unsigned char c : pic_key(g)) { h ^= c; h *= 16777619u; }
    const bool light = arcade::light_theme();
    return ImColor::HSV((float)(h % 360) / 360.0f, light ? 0.22f : 0.42f, light ? (usable ? 0.86f : 0.92f) : (usable ? 0.30f : 0.17f));
}
/* the picture of a game in a box. A picture of about the box's shape is cut to fill it; one of another shape (a game
   screen in a tall cover box) is shown whole on the game's own colour. whole: always shown whole, on nothing.
   None: the game's colour and its first letter. */
/* the soft copy of a picture over a whole box */
void draw_soft(ImDrawList *dl, const Pic &p, ImVec2 a, ImVec2 b, float rounding, ImU32 tint, ImDrawFlags corners = 0)
{
    if (!p.soft) return;
    const float ta = (b.x - a.x) / std::max(1.0f, b.y - a.y);
    const float u = std::min(1.0f, ta / p.shape) * 0.94f, v = std::min(1.0f, p.shape / ta) * 0.94f;
    dl->AddImageRounded((ImTextureID)(intptr_t)p.soft, a, b, ImVec2((1 - u) / 2, (1 - v) / 2), ImVec2((1 + u) / 2, (1 + v) / 2), tint, rounding, corners);
}
void draw_pic(ImDrawList *dl, const Game &g, ImVec2 a, ImVec2 b, float rounding, ImDrawFlags corners, bool usable, bool whole = false, bool soft = true)
{
    const float bw = b.x - a.x, bh = std::max(1.0f, b.y - a.y);
    if (const Pic *p = picture_for(g)) {
        const float ia = p->shape, ta = bw / bh;
        const ImU32 tint = IM_COL32(255, 255, 255, usable ? 255 : 120);
        if (whole && std::max(ia / ta, ta / ia) < 1.2f) whole = false;   /* (nearly the shape of the box: it fills it) */
        else if (whole && soft) draw_soft(dl, *p, a, b, rounding, IM_COL32(150, 150, 150, usable ? 255 : 120));
        if (whole || ia > ta * 1.45f || ia < ta / 1.45f) {
            if (!whole) dl->AddRectFilled(a, b, game_colour(g, usable), rounding, corners);
            float w = bw, h = bw / ia;
            if (h > bh) { h = bh; w = bh * ia; }
            ImVec2 pa(a.x + (bw - w) / 2, a.y + (bh - h) / 2);
            dl->AddImageRounded((ImTextureID)(intptr_t)p->tex, pa, ImVec2(pa.x + w, pa.y + h), ImVec2(0, 0), ImVec2(1, 1), tint,
                                whole ? rounding : (w >= bw - 1 && h >= bh - 1 ? rounding : 0), whole ? 0 : corners);
            return;
        }
        ImVec2 u0(0, 0), u1(1, 1);
        if (ia > ta) { float m = (1 - ta / ia) / 2; u0.x = m; u1.x = 1 - m; }
        else { float m = (1 - ia / ta) / 2; u0.y = m; u1.y = 1 - m; }
        dl->AddImageRounded((ImTextureID)(intptr_t)p->tex, a, b, u0, u1, tint, rounding, corners);
        return;
    }
    dl->AddRectFilled(a, b, game_colour(g, usable), rounding, corners);
    std::string letter = g.title.empty() ? "?" : std::string(1, (char)toupper((unsigned char)g.title[0]));
    if ((unsigned char)letter[0] >= 0x80) letter = "?";
    ImFont *f = arcade::semibold();
    float size = std::min(bw, bh) * 0.46f;
    arcade::text(dl, f, size, a.x + (bw - arcade::text_w(f, size, letter)) / 2, a.y + (bh - arcade::text_h(f, size)) / 2,
                 arcade::light_theme() ? IM_COL32(40, 30, 90, usable ? 70 : 40) : IM_COL32(255, 255, 255, usable ? 60 : 30), letter);
}
/* width : height of a game's picture, 0 with none */
float pic_shape(const Game &g) { const Pic *p = picture_for(g); return p ? p->shape : 0; }

const char *sys_name(const Game &g) { return g.sys == Sys::Other ? library_system(g) : g.sys == Sys::CPS ? "Capcom CPS" : g.sys == Sys::CD ? "Neo Geo CD" : "Neo Geo"; }
/* what keeps a game from starting: one word for it, and what the player can do about it (docs/ALPHA-4-HANDOFF.md, 04A.1-G) */
Lack lack_of(const Game &g)
{
    if (g.status == Status::Bad) return Lack::unsupported;
    if (neo(g) && g_tools_missing && (g.status == Status::Untranslated || g.status == Status::Failed || g.status == Status::Outdated || g.status == Status::Queued))
        return Lack::runtime;
    if (g.need.empty()) return Lack::none;
    if (g.sys == Sys::Other) return Lack::incomplete;
    if (g.standalone) return g.need == no_runtime() ? Lack::runtime : Lack::incomplete;
    return g.program.empty() ? Lack::unsupported : Lack::incomplete;   /* a set this launcher does not play by itself yet */
}
std::string lack_text(const Game &g)
{
    if (g.status == Status::Bad) return g.why;
    switch (lack_of(g)) {
    case Lack::runtime:
        if (neo(g)) return "This copy of the launcher cannot get Neo Geo games ready: " + g_tool_named + " is not in its folder. Use the whole Arcade Launcher folder, then choose Retry.";
        return "The launcher's own file for this game is not in its runtime folder. Unpack the whole Arcade Launcher folder again, then choose Retry.";
    case Lack::unsupported: return "This launcher does not play this set by itself yet. It plays with a game program of its own, " + g.need + ".";
    case Lack::incomplete:
        return "It needs the " + g.need + ". Add that file, or put it in the games folder and choose Rescan.";
    default: return "";
    }
}
/* ... in the banner's one line */
std::string lack_short(const Game &g)
{
    switch (lack_of(g)) {
    case Lack::runtime: return "Runtime missing: unpack the launcher's folder again";
    case Lack::incomplete: return "Incomplete: needs the " + g.need;
    case Lack::unsupported: return g.status == Status::Bad ? "Unsupported: " + g.why : "Unsupported: needs its own program, " + g.need;
    default: return "";
    }
}
void look_again()
{
    check_tools();
    check_everything();
    ui.say("Looking for games...");
    rescan_behind([]() { ui.say("Done: all folders looked through"); });
}
std::string status_words(const Game &g)
{
    switch (lack_of(g)) {
    case Lack::incomplete: return "Incomplete";
    case Lack::unsupported: return "Unsupported";
    case Lack::runtime: return "Runtime missing";
    default: break;
    }
    if (!play_after_translation.empty() && g_when_ready && g.key() == play_after_translation) return "Getting ready, then it goes online";
    switch (g.status) {
    case Status::Native: return "Ready";
    case Status::Translating: case Status::Queued: return how_far(g);
    case Status::Untranslated: return g_disk_low ? "Not ready yet: the disk is nearly full" : "Not ready yet";
    case Status::Failed: return "Could not be made ready";
    case Status::Outdated: return "Has to get ready again";
    default: return "Checking...";
    }
}
ImU32 status_colour(const Game &g)
{
    switch (g.status) {
    case Status::Native: return arcade::SUCCESS;
    case Status::Failed: case Status::Bad: return arcade::DANGER;
    case Status::Unknown: return arcade::THIRD;
    default: return arcade::WARN;
    }
}

/* ---- adding games: files or folders, chosen in Windows' own window or dropped on the launcher. The files stay where
   they are. What came of each is said, and the (first) new game is chosen in the list. */
/* false: it is not in the list that is shown */
static bool choose_game(const std::string &key)
{
    const std::vector<int> v = visible_games();
    std::lock_guard<std::mutex> lk(g_mx);
    for (size_t i = 0; i < v.size(); i++) if (g_games[(size_t)v[i]].key() == key) { ui.pages.front().sel = (int)i; return true; }
    return false;
}
/* the game that was added last: when it is ready it becomes the chosen one, if the player has not chosen another meanwhile */
static std::string g_choose_ready, g_chosen_then;
void select_game(const std::string &key, bool missing)
{
    if (ui.pages.empty() || ui.pages.front().title != "GAMES") return;
    pop_to(1);
    lib_query.clear(); lib_focus=false;
    if (missing) g_filter = F_MISSING;
    if (!choose_game(key)) { g_filter = missing ? F_MISSING : F_ALL; choose_game(key); }
    g_home_seen_sel = -2;
}
const char PLAYS[] = "This launcher plays arcade games (Neo Geo, Neo Geo CD, Capcom CPS-1 and CPS-2, others with MAME), the discs of PlayStation, PlayStation 2, PSP, Dreamcast, Saturn, Sega CD, PC Engine CD, Wii and GameCube, the games of Nintendo 64, Nintendo DS and the older consoles and handhelds, and MSX, DOS and adventure games.";
/* what a ZIP without a known game holds, as far as its file names tell: "" or the start of a sentence's end */
std::string what_it_is(const std::string &path)
{
    static const std::pair<const char *, const char *> kinds[] = {
        { "appimage", "a program for Linux, not for Windows" }, { "deb", "a program for Linux, not for Windows" }, { "flatpak", "a program for Linux, not for Windows" },
        { "dmg", "a program for the Mac, not for Windows" }, { "apk", "a program for Android, not for Windows" },
        { "fds", "a Famicom disk game" }, { "vb", "a Virtual Boy game" }, { "32x", "a Sega 32X game" }, { "gdi", "a Dreamcast game" }, { "cdi", "a Dreamcast game" },
        { "lnx", "an Atari Lynx game" }, { "j64", "an Atari Jaguar game" }, { "col", "a ColecoVision game" }, { "d64", "a Commodore 64 game" }, { "adf", "an Amiga game" } };
    /* a disc says itself what it is (ag_discs.h), also one that lies in a ZIP */
    if (const std::string x = ext_of(path); ag::discs::image_name(path) || x == "bin" || x == "img") { if (const std::string is = ag::discs::called(ag::discs::read(path)); !is.empty()) return is; }
    else if (x == "zip") { if (const ag::discs::Packed in = ag::discs::in_zip(path); !in.image.empty()) if (const std::string is = ag::discs::called(in.disc); !is.empty()) return is; }
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (ext_of(path) != "zip") for (auto &k : kinds) if (ext_of(path) == k.first) return k.second;
    if (ext_of(path) != "zip" || !mz_zip_reader_init_file(&z, path.c_str(), 0)) return "";
    std::string is;
    int chips = 0;
    bool program = false;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z) && is.empty(); i++) {
        mz_zip_archive_file_stat fs;
        if (!mz_zip_reader_file_stat(&z, i, &fs) || fs.m_is_directory) continue;
        const std::string x = ext_of(fs.m_filename);
        for (auto &k : kinds) if (x == k.first) is = k.second;
        program |= x == "exe" || x == "dll";
        chips += x == "bin" || x == "rom" || (x.size() > 1 && isdigit((unsigned char)x.back()) && (x[0] == 'u' || x[0] == 'i'));
    }
    mz_zip_reader_end(&z);
    if (is.empty() && chips >= 4 && !program) is = "an arcade game for another machine";
    return is;
}

bool arcade_set(const std::string &path) { return what_it_is(path) == "an arcade game for another machine"; }

/* ---- the engines for other machines (ag_engines.h) ---- */
/* they come with the launcher: one that is not there was left behind when the folder was copied or unpacked */
std::string engine_gone(const std::string &id)
{
    return ag::engines::name(id) + ", the part that plays this game, is not in the launcher's folder. Unpack the whole Arcade Launcher ZIP again; your games and saves stay.";
}

void add_paths(const std::vector<std::string> &paths)
{
    std::vector<std::string> files, dirs;
    std::string said;                        /* what cannot be added, and why */
    int unsaid = 0;
    bool kept = false;                       /* a BIOS among them: the list is looked through again */
    auto also = [&](const std::string &w) { if (said.size() < 260) said += (said.empty() ? "" : "  ") + w; else unsaid++; };
    for (std::string p : paths) {
        for (auto &c : p) if (c == '\\') c = '/';
        while (p.size() > 3 && p.back() == '/') p.pop_back();
        struct stat st;
        p = ag::discovery::checked(p);
        if (p.empty()) { also("Choose a game location outside Version 2, development folders and linked folders."); continue; }
        if (stat(p.c_str(), &st)) continue;
        if (S_ISDIR(st.st_mode)) { dirs.push_back(p); continue; }
        const std::string x = ext_of(p), name = (p.substr(p.rfind('/') + 1)), stem = lower(stem_of(p));
        if (std::string bios; ag::bios::take(p, (uint64_t)st.st_size, &bios)) { also(name + " is the " + bios + ". It is kept: the games that waited for it play now."); kept = true; }
        else if (x == "zip" && (stem == "neogeo" || stem == "aes" || stem == "neocdz")) also(name + " is the Neo Geo system file, not a game. Just keep it in the same folder as your Neo Geo games.");
        else if (x == "exe" && stem.find("launcher") != std::string::npos) also("Use Add folder to select the game's folder, not another launcher.");
        else if (x == "zip" || x == "neo" || x == "chd" || x == "cue" || x == "iso" || x == "exe" || x == "7z" || x == "rar" ||
                 x == "gcm" || x == "rvz" || x == "wia" || x == "wbfs" || x == "ciso" || x == "pbp" || x == "cso") files.push_back(p);
        else if (ag::engines::Match m; ag::engines::disc(p, m) || (!rom_kind(p) && !cps_part(p) && ag::engines::console(p, m, true))) files.push_back(p);
        else if (!rom_kind(p) && !cps_part(p) && ag::adventures::holds(parent_of(p))) dirs.push_back(parent_of(p));   /* a file of an adventure game: its folder is the game */
        else if (const auto *machine = ag::machines::by_ending(x); machine && x != "md") also(name + " is named like a game for the " + machine->name + ", but what is in it is something else, or it is damaged.");
        else if (const std::string is = what_it_is(p); !is.empty()) also(name + " is " + not_played(is));
        else if (x == "rom") also(name + " does not say which machine it is for. Change its ending: .sms for the Master System, .gg for the Game Gear, .sg for the SG-1000, .pce for the PC Engine.");
        else if (rom_kind(p) || cps_part(p)) also(name + " is one part of a game. Add the whole folder it is in: drop the folder here, or press Add folder.");
        else also(name + " is not a game file (.zip, .7z, .rar, .neo, .chd, .cue, .iso, .cso, .pbp, .rvz, .wbfs, .gcm, or a console's own: .nes, .sfc, .gb, .gba, .md and others).");
    }
    if (unsaid) said += "  And " + std::to_string(unsaid) + (unsaid == 1 ? " more file is not a game." : " more files are not games.");
    if (files.empty() && dirs.empty()) {
        if (!said.empty()) ui.say(said, 14000);
        if (kept) rescan_behind([said]() { ui.say(said, 14000); });
        return;
    }
    auto put = ag::discovery::append;
    auto put_files = std::make_shared<std::vector<std::string>>();
    for (auto &d : dirs) put(g_cfg.rom_dirs, d);
    for (auto &f : files) if (put(g_cfg.rom_files, f)) put_files->push_back(f);
    save_settings();
    { std::lock_guard<std::mutex> lk(g_mx); for (auto &f : files) g_unpack_failed.erase(f); }   /* (a disc that could not be unpacked before: tried again) */
    auto before = std::make_shared<std::set<std::string>>();
    { std::lock_guard<std::mutex> lk(g_mx); for (auto &g : g_games) if (counted(g)) before->insert(g.key()); }
    ui.say(dirs.empty() ? "Adding..." : "Looking through " + dirs[0] + " ...", 60000);
    rescan_behind([files, dirs, said, before, put_files]() {
        std::string text = said, first, first_need;
        auto add = [&text](const std::string &w) { if (text.size() < 300) text = w + (text.empty() ? "" : "  ") + text; };
        std::vector<std::string> fresh, bad_files;
        int rank = 9, off = 0;
        {
            std::lock_guard<std::mutex> lk(g_mx);
            for (auto &g : g_games) if (counted(g) && !before->count(g.key())) {
                fresh.push_back(g.title);
                const int r = g.sys == Sys::CPS ? 2 : g.sys == Sys::CD ? 1 : 0;   /* (the first as the list shows them) */
                if (r < rank) { rank = r; first = g.key(); }
            }
            for (auto &f : files) {
                /* (taken off the list again while it was looked into: there is nothing to say of it) */
                if (std::none_of(g_cfg.rom_files.begin(), g_cfg.rom_files.end(), [&](const std::string &o) { return ag::discovery::key(o) == ag::discovery::key(f); })) { off++; continue; }
                const Game *at = nullptr;
                const auto made = g_unpacked.find(f);
                for (auto &g : g_games) if (g.path == f || g.program == f || (made != g_unpacked.end() && std::find(made->second.begin(), made->second.end(), g.path) != made->second.end())) { if (!at || (!g.dup && g.need.empty())) at = &g; }
                const std::string name = (f.substr(f.rfind('/') + 1));
                const CpsName *cps = nullptr;
                if (!at && ext_of(f) == "zip") for (auto &n : CPS_NAMES) if (!cps && zip_has_game(f, n)) cps = &n;
#ifdef AG_CPS_PILOT
                if (!at && !cps && ext_of(f) == "zip") for (const auto *t : titles_of(f)) if (!cps) cps = cps_name(t->id);   /* (another release, or a broken copy, of a game that is there) */
#endif
                if (cps) for (auto &g : g_games) if (!at && g.sys == Sys::CPS && g.set == cps->program && !g.need.empty()) at = &g;   /* (a part of a game that needs one more) */
                if (at) cps = nullptr;
                if (cps) { bad_files.push_back(f); add(std::string(cps->title) + " is already in your list."); continue; }   /* (another copy) */
                if (!at && arcade_set(f) && !ag::engines::ready("mame")) { bad_files.push_back(f); add(engine_gone("mame")); continue; }
                if (!at) {
                    bad_files.push_back(f);
                    /* a disc in a packed file: what it is, or why it was not unpacked */
                    if (const auto told = g_packed_said.find(f); told != g_packed_said.end() && !told->second.empty()) { add(name + told->second); continue; }
                    const std::string is = what_it_is(f), x = packed_kind(f);
                    add(name + (!is.empty() ? (x == "zip" ? " holds " : " is ") + not_played(is) :
                                x == "7z" || x == "rar" ? " has no game in it that the launcher knows, or this Windows cannot open it. Unpack it and add the file that is in it." :
                                " is not a game this launcher plays yet. " + std::string(PLAYS)));
                    continue;
                }
                if (!at->need.empty()) {
                    if (first_need.empty()) first_need = at->key();
                    if (at->standalone || at->sys == Sys::Other) { add(at->title + " needs the " + at->need + "."); continue; }
                    add(name + " is " + at->title + ". It still needs " + at->need + (at->program.empty() ? " (the game's own program)." : " (its ROM set)."));
                    continue;
                }
                if (at->dup || before->count(at->key())) {
                    for (auto &g : g_games) if (first.empty() && counted(g) && (&g == at || (!at->set.empty() && g.sys == at->sys && g.set == at->set))) first = g.key();
                    add(at->title + " is already in your list.");
                }
            }
        }
        if (!bad_files.empty()) {   /* nothing came of them: not kept */
            for (auto &f : bad_files) if (std::find(put_files->begin(), put_files->end(), f) != put_files->end())
                g_cfg.rom_files.erase(std::remove(g_cfg.rom_files.begin(), g_cfg.rom_files.end(), f), g_cfg.rom_files.end());
            save_settings();
        }
        /* (new Neo Geo games get ready by themselves: prepare_by_itself) */
        int soon = 0;
        {
            std::lock_guard<std::mutex> lk(g_mx);
            for (auto &g : g_games) soon += !before->count(g.key()) && coming(g);
        }
        if (fresh.size() == 1) add("Added: " + fresh[0] + "." + (soon ? " It gets ready now, and is in your library in about a minute." : ""));
        else if (fresh.size() > 1) add(std::to_string(fresh.size()) + " games added." + (soon > 1 ? " The Neo Geo games get ready one after another and come into your library by themselves." : ""));
        int lacking = 0, there = 0;
        std::string waits;   /* a game of the folder that lacks something */
        std::vector<std::string> strange;
        if (!dirs.empty()) {
            std::lock_guard<std::mutex> lk(g_mx);
            const std::string in = ag::discovery::key(dirs[0]) + "/";
            for (auto &g : g_games) {
                const bool here = ag::discovery::key(g.path.empty() ? g.program : g.path).rfind(in, 0) == 0;
                lacking += !g.need.empty(); there += counted(g) && here;
                if (here && !g.need.empty() && waits.empty()) { waits = g.title + " was found, but it needs the " + g.need + "."; if (first_need.empty()) first_need = g.key(); }
            }
            for (auto &p : g_unknown) if (ag::discovery::key(p).rfind(in, 0) == 0) {
                strange.push_back(p.substr(p.rfind('/') + 1));
            }
        }
        if (fresh.empty() && !dirs.empty() && !there && !waits.empty()) { add(waits); lacking = lacking > 1 ? lacking : 0; }
        else if (fresh.empty() && !dirs.empty()) add(there == 1 ? "The game in " + dirs[0] + " is already in your list." : there ? "All " + std::to_string(there) + " games in " + dirs[0] + " are already in your list." : "No game this launcher plays is in " + dirs[0] + ".");
        if (lacking) text += "  " + std::to_string(lacking) + (lacking == 1 ? " game cannot be played yet: the tab \"Not ready\" says what it needs." : " games cannot be played yet: the tab \"Not ready\" says what they need.");
        if (!strange.empty()) {
            text += "  Not played yet: ";
            for (size_t i = 0; i < strange.size() && i < 3; i++) text += (i ? ", " : "") + strange[i];
            text += (strange.size() > 3 ? " and " + std::to_string(strange.size() - 3) + " more. " : ". ") + std::string(PLAYS);
        }
        if (text.empty() && off && off == (int)files.size() && dirs.empty()) return;   /* (all of them were taken off again: that was said) */
        ui.say(text.empty() ? "Done" : text, said.empty() && !fresh.empty() ? 8000 : 14000);
        if (!first.empty()) { select_game(first, false); g_choose_ready = first; g_chosen_then = selected_path(); }
        else if (!first_need.empty()) select_game(first_need, true);
    });
}
/* ---- the launcher's own sound (ag_sfx.h): a soft click when the player moved, chose, went back or changed something. It
   is heard by what came of it: the place they were at is compared with the one they are at now, once in each round of the
   loop. So one place does it for the keys, the controllers and the mouse, and for every page. What happens by itself is
   silent, and so is typing in a search box */
struct Where { size_t depth = 0; std::string page, on; int row = -1, tab = -1, view = 0; Uint32 saved = 0; bool game = false; };   /* on: the button that has the frame (ag_focus.h) */
Where where_now()
{
    Where s;
    s.depth = ui.pages.size();
    if (s.depth) {
        const Page &pg = ui.pages.back();
        s.page = pg.title; s.row = pg.sel; s.tab = pg.tab;
        if (pg.focus.on) s.on = std::to_string(pg.focus.part) + pg.focus.name;
    }
    s.view = g_filter;
    s.saved = g_saved;
    s.game = g_game != nullptr;
    return s;
}
void menu_click(bool clicked, bool pressed)   /* clicked: a mouse button went down. pressed: a button or a picture of a page did something */
{
    static Where was = where_now();
    static neoui::Menu::Did did;
    static Uint32 until = 0;
    const Uint32 now = SDL_GetTicks();
    const neoui::Menu::Did does = ui.did();
    if (clicked || pressed || does.keys != did.keys) until = now + 250;
    const bool player = SDL_TICKS_PASSED(until, now + 1), did_it = pressed || does.done != did.done;
    did = does;
    const Where is = where_now();
    const bool moved = !lib_focus && (is.on != was.on || (is.row >= 0 && (is.row != was.row || is.tab != was.tab)));
    if (is.game) { if (!was.game) ag::sfx::click(true); }
    else if (player && (did_it || moved || is.depth != was.depth || is.page != was.page || is.view != was.view || is.saved != was.saved)) ag::sfx::click();
    was = is;
}
void *window_handle()
{
#ifdef _WIN32
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    return SDL_GetWindowWMInfo(g_win, &info) ? (void *)info.info.win.window : nullptr;
#else
    return nullptr;
#endif
}
/* "+ Add games": one or more game files */
void add_files_dialog() { pick("Choose your games: one or more files, or \"Add the whole folder\"", PICK_GAMES, add_paths); }
/* "Add a folder": every game in it and in the folders inside it */
void add_games_dialog() { pick("", PICK_GAMES_FOLDER, add_paths); }
/* the missing half of a CPS game chosen: its ROM set (checked by what is in it), or its program */
void choose_missing(const Game &g)
{
    if (lack_of(g) == Lack::runtime) { look_again(); return; }
    if (g.sys == Sys::Other) { ui.say(lack_text(g), 12000); add_files_dialog(); return; }
    const CpsName *n = cps_name(g.set);
    if (!n || g.need.empty()) return;
    if (g.standalone) {
        add_files_dialog();
        return;
    }
    const bool rom = !g.program.empty();
    pick((rom ? "Choose the ROM set of " + g.title + " (" + g.need + ")" : "Choose the game program " + g.need), rom ? PICK_SET : PICK_PROGRAM, [g, n, rom](const std::vector<std::string> &files) {
        std::vector<std::string> good;
        for (auto &f : files) {
            if (ag::discovery::checked(f).empty()) continue;
            const std::string stem = lower(stem_of(f));
            if (rom ? ext_of(f) == "zip" && (zip_has_game(f, *n) || stem == lower(n->set) || stem == n->program) : stem == n->program) good.push_back(f);
        }
        if (good.empty()) {
            ui.say(files[0].substr(files[0].rfind('/') + 1) + " is not the " + (rom ? "ROM set" : "program") + " of " + g.title + ". It needs " + g.need + ".", 12000);
            return;
        }
        if (rom) good.push_back(g.program);      /* (kept in the list wherever it is) */
        else good.push_back(g.path);
        add_paths(good);
    });
}

struct LocalArt {
    SDL_Texture *tex=nullptr;
    float ratio=1;
    bool checked=false;
    void clear(){
        if(tex) SDL_DestroyTexture(tex);
        tex=nullptr;
    }
    bool load(const std::filesystem::path &file){
        checked=true;
        std::error_code ec;
        if(std::filesystem::file_size(file,ec)>16*1024*1024 || ec)return false;
        auto *sf=arcade::picture_load(file.u8string().c_str());
        if(!sf)return false;
        auto *next=SDL_CreateTextureFromSurface(g_ren,sf);
        float r=float(sf->w)/sf->h;
        SDL_FreeSurface(sf);
        if(!next)return false;
        clear(); tex=next; ratio=r;
        SDL_SetTextureScaleMode(tex,SDL_ScaleModeLinear);
        return true;
    }
    void paint(ImDrawList *dl,ImVec2 a,ImVec2 b,float radius,int frameIndex=2) const {
        if(!tex)return;
        float frame=(b.x-a.x)/(b.y-a.y);
        float u=std::min(1.f,frame/ratio)*.5f,v=std::min(1.f,ratio/frame)*.5f;
        if(frameIndex==5){
            float padX=(b.x-a.x)*(.5f-v),padY=(b.y-a.y)*(.5f-u);
            a.x+=padX;b.x-=padX;a.y+=padY;b.y-=padY;
            u=v=.5f;
        }
        float left=(1-2*u)*frameIndex*.25f,top=(1-2*v)*frameIndex*.25f;
        dl->AddImageRounded((ImTextureID)(intptr_t)tex,a,b,ImVec2(left,top),ImVec2(left+2*u,top+2*v),IM_COL32_WHITE,radius);
    }
};
LocalArt art[2],draftArt;
int artSlot=0;
bool artReset=false;
std::filesystem::path art_file(int slot,bool draft=false){
    return std::filesystem::u8path(ag::paths::profile(slot != 0, draft));
}
void discard_art(){
    draftArt.clear();
    std::error_code ec;
    std::filesystem::remove(art_file(0,true),ec);
}
// Banner position follows the axis that is being cropped. Option 5 shows the entire image.
int banner_frame()
{
    int value=2;
    if (FILE *f=plat_fopen(ag::paths::frame().c_str(),"r")){
        if (fscanf(f,"%d",&value)!=1) value=2;
        fclose(f);
    }
    return std::clamp(value,0,5);
}
int savedFrame=2, draftFrame=2;
bool reposition=false;
void save_art(){
    std::error_code ec;
    auto dest=art_file(artSlot);
    if(!reposition){
        if(artReset)std::filesystem::remove(dest,ec);
        else std::filesystem::rename(art_file(0,true),dest,ec);
        if(ec){ui.say("COULD NOT SAVE PICTURE. CHECK FOLDER PERMISSIONS");return;}
        art[artSlot].clear();
        art[artSlot].checked=false;
    }
    if(artSlot==1){
        savedFrame=artReset?2:draftFrame;
        FILE *f=plat_fopen(ag::paths::frame().c_str(),"w");
        bool ok=f && fprintf(f,"%d",savedFrame)>0;
        if(f && fclose(f)!=0)ok=false;
        if(!ok)ui.say("BANNER POSITION COULD NOT BE SAVED");
    }
    discard_art();
    ui.pop();
    ui.pop();
}
bool import_picture(const std::string &file,const std::filesystem::path &tmp,LocalArt &picture){
    auto src=std::filesystem::u8path(file);
    auto ext=lower(src.extension().u8string());
    std::error_code ec;
    if((ext!=".png" && ext!=".jpg" && ext!=".jpeg") || std::filesystem::file_size(src,ec)>16*1024*1024 || ec){
        ui.say("CHOOSE A PNG OR JPEG UP TO 16 MB");return false;
    }
    std::filesystem::create_directories(tmp.parent_path(),ec);
    if(ec || !std::filesystem::copy_file(src,tmp,std::filesystem::copy_options::overwrite_existing,ec) || ec || !picture.load(tmp)){
        std::filesystem::remove(tmp,ec);
        ui.say("COULD NOT OPEN IMAGE. TRY A SMALLER PNG OR JPEG");return false;
    }
    return true;
}
void choose_art(int slot,bool reset,bool adjust=false){
    discard_art();
    artSlot=slot; artReset=reset; reposition=adjust;
    draftFrame=adjust?savedFrame:2;
    if(adjust && !art[1].tex){ui.say("CHOOSE A BACKGROUND FIRST");return;}
    auto preview=[](){ui.push("PROFILE PREVIEW",[](){
        std::vector<Row> rows{neoui::action("Cancel",[](){discard_art();ui.pop();}),
                              neoui::action(artReset?"Reset":"Save",[](){save_art();})};
        if(artSlot==1 && !artReset)
            rows.push_back(neoui::choice("Framing",{"Start","25%","Center","75%","End","Fit entire image"},
                [](){return draftFrame;},[](int f){draftFrame=f;},"Position within the frame"));
        return rows;
    });};
    if(reset || adjust)preview();
    else pick(slot?"Choose background":"Choose avatar",PICK_PICTURE,[slot,preview](const std::vector<std::string> &files){
        if(import_picture(files[0],art_file(slot,true),draftArt))preview();
    });
}

/* how the library shows its games: on its own page (the button View) and in Settings > Game library */
void library_view_rows(std::vector<Row> &rows)
{
    auto kept=[](int &value){return [&value](int v){value=v;save_settings();g_home_seen_sel=-2;};};
    rows.push_back(neoui::choice("Thumbnail style",{"Whole picture","Fill the card","Soft background"},[](){return g_cfg.thumb_style;},kept(g_cfg.thumb_style),
        "Whole picture: all of the cover on a plain card. Fill the card: the cover as large as the card, cut where it does not fit. Soft background: all of the cover before its own colours."));
    rows.push_back(neoui::choice("Thumbnail size",{"Small","Medium","Large"},[](){return g_cfg.thumb_size;},kept(g_cfg.thumb_size),"How many games fit in a row."));
    rows.push_back(neoui::choice("Banner",{"Artwork","Whole cover"},[](){return g_cfg.banner_style;},kept(g_cfg.banner_style),
        "Artwork: the picture across the banner behind the title. Whole cover: the cover beside the title. A banner of your own is always shown across it."));
    rows.push_back(neoui::choice("Layout",{"Grid","List"},[](){return g_cfg.library_list?1:0;},[](int v){g_cfg.library_list=v!=0;save_settings();g_home_seen_sel=-2;}));
}
void game_art_page(const Game &g);
void library_view_page(const Game &g)
{
    ui.push("LIBRARY VIEW",[g](){
        std::vector<Row> rows;
        library_view_rows(rows);
        if(!g.path.empty())rows.push_back(neoui::page_row("Own pictures for "+g.title,[g](){game_art_page(g);},
            "Choose your own cover and wide banner for this game. For another game, select it in the library first."));
        rows.push_back(neoui::action("Open the covers folder",[](){mkdirs(ag::paths::covers());SDL_OpenURL(("file:///"+ag::paths::covers()).c_str());},
            "For many games at once: save each picture there under the name of its game file, for example kof97.png."));
        return rows;
    });
}
Game artworkGame;
void set_game_picture(const Game &g,bool banner,const std::string &file)   /* no file: the usual one again */
{
    auto dest=std::filesystem::u8path(custom_game_file(g,banner));
    const bool reset=file.empty();
    std::error_code ec;
    if(reset)std::filesystem::remove(dest,ec);
    else{
        auto tmp=dest;
        tmp+=".tmp";
        LocalArt check;
        if(!import_picture(file,tmp,check))return;
        check.clear();
        std::filesystem::rename(tmp,dest,ec);
        if(ec){std::error_code ignored;std::filesystem::remove(tmp,ignored);}
    }
    if(ec){ui.say("COULD NOT SAVE ARTWORK. CHECK FOLDER PERMISSIONS");return;}
    auto it=g_pics.find(pic_key(g)+(banner?":banner":""));
    if(it!=g_pics.end()){
        for(SDL_Texture *t:{it->second.tex,it->second.soft})if(t)SDL_DestroyTexture(t);
        g_pics.erase(it);
    }
    ui.say(reset?"DEFAULT ARTWORK RESTORED":"ARTWORK SAVED");
}
void game_art_page(const Game &g)
{
    artworkGame=g;
    ui.push("GAME ARTWORK",[g](){
        std::vector<Row> rows;
        for(bool banner : {false,true}){
            rows.push_back(neoui::action(banner?"Choose banner":"Choose cover",[g,banner](){
                pick(banner?"Choose widescreen banner":"Choose game cover",PICK_PICTURE,[g,banner](const std::vector<std::string> &files){set_game_picture(g,banner,files[0]);});
            }));
            rows.push_back(neoui::action("Reset",[g,banner](){
                ui.push(banner?"RESET BANNER?":"RESET COVER?",[g,banner](){
                    return std::vector<Row>{neoui::action("Cancel",[](){ui.pop();}),
                        neoui::action("Restore default",[g,banner](){ui.pop();set_game_picture(g,banner,"");},
                            "Removes only the launcher copy. Your original file stays intact.")};
                });
            }));
        }
        return rows;
    });
}
void edit_profile(){
    ui.push("EDIT PROFILE",[](){
        std::vector<Row> rows;
        rows.push_back(neoui::page_row("Edit name",[](){online_name_page();}));
        rows.push_back(neoui::action("Copy player ID",copy_player_id));
        rows.push_back(neoui::header("LOCAL ARTWORK"));
        for(int i=0;i<2;i++){
            rows.push_back(neoui::action(i?"Choose banner":"Choose avatar",[i](){choose_art(i,false);},"PNG or JPEG, up to 16 MB. Stored on this PC only."));
            rows.push_back(neoui::action(i?"Reset banner":"Reset avatar",[i](){choose_art(i,true);}));
        }
        rows.push_back(neoui::action("Reframe",[](){choose_art(1,false,true);}));
        return rows;
    });
}

int current_tab()
{
    if (ui.pages.size() <= 1) return 0;
    for (size_t i = 1; i < ui.pages.size(); i++) {   /* wherever it was opened from */
        const std::string &t = ui.pages[i].title;
        if (t == "PUBLIC LOBBY") return 6;
        if (t == "GUIDES") return 7;
        if (t == "HOST MATCH") return 0;
        if (t == "FRIENDS") return 4;
        if (t == "PROFILE") return 5;
        if (t == "SETTINGS") return 2;
        if (t.find("ONLINE") != std::string::npos || t.find("MATCH") != std::string::npos || t.find("DIRECT CODE") != std::string::npos) return 1;
    }
    return ui.pages[1].title == "MAIN MENU" ? 3 : 0;
}
void open_tab(int t)
{
    if (ui.capturing() || ui.pages.empty() || ui.pages.front().title != "GAMES") return;
    pop_to(1);
    if (t == 1) online_page();
    else if (t == 2) settings_page();
    else if (t == 3) main_menu_page();
    else if (t == 4) online_people_page();
    else if (t == 5) profile_page();
    else if (t == 6) public_page();
    else if (t == 7) guides_page();
}
static void show_collection(int f)
{
    open_tab(0);
    lib_focus = false;
    lib_query.clear();
    favoriteSystem = F_ALL; historyDays = 0; g_filter = f;
    library_reset();
    ui.pages.front().focus = {};               /* (into the games) */
}

// Shared 20-unit line icons. Use the same geometry at every DPI and in both themes.
static void shell_icon(ImDrawList *dl, ImVec2 center, float s, int id, ImU32 color)
{
    const float weight=std::max(1.35f,1.6f*s);
    auto at=[&](float x,float y){return ImVec2(center.x+x*s,center.y+y*s);};
    auto stroke=[&](float a,float b,float x,float y){dl->AddLine(at(a,b),at(x,y),color,weight);};
    auto ring=[&](float x,float y,float radius){dl->AddCircle(at(x,y),radius*s,color,32,weight);};
    auto shoulders=[&](float x,float width){
        dl->AddBezierCubic(at(x-width,7),at(x-width,-.6f),at(x+width,-.6f),at(x+width,7),color,weight);
    };
    switch(id){
    case 0: // Library
        stroke(-9,-3,0,-8);stroke(0,-8,9,-3);stroke(9,-3,0,2);stroke(0,2,-9,-3);
        for(int i:{1,5}){stroke(-9,i,0,i+5);stroke(0,i+5,9,i);}
        break;
    case 17: // List
        for(int i:{-6,0,6}){stroke(-8,i,-7,i);stroke(-3,i,8,i);}
        break;
    case 16: // Grid
        for(int i=0;i<4;++i){
            float x=(i%2)*9-7.5f,y=(i/2)*9-7.5f;
            dl->AddRect(at(x,y),at(x+6,y+6),color,1.5f*s,weight);
        }
        break;
    case 1: case 15: // Favorite, outline or filled
        dl->PathLineTo(at(0,8));
        dl->PathBezierCubicCurveTo(at(-16,-3),at(-6,-12),at(0,-5),16);
        dl->PathBezierCubicCurveTo(at(6,-12),at(16,-3),at(.75f,7.5f),16);
        if(id==15)dl->PathFillConcave(color);
        else dl->PathStroke(color,weight,ImDrawFlags_Closed);
        break;
    case 2: // History
        ring(0,0,8); stroke(0,-5,0,0); stroke(0,0,4,2); break;
    case 3: // Private
        dl->AddRect(at(-6.5f,-1),at(6.5f,8),color,2*s,weight);
        dl->AddBezierCubic(at(-4,-1),at(-4,-10),at(4,-10),at(4,-1),color,weight);
        stroke(0,2,0,5); break;
    case 4: // Settings
        for(int i=-1;i<=1;++i){
            float x=i==0?3:-3,y=i*6;
            stroke(-8,y,x-2,y); ring(x,y,2); stroke(x+2,y,8,y);
        }
        break;
    case 5:
        for(int i=-1;i<=1;++i)dl->AddCircleFilled(at(i*6,0),1.7f*s,color,16);
        break;
    case 6: // Friends
        ring(-3,-4,3.2f); shoulders(-3,5.5f);
        dl->AddBezierCubic(at(3,-7),at(8,-7),at(8,-1),at(3,-1),color,weight);
        dl->AddBezierCubic(at(4,1),at(7,1),at(8,3),at(8,6),color,weight);
        break;
    case 7: ring(0,-4,3.5f); shoulders(0,7); break;
    case 8: // Public
        ring(0,0,8); stroke(-8,0,8,0);
        dl->AddEllipse(center,ImVec2(3.6f*s,8*s),color,0.f,32,weight); break;
    case 9: ring(-1.5f,-1.5f,6); stroke(3,3,8,8); break;
    case 10: stroke(-4,-4,4,4); stroke(-4,4,4,-4); break;
    case 11: // Folder
        stroke(-8,-6,-2,-6);stroke(-2,-6,1,-3);stroke(1,-3,8,-3);
        stroke(8,-3,8,6);stroke(8,6,-8,6);stroke(-8,6,-8,-6);break;
    case 12: // Prepare
        stroke(-6,-7,2,0);stroke(2,0,-6,7);stroke(1,-7,9,0);stroke(9,0,1,7);break;
    case 13: // Updates
        stroke(0,-8,0,3);stroke(-5,-2,0,3);stroke(5,-2,0,3);stroke(-7,7,7,7);break;
    case 14:
        dl->PathArcTo(at(0,1),7*s,-.85f,3.992f,28);dl->PathStroke(color,weight,0);
        stroke(0,-9,0,0);break;
    case 18: // Guides: an open book
        for(int i:{-1,1}){
            dl->PathLineTo(at(0,-5));
            dl->PathBezierCubicCurveTo(at(i*3.f,-7.5f),at(i*6.f,-7.5f),at(i*9.f,-6.5f));
            dl->PathLineTo(at(i*9.f,5.5f));
            dl->PathBezierCubicCurveTo(at(i*6.f,4.5f),at(i*3.f,4.5f),at(0,7));
            dl->PathStroke(color,weight,0);
        }
        stroke(0,-5,0,7);break;
    }
}

static bool g_letters=false;   /* the letters for a controller are open (typing_key) */
/* a controller is there, and it is used and not the mouse or the keyboard: its buttons are shown, at the tabs and in the
   bar at the foot. Else the launcher looks as it does without one */
static bool pads_shown()
{
    static bool shown=false;
    if(!g_game)shown=ui.pad_used&&!ngl::open_pads().empty();   /* (while a game has them it stays as it is) */
    return shown;
}
/* The side menu. With the mouse and the keyboard it stands beside the page. While a controller is used the page has the whole
   width, and the menu slides in over it when it is called, as on a console. */
struct Panel {
    static constexpr float kWide=182;
    bool beside=true;                  /* it has its place beside the page */
    float menu=1,page=1;               /* how far out it is, and how far the page has made room for it: 0 to 1 */
    bool moves=false;
    void step(bool stands,bool open)
    {
        static Uint32 last=0;
        const Uint32 now=SDL_GetTicks(),since=now-last;
        const float k=1-std::exp(-float(since>100?16:since)/55);   /* most of the way in a tenth of a second, and a soft end */
        last=now;
        auto to=[k](float &v,float end){v+=(end-v)*k;if(std::fabs(end-v)<.004f)v=end;return v!=end;};
        beside=stands;
        moves=to(menu,stands||open?1.f:0.f);
        moves|=to(page,stands?1.f:0.f);
    }
};
static Panel g_panel;
/* the frame is in it: with a controller it is only there then */
static bool in_side_menu() { return !ui.pages.empty() && ui.pages.back().focus.on && ui.pages.back().focus.part == focus::SIDE; }
// Arcade Games library. Keep keyboard/controller and pointer actions on the same ordered view.
void draw_shell(bool home, ImDrawList *dl, ImVec2 pos, ImVec2 size, float s, Uint32 *redraw_in_ms, std::function<void()> &after)
{
    using namespace arcade;
    auto &io=ImGui::GetIO();
    auto *fr=regular(), *fb=semibold();
    s=std::min({s,size.x/920.f,size.y/590.f});
    const float side=Panel::kWide,L=g_panel.beside?side:0;   /* where the page begins */
    const float w=size.x/s,h=size.y/s,X=L+20,R=w-20,W=R-X;
    ImU32 bg=IM_COL32(14,23,19,255),rail=IM_COL32(21,34,28,255),line=IM_COL32(55,74,65,255),
        ink=IM_COL32(226,235,230,255),muted=IM_COL32(180,198,188,255),ruby=IM_COL32(243,51,64,255),
        active=IM_COL32(42,61,52,255),shade=IM_COL32(8,16,12,255);
    if(light_theme()){
        bg=IM_COL32(218,228,222,255);rail=IM_COL32(201,216,207,255);
        shade=IM_COL32(235,242,238,255);active=IM_COL32(184,205,193,255);
        ink=IM_COL32(18,34,26,255);muted=IM_COL32(55,78,65,255);
        line=IM_COL32(153,175,163,255);
    }
    // Share the library palette with the launcher menus, not the game engines.
    BG=BG_TOP=bg; BAR=SURFACE=rail; SURFACE_HI=CONTROL_HOVER=CONTROL_ACTIVE=active;
    TEXT=ink; SECOND=THIRD=muted; LINE=ROW_LINE=line; CONTROL=FIELD=shade;
    ACCENT=HOT1=HOT2=light_theme()?IM_COL32(174,19,40,255):ruby;
    ACCENT_HOVER=light_theme()?IM_COL32(144,12,33,255):IM_COL32(255,96,104,255);
    ON_ACCENT=light_theme()?IM_COL32_WHITE:IM_COL32(0,0,0,255);
    ACCENT_SOFT=IM_COL32(243,51,64,32);
    auto p=[&](float x,float y){return ImVec2(pos.x+x*s,pos.y+y*s);};
    auto box=[&](float x,float y,float width,float height,ImU32 c,float r=0){
        dl->AddRectFilled(p(x,y),p(x+width,y+height),c,r*s);
    };
    auto label=[&](float x,float y,float fs,ImU32 color,const std::string &t,bool bold=false){
        text(dl,bold?fb:fr,fs*s,pos.x+x*s,pos.y+y*s,color,t);
    };
    auto hit=[&](float x,float y,float width,float height){return over(p(x,y),p(x+width,y+height));};
    /* said before each thing that can be pressed is drawn: so a controller and the arrow keys reach it (ag_focus.h) */
    auto spot=[&](float x,float y,float width,float height,int part,const std::string &name,int row=-1,unsigned is=0,int of=-1){
        focus::spot(p(x,y),p(x+width,y+height),part,name,row,is,of);
    };
    auto btn=[&](float x,float y,float width,float height,const std::string &name,bool primary=false){
        bool hot=hit(x,y,width,height);
        box(x,y,width,height,primary?(hot?IM_COL32(255,88,95,255):ruby):(hot?active:rail),4);
        if(!primary)dl->AddRect(p(x,y),p(x+width,y+height),hot?ink:IM_COL32(128,148,137,210),4*s);
        float fs=14.f;
        while(fs>11.f && text_w(fb,fs*s,name)>(width-10)*s)fs-=.5f;
        label(x+(width-text_w(fb,fs*s,name)/s)/2,y+(height-text_h(fb,fs*s)/s)/2,fs,primary?IM_COL32(0,0,0,255):ink,name,true);
        return hot && io.MouseClicked[0];
    };
    auto searchBox=[&](PageSearch &field,float x,float y,float width,const char *hint){
        auto &q=field.query;
        spot(x,y,width,34,focus::TOP,"search",-1,focus::TYPES);
        if(io.MouseClicked[0]){
            field.editing=hit(x,y,width,34);
            if(field.editing)SDL_StartTextInput();
            if(!q.empty()&&hit(x+width-30,y,30,34)){
                q.clear();field.editing=false;ui.pages.back().sel=-1;ui.pages.back().top=0;
            }
        }
        box(x,y,width,34,shade,4);
        dl->AddRect(p(x,y),p(x+width,y+34),field.editing?ACCENT:line,4*s);
        shell_icon(dl,p(x+16,y+17),s,9,muted);
        std::string shown=fit_end(fr,14*s,q,(width-64)*s);
        label(x+32,y+8,14,q.empty()?muted:ink,q.empty()?hint:shown);
        if(field.editing)box(x+31+text_w(fr,14*s,shown)/s,y+9,1,16,ruby);
        if(!q.empty())shell_icon(dl,p(x+width-15,y+17),s,10,muted);
    };
    box(0,0,w,h,bg);
    /* the side menu, over the page (draw_ui) and as far out as it is now */
    const float edge=pos.x;
    pos.x=edge-side*(1-g_panel.menu)*s;
    dl->ChannelsSetCurrent(1);
    box(0,0,side,h,rail); box(side-1,0,1,h,line);
    auto bar=[&](float x,float y,float bw,float bh,ImU32 c){
        dl->AddQuadFilled(p(x,y),p(x+bw,y),p(x+bw-bh*.2f,y+bh),p(x-bh*.2f,y+bh),c);
    };
    arcade::ag_mark(dl,p(18,22),s,ruby);
    box(69,22,1,27,line);
    label(74,19,14,ink,"ARCADE",true);label(74,34,14,ink,"GAMES",true);
    const bool preview=online_page_is("PROFILE PREVIEW");
    if(!preview && draftArt.tex)discard_art();
    for(int i=0;i<2;++i)if(!art[i].checked)art[i].load(art_file(i));
    auto nav=[&](float y,const char *name,int icon,bool on=false){
        if(!ui.capturing())spot(8,y,side-16,38,focus::SIDE,"menu "+std::to_string(icon),-1,on?focus::HOME:0);
        bool hot=!ui.capturing() && hit(8,y,side-16,38);
        if(on||hot)box(8,y,side-16,38,on?active:line,3);
        if(on)box(8,y,3,38,ruby);
        ImU32 c=on?ink:muted;
        float cy=y+19;
        if(icon==7 && art[0].tex)art[0].paint(dl,p(18,cy-13),p(44,cy+13),5*s);
        else shell_icon(dl,p(31,cy),s,icon,c);
        label(51,cy-text_h(on?fb:fr,15*s)/(2*s),15,ink,name,on);
        const bool chosen=hot&&io.MouseClicked[0];
        if(chosen&&focus::now.keys&&g_panel.beside){ui.pages.front().focus=focus::now.place;ui.pages.front().left={};}
        return chosen;
    };
    const int sidebar_tab=current_tab();
    auto collection=[&](int f){after=[f](){show_collection(f);};};
    const bool pads=pads_shown();
    /* the buttons that go through the tabs of a page: shown at both ends of them, and nowhere else */
    const std::string lb=pad_key(SDL_CONTROLLER_BUTTON_LEFTSHOULDER),rb=pad_key(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
    const float cap=17,capW=arcade::pad_w(lb,cap*s)/s;
    auto key=[&](float x,float y,const std::string &name){arcade::pad(dl,name,p(x,0).x,p(0,y).y,cap*s);};
    if(nav(90,"Library",0,sidebar_tab==0&&g_filter!=F_FAVOURITES&&g_filter!=F_RECENT))collection(F_ALL);
    if(nav(130,"Favorites",1,sidebar_tab==0&&g_filter==F_FAVOURITES))collection(F_FAVOURITES);
    if(nav(170,"Recently played",2,sidebar_tab==0&&g_filter==F_RECENT))collection(F_RECENT);
    box(19,226,side-38,1,line); label(23,248,11,muted,"O N L I N E",true);
    if(nav(273,"Public rooms",8,sidebar_tab==6))after=[](){open_tab(6);};
    if(nav(313,"Private match",3,sidebar_tab==1))after=[](){open_tab(1);};
    if(nav(353,"Friends",6,sidebar_tab==4))after=[](){open_tab(4);};
    const std::string player=g_cfg.net_name.empty() || g_cfg.net_tag.size()!=4 ? g_cfg.net_name : online_name();
    const std::string identity=fit_end(fb,15*s,player.empty()?"Profile":player,(side-69)*s);
    const bool tagged=!g_cfg.net_name.empty() && g_cfg.net_tag.size()==4;
    if(nav(h-52,tagged?"":identity.c_str(),7,sidebar_tab==5))after=[](){open_tab(5);};
    if(tagged){
        label(51,h-52,15,ink,fit_end(fb,15*s,g_cfg.net_name,(side-69)*s),true);
        label(51,h-32,12,muted,"#"+g_cfg.net_tag);
    }
    box(19,h-185,side-38,1,line);
    if(nav(h-176,"Guides",18,sidebar_tab==7))after=[](){open_tab(7);};
    if(nav(h-136,"AG Settings",4,sidebar_tab==2))after=[](){open_tab(2);};
    if(nav(h-96,"More",5,sidebar_tab==3))after=[](){open_tab(3);};
    if(!update_version.empty())dl->AddCircleFilled(p(side-23,h-77),3*s,ruby);
    /* the page */
    dl->ChannelsSetCurrent(0);
    pos.x=edge+(side*g_panel.page-L)*s;
    if(!g_panel.beside&&in_side_menu()){io.MousePos=ImVec2(-FLT_MAX,-FLT_MAX);io.MouseClicked[0]=false;}   /* (what is under the menu is not pressed with it) */
    if(!home && !ui.capturing() && online_page_is("QUIT LAUNCHER?")){
        auto &page=ui.pages.back();
        const auto rows=page.build();
        page.sel=focus::now.sel=std::clamp(page.sel,0,1);
        focus::now.spots.clear();   /* (a question: nothing else is reached before it is answered) */
        float x=X+(W-460)/2,y=(h-176)/2;
        box(x,y,460,176,rail,8);
        label(x+24,y+22,22,ink,"Quit launcher?",true);
        label(x+24,y+63,14,muted,rows[1].desc);
        for(int i=0;i<2;++i){
            float bx=x+196+i*124;
            spot(bx,y+113,114,36,focus::BODY,rows[i].label,i);
            if(btn(bx,y+113,114,36,rows[i].label,i==1))after=rows[i].activate;
            if(page.sel==i&&!focus::now.keys)box(bx+4,y+151,106,2,ruby);
        }
        if(io.MouseClicked[1])after=rows[0].activate;
        return;
    }
    if(!home && !ui.capturing() && online_page_is("GUIDES")){
        guides_fresh();
        auto &page=ui.pages.back();
        const auto rows=page.build();
        const int count=(int)rows.size();
        if(page.sel<1 || page.sel>=count || rows[page.sel].kind==neoui::ROW_HEADER)page.sel=focus::now.sel=1;
        label(X,18,26,ink,"Guides",true);
        spot(R-70,17,70,32,focus::TOP,"back");
        if(btn(R-70,17,70,32,"Back") || io.MouseClicked[1])after=[](){ui.pop();};
        box(X,65,W,1,line);
        /* at the left all kinds of games, under their headings */
        const float top=76,low=h-14,room=low-top,navW=std::clamp(W*.3f,176.f,250.f),rowH=31,headH=34;
        std::vector<float> at(1,0.f);
        for(const auto &r:rows)at.push_back(at.back()+(r.kind==neoui::ROW_HEADER?headH:rowH));
        static float down=0;
        if(page.seen!=page.sel){                   /* the chosen one is in view, with its heading */
            down=std::clamp(down,at[page.sel+1]-room,at[rows[page.sel-1].kind==neoui::ROW_HEADER?page.sel-1:page.sel]);
            g_guide_down=0;
        }
        page.seen=page.sel;
        if(hit(X,top,navW,room))down-=io.MouseWheel*rowH*2;
        down=std::clamp(down,0.f,std::max(0.f,at.back()-room));
        page.visible=std::max(1,int(room/rowH)-1);
        focus::list(p(X,top),p(X+navW,low),0,count);
        dl->PushClipRect(p(X,top),p(X+navW,low),true);
        for(int i=0;i<count;++i){
            const float y=top+at[i]-down;
            if(y+headH<top||y>low)continue;
            if(rows[i].kind==neoui::ROW_HEADER){
                std::string wide;
                for(char c:rows[i].label)(wide+=c)+=' ';
                label(X+3,y+13,11,muted,wide,true);
                continue;
            }
            const bool on=page.sel==i,hot=hit(X,std::max(y,top),navW,std::min(y+rowH,low)-std::max(y,top));
            if(on||hot)box(X,y,navW-2,rowH-2,on?active:rail,4);
            if(on)box(X,y,3,rowH-2,focus::elsewhere()?muted:ruby,1);
            label(X+14,y+5,15,on||hot?ink:muted,fit_end(on?fb:fr,15*s,rows[i].label,(navW-24)*s),on);
            if(hot && io.MouseClicked[0])page.sel=i;
        }
        dl->PopClipRect();
        if(at.back()>room)box(X+navW+3,top+room*down/at.back(),3,room*room/at.back(),line,1);
        const auto chosen=std::find_if(g_guides.begin(),g_guides.end(),[&](const ag::guide::Page &g){return g.name==rows[page.sel].label;});
        if(chosen==g_guides.end())return;
        const ag::guide::Page &g=*chosen;
        /* at the right what the chosen one needs */
        const float dx=X+navW+26,dw=std::min(R-dx,680.f);
        auto words=[&](float x,float y,float fs,ImU32 c,const std::string &t,float width){
            dl->AddText(fr,fs*s,p(x,y),c,t.c_str(),nullptr,width*s);
            return fr->CalcTextSizeA(fs*s,FLT_MAX,width*s,t.c_str()).y/s;
        };
        float y=top-2;
        label(dx,y,23,ink,fit_end(fb,23*s,g.name,dw*s),true);
        y+=35;
        y+=words(dx,y,15,muted,g.lead,dw)+13;
        const auto does=guide_does(g);
        float bx=dx;
        for(size_t i=0;i<does.size();++i){
            const float bw=std::max(108.f,text_w(fb,14*s,does[i].label)/s+30);
            if(bx+bw>R&&bx>dx){bx=dx;y+=42;}
            spot(bx,y,bw,34,focus::BODY,"do "+std::to_string(i),-1,i?0:focus::HOME);
            if(btn(bx,y,bw,34,does[i].label,!i))after=does[i].go;
            bx+=bw+10;
        }
        y+=50;
        const float from=y,space=low-from;         /* (from here on it can be longer than the window) */
        if(hit(dx,from,R-dx,space))g_guide_down-=io.MouseWheel*60;
        g_guide_down=std::clamp(g_guide_down,0.f,g_guide_more);
        dl->PushClipRect(p(dx-2,from),p(R,low),true);
        y-=g_guide_down;
        auto heading=[&](const char *name){box(dx,y+3,3,16,ruby);label(dx+12,y,17,ink,name,true);y+=29;};
        /* on every console's page in this order: what you need, how to add it, what happens then */
        const bool console=!g.machines.empty();
        auto system_files=[&](){
            for(const auto &n:g.needs){
                const bool has=n.here>=n.files;
                const ImU32 c=has?SUCCESS:n.must&&g.id!="bios"?ACCENT:muted;
                if(has){                           /* it is there: a tick. Else an empty ring */
                    dl->AddCircleFilled(p(dx+11,y+10),8.5f*s,c,24);
                    const ImVec2 tick[]={p(dx+7,y+10.5f),p(dx+10,y+13.5f),p(dx+15.5f,y+7)};
                    dl->AddPolyline(tick,3,bg,0,1.9f*s);
                }else dl->AddCircle(p(dx+11,y+10),7.6f*s,c,24,1.8f*s);
                const std::string state=has?"you have it":n.here?std::to_string(n.here)+" of "+std::to_string(n.files)+" files are here":!n.must?"the games start without it":g.id=="bios"?"not added yet":"still needed";
                y+=words(dx+32,y,15,ink,n.what+(n.called.empty()?"":", "+n.called)+": "+state,dw-32)+8;
            }
            if(!g.without.empty())y+=words(dx,y,14.5f,muted,g.without,dw)+2;
        };
        if(console||!g.files.empty()||!g.packed.empty()){
            heading("What you need");
            float x=dx;
            for(const auto &ending:g.files){
                const float cw=text_w(fb,15*s,ending)/s+22;
                if(x+cw>dx+dw){x=dx;y+=34;}
                box(x,y,cw,28,shade,5);
                dl->AddRect(p(x,y),p(x+cw,y+28),line,5*s);
                label(x+11,y+5,15,ink,ending,true);
                x+=cw+8;
            }
            if(!g.files.empty())y+=36;
            if(!g.packed.empty())y+=words(dx,y,14.5f,muted,g.packed,dw);
            if(console&&(!g.needs.empty()||!g.without.empty())){
                y+=14;
                label(dx,y,15,ink,"System file (BIOS)",true);
                y+=25;
                system_files();
            }
            y+=18;
        }
        heading(console||g.id=="start"?"How to add it":"How to do it");
        for(size_t i=0;i<g.steps.size();++i){
            const std::string number=std::to_string(i+1);
            dl->AddCircleFilled(p(dx+11,y+10),11*s,active,28);
            label(dx+11-text_w(fb,13*s,number)/(2*s),y+2,13,ink,number,true);
            y+=std::max(22.f,words(dx+32,y,15,ink,g.steps[i],dw-32))+9;
        }
        y+=11;
        if(!console&&!g.needs.empty()){
            heading("Which consoles have one");
            system_files();
            y+=11;
        }
        if(!g.then.empty()||!g.online.empty()){
            heading("What happens then");
            auto point=[&](const std::string &name,const std::string &what){
                label(dx,y,15,ink,name,true);
                y+=words(dx+94,y,15,ink,what,dw-94)+10;
            };
            for(const auto &[name,what]:g.then)point(name,what);
            if(!g.online.empty())point("Online",g.online);
            y+=9;
        }
        if(!g.notes.empty()){
            heading("Good to know");
            for(const auto &note:g.notes){
                dl->AddCircleFilled(p(dx+11,y+10.5f),2.6f*s,muted,12);
                y+=words(dx+32,y,15,ink,note,dw-32)+8;
            }
        }
        dl->PopClipRect();
        g_guide_more=std::max(0.f,y+g_guide_down-low);
        if(g_guide_more>0)box(R+7,from+space*g_guide_down/(space+g_guide_more),3,space*space/(space+g_guide_more),muted,1);
        return;
    }
    if(!home && !ui.capturing() && !ui.pages.empty() &&
       (ui.pages.back().title=="SETTINGS" || ui.pages.back().title=="MAIN MENU")){
        auto &page=ui.pages.back();
        if(page.title=="SETTINGS")searchBox(settingsSearch,R-365,17,280,"Search settings");
        const auto rows=page.build();
        const int count=(int)rows.size();
        const bool more=page.title=="MAIN MENU";
        if(page.sel<0 || page.sel>=count || !rows[page.sel].enabled){
            page.sel=0;
            while(page.sel<count && !rows[page.sel].enabled)++page.sel;
            focus::now.sel=page.sel;
        }
        if(page.sel>=count)return;
        label(X,18,26,ink,more?"More":"AG Settings",true);
        spot(R-70,17,70,32,focus::TOP,"back");
        if(btn(R-70,17,70,32,"Back") || io.MouseClicked[1])after=[](){ui.pop();};
        auto heading=[&](float y,const std::string &name){
            box(X,y+4,3,16,ruby);
            label(X+12,y,18,ink,name,true);
        };
        if(more){
            // Row order follows the visible grid: tools, shortcuts, exit.
            page.visible=count;
            heading(69,"Library & maintenance");
            const char *names[]={"Rescan folders","Open games folder","Get all games ready","Updates",
                "Back to games","Public rooms","Private match","My profile","Friends","AG Settings","Quit launcher"};
            const char *details[]={"Look for new games in all folders","Browse local game files",
                "Also the ones you stopped","Check for launcher updates"};
            const int icons[]={9,11,12,13,0,8,3,7,6,4,14};
            float cardH=std::clamp((h-400)/2,84.f,115.f);
            float links=104+2*cardH+42;
            heading(links,"Quick access");
            for(int i=0;i<count;++i){
                bool tool=i<4,quit=i==10;
                float bw=quit?177.f:tool?(W-12)/2:(W-24)/3;
                float bh=quit?39.f:tool?cardH:55.f;
                float x=quit?R-bw:tool?X+(i%2)*(bw+12):X+((i-4)%3)*(bw+12);
                float y=quit?h-58:tool?104+(i/2)*(bh+12):links+35+((i-4)/3)*67;
                spot(x,y,bw,bh,focus::BODY,names[i],i);
                bool hot=hit(x,y,bw,bh),chosen=page.sel==i&&!focus::elsewhere();
                box(x,y,bw,bh,hot||chosen?active:rail,7);
                if(chosen&&!focus::now.keys)dl->AddRect(p(x,y),p(x+bw,y+bh),ACCENT,7*s,1.6f*s);
                float cy=y+bh/2;
                if(tool)box(x+14,cy-21,42,42,shade,7);
                shell_icon(dl,p(x+(tool?35:23),cy),s*(tool?1.2f:1.f),icons[i],quit?ACCENT:muted);
                float tx=x+(tool?70:44);
                label(tx,cy-(tool?23:10),tool?18:16,ink,names[i],true);
                if(tool){
                    std::string detail=i==3&&!update_version.empty()?"Available: "+update_version:details[i];
                    label(tx,cy+4,14,muted,fit_end(fr,14*s,detail,(bw-82)*s));
                }
                if(hot && io.MouseClicked[0]){page.sel=i;after=rows[i].activate;}
            }
            box(X,h-76,W,1,line);
            label(X,h-48,14,muted,fit_end(fr,14*s,nice(upper(status_line())),(W-200)*s));
            return;
        }

        // Compute sections from the live settings rows: folders and presets may appear or disappear.
        std::vector<int> sections;
        int tab=0;
        for(int i=0;i<count;++i)if(rows[i].kind==neoui::ROW_HEADER){
            if(i<page.sel)tab=(int)sections.size();
            sections.push_back(i);
        }
        /* a controller is used: tabs over the rows, as over the games; else a list beside them */
        const bool over=pads&&sections.size()>1;
        const float navW=std::clamp(W*.19f,135.f,200.f),panel=pads?X:X+navW+28,panelW=R-panel;
        auto choose=[&](int j){tab=j;page.sel=sections[j]+1;page.top=0;};
        box(X,over?102:65,W,1,line);
        if(over){
            std::vector<std::string> names;
            for(int at:sections)names.push_back(nice(rows[at].label));
            arcade::tab_row(dl,p(X,68),W*s,35*s,14*s,names,tab,false,lb,rb,[&](int j,ImVec2 a,ImVec2 b){
                focus::spot(a,b,focus::TABS,rows[sections[j]].label,-1,focus::LIVE|(j==tab?focus::HOME:0));
                const bool hot=arcade::over(a,b);
                if(hot&&io.MouseClicked[0])choose(j);
                return hot;
            });
        }
        if(!pads)box(panel-16,81,1,h-103,line);
        for(int j=0;!pads&&j<(int)sections.size();++j){
            float y=82+j*41;
            spot(X,y,navW,38,focus::PARTS,rows[sections[j]].label,-1,focus::LIVE|(j==tab?focus::HOME:0));
            bool hot=hit(X,y,navW,38);
            if(hot||j==tab)box(X,y,navW,38,j==tab?active:rail,3);
            if(j==tab)box(X,y,3,38,ruby);
            label(X+15,y+9,16,hot||j==tab?ink:muted,nice(rows[sections[j]].label),j==tab);
            if(hot&&io.MouseClicked[0])choose(j);
        }
        if(!over)label(panel,81,23,ink,nice(rows[sections[tab]].label),true);
        sections.push_back(count);
        const int first=sections[tab]+1,end=sections[tab+1];
        page.tabs=(int)sections.size()-1;page.tab_first=first;page.tab_end=end;
        const float top=over?117:125,room=h-top-105;
        float stride=std::clamp(room/7,49.f,66.f);
        int visible=page.visible=std::max(1,int((room+.1f)/stride));
        int &start=page.top;
        if(page.seen!=page.sel)start=std::clamp(start,page.sel-visible+1,page.sel);
        page.seen=page.sel;
        start=std::clamp(start,first,std::max(first,end-visible));
        focus::list(p(panel,top),p(R,top+stride*std::min(visible,end-first)),over?first:0,over?end:count);   /* (under a tab only its own rows) */
        if(io.MouseWheel && hit(panel,top,panelW,room) && end-first>visible){
            start=std::clamp(start+(io.MouseWheel<0?1:-1),first,end-visible);
        }
        for(int i=start;i<std::min(end,start+visible);++i){
            const auto &row=rows[i];
            float y=top+(i-start)*stride,bh=stride-5,cy=y+bh/2;
            bool hot=hit(panel,y,panelW,bh)&&row.enabled,selected=page.sel==i&&!focus::elsewhere();
            if(selected||hot)box(panel,y,panelW,bh,hot?active:rail,4);
            box(panel,y+bh+1,panelW,1,line);
            if(selected)box(panel,y+8,3,bh-16,ruby,1);
            auto set=[&](int d){
                page.sel=i;
                if(row.change)after=[fn=row.change,d](){fn(d);};
                else after=row.activate;
            };
            std::string value=row.value?nice(row.value()):"";
            std::string title=nice(row.label);
            if(row.label=="COLOURS")title="Theme";
            if(row.label=="GAME PICTURES")title="Default game artwork";
            if(row.label=="SCAN SUBFOLDERS")title="Scan subfolders";
            if(row.label=="LOOK")title="Neo Geo display filter";
            if(row.label=="SHAPE")title="Aspect ratio";
            if(row.label=="SIZE")title="Image scaling";
            if(row.label=="SOUND VOLUME")title="Game volume";
            bool toggle=row.change && (value=="On"||value=="Off");
            float right=R-16;
            if(toggle){
                bool on=value=="On";
                box(right-42,cy-11,42,22,on?ACCENT:shade,11);
                dl->AddCircleFilled(p(right-(on?11:31),cy),8*s,on?IM_COL32_WHITE:muted,24);
                label(right-75,cy-9,14,ink,value,true);
                right-=85;
                if(hot&&io.MouseClicked[0])set(1);
            }else if(row.change && (row.label=="COLOURS"||row.label=="TEXT SIZE")){
                const bool theme=row.label=="COLOURS";
                const char *options[]={"Small","Medium","Large","Dark","Light"};
                int num=theme?2:3,cur=theme?g_cfg.theme:g_cfg.text_size;
                right-=num*80;
                box(right,cy-16,num*80,32,shade,5);
                for(int j=0;j<num;++j){
                    float x=right+80*j;
                    bool hover=hit(x,cy-16,80,32);
                    if(cur==j||hover)box(x+2,cy-14,76,28,cur==j?ruby:line,4);
                    std::string opt=options[j+(theme?3:0)];
                    label(x+40-text_w(fb,14*s,opt)/(2*s),cy-9,14,cur==j?IM_COL32(0,0,0,255):ink,opt,true);
                    if(hover&&io.MouseClicked[0])set(j-cur);
                }
            }else if(row.change){
                right-=258;
                box(right,cy-16,258,32,shade,5);
                for(int dir:{-1,1}){
                    float x=right+(dir<0?0:226);
                    bool hover=hit(x,cy-16,32,32);
                    if(hover)box(x,cy-16,32,32,line,4);
                    label(x+10,cy-11,17,ink,dir<0?"<":">",true);
                    if(hover&&io.MouseClicked[0])set(dir);
                }
                if(row.label=="SOUND VOLUME"){
                    box(right+43,cy-2,105,4,line,2);
                    if(g_cfg.volume)box(right+43,cy-2,1.05f*g_cfg.volume,4,ruby,2);
                    dl->AddCircleFilled(p(right+43+1.05f*g_cfg.volume,cy),5*s,ink,20);
                    label(right+164,cy-9,14,ink,value,true);
                    if(hit(right+36,cy-15,119,30)&&io.MouseClicked[0]){
                        int target=std::clamp(int(std::round(((io.MousePos.x-pos.x)/s-right-43)/5.25f)),0,20);
                        set(target-g_cfg.volume/5);
                    }
                }else{
                    value=fit_end(fb,14*s,value,190*s);
                    label(right+129-text_w(fb,14*s,value)/(2*s),cy-9,14,ink,value,true);
                    if(hit(right+32,cy-16,194,32)&&io.MouseClicked[0])set(1);
                }
            }else{
                if(row.activate){label(right-12,cy-12,18,muted,">",true);right-=28;}
                value=fit_end(fr,14*s,value,W*.45f*s);
                right-=text_w(fr,14*s,value)/s;
                label(right,cy-9,14,muted,value);
                if(hot&&io.MouseClicked[0])set(1);
            }
            label(panel+13,cy-10,16,row.value_col==neoui::COL_RED?ACCENT:ink,
                  fit_end(selected?fb:fr,16*s,title,(right-panel-28)*s),selected);
        }
        if(end-first>visible)box(R+7,top+room*(start-first)/(end-first),3,room*visible/(end-first),muted,1);
        box(panel,h-93,panelW,1,line);
        ui.foot_room=93;
        std::string help=nice(rows[page.sel].desc);
        if(rows[page.sel].label=="COLOURS")help="Choose a dark or light theme for the launcher.";
        if(rows[page.sel].label=="GAME PICTURES")help="Official covers download once per game. Custom artwork in Game options takes priority.";
        if(help.empty())help="Changes are saved automatically.";
        dl->PushClipRect(p(panel,h-86),p(R,h-32),true);
        dl->AddText(fr,14*s,p(panel,h-83),muted,help.c_str(),nullptr,panelW*s);
        dl->PopClipRect();
        if(!ui.pad_used)label(panel,h-26,13,muted,"PgUp / PgDn: category     Left / Right: adjust     Esc: back");
        return;
    }
    auto relativeTime=[](long long stamp)->std::string{
        if(stamp<=0)return "Time unavailable";
        auto diff=std::max(0LL,(long long)std::time(nullptr)-stamp);
        if(diff<60)return "Just now";
        if(diff<3600)return std::to_string(diff/60)+" min ago";
        if(diff<86400)return std::to_string(diff/3600)+" hr ago";
        return last_played_text(stamp).substr(0,10);
    };
    // Crop only wide artwork slots. The grid fits entire covers.
    auto gameBanner=[&](const Game &g,float x,float y,float bw,float bh){
        const Pic *pic=picture_for(g,true);
        bool dedicated=pic!=nullptr;
        if(!pic)pic=picture_for(g);
        if(!pic)return false;
        if(g_cfg.banner_style==1&&!dedicated&&bh>=100&&pic->soft){   /* a cover in a large banner: whole, before its own colours */
            draw_soft(dl,*pic,p(x,y),p(x+bw,y+bh),6*s,IM_COL32(150,150,150,255));
            float ch=bh-20,cw=ch*pic->shape;
            if(cw>bw-20){cw=bw-20;ch=cw/pic->shape;}
            const float cx=x+(bw-cw)/2,cy=y+(bh-ch)/2;
            dl->AddImageRounded((ImTextureID)(intptr_t)pic->tex,p(cx,cy),p(cx+cw,cy+ch),ImVec2(0,0),ImVec2(1,1),IM_COL32_WHITE,4*s);
            return true;
        }
        float ratio=bw/bh;
        const float in=dedicated?1.f:.90f;   /* (a flyer has a frame round it: left out) */
        float u=in*std::min(1.f,ratio/pic->shape),v=in*std::min(1.f,pic->shape/ratio);
        float y0=(1-v)*(dedicated?.5f:.30f);
        dl->AddImageRounded((ImTextureID)(intptr_t)pic->tex,p(x,y),p(x+bw,y+bh),
            ImVec2((1-u)/2,y0),ImVec2((1+u)/2,y0+v),IM_COL32_WHITE,6*s);
        return true;
    };
    auto landscape=[&](const LocalArt &pic,int frame,float x,float y,float bw,float bh){
        box(x,y,bw,bh,shade,6);
        if(pic.tex){pic.paint(dl,p(x,y),p(x+bw,y+bh),6*s,frame);return;}
        // A dusk skyline for profiles without a local background.
        dl->AddRectFilledMultiColor(p(x,y),p(x+bw,y+bh),shade,shade,active,rail);
        dl->AddCircleFilled(p(x+bw*.73f,y+bh*.43f),bh*.32f*s,ruby,64);
        for(int j=0;j<5;++j)box(x+bw*.73f-bh*.38f,y+bh*(.43f+.07f*j),bh*.76f,1+j*.45f,shade);
        const float peaks[]={.72f,.56f,.78f,.46f,.65f,.37f,.58f,.29f,.65f,.49f,.7f,.42f,.74f};
        for(int layer=0;layer<2;++layer)for(int k=0;k<12;++k){
            float a=x+bw*k/12,b=x+bw*(k+1)/12;
            float ya=y+bh*(layer?peaks[12-k]+.21f:peaks[k]);
            float yb=y+bh*(layer?peaks[11-k]+.21f:peaks[k+1]);
            dl->AddQuadFilled(p(a,ya),p(b,yb),p(b,y+bh),p(a,y+bh),layer?rail:active);
        }
        for(int j=0;j<68;j++){
            float unit=bw/68,px=x+j*unit;
            int levels=1+((j*31+j*j*13)%7);
            float floor=bh*.038f,by=y+bh-(levels+1)*floor;
            box(px,by,unit+0.4f,y+bh-by,shade);
            for(int k=0;k<levels;k++)if((k*7+j)%3)
                box(px+unit*.23f,by+(k+.5f)*floor,unit*.38f,floor*.31f,j%5==0?ruby:line);
        }
    };
    auto portrait=[&](const LocalArt &pic,float x,float y,float side){
        box(x-3,y-3,side+6,side+6,bg,10);
        box(x,y,side,side,active,8);
        if(pic.tex)pic.paint(dl,p(x,y),p(x+side,y+side),8*s);
        else{
            std::string initials=player.empty()?"AG":upper(player.substr(0,1));
            float fs=side*.38f;
            label(x+(side-text_w(fb,fs*s,initials)/s)/2,y+(side-text_h(fb,fs*s)/s)/2,fs,ink,initials,true);
        }
    };
    const float bannerH=std::clamp(h*.273f,158.f,235.f);
    if(!home && !ui.capturing() && !ui.pages.empty()){
        auto &page=ui.pages.back();
        const auto &t=page.title;
        bool edit=t=="EDIT PROFILE",gameArt=t=="GAME ARTWORK",friends=t=="FRIENDS",
             pub=t=="PUBLIC LOBBY",priv=t=="ONLINE",hosting=t=="CHOOSE PUBLIC GAME",
             entry=t=="ADD A FRIEND",renamePlayer=t=="MY NAME ONLINE",removing=t=="REMOVE FRIEND?",
             review=t=="JOIN PUBLIC MATCH",picking=t=="HOST A MATCH: WHICH GAME?";
        if(edit||gameArt||friends||pub||priv||hosting||entry||renamePlayer||removing||review||picking){
            if(friends)searchBox(friendSearch,X,73,W-164,"Search friends");
            if(pub&&!online_service().empty())searchBox(roomSearch,X,73,W-240,"Search rooms by game or host");
            const auto rows=page.build();
            int count=(int)rows.size();
            if(page.sel<0 || page.sel>=count || !rows[page.sel].enabled)page.sel=focus::now.sel=priv?1:(entry||renamePlayer||review)?2:0;
            page.visible=count;
            int zone=focus::BODY;   /* the part of the page what follows is in */
            bool whole=false;       /* (the three parts of a stepper are one thing) */
            auto control=[&](int i,float x,float y,float bw,float bh,std::string caption,bool primary=false,int dir=0){
                if(!whole && rows[i].enabled)spot(x,y,bw,bh,zone,"row",i);
                if(btn(x,y,bw,bh,caption,primary)){
                    page.sel=i;
                    if(dir || !rows[i].activate)after=[change=rows[i].change,dir](){if(change)change(dir?dir:1);};
                    else after=rows[i].activate;
                }
                if(page.sel==i && !dir && !focus::now.keys)box(x+4,y+bh+2,bw-8,2,ruby,1);
            };
            auto step=[&](int i,float x,float y,float bw,const std::string &caption){
                if(rows[i].enabled)spot(x,y,bw,36,zone,"row",i,focus::STEPS);
                whole=true;
                control(i,x,y,32,36,"<",false,-1);
                control(i,x+37,y,bw-74,36,fit_end(fb,14*s,caption,(bw-86)*s));
                control(i,x+bw-32,y,32,36,">",false,1);
                whole=false;
            };
            auto section=[&](float x,float y,const std::string &name){
                box(x,y+3,3,16,ruby);
                label(x+12,y,18,ink,name,true);
            };
            auto wrap=[&](float x,float y,float width,const std::string &msg){
                dl->AddText(fr,14*s,p(x,y),muted,msg.c_str(),nullptr,width*s);
            };
            auto back=[](){ui.pop();};
            if(io.MouseClicked[1])after=back;
            spot(R-70,17,70,32,focus::TOP,"back");
            if(btn(R-70,17,70,32,"Back"))after=back;
            label(X,18,26,ink,edit?"Edit profile":gameArt?"Game artwork":friends?"Friends":
                  priv?"Private match":hosting?"Host a public match":entry?"Add a friend":renamePlayer?"Edit name":
                  removing?"Friends":review?"Review match":picking?"Choose a game":"Public rooms",true);
            if(entry || renamePlayer || removing || review){
                float width=std::min(600.f,W),left=X+(W-width)/2,top=g_letters?66.f:std::max(80.f,(h-310)/2);
                box(left,top,width,270,shade,9);
                section(left+24,top+22,entry?"Friend's player ID":renamePlayer?"Display name":review?"Match details":"Remove this friend?");
                if(entry || renamePlayer){
                    spot(left+24,top+67,width-48,53,focus::BODY,"typed",-1,focus::TYPES);
                    box(left+24,top+67,width-48,53,rail,6);
                    label(left+39,top+78,22,ink,rows[1].value(),true);
                    wrap(left+24,top+137,width-48,entry?"Type the complete ID, including # and the four-character tag. Example: Ali#7K2Q.":
                         "Type up to 10 characters. Use Backspace to delete. Your four-character tag stays the same.");
                    if(entry)control(3,left+24,top+205,112,38,"Paste ID");
                }else{
                    label(left+24,top+65,22,ink,fit_end(fb,22*s,review?rows[0].value():rows[1].label.substr(7),(width-48)*s),true);
                    if(review)label(left+24,top+100,16,muted,fit_end(fr,16*s,"Hosted by "+rows[1].value(),(width-48)*s));
                    wrap(left+24,top+139,width-48,rows[review?2:1].desc);
                }
                if(removing)control(0,left+width-251,top+205,91,38,"Cancel");
                else{
                    spot(left+width-251,top+205,91,38,focus::BODY,"cancel");
                    if(btn(left+width-251,top+205,91,38,"Cancel"))after=back;
                }
                control(removing?1:2,left+width-150,top+205,126,38,entry?"Add friend":renamePlayer?"Save name":
                        review?(g_looking?"Connecting...":"Join match"):"Remove",true);
            }else if(edit){
                landscape(art[1],savedFrame,X,66,W,bannerH);
                float base=66+bannerH;
                portrait(art[0],X+18,base-42,84);
                label(X+120,base+11,19,ink,fit_end(fb,19*s,player.empty()?"Local player":player,(W-375)*s),true);
                control(0,R-237,base+10,103,33,"Edit name");
                control(1,R-125,base+10,125,33,"Copy player ID");
                float y=base+72,bw=(W-16)*.39f,bx=X+bw+16;
                box(X,y,bw,201,shade,7);box(bx,y,R-bx,201,shade,7);
                section(X+16,y+14,"Avatar");
                section(bx+16,y+14,"Background");
                portrait(art[0],X+bw/2-41,y+49,82);
                float thumbH=std::min(82.f,(R-bx-32)*bannerH/W);
                landscape(art[1],savedFrame,bx+16,y+90-thumbH/2,R-bx-32,thumbH);
                control(3,X+16,y+149,bw-105,34,"Choose avatar",true);
                control(4,X+bw-80,y+149,64,34,"Reset");
                control(5,bx+16,y+149,R-bx-202,34,"Choose image",true);
                control(7,R-177,y+149,88,34,"Reframe");
                control(6,R-80,y+149,64,34,"Reset");
                label(X,y+219,14,muted,"PNG or JPEG, up to 16 MB. Your images stay on this PC.");
            }else if(gameArt){
                const auto &g=artworkGame;
                label(X,66,19,muted,fit_end(fb,19*s,g.title,W*s),true);
                float bw=(W-16)*.38f,bx=X+bw+16;
                float ph=std::clamp(h-350.f,210.f,340.f);
                box(X,107,bw,ph+134,shade,8);
                box(bx,107,R-bx,ph+134,shade,8);
                section(X+16,122,"Game cover");
                section(bx+16,122,"Widescreen banner");
                draw_pic(dl,g,p(X+16,161),p(X+bw-16,161+ph),5*s,0,true,true,g_cfg.thumb_style==2);
                float bh=std::min(ph,(R-bx-32)*std::clamp(h*.31f,160.f,250.f)/(W*.56f));
                if(!gameBanner(g,bx+16,161+(ph-bh)/2,R-bx-32,bh))
                    label(bx+16,151+ph/2,15,muted,"Choose a landscape image");
                control(0,X+16,181+ph,bw-105,36,"Choose cover",true);
                control(1,X+bw-80,181+ph,64,36,"Reset");
                control(2,bx+16,181+ph,R-bx-105,36,"Choose banner",true);
                control(3,R-80,181+ph,64,36,"Reset");
                wrap(X,260+ph,W,"Use a portrait cover and a wide banner (about 2.4:1). Without a banner, the cover is used.");
                label(X,297+ph,14,muted,"PNG or JPEG, up to 16 MB. Reset removes only the launcher copy.");
            }else if(priv){
                const bool service=rows[3].kind==neoui::ROW_CHOICE;
                float left=W*.54f,rx=X+left+50,inner=R-rx;
                const float coverH=std::clamp(h-445.f,137.f,210.f),form=119+coverH;
                box(X+left+25,83,1,form+118,line);
                section(X,78,"Host a match");
                section(rx,78,"Join a match");
                const auto game=game_copy(g_host_key);
                box(X,108,left,coverH,shade,6);
                if(game.path.empty()||!gameBanner(game,X,108,left,coverH))
                    shell_icon(dl,p(X+left/2,108+coverH/2),s*2,3,muted);
                label(X,form+8,15,ink,"Game");
                step(1,X+68,form,left-68,rows[1].value());
                if(service){
                    label(X,form+54,15,ink,"Players");
                    step(2,X+68,form+46,left-68,rows[2].value());
                    label(X,form+100,15,ink,"Access");
                    step(3,X+68,form+92,left-68,nice(rows[3].value()));
                }
                const int hostRow=service?4:2;
                const float createY=form+(service?144:50);
                control(hostRow,X,createY,left,39,rows[hostRow].value?"Preparing game...":"Create room",true);
                auto hint=rows[hostRow].desc;
                if(!hint.empty())hint[0]=(char)toupper((unsigned char)hint[0]);
                wrap(X,createY+52,left,hint+".");
                if(service){
                    wrap(rx,116,inner,ui.pad_used?pad_key(SDL_CONTROLLER_BUTTON_A)+" on the field opens letters: enter the 6-character code from your host.":std::string("Enter the 6-character code from your host or paste it from the clipboard."));
                    spot(rx,181,inner-78,55,focus::BODY,"code",-1,focus::TYPES);
                    box(rx,181,inner-78,55,shade,5);
                    dl->AddRect(p(rx,181),p(R-78,236),line,5*s);
                    auto code=rows[privateJoinRow-1].value();
                    label(rx+(inner-78-text_w(fb,28*s,code)/s)/2,191,28,ink,code,true);
                    control(privateJoinRow-1,R-70,181,70,55,"Paste");
                    control(privateJoinRow,rx,256,inner,39,g_looking?"Connecting...":"Join match",true);
                }else{
                    wrap(rx,116,inner,"Short codes are unavailable. Copy the long code from your host, then open Direct join.");
                    control(4,rx,256,inner,39,"Direct join",true);
                }
                section(rx,329,"Match options");
                control(service?9:6,rx,365,inner,35,fit_end(fb,14*s,player.empty()?"Set online name":player,(inner-16)*s));
                control(service?10:7,rx,412,inner,35,"Online options");
                if(service)control(11,rx,459,inner,35,"Direct codes");
            }else if(pub && count==1){
                section(X,96,"Public rooms are not set up");
                wrap(X,139,W,rows[0].desc);
                control(0,X,195,164,36,"Return");
            }else if(pub||friends){
                const int n=std::max(0,count-3);
                std::vector<const PublicMatch*> rooms;
                if(pub){
                    for(const auto &m:lobby.matches)if(visible_room(m))rooms.push_back(&m);
                    zone=focus::TOP;
                    control(1,R-336,17,100,33,lobby_request.valid()?"Checking...":"Refresh");
                    control(0,R-225,17,142,33,"+ Create room",true);
                    std::string gameLabel="All games";
                    if(!roomFilter.empty()){
                        gameLabel=roomFilter;
                        for(const auto &m:lobby.matches)if(m.game==roomFilter)gameLabel=m.title;
                    }
                    spot(R-226,73,226,34,focus::TOP,"filter");
                    if(btn(R-226,73,226,34,fit_end(fb,14*s,gameLabel,188*s)+"    v")){
                        after=[](){
                            ui.push("FILTER ROOMS",[snapshot=lobby.matches](){
                                std::vector<Row> choices{neoui::action("All games",[](){roomFilter.clear();ui.pop();ui.pages.back().sel=0;})};
                                std::set<std::string> seen;
                                for(const auto &m:snapshot)if(seen.insert(m.game).second)
                                    choices.push_back(neoui::action(m.title,[id=m.game](){roomFilter=id;ui.pop();ui.pages.back().sel=0;}));
                                return choices;
                            });
                        };
                    }
                }else{
                    zone=focus::TOP;
                    control(0,R-220,17,137,33,"+ Add friend",true);
                    control(1,R-149,73,149,34,"Copy my ID");
                }
                zone=focus::LIST;
                const float top=158,rowH=pub?61:58,foot=pub?106:62;
                const float hostX=X+W*.44f,waitX=X+W*.63f,pingX=X+W*.75f;
                if(pub){
                    label(X+12,126,14,muted,"Game",true);
                    label(hostX,126,14,muted,"Host",true);
                    label(waitX,126,14,muted,"Waiting",true);
                    label(pingX,126,14,muted,"Est. ping",true);
                }else section(X,123,"Saved players ("+std::to_string(n)+")");
                box(X,top-1,W,1,line);
                int visible=page.visible=std::max(1,int((h-top-foot)/rowH));
                if(!n){
                    bool filtered=pub?!roomSearch.query.empty()||!roomFilter.empty():!friendSearch.query.empty();
                    label(X+18,top+29,19,ink,pub&&!lobby_loaded?"Checking for rooms...":pub&&!lobby.ok?"Lobby unavailable":
                         filtered?"No results":pub?"No open rooms":"No saved players",true);
                    wrap(X+18,top+66,W-36,pub&&!lobby_loaded?"Waiting for the match service.":pub&&!lobby.ok?
                         "Retrying automatically. You can still use private direct codes.":filtered?"Clear the search or change the filter.":
                         pub?"Create a room or wait for a host to start a match.":"Add a player by ID. Previous opponents also appear here.");
                }else{
                    int &start=page.top;
                    if(page.seen!=page.sel)start=page.sel>=3?std::clamp(start,page.sel-3-visible+1,page.sel-3):0;
                    page.seen=page.sel;
                    start=std::clamp(start,0,std::max(0,n-visible));
                    focus::list(p(X,top),p(R,top+rowH*std::min(n,visible)),3,count);
                    if(n>visible && io.MouseWheel && hit(X,top,W,rowH*visible)){
                        start=std::clamp(start+(io.MouseWheel<0?1:-1),0,n-visible);
                    }
                    auto matchArt=[&](const PublicMatch &m,float x,float y,float width,float height){
                        Game local;
                        {
                            std::lock_guard<std::mutex> lock(g_mx);
                            for(const auto &g:g_games)if(is_match(g,m.game)){local=g;break;}
                        }
                        if(local.path.empty()||!gameBanner(local,x,y,width,height)){
                            box(x,y,width,height,shade,4);
                            shell_icon(dl,p(x+width/2,y+height/2),s,8,muted);
                        }
                    };
                    for(int j=start;j<std::min(n,start+visible);++j){
                        int i=j+3;
                        float y=top+(j-start)*rowH;
                        bool hot=hit(X,y,W,rowH);
                        if(hot&&io.MouseClicked[0])page.sel=i;
                        if(page.sel==i||hot)box(X,y,W,rowH-1,page.sel==i?active:rail,4);
                        box(X,y+rowH-1,W,1,line);
                        if(page.sel==i)dl->AddRect(p(X,y),p(R,y+rowH-1),ACCENT,4*s,1.5f*s);
                        if(pub){
                            const auto &m=*rooms[j];
                            float aw=W*.149f;
                            matchArt(m,X+10,y+9,aw,42);
                            label(X+aw+21,y+19,16,ink,fit_end(fb,16*s,m.title,(hostX-X-aw-32)*s),true);
                            label(hostX,y+20,14,ink,fit_end(fr,14*s,m.name,(waitX-hostX-8)*s));
                            label(waitX,y+20,14,muted,m.waiting.empty()?"-":m.waiting);
                            int ms=m.ping.empty()?-1:(int)std::clamp(std::strtol(m.ping.c_str()+1,nullptr,10),0L,99999L);
                            for(int k=0;k<4;k++)box(pingX+4*k,y+36-4-k*3,2.5f,4+k*3,
                                ms<0||k>(ms<80?3:ms<150?2:1)?line:ms<100?IM_COL32(48,180,98,255):ACCENT);
                            label(pingX+20,y+20,14,ink,fit_end(fr,14*s,m.ping.empty()?"n/a":m.ping,(R-pingX-118)*s));
                            control(i,R-89,y+13,78,33,"Review");
                        }else{
                            auto name=rows[i].label;
                            box(X+12,y+9,40,40,line,6);
                            label(X+25,y+17,17,ink,upper(name.substr(0,1)),true);
                            label(X+66,y+17,16,ink,fit_end(fb,16*s,name,(W-302)*s),true);
                            spot(R-202,y+12,92,33,focus::LIST,"copy "+name,-1,0,i);
                            if(btn(R-202,y+12,92,33,"Copy ID"))
                                after=[name](){ui.say(plat_clipboard_set(name.c_str())==0?"PLAYER ID COPIED":"COPY FAILED");};
                            control(i,R-100,y+12,90,33,"Remove");
                        }
                    }
                    if(n>visible)box(R+7,top+visible*rowH*start/n,3,visible*rowH*visible/n,muted,1);
                    if(pub){
                        int index=page.sel>=3?page.sel-3:start;
                        const auto &m=*rooms[index];
                        box(X,h-96,W,67,rail,6);
                        matchArt(m,X+10,h-88,136,51);
                        label(X+160,h-89,17,ink,fit_end(fb,17*s,m.title,(W-316)*s),true);
                        label(X+160,h-61,14,muted,fit_end(fr,14*s,"Host: "+m.name,(W-316)*s));
                        spot(R-136,h-81,123,36,focus::BODY,"review",-1,0,index+3);
                        if(btn(R-136,h-81,123,36,"Review room",true))after=rows[index+3].activate;
                    }
                }
                if(pub)label(X,h-23,13,muted,"Refreshes every 5 seconds. Public hosts share their name and game. Direct connections may reveal your IP.");
                else label(X,h-41,14,muted,"My player ID: "+(player.empty()?std::string("Not set"):player));
            }else{
                // Both game pickers retain the native order for keyboard and controller navigation.
                int first=picking?0:1;
                int n=first<count&&rows[first].enabled?count-first:0;
                section(X,81,picking?"Private match":"Open to everyone");
                if(hosting){
                    zone=focus::HERO;
                    label(R-210,85,14,muted,"Players");
                    step(0,R-148,76,148,rows[0].value());
                    wrap(X,124,W,public_notice);
                }else wrap(X,124,W,"Select a game and review your settings before hosting.");
                zone=focus::LIST;
                float top=178,stepH=59;
                int visible=page.visible=std::max(1,int((h-top-14)/stepH));
                if(!n)label(X,top,16,muted,"No game here plays online yet. Games whose online play is not tested yet cannot be hosted.");
                else{
                    int &start=page.top;
                    if(page.seen!=page.sel)start=page.sel>=first?std::clamp(start,page.sel-first-visible+1,page.sel-first):0;
                    page.seen=page.sel;
                    start=std::clamp(start,0,std::max(0,n-visible));
                    focus::list(p(X,top),p(R,top+stepH*std::min(n,visible)),first,count);
                    if(n>visible && io.MouseWheel && hit(X,top,W,h-top)){
                        start=std::clamp(start+(io.MouseWheel<0?1:-1),0,n-visible);
                    }
                    for(int j=start;j<std::min(n,start+visible);++j){
                        float y=top+(j-start)*stepH;
                        int i=first+j;
                        if(page.sel==i)box(X,y,W,stepH-1,active,4);
                        box(X,y+stepH-1,W,1,line);
                        shell_icon(dl,p(X+25,y+29),s,0,muted);
                        label(X+53,y+18,17,ink,fit_end(fb,17*s,rows[i].label,(W-198)*s),true);
                        control(i,R-116,y+12,100,34,hosting?"Host":"Select");
                    }
                    if(n>visible)box(R+7,top+visible*stepH*start/n,3,visible*stepH*visible/n,muted,1);
                }
            }
            if(g_pic_more&&redraw_in_ms)*redraw_in_ms=std::min(*redraw_in_ms,(Uint32)30);
            return;
        }
    }
    if(!home && !ui.capturing() && !ui.pages.empty() && (preview || ui.pages.back().title=="PROFILE")){
        if(io.MouseClicked[1])after=[](){ui.pop();};
        auto &profile=ui.pages.back();
        const auto actions=profile.build();
        profile.visible=(int)actions.size();
        profile.sel=focus::now.sel=std::clamp(profile.sel,0,profile.visible-1);
        label(X,18,26,ink,preview?(artReset?"Reset to default?":artSlot?"Background preview":"Avatar preview"):"My profile",true);
        const auto &banner=preview && artSlot==1 && !reposition?draftArt:art[1];
        const auto &avatar=preview && artSlot==0?draftArt:art[0];
        landscape(banner,preview && artSlot==1?draftFrame:savedFrame,X,66,W,bannerH);
        float base=66+bannerH;
        const float side=std::min(118.f,bannerH-32);
        float ay=66+(bannerH-side)/2;
        if(!preview){
            dl->AddRectFilledMultiColor(p(X,66),p(X+W*.46f,base),shade,(shade&0xffffff)|0x99000000,(shade&0xffffff)|0x99000000,shade);
            dl->AddRectFilledMultiColor(p(X+W*.46f,66),p(X+W*.68f,base),
                (shade&0xffffff)|0x99000000,shade&0xffffff,shade&0xffffff,(shade&0xffffff)|0x99000000);
            dl->AddRect(p(X,66),p(R,base),line,5*s);
        }
        portrait(avatar,X+22,ay,side);
        const float nameX=X+side+41;
        label(nameX,ay+2,29,ink,fit_end(fb,29*s,g_cfg.net_name.empty()?"Local player":g_cfg.net_name,(W-side-220)*s),true);
        label(nameX,ay+43,15,ink,player.empty()?"No online ID":player);
        if(!preview)spot(nameX,ay+side-31,93,31,focus::BODY,"copy");
        if(!preview && btn(nameX,ay+side-31,93,31,"Copy ID"))after=copy_player_id;
        for(int i=0;i<(preview?2:4);++i){
            float ax=i==0?R-218:i==1?R-261:i==2?R-154:R-70;
            float by=(i==0||i==3)?17:base-50,aw=i==0?136:i==1?95:i==2?137:70;
            if(preview){ax=R-205+i*106;by=17;aw=96;}
            spot(ax,by,aw,33,by<20?focus::TOP:focus::BODY,"row",i);
            if(btn(ax,by,aw,33,actions[i].label,i==(preview?1:0))){
                profile.sel=i;
                after=actions[i].activate;
            }
            if(profile.sel==i&&!focus::now.keys)box(ax+5,by+35,aw-10,2,ruby);
        }
        if(preview){
            if(actions.size()==3){
                float y=base+81;
                label(X,y,19,ink,"Background framing",true);
                bool vertical=banner.ratio<W/bannerH;
                label(X,y+36,14,muted,vertical?"Move the crop from top to bottom or fit the entire image.":
                                              "Move the crop from left to right or fit the entire image.");
                float cw=(W-40)/6;
                spot(X,y+76,W,38,focus::BODY,"row",2,focus::STEPS);
                for(int i=0;i<6;++i){
                    const char *captions[]={vertical?"Top":"Left","25%","Center","75%",vertical?"Bottom":"Right","Fit image"};
                    float x=X+i*(cw+8);
                    if(btn(x,y+76,cw,38,captions[i],draftFrame==i)){
                        draftFrame=i;profile.sel=2;
                    }
                    if(profile.sel==2 && draftFrame==i && !focus::now.keys)box(x+4,y+117,cw-8,2,ruby);
                }
            }else label(X,base+79,15,muted,artReset?"Reset removes the local copy only.":"Check the square crop before saving.");
            return;
        }
        int total=0,favs=0;
        long long seconds=0;
        std::vector<Game> played,stars;
        {
            std::lock_guard<std::mutex> lock(g_mx);
            for(const auto &g:g_games)if(counted(g)){
                ++total;
                if(g.favourite){++favs;if(stars.size()<3)stars.push_back(g);}
                seconds+=g.play_seconds;
                if(g.last_played||g.play_seconds)played.push_back(g);
            }
        }
        const std::string stats[]={std::to_string(total),std::to_string(favs),
            std::to_string(online_people().size()),seconds?play_time_text(seconds):"0 MIN"};
        const char *captions[]={"Games","Favorites","Friends","Play time"};
        box(X,base+7,W,1,line);
        for(int i=0;i<4;++i){
            float cx=X+W*(i+.5f)/4;
            if(i)box(X+W*i/4,base+17,1,42,line);
            label(cx-text_w(fb,20*s,stats[i])/(2*s),base+11,20,ink,stats[i],true);
            label(cx-text_w(fr,14*s,captions[i])/(2*s),base+37,14,muted,captions[i]);
        }
        const float y=base+75,half=(W-15)/2,right=X+half+15,ph=h-y-19;
        for(float x:{X,right}){
            dl->AddRect(p(x,y),p(x+half,y+ph),line,6*s);
            label(x+15,y+10,19,ink,x==X?"Favorite games":mostPlayed?"Most played":"Recent activity",true);
        }
        spot(right+half-118,y+9,104,26,focus::BODY,"most");
        if(btn(right+half-118,y+9,104,26,mostPlayed?"Recent":"Most played"))
            after=[](){mostPlayed=!mostPlayed;};
        auto option=[&](const Game &g,float x,float top,float bw,float bh){
            spot(x,top,bw,bh,focus::BODY,(x<right?"favorite ":"played ")+g.key());
            if(!hit(x,top,bw,bh))return;
            dl->AddRect(p(x,top),p(x+bw,top+bh),ruby,4*s,1.5f*s);
            if(io.MouseClicked[0])after=[key=g.key()](){game_options_page(key);};
        };
        if(stars.empty())label(X+15,y+65,14,muted,"Choose a heart in the Library to add a game.");
        float cw=(half-50)/3,ch=std::min(cw*1.5f,ph-100);
        for(int i=0;i<(int)stars.size();++i){
            const auto &g=stars[i];float x=X+15+i*(cw+10);
            draw_pic(dl,g,p(x,y+48),p(x+cw,y+48+ch),4*s,0,true,true);
            label(x,y+53+ch,14,ink,fit_end(fb,14*s,g.title,cw*s),true);
            label(x,y+72+ch,13,muted,library_system(g));
            option(g,x,y+48,cw,ch);
        }
        std::stable_sort(played.begin(),played.end(),[](const Game &a,const Game &b){
            return mostPlayed?a.play_seconds>b.play_seconds:a.last_played>b.last_played;
        });
        if(played.empty())label(right+15,y+65,14,muted,"Play a game to see your activity here.");
        float rh=std::min((ph-55)/3,97.f);
        for(int i=0;i<3&&i<(int)played.size();++i){
            const auto &g=played[i];float ry=y+46+rh*i,aw=half*.30f;
            box(right+12,ry,half-24,1,line);
            if(!gameBanner(g,right+13,ry+9,aw,rh-17))
                draw_pic(dl,g,p(right+13,ry+9),p(right+13+aw,ry+rh-8),4*s,0,true);
            float tx=right+aw+24,tw=half-aw-38;
            label(tx,ry+rh/2-21,15,ink,fit_end(fb,15*s,g.title,tw*s),true);
            std::string detail=library_system(g);
            detail+="   /   "+(mostPlayed?play_time_text(g.play_seconds):relativeTime(g.last_played));
            label(tx,ry+rh/2+3,13,muted,fit_end(fr,13*s,detail,tw*s));
            option(g,right+8,ry+2,half-16,rh-3);
        }
        if(g_pic_more&&redraw_in_ms)*redraw_in_ms=std::min(*redraw_in_ms,(Uint32)30);
        return;
    }
    if(!home){
        neoui::Style st;
        st.status=status_line();
        if(pads)st.pad=pad_key;
        st.bar=pads;
        st.help="Enter: select    Esc: back    Left / Right: change";
        st.quiet=true;
        ui.draw_page(dl,p(L,0),ImVec2(size.x-L*s,size.y),st,s,redraw_in_ms);
        return;
    }
    auto &pg=ui.pages.front();
    label(X,22,26,ink,g_filter==F_RECENT?"Recently played":g_filter==F_FAVOURITES?"Favorites":"Library",true);
    const bool savedView=g_filter==F_FAVOURITES, historyView=g_filter==F_RECENT;
    const bool imports=!savedView&&!historyView;
    const float ends=pads?capW+7:0;   /* (what the buttons take at each end of the tabs) */
    float qw=std::min(288.f,W-460),q=R-qw-(imports?234.f:historyView?135.f+2*ends:0.f);
    spot(q,19,qw,34,focus::TOP,"search",-1,focus::TYPES);
    bool inside=hit(q,19,qw,34);
    if(io.MouseClicked[0]){lib_focus=inside;if(inside)SDL_StartTextInput();}
    box(q,19,qw,34,shade,4);dl->AddRect(p(q,19),p(q+qw,53),lib_focus?ruby:line,4*s);
    shell_icon(dl,p(q+16,36),s,9,muted);
    label(q+32,27,15,lib_query.empty()?muted:ink,fit_end(fr,15*s,lib_query.empty()?(savedView?"Search favorites":historyView?"Search history":"Search games"):lib_query,(qw-56)*s));
    if(lib_focus)box(q+31+text_w(fr,15*s,fit_end(fr,15*s,lib_query,(qw-56)*s))/s,27,1,18,ruby);
    if(historyView)spot(R-124-ends,19,124,34,focus::TOP,"dates");
    if(historyView&&pads){key(R-124-2*ends,27.5f,lb);key(R-capW,27.5f,rb);}
    if(historyView&&btn(R-124-ends,19,124,34,historyDays==7?"Last 7 days":historyDays==30?"Last 30 days":"All time"))
        after=[](){library_dates();};
    if(!lib_query.empty()){
        shell_icon(dl,p(q+qw-13,36),s,10,ink);
        if(hit(q+qw-24,19,24,34)&&io.MouseClicked[0]){lib_query.clear();library_reset();}
    }
    if(imports)spot(R-224,19,106,34,focus::TOP,"folder");
    if(imports&&btn(R-224,19,106,34,"Add folder"))after=[](){add_games_dialog();};
    if(imports)spot(R-109,19,109,34,focus::TOP,"add");
    if(imports&&btn(R-109,19,109,34,"+ Add games",true))after=[](){add_files_dialog();};

    std::vector<Game> gs;
    {
        auto v=visible_games();
        std::lock_guard<std::mutex> lock(g_mx);
        for(int i:v)gs.push_back(g_games[i]);
    }
    int n=(int)gs.size();
    pg.sel=n?std::clamp(pg.sel,0,n-1):-1;
    const float hero=std::clamp(h*.32f,188.f,274.f),top=71;
    auto toggleFavorite=[](const Game &g){
        auto cfg=load_game_settings(g);
        cfg.favourite=!g.favourite;
        save_game_settings(g,cfg);
        std::lock_guard<std::mutex> lock(g_mx);
        for(auto &x:g_games)if(x.key()==g.key())x.favourite=cfg.favourite;
    };
    {
        box(X,top,W,hero,shade,7);
        if(n){
            const Game &g=gs[historyView?0:pg.sel];
            auto key=g.key();
            const Pic *wide=picture_for(g,true),*cover=wide?nullptr:picture_for(g);
            auto snap=[&](float x,float y){ImVec2 v=p(x,y);return ImVec2(std::floor(v.x),v.y);};   /* (whole points: two fades meet without a line) */
            auto fade=[&](float x0,float x1,int a0,int a1){
                const ImU32 c0=(shade&0xffffff)|(ImU32)a0<<24,c1=(shade&0xffffff)|(ImU32)a1<<24;
                const ImVec2 foot=snap(x1,top+hero);   /* (a point further: no light seam under it) */
                dl->AddRectFilledMultiColor(snap(x0,top-.5f),ImVec2(foot.x,std::ceil(foot.y)+1),c0,c1,c1,c0);
            };
            if(wide||(cover&&g_cfg.banner_style==0)){   /* the artwork across it, out of the dark behind the title */
                const float ax=X+W*.30f;
                gameBanner(g,ax,top,R-ax,hero);
                /* one long fade without a corner in it: the picture comes out of the dark with no edge of its own */
                const float to=X+W*.80f;
                auto veil=[](float t){t=1-t*t*(3-2*t);return int(255*std::pow(t,1.35f)+.5f);};
                fade(ax-3,ax+1,255,255);
                for(int i=0;i<32;i++)fade(ax+1+(to-ax-1)*i/32,ax+1+(to-ax-1)*(i+1)/32,veil(i/32.f),veil((i+1)/32.f));
            }else if(cover){
                /* a cover: its colours over the whole banner, and the cover itself, whole and sharp, at the right */
                const int from=dl->VtxBuffer.Size;
                draw_soft(dl,*cover,p(X,top),p(R,top+hero),7*s,IM_COL32_WHITE);
                for(int j=from;j<dl->VtxBuffer.Size;j++){   /* (fainter towards the title: by point, so the round corners stay clean) */
                    auto &v=dl->VtxBuffer[j];
                    const float t=std::clamp((v.pos.x-p(X,0).x)/(W*s),0.f,1.f);
                    v.col=(v.col&0xffffff)|(ImU32)((v.col>>24)*(.14f+.50f*t))<<24;
                }
                float ch=hero-28,cw=ch*cover->shape;
                if(cw>W*.36f){cw=W*.36f;ch=cw/cover->shape;}
                const float cx=R-26-cw,cy=top+(hero-ch)/2;
                for(int i=4;i>0;--i)box(cx-i*1.5f,cy-i*1.5f+2,cw+i*3,ch+i*3,IM_COL32(0,0,0,26),6);
                dl->AddImageRounded((ImTextureID)(intptr_t)cover->tex,p(cx,cy),p(cx+cw,cy+ch),ImVec2(0,0),ImVec2(1,1),IM_COL32_WHITE,4*s);
                dl->AddRect(p(cx,cy),p(cx+cw,cy+ch),IM_COL32(255,255,255,40),4*s);
            }else{
                for(int i=0;i<6;i++)bar(R-144+22*i,top+12,12,hero-24,i==5?ruby:rail);
            }
            dl->AddRect(p(X,top),p(R,top+hero),line,7*s);
            const float tx=X+24,tw=W*.435f-19,by=top+hero-51;
            if(historyView)label(tx,top+12,15,ink,"Continue playing",true);
            const float titleY=top+(historyView?35.f:14.f),titleH=by-31-titleY;
            float fs=std::min(47.f,hero*.22f);
            while(fs>16&&fb->CalcTextSizeA(fs*s,FLT_MAX,tw*s,g.title.c_str()).y>titleH*s)fs-=1;
            for(size_t a=0;a<g.title.size();){   /* (and no word is cut in two) */
                const size_t b=std::min(g.title.find(' ',a),g.title.size());
                while(fs>16&&fb->CalcTextSizeA(fs*s,FLT_MAX,0,g.title.c_str()+a,g.title.c_str()+b).x>tw*s)fs-=1;
                a=b+1;
            }
            dl->PushClipRect(p(tx-4,titleY),p(tx+tw+20,titleY+titleH),true);
            // Slant only this title, around the block center.
            const int first=dl->VtxBuffer.Size;
            const float th=fb->CalcTextSizeA(fs*s,FLT_MAX,tw*s,g.title.c_str()).y/s;
            dl->AddText(fb,fs*s,p(tx,titleY+std::max(0.f,(titleH-th)/2)),ink,g.title.c_str(),nullptr,tw*s);
            for(int j=first;j<dl->VtxBuffer.Size;j++){
                auto &v=dl->VtxBuffer[j].pos;
                v.x+=(p(tx,titleY+titleH*.5f).y-v.y)*.14f;
            }
            dl->PopClipRect();
            std::string meta=library_system(g);
            if(historyView){
                meta="Last played: "+relativeTime(g.last_played);
                if(pg.sel==0)box(X,top+12,3,hero-24,focus::elsewhere()?line:ruby);
                if(hit(X,top,W,hero)&&io.MouseClicked[0])pg.sel=0;
            }
            if(!historyView&&!g.year.empty())meta+="   /   "+g.year;
            if(!historyView&&!g.maker.empty()&&g.engine!="dolphin")meta+="   /   "+g.maker;
            const bool waited=!play_after_translation.empty()&&key==play_after_translation;
            if(const std::string lack=lack_short(g);!lack.empty())meta=lack;
            else if(waited)meta=how_far(g)+(g_when_ready?".  Then the match starts.":".  Then it starts by itself.");
            else if(needs_player(g))meta=status_words(g);
            label(tx,top+hero-77,14,muted,fit_end(fr,14*s,meta,tw*s));

            bool bad=g.status==Status::Bad,need=!bad&&lack_of(g)!=Lack::none;
            const bool ready=!need&&!bad&&(g.status==Status::Native||g.checking);   /* (a ZIP-only game is only looked at: nothing is prepared) */
            const bool later=!need&&!bad&&!ready&&g.status!=Status::Failed;   /* (it gets ready first) */
            const float main=waited||later?136.f:104.f;
            spot(tx,by,main,34,focus::HERO,"play",-1,focus::HOME);
            if(waited){
                box(tx,by,main,34,rail,4);
                label(tx+(main-text_w(fb,14*s,"Starts when ready")/s)/2,by+9,14,muted,"Starts when ready",true);
                spot(tx+main+8,by,84,34,focus::HERO,"cancel");
                if(btn(tx+main+8,by,84,34,"Cancel"))after=[title=g.title](){forget_waiting();ui.say(title+" does not start by itself now. It still gets ready.");};
            }else if(btn(tx,by,main,34,need?(lack_of(g)==Lack::runtime?"Retry":"Locate file"):bad?"Replace":g.status==Status::Failed?"Retry":ready?(historyView?"    Play again":"   Play"):"Play when ready",true)){
                if(need)after=[g](){choose_missing(g);};
                else if(bad)after=[](){add_files_dialog();};
                else after=[key](){play(key,false);};
            }
            if(ready){
                float px=tx+(historyView?10:23);   /* (the triangle of Play) */
                dl->AddTriangleFilled(p(px,by+10),p(px,by+24),p(px+11,by+17),IM_COL32_BLACK);
            }
            float bx=tx+main+8+(waited?92:0);
            if(ready&&has_progress(g)){
                spot(bx,by,104,34,focus::HERO,"continue");
                if(btn(bx,by,104,34,"Continue"))after=[key](){play(key,false,{"--continue"});};
                bx+=112;
            }
            if((need&&lack_of(g)!=Lack::runtime)||bad){
                spot(bx,by,80,34,focus::HERO,"rescan");
                if(btn(bx,by,80,34,"Rescan"))after=[](){look_again();};
                bx+=88;
            }
            if(need&&lack_of(g)==Lack::incomplete){   /* what it lacks, and how to add it */
                spot(bx,by,80,34,focus::HERO,"guide");
                if(btn(bx,by,80,34,"Guide"))after=[at=guide_of(g)](){guides_page(at);};
                bx+=88;
            }
            if(!bad&&!need&&!offline_only(g)&&cart(g)){
                spot(bx,by,104,34,focus::HERO,"host");
                if(btn(bx,by,104,34,"Host match"))after=[key](){host_choice(key);};
                bx+=112;
            }
            spot(bx,by,36,34,focus::HERO,"heart");
            if(btn(bx,by,36,34,""))after=[toggleFavorite,g](){toggleFavorite(g);};
            shell_icon(dl,p(bx+18,by+17),s,g.favourite?15:1,g.favourite?ruby:ink);
            spot(bx+44,by,36,34,focus::HERO,"options");
            if(btn(bx+44,by,36,34,""))after=[key](){game_options_page(key);};
            shell_icon(dl,p(bx+62,by+17),s,5,ink);
        }else{
            const bool fav=g_filter==F_FAVOURITES, recent=g_filter==F_RECENT;
            const char *system=g_filter==F_NEOGEO?"neogeo":g_filter==F_CPS1||g_filter==F_CPS2?"cps":"";   /* (their tabs are there before they have a game) */
            const bool here=imports&&(g_filter==F_ALL||*system)&&lib_query.empty();
            const bool first=here&&g_filter!=F_CPS1&&g_filter!=F_CPS2&&!coming_games().empty();   /* (nothing to play yet, but soon) */
            const int waits=first||fav||recent||g_filter==F_MISSING||!lib_query.empty()?0:waiting_here();
            const bool none=here&&!waits,done=g_filter==F_MISSING&&lib_query.empty();
            const std::string yet=first?"Your first game gets ready":std::string("No ")+(g_filter==F_NEOGEO?"Neo Geo ":g_filter==F_CPS1?"CPS1 ":g_filter==F_CPS2?"CPS2 ":"")+"games yet";
            label(X+24,top+30,24,ink,!lib_query.empty()?"No matching games":
                  fav?(favoriteSystem?"No favorites for this system":"No favorites yet"):recent?(historyDays?"No games in this period":"Nothing played yet"):none||first?yet:
                  waits?(waits==1?std::string("1 game is not ready yet"):std::to_string(waits)+" games are not ready yet"):done?"Nothing is missing":"No games in this view",true);
            label(X+24,top+71,14,muted,!lib_query.empty()?"Try a shorter title or clear your search.":
                  fav?(favoriteSystem?"Try All games below.":"Choose the heart of a game to keep it here."):
                  recent?(historyDays?"Change the date filter to see older games.":"Launch a game from your library to see it here."):
                  first?"About a minute, only once. Then it stands here, and Play starts it at once.":none?"Add game files, or a folder with games in it. They stay where they are.":
                  waits?"Something is still needed before Play works.":done?(coming_games().empty()?"Every game is ready to play.":"What still gets ready comes into your library by itself."):"Add game files or select a different filter.");
            spot(X+24,top+104,waits?165:129,34,focus::HERO,"all",-1,focus::HOME);
            if(waits){
                if(btn(X+24,top+104,165,34,"See what is needed",true))after=[](){show_collection(F_MISSING);};
            }else if(none||first){
                if(btn(X+24,top+104,129,34,"+ Add games",true))after=[](){add_files_dialog();};
                spot(X+163,top+104,146,34,focus::HERO,"how");
                if(btn(X+163,top+104,146,34,"How to add games"))after=[at=std::string(system)](){guides_page(at);};
            }else if(btn(X+24,top+104,129,34,"Show all games"))after=[](){show_collection(F_ALL);};
        }
    }
    if(historyView){
        // The newest game stays in the banner. Keep keyboard indices aligned with visible_games.
        g_home.lines.clear();
        const float startY=top+hero+15, room=h-30-startY;
        const float rowH=74, headingH=30;
        std::vector<float> offsets(n);
        std::vector<std::string> headings(n);
        const auto now=std::time(nullptr);
        const auto today=last_played_text(now).substr(0,10);
        std::string yesterday,previous;
        if(const auto *local=std::localtime(&now)){
            auto prior=*local;
            --prior.tm_mday;
            prior.tm_hour=12;
            prior.tm_isdst=-1;
            yesterday=last_played_text(std::mktime(&prior)).substr(0,10);
        }
        float used=0;
        for(int i=0;i<n;++i){
            g_home.lines.push_back({i});
            auto day=last_played_text(gs[i].last_played).substr(0,10);
            if(day!=previous){
                headings[i]=day==today?"Today":day==yesterday?"Yesterday":day;
                previous=day;
                used+=headingH;
            }
            offsets[i]=used;
            used+=rowH;
        }
        if(pg.sel!=g_home_seen_sel){
            if(pg.sel<=0)g_home_scroll=0;
            else{
                const float y=offsets[pg.sel];
                g_home_scroll=std::clamp(g_home_scroll,y+rowH-room,y-(headings[pg.sel].empty()?0:headingH));
            }
            g_home_seen_sel=pg.sel;
        }
        const float limit=std::max(0.f,used-room);
        focus::list(p(X,startY),p(R,h-30),0,n);
        if(hit(X,startY,W,room))g_home_scroll-=io.MouseWheel*rowH;
        g_home_scroll=std::clamp(g_home_scroll,0.f,limit);
        dl->PushClipRect(p(X,startY),p(R,h-30),true);
        for(int i=0;i<n;++i){
            const float y=startY+offsets[i]-g_home_scroll;
            if(y+rowH<startY||y-headingH>h-30)continue;
            const auto &g=gs[i];
            if(!headings[i].empty()){
                box(X,y-23,3,14,ruby);
                label(X+10,y-24,14,ink,headings[i],true);
            }
            const bool hovered=hit(X,startY,W,room)&&hit(X,y,W,rowH-1);
            if(pg.sel==i||hovered)box(X,y,W,rowH-1,active,3);
            if(pg.sel==i)box(X,y+8,3,rowH-16,focus::elsewhere()?line:ruby);
            float aw=std::min(302.f,W*.265f),lx=X+aw+26,tw=R-lx-153;
            if(!gameBanner(g,X+10,y+7,aw,59))
                draw_pic(dl,g,p(X+10,y+7),p(X+10+aw,y+66),4*s,0,true);
            label(lx,y+12,17,ink,fit_end(fb,17*s,g.title,tw*s),true);
            std::string detail=library_system(g);
            detail+="   /   "+relativeTime(g.last_played)+"   /   "+play_time_text(g.play_seconds)+" total";
            label(lx,y+38,14,muted,fit_end(fr,14*s,detail,tw*s));
            box(X,y+rowH-1,W,1,line);
            const bool replay=btn(R-137,y+20,92,32,"   Play");
            dl->AddTriangleFilled(p(R-115,y+30),p(R-115,y+42),p(R-105,y+36),ink);
            const bool menu=hit(R-39,y+20,39,32);
            shell_icon(dl,p(R-19,y+36),s,5,menu?ruby:ink);
            if(hovered&&(io.MouseClicked[0]||io.MouseClicked[1])){
                pg.sel=i;
                const auto key=g.key();
                if(menu||io.MouseClicked[1])after=[key](){game_options_page(key);};
                else if(replay||io.MouseDoubleClicked[0])after=[key](){play(key,false);};
            }
        }
        dl->PopClipRect();
        if(limit>0){
            float thumb=std::max(24.f,room*room/used);
            box(R+7,startY+(room-thumb)*g_home_scroll/limit,3,thumb,muted,1);
        }
        if(g_pic_more&&redraw_in_ms)*redraw_in_ms=std::min(*redraw_in_ms,(Uint32)30);
        return;
    }
    float ty=top+hero+9, tabx=X+ends;
    box(X,ty+34,W,1,line);
    if(pads)key(X,ty+6.5f,lb);
    const int system=library_tab();
    const auto there=other_systems();
    const auto tabs=library_tabs();
    {   /* all in one row before the View button: with short names when it is narrow; what still has no room is behind "More" */
        const float room=R-232-12-X-2*ends,more=text_w(fb,14*s,"More")/s+10;
        auto wide=[&](const LibraryTab &t,bool brief){return text_w(fb,14*s,brief?t.brief:t.name)/s+10;};
        auto length=[&](bool brief,float gap){float l=0;for(const auto &t:tabs)l+=wide(t,brief)+gap;return l-gap;};
        const float gap=W<780||length(false,16)>room?8:16;
        const bool brief=length(false,gap)>room,over=length(brief,gap)>room;
        auto choose=[](int id){library_show(id);};
        float left=room-more;   /* (the one that is shown always has its place) */
        if(over)for(const auto &t:tabs)if(t.id==system)left-=wide(t,brief)+gap;
        std::vector<LibraryTab> rest;
        for(const auto &t:tabs){
            const float len=wide(t,brief);
            if(over&&t.id!=system){if(!rest.empty()||len+gap>left){rest.push_back(t);continue;}left-=len+gap;}
            spot(tabx,ty,len,34,focus::TABS,"tab "+std::to_string(t.id),-1,t.id==system?focus::HOME:0);
            const bool hot=hit(tabx,ty,len,34);
            label(tabx+4,ty+7,14,t.id==system||hot?ink:muted,brief?t.brief:t.name,t.id==system);
            if(t.id==system)box(tabx,ty+32,len,3,ruby);
            if(hot&&io.MouseClicked[0])after=[choose,id=t.id](){choose(id);};
            tabx+=len+gap;
        }
        if(!rest.empty()){
            spot(tabx,ty,more,34,focus::TABS,"more");
            const bool hot=hit(tabx,ty,more,34);
            label(tabx+4,ty+7,14,hot?ink:muted,"More");
            if(hot&&io.MouseClicked[0])after=[choose,rest,there](){
                ui.push("MORE GAMES",[choose,rest,there](){
                    std::vector<Row> rows;
                    for(const auto &t:rest)rows.push_back(neoui::action(t.name+(there.count(t.id)?" ("+std::to_string(there.at(t.id))+")":""),[choose,id=t.id](){ui.pop();choose(id);}));
                    return rows;
                });
            };
            tabx+=more+gap;
        }
        if(pads)key(tabx-gap+7,ty+6.5f,rb);
    }
    spot(R-232,ty,54,28,focus::TABS,"view");
    if(btn(R-232,ty,54,28,"View"))after=[selected_game=n?gs[pg.sel]:Game()](){library_view_page(selected_game);};
    spot(R-170,ty,94,28,focus::TABS,"sort");
    if(btn(R-170,ty,94,28,lib_desc?"Title Z-A":"Title A-Z"))
        after=[](){lib_desc=!lib_desc;library_reset();};
    for(int mode=0;mode<2;++mode){
        float x=R-68+mode*36;
        spot(x,ty,32,28,focus::TABS,mode?"list":"grid");
        bool selected=g_cfg.library_list==bool(mode),hot=hit(x,ty,32,28);
        if(selected||hot)box(x,ty,32,28,hot?active:rail,4);
        shell_icon(dl,p(x+16,ty+14),s,16+mode,selected?ACCENT:ink);
        if(hot&&io.MouseClicked[0])after=[mode](){g_cfg.library_list=mode!=0;save_settings();g_home_seen_sel=-2;};
    }
    float y=ty+50;
    if(!savedView)if(const auto soon=coming_games();!soon.empty()){   /* what gets ready: one line over the list, with a button of its own to stop it */
        const Game &g=soon[0];
        const std::string key_=g.key();
        const bool waited=key_==play_after_translation,one=soon.size()==1;
        const float play_=R-8-84-8-136,text_=play_-X-58;
        box(X,y,W,48,rail,6);
        if(!one)spot(X,y,play_-X-8,48,focus::READY,"all");
        if(!one&&hit(X,y,play_-X-8,48)){box(X,y,play_-X-8,48,active,6);if(io.MouseClicked[0])after=[](){ready_page();};}
        draw_pic(dl,g,p(X+7,y+5),p(X+39,y+42),3*s,0,true);
        label(X+50,y+6,15,ink,fit_end(fb,15*s,g.title,text_*s),true);
        std::string say=g.status==Status::Unknown?"Looking at it":how_far(g);
        if(waited)say+=g_when_ready?".  Then the match starts.":".  Then it starts by itself.";
        if(!one)say+="   /   "+std::to_string(soon.size()-1)+(soon.size()==2?" more game waits":" more games wait");
        label(X+50,y+25,13,muted,fit_end(fr,13*s,say,text_*s));
        if(g.percent>=0){box(X+3,y+45,W-6,3,shade,1.5f);box(X+3,y+45,(W-6)*std::max(1,g.percent)/100.f,3,ruby,1.5f);}
        spot(play_,y+8,136,30,focus::READY,"play",-1,focus::HOME);
        if(waited){
            box(play_,y+8,136,30,shade,4);
            label(play_+(136-text_w(fr,13*s,"Starts when ready")/s)/2,y+15,13,muted,"Starts when ready");
        }else if(btn(play_,y+8,136,30,"Play when ready"))after=[key_](){play(key_,false);};
        spot(R-92,y+8,84,30,focus::READY,"cancel");
        if(btn(R-92,y+8,84,30,"Cancel"))after=[key_,waited,title=g.title](){
            if(waited){forget_waiting();ui.say(title+" does not start by itself now. It still gets ready.");}
            else{stop_ready(key_);ui.say(title+" is stopped. It stands under \"Not ready\", where you can start it again.");}
        };
        y+=58;
    }
    const float bottom=h-28,area=bottom-y,gap=10;
    const bool lib_list=g_cfg.library_list;
    const int size_=g_cfg.thumb_size;
    int cols=lib_list?1:size_==0?std::clamp(int((W+gap)/(104+gap)),5,12):size_==2?std::clamp(int((W+gap)/(176+gap)),3,6):std::clamp(int((W+gap)/(136+gap)),4,6);
    float cw=(W+gap)/cols-gap,ph=std::min(cw*1.42f,area-49),step=lib_list?65:ph+58;
    g_home.lines.clear();
    for(int i=0;i<n;i++){
        if(i%cols==0)g_home.lines.emplace_back();
        g_home.lines.back().push_back(i);
    }
    focus::list(p(X,y),p(R,bottom),0,n);
    float extent=std::max(0.f,step*g_home.lines.size()-9.f-area);
    if(pg.sel>=0&&pg.sel!=g_home_seen_sel){
        float t=step*(pg.sel/cols);
        g_home_scroll=std::clamp(g_home_scroll,t+step-10-area,t);
        g_home_seen_sel=pg.sel;
    }
    if(hit(X,y,W,area))g_home_scroll-=io.MouseWheel*step*.55f;
    g_home_scroll=std::clamp(g_home_scroll,0.f,extent);
    dl->PushClipRect(p(X-3,y-3),p(R+3,bottom),true);
    for(int i=0;i<n;i++){
        float x=X+(i%cols)*(cw+gap),cy=y+(i/cols)*step-g_home_scroll;
        if(cy+step<y||cy>=bottom)continue;
        const Game &g=gs[i];
        bool sel=i==pg.sel,hot=hit(x,cy,cw,step-9)&&hit(X,y,W,area);
        float pw=lib_list?112:cw,bh=lib_list?54:ph;
        if(lib_list)box(x,cy,cw,bh,sel||hot?active:rail,3);
        else box(x,cy,pw,bh,shade,3);
        if(!lib_list||!gameBanner(g,x,cy,pw,bh))
        {
            const Pic *cover=!lib_list&&g_cfg.thumb_style==1?picture_for(g):nullptr;
            if(cover){   /* filled: cut at the sides or at the foot, never squeezed */
                const float ratio=pw/bh,u=.92f*std::min(1.f,ratio/cover->shape),v=.92f*std::min(1.f,cover->shape/ratio),y0=(1-v)*.3f;
                dl->AddImageRounded((ImTextureID)(intptr_t)cover->tex,p(x,cy),p(x+pw,cy+bh),ImVec2((1-u)/2,y0),ImVec2((1+u)/2,y0+v),IM_COL32(255,255,255,needs_player(g)?120:255),3*s);
            }else draw_pic(dl,g,p(x,cy),p(x+pw,cy+bh),3*s,0,!needs_player(g),true,g_cfg.thumb_style==2);
        }
        if(sel||hot)dl->AddRect(p(x-1,cy-1),p(x+cw+1,cy+bh+1),sel&&!focus::elsewhere()?ruby:muted,3*s,0,2*s);
        float lx=lib_list?x+pw+15:x+3,ly=lib_list?cy+7:cy+ph+6;
        bool heart=g.favourite||hot;
        float width=(x+cw-lx-(heart?27:4))*s;
        if(heart)shell_icon(dl,p(x+cw-13,ly+10),s*.9f,g.favourite?15:1,g.favourite?ACCENT:muted);
        label(lx,ly,15,ink,fit_end(fb,15*s,g.title,width),true);
        std::string sub=library_system(g);
        if(lib_list||g.status!=Status::Native||!g.need.empty())sub+="  /  "+status_words(g);
        label(lx,ly+20,13,muted,fit_end(fr,13*s,sub,width));
        if(hot&&(io.MouseClicked[0]||io.MouseClicked[1])){
            pg.sel=i;
            auto key=g.key();
            if(io.MouseClicked[1])after=[key](){game_options_page(key);};
            else if(heart&&hit(x+cw-25,ly-2,25,24))after=[toggleFavorite,g](){toggleFavorite(g);};
            else if(io.MouseDoubleClicked[0]){
                if(!g.need.empty())after=[g](){choose_missing(g);};
                else if(g.status==Status::Bad)after=[](){add_files_dialog();};
                else after=[key](){play(key,false);};
            }
        }
    }
    dl->PopClipRect();
    if(extent>0){
        float thumb=std::max(24.f,area*area/(area+extent));
        box(R+8,y+(area-thumb)*g_home_scroll/extent,3,thumb,muted,1);
    }
    label(X,h-21,13,muted,fit_end(fr,13*s,nice(upper(status_line())),(W-90)*s));
    if(!savedView&&!historyView&&(!lib_query.empty()||g_filter!=F_ALL))
        label(R-78,h-21,13,muted,std::to_string(n)+" shown");
    if(g_pic_more&&redraw_in_ms)*redraw_in_ms=std::min(*redraw_in_ms,(Uint32)30);
}

/* ---------- typing with a controller: X opens letters over the page wherever something can be typed (the searches, a match
   code, a name). What is chosen goes the same way as a key of the keyboard, so every field keeps its own rules. */
static int g_letter_row = 1, g_letter_col = 0;
static const char *const kLetters[4] = { "1234567890", "QWERTYUIOP", "ASDFGHJKL-", "ZXCVBNM.'#" };
std::string pad_key(int button) { return controls::pad_key(ngl::open_pads(), ui.used_pad, button); }
/* 0: nothing to type here, 1: a search (it takes text), 2: a code or a name (it takes keys) */
static int typing_place()
{
    if (ui.pages.empty() || ui.capturing()) return 0;
    if (ui.pages.size() == 1 && ui.pages.front().title == "GAMES") return 1;
    if (active_search()) return 1;
    if (online_page_is("ONLINE") && !online_service().empty()) return 2;
    if (g_type_depth && ui.pages.size() == g_type_depth && (online_page_is("ADD A FRIEND") || online_page_is("MY NAME ONLINE"))) return 2;
    return 0;
}
static void type_key(SDL_Keycode sym, const char *text)
{
    SDL_Event e{};
    const int place = typing_place();
    if (place == 1) {
        if (auto *f = active_search()) f->editing = true; else lib_focus = true;
    }
    if (place == 1 && text) {
        e.type = SDL_TEXTINPUT;
        snprintf(e.text.text, sizeof e.text.text, "%s", text);
    } else {
        e.type = SDL_KEYDOWN;
        e.key.keysym.sym = sym;
    }
    if (!search_input(e) && !library_input(e) && !online_code_key(e)) online_type_key(e);
}
static void letters_open() { g_letters = true; g_letter_row = 1; g_letter_col = 0; }
static void letters_close()
{
    g_letters = false;
    lib_focus = false;
    if (auto *f = active_search()) f->editing = false;
    if (!ui.pages.empty()) ui.pages.back().focus = {};   /* (on to what was found, or to the button that takes it) */
}
bool typing_key(int key)
{
    if (!g_letters) {
        if (key != neoui::K_X || !typing_place()) return false;
        letters_open();
        return true;
    }
    if (!typing_place()) { g_letters = false; return false; }
    switch (key) {
    case neoui::K_UP: g_letter_row = (g_letter_row + 3) % 4; break;
    case neoui::K_DOWN: g_letter_row = (g_letter_row + 1) % 4; break;
    case neoui::K_LEFT: g_letter_col = (g_letter_col + 9) % 10; break;
    case neoui::K_RIGHT: g_letter_col = (g_letter_col + 1) % 10; break;
    case neoui::K_OK: {
        const char c = kLetters[g_letter_row][g_letter_col], low = (char)tolower((unsigned char)c);
        const char text[2] = { low, 0 };
        type_key((SDL_Keycode)low, text);
        break;
    }
    case neoui::K_X: type_key(SDLK_BACKSPACE, nullptr); break;
    case neoui::K_Y: if (typing_place() == 1) type_key(SDLK_SPACE, " "); break;
    case neoui::K_BACK: case neoui::K_START: letters_close(); break;
    default: break;
    }
    return true;
}
static void draw_typing(ImDrawList *dl, ImVec2 pos, ImVec2 size, float s)
{
    if (g_letters && !typing_place()) g_letters = false;
    {   /* a page that is only for typing opens with the letters */
        static std::string seen;
        const std::string at = ui.pages.empty() ? "" : ui.pages.back().title;
        if (at != seen && by_pad() && (at == "MY NAME ONLINE" || at == "ADD A FRIEND") && typing_place()) letters_open();
        seen = at;
    }
    if (g_letters && ImGui::GetIO().MouseClicked[0]) letters_close();
    if (!g_letters) return;
    ImFont *f = arcade::semibold();
    const float cell = 44 * s, gap = 6 * s, side = (g_panel.beside ? Panel::kWide : 0) * s, w = 10 * cell + 9 * gap + 40 * s, h = 4 * cell + 3 * gap + 40 * s;
    const ImVec2 a(std::floor(pos.x + side + (size.x - side - w) / 2), std::floor(pos.y + size.y - h - 26 * s)), b(a.x + w, a.y + h);
    dl->AddRectFilled(a, b, arcade::SURFACE_HI, 8 * s);
    dl->AddRect(a, b, arcade::ACCENT, 8 * s, 0, 1.5f * s);
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 10; c++) {
            const ImVec2 p(a.x + 20 * s + (float)c * (cell + gap), a.y + 20 * s + (float)r * (cell + gap));
            const bool on = r == g_letter_row && c == g_letter_col;
            dl->AddRectFilled(p, ImVec2(p.x + cell, p.y + cell), on ? arcade::ACCENT : arcade::SURFACE, 5 * s);
            const std::string t(1, kLetters[r][c]);
            arcade::text(dl, f, 18 * s, p.x + (cell - arcade::text_w(f, 18 * s, t)) / 2, p.y + (cell - arcade::text_h(f, 18 * s)) / 2,
                         on ? IM_COL32(255, 255, 255, 255) : arcade::TEXT, t);
        }
}

/* ---- the arrow keys and a controller: to everything that can be clicked (ag_focus.h) ---- */
static int g_mouse_x = 0, g_mouse_y = 0;       /* where the pointer lies while they are used */
static Uint32 g_mouse_rests = 0;               /* until then it only moves because a window came or went */
static bool g_draw_again = false;
static void keys_used()
{
    if (focus::now.keys) return;
    focus::now.keys = true;
    SDL_GetMouseState(&g_mouse_x, &g_mouse_y);
}
static void pointer_used(const SDL_Event &e)
{
    if (!focus::now.keys) return;
    if (e.type == SDL_MOUSEMOTION) {           /* (a table that is bumped is not somebody using the mouse) */
        if (!SDL_TICKS_PASSED(SDL_GetTicks(), g_mouse_rests)) { g_mouse_x = e.motion.x; g_mouse_y = e.motion.y; }
        if (std::abs(e.motion.x - g_mouse_x) + std::abs(e.motion.y - g_mouse_y) <= 6) return;
    }
    focus::now.keys = ui.pad_used = false;
    for (auto &page : ui.pages) page.focus = page.left = {};
}
static bool can_choose(const Row &r) { return r.enabled && r.kind != neoui::ROW_HEADER && r.kind != neoui::ROW_INFO; }
static focus::Edge edge_of(bool home, const std::vector<Row> &rows, int sel)
{
    focus::Edge edge;
    if (home) {                                /* the tiles, by the lines they were drawn in */
        edge.right = false;                    /* (to the right it goes on along the list) */
        for (size_t l = 0; l < g_home.lines.size(); l++)
            for (size_t c = 0; c < g_home.lines[l].size(); c++) if (g_home.lines[l][c] == sel) {
                edge.first = l == 0; edge.last = l + 1 == g_home.lines.size(); edge.left = c == 0;
            }
        return edge;
    }
    if (const Page &pg = ui.pages.back(); pg.informs()) {   /* (to its ends, then further as from any list) */
        edge.first = pg.scroll <= 0; edge.last = pg.scroll >= pg.extent;
        return edge;
    }
    for (int i = focus::now.first; i < focus::now.end && i < (int)rows.size(); i++)
        if (can_choose(rows[(size_t)i])) { if (i < sel) edge.first = false; if (i > sel) edge.last = false; }
    if (sel >= 0 && sel < (int)rows.size()) {
        const Row &r = rows[(size_t)sel];
        edge.steps = r.change && (r.kind == neoui::ROW_CHOICE || r.kind == neoui::ROW_NUMBER || r.kind == neoui::ROW_PAGE);
        edge.opens = r.kind == neoui::ROW_PAGE && r.activate;
    }
    return edge;
}
static void to_side_menu(Page &pg) { pg.left = pg.focus; pg.focus = { true, focus::SIDE, "", ImVec2() }; }   /* on the entry that is open */
static bool focus_key(int key)
{
    if (focus::now.busy || ui.pages.empty() || ui.capturing()) return false;
    Page &pg = ui.pages.back();
    if (key == neoui::K_START && ui.pad_used) {   /* a controller's Start: the side menu, from any page, and back again */
        if (in_side_menu()) pg.focus = pg.left;
        else if (!online_page_is("QUIT LAUNCHER?")) to_side_menu(pg);
        return true;
    }
    if (focus::now.depth != ui.pages.size() || focus::now.page != pg.title) return false;   /* (it was not drawn yet) */
    const bool home = ui.pages.size() == 1 && pg.title == "GAMES";
    if (home && ui.pad_used && (key == neoui::K_PGUP || key == neoui::K_PGDN)) { pg.focus = {}; library_next(key == neoui::K_PGUP ? -1 : 1); return true; }
    if (!home && pg.tabs > 1 && (key == neoui::K_PGUP || key == neoui::K_PGDN)) { pg.focus = {}; return false; }   /* another category: on its rows */
    if (pg.title == "GUIDES" && g_guide_more > 0) {   /* the text beside the list goes on: the right stick moves it, and up and down from its buttons */
        const bool stick = key == neoui::K_FAST_UP || key == neoui::K_FAST_DOWN;
        const int d = key == neoui::K_FAST_UP || key == neoui::K_UP ? -1 : key == neoui::K_FAST_DOWN || key == neoui::K_DOWN ? 1 : 0;
        const int at = pg.focus.on && pg.focus.part == focus::BODY ? focus::find(focus::now.spots, pg.focus) : -1;
        const bool own = at >= 0 && d && focus::nearest(focus::now.spots, focus::now.spots[(size_t)at], focus::BODY, 0, d) < 0 && (d < 0 ? g_guide_down > 0 : g_guide_down < g_guide_more);
        if (d && (stick || own)) { g_guide_down = std::clamp(g_guide_down + 48 * d, 0.f, g_guide_more); return true; }
    }
    if (key == neoui::K_FAST_UP || key == neoui::K_FAST_DOWN || key == neoui::K_LT || key == neoui::K_RT) {
        if (focus::now.end <= focus::now.first && pg.extent <= 0) return true;   /* (nothing to go through) */
        pg.focus = {};
        return false;
    }
    const bool at_games = home && (!pg.focus.on || (pg.sel < 0 && pg.focus.part != focus::SIDE));   /* (or there are none) */
    if (at_games && key == neoui::K_BACK && !lib_query.empty()) { lib_query.clear(); library_reset(); pg.focus = {}; return true; }
    if (at_games && ui.pad_used && key == neoui::K_BACK) { to_side_menu(pg); return true; }   /* back from the games: there as well */
    const int dx = key == neoui::K_LEFT ? -1 : key == neoui::K_RIGHT ? 1 : 0, dy = key == neoui::K_UP ? -1 : key == neoui::K_DOWN ? 1 : 0;
    if (!dx && !dy) {
        if (!pg.focus.on) return false;
        if (key == neoui::K_BACK && pg.focus.part == focus::SIDE) { pg.focus = pg.left; return true; }
        if (key == neoui::K_BACK && home && pg.sel >= 0) { pg.focus = {}; return true; }
        if (key != neoui::K_OK) return false;
        const int at = focus::find(focus::now.spots, pg.focus);
        if (at < 0) { pg.focus = {}; return true; }
        const unsigned is = focus::now.spots[(size_t)at].is;
        if (is & focus::LIVE) pg.focus = {};   /* (it is shown already: on to its rows) */
        else if ((is & focus::TYPES) && by_pad()) letters_open();
        else focus::now.press = true;          /* a click, with the next drawing */
        return true;
    }
    const std::vector<Row> rows = home ? std::vector<Row>() : pg.build();
    const auto went = focus::go(focus::now.spots, pg.focus, pg.left, pg.sel, focus::now.first, focus::now.end, edge_of(home, rows, pg.sel), dx, dy, ui.repeated,
                                [&](int i) { return home || (i < (int)rows.size() && can_choose(rows[(size_t)i])); });
    if (went == focus::PRESS) focus::now.press = true;
    if (const int n = pg.tab_end - pg.tab_first; went == focus::OWN_WAY && dy && !home && pg.tabs > 1 && !pg.informs() && pads_shown()) {
        for (int k = 1, i; k <= n; k++) {      /* a tab's rows are a list of their own: from its end round to its start */
            i = pg.tab_first + ((pg.sel - pg.tab_first + dy * k) % n + n) % n;
            if (i < (int)rows.size() && can_choose(rows[(size_t)i])) { pg.sel = i; break; }
        }
        return true;
    }
    return went != focus::OWN_WAY;
}
/* test: NGL_GUI_TEST_SPOTS=file: what the keys can reach on the page that is shown (scripts/test_focus.cpp reads it) */
static void write_spots(const char *file, bool home)
{
    FILE *f = plat_fopen(file, "wb");
    if (!f) return;
    const auto &d = focus::now;
    const std::vector<Row> rows = home ? std::vector<Row>() : ui.pages.back().build();
    fprintf(f, "page %s\nlist %d %d %d\n", d.page.c_str(), d.sel, d.first, d.end);
    for (const auto &s : d.spots) fprintf(f, "spot %g %g %g %g %d %d %d %u %s\n", s.a.x, s.a.y, s.b.x, s.b.y, s.part, s.row, s.of, s.is, s.name.c_str());
    for (int i = 0; i < (home ? d.end : (int)rows.size()); i++) {
        const focus::Edge e = edge_of(home, rows, i);
        fprintf(f, "row %d %d %d %d %d %d %d %d\n", i, home || can_choose(rows[(size_t)i]), e.first, e.last, e.left, e.right, e.steps, e.opens);
    }
    if (home) for (const auto &line : g_home.lines) { fprintf(f, "line"); for (int i : line) fprintf(f, " %d", i); fputc('\n', f); }
    fclose(f);
}
static bool launcher_key(int key)
{
    if (!focus::now.busy) keys_used();         /* (a click on a row of a page comes as a key as well) */
    if (ui.pad_used && in_side_menu() && key > neoui::K_BACK && key != neoui::K_START) return true;   /* (the page under the menu hears nothing) */
    return typing_key(key) || focus_key(key);
}
/* what a controller's buttons do now, the most useful first: under the side menu what leads there, or what to do in it,
   and under the page what to do on it */
struct Bar { std::vector<std::string> side, page; };
static Bar bar_items()
{
    Bar bar;
    if (ui.capturing() || ui.pages.empty()) return bar;
    auto key = [](int button) { return "{" + pad_key(button) + "} "; };
    const std::string a = key(SDL_CONTROLLER_BUTTON_A), b = key(SDL_CONTROLLER_BUTTON_B), x = key(SDL_CONTROLLER_BUTTON_X), y = key(SDL_CONTROLLER_BUTTON_Y);
    const int typing = typing_place();
    auto &t = bar.page;
    if (g_letters && typing) {
        t = { a + "type", x + "delete" };
        if (typing == 1) t.push_back(y + "space");
        t.push_back(b + "done");
        return bar;
    }
    const Page &pg = ui.pages.back();
    const bool home = ui.pages.size() == 1 && pg.title == "GAMES";
    if (online_page_is("QUIT LAUNCHER?")) { t = { a + "choose", b + "cancel" }; return bar; }
    const int at = pg.focus.on ? focus::find(focus::now.spots, pg.focus) : -1;
    if (at >= 0 && focus::now.spots[(size_t)at].part == focus::SIDE) { bar.side = { a + "open", b + "close" }; return bar; }
    bar.side = { key(SDL_CONTROLLER_BUTTON_START) };
    if (at >= 0) {
        t.push_back(a + (focus::now.spots[(size_t)at].is & focus::TYPES ? "type" : "choose"));
        if (!home) t.push_back(b + "back");
        else if (pg.sel >= 0) t.push_back(b + "back to the games");
        else if (!lib_query.empty()) t.push_back(b + "end the search");
    } else if (home) {
        if (pg.sel >= 0) { t.push_back(a + (g_filter == F_RECENT ? "play again" : "play")); t.push_back(y + "options"); }
        if (!lib_query.empty()) t.push_back(b + "end the search");
    } else {
        const std::vector<Row> rows = pg.build();
        if (!pg.informs() && pg.sel < (int)rows.size()) {
            const Row &r = rows[(size_t)pg.sel];
            if (r.change) t.push_back("{<>} change");
            if (r.activate) t.push_back(a + (r.kind == neoui::ROW_PAGE ? "open" : pg.help.rfind("A:SET", 0) == 0 ? "set" : "choose"));
        }
        if (const std::string own = neoui::pad_hint(pg.help, pad_key, true); !own.empty()) t.push_back(own);
        t.push_back(b + "back");
    }
    if (typing && !(at >= 0 && (focus::now.spots[(size_t)at].is & focus::TYPES))) t.push_back(x + (typing == 1 ? "search" : "type"));
    if (pg.title == "GUIDES") { if (g_guide_more > 0) t.push_back("{RS} read on"); }
    else if (home && at < 0) { if (g_home.lines.size() > (g_filter == F_RECENT ? 4 : 1)) t.push_back(g_filter == F_RECENT ? "{RS} scroll" : "{RS} next letter"); }
    else if (at < 0 && pg.informs()) { if (pg.extent > 0) t.push_back("{^v} read on"); }
    else if (at < 0 && focus::now.end > focus::now.first && (pg.tabs > 1 ? pg.tab_end - pg.tab_first : focus::now.end - focus::now.first) > pg.visible) t.push_back("{RS} scroll");
    return bar;
}
static void draw_bar(ImDrawList *dl, ImVec2 pos, ImVec2 size, float h, float s)
{
    const ImVec2 a(pos.x, pos.y + size.y - h), b(pos.x + size.x, pos.y + size.y);
    dl->AddRectFilled(a, b, arcade::SURFACE);
    dl->AddRectFilled(a, ImVec2(b.x, a.y + std::max(1.f, s)), arcade::LINE);
    ImFont *f = arcade::regular();
    const float fs = 14.5f * s, y = a.y + (h - arcade::text_h(f, fs)) / 2;
    const float side = Panel::kWide * s;        /* (as wide as the menu that slides in over it) */
    dl->AddRectFilled(ImVec2(a.x + side - s, a.y), ImVec2(a.x + side, b.y), arcade::LINE);
    auto show = [&](const std::vector<std::string> &items, float x, float end) {
        for (const auto &item : items) {
            const float w = arcade::keys_w(f, fs, item);
            if (x + w > end) break;
            arcade::keys(dl, f, fs, x, y, arcade::TEXT, item);
            x += w + 26 * s;
        }
    };
    const Bar bar = bar_items();
    show(bar.side, a.x + 19 * s, a.x + side - 4 * s);
    if (bar.side.size() == 1) {                /* (Start: AG Menu, with the logo as its first word) */
        const float x = a.x + 19 * s + arcade::keys_w(f, fs, bar.side[0]) + 3 * s;
        arcade::ag_mark(dl, ImVec2(x, a.y + (h - 16 * s) / 2), .59f * s, arcade::ACCENT);
        arcade::text(dl, arcade::semibold(), fs, x + 34 * s, y, arcade::TEXT, "Menu");
    }
    show(bar.page, a.x + side + 20 * s, b.x - 16 * s);
}
/* the frame round what the keys are on; a game's tile and the rows of a list have their own mark */
static void draw_frame(ImDrawList *dl, float s)
{
    if (!focus::now.keys || focus::now.here < 0) return;
    const focus::Spot &m = focus::now.spots[(size_t)focus::now.here];
    const float out = m.part == focus::SIDE || m.part == focus::PARTS ? 0 : 3 * s;
    dl->AddRect(ImVec2(m.a.x - out, m.a.y - out), ImVec2(m.b.x + out, m.b.y + out), arcade::ACCENT, 6 * s, 0, 2 * s);
}

std::function<void()> draw_ui(Uint32 *redraw_in_ms)
{
    ui.foot_room = 0;
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const float s = arcade::scale(vp->Size, g_cfg.text_size);
    dl->AddRectFilled(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y), arcade::BG);
    arcade::grad_rect(dl, vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + std::min(vp->Size.y, 360 * s)), arcade::BG_TOP, arcade::BG, 0, 0, true);
    g_pic_loads = 0;
    g_pic_more = false;
    std::function<void()> after;   /* what a click does: run when the drawing is done */
    const bool home = ui.pages.size()==1 && ui.pages.front().title=="GAMES" && !ui.capturing();
    const float bs = std::min({ s, vp->Size.x / 920, vp->Size.y / 626 }), bar = pads_shown() ? std::floor(36 * bs) : 0;
    const ImVec2 pos=vp->Pos, size(vp->Size.x, vp->Size.y - bar);
    {
        const size_t depth = ui.pages.size();
        const std::string title = ui.pages.back().title;
        const int sel = ui.pages.back().sel;
        const bool pressed = focus::now.press;
        g_panel.step(!pads_shown(), in_side_menu());
        focus::begin(title, depth, ui.pages.back().focus, sel);
        dl->ChannelsSplit(2);                  /* the page, and the side menu over it */
        draw_shell(home,dl,pos,size,s,redraw_in_ms,after);
        if (!g_panel.beside && g_panel.menu > 0) {
            const float x = pos.x + Panel::kWide * g_panel.menu * bs, foot = pos.y + size.y;
            dl->ChannelsSetCurrent(0);
            dl->AddRectFilled(ImVec2(x, pos.y), ImVec2(pos.x + size.x, foot), IM_COL32(0, 0, 0, (int)(130 * g_panel.menu)));
            const ImU32 shade = IM_COL32(0, 0, 0, (int)(90 * g_panel.menu)), none = IM_COL32(0, 0, 0, 0);
            dl->AddRectFilledMultiColor(ImVec2(x, pos.y), ImVec2(x + 22 * bs, foot), shade, none, none, shade);
        }
        dl->ChannelsMerge();
        draw_frame(dl,s);
        focus::Place place;
        g_draw_again = focus::finish(place) || pressed || g_panel.moves;
        if (ui.pages.size() == depth && ui.pages.back().title == title) {
            if (focus::now.keys && !place.on && focus::now.here < 0 && ui.pages.back().sel < 0)   /* nothing is chosen: the frame goes to what helps first */
                for (int part : { focus::HERO, focus::BODY, focus::TOP, focus::TABS }) if (const int i = focus::home_of(focus::now.spots, part); i >= 0) {
                    const focus::Spot &m = focus::now.spots[(size_t)i];
                    place = { true, m.part, m.name, m.middle() };
                    g_draw_again = true;
                    break;
                }
            ui.pages.back().focus = place;
            if (!g_panel.beside && in_side_menu() && pressed && after) ui.pages.back().focus = ui.pages.back().left;   /* an entry was chosen: the menu goes away */
            g_draw_again |= focus::now.keys && ui.pages.back().sel != sel;
            static const char *const test = getenv("NGL_GUI_TEST_SPOTS");
            if (test) write_spots(test, home);
        }
    }
    draw_typing(dl,pos,size,s);
    if (bar > 0) draw_bar(dl, vp->Pos, vp->Size, bar, bs);
    {   /* a message: over the foot of every page, not over the menu at the left */
        const float side = (g_panel.beside ? Panel::kWide : 0) * s;
        const ImVec2 at(pos.x + side, pos.y), room(size.x - side, size.y - (ui.foot_room + 16) * s);
        std::string note;
        Uint32 age = 0, left = 0;
        if (ui.note(&note, &age, &left)) {
            g_draw_again |= arcade::note(dl, at, room, s, arcade::message(note), age, left);
            if (redraw_in_ms) *redraw_in_ms = std::min(*redraw_in_ms, left > 220 ? left - 220 : 16);
        }
    }
    return after;
}

/* can the game start now? If it still has to be checked or translated, that is done first, and then `then` runs
   (nothing given: the game is played) */
bool get_ready(const Game &g, std::function<void()> then, const std::string &say)
{
    if (!neo(g)) { forget_waiting(); return true; }
    if (g.status == Status::Bad || lack_of(g) == Lack::runtime) { ui.say(lack_text(g), 12000); return false; }
#ifdef NGL_AOT_ONLY_68K
    const std::string key = g.key();
    bool busy = key == g_job_path;
    if (!g.id.empty()) {
        const std::string dir = game_cache(g);
        busy |= lock_active(dir);
        if (!busy && exists(dir + "/game.so") && !exists(dir + "/game.so.load_error") && ngl_library_fresh(dir.c_str())) {
            forget_waiting();
            return true;
        }
    }
    if (!busy) {
        g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), key), g_queue.end());
        g_behind.erase(key);
        if (g_stopped.erase(key)) keep_stopped();
        /* another one is being made ready that nobody waits for: it gives way and comes next */
        if (const std::string other = g_job_path; g_job && (g_behind.count(other) || g_outdated_queued.count(other))) { cancel_job(); g_queue.push_front(other); }
        g_queue.push_front(key);
    }
    play_after_translation = key;
    g_when_ready = std::move(then);
    ui.say(say, 12000);
    return false;
#else
    (void)then; (void)say;
    return true;
#endif
}

void poll_opening()
{
    if (!g_opening.work.valid() || g_opening.work.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    const std::string why = g_opening.work.get();
    const auto then = std::move(g_opening.then);
    g_opening.then = nullptr;
    if (!then) return;                            /* (opened before anybody asked for it: open_behind) */
    if (!why.empty()) ui.say(why, 20000);
    else if (!g_game) then();
}
static void open_part(const std::string &part) { g_opening.work = std::async(std::launch::async, [at = part]() mutable { std::string why; return ag::parts::open(at, why) ? std::string() : why; }); }
/* what the player's games need and still lies packed is opened behind the window, one part after the other: so Play starts at once */
static void open_behind()
{
    static std::set<std::string> known;
    if (g_opening.work.valid() || g_scan.valid()) return;
    std::set<std::string> parts;
    {
        std::lock_guard<std::mutex> lk(g_mx);
        for (auto &g : g_games) if (counted(g) && !g.checking) if (const std::string part = part_of(g); !part.empty()) parts.insert(part);
    }
    for (auto &part : parts) if (known.insert(part).second && ag::parts::waits(part)) { g_opening.then = nullptr; open_part(part); return; }
}
/* true: its part is being opened, and then the game starts by itself */
static bool opened_first(const Game &g, std::function<void()> then)
{
    const std::string part = part_of(g);
    if (part.empty() || !ag::parts::waits(part)) return false;
    g_opening.then = std::move(then);
    ui.say("Getting " + (g.sys == Sys::Other ? system_name(other_system(g)) : std::string("the game")) + " ready. Only the first time, a few seconds. Then " + g.title + " starts by itself.", 180000);
    if (!g_opening.work.valid())   /* (else the one before is still at it: play() comes back here after it) */
        open_part(part);
    return true;
}

/* how a running game is left */
static bool our_menu(const Game &g) { return g.sys != Sys::Other || ag::engines::in_our_player(g.engine); }
static std::string way_out(const Game &g, const controls::Used &used)
{
    const std::string keys = controls::menu_keys(used);
    if (used.pad) return our_menu(g) ? keys + "  open the AG Menu" : "Hold  " + keys + "  for 2 seconds to close the game";
    return our_menu(g) ? keys + "  opens the AG Menu" : g.engine == "mame" || g.engine == "dolphin" ? "{key:Esc}  closes the game" : g.engine == "psp" ? "{key:Esc}  opens the PSP's menu" : "{key:Alt} + {key:F4}  closes the game";
}
/* false: a game that was added just now is still being looked at. `then` gets it when that is done */
bool looked_at(const Game &g, const std::string &say, std::function<void(const std::string &key)> then)
{
    static std::string waiting;
    static std::function<void(const std::string &)> after;
    if (!g.checking) return true;
    const bool asked = !waiting.empty();
    waiting = g.set;
    after = std::move(then);
    ui.say(say, 20000);
    if (!asked) rescan_behind([]() {
        const std::string set = std::move(waiting);
        const auto go = std::move(after);
        waiting.clear();
        after = nullptr;
        std::string key;
        { std::lock_guard<std::mutex> lk(g_mx); for (auto &x : g_games) if (x.standalone && x.set == set && !x.checking) key = x.key(); }
        if (!key.empty() && go) go(key);
    });
    return false;
}
void ready_page()
{
    ui.push("GETTING READY", []() {
        std::vector<Row> rows;
        const auto all = coming_games();
        for (const auto &g : all)
            rows.push_back(neoui::page_row(g.title, [key = g.key()]() { game_options_page(key); }, "Do this one first, or cancel it.", true,
                                           [say = g.status == Status::Unknown ? std::string("Waits") : g.status == Status::Queued ? "Waits" : how_far(g)]() { return say; }));
        if (all.empty()) rows.push_back(neoui::info("EVERY GAME IS READY", ""));
        else rows.push_back(neoui::action("CANCEL ALL", [all]() {
            for (const auto &g : all) stop_ready(g.key());
            ui.pop();
            ui.say("Stopped. The games stand under \"Not ready\", where you can start them again.");
        }, "None of them gets ready now."));
        return rows;
    });
}
/* the states of the games, once a second. A game that comes into the list, or leaves it, never moves the choice to another one */
static void look_at_states()
{
    const bool home = !ui.pages.empty() && ui.pages.front().title == "GAMES";
    const std::string chosen = home ? selected_path() : "";
    refresh_status();
    static std::set<std::string> were;
    std::string ready, title;
    {
        std::set<std::string> now;
        std::lock_guard<std::mutex> lk(g_mx);
        for (auto &g : g_games) {
            const std::string key = neo(g) ? g.key() : "";
            if (key.empty()) continue;
            if (coming(g)) now.insert(key);
            else if (g.status == Status::Native && were.count(key)) { ready = key; title = g.title; }
        }
        were.swap(now);
    }
    if (!home) return;
    if (!chosen.empty() && selected_path() != chosen) choose_game(chosen);
    if (ready.empty() || ready == play_after_translation) return;
    ui.say(title + " is ready to play.", 8000);
    if (ready == g_choose_ready && selected_path() == g_chosen_then && ui.pages.size() == 1) choose_game(ready);
}
void play(const std::string &path, bool interpreter, const std::vector<std::string> &extra)
{
    Game g = game_copy(path);
    if (g.path.empty()) return;
    if (!g.need.empty()) { choose_missing(g); return; }
    if (g.sys == Sys::Other && !ag::engines::ready(g.engine)) { ui.say(engine_gone(g.engine), 14000); return; }
    if (!looked_at(g, "Looking at the game first. Then it starts by itself.", [extra](const std::string &key) { play(key, false, extra); })) return;
    if (neo(g) && play_after_translation == path && !g_when_ready) {
        ui.say(g.title + " starts by itself as soon as it is ready.");
        return;
    }
    if (!interpreter && !get_ready(g, nullptr, g.title + " gets ready first. About a minute, only this once. Then it starts by itself.")) return;
    if (opened_first(g, [path, interpreter, extra]() { play(path, interpreter, extra); })) return;
    /* Release the display before starting the child. Keep the library visible for the focus handoff. */
    bool released = (SDL_GetWindowFlags(g_win) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN;
    if (released) {
        if (const char *message = set_window_fullscreen(g_win, false, false)) { ui.say(message); return; }
    }
    const controls::Used used{ pads_shown(), ngl::open_pads(), ui.used_pad };
    ui.say("Starting " + g.title + "...  " + way_out(g, used), 20000);
    plat_setenv("AG_BY_PAD", used.pad ? "1" : "");       /* (the game's menu and cards name the same buttons: neoui::in_use) */
    launch(g, interpreter, extra);
    if (!g_game && released) apply_library_fullscreen();
    if (!g_game) ui.say("COULD NOT START THE GAME");
#ifndef _WIN32
    if (g_game) SDL_HideWindow(g_win);
#endif
}

} // namespace


int gui_main(const char *argv0)
{
    (void)argv0;
    g_exe = plat_exe_path();
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
    load_settings();
    if (!ag::discovery::checked(games_folder(), true).empty()) {
        mkdirs(games_folder());
        if (!ag::discovery::checked(games_folder() + "/PUT YOUR GAMES HERE.txt", true).empty() &&
            !exists(games_folder() + "/PUT YOUR GAMES HERE.txt"))
            if (FILE *f = fopen((games_folder() + "/PUT YOUR GAMES HERE.txt").c_str(), "wb")) {
                fputs("Arcade Launcher looks in this folder every time it starts, and while it is open.\r\n\r\n"
                      "Paste your game files here, as they are (do not unpack them):\r\n"
#ifdef AG_CPS_PILOT
                      "  - Capcom CPS-1 and CPS-2 games: the game's .zip (for example dino.zip, ffight.zip, sfa3.zip)\r\n"
                      "    If the launcher asks for a second .zip, it is the main version of the same game: add it too\r\n"
#endif
                      "  - Neo Geo games: the game's .zip (for example kof97.zip). The system file neogeo.zip is not needed for most\r\n"
                      "  - Neo Geo CD games: the game's folder or disc image\r\n"
                      "  - Other arcade games: the .zip as MAME names it. PlayStation, Wii and GameCube games: the disc image\r\n"
                      "  - Nintendo 64: .z64, .n64, .v64. Nintendo DS: .nds. Also in a .zip\r\n"
                      "  - PSP: .iso, .cso, .chd or .pbp\r\n"
                      "  - Games of older consoles (NES, Super Nintendo, Game Boy, Mega Drive, Master System, PC Engine, Atari and others):\r\n"
                      "    the game's file (.nes, .sfc, .gb, .gba, .md, .sms, .pce ...), also in a .zip\r\n\r\n"
                      "The games show up in the launcher's Library by themselves.\r\n"
                      "You can also keep games anywhere else: press \"+ Add games\" in the launcher and choose the files,\r\nor \"Add the whole folder\" there.\r\n", f);
                fclose(f);
            }
    }
    savedFrame=banner_frame();
    load_idcache();
#ifdef AG_CPS_PILOT
    g_ready.load(ag::paths::library_ready());
#endif
    check_tools();
    load_stopped();
    rescan(); refresh_status(); refresh_meta();
    start_id_worker();
    rescan_behind(nullptr);          /* selected sources and packed games: shown as soon as it is there */

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    int win_w = 1280, win_h = 800;
    if (const char *sz = getenv("NGL_GUI_SIZE")) sscanf(sz, "%dx%d", &win_w, &win_h);   /* test: window size */
    SDL_Window *win = SDL_CreateWindow("Arcade Games", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, win_w, win_h,
                                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI |
                                       (g_cfg.fullscreen && !g_cfg.exclusive_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return 1; }
    g_win = win;
    ngl::set_player_devices(g_cfg.devices);
    ngl_devices_start();
    ui.grab = launcher_key;
    if (g_cfg.fullscreen) apply_library_fullscreen();
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC | SDL_RENDERER_ACCELERATED);
    if (!ren) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); return 1; }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    neoui::load_font(plat_exe_dir());
    arcade::load_fonts();
    arcade::set_theme(g_cfg.theme != 0);
    arcade::title_bar(win);
#ifdef _WIN32
    io.MouseDoubleClickTime = std::max(0.3f, GetDoubleClickTime() / 1000.f);   /* as set in Windows, not ImGui's own shorter time */
    io.MouseDoubleClickMaxDist = 12;
#endif
    g_ren = ren;
    SDL_SetWindowMinimumSize(win, 760, 520);
    ImGui_ImplSDL2_InitForSDLRenderer(win, ren);
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;   /* the pointer is ours (hidden in fullscreen) */
    ImGui_ImplSDLRenderer2_Init(ren);

    bool done = false;
    Uint32 last_status = 0;
    bool test_translate = getenv("NGL_GUI_TEST_TRANSLATE_ALL") != nullptr;   /* test: queue everything */
    const char *test_add_dir = getenv("NGL_GUI_TEST_ADD_DIR");
    Uint32 test_add_at = test_add_dir && strrchr(test_add_dir, '@') ? (Uint32)atol(strrchr(test_add_dir, '@') + 1) : 0;
    games_page();
    if (g_cfg.auto_check_updates) start_update(false);
    if (const char *t = getenv("NGL_GUI_TEST_SETTINGS")) {                     /* test: open game settings */
        std::string found;
        { std::lock_guard<std::mutex> lk(g_mx); for (auto &g : g_games) if (g.path.find(t) != std::string::npos) { found = g.key(); break; } }
        if (!found.empty()) game_settings_page(found);
    }
    if (const char *t = getenv("NGL_GUI_TEST_ONLINE_HOST")) {                  /* test: open Host a match for a game */
        std::string found;
        { std::lock_guard<std::mutex> lk(g_mx); for (auto &g : g_games) if (!g.dup && g.path.find(t) != std::string::npos) { found = g.key(); break; } }
        if (!found.empty()) { refresh_status(); g_host_key = found; online_host_page(found); }
    }
    if (const char *t = getenv("ARCADERECOMP_NET_FORWARD")) g_net_forward = strcmp(t, "off") != 0;   /* test: the router not asked */
    if (const char *t = getenv("NGL_GUI_TEST_SAY")) ui.say(t, 60000);    /* test: a message */
    if (getenv("NGL_GUI_TEST_ONLINE_JOIN")) { refresh_status(); if (online_service().empty()) online_join_page(); else online_join(); }   /* test: open Join a match */
    if (const char *t = getenv("NGL_GUI_TEST_ONLINE_HOST_NOW")) {              /* test: host a game with the service */
        std::string found;
        { std::lock_guard<std::mutex> lk(g_mx); for (auto &g : g_games) if (!g.dup && g.path.find(t) != std::string::npos) { found = g.key(); break; } }
        if (!found.empty()) { refresh_status(); online_host(found); }
    }
    std::string keys_later = getenv("NGL_GUI_KEYS_LATER") ? getenv("NGL_GUI_KEYS_LATER") : "";   /* test: "MS:keys;MS:keys" */
    auto test_keys = [](const std::string &keys) {   /* test: menu input (neoui::Key codes as letters a=1...); queued events:
                                                        #<scancode>, key press; !<button>, gamepad button press */
        for (const char *c = keys.c_str(); *c; c++) {
            if (*c >= 'a' && *c <= 'k') ui.input(*c - 'a' + 1);
            else if (*c == '#' || *c == '!') {
                SDL_Event ev{};
                char *end;
                long n = strtol(c + 1, &end, 10);
                if (*c == '#') { ev.type = SDL_KEYDOWN; ev.key.keysym.scancode = (SDL_Scancode)n; }
                else { ev.type = SDL_CONTROLLERBUTTONDOWN; ev.cbutton.button = (Uint8)n; }
                SDL_PushEvent(&ev);
                c = end - 1;
            }
        }
    };
    if (const char *keys = getenv("NGL_GUI_KEYS")) test_keys(keys);
    const char *shot = getenv("NGL_GUI_SHOT");
    std::string shot_path = shot ? shot : "";
    int shot_after = 2000;
    Uint32 shot_t0 = SDL_GetTicks();
    if (shot && strchr(shot, '@')) { shot_after = atoi(strchr(shot, '@') + 1); shot_path.resize(shot_path.find('@')); }
    bool redraw = true;
    Uint32 drawn_at = shot_t0 - 16, redraw_in_ms = 1000, drawn_revision = 0;
    std::vector<std::string> dropped;
    const char *test_add_files = getenv("NGL_GUI_TEST_ADD_FILES");   /* test: "file|file@ms", as dropped on the launcher */
    bool clicked = false, pressed = false;   /* the mouse: a button went down; something on the screen was pressed (menu_click) */
    const auto paint = [&](bool shot_ready) {
        drawn_at = SDL_GetTicks();
        redraw_in_ms = 1000;
        drawn_revision = ui.revision();
        redraw = false;
        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        auto after=draw_ui(&redraw_in_ms);
        ImGui::Render();
        SDL_RenderSetScale(ren, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), ren);
        if (shot_ready) {   /* test: NGL_GUI_SHOT=file.bmp[@ms] */
            int w, h;
            SDL_GetRendererOutputSize(ren, &w, &h);
            SDL_Surface *sf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
            if (sf && SDL_RenderReadPixels(ren, nullptr, SDL_PIXELFORMAT_ARGB8888, sf->pixels, sf->pitch) == 0)
                SDL_SaveBMP(sf, shot_path.c_str());
            if (sf) SDL_FreeSurface(sf);
            done = true;
        }
        SDL_RenderPresent(ren);
        return after;
    };
    while (!done) {
        SDL_Event e;
        {   /* ArcadeRecomp: the launcher works with the mouse too, so the pointer stays; only a controller hides it, until it moves */
            static int shown = -1;
            const int want = focus::now.keys && ui.pad_used ? SDL_DISABLE : SDL_ENABLE;
            if (shown != want) { SDL_ShowCursor(want); shown = want; }
        }
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_WINDOWEVENT) ngl_devices_event(&e);
            if (e.type == SDL_QUIT && !update_installing) done = true;
            else if (e.type == SDL_RENDER_DEVICE_RESET) {
                ImGui_ImplSDLRenderer2_DestroyDeviceObjects();
                pictures_forget();
                for(auto &pic:art){pic.clear();pic.checked=false;}
                if(draftArt.tex){draftArt.clear();draftArt.load(art_file(0,true));}
                redraw = true;
            } else if (e.type == SDL_WINDOWEVENT || e.type == SDL_RENDER_TARGETS_RESET) {
                redraw = true;
            } else if (e.type >= SDL_JOYDEVICEADDED && e.type <= SDL_CONTROLLERDEVICEREMOVED &&
                       (e.type == SDL_JOYDEVICEADDED || e.type == SDL_JOYDEVICEREMOVED ||
                        e.type == SDL_CONTROLLERDEVICEADDED || e.type == SDL_CONTROLLERDEVICEREMOVED)) {
                if (ngl_devices_event(&e)) redraw = true;
            } else if (!update_installing && (e.type == SDL_MOUSEBUTTONUP ||   /* (also when the press has started a game) */
                                              (!g_game && (e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEWHEEL)))) {
                static const bool no_mouse = getenv("NGL_GUI_NO_MOUSE") != nullptr;   /* test: pictures taken while the PC is in use */
                if (no_mouse) continue;
                clicked = clicked || e.type == SDL_MOUSEBUTTONDOWN;
                const bool unseen = pads_shown() && e.type == SDL_MOUSEBUTTONDOWN;
                pointer_used(e);
                redraw = true;
                if (unseen) continue;              /* (there was no pointer to be seen: this click only brings the mouse back) */
                ImGui_ImplSDL2_ProcessEvent(&e);   /* the mouse: tiles, tabs, buttons and rows (arcade_look.h) */
                redraw = true;
            } else if (e.type == SDL_DROPFILE) {   /* game files and folders dropped on the launcher: taken together when all are here */
                if (e.drop.file) dropped.push_back(e.drop.file);
                SDL_free(e.drop.file);
            } else if (e.type == SDL_DROPCOMPLETE) {
                if (!g_game && !update_installing && !dropped.empty()) { add_paths(dropped); redraw = true; }
                dropped.clear();
            } else if (!g_game && !update_installing) {
                if (e.type == SDL_KEYDOWN) ui.pad_used = false;
                if (search_input(e) || library_input(e) || online_code_key(e) || online_type_key(e)) redraw = true;   /* Join a match: the code typed; a name typed */
                else ui.key_event(&e);
            }
        }
        if (poll_update()) redraw = true;
        if (online_poll()) redraw = true;
        if (!g_game && poll_scan()) redraw = true;
        menu_click(clicked, pressed);
        clicked = pressed = false;
        if (g_quit) done = true;
        if (done) break;
        if (g_game) {                             /* a game is running: wait for it */
            int code = 0;
            if (plat_poll(g_game, &code)) {
                cps_session.finish(code);
                plat_free(g_game);
                g_game = nullptr;
                ngl_devices_lend(NGL_PADS_OURS);
                if (code == 10) { g_quit = true; continue; }   /* QUIT LAUNCHER in the game (main.c) */
                Uint32 window_flags = SDL_GetWindowFlags(win);
                load_settings();                  /* the in-game menu may have changed them */
                ngl::set_player_devices(g_cfg.devices);
                refresh_meta();                   /* play time, last start */
                pictures_look_again();            /* the game's last screen is its picture now */
                ui.ignore_held(400);              /* buttons still held from the game must not act */
                g_mouse_rests = SDL_GetTicks() + 1000;
                if (window_flags & SDL_WINDOW_HIDDEN) SDL_ShowWindow(win);
                if (SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED) SDL_RestoreWindow(win);
                if (window_flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED))
                    SDL_RaiseWindow(win);
                apply_library_fullscreen();
                if (g_played_standalone && code >= 3 && code <= 6) {   /* refused by its worker: what was known does not count any more */
                    check_everything();
                    ui.say("The game did not start. Checking its files again...");
                    rescan_behind([]() { ui.say("Done: the game's files are checked again"); });
                }
                else if (code == 12) {            /* it came to a part that was not prepared, and noted it (recomp_rt.c, strict_stop) */
                    const Game g = game_copy(g_played_key);
                    if (!g.path.empty() && !g.id.empty()) {
                        remove((game_cache(g) + "/game.so").c_str());
                        launcher_log("%s: a new part of the game was found; prepared again", g.path.c_str());
                        if (g_online_game) { enqueue(g.key()); ui.say("The game came to a part that was not ready yet. It is being added now. Then start the match again.", 20000); }
                        else get_ready(g, nullptr, "The game came to a part that was not ready yet. It is being added now, then the game starts again by itself.");
                    }
                }
                else if (const Game g = game_copy(g_played_key); g.sys == Sys::Other) {
                    const std::string why = code ? ag::engines::why(g.engine, ag::engines::log(g.engine)) : "";
                    if (g_online_game) {}   /* (said below) */
                    else if (code && !why.empty()) ui.say(why, 15000);
                    else if (code) ui.say(g.title + " did not start, or it stopped by itself.", 12000);
                }
                else if (code == 2 || code == 3) ui.say("The game stopped. Its options have \"Get it ready again\".");
                if (g_online_game) {              /* a match: why it could not be made, if the game said */
                    g_online_game = false;
                    online::service_stop();
                    plat_unsetenv("ARCADERECOMP_NET_LOCAL_PORT");
                    if (FILE *f = fopen(online_result_file().c_str(), "r")) {
                        char why[400] = "";
                        size_t n = fread(why, 1, sizeof why - 1, f);
                        why[n] = 0;
                        fclose(f);
                        remove(online_result_file().c_str());
                        if (!strncmp(why, "ENDED: ", 7)) ui.say("THE MATCH ENDED: " + upper(why + 7), 20000);
                        else if (why[0]) ui.say("NO MATCH: " + upper(why), 20000);
                    }
                }
                last_status = 0;
                redraw = true;
            } else {
#ifdef _WIN32
                /* Hiding the active library before the game is foreground can activate another application. */
                if (!g_library_hidden && !(SDL_GetWindowFlags(win) & SDL_WINDOW_HIDDEN) &&
                    plat_game_has_foreground(g_game)) {
                    SDL_HideWindow(win);
                    g_library_hidden = true;   /* the game shows the library again before it closes (#40) */
                }
                if (!g_game_title.empty()) plat_dress(g_game, g_game_title.c_str());
#endif
                const Uint32 t = SDL_GetTicks();
                if (g_game_watched) {
                    static Uint32 since = 0;
                    static const bool test = getenv("AG_PLAY_TEST_FRONT") != nullptr;   /* test: as if the game were in front */
                    ngl_devices_test_frame(t - shot_t0 < 1000 ? -1 : (long)(t - shot_t0));
                    if (!ngl_devices_leaving() || !(test || plat_game_in_front(g_game))) since = 0;
                    else if (!since) since = t;
                    else if (t - since > 2000) { since = 0; plat_close(g_game); }
                }
                redraw |= g_draw_again;
                if ((redraw || ui.revision() != drawn_revision) && !(SDL_GetWindowFlags(win) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED))) paint(false);   /* "Starting..." */
                if (shot && t - shot_t0 >= (Uint32)shot_after) { paint(true); plat_stop(g_game); }
                poll_jobs();
                SDL_Delay(50);
                continue;
            }
        }
        Uint32 now = SDL_GetTicks();
        if (!keys_later.empty() && now - shot_t0 >= (Uint32)atol(keys_later.c_str())) {   /* test: NGL_GUI_KEYS_LATER */
            size_t colon = keys_later.find(':'), end = std::min(keys_later.find(';'), keys_later.size());
            if (colon < end) test_keys(keys_later.substr(colon + 1, end - colon - 1));
            keys_later.erase(0, std::min(end + 1, keys_later.size()));
            redraw = true;
        }
        if (test_add_dir && now - shot_t0 >= test_add_at) {   /* test: NGL_GUI_TEST_ADD_DIR=folder@ms */
            std::string d = test_add_dir;
            d = d.substr(0, d.rfind('@'));
            test_add_dir = nullptr;
            add_paths({ d });
            redraw = true;
        }
        if (test_add_files && strrchr(test_add_files, '@') && now - shot_t0 >= (Uint32)atol(strrchr(test_add_files, '@') + 1)) {
            std::string all(test_add_files, strrchr(test_add_files, '@'));
            test_add_files = nullptr;
            std::vector<std::string> list;
            for (size_t a = 0; a <= all.size();) { size_t b = std::min(all.find('|', a), all.size()); list.push_back(all.substr(a, b - a)); a = b + 1; }
            add_paths(list);
            redraw = true;
        }
        if (now - last_status > 1000) {
            if (!update_installing) poll_jobs();
            if (auto_install_pending && g_cfg.auto_check_updates && g_cfg.auto_install_updates &&
                !update_job)
                start_update(true, true);
            {   /* a game file pasted into (or taken out of) one of the folders: the list follows by itself */
                static std::map<std::string, long long> seen;
                static bool first = true;
                bool changed = false;
                for (const auto &d : g_library_watch) {
                    struct stat st;
                    long long m = ag::discovery::checked(d).empty() || stat(d.c_str(), &st)
                                    ? -1 : (long long)st.st_mtime;
                    auto it = seen.find(d);
                    if (it == seen.end() || it->second != m) { changed |= !first; seen[d] = m; }
                }
                first = false;
                if (!changed && !g_game && !g_scan.valid()) {   /* a ZIP-only game's file is another one now (written over, or gone) */
                    std::lock_guard<std::mutex> lk(g_mx);
                    for (auto &g : g_games) {
                        struct stat st;
                        if (g.standalone || g.sys == Sys::Other) changed |= stat(g.path.c_str(), &st) || (long long)st.st_size != g.size || (long long)st.st_mtime != g.mtime;
                    }
                }
                if (changed && !g_game) rescan_behind(nullptr);
            }
            start_cover_worker();   /* covers the listed games still lack (does nothing when there are none to fetch) */
            if (g_cover_new.exchange(false)) { pictures_look_again(); redraw = true; }
            look_at_states();
            prepare_by_itself();
            open_behind();
            if (!play_after_translation.empty()) {
                Game pending = game_copy(play_after_translation);
                if (pending.status != Status::Queued && pending.status != Status::Translating) {
                    std::function<void()> then = g_when_ready;
                    forget_waiting();
                    if (pending.status == Status::Native) {
                        if (ui.pages.size() == 1) choose_game(pending.key());   /* (it stands in the list now) */
                        if (then) then(); else play(pending.key(), false);
                    }
                    else ui.say(pending.status == Status::Bad ? pending.why : lack_of(pending) == Lack::runtime ? lack_text(pending)
                                : std::string("The game could not be made ready. Its options say why."), 12000);
                }
            }
            if (g_id_dirty.exchange(false)) { std::lock_guard<std::mutex> lk(g_mx); save_idcache(); }
            if (test_translate && g_id_todo == 0) {
                test_translate = false;
                std::vector<std::string> paths;
                { std::lock_guard<std::mutex> lk(g_mx); for (auto &g : g_games) if (!g.dup && (g.status == Status::Untranslated || g.status == Status::Outdated)) paths.push_back(g.key()); }
                for (auto &p : paths) enqueue(p);
            }
            last_status = now;
            redraw = true;   /* refresh externally changing library and translation status once per second */
        }

        ngl_devices_test_frame(now - shot_t0 < 1000 ? -1 : (long)(now - shot_t0));   /* (a test's presses of the first second are for the game that it starts) */
        if (!update_installing) ui.poll(ngl::open_pads());
        if (g_game) continue;

        Uint32 since_draw = now - drawn_at;
        Uint32 flags = SDL_GetWindowFlags(win);
        bool visible = !(flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED));
        bool animation_due = (flags & SDL_WINDOW_INPUT_FOCUS) && since_draw >= redraw_in_ms;
        bool shot_ready = shot && now - shot_t0 >= (Uint32)shot_after;
        bool draw_due = redraw || ui.revision() != drawn_revision || animation_due;
        if (!shot_ready && (!visible || !draw_due || since_draw < 16)) {
            SDL_Delay(8);   /* keep polling controller input and SDL events independently of drawing */
            continue;
        }

        auto after=paint(shot_ready);
        // A save/reset can free the textures referenced by this frame's ImGui commands.
        if (after && !update_installing) { after(); redraw=true; pressed=true; }
        if (g_draw_again) redraw = true;
        Uint32 spent = SDL_GetTicks() - now;
        if (spent < 8) SDL_Delay(8 - spent);
    }

    g_scan_stop = true;
    if (update_job) plat_free(update_job);
    /* a running translation keeps going in its own session; its helper process removes the lock file */
    if (g_id_dirty) { std::lock_guard<std::mutex> lk(g_mx); save_idcache(); }
    pictures_forget();
    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    discard_art();
    for(auto &pic:art)pic.clear();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    /* a look through the folders that is still running was told to stop: it ends here, while all it uses is still there
       (left to end by itself after main, it would use what the program has already put away) */
    if (g_scan.valid()) g_scan.wait();
    ag::sfx::end();
    SDL_Quit();
    return 0;
}
