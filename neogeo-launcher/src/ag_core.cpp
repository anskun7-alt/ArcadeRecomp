// SPDX-License-Identifier: GPL-3.0-only
// Plays a game with a libretro core (ArcadeRecomp):
//   arcade-launcher.exe --ag-core core.dll game folder name [--machine nes] [--fullscreen] [--continue]
// A process of its own, as every game is. The core draws and sounds; the window, the controls, the menu (F1) and the
// saved games (F5, F9) are the launcher's. Folder: where it keeps the memory card, the saved games and the picture.
// Machine: a line of ag_machines.cpp, which says what is a cartridge and which key is which button; PlayStation without it.
// A computer's game gets the keyboard and the mouse as its own: the launcher keeps F12 (the menu) and F11 there.
// Who plays with which controller and which keyboard is chosen in the launcher (ag_pads.h). An online match runs here too:
// ag_online.cpp has the line to the other side, and gives each picture both players' controls (ag_core_match).
#include "ag_core.h"
#include "controls_ui.h"
#include "ag_discs.h"
#include "ag_engines.h"
#include "ag_machines.h"
#include "ag_pads.h"
#include "ag_paths.h"
#include "ag_sfx.h"
#include "arcade_look.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"
#include "libretro.h"
#include "neoui.h"
#include "ngl_net.h"
#include "platform.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace {
namespace fs = std::filesystem;
struct Core {
    void (*init)(), (*deinit)(), (*run)(), (*reset)(), (*unload)();
    void (*info)(retro_system_info *), (*av)(retro_system_av_info *);
    void (*port)(unsigned, unsigned);
    void (*environment)(retro_environment_t); void (*video)(retro_video_refresh_t); void (*audio)(retro_audio_sample_t);
    void (*audio_batch)(retro_audio_sample_batch_t); void (*poll)(retro_input_poll_t); void (*state)(retro_input_state_t);
    bool (*load)(const retro_game_info *), (*save)(void *, size_t), (*restore)(const void *, size_t);
    size_t (*save_size)(), (*memory_size)(unsigned);
    void *(*memory)(unsigned);
} core;
std::string dir, name, saves, heading;
retro_pixel_format format = RETRO_PIXEL_FORMAT_0RGB1555;
retro_system_av_info av;
SDL_Renderer *ren;
SDL_Texture *tex, *big;          // big: the picture in whole multiples, for the sharp look
SDL_AudioDeviceID sound;
int sound_rate;
ag::pads::Pad held[4];          // what each player holds
ag::pads::Keymap keys[2];       // the keys of players 1 and 2 at one keyboard, as this machine's buttons
bool four, standard, stick_too = true;   // PlayStation, of this game: a multitap; a pad without sticks; the left stick is the cross too
ag::online::Tape *tape;         // an online match
bool made;                      // the controls are those in `both` (a match of two to four, or a try)
uint16_t both[4];
int seat;                       // whose controls this side's are, in a match
std::string ended;              // why a match is over
std::vector<uint8_t> frame;     // the last picture as it came
int fw, fh, fpitch;
bool quit, paused, picture_new, full, wide, sharp;   // wide: over the whole window; sharp: square points
int slot = 1, count;            // count: the frames played
const ag::machines::Machine *machine;
// The PlayStation: its engine keeps the choices it was tested with, and its pads have sticks. (Not every machine whose games are discs)
bool disc() { return !strcmp(machine->id, "ps1"); }
neoui::Menu menu;               // the menu over a game, as in the other games
std::string said;
Uint32 said_until;
void say(const std::string &s, Uint32 ms = 2500) { said = s; said_until = SDL_GetTicks() + ms; }
// A computer: the keys are its keyboard, and the mouse is its mouse once the picture is clicked (the menu gives it back).
bool computer, joy_keys;        // joy_keys: the arrow keys, Right Ctrl and Right Shift are its joystick, not keys
retro_keyboard_event_t key_event;
bool key_down[RETROK_LAST];     // as its engine was told last
struct Mouse { bool ours, wait; int dx, dy, wheel, turned; Uint32 buttons; } mouse;   // ours: the computer has it; wait: until the click that gave it is over
std::vector<char> going_on;     // "Continue" on a computer whose engine takes a saved game only once a program runs: kept until it does

// A disc is opened by its engine. A cartridge is read here, out of its ZIP too, and given to the engine whole.
std::vector<uint8_t> rom;       // (it stays as long as the game runs: some engines play from it)
std::string rom_name, rom_ending, rom_path, rom_copy;
retro_game_info_ext rom_info;
bool upright;                   // a WonderSwan game that is held upright
std::vector<std::pair<std::string, bool>> by_path;   // files with these endings the engine opens itself, or not
std::string systems;            // --system: where the player's BIOS files are kept
// The engine's settings: its own choice for each, except these
std::map<std::string, std::string> settings = {
    { "gearsystem_ym2413", "Disabled" },             // (that chip is not in it: scripts/cores/gearsystem)
    { "virtualjaguar_netlink", "disabled" },         // (the cable to another console over the network: nothing of ours goes online by itself)
};
bool settings_new;

void RETRO_CALLCONV core_log(retro_log_level level, const char *format_, ...)
{
    static const bool all = getenv("AG_CORE_TEST_LOG") != nullptr;   // tests: everything the engine says, not only what went wrong
    if (level < RETRO_LOG_WARN && !all) return;
    char line[2048];
    va_list a;
    va_start(a, format_);
    vsnprintf(line, sizeof line, format_, a);
    va_end(a);
    const size_t n = strlen(line);
    printf(n && line[n - 1] != '\n' ? "%s\n" : "%s", line);   // (a line of its own, also when the engine does not end it)
    fflush(stdout);
}
bool RETRO_CALLCONV shake(unsigned player, retro_rumble_effect effect, uint16_t strength);
bool RETRO_CALLCONV environment(unsigned what, void *data)
{
    switch (what) {
    case RETRO_ENVIRONMENT_GET_CAN_DUPE: *(bool *)data = true; return true;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: *(const char **)data = (systems.empty() ? dir : systems).c_str(); return true;   // (ag_bios.h)
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char **)data = saves.c_str(); return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: ((retro_log_callback *)data)->log = core_log; return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        format = *(const retro_pixel_format *)data;
        if (tex) { SDL_DestroyTexture(tex); tex = nullptr; }
        return true;
    case RETRO_ENVIRONMENT_SET_GEOMETRY: av.geometry = *(const retro_game_geometry *)data; return true;
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO: av = *(const retro_system_av_info *)data; return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *(bool *)data = settings_new; settings_new = false; return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:   // "What it is; its own choice|another|another"
        if (disc()) return false;           // (the PlayStation engine keeps the choices it was tested with)
        for (auto *v = (const retro_variable *)data; v && v->key; v++) {
            const std::string t = v->value ? v->value : "";
            const size_t a = t.find(';') == t.npos ? t.npos : t.find_first_not_of(' ', t.find(';') + 1);
            if (a != t.npos) settings.emplace(v->key, t.substr(a, t.find('|', a) - a));
        }
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        auto *v = (retro_variable *)data;
        const auto it = settings.find(v->key ? v->key : "");
        v->value = it == settings.end() ? nullptr : it->second.c_str();
        return v->value != nullptr;
    }
    case RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE: ((retro_rumble_interface *)data)->set_rumble_state = shake; return true;
    case RETRO_ENVIRONMENT_SET_CONTENT_INFO_OVERRIDE:
        for (auto *o = (const retro_system_content_info_override *)data; o && o->extensions; o++) by_path.emplace_back(std::string("|") + o->extensions + "|", o->need_fullpath);
        return true;
    case RETRO_ENVIRONMENT_GET_GAME_INFO_EXT: *(const retro_game_info_ext **)data = &rom_info; return !rom.empty();
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS: return true;
    case RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK: key_event = ((const retro_keyboard_callback *)data)->callback; return true;
    case RETRO_ENVIRONMENT_SHUTDOWN: quit = true; return true;
    case RETRO_ENVIRONMENT_SET_MESSAGE: say(((const retro_message *)data)->msg); printf("%s\n", said.c_str()); return true;
    default: return false;
    }
}
int bytes() { return format == RETRO_PIXEL_FORMAT_XRGB8888 ? 4 : 2; }
Uint32 sdl_format() { return format == RETRO_PIXEL_FORMAT_XRGB8888 ? SDL_PIXELFORMAT_RGB888 : format == RETRO_PIXEL_FORMAT_RGB565 ? SDL_PIXELFORMAT_RGB565 : SDL_PIXELFORMAT_RGB555; }
void RETRO_CALLCONV video(const void *data, unsigned w, unsigned h, size_t pitch)
{
    if (!data || !w || !h) return;
    fw = (int)w; fh = (int)h; fpitch = fw * bytes();
    frame.resize((size_t)fpitch * h);
    for (unsigned y = 0; y < h; y++) memcpy(&frame[(size_t)y * fpitch], (const uint8_t *)data + y * pitch, (size_t)fpitch);
    picture_new = true;
}
struct Heard { bool on; size_t n; int loudest; } heard;   // for the test without a window
// A match goes at the pace of both PCs, so there the sound is fitted to the pictures: up to half a percent longer or shorter,
// which nobody hears. (A game on this PC alone does it the other way round: picture_time)
double fit = 0;                                          // 0: as it is; else how far it goes on in the engine's sound for one sample
const int16_t *fitted(const int16_t *data, size_t &n)
{
    static std::vector<int16_t> out;
    static int16_t before[2];                            // the last sample of the time before
    static double at = 0;                                // where the next one is, counted from data[0]
    out.clear();
    for (; at < (double)n - 1; at += fit) {
        const int i = (int)std::floor(at);
        const int16_t *a = i < 0 ? before : data + 2 * i, *b = data + 2 * (i + 1);
        for (int c = 0; c < 2; c++) out.push_back((int16_t)std::lround(a[c] + (b[c] - a[c]) * (at - i)));
    }
    if (n) { at -= (double)n; memcpy(before, data + 2 * (n - 1), sizeof before); }
    n = out.size() / 2;
    return out.data();
}
size_t RETRO_CALLCONV audio_batch(const int16_t *data, size_t n)
{
    const size_t all = n;
    if (fit > 0) data = fitted(data, n);
    // (what does not fit is dropped: a sound that is late is worse than one that is missing)
    if (sound && SDL_GetQueuedAudioSize(sound) < 4u * (Uint32)sound_rate / 6) SDL_QueueAudio(sound, data, (Uint32)n * 4);
    if (heard.on) { heard.n += n; for (size_t i = 0; i < 2 * n; i++) heard.loudest = std::max(heard.loudest, std::abs((int)data[i])); }
    return all;
}
const double SOUND_AHEAD = 0.06;   // seconds
void quiet()
{
    const std::vector<char> none((size_t)(sound_rate * SOUND_AHEAD) * 4);
    SDL_QueueAudio(sound, none.data(), (Uint32)none.size());
}
void open_sound()   // again when the game changes its speed
{
    const int rate = (int)std::lround(av.timing.sample_rate);
    if (rate == sound_rate || rate < 1000) return;
    if (sound) SDL_CloseAudioDevice(sound);
    SDL_AudioSpec want{}, have{};
    want.freq = sound_rate = rate; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = rate > 64000 ? 4096 : 1024;
    sound = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (!sound) return;
    quiet();
    SDL_PauseAudioDevice(sound, 0);
}
// How long a picture stays: as the engine says, and up to 3 % more or less as the sound asks for it. (Some engines give a
// little more or less sound than they say. By the clock alone it would run out, or pile up until some of it is dropped.)
double picture_time()
{
    const double t = 1.0 / std::clamp(av.timing.fps, 10.0, 240.0);
    return sound && !tape ? t * (1 + std::clamp((SDL_GetQueuedAudioSize(sound) / (4.0 * sound_rate) - SOUND_AHEAD) / 2, -0.03, 0.03)) : t;
}
void RETRO_CALLCONV audio(int16_t l, int16_t r) { const int16_t s[2] = { l, r }; audio_batch(s, 1); }
void RETRO_CALLCONV poll() {}

