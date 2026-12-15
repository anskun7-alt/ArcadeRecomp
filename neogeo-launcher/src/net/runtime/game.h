// ArcadeRecomp: stand-in for cps2recomp's runtime/game.h, for port/netplay.cpp built into the Neo Geo Launcher.
#pragma once

#include <cstdint>
#include <cstdio>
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

struct Game {
    std::vector<Feature> features; // (none: nothing of the Neo Geo side's settings is shared as a feature)
    bool (*fighting)() = nullptr;
    int (*matchPlayers)() = nullptr;
    int (*matchOwner)(int side, int pick) = nullptr;
};
inline Game &TheGame() {
    static Game game;
    return game;
}
inline int FeatureValue(const char *) { return 0; }
inline int FeatureSetting(const char *) { return 0; }
inline void SetFeatureForNow(const char *, int) {}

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
