#ifndef NGL_FULLSCREEN_H
#define NGL_FULLSCREEN_H

struct SDL_Window;

/* Returns a menu message if fullscreen failed or fell back to borderless. */
const char *set_window_fullscreen(SDL_Window *window, bool enabled, bool exclusive);

#endif
