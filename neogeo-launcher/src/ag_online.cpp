// SPDX-License-Identifier: GPL-3.0-only
// Online matches of games that another engine plays (ArcadeRecomp): MAME's arcade games, the games of PlayStation and of the
// consoles with cartridges (ag_machines.h), PSP games.
// All but the last: none has online play of its own, and a frame of theirs is not taken back. So the match runs here, over the same online
// play as the Neo Geo games (ngl_net.h: codes, the door, the relay, lost packets), with a "tape" where their machine is:
// it only keeps each frame's controls. A frame is played when both sides' real controls of it are known. Both games so run
// the same frames with the same controls, and every 300 frames their memories are compared.
// PSP games have a wireless mode of their own ("ad hoc"): each side plays its own PSP, and their network goes over the
// match's line (play_psp, ag_adhoc.h).
//   arcade-launcher.exe --ag-online mame|ps1|snes|...|psp <set> <game> --host [PORT] | --join CODE [--net-...] [--fullscreen]
//   --net-lobby (the host starts the match, ag_lobby.h), --net-players 2-4 (as many as the game can be played by, match_most)
// A game is tested before it is hosted the first time: it is played twice at once with made-up controls, and must stay the
// same (some games ask the PC's clock).
// A Capcom game (ag_cps_worker.cpp) has online play of its own: only its trial is made here (cps <game> <zip> --try).
// Tests: AG_ONLINE_AUTO=<seed> makes this side's controls up, AG_LINK_LAST=<frame> ends the match there, AG_ONLINE_TEST_LATE=<ms>
// holds up the start of this side's MAME so long (as Windows does on a slow PC, the first time).
#include "ag_online.h"
#include "ag_adhoc.h"
#include "ag_core.h"
#include "ag_cps_pilot.h"
#include "ag_engines.h"
#include "ag_link.h"
#include "ag_machines.h"
#include "ag_buttons.h"
#include "ag_pads.h"
#include "ag_parts.h"
#include "ag_paths.h"
#include "ag_psp.h"
#include "ag_tape.h"
#include "arcade_look.h"
#include "controls_ui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"
#include "lobby_ui.h"
#include "neoui.h"
#include "ngl_net.h"
#include "platform.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <thread>
#include <vector>

namespace ag::online {
constexpr Uint32 kStart = 75000;   // so long the others' games may take to start (link_script in ag_engines.cpp waits as long)
void Tape::hand(uint16_t v)
{
    if (!began) { began = SDL_GetTicks(); given_at = began; }
    own.push_back(v);
    asked++;
    asked_at = SDL_GetTicks();
}
bool Tape::pump(std::string &why)
{
    const bool ready = ngl_net_ready();
    if (const char *e = ngl_net_ended()) { why = e; return false; }
    talk();
    if (!began) {   // (the game is still starting. Asked for the first frame, the match tells the others that this side is here)
        uint16_t none[4];
        ngl_net_tape_next(none);
        return true;
    }
    const Uint32 now = SDL_GetTicks();
    if (!measured && now - began > 1500) {   // (the first frames are the game's own start: nobody plays yet)
        measured = true;
        // (of more than two, each one's controls reach the others by way of the host: twice the way)
        want = std::max(std::clamp(2 + (int)std::ceil(ngl_net_ping() / (ngl_net_players() > 2 ? 1.0 : 2.0) / 16.7), 2, 7), least);
        fprintf(stderr, "online: ping %d ms, controls %d frames ahead\n", ngl_net_ping(), want);
    }
    if (ready) {
        if (!own.empty()) { last = own.front(); own.pop_front(); ngl_net_frame(last); }
        else if (lead < want) { lead++; ngl_net_frame(last); }
    }
    if (asked && asked % 120 == 0 && waits) {
        if (waits > 8 && want < 7) { want++; fprintf(stderr, "online: controls %d frames ahead\n", want); }
        waits = 0;
    }
    if (asked > given && now - given_at > (given ? 15000u : kStart)) { why = ngl_net_players() > 2 ? "Another player's game stopped answering." : "The other player's game stopped answering."; return false; }
    if (now - told > 5000) {
        told = now;
        char text[256] = "";
        ngl_net_status(text, sizeof text);
        fprintf(stderr, "online: frame %llu, waited %llu times, %s\n", (unsigned long long)asked, (unsigned long long)waited, text);
        fflush(stderr);
    }
    return true;
}
bool Tape::next(uint16_t (&all)[4])
{
    if (!ngl_net_tape_next(all)) return false;
    given_at = SDL_GetTicks();
    if (++given == asked && given_at - asked_at > 4) { waits++; waited++; }
    return true;
}
void Tape::sum(uint64_t frame, uint32_t memory) { ngl_net_say_sum((unsigned)frame, memory); }
void Tape::talk()
{
    if (!line) return;
    const uint64_t now = ag::adhoc::clock_ms();
    uint8_t p[2048];
    line->ping = ngl_net_ping();
    for (size_t n; (n = ngl_net_own_take(nullptr, p, sizeof p)) > 0;) line->came(p, n, now);
    for (std::string out; line->next(out, now);) ngl_net_own_send(ngl_net_player() ? 0 : 1, out.data(), out.size());   // (only in a match of two)
}
void Tape::give(const std::vector<uint8_t> &start)
{
    const uint32_t n = (uint32_t)start.size();
    line = std::make_shared<ag::adhoc::Stream>();
    line->put(std::string((const char *)&n, sizeof n) + std::string(start.begin(), start.end()));
}
bool Tape::take(std::vector<uint8_t> &start, std::string &why)
{
    std::string got;
    line = std::make_shared<ag::adhoc::Stream>();
    for (const Uint32 from = SDL_GetTicks(); SDL_GetTicks() - from < 20000; SDL_Delay(2)) {
        ngl_net_ready();
        if (const char *e = ngl_net_ended()) { why = e; return false; }
        talk();
        got += line->take();
        uint32_t n = 0;
        if (got.size() >= sizeof n) memcpy(&n, got.data(), sizeof n);
        if (n && got.size() >= sizeof n + n) { start.assign(got.begin() + sizeof n, got.begin() + sizeof n + n); return true; }
        SDL_PumpEvents();
    }
    why = "The other player's game stopped answering.";
    return false;
}

uint16_t Hands::at(int player, uint64_t n)
{
    using namespace ag::pads;
    const uint64_t k = n % 6000, late = (uint64_t)player * 30;   /* (a new coin every hundred seconds) */
    if (k < 1100) {
        if (k > 600 + late && k < 606 + late) return 1u << CCOIN;
        if (k > 800 + late && k < 808 + late) return 1u << CSTART;
        if (n < 1100) return 0;
    }
    if (n % 13 == 0) {
        const uint32_t way = any(5);
        held = way < 4 ? 1u << (CUP + way) : 0;
        for (int b = 0; b < 6; b++) if (!any(5 + (uint32_t)b * 2)) held |= 1u << (CB1 + b);
        if (!any(12)) held |= 1u << CSTART;
    }
    return (uint16_t)held;
}
}

