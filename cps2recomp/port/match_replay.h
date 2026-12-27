// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// Match replays (taken from sf3comp's cps3recomp/port/replay.h, and grown into a viewer): every match is kept as a
// small file (the game as the match began, as a save state, and what each player held on every frame after) and
// played back from the in-game menu's Replays tab. The game runs again from that state with those controls, so the
// replay is the match itself, with everything the port can draw over a running game: the training readouts (hit
// boxes, input display, frame data, the frame meter, the combo readout), each switched on for replays by itself on the
// Replays tab.
//
// While one plays, the player's controls work the viewer (the bar at the bottom says how): stop and go on, a frame on
// and a frame back, rewind and fast forward while held, slow motion, the round before and after, a loop between two
// marks, the readouts switched on and off, and taking over a side: player 1 with Start, player 2 with Coin (or the
// second player's own Start), against what the other side did in the match. The restart key then goes back to the
// moment the side was taken, to try again. The mouse works the bar too: its buttons, the timeline clicked or dragged,
// the picture to stop and play, the wheel a frame back and on.
//
// A match (Game::fighting says when a round is fought) begins with its first round and ends a while after its last;
// online, a first-to set is kept whole instead (its quiet moments too, between its matches), ended once it is won, with
// its score (port/first_to.h's, the matches won as it counted them), which the replay shows along the top as online play does;
// offline, the frames are the port's own (Port::RunFrame), online the frames both sides have the real controls for
// (Netplay), from the state the match starts with on both. A replay is of the build that made it: a state is only
// this build's (the version and the state's version are kept, and another's is not played), and a hash of the game
// every few seconds says if a replay goes another way than the match did.
#pragma once

#include "replay_head.h"
#include "rewind.h"

#include <array>
#include <cstdint>
#include <future>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace port {

// The menu's tab and its page of the viewer's switches
constexpr const char *kReplays = "Replays";
constexpr const char *kReplayViewer = "Replay viewer";
// The training readouts that only show things, which the Replay viewer page has a switch of its own for
// ("replay_" and the readout's name)
extern const char *const kReplayShown[9];
// This build's version (port/netplay.cpp's, the one file given it): a replay is only its own version's
std::string BuildVersion();
// What is played, as online play and match replays know it: the game (its id and name), or a patched set of it (the
// set's name, and its own: game.cfg's patched sets, RomSet::patched), which plays only with itself
const std::string &PlayedId();
const std::string &PlayedName();

struct MatchReplay {
    using Pads = std::array<uint16_t, 4>;
    static constexpr int kMost = 60;            // files kept (the oldest go)
    static constexpr uint32_t kQuiet = 900;     // frames with no round fought after which a match is over
    static constexpr uint32_t kTail = 240;      // ... and how many of them are kept
    static constexpr uint32_t kLeast = 600;     // a match of fewer fought frames is not kept (nor one with next to no input)
    static constexpr uint32_t kLongest = 60 * 60 * 40;
    static constexpr uint32_t kLongestSet = 60 * 60 * 90; // (an online set is one file, until it is won: this long at most)
    static constexpr uint32_t kHashEvery = 300;
    static constexpr uint32_t kKeepEvery = 240; // (playing: a state kept this often, packed, to go back to from anywhere)
    static constexpr size_t kRingMost = 900, kRingMostBytes = size_t{160} << 20; // (... and every frame's, the last 15 s)
    static constexpr int kJump = 300;           // frames a jump goes (the round before, with none known)
    static constexpr double kSeekMs = 22;       // time a tick may spend running frames unseen, on the way to a place
    static constexpr int kFastForward = 4;      // frames a tick while fast forward is held
    static constexpr int kRewindFrames = 2;     // ... and back, while rewind is held
    static constexpr int kHoldTicks = 16;       // a direction held this long, stopped, steps frame after frame
    static constexpr uint64_t kBarTicks = 240;  // the bar stays this long after the last press, while it plays

    struct Data : ReplayHead {
        std::vector<uint8_t> state;
        std::map<uint32_t, Pads> changes;    // what the players held from each frame it changed at
        std::map<uint32_t, uint32_t> hashes; // the game after so many frames
    };
    // A file, as the menu lists it
    struct Entry {
        std::string path, title, detail;
        bool playable = false;
    };

    std::string folder; // where they are kept (the player's folder's replays/; "": nowhere)

