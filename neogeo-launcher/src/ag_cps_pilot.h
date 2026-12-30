// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "ag_parts.h"
#include "ag_paths.h"
#include "ag_cps_zip.h"
#include <fstream>

namespace ag::pilot {
// One release of a game (a ROM set). Its first part is the program file no other game has.
struct Set {
    const char *name, *revision, *parent;
    const Part *parts;
    size_t count;
};
// A game that plays from its ZIP (scripts/pilot_titles.txt): its own set first, then the other releases it plays.
// Module and entry names are made from this list only, never from a ZIP, a setting or an argument.
struct Title {
    const char *id, *revision;
    int version;
    const Set *sets;
    size_t count;
    bool program = false;   // the player's own program of this game may be used in its place ("either")
    bool second = false;    // needs the files of another game too: offered only when all are there, in one ZIP made of them
    bool online = false;    // hosts and joins from its ZIP: it passed scripts/online_ready_test.sh. The others are tried on the player's PC first (tried)
    const char *buttons = "";   // what it calls its buttons, "Attack | Jump"; "": a fighting game's six
    int players = 2;
};
#include "ag_cps_titles.inc"

inline const Title *find(const std::string &id)
{
    for (const auto &t : titles) if (id == t.id) return &t;
    return nullptr;
}
inline std::string stem(const std::string &path)
{
    const auto name = path.substr(path.find_last_of("/\\") + 1);
    return discovery::fold(name.substr(0, name.rfind('.')));
}
// The title a file is named after: a set's name first, then the game's own, then a set's parent (sfa2.zip, punisher.zip)
inline const Title *named(const std::string &path)
{
    const auto name = stem(path);
    for (const auto &t : titles) for (size_t i = 0; i < t.count && !t.second; ++i) if (name == t.sets[i].name) return &t;
    if (const auto *t = find(name)) return t;
    if (!name.empty()) for (const auto &t : titles) for (size_t i = 0; i < t.count && !t.second; ++i) if (name == t.sets[i].parent) return &t;
    return nullptr;
}

// The game's ZIP, then those beside it that may have the rest of its files: the same names the module looks for itself
inline std::vector<std::string> files(const std::string &path, const Title &t)
{
    std::vector<std::string> out{path};
    const auto folder = path.substr(0, path.find_last_of("/\\") + 1);
    auto add = [&](const std::string &name) {
        std::error_code ec;
        const auto file = folder + name + ".zip";
        if (!name.empty() && std::filesystem::is_regular_file(std::filesystem::u8path(file), ec)) discovery::append(out, file);
    };
    for (size_t i = 0; i < t.count; ++i) add(t.sets[i].name);
    for (size_t i = 0; i < t.count; ++i) add(t.sets[i].parent);
    return out;
}

// why: the release that comes nearest and the file it lacks
struct Lacks { const Set *set = nullptr; const Part *part = nullptr; bool parent_there = false; };
// beside: with the files in the ZIPs next to it
inline Result validate(const std::string &path, const Title &t, Lacks *why = nullptr, bool beside = true)
{
    Zips zips;
    const auto all = beside ? files(path, t) : std::vector<std::string>{path};
    const auto own = zips.add(path);
    if (own != Result::ready) return own;
    for (size_t i = 1; i < all.size(); ++i) zips.add(all[i]);   // (one that cannot be read has nothing for it)
    const auto name = stem(path);
    std::vector<const Set *> order;   // (the release the file is named after first)
    for (size_t i = 0; i < t.count; ++i) order.insert(name == t.sets[i].name ? order.begin() : order.end(), &t.sets[i]);
    auto lacks = [&](const Set *s, const Part *part) {
        if (!why) return;
        *why = {s, part, false};
        for (size_t n = 1; n < all.size(); ++n) why->parent_there |= stem(all[n]) == s->parent;
    };
    // A ZIP is of a release when it has that one's own program file itself
    Result best = Result::other;
    for (const auto *s : order) {
        if (!s->count || !zips.has(s->parts[0], true)) continue;
        const Part *missing = nullptr;
        const auto r = validate(zips, s->parts, s->count, &missing);
        if (r == Result::ready) return r;
        if (best == Result::other) { best = r; lacks(s, missing); }
    }
    if (best != Result::other) return best;
    // Without it: some release's shared files are not a game yet, and with none of them it is another release
    for (const auto *s : order)
        for (size_t n = 1; n < s->count; ++n)
            if (zips.has(s->parts[n], true) && name == s->name) { lacks(s, &s->parts[0]); return Result::incomplete; }
    return best;
}

// One whole ZIP of a release whose files are in several (a split set in two folders, a game that needs two sets): copied
// as they are packed, under the names of the catalog. False when a file is in none of them, or it cannot be written.
inline bool join(const Set &s, const std::vector<std::string> &from, const std::string &to)
{
    std::vector<std::unique_ptr<mz_zip_archive>> open;
    struct Close { std::vector<std::unique_ptr<mz_zip_archive>> &o; ~Close() { for (auto &z : o) mz_zip_reader_end(z.get()); } } close{open};
    for (const auto &f : from) {
        auto z = std::make_unique<mz_zip_archive>();
        mz_zip_zero_struct(z.get());
        if (mz_zip_reader_init_file(z.get(), f.c_str(), 0)) open.push_back(std::move(z));
    }
    const std::string part = to + ".part";
    mz_zip_archive out{};
    if (!mz_zip_writer_init_file(&out, part.c_str(), 0)) return false;
    bool ok = true;
    std::vector<unsigned char> bytes;
    for (size_t n = 0; n < s.count && ok; ++n) {
        const auto &p = s.parts[n];
        ok = false;
        for (auto &z : open) {
            for (mz_uint i = 0; i < mz_zip_reader_get_num_files(z.get()) && !ok; ++i) {
                mz_zip_archive_file_stat info{};
                if (!mz_zip_reader_file_stat(z.get(), i, &info) || info.m_crc32 != p.crc || info.m_uncomp_size != p.size) continue;
                bytes.resize(p.size);
                if (!mz_zip_reader_extract_to_mem(z.get(), i, bytes.data(), bytes.size(), 0)) continue;
                const std::string name = std::to_string(n) + "/" + p.name;   // (two sets may have files of one name)
                ok = mz_zip_writer_add_mem(&out, name.c_str(), bytes.data(), bytes.size(), 1);
            }
            if (ok) break;
        }
    }
    ok = mz_zip_writer_finalize_archive(&out) && ok;
    mz_zip_writer_end(&out);
    std::error_code ec;
    if (ok) std::filesystem::rename(std::filesystem::u8path(part), std::filesystem::u8path(to), ec);
    if (!ok || ec) { std::filesystem::remove(std::filesystem::u8path(part), ec); return false; }
    return true;
}

inline std::string module(const Title &t)   // as it lies in the package: the DLL, or the part it is made from (ag_parts.h)
{
    auto file = discovery::checked(parts::capcom(std::string("ag-") + t.id + "-v" + std::to_string(t.version)));
    std::error_code ec;
    return !file.empty() && std::filesystem::is_regular_file(std::filesystem::u8path(file), ec) ? file : "";
}
// A game not tested here is tried by itself before its first match (ag_online.cpp): is this copy the same each time it is
// played the same way? One line in the game's settings folder: the module and the ZIP it was tried with, then why not
// ("": it plays online). false: this copy was not tried yet, or not with this module
inline std::string tried_file(const Title &t) { return paths::cps_settings() + "/" + t.id + "/online.txt"; }
inline std::string tried_key(const Title &t, const std::string &zip)
{
    std::string out;
    for (const auto &file : {module(t), zip}) {
        std::error_code ec;
        const auto at = std::filesystem::u8path(file);
        out += std::to_string(std::filesystem::file_size(at, ec)) + "." + std::to_string(std::filesystem::last_write_time(at, ec).time_since_epoch().count()) + "\t";
    }
    return out;
}
inline bool tried(const Title &t, const std::string &zip, std::string &why)
{
    std::ifstream f(std::filesystem::u8path(tried_file(t)));
    std::string line;
    if (!std::getline(f, line)) return false;
    const std::string key = tried_key(t, zip);
    if (line.compare(0, key.size(), key)) return false;
    why = line.substr(key.size());
    return true;
}
inline void tried_note(const Title &t, const std::string &zip, const std::string &why)
{
    std::ofstream f(std::filesystem::u8path(tried_file(t)), std::ios::trunc);
    f << tried_key(t, zip) << why << "\n";
}
inline std::string entry(const Title &t) { return std::string("ag_") + t.id + "_run_v" + std::to_string(t.version); }

inline constexpr const char *no_runtime = "Arcade Games runtime";
// What is needed, as it stands after "It needs the ..."
inline std::string need(const Title &t, Result result, const Lacks &why = {}, const std::string &path = "")
{
    const auto &s = why.set ? *why.set : t.sets[0];
    const std::string zip = path.empty() ? std::string(t.sets[0].name) + ".zip" : path.substr(path.find_last_of("/\\") + 1);
    switch (result) {
    case Result::ready: return module(t).empty() ? no_runtime : "";
    case Result::incomplete:
        if (*s.parent && !why.parent_there && why.part) return std::string("ZIP ") + s.parent + ".zip too, the main version of this game";
        return std::string("complete ") + s.revision + " ZIP" + (why.part && *why.part->name ? std::string(" (") + why.part->name + " is not in it)" : "");
    case Result::other: {
        std::string text = "release this launcher plays: ";
        for (size_t i = 0; i < t.count && i < 3; ++i) text += std::string(i ? ", " : "") + t.sets[i].name + ".zip (" + t.sets[i].revision + ")";
        return text;
    }
    case Result::unavailable: return "accessible " + zip;
    default: return "undamaged " + zip;
    }
}
}
