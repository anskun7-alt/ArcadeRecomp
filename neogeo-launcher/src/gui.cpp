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
 * Nothing here touches game data beyond reading file names and ZIP directories. */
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
#include "controls_ui.h"
#include "datfile.h"

#include <algorithm>
#include <cstdarg>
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
enum class Sys { CD, AES };
enum class Status { Unknown, Untranslated, Queued, Translating, Native, Failed, Outdated };   /* Outdated: library of an older translator generation */

struct Game {
    std::string path, title, set, year, maker;
    Sys sys = Sys::CD;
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
void launch(const Game &g, bool interpreter)
{
    std::vector<std::string> args = { g_exe, g.path, "--scale", std::to_string(g_cfg.scale) };
    if (g_cfg.fullscreen) args.push_back("--fullscreen");
#ifdef NGL_AOT_ONLY_68K
    args.push_back("--no-auto-recomp");  // the library owns the queue
#else
    if (interpreter) args.push_back("--interpreter");
#endif
    if (const char *board = g.board_arg()) args.push_back(board);
    std::vector<const char *> av;
    for (auto &a : args) av.push_back(a.c_str());
    av.push_back(nullptr);
#ifdef _WIN32
    SDL_SysWMinfo wm;
    SDL_VERSION(&wm.version);
    if (g_win && SDL_GetWindowWMInfo(g_win, &wm)) plat_note_library_window(wm.info.win.window);
    g_library_hidden = false;
#endif
    g_game = plat_spawn(av.data(), nullptr, PLAT_GAME_WINDOW);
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

enum Filter { F_ALL, F_FAVOURITES, F_RECENT, F_CD, F_AES, F_NATIVE, F_NOT_NATIVE, F_COUNT };
int g_filter = F_ALL;
const char *filter_names[] = { "ALL GAMES", "FAVOURITES", "RECENTLY PLAYED", "NEO GEO CD", "AES/MVS", "NATIVE",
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

void play(const std::string &path, bool interpreter);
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
        rows.push_back(neoui::header("ROM FOLDERS"));
        for (size_t i = 0; i < g_cfg.rom_dirs.size(); i++) {
            std::string d = g_cfg.rom_dirs[i];
            Row r = neoui::page_row(upper(d.substr(d.rfind('/') + 1)), [d]() {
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
        rows.push_back(neoui::choice("START FULLSCREEN", { "OFF", "ON" }, []() { return g_cfg.fullscreen ? 1 : 0; },
                                     [](int v) {
                                         g_cfg.fullscreen = v != 0; save_settings();
                                         apply_library_fullscreen();
                                     }, "library and games; also in the in-game menu"));
        rows.push_back(neoui::choice("FULLSCREEN MODE", { "BORDERLESS", "EXCLUSIVE" },
                                     []() { return g_cfg.exclusive_fullscreen ? 1 : 0; },
                                     [](int v) {
                                         g_cfg.exclusive_fullscreen = v != 0;
                                         save_settings();
                                         if (g_cfg.fullscreen) apply_library_fullscreen();
                                     }, "shared by the library and games"));
        rows.push_back(neoui::page_row("CONTROLS", []() {
            controls::open(ui, g_cfg.input, []() { save_settings(); }, library_pad_name);
        }, "keyboard and gamepad bindings"));
        rows.push_back(neoui::choice("TEXT SIZE", { "SMALL", "MEDIUM", "LARGE" }, []() { return g_cfg.text_size; },
                                     [](int v) { g_cfg.text_size = v; save_settings(); },
                                     "size of the library text; smaller fits more games and longer titles"));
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

void main_menu_page()
{
    ui.push("MAIN MENU", []() {
        std::vector<Row> rows;
        rows.push_back(neoui::action("BACK TO THE GAMES", []() { ui.pop(); }));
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
        rows.push_back(neoui::info("SYSTEM", g.sys == Sys::CD ? "NEO GEO CD" : "AES/MVS CARTRIDGE"));
        rows.push_back(neoui::info("PLAY TIME", play_time_text(g.play_seconds)));
        rows.push_back(neoui::info("LAST PLAYED", last_played_text(g.last_played)));
        if (!g.year.empty()) rows.push_back(neoui::info("YEAR", g.year));
        if (!g.maker.empty()) rows.push_back(neoui::info("MANUFACTURER", upper(g.maker)));
        if (!g.set.empty()) rows.push_back(neoui::info("SET", upper(g.set)));
        return rows;
    }, nullptr, "A:OK  B:BACK", [path]() { return fit_title(path); });
}

void games_page()
{
    ui.clear();
    ui.on_close = nullptr;
    ui.push("GAMES", []() {
        std::vector<Row> rows;
        std::vector<int> v = visible_games();
        std::lock_guard<std::mutex> lk(g_mx);
        if (g_cfg.rom_dirs.empty()) {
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
            std::string sys = std::string(g.favourite ? "* " : "") + (g.sys == Sys::CD ? "CD " : "MVS ");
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
        switch (key) {
        case neoui::K_RIGHT: { std::string p = selected_path(); if (!p.empty()) game_options_page(p); return true; }
        case neoui::K_LEFT: return true;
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
            if (v.empty() || sel < 0) return true;
            int step = key == neoui::K_LT ? -pg.visible : pg.visible;
            int last = (int)v.size() - 1;
            pg.sel = std::clamp(sel + step, 0, last);
            pg.top = std::clamp(pg.top + step, 0, std::max(0, last + 1 - pg.visible));
            return true;
        }
        case neoui::K_SELECT: g_filter = (g_filter + 1) % F_COUNT; pg.sel = 0; pg.top = 0; return true;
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
    std::string s = std::to_string(total) + " GAMES  " + std::to_string(native) + " NATIVE";
    if (g_id_todo > 0) s += "  CHECKING " + std::to_string((int)g_id_todo);
    if (g_job) {
        s += "  TRANSLATING " + stem_of(g_job_path);
        if (!g_queue.empty()) s += " +" + std::to_string(g_queue.size());
    }
    return s;
}

void draw_ui(Uint32 *redraw_in_ms)
{
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    neoui::Style st;
    st.heading = "LAUNCHER " NGL_VERSION;
    if (!update_version.empty()) st.heading += "  |  UPDATE " + update_version;
    st.status = status_line();
    st.background_alpha = 255;
    st.max_cols = 72;
    st.text_size = g_cfg.text_size;
    st.help = "A:OK  B:BACK  <>:CHANGE";
    ui.draw(dl, vp->Pos, vp->Size, st, redraw_in_ms);
}

void play(const std::string &path, bool interpreter)
{
    Game g = game_copy(path);
    if (g.path.empty()) return;
#ifdef NGL_AOT_ONLY_68K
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
#endif
    /* Release the display before starting the child. Keep the library visible for the focus handoff. */
    bool released = (SDL_GetWindowFlags(g_win) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN;
    if (released) {
        if (const char *message = set_window_fullscreen(g_win, false, false)) { ui.say(message); return; }
    }
    launch(g, interpreter);
    if (!g_game && released) apply_library_fullscreen();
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
    load_idcache();
    rescan(); refresh_meta();
    start_id_worker();

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    int win_w = 1280, win_h = 800;
    if (const char *sz = getenv("NGL_GUI_SIZE")) sscanf(sz, "%dx%d", &win_w, &win_h);   /* test: window size */
    SDL_Window *win = SDL_CreateWindow("Neo Geo Launcher", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, win_w, win_h,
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
        {   /* no mouse input in the launcher: hide the pointer in fullscreen (issue #25) */
            static int shown = -1;
            int want = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) ? SDL_DISABLE : SDL_ENABLE;
            if (want != shown) { SDL_ShowCursor(want); shown = want; }
        }
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT && !update_installing) done = true;
            else if (e.type == SDL_RENDER_DEVICE_RESET) {
                ImGui_ImplSDLRenderer2_DestroyDeviceObjects();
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
            } else if (!g_game && !update_installing) ui.key_event(&e);
        }
        if (poll_update()) redraw = true;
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
                ui.ignore_held();                 /* buttons still held from the game must not act */
                if (window_flags & SDL_WINDOW_HIDDEN) SDL_ShowWindow(win);
                if (SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED) SDL_RestoreWindow(win);
                if (window_flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED))
                    SDL_RaiseWindow(win);
                apply_library_fullscreen();
                if (code == 2 || code == 3) ui.say("GAME STOPPED. CHECK THE TRANSLATION");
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
    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
