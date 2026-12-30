// SPDX-License-Identifier: GPL-3.0-only
/* The launcher's pages with a controller and the arrow keys: everything that can be clicked can be reached.
 *
 * While a page is drawn, each thing that can be pressed says where it is (spot()), and a list that scrolls says where that
 * is (list()). A direction goes to the nearest thing that way: first in the same part of the page, then in the next part.
 * A thing that stands for a row of the page is chosen through the page (Page::sel), as it always was; any other has the
 * frame itself (Page::focus). While keys or a controller are used, the pointer counts as being on what has the frame:
 * so it looks and works as with the mouse, and a mouse that only lies there changes nothing.
 *
 * Nothing in here knows a page. What the keys do is in gui.cpp (focus_key); scripts/test_focus.sh tests the ways. */
#pragma once
#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string>
#include <vector>

namespace ag::focus {

/* the parts of a page: the menu at the left, the line of the title, the banner's buttons, the tabs over the games,
   the categories of a long page, its other buttons, the list that scrolls, and the line over it with what gets ready */
enum Part { SIDE, TOP, HERO, TABS, PARTS, BODY, LIST, READY };
/* HOME: where one comes in from another part (the tab that is shown, Play). STEPS: Left and Right change its value.
   LIVE: it works as soon as one is on it. TYPES: something is typed there. AREA: the list itself */
enum Is { HOME = 1, STEPS = 2, LIVE = 4, TYPES = 8, AREA = 16 };

struct Spot {
    ImVec2 a, b;
    int part = BODY;
    std::string name;                 /* the same in every drawing; no other one of its part has it */
    int row = -1;                     /* the row of the page it stands for */
    int of = -1;                      /* it stands for none, but it belongs to this row */
    unsigned is = 0;
    ImVec2 middle() const { return ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2); }
};
struct Place {                        /* where the frame is; without a name: where one comes in to that part */
    bool on = false;                  /* on a spot of its own; off: on the chosen row of the page */
    int part = BODY;
    std::string name;
    ImVec2 at;
};
struct Edge {                         /* what is round the chosen row of the list */
    bool first = true, last = true;   /* nothing above it, nothing below it */
    bool left = true, right = true;   /* a step to that side leaves the list (tiles: not in the middle of a line) */
    bool steps = false, opens = false;/* Left and Right change its value; Right opens it */
};
struct Step {
    enum What { STAY, OWN, TO, ROWS, BACK } what = STAY;   /* OWN: the page moves by itself. TO: to a spot. ROWS: to the list. BACK: out of the side menu */
    int spot = -1;
};

/* how far it is from one to the other in a direction; less than 0: it is not that way. Straight ahead counts before beside */
inline float away(const Spot &from, const Spot &to, int dx, int dy)
{
    const ImVec2 m = from.middle(), t = to.middle();
    const float ahead = dx > 0 ? to.a.x - from.b.x : dx < 0 ? from.a.x - to.b.x : dy > 0 ? to.a.y - from.b.y : from.a.y - to.b.y;
    if (ahead < -2) return -1;
    const float beside = dx ? std::max({ 0.f, to.a.y - from.b.y, from.a.y - to.b.y }) : std::max({ 0.f, to.a.x - from.b.x, from.a.x - to.b.x });
    return std::max(ahead, 0.f) + 3 * beside + .2f * std::fabs(dx ? t.y - m.y : t.x - m.x);
}
inline int nearest(const std::vector<Spot> &all, const Spot &from, int part, int dx, int dy)
{
    int best = -1;
    float least = FLT_MAX;
    for (int i = 0; i < (int)all.size(); i++) {
        if (all[(size_t)i].part != part || (all[(size_t)i].is & AREA) || &all[(size_t)i] == &from) continue;
        const float d = away(from, all[(size_t)i], dx, dy);
        if (d >= 0 && d < least) { least = d; best = i; }
    }
    return best;
}
inline int home_of(const std::vector<Spot> &all, int part)
{
    int any = -1;
    for (int i = 0; i < (int)all.size(); i++) if (all[(size_t)i].part == part && !(all[(size_t)i].is & AREA)) {
        if (all[(size_t)i].is & HOME) return i;
        if (any < 0) any = i;
    }
    return any;
}
/* the next part above or below, and where one comes in there: always one part after the other, however far to the side */
inline int next_part(const std::vector<Spot> &all, const Spot &from, int dy)
{
    int best = -1;
    float least = FLT_MAX;
    for (int i = 0; i < (int)all.size(); i++) {
        const Spot &s = all[(size_t)i];
        if (s.part == from.part || s.part == SIDE || s.part == PARTS) continue;
        const float ahead = dy > 0 ? s.a.y - from.b.y : from.a.y - s.b.y;
        if (ahead < -2) continue;
        const float d = std::max(ahead, 0.f) + .05f * std::fabs(s.middle().x - from.middle().x);
        if (d < least) { least = d; best = i; }
    }
    if (best < 0 || (all[(size_t)best].is & AREA)) return best;
    for (int i = 0; i < (int)all.size(); i++)
        if (all[(size_t)i].part == all[(size_t)best].part && (all[(size_t)i].is & (HOME | AREA))) return i;
    return best;
}
inline int find(const std::vector<Spot> &all, const Place &p)
{
    for (int i = 0; i < (int)all.size(); i++)
        if (all[(size_t)i].part == p.part && all[(size_t)i].name == p.name && !(all[(size_t)i].is & AREA)) return i;
    return -1;
}

