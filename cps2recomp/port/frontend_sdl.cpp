// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// The window: SDL3 picture, sound and controls around Port::RunFrame().
#include "game_info.h"

#include "../assets/icon/icon_png.h"
#include "../recomp-common/icon.h"
#include "../recomp-common/arcade_screen.h"
#include "../recomp-common/borderless.h"
#include "../recomp-common/button_panel.h"
#include "../recomp-common/crt_picture.h"
#include "../recomp-common/settings.h"
#include "bindings.h"
#include "gamepad_slots.h"
#include "keyboard_input.h"
#include "online_pad_queue.h"
#include "socd.h"
#include "i18n.h"
#include "port.h"
#include "host_say.h" // (ArcadeRecomp: the host's say in who plays)
#include "lobby_card.h"
#include "test_pads.h"
#include "png_write.h"
#include "present.h"
#include "sound_filter.h"
#include "touch.h"

#include "../runtime/game.h"
#include "../runtime/spare.h"
#include "../recomp-common/gamepads.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

using namespace cps2recomp;

namespace port {

#ifdef __APPLE__
void HandFrontToLauncher(); // (front_macos.mm)
#endif

namespace {

    // What each player's keys and gamepad buttons do: the player's choices (bindings.h; the launcher's
    // Controllers page), or the usual layout. A game started from the collection's launcher has the table every
    // game there shares; one with a launcher of its own, its own table.
    const BoundTable &Table() {
        static const BoundTable &table = MakeBoundTable(GamePlayers(), GameButtons(), InCollection());
        return table;
    }
    Bindings g_bindings = recomp::DefaultBindings(Table().table);
    KeyboardInput keyboard(g_bindings, Table());
    int Players() {
        return Table().table.players;
    }

    static_assert(kBoundActions[0].bit == kUp && kBoundActions[1].bit == kDown && kBoundActions[2].bit == kLeft &&
                  kBoundActions[3].bit == kRight && kBoundActions[4].bit == kPunch1 && kBoundActions[9].bit == kKick3 &&
                  kBoundActions[10].bit == kStart && kBoundActions[11].bit == kCoin &&
                  kBoundActions[12].bit == (kPunch1 | kPunch2 | kPunch3) && kBoundActions[13].bit == (kKick1 | kKick2 | kKick3));

    SocdCleaner socdCleaners[Machine::kMaxPlayers]; // (each player's own: port/socd.h)

    constexpr int kDead = 16000; // how far a stick or a trigger must go to count

    // The Arcade monitor page (recomp-common's arcade_screen.h, the same in every arcade port): full screen at the board's
    // 384 x 224 or a super resolution, at the refresh nearest the board's, on the chosen screen; or in a mode Switchres
    // makes at the board's exact rate; and the frames synced to the screen, with the frame delay
    recomp::sdl::ArcadeChoices ArcadeChosen() {
        recomp::sdl::ArcadeChoices choices;
        choices.mode = static_cast<recomp::sdl::ArcadeMode>(ArcadeResolution());
        choices.screen = DisplayScreen();
        choices.switchres = SwitchresChosen();
        choices.monitor = ArcadeMonitor();
        choices.boardPace = !ArcadeSyncChosen();
        return choices;
    }
    recomp::sdl::ArcadeScreen &Arcade() {
        static recomp::sdl::ArcadeScreen screen({Video::kWidth, Video::kHeight, Machine::kFramesPerSecond});
        return screen;
    }

    // The screen the game opens on: the Arcade monitor page's; for the first of its choices, the one Arcade Games' own window is
    // on (AG_SCREEN, "x,y": a point of it)
    SDL_DisplayID GameDisplay() {
        SDL_Point at{};
        const char *launcher = DisplayScreen() == 0 ? getenv("AG_SCREEN") : nullptr;
        if (launcher && sscanf(launcher, "%d,%d", &at.x, &at.y) == 2) {
            if (const SDL_DisplayID display = SDL_GetDisplayForPoint(&at)) {
                return display;
            }
        }
        return recomp::sdl::ChosenDisplay(DisplayScreen());
    }

    // Full screen as the Display page's "Full screen as" says (BorderlessFullScreen, recomp-common's borderless.h): SDL's
    // full screen (given the Arcade monitor's mode first), or a window with no edges as large as the screen. Every way
    // into full screen and out goes through GoFullScreen, and every question whether the window is full screen asks
    // IsFullScreen (a borderless window has no full screen flag).
    recomp::sdl::BorderlessWindow g_borderless;
    bool IsFullScreen(SDL_Window *window) {
        return g_borderless.IsFullScreen(window);
    }
    void GoFullScreen(SDL_Window *window, bool full) {
        g_borderless.Go(window, full, BorderlessFullScreen(), GameDisplay(),
                        [](SDL_Window *w, bool on) { Arcade().SetFullscreen(w, ArcadeChosen(), on); });
    }

    // The menu's Set up buttons (recomp-common's button_panel.h): the game's six buttons (or as many as it names: game.cfg's
    // `buttons`), Start and Coin, and for a keyboard the directions, each by its place in the table
    std::vector<recomp::sdl::ButtonStep> ButtonSetupSteps() {
        const recomp::BindTable &table = Table().table;
        auto at = [&](const char *name) {
            for (int i = 0; i < table.count; i++) {
                if (!strcmp(table.actions[i].name, name)) {
                    return i;
                }
            }
            return -1;
        };
        std::vector<std::string> names, labels;
        const std::string named = GameButtons();
        for (size_t from = 0; !named.empty() && names.size() < kButtons;) {
            const size_t bar = named.find('|', from);
            std::string name = named.substr(from, bar == std::string::npos ? std::string::npos : bar - from);
            name.erase(0, name.find_first_not_of(' '));
            name.erase(name.find_last_not_of(' ') + 1);
            std::string label = name.substr(0, 4);
            for (char &c : label) {
                c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
            }
            names.push_back(name);
            labels.push_back(label);
            if (bar == std::string::npos) {
                break;
            }
            from = bar + 1;
        }
        std::vector<int> buttons;
        const bool ownNames = !names.empty(); // (a game without its own: the six of the table, named here as they are taken)
        for (int b = 0; b < kButtons && (!ownNames || b < static_cast<int>(names.size())); b++) {
            buttons.push_back(at(kBoundActions[kFirstButton + b].name));
            if (!ownNames) {
                names.push_back(kBoundActions[kFirstButton + b].title);
                labels.push_back(std::string(1, static_cast<char>(toupper(kBoundActions[kFirstButton + b].name[0]))) +
                                 static_cast<char>(toupper(kBoundActions[kFirstButton + b].name[1])));
            }
        }
        const int directions[4] = {at("up"), at("down"), at("left"), at("right")};
        return recomp::sdl::SixButtonSteps(names, labels, directions, buttons, at("start"), at("coin"));
    }

    bool KeyBound(SDL_Scancode key) {
        return keyboard.Bound(key);
    }
    bool ButtonBound(SDL_GamepadButton button) {
        return PadInputBound(g_bindings, Table(), {button, -1});
    }

    // The camera's zoom (zoom.h) is the left stick's click held and a shoulder pressed: left for player 1, right for
    // player 2, the right stick's click for both fighters at once; the d-pad (or the stick) moves the camera. While the
    // click is held (and is not the game's), the shoulders and the directions are not the game's. On the keyboard,
    // Left Shift held, Q, E and W, and the arrows. All of those only while Display -> Zoom shortcuts is on.
    bool ZoomShortcutsOn() {
        return Zoom::Possible() && FeatureOn("zoom_shortcuts");
    }
    bool ZoomHeld(SDL_Gamepad *gp) {
        return ZoomShortcutsOn() && gp && !ButtonBound(SDL_GAMEPAD_BUTTON_LEFT_STICK) && SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_LEFT_STICK);
    }
    bool Shoulder(int button) {
        return button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER || button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER;
    }
    bool DPad(int button) {
        return button == SDL_GAMEPAD_BUTTON_DPAD_UP || button == SDL_GAMEPAD_BUTTON_DPAD_DOWN || button == SDL_GAMEPAD_BUTTON_DPAD_LEFT ||
               button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
    }
    bool KeyZoomHeld(const bool *keys) {
        return ZoomShortcutsOn() && keys[SDL_SCANCODE_LSHIFT] && !KeyBound(SDL_SCANCODE_LSHIFT);
    }

    uint16_t ReadGamepad(SDL_Gamepad *gp, int player) {
        uint16_t pad = 0;
        const bool zoomHeld = ZoomHeld(gp);
        for (int action = 0; action < Table().table.count; action++) {
            const PadInput input = g_bindings.pad[player][action];
            if (zoomHeld && (Shoulder(input.button) || DPad(input.button))) {
                continue;
            }
            if ((input.button >= 0 && SDL_GetGamepadButton(gp, static_cast<SDL_GamepadButton>(input.button))) ||
                (input.axis >= 0 && SDL_GetGamepadAxis(gp, static_cast<SDL_GamepadAxis>(input.axis)) > kDead)) {
                pad |= Table().bits[action];
            }
        }
        const int x = zoomHeld ? 0 : SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFTX);
        const int y = zoomHeld ? 0 : SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFTY);
        if (x < -kDead) pad |= kLeft;
        if (x > kDead) pad |= kRight;
        if (y < -kDead) pad |= kUp;
        if (y > kDead) pad |= kDown;
        return pad;
    }

    // A Multi game run's window: where the game before left it (each game is a program of its own, and its window
    // would open where the system puts a new one). The game ending for the next writes it down; the next game reads
    // it, if it was written moments ago (not a run before), and opens its window there, as tall.
    struct Placement {
        int x = 0, y = 0, height = 0;
        bool maximized = false;
    };
    std::filesystem::path PlacementFile() {
        std::error_code error;
        const std::filesystem::path folder = std::filesystem::temp_directory_path(error);
        return error ? std::filesystem::path() : folder / "cps2recomp-multi-window.txt";
    }
    void KeepPlacement(SDL_Window *window) {
        const std::filesystem::path file = PlacementFile();
        if (file.empty() || IsFullScreen(window)) {
            return;
        }
        Placement at;
        int width = 0;
        SDL_GetWindowPosition(window, &at.x, &at.y);
        SDL_GetWindowSize(window, &width, &at.height);
        at.maximized = SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED;
        std::ofstream(file) << at.x << ' ' << at.y << ' ' << at.height << ' ' << at.maximized << '\n';
    }
    bool TakePlacement(Placement &at) {
        const std::filesystem::path file = PlacementFile();
        std::error_code error;
        if (file.empty() || !std::filesystem::exists(file, error)) {
            return false;
        }
        const auto age = std::filesystem::file_time_type::clock::now() - std::filesystem::last_write_time(file, error);
        bool fresh = !error && age < std::chrono::minutes(1);
        {
            std::ifstream in(file);
            fresh = fresh && (in >> at.x >> at.y >> at.height >> at.maximized) && at.height > 0;
        }
        std::filesystem::remove(file, error);
        return fresh;
    }

} // namespace

// The Display page's Side art, a picture's time while it is on (side_art.h): its pictures loaded (never made here: only
// the launcher's Tools > Make side art makes them, so a game never makes art as it plays; a notice says so while they are
// not made), and chosen as the page says (Follow the fighters: each player's fighter's portrait while they fight; Cover:
// the game's covers, which the launcher downloads; a notice says so where there is none)
void Port::SideArtFrame() {
#ifndef __ANDROID__
    static const SideArtPlan plan = ReadSideArtPlan(SideArtLines());
    // (the Side art picture row's choices, RegisterPortFeatures: 0 the game's order, then Follow the fighters where the
    // game has it, then the pictures by name, and last Cover and Two covers, all there is in a game with no pictures)
    static const std::vector<std::string> names = SideArtNames(plan);
    static const bool follows = TheGame().fighterName && std::any_of(plan.moments.begin(), plan.moments.end(), [](const SideArtMoment &m) { return m.Fighter(); });
    const int choice = FeatureValue("side_art_picture");
    const int covers = static_cast<int>(names.size()) + (plan.moments.empty() ? 0 : follows ? 2 : 1); // (Cover's number)
    const int cover = std::clamp(choice - covers + 1, 0, 2); // (1 Cover, 2 Two covers)
    if (!sideArtTried) {
        sideArtTried = true;
        // (pictures made before, for an older list, are shown until the launcher makes them again)
        if (!cover && !SideArtMade(SideArtFolder(), plan)) {
            shotSaid = "SIDE ART: MAKE IT ON THE LAUNCHER, TOOLS > MAKE SIDE ART";
            shotTicks = kSpeedTicks;
        }
        sideArt.Load(SideArtFolder());
    }
    if (!cover) {
        sideArtNoCover = false;
    } else if (!sideArt.HasCover() && !sideArtNoCover) {
        sideArtNoCover = true; // (said once each time it is chosen)
        shotSaid = "NO COVER FOR THIS GAME: SEE THE LAUNCHER, TOOLS > COVERS";
        shotTicks = kSpeedTicks;
    }
    int pick = -1;
    std::string left, right;
    if (follows && choice == 1) {
        const char *one = TheGame().fighterName(0), *two = TheGame().fighterName(1);
        left = one ? one : "";
        right = two ? two : "";
    } else if (const int named = choice - (follows ? 2 : 1); choice > 0 && named >= 0 && named < static_cast<int>(names.size())) {
        for (size_t i = 0; i < plan.moments.size(); i++) {
            if (SideArtLabel(plan.moments[i]) == names[named]) {
                pick = static_cast<int>(i);
            }
        }
    }
    sideArt.Choose(SideArtNow() == SideArtMode::Split, FeatureValue("side_art_size") == 1, pick, left, right, cover);
#endif
}

