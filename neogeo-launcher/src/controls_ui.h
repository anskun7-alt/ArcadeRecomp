/* CONTROLS pages, shared by the library (gui.cpp) and the in-game menu (present.cpp).
 * CONTROLS -> each player -> one row per Neo Geo input for the keyboard and for the gamepad.
 * A on a row waits for the new key or button (5 s, Esc cancels, Delete clears), Y clears the selected row.
 * A key can belong to one input only: assigning it elsewhere takes it away from the old input. */
#pragma once
#include "devices.h"
#include "input.h"
#include "neoui.h"

#include <functional>
#include <optional>
#include <string>

namespace controls {

/* map is edited in place; changed() runs after every change (to save); pad_name(player) names the gamepad
   that player uses, empty if none is connected. devices: whose controller and keyboard is whose, the same in every
   game; devices_changed() runs after a change of them */
void open(neoui::Menu &menu, NglInputMap &map, std::function<void()> changed,
          std::function<std::string(int)> pad_name, ngl::PlayerDevices *devices, std::function<void()> devices_changed);
void open_game(neoui::Menu &menu, const NglInputMap &global, std::optional<NglInputMap> &game,
               std::function<void()> changed, std::function<std::string(int)> pad_name,
               ngl::PlayerDevices *devices, std::function<void()> devices_changed);

std::string key_name(int scancode);
/* button names as printed on the pad: Xbox style, or PlayStation style (CROSS, R1, ...) when playstation is set */
std::string pad_button_name(int button, bool playstation = false);
bool is_playstation_pad(const std::string &name);
/* as it is printed on the one of these controllers that was used last: "A", "LB", "Start"; "Cross", "L1", "Options"; "L", "+" */
std::string pad_key(const std::vector<SDL_GameController *> &pads, SDL_JoystickID used, int button);

} // namespace controls
