// SPDX-License-Identifier: GPL-3.0-only
// A one-shot child of Arcade Games. No UI SDL2 initialization and no runner
// path or arbitrary port options from a game, ZIP, user setting or network peer.
#include "ag_buttons.h"
#include "ag_cps_pilot.h"
#include "ag_cps_match.h"
#include "settings.h"
#include <shellapi.h>
#include <cstdio>
#include <cstring>

extern "C" int ag_cps_worker(int argc, char **argv)
{
    namespace fs = std::filesystem;
    // check <game>, test <game> <zip>, try <game> <zip> first|again|back (one of a trial's three plays: ag_online.cpp),
    // play <game> <zip> [--fullscreen] [--continue, or the words of a match]; the game is one of the reviewed list
    if (argc < 4) return 2;
    const std::string mode = argv[2];
    const auto *title = ag::pilot::find(argv[3]);
    const bool probe = mode == "check" && argc == 4;
    const bool test = mode == "test" && argc == 5;
    const std::string trial = mode == "try" && argc == 6 ? argv[5] : "";
    bool play = mode == "play" && argc >= 5, full = false, go_on = false;
    std::vector<std::string> match;
    int more = 5;
    if (play && more < argc && !strcmp(argv[more], "--fullscreen")) { full = true; ++more; }
    if (play && more < argc && !strcmp(argv[more], "--continue")) { go_on = true; ++more; }
    if (play && more < argc && (go_on || !title || !ag::pilot::match_words(argc - more, argv + more, match))) play = false;
    if (!title || (!probe && !test && !play && trial != "first" && trial != "again" && trial != "back")) return 2;
    auto fail = [play](int status, const char *message) {
        fprintf(stderr, "Arcade Games: %s\n", message);
        if (play) MessageBoxA(nullptr, message, "Arcade Games", MB_OK | MB_ICONERROR);
        return status;
    };
    // The launcher asks this in the background: a DLL that is missing is an answer, not a Windows message
    if (!play) SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    std::string zip;
    if (!probe) {
        int count = 0;
        auto wide = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!wide || count != argc) { if (wide) LocalFree(wide); return 2; }
        zip = ag::discovery::checked(fs::path(wide[4]).generic_u8string());
        LocalFree(wide);
        ag::pilot::Lacks why;
        if (const auto result = ag::pilot::validate(zip, *title, &why); result != ag::pilot::Result::ready)
            return fail(3, ("This game's file is not complete. It needs the " + ag::pilot::need(*title, result, why, zip) + ". Then choose Rescan.").c_str());
    }
    // A match of a game that was not tested here: this copy is tried first, once, in a window of its own (ag_online.cpp)
    if (!match.empty() && !title->online) {
        std::string why;
        if (!ag::pilot::tried(*title, zip, why)) {
            const char *words[] = { plat_exe_path(), "--ag-online", "cps", title->id, zip.c_str(), "--try", nullptr };
            plat_proc *p = plat_spawn(words, nullptr, PLAT_GAME_WINDOW | PLAT_NO_WINDOW | PLAT_OUT_NULL);
            int code = -1;
            while (p && !plat_poll(p, &code)) Sleep(30);
            plat_free(p);
            if (!ag::pilot::tried(*title, zip, why)) {
                if (code == 0) return 0;   // (the window was closed: no match)
                return fail(9, "The game did not start when it was tried for online play.");
            }
        }
        if (!why.empty()) return fail(9, why.c_str());
    }
    auto dll = ag::pilot::module(*title);
    if (dll.empty()) return fail(4, "Missing Arcade Games pilot runtime.");
    // The library asks this of every game it finds: a packed one is looked through then, and only made when it is played
    if (probe && ag::parts::waits(dll)) {
        if (!ag::parts::whole(dll)) return fail(5, "Cannot load Arcade Games runtime. Unpack the whole Arcade Launcher ZIP again.");
        fprintf(stderr, "Arcade Games: the packed part is whole (%s v%d)\n", title->id, title->version);
        return 0;
    }
    std::string broken;
    if (!ag::parts::open(dll, broken)) return fail(4, broken.c_str());
    // Only allow linked dependencies beside the packaged modules, beside this one or in Windows.
    const auto native = fs::u8path(dll).make_preferred();
    AddDllDirectory(fs::u8path(ag::paths::runtime()).make_preferred().c_str());
    auto module = LoadLibraryExW(native.c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_USER_DIRS | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) {
        fprintf(stderr, "LoadLibraryExW error %lu\n", GetLastError());
        return fail(5, "Cannot load Arcade Games runtime. Check the runtime DLLs.");
    }
    using Run = int (*)(int, char **);
    auto run = reinterpret_cast<Run>(GetProcAddress(module, ag::pilot::entry(*title).c_str()));
    if (!run) return fail(6, "Wrong Arcade Games runtime version.");
    setvbuf(stdout, nullptr, _IONBF, 0);   // (the game writes to the same: its log is whole even when it crashes or is closed)
    fprintf(stderr, "Arcade Games: interpreter module loaded (%s v%d)\n", title->id, title->version);
    if (probe) return 0;

    const std::string keep = ag::paths::cps_settings() + "/" + title->id;
    std::error_code ec;
    fs::create_directories(fs::u8path(keep), ec);
    if (ec) return fail(7, "Cannot create the Arcade Games settings folder.");
    const std::string prefix = keep + (test ? "/test-" : !trial.empty() ? "/try-" + trial + "-" : "/");
    // the player's keys and buttons for all Capcom games; the game's own settings come after them (cps2recomp/port/frontend_sdl.cpp)
    plat_setenv("AG_CPS_BUTTONS", ag::buttons::capcom_files().c_str());
    std::vector<std::string> words = {plat_exe_path(), "--rom", zip, "--eeprom", prefix + "eeprom.bin",
                                      "--settings", prefix + "settings.ini"};
    if (title->second) words.insert(words.end(), {"--rom2", zip});
    if (test) words.insert(words.end(), {"--headless", "--frames", "600", "--mute", "--stats"});
    if (!trial.empty()) {   // (what scripts/online_ready_test.sh plays: made-up controls for two; "back" with frames taken back as in a match)
        const char *other = trial == "again" ? getenv("AG_ONLINE_TEST_TRY") : nullptr;   // test: a game that does not stay the same
        for (const char *old : {"eeprom.bin", "settings.ini"}) fs::remove(fs::u8path(prefix + old), ec);
        plat_setenv("AG_CPS_WALLS", "1");   // (a match has them)
        words.insert(words.end(), {"--headless", "--mute", "--frames", "3000", "--auto", std::string(other ? other : "11") + ":0:2", "--hash-no-picture", "--hash-log", prefix + "sums.txt"});
        if (trial == "back") words.insert(words.end(), {"--rollback-test", "5"});
    }
    if (play && full) words.push_back("--fullscreen");
    words.insert(words.end(), match.begin(), match.end());
    if (play && go_on) words.insert(words.end(), {"--state-load", "0:" + prefix + "auto.bin", "--continue"});
    std::vector<char *> args;
    for (auto &w : words) args.push_back(w.data());
    args.push_back(nullptr);
    // Keep the DLL loaded through process exit: the port owns static objects and callbacks.
    const int ended = run(static_cast<int>(words.size()), args.data());
    // F11 or Alt+Enter in the game: the next game opens as this one was left
    char now[4] = "";
    if (play && GetEnvironmentVariableA("AG_CPS_FULL_NOW", now, sizeof now) == 1) ngl::remember_game_fullscreen(now[0] == '1');
    return ended;
}