// The sound device's buffer, frames: small, so that little waits there. On Android it is a whole number of
// the device's own blocks (GameActivity.java's RECOMP_AUDIO_BURST, often 192 or 240), at least 10 ms of them:
// 256, the size elsewhere, is no multiple of those, and AAudio given it (with room for only two) ran short
// at a steady beat, a crackle every half second or so (Retroid Pocket 5). CPS2RECOMP_AUDIO_FRAMES sets it.
static int AudioFrames() {
    if (const char *forced = getenv("CPS2RECOMP_AUDIO_FRAMES"); forced && atoi(forced) > 0) {
        return atoi(forced);
    }
#ifdef __ANDROID__
    const char *burstText = getenv("RECOMP_AUDIO_BURST");
    const char *rateText = getenv("RECOMP_AUDIO_RATE");
    const int burst = burstText ? atoi(burstText) : 0;
    const int rate = rateText && atoi(rateText) > 0 ? atoi(rateText) : 48000;
    if (burst <= 0) {
        return rate / 50; // (not told: 20 ms, SDL's own choice on Android)
    }
    const int least = rate / 100;
    return std::max(1, (least + burst - 1) / burst) * burst;
#else
    return 256;
#endif
}

int RunWindowed(Port &port) {
    const int audioFrames = AudioFrames();
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, std::to_string(audioFrames).c_str());
    std::string sharedButtons; // (ArcadeRecomp: what the player chose for all Capcom games, neogeo-launcher/src/ag_buttons.h)
#ifdef AG_CPS_MODULE
    if (const char *files = getenv("AG_CPS_BUTTONS"); files && *files) {
        sharedButtons = std::string(files) + (*GameButtons() ? "-others.ini" : "-fighters.ini");
    }
#endif
    if (!port.opt.settingsPath.empty() || !sharedButtons.empty()) {
        g_bindings = LoadBindings(port.opt.settingsPath, Table(), sharedButtons);
    }
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    // (Show pictures folder, the model viewer's: the folder as a file:// address, its bytes outside the plain ones as %XX)
    SetFolderOpener([](const std::string &folder) {
        std::string url = "file://";
#ifdef _WIN32
        url += '/';
#endif
        for (const unsigned char c : folder) {
            const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '-' ||
                               c == '_' || c == '.' || c == '~' || c == ':';
            if (plain) {
                url += static_cast<char>(c);
            } else if (c == '\\') {
                url += '/';
            } else {
                static const char kHex[] = "0123456789ABCDEF";
                url += '%';
                url += kHex[c >> 4];
                url += kHex[c & 15];
            }
        }
        SDL_OpenURL(url.c_str());
    });
    // (controllers SDL doesn't know, issue #213: gamecontrollerdb.txt beside the program, in the launcher's folder or in
    // the game's own; recomp-common/gamepads.h)
    {
        const char *base = SDL_GetBasePath();
        const std::string mine = port.PlayerFolder();
        recomp::AddGamepadMappings({base ? std::filesystem::u8path(base) : std::filesystem::path(), LauncherFolder(),
                                    mine.empty() ? std::filesystem::path() : std::filesystem::u8path(mine)});
        recomp::MapUnknownJoysticks(); // (and any still unknown: an arcade stick in DirectInput mode)
    }
    // (the window: so many times the board's 224 lines, --scale's or the Display page's)
    const int scale = port.opt.scale > 0 ? port.opt.scale : WindowSize();
    // (the window's name: game.cfg's "title" where a game has one, else its name)
#ifdef AG_CPS_MODULE
    const char *title = "Arcade Games - " GAME_NAME;
#elif defined(GAME_TITLE)
    const char *title = GAME_TITLE;
#else
    const char *title = GAME_NAME;
#endif
    if (port.roms.patched) {
        title = PlayedName().c_str();
    }
    // (the picture's shape: the board's 384 x 224 shown 4:3 unless the Display page says otherwise, and as
    // much wider as the widest picture the game's sources may ask for; 4:3 for a picture that fills it)
    const int columns = TheGame().widestPicture ? std::clamp(TheGame().widestPicture(), +Video::kWidth, +Video::kMaxWidth) : Video::kWidth;
    auto windowShape = [](int across) {
        // (a vertical game's picture turned upright: Turned)
        const float picture = Turned() ? PictureShape(Video::kHeight, across, DisplayShape(), 3.0f / 4.0f * Video::kWidth / across)
                                       : PictureShape(across, Video::kHeight, DisplayShape(), 4.0f / 3.0f * across / Video::kWidth);
        // (with bezels or Side art on, 16:9 at least: the picture in the middle and they beside it)
        return BesideWanted() && DisplayShape() != Shape::Fill ? std::max(picture, 16.0f / 9.0f) : picture;
    };
    // (the window's height for so many times the board's lines: a third more for a picture stood upright, its rows the
    // board's columns)
    auto windowTall = [](int times) { return Turned() ? Video::kHeight * times * 4 / 3 : Video::kHeight * times; };
    // (in a Multi game run, a window where the game before's was: a full screen one is full screen as asked)
    Placement placed;
    const bool carried = !MultiGame().empty() && TakePlacement(placed) && !port.opt.fullscreen;
    const int windowHeight = carried ? placed.height : windowTall(scale);
    // The window, as an OpenGL window for a shader (shading.h: nothing else draws to it), `at` a place for it (`width`
    // 0: as wide as the picture's shape makes it)
    auto makeWindow = [&](bool opengl, const Placement *at, int width, int height, bool fullscreen) {
        const SDL_PropertiesID properties = SDL_CreateProperties();
        SDL_SetStringProperty(properties, SDL_PROP_WINDOW_CREATE_TITLE_STRING, title);
        SDL_SetNumberProperty(properties, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, width > 0 ? width : std::lround(height * windowShape(columns)));
        SDL_SetNumberProperty(properties, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, height);
        if (at) {
            SDL_SetNumberProperty(properties, SDL_PROP_WINDOW_CREATE_X_NUMBER, at->x);
            SDL_SetNumberProperty(properties, SDL_PROP_WINDOW_CREATE_Y_NUMBER, at->y);
        } else {
#ifndef __ANDROID__
            // (on the Arcade monitor page's screen)
            const SDL_DisplayID display = GameDisplay();
            SDL_SetNumberProperty(properties, SDL_PROP_WINDOW_CREATE_X_NUMBER, SDL_WINDOWPOS_CENTERED_DISPLAY(display));
            SDL_SetNumberProperty(properties, SDL_PROP_WINDOW_CREATE_Y_NUMBER, SDL_WINDOWPOS_CENTERED_DISPLAY(display));
#endif
        }
#ifdef __ANDROID__
        fullscreen = true; // (a phone's whole screen, its bars hidden)
        const bool fullscreenNow = true;
#else
        // (an arcade resolution: made a window, given its mode, then made full screen; a borderless window: made a
        // window, then made to cover the screen)
        const bool borderless = fullscreen && BorderlessFullScreen();
        const bool fullscreenNow = fullscreen && ArcadeResolution() == ArcadeMode::Off && !borderless;
#endif
        SDL_SetNumberProperty(properties, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER,
                              SDL_WINDOW_RESIZABLE | (fullscreenNow ? SDL_WINDOW_FULLSCREEN : 0) | (at && at->maximized ? SDL_WINDOW_MAXIMIZED : 0) |
                                  (opengl ? SDL_WINDOW_OPENGL : 0) | (getenv("CPS2RECOMP_HIDDEN_WINDOW") ? SDL_WINDOW_HIDDEN : 0)); // (hidden: for tests)
        SDL_Window *made = SDL_CreateWindowWithProperties(properties);
        SDL_DestroyProperties(properties);
        recomp::sdl::SetWindowIcon(made, kIconPng, kIconPngSize); // (assets/icon: the task bar's, a Linux desktop's)
#ifndef __ANDROID__
        if (made) {
            Arcade().SetFullscreen(made, ArcadeChosen(), fullscreen && !borderless);
            if (borderless) {
                // (made again, for or without a shader: as large as the screen again, where it was before kept)
                if (g_borderless.On()) {
                    recomp::sdl::BorderlessWindow::Cover(made, GameDisplay());
                } else {
                    GoFullScreen(made, true);
                }
            } else if (fullscreen && !fullscreenNow) {
                SDL_SetWindowFullscreen(made, true);
            }
        }
#endif
        // (in front: on macOS a program started by one that is not, as the launcher is behind a Multi game run's
        // last game, opens behind the other windows)
        if (made && !getenv("CPS2RECOMP_HIDDEN_WINDOW")) {
            SDL_RaiseWindow(made);
        }
        return made;
    };
    // The picture goes to the window through SDL's GPU API, or through SDL's renderer where there is no
    // device for that (and the dummy video driver of the tests has none) or when asked: --renderer sdl. With a
    // shader preset chosen (the Display page's Shader, or --shader) it goes through the preset with OpenGL instead,
    // where librashader is beside the game and makes the preset; else as without one.
    Presenter presenter;
    std::string presentError;
    const bool wantGpu = port.opt.renderer != "sdl" && strcmp(SDL_GetCurrentVideoDriver(), "dummy") != 0;
    const bool canShade = strcmp(SDL_GetCurrentVideoDriver(), "dummy") != 0;
    std::string preset = canShade ? port.ShaderPreset() : "";
    int shaderValue = FeatureValue("display_shader");
    std::string shaderError;
    if (!preset.empty() && !Shading::Available(shaderError)) {
        fprintf(stderr, "shader: %s; the picture is drawn without it\n", shaderError.c_str());
        preset.clear();
    }
    // (with the CRT output on, always full screen on it: a window there would be larger than its few lines)
    SDL_Window *window = makeWindow(!preset.empty(), carried ? &placed : nullptr, 0, windowHeight,
                                    port.opt.fullscreen || ArcadeResolution() != ArcadeMode::Off);
    // (opened as the preset says, or as without one when that fails)
    auto openPresenter = [&]() {
        if (!preset.empty()) {
            if (presenter.OpenShaded(window, preset, shaderError)) {
                return true;
            }
            fprintf(stderr, "shader %s: %s; the picture is drawn without it\n", preset.c_str(), shaderError.c_str());
            preset.clear();
            // (an OpenGL window is drawn to by nothing else: one that is not, where this one is)
            Placement at;
            int width = 0;
            SDL_GetWindowPosition(window, &at.x, &at.y);
            SDL_GetWindowSize(window, &width, &at.height);
            at.maximized = SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED;
            const bool fullscreen = IsFullScreen(window);
            SDL_DestroyWindow(window);
            window = makeWindow(false, &at, width, at.height, fullscreen);
            if (!window) {
                presentError = SDL_GetError();
                return false;
            }
        }
        return presenter.Open(window, wantGpu, presentError);
    };
    presenter.SetVsync(FeatureOn("display_vsync")); // (kept when it is opened again)
    if (!window || !openPresenter()) {
        fprintf(stderr, "SDL window: %s\n", window ? presentError.c_str() : SDL_GetError());
        return 1;
    }
    if (wantGpu && !presenter.UsesGpu() && !presenter.Shaded()) {
        fprintf(stderr, "no GPU device (%s): the picture goes through SDL's renderer\n", presentError.c_str());
    }
    auto sayPresenter = [&]() {
        if (presenter.Shaded() && getenv("CPS2RECOMP_SHADER_SHOT")) {
            presenter.Shader()->keepLast = true;
        }
        if (port.opt.stats || ArcadeResolution() != ArcadeMode::Off) {
            fprintf(stderr, "picture: %s\n", presenter.Shaded()  ? ("OpenGL, shader " + preset).c_str()
                                             : presenter.UsesGpu() ? SDL_GetGPUDeviceDriver(presenter.Device())
                                                                   : SDL_GetRendererName(presenter.Renderer()));
        }
    };
    sayPresenter();
    // The Display page's Shader changed in the menu: another preset in the same window, or the window made again
    // for or without OpenGL, where it is and as large
    auto followShader = [&]() {
        const int value = FeatureValue("display_shader");
        if (value == shaderValue || !port.opt.shader.empty() || !canShade) {
            return;
        }
        shaderValue = value;
        std::string next = port.ShaderPreset();
        if (!next.empty() && !Shading::Available(shaderError)) {
            fprintf(stderr, "shader: %s; the picture is drawn without it\n", shaderError.c_str());
            next.clear();
        }
        if (next == preset) {
            return;
        }
        if (!next.empty() && presenter.Shaded()) {
            if (presenter.SetPreset(next, shaderError)) {
                preset = next;
                sayPresenter();
            } else {
                fprintf(stderr, "shader %s: %s; the one before is kept\n", next.c_str(), shaderError.c_str());
            }
            return;
        }
        Placement at;
        int width = 0;
        SDL_GetWindowPosition(window, &at.x, &at.y);
        SDL_GetWindowSize(window, &width, &at.height);
        at.maximized = SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED;
        const bool fullscreen = IsFullScreen(window);
        port.gpuPicture.Close(); // (its resources are the presenter's device's)
        for (auto &g : port.guestPictures) {
            g.picture->Close();
        }
        presenter.Close();
        SDL_DestroyWindow(window);
        preset = next;
        window = makeWindow(!preset.empty(), &at, width, at.height, fullscreen);
        if (!window || !openPresenter()) {
            fprintf(stderr, "SDL window: %s\n", window ? presentError.c_str() : SDL_GetError());
            port.quit = true;
            return;
        }
        sayPresenter();
    };

    // Sound: how much is kept waiting to be played (seconds), and how much is too much. The device is asked
    // for small buffers, so that little waits there either. (CPS2RECOMP_AUDIO_LOG: what is waiting, printed
    // once a second, and nothing heard.)
    // (A device taking bigger blocks, Android's, needs more waiting: each frame's sound comes all at once,
    // and a block must find what it takes.)
    const double kAudioWaiting = std::max(0.028, 0.012 + 2.0 * audioFrames / 48000), kAudioMost = std::max(0.11, kAudioWaiting + 0.08);
    const bool audioLog = getenv("CPS2RECOMP_AUDIO_LOG") != nullptr;
    double audioLeast = 1;
    int audioDropped = 0;
    // (--mute starts with no sound; the menu's Sound row switches it on, so the device is opened all the same)
    SDL_AudioStream *audio = nullptr;
    SoundFilter soundFilter; // (the menu's Sound filter: sound_filter.h)
    port.menu.muted = port.opt.mute;
    bool silent = false;
    {
        const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, QSound::kSampleRate};
        audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (audio) {
            SDL_ResumeAudioStreamDevice(audio);
            if (audioLog) {
                SDL_AudioSpec device{};
                int frames = 0;
                SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(audio), &device, &frames);
                fprintf(stderr, "audio: device %d Hz, %d channels, %d frames a buffer (%s)\n", device.freq, device.channels, frames, SDL_GetCurrentAudioDriver());
            }
        } else {
            fprintf(stderr, "Audio: %s\n", SDL_GetError());
        }
    }
    // The custom soundtrack (soundtrack.h): a stream of its own, at its files' rate, opened when it first plays
    SDL_AudioStream *music = nullptr;
    SDL_AudioSpec musicSpec{SDL_AUDIO_F32, 2, 0};
    std::vector<float> musicMade;
    bool musicSilent = false;

    GamepadSlots controllers;
    OnlinePadQueue onlinePads;
    const auto &gamepads = controllers.Pads();
    // Each player's gamepad: those the launcher's Controllers page gave a player, then the rest in their seats' order
    // (recomp-common bindings.h: [controllers]); given out again when one comes or goes, not every frame
    recomp::PadChoices padChoices = port.opt.settingsPath.empty() ? recomp::PadChoices{} : recomp::LoadPadChoices(port.opt.settingsPath);
