/* Neo Geo style menus (see neoui.h). */
#include "neoui.h"
#include "arcade_look.h"
#include "settings.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace neoui {

static ImFont *g_font = nullptr;

void load_font(const std::string &exe_dir)
{
    ImGuiIO &io = ImGui::GetIO();
    const std::string cands[] = {
        exe_dir + "/../../third_party/fonts/PressStart2P-Regular.ttf",
        exe_dir + "/fonts/PressStart2P-Regular.ttf",
        exe_dir + "/../share/neogeo-launcher/fonts/PressStart2P-Regular.ttf",
        "/usr/share/fonts/google-press-start-2p-fonts/PressStart2P-Regular.ttf",
    };
    ImFontConfig fc;
    fc.OversampleH = fc.OversampleV = 1;
    fc.PixelSnapH = true;
    for (auto &c : cands)
        if (ngl::file_exists(c) && (g_font = io.Fonts->AddFontFromFileTTF(c.c_str(), 16.0f, &fc))) return;
    g_font = io.Fonts->AddFontDefault();
}
ImFont *font() { return g_font; }

std::string upper(std::string s)
{
    for (auto &c : s) c = (char)toupper((unsigned char)c);
    return s;
}
std::string trim(const std::string &s)
{
    size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
std::string fit(const std::string &s, int chars)
{
    if (chars <= 0) return "";
    if ((int)s.size() <= chars) return s;
    return chars > 3 ? s.substr(0, (size_t)chars - 3) + "..." : s.substr(0, (size_t)chars);
}
void text(ImDrawList *dl, float x, float y, float size, ImU32 col, const std::string &t, float k)
{
    dl->AddText(g_font, size, ImVec2(x + k, y + k), COL_SHADOW, t.c_str());
    dl->AddText(g_font, size, ImVec2(x, y), col, t.c_str());
}

Row action(const std::string &label, std::function<void()> f, const std::string &desc, bool enabled)
{
    Row r; r.kind = ROW_ACTION; r.label = label; r.activate = std::move(f); r.desc = desc; r.enabled = enabled; return r;
}
Row page_row(const std::string &label, std::function<void()> open, const std::string &desc, bool enabled,
             std::function<std::string()> value)
{
    Row r; r.kind = ROW_PAGE; r.label = label; r.activate = std::move(open); r.desc = desc; r.enabled = enabled;
    r.value = std::move(value); return r;
}
Row choice(const std::string &label, std::vector<std::string> names, std::function<int()> get,
           std::function<void(int)> set, const std::string &desc)
{
    Row r; r.kind = ROW_CHOICE; r.label = label; r.desc = desc;
    auto n = std::make_shared<std::vector<std::string>>(std::move(names));
    r.value = [n, get]() { int v = get(); return v >= 0 && v < (int)n->size() ? (*n)[(size_t)v] : std::string("?"); };
    r.names = n;
    r.index = get;
    r.change = [n, get, set](int d) { int c = (int)n->size(); if (c) set(((get() + d) % c + c) % c); };
    return r;
}
Row number(const std::string &label, std::function<std::string()> value, std::function<void(int)> change,
           const std::string &desc)
{
    Row r; r.kind = ROW_NUMBER; r.label = label; r.value = std::move(value); r.change = std::move(change); r.desc = desc;
    return r;
}
Row header(const std::string &label) { Row r; r.kind = ROW_HEADER; r.label = label; r.enabled = false; return r; }
Row info(const std::string &label, const std::string &value)
{
    Row r; r.kind = ROW_INFO; r.label = label; r.enabled = false; std::string v = value; r.value = [v]() { return v; };
    return r;
}

static bool selectable(const Row &r) { return r.kind != ROW_HEADER && r.kind != ROW_INFO && r.enabled; }

static void move_sel(Page &pg, const std::vector<Row> &rows, int d)
{
    int n = (int)rows.size();
    if (!n) { pg.sel = -1; return; }
    int s = pg.sel;
    for (int k = 0; k < n; k++) {
        s = ((s + d) % n + n) % n;
        if (selectable(rows[(size_t)s])) { pg.sel = s; return; }
    }
    pg.sel = -1;
}

static void fix_sel(Page &pg, const std::vector<Row> &rows)
{
    if (pg.sel >= (int)rows.size()) pg.sel = (int)rows.size() - 1;
    if (pg.sel < 0 || !selectable(rows[(size_t)pg.sel])) {
        int s = pg.sel;
        pg.sel = s < 0 ? -1 : s - 1;
        move_sel(pg, rows, 1);
    }
}

void Menu::push(const std::string &title, std::function<std::vector<Row>()> build, std::function<bool(int, int)> on_key,
                const std::string &help, std::function<std::string()> subtitle)
{
    Page p;
    p.title = title; p.build = std::move(build); p.on_key = std::move(on_key); p.help = help;
    p.subtitle = std::move(subtitle);
    pages.push_back(std::move(p));
}

void Menu::pop()
{
    if (pages.size() > 1) pages.pop_back();
    else if (on_close) on_close();
}

void Menu::say(const std::string &t, Uint32 ms)
{
    note_ = t;
    note_since_ = SDL_GetTicks();
    note_until_ = note_since_ + ms;
    ++revision_;
}

/* text in a field of `chars` columns. Too long: cut with "...", or with scroll the whole text runs through the
   field after a pause (1.5 s), smoothly at 5 characters per second, rests 1.5 s at its end and starts over */
static void field(ImDrawList *dl, float x, float y, float sz, ImU32 col, const std::string &t, int chars, float k,
                  Uint32 now, Uint32 since, bool scroll, Uint32 *redraw_in_ms)
{
    if (chars <= 0) return;
    if ((int)t.size() <= chars || !scroll) { text(dl, x, y, sz, col, fit(t, chars), k); return; }
    const float cw = 8 * k, speed = 40 * k;            /* pixels per second */
    const Uint32 wait = 1500, rest = 1500;
    float over = ((float)t.size() - chars) * cw;
    Uint32 run = (Uint32)(over / speed * 1000), e = (now - since) % (wait + run + rest);
    if (redraw_in_ms) {
        Uint32 next;
        if (e < wait) next = wait - e;
        else if (e < wait + run) next = 50 - (e - wait) % 50;   /* 20 Hz while scrolling */
        else next = wait + run + rest - e;
        *redraw_in_ms = std::min(*redraw_in_ms, next);
    }
    if (e < wait) { text(dl, x, y, sz, col, fit(t, chars), k); return; }
    float off = e < wait + run ? (e - wait) * speed / 1000 : over;
    off = std::floor(off / k) * k;                     /* whole pixels of the 8x8 font */
    dl->PushClipRect(ImVec2(x, y - 2 * k), ImVec2(x + chars * cw, y + sz + 2 * k), true);
    text(dl, x - off, y, sz, col, t, k);
    dl->PopClipRect();
}

void Menu::show_tab(int tab)
{
    if (tabs.empty()) return;
    tab_sel_.resize(tabs.size(), -1);
    if (!pages.empty()) tab_sel_[(size_t)tab_] = pages.front().sel;
    tab_ = std::clamp(tab, 0, (int)tabs.size() - 1);
    pages.clear();
    push(upper(tabs[(size_t)tab_].name), tabs[(size_t)tab_].build);
    pages.back().sel = tab_sel_[(size_t)tab_];
    zone_ = ROWS;
    armed_ = -1;
    ++revision_;
}

void Menu::open_tabs()
{
    show_tab(0);
    if (!pad_used) return;
    for (size_t i = 0; i < commands.size(); i++) if (commands[i].primary) { zone_ = BAR; bar_at_ = (int)i; }
}

void Menu::run_command(int i, int d)
{
    const Command c = commands[(size_t)i];      /* (a copy: it may close the menu) */
    zone_ = BAR; bar_at_ = i;
    if (c.twice && armed_ != i) { armed_ = i; say("Choose " + c.label + " again. " + c.desc, 6000); return; }
    armed_ = -1;
    if (c.run) c.run(c.value && !d ? 1 : d);
}

void Menu::input(int key)
{
    if (pages.empty()) return;
    ++revision_;
    ++did_.keys;
    if (grab && grab(key)) return;
    if (!tabs.empty()) {                        /* the menu over a game: its commands, categories and rows */
        const int asked = armed_;
        if (key != K_OK) { armed_ = -1; if (asked >= 0) note_.clear(); }
        const bool root = pages.size() == 1;
        const int n = (int)tabs.size();
        if ((root || tabs_over_) && (key == K_PGUP || key == K_PGDN)) {   /* (the tabs and their buttons stay in sight on a page under one) */
            show_tab((tab_ + (key == K_PGUP ? n - 1 : 1)) % n);
            return;
        }
        if (zone_ == BAR && key != K_BACK) {
            const int all = (int)commands.size(), to = bar_at_ + (key == K_LEFT ? -1 : 1);
            if (key == K_LEFT || key == K_RIGHT) bar_at_ = repeated ? std::clamp(to, 0, all - 1) : (to + all) % all;   /* (round, but not while it is held) */
            else if (key == K_DOWN) zone_ = tabs_over_ ? RAIL : ROWS;
            else if (key == K_OK) run_command(bar_at_, 0);
            return;
        }
        if (zone_ == RAIL && key != K_BACK && tabs_over_) {
            if (key == K_LEFT || key == K_RIGHT) { show_tab((tab_ + (key == K_LEFT ? n - 1 : 1)) % n); zone_ = RAIL; }
            else if (key == K_UP) zone_ = BAR;
            else if (key == K_DOWN || key == K_OK) zone_ = ROWS;
            return;
        }
        if (zone_ == RAIL && key != K_BACK) {
            if (key == K_UP && tab_ == 0) zone_ = BAR;
            else if (key == K_UP || key == K_DOWN) { if (tab_ + 1 < (int)tabs.size() || key == K_UP) { show_tab(tab_ + (key == K_UP ? -1 : 1)); zone_ = RAIL; } }
            else if (key == K_RIGHT || key == K_OK) zone_ = ROWS;
            return;
        }
        if (key == K_UP || (key == K_LEFT && root)) {
            Page &at = pages.back();
            const std::vector<Row> rows = at.build();
            fix_sel(at, rows);
            bool above = false;
            for (int i = 0; i < at.sel; i++) above |= selectable(rows[(size_t)i]);
            if (key == K_UP && !above && !(at.informs() && at.scroll > 0)) { zone_ = tabs_over_ ? RAIL : BAR; return; }
            if (key == K_LEFT && !tabs_over_ && (at.sel < 0 || !rows[(size_t)at.sel].change)) { zone_ = RAIL; return; }
        }
    }
    size_t depth = pages.size();
    Page &pg = pages.back();
    std::vector<Row> rows = pg.build();
    fix_sel(pg, rows);
    if (pg.on_key && pg.on_key(key, pg.sel)) return;
    if (pages.size() != depth) return;
    if (pg.tabs > 1 && (key == K_PGUP || key == K_PGDN)) { pg.tab_step += key == K_PGUP ? -1 : 1; return; }   /* a page shown by category */
    if (pg.informs()) {                         /* nothing to choose is shown: the keys move the view, and a row that is not shown is not used */
        const bool fast = key == K_FAST_UP || key == K_FAST_DOWN, up = key == K_UP || key == K_FAST_UP;
        if (up || fast || key == K_DOWN) { pg.scroll = std::clamp(pg.scroll + (up ? -52.f : 52.f) * (fast ? 3 : 1), 0.f, pg.extent); return; }
        if (key == K_LEFT && pages.size() > 1) pop();
        if (key == K_LEFT || key == K_RIGHT || key == K_OK) return;
    }
    switch (key) {
    case K_UP: move_sel(pg, rows, -1); break;
    case K_DOWN: move_sel(pg, rows, 1); break;
    case K_PGUP: for (int i = 0; i < 10; i++) move_sel(pg, rows, -1); break;
    case K_PGDN: for (int i = 0; i < 10; i++) move_sel(pg, rows, 1); break;
    case K_FAST_UP: case K_FAST_DOWN: {         /* (it stops at the ends) */
        const int d = key == K_FAST_UP ? -1 : 1, first = pg.tabs > 1 ? pg.tab_first : 0, end = pg.tabs > 1 ? pg.tab_end : (int)rows.size();
        for (int i = pg.sel + d, k = 0; i >= first && i < end && k < 5; i += d) if (selectable(rows[(size_t)i])) { pg.sel = i; k++; }
        break;
    }
    case K_BACK: pop(); break;
    case K_LEFT: case K_RIGHT: case K_OK: {
        if (pg.sel < 0) break;
        Row &r = rows[(size_t)pg.sel];
        bool stepper = r.kind == ROW_CHOICE || r.kind == ROW_NUMBER;
        if (key != K_OK && r.change && (stepper || r.kind == ROW_PAGE)) { ++did_.done; r.change(key == K_LEFT ? -1 : 1); }
        else if (key == K_RIGHT && r.kind == ROW_PAGE && r.activate) { ++did_.done; r.activate(); }   /* Right enters a page */
        else if (key == K_LEFT && !stepper && pages.size() > 1) pop();               /* Left goes back */
        else if (key == K_OK && stepper && r.change) { ++did_.done; r.change(1); }
        else if (key == K_OK && r.activate) { ++did_.done; r.activate(); }
        break;
    }
    default: break;
    }
}

void Menu::capture(std::function<bool(const SDL_Event *)> f, Uint32 ms)
{
    capture_ = std::move(f);
    capture_until_ = SDL_GetTicks() + ms;
    ++revision_;
}
int Menu::capture_seconds_left() const
{
    Uint32 now = SDL_GetTicks();
    return capture_ && now < capture_until_ ? (int)((capture_until_ - now + 999) / 1000) : 0;
}

void in_use(const SDL_Event &e, bool &pad, SDL_JoystickID &id)
{
    if (e.type == SDL_CONTROLLERBUTTONDOWN) { pad = true; id = e.cbutton.which; }
    else if (e.type == SDL_CONTROLLERAXISMOTION && std::abs(e.caxis.value) > 20000) { pad = true; id = e.caxis.which; }
    else if (e.type == SDL_KEYDOWN || e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEWHEEL ||
             (e.type == SDL_MOUSEMOTION && std::abs(e.motion.xrel) + std::abs(e.motion.yrel) > 3)) pad = false;   /* (more than a table that is bumped) */
}
bool began_by_pad()
{
    const char *t = getenv("AG_BY_PAD");
    return t && *t == '1';
}

bool Menu::key_event(const SDL_Event *e)
{
    if (capture_) {
        bool key = e->type == SDL_KEYDOWN;
        if ((key && !e->key.repeat) || e->type == SDL_CONTROLLERBUTTONDOWN || e->type == SDL_CONTROLLERAXISMOTION) {
            auto f = capture_;
            if (f(e)) { capture_ = nullptr; ignore_held(); ++revision_; }
        }
        return key;
    }
    if (e->type != SDL_KEYDOWN) return false;
    pad_used = false;
    bool rep = repeated = e->key.repeat != 0;
    switch (e->key.keysym.scancode) {
    case SDL_SCANCODE_UP: input(K_UP); return true;
    case SDL_SCANCODE_DOWN: input(K_DOWN); return true;
    case SDL_SCANCODE_LEFT: input(K_LEFT); return true;
    case SDL_SCANCODE_RIGHT: input(K_RIGHT); return true;
    case SDL_SCANCODE_PAGEUP: input(K_PGUP); return true;
    case SDL_SCANCODE_PAGEDOWN: input(K_PGDN); return true;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE: if (!rep) input(K_OK); return true;
    case SDL_SCANCODE_BACKSPACE: case SDL_SCANCODE_ESCAPE: if (!rep) input(K_BACK); return true;
    case SDL_SCANCODE_Q: case SDL_SCANCODE_E:   /* (as in the CPS games' menu) */
        if (tabs.empty()) return false;
        if (!rep) input(e->key.keysym.scancode == SDL_SCANCODE_Q ? K_PGUP : K_PGDN);
        return true;
    case SDL_SCANCODE_TAB: if (!rep) input(K_SELECT); return true;
    case SDL_SCANCODE_F2: if (!rep) input(K_Y); return true;
    default: return false;
    }
}

void Menu::poll(const std::vector<SDL_GameController *> &pads)
{
    if (capture_) {
        if (SDL_GetTicks() >= capture_until_) { capture_ = nullptr; ignore_held(); say("NO INPUT - NOT CHANGED"); }
        return;
    }
    PadState s{};
    int ax = 0, ay = 0, fast = 0;              /* of the stick that leans the most; the right one, up and down */
    for (auto *c : pads) {
        if (!c || !SDL_GameControllerGetAttached(c)) continue;
        const int x = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX), y = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY);
        if (std::max(std::abs(x), std::abs(y)) > std::max(std::abs(ax), std::abs(ay))) { ax = x; ay = y; }
        const int ry = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_RIGHTY);
        if (std::abs(ry) > std::abs(fast)) fast = ry;
        bool in_use = std::max({ std::abs(x), std::abs(y), std::abs(ry) }) > 20000;
        for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX; b++) in_use |= SDL_GameControllerGetButton(c, (SDL_GameControllerButton)b) != 0;
        if (in_use) used_pad = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(c));
        s.up |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_UP) != 0;
        s.down |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_DOWN) != 0;
        s.left |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_LEFT) != 0;
        s.right |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_RIGHT) != 0;
        s.a |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_A) != 0;
        s.b |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_B) != 0;
        s.x |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_X) != 0;
        s.y |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_Y) != 0;
        s.lb |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_LEFTSHOULDER) != 0;
        s.rb |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) != 0;
        s.start |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_START) != 0;
        s.select |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_BACK) != 0;
        s.lt |= SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000;
        s.rt |= SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000;
    }
    /* the stick: only the way it leans the most, so a slanted push is one direction and not two in turn; once it counts it
       does so until it is well back */
    if (std::max(std::abs(ax), std::abs(ay)) > (leaning_ ? 12000 : 20000)) {
        if (!leaning_) across_ = std::abs(ax) > std::abs(ay);
        else if (std::abs(across_ ? ay : ax) > std::abs(across_ ? ax : ay) * 1.4f) across_ = !across_;
        leaning_ = true;
        (across_ ? (ax < 0 ? s.left : s.right) : (ay < 0 ? s.up : s.down)) = true;
    } else leaning_ = false;
    if (quiet_until_) {                        /* (back from a game: what is held, or comes in only now, does not count) */
        if (!SDL_TICKS_PASSED(SDL_GetTicks(), quiet_until_)) { ignore_held(); return; }
        quiet_until_ = 0;
        ignore_held();
    }
    if (s.up || s.down || s.left || s.right || s.a || s.b || s.x || s.y || s.lb || s.rb || s.start || s.select || s.lt || s.rt) {
        if (!pad_used) { pad_used = true; ++revision_; }
    }
    Uint32 now = SDL_GetTicks();
    int dir = s.up ? K_UP : s.down ? K_DOWN : s.left ? K_LEFT : s.right ? K_RIGHT : 0;
    repeated = false;
    if (rep_dir_ == -1) { if (!dir) rep_dir_ = 0; }   /* held since ignore_held(): wait for the release */
    else {
        const int before = rep_dir_;
        rep_dir_ = dir;                               /* (first: what the key does may call ignore_held) */
        if (dir && dir != before) { rep_next_ = now + 350; input(dir); }
        else if (dir && now >= rep_next_) { rep_next_ = now + 70; repeated = true; input(dir); repeated = false; }
    }
    const int fast_dir = dir || std::abs(fast) < 16000 ? 0 : fast < 0 ? K_FAST_UP : K_FAST_DOWN;
    if (rep_dir_ != -1 && fast_dir && (fast_dir != fast_dir_ || now >= fast_next_)) {
        if (!pad_used) { pad_used = true; ++revision_; }
        repeated = fast_dir == fast_dir_;
        fast_next_ = now + (repeated ? 150 : 400);
        fast_dir_ = fast_dir;
        input(fast_dir);
        repeated = false;
    } else if (!fast_dir) fast_dir_ = 0;
    if (s.a && !prev_.a) input(K_OK);
    if (s.b && !prev_.b) input(K_BACK);
    if (s.x && !prev_.x) input(K_X);
    if (s.y && !prev_.y) input(K_Y);
    if (s.lb && !prev_.lb) input(K_PGUP);
    if (s.rb && !prev_.rb) input(K_PGDN);
    if (s.start && !prev_.start) input(K_START);
    if (s.select && !prev_.select) input(K_SELECT);
    if (s.lt && !prev_.lt) input(K_LT);
    if (s.rt && !prev_.rt) input(K_RT);
    prev_ = s;
}