// Tests: keys pressed by the clock instead of by hand, "60:1 200-260:Right 300:A" (frames, key). A key with two words in
// its name: "Left_Ctrl". A computer's mouse: MouseLeft MouseRight MouseUp MouseDown move it, MouseL and MouseR are its buttons.
struct Press { int from, to; SDL_Scancode key; int mouse; };
std::vector<Press> script;
void read_script()
{
    const char *t = getenv("AG_CORE_TEST_KEYS");
    for (char key[16]; t && *t;) {
        Press p{};
        int used = 0;
        if (sscanf(t, " %d-%d:%15s%n", &p.from, &p.to, key, &used) != 3) { if (sscanf(t, " %d:%15s%n", &p.from, key, &used) != 2) break; p.to = p.from + 5; }
        static const char *const mice[] = { "MouseLeft", "MouseRight", "MouseUp", "MouseDown", "MouseL", "MouseR" };
        for (int i = 0; i < 6; i++) if (!strcmp(key, mice[i])) p.mouse = i + 1;
        for (char *c = key; *c; c++) if (*c == '_') *c = ' ';
        p.key = p.mouse ? SDL_SCANCODE_UNKNOWN : SDL_GetScancodeFromName(key);
        script.push_back(p);
        t += used;
    }
    // tests: a setting of the engine other than its own choice, "pokemini_lcdmode=2shades;other=value"
    const char *s = getenv("AG_CORE_TEST_SET");
    for (std::string all = s ? s : ""; !all.empty();) {
        const std::string one = all.substr(0, all.find(';'));
        all.erase(0, one.size() + 1);
        if (const size_t is = one.find('='); is != one.npos) settings[one.substr(0, is)] = one.substr(is + 1);
    }
}
bool down(SDL_Scancode k)       // on a computer's keyboard
{
    for (const auto &p : script) if (p.key == k && count >= p.from && count <= p.to) return true;
    return script.empty() && SDL_GetKeyboardState(nullptr)[k];
}
// A computer's keyboard: what engines call each key, by where the key is (as on a keyboard with American letters)
unsigned retro_key(int s)
{
    if (s >= SDL_SCANCODE_A && s <= SDL_SCANCODE_Z) return RETROK_a + (unsigned)(s - SDL_SCANCODE_A);
    if (s >= SDL_SCANCODE_1 && s <= SDL_SCANCODE_9) return RETROK_1 + (unsigned)(s - SDL_SCANCODE_1);
    if (s >= SDL_SCANCODE_F1 && s <= SDL_SCANCODE_F10) return RETROK_F1 + (unsigned)(s - SDL_SCANCODE_F1);   // (F11 and F12 are the launcher's)
    if (s >= SDL_SCANCODE_KP_1 && s <= SDL_SCANCODE_KP_9) return RETROK_KP1 + (unsigned)(s - SDL_SCANCODE_KP_1);
    static const struct { int s; unsigned k; } other[] = {
        { SDL_SCANCODE_0, RETROK_0 }, { SDL_SCANCODE_RETURN, RETROK_RETURN }, { SDL_SCANCODE_ESCAPE, RETROK_ESCAPE }, { SDL_SCANCODE_BACKSPACE, RETROK_BACKSPACE },
        { SDL_SCANCODE_TAB, RETROK_TAB }, { SDL_SCANCODE_SPACE, RETROK_SPACE }, { SDL_SCANCODE_MINUS, RETROK_MINUS }, { SDL_SCANCODE_EQUALS, RETROK_EQUALS },
        { SDL_SCANCODE_LEFTBRACKET, RETROK_LEFTBRACKET }, { SDL_SCANCODE_RIGHTBRACKET, RETROK_RIGHTBRACKET }, { SDL_SCANCODE_BACKSLASH, RETROK_BACKSLASH },
        { SDL_SCANCODE_NONUSHASH, RETROK_BACKSLASH }, { SDL_SCANCODE_SEMICOLON, RETROK_SEMICOLON }, { SDL_SCANCODE_APOSTROPHE, RETROK_QUOTE }, { SDL_SCANCODE_GRAVE, RETROK_BACKQUOTE },
        { SDL_SCANCODE_COMMA, RETROK_COMMA }, { SDL_SCANCODE_PERIOD, RETROK_PERIOD }, { SDL_SCANCODE_SLASH, RETROK_SLASH }, { SDL_SCANCODE_CAPSLOCK, RETROK_CAPSLOCK },
        { SDL_SCANCODE_PRINTSCREEN, RETROK_PRINT }, { SDL_SCANCODE_SCROLLLOCK, RETROK_SCROLLOCK }, { SDL_SCANCODE_PAUSE, RETROK_PAUSE }, { SDL_SCANCODE_INSERT, RETROK_INSERT },
        { SDL_SCANCODE_HOME, RETROK_HOME }, { SDL_SCANCODE_PAGEUP, RETROK_PAGEUP }, { SDL_SCANCODE_DELETE, RETROK_DELETE }, { SDL_SCANCODE_END, RETROK_END },
        { SDL_SCANCODE_PAGEDOWN, RETROK_PAGEDOWN }, { SDL_SCANCODE_RIGHT, RETROK_RIGHT }, { SDL_SCANCODE_LEFT, RETROK_LEFT }, { SDL_SCANCODE_DOWN, RETROK_DOWN }, { SDL_SCANCODE_UP, RETROK_UP },
        { SDL_SCANCODE_NUMLOCKCLEAR, RETROK_NUMLOCK }, { SDL_SCANCODE_KP_DIVIDE, RETROK_KP_DIVIDE }, { SDL_SCANCODE_KP_MULTIPLY, RETROK_KP_MULTIPLY }, { SDL_SCANCODE_KP_MINUS, RETROK_KP_MINUS },
        { SDL_SCANCODE_KP_PLUS, RETROK_KP_PLUS }, { SDL_SCANCODE_KP_ENTER, RETROK_KP_ENTER }, { SDL_SCANCODE_KP_0, RETROK_KP0 }, { SDL_SCANCODE_KP_PERIOD, RETROK_KP_PERIOD },
        { SDL_SCANCODE_NONUSBACKSLASH, RETROK_OEM_102 }, { SDL_SCANCODE_KP_EQUALS, RETROK_KP_EQUALS }, { SDL_SCANCODE_LCTRL, RETROK_LCTRL }, { SDL_SCANCODE_LSHIFT, RETROK_LSHIFT },
        { SDL_SCANCODE_LALT, RETROK_LALT }, { SDL_SCANCODE_LGUI, RETROK_LSUPER }, { SDL_SCANCODE_RCTRL, RETROK_RCTRL }, { SDL_SCANCODE_RSHIFT, RETROK_RSHIFT },
        { SDL_SCANCODE_RALT, RETROK_RALT }, { SDL_SCANCODE_RGUI, RETROK_RSUPER }, { SDL_SCANCODE_APPLICATION, RETROK_MENU } };
    for (const auto &o : other) if (o.s == s) return o.k;
    return RETROK_UNKNOWN;
}
bool joystick_key(int s)   // on a computer's keyboard, when the player wants a joystick there (set_keys)
{
    return joy_keys && (s == SDL_SCANCODE_UP || s == SDL_SCANCODE_DOWN || s == SDL_SCANCODE_LEFT || s == SDL_SCANCODE_RIGHT || s == SDL_SCANCODE_RCTRL || s == SDL_SCANCODE_RSHIFT);
}
// Before every picture of a computer: its engine hears which keys went down or up, and what the mouse did meanwhile.
// With the menu open or the game paused every key is up.
void computer_frame()
{
    if (!computer) return;
    const bool off = !menu.empty() || paused;
    bool now[RETROK_LAST] = {};
    for (int s = SDL_SCANCODE_A; !off && s <= SDL_SCANCODE_RGUI; s++)
        if (const unsigned k = retro_key(s); k && !joystick_key(s) && down((SDL_Scancode)s)) now[k] = true;
    const uint16_t with = (uint16_t)((now[RETROK_LSHIFT] || now[RETROK_RSHIFT] ? RETROKMOD_SHIFT : 0) | (now[RETROK_LCTRL] || now[RETROK_RCTRL] ? RETROKMOD_CTRL : 0) |
                                     (now[RETROK_LALT] || now[RETROK_RALT] ? RETROKMOD_ALT : 0) | (now[RETROK_LSUPER] || now[RETROK_RSUPER] ? RETROKMOD_META : 0));
    for (unsigned k = 1; k < RETROK_LAST; k++) if (now[k] != key_down[k]) { key_down[k] = now[k]; if (key_event) key_event(now[k], k, 0, with); }
    mouse.dx = mouse.dy = 0; mouse.buttons = 0; mouse.turned = mouse.wheel; mouse.wheel = 0;
    for (const auto &p : script) if (p.mouse && count >= p.from && count <= p.to) switch (p.mouse) {   // (tests)
        case 1: mouse.dx -= 3; break;
        case 2: mouse.dx += 3; break;
        case 3: mouse.dy -= 3; break;
        case 4: mouse.dy += 3; break;
        case 5: mouse.buttons |= SDL_BUTTON_LMASK; break;
        default: mouse.buttons |= SDL_BUTTON_RMASK; break;
    }
    if (!mouse.ours || off) return;
    mouse.buttons = SDL_GetRelativeMouseState(&mouse.dx, &mouse.dy);
    if (mouse.wait) { mouse.wait = mouse.buttons != 0; mouse.buttons = 0; }
}
void mouse_to(bool the_computer)
{
    if (mouse.ours == the_computer) return;
    mouse.ours = mouse.wait = the_computer;
    SDL_SetRelativeMouseMode(the_computer ? SDL_TRUE : SDL_FALSE);
    SDL_GetRelativeMouseState(nullptr, nullptr);   // (what it moved before is not the computer's)
}
// The keys of the launcher: arrows + A S D Z X C Q W for player 1, I J K L + F G H V B N R T for player 2, in the order
// of the machine's buttons; start 1 and 2 (and Enter), select 5 and 6. On a computer the keys are the computer's, but for
// its joystick when the player wants that: then the arrows, Right Ctrl and Right Shift are one
const SDL_Scancode rows[2][8] = { { SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_C, SDL_SCANCODE_Q, SDL_SCANCODE_W },
                                  { SDL_SCANCODE_F, SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_V, SDL_SCANCODE_B, SDL_SCANCODE_N, SDL_SCANCODE_R, SDL_SCANCODE_T } };
