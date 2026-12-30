// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.

#include "game.h"
#include "launcher_says.h"
#include "../machine/romset.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace cps2recomp {

static std::string g_patchedSet;
const std::string &PatchedSet() {
    return g_patchedSet;
}
void SetPatchedSet(const std::string &set) {
    g_patchedSet = set;
}
Game &TheGame() {
    static Game game;
    return game;
}

namespace {
    GraphicsFn &GraphicsAdjust() {
        static GraphicsFn fn = nullptr;
        return fn;
    }
} // namespace
bool SetGraphicsAdjust(GraphicsFn fn) {
    GraphicsAdjust() = fn;
    return true;
}
void AdjustGraphics(std::vector<uint8_t> &graphics) {
    if (GraphicsAdjust()) {
        GraphicsAdjust()(graphics);
    }
}

namespace {
    uint8_t *g_ram = nullptr;
    uint8_t *g_videoRam = nullptr;
} // namespace
void SetRam(uint8_t *ram, uint8_t *videoRam) {
    g_ram = ram;
    g_videoRam = videoRam;
}
uint8_t *Ram(uint32_t address) {
    // (a game that keeps its variables in the video memory, as Raizing's do: its address as the 68000 has it)
    const uint32_t at = address & 0xFFFFFF;
    if (at >= kVideoRamLow && at < kVideoRamHigh && g_videoRam) {
        return g_videoRam + (at - kVideoRamLow);
    }
    return g_ram + (address & 0xFFFF);
}

namespace {
    uint8_t *g_program = nullptr;
    uint32_t g_programSize = 0;
} // namespace
void SetProgram(uint8_t *program, uint32_t size) {
    g_program = program;
    g_programSize = size;
}
namespace {
    uint8_t *g_opcodes = nullptr;
    uint8_t *g_extra = nullptr, *g_extraOpcodes = nullptr;
    uint32_t g_extraSize = 0, g_extraBase = 0;
} // namespace
namespace {
    bool g_plus = false;
    uint8_t *g_window = nullptr;
    uint32_t g_windowSize = 0, g_windowBase = 0;
    // (the byte of the window at address, or -1: machine/romset.h's; the second ROM is at g_windowBase, A00000)
    int64_t WindowAt(uint32_t address) {
        return g_window ? cps2recomp::PlusWindowAt(address, g_windowSize) : -1;
    }
    bool InPlusWindow(uint32_t address) {
        return WindowAt(address) >= 0;
    }
} // namespace
void SetProgramOpcodes(uint8_t *opcodes) {
    g_opcodes = opcodes;
}
uint8_t *ProgramOpcodes(uint32_t address) {
    if (const int64_t at = WindowAt(address); at >= 0) {
        return g_window + at; // (a CPS+'s plain program reads alike as data and as program)
    }
    if (g_extraOpcodes && address >= g_extraBase && address - g_extraBase < g_extraSize) {
        return g_extraOpcodes + (address - g_extraBase);
    }
    return g_opcodes + address;
}
void SetExtraProgram(uint8_t *program, uint8_t *opcodes, uint32_t size, uint32_t base) {
    g_extra = program;
    g_extraOpcodes = opcodes;
    g_extraSize = size;
    g_extraBase = base;
}
uint8_t *ExtraProgram(uint32_t address) {
    return g_extra ? g_extra + address : nullptr;
}
uint8_t *ExtraOpcodes(uint32_t address) {
    return g_extraOpcodes ? g_extraOpcodes + address : nullptr;
}
uint32_t ExtraProgramSize() {
    return g_extraSize;
}
uint32_t ExtraBase() {
    return g_extraBase;
}
namespace {
    SoundBoard *g_extraSound = nullptr;
}
void SetExtraSound(SoundBoard *board) {
    g_extraSound = board;
}
SoundBoard *ExtraSound() {
    return g_extraSound;
}
namespace {
    PointerLoadFn g_pointerLoads = nullptr;
    uint32_t g_pointerLow = 0xFFFFFFFF, g_pointerHigh = 0;
} // namespace
void SetPointerLoads(PointerLoadFn fn, uint32_t low, uint32_t high) {
    g_pointerLoads = fn;
    g_pointerLow = low;
    g_pointerHigh = high;
}
PointerLoadFn PointerLoads(uint32_t &low, uint32_t &high) {
    low = g_pointerLow;
    high = g_pointerHigh;
    return g_pointerLoads;
}
uint32_t ProgramSize() {
    return g_programSize;
}
void SetPlusBoard(uint8_t *window, uint32_t size, uint32_t base) {
    g_plus = true;
    g_window = window;
    g_windowSize = size;
    g_windowBase = base;
}
bool PlusBoard() {
    return g_plus;
}
uint8_t *Program(uint32_t address) {
    if (const int64_t at = WindowAt(address); at >= 0) {
        return g_window + at;
    }
    if (g_extra && address >= g_extraBase && address - g_extraBase < g_extraSize) {
        return g_extra + (address - g_extraBase);
    }
    return g_program + address;
}
bool InProgram(uint32_t address) {
    return address < g_programSize || InPlusWindow(address) || (g_extra && address >= g_extraBase && address - g_extraBase < g_extraSize);
}