namespace {
namespace fs = std::filesystem;
using ag::online::Tape;
using ag::online::Hands;
std::string result_file;
const char *const kChanges = "This game does not play the same way twice, so it cannot be played online.";
const char *const kSpecial = "This game needs more than a stick and buttons (a wheel, a gun, a trackball). That does not work online yet.";
int give_up(const std::string &why, bool was_on)
{
    fprintf(stderr, "online: %s\n", why.c_str());
    if (!result_file.empty()) if (FILE *f = fopen(result_file.c_str(), "w")) { fprintf(f, "%s%s", was_on ? "ENDED: " : "", why.c_str()); fclose(f); }
    return 0;
}

// The window before the match: what is being waited for, the code to give the friend, who asks to come in
struct Room {
    SDL_Window *win = nullptr;
    SDL_Renderer *ren = nullptr;
    std::string title;
    int answer = 0;            // 1: Enter or A, -1: Delete, -2: B
    bool left = false;
    bool by_pad = neoui::began_by_pad();   // a controller is used, and not the keyboard or the mouse
    SDL_JoystickID used = -1;              // it
    const char *shot = getenv("AG_ONLINE_TEST_SHOT");   // test: a picture of this window once there is a code, and of
    int shown = 0;                                      // the one before a PSP game (".2.bmp"), a question (".ask.bmp"), a game tried (".try.bmp")
    int looks = 0;                                      // ... and of the lobby whenever it has changed (".l1.bmp", ".l2.bmp")
    bool open(const std::string &name, std::string &why)
    {
        title = name;
        win = SDL_CreateWindow(("Arcade Games - " + title).c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 960, 600, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
        ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC) : nullptr;
        if (win && !ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
        if (!ren) { why = SDL_GetError(); return false; }
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr;
        neoui::load_font(plat_exe_dir());
        arcade::load_fonts();
        arcade::set_theme(false);
        arcade::title_bar(win);
        ImGui_ImplSDL2_InitForSDLRenderer(win, ren);
        ImGui_ImplSDLRenderer2_Init(ren);
        return true;
    }
    struct Paint {
        Room &r;
        ImDrawList *dl;
        ImVec2 size;
        float s, y;
        void middle(ImFont *font, float px, ImU32 col, const std::string &t) { arcade::text(dl, font, px * s, (size.x - arcade::text_w(font, px * s, t)) / 2, y, col, t); }
        std::function<std::string(int)> buttons() const   // what a controller's buttons are called, while one is used
        {
            if (!r.by_pad || ag::pads::open().empty()) return nullptr;
            return [id = r.used](int b) { return controls::pad_key(ag::pads::open(), id, b); };
        }
        void foot(const std::string &keyboard)   // what to press; with a controller only how to go back, the rest is in the buttons
        {
            const auto name = buttons();
            const std::string t = name ? "{" + name(SDL_CONTROLLER_BUTTON_B) + "} back" : keyboard;
            ImFont *f = arcade::regular();
            arcade::keys(dl, f, 15 * s, (size.x - arcade::keys_w(f, 15 * s, t)) / 2, y, arcade::SECOND, t);
        }
    };
    void frame(const std::function<void(Paint &)> &draw, int picture = 0, ag::lobby::Wait *lobby = nullptr)   // lobby: it has the whole window
    {
        answer = 0;
        ag::pads::update();      /* (test: made-up controllers; a real one's buttons come as events) */
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ag::pads::event(e);
            neoui::in_use(e, by_pad, used);
            ImGui_ImplSDL2_ProcessEvent(&e);
            if (e.type == SDL_QUIT || (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_CLOSE)) left = true;   // (its X: SDL_QUIT is only for the last window, and there is a hidden one)
            else if (lobby) lobby->event(e);
            else if (e.type == SDL_CONTROLLERBUTTONDOWN) answer = e.cbutton.button == SDL_CONTROLLER_BUTTON_A ? 1 : e.cbutton.button == SDL_CONTROLLER_BUTTON_B ? -2 : answer;
            else if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                const auto k = e.key.keysym.scancode;
                if (k == SDL_SCANCODE_ESCAPE) left = true;
                else if (k == SDL_SCANCODE_Y || k == SDL_SCANCODE_RETURN || k == SDL_SCANCODE_KP_ENTER) answer = 1;
                else if (k == SDL_SCANCODE_N || k == SDL_SCANCODE_DELETE || k == SDL_SCANCODE_BACKSPACE) answer = -1;
            }
        }
        int W = 0, H = 0;
        SDL_GetRendererOutputSize(ren, &W, &H);
        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        Paint p{ *this, ImGui::GetForegroundDrawList(), ImGui::GetIO().DisplaySize, 1, 0 };
        p.s = std::max(0.75f, arcade::scale(p.size, 1));
        p.dl->AddRectFilled(ImVec2(0, 0), p.size, arcade::BG);
        p.dl->AddRectFilled(ImVec2(0, 0), ImVec2(5 * p.s, p.size.y), arcade::ACCENT);
        if (!lobby) {
            p.y = p.size.y * 0.12f;
            arcade::ag_mark(p.dl, ImVec2((p.size.x - 47 * 1.5f * p.s) / 2, p.y), 1.5f * p.s, arcade::ACCENT);
            p.y += 72 * p.s;
            p.middle(arcade::semibold(), 28, arcade::TEXT, title);
            p.y += 64 * p.s;
        }
        draw(p);
        ImGui::Render();
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), ren);
        std::string name = shot && (picture & ~shown) ? picture == 1 ? "" : picture == 2 ? ".2.bmp" : picture == 4 ? ".ask.bmp" : ".try.bmp" : "-";
        if (shot && lobby && name == "-" && lobby->looks() > looks && looks < 60) name = ".l" + std::to_string(looks = lobby->looks()) + ".bmp";
        if (name != "-") {
            if (SDL_Surface *p2 = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_ARGB8888)) {
                if (!SDL_RenderReadPixels(ren, nullptr, SDL_PIXELFORMAT_ARGB8888, p2->pixels, p2->pitch)) SDL_SaveBMP(p2, (shot + name).c_str());
                SDL_FreeSurface(p2);
            }
            if (name[0] != '.' || name[1] != 'l') shown |= picture;
        }
        SDL_RenderPresent(ren);
        SDL_Delay(8);
    }
    void say(const std::string &big, const std::string &small = "")   // a picture with only words; with small ones, one can go back
    {
        frame([&](Paint &p) {
            p.middle(arcade::regular(), 19, arcade::TEXT, big); p.y += 38 * p.s;
            if (small.empty()) return;
            p.middle(arcade::regular(), 15, arcade::SECOND, small); p.y += 38 * p.s;
            p.foot("Esc: back");
        }, small.empty() ? 0 : 8);
    }
    void close()
    {
        if (!win) return;
        ImGui_ImplSDLRenderer2_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_PumpEvents();
        win = nullptr; ren = nullptr;
    }
    ~Room() { close(); }
};

