// ArcadeRecomp: stand-in for cps2recomp's generated game_info.h. The game as the two sides name it ("neogeo-kof97"),
// and what must be the same on both (ngl_net.cpp: the set, the BIOS, the mode).
#pragma once

#include <string>

extern "C" const char *ngl_net_game_id(void);    // "neogeo-kof97"
extern "C" const char *ngl_net_title(void);      // what the friend and the public list see
extern "C" const char *ngl_net_signature(void);  // the set's and the BIOS's checksums and the mode, as text

namespace port {
inline std::string PlayedId() { return ngl_net_game_id(); }
inline std::string PlayedName() { return ngl_net_title(); }
} // namespace port

#define GAME_ID "neogeo"
#define GAME_PROGRAM ngl_net_signature()
#ifndef RECOMP_VERSION
#include "../../ag_release.h"
#define RECOMP_VERSION "Arcade Launcher " ARCADE_RELEASE   // (at most 24 letters go to the match service)
#endif