namespace {
    std::map<std::string, int> g_on;
    std::set<std::string> g_aids; // the features marked kFeatureTraining (LoadFeatures)
    bool g_watching = false;      // (SetWatching)
    bool g_fastForward = false;
    bool g_runningAhead = false;
    int g_slowMotion = 1, g_fastMotion = 1;
    std::string g_settingsPath;

    std::string Trim(const std::string &s) {
        const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
        return a == std::string::npos ? "" : s.substr(a, b - a + 1);
    }
} // namespace

std::vector<recomp::FeatureInfo> FeatureList() {
    std::vector<recomp::FeatureInfo> list;
    for (const Feature &feature : TheGame().features) {
        recomp::FeatureInfo info{feature.name, feature.category, feature.title, feature.description, feature.flags, {}};
        info.choices.assign(feature.choices.begin(), feature.choices.end());
        info.ids.assign(feature.ids.begin(), feature.ids.end());
        info.numbered.assign(feature.numbered.begin(), feature.numbered.end());
        list.push_back(info);
    }
    return list;
}

const std::string &SettingsPath() {
    return g_settingsPath;
}

namespace {
    // (ArcadeRecomp: what the launcher's own settings say for all its games. AG_CPS_WIDE=1, its Shape: the wide picture. With it
    // a fight is played in the whole picture; AG_CPS_WALLS=1: with the invisible walls where a game has them, so that it plays as
    // on the board (online always: port/netplay.cpp). AG_CPS_SIDES=1, its Sides of the screen: a blur of the game
    // beside a picture narrower than the window. What the player has chosen in this game's own menu comes before them: its
    // settings.ini then says so)
    constexpr const char *kOwnPart = "arcade games", *kOwnWide = "own_widescreen", *kOwnSides = "own_side_art";
    bool LauncherSays(const char *variable) {
        const char *told = getenv(variable);
        return told && atoi(told);
    }
    bool AboutWide(const std::string &name) {
        return name == "widescreen" || name == "widescreen_walls";
    }
    bool WideForAll(const std::string &name) { // (one of those two: on as long as the player has not said otherwise)
        return LauncherSays(name == "widescreen_walls" ? "AG_CPS_WALLS" : "AG_CPS_WIDE");
    }
    void TakeLaunchers(const recomp::Ini &settings) {
        const bool wide = !FeatureSetting("widescreen") && settings.get(kOwnPart, kOwnWide).empty();
        const bool sides = LauncherSays("AG_CPS_SIDES") && !FeatureSetting("side_art") && settings.get(kOwnPart, kOwnSides).empty();
        for (const Feature &feature : TheGame().features) {
            if (wide && AboutWide(feature.name) && WideForAll(feature.name)) {
                g_on[feature.name] = 1;
            }
            if (sides && !strcmp(feature.name, "side_art")) {
                g_on[feature.name] = FeatureChoiceNamed(feature.name, "blur");
            }
        }
    }
} // namespace

namespace {
    std::vector<int> PresetValues(const std::vector<recomp::FeatureInfo> &features) {
        recomp::Ini preset("");
        recomp::SetPreset(preset, features, "enhanced");
        return recomp::FeatureValues(preset, features);
    }
} // namespace

std::vector<int> DefaultFeatureValues() {
    const std::vector<recomp::FeatureInfo> features = FeatureList();
    std::vector<int> values = PresetValues(features);
    for (size_t i = 0; i < features.size(); i++) {
        if (AboutWide(features[i].name) && WideForAll(features[i].name)) {
            values[i] = 1;
        } else if (features[i].name == "side_art" && LauncherSays("AG_CPS_SIDES")) {
            values[i] = FeatureChoiceNamed("side_art", "blur");
        }
    }
    return values;
}