// The lobby (lobby_ui.h). 1: the match is on, 0: given up, -1: it failed
int wait_for_friends(Room &room, std::string &why)
{
    char text[512] = "";
    int state = 0;
    bool said = false;
    ag::lobby::Wait lobby;
    lobby.title = room.title;
    while (!room.left && (state = ngl_net_waiting(text, sizeof text)) == 0) {
        const std::string code = ngl_net_code();
        if (!code.empty() && !said) {
            said = true;
            fprintf(stderr, "online: match code %s\n", code.c_str()); fflush(stderr);
            plat_clipboard_set(code.c_str());   /* ready to paste in a chat */
        }
        bool stay = true;
        room.frame([&](Room::Paint &p) { stay = lobby.draw(p.dl, ImVec2(0, 0), p.size, p.s, text, p.buttons()); },
                   !room.shot ? 0 : ngl_net_lobby().asking() ? 4 : code.empty() ? 0 : 1, &lobby);
        if (!stay) room.left = true;
        if (lobby.news()) SDL_FlashWindow(room.win, SDL_FLASH_UNTIL_FOCUSED);   /* (the host may be in another window) */
    }
    if (state < 0) why = text;
    return room.left ? 0 : state;
}

plat_proc *start(const std::vector<std::string> &words, const std::string &log)
{
    std::vector<const char *> av;
    for (auto &w : words) av.push_back(w.c_str());
    av.push_back(nullptr);
    plat_proc *p = words.empty() ? nullptr : plat_spawn(av.data(), log.empty() ? nullptr : log.c_str(), PLAT_GAME_WINDOW | PLAT_NO_WINDOW | (log.empty() ? PLAT_OUT_NULL : 0));
    if (p) plat_steady(p);
    return p;
}
void finish(plat_proc *p, ag::Link &link)   // MAME is told to close, and is given a moment
{
    int code = 0;
    link.bye();
    for (int i = 0; i < 300 && !plat_poll(p, &code); i++) SDL_Delay(10);
    if (!plat_poll(p, &code)) plat_stop(p);
    plat_free(p);
}

