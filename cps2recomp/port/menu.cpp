// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// The in-game menu (menu.h): the shared menu told what a CPS-2 game's is made of.
#include "menu.h"

#include <cstring>

#include "../recomp-common/menu_layout.h"
#include "../recomp-common/i18n.h"
#include "../recomp-common/icon.h"
#include "../assets/icon/icon_png.h"
#include "menu_font.h"
#include "shading.h"

#include "../machine/machine.h"
#include "../runtime/game.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <memory>
#include <set>
#include <string>

namespace port {

namespace {
    // What the in-game menu leaves out, to keep it to what a player changes while playing (the user's playtest,
    // 2026-11-29): the settings that are set once, on the launcher (port/main.cpp's kInLauncher lists them so it shows
    // them), and the online match's own (its menu, Port::OpenOnlineMenu, has those). training_mode is a session's own
    // state, which Start and Reset set: never a row.
    bool InGameMenu(const cps2recomp::Feature &feature) {
        const std::string name = feature.name, category = feature.category;
        if (category == "Arcade monitor") {
            return false; // (the CRT: its Settings)
        }
        if (category == cps2recomp::kAdvanced) {
            return false; // (a game's Advanced options: set once, on its page in the launcher)
        }
        if (category == "Online") {
            return name == "online_first_to"; // (beside Host a match; the rest: the launcher and the match's menu)
        }
        if (name == "display_shader") {
            return Shading::Beside(); // (a package without librashader draws none: no choice that does nothing)
        }
        for (const char *one : {"socd", "slowdown", "hidden_characters", "skip_intro", "keyboard_only", "export_svg", "window_size",
                                "display_vsync", "display_borderless", "display_drawn", "video_size", "video_replay", "scene_clip_length",
                                "model_export_size", "training_mode"}) {
            if (name == one) {
                return false;
            }
        }
        return true;
    }
    // A best score (Survival's, Ring out's): shown, never set in the menu; only beating it changes it
    bool ReadOnly(const char *name) {
        const size_t n = strlen(name);
        return n > 5 && !strcmp(name + n - 5, "_best");
    }
    // The order a tab's rows come in: those most often changed first (the rest after them, as the game lists them)
    int MenuRank(const char *name) {
        static const char *const kOrder[] = {
            "free_play", "run_ahead", "early_frame", "one_frame_less", "rewind", "practice_point", "rapid_fire",                                   // Game
            "display_shader", "display_shape", "display_scaling", "overlay_opacity", "custom_colours", "widescreen_walls", "input_lag", "fps_counter", "speedrun_timer", // Display
            "custom_soundtrack", "sound_filter",                                                                  // Sound
            "hit_boxes", "frame_data", "frame_meter", "input_display", "damage_readout", "health_refill", "gauge_refill",
            "restart_at", "frame_log",                                                                            // Training
        };
        for (size_t i = 0; i < std::size(kOrder); i++) {
            if (!strcmp(name, kOrder[i])) {
                return static_cast<int>(i);
            }
        }
        return static_cast<int>(std::size(kOrder));
    }