#ifdef AG_CPS_MODULE
    // (Arcade Games: chosen once for every game, on the launcher's controls page)
    const auto padOwners = ag::keyboards::parse_owners(std::getenv("AG_PLAYER_PADS"));
    for (size_t player = 0; player < padOwners.size(); player++) {
        if (!padOwners[player].empty()) {
            padChoices.player[padOwners[player]] = static_cast<int>(player);
        }
    }
#ifdef _WIN32
    // (only when somebody has a keyboard of their own: else nothing is asked of Windows)
    if (ag::keyboards::any(ag::keyboards::parse_owners(std::getenv("AG_PLAYER_KEYBOARDS")))) {
        SDL_SetWindowsMessageHook([](void *, MSG *msg) {
            ag::keyboards::message(msg->message, msg->lParam);
            return true;
        }, nullptr);
        ag::keyboards::start();
    }
#endif
#endif
    SDL_Gamepad *playerPads[recomp::kBindMaxPlayers] = {};
    int padsGivenFor = -1; // (the players they were given out for; -1: to do again)
    auto playerOf = [&](SDL_JoystickID id) {
        for (int player = 0; player < recomp::kBindMaxPlayers; player++) {
            if (playerPads[player] && SDL_GetGamepadID(playerPads[player]) == id) {
                return player;
            }
        }
        return -1;
    };
    // The in-game menu: opened and closed by Esc, F1, a gamepad stick's click or its Start and Select
    // together (the game is left from its "Quit game"). While it is open the game stands still and the
    // controls work the menu; buttons held as it closes do not reach the game until let go.
    std::vector<uint32_t> menuBase, menuPicture, shown;
    uint32_t menuWidth = 0, menuHeight = 0;
    // (the menu's picture's size where it is drawn on the screen's own pixels: Port::MenuPicture; 0: as usual)
    int menuWantWidth = 0, menuWantHeight = 0;
    bool menuDirty = false;
    arcaderecomp::PadUsed padUsed; // (the controller used last, or the keyboard and mouse: the menu shows its buttons)
    uint64_t menuMoves = 0;        // (when a menu with a long text going by is drawn again)
    uint16_t previousPad = 0, heldAtClose = 0;
    recomp::MenuRepeat menuRepeat; // (the arrows held go on through the rows and the choices)
    int triggerHeld = 0;
    // (the practice point's left shoulder: when it went down, 0 if not waiting; tapped, back to the point; held
    // kPointHold, the point set. And the left trigger once it has made a chord with the shoulder: not rewind until let go)
    constexpr uint64_t kPointHold = 500; // milliseconds
    uint64_t shoulderDownAt = 0;
    bool triggerChorded = false;
    recomp::sdl::MenuChord menuChord; // a gamepad's Start and Select (Back) together: the menu
    // (where the menu's picture was last shown, in the window's pixels, for the mouse: recomp-common/menu_sdl.h)
    recomp::sdl::MenuPlace menuPlace;
    recomp::sdl::MenuPlace gamePlace; // (and the game's picture, for a match replay's bar)
    // (with the zoom's shortcuts on, the left stick's click opens the menu when it is let go, unless a shoulder was
    // pressed while it was held: then it was the zoom's)
    bool stickWaiting = false;
    auto syncGamepads = [&] {
        if (controllers.SetEnabled(!FeatureOn("keyboard_only"))) {
            stickWaiting = false;
            onlinePads.Clear();
            padsGivenFor = -1;
        }
    };
    auto toggleMenu = [&]() {
        if (port.LobbyOpen()) {
            return; // (it has its own: Esc, or a controller's B, asks whether to close it)
        }
        if (port.net) {
            // (online: the game goes on for both players; Esc gives up a wait, and in a match opens the match's own menu
            // over it, pressed twice, or asks whether to leave when there is nothing to choose: Port::OpenOnlineMenu)
            if (port.connecting && !port.net->Arcade()) {
                port.LeaveOnline();
            } else if (port.menu.IsOpen() || port.leaving) {
                port.menu.Close();
                port.leaving = false;
            } else if (port.MenuAsked()) {
                port.OpenOnlineMenu();
            }
            return;
        }
        if (port.menu.IsOpen()) {
            port.menu.Close();
        } else {
            port.MenuPicture(menuBase, menuWidth, menuHeight, menuWantWidth, menuWantHeight);
            port.menu.Open(true);
            menuDirty = true;
        }
    };
    // Online, the chat (Port::typing): T on the keyboard, the right stick's click or the touch screen's Chat button
    // opens a line to type, and the system's text input with it (on a Steam Deck or a phone, its own on-screen
    // keyboard); Enter sends it, Esc (or the click again) puts it away. Meanwhile the keyboard is the chat's, and after
    // it, not the game's until every key is let go (the Enter that sent it is not the game's Start).
    uint64_t openedByT = 0; // (when T opened it: its own letter, if the system sends it as text too, is not the line's)
    bool keysAfterChat = false;
    auto chatOpen = [&](bool open) {
        if (open == port.typing || (open && (!port.net || port.connecting || port.leaving || port.menu.IsOpen()))) {
            return;
        }
        port.typing = open;
        port.typed.clear();
        if (open) {
            int w = 0, h = 0;
            SDL_GetWindowSize(window, &w, &h);
            const SDL_Rect area{0, h * 3 / 4, w / 2, h / 12};
            SDL_SetTextInputArea(window, &area, 0);
            SDL_StartTextInput(window);
        } else {
            SDL_StopTextInput(window);
            keysAfterChat = true;
        }
    };
    auto quickState = [&](bool save) {
        if (port.net) {
            return; // (online: no save states)
        }
        std::string error;
        const std::string path = port.StatePath(port.menu.Slot());
        const std::string slot = "SLOT " + std::to_string(port.menu.Slot());
        std::error_code missing;
        if (!save && !std::filesystem::exists(std::filesystem::u8path(path), missing)) {
            port.Say(slot + " IS EMPTY");
        } else if (save ? port.SaveState(path, error) : port.LoadState(path, error)) {
            port.Say((save ? "SAVED TO " : "LOADED ") + slot);
        } else {
            port.Say(slot + (save ? " COULD NOT BE SAVED" : " CANNOT BE LOADED"));
            fprintf(stderr, "state %d: %s\n", port.menu.Slot(), error.c_str());
        }
    };
    // A Multi game run (the launcher's Multi game page): N or a gamepad's left shoulder for the next game, F or
    // the left trigger held to fast-forward (each when the player has not given it to the game)
    const bool multi = !MultiGame().empty();
    // (a touch screen's controls: touch.h)
    TouchControls touch;
    std::vector<uint32_t> touchPicture;
    // (online in the window look: the menu over the game, which goes on, drawn at the screen's size on the overlay)
    std::vector<uint32_t> onlineMenuPicture, onlineMenuWhite;
    int onlineMenuWidth = 0, onlineMenuHeight = 0;
    arcaderecomp::OverGame words; // (ArcadeRecomp: what is written over the game, on that overlay when nothing else has it)
    Uint64 wordsNext = 0;
    bool wordsShown = false;
    Uint64 onlineMenuNext = 0;
    bool onlineMenuShown = false;
    // (ArcadeRecomp: the wait for a match, over the whole window: lobby_card.h; and the match's code as last copied)
    arcaderecomp::LobbyCard lobby;
    std::string codeCopied;
    int touchKeptWidth = 0, touchKeptHeight = 0; // (the touch controls' picture's size, put back when the menu closes)
    // (the menu's Zoom row, as last seen: a change there is the camera's, and a zoom's press is the row's)
    int zoomRow = port.zoom.Choice();
    const double kFrameNs = 1e9 / Machine::kFramesPerSecond;
    uint64_t nextFrame = SDL_GetTicksNS();
    // (Early frame, the Game page's: the wait for the board's next frame cut short by a press or a release of the
    // players' controls, so the frame that reads it starts at once. The controls as the keys and the gamepads are held,
    // each player's in 16 bits: as they were when the frame before read them, and as they are while it waits)
    const auto controlsHeld = [&]() {
        int keyCount = 0;
        const bool *keys = SDL_GetKeyboardState(&keyCount);
        uint64_t held = 0;
        for (int player = 0; player < Players() && player < Machine::kMaxPlayers; player++) {
            uint16_t one = keyboard.Read(keys, player, false, false);
            if (player < recomp::kBindMaxPlayers && playerPads[player]) {
                one |= ReadGamepad(playerPads[player], player);
            }
            held |= static_cast<uint64_t>(one) << (16 * player);
        }
        return held;
    };
    uint64_t controlsRead = 0, controlsBefore = 0; // (the last frame's, and the frame's before it)
    bool again = false, settles = false; // (the last frame to be run again with what came just after its press: early_frame.h; and for the last time)
    uint64_t earlyFrames = 0; // (how many frames a press started early: the log, as the game ends)
    bool running = true;
    // The CRT picture (the menu's command: recomp-common's crt_picture.h): a test grid in place of the game, which
    // doesn't run meanwhile; the player's presses its own
    recomp::sdl::CrtPictureAdjust crtPicture;
    // The menu's Set up buttons (recomp-common's button_panel.h): over the menu, which stays open, every key and gamepad
    // event its until it closes; what it sets goes into the bindings at once and into settings.ini
    recomp::sdl::ButtonSetup buttonSetup;
    // (online, in place of the match's menu while it is open: the game goes on under it)
    port.onlinePanel = [&](uint32_t *pixels, int w, int h) {
        if (!buttonSetup.IsOpen()) {
            return false;
        }
        buttonSetup.Draw(pixels, w, h, SDL_GetTicks(), port.menu.Compact(), port.menu.Font());
        return true;
    };
    struct PanelGone { // (it draws what is this function's own: gone with it)
        Port &port;
        ~PanelGone() {
            port.onlinePanel = [](uint32_t *, int, int) { return false; };
            port.menu.SetPad(nullptr);
        }
    } panelGone{port};
    auto buttonSetupEvent = [&](const SDL_Event &ev) {
        switch (ev.type) {
        case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: case SDL_EVENT_TEXT_INPUT:
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP: case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        case SDL_EVENT_MOUSE_MOTION: case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: case SDL_EVENT_MOUSE_WHEEL:
            break;
        default:
            return false; // (a window's, a gamepad coming or going, quitting: as always)
        }
        const recomp::sdl::ButtonSetup::Result result = buttonSetup.Event(ev, window, &menuPlace);
        menuDirty = true;
        if (result == recomp::sdl::ButtonSetup::Result::Done) {
            const bool gamepad = buttonSetup.Gamepad();
            const auto changed = recomp::sdl::ApplyButtonSetup(g_bindings, Table().table, buttonSetup.Player(), gamepad, buttonSetup.Given());
            if (!changed.empty() && !port.opt.settingsPath.empty()) {
                recomp::Ini file(port.opt.settingsPath);
                file.load();
                for (const auto &[player, action] : changed) {
                    file.set(recomp::BindingSection(gamepad, player), Table().table.actions[action].name,
                             gamepad ? recomp::PadText(g_bindings.pad[player][action]) : recomp::KeyText(g_bindings.key[player][action]));
                }
                file.save();
            }
            port.menu.Note(recomp::i18n::Tr(changed.empty() ? "Your buttons are as they were." : "Your buttons are set."));
        }
        return true;
    };
    std::vector<uint32_t> crtGrid;
    auto crtPress = [&](recomp::sdl::CrtAction action) {
        using Result = recomp::sdl::CrtPictureAdjust::Result;
        const Result result = crtPicture.Press(action, SDL_GetTicksNS());
        if (result == Result::Kept) {
            recomp::sdl::SaveCrtGeometry(crtPicture.Now());
            if (crtPicture.Applied() != crtPicture.Now()) {
                Arcade().SetGeometry(crtPicture.Now());
            }
        } else if (result == Result::Cancelled && crtPicture.Applied() != crtPicture.Was()) {
            Arcade().SetGeometry(crtPicture.Was());
        }
        if (result != Result::Open) {
            nextFrame = SDL_GetTicksNS();
            Arcade().Menu(); // (its time not the game's)
        }
    };
    // (an event of the CRT picture's: true where it took it)
    auto crtEvent = [&](const SDL_Event &ev) {
        using recomp::sdl::CrtAction;
        if (ev.type == SDL_EVENT_KEY_DOWN) {
            switch (ev.key.scancode) {
            case SDL_SCANCODE_LEFT: crtPress(CrtAction::Left); break;
            case SDL_SCANCODE_RIGHT: crtPress(CrtAction::Right); break;
            case SDL_SCANCODE_UP: crtPress(CrtAction::Up); break;
            case SDL_SCANCODE_DOWN: crtPress(CrtAction::Down); break;
            case SDL_SCANCODE_Q: crtPress(CrtAction::Narrower); break;
            case SDL_SCANCODE_E: crtPress(CrtAction::Wider); break;
            case SDL_SCANCODE_DELETE: case SDL_SCANCODE_BACKSPACE: crtPress(CrtAction::Reset); break;
            case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: if (!ev.key.repeat) crtPress(CrtAction::Keep); break;
            case SDL_SCANCODE_ESCAPE: if (!ev.key.repeat) crtPress(CrtAction::Cancel); break;
            default: break;
            }
            return true;
        }
        if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
            switch (ev.gbutton.button) {
            case SDL_GAMEPAD_BUTTON_DPAD_LEFT: crtPress(CrtAction::Left); break;
            case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: crtPress(CrtAction::Right); break;
            case SDL_GAMEPAD_BUTTON_DPAD_UP: crtPress(CrtAction::Up); break;
            case SDL_GAMEPAD_BUTTON_DPAD_DOWN: crtPress(CrtAction::Down); break;
            case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: crtPress(CrtAction::Narrower); break;
            case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: crtPress(CrtAction::Wider); break;
            case SDL_GAMEPAD_BUTTON_WEST: crtPress(CrtAction::Reset); break;
            case SDL_GAMEPAD_BUTTON_SOUTH: crtPress(CrtAction::Keep); break;
            case SDL_GAMEPAD_BUTTON_EAST: case SDL_GAMEPAD_BUTTON_BACK: crtPress(CrtAction::Cancel); break;
            default: break;
            }
            return true;
        }
        return ev.type == SDL_EVENT_KEY_UP || ev.type == SDL_EVENT_GAMEPAD_BUTTON_UP || ev.type == SDL_EVENT_GAMEPAD_AXIS_MOTION ||
               ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_UP || ev.type == SDL_EVENT_TEXT_INPUT;
    };
    port.called = [&padUsed](uint32_t what) {
        if (what > 0xFFFF) {
            const bool menu = what == Port::kOpensMenu;
            return padUsed.now ? arcaderecomp::Printed(padUsed.Kind(), menu ? SDL_GAMEPAD_BUTTON_GUIDE : SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)
                               : recomp::KeyText(menu ? SDL_SCANCODE_ESCAPE : SDL_SCANCODE_BACKSPACE);
        }
        for (int action = 0; action < Table().table.count; action++) {
            if (Table().bits[action] != what) {
                continue;
            }
            const PadInput input = g_bindings.pad[0][action];
            const SDL_Scancode key = g_bindings.key[0][action];
            return !padUsed.now        ? key == SDL_SCANCODE_UNKNOWN ? std::string() : recomp::KeyText(key)
                   : input.button >= 0 ? arcaderecomp::Printed(padUsed.Kind(), static_cast<SDL_GamepadButton>(input.button))
                                       : arcaderecomp::PrintedTrigger(padUsed.Kind(), input.axis);
        }
        return std::string();
    };
    while (running && !port.quit && (port.opt.frames == 0 || port.frame < port.opt.frames)) {
        SDL_Event ev;
        const bool menuWasOpen = port.menu.IsOpen() || port.leaving;
#ifdef AG_CPS_MODULE
        arcaderecomp::TestPads();
#endif
        syncGamepads();
        if (port.typing && (!port.net || port.connecting)) {
            chatOpen(false); // (the match over, or waited for again)
        }
        port.byPad = padUsed.now;
        // (ArcadeRecomp, for tests: AG_TEST_CLICK=X,Y@MS, a click there so long after the start; the mouse itself is somebody's)
        if (static const char *click = getenv("AG_TEST_CLICK"); click) {
            int cx = 0, cy = 0, ms = 0;
            if (sscanf(click, "%d,%d@%d", &cx, &cy, &ms) != 3) {
                click = nullptr;
            } else if (SDL_GetTicks() >= static_cast<Uint64>(ms)) {
                SDL_Event made{};
                made.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
                made.button.windowID = SDL_GetWindowID(window);
                made.button.which = 1, made.button.button = SDL_BUTTON_LEFT, made.button.down = true, made.button.clicks = 1;
                made.button.x = static_cast<float>(cx), made.button.y = static_cast<float>(cy);
                SDL_PushEvent(&made);
                click = nullptr;
            }
        }
        while (SDL_PollEvent(&ev)) {
            if ((ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || ev.type == SDL_EVENT_GAMEPAD_BUTTON_UP) &&
                !controllers.Has(ev.gbutton.which)) {
                continue;
            }
            if (const bool pad = padUsed.now; padUsed.Heard(ev), pad != padUsed.now || (pad && ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN)) {
                port.menu.SetPad(padUsed.now ? &padUsed : nullptr); // (its buttons shown while one is used, and only then)
                menuDirty = true;
            }
            if (touch.Event(ev)) {
                continue;
            }
            if (crtPicture.IsOpen() && crtEvent(ev)) {
                continue;
            }
            if (buttonSetup.IsOpen() && buttonSetupEvent(ev)) {
                continue;
            }
            if (port.typing && ev.type == SDL_EVENT_TEXT_INPUT) {
                if (openedByT && SDL_GetTicks() - openedByT < 250 && (!strcmp(ev.text.text, "t") || !strcmp(ev.text.text, "T"))) {
                    openedByT = 0;
                    continue;
                }
                openedByT = 0;
                for (const char *c = ev.text.text; *c; c++) {
                    if (*c >= 32 && *c < 127 && port.typed.size() < Netplay::kChatMost) {
                        port.typed += *c;
                    }
                }
                continue;
            }
            if (port.typing && ev.type == SDL_EVENT_KEY_DOWN) {
                if (ev.key.scancode == SDL_SCANCODE_RETURN || ev.key.scancode == SDL_SCANCODE_KP_ENTER) {
                    // (put away first: Say() ends the typing itself, and chatOpen(false) after it did nothing, so the
                    // Enter still held went to the game as Start, and the system's text input stayed open)
                    const std::string line = port.typed;
                    chatOpen(false);
                    port.typed = line;
                    port.Say();
                } else if (ev.key.scancode == SDL_SCANCODE_ESCAPE || ev.key.scancode == SDL_SCANCODE_AC_BACK) {
                    chatOpen(false);
                } else if (ev.key.scancode == SDL_SCANCODE_BACKSPACE && !port.typed.empty()) {
                    port.typed.pop_back();
                }
                continue; // (every other key the line's, as text)
            }
            // (ArcadeRecomp: the lobby's keys, buttons and clicks; full screen, a picture and the window's own are not)
            if (port.LobbyOpen() && lobby.Event(ev)) {
                continue;
            }
            if ((ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) || ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                port.LagPressed(ev.common.timestamp); // (the input lag readout: Port::Lag)
            }
            // Hotkeys (recomp-common/hotkey.h): while the menu asks for one (H or Y on an option's row), the key or button
            // pressed is the answer, any but those that play the game; in the game (not online: the match decides its
            // options), a hotkey steps its option and says what it is now
            if (port.menu.HotkeyListen(ev, [&](recomp::Hotkey hotkey) -> std::string {
                    if (hotkey.key != SDL_SCANCODE_UNKNOWN && KeyBound(hotkey.key)) {
                        return "That key plays the game.";
                    }
                    if (hotkey.button != SDL_GAMEPAD_BUTTON_INVALID && ButtonBound(hotkey.button)) {
                        return "That button plays the game.";
                    }
                    return "";
                })) {
                menuDirty = true;
                continue;
            }
            if (!port.net && !port.menu.IsOpen()) {
                if (std::string said = port.menu.HotkeyPress(ev); !said.empty()) {
                    for (size_t n = 0; n < said.size() && !port.menu.Font(); n++) { // (in capitals, as the rest said at the bottom)
                        said[n] = static_cast<char>(toupper(static_cast<unsigned char>(said[n])));
                    }
                    port.Said(said.c_str());
                    continue;
                }
            }
            // The mouse in the menu: over a row chooses it, a click confirms, the right button goes back, the wheel
            // goes up and down (a touch is the touch controls': touch.h)
            if (Menu::Action action; port.menu.Mouse(ev, window, menuPlace, action)) {
                port.MenuAct(action);
                syncGamepads(); // a click can change the device choice before the next queued button event
                menuDirty = true;
                if (!port.menu.IsOpen()) {
                    heldAtClose = previousPad;
                }
                continue;
            }
            // A match replay's bar (Port::MatchMouse), while one plays: its buttons, the timeline, the picture to stop and play
            if (port.matches.playing && (ev.type == SDL_EVENT_MOUSE_MOTION || ev.type == SDL_EVENT_MOUSE_WHEEL ||
                                         ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_UP)) {
                using Mouse = MatchReplay::Mouse;
                Mouse what = Mouse::Move;
                SDL_MouseID mouse = ev.motion.which;
                float px = ev.motion.x, py = ev.motion.y;
                int wheel = 0;
                bool ours = true;
                if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                    what = Mouse::Wheel;
                    mouse = ev.wheel.which;
                    px = ev.wheel.mouse_x, py = ev.wheel.mouse_y;
                    wheel = ev.wheel.integer_y * (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1);
                    ours = wheel != 0;
                } else if (ev.type != SDL_EVENT_MOUSE_MOTION) {
                    what = ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? Mouse::Down : Mouse::Up;
                    mouse = ev.button.which;
                    px = ev.button.x, py = ev.button.y;
                    ours = ev.button.button == SDL_BUTTON_LEFT;
                }
                // (a button let go is heard with the menu open too, or it would stay held)
                if (ours && mouse != SDL_TOUCH_MOUSEID && gamePlace.w > 0 && gamePlace.h > 0 && (what == Mouse::Up || !port.menu.IsOpen())) {
                    const float density = SDL_GetWindowPixelDensity(window);
                    float x = 0, y = 0;
                    gamePlace.ToMenu(px * (density > 0 ? density : 1.0f), py * (density > 0 ? density : 1.0f), x, y);
                    if (port.MatchMouse(what, x, y, wheel)) {
                        toggleMenu();
                    }
                }
                continue;
            }
            // (online, Esc's question: the right button leaves it, as Back does)
            if (port.leaving && ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.which != SDL_TOUCH_MOUSEID &&
                ev.button.button == SDL_BUTTON_RIGHT) {
                port.LeaveQuestion(recomp::kMenuBack);
                continue;
            }
            switch (ev.type) {
            case SDL_EVENT_QUIT:
                port.KeepPicture(); // (the launcher's tile of the game: its last picture)
                running = false;
                break;
            case SDL_EVENT_KEY_DOWN:
                if (!port.menu.IsOpen() && !ev.key.repeat &&
                    (ev.key.scancode == SDL_SCANCODE_Q || ev.key.scancode == SDL_SCANCODE_E || ev.key.scancode == SDL_SCANCODE_W) &&
                    KeyZoomHeld(SDL_GetKeyboardState(nullptr))) {
                    if (ev.key.scancode == SDL_SCANCODE_W) {
                        port.zoom.Both();
                    } else {
                        port.zoom.Press(ev.key.scancode == SDL_SCANCODE_E ? 1 : 0);
                    }
                } else if (recomp::sdl::MenuKey(ev.key.scancode, !KeyBound(SDL_SCANCODE_TAB))) {
                    // (AC_BACK: a phone's Back; online, held down is not pressed again: Port::MenuAsked)
                    if (!port.net || !ev.key.repeat) {
                        toggleMenu();
                    }
                } else if (KeyBound(ev.key.scancode)) {
                    // (a key the player has given to the game does only that)
                } else if (port.net && ev.key.scancode == SDL_SCANCODE_T && !ev.key.repeat) {
                    chatOpen(true);
                    openedByT = port.typing ? SDL_GetTicks() : 0;
                } else if (multi && !port.menu.IsOpen() && ev.key.scancode == SDL_SCANCODE_N && !ev.key.repeat) {
                    port.Key('n');
                } else if (ev.key.scancode == SDL_SCANCODE_F5 || ev.key.scancode == SDL_SCANCODE_F9 || ev.key.scancode == SDL_SCANCODE_F8) {
                    // F5 keeps the game in the slot, F9 goes back to it (F8 too, as the Neo Geo games had it); F6 / F7: the
                    // slot before, the next
                    if (!port.menu.IsOpen() && !ev.key.repeat) {
                        quickState(ev.key.scancode == SDL_SCANCODE_F5);
                    }
                } else if (ev.key.scancode == SDL_SCANCODE_F6 || ev.key.scancode == SDL_SCANCODE_F7) {
                    port.menu.SetSlot(port.menu.Slot() + (ev.key.scancode == SDL_SCANCODE_F7 ? 1 : -1));
                    if (!port.net) {
                        port.Say("SLOT " + std::to_string(port.menu.Slot()));
                    }
                } else if (!port.menu.IsOpen() && ev.key.scancode == SDL_SCANCODE_P && !ev.key.repeat) {
                    port.Key('p'); // stops the game, and starts it again
                } else if (!port.menu.IsOpen() && ev.key.scancode == SDL_SCANCODE_O) {
                    port.Key('o'); // on by one frame (held: frame after frame)
                } else if (ev.key.scancode == SDL_SCANCODE_MINUS || ev.key.scancode == SDL_SCANCODE_EQUALS) {
                    port.Key(ev.key.scancode == SDL_SCANCODE_MINUS ? '-' : '='); // slower, faster
                } else if (!port.menu.IsOpen() && ev.key.scancode == SDL_SCANCODE_BACKSPACE && !ev.key.repeat) {
                    port.Key('k', kKeyRestart);
                } else if (!port.menu.IsOpen() && ev.key.scancode == SDL_SCANCODE_BACKSLASH && !ev.key.repeat) {
                    port.Key('k', kKeyExtra);
                } else if (!port.menu.IsOpen() && ev.key.scancode == SDL_SCANCODE_RIGHTBRACKET && !ev.key.repeat) {
                    port.Key(']'); // (the practice point set: port.h, Practice)
                } else if (ev.key.scancode == SDL_SCANCODE_F4 && !ev.key.repeat && !(ev.key.mod & SDL_KMOD_ALT)) {
                    // (the speedrun timer: started or stopped; with Shift, set back to nothing. In the menu and online
                    // too, as it only watches; not Alt+F4, which closes the window on Windows)
                    if (ev.key.mod & SDL_KMOD_SHIFT) {
                        port.TimerReset();
                    } else {
                        port.TimerStartStop();
                    }
                } else if (ev.key.scancode == SDL_SCANCODE_F11 || ev.key.scancode == SDL_SCANCODE_F12 || ev.key.scancode == SDL_SCANCODE_RETURN) {
                    using Shortcut = KeyboardInput::Shortcut;
                    switch (keyboard.KeyDown(ev.key.scancode, ev.key.mod, ev.key.repeat)) {
                    case Shortcut::Fullscreen:
#ifdef __ANDROID__
                        SDL_SetWindowFullscreen(window, !IsFullScreen(window));
#else
                        GoFullScreen(window, !IsFullScreen(window));
                        SDL_setenv_unsafe("AG_CPS_FULL_NOW", IsFullScreen(window) ? "1" : "0", 1); // (Arcade Games keeps it: ag_cps_worker.cpp)
#endif
                        break;
                    case Shortcut::Screenshot: port.Screenshot(); break;
                    case Shortcut::Scene: port.SaveScene(); break;
                    case Shortcut::Clip: port.SceneClip(); break;
                    case Shortcut::Record: port.RecordVideo(); break;
                    case Shortcut::Replay: port.SaveReplay(); break;
                    case Shortcut::None: break;
                    }
                } else if (!port.menu.IsOpen() && ev.key.scancode == SDL_SCANCODE_F3 && !ev.key.repeat) {
                    port.Key('r'); // Reset game (online: for both players, as F3 in Fightcade)
                } else if (ev.key.scancode == SDL_SCANCODE_F2) {
                    port.test = !port.test; // the operator's test switch
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                if (!port.menu.IsOpen() && Shoulder(ev.gbutton.button) && ZoomHeld(SDL_GetGamepadFromID(ev.gbutton.which))) {
                    port.zoom.Press(ev.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER ? 1 : 0);
                    stickWaiting = false;
                } else if (!port.menu.IsOpen() && ev.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_STICK &&
                           !ButtonBound(SDL_GAMEPAD_BUTTON_RIGHT_STICK) && ZoomHeld(SDL_GetGamepadFromID(ev.gbutton.which))) {
                    port.zoom.Both(); // (not the right stick's own pause)
                    stickWaiting = false;
                } else if (ButtonBound(static_cast<SDL_GamepadButton>(ev.gbutton.button))) {
                    // (a button the player has given to the game does only that)
                } else if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_STICK && ZoomShortcutsOn() && !port.menu.IsOpen()) {
                    stickWaiting = true;
                } else if (recomp::sdl::MenuButton(static_cast<SDL_GamepadButton>(ev.gbutton.button))) {
                    toggleMenu();
                } else if (port.menu.IsOpen()) {
                    break;
                } else if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_STICK) {
                    if (port.net) {
                        chatOpen(!port.typing);
                    } else {
                        port.Key('p');
                    }
                } else if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) {
                    // (the left trigger held: the game's Replay, or the practice point's; with the practice point on,
                    // tapped: back to it, held: the point set; port.h, Practice)
                    SDL_Gamepad *gp = SDL_GetGamepadFromID(ev.gbutton.which);
                    const bool chord = !multi && gp && SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > kDead;
                    if (chord) {
                        triggerChorded = true;
                        port.Key('k', kKeyExtra);
                    } else if (!multi && port.PracticeOn()) {
                        shoulderDownAt = std::max<uint64_t>(1, SDL_GetTicks());
                    } else {
                        port.Key(multi ? 'n' : 'k', kKeyRestart);
                    }
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
                if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER && shoulderDownAt) {
                    shoulderDownAt = 0;
                    if (!port.menu.IsOpen()) {
                        port.Key('k', kKeyRestart);
                    }
                }
                if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_STICK && stickWaiting) {
                    stickWaiting = false;
                    // (a tap opens the menu only where the player's choice has the stick's click open it)
                    if (!port.menu.IsOpen() && recomp::sdl::MenuButton(SDL_GAMEPAD_BUTTON_LEFT_STICK)) {
                        toggleMenu();
                    }
                }
                break;
            case SDL_EVENT_JOYSTICK_ADDED:
                // (one SDL has no mapping for, given a generic one: a gamepad from now on)
                if (recomp::MapUnknownJoystick(ev.jdevice.which)) {
                    controllers.Added(ev.jdevice.which);
                    padsGivenFor = -1;
                }
                break;
