// SPDX-License-Identifier: GPL-3.0-only
// See ag_options.h.
#include "ag_options.h"
#include "ag_parts.h"
#include "ag_paths.h"
#include "neoui.h"
#include "platform.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>

namespace ag::options {
namespace fs = std::filesystem;
namespace {
std::string text(const char *s) { return s ? s : ""; }
std::string lower(std::string s) { for (char &c : s) c = (char)tolower((unsigned char)c); return s; }
std::string one_line(std::string s)
{
    for (char &c : s) if ((unsigned char)c < 32) c = ' ';
    for (size_t i; (i = s.find("  ")) != s.npos;) s.erase(i, 1);
    while (!s.empty() && s.back() == ' ') s.pop_back();
    while (!s.empty() && s.front() == ' ') s.erase(0, 1);
    return s;
}
#include "ag_options_table.inc"
struct Program { const char *machine, *section, *name, *title, *about, *usual; std::vector<Value> values;
                 const char *with_section = "", *with = "", *with_chosen = "", *with_usual = ""; };   // with: another setting it needs as soon as it is chosen
#include "ag_program_options.inc"
const Known *known(const std::string &id)
{
    static const std::map<std::string, const Known *> all = [] { std::map<std::string, const Known *> m; for (const auto &k : table) m[k.id] = &k; return m; }();
    const auto it = all.find(id);
    return it == all.end() ? nullptr : it->second;
}
// A word that the engines use for the same thing in their own ways
std::string value_name(const Value &v)
{
    const std::string l = lower(v.name.empty() ? v.id : v.name);
    if (l == "enabled" || l == "true" || l == "on" || l == "enable" || l == "yes") return "On";
    if (l == "disabled" || l == "false" || l == "off" || l == "disable" || l == "no") return "Off";
    if (l == "auto") return "Automatic";
    if (l == "none") return "None";
    std::string n = v.name.empty() ? v.id : v.name;
    if (v.name.empty() || v.name == v.id) { std::replace(n.begin(), n.end(), '_', ' '); if (!n.empty()) n[0] = (char)toupper((unsigned char)n[0]); }
    return one_line(n);
}
// "Internal resolution (Restart)" -> "Internal resolution", and that it counts from the next start
void later_of(Option &o)
{
    const std::string about = lower(o.about);
    o.later = o.later || about.find("restart") != about.npos || about.find("reload") != about.npos;
    for (const char *w : { "(restart required)", "(requires restart)", "(restart)", "[restart]", "(needs restart)", "(restarts)", "(reboot)", "(requires reboot)" })
        if (const size_t at = lower(o.name).find(w); at != o.name.npos) { o.name.erase(at, strlen(w)); o.later = true; }
    o.name = one_line(o.name);
}
// ---- the files
std::string player_file() { return paths::config() + "/consoles.ini"; }
using Chosen = std::map<std::string, std::map<std::string, std::string>>;   // by machine, then by setting
Chosen read_chosen()
{
    Chosen all;
    std::ifstream f(fs::u8path(player_file()), std::ios::binary);
    std::string in;
    for (std::string l; std::getline(f, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.size() > 2 && l[0] == '[' && l.back() == ']') { in = l.substr(1, l.size() - 2); continue; }
        if (const size_t is = l.find(" = "); is != l.npos && !in.empty() && l[0] != ';') all[in][l.substr(0, is)] = l.substr(is + 3);
    }
    return all;
}
bool write_file(const std::string &file, const std::string &all)   // whole or not at all
{
    std::error_code x;
    fs::create_directories(fs::u8path(file).parent_path(), x);
    const std::string part = file + "." + std::to_string(plat_pid()) + ".part";
    { std::ofstream f(fs::u8path(part), std::ios::binary); f << all; if (!f.flush()) return false; }
    for (int i = 0; i < 20; i++) { if (!plat_rename(part.c_str(), file.c_str())) return true; SDL_Delay(10); }   // (somebody may be reading it at this moment)
    fs::remove(fs::u8path(part), x);
    return false;
}
bool write_chosen(const Chosen &all)
{
    std::string t = "; What was chosen for each console, in AG Settings or in the AG Menu of a game\n";
    for (const auto &[machine, some] : all) if (!some.empty()) {
        t += "\n[" + machine + "]\n";
        for (const auto &[id, value] : some) t += id + " = " + value + "\n";
    }
    return write_file(player_file(), t);
}
std::string library(const machines::Machine &m) { return parts::core(m.file); }
bool libretro(const machines::Machine &m) { return *m.file && !strchr(m.file, '/'); }   // (the Nintendo 64's engine has another plug)
std::string engine_file(const machines::Machine &m) { return paths::cache() + "/consoles/" + m.file + ".txt"; }
std::string stamp(const machines::Machine &m)
{
    std::error_code x;
    const auto size = fs::file_size(fs::u8path(library(m)), x);
    return x ? "" : "3 " + std::to_string((unsigned long long)size) + " " + std::to_string((long long)fs::last_write_time(fs::u8path(library(m)), x).time_since_epoch().count());
}
std::vector<std::string> parts_of(const std::string &l)
{
    std::vector<std::string> p(1);
    for (const char c : l) if (c == '\t') p.emplace_back(); else p.back() += c;
    p.resize(std::max<size_t>(p.size(), 8));
    return p;
}
bool read_engine(const machines::Machine &m, std::vector<Option> *all)
{
    std::ifstream f(fs::u8path(engine_file(m)), std::ios::binary);
    std::string l;
    const std::string now = stamp(m);
    if (now.empty() || !std::getline(f, l) || l != now) return false;
    while (all && std::getline(f, l)) {
        const auto p = parts_of(l);
        if (p[0] == "option") {
            Option o;
            o.id = p[1]; o.usual = p[2]; o.shown = p[3] != "0"; o.group = p[4]; o.name = p[5]; o.about = p[6];
            all->push_back(std::move(o));
        } else if (p[0] == "value" && !all->empty()) all->back().values.push_back({ p[1], p[2] });
    }
    return true;
}
template <class D> void take_values(Option &o, const D &d)
{
    for (int i = 0; i < RETRO_NUM_CORE_OPTION_VALUES_MAX && d.values[i].value; i++) o.values.push_back({ d.values[i].value, text(d.values[i].label) });
    o.usual = text(d.default_value);
    if (!o.values.empty() && std::none_of(o.values.begin(), o.values.end(), [&](const Value &v) { return v.id == o.usual; })) o.usual = o.values[0].id;
}
void take(std::vector<Option> &all, const retro_core_option_definition *d)
{
    for (; d && d->key; d++) {
        Option o;
        o.id = d->key; o.name = one_line(text(d->desc)); o.about = one_line(text(d->info));
        take_values(o, *d);
        if (!o.values.empty()) all.push_back(std::move(o));
    }
}
void take(std::vector<Option> &all, const retro_core_options_v2 *v)
{
    if (!v) return;
    for (const auto *d = v->definitions; d && d->key; d++) {
        Option o;
        for (const auto *c = v->categories; d->category_key && c && c->key; c++) if (!strcmp(c->key, d->category_key)) o.group = one_line(text(c->desc));
        const bool in = !o.group.empty();
        o.id = d->key;
        o.name = one_line(in && d->desc_categorized && *d->desc_categorized ? d->desc_categorized : text(d->desc));
        o.about = one_line(in && d->info_categorized && *d->info_categorized ? d->info_categorized : text(d->info));
        take_values(o, *d);
        if (!o.values.empty()) all.push_back(std::move(o));
    }
}
}

const std::vector<Value> &ours() { return fixed; }

bool Engine::told(unsigned what, const void *data)
{
    std::vector<Option> now;
    switch (what) {
    case RETRO_ENVIRONMENT_SET_VARIABLES:   // "What it is; its own choice|another|another"
        for (auto *v = (const retro_variable *)data; v && v->key; v++) {
            const std::string t = text(v->value);
            const size_t end = t.find(';'), a = end == t.npos ? t.npos : t.find_first_not_of(' ', end + 1);
            if (a == t.npos) continue;
            Option o;
            o.id = v->key; o.name = one_line(t.substr(0, end));
            for (size_t i = a; i <= t.size();) { const size_t z = std::min(t.find('|', i), t.size()); o.values.push_back({ t.substr(i, z - i), "" }); i = z + 1; }
            o.usual = o.values[0].id;
            now.push_back(std::move(o));
        }
        break;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS: take(now, (const retro_core_option_definition *)data); break;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_INTL: take(now, data ? ((const retro_core_options_intl *)data)->us : nullptr); break;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2: take(now, (const retro_core_options_v2 *)data); break;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL: take(now, data ? ((const retro_core_options_v2_intl *)data)->us : nullptr); break;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY:
        if (const auto *d = (const retro_core_option_display *)data; d && d->key) for (auto &o : all) if (o.id == d->key) o.shown = d->visible;
        return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_UPDATE_DISPLAY_CALLBACK: {
        const auto *c = (const retro_core_options_update_display_callback *)data;
        look_again = c ? c->callback : nullptr;
        return true;
    }
    default: return false;
    }
    if (!now.empty()) all = std::move(now);   // (an engine may say it twice: the later one counts)
    return true;
}
std::vector<Option> for_player(const machines::Machine &m, std::vector<Option> all)
{
    std::vector<Option> to;
    for (auto &o : all) {
        const Known *k = known(o.id);
        if ((k && k->how == HIDE) || std::any_of(fixed.begin(), fixed.end(), [&](const Value &v) { return v.id == o.id; }) || o.values.size() < 2) continue;
        if (k && *k->only && !strstr(k->only, (" " + std::string(m.id) + " ").c_str())) continue;
        if (std::any_of(std::begin(hidden_words), std::end(hidden_words), [&](const char *w) { return o.id.find(w) != o.id.npos; }) && !k) continue;
        o.first = k && k->how == FIRST;
        o.plain = k && (o.first || *k->name);
        later_of(o);
        if (k && *k->name) o.name = k->name;
        if (k && *k->about) o.about = k->about;
        for (auto &v : o.values) v.name = value_name(v);
        to.push_back(std::move(o));
    }
    // the first page in the table's order
    std::stable_sort(to.begin(), to.end(), [](const Option &a, const Option &b) { return a.first != b.first ? a.first : a.first && known(a.id) < known(b.id); });
    return to;
}
void remember(const machines::Machine &m, const Engine &e)
{
    if (!libretro(m)) return;
    std::string t = stamp(m) + "\n";
    if (t.size() < 2) return;
    auto words = [](std::initializer_list<std::string> w) { std::string l; for (const auto &x : w) l += (l.empty() ? "" : "\t") + one_line(x); return l + "\n"; };
    for (const auto &o : e.all) {
        t += words({ "option", o.id, o.usual, o.shown ? "1" : "0", o.group, o.name, o.about });
        for (const auto &v : o.values) t += "value\t" + v.id + "\t" + one_line(v.name) + "\n";
    }
    std::ifstream f(fs::u8path(engine_file(m)), std::ios::binary);
    if (std::string(std::istreambuf_iterator<char>(f), {}) == t) return;
    f.close();
    write_file(engine_file(m), t);
}
std::vector<Option> of(const machines::Machine &m)
{
    std::vector<Option> all;
    if (libretro(m)) read_engine(m, &all);
    return for_player(m, std::move(all));
}
bool has(const machines::Machine &m) { return !of(m).empty(); }
bool has(const std::string &machine) { return std::any_of(programs.begin(), programs.end(), [&](const Program &p) { return machine == p.machine; }); }
std::vector<Line> lines(const std::string &machine, bool all)
{
    std::vector<Line> to;
    const Chosen chosen = read_chosen();
    const auto mine = chosen.find(machine);
    for (const auto &p : programs) if (machine == p.machine) {
        const auto v = mine == chosen.end() ? std::map<std::string, std::string>::const_iterator{} : mine->second.find(p.name);
        const bool there = mine != chosen.end() && v != mine->second.end() && std::any_of(p.values.begin(), p.values.end(), [&](const Value &x) { return x.id == v->second; });   // (a file that somebody wrote in)
        if (!there && !all) continue;
        to.push_back({ p.section, p.name, there ? v->second : p.usual });
        if (*p.with) to.push_back({ p.with_section, p.with, there && v->second != p.usual ? p.with_chosen : p.with_usual });
    }
    return to;
}
void settle(const std::string &machine, const std::string &file)
{
    const std::string note = file + ".chosen.txt";     // which settings were written there the last time
    std::set<std::string> before;
    { std::ifstream f(fs::u8path(note), std::ios::binary); for (std::string l; std::getline(f, l);) before.insert(l); }
    std::vector<Line> now = lines(machine);
    std::string written;
    for (const auto &l : now) { written += l.name + "\n"; before.erase(l.name); }
    for (const auto &l : lines(machine, true)) if (before.count(l.name)) now.push_back(l);   // (as usual again)
    if (now.empty()) return;
    std::vector<std::string> all;
    { std::ifstream f(fs::u8path(file), std::ios::binary); for (std::string l; std::getline(f, l);) { if (!l.empty() && l.back() == '\r') l.pop_back(); all.push_back(l); } }
    auto name_of = [](const std::string &l) { const size_t is = l.find('='); return is == l.npos ? std::string() : one_line(l.substr(0, is)); };
    for (const auto &l : now) {
        const std::string head = "[" + l.section + "]", line = l.name + " = " + l.value;
        auto at = std::find_if(all.begin(), all.end(), [&](const std::string &x) { return one_line(x) == head; });
        if (at == all.end()) { if (!all.empty() && !all.back().empty()) all.emplace_back(); all.push_back(head); all.push_back(line); continue; }
        auto end = std::find_if(++at, all.end(), [](const std::string &x) { return !x.empty() && x[0] == '['; });
        const auto old = std::find_if(at, end, [&](const std::string &x) { return name_of(x) == l.name; });
        if (old != end) *old = line; else all.insert(at, line);
    }
    std::string t;
    for (const auto &l : all) t += l + "\n";
    if (write_file(file, t)) write_file(note, written);
}
std::string chosen(const std::string &machine, const std::string &id)
{
    const Chosen all = read_chosen();
    const auto m = all.find(machine);
    if (m == all.end()) return "";
    const auto v = m->second.find(id);
    return v == m->second.end() ? "" : v->second;
}
bool choose(const std::string &machine, const std::string &id, const std::string &value)
{
    Chosen all = read_chosen();
    if (value.empty()) all[machine].erase(id); else all[machine][id] = value;
    return write_chosen(all);
}
bool changed(const std::string &machine) { const Chosen all = read_chosen(); const auto m = all.find(machine); return m != all.end() && !m->second.empty(); }
bool usual(const std::string &machine) { Chosen all = read_chosen(); all.erase(machine); return write_chosen(all); }
bool to_learn(const machines::Machine *one)
{
    return std::any_of(machines::all.begin(), machines::all.end(), [one](const machines::Machine &m) { std::error_code x; return (!one || one == &m) && libretro(m) && fs::exists(fs::u8path(library(m)), x) && !read_engine(m, nullptr); });
}
std::vector<std::string> learn_command() { return { plat_exe_path(), "--ag-core", "options" }; }

// ---- the pages
namespace {
struct Shown {   // what a page works on: read once when it opens, not for every picture of the screen
    std::string machine;
    Live live;
    std::vector<Option> all;
    std::map<std::string, std::string> now;     // what the player has chosen
};
std::string value_of(const Shown &s, const Option &o) { const auto it = s.now.find(o.id); return it == s.now.end() ? o.usual : it->second; }
bool seen(const Shown &s, const Option &o)      // (an engine hides what does nothing with the other choices as they are)
{
    if (!s.live.all) return true;
    for (const auto &l : *s.live.all) if (l.id == o.id) return l.shown;
    return false;
}
neoui::Row row(neoui::Menu &menu, const std::shared_ptr<Shown> &s, const Option &o)
{
    std::vector<std::string> names;
    for (const auto &v : o.values) names.push_back(v.name);
    std::string about = o.about;
    const auto usual_ = std::find_if(o.values.begin(), o.values.end(), [&](const Value &v) { return v.id == o.usual; });
    if (usual_ != o.values.end()) about = "Default: " + usual_->name + ". " + about;   // (first: a long description is cut at its end)
    if (o.later) about = "From the next start of a game. " + about;
    neoui::Row r = neoui::choice(o.name, names,
        [s, o]() { const std::string v = value_of(*s, o); for (size_t i = 0; i < o.values.size(); i++) if (o.values[i].id == v) return (int)i; return 0; },
        [&menu, s, o](int i) {
            const std::string v = o.values[(size_t)std::clamp(i, 0, (int)o.values.size() - 1)].id;
            if (v == o.usual) s->now.erase(o.id); else s->now[o.id] = v;
            if (!choose(s->machine, o.id, v == o.usual ? "" : v)) menu.say("It could not be saved.");
            if (s->live.now) s->live.now(o.id, v);
        }, about);
    r.exact = true;
    return r;
}
// the engines' own headings in words that say what is under them; two of them may become one
std::string group_name(const std::string &g)
{
    static const std::map<std::string, const char *> plain = {
        { "Video", "GRAPHICS" }, { "GPU Plugin", "GRAPHICS" }, { "HD Mode 7", "GRAPHICS" }, { "Audio", "SOUND" },
        { "Input", "CONTROLLERS" }, { "Input Port 1", "CONTROLLERS" }, { "Input Port 2", "CONTROLLERS" }, { "Input & Auxiliary Devices", "CONTROLLERS" },
        { "System", "SYSTEM" }, { "Console", "SYSTEM" }, { "General", "SYSTEM" }, { "BIOS & Boot", "START" }, { "PC Engine CD", "DISCS" }, { "CD-ROM", "DISCS" },
        { "Performance", "SPEED" }, { "Speed", "SPEED" }, { "Speed Hacks (Advanced)", "SPEED" }, { "Over-/Downclocking", "SPEED" }, { "Hardware Timing (Experimental)", "SPEED" },
        { "Emulation Hacks and Enhancements", "FIXES" }, { "Emulation Hacks", "FIXES" }, { "Compatibility Fixes", "FIXES" },
        { "Network Link", "LINK CABLE" }, { "Link Cable", "LINK CABLE" }, { "Debug", "FOR TESTS" }, { "Diagnostics", "FOR TESTS" } };
    const auto it = plain.find(g);
    return it != plain.end() ? it->second : g.empty() ? "MORE" : g;
}
// Everything on one page: what most players look for, then the rest that has a plain name, by the engine's own groups, and at the
// end what only its makers' words are there for
std::vector<neoui::Row> page(neoui::Menu &menu, const std::shared_ptr<Shown> &s)
{
    std::vector<neoui::Row> r;
    for (const auto &o : s->all) if (o.first && seen(*s, o)) r.push_back(row(menu, s, o));
    if (r.empty()) for (const auto &o : s->all) if (!o.plain && seen(*s, o)) { r.push_back(row(menu, s, o)); if (r.size() == 6) break; }
    const size_t shown = r.size();
    r.push_back(neoui::action("RESET TO DEFAULT", [&menu, s]() {
        if (s->now.empty()) { menu.say("Everything is at its default already."); return; }
        if (!usual(s->machine)) { menu.say("It could not be saved."); return; }
        const auto was = s->now;
        s->now.clear();
        for (const auto &o : s->all) if (was.count(o.id) && s->live.now) s->live.now(o.id, o.usual);
        menu.say("Everything is back to default.");
    }, "Sets every setting of this console back to its default."));
    std::vector<std::string> groups;            // (in the order in which the engine has them)
    for (const auto &o : s->all) if (!o.first && o.plain && seen(*s, o) && std::find(groups.begin(), groups.end(), group_name(o.group)) == groups.end()) groups.push_back(group_name(o.group));
    std::stable_partition(groups.begin(), groups.end(), [](const std::string &g) { return g != "MORE"; });
    for (const auto &g : groups) {
        r.push_back(neoui::header(g));
        for (const auto &o : s->all) if (!o.first && o.plain && seen(*s, o) && group_name(o.group) == g) r.push_back(row(menu, s, o));
    }
    size_t skip = std::none_of(s->all.begin(), s->all.end(), [&](const Option &o) { return o.first && seen(*s, o); }) ? shown : 0;
    bool head = false;
    for (const auto &o : s->all) if (!o.plain && seen(*s, o)) {
        if (skip) { skip--; continue; }
        if (!head) { r.push_back(neoui::header("FOR EXPERTS")); head = true; }
        r.push_back(row(menu, s, o));
    }
    return r;
}
}
static std::vector<neoui::Row> rows_of(neoui::Menu &menu, const std::string &machine, const Live &live, const std::function<std::vector<Option>()> &every)
{
    // (rows are asked for again for every picture of the screen: what is behind them is kept while the page is open)
    static std::shared_ptr<Shown> s;
    static Uint32 last;
    const Uint32 now = SDL_GetTicks();
    if (!s || s->machine != machine || now - last > 500 || s->live.all != live.all || s->all.empty()) {
        s = std::make_shared<Shown>();
        s->machine = machine; s->live = live;
        s->all = every();
        const Chosen all = read_chosen();
        if (const auto it = all.find(machine); it != all.end()) s->now = it->second;
    }
    last = now;
    return s->all.empty() ? std::vector<neoui::Row>{} : page(menu, s);
}
std::vector<neoui::Row> rows(neoui::Menu &menu, const machines::Machine &m, const Live &live)
{
    return rows_of(menu, m.id, live, [&]() { return live.all ? for_player(m, *live.all) : of(m); });
}
std::vector<neoui::Row> rows(neoui::Menu &menu, const std::string &machine)
{
    if (const auto *m = machines::find(machine); m && *m->file) return rows(menu, *m);
    return rows_of(menu, machine, {}, [&]() {
        std::vector<Option> all;
        for (const auto &p : programs) if (machine == p.machine) { Option o; o.id = p.name; o.name = p.title; o.about = p.about; o.usual = p.usual; o.values = p.values; o.first = o.plain = true; all.push_back(std::move(o)); }
        return all;
    });
}
// The same file that a game's AG Menu writes (keep_settings in ag_core.cpp): some words, one in a line. None: the default
std::vector<neoui::Row> picture_rows(neoui::Menu &menu, const machines::Machine &m)
{
    const std::string file = paths::data() + "/engines/" + m.id + "-saves/picture.txt";
    static std::string of_file;
    static std::set<std::string> words;
    static Uint32 last;
    const Uint32 now = SDL_GetTicks();
    if (of_file != file || now - last > 500) {
        words.clear();
        std::ifstream f(fs::u8path(file), std::ios::binary);
        for (std::string l; std::getline(f, l);) { if (!l.empty() && l.back() == '\r') l.pop_back(); if (!l.empty()) words.insert(l); }
        of_file = file;
    }
    last = now;
    const std::string id = m.id;
    // values: the word of each; "" for the one that needs none
    auto one = [&menu, file](const char *name, std::vector<std::string> names, std::vector<std::string> word, const char *about) {
        return neoui::choice(name, names, [word]() { int none = 0; for (size_t i = 0; i < word.size(); i++) { if (word[i].empty()) none = (int)i; else if (words.count(word[i])) return (int)i; } return none; },
            [&menu, file, word](int v) {
                for (const auto &w : word) words.erase(w);
                if (v >= 0 && v < (int)word.size() && !word[(size_t)v].empty()) words.insert(word[(size_t)v]);
                std::string t;
                for (const auto &w : words) t += w + "\n";
                if (!write_file(file, t)) menu.say("It could not be saved.");
            }, about);
    };
    if (id == "n64") return { one("PICTURE SHAPE", { "WIDER VIEW", "ORIGINAL", "WHOLE WINDOW" }, { "", "original", "wide" }, "Wider view shows more of the scene at both sides. Whole window makes everything wider than it was drawn.") };
    return { id == "ps1" ? one("PICTURE SHAPE", { "WIDER VIEW", "ORIGINAL", "WHOLE WINDOW" }, { "", "original", "wide" }, "Wider view: Metal Slug X shows more at both sides, the other games keep their shape. Whole window makes everything wider than it was drawn.")
                         : one("PICTURE SHAPE", { "ORIGINAL", "WHOLE WINDOW" }, { "", "wide" }, "Whole window makes everything wider than it was drawn."),
             m.id == std::string("n64") ? one("LOOK", { "AS IT FITS THE CONSOLE", "SMOOTH", "SHARP PIXELS" }, { "", "smooth", "sharp" }, "")
                 : one("LOOK", { "AS IN DISPLAY", "SMOOTH", "SHARP PIXELS" }, { "", "smooth", "sharp" }, "As in Display: what AG Settings > Display say for all games. Smooth fits games in 3D.") };
}
}