void set_keys()
{
    static const SDL_Scancode ways[2][4] = { { SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT }, { SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L } };
    for (int p = 0; p < 2; p++) {
        auto &b = keys[p].button;
        if (computer) {
            for (auto &k : b) k = SDL_SCANCODE_UNKNOWN;
            if (p || !joy_keys) continue;
            for (int i = 0; i < 4; i++) b[ag::pads::UP + i] = ways[0][i];
            b[ag::pads::SOUTH] = SDL_SCANCODE_RCTRL;
            b[ag::pads::EAST] = SDL_SCANCODE_RSHIFT;
            continue;
        }
        for (int i = 0; i < 4; i++) b[ag::pads::UP + i] = ways[p][i];
        b[ag::pads::START] = p ? SDL_SCANCODE_2 : SDL_SCANCODE_1;
        b[ag::pads::SELECT] = p ? SDL_SCANCODE_6 : SDL_SCANCODE_5;
        for (size_t i = 0; i < machine->buttons.size() && i < 8; i++) if (machine->buttons[i].id >= 0) b[machine->buttons[i].id] = rows[p][i];
    }
}
void read_hands()   // what the players hold, once for each picture
{
    static unsigned char typed[SDL_NUM_SCANCODES];
    const bool by_clock = !script.empty();
    if (by_clock) {
        memset(typed, 0, sizeof typed);
        for (const auto &p : script) if (p.key && count >= p.from && count <= p.to) typed[p.key] = 1;
    } else ag::pads::update();
    int half = 0;
    const unsigned char *k = by_clock ? typed : ag::pads::keys(0, half);
    static uint32_t not_yet[4];   // held since the menu was open: the game's only when let go and pressed again
    for (int p = 0; p < 4; p++) {
        uint32_t &v = (held[p] = ag::pads::hands(p, keys, by_clock ? typed : nullptr)).held;
        if (!p && !half && !computer && k[SDL_SCANCODE_RETURN] && !(SDL_GetModState() & KMOD_ALT)) v |= 1u << ag::pads::START;
        // the left stick is the cross too: pushed far on a PlayStation pad with sticks, whose game may read them itself
        const bool sticks = disc() && !standard && !tape;
        const int far_ = sticks ? 24000 : 16000, x = held[p].stick[0][0], y = held[p].stick[0][1];
        if (!sticks || stick_too) v |= (x < -far_) << ag::pads::LEFT | (x > far_) << ag::pads::RIGHT | (y < -far_) << ag::pads::UP | (y > far_) << ag::pads::DOWN;
        // (a cross cannot be pushed both ways at once, two keys can: some games go wrong then)
        for (const int way : { ag::pads::UP, ag::pads::LEFT }) if ((v >> way & 3) == 3) v &= ~(3u << way);
        not_yet[p] = menu.empty() ? not_yet[p] & v : ~0u;
        v &= ~not_yet[p];
    }
    if (upright && !count) held[0].held |= 1u << ag::pads::SELECT;   // (its engine turns the picture and the controls by this button)
}
int16_t RETRO_CALLCONV state(unsigned player, unsigned device, unsigned index, unsigned id)
{
    device &= RETRO_DEVICE_MASK;
    if (computer && device == RETRO_DEVICE_KEYBOARD) return id < RETROK_LAST && key_down[id];
    if (computer && device == RETRO_DEVICE_MOUSE) switch (id) {   // (what it did since the last picture)
        case RETRO_DEVICE_ID_MOUSE_X: return (int16_t)std::clamp(mouse.dx, -32767, 32767);
        case RETRO_DEVICE_ID_MOUSE_Y: return (int16_t)std::clamp(mouse.dy, -32767, 32767);
        case RETRO_DEVICE_ID_MOUSE_LEFT: return (mouse.buttons & SDL_BUTTON_LMASK) != 0;
        case RETRO_DEVICE_ID_MOUSE_RIGHT: return (mouse.buttons & SDL_BUTTON_RMASK) != 0;
        case RETRO_DEVICE_ID_MOUSE_MIDDLE: return (mouse.buttons & SDL_BUTTON_MMASK) != 0;
        case RETRO_DEVICE_ID_MOUSE_WHEELUP: return mouse.turned > 0;
        case RETRO_DEVICE_ID_MOUSE_WHEELDOWN: return mouse.turned < 0;
        default: return 0;
    }
    if (player > 3) return 0;
    const uint32_t buttons = made ? both[player] : menu.empty() && !paused ? held[player].held : 0;
    if (device == RETRO_DEVICE_JOYPAD) return id == RETRO_DEVICE_ID_JOYPAD_MASK ? (int16_t)(uint16_t)buttons : id < 16 ? buttons >> id & 1 : 0;
    if (device == RETRO_DEVICE_ANALOG && index < 2 && id < 2 && !made && menu.empty() && !paused) return held[player].stick[index][id];
    return 0;
}
uint16_t shaken[4][2];          // how the game wants each controller to shake
bool RETRO_CALLCONV shake(unsigned player, retro_rumble_effect effect, uint16_t strength)
{
    if (player > 3 || made) return false;
    shaken[player][effect == RETRO_RUMBLE_WEAK] = strength;
    return true;
}
void shake_on(bool playing)     // (a controller stops by itself after a second, so it is told again)
{
    static uint16_t now[4][2];
    static Uint32 at[4];
    for (int p = 0; p < 4; p++) {
        const uint16_t strong = playing ? shaken[p][0] : 0, weak = playing ? shaken[p][1] : 0;
        if (strong == now[p][0] && weak == now[p][1] && (!(strong | weak) || SDL_GetTicks() - at[p] < 500)) continue;
        now[p][0] = strong; now[p][1] = weak; at[p] = SDL_GetTicks();
        ag::pads::rumble(p, strong, weak);
    }
}
void plug_in()   // the controllers in the console
{
    if (disc()) {   // two, or four on a multitap
        settings["pcsx_rearmed_multitap"] = four ? "port 1" : "disabled";
        settings_new = true;
        for (unsigned i = 0; i < 8; i++) core.port(i, i >= (four ? 5u : 2u) ? RETRO_DEVICE_NONE : standard || made ? RETRO_DEVICE_JOYPAD : RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_ANALOG, 1));
        return;
    }
    // a third player on a Super Nintendo needs the adapter that was sold for it
    core.port(0, RETRO_DEVICE_JOYPAD);
    core.port(1, !strcmp(machine->id, "snes") && (made ? four : ag::pads::plays(2)) ? RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_JOYPAD, 0) : RETRO_DEVICE_JOYPAD);
}