// Is the game the same each time it is played the same way? Two at once, the second some seconds later, as fast as they
// go, with the same made-up controls. "" yes, else why it cannot be played online; stop: true once given up
std::string try_twice(const std::string &engine, const std::string &set, const std::string &game, const std::function<bool(int)> &going)
{
    const Uint32 began = SDL_GetTicks();
    constexpr int kFrames = 3600;
    if (ag::machines::find(engine)) {   // (this launcher plays it: two more of it, which write what they saw)
        const std::vector<std::string> w = ag::engines::command(engine, set, game, false, false);
        const std::string out[2] = { ag::engines::log(engine) + ".1", ag::engines::log(engine) + ".2" }, first = ag::engines::saves(engine) + "/start.state";
        std::error_code gone;
        fs::remove(fs::u8path(first), gone);
        plat_proc *p[2] = {};
        int code[2] = { -1, -1 };
        bool stopped = false;
        for (int i = 0; i < 2 && !stopped; i++) {
            std::vector<std::string> words = w;
            words.insert(words.end(), { "--sums", std::to_string(kFrames), i ? "--start-in" : "--start-out", first });
            p[i] = start(words, out[i]);
            for (int k = 0; !i && k < 25 && !stopped; k++) { SDL_Delay(100); stopped = !going(0); }
        }
        while (!stopped && ((p[0] && !plat_poll(p[0], &code[0])) || (p[1] && !plat_poll(p[1], &code[1])))) {
            SDL_Delay(30);
            stopped = !going((int)std::min<Uint32>(99, (SDL_GetTicks() - began) / 300)) || SDL_GetTicks() - began > 120000;
        }
        for (auto *q : p) if (q) { int c; if (!plat_poll(q, &c)) plat_stop(q); plat_free(q); }
        fs::remove(fs::u8path(first), gone);
        if (stopped) return "stopped";
        std::string text[2];
        for (int i = 0; i < 2; i++) {
            { std::ifstream f(fs::u8path(out[i])); for (std::string line; std::getline(f, line);) if (!line.compare(0, 5, "sum: ")) text[i] += line + "\n"; }
            std::error_code x;
            fs::remove(fs::u8path(out[i]), x);
        }
        if (code[0] || code[1] || text[0].empty()) return "The game does not start.";
        return std::string(text[0] == text[1] ? "" : kChanges);
    }
    struct Side { ag::Link link; plat_proc *p = nullptr; Hands one{ 5 }, two{ 9 }; uint64_t n = 0, sent = 0; std::vector<uint32_t> sums; bool done = false; } side[2];
    std::string why;
    const char *l = getenv("AG_LINK_LAST");
    const std::string last = l ? l : "";
    plat_setenv("AG_LINK_LAST", "");
    for (int i = 0; i < 2 && why.empty(); i++) {
        plat_setenv("AG_LINK_PORT", std::to_string(side[i].link.open()).c_str());
        plat_setenv("AG_LINK_MATCH", "1");
        std::vector<std::string> words = ag::engines::match_command(engine, set, game, false, atoi(getenv("AG_LINK_PORT")), "check" + std::to_string(i + 1));
        words.insert(words.end(), { "-video", "none", "-sound", "none", "-nothrottle" });
        side[i].p = start(words, ag::engines::log(engine));
        if (!side[i].p) why = "The game does not start.";
        for (int k = 0; !i && k < 25 && why.empty(); k++) { SDL_Delay(100); if (!going(0)) why = "stopped"; }
    }
    Uint32 shown = 0;
    while (why.empty() && !(side[0].done && side[1].done)) {
        for (auto &s : side) {
            int code = 0;
            if (s.done) continue;
            if (plat_poll(s.p, &code)) { why = ag::engines::why(engine, ag::engines::log(engine)); if (why.empty()) why = "The game does not start."; break; }
            s.link.poll();
            if (s.link.told && s.link.special) { why = kSpecial; break; }
            bool summed = false;
            uint32_t sum = 0;
            while (s.link.frame(summed, sum)) {
                if (summed) s.sums.push_back(sum);
                if (++s.n >= kFrames) { s.done = true; break; }
            }
            for (; s.link.told && s.sent < kFrames && s.sent < s.n + 400; s.sent++) {   /* (many frames ahead: it need not wait for them) */
                const uint16_t v[4] = { s.one.at(0, s.sent), s.two.at(1, s.sent), 0, 0 };
                s.link.controls(v);
            }
        }
        const size_t both = std::min(side[0].sums.size(), side[1].sums.size());
        for (size_t i = 0; i < both; i++) if (side[0].sums[i] != side[1].sums[i]) { why = kChanges; break; }
        const Uint32 now = SDL_GetTicks();
        if (now - began > 120000) why = "This game is too slow on this PC for an online match.";
        SDL_Delay(1);
        if (now - shown > 100) { shown = now; if (!going((int)(std::min(side[0].n, side[1].n) * 100 / kFrames))) why = "stopped"; }
    }
    fprintf(stderr, "online: tried twice, %llu and %llu frames, %zu sums, %u ms: %s\n", (unsigned long long)side[0].n, (unsigned long long)side[1].n, side[0].sums.size(), SDL_GetTicks() - began,
            why.empty() ? "the same" : why.c_str());
    for (auto &s : side) if (s.p) finish(s.p, s.link);
    plat_setenv("AG_LINK_LAST", last.c_str());
    return why;
}