void Menu::ignore_held(Uint32 ms)
{
    if (ms) quiet_until_ = std::max<Uint32>(SDL_GetTicks() + ms, 1);
    prev_ = PadState{ true, true, true, true, true, true, true, true, true, true, true, true, true, true };
    rep_dir_ = -1;
    rep_next_ = SDL_GetTicks() + 100000;
}

float pixel_scale(int text_size, ImVec2 ref)
{
    /* the largest integer scale that keeps a virtual screen of 360x270 (large), 480x360 (medium) or 600x450
       (small) inside the area. 1080p: 4/3/2, 1440p: 5/4/3, 2160p: 8/6/4 */
    static const float vh[] = { 450.0f, 360.0f, 270.0f };
    float h0 = vh[std::clamp(text_size, 0, 2)], w0 = h0 * 4 / 3;
    return std::max(1.0f, std::floor(std::min(ref.y / h0, ref.x / w0)));
}

void Menu::draw(ImDrawList *dl, ImVec2 pos, ImVec2 size, const Style &st, Uint32 *redraw_in_ms)
{
    if (pages.empty()) return;
    Page &pg = pages.back();
    std::vector<Row> rows = pg.build();
    fix_sel(pg, rows);
    float W = size.x, H = size.y;
    ImVec2 ref(st.scale_ref.x > 0 ? st.scale_ref.x : W, st.scale_ref.y > 0 ? st.scale_ref.y : H);
    float k = pixel_scale(st.text_size, ref);
    float sz = 8 * k, lh = 14 * k, cw = 8 * k;
    Uint32 now = SDL_GetTicks();
    auto draw_field = [&](float x, float ty, ImU32 color, const std::string &value, int chars, Uint32 since, bool scroll) {
        field(dl, x, ty, sz, color, value, chars, k, now, since, scroll, redraw_in_ms);
    };
    if (redraw_in_ms && capture_ && !SDL_TICKS_PASSED(now, capture_until_))
        *redraw_in_ms = std::min(*redraw_in_ms, (capture_until_ - now - 1) % 1000 + 1);
    int cols = std::min(st.max_cols, (int)((W - 16 * k) / cw));
    float bw = cols * cw, x0 = pos.x + std::floor((W - bw) / 2), y = pos.y + 12 * k;
    if (st.background_alpha > 0) {
        float bx0 = st.fit_width ? x0 - 12 * k : pos.x, bx1 = st.fit_width ? x0 + bw + 12 * k : pos.x + W;
        dl->AddRectFilled(ImVec2(bx0, pos.y), ImVec2(bx1, pos.y + H), IM_COL32(0, 0, 0, st.background_alpha));
    }
    text(dl, x0, y, sz, COL_RED, st.brand, k);
    if (pages.size() != seen_depth_ || pg.sel != seen_sel_ || pg.title != seen_title_) {
        seen_depth_ = pages.size(); seen_sel_ = pg.sel; seen_title_ = pg.title; sel_since_ = now;
    }
    draw_field(x0 + ((int)st.brand.size() + 1) * cw, y, COL_WHITE, upper(st.heading), cols - (int)st.brand.size() - 1, 0, true);
    y += lh;
    std::string sub = pg.subtitle ? pg.subtitle() : "";
    int sub_chars = std::min((int)sub.size(), cols / 2);
    draw_field(x0, y, COL_YELLOW, pg.title, cols - sub_chars - 1, sel_since_, true);
    if (!sub.empty()) text(dl, x0 + bw - sub_chars * cw, y, sz, COL_CYAN, fit(sub, sub_chars), k);
    y += 10 * k;
    dl->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + bw, y + 2 * k), COL_RED);
    dl->AddRectFilled(ImVec2(x0, y + 2 * k), ImVec2(x0 + bw, y + 3 * k), COL_DARKRED);
    y += 8 * k + lh;   /* one empty line below the bar: room for the scroll arrow */
    float bottom_lines = st.status.empty() ? 2.0f : 3.0f;
    float list_bottom = pos.y + H - (12 + bottom_lines * 12) * k;
    int visible = pg.visible = std::max(1, (int)((list_bottom - y - 6 * k) / lh));   /* 6 px below the list: down arrow */
    int n = (int)rows.size();
    if (pg.sel >= 0) {
        if (pg.sel < pg.top) pg.top = pg.sel;
        if (pg.sel >= pg.top + visible) pg.top = pg.sel - visible + 1;
    }
    pg.top = std::clamp(pg.top, 0, std::max(0, n - visible));
    /* scroll arrows: filled triangles at the right edge, up in the empty line below the bar, down below the list */
    float ax = x0 + bw - 4 * k;
    if (pg.top > 0) {
        float ty = y - 13 * k;
        dl->AddTriangleFilled(ImVec2(ax - 4 * k, ty + 5 * k), ImVec2(ax + 4 * k, ty + 5 * k), ImVec2(ax, ty), COL_WHITE);
    }
    for (int i = pg.top; i < n && i < pg.top + visible; i++) {
        const Row &r = rows[(size_t)i];
        bool sel = i == pg.sel;
        float ry = y + (i - pg.top) * lh;
        if (r.kind == ROW_HEADER) { text(dl, x0 + 2 * cw, ry, sz, COL_RED, fit(r.label, cols - 2), k); continue; }
        if (sel) {
            dl->AddRectFilled(ImVec2(x0 - 2 * k, ry - 3 * k), ImVec2(x0 + bw + 2 * k, ry + sz + 3 * k), IM_COL32(150, 16, 16, 150));
            float tx = x0 + 2 * k;   /* cursor triangle like the system menus */
            dl->AddTriangleFilled(ImVec2(tx, ry), ImVec2(tx, ry + 7 * k), ImVec2(tx + 4 * k, ry + 3.5f * k), COL_YELLOW);
        }
        ImU32 lc = r.kind == ROW_INFO ? COL_GREY : !r.enabled ? COL_GREY : sel ? COL_YELLOW : COL_WHITE;
        std::string val = r.value ? r.value() : "";
        int vmax = cols / 2 - 2;
        int val_chars = 0;
        if (r.kind == ROW_CHOICE || r.kind == ROW_NUMBER) val_chars = std::min((int)val.size(), vmax) + 4;
        else if (r.kind == ROW_PAGE && r.change) val_chars = std::min((int)val.size(), vmax) + 6;
        else if (r.kind == ROW_PAGE) val_chars = (val.empty() ? 0 : std::min((int)val.size(), vmax) + 1) + 2;
        else if (!val.empty()) val_chars = std::min((int)val.size(), vmax) + 1;
        draw_field(x0 + 2 * cw, ry, lc, r.label, cols - 2 - val_chars - 1, sel_since_, sel);
        int vw = std::min((int)val.size(), vmax);
        float right = x0 + bw;
        ImU32 vc = r.value_col ? r.value_col : COL_CYAN;
        if (r.kind == ROW_CHOICE || r.kind == ROW_NUMBER) {
            float vx = right - (vw + 2) * cw, ay = ry + 3.5f * k;
            ImU32 ac = sel ? COL_YELLOW : COL_GREY;
            dl->AddTriangleFilled(ImVec2(vx - cw + 4 * k, ay - 3.5f * k), ImVec2(vx - cw + 4 * k, ay + 3.5f * k), ImVec2(vx - cw, ay), ac);
            draw_field(vx, ry, sel ? COL_WHITE : vc, val, vw, sel_since_, sel);
            float ex = right - cw;
            dl->AddTriangleFilled(ImVec2(ex + 2 * k, ay - 3.5f * k), ImVec2(ex + 2 * k, ay + 3.5f * k), ImVec2(ex + 6 * k, ay), ac);
        } else if (r.kind == ROW_PAGE && r.change) {      /* value with arrows (Left/Right), then ">" */
            float vx = right - (vw + 4) * cw, ay = ry + 3.5f * k;
            ImU32 ac = sel ? COL_YELLOW : COL_GREY;
            dl->AddTriangleFilled(ImVec2(vx - cw + 4 * k, ay - 3.5f * k), ImVec2(vx - cw + 4 * k, ay + 3.5f * k), ImVec2(vx - cw, ay), ac);
            draw_field(vx, ry, sel && !r.value_col ? COL_WHITE : vc, val, vw, sel_since_, sel);
            float ex = right - 3 * cw;
            dl->AddTriangleFilled(ImVec2(ex + 2 * k, ay - 3.5f * k), ImVec2(ex + 2 * k, ay + 3.5f * k), ImVec2(ex + 6 * k, ay), ac);
            text(dl, right - cw, ry, sz, lc, ">", k);
        } else if (r.kind == ROW_PAGE) {
            if (!val.empty()) draw_field(right - (vw + 2) * cw, ry, vc, val, vw, sel_since_, sel);
            text(dl, right - cw, ry, sz, lc, ">", k);
        } else if (!val.empty()) {
            draw_field(right - vw * cw, ry, r.value_col ? r.value_col : r.kind == ROW_INFO ? COL_WHITE : vc, val, vw, sel_since_, sel);
        }
    }
    if (pg.top + visible < n) {
        float ty = y + visible * lh - 1 * k;
        dl->AddTriangleFilled(ImVec2(ax - 4 * k, ty), ImVec2(ax + 4 * k, ty), ImVec2(ax, ty + 5 * k), COL_WHITE);
    }
    float by = pos.y + H - (bottom_lines * 12 + 6) * k;
    dl->AddRectFilled(ImVec2(x0, by - 6 * k), ImVec2(x0 + bw, by - 5 * k), COL_DARKRED);
    std::string inf;
    Uint32 inf_since = sel_since_;
    if (!note_.empty() && !SDL_TICKS_PASSED(now, note_until_)) {
        inf = upper(note_);
        inf_since = note_since_;
        if (redraw_in_ms) *redraw_in_ms = std::min(*redraw_in_ms, note_until_ - now);
    } else if (pg.sel >= 0 && pg.sel < n) inf = upper(rows[(size_t)pg.sel].desc);
    if (!inf.empty()) draw_field(x0, by, COL_GREY, inf, cols, inf_since, true);
    by += 12 * k;
    if (!st.status.empty()) { text(dl, x0, by, sz, COL_CYAN, fit(upper(st.status), cols), k); by += 12 * k; }
    std::string help = !pg.help.empty() ? pg.help : (int)st.help.size() <= cols ? st.help : "A:OK B:BACK <>:CHANGE";
    text(dl, x0, by, sz, COL_WHITE, fit(help, cols), k);
}

