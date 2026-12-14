/* Compiled-in static Z80 table for local test builds (CMake option NGL_Z80_GAME_SOURCE).
   Release builds contain no game data: z80_game_table() returns NULL and the table comes from
   the game library. */
#include "z80_game.h"

#ifdef NGL_Z80_GAME_SOURCE
#include NGL_Z80_GAME_SOURCE
const Z80GameTable *z80_game_table(void) { return &ngl_z80_game; }
#else
const Z80GameTable *z80_game_table(void) { return NULL; }
#endif
