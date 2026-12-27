// ArcadeRecomp: stand-in for cps2recomp's runtime/game.h, for port/netplay.cpp built into the Neo Geo Launcher.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace cps2recomp {

struct Feature {
    const char *name;
    const char *category;
    unsigned flags;
};
enum : unsigned {
    kFeatureSession = 8,
    kFeatureOwn = 64,
    kFeatureMatch = 512,
    kFeatureNotOnline = 2048,
};
inline constexpr const char *kInputLatencyPage = "Input latency";

// The one setting that goes to the others as a feature: for how many players the match is, as cps2recomp's own feature of
// this name has it (0, 1, 2: for 2, 3, 4). The host's is taken by those who join (ngl_net.cpp, the lobby)
inline constexpr const char *kPlayersFeature = "online_players";
inline int &PlayersValue() {
    static int value = 0;
    return value;
}
struct Game {
    std::vector<Feature> features{{kPlayersFeature, "Online", kFeatureMatch}};
    bool (*fighting)() = nullptr;
    int (*matchPlayers)() = [] { return 2 + PlayersValue(); };
    int (*matchOwner)(int side, int pick) = nullptr;
};
inline Game &TheGame() {
    static Game game;
    return game;
}
inline int FeatureValue(const char *name) { return strcmp(name, kPlayersFeature) ? 0 : PlayersValue(); }
inline int FeatureSetting(const char *name) { return FeatureValue(name); }
inline void SetFeatureForNow(const char *name, int value) {
    if (!strcmp(name, kPlayersFeature)) PlayersValue() = std::clamp(value, 0, 2);
}

// The machine as netplay.cpp uses it: the controls, whether the frame is drawn, the sound made, and the settings
// the host sends in its welcome (cps2recomp: the EEPROM's words; here: the soft DIP choices, ngl_net.cpp)
struct Machine {
    static constexpr int kMaxPlayers = 4;
    static constexpr double kFramesPerSecond = 59.185;
    struct {
        uint8_t words[64];
    } eeprom{};
    bool drawing = true;
    std::vector<int16_t> audio; // (stereo samples of the frames run; a rollback's are taken off again)
    uint16_t players[kMaxPlayers] = {};
};

} // namespace cps2recomp