/* ---- ArcadeRecomp: the launcher's pages in the Arcade Launcher look (arcade_look.h) ------------------------------
   The same pages and rows as draw(), as cards of rows in a normal font, and with the mouse: the pointer picks a row,
   a click opens or changes it (the left arrow of a choice steps back), the wheel moves, the right button or "Back"
   goes back. What a click does is run after the drawing, through input(), exactly as the key would. */
bool Menu::note(std::string *text, Uint32 *age, Uint32 *left) const
{
    const Uint32 now = SDL_GetTicks();
    if (note_.empty() || SDL_TICKS_PASSED(now, note_until_)) return false;
    if (text) *text = note_;
    if (age) *age = now - note_since_;
    if (left) *left = note_until_ - now;
    return true;
}

void Menu::draw_modern(ImDrawList *dl, ImVec2 pos, ImVec2 size, const Style &st, float s, Uint32 *redraw_in_ms)
{
    using namespace arcade;
    if (pages.empty()) return;
    Page &pg = pages.back();
    std::vector<Row> rows = pg.build();
    fix_sel(pg, rows);
    Uint32 now = SDL_GetTicks();
    if (redraw_in_ms && capture_ && !SDL_TICKS_PASSED(now, capture_until_))
        *redraw_in_ms = std::min(*redraw_in_ms, (capture_until_ - now - 1) % 1000 + 1);
    ImGuiIO &io = ImGui::GetIO();
    ImFont *fr = regular(), *fb = semibold();
    const float W = size.x, H = size.y;
    const float cw = std::min(W - 40 * s, 860 * s), x0 = pos.x + std::floor((W - cw) / 2);
    float y = pos.y + 22 * s;
    int pending = 0, times = 1;
    const bool mouse = !capture_;
    const bool can_back = pages.size() > 1 || (bool)on_close;

    float tx = x0;
    if (can_back) {
        if (button(dl, ImVec2(x0, y), ImVec2(x0 + 84 * s, y + 34 * s), "<  Back", SECONDARY, s) && mouse) pending = K_BACK;
        tx = x0 + 100 * s;
    }
    std::string sub = pg.subtitle ? nice(pg.subtitle()) : "";
    float sub_w = 0;
    if (!sub.empty()) {
        sub = fit_end(fr, 14 * s, sub, cw * 0.45f);
        sub_w = text_w(fr, 14 * s, sub);
        arcade::text(dl, fr, 14 * s, x0 + cw - sub_w, y + 10 * s, SECOND, sub);
    }
    arcade::text(dl, fb, 25 * s, tx, y, TEXT, fit_end(fb, 25 * s, nice(pg.title), cw - (tx - x0) - sub_w - 16 * s));
    y += 54 * s;

    const float rh = 52 * s, footer = 84 * s;
    const float list_bottom = pos.y + H - footer;
    int visible = pg.visible = std::max(1, (int)((list_bottom - y) / rh));
    int n = (int)rows.size();
    if (pg.sel >= 0) {
        if (pg.sel < pg.top) pg.top = pg.sel;
        if (pg.sel >= pg.top + visible) pg.top = pg.sel - visible + 1;
    }
    pg.top = std::clamp(pg.top, 0, std::max(0, n - visible));
    /* a heading directly above the first row shown stays in view when there is room */
    if (pg.top > 0 && pg.sel >= 0 && rows[(size_t)pg.top - 1].kind == ROW_HEADER && pg.sel < pg.top - 1 + visible) pg.top--;
    const bool moved = io.MouseDelta.x != 0 || io.MouseDelta.y != 0;
    const int end = std::min(n, pg.top + visible);
    for (int i = pg.top; i < end;) {
        if (rows[(size_t)i].kind == ROW_HEADER) {
            float ry = y + (i - pg.top) * rh;
            grad_rect(dl, ImVec2(x0 + 2 * s, ry + rh - 22 * s), ImVec2(x0 + 6 * s, ry + rh - 8 * s), HOT1, HOT2, 2 * s, 0, true);
            arcade::text(dl, fb, 12.5f * s, x0 + 14 * s, ry + rh - 24 * s, SECOND, fit_end(fb, 12.5f * s, upper(rows[(size_t)i].label), cw - 20 * s));
            i++;
            continue;
        }
        int j = i;
        while (j < end && rows[(size_t)j].kind != ROW_HEADER) j++;
        for (int r_i = i; r_i < j; r_i++) {
            const Row &r = rows[(size_t)r_i];
            float ry = y + (r_i - pg.top) * rh;
            ImVec2 a(x0, ry + 3 * s), b(x0 + cw, ry + rh - 3 * s);   /* a bar of its own */
            bool can = selectable(r), hot = mouse && over(a, b);
            if (hot && moved && can) pg.sel = r_i;
            bool sel = r_i == pg.sel;
            if (sel) {
                glow(dl, a, b, ACCENT_SOFT, 12 * s, 8 * s);
                grad_rect(dl, a, b, CONTROL_ACTIVE, SURFACE_HI, 12 * s);
                dl->AddRect(a, b, ACCENT, 12 * s, 0, 1.5f * s);
                grad_rect(dl, ImVec2(a.x, a.y + 9 * s), ImVec2(a.x + 4 * s, b.y - 9 * s), HOT1, HOT2, 2 * s, 0, true);
            } else {
                dl->AddRectFilled(a, b, hot && can ? SURFACE_HI : SURFACE, 12 * s);
                dl->AddRect(a, b, hot && can ? CONTROL_ACTIVE : ROW_LINE, 12 * s, 0, 1.0f);
            }
            const float size_l = 15 * s, ty = ry + (rh - text_h(fr, size_l)) / 2;
            std::string val = r.value ? r.value() : "";
            val = nice(val);
            const bool stepper = r.kind == ROW_CHOICE || r.kind == ROW_NUMBER;
            const bool arrows = stepper || (r.kind == ROW_PAGE && r.change);
            const float right = x0 + cw - 22 * s;
            float vmax = cw * 0.42f, vx_end = right;
            if (r.kind == ROW_PAGE) {             /* ">" at the right edge */
                float cx = right - 4 * s, cy = ry + rh / 2;
                ImVec2 pts[3] = { ImVec2(cx - 4 * s, cy - 6 * s), ImVec2(cx + 2 * s, cy), ImVec2(cx - 4 * s, cy + 6 * s) };
                dl->AddPolyline(pts, 3, !r.enabled ? THIRD : sel ? ACCENT : SECOND, 0, 2.0f * s);
                vx_end = right - 18 * s;
            }
            float left_arrow = 0;
            if (arrows) vx_end -= 16 * s;
            ImU32 vc = r.value_col == COL_GREEN ? SUCCESS : r.value_col == COL_RED ? DANGER
                     : r.value_col == COL_ORANGE || r.value_col == COL_YELLOW ? WARN
                     : r.value_col == COL_WHITE || r.value_col == COL_GREY ? SECOND
                     : r.value_col ? r.value_col : r.kind == ROW_INFO ? TEXT : sel ? TEXT : SECOND;
            float val_w = 0;
            if (!val.empty()) {
                ImFont *fv = arrows && sel ? fb : fr;
                val = fit_end(fv, size_l, val, vmax);
                val_w = text_w(fv, size_l, val);
                arcade::text(dl, fv, size_l, vx_end - val_w, ty, vc, val);
            }
            if (arrows) {   /* the value in a chip, an arrow at each side */
                dl->AddRectFilled(ImVec2(vx_end - val_w - 26 * s, ry + 11 * s), ImVec2(vx_end + 24 * s, ry + rh - 11 * s), sel ? FIELD : CONTROL, 9 * s);
                arcade::text(dl, sel ? fb : fr, size_l, vx_end - val_w, ty, vc, val);
                ImU32 ac = sel ? HOT2 : THIRD;
                float cy = ry + rh / 2, rx = vx_end + 8 * s;
                dl->AddTriangleFilled(ImVec2(rx, cy - 6 * s), ImVec2(rx, cy + 6 * s), ImVec2(rx + 7 * s, cy), ac);
                left_arrow = vx_end - val_w - 10 * s;
                dl->AddTriangleFilled(ImVec2(left_arrow, cy - 6 * s), ImVec2(left_arrow, cy + 6 * s), ImVec2(left_arrow - 7 * s, cy), ac);
            }
            float lmax = (val.empty() ? vx_end : vx_end - val_w - (arrows ? 34 * s : 16 * s)) - (x0 + 18 * s);
            ImU32 lc = r.kind == ROW_INFO ? SECOND : !r.enabled ? THIRD : TEXT;
            arcade::text(dl, sel && can ? fb : fr, size_l, x0 + 20 * s, ty, lc, fit_end(sel && can ? fb : fr, size_l, nice(r.label), lmax - 2 * s));
            if (hot && can && io.MouseClicked[0]) {
                pg.sel = r_i;
                pending = arrows && io.MousePos.x < left_arrow + 14 * s && io.MousePos.x > left_arrow - 26 * s ? K_LEFT : K_OK;
            }
        }
        i = j;
    }
    /* more above / below */
    if (pg.top > 0) {
        float cx = x0 + cw + 14 * s;
        dl->AddTriangleFilled(ImVec2(cx - 5 * s, y + 10 * s), ImVec2(cx + 5 * s, y + 10 * s), ImVec2(cx, y + 3 * s), THIRD);
    }
    if (pg.top + visible < n) {
        float cx = x0 + cw + 14 * s, by = y + visible * rh;
        dl->AddTriangleFilled(ImVec2(cx - 5 * s, by - 10 * s), ImVec2(cx + 5 * s, by - 10 * s), ImVec2(cx, by - 3 * s), THIRD);
    }

    /* below the list: what the chosen row does (or a message), then the keys and the status */
    float fy = pos.y + H - footer + 8 * s;
    dl->AddLine(ImVec2(x0, fy), ImVec2(x0 + cw, fy), LINE, 1.0f);
    std::string inf;
    ImU32 inf_col = SECOND;
    if (note(&inf)) {
        inf = message(inf);
        inf_col = ACCENT;
        if (redraw_in_ms) *redraw_in_ms = std::min(*redraw_in_ms, note_until_ - now);
    } else if (pg.sel >= 0 && pg.sel < n) inf = nice(upper(rows[(size_t)pg.sel].desc));
    if (!inf.empty())
        dl->AddText(fr, 13.5f * s, ImVec2(x0, fy + 8 * s), inf_col, inf.c_str(), inf.c_str() + inf.size(), cw);
    std::string help = nice(!pg.help.empty() ? pg.help : st.help);
    float status_w = 0;
    if (!st.status.empty()) {
        std::string status = nice(upper(st.status));
        status_w = text_w(fr, 12.5f * s, status);
        arcade::text(dl, fr, 12.5f * s, x0 + cw - status_w, pos.y + H - 26 * s, THIRD, status);
    }
    arcade::text(dl, fr, 12.5f * s, x0, pos.y + H - 26 * s, THIRD, fit_end(fr, 12.5f * s, help, cw - status_w - 20 * s));

    if (mouse && !pending && over(pos, ImVec2(pos.x + W, pos.y + H))) {
        if (io.MouseWheel > 0) { pending = K_UP; times = 2; }
        else if (io.MouseWheel < 0) { pending = K_DOWN; times = 2; }
        else if (io.MouseClicked[1] && can_back) pending = K_BACK;
    }
    for (int i = 0; pending && i < times; i++) input(pending);   /* may change the pages: nothing of them is used after */
}

