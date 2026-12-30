// ArcadeRecomp: stand-in for cps2recomp's port/port.h, for port/netplay.cpp built into the Neo Geo Launcher.
// The functions are in src/ngl_net.cpp.
#pragma once

#include "netplay.h"

#include "../runtime/game.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace port {

inline constexpr const char *kBesidePage = "Bezels and side art";

struct Movie {
    using Pads = std::array<uint16_t, cps2recomp::Machine::kMaxPlayers>;
    void RecordConfirmed(uint64_t, const Pads &) {}
};

struct Port {
    struct {
        std::string movieRecord;
    } opt;
    struct {
        std::vector<uint8_t> soundProgram, program, opcodes;
        bool patched = false;
        uint32_t patchedCrc = 0;
        std::string name, set;
    } roms;
    std::unique_ptr<cps2recomp::Machine> machine = std::make_unique<cps2recomp::Machine>();
    uint64_t frame = 0; // frames of the match run
    Movie recMovie;
    FILE *hashFile = nullptr;  // (tests: each confirmed frame's hash)
    FILE *padsFile = nullptr;  // (tests: each confirmed frame's controls, to play the match again offline)
    bool cameIn = false;
    bool onlineGameChanged = false;
    bool startedAtTitle = false;
    bool foreign = false; // (the next state put back is another machine's: ngl_net.cpp)
    bool soonShown = false; // (said by netplay.cpp for the wide picture of Capcom games; nobody asks here)

    struct ConfirmedFrame {
        const uint16_t *pads;
        const std::vector<uint8_t> &before;
        bool fighting, ran, changed, eventsAhead, hashed;
        uint32_t hash;
    };

    void Step(const uint16_t *players);
    void KeepState(std::vector<uint8_t> &data);
    void PutBackState(const std::vector<uint8_t> &data);
    uint32_t StateHash() const;
    void MatchConfirmed(const ConfirmedFrame &f);

    bool OnlineSkipIntro() { return false; }
    void OnlineOptionsBefore(uint64_t) {}
    void OnlineEvent(int, int, const std::string &, uint64_t) {}
    bool OnlinePausedAt(uint64_t) const { return false; }
    void MatchComing() {}
    void MatchSetRestarted() {}
    void MatchWon(int) {}
};

} // namespace port
