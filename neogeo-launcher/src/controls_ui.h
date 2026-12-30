/* CONTROLS pages, shared by the library (gui.cpp), the Neo Geo games' menu (present.cpp) and the consoles' (ag_core.cpp).
 * What a machine has is one Set: its inputs, each with a key and a button for each player.
 * CONTROLS -> each player -> one row per input for the keyboard and for the gamepad.
 * A on a row waits for the new key or button (5 s, Esc cancels, Delete clears), Y clears the selected row.
 * A key can belong to one input only: assigning it elsewhere takes it away from the old input. */
#pragma once
#include "ag_buttons.h"
#include "button_art.h"
#include "devices.h"
#include "input.h"
#include "neoui.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace controls {

struct Set {
    std::string title;                                  /* of its first page */
    std::vector<std::string> names;                     /* its inputs */
    int players = NGI_PLAYERS;
    std::function<int &(int player, int input)> key;    /* an SDL scancode, 0: none */
    std::function<int &(int player, int input)> pad;    /* a button, -1: none */
    std::function<bool(int input)> key_only;            /* a stick: a controller has it by itself */
    std::function<std::pair<int, int>(int player, int input)> usual;   /* the usual key and button */
    std::function<void()> changed;                      /* after every change, to save it */
    bool places = false;                                /* the buttons are places on a controller (ag_pads.h), and not SDL's numbers */
    int enter = -1;                                     /* the input that Enter is too, for player 1, as long as Enter is nothing else */
    std::string program;                                /* reads the keyboard and the controllers itself: there is one keyboard for all then */
    std::function<int(int key)> key_in;                 /* ... and knows a key as this one, 0: not at all */
    std::function<std::string(int input)> stick;        /* a controller's stick that does it as well: "RIGHT STICK" */
    std::function<bool()> own;                          /* one game's: does it have some of its own? */
    std::function<void()> share;                        /* and back to those of all games */
};
void open(neoui::Menu &menu, Set set);

/* the Neo Geo's; map is edited in place. game: one game's own, nothing until something is changed */
Set neo_geo(NglInputMap &map, std::function<void()> changed);
Set neo_geo(const NglInputMap &global, std::optional<NglInputMap> &game, std::function<void()> changed);
/* any other machine's. game: one game's own, "": all of them. changed runs after it was saved */
Set machine(const ag::buttons::Kind &kind, const std::string &game, std::function<void()> changed = {});

/* whose controller and keyboard is whose, the same in every game; changed() runs after a change */
void open_players(neoui::Menu &menu, ngl::PlayerDevices &devices, std::function<void()> changed);

std::string key_name(int scancode);
/* button names as printed on the pad: Xbox style, or PlayStation style (CROSS, R1, ...) when playstation is set */
std::string pad_button_name(int button, bool playstation = false);
bool is_playstation_pad(const std::string &name);
/* as it is printed on the one of these controllers that was used last: "A", "LB", "Start"; "Cross", "L1", "Options"; "L", "+" */
std::string pad_key(const std::vector<SDL_GameController *> &pads, SDL_JoystickID used, int button);
/* a key as it stands on the keyboard, for arcade::keys: "{key:F1}" */
std::string key_cap(int scancode);
/* What the player uses now: a controller, and which one, or the keyboard */
struct Used { bool pad; std::vector<SDL_GameController *> pads; SDL_JoystickID id; };
/* what opens the AG Menu, as in arcade::keys */
CapSign cap_sign(const NglInputMap &map, const Used &used, int input);   /* what player 1 presses for one of the four buttons, for the game's own picture of it */
std::string menu_keys(const Used &used, int key = SDL_SCANCODE_F1);

} // namespace controls
