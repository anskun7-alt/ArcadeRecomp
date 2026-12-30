/* Arcade Games path policy. No filesystem writes, no cached environment values.
 * Windows sets XDG roots in plat_init before any consumer resolves a path.
 * Keep the Alpha 3 storage name until an explicit migration is available. */
#pragma once
#include <stdlib.h>

#define AG_USER "/user"
#define AG_CRASH AG_USER "/crash.txt"
#define AG_STORAGE "/neogeo-launcher"
#define AG_RECOMP "/recomp"
#define AG_STATES "/states"
#define AG_PYTHON "/python/python.exe"
#define AG_TOOLS "/tools"
#define AG_INSTALLED "/../share" AG_STORAGE

typedef enum { AG_CONFIG_ROOT, AG_DATA_ROOT, AG_CACHE_ROOT, AG_TEMP_ROOT } AgRoot;
typedef struct { const char *env, *portable, *fallback; } AgLocation;

static inline AgLocation ag_location(AgRoot root)
{
    static const AgLocation locations[] = {
        { "XDG_CONFIG_HOME", AG_USER "/config", "/.config" },
        { "XDG_DATA_HOME",   AG_USER "/data",   "/.local/share" },
        { "XDG_CACHE_HOME",  AG_USER "/cache",  "/.cache" },
        { "TMP",             AG_USER "/tmp",    "/tmp" }
    };
    return locations[root];
}

/* Two parts so C callers can format directly into their existing buffers.
 * Callers choose whether a missing HOME means /tmp or no default path. */
typedef struct { const char *base, *suffix; } AgPath;
static inline AgPath ag_storage_path(AgRoot root, const char *missing_home)
{
    AgLocation loc = ag_location(root);
    const char *xdg = getenv(loc.env);
    const char *home = getenv("HOME");
    AgPath path = { home && *home ? home : missing_home, loc.fallback };
    if (xdg && *xdg) {
        path.base = xdg;
        path.suffix = "";
    }
    return path;
}

#ifdef __cplusplus
#include <string>
#include "platform.h"
namespace ag::paths {
inline std::string storage(AgRoot root) {
    const auto p = ag_storage_path(root, "/tmp");
    return std::string(p.base) + p.suffix + AG_STORAGE;
}
inline std::string config() { return storage(AG_CONFIG_ROOT); }
inline std::string data()   { return storage(AG_DATA_ROOT); }
inline std::string cache()  { return storage(AG_CACHE_ROOT); }
inline std::string package() { return plat_exe_dir(); }
inline std::string games() { return package() + "/games"; }
inline std::string roms() { return package() + "/roms"; }
inline std::string cps() { return package() + "/cps"; }
inline std::string runtime() { return package() + "/runtime"; }
inline std::string service() { return package() + "/online_service.txt"; }
// A line of that file: the address as it is, or "ag:" and the address mixed up (scripts/service_line.py). That keeps no
// secret: whoever takes the launcher apart finds the address, since the launcher has to call it. It only does not lie about
// in plain words, for anybody's program to copy. What protects the service is the key in the address, which can be changed.
inline std::string service_line(const std::string &line)
{
    if (line.rfind("ag:", 0)) return line;
    auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 16; };
    std::string plain;
    unsigned before = 0x5a;
    for (size_t i = 3; i + 1 < line.size(); i += 2) {
        const int a = digit(line[i]), b = digit(line[i + 1]);
        if (a > 15 || b > 15) return "";
        const unsigned v = (unsigned)(a * 16 + b);
        plain += (char)(v ^ before ^ ((i * 29 + 7) & 0xff));
        before = v;
    }
    return plain;
}
inline std::string python() { return package() + AG_PYTHON; }
inline std::string updater() {
#ifdef _WIN32
    return package() + AG_TOOLS "/update_launcher.py";
#else
    return package() + AG_INSTALLED AG_TOOLS "/update_launcher.py";
#endif
}
inline std::string settings() { return config() + "/launcher.ini"; }
inline std::string game_settings() { return config() + "/games"; }
inline std::string cps_settings() { return config() + "/cps"; }
inline std::string people() { return config() + "/online_people.txt"; }
inline std::string covers() { return config() + "/covers"; }
inline std::string official() { return covers() + "/official"; }
inline std::string artwork() { return config() + "/artwork"; }
inline std::string profile(bool banner, bool draft) {
    return config() + (draft ? "/profile-preview.tmp" : banner ? "/profile-banner.img" : "/profile-avatar.img");
}
inline std::string frame() { return config() + "/profile-frame.txt"; }
inline std::string stats() { return data() + "/stats"; }
inline std::string picture_settings() { return data() + "/picture"; }
inline std::string states() { return data() + AG_STATES; }
inline std::string pictures() { return cache() + "/pictures"; }
inline std::string unpacked() { return cache() + "/unpacked"; }
inline std::string library_ids() { return cache() + "/library_ids.tsv"; }
inline std::string stopped_list() { return cache() + "/stopped.txt"; }
inline std::string library_ready() { return cache() + "/library_ready.tsv"; }
inline std::string recomp() { return cache() + AG_RECOMP; }
inline std::string log() { return cache() + "/launcher.log"; }
inline std::string online_log() { return cache() + "/online_log.txt"; }
inline std::string online_result() { return cache() + "/online_result.txt"; }
inline std::string update_result() { return cache() + "/update-result.txt"; }
inline std::string update_log(int pid) { return cache() + "/update-" + std::to_string(pid) + ".log"; }
}
#endif
