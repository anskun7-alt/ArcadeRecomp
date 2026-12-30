/* Arcade Games: the controllers and keyboards at this PC and whose they are, for the library (gui.cpp) and the Neo Geo
 * games (main.c). The Capcom games have the same rules in cps2recomp (port/gamepad_slots.h, recomp-common/gamepads.h).
 *
 * Every controller with at least four buttons and a stick or a cross plays: those SDL knows, those in a
 * gamecontrollerdb.txt (beside the launcher or in its settings folder), and any other as a plain arcade stick.
 * They go to the players in the order they were connected, unless a player has chosen one. One that is unplugged keeps
 * its place until it is back. */
#pragma once
#include <SDL.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void ngl_devices_start(void);                      /* after SDL_Init with SDL_INIT_GAMECONTROLLER */
bool ngl_devices_event(const SDL_Event *e);        /* every event; true: a controller came or went */
/* each player's controller, NULL for none; seats: the players the game has */
void ngl_devices_pads(int seats, SDL_GameController **out);
/* a player's keys (indexed by scancode) from SDL's state of all keyboards; *layout: whose keys they are (0 for a player
   with a keyboard of their own: they play with player 1's keys). Good until the next call for the same player */
const Uint8 *ngl_devices_keys(int player, const Uint8 *all, int *layout);
/* the library, while a game runs: Windows gives some controllers to one program only, so it lets go of all of them (LENT).
   A game whose program cannot be ended with a controller: only of those, and it sees to the others (WATCHED) */
enum ngl_pads { NGL_PADS_OURS, NGL_PADS_LENT, NGL_PADS_WATCHED };
void ngl_devices_lend(enum ngl_pads how);
bool ngl_devices_leaving(void);                    /* WATCHED: Start and Select are held together on a controller */
/* SDL names this controller's buttons by the letters printed on them, and they are where Nintendo has them: A right, B below, X above, Y left */
bool ngl_devices_letters(SDL_GameController *c);
void ngl_devices_test_frame(long frame);           /* test: AG_TEST_KEYBOARDS and AG_TEST_PADS (devices.cpp) */

#ifdef __cplusplus
}
#include <string>
#include <vector>
namespace ngl {
/* what each player has chosen ("": nothing). Kept in launcher.ini */
struct PlayerDevices {
    std::string keyboard[4];                       /* a keyboard of their own: Windows' path of it */
    std::string pad[4];                            /* pad_id() of a controller */
};
void set_player_devices(const PlayerDevices &d);
const std::vector<SDL_GameController *> &open_pads();   /* all of them, for the menus (some may be NULL) */
std::string pad_id(SDL_GameController *c);         /* as cps2recomp names it (recomp-common bindings.h, PadIdentity) */
bool keyboards_told_apart();
std::string last_keyboard();                       /* the one the last key was pressed on, "" if not known */
std::string keyboard_name(const std::string &id);  /* "" if it is not connected */
void tell_game(const PlayerDevices &d);            /* the same choices for a Capcom game, in its environment */
/* Player 1's controller for a program that reads controllers by itself and by their plain numbers, and every kind has other
   ones (melonDS). place: in SDL's list, -1: there is none. code: what is pressed for A B X Y L R Select Start Up Down Left
   Right of a Nintendo DS, as melonDS writes it: a button's number, or 0x100 | a cross << 4 | its way, or 0xffff for neither;
   and beside it 0x10000 | the way << 20 | a stick or trigger << 24 */
struct PlainPad { int place = -1, code[12] = {}; };
PlainPad plain_pad(const int (&places)[12]);   /* which of the controller's buttons they are (ag::pads::Button), below 0: none */
}
#endif
