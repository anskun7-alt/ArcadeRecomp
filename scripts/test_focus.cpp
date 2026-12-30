// SPDX-License-Identifier: GPL-3.0-only
// The ways over a page with a controller and the arrow keys (ag_focus.h): on pages made up here, and on real ones, which
// the launcher writes with NGL_GUI_TEST_SPOTS=file: can everything on them be reached, and is there always a way back?
//   test_focus [file ...]
#include "ag_focus.h"
#include <cstdio>
#include <fstream>
#include <map>
#include <queue>
#include <set>
#include <sstream>
using namespace ag::focus;

alignas(ImGuiIO) static char io_place[sizeof(ImGuiIO)];
ImGuiIO &ImGui::GetIO() { return *reinterpret_cast<ImGuiIO *>(io_place); }   // (nothing is drawn here)

static int bad = 0, checked = 0;
#define CHECK(x) (checked++, (x) ? (void)0 : (void)(bad++, printf("line %d: not so: %s\n", __LINE__, #x)))

struct Sheet {
    std::string title;
    std::vector<Spot> spots;
    int sel = -1, first = 0, end = 0;
    struct R { bool can = true; Edge e; };
    std::vector<R> rows;
    std::vector<std::vector<int>> lines;        // the games' tiles
};
struct Here {
    Place focus, left;
    int sel;
    std::string text() const { auto t = [](const Place &p) { return p.on ? std::to_string(p.part) + p.name : std::string("-"); }; return t(focus) + "|" + t(left) + "|" + (focus.on ? "" : std::to_string(sel)); }
};
// one key: what the page moves by itself is done as gui.cpp (games_page) and neoui.cpp (move_sel) do it
static Went press(const Sheet &p, Here &h, int dx, int dy, bool held = false)
{
    const Edge e = h.sel >= 0 && h.sel < (int)p.rows.size() ? p.rows[(size_t)h.sel].e : Edge();
    const Went w = go(p.spots, h.focus, h.left, h.sel, p.first, p.end, e, dx, dy, held, [&](int i) { return i < (int)p.rows.size() && p.rows[(size_t)i].can; });
    if (w != OWN_WAY) return w;
    if (!p.lines.empty()) {
        if (dx) { h.sel = std::clamp(h.sel + dx, 0, (int)p.rows.size() - 1); return w; }
        for (int l = 0; l < (int)p.lines.size(); l++) for (int c = 0; c < (int)p.lines[(size_t)l].size(); c++)
            if (p.lines[(size_t)l][(size_t)c] == h.sel) {
                const auto &to = p.lines[(size_t)std::clamp(l + dy, 0, (int)p.lines.size() - 1)];
                h.sel = to[(size_t)std::min(c, (int)to.size() - 1)];
                return w;
            }
        return w;
    }
    const int n = (int)p.rows.size();
    if (dy && n) for (int k = 1; k <= n; k++) if (const int i = ((h.sel + dy * k) % n + n) % n; p.rows[(size_t)i].can) { h.sel = i; break; }
    return w;
}
static int walk(const Sheet &p)
{
    struct Seen { Here h; int from, presses; };
    std::vector<Seen> all;
    std::map<std::string, int> known;
    std::vector<std::vector<int>> back;         // who gets here with one press
    std::queue<int> todo;
    auto add = [&](const Here &h, int from) {
        const auto [it, fresh] = known.emplace(h.text(), (int)all.size());
        if (fresh) { all.push_back({ h, from, from < 0 ? 0 : all[(size_t)from].presses + 1 }); back.emplace_back(); todo.push(it->second); }
        if (from >= 0) back[(size_t)it->second].push_back(from);
    };
    add({ {}, {}, p.sel }, -1);
    std::set<std::string> on;
    std::set<int> rows;
    int most = 0;
    while (!todo.empty()) {
        const int i = todo.front();
        todo.pop();
        const Here h = all[(size_t)i].h;
        if (h.focus.on) on.insert(std::to_string(h.focus.part) + h.focus.name); else rows.insert(h.sel);
        for (const auto [dx, dy] : { std::pair<int, int>{ -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } }) { Here to = h; press(p, to, dx, dy); add(to, i); }
        if (p.lines.empty() || h.focus.on) most = std::max(most, all[(size_t)i].presses);
    }
    int wrong = 0;
    for (const auto &s : p.spots) if (!(s.is & AREA) && !(s.row >= 0 ? rows.count(s.row) : on.count(std::to_string(s.part) + s.name))) { printf("  not reached: %s (part %d, row %d)\n", s.name.c_str(), s.part, s.row); wrong++; }
    for (int i = p.first; i < p.end; i++) if (p.rows[(size_t)i].can && !rows.count(i)) { printf("  not reached: row %d\n", i); wrong++; }
    for (size_t i = 0; i < p.spots.size(); i++) for (size_t k = i + 1; k < p.spots.size(); k++)
        if (p.spots[i].part == p.spots[k].part && p.spots[i].name == p.spots[k].name && p.spots[i].row == p.spots[k].row && !((p.spots[i].is | p.spots[k].is) & AREA)) { printf("  two are called %s\n", p.spots[i].name.c_str()); wrong++; }
    // from everywhere back to the start: with the arrows alone
    std::vector<bool> home(all.size());
    for (const auto &k : known) if (!all[(size_t)k.second].h.focus.on && (p.sel < 0 || all[(size_t)k.second].h.sel == p.sel)) { home[(size_t)k.second] = true; todo.push(k.second); }
    while (!todo.empty()) { const int i = todo.front(); todo.pop(); for (int b : back[(size_t)i]) if (!home[(size_t)b]) { home[(size_t)b] = true; todo.push(b); } }
    int lost = 0;
    const bool can_be = p.end > p.first || std::any_of(p.spots.begin(), p.spots.end(), [](const Spot &s) { return s.row >= 0; });   // (a page with buttons alone has no chosen row to go back to)
    if (can_be) for (size_t i = 0; i < all.size(); i++) if (!home[i]) { if (!lost++) printf("  no way back from %s\n", all[i].h.text().c_str()); }
    printf("%s %s: %zu things, %d rows, %d presses at most\n", wrong || lost ? "BAD" : "ok ", p.title.c_str(), p.spots.size(), p.end - p.first, most);
    return wrong + lost;
}
static bool read(const char *file, Sheet &p)
{
    std::ifstream f(file);
    if (!f) return false;
    for (std::string line, what; std::getline(f, line);) {
        std::istringstream in(line);
        in >> what;
        if (what == "page") { std::getline(in >> std::ws, p.title); p.title = std::string(file).substr(std::string(file).find_last_of("/\\") + 1) + " (" + p.title + ")"; }
        else if (what == "list") in >> p.sel >> p.first >> p.end;
        else if (what == "spot") { Spot s; in >> s.a.x >> s.a.y >> s.b.x >> s.b.y >> s.part >> s.row >> s.of >> s.is; std::getline(in >> std::ws, s.name); p.spots.push_back(s); }
        else if (what == "row") { int i; Sheet::R r; in >> i >> r.can >> r.e.first >> r.e.last >> r.e.left >> r.e.right >> r.e.steps >> r.e.opens; p.rows.push_back(r); }
        else if (what == "line") { p.lines.emplace_back(); for (int i; in >> i;) p.lines.back().push_back(i); }
    }
    return !p.spots.empty();
}