namespace {
    // What the menu says of them when the launcher's settings switch them
    void SayWhoseChoice() {
        std::vector<Feature> &features = TheGame().features;
        const bool walls = std::any_of(features.begin(), features.end(), [](const Feature &f) { return !strcmp(f.name, "widescreen_walls"); });
        static std::string sides;
        for (Feature &feature : features) {
            if (getenv("AG_CPS_WIDE") && !strcmp(feature.name, "widescreen")) {
                feature.description = walls ? "Fights are shown and played in 16:9: more of the stage on each side, and the fighters and their shots "
                                              "go to the new edges. This goes by the launcher's Aspect ratio (AG Settings, Display) until you "
                                              "change it here."
                                            : "The game is played in 16:9: more of the stage is seen on each side, and there is more room to walk "
                                              "than on the arcade machine. This goes by the launcher's Aspect ratio (AG Settings, Display) until "
                                              "you change it here.";
            } else if (getenv("AG_CPS_WIDE") && !strcmp(feature.name, "widescreen_walls")) {
                feature.description = "The fight is played exactly as on the arcade machine: the fighters are stopped where its picture ended, by "
                                      "walls that are not seen. Switched off, they and their shots go to the edges of the wide picture. An online "
                                      "match always has the walls.";
            } else if (getenv("AG_CPS_SIDES") && !strcmp(feature.name, "side_art") && sides.empty()) {
                sides = std::string(feature.description) + " This goes by the launcher's Sides of the screen (AG Settings, Display) until you change it here.";
                feature.description = sides.c_str();
            }
        }
    }
} // namespace

void LoadFeatures(const std::string &settingsPath, const std::string &list) {
    SayWhoseChoice();
    g_settingsPath = settingsPath;
    g_on.clear();
    g_aids.clear();
    for (const Feature &feature : TheGame().features) {
        if (feature.flags & kFeatureTraining) {
            g_aids.insert(feature.name);
        }
    }
    // (the rules the launcher follows too: recomp-common/settings.h)
    recomp::Ini settings(settingsPath);
    settings.load();
    if (TheGame().migrateSettings) TheGame().migrateSettings(settings);
    // (Overlay opacity was the Online HUD opacity: its choice carried over once, then the old key is gone)
    if (!settingsPath.empty() && settings.get("features", "overlay_opacity").empty() && !settings.get("features", "online_hud_opacity").empty()) {
        settings.set("features", "overlay_opacity", settings.get("features", "online_hud_opacity"));
        settings.set("features", "online_hud_opacity", "");
        settings.save();
    }
    const std::vector<int> values = recomp::FeatureValues(settings, FeatureList());
    for (size_t i = 0; i < values.size(); i++) {
        g_on[TheGame().features[i].name] = values[i];
    }
    TakeLaunchers(settings);
    std::stringstream names(list);
    std::string name;
    while (std::getline(names, name, ',')) {
        name = Trim(name);
        if (!name.empty()) {
            const bool off = name[0] == '-';
            // (NAME, -NAME, or NAME=N for one of a feature's choices)
            const size_t eq = name.find('=');
            std::string key = eq == std::string::npos ? name.substr(off ? 1 : 0) : name.substr(0, eq);
            int value = eq == std::string::npos ? !off : FeatureChoiceNamed(key, name.substr(eq + 1));
            if (TheGame().migrateOption) TheGame().migrateOption(key, value);
            g_on[key] = value;
        }
    }
}

int FeatureChoiceNamed(const std::string &name, const std::string &text) {
    for (const Feature &feature : TheGame().features) {
        if (name == feature.name) {
            return ChoiceOfText(feature.ids, text); // (a feature kept by name: the text as one of its ids first, then as a number)
        }
    }
    return atoi(text.c_str());
}

bool FeatureOn(const char *name) {
    return FeatureValue(name) != 0;
}

int FeatureSetting(const char *name) {
    const auto it = g_on.find(name);
    return it == g_on.end() ? 0 : it->second;
}

int FeatureValue(const char *name) {
    const auto it = g_on.find(name);
    if (it == g_on.end()) {
        return 0;
    }
    // (a training aid, outside a training session: off; but while a match replay is watched, a readout that only shows
    // things is as the Replay viewer page has it: its "replay_" switch, port/match_replay.h)
    if (TheGame().inTraining && g_aids.count(it->first) && !TheGame().inTraining()) {
        if (g_watching) {
            const auto viewer = g_on.find("replay_" + it->first);
            if (viewer != g_on.end()) {
                return viewer->second;
            }
        }
        return 0;
    }
    return it->second;
}

