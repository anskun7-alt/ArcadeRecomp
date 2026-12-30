// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Getting the reviewed ZIP-only games ready by themselves (04A.1-F): which copy of a game is played, and a small
// index of what was found complete, so a start of the launcher does not read every ZIP again.
//
// The index only saves time. It never says that a game may start: the worker (ag_cps_worker.cpp) checks the ZIP and
// loads the module itself, each time. Only good results are kept; anything else is looked at again each time.
// What is kept counts for exactly this file (size, date and the list of its parts), this catalog entry, and for the
// module: these runtime files and this launcher. When one of them is another, it is checked again.
#include "ag_cps_pilot.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <set>

namespace ag::prepare {
using pilot::Result;
using pilot::Title;
namespace fs = std::filesystem;

struct Mark {   // FNV-1a, 64 bit: to see a change, not to prove anything
    uint64_t value = 14695981039346656037ull;
    void add(const void *data, size_t n)
    {
        for (auto *c = static_cast<const unsigned char *>(data); n--; ++c) value = (value ^ *c) * 1099511628211ull;
    }
    void add(uint64_t n) { add(&n, sizeof n); }
    void add(const std::string &s) { add(uint64_t(s.size())); add(s.data(), s.size()); }
    std::string text() const
    {
        char hex[20];
        snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(value));
        return hex;
    }
};

inline bool add_file(Mark &m, const fs::path &p)
{
    std::error_code size_error, time_error;
    const auto size = fs::file_size(p, size_error);
    const auto time = fs::last_write_time(p, time_error);
    if (size_error || time_error) return false;
    m.add(uint64_t(size));
    m.add(uint64_t(time.time_since_epoch().count()));
    return true;
}

// The same for every copy of the game, wherever it is and whatever its file is called
inline std::string identity(const Title &t) { return std::string(t.id) + "@" + t.revision; }

// Which file this is now; "" when it cannot be read as a ZIP
inline std::string content(const std::string &path)
{
    const auto file = discovery::checked(path);
    Mark m;
    if (file.empty() || !add_file(m, fs::u8path(file))) return "";
    mz_zip_archive z{};
    if (!mz_zip_reader_init_file(&z, file.c_str(), 0)) return "";
    struct Close { mz_zip_archive *z; ~Close() { mz_zip_reader_end(z); } } close{&z};
    const mz_uint count = mz_zip_reader_get_num_files(&z);
    if (count > 4096) return "";
    for (mz_uint i = 0; i < count; ++i) {
        mz_zip_archive_file_stat info{};
        if (!mz_zip_reader_file_stat(&z, i, &info)) return "";
        m.add(info.m_crc32);
        m.add(info.m_uncomp_size);
        m.add(info.m_comp_size);
        m.add(info.m_local_header_ofs);
    }
    return m.text();
}

// The game's ZIP and those beside it that the rest of its files may be in
inline std::string content(const Title &t, const std::string &path)
{
    Mark m;
    const auto own = content(path);
    if (own.empty()) return "";
    m.add(own);
    const auto all = pilot::files(path, t);
    for (size_t i = 1; i < all.size(); ++i) { m.add(pilot::stem(all[i])); m.add(content(all[i])); }
    return m.text();
}

// What the catalog of this launcher asks of the game
inline std::string catalog(const Title &t)
{
    Mark m;
    m.add(identity(t));
    m.add(uint64_t(t.version));
    for (size_t n = 0; n < t.count; ++n) {
        m.add(std::string(t.sets[n].name));
        for (size_t i = 0; i < t.sets[n].count; ++i) { m.add(t.sets[n].parts[i].size); m.add(t.sets[n].parts[i].crc); }
    }
    return m.text();
}

// The game's module, every DLL and packed part beside it and the launcher itself; "" without the module
inline std::string runtime(const Title &t)
{
    if (pilot::module(t).empty()) return "";
    std::error_code ec;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(fs::u8path(paths::runtime()), ec), end; !ec && it != end; it.increment(ec))
        if (const auto e = discovery::fold(it->path().extension().u8string()); e == ".dll" || e == ".part" || e == ".whole") files.push_back(it->path());
    if (ec) return "";
    std::sort(files.begin(), files.end());
    Mark m;
    m.add(pilot::entry(t));
    for (const auto &f : files) { m.add(f.filename().u8string()); if (!add_file(m, f)) return ""; }
    return add_file(m, fs::u8path(plat_exe_path())) ? m.text() : "";
}