// A Capcom game played from its ZIP that was not tested here. Its own online play takes frames back, so three plays with the
// same made-up controls at once: one as it is, one some seconds later, one whose frames are taken back and run again
std::string try_capcom(const ag::pilot::Title &title, const std::string &zip, const std::function<bool(int)> &going)
{
    const Uint32 began = SDL_GetTicks();
    const char *const kinds[3] = { "first", "again", "back" };
    const std::string keep = ag::paths::cps_settings() + "/" + title.id + "/try-";
    auto sums = [&](int i) {
        std::vector<std::string> lines;
        std::ifstream f(fs::u8path(keep + kinds[i] + "-sums.txt"));
        for (std::string line; std::getline(f, line);) lines.push_back(line);
        return lines;
    };
    std::error_code x;
    plat_proc *p[3] = {};
    int code[3] = { -1, -1, -1 };
    bool stopped = false;
    for (int i = 0; i < 3 && !stopped; i++) {
        fs::remove(fs::u8path(keep + kinds[i] + "-sums.txt"), x);
        p[i] = start({ plat_exe_path(), "--ag-cps", "try", title.id, zip, kinds[i] }, "");
        for (int k = 0; !i && k < 20 && !stopped; k++) { SDL_Delay(100); stopped = !going(0); }
    }
    bool over = false;
    int percent = 0;
    while (!stopped && !over) {
        SDL_Delay(30);
        over = true;
        for (int i = 0; i < 3; i++) if (p[i] && code[i] == -1 && !plat_poll(p[i], &code[i])) over = false;
        percent = std::min<int>(99, (int)((SDL_GetTicks() - began) / 300));
        stopped = !going(percent) || SDL_GetTicks() - began > 180000;
    }
    for (auto *q : p) if (q) { int c; if (!plat_poll(q, &c)) plat_stop(q); plat_free(q); }
    std::vector<std::string> said[3];
    for (int i = 0; i < 3; i++) {
        said[i] = sums(i);
        for (const char *made : { "sums.txt", "eeprom.bin", "settings.ini" }) fs::remove(fs::u8path(keep + kinds[i] + "-" + made), x);
    }
    if (stopped) return SDL_GetTicks() - began > 180000 ? "This game is too slow on this PC for an online match." : "stopped";
    constexpr size_t kSame = 2980;   /* (the last frames of 3000 may still wait to be confirmed) */
    for (int i = 0; i < 3; i++) if (code[i] || said[i].size() < kSame) return "The game does not start.";
    bool same = true;
    for (size_t n = 0; n < kSame && same; n++) same = said[0][n] == said[1][n] && said[0][n] == said[2][n];
    fprintf(stderr, "online: %s tried, %zu, %zu and %zu frames, %u ms: %s\n", title.id, said[0].size(), said[1].size(), said[2].size(), SDL_GetTicks() - began, same ? "the same" : "not the same");
    return same ? "" : kChanges;
}
// --ag-online cps <game> <zip> --try, from the game's worker (ag_cps_worker.cpp). 0: tried and noted, or the window was closed
int capcom_main(const std::string &set, const std::string &zip)
{
    const auto *title = ag::pilot::find(set);
    if (!title) return 2;
    std::error_code x;
    fs::create_directories(fs::u8path(ag::paths::cps_settings() + "/" + set), x);
    plat_steady(nullptr);
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER)) return 1;
    std::string why;
    {
        Room room;
        const char *name = getenv("AG_GAME_TITLE");
        if (!room.open(name && *name ? name : set, why)) return 1;
        why = try_capcom(*title, zip, [&](int percent) {
            room.say("Trying the game for online play: " + std::to_string(percent) + "%", "Only this once. It is played by itself, and must stay the same.");
            return !room.left && room.answer != -2;
        });
    }
    SDL_Quit();
    fprintf(stderr, "online: %s\n", why.empty() ? "it plays online" : why.c_str());
    if (why == "stopped") return 0;
    if (!why.empty() && why != kChanges) return 1;   /* (it may go better next time) */
    ag::pilot::tried_note(*title, zip, why);
    return 0;
}

