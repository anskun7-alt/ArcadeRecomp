#pragma once
// Arcade Games library policy. No directory creation or settings writes.
// Re-evaluate saved entries on every scan; never turn a stale path into a new root.
#include <exception>
#include <filesystem>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ag::discovery {
namespace fs = std::filesystem;
inline std::string fold(std::string name)
{
    for (char &c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return name;
}
inline std::string key(const std::string &path)
{
#ifdef _WIN32
    return fold(path);
#else
    return path;
#endif
}

inline bool reserved(const std::string &name)
{
    const auto n = fold(name);
    return n == "version 2" || n == "version2" || n == "version-2" ||
           n == "build" || n == "backups" || n == "backup" || n == "releases" ||
           n == "source" || n == "design" || n == ".git";
}

// The launcher's own folder, for a launcher that has said where it is (a function: it is asked, never kept). A player may well have
// unpacked it below a folder named Backup or Build: the names on the way to it are not looked at, only those below it.
inline std::string (*own_folder)() = nullptr;
inline size_t own_names(const fs::path &path)
{
    if (!own_folder) return 0;
    const auto own = fs::u8path(own_folder()).lexically_normal();
    if (key(own.root_path().generic_u8string()) != key(path.root_path().generic_u8string())) return 0;
    size_t names = 0;
    const auto on = path.relative_path();
    auto its = on.begin();
    for (const auto &part : own.relative_path()) {
        if (part.empty()) continue; // (a slash at the end)
        if (its == on.end() || key(its->u8string()) != key(part.u8string())) return 0;
        ++its;
        ++names;
    }
    return names;
}

// Never descend through a symbolic link or Windows directory junction.
// Only the final games folder or its welcome file may be missing at startup.
inline bool plain(const fs::path &p, bool mayCreate = false)
{
#ifdef _WIN32
    const DWORD a = GetFileAttributesW(p.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return mayCreate && GetLastError() == ERROR_FILE_NOT_FOUND;
    return !(a & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    std::error_code ec;
    const auto st = fs::symlink_status(p, ec);
    return (!ec && !fs::is_symlink(st) && fs::exists(st)) ||
           (mayCreate && ec == std::errc::no_such_file_or_directory);
#endif
}

// Fast path for one entry in a directory whose ancestors have already been checked.
inline bool child(const std::string &p)
{
    const auto name = p.substr(p.find_last_of("/\\") + 1);
    if (name.empty() || name.front() == '.' || reserved(name)) return false;
    try { return plain(fs::u8path(p)); }
    catch (const std::exception &) { return false; }
}

inline std::string checked(const std::string &raw, bool mayCreate = false)
{
    try {
        if (raw.empty() || raw.find('\0') != std::string::npos) return {};
        auto path = fs::u8path(raw);
        if (!path.is_absolute()) return {};
        while (path != path.root_path() && !path.has_filename()) path = path.parent_path();
        if (path == path.root_path()) return {};
        // Reject traversal before normalizing. Check names before even probing a protected folder.
        const size_t own = own_names(path);
        size_t at = 0;
        for (const auto &part : path.relative_path()) {
            const auto n = part.u8string();
            if (n == ".." || (at++ >= own && reserved(n))) return {};
#ifdef _WIN32
            if (!n.empty() && n != "." && (n.back() == '.' || n.back() == ' ' || n.find(':') != std::string::npos)) return {};
#endif
        }
        path = path.lexically_normal();
        while (path != path.root_path() && !path.has_filename()) path = path.parent_path();
        if (path == path.root_path()) return {};
        auto prefix = path.root_path();
        at = 0;
        for (const auto &part : path.relative_path()) {
            prefix /= part;
            const bool mine = at++ < own;
            if (!plain(prefix, mayCreate && prefix == path)) return {};
#ifdef _WIN32
            // An 8.3 alias must not bypass the protected-directory check.
            if (part.native().find(L'~') != std::wstring::npos) {
                wchar_t full[1024];
                DWORD count = GetLongPathNameW(prefix.c_str(), full, 1024);
                if (!count || count >= 1024 || (!mine && reserved(fs::path(full).filename().u8string()))) return {};
            }
#endif
        }
        return path.generic_u8string();
    } catch (const std::exception &) { return {}; }
}

inline bool append(std::vector<std::string> &out, const std::string &p)
{
    if (p.empty()) return false;
    const auto k = key(p);
    for (const auto &d : out) if (key(d) == k) return false;
    out.push_back(p);
    return true;
}

// Built-ins are derived at runtime, never inserted into the user's saved folder list.
inline std::vector<std::string> roots(const std::string &games, const std::string &roms,
                                      const std::vector<std::string> &saved)
{
    std::vector<std::string> out;
    append(out, checked(games));
    append(out, checked(roms));
    for (const auto &d : saved) append(out, checked(d));
    return out;
}
}
