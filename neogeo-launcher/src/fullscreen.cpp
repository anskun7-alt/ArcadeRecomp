#include "fullscreen.h"

#include <SDL.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

const char *set_window_fullscreen(SDL_Window *window, bool enabled, bool exclusive)
{
    bool fallback = enabled && exclusive;
    if (fallback) {
        SDL_DisplayMode desktop{};
        int display = SDL_GetWindowDisplayIndex(window);
        const char *driver = SDL_GetCurrentVideoDriver();
        bool wayland = driver && std::strcmp(driver, "wayland") == 0;
        if (!wayland && display >= 0 && SDL_GetDesktopDisplayMode(display, &desktop) == 0 &&
            SDL_SetWindowDisplayMode(window, &desktop) == 0 &&
            SDL_SetWindowFullscreen(window, SDL_WINDOW_FULLSCREEN) == 0) {
            if (std::getenv("NGL_FULLSCREEN_LOG"))
                std::fprintf(stderr, "fullscreen: exclusive, display %d, %dx%d @ %d Hz\n",
                             display, desktop.w, desktop.h, desktop.refresh_rate);
            return nullptr;
        }
        std::fprintf(stderr, "exclusive fullscreen unavailable: %s\n", wayland ? "Wayland" : SDL_GetError());
    }

    if (SDL_SetWindowFullscreen(window, enabled ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) != 0) {
        std::fprintf(stderr, "fullscreen switch failed: %s\n", SDL_GetError());
        return "COULD NOT CHANGE FULLSCREEN MODE";
    }
    if (std::getenv("NGL_FULLSCREEN_LOG"))
        std::fprintf(stderr, "fullscreen: %s\n", enabled ? "borderless" : "windowed");
    return fallback ? "EXCLUSIVE UNAVAILABLE - USING BORDERLESS" : nullptr;
}
