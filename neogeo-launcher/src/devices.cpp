/* The controllers and keyboards at this PC (see devices.h) */
#include "devices.h"
#include "ag_pads.h"
#include "ag_keyboards.h"
#include "ag_paths.h"
#include "input.h"

#include <algorithm>
#ifdef _WIN32
#include <mmsystem.h>
#endif

namespace {

struct Seat {
    SDL_GameController *pad = nullptr;
    SDL_JoystickID id = -1;
    std::string key;                               /* to know it again when it is back */
    bool letters = false;                          /* ngl_devices_letters */
};
std::vector<Seat> seats;
std::vector<SDL_GameController *> open_list;
ngl::PlayerDevices chosen;
ag::keyboards::Owners owners;
bool told_apart = false;
ngl_pads lent = NGL_PADS_OURS;
struct Away { unsigned maker, kind, both; };       /* a controller only the game may hold now, and its Start and Select */
std::vector<Away> away;

/* how SDL reads a controller is in its GUID: 0 is DirectInput, which gives it to one program only */
bool shared(SDL_JoystickGUID guid) { return guid.data[14] != 0; }

std::string guid_text(SDL_JoystickGUID guid)
{
    char text[33];
    SDL_JoystickGetGUIDString(guid, text, sizeof text);
    return text;
}

/* An arcade stick or pad SDL does not know: the usual order of the buttons, as in cps2recomp (recomp-common/gamepads.h),
   so that a stick is the same in every game */
std::string generic_mapping(int device)
{
    SDL_Joystick *j = SDL_JoystickOpen(device);
    if (!j) return "";
    const int buttons = SDL_JoystickNumButtons(j), axes = SDL_JoystickNumAxes(j), hats = SDL_JoystickNumHats(j);
    std::string name = SDL_JoystickName(j) ? SDL_JoystickName(j) : "";
    SDL_JoystickClose(j);
    if (buttons < 4 || (hats < 1 && axes < 2)) return "";
    std::replace(name.begin(), name.end(), ',', ' ');
    std::string m = guid_text(SDL_JoystickGetDeviceGUID(device)) + "," + (name.empty() ? "Joystick" : name);
    static const char *const names[] = { "x", "a", "b", "y", "leftshoulder", "rightshoulder", "lefttrigger", "righttrigger",
                                         "back", "start", "leftstick", "rightstick", "guide" };
    for (int b = 0; b < buttons && b < 13; b++) m += std::string(",") + names[b] + ":b" + std::to_string(b);
    if (hats > 0) m += ",dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8";
    if (axes >= 2) m += ",leftx:a0,lefty:a1";
    return m + ",";
}

void refresh_list()
{
    open_list.clear();
    for (auto &s : seats) if (s.pad) open_list.push_back(s.pad);
}

bool nintendo_letters(SDL_GameController *c)
{
    switch (SDL_GameControllerGetType(c)) {
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return true;
    default: break;
    }
    std::string name = SDL_GameControllerName(c) ? SDL_GameControllerName(c) : "";
    for (char &l : name) l = (char)toupper((unsigned char)l);
    if (name.find("GAMECUBE") != std::string::npos) return false;   /* (its A is the lowest) */
    if (name.find("NINTENDO") != std::string::npos || name.find("SWITCH") != std::string::npos) return true;
    char *mapping = SDL_GameControllerMapping(c);                    /* (others with their buttons in the same places say so in SDL's list) */
    const bool so = mapping && strstr(mapping, "hint:SDL_GAMECONTROLLER_USE_BUTTON_LABELS");
    SDL_free(mapping);
    return so;
}

bool add(int device)
{
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device);
    if (id < 0 || lent == NGL_PADS_LENT || (lent == NGL_PADS_WATCHED && !shared(SDL_JoystickGetDeviceGUID(device)))) return false;
    for (auto &s : seats) if (s.pad && s.id == id) return false;
    if (!SDL_IsGameController(device)) {
        const std::string m = generic_mapping(device);
        if (m.empty() || SDL_GameControllerAddMapping(m.c_str()) < 0) return false;
        fprintf(stderr, "a controller SDL does not know, as an arcade stick: %s\n", m.c_str());
    }
    SDL_GameController *c = SDL_GameControllerOpen(device);
    if (!c) return false;
    std::string key = guid_text(SDL_JoystickGetDeviceGUID(device));
    const char *serial = SDL_GameControllerGetSerial(c), *path = SDL_GameControllerPath(c);
    if (serial && *serial) key += std::string(":") + serial;
    else if (path && *path) key += std::string(":") + path;
    Seat *at = nullptr;
    for (auto &s : seats) {
        if (s.pad) continue;
        if (s.key == key) { at = &s; break; }
        if (!at) at = &s;
    }
    if (!at) { seats.emplace_back(); at = &seats.back(); }
    *at = { c, id, key, nintendo_letters(c) };
    refresh_list();
    return true;
}