void switched_on()   // after the start and after a reset
{
    // A Master System starts with a program of its own, which leaves here what its slots are set to. Games go by that:
    // without it they would switch their own cartridge off.
    if (!strcmp(machine->id, "sms") && core.memory_size(RETRO_MEMORY_SYSTEM_RAM)) *(uint8_t *)core.memory(RETRO_MEMORY_SYSTEM_RAM) = 0xab;
}

bool put(const std::string &file, const void *data, size_t n)   // whole or not at all
{
    const std::string part = file + ".part";
    { std::ofstream f(fs::u8path(part), std::ios::binary); if (!f.write((const char *)data, (std::streamsize)n)) return false; }
    return !plat_rename(part.c_str(), file.c_str());
}
std::vector<char> get(const std::string &file)
{
    std::ifstream f(fs::u8path(file), std::ios::binary);
    return { std::istreambuf_iterator<char>(f), {} };
}
bool save_state(const std::string &file)
{
    std::vector<uint8_t> b(core.save_size());
    return !b.empty() && core.save(b.data(), b.size()) && put(saves + "/" + file, b.data(), b.size());
}
bool load_state(const std::string &file) { const auto b = get(saves + "/" + file); return !b.empty() && core.restore(b.data(), b.size()); }
// What the game keeps itself: the memory card or the cartridge's battery, and the clock in some cartridges
const struct { unsigned what; const char *file; } kept[] = { { RETRO_MEMORY_SAVE_RAM, "card.srm" }, { RETRO_MEMORY_RTC, "clock.rtc" } };
void take_card()
{
    for (const auto &k : kept) {
        const auto card = get(saves + "/" + k.file);
        const size_t n = std::min(card.size(), core.memory_size(k.what));   // (its size may be known only later: the front part is the whole then)
        if (void *m = n ? core.memory(k.what) : nullptr) memcpy(m, card.data(), n);
    }
}
void keep_card()   // when the game wrote to it
{
    static std::vector<char> last[2];
    for (int i = 0; i < 2; i++) {
        const size_t n = core.memory_size(kept[i].what);
        const auto *m = n ? (const char *)core.memory(kept[i].what) : nullptr;
        const std::string file = saves + "/" + kept[i].file;
        if (!m || (last[i].size() == n && !memcmp(last[i].data(), m, n))) continue;
        if (!last[i].empty() || fs::exists(fs::u8path(file))) put(file, m, n);
        last[i].assign(m, m + n);
    }
}
std::string slot_file(int n) { return n == 1 ? "quick.state" : "slot" + std::to_string(n) + ".state"; }
void keep_settings()
{
    const std::string t = std::string(wide ? "wide\n" : "") + (sharp ? "sharp\n" : "smooth\n") + (!computer ? "" : joy_keys ? "joystick keys\n" : "typing keys\n");
    put(dir + "/picture.txt", t.data(), t.size());
    if (!disc()) return;
    const std::string c = std::string(four ? "four\n" : "") + (standard ? "standard\n" : "") + (stick_too ? "" : "stick\n");
    put(saves + "/controllers.txt", c.data(), c.size());
}
void save_slot()
{
    const bool ok = save_state(slot_file(slot));
    const std::string t = ok ? "Saved to slot " + std::to_string(slot) : computer ? "It can be saved once the game runs" : "It could not be saved";
    menu.say(t + "."); say(t);
    if (ok) going_on.clear();
}
void load_slot()
{
    const auto b = get(saves + "/" + slot_file(slot));
    if (!b.empty() && core.restore(b.data(), b.size())) { going_on.clear(); menu.clear(); say("Loaded slot " + std::to_string(slot)); return; }
    const std::string t = b.empty() ? "Nothing is saved in slot " + std::to_string(slot) : computer ? "It can be loaded once the game runs: start the game first" : "It could not be loaded";
    menu.say(t + "."); say(t);
}
void full_screen(SDL_Window *win) { full = !full; SDL_SetWindowFullscreen(win, full ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0); }
void open_menu(SDL_Window *win)
{
    mouse_to(false);
    menu.clear();
    menu.on_close = []() { menu.clear(); };
    if (tape) menu.commands = {   /* (a match: the game goes on behind the menu) */
        { "Leave the match", "The other player is told, and you are back in the library.", [](int) { quit = true; }, nullptr, false, true },
        { "Resume", "Back to the match.", [](int) { menu.clear(); }, nullptr, true },
    };
    else menu.commands = {
        { "Save", computer ? "Saves the game in the slot shown, over what is in it." : "Saves the game in the slot shown, over what is in it. F5 does the same.", [](int) { save_slot(); }, nullptr },
        { "Load", computer ? "Goes back to what is saved in the slot shown." : "Goes back to what is saved in the slot shown. F9 does the same.", [](int) { load_slot(); }, nullptr },
        { "Slot", "The slot that Save and Load use.", [](int d) { slot = (slot + 7 + d) % 8 + 1; }, []() { return "Slot " + std::to_string(slot); } },
        { "Reset", "Starts the game again from the beginning.", [](int) { core.reset(); switched_on(); going_on.clear(); menu.clear(); }, nullptr, false, true },
        { "Quit", "Closes the game and goes back to the library. You can go on from here the next time.", [](int) { quit = true; }, nullptr, false, true },
        { "Resume", "Back to the game.", [](int) { menu.clear(); }, nullptr, true },
    };
    menu.tabs = {
        { "Display", [win]() {
            return std::vector<neoui::Row>{
                neoui::choice("FULL SCREEN", { "OFF", "ON" }, []() { return full ? 1 : 0; }, [win](int) { full_screen(win); }, "F11 does the same."),
                neoui::choice("PICTURE SHAPE", { "ORIGINAL", "WHOLE WINDOW" }, []() { return wide ? 1 : 0; }, [](int v) { wide = v != 0; keep_settings(); }, "Whole window makes everything wider than it was drawn."),
                neoui::choice("LOOK", { "SMOOTH", "SHARP PIXELS" }, []() { return sharp ? 1 : 0; }, [](int v) { sharp = v != 0; keep_settings(); }) };
        } },
        { "Controls", []() {
            std::vector<neoui::Row> r;
            if (computer) return r = {
                neoui::header("KEYBOARD AND MOUSE"),
                neoui::info("KEYS", "They are the computer's keys. F12: this menu. F11: full screen."),
                neoui::choice("ARROW KEYS", { "THE COMPUTER'S KEYS", "ITS JOYSTICK" }, []() { return joy_keys ? 1 : 0; }, [](int v) { joy_keys = v != 0; set_keys(); keep_settings(); },
                              "As its joystick: the arrow keys steer, Right Ctrl is the fire button and Right Shift the second button."),
                neoui::info("MOUSE", "Click the picture: the mouse is the computer's then. F12 gives it back."),
                neoui::header("CONTROLLERS"),
                neoui::info("CONNECTED", std::to_string(ag::pads::open().size())) };
            if (disc() && !tape) r = {
                neoui::choice("PLAYERS", { "1 OR 2", "UP TO 4 (MULTITAP)" }, []() { return four ? 1 : 0; }, [](int v) { four = v != 0; plug_in(); keep_settings(); }, "A multitap is only for games made for one. The others may not find player 2 with it."),
                neoui::choice("CONTROLLER", { "DUALSHOCK", "WITHOUT STICKS" }, []() { return standard ? 1 : 0; }, [](int v) { standard = v != 0; plug_in(); keep_settings(); }, "Without sticks: for an old game that does not know the DualShock."),
                neoui::choice("LEFT STICK", { "THE CROSS TOO", "ONLY A STICK" }, []() { return stick_too ? 0 : 1; }, [](int v) { stick_too = !v; keep_settings(); }, "Only a stick: when a game does something else with the cross.") };
            const bool two = machine->players > 1;
            auto each = [two](const std::string &what, const char *one, const char *other) { return neoui::info(what, two ? std::string(one) + "   |   " + other : one); };
            r.push_back(neoui::header(two ? "KEYS OF PLAYER 1   |   2" : "KEYS"));
            r.push_back(each("DIRECTIONS", "Arrows", "I, K, J, L"));
            for (size_t i = 0; i < machine->buttons.size(); i++)
                if (*machine->buttons[i].name) r.push_back(each(machine->buttons[i].name, SDL_GetScancodeName(rows[0][i]), SDL_GetScancodeName(rows[1][i])));
            r.push_back(each(machine->start, "1 or Enter", "2"));
            if (*machine->select) r.push_back(each(machine->select, "5", "6"));
            r.push_back(neoui::header("CONTROLLERS"));
            for (int p = 0; p < 4; p++) if (ag::pads::plays(p)) r.push_back(neoui::info("PLAYER " + std::to_string(p + 1), ag::pads::pad(p).there ? "CONNECTED" : "A KEYBOARD OF THEIR OWN"));
            if (r.back().label == "CONTROLLERS") r.push_back(neoui::info("CONNECTED", "NONE"));
            return r;
        } },
    };
    menu.open_tabs();
}
void picture()   // for the library
{
    if (frame.empty()) return;
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom(frame.data(), fw, fh, 0, fpitch, sdl_format());
    if (!s) return;
    SDL_SaveBMP(s, (saves + "/picture.bmp").c_str());
    SDL_FreeSurface(s);
}
double shape()   // of the picture: what the engine says, else its points as squares
{
    const auto &g = av.geometry;
    return g.aspect_ratio > 0 ? g.aspect_ratio : g.base_width && g.base_height ? (double)g.base_width / g.base_height : 4.0 / 3.0;
}
void draw(const SDL_Rect &to)
{
    if (!tex) return;
    SDL_Texture *t = tex;
    if (sharp && to.w > fw && to.h > fh) {
        // every point a whole number of times larger, then to its size: so none looks wider than the next one
        const int w = fw * std::min(16, (to.w + fw - 1) / fw), h = fh * std::min(16, (to.h + fh - 1) / fh);
        int bw = 0, bh = 0;
        if (big) SDL_QueryTexture(big, nullptr, nullptr, &bw, &bh);
        if (bw != w || bh != h) { if (big) SDL_DestroyTexture(big); big = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_TARGET, w, h); }
        if (big && !SDL_SetRenderTarget(ren, big)) {
            SDL_SetTextureScaleMode(tex, SDL_ScaleModeNearest);
            SDL_RenderCopy(ren, tex, nullptr, nullptr);
            SDL_SetRenderTarget(ren, nullptr);
            t = big;
        }
    }
    SDL_SetTextureScaleMode(t, sharp && t == tex ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
    SDL_RenderCopy(ren, t, nullptr, &to);
}
bool take_cartridge(const std::string &file)
{
    ag::machines::Cartridge c;
    if (!ag::machines::cartridge(file, c) || !ag::machines::read(file, c.entry, rom, rom_ending)) return false;
    const std::string mine = machine->endings;       // " md gen smd ": engines tell their machines apart by it, and .bin says nothing
    if (mine.find(" " + rom_ending + " ") == mine.npos) rom_ending = mine.substr(1, mine.find(' ', 1) - 1);
    // (a file that leaves out the empty end of its chip: Gearsystem takes whole ones only)
    if (!strcmp(machine->file, "gearsystem_libretro.dll") && rom.size() % 512) rom.resize((rom.size() + 0x3fff) & ~(size_t)0x3fff, 0xff);
    rom_name = c.stem.size() <= 64 ? c.stem : "game";
    rom_path = saves + "/" + rom_name + "." + rom_ending;   // (a name only: what an engine puts beside its game goes there, not to the player's files)
    static const std::string outer = file, inner = c.entry.empty() ? fs::u8path(file).filename().u8string() : c.entry;
    rom_info.archive_path = outer.c_str(); rom_info.archive_file = inner.c_str(); rom_info.file_in_archive = true;
    rom_info.dir = saves.c_str(); rom_info.name = rom_name.c_str(); rom_info.ext = rom_ending.c_str(); rom_info.meta = "";
    rom_info.data = rom.data(); rom_info.size = rom.size(); rom_info.persistent_data = true;
    upright = (!strcmp(machine->id, "ws") || !strcmp(machine->id, "wsc")) && rom.size() > 16 && rom[rom.size() - 4] & 1;
    return true;
}
// Tests: the game without a window and as fast as it goes. What it prints is what scripts/test_cores.sh reads.
uint64_t hash(const std::vector<uint8_t> &b, uint64_t h = 14695981039346656037ull) { for (const uint8_t c : b) h = (h ^ c) * 1099511628211ull; return h; }
void check(int frames, const char *picture_file, bool go_on)
{
    const double tick = 1.0 / (double)SDL_GetPerformanceFrequency();
    // (the first two pictures do not count: a state may be from the middle of drawing one. On the Vectrex five: its picture
    // is lines that glow on for a while, and those lines are not in a state: they are all there again two pictures later)
    const int settle = !strcmp(machine->id, "vectrex") ? 5 : 2;
    // (each: every picture by itself, in short: to see whether two runs show the same pictures, one of them a little later)
    auto play = [settle](int n, std::string *each = nullptr) {
        uint64_t h = 0;
        for (int i = 0; i < n; i++) {
            computer_frame(); read_hands(); core.run(); ++count;
            if (i >= settle) h = hash(frame, h + 1);
            char one[8];
            snprintf(one, sizeof one, "%s%04x", i ? "," : "", (unsigned)(hash(frame) & 0xffff));
            if (each) *each += one;
        }
        return h;
    };
    std::set<uint64_t> pictures;
    double slowest = 0, all = 0;
    // (a computer's engine may start its machine on a thread of its own, by the clock: here the pictures come as fast as
    // they go, so the first ones wait for it. Else a key of the test comes before there is anything to take it.)
    heard.on = true;
    for (int i = 0; computer && i < 30; i++) { play(1); SDL_Delay(10); }
    if (go_on) {
        play(2);
        bool there = load_state("auto.state");
        // (a computer's engine may take it only once the game runs: with one program in the game's file it starts that itself)
        if (computer && !there) going_on = get(saves + "/auto.state");
        for (int i = 0; !there && !going_on.empty() && i < 900; i++) { play(1); there = core.restore(going_on.data(), going_on.size()); }
        going_on.clear();
        std::string each;
        const uint64_t next = play(30, &each);
        printf("continue: %s, next %016llx %s\n", there ? "yes" : "no", (unsigned long long)next, each.c_str());
    }
    for (int i = 0; i < frames && !quit; i++) {
        computer_frame();
        read_hands();
        const Uint64 a = SDL_GetPerformanceCounter();
        core.run();
        const double t = (double)(SDL_GetPerformanceCounter() - a) * tick;
        ++count;
        all += t;
        if (i > 30) slowest = std::max(slowest, t);
        pictures.insert(hash(frame));
    }
    heard.on = false;
    const double seconds = count / av.timing.fps;
    printf("picture: %d x %d, shape %.3f, %.3f a second, %d different ones\n", fw, fh, shape(), av.timing.fps, (int)pictures.size());
    printf("speed: %.1f times, slowest frame %.1f ms\n", all > 0 ? frames / av.timing.fps / all : 0, slowest * 1000);
    printf("sound: %.0f Hz, %.1f%% of it came, loudest %d\n", av.timing.sample_rate, 100.0 * (double)heard.n / (seconds * av.timing.sample_rate), heard.loudest);
    // A computer's engine may work ahead on a thread of its own (DOSBox Pure): a state is from between two pictures only
    // when that thread is at rest, as it is when a player saves. Here the pictures come as fast as they go: so wait.
    auto rest = []() { if (computer) SDL_Delay(25); };
    std::vector<uint8_t> now(core.save_size()), one, two;
    const int at = count;
    rest();
    bool back = !now.empty() && core.save(now.data(), now.size());
    std::vector<uint64_t> seen[2];          // the 90 pictures after the state, and after going back to it
    const bool look = getenv("AG_CORE_TEST_LOG") != nullptr;   // (then the last picture of both ways is kept, to look at)
    auto later = [&](std::vector<uint8_t> &s, std::vector<uint64_t> &pictures) {
        for (int i = 0; i < 90; i++) { computer_frame(); read_hands(); core.run(); ++count; pictures.push_back(hash(frame)); }
        if (SDL_Surface *p = !look || frame.empty() ? nullptr : SDL_CreateRGBSurfaceWithFormatFrom(frame.data(), fw, fh, 0, fpitch, sdl_format())) {
            SDL_SaveBMP(p, (std::string(picture_file) + (&pictures == &seen[0] ? ".on.bmp" : ".back.bmp")).c_str());
            SDL_FreeSurface(p);
        }
        rest();
        s.resize(core.save_size());
        return core.save(s.data(), s.size());
    };
    back = back && later(one, seen[0]) && core.restore(now.data(), now.size());
    count = at;
    back = back && later(two, seen[1]);
    int other = 0, first_other = 0;         // (the first ones do not count: play)
    for (size_t i = (size_t)settle; back && i < seen[0].size(); i++) if (seen[0][i] != seen[1][i]) { if (!other++) first_other = (int)i + 1; }
    std::string how = back && one != two ? " (its pictures; not every byte)" : "";
    if (other) {
        back = false;
        how = " (" + std::to_string(other) + " of 90 pictures are others, the first is picture " + std::to_string(first_other) + ")";
        // the same pictures, only earlier or later? (then the game is where it was, and what is off is when a picture is shown)
        bool found = false;
        for (int k = 1; k <= 8 && !found; k++) for (int way = 0; way < 2 && !found; way++) {
            bool same = true;
            for (size_t i = (size_t)settle; same && i + k < seen[0].size(); i++) same = seen[way][i] == seen[1 - way][i + k];
            if (!same) continue;
            found = true;
            how.pop_back();
            how += "; they are the same ones, " + std::to_string(k) + (way ? " earlier)" : " later)");
        }
    }
    printf("state: %d bytes, goes back: %s%s\n", (int)now.size(), back ? "yes" : "NO", how.c_str());
    if (look && other) for (int w = 0; w < 2; w++) { printf(w ? "back:" : "on:  "); for (size_t i = 0; i < 24 && i < seen[w].size(); i++) printf(" %04x", (unsigned)(seen[w][i] & 0xffff)); printf("\n"); }
    if (back) {   /* for online play: when a key comes late, how many pictures can be done again before the next one is due? */
        const Uint64 a = SDL_GetPerformanceCounter();
        for (int i = 0; i < 20; i++) core.save(now.data(), now.size());
        const Uint64 b = SDL_GetPerformanceCounter();
        for (int i = 0; i < 20; i++) core.restore(now.data(), now.size());
        const double keep = (double)(b - a) * tick / 20, bring = (double)(SDL_GetPerformanceCounter() - b) * tick / 20, one_run = all / std::max(frames, 1);
        printf("again: %d pictures in the time of one, saved in %.2f ms, back in %.2f ms\n", std::max(0, (int)((1 / av.timing.fps - bring) / (one_run + keep)) - 1), keep * 1000, bring * 1000);
    }
    printf("card: %d bytes, clock: %d bytes\n", (int)core.memory_size(RETRO_MEMORY_SAVE_RAM), (int)core.memory_size(RETRO_MEMORY_RTC));
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS m{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m)) printf("memory: %d MB at most\n", (int)(m.PeakWorkingSetSize >> 20));
#endif
    if (SDL_Surface *s = frame.empty() ? nullptr : SDL_CreateRGBSurfaceWithFormatFrom(frame.data(), fw, fh, 0, fpitch, sdl_format())) { SDL_SaveBMP(s, picture_file); SDL_FreeSurface(s); }
    picture();
    rest();
    if (save_state("auto.state")) {
        std::string each;
        const uint64_t next = play(30, &each);
        printf("kept: next %016llx %s\n", (unsigned long long)next, each.c_str());
    }
}
#ifdef _WIN32
LONG WINAPI stopped(EXCEPTION_POINTERS *e)   // an engine that breaks off: where, for the log
{
    HMODULE m{};
    char file[MAX_PATH] = "";
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)e->ExceptionRecord->ExceptionAddress, &m);
    if (m) GetModuleFileNameA(m, file, sizeof file - 1);
    const char *n = strrchr(file, '\\');
    printf("The engine stopped by itself: error %08lx in %s at %llx, after %d pictures\n", (unsigned long)e->ExceptionRecord->ExceptionCode, n ? n + 1 : file,
           (unsigned long long)((char *)e->ExceptionRecord->ExceptionAddress - (char *)m), count);
    fflush(stdout);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif
bool open_core(const char *file)
{
#ifdef _WIN32
    SetUnhandledExceptionFilter(stopped);
#endif
    void *dll = SDL_LoadObject(file);
    if (!dll) { printf("%s\n", SDL_GetError()); return false; }
    bool all = true;
    auto sym = [&](auto &to, const char *n) { to = (std::decay_t<decltype(to)>)SDL_LoadFunction(dll, n); all &= to != nullptr; };
    unsigned (*version)();
    sym(version, "retro_api_version");
    sym(core.init, "retro_init"); sym(core.deinit, "retro_deinit"); sym(core.run, "retro_run"); sym(core.reset, "retro_reset"); sym(core.unload, "retro_unload_game");
    sym(core.info, "retro_get_system_info"); sym(core.av, "retro_get_system_av_info"); sym(core.port, "retro_set_controller_port_device");
    sym(core.environment, "retro_set_environment"); sym(core.video, "retro_set_video_refresh"); sym(core.audio, "retro_set_audio_sample"); sym(core.audio_batch, "retro_set_audio_sample_batch");
    sym(core.poll, "retro_set_input_poll"); sym(core.state, "retro_set_input_state"); sym(core.load, "retro_load_game");
    sym(core.save, "retro_serialize"); sym(core.restore, "retro_unserialize"); sym(core.save_size, "retro_serialize_size"); sym(core.memory_size, "retro_get_memory_size"); sym(core.memory, "retro_get_memory_data");
    return all && version() == RETRO_API_VERSION;
}
}

