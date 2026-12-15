// ArcadeRecomp: stand-in for <SDL3/SDL.h> in port/netplay.cpp. The Neo Geo Launcher is an SDL2 program; netplay.cpp
// uses SDL3 only to start curl for the match code service on Linux and macOS, and that service is off here.
#pragma once

#include <cstddef>

typedef unsigned SDL_PropertiesID;
struct SDL_Process;
#define SDL_PROP_PROCESS_CREATE_ARGS_POINTER "args"
#define SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER "stdout"
#define SDL_PROP_PROCESS_CREATE_STDERR_NUMBER "stderr"
#define SDL_PROCESS_STDIO_APP 1
#define SDL_PROCESS_STDIO_NULL 0
namespace ngl_sdl3_none {
inline SDL_PropertiesID CreateProperties() { return 0; }
} // namespace ngl_sdl3_none
#define SDL_CreateProperties() ngl_sdl3_none::CreateProperties()
#define SDL_SetPointerProperty(p, name, value) ((void)(p), (void)(value))
#define SDL_SetNumberProperty(p, name, value) ((void)(p))
#define SDL_CreateProcessWithProperties(p) (static_cast<SDL_Process *>(nullptr))
#define SDL_DestroyProperties(p) ((void)(p))
#define SDL_ReadProcess(process, size, code) (static_cast<void *>(nullptr))
#define SDL_DestroyProcess(process) ((void)(process))
#define SDL_free(p) ((void)(p))