bool removed(SDL_JoystickID id)
{
    for (auto &s : seats)
        if (s.pad && s.id == id) {
            SDL_GameControllerClose(s.pad);
            s.pad = nullptr; s.id = -1;
            refresh_list();
            return true;
        }
    return false;
}

#ifdef _WIN32
void SDLCALL window_message(void *, void *, unsigned int msg, Uint64, Sint64 lparam) { ag::keyboards::message(msg, (LPARAM)lparam); }
#endif

} // namespace

namespace ngl {

const std::vector<SDL_GameController *> &open_pads() { return open_list; }

std::string pad_id(SDL_GameController *c)
{
    SDL_Joystick *j = c ? SDL_GameControllerGetJoystick(c) : nullptr;
    if (!j) return "";
    const std::string guid = guid_text(SDL_JoystickGetGUID(j));
    int same = 0;
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        if (SDL_JoystickGetDeviceInstanceID(i) == SDL_JoystickInstanceID(j)) break;
        same += SDL_IsGameController(i) && guid_text(SDL_JoystickGetDeviceGUID(i)) == guid;
    }
    return same ? guid + "-" + std::to_string(same + 1) : guid;
}

void set_player_devices(const PlayerDevices &d)
{
    chosen = d;
    for (size_t p = 0; p < owners.size(); p++) owners[p] = d.keyboard[p];
}

bool keyboards_told_apart() { return told_apart; }
std::string last_keyboard() { return ag::keyboards::last_pressed(); }
std::string keyboard_name(const std::string &id)
{
    int number = 0;
    for (const auto &d : ag::keyboards::devices()) {
        number++;
        if (d.id == id) return d.name.empty() ? "KEYBOARD " + std::to_string(number) : d.name;
    }
    return "";
}