static Spot at(float x, float y, float w, float h, int part, const char *name, int row = -1, unsigned is = 0, int of = -1) { return { ImVec2(x, y), ImVec2(x + w, y + h), part, name, row, of, is }; }
/* a library as the launcher draws it: the side menu, the search, a banner with two buttons, three tabs, 2 x 3 tiles and one more */
static Sheet library()
{
    Sheet p;
    p.title = "a library";
    for (int i = 0; i < 4; i++) { static const char *const n[] = { "library", "favorites", "settings", "more" }; p.spots.push_back(at(0, 50.f + i * 40 + (i > 1) * 200, 100, 36, SIDE, n[i], -1, i ? 0 : HOME)); }
    p.spots.push_back(at(300, 10, 200, 30, TOP, "search", -1, TYPES));
    p.spots.push_back(at(520, 10, 80, 30, TOP, "add"));
    p.spots.push_back(at(130, 120, 80, 30, HERO, "play", -1, HOME));
    p.spots.push_back(at(220, 120, 30, 30, HERO, "heart"));
    for (int i = 0; i < 3; i++) { static const char *const n[] = { "all", "neo", "cps" }; p.spots.push_back(at(120.f + i * 60, 170, 50, 26, TABS, n[i], -1, i == 1 ? HOME : 0)); }
    p.spots.push_back(at(560, 170, 40, 26, TABS, "view"));
    p.spots.push_back(at(120, 210, 480, 300, LIST, "", -1, AREA));
    p.sel = 0; p.end = 7;
    p.lines = { { 0, 1, 2 }, { 3, 4, 5 }, { 6 } };
    for (int i = 0; i < 7; i++) { Sheet::R r; r.e = { i < 3, i == 6, i % 3 == 0, false, false, false }; p.rows.push_back(r); }
    return p;
}
int main(int argc, char **argv)
{
    memset(io_place, 0, sizeof io_place);
    {   // the library
        const Sheet p = library();
        Here h{ {}, {}, 1 };
        CHECK(press(p, h, 0, 1) == OWN_WAY && h.sel == 4 && !h.focus.on);
        CHECK(press(p, h, 0, -1) == OWN_WAY && h.sel == 1);
        press(p, h, 0, -1); CHECK(h.focus.on && h.focus.name == "neo" && h.sel == 1);          // up from the tiles: the tab that is shown
        press(p, h, 1, 0); CHECK(h.focus.name == "cps");
        press(p, h, 1, 0); CHECK(h.focus.name == "view");
        press(p, h, 1, 0); CHECK(h.focus.name == "view");                                      // nothing further to the right
        press(p, h, 0, 1); CHECK(!h.focus.on && h.sel == 1);                                   // down again: the same game
        press(p, h, 0, -1); press(p, h, 0, -1); CHECK(h.focus.name == "play");
        press(p, h, 0, -1); CHECK(h.focus.name == "search");
        press(p, h, 0, -1); CHECK(h.focus.name == "search");
        press(p, h, 0, 1); CHECK(h.focus.name == "play");
        press(p, h, -1, 0); CHECK(h.focus.part == SIDE && h.focus.name == "library");
        press(p, h, 0, -1); CHECK(h.focus.name == "more");                                     // round to the other end
        press(p, h, 0, 1); CHECK(h.focus.name == "library");
        press(p, h, 0, -1, true); CHECK(h.focus.name == "library");                            // not while the key is held
        press(p, h, 0, 1); press(p, h, 1, 0); CHECK(h.focus.name == "play");                   // out of the side menu: where one was
        h = { {}, {}, 3 };
        press(p, h, -1, 0); CHECK(h.focus.part == SIDE);
        press(p, h, 1, 0); CHECK(!h.focus.on && h.sel == 3);
        h = { {}, {}, 0 };
        press(p, h, 0, -1, true); CHECK(!h.focus.on && h.sel == 0);                            // a held key stays in the games
        press(p, h, -1, 0, true); CHECK(!h.focus.on && h.sel == 0);
        h = { { true, HERO, "gone", ImVec2() }, {}, 0 };
        press(p, h, 0, 1); CHECK(!h.focus.on || h.focus.name != "gone");
        bad += walk(p) > 0;
    }
    {   // a page of settings: categories, rows of which one is only a heading, a value to change and a page to open
        Sheet p;
        p.title = "settings";
        p.spots = { at(0, 50, 100, 36, SIDE, "settings", -1, HOME), at(500, 10, 80, 30, TOP, "back"), at(120, 60, 100, 36, PARTS, "general", -1, LIVE | HOME), at(120, 100, 100, 36, PARTS, "sound", -1, LIVE), at(240, 60, 340, 160, LIST, "", -1, AREA) };
        p.sel = 1; p.first = 1; p.end = 4;
        p.rows = { { false, {} }, { true, { true, false, true, true, true, false } }, { true, { false, false, true, true, false, true } }, { true, { false, true, true, true, false, false } } };
        Here h{ {}, {}, 1 };
        CHECK(press(p, h, 1, 0) == OWN_WAY && h.sel == 1 && !h.focus.on);                      // its value
        press(p, h, 0, 1); CHECK(h.sel == 2);
        CHECK(press(p, h, 1, 0) == OWN_WAY);                                                   // opens
        press(p, h, -1, 0); CHECK(h.focus.part == PARTS && h.focus.name == "general");
        CHECK(press(p, h, 0, 1) == PRESS && h.focus.name == "sound");                          // shown as soon as one is on it
        press(p, h, 1, 0); CHECK(!h.focus.on && h.sel == 2);
        h = { {}, {}, 1 };
        press(p, h, 0, -1); CHECK(h.focus.name == "back");
        press(p, h, 0, 1); CHECK(!h.focus.on && h.sel == 1);
        h = { {}, {}, 3 };
        press(p, h, 0, 1, true); CHECK(h.sel == 3);
        press(p, h, 0, 1); CHECK(h.sel == 1);                                                  // the end: round to the start
        bad += walk(p) > 0;
    }
    {   // the guide: a list, and beside it the buttons of its chosen row
        Sheet p;
        p.title = "guide";
        p.spots = { at(0, 50, 100, 36, SIDE, "guides", -1, HOME), at(700, 10, 80, 30, TOP, "back"), at(120, 60, 200, 400, LIST, "", -1, AREA), at(350, 120, 100, 34, BODY, "add", -1, HOME), at(460, 120, 100, 34, BODY, "keys") };
        p.sel = 1; p.first = 0; p.end = 4;
        p.rows = { { false, {} }, { true, { true, false, true, true, false, false } }, { true, { false, false, true, true, false, false } }, { true, { false, true, true, true, false, false } } };
        Here h{ {}, {}, 2 };
        press(p, h, 1, 0); CHECK(h.focus.on && h.focus.name == "add" && h.sel == 2);
        press(p, h, 1, 0); CHECK(h.focus.name == "keys");
        press(p, h, -1, 0); CHECK(h.focus.name == "add");
        press(p, h, -1, 0); CHECK(!h.focus.on && h.sel == 2);                                  // back in the list, on the same row
        press(p, h, -1, 0); CHECK(h.focus.part == SIDE);
        press(p, h, 1, 0); CHECK(!h.focus.on && h.sel == 2);
        h = { {}, {}, 1 };
        press(p, h, 0, -1); CHECK(h.focus.name == "back");
        press(p, h, 0, 1); CHECK(h.focus.on ? h.focus.part == BODY : h.sel == 1);
        h = { {}, {}, 2 };
        press(p, h, 1, 0, true); CHECK(!h.focus.on);                                           // not while the key is held
        bad += walk(p) > 0;
    }
    {   // a page with buttons that are rows, one of them with a value
        Sheet p;
        p.title = "buttons";
        p.spots = { at(0, 50, 100, 36, SIDE, "more", -1, HOME), at(200, 100, 100, 30, BODY, "row", 0), at(320, 100, 100, 30, BODY, "row", 1), at(200, 150, 220, 30, BODY, "row", 2, STEPS), at(200, 200, 100, 30, BODY, "cancel") };
        p.sel = 0;
        p.rows = { {}, {}, { true, { false, true, true, true, true, false } } };
        Here h{ {}, {}, 0 };
        press(p, h, 1, 0); CHECK(h.sel == 1);
        press(p, h, 1, 0); CHECK(h.sel == 1 && !h.focus.on);
        press(p, h, 0, 1); CHECK(h.sel == 2);
        CHECK(press(p, h, 1, 0) == OWN_WAY && h.sel == 2);
        press(p, h, 0, 1); CHECK(h.focus.name == "cancel");
        press(p, h, 0, -1); CHECK(!h.focus.on && h.sel == 2);
        bad += walk(p) > 0;
    }
    {   // the drawing: the pointer is on what has the frame, and nowhere else afterwards
        ImGuiIO &io = ImGui::GetIO();
        io.MousePos = ImVec2(5, 5);
        now.keys = now.press = true;
        begin("page", 1, { true, TOP, "two", ImVec2() }, -1);
        CHECK(io.MousePos.x < 0);
        spot(ImVec2(0, 0), ImVec2(10, 10), TOP, "one"); CHECK(io.MousePos.x < 0 && !io.MouseClicked[0]);
        spot(ImVec2(20, 0), ImVec2(30, 10), TOP, "two"); CHECK(io.MousePos.x == 25 && io.MouseClicked[0] && now.here == 1);
        Place place;
        CHECK(!finish(place) && place.on && place.at.x == 25 && io.MousePos.x == 5 && !io.MouseClicked[0] && !now.press);
        begin("page", 1, place, -1);                                                           // "two" is called something else now
        spot(ImVec2(0, 0), ImVec2(10, 10), TOP, "one"); spot(ImVec2(20, 0), ImVec2(30, 10), TOP, "three");
        CHECK(finish(place) && place.on && place.name == "three");
        begin("page", 1, place, 4);                                                            // it is gone, and a row is all there is
        spot(ImVec2(0, 0), ImVec2(10, 10), TOP, "row", 4);
        CHECK(finish(place) && !place.on);
        now.keys = false;                                                                      // the mouse: nothing is changed
        begin("page", 1, place, -1); spot(ImVec2(0, 0), ImVec2(10, 10), TOP, "one");
        CHECK(io.MousePos.x == 5 && !finish(place));
    }
    printf("%d checks, %d wrong\n", checked, bad);
    for (int i = 1; i < argc; i++) { Sheet p; if (read(argv[i], p)) bad += walk(p) > 0; else { printf("BAD %s: nothing in it\n", argv[i]); bad++; } }
    return bad ? 1 : 0;
}
