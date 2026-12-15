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

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <ctime>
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
#include <thread>
#include <vector>

#include <dirent.h>
#include <signal.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include "platform.h"

extern "C" {
#include "recomp_rt.h"
const char *cart_title(const char *set, const char **year, const char **maker);
const char *cart_canonical_set(const char *set);
bool cart_probe(const char *path, bool *kizuna);
bool disc_archive_is_cd(const char *zip, char *title, size_t size);
bool cart_neo_info(const char *path, char name[34], char maker[18], unsigned *year);
int gui_main(const char *argv0);
const char **ngl_translator_argv(const char *disc, bool learn, const char *board, char buf[2][1100], const char *argv[8]);   /* main.c */
}

namespace {

/* ---------- paths ---------------------------------------------------------- */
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
    FILE *f = fopen((cache_dir() + "/launcher.log").c_str(), "a");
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
void load_settings() { g_cfg = ngl::load_settings(); }
void save_settings() { ngl::save_settings(g_cfg); }

/* ---------- library -------------------------------------------------------- */
enum class Sys { CD, AES, CPS };
enum class Status { Unknown, Untranslated, Queued, Translating, Native, Failed, Outdated };   /* Outdated: library of an older translator generation */

struct Game {
    std::string path, title, set, year, maker;
    Sys sys = Sys::CD;
    std::string program;      /* CPS: the game's own program (cps/<set>.exe); path is then the ROM set */
    long long size = 0, mtime = 0;
    std::string id;           /* empty until known */
    Status status = Status::Unknown;
    bool favourite = false;   /* from the game settings */
    long long play_seconds = 0, last_played = 0;   /* from the play statistics */
    int order = 0;            /* scan order (ROM folders in their order): the first copy of a game wins */
    int four_player = -1;    /* Kizuna board variant, or -1 for games without a choice */
    std::string key() const { return four_player == 1 ? path + "\t4p" : path; }
    const char *board_arg() const { return four_player < 0 ? nullptr : four_player ? "--four-player" : "--two-player"; }
    bool dup = false;         /* another copy of a game listed earlier (same cartridge set or CD id): hidden */
};

std::vector<Game> g_games;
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

void scan_dir(const std::string &dir, int depth, std::vector<Game> &out)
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
    while (dirent *e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        std::string p = dir + "/" + e->d_name;
        struct stat st;
        if (stat(p.c_str(), &st)) continue;
        if (S_ISDIR(st.st_mode)) { if (depth < 3) scan_dir(p, depth + 1, out); continue; }
        std::string x = ext_of(p);
        Game g;
        g.path = p; g.size = st.st_size; g.mtime = st.st_mtime;
        if (x == "chd" || x == "cue" || x == "iso") {
            g.sys = Sys::CD;
            g.title = stem_of(p);
        } else if (char cd_title[256]; x == "zip" && disc_archive_is_cd(p.c_str(), cd_title, sizeof cd_title)) {
            g.sys = Sys::CD;                     /* CD image (CUE sheet or ISO) packed in a ZIP */
            g.title = cd_title;
        } else if (x == "neo" || x == "zip") {
            bool kizuna;
            if (!cart_probe(p.c_str(), &kizuna)) continue;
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
                if (!strcasecmp(set, "kizuna") || !strcasecmp(set, "kizuna4p")) g.title = stem;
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
        } else continue;
        if (g.four_player < 0) use_dat(g);
        out.push_back(g);
    }
    closedir(d);
}

/* CPS games (ArcadeRecomp). A CPS game is its own program, built with cps2recomp from the player's own ROM set:
     <launcher folder>/cps/<set>.exe        the game program, with the files it needs beside it (SDL3.dll ...)
     <launcher folder>/cps/roms/<set>.zip   the ROM set (or beside the program, or in one of the ROM folders)
     <launcher folder>/cps/titles.tsv       optional: "<set> TAB <title>" a line
   A program without its ROM set is not listed. Nothing is translated here: the program holds the game's code.
   Games kept somewhere else: every game folder of the settings is searched the same way (the folder itself and
   its "cps" folder), so CPS games on another drive show up in the same list. */
std::string cps_dir() { return std::string(plat_exe_dir()) + "/cps"; }
std::string games_folder() { return std::string(plat_exe_dir()) + "/games"; }   /* ArcadeRecomp: the default place for game files */
void scan_cps_dir(const std::string &dir, const std::vector<std::string> &rom_dirs, std::vector<Game> &out)
{
    DIR *d = opendir(dir.c_str());
    if (!d) return;
    std::map<std::string, std::string> titles;
    if (FILE *f = fopen((dir + "/titles.tsv").c_str(), "r")) {
        char line[512];
        while (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (char *t = strchr(line, '\t')) { *t = 0; titles[lower(line)] = t + 1; }
        }
        fclose(f);
    }
    while (dirent *e = readdir(d)) {
        std::string p = dir + "/" + e->d_name;
        if (ext_of(p) != "exe") continue;
        const std::string set = lower(stem_of(p));
        if (set.find("launcher") != std::string::npos) continue;
        bool listed = false;                      /* the first place a game is found in wins */
        for (auto &o : out) if (o.sys == Sys::CPS && o.set == set) { listed = true; break; }
        if (listed) continue;
        std::vector<std::string> places = { dir + "/roms/" + set + ".zip", dir + "/" + set + ".zip", cps_dir() + "/roms/" + set + ".zip" };
        for (auto &rd : rom_dirs) places.push_back(rd + "/" + set + ".zip");
        std::string rom;
        for (auto &place : places) if (exists(place)) { rom = place; break; }
        if (rom.empty()) continue;
        Game g;
        g.sys = Sys::CPS;
        g.program = p;
        g.path = rom;
        g.set = set;
        g.id = "cps-" + set;
        g.title = titles.count(set) ? titles[set] : neoui::upper(set);
        g.status = Status::Native;
        struct stat st;
        if (!stat(rom.c_str(), &st)) { g.size = st.st_size; g.mtime = st.st_mtime; }
        out.push_back(g);
    }
    closedir(d);
}
void scan_cps(const std::vector<std::string> &rom_dirs, std::vector<Game> &out)
{
    scan_cps_dir(cps_dir(), rom_dirs, out);
    for (auto &rd : rom_dirs) {
        if (rd == cps_dir()) continue;
        scan_cps_dir(rd + "/cps", rom_dirs, out);
        scan_cps_dir(rd, rom_dirs, out);
    }
}

/* id cache: path \t size \t mtime \t id */
std::map<std::string, std::string> g_idcache;
std::string id_key(const Game &g) { return g.key() + (g.four_player == 0 ? "\t2p" : "") + "\t" + std::to_string(g.size) + "\t" + std::to_string(g.mtime); }

void load_idcache()
{
    FILE *f = fopen((cache_dir() + "/library_ids.tsv").c_str(), "r");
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
    std::string p = cache_dir() + "/library_ids.tsv", tmp = p + ".tmp";
    FILE *f = fopen(tmp.c_str(), "w");
    if (!f) return;
    for (auto &kv : g_idcache) fprintf(f, "%s\t%s\n", kv.first.c_str(), kv.second.c_str());
    fclose(f);
    plat_rename(tmp.c_str(), p.c_str());
}