// The match of a MAME game: its MAME waits for each frame's controls (ag_link.h)
int play_mame(Room &room, Tape &tape, const std::string &set, const std::string &game, bool full, bool &was_on, std::string &why)
{
    const int me = ngl_net_player();
    ag::Link link;
    const int port = link.open();
    if (!port) { why = "A connection inside this PC could not be made."; return 0; }
    plat_setenv("AG_LINK_PORT", std::to_string(port).c_str());
    plat_setenv("AG_LINK_MATCH", "1");
    plat_setenv("AG_LINK_SAY", ("The match is on. You are player " + std::to_string(me + 1)).c_str());
    const std::string log = ag::engines::log("mame");
    /* Windows can hold up whoever starts a program this large (its virus scanner reads the whole of it the first time). So
       that is done beside: the others hear from this side meanwhile, or the match would be over after 5 seconds */
    auto starting = std::async(std::launch::async, [log, words = ag::engines::match_command("mame", set, game, full, port)] {
        if (const char *late = getenv("AG_ONLINE_TEST_LATE")) SDL_Delay((Uint32)atoi(late));
        return start(words, log);
    });
    while (starting.wait_for(std::chrono::milliseconds(2)) != std::future_status::ready) {
        if (why.empty()) tape.pump(why);
        room.say("The match is on. The game is starting");
    }
    plat_proc *mame = starting.get();
    if (mame && (!why.empty() || room.left)) { finish(mame, link); return 0; }
    if (!mame) { why = std::string("The game did not start: ") + plat_spawn_error(); return 0; }
    static const char *const auto_ = getenv("AG_ONLINE_AUTO");
    Hands made(auto_ ? (uint32_t)atoi(auto_) : 1);
    const Uint32 began = SDL_GetTicks();
    Uint32 heard = began, first = 0;
    uint64_t frames = 0;
    int code = -1;
    ag::pads::Controls keys;
    while (!plat_poll(mame, &code)) {
        if (!tape.pump(why)) break;
        const Uint32 now = SDL_GetTicks();
        link.poll();
        bool summed = false;
        uint32_t sum = 0;
        const bool front = plat_game_in_front(mame);
        while (link.frame(summed, sum)) {
            if (summed) tape.sum(frames, sum);
            if (keys.empty()) keys = ag::buttons::controls(ag::buttons::arcade_kind(link.has), set);
            tape.hand(auto_ ? made.at(me, frames) : front ? ag::pads::cabinet(0, link.has, keys) : 0);
            frames++;
            heard = now;
            if (!first) first = now;
        }
        for (uint16_t all[4]; tape.next(all);) if (!link.controls(all)) break;
        if (!first && now - began > 60000) { why = "The game did not start."; break; }   /* (sooner than the others give up: kStart) */
        if (first && now - heard > 20000 && tape.given == frames) { why = "The game stopped answering."; break; }
        if (room.win) {   // the window stays until the game's is there
            if (front || (first && now - first > 4000)) room.close();
            else { room.say("The match is on. The game is starting"); if (room.left) break; }
        } else {
            SDL_Event e;
            while (SDL_PollEvent(&e)) ag::pads::event(e);
            SDL_Delay(1);
        }
        ag::pads::update();
    }
    finish(mame, link);
    was_on = frames > 0;
    fprintf(stderr, "online: %llu frames played, waited %llu times, %u sums the same\n", (unsigned long long)frames, (unsigned long long)tape.waited, ngl_net_sums());
    if (why.empty() && !frames) { why = ag::engines::why("mame", log); if (why.empty()) why = "The game did not start."; }
    return 0;
}