/* where a direction leads. sel: the chosen row of the page. held: the key is held down, so one stays in the part */
inline Step step(const std::vector<Spot> &all, const Place &at, int sel, const Edge &e, int dx, int dy, bool held)
{
    int from = at.on ? find(all, at) : -1, area = -1;
    for (int i = 0; i < (int)all.size(); i++) {
        if (all[(size_t)i].is & AREA) area = i;
        else if (!at.on && sel >= 0 && all[(size_t)i].row == sel) from = i;
    }
    const bool own = !at.on || from < 0;
    if (from < 0 && area < 0) {       /* nothing has the frame yet: where one comes in */
        for (int part : { HERO, BODY, TOP, TABS }) if (const int i = home_of(all, part); i >= 0) return { Step::TO, i };
        return {};
    }
    const Spot &me = all[(size_t)(from >= 0 ? from : area)];
    if (me.part == SIDE) {
        if (dx) return { dx > 0 ? Step::BACK : Step::STAY };
        int i = nearest(all, me, SIDE, dx, dy);
        if (i < 0 && !held)           /* past the end: round to the other one */
            for (int k = 0; k < (int)all.size(); k++)
                if (all[(size_t)k].part == SIDE && (i < 0 || (all[(size_t)k].a.y - all[(size_t)i].a.y) * (float)dy < 0)) i = k;
        return i < 0 ? Step{} : Step{ Step::TO, i };
    }
    const bool listed = me.part == LIST, more = dy < 0 ? !e.first : !e.last;
    if (listed && own && (dx ? e.steps || (dx > 0 ? e.opens || !e.right : !e.left) : more)) return { Step::OWN };
    if (own && dx && (me.is & STEPS)) return { Step::OWN };
    if (from >= 0) if (const int i = nearest(all, me, me.part, dx, dy); i >= 0) return { Step::TO, i };
    if (listed && dy && more) return { Step::OWN };
    if (held) return {};
    if (dx > 0) {                     /* a list with the buttons of its chosen row beside it */
        if (const int i = listed ? nearest(all, me, BODY, dx, dy) : -1; i >= 0) return { Step::TO, i };
        return { me.part == PARTS ? Step::ROWS : Step::STAY };
    }
    if (dx < 0) {
        if (me.part == BODY && area >= 0 && all[(size_t)area].b.x <= me.a.x + 2) return { Step::ROWS };
        int i = me.part == BODY || listed ? home_of(all, PARTS) : -1;
        if (i < 0) i = home_of(all, SIDE);
        return i < 0 ? Step{} : Step{ Step::TO, i };
    }
    if (const int i = next_part(all, me, dy); i >= 0) return (all[(size_t)i].is & AREA) ? Step{ Step::ROWS } : Step{ Step::TO, i };
    return { listed && own && dy > 0 ? Step::OWN : Step::STAY };   /* (the end of a list: round to its start, as it always was) */
}

/* a direction is pressed: where one is afterwards. focus: the frame, left: where it was before the side menu, sel: the
   chosen row, first to end: the rows of the list, can(row): it can be chosen.
   OWN: the page moves by itself, as it always did. PRESS: what one is on now works at once */
