// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// Shared between the port's entry point (main.cpp) and its window (frontend_sdl.cpp).
#pragma once

#include "../machine/machine.h"
#include "auto_ahead.h"
#include "bezel.h"
#include "early_frame.h"
#include "match_replay.h"
#include "menu.h"
#include "movie.h"
#include "netplay.h"
#include "over_game.h"
#include "present.h"
#include "rewind.h"
#include "run_timer.h"
#include "scene.h"
#include "art_scan.h"
#include "side_art.h"
#include "gpu_picture.h"
#include "soundtrack.h"
#include "video_record.h"
#include "zoom.h"
#include "../recomp-common/scene_page.h"
#include "../runtime/score_table.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <future>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace ag::lobby {
struct View;
struct Choice;
}

namespace port {

// One online fighter-pick row. Netplay::Run orders a frame's events by sender, then OnlineEvent reads each
// sender's comma-separated commands in order. A replay can already have later picks in this history.
struct OnlinePickHistory {
    using Position = std::tuple<uint64_t, int, size_t>; // frame, sender, command byte offset
    explicit OnlinePickHistory(int initial) : base(initial) {}
    void Record(Position at, int value) { picks[at] = value; }
    int Before(Position at) const {
        const auto next = picks.lower_bound(at);
        return next == picks.begin() ? base : std::prev(next)->second;
    }
private:
    int base;
    std::map<Position, int> picks;
};

struct Options {
    std::string romPath = "rom";
    std::string patchedSet; // --patched: the patched set to play, whatever else is beside it; "none": never one; "": any
    std::string romSet;        // --rom-set: which of the game's sets to play of those there (its own or an other_set; "": the one romPath gives)
    std::string extraRomPath;  // --rom2: the extra set (game.cfg's extra_set), if the game has one (default: beside --rom)
    std::map<std::string, std::string> guestRomPaths; // --guest ID=PATH: the sets of the games game.cfg's guests names (default: beside --rom)
    std::string eepromPath;    // the board's settings memory (created when missing)
    std::string moviePlay;     // input movie to replay
    std::string movieRecord;   // input movie to write
    std::string matchPlay;     // --match-replay FILE: a match replay (match_replay.h) played from the first frame
    std::string shotPrefix;    // PNG prefix for --shot-every
    std::string hashLog;       // per-frame state hash log
    std::string recordEntries; // entries file to add to (tools/recomp.py reads it)
    std::string dumpProgram;   // write the deciphered program here and stop
    std::string audioDump;     // WAV file of the sound (headless)
    std::string videoOut;      // --record-video FILE.mp4: the whole run recorded as a video (video_record.h), as the Video page's Record video does
    bool exportVideo = false;  // --export-video FILE.mp4 (with --match-replay): the replay as a video, the game's picture alone, then the end
    std::string soundtrack;    // --soundtrack DIR: the custom soundtrack's folder (soundtrack.h; default: beside settings.ini)
    std::string soundtrackDump; // --soundtrack-dump FILE: WAV file of what the custom soundtrack plays (headless)
    std::string settingsPath;  // settings.ini with the player's feature choices
    std::string features;      // --features A,B,-C
    std::string menuTest;      // --menu FRAME:KEYS[:shot.png]
    uint64_t menuClose = 0;    // --menu-close FRAME: online, the match's menu closed at that frame (as Esc does)
    std::string keys;          // --keys TICK:KEY,TICK:KEY...
    std::vector<std::string> dumpRam; // --dump-ram FRAME:file (as many as given)
    std::string poke;                 // --poke ADDR=BYTE,...
    uint32_t watchLow = 1, watchHigh = 0; // --watch-writes LOW[-HIGH]
    std::string trace;         // --trace LOW-HIGH:file
    std::string layerLog;      // --layer-log FROM:ADDR:file
    bool checkRewrites = false, noRewrites = false;
    std::string cpu;           // native | blocks | interp | check (default: native when there is translated code)
    std::string sound;         // driver | z80 | check (default: driver when the game's sound program is a known one)
    std::string video;         // board | check (docs/NATIVE_VIDEO.md; default: board)
    std::string stateSave, stateLoad; // FRAME:path
    bool goOn = false;                // --continue
    uint64_t frames = 0;       // stop after this many (0: run on)
    uint64_t shotEvery = 0;
    uint64_t shotsFrom = 0; // --shots-from F: --shot-every's pictures from frame F only
    uint64_t autoSeed = 0;     // --auto: made-up input from this seed
    uint64_t soundTest = 0;    // --sound-test SEED[:EVERY]: every song and command sent to the sound side
    unsigned musicTest = 0;    // --music-test FRAMES: each piece of music on the board in turn
    unsigned soundTestEvery = 30;
    uint64_t autoFrom = 0;     // ... from this frame on
    int autoPlayers = 2;       // ... for this many players
    uint64_t testFrom = 0, testTo = 0; // --test-switch FROM:TO: the operator's test switch held over these frames
    bool autoPlay = false;
    bool headless = false, mute = false, unthrottled = false, fullscreen = false, stats = false;
    bool hashPicture = false; // --hash-log hashes the picture only
    bool hashNoPicture = false; // --hash-no-picture: the state hash without the picture
    bool hashNoSound = false;   // --hash-no-sound: ... without the sound side (as online play's)
    bool hashGame = false;     // --hash-game: the state hash without the Z80 and its own memory (to compare --sound driver and z80)
    int cpuSpeed = 1;         // --cpu-speed
    int cpuClock = 0;         // --cpu-clock (0: game.cfg's)
    std::string ramLog;       // --ram-log
    std::string renderer;     // --renderer sdl|gpu (gpu unless said)
    std::string shader;       // --shader FILE.slangp: that shader preset, whatever the Display page's Shader says (shading.h)
    std::string presentTest;  // --present-test FILE.png: the last picture drawn by the GPU path with no window
    int presentWidth = 0, presentHeight = 0; // --present-size WxH: the window it is drawn in
    uint64_t presentEvery = 0;  // --present-every N:PREFIX: ... every N frames (the zoom followed every frame)
    std::string presentPrefix;
    int scale = 0;            // --scale: the window this many times the board's lines (0: the Display page's)
    int zoom = 0, zoomPlayer = 0; // --zoom SIZE:PLAYER: the camera's zoom from the start (zoom.h; SIZE 0-4, PLAYER 1 or 2, 3 both)
    uint64_t rollbackTest = 0;  // --rollback-test SEED: each frame run as online play's rollback would (RollbackTest)
    bool earlyTest = false;     // --early-test: what is pressed together first run with a part of it (EarlyAmend)
    bool online = false;        // --host or --join: online play (netplay.h), as `net` says
    Netplay::Settings net;
    bool netSpectatorsRequested = false; // explicit --net-spectators, independent of any previous menu-hosted match
    int netDelayOverride = -1; // --net-delay overrides the saved host preference, including when explicitly zero
    int launcherNetDelay = -1; // the launcher's global Online setting, below an explicit per-game choice
    std::string netSay;         // --net-say [FRAME:]TEXT: (tests) the line said in the chat at FRAME of the match (120)
    uint64_t netSayAt = 120;
    // --net-command FRAME:TEXT, again for more: (tests) an event this side makes at FRAME of the match (Netplay::Command:
    // "mode=1:7" the ball battle with seed 7, "court_one=3" a fighter)
    std::vector<std::pair<uint64_t, std::string>> netCommands;
    std::string netTyping;      // --net-typing TEXT: (pictures) a line shown as being typed, all through the match
    std::string sideArtOut;     // --make-side-art FOLDER: the run through game.cfg's side art moments, headless (side_art.h)
    bool sideArtHere = false;   // --make-side-art-here: the launcher's Make side art, into the saves folder's side-art/
    std::string artScanOut;     // --art-scan FOLDER: the run unseen, its candidate illustrations picked and written (art_scan.h)
    int sideArtRun = -1;        // --side-art-run N: only the moments of that run of theirs (side_art.h, SideArtPlan::Runs)
    std::string self;           // this program, as it was started (Side art runs it again: side_art.h)
    std::vector<std::string> romArgs; // the ROM sets' arguments as given (--rom, --rom2, --guest: Side art's run is given them)
};

// --rollback-test: what online play's rollback does to the game (issue #70), with no network. Player 1's controls
// are this side's; the others' come from the other side late, by a lag that changes at random (0 to kMostLag
// frames). Until they come they are guessed (as last known: what rollback sessions guess), and when they come
// and a guess was wrong, the machine and the game's sources are put back to that frame and the frames since are
// run again. A run with it must go exactly as one without (--hash-log the same on every frame): anything the
// game keeps outside its save state, or that a frame run twice does twice, shows up as a difference.
struct RollbackTest {
    static constexpr int kMostLag = 8;
    static constexpr int kKept = 16; // (frames kept: more than the most a rollback goes back)
    struct Kept {
        std::vector<uint8_t> state; // the machine and the game's sources before the frame
        size_t sound = 0;           // the machine's sound before it
        Movie::Pads used{}, real{}; // the controls it was run with, and the real ones
        uint32_t hash = 0;          // (--hash-log: the state after it, as last run)
    };
    std::array<Kept, kKept> kept;
    uint64_t random = 0;
    uint64_t confirmed = 0; // the frames before this have had the others' real controls
    int lag = 0;
    uint64_t rollbacks = 0, rerun = 0, most = 0; // (for the report at the end)
    // (and what it cost: the frames, the keeping and the putting back, in seconds and how many)
    double stepTime = 0, keepTime = 0, putBackTime = 0;
    std::vector<float> frameTimes; // (each frame's, its rollback's frames and keeping included)
    uint64_t steps = 0, keeps = 0, putBacks = 0;
    size_t stateSize = 0;
};

struct Port {
    Options opt;
    cps2recomp::RomSet roms;
    cps2recomp::RomSet extraRoms; // (game.cfg's extra_set: another set the game reads, if it has one)
    std::unique_ptr<cps2recomp::Machine> machine;
    uint64_t frame = 0;       // frames run
    uint16_t pad[cps2recomp::Machine::kMaxPlayers] = {}; // what the players hold (cps2recomp::Button bits), set by the window
    bool service = false, test = false;
    Movie playMovie, recMovie;
    uint64_t movieNext = 0; // (the frame the movie played last was before)
    uint16_t lastRecorded[cps2recomp::Machine::kMaxPlayers] = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    FILE *hashFile = nullptr;
    uint64_t autoState = 0;
    uint16_t autoPad[cps2recomp::Machine::kMaxPlayers] = {};
    Menu menu;
    // Stopping, slowing and speeding up the game: a tick is one picture of the screen; the game runs a frame in
    // every tick, or so many frames in so many ticks (menu.GameRate()), or while stopped only when asked to step
    uint64_t tick = 0;
    int owed = 0;         // the game's frames due, in ticks of the rate (whole frames run at once)
    bool paused = false;
    int steps = 0;        // frames to go on by while stopped
    bool buttonSetupAsked = false; // (the menu's Set up buttons: frontend_sdl.cpp opens it over the menu, recomp-common's button_panel.h)
    // (online: that panel drawn over the game in place of the match's menu, if it is open: frontend_sdl.cpp's)
    std::function<bool(uint32_t *pixels, int w, int h)> onlinePanel = [](uint32_t *, int, int) { return false; };
    bool crtPictureAsked = false; // (the menu's CRT picture: frontend_sdl.cpp opens it, recomp-common's crt_picture.h)
    // In a Multi game run (runtime/game.h, MultiGame): held, the game runs kHurry frames a tick, unheard
    static constexpr int kHurry = 4;
    bool hurry = false;
    // The speed is said at the bottom for a while after it changes (as the zoom's label), not all the while it is not
    // full: the rate said last, and the screen's ticks it is said for yet
    static constexpr int kSpeedTicks = 150; // (two and a half seconds)
    Menu::Rate saidRate{1, 1};
    int speedTicks = 0;
    // F12 (issue #31): the picture as shown, readout and all (not the zoom's), saved as a PNG in the player's folder's
    // screenshots/; where it went is said at the bottom for a while
    bool Screenshot();
    // The picture as it is, for the launcher's tile of the game (picture.png in the game's folder): on quitting
    void KeepPicture();
    void KeepProgress();
    // A line at the bottom for a moment
    void Say(const std::string &what) {
        shotSaid = what;
        shotTicks = kSpeedTicks;
    }
    std::vector<uint8_t> eepromKept; // the settings memory as last written
    std::string shotSaid;
    int shotTicks = 0;
    // The Display page's Side art (side_art.h): the game's own pictures beside the picture. --make-side-art's run: the
    // moments' plan, the frames they are at (to the moment's number) and the pictures written
    SideArtPlan sideArtPlan;
    std::multimap<uint64_t, size_t> sideArtAt;
    size_t sideArtSaved = 0;
    std::unique_ptr<ArtScan> artScan; // (--art-scan: looked at every few frames, in the frame hook)
    // ... and while it is on: its pictures, made only by the launcher, and the folder
    SideArt sideArt;
    bool sideArtTried = false, sideArtNoCover = false; // (looked for; said that the game has no cover)
    static const char *SideArtLines(); // (game.cfg's side_art lines; "": the game has no pictures, only its cover)
    std::string SideArtFolder() const; // (side-art/ beside the saves)
    std::string BezelFolder() const;   // (Your own bezel's, bezel.h: bezels/ beside settings.ini; "": no settings)
    void SideArtFrame();               // (a picture's time, with Side art on: loaded, chosen; frontend_sdl.cpp)
    // The scene export (scene.h, issue #366): Shift+F12 or the Scene export page's Save scene, the picture and each of the
    // board's layers by itself, in the player's folder's exports/scenes/; Ctrl+F12 or Record clip, the same for each frame
    // of a few seconds (again: stopped there)
    SceneExport scene;
    void SaveScene();
    void SceneClip();
    // Those saved, on the menu's Saved scenes page (SceneMenuRows, before it opens); one chosen is put in a page with the
    // scene viewer on a thread (OpenScene; recomp-common's scene_page.h), and true with the page's path once, when it is
    // there for the browser (SceneOpened; what went wrong is the menu's note)
    std::vector<recomp::scenes::Saved> sceneList;
    struct ScenePage {
        std::filesystem::path page;
        std::string why;
    };
    std::future<ScenePage> scenePage;
    void SceneMenuRows();
    void OpenScene(size_t which);
    bool SceneOpened(std::string &page);
    // The video recording (video_record.h, issue #376): Alt+F12 or the Video page's Record video, what is played and
    // heard as an MP4 in the player's folder's videos/, until either again; or --record-video's file, the whole run
    VideoRecorder recorder;
    uint64_t videoFrame = 0; // (the frame the last picture handed to it was of)
    arcaderecomp::OverGame videoWords; // (what is written over them)
    void Film(VideoRecorder &video, arcaderecomp::OverGame &over, int frames, bool overlays);
    bool shooting = false;   // (a screenshot being taken: the window's line about the recording not in it)
    void RecordVideo();      // (starts or stops)
    bool StartVideo(const std::string &path);
    bool StopVideo(); // (false: there was one, and it could not all be written)
    // Each frame run while recording: its sound (the game's, as heard; and the custom soundtrack's, at its rate) and the
    // picture as screenshots take it, without the port's notices at the bottom
    void VideoFrame(const int16_t *sound, size_t soundFrames, const float *music, size_t musicFrames, int musicRate);
    // The instant replay (video_record.h): the last seconds of play (the Video page's Replay length) kept as states a
    // second apart and every frame's controls; Save replay (Alt+Shift+F12) plays them again into a video, a few frames
    // in each tick beside the game, which goes on as it does. At each kept state the replay is put back to it, so that
    // whatever a frame run again does differently (a save state loaded, the board reset) lasts a second at most.
    struct Replay {
        struct Kept {
            uint64_t frame = 0;         // (the state before this frame ran)
            std::vector<uint8_t> state;
        };
        struct Input {
            uint16_t players[cps2recomp::Machine::kMaxPlayers] = {};
            bool service = false, test = false;
        };
        std::deque<Kept> kept;          // (the oldest first)
        std::deque<Input> inputs;       // (every frame's since the oldest kept)
        uint64_t inputsFrom = 0;        // (the frame inputs.front() is of)
        // Being made: the states and controls taken when it was asked for, the replay's own machine and game as a
        // state between ticks, its next frame and the frame it ends before
        bool making = false;
        std::deque<Kept> from;
        std::vector<Input> made;
        uint64_t madeFrom = 0, at = 0, end = 0;
        std::vector<uint8_t> state;
        VideoRecorder recorder;
        arcaderecomp::OverGame words;
    } replay;
    void ReplayKeep(const uint16_t *pressed); // (each frame, before it runs)
    void SaveReplay();
    void ReplayMake();                        // (each tick: frames of the replay being made)
    // Rewind and the practice point (docs/PRACTICE.md), the Game page's switches, never online. Rewind: while
    // rewindHeld (R, or a gamepad's left trigger, held), a kept state back each tick, three frames, shown and unheard;
    // let go, the game plays on from there. The states are kept every kRewindEvery frames before they run, for about
    // half a minute (rewind.h). The practice point: ']' (a gamepad's left shoulder held) keeps the game as it is; then
    // Backspace (the shoulder tapped) puts it back, and Backslash (the shoulder with the left trigger held) shows the
    // last attempt from it again, the controls as they were pressed, until a button is pressed.
    static constexpr int kRewindEvery = 3;
    static constexpr size_t kRewindMost = 600, kRewindMostBytes = size_t{256} << 20;
    struct Rewind {
        StateRing ring;
        bool was = false;    // (rewinding the tick before)
        int ticks = 0;       // (how long it has been held, for the notice)
    } rewind;
    bool rewindHeld = false; // (set by the window each tick; tests: 'w' switches it)
    // The ranking kept (runtime/score_table.h, game.cfg's score_table): scores.bin beside the EEPROM's file. Only in
    // the player's own play: never online, in a match replay, a movie or a test of rollback (ScoresOn); a score made
    // with a cheat on or in one of the port's modes is not kept (ScoresFair)
    cps2recomp::ScoreTable scores;
    std::string scoresPath;
    bool scoresWereOn = true;
    bool ScoresOn() const;
    bool ScoresFair() const;
    void SaveScores(bool atEnd);
    void ScoresPutOver(); // (after a state put back that the player chose: a save state, rewind, the practice point)
    bool RewindOn() const;
    void RewindKeep(const uint16_t *pressed); // (each frame, before it runs)
    bool RewindTick();                        // (a tick while held: false if there was nothing to go back to)
    struct Practice {
        std::vector<uint8_t> state; // (none: no point set)
        uint64_t frame = 0;
        std::vector<StateRing::Input> attempt, last, replay; // (since the point; the attempt before; being replayed)
        bool replaying = false;
        size_t replayAt = 0;
        uint16_t heldAtReplay[cps2recomp::Machine::kMaxPlayers] = {};
    } practice;
    bool PracticeOn() const;
    void PracticeSet();
    bool PracticeBack();   // (false: no point set)
    bool PracticeReplay(); // (false: no point set)
    void PracticeInput(uint16_t *pressed); // (each frame, before it runs: the replay's controls, and the attempt kept)
    void Said(const char *what);           // (a few seconds at the bottom of the picture)
    // The stage viewer's Save whole stage (fight/alternative.h, StageSweep): its frames stitched (scene.h), each frame
    StageStitch stageStitch;
    void StageSweepFrame();
    // One tick; true if the game ran (so that there is a new picture and sound)
    bool Tick();
    // The keys that work while playing: 'p' stops and starts, 'o' goes on by a frame, '-' and '=' change the
    // speed, 'k' does the game's command with the key `n` (runtime/game.h, kKeyRestart...), 'n' asks a
    // Multi game run for its next game ('h': its fast forward on and off, for tests; 'z' the zoom pressed for player
    // `n` + 1, 'm' its camera moved a step, `n` 1-4 left, right, up, down, for tests; 'r' Reset game, F3: online for
    // both players)
    void Key(char key, unsigned n = 0);
    void RunCommand(size_t index);
    // (rapid fire: how long each player has held each button)
    uint32_t rapidHeld[cps2recomp::Machine::kMaxPlayers][16] = {};
    void RapidFire();
    int coinFrames = 0;   // frames left of the menu's coin
    int start2Frames = 0; // ... and of its press of player 2's Start
    int testFrames = 0;   // ... and of its press of the test switch