/* ---- the launcher's pages in the design of its Settings page (gui.cpp, draw_shell) --------------------------------
   A title with Back at the right, headings with a red mark, rows across the page with their control at the right, and
   what the chosen row does at the foot. A long page with headings shows them as categories at the left. The wheel and
   the bar move the view only: what is chosen changes with a click or the keys. (The menu over a game is draw_modern.) */
static std::string key_hint(const std::string &help)   /* "A:OK  B:BACK" -> "Enter / A: OK     Esc / B: back" */
{
    std::string out;
    for (size_t i = 0; i < help.size();) {
        size_t e = help.find("  ", i);
        if (e == std::string::npos) e = help.size();
        const std::string t = trim(help.substr(i, e - i));
        i = help.find_first_not_of(' ', e);
        if (i == std::string::npos) i = help.size();
        const size_t c = t.find(':');
        if (c == std::string::npos) { if (!t.empty()) out += (out.empty() ? "" : "     ") + arcade::nice(t); continue; }
        std::string k = t.substr(0, c), what = arcade::nice(upper(t.substr(c + 1)));
        if (what != "OK" && !what.empty()) what[0] = (char)tolower((unsigned char)what[0]);
        k = k == "A" ? "Enter / A" : k == "B" ? "Esc / B" : k == "X" ? "Tab / X" : k == "Y" ? "F2 / Y" : k == "<>" ? "Left / Right" : arcade::nice(k);
        out += (out.empty() ? "" : "     ") + k + ": " + what;
    }
    return out;
}