class Index {
    std::map<std::string, std::string> known;   // "zip <tab> game <tab> file" or "runtime <tab> game" -> its marks
    std::set<std::string> used;                 // since the last begin()
    bool changed = false;
    static constexpr const char *head = "arcade-games-ready 1";
    static std::string zip_key(const Title &t, const std::string &path) { return "zip\t" + identity(t) + "\t" + discovery::key(path); }
    static std::string runtime_key(const Title &t) { return "runtime\t" + identity(t); }
    bool is(const std::string &key, const std::string &mark)
    {
        const auto it = known.find(key);
        if (mark.empty() || it == known.end() || it->second != mark) return false;
        used.insert(key);
        return true;
    }
    void keep(const std::string &key, const std::string &mark)
    {
        if (mark.empty() || key.find_first_of("\r\n") != std::string::npos) return;
        auto &old = known[key];
        changed |= old != mark;
        old = mark;
        used.insert(key);
    }
public:
    // A file of another version, or one that was damaged, is an empty index: everything is checked again
    void load(const std::string &file)
    {
        known.clear();
        used.clear();
        changed = false;
        std::ifstream in(fs::u8path(file), std::ios::binary);
        std::string line;
        if (!std::getline(in, line) || line != head) return;
        while (known.size() < 4096 && std::getline(in, line)) {
            const auto tab = line.rfind('\t');
            const auto mark = tab == std::string::npos ? "" : line.substr(tab + 1);
            const bool good = !mark.empty() && mark.size() <= 33 && mark.find_first_not_of("0123456789abcdef-") == std::string::npos;
            if (!good || (line.rfind("zip\t", 0) && line.rfind("runtime\t", 0))) { known.clear(); return; }
            known[line.substr(0, tab)] = mark;
        }
    }
    // Whole or not at all: a launcher that is closed meanwhile leaves the old one
    bool save(const std::string &file)
    {
        if (!changed) return true;
        const auto to = fs::u8path(file), part = fs::u8path(file + ".part");
        std::error_code ec;
        fs::create_directories(to.parent_path(), ec);
        {
            std::ofstream out(part, std::ios::binary | std::ios::trunc);
            out << head << '\n';
            for (const auto &[key, mark] : known) out << key << '\t' << mark << '\n';
            out.close();
            if (!out) { fs::remove(part, ec); return false; }
        }
        fs::rename(part, to, ec);
        if (ec) { std::error_code ignored; fs::remove(part, ignored); return false; }
        changed = false;
        return true;
    }
    void clear() { changed |= !known.empty(); known.clear(); used.clear(); }
    void begin() { used.clear(); }
    void end()   // what a whole look through the folders did not meet is forgotten
    {
        for (auto it = known.begin(); it != known.end();)
            if (used.count(it->first)) ++it; else { it = known.erase(it); changed = true; }
    }
    size_t size() const { return known.size(); }

    bool complete(const Title &t, const std::string &path)
    {
        if (!known.count(zip_key(t, path))) return false;   // (nothing to open for a file that was never complete)
        const auto end = "-" + catalog(t), alone = content(path);
        return !alone.empty() && (is(zip_key(t, path), alone + end) || is(zip_key(t, path), content(t, path) + end));
    }
    Result check(const Title &t, const std::string &path, pilot::Lacks *why = nullptr)
    {
        // (a whole set counts by itself, whatever is beside it)
        const auto alone = content(path);
        if (pilot::validate(path, t, nullptr, false) == Result::ready && !alone.empty() && alone == content(path)) {
            keep(zip_key(t, path), alone + "-" + catalog(t));
            return Result::ready;
        }
        const auto before = content(t, path);
        const auto result = pilot::validate(path, t, why);
        // A file that is still being copied is looked at again
        if (result == Result::ready && !before.empty() && before == content(t, path)) keep(zip_key(t, path), before + "-" + catalog(t));
        return result;
    }
    bool starts(const Title &t) { return is(runtime_key(t), runtime(t)); }
    void started(const Title &t, const std::string &mark) { if (mark == runtime(t)) keep(runtime_key(t), mark); }
};

struct Answer {
    std::string path, need;   // need: what is missing; "" none
    bool checked = true;      // false: not known yet
};

// One answer for one game. copies: every file that may be it, in the order found; the first complete one is played, and
// a copy that was complete before stays the one. look: false = say only what is known (at the start, before the window is there).
// starts: loads the module once in a program of its own. stop: the launcher is closing.
inline Answer prepare(const Title &t, const std::vector<std::string> &copies, Index &index, bool look,
                      const std::function<bool(const Title &)> &starts, const std::function<bool()> &stop)
{
    Answer a;
    if (copies.empty()) return a;
    a.path = copies.front();
    bool ready = false;
    for (const auto &c : copies) if (index.complete(t, c)) { a.path = c; ready = true; break; }
    if (!ready) {
        if (!look) { a.checked = false; return a; }
        // What to say when none is complete: of the copy that comes nearest (another release says least)
        auto rank = [](Result r) { return r == Result::incomplete ? 3 : r == Result::corrupt ? 2 : r == Result::unavailable ? 1 : 0; };
        int best = -1;
        for (size_t i = 0; i < copies.size() && !ready; ++i) {
            if (stop()) { a.checked = false; return a; }
            pilot::Lacks why;
            const auto result = index.check(t, copies[i], &why);
            if (result == Result::ready) { a.path = copies[i]; ready = true; }
            else if (rank(result) > best) { best = rank(result); a.path = copies[i]; a.need = pilot::need(t, result, why, copies[i]); }
        }
        if (!ready) return a;
    }
    a.need = pilot::need(t, Result::ready);   // the module is there, or not
    if (!a.need.empty() || index.starts(t)) return a;
    if (!look || stop()) { a.checked = false; return a; }
    const auto mark = runtime(t);
    if (starts(t)) index.started(t, mark);
    else if (stop()) a.checked = false;
    else a.need = pilot::no_runtime;
    return a;
}
}