void mark_duplicates();
void rescan()
{
    std::vector<Game> v;
    for (auto &d : g_cfg.rom_dirs) scan_dir(d, 0, v);
    scan_cps(g_cfg.rom_dirs, v);
    for (size_t i = 0; i < v.size(); i++) v[i].order = (int)i;
    std::sort(v.begin(), v.end(), [](const Game &a, const Game &b) { return lower(a.title) < lower(b.title); });
    for (auto &g : v) {
        auto it = g_idcache.find(id_key(g));
        if (it != g_idcache.end()) g.id = it->second;
    }
    std::lock_guard<std::mutex> lk(g_mx);
    g_games.swap(v);
    mark_duplicates();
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

std::string run_print_id(const Game &g)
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
                for (auto &g : g_games) if (g.id.empty()) todo.push_back(g);
            }
            g_id_todo = (int)todo.size();
            std::mutex qm;
            size_t next = 0;
            auto work = [&]() {
                for (;;) {
                    size_t i;
                    { std::lock_guard<std::mutex> lk(qm); if (next >= todo.size()) return; i = next++; }
                    std::string id = run_print_id(todo[i]);
                    std::string key = id_key(todo[i]);
                    std::lock_guard<std::mutex> lk(g_mx);
                    if (!id.empty()) {
                        g_idcache[key] = id;
                        g_id_dirty = true;
                        for (auto &g : g_games) if (id_key(g) == key) g.id = id;
                    }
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

std::string game_cache(const Game &g) { return cache_dir() + "/recomp/" + g.id; }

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
static int lib_generation(const std::string &dir)
{
    int gen = 1;
    if (FILE *f = fopen((dir + "/generation.txt").c_str(), "r")) {
        if (fscanf(f, "%d", &gen) != 1) gen = 1;
        fclose(f);
    }
    return gen;
}
static std::set<std::string> g_outdated_queued;   /* paths queued for a rebuild of an outdated library */

bool any_running_lock()
{
    std::lock_guard<std::mutex> lk(g_mx);
    for (auto &g : g_games) if (!g.id.empty() && lock_active(game_cache(g))) return true;
    return false;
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
        return;
    }
    g_job_lock = dir + "/.running";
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
    g_job = plat_spawn(argv.data(), logp.c_str(), PLAT_DETACH | PLAT_NO_WINDOW);
    if (!g_job) {
        launcher_log("translation of %s: could not start %s (%s)", g.path.c_str(), argv[0], plat_spawn_error());
        remove(g_job_lock.c_str());
        return;
    }
    launcher_log("translation of %s started (log: %s)", g.path.c_str(), logp.c_str());
    g_job_path = g.key();
}

void poll_jobs()
{
    if (g_job && plat_poll(g_job, nullptr)) {
        remove(g_job_lock.c_str());
        plat_free(g_job);
        g_job = nullptr;
        g_job_path.clear();
    }
    if (g_job || g_queue.empty() || any_running_lock()) return;
    std::string p = g_queue.front();
    if (g_game && g_outdated_queued.count(p)) return;   /* background rebuilds wait while a game runs */
    std::lock_guard<std::mutex> lk(g_mx);
    for (auto &g : g_games)
        if (g.key() == p) {
            if (g.id.empty()) return;          /* wait for the id */
            g_queue.pop_front();
            std::string d = game_cache(g);
            if (!exists(d + "/game.so") || exists(d + "/game.so.load_error") || lib_generation(d) != NGL_LIB_GENERATION)
                start_job(g);
            return;
        }
    g_queue.pop_front();                       /* game vanished from the library */
}

void cancel_job()
{
    if (play_after_translation == g_job_path) play_after_translation.clear();
    if (g_job) plat_stop(g_job);
}

void enqueue(const std::string &path)
{
    if (path == g_job_path) return;
    { std::lock_guard<std::mutex> lk(g_mx); for (auto &g : g_games) if (g.key() == path && g.sys == Sys::CPS) return; }
    if (std::find(g_queue.begin(), g_queue.end(), path) == g_queue.end()) g_queue.push_back(path);
}

/* the same game in several files (cartridge set in two folders, a CD as CHD and CUE): one entry, the copy
   found first; the others are hidden. CDs are compared once their id is known. Called with g_mx held. */
void mark_duplicates()
{
    std::map<std::string, int> first;   /* key -> lowest scan order */
    /* ZIPs by set name (clones may share a P-ROM), .neo files and CDs by id once it is known */
    auto key = [](const Game &g) { return g.sys == Sys::AES && !g.set.empty() ? "set:" + lower(g.set) : g.id.empty() ? "" : (g.sys == Sys::CD ? "cd:" : "neo:") + g.id; };
    for (auto &g : g_games) {
        std::string k = key(g);
        if (k.empty()) continue;
        auto it = first.find(k);
        if (it == first.end() || g.order < it->second) first[k] = g.order;
    }
    for (auto &g : g_games) { std::string k = key(g); g.dup = !k.empty() && first[k] != g.order; }
}

void refresh_status()
{
    std::vector<std::string> outdated;
    {
    std::lock_guard<std::mutex> lk(g_mx);
    mark_duplicates();
    for (auto &g : g_games) {
        if (g.sys == Sys::CPS) { g.status = Status::Native; continue; }   /* its program holds the game's code */
        if (g.id.empty()) { g.status = Status::Unknown; continue; }
        std::string d = game_cache(g);
        if (g.key() == g_job_path || lock_active(d)) g.status = Status::Translating;
        else if (std::find(g_queue.begin(), g_queue.end(), g.key()) != g_queue.end()) g.status = Status::Queued;
        else if (exists(d + "/game.so") && !exists(d + "/game.so.load_error")) {
            if (lib_generation(d) == NGL_LIB_GENERATION) g.status = Status::Native;
            else if (!g_cfg.auto_retranslate) g.status = Status::Outdated;   /* rebuilt only when asked */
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

/* ---------- playing -------------------------------------------------------- */
plat_proc *g_game = nullptr;

SDL_Window *g_win = nullptr;   /* the library window */
#ifdef _WIN32
bool g_library_hidden = false;   /* hidden once for the running game; the game shows it again when it ends */
#endif
std::string last_picture_file(const Game &g);
void pictures_look_again();
void online_options_page();
void launch(const Game &g, bool interpreter, const std::vector<std::string> &extra)
{
    if (g.sys != Sys::CPS) {   /* the game writes its last screen there when it ends: its picture on the home screen */
        mkdirs(cache_dir() + "/pictures");
        plat_setenv("ARCADE_LAST_PICTURE", last_picture_file(g).c_str());
    }
    std::vector<std::string> args = { g_exe, g.path, "--scale", std::to_string(g_cfg.scale) };
    std::string log;
    if (g.sys == Sys::CPS) {
        /* a CPS game is its own program (cps2recomp's): what it keeps goes under the launcher's user folder */
        const std::string keep = ngl::config_dir() + "/cps/" + g.set;
        mkdirs(keep);
        args = { g.program, "--rom", g.path, "--eeprom", keep + "/eeprom.bin", "--settings", keep + "/settings.ini" };
        log = keep + "/game.log";
    }
    if (g_cfg.fullscreen) args.push_back("--fullscreen");
    if (g.sys != Sys::CPS) {
#ifdef NGL_AOT_ONLY_68K
    args.push_back("--no-auto-recomp");  // the library owns the queue
#else
    if (interpreter) args.push_back("--interpreter");
#endif
    if (const char *board = g.board_arg()) args.push_back(board);
    }
    for (auto &x : extra) args.push_back(x);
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
    if (g.sys != Sys::CPS)
        for (auto &x : extra) if (x == "--host" || x == "--join") log = cache_dir() + "/online_log.txt";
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
    g_game = plat_spawn(av.data(), log.empty() ? nullptr : log.c_str(), PLAT_GAME_WINDOW | (g.sys == Sys::CPS ? PLAT_NO_WINDOW : 0));
    if (!g_game) launcher_log("play %s: %s", g.path.c_str(), plat_spawn_error());
}

/* ---------- UI (neoui.h): gamepad/keyboard only, Neo Geo look ---------------------------------------
 *   game list: Up/Down select, Left/Right previous/next first letter, LB/RB page, A play, Y game options,
 *   Select filter, LB/RB letter, LT/RT page, Start (Esc) main menu */
using neoui::Row;
using neoui::Page;
using neoui::upper;
neoui::Menu ui;
std::vector<SDL_GameController *> g_pads;
bool g_quit = false;

void apply_library_fullscreen()
{
    if (const char *message = set_window_fullscreen(g_win, g_cfg.fullscreen, g_cfg.exclusive_fullscreen))
        ui.say(message);
}

enum Filter { F_ALL, F_FAVOURITES, F_RECENT, F_NEOGEO, F_CPS, F_CD, F_AES, F_NATIVE, F_NOT_NATIVE, F_COUNT };
int g_filter = F_ALL;
const char *filter_names[] = { "ALL GAMES", "FAVOURITES", "RECENTLY PLAYED", "NEO GEO", "CAPCOM CPS", "NEO GEO CD", "NEO GEO AES/MVS", "READY TO PLAY",
                               "NOT TRANSLATED" };

const char *status_text(Status s)
{
    switch (s) {
    case Status::Native: return "NATIVE";
    case Status::Translating: return "TRANSLATING";
    case Status::Queued: return "QUEUED";
    case Status::Untranslated: return "UNTRANSLATED";
    case Status::Failed: return "FAILED";
    case Status::Outdated: return "OUTDATED";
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
    case Status::Failed: return neoui::COL_RED;
    case Status::Outdated: return neoui::COL_ORANGE;
    default: return neoui::COL_GREY;
    }
}

bool matches(const Game &g)
{
    if (g.dup) return false;
    switch (g_filter) {
    case F_FAVOURITES: return g.favourite;
    case F_RECENT: return g.last_played > 0;
    case F_NEOGEO: return g.sys != Sys::CPS;
    case F_CPS: return g.sys == Sys::CPS;
    case F_CD: return g.sys == Sys::CD;
    case F_AES: return g.sys == Sys::AES;
    case F_NATIVE: return g.status == Status::Native;
    case F_NOT_NATIVE: return g.status != Status::Native;
    default: return true;
    }
}

std::vector<int> visible_games()
{
    std::vector<int> v;
    std::lock_guard<std::mutex> lk(g_mx);
    for (int i = 0; i < (int)g_games.size(); i++) if (matches(g_games[i])) v.push_back(i);
    /* one list for every system: Neo Geo, then Neo Geo CD, then CPS, each by title (the home screen puts a heading
       above each when more than one is shown) */
    auto rank = [](int i) { const Game &g = g_games[(size_t)i]; return g.sys == Sys::CPS ? 2 : g.sys == Sys::CD ? 1 : 0; };
    if (g_filter != F_RECENT) std::stable_sort(v.begin(), v.end(), [&](int a, int b) { return rank(a) < rank(b); });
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
    return g_games[(size_t)v[(size_t)s]].path;
}

void play(const std::string &path, bool interpreter, const std::vector<std::string> &extra = {});
void online_host_page(const std::string &path);
void online_join_page();
void online_host(const std::string &path);
void online_join();
void online_pick_host_page();
std::string fit_title(const std::string &path) { return upper(game_copy(path).title); }

/* Shared folder browser for ROM and custom shader directories. */
void folder_browser(const std::string &dir, std::function<void(const std::string &)> chosen)
{
#ifdef _WIN32
    if (dir.empty()) {                         /* Windows: "" = the list of drives */
        char drives[32];
        plat_drives(drives);
        ui.push("SELECT DRIVE", [drives, chosen]() {
            std::vector<Row> rows;
            for (const char *c = drives; *c; c++) {
                std::string root = std::string(1, *c) + ":/";
                rows.push_back(neoui::page_row(root, [root, chosen]() { folder_browser(root, chosen); }, root));
            }
            return rows;
        }, nullptr, "A:OPEN  B:BACK", []() { return std::string(); });
        return;
    }
#endif
    auto subs = std::make_shared<std::vector<std::string>>();
    namespace fs = std::filesystem;
    std::error_code error;
    for (fs::directory_iterator it(fs::u8path(dir), error), end; !error && it != end; it.increment(error)) {
        std::string name = it->path().filename().u8string();
        std::error_code entry_error;
        if (!name.empty() && name.front() != '.' && it->is_directory(entry_error)) subs->push_back(name);
    }
    std::sort(subs->begin(), subs->end(), [](const std::string &a, const std::string &b) { return strcasecmp(a.c_str(), b.c_str()) < 0; });
    ui.push("SELECT FOLDER", [dir, subs, chosen]() {
        std::vector<Row> rows;
        rows.push_back(neoui::action("USE THIS FOLDER", [dir, chosen]() { chosen(dir); }, dir));
#ifdef _WIN32
        rows.push_back(neoui::page_row("DRIVES", [chosen]() { folder_browser("", chosen); }, "browse another drive"));
#endif
        std::string up = fs::u8path(dir).parent_path().generic_u8string();
        if (!up.empty() && up != dir)
            rows.push_back(neoui::action(".. (PARENT FOLDER)", [up, chosen]() { ui.pop(); folder_browser(up, chosen); }, up));
        for (auto &s : *subs) {
            std::string sub = dir.back() == '/' ? dir + s : dir + "/" + s;
            rows.push_back(neoui::page_row(upper(s) + "/", [sub, chosen]() { folder_browser(sub, chosen); }, sub));
        }
        return rows;
    }, nullptr, "A:OPEN/USE  B:BACK", [dir]() { return dir; });
}

void pop_to(size_t depth) { while (ui.pages.size() > depth) ui.pages.pop_back(); }

std::string library_pad_name(int player)
{
    if (player >= (int)g_pads.size()) return "";
    const char *name = SDL_GameControllerName(g_pads[(size_t)player]);
    return name ? name : "GAMEPAD";
}

void settings_page()
{
    ui.push("SETTINGS", []() {
        std::vector<Row> rows;
        rows.push_back(neoui::header("LAUNCHER"));
        rows.push_back(neoui::choice("COLOURS", { "DARK", "LIGHT" }, []() { return g_cfg.theme; },
                                     [](int v) { g_cfg.theme = v; arcade::set_theme(v != 0); save_settings(); }));
        rows.push_back(neoui::choice("TEXT SIZE", { "SMALL", "MEDIUM", "LARGE" }, []() { return g_cfg.text_size; },
                                     [](int v) { g_cfg.text_size = v; save_settings(); },
                                     "HOW BIG THE LAUNCHER'S TEXT AND BUTTONS ARE"));
        rows.push_back(neoui::choice("GAME PICTURES", { "OFFICIAL COVERS", "LAST SCREEN PLAYED" }, []() { return g_cfg.covers; },
                                     [](int v) { g_cfg.covers = v; save_settings(); pictures_look_again(); },
                                     "OFFICIAL COVERS: EACH GAME'S ARCADE FLYER, FETCHED FROM THE INTERNET ONCE (ONLY THE GAME'S NAME IS ASKED FOR). "
                                     "YOUR OWN PICTURE ALWAYS WINS: PUT <GAME>.PNG IN THE COVERS FOLDER"));
        rows.push_back(neoui::choice("START FULL SCREEN", { "OFF", "ON" }, []() { return g_cfg.fullscreen ? 1 : 0; },
                                     [](int v) { g_cfg.fullscreen = v != 0; save_settings(); apply_library_fullscreen(); },
                                     "THE LAUNCHER AND THE GAMES; F11 SWITCHES IT ANY TIME"));
        rows.push_back(neoui::header("SOUND AND ONLINE"));
        rows.push_back(neoui::number("SOUND VOLUME", []() { return std::to_string(g_cfg.volume) + " %"; },
                                     [](int d) { g_cfg.volume = std::clamp(g_cfg.volume + d * 5, 0, 100); save_settings(); },
                                     "HOW LOUD THE GAMES ARE (ALSO IN A GAME'S ESC MENU)"));
        rows.push_back(neoui::page_row("ONLINE OPTIONS", []() { online_options_page(); }, "INPUT DELAY, THE ROUTER, THE MATCH SERVICE"));
        rows.push_back(neoui::page_row("KEYS AND GAMEPADS", []() {
            controls::open(ui, g_cfg.input, []() { save_settings(); }, library_pad_name);
        }, "CHANGE THE KEYS AND GAMEPAD BUTTONS OF BOTH PLAYERS"));
        rows.push_back(neoui::header("GAME FOLDERS (EVERY ONE IS LOOKED THROUGH)"));
        rows.push_back(neoui::action("OPEN THE GAMES FOLDER", []() { SDL_OpenURL(("file:///" + games_folder()).c_str()); },
                                     "PASTE GAME .ZIP FILES THERE: THEY SHOW UP IN THE LIBRARY BY THEMSELVES"));
        rows.push_back(neoui::action("OPEN THE COVERS FOLDER", []() {
            mkdirs(ngl::config_dir() + "/covers");
            SDL_OpenURL(("file:///" + ngl::config_dir() + "/covers").c_str());
        }, "YOUR OWN PICTURE FOR A GAME: SAVE IT THERE AS <GAME>.PNG, FOR EXAMPLE KOF97.PNG"));
        for (size_t i = 0; i < g_cfg.rom_dirs.size(); i++) {
            std::string d = g_cfg.rom_dirs[i];
            Row r = neoui::page_row(d, [d]() {
                ui.push("ROM FOLDER", [d]() {
                    std::vector<Row> rr;
                    rr.push_back(neoui::info("PATH", upper(d)));
                    rr.push_back(neoui::action("REMOVE THIS FOLDER", [d]() {
                        g_cfg.rom_dirs.erase(std::remove(g_cfg.rom_dirs.begin(), g_cfg.rom_dirs.end(), d), g_cfg.rom_dirs.end());
                        save_settings(); rescan(); refresh_meta(); start_id_worker();
                        ui.say("FOLDER REMOVED");
                        ui.pop();
                    }, d));
                    return rr;
                });
            }, d + (exists(d) ? "" : "  (NOT FOUND)"));
            if (!exists(d)) r.value_col = neoui::COL_RED;
            rows.push_back(r);
        }
        rows.push_back(neoui::action("ADD FOLDER", []() {
            size_t depth = ui.pages.size();
            folder_browser(browser_start(), [depth](const std::string &d) {
                if (std::find(g_cfg.rom_dirs.begin(), g_cfg.rom_dirs.end(), d) == g_cfg.rom_dirs.end()) g_cfg.rom_dirs.push_back(d);
                save_settings(); rescan(); refresh_meta(); start_id_worker();
                pop_to(depth);
                ui.say("FOLDER ADDED: " + d);
            });
        }, "CD images (.chd, .cue, .iso, or packed in a .zip), cartridge sets (.zip, MAME/FBNeo naming) and .neo files"));
        rows.push_back(neoui::header("GAMES"));
        rows.push_back(neoui::choice("DEFAULT REGION", { "JAPAN", "USA", "EUROPE" }, []() { return g_cfg.region; },
                                     [](int v) { g_cfg.region = v; save_settings(); }, "language, texts and censorship; per game in the game options"));
        rows.push_back(neoui::choice("CARTRIDGE SYSTEM", { "HOME (AES)", "ARCADE (MVS)" }, []() { return g_cfg.mvs ? 1 : 0; },
                                     [](int v) { g_cfg.mvs = v != 0; save_settings(); },
                                     "arcade: coins, credits, attract mode and title as on an arcade board; per game in the game options"));
        rows.push_back(neoui::choice("FREE PLAY (ARCADE)", { "OFF", "ON" }, []() { return g_cfg.free_play ? 1 : 0; },
                                     [](int v) { g_cfg.free_play = v != 0; save_settings(); },
                                     "on: START begins a game; off: insert coins first (COIN, or SELECT)"));
        rows.push_back(neoui::choice("AUTO-LOAD LAST SAVE STATE", { "OFF", "ON" },
                                     []() { return g_cfg.auto_load_state ? 1 : 0; },
                                     [](int v) { g_cfg.auto_load_state = v != 0; save_settings(); },
                                     "resume from the newest usable save state when starting a game"));
        rows.push_back(neoui::choice("AUTO-RETRANSLATE OLD GAMES", { "OFF", "ON" },
                                     []() { return g_cfg.auto_retranslate ? 1 : 0; },
                                     [](int v) {
                                         g_cfg.auto_retranslate = v != 0; save_settings();
                                         if (!v) {   /* drop the background rebuilds; requested ones stay queued */
                                             for (auto &p : g_outdated_queued)
                                                 g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), p), g_queue.end());
                                             g_outdated_queued.clear();
                                         }
                                     },
                                     "on: rebuild translations from an older launcher version in the background; "
                                     "off: only when you choose TRANSLATE NOW, TRANSLATE ALL GAMES or PLAY"));
        rows.push_back(neoui::number("WINDOW SCALE", []() { return std::to_string(g_cfg.scale) + "X"; },
                                     [](int d) { g_cfg.scale = std::clamp(g_cfg.scale + d, 1, 8); save_settings(); }));
        rows.push_back(neoui::choice("PICTURE WIDTH", { "AUTO", "304 PIXELS", "320 PIXELS" },
                                     []() { return g_cfg.picture_width; },
                                     [](int v) { g_cfg.picture_width = v; save_settings(); }));
        rows.push_back(neoui::header("PICTURE (NEO GEO GAMES)"));
        rows.push_back(neoui::choice("LOOK", { "SHARP PIXELS", "SMOOTH", "CRT SCREEN" }, []() {
            return g_cfg.shader_on ? 2 : g_cfg.smooth ? 1 : 0;   /* (another shader chosen in a game also reads as the CRT look) */
        }, [](int v) {
            g_cfg.shader_on = v == 2;
            g_cfg.smooth = v == 1;
            if (v == 2) {
                g_cfg.shader = ngl::preset_to_setting(ngl::bundled_shader_dir() + "/crt/crt-guest-advanced-fast.slangp");
                g_cfg.shader_params = ngl::ShaderParams();
            }
            save_settings();
        }, "crt screen: like an arcade monitor (scanlines, soft glow). more looks in a game: Esc > shader settings"));
        rows.push_back(neoui::choice("SHAPE", { "4:3 LIKE THE ARCADE", "SQUARE PIXELS", "STRETCH TO THE WINDOW", "16:9 WIDE", "16:9 ZOOM" }, []() { return g_cfg.aspect; },
                                     [](int v) { g_cfg.aspect = v; save_settings(); },
                                     "16:9 wide fills a wide screen: the middle keeps its shape, the edges are stretched. 16:9 zoom fills it and cuts the top and bottom. 4:3 is the real shape"));
        rows.push_back(neoui::choice("SIDES OF THE SCREEN", { "BLACK", "GLOW" }, []() { return g_cfg.sides; },
                                     [](int v) { g_cfg.sides = v; save_settings(); },
                                     "a 4:3 game on a wide screen leaves the sides empty: black, or a soft glow of the game's own colours (nothing is stretched)"));
        rows.push_back(neoui::choice("SIZE", { "AS BIG AS FITS", "WHOLE STEPS ONLY" }, []() { return g_cfg.scale_mode; },
                                     [](int v) { g_cfg.scale_mode = v; save_settings(); },
                                     "whole steps: every game pixel is the same size on screen (cleanest with sharp pixels)"));
        rows.push_back(neoui::info("CPS GAMES", "SET IN THE GAME'S OWN MENU"));
        rows.push_back(neoui::header("WINDOW"));
        rows.push_back(neoui::choice("FULLSCREEN MODE", { "BORDERLESS", "EXCLUSIVE" },
                                     []() { return g_cfg.exclusive_fullscreen ? 1 : 0; },
                                     [](int v) {
                                         g_cfg.exclusive_fullscreen = v != 0;
                                         save_settings();
                                         if (g_cfg.fullscreen) apply_library_fullscreen();
                                     }, "shared by the library and games"));
        rows.push_back(neoui::page_row("MY PRESETS FOLDER", []() {
            size_t depth = ui.pages.size();
            folder_browser(browser_start(), [depth](const std::string &d) {
                g_cfg.shader_dir = d; save_settings(); pop_to(depth); ui.say("PRESET FOLDER SET");
            });
        }, "optional, next to the bundled Sonkun and guest presets (chosen in the in-game menu)", true,
           []() { std::string d = g_cfg.shader_dir; return d.empty() ? std::string("NONE") : upper(d.substr(d.rfind('/') + 1)); }));
        if (!g_cfg.shader_dir.empty())
            rows.push_back(neoui::action("CLEAR MY PRESETS FOLDER", []() { g_cfg.shader_dir.clear(); save_settings(); }));
        return rows;
    });
}

plat_proc *update_job = nullptr;
bool update_installing = false;
bool auto_install_pending = false;
std::string update_version, update_status;

std::string update_helper()
{
#ifdef _WIN32
    return std::string(plat_exe_dir()) + "/tools/update_launcher.py";
#else
    if (!getenv("APPIMAGE")) return "";
    return std::string(plat_exe_dir()) + "/../share/neogeo-launcher/tools/update_launcher.py";
#endif
}

std::string update_result_path() { return cache_dir() + "/update-result.txt"; }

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
    return cache_dir() + "/update-" + std::to_string(getpid()) + ".log";
}

void start_update(bool install, bool automatic = false)
{
    if (update_job || !updater_available()) return;
    if (install && update_busy()) {
        if (!automatic) update_status = "WAIT FOR CHECKING AND TRANSLATION TO FINISH";
        return;
    }
    auto_install_pending = false;
#ifdef _WIN32
    std::string python = std::string(plat_exe_dir()) + "/python/python.exe";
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
        std::vector<Row> rows{neoui::info("CURRENT VERSION", NGL_VERSION)};
        if (!updater_available()) {
            rows.push_back(neoui::header("USE AN APPIMAGE OR PORTABLE WINDOWS PACKAGE TO UPDATE"));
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
            }, "install and restart when no game or translation is running"));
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

