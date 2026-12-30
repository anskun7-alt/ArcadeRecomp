// SPDX-License-Identifier: GPL-3.0-only
// No game data. Build in C++17 with the same miniz object the launcher uses.
#include "ag_cps_pilot.h"
#include "ag_cps_match.h"
#include <cassert>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace ag::pilot;
static std::string root;
extern "C" const char *plat_exe_dir(void) { return root.c_str(); }
// Nothing is packed here: a Capcom part is the DLL in runtime (what is packed: scripts/test_parts.sh)
std::string ag::parts::capcom(const std::string &name)
{
    const std::string file = root + "/runtime/" + name + ".dll";
    return fs::exists(fs::u8path(file)) ? file : "";
}
static const char data[] = "tiny fixture";
static const char other[] = "second fixture";
static Part part(const char *bytes, size_t n)
{
    return {static_cast<uint32_t>(n), static_cast<uint32_t>(mz_crc32(0, (const unsigned char *)bytes, n))};
}

static void zip(const std::string &file, const std::vector<std::string> &parts)
{
    fs::remove(fs::u8path(file));
    mz_zip_archive z{};
    assert(mz_zip_writer_init_file(&z, file.c_str(), 0));
    for (size_t i = 0; i < parts.size(); ++i) assert(mz_zip_writer_add_mem(&z, ("sub/" + std::to_string(i)).c_str(), parts[i].data(), parts[i].size(), 0));
    assert(mz_zip_writer_finalize_archive(&z) && mz_zip_writer_end(&z));
}
// Two releases of one game that share a file: whole sets, a split set with its parent beside it, all in one ZIP, another release
static void releases()
{
    const std::string usa = "usa program", world = "world program", shared = "shared picture", japan = "japan program";
    auto of = [](const std::string &s, const char *name) { auto p = part(s.data(), s.size()); p.name = name; return p; };
    const Part u[] = {of(usa, "u.03"), of(shared, "s.13")}, w[] = {of(world, "w.03"), of(shared, "s.13")};
    const Set sets[] = {{"gameu", "USA 1", "game", u, 2}, {"game", "World 1", "", w, 2}};
    const Title t{"game1", "USA 1", 1, sets, 2};
    const std::string dir = root + "/two releases";
    fs::create_directory(dir);
    auto is = [&](const std::string &file, Lacks *why = nullptr) { return ag::pilot::validate(dir + "/" + file, t, why); };
    Lacks why;
    zip(dir + "/gameu.zip", {usa});
    assert(is("gameu.zip", &why) == Result::incomplete && why.set == &sets[0] && why.part == &u[1] && !why.parent_there);
    assert(need(t, Result::incomplete, why, dir + "/gameu.zip") == "ZIP game.zip too, the main version of this game");
    zip(dir + "/game.zip", {shared, world});
    assert(is("gameu.zip") == Result::ready && is("game.zip") == Result::ready);
    zip(dir + "/game.zip", {world});
    assert(is("game.zip", &why) == Result::incomplete && why.set == &sets[1]);
    assert(need(t, Result::incomplete, why, dir + "/game.zip") == "complete World 1 ZIP (s.13 is not in it)");
    assert(is("gameu.zip", &why) == Result::incomplete && why.parent_there);
    // Its files in two folders: joined into one whole ZIP, and not when one is nowhere
    const std::string apart = root + "/two releases/far.bin", whole = dir + "/whole.zip";
    zip(apart, {shared, japan});
    fs::remove(fs::u8path(dir + "/game.zip"));
    assert(join(sets[0], {dir + "/gameu.zip", apart}, whole) && is("whole.zip") == Result::ready);
    assert(!join(sets[1], {dir + "/gameu.zip", apart}, dir + "/no.zip") && !fs::exists(fs::u8path(dir + "/no.zip")) && !fs::exists(fs::u8path(dir + "/no.zip.part")));
    fs::remove(fs::u8path(whole));
    zip(dir + "/game.zip", {shared, japan});    // the parent of this collection is another release: it still has the shared file
    assert(is("gameu.zip") == Result::ready);
    assert(is("game.zip", &why) == Result::incomplete && why.part == &w[0]);
    zip(dir + "/any name.zip", {japan, "x"});
    assert(is("any name.zip") == Result::other);
    assert(need(t, Result::other) == "release this launcher plays: gameu.zip (USA 1), game.zip (World 1)");
    zip(dir + "/any name.zip", {japan, world, usa, shared});    // a merged set
    assert(is("any name.zip") == Result::ready);
    // Every title of the list: its own first file, and found by its sets' names
    for (const auto &one : titles) {
        assert(one.count && find(one.id) == &one && named("/x/" + std::string(one.sets[0].name) + ".zip"));
        for (size_t i = 0; i < one.count; ++i) assert(one.sets[i].count > 5);
    }
    assert(named("C:/games/SFA3U.ZIP") == find("sfa3") && named("a/punisher.zip") == find("punisher") && named("a/19xx.zip") == find("x19xx"));
    assert(!named("a/unknown.zip") && !named("a/.zip") && find("vsav_definitive")->second && named("a/vsavj.zip") == find("vampire_savior"));
}

