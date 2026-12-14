/* Input mapping: for each player one keyboard key and one gamepad button per Neo Geo input, plus button
 * combinations (A+B, C+D, B+C, A+B+C, A+B+C+D) that press several Neo Geo buttons with one key or button.
 * Players use the connected gamepads in order and can share the keyboard.
 * The left stick always moves as well. Stored in launcher.ini (settings.h), edited on the CONTROLS pages
 * of the library and the in-game menu (controls_ui.cpp), read every frame by the main loop (main.c). */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Append new inputs so existing positional bindings in launcher.ini stay valid. */
enum { NGI_UP, NGI_DOWN, NGI_LEFT, NGI_RIGHT, NGI_A, NGI_B, NGI_C, NGI_D, NGI_START, NGI_SELECT,
       NGI_AB, NGI_CD, NGI_BC, NGI_ABC, NGI_COIN, NGI_ABCD, NGI_COUNT };   /* COIN: arcade mode */

/* gamepad bindings: an SDL_GameControllerButton, or one of these for the analog triggers */
enum { NGI_PAD_NONE = -1, NGI_PAD_LT = 100, NGI_PAD_RT = 101 };
enum { NGI_PLAYERS = 4 };

typedef struct {
    int key[NGI_PLAYERS][NGI_COUNT]; /* SDL_Scancode, 0 = none */
    int pad[NGI_PLAYERS][NGI_COUNT]; /* see above */
} NglInputMap;

void ngl_input_defaults(NglInputMap *m);

#ifdef __cplusplus
}
#endif