    // What the menu asked for (it is closed if that went well)
    void MenuAct(Menu::Action action);
    bool quit = false; // the player chose the menu's "Quit game": the frontend stops
    bool exportDone = false; // --export-video: the replay has played to its end (the video is then kept)
    // The game's picture at the size the menu is drawn at (4:3, three times the lines)
    // (`wantWidth` x `wantHeight` given: that size instead, the screen's own pixels where the picture is shown on a small
    // screen or an arcade monitor, so that the menu's letters are drawn on them and not shrunk)
    void MenuPicture(std::vector<uint32_t> &pixels, uint32_t &width, uint32_t &height, int wantWidth = 0, int wantHeight = 0) const;
    // The picture with the readout over it (runtime/game.h, SetHud), as the window and screenshots show it; and
    // where on it the readout's panels went (none: not asked)
    // (`over`: drawn over a picture all of `base` instead of the game's: for the readouts alone, Readouts)
    // (`notices`: the port's lines at the bottom too, as the window has them: the speed, the zoom, a screenshot saved...)
    // (`words`: what is written too, not only the boxes; the window has the words over the picture instead: Words)
    void Shown(std::vector<uint32_t> &pixels, std::vector<SDL_Rect> *panels = nullptr, bool over = false, uint32_t base = 0,
               bool boxes = true, bool notices = true, bool words = true) const;
    // Draw the game's readouts, then the notices and online overlays on either the board or the framed court.
    void Overlays(const arcaderecomp::Ink &ink, std::vector<SDL_Rect> *panels, bool notices, bool waiting) const;
    void Written(uint32_t *px, int W, int H, std::vector<SDL_Rect> *panels, bool notices, bool waiting) const;
    // (ArcadeRecomp: all that is written over the game in the window, in the launcher's font on the window's own pixels:
    // over_game.h, begun for the window and where the picture is in it. wordsApart: the frontend does that, so that the
    // picture it gets, Windowed's, is without them)
    void Words(arcaderecomp::OverGame &over, bool notices = true) const;
    bool wordsApart = false;
    // The readouts alone (all Shown draws over the game's picture), for the GPU's picture (gpu_picture.h): red, green,
    // blue, alpha bytes, the colours times the alpha; from Shown over black and over white, whose difference is what
    // the readouts leave of what is under them
    void Readouts(std::vector<uint32_t> &rgba, std::vector<SDL_Rect> *panels = nullptr, bool words = true) const;
    // The camera's zoom (zoom.h), the window's: a gamepad's left stick held and a shoulder pressed
    Zoom zoom;
    // The picture for the window, a step of the zoom on: as Shown, or zoomed (true), as `zoomed` says (present.h)
    // (`readouts`: the readouts alone, as Readouts, and not stacked when zoomed: the GPU's picture stacks them)
    bool Windowed(std::vector<uint32_t> &pixels, Zoomed &zoomed, bool readouts = false);
    // A mode that frames a picture wider than it is shown (Game::framedColumns): the columns of the shape shown (0: none),
    // and the picture made through its camera, at three times that shape's size (Windowed, with `zoomed`'s size)
    int FramedColumns() const;
    void Framed(std::vector<uint32_t> &pixels, Zoomed &zoomed);
    struct FrameCamera {
        float x = 0, y = 0, size = 0; // (the view's middle in the picture, and its size against the shape's)
        bool settled = false;
    } frameCamera;
    std::vector<uint32_t> framedFight, framedLaid, framedWhite; // (Framed's, kept from frame to frame)
    std::vector<int> framedColumnOf;
    // The picture drawn on the GPU from the native records (--video gpu: docs/NATIVE_VIDEO.md), when the window's
    // presenter draws with SDL_GPU
    GpuPicture gpuPicture;
    bool gpuWanted = false;
    // (the guests' boards', whose stages the game's objects are drawn over: runtime/guest.h; their sets' graphics)
    struct GuestPicture {
        std::unique_ptr<GpuPicture> picture;
        const cps2recomp::RomSet *roms = nullptr;
    };
    std::vector<GuestPicture> guestPictures;
    // How many pixels a line of it has (the machine's picture: wider when the game's sources ask)
    int ShownWidth() const {
        return machine->PictureWidth();
    }
    std::string StatePath(int slot) const;
    static uint32_t StateVersion(); // (a state's, as this build writes it)
    uint32_t GameHash();            // (StateHash of the game alone: not the picture, nor the sound side)
    // Match replays (match_replay.h): a match kept as it is played (MatchBefore and MatchAfter around each of the port's
    // own frames; online, MatchConfirmed for each frame that has both sides' real
    // controls), ended and written (MatchEnd); one played back (MatchPlay; MatchBefore then gives the frame its
    // controls), gone about in (MatchTick each tick, with MatchControls: the player's presses; MatchSeek, MatchBack),
    // a side taken over (MatchTake; MatchRetry for the restart key, MatchWatch back to watching) and stopped
    // (MatchStop: the player's own game back as it was, or not). MatchBar draws the bar at the bottom.
    MatchReplay matches;
    std::string caption; // (tests: --keys T, a line at the top of the picture for videos of features)
    std::vector<MatchReplay::Entry> matchList; // (as the menu last listed them)
    // (online: a frame that has every player's real controls, as Netplay::Run last ran it)
    struct ConfirmedFrame {
        const uint16_t *pads;
        const std::vector<uint8_t> &before; // (the game before it: KeepState's)
        bool fighting, ran, changed, eventsAhead, hashed;
        uint32_t hash; // (the game after it, if `hashed`)
    };
    bool onlineGameChanged = false; // (OnlineEvent: the event changed the game itself, which a replay's controls don't have)
    void MatchBegin(const std::vector<uint8_t> *from = nullptr); // (from: the state it begins with, online; else the game now)
    void MatchFrame(const uint16_t *pressed, bool fighting);     // (a frame of it: its controls, and the round's marks)
    bool MatchRanOut() const;
    void MatchSetRestarted();
    void MatchEnd(bool keep = true);
    void MatchConfirmed(const ConfirmedFrame &f);
    void MatchBefore(uint16_t *pressed);
    void MatchAfter();
    void MatchAmend(const uint16_t *pressed);
    bool MatchPlay(const std::string &path, std::string &error);
    void MatchStop(bool putBack);
    void MatchSeek(int64_t to, bool afresh = false); // (afresh: from a kept state, even going on)
    bool MatchBack(int frames);
    bool MatchRetry();
    bool MatchWatch();
    void MatchTake(int side, int by, uint16_t button);
    void MatchSwitch(std::initializer_list<const char *> shown, const char *what);
    void MatchControls();
    int MatchTick();
    void MatchBar(const arcaderecomp::Ink &ink) const;
    void MatchZone(const arcaderecomp::Ink &ink, float x, float y, float w, float h, MatchReplay::Click click) const;
    MatchReplay::Click MatchUnder(float x, float y) const; // (what a click there does)
    int64_t MatchTimeAt(float x) const;                    // (the frame at that place on the timeline)
    bool MatchMouse(MatchReplay::Mouse what, float x, float y, int wheel = 0); // (true: the in-game menu asked for)
    void MatchMenuRows(); // (before the menu opens: its Replays tab's rows)
    int MatchMenuAct(int code, std::string &error); // (one of them chosen: 1 the menu is to close, 2 back a page)
    std::string PlayerFolder() const; // (the one settings.ini and the saves are in, with a slash; "" if none)