PlainPad plain_pad(const int (&places)[12])
{
    PlainPad is;
    SDL_GameController *pads[NGI_PLAYERS];
    ngl_devices_pads(1, pads);
    SDL_GameController *c = pads[0];
    SDL_Joystick *j = c ? SDL_GameControllerGetJoystick(c) : nullptr;
    for (int i = 0; j && i < SDL_NumJoysticks(); i++) if (SDL_JoystickGetDeviceInstanceID(i) == SDL_JoystickInstanceID(j)) is.place = i;
    if (is.place < 0) return is;
    /* the button at that place; SDL calls Nintendo's by the letter that is printed on them */
    using namespace ag::pads;
    const bool n = ngl_devices_letters(c);
    auto button = [n](int place) {
        static const struct { int place; SDL_GameControllerButton is, letters; } all[] = {
            { SOUTH, SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B }, { EAST, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_A }, { WEST, SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_Y }, { NORTH, SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_X },
            { L1, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_LEFTSHOULDER }, { R1, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER },
            { L3, SDL_CONTROLLER_BUTTON_LEFTSTICK, SDL_CONTROLLER_BUTTON_LEFTSTICK }, { R3, SDL_CONTROLLER_BUTTON_RIGHTSTICK, SDL_CONTROLLER_BUTTON_RIGHTSTICK },
            { SELECT, SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_BACK }, { START, SDL_CONTROLLER_BUTTON_START, SDL_CONTROLLER_BUTTON_START }, { GUIDE, SDL_CONTROLLER_BUTTON_GUIDE, SDL_CONTROLLER_BUTTON_GUIDE },
            { UP, SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_UP }, { DOWN, SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDL_CONTROLLER_BUTTON_DPAD_DOWN },
            { LEFT, SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_LEFT }, { RIGHT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT } };
        for (const auto &b : all) if (b.place == place) return n ? b.letters : b.is;
        return SDL_CONTROLLER_BUTTON_INVALID;
    };
    auto unused = [&places](int place) { return std::find(places, places + 12, place) == places + 12; };
    char *mapping = SDL_GameControllerMapping(c);
    const bool turned = mapping && strchr(mapping, '~');             /* (a stick that says up for down: left alone) */
    SDL_free(mapping);
    const auto l2 = SDL_GameControllerGetBindForAxis(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT), r2 = SDL_GameControllerGetBindForAxis(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
    const bool triggers = l2.bindType == SDL_CONTROLLER_BINDTYPE_AXIS && r2.bindType == SDL_CONTROLLER_BINDTYPE_AXIS && l2.value.axis != r2.value.axis;
    for (int i = 0; i < 12; i++) {
        enum { MORE, LESS, TRIGGER };
        const auto b = SDL_GameControllerGetBindForButton(c, button(places[i]));
        int way = i < 8 ? TRIGGER : i & 1 ? MORE : LESS, axis = -1;   /* (up and left are less) */
        is.code[i] = b.bindType == SDL_CONTROLLER_BINDTYPE_BUTTON && b.value.button < 0x100 ? b.value.button
                   : b.bindType == SDL_CONTROLLER_BINDTYPE_HAT ? 0x100 | b.value.hat.hat << 4 | b.value.hat.hat_mask : 0xffff;
        if (b.bindType == SDL_CONTROLLER_BINDTYPE_AXIS) axis = b.value.axis;
        else if (i >= 8 && !turned) {                                /* the left stick is the cross too */
            const auto s = SDL_GameControllerGetBindForAxis(c, i < 10 ? SDL_CONTROLLER_AXIS_LEFTY : SDL_CONTROLLER_AXIS_LEFTX);
            if (s.bindType == SDL_CONTROLLER_BINDTYPE_AXIS) axis = s.value.axis;
        } else if (triggers && (places[i] == L2 || places[i] == R2)) axis = (places[i] == L2 ? l2 : r2).value.axis;
        else if (triggers && ((places[i] == L1 && unused(L2)) || (places[i] == R1 && unused(R2)))) axis = (places[i] == L1 ? l2 : r2).value.axis;   /* L2 is what L1 is, as long as it is nothing else */
        if (axis >= 0 && axis < 16) is.code[i] |= 0x10000 | way << 20 | axis << 24;
    }
    return is;
}

void tell_game(const PlayerDevices &d)
{
    ag::keyboards::Owners k, p;
    for (size_t i = 0; i < k.size(); i++) { k[i] = d.keyboard[i]; p[i] = d.pad[i]; }
    plat_setenv("AG_PLAYER_KEYBOARDS", ag::keyboards::any(k) ? ag::keyboards::owners_text(k).c_str() : "");
    plat_setenv("AG_PLAYER_PADS", ag::keyboards::any(p) ? ag::keyboards::owners_text(p).c_str() : "");
}

} // namespace ngl