// Only the words of a match get to a game, and only when each is what it should be
static void test_match()
{
    auto takes = [](std::vector<const char *> w) { std::vector<std::string> out; return match_words((int)w.size(), w.data(), out) && out.size() == w.size(); };
    const char *service = "https://a-b.example.workers.dev";
    assert(takes({"--host", "7845"}) && takes({"--join", "K7QM2X"}) && takes({"--join", "ARCADE", "--net-service", "http://127.0.0.1:50123", "--net-relay", "off"}));
    assert(takes({"--host", "7845", "--net-list", "--net-service", service, "--net-forward", "off", "--net-name", "Ali B#7K2Q", "--features", "online_players=2,-online_unlisted"}));
    assert(!takes({}) && !takes({"--net-forward", "on"}) && !takes({"--host"}) && !takes({"--host", "80"}) && !takes({"--host", "70000"}) && !takes({"--host", "7845x"}));
    assert(!takes({"--host", "7845", "--join", "K7QM2X"}) && !takes({"--host", "7845", "--host", "7846"}) && !takes({"--join", "--host"}) && !takes({"--join", "a b;c"}));
    assert(!takes({"--host", "7845", "--rom", "x.zip"}) && !takes({"--host", "7845", "--features", "online_players=0,unlock_all"}) && !takes({"--host", "7845", "--features", "online_players=9"}));
    assert(!takes({"--host", "7845", "--net-service", "file:///c:/x"}) && !takes({"--host", "7845", "--net-service", "https://a b"}) && !takes({"--host", "7845", "--net-name", "--rom"}));
    assert(!takes({"--host", "7845", "--net-name", "a\nb"}) && !takes({"--host", "7845", "--net-relay", "only"}) && !takes({"--host", "7845", "--continue"}));
    for (const auto &t : titles) assert(!t.online || !t.second);
    assert(find("dino")->online && !find("dinoj")->online);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    root = fs::absolute(argv[1]).generic_u8string();
    assert(fs::create_directory(root));
    const std::string file = root + "/test ZIP.ZIP";
    mz_zip_archive z{};
    assert(mz_zip_writer_init_file(&z, file.c_str(), 0));
    assert(mz_zip_writer_add_mem(&z, "test/a", data, sizeof data, 0));
    assert(mz_zip_writer_add_mem(&z, "test/b", other, sizeof other, 6));
    assert(mz_zip_writer_add_mem(&z, "dino.exe", "ignored", 7, 0));
    assert(mz_zip_writer_finalize_archive(&z));
    assert(mz_zip_writer_end(&z));
    Part expected[] = {part(other, sizeof other), part(data, sizeof data)};
    auto validate = [](const std::string &path, const Part *parts, size_t n) {
        Zips zips;
        const auto opened = zips.add(path);
        return opened == Result::ready ? ag::pilot::validate(zips, parts, n) : opened;
    };
    // Each title by itself: a good ZIP of other files is not a complete set of either
    const Set only[] = {{"fixture", "Test 1", "", expected, 2}};
    const Title fixture{"fixture", "Test 1", 1, only, 1};
    assert(ag::pilot::validate(file, fixture) == Result::ready);
    const auto *dino = find("dino"), *ffight = find("ffight");
    assert(dino && ffight && dino->sets[0].count == 16 && ffight->sets[0].count == 12 && !dino->program && !ffight->program);
    assert(!find("ffightj") && !find("") && !find("../dino") && !find("fixture"));
    assert(need(*dino, ag::pilot::validate(file, *dino)) == "release this launcher plays: dino.zip (World 930201)");
    assert(need(*ffight, Result::incomplete) == "complete World, set 1 ZIP");
    assert(need(*ffight, Result::unavailable) == "accessible ffight.zip" && need(*dino, Result::corrupt) == "undamaged dino.zip");
    assert(entry(*dino) == "ag_dino_run_v1" && entry(*ffight) == "ag_ffight_run_v1");
    assert(!fs::exists(root + "/dino.exe"));
    ++expected[1].size;
    assert(validate(file, expected, 2) == Result::incomplete);
    --expected[1].size;
    expected[1].crc ^= 1;
    assert(validate(file, expected, 2) == Result::incomplete);
    expected[1].crc ^= 1;
    assert(validate(root + "/missing.zip", expected, 2) == Result::unavailable);
    assert(validate(root + "/version 2/blocked.zip", expected, 2) == Result::unavailable);
    assert(module(*dino).empty() && module(*ffight).empty());
    assert(need(*ffight, Result::ready) == "Arcade Games runtime");
    fs::create_directory(root + "/runtime");
    std::ofstream(root + "/runtime/ag-dino-v1.dll") << "presence test only";
    // One title's module does not make the other one ready
    assert(!module(*dino).empty() && module(*ffight).empty());
    std::ofstream(root + "/runtime/ag-ffight-v1.dll") << "presence test only";
    assert(need(*ffight, Result::ready).empty());
#ifndef _WIN32
    fs::create_symlink(file, root + "/alias.zip");
    assert(validate(root + "/alias.zip", expected, 2) == Result::unavailable);
#endif
    // Preserve the directory checksum and change the stored payload.
    std::ifstream in(file, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)), {});
    in.close();
    auto at = bytes.find(data);
    assert(at != std::string::npos);
    bytes[at] ^= 1;
    std::ofstream(file, std::ios::binary) << bytes;
    assert(validate(file, expected, 2) == Result::corrupt);
    std::ofstream(file) << "not an archive";
    assert(validate(file, expected, 2) == Result::corrupt);
    releases();
    test_match();
    std::cout << "PASS: ZIP content, completeness, corruption, every title, releases, split sets, module paths, isolation\n";
}
