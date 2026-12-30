// Controllers and keyboards of the launcher and the Neo Geo games (neogeo-launcher/src/devices.cpp), with controllers that
// are not there (SDL's virtual joysticks) and made-up keyboards. On Windows also: every key's code against SDL's own table.
// How to build and run: scripts/test_devices.sh
#include "devices.h"
#include "ag_keyboards.h"
#include "ag_pads.h"
#include "input.h"
#ifdef _WIN32
#include <SDL_syswm.h>
#endif
#include <cstdio>

static std::string g_config = ".";
extern "C" int plat_setenv(const char *n, const char *v) { return SDL_setenv(n, v, 1); }
extern "C" const char *plat_exe_dir(void) { return g_config.c_str(); }

static int bad = 0;
static void check(bool ok, const char *what) { printf("%s: %s\n", ok ? "pass" : "FAIL", what); bad += !ok; }
static void pump() { SDL_Event e; while (SDL_PollEvent(&e)) ngl_devices_event(&e); }

static int plug(const char *name, int product, int buttons, int hats, bool known, int axes = 2)
{
    SDL_VirtualJoystickDesc d;
    SDL_zero(d);
    d.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    d.type = known ? SDL_JOYSTICK_TYPE_GAMECONTROLLER : SDL_JOYSTICK_TYPE_UNKNOWN;
    d.naxes = (Uint16)axes; d.nbuttons = (Uint16)buttons; d.nhats = (Uint16)hats;
    d.vendor_id = 0x1209; d.product_id = (Uint16)product; d.name = name;
    const int i = SDL_JoystickAttachVirtualEx(&d);
    const int id = i < 0 ? -1 : SDL_JoystickGetDeviceInstanceID(i);
    pump();
    return id;
}
static void unplug(int id)
{
    for (int i = 0; i < SDL_NumJoysticks(); i++) if (SDL_JoystickGetDeviceInstanceID(i) == id) { SDL_JoystickDetachVirtual(i); break; }
    pump();
}
static int id_of(SDL_GameController *c) { return c ? SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(c)) : -1; }
static std::vector<int> players(int n)
{
    SDL_GameController *p[NGI_PLAYERS];
    ngl_devices_pads(n, p);
    return { id_of(p[0]), id_of(p[1]), id_of(p[2]), id_of(p[3]) };
}
using V = std::vector<int>;