    // --- a match being kept ---
    bool recording = false, wasFighting = false, madeFighting = false;
    Data made;
    uint32_t lastFought = 0;
    Pads lastHeld{};
    int wonNow = -1; // (online: a match the set counted on the confirmed frame being kept, Port::MatchWon)

    // --- a replay being played ---
    bool playing = false;
    std::string path;
    Data play;
    uint32_t at = 0; // frames of it run
    Pads now{};      // what its players hold at `at`
    // A side taken over: by whose controls (-1: not taken; 0 or 1, the pad)
    int takenBy[2] = {-1, -1};
    bool startHeld[2] = {false, false}; // (the button that took it, still held: not the game's)
    bool Taken(int side) const {
        return takenBy[side] >= 0;
    }
    bool anyTaken() const {
        return Taken(0) || Taken(1);
    }
    std::vector<uint8_t> takenState; // the game as the first side was taken (the restart key goes back to it)
    uint32_t takenAt = 0;
    Pads takenNow{};
    int retries = 0;
    // Going about in it
    int64_t skip = 0;       // frames to run unseen, on the way to a place
    bool toRound = false;   // (... or until the next round begins, after toRoundFrom)
    uint32_t toRoundFrom = 0;
    int64_t pendingSeek = -1; // (the loop's way back, done at the next tick)
    int pendingBack = 0, pendingRun = 0; // (stopped: frames back and on asked for)
    bool outOfStep = false; // a hash was not the match's
    bool over = false;      // its last frame has been played
    int slow = 1;           // a frame every `slow` ticks (1, 2, 4)
    bool fastHeld = false, rewindHeld = false;
    int heldTicks[2] = {}; // (stopped: how long left and right have been held)
    int64_t loopFrom = -1, loopTo = -1; // the loop's marks (-1: none)
    bool barHidden = false;
    uint64_t barUntil = 0;  // the tick the bar is shown until (while it plays)
    std::string note;       // a word about the last thing done ("HIT BOXES ON"), until noteUntil
    uint64_t noteUntil = 0;
    uint16_t lastPads[2] = {0xFFFF, 0xFFFF}; // (the controls' edges)
    // The mouse (Port::MatchMouse): what the bar's places do when clicked, where MatchBar last drew them, in the
    // picture's pixels
    enum class Mouse { Move, Down, Up, Wheel };
    enum class Click { None, Timeline, RoundStart, Back, Play, On, NextRound, Slow, Loop, Boxes, Inputs, Data, TakeP1, TakeP2, StopPlaying, Reset, Menu };
    struct Zone {
        float x, y, w, h;
        Click click;
    };
    mutable std::vector<Zone> zones;
    mutable int reach = 0; // (ArcadeRecomp: how far up from the bottom of the picture the bar is, in its lines, while it is shown there)
    mutable float timelineLeft = 0, timelineAcross = 0;
    float mouseX = -1, mouseY = -1;
    uint64_t mouseUntil = 0;                  // (the tick what is under it is lit until: moved lately)
    uint16_t mouseHeld = 0, mousePressed = 0; // (the bar's button held with it, as its control; those pressed since the last tick)
    bool dragging = false, dragPaused = false; // (the timeline held; whether the replay was stopped before)
    int64_t dragTo = -1, dragAt = -1;          // (the frame to go to, at the next tick, and the last one asked for)
    uint64_t playTicks = 0;
    bool fightingNow = false; // (Game::fighting as the last frame left it: rounds found as they play)
    // (the game and the features as they were before it, for when it is stopped)
    std::vector<uint8_t> ownState;
    std::map<std::string, int> ownFeatures;
    // (states kept on the way, to go back to: packed on another thread)
    struct Kept {
        std::vector<uint8_t> packed;
        size_t size = 0;
        Pads now{};
    };
    std::map<uint32_t, std::shared_future<Kept>> kept;
    // (and every frame's lately, as the differences from one to the next: for a frame back, and rewind)
    StateRing ring;

    static bool Write(const std::string &path, const Data &data);
    // (headOnly: all but the state and the controls, for the list)
    static bool Read(const std::string &path, Data &data, bool headOnly, std::string &error);
    static std::vector<Entry> List(const std::string &folder);
    static std::string Length(uint32_t frames); // "1:35"
};

} // namespace port