extern "C" void ngl_devices_start(void)
{
    /* a stick whose mapping in SDL is wrong (cps2recomp, kCorrectedWindowsMappings): Akishop PS360+ */
#ifdef _WIN32
    SDL_GameControllerAddMapping("03000000100000008200000000000000,PS360+,a:b1,b:b2,back:b8,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,"
                                 "dpup:h0.1,guide:b12,leftshoulder:b4,lefttrigger:b6,leftx:a0,lefty:a1,rightshoulder:b5,"
                                 "righttrigger:b7,start:b9,x:b0,y:b3,");
#endif
    for (const std::string &dir : { ag::paths::package(), ag::paths::config() }) {
        const int n = SDL_GameControllerAddMappingsFromFile((dir + "/gamecontrollerdb.txt").c_str());
        if (n > 0) fprintf(stderr, "%s/gamecontrollerdb.txt: %d controllers\n", dir.c_str(), n);
    }
    for (int i = 0; i < SDL_NumJoysticks(); i++) add(i);
#ifdef _WIN32
    SDL_SetWindowsMessageHook(window_message, nullptr);
    told_apart = ag::keyboards::start();
#endif
}

extern "C" bool ngl_devices_event(const SDL_Event *e)
{
    switch (e->type) {
    case SDL_JOYDEVICEADDED: return add(e->jdevice.which);
    case SDL_CONTROLLERDEVICEADDED: return add(e->cdevice.which);
    case SDL_JOYDEVICEREMOVED: return removed(e->jdevice.which);
    case SDL_CONTROLLERDEVICEREMOVED: return removed(e->cdevice.which);
    case SDL_WINDOWEVENT:
        if (e->window.event == SDL_WINDOWEVENT_FOCUS_LOST) ag::keyboards::release_all();
        return false;
    default: return false;
    }
}

extern "C" void ngl_devices_lend(ngl_pads how)
{
    lent = how;
    away.clear();
    for (auto &s : seats) {                        /* (each keeps its seat, and so its player) */
        if (how == NGL_PADS_OURS || !s.pad) continue;
        if (how == NGL_PADS_WATCHED) {
            if (shared(SDL_JoystickGetGUID(SDL_GameControllerGetJoystick(s.pad)))) continue;
            const auto a = SDL_GameControllerGetBindForButton(s.pad, SDL_CONTROLLER_BUTTON_START), b = SDL_GameControllerGetBindForButton(s.pad, SDL_CONTROLLER_BUTTON_BACK);
            if (a.bindType == SDL_CONTROLLER_BINDTYPE_BUTTON && b.bindType == SDL_CONTROLLER_BINDTYPE_BUTTON && a.value.button < 32 && b.value.button < 32)
                away.push_back({ SDL_GameControllerGetVendor(s.pad), SDL_GameControllerGetProduct(s.pad), 1u << a.value.button | 1u << b.value.button });
        }
        SDL_GameControllerClose(s.pad);
        s.pad = nullptr; s.id = -1;
    }
    refresh_list();
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, how == NGL_PADS_WATCHED ? "1" : "0");
    if (how == NGL_PADS_OURS) for (int i = 0; i < SDL_NumJoysticks(); i++) add(i);
}

extern "C" bool ngl_devices_letters(SDL_GameController *c)
{
    for (const auto &s : seats) if (c && s.pad == c) return s.letters;
    return false;
}

extern "C" bool ngl_devices_leaving(void)
{
    for (auto *c : open_list)
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_START) && SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_BACK)) return true;
#ifdef _WIN32
    if (away.empty()) return false;
    for (UINT i = 0, n = joyGetNumDevs(); i < n; i++) {   /* Windows' oldest way to read a controller asks nobody */
        JOYINFOEX now{};
        JOYCAPSW is{};
        now.dwSize = sizeof now; now.dwFlags = JOY_RETURNBUTTONS;
        if (joyGetPosEx(i, &now) != JOYERR_NOERROR || joyGetDevCapsW(i, &is, sizeof is) != JOYERR_NOERROR) continue;
        for (const auto &a : away) if (a.maker == is.wMid && a.kind == is.wPid && (now.dwButtons & a.both) == a.both) return true;
    }
#endif
    return false;
}