std::string pad_hint(const std::string &help, const std::function<std::string(int)> &pad, bool own)
{
    std::string out;
    for (size_t i = 0; i < help.size();) {
        size_t e = help.find("  ", i);
        if (e == std::string::npos) e = help.size();
        const std::string t = trim(help.substr(i, e - i));
        i = help.find_first_not_of(' ', e);
        if (i == std::string::npos) i = help.size();
        const size_t c = t.find(':');
        if (c == std::string::npos) continue;
        const std::string k = t.substr(0, c);
        std::string what = arcade::nice(upper(t.substr(c + 1)));
        if (!what.empty()) what[0] = (char)tolower((unsigned char)what[0]);
        if (what == "ok" || what == "oK") what = "choose";
        const int button = k == "A" ? SDL_CONTROLLER_BUTTON_A : k == "B" ? SDL_CONTROLLER_BUTTON_B : k == "X" ? SDL_CONTROLLER_BUTTON_X : k == "Y" ? SDL_CONTROLLER_BUTTON_Y : -1;
        if ((button < 0 && k != "<>") || (own && (k == "A" || k == "B" || k == "<>"))) continue;   /* (what the keyboard does) */
        out += (out.empty() ? "" : "     ") + ("{" + (button < 0 ? k : pad(button)) + "} " + what);
    }
    return out;
}