int main(int, char **)
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint("SDL_JOYSTICK_HIDAPI", "0");       /* only the made-up ones, not what is plugged into this PC */
    SDL_SetHint("SDL_JOYSTICK_RAWINPUT", "0");
    SDL_SetHint("SDL_XINPUT_ENABLED", "0");
    SDL_SetHint("SDL_DIRECTINPUT_ENABLED", "0");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER)) { printf("SDL: %s\n", SDL_GetError()); return 2; }
    ngl_devices_start();
    pump();
    if (SDL_NumJoysticks()) printf("(%d controllers of this PC are connected: unplug them for this test)\n", SDL_NumJoysticks());

    const int a = plug("Pad A", 1, 15, 0, true, 6), b = plug("Stick, B", 2, 12, 1, false), c = plug("Pad C", 3, 15, 0, true, 6), d = plug("Old pad", 4, 4, 0, false);
    check(plug("Wheel", 5, 2, 0, false) >= 0 && ngl::open_pads().size() == 4, "a thing with two buttons is not a controller");
    check(players(4) == V({ a, b, c, d }), "four controllers, two of them unknown to SDL: one each, in their order");
    check(players(2) == V({ a, b, -1, -1 }), "a game for two takes the first two");
    {
        SDL_GameController *p[4];
        ngl_devices_pads(4, p);
        SDL_Joystick *j = SDL_GameControllerGetJoystick(p[1]);
        SDL_JoystickSetVirtualButton(j, 1, 1); SDL_JoystickSetVirtualButton(j, 9, 1); SDL_JoystickSetVirtualHat(j, 0, SDL_HAT_LEFT); SDL_JoystickSetVirtualButton(j, 7, 1);
        SDL_GameControllerUpdate();
        check(SDL_GameControllerGetButton(p[1], SDL_CONTROLLER_BUTTON_A) && SDL_GameControllerGetButton(p[1], SDL_CONTROLLER_BUTTON_START) &&
              SDL_GameControllerGetButton(p[1], SDL_CONTROLLER_BUTTON_DPAD_LEFT) && SDL_GameControllerGetAxis(p[1], SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000,
              "the unknown stick's buttons, trigger and cross work");
        check(!SDL_GameControllerGetButton(p[0], SDL_CONTROLLER_BUTTON_A) && !SDL_GameControllerGetButton(p[2], SDL_CONTROLLER_BUTTON_A), "and are nobody else's");
    }
    unplug(a);
    check(players(4) == V({ -1, b, c, d }), "one unplugged: the others keep their players");
    const int a2 = plug("Pad A", 1, 15, 0, true, 6);
    check(players(4) == V({ a2, b, c, d }), "it is back at its place");
    ngl::PlayerDevices own;
    own.pad[0] = ngl::pad_id(ngl::open_pads()[2]);
    ngl::set_player_devices(own);
    check(players(4) == V({ c, a2, b, d }), "player 1 has chosen the third: the rest follow in their order");
    unplug(c);
    check(players(2)[0] == a2, "the chosen one unplugged: another plays for player 1");
    const int c2 = plug("Pad C", 3, 15, 0, true, 6);
    check(players(2)[0] == c2, "and it is player 1's again when it is back");
    const int e = plug("Pad A", 1, 15, 0, true, 6);
    check(e >= 0 && ngl::pad_id(SDL_GameControllerFromInstanceID(e)) == ngl::pad_id(SDL_GameControllerFromInstanceID(a2)) + "-2", "two of the same kind have two names");

    {   /* a Nintendo DS game reads the controller by its plain numbers: a DS's A is on the right, B below it, X above, Y left */
        using Places = int[12];
        static const Places usual = { ag::pads::EAST, ag::pads::SOUTH, ag::pads::NORTH, ag::pads::WEST, ag::pads::L1, ag::pads::R1,
                                      ag::pads::SELECT, ag::pads::START, ag::pads::UP, ag::pads::DOWN, ag::pads::LEFT, ag::pads::RIGHT };
        auto is = [](int id, const V &want, const Places &places) {
            ngl::PlayerDevices first;
            first.pad[0] = ngl::pad_id(SDL_GameControllerFromInstanceID(id));
            ngl::set_player_devices(first);
            const auto p = ngl::plain_pad(places);
            const bool so = p.place >= 0 && SDL_JoystickGetDeviceInstanceID(p.place) == id && V(p.code, p.code + 12) == want;
            if (!so) { printf("  place %d:", p.place); for (int c : p.code) printf(" %#x", c); printf("\n"); }
            return so;
        };
        enum { X_LESS = 0x110000, X_MORE = 0x10000, Y_LESS = 0x1110000, Y_MORE = 0x1010000, L2 = 0x4210000, R2 = 0x5210000 };
        check(is(a2, { 1, 0, 3, 2, L2 | 9, R2 | 10, 4, 6, Y_LESS | 11, Y_MORE | 12, X_LESS | 13, X_MORE | 14 }, usual), "for a DS: a controller with its cross on buttons (as SDL has a PS4's), its left stick and lower shoulder buttons too");
        static const Places other = { ag::pads::SOUTH, ag::pads::EAST, ag::pads::WEST, ag::pads::NORTH, ag::pads::L2, ag::pads::R1,
                                      ag::pads::SELECT, -1, ag::pads::UP, ag::pads::DOWN, ag::pads::LEFT, ag::pads::RIGHT };
        check(is(a2, { 0, 1, 2, 3, L2 | 0xffff, R2 | 10, 4, 0xffff, Y_LESS | 11, Y_MORE | 12, X_LESS | 13, X_MORE | 14 }, other), "for a DS: other buttons chosen, L on the lower shoulder button alone, Start on none");
        check(is(b, { 2, 1, 3, 0, 4, 5, 8, 9, Y_LESS | 0x101, Y_MORE | 0x104, X_LESS | 0x108, X_MORE | 0x102 }, usual), "for a DS: an arcade stick with a cross of its own");
        const int n = plug("Nintendo Switch Pro Controller", 6, 15, 0, true, 6);
        check(ngl_devices_letters(SDL_GameControllerFromInstanceID(n)) && !ngl_devices_letters(SDL_GameControllerFromInstanceID(a2)), "Nintendo's letters are in other places, and only on theirs");
        check(is(n, { 0, 1, 2, 3, L2 | 9, R2 | 10, 4, 6, Y_LESS | 11, Y_MORE | 12, X_LESS | 13, X_MORE | 14 }, usual), "for a DS: there the letters themselves are the same");
        unplug(n);
        int none = 0;
        for (int i = 0; i < SDL_NumJoysticks(); i++) if (SDL_JoystickGetDeviceInstanceID(i) == d) {
            char guid[33];
            SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(i), guid, sizeof guid);
            none = SDL_GameControllerAddMapping((std::string(guid) + ",Old pad,a:b0,b:b1,x:b2,y:b3,dpup:-a1,dpdown:+a1,dpleft:-a0,dpright:+a0,").c_str());
        }
        check(none >= 0 && is(d, { 1, 0, 3, 2, 0xffff, 0xffff, 0xffff, 0xffff, Y_LESS | 0xffff, Y_MORE | 0xffff, X_LESS | 0xffff, X_MORE | 0xffff }, usual), "for a DS: an old pad whose cross is a stick, without shoulder buttons");
        ngl::set_player_devices({});
    }

    namespace kb = ag::keyboards;
    Uint8 all[kb::kKeys] = {};
    int layout = -1;
    own = {};
    ngl::set_player_devices(own);
    check(ngl_devices_keys(1, all, &layout) == all && layout == 1, "no keyboard chosen: SDL's own state, as before");
    auto &k1 = kb::open("K1"), &unused = kb::open("K2");
    (void)k1; (void)unused;
    auto press = [&](const char *id, int sc, bool down) { kb::key(*kb::find(id), sc, down); all[sc] = kb::find("K1")->down[(size_t)sc] || kb::find("K2")->down[(size_t)sc]; };
    own.keyboard[1] = "K2";
    ngl::set_player_devices(own);
    press("K2", SDL_SCANCODE_A, true);
    check(!ngl_devices_keys(0, all, &layout)[SDL_SCANCODE_A] && layout == 0, "the second keyboard's A is not player 1's");
    check(ngl_devices_keys(1, all, &layout)[SDL_SCANCODE_A] && layout == 0, "it is player 2's, with player 1's keys");
    press("K1", SDL_SCANCODE_A, true);
    check(ngl_devices_keys(0, all, &layout)[SDL_SCANCODE_A] && ngl_devices_keys(1, all, &layout)[SDL_SCANCODE_A], "both hold A: both have it");
    press("K2", SDL_SCANCODE_A, false);
    check(ngl_devices_keys(0, all, &layout)[SDL_SCANCODE_A] && !ngl_devices_keys(1, all, &layout)[SDL_SCANCODE_A], "the second lets go: only player 1 has it");
    check(ngl::last_keyboard() == "K1", "the last key's keyboard is known");
    all[SDL_SCANCODE_Z] = 1;
    check(ngl_devices_keys(0, all, &layout)[SDL_SCANCODE_Z] && !ngl_devices_keys(1, all, &layout)[SDL_SCANCODE_Z], "a key from no keyboard is the shared player's");
    own.keyboard[1] = "gone";
    ngl::set_player_devices(own);
    check(!ngl_devices_keys(1, all, &layout)[SDL_SCANCODE_A], "a keyboard that is not connected plays nothing");
    kb::release_all();
    check(!kb::find("K1")->down[SDL_SCANCODE_A], "the window left: every key is let go");
    kb::Owners o = kb::parse_owners("|\\\\?\\HID#VID_046D&PID_C31C#7&1#{88}||x");
    check(o[0].empty() && o[1] == "\\\\?\\HID#VID_046D&PID_C31C#7&1#{88}" && o[2].empty() && o[3] == "x" && kb::parse_owners(kb::owners_text(o).c_str()) == o, "the choices go to a Capcom game and come back the same");