extern "C" void ngl_devices_pads(int players, SDL_GameController **out)
{
    players = std::clamp(players, 0, (int)NGI_PLAYERS);
    for (int p = 0; p < NGI_PLAYERS; p++) out[p] = nullptr;
    std::vector<bool> given(seats.size());
    for (int p = 0; p < players; p++) {
        if (chosen.pad[p].empty()) continue;
        for (size_t i = 0; i < seats.size() && !out[p]; i++)
            if (seats[i].pad && !given[i] && ngl::pad_id(seats[i].pad) == chosen.pad[p]) { out[p] = seats[i].pad; given[i] = true; }
    }
    int p = 0;
    for (size_t i = 0; i < seats.size(); i++) {   /* the rest in their order; an empty seat keeps its player's place */
        if (given[i]) continue;
        while (p < players && out[p]) p++;
        if (p >= players) break;
        out[p] = seats[i].pad;
        if (!seats[i].pad) p++;
    }
}

extern "C" const Uint8 *ngl_devices_keys(int player, const Uint8 *all, int *layout)
{
    static ag::keyboards::Keys made[NGI_PLAYERS];
    *layout = owners[(size_t)player].empty() ? player : 0;
    return ag::keyboards::keys_of(owners, player, all, made[player]);
}

/* test: AG_TEST_PADS="count:pad.button@from-to;..." connects controllers that are not there (the odd ones as a stick SDL
   does not know) and holds their buttons, from one frame to another. Button 100 + n pushes axis n all the way to its end,
   200 + n to its beginning. AG_TEST_PADS_NAME: what the ones SDL knows are called ("PS5 Controller") */
extern "C" void ngl_devices_test_frame(long frame)
{
    if (ag::keyboards::test_keys(frame)) {   /* (a new key also comes as an event, as a real one does) */
        static std::vector<int> before;
        std::vector<int> now;
        for (auto &d : ag::keyboards::devices()) for (int k = 0; k < ag::keyboards::kKeys; k++) if (d.down[(size_t)k]) now.push_back(k);
        for (int k : now) if (std::find(before.begin(), before.end(), k) == before.end()) {
            SDL_Event e{};
            e.type = SDL_KEYDOWN;
            e.key.keysym.scancode = (SDL_Scancode)k;
            e.key.keysym.sym = SDL_GetKeyFromScancode((SDL_Scancode)k);
            SDL_PushEvent(&e);
        }
        before = now;
    }
    static const char *const text = getenv("AG_TEST_PADS");
    if (!text) return;
    static std::vector<SDL_Joystick *> made;
    static bool once = false;
    if (!once) {
        once = true;
        for (int i = 0; i < atoi(text); i++) {
            SDL_VirtualJoystickDesc desc{};
            desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
            desc.type = i & 1 ? SDL_JOYSTICK_TYPE_ARCADE_STICK : SDL_JOYSTICK_TYPE_GAMECONTROLLER;
            desc.naxes = 6; desc.nbuttons = i & 1 ? 12 : 15; desc.nhats = i & 1;
            desc.name = getenv("AG_TEST_PADS_NAME");   /* (a "PS5 Controller" has other button names) */
            const int d = SDL_JoystickAttachVirtualEx(&desc);
            made.push_back(d < 0 ? nullptr : SDL_JoystickOpen(d));
        }
    }
    const char *c = strchr(text, ':');
    for (size_t i = 0; i < made.size(); i++) for (int b = 0; b < (i & 1 ? 12 : 15); b++) if (made[i]) SDL_JoystickSetVirtualButton(made[i], b, 0);
    for (auto *j : made) for (int a = 0; j && a < 6; a++) SDL_JoystickSetVirtualAxis(j, a, a > 3 ? -32768 : 0);
    while (c && *c) {
        int pad = 0, button = 0, used = 0;
        long from = 0, to = 0;
        if (sscanf(c + 1, "%d.%d@%ld-%ld%n", &pad, &button, &from, &to, &used) != 4) break;
        if (frame >= from && frame < to && pad < (int)made.size() && made[(size_t)pad]) {
            if (button >= 100) SDL_JoystickSetVirtualAxis(made[(size_t)pad], button % 100, button < 200 ? 32767 : -32768);
            else SDL_JoystickSetVirtualButton(made[(size_t)pad], button, 1);
        }
        c += 1 + used;
    }
}
