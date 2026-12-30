#ifndef NGL_FULLSCREEN_H
#define NGL_FULLSCREEN_H

struct SDL_Window;

/* Returns a menu message if fullscreen failed or fell back to borderless. */
const char *set_window_fullscreen(SDL_Window *window, bool enabled, bool exclusive);

/* ArcadeRecomp: a game opens on the screen the launcher is on: the launcher names a point of it (AG_SCREEN, "x,y").
   Returns the SDL display, 0 (the main one) when nothing was named or that screen is gone. */
void name_launcher_screen(SDL_Window *launcher);
int launcher_screen();

#endif