void SetWatching(bool on) {
    g_watching = on;
}
bool Watching() {
    return g_watching;
}

namespace {
    bool g_boardKeepsFreePlay = false;
}
void SetBoardKeepsFreePlay(bool on) {
    g_boardKeepsFreePlay = on;
}
bool BoardKeepsFreePlay() {
    return g_boardKeepsFreePlay;
}

void TrainingAids(std::initializer_list<const char *> names) {
    for (const char *name : names) {
        for (Feature &feature : TheGame().features) {
            if (!strcmp(feature.name, name)) {
                feature.flags |= kFeatureTraining;
            }
        }
    }
}

void OwnFeatures(std::initializer_list<const char *> names) {
    for (const char *name : names) {
        for (Feature &feature : TheGame().features) {
            if (!strcmp(feature.name, name)) {
                feature.flags |= kFeatureOwn;
            }
        }
    }
}

void EndSessionFeatures() {
    for (const Feature &feature : TheGame().features) {
        if (feature.flags & kFeatureSession) {
            g_on[feature.name] = 0;
        }
    }
}

void SetFastForward(bool on) {
    g_fastForward = on;
}
bool FastForward() {
    return g_fastForward;
}

bool RunningAhead() {
    return g_runningAhead;
}
void SetRunningAhead(bool on) {
    g_runningAhead = on;
}

namespace {
    std::function<bool()> g_onlinePlay;
}
bool OnlinePlay() {
    return g_onlinePlay && g_onlinePlay();
}
void OnlinePlayFrom(std::function<bool()> query) {
    g_onlinePlay = std::move(query);
}

namespace {
std::string g_multiGame, g_playerFolder;
int g_programEnded = -1;
int64_t g_nextGameAsked = -1;
} // namespace
void SetMultiGame(const std::string &spec) {
    g_multiGame = spec;
}
const std::string &MultiGame() {
    return g_multiGame;
}
void SetPlayerFolder(const std::string &folder) {
    g_playerFolder = folder;
}
const std::string &PlayerFolder() {
    return g_playerFolder;
}
namespace {
void (*g_folderOpener)(const std::string &) = nullptr;
}
void SetFolderOpener(void (*open)(const std::string &folder)) {
    g_folderOpener = open;
}
bool OpenFolder(const std::string &folder) {
    if (!g_folderOpener) {
        return false;
    }
    g_folderOpener(folder);
    return true;
}
void EndProgram(int code) {
    g_programEnded = code;
}
int ProgramEnded() {
    return g_programEnded;
}
void AskNextGame(int64_t tick) {
    g_nextGameAsked = tick;
}
int64_t NextGameAsked() {
    return g_nextGameAsked;
}

void SetSlowMotion(int by) {
    g_slowMotion = by < 1 ? 1 : by;
}
int SlowMotion() {
    return g_slowMotion;
}
void SetFastMotion(int times) {
    g_fastMotion = times < 1 ? 1 : times;
}
int FastMotion() {
    return g_fastMotion;
}

namespace {
// A feature whose switch is on the launcher's Display card: that switch too, in launcher.ini, or the launcher would
// turn it back the next time the game is started. The launcher that started the game says where it is
// (RECOMP_LAUNCHER_INI), which keys are global, one setting for every game, in [video] (RECOMP_LAUNCHER_GLOBAL, comma
// separated) and the section of the others, the game's own (RECOMP_LAUNCHER_VIDEO). A game started on its own finds
// launcher.ini beside settings.ini, as a game with a launcher of its own always had it.
bool InList(const char *list, const char *name) {
    const std::string wanted = std::string(",") + name + ",";
    return (std::string(",") + (list ? list : "") + ",").find(wanted) != std::string::npos;
}

void KeepFirstPage(const char *name, bool on) {
    for (const Feature &feature : TheGame().features) {
        if ((feature.flags & kFeatureFirstPage) && !strcmp(feature.name, name)) {
            const char *told = getenv("RECOMP_LAUNCHER_INI");
            const std::string launcherIni =
                told && *told ? told : (std::filesystem::path(g_settingsPath).parent_path() / "launcher.ini").string();
            if (std::filesystem::exists(launcherIni)) {
                const char *video = getenv("RECOMP_LAUNCHER_VIDEO");
                const std::string section = !InList(getenv("RECOMP_LAUNCHER_GLOBAL"), name) && video && *video ? video : "video";
                recomp::Ini prefs(launcherIni);
                prefs.load();
                prefs.set(section, name, on ? "1" : "0");
                prefs.save();
            }
        }
    }
}
} // namespace