    bool Init(std::string &error);
    // The custom soundtrack (soundtrack.h): its files, played while the port's custom_soundtrack feature is on
    SoundtrackPlayer soundtrack;
    bool soundtrackOn = false;
    int soundtrackValue = 0; // (the feature's choice: 1 on, 2 on with the playlist shuffled)
    std::string SoundtrackFolder() const;
    // The shader preset to draw with (shading.h): --shader's, or the Display page's Shader's; "" for none
    std::string ShaderPreset() const;
    void SoundtrackFollow(); // (each frame: the feature switched on or off in the menu)
    // One frame: input (window, movie or made up), the machine, the per-frame outputs
    void RunFrame();
    // The frame itself, with these controls: what makes the next frame from the last (all that online play runs
    // again in a rollback)
    void Step(const uint16_t *players);
    // The machine and the game's sources, kept in memory and put back (run-ahead's and rollback's)
    void KeepState(std::vector<uint8_t> &data);
    void PutBackState(const std::vector<uint8_t> &data);
    // Early frame (early_frame.h): a frame that a press started, kept so that it can be run again with what
    // comes before the board would have read the controls
    struct Early {
        bool started = false; // (set by the window: the frame about to run was started by a press)
        bool pending = false; // (the last frame run can be run again: until EarlySettle, or the next frame)
        uint16_t before[cps2recomp::Machine::kMaxPlayers] = {}, read[cps2recomp::Machine::kMaxPlayers] = {}; // (the controls of the frame before it, and its own)
        std::vector<uint8_t> state; // (before it; online, Netplay's own)
        size_t attempt = 0;         // (the practice point's controls before it)
        uint64_t again = 0;         // (the frames run again: the log, as the game ends)
    } early;
    bool EarlyMay() const; // (whether a frame may be run again now; where not, none is started early)
    // The last frame, run again with what of `held` has changed since (EarlyAmended): false where there is nothing to do.
    // The controls kept of it (a movie's, the replays', rewind's) are put right with it
    bool EarlyAmend(const uint16_t *held);
    bool EarlyAgain();  // (the window's: EarlyAmend with `pad`, the frames ahead, and its sound unheard)
    void EarlySettle(); // (the board would have read the controls: the frame is what it is, and online is sent)
    RollbackTest rollbackTest;
    void RollbackFrame(const uint16_t *real);
    // Online play (netplay.h): the other side found before the first frame, and each frame run through it
    std::unique_ptr<Netplay> net;
    bool connecting = false; // (the other side not found yet: a window shows the wait)
    uint64_t namesFrom = 0;  // (ArcadeRecomp: the tick the match began at, for the names over a game played together)
    bool leaving = false;    // (online, watching or waiting: Esc asked whether to leave; said on the screen until answered)
    // (this side's player, and the other side's, have pressed Start in the match: "PRESS START TO JOIN" is said until then)
    bool cameIn = false;
    // (ArcadeRecomp: what the player has in hand now, a controller or the keyboard; and what is called there what has this bit
    // of the board's controls, goes back to where a replay was taken over, or opens the menu: "" where nothing does)
    bool byPad = false;
    enum : uint32_t { kGoesBack = 0x10000, kOpensMenu = 0x20000 };
    std::function<std::string(uint32_t what)> called;
    bool otherIn = false;
    // Online: each side's win streak (matches won in a row, the other player's against them): the matches the set's score
    // gives, on confirmed frames (Netplay::Frame, port/first_to.h), so every machine counts the same; said under the life
    // bars from two on
    int streak[2] = {};
    void MatchWon(int side);
    // Online: the chat (issue #196). Each line is said on the picture for a while (`until`, a tick), the newest
    // lowest; and the line this side's player is typing, while they type one (the frontend's: Enter sends it, Esc
    // puts it away; the keyboard is the chat's meanwhile, not the game's)
    struct ChatLine {
        std::string text;
        uint64_t until;
        bool own;
    };
    std::deque<ChatLine> chat;
    // (the last lines said, kept after they leave the screen: shown again while a line is typed, T, for whoever
    // looked away between rounds)
    std::deque<ChatLine> chatHistory;
    static constexpr size_t kChatHistory = 8;
    void AddChat(const std::string &text, uint64_t until, bool own) {
        chat.push_back({text, until, own});
        chatHistory.push_back({text, until, own});
        while (chatHistory.size() > kChatHistory) {
            chatHistory.pop_front();
        }
    }
    bool typing = false;
    std::string typed;
    uint64_t chatHintUntil = 0; // (how to chat, said under the chat for a while as a match begins)
    void Say();       // (the typed line: sent, and said with the rest)
    void HearChat();  // (the other side's lines that have come)
    bool StartOnline(std::string &error);
    // The in-game menu's Online page (issue #196): a match hosted while the game goes on as the player's own, offline
    // (its modes, cheats, the menu, save states, pause: all as without it), `waitingHost` listening meanwhile (PumpHost:
    // every tick, and while the menu is open), listed in the lobby under the launcher's name if the player has one.
    // When someone comes (MatchComing, from Netplay::Waiting) the game starts from the board's reset with the match's
    // features, for both players alike. The menu's row again stops hosting (StopHosting). After the match the player's
    // own game and features are back (BackToSolo): still hosted with the same code when the other player left, not
    // when this one did.
    std::unique_ptr<Netplay> waitingHost;
    void HostFromMenu();
    void PumpHost();
    void MatchComing();
    void StopHosting();
    void BackToSolo(bool stillHosting);
    bool hostedFromMenu = false;
    std::map<std::string, int> ownFeatures; // (as they were before the match's: put back by BackToSolo)
    std::string hostNote;                   // (why the hosting stopped, said for a few seconds: until hostNoteUntil)
    uint64_t hostNoteUntil = 0;
    std::set<uint64_t> boardNoted;          // (online: the frames whose board events were said in the chat, once each)
    bool boardNote = false;                 // (a board setting changed in the menu: said in hostNote once it closes)
    // Free play as the board keeps it in its settings memory (game.cfg's board_free_play): the menu's Free play as it was
    // last put there, and whether the test switch has been used since the player last switched it (a change of the board's own is the test menu's
    // then; else the game putting its defaults in, which the menu's choice goes over)
    struct BoardFreePlay {
        bool put = false, test = false;
        int off = -1; // (the board's coin mode when free play was last off: -1, none seen)
        uint64_t usedAt = 0; // (the machine's frame when the game was last seen to use its settings memory)
    } boardFreePlay;
    void SyncBoardFreePlay(bool start);
    // Esc's question answered yes: the match left, and the game with it unless it was hosted from the menu
    void LeaveOnline();
    // Online, the modes played in a match (Netplay::Command): an event of `player`'s, run on both sides before the
    // frame it was given for: "mode=N:SEED" (the host's: battle::StartOnline, at once for both), "row=value" (a player's
    // own fighters on the modes' pages: player 1's rows the host's, player 2's the other's), "set=row:value" (the host's
    // options of a mode's page: OnlineHostRow), "again=SEED" (a player who changed a mode's picks or options in the menu:
    // the mode running starts again for both), commas between
    // (`at`: the frame it is run before. A mode starts with each row as the events before its command left it.)
    void OnlineEvent(int player, int side, const std::string &text, uint64_t at); // (player: the sender's machine)
    std::map<std::string, OnlinePickHistory> onlinePickLog;
    // The host's options of the modes' pages as its "set" events left them, by frame: put back before each frame
    // that is run (OnlineOptionsBefore, from Netplay::Run), so a rollback runs each frame with the options it had
    std::map<std::string, OnlinePickHistory> onlineOptionLog;
    void OnlineOptionsBefore(uint64_t at);
    // The pause for changing things: while a player's match menu is open the game stands still for both ("setup=1",
    // that player's event; "setup=0" when it closes): the host's in a game with modes to start, the other player's while
    // a mode runs (Ball battle, Tag team battle, Training; not in Versus). Only the events themselves are kept, by frame
    // (a rollback runs them again alike); what they make of the pause is worked out from them (OnlineSetupScan), the
    // same at each frame on both sides. (Spectators run the players' controls without the events: a pause, as a mode's
    // start, is not theirs.)
    std::map<uint64_t, int> onlineSetupLog[2]; // (each player's "setup": frame, value; 0 the host's)
    std::map<uint64_t, int> onlineModeLog;     // (the host's "mode": frame, mode)
    struct OnlineSetupState {
        bool hostPaused = false, otherPaused = false;
        int mode = 0; // (the mode the host last started: 0 Versus)
        bool Paused() const { return hostPaused || otherPaused; }
    };
    OnlineSetupState OnlineSetupScan(uint64_t before) const; // (the events of the frames before `before`)
    bool OnlinePausedAt(uint64_t at) const;
    bool onlineSetupSent = false; // (this player: what it last said)
    bool onlineChanged = false;   // (this player changed the running mode's picks or options in the menu: again on closing)
    void OnlineSetupFrame();      // (each tick of a match: this player's pause, and the mode again when it ends)
    // Esc in a match: the match's own menu (Menu::OpenOnline), drawn over the game: a page for each mode as the
    // Alternative modes pages have it (the host's Start and its options for both, which the other player sees while the
    // mode runs; this player's own fighters, onlinePicks, sent as events), the host's Back to Versus and seats, Network
    // stats, leaving (OnlineCommand: onlineActions). Watching, or a host waiting, Esc asks only whether to leave
    // (`leaving`, answered by LeaveQuestion)
    void OpenOnlineMenu();
    // The menu's key or button pressed in a match: whether to open the menu. The first press only says to press again
    // (pressed by mistake, the menu would take the controls, and the host's can pause the game for both); one within two seconds does
    bool MenuAsked();
    uint64_t menuAskUntil = 0; // (a tick: 0, not asked)
    void OnlineCommand(size_t index);
    void LeaveQuestion(unsigned pressed);
    // Both players back to the character choice (a match of two, a fighting game): each asks ("reselect=1", or 0 to take it
    // back), and at the frame the second ask runs the board starts again and both are put in (OnlineEvent, Step). Kept in
    // the rollback state (KeepState), as the board is: a rollback runs the asks again alike.
    struct OnlineReselect {
        uint8_t asked[2] = {0, 0};
        int32_t boot = -1; // (frames since the board started again, while both are being put in; -1: not)
    } onlineReselect;
    bool OnlineReselectHere() const;
    // Reset game in a match of two (the match menu's row, F3): either player's, at once for both ("reset=1"), the board
    // started again at the event's frame, any mode ended (OnlineEvent)
    bool OnlineResetHere() const;
    void OnlineResetGame();
    void OnlineReselectBoot();
    std::string TeamsSaid(const Netplay::Layout &layout) const; // ("Ann + Bob vs Cy + Di")
    std::vector<std::function<void()>> onlineActions; // (the menu's commands, in its order)
    // The menu's features' rows: the game's features they stand for, and what a change of one does
    enum class OnlineRow { Pick, Host, Own, Fixed };
    struct OnlineRowOf {
        std::string feature;
        OnlineRow kind;
        int mode; // (the mode whose page it is on: a change while it runs starts it again; 0: none)
    };
    std::vector<OnlineRowOf> onlineRows;
    std::map<std::string, int> onlinePicks; // (this player's fighters as chosen, before their events have run)
    void HearEvents();
    void Matched();
    void ArcadeFrame(); // (--net-arcade: the host's own play while it waits for the other player)
    // A window's match that ended with the other side gone: the host waits for them to come back (the same code, or
    // its address), the joining side goes to the host again; the game starts over from the board's reset, the host's
    // sent whole to the other (Netplay's state). `rejoin` says why, while it is waited for.
    void Again(const std::string &why);
    std::string rejoin;
    uint64_t againAt = 0; // (joining: the tick to try again at)
    // (ArcadeRecomp) The wait for a match is a lobby (host_say.h), which the window shows and whose keys it hears
    // (lobby_card.h). A match hosted from the game's own menu: it comes up over the player's own game when somebody asks to
    // join, and the game stands still meanwhile (AskedMeanwhile); the match begins once they are let in
    bool LobbyOpen() const {
        return !opt.headless && (connecting ? net ? !net->Arcade() : !rejoin.empty() : AskedMeanwhile());
    }
    bool AskedMeanwhile() const;
    ag::lobby::View LobbyNow() const;
    void LobbyDo(const ag::lobby::Choice &choice);
    void LobbyReady(Netplay::Settings &settings); // (before a match is hosted or joined)
    void RunAhead();
    // Widescreen with invisible walls: before a frame, a copy of it for what stands beside the board's picture
    // (runtime/beside.h). Only for a frame that is drawn, or whose list the picture shown will be made from: online play
    // says so of the last frames it runs again (soonShown)
    void LookBeside();
    bool soonShown = false;
    int RunsAhead() const; // (the frames run-ahead runs now: 0 when it does not)
    // Run-ahead's choice, Auto's level, and the game's own lag as the cap (auto_ahead.h): AheadChosen is the frames the
    // setting asks for now, whether or not run-ahead may run; AutoAheadFrame, once a frame, says how long the frame's work
    // took and chooses Auto's level for the frames from the next on. Online the time counts the rollbacks' frames.
    int AheadChosen() const;
    int Hideable() const; // (the frames run-ahead can hide: -1 while the game's own lag is not found)
    bool RunsAheadMay() const; // (nothing stops run-ahead: not paused, slowed, fast-forwarded, a spectator...)
    // Online, the game's sources running it unseen (FastForward: Straight to the title, a mode's start): as fast as the
    // others' controls allow, which online is a few times the board's pace, not offline's blink; so not shown, nor heard:
    // the window black, saying so (Windowed, Overlays), till the game is back
    bool OnlineUnseen() const;
    // Online, Straight to the title from the board's reset (a match's start, Reset game, Restart the board): the frames to the
    // title run here at once, as offline, unseen and unheard, with nobody's controls, so each machine makes the same title
    // alone; not over the network, at the pace its controls allow. machine->frame must be 0 (the board just reset)
    // Returns whether it ran (the match's start: its record says so, Movie::fromTitle)
    bool OnlineSkipIntro();
    bool startedAtTitle = false; // (the match began at the title: OnlineSkipIntro from Netplay::Welcome)
    void AutoAheadFrame(uint64_t workNs);
    AutoAhead autoAhead{1000.0 / cps2recomp::Machine::kFramesPerSecond};
    bool autoWas = false;
    int aheadRan = 0; // (the frames ahead run in this tick)
    struct BoardTime {
        uint64_t ns = 0, count = 0; // (every board frame run, the game's, rollbacks' and those ahead: Auto's measure)
        uint64_t seenNs = 0, seenCount = 0;
    } boardTime;
    // The input lag readout (the Display page's input_lag), in three parts. The game's: how many frames after a press
    // the picture first shows it, found in a fight by running the next frames both ways from one state (nothing held,
    // and player 1's light punch held: the first frame whose picture is not the same), the two ways a tick apart so
    // that no one tick runs both (a fighter that cannot move answers nothing). A try alone is not trusted (a press that
    // does something at once, mashing out of a dizzy or a hold, says 1): the least that two tries agree on, so a press
    // landing early in the frame (a frame less) is still found. Online, the match's input delay on top; run-ahead's
    // frames off that.
    // The port's: from a key or button going down (the event's own time) to the frame that has it handed to the
    // screen, or with VSync on where the screen's refreshes are followed, to the refresh it goes up at; the window's to
    // say (LagPressed, LagShown). What the screen itself adds is not known here.
    struct Lag {
        static constexpr int kFrames = 10, kTries = 5, kMostTries = 9;
        int game = 0, tries = 0; // (0: not found yet)
        int found[kMostTries] = {};
        uint32_t plain[kFrames] = {}; // (the way with nothing held, run the tick before the other)
        bool plainRun = false;
        uint64_t plainAt = 0; // (the frame its state is from)
        uint64_t nextAt = 0;
        bool wasOn = false;
        std::string timing; // (the game's own Input latency choices it was found with: a change finds it again)
        uint64_t pressedAt = 0; // ns; 0: no press waiting to be shown
        double portMs = 0;
        int presses = 0;
    } lag;
    void LagMeasure();
    void LagPressed(uint64_t ns);
    void LagShown(bool ran, uint64_t ns);
    // The FPS counter (the Display page's fps_counter): the frames handed to the screen each second, counted over the
    // last half second; the window's to say (FrameShown)
    struct Fps {
        double rate = 0;
        uint64_t from = 0;
        unsigned frames = 0;
    } fps;
    void FrameShown(uint64_t ns);
    // The speedrun timer (run_timer.h; the Display page's speedrun_timer: off, or the clock it shows). F4 or the page's
    // Start timer starts and stops it (and puts it on, in real time, if it was off); Shift+F4 or Reset timer sets it
    // back to nothing. Drawn at the top right under the FPS counter (Overlays), in screenshots and videos too. This
    // machine's own, online as well: it only watches.
    RunTimer timer;
    bool TimerOn() const;
    void TimerStartStop();
    void TimerReset();
    std::string LagLine() const;
    void SoundTest();
    void MusicTest();
    uint64_t musicTestAt = 0, musicTestHeard = 0;
    size_t musicTestIndex = 0;
    uint64_t soundTestState = 0;
    uint16_t soundTestSong = 0;
    void Finish();
    uint32_t StateHash() const;
    bool SaveState(const std::string &path, std::string &error);
    bool LoadState(const std::string &path, std::string &error);
};

int RunWindowed(Port &port);
// The game was started by the collection's launcher (cps2recomp-launcher is beside it, and no launcher of its own)
bool InCollection();
// The optional features as the launcher lists them (--list-features)
std::string LauncherFeatureList();
// The language of the menu and the readouts (port/i18n.h), and every text the menu has (--list-text)
void UseLanguage();
std::string MenuTextList();
// The launcher's own folder (launcher.ini's), the collection's or the game's; empty if there is none
std::filesystem::path LauncherFolder();
#ifdef __ANDROID__
// Android (port/android.cpp): the game's folder and log, which its activity says, before anything else
void StartOnAndroid();
#endif

// The Display page's choices (the port's display_* and window_size features): how the picture is fitted to
// the window, and how many times the board's lines the window opens
Scaling DisplayScaling();
Shape DisplayShape();
// The page under Display of what fills the window beside the picture: the bezels and Side art
inline constexpr const char *kBesidePage = "Bezels and side art";
Bezel DisplayBezel(); // (its Bezels: bezel.h)
// Its Side art's choice (main.cpp): nothing beside the picture, the game's pictures (one each side, or one across
// both: side_art.h), or the game itself blurred (backdrop.h)
enum class SideArtMode { Off, On, Split, Blurred };
SideArtMode SideArtNow();
// Something is to be shown beside the picture, so the window opens 16:9 at least
inline bool BesideWanted() {
    return DisplayBezel() != Bezel::Off || SideArtNow() != SideArtMode::Off;
}
// The size an SVG of the board's pixels is shown at (model/image_files.h, WriteSvg; issue #368): three times its rows
// tall, its pixels as the Display page shows them (on the board's 4:3 screen narrower than tall; or square)
inline void SvgSize(int columns, int rows, double &width, double &height) {
    height = rows * 3.0;
    width = columns * 3.0 * (DisplayShape() == Shape::SquarePixels ? 1.0 : (4.0 / 3.0) / (384.0 / 224.0));
}
int WindowSize();
// The Arcade monitor page's CRT output (0 off, 1 TV, 2 arcade monitor) and what follows from it (frontend_sdl.cpp,
// recomp-common/arcade_screen.h): a super resolution of the board's lines (else its own 384 x 224) made by Switchres
// where it is built (Windows) for that monitor's ranges (an index of recomp::sdl::kMonitorPresets), on the CRT
// screen (recomp::sdl::kAutoScreen: found by its desktop; 0: the main one, 1..3: the others in the system's order),
// the frames synced to it; the menu compact there by itself
int CrtOutput();
enum class ArcadeMode { Off, Board, Super };
ArcadeMode ArcadeResolution();
bool BorderlessFullScreen(); // (the Display page's Full screen as: a borderless window, never with an arcade resolution)
bool ArcadeSyncChosen();
bool SwitchresChosen();
int ArcadeMonitor();
int DisplayScreen();
bool CompactMenuChosen();
// A vertical game's picture shown upright (Game::vertical, the Display page's "Picture turned"): the board's picture,
// `across` columns by its 224 rows, turned a quarter to the left into `out` (224 columns by `across` rows)
bool Turned();
void TurnPicture(const uint32_t *pixels, int across, std::vector<uint32_t> &out);

} // namespace port
