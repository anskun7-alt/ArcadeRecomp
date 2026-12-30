// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy
//
// Cadillacs and Dinosaurs: what the game's own sources add to the port (see PROGRESS.md): free play, cheats, the
// stage a game starts at, and straight to the title.
#include "dino.h"

namespace cps2recomp {

void RegisterBoard(); // board.cpp
void RegisterMusic(); // music.cpp
int ViewerEpisode(); // viewer.cpp
int ViewerCharacter();
void ViewerFrame(Machine &machine);
void RegisterModes(); // modes.cpp
bool ChoicesLeftOut();
void ModesBeforeFrame(Machine &machine);
void ModesFrame(Machine &machine);
void ModesState(Archive &ar);
void BoardFrame(Machine &machine);
void RegisterFour(); // four.cpp
void RegisterWide(); // widescreen.cpp
void WideFrame(Machine &machine);
void FourFrame(Machine &machine);
bool FourPlayers();
uint32_t FourthRecord();

namespace {
    using namespace dino;

    // 00A9F2: a game begins, its variables just cleared (the stage among them)
    bool GameBegins(M68K &) {
        if (ViewerEpisode() >= 0) {
            SetRam8(kStage, static_cast<uint8_t>(ViewerEpisode()));
            if (ViewerCharacter() >= 0) {
                SetRam8(Player(0) + kCharacter, static_cast<uint8_t>(ViewerCharacter()));
            }
            return false;
        }
        const int stage = ChoicesLeftOut() ? 0 : FeatureValue("start_stage");
        if (stage > 0 && stage < kStages) {
            SetRam8(kStage, static_cast<uint8_t>(stage));
        }
        return false;
    }

    // "Straight to the title": the board's start, its version and its warning, run unseen
    bool g_skipping = false, g_fast = false;
    int g_frames = 0;
    void TitleFrame(Machine &machine) {
        // (a mode of the menu started: its start is its own, and so is running unseen)
        if (ChoicesLeftOut()) {
            g_skipping = g_fast = false;
            return;
        }
        if (machine.frame <= 1 && !g_skipping) {
            g_skipping = FeatureOn("skip_intro");
            g_frames = 0;
        }
        if (g_skipping && (Ram8(kShow) >= kShowTitle || ++g_frames > 900)) {
            g_skipping = false;
        }
        if (g_skipping != g_fast) {
            g_fast = g_skipping;
            SetFastForward(g_fast);
        }
    }

    // The board's own free play: the free play bit of the settings' third byte (kSwitches, as the test menu's coin choice
    // FREE PLAY leaves it), which the game plays by (the players' screens say FREE PLAY, Start takes no credit). It is put
    // in at once, as the board's start would have it; off, the board's own is put back (the settings memory may still hold
    // the last free play the test menu saved, which the port has taken out of the coin mode but not out of this byte)
    void FreePlay(const Machine &machine) {
        if (machine.testSwitch) {
            return; // (the test menu shows and saves the board's own)
        }
        const uint8_t c = Ram8(kSwitches + 2);
        if (FeatureOn("free_play")) {
            SetRam8(kSwitches + 2, c | kFreePlayBit);
        } else if (BoardKeepsFreePlay() && (c & kFreePlayBit)) {
            SetRam8(kSwitches + 2, c & static_cast<uint8_t>(~kFreePlayBit));
        }
    }

    void Frame(Machine &machine) {
        BoardFrame(machine);
        FourFrame(machine);
        ModesFrame(machine);
        ViewerFrame(machine);
        if (ChoicesLeftOut()) {
            TitleFrame(machine);
            return; // (free play and the cheats are not the board's own game)
        }
        FreePlay(machine);
        for (int n = 0; n < (FourPlayers() ? kPlayers + 1 : kPlayers); n++) {
            const uint32_t p = n < kPlayers ? Player(n) : FourthRecord();
            if (Ram8(p + kInPlay) != 1) {
                continue;
            }
            const uint8_t health = Ram8(p + kHealth);
            if (FeatureOn("infinite_health") && health != 0 && health < kHealthFull) {
                SetRam8(p + kHealth, kHealthFull);
            }
            if (FeatureOn("infinite_lives") && Ram8(p + kLives) < 2) {
                SetRam8(p + kLives, 2);
            }
        }
        if (FeatureOn("infinite_time")) {
            SetRam8(kClockFrames, 0x32); // (the frame count never runs out, so the clock stands still)
        }
        TitleFrame(machine);
    }
} // namespace

void RegisterGame() {
    Game &game = TheGame();
    RegisterMusic();
    RegisterBoard();
    RegisterModes();
    RegisterFour();
    RegisterWide();
    game.features.push_back({"free_play", "Game", "Free play", "Start works without a coin.", kFeatureEnhanced});
    game.features.push_back({"skip_intro", "Game", "Straight to the title",
                             "Goes straight to the title when the game starts or resets.",
                             0});
    game.features.push_back({"start_stage", "Game", "Start at stage",
                             "A new game starts at the beginning of the stage chosen (the board starts at stage 1).", 0,
                             {"Stage 1", "Stage 2", "Stage 3", "Stage 4", "Stage 5", "Stage 6", "Stage 7", "Stage 8"}});
    game.features.push_back({"infinite_health", "Cheats", "Infinite health", "No player's health goes down."});
    game.features.push_back({"infinite_lives", "Cheats", "Infinite lives", "A player who goes down always has another life."});
    game.features.push_back({"infinite_time", "Cheats", "Infinite time", "The stage's clock stands still."});
    AddHook(At(0x00A9F2), "GameBegins", GameBegins);
    game.beforeFrame = [](Machine &machine) {
        ModesBeforeFrame(machine);
        WideFrame(machine);
    };
    game.frame = Frame;
    game.state = ModesState;
    OwnFeatures({"start_stage"});
}

} // namespace cps2recomp
