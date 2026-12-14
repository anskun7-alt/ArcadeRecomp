/* Neo Geo style menus (see neoui.h). */
#include "neoui.h"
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

void Menu::input(int key)
{
    if (pages.empty()) return;
    ++revision_;
    size_t depth = pages.size();
    Page &pg = pages.back();
    std::vector<Row> rows = pg.build();
    fix_sel(pg, rows);
    if (pg.on_key && pg.on_key(key, pg.sel)) return;
    if (pages.size() != depth) return;
    switch (key) {
    case K_UP: move_sel(pg, rows, -1); break;
    case K_DOWN: move_sel(pg, rows, 1); break;
    case K_PGUP: for (int i = 0; i < 10; i++) move_sel(pg, rows, -1); break;
    case K_PGDN: for (int i = 0; i < 10; i++) move_sel(pg, rows, 1); break;
    case K_BACK: pop(); break;
    case K_LEFT: case K_RIGHT: case K_OK: {
        if (pg.sel < 0) break;
        Row &r = rows[(size_t)pg.sel];
        bool stepper = r.kind == ROW_CHOICE || r.kind == ROW_NUMBER;
        if (key != K_OK && r.change && (stepper || r.kind == ROW_PAGE)) r.change(key == K_LEFT ? -1 : 1);
        else if (key == K_RIGHT && r.kind == ROW_PAGE && r.activate) r.activate();   /* Right enters a page */
        else if (key == K_LEFT && !stepper && pages.size() > 1) pop();               /* Left goes back */
        else if (key == K_OK && stepper && r.change) r.change(1);
        else if (key == K_OK && r.activate) r.activate();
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
    bool rep = e->key.repeat != 0;
    switch (e->key.keysym.scancode) {
    case SDL_SCANCODE_UP: input(K_UP); return true;
    case SDL_SCANCODE_DOWN: input(K_DOWN); return true;
    case SDL_SCANCODE_LEFT: input(K_LEFT); return true;
    case SDL_SCANCODE_RIGHT: input(K_RIGHT); return true;
    case SDL_SCANCODE_PAGEUP: input(K_PGUP); return true;
    case SDL_SCANCODE_PAGEDOWN: input(K_PGDN); return true;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE: if (!rep) input(K_OK); return true;
    case SDL_SCANCODE_BACKSPACE: case SDL_SCANCODE_ESCAPE: if (!rep) input(K_BACK); return true;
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
    for (auto *c : pads) {
        if (!c || !SDL_GameControllerGetAttached(c)) continue;
        int ax = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX), ay = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY);
        s.up |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_UP) || ay < -20000;
        s.down |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_DOWN) || ay > 20000;
        s.left |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_LEFT) || ax < -20000;
        s.right |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_RIGHT) || ax > 20000;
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
    Uint32 now = SDL_GetTicks();
    int dir = s.up ? K_UP : s.down ? K_DOWN : s.left ? K_LEFT : s.right ? K_RIGHT : 0;
    if (rep_dir_ == -1) { if (!dir) rep_dir_ = 0; }   /* held since ignore_held(): wait for the release */
    else {
        if (dir && dir != rep_dir_) { input(dir); rep_next_ = now + 350; }
        else if (dir && now >= rep_next_) { input(dir); rep_next_ = now + 70; }
        rep_dir_ = dir;
    }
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

void Menu::ignore_held()
{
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
    text(dl, x0, y, sz, COL_RED, "NEO-GEO", k);
    if (pages.size() != seen_depth_ || pg.sel != seen_sel_ || pg.title != seen_title_) {
        seen_depth_ = pages.size(); seen_sel_ = pg.sel; seen_title_ = pg.title; sel_since_ = now;
    }
    draw_field(x0 + 8 * cw, y, COL_WHITE, upper(st.heading), cols - 8, 0, true);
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

} // namespace neoui