std::string online_result_file() { return cache_dir() + "/online_result.txt"; }
std::string code_game(const Game &g) { return lower(!g.set.empty() ? g.set : stem_of(g.path)); }
std::string clipboard_text()
{
    char *t = SDL_GetClipboardText();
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

/* this side's code made from a fresh check of the line, and copied. false: said why */
bool online_make_code(int port)
{
    Game g = game_copy(g_on.path);
    if (g.path.empty()) return false;
    online::Probe pr = online::probe(port);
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
    return SDL_SetClipboardText(g_on.my_code.c_str()) == 0;
}

void online_start()
{
    Game g = game_copy(g_on.path);
    if (g.path.empty()) { ui.say("NO GAME CHOSEN"); return; }
    if (g.status != Status::Native) { ui.say("PLAY THIS GAME ALONE ONCE FIRST (IT HAS TO BE TRANSLATED)", 8000); return; }
    if (!g_on.hosting && !g_on.have_theirs) { ui.say("PASTE THE CODE FROM YOUR FRIEND FIRST"); return; }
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
            service = online::service_start(g_on.theirs.addresses);
            if (service.empty()) { ui.say("COULD NOT START THE MATCH (LOCAL SERVICE)"); return; }
        }
        if (g_on.hosting) extra = { "--host", port };
        else {
            SDL_setenv("ARCADERECOMP_NET_LOCAL_PORT", port.c_str(), 1);
            extra = { "--join", "ARCADE" };
        }
        extra.insert(extra.end(), { "--net-service", service, "--net-relay", "off", "--net-forward", g_net_forward ? "on" : "off" });
    } else {
        if (g_on.hosting) extra = { "--host", port };
        else extra = { "--join", "code", "--net-local", port };
        if (g_on.have_theirs) extra.insert(extra.end(), { "--net-peer", peers, "--net-forward", g_net_forward ? "on" : "off" });
        extra.insert(extra.end(), { "--net-delay", std::to_string(g_net_delay) });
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
        if (!g.dup && g.sys != Sys::CD && (g.sys == Sys::CPS) == c.cps && code_game(g) == c.game) return g.key();
    return "";
}

Row online_router_row()
{
    return neoui::choice("ASK THE ROUTER TO OPEN THE PORT", { "NO", "YES" }, []() { return g_net_forward ? 1 : 0; },
                         [](int v) { g_net_forward = v != 0; },
                         "UPnP: the game asks your home router to let the match in, and to close the port after. try YES if you cannot connect");
}

void online_host_page(const std::string &path)
{
    g_on = OnlineSide();
    g_on.path = path;
    g_on.hosting = true;
    ui.push("HOST: DIRECT CODES", []() {
        std::vector<Row> rows;
        rows.push_back(neoui::header("STEP 1: YOUR CODE"));
        Row mk = neoui::action(g_on.my_code.empty() ? "MAKE MY CODE AND COPY IT" : "COPY MY CODE AGAIN", []() {
            if (!g_on.my_code.empty()) { ui.say(SDL_SetClipboardText(g_on.my_code.c_str()) == 0 ? "CODE COPIED. PASTE IT IN A CHAT TO YOUR FRIEND" : "COULD NOT COPY THE CODE", 8000); return; }
            if (online_make_code(kHostPort)) ui.say("CODE COPIED. PASTE IT IN A CHAT TO YOUR FRIEND", 10000);
        }, "the code tells your friend's launcher which game and where your PC is. send it in any chat app");
        mk.value = []() { return g_on.my_code.empty() ? std::string("NOT MADE YET") : neoui::fit(g_on.my_code, 20) + ".."; };
        rows.push_back(mk);
        rows.push_back(neoui::info("YOUR INTERNET LINE", line_text()));
        rows.push_back(neoui::header("STEP 2: THE REPLY CODE"));
        Row rp = neoui::action("PASTE THE REPLY CODE FROM YOUR FRIEND", []() {
            online::Code c;
            std::string why;
            if (!online::read_code(clipboard_text(), c, why)) { ui.say(why, 8000); return; }
            if (c.host) { ui.say("THAT IS A HOST CODE (MAYBE YOUR OWN). COPY THE REPLY CODE YOUR FRIEND SENT", 9000); return; }
            Game g = game_copy(g_on.path);
            if (c.game != code_game(g) || c.cps != (g.sys == Sys::CPS)) { ui.say("THAT REPLY CODE IS FOR ANOTHER GAME: " + upper(c.game), 9000); return; }
            g_on.theirs = c;
            g_on.have_theirs = true;
            ui.say(c.strict ? "REPLY CODE TAKEN. YOUR FRIEND HAS A STRICT ROUTER: IT MAY NOT CONNECT" : "REPLY CODE TAKEN. NOW START THE MATCH", 9000);
        }, "your friend's launcher makes it from your code. not needed on the same network or with an opened port");
        rp.value = []() { return std::string(g_on.have_theirs ? "TAKEN" : "NOT YET"); };
        rp.value_col = g_on.have_theirs ? neoui::COL_GREEN : neoui::COL_GREY;
        rows.push_back(rp);
        rows.push_back(neoui::header("STEP 3"));
        rows.push_back(neoui::action("START THE MATCH", []() { online_start(); },
                                     g_on.have_theirs ? "the game opens and waits for your friend to start too"
                                                      : "without a reply code: only for the same network, or an opened port (UDP 7845)"));
        rows.push_back(online_router_row());
        return rows;
    }, nullptr, "A:OK  B:BACK", [path]() { return fit_title(path); });
}