#ifdef AG_CPS_MODULE
            case SDL_EVENT_WINDOW_FOCUS_LOST: ag::keyboards::release_all(); break;
#endif
            case SDL_EVENT_GAMEPAD_ADDED:
                controllers.Added(ev.gdevice.which);
                padsGivenFor = -1;
                break;
            case SDL_EVENT_GAMEPAD_REMOVED: {
                // (the seat is the player it was: a gamepad that played nobody leaves none)
                const int player = playerOf(ev.gdevice.which);
                const int seat = controllers.Removed(ev.gdevice.which) >= 0 ? player : -1;
                padsGivenFor = -1;
                onlinePads.ReleaseSeat(seat);
                if (seat >= 0 && !port.net && !port.paused && !port.menu.IsOpen() && TheGame().pauseOnPadRemoval &&
                    TheGame().pauseOnPadRemoval(seat)) {
                    toggleMenu();
                    port.menu.Note(recomp::i18n::TrFormat("P{} controller disconnected. Close the menu to resume.",
                                                          {std::to_string(seat + 1)}));
                }
                break;
            }
            default: break;
            }
        }

        if (touch.TakeMenuPress()) {
            toggleMenu();
        }
        port.PumpHost(); // (a match hosted from the menu, listened for, the menu open or not)
        touch.Chat(port.net != nullptr); // (online, from the start or a match hosted from the menu)
        if (touch.TakeZoomPress()) {
            if (port.net) {
                chatOpen(!port.typing);
            } else {
                port.zoom.Both();
            }
        }
        if (Zoom::Possible()) {
            const int asked = FeatureValue("zoom");
            if (asked != zoomRow) {
                port.zoom.Choose(asked);
            }
            zoomRow = port.zoom.Choice();
            if (asked != zoomRow) {
                SetFeatureForNow("zoom", zoomRow);
                menuDirty = true;
            }
        }
        if (port.opt.moviePlay.empty() && !port.opt.autoPlay) {
            // The keyboard is every player's (each has the keys chosen for it); the first gamepad is player
            // 1's, a second player 2's, and so on
            uint16_t pads[Machine::kMaxPlayers] = {};
            int keyCount = 0;
            const bool *keys = SDL_GetKeyboardState(&keyCount);
            if (keysAfterChat) {
                keysAfterChat = std::any_of(keys, keys + keyCount, [](bool down) { return down; });
            }
            keys = keyboard.Poll(keys, keyCount);
            const bool captured = port.typing || keysAfterChat;
            const bool shortcutAlt = keyboard.ShortcutAlt(SDL_GetModState());
            const bool zoomHeld = KeyZoomHeld(keys) && !shortcutAlt;
#ifdef AG_CPS_MODULE
            // (test: AG_TEST_KEYBOARDS holds keys on made-up keyboards; the players' controls are printed)
            static long testFrame = 0;
            const bool testing = ag::keyboards::test_keys(testFrame);
#endif
            for (int player = 0; player < Players(); player++) {
                pads[player] |= keyboard.ReadPlayer(keys, player, zoomHeld, captured);
            }
#ifdef AG_CPS_MODULE
            if (testing) {
                fprintf(stderr, "input frame %ld p1=%03x p2=%03x p3=%03x\n", testFrame++, pads[0], pads[1], pads[2]);
            }
#endif
            port.service = !captured && !shortcutAlt && keys[SDL_SCANCODE_9] && !KeyBound(SDL_SCANCODE_9);
            bool hurry = multi && keys[SDL_SCANCODE_F] && !KeyBound(SDL_SCANCODE_F);
            // (rewind: R held, or a gamepad's left trigger below; port.h, Rewind)
            const bool rewindOn = port.RewindOn() && !multi;
            bool rewinding = rewindOn && !captured && !shortcutAlt && keys[SDL_SCANCODE_R] && !KeyBound(SDL_SCANCODE_R);
            if (shoulderDownAt && SDL_GetTicks() - shoulderDownAt >= kPointHold) {
                shoulderDownAt = 0;
                if (!port.menu.IsOpen()) {
                    port.Key(']');
                }
            }
            // (the camera moved by the arrows with Left Shift held, and by each gamepad's d-pad or stick with its click held)
            if (!port.menu.IsOpen()) {
                int across = 0, down = 0;
                if (zoomHeld && !captured) {
                    across += keys[SDL_SCANCODE_RIGHT] - keys[SDL_SCANCODE_LEFT];
                    down += keys[SDL_SCANCODE_DOWN] - keys[SDL_SCANCODE_UP];
                }
                for (SDL_Gamepad *gp : gamepads) {
                    if (!gp) continue;
                    if (ZoomHeld(gp)) {
                        const int x = SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFTX), y = SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFTY);
                        const int right = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || x > kDead;
                        const int left = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_LEFT) || x < -kDead;
                        const int lower = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_DOWN) || y > kDead;
                        const int higher = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_UP) || y < -kDead;
                        across += right - left;
                        down += lower - higher;
                        // (the click was the camera's, not the menu's, once it has been moved with it)
                        if (right || left || lower || higher) {
                            stickWaiting = false;
                        }
                    }
                }
                port.zoom.Pan(std::clamp(across, -1, 1), std::clamp(down, -1, 1));
            }
            pads[0] |= touch.Read(port.menu.IsOpen());
            bool trigger = false;
            const bool stepOnTrigger = !PadInputBound(g_bindings, Table(), {-1, SDL_GAMEPAD_AXIS_LEFT_TRIGGER});
            if (padsGivenFor != Players()) {
                recomp::AssignPads(padChoices, gamepads.data(), static_cast<int>(gamepads.size()), Players(), playerPads);
                padsGivenFor = Players();
            }
            for (int i = 0; i < Players() && i < recomp::kBindMaxPlayers; i++) {
                SDL_Gamepad *const gp = playerPads[i];
                if (!gp) continue;
                pads[i] |= ReadGamepad(gp, i);
                const bool left = stepOnTrigger && SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > kDead;
                trigger = trigger || left;
                hurry = hurry || (multi && left);
                // (while the game runs, the left trigger is its player's Tag: kTag, or with rewind on, rewind; in a Multi
                // game run, fast forward)
                if (left && !port.paused && rewindOn) {
                    rewinding = rewinding || !triggerChorded;
                } else if (left && !port.paused && !multi) {
                    pads[i] |= kTag;
                }
            }
            if (!trigger) {
                triggerChorded = false;
            }
            port.rewindHeld = rewinding && !port.menu.IsOpen();
            // The left trigger goes on by one frame (held: frame after frame, after a moment), once the game
            // has been stopped: it does not stop it, so a touch of it while playing does nothing
            port.hurry = hurry && !port.menu.IsOpen();
            triggerHeld = trigger && port.paused ? triggerHeld + 1 : 0;
            if (!port.menu.IsOpen() && (triggerHeld == 1 || (triggerHeld > 24 && triggerHeld % 4 == 0))) {
                port.Key('o');
            }
            // (opposite directions held together, as the SOCD cleaner says: port/socd.h)
            const auto socd = static_cast<Socd>(std::clamp(FeatureValue("socd"), 0, 4));
            for (int player = 0; player < Machine::kMaxPlayers; player++) {
                pads[player] = socdCleaners[player].Clean(socd, pads[player]);
            }
            uint16_t all = 0;
            for (const uint16_t one : pads) {
                all |= one;
            }
            uint16_t pressed = all & ~previousPad;
            previousPad = all;
            if (menuWasOpen && !port.menu.IsOpen() && !port.leaving) {
                heldAtClose = previousPad; // a key or mouse event closed it before this keyboard poll
            }
            // Start and Select held together open and close the menu, whatever they are bound to (the second
            // of them to go down is not also a press in the menu; neither reaches the game until let go)
            // (the players' gamepads: those beyond them play nothing)
            if (buttonSetup.IsOpen() || port.LobbyOpen()) {
                pressed = 0;
                heldAtClose = previousPad; // (what it was set up with, or the match started with, is not the game's until let go)
            } else if (menuChord.Step(playerPads, std::min(Players(), recomp::kBindMaxPlayers))) {
                toggleMenu();
                pressed = 0;
                heldAtClose = previousPad;
            }
            // The menu's buttons are the same whatever the game's are set to (recomp-common/menu_sdl.h: the arrows, the
            // d-pad and the left stick; Space, Enter and A choose; Backspace and B go back), and the game's own
            // directions and the touch screen's
            unsigned menuNow = recomp::sdl::MenuHeld(keys, gamepads.data(), static_cast<int>(gamepads.size()));
            menuNow |= (previousPad & kUp) ? recomp::kMenuUp : 0;
            menuNow |= (previousPad & kDown) ? recomp::kMenuDown : 0;
            menuNow |= (previousPad & kLeft) ? recomp::kMenuLeft : 0;
            menuNow |= (previousPad & kRight) ? recomp::kMenuRight : 0;
            menuNow |= touch.Menu();
            unsigned menuPressed = menuRepeat.Step(menuNow);
            if (menuChord.held || buttonSetup.IsOpen() || port.LobbyOpen()) {
                menuPressed = 0;
            }
            if (port.menu.IsOpen()) {
                if (menuPressed) {
                    port.MenuAct(port.menu.Press(menuPressed));
                    menuDirty = true;
                } else if (pressed) {
                    port.menu.Note(""); // (a press of something else still takes the note away)
                    menuDirty = true;
                }
                if (!port.menu.IsOpen() || port.net) {
                    heldAtClose = previousPad; // (online, the game goes on: this side's player stands still meanwhile)
                }
            } else if (port.leaving) {
                // (online, Esc's question: Confirm leaves, Back stays; this side's player stands still meanwhile)
                if (menuPressed) {
                    port.LeaveQuestion(menuPressed);
                }
                heldAtClose = previousPad;
            }
            heldAtClose &= previousPad;
            for (int player = 0; player < Machine::kMaxPlayers; player++) {
                port.pad[player] = pads[player] & ~heldAtClose;
            }
            if (!again) { // (Early frame: what this frame reads, the wait below compared with it)
                controlsBefore = controlsRead;
                controlsRead = controlsHeld();
            }
        }

        // The window takes the picture's shape again when that changes (widescreen, or the Display page's
        // shape), and its size when the Display page's size does: a window only, not full screen or maximized
        {
            static int shownColumns = columns, shownSize = scale;
            static Shape shownShape = DisplayShape();
            static bool shownTurned = Turned(), shownBeside = BesideWanted();
            const int now = port.FramedColumns() ? port.FramedColumns()
                            : TheGame().widestPicture ? std::clamp(TheGame().widestPicture(), +Video::kWidth, +Video::kMaxWidth) : columns;
            const int size = port.opt.scale > 0 ? port.opt.scale : WindowSize();
            if (now != shownColumns || DisplayShape() != shownShape || size != shownSize || Turned() != shownTurned ||
                BesideWanted() != shownBeside) {
                if (!IsFullScreen(window) && !(SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED)) {
                    int windowWidth = 0, windowHeight = 0;
                    SDL_GetWindowSize(window, &windowWidth, &windowHeight);
                    if (size != shownSize || Turned() != shownTurned) {
                        windowHeight = windowTall(size);
                    }
                    SDL_SetWindowSize(window, static_cast<int>(std::lround(windowHeight * windowShape(now))), windowHeight);
                }
                shownColumns = now;
                shownShape = DisplayShape();
                shownSize = size;
                shownTurned = Turned();
                shownBeside = BesideWanted();
            }
        }
        followShader();
