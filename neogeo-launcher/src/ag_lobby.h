// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The lobby of an online match (ArcadeRecomp), one for every engine: who is in it, who asks to come in, what the host can
// do about each of them, and how it looks. The host starts the match, once every place is taken.
//
//   Door     who may come in: the host's rule, the friends list, the answers (netplay.cpp asks it)
//   View     the lobby as it is now
//   Hand     which line is chosen, what a button or a key does, and the card (drawn with a Painter)
//   Script   tests: what a host would do, one after the other
//   Lobby    all of it over the network core (port::Netplay), which both programs have
//
// No library is needed, because two programs are made with it: the launcher (ngl_net.cpp, lobby_ui.cpp) and the games of
// Capcom's boards (cps2recomp/port/host_say.cpp, frontend_sdl.cpp).
#include <algorithm>
#include <cmath>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace ag::lobby {

inline uint64_t clock_ms()
{
    return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline std::string lower(std::string s) { for (char &c : s) c = (char)tolower((unsigned char)c); return s; }
// another player's own text: letters, digits and a few signs only, and not long
inline std::string shown_name(const std::string &name)
{
    std::string shown;
    for (char c : name) if (shown.size() < 16 && (isalnum((unsigned char)c) || c == ' ' || c == '-' || c == '_' || c == '.' || c == '#')) shown += c;
    return shown;
}

// ---- who may come in ----------------------------------------------------------------------------------------------------
class Door {
public:
    enum Rule { ASK, OPEN, KNOWN, ONLY };   // everyone is asked about; anyone with the code; friends straight in and the others asked about; only friends
    Rule rule = OPEN;
    bool can_ask = true;                    // there is a screen to ask on, and somebody to answer
    std::string friends;                    // the file of the people played with, a name a line ("Ali#7K2Q"); "" none is kept
    std::string answers;                    // tests: "n,y", for those who ask, in turn, each after `answer_ms`
    uint64_t answer_ms = 1500;

    struct Asker {
        uint32_t id = 0;
        std::vector<std::string> from;      // where their hello came from: one machine may be heard from several addresses
        uint64_t who = 0;                   // that machine's own number, 0 not known
        std::string name;
        int known = -1;                     // on the friends list: 1 yes, 0 no, -1 there is none
        int answer = 0;                     // 0 none yet, 1 let in, -1 turned away, -2 only friends come in, -3 removed
        bool free = false;                  // nobody is asked about them: they come in as soon as there is a place
        uint64_t heard = 0, since = 0, answered = 0;
    };

    // Somebody who is not in the match says hello, four times a second. 1: let in, 0: they wait, less: turned away (as answer)
    int admit(const std::string &name, const std::string &from, uint64_t who, bool room)
    {
        const uint64_t now = clock_ms();
        Asker *a = find(from, who);
        if (!a) {
            if (askers_.size() >= 64) {   /* (the oldest of those who are not in the lobby is forgotten) */
                const auto old = std::find_if(askers_.begin(), askers_.end(), [](const Asker &o) { return o.answer != 1; });
                askers_.erase(old == askers_.end() ? askers_.begin() : old);
            }
            askers_.push_back(newcomer(name, from, who, now));
            a = &askers_.back();
        }
        a->heard = now;
        if (std::find(a->from.begin(), a->from.end(), from) == a->from.end()) a->from.push_back(from);
        if ((a->answer == -1 || a->answer == -3) && now - a->answered > kAgain) {
            a->answer = 0;
            a->free = false;
            a->since = now;
            fprintf(stderr, "online: %s asks to join again\n", say(*a));
        }
        if (a->answer == 0 && !a->free && now - a->since >= answer_ms && next_ < answers.size()) {
            const bool yes = answers[next_] == 'y';
            if (!yes || room) {
                next_ += next_ + 1 < answers.size() && answers[next_ + 1] == ',' ? 2 : 1;
                settle(*a, yes ? 1 : -1, now);
                fprintf(stderr, "online: the host %s %s (test)\n", yes ? "let in" : "turned away", say(*a));
            }
        }
        if (a->answer == 0 && a->free && room) {
            settle(*a, 1, now);
            if (a->known == 1 && rule >= KNOWN) fprintf(stderr, "online: %s has played with you before: let in\n", say(*a));
        }
        if (a->answer == 1 && !room) { a->answer = 0; a->free = true; }   /* (somebody else was quicker: the next free place is theirs) */
        return a->answer;
    }
    void left(const std::string &from)      // they gave up before they were in
    {
        for (size_t i = 0; i < askers_.size(); i++)
            if (askers_[i].answer == 0 && has(askers_[i], from)) {
                fprintf(stderr, "online: %s does not wait any longer\n", say(askers_[i]));
                askers_.erase(askers_.begin() + (std::ptrdiff_t)i);
                return;
            }
    }
    void answer(uint32_t id, bool let_in)   // the host's
    {
        for (Asker &a : askers_) if (a.id == id && a.answer == 0) {
            settle(a, let_in ? 1 : -1, clock_ms());
            fprintf(stderr, "online: the host %s %s\n", let_in ? "let in" : "turned away", say(a));
        }
    }
    void removed(uint32_t id)               // one of those inside
    {
        for (Asker &a : askers_) if (a.id == id) {
            settle(a, -3, clock_ms());
            fprintf(stderr, "online: the host removed %s from the lobby\n", say(a));
        }
    }
    std::vector<Asker> waiting()            // those who are at the door now
    {
        const uint64_t now = clock_ms();
        askers_.erase(std::remove_if(askers_.begin(), askers_.end(), [&](const Asker &a) { return a.answer == 0 && now - a.heard > kGone; }), askers_.end());
        std::vector<Asker> w;
        for (const Asker &a : askers_) if (a.answer == 0) w.push_back(a);
        return w;
    }
    const Asker *of(const std::string &from) const
    {
        for (const Asker &a : askers_) if (has(a, from)) return &a;
        return nullptr;
    }

    bool known(const std::string &name) const
    {
        if (name.empty() || friends.empty()) return false;
        FILE *f = fopen(friends.c_str(), "r");
        if (!f) return false;
        char line[128];
        bool found = false;
        while (!found && fgets(line, sizeof line, f)) {
            std::string one(line);
            while (!one.empty() && (one.back() == '\n' || one.back() == '\r' || one.back() == ' ')) one.pop_back();
            found = !one.empty() && lower(one) == lower(name);
        }
        fclose(f);
        return found;
    }
    // A match began with this player: a friend from now on. Only a name with its tag: a bare one anybody could type
    void remember(const std::string &name) const
    {
        const std::string shown = shown_name(name);
        if (friends.empty() || shown.find('#') == std::string::npos || known(shown)) return;
        if (FILE *f = fopen(friends.c_str(), "a")) {
            fprintf(f, "%s\n", shown.c_str());
            fclose(f);
            fprintf(stderr, "online: %s is now among the people you have played with\n", shown.c_str());
        }
    }

private:
    static constexpr uint64_t kGone = 4000;     // no hello for this long: they gave up
    static constexpr uint64_t kAgain = 60000;   // turned away or removed: for a minute they are not asked about again
    struct Past { std::string place, name; int answer; uint64_t at; };   // what was answered, for those who start the game anew
    std::vector<Asker> askers_;
    std::vector<Past> past_;
    uint32_t last_ = 0;
    size_t next_ = 0;

    static bool has(const Asker &a, const std::string &from) { return std::find(a.from.begin(), a.from.end(), from) != a.from.end(); }
    static const char *say(const Asker &a) { return a.name.empty() ? "a player" : a.name.c_str(); }
    static std::string place_of(std::string from) { if (from.size() > 4) from[2] = from[3] = 0; return from; }   // (an address as the system keeps it: the port is in these two)
    Asker *find(const std::string &from, uint64_t who)
    {
        for (Asker &a : askers_) if ((who && a.who == who) || has(a, from)) return &a;
        return nullptr;
    }
    void settle(Asker &a, int answer, uint64_t now)
    {
        a.answer = answer;
        a.answered = now;
        for (const std::string &from : a.from) {
            const std::string place = place_of(from), name = lower(a.name);
            past_.erase(std::remove_if(past_.begin(), past_.end(), [&](const Past &p) { return p.place == place && p.name == name; }), past_.end());
            past_.push_back({ place, name, answer, now });
        }
        while (past_.size() > 64) past_.erase(past_.begin());
    }
    Asker newcomer(const std::string &name, const std::string &from, uint64_t who, uint64_t now)
    {
        Asker a;
        a.id = ++last_;
        a.who = who;
        a.name = shown_name(name);
        a.known = friends.empty() ? -1 : known(a.name);
        a.since = now;
        const Past *before = nullptr;
        for (const Past &p : past_) if (p.place == place_of(from) && p.name == lower(a.name)) before = &p;
        const bool out = before && before->answer < 0, in = before && before->answer > 0 && !a.name.empty();
        if (out && now - before->at < kAgain) { a.answer = before->answer; a.answered = before->at; return a; }
        if (rule == ONLY && a.known != 1 && !in) {
            a.answer = -2;
            fprintf(stderr, "online: %s has not played with you before: turned away\n", say(a));
            return a;
        }
        a.free = !out && (rule == OPEN || (rule != ASK && a.known == 1) || in || !can_ask);
        if (out && !can_ask) { a.answer = before->answer; a.answered = now; return a; }
        if (!a.free) fprintf(stderr, "online: %s asks to join\n", say(a));
        return a;
    }
};

// ---- the lobby as it is now ----------------------------------------------------------------------------------------------
struct Person {
    enum Is { HOST, INSIDE, ASKS } is = INSIDE;
    uint32_t id = 0;
    std::string name;                       // "Ali#7K2Q"; "" they gave none
    int known = -1;                         // on the friends list: 1 yes, 0 no, -1 nobody can say
    bool ready = false, me = false;         // they have the game as it begins; the player at this PC
    int seats = 1;                          // players at that PC: a CPS game of four can have two at each
};
struct View {
    bool hosting = false;
    bool by_itself = false;                 // no start by the host: the match begins as soon as everyone is here
    std::string title;                      // of the game
    std::string code;                       // "K7Q-M2X"; "" there is none, or not yet
    std::string line;                       // what is waited for, as the network says it
    std::string note;                       // why it waits again ("The other player left."); "" nothing to say
    bool listed = false;                    // among the public rooms
    int places = 2, most = 2;               // for how many players the match is; for how many it can be
    bool complete = false;                  // every place is taken, and everyone has the game as it begins
    std::vector<Person> people;             // the host, those in the lobby in the order of their players, those who ask
    int here() const { int n = 0; for (const Person &p : people) n += p.is != Person::ASKS; return n; }           // lines of the list
    int inside() const { int n = 0; for (const Person &p : people) n += p.is != Person::ASKS ? p.seats : 0; return n; }   // players
    int asking() const { return (int)people.size() - here(); }
    int vacant() const { return std::max(0, places - inside()); }
    bool full() const { return inside() >= places; }
};

enum class Key { NONE, UP, DOWN, LEFT, RIGHT, OK, AWAY, BACK, START };   // a controller's: A, X, B, Start
struct Choice {                             // what the player wants done
    enum What { NONE, LET_IN, TURN_AWAY, REMOVE, PLACES, START, LEAVE } what = NONE;
    uint32_t id = 0;                        // of whom
    int places = 0;
};

// ---- the card ------------------------------------------------------------------------------------------------------------
enum Tone { CARD, ROW, FIELD, FIELD_HOT, LINE, ACCENT, ACCENT_HOT, ON_ACCENT, TEXT, SECOND, THIRD, GOOD, WARN, BAD, TONES };
struct Painter {
    float s = 1;                                // 1: for a window of about 1180 x 700
    bool few = false;                           // an arcade monitor's 384 x 224: s is one of its dots, and the lobby fills it
    float key = 1.4f;                           // how high a controller's button stands in a line of text 1 high
    float mx = -1, my = -1;                     // the pointer, and whether its button went down just now
    bool click = false;
    std::function<std::string(Key)> button;     // what a controller's button is called, while one is used; empty while not
    virtual ~Painter() = default;
    virtual void box(float x, float y, float w, float h, float round, Tone t) = 0;
    virtual void frame(float x, float y, float w, float h, float round, float thick, Tone t) = 0;
    virtual void text(float x, float y, float size, bool bold, Tone t, const std::string &s) = 0;   // y: the top of a line as high as `size`
    virtual float width(float size, bool bold, const std::string &s) = 0;
    virtual void mark(float x, float y, float h, Tone t) = 0;                                       // the slanted AG, h high (1.75 times as wide)
    virtual void pad(float x, float y, float h, const std::string &name) = 0;                       // a controller's button as it looks
    virtual float pad_width(float h, const std::string &name) = 0;
};
// a line with such buttons in it: "{A} Let in"
template <class Words, class Button> inline void parts(const std::string &t, Words words, Button button)
{
    for (size_t a = 0; a < t.size();) {
        const size_t open = std::min(t.find('{', a), t.size()), shut = t.find('}', open);
        if (open > a) words(t.substr(a, open - a));
        if (open == t.size() || shut == std::string::npos) break;
        button(t.substr(open + 1, shut - open - 1));
        a = shut + 1;
    }
}
inline float line_width(Painter &p, float size, bool bold, const std::string &t)
{
    float w = 0;
    parts(t, [&](const std::string &s) { w += p.width(size, bold, s); }, [&](const std::string &n) { w += p.pad_width(p.key * size, n) + .25f * size; });
    return w;
}
inline void line(Painter &p, float x, float y, float size, bool bold, Tone tone, const std::string &t)
{
    parts(t, [&](const std::string &s) { p.text(x, y, size, bold, tone, s); x += p.width(size, bold, s); },
             [&](const std::string &n) { p.pad(x, y - (p.key - 1) / 2 * size, p.key * size, n); x += p.pad_width(p.key * size, n) + .25f * size; });
}
inline std::string fit(Painter &p, float size, bool bold, std::string t, float most)
{
    if (most <= 0) return "";
    if (p.width(size, bold, t) <= most) return t;
    while (!t.empty() && p.width(size, bold, t + "...") > most) t.pop_back();
    return t.empty() ? "" : t + "...";
}
// of the same said at length and briefly, what there is room for
inline std::string pick(Painter &p, float size, bool bold, const std::string &full, const std::string &brief, float most)
{
    return p.width(size, bold, full) <= most ? full : fit(p, size, bold, brief, most);
}
// lines of at most `most`, broken at the spaces
inline std::vector<std::string> wrap(Painter &p, float size, bool bold, const std::string &t, float most)
{
    std::vector<std::string> all;
    for (size_t a = 0; a < t.size();) {
        const size_t b = std::min(t.find(' ', a), t.size());
        const std::string word = t.substr(a, b - a), longer = all.empty() ? word : all.back() + " " + word;
        if (all.empty() || p.width(size, bold, longer) > most) all.push_back(word);
        else all.back() = longer;
        a = b + 1;
    }
    return all;
}
inline std::string more_players(int n) { return "Waiting for " + std::to_string(n) + " more player" + (n == 1 ? "" : "s"); }

class Hand {
public:
    bool news = false;                      // somebody new asks, or the match can start: the window may call for attention
    // it came up over a game being played: the buttons pressed in the next moments were meant for that game
    void hold(uint64_t ms) { held_ = clock_ms() + ms; }
    // a key or a controller's button
    Choice press(Key k, const View &v)
    {
        Choice c;
        look(v);
        if (clock_ms() < held_) return c;
        const bool early = clock_ms() < quiet_;     // what is chosen has just changed by itself: this was meant for what was there before
        if (sure_ != Choice::NONE) {
            if (k == Key::OK && !early) { c.what = sure_; c.id = at_.id; sure_ = Choice::NONE; }
            else if (k == Key::BACK || k == Key::AWAY) sure_ = Choice::NONE;
            return c;
        }
        switch (k) {
        case Key::UP: case Key::DOWN: case Key::LEFT: case Key::RIGHT: move(k, v); break;
        case Key::OK:
            if (early) break;
            if (at_.kind == ASKER && !v.full()) c = { Choice::LET_IN, at_.id, 0 };
            else if (at_.kind == GUEST) sure(Choice::REMOVE);
            else if (at_.kind == PLACE) c = { Choice::PLACES, 0, v.places - 1 };
            else if (at_.kind == ADD) c = { Choice::PLACES, 0, v.places + 1 };
            else if (at_.kind == BEGIN) c.what = Choice::START;
            break;
        case Key::AWAY:
            if (early) break;
            if (at_.kind == ASKER) c = { Choice::TURN_AWAY, at_.id, 0 };
            else if (at_.kind == GUEST) sure(Choice::REMOVE);
            break;
        case Key::START: if (!early && can_start(v)) c.what = Choice::START; break;
        case Key::BACK:
            if (v.hosting && v.people.size() > 1) sure(Choice::LEAVE);
            else c.what = Choice::LEAVE;
            break;
        default: break;
        }
        return done(c);
    }
    // the card in the middle of the box x, y, w, h (p.few: all over it). What was clicked comes back
    Choice draw(Painter &p, float x, float y, float w, float h, const View &v);
    static float height(const View &v, float s) { return (v.people.empty() ? kSmall : measure(v).h) * s; }
    std::string state() const { return std::to_string((int)at_.kind) + "," + std::to_string(at_.id) + "," + std::to_string((int)sure_) + ";"; }   // tests: what is chosen

private:
    enum Kind { NOTHING, GUEST, PLACE, ADD, ASKER, BEGIN };
    struct At {
        int part = 0;                       // 0 those in the lobby, 1 those who ask, 2 the start
        Kind kind = NOTHING;
        uint32_t id = 0;
        bool operator==(const At &o) const { return kind == o.kind && id == o.id; }
    };
    struct Size { float left, code, right, h; int rows, asks; bool note; };
    static constexpr float kPad = 20, kTop = 44, kRow = 58, kGap = 8, kHead = 30, kSmall = 190;
    static bool can_start(const View &v) { return v.hosting && !v.by_itself && v.complete; }
    static bool can_close(const View &v) { return v.hosting && !v.by_itself && v.places > 2 && !v.full(); }   /* (by itself: for how many it is was chosen before) */
    static bool can_add(const View &v) { return v.hosting && v.places < v.most; }
    static Size measure(const View &v)
    {
        Size m;
        m.rows = v.here() + v.vacant();
        m.asks = std::min(v.asking(), 3);
        m.note = v.hosting && v.asking() && (v.full() || v.asking() > m.asks);
        m.left = kHead + (float)m.rows * (kRow + kGap) + (can_add(v) ? 40 : 0);
        m.code = v.code.empty() ? 62 : 126;
        m.right = v.hosting ? m.code + kHead + (float)std::max(2, m.asks) * (kRow + kGap) + (m.note && m.asks > 1 ? 24 : 0) : m.code + 74;   /* (room for two, so that it does not grow when somebody comes) */
        m.h = kPad + kTop + std::max(m.left, m.right) + (v.hosting ? 76 : 4) + 38;
        return m;
    }
    std::vector<At> part(int n, const View &v) const
    {
        std::vector<At> all;
        if (!v.hosting) return all;
        for (const Person &one : v.people) {
            if (n == 0 && one.is == Person::INSIDE) all.push_back({ 0, GUEST, one.id });
            if (n == 1 && one.is == Person::ASKS && all.size() < 3) all.push_back({ 1, ASKER, one.id });
        }
        if (n == 0 && can_close(v)) all.push_back({ 0, PLACE, 0 });
        if (n == 0 && can_add(v)) all.push_back({ 0, ADD, 0 });
        if (n == 2 && can_start(v)) all.push_back({ 2, BEGIN, 0 });
        return all;
    }
    void choose(const At &a, uint64_t quiet) { if (!(a == at_)) { at_ = a; sure_ = Choice::NONE; quiet_ = clock_ms() + quiet; } }
    void sure(Choice::What what) { sure_ = what; quiet_ = clock_ms() + 300; }
    Choice done(Choice c) { if (c.what != Choice::NONE) quiet_ = clock_ms() + 300; return c; }
    // What there is may have changed. Whoever asks comes first, then the start; a line that is still there stays chosen
    void look(const View &v)
    {
        const std::vector<At> asks = part(1, v), start = part(2, v), in = part(0, v);
        const bool can = !start.empty();
        bool fresh = false;
        std::vector<uint32_t> order;
        for (const Person &one : v.people) order.push_back(one.is == Person::ASKS ? one.id | 0x80000000u : one.id);
        if (order != order_) { order_ = order; quiet_ = std::max(quiet_, clock_ms() + 350); }   /* (the lines have moved: a click was meant for what was there) */
        for (const At &a : asks) if (std::find(seen_.begin(), seen_.end(), a.id) == seen_.end()) { seen_.push_back(a.id); fresh = true; }
        const std::vector<At> &here = at_.part == 1 ? asks : at_.part == 2 ? start : in;
        const bool there = at_.kind != NOTHING && std::find(here.begin(), here.end(), at_) != here.end();
        if (!there && sure_ == Choice::REMOVE) sure_ = Choice::NONE;
        if (can && !could_ && sure_ == Choice::NONE) choose(start[0], 700);
        else if (fresh && !v.full() && at_.kind != ASKER && sure_ == Choice::NONE) choose(asks.back(), 500);
        else if (!there) choose(!asks.empty() && !v.full() ? asks[0] : can ? start[0] : asks.empty() ? At() : asks[0], 500);   /* (nobody asks: nothing is chosen until the player moves) */
        news |= fresh || (can && !could_);
        could_ = can;
    }
    void move(Key k, const View &v)
    {
        const std::vector<At> here = part(at_.part, v), left = part(0, v), right = part(1, v), start = part(2, v);
        const auto it = std::find(here.begin(), here.end(), at_);
        const int i = it == here.end() ? 0 : (int)(it - here.begin()), n = (int)here.size();
        auto to = [&](const std::vector<At> &where, int at) { if (!where.empty()) at_ = where[(size_t)std::clamp(at, 0, (int)where.size() - 1)]; };
        if (at_.kind == NOTHING) { to(!left.empty() ? left : !right.empty() ? right : start, 0); return; }
        if (k == Key::UP) { if (at_.part == 2) to(right.empty() ? left : right, 99); else if (i > 0) to(here, i - 1); }
        if (k == Key::DOWN) { if (i + 1 < n) to(here, i + 1); else if (at_.part != 2) to(start, 0); }
        if (k == Key::LEFT && at_.part != 0) to(left, at_.part == 2 ? 99 : i);
        if (k == Key::RIGHT && at_.part != 1) to(right, at_.part == 2 ? 99 : i);
    }
    At at_;
    Choice::What sure_ = Choice::NONE;      // the card asks: sure?
    uint64_t quiet_ = 0, held_ = 0;
    std::vector<uint32_t> seen_, order_;
    bool could_ = false;
};

// One card for every screen, with two measures for everything: S(a, b) is a of the launcher's points, or b of an arcade
// monitor's few dots (p.few), where its edges stay free (such a monitor hides them) and what can be done with the line chosen
// stands under it, not in it. Letters 10 high have capitals of 7 dots there.
inline Choice Hand::draw(Painter &p, float X, float Y, float W, float H, const View &v)
{
    look(v);
    const Size m = measure(v);
    const bool lone = v.people.empty(), few = p.few;     // lone: not in a lobby yet, only what is waited for
    const float s = p.s;
    auto S = [=](float points, float dots) { return (few ? dots : points) * s; };
    const float w = few ? W : std::min(W - 24 * s, (lone ? 640 : 1100) * s), h = few ? H : height(v, s), x = X + (W - w) / 2, y = Y + std::max(0.f, (H - h) / 2);
    const float pad = S(kPad, 12), row = S(kRow, 24), gap = S(kGap, 3), mid = S(kPad, 10), lx = x + pad, lw = (w - 2 * pad - mid) * .46f, rx = lx + lw + mid, rw = x + w - pad - rx;
    const float bh = S(32, 14), tiny = S(12.5f, 10), text = S(14, 10), note_size = S(13.5f, 10);
    const bool by_pad = p.button != nullptr, click = p.click && clock_ms() >= std::max(quiet_, held_);
    Choice c;
    if (few) {
        p.box(X, Y, W, H, 0, CARD);
        p.box(X + 5 * s, Y, 2 * s, H, 0, ACCENT);
    } else {
        p.box(x, y, w, h, 8 * s, CARD);
        p.frame(x, y, w, h, 8 * s, 1, LINE);
        p.box(x, y + 14 * s, 3 * s, h - 28 * s, 0, ACCENT);
    }
    const std::string what = lone ? "ONLINE" : "ONLINE LOBBY";
    const float what_w = p.width(note_size, true, what), title_x = lx + S(58, 26);
    p.mark(lx, y + S(16, 9), S(24, 11), ACCENT);
    p.text(title_x, y + S(18, 9), S(20, 11.5f), true, TEXT, fit(p, S(20, 11.5f), true, v.title.empty() ? "Online match" : v.title, x + w - pad - what_w - S(34, 10) - title_x));
    p.text(x + w - pad - what_w, y + S(22, 10), note_size, true, THIRD, what);
    p.box(few ? X : lx, y + S(52, 23), few ? W : w - 2 * pad, std::max(1.f, S(0, 1)), 0, LINE);
    auto lights = [&](float px, float py) {     // three, one lit in turn: something goes on
        const int lit = (int)(clock_ms() / 350 % 3);
        for (int i = 0; i < 3; i++) p.box(px + (float)i * S(18, 10), py, S(9, 5), S(9, 5), S(4.5f, 2.5f), i == lit ? ACCENT : FIELD_HOT);
    };
    const float foot = y + h - S(30, 19), hint = S(13, 10);
    if (lone) {
        const float most = w - 2 * pad;
        float at = few ? y + h / 2 - 28 * s : y + 64 * s;
        const std::vector<std::string> why = few ? wrap(p, text, false, v.note, most) : std::vector<std::string>{ fit(p, text, false, v.note, most) };
        for (const std::string &t : why) { p.text(x + (w - p.width(text, false, t)) / 2, at, text, false, WARN, t); at += few ? 11 * s : 0; }
        at += few ? 5 * s : (v.note.empty() ? 18 : 26) * s;
        const float size = few ? 11.5f * s : std::min(20 * s, 20 * s * most / std::max(1.f, p.width(20 * s, true, v.line)));
        for (const std::string &t : few ? wrap(p, size, true, v.line, most) : std::vector<std::string>{ v.line }) { p.text(x + (w - p.width(size, true, t)) / 2, at, size, true, TEXT, t); at += S(40, 13); }
        lights(x + (w - S(45, 25)) / 2, at + S(0, 5));
        const std::string t = by_pad ? "{" + p.button(Key::BACK) + "} give up" : "Esc: give up";
        line(p, x + (w - line_width(p, hint, false, t)) / 2, foot, hint, false, THIRD, t);
        return c;
    }

    auto sign = [&](Key k, const std::string &t) { return by_pad ? "{" + p.button(k) + "} " + t : t; };
    // a button that ends at `right`; `right` moves to its left side. true: clicked
    auto button = [&](float &right, float by, float high, const std::string &t, bool strong, bool on) {
        const float bw = line_width(p, text, true, t) + S(24, 10), bx = right - bw;
        const bool hot = on && p.mx >= bx && p.mx < right && p.my >= by && p.my < by + high;
        p.box(bx, by, bw, high, S(4, 2), !on ? ROW : strong ? hot ? ACCENT_HOT : ACCENT : hot ? FIELD_HOT : FIELD);
        if (!strong || !on) p.frame(bx, by, bw, high, S(4, 2), 1, hot ? ACCENT : LINE);
        line(p, bx + S(12, 5), by + (high - text) / 2, text, true, !on ? THIRD : strong ? ON_ACCENT : TEXT, t);
        right = bx - S(8, 4);
        return hot && click;
    };
    // where a line's buttons are: in it at its right end, or (few dots) under it, and then only the chosen one's
    struct Place { float right, y; };
    auto beside = [&](float px, float py, float pw) { return few ? Place{ px + pw, py + row + 2 * s } : Place{ px + pw - 10 * s, py + 13 * s }; };
    auto shown = [&](bool now) { return few || by_pad ? now : true; };
    // the line of a person, without what is at its right end
    auto person = [&](float px, float py, float right, const Person &one, const std::string &note, const std::string &brief, Tone tone) {
        const size_t cut = std::min(one.name.find('#'), one.name.size());
        const std::string first = cut ? std::string(1, (char)toupper((unsigned char)one.name[0])) : "?", number = one.name.substr(cut);
        const float edge = S(10, 4), side = S(38, 16), big = S(18, 10), tag = S(13, 10), tx = px + S(58, 25), room = right - tx - S(4, 0);
        float nw = number.empty() ? 0 : p.width(tag, false, number) + S(8, 4);
        if (few && nw + p.width(big, true, one.name.substr(0, cut)) > room) nw = 0;     /* (the name counts, not its number) */
        p.box(px + edge, py + edge, side, side, S(8, 3), FIELD);
        p.text(px + edge + (side - p.width(S(19, 10), true, first)) / 2, py + edge + (side - S(19, 10)) / 2, S(19, 10), true, TEXT, first);
        const std::string name = fit(p, big, true, cut ? one.name.substr(0, cut) : "A player without a name", room - nw);
        p.text(tx, py + S(9, 2), big, true, TEXT, name);
        if (nw > 0) p.text(tx + p.width(big, true, name) + S(8, 4), py + S(13, 2), tag, false, SECOND, number);
        p.text(tx, py + S(32, 12), note_size, false, tone, pick(p, note_size, false, note, brief, room));
    };
    auto friendly = [](const Person &one) -> std::string { return one.known < 0 ? "" : one.known ? "On your friends list" : "Not on your friends list"; };
    auto friendly_tone = [](const Person &one) { return one.known == 1 ? GOOD : one.known == 0 ? WARN : SECOND; };
    auto chosen = [&](const At &a) { return a == at_ && a.kind != NOTHING; };
    auto ring = [&](float px, float py, float pw, float ph) { p.frame(px - 1 * s, py - 1 * s, pw + 2 * s, ph + 2 * s, S(7, 3), S(2, 1), ACCENT); };

    // ---- at the left: those in the lobby, and the places that are free
    const float top = y + S(kPad + kTop, 28);
    float at = top;
    p.text(lx, at, tiny, true, THIRD, "IN THE LOBBY");
    const std::string many = std::to_string(v.inside()) + " of " + std::to_string(v.places) + " players";
    p.text(lx + lw - p.width(text, true, many), at - S(1, 0), text, true, v.full() ? GOOD : SECOND, many);
    at += S(kHead, 12);
    int n = 0;
    for (const Person &one : v.people) {
        if (one.is == Person::ASKS) continue;
        const std::string number = one.seats > 1 ? "layers " + std::to_string(n + 1) + " and " + std::to_string(n + one.seats) : "layer " + std::to_string(n + 1);
        n += one.seats;
        const At me{ 0, GUEST, one.id };
        const bool guest = v.hosting && one.is == Person::INSIDE, now = guest && chosen(me), asked = now && sure_ == Choice::REMOVE;
        Place to = beside(lx, at, lw);
        p.box(lx, at, lw, row, S(6, 2), ROW);
        if (asked) {
            if (button(to.right, to.y, bh, by_pad ? sign(Key::BACK, "No") : "No", false, true)) sure_ = Choice::NONE;
            if (button(to.right, to.y, bh, by_pad ? sign(Key::OK, "Yes, remove") : "Yes, remove", true, true)) { c = { Choice::REMOVE, one.id, 0 }; sure_ = Choice::NONE; }
        } else if (guest && shown(now)) {
            if (button(to.right, to.y, bh, by_pad ? sign(Key::AWAY, "Remove") : "Remove", false, true)) { at_ = me; sure(Choice::REMOVE); }
        }
        std::string note = one.is == Person::INSIDE ? "P" + number : std::string(one.me ? "You, the host" : "The host") + (one.seats > 1 ? ", with a second player" : ""), brief = note;
        if (one.is == Person::INSIDE) {
            if (one.me) note = brief = "You, p" + number;
            else if (!one.ready) { note += ", getting the game ready"; brief = "Getting the game ready"; }
            else if (const std::string f = friendly(one); !f.empty()) note += one.known ? ", on your friends list" : ", not on your friends list";
        } else if (one.seats > 1) brief = one.me ? "You and a second player" : "The host and a second player";
        person(lx, at, few ? lx + lw - 3 * s : to.right, one, asked ? "Remove them from the lobby?" : note, asked ? "Remove them?" : brief,
               asked ? WARN : one.is == Person::INSIDE && one.ready && !one.me ? friendly_tone(one) : SECOND);
        if (now) ring(lx, at, lw, row);
        at += row + gap + (few && now ? bh + 2 * s : 0);
    }
    for (int i = 0; i < v.vacant(); i++) {
        const At me{ 0, PLACE, 0 };
        const bool last = i == v.vacant() - 1 && can_close(v), now = last && chosen(me);
        const float edge = S(10, 4), side = S(38, 16);
        Place to = beside(lx, at, lw);
        p.frame(lx, at, lw, row, S(6, 2), S(1.2f, 1), LINE);
        if (last && shown(now) && button(to.right, to.y, bh, by_pad ? sign(Key::OK, "Close this place") : "Close this place", false, true)) c = { Choice::PLACES, 0, v.places - 1 };
        p.frame(lx + edge, at + edge, side, side, S(8, 3), S(1.2f, 1), LINE);
        p.text(lx + edge + (side - p.width(S(19, 10), true, "+")) / 2, at + edge + (side - S(19, 10)) / 2, S(19, 10), true, THIRD, "+");
        p.text(lx + S(58, 25), at + S(9, 2), S(17, 10), true, SECOND, "Free place");
        p.text(lx + S(58, 25), at + S(32, 12), note_size, false, THIRD, fit(p, note_size, false, "Waiting for player " + std::to_string(n + i + 1), (few ? lx + lw : to.right) - lx - S(62, 28)));
        if (now) ring(lx, at, lw, row);
        at += row + gap + (few && now ? bh + 2 * s : 0);
    }
    if (can_add(v)) {
        const bool now = chosen({ 0, ADD, 0 });
        const std::string t = by_pad && now ? sign(Key::OK, "Add a place") : "+  Add a place";
        const float wide = line_width(p, text, true, t) + S(24, 10);
        float right = lx + wide;
        if (button(right, at, bh, t, false, true)) c = { Choice::PLACES, 0, v.places + 1 };
        if (now) ring(lx, at, wide, bh);
    }

    // ---- at the right: the code, and those who ask to come in
    at = top;
    if (!v.code.empty()) {
        p.text(rx, at, tiny, true, THIRD, "MATCH CODE");
        const float ty = at + S(24, 12), tw = S(41, 17), th = S(50, 19), letter = S(28, 14);
        float tx = rx;
        for (char l : v.code) {
            const std::string one(1, l);
            if (l == '-') { p.box(tx + S(2, 1), ty + (th - S(4, 2)) / 2, S(12, 6), S(4, 2), S(2, 1), THIRD); tx += S(23, 11); continue; }
            p.box(tx, ty, tw, th, S(4, 2), FIELD);
            p.frame(tx, ty, tw, th, S(4, 2), S(1.2f, 1), LINE);
            p.text(tx + (tw - p.width(letter, true, one)) / 2, ty + (th - letter) / 2, letter, true, ACCENT, one);
            tx += S(48, 19);
        }
        p.text(rx, ty + th + S(10, 3), note_size, false, v.hosting ? GOOD : SECOND,
               !v.hosting ? pick(p, note_size, false, "Your friends can join with this code too.", "Friends can join with it too.", rw)
               : v.listed ? pick(p, note_size, false, "Copied. This match is also in Public rooms, where others can find it.", "Copied. Also in Public rooms.", rw)
                          : pick(p, note_size, false, "Copied. Send it to your friends in a chat, or read it out.", "Copied. Send it to your friends.", rw));
    } else {
        p.text(rx, at, tiny, true, THIRD, v.hosting ? "YOUR MATCH" : "YOU ARE IN");
        float ty = at + S(24, 12);
        for (const std::string &t : wrap(p, text, false, v.hosting ? v.line : "Stay here. The match begins on its own for you.", rw)) { p.text(rx, ty, text, false, SECOND, t); ty += S(19, 11); }
    }
    at += few ? (v.code.empty() ? 40 : 50) * s : m.code * s;
    if (v.hosting) {
        const std::vector<At> asks = part(1, v);
        const int most = few ? std::min(m.asks, 2) : m.asks, mine = (int)(std::find(asks.begin(), asks.end(), at_) - asks.begin());
        const int first = few && mine < (int)asks.size() ? std::max(0, mine - 1) : 0;     /* (few dots: two of them at a time, the one chosen among them) */
        p.text(rx, at, tiny, true, v.asking() ? WARN : THIRD, few && v.asking() > most ? "WANT TO JOIN: " + std::to_string(v.asking()) : "WANTS TO JOIN");
        at += S(kHead, 12);
        int i = 0;
        for (const Person &one : v.people) {
            if (one.is != Person::ASKS) continue;
            if (const int k = i++; k < first || k >= first + most) continue;
            const At me{ 1, ASKER, one.id };
            const bool now = chosen(me);
            Place to = beside(rx, at, rw);
            p.box(rx, at, rw, row, S(6, 2), ROW);
            if (shown(now)) {
                if (button(to.right, to.y, bh, by_pad ? sign(Key::AWAY, "Turn away") : "Turn away", false, true)) c = { Choice::TURN_AWAY, one.id, 0 };
                if (button(to.right, to.y, bh, by_pad ? sign(Key::OK, "Let in") : "Let in", true, !v.full())) c = { Choice::LET_IN, one.id, 0 };
            }
            const std::string f = friendly(one);
            person(rx, at, few ? rx + rw - 3 * s : to.right, one, f.empty() ? "Would like to play with you" : f, f.empty() ? "Would like to play" : f, friendly_tone(one));
            if (now) ring(rx, at, rw, row);
            at += row + gap + (few && now ? bh + 2 * s : 0);
        }
        if (!v.asking()) {
            p.text(rx, at + S(4, 0), text, false, SECOND, pick(p, text, false, "Nobody at the moment. You will see here who it is.", "Nobody at the moment.", rw));
            at += S(28, 13);
            for (const std::string &t : wrap(p, text, false, v.note, rw)) { p.text(rx, at, text, false, WARN, t); at += S(19, 11); }
        }
        else if (m.note) {
            const int hidden = v.asking() - m.asks;
            const std::string t = v.full() ? std::string("The lobby is full. ") + (can_add(v) ? "Add a place or remove somebody to let them in." : "Remove somebody to let them in.")
                                           : "And " + std::to_string(hidden) + " more after them.";
            p.text(rx, at, note_size, false, WARN, pick(p, note_size, false, t, "The lobby is full.", rw));
        }
    } else {
        const float size = S(19, 11.5f);
        at += S(4, 0);
        for (const std::string &t : wrap(p, size, true, v.full() ? "Waiting for the host to start the match" : more_players(v.vacant()), rw)) { p.text(rx, at, size, true, TEXT, t); at += S(24, 13); }
        lights(rx, at + S(14, 5));
    }

    // ---- below: the start, or whether the host is sure
    if (v.hosting) {
        const float high = S(48, 18), by = foot - S(68, 23), ask = S(17, 10);
        if (sure_ == Choice::LEAVE) {
            const std::string yes = by_pad ? sign(Key::OK, "Close it") : "Close it", no = by_pad ? sign(Key::BACK, "Stay") : "Stay", t = "Close the lobby? Everybody has to leave it.";
            const float wide = p.width(ask, true, t) + S(18, 8) + line_width(p, text, true, yes) + line_width(p, text, true, no) + S(56, 24), be = S(34, 14);
            float right = x + (w + wide) / 2;
            if (button(right, by + (high - be) / 2, be, no, false, true)) sure_ = Choice::NONE;
            if (button(right, by + (high - be) / 2, be, yes, true, true)) { c.what = Choice::LEAVE; sure_ = Choice::NONE; }
            p.text(x + (w - wide) / 2, by + (high - ask) / 2 + S(1, 0), ask, true, TEXT, t);
        } else if (v.by_itself) {
            const std::string t = "The match starts by itself when everyone is here.";
            p.text(x + (w - p.width(S(16, 10), true, t)) / 2, by + (high - S(16, 10)) / 2, S(16, 10), true, SECOND, t);
        } else {
            const bool on = can_start(v);
            const std::string t = on ? by_pad ? sign(Key::START, " Start the match") : "Start the match"
                                     : v.full() ? "Getting the game ready for everyone" : "Start the match  (" + lower(more_players(v.vacant())) + ")";
            const float bw = std::max(S(380, 200), line_width(p, ask, true, t) + S(40, 20)), bx = x + (w - bw) / 2;
            const bool hot = on && p.mx >= bx && p.mx < bx + bw && p.my >= by && p.my < by + high;
            p.box(bx, by, bw, high, S(5, 2), on ? hot ? ACCENT_HOT : ACCENT : ROW);
            if (!on) p.frame(bx, by, bw, high, S(5, 2), 1, LINE);
            line(p, bx + (bw - line_width(p, ask, true, t)) / 2, by + (high - ask) / 2, ask, true, on ? ON_ACCENT : THIRD, t);
            if (on && chosen({ 2, BEGIN, 0 })) p.frame(bx - S(4, 2), by - S(4, 2), bw + S(8, 4), high + S(8, 4), S(8, 3), S(2, 1), few ? TEXT : ACCENT);
            if (hot && click) c.what = Choice::START;
        }
    }
    const std::string can = at_.kind == ASKER ? v.full() ? "Delete: turn away" : "Enter: let in     Delete: turn away" : at_.kind == GUEST ? "Delete: remove" : at_.kind == PLACE ? "Enter: close this place"
                          : at_.kind == ADD ? "Enter: add a place" : at_.kind == BEGIN ? "Enter: start" : "Arrow keys: choose";
    const std::string t = sure_ != Choice::NONE ? by_pad ? "" : "Enter: yes     Esc: no"
        : by_pad ? v.hosting ? "{^v} choose     " + sign(Key::BACK, "close the lobby") : sign(Key::BACK, "leave the lobby")
        : !v.hosting ? "Esc: leave the lobby" : few ? can + "     Esc: close the lobby" : "Arrow keys: choose     Enter: let in, start     Delete: turn away, remove     Esc: close the lobby";
    line(p, x + (w - line_width(p, hint, false, t)) / 2, foot, hint, false, THIRD, t);
    return done(c);
}

// ---- tests: AG_LOBBY_TEST="in Two; away Three; out Two; places 3; wait 500; start; close": each as soon as it can be done -----
class Script {
public:
    explicit Script(const char *text)
    {
        for (std::string all = text ? text : "", one; !all.empty();) {
            const size_t end = std::min(all.find(';'), all.size());
            one = all.substr(0, end);
            all.erase(0, end + 1);
            while (!one.empty() && one[0] == ' ') one.erase(0, 1);
            while (!one.empty() && one.back() == ' ') one.pop_back();
            if (!one.empty()) lines_.push_back(one);
        }
    }
    bool any() const { return !lines_.empty(); }
    Choice next(const View &v)
    {
        Choice c;
        if (lines_.empty()) return c;
        const std::string &l = lines_.front(), word = l.substr(0, l.find(' ')), rest = l.size() > word.size() ? l.substr(word.size() + 1) : "";
        auto who = [&](Person::Is is) -> uint32_t {
            for (const Person &p : v.people) if (p.is == is && !p.name.compare(0, rest.size(), rest) && (is != Person::INSIDE || p.ready)) return p.id;
            return 0;
        };
        if (!since_) since_ = clock_ms();
        if (word == "in" && !v.full()) { if ((c.id = who(Person::ASKS))) c.what = Choice::LET_IN; }
        else if (word == "away") { if ((c.id = who(Person::ASKS))) c.what = Choice::TURN_AWAY; }
        else if (word == "out") { if ((c.id = who(Person::INSIDE))) c.what = Choice::REMOVE; }
        else if (word == "places") c = { Choice::PLACES, 0, atoi(rest.c_str()) };
        else if (word == "start") { if (v.complete) c.what = Choice::START; }
        else if (word == "close") c.what = Choice::LEAVE;
        else if (word == "asks" ? !who(Person::ASKS) : word == "inside" ? v.inside() != atoi(rest.c_str()) : clock_ms() - since_ < (uint64_t)atoi(rest.c_str())) return c;   /* "asks NAME", "inside N", "wait MS" */
        else { lines_.erase(lines_.begin()); since_ = 0; return c; }
        if (c.what != Choice::NONE) { fprintf(stderr, "online: lobby test: %s\n", l.c_str()); lines_.erase(lines_.begin()); since_ = 0; }
        return c;
    }
private:
    std::vector<std::string> lines_;
    uint64_t since_ = 0;
};

// ---- all of it over the network core: port::Netplay, as the launcher or a CPS game has it built in ----------------------
template <class Net> class Lobby {
public:
    Door door;
    bool hosting = false, by_host = false;  // by_host: the host starts the match
    int most = 2;                           // players the game can have
    std::function<void(int)> set_places;    // for how many the match is, where the program keeps it
    Script script{ nullptr };
    bool by_test = false;                   // tests: started as soon as it can be
    bool closed = false;                    // the test closed it

    void begin(bool host, bool host_starts, int most_players)
    {
        hosting = host;
        by_host = host_starts;
        most = std::clamp(most_players, 2, 4);
        script = Script(getenv("AG_LOBBY_TEST"));
        by_test = host && !door.answers.empty() && !script.any();
        closed = false;
        back_.clear();
        last_ = View();
        last_at_ = 0;
    }
    View view(const Net &net, const std::string &code)
    {
        const uint64_t now = clock_ms();
        View v;
        v.hosting = hosting;
        v.code = code;
        v.places = v.most = net.Places();
        if (!hosting) {
            for (const auto &g : net.Guests()) {
                Person p;
                p.is = v.people.empty() ? Person::HOST : Person::INSIDE;
                p.id = (uint32_t)v.people.size() + 1;
                p.name = shown_name(g.name);
                p.ready = g.ready;
                p.me = g.me;
                p.seats = std::max(1, g.people);
                v.people.push_back(p);
            }
            if (!v.people.empty()) { last_ = v; last_at_ = now; }
            else if (now - last_at_ < 3000 && !last_.people.empty()) return last_;   /* (it comes in again: the host changed the places) */
            return v;
        }
        v.by_itself = !by_host;
        if (by_host) v.most = std::max(most, v.places);
        v.complete = net.Complete();
        v.listed = net.Listed();
        Person me;
        me.is = Person::HOST;
        me.me = me.ready = true;
        me.name = shown_name(net.OwnName());
        me.seats = std::max(1, net.OwnPeople());
        v.people.push_back(me);
        for (const auto &g : net.Guests()) {
            const Door::Asker *a = door.of(g.key);
            Person p;
            p.id = a ? a->id : 0;
            p.name = shown_name(g.name);
            p.known = a ? a->known : -1;
            p.ready = g.ready;
            p.seats = std::max(1, g.people);
            v.people.push_back(p);
        }
        for (const Person &p : back_)       /* (the same, seen by the host) */
            if (now - back_at_ < 2500 && v.inside() < v.places && std::none_of(v.people.begin(), v.people.end(), [&](const Person &o) { return o.id == p.id && o.is == Person::INSIDE; })) v.people.push_back(p);
        for (const Door::Asker &a : door.waiting()) {
            if (std::any_of(v.people.begin(), v.people.end(), [&](const Person &o) { return o.id == a.id && o.is == Person::INSIDE; })) continue;
            Person p;
            p.is = Person::ASKS;
            p.id = a.id;
            p.name = a.name;
            p.known = a.known;
            v.people.push_back(p);
        }
        return v;
    }
    void act(Net &net, const Choice &c)     // (LEAVE is the program's own)
    {
        if (c.what == Choice::LET_IN || c.what == Choice::TURN_AWAY) door.answer(c.id, c.what == Choice::LET_IN);
        if (c.what == Choice::REMOVE)
            for (const auto &g : net.Guests())
                if (const Door::Asker *a = door.of(g.key); a && a->id == c.id) {
                    net.TurnOut(g.key);
                    door.removed(c.id);
                    break;
                }
        if (c.what == Choice::START) net.StartMatch();
        if (c.what == Choice::PLACES && set_places) {
            const View v = view(net, "");
            const int n = std::clamp(c.places, std::max(2, v.inside()), v.most);
            if (n == v.places) return;
            back_.clear();
            for (Person p : v.people) if (p.is == Person::INSIDE) { p.ready = false; back_.push_back(p); }
            back_at_ = clock_ms();
            set_places(n);
            fprintf(stderr, "online: the match is for %d players now\n", n);
        }
    }
    void step(Net &net)                     // while waiting, again and again: the tests' host
    {
        if (!hosting || (!script.any() && !by_test)) return;
        const View v = view(net, "");
        const Choice c = script.any() ? script.next(v) : Choice{ v.complete && by_host ? Choice::START : Choice::NONE, 0, 0 };
        if (c.what == Choice::LEAVE) closed = true;
        else act(net, c);
    }
private:
    std::vector<Person> back_;              // those who come in again after the places have changed
    uint64_t back_at_ = 0, last_at_ = 0;
    View last_;
};
}