enum Went { WENT, OWN_WAY, PRESS };
template <class Can> Went go(const std::vector<Spot> &all, Place &focus, Place &left, int &sel, int first, int end, const Edge &e, int dx, int dy, bool held, Can can)
{
    const Step to = step(all, focus, sel, e, dx, dy, held);
    switch (to.what) {
    case Step::STAY: break;
    case Step::OWN: focus = {}; return OWN_WAY;
    case Step::BACK: focus = left; break;
    case Step::ROWS:
        focus = {};
        if (sel < first || sel >= end || !can(sel))
            for (int k = 0; k < end - first; k++) if (const int i = dy < 0 ? end - 1 - k : first + k; can(i)) { sel = i; break; }
        break;
    case Step::TO: {
        const Spot &s = all[(size_t)to.spot];
        if (s.part == SIDE && !(focus.on && focus.part == SIDE)) left = focus;
        if (s.row >= 0) { sel = s.row; focus = {}; break; }
        if (s.of >= 0) sel = s.of;
        focus = { true, s.part, s.name, s.middle() };
        if (s.is & LIVE) return PRESS;
        break;
    }
    }
    return WENT;
}

/* ---- the page that is being drawn, or was drawn last ---- */
struct Drawing {
    std::vector<Spot> spots;
    std::string page;                 /* whose they are */
    size_t depth = 0;
    int first = 0, end = 0;           /* the rows of its list */
    bool keys = false;                /* keys or a controller are used; else the pointer */
    bool press = false;               /* OK on what has the frame */
    bool busy = false;                /* it is being drawn now */
    Place place;
    int sel = -1, here = -1;          /* the spot that has the frame */
    ImVec2 pointer;
    bool clicked = false;
};
inline Drawing now;

inline void begin(const std::string &page, size_t depth, const Place &place, int sel)
{
    ImGuiIO &io = ImGui::GetIO();
    now.spots.clear();
    now.page = page; now.depth = depth; now.place = place; now.sel = sel;
    now.first = now.end = 0;
    now.here = -1;
    now.busy = true;
    now.pointer = io.MousePos;
    now.clicked = io.MouseClicked[0];
    if (now.keys) { io.MousePos = ImVec2(-FLT_MAX, -FLT_MAX); io.MouseClicked[0] = io.MouseClicked[1] = false; }
}
/* something that can be pressed: said before it looks whether the pointer is on it */
inline void spot(ImVec2 a, ImVec2 b, int part, const std::string &name, int row = -1, unsigned is = 0, int of = -1)
{
    if (!now.busy) return;
    now.spots.push_back({ a, b, part, name, row, of, is });
    if (!now.keys) return;
    const Place &p = now.place;
    if (p.on ? part != p.part || name != p.name : row < 0 || row != now.sel) return;
    now.here = (int)now.spots.size() - 1;
    ImGui::GetIO().MousePos = now.spots.back().middle();
    if (p.on && now.press) ImGui::GetIO().MouseClicked[0] = true;
}
/* the list that scrolls: its rows from first to end */
inline void list(ImVec2 a, ImVec2 b, int first, int end)
{
    if (!now.busy || end <= first) return;
    now.first = first; now.end = end;
    now.spots.push_back({ a, b, LIST, "", -1, -1, AREA });
}
/* the frame is on a button and not in the list: the chosen row is not marked as strongly meanwhile */
inline bool elsewhere() { return now.busy && now.keys && now.place.on; }
/* drawn. What had the frame may be gone or be called something else now (Prepare: Play): then the nearest of its part.
   true: the place has changed, and the page wants to be drawn again */
inline bool finish(Place &place)
{
    ImGuiIO &io = ImGui::GetIO();
    if (now.keys) { io.MousePos = now.pointer; io.MouseClicked[0] = now.clicked; }
    now.busy = now.press = false;
    place = now.place;
    if (!place.on || !now.keys) return false;
    if (now.here >= 0) { place.at = now.spots[(size_t)now.here].middle(); return false; }
    int best = place.name.empty() ? home_of(now.spots, place.part) : -1;
    float least = best < 0 ? FLT_MAX : -1;
    for (int i = 0; i < (int)now.spots.size(); i++) {
        const Spot &s = now.spots[(size_t)i];
        if (s.part != place.part || (s.is & AREA)) continue;
        const ImVec2 m = s.middle();
        const float d = (m.x - place.at.x) * (m.x - place.at.x) + (m.y - place.at.y) * (m.y - place.at.y);
        if (d < least) { least = d; best = i; }
    }
    place.on = best >= 0 && now.spots[(size_t)best].row < 0;
    if (best >= 0) { place.name = now.spots[(size_t)best].name; place.at = now.spots[(size_t)best].middle(); }
    return true;
}

} // namespace ag::focus