#ifndef __ANDROID__
        // The Arcade monitor page's screen or resolution, or the Display page's Full screen as, changed (the menu can put
        // them back to off): the window to that screen, full screen in that mode (or as a borderless window)
        if (window) {
            static int shownScreen = DisplayScreen();
            static ArcadeMode shownArcade = ArcadeResolution();
            static bool shownSwitchres = SwitchresChosen();
            static bool shownBorderless = BorderlessFullScreen();
            if (DisplayScreen() != shownScreen || ArcadeResolution() != shownArcade || SwitchresChosen() != shownSwitchres ||
                BorderlessFullScreen() != shownBorderless) {
                const bool full = IsFullScreen(window);
                GoFullScreen(window, false);
                if (DisplayScreen() != shownScreen) {
                    recomp::sdl::CentreOnScreen(window, DisplayScreen());
                }
                Arcade().SetFullscreen(window, ArcadeChosen(), false); // (the mode kept for full screen; a mode Switchres made taken back)
                GoFullScreen(window, full);
                SDL_SyncWindow(window);
                shownScreen = DisplayScreen();
                shownArcade = ArcadeResolution();
                shownSwitchres = SwitchresChosen();
                shownBorderless = BorderlessFullScreen();
            }
        }
#endif
        // (Sync to the screen, in full screen at an arcade mode (the one the window was given, or the desktop in the mode
        // Switchres made) and not online: each frame waits for the screen's refresh, and the frame delay: ArcadeScreen)
        const bool arcadeMode = Arcade().OnArcade(window);
        // (or on the board's clock with VSync on, shown with SDL_GPU at the screen's refreshes, full screen: its frame
        // delay, each frame's controls read as late before the refresh it goes up at as it can be, BoardStart below)
        const bool syncScreen = Arcade().Paced(window, ArcadeChosen(), port.net != nullptr,
                                               FeatureOn("display_vsync") && presenter.UsesGpu() && !presenter.Shaded());
        // (the Display page's VSync, as changed in the menu)
        presenter.SetVsync(FeatureOn("display_vsync") || syncScreen);
        if (port.quit) {
            break;
        }
        // The picture in the window as the Display page says (present.h)
        int width = 0, height = 0;
        presenter.Size(width, height);
        presenter.SetScaling(DisplayScaling());
        // (a vertical game's picture turned upright: as many columns as the board's lines, as many rows as its columns;
        // the menu stays as it is, over the turned picture in its middle: Port::MenuPicture)
        const bool turned = Turned();
        // (a framed picture, Port::Framed: in the shape of its columns)
        const int shapeColumns = port.FramedColumns() ? port.FramedColumns() : port.ShownWidth();
        // (full screen in an arcade resolution: the picture fills the screen's mode, whose shape the monitor gives it; a
        // super resolution's columns stretched over its many, its lines one for one)
        const bool arcadeScreen = arcadeMode;
        const Shape shape = arcadeScreen ? Shape::Fill : DisplayShape();
        SDL_FRect where = turned ? FitPicture(width, height, Video::kHeight, port.ShownWidth(), shape, DisplayScaling())
                                 : FitPicture(width, height, shapeColumns, Video::kHeight, shape, DisplayScaling());
        // (an arcade mode of more lines than the board's, a super resolution of 240: its 224 lines one for one in the
        // middle, the lines above and below black, never 224 stretched over 240)
        if (arcadeScreen && !turned && height > Video::kHeight && height < 2 * Video::kHeight) {
            where.h = static_cast<float>(Video::kHeight);
            where.y = std::floor((height - Video::kHeight) / 2.0f);
        }
        // (the bezels under the picture, beside it: bezel.h; and Side art's pictures over them: side_art.h, chosen and
        // loaded here; made again when they, the window's size or the picture's place change; none on the arcade monitor,
        // which the picture fills)
        {
            static int madeWidth = 0, madeHeight = 0;
            static SDL_FRect madeWhere = {};
            static bool madeArt = false;
            static Bezel madeBezel = Bezel::Off;
            const SideArtMode mode = arcadeScreen ? SideArtMode::Off : SideArtNow();
            const bool art = mode == SideArtMode::On || mode == SideArtMode::Split;
            const Bezel bezel = arcadeScreen || mode == SideArtMode::Blurred ? Bezel::Off : DisplayBezel();
            // (Blurred game: the game's own picture, blurred, in place of the bezels and the pictures: backdrop.h; how
            // much: Side art blur)
            presenter.SetBlurredBackdrop(mode == SideArtMode::Blurred, FeatureValue("side_art_blur"));
            if (art) {
                port.SideArtFrame();
            } else if (madeArt || port.sideArtTried) {
                port.sideArt.Clear();
                port.sideArtTried = false; // (on again later: looked for again, the player's own pictures too)
            }
            if (width != madeWidth || height != madeHeight || where.x != madeWhere.x || where.y != madeWhere.y || where.w != madeWhere.w ||
                where.h != madeWhere.h || bezel != madeBezel || art != madeArt || (art && port.sideArt.Changed())) {
                std::vector<uint32_t> backdrop;
                int backdropWidth = 0, backdropHeight = 0;
                bool made = MakeBezel(bezel, width, height, where, port.BezelFolder(), backdrop, backdropWidth, backdropHeight);
                if (art && port.sideArt.Any() && width > 0 && height > 0) {
                    if (!made) {
                        // (black under it, at the size a bezel would have: no larger than a 1080-line screen's)
                        const float by = std::min({1.0f, 1080.0f / height, 4096.0f / width});
                        backdropWidth = std::max(1, static_cast<int>(std::lround(width * by)));
                        backdropHeight = std::max(1, static_cast<int>(std::lround(height * by)));
                        backdrop.assign(static_cast<size_t>(backdropWidth) * backdropHeight, 0xFF000000u);
                    }
                    const float scaled = static_cast<float>(backdropWidth) / width;
                    const int left = static_cast<int>(std::floor(where.x * scaled)), right = static_cast<int>(std::ceil((where.x + where.w) * scaled));
                    made = port.sideArt.Paint(backdrop, backdropWidth, backdropHeight, left, right) || made;
                }
                if (made) {
                    presenter.SetBackdrop(backdrop.data(), backdropWidth, backdropHeight);
                } else {
                    presenter.SetBackdrop(nullptr, 0, 0);
                }
                madeArt = art;
                madeBezel = bezel;
                madeWidth = width;
                madeHeight = height;
                madeWhere = where;
            }
        }
        const SDL_FRect menuWhere = turned ? FitPicture(width, height, port.ShownWidth(), Video::kHeight, shape, DisplayScaling()) : where;
        // (the menu compact where the Arcade monitor page asks for it, or on the arcade monitor itself; drawn again when
        // that changes)
        if (const bool compact = CompactMenuChosen() || arcadeScreen; compact != port.menu.Compact()) {
            port.menu.SetCompact(compact);
            menuBase.clear();
            menuDirty = true;
        }
        // (the picture shown smaller than the menu's usual 672 lines (a small window, an arcade monitor): the menu drawn
        // on the screen's own pixels there, so that its letters are not shrunk; on an arcade monitor, on the board's
        // pixels, which a super resolution stretches as it does the game's; drawn again when that changes)
        {
            int wantWidth = static_cast<int>(std::lround(menuWhere.w)), wantHeight = static_cast<int>(std::lround(menuWhere.h));
            if (arcadeScreen && wantHeight == Video::kHeight) {
                wantWidth = std::min(wantWidth, port.ShownWidth());
            }
            const bool own = wantHeight >= Video::kHeight && (wantHeight < 3 * Video::kHeight || port.menu.Font());
            if ((own ? wantWidth : 0) != menuWantWidth || (own ? wantHeight : 0) != menuWantHeight) {
                menuWantWidth = own ? wantWidth : 0;
                menuWantHeight = own ? wantHeight : 0;
                menuBase.clear(); // (made again at the new size)
                menuDirty = true;
            }
        }
        touch.Layout(width, height, where);
        int touchWidth = 0, touchHeight = 0;
        if (touch.TakePicture(touchPicture, touchWidth, touchHeight)) {
            touchKeptWidth = touchWidth;
            touchKeptHeight = touchHeight;
            if (!onlineMenuShown) {
                presenter.SetOverlay(touchPicture.empty() ? nullptr : touchPicture.data(), touchWidth, touchHeight);
                words.Forget();
                wordsShown = false;
            }
        }
        // (ArcadeRecomp: what is written over the game, in the launcher's font on the window's own pixels, over the whole
        // window: over_game.h; on an arcade monitor as many columns as the board's, stretched as the game's are. Where that
        // font is not, or the touch controls have the overlay, it is written on the game's picture)
        port.wordsApart = port.menu.Font() && touchPicture.empty() && where.w >= 1 && where.h >= 1;
        if (port.wordsApart) {
            const bool few = port.menu.Compact();
            const int lines = turned ? port.ShownWidth() : +Video::kHeight, columns = turned ? +Video::kHeight : shapeColumns;
            const float dotAcross = where.w / static_cast<float>(columns), dotDown = where.h / static_cast<float>(lines);
            const float scale = std::min(1.0f, 1080.0f / static_cast<float>(height));
            const int w = std::max(1, static_cast<int>(width * (few && dotAcross > 1.3f * dotDown ? scale * dotDown / dotAcross : scale)));
            const int h = std::max(1, static_cast<int>(height * scale));
            const float across = static_cast<float>(w) / static_cast<float>(width), down = static_cast<float>(h) / static_cast<float>(height);
            words.Begin(port.menu.Font(), w, h, where.x * across, where.y * down, where.w * across, where.h * down, lines, few ? columns : 0, few);
        }

        // (online, the game goes on under the menu. In the CRT look the menu is drawn on the game's own picture, at the
        // board's size (Port::Overlays); in the window look over it, at the screen's size, on the overlay: drawn over
        // black and over white, the two telling each pixel's alpha, a few times a second for what it shows that changes)
        // (ArcadeRecomp: a hosted match's code, ready to paste in a chat)
        if (const Netplay *hosts = port.waitingHost ? port.waitingHost.get() : port.LobbyOpen() && port.net && port.net->Hosting() ? port.net.get() : nullptr;
            hosts && !hosts->code.empty() && hosts->code != codeCopied) {
            codeCopied = hosts->code;
            fprintf(stderr, "online: match code %s\n", codeCopied.c_str());
            arcaderecomp::CopyText(codeCopied);
        }
        const bool onlineWindowMenu = port.net && port.menu.OnlineOpen() && !port.menu.Compact();
        if (port.LobbyOpen()) {
            // (ArcadeRecomp: the lobby, over the whole window; on an arcade monitor the small one, a line of it to a line of
            // the monitor, and as many columns as the board's, stretched as the game's are)
            const auto view = [&port] { return port.LobbyNow(); };
            const auto act = [&port](const ag::lobby::Choice &choice) { port.LobbyDo(choice); };
            bool stay = true;
            if (!onlineMenuShown) {
                words.Forget();
                wordsShown = false;
                if (port.waitingHost) lobby.Over();
            }
            if (const Uint64 now = SDL_GetTicksNS(); now >= onlineMenuNext || !onlineMenuShown || lobby.Pressed()) {
                SetHud({});
                const bool tiny = port.menu.Compact();
                const float scale = std::min(1.0f, 1080.0f / static_cast<float>(std::max(1, height)));
                onlineMenuWidth = tiny ? port.ShownWidth() * (arcadeScreen ? std::max(1, height / Video::kHeight) : 1) : std::max(1, static_cast<int>(width * scale));
                onlineMenuHeight = tiny ? arcadeScreen ? height : Video::kHeight : std::max(1, static_cast<int>(height * scale));
                onlineMenuNext = now + 50'000'000;
                int points = 0, pointsDown = 0;
                SDL_GetWindowSize(window, &points, &pointsDown);
                stay = lobby.Draw(onlineMenuPicture, onlineMenuWidth, onlineMenuHeight, static_cast<float>(onlineMenuWidth) / std::max(1, points),
                                  static_cast<float>(onlineMenuHeight) / std::max(1, pointsDown), port.menu.Font(), tiny, padUsed, view, act);
                presenter.SetOverlay(onlineMenuPicture.data(), onlineMenuWidth, onlineMenuHeight);
                onlineMenuShown = true;
            }
            if (lobby.News()) {
                SDL_FlashWindow(window, SDL_FLASH_UNTIL_FOCUSED); // (the host may be in another window)
            }
            if (!stay) {
                SetHud({});
                port.LeaveOnline();
            }
        } else if (onlineWindowMenu) {
            const float scale = std::min(1.0f, 1080.0f / static_cast<float>(std::max(1, height)));
            const int ow = std::max(1, static_cast<int>(width * scale)), oh = std::max(1, static_cast<int>(height * scale));
            const Uint64 now = SDL_GetTicksNS();
            if (ow != onlineMenuWidth || oh != onlineMenuHeight || now >= onlineMenuNext || !onlineMenuShown) {
                onlineMenuWidth = ow;
                onlineMenuHeight = oh;
                onlineMenuNext = now + 50'000'000;
                const size_t count = static_cast<size_t>(ow) * oh;
                onlineMenuPicture.assign(count, 0xFF000000u);
                onlineMenuWhite.assign(count, 0xFFFFFFFFu);
                if (port.wordsApart && words.PixelWidth() == ow && words.PixelHeight() == oh) { // (under it)
                    port.Words(words);
                    words.Draw();
                    words.Lay(onlineMenuPicture.data());
                    words.Lay(onlineMenuWhite.data());
                }
                for (std::vector<uint32_t> *under : {&onlineMenuPicture, &onlineMenuWhite}) {
                    if (!port.onlinePanel(under->data(), ow, oh)) {
                        port.menu.Draw(under->data(), ow, oh);
                    }
                }
                for (size_t i = 0; i < count; i++) {
                    const uint32_t black = onlineMenuPicture[i], white = onlineMenuWhite[i];
                    const unsigned through = ((white >> 8) & 0xFF) - ((black >> 8) & 0xFF); // (how much of what is under shows)
                    onlineMenuPicture[i] = (static_cast<uint32_t>(255 - std::min(255u, through)) << 24) | (black & 0x00FFFFFFu);
                }
                presenter.SetOverlay(onlineMenuPicture.data(), ow, oh);
                onlineMenuShown = true;
            }
            menuPlace = {0, 0, static_cast<float>(width), static_cast<float>(height), ow, oh};
        } else {
            if (onlineMenuShown) {
                onlineMenuShown = false;
                presenter.SetOverlay(touchPicture.empty() ? nullptr : touchPicture.data(), touchKeptWidth, touchKeptHeight);
                words.Forget();
                wordsShown = false;
            }
            if (port.menu.IsOpen() && port.net) {
                // (online, the menu on the game's own picture, where it is shown: for the mouse, menu_sdl.h)
                menuPlace = {where.x, where.y, where.w, where.h, turned ? +Video::kHeight : port.ShownWidth(),
                             turned ? port.ShownWidth() : +Video::kHeight};
            }
        }
        gamePlace = {where.x, where.y, where.w, where.h, port.wordsApart ? words.Columns() : turned ? +Video::kHeight : port.ShownWidth(),
                     port.wordsApart ? words.Lines() : turned ? port.ShownWidth() : +Video::kHeight};
        // A saved scene chosen in the menu: its page to the browser, and a full screen out of its way (not on macOS, which
        // goes to the browser's space by itself, nor in gamescope, which has nothing to minimise to)
        if (std::string page; port.SceneOpened(page)) {
            if (!cps2recomp::OpenFolder(page)) {
                port.menu.Note(recomp::Tr("No browser could be opened."));
            }
#ifndef __APPLE__
            else if (IsFullScreen(window) && !getenv("GAMESCOPE_WAYLAND_DISPLAY")) {
                SDL_MinimizeWindow(window);
            }
#endif
        }
        // The CRT picture asked for in the menu: the menu closed, the grid in place of the game (which doesn't run)
        if (port.crtPictureAsked) {
            port.crtPictureAsked = false;
            if (port.menu.IsOpen()) {
                port.menu.Close();
            }
            crtPicture.Start(Arcade().Geometry());
        }
        // Set up buttons asked for in the menu: over it, the menu open beneath (the game stands still; online it goes on)
        if (port.buttonSetupAsked) {
            port.buttonSetupAsked = false;
            if (!port.net && !port.menu.IsOpen()) {
                port.menu.Open(true);
                menuBase.clear();
            }
            if (!port.net || port.menu.OnlineOpen()) {
                // (online: for those playing on this machine, whose controls are its first players')
                const int players = port.net ? port.net->People(port.net->Local()) : Players();
                buttonSetup.Start(ButtonSetupSteps(), players, playerOf, [&](int player, bool gamepad, int action) {
                    return gamepad ? recomp::sdl::PanelInput{g_bindings.pad[player][action].button, g_bindings.pad[player][action].axis, SDL_SCANCODE_UNKNOWN}
                                   : recomp::sdl::PanelInput{-1, -1, g_bindings.key[player][action]};
                });
            }
        }
        if (buttonSetup.IsOpen() && !(port.net ? port.menu.OnlineOpen() : port.menu.IsOpen())) {
            buttonSetup = recomp::sdl::ButtonSetup(); // (the menu gone from under it: a match begun, say)
        }
        if (again && (crtPicture.IsOpen() || port.menu.IsOpen())) {
            again = false; // (the menu came first: the frame is what it is)
            port.EarlySettle();
        }
        // (in the game's place: what is written over the game is under the menu there, Port::MenuPicture)
        if (wordsShown && (crtPicture.IsOpen() || (port.menu.IsOpen() && !port.net))) {
            presenter.SetOverlay(nullptr, 0, 0);
            words.Forget();
            wordsShown = false;
        }
        if (crtPicture.IsOpen()) {
            recomp::sdl::CrtGeometry due;
            if (crtPicture.Due(SDL_GetTicksNS(), due)) {
                Arcade().SetGeometry(due);
            }
            crtGrid.assign(static_cast<size_t>(Video::kWidth) * Video::kHeight, 0);
            crtPicture.Draw(crtGrid.data(), Video::kWidth, Video::kHeight);
            presenter.Show(crtGrid.data(), Video::kWidth, Video::kHeight, where, nullptr, false);
            SDL_Delay(8);
            nextFrame = SDL_GetTicksNS();
            Arcade().Menu();
            continue;
        }
        if (port.menu.IsOpen() && !port.net) {
            onlinePads.Clear();
            // The game's picture as it was, with the menu over it (online, the game goes on, the menu drawn on its picture:
            // Port::Shown)
            if (menuBase.empty()) {
                port.MenuPicture(menuBase, menuWidth, menuHeight, menuWantWidth, menuWantHeight); // (the size changed)
                menuDirty = true;
            }
            if (buttonSetup.IsOpen()) {
                // (drawn each frame: what is held lights up, the button asked for blinks)
                menuPicture = menuBase;
                buttonSetup.Draw(menuPicture.data(), static_cast<int>(menuWidth), static_cast<int>(menuHeight), SDL_GetTicks(), port.menu.Compact(), port.menu.Font());
                menuDirty = true; // (the menu again once it closes)
            } else if (menuDirty || (port.menu.Moves() && SDL_GetTicks() >= menuMoves)) {
                menuDirty = false;
                menuMoves = SDL_GetTicks() + 33; // (a long text goes by)
                menuPicture = menuBase;
                port.menu.Draw(menuPicture.data(), static_cast<int>(menuWidth), static_cast<int>(menuHeight));
            }
            // (not through a shader: the menu is drawn three times the board's size, and is not the game's picture)
            presenter.HoldBlurredBackdrop(true); // (Blurred game at the sides: the game's own last picture, not the menu)
            presenter.Show(menuPicture.data(), static_cast<int>(menuWidth), static_cast<int>(menuHeight), menuWhere, nullptr, false);
            presenter.HoldBlurredBackdrop(false);
            // (Presenter::Size is the window's pixels, as the mouse's place is made into: menu_sdl.h)
            menuPlace = {menuWhere.x, menuWhere.y, menuWhere.w, menuWhere.h, static_cast<int>(menuWidth), static_cast<int>(menuHeight)};
            SDL_Delay(8);
            nextFrame = SDL_GetTicksNS();
            // (the menu's time is not the game's: the rates measured, and the frame delay's last frame, start again)
            Arcade().Menu();
            continue;
        }

        // (the game's time to the screen's: under 1 slowed, over 1 faster than the board)
        const auto rate = port.menu.GameRate();
        const double pace = port.paused ? 1.0 : static_cast<double>(rate.frames) / rate.ticks;
        // Only the playing window can observe physical input during a network wait. Take a complete mapped
        // poll after menu/chord filtering, and retire it only when the game accepts a frame.
        const bool sampleOnline = port.net && !port.menu.IsOpen() && !port.connecting && !port.net->Watching() && !port.leaving &&
                                  !port.typing && !port.opt.autoPlay && port.opt.moviePlay.empty() && !FastForward() &&
                                  FeatureValue("online_wait_input") == 0;
        OnlinePadQueue::Pads live{};
        const int localPeople = sampleOnline ? port.net->People(port.net->Local()) : 0;
        if (sampleOnline) {
            std::copy_n(port.pad, localPeople, live.begin());
            const auto &sample = onlinePads.Poll(live, SDL_GetTicks());
            std::copy_n(sample.begin(), localPeople, port.pad);
        } else {
            onlinePads.Clear();
        }
        const uint64_t workFrom = NowNs();
        // (Early frame, run again: the last frame with the buttons that came since, shown in its place, its sound the first's)
        const bool redone = again;
        again = false;
        const bool ran = redone ? port.EarlyAgain() : port.Tick();
        if (redone && ran) {
            controlsRead = EarlyAmendedAll(controlsBefore, controlsRead, controlsHeld());
        }
        if (redone && (!ran || settles)) {
            port.EarlySettle(); // (nothing to run again for after all; or the board has read the controls by now)
        }
        if (sampleOnline) {
            if (ran) onlinePads.Accepted();
            std::copy_n(live.begin(), localPeople, port.pad);
        }
        port.ReplayMake(); // (the instant replay being made, if it is: a few of its frames beside the game's)

        if (audio && silent != (port.menu.muted || audioLog)) {
            silent = port.menu.muted || audioLog;
            SDL_SetAudioStreamGain(audio, silent ? 0.0f : 1.0f);
        }
        std::vector<int16_t> &made = port.machine->audio;
        if (audio && ran && !made.empty()) {
            // The game makes sound at its own pace and the sound device takes it at its own, and the two
            // clocks never quite agree. So the sound is played a touch faster when it is piling up and a
            // touch slower when it is running out (a fraction of a percent, far too little to hear), which
            // keeps a frame or two of it waiting: no gaps, no growing delay.
            // (Slowed, the sound is played slower by as much; faster, faster.)
            double waiting = SDL_GetAudioStreamQueued(audio) / (4.0 * QSound::kSampleRate) / pace;
            // (When much more than that is waiting (the game caught up after being held up, say) what waits
            // is thrown away: a click once, rather than sound that stays late for the seconds it would take
            // to play it off.)
            if (waiting > kAudioMost) {
                SDL_ClearAudioStream(audio);
                waiting = 0;
                audioDropped++;
            }
            const double ratio = (1.0 + std::clamp((waiting - kAudioWaiting) * 0.5, -0.02, 0.02)) * pace;
            SDL_SetAudioStreamFrequencyRatio(audio, static_cast<float>(ratio));
            audioLeast = std::min(audioLeast, waiting);
            if (audioLog && port.frame % 60 == 0) {
                fprintf(stderr, "audio: frame %llu, %.0f ms waiting (least %.0f), ratio %.4f, thrown away %d times\n",
                        static_cast<unsigned long long>(port.frame), waiting * 1000, audioLeast * 1000, ratio, audioDropped);
                audioLeast = 1;
            }
            soundFilter.Apply(made.data(), made.size() / 2, FeatureValue("sound_filter"), QSound::kSampleRate);
            SDL_PutAudioStreamData(audio, made.data(), static_cast<int>(made.size() * sizeof(int16_t)));
        }
        // (the video being recorded: the game's sound as heard, the sound filter's and all; the soundtrack's below)
        const bool recording = ran && !redone && port.recorder.Recording();
        std::vector<int16_t> recorded;
        if (recording) {
            recorded = made;
        }
        made.clear();
        bool musicFresh = false;
        if (ran && !redone && port.soundtrackOn && port.soundtrack.Any()) {
            // (fed as the game's sound is: the game's time's worth each frame, kept a frame or two ahead of the device)
            port.soundtrack.Make(port.machine->soundtrack.state, !FastForward() && !port.hurry, musicMade);
            musicFresh = true;
            if (!musicMade.empty()) {
                const int rate = port.soundtrack.Rate();
                if (!music) {
                    musicSpec.freq = rate;
                    music = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &musicSpec, nullptr, nullptr);
                    if (music) {
                        SDL_ResumeAudioStreamDevice(music);
                    } else {
                        fprintf(stderr, "Audio (soundtrack): %s\n", SDL_GetError());
                    }
                } else if (rate != musicSpec.freq) {
                    musicSpec.freq = rate;
                    SDL_SetAudioStreamFormat(music, &musicSpec, nullptr);
                }
            }
            if (music && !musicMade.empty()) {
                if (musicSilent != (port.menu.muted || audioLog)) {
                    musicSilent = port.menu.muted || audioLog;
                    SDL_SetAudioStreamGain(music, musicSilent ? 0.0f : 1.0f);
                }
                double waiting = SDL_GetAudioStreamQueued(music) / (8.0 * musicSpec.freq) / pace;
                if (waiting > kAudioMost) {
                    SDL_ClearAudioStream(music);
                    waiting = 0;
                }
                const double ratio = (1.0 + std::clamp((waiting - kAudioWaiting) * 0.5, -0.02, 0.02)) * pace;
                SDL_SetAudioStreamFrequencyRatio(music, static_cast<float>(ratio));
                SDL_PutAudioStreamData(music, musicMade.data(), static_cast<int>(musicMade.size() * sizeof(float)));
            }
        }

        if (recording) {
            port.VideoFrame(recorded.data(), recorded.size() / 2, musicFresh ? musicMade.data() : nullptr, musicFresh ? musicMade.size() / 2 : 0,
                            port.soundtrack.Rate());
        }

        // (what is written over the game, drawn again when something else is, thirty times a second at most)
        if (port.wordsApart && !onlineMenuShown) {
            port.Words(words);
            if (const Uint64 now = SDL_GetTicksNS(); now >= wordsNext && words.Draw()) {
                wordsNext = now + 30'000'000;
                presenter.SetOverlay(words.Empty() ? nullptr : words.Pixels(), words.PixelWidth(), words.PixelHeight());
                wordsShown = true;
            }
        }
        // (zoomed: the part of the picture the camera looks at, the readout's panels as they are)
        Zoomed zoomed;
        // (--video gpu: the game's picture drawn on the GPU from the native records, with the readouts over it, when the
        // presenter draws with SDL_GPU and the GPU can draw the frame: gpu_picture.h; else the CPU's picture)
        bool drawn = false;
        Arcade().WorkDone(); // (the frame run; drawing it and showing it are the presenter's, below)
        if (ran && !redone) {
            port.AutoAheadFrame(NowNs() - workFrom); // (run-ahead's Auto: the frame's work, not the wait for the screen)
        }
        if (port.gpuWanted && presenter.UsesGpu() && !presenter.Shaded() && !turned && !port.FramedColumns() && !port.OnlineUnseen()) {
            if (port.gpuPicture.Device() != presenter.Device()) {
                port.gpuPicture.Close();
                for (auto &g : port.guestPictures) {
                    g.picture->Close();
                }
                std::string gpuError;
                bool guestsOpen = true;
                for (auto &g : port.guestPictures) {
                    guestsOpen = guestsOpen && g.picture->Open(presenter.Device(), g.roms->graphics.data(), g.roms->graphics.size(), gpuError);
                }
                if (!guestsOpen ||
                    !port.gpuPicture.Open(presenter.Device(), port.roms.graphics.data(), port.roms.graphics.size(), gpuError) ||
                    (!port.extraRoms.graphics.empty() &&
                     !port.gpuPicture.SetExtraGraphics(port.extraRoms.graphics.data(), port.extraRoms.graphics.size(), gpuError))) {
                    fprintf(stderr, "--video gpu: %s; the CPU's picture is shown\n", gpuError.c_str());
                    port.gpuWanted = false;
                }
            }
            // (not with the panel drawn apart, which the GPU's picture does not do: zoom.h, by distance)
            if (port.gpuWanted && port.gpuPicture.CanDrawKept() && port.gpuPicture.KeptWidth() == port.ShownWidth() &&
                !cps2recomp::PictureMade() && !port.zoom.KeepsPanel()) {
                static std::vector<uint32_t> readouts;
                const bool isZoomed = port.Windowed(readouts, zoomed, true);
                drawn = presenter.ShowDrawn(
                    [&](SDL_GPUCommandBuffer *commands) { return port.gpuPicture.DrawKept(commands, readouts.data(), isZoomed); },
                    port.ShownWidth(), Video::kHeight, where, isZoomed ? &zoomed : nullptr);
            }
        }
        if (!drawn && turned) {
            // (the camera's zoom is a fighting game's: not with the picture turned)
            static std::vector<uint32_t> upright;
            port.Windowed(shown, zoomed);
            TurnPicture(shown.data(), port.ShownWidth(), upright);
            presenter.Show(upright.data(), Video::kHeight, port.ShownWidth(), where, nullptr);
        } else if (!drawn) {
            const bool isZoomed = port.Windowed(shown, zoomed);
            if (zoomed.columns) {
                presenter.Show(shown.data(), zoomed.width, zoomed.height, where, nullptr); // (framed: Port::Framed)
            } else {
                presenter.Show(shown.data(), port.ShownWidth(), Video::kHeight, where, isZoomed ? &zoomed : nullptr);
            }
        }
        // (the input lag readout, Port::Lag: to the refresh the picture goes up at, where the frame delay on the board's
        // clock can be and the screen's refreshes are followed; else to its handing over)
        const uint64_t up = Arcade().Handed();
        port.LagShown(ran, up ? up : SDL_GetTicksNS());
        if (!redone) {
            port.FrameShown(SDL_GetTicksNS());
        }

        if (syncScreen && !port.opt.unthrottled && !FastForward()) {
            // (paced by the screen: the picture just shown waited for its refresh; the frame delay waits before the next)
            nextFrame = Arcade().Shown();
        } else if (!port.opt.unthrottled && !FastForward()) {
            Arcade().BoardPace(arcadeMode); // (in an arcade mode, the rate as measured goes in the log)
            if (!redone) {
                nextFrame += static_cast<uint64_t>(kFrameNs);
            }
            const uint64_t now = SDL_GetTicksNS();
            if (now > nextFrame && now - nextFrame > 100000000ull) {
                nextFrame = now; // (fell far behind: start counting again)
            } else if (const uint64_t start = Arcade().BoardStart(nextFrame, now); start > now) {
                // (the board's frame due at nextFrame; with VSync on, started later by the frame delay, but the frames
                // still the board's: nextFrame, the board's clock, goes on as it was)
                if (FeatureOn("early_frame") && !FeatureOn("display_vsync") && port.opt.moviePlay.empty() && !port.opt.autoPlay &&
                    !(port.net && port.net->Watching())) {
                    // (Early frame: started as soon as the controls change, but never before the frame before was due,
                    // so it is at most a frame early, and the frames after it keep the board's clock. Until then a
                    // frame so started is run again with what comes after it: early_frame.h)
                    const uint64_t earliest = nextFrame - static_cast<uint64_t>(kFrameNs);
                    for (uint64_t at = now; at < start; at = SDL_GetTicksNS()) {
                        const bool due = at >= earliest;
                        if (due || port.early.pending) {
                            SDL_PumpEvents(); // (the keys' and the gamepads' state brought up to now; their events wait for the loop)
                            const EarlyStep step = EarlyLook(controlsBefore, controlsRead, controlsHeld(), port.early.pending, due, port.EarlyMay());
                            if (step == EarlyStep::Again) {
                                again = true;
                                settles = due;
                                break;
                            }
                            if (due && port.early.pending) {
                                port.EarlySettle();
                            }
                            if (step == EarlyStep::Start) {
                                earlyFrames++;
                                port.early.started = true;
                                break;
                            }
                        }
                        const uint64_t left = start - at;
                        if (left > 1500000) {
                            SDL_DelayNS(500000); // (looked again every half millisecond)
                        } else {
                            SDL_DelayPrecise(std::min<uint64_t>(left, 250000));
                        }
                    }
                } else {
                    SDL_DelayPrecise(start - now);
                }
            }
        }
    }
    if (earlyFrames) {
        fprintf(stderr, "early frame: %llu frames started early by a press\n", static_cast<unsigned long long>(earlyFrames));
    }
    // (for the checks: what a shaded window showed last, CPS2RECOMP_SHADER_SHOT=FILE.png)
    if (const char *shot = getenv("CPS2RECOMP_SHADER_SHOT"); shot && presenter.Shaded()) {
        std::vector<uint32_t> pixels;
        int width = 0, height = 0;
        if (presenter.Shader()->ReadBack(pixels, width, height)) {
            WritePng(shot, pixels.data(), static_cast<uint32_t>(width), static_cast<uint32_t>(height));
        }
    }
    controllers.Close();
    if (audio) {
        SDL_DestroyAudioStream(audio);
    }
    if (music) {
        SDL_DestroyAudioStream(music);
    }
    // (on to a Multi game run's next game: its window where this one is; on macOS the launcher starts it, and must
    // be in front for it to come forward)
    if (ProgramEnded() == kNextGame && !MultiGame().empty()) {
        KeepPlacement(window);
#ifdef __APPLE__
        HandFrontToLauncher();
#endif
    }
    port.gpuPicture.Close();
    for (auto &g : port.guestPictures) {
        g.picture->Close();
    }
    presenter.Close();
    SDL_DestroyWindow(window);
    while (port.replay.making) { // (a replay being made, finished first)
        port.ReplayMake();
    }
    port.StopVideo(); // (a video being recorded finished: before SDL_Quit, which takes its sound converters with it)
    port.called = nullptr;
    Arcade().Close(); // (the refresh clock stopped, the desktop's mode as it was)
    SDL_Quit();
    return 0;
}

} // namespace port