void SetFeature(const char *name, bool on) {
    SetFeatureValue(name, on ? 1 : 0);
}

void SetFeatureValue(const char *name, int value) {
    const bool on = value != 0;
    g_on[name] = value;
    // (one of a category's exclusive features at a time, as in the launcher)
    for (const Feature &changed : TheGame().features) {
        if (on && (changed.flags & kFeatureExclusive) && !strcmp(changed.name, name)) {
            for (const Feature &other : TheGame().features) {
                if ((other.flags & kFeatureExclusive) && !strcmp(other.category, changed.category) && strcmp(other.name, name)) {
                    g_on[other.name] = 0;
                }
            }
        }
    }
    if (g_settingsPath.empty()) {
        return;
    }
    // The file as it is but for this feature (and, coming from a preset, the others written down as they
    // were): as the launcher writes it
    const std::vector<recomp::FeatureInfo> features = FeatureList();
    for (size_t i = 0; i < features.size(); i++) {
        if (features[i].name == name) {
            recomp::Ini settings(g_settingsPath);
            settings.load();
            recomp::SetFeature(settings, features, i, value);
            const bool sides = features[i].name == "side_art";
            if (getenv(sides ? "AG_CPS_SIDES" : "AG_CPS_WIDE") && (sides || AboutWide(features[i].name))) {
                // (from now on this game's own choice, the picture and the walls together. But when it is just what the launcher
                // says, as after a reset, there is none: the game goes by the launcher again)
                const std::vector<int> launchers = DefaultFeatureValues(), preset = PresetValues(features);
                const auto about = [&](size_t n) { return sides ? features[n].name == "side_art" : AboutWide(features[n].name); };
                bool own = false;
                for (size_t n = 0; n < features.size(); n++) {
                    own = own || (about(n) && g_on[features[n].name] != launchers[n]);
                }
                for (size_t n = 0; n < features.size(); n++) {
                    if (about(n)) {
                        recomp::SetFeature(settings, features, n, own ? g_on[features[n].name] : preset[n]);
                    }
                }
                const char *mark = sides ? kOwnSides : kOwnWide;
                if (own || !settings.get(kOwnPart, mark).empty()) {
                    settings.set(kOwnPart, mark, own ? "1" : "");
                }
            }
            settings.save();
        }
    }
    KeepFirstPage(name, on);
}

void SetFeatureForNow(const char *name, int value) {
    g_on[name] = value;
}

void ResetFeatures() {
    // (every feature as the launcher's default preset, Enhanced, has it)
    const std::vector<recomp::FeatureInfo> features = FeatureList();
    recomp::Ini settings(g_settingsPath);
    if (!g_settingsPath.empty()) {
        settings.load();
    }
    recomp::SetPreset(settings, features, "enhanced");
    const std::vector<int> values = recomp::FeatureValues(settings, features);
    for (size_t i = 0; i < values.size(); i++) {
        g_on[features[i].name] = values[i];
    }
    for (const char *own : {kOwnWide, kOwnSides}) {
        if (!settings.get(kOwnPart, own).empty()) {
            settings.set(kOwnPart, own, "");
        }
    }
    TakeLaunchers(settings);
    if (g_settingsPath.empty()) {
        return;
    }
    settings.save();
    for (size_t i = 0; i < values.size(); i++) {
        KeepFirstPage(features[i].name.c_str(), values[i] != 0);
    }
}

namespace {
    std::vector<HudLine> g_hud;
    uint64_t g_hudSerial = 0;
} // namespace

namespace {
    std::vector<HudBox> g_boxes;
} // namespace
void SetBoxes(std::vector<HudBox> boxes) {
    if (boxes != g_boxes) {
        g_boxes = std::move(boxes);
        g_hudSerial++;
    }
}
const std::vector<HudBox> &Boxes() {
    return g_boxes;
}

void SetHud(std::vector<HudLine> lines) {
    if (lines != g_hud) {
        g_hud = std::move(lines);
        g_hudSerial++;
    }
}
const std::vector<HudLine> &Hud() {
    return g_hud;
}
uint64_t HudSerial() {
    return g_hudSerial;
}

} // namespace cps2recomp
