// SPDX-License-Identifier: GPL-3.0-only
// Automatic preparation (04A.1-F): what the index keeps, and when it must not be believed. No game data.
#include "ag_prepare.h"
#include <cassert>
#include <iostream>

namespace fs = std::filesystem;
using namespace ag::prepare;
using ag::pilot::Part;
using ag::pilot::Set;
static std::string root;
extern "C" const char *plat_exe_dir(void) { return root.c_str(); }
// Nothing is packed here: a Capcom part is the DLL in runtime (what is packed: scripts/test_parts.sh)
std::string ag::parts::capcom(const std::string &name)
{
    const std::string file = root + "/runtime/" + name + ".dll";
    return fs::exists(fs::u8path(file)) ? file : "";
}
extern "C" const char *plat_exe_path(void) { static std::string exe; exe = root + "/launcher.exe"; return exe.c_str(); }

static const std::string one = "tiny fixture", two = "second fixture", bad = "tiny fixturf";
static Part part(const std::string &s) { return {uint32_t(s.size()), uint32_t(mz_crc32(0, (const unsigned char *)s.data(), s.size()))}; }
static void put(const std::string &file, const std::string &text) { std::ofstream(fs::u8path(file), std::ios::binary) << text; }
static void zip(const std::string &file, const std::vector<std::string> &parts)
{
    fs::remove(fs::u8path(file));
    mz_zip_archive z{};
    assert(mz_zip_writer_init_file(&z, file.c_str(), 0));
    for (size_t i = 0; i < parts.size(); ++i) assert(mz_zip_writer_add_mem(&z, std::to_string(i).c_str(), parts[i].data(), parts[i].size(), 0));
    assert(mz_zip_writer_finalize_archive(&z) && mz_zip_writer_end(&z));
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    root = fs::absolute(argv[1]).generic_u8string();
    fs::create_directories(fs::u8path(root + "/runtime"));
    fs::create_directories(fs::u8path(root + "/my games"));
    put(root + "/launcher.exe", "launcher 1");
    const std::string a = root + "/my games/fixture.zip", b = root + "/my games/another name.zip", file = root + "/cache/ready.tsv";
    const std::string dll = root + "/runtime/ag-fixture-v1.dll";
    const Part parts[] = {part(one), part(two)}, other_parts[] = {part(one), part(bad)};
    const Set own[] = {{"fixture", "World 1", "", parts, 2}}, others[] = {{"fixture", "World 1", "", other_parts, 2}}, split[] = {{"fixture", "World 1", "parent", parts, 2}};
    const Title game{"fixture", "World 1", 1, own, 1}, newer{"fixture", "World 1", 1, others, 1}, revised{"fixture", "World 2", 1, own, 1}, half{"fixture", "World 1", 1, split, 1};
    int started = 0;
    bool loads = true, closing = false;
    auto starts = [&](const Title &) { ++started; return loads; };
    auto stop = [&]() { return closing; };
    auto ask = [&](Index &i, const std::vector<std::string> &copies, bool look, const Title &t) { i.begin(); return prepare(t, copies, i, look, starts, stop); };
    auto again = [&](Index &i) { assert(i.save(file)); Index n; n.load(file); return n; };   // the launcher closed and started
    Index index;
    index.load(file);
    assert(index.size() == 0);

    // Nothing known: said to be checked still, and nothing is opened as a game before the window is there
    zip(a, {one, two});
    put(dll, "module 1");
    auto r = ask(index, {a}, false, game);
    assert(!r.checked && r.path == a && !started);
    // Checked once, in the background; known after a restart without loading the module again
    r = ask(index, {a}, true, game);
    assert(r.checked && r.need.empty() && r.path == a && started == 1);
    index = again(index);
    r = ask(index, {a}, false, game);
    assert(r.checked && r.need.empty() && started == 1);

    // Other content: another file, and the same size and date with another part in it
    const auto date = fs::last_write_time(fs::u8path(a));
    const auto size = fs::file_size(fs::u8path(a));
    zip(a, {bad, two});
    fs::last_write_time(fs::u8path(a), date);
    assert(fs::file_size(fs::u8path(a)) == size);
    assert(!ask(index, {a}, false, game).checked);
    r = ask(index, {a}, true, game);
    assert(r.checked && r.need == "complete World 1 ZIP");
    // A bad answer is not kept: put right, it is ready at the next look
    assert(!ask(index, {a}, false, game).checked);
    zip(a, {one, two});
    assert(ask(index, {a}, true, game).need.empty() && started == 1);

    // Another catalog entry or another revision of the game: not known
    assert(!ask(index, {a}, false, newer).checked && !ask(index, {a}, false, revised).checked);
    assert(!ask(index, {a}, true, newer).need.empty());

    // Another runtime: the module, a DLL beside it, the launcher. Each loads it once more, and once only
    for (const auto &f : {dll, root + "/runtime/SDL3.dll", root + "/launcher.exe"}) {
        const int before = started;
        put(f, "a longer, newer file " + f);
        assert(!ask(index, {a}, false, game).checked && started == before);
        assert(ask(index, {a}, true, game).need.empty() && started == before + 1);
        index = again(index);
        assert(ask(index, {a}, true, game).need.empty() && started == before + 1);
    }
    // A module that does not load is no Ready game, and is tried again each time
    put(dll, "module 3, damaged");
    loads = false;
    const int before = started;
    for (int n = 1; n <= 2; ++n) {
        r = ask(index, {a}, true, game);
        assert(r.checked && r.need == ag::pilot::no_runtime && started == before + n);
        index = again(index);
        assert(!ask(index, {a}, false, game).checked);
    }
    loads = true;
    assert(ask(index, {a}, true, game).need.empty());
    fs::remove(fs::u8path(dll));
    r = ask(index, {a}, false, game);   // (a module that is gone is seen at once)
    assert(r.checked && r.need == ag::pilot::no_runtime);
    put(dll, "module 4");

    // Copies: one entry, the first complete one, and it stays that one
    index.clear();
    zip(a, {one});
    zip(b, {one, two});
    r = ask(index, {a, b}, true, game);
    assert(r.path == b && r.need.empty());
    zip(a, {one, two});
    assert(ask(index, {a, b}, true, game).path == b);
    index.clear();
    assert(ask(index, {a, b}, true, game).path == a);
    fs::remove(fs::u8path(b));
    assert(ask(index, {b, a}, true, game).path == a);
    r = ask(index, {b}, true, game);
    assert(r.checked && r.need == "accessible another name.zip");
    assert(identity(game) == "fixture@World 1" && identity(game) != identity(revised));

    // What is not there any more is forgotten; clear (Rescan) forgets all, also in the file
    ask(index, {a}, true, game);
    index.end();
    assert(index.size() == 2);
    index.begin();
    index.end();
    assert(index.size() == 0);
    ask(index, {a}, true, game);
    index = again(index);
    assert(index.size() == 2);
    index.clear();
    index = again(index);
    assert(index.size() == 0);

    // A split set counts for its parent's ZIP too: changed or gone there, it is looked at again
    index.clear();
    zip(a, {one});
    assert(ask(index, {a}, true, half).need == "ZIP parent.zip too, the main version of this game");
    zip(root + "/my games/parent.zip", {two});
    assert(ask(index, {a}, true, half).need.empty() && ask(index, {a}, false, half).checked);
    zip(root + "/my games/parent.zip", {bad});
    assert(!ask(index, {a}, false, half).checked && !ask(index, {a}, true, half).need.empty());
    fs::remove(fs::u8path(root + "/my games/parent.zip"));
    index.clear();
    zip(a, {one, two});

    // Closing the launcher: not known, instead of a wrong answer
    closing = true;
    assert(!ask(index, {a}, true, game).checked);
    closing = false;

    // The index is not proof: a file that keeps every mark but is damaged inside is still refused by the check before a start
    ask(index, {a}, true, game);
    std::ifstream in(fs::u8path(a), std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)), {});
    in.close();
    const auto when = fs::last_write_time(fs::u8path(a));
    bytes[bytes.find(one)] ^= 1;
    put(a, bytes);
    fs::last_write_time(fs::u8path(a), when);
    assert(ask(index, {a}, false, game).need.empty());
    assert(ag::pilot::validate(a, game) == Result::corrupt);
    index.clear();   // (what the launcher does when the worker refuses it)
    assert(ask(index, {a}, true, game).need == "undamaged fixture.zip");

    // An index of another version, cut off or with other things in it is empty; the launcher checks again
    zip(a, {one, two});
    ask(index, {a}, true, game);
    assert(index.save(file));
    std::ifstream saved(fs::u8path(file), std::ios::binary);
    const std::string good((std::istreambuf_iterator<char>(saved)), {});
    saved.close();
    for (const auto &text : {std::string("arcade-games-ready 2") + good.substr(20), good.substr(0, 60), good + "game\tx\t00\n", std::string("\0\0\0", 3), std::string()}) {
        put(file, text);
        Index n;
        n.load(file);
        assert(!ask(n, {a}, false, game).checked);
    }
    // Nowhere to save it: said, nothing else happens
    Index n;
    ask(n, {a}, true, game);
    put(root + "/a file", "x");
    assert(!n.save(root + "/a file/ready.tsv") && ask(n, {a}, false, game).checked);
    std::cout << "PASS: automatic preparation: index, changes of file, catalog and runtime, copies, damage, closing\n";
}