#ifdef _WIN32
    /* the table of keys: a key message with each code is posted to a hidden window, and SDL says which key that is */
    SDL_Window *w = SDL_CreateWindow("t", 0, 0, 64, 64, SDL_WINDOW_HIDDEN);
    SDL_SysWMinfo wm;
    SDL_VERSION(&wm.version);
    if (w && SDL_GetWindowWMInfo(w, &wm)) {
        int same = 0, other = 0;
        for (int e0 = 0; e0 < 2; e0++)
            for (int make = 1; make < 0x7F; make++) {
                const int mine = kb::scancode(make, e0);
                if (!mine) continue;
                const UINT vk = MapVirtualKeyW((UINT)(make | (e0 ? 0xE000 : 0)), MAPVK_VSC_TO_VK_EX);
                SDL_FlushEvents(SDL_KEYDOWN, SDL_KEYUP);
                PostMessageW(wm.info.win.window, WM_KEYDOWN, vk ? vk : 0xE8, (LPARAM)(1 | make << 16 | e0 << 24));
                SDL_Event ev;
                int theirs = -1;
                while (SDL_PollEvent(&ev)) if (ev.type == SDL_KEYDOWN) theirs = ev.key.keysym.scancode;
                PostMessageW(wm.info.win.window, WM_KEYUP, vk ? vk : 0xE8, (LPARAM)(1 | make << 16 | e0 << 24 | 0xC0000000u));
                while (SDL_PollEvent(&ev)) { }
                if (theirs == mine) same++;
                else { other++; printf("  code %s%02X: mine %d (%s), SDL %d\n", e0 ? "E0 " : "", make, mine, SDL_GetScancodeName((SDL_Scancode)mine), theirs); }
            }
        printf("keys as SDL has them: %d, different: %d\n", same, other);
    }
    kb::list_connected();
    int real = 0;
    for (auto &x : kb::devices()) if (x.handle) real++;
    printf("keyboards Windows lists on this PC: %d\n", real);
    check(ngl::keyboards_told_apart(), "Windows lets the keyboards be told apart");
#endif
    printf("%s\n", bad ? "FAILED" : "ALL PASS");
    SDL_Quit();
    return bad != 0;
}