namespace {
int run(int argc, char **argv);
}
int ag_core_main(int argc, char **argv) { return run(argc, argv); }
void ag_core_match(ag::online::Tape &t, int me, const std::vector<std::string> &words, bool &was_on, std::string &why)
{
    tape = &t;
    made = true;
    four = ngl_net_players() > 2;   // (the adapter for more than two, the same on every side)
    seat = me;
    std::vector<char *> av;
    std::vector<std::string> w = words;
    for (auto &x : w) av.push_back(x.data());
    const int code = w.empty() ? 3 : run((int)av.size(), av.data());
    was_on = t.given > 0;
    if (code) why = "The game did not start.";
    else if (!ended.empty()) why = ended;
    tape = nullptr;
}

namespace {
uint32_t memory_sum()   // of the console's main memory; and of the picture, as not every engine shows its memory
{
    const auto *m = (const uint32_t *)core.memory(RETRO_MEMORY_SYSTEM_RAM);
    uint32_t h = 5381;
    for (size_t i = 0, n = m ? core.memory_size(RETRO_MEMORY_SYSTEM_RAM) / 4 : 0; i < n; i++) h = h * 33 + m[i];
    if (!disc()) for (const uint8_t c : frame) h = h * 33 + c;
    return h;
}
uint16_t as_pad(uint16_t c)   // a cabinet's controls (ag::online::Hands) on a console's pad
{
    using namespace ag::pads;
    static const Button to[14] = { UP, DOWN, LEFT, RIGHT, SOUTH, EAST, WEST, NORTH, L1, R1, L2, R2, START, SELECT };
    uint16_t v = 0;
    for (int i = 0; i < 14; i++) if (c >> i & 1) v |= (uint16_t)(1u << to[i]);
    return v;
}
// one frame of a match: this side's controls go on their way, and the frame's own are waited for, a few milliseconds here
uint64_t match_last;                        // test: the last frame
Uint32 given_at;
double late;                                // so many seconds after they were asked for they came
bool match_frame()
{
    const Uint64 began = SDL_GetPerformanceCounter();
    late = 0;
    static const char *const seed = getenv("AG_ONLINE_AUTO"), *const last = getenv("AG_LINK_LAST");
    static ag::online::Hands hands(seed ? (uint32_t)atoi(seed) : 1);
    if (last) match_last = (uint64_t)atoll(last);
    if (tape->asked == tape->given) tape->hand(seed ? as_pad(hands.at(seat, tape->asked)) : menu.empty() ? (uint16_t)held[0].held : 0);
    for (; late < 0.012; late = (double)(SDL_GetPerformanceCounter() - began) / (double)SDL_GetPerformanceFrequency()) {
        if (!tape->pump(ended)) { quit = true; return false; }
        if (tape->next(both)) { given_at = SDL_GetTicks(); return true; }
        SDL_Delay(1);
    }
    return false;
}
// The Atari 2600 has whatever is in its memory when it is switched on, and many of its games take their chance from that.
// So both sides of a match go on from the memory of one of them (out, in: the same with a file, for a try)
bool by_chance() { return !strcmp(machine->id, "a2600"); }
bool same_start(const std::string &out, const std::string &in)
{
    std::vector<uint8_t> b(core.save_size());
    if (tape ? !seat : !out.empty()) {
        if (b.empty() || !core.save(b.data(), b.size())) return false;
        if (tape) tape->give(b);
        else if (!put(out, b.data(), b.size())) return false;
    } else if (tape) { if (!tape->take(b, ended)) return false; }
    else {
        for (int i = 0; i < 1000 && !fs::exists(fs::u8path(in)); i++) SDL_Delay(10);
        const auto t = get(in);
        b.assign(t.begin(), t.end());
    }
    return !b.empty() && core.restore(b.data(), b.size());   // (both: so nothing is left of what was there before)
}
// `--sums frames`: no window and no sound, as fast as it goes, with made-up controls; what the memory was now and then
int sums(int frames)
{
    ag::online::Hands one(5), two(9);
    for (int n = 0; n < frames && !quit; n++) {
        both[0] = as_pad(one.at(0, (uint64_t)n)); both[1] = as_pad(two.at(1, (uint64_t)n));
        core.run();
        if (n % 300 == 299) printf("sum: %d %08x\n", n + 1, memory_sum());
    }
    fflush(stdout);
    return quit;
}
int run(int argc, char **argv)
{
    if (argc > 3 && !strcmp(argv[2], "what")) {   // --ag-core what file file: what each one is, for tests
        for (int i = 3; i < argc; i++) {
            ag::engines::Match m;
            // (a cartridge, or a disc of a machine of the table: where a program of its own plays it, that is named, not a library)
            const bool is = ag::engines::console(argv[i], m, true) || (ag::engines::disc(argv[i], m) && ag::machines::find(m.engine));
            const char *by = !is ? "-" : *ag::machines::find(m.engine)->file ? ag::machines::find(m.engine)->file : ag::machines::find(m.engine)->engine;
            printf("%s\t%s\t%s\t%s\t%s\n", is ? m.engine.c_str() : "-", by, is ? m.set.c_str() : "-", is ? m.title.c_str() : "-", argv[i]);
        }
        return 0;
    }
    if (argc > 3 && !strcmp(argv[2], "disc")) {   // --ag-core disc file file: what each disc image is (also one in a ZIP), for tests
        for (int i = 3; i < argc; i++) {
            const std::string file = argv[i];
            const bool zip = file.size() > 4 && !strcasecmp(file.c_str() + file.size() - 4, ".zip");
            const ag::discs::Packed in = zip ? ag::discs::in_zip(file) : ag::discs::Packed();
            const ag::discs::Disc d = zip ? in.disc : ag::discs::read(file);
            const std::string is = !d.machine.empty() ? d.machine : !d.other.empty() ? d.other : "-", words = ag::discs::called(d);
            const std::string how = zip ? (in.image.empty() ? "no disc in it" : in.image + ", " + std::to_string(in.files.size()) + " file(s), " + std::to_string((unsigned long long)in.bytes) + " bytes") : ag::discs::part(file) ? "a track" : "whole";
            printf("%s\t%s\t%s\t%s\n", is.c_str(), words.empty() ? "-" : words.c_str(), how.c_str(), argv[i]);
        }
        return 0;
    }
    if (argc == 4 && !strcmp(argv[2], "click")) {   // --ag-core click file.wav: the launcher's own sound, for tests
        const std::vector<float> wave = ag::sfx::made();
        std::vector<int16_t> pcm;
        float peak = 0;
        for (float x : wave) { peak = std::max(peak, std::fabs(x)); pcm.push_back((int16_t)std::lround(std::clamp(x, -1.f, 1.f) * 32767)); }
        const uint32_t bytes = (uint32_t)(pcm.size() * 2), head[] = { 0x46464952, 36 + bytes, 0x45564157, 0x20746d66, 16, 0x00010001, 48000, 96000, 0x00100002, 0x61746164, bytes };
        std::ofstream o(fs::u8path(argv[3]), std::ios::binary);
        o.write((const char *)head, sizeof head);
        o.write((const char *)pcm.data(), bytes);
        printf("click: %d ms, %.1f dB at most, %s\n", (int)(wave.size() / 48), 20 * std::log10(peak), o ? "written" : "NOT WRITTEN");
        return o ? 0 : 1;
    }
    if (argc == 3 && !strcmp(argv[2], "engines")) {   // --ag-core engines: does each one of the table load from this package?
        int missing = 0;
        std::set<std::string> seen;
        for (const auto &m : ag::machines::all) {
            if (!*m.file || !seen.insert(m.file).second) continue;   // (no library: a program of its own, ag_engines.h)
            retro_system_info info{};
            const bool is = open_core((ag::paths::package() + "/cores/" + m.file).c_str());
            if (is) core.info(&info);
            missing += !is;
            printf("%s %s %s %s\n", is ? "OK" : "NO", m.file, is ? info.library_name : "does not load", is ? info.library_version : "");
        }
        return missing ? 1 : 0;
    }
    if (argc < 6) { printf("--ag-core core game folder name\n"); return 2; }
    machine = ag::machines::find("ps1");
    const std::string game = argv[3];
    dir = argv[4]; name = argv[5]; saves = dir + "/" + name;
    const char *title = getenv("AG_GAME_TITLE");
    heading = title && *title ? title : name;
    bool go_on = false;
    int test_frames = 0, tried = 0;
    const char *test_picture = nullptr;     // --check 600 last.bmp: the test without a window
    std::string start_out, start_in;
    for (int i = 6; i < argc; i++) {
        full |= !strcmp(argv[i], "--fullscreen"); go_on |= !strcmp(argv[i], "--continue");
        if (!strcmp(argv[i], "--frames") && i + 1 < argc) test_frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--machine") && i + 1 < argc) machine = ag::machines::find(argv[++i]);
        else if (!strcmp(argv[i], "--system") && i + 1 < argc) systems = argv[++i];
        else if (!strcmp(argv[i], "--check") && i + 2 < argc) { test_frames = atoi(argv[++i]); test_picture = argv[++i]; }
        else if (!strcmp(argv[i], "--sums") && i + 1 < argc) tried = std::max(1, atoi(argv[++i]));
        else if (!strcmp(argv[i], "--start-out") && i + 1 < argc) start_out = argv[++i];
        else if (!strcmp(argv[i], "--start-in") && i + 1 < argc) start_in = argv[++i];
    }
    if (!machine) { printf("No such machine.\n"); return 2; }
    computer = machine->computer != 0;
    joy_keys = machine->computer == 2;
    read_script();
    if (test_picture && script.empty()) script.push_back({ -1, -1, SDL_SCANCODE_UNKNOWN });   // (no hands there)
    set_keys();
    std::error_code x;
    made |= tried > 0;
    if (made) {   // the same console on both sides: no BIOS file, no memory cards of the player's, nothing on threads of their own, nothing by chance
        saves = dir + (tried ? "/check" + std::to_string(plat_pid()) : "/match");
        systems.clear();
        fs::remove_all(fs::u8path(saves), x);
        go_on = false;
        for (const char *off : { "pcsx_rearmed_gpu_thread_rendering", "pcsx_rearmed_spu_thread", "pcsx_rearmed_drc_thread", "pcsx_rearmed_frameskip_type" }) settings[off] = "disabled";
        settings["pcsx_rearmed_bios"] = "HLE";
        settings["pcsx_rearmed_cd_readahead"] = "0";
        settings["bsnes_entropy"] = "None";
    } else if (disc()) {
        const auto t = get(saves + "/controllers.txt");
        const std::string c(t.begin(), t.end());
        four = c.find("four") != c.npos; standard = c.find("standard") != c.npos; stick_too = c.find("stick\n") == c.npos;
        settings["pcsx_rearmed_vibration"] = "enabled";
    }
    fs::create_directories(fs::u8path(saves), x);
    if (*machine->endings && !take_cartridge(game)) { printf("The game cannot be read from this file.\n"); return 4; }
    if (!open_core(argv[2])) { printf("The engine does not load.\n"); return 3; }
    core.environment(environment);
    core.init();                            // (before the rest: Mesen is there only then)
    core.video(video); core.audio(audio); core.audio_batch(audio_batch); core.poll(poll); core.state(state);
    retro_system_info info{};
    core.info(&info);
    retro_game_info g{};
    g.path = game.c_str();
    if (!rom.empty()) {
        bool path = info.need_fullpath;
        for (const auto &w : by_path) if (w.first.find("|" + rom_ending + "|") != w.first.npos) { path = w.second; break; }
        g.path = rom_path.c_str();
        if (path) {                         // it opens files only: it gets one of its own, which is taken away at the end
            rom_copy = rom_path;
            if (!put(rom_copy, rom.data(), rom.size())) { printf("The game could not be written to %s\n", saves.c_str()); return 4; }
            rom_info.full_path = rom_copy.c_str(); rom_info.data = nullptr; rom_info.file_in_archive = rom_info.persistent_data = false;
        } else { g.data = rom.data(); g.size = rom.size(); }
    } else if (!info.need_fullpath) { printf("The engine wants the game in another way.\n"); return 3; }
    const bool loaded = core.load(&g);
    if (!rom_copy.empty()) fs::remove(fs::u8path(rom_copy), x);
    if (!loaded) { printf("The game does not load.\n"); return 4; }
    switched_on();
    core.av(&av);
    plug_in();
    if (by_chance() && (tape || !start_out.empty() || !start_in.empty()) && !same_start(start_out, start_in)) {
        if (ended.empty()) ended = "The game did not start the same on both sides.";
        printf("%s\n", ended.c_str());
        core.unload(); core.deinit();
        fs::remove_all(fs::u8path(saves), x);
        return tape ? 0 : 5;
    }
    if (tried) {
        const int code = sums(tried);
        core.unload(); core.deinit();
        fs::remove_all(fs::u8path(saves), x);
        return code;
    }
    if (!made) {
        take_card();
        if (!rom.empty()) keep_card();      // (from here on every change counts)
    }
    if (test_picture) { check(test_frames, test_picture, go_on); keep_card(); core.unload(); core.deinit(); fflush(stdout); return 0; }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER)) { printf("%s\n", SDL_GetError()); return 5; }
    { const auto t = get(dir + "/picture.txt"); const std::string l(t.begin(), t.end()); wide = l.find("wide") != l.npos; sharp = l.find("sharp") != l.npos || (!rom.empty() && l.find("smooth") == l.npos);
      if (l.find("joystick keys") != l.npos) joy_keys = true; else if (l.find("typing keys") != l.npos) joy_keys = false; }
    set_keys();
    SDL_Rect usable = { 0, 0, 1280, 960 };
    SDL_GetDisplayUsableBounds(0, &usable);
    const double looks = rom.empty() ? 4.0 / 3.0 : upright ? 1 / shape() : shape();
    const int wh = std::min({ 960, usable.h * 85 / 100, (int)(usable.w * 0.95 / looks) });
    SDL_Window *win = SDL_CreateWindow(("Arcade Games - " + heading).c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, (int)(wh * looks), wh,
                                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (full ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED) : nullptr;
    if (win && !ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) { printf("%s\n", SDL_GetError()); return 5; }
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    neoui::load_font(plat_exe_dir());
    arcade::load_fonts();
    arcade::set_theme(false);
    arcade::title_bar(win);
    ImGui_ImplSDL2_InitForSDLRenderer(win, ren);
    ImGui_ImplSDLRenderer2_Init(ren);
    open_sound();
    if (!tape) ag::pads::start();
    menu.pad_used = neoui::began_by_pad();
    if (!tape && !strcmp(machine->id, "snes")) plug_in();   // (now it is known who has a keyboard of their own)
    if (tape) say("The match is on. You are player " + std::to_string(seat + 1));
    else if (computer) say("F12 opens the menu. Click the picture to use the mouse.", 6000);

    const char *test_menu = getenv("AG_CORE_TEST_MENU");   // test: "frame:keys:file.bmp" opens the menu, presses its keys (1-8) and keeps a picture; "-" as keys: without the menu; "@ms:-:file.bmp": what is there at that time
    auto both = [](SDL_GameController *c) { return c && SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_START) && SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_BACK); };
    bool together = false;                    // Start and Select, or the Guide button, are still held
    int slow = 0, no_sound = 0, uneven = 0;   // tests: how often it came too late
    double shown = 0;
    bool started = !go_on;
    given_at = SDL_GetTicks();
    const double tick = 1.0 / (double)SDL_GetPerformanceFrequency();
    const double begun = (double)SDL_GetPerformanceCounter() * tick;
    double next = begun;
    while (!quit) {
        SDL_Event e;
        bool came = false;                 // a controller came or went
        bool ask = false;                  // the menu's buttons of a controller were pressed
        while (SDL_PollEvent(&e)) {
            ImGui_ImplSDL2_ProcessEvent(&e);
            came |= ag::pads::event(e);
            neoui::in_use(e, menu.pad_used, menu.used_pad);
            if (e.type == SDL_QUIT || (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_CLOSE)) quit = true;   // (in a match there is a hidden window too)
            else if (e.type == SDL_RENDER_DEVICE_RESET) { ImGui_ImplSDLRenderer2_DestroyDeviceObjects(); tex = big = nullptr; picture_new = true; }
            else if (e.type == SDL_CONTROLLERBUTTONDOWN) {
                const int b = e.cbutton.button;
                auto *c = SDL_GameControllerFromInstanceID(e.cbutton.which);
                ask |= b == SDL_CONTROLLER_BUTTON_GUIDE || both(c);
            } else if (e.type == SDL_KEYDOWN) {
                const auto k = e.key.keysym.scancode;
                const bool once = !e.key.repeat;
                // (a computer's games use F1, F5, F9, Esc and P themselves)
                if (computer ? k == SDL_SCANCODE_F12 : k == SDL_SCANCODE_F1 || (k == SDL_SCANCODE_ESCAPE && menu.empty())) { if (once) { if (menu.empty()) open_menu(win); else menu.clear(); } }
                else if (k == SDL_SCANCODE_F5 && !computer) { if (once && !tape) save_slot(); }
                else if (k == SDL_SCANCODE_F9 && !computer) { if (once && !tape) load_slot(); }
                else if (k == SDL_SCANCODE_F11 || (k == SDL_SCANCODE_RETURN && (e.key.keysym.mod & KMOD_ALT) && !computer)) { if (once) full_screen(win); }
                else if (!menu.empty()) menu.key_event(&e);
                else if (k == SDL_SCANCODE_P && once && !computer && !tape) paused = !paused;
            } else if (computer && e.type == SDL_MOUSEBUTTONDOWN && menu.empty()) mouse_to(true);
            else if (computer && e.type == SDL_MOUSEWHEEL) mouse.wheel += e.wheel.y;
            else if (computer && e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) mouse_to(false);
        }
        if (ask && !together) {            // (both may come in the same moment: once, until one is let go)
            if (menu.empty()) open_menu(win); else menu.clear();
            menu.ignore_held();
        }
        together = false;
        for (auto *c : ag::pads::open()) together |= both(c) || (c && SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_GUIDE));
        computer_frame();
        read_hands();
        if (came && !strcmp(machine->id, "snes")) plug_in();   // (a third player came or went)
        if (!menu.empty()) menu.poll(ag::pads::open());
        const bool go = tape ? match_frame() : menu.empty() && !paused;
        if (tape && quit) break;
        const double step = go || tape ? picture_time() : 1.0 / 60;
        shake_on(go);
        if (go) {
            if (sound && count > 60 && !SDL_GetQueuedAudioSize(sound)) { no_sound++; if (tape) quiet(); }   // (a match's never catches up by itself)
            if (tape && sound) fit = 1 + std::clamp((SDL_GetQueuedAudioSize(sound) / (4.0 * sound_rate) - SOUND_AHEAD) / 10, -0.005, 0.005);
            core.run();
            if (tape && tape->given % 300 == 0) tape->sum(tape->given, memory_sum());
            if (match_last && tape && tape->given >= match_last) quit = true;
            ++count;
            open_sound();
            if (!started && count == 2) {
                started = true;
                if (load_state("auto.state")) say("Continued where you left off");
                else if (computer) going_on = get(saves + "/auto.state");
            } else if (!going_on.empty() && count % 6 == 0) {
                if (core.restore(going_on.data(), going_on.size())) { going_on.clear(); say("Continued where you left off"); }
                else if (count == 240) say("Start the game: it goes on where you left off.", 8000);
            }
            if (count % 300 == 0 && !tape) keep_card();
        } else if (sound && !tape) SDL_ClearQueuedAudio(sound);
        if (test_frames && count >= test_frames) quit = true;
        bool shoot = false;
        const bool by_time = test_menu && *test_menu == '@';
        if (test_menu && (by_time ? SDL_GetTicks() >= (Uint32)atoi(test_menu + 1) : count == atoi(test_menu))) {
            const char *k = strchr(test_menu, ':');
            shoot = k && k[1] == '-';
            if (!shoot) open_menu(win);
            for (k = k && !shoot ? k + 1 : ""; *k && *k != ':'; k++) menu.input(*k - '0');
        }

        int W = 0, H = 0;
        SDL_GetRendererOutputSize(ren, &W, &H);
        if (picture_new) {
            int tw = 0, th = 0;
            Uint32 tf = 0;
            if (tex) SDL_QueryTexture(tex, &tf, nullptr, &tw, &th);
            if (!tex || tw != fw || th != fh || tf != sdl_format()) { if (tex) SDL_DestroyTexture(tex); tex = SDL_CreateTexture(ren, sdl_format(), SDL_TEXTUREACCESS_STREAMING, fw, fh); }
            if (tex) SDL_UpdateTexture(tex, nullptr, frame.data(), fpitch);
            picture_new = false;
        }
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        SDL_Rect to = { 0, 0, W, H };
        if (wide) {}
        else if ((double)W / H > shape()) { to.w = (int)std::lround(H * shape()); to.x = (W - to.w) / 2; } else { to.h = (int)std::lround(W / shape()); to.y = (H - to.h) / 2; }
        draw(to);
        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        const ImVec2 size = ImGui::GetIO().DisplaySize;
        const float s = std::max(0.75f, arcade::scale(size, 1));
        if (!menu.empty()) {
            neoui::Style st;
            st.heading = heading;
            st.text_size = 1;
            st.help = "Enter: select     Backspace: back";
            if (menu.pad_used && !ag::pads::open().empty()) st.pad = [](int button) { return controls::pad_key(ag::pads::open(), menu.used_pad, button); };
            menu.draw_game(dl, ImVec2(0, 0), size, st);
        }
        const std::string note = tape && tape->asked > tape->given && SDL_GetTicks() - given_at > 700 ? "Waiting for the other player" : paused ? "Paused. P goes on." : SDL_GetTicks() < said_until ? said : "";
        if (!note.empty() && menu.empty()) arcade::note(dl, ImVec2(0, 0), size, s, note);
        ImGui::Render();
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), ren);
        if (test_menu && (shoot || (!by_time && !menu.empty()))) {
            SDL_Surface *shot = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_ARGB8888);
            const std::string all = test_menu, file = all.substr(all.find(':', all.find(':') + 1) + 1);
            if (shot && !SDL_RenderReadPixels(ren, nullptr, SDL_PIXELFORMAT_ARGB8888, shot->pixels, shot->pitch)) SDL_SaveBMP(shot, file.c_str());
            quit = true;
        }
        SDL_RenderPresent(ren);

        // the core's own speed, by the clock (the screen may be faster or slower). In a match a picture that had to wait for
        // the other side moves all that follow: else the side that is early would wait a little in every picture
        next += step + (tape ? late : 0);
        const double after = (double)SDL_GetPerformanceCounter() * tick;
        if (go) { uneven += count > 120 && after - shown > step * 1.5; shown = after; }
        if (tape && !go) next = after;   // (it waited for the other side)
        else if (next > after) { if (next - after > 0.002) SDL_Delay((Uint32)((next - after) * 1000 - 1)); while ((double)SDL_GetPerformanceCounter() * tick < next) {} }
        else if (after - next > 0.25) { next = after; slow++; }
    }
    if (test_frames) printf("%d frames, %d x %d, %.2f a second (%.2f by the clock), behind %d times, %d pictures late, sound ran out %d times\n", count, fw, fh, av.timing.fps, count / ((double)SDL_GetPerformanceCounter() * tick - begun), slow, uneven, no_sound);
    shake_on(false);
    if (!tape) {
        if (!computer) { picture(); save_state("auto.state"); }
        else if (save_state("auto.state")) picture();
        // (no program runs on the computer: nothing to go on with from this time. A saved game that was not taken yet stays.)
        else if (going_on.empty()) remove((saves + "/auto.state").c_str());
        keep_card();
    }
    core.unload();
    core.deinit();
    if (tape) { fs::remove_all(fs::u8path(saves), x); fprintf(stderr, "online: %d pictures came late, the sound ran out %d times\n", uneven, no_sound); }
    if (sound) SDL_CloseAudioDevice(sound);
    if (!tape) SDL_Quit();   // (a match's end is ag_online.cpp's)
    else { ImGui_ImplSDLRenderer2_Shutdown(); ImGui_ImplSDL2_Shutdown(); ImGui::DestroyContext(); SDL_DestroyRenderer(ren); SDL_DestroyWindow(win); }
    fflush(stdout);
    return 0;
}
}