void Menu::draw_page(ImDrawList *dl, ImVec2 pos, ImVec2 size, const Style &st, float s, Uint32 *redraw_in_ms)
{
    using namespace arcade;
    if (pages.empty()) return;
    Page &pg = pages.back();
    const std::vector<Row> rows = pg.build();
    fix_sel(pg, rows);
    const Uint32 now = SDL_GetTicks();
    if (redraw_in_ms && capture_ && !SDL_TICKS_PASSED(now, capture_until_))
        *redraw_in_ms = std::min(*redraw_in_ms, (capture_until_ - now - 1) % 1000 + 1);
    ImGuiIO &io = ImGui::GetIO();
    ImFont *fr = regular(), *fb = semibold();
    const bool mouse = !capture_;
    const int n = (int)rows.size();
    const float w = size.x / s, h = size.y / s, X = 20, R = w - 20, W = R - X;
    auto p = [&](float x, float y) { return ImVec2(pos.x + x * s, pos.y + y * s); };
    auto box = [&](float x, float y, float bw, float bh, ImU32 c, float r = 0) { dl->AddRectFilled(p(x, y), p(x + bw, y + bh), c, r * s); };
    auto type = [&](float fs) { return fs * s * (st.inside ? 1.15f : 1.f); };   /* (over a game the letters are a little larger) */
    auto label = [&](float x, float y, float fs, ImU32 c, const std::string &t, bool bold = false) {
        arcade::text(dl, bold ? fb : fr, type(fs), pos.x + x * s, pos.y + y * s - (type(fs) - fs * s) / 2, c, t);
    };
    auto hit = [&](float x, float y, float bw, float bh) { return mouse && over(p(x, y), p(x + bw, y + bh)); };
    const bool click = mouse && io.MouseClicked[0];
    int pending = 0;                    /* a menu key, run when the drawing is done */
    std::function<void()> act;          /* or a value set directly */

    /* title, what it is about, Back */
    const bool can_back = pages.size() > 1 || (bool)on_close, in_card = st.inside;
    float edge = R;
    if (in_card ? pages.size() > 1 : can_back) {
        const float by = in_card ? 12.f : 17.f;
        ag::focus::spot(p(R - 70, by), p(R, by + 32), ag::focus::TOP, "back");
        const bool hot = hit(R - 70, by, 70, 32);
        box(R - 70, by, 70, 32, hot ? SURFACE_HI : SURFACE);
        dl->AddRect(p(R - 70, by), p(R, by + 32), hot ? TEXT : IM_COL32(128, 148, 137, 210));
        label(R - 35 - text_w(fb, type(14), "Back") / (2 * s), by + 16 - text_h(fb, type(14)) / (2 * s), 14, TEXT, "Back", true);
        if (hot && io.MouseClicked[0]) pending = K_BACK;
        edge = R - 86;
    }
    const float title_size = in_card ? 18.f : 26.f;
    const std::string title = fit_end(fb, type(title_size), (in_card && pages.size() > 1 ? tabs[(size_t)tab_].name + " / " : "") + nice(pg.title), (edge - X) * s);
    if (st.titled) label(X, in_card ? 28 - text_h(fb, type(title_size)) / (2 * s) : 18, title_size, TEXT, title, true);
    std::string sub = pg.subtitle ? nice(pg.subtitle()) : "";
    if (!sub.empty()) {
        const float room = edge - X - text_w(fb, type(title_size), title) / s - 24;
        sub = sub.find('/') != std::string::npos ? fit_start(fr, type(14), sub, room * s) : fit_end(fr, type(14), sub, room * s);
        if (room > 40) label(edge - text_w(fr, type(14), sub) / s, in_card ? 18 : 25, 14, SECOND, sub);
    }

    /* the categories: the headings, and what stands before the first one */
    struct Part { std::string name; int first, end; };
    std::vector<Part> parts;
    const float row_h = in_card ? 44.f : 52.f, head_h = in_card ? 42.f : 44.f, field = in_card ? 30.f : 32.f;
    float all = 0;
    for (int i = 0; i < n; i++) {
        const bool head = rows[(size_t)i].kind == ROW_HEADER;
        all += head ? head_h : row_h;
        if (head) parts.push_back({ nice(upper(rows[(size_t)i].label)), i + 1, n });
        else if (parts.empty()) parts.push_back({ pg.title.rfind("GAME", 0) == 0 ? "Game" : "General", i, n });
        if (head && parts.size() > 1) parts[parts.size() - 2].end = i;
    }
    bool tabbed = !in_card && parts.size() > 1 && all > h - 82 - 105;
    for (auto &t : parts) if (t.first >= t.end) tabbed = false;      /* (a heading that is a message) */
    const bool sel_moved = pg.sel != pg.seen;
    int first = 0, end = n;
    float left = X, top = !in_card ? 80.f : st.titled ? 56.f : 12.f;
    pg.tabs = tabbed ? (int)parts.size() : 0;
    if (!in_card && !(tabbed && st.pad)) box(X, 65, W, 1, LINE);
    if (tabbed) {
        auto choose = [&](int t) {
            pg.tab = t; pg.scroll = 0;
            for (int i = parts[(size_t)t].first; i < parts[(size_t)t].end; i++) if (selectable(rows[(size_t)i])) { pg.sel = pg.seen = i; break; }
        };
        if (pg.tab_step) { choose(((pg.tab + pg.tab_step) % pg.tabs + pg.tabs) % pg.tabs); pg.tab_step = 0; }
        else if (sel_moved || pg.tab < 0 || pg.tab >= pg.tabs) {
            int t = 0;
            for (int k = 0; k < pg.tabs; k++) if (pg.sel >= parts[(size_t)k].first) t = k;
            if (t != pg.tab) pg.scroll = 0;
            pg.tab = t;
        }
        const unsigned live = ag::focus::LIVE;
        if (st.pad) {                                        /* a controller is used: tabs over the rows, as over the games */
            std::vector<std::string> names;
            for (auto &t : parts) names.push_back(t.name);
            box(X, 102, W, 1, LINE);
            arcade::tab_row(dl, p(X, 68), W * s, 35 * s, type(14), names, pg.tab, false, st.pad(SDL_CONTROLLER_BUTTON_LEFTSHOULDER), st.pad(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER),
                            [&](int k, ImVec2 a, ImVec2 b) {
                ag::focus::spot(a, b, ag::focus::TABS, names[(size_t)k], -1, live | (k == pg.tab ? ag::focus::HOME : 0));
                const bool hot = mouse && over(a, b);
                if (hot && io.MouseClicked[0]) choose(k);
                return hot;
            });
            top = 117;
        } else {
            const float nav = std::clamp(W * .19f, 135.f, 200.f);
            left = X + nav + 28;
            box(left - 16, 81, 1, h - 103, LINE);
            for (int k = 0; k < pg.tabs; k++) {
                const float y = 82 + k * 41.f;
                const bool on = k == pg.tab;
                ag::focus::spot(p(X, y), p(X + nav, y + 38), ag::focus::PARTS, parts[(size_t)k].name, -1, live | (on ? ag::focus::HOME : 0));
                const bool hot = hit(X, y, nav, 38);
                if (hot || on) box(X, y, nav, 38, on ? SURFACE_HI : SURFACE);
                if (on) box(X, y, 3, 38, ACCENT);
                label(X + 15, y + 9, 16, hot || on ? TEXT : SECOND, fit_end(on ? fb : fr, type(16), parts[(size_t)k].name, (nav - 24) * s), on);
                if (hot && io.MouseClicked[0]) choose(k);
            }
            label(left, 81, 23, TEXT, parts[(size_t)pg.tab].name, true);
            top = 125;
        }
        first = parts[(size_t)pg.tab].first; end = parts[(size_t)pg.tab].end;
    } else pg.tab_step = 0;
    pg.tab_first = first; pg.tab_end = end;

    /* where every row is; the view follows the choice when that moves */
    const float width = R - left, area = std::max(row_h, h - 105 - top);
    std::vector<float> at((size_t)n + 1, 0);
    float tall = 0;
    for (int i = first; i < end; i++) { at[(size_t)i] = tall; tall += rows[(size_t)i].kind == ROW_HEADER ? head_h : row_h; }
    const float extent = pg.extent = std::max(0.f, tall - area);
    if (pg.sel >= 0) ag::focus::list(p(left, top), p(R, top + std::min(area, tall)), st.pad ? first : 0, st.pad ? end : n);   /* (under a tab only its own rows) */
    if (pg.sel != pg.seen && pg.sel >= first && pg.sel < end) {
        float a = at[(size_t)pg.sel], b = a + row_h;
        if (pg.sel > first && rows[(size_t)pg.sel - 1].kind == ROW_HEADER) a = at[(size_t)pg.sel - 1];
        bool above = false, below = false;
        for (int i = first; i < pg.sel; i++) above |= selectable(rows[(size_t)i]);
        for (int i = pg.sel + 1; i < end; i++) below |= selectable(rows[(size_t)i]);
        if (!above && b <= area) a = 0;                      /* (lines that only inform stay in reach of the keys) */
        if (!below) b = std::min(tall, a + area);
        pg.scroll = std::clamp(pg.scroll, b - area, std::max(a, b - area));
    }
    pg.seen = pg.sel;
    if (extent > 0) {                                        /* the bar: wide enough to take hold of */
        const float thumb = std::max(28.f, area * area / tall), run = area - thumb, bx = R + 5;
        const bool grab = hit(R + 1, top, 16, area);
        if (grab && click) pg.drag = true;
        if (!io.MouseDown[0] || !mouse) pg.drag = false;
        if (pg.drag) pg.scroll = ((io.MousePos.y - pos.y) / s - top - thumb / 2) / run * extent;
        if (io.MouseWheel != 0 && hit(left, top, R + 18 - left, area)) pg.scroll -= io.MouseWheel * row_h * 1.5f;
        pg.scroll = std::clamp(pg.scroll, 0.f, extent);
        box(bx, top, 5, area, CONTROL);
        box(bx, top + run * pg.scroll / extent, 5, thumb, grab || pg.drag ? TEXT : SECOND);
    } else { pg.scroll = 0; pg.drag = false; }
    pg.visible = std::max(1, (int)(area / row_h));

    dl->PushClipRect(p(left - 2, top), p(R + 1, top + area), true);
    for (int i = first; i < end; i++) {
        const Row &r = rows[(size_t)i];
        const float y = top + at[(size_t)i] - pg.scroll, bh = row_h - 5, cy = y + bh / 2;
        if (y > top + area || y + row_h < top) continue;
        if (r.kind == ROW_HEADER) {
            box(left, y + 15, 3, 16, ACCENT);
            label(left + 12, y + 10, 18, TEXT, fit_end(fb, type(18), nice(upper(r.label)), (width - 14) * s), true);
            continue;
        }
        const bool can = selectable(r), in = hit(left, top, width, area), hot = in && !pg.drag && can && hit(left, y, width, bh), sel = i == pg.sel && (!in_card || zone_ == ROWS) && !ag::focus::elsewhere();
        auto pressed = [&](float x, float bw) { return hot && click && hit(x, y, bw, bh); };
        auto key = [&](int k) { pg.sel = pg.seen = i; zone_ = ROWS; pending = k; };
        if (sel || hot) box(left, y, width, bh, hot ? SURFACE_HI : SURFACE);
        box(left, y + bh + 1, width, 1, LINE);
        if (sel) box(left, y + 8, 3, bh - 16, ACCENT);
        const std::string value = r.value ? nice(r.value()) : "";
        const ImU32 dim = r.enabled || r.kind == ROW_INFO ? TEXT : SECOND;
        const ImU32 vc = r.value_col == COL_GREEN ? SUCCESS : r.value_col == COL_RED ? DANGER
                       : r.value_col == COL_ORANGE || r.value_col == COL_YELLOW ? WARN
                       : r.kind == ROW_INFO && r.value_col != COL_GREY ? TEXT : SECOND;
        const bool stepper = r.change && (r.kind == ROW_CHOICE || r.kind == ROW_NUMBER || r.kind == ROW_PAGE);
        const int count = r.names ? (int)r.names->size() : 0;
        auto pair = [&](const char *a, const char *b) { return count == 2 && (((*r.names)[0] == a && (*r.names)[1] == b) || ((*r.names)[0] == b && (*r.names)[1] == a)); };
        const bool toggle = stepper && (pair("OFF", "ON") || pair("NO", "YES"));
        float right = R - 16, seg = 0;
        if (stepper && !toggle && count >= 2 && count <= 3) {   /* a few short words: all of them side by side */
            for (auto &x : *r.names) seg = std::max(seg, text_w(fb, type(14), nice(x)) / s + 26);
            seg = std::max(seg, 80.f);
            if (seg * count > width * .5f) seg = 0;
        }
        if (toggle) {
            const bool on = value == "On" || value == "Yes";
            box(right - 42, cy - 11, 42, 22, on ? ACCENT : CONTROL);
            box(right - (on ? 20 : 39), cy - 8, 17, 16, on ? IM_COL32_WHITE : SECOND);
            label(right - 52 - text_w(fb, type(14), value) / s, cy - 9, 14, TEXT, value, true);
            right -= 90;
            if (pressed(left, width)) key(K_OK);
        } else if (seg > 0) {
            right -= seg * count;
            box(right, cy - field / 2, seg * count, field, CONTROL);
            const int cur = r.index();
            for (int j = 0; j < count; j++) {
                const float x = right + seg * j;
                const bool over_it = hot && hit(x, cy - 16, seg, 32);
                if (cur == j || over_it) box(x + 2, cy - field / 2 + 2, seg - 4, field - 4, cur == j ? ACCENT : LINE);
                const std::string word = nice((*r.names)[(size_t)j]);
                label(x + seg / 2 - text_w(fb, type(14), word) / (2 * s), cy - 9, 14, cur == j ? ON_ACCENT : TEXT, word, true);
                if (over_it && click) { pg.sel = pg.seen = i; if (j != cur) act = [f = r.change, d = j - cur]() { f(d); }; }
            }
            if (pressed(left, right - left)) pg.sel = pg.seen = i;
        } else if (stepper) {
            const float bw = std::min(in_card ? 236.f : 258.f, width * .46f);
            right -= bw;
            box(right, cy - field / 2, bw, field, CONTROL);
            for (int d : { -1, 1 }) {
                const float x = d < 0 ? right : right + bw - 32;
                const bool over_it = hot && hit(x, cy - 16, 32, 32);
                if (over_it) box(x, cy - 16, 32, 32, LINE);
                label(x + 11, cy - 11, 17, TEXT, d < 0 ? "<" : ">", true);
                if (over_it && click) key(d < 0 ? K_LEFT : K_RIGHT);
            }
            const std::string v = fit_end(fb, type(14), value, (bw - 70) * s);
            label(right + bw / 2 - text_w(fb, type(14), v) / (2 * s), cy - 9, 14, TEXT, v, true);
            if (hot && click && hit(right + 32, cy - 16, bw - 64, 32)) key(K_OK);
            else if (pressed(left, right - left)) { if (r.kind == ROW_PAGE) key(K_OK); else pg.sel = pg.seen = i; }
        } else {
            if (r.kind == ROW_PAGE) { label(right - 10, cy - 12, 18, SECOND, ">", true); right -= 26; }
            if (!value.empty()) {
                const bool asks = capture_ && sel;              /* waiting for the new key or button */
                const std::string v = value.find('/') != std::string::npos ? fit_start(fr, type(14), value, width * .55f * s) : fit_end(asks ? fb : fr, type(14), value, width * .55f * s);
                const float vw = text_w(asks ? fb : fr, type(14), v) / s;
                right -= vw;
                if (asks) { box(right - 14, cy - 15, vw + 26, 30, ACCENT); label(right - 1, cy - 9, 14, ON_ACCENT, v, true); right -= 14; }
                else label(right, cy - 9, 14, vc, v);
            }
            if (pressed(left, width)) key(K_OK);
        }
        label(left + 13, cy - 10, 16, r.kind == ROW_INFO ? SECOND : dim,
              fit_end(sel ? fb : fr, type(16), r.exact ? r.label : nice(r.label), (right - left - 28) * s), sel);
    }
    dl->PopClipRect();

    /* the foot: a message, or what the chosen row does; then the keys */
    box(left, h - 93, width, 1, LINE);
    foot_room = 93;
    std::string foot;
    ImU32 colour = SECOND;
    Uint32 age = 0, stays = 0;
    if (in_card && note(&foot, &age, &stays)) {  /* over a game: the message as everywhere, in this place */
        arcade::note(dl, p(left, 0), ImVec2(width * s, (h - 8) * s), s, message(foot), age, stays);
        foot.clear();
    } else if (!st.quiet && note(&foot)) {
        foot = message(foot);
        colour = TEXT;
        box(left, h - 82, 3, 16, ACCENT);
        if (redraw_in_ms) *redraw_in_ms = std::min(*redraw_in_ms, note_until_ - now);
    } else if (in_card && zone_ != ROWS) {
        if (zone_ == BAR) foot = commands[(size_t)bar_at_].desc;
    } else if (pg.sel >= first && pg.sel < end) {
        foot = rows[(size_t)pg.sel].desc;
        bool sentence = false;                               /* (one written as a sentence keeps its capitals) */
        for (unsigned char c : foot) sentence |= isupper(c) != 0;
        if (!sentence) foot = nice(upper(foot));
        for (size_t i = 0; i < foot.size(); i++) if (!i || (i > 1 && foot[i - 1] == ' ' && foot[i - 2] == '.')) foot[i] = (char)toupper((unsigned char)foot[i]);
    }
    if (!foot.empty()) {
        const float in = colour == TEXT ? 12.f : 0.f;
        dl->PushClipRect(p(left, h - 88), p(R, h - 32), true);
        dl->AddText(fr, type(14), p(left + in, h - 84), colour, foot.c_str(), foot.c_str() + foot.size(), (width - in) * s);
        dl->PopClipRect();
    }
    float status_w = 0;
    if (!st.status.empty()) {
        const std::string status = nice(upper(st.status));
        status_w = text_w(fr, type(13), status) / s;
        if (status_w < width * .5f) label(R - status_w, h - 26, 13, SECOND, status); else status_w = 0;
    }
    if (st.pad && !st.bar) {
        const std::string help = pg.informs() && !(in_card && zone_ != ROWS) ? (pg.extent > 0 ? "{^v} read on     {" : "{") + st.pad(SDL_CONTROLLER_BUTTON_B) + "} back"
                                              : pad_hint(!pg.help.empty() ? pg.help : "A:OK  B:BACK  <>:CHANGE", st.pad);
        arcade::keys(dl, fr, type(13), pos.x + left * s, pos.y + (h - 26) * s - (type(13) - 13 * s) / 2, SECOND, help);
    } else if (!st.pad) {
        std::string help = !pg.help.empty() ? key_hint(pg.help) : st.help;
        if (tabbed) help = st.category_keys + ": category     " + help;
        if (in_card && pages.size() == 1) help = "Q / E: category     " + help;
        label(left, h - 26, 13, SECOND, fit_end(fr, type(13), help, (width - status_w - 20) * s));
    }

    if (mouse && !pending && !act && io.MouseClicked[1] && can_back && over(pos, ImVec2(pos.x + size.x, pos.y + size.y))) pending = K_BACK;
    if (act) { ++did_.keys; ++did_.done; act(); ++revision_; }
    else if (pending) input(pending);   /* may change the pages: nothing of them is used after */
}