    // The first page's own rows
    enum { kCoin = 1, kStart2, kTest, kLeave };

} // namespace

bool InGameMenuRow(const cps2recomp::Feature &feature) {
    return InGameMenu(feature);
}

namespace {
    // (the hint line's names for the keys; a controller's buttons are shown as they look instead while one is used,
    // pad_look.h, but by the dot font's menu, which has the names of both)
    void NameButtons(recomp::MenuConfig &config) {
        const bool page = menu_font::Text() != nullptr;
        config.confirmName = page ? "Enter" : recomp::sdl::kConfirmName;
        config.closeName = recomp::sdl::kCloseName;
        config.tabsName = page ? "Q / E" : recomp::sdl::kTabsName;
        config.backName = page ? "Backspace" : recomp::sdl::kBackName;
        config.hotkeyName = page ? "H" : recomp::sdl::kHotkeyName;
    }
} // namespace

// (what a row of the board's settings adds to its description: when it is taken)
constexpr const char *kBoardWhen = "Taken when the board starts: Reset game (or quitting and starting the game again) puts it in.";

void Menu::OpenOnline(Online online) {
    m_menu.Close();
    recomp::MenuConfig config;
    // The tabbed menu, as the game's own menu (its CRT look: drawn on the game's own picture, at the board's size): the
    // command row (Back, Mute, leaving the match, Resume), then a tab for the match (its modes, this player's own picks)
    // and one for each of its pages under it (a mode's own page, Network stats)
    config.bar = {{recomp::MenuRow::Mute}, {recomp::MenuRow::Action, kLeave, online.leave, online.leaveDescription}};
    config.groups = {{{recomp::MenuRow::Page, 0, kOnlinePage}}, {{recomp::MenuRow::Resume}}}; // (not shown when tabbed)
    config.pages.push_back({kOnlinePage, "", "The match's modes and your own picks for them.", false});
    config.tabs.push_back({"Match", {kOnlinePage}});
    for (recomp::MenuPage page : online.pages) {
        if (page.parent == kOnlinePage) {
            config.tabs.push_back({page.name, {page.name}});
            page.parent.clear(); // (its own tab, not a row of the match's)
        }
        config.pages.push_back(page);
    }
    config.features = std::move(online.features);
    config.commands = std::move(online.commands);
    config.value = std::move(online.value);
    config.setValue = std::move(online.setValue);
    config.muted = [this] { return muted; };
    config.setMuted = [this](bool to) { muted = to; };
    NameButtons(config);
    config.title = title;
    m_onlineMenu = recomp::Menu();
    m_onlineMenu.SetFont(menu_font::Text());
    m_onlineMenu.SetCompact(m_menu.Compact()); // (the CRT look on a CRT or where chosen: drawn on the game's own picture then)
    m_onlineMenu.SetPad(m_pad);
    m_onlineMenu.Configure(std::move(config));
    m_onlineMenu.Open();
    m_online = true;
}

namespace {
    constexpr const char *kSavedMatches = "Saved matches";
    constexpr const char *kSavedScenes = "Saved scenes";
} // namespace

void Menu::Open(bool withStates) {
    if (onOpen) {
        onOpen();
    }
    m_online = false;
    m_onlineMenu.Close();
    Configure(withStates);
    m_menu.Open();
}

void Menu::Configure(bool withStates) {
    m_withStates = withStates;
    const cps2recomp::Game &game = cps2recomp::TheGame();
    recomp::MenuConfig config;
    // The standard layout (recomp-common/menu_layout.h, taken from this toolkit's, issue #196), as tabs: the command
    // row (Back, Save state, Load state, Slot, Reset game, Quit game, Resume) and the tabs Game, Display, Sound, Online,
    // Training, Modes, Stage, Cheats and Capture. Under Game: the speed, Mute, the Board page and the board's own rows.
    // (Game, Board, Cheats and Sound first, in that order, as the Game page lists them: the game's own page, with its
    // description, where it has one; their rows count the features that are on)
    const auto own = [&game](const char *name) -> const cps2recomp::Page * {
        for (const cps2recomp::Page &page : game.pages) {
            if (!strcmp(page.name, name)) {
                return &page;
            }
        }
        return nullptr;
    };
    const char *const standard[] = {recomp::layout::kGame, recomp::layout::kBoard, recomp::layout::kCheats, recomp::layout::kSound};
    for (const char *name : standard) {
        const cps2recomp::Page *page = own(name);
        config.pages.push_back({name, page ? page->parent : "", page ? page->description : ""});
    }
    config.pages.push_back({"Arcade monitor", "Display", "A CRT at the board's own resolution: set on the launcher."});
    std::vector<std::string> modes;
    for (const cps2recomp::Page &page : game.pages) {
        if (std::any_of(std::begin(standard), std::end(standard), [&page](const char *name) { return !strcmp(page.name, name); })) {
            continue;
        }
        // (such pages are ways of running the game: their rows do not count features that are on)
        config.pages.push_back({page.name, page.parent, page.description, false});
        if (page.top && !*page.parent && strcmp(page.name, recomp::layout::kModes)) {
            modes.push_back(page.name);
        }
    }
    recomp::layout::Rows rows;
    // (Stage, for a game with a choice of stage: where the fights are, whatever is played; fight/session.h)
    if (std::any_of(game.features.begin(), game.features.end(),
                    [](const cps2recomp::Feature &feature) { return !strcmp(feature.category, recomp::layout::kStage); })) {
        rows.heads.push_back(recomp::layout::kStage);
    }
    rows.modes = std::move(modes);
    rows.states = withStates;
    rows.actions = {
        {recomp::MenuRow::Action, kCoin, recomp::layout::kInsertCoin, "Puts a coin in the first slot."},
        {recomp::MenuRow::Action, kStart2, recomp::layout::kPlayer2Joins,
         "Presses player 2's Start: with a coin in (or free play), a second player to practise against."},
        {recomp::MenuRow::Action, kTest, recomp::layout::kTestMenu,
         "The game's own operator menu (the board's test switch, F2): its settings, such as difficulty and rounds. "
         "Its Exit row goes back."},
    };
    rows.resetOptionsDescription = "Puts every option back as it first was (the launcher's Enhanced preset), and the speed to full. "
                                   "The game's own settings (its Test menu) and the controls stay as they are.";
    rows.resetDescription = "Starts the board again, as if switched off and on.";
    // (as tabs: layout::Tabbed, which lays out the pages as Standard does as well; issue: the tabbed menu)
    recomp::layout::Tabbed(config, rows);
    // (the match replays, a tab of their own after Training: Keep my matches, the Replay viewer page, the replays; Tabbed
    // put the page as a row of the Game tab, as a page no tab has)
    if (replaysTab) {
        for (recomp::MenuPage &page : config.pages) {
            if (page.name == "Replays") {
                page.description = "Your matches, kept as you play them, to watch again, study and play on from.";
                page.counts = false;
            }
        }
        if (std::none_of(config.pages.begin(), config.pages.end(), [](const recomp::MenuPage &page) { return page.name == "Replays"; })) {
            config.pages.push_back({"Replays", "", "Your matches, kept as you play them, to watch again, study and play on from.", false});
        }
        for (recomp::MenuTab &tab : config.tabs) {
            tab.rows.erase(std::remove_if(tab.rows.begin(), tab.rows.end(),
                                          [](const recomp::MenuRow &row) { return row.kind == recomp::MenuRow::Page && row.title == "Replays"; }),
                           tab.rows.end());
        }
        auto training = std::find_if(config.tabs.begin(), config.tabs.end(),
                                     [](const recomp::MenuTab &tab) { return tab.name == recomp::layout::kTabTraining; });
        config.pages.push_back({kSavedMatches, "Replays", "", false});
        for (const ReplayPage &page : replayPages) {
            config.pages.push_back({page.name, kSavedMatches, page.description, false});
        }
        config.tabs.insert(training == config.tabs.end() ? config.tabs.end() : training + 1, recomp::MenuTab{"Replays", {"Replays", kSavedMatches}});
    }
    if (scenesPage) {
        config.pages.push_back({kSavedScenes, recomp::layout::kSceneExport,
                                "This game's saved scenes, clips and whole stages. Choose one to see it as 3D cut-outs in your browser.", false});
    }
    // (during an online match, the features the match decides for both players are left as it has them: a change on
    // one side alone would leave the two games apart; the host sets them before hosting)
    const std::function<bool(size_t)> decided = matchDecides;
    m_ids.assign(config.features.size(), "");
    // (the menu's rows are the game's features the in-game menu keeps, InGameMenu, most often changed first, MenuRank:
    // `of` maps a row back to the game's feature)
    const size_t base = config.features.size();
    auto of = std::make_shared<std::vector<size_t>>();
    for (size_t i = 0; i < game.features.size(); i++) {
        if (InGameMenu(game.features[i])) {
            of->push_back(i);
        }
    }
    std::stable_sort(of->begin(), of->end(), [&game](size_t a, size_t b) { return MenuRank(game.features[a].name) < MenuRank(game.features[b].name); });
    for (const size_t i : *of) {
        m_ids.push_back(game.features[i].name);
        const cps2recomp::Feature &feature = game.features[i];
        std::string description = feature.description;
        if (!strcmp(feature.category, recomp::layout::kBoard)) {
            description += std::string(" ") + kBoardWhen;
        }
        if (decided && decided(i)) {
            description += " During an online match it stays as the match has it (the host's, set before hosting, or off "
                           "for both), and can't be changed here.";
        }
        config.features.push_back({feature.category, feature.title, description, {feature.choices.begin(), feature.choices.end()},
                                   (feature.flags & cps2recomp::kFeatureFavourites) != 0});
    }
    // (the player's favourite stages, by name, the same for every list of them: settings.ini's [favourites] stages, the
    // names a "|" apart)
    {
        recomp::Ini settings(cps2recomp::SettingsPath());
        settings.load();
        auto favourites = std::make_shared<std::set<std::string>>();
        const std::string kept = settings.get("favourites", "stages");
        for (size_t at = 0; at < kept.size();) {
            const size_t bar = std::min(kept.find('|', at), kept.size());
            if (bar > at) {
                favourites->insert(kept.substr(at, bar - at));
            }
            at = bar + 1;
        }
        auto name = [of, base](size_t row, int choice) -> std::string {
            if (row < base || row - base >= of->size()) {
                return "";
            }
            const cps2recomp::Feature &f = cps2recomp::TheGame().features[(*of)[row - base]];
            return choice >= 0 && choice < static_cast<int>(f.choices.size()) ? f.choices[static_cast<size_t>(choice)] : "";
        };
        config.favourite = [favourites, name](size_t feature, int choice) { return favourites->count(name(feature, choice)) != 0; };
        config.setFavourite = [favourites, name](size_t feature, int choice, bool marked) {
            const std::string stage = name(feature, choice);
            if (stage.empty()) {
                return;
            }
            if (marked) {
                favourites->insert(stage);
            } else {
                favourites->erase(stage);
            }
            std::string all;
            for (const std::string &one : *favourites) {
                all += (all.empty() ? "" : "|") + one;
            }
            recomp::Ini file(cps2recomp::SettingsPath());
            file.load();
            file.set("favourites", "stages", all);
            file.save();
        };
    }
    for (const cps2recomp::Command &command : game.commands) {
        if (hosting && !strcmp(command.name, "online_host")) {
            config.commands.push_back({command.category, "Stop hosting",
                                       "Others can no longer join: the match's code stops working. Your game goes on as it is."});
            continue;
        }
        if (recordingVideo && !strcmp(command.name, "video_record")) {
            config.commands.push_back({command.category, "Stop recording video", "Ends the video being recorded and saves it."});
            continue;
        }
        if (timerRunning && !strcmp(command.name, "timer_start")) {
            config.commands.push_back({command.category, "Stop timer", "Stops the speedrun timer with its time kept on the picture."});
            continue;
        }
        if (recordingClip && !strcmp(command.name, "scene_clip")) {
            config.commands.push_back({command.category, "Stop recording", "Ends the clip being recorded here; its frames so far are kept."});
            continue;
        }
        config.commands.push_back({command.category, command.title, command.description});
    }
    // (the replays' rows: commands after the game's, Act tells them by their place)
    for (const ReplayRow &row : replays) {
        config.commands.push_back({row.page.empty() ? kSavedMatches : row.page, row.title, row.detail});
    }
    // (then the saved scenes')
    if (scenesPage) {
        for (const SceneRow &row : scenes) {
            config.commands.push_back({kSavedScenes, row.title, row.detail});
        }
    }
    // (a row's feature, by its place in the game's: SIZE_MAX for a row that is none)
    const auto featureOf = [of, base](size_t row) { return row >= base && row - base < of->size() ? (*of)[row - base] : SIZE_MAX; };
    config.value = [featureOf](size_t row) {
        const size_t feature = featureOf(row);
        return feature == SIZE_MAX ? 0 : cps2recomp::FeatureSetting(cps2recomp::TheGame().features[feature].name);
    };
    config.setValue = [this, decided, featureOf](size_t row, int value) {
        const size_t feature = featureOf(row);
        if (feature == SIZE_MAX || (decided && decided(feature)) || ReadOnly(cps2recomp::TheGame().features[feature].name)) {
            return;
        }
        const cps2recomp::Feature &f = cps2recomp::TheGame().features[feature];
        const bool changed = cps2recomp::FeatureSetting(f.name) != value;
        cps2recomp::SetFeatureValue(f.name, value);
        if (changed && !strcmp(f.category, recomp::layout::kBoard) && boardChanged) {
            boardChanged();
        }
    };
    // (of a long choice, those the launcher leaves in the menu: settings.ini's [menu], recomp-common/settings.h)
    {
        recomp::Ini settings(cps2recomp::SettingsPath());
        settings.load();
        std::vector<std::vector<bool>> offered;
        for (const recomp::FeatureInfo &info : cps2recomp::FeatureList()) {
            offered.push_back(recomp::MenuChoices(settings, info));
            if (info.flags & cps2recomp::kFeatureLauncherOnly) {
                // (none but the one chosen and off, which the menu always offers: the row can only be put back to off)
                offered.back().assign(std::max<size_t>(info.choices.size(), 2), false);
            }
        }
        config.offered = [offered, featureOf](size_t row, int choice) {
            const size_t feature = featureOf(row);
            if (feature < offered.size() && ReadOnly(cps2recomp::TheGame().features[feature].name)) {
                return false; // (only the one it is: Left and Right pass it by)
            }
            return feature >= offered.size() || choice < 0 || choice >= static_cast<int>(offered[feature].size()) || offered[feature][static_cast<size_t>(choice)];
        };
    }
    Speeds(config);
    config.speedDescription = "Left/Right: slow motion, or faster than the board. While playing, P (or a click of the right stick) stops "
                              "the game and starts it again; O (or, once stopped, the left trigger) goes on by one frame; - and = change "
                              "the speed.";
    config.muted = [this] { return muted; };
    config.setMuted = [this](bool to) { muted = to; };
    // (an option's default, which X puts back and against which a row shows as changed: as the launcher's Enhanced
    // preset has it, as Reset all options puts it)
    {
        const std::vector<recomp::FeatureInfo> list = cps2recomp::FeatureList();
        recomp::Ini preset("");
        recomp::SetPreset(preset, list, "enhanced");
        std::vector<int> defaults = recomp::FeatureValues(preset, list);
        config.defaultValue = [defaults = std::move(defaults), featureOf](size_t row) {
            const size_t feature = featureOf(row);
            return feature < defaults.size() ? defaults[feature] : 0;
        };
    }
    NameButtons(config);
    config.title = title;
    // (the icon at the command row's left: assets/icon)
    static const recomp::MenuIcon icon = recomp::sdl::MenuIconOf(kIconPng, kIconPngSize);
    config.icon = icon;
    // (each option's hotkey, shown on its row: H or Y there gives it one)
    LoadHotkeys();
    if (kHotkeys) {
        config.hotkey = [this](size_t feature) { return feature < m_ids.size() ? m_hotkeys.Of(m_ids[feature]).Name() : std::string(); };
    }
    m_menu.Configure(std::move(config));
    m_configured = true;
}

void Menu::LoadHotkeys() {
    recomp::Ini settings(cps2recomp::SettingsPath());
    settings.load();
    m_hotkeys.Load(settings.get("menu", "hotkeys"));
    m_hotkeysLoaded = true;
}

bool Menu::HotkeyListen(const SDL_Event &event, const std::function<std::string(recomp::Hotkey)> &taken) {
    if (!kHotkeys) {
        return false;
    }
    if (m_online || !m_menu.IsOpen()) {
        return false;
    }
    bool changed = false;
    const bool answered = recomp::sdl::HotkeyListen(event, m_menu, m_hotkeys, m_ids, taken, changed);
    if (changed) {
        recomp::Ini settings(cps2recomp::SettingsPath());
        settings.load();
        settings.set("menu", "hotkeys", m_hotkeys.Save());
        settings.save();
    }
    return answered;
}

std::string Menu::HotkeyPress(const SDL_Event &event) {
    if (!kHotkeys) {
        return "";
    }
    if (!m_hotkeysLoaded) {
        LoadHotkeys(); // (before the menu is first opened: those kept from before)
    }
    if (IsOpen() || m_hotkeys.Find(recomp::sdl::HotkeyOf(event)).empty()) {
        return "";
    }
    if (!m_configured) {
        Configure(m_withStates); // (the menu's options, for Step, before it is first opened)
    }
    return recomp::sdl::HotkeyPress(event, m_menu, m_hotkeys, m_ids);
}

Menu::Menu() {
    // (so that - and = work before the menu is first opened)
    recomp::MenuConfig config;
    Speeds(config);
    m_menu.Configure(std::move(config));
    m_menu.SetFont(menu_font::Text());
    m_onlineMenu.SetFont(menu_font::Text());
}

void Menu::Speeds(recomp::MenuConfig &config) {
    recomp::layout::Speeds(config);
}

Menu::Rate Menu::GameRate() const {
    const recomp::layout::Speed speed = recomp::layout::SpeedOf(m_menu.Speed());
    // (the slower of the player's choice and what the game's sources ask for: runtime/game.h)
    const int slowBy = cps2recomp::SlowMotion();
    if (slowBy > 1 && speed.frames * slowBy > speed.ticks) {
        return {1, slowBy};
    }
    const int fastBy = cps2recomp::FastMotion();
    if (fastBy > 1 && speed.frames == speed.ticks) {
        return {fastBy, 1};
    }
    return {speed.frames, speed.ticks};
}

void Menu::SetFullSpeed() {
    m_menu.SetSpeed(recomp::layout::kFull);
}

void Menu::Faster(int by) {
    m_menu.SetSpeed(m_menu.Speed() + by);
}

Menu::Action Menu::Buttons(uint16_t pressed) {
    unsigned buttons = 0;
    buttons |= (pressed & cps2recomp::kUp) ? recomp::kMenuUp : 0;
    buttons |= (pressed & cps2recomp::kDown) ? recomp::kMenuDown : 0;
    buttons |= (pressed & cps2recomp::kLeft) ? recomp::kMenuLeft : 0;
    buttons |= (pressed & cps2recomp::kRight) ? recomp::kMenuRight : 0;
    if (pressed & (cps2recomp::kPunch1 | cps2recomp::kPunch2 | cps2recomp::kPunch3 | cps2recomp::kKick1 | cps2recomp::kKick2 |
                   cps2recomp::kKick3 | cps2recomp::kStart)) {
        buttons |= recomp::kMenuConfirm;
    }
    // (a press of something else, a coin button say, still takes the note away, as it always did)
    if (pressed && !buttons && IsOpen()) {
        Shown().Note("");
    }
    return Press(buttons);
}

Menu::Action Menu::Press(unsigned buttons) {
    return Act(Shown().Buttons(buttons));
}

bool Menu::Mouse(const SDL_Event &event, SDL_Window *window, const recomp::sdl::MenuPlace &place, Action &action) {
    recomp::Menu::Chosen chosen;
    if (!IsOpen() || !recomp::sdl::MouseEvent(event, window, place, Shown(), chosen)) {
        action = Action::None;
        return false;
    }
    action = Act(chosen);
    return true;
}

Menu::Action Menu::Act(const recomp::Menu::Chosen &chosen) {
    switch (chosen.kind) {
    case recomp::Menu::Chosen::Save: return Action::Save;
    case recomp::Menu::Chosen::Load: return Action::Load;
    case recomp::Menu::Chosen::Quit: return Action::Quit;
    case recomp::Menu::Chosen::Reset: return Action::Reset;
    case recomp::Menu::Chosen::ResetOptions: return Action::ResetOptions;
    case recomp::Menu::Chosen::Command:
        m_command = static_cast<size_t>(chosen.id);
        if (!m_online && m_command >= cps2recomp::TheGame().commands.size()) {
            m_replay = m_command - cps2recomp::TheGame().commands.size();
            if (m_replay >= replays.size()) {
                m_scene = m_replay - replays.size();
                return Action::Scene;
            }
            return Action::Replay;
        }
        return m_online ? Action::OnlineCommand : Action::Command;
    case recomp::Menu::Chosen::Action:
        return chosen.id == kLeave    ? Action::Leave
               : chosen.id == kCoin   ? Action::Coin
               : chosen.id == kStart2 ? Action::Start2
               : chosen.id == kTest   ? Action::Test
                                      : Action::None;
    default: return Action::None;
    }
}

std::string Menu::ButtonName(recomp::MenuPad::Button button) const {
    if (m_online || m_configured || m_pad) {
        return Shown().ButtonName(button);
    }
    recomp::MenuConfig names; // (the menu was not open yet)
    NameButtons(names);
    return recomp::Tr(button == recomp::MenuPad::Back ? names.backName : names.confirmName);
}

} // namespace port