// The match of a PSP game. Once the friends have left, this PSP goes on alone: the player can still save
void play_psp(std::unique_ptr<Room> &room, const std::string &set, const std::string &game, const std::string &name, bool full, bool &was_on, std::string &why)
{
    const bool host = ngl_net_hosting();
    ag::adhoc::Server server;   // the host's is for all; another side's own one is for when the match is over
    struct Other { int player; ag::adhoc::Tunnel tunnel; ag::adhoc::Stream line; };
    std::vector<std::unique_ptr<Other>> others;   // the host has a line to each, the others have one to the host
    for (int p = host ? 1 : 0; p < (host ? ngl_net_players() : 1); p++) others.push_back(std::unique_ptr<Other>(new Other{ p, ag::adhoc::Tunnel(host ? &server : nullptr), {} }));
    bool over = false;
    Uint32 told = SDL_GetTicks();
    size_t went = 0, came = 0;
    ag::psp::Way w;
    w.set = set; w.file = game; w.full = full;
    w.name = name.substr(0, name.find('#'));
    w.come = [&](ag::adhoc::WireP c, bool post) { if (host || over) server.come(std::move(c), post); else others[0]->tunnel.come(std::move(c), post); };
    w.turn = [&]() {
        if (!over) {
            uint16_t all[4];
            ngl_net_ready();
            while (ngl_net_tape_next(all)) {}   // (nobody's controls go over; it tells the others that this one is there, and measures the way)
            const char *e = ngl_net_ended();
            for (auto &o : others) if (!e && o->tunnel.broken) e = "The connection between the PSPs failed.";
            if (e) {
                fprintf(stderr, "online: %s\n", e);
                why = e;
                over = true;
                for (auto &o : others) o->tunnel.end();
            } else {
                const uint64_t now = ag::adhoc::clock_ms();
                uint8_t p[2048];
                int from = 0;
                for (size_t n; (n = ngl_net_own_take(&from, p, sizeof p)) > 0; came += n)
                    for (auto &o : others) if (o->player == from) o->line.came(p, n, now);
                for (auto &o : others) {
                    o->line.ping = ngl_net_ping();
                    o->tunnel.run(o->line);
                    for (std::string out; o->line.next(out, now); went += out.size()) ngl_net_own_send(o->player, out.data(), out.size());
                }
            }
        }
        server.run();
        if (const Uint32 now = SDL_GetTicks(); !over && now - told > 5000) {
            told = now;
            uint64_t again = 0;
            for (auto &o : others) again += o->line.again;
            fprintf(stderr, "online: ping %d ms, %zu bytes to the other PSP%s, %zu from there, %llu pieces sent again\n", ngl_net_ping(), went, others.size() > 1 ? "s" : "", came, (unsigned long long)again);
            fflush(stderr);
        }
    };
    // "Ben is here", "Ben and Cem are here"; who makes the room in the game is the host
    std::string who;
    std::vector<std::string> names;
    for (int p = 0; p < ngl_net_players(); p++) if (p != ngl_net_player()) {
        const std::string n = ngl_net_name(p);
        names.push_back(n.empty() ? "a friend" : n.substr(0, n.find('#')));
    }
    for (size_t i = 0; i < names.size(); i++) who += (i ? i + 1 == names.size() ? " and " : ", " : "") + names[i];
    const std::string first = names.empty() ? "your friend" : names[0];
    if (!who.empty()) who[0] = (char)toupper((unsigned char)who[0]);
    const bool test = getenv("AG_ONLINE_AUTO") != nullptr;
    for (const Uint32 began = SDL_GetTicks(); !over && SDL_GetTicks() - began < (test ? 1000u : 30000u);) {
        w.turn();
        bool go = false;
        room->frame([&](Room::Paint &p) {
            ImFont *f = arcade::regular();
            p.middle(arcade::semibold(), 24, arcade::TEXT, who + (names.size() > 1 ? " are here" : " is here")); p.y += 50 * p.s;
            p.middle(f, 17, arcade::TEXT, "Now choose the game's own wireless mode (Ad Hoc, Multiplayer)."); p.y += 28 * p.s;
            p.middle(f, 17, arcade::TEXT, host ? "You make the room in the game, " + (names.size() > 1 ? "the others join it." : first + " joins it.") : (char)toupper((unsigned char)first[0]) + first.substr(1) + " makes the room in the game, you join it."); p.y += 56 * p.s;
            const float wide = 230 * p.s, x = (p.size.x - wide) / 2;
            const auto name = p.buttons();
            go = arcade::button(p.dl, ImVec2(x, p.y), ImVec2(x + wide, p.y + 50 * p.s), (name ? "{" + name(SDL_CONTROLLER_BUTTON_A) + "}  " : "") + "Start the game", arcade::PRIMARY, p.s); p.y += 74 * p.s;
            p.foot("Enter: start     Esc: back");
        }, 2);
        if (go || room->answer == 1) break;
        if (room->left || room->answer == -2) return;
    }
    if (over) return;
    room->say("The game is starting");
    w.shown = [&]() { room.reset(); };
    was_on = true;
    if (ag::psp::play(w) && why.empty()) why = "The game stopped by itself.";
}
}