void Menu::draw_game(ImDrawList *dl, ImVec2 pos, ImVec2 size, const Style &st, Uint32 *redraw_in_ms)
{
    using namespace arcade;
    if (pages.empty()) show_tab(tab_);
    if (pages.empty()) return;
    static const float larger[] = { .9f, 1.f, 1.12f };
    const float u = std::max(std::min(size.y / 720, size.x / 860), .5f) * larger[std::clamp(st.text_size, 0, 2)];
    ImFont *fr = regular(), *fb = semibold();
    const bool mouse = !capture_, click = mouse && ImGui::GetIO().MouseClicked[0];
    const float hair = std::max(1.f, std::round(u));
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(4, 8, 6, 110));
    /* a controller is used: no side, the categories are tabs over the rows, and more of the game is in sight */
    tabs_over_ = st.pad && tabs.size() > 1;
    std::vector<std::string> names;
    for (auto &t : tabs) names.push_back(t.name);
    const std::string previous = tabs_over_ ? st.pad(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) : "", next = tabs_over_ ? st.pad(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) : "";
    const float need = tabs_over_ ? std::clamp(tab_row_w(16 * u, names, previous, next) + 40 * u, 780 * u, 960 * u) : 960 * u;
    /* docked at the left, from top to bottom, all edges straight; on a wide screen the game stays in sight beside it */
    const float pw = std::round(std::min(size.x, need)), px = pos.x, py = pos.y;
    const ImVec2 end(px + pw, py + size.y);
    dl->AddRectFilled(ImVec2(px, py), end, BG);
    dl->AddRectFilled(ImVec2(end.x, py), ImVec2(end.x + hair, end.y), LINE);
    auto middle = [&](ImFont *f, float fs, float y, float h) { return y + (h - text_h(f, fs)) / 2; };
    std::function<void()> act;

    /* the left side: what this is, and the categories, each as wide as the side */
    const float head = std::round(58 * u), rail = tabs_over_ ? 0.f : std::round(180 * u), rs = std::max(18.4f * u, 12.f), left = tabs_over_ ? px : px + rail + hair;
    if (!tabs_over_) {
        dl->AddRectFilled(ImVec2(px, py), ImVec2(px + rail, end.y), SURFACE);
        dl->AddRectFilled(ImVec2(px + rail, py), ImVec2(left, end.y), LINE);
    }
    dl->AddRectFilled(ImVec2(px, py + head), ImVec2(end.x, py + head + hair), LINE);
    ag_mark(dl, ImVec2(px + 18 * u, py + (head - 20 * u) / 2), .74f * u, ACCENT);   /* AG Menu: the same one over every game */
    arcade::text(dl, fb, rs, px + 62 * u, middle(fb, rs, py, head), TEXT, "Menu");
    float name = left + 20 * u;                /* the game's name: over its rows, or beside AG Menu */
    if (tabs_over_) {
        const float line = std::round(px + 62 * u + text_w(fb, rs, "Menu") + 16 * u), up = std::round(18 * u);
        dl->AddRectFilled(ImVec2(line, py + up), ImVec2(line + hair, py + head - up), LINE);
        name = line + hair + 16 * u;
    }
    const float th = std::round(45 * u);
    for (int i = 0; !tabs_over_ && i < (int)tabs.size(); i++) {
        const ImVec2 a(px, py + head + hair + i * th), b(px + rail, a.y + th);
        const bool on = i == tab_, hot = mouse && over(a, b);
        if (on || hot) dl->AddRectFilled(a, b, SURFACE_HI);
        dl->AddRectFilled(ImVec2(a.x, b.y - hair), b, LINE);
        if (on) dl->AddRectFilled(a, ImVec2(a.x + std::round((zone_ == RAIL ? 6 : 3) * u), b.y), ACCENT);
        ImFont *f = on ? fb : fr;
        arcade::text(dl, f, rs, a.x + 18 * u, middle(f, rs, a.y, th), on || hot ? TEXT : SECOND, fit_end(f, rs, tabs[(size_t)i].name, rail - 30 * u));
        if (hot && click) act = [this, i]() { show_tab(i); };
    }

    /* the top: the game's name, and under it the commands as one bar, without gaps */
    arcade::text(dl, fb, 22 * u, name, middle(fb, 22 * u, py, head), TEXT, fit_end(fb, 22 * u, st.heading, end.x - name - 20 * u));
    const float iy = py + head + hair, ih = std::round(44 * u), fs = std::max(16 * u, 12.f), top = iy + ih;
    float parts = 0, at = 0;
    for (auto &c : commands) parts += c.value ? 1.4f : 1.f;
    for (int i = 0; i < (int)commands.size(); i++) {
        const Command &c = commands[(size_t)i];
        const std::string label = c.value ? c.value() : c.label;
        const float x0 = left + std::round((end.x - left) * at / parts);
        at += c.value ? 1.4f : 1.f;
        const float x1 = left + std::round((end.x - left) * at / parts), w = x1 - x0;
        const ImVec2 a(x0, iy), b(x1, top);
        const bool on = zone_ == BAR && bar_at_ == i, hot = mouse && over(a, b), armed = armed_ == i;
        dl->AddRectFilled(a, b, armed ? IM_COL32(122, 22, 34, 255) : c.primary ? (hot ? ACCENT_HOVER : ACCENT) : hot || on ? SURFACE_HI : c.value ? CONTROL : SURFACE);
        if (i) dl->AddRectFilled(a, ImVec2(x0 + hair, top), LINE);
        if (on) dl->AddRectFilled(ImVec2(x0, top - std::round(3 * u)), b, c.primary || armed ? IM_COL32_WHITE : ACCENT);
        arcade::text(dl, fb, fs, x0 + (w - text_w(fb, fs, label)) / 2, middle(fb, fs, iy, ih), armed ? IM_COL32_WHITE : c.primary ? ON_ACCENT : TEXT, label);
        if (c.value) {
            arcade::text(dl, fb, fs, x0 + 14 * u, middle(fb, fs, iy, ih), SECOND, "<");
            arcade::text(dl, fb, fs, x1 - 14 * u - text_w(fb, fs, ">"), middle(fb, fs, iy, ih), SECOND, ">");
        }
        if (hot && click) act = [this, i, d = c.value ? (ImGui::GetIO().MousePos.x < x0 + w / 2 ? -1 : 1) : 0]() { run_command(i, d); };
    }
    dl->AddRectFilled(ImVec2(left, top), ImVec2(end.x, top + hair), LINE);
    float under = top + hair;
    if (tabs_over_) {
        const float h = std::round(43 * u);
        dl->AddRectFilled(ImVec2(left, under + h), ImVec2(end.x, under + h + hair), LINE);
        tab_row(dl, ImVec2(left + 20 * u, under), end.x - left - 40 * u, h + hair, 16 * u, names, tab_, zone_ == RAIL, previous, next, [&](int i, ImVec2 a, ImVec2 b) {
            const bool hot = mouse && over(a, b);
            if (hot && click) act = [this, i]() { show_tab(i); };
            return hot;
        });
        under += h + hair;
    }

    /* the rows, as on a page of the launcher */
    Style in = st;
    in.inside = true;
    in.titled = !tabs_over_ || pages.size() > 1;
    draw_page(dl, ImVec2(left, under), ImVec2(end.x - left, end.y - under), in, u, redraw_in_ms);
    /* a click on the game beside the menu: what "Resume" does */
    if (click && !act && ImGui::GetIO().MousePos.x > end.x && ImGui::GetIO().MousePos.x < pos.x + size.x)
        for (int i = 0; i < (int)commands.size(); i++) if (commands[(size_t)i].primary) act = [this, i]() { run_command(i, 0); };
    if (act) { act(); ++revision_; }
}

} // namespace neoui