void online_join_page()
{
    g_on = OnlineSide();
    g_on.hosting = false;
    ui.push("JOIN: DIRECT CODES", []() {
        std::vector<Row> rows;
        rows.push_back(neoui::header("STEP 1: THE CODE FROM YOUR FRIEND"));
        Row ps = neoui::action("PASTE THE CODE FROM YOUR FRIEND", []() {
            online::Code c;
            std::string why;
            if (!online::read_code(clipboard_text(), c, why)) { ui.say(why, 8000); return; }
            if (!c.host) { ui.say("THAT IS A REPLY CODE (MAYBE YOUR OWN). COPY THE CODE YOUR FRIEND SENT", 9000); return; }
            std::string path = online_find_game(c);
            if (path.empty()) { ui.say("YOUR FRIEND HOSTS " + upper(c.game) + ": THAT GAME IS NOT IN YOUR LIST", 10000); return; }
            g_on = OnlineSide();
            g_on.path = path;
            g_on.theirs = c;
            g_on.have_theirs = true;
            if (online_make_code(kJoinPort)) ui.say("REPLY CODE COPIED. PASTE IT IN THE CHAT TO YOUR FRIEND, THEN START", 12000);
        }, "copy the whole code your friend sent (ARH-...), then press here");
        ps.value = []() { return g_on.have_theirs ? neoui::fit(upper(game_copy(g_on.path).title), 22) : std::string("NOT YET"); };
        ps.value_col = g_on.have_theirs ? neoui::COL_GREEN : neoui::COL_GREY;
        rows.push_back(ps);
        rows.push_back(neoui::header("STEP 2: YOUR REPLY CODE"));
        Row cp = neoui::action("COPY MY REPLY CODE AGAIN", []() {
            if (g_on.my_code.empty()) { ui.say("PASTE THE CODE FROM YOUR FRIEND FIRST"); return; }
            ui.say(SDL_SetClipboardText(g_on.my_code.c_str()) == 0 ? "REPLY CODE COPIED. PASTE IT IN THE CHAT TO YOUR FRIEND" : "COULD NOT COPY THE CODE", 8000);
        }, "your friend pastes it in their launcher. it tells their game where your PC is");
        cp.value = []() { return g_on.my_code.empty() ? std::string("NOT MADE YET") : neoui::fit(g_on.my_code, 20) + ".."; };
        rows.push_back(cp);
        rows.push_back(neoui::info("YOUR INTERNET LINE", line_text()));
        rows.push_back(neoui::header("STEP 3"));
        rows.push_back(neoui::action("START THE MATCH", []() { online_start(); },
                                     "the game opens and keeps looking for your friend for five minutes"));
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
    static bool read = false;
    if (read) return found;
    read = true;
    if (FILE *f = fopen((std::string(plat_exe_dir()) + "/online_service.txt").c_str(), "r")) {
        char line[400];
        while (fgets(line, sizeof line, f)) {
            std::string t = line;
            while (!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' ' || t.back() == '/')) t.pop_back();
            while (!t.empty() && (t[0] == ' ' || (unsigned char)t[0] >= 0x80)) t.erase(0, 1);   /* (a BOM too) */
            if (t.rfind("https://", 0) == 0 || t.rfind("http://", 0) == 0) { found = t; break; }
        }
        fclose(f);
    }
    return found;
}
std::string online_service_name()
{
    std::string s = online_service();
    if (s.empty()) return "NOT SET UP";
    s = s.substr(s.find("//") + 2);
    return upper(s.substr(0, s.find('/')));
}

const char kCodeLetters[] = "23456789ABCDEFGHJKMNPQRSTUVWXYZ";   /* the service's: no 0, O, 1, I or L */
std::string g_join_code;       /* as typed: up to six of kCodeLetters */
size_t g_code_depth = 0;       /* the Join page's place among the open pages while its code can be typed (0: not open) */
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
void online_start_with_service(const std::string &path, const std::string &join_code)
{
    Game g = game_copy(path);
    if (g.path.empty()) { ui.say("NO GAME CHOSEN"); return; }
    if (g.status != Status::Native) { ui.say("PLAY THIS GAME ALONE ONCE FIRST (IT HAS TO BE TRANSLATED)", 8000); return; }
    std::vector<std::string> extra;
    if (join_code.empty()) extra = { "--host", std::to_string(kHostPort) };
    else extra = { "--join", join_code };
    extra.insert(extra.end(), { "--net-service", online_service(), "--net-forward", g_net_forward ? "on" : "off" });
    online::service_stop();
    plat_unsetenv("ARCADERECOMP_NET_LOCAL_PORT");
    if (g.sys != Sys::CPS) {
        remove(online_result_file().c_str());
        extra.insert(extra.end(), { "--net-result", online_result_file(), "--net-delay", std::to_string(g_net_delay) });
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
void online_lookup()
{
    if (g_looking) return;
    if (g_join_code.size() != 6) { ui.say("THE CODE HAS SIX LETTERS AND DIGITS, LIKE K7Q-M2X"); return; }
    g_looking = true;
    ui.say("ASKING ABOUT MATCH " + code_said(g_join_code) + "...", 9000);
    g_lookup = std::async(std::launch::async, [url = online_service() + "/v1/code/" + g_join_code]() {
        std::string body;
        if (launcher::run_program(std::filesystem::path(), { "-sS", "--max-time", "8", "-w", "\n%{http_code}", url }, &body) != 0) return std::string();
        return body;
    });
}
bool online_poll()
{
    if (!g_looking || !g_lookup.valid() || g_lookup.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    g_looking = false;
    std::string body = g_lookup.get();
    size_t line = body.rfind('\n');
    int status = line == std::string::npos ? 0 : atoi(body.c_str() + line + 1);
    if (status == 0) { ui.say("NO ANSWER FROM THE MATCH SERVICE. CHECK YOUR INTERNET AND TRY AGAIN", 9000); return true; }
    if (status != 200) { ui.say("NO MATCH WITH THE CODE " + code_said(g_join_code) + ". ASK THE HOST FOR THE CODE THEIR GAME SHOWS NOW", 10000); return true; }
    std::string id;
    size_t at = body.find("\"game\":\"");
    if (at != std::string::npos) id = body.substr(at + 8, body.find('"', at + 8) - at - 8);
    std::string path;
    {
        std::lock_guard<std::mutex> lk(g_mx);
        for (auto &g : g_games) {
            if (g.dup || g.sys == Sys::CD) continue;
            if (g.sys == Sys::CPS ? code_game(g) == lower(id) : "neogeo-" + code_game(g) == lower(id)) { path = g.key(); break; }
        }
    }
    if (path.empty()) { ui.say("THAT MATCH IS " + upper(id) + ": THE GAME IS NOT IN YOUR LIST", 10000); return true; }
    online_start_with_service(path, g_join_code);
    return true;
}

Row online_router_row();
Row online_delay_row()
{
    return neoui::choice("INPUT DELAY (NEO GEO)", { "0 FRAMES", "1 FRAME", "2 FRAMES", "3 FRAMES", "4 FRAMES" }, []() { return g_net_delay; },
                         [](int v) { g_net_delay = v; },
                         "if a match stutters, set it higher (both players). more: smoother on a slow line, your moves come a little later");
}
void online_options_page()
{
    ui.push("ONLINE OPTIONS", []() {
        std::vector<Row> rows;
        rows.push_back(online_delay_row());
        rows.push_back(online_router_row());
        rows.push_back(neoui::info("MATCH SERVICE", online_service_name()));
        rows.push_back(neoui::info("LAST MATCH'S MESSAGES", "USER/CACHE/.../ONLINE_LOG.TXT"));
        return rows;
    });
}
/* JOIN: the code typed (keyboard) or pasted, then JOIN. Without the service: the direct codes page */
void online_join()
{
    if (online_service().empty()) { online_join_page(); return; }
    ui.push("JOIN A MATCH", []() {
        std::vector<Row> rows;
        rows.push_back(neoui::header("THE CODE THE HOST'S GAME SHOWS"));
        Row code = neoui::action("CODE", []() {
            std::string c = code_in(clipboard_text());
            if (c.empty()) { ui.say("TYPE THE CODE ON THE KEYBOARD, OR COPY IT IN YOUR CHAT AND PRESS HERE TO PASTE", 9000); return; }
            g_join_code = c;
            ui.say("CODE PASTED: " + code_said(c));
        }, "type it on the keyboard (Backspace takes a letter away), or copy it in your chat and press here to paste it");
        code.value = []() { return g_join_code.empty() ? std::string("___-___") : code_said(g_join_code + std::string(6 - g_join_code.size(), '_')); };
        code.value_col = neoui::COL_GREEN;
        rows.push_back(code);
        rows.push_back(neoui::action("JOIN", []() { online_lookup(); }, "the game is found from the code and joins the match"));
        rows.push_back(neoui::header("MORE"));
        rows.push_back(neoui::page_row("ONLINE OPTIONS", []() { online_options_page(); }, "input delay, the router, the match service"));
        rows.push_back(neoui::page_row("NO SERVICE: DIRECT CODES", []() { online_join_page(); },
                                       "the older way: long codes both players send each other, no service in between"));
        return rows;
    }, nullptr, "A:OK  B:BACK  KEYS:TYPE THE CODE");
    g_code_depth = ui.pages.size();
}
/* a key while the Join page is in front: true if it was a letter of the code */
bool online_code_key(const SDL_Event &e)
{
    if (!g_code_depth || ui.pages.size() != g_code_depth) { if (ui.pages.size() < g_code_depth) g_code_depth = 0; return false; }
    if (e.type != SDL_KEYDOWN) return false;
    SDL_Keycode k = e.key.keysym.sym;
    if (k == SDLK_v && (e.key.keysym.mod & KMOD_CTRL)) {
        std::string c = code_in(clipboard_text());
        if (c.empty()) ui.say("NO MATCH CODE IN WHAT YOU COPIED");
        else g_join_code = c;
        return true;
    }
    if (k == SDLK_BACKSPACE && !g_join_code.empty()) { g_join_code.pop_back(); return true; }
    if (k >= SDLK_KP_1 && k <= SDLK_KP_9) k = SDLK_1 + (k - SDLK_KP_1);
    if (k < 128 && isalnum((int)k) && !(e.key.keysym.mod & (KMOD_CTRL | KMOD_ALT))) {
        char c = (char)toupper((int)k);
        if (!strchr(kCodeLetters, c)) { ui.say(std::string("CODES HAVE NO ") + (c == '0' ? "0" : c == '1' ? "1" : std::string(1, c)) + " IN THEM"); return true; }
        if (g_join_code.size() < 6) g_join_code += c;
        return true;
    }
    return false;
}

/* MAIN MENU > ONLINE: HOST A MATCH: which game */
void online_pick_host_page()
{
    ui.push("HOST A MATCH: WHICH GAME?", []() {
        std::vector<Row> rows;
        std::vector<std::pair<std::string, std::string>> list;
        {
            std::lock_guard<std::mutex> lk(g_mx);
            for (auto &g : g_games)
                if (!g.dup && g.sys != Sys::CD && g.status == Status::Native) list.push_back({ g.title, g.key() });
        }
        std::sort(list.begin(), list.end());
        for (auto &[title, path] : list)
            rows.push_back(neoui::action(neoui::fit(upper(title), 40), [path = path]() { online_host(path); },
                                         online_service().empty() ? "the direct codes page opens" : "the game opens and shows a code to give your friend"));
        if (list.empty()) rows.push_back(neoui::info("NO GAME IS READY", "PLAY ONE ALONE FIRST"));
        return rows;
    });
}

void main_menu_page()
{
    ui.push("MAIN MENU", []() {
        std::vector<Row> rows;
        rows.push_back(neoui::action("BACK TO THE GAMES", []() { ui.pop(); }));
        rows.push_back(neoui::page_row("ONLINE: HOST A MATCH", []() { online_pick_host_page(); },
                                       "pick the game: it opens and shows a code to give your friend"));
        rows.push_back(neoui::page_row("ONLINE: JOIN A MATCH", []() { online_join(); },
                                       "the code the host's game shows"));
        rows.push_back(neoui::page_row("ONLINE: OPTIONS", []() { online_options_page(); }, "input delay, the router, the match service"));
        rows.push_back(neoui::action("TRANSLATE ALL GAMES", []() {
            std::vector<std::string> paths;
            { std::lock_guard<std::mutex> lk(g_mx); for (auto &g : g_games) if (!g.dup && (g.status == Status::Untranslated || g.status == Status::Unknown || g.status == Status::Failed || g.status == Status::Outdated)) paths.push_back(g.key()); }
            for (auto &p : paths) enqueue(p);
            ui.say(std::to_string(paths.size()) + " GAMES QUEUED");
        }, "every game without a current native library, one at a time"));
        rows.push_back(neoui::page_row("SETTINGS", []() { settings_page(); }));
        rows.push_back(neoui::page_row("UPDATES", []() { updates_page(); }));
        rows.push_back(neoui::action("RESCAN FOLDERS", []() { rescan(); refresh_meta(); start_id_worker(); ui.say("FOLDERS SCANNED"); }));
        rows.push_back(neoui::action("QUIT LAUNCHER", []() { g_quit = true; }, "running translations continue in the background"));
        return rows;
    }, [](int key, int) { if (key == neoui::K_START) { ui.pop(); return true; } return false; });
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

void game_options_page(const std::string &path)
{
    ui.push("GAME OPTIONS", [path]() {
        Game g = game_copy(path);
        std::vector<Row> rows;
        rows.push_back(neoui::action("PLAY", [path]() { play(path, false); }));
        if (g.sys != Sys::CD) {
            if (online_service().empty()) {
                rows.push_back(neoui::page_row("ONLINE: HOST A MATCH", [path]() { online_host_page(path); },
                                               "no match service is set up: you and your friend send each other long codes"));
            } else {
                rows.push_back(neoui::action("ONLINE: HOST A MATCH", [path]() { online_host(path); },
                                             "waits for the other player. the game shows a code to give them"));
            }
            rows.push_back(neoui::page_row("ONLINE: JOIN A MATCH", []() { online_join(); }, "the code the host's game shows"));
        }
        if (g.sys == Sys::CPS) {
            rows.push_back(neoui::header("INFO"));
            rows.push_back(neoui::info("SYSTEM", "CAPCOM CPS (CPS2RECOMP)"));
            rows.push_back(neoui::info("SET", upper(g.set)));
            rows.push_back(neoui::info("SETTINGS", "IN THE GAME ITSELF"));
            return rows;
        }
        rows.push_back(neoui::page_row("GAME SETTINGS", [path]() { game_settings_page(path); }, "region, system, CPU speed and soft DIPs"));
        rows.push_back(neoui::page_row("CONTROLS", [g]() {
            auto settings = std::make_shared<GameSettings>(load_game_settings(g));
            controls::open_game(ui, g_cfg.input, settings->input, [g, settings]() {
                ngl::save_game_controls(settings_name(g), g.title, settings->input);
            }, library_pad_name);
        }, "keyboard and gamepad bindings for this game"));
        rows.push_back(neoui::choice("FAVOURITE", { "NO", "YES" }, [g]() { return g.favourite ? 1 : 0; }, [path](int v) {
            Game gg = game_copy(path);
            GameSettings gs = load_game_settings(gg);
            gs.favourite = v != 0;
            save_game_settings(gg, gs);
            std::lock_guard<std::mutex> lk(g_mx);
            for (auto &x : g_games) if (x.key() == path) x.favourite = gs.favourite;
        }, "favourites have their own filter (Select) and a * in the list"));
        if (g.status == Status::Untranslated || g.status == Status::Unknown || g.status == Status::Failed)
            rows.push_back(neoui::action(g.status == Status::Failed ? "TRANSLATE AGAIN" : "TRANSLATE NOW",
                                         [path]() { enqueue(path); ui.say("QUEUED"); },
                                         "build the native game library in the background"));
        if (g.status == Status::Outdated)
            rows.push_back(neoui::action("TRANSLATE NOW", [path]() { enqueue(path); ui.say("QUEUED"); },
                                         "this translation is from an older launcher version and has to be rebuilt"));
        if (g.status == Status::Native)
            rows.push_back(neoui::action("RETRANSLATE", [path]() {
                Game gg = game_copy(path);
                if (!gg.id.empty()) remove((game_cache(gg) + "/game.so").c_str());
                enqueue(path); ui.say("QUEUED");
            }, "rebuild the native game library"));
        if (g.status == Status::Queued)
            rows.push_back(neoui::action("REMOVE FROM QUEUE", [path]() {
                if (play_after_translation == path) play_after_translation.clear();
                g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), path), g_queue.end());
            }));
        if (path == g_job_path) rows.push_back(neoui::action("CANCEL TRANSLATION", []() { cancel_job(); ui.say("CANCELLED"); }));
#ifndef NGL_AOT_ONLY_68K
        rows.push_back(neoui::action("PLAY IN INTERPRETER", [path]() { play(path, true); }, "reference mode without translated code"));
#endif
        rows.push_back(neoui::header("INFO"));
        Row st = neoui::info("STATUS", status_text(g.status));
        st.value_col = status_col(g.status);
        rows.push_back(st);
        if (g.status == Status::Failed && !g.id.empty()) {
            std::string dir = game_cache(g);
            std::string log = dir + "/recomp.log";
            Row er = neoui::action("ERROR", [log]() {
                ui.say(SDL_SetClipboardText(log.c_str()) == 0 ? "LOG PATH COPIED" : "COULD NOT COPY LOG PATH");
            }, "A: copy log path. " + log);
            er.value = [message = upper(translation_error(dir))]() { return message; };
            er.value_col = neoui::COL_RED;
            rows.push_back(er);
        }
        rows.push_back(neoui::info("SYSTEM", g.sys == Sys::CD ? "NEO GEO CD" : g.sys == Sys::CPS ? "CAPCOM CPS (CPS2RECOMP)" : "AES/MVS CARTRIDGE"));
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

void games_page()
{
    ui.clear();
    ui.on_close = nullptr;
    ui.push("GAMES", []() {
        std::vector<Row> rows;
        std::vector<int> v = visible_games();
        std::lock_guard<std::mutex> lk(g_mx);
        if (g_cfg.rom_dirs.empty() && v.empty()) {
            rows.push_back(neoui::header("NO ROM FOLDERS YET"));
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
            std::string sys = std::string(g.favourite ? "* " : "") + (g.sys == Sys::CD ? "CD " : g.sys == Sys::CPS ? "CPS " : "MVS ");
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
        case neoui::K_PGUP: case neoui::K_PGDN: {   /* LB/RB, Page Up/Down: previous/next first letter */
            if (v.empty() || sel < 0) return true;
            char cur = letter(sel);
            int i = sel;
            if (key == neoui::K_PGDN) { while (i + 1 < (int)v.size() && letter(i) == cur) i++; }
            else {
                while (i > 0 && letter(i) == cur) i--;
                char prev = letter(i);
                while (i > 0 && letter(i - 1) == prev) i--;
                if (letter(i) == cur) i = 0;
            }
            pg.sel = i;
            return true;
        }
        case neoui::K_LT: case neoui::K_RT: {
            if (!g_home.lines.empty()) { grid_move(key == neoui::K_LT ? -3 : 3, 0); return true; }
            if (v.empty() || sel < 0) return true;
            int step = key == neoui::K_LT ? -pg.visible : pg.visible;
            int last = (int)v.size() - 1;
            pg.sel = std::clamp(sel + step, 0, last);
            pg.top = std::clamp(pg.top + step, 0, std::max(0, last + 1 - pg.visible));
            return true;
        }
        case neoui::K_SELECT: g_filter = (g_filter + 1) % F_COUNT; pg.sel = 0; pg.top = 0; g_home_scroll = 0; g_home_seen_sel = -2; return true;
        case neoui::K_Y: { std::string p = selected_path(); if (!p.empty()) game_options_page(p); return true; }
        case neoui::K_START: main_menu_page(); return true;
        case neoui::K_BACK: main_menu_page(); return true;
        default: return false;
        }
    }, "A:PLAY Y:OPTIONS SEL:FILTER LB/RB:LETTER LT/RT:PAGE", []() {
        std::vector<int> v = visible_games();
        return std::string(filter_names[g_filter]) + " " + std::to_string(v.size());
    });
}

std::string status_line()
{
    int total, native = 0;
    {
        std::lock_guard<std::mutex> lk(g_mx);
        total = 0;
        for (auto &g : g_games) if (!g.dup) total++, native += g.status == Status::Native;
    }
    std::string s = std::to_string(total) + " GAMES  " + std::to_string(native) + " READY";
    if (g_id_todo > 0) s += "  CHECKING " + std::to_string((int)g_id_todo);
    if (g_job) {
        s += "  TRANSLATING " + stem_of(g_job_path);
        if (!g_queue.empty()) s += " +" + std::to_string(g_queue.size());
    }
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
    const std::string k = g.sys == Sys::CPS ? "cps-" + g.set : lower(g.set.empty() ? stem_of(g.path) : g.set);
    for (auto &c : cover_names) if (k == c.game) return c.cover;
    return "";
}
std::string official_cover_file(const Game &g) { return ngl::config_dir() + "/covers/official/" + pic_key(g) + ".png"; }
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
            if (gm.dup) continue;
            const std::string name = cover_name_for(gm), file = official_cover_file(gm);
            if (name.empty() || exists(file) || exists(file + ".none") || !tried.insert(file).second) continue;
            std::string enc;
            for (unsigned char c : name) {
                if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') enc += (char)c;
                else { char b[4]; snprintf(b, sizeof b, "%%%02X", c); enc += b; }
            }
            jobs.push_back({ "https://raw.githubusercontent.com/libretro-thumbnails/MAME/master/Named_Boxarts/" + enc + ".png", file });
        }
    }
    if (jobs.empty()) { g_cover_busy = false; return; }
    mkdirs(ngl::config_dir() + "/covers/official");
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
    std::string k = g.sys == Sys::CPS ? "cps-" + g.set
                  : lower(g.set.empty() ? stem_of(g.path) : g.set) + (g.four_player == 1 ? "-4p" : "");
    for (auto &c : k) if (!isalnum((unsigned char)c) && c != '-') c = '_';
    return k;
}
std::string last_picture_file(const Game &g) { return cache_dir() + "/pictures/" + pic_key(g) + ".bmp"; }

void pictures_look_again() { for (auto &kv : g_pics) kv.second.checked = 0; }
void pictures_forget()
{
    for (auto &kv : g_pics) if (kv.second.tex) SDL_DestroyTexture(kv.second.tex);
    g_pics.clear();
}

const Pic *picture_for(const Game &g)
{
    const std::string key = pic_key(g);
    Pic &p = g_pics[key];
    Uint32 now = SDL_GetTicks();
    if (p.checked && now - p.checked < 5000) return p.tex ? &p : nullptr;
    if (g_pic_loads >= 2) { g_pic_more = true; return p.tex ? &p : nullptr; }
    std::vector<std::string> files;
    const std::string cover = ngl::config_dir() + "/covers/" + key;
    for (const char *x : { ".png", ".jpg", ".jpeg", ".bmp" }) files.push_back(cover + x);
    if (g_cfg.covers == 0) files.push_back(official_cover_file(g));
    const size_t covers = files.size();
    if (g.sys == Sys::CPS) {
        const std::string keep = ngl::config_dir() + "/cps/" + g.set;
        files.push_back(keep + "/picture.png");
        files.push_back(keep + "/saves/picture.png");
    } else files.push_back(last_picture_file(g));
    std::string file;
    long long mtime = -1;
    bool is_cover = false;
    for (size_t i = 0; i < files.size(); i++) {
        struct stat st;
        if (!stat(files[i].c_str(), &st)) { file = files[i]; mtime = (long long)st.st_mtime; is_cover = i < covers; break; }
    }
    p.checked = now ? now : 1;
    if (file == p.file && mtime == p.mtime) return p.tex ? &p : nullptr;
    if (p.tex) { SDL_DestroyTexture(p.tex); p.tex = nullptr; }
    p.file = file;
    p.mtime = mtime;
    if (file.empty() || !g_ren) return nullptr;
    g_pic_loads++;
    if (SDL_Surface *sf = arcade::picture_load(file.c_str())) {
        p.tex = SDL_CreateTextureFromSurface(g_ren, sf);
        p.w = sf->w; p.h = sf->h;
        p.shape = is_cover && sf->h > 0 ? (float)sf->w / sf->h : 4.0f / 3.0f;
        SDL_FreeSurface(sf);
        if (p.tex) SDL_SetTextureScaleMode(p.tex, SDL_ScaleModeLinear);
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
void draw_pic(ImDrawList *dl, const Game &g, ImVec2 a, ImVec2 b, float rounding, ImDrawFlags corners, bool usable, bool whole = false)
{
    const float bw = b.x - a.x, bh = std::max(1.0f, b.y - a.y);
    if (const Pic *p = picture_for(g)) {
        const float ia = p->shape, ta = bw / bh;
        const ImU32 tint = IM_COL32(255, 255, 255, usable ? 255 : 120);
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

const char *sys_name(const Game &g) { return g.sys == Sys::CPS ? "Capcom CPS" : g.sys == Sys::CD ? "Neo Geo CD" : "Neo Geo"; }
std::string status_words(const Game &g)
{
    switch (g.status) {
    case Status::Native: return "Ready to play";
    case Status::Translating: return "Getting ready...";
    case Status::Queued: return "Waiting to get ready";
    case Status::Untranslated: return "Not prepared yet";
    case Status::Failed: return "Could not be prepared";
    case Status::Outdated: return "Needs preparing again";
    default: return "Checking...";
    }
}
ImU32 status_colour(const Game &g)
{
    switch (g.status) {
    case Status::Native: return arcade::SUCCESS;
    case Status::Failed: return arcade::DANGER;
    case Status::Unknown: return arcade::THIRD;
    default: return arcade::WARN;
    }
}

/* a folder of games added from the home screen: the folder window of Windows, or a folder dropped on the launcher */
void add_games_folder(std::string d)
{
    for (auto &c : d) if (c == '\\') c = '/';
    while (d.size() > 3 && d.back() == '/') d.pop_back();
    if (d.empty()) return;
    bool known = std::find(g_cfg.rom_dirs.begin(), g_cfg.rom_dirs.end(), d) != g_cfg.rom_dirs.end();
    size_t before = 0, now = 0;
    { std::lock_guard<std::mutex> lk(g_mx); for (auto &g : g_games) before += !g.dup; }
    if (!known) g_cfg.rom_dirs.push_back(d);
    save_settings(); rescan(); refresh_meta(); start_id_worker();
    { std::lock_guard<std::mutex> lk(g_mx); for (auto &g : g_games) now += !g.dup; }
    ui.say((known ? "FOLDER LOOKED THROUGH AGAIN: " : "FOLDER ADDED: ") + d + "  (" + std::to_string(now > before ? now - before : 0) + " NEW GAMES)", 8000);
}
void add_games_dialog()
{
#ifdef _WIN32
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    void *owner = SDL_GetWindowWMInfo(g_win, &info) ? (void *)info.info.win.window : nullptr;
    std::string d;
    if (arcade::pick_folder_native(owner, d)) add_games_folder(d);
#else
    size_t depth = ui.pages.size();
    folder_browser(browser_start(), [depth](const std::string &d) { pop_to(depth); add_games_folder(d); });
#endif
}


void online_page()
{
    ui.push("ONLINE", []() {
        std::vector<Row> rows;
        rows.push_back(neoui::header("PLAY WITH A FRIEND OVER THE INTERNET"));
        rows.push_back(neoui::page_row("HOST A MATCH", []() { online_pick_host_page(); },
                                       "pick the game: it opens and shows a code to give your friend"));
        rows.push_back(neoui::page_row("JOIN A MATCH", []() { online_join(); }, "the code the host's game shows"));
        rows.push_back(neoui::header("MORE"));
        rows.push_back(neoui::page_row("OPTIONS", []() { online_options_page(); }, "input delay, the router, the match service"));
        return rows;
    });
}
int current_tab()
{
    if (ui.pages.size() <= 1) return 0;
    for (size_t i = 1; i < ui.pages.size(); i++) {   /* wherever it was opened from */
        const std::string &t = ui.pages[i].title;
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
}

/* the launcher's sign: a joystick and two buttons, drawn (the same picture as the program's icon) */
void draw_logo(ImDrawList *dl, ImVec2 a, float size)
{
    using namespace arcade;
    const float u = size / 36.0f;
    dl->AddRectFilled(a, ImVec2(a.x + size, a.y + size), CONTROL, 9 * u);
    dl->AddRect(a, ImVec2(a.x + size, a.y + size), ACCENT, 9 * u, 0, 1.5f * u);
    dl->AddRectFilled(ImVec2(a.x + 6 * u, a.y + 25 * u), ImVec2(a.x + 30 * u, a.y + 30 * u), ACCENT, 2.5f * u);   /* base */
    dl->AddLine(ImVec2(a.x + 13 * u, a.y + 25 * u), ImVec2(a.x + 13 * u, a.y + 13 * u), TEXT, 3 * u);              /* stick */
    dl->AddCircleFilled(ImVec2(a.x + 13 * u, a.y + 10.5f * u), 5 * u, DANGER, 20);                                  /* ball */
    dl->AddCircleFilled(ImVec2(a.x + 22 * u, a.y + 21 * u), 2.6f * u, WARN, 14);                                    /* buttons */
    dl->AddCircleFilled(ImVec2(a.x + 27.5f * u, a.y + 18 * u), 2.6f * u, SUCCESS, 14);
}

float draw_topbar(ImDrawList *dl, ImVec2 pos, float W, float s, std::function<void()> &after)
{
    using namespace arcade;
    ImFont *fr = regular(), *fb = semibold();
    const float h = 60 * s;
    dl->AddRectFilled(pos, ImVec2(pos.x + W, pos.y + h), BAR);
    dl->AddLine(ImVec2(pos.x, pos.y + h), ImVec2(pos.x + W, pos.y + h), LINE, 1.0f);
    float right = pos.x + W - 24 * s;
    {   /* dark or light */
        const char *label = light_theme() ? "Dark mode" : "Light mode";
        const float bw = text_w(fb, 14 * s, label) + 34 * s;
        if (button(dl, ImVec2(right - bw, pos.y + 13 * s), ImVec2(right, pos.y + h - 13 * s), label, SECONDARY, s))
            after = []() { g_cfg.theme = !g_cfg.theme; arcade::set_theme(g_cfg.theme != 0); save_settings(); };
        right -= bw + 16 * s;
    }
    float x = pos.x + 24 * s;
    draw_logo(dl, ImVec2(x, pos.y + 12 * s), 36 * s);
    size_t total = 0;
    { std::lock_guard<std::mutex> lk(g_mx); for (auto &g : g_games) total += !g.dup; }
    const std::string name = "Arcade Launcher", sub = std::to_string(total) + (total == 1 ? " game" : " games") + "  \xC2\xB7  " NGL_VERSION;
    text(dl, fb, 16 * s, x + 48 * s, pos.y + 11 * s, TEXT, name);
    text(dl, fr, 11.5f * s, x + 48 * s, pos.y + 33 * s, THIRD, sub);
    x += 48 * s + std::max(text_w(fb, 16 * s, name), text_w(fr, 11.5f * s, sub)) + 40 * s;
    static const char *tabs[] = { "Library", "Online", "Settings", "More" };
    const int cur = current_tab();
    for (int i = 0; i < 4; i++) {
        ImFont *f = i == cur ? fb : fr;
        float w = text_w(f, 15 * s, tabs[i]);
        ImVec2 a(x - 12 * s, pos.y), b(x + w + 12 * s, pos.y + h);
        bool hot = over(a, b);
        text(dl, f, 15 * s, x, pos.y + (h - text_h(f, 15 * s)) / 2, i == cur || hot ? TEXT : SECOND, tabs[i]);
        if (i == cur) grad_rect(dl, ImVec2(x - 2 * s, pos.y + h - 3.5f * s), ImVec2(x + w + 2 * s, pos.y + h), HOT1, HOT2, 2 * s);
        if (hot && ImGui::GetIO().MouseClicked[0]) after = [i]() { open_tab(i); };
        x += w + 30 * s;
    }
    if (!update_version.empty()) {
        std::string t = "Update " + update_version + " is there (More > Updates)";
        float w = text_w(fr, 12.5f * s, t);
        if (x + w + 8 * s < right) text(dl, fr, 12.5f * s, right - w, pos.y + (h - text_h(fr, 12.5f * s)) / 2, ACCENT, t);
    }
    return h;
}

void draw_home(ImDrawList *dl, ImVec2 pos, ImVec2 size, float s, Uint32 *redraw_in_ms, std::function<void()> &after)
{
    using namespace arcade;
    ImGuiIO &io = ImGui::GetIO();
    ImFont *fr = regular(), *fb = semibold();
    Page &pg = ui.pages.front();
    std::vector<Game> gs;
    size_t all = 0;
    {
        std::vector<int> v = visible_games();
        std::lock_guard<std::mutex> lk(g_mx);
        for (int i : v) gs.push_back(g_games[(size_t)i]);
        for (auto &g : g_games) all += !g.dup;
    }
    const int n = (int)gs.size();
    if (pg.sel >= n) pg.sel = n - 1;
    if (pg.sel < 0 && n) pg.sel = 0;
    const float W = size.x, H = size.y, pad = 24 * s;
    float y = pos.y + 16 * s;

    /* the filters, and "Add games" */
    static const char *names[F_COUNT] = { "All games", "Favourites", "Recently played", "Neo Geo", "Capcom CPS", "Neo Geo CD",
                                          "Neo Geo cartridges", "Ready to play", "Not prepared" };
    static const int order[] = { F_ALL, F_NEOGEO, F_CPS, F_FAVOURITES, F_RECENT };   /* (Tab goes through the rest too) */
    const float pill_h = 34 * s, add_w = 138 * s, dir_w = 150 * s;
    float px = pos.x + pad;
    const float pills_end = pos.x + W - pad - add_w - dir_w - 20 * s;
    if (std::find(std::begin(order), std::end(order), g_filter) == std::end(order)) {   /* one of the rest is on: it is shown */
        float w = 0;
        pill(dl, ImVec2(px, y), pill_h, names[g_filter], true, s, &w);
        px += w + 8 * s;
    }
    for (int f : order) {
        float w = text_w(f == g_filter ? fb : fr, 13.5f * s, names[f]) + 26 * s;
        if (px + w > pills_end) break;
        if (pill(dl, ImVec2(px, y), pill_h, names[f], f == g_filter, s, &w))
            after = [f]() { g_filter = f; Page &p = ui.pages.front(); p.sel = 0; p.top = 0; g_home_scroll = 0; g_home_seen_sel = -2; };
        px += w + 8 * s;
    }
    if (button(dl, ImVec2(pos.x + W - pad - add_w, y), ImVec2(pos.x + W - pad, y + pill_h), "+  Add games", PRIMARY, s))
        after = []() { add_games_dialog(); };
    if (W > 900 * s && button(dl, ImVec2(pos.x + W - pad - add_w - dir_w - 8 * s, y), ImVec2(pos.x + W - pad - add_w - 8 * s, y + pill_h), "Games folder", GHOST, s))
        after = []() { SDL_OpenURL(("file:///" + games_folder()).c_str()); };
    y += pill_h + 18 * s;
    const float foot = 40 * s, bottom = pos.y + H - foot;

    /* the line at the foot: a message, or the keys; the status at the right */
    {
        std::string note, status = nice(upper(status_line()));
        float sw = text_w(fr, 12.5f * s, status), fy = pos.y + H - 28 * s;
        text(dl, fr, 12.5f * s, pos.x + W - pad - sw, fy, THIRD, status);
        if (ui.note(&note)) text(dl, fb, 13.5f * s, pos.x + pad, fy - 1 * s, ACCENT, fit_end(fb, 13.5f * s, nice(upper(note)), W - 2 * pad - sw - 20 * s));
        else text(dl, fr, 12.5f * s, pos.x + pad, fy, THIRD,
                  fit_end(fr, 12.5f * s, "Click a game, then Play (or double-click it).   New games: paste their .zip files into the \"games\" folder beside the launcher.", W - 2 * pad - sw - 20 * s));
    }

    if (!all) {   /* nothing added yet */
        const float cw = std::min(W - 2 * pad, 640 * s), ch = 270 * s;
        ImVec2 a(pos.x + (W - cw) / 2, y + std::max(0.0f, (bottom - y - ch) / 2)), b(a.x + cw, a.y + ch);
        glow(dl, a, b, ACCENT_SOFT, 16 * s, 14 * s);
        dl->AddRectFilled(a, b, SURFACE, 16 * s);
        dl->AddRect(a, b, ROW_LINE, 16 * s, 0, 1.0f);
        float ix = a.x + 26 * s, iy = a.y + 24 * s;
        text(dl, fb, 12.5f * s, ix, iy, ACCENT, "FIND YOUR GAMES");
        iy += 26 * s;
        text(dl, fb, 22 * s, ix, iy, TEXT, fit_end(fb, 22 * s, "Add the folder your games are in", cw - 52 * s));
        iy += 40 * s;
        const std::string body = "Neo Geo games (.zip or .neo sets, CD images) and Capcom CPS games show here in one list. "
                                 "Add as many folders as you like, on any drive. Your game files stay where they are and nothing leaves this computer.";
        dl->AddText(fr, 14.5f * s, ImVec2(ix, iy), SECOND, body.c_str(), body.c_str() + body.size(), cw - 52 * s);
        iy = b.y - 70 * s;
        if (button(dl, ImVec2(ix, iy), ImVec2(ix + 170 * s, iy + 44 * s), "Choose folder...", PRIMARY, s)) after = []() { add_games_dialog(); };
        if (button(dl, ImVec2(ix + 182 * s, iy), ImVec2(ix + 400 * s, iy + 44 * s), "Open the games folder", SECONDARY, s))
            after = []() { SDL_OpenURL(("file:///" + games_folder()).c_str()); };
        text(dl, fr, 12.5f * s, ix, iy - 26 * s, THIRD, fit_end(fr, 12.5f * s, "Easiest: paste your game .zip files into the \"games\" folder beside the launcher. They show up here by themselves.", cw - 52 * s));
        return;
    }
    if (!n) {
        const std::string t = g_filter == F_FAVOURITES ? "No favourites yet. Mark one in a game's options."
                            : g_filter == F_RECENT ? "No game played yet." : "No games for this filter.";
        text(dl, fr, 16 * s, pos.x + (W - text_w(fr, 16 * s, t)) / 2, y + 80 * s, SECOND, t);
        g_home.lines.clear();
        return;
    }

    /* where every tile goes: a heading for each system when more than one is shown, then lines of tiles */
    const bool beside = W >= 860 * s;
    const float pane_w = beside ? std::min(380 * s, W * 0.34f) : 0;
    const float gx = pos.x + pad, gw = W - 2 * pad - (beside ? pane_w + 20 * s : 0), gap = 14 * s;
    /* covers: tall tiles as a shelf of flyers; last screens: wide tiles of the 4:3 picture */
    const bool tall = g_cfg.covers == 0;
    const int cols = std::max(1, (int)((gw + gap) / ((tall ? 172 : 220) * s + gap)));
    const float tw = std::floor((gw - gap * (cols - 1)) / cols), pic_h = std::floor(tw * (tall ? 1.36f : 0.75f)), th = pic_h + 58 * s, head_h = 40 * s;
    auto rank = [](const Game &g) { return g.sys == Sys::CPS ? 2 : g.sys == Sys::CD ? 1 : 0; };
    bool sections = false;
    if (g_filter != F_RECENT) for (int i = 1; i < n; i++) if (rank(gs[(size_t)i]) != rank(gs[0])) { sections = true; break; }
    struct Head { float y; std::string label; };
    std::vector<Head> heads;
    std::vector<ImVec2> cell((size_t)n);
    g_home.lines.clear();
    float cy = 0;
    int col = 0;
    for (int i = 0; i < n; i++) {
        const bool new_section = sections && (i == 0 || rank(gs[(size_t)i]) != rank(gs[(size_t)i - 1]));
        if (new_section) {
            if (i) cy += th + gap + 4 * s;
            int count = 0;
            for (int j = i; j < n && rank(gs[(size_t)j]) == rank(gs[(size_t)i]); j++) count++;
            heads.push_back({ cy, std::string(sys_name(gs[(size_t)i])) + "  \xC2\xB7  " + std::to_string(count) });
            cy += head_h;
            col = 0;
            g_home.lines.emplace_back();
        } else if (i == 0) g_home.lines.emplace_back();
        else if (col == cols) { col = 0; cy += th + gap; g_home.lines.emplace_back(); }
        cell[(size_t)i] = ImVec2(col * (tw + gap), cy);
        g_home.lines.back().push_back(i);
        col++;
    }
    const float content_h = cy + th, area_h = bottom - y;
    if (pg.sel != g_home_seen_sel) {   /* a new choice: keep it in view */
        g_home_seen_sel = pg.sel;
        float top = cell[(size_t)pg.sel].y - (sections ? head_h : 4 * s), bot = cell[(size_t)pg.sel].y + th + 8 * s;
        if (top < g_home_scroll) g_home_scroll = top;
        if (bot > g_home_scroll + area_h) g_home_scroll = bot - area_h;
    }
    const ImVec2 ga(gx - 6 * s, y), gb(gx + gw + 6 * s, bottom);
    if (over(ga, gb) && io.MouseWheel != 0) g_home_scroll -= io.MouseWheel * th * 0.6f;
    g_home_scroll = std::clamp(g_home_scroll, 0.0f, std::max(0.0f, content_h - area_h + 8 * s));

    dl->PushClipRect(ga, gb, true);
    for (auto &hd : heads) {
        float hy = y + hd.y - g_home_scroll;
        if (hy + head_h < y || hy > bottom) continue;
        grad_rect(dl, ImVec2(gx, hy + 11 * s), ImVec2(gx + 4 * s, hy + 27 * s), HOT1, HOT2, 2 * s, 0, true);
        text(dl, fb, 15 * s, gx + 12 * s, hy + 9 * s, TEXT, hd.label);
    }
    for (int i = 0; i < n; i++) {
        const Game &g = gs[(size_t)i];
        ImVec2 a(gx + cell[(size_t)i].x, y + cell[(size_t)i].y - g_home_scroll), b(a.x + tw, a.y + th);
        if (b.y < y || a.y > bottom) continue;
        const bool hot = over(a, b) && over(ga, gb), sel = i == pg.sel, usable = g.status == Status::Native;
        const float r = 14 * s;
        if (sel) glow(dl, a, b, ACCENT_SOFT, r, 10 * s);
        dl->AddRectFilled(a, b, hot || sel ? SURFACE_HI : SURFACE, r);
        draw_pic(dl, g, a, ImVec2(b.x, a.y + pic_h), r, ImDrawFlags_RoundCornersTop, usable);
        {   /* the system, at the head of the picture */
            const char *tag = g.sys == Sys::CPS ? "CPS" : g.sys == Sys::CD ? "NEO GEO CD" : "NEO GEO";
            float tgw = text_w(fb, 10.5f * s, tag) + 16 * s;
            ImVec2 ta(a.x + 8 * s, a.y + 8 * s), tb(a.x + 8 * s + tgw, a.y + 28 * s);
            dl->AddRectFilled(ta, tb, IM_COL32(8, 6, 20, 190), 10 * s);
            text(dl, fb, 10.5f * s, ta.x + 8 * s, ta.y + (20 * s - text_h(fb, 10.5f * s)) / 2, g.sys == Sys::CPS ? IM_COL32(255, 200, 87, 255) : IM_COL32(120, 232, 236, 255), tag);
        }
        if (g.favourite) {
            ImVec2 c(b.x - 20 * s, a.y + 20 * s);
            dl->AddCircleFilled(c, 12 * s, IM_COL32(8, 6, 20, 190), 20);
            star(dl, c, 7.5f * s, IM_COL32(255, 200, 87, 255));
        }
        bool play_hot = false;
        if (hot || sel) {   /* Play, on the picture: one click */
            ImVec2 c(b.x - 28 * s, a.y + pic_h - 28 * s);
            const float pr = 19 * s;
            play_hot = hot && (io.MousePos.x - c.x) * (io.MousePos.x - c.x) + (io.MousePos.y - c.y) * (io.MousePos.y - c.y) <= (pr + 3 * s) * (pr + 3 * s);
            dl->AddCircleFilled(ImVec2(c.x, c.y + 2 * s), pr + 3 * s, IM_COL32(0, 0, 0, 90), 28);
            grad_rect(dl, ImVec2(c.x - pr, c.y - pr), ImVec2(c.x + pr, c.y + pr), play_hot ? IM_COL32(255, 128, 112, 255) : HOT1, play_hot ? IM_COL32(255, 200, 110, 255) : HOT2, pr);
            dl->AddTriangleFilled(ImVec2(c.x - 5.5f * s, c.y - 8 * s), ImVec2(c.x - 5.5f * s, c.y + 8 * s), ImVec2(c.x + 8.5f * s, c.y), ON_ACCENT);
        }
        text(dl, fb, 14.5f * s, a.x + 12 * s, a.y + pic_h + 9 * s, usable ? TEXT : SECOND, fit_end(fb, 14.5f * s, g.title, tw - 24 * s));
        dl->AddCircleFilled(ImVec2(a.x + 16 * s, a.y + pic_h + 41 * s), 3.5f * s, status_colour(g), 12);
        {
            const float yw = g.year.empty() ? 0 : text_w(fr, 12 * s, g.year) + 8 * s;
            text(dl, fr, 12 * s, a.x + 26 * s, a.y + pic_h + 33 * s, SECOND, fit_end(fr, 12 * s, status_words(g), tw - 38 * s - yw));
            if (!g.year.empty()) text(dl, fr, 12 * s, b.x - 12 * s - yw + 8 * s, a.y + pic_h + 33 * s, THIRD, g.year);
        }
        dl->AddRect(a, b, sel ? ACCENT : hot ? CONTROL_ACTIVE : ROW_LINE, r, 0, sel ? 2.5f * s : 1.0f);
        if (play_hot && io.MouseClicked[0]) {
            const std::string key = g.key();
            after = [key, i]() { ui.pages.front().sel = i; play(key, false); };
        } else
        if (hot && io.MouseClicked[0]) {
            const std::string key = g.key();
            if (sel || io.MouseDoubleClicked[0]) after = [key]() { play(key, false); };
            else after = [i]() { ui.pages.front().sel = i; };
        }
    }
    dl->PopClipRect();
    if (content_h > area_h) {   /* how far down the list is */
        float bar_h = std::max(30 * s, area_h * area_h / content_h), by = y + (area_h - bar_h) * g_home_scroll / std::max(1.0f, content_h - area_h + 8 * s);
        dl->AddRectFilled(ImVec2(gx + gw + 8 * s, by), ImVec2(gx + gw + 12 * s, by + bar_h), CONTROL_ACTIVE, 2 * s);
    }

    /* the chosen game, beside the tiles */
    if (beside && pg.sel >= 0 && pg.sel < n) {
        const Game &g = gs[(size_t)pg.sel];
        const std::string key = g.key();
        ImVec2 a(gx + gw + 20 * s, y), b(a.x + pane_w, bottom - 6 * s);
        dl->AddRectFilled(a, b, SURFACE, 16 * s);
        dl->AddRect(a, b, ROW_LINE, 16 * s, 0, 1.0f);
        dl->PushClipRect(a, b, true);
        const float ix = a.x + 18 * s, iw = pane_w - 36 * s;
        float iy = a.y + 18 * s;
        float shape = pic_shape(g);
        if (shape <= 0) shape = 4.0f / 3.0f;
        const float big_h = std::min(iw / std::min(shape, 4.0f / 3.0f), (b.y - a.y) * 0.40f), big_w = std::min(iw, big_h * shape), bx = ix + (iw - big_w) / 2;
        draw_pic(dl, g, ImVec2(bx, iy), ImVec2(bx + big_w, iy + big_h), 10 * s, 0, true, true);   /* the whole picture */
        if (g.favourite) {
            ImVec2 c(bx + big_w - 20 * s, iy + 20 * s);
            dl->AddCircleFilled(c, 12 * s, IM_COL32(8, 6, 20, 190), 20);
            star(dl, c, 7.5f * s, IM_COL32(255, 200, 87, 255));
        }
        iy += big_h + 14 * s;
        {   /* the name, on up to two lines */
            float one = text_h(fb, 21 * s);
            float full = fb->CalcTextSizeA(21 * s, FLT_MAX, iw, g.title.c_str(), g.title.c_str() + g.title.size()).y;
            float nh = std::min(full, one * 2);
            dl->PushClipRect(ImVec2(ix, iy), ImVec2(ix + iw, iy + nh), true);
            dl->AddText(fb, 21 * s, ImVec2(ix, iy), TEXT, g.title.c_str(), g.title.c_str() + g.title.size(), iw);
            dl->PopClipRect();
            iy += nh + 4 * s;
        }
        std::string meta = sys_name(g);
        if (!g.year.empty()) meta += "  \xC2\xB7  " + g.year;
        if (!g.maker.empty()) meta += "  \xC2\xB7  " + g.maker;
        text(dl, fr, 13 * s, ix, iy, SECOND, fit_end(fr, 13 * s, meta, iw));
        iy += 26 * s;
        dl->AddCircleFilled(ImVec2(ix + 5 * s, iy + 9 * s), 4.5f * s, status_colour(g), 14);
        text(dl, fr, 13.5f * s, ix + 16 * s, iy, SECOND, fit_end(fr, 13.5f * s, status_words(g), iw - 16 * s));
        iy += 30 * s;
        if (button(dl, ImVec2(ix, iy), ImVec2(ix + iw, iy + 48 * s), g.status == Status::Native ? "Play" : "Get ready and play", PRIMARY, s))
            after = [key]() { play(key, false); };
        iy += 58 * s;
        const float half = (iw - 10 * s) / 2;
        const bool can_host = g.status == Status::Native && g.sys != Sys::CD;
        if (button(dl, ImVec2(ix, iy), ImVec2(ix + half, iy + 38 * s), "Host online", SECONDARY, s, can_host))
            after = [key]() { online_host(key); };
        if (button(dl, ImVec2(ix + half + 10 * s, iy), ImVec2(ix + iw, iy + 38 * s), "Join a match", SECONDARY, s))
            after = []() { online_join(); };
        iy += 46 * s;
        if (button(dl, ImVec2(ix, iy), ImVec2(ix + iw, iy + 36 * s), "Game options", GHOST, s))
            after = [key]() { game_options_page(key); };
        iy += 48 * s;
        dl->AddLine(ImVec2(ix, iy), ImVec2(ix + iw, iy), LINE, 1.0f);
        iy += 12 * s;
        text(dl, fb, 11.5f * s, ix, iy, THIRD, "WHERE IT IS");
        iy += 18 * s;
        text(dl, fr, 12.5f * s, ix, iy, SECOND, fit_start(fr, 12.5f * s, g.path, iw));
        iy += 26 * s;
        if (g.play_seconds > 0) {
            text(dl, fb, 11.5f * s, ix, iy, THIRD, "PLAYED");
            iy += 18 * s;
            long long m = g.play_seconds / 60;
            text(dl, fr, 12.5f * s, ix, iy, SECOND, m >= 60 ? std::to_string(m / 60) + " h " + std::to_string(m % 60) + " min" : std::to_string(std::max(1LL, m)) + " min");
        }
        dl->PopClipRect();
    }
    if (g_pic_more && redraw_in_ms) *redraw_in_ms = std::min(*redraw_in_ms, (Uint32)30);
}

void draw_ui(Uint32 *redraw_in_ms)
{
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const float s = arcade::scale(vp->Size, g_cfg.text_size);
    dl->AddRectFilled(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y), arcade::BG);
    arcade::grad_rect(dl, vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + std::min(vp->Size.y, 360 * s)), arcade::BG_TOP, arcade::BG, 0, 0, true);
    g_pic_loads = 0;
    g_pic_more = false;
    std::function<void()> after;   /* what a click does: run when the drawing is done */
    const float bar = draw_topbar(dl, vp->Pos, vp->Size.x, s, after);
    const ImVec2 pos(vp->Pos.x, vp->Pos.y + bar), size(vp->Size.x, vp->Size.y - bar);
    if (ui.pages.size() == 1 && ui.pages.front().title == "GAMES" && !ui.capturing()) draw_home(dl, pos, size, s, redraw_in_ms, after);
    else {
        neoui::Style st;
        st.status = status_line();
        st.help = "Enter: OK    Esc: back    Left and Right: change    Mouse: click, right button goes back";
        ui.draw_modern(dl, pos, size, st, s, redraw_in_ms);
    }
    if (after && !update_installing) after();
}

void play(const std::string &path, bool interpreter, const std::vector<std::string> &extra)
{
    Game g = game_copy(path);
    if (g.path.empty()) return;
#ifdef NGL_AOT_ONLY_68K
    if (g.sys == Sys::CPS) play_after_translation.clear();
    else {
    if (play_after_translation == path) {
        play_after_translation.clear();
        ui.say("AUTO PLAY CANCELLED");
        return;
    }
    play_after_translation.clear();
    if (g.id.empty()) { ui.say("WAIT FOR THE GAME CHECK TO FINISH"); return; }
    std::string dir = game_cache(g);
    if (path == g_job_path || lock_active(dir) || !exists(dir + "/game.so") ||
        exists(dir + "/game.so.load_error") || lib_generation(dir) != NGL_LIB_GENERATION) {
        if (path != g_job_path && !lock_active(dir)) {
            g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), path), g_queue.end());
            g_queue.push_front(path);
        }
        play_after_translation = path;
        ui.say("WILL PLAY AFTER TRANSLATION. PRESS PLAY AGAIN TO CANCEL");
        return;
    }
    }
#endif
    /* Release the display before starting the child. Keep the library visible for the focus handoff. */
    bool released = (SDL_GetWindowFlags(g_win) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN;
    if (released) {
        if (const char *message = set_window_fullscreen(g_win, false, false)) { ui.say(message); return; }
    }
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
    {   /* the "games" folder beside the launcher is always looked through (made when it is not there): the place to
           paste game files into. A "roms" folder beside the launcher counts too. */
        mkdirs(games_folder());
        if (!exists(games_folder() + "/PUT YOUR GAMES HERE.txt"))
            if (FILE *f = fopen((games_folder() + "/PUT YOUR GAMES HERE.txt").c_str(), "wb")) {
                fputs("Arcade Launcher looks in this folder every time it starts, and while it is open.\r\n\r\n"
                      "Paste your game files here, as they are (do not unpack them):\r\n"
                      "  - Neo Geo games: the game's .zip (for example kof97.zip) and the Neo Geo system file neogeo.zip\r\n"
                      "  - Neo Geo CD games: the game's folder or disc image\r\n\r\n"
                      "The games show up in the launcher's Library by themselves.\r\n"
                      "You can also keep games anywhere else: press \"+ Add games\" in the launcher and choose the folder.\r\n", f);
                fclose(f);
            }
        for (const std::string beside : { games_folder(), std::string(plat_exe_dir()) + "/roms" })
            if (exists(beside) && std::find(g_cfg.rom_dirs.begin(), g_cfg.rom_dirs.end(), beside) == g_cfg.rom_dirs.end())
                g_cfg.rom_dirs.insert(g_cfg.rom_dirs.begin(), beside);
    }
    load_idcache();
    rescan(); refresh_meta();
    start_id_worker();

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    int win_w = 1280, win_h = 800;
    if (const char *sz = getenv("NGL_GUI_SIZE")) sscanf(sz, "%dx%d", &win_w, &win_h);   /* test: window size */
    SDL_Window *win = SDL_CreateWindow("Arcade Launcher", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, win_w, win_h,
                                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI |
                                       (g_cfg.fullscreen && !g_cfg.exclusive_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return 1; }
    g_win = win;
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
        if (!found.empty()) { refresh_status(); online_host_page(found); }
    }
    if (const char *t = getenv("ARCADERECOMP_NET_FORWARD")) g_net_forward = strcmp(t, "off") != 0;   /* test: the router not asked */
    if (getenv("NGL_GUI_TEST_ONLINE_JOIN")) { refresh_status(); online_join(); }   /* test: open Join a match */
    if (const char *t = getenv("NGL_GUI_TEST_ONLINE_HOST_NOW")) {              /* test: host a game with the service */
        std::string found;
        { std::lock_guard<std::mutex> lk(g_mx); for (auto &g : g_games) if (!g.dup && g.path.find(t) != std::string::npos) { found = g.key(); break; } }
        if (!found.empty()) { refresh_status(); online_host(found); }
    }
    std::string keys_later = getenv("NGL_GUI_KEYS_LATER") ? getenv("NGL_GUI_KEYS_LATER") : "";   /* test: "MS:keys;MS:keys" */
    if (const char *keys = getenv("NGL_GUI_KEYS"))   /* test: menu input (neoui::Key codes as letters a=1...); queued events:
                                                        #<scancode>, key press; !<button>, gamepad button press */
        for (const char *c = keys; *c; c++) {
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
    const char *shot = getenv("NGL_GUI_SHOT");
    std::string shot_path = shot ? shot : "";
    int shot_after = 2000;
    Uint32 shot_t0 = SDL_GetTicks();
    if (shot && strchr(shot, '@')) { shot_after = atoi(strchr(shot, '@') + 1); shot_path.resize(shot_path.find('@')); }
    bool redraw = true;
    Uint32 drawn_at = shot_t0 - 16, redraw_in_ms = 1000, drawn_revision = 0;
    while (!done) {
        SDL_Event e;
        {   /* ArcadeRecomp: the launcher works with the mouse too, so the pointer stays */
            static int shown = -1;
            if (shown != SDL_ENABLE) { SDL_ShowCursor(SDL_ENABLE); shown = SDL_ENABLE; }
        }
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT && !update_installing) done = true;
            else if (e.type == SDL_RENDER_DEVICE_RESET) {
                ImGui_ImplSDLRenderer2_DestroyDeviceObjects();
                pictures_forget();
                redraw = true;
            } else if (e.type == SDL_WINDOWEVENT || e.type == SDL_RENDER_TARGETS_RESET) {
                redraw = true;
            } else if (e.type == SDL_CONTROLLERDEVICEADDED) {
                if (SDL_GameController *c = SDL_GameControllerOpen(e.cdevice.which)) {
                    g_pads.push_back(c);
                    redraw = true;
                }
            } else if (e.type == SDL_CONTROLLERDEVICEREMOVED) {
                SDL_GameController *c = SDL_GameControllerFromInstanceID(e.cdevice.which);
                if (c) {
                    g_pads.erase(std::remove(g_pads.begin(), g_pads.end(), c), g_pads.end());
                    SDL_GameControllerClose(c);
                    redraw = true;
                }
            } else if (!g_game && !update_installing && (e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEBUTTONDOWN ||
                                                         e.type == SDL_MOUSEBUTTONUP || e.type == SDL_MOUSEWHEEL)) {
                static const bool no_mouse = getenv("NGL_GUI_NO_MOUSE") != nullptr;   /* test: pictures taken while the PC is in use */
                if (no_mouse) continue;
                ImGui_ImplSDL2_ProcessEvent(&e);   /* the mouse: tiles, tabs, buttons and rows (arcade_look.h) */
                redraw = true;
            } else if (e.type == SDL_DROPFILE) {   /* a folder (or a game file: its folder) dropped on the launcher */
                std::string d = e.drop.file ? e.drop.file : "";
                SDL_free(e.drop.file);
                for (auto &c : d) if (c == '\\') c = '/';
                struct stat st;
                if (!d.empty() && !stat(d.c_str(), &st) && !S_ISDIR(st.st_mode) && d.rfind('/') != std::string::npos) d.resize(d.rfind('/'));
                if (!g_game && !update_installing && !d.empty()) { add_games_folder(d); redraw = true; }
            } else if (!g_game && !update_installing) {
                if (online_code_key(e)) redraw = true;   /* Join a match: the code typed */
                else ui.key_event(&e);
            }
        }
        if (poll_update()) redraw = true;
        if (online_poll()) redraw = true;
        if (g_quit) done = true;
        if (done) break;
        if (g_game) {                             /* a game is running: wait for it */
            int code = 0;
            if (plat_poll(g_game, &code)) {
                plat_free(g_game);
                g_game = nullptr;
                if (code == 10) { g_quit = true; continue; }   /* QUIT LAUNCHER in the game (main.c) */
                Uint32 window_flags = SDL_GetWindowFlags(win);
                load_settings();                  /* the in-game menu may have changed them */
                refresh_meta();                   /* play time, last start */
                pictures_look_again();            /* the game's last screen is its picture now */
                ui.ignore_held();                 /* buttons still held from the game must not act */
                if (window_flags & SDL_WINDOW_HIDDEN) SDL_ShowWindow(win);
                if (SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED) SDL_RestoreWindow(win);
                if (window_flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED))
                    SDL_RaiseWindow(win);
                apply_library_fullscreen();
                if (code == 2 || code == 3) ui.say("GAME STOPPED. CHECK THE TRANSLATION");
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
#endif
                poll_jobs();
                SDL_Delay(50);
                continue;
            }
        }
        Uint32 now = SDL_GetTicks();
        if (!keys_later.empty() && now - shot_t0 >= (Uint32)atol(keys_later.c_str())) {   /* test: NGL_GUI_KEYS_LATER */
            size_t colon = keys_later.find(':'), end = std::min(keys_later.find(';'), keys_later.size());
            if (colon < end) for (size_t i = colon + 1; i < end; i++) if (keys_later[i] >= 'a' && keys_later[i] <= 'k') ui.input(keys_later[i] - 'a' + 1);
            keys_later.erase(0, std::min(end + 1, keys_later.size()));
            redraw = true;
        }
        if (test_add_dir && now - shot_t0 >= test_add_at) {   /* test: NGL_GUI_TEST_ADD_DIR=folder@ms */
            std::string d = test_add_dir;
            d = d.substr(0, d.rfind('@'));
            test_add_dir = nullptr;
            if (std::find(g_cfg.rom_dirs.begin(), g_cfg.rom_dirs.end(), d) == g_cfg.rom_dirs.end()) g_cfg.rom_dirs.push_back(d);
            save_settings(); rescan(); refresh_meta(); start_id_worker();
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
                for (auto &d : g_cfg.rom_dirs) {
                    struct stat st;
                    long long m = stat(d.c_str(), &st) ? -1 : (long long)st.st_mtime;
                    auto it = seen.find(d);
                    if (it == seen.end() || it->second != m) { changed |= !first; seen[d] = m; }
                }
                first = false;
                if (changed && !g_game) { rescan(); refresh_meta(); start_id_worker(); }
            }
            start_cover_worker();   /* covers the listed games still lack (does nothing when there are none to fetch) */
            if (g_cover_new.exchange(false)) { pictures_look_again(); redraw = true; }
            refresh_status();
            if (!play_after_translation.empty()) {
                Game pending = game_copy(play_after_translation);
                if (pending.status != Status::Queued && pending.status != Status::Translating) {
                    play_after_translation.clear();
                    if (pending.status == Status::Native) play(pending.key(), false);
                    else ui.say("CANNOT START GAME. CHECK GAME OPTIONS");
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

        if (!update_installing) ui.poll(g_pads);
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

        drawn_at = now;
        redraw_in_ms = 1000;
        drawn_revision = ui.revision();
        redraw = false;
        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        draw_ui(&redraw_in_ms);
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
        Uint32 spent = SDL_GetTicks() - now;
        if (spent < 8) SDL_Delay(8 - spent);
    }

    if (update_job) plat_free(update_job);
    /* a running translation keeps going in its own session; its helper process removes the lock file */
    if (g_id_dirty) { std::lock_guard<std::mutex> lk(g_mx); save_idcache(); }
    pictures_forget();
    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
