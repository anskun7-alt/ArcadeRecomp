// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// An online match from the side of the game that plays it (ag_online.cpp). The game cannot take a frame back, so it only
// runs a frame when every player's real controls of it are known. This player's go on their way some frames before
// (`lead`: from the ping, and one more when the game had to wait too often).
#include <SDL.h>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace ag::adhoc { class Stream; }
namespace ag::online {
struct Tape {
    int least = 0;                              // frames ahead that the player asked for (Input delay)
    int lead = 0, want = 2;
    uint64_t asked = 0, given = 0, waited = 0;  // frames of the game; those whose controls it has; how often it waited
    void hand(uint16_t own);                    // this player's controls, once for each frame the game comes to
    bool pump(std::string &why);                // again and again, a few times in a frame. false: the match is over
    bool next(uint16_t (&all)[4]);              // the controls of the next frame, once they are known
    void sum(uint64_t frame, uint32_t memory);  // of the game's memory: the two sides' are compared
    // before the first frame, for a console whose memory is filled by chance when it is switched on: the host's goes over
    void give(const std::vector<uint8_t> &start);
    bool take(std::vector<uint8_t> &start, std::string &why);   // (waits until it is there)
private:
    std::shared_ptr<ag::adhoc::Stream> line;
    void talk();
    std::deque<uint16_t> own;
    uint16_t last = 0;
    unsigned waits = 0;
    bool measured = false;
    Uint32 began = 0, asked_at = 0, given_at = 0, told = 0;
};
// controls that a program makes up, always the same for a seed (ag_pads.h, Cabinet): a coin and a start, then anything
struct Hands {
    explicit Hands(uint32_t seed) : x(seed * 2654435761u + 1) {}
    uint16_t at(int player, uint64_t frame);
private:
    uint32_t x, held = 0;
    uint32_t any(uint32_t n) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x % n; }
};
}
