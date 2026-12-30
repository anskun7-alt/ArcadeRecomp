// Standalone C++17 policy test. No game files, launcher or existing workspace needed.
// g++ -std=c++17 scripts/test_discovery.cpp -o test_discovery
#include "../neogeo-launcher/src/ag_discovery.h"
#include <cassert>
#include <chrono>
#include <fstream>
#include <iostream>

int main()
{
    namespace d = ag::discovery;
    namespace fs = std::filesystem;
    const auto tmp = fs::temp_directory_path() /
        ("ag-discovery-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(tmp)) return 1;
    const auto app = tmp / "version 3" / "Launcher";
    const auto games = (app / "games").generic_u8string();
    const auto roms = (app / "roms").generic_u8string();
    const auto ext = (tmp / "External Games").generic_u8string();
    const auto old = (tmp / "VeRsIoN 2" / "Launcher" / "games").generic_u8string();

    fs::create_directories(app);
    assert(d::checked(games).empty());
    assert(d::checked(games, true) == games);
    for (const auto &dir : {games, roms, ext, old}) fs::create_directories(fs::u8path(dir));
    auto roots = d::roots(games, roms, {old, ext, games + "/", ext + "/.", ext});
    assert((roots == std::vector<std::string>{games, roms, ext}));
    assert(d::checked("relative").empty());
    assert(d::checked(games + "/../roms").empty());
    for (const auto *name : {"Build","Source","Backups","Design","Releases",".git"}) {
        auto p = games + "/" + name;
        fs::create_directory(fs::u8path(p));
        assert(!d::child(p) && d::checked(p).empty());
    }
    std::ofstream(fs::u8path(old + "/dummy.iso")) << "fixture";
    assert(d::checked(old + "/dummy.iso").empty());
    // The launcher's own folder may have any name on the way to it: not what is below it, and nothing beside it
    static std::string own;
    own = (tmp / "Backup" / "Version 2" / "Launcher").generic_u8string();
    for (const auto &dir : {own + "/runtime", own + "/backup", (tmp / "Backup" / "roms").generic_u8string(), own + "2/games"}) fs::create_directories(fs::u8path(dir));
    assert(d::checked(own + "/runtime").empty());
    d::own_folder = [] { return own; };
    assert(d::checked(own + "/runtime") == own + "/runtime" && d::checked(own) == own);
    assert(d::checked(own + "/games", true) == own + "/games");
    assert(d::checked(own + "/backup").empty() && d::checked(own + "/backup/x.zip").empty());
    assert(d::checked((tmp / "Backup" / "roms").generic_u8string()).empty() && d::checked(own + "2/games").empty());
    assert(d::checked(own + "/../../roms").empty() && d::checked(old + "/dummy.iso").empty() && d::checked(roms) == roms);
    std::error_code ec;
    fs::create_directory_symlink(fs::u8path(old), app / "games" / "portal", ec);
    if (!ec) {
        assert(!d::child(games + "/portal"));
        assert(d::checked(games + "/portal/dummy.iso").empty());
    } else std::cerr << "Link test skipped: " << ec.message() << "\n";
    fs::remove_all(tmp);
    std::cout << "Discovery policy passed\n";
}