int ag_online_main(int argc, char **argv)
{
    if (argc < 6) { printf("--ag-online engine set game --host | --join CODE\n"); return 2; }
    const std::string engine = argv[2], set = argv[3], game = argv[4];
    if (engine == "cps") return argc == 6 && !strcmp(argv[5], "--try") ? capcom_main(set, game) : 2;
    NglNetSettings net = {};
    net.delay = 0;
    net.ask = true;
    bool full = false, chosen = false;
    Tape tape;
    for (int i = 5; i < argc; i++) {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--host") { chosen = net.hosting = true; if (more && atoi(argv[i + 1]) > 0) net.port = atoi(argv[++i]); }
        else if (a == "--join" && more) { chosen = true; net.address = argv[++i]; }
        else if (a == "--net-delay" && more) tape.least = std::clamp(atoi(argv[++i]), 0, 7);   // (else measured, see Tape::pump)
        else if (a == "--net-name" && more) net.name = argv[++i];
        else if (a == "--net-list") net.listed = true;
        else if (a == "--net-door" && more) {
            const std::string d = argv[++i];
            net.ask = d != "open";
            net.door = d == "known" ? 2 : d == "only" ? 3 : 0;
        }
        else if (a == "--net-known" && more) net.known = argv[++i];
        else if (a == "--net-lobby") net.lobby = true;
        else if (a == "--net-players" && more) net.players = atoi(argv[++i]);
        else if (a == "--net-peer" && more) net.peers = argv[++i];
        else if (a == "--net-local" && more) net.local_port = atoi(argv[++i]);
        else if (a == "--net-forward" && more) net.forward = strcmp(argv[++i], "off") != 0;
        else if (a == "--net-service" && more) net.service = argv[++i];
        else if (a == "--net-result" && more) result_file = argv[++i];
        else if (a == "--net-fake" && more) sscanf(argv[++i], "%d:%d:%d", &net.fake_lag, &net.fake_jitter, &net.fake_loss);
        else if (a == "--fullscreen") full = true;
    }
    if (!chosen) return 2;
    std::string same, why;
    if (!ag::engines::match_ready(engine, set, game, same)) return give_up("This game does not play online.", false);
    if (std::string part = ag::engines::part(engine); !ag::parts::open(part, why)) return give_up(why, false);
    if (ag::engines::match_tested(engine, set, why) && !why.empty()) return give_up(why, false);
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");   /* (MAME's window is the one in front) */
    plat_steady(nullptr);
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER)) return give_up(SDL_GetError(), false);
    SDL_Window *behind = SDL_CreateWindow("Arcade Games", 0, 0, 64, 64, SDL_WINDOW_HIDDEN);
    const bool console = ag::machines::find(engine) != nullptr;   // (it is played in this program)
    ag::pads::start(console ? nullptr : behind);
    const char *title = getenv("AG_GAME_TITLE");
    auto room = std::make_unique<Room>();
    if (!room->open(title && *title ? title : set, why)) return give_up(why, false);

    if (net.hosting && !ag::engines::match_tested(engine, set, why)) {
        why = try_twice(engine, set, game, [&](int percent) {
            room->say("Trying the game for online play: " + std::to_string(percent) + "%", "Only this once. It is played twice by itself, and must stay the same.");
            return !room->left && room->answer != -2;
        });
        if (why == "stopped") return 0;
        if (why.empty() || why == kChanges || why == kSpecial) ag::engines::match_note(engine, set, why);   /* (anything else may go better next time) */
        if (!why.empty()) return give_up(why, false);
    }

    if (engine == "mame") {   /* read once, while the players still wait for each other: then Windows starts it at once in the match */
        const std::string exe = ag::engines::folder(*ag::engines::find(engine)) + "/" + ag::engines::find(engine)->program;
        std::thread([exe] { if (plat_proc *p = start({ exe, "-version" }, "")) { int code; for (int i = 0; i < 6000 && !plat_poll(p, &code); i++) SDL_Delay(10); plat_free(p); } }).detach();
    }
    ngl_net_tape(ag::engines::match_id(engine, set, game).c_str(), same.c_str(), ag::engines::match_title(engine, set, game).c_str());
    char text[512] = "";
    net.most = ag::engines::match_most(engine, set, game);
    if (!ngl_net_begin(&net, text, sizeof text)) return give_up(text, false);
    const int on = wait_for_friends(*room, why);
    if (on <= 0) { ngl_net_end(); return on < 0 ? give_up(why, false) : 0; }
    fprintf(stderr, "online: the match is on\n");
    bool was_on = false;
    if (console) {
        room.reset();
        ag_core_match(tape, ngl_net_player(), ag::engines::command(engine, set, game, full, false), was_on, why);
        fprintf(stderr, "online: %llu frames played, waited %llu times, %u sums the same\n", (unsigned long long)tape.given, (unsigned long long)tape.waited, ngl_net_sums());
    } else if (engine == "psp") play_psp(room, set, game, net.name ? net.name : "", full, was_on, why);
    else play_mame(*room, tape, set, game, full, was_on, why);
    ngl_net_end();
    room.reset();
    SDL_Quit();
    return why.empty() ? 0 : give_up(why, was_on);
}
