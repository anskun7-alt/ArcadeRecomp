// SPDX-License-Identifier: GPL-3.0-only
// Adventure games through ScummVM (ag_adventures.h).
#include "ag_adventures.h"
#include "ag_discovery.h"
#include "ag_engines.h"
#include "ag_options.h"
#include "ag_parts.h"
#include "ag_paths.h"
#include "platform.h"
#include "miniz.h"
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
#include <thread>
#include <unordered_map>

namespace ag::adventures {
namespace fs = std::filesystem;
namespace {
const size_t none = std::string::npos;
std::mutex g_lock;     /* the list of names and what is remembered. Held for a moment only: the window's thread waits for it */
std::mutex g_asking;   /* ScummVM is asked about one place at a time */

std::string lower(std::string s) { for (auto &c : s) if (c >= 'A' && c <= 'Z') c = (char)(c + 32); return s; }
std::string windows(std::string p) { std::replace(p.begin(), p.end(), '/', '\\'); return p; }
std::string slashes(std::string p) { std::replace(p.begin(), p.end(), '\\', '/'); return p; }
std::string home() { return paths::data() + "/engines/scummvm-saves"; }
std::string place() { return paths::package() + "/engines/scummvm"; }   /* of the list, which is never packed */
uint32_t mix(uint32_t h, const std::string &s) { for (const unsigned char c : s) h = (h ^ c) * 16777619u; return (h ^ 0xffu) * 16777619u; }
std::string hex(uint32_t v) { char b[12]; snprintf(b, sizeof b, "%08x", (unsigned)v); return b; }
bool is_zip(const std::string &p) { return p.size() > 4 && lower(p.substr(p.size() - 4)) == ".zip"; }
std::vector<std::string> split(const std::string &s, char at)
{
    std::vector<std::string> v;
    size_t from = 0;
    for (size_t i; (i = s.find(at, from)) != none; from = i + 1) v.push_back(s.substr(from, i - from));
    v.push_back(s.substr(from));
    return v;
}

/* ---- the files ScummVM knows its games by (adventure-files.tsv, beside it) ---- */
struct Part { std::string name; int64_t size; };          /* size < 0: any */
struct Group { std::vector<Part> parts; int up = 0; };    /* up: the folders between the game's own and its first file */
std::vector<Group> g_groups;
std::unordered_multimap<std::string, uint32_t> g_first;   /* the name of a group's first file, without folders -> the group */
bool g_listed = false;
void load_list()
{
    if (g_listed) return;
    g_listed = true;
    std::ifstream in(fs::u8path(place() + "/adventure-files.tsv"), std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const auto f = split(line, '\t');
        Group g;
        for (size_t i = 0; i + 1 < f.size(); i += 2) if (!f[i].empty()) g.parts.push_back({ f[i], atoll(f[i + 1].c_str()) });
        if (g.parts.empty()) continue;
        const std::string &first = g.parts[0].name;
        g.up = (int)std::count(first.begin(), first.end(), '/');
        g_first.emplace(first.substr(first.rfind('/') + 1), (uint32_t)g_groups.size());
        g_groups.push_back(std::move(g));
    }
}

/* ---- what is in a folder ---- */
using Sizes = std::map<std::string, int64_t>;                        /* the files right in it: name in small letters -> size */
struct Listing { Sizes files; std::vector<std::string> folders; };   /* folders: as they are called, without links */
Listing listing(const std::string &dir)
{
    Listing l;
#ifdef _WIN32
    WIN32_FIND_DATAW d;
    const HANDLE h = FindFirstFileExW((fs::u8path(dir) / L"*").c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return l;
    do {
        if (d.cFileName[0] == L'.' || (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        std::string name;
        try { name = fs::path(d.cFileName).u8string(); } catch (const std::exception &) { continue; }
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (!discovery::reserved(name)) l.folders.push_back(name); }
        else l.files[lower(name)] = (int64_t)(((uint64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow);
    } while (FindNextFileW(h, &d));
    FindClose(h);
#else
    std::error_code x;
    for (fs::directory_iterator it(fs::u8path(dir), fs::directory_options::skip_permission_denied, x), end; !x && it != end; it.increment(x)) {
        const std::string name = it->path().filename().u8string();
        std::error_code y;
        if (name.empty() || name[0] == '.' || it->is_symlink(y)) continue;
        if (it->is_directory(y)) { if (!discovery::reserved(name)) l.folders.push_back(name); continue; }
        const auto size = it->file_size(y);
        if (!y) l.files[lower(name)] = (int64_t)size;
    }
#endif
    return l;
}
std::string mark(const Listing &l)   /* it changes when a file comes, goes, or gets another size */
{
    uint32_t h = 2166136261u;
    for (const auto &[n, s] : l.files) h = mix(mix(h, n), std::to_string(s));
    std::vector<std::string> d;
    for (const auto &f : l.folders) d.push_back(lower(f));
    std::sort(d.begin(), d.end());
    for (const auto &f : d) h = mix(h, "/" + f);
    return hex(h);
}
std::string zip_mark(const std::string &zip)
{
    std::error_code x, y;
    const auto size = fs::file_size(fs::u8path(zip), x);
    const auto time = fs::last_write_time(fs::u8path(zip), y);
    return x || y ? "" : std::to_string(size) + ":" + std::to_string((long long)time.time_since_epoch().count());
}

/* Four engines of ScummVM are not in its list of files (LucasArts' and Humongous' games, Sierra's, Beneath a Steel Sky,
   text adventures), and a version of a game that the list has not is not in it either. These are known by how their files
   are called. It only says "ask ScummVM": which game it is, and whether it is one, ScummVM says. */
bool named(const Sizes &f)
{
    auto has = [&](const char *n) { return f.count(n) != 0; };
    if (has("sky.dnr") && has("sky.dsk")) return true;                               /* Beneath a Steel Sky */
    if (has("resource.map") || has("resmap.000") || has("resmap.001")) return true;  /* Sierra, from King's Quest IV on */
    if (has("00.lfl") || has("000.lfl")) return true;                                /* LucasArts, the early games */
    if (has("data.dcp") || has("ac2game.dat")) return true;                          /* a version the list has not: Wintermute, AGS */
    static const std::set<std::string> ends = {
        "la0", "he0", "sm0",                                                         /* LucasArts' late games, Humongous */
        "ags",                                                                       /* Adventure Game Studio */
        "z3", "z4", "z5", "z6", "z7", "z8", "zblorb", "gblorb", "ulx", "blorb", "t3", "taf", "a3c", "acd", "mag" };   /* text adventures */
    for (const auto &[n, s] : f) {
        const size_t dot = n.rfind('.');
        if (dot == none || !dot) continue;
        const std::string end = n.substr(dot + 1);
        if (ends.count(end)) return true;
        if (end == "000" && f.count(n.substr(0, dot) + ".001")) return true;         /* monkey.000 with monkey.001 */
    }
    return false;
}
/* The game folders that a file "name" in the folder "trail" (names from the top, small letters) speaks for, by the list:
   "" for the folder itself, "a/b" for one further up. size: of a file by its path from the top, -1 = not there. */
template <class Size> void spoken_for(const std::string &name, const std::vector<std::string> &trail, const Size &size, std::set<std::string> &folders)
{
    for (auto [a, b] = g_first.equal_range(name); a != b; ++a) {
        const Group &g = g_groups[a->second];
        if ((size_t)g.up > trail.size()) continue;                   /* (its game folder would be above the top) */
        std::string base, between;
        for (size_t i = 0; i < trail.size(); i++) (i < trail.size() - g.up ? base : between) += trail[i] + "/";
        const std::string &first = g.parts[0].name;
        if (first.compare(0, first.size() - name.size(), between)) continue;   /* (the folders between must be called so) */
        bool all = true;
        for (const Part &p : g.parts) {
            const int64_t have = size(base + p.name);
            if (have < 0 || (p.size >= 0 && have != p.size)) { all = false; break; }
        }
        if (all) folders.insert(base.empty() ? "" : base.substr(0, base.size() - 1));
    }
}

/* The folders under "top" that look like a game's. remaining: how many folders deeper it still looks. limit: how deep a
   game's own folder may be (its files may be deeper: they speak for a folder further up). */
void look(const std::string &top, const std::string &dir, const std::vector<std::string> &trail, int remaining, int limit, const std::atomic<bool> *stop,
          std::vector<std::string> &hits)
{
    if (stop && *stop) return;
    const Listing l = listing(dir);
    std::set<std::string> games;
    if (trail.size() <= (size_t)limit && named(l.files)) games.insert(dir);
    std::string here;
    for (const auto &t : trail) here += t + "/";
    auto size = [&](const std::string &from_top) -> int64_t {
        if (from_top.compare(0, here.size(), here) == 0 && from_top.find('/', here.size()) == none) {   /* (right in this folder) */
            const auto f = l.files.find(from_top.substr(here.size()));
            return f == l.files.end() ? -1 : f->second;
        }
        std::error_code x;
        const auto s = fs::file_size(fs::u8path(top) / fs::u8path(from_top), x);
        return x ? -1 : (int64_t)s;
    };
    std::set<std::string> found;
    for (const auto &[n, s] : l.files) spoken_for(n, trail, size, found);
    for (const auto &f : found) {   /* (from the top, in small letters: the folder itself is "here") */
        const size_t deep = f.empty() ? 0 : split(f, '/').size();
        if (deep > (size_t)limit) continue;
        if (deep == trail.size()) { games.insert(dir); continue; }
        fs::path p = fs::u8path(dir);
        for (size_t up = trail.size() - deep; up; up--) p = p.parent_path();
        games.insert(p.generic_u8string());
    }
    for (const auto &g : games) hits.push_back(g);
    if (remaining > 0)
        for (const auto &name : l.folders) {
            auto t = trail;
            t.push_back(lower(name));
            look(top, dir + "/" + name, t, remaining - 1, limit, stop, hits);
        }
}
/* a ZIP with a folder in it that looks like a game's: by the names and sizes in its list, nothing is unpacked.
   total: what it takes unpacked */
bool zip_hinted(const std::string &zip, uint64_t &total)
{
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    total = 0;
    if (!mz_zip_reader_init_file(&z, zip.c_str(), 0)) return false;
    std::map<std::string, Sizes> folders;     /* "" is the top, "a/b/" one inside */
    std::map<std::string, int64_t> all;
    mz_zip_archive_file_stat s;
    const mz_uint count = mz_zip_reader_get_num_files(&z);
    for (mz_uint i = 0; i < count && count <= 20000; i++) {
        if (!mz_zip_reader_file_stat(&z, i, &s) || s.m_is_directory) continue;
        const std::string name = lower(slashes(s.m_filename));
        const size_t cut = name.rfind('/');
        total += s.m_uncomp_size;
        all[name] = (int64_t)s.m_uncomp_size;
        folders[cut == none ? "" : name.substr(0, cut + 1)][cut == none ? name : name.substr(cut + 1)] = (int64_t)s.m_uncomp_size;
    }
    mz_zip_reader_end(&z);
    auto size = [&](const std::string &from_top) -> int64_t { const auto f = all.find(from_top); return f == all.end() ? -1 : f->second; };
    for (const auto &[dir, files] : folders) {
        if (named(files)) return true;
        std::vector<std::string> trail = split(dir, '/');
        trail.pop_back();                     /* (what comes after the last "/": nothing) */
        std::set<std::string> found;
        for (const auto &[n, sz] : files) spoken_for(n, trail, size, found);
        if (!found.empty()) return true;
    }
    return false;
}

/* ---- what ScummVM said, remembered (found.tsv in its saves folder) ---- */
struct Record { std::string where, mark, set, id, engine, title, folder, language, platform, extra, options; bool once = false; };
/* (set "": no game there. once: it could not be asked, which is not written down: the next start asks again) */
std::map<std::string, std::vector<Record>> g_known;   /* by the place (discovery::key) */
bool g_loaded = false, g_changed = false;
std::string build_mark()   /* of the ScummVM that is there: another one may know other games */
{
    const auto *e = engines::find("scummvm");
    const std::string packed = parts::mark("scummvm");
    return !packed.empty() ? packed : e ? zip_mark(engines::folder(*e) + "/" + e->program) : "";
}
void load()
{
    if (g_loaded) return;
    g_loaded = true;
    std::ifstream in(fs::u8path(home() + "/found.tsv"), std::ios::binary);
    std::string line;
    if (!std::getline(in, line) || line != "#" + build_mark()) return;
    while (std::getline(in, line)) {
        const auto f = split(line, '\t');
        if (f.size() == 11) g_known[discovery::key(f[0])].push_back({ f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10] });
    }
}
void save()
{
    if (!g_changed) return;
    g_changed = false;
    std::error_code x;
    fs::create_directories(fs::u8path(home()), x);
    const fs::path file = fs::u8path(home() + "/found.tsv"), fresh = fs::u8path(home() + "/found.tsv.new");
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        out << "#" << build_mark() << "\n";
        for (const auto &[k, records] : g_known)
            for (const auto &r : records)
                if (!r.once)
                    out << r.where << '\t' << r.mark << '\t' << r.set << '\t' << r.id << '\t' << r.engine << '\t' << r.title << '\t' << r.folder << '\t'
                        << r.language << '\t' << r.platform << '\t' << r.extra << '\t' << r.options << "\n";
        if (!out) return;
    }
    fs::rename(fresh, file, x);
}
std::string set_of(const Record &r)   /* the same game has the same name wherever its folder is: its saved games stay */
{
    std::string s;
    for (const unsigned char c : r.id) s += isalnum(c) && c < 0x80 ? (char)tolower(c) : '_';
    if (s.size() > 40) s.resize(40);
    return s + "_" + hex(mix(mix(mix(mix(mix(2166136261u, r.engine), r.id), r.language), r.platform), r.extra));
}
/* ScummVM's name for a game ends in what tells its versions apart: "Lure of the Temptress (VGA/DOS/English)".
   The name without that */
std::string name_of(const Record &r)
{
    const std::string &t = r.title;
    if (t.size() < 4 || t.back() != ')' || (r.extra.empty() && r.platform.empty() && r.language.empty())) return t;
    int open = 0;
    for (size_t i = t.size(); i-- > 0;) {
        if (t[i] == ')') open++;
        else if (t[i] == '(' && --open == 0)
            return i >= 2 && t[i - 1] == ' ' && (r.extra.empty() || t.compare(i + 1, r.extra.size(), r.extra) == 0) ? t.substr(0, i - 1) : t;
    }
    return t;
}

/* ---- ScummVM itself ---- */
void make_folders()
{
    std::error_code x;
    for (const char *d : { "/profile/AppData/Roaming", "/profile/AppData/Local", "/saves", "/pictures", "/ask", "/games" }) fs::create_directories(fs::u8path(home() + d), x);
}
/* ScummVM looks at one folder and says which games are in it */
enum class Asked { Yes, Failed, Stopped };
Asked ask(const std::string &dir, const std::atomic<bool> *stop, std::vector<Record> &out)
{
    const auto *e = engines::find("scummvm");
    if (!e) return Asked::Failed;
    if (std::string there = engines::folder(*e), why; !parts::open(there, why)) return Asked::Failed;   /* (it lies packed until it is needed) */
    make_folders();
    const std::string ini = home() + "/ask/found.ini", said = home() + "/ask/found.txt";
    std::error_code x;
    fs::remove(fs::u8path(ini), x);
    const std::vector<std::string> a = { engines::folder(*e) + "/" + e->program, "-c", windows(ini), "--add", "--path=" + windows(dir) }, env = environment();
    std::vector<const char *> av, ev;
    for (const auto &w : a) av.push_back(w.c_str());
    for (const auto &w : env) ev.push_back(w.c_str());
    av.push_back(nullptr);
    ev.push_back(nullptr);
    plat_spawn_env(ev.data());
    plat_proc *p = plat_spawn(av.data(), said.c_str(), PLAT_NO_WINDOW);
    if (!p) return Asked::Failed;
    int code = -1;
    bool done = false;
    for (const auto begun = std::chrono::steady_clock::now(); !(done = plat_poll(p, &code) != 0);) {
        if ((stop && *stop) || std::chrono::steady_clock::now() - begun > std::chrono::seconds(60)) { plat_stop(p); break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    plat_free(p);
    if (!done) return stop && *stop ? Asked::Stopped : Asked::Failed;   /* (a minute was not enough) */
    /* ScummVM 2026.4.0 can end with Windows' error "the heap is damaged" (0xC0000374) after it has written its answer:
       on the PC it was found on, always when the list of folders Windows searches (PATH) is short, as on a PC without
       developer tools, and never when it is long. The answer is the same then, byte for byte. So this one error is an
       answer when a game is in it; with no game in it the folder is asked again another time. */
    const bool damaged = (unsigned)code == 0xC0000374u;
    if (code && !damaged) return Asked::Failed;
    /* what it wrote: its settings, with a part for each game it found (none: no file) */
    std::ifstream in(fs::u8path(ini), std::ios::binary);
    std::string line;
    Record r;
    bool open = false;
    auto close = [&]() { if (open && !r.id.empty()) out.push_back(r); open = false; r = {}; };
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() > 2 && line[0] == '[' && line.back() == ']') { close(); open = line != "[scummvm]"; continue; }
        const size_t eq = line.find('=');
        if (!open || eq == none) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (v.find('\t') != none) continue;
        if (k == "gameid") r.id = v;
        else if (k == "engineid") r.engine = v;
        else if (k == "description") r.title = v;
        else if (k == "language") r.language = v;
        else if (k == "platform") r.platform = v;
        else if (k == "extra") r.extra = v;
        else if (k == "guioptions") r.options = v;
    }
    close();
    return damaged && out.empty() ? Asked::Failed : Asked::Yes;
}

/* where a ZIP's files are put: a folder of the launcher's own */
std::string unpacked(const std::string &zip, const std::string &m)
{
    std::string s;
    for (const unsigned char c : fs::u8path(zip).stem().u8string()) s += (isalnum(c) && c < 0x80) || c >= 0x80 ? (char)c : '_';
    size_t cut = std::min<size_t>(s.size(), 40);
    while (cut && cut < s.size() && ((unsigned char)s[cut] & 0xc0) == 0x80) cut--;   /* (not in the middle of a letter) */
    return home() + "/games/" + s.substr(0, cut) + "_" + hex(mix(2166136261u, m));
}
void clear(const std::string &folder)   /* (only one that unpacked() named) */
{
    const std::string in = home() + "/games/";
    std::error_code x;
    if (folder.size() > in.size() && folder.compare(0, in.size(), in) == 0 && folder.find("..") == none) fs::remove_all(fs::u8path(folder), x);
}
struct Out { std::ofstream file; bool fine = true; };
size_t put(void *to, mz_uint64, const void *bytes, size_t n)
{
    Out *o = (Out *)to;
    o->file.write((const char *)bytes, (std::streamsize)n);
    if (!o->file) o->fine = false;
    return o->fine ? n : 0;
}
bool unpack(const std::string &zip, const std::string &to, const std::atomic<bool> *stop)
{
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (!mz_zip_reader_init_file(&z, zip.c_str(), 0)) return false;
    bool fine = true;
    mz_zip_archive_file_stat s;
    for (mz_uint i = 0, count = mz_zip_reader_get_num_files(&z); fine && i < count; i++) {
        if ((stop && *stop) || !mz_zip_reader_file_stat(&z, i, &s)) { fine = false; break; }
        const std::string name = slashes(s.m_filename);
        bool plain = !name.empty() && name.find(':') == none;      /* only into our folder: no way up, no drive */
        for (const auto &part : split(s.m_is_directory && name.back() == '/' ? name.substr(0, name.size() - 1) : name, '/'))
            plain = plain && !part.empty() && part != "." && part != ".." && part.back() != '.' && part.back() != ' ';
        if (!plain) continue;
        try {
            const fs::path p = fs::u8path(to + "/" + name);
            std::error_code x;
            if (s.m_is_directory) { fs::create_directories(p, x); continue; }
            fs::create_directories(p.parent_path(), x);
            Out o;
            o.file.open(p, std::ios::binary | std::ios::trunc);
            if (!o.file || !mz_zip_reader_extract_to_callback(&z, i, put, &o, 0) || !o.fine) fine = false;
        } catch (const std::exception &) { continue; }             /* (a name that is no text: left out) */
    }
    mz_zip_reader_end(&z);
    return fine;
}

/* ScummVM is asked about a place. {}: the launcher is closing. A place without a game gives one answer without a name */
std::vector<Record> detect(const std::string &where, bool zip, const std::string &m, const std::atomic<bool> *stop)
{
    std::vector<Record> found;
    std::vector<std::string> folders = { where };
    Record nothing;
    nothing.where = where;
    nothing.mark = m;
    std::string to;
    if (zip) {
        uint64_t size = 0;
        if (!zip_hinted(where, size)) return { nothing };
        to = unpacked(where, m);
        make_folders();
        std::error_code x;
        const auto room = fs::space(fs::u8path(home()), x);
        /* too big to unpack (3 GB), or no room for it: not a game of ours. The player can add its unpacked folder */
        if (size > (3ull << 30) || x || room.available < size + (256ull << 20)) { nothing.once = true; return { nothing }; }
        clear(to);
        if (!unpack(where, to, stop)) {
            clear(to);
            if (stop && *stop) return {};
            nothing.once = true;
            return { nothing };
        }
        folders.clear();
        look(to, to, {}, 4, 4, stop, folders);
        if (std::find(folders.begin(), folders.end(), to) == folders.end()) folders.push_back(to);
    }
    for (const auto &f : folders) {
        std::vector<Record> got;
        const Asked a = ask(f, stop, got);
        if (a == Asked::Stopped) { if (zip) clear(to); return {}; }
        if (a == Asked::Failed) nothing.once = true;
        for (auto &r : got) {
            r.where = where; r.mark = m; r.folder = f; r.set = set_of(r);
            if (r.title.empty()) r.title = r.id;
            found.push_back(r);
        }
    }
    if (found.empty()) { if (zip) clear(to); found.push_back(nothing); }
    return found;
}
/* in one of these folders, not deeper than the launcher looks */
bool under(const std::string &where, const std::vector<std::string> &folders, int deep)
{
    const std::string w = discovery::key(where);
    for (const auto &f : folders) {
        const std::string top = discovery::key(f);
        if (w == top) return true;
        if (w.size() > top.size() + 1 && w.compare(0, top.size(), top) == 0 && w[top.size()] == '/' &&
            std::count(w.begin() + (std::ptrdiff_t)top.size() + 1, w.end(), '/') < deep) return true;
    }
    return false;
}
bool has_save(const std::string &set)
{
    std::error_code x;
    for (fs::directory_iterator it(fs::u8path(home() + "/saves/" + set), x), end; !x && it != end; it.increment(x)) {
        std::error_code y;
        if (it->is_regular_file(y) && it->path().filename() != "timestamps") return true;   /* ("timestamps": ScummVM's own note) */
    }
    return false;
}
/* ScummVM's settings as the launcher wants them at first. The player may change them in ScummVM (Ctrl+F5). */
const char *const first_settings =
    "[scummvm]\n"
    "confirm_exit=false\n"
    "gui_return_to_launcher_at_exit=false\n"
    "autosave_period=60\n"          /* it saves by itself once a minute: Continue goes on from there */
    "updates_check=0\n"             /* nothing is asked of the internet */
    "discord_rpc=false\n"
    "aspect_ratio=true\n";          /* 320x200 as the screens of then showed it */
}

std::vector<Game> find(const std::vector<std::string> &folders, int deep, const std::vector<std::string> &zips, bool may_ask, const std::atomic<bool> *stop)
{
    std::vector<Game> out;
    const auto *e = engines::find("scummvm");
    if (!e || !engines::installed(*e)) return out;
    std::vector<std::pair<std::string, bool>> places;   /* a folder, or a ZIP (true) */
    std::set<std::string> seen, among;
    auto add = [&](const std::string &where, bool zip) { if (seen.insert(discovery::key(where)).second) places.push_back({ where, zip }); };
    for (const auto &z : zips) if (is_zip(z)) among.insert(discovery::key(z));
    {
        const std::lock_guard<std::mutex> lock(g_lock);
        if (may_ask) load_list();   /* (what is remembered needs no list: the start of the launcher does not read it) */
        load();
    }
    std::unique_lock<std::mutex> one(g_asking, std::defer_lock);
    if (may_ask) {
        one.lock();
        for (const auto &top : folders) {
            std::vector<std::string> hits;
            look(top, top, {}, deep ? deep : 1, deep, stop, hits);   /* (a game's files may be one folder down, where the launcher does not look for games) */
            for (const auto &h : hits) add(h, false);
        }
        for (const auto &z : zips) if (is_zip(z)) add(z, true);
    }
    {   /* and what is remembered, where it is still in these folders or among these ZIPs */
        const std::lock_guard<std::mutex> lock(g_lock);
        for (const auto &[k, records] : g_known)
            for (const auto &r : records)
                if (!r.set.empty() && (is_zip(r.where) ? among.count(k) != 0 : under(r.where, folders, deep))) add(r.where, is_zip(r.where));
    }
    struct Hit { Game game; std::string full; };
    std::vector<Hit> hits;
    std::set<std::string> sets;
    std::map<std::string, int> names;
    for (const auto &[where, zip] : places) {
        if (stop && *stop) break;
        const std::string m = zip ? zip_mark(where) : mark(listing(where)), k = discovery::key(where);
        if (m.empty()) continue;
        std::vector<Record> got;
        {
            const std::lock_guard<std::mutex> lock(g_lock);
            const auto known = g_known.find(k);
            if (known != g_known.end() && !known->second.empty() && known->second[0].mark == m) got = known->second;
        }
        if (got.empty()) {
            if (!may_ask) continue;
            got = detect(where, zip, m, stop);
            if (got.empty()) break;   /* (the launcher is closing) */
            const std::lock_guard<std::mutex> lock(g_lock);
            auto &known = g_known[k];
            if (zip && !known.empty() && unpacked(known[0].where, known[0].mark) != unpacked(where, m)) clear(unpacked(known[0].where, known[0].mark));   /* the ZIP as it was before */
            known = got;
            g_changed = true;
        }
        for (const auto &r : got)
            if (!r.set.empty() && sets.insert(r.set).second) {
                Game g;
                g.set = r.set; g.name = name_of(r); g.title = g.name; g.where = where;
                names[lower(g.name)]++;
                hits.push_back({ g, r.title });
            }
    }
    for (auto &h : hits) {   /* two versions of one game: both with all that ScummVM says of them */
        if (names[lower(h.game.name)] > 1) h.game.title = h.full;
        out.push_back(h.game);
    }
    if (may_ask && !(stop && *stop)) {   /* a place that is gone is forgotten, and what was unpacked of it goes */
        std::vector<std::pair<std::string, std::string>> all;   /* (looked at without the lock: a drive may be slow) */
        {
            const std::lock_guard<std::mutex> lock(g_lock);
            for (const auto &[k, records] : g_known) if (!records.empty()) all.push_back({ k, records[0].where });
        }
        std::vector<std::string> gone;
        for (const auto &[k, where] : all) {
            std::error_code x;
            if (is_zip(where) ? !among.count(k) : !fs::exists(fs::u8path(where), x) && !x) gone.push_back(k);   /* (a ZIP: also one that is not in the library any more) */
        }
        const std::lock_guard<std::mutex> lock(g_lock);
        for (const auto &k : gone) {
            const auto known = g_known.find(k);
            if (known == g_known.end()) continue;
            if (!known->second.empty() && is_zip(known->second[0].where)) clear(unpacked(known->second[0].where, known->second[0].mark));
            g_known.erase(known);
            g_changed = true;
        }
    }
    const std::lock_guard<std::mutex> lock(g_lock);
    save();
    return out;
}

bool holds(const std::string &folder)
{
    const auto *e = engines::find("scummvm");
    if (!e || !engines::installed(*e)) return false;
    {
        const std::lock_guard<std::mutex> lock(g_lock);
        load_list();
    }
    std::vector<std::string> hits;
    look(folder, folder, {}, 1, 0, nullptr, hits);
    return !hits.empty();
}

std::vector<std::string> environment()
{
    const std::string profile = windows(home() + "/profile");
    return { "USERPROFILE=" + profile, "APPDATA=" + profile + "\\AppData\\Roaming", "LOCALAPPDATA=" + profile + "\\AppData\\Local" };
}

bool kept(const std::string &set) { return has_save(set); }

std::vector<std::string> command(const std::string &program, const std::string &set, const std::string &where, bool fullscreen, bool go_on)
{
    Record r;
    {
        const std::lock_guard<std::mutex> lock(g_lock);
        load();
        const Record *is = nullptr;
        const auto known = g_known.find(discovery::key(where));
        if (known != g_known.end()) for (const auto &k : known->second) if (k.set == set) { is = &k; break; }
        if (!is) for (const auto &[k, records] : g_known) for (const auto &o : records) if (!is && o.set == set) is = &o;
        if (!is) return {};
        r = *is;
    }
    make_folders();
    std::error_code x;
    fs::create_directories(fs::u8path(home() + "/saves/" + set), x);
    if (is_zip(r.where) && !fs::exists(fs::u8path(r.folder), x)) {   /* its unpacked files were cleared away: once more */
        const std::string to = unpacked(r.where, r.mark);
        clear(to);
        if (!unpack(r.where, to, nullptr)) { clear(to); return {}; }
    }
    /* The settings: ours the first time, then as ScummVM keeps them. The game's own part is added when it is not there.
       Its folder is said each time it is started, so the part has none: the game may be moved. */
    const fs::path ini = fs::u8path(home() + "/scummvm.ini");
    std::string text;
    {
        std::ifstream in(ini, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const bool fresh = text.empty();
    if (fresh) text = first_settings;
    if (fresh || ("\n" + text).find("\n[" + set + "]") == none) {
        if (text.back() != '\n') text += "\n";
        text += "\n[" + set + "]\ngameid=" + r.id + "\n";
        for (const auto &[k, v] : { std::pair<const char *, const std::string &>{ "engineid", r.engine }, { "description", r.title }, { "language", r.language },
                                    { "platform", r.platform }, { "extra", r.extra }, { "guioptions", r.options } })
            if (!v.empty()) text += std::string(k) + "=" + v + "\n";
        std::ofstream out(ini, std::ios::binary | std::ios::trunc);
        out << text;
    }
    options::settle("scummvm", home() + "/scummvm.ini");
    std::vector<std::string> a = { program, "-c", windows(home() + "/scummvm.ini"), "--logfile=" + windows(home() + "/scummvm.log"),
                                   "--savepath=" + windows(home() + "/saves/" + set), "--screenshotpath=" + windows(home() + "/pictures"),
                                   "--path=" + windows(r.folder), fullscreen ? "-f" : "-F" };
    if (go_on && has_save(set)) a.push_back("--save-slot=0");   /* (the place where it saves by itself) */
    a.push_back(set);
    return a;
}
}
