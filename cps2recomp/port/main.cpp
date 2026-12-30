// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// The port's entry point: reads the ROM set, runs the game, shows and plays what it makes.
#include "game_info.h"

#include "../runtime/game.h"
#include "../runtime/lift.h"
#include "../runtime/native.h"
#include "../runtime/native_z80.h"
#include "../runtime/state.h"
#include "hud.h"
#include "i18n.h"
#include "../runtime/board.h"
#include "../fight/alternative.h"
#include "../fight/battle.h"
#include "../fight/court.h"
#include "../fight/tag.h"
#include "../fight/guest_stages.h"
#include "../fight/session.h"
#include "../beat/beat.h"
#include "../shmup/shmup.h"
#include "png_write.h"
#include "../model/image_files.h"
#include "present.h"
#include "gpu_picture.h"
#include "../runtime/beside.h"
#include "../runtime/spare.h"
#include "../runtime/guest.h"
#include "port.h"
#include "host_say.h" // (ArcadeRecomp: the host's say in who plays)
#include "../recomp-common/arcade_screen.h"
#include "../recomp-common/borderless.h"
#include "../recomp-common/folders.h"
#include "../recomp-common/menu.h"
#include "../recomp-common/proxy.h"
#include "../recomp-common/settings.h"
#include "../recomp-common/text.h"

#include <SDL3/SDL_main.h> // (on Windows the game is a windowed program: its main is called from WinMain)

#include <zlib.h>

#include <algorithm>
#include <iterator>
#include <chrono>
#include <cmath>
#include <map>
#include <optional>
#include <random>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <set>
#include <sstream>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif

using namespace cps2recomp;

// The last folder separator in a path: '/' anywhere, '\\' too on Windows (the launcher's paths there, or a file picked
// by hand, can be written with it); npos if none
static size_t LastSlash(const std::string &path) {
#ifdef _WIN32
    return path.find_last_of("/\\");
#else
    return path.find_last_of('/');
#endif
}

// (what the scene export says, in the language chosen: its words, then two spaces and the folder)
static std::string SaidOfScene(const std::string &said) {
    const size_t at = said.find("  ");
    return at == std::string::npos ? recomp::Tr(said) : recomp::Tr(said.substr(0, at)) + said.substr(at);
}

namespace port {

namespace {
    // The Overlay opacity: everything the port draws over the picture (labels keep brighter ink than their backplates on
    // busy stages)
    constexpr HudOpacity kOverlayOpacity[] = {{112, 232}, {64, 190}, {220, 255}};
    const HudOpacity &OverlayOpacity() {
        return kOverlayOpacity[std::clamp(FeatureValue("overlay_opacity"), 0, 2)];
    }
    constexpr HudOpacity kSpectatingOpacity = {48, 110}; // (the spectator's label: there, but out of the way)
    // The modes played online (battle::StartOnline; 3 the training session, session::StartSession), by number, and
    // their pages' names
    constexpr const char *kOnlineModes[] = {"Versus", "Ball battle", "Tag team battle", "Training"};
    constexpr int kOnlineTraining = 3;
    const Feature *FindFeature(const std::string &name) {
        for (const Feature &feature : TheGame().features) {
            if (name == feature.name) {
                return &feature;
            }
        }
        return nullptr;
    }
    bool OnlineModeHere(int mode) {
        return mode == 0 || (mode == 1 && FindFeature("court_points")) || (mode == 2 && FindFeature("team_size")) ||
               (mode == kOnlineTraining && session::Described());
    }
    // A player's own fighters' rows on the modes' pages (the board's player 1's, or player 2's: the host's side, or the
    // other side's, unless the host has swapped the sides)
    bool OwnRow(int player, const std::string &row) {
        return player == 0 ? row == "court_one" || row.rfind("team_1_", 0) == 0 : row == "court_two" || row.rfind("team_2_", 0) == 0;
    }
    // A game with a mode to start online (the host's pause in the menu is for them)
    bool ModesOnline() {
        return OnlineModeHere(1) || OnlineModeHere(2);
    }
    // A mode's page, online as on the Alternative modes page: by mode (1 to 3), its name, which is its features' category
    const char *OnlineModePage(int mode) {
        return mode == 1 ? "Ball battle" : mode == 2 ? "Tag team battle" : mode == kOnlineTraining ? modes::kTraining : "";
    }
    // What a row of a mode's page is online (false: not shown, as player 2 is a person and the session is the host's
    // to start): a player's own fighter (Pick: the side's, the other side's Fixed for them), how the court is looked at
    // (Own), or the host's to choose for both (Host; Netplay's Shared has them so: the options, and Widescreen too, which
    // is how much of the court both screens show and changes nothing the games play: the court's own width and the
    // rewrites it runs are the same with it on or off)
    bool OnlineModeRow(const Feature &feature, Port::OnlineRow &kind) {
        const std::string name = feature.name;
        if ((feature.flags & kFeatureSession) || name == "court_opponent" || name == "court_level" || name == "team_opponent" ||
            name == "team_difficulty") {
            return false;
        }
        kind = OwnRow(0, name) || OwnRow(1, name) ? Port::OnlineRow::Pick
               : name == "court_camera"           ? Port::OnlineRow::Own
                                                  : Port::OnlineRow::Host;
        return true;
    }
    // The mode whose page a feature is on online (0: none)
    int OnlineModeOf(const Feature &feature) {
        for (const int mode : {1, 2, kOnlineTraining}) {
            if (OnlineModeHere(mode) && feature.category == std::string(OnlineModePage(mode))) return mode;
        }
        return 0;
    }
    // Whether a "set" event may change the feature: one of the host's options of a mode's page
    bool OnlineHostRow(const Feature *feature) {
        Port::OnlineRow kind;
        if (feature && !strcmp(feature->category, "Board") && Netplay::MatchDecides(*feature)) {
            return true; // (the board's settings: the host's for both, taken when the board starts: the "reboot" event)
        }
        return feature && OnlineModeOf(*feature) && OnlineModeRow(*feature, kind) && kind == Port::OnlineRow::Host;
    }
    // The board's player at a side's first or second place in a match of `players` (-1: none; a side of one has no
    // second): the game's own teams (TheGame().matchOwner: 2 vs 2 in either team order, 2 vs 1, 1 vs 2), or players 1
    // and 3 against 2 and 4; in a match of two, player 1 against player 2
    int SidePlayer(int side, int place, int players) {
        const auto owner = TheGame().matchOwner;
        const int player = players == 2 ? (place == 0 ? side : -1) : owner ? owner(side, place) : side + 2 * place;
        if (player < 0 || player >= players || (place == 1 && player == SidePlayer(side, 0, players))) return -1;
        return player;
    }
} // namespace

namespace {
    port::GpuPicture *g_gpuPicture = nullptr; // (--video gpu-check)
} // namespace

namespace {
    constexpr uint32_t kStateVersion = 21; // (5: the 68000's wait kept; 6: the custom soundtrack's place; 7: the board timing's palette copy;
                                          // 8: widescreen's camera a frame ago; 9: a guest board's, runtime/guest.h;
                                          // 10: classic CPS-1 sound, machine/cps1_sound.h; 11: live tag swaps (upstream),
                                          // or MVC starting order/Cross Fever clock (the four-player preview);
                                          // 12: both branches combined; legacy MVC 11 parts are identified by their marks;
                                          // 13: either board DMA timing (upstream) or MVC partner-tag input edges (preview);
                                          // 14: both layouts combined; 15: Marvel vs. Capcom's ball battle;
                                          // 16: the camera and match the alternative modes want, fight/alternative.cpp;
                                          // 17: the dummy's count down before recording, fight/training.cpp;
                                          // 18: the layout of 17; a CPS-1's timing changed, so a match kept before plays otherwise;
                                          // 19: the Ball battle's own Widescreen, fight/court.cpp;
                                          // 20: the QSound board's bus on a CPS-1, machine/m68k.h, SoundBusWait;
                                          // 21: a CPS-2's timing as a board's is measured: its QSound bus and its object RAM's walk)

    // (a path is UTF-8 text: by its wide name on Windows, where a folder with an accent is not in the system's code page)
    FILE *OpenFile(const std::string &path, const wchar_t *wideMode, const char *mode) {
#ifdef _WIN32
        (void)mode;
        return _wfopen(TextPath(path).wstring().c_str(), wideMode);
#else
        (void)wideMode;
        return fopen(path.c_str(), mode);
#endif
    }
    bool ReadFile(const std::string &path, std::vector<uint8_t> &data) {
        FILE *f = OpenFile(path, L"rb", "rb");
        if (!f) {
            return false;
        }
        fseek(f, 0, SEEK_END);
        data.resize(static_cast<size_t>(ftell(f)));
        fseek(f, 0, SEEK_SET);
        const bool ok = fread(data.data(), 1, data.size(), f) == data.size();
        fclose(f);
        return ok;
    }
    bool WriteFile(const std::string &path, const void *data, size_t size) {
        FILE *f = OpenFile(path, L"wb", "wb");
        if (!f) {
            return false;
        }
        const bool ok = fwrite(data, 1, size, f) == size;
        fclose(f);
        return ok;
    }
    // A file of the player's: written whole beside the old one, which it replaces only then (a full disk or a program that
    // is ended meanwhile leaves the old one)
    bool WriteWhole(const std::string &path, const void *data, size_t size) {
        const std::string part = path + ".new";
        FILE *f = OpenFile(part, L"wb", "wb");
        if (!f) {
            return false;
        }
        bool ok = fwrite(data, 1, size, f) == size;
        ok = fclose(f) == 0 && ok;
        std::error_code failed;
        if (ok) {
            std::filesystem::rename(std::filesystem::u8path(part), std::filesystem::u8path(path), failed);
        }
        if (!ok || failed) {
            std::filesystem::remove(std::filesystem::u8path(part), failed);
            return false;
        }
        return true;
    }
    // What closes a state's file: a mark and the checksum of all before it, so that a damaged one is never put into the game.
    // A file of an older build has none and is read as it is.
    constexpr char kStateEnd[8] = {'A', 'G', 'S', 'T', 'A', 'T', 'E', '1'};
    uint32_t StateSum(const std::vector<uint8_t> &data, size_t size) {
        uint32_t sum = 2166136261u;
        for (size_t n = 0; n < size; n++) {
            sum = (sum ^ data[n]) * 16777619u;
        }
        return sum;
    }
    void CloseState(std::vector<uint8_t> &data) {
        const uint32_t sum = StateSum(data, data.size());
        data.insert(data.end(), kStateEnd, kStateEnd + sizeof(kStateEnd));
        for (int n = 0; n < 4; n++) {
            data.push_back(static_cast<uint8_t>(sum >> (8 * n)));
        }
    }
    bool OpenState(std::vector<uint8_t> &data) {
        const size_t end = sizeof(kStateEnd) + 4;
        if (data.size() < end || memcmp(data.data() + data.size() - end, kStateEnd, sizeof(kStateEnd))) {
            return true;
        }
        uint32_t sum = 0;
        for (int n = 0; n < 4; n++) {
            sum |= static_cast<uint32_t>(data[data.size() - 4 + n]) << (8 * n);
        }
        data.resize(data.size() - end);
        return sum == StateSum(data, data.size());
    }
    // "FRAME:path"
    bool AtFrame(const std::string &spec, uint64_t frame, std::string &path) {
        const size_t colon = spec.find(':');
        if (spec.empty() || colon == std::string::npos || strtoull(spec.c_str(), nullptr, 10) != frame) {
            return false;
        }
        path = spec.substr(colon + 1);
        return true;
    }
    uint64_t Random(uint64_t &state) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    }
} // namespace

// The board's settings that game.cfg declares (board_option_1 to board_option_12): choices of the board's DIP switches,
// on a "Board" page of the menu and the launcher. Each line is
//   name | title | bank:low-high | description | choice=value | choice=value ...
// (the bank A, B or C, the bits low to high, each choice's value as the bits hold it). "As the board is set", the
// first choice, leaves the bits as game.cfg's dip has them.
namespace {
    struct BoardOption {
        std::string name, title, description;
        int bank = 0, low = 0, high = 0;
        std::vector<std::string> names;
        std::vector<uint8_t> values;
        std::vector<const char *> choices; // ("As the board is set", then the names)
    };
    // (a deque: Feature keeps pointers into these strings, which must not move)
    std::deque<BoardOption> g_boardOptions;

    std::string Trimmed(const std::string &s) {
        const size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
        return a == std::string::npos ? "" : s.substr(a, b - a + 1);
    }

    bool ParseBoardOption(const char *text, BoardOption &option, std::string &error) {
        std::vector<std::string> fields;
        std::string line = text;
        for (size_t at = 0; at <= line.size();) {
            const size_t bar = std::min(line.find('|', at), line.size());
            fields.push_back(Trimmed(line.substr(at, bar - at)));
            at = bar + 1;
        }
        option.name = fields[0];
        const std::string what = "game.cfg's board option " + (option.name.empty() ? std::string("\"") + text + "\"" : option.name);
        if (fields.size() < 5 || option.name.empty()) {
            error = what + ": name | title | bank:low-high | description | at least one choice=value";
            return false;
        }
        option.title = fields[1];
        option.description = fields[3];
        char bank = 0;
        int consumed = 0;
        const int got = sscanf(fields[2].c_str(), "%c:%d-%d%n", &bank, &option.low, &option.high, &consumed);
        if (got != 3) {
            consumed = 0;
            if (sscanf(fields[2].c_str(), "%c:%d%n", &bank, &option.low, &consumed) != 2) consumed = 0;
            option.high = option.low;
        }
        if (consumed != static_cast<int>(fields[2].size()) || bank < 'A' || bank > 'C' ||
            option.low < 0 || option.high > 7 || option.low > option.high) {
            error = what + ": bits must be A:0-2 or A:6, with no trailing characters";
            return false;
        }
        option.bank = bank - 'A';
        const unsigned limit = 1u << (option.high - option.low + 1);
        for (size_t n = 4; n < fields.size(); n++) {
            const size_t eq = fields[n].rfind('=');
            char *end = nullptr;
            const unsigned long value = eq == std::string::npos ? 0 : strtoul(fields[n].c_str() + eq + 1, &end, 0);
            if (eq == std::string::npos || eq == 0 || end == fields[n].c_str() + eq + 1 || *end || value >= limit) {
                error = what + ": the choice \"" + fields[n] + "\" is not name=value, with a value its bits can hold";
                return false;
            }
            option.names.push_back(Trimmed(fields[n].substr(0, eq)));
            option.values.push_back(static_cast<uint8_t>(value));
        }
        return true;
    }
} // namespace

// Reads game.cfg's board options (none: no Board page); false, with what is wrong, if one cannot be read
bool ReadBoardOptions(std::string &error) {
    static const char *const kTexts[] = {
#ifdef GAME_BOARD_OPTION_1
        GAME_BOARD_OPTION_1,
#endif
#ifdef GAME_BOARD_OPTION_2
        GAME_BOARD_OPTION_2,
#endif
#ifdef GAME_BOARD_OPTION_3
        GAME_BOARD_OPTION_3,
#endif
#ifdef GAME_BOARD_OPTION_4
        GAME_BOARD_OPTION_4,
#endif
#ifdef GAME_BOARD_OPTION_5
        GAME_BOARD_OPTION_5,
#endif
#ifdef GAME_BOARD_OPTION_6
        GAME_BOARD_OPTION_6,
#endif
#ifdef GAME_BOARD_OPTION_7
        GAME_BOARD_OPTION_7,
#endif
#ifdef GAME_BOARD_OPTION_8
        GAME_BOARD_OPTION_8,
#endif
#ifdef GAME_BOARD_OPTION_9
        GAME_BOARD_OPTION_9,
#endif
#ifdef GAME_BOARD_OPTION_10
        GAME_BOARD_OPTION_10,
#endif
#ifdef GAME_BOARD_OPTION_11
        GAME_BOARD_OPTION_11,
#endif
#ifdef GAME_BOARD_OPTION_12
        GAME_BOARD_OPTION_12,
#endif
        nullptr};
    g_boardOptions.clear();
    for (const char *const *text = kTexts; *text; text++) {
        BoardOption &option = g_boardOptions.emplace_back();
        if (!ParseBoardOption(*text, option, error)) {
            g_boardOptions.clear();
            return false;
        }
        option.choices.push_back("As the board is set");
        for (const std::string &name : option.names) {
            option.choices.push_back(name.c_str());
        }
    }
    return true;
}

// Free play as the board keeps it (game.cfg's board_free_play; issue #712): where the operator's own free play is, so
// that the menu's Free play and the board's setting are one. Either a byte of the settings memory, at each of the places
// the board keeps it (a CPS-2 keeps its settings record twice), or bits of the DIP switches:
//   board_free_play = eeprom 0x00 0x30 | free play's value | the value put back when it is switched off [| mask]
//   board_free_play = dip C:2 | free play's value | the value put back when it is switched off
// (the bytes as the game reads them: byte n of the record is word n/2's high byte when n is even). A DIP switch is set
// as the Board page's options are, before every frame (taken when the board starts or is reset). The settings memory
// is changed between frames, offline and only with the player's own (not online, a replay or a movie): the menu's Free
// play written there, and free play chosen or not in the game's test menu taken into the menu's. The game's sources still
// put free play in at once (each game's coins); the board's own setting is what the board starts with, and what its test
// menu shows.
namespace {
    struct BoardFreePlay {
        bool dip = false;
        struct Place {
            int at = 0;
            int on = -1, off = -1; // (a place's own values, BYTE=ON/OFF; -1: the line's)
        };
        std::vector<Place> bytes; // (eeprom: the places)
        int bank = 0, low = 0, high = 0; // (dip)
        uint8_t on = 0, off = 0, mask = 0xFF;
    };
    std::optional<BoardFreePlay> g_boardFreePlay;

    bool ReadBoardFreePlay(std::string &error) {
        g_boardFreePlay.reset();
        SetBoardKeepsFreePlay(false);
#ifdef GAME_BOARD_FREE_PLAY
        std::vector<std::string> fields;
        const std::string line = GAME_BOARD_FREE_PLAY;
        for (size_t at = 0; at <= line.size();) {
            const size_t bar = std::min(line.find('|', at), line.size());
            fields.push_back(Trimmed(line.substr(at, bar - at)));
            at = bar + 1;
        }
        const std::string what = "game.cfg's board_free_play";
        BoardFreePlay fp;
        auto number = [](const std::string &text, unsigned long &value) {
            char *end = nullptr;
            value = strtoul(text.c_str(), &end, 0);
            return !text.empty() && end && !*end;
        };
        unsigned long on = 0, off = 0, mask = 0xFF;
        if (fields.size() < 3 || fields.size() > 4 || !number(fields[1], on) || !number(fields[2], off) ||
            (fields.size() == 4 && !number(fields[3], mask)) || on > 0xFF || off > 0xFF || mask > 0xFF || !mask) {
            error = what + ": eeprom BYTE ... | free play's value | the value when off [| mask], or dip C:2 | value | value";
            return false;
        }
        std::istringstream where(fields[0]);
        std::string kind;
        where >> kind;
        if (kind == "eeprom") {
            for (std::string place; where >> place;) {
                // (BYTE, or BYTE=ON/OFF: a byte with values of its own, a flag the board keeps beside its coin mode)
                BoardFreePlay::Place one;
                unsigned long at = 0, own = 0, ownOff = 0;
                const size_t eq = place.find('='), slash = place.find('/');
                if (!number(place.substr(0, eq), at) || at >= 128 ||
                    (eq != std::string::npos && (slash == std::string::npos || slash < eq || !number(place.substr(eq + 1, slash - eq - 1), own) ||
                                                 !number(place.substr(slash + 1), ownOff) || own > 0xFF || ownOff > 0xFF))) {
                    error = what + ": a place is a byte of the settings memory, 0 to 127, or BYTE=ON/OFF";
                    return false;
                }
                one.at = static_cast<int>(at);
                if (eq != std::string::npos) {
                    one.on = static_cast<int>(own);
                    one.off = static_cast<int>(ownOff);
                }
                fp.bytes.push_back(one);
            }
            if (fp.bytes.empty()) {
                error = what + ": eeprom needs at least one byte";
                return false;
            }
            fp.mask = static_cast<uint8_t>(mask);
        } else if (kind == "dip") {
            std::string bits;
            where >> bits;
            char bank = 0;
            int consumed = 0;
            if (sscanf(bits.c_str(), "%c:%d-%d%n", &bank, &fp.low, &fp.high, &consumed) != 3) {
                consumed = 0;
                if (sscanf(bits.c_str(), "%c:%d%n", &bank, &fp.low, &consumed) != 2) consumed = 0;
                fp.high = fp.low;
            }
            if (consumed == 0 || consumed != static_cast<int>(bits.size()) || bank < 'A' || bank > 'C' || fp.low < 0 ||
                fp.high > 7 || fp.low > fp.high || on >= (1u << (fp.high - fp.low + 1)) || off >= (1u << (fp.high - fp.low + 1))) {
                error = what + ": dip bits are A:0-2 or C:2, and the values ones they can hold";
                return false;
            }
            fp.dip = true;
            fp.bank = bank - 'A';
        } else {
            error = what + ": it is eeprom or dip";
            return false;
        }
        fp.on = static_cast<uint8_t>(on);
        fp.off = static_cast<uint8_t>(off);
        g_boardFreePlay = fp;
        SetBoardKeepsFreePlay(true);
#else
        (void)error;
#endif
        return true;
    }

    uint8_t *EepromByte(Eeprom &eeprom, int at) {
        uint8_t *bytes = reinterpret_cast<uint8_t *>(eeprom.words);
        if (eeprom.eightBit) {
            return bytes + at;
        }
        // (word at/2 as the 68000 reads it: the even byte is the high one)
        static const uint16_t probe = 1;
        const bool little = *reinterpret_cast<const uint8_t *>(&probe) == 1;
        const bool high = (at & 1) == 0;
        return bytes + (at & ~1) + (high == little ? 1 : 0);
    }
} // namespace

// Whether the board's settings memory says free play (the first place the board keeps the setting)
bool BoardSaysFreePlay(Eeprom &eeprom) {
    return g_boardFreePlay && !g_boardFreePlay->dip &&
           (*EepromByte(eeprom, g_boardFreePlay->bytes[0].at) & g_boardFreePlay->mask) == g_boardFreePlay->on;
}

// The board's setting as it is (the first place the board keeps it); -1 when there is none, or the byte is blank (0xFF: a
// new settings memory the game has not written its defaults to is not a coin mode to go back to)
int BoardFreePlaySetting(Eeprom &eeprom) {
    if (!g_boardFreePlay || g_boardFreePlay->dip) {
        return -1;
    }
    const uint8_t byte = *EepromByte(eeprom, g_boardFreePlay->bytes[0].at);
    return byte == 0xFF ? -1 : byte & g_boardFreePlay->mask;
}

// Free play put in the board's settings memory, or taken out (every place the board keeps it): off, the setting `off`
// (the coin mode the board had before; -1: game.cfg's, the game's own default)
void PutBoardFreePlay(Eeprom &eeprom, bool on, int off) {
    if (!g_boardFreePlay || g_boardFreePlay->dip) {
        return;
    }
    const BoardFreePlay &fp = *g_boardFreePlay;
    const uint8_t value = on ? fp.on : off >= 0 ? static_cast<uint8_t>(off) : fp.off;
    for (const BoardFreePlay::Place &place : fp.bytes) {
        uint8_t &byte = *EepromByte(eeprom, place.at);
        const int own = on ? place.on : place.off;
        byte = static_cast<uint8_t>((byte & ~fp.mask) | ((own >= 0 ? static_cast<uint8_t>(own) : value) & fp.mask));
    }
    eeprom.changed = true;
}

// Whether every place the board keeps the setting holds the same (not while the game is writing its settings)
bool BoardFreePlayAgrees(Eeprom &eeprom) {
    if (!g_boardFreePlay || g_boardFreePlay->dip) {
        return true;
    }
    const BoardFreePlay &fp = *g_boardFreePlay;
    // (each place free play or not alike: a place of its own values says free play with its ON)
    const bool first = BoardSaysFreePlay(eeprom);
    return std::all_of(fp.bytes.begin(), fp.bytes.end(), [&](const BoardFreePlay::Place &place) {
        return ((*EepromByte(eeprom, place.at) & fp.mask) == (place.on >= 0 ? place.on : fp.on)) == first;
    });
}

bool BoardFreePlayInMemory() {
    return g_boardFreePlay && !g_boardFreePlay->dip;
}

// The DIP switches as the Board page's choices have them: the board's, with each chosen option's bits put in
void ApplyBoardOptions(Machine &machine) {
    uint8_t dip[3];
    std::copy(machine.DipAsSet(), machine.DipAsSet() + 3, dip);
    for (const BoardOption &option : g_boardOptions) {
        const int choice = FeatureValue(option.name.c_str());
        if (choice <= 0 || choice > static_cast<int>(option.values.size())) {
            continue;
        }
        // (ArcadeRecomp: an online match of three or four: the cabinet is as game.cfg has it, for the most players)
        if (option.name == "board_cabinet" && TheGame().matchPlayers && TheGame().matchPlayers() > 2) {
            continue;
        }
        const uint8_t mask = static_cast<uint8_t>(((1u << (option.high - option.low + 1)) - 1) << option.low);
        dip[option.bank] = static_cast<uint8_t>((dip[option.bank] & ~mask) | ((option.values[choice - 1] << option.low) & mask));
    }
    // (free play kept by a DIP switch: the menu's Free play sets it; off, the switch is as the board and the options have it)
    if (g_boardFreePlay && g_boardFreePlay->dip && FeatureOn("free_play")) {
        const BoardFreePlay &fp = *g_boardFreePlay;
        const uint8_t mask = static_cast<uint8_t>(((1u << (fp.high - fp.low + 1)) - 1) << fp.low);
        dip[fp.bank] = static_cast<uint8_t>((dip[fp.bank] & ~mask) | ((fp.on << fp.low) & mask));
    }
    std::copy(dip, dip + 3, machine.dip);
}

// The cheats that game.cfg declares (cheat_1 to cheat_16): writes to the work RAM, made before every frame while the
// cheat is on, on a "Cheats" page of the menu and the launcher. Each line is
//   name | title | description | [when ADDR.s=VAL | ] choice: ADDR.s=VAL ADDR.s=VAL ... | choice: ...
// (hex; s is b, w or l; "when ADDR.s!=VAL" too). A cheat with one choice (On) is switched on and off.
namespace {
    struct RamWrite {
        uint32_t address = 0;
        char size = 'b';
        uint32_t value = 0;
    };
    struct Cheat {
        std::string name, title, description;
        bool when = false, whenNot = false;
        RamWrite condition;
        std::vector<std::string> names;
        std::vector<std::vector<RamWrite>> writes;
        std::vector<const char *> choices; // ("Off", then the names)
    };
    std::deque<Cheat> g_cheats; // (a deque: Feature keeps pointers into these strings)

    // "ADDR.s=VAL" (or "!=" when `notEqual` may be given); false if it is not that, or not in the work RAM
    bool ParseRamWrite(const std::string &text, RamWrite &write, bool *notEqual = nullptr) {
        char *end;
        write.address = static_cast<uint32_t>(strtoul(text.c_str(), &end, 16));
        if (end == text.c_str() || end[0] != '.' || (end[1] != 'b' && end[1] != 'w' && end[1] != 'l')) {
            return false;
        }
        write.size = end[1];
        const char *rest = end + 2;
        if (notEqual) {
            *notEqual = rest[0] == '!';
            if (*notEqual) {
                rest++;
            }
        }
        if (rest[0] != '=' || !rest[1]) {
            return false;
        }
        const unsigned long long value = strtoull(rest + 1, &end, 16);
        const unsigned long long limit = write.size == 'b' ? 0xFF : write.size == 'w' ? 0xFFFF : 0xFFFFFFFFull;
        const int bytes = write.size == 'b' ? 1 : write.size == 'w' ? 2 : 4;
        if (*end || value > limit || write.address < 0xFF0000 || write.address + bytes - 1 > 0xFFFFFF ||
            (bytes > 1 && (write.address & 1))) {
            return false;
        }
        write.value = static_cast<uint32_t>(value);
        return true;
    }

    bool ParseCheat(const char *text, Cheat &cheat, std::string &error) {
        std::vector<std::string> fields;
        const std::string line = text;
        for (size_t at = 0; at <= line.size();) {
            const size_t bar = std::min(line.find('|', at), line.size());
            fields.push_back(Trimmed(line.substr(at, bar - at)));
            at = bar + 1;
        }
        cheat.name = fields[0];
        const std::string what = "game.cfg's cheat " + (cheat.name.empty() ? std::string("\"") + text + "\"" : cheat.name);
        if (fields.size() < 4 || cheat.name.empty()) {
            error = what + ": name | title | description | [when ADDR.s=VAL |] choice: ADDR.s=VAL ...";
            return false;
        }
        cheat.title = fields[1];
        cheat.description = fields[2];
        size_t n = 3;
        if (fields[n].rfind("when ", 0) == 0) {
            cheat.when = true;
            if (!ParseRamWrite(Trimmed(fields[n].substr(5)), cheat.condition, &cheat.whenNot)) {
                error = what + ": the condition \"" + fields[n] + "\" is not when ADDR.s=VAL (or !=) in the work RAM, FF0000-FFFFFF";
                return false;
            }
            n++;
        }
        if (n >= fields.size()) {
            error = what + ": it has no choice (choice: ADDR.s=VAL ...)";
            return false;
        }
        for (; n < fields.size(); n++) {
            const size_t colon = fields[n].find(':');
            std::vector<RamWrite> writes;
            std::istringstream words(colon == std::string::npos ? std::string() : fields[n].substr(colon + 1));
            std::string word;
            while (words >> word) {
                RamWrite write;
                if (!ParseRamWrite(word, write)) {
                    error = what + ": \"" + word + "\" is not ADDR.s=VAL (s: b, w or l; a word or long at an even address) in the work RAM, FF0000-FFFFFF";
                    return false;
                }
                writes.push_back(write);
            }
            if (colon == std::string::npos || colon == 0 || writes.empty()) {
                error = what + ": the choice \"" + fields[n] + "\" is not name: ADDR.s=VAL ...";
                return false;
            }
            cheat.names.push_back(Trimmed(fields[n].substr(0, colon)));
            cheat.writes.push_back(writes);
        }
        return true;
    }

    uint32_t RamValue(const RamWrite &at) {
        return at.size == 'b' ? Ram8(at.address) : at.size == 'w' ? Ram16(at.address) : Ram32(at.address);
    }
} // namespace

// Reads game.cfg's cheats (none: no Cheats page); false, with what is wrong, if one cannot be read
bool ReadCheats(std::string &error) {
    static const char *const kTexts[] = {
#ifdef GAME_CHEAT_1
        GAME_CHEAT_1,
#endif
#ifdef GAME_CHEAT_2
        GAME_CHEAT_2,
#endif
#ifdef GAME_CHEAT_3
        GAME_CHEAT_3,
#endif
#ifdef GAME_CHEAT_4
        GAME_CHEAT_4,
#endif
#ifdef GAME_CHEAT_5
        GAME_CHEAT_5,
#endif
#ifdef GAME_CHEAT_6
        GAME_CHEAT_6,
#endif
#ifdef GAME_CHEAT_7
        GAME_CHEAT_7,
#endif
#ifdef GAME_CHEAT_8
        GAME_CHEAT_8,
#endif
#ifdef GAME_CHEAT_9
        GAME_CHEAT_9,
#endif
#ifdef GAME_CHEAT_10
        GAME_CHEAT_10,
#endif
#ifdef GAME_CHEAT_11
        GAME_CHEAT_11,
#endif
#ifdef GAME_CHEAT_12
        GAME_CHEAT_12,
#endif
#ifdef GAME_CHEAT_13
        GAME_CHEAT_13,
#endif
#ifdef GAME_CHEAT_14
        GAME_CHEAT_14,
#endif
#ifdef GAME_CHEAT_15
        GAME_CHEAT_15,
#endif
#ifdef GAME_CHEAT_16
        GAME_CHEAT_16,
#endif
        nullptr};
    g_cheats.clear();
    for (const char *const *text = kTexts; *text; text++) {
        Cheat &cheat = g_cheats.emplace_back();
        if (!ParseCheat(*text, cheat, error)) {
            g_cheats.clear();
            return false;
        }
        cheat.choices.push_back("Off");
        for (const std::string &name : cheat.names) {
            cheat.choices.push_back(name.c_str());
        }
    }
    return true;
}

// The cheats that are on, their writes made (while their condition holds): before every frame the game runs, run-ahead's
// too
void ApplyCheats() {
    for (const Cheat &cheat : g_cheats) {
        const int choice = FeatureValue(cheat.name.c_str());
        if (choice <= 0 || choice > static_cast<int>(cheat.writes.size())) {
            continue;
        }
        if (cheat.when && (RamValue(cheat.condition) == cheat.condition.value) == cheat.whenNot) {
            continue;
        }
        for (const RamWrite &write : cheat.writes[choice - 1]) {
            if (write.size == 'b') {
                SetRam8(write.address, static_cast<uint8_t>(write.value));
            } else if (write.size == 'w') {
                SetRam16(write.address, static_cast<uint16_t>(write.value));
            } else {
                SetRam32(write.address, write.value);
            }
        }
    }
}

// Configuration declarations use the existing feature registry; duplicate names are errors, not a second mechanism.
bool ReadDeclaredFeatures(std::string& error) {
    if (!ReadBoardOptions(error) || !ReadCheats(error) || !ReadBoardFreePlay(error)) return false;
    std::set<std::string> names;
    for (const auto& feature : TheGame().features) names.insert(feature.name);
    for (const auto& option : g_boardOptions) {
        if (!names.insert(option.name).second) { error = "duplicate game.cfg feature: " + option.name; return false; }
    }
    for (const auto& cheat : g_cheats) {
        if (!names.insert(cheat.name).second) { error = "duplicate game.cfg feature: " + cheat.name; return false; }
    }
    return true;
}

// Every game's features that come from the port itself (after the game's own: RegisterGame), for the game and
// for the list the launcher asks for (--list-features)
// The board's timing: the port's slowdown feature ("Arcade perfect", the first choice, unless another is chosen), or
// what the game's sources say (Game::boardTiming)
bool BoardTimingWanted() {
    return TheGame().boardTiming ? TheGame().boardTiming() : FeatureValue("slowdown") == 0;
}

#ifndef __ANDROID__
// (side_art_blur: how wide Blurred game's blur is, backdrop.h's BackdropDivisor; changed live, as Side art is)
static bool LinesEverywhere();
static void SideArtBlurFeature() {
    TheGame().features.push_back({"side_art_blur", kBesidePage, "Side art blur",
                                  "With Side art on Blurred game: how blurred the sides are. Medium: the game still made "
                                  "out behind the blur. Light: half as blurred, the game plainer. Heavy: twice as "
                                  "blurred, its shapes soft.",
                                  0, {"Medium", "Light", "Heavy"}});
}
#endif

void RegisterPortFeatures() {
    // Match replays (match_replay.h), for a game that says when a round is fought: the Replays tab's switch, and the
    // Replay viewer page's switches for the training readouts while one is watched (each the readout's own choices)
    if (TheGame().fighting) {
        Game &game = TheGame();
        game.features.push_back({"match_replays", kReplays, "Keep my matches",
                                 "Every match you play, offline or online, is kept as a small file (the latest 60), and listed "
                                 "below to watch again: stopped, a frame at a time, rewound, slowed, with the hit boxes and "
                                 "readouts if you like, and to take over either side from any moment. Not in training.",
                                 kFeatureEnhanced});
        game.pages.push_back({kReplayViewer, kReplays,
                              "What is drawn over a replay as it plays, and its controls bar: each training readout by itself, "
                              "whether or not it is on in training."});
        game.features.push_back({"replay_bar", kReplayViewer, "Controls bar",
                                 "The bar at the bottom while a replay plays: where it is, the rounds, and the controls. Shown "
                                 "while you use it (and while stopped) and out of the way after a few seconds, always, or never.",
                                 0, {"Shown while used", "Always", "Hidden"}});
        static std::deque<std::string> names;
        const size_t count = game.features.size();
        for (const char *shown : kReplayShown) {
            for (size_t i = 0; i < count; i++) {
                const Feature feature = game.features[i];
                if (strcmp(feature.name, shown) != 0) {
                    continue;
                }
                names.push_back(std::string("replay_") + shown);
                Feature viewer = feature;
                viewer.name = names.back().c_str();
                viewer.category = kReplayViewer;
                viewer.flags = (feature.flags & ~(kFeatureTraining | kFeatureSession | kFeatureOwn | kFeatureExclusive)) |
                               (!strcmp(shown, "hit_boxes") || !strcmp(shown, "input_display") ? +kFeatureEnhanced : 0u);
                game.features.push_back(viewer);
                break;
            }
        }
    }
    // (the board's settings from game.cfg: ReadBoardOptions)
    if (!g_boardOptions.empty()) {
        if (std::none_of(TheGame().pages.begin(), TheGame().pages.end(), [](const Page &page) { return !strcmp(page.name, "Board"); })) {
            TheGame().pages.push_back({"Board", "", "The board's own settings, its DIP switches: each as the board is set unless chosen here."});
        }
        for (const BoardOption &option : g_boardOptions) {
            TheGame().features.push_back({option.name.c_str(), "Board", option.title.c_str(), option.description.c_str(), kFeatureOwn, option.choices});
        }
    }
    // (the cheats from game.cfg: ReadCheats; on the game's own Cheats page, if its sources have one)
    if (!g_cheats.empty()) {
        Game &game = TheGame();
        if (std::none_of(game.pages.begin(), game.pages.end(), [](const Page &page) { return !strcmp(page.name, "Cheats"); })) {
            game.pages.push_back({"Cheats", "", "Changes to the game's memory, for trying things out: each off unless chosen, and they can be switched any time."});
        }
        for (const Cheat &cheat : g_cheats) {
            game.features.push_back({cheat.name.c_str(), "Cheats", cheat.title.c_str(), cheat.description.c_str(), kFeatureOwn, cheat.choices});
        }
    }

    // (the input latency page, under Game: run-ahead, early frame, and a game's own such as Super Turbo's One frame less)
    TheGame().pages.push_back({kInputLatencyPage, "Game",
                               "Less input lag than the board, each its own way. The game plays the same with any of them."});
    // (run_ahead: Port::RunAhead)
    TheGame().features.push_back({"run_ahead", kInputLatencyPage, "Run-ahead",
                                  "Shows the game a frame or two further on than it is, so that what you press is seen sooner than "
                                  "on the board (input lag taken away). The game runs as it does without it; it takes two to four "
                                  "times the processor. Never more frames than the game's own lag (the Input lag readout finds it in a "
                                  "fight; until then Auto runs 1 at most). Auto: as many as this machine has time for, from none to 3: "
                                  "fewer as soon as frames start coming late, more again once a few seconds show the next fits. Off by "
                                  "itself in the game's own modes beyond fights and training. Online it is each player's own: the other "
                                  "player's moves in the frames ahead are guessed, and put right as they come.",
                                  0, port::kRunAheadChoices, port::kRunAheadIds, port::kRunAheadNumbered});
    // (early_frame: frontend_sdl.cpp, the wait for the next frame)
    TheGame().features.push_back({"early_frame", kInputLatencyPage, "Early frame (experimental)",
                                  "A press or a release starts the game's next frame at once, instead of waiting for the "
                                  "board's next one: up to a frame (8 ms on average) taken off the input lag, beside what "
                                  "run-ahead takes. The frames after it keep the board's pace, so the game's speed is the "
                                  "same; the picture before the press is shown for less than a frame. What is pressed together, "
                                  "buttons and directions, is read together, as on the board. Online too, each "
                                  "player's own, where the input delay is 0. With VSync off only (with it "
                                  "on, the frame still waits for the screen).",
                                  0});
    // (keep_scores: the ranking the board forgets at power off, kept in the saves folder: runtime/score_table.h, Port::ScoresOn.
    // Not the board's, but nothing of the play changes: on in Enhanced, off in Pure)
#ifdef GAME_SCORE_TABLE
    TheGame().features.push_back({"keep_scores", "Game", "Keep the ranking",
                                  "The high score table is kept from one play to the next, as a home version keeps it: the "
                                  "board makes it anew at every power on. A score made with a cheat on (the hit boxes aside) or "
                                  "in a mode of the menu's is not kept; nor are online matches'. Off: the board's own, as it "
                                  "starts. In the saves folder, scores.bin.",
                                  kFeatureEnhanced});
#endif
    // (rewind, practice_point: Port::RewindTick, PracticeSet; docs/PRACTICE.md)
    TheGame().features.push_back({"rewind", "Game", "Rewind",
                                  "Hold R (a gamepad's left trigger) and the game runs backwards, three times as fast as play, "
                                  "through its last half a minute or so, unheard; let go and play on from there. Kept as a "
                                  "state every few frames, a few dozen megabytes of memory. With it on, the left trigger "
                                  "rewinds in place of a tag game's Tag. Not online.",
                                  0});
    TheGame().features.push_back({"practice_point", "Game", "Practice point",
                                  "] (a gamepad's left shoulder held half a second) keeps the game as it is that instant; "
                                  "Backspace (the shoulder tapped) puts it back, at once and as often as you like; Backslash "
                                  "(the shoulder with the left trigger held) shows your last attempt from it again, the "
                                  "controls as you pressed them, until you press a button. Until a point is set, those keys "
                                  "do what they do without it (a training mode's Start over and Replay). Not online.",
                                  0});
    // (slowdown: machine.h, SetBoardTiming; docs/TIMING.md. Not for a game whose sources decide it: Game::boardTiming,
    // a shooting game's own Slowdown row)
    if (!TheGame().boardTiming) {
        TheGame().features.push_back({"slowdown", "Game", "Slowdown",
                                      "Arcade perfect: the board's speed, slowing down exactly where the board does. "
                                      "None: the processor runs faster than the board's, so the game seldom slows.",
                                      0, {"Arcade perfect", "None"}});
    }
    // (button_setup: frontend_sdl.cpp, recomp-common's button_panel.h)
    TheGame().commands.push_back({"button_setup", "Game", "Set up buttons",
                                  "A picture of an arcade stick's panel: press the button on your own stick or pad you want for "
                                  "each one as it lights up, so the buttons are set by where they are, whatever they are called "
                                  "or labelled. Then try them; Start keeps them. Kept as the launcher's Controllers page keeps them.",
                                  nullptr});
    TheGame().features.push_back({"keyboard_only", "Game", "Keyboard only",
                                  "For JoyToKey and other keyboard mappers. Ignore native gamepad buttons, sticks and shortcuts, "
                                  "including the chat button. Your keyboard bindings still work."});
    // (socd: port/socd.h, in the window's reading of the controls, so online the other side gets them cleaned)
    TheGame().features.push_back({"socd", "Game", "SOCD cleaner",
                                  "What holding opposite directions does. Last pressed: the newer one counts. Neutral: they cancel. "
                                  "Hit box: up beats down, left and right cancel. 4-way: no diagonals, the last pressed wins. Off: "
                                  "the game gets both, which some do strange things with.",
                                  0, {"Last pressed", "Neutral (U+D=N, L+R=N)", "Hit box (U+D=U, L+R=N)", "4-way, no diagonals", "Off"}});
    // (rapid_fire: Port::RapidFire)
    TheGame().features.push_back({"rapid_fire", "Game", "Rapid fire",
                                  "A button held down is pressed again and again (fifteen times a second), for the first button or "
                                  "for all of them. The first press is seen at once, as without it.",
                                  0, {"Off", "First button", "Every button"}});
    // (display_*: how the picture is fitted to the window, present.h; the first of each is how it always was)
    TheGame().features.push_back({"display_scaling", "Display", "Look",
                                  "Sharp: each pixel a crisp block, the original picture. "
                                  "Whole pixels: every pixel the same whole number of the screen's pixels tall (a border round "
                                  "it). Smooth: softened all over.",
                                  0, {"Sharp", "Whole pixels", "Smooth"}});
    TheGame().features.push_back({"display_shape", "Display", "Picture shape",
                                  "4:3: as the arcade's monitor showed it. Square pixels: each pixel as wide as it is tall, "
                                  "a little wider than 4:3. Fill: the whole window or screen, stretched to it.",
                                  0, {"4:3", "Square pixels", "Fill"}});
    // (display_turn: a vertical game only, Turned)
    if (TheGame().vertical) {
        TheGame().features.push_back({"display_turn", "Display", "Picture turned",
                                      "The game was made for a monitor stood on end. Upright: its picture stood up in the window, as "
                                      "the cabinet showed it. On its side: as the board draws it, for a screen turned on its side.",
                                      0, {"Upright", "On its side"}});
    }
    // (the page of what fills the window beside the picture: kBesidePage)
#ifdef __ANDROID__
    TheGame().pages.push_back({kBesidePage, "Display", "What fills the screen beside the picture: bezels."});
#else
    TheGame().pages.push_back({kBesidePage, "Display", "What fills the window beside the picture: bezels, the game's own pictures or its cover, or a blur of the game."});
#endif
    // (display_bezel: bezel.h, issue #519; the window opens 16:9 with one)
    TheGame().features.push_back({"display_bezel", kBesidePage, "Bezels",
                                  "What fills the window or screen beside a picture narrower than it (4:3 on a widescreen or "
                                  "ultrawide screen). With bezels the window opens 16:9 and the picture keeps its shape in the "
                                  "middle. Black or White, a pattern (Dusk, Carbon, Neon grid, Brushed metal), or Your own: the "
                                  "first .png or .bmp in the bezels folder beside the game's settings, as large as covers the "
                                  "screen, its middle in the middle (a 16:9 picture with a 4:3 hole suits a 16:9 screen).",
                                  0, std::vector<const char *>(std::begin(kBezelChoices), std::end(kBezelChoices)),
                                  std::vector<const char *>(std::begin(kBezelIds), std::end(kBezelIds))});
    // (side_art*: side_art.h, the game's own pictures beside the picture, made from the player's ROM set by this program
    // run again, by the launcher; not on Android, where it cannot be. Blurred game, backdrop.h, needs no pictures and is in
    // every game, as its cover is. Kept by name (Feature::ids), so that a game's choice stays what it was when
    // pictures are added to it; SideArtNow reads it)
#ifndef __ANDROID__
    {
        static const SideArtPlan plan = ReadSideArtPlan(Port::SideArtLines());
        static const std::vector<std::string> names = SideArtNames(plan), nameIds = SideArtIds(plan);
        // (the first: the first two pictures game.cfg makes that are not a fighter's portrait, in every game its title
        // and a picture of its opening or attract mode; the last: its covers, recomp-common/game_covers.h)
        static const bool art = !plan.moments.empty();
        static const bool fighters = TheGame().fighterName && std::string(Port::SideArtLines()).find(kSideArtFighter) != std::string::npos;
        static std::vector<const char *> pictures, ids;
        if (pictures.empty()) {
            if (art) {
                pictures.push_back("Title and opening");
                ids.push_back("game");
            }
            if (fighters) {
                pictures.push_back("Follow the fighters");
                ids.push_back("follow");
            }
            for (size_t i = 0; i < names.size(); i++) {
                pictures.push_back(names[i].c_str());
                ids.push_back(nameIds[i].c_str());
            }
            pictures.insert(pictures.end(), {"Cover", "Two covers"});
            ids.insert(ids.end(), {"cover", "covers"});
        }
        TheGame().features.push_back({"side_art", kBesidePage, "Side art",
                                      art ? "What fills the room a 4:3 picture leaves in a wide window (with widescreen on, only what is "
                                            "left beside its wider picture): the game's own pictures (its title, the art of its opening and "
                                            "its fighters' portraits), its cover, or a blur of the game itself. On: one each side. Split: one "
                                            "picture across both sides, its left half on the left and its right half on the right. The game's "
                                            "pictures are made from your ROM set on the launcher (Tools > Make side art), never while a game "
                                            "plays, and kept in the game's saves folder (side-art/); your own left.png, right.png or split.png "
                                            "there is shown instead. Covers are the launcher's (Tools > Covers). Over the bezel, where there is "
                                            "one. Blurred game: no pictures needed: each side shows the game's own picture as it plays, "
                                            "enlarged to cover the side, blurred and dimmed, in place of the bezels. With it on the window opens 16:9."
                                          : "What fills the room a 4:3 picture leaves in a wide window (with widescreen on, only what is left "
                                            "beside its wider picture): the game's cover, or a blur of the game itself. On: one each side. "
                                            "Split: one cover across both sides, its left half on the left and its right half on the right. "
                                            "Covers are the launcher's (Tools > Covers); your own left.png, right.png or split.png in side-art/ "
                                            "in the game's saves folder is shown instead. Over the bezel, where there is one. Blurred game: each "
                                            "side shows the game's own picture as it plays, enlarged to cover the side, blurred and dimmed, in "
                                            "place of the bezels. With it on the window opens 16:9.",
                                      0, {"Off", "On", "Split", "Blurred game"}, {"off", "on", "split", "blur"}, {"off", "on", "split"}});
        SideArtBlurFeature();
        TheGame().features.push_back({"side_art_size", kBesidePage, "Side art size",
                                      "Fit: each picture whole, as large as fits, over a blurred copy of itself. Fill: made as large as "
                                      "fills the side, cut where it is larger.",
                                      0, {"Fit", "Fill"}});
        static const std::string about =
            std::string(art ? "Which pictures: Title and opening (the game's title on the left and a picture from its opening on the "
                              "right; Split: the title); " : "Which pictures: ") +
            (fighters ? "Follow the fighters: in a match, each player's fighter's portrait on their side (from character select), the "
                        "game's own between matches; " : "") +
            (art ? "one of them for both sides; " : "") +
            "Cover: the cover the launcher shows for the game, on both sides; or Two covers: its next cover on the right, where it has "
            "more than one.";
        TheGame().features.push_back({"side_art_picture", kBesidePage, "Side art picture", about.c_str(), 0, pictures, ids});
    }
#endif
    // (display_shader: Port::ShaderPreset, shading.h; the presets are in shaders/ beside the program, kShaderPresets.
    // librashader is in each release, tools/librashader.sh; on Android the presets are unpacked by GameActivity.java)
    // (a build from source without tools/librashader.sh's library beside it says so here: make collection puts it there)
    static const std::string shaderDescription =
        std::string("The picture drawn through one of RetroArch's shaders. CRT Geom: a curved arcade monitor. CRT "
                                  "Lottes and CRT Guest: flat monitors, sharp and bright. CRT Royale: the closest to a real "
                                  "monitor's glass and the slowest. CRT Light: lines and a faint mask, for a slow computer. "
                                  "Scanlines: the lines alone, light, strong, as an OSSC draws them, or dark (a black line "
                                  "between each two, best with Whole pixels). xBRZ and ScaleFX: the pixels' edges made smooth "
                                  "lines and curves. Your own: the first .slangp preset in the shaders folder beside the "
                                  "game's settings. The launcher chooses which of these the menu goes through. The picture's "
                                  "shape and size stay as set; the shader draws its pixels in place of Scaling.") +
        (Shading::Beside() ? "" : " Not in this build: there is no librashader beside the game, so no shader draws "
                                  "(tools/librashader.sh makes it; docs/BUILDING.md).");
    TheGame().features.push_back({"display_shader", "Display", "Shader", shaderDescription.c_str(),
                                  kFeatureMenuChoices,
                                  {"Off", "CRT Geom", "CRT Lottes", "CRT Royale", "CRT Guest", "CRT Light", "Scanlines: light",
                                   "Scanlines: strong", "Scanlines: OSSC", "Scanlines: dark", "xBRZ", "ScaleFX", "Your own"}});
    // (zoom: the camera, port/zoom.h, from the menu as well as the zoom's buttons; for this run only, as they are.
    // zoom_shortcuts: whether the gamepad/keyboard zoom chords work; kept in settings.ini, off in Pure)
    if (Zoom::Possible()) {
        TheGame().features.push_back({"zoom", "Display", "Zoom",
                                      "The picture shown larger about a fighter, following it: player 1's or player 2's (1.5x; the "
                                      "zoom's buttons change the size), or both fighters', as close as keeps them both in the "
                                      "picture. Or by distance: a little closer as the fighters come together, out to all of the "
                                      "picture as they part, with the health bars and clock left as they are. Also the left "
                                      "stick's click held with a shoulder (with the right stick's: both), Left Shift with Q, E or "
                                      "W, or a touch screen's Zoom button (both).",
                                      kFeatureSession, {"Off", "Player 1", "Player 2", "Both fighters", "By distance"}});
        TheGame().features.push_back({"zoom_shortcuts", "Display", "Zoom shortcuts",
                                      "Hold the left stick's click with a shoulder (or the right stick's click) on a gamepad, "
                                      "or Left Shift with Q, E or W on the keyboard, to zoom the camera, and move it with the "
                                      "d-pad, stick or arrows. Off: those shortcuts do nothing, and the shoulders, d-pad and "
                                      "stick always go to the game while the left stick's click is held (the Zoom row above "
                                      "still works).",
                                      kFeatureEnhanced});
    }
    TheGame().features.push_back({"overlay_opacity", "Display", "Overlay opacity",
                                  "How solid the port's overlays are: online names and stats, training readouts, the "
                                  "modes' counters. The game's own graphics are unchanged.",
                                  0, {"Soft", "Faint", "High contrast"}});
    TheGame().features.push_back({"input_lag", "Display", "Input lag readout",
                                  "At the bottom of the picture: how many frames the game itself takes to show a press (found in a "
                                  "fight, by running the next frames with and without one), online the match's input delay, what "
                                  "run-ahead takes off, the port's own time from the press to the screen's refresh that shows that "
                                  "frame (with VSync on, full screen on Windows; else to handing the frame to the screen), and the "
                                  "sum. Your screen's own delay comes on top of it."});
    TheGame().features.push_back({"fps_counter", "Display", "FPS counter",
                                  "The frames shown each second, in the top right corner: 60 at the board's full speed (its "
                                  "screen's 59.6). Fewer means this machine is not keeping up (run-ahead's frames, a heavy shader, "
                                  "a slow processor). The game's own slowdown is not counted here (the board's screen goes on at "
                                  "its rate); slow motion and fast forward are said at the bottom."});
    // (speedrun_timer: Port::TimerStartStop, run_timer.h; its own page under Display, off until chosen there)
    TheGame().pages.push_back({"Speedrun timer", "Display", "A stopwatch on the picture, for timing a run."});
    TheGame().features.push_back({"speedrun_timer", "Speedrun timer", "Timer",
                                  "A stopwatch at the top right of the picture, for timing a run: F4 (or Start timer below) "
                                  "starts and stops it, Shift+F4 (Reset timer) sets it back to 0:00.00. Real time: the clock on "
                                  "the wall, which goes on while the game is stopped, slowed or in this menu. Game time: the "
                                  "frames the game has run, at the board's 59.6 a second, so the same play gives the same time on "
                                  "any machine. It is in screenshots and recorded videos too, and changes nothing of the game.",
                                  0, {"Off", "Real time", "Game time"}});
    TheGame().commands.push_back({"timer_start", "Speedrun timer", "Start timer",
                                  "Starts the speedrun timer from the time it shows (in real time, if Speedrun timer was off); "
                                  "this row again (Stop timer) stops it with its time kept. Also F4.",
                                  nullptr});
    TheGame().commands.push_back({"timer_reset", "Speedrun timer", "Reset timer",
                                  "Stops the speedrun timer and sets it back to 0:00.00. Also Shift+F4.", nullptr});
    // (online play's readout, each player's own: Port::Shown)
    TheGame().features.push_back({"online_ping", "Online", "Ping",
                                  "The host sees its highest estimated ping to a guest. A guest sees the estimate to the farthest player through the host.",
                                  kFeatureEnhanced});
    TheGame().features.push_back({"online_stats", "Online", "Network stats",
                                  "Online, small text at the top right: ping and jitter, each player's input delay, "
                                  "run-ahead and Early frame (and One frame less, in the games that have it), and the last second's rollbacks.",
                                  kFeatureEnhanced});
    TheGame().features.push_back({"online_link_rtt", "Online", "Show direct link RTT",
                                  "Show the measured round-trip time to each directly connected machine, labelled by player number. Guests see their link to the host.",
                                  0});
    // (the scene export: Port::SaveScene, SceneClip; scene.h)
    TheGame().pages.push_back({"Scene export", "Game",
                               "The picture taken apart: each of the board's layers by itself, as pictures with nothing where a "
                               "layer has nothing, for one frame or a few seconds."});
    TheGame().commands.push_back({"scene_save", "Scene export", "Save scene",
                                  "Saves the picture as it is now, and each of the board's layers by itself (its three scroll "
                                  "screens and its objects, which hold the fighters, the panel and parts of stages) with nothing "
                                  "where the layer has nothing, in a folder of its own in exports/scenes beside your saves, with a "
                                  "scene.json of the layers' order, back to front. A fight on another game's stage has that "
                                  "stage's layers too. Also Shift+F12.",
                                  nullptr});
    TheGame().commands.push_back({"scene_clip", "Scene export", "Record clip",
                                  "Saves the same for each frame from now, for as long as Clip length says, each layer's frames in "
                                  "a folder of their own (this row again, or Ctrl+F12, stops sooner). The game goes on as it does.",
                                  nullptr});
    TheGame().features.push_back({"scene_clip_length", "Scene export", "Clip length", "How long Record clip records for.", 0,
                                  {"3 seconds", "5 seconds", "10 seconds"}});
    TheGame().commands.push_back({"scene_show_folder", "Scene export", "Show scenes folder",
                                  "Opens exports/scenes beside your saves, where Save scene and Record clip write, in your file "
                                  "manager.",
                                  nullptr});
    // (SVG beside the PNGs: issue #368, model/image_files.h's WriteSvg)
    TheGame().features.push_back({"export_svg", "Game", "SVG pictures too",
                                  "Screenshots, saved scenes and stage and model saves also write an SVG beside each "
                                  "PNG, which scales to any size. Not for clips.",
                                  0});
    // (the video recording: Port::RecordVideo, video_record.h)
    TheGame().pages.push_back({"Video", "Game", "What you play and hear, recorded as an MP4 video that plays anywhere."});
    TheGame().commands.push_back({"video_record", "Video", "Record video",
                                  "Records the game as you play it, with its sound (the custom soundtrack's too), as an MP4 "
                                  "video in videos beside your saves, until this row again (Stop recording) or Alt+F12. "
                                  "The picture is as screenshots take it, readouts and all, without the lines at the bottom; "
                                  "the video's time is the game's: stopped or in this menu nothing is recorded, and slowed "
                                  "or sped up it plays at the game's own speed.",
                                  nullptr});
    TheGame().features.push_back({"video_size", "Video", "Video size",
                                  "How large Record video makes the picture: so many times the board's lines, each of its "
                                  "pixels a sharp block, in the shape the Display page shows it in.",
                                  0,
                                  {"3 times (672 lines)", "2 times (448 lines)", "4 times (896 lines)", "1080 lines"}});
    TheGame().commands.push_back({"video_replay_save", "Video", "Save replay",
                                  "Saves what was just played, as long as Replay length says, as a video in videos (as Record "
                                  "video's, its sound too): kept all the while, so it needs no recording started. Made beside "
                                  "the game in a few seconds, which goes on meanwhile. Also Alt+Shift+F12.",
                                  nullptr});
    TheGame().features.push_back({"video_replay", "Video", "Replay length",
                                  "How much of the last play Save replay saves. A minute takes a few dozen MB of "
                                  "memory. Not online.",
                                  0,
                                  {"30 seconds", "60 seconds", "10 seconds", "Off"}});
    TheGame().commands.push_back({"video_show_folder", "Video", "Show videos folder",
                                  "Opens videos beside your saves, where Record video writes, in your file manager.", nullptr});
    TheGame().commands.push_back({"online_host", "Online", "Host a match",
                                  arcaderecomp::FromLauncher() ?
                                  "Play on while you wait for a friend. The match's code is copied, ready to send, and stands at "
                                  "the bottom of the screen. You see who wants to join; once you let them in, the game "
                                  "starts over for the match. This row again stops hosting." :
                                  "Others can join you online while you play on as you like (modes, the menu, save states): "
                                  "the match's code is at the bottom of the screen to give them, and with your name from the "
                                  "launcher's Online page it's in the lobby too. When someone joins, the game starts over "
                                  "for the match. Choose Unlisted match to share the code privately. This row again stops hosting.",
                                  nullptr});
    // (names: shown unless hidden, whatever the preset, so a switch that hides them)
    TheGame().features.push_back({"online_chat_letters", "Online", "Chat text",
                                  "The size of the chat's letters on the picture. Small fits about half as much again on a line; "
                                  "a line too long for the picture goes on to the next either way.",
                                  0, {"Small", "Normal"}});
    // (each player's own, and the host's for the match: Netplay::SpectatorChat)
    TheGame().features.push_back({"online_chat_private", "Online", "Hide chat from spectators",
                                  "In matches you host, spectators don't get the chat: only the players see it.", 0});
    TheGame().features.push_back({"online_mute_spectators", "Online", "Mute spectators",
                                  "Spectators' chat isn't shown on your screen. In matches you host, nobody gets it.", 0});
    TheGame().features.push_back({"online_hide_names", "Online", "Hide names",
                                  "Hides the player names and win streaks along the top of the picture online.",
                                  0});
    TheGame().features.push_back({"online_delay", "Online", "Input delay",
                                  "Online, shows each player's input delay at the bottom of the picture.",
                                  0});
    TheGame().features.push_back({"online_hide_streak", "Online", "Hide online win streak",
                                  "Hide the win streak under the player names on this screen.", 0});
    TheGame().features.push_back({"online_wait_input", "Online", "Input during network waits",
                                  "While the connection catches up. Retain short taps: quick presses still count, in "
                                  "order. Current state: only what you hold counts.",
                                  0, {"Retain short taps", "Current state"}});
    TheGame().features.push_back({"online_host_delay", "Online", "Your input delay",
                                  "Frames your controls wait in every match you host or join. Fewer feel quicker, but "
                                  "on a slow connection more of your moves get corrected.",
                                  0, {"Use launcher setting", "0 frames", "1 frame", "2 frames", "3 frames", "4 frames",
                                      "5 frames", "6 frames", "7 frames", "8 frames"}});
    if (!arcaderecomp::FromLauncher()) { // (ArcadeRecomp: there, public rooms are the Online page's; from the menu, only with the code)
        TheGame().features.push_back({"online_unlisted", "Online", "Unlisted match",
                                      "Keeps matches you host out of the public lobby. Anyone you give the code to can "
                                      "still join.", 0});
    }
    // How many physical controllers at this machine will play in the match.
    if (TheGame().matchPlayers ||
        std::any_of(TheGame().features.begin(), TheGame().features.end(), [](const Feature &f) { return !strcmp(f.name, tag::kFeature); })) {
        TheGame().features.push_back({"online_people", "Online", "People at this machine",
                                      "1: your own controller. 2: two people sharing this machine in a match of three or "
                                      "four (the host sets its size: Tag team, or a game's own Online players).",
                                      0, {"1", "2"}});
    }
    // (display_drawn: the CPU's picture, --video native, unless the GPU's is chosen, --video gpu; docs/NATIVE_VIDEO.md; read
    // as the game starts. It was display_picture, the GPU by default, and before that display_gpu, off, while the GPU's
    // was a test: a new name, so that settings files that kept display_picture's default all start on the CPU.)
    TheGame().features.push_back({"display_drawn", "Display", "Picture drawn by",
                                  "Which chip draws the picture; it looks the same pixel for pixel. The GPU leaves "
                                  "shader presets and two-picture modes to the CPU. Takes effect when the game starts.",
                                  0, {"The CPU", "The GPU"}});
    // (display_vsync: Presenter::SetVsync, issue #185)
    TheGame().features.push_back({"display_vsync", "Display", "VSync",
                                  "Shows each frame on the screen's refresh, so the picture never tears. Off: each "
                                  "frame shown as soon as it's ready.",
                                  0});
#ifndef __ANDROID__
    // (display_borderless: frontend_sdl.cpp, GoFullScreen; recomp-common's borderless.h)
    static const std::string borderlessText = recomp::sdl::BorderlessDescription("F11 and Alt+Enter", true);
    TheGame().features.push_back({recomp::sdl::kBorderlessFeature, "Display", recomp::sdl::kBorderlessName, borderlessText.c_str(), 0,
                                  {recomp::sdl::kBorderlessChoices[0], recomp::sdl::kBorderlessChoices[1]}});
#endif
    TheGame().features.push_back({"window_size", "Display", "Window size",
                                  "How large the window opens, in times the board's 224 lines (it can be made any size by "
                                  "dragging its edges; full screen is on the launcher's first page and F11).",
                                  0, {"3x", "2x", "4x", "5x", "6x"}});
    // (crt_output, crt_display: an arcade monitor or a TV of 15 kHz (frontend_sdl.cpp, recomp-common's arcade_screen.h),
    // set on the launcher (kFeatureLauncherOnly), so a mode the monitor may not take is never chosen in the menu while
    // playing. Everything else follows from them: full screen on that screen, a super resolution at the board's exact
    // rate made by Switchres on Windows (no modes to install; else one the system lists, else the desktop's own), the
    // frames synced to the screen, the menu compact)
    // (crt_picture: frontend_sdl.cpp, recomp-common's crt_picture.h; only where Switchres made the mode)
    TheGame().commands.push_back({"crt_picture", "Arcade monitor", "CRT picture",
                                  "The picture's size and place on the CRT, set on the CRT itself: a test grid in place of the "
                                  "game, the d-pad or the arrows moving it, the shoulders or Q and E making it narrower or wider "
                                  "(the mode's own timings, never scaled). Kept for every game on this computer. Only with the "
                                  "CRT output on, on Windows.",
                                  nullptr});
    static const std::string crtOutput = recomp::sdl::CrtOutputDescription({Video::kWidth, Video::kHeight, Machine::kFramesPerSecond});
    TheGame().features.push_back({"crt_output", "Arcade monitor", "CRT output", crtOutput.c_str(),
                                  kFeatureLauncherOnly, {std::begin(recomp::sdl::kCrtOutputNames), std::end(recomp::sdl::kCrtOutputNames)}});
    TheGame().features.push_back({"crt_display", "Arcade monitor", "CRT screen", recomp::sdl::kCrtScreenDescription, kFeatureLauncherOnly,
                                  {std::begin(recomp::sdl::kCrtScreenNames), std::end(recomp::sdl::kCrtScreenNames)}});
    // (sound_filter: port/sound_filter.h, in the frontend; only what is heard, so it is each player's own online)
    TheGame().features.push_back({"sound_filter", "Sound", "Sound filter",
                                  "Softens the board's sound: the sound chip's samples are played without smoothing, which "
                                  "leaves a hiss and grit in the treble that headphones and good speakers bring out (the "
                                  "board's own amplifier took some of it away). Soft takes off the harshest of it; Softer, "
                                  "more, for a warmer sound. Off: the sound as the chip makes it.",
                                  0, {"Off", "Soft", "Softer"}});
    // (custom_soundtrack: soundtrack.h; for a game whose sources say where its sound program's songs are)
    if (TheGame().songCount) {
        TheGame().features.push_back({"custom_soundtrack", "Sound", "Custom soundtrack",
                                      "Plays your own music files in place of the board's music; the sound effects and voices are "
                                      "the board's. Files named for the game's songs (songs.txt in the folder lists them) replace "
                                      "those songs; a folder of any other music plays as a playlist, one file after another. The "
                                      "folder is chosen on the launcher's game page. Shuffled: the playlist in a random order.",
                                      kFeatureEnhanced, {"Off", "On", "On, shuffled"}});
    }
}

// (ArcadeRecomp: AG Settings > Display say how games look, AG_CPS_LINES=1: clean lines; a game's own choice goes before)
static bool LinesEverywhere() {
    static const char *const said = getenv("AG_CPS_LINES");
    return said && *said == '1';
}
Scaling DisplayScaling() {
    switch (FeatureValue("display_scaling")) {
    case 1: return Scaling::WholePixels;
    case 2: return Scaling::Smooth;
    case 3: return Scaling::Lines;
    case 4: return Scaling::Sharp;
    default: return LinesEverywhere() ? Scaling::Lines : Scaling::Sharp;
    }
}
Bezel DisplayBezel() {
    return static_cast<Bezel>(std::clamp(FeatureValue("display_bezel"), 0, static_cast<int>(std::size(kBezelChoices)) - 1));
}
SideArtMode SideArtNow() {
    const int choice = FeatureValue("side_art");
    return static_cast<SideArtMode>(std::clamp(choice, 0, 3));
}
Shape DisplayShape() {
    return static_cast<Shape>(std::clamp(FeatureValue("display_shape"), 0, 2));
}
bool Turned() {
    // (not on an arcade monitor: the picture as the board sends it, the monitor turned as a cabinet's is)
    return TheGame().vertical && FeatureValue("display_turn") == 0 && ArcadeResolution() == ArcadeMode::Off;
}
int CrtOutput() {
    return std::clamp(FeatureValue("crt_output"), 0, 2);
}
ArcadeMode ArcadeResolution() {
    return CrtOutput() ? ArcadeMode::Super : ArcadeMode::Off; // (recomp::sdl::CrtMode, in the port's own enum)
}
bool BorderlessFullScreen() {
    return FeatureValue("display_borderless") == 1 && ArcadeResolution() == ArcadeMode::Off; // (an arcade resolution takes the screen over)
}
int DisplayScreen() {
    return recomp::sdl::CrtScreen(FeatureValue("crt_display"), CrtOutput());
}
bool SwitchresChosen() {
    return recomp::sdl::SwitchresBuilt() && CrtOutput() != 0;
}
int ArcadeMonitor() {
    return recomp::sdl::CrtMonitorPreset(CrtOutput());
}
bool ArcadeSyncChosen() {
    return true; // (synced to the screen in an arcade mode: at the board's rate where Switchres made it)
}
bool CompactMenuChosen() {
    static const bool test = getenv("AG_TEST_COMPACT") != nullptr; // (tests: as on an arcade monitor)
    return test; // (compact on the CRT itself, by itself)
}
void TurnPicture(const uint32_t *pixels, int across, std::vector<uint32_t> &out) {
    // (a quarter to the left: the picture's right edge becomes its top)
    const int rows = Video::kHeight;
    out.resize(static_cast<size_t>(across) * rows);
    for (int y = 0; y < rows; y++) {
        const uint32_t *from = pixels + static_cast<size_t>(y) * across;
        for (int x = 0; x < across; x++) {
            out[static_cast<size_t>(across - 1 - x) * rows + y] = from[x];
        }
    }
}
int WindowSize() {
    static const int kTimes[] = {3, 2, 4, 5, 6};
    return kTimes[std::clamp(FeatureValue("window_size"), 0, 4)];
}

#ifdef GAME_REGION_AT
namespace {
    // Where the region is in the code, not the header (game.cfg's region_at: an instruction `move.w #region,d16(a5)`, or
    // `move.b`):
    // the translated code has the game's own set's region in it, so once the instruction is past, its variable is
    // given the one the program as it is now has there (another region's set, or online the host's: Netplay)
    uint32_t g_regionAt = 0;
    bool AfterRegion(M68K &c) {
        const uint8_t *op = ProgramOpcodes(g_regionAt);
        const int16_t variable = static_cast<int16_t>((op[4] << 8) | op[5]);
        const uint32_t at = (c.a[5] + variable) & 0xFFFFFF;
        if (op[0] == 0x1B) {
            SetRam8(at, op[3]);
        } else {
            SetRam16(at, static_cast<uint16_t>((op[2] << 8) | op[3]));
        }
        return false;
    }
    void RegisterRegion(uint32_t at) {
        const uint8_t *op = ProgramOpcodes(at);
        if ((op[0] != 0x3B && op[0] != 0x1B) || op[1] != 0x7C) {
            fprintf(stderr, "region_at %06X: not move.w or move.b #region,d16(a5)\n", at);
            return;
        }
        g_regionAt = at;
        AddHook(at + 6, "Region", AfterRegion);
    }
} // namespace
#endif

namespace {
    std::string g_playedId = GAME_ID, g_playedName = GAME_NAME;
}
const std::string &PlayedId() {
    return g_playedId;
}
const std::string &PlayedName() {
    return g_playedName;
}

bool Port::Init(std::string &error) {
#ifndef GAME_BOARD
#define GAME_BOARD ""
#endif
#ifndef GAME_CPS_B
#define GAME_CPS_B ""
#endif
#ifndef GAME_KEY
#define GAME_KEY ""
#endif
#ifndef GAME_OTHER_SET
#define GAME_OTHER_SET ""
#endif
#ifndef GAME_GFX_MAP
#define GAME_GFX_MAP ""
#endif
    RomList list = ParseRomList(GAME_PROGRAM, GAME_GRAPHICS, GAME_SOUND_PROGRAM, GAME_SAMPLES, GAME_KEY, GAME_ROM_SET, GAME_ROM_PARENT,
                                GAME_BOARD, GAME_CPS_B, GAME_OTHER_SET);
    if (!ParseGfxMap(GAME_GFX_MAP, list.board)) {
        error = "game.cfg's gfx_map cannot be read";
        return false;
    }
#ifdef GAME_CPU_CLOCK
    char* clockEnd = nullptr;
    list.board.cpuClock = static_cast<int>(strtol(GAME_CPU_CLOCK, &clockEnd, 10));
    if (!*GAME_CPU_CLOCK || *clockEnd || (list.board.cpuClock != 10 && list.board.cpuClock != 12)) {
        error = "game.cfg's cpu_clock is 10 or 12 (MHz)";
        return false;
    }
#endif
    if (opt.cpuClock) { // (--cpu-clock: another board's 68000, for comparing with a model of the board that has it)
        list.board.cpuClock = opt.cpuClock;
    }
#ifdef GAME_DIP
    {
        unsigned a, b, c;
        if (sscanf(GAME_DIP, "%x %x %x", &a, &b, &c) != 3 || a > 0xFF || b > 0xFF || c > 0xFF) {
            error = "game.cfg's dip is three hex bytes (banks A, B and C)";
            return false;
        }
        list.board.dip[0] = static_cast<uint8_t>(a);
        list.board.dip[1] = static_cast<uint8_t>(b);
        list.board.dip[2] = static_cast<uint8_t>(c);
    }
#endif
    if (opt.patchedSet == "none") {
        std::erase_if(list.others, [](const RomList::Other &other) { return other.patched; });
    } else {
        list.only = opt.patchedSet;
    }
    if (!LoadRomSet(opt.romPath, list, roms, error, opt.romSet)) {
        return false;
    }
    AdjustGraphics(roms.graphics); // (the game sources' own tiles, if they have some: runtime/game.h)
    if (roms.patched) {
        SetPatchedSet(roms.set);
        g_playedId = roms.set;
        g_playedName = roms.name;
#ifdef GAME_PATCHED_NAMES
        static const char *const kNames[][2] = GAME_PATCHED_NAMES;
        for (const auto &one : kNames) {
            if (roms.set == one[0]) {
                g_playedName = one[1];
            }
        }
#endif
    }
    if (!roms.name.empty()) {
        fprintf(stderr, "%s: the set %s (%s)\n", GAME_NAME, roms.set.c_str(), roms.name.c_str());
    }
#ifdef GAME_EXTRA_SET
    // Another set the game reads (another game made from the same program, say): from --rom2, or beside --rom
    {
        const RomList extra = ParseRomList(GAME_EXTRA_PROGRAM, GAME_EXTRA_GRAPHICS, GAME_EXTRA_SOUND_PROGRAM, GAME_EXTRA_SAMPLES,
                                           GAME_EXTRA_KEY, GAME_EXTRA_SET, GAME_EXTRA_SET);
        std::string path = opt.extraRomPath;
        if (path.empty()) {
            std::string folder = opt.romPath;
            while (!folder.empty() && LastSlash(folder) == folder.size() - 1) {
                folder.pop_back();
            }
            const size_t slash = LastSlash(folder);
            folder = slash == std::string::npos ? "." : folder.substr(0, slash);
            path = folder + "/" + GAME_EXTRA_SET;
        }
        std::string extraError;
        if (!LoadRomSet(path, extra, extraRoms, extraError) && !LoadFromArchive(path, extra, extraRoms, extraError)) {
            error = std::string("the ROM set ") + GAME_EXTRA_SET + " is needed too: " + extraError;
            return false;
        }
    }
#endif
#ifdef GAME_GUEST_TABLE
    // Boards of other games run beside this one (runtime/guest.h): each from --guest ID=PATH, or beside --rom (by the
    // game's id, or its set's name). None is needed: without one, the game's sources leave out what they would show of it.
    {
        std::string folder = opt.romPath;
        while (!folder.empty() && LastSlash(folder) == folder.size() - 1) {
            folder.pop_back();
        }
        const size_t slash = LastSlash(folder);
        folder = slash == std::string::npos ? "." : folder.substr(0, slash);
        static const GuestGame kGuests[] = GAME_GUEST_TABLE;
        for (const GuestGame &guest : kGuests) {
            const auto given = opt.guestRomPaths.find(guest.id);
            std::string guestError;
            const bool loaded = given != opt.guestRomPaths.end()
                                    ? LoadGuest(guest, given->second, guestError)
                                    : LoadGuest(guest, folder + "/" + guest.id, guestError) || LoadGuest(guest, folder + "/" + guest.set, guestError);
            if (loaded) {
                fprintf(stderr, "%s: the set %s too (%s)\n", GAME_NAME, guest.set, guest.name);
#ifdef GAME_GUEST_VIDEO
                // (its board's own records: its game's instructions that write the video's registers, watched)
                struct GuestVideo {
                    const char *id, *writes;
                };
                static const GuestVideo kVideo[] = GAME_GUEST_VIDEO;
                for (const GuestVideo &v : kVideo) {
                    Machine *board = cps2recomp::Guest(guest.id);
                    if (board && std::string(v.id) == guest.id) {
                        RegisterGuestVideoLifts(guest.id, v.writes, board->cpu.opcodes, board->cpu.romSize);
                        board->nativeVideo.checkName = std::string("video check, ") + guest.id;
                    }
                }
#endif
            } else {
                fprintf(stderr, "%s: without %s (%s): %s\n", GAME_NAME, guest.set, guest.name, guestError.c_str());
            }
        }
    }
#endif
    machine = std::make_unique<Machine>(roms);
    machine->cpuSpeed = opt.cpuSpeed > 0 ? opt.cpuSpeed : 1;
    if (!opt.ramLog.empty()) {
        machine->ramLog = OpenFile(opt.ramLog, L"wb", "wb");
        if (!machine->ramLog) {
            error = "cannot write " + opt.ramLog;
            return false;
        }
    }
    SetRam(machine->ram.data(), machine->videoRam.data());
    SetProgram(roms.program.data(), static_cast<uint32_t>(roms.program.size()));
    SetProgramOpcodes(roms.opcodes.data());
    if (roms.board.plus) {
        SetPlusBoard(roms.window.data(), static_cast<uint32_t>(roms.window.size()), Machine::kWindow);
    }
#ifdef GAME_EXTRA_SET
    {
        const uint32_t base = static_cast<uint32_t>(strtoul(GAME_EXTRA_BASE, nullptr, 16));
        machine->SetExtraProgram(&extraRoms, base);
        SetExtraProgram(extraRoms.program.data(), extraRoms.opcodes.data(), static_cast<uint32_t>(extraRoms.program.size()), base);
        SetExtraSound(machine->extraSound.get());
    }
#endif
    SetEeprom(&machine->eeprom);
    RegisterGame();
#ifdef GAME_REGION_AT
    RegisterRegion(static_cast<uint32_t>(strtoul(GAME_REGION_AT, nullptr, 16)));
#endif
    machine->cpu.pointerFrom = PointerLoads(machine->cpu.extraLow, machine->cpu.extraHigh);
    machine->cpu.keepHistory = getenv("CPS2RECOMP_PC_HISTORY") != nullptr;
    std::string definitionError;
    if (!ReadDeclaredFeatures(definitionError)) {
        fprintf(stderr, "%s\n", definitionError.c_str());
        error = definitionError;
        return false;
    }
    RegisterPortFeatures();
    LoadFeatures(opt.settingsPath, opt.features);
    // (match replays, for a game that keeps them: match_replay.h; the menu's Replays tab listed afresh as it opens)
    if (TheGame().fighting) {
        menu.replaysTab = true;
        matches.folder = PlayerFolder().empty() ? "" : PlayerFolder() + "replays/";
    }
#ifndef __ANDROID__
    menu.scenesPage = !PlayerFolder().empty();
#endif
    menu.title = PlayedName();
    menu.onOpen = [this] {
        if (menu.replaysTab) {
            MatchMenuRows();
        }
        if (menu.scenesPage) {
            SceneMenuRows();
        }
    };
    // (during an online match, the menu leaves alone what the match decides for both players: Netplay::MatchDecides)
    OnlinePlayFrom([this] { return net != nullptr; });
    menu.matchDecides = [this](size_t feature) {
        return net && !connecting && feature < TheGame().features.size() && Netplay::MatchDecides(TheGame().features[feature]);
    };
    // (a board setting changed in the menu: said on the screen once it closes, as it is taken only when the board starts)
    menu.boardChanged = [this] { boardNote = true; };
    // The 68000 and the Z80 are run the same way; each falls back to its interpreter if the build has no
    // translated code for it
    if (opt.cpu.empty()) {
        opt.cpu = HasNativeCode() || HasZ80Code() ? "native" : "interp";
    }
    if (opt.cpu == "native") {
        machine->cpuMode = M68K::Mode::Native;
        machine->soundMode = Z80::Mode::Native;
    } else if (opt.cpu == "blocks") {
        machine->cpuMode = M68K::Mode::Blocks;
        machine->soundMode = Z80::Mode::Blocks;
    } else if (opt.cpu == "interp") {
        machine->cpuMode = M68K::Mode::Interpreter;
        machine->soundMode = Z80::Mode::Interpreter;
    } else if (opt.cpu == "check") {
        machine->cpuMode = M68K::Mode::Check;
        machine->soundMode = Z80::Mode::Check;
    } else {
        error = "--cpu: native, blocks, interp or check";
        return false;
    }
    // (a patched set's own sound program: the interpreter alone. Not as the translated code is run, block by block: those are
    // the game's own program's blocks, and a loop of this one inside one of them would never end)
    if (roms.patchedSound) {
        machine->soundMode = Z80::Mode::Interpreter;
        opt.sound = "z80";
    }
    // The sound program as ordinary code where there is one for it, unless the Z80's code is what is being
    // looked at
    if (opt.sound.empty()) {
        opt.sound = machine->soundDriver && opt.cpu == "native" && opt.recordEntries.empty() ? "driver" : "z80";
    }
    if (opt.sound == "z80") {
        machine->soundSide = Machine::SoundSide::Z80;
    } else if ((opt.sound == "driver" || opt.sound == "check") && machine->soundDriver) {
        machine->soundSide = opt.sound == "driver" ? Machine::SoundSide::Driver : Machine::SoundSide::Check;
    } else {
        error = machine->soundDriver ? "--sound: driver, z80 or check" : "--sound: this game's sound program is not one there is a driver for";
        return false;
    }
    machine->soundCpu.recording = !opt.recordEntries.empty();
    SetRewrites(opt.checkRewrites, opt.noRewrites);
    // The picture at the game's level (docs/NATIVE_VIDEO.md): the shared rewrites of Capcom's video library
    if (opt.video == "check" || opt.video == "gpu-check") {
        machine->nativeVideo.checking = true;
#ifdef GAME_GUEST_TABLE
        // (the guests' boards' records checked too)
        static const GuestGame kCheckedGuests[] = GAME_GUEST_TABLE;
        for (const GuestGame &guest : kCheckedGuests) {
            if (Machine *board = cps2recomp::Guest(guest.id)) {
                board->nativeVideo.checking = true;
            }
        }
#endif
    }
    // The machine's picture drawn from the game's side's records, a line at a time, not by video.cpp, unless the board's
    // is asked for (--video board) or the checks compare the two
    // (the GPU's picture unless the CPU's is asked for: --video native, cpu or board, or the Display page's choice)
    if (opt.video == "cpu") {
        opt.video = "native";
    }
    const bool gpu = opt.video == "gpu" || (opt.video.empty() && FeatureValue("display_drawn") == 1);
    if (opt.video == "native" || gpu || opt.video.empty()) {
        machine->nativeVideo.recording = true;
        machine->nativeVideo.drawsPicture = true;
#ifdef GAME_GUEST_TABLE
        // (the guests' boards' pictures too, from their own records)
        static const GuestGame kNativeGuests[] = GAME_GUEST_TABLE;
        for (const GuestGame &guest : kNativeGuests) {
            if (Machine *board = cps2recomp::Guest(guest.id)) {
                board->nativeVideo.recording = true;
                board->nativeVideo.drawsPicture = true;
            }
        }
#endif
    }
    if (gpu) {
        // (the window's picture drawn on the GPU from the native records, the frames the GPU draws: frontend_sdl.cpp)
        machine->nativeVideo.recording = true;
        gpuWanted = true;
        machine->nativeVideo.frameDrawn = [](const NativeVideo::FrameData &frame, void *user) {
            static_cast<port::GpuPicture *>(user)->Keep(frame);
        };
        machine->nativeVideo.frameUser = &gpuPicture;
        gpuPicture.guestBehind = &machine->guestBehind;
        gpuPicture.guestShift = &machine->guestShift;
#ifdef GAME_GUEST_TABLE
        // (the guests' boards' frames too, for their stages drawn under the game's objects)
        static const GuestGame kDrawnGuests[] = GAME_GUEST_TABLE;
        for (const GuestGame &guest : kDrawnGuests) {
            if (Machine *board = cps2recomp::Guest(guest.id)) {
                GuestPicture g;
                g.picture = std::make_unique<GpuPicture>();
                g.roms = cps2recomp::GuestRoms(guest.id);
                board->nativeVideo.recording = true;
                board->nativeVideo.frameDrawn = [](const NativeVideo::FrameData &frame, void *user) {
                    static_cast<port::GpuPicture *>(user)->Keep(frame);
                };
                board->nativeVideo.frameUser = g.picture.get();
                gpuPicture.AddGuest(g.picture.get());
                guestPictures.push_back(std::move(g));
            }
        }
#endif
    }
    if (!opt.video.empty() && opt.video != "board" && opt.video != "native" && opt.video != "gpu" && opt.video != "check" &&
        opt.video != "gpu-check") {
        error = "--video: gpu, native (or cpu), board, check or gpu-check";
        return false;
    }
    RegisterVideoLifts();
    if (opt.video == "gpu-check") {
        // (each frame drawn on the GPU as well, on a device of the check's own, no window: port/gpu_picture.h)
        static port::GpuPicture checkPicture;
        std::string gpuError;
        if (!checkPicture.Open(nullptr, roms.graphics.data(), roms.graphics.size(), gpuError) ||
            (!extraRoms.graphics.empty() && !checkPicture.SetExtraGraphics(extraRoms.graphics.data(), extraRoms.graphics.size(), gpuError))) {
            error = "--video gpu-check: " + gpuError;
            return false;
        }
        g_gpuPicture = &checkPicture;
        checkPicture.guestBehind = &machine->guestBehind;
        checkPicture.guestShift = &machine->guestShift;
#ifdef GAME_GUEST_TABLE
        static const GuestGame kCheckedGpuGuests[] = GAME_GUEST_TABLE;
        for (const GuestGame &guest : kCheckedGpuGuests) {
            Machine *board = cps2recomp::Guest(guest.id);
            const RomSet *guestRoms = cps2recomp::GuestRoms(guest.id);
            if (!board || !guestRoms) {
                continue;
            }
            GuestPicture g;
            g.picture = std::make_unique<GpuPicture>();
            g.roms = guestRoms;
            if (!g.picture->Open(checkPicture.Device(), guestRoms->graphics.data(), guestRoms->graphics.size(), gpuError)) {
                error = std::string("--video gpu-check: ") + guest.id + ": " + gpuError;
                return false;
            }
            g.picture->checkName = std::string("video gpu-check, ") + guest.id;
            board->nativeVideo.frameDrawn = [](const NativeVideo::FrameData &frame, void *user) {
                static_cast<port::GpuPicture *>(user)->Check(frame);
                static_cast<port::GpuPicture *>(user)->Keep(frame);
            };
            board->nativeVideo.frameUser = g.picture.get();
            checkPicture.AddGuest(g.picture.get());
            guestPictures.push_back(std::move(g));
        }
#endif
        machine->nativeVideo.frameDrawn = [](const NativeVideo::FrameData &frame, void *user) {
            static_cast<port::GpuPicture *>(user)->Check(frame);
            static_cast<port::GpuPicture *>(user)->Keep(frame);
        };
        machine->nativeVideo.frameUser = &checkPicture;
    }
    machine->cpu.watchLow = opt.watchLow;
    machine->cpu.watchHigh = opt.watchHigh;
    machine->cpu.recording = !opt.recordEntries.empty();
    cps2recomp::SetPlayerFolder(PlayerFolder());
    if (!opt.eepromPath.empty()) {
        std::vector<uint8_t> data;
        if (ReadFile(opt.eepromPath, data) && data.size() == sizeof(machine->eeprom.words)) {
            memcpy(machine->eeprom.words, data.data(), data.size());
        }
    }
    // ... and the ranking the board forgets (runtime/score_table.h): scores.bin beside it
#ifndef GAME_SCORE_TABLE
#define GAME_SCORE_TABLE ""
#endif
#ifndef GAME_SCORE_HIGH
#define GAME_SCORE_HIGH ""
#endif
    if (!scores.Declare(GAME_SCORE_TABLE, GAME_SCORE_HIGH)) {
        fprintf(stderr, "game.cfg: score_table cannot be read\n");
    }
    if (scores.Any() && !PlayerFolder().empty()) {
        scoresPath = PlayerFolder() + "scores.bin";
        std::vector<uint8_t> data;
        if (ReadFile(scoresPath, data) && !scores.Read(data)) {
            fprintf(stderr, "%s cannot be used: kept as scores.bin.bad\n", scoresPath.c_str());
            std::error_code ignored;
            std::filesystem::rename(std::filesystem::u8path(scoresPath), std::filesystem::u8path(scoresPath + ".bad"), ignored);
        }
    }
    SyncBoardFreePlay(true);
    if (!opt.moviePlay.empty() && !playMovie.Load(opt.moviePlay)) {
        error = "cannot read the movie " + opt.moviePlay;
        return false;
    }
    if (!opt.hashLog.empty()) {
        hashFile = fopen(opt.hashLog.c_str(), "w");
    }
    autoState = opt.autoSeed * 0x9E3779B97F4A7C15ull + 0x1234567ull;
    rollbackTest.random = opt.rollbackTest * 0x9E3779B97F4A7C15ull + 0x89ABCDEull;
    if (TheGame().songCount) {
        machine->soundtrack.FindMusic(roms.soundProgram, TheGame().songTable, TheGame().songCount, TheGame().musicBelow,
                                            TheGame().songAddresses, TheGame().songEntry);
    }
    SoundtrackFollow();
    machine->SetBoardTiming(BoardTimingWanted());
    return true;
}

// The custom soundtrack's folder: the one the launcher chose, or "soundtrack" beside settings.ini
// The Display page's Shader's presets, in the order of its choices after Off (the folders and files of RetroArch's
// slang-shaders, copied to shaders/ beside the program by tools/shaders.py), and before them what Your own is
namespace {
    const char *const kShaderPresets[] = {
        "crt/crt-geom-mini.slangp", "crt/crt-lottes.slangp", "crt/crt-royale.slangp", "crt/crt-guest-advanced-fast.slangp",
        "crt/zfast-crt.slangp", "scanlines/scanline-fract.slangp", "pixel-art-scaling/sharp-bilinear-scanlines.slangp",
        "scanlines/ossc.slangp", "scanlines/integer-scaling-scanlines.slangp",
        "edge-smoothing/xbrz/xbrz-freescale-multipass.slangp", "edge-smoothing/scalefx/scalefx.slangp",
    };
    constexpr int kYourOwnShader = 1 + static_cast<int>(std::size(kShaderPresets));
} // namespace

std::string Port::ShaderPreset() const {
    if (!opt.shader.empty()) {
        return opt.shader;
    }
    const int value = FeatureValue("display_shader");
    std::error_code error;
    if (value == kYourOwnShader) {
        // (the first .slangp, by name, in shaders/ beside settings.ini)
        if (opt.settingsPath.empty()) {
            return "";
        }
        std::vector<std::filesystem::path> found;
        for (const auto &entry : std::filesystem::directory_iterator(TextPath(opt.settingsPath).parent_path() / "shaders", error)) {
            if (entry.path().extension() == ".slangp") {
                found.push_back(entry.path());
            }
        }
        std::sort(found.begin(), found.end());
        return found.empty() ? "" : PathText(found.front());
    }
    if (value < 1 || value >= kYourOwnShader) {
        return "";
    }
    // (beside the program, or in a macOS app its Resources; CPS2RECOMP_SHADERS for another folder)
    if (const char *folder = getenv("CPS2RECOMP_SHADERS")) {
        return PathText(TextPath(folder) / kShaderPresets[value - 1]);
    }
    const char *base = SDL_GetBasePath();
    const std::filesystem::path program = base ? TextPath(base) : std::filesystem::path(".");
    for (const std::filesystem::path &at : {program / "shaders", program / ".." / "Resources" / "shaders"}) {
        if (std::filesystem::exists(at / kShaderPresets[value - 1], error)) {
            return PathText(at / kShaderPresets[value - 1]);
        }
    }
    return PathText(program / "shaders" / kShaderPresets[value - 1]);
}

std::string Port::BezelFolder() const {
    return opt.settingsPath.empty() ? "" : PathText(TextPath(opt.settingsPath).parent_path() / "bezels");
}

std::string Port::SoundtrackFolder() const {
    if (!opt.soundtrack.empty()) {
        return opt.soundtrack;
    }
    if (opt.settingsPath.empty()) {
        return "";
    }
    return PathText(TextPath(opt.settingsPath).parent_path() / "soundtrack");
}

void Port::SoundtrackFollow() {
    const int value = TheGame().songCount ? FeatureValue("custom_soundtrack") : 0;
    const bool on = value > 0;
    if (value == soundtrackValue) {
        return;
    }
    soundtrackValue = value;
    soundtrackOn = on;
    if (!on) {
        machine->soundtrack.Replace({});
        machine->soundtrack.state.song = -1; // (the board's music again from the next piece the game asks for)
        return;
    }
    const std::string folder = SoundtrackFolder();
    if (folder.empty()) {
        return;
    }
    // (the folder that is the game's own is made, with the list of the songs' names in it)
    std::error_code error;
    const std::filesystem::path dir = TextPath(folder);
    if (opt.soundtrack.empty()) {
        std::filesystem::create_directories(dir, error);
    }
    if (std::filesystem::is_directory(dir, error)) {
        const std::string list = "The songs of " GAME_NAME " a custom soundtrack can play: name the file as the first column (or\n"
                                 "the number, the second), with .ogg, .flac, .mp3 or .wav; or name it in soundtrack.ini.\n"
                                 "(With no file named for a song, the folder's files play as a playlist instead.)\n\n" +
                                 SongList(machine->soundtrack);
        std::vector<uint8_t> have;
        if (!ReadFile(PathText(dir / "songs.txt"), have) || std::string(have.begin(), have.end()) != list) {
            WriteFile(PathText(dir / "songs.txt"), list.data(), list.size());
        }
    }
    const int found = soundtrack.Open(folder, machine->soundtrack, value == 2);
    if (opt.stats || getenv("CPS2RECOMP_SOUNDTRACK_LOG")) {
        fprintf(stderr, "soundtrack: %d %s from %s\n", found, soundtrack.IsPlaylist() ? "files as a playlist" : "songs", folder.c_str());
    }
}

// What the game's state comes to, for comparing runs: the CPU, its memory, the video and object memory, the
// registers and the picture
uint32_t Port::StateVersion() {
    return kStateVersion;
}

uint32_t Port::StateHash() const {
    const Machine &m = *machine;
    uLong h = crc32(0, nullptr, 0);
    auto add = [&](const void *p, size_t size) { h = crc32(h, static_cast<const Bytef *>(p), static_cast<uInt>(size)); };
    if (opt.hashPicture) {
        add(m.Picture(), sizeof(uint32_t) * m.PictureWidth() * Video::kHeight);
        return static_cast<uint32_t>(h);
    }
    add(m.cpu.d, sizeof(m.cpu.d));
    add(m.cpu.a, sizeof(m.cpu.a));
    add(&m.cpu.pc, sizeof(m.cpu.pc));
    const uint16_t sr = m.cpu.SR();
    add(&sr, sizeof(sr));
    add(&m.cpu.cycles, sizeof(m.cpu.cycles));
    // (the work RAM only the picture uses left out: Game::pictureOnlyRam)
    const auto &pictureOnly = TheGame().pictureOnlyRam;
    size_t from = 0;
    for (const auto &[first, last] : pictureOnly) {
        const size_t a = first & 0xFFFF, b = (last & 0xFFFF) + 1;
        if (a > from) {
            add(m.ram.data() + from, a - from);
        }
        from = std::max(from, b);
    }
    if (from < m.ram.size()) {
        add(m.ram.data() + from, m.ram.size() - from);
    }
    add(m.videoRam.data(), m.videoRam.size());
    add(m.objectRam.data(), m.objectRam.size());
    if (net || opt.hashNoSound) {
        // (online: the sound side left out, as each player's custom soundtrack changes what it is asked, and the game
        // never reads back what it does)
    } else if (!opt.hashGame) {
        add(m.soundRam, sizeof(m.soundRam));
    } else {
        // (byte 5 is the sound program's note of the last place it gave a sound, which it writes when it
        // comes to it; the game does not read it)
        add(m.soundRam, 5);
        add(m.soundRam + 6, sizeof(m.soundRam) - 6);
    }
    if (!opt.hashGame && !net && !opt.hashNoSound) {
        add(m.soundRam2, sizeof(m.soundRam2));
        add(m.soundCpu.r, sizeof(m.soundCpu.r));
        add(m.soundCpu.r2, sizeof(m.soundCpu.r2));
        const uint16_t sound[] = {m.soundCpu.pc, m.soundCpu.sp, m.soundCpu.ix, m.soundCpu.iy, m.soundCpu.f, m.soundCpu.f2,
                                  m.soundCpu.refresh};
        add(sound, sizeof(sound));
        add(&m.soundCpu.cycles, sizeof(m.soundCpu.cycles));
    }
    if (!TheGame().pictureOnlyRegisters) { // (the CPS-A's: written only, and only for the picture: Game::pictureOnlyRegisters)
        add(m.cpsA, sizeof(m.cpsA));
    }
    add(m.cpsB, sizeof(m.cpsB));
    add(m.objectRegs, sizeof(m.objectRegs));
    if (!opt.hashNoPicture) {
        add(m.Picture(), sizeof(uint32_t) * m.PictureWidth() * Video::kHeight);
    }
    return static_cast<uint32_t>(h);
}

void Port::MenuAct(Menu::Action action) {
    std::string error;
    const std::string path = StatePath(menu.Slot());
    switch (action) {
    case Menu::Action::None: return;
    case Menu::Action::Coin:
        coinFrames = 6;
        menu.Close();
        return;
    case Menu::Action::Start2:
        start2Frames = 6;
        menu.Close();
        return;
    case Menu::Action::Test:
        testFrames = 6;
        menu.Close();
        return;
    case Menu::Action::ResetOptions:
        ResetFeatures();
        menu.SetFullSpeed();
        menu.Note("Every option is back as it first was.");
        return;
    case Menu::Action::Replay: {
        const size_t which = menu.Replay();
        const int done = which < menu.replays.size() ? MatchMenuAct(menu.replays[which].code, error) : 0;
        if (done == 1) {
            menu.Close();
            return;
        }
        if (done == 2) {
            menu.Press(recomp::kMenuBack); // (Back: out of the match's page)
            return;
        }
        break;
    }
    case Menu::Action::Scene:
        OpenScene(menu.Scene()); // (the menu stays open: the game waits while the player is in the browser)
        return;
    case Menu::Action::Reset:
        MatchEnd();
        MatchStop(false);
        EndSessionFeatures();
        machine->Reset();
        menu.Close();
        return;
    case Menu::Action::Quit:
        KeepPicture(); // (before the menu goes: the game's picture, not the menu's)
        quit = true;
        menu.Close();
        return;
    case Menu::Action::Command:
        if (menu.Command() < TheGame().commands.size() && !strcmp(TheGame().commands[menu.Command()].name, "button_setup")) {
            buttonSetupAsked = true; // (over the menu, which stays open: back to it after)
            return;
        }
        RunCommand(menu.Command());
        menu.Close();
        return;
    case Menu::Action::OnlineCommand:
        OnlineCommand(menu.Command());
        return;
    case Menu::Action::Leave:
        menu.Close();
        LeaveOnline();
        return;
    case Menu::Action::Save:
        if (SaveState(path, error)) {
            menu.Close();
            return;
        }
        break;
    case Menu::Action::Load:
        MatchEnd(); // (a match being kept ends here: the game goes another way)
        MatchStop(false);
        if (LoadState(path, error)) {
            menu.Close();
            return;
        }
        error = recomp::i18n::TrFormat("Nothing is kept in slot {}.", {std::to_string(menu.Slot())});
        break;
    }
    menu.Note(error);
}

void Port::RunCommand(size_t index) {
    EarlySettle(); // (what it does to the game is not to be put back)
    const auto &commands = TheGame().commands;
    if (index < commands.size() && !strcmp(commands[index].name, "online_host")) {
        HostFromMenu();
        return;
    }
    if (index < commands.size() && !strcmp(commands[index].name, "button_setup")) {
        buttonSetupAsked = !net;
        return;
    }
    if (index < commands.size() && !strcmp(commands[index].name, "crt_picture")) {
        if (recomp::sdl::SwitchresActive()) {
            crtPictureAsked = true;
        } else {
            menu.Note(recomp::i18n::Tr("Only with the CRT output on, in full screen on the CRT, on Windows."));
        }
        return;
    }
    if (index < commands.size() && !strcmp(commands[index].name, "scene_save")) {
        SaveScene();
        return;
    }
    if (index < commands.size() && !strcmp(commands[index].name, "scene_clip")) {
        SceneClip();
        return;
    }
    if (index < commands.size() && !strcmp(commands[index].name, "video_record")) {
        RecordVideo();
        return;
    }
    if (index < commands.size() && !strcmp(commands[index].name, "timer_start")) {
        TimerStartStop();
        return;
    }
    if (index < commands.size() && !strcmp(commands[index].name, "timer_reset")) {
        TimerReset();
        return;
    }
    if (index < commands.size() && !strcmp(commands[index].name, "video_replay_save")) {
        SaveReplay();
        return;
    }
    if (index < commands.size() && !strcmp(commands[index].name, "video_show_folder")) {
        const std::string folder = PlayerFolder() + "videos";
        std::error_code error;
        std::filesystem::create_directories(std::filesystem::path(std::u8string(folder.begin(), folder.end())), error);
        OpenFolder(folder);
        return;
    }
    if (index < commands.size() && !strcmp(commands[index].name, "scene_show_folder")) {
        const std::string folder = PlayerFolder() + "exports/scenes";
        std::error_code error;
        std::filesystem::create_directories(std::filesystem::path(std::u8string(folder.begin(), folder.end())), error);
        OpenFolder(folder);
        return;
    }
    if (index < commands.size() && commands[index].run) {
        commands[index].run(*machine);
    }
}

void Port::Key(char key, unsigned n) {
    EarlySettle();
    if (net && key == 'k' && n == kKeyRestart && session::InSession() && !net->Watching()) {
        // (online, in a training session: Start over for both, at the place this player's stick chooses)
        const int side = net->Player(net->Local(), 0);
        net->Command("restart=" + std::to_string(session::RestartPlace(machine->players[side] & fight::kSticks)));
        return;
    }
    if (key == 'r') {
        // (F3, as in Fightcade and MAME: the game from the board's reset; online for both players at once)
        if (net) {
            OnlineResetGame();
        } else {
            MenuAct(Menu::Action::Reset);
        }
        return;
    }
    if (net && key != 'z' && key != 'm' && key != 'l' && key != 'y') {
        return; // (online: only the leave question, the zoom's, which does nothing: Zoom::Forbid, training's Start over and F3)
    }
    switch (key) {
    case 'p':
        paused = !paused;
        steps = 0;
        break;
    case 'o': // (stops the game if it is running)
        if (paused) {
            steps++;
        }
        paused = true;
        break;
    case '-': menu.Faster(-1); break;
    case '=': menu.Faster(1); break;
    case 'h': hurry = !hurry; break; // (tests: the frontend sets it while F is held)
    case 'l': // (tests: online, Esc: the match's menu, or the question whether to leave)
        if (net && (menu.IsOpen() || leaving)) {
            menu.Close();
            leaving = false;
        } else if (net) {
            OpenOnlineMenu();
        }
        break;
    case 'y': // (tests: ... the match left)
        if (net && (leaving || menu.OnlineOpen())) {
            menu.Close();
            LeaveOnline();
        }
        break;
    case 'z': // (tests: the zoom pressed for player n + 1; 2: for both; 3: by distance, the menu's choice)
        if (n == Zoom::kDistance) {
            zoom.Choose(4);
        } else if (n == Zoom::kBoth) {
            zoom.Both();
        } else {
            zoom.Press(static_cast<int>(n));
        }
        break;
    case 'm': // (tests: the zoom's camera moved a step: 1 left, 2 right, 3 up, 4 down)
        zoom.Pan(n == 1 ? -1 : n == 2 ? 1 : 0, n == 3 ? -1 : n == 4 ? 1 : 0);
        break;
    case 'n':
        if (!MultiGame().empty() && NextGameAsked() < 0) {
            AskNextGame(static_cast<int64_t>(tick));
        }
        break;
    case ']': PracticeSet(); break;
    case 'w': rewindHeld = !rewindHeld; break; // (tests: the frontend sets it while R or the left trigger is held)
    case 'k':
        // (a replay played on from: Backspace the moment it was taken over at again, Backslash back to watching)
        if (matches.playing && ((n == kKeyRestart && MatchRetry()) || (n == kKeyExtra && MatchWatch()))) {
            break;
        }
        if (matches.playing && !matches.anyTaken() && (n == kKeyRestart || n == kKeyExtra)) {
            break; // (watching: the controls are the viewer's)
        }
        // (with a practice point set, Backspace and Backslash are its: port.h, Practice)
        if ((n == kKeyRestart && PracticeBack()) || (n == kKeyExtra && PracticeReplay())) {
            break;
        }
        for (size_t i = 0; i < TheGame().commands.size(); i++) {
            if (TheGame().commands[i].key == n && n != kKeyNone) {
                RunCommand(i);
            }
        }
        break;
    default: break;
    }
}

namespace {
constexpr uint64_t kNextGameWait = 150; // ticks (so stopped too)

// (hosting a player invited from the launcher's waiting room: whether they have been asked, or said no)
std::string InvitationLine(const Netplay &net) {
    return net.Invitation() == "declined" ? net.Invited() + " declined"
           : net.Invitation() == "away"   ? net.Invited() + " couldn't be invited"
                                          : "Invited " + net.Invited();
}

// (online) the side of the screen a board player (0-3) plays for, -1 for none: as tag team's mode has the people
// (fight/tag.h), or the board's own two
int ScreenSide(int player) {
    for (int side = 0; side < 2; side++) {
        for (int pick = 0; pick < 2; pick++) {
            if (tag::Person(side, pick) == player) {
                return side;
            }
        }
    }
    return -1;
}
} // namespace

// Free play as the board keeps it (game.cfg's board_free_play in its settings memory; issue #712), before every frame: the
// menu's Free play (or the launcher's) put in the settings memory when it changes, and at the start; free play
// switched in the game's test menu taken into the menu's. Only with the player's own settings memory, offline, and not
// while a replay or a movie plays (whose board is not the player's)
void Port::SyncBoardFreePlay(bool start) {
    if (!BoardFreePlayInMemory() || opt.eepromPath.empty() || net || !opt.moviePlay.empty() || cps2recomp::Watching()) {
        return;
    }
    Eeprom &eeprom = machine->eeprom;
    const bool wanted = FeatureSetting("free_play") != 0, board = BoardSaysFreePlay(eeprom);
    if (start) {
        boardFreePlay = {};
        boardFreePlay.put = wanted;
    } else {
        boardFreePlay.test = boardFreePlay.test || machine->testSwitch;
        // (not until the game has left its settings memory alone for a second: a new one's defaults are written and read
        // back over several frames, and a byte changed in between is the game's EEPROM ERROR, where it stops)
        constexpr uint64_t kQuiet = 60;
        if (eeprom.used) {
            eeprom.used = false;
            boardFreePlay.usedAt = machine->frame;
        }
        // (either way: a state put back may be from before it)
        const uint64_t now = machine->frame, at = boardFreePlay.usedAt;
        if ((now > at ? now - at : at - now) < kQuiet) {
            return;
        }
    }
    if (!board && BoardFreePlayAgrees(eeprom)) {
        const int setting = BoardFreePlaySetting(eeprom); // (the coin mode free play goes back to when it is switched off)
        if (setting >= 0) {
            boardFreePlay.off = setting;
        }
    }
    if (wanted != boardFreePlay.put || (start && (wanted != board || !BoardFreePlayAgrees(eeprom)))) {
        // (the menu's Free play switched; at the start, the launcher's choice over the game's last run's)
        PutBoardFreePlay(eeprom, wanted, boardFreePlay.off);
        boardFreePlay.put = wanted;
        boardFreePlay.test = false; // (the player's choice is the last word until the test menu is used again)
    } else if (boardFreePlay.test) {
        // (once the test switch has been used the board's own writes are the test menu's, every one of them: some
        // games write their settings more than once in it, a coin mode on the way to free play among them)
        if (board != wanted && BoardFreePlayAgrees(eeprom)) {
            SetFeature("free_play", board); // (the test menu's: the menu shows it, and settings.ini keeps it)
            boardFreePlay.put = board;
        }
    } else if (board != wanted || !BoardFreePlayAgrees(eeprom)) {
        PutBoardFreePlay(eeprom, wanted, boardFreePlay.off); // (the game's defaults, put in on its first start)
    }
}

bool Port::Tick() {
    if (boardNote && !menu.IsOpen()) {
        boardNote = false;
        hostNote = "BOARD SETTINGS CHANGED: RESET THE GAME TO PUT THEM IN";
        hostNoteUntil = tick + 420;
    }
    if (ProgramEnded() >= 0) {
        quit = true; // (the game's sources are done: runtime/game.h, EndProgram)
        return false;
    }
    // (tests: --keys TICK:KEY,...: keys pressed at those ticks; a digit after 'k' is the command key's number)
    for (size_t at = 0; at < opt.keys.size();) {
        const size_t colon = opt.keys.find(':', at);
        if (colon == std::string::npos) {
            break;
        }
        if (strtoull(opt.keys.c_str() + at, nullptr, 10) == tick && colon + 1 < opt.keys.size()) {
            const char key = opt.keys[colon + 1];
            const size_t end = std::min(opt.keys.find(',', colon), opt.keys.size());
            if (key == 'c') { // (c and a command's name)
                const std::string name = opt.keys.substr(colon + 2, end - colon - 2);
                for (size_t i = 0; i < TheGame().commands.size(); i++) {
                    if (name == TheGame().commands[i].name) {
                        RunCommand(i);
                    }
                }
            } else if (key == 'T') { // (T and a line: a caption at the top of the picture, for videos of features; T alone: none)
                caption = opt.keys.substr(colon + 2, end - colon - 2);
            } else if (key == 'j' || key == 'J') { // (j and a hex word: player 1's controls held from now; J player 2's)
                pad[key == 'j' ? 0 : 1] = static_cast<uint16_t>(strtoul(opt.keys.c_str() + colon + 2, nullptr, 16));
            } else if (key == 'P') { // (the mouse on a replay's picture: Pm, Pd or Pu and X/Y: moved, pressed, let go; PwN: the wheel)
                float x = matches.mouseX, y = matches.mouseY;
                const char *rest = opt.keys.c_str() + std::min(colon + 3, opt.keys.size());
                const char way = colon + 2 < opt.keys.size() ? opt.keys[colon + 2] : 0;
                if (way == 'c') { // (Pc: the bar as on a CRT)
                    menu.SetCompact(true);
                } else if (way != 'w') {
                    sscanf(rest, "%f/%f", &x, &y);
                }
                using Mouse = MatchReplay::Mouse;
                MatchMouse(way == 'd' ? Mouse::Down : way == 'u' ? Mouse::Up : way == 'w' ? Mouse::Wheel : Mouse::Move, x, y, way == 'w' ? atoi(rest) : 0);
            } else if (key == 'f') { // (f and NAME=N: a feature set)
                const std::string what = opt.keys.substr(colon + 2, end - colon - 2);
                const size_t eq = what.find('=');
                if (eq != std::string::npos) {
                    SetFeatureValue(what.substr(0, eq).c_str(), FeatureChoiceNamed(what.substr(0, eq), what.substr(eq + 1)));
                }
            } else {
                Key(key, key == 'k' || key == 'z' || key == 'm' ? static_cast<unsigned>(atoi(opt.keys.c_str() + colon + 2)) : 0);
            }
        }
        const size_t comma = opt.keys.find(',', colon);
        at = comma == std::string::npos ? opt.keys.size() : comma + 1;
    }
    tick++;
    if (AskedMeanwhile()) {
        return false; // (ArcadeRecomp: hosting from the menu, somebody asks to join: the game stands still while the host answers)
    }
    // (the speedrun timer switched off on the Display page: stopped and forgotten, so that it is not found counting
    // when it is put on again)
    if (!TimerOn() && !timer.Clear()) {
        TimerReset();
    }
    // (headless, nothing draws the window's picture, where the notices at the bottom count down (Framed): here, so
    // that a notice goes as it would in the window)
    if (opt.headless && !opt.presentEvery && shotTicks > 0 && shotTicks <= kSpeedTicks) {
        shotTicks--;
    }
    if (opt.online && !net && !rejoin.empty()) {
        // (joining again: a moment between tries, which the window says: LobbyNow)
        if (tick >= againAt) {
            Again(rejoin);
        }
        return false;
    }
    if (net && connecting) {
        // (the other player not here yet: said on the screen, as the readout, over the board's black picture)
        std::string error;
        // (ArcadeRecomp: the host can be asked about a player only in the lobby, with someone there)
        arcaderecomp::DoorCanAsk(net->Hosting() && LobbyOpen());
        const int state = net->Waiting(*this, error);
        if (state == 0 && net->Hosting() && !net->Crossed().empty() && !net->Found()) {
            // (the invited player had invited this one to the same game at about the same moment: their match joined,
            // this one let go, so that the two don't both wait for the other)
            Netplay::Settings joining = opt.net;
            joining.hosting = false;
            joining.address = net->Crossed();
            joining.invite.clear();
            joining.from.clear();
            joining.inviteName.clear();
            joining.listed = false;
            joining.arcade = false;
            joining.renewCode.clear();
            joining.renewSecret.clear();
            opt.net = joining;
            net.reset(); // (the socket closed, and the service's question about the code no longer asked)
            if (!StartOnline(error)) {
                fprintf(stderr, "online: %s\n", error.c_str());
                quit = true;
                SetHud({});
            }
            return false;
        }
        if (state < 0) {
            if (!rejoin.empty()) {
                // (joining again: the host may not be back yet; tried every few seconds until Esc)
                fprintf(stderr, "online: %s\n", error.c_str());
                net.reset();
                againAt = tick + 180;
                return false;
            }
            if (hostedFromMenu) {
                SetHud({});
                BackToSolo(false);
                hostNote = recomp::i18n::TrFormat("Stopped hosting: {}", {recomp::Tr(error)});
                hostNoteUntil = tick + 300;
                return false;
            }
            net->ended = error;
            net->failed = true;
            quit = true;
            SetHud({});
            return false;
        }
        if (state == 0 && hostedFromMenu && !net->Found()) {
            // (the one who came went quiet before the match began: the player's own game again, still hosted)
            SetHud({});
            BackToSolo(true);
            return false;
        }
        if (state == 0 && net->Arcade()) {
            // (--net-arcade: the game played meanwhile, as offline but with the match's features, the wait said at
            // the bottom (Shown); until someone has come, who is then sent the game as it is, and it waits for them)
            SetHud({});
            if (net->Found() || leaving) {
                return false;
            }
            ArcadeFrame();
            return true;
        }
        if (state == 0 && LobbyOpen()) {
            // (ArcadeRecomp: the window's lobby: frontend_sdl.cpp)
            if (!arcaderecomp::LobbyStep(*net)) {
                LeaveOnline();
            }
            return false;
        }
        if (state == 0) {
            // (short lines, each its own panel: one wider than the picture is not drawn; the dots padded so that the
            // line keeps its width; the code in green)
            static const char *const kDots[] = {"   ", ".  ", ".. ", "..."};
            std::vector<HudLine> lines;
            if (!rejoin.empty()) {
                lines.push_back({0.5f, 0, 0, recomp::Tr(rejoin)});
            }
            lines.push_back({0.5f, 0, 0, recomp::Tr(net->waiting) + kDots[(tick / 30) % 4]});
            if (!net->code.empty()) {
                lines.push_back({0.5f, 0, 0, recomp::i18n::TrFormat("Match code {}", {net->code}), 96, 230, 120});
                if (net->Listed()) {
                    lines.push_back({0.5f, 0, 0, "Listed in the lobby"});
                }
                if (!net->Invited().empty()) {
                    lines.push_back({0.5f, 0, 0, InvitationLine(*net)});
                }
            }
            lines.push_back({0.5f, 0, 0, rejoin.empty() ? "Esc: give up" : "Esc: quit"});
            for (size_t n = 0; n < lines.size(); n++) {
                lines[n].y = 0.5f + (static_cast<float>(n) - (lines.size() - 1) / 2.0f) * 0.1f;
            }
            SetHud(lines);
            return false;
        }
        SetHud({});
        Matched();
    }
    if (net) {
        // Online: a frame a tick when the other side's controls allow (and as fast as it goes while the game's
        // sources take it somewhere); no stopping, slowing or speeding up
        arcaderecomp::DoorTestFrame(frame);
        const bool ready = net->Ready(frame);
        HearChat();
        HearEvents();
        OnlineSetupFrame();
        if (!opt.netTyping.empty()) {
            typing = true;
            typed = opt.netTyping;
        }
        for (auto it = opt.netCommands.begin(); it != opt.netCommands.end();) {
            if (frame >= it->first) {
                net->Command(it->second);
                it = opt.netCommands.erase(it);
            } else {
                ++it;
            }
        }
        if (!opt.netSay.empty() && frame >= opt.netSayAt) {
            typed = opt.netSay;
            opt.netSay.clear();
            Say();
        }
        if (!ready) {
            if (!net->ended.empty()) {
                // (the other side gone: a window waits for them again; the host's leaving ends the joining side's)
                const bool again = !opt.headless && !net->Watching() && (net->Hosting() ? net->left || net->lost : net->lost);
                if (net->SetFinished()) {
                    quit = true;
                } else if (hostedFromMenu) {
                    BackToSolo(again); // (the other side gone: still hosted, the player's own game again)
                } else if (again) {
                    Again(net->ended);
                } else {
                    quit = true;
                }
            }
            return false;
        }
        RunFrame();
        for (int n = 0; n < 120 && FastForward() && net->Ready(frame); n++) {
            machine->audio.clear();
            RunFrame();
        }
        if (OnlineUnseen()) {
            machine->audio.clear(); // (unheard too: OnlineUnseen)
        }
        return true;
    }
    // (the next game asked for: the game's sources have had their time to end it their own way)
    if (NextGameAsked() >= 0 && tick >= static_cast<uint64_t>(NextGameAsked()) + kNextGameWait) {
        EndProgram(kNextGame);
    }
    // A match replay being watched (match_replay.h): its own stopping, stepping, rewind, fast forward and slow motion
    if (matches.playing) {
        const int ran = MatchTick();
        if (ran >= 0) {
            return ran > 0;
        }
    }
    // Rewind held (port.h, Rewind): a kept state back each tick, whatever the speed; not while the game's sources take
    // it somewhere, nor stopped (there the left trigger steps on)
    const bool rewinding = rewindHeld && RewindOn() && !paused && !FastForward() && !menu.IsOpen();
    if (rewinding != rewind.was) {
        rewind.was = rewinding;
        rewind.ticks = 0;
        if (!rewinding && shotSaid == recomp::Tr("REWINDING")) {
            shotTicks = 0; // (let go: the notice goes with it)
        }
    }
    if (rewinding) {
        rewind.ticks++;
        if (rewind.ticks == 1 || rewind.ticks % 30 == 0) {
            Said("REWINDING");
        }
        return RewindTick();
    }
    if (FastForward()) {
        // The game's sources are taking the game somewhere: as fast as it goes, a slice at a time
        // (no further than --frames asks)
        for (int n = 0; n < 120 && FastForward() && (opt.frames == 0 || frame < opt.frames); n++) {
            RunFrame();
            machine->audio.clear();
        }
        return true;
    }
    int frames = 1;
    if (paused) {
        if (steps == 0) {
            return false;
        }
        steps--;
    } else {
        const Menu::Rate rate = menu.GameRate();
        owed += rate.frames;
        frames = owed / rate.ticks;
        owed %= rate.ticks;
        if (frames == 0) {
            return false;
        }
    }
    if (hurry && !paused && !MultiGame().empty()) {
        // A Multi game run's fast forward: kHurry frames, unheard
        for (int n = 0; n < kHurry; n++) {
            RunFrame();
            machine->audio.clear();
        }
        return true;
    }
    // (faster than the board: those frames and all their sound, which the frontend plays faster by as much)
    for (int n = 0; n < frames; n++) {
        RunFrame();
    }
    return true;
}

// (ArcadeRecomp: what is written over a picture of the game's own dots: in the launcher's font where there is one)
void Port::Written(uint32_t *px, int W, int H, std::vector<SDL_Rect> *panels, bool notices, bool waiting) const {
    if (!menu.Font()) {
        Overlays(arcaderecomp::Ink(px, W, H), panels, notices, waiting);
        return;
    }
    static arcaderecomp::OverGame over;
    over.Begin(menu.Font(), W, H, 0, 0, static_cast<float>(W), static_cast<float>(H), H, W, true);
    Overlays(arcaderecomp::Ink(over), panels, notices, waiting);
    over.Draw();
    over.Lay(px);
}

void Port::Words(arcaderecomp::OverGame &over, bool notices) const {
    if (!(net && menu.OnlineOpen() && menu.Compact())) { // (that menu is on the game's own picture: Shown)
        Overlays(arcaderecomp::Ink(over), nullptr, notices, net && !connecting && net->Silent() > 1000);
    }
}

void Port::Shown(std::vector<uint32_t> &pixels, std::vector<SDL_Rect> *panels, bool over, uint32_t base, bool boxes, bool notices, bool words) const {
    const int across = ShownWidth();
    if (over) {
        pixels.assign(static_cast<size_t>(across) * Video::kHeight, base);
    } else {
        pixels.assign(machine->Picture(), machine->Picture() + across * Video::kHeight);
    }
    DrawHud(pixels.data(), across, Video::kHeight, nullptr, boxes ? +port::kHudBoxes : 0u, &OverlayOpacity());
    // (online, the menu in the middle, over the game, which goes on: on the game's own picture where that has the arcade
    // monitor's few dots; the window's is over it, frontend_sdl.cpp)
    const bool menuOnIt = net && menu.OnlineOpen() && notices && menu.Compact();
    if (!words && !menuOnIt) {
        return;
    }
    // (a vertical game's picture turned upright, port::Turned: its boxes drawn on the board's picture, as they belong to the
    // game's, and the text upright on the picture turned, which is turned back at the end, to be turned again as it is shown)
    const bool turned = port::Turned();
    std::vector<uint32_t> upright;
    if (turned) {
        port::TurnPicture(pixels.data(), across, upright);
    }
    uint32_t *const px = turned ? upright.data() : pixels.data();
    const int W = turned ? +Video::kHeight : across, H = turned ? across : +Video::kHeight;
    if (words) {
        Written(px, W, H, panels, notices, net && !connecting && net->Silent() > 1000);
    }
    if (menuOnIt) {
        if (!onlinePanel(px, W, H)) {
            menu.Draw(px, W, H);
        }
        if (panels) {
            panels->push_back({0, 0, W, H});
        }
    }
    if (turned) {
        // (back as the board draws it: a quarter to the right)
        for (int y = 0; y < Video::kHeight; y++) {
            for (int x = 0; x < across; x++) {
                pixels[static_cast<size_t>(y) * across + x] = upright[static_cast<size_t>(across - 1 - x) * Video::kHeight + y];
            }
        }
    }
}

void Port::Overlays(const arcaderecomp::Ink &ink, std::vector<SDL_Rect> *panels, bool notices, bool waiting) const {
    const int W = ink.width, H = ink.height;
    const bool liveOnline = net && !connecting;
    const HudOpacity &onlineOpacity = OverlayOpacity(); // (the name is from when it was online's alone)
    // (a player's name: the small dot font has no accents)
    const auto nameOf = [&ink](const std::string &name) { return ink.over ? name : SmallHudName(name); };
    DrawHud(ink, panels, port::kHudText, onlineOpacity);
    {
        MatchBar(ink); // (a match replay being watched: where it is, and its controls)
        // (... and a replay of an online set: its score as it stood at this frame, as online play drew it)
        if (matches.playing && matches.play.set.known && !net) {
            const ReplayHead::Set &set = matches.play.set;
            std::string names[2];
            if (!FeatureOn("online_hide_names")) {
                for (int side = 0; side < 2; ++side) {
                    names[side] = nameOf(set.names[side]);
                    if (names[side].empty()) names[side] = "Player " + std::to_string(side + 1);
                }
            }
            DrawSetStrip(ink, onlineOpacity, set.Score(0, matches.at), set.target, set.Score(1, matches.at), names, panels);
        }
        if (!caption.empty()) {
            // (--keys T: a caption, for videos of features)
            const float width = ink.TextWidth(caption);
            ink.Fill((W - width) / 2 - 6, 4, width + 12, 15, {200, 30, 40, 230});
            ink.Text((W - width) / 2, 8, {255, 255, 255, 255}, caption);
        }
    }
    const int bottomInset = liveOnline ? TheGame().onlineBottomInset : 0;
    // A line above the native gauges, in the middle (up pixels higher); how much higher the next one goes.
    // (small: the smaller font, kSmallFont, in a lower box: online's lines, as the names along the top; steady: a readout
    // that is there all the while, not a message)
    auto status = [&](const std::string &said, int up, HudOpacity opacity = OverlayOpacity(), bool small = false, bool steady = false) {
        const float tall = small ? ink.SmallHeight() : 12;
        const int height = static_cast<int>(tall) + (small ? 1 : 2);
        if (!notices) {
            return height; // (a video's picture: Port::VideoFrame)
        }
        const float room = small ? 2 : 3;
        const auto widthOf = [&](const std::string &text) { return small ? ink.SmallTextWidth(text) - 1 : steady ? ink.TextWidth(text) : ink.SaidWidth(text); };
        const int lift = !steady && up == (matches.playing ? matches.reach : 0) && ink.Beside(tall) > 0 ? 4 : 0; // (the lowest card is not at the very edge)
        // (one too long for this picture, an arcade monitor's above all, in two or more: parted where it has two spaces)
        std::vector<std::string> lines{ink.Said(small ? nameOf(said) : said)};
        for (size_t at; ink.over && widthOf(lines.back()) + 6 * room > W;) {
            const std::string whole = lines.back();
            for (at = whole.rfind("  "); at != std::string::npos && at > 0 && widthOf(whole.substr(0, at)) + 6 * room > W;) {
                at = whole.rfind("  ", at - 1);
            }
            const size_t next = at == std::string::npos || at == 0 ? std::string::npos : whole.find_first_not_of(' ', at);
            if (next == std::string::npos) {
                break;
            }
            lines.back() = whole.substr(0, at);
            lines.push_back(whole.substr(next));
        }
        for (auto line = lines.rbegin(); line != lines.rend(); ++line, up += height) {
            const bool marked = !steady && line + 1 == lines.rend(); // (its first line has the mark)
            const float width = widthOf(*line), x = (W - width) / 2 + (marked ? ink.Beside(tall) : 0), top = static_cast<float>(H - 1 - bottomInset - up - lift) - tall;
            if (steady) {
                ink.Box(x - room, top, width + 2 * room, tall, opacity.panel);
            } else {
                ink.Note(x - room, top, width + 2 * room, tall, opacity.panel, marked ? said : std::string());
            }
            if (small) {
                ink.SmallText(x, top + 1, {255, 255, 255, opacity.ink}, *line);
            } else if (steady) {
                ink.Text(x, top + 2, {255, 255, 255, opacity.ink}, *line);
            } else {
                ink.SaidText(x, top + 2, {255, 255, 255, opacity.ink}, *line);
            }
            if (panels) {
                panels->push_back({static_cast<int>(x - room), static_cast<int>(top), static_cast<int>(width + 2 * room) + 1, static_cast<int>(tall)});
            }
        }
        return height * static_cast<int>(lines.size()) + lift;
    };
    // Stopped or fast-forwarded: said at the bottom all the while (stopped, with the frame's number, for counting
    // frames by stepping); slowed or sped up, for a few seconds after the speed changes (speedTicks)
    const bool hurried = hurry && !paused && !MultiGame().empty();
    const bool watching = matches.playing && !matches.anyTaken(); // (the replay's bar says it)
    const bool unseen = OnlineUnseen();
    const bool told = !watching && (unseen || paused || hurried || (!menu.FullSpeed() && speedTicks > 0));
    const int over = matches.playing ? matches.reach : 0; // (ArcadeRecomp: the replay's bar, which they are over, not on)
    if (told) {
        char text[64];
        if (unseen) {
            snprintf(text, sizeof(text), "STARTING..."); // (online, the game run unseen: OnlineUnseen)
        } else if (paused) {
            snprintf(text, sizeof(text), "STOPPED  frame %llu", static_cast<unsigned long long>(frame));
        } else if (hurried) {
            snprintf(text, sizeof(text), "FAST FORWARD x%d", kHurry);
        } else {
            const Menu::Rate rate = menu.GameRate();
            if (rate.frames < rate.ticks) {
                snprintf(text, sizeof(text), "SPEED %d/%d", rate.frames, rate.ticks);
            } else {
                snprintf(text, sizeof(text), "SPEED x%g", static_cast<double>(rate.frames) / rate.ticks);
            }
        }
        status(text, over);
    }
    // (online: the ping and the input delay, as the Display page has them, or that the other side has gone quiet; and
    // above, until this side's player has pressed Start, that it lets them in)
    int said = over + (told ? 14 : 0); // (how high the lines said so far reach)
    if (const std::string line = LagLine(); !line.empty()) {
        said += status(line, said, OverlayOpacity(), true, true);
    }
    // (hosting from the in-game menu, the game the player's own meanwhile: the match's code; or why it stopped)
    if (waitingHost) {
        const std::string code = waitingHost->code;
        said += status(code.empty() ? "HOSTING" : "HOSTING  CODE " + code + (waitingHost->Listed() ? "  IN PUBLIC ROOMS" : ""), said, OverlayOpacity(), true);
    } else if (tick < hostNoteUntil) {
        said += status(hostNote, said, OverlayOpacity(), true);
    }
    if (net && !connecting) {
        char text[64] = "";
        if (waiting) {
            snprintf(text, sizeof(text), net->Machines() > 2 ? "WAITING FOR THE OTHER PLAYERS" : "WAITING FOR THE OTHER PLAYER");
        } else if (net->Watching()) {
            // (a spectator: no ping or delay of its own to care about; the label, dim, where they would be)
            said += status("SPECTATING", said, kSpectatingOpacity, true, true);
        } else {
            // (the delay: this machine's, and the others' after it where any is not the same: "DELAY 0 (2)")
            std::string delays = "DELAY " + std::to_string(net->Delay());
            std::string others;
            bool differ = false;
            for (int m = 0; m < net->Machines(); m++) {
                if (m != net->Local()) {
                    others += (others.empty() ? "" : " ") + std::to_string(net->DelayOf(m));
                    differ = differ || net->DelayOf(m) != net->Delay();
                }
            }
            if (differ && !net->Watching()) delays += " (" + others + ")";
            // (and RELAY, while a machine in the match is reached through the relay: a little slower than directly)
            const char *relay = net->Relayed() ? "   RELAY" : "";
            if (FeatureOn("online_ping") && FeatureOn("online_delay")) {
                snprintf(text, sizeof(text), "PING %d ms   %s%s", net->Ping(), delays.c_str(), relay);
            } else if (FeatureOn("online_ping")) {
                snprintf(text, sizeof(text), "PING %d ms%s", net->Ping(), relay);
            } else if (FeatureOn("online_delay")) {
                snprintf(text, sizeof(text), "%s%s", delays.c_str(), relay);
            } else if (*relay) {
                snprintf(text, sizeof(text), "RELAY");
            }
        }
        if (*text) {
            said += status(text, said, waiting ? HudOpacity{220, 255} : onlineOpacity, true, !waiting);
        }
        if (notices && !net->Watching() && FeatureOn("online_link_rtt")) {
            std::string routes = "RTT";
            for (int m = 0; m < net->Machines(); ++m) {
                if (m == net->Local() || (!net->Hosting() && m != 0)) continue;
                routes += "   ";
                for (int p = 0; p < net->People(m); ++p) {
                    if (p) routes += "+";
                    routes += "P" + std::to_string(net->Player(m, p) + 1);
                }
                const int rtt = net->DirectRtt(m);
                routes += rtt < 0 ? " --" : " " + std::to_string(rtt) + " ms";
            }
            said += status(routes, said, onlineOpacity, true, true);
        }
        if (!cameIn) {
            const std::string start = ink.over && called ? called(kStart) : "";
            said += status(start.empty() ? "PRESS START TO JOIN" : "Press " + start + " to join", said, OverlayOpacity(), true);
        }
        if (tick < menuAskUntil) {
            said += status(recomp::Tr("PRESS AGAIN FOR THE MENU"), said, HudOpacity{220, 255});
        }
        if (net->Set().Winner() >= 0) {
            const std::string result = std::string(tag::Chosen() == tag::kOff ? "PLAYER " : "TEAM ") + std::to_string(net->Set().Winner() + 1) + " WINS THE FT" +
                                       std::to_string(net->Set().Target()) + " SET";
            said += status(result, said, OverlayOpacity(), true);
            if (const int closing = net->SetClosingIn()) {
                const std::string countdown = "CLOSING IN " + std::to_string(closing) + "...";
                said += status(countdown, said, OverlayOpacity(), true);
            }
        }
    }
    // (--net-arcade: the host playing while it waits; the wait, and the match's code to give, at the bottom)
    if (net && connecting && net->Arcade()) {
        if (net->Found()) {
            said += status("A CHALLENGER IS COMING", said, OverlayOpacity(), true);
        } else {
            static const char *const kDots[] = {"   ", ".  ", ".. ", "..."};
            const std::string waiting = std::string("WAITING FOR A CHALLENGER") + kDots[(tick / 30) % 4];
            said += status(waiting, said, OverlayOpacity(), true);
            if (!net->code.empty()) {
                const std::string code = "MATCH CODE " + net->code + (net->Listed() ? "   IN THE LOBBY" : "");
                said += status(code, said, OverlayOpacity(), true);
                if (!net->Invited().empty()) {
                    std::string invited = InvitationLine(*net);
                    for (char &c : invited) {
                        c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
                    }
                    said += status(invited, said, OverlayOpacity(), true);
                }
            }
        }
    }
    // (what the camera's zoom was set to, for a few seconds: above that if both are said)
    if (*zoom.Label()) {
        said += status(zoom.Label(), said);
    }
    if (shotTicks > 0) {
        said += status(shotSaid, said);
    }
    // (a video being recorded: how long so far, all the while, in the window only)
    if (recorder.Recording() && !shooting) {
        const int seconds = static_cast<int>(recorder.Seconds());
        char text[64];
        snprintf(text, sizeof(text), "%s  %d:%02d", recomp::Tr("RECORDING VIDEO"), seconds / 60, seconds % 60);
        status(text, said);
    }
    // (the FPS counter's line at the top right: below what online draws there, the names and the network readout)
    float fpsY = 2;
    const float kNamesHeight = ink.SmallHeight(); // (the names' line: the small letters, clear of the life bars under it)
    // (online: each player's name along the top, on their side, and a win streak of two or more)
    if (net && !connecting) {
        fpsY = kNamesHeight + 1;
        // (a line of the small letters in its box)
        const auto small = [&](float x, float y, float width, float room, recomp::text::Color colour, const std::string &text) {
            ink.Box(x - room, y, width + 2 * room, kNamesHeight, onlineOpacity.panel);
            colour.a = onlineOpacity.ink;
            ink.SmallText(x, y + 1, colour, text);
            if (panels) {
                panels->push_back({static_cast<int>(x - room), static_cast<int>(y), static_cast<int>(width + 2 * room) + 1, static_cast<int>(kNamesHeight)});
            }
        };
        auto under = [&](int side, float y, const std::string &text, recomp::text::Color colour) {
            const float width = ink.SmallTextWidth(text) - 1;
            small(side == 0 ? 10.0f : W - 10.0f - width, y, width, 3, colour, text);
        };
        // Each teammate keeps their player number; first-to scores remain team scores.
        const bool teams = tag::Chosen() != tag::kOff;
        bool hidden = FeatureOn("online_hide_names");
        int room[2] = {W / 2, W - W / 2};
        // (the score: a set's, or in Casual the games each side has won, in a fighting game: FirstTo::Counting)
        const bool strip = net->Set().Counting();
        // (ArcadeRecomp: in a game played together the players' faces and scores are where the names are, and no score of the
        // match: they are there for the first ten seconds, and while the menu is open)
        hidden = hidden || (!strip && !menu.IsOpen() && tick - namesFrom > 600);
        if (strip) {
            std::string names[2];
            if (!teams && !hidden) {
                for (int side = 0; side < 2; ++side) {
                    names[side] = nameOf(net->Name(side));
                    if (names[side].empty()) names[side] = "Player " + std::to_string(side + 1);
                }
            }
            const auto [x0, x1] = DrawSetStrip(ink, onlineOpacity, net->Set().Score(0), net->Set().Target(), net->Set().Score(1),
                                               names, panels);
            room[0] = x0;
            room[1] = W - x1;
        }
        // (ArcadeRecomp: a match of three or four without teams: every player's name along the top, each over their own part
        // of the picture, where such games keep each one's score; without its tag, for the room)
        const bool apart = !teams && !strip && net->Players() > 2;
        for (int player = 0; apart && !hidden && player < net->Players(); player++) {
            const std::string name = nameOf(net->Name(player));
            std::string text = "P" + std::to_string(player + 1) + (name.empty() ? "" : " " + name.substr(0, name.find('#')));
            const float part = static_cast<float>(W) / static_cast<float>(net->Players());
            while (text.size() > 2 && ink.SmallTextWidth(text) > part - 16) {
                text.pop_back();
            }
            small(part * static_cast<float>(player) + 10, 0, ink.SmallTextWidth(text) - 1, 3, {255, 255, 255, 255}, text);
        }
        // (each side's names, where the score's strip hasn't them, and its win streak: one line a side along the top)
        for (int side = 0; side < 2 && !hidden && !apart; side++) {
            const bool showStreak = streak[side] >= 2 && !FeatureOn("online_hide_streak");
            std::vector<std::pair<std::string, bool>> lines; // (each line, and whether it is drawn bright)
            bool named = false;
            const int point = tag::OnPoint(side);
            for (int player = 0; player < Machine::kMaxPlayers && (!strip || teams); player++) {
                if (ScreenSide(player) != side || net->MachineOf(player) < 0) {
                    continue;
                }
                const std::string name = nameOf(net->Name(player));
                named = named || !name.empty();
                if (teams) {
                    lines.push_back({"P" + std::to_string(player + 1) + (name.empty() ? "" : " " + name), point < 0 || point == player});
                } else if (!name.empty()) {
                    lines.push_back({name, true});
                }
            }
            if (!named) {
                lines.clear();
            }
            if (showStreak) {
                lines.push_back({ink.Said("STREAK " + std::to_string(streak[side])), true});
            }
            // One line a side along the top edge (in the first-to strip when there is one), each part in its colour
            const size_t originalSize = lines.size();
            const float gap = ink.over ? arcaderecomp::FitLabels(ink, lines, showStreak ? streak[side] : 0, static_cast<float>(room[side] - 14))
                                       : static_cast<float>(FitHudNames(lines, showStreak ? streak[side] : 0, room[side] - 14));
            const bool streakBelow = lines.size() < originalSize;
            if (streakBelow) {
                under(side, kNamesHeight, ink.over ? "Streak " + std::to_string(streak[side]) : "W" + std::to_string(streak[side]), {255, 210, 80, 255});
                if (side == 1) fpsY = 2 * kNamesHeight + 1;
            }
            float width = 0;
            for (size_t n = 0; n < lines.size(); n++) {
                width += (n ? gap : 0) + ink.SmallTextWidth(lines[n].first);
            }
            if (lines.empty()) {
                continue;
            }
            float x = side == 0 ? 10.0f : W - 10.0f - width;
            ink.Box(x - 3, 0, width + 6, kNamesHeight, onlineOpacity.panel);
            if (panels) {
                panels->push_back({static_cast<int>(x) - 3, 0, static_cast<int>(width) + 7, static_cast<int>(kNamesHeight)});
            }
            for (size_t n = 0; n < lines.size(); n++) {
                const bool isStreak = showStreak && !streakBelow && n + 1 == lines.size();
                recomp::text::Color colour = isStreak ? recomp::text::Color{255, 210, 80, 255}
                                                   : lines[n].second ? recomp::text::Color{255, 255, 255, 255}
                                                                     : recomp::text::Color{150, 150, 160, 255};
                colour.a = onlineOpacity.ink;
                ink.SmallText(x, 1, colour, lines[n].first);
                x += ink.SmallTextWidth(lines[n].first) + gap;
            }
        }
        // (the spectators watching, when there are any: at the top right, under the names)
        bool spectatorsShown = false;
        if (notices && !net->Watching() && !waiting && net->SpectatorCount() > 0) {
            const int count = net->SpectatorCount();
            const std::string text = std::to_string(count) + (ink.over ? count == 1 ? " spectator" : " spectators" : count == 1 ? " SPECTATOR" : " SPECTATORS");
            const float width = ink.SmallTextWidth(text) - 1;
            const float x = W - 3 - width, y = strip || !hidden ? fpsY : 1.0f;
            small(x, y, width, 2, {255, 210, 80, 255}, text);
            fpsY = std::max(fpsY, y + kNamesHeight + 1);
            spectatorsShown = true;
        }
        // The network readout (online_stats), at the top right under the score's strip, in the small letters: the ping and
        // its jitter, each machine's players with its input delay, run-ahead and Early frame (and the game's One frame
        // less), and the last second's rollbacks
        if (notices && FeatureOn("online_stats") && !net->Watching() && !waiting) {
            const bool oneFrameLess = FindFeature("one_frame_less") != nullptr;
            std::vector<std::string> lines;
            lines.push_back("PING " + std::to_string(net->Ping()) + " MS  JITTER " + std::to_string(net->Jitter()) + " MS" +
                            (net->Relayed() ? "  RELAY" : ""));
            for (int m = 0; m < net->Machines(); ++m) {
                std::string who;
                for (int person = 0; person < net->People(m); ++person) {
                    who += (person ? "+P" : "P") + std::to_string(net->Player(m, person) + 1);
                }
                const int ahead = net->AheadOf(m), early = net->EarlyOf(m), less = net->OneLessOf(m);
                // (Early frame and One frame less, each player's own; One frame less only in the games that have it)
                lines.push_back(who + (m == net->Local() ? " YOU" : "") + "  DELAY " + std::to_string(net->DelayOf(m)) + "  AHEAD " +
                                (ahead < 0 ? std::string("?") : std::to_string(ahead)) + "  EARLY " +
                                (early < 0 ? "?" : early ? "ON" : "OFF") + (oneFrameLess ? std::string("  1F LESS ") + (less < 0 ? "?" : less ? "ON" : "OFF") : std::string()));
            }
            int count = 0, most = 0;
            net->Rollbacks(count, most);
            lines.push_back("ROLLBACK " + std::to_string(most) + "F  " + std::to_string(count) + "/S");
            float y = strip || !hidden || spectatorsShown ? fpsY : 1.0f;
            float widest = 0;
            for (std::string &line : lines) {
                line = ink.Said(line);
                widest = std::max(widest, ink.SmallTextWidth(line) - 1);
            }
            if (ink.over) { // (one box for all of it)
                ink.Box(W - 5 - widest, y, widest + 4, kNamesHeight * static_cast<float>(lines.size()), onlineOpacity.panel);
            }
            for (const std::string &line : lines) {
                if (ink.over) {
                    ink.SmallText(W - 3 - widest, y + 1, {255, 255, 255, onlineOpacity.ink}, line);
                } else {
                    const float width = ink.SmallTextWidth(line) - 1;
                    small(W - 3 - width, y, width, 2, {255, 255, 255, 255}, line);
                }
                y += kNamesHeight;
            }
            fpsY = std::max(fpsY, y + 1);
        }
        // The chat: its lines at the left, above the super gauges, the newest lowest, and the line being typed under them
        float y = H - 44.0f;
        if (bottomInset || (ink.over && ink.over->Few())) { // (ArcadeRecomp: or letters so large that it would meet the lines in the middle)
            y = std::min(y, static_cast<float>(H - 11 - bottomInset - said));
        }
        // (the letters: the usual, or the small ones, Chat text; a line too long for the picture, 4:3 above all, goes on
        // to the next at a word, its first part highest: they are drawn going up)
        const bool smaller = FeatureValue("online_chat_letters") == 0;
        const float step = smaller ? kNamesHeight + 2 : 12, chatRoom = static_cast<float>(W) - 26;
        const auto widthOf = [&](const std::string &text) { return smaller ? ink.SmallTextWidth(text) : ink.TextWidth(text); };
        auto one = [&](const std::string &text, recomp::text::Color colour) {
            const float width = widthOf(text);
            ink.Box(7, y - 2, width + 6, step, onlineOpacity.panel);
            colour.a = onlineOpacity.ink;
            if (smaller) {
                ink.SmallText(10, y, colour, text);
            } else {
                ink.Text(10, y, colour, text);
            }
            if (panels) {
                panels->push_back({7, static_cast<int>(y) - 2, static_cast<int>(width) + 7, static_cast<int>(step)});
            }
            y -= step;
        };
        auto line = [&](const std::string &text, recomp::text::Color colour) {
            std::vector<std::string> lines;
            std::string rest = text;
            while (widthOf(rest) > chatRoom && rest.size() > 1) {
                size_t cut = rest.size();
                while (cut > 1 && widthOf(rest.substr(0, cut)) > chatRoom) {
                    cut--;
                }
                const size_t space = rest.rfind(' ', cut);
                if (space != std::string::npos && space > cut / 2) {
                    cut = space;
                }
                lines.push_back(rest.substr(0, cut));
                rest = "  " + rest.substr(cut < rest.size() && rest[cut] == ' ' ? cut + 1 : cut); // (set in a little)
            }
            lines.push_back(rest);
            for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
                one(*it, colour);
            }
        };
        // (and under them, what the keys and buttons are: while a line is typed, and for a while as a match begins)
#ifdef __ANDROID__
        const char *open = FeatureOn("keyboard_only") ? "Chat: tap CHAT" : "Chat: tap CHAT (or a gamepad's right stick click)";
        const char *keys = "Enter: send   CHAT or Back: cancel";
#else
        const bool keysOnly = FeatureOn("keyboard_only");
        const char *open = keysOnly || (ink.over && !byPad) ? "Chat: T" : ink.over ? "Chat: click the right stick" : "Chat: T, or a gamepad's right stick click";
        const char *keys = keysOnly ? "Enter: send   Esc: cancel" : "Enter: send   Esc or right stick click: cancel";
#endif
        if (typing) {
            line(keys, {170, 170, 170, 255});
            line("Say: " + typed + ((tick / 20) % 2 ? "_" : " "), {255, 210, 80, 255});
        } else if (tick < chatHintUntil) {
            line(open, {170, 170, 170, 255});
        }
        // (while a line is typed, the last ones said, those gone from the screen too: as Fightcade's chat)
        const std::deque<ChatLine> &shown = typing ? chatHistory : chat;
        for (auto it = shown.rbegin(); it != shown.rend(); ++it) {
            line(it->text, it->own ? recomp::text::Color{170, 200, 255, 255} : recomp::text::Color{255, 255, 255, 255});
        }
        // (the other player's menu open, the game paused for both meanwhile: OnlineSetupScan)
        if (!net->Watching() && net->Players() == 2 && !waiting) {
            const OnlineSetupState pause = OnlineSetupScan(UINT64_MAX);
            const int other = 1 - net->Local();
            if (other == 0 ? pause.hostPaused : pause.otherPaused) {
                const std::string name = net->MachineName(other);
                const std::string who = name.empty() ? (other == 0 ? recomp::Tr("The host") : recomp::Tr("The other player")) : name;
                const std::string text = recomp::i18n::TrFormat("{} is changing their settings", {who});
                const float width = ink.SaidWidth(text);
                const float x = (W - width) / 2 + ink.Beside(16), top = H / 2.0f - 40;
                ink.Note(x - 6, top - 4, width + 12, 16, 235, text);
                ink.SaidText(x, top, {255, 210, 80, 255}, text);
                if (panels) {
                    panels->push_back({static_cast<int>(x) - 6, static_cast<int>(top) - 4, static_cast<int>(width) + 13, 16});
                }
            }
        }
    }
    // The FPS counter (Display): the frames handed to the screen a second (Port::FrameShown), in the small letters
    if (notices && FeatureOn("fps_counter")) {
        char text[16];
        snprintf(text, sizeof(text), "%.0f FPS", fps.rate);
        const float width = ink.SmallTextWidth(text) - 1;
        const float x = W - 3 - width;
        ink.Box(x - 2, fpsY, width + 4, kNamesHeight, onlineOpacity.panel);
        ink.SmallText(x, fpsY + 1, {255, 255, 255, onlineOpacity.ink}, text);
        if (panels) {
            panels->push_back({static_cast<int>(x) - 2, static_cast<int>(fpsY), static_cast<int>(width) + 5, static_cast<int>(kNamesHeight)});
        }
        fpsY += kNamesHeight + 3;
    }
    // The speedrun timer (Display; run_timer.h), under it: white while it counts, yellow stopped with a time to read,
    // grey before it has any. Not one of the notices: a video of a run has its time on it.
    if (TimerOn()) {
        const uint64_t now = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch() / std::chrono::nanoseconds(1));
        const RunTimer::Clock clock = FeatureValue("speedrun_timer") == 2 ? RunTimer::Clock::Game : RunTimer::Clock::Real;
        const std::string text = RunTimer::Text(timer.Hundredths(clock, now, Machine::kFramesPerSecond));
        const float width = ink.TextWidth(text);
        const float x = W - 5 - width;
        recomp::text::Color colour = timer.Running() ? recomp::text::Color{255, 255, 255, 255}
                                     : timer.Clear() ? recomp::text::Color{150, 150, 160, 255}
                                                     : recomp::text::Color{255, 210, 80, 255};
        colour.a = onlineOpacity.ink;
        ink.Box(x - 3, fpsY - 2, width + 6, 12, onlineOpacity.panel);
        ink.Text(x, fpsY, colour, text);
        if (panels) {
            panels->push_back({static_cast<int>(x) - 3, static_cast<int>(fpsY) - 2, static_cast<int>(width) + 7, 12});
        }
    }
    // (online: Esc's question when there is no match to choose for (watching, --net-arcade's wait: whether to stop hosting,
    // the game stopped meanwhile); the port's own, not the readout, which the game's sources set every frame)
    if (net && leaving && !(menu.OnlineOpen() && notices && menu.Compact())) {
        const bool hosting = connecting;
        const char *question = net->Watching() ? "Stop watching?" : hostedFromMenu ? "Leave the match?" : hosting ? "Stop hosting and quit?" : "Leave the match?";
        const char *confirm = hostedFromMenu ? "play alone" : hosting ? "quit" : "leave";
        // (the launcher's look: the keys or the buttons in use, in one box)
        const auto button = [&](recomp::MenuPad::Button which) { return menu.ButtonName(which); };
        const struct {
            std::string text;
            recomp::text::Color colour;
        } lines[] = {{question, {255, 255, 255, 255}},
                     {(ink.over ? button(recomp::MenuPad::Confirm) : std::string("Confirm (A, Enter)")) + ": " + confirm, {255, 130, 120, 255}},
                     {(ink.over ? button(recomp::MenuPad::Back) : std::string("Back (B, Backspace, Esc)")) + ": stay", {255, 255, 255, 255}}};
        float y = H / 2.0f - 30, most = 0;
        for (const auto &line : lines) {
            most = std::max(most, ink.TextWidth(line.text));
        }
        if (ink.over) {
            ink.Note((W - most) / 2 - 8, y - 7, most + 16, 54, 245);
        }
        for (const auto &line : lines) {
            const float width = ink.TextWidth(line.text);
            const float x = ink.over ? (W - most) / 2 : (W - width) / 2;
            if (!ink.over) {
                ink.Fill(x - 6, y - 4, width + 12, 16, {20, 22, 30, 235});
            }
            ink.Text(x, y, line.colour, line.text);
            if (panels) {
                panels->push_back({static_cast<int>(x) - 6, static_cast<int>(y) - 4, static_cast<int>(width) + 13, 16});
            }
            y += ink.over ? 16 : 22;
        }
    }
}

void Port::Readouts(std::vector<uint32_t> &rgba, std::vector<SDL_Rect> *panels, bool words) const {
    std::vector<uint32_t> white;
    Shown(rgba, panels, true, 0xFF000000u, true, true, words);
    Shown(white, nullptr, true, 0xFFFFFFFFu, true, true, words);
    for (size_t n = 0; n < rgba.size(); n++) {
        // (over black, what is left is the readouts' colour times its alpha; over white, that and what they leave)
        const uint32_t black = rgba[n], left = (white[n] & 0xFF) - (black & 0xFF);
        rgba[n] = (black & 0xFFFFFF) | ((255 - std::min<uint32_t>(left, 255)) << 24);
    }
}

int Port::FramedColumns() const {
    const int columns = TheGame().framedColumns && !port::Turned() ? TheGame().framedColumns() : 0;
    return columns > 0 && columns < ShownWidth() && machine->Unpanelled() ? columns : 0;
}

void Port::Framed(std::vector<uint32_t> &pixels, Zoomed &zoomed) {
    const int across = ShownWidth(), columns = FramedColumns();
    constexpr int kBy = 3, kLines = Video::kHeight;
    const int outWidth = columns * kBy, outHeight = kLines * kBy;
    zoomed.width = outWidth;
    zoomed.height = outHeight;
    zoomed.columns = columns;
    // The camera: as close as shows both fighters and what else is kept in (a ball), to kFramedMost of the shape; out to
    // all of the picture's width (above it then, black); eased
    constexpr float kFramedMost = 1.3f, kEase = 0.06f;
    constexpr float kRoomAcross = 0.62f, kRoomTop = 8.0f, kRoomFeet = 14.0f;
    const float least = static_cast<float>(columns) / static_cast<float>(across);
    Game &game = TheGame();
    float wantedSize = least, wantedX = across / 2.0f, wantedY = kLines / 2.0f;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (game.framedFollows && game.framedFollows() && game.focus && game.focus(0, x0, y0) && game.focus(1, x1, y1)) {
        const float roomAcross = game.focusTall * kRoomAcross;
        float left = std::min(x0, x1) - roomAcross, right = std::max(x0, x1) + roomAcross;
        float top = std::min(y0, y1) - (game.focusTall - game.focusLift) - kRoomTop, bottom = std::max(y0, y1) + game.focusLift + kRoomFeet;
        int ax = 0, ay = 0, reach = 0;
        if (game.focusAlso && game.focusAlso(ax, ay, reach)) {
            left = std::min(left, static_cast<float>(ax - reach));
            right = std::max(right, static_cast<float>(ax + reach));
            top = std::min(top, static_cast<float>(ay - reach));
            bottom = std::max(bottom, static_cast<float>(ay + reach));
        }
        wantedSize = std::clamp(std::min(columns / (right - left), kLines / (bottom - top)), least, kFramedMost);
        wantedX = (left + right) / 2;
        wantedY = (top + bottom) / 2;
    }
    FrameCamera &cam = frameCamera;
    if (!cam.settled) {
        cam = {wantedX, wantedY, wantedSize, true};
    }
    cam.size += (wantedSize - cam.size) * kEase;
    cam.x += (wantedX - cam.x) * kEase;
    cam.y += (wantedY - cam.y) * kEase;
    const float viewWidth = columns / cam.size, viewHeight = kLines / cam.size;
    float viewX = viewWidth >= across ? (across - viewWidth) / 2 : std::clamp(cam.x - viewWidth / 2, 0.0f, across - viewWidth);
    // (taller than the picture: the black above, where the panel goes, and as far as there is room the picture raised clear
    // of the panel's bottom lines (the gauges), which would else cover the fighters' feet)
    constexpr float kBelow = 26.0f;
    float viewY = viewHeight >= kLines ? kLines - viewHeight + std::min(kBelow * viewHeight / kLines, viewHeight - kLines)
                                       : std::clamp(cam.y - viewHeight / 2, 0.0f, kLines - viewHeight);

    // The game's picture without its panel, with the boxes the sources draw over the fight (the ball), through the view:
    // each pixel of the frame the nearest of the picture's (tables of which column and row, made once a frame: a frame
    // every sixtieth of a second on a handheld's processor too)
    std::vector<uint32_t> &fight = framedFight;
    fight.assign(machine->Unpanelled(), machine->Unpanelled() + static_cast<size_t>(across) * kLines);
    port::DrawHud(fight.data(), across, kLines, nullptr, port::kHudBoxes, &OverlayOpacity());
    pixels.resize(static_cast<size_t>(outWidth) * outHeight);
    std::vector<int> &columnOf = framedColumnOf;
    columnOf.resize(static_cast<size_t>(outWidth));
    for (int x = 0; x < outWidth; x++) {
        const int column = static_cast<int>(std::floor(viewX + (x + 0.5f) * viewWidth / outWidth));
        columnOf[static_cast<size_t>(x)] = column >= 0 && column < across ? column : -1;
    }
    for (int y = 0; y < outHeight; y++) {
        const int row = static_cast<int>(std::floor(viewY + (y + 0.5f) * viewHeight / outHeight));
        uint32_t *line = &pixels[static_cast<size_t>(y) * outWidth];
        if (row < 0 || row >= kLines) {
            std::fill(line, line + outWidth, 0xFF000000u);
            continue;
        }
        const uint32_t *from = &fight[static_cast<size_t>(row) * across];
        for (int x = 0; x < outWidth; x++) {
            const int column = columnOf[static_cast<size_t>(x)];
            line[x] = column < 0 ? 0xFF000000u : from[column] | 0xFF000000u;
        }
    }
    // Over it, as a picture of the shape's columns shows them: the game's panel (in the middle of the picture, as the
    // board's own), and the readout's text, each of their pixels kBy x kBy of the frame's
    std::vector<uint32_t> &laid = framedLaid;
    laid.assign(static_cast<size_t>(columns) * kLines, 0);
    // Canvas blends onto its destination. Over black and white we can recover how much of each
    // magnified court pixel should show through online text and panels, as Readouts does for the GPU.
    const bool liveOnline = net && !connecting;
    const bool waiting = liveOnline && net->Silent() > 1000;
    if (liveOnline) {
        framedWhite.assign(laid.size(), 0xffffffffu);
    }
    const uint8_t *panel = machine->PanelPixels();
    const uint32_t *picture = machine->Picture();
    const int from = (across - columns) / 2;
    if (panel) {
        for (int y = 0; y < kLines; y++) {
            for (int x = 0; x < columns; x++) {
                const size_t n = static_cast<size_t>(y) * across + x + from;
                if (panel[n]) {
                    const size_t at = static_cast<size_t>(y) * columns + x;
                    laid[at] = picture[n] | 0xff000000u;
                    if (liveOnline) framedWhite[at] = laid[at];
                }
            }
        }
    }
    if (!wordsApart) {
        Written(laid.data(), columns, kLines, nullptr, true, waiting);
        if (liveOnline) Written(framedWhite.data(), columns, kLines, nullptr, true, waiting);
    }
    for (int y = 0; y < kLines; y++) {
        const uint32_t *row = &laid[static_cast<size_t>(y) * columns];
        for (int x = 0; x < columns; x++) {
            if (const uint32_t over = row[x]; over >> 24) {
                const uint32_t white = liveOnline ? framedWhite[static_cast<size_t>(y) * columns + x] : over;
                for (int dy = 0; dy < kBy; dy++) {
                    auto *dst = &pixels[static_cast<size_t>(y * kBy + dy) * outWidth + static_cast<size_t>(x * kBy)];
                    if (white == over) {
                        std::fill_n(dst, kBy, over);
                        continue;
                    }
                    for (int dx = 0; dx < kBy; dx++) {
                        uint32_t color = 0xff000000u;
                        for (unsigned shift = 0; shift < 24; shift += 8) {
                            const unsigned under = (dst[dx] >> shift) & 255;
                            const unsigned dark = (over >> shift) & 255, light = (white >> shift) & 255;
                            color |= ((dark * (255 - under) + light * under + 127) / 255) << shift;
                        }
                        dst[dx] = color;
                    }
                }
            }
        }
    }
}

bool Port::OnlineSkipIntro() {
    if (!FeatureOn("skip_intro") || machine->frame != 0) {
        return false;
    }
    constexpr int kMost = 12000; // (frames: more than any game's own limit, its title.cpp's kSkipMost)
    static const uint16_t nobody[Machine::kMaxPlayers] = {};
    const size_t sound = machine->audio.size();
    const bool drawing = machine->drawing;
    machine->drawing = false;
    // (the first frame is where the game's sources begin the skip: then on while they run it unseen)
    Step(nobody);
    for (int n = 0; n < kMost && FastForward(); n++) {
        Step(nobody);
    }
    machine->drawing = drawing;
    machine->audio.resize(sound);
    return true;
}

bool Port::OnlineUnseen() const {
    return net && !connecting && FastForward();
}

bool Port::Windowed(std::vector<uint32_t> &pixels, Zoomed &zoomed, bool readouts) {
    if (OnlineUnseen()) {
        zoomed.keep.clear();
        zoomed.panel = false;
        Shown(pixels, nullptr, true, 0xFF000000u, true, true, !wordsApart); // (black, the notices over it: Overlays says why)
        return false;
    }
    // (a mode that frames a picture wider than it is shown: its own camera, not the zoom)
    if (FramedColumns() && !readouts) {
        zoomed.keep.clear();
        zoomed.panel = false;
        Framed(pixels, zoomed);
        return false;
    }
    frameCamera.settled = false;
    const int across = ShownWidth();
    // A mode that wants the zoom while it runs (Game::zoomWanted): its choice, and the player's put back after
    {
        static int wantedBefore = 0, choiceBefore = 0;
        const int wanted = TheGame().zoomWanted && Zoom::Possible() ? TheGame().zoomWanted() : 0;
        if (wanted != wantedBefore) {
            if (wantedBefore == 0) {
                choiceBefore = zoom.Choice();
            }
            zoom.Choose(wanted ? wanted : choiceBefore);
            wantedBefore = wanted;
        }
    }
    zoom.Follow(across, Video::kHeight);
    const Menu::Rate rate = menu.GameRate();
    if (rate.frames != saidRate.frames || rate.ticks != saidRate.ticks) {
        saidRate = rate;
        speedTicks = kSpeedTicks;
    } else if (speedTicks > 0) {
        speedTicks--;
    }
    if (shotTicks > 0) {
        shotTicks--;
    }
    // (a scene clip written, or not: said as a screenshot is)
    if (std::string said; scene.TakeSaid(said)) {
        shotSaid = SaidOfScene(said);
        shotTicks = kSpeedTicks;
    }
    zoomed.keep.clear();
    zoomed.panel = false;
    if (!zoom.View(across, Video::kHeight, zoomed.view)) {
        if (readouts) {
            Readouts(pixels, nullptr, !wordsApart);
        } else {
            Shown(pixels, nullptr, false, 0, true, true, !wordsApart);
        }
        return false;
    }
    if (readouts) {
        Readouts(pixels, &zoomed.keep, !wordsApart);
        return true;
    }
    // (the game's own picture above, the one with the readout below)
    // (not where the game's sources put the picture together from other frames: the last frame run is not the one shown)
    const bool apart = zoom.KeepsPanel() && machine->Unpanelled() && machine->PictureWidth() == across && !cps2recomp::PictureMade();
    Shown(pixels, &zoomed.keep, false, 0, !apart, true, !wordsApart);
    const uint32_t *above = machine->Picture();
    static std::vector<uint32_t> unpanelled;
    if (apart) {
        // The panel left where it is (zoom.h, by distance): above, the game's picture without it, with the boxes the game's
        // sources draw over the fight (zoomed with it: hit boxes, a mode's ball); below, of the one with the readout,
        // only the panel's pixels and the readout's panels, the rest clear
        unpanelled.assign(machine->Unpanelled(), machine->Unpanelled() + across * Video::kHeight);
        DrawHud(unpanelled.data(), across, Video::kHeight, nullptr, port::kHudBoxes, &OverlayOpacity());
        above = unpanelled.data();
        const uint8_t *panel = machine->PanelPixels();
        std::vector<uint8_t> kept(pixels.size(), 0);
        for (const SDL_Rect &keep : zoomed.keep) {
            for (int y = std::max(keep.y, 0); y < std::min(keep.y + keep.h, +Video::kHeight); y++) {
                for (int x = std::max(keep.x, 0); x < std::min(keep.x + keep.w, across); x++) {
                    kept[static_cast<size_t>(y) * across + x] = 1;
                }
            }
        }
        for (size_t n = 0; n < pixels.size(); n++) {
            pixels[n] = panel[n] || kept[n] ? pixels[n] | 0xFF000000u : 0;
        }
        zoomed.panel = true;
    }
    pixels.insert(pixels.begin(), above, above + across * Video::kHeight);
    return true;
}

void Port::MenuPicture(std::vector<uint32_t> &pixels, uint32_t &width, uint32_t &height, int wantWidth, int wantHeight) const {
    std::vector<uint32_t> shown;
    Shown(shown, nullptr, false, 0, true, true, !menu.Font());
    const uint32_t across = static_cast<uint32_t>(ShownWidth());
    // (what is written over the game, as over the running game, where its picture is: Words)
    const auto write = [&](uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t lines) {
        if (menu.Font()) {
            arcaderecomp::OverGame over;
            over.Begin(menu.Font(), static_cast<int>(width), static_cast<int>(height), static_cast<float>(x), static_cast<float>(y), static_cast<float>(w),
                       static_cast<float>(h), static_cast<int>(lines), 0, menu.Compact());
            Words(over);
            over.Draw();
            over.Lay(pixels.data());
        }
    };
    const bool want = wantWidth > 0 && wantHeight > 0;
    height = want ? static_cast<uint32_t>(wantHeight) : Video::kHeight * 3;
    width = want ? static_cast<uint32_t>(wantWidth) : height * 4 / 3 * across / Video::kWidth;
    if (const int columns = FramedColumns()) {
        // (a framed picture, Port::Framed: the menu in the shape of its columns, over all of the picture at the bottom of it,
        // as wide as that shape and as much shorter, black above)
        if (!want) {
            width = height * 4 / 3 * static_cast<uint32_t>(columns) / Video::kWidth;
        }
        pixels.assign(static_cast<size_t>(width) * height, 0xFF000000u);
        const uint32_t tall = height * static_cast<uint32_t>(columns) / across;
        for (uint32_t y = 0; y < tall; y++) {
            const uint32_t *from = &shown[static_cast<size_t>(y * Video::kHeight / tall) * across];
            uint32_t *to = &pixels[static_cast<size_t>(height - tall + y) * width];
            for (uint32_t x = 0; x < width; x++) {
                to[x] = from[x * across / width];
            }
        }
        write(0, 0, width, height, Video::kHeight);
        return;
    }
    pixels.resize(static_cast<size_t>(width) * height);
    if (port::Turned()) {
        // (the menu stays as it is, over the picture stood up in its middle at its shape, black beside it)
        std::vector<uint32_t> turned;
        port::TurnPicture(shown.data(), static_cast<int>(across), turned);
        const uint32_t tall = height, wide = static_cast<uint32_t>(std::lround(tall * port::PictureShape(Video::kHeight, static_cast<int>(across), port::Shape::Arcade, 1.0f)));
        const uint32_t left = (width - std::min(wide, width)) / 2;
        std::fill(pixels.begin(), pixels.end(), 0xFF000000u);
        for (uint32_t y = 0; y < tall; y++) {
            const uint32_t *from = &turned[static_cast<size_t>(y * across / tall) * Video::kHeight];
            uint32_t *to = &pixels[static_cast<size_t>(y) * width + left];
            for (uint32_t x = 0; x < wide && left + x < width; x++) {
                to[x] = from[x * Video::kHeight / wide];
            }
        }
        write(left, 0, std::min(wide, width), height, across);
        return;
    }
    for (uint32_t y = 0; y < height; y++) {
        const uint32_t *from = &shown[static_cast<size_t>(y * Video::kHeight / height) * across];
        uint32_t *to = &pixels[static_cast<size_t>(y) * width];
        for (uint32_t x = 0; x < width; x++) {
            to[x] = from[x * across / width];
        }
    }
    write(0, 0, width, height, Video::kHeight);
}

std::string Port::PlayerFolder() const {
    const size_t slash = LastSlash(opt.eepromPath);
    return slash == std::string::npos ? "" : opt.eepromPath.substr(0, slash + 1);
}

// Side art's pictures (side_art.h): side-art/ in the folder the saves are in (beside the program's own folder when
// there is none: a run of the program by itself)
const char *Port::SideArtLines() {
#ifdef GAME_SIDE_ART_LINES
    return GAME_SIDE_ART_LINES;
#else
    return "";
#endif
}
std::string Port::SideArtFolder() const {
    return PlayerFolder() + "side-art";
}

std::string Port::StatePath(int slot) const {
    return PlayerFolder() + "state" + std::to_string(slot) + ".bin";
}

// Where the player is when the game is closed: auto.bin beside the slots, which the launcher's Continue goes back to. (as
// KeepPicture: not a test's run, nor one that went straight back out; not online, a replay or a movie)
void Port::KeepProgress() {
    if (opt.headless || opt.eepromPath.empty() || opt.exportVideo || !opt.moviePlay.empty() || !opt.movieRecord.empty() || opt.rollbackTest ||
        net || opt.online || frame < 600) {
        return;
    }
    std::string error;
    if (!SaveState(PlayerFolder() + "auto.bin", error)) {
        fprintf(stderr, "progress: %s\n", error.c_str());
    }
}

void Port::KeepPicture() {
    // (a run of a few seconds at least, in a window: not a test's, nor a start that went straight back out)
    if (opt.headless || frame < 600) {
        return;
    }
    const int ticks = shotTicks;
    shotTicks = 0;
    shooting = true;
    std::vector<uint32_t> shown;
    Shown(shown);
    shooting = false;
    shotTicks = ticks;
    const std::string path = PlayerFolder() + "picture.png";
    if (!WritePng(path.c_str(), shown.data(), static_cast<uint32_t>(ShownWidth()), Video::kHeight)) {
        fprintf(stderr, "picture: could not write %s\n", path.c_str());
    }
}

bool Port::Screenshot() {
    const std::string folder = PlayerFolder() + "screenshots/";
    SDL_CreateDirectory(folder.c_str());
    char stamp[32] = "";
    const std::time_t now = std::time(nullptr);
    if (const std::tm *local = std::localtime(&now)) {
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H.%M.%S", local);
    }
    // (another in the same second: a number after it)
    std::string name = std::string(GAME_ID " ") + stamp;
    for (int n = 2; std::filesystem::exists(std::filesystem::u8path(folder + name + ".png")); n++) {
        name = std::string(GAME_ID " ") + stamp + " " + std::to_string(n);
    }
    const int ticks = shotTicks;
    shotTicks = 0; // (not the last one's line in this one, nor the recording's)
    shooting = true;
    std::vector<uint32_t> shown;
    Shown(shown);
    shooting = false;
    shotTicks = ticks;
    const std::string path = folder + name + ".png";
    if (!WritePng(path.c_str(), shown.data(), static_cast<uint32_t>(ShownWidth()), Video::kHeight)) {
        fprintf(stderr, "screenshot: could not write %s\n", path.c_str());
        shotSaid = "SCREENSHOT NOT SAVED";
        shotTicks = kSpeedTicks;
        return false;
    }
    fprintf(stderr, "screenshot: %s\n", path.c_str());
    shotSaid = "SCREENSHOT SAVED  screenshots/" + name + ".png";
    if (FeatureOn("export_svg")) {
        // (the same as an SVG: the Game page's SVG pictures too)
        cps2recomp::image_files::Picture picture;
        picture.width = ShownWidth();
        picture.height = Video::kHeight;
        picture.pixels.resize(shown.size());
        for (size_t n = 0; n < shown.size(); n++) {
            picture.pixels[n] = shown[n] | 0xFF000000u;
        }
        double width = 0, height = 0;
        port::SvgSize(picture.width, picture.height, width, height);
        if (cps2recomp::image_files::WriteSvg(folder + name + ".svg", picture, width, height)) {
            shotSaid += " .svg";
        }
    }
    shotTicks = kSpeedTicks;
    return true;
}

// The name a scene's folder is given: the game's and the time, as a screenshot's
static std::string SceneName() {
    char stamp[32] = "";
    const std::time_t now = std::time(nullptr);
    if (const std::tm *local = std::localtime(&now)) {
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H.%M.%S", local);
    }
    return std::string(GAME_ID " ") + stamp;
}

void Port::SaveScene() {
    shotSaid = SaidOfScene(scene.Save(*machine, PlayerFolder() + "exports/scenes/", SceneName()));
    shotTicks = kSpeedTicks;
}

void Port::SceneClip() {
    if (scene.Recording()) {
        scene.StopClip();
        shotSaid = recomp::Tr("SAVING SCENE CLIP...");
    } else {
        static const int kSeconds[] = {3, 5, 10};
        const int seconds = kSeconds[std::clamp(FeatureValue("scene_clip_length"), 0, 2)];
        shotSaid = SaidOfScene(scene.StartClip(PlayerFolder() + "exports/scenes/", SceneName() + " clip", seconds * 60));
    }
    shotTicks = kSpeedTicks;
    menu.recordingClip = scene.Recording();
}

void Port::SceneMenuRows() {
    sceneList = recomp::scenes::List(TextPath(PlayerFolder()) / "exports");
    menu.scenes.clear();
    for (const recomp::scenes::Saved &one : sceneList) {
        char stamp[32] = "", seconds[16] = "";
        if (const std::tm *local = std::localtime(&one.when)) {
            std::strftime(stamp, sizeof(stamp), "%b %d %H:%M", local);
        }
        snprintf(seconds, sizeof(seconds), "%.1f", one.seconds);
        using Saved = recomp::scenes::Saved;
        const std::string what = one.kind == Saved::Clip                           ? recomp::i18n::TrFormat("Clip, {} seconds", {seconds})
                                 : one.kind == Saved::Stage && !one.stage.empty() ? recomp::i18n::TrFormat("Whole stage: {}", {one.stage})
                                                                                   : std::string(recomp::Tr(one.kind == Saved::Stage ? "Whole stage" : "Scene"));
        menu.scenes.push_back({std::string(stamp) + "  " + what, "Opens it in the scene viewer, in your browser. The game waits here."});
    }
    if (sceneList.empty()) {
        menu.scenes.push_back({"No scenes saved yet", "Save scene and Record clip put them here, and the stage viewer's Save whole stage."});
    }
}

void Port::OpenScene(size_t which) {
    if (which >= sceneList.size() || scenePage.valid()) {
        return;
    }
    menu.Note(recomp::Tr("Opening in your browser..."));
    const char *base = SDL_GetBasePath();
    const std::filesystem::path viewer = recomp::scenes::Shipped(base ? TextPath(base) : std::filesystem::path("."), "diorama.html");
    const std::filesystem::path page = TextPath(PlayerFolder()) / "exports" / recomp::scenes::kPageFile;
    scenePage = std::async(std::launch::async, [viewer, page, folder = sceneList[which].folder] {
        ScenePage made{page, ""};
        recomp::scenes::WritePage(viewer, folder, page, made.why);
        return made;
    });
}

bool Port::SceneOpened(std::string &page) {
    if (!scenePage.valid() || scenePage.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return false;
    }
    const ScenePage made = scenePage.get();
    page = PathText(made.page);
    if (!made.why.empty()) {
        fprintf(stderr, "scene viewer: %s\n", made.why.c_str());
        menu.Note(recomp::Tr(made.why));
        return false;
    }
    fprintf(stderr, "scene viewer: %s\n", page.c_str());
    menu.Note(recomp::Tr("Opened in your browser."));
    return true;
}

// The video's size, from the Video page's Video size: so many times the picture's lines (or 1080 lines), in its
// shape as the Display page has it (the whole window's: the board's monitor's); the widest picture the game makes
// (its widescreen), so that a picture as wide as that fills it and a narrower one has black beside it
static void VideoSize(int shown, int &width, int &height) {
    static const int kTimes[] = {3, 2, 4, 0};
    const int choice = std::clamp(FeatureValue("video_size"), 0, 3);
    const int columns = TheGame().widestPicture ? std::clamp(TheGame().widestPicture(), +Video::kWidth, +Video::kMaxWidth) : shown;
    const bool turned = port::Turned();
    const int across = turned ? +Video::kHeight : columns, down = turned ? columns : +Video::kHeight;
    const port::Shape shape = port::DisplayShape() == port::Shape::Fill ? port::Shape::Arcade : port::DisplayShape();
    const int lines = kTimes[choice] ? down * kTimes[choice] : 1080;
    VideoRecorder::SizeFor(port::PictureShape(across, down, shape, 4.0f / 3.0f), lines, width, height);
}

bool Port::StartVideo(const std::string &path) {
    int width = 0, height = 0;
    VideoSize(ShownWidth(), width, height);
    std::string error;
    if (!recorder.Start(path, width, height, Machine::kFramesPerSecond, error)) {
        fprintf(stderr, "video: %s\n", error.c_str());
        return false;
    }
    fprintf(stderr, "video: recording %s (%d x %d)\n", path.c_str(), width, height);
    recorder.SetWaiting(opt.headless || opt.unthrottled); // (not in real time: no picture left out)
    videoFrame = frame;
    videoWords.Forget();
    menu.recordingVideo = true;
    return true;
}

bool Port::StopVideo() {
    if (!recorder.Recording()) {
        return true;
    }
    const std::string path = recorder.Path();
    const double seconds = recorder.Seconds();
    const uint64_t dropped = recorder.Dropped();
    const bool saved = recorder.Stop();
    menu.recordingVideo = false;
    fprintf(stderr, "video: %s %s (%.1f s%s)\n", saved ? "saved" : "not saved", path.c_str(), seconds,
            dropped ? (", " + std::to_string(dropped) + " pictures left out").c_str() : "");
    const size_t slash = LastSlash(path);
    shotSaid = saved ? std::string(recomp::Tr("VIDEO SAVED")) + "  videos/" + (slash == std::string::npos ? path : path.substr(slash + 1))
                     : recomp::Tr("VIDEO NOT SAVED");
    shotTicks = kSpeedTicks;
    return saved;
}

void Port::RecordVideo() {
    if (recorder.Recording()) {
        StopVideo();
        return;
    }
    const std::string folder = PlayerFolder() + "videos/";
    std::error_code ignored;
    std::filesystem::create_directories(std::filesystem::path(std::u8string(folder.begin(), folder.end())), ignored);
    // (named as a screenshot is: the game and the time, a number after it for another in the same second)
    std::string name = SceneName();
    for (int n = 2; std::filesystem::exists(std::filesystem::u8path(folder + name + ".mp4")); n++) {
        name = SceneName() + " " + std::to_string(n);
    }
    if (!StartVideo(folder + name + ".mp4")) {
        shotSaid = recomp::Tr("VIDEO NOT SAVED");
        shotTicks = kSpeedTicks;
    }
}

void Port::VideoFrame(const int16_t *sound, size_t soundFrames, const float *music, size_t musicFrames, int musicRate) {
    if (!recorder.Recording()) {
        return;
    }
    recorder.Sound(sound, soundFrames, QSound::kSampleRate);
    if (music && musicFrames) {
        recorder.Music(music, musicFrames, musicRate);
    }
    const int frames = static_cast<int>(frame - videoFrame);
    if (frames <= 0) {
        return;
    }
    videoFrame = frame;
    Film(recorder, videoWords, frames, !opt.exportVideo); // (exported: the game's alone, Shown's overlays left out)
}

// A picture of the game for a video, with what is written over it: in the launcher's font at the video's own size, where that
// font is (over_game.h), else on the game's picture
void Port::Film(VideoRecorder &video, arcaderecomp::OverGame &over, int frames, bool overlays) {
    static std::vector<uint32_t> pixels, upright;
    if (!overlays) {
        pixels.assign(machine->Picture(), machine->Picture() + ShownWidth() * Video::kHeight);
    } else {
        Shown(pixels, nullptr, false, 0, true, false, !menu.Font());
    }
    const uint32_t *picture = pixels.data();
    int across = ShownWidth(), down = Video::kHeight;
    if (port::Turned()) {
        port::TurnPicture(pixels.data(), across, upright);
        picture = upright.data();
        std::swap(across, down);
    }
    const float shape = port::PictureShape(across, down, port::DisplayShape() == port::Shape::Fill ? port::Shape::Arcade : port::DisplayShape(), 4.0f / 3.0f);
    if (overlays && menu.Font()) {
        int width = 0, height = 0;
        video.Fit(shape, width, height);
        over.Begin(menu.Font(), width, height, 0, 0, static_cast<float>(width), static_cast<float>(height), down);
        Words(over, false);
        if (over.Draw()) {
            const int *used = over.Used();
            auto written = std::make_shared<VideoRecorder::Written>();
            written->x = used[0], written->y = used[1], written->width = used[2] - used[0], written->height = used[3] - used[1];
            for (int y = used[1]; y < used[3]; y++) {
                const uint32_t *row = over.Pixels() + static_cast<size_t>(y) * width;
                written->pixels.insert(written->pixels.end(), row + used[0], row + used[2]);
            }
            video.Write(std::move(written));
        }
    }
    video.Picture(picture, across, down, shape, frames);
}

// The instant replay (port.h, Replay): how many seconds are kept (the Video page's Replay length; 0: none)
static int ReplaySeconds() {
    static const int kSeconds[] = {30, 60, 10, 0};
    return kSeconds[std::clamp(FeatureValue("video_replay"), 0, 3)];
}

void Port::ReplayKeep(const uint16_t *pressed) {
    const int seconds = ReplaySeconds();
    if (seconds == 0 || net) {
        replay.kept.clear();
        replay.inputs.clear();
        return;
    }
    constexpr uint64_t kEvery = 60; // (a state a second)
    if (replay.kept.empty() || frame % kEvery == 0) {
        Replay::Kept kept;
        kept.frame = frame;
        KeepState(kept.state);
        if (replay.kept.empty()) {
            replay.inputs.clear();
            replay.inputsFrom = frame;
        }
        replay.kept.push_back(std::move(kept));
    }
    Replay::Input input;
    memcpy(input.players, pressed, sizeof(input.players));
    input.service = machine->serviceButton;
    input.test = machine->testSwitch;
    replay.inputs.push_back(input);
    // (the oldest kept that is still `seconds` back or less, and the controls from it on)
    const uint64_t span = static_cast<uint64_t>(seconds) * 60;
    while (replay.kept.size() > 1 && frame + 1 - replay.kept[1].frame >= span) {
        replay.kept.pop_front();
    }
    while (!replay.inputs.empty() && replay.inputsFrom < replay.kept.front().frame) {
        replay.inputs.pop_front();
        replay.inputsFrom++;
    }
}

// Rewind and the practice point (port.h, docs/PRACTICE.md): never online, nor for a spectator
bool Port::RewindOn() const {
    return FeatureOn("rewind") && !net && !opt.rollbackTest && !matches.playing; // (a replay has its own: MatchTick)
}
bool Port::PracticeOn() const {
    return FeatureOn("practice_point") && !net && !opt.rollbackTest && !matches.playing;
}

void Port::Said(const char *what) {
    shotSaid = recomp::Tr(what);
    shotTicks = kSpeedTicks;
}

void Port::RewindKeep(const uint16_t *pressed) {
    if (!RewindOn()) {
        if (!rewind.ring.Empty()) {
            rewind.ring.Clear();
        }
        return;
    }
    if (frame % kRewindEvery != 0 && !rewind.ring.Empty()) {
        return;
    }
    StateRing::Input input;
    memcpy(input.players, pressed, sizeof(input.players));
    input.service = machine->serviceButton;
    input.test = machine->testSwitch;
    const auto began = std::chrono::steady_clock::now();
    std::vector<uint8_t> state;
    KeepState(state);
    rewind.ring.Push(frame, input, std::move(state), kRewindMost, kRewindMostBytes);
    // (tests: CPS2RECOMP_REWIND_LOG, what it costs: every 10 seconds, the states kept, their memory, the last keep's time)
    if (static const bool log = getenv("CPS2RECOMP_REWIND_LOG") != nullptr; log && frame % 600 == 0) {
        fprintf(stderr, "rewind: frame %llu, %zu states, %.1f MB, keeping took %.3f ms\n", static_cast<unsigned long long>(frame),
                rewind.ring.Size(), rewind.ring.Bytes() / 1048576.0,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count());
    }
}

// The newest kept state put back and its frame run again with its controls (drawn, not heard), so the picture is
// the frame after it; the frame count goes back with it. What came after it is gone: the instant replay's states and
// controls (kept again from here), and the practice attempt's controls past here.
bool Port::RewindTick() {
    StateRing::Kept kept;
    if (!rewind.ring.Pop(kept)) {
        Said("NO FURTHER BACK");
        return false;
    }
    SaveScores(true);
    PutBackState(kept.state);
    ScoresPutOver();
    machine->serviceButton = kept.input.service;
    machine->testSwitch = kept.input.test;
    const size_t sound = machine->audio.size();
    Step(kept.input.players);
    machine->audio.resize(sound);
    frame = kept.frame + 1;
    replay.kept.clear();
    replay.inputs.clear();
    if (!practice.state.empty()) {
        if (frame <= practice.frame) {
            practice.attempt.clear();
        } else if (practice.attempt.size() > frame - practice.frame) {
            practice.attempt.resize(static_cast<size_t>(frame - practice.frame));
        }
        practice.replaying = false;
    }
    return true;
}

void Port::PracticeSet() {
    if (!PracticeOn()) {
        return;
    }
    KeepState(practice.state);
    practice.frame = frame;
    practice.attempt.clear();
    practice.last.clear();
    practice.replaying = false;
    Said("PRACTICE POINT SET");
}

bool Port::PracticeBack() {
    if (!PracticeOn() || practice.state.empty()) {
        return false;
    }
    SaveScores(true);
    PutBackState(practice.state);
    ScoresPutOver();
    frame = practice.frame;
    if (!practice.attempt.empty()) {
        practice.last = std::move(practice.attempt);
    }
    practice.attempt.clear();
    practice.replaying = false;
    rewind.ring.DropFrom(frame);
    replay.kept.clear();
    replay.inputs.clear();
    Said("BACK TO THE PRACTICE POINT");
    return true;
}

bool Port::PracticeReplay() {
    if (!PracticeOn() || practice.state.empty()) {
        return false;
    }
    if (!practice.replaying) {
        practice.replay = !practice.attempt.empty() ? practice.attempt : practice.last;
    }
    if (practice.replay.empty()) {
        Said("NOTHING TO REPLAY YET");
        return true;
    }
    SaveScores(true);
    PutBackState(practice.state);
    ScoresPutOver();
    frame = practice.frame;
    practice.last = practice.replay;
    practice.attempt.clear();
    practice.replaying = true;
    practice.replayAt = 0;
    memcpy(practice.heldAtReplay, pad, sizeof(practice.heldAtReplay));
    rewind.ring.DropFrom(frame);
    replay.kept.clear();
    replay.inputs.clear();
    Said("REPLAY: A BUTTON TAKES OVER");
    return true;
}

void Port::PracticeInput(uint16_t *pressed) {
    if (practice.state.empty()) {
        return;
    }
    if (!PracticeOn()) {
        practice = {};
        return;
    }
    if (practice.replaying) {
        // (a button pressed that was not held when the replay began: the player's again from here)
        bool taken = practice.replayAt >= practice.replay.size();
        for (int p = 0; p < Machine::kMaxPlayers && !taken; p++) {
            taken = (pad[p] & ~practice.heldAtReplay[p]) != 0;
        }
        for (int p = 0; p < Machine::kMaxPlayers; p++) {
            practice.heldAtReplay[p] &= pad[p]; // (let go, and pressed again, it counts)
        }
        if (taken) {
            practice.replaying = false;
        } else {
            const StateRing::Input &input = practice.replay[practice.replayAt++];
            memcpy(pressed, input.players, sizeof(input.players));
            machine->serviceButton = input.service;
            machine->testSwitch = input.test;
        }
    }
    constexpr size_t kMostFrames = 60 * 60 * 10; // (ten minutes of controls)
    if (practice.attempt.size() < kMostFrames) {
        StateRing::Input input;
        memcpy(input.players, pressed, sizeof(input.players));
        input.service = machine->serviceButton;
        input.test = machine->testSwitch;
        practice.attempt.push_back(input);
    }
}

void Port::SaveReplay() {
    if (replay.making) {
        shotSaid = recomp::Tr("A REPLAY IS STILL BEING SAVED");
        shotTicks = kSpeedTicks;
        return;
    }
    if (replay.kept.empty() || replay.inputs.size() < 2) {
        shotSaid = recomp::Tr(ReplaySeconds() ? "NOTHING TO REPLAY YET" : "REPLAY LENGTH IS OFF");
        shotTicks = kSpeedTicks;
        return;
    }
    const std::string folder = PlayerFolder() + "videos/";
    std::error_code ignored;
    std::filesystem::create_directories(std::filesystem::path(std::u8string(folder.begin(), folder.end())), ignored);
    std::string name = SceneName() + " replay";
    for (int n = 2; std::filesystem::exists(std::filesystem::u8path(folder + name + ".mp4")); n++) {
        name = SceneName() + " replay " + std::to_string(n);
    }
    int width = 0, height = 0;
    VideoSize(ShownWidth(), width, height);
    std::string error;
    if (!replay.recorder.Start(folder + name + ".mp4", width, height, Machine::kFramesPerSecond, error)) {
        fprintf(stderr, "replay: %s\n", error.c_str());
        shotSaid = recomp::Tr("REPLAY NOT SAVED");
        shotTicks = kSpeedTicks;
        return;
    }
    replay.from = replay.kept;
    replay.made.assign(replay.inputs.begin(), replay.inputs.end());
    replay.madeFrom = replay.inputsFrom;
    replay.at = replay.from.front().frame;
    replay.end = replay.madeFrom + replay.made.size();
    replay.state = std::move(replay.from.front().state);
    replay.from.pop_front();
    replay.making = true;
    replay.words.Forget();
    fprintf(stderr, "replay: %s, frames %llu to %llu (%zu bytes a state)\n", (folder + name + ".mp4").c_str(),
            static_cast<unsigned long long>(replay.at), static_cast<unsigned long long>(replay.end), replay.state.size());
    shotSaid = recomp::Tr("SAVING REPLAY...");
    shotTicks = 1 << 30; // (until it is saved)
}

void Port::ReplayMake() {
    if (!replay.making || replay.recorder.Busy()) {
        return;
    }
    // A few of its frames, while the encoder keeps up (and no more than a few milliseconds of this tick's time), with
    // the replay's machine and game in place of the port's, which are put back as they were: their state, and what a
    // state does not hold (the picture, the controls, the video's switches), as for a spare (runtime/spare.h)
    const auto began = std::chrono::steady_clock::now();
    static std::vector<uint8_t> live;
    KeepState(live);
    uint16_t held[Machine::kMaxPlayers];
    memcpy(held, machine->players, sizeof(held));
    const bool service = machine->serviceButton, testOn = machine->testSwitch;
    const auto hide = machine->video.hideObject;
    const unsigned layers = machine->video.layerMask, markLayers = machine->video.markLayers;
    const bool mark = machine->video.markObjects;
    const auto wide = machine->video.wide;
    const size_t sound = machine->audio.size();
    const size_t pixels = static_cast<size_t>(Video::kMaxWidth) * Video::kHeight;
    static std::vector<uint32_t> picture;
    picture.assign(machine->Picture(), machine->Picture() + pixels);
    SetRunningAhead(true); // (as run-ahead's frames: no records counted, no loading's resets: runtime/game.h)
    PutBackState(replay.state);
    NativeVideo::inSpare = true; // (not the picture shown: video/native.h, ShownFrame)
    for (int n = 0; n < 8 && replay.at < replay.end && !replay.recorder.Busy(); n++) {
        if (!replay.from.empty() && replay.from.front().frame == replay.at) {
            PutBackState(replay.from.front().state); // (as it was then: what ran differently goes no further)
            replay.from.pop_front();
        }
        const Replay::Input &input = replay.made[replay.at - replay.madeFrom];
        machine->serviceButton = input.service;
        machine->testSwitch = input.test;
        const size_t before = machine->audio.size();
        Step(input.players);
        replay.at++;
        replay.recorder.Sound(machine->audio.data() + before, (machine->audio.size() - before) / 2, QSound::kSampleRate);
        machine->audio.resize(before);
        Film(replay.recorder, replay.words, 1, true);
        if (std::chrono::steady_clock::now() - began > std::chrono::milliseconds(4)) {
            break;
        }
    }
    NativeVideo::inSpare = false;
    KeepState(replay.state);
    PutBackState(live);
    SetRunningAhead(false);
    memcpy(machine->Picture(), picture.data(), pixels * sizeof(uint32_t));
    memcpy(machine->players, held, sizeof(held));
    machine->serviceButton = service;
    machine->testSwitch = testOn;
    machine->video.hideObject = hide;
    machine->video.layerMask = layers;
    machine->video.markLayers = markLayers;
    machine->video.markObjects = mark;
    machine->video.wide = wide;
    machine->audio.resize(sound);
    MarkPictureMade(); // (the window draws the CPU's picture, the port's, this tick: gpu_picture.h)
    if (replay.at < replay.end) {
        return;
    }
    const std::string path = replay.recorder.Path();
    const double seconds = replay.recorder.Seconds();
    const bool saved = replay.recorder.Stop();
    replay.making = false;
    replay.from.clear();
    replay.made.clear();
    replay.state.clear();
    fprintf(stderr, "replay: %s %s (%.1f s)\n", saved ? "saved" : "not saved", path.c_str(), seconds);
    const size_t slash = LastSlash(path);
    shotSaid = saved ? std::string(recomp::Tr("REPLAY SAVED")) + "  videos/" + (slash == std::string::npos ? path : path.substr(slash + 1))
                     : recomp::Tr("REPLAY NOT SAVED");
    shotTicks = kSpeedTicks;
}

void Port::StageSweepFrame() {
    switch (modes::StageSweep()) {
    case modes::Sweep::None: break;
    case modes::Sweep::Settling:
        if (!stageStitch.Begun()) {
            stageStitch.Begin(modes::SweepCamera());
            shotSaid = recomp::Tr("SAVING WHOLE STAGE...");
            shotTicks = 1 << 30; // (until it is saved)
        }
        break;
    case modes::Sweep::Across: stageStitch.Add(*machine, modes::SweepCamera()); break;
    case modes::Sweep::Done: {
        const std::string stage = modes::SweepStageName();
        std::string name = std::string(GAME_ID " ") + stage;
        for (char &c : name) {
            if (strchr("/\\:*?\"<>|", c)) {
                c = ' ';
            }
        }
        stageStitch.svg = FeatureOn("export_svg"); // (stage.svg too: the Game page's SVG pictures too)
        port::SvgSize(1, 1, stageStitch.svgPixelWidth, stageStitch.svgPixelHeight);
        if (!scene.WriteStage(std::move(stageStitch), PlayerFolder() + "exports/stages/", name, stage)) {
            shotSaid = recomp::Tr("A STAGE IS STILL BEING SAVED");
            shotTicks = kSpeedTicks;
        }
        stageStitch = StageStitch();
        modes::EndStageSweep();
        break;
    }
    case modes::Sweep::Refused: {
        // (a stage begun and ended under it: a state loaded, the viewer left; or Infinite chosen)
        const bool begun = stageStitch.Begun();
        stageStitch.End();
        shotSaid = recomp::Tr(begun ? "WHOLE STAGE NOT SAVED" : "CHOOSE A STAGE (NOT INFINITE) TO SAVE");
        shotTicks = kSpeedTicks;
        modes::EndStageSweep();
        break;
    }
    }
}

bool Port::SaveState(const std::string &path, std::string &error) {
    std::vector<uint8_t> data;
    Archive ar(data, true);
    ar.Mark(0x43505332);
    uint32_t version = kStateVersion;
    ar.Pod(version);
    machine->Serialize(ar);
    if (TheGame().state) {
        TheGame().state(ar);
    }
    CloseState(data);
    if (!WriteWhole(path, data.data(), data.size())) {
        error = "cannot write " + path;
        return false;
    }
    return true;
}

// The kept ranking (runtime/score_table.h): when chosen (Keep the ranking), in the player's own play only (not online, a
// match replay, a movie, a test of rollback or a replay made into a video)
bool Port::ScoresOn() const {
    return !scoresPath.empty() && FeatureOn("keep_scores") && !net && !opt.rollbackTest && opt.moviePlay.empty() && opt.movieRecord.empty() &&
           !matches.playing && !opt.exportVideo;
}

// ... and a score made now is the board's own game's: no cheat on (the hit boxes, only drawn, change nothing), not in a
// training session or a mode of the port's (a shooting game's Score attack is the board's own game, and kept)
bool Port::ScoresFair() const {
    for (const Feature &feature : TheGame().features) {
        if (!strcmp(feature.category, "Cheats") && !strstr(feature.name, "hitboxes") && FeatureValue(feature.name) > 0) {
            return false;
        }
    }
    if (TheGame().inTraining && TheGame().inTraining()) {
        return false;
    }
    if (shmup::AnyMode() && !shmup::ScoreAttack()) {
        return false;
    }
    return !beat::AttractMode() && !beat::StageViewer() && !beat::ModelViewer() && !modes::AttractMode() && !modes::StageViewer() &&
           !session::InSession() && !court::On() && !BattleMode();
}

void Port::SaveScores(bool atEnd) {
    if (!scores.Any() || !ScoresOn() || !scores.Look(atEnd)) {
        return;
    }
    const std::vector<uint8_t> data = scores.File();
    WriteWhole(scoresPath, data.data(), data.size());
}

void Port::ScoresPutOver() {
    if (scores.Any() && ScoresOn()) {
        scores.PutOver();
    }
}

bool Port::LoadState(const std::string &path, std::string &error) {
    EarlySettle();
    std::vector<uint8_t> data;
    if (!ReadFile(path, data)) {
        error = "cannot read " + path;
        return false;
    }
    if (!OpenState(data)) {
        error = path + " is damaged";
        return false;
    }
    Archive ar(data, false);
    ar.Mark(0x43505332);
    uint32_t version = 0;
    ar.Pod(version);
    const bool known = version >= 5 && version <= kStateVersion;
    ar.version = version;
    if (ar.Ok() && known) {
        std::vector<uint8_t> previous;
        KeepState(previous);
        SaveScores(true);
        machine->Serialize(ar);
        if (ar.Ok() && TheGame().state) {
            TheGame().state(ar);
        }
        if (ar.Ok() && ar.AtEnd()) {
            ScoresPutOver();
            return true;
        }
        PutBackState(previous);
    }
    error = path + " is not a state this build wrote";
    return false;
}

// --music-test: each piece of the game's music (machine/soundtrack.h) on the board in turn, opt.musicTest frames each,
// and how long it made a sound for: a song that ends of itself is quiet well before the next (a fanfare, a game over)
void Port::MusicTest() {
    uint8_t *shared = machine->soundRam;
    const std::vector<uint16_t> &songs = machine->soundtrack.MusicSongs();
    // (the sound made since the last frame: when it was last heard)
    int64_t loudest = 0;
    for (size_t n = 0; n < machine->audio.size(); n++) {
        loudest = std::max<int64_t>(loudest, std::abs(static_cast<int>(machine->audio[n])));
    }
    if (loudest > 64 && musicTestAt) {
        musicTestHeard = machine->frame;
    }
    if (shared[0xFFD] != 0x88 || shared[0xFFF] != 0xFF || machine->frame < 600 || shared[0x00F] != 0xFF ||
        (musicTestAt && machine->frame - musicTestAt < opt.musicTest)) {
        return;
    }
    if (musicTestAt) {
        const uint16_t song = songs[musicTestIndex - 1];
        const uint64_t heard = musicTestHeard >= musicTestAt ? musicTestHeard - musicTestAt : 0;
        printf("music %02X: sound for %.1f s of %.1f%s\n", song, heard / Machine::kFramesPerSecond, opt.musicTest / Machine::kFramesPerSecond,
               heard + 120 < opt.musicTest ? " (ends)" : "");
        fflush(stdout);
    }
    if (musicTestIndex >= songs.size()) {
        quit = true;
        return;
    }
    const uint16_t song = songs[musicTestIndex++];
    uint8_t command[16] = {static_cast<uint8_t>(song >> 8), static_cast<uint8_t>(song), 0, 0, 0, 0, 0, 0x10};
    memcpy(shared, command, 15);
    shared[0x00F] = 0;
    musicTestAt = machine->frame;
    musicTestHeard = 0;
}

// --sound-test: once the game has the sound side going, a command every so many frames in place of whatever
// the game sends: each song in turn with made-up placing, and now and then one of the other commands with
// made-up numbers. For --sound check: far more of the driver than a game's play reaches.
void Port::SoundTest() {
    uint8_t *shared = machine->soundRam;
    machine->monoForTest = opt.soundTest % 4 == 0; // (every fourth seed)
    // (not at once: the sound program takes the game's stereo setting in its first interrupts)
    if (shared[0xFFD] != 0x88 || shared[0xFFF] != 0xFF || machine->frame < 400 || machine->frame % opt.soundTestEvery ||
        shared[0x00F] != 0xFF) {
        return;
    }
    auto random = [&]() {
        soundTestState = soundTestState * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>(soundTestState >> 33);
    };
    if (!soundTestState) {
        soundTestState = opt.soundTest;
        // Songs of the kinds this game's sound ROM may have none of, made up and put in the ROM's empty end
        // under song numbers the game does not use: single samples, ADPCM samples, and sequences with the
        // commands sequences seldom have (the driver's layout: sound/driver.cpp)
        std::vector<uint8_t> &rom = roms.soundProgram;
        const uint32_t table = static_cast<uint32_t>(rom[0x3FE0] | (rom[0x3FE1] << 8));
        const unsigned songs = static_cast<unsigned>((rom[table] << 8) | rom[table + 1]);
        uint32_t at = 0x30000;
        unsigned slot = 0;
        auto add = [&](const std::vector<uint8_t> &song) {
            for (; slot < songs; slot++) {
                uint8_t *entry = &rom[table + 5 + slot * 4];
                if (!(entry[0] | entry[1] | entry[2]) && at + song.size() <= rom.size()) {
                    entry[0] = static_cast<uint8_t>(at >> 16), entry[1] = static_cast<uint8_t>(at >> 8), entry[2] = static_cast<uint8_t>(at);
                    memcpy(&rom[at], song.data(), song.size());
                    at += static_cast<uint32_t>(song.size());
                    slot++;
                    return;
                }
            }
        };
        auto byte = [&](uint32_t range) {
            return static_cast<uint8_t>(random() % range);
        };
        auto track = [&](bool music) {
            std::vector<uint8_t> t = {0xC1, 0x01, byte(256), 0xC2, 0x00, 0xC4, byte(60), 0xC6, static_cast<uint8_t>(0x40 + byte(0x40)),
                                      0xC8, static_cast<uint8_t>(0x40 + byte(0x40)), 0xDE, byte(256), 0xDF, byte(256), 0xDF, byte(256),
                                      0xDC, byte(256), 0xDD, byte(256), 0xDD, byte(256), 0xC3, byte(256), 0xE1, byte(128), 0xC5, byte(128),
                                      0xE2, byte(128), 0xE0, byte(2), 0xE3, byte(0x30), 0xC9, byte(128), 0xE6, byte(128)};
            if (music) {
                t.insert(t.end(), {0xC7, byte(128)});
            }
            auto note = [&](bool tied) {
                t.insert(t.end(), {static_cast<uint8_t>(0x80 + byte(0x40)), static_cast<uint8_t>(0x24 + byte(0x30) + (tied ? 0x80 : 0))});
                if (byte(4) == 0) {
                    t.push_back(static_cast<uint8_t>(0x81 + byte(3)));
                }
                t.push_back(byte(128));
                if (byte(5) == 0) {
                    t.push_back(1);
                }
                t.push_back(static_cast<uint8_t>(1 + byte(60)));
            };
            auto jumpTo = [&](size_t operand, size_t target) {
                const int offset = static_cast<int>(target) - static_cast<int>(operand + 2);
                t[operand] = static_cast<uint8_t>(offset >> 8), t[operand + 1] = static_cast<uint8_t>(offset);
            };
            t.insert(t.end(), {0xC0, 0xD3});
            note(false);
            const size_t out = t.size() + 1;
            t.insert(t.end(), {0xDB, 0, 0});
            note(true);
            note(false);
            t.insert(t.end(), {0xD7, static_cast<uint8_t>(byte(4))});
            if (t.back() == 0) {
                t.back() = 2;
            }
            jumpTo(out, t.size());
            const size_t second = t.size() + 1;
            t.insert(t.end(), {0xCD, 0, 0, 0xCB});
            note(false);
            t.push_back(0xCA);
            jumpTo(second, t.size());
            note(false);
            const size_t end = t.size() + 1;
            t.insert(t.end(), {0xCC, 0, 0});
            note(false);
            jumpTo(end, t.size());
            t.insert(t.end(), {0xCB, 0xFF});
            return t;
        };
        // (and of the first table's instruments, some whose notes start again after a sound effect and take
        // the game's pitch shift, and some that are silent once they have decayed)
        const uint32_t instruments = static_cast<uint32_t>(rom[0x3FE4] | (rom[0x3FE5] << 8));
        for (unsigned n = 40; n < 60; n++) {
            if (n < 50) {
                rom[instruments + n * 8 + 5] = 0;
            } else {
                rom[instruments + n * 8 + 1] |= 0x80;
            }
        }
        for (int n = 0; n < 150; n++) {
            const uint32_t kind = random() % 5;
            if (kind < 2) {
                const bool instrument = random() % 2;
                add({static_cast<uint8_t>(0x80 + byte(16)), static_cast<uint8_t>(byte(0x20) | (byte(6) ? 0 : 0x80)), 0,
                     static_cast<uint8_t>(1 + byte(120)), 0, byte(100), byte(128), static_cast<uint8_t>(instrument ? 0x80 + byte(2) : 0),
                     byte(60), static_cast<uint8_t>(0x30 + byte(0x30)), byte(256)});
            } else if (kind == 2) {
                add({static_cast<uint8_t>(0x90 + byte(3)), static_cast<uint8_t>(byte(0x20) | (byte(4) ? 0 : 0x80)), byte(128), 0, byte(60)});
            } else {
                const bool music = kind == 4 && random() % 3 == 0;
                std::vector<uint8_t> song(33, 0);
                song[0] = music ? 0 : static_cast<uint8_t>(1 + byte(0x30));
                for (unsigned voice = 0; voice < 16; voice++) {
                    if (random() % 4 == 0) {
                        song[1 + voice * 2] = static_cast<uint8_t>(song.size() >> 8), song[2 + voice * 2] = static_cast<uint8_t>(song.size());
                        const std::vector<uint8_t> t = track(music);
                        song.insert(song.end(), t.begin(), t.end());
                    }
                }
                add(song);
            }
        }
    }
    uint8_t command[16] = {};
    const uint32_t pick = random() % 16;
    if (pick < 11) {
        command[0] = static_cast<uint8_t>(soundTestSong >> 8);
        command[1] = static_cast<uint8_t>(soundTestSong);
        soundTestSong++;
        command[6] = static_cast<uint8_t>(random() % 3 ? random() % 8 : 0);
        command[7] = static_cast<uint8_t>(random() % 0x24);
        command[8] = static_cast<uint8_t>(random() % 0x24);
        command[9] = static_cast<uint8_t>(random() % 3);
        command[10] = static_cast<uint8_t>(random());
        command[11] = static_cast<uint8_t>(random() % 3);
        command[12] = static_cast<uint8_t>(random());
    } else {
        static const uint8_t others[] = {0, 1, 2, 2, 3, 4, 5, 6, 7, 6, 7, 8, 9, 12, 13, 12, 13, 8, 9};
        command[0] = 0xFF;
        command[1] = others[random() % sizeof(others)];
        command[2] = static_cast<uint8_t>(random());
        command[3] = static_cast<uint8_t>(random() % 2 ? 0xFF : random() % 4);
        command[4] = static_cast<uint8_t>(command[1] == 2 ? random() % 16 : command[1] == 4 ? random() % 3 : random());
    }
    memcpy(shared, command, 15);
    shared[0x00F] = 0;
}

void Port::KeepState(std::vector<uint8_t> &data) {
    data.clear();
    Archive ar(data, true);
    machine->Serialize(ar);
    if (TheGame().state) {
        TheGame().state(ar);
    }
    ar.Pod(onlineReselect);
}

void Port::PutBackState(const std::vector<uint8_t> &data) {
    std::vector<uint8_t> &from = const_cast<std::vector<uint8_t> &>(data); // (an Archive that reads does not change it)
    Archive ar(from, false);
    machine->Serialize(ar);
    if (TheGame().state) {
        TheGame().state(ar);
    }
    ar.Pod(onlineReselect);
}

void Port::Step(const uint16_t *players) {
    const uint64_t boardFrom = NowNs();
    memcpy(machine->players, players, sizeof(machine->players));
    if (onlineReselect.boot >= 0) {
        OnlineReselectBoot();
    }
    ApplyBoardOptions(*machine);
    ApplyCheats();
    if (TheGame().beforeFrame) {
        TheGame().beforeFrame(*machine);
    }
    // (the zoom by distance leaves the game's panel where it is: the frame drawn with it apart, zoom.h)
    machine->panel = zoom.KeepsPanel() || (TheGame().framedColumns && TheGame().framedColumns() > 0)
                         ? Machine::Panel{TheGame().panel, TheGame().panelLayers}
                         : Machine::Panel{};
    if (scores.Any() && ScoresOn()) {
        scores.BeforeFrame(); // (the kept ranking in place of the one the game has just made: runtime/score_table.h)
    }
    LookBeside();
    machine->RunFrame();
    if (beside::Wanted()) {
        beside::FrameRan(*machine);
    }
    // (for tests, CPS2RECOMP_COURT_LOG=1: where the Ball battle is looked at through a frame (Port::Framed: the 4:3 picture of a
    // wider court), the picture it is made from, the one without the panel, must have the fighters in it: how many pixels it
    // differs in from the game's own picture, but for the panel's pixels; tools/check_online.sh)
    if (static const bool log = getenv("CPS2RECOMP_COURT_LOG") != nullptr; log && cps2recomp::court::Playing() && machine->Unpanelled() && frame % 6 == 0) {
        const uint32_t *apart = machine->Unpanelled(), *whole = machine->Picture();
        const uint8_t *panel = machine->PanelPixels();
        int differ = 0;
        const size_t size = static_cast<size_t>(ShownWidth()) * Video::kHeight;
        for (size_t n = 0; n < size; n++) {
            differ += !(panel && panel[n]) && ((apart[n] ^ whole[n]) & 0xFFFFFF) != 0;
        }
        fprintf(stderr, "court framed picture differs in %d pixels from the game's\n", differ);
    }
    if (opt.musicTest) {
        MusicTest();
    }
    if (opt.soundTest) {
        SoundTest();
    }
    if (TheGame().frame) {
        TheGame().frame(*machine);
    }
    boardTime.ns += NowNs() - boardFrom; // (run-ahead's Auto: every frame run, a rollback's too: AutoAheadFrame)
    boardTime.count++;
}

// The copy of a frame (runtime/beside.h): run from the machine as it is, unseen and unheard, as run-ahead's frames are; then
// the machine and the game's sources are put back. Its CPU is twice as fast: it has more objects to work out than the
// board's, and must have its list ready in the same frame.
void Port::LookBeside() {
    // (a machine without the time goes on without: a copy takes as long as the frame itself. Three seconds of copies too slow
    // and there are none for half a minute, then a minute; after that no more)
    static struct {
        uint64_t ns = 0, until = 0;
        int copies = 0, slow = 0;
    } pace;
    const bool looks = beside::Wanted() && machine->video.wide.side > 0 && !machine->HasExtra() && tick >= pace.until;
    machine->video.fuller = looks ? beside::Fuller : nullptr;
    if (!looks || !(machine->drawing || soonShown)) {
        return;
    }
    const uint64_t began = NowNs();
    static std::vector<uint8_t> kept;
    KeepState(kept);
    const size_t sound = machine->audio.size();
    uint16_t held[Machine::kMaxPlayers];
    memcpy(held, machine->players, sizeof(held));
    const bool drawing = machine->drawing, inSpare = NativeVideo::inSpare, keepLast = NativeVideo::keepLastFrame, ahead = RunningAhead();
    const int speed = machine->cpuSpeed;
    SetRunningAhead(true);
    NativeVideo::inSpare = true; // (not the picture shown: video/native.h, ShownFrame)
    machine->drawing = false;
    machine->cpuSpeed = 2 * speed;
    beside::Start(*machine);
    machine->RunFrame();
    beside::Done(*machine);
    machine->cpuSpeed = speed;
    machine->drawing = drawing;
    NativeVideo::keepLastFrame = true; // (the frame shown is still the last one drawn)
    PutBackState(kept);
    NativeVideo::keepLastFrame = keepLast;
    NativeVideo::inSpare = inSpare;
    SetRunningAhead(ahead);
    machine->audio.resize(sound);
    memcpy(machine->players, held, sizeof(held));
    pace.ns += NowNs() - began;
    if (++pace.copies == 180) {
        static const double test = getenv("CPS2RECOMP_BESIDE_MOST") ? atof(getenv("CPS2RECOMP_BESIDE_MOST")) : 0;
        const double each = static_cast<double>(pace.ns) / 180e6, most = test > 0 ? test : net ? 3.5 : 6; // (online a frame may be run several times)
        if (each > most && (!opt.headless || test > 0)) {
            pace.slow++;
            pace.until = pace.slow < 3 ? tick + 1800ull * static_cast<uint64_t>(pace.slow) : ~0ull;
            fprintf(stderr, "beside: %.1f ms for a copy of a frame is too slow (%d)\n", each, pace.slow);
        }
        pace.ns = 0;
        pace.copies = 0;
    }
}

// Early frame (early_frame.h, Port::Early). Not where run-ahead may not be (other machines' states there are not kept), nor
// with controls that are not the player's as held
bool Port::EarlyMay() const {
    return RunsAheadMay() && !FeatureValue("rapid_fire") && !practice.replaying && !matches.playing && !opt.rollbackTest;
}

bool Port::EarlyAmend(const uint16_t *held) {
    if (!early.pending) {
        return false;
    }
    uint16_t players[Machine::kMaxPlayers];
    for (int p = 0; p < Machine::kMaxPlayers; p++) {
        players[p] = EarlyAmended(early.before[p], early.read[p], held[p]);
    }
    if (!memcmp(players, early.read, sizeof(players))) {
        return false;
    }
    memcpy(early.read, players, sizeof(players));
    early.again++;
    const size_t sound = machine->audio.size(); // (the frame's has been made, and heard)
    if (net) {
        net->Amend(*this, players);
        machine->audio.resize(sound);
        return true;
    }
    const uint64_t at = frame - 1;
    if (!opt.movieRecord.empty()) {
        std::copy(std::begin(players), std::end(players), recMovie.changes[at].begin());
        memcpy(lastRecorded, players, sizeof(players));
    }
    if (practice.attempt.size() > early.attempt) {
        memcpy(practice.attempt.back().players, players, sizeof(players));
    }
    if (!replay.inputs.empty()) {
        memcpy(replay.inputs.back().players, players, sizeof(players));
    }
    rewind.ring.SetNewestInput(at, players);
    PutBackState(early.state);
    Step(players);
    machine->audio.resize(sound);
    MatchAmend(players);
    return true;
}

bool Port::EarlyAgain() {
    if (!EarlyAmend(pad)) {
        return false;
    }
    if (uint16_t shown[Machine::kMaxPlayers]; net) {
        if (net->ShownFrame(shown)) {
            memcpy(machine->players, shown, sizeof(shown));
            RunAhead();
        }
    } else {
        memcpy(machine->players, early.read, sizeof(early.read));
        RunAhead();
    }
    // (not the next frame's work: run-ahead's Auto)
    boardTime.seenNs = boardTime.ns;
    boardTime.seenCount = boardTime.count;
    aheadRan = 0;
    return true;
}

void Port::EarlySettle() {
    early.pending = false;
    if (net) {
        net->SendHeld();
    }
}

// --rollback-test (port.h, RollbackTest): the frame run with the others' controls guessed where they have not
// come, then, as the others' controls come, the frames guessed wrong run again
void Port::RollbackFrame(const uint16_t *real) {
    RollbackTest &t = rollbackTest;
    using Clock = std::chrono::steady_clock;
    const auto seconds = [](Clock::time_point since) { return std::chrono::duration<double>(Clock::now() - since).count(); };
    const Clock::time_point began = Clock::now();
    const auto keep = [&](RollbackTest::Kept &k) {
        const Clock::time_point at = Clock::now();
        KeepState(k.state);
        k.sound = machine->audio.size();
        t.keepTime += seconds(at);
        t.keeps++;
        t.stateSize = k.state.size();
    };
    const auto step = [&](const Movie::Pads &used) {
        const Clock::time_point at = Clock::now();
        Step(used.data());
        t.stepTime += seconds(at);
        t.steps++;
    };
    const auto guessed = [&](const uint16_t *pads, uint64_t at) {
        Movie::Pads used;
        std::copy(pads, pads + Machine::kMaxPlayers, used.begin());
        if (at >= t.confirmed) {
            const Movie::Pads last = t.confirmed ? t.kept[(t.confirmed - 1) % RollbackTest::kKept].real : Movie::Pads{};
            std::copy(last.begin() + 1, last.end(), used.begin() + 1);
        }
        return used;
    };
    RollbackTest::Kept &now = t.kept[frame % RollbackTest::kKept];
    keep(now);
    std::copy(real, real + Machine::kMaxPlayers, now.real.begin());
    now.used = guessed(real, frame);
    step(now.used);
    now.hash = hashFile ? StateHash() : 0;
    // The others' controls come up to here (the lag changes now and then, and never takes back what has come)
    if (Random(t.random) % 20 == 0) {
        t.lag = static_cast<int>(Random(t.random) % (RollbackTest::kMostLag + 1));
    }
    if (opt.frames && frame + 1 >= opt.frames) {
        t.lag = 0; // (the run's last frame: everything has come, so that what it ends on can be compared)
    }
    const uint64_t upTo = std::max<uint64_t>(t.confirmed, frame + 1 >= static_cast<uint64_t>(t.lag) ? frame + 1 - t.lag : 0);
    uint64_t wrong = upTo;
    for (uint64_t at = t.confirmed; at < upTo; at++) {
        const RollbackTest::Kept &k = t.kept[at % RollbackTest::kKept];
        if (k.used != k.real) {
            wrong = at;
            break;
        }
    }
    // (the hash log has a frame once its controls are the real ones and it has been run with them)
    const auto logConfirmed = [&](uint64_t from) {
        for (uint64_t at = from; hashFile && at < upTo; at++) {
            fprintf(hashFile, "%llu %08x\n", static_cast<unsigned long long>(at + 1), t.kept[at % RollbackTest::kKept].hash);
        }
    };
    const uint64_t from = t.confirmed;
    t.confirmed = upTo;
    if (wrong == upTo) {
        logConfirmed(from);
        t.frameTimes.push_back(static_cast<float>(seconds(began)));
        return;
    }
    t.rollbacks++;
    t.rerun += frame + 1 - wrong;
    t.most = std::max<uint64_t>(t.most, frame + 1 - wrong);
    const Clock::time_point putting = Clock::now();
    PutBackState(t.kept[wrong % RollbackTest::kKept].state);
    t.putBackTime += seconds(putting);
    t.putBacks++;
    machine->audio.resize(t.kept[wrong % RollbackTest::kKept].sound);
    for (uint64_t at = wrong; at <= frame; at++) {
        RollbackTest::Kept &k = t.kept[at % RollbackTest::kKept];
        if (at != wrong) {
            // (before each, as RunFrame does: the first's state, kept after it, has it already)
            SyncBoardFreePlay(false);
            keep(k);
        }
        k.used = guessed(k.real.data(), at);
        // (only the last frame's picture is seen; a hash log with the picture in it has them all drawn)
        machine->drawing = at == frame || (hashFile && !opt.hashNoPicture);
        step(k.used);
        k.hash = hashFile ? StateHash() : 0;
    }
    logConfirmed(from);
    t.frameTimes.push_back(static_cast<float>(seconds(began)));
}

// Run-ahead: after the frame, the frames after it are run with the controls as they are and the picture (and
// the readout) of the last is the one shown; then the machine and the game's sources are put back as they were
// after the frame, and its sound is the frame's own. So the game goes on exactly as without it, and the picture
// shows what a press does a frame or two sooner. Not done for a frame a spare machine ran in (runtime/spare.h).
// The frames the setting asks for now: a fixed choice's, or Auto's level, never past what run-ahead can hide where that
// is known (Hideable; auto_ahead.h). Auto's level is only measured while run-ahead may run.
int Port::AheadChosen() const {
    return AheadFrames(FeatureValue("run_ahead"), autoAhead.Level(), Hideable());
}
// The frames run-ahead can hide: the game's own after the one a press first shows in (the input lag search's
// Port::Lag::game, less 1); -1 while it is not found. Online too, never the match's input delay: the frames ahead run
// with this frame's controls, which online are already the delayed ones, so past this a press's first frames would be
// skipped whatever the delay
int Port::Hideable() const {
    return lag.game > 0 ? lag.game - 1 : -1;
}

// (not while stopped, stepped a frame at a time or slowed: there the frame shown is the frame; online, nor for a
// spectator, whose frames are all the players' real ones, or while the host's pause holds the game)
bool Port::RunsAheadMay() const {
    return !(FastForward() || hurry || SpareRan() || paused || !menu.FullSpeed() || rewind.was || (matches.playing && !matches.anyTaken()) ||
             (TheGame().noRunAhead && TheGame().noRunAhead()) || (net && (connecting || net->Watching())));
}

int Port::RunsAhead() const {
    const int ahead = AheadChosen();
    return ahead <= 0 || !RunsAheadMay() ? 0 : ahead;
}

// (online: from the frame shown, its controls every player's, the others' as guessed where they have not come;
// rollback puts right what the frames ahead guessed wrong, the next frame)
void Port::RunAhead() {
    const int ahead = RunsAhead();
    if (!ahead) {
        return;
    }
    static std::vector<uint8_t> kept;
    KeepState(kept);
    const size_t sound = machine->audio.size();
    uint16_t held[Machine::kMaxPlayers];
    memcpy(held, machine->players, sizeof(held));
    SetRunningAhead(true);
    for (int n = 0; n < ahead; n++) {
        memcpy(machine->players, held, sizeof(held));
        const uint64_t from = NowNs();
        if (TheGame().beforeFrame) {
            TheGame().beforeFrame(*machine);
        }
        LookBeside();
        machine->RunFrame();
        if (beside::Wanted()) {
            beside::FrameRan(*machine);
        }
        if (TheGame().frame) {
            TheGame().frame(*machine);
        }
        boardTime.ns += NowNs() - from;
        boardTime.count++;
        aheadRan++;
    }
    NativeVideo::keepLastFrame = true; // (the frame shown is the last ahead: still the scene's)
    PutBackState(kept);
    NativeVideo::keepLastFrame = false;
    SetRunningAhead(false);
    machine->audio.resize(sound);
    memcpy(machine->players, held, sizeof(held));
}

// Run-ahead's Auto (auto_ahead.h), once a frame, from the work the frame took (`workNs`: the tick's, its rollbacks, run-ahead's
// frames and the lag search's included; not the picture's drawing or the wait): the level for the frames from the next on.
// The board's frames are timed apart (boardTime: Step and each frame ahead), and what is left of the frame's time after the
// frame itself and the frames ahead is its other work, which holds the rollbacks' frames, so that a stretch of them counts
// against the next level. Only while run-ahead may run: CPS2RECOMP_AHEAD_FORCE_CYCLE=N (a check's) sets the level by turns
// instead, 0, 3, 1, 0, 2, 3, 1, 2, every N frames, whatever the time; CPS2RECOMP_AHEAD_LOG=1 says each change and why.
void Port::AutoAheadFrame(uint64_t workNs) {
    const uint64_t frames = boardTime.count - boardTime.seenCount, ns = boardTime.ns - boardTime.seenNs;
    boardTime.seenCount = boardTime.count;
    boardTime.seenNs = boardTime.ns;
    const int ran = aheadRan;
    aheadRan = 0;
    if (FeatureValue("run_ahead") != kRunAheadAuto) {
        autoWas = false;
        return;
    }
    if (!autoWas) {
        autoAhead.Reset();
        autoWas = true;
    }
    autoAhead.Cap(AutoCap(Hideable()));
    static const int cycle = getenv("CPS2RECOMP_AHEAD_FORCE_CYCLE") ? atoi(getenv("CPS2RECOMP_AHEAD_FORCE_CYCLE")) : 0;
    static const bool say = getenv("CPS2RECOMP_AHEAD_LOG") != nullptr;
    const double hostMs = static_cast<double>(workNs) / 1e6;
    bool changed = false;
    if (cycle > 0) {
        static const int kCycle[] = {0, 3, 1, 0, 2, 3, 1, 2};
        changed = autoAhead.Force(kCycle[(tick / static_cast<uint64_t>(cycle)) % 8], hostMs);
    } else if (RunsAheadMay()) {
        const double each = frames ? static_cast<double>(ns) / 1e6 / static_cast<double>(frames) : -1;
        // (the frame itself and the frames ahead are the board's; any more were a rollback's, in the other work)
        const double inFrame = each < 0 ? 0 : each * static_cast<double>(std::min<uint64_t>(frames, 1 + static_cast<uint64_t>(ran)));
        changed = autoAhead.Frame(hostMs, std::max(0.0, hostMs - inFrame), each);
    }
    if (changed && say) {
        fprintf(stderr, "run-ahead auto: frame %llu: %s\n", static_cast<unsigned long long>(frame), autoAhead.Why());
    }
}

// The input lag readout's game part (Port::Lag): a few times, a few seconds apart, in a fight, the next frames run from
// the frame just run, with nothing held and then with player 1's light punch held, until the pictures part; then the
// machine, the game's sources and what a state does not hold (the picture, the controls, the video's switches) put
// back as they were, as for a spare (runtime/spare.h). Its frames are not the picture shown, nor counted (records,
// loading's resets: runtime/game.h). Online the frames are this machine's alone, like run-ahead's.
void Port::LagMeasure() {
    // (searched for the readout, and for run-ahead's cap, from the game's own lag (Hideable): until the search has it, Auto runs
    // 1 at most; the readout is shown only when its row is on: LagLine)
    const bool on = (FeatureOn("input_lag") || FeatureOn("run_ahead")) && !opt.rollbackTest && !(net && (connecting || net->Watching()));
    const Game &game = TheGame();
    // (a game's own choice on the Input latency page, Super Turbo's One frame less, changes the game's lag itself)
    std::string timing;
    for (const Feature &feature : game.features) {
        if (!strcmp(feature.category, kInputLatencyPage) && strcmp(feature.name, "run_ahead") && strcmp(feature.name, "early_frame")) {
            timing += std::to_string(FeatureValue(feature.name)) + ",";
        }
    }
    if (on != lag.wasOn || timing != lag.timing) {
        lag = {};
        lag.wasOn = on;
        lag.timing = timing;
    }
    const bool done = lag.tries >= Lag::kMostTries || (lag.game && lag.tries >= Lag::kTries);
    if (!on || done || FastForward() || hurry || paused || SpareRan() || !game.fighting || !game.fighting()) {
        lag.plainRun = false;
        return;
    }
    // (the way with light punch held: a later tick than the plain way's, from the same state, which is the plain way's
    // start, not this tick's; soon after it, or the plain way again)
    const bool held = lag.plainRun && frame > lag.plainAt && frame <= lag.plainAt + 30;
    if (!held) {
        lag.plainRun = false;
        if (frame < lag.nextAt) {
            return;
        }
        lag.nextAt = frame + 240;
    }
    static std::vector<uint8_t> start, now;
    if (held) {
        KeepState(now);
    } else {
        KeepState(start);
    }
    uint16_t players[Machine::kMaxPlayers];
    memcpy(players, machine->players, sizeof(players));
    const auto hide = machine->video.hideObject;
    const unsigned layers = machine->video.layerMask, markLayers = machine->video.markLayers;
    const bool mark = machine->video.markObjects, drawing = machine->drawing;
    const auto wide = machine->video.wide;
    const size_t sound = machine->audio.size();
    const size_t pixels = static_cast<size_t>(Video::kMaxWidth) * Video::kHeight;
    static std::vector<uint32_t> picture;
    picture.assign(machine->Picture(), machine->Picture() + pixels);
    SetRunningAhead(true);
    NativeVideo::inSpare = true; // (not the picture shown: video/native.h, ShownFrame)
    machine->drawing = true;
    if (held) {
        PutBackState(start);
    }
    int found = 0;
    for (int n = 0; n < Lag::kFrames; n++) {
        memset(machine->players, 0, sizeof(machine->players));
        // (CPS2RECOMP_LAG_PRESS=HEX: what is held instead of the light punch, say a direction, for measuring that)
        static const char *const pressEnv = getenv("CPS2RECOMP_LAG_PRESS");
        static const uint16_t press = pressEnv ? static_cast<uint16_t>(strtoul(pressEnv, nullptr, 16)) : kPunch1;
        machine->players[0] = held ? press : 0;
        if (game.beforeFrame) {
            game.beforeFrame(*machine);
        }
        machine->RunFrame();
        if (game.frame) {
            game.frame(*machine);
        }
        const uint32_t at = static_cast<uint32_t>(
            crc32(0, reinterpret_cast<const Bytef *>(machine->Picture()),
                  static_cast<uInt>(sizeof(uint32_t) * machine->PictureWidth() * Video::kHeight)));
        if (!held) {
            lag.plain[n] = at;
        } else if (at != lag.plain[n]) {
            found = n + 1;
            break;
        }
    }
    NativeVideo::keepLastFrame = true; // (the frame shown is still the one just run: video/native.h)
    PutBackState(held ? now : start);
    NativeVideo::keepLastFrame = false;
    NativeVideo::inSpare = false;
    SetRunningAhead(false);
    memcpy(machine->Picture(), picture.data(), pixels * sizeof(uint32_t));
    memcpy(machine->players, players, sizeof(players));
    machine->drawing = drawing;
    machine->video.hideObject = hide;
    machine->video.layerMask = layers;
    machine->video.markLayers = markLayers;
    machine->video.markObjects = mark;
    machine->video.wide = wide;
    machine->audio.resize(sound);
    MarkPictureMade(); // (the window draws the CPU's picture, the port's, this tick: gpu_picture.h)
    if (!held) {
        lag.plainRun = true;
        lag.plainAt = frame;
        return;
    }
    lag.plainRun = false;
    if (!found) {
        return; // (nothing to say: a fighter that cannot move)
    }
    lag.found[lag.tries++] = found;
    // (the least that two tries agree on; with none after the most tries, the middle one)
    int agreed = 0;
    for (int i = 0; i < lag.tries; i++) {
        for (int j = i + 1; j < lag.tries; j++) {
            if (lag.found[i] == lag.found[j] && (!agreed || lag.found[i] < agreed)) {
                agreed = lag.found[i];
            }
        }
    }
    if (!agreed && lag.tries >= Lag::kMostTries) {
        int sorted[Lag::kMostTries];
        std::copy(lag.found, lag.found + lag.tries, sorted);
        std::sort(sorted, sorted + lag.tries);
        agreed = sorted[lag.tries / 2];
    }
    lag.game = agreed;
    fprintf(stderr, "input lag: the game shows a press %d frames on (try %d; agreed so far %d)\n", found, lag.tries, lag.game);
}

void Port::LagPressed(uint64_t ns) {
    if (!lag.pressedAt && !menu.IsOpen()) {
        lag.pressedAt = ns;
    }
}

void Port::FrameShown(uint64_t ns) {
    if (!fps.from || ns < fps.from) {
        fps.from = ns;
        fps.frames = 0;
        return;
    }
    fps.frames++;
    if (ns - fps.from >= 500000000ull) {
        fps.rate = fps.frames * 1e9 / static_cast<double>(ns - fps.from);
        fps.from = ns;
        fps.frames = 0;
    }
}

bool Port::TimerOn() const {
    return FeatureValue("speedrun_timer") != 0;
}

void Port::TimerStartStop() {
    // (asked for while it is off, by its key or its row: on, showing real time, rather than nothing happening)
    if (!TimerOn()) {
        SetFeatureValue("speedrun_timer", 1);
    }
    timer.StartStop(static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch() / std::chrono::nanoseconds(1)));
    menu.timerRunning = timer.Running();
}

void Port::TimerReset() {
    timer.Reset();
    menu.timerRunning = false;
}

void Port::LagShown(bool ran, uint64_t ns) {
    if (!lag.pressedAt || !ran) {
        return;
    }
    const double ms = static_cast<double>(ns - lag.pressedAt) / 1e6;
    lag.pressedAt = 0;
    if (ms < 0 || ms > 250) {
        return; // (a press while the game was stopped, or the like)
    }
    lag.portMs = lag.presses ? lag.portMs * 0.9 + ms * 0.1 : ms;
    lag.presses++;
}

std::string Port::LagLine() const {
    if (!FeatureOn("input_lag") || (net && net->Watching())) {
        return {};
    }
    const int ahead = RunsAhead();
    const bool autoOn = FeatureValue("run_ahead") == kRunAheadAuto;
    const int delay = net && !connecting ? net->Delay() : 0;
    const double frameMs = 1000.0 / Machine::kFramesPerSecond;
    const double port = lag.presses ? lag.portMs : frameMs;
    char text[128];
    if (!lag.game) {
        if (!TheGame().fighting) {
            snprintf(text, sizeof(text), "INPUT LAG  PORT %.0f MS", port);
        } else if (delay) {
            snprintf(text, sizeof(text), "INPUT LAG  GAME ? (IN A FIGHT)  DELAY %d  PORT %.0f MS", delay, port);
        } else {
            snprintf(text, sizeof(text), "INPUT LAG  GAME ? (IN A FIGHT)  PORT %.0f MS", port);
        }
        return autoOn ? std::string(text) + "  RUN-AHEAD AUTO -" + std::to_string(ahead) : std::string(text);
    }
    // (the frame the press is first in is the port's time; the game's other frames after it and the match's delay,
    // less run-ahead's)
    const int after = std::max(0, lag.game - 1 + delay - ahead);
    std::string line = "INPUT LAG  GAME " + std::to_string(lag.game) + "F";
    if (delay) {
        line += "  DELAY " + std::to_string(delay);
    }
    if (autoOn) {
        line += "  RUN-AHEAD AUTO -" + std::to_string(ahead); // (the level in use now)
    } else if (ahead) {
        line += "  RUN-AHEAD -" + std::to_string(ahead);
    }
    snprintf(text, sizeof(text), "  PORT %.0f MS  = %.0f MS", port, after * frameMs + port);
    return line + text;
}

// Online: a match won, as the set's score counts it (Netplay::Frame: on confirmed frames only, a match a player's rounds
// won, battle::RoundsToWin), and so the win streak with it: the matches won in a row, which the players count. Counted
// before from the frames shown, rounds and all, it took a round a rollback took back, and parted from the score
void Port::MatchWon(int side) {
    if (!net || side < 0 || side > 1) {
        return;
    }
    streak[side]++;
    streak[1 - side] = 0;
    if (matches.recording) {
        matches.wonNow = side; // (the replay being kept counts it on this confirmed frame: MatchConfirmed)
    }
    if (net->Players() > 2) {
        fprintf(stderr, "online: %s team won the match (%d in a row)\n", side ? "right" : "left", streak[side]);
    } else {
        fprintf(stderr, "online: player %d won the match (%d in a row)\n", side + 1, streak[side]);
    }
}

// Online play (netplay.h): the other side found and agreed with before the first frame; with a window, a step a tick
// (Tick), the wait shown on the screen, and without, here
// The chat's lines, each said for eight seconds, five at most (the oldest go first)
namespace {
    constexpr uint64_t kChatTicks = 8 * 60;
    constexpr size_t kChatLines = 5;
}

void Port::Say() {
    std::string line = typed;
    typing = false;
    typed.clear();
    if (!net || connecting) {
        return;
    }
    net->Say(line);
    const std::string name = net->Watching() ? net->OwnName() : net->MachineName(net->Local());
    if (line.find_first_not_of(' ') != std::string::npos) {
        AddChat((name.empty() ? "You" : name) + ": " + line.substr(0, Netplay::kChatMost), tick + kChatTicks, true);
    }
}

void Port::HearChat() {
    net->SpectatorChat(!FeatureOn("online_chat_private"), !FeatureOn("online_mute_spectators"));
    for (const auto &[machine, line] : net->TakeHeard()) {
        if (machine < 0) { // (a spectator's: its name and the line, as said)
            fprintf(stderr, "online: chat: %s\n", line.c_str());
            AddChat(line, tick + kChatTicks, false);
            continue;
        }
        const std::string name = net->MachineName(machine);
        fprintf(stderr, "online: chat: %s: %s\n", name.empty() ? "(no name)" : name.c_str(), line.c_str());
        AddChat((name.empty() ? (net->Machines() > 2 ? "Player " + std::to_string(net->Player(machine, 0) + 1) : "Them") : name) + ": " + line,
                        tick + kChatTicks, false);
    }
    while (!chat.empty() && (chat.size() > kChatLines || chat.front().until <= tick)) {
        chat.pop_front();
    }
}

#ifdef _WIN32
static const char *const kExeSuffix = ".exe";
#else
static const char *const kExeSuffix = "";
#endif

// The launcher's player name ([online] name in its launcher.ini: the collection's, or the game's own launcher's),
// for a match hosted from the in-game menu
std::filesystem::path LauncherFolder() {
    const char *base = SDL_GetBasePath();
    if (!base) {
        return {};
    }
    std::error_code missing;
    const bool collection = !std::filesystem::exists(std::string(base) + GAME_ID "-launcher" + kExeSuffix, missing);
    const std::string name = recomp::FolderName(collection ? "CPS-2 Recomp" : GAME_NAME);  // (as the launcher names it)
    std::filesystem::path folder = recomp::PortableFolder(base);
    if (!folder.empty()) {
        folder /= std::filesystem::u8path(name);
    } else if (char *pref = SDL_GetPrefPath("", name.c_str())) {
        folder = pref;
        SDL_free(pref);
    }
    return folder;
}

namespace {
    // The online settings of a match this machine hosts or joins: its own input delay (the in-game menu's Your input
    // delay, else the launcher's, as said with --launcher-net-delay or kept in launcher.ini; --net-delay over both), and,
    // hosting, whether it is in the lobby and lets viewers watch (from the in-game menu: the launcher's name and choices)
    void ApplyOnlineSettings(Netplay::Settings &settings, const Options &options, bool fromMenu, int ahead) {
        const int chosen = FeatureSetting("online_host_delay");
        int global = options.launcherNetDelay;
        const bool hosting = settings.hosting || fromMenu; // (from the in-game menu: hosting, always)
        if (hosting) {
            settings.spectators = options.netSpectatorsRequested;
        }
        if (arcaderecomp::FromLauncher()) { // (ArcadeRecomp: Arcade Launcher's own settings, not those of cps2recomp's launcher)
            if (fromMenu) {
                settings.name = arcaderecomp::LauncherName();
                settings.spectators = true;
            }
        } else if (fromMenu || (global < 0 && chosen == 0 && options.netDelayOverride < 0)) {
            const std::filesystem::path folder = LauncherFolder();
            if (!folder.empty()) {
                recomp::Ini prefs(folder / "launcher.ini");
                prefs.load();
                if (fromMenu) {
                    settings.name = prefs.get("online", "name");
                    settings.spectators = settings.spectators || prefs.get("online", "spectators") != "0"; // (on unless switched off)
                }
                const std::string saved = prefs.get("online", "delay");
                if (global < 0 && saved.size() == 1 && saved[0] >= '0' && saved[0] <= '8') global = saved[0] - '0';
            }
        }
        if (fromMenu) settings.listed = !settings.name.empty() && !arcaderecomp::FromLauncher();
        settings.delay = global >= 0 ? global : Netplay::kDefaultDelay;
        if (chosen > 0) settings.delay = chosen - 1;
        if (options.netDelayOverride >= 0) settings.delay = options.netDelayOverride;
        settings.runAhead = ahead; // (said to the others, for their network readout)
        settings.earlyFrame = FeatureOn("early_frame"); // (... and Early frame)
        settings.oneFrameLess = FeatureOn("one_frame_less"); // (... and One frame less, in the games that have it)
        settings.widescreen = FeatureSetting("widescreen"); // (the match is widescreen only when every machine has it on)
        // (the match's set, for an invitation to say: the Set format's choice, "Casual", "FT3"...)
        settings.set.clear();
        if (battle::OnlineSets()) {
            if (const Feature *feature = FindFeature("online_first_to")) {
                const int chosen = FeatureSetting("online_first_to");
                if (chosen >= 0 && chosen < static_cast<int>(feature->choices.size())) settings.set = feature->choices[static_cast<size_t>(chosen)];
            }
        }
        if (hosting && FeatureOn("online_unlisted")) settings.listed = false;
    }
}

void Port::HostFromMenu() {
    menu.Close();
    if (waitingHost) {
        StopHosting(); // (the row again: Stop hosting)
        return;
    }
    if (net || opt.headless) {
        return;
    }
    Netplay::Settings settings = opt.net;
    settings.hosting = true;
    settings.solo = true;
    settings.arcade = false;
    settings.port = Netplay::kDefaultPort;
    if (const char *port = getenv("ARCADERECOMP_NET_TEST_PORT")) {
        settings.port = atoi(port); // (ArcadeRecomp, tests: several at a time)
    }
    ApplyOnlineSettings(settings, opt, true, AheadChosen());
    settings.renewCode.clear();
    settings.renewSecret.clear();
    arcaderecomp::LobbyBegin(true, 0, {}); // (who asks to join is shown: LobbyOpen)
    waitingHost = std::make_unique<Netplay>(settings);
    std::string error;
    if (!waitingHost->Begin(*this, error)) {
        waitingHost.reset();
        fprintf(stderr, "online: %s\n", error.c_str());
        menu.Open(true);
        menu.Note(error);
        return;
    }
    opt.net = settings;
    hostedFromMenu = true;
    menu.hosting = true;
    fprintf(stderr, "online: hosting from the menu; playing alone until someone joins\n");
}

void Port::PumpHost() {
    menu.hosting = waitingHost != nullptr;
    if (!waitingHost) {
        return;
    }
    Netplay *host = waitingHost.get();
    std::string error;
    arcaderecomp::DoorCanAsk(!opt.headless); // (ArcadeRecomp)
    if (!arcaderecomp::LobbyStep(*host)) {
        StopHosting();
        return;
    }
    if (host->Waiting(*this, error) < 0 && waitingHost.get() == host) {
        fprintf(stderr, "online: stopped hosting: %s\n", error.c_str());
        hostNote = "Stopped hosting: " + error;
        hostNoteUntil = tick + 300;
        StopHosting();
    }
}

void Port::MatchComing() {
    fprintf(stderr, "online: someone joined: the match starts from the board's reset\n");
    ownFeatures.clear();
    for (const Feature &feature : TheGame().features) {
        ownFeatures[feature.name] = FeatureSetting(feature.name);
    }
    menu.Close();
    menu.SetFullSpeed();
    paused = false;
    steps = 0;
    typing = false;
    EndSessionFeatures();
    machine->Reset();
    machine->audio.clear();
    zoom.Forbid();
    net = std::move(waitingHost); // (Netplay::Waiting goes on, as the match's)
    menu.hosting = false;
    connecting = true;
    cameIn = false;
    frame = 0;
}

void Port::StopHosting() {
    if (waitingHost) {
        waitingHost->Leave(false); // (ArcadeRecomp: those who ask to join are told)
    }
    waitingHost.reset();
    hostedFromMenu = false;
    menu.hosting = false;
    fprintf(stderr, "online: stopped hosting\n");
}

void Port::BackToSolo(bool stillHosting) {
    MatchEnd();
    Netplay::Settings settings = opt.net;
    if (net) {
        if (!net->code.empty()) {
            settings.renewCode = net->code.substr(0, 3) + net->code.substr(4);
            settings.renewSecret = net->Secret();
        }
        if (!connecting) {
            net->Leave(stillHosting);
            net->Report(true);
        } else if (!stillHosting) {
            net->Leave(false); // (ArcadeRecomp: those in the lobby are told)
        }
    }
    net.reset(); // (the socket closed: the port is free for hosting again)
    connecting = leaving = typing = false;
    rejoin.clear();
    chat.clear();
    chatHistory.clear();
    boardNoted.clear();
    for (const auto &[name, value] : ownFeatures) {
        SetFeatureForNow(name.c_str(), value);
    }
    ownFeatures.clear();
    zoom.Forbid(false);
    machine->SetBoardTiming(BoardTimingWanted());
    hostedFromMenu = false;
    if (!stillHosting) {
        fprintf(stderr, "online: playing alone again\n");
        return;
    }
    ApplyOnlineSettings(settings, opt, true, AheadChosen());
    settings.invite.clear();
    settings.inviteName.clear();
    arcaderecomp::LobbyBegin(true, 0, {});
    waitingHost = std::make_unique<Netplay>(settings);
    std::string error;
    if (!waitingHost->Begin(*this, error)) {
        waitingHost.reset();
        fprintf(stderr, "online: %s\n", error.c_str());
        return;
    }
    opt.net = settings;
    hostedFromMenu = true;
    fprintf(stderr, "online: playing alone again, still hosting\n");
}

void Port::LeaveOnline() {
    leaving = false;
    if (!net && waitingHost) {
        StopHosting(); // (ArcadeRecomp: the lobby closed that came up over the player's own game)
        return;
    }
    if (hostedFromMenu) {
        BackToSolo(false);
    } else {
        quit = true;
    }
}


// The pause and the mode after the events of the frames before `before`: in each frame the host's mode and setup,
// then the other player's setup. The host's menu pauses the game in a game with modes to start; the other player's
// while a mode runs (not in Versus, where the menu goes on over the match)
Port::OnlineSetupState Port::OnlineSetupScan(uint64_t before) const {
    const auto last = [before](const std::map<uint64_t, int> &log, int otherwise) {
        const auto it = log.lower_bound(before);
        return it == log.begin() ? otherwise : std::prev(it)->second;
    };
    OnlineSetupState state;
    state.mode = last(onlineModeLog, 0);
    state.hostPaused = last(onlineSetupLog[0], 0) != 0 && (ModesOnline() || state.mode != 0);
    state.otherPaused = last(onlineSetupLog[1], 0) != 0 && state.mode != 0;
    return state;
}

bool Port::OnlinePausedAt(uint64_t at) const {
    return OnlineSetupScan(at + 1).Paused();
}

// Each tick of a match of two: this player's match menu open is the pause for both (OnlineSetupScan says when it
// counts), and closed again after a change of the running mode's picks or options, that mode starts again for both
void Port::OnlineSetupFrame() {
    if (!net || connecting || net->Watching() || net->Players() != 2) {
        return;
    }
    const OnlineSetupState now = OnlineSetupScan(UINT64_MAX);
    const bool pauses = net->Hosting() ? ModesOnline() || now.mode != 0 : now.mode != 0;
    const bool want = menu.OnlineOpen() && pauses;
    if (want != onlineSetupSent) {
        net->Command(want ? "setup=1" : "setup=0");
        onlineSetupSent = want;
    }
    if (!menu.OnlineOpen() && onlineChanged) {
        onlineChanged = false;
        if (now.mode == 1 || now.mode == 2) {
            const uint32_t seed = static_cast<uint32_t>(std::random_device()()) | 1;
            net->Command("again=" + std::to_string(seed));
        }
    }
}

void Port::OnlineOptionsBefore(uint64_t at) {
    for (const auto &[row, log] : onlineOptionLog) {
        const int value = log.Before({at, -1, 0});
        if (FeatureSetting(row.c_str()) != value) SetFeatureForNow(row.c_str(), value);
    }
}

bool Port::OnlineReselectHere() const {
    return net && !net->Watching() && net->Players() == 2 && modes::Described().playersIn != 0;
}

// The board started again for both players' character choice: credits, then the Starts, until both are choosing (the
// players' own controls left out meanwhile). As session.cpp's Boot, but at the game's own speed, a frame of the match.
void Port::OnlineReselectBoot() {
    constexpr int32_t kMost = 3600; // (frames: given up after a minute)
    const modes::Description &m = modes::Described();
    for (uint16_t &p : machine->players) p = 0;
    if (modes::Choosing() || Ram8(m.playersIn) == 3 || ++onlineReselect.boot > kMost) {
        onlineReselect.boot = -1;
        return;
    }
    const bool press = onlineReselect.boot % 16 < 6;
    uint16_t &one = machine->players[0], &two = machine->players[1];
    if (Ram8(m.credits) < 2 && !FeatureOn("free_play")) {
        one = press ? kCoin : 0;
    } else if (m.startsTogether) {
        one = two = press ? kStart : 0;
    } else if (!(Ram8(m.playersIn) & 1)) {
        one = press ? kStart : 0;
    } else {
        two = press ? kStart : 0;
    }
}

// (player: the event's sender's machine, 0 the host's; side: the board's player that machine plays at the event's frame,
// whose fighters' rows it picks: Swap sides moves them)
void Port::OnlineEvent(int player, int side, const std::string &text, uint64_t eventFrame) {
    const uint64_t at = eventFrame; // (the frame the event is for: the pause's and the mode's logs keep it)
    // (a mode's start may change the Stage page's choice, another game's stage, which the game's own choice of stage goes
    // by: logged as the host's options are, so that the frames before it are run again with the stage they had)
    const auto startMode = [this](int mode, uint32_t seed, OnlinePickHistory::Position position) {
        const int before = FeatureSetting(session::kStageFeature);
        battle::StartOnline(*machine, mode, seed);
        if (const int after = FeatureSetting(session::kStageFeature); after != before) {
            onlineOptionLog.try_emplace(session::kStageFeature, before).first->second.Record(position, after);
        }
    };
    for (size_t place = 0; place < text.size();) {
        const OnlinePickHistory::Position position{eventFrame, player, place};
        const size_t comma = std::min(text.find(',', place), text.size());
        const std::string item = text.substr(place, comma - place);
        place = comma + 1;
        const size_t eq = item.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string name = item.substr(0, eq);
        if (name == "reselect" && (player == 0 || player == 1)) {
            onlineReselect.asked[player] = atoi(item.c_str() + eq + 1) != 0;
            if (onlineReselect.asked[0] && onlineReselect.asked[1] && modes::Described().playersIn) {
                fprintf(stderr, "online: both asked to pick characters again: the board starts again at frame %llu\n",
                        static_cast<unsigned long long>(at));
                onlineGameChanged = true;
                battle::StartOnline(*machine, 0, 1); // (the mode ended, the board reset: Back to Versus)
                onlineReselect = {};
                onlineReselect.boot = 0;
            }
        } else if (name == "reset" && (player == 0 || player == 1)) {
            // (either player's Reset game, F3 as in Fightcade: the board starts again for both at this frame, out of a
            // stuck game; any mode ends, as Back to Versus ends it, and each presses Start to come back in)
            fprintf(stderr, "online: player %d reset the game at frame %llu\n", player + 1, static_cast<unsigned long long>(at));
            onlineGameChanged = true;
            if (OnlineSetupScan(at + 1).mode != 0) {
                onlineModeLog[at] = 0;
                SetFeature("training_mode", false);
            }
            if (!battle::StartOnline(*machine, 0, 1)) {
                machine->Reset(); // (a game without battle modes)
            }
            onlineReselect = {};
            OnlineSkipIntro();
        } else if (name == "restart") {
            // (either player's Start over in a training session: both machines at the place its sender chose)
            const int place = atoi(item.c_str() + eq + 1);
            onlineGameChanged = true;
            if (session::StartOverAt(*machine, place)) {
                fprintf(stderr, "online: training started over at frame %llu (place %d)\n", static_cast<unsigned long long>(at), place);
            }
        } else if (name == "setup" && (player == 0 || player == 1)) {
            const int open = atoi(item.c_str() + eq + 1) != 0;
            const auto [entry, fresh] = onlineSetupLog[player].try_emplace(at, open);
            entry->second = open;
            if (fresh) {
                fprintf(stderr, "online: player %d's menu %s at frame %llu\n", player + 1, open ? "opened" : "closed",
                        static_cast<unsigned long long>(at));
            }
        } else if (name == "set" && player == 0) {
            // (the host's option of a mode's page, for both from this frame on: OnlineOptionsBefore keeps it so)
            const size_t colon = item.find(':', eq);
            const std::string row = item.substr(eq + 1, colon == std::string::npos ? std::string::npos : colon - eq - 1);
            const Feature *feature = FindFeature(row);
            const int value = colon == std::string::npos ? -1 : atoi(item.c_str() + colon + 1);
            if (OnlineHostRow(feature) && value >= 0 && value < static_cast<int>(std::max<size_t>(feature->choices.size(), 2))) {
                onlineOptionLog.try_emplace(row, FeatureSetting(feature->name)).first->second.Record(position, value);
                SetFeatureForNow(feature->name, value);
                onlineGameChanged = true;
                fprintf(stderr, "online: the host set %s=%d at frame %llu\n", row.c_str(), value, static_cast<unsigned long long>(at));
                if (!strcmp(feature->category, "Board") && boardNoted.insert(at).second) {
                    // (said once, though a rollback runs the frame again: both players are told it waits for a restart)
                    const std::string choice = value < static_cast<int>(feature->choices.size()) ? recomp::Tr(feature->choices[value])
                                               : value ? "On" : "Off";
                    AddChat(recomp::i18n::TrFormat("The host set {} to {}: taken when the host restarts the board.",
                                                   {recomp::Tr(feature->title), choice}),
                            tick + kChatTicks, false);
                }
            }
        } else if (name == "reboot" && player == 0) {
            // (the host's Restart the board: the board switched off and on for both, the board's settings taken; a mode
            // or training session that ran ends, as Back to Versus ends it; the set's score stays)
            onlineModeLog[at] = 0;
            onlineGameChanged = true;
            SetFeature("training_mode", false);
            if (!battle::StartOnline(*machine, 0, 1)) machine->Reset();
            onlineReselect = {};
            OnlineSkipIntro();
            if (boardNoted.insert(at).second) {
                fprintf(stderr, "online: the host restarted the board at frame %llu\n", static_cast<unsigned long long>(at));
                AddChat(recomp::Tr("The host restarted the board."), tick + kChatTicks, false);
            }
        } else if (name == "again" && (player == 0 || player == 1)) {
            // (a player changed the running mode's picks or options: it starts again for both, with them)
            const auto it = onlineModeLog.upper_bound(at);
            const int mode = it == onlineModeLog.begin() ? 0 : std::prev(it)->second;
            if (mode != 1 && mode != 2) continue;
            const uint32_t seed = static_cast<uint32_t>(strtoul(item.c_str() + eq + 1, nullptr, 10));
            for (const auto &[row, log] : onlinePickLog) {
                SetFeatureForNow(row.c_str(), log.Before(position));
            }
            onlineGameChanged = true;
            fprintf(stderr, "online: mode %d started again at frame %llu\n", mode, static_cast<unsigned long long>(at));
            startMode(mode, seed, position);
        } else if (name == "mode" && player == 0) {
            const int mode = atoi(item.c_str() + eq + 1);
            if (!OnlineModeHere(mode)) continue;
            onlineModeLog[at] = mode;
            onlineGameChanged = true;
            if (mode == kOnlineTraining) {
                // (nothing to pick first: each player chooses their character in the game's own choice)
                fprintf(stderr, "online: training session started at frame %llu\n", static_cast<unsigned long long>(at));
                session::StartSession(*machine);
                std::string options; // (the Training mode page's, the host's on both: Netplay's Shared)
                for (const Feature &feature : TheGame().features) {
                    if (feature.category == std::string(modes::kTraining) && FeatureValue(feature.name)) {
                        options += (options.empty() ? "" : ",") + std::string(feature.name) + "=" + std::to_string(FeatureValue(feature.name));
                    }
                }
                fprintf(stderr, "online: training options here: %s\n", options.empty() ? "none" : options.c_str());
                continue;
            }
            if (mode == 0) {
                SetFeature("training_mode", false); // (Back to Versus ends a training session too)
            }
            const size_t colon = item.find(':', eq);
            const uint32_t seed = colon == std::string::npos ? 1 : static_cast<uint32_t>(strtoul(item.c_str() + colon + 1, nullptr, 10));
            for (const auto &[row, log] : onlinePickLog) {
                SetFeatureForNow(row.c_str(), log.Before(position));
            }
            if (mode != 0) {
                fprintf(stderr, "online: mode %d started at frame %llu\n", mode, static_cast<unsigned long long>(at));
            }
            startMode(mode, seed, position);
        } else if (OwnRow(side, name)) {
            const Feature *feature = FindFeature(name);
            const int value = atoi(item.c_str() + eq + 1);
            if (feature && value >= 0 && value < static_cast<int>(std::max<size_t>(feature->choices.size(), 2))) {
                auto it = onlinePickLog.try_emplace(name, FeatureValue(feature->name)).first;
                it->second.Record(position, value);
                SetFeatureForNow(feature->name, value);
            }
        }
    }
}

bool Port::MenuAsked() {
    if (!net || connecting || net->Watching() || tick < menuAskUntil) {
        menuAskUntil = 0; // (waiting or watching there is no menu, only the question whether to leave)
        return true;
    }
    menuAskUntil = tick + 120;
    return false;
}

void Port::OpenOnlineMenu() {
    leaving = false;
    menuAskUntil = 0;
    if (!net || connecting || net->Watching()) {
        // (watching, or a host waiting: no match to choose for, only Esc's question: Confirm leaves, Back stays)
        leaving = true;
        return;
    }
    const int me = net->Local();
    const bool host = net->Hosting(), two = net->Players() == 2;
    const int running = OnlineSetupScan(UINT64_MAX).mode; // (the mode the host last started: 0 Versus)
    Menu::Online online;
    onlineActions.clear();
    onlineRows.clear();
    onlineChanged = false;
    auto start = [this](int mode) {
        return [this, mode] {
            onlineChanged = false; // (it starts with every pick as it is now)
            const uint32_t seed = static_cast<uint32_t>(std::random_device()()) | 1;
            net->Command("mode=" + std::to_string(mode) + ":" + std::to_string(seed));
            menu.Close();
        };
    };
    if (two && host && running != 0) {
        // (the host's: Versus again, ending the mode for both)
        onlineActions.push_back(start(0));
        online.commands.push_back({Menu::kOnlinePage, "Back to Versus",
                                   "Ends the mode for both players: the board starts again, and each presses Start to come back in."});
    }
    if (net->CanSeat()) {
        // (the host's: the people moved between the sides and partners, issue #448). Each move swaps the people at two
        // places, or two pairs of places, of the game's teams (SidePlayer): in a match of four the sides swapped, or the
        // left's first with each of the right's; in 2 vs 1 or 1 vs 2, who plays alone (the side of two stays the side
        // of two: that is the Tag team setting) or which partner goes first; in a match of two, the sides
        const int players = net->Players();
        const int left = SidePlayer(0, 0, players), leftTwo = SidePlayer(0, 1, players);
        const int right = SidePlayer(1, 0, players), rightTwo = SidePlayer(1, 1, players);
        struct Move {
            const char *what;
            std::vector<std::pair<int, int>> swaps;
        };
        std::vector<Move> moves;
        if (players == 2) {
            moves = {{"Swap sides", {{left, right}}}};
        } else if (players == 4) {
            moves = {{"Swap sides", {{left, right}, {leftTwo, rightTwo}}},
                     {"Change partners", {{leftTwo, right}}},
                     {"Change partners", {{leftTwo, rightTwo}}}};
        } else if (players == 3) {
            const bool soloLeft = leftTwo < 0;
            const int solo = soloLeft ? left : right, first = soloLeft ? right : left, second = soloLeft ? rightTwo : leftTwo;
            moves = {{"Change teams", {{solo, first}}}, {"Change teams", {{solo, second}}}, {"Swap partners", {{first, second}}}};
        }
        const Netplay::Layout now = net->SeatLayout();
        const bool two = players == 2;
        for (const Move &move : moves) {
            int to[Machine::kMaxPlayers] = {0, 1, 2, 3};
            bool valid = true;
            for (const auto &[a, b] : move.swaps) {
                valid = valid && a >= 0 && b >= 0;
                if (valid) std::swap(to[a], to[b]);
            }
            if (!valid) continue;
            Netplay::Layout moved{};
            for (int m = 0; m < net->Machines(); ++m)
                for (int person = 0; person < net->People(m); ++person) moved[m][person] = to[now[m][person]];
            onlineActions.push_back([this, moved] {
                net->Seat(moved);
                menu.Close();
            });
            online.commands.push_back({Menu::kOnlinePage, std::string(move.what) + ": " + TeamsSaid(moved),
                                       two ? "Swaps who plays player 1 and player 2 now, without leaving the match: player 1 "
                                             "first. Each player keeps their own controller, and their fighters' picks "
                                             "are the side's. The set's score starts again from 0-0."
                                           : "Moves everyone now, without leaving the match: the left team, then the right. Each "
                                             "player keeps their own controller. The set's score starts again from 0-0."});
        }
    }
    if (OnlineReselectHere()) {
        // (either player's: both back to the character choice once the other asks too)
        const bool mine = onlineReselect.asked[me] != 0, theirs = onlineReselect.asked[1 - me] != 0;
        onlineActions.push_back([this, mine] {
            net->Command(mine ? "reselect=0" : "reselect=1");
            menu.Close();
        });
        online.commands.push_back({Menu::kOnlinePage,
                                   mine ? "Pick characters again: asked (choose to take it back)"
                                        : theirs ? "Pick characters again: the other player asked, choose to agree"
                                                 : "Pick characters again",
                                   "Both players back to the character select, the winner too: once the other player "
                                   "chooses this as well, the game starts again and both of you are put in to choose. "
                                   "The other player is told that you asked. The set's score stays as it is."});
    }
    if (OnlineResetHere()) {
        onlineActions.push_back([this] {
            OnlineResetGame();
            menu.Close();
        });
        online.commands.push_back({Menu::kOnlinePage, "Reset game",
                                   "The game starts again from the board's reset, for both players at once, as F3 does in "
                                   "Fightcade: for a game that got stuck. A mode running ends. The other player is told who "
                                   "reset it. F3 does this while playing."});
    }
    if (host) {
        // (ArcadeRecomp, the host's say: the others out of the match, which ends for them)
        onlineActions.push_back([this] {
            arcaderecomp::DoorKick();
            menu.Close();
        });
        online.commands.push_back({Menu::kOnlinePage, two ? "Remove the other player" : "Remove the other players",
                                   "Ends the match and tells them that the host removed them. To play with someone else, "
                                   "host again."});
    }
    // (this player's own buttons, at any time: the panel over this menu, which stays open, as alone; frontend_sdl.cpp)
    for (const auto &command : TheGame().commands) {
        if (!strcmp(command.name, "button_setup")) {
            onlineActions.push_back([this] { buttonSetupAsked = true; });
            online.commands.push_back({Menu::kOnlinePage, command.title,
                                       std::string(recomp::Tr(command.description)) + " " +
                                           recomp::Tr("The match goes on for the other player meanwhile, unless a mode is running.")});
        }
    }
    // A row of the game's feature, as `kind` says; a Fixed one shows its value alone, and isn't changed here
    auto row = [&](const Feature &feature, const std::string &page, OnlineRow kind, int mode, std::string title = {},
                   std::string description = {}) {
        if (title.empty()) title = feature.title;
        if (description.empty()) description = feature.description;
        std::vector<std::string> choices(feature.choices.begin(), feature.choices.end());
        if (kind == OnlineRow::Fixed) {
            const auto pending = onlinePicks.find(feature.name);
            const int value = pending != onlinePicks.end() ? pending->second : FeatureSetting(feature.name);
            choices = {choices.empty() ? (value ? "On" : "Off") : choices[std::clamp(value, 0, static_cast<int>(choices.size()) - 1)]};
        }
        onlineRows.push_back({feature.name, kind, mode});
        online.features.push_back({page, title, description, choices});
    };
    // A page for each mode the game plays online, as the Alternative modes page has it: the host's Start, and its rows
    // (the host's options for both, which the other player sees; each player's own fighter). The other player has it
    // while the mode runs.
    if (two) {
        const int side = net->Player(me, 0); // (the board's player this machine plays: the host's 1 unless swapped)
        const int teamSize = FindFeature("team_size") && FeatureValue("team_size") == 1 ? 3 : 2;
        for (const int mode : {1, 2, kOnlineTraining}) {
            // (the other player has a mode's page before the host starts it too, to choose their own fighter first: their pick
            // is an event like the host's, kept for the start; the training session's has nothing to choose before it)
            if (!OnlineModeHere(mode) || (!host && running != mode && mode == kOnlineTraining)) {
                continue;
            }
            const std::string page = OnlineModePage(mode);
            const bool training = mode == kOnlineTraining;
            online.pages.push_back({page, Menu::kOnlinePage,
                                    host ? (training ? "A training session for both players: its Start, and its options for both."
                                                     : "This mode for both players: its Start, its options for both, and your own "
                                                       "fighter.")
                                         : (training ? "The training session's options, as the host sets them, and Start over."
                                                     : running == mode
                                                         ? "This mode's options, as the host sets them, and your own fighter."
                                                         : "Your own fighter for this mode, and its options as the host sets them. The host starts it."),
                                    false});
            if (host) {
                onlineActions.push_back(start(mode));
                online.commands.push_back(
                    {page, running == mode ? "Start again" : "Start",
                     training ? "Starts a training session for both players at once: each chooses their own character, then "
                                "no clock and no knock-outs, with the options below for both (you set them; the other player "
                                "sees them). Backspace or a gamepad's left shoulder starts the round over for both."
                              : "Starts it for both players at once, with the options below and each player's own fighter. "
                                "The other player can change their fighter from their menu (the game waits meanwhile), and "
                                "it starts again with it."});
            }
            if (training && running == mode) {
                onlineActions.push_back([this] {
                    if (session::InSession()) net->Command("restart=" + std::to_string(session::RestartPlace(0)));
                    menu.Close();
                });
                online.commands.push_back({page, "Start over",
                                           "The round as it began, for both players, where \"Start over at\" says. Backspace or "
                                           "a gamepad's left shoulder does this while playing (the stick held chooses the "
                                           "place)."});
            }
            for (const Feature &feature : TheGame().features) {
                OnlineRow kind;
                if (feature.category != page || !OnlineModeRow(feature, kind)) {
                    continue;
                }
                const std::string name = feature.name;
                if (name.rfind("team_", 0) == 0 && OwnRow(name[5] - '1', name) && name.back() - '1' >= teamSize) {
                    continue; // (the third fighter of a team of two)
                }
                // (a title or description with words added: each part in the player's language)
                const auto with = [](const char *text, const char *more) {
                    return std::string(recomp::Tr(text)) + " " + recomp::Tr(more);
                };
                if (kind == OnlineRow::Pick) {
                    const bool mine = OwnRow(side, name);
                    row(feature, page, mine ? OnlineRow::Pick : OnlineRow::Fixed, mode,
                        with(feature.title, mine ? "(you)" : "(the other player)"),
                        mine ? "Your fighter: someone at random, or this one. The other player sees your choice."
                             : "The other player's fighter, as they choose it.");
                } else if (kind == OnlineRow::Host && !host) {
                    row(feature, page, OnlineRow::Fixed, mode, {}, with(feature.description, "Online the host chooses this for both players."));
                } else {
                    row(feature, page, kind, mode);
                }
            }
        }
    }
    // (how this player's screen shows the match: the network's readings on a page of their own)
    online.pages.push_back({"Network stats", Menu::kOnlinePage, "The ping, the input delay and the connection's readings on your screen.", true});
    for (const char *key : {"online_stats", "online_ping", "online_link_rtt", "online_delay", "online_wait_input"}) {
        if (const Feature *feature = FindFeature(key)) row(*feature, "Network stats", OnlineRow::Own, 0);
    }
    // (the spectators' chat: who is sent it is the host's to say; whether it shows, each player's)
    for (const char *key : {"online_chat_private", "online_mute_spectators"}) {
        const bool hosts = !strcmp(key, "online_chat_private");
        if (const Feature *feature = FindFeature(key); feature && (host ? net->Spectators() : !hosts)) {
            row(*feature, Menu::kOnlinePage, OnlineRow::Own, 0);
        }
    }
    // (online_hide_names, online_hide_streak, online_chat_letters: the launcher's Online page alone)
    // The rules the host selected before the match, shown only where they are in play: a rule that is off, or one that only
    // matters inside another that is off, is nothing to see (and nothing either player can change here)
    const bool tagOn = FindFeature(tag::kFeature) && FeatureSetting(tag::kFeature) != 0;
    const bool crossFeverOn = FindFeature("cross_fever") && FeatureOn("cross_fever");
    for (const char *key : {tag::kFeature, tag::kTeamOrder, "cross_fever", "cross_fever_auto_gauge"}) {
        const std::string name = key;
        const bool matters = name == tag::kFeature || name == tag::kTeamOrder ? tagOn : crossFeverOn;
        if (const Feature *feature = FindFeature(key); feature && matters) {
            row(*feature, Menu::kOnlinePage, OnlineRow::Fixed, 0, {}, "The host selects this rule before the match.");
        }
    }
    if (crossFeverOn) {
        const char *duo = "Duo: point controls both fighters";
        switch (tag::Chosen()) {
        case tag::kCoop: duo = "Duo: independent on the co-op team"; break;
        case tag::kVersus: duo = "Duo: independent on both teams"; break;
        case tag::kTwoVsOne: duo = "Duo: independent left / shared right"; break;
        case tag::kOneVsTwo: duo = "Duo: shared left / independent right"; break;
        default: break;
        }
        onlineRows.push_back({"", OnlineRow::Fixed, 0});
        online.features.push_back({Menu::kOnlinePage, "Duo controls", "The host selects this rule before the match.", {duo}});
    }
    constexpr const char *kBoardPage = "Board";
    // (the board's settings, a two-player match's: the host's for both, changed by the host's "set" events and taken when
    // the board starts, which the host's Restart the board does for both; the other player sees them)
    if (two && std::any_of(TheGame().features.begin(), TheGame().features.end(),
                           [](const Feature &f) { return !strcmp(f.category, kBoardPage); })) {
        online.pages.push_back({kBoardPage, Menu::kOnlinePage,
                                host ? "The board's settings for both players. A change is taken when the board starts: Restart "
                                       "the board, below, does that for both."
                                     : "The board's settings, as the host sets them. A change is taken when the host restarts the board.",
                                false});
        for (const Feature &feature : TheGame().features) {
            if (!strcmp(feature.category, kBoardPage) && Netplay::MatchDecides(feature)) {
                row(feature, kBoardPage, host ? OnlineRow::Host : OnlineRow::Fixed, 0, {},
                    std::string(recomp::Tr(feature.description)) + " " +
                        recomp::Tr(host ? "Taken when the board starts: Restart the board." : "The host sets this."));
            }
        }
        if (host) {
            onlineActions.push_back([this] {
                net->Command("reboot=1");
                menu.Close();
            });
            online.commands.push_back({kBoardPage, "Restart the board",
                                       "Starts the board again for both players, as if switched off and on, with the settings "
                                       "above. Each presses Start to come back in; the set's score stays as it is."});
        }
    }
    // (this player's own options, which the match leaves to each: run-ahead, early frame, the picture and the sound. Changed
    // here they change only this machine's screen and speakers, never the game both play: Netplay::MatchDecides)
    {
        const auto pageOf = [](const Feature &feature) -> std::string {
            return !strcmp(feature.category, "Game") ? kInputLatencyPage : feature.category;
        };
        std::vector<std::string> pages;
        for (const Feature &feature : TheGame().features) {
            const std::string name = feature.name, category = feature.category;
            if (!InGameMenuRow(feature) || Netplay::MatchDecides(feature) ||
                (feature.flags & (kFeatureOwn | kFeatureTraining | kFeatureSession | kFeatureLauncherOnly)) || category == "Online" ||
                category == "Replays" || category == kReplayViewer || name == "rewind" || name == "practice_point" ||
                name == "court_camera" || (name.size() > 5 && name.compare(name.size() - 5, 5, "_best") == 0)) {
                continue;
            }
            const std::string page = pageOf(feature);
            if (std::find(pages.begin(), pages.end(), page) == pages.end()) {
                pages.push_back(page);
                std::string parent = Menu::kOnlinePage, description = "Your own: only your screen and speakers change.";
                for (const Page &p : TheGame().pages) {
                    if (page == p.name) {
                        if (*p.parent && std::find(pages.begin(), pages.end(), std::string(p.parent)) != pages.end()) parent = p.parent;
                        if (*p.description) description = p.description;
                    }
                }
                if (page == kInputLatencyPage) description = "Run-ahead and early frame: yours alone, on your machine. The other player's game is the same.";
                online.pages.push_back({page, parent, description, true});
            }
            row(feature, page, OnlineRow::Own, 0, {}, std::string(recomp::Tr(feature.description)) + " " + recomp::Tr("Yours alone: the other player's isn't changed."));
        }
    }
    online.value = [this](size_t row) {
        if (row >= onlineRows.size() || onlineRows[row].kind == OnlineRow::Fixed) return 0;
        const std::string &name = onlineRows[row].feature;
        const auto it = onlinePicks.find(name);
        return it != onlinePicks.end() ? it->second : FeatureSetting(name.c_str());
    };
    online.setValue = [this, running](size_t row, int value) {
        if (!net || row >= onlineRows.size()) return;
        const OnlineRowOf &r = onlineRows[row];
        switch (r.kind) {
        case OnlineRow::Pick: // (this player's own fighter: an event, so both have it)
            onlinePicks[r.feature] = value;
            net->Command(r.feature + "=" + std::to_string(value));
            break;
        case OnlineRow::Host: // (the host's option for both: an event, from its frame on)
            if (!net->Hosting()) return;
            onlinePicks[r.feature] = value;
            net->Command("set=" + r.feature + ":" + std::to_string(value));
            break;
        case OnlineRow::Own:
            SetFeatureValue(r.feature.c_str(), value);
            if (!ownFeatures.empty()) ownFeatures[r.feature] = value;
            return;
        case OnlineRow::Fixed: return;
        }
        // (the mode starts again when the menu closes; not for Widescreen, which only changes how much of the court is shown)
        if (r.mode != 0 && r.mode == running && r.feature != "court_wide") onlineChanged = true; // (the Ball battle's Widescreen: shown at once)
    };
    online.leave = net->Hosting() && hostedFromMenu ? "Leave the match (play alone)" : "Leave the match";
    online.leaveDescription = net->Hosting() && hostedFromMenu ? "Ends the match for both: your own game comes back, still hosted."
                                                               : "Ends the match for both players.";
    menu.OpenOnline(std::move(online));
}

// The teams of a layout, as the menu and the chat say them: the left's (its first, then its second), then the right's
// (SidePlayer: the game's teams); in a match of two, player 1 then player 2
std::string Port::TeamsSaid(const Netplay::Layout &layout) const {
    std::string who[Machine::kMaxPlayers];
    for (int m = 0; net && m < net->Machines(); ++m) {
        for (int person = 0; person < net->People(m); ++person) {
            const std::string name = net->MachineName(m);
            const int player = layout[m][person];
            if (player < 0 || player >= Machine::kMaxPlayers) continue;
            who[player] = name.empty() ? (m == net->Local() && !net->Watching() ? "You" : "Machine " + std::to_string(m + 1))
                                       : name;
            if (net->People(m) > 1) who[player] += " (" + std::to_string(person + 1) + ")";
        }
    }
    const int players = net ? net->Players() : 2;
    std::string said;
    for (int side = 0; side < 2; ++side) {
        if (side) said += " vs ";
        for (int place = 0; place < 2; ++place) {
            const int player = SidePlayer(side, place, players);
            if (player >= 0) said += (place ? " + " : "") + who[player];
        }
    }
    return said;
}

bool Port::OnlineResetHere() const {
    return net && !connecting && !net->Watching() && net->Players() == 2;
}

void Port::OnlineResetGame() {
    if (OnlineResetHere()) net->Command("reset=1");
}

void Port::OnlineCommand(size_t index) {
    if (net && index < onlineActions.size()) {
        onlineActions[index]();
    } else {
        menu.Close();
    }
}

void Port::LeaveQuestion(unsigned pressed) {
    if (pressed & recomp::kMenuConfirm) {
        LeaveOnline();
    } else if (pressed & recomp::kMenuBack) {
        leaving = false;
    }
}

// What the events that have come or been made say, on the screen as the chat's lines do: the host's mode, a player's
// fighters
void Port::HearEvents() {
    for (const auto &[player, text] : net->TakeEvents()) {
        if (text.rfind("hello,", 0) == 0) {
            continue; // (a player's own fighters as they came in with: not news)
        }
        const std::string name = net->MachineName(player);
        const std::string who = !net->Watching() && player == net->Local() ? "You"
                                : name.empty() ? (player == 0 ? "The host" : "Player " + std::to_string(player + 1)) : name;
        for (size_t at = 0; at < text.size();) {
            const size_t comma = std::min(text.find(',', at), text.size());
            const std::string item = text.substr(at, comma - at);
            at = comma + 1;
            const size_t eq = item.find('=');
            if (eq == std::string::npos) {
                continue;
            }
            const std::string name = item.substr(0, eq);
            const int value = atoi(item.c_str() + eq + 1);
            std::string said;
            if (name == "set" && player == 0) {
                // (the host's option of a mode's page: "The host set Hit boxes: On")
                const size_t colon = item.find(':', eq);
                const Feature *feature = FindFeature(item.substr(eq + 1, colon == std::string::npos ? std::string::npos : colon - eq - 1));
                const int to = colon == std::string::npos ? -1 : atoi(item.c_str() + colon + 1);
                if (OnlineHostRow(feature) && to >= 0) {
                    const std::string choice = feature->choices.empty() ? (to ? "On" : "Off")
                                               : to < static_cast<int>(feature->choices.size()) ? feature->choices[to] : "";
                    if (!choice.empty()) said = who + " set " + feature->title + ": " + choice;
                }
            } else if (name == "again" && (player == 0 || player == 1)) {
                said = who + " changed the settings: the mode starts again";
            } else if (name == "reselect" && (player == 0 || player == 1) && OnlineReselectHere()) {
                const bool own = !net->Watching() && player == net->Local();
                said = value ? who + (own ? " asked" : " asks") + " to pick characters again" +
                                   (own ? " (when the other player agrees)" : ": Esc, Pick characters again to agree")
                             : who + (own ? " took back" : " took back") + " the ask to pick characters again";
            } else if (Netplay::Layout layout{}; name == "seats" && player == 0 && net->SeatEvent(item, layout)) {
                // (the host moved the people: the win streaks were the sides', and start again; the set's score does
                // too, Netplay::Frame)
                streak[0] = streak[1] = 0;
                said = "Teams: " + TeamsSaid(layout);
            } else if (name == "reset" && (player == 0 || player == 1)) {
                said = who + " reset the game";
            } else if (name == "restart") {
                said = who + " started the round over";
            } else if (name == "mode" && player == 0 && OnlineModeHere(value)) {
                said = who + (value == 0 ? " went back to Versus" : std::string(" started ") + kOnlineModes[value]);
            } else if (const Feature *feature = FindFeature(name); feature && OwnRow(net->Player(player, 0), name) && value >= 0 &&
                                                                    value < static_cast<int>(feature->choices.size())) {
                said = who + (player == net->Local() ? " picked " : " picked ") + feature->choices[value] +
                       (name.rfind("court", 0) == 0 ? " (Ball battle)" : " (Tag team)");
            }
            if (!said.empty()) {
                fprintf(stderr, "online: %s\n", said.c_str());
                AddChat(said, tick + kChatTicks, !net->Watching() && player == net->Local());
            }
        }
    }
}

bool Port::StartOnline(std::string &error) {
    if (opt.rollbackTest || !opt.moviePlay.empty() || !opt.stateLoad.empty()) {
        error = "online play: not with --rollback-test, --movie or --state-load";
        return false;
    }
    if (!opt.net.watching) ApplyOnlineSettings(opt.net, opt, false, AheadChosen());
    LobbyReady(opt.net);
    net = std::make_unique<Netplay>(opt.net);
    zoom.Forbid(); // (both players see the whole picture, as the board shows it)
    if (opt.headless && !net->Arcade()) {
        if (!net->Connect(*this, error)) {
            net.reset();
            return false;
        }
        Matched();
        return true;
    }
    if (!net->Begin(*this, error)) {
        net.reset();
        return false;
    }
    connecting = true;
    return true;
}

// ArcadeRecomp: the lobby (host_say.h). For another number of players the board starts anew: some are set for as many
void Port::LobbyReady(Netplay::Settings &settings) {
    const bool host = settings.hosting && !settings.watching;
    const int most = host && !settings.solo && !settings.arcade && !opt.headless ? arcaderecomp::LobbyMost() : 0;
    settings.lobby = most > 0;
    settings.most = std::max(2, most);
    arcaderecomp::LobbyBegin(host, most, [this](int players) {
        SetFeatureForNow("online_players", players - 2);
        machine->Reset();
        machine->audio.clear();
    });
}

bool Port::AskedMeanwhile() const {
    return !net && waitingHost && !opt.headless && arcaderecomp::DoorAsks();
}

ag::lobby::View Port::LobbyNow() const {
    ag::lobby::View view;
    if (const Netplay *on = net ? net.get() : waitingHost.get()) {
        view = arcaderecomp::LobbyView(*on);
        view.line = recomp::Tr(on->waiting);
        if (!on->Invited().empty()) {
            view.note = InvitationLine(*on);
        }
    } else {
        view.line = "Joining again in a moment";
    }
    if (!rejoin.empty() && view.inside() < 2) {
        view.note = recomp::Tr(rejoin);
    }
    view.title = PlayedName();
    return view;
}

void Port::LobbyDo(const ag::lobby::Choice &choice) {
    if (Netplay *on = net ? net.get() : waitingHost.get(); on && on->Hosting()) {
        arcaderecomp::LobbyDo(*on, choice);
    }
}

void Port::Again(const std::string &why) {
    MatchEnd();
    Netplay::Settings settings = opt.net;
    if (net && net->Hosting()) {
        // (the same code for them to come back with; and the game from the board's reset, which the other side is sent)
        if (!net->code.empty()) {
            settings.renewCode = net->code.substr(0, 3) + net->code.substr(4);
            settings.renewSecret = net->Secret();
        }
        // (the invited player is not invited again: they had the match, and know its code)
        settings.invite.clear();
        settings.inviteName.clear();
        opt.net = settings;
        EndSessionFeatures();
        machine->Reset();
        machine->audio.clear();
    }
    fprintf(stderr, "online: %s Waiting for the match again.\n", why.c_str());
    rejoin = why;
    cameIn = false;
    frame = 0;
    net.reset(); // (the socket closed: the host's port is free for the new one)
    LobbyReady(settings);
    net = std::make_unique<Netplay>(settings);
    connecting = true;
    std::string error;
    if (!net->Begin(*this, error)) {
        fprintf(stderr, "online: %s\n", error.c_str());
        net.reset();
        againAt = tick + 180;
    }
}

// --net-arcade: a frame of the host's own play while it waits, player 1's controls only (the other players' are the
// one who comes's); counted as the match's are, from the first frame of the play
void Port::ArcadeFrame() {
    for (int player = 1; player < Machine::kMaxPlayers; player++) {
        pad[player] = 0;
    }
    RunFrame();
}

void Port::Matched() {
    MatchStop(false);
    MatchEnd();
    if (!opt.movieRecord.empty()) {
        recMovie.BeginRecording();
        recMovie.fromTitle = startedAtTitle;
    }
    startedAtTitle = false;
    connecting = false;
    namesFrom = tick;
    if (net && !net->Watching()) { // (ArcadeRecomp: the others are people played with from now on)
        for (int m = 0; m < net->Machines(); ++m) {
            if (m != net->Local()) arcaderecomp::DoorRemember(net->MachineName(m));
        }
    }
    onlinePickLog.clear();
    onlinePicks.clear();
    onlineOptionLog.clear();
    onlineSetupLog[0].clear();
    onlineSetupLog[1].clear();
    onlineModeLog.clear();
    onlineReselect = {};
    onlineSetupSent = false;
    onlineChanged = false;
    net->BeginSet();
    chatHintUntil = tick + kChatTicks;
    // (widescreen turned off for the match: said, so that the 4:3 picture is not taken for a fault)
    if (net->WidescreenOff()) {
        AddChat(recomp::Tr("Widescreen is off for this match: it is on only when every player has it on."), tick + kChatTicks, false);
    }
    // (the host's player, playing while it waited, is in already; the joining side is told so in the welcome)
    cameIn = net->Watching() || (net->Arcade() && cameIn);
    otherIn = net->Watching() || (!net->Hosting() && net->HostIn());
    std::string names;
    for (int player = 0; player < Machine::kMaxPlayers; player++) {
        if (net->MachineOf(player) >= 0) {
            const std::string name = net->Name(player);
            names += (names.empty() ? "" : ", ") + std::string("player ") + std::to_string(player + 1) + " " + (name.empty() ? "(no name)" : name);
        }
    }
    fprintf(stderr, "online: %s\n", names.c_str());
    if (net->Arcade()) {
        fprintf(stderr, "online: the match begins after %llu frames of the host's play\n", static_cast<unsigned long long>(frame));
    }
    streak[0] = streak[1] = 0;
    rejoin.clear();
    frame = net->Watching() ? net->WatchStart() : 0; // viewers begin at a confirmed snapshot
    // (the hashes compared leave out the picture: frames run again are not drawn)
    opt.hashNoPicture = true;
    if (net->Local() != 0) {
        opt.eepromPath.clear(); // (the board settings are the host's, for this match: the player's own are left as they are)
    }
    machine->SetBoardTiming(BoardTimingWanted());
    SoundtrackFollow();
    matches.wasFighting = true; // (a fight of the host's own, played while it waited, is not the match's: match_replay.h)
}

// The port's rapid fire: a button the player holds is the game's pressed for two frames and let go for two, from
// the frame it goes down (so the first press is not held back). Movies keep what the player held.
void Port::RapidFire() {
    const int choice = FeatureValue("rapid_fire");
    const uint16_t buttons = choice == 1 ? kPunch1 : choice == 2 ? (kPunch1 | kPunch2 | kPunch3 | kKick1 | kKick2 | kKick3) : 0;
    for (int player = 0; player < Machine::kMaxPlayers; player++) {
        for (int bit = 0; bit < 16; bit++) {
            const uint16_t mask = static_cast<uint16_t>(1u << bit);
            if (!(buttons & mask) || !(machine->players[player] & mask)) {
                rapidHeld[player][bit] = 0;
                continue;
            }
            if ((rapidHeld[player][bit]++ / 2) % 2) {
                machine->players[player] &= static_cast<uint16_t>(~mask);
            }
        }
    }
}

// CPS2RECOMP_CALL_LOG=FROM:TO:FILE (with --cpu interp): every jsr and bsr the game's 68000 runs in frames FROM to TO,
// by where it goes: how often, and from where (for finding a game's routines a frame, docs/NATIVE_VIDEO.md)
namespace {
    std::map<uint32_t, std::map<uint32_t, uint64_t>> g_calls;
    uint64_t g_callFrom = 0, g_callTo = 0;
    std::string g_callFile;
    uint32_t g_callTask = 0; // (CPS2RECOMP_CALL_TASK=ADDR: a long of work RAM, the task record running: its number, 1 the first, kept with each)
    const uint8_t *g_callRam = nullptr;
    // (CPS2RECOMP_CALL_ORDER=FILE: each call too, in the order made, with its frame)
    FILE *g_callOrder = nullptr;
    uint64_t g_callFrame = 0;
    void LogCall(uint32_t from, uint32_t to) {
        if (g_callOrder) {
            fprintf(g_callOrder, "%llu %06X %06X\n", static_cast<unsigned long long>(g_callFrame), from & 0xFFFFFF, to & 0xFFFFFF);
        }
        uint32_t task = 0;
        if (g_callTask && g_callRam) {
            const uint8_t *p = &g_callRam[g_callTask & 0xFFFF];
            task = ((static_cast<uint32_t>(p[2] << 8 | p[3]) & 0x1FF) / 0x20 + 1) << 24; // (the record's number, 1 the first)
        }
        g_calls[to & 0xFFFFFF][(from & 0xFFFFFF) | task]++;
    }
    void WriteCalls() {
        FILE *out = g_callFile.empty() ? nullptr : fopen(g_callFile.c_str(), "w");
        if (!out) {
            return;
        }
        for (const auto &[to, froms] : g_calls) {
            uint64_t all = 0;
            for (const auto &[from, n] : froms) {
                all += n;
            }
            fprintf(out, "%06X %llu", to, static_cast<unsigned long long>(all));
            for (const auto &[from, n] : froms) {
                if (from >> 24) {
                    fprintf(out, " %06X(task %02X):%llu", from & 0xFFFFFF, from >> 24, static_cast<unsigned long long>(n));
                } else {
                    fprintf(out, " %06X:%llu", from, static_cast<unsigned long long>(n));
                }
            }
            fprintf(out, "\n");
        }
        fclose(out);
    }
}

void Port::RunFrame() {
    if (!opt.matchPlay.empty() && !matches.playing) {
        // (--match-replay FILE: played from the first frame)
        std::string why;
        if (!MatchPlay(opt.matchPlay, why)) {
            fprintf(stderr, "replay: %s\n", why.c_str());
            shotSaid = recomp::Tr(why); // (started from the launcher's Tools: the player is told)
            shotTicks = 4 * kSpeedTicks;
            if (opt.exportVideo) {
                quit = true; // (nothing to export: not exportDone, so not saved)
            }
        }
        opt.matchPlay.clear();
    }
    if (static const char *log = getenv("CPS2RECOMP_CALL_LOG"); log && g_callFile.empty()) {
        unsigned long long from = 0, to = 0;
        char file[1024] = {};
        if (sscanf(log, "%llu:%llu:%1023s", &from, &to, file) == 3) {
            g_callFrom = from;
            g_callTo = to;
            g_callFile = file;
        }
        if (const char *order = getenv("CPS2RECOMP_CALL_ORDER")) {
            g_callOrder = fopen(order, "w");
        }
        if (const char *task = getenv("CPS2RECOMP_CALL_TASK")) {
            g_callTask = static_cast<uint32_t>(strtoul(task, nullptr, 16));
            g_callRam = machine->ram.data();
        }
    }
    g_callFrame = frame;
    SyncBoardFreePlay(false); // (before every frame, a fast-forward's too: not once a tick, which runs as many as it may)
    if (!g_callFile.empty()) {
        machine->cpu.callLog = frame >= g_callFrom && frame <= g_callTo ? LogCall : nullptr;
    }
    ClearSpareRan();
    SoundtrackFollow();
    machine->SetBoardTiming(BoardTimingWanted());
    if (!opt.moviePlay.empty() && playMovie.fromTitle && frame == 0 && machine->frame == 0) {
        // (an online match's record, begun at the title: the board's reset taken there first, as the match was)
        OnlineSkipIntro();
    }
    // (with a movie and made-up play both, the movie plays up to the made-up play's first frame: a check's way into a fight)
    if (!opt.moviePlay.empty() && !(opt.autoPlay && frame >= opt.autoFrom)) {
        // (the change at this frame or the last before it: the same as each change in turn, and right after the
        // frame count goes back, rewind's or the practice point's)
        auto it = playMovie.changes.upper_bound(frame);
        if (it != playMovie.changes.begin()) {
            --it;
            if (it->first == frame || frame != movieNext) {
                std::copy(it->second.begin(), it->second.end(), pad);
            }
        }
        movieNext = frame + 1;
    } else if (opt.autoPlay) {
        // Made-up play, to reach as much of the game as it can: coins and start buttons now and then, sticks
        // and buttons at random, held for random lengths of time. The same seed gives the same run.
        if (frame >= opt.autoFrom) {
            for (int p = 0; p < opt.autoPlayers; p++) {
                if (Random(autoState) % 8 == 0) {
                    uint16_t held = 0;
                    const uint64_t r = Random(autoState);
                    static const uint16_t kSticks[] = {0, kLeft, kRight, kUp, kDown, kLeft | kDown, kRight | kDown,
                                                       kLeft | kUp, kRight | kUp, 0, kRight, kLeft};
                    held |= kSticks[r % 12];
                    held |= static_cast<uint16_t>((r >> 8) & (r >> 16) & 0x3F0); // punches and kicks
                    if ((r >> 32) % 24 == 0) {
                        held |= kStart;
                    }
                    if ((r >> 40) % 96 == 0) {
                        held |= kCoin;
                    }
                    autoPad[p] = held;
                }
            }
            std::copy(std::begin(autoPad), std::end(autoPad), pad);
        }
    }
    if (!opt.movieRecord.empty() && !net && memcmp(pad, lastRecorded, sizeof(pad)) != 0) { // (online: Netplay records both players)
        std::copy(std::begin(pad), std::end(pad), recMovie.changes[frame].begin());
        memcpy(lastRecorded, pad, sizeof(pad));
    }
    // (tests: --menu-close FRAME: online, the match's menu left open by --menu closed then, as Esc closes it)
    if (net && opt.menuClose && frame == opt.menuClose && menu.OnlineOpen()) {
        menu.Close();
    }
    // (tests: --menu FRAME:KEYS[:shot.png]: the menu opened at that frame and those buttons pressed in it:
    // u d l r, a for a button, b for Back, q and e for the tab before and after, x for an option's default, h for a
    // hotkey, k to give it F3 then, c to close the menu and press F3 in the game, which says what it did on stderr)
    if (!opt.menuTest.empty() && strtoull(opt.menuTest.c_str(), nullptr, 10) == frame) {
        const auto MenuTestKey = [this](char key) {
            SDL_Event f3{};
            f3.type = SDL_EVENT_KEY_DOWN;
            f3.key.scancode = SDL_SCANCODE_F3;
            switch (key) {
            case 'h': return menu.Press(recomp::kMenuHotkey);
            case 'k': menu.HotkeyListen(f3, [](recomp::Hotkey) { return std::string(); }); return Menu::Action::None;
            case 'c':
                menu.Close();
                fprintf(stderr, "hotkey: %s\n", menu.HotkeyPress(f3).c_str());
                return Menu::Action::None;
            case 'b': return menu.Press(recomp::kMenuBack);
            case 'q': return menu.Press(recomp::kMenuTabPrev);
            case 'e': return menu.Press(recomp::kMenuTabNext);
            case 'x': return menu.Press(recomp::kMenuDefault);
            default: return menu.Buttons(key == 'u' ? kUp : key == 'd' ? kDown : key == 'l' ? kLeft : key == 'r' ? kRight : key == 'a' ? kPunch1 : 0);
            }
        };
        const size_t first = opt.menuTest.find(':'), second = opt.menuTest.find(':', first + 1);
        const std::string keys =
            opt.menuTest.substr(first + 1, second == std::string::npos ? std::string::npos : second - first - 1);
        if (net && !connecting) {
            // (online: the match's menu, over the game, which goes on; it is left open, as the player would leave it)
            OpenOnlineMenu();
            for (const char key : keys) {
                MenuAct(MenuTestKey(key));
            }
            if (second != std::string::npos) {
                std::vector<uint32_t> pixels;
                Shown(pixels);
                WritePng(opt.menuTest.substr(second + 1).c_str(), pixels.data(), static_cast<uint32_t>(ShownWidth()), Video::kHeight);
            }
            opt.menuTest.clear();
        }
        if (!opt.menuTest.empty()) {
            menu.Open(true);
            for (const char key : keys) {
                MenuAct(MenuTestKey(key));
            }
            if (second != std::string::npos && menu.IsOpen()) {
                std::vector<uint32_t> pixels;
                uint32_t width = 0, height = 0;
                // (CPS2RECOMP_MENU_SIZE=WxH: at that size, as on a screen of it; the menu compact as the Arcade monitor page says)
                int wantWidth = 0, wantHeight = 0;
                if (const char *size = getenv("CPS2RECOMP_MENU_SIZE")) {
                    sscanf(size, "%dx%d", &wantWidth, &wantHeight);
                }
                menu.SetCompact(CompactMenuChosen() || (wantHeight > 0 && wantHeight < 2 * Video::kHeight && port::ArcadeResolution() != port::ArcadeMode::Off));
                MenuPicture(pixels, width, height, wantWidth, wantHeight);
                menu.Draw(pixels.data(), static_cast<int>(width), static_cast<int>(height));
                WritePng(opt.menuTest.substr(second + 1).c_str(), pixels.data(), width, height);
            }
            menu.Close();
        }
    }
    memcpy(machine->players, pad, sizeof(pad));
    RapidFire();
    if (coinFrames > 0) {
        coinFrames--;
        machine->players[0] |= kCoin;
    }
    if (start2Frames > 0) {
        start2Frames--;
        machine->players[1] |= kStart;
    }
    machine->serviceButton = service && !net;
    machine->testSwitch = !net && (test || testFrames > 0 || (frame >= opt.testFrom && frame < opt.testTo));
    if (testFrames > 0) {
        testFrames--;
    }
    uint16_t pressed[Machine::kMaxPlayers]; // (for run-ahead's frames)
    memcpy(pressed, machine->players, sizeof(pressed));
    // (Early frame: kept to be run again, where a press started it)
    uint16_t whole[Machine::kMaxPlayers]; // (--early-test: the controls it is run again with)
    memcpy(whole, pressed, sizeof(whole));
    bool keepEarly = early.started;
    early.started = early.pending = false;
    memcpy(early.before, early.read, sizeof(early.before));
    if (opt.earlyTest) {
        for (int p = 0; p < Machine::kMaxPlayers; p++) {
            // (what the frame's press had first: one of its buttons alone, its buttons without its direction, or the other way)
            const uint16_t changed = pressed[p] ^ early.before[p];
            const uint16_t buttons = changed & kEarlyButtons, directions = changed & kEarlyDirections;
            const uint16_t later = !buttons ? 0 : !directions ? buttons & (buttons - 1) : (frame + p) % 2 ? directions : buttons;
            pressed[p] ^= later;
            keepEarly = keepEarly || later;
        }
    }
    memcpy(early.read, pressed, sizeof(early.read));
    keepEarly = keepEarly && EarlyMay();
    if (opt.earlyTest && !keepEarly) {
        memcpy(pressed, whole, sizeof(pressed));
        memcpy(early.read, whole, sizeof(early.read));
    }

    std::string path, error;
    if (!net && AtFrame(opt.stateLoad, frame, path)) {
        const bool loaded = LoadState(path, error);
        if (!loaded) {
            fprintf(stderr, "%s\n", error.c_str());
        }
        if (opt.goOn) { // (the launcher's Continue: the player is told)
            opt.stateLoad.clear();
            Say(loaded ? "CONTINUED WHERE YOU LEFT OFF" : "COULD NOT CONTINUE: STARTED FROM THE BEGINNING");
        }
    }
    if (net && connecting) {
        Step(pressed); // (--net-arcade: the host playing while it waits)
        cameIn = cameIn || (pressed[0] & kStart);
    } else if (net) {
        net->Frame(*this, pressed, keepEarly); // (this machine's player plays with player 1's controls; a second with player 2's)
        for (int person = 0; person < net->People(net->Local()); person++) {
            cameIn = cameIn || (pressed[person] & kStart);
        }
        // (the other side of the screen's panel, as the game had it: tag team's routing, fight/tag.h, done; and every
        // other machine's people as they held their controls before the routing, since a side's panel carries only the
        // Start of its person on point and its partner's then)
        const int side = ScreenSide(net->Player(net->Local(), 0));
        otherIn = otherIn || (side >= 0 && (machine->players[1 - side] & kStart));
        for (int player = 0; player < Machine::kMaxPlayers && !otherIn; player++) {
            const int at = net->MachineOf(player);
            otherIn = at >= 0 && at != net->Local() && (tag::Held(player) & kStart);
        }
    } else if (opt.rollbackTest) {
        RollbackFrame(pressed);
    } else {
        early.attempt = practice.attempt.size();
        if (!matches.playing) {
            PracticeInput(pressed); // (the practice point's replay, and its attempt's controls: port.h, Practice)
        }
        MatchBefore(pressed);   // (match replays': the match kept, or the replay's controls: match_replay.h)
        ReplayKeep(pressed);    // (the instant replay's: the state now and then, the controls every frame)
        RewindKeep(pressed);    // (rewind's: a state every few frames)
        if (keepEarly) {
            KeepState(early.state);
        }
        Step(pressed);
        MatchAfter();
    }
    frame++;
    timer.Frame(); // (the speedrun timer's game time: run_timer.h)
    if (scores.Any()) {
        // (the kept ranking: the player's own again after an online match or a replay; watched for a score made with
        // a cheat or in a mode; written every five seconds where it is new)
        const bool on = ScoresOn();
        if (on && !scoresWereOn) {
            ScoresPutOver();
        }
        scoresWereOn = on;
        if (on) {
            scores.AfterFrame(ScoresFair());
            if (frame % 300 == 0) {
                SaveScores(false);
            }
        }
    }
    // (the board's settings memory, too: a game that is ended from outside keeps what was set)
    if (frame % 300 == 0 && machine->eeprom.changed && !opt.eepromPath.empty() && !opt.headless && !opt.exportVideo && !net) {
        const uint8_t *now = reinterpret_cast<const uint8_t *>(machine->eeprom.words);
        const size_t size = sizeof(machine->eeprom.words);
        if (eepromKept.size() != size || memcmp(eepromKept.data(), now, size)) {
            if (WriteWhole(opt.eepromPath, now, size)) {
                eepromKept.assign(now, now + size);
            }
        }
    }
    early.pending = keepEarly && !SpareRan();
    if (opt.earlyTest && early.pending) {
        EarlyAmend(whole);
        early.pending = false;
        memcpy(pressed, whole, sizeof(pressed));
    }
    if (!opt.layerLog.empty()) {
        // FROM:ADDR:FILE (ADDR in hex, a word of work RAM: the camera's place). For every frame from FROM on, the frame's
        // number (4 bytes), the word (2), the picture's width (2), then Video::LayerLine for each scroll screen's lines
        // (tools/stage_ends.py reads it). The probe is set from the start, so the frame just run filled it.
        static Video::LayerLine probe[3][Video::kHeight];
        static FILE *file = nullptr;
        static uint64_t from = 0;
        static uint32_t word = 0;
        if (!machine->video.layerProbe) {
            const size_t colon = opt.layerLog.find(':'), colon2 = opt.layerLog.find(':', colon + 1);
            from = strtoull(opt.layerLog.c_str(), nullptr, 10);
            word = static_cast<uint32_t>(strtoul(opt.layerLog.c_str() + colon + 1, nullptr, 16)) & 0xFFFF;
            file = fopen(opt.layerLog.c_str() + colon2 + 1, "wb");
            machine->video.layerProbe = probe;
        } else if (file && frame >= from) {
            const uint32_t number = static_cast<uint32_t>(frame);
            const uint16_t head[2] = {static_cast<uint16_t>(machine->ram[word] << 8 | machine->ram[word + 1]),
                                      static_cast<uint16_t>(machine->video.Width())};
            fwrite(&number, 4, 1, file);
            fwrite(head, 2, 2, file);
            fwrite(probe, sizeof(probe), 1, file);
            fflush(file);
        }
    }
    // (for finding things out: --poke ADDR=BYTE,... every frame; --dump-ram FRAME:file)
    if (!opt.poke.empty()) {
        const char *at = opt.poke.c_str();
        while (*at) {
            char *end;
            const uint32_t address = static_cast<uint32_t>(strtoul(at, &end, 16));
            if (*end != '=') {
                break;
            }
            SetRam8(address, static_cast<uint8_t>(strtoul(end + 1, &end, 16)));
            at = *end == ',' ? end + 1 : end;
        }
    }
    if (!opt.trace.empty()) {
        // LOW-HIGH:FILE (hex addresses): those bytes of work RAM (or of the video memory, 900000-92FFFF) after every
        // frame, one frame after another
        static FILE *file = nullptr;
        static uint32_t low = 0, high = 0;
        if (!file) {
            const size_t dash = opt.trace.find('-'), colon = opt.trace.find(':');
            low = static_cast<uint32_t>(strtoul(opt.trace.c_str(), nullptr, 16)) & 0xFFFFFF;
            high = static_cast<uint32_t>(strtoul(opt.trace.c_str() + dash + 1, nullptr, 16)) & 0xFFFFFF;
            if (low < kVideoRamLow || low >= kVideoRamHigh) {
                low &= 0xFFFF;
                high &= 0xFFFF;
            }
            file = fopen(opt.trace.c_str() + colon + 1, "wb");
        }
        if (file && high >= low) {
            fwrite(Ram(low), 1, high - low + 1, file);
            fflush(file);
        }
    }
    for (const std::string &dump : opt.dumpRam) {
        if (!AtFrame(dump, frame, path)) {
            continue;
        }
        WriteFile(path, machine->ram.data(), machine->ram.size());
        // (and beside it the video memory, and the video chips' and object registers as 16-bit words)
        WriteFile(path + ".video", machine->videoRam.data(), machine->videoRam.size());
        WriteFile(path + ".objects", machine->objectRam.data(), machine->objectRam.size());
        std::vector<uint16_t> regs(machine->cpsA, machine->cpsA + 32);
        regs.insert(regs.end(), machine->cpsB, machine->cpsB + 32);
        regs.insert(regs.end(), machine->objectRegs, machine->objectRegs + 6);
        WriteFile(path + ".regs", regs.data(), regs.size() * 2);
    }
    if (AtFrame(opt.stateSave, frame, path) && !SaveState(path, error)) {
        fprintf(stderr, "%s\n", error.c_str());
    }
    if (hashFile && !opt.rollbackTest && !net) { // (RollbackFrame and online play log a frame when it is confirmed)
        fprintf(hashFile, "%llu %08x\n", static_cast<unsigned long long>(frame), StateHash());
    }
    if (!net) {
        memcpy(machine->players, pressed, sizeof(pressed));
        LagMeasure();
        RunAhead();
    } else if (uint16_t shown[Machine::kMaxPlayers]; net->ShownFrame(shown)) {
        memcpy(machine->players, shown, sizeof(shown));
        LagMeasure();
        RunAhead();
    }
    // (the scene clip's frame: the picture shown, run-ahead's or not, and the records it was drawn from)
    if (scene.Recording()) {
        scene.Frame(*machine);
        menu.recordingClip = scene.Recording();
    }
    StageSweepFrame();
    guest_stages::LookFrame(*machine);
    // (--make-side-art: each of this run's moments at its frame, the picture cut to its part: side_art.h)
    if (const auto [first, last] = sideArtAt.equal_range(frame); first != last) {
        const int across = ShownWidth();
        // (the board's picture as the machine drew it, with nothing of the port's over it; a turned game's stood upright, as the
        // window shows it: its moments' places are in that picture)
        const bool upright = TheGame().vertical;
        auto stand = [&](const std::vector<uint32_t> &board, std::vector<uint32_t> &out) {
            if (upright) {
                TurnPicture(board.data(), across, out);
            } else {
                out = board;
            }
        };
        const int w = upright ? +Video::kHeight : across, h = upright ? across : +Video::kHeight;
        std::vector<uint32_t> shown;
        stand(std::vector<uint32_t>(machine->Picture(), machine->Picture() + static_cast<size_t>(across) * Video::kHeight), shown);
        // (a moment's "layers": the scene export's layers it names laid over the backdrop, nothing else: side_art.h)
        SceneExport::Scene layered;
        const bool tookLayers = SceneExport::Take(*machine, layered);
        if (tookLayers && std::getenv("SIDE_ART_LAYERS")) { // (a dev aid: the layers each moment's frame has, for writing "layers")
            std::string names;
            for (const SceneExport::Layer &layer : layered.layers) {
                size_t drawn = 0;
                for (const uint32_t pixel : layer.pixels) {
                    drawn += pixel >> 24 ? 1 : 0;
                }
                names += " " + layer.name + "=" + std::to_string(drawn);
            }
            fprintf(stderr, "side art layers: frame %llu:%s\n", static_cast<unsigned long long>(frame), names.c_str());
        }
        for (auto it = first; it != last; ++it) {
            const SideArtMoment &m = sideArtPlan.moments[it->second];
            std::vector<uint32_t> own;
            if (m.Layered()) {
                bool any = false;
                std::vector<uint32_t> board;
                if (tookLayers && layered.width == across && layered.height == Video::kHeight) {
                    board.assign(static_cast<size_t>(layered.width) * layered.height, layered.backdrop | 0xFF000000u);
                    for (const SceneExport::Layer &layer : layered.layers) {
                        if (layer.empty || !SideArtLayerWanted(m.layers, layer.name)) {
                            continue;
                        }
                        any = true;
                        for (size_t i = 0; i < board.size(); i++) {
                            if (layer.pixels[i] >> 24) {
                                board[i] = layer.pixels[i];
                            }
                        }
                    }
                }
                if (!any) {
                    fprintf(stderr, "side art: %s: no layer of \"%s\" in the picture (frame %llu)\n", m.file.c_str(), m.layers.c_str(),
                            static_cast<unsigned long long>(frame));
                    continue;
                }
                stand(board, own);
            }
            if (SaveSideArt(opt.sideArtOut, m, m.Layered() ? own : shown, w, h)) {
                sideArtSaved++;
            } else {
                fprintf(stderr, "side art: %s not written\n", m.file.c_str());
            }
        }
    }
    if (artScan && frame % 4 == 0) { // (--art-scan: art_scan.h gets the scene's layers back to front)
        SceneExport::Scene scene;
        if (SceneExport::Take(*machine, scene)) {
            std::vector<ArtScan::Layer> layers;
            for (const SceneExport::Layer &layer : scene.layers) {
                layers.push_back({layer.name, layer.pixels.data()});
            }
            artScan->Frame(frame, scene.width, scene.height, scene.backdrop, layers);
        }
    }
    if (opt.shotEvery && frame % opt.shotEvery == 0 && frame >= opt.shotsFrom) {
        char shot[512];
        snprintf(shot, sizeof(shot), "%s%06llu.png", opt.shotPrefix.c_str(), static_cast<unsigned long long>(frame));
        std::vector<uint32_t> shown;
        Shown(shown);
        WritePng(shot, shown.data(), ShownWidth(), Video::kHeight);
    }
    // (--video gpu-check: the frame the GPU kept, drawn with the readouts over it, as the window would show it, against
    // the CPU's picture with the readouts: gpu_picture.h)
    if (g_gpuPicture && g_gpuPicture->CanDrawKept() && !PictureMade()) {
        std::vector<uint32_t> readouts, shown;
        Readouts(readouts);
        Shown(shown);
        g_gpuPicture->CheckShown(readouts.data(), shown.data(), ShownWidth());
    }
}

void Port::Finish() {
    MatchEnd();
    WriteCalls();
    guest_stages::Report(stderr);
    if (g_callOrder) {
        fclose(g_callOrder);
    }
    if (net) {
        net->Leave(); // (ArcadeRecomp: before the match has begun too: those in the lobby, or its host, are told)
        if (!connecting) {
            net->Report(true);
        }
    } else if (waitingHost) {
        waitingHost->Leave(false);
    }
    if (hashFile) {
        fclose(hashFile);
    }
    autoAhead.Report(stderr);
    if (early.again) {
        fprintf(stderr, "early frame: %llu frames run again for what was pressed together\n", static_cast<unsigned long long>(early.again));
    }
    if (opt.rollbackTest) {
        const RollbackTest &t = rollbackTest;
        const auto ms = [](double total, uint64_t count) { return count ? 1000 * total / count : 0.0; };
        fprintf(stderr, "rollback test: %llu rollbacks, %llu frames run again, at most %llu at once\n",
                static_cast<unsigned long long>(t.rollbacks), static_cast<unsigned long long>(t.rerun),
                static_cast<unsigned long long>(t.most));
        std::vector<float> times = t.frameTimes;
        std::sort(times.begin(), times.end());
        const auto at = [&](double part) { return times.empty() ? 0.0 : 1000.0 * times[static_cast<size_t>(part * (times.size() - 1))]; };
        const size_t over = static_cast<size_t>(times.end() - std::upper_bound(times.begin(), times.end(), 1.0f / Machine::kFramesPerSecond));
        fprintf(stderr, "rollback test: a frame %.3f ms, keeping %.3f ms, putting back %.3f ms, state %zu bytes\n",
                ms(t.stepTime, t.steps), ms(t.keepTime, t.keeps), ms(t.putBackTime, t.putBacks), t.stateSize);
        fprintf(stderr, "rollback test: a frame with its rollback: half under %.2f ms, 99%% %.2f ms, 99.9%% %.2f ms, the worst %.2f ms; "
                        "%zu of %zu over a frame's time\n", at(0.5), at(0.99), at(0.999), at(1.0), over, times.size());
    }
    if (!opt.movieRecord.empty()) {
        recMovie.Save(opt.movieRecord);
    }
    SaveScores(true);
    if (!opt.eepromPath.empty() && machine->eeprom.changed && !opt.exportVideo) { // (an export ends in the replay's game, not the player's)
        WriteWhole(opt.eepromPath, machine->eeprom.words, sizeof(machine->eeprom.words));
    }
    KeepProgress();
    if (!opt.recordEntries.empty()) {
        // The entries files: one address a line, kept sorted; ours added to what is there. The 68000's, and
        // beside it (.z80) the sound driver's.
        auto merge = [](const std::string &path, const std::vector<uint32_t> &found, const char *format) {
            std::set<uint32_t> entries;
            if (FILE *f = fopen(path.c_str(), "r")) {
                char line[64];
                while (fgets(line, sizeof(line), f)) {
                    if (line[0] != '#' && line[0] != '\n') {
                        entries.insert(static_cast<uint32_t>(strtoul(line, nullptr, 16)));
                    }
                }
                fclose(f);
            }
            const size_t before = entries.size();
            entries.insert(found.begin(), found.end());
            if (entries.size() == before && before != 0) {
                return; // (nothing new: the file is left alone)
            }
            if (FILE *f = fopen(path.c_str(), "w")) {
                fprintf(f, "# Places the game's code was seen to reach in ways the translator cannot follow\n");
                for (uint32_t e : entries) {
                    fprintf(f, format, e);
                }
                fclose(f);
            }
            fprintf(stderr, "entries: %zu new (%zu in %s)\n", entries.size() - before, entries.size(), path.c_str());
        };
        merge(opt.recordEntries, machine->cpu.newEntries, "%06X\n");
        merge(opt.recordEntries + ".z80",
              std::vector<uint32_t>(machine->soundCpu.newEntries.begin(), machine->soundCpu.newEntries.end()), "%04X\n");
    }
}

// The list --list-features writes (on Android the launcher asks the game's library for it: port/android.cpp)
// The language of the menu and the readouts (port/i18n.h): RECOMP_LANGUAGE, which the launcher sets to the one chosen
// there, else the system's
void UseLanguage() {
    AddTranslations();
    std::vector<std::string> preferred = recomp::i18n::FromEnvironment();
    int count = 0;
    if (SDL_Locale **locales = SDL_GetPreferredLocales(&count)) {
        for (int i = 0; i < count; i++) {
            preferred.push_back(std::string(locales[i]->language ? locales[i]->language : "") +
                                (locales[i]->country ? std::string("-") + locales[i]->country : std::string()));
        }
        SDL_free(locales);
    }
    recomp::i18n::SetLanguage(recomp::i18n::Resolve("", preferred));
}

// Every text the menu can show of this game (--list-text), a line each (a line break as \n): what a language's table is
// to have (port/i18n.h)
std::string MenuTextList() {
    RegisterGame();
    RegisterPortFeatures();
    std::vector<std::string> texts;
    auto add = [&](const char *text) {
        if (text && *text && std::find(texts.begin(), texts.end(), text) == texts.end()) {
            texts.push_back(text);
        }
    };
    const Game &game = TheGame();
    for (const Feature &f : game.features) {
        add(f.category);
        add(f.title);
        add(f.description);
        for (const char *choice : f.choices) {
            add(choice);
        }
    }
    for (const Command &c : game.commands) {
        add(c.category);
        add(c.title);
        add(c.description);
    }
    for (const Page &p : game.pages) {
        add(p.name);
        add(p.description);
    }
    std::string out;
    for (const std::string &text : texts) {
        for (const char c : text) {
            out += c == '\n' ? std::string("\\n") : std::string(1, c);
        }
        out += '\n';
    }
    return out;
}

std::string LauncherFeatureList() {
    RegisterGame();
    std::string definitionError;
    if (!ReadDeclaredFeatures(definitionError)) {
        fprintf(stderr, "%s\n", definitionError.c_str());
        std::exit(EXIT_FAILURE);
    }
    RegisterPortFeatures();
    std::vector<recomp::FeatureInfo> list = FeatureList();
    // (nor are the ones whose switch is on the launcher's first page: game.h, kFeatureFirstPage)
    list.erase(std::remove_if(list.begin(), list.end(), [](const recomp::FeatureInfo &f) { return f.flags & kFeatureFirstPage; }), list.end());
    // (what the launcher shows, all else being the in-game menu's alone: what has to be set before the game starts,
    // recomp-common settings.h's kFeatureLauncher. The board's own settings are its own card on the game's page, and
    // Keyboard only is on the Controllers page: launcher/src/description.cpp)
    static const char *const kInLauncher[] = {
        "window_size", "display_drawn", "display_vsync", "display_borderless", "overlay_opacity",                //  the window and how it is drawn
        "crt_output", "crt_display",                                                 // the arcade monitor's mode
        "online_first_to", "online_unlisted", "online_host_delay", "online_people",   // set before hosting
        "online_chat_private", "online_mute_spectators",              // the spectators' chat (and the match's menu)
        "online_hide_names", "online_hide_streak", "online_chat_letters", // how a match shows (port/menu.cpp: launcher only)
        "online_ping", "online_stats", "online_link_rtt", "online_delay", "online_wait_input",  // the match's readouts (and its own menu)
        // (set once: the in-game menu leaves them to the launcher, port/menu.cpp's InGameMenu)
        "socd", "slowdown", "hidden_characters", "skip_intro", "export_svg", "video_size", "video_replay", "scene_clip_length",
        "model_export_size",
    };
    for (recomp::FeatureInfo &f : list) {
        // (and a game's Advanced options: a fix for one game's own board fault, say; on its page under their own heading)
        if (f.category == kAdvanced || std::any_of(std::begin(kInLauncher), std::end(kInLauncher), [&f](const char *name) { return f.name == name; })) {
            f.flags |= recomp::kFeatureLauncher;
        }
    }
    // (a game's Advanced options last, under their own heading at the end of its features)
    std::stable_partition(list.begin(), list.end(), [](const recomp::FeatureInfo &f) { return f.category != kAdvanced; });
    return recomp::FeatureListText(list);
}

bool InCollection() {
#ifdef __ANDROID__
    return true; // (Android has only the collection's app)
#endif
    static const bool collection = [] {
        const char *base = SDL_GetBasePath();
        std::error_code missing;
        return base && !std::filesystem::exists(std::string(base) + GAME_ID "-launcher" + kExeSuffix, missing) &&
               std::filesystem::exists(std::string(base) + "cps2recomp-launcher" + kExeSuffix, missing);
    }();
    return collection;
}

} // namespace port

namespace {

void Usage() {
    fprintf(stderr,
            "%s\n"
            "  --rom PATH             the ROM set (%s): a folder with its files, or its zip, 7z or rar\n"
            "  --patched NAME         only this patched set of the game (docs/TOOLKIT.md), or \"none\" of them\n"
            "  --rom-set NAME         which of the game's sets to play (mvscj, say), when several regions' are there\n"
            "  --rom2 PATH            (a game that reads another set too) that set: a folder, zip, 7z or rar (else\n"
            "                         beside --rom, by the set's name)\n"
            "  --guest ID=PATH        (a game that runs other games' boards beside it) the set of game ID: the same\n"
            "  --eeprom FILE          where the board's settings memory is kept\n"
            "  --cpu MODE             native (translated code), blocks (the interpreter run the same way),\n"
            "                         interp (the interpreter, an instruction at a time), check\n"
            "  --sound SIDE           driver (the sound program as ordinary code), z80 (the program itself),\n"
            "                         check (both, every write to the chip compared)\n"
            "  --video SIDE           gpu (the window's picture drawn on the GPU from the records the game's video\n"
            "                         code hands over, where it can be: when the Display page's Picture drawn by\n"
            "                         says the GPU), native or cpu (drawn from those records on the CPU: the\n"
            "                         default), board (the picture from the board's registers and memories, the\n"
            "                         reference), check (the native interface the game's video code hands over\n"
            "                         compared with the board's, every record: docs/NATIVE_VIDEO.md), gpu-check\n"
            "                         (that, and each frame drawn on the GPU from it too, read back and compared)\n"
            "  --sound-test SEED[:N]  every N frames (30) a command to the sound side: each song in turn, placed\n"
            "                         some made-up way, and the other commands (with --sound check)\n"
            "  --scale N              window size, times 224 lines (else the Display page's)\n"
            "  --zoom SIZE:PLAYER     the camera zoomed from the start: SIZE 1-4 (1.25x-2x), PLAYER 1 or 2 (3: both,\n"
            "                         4: both by their distance, the panel left as it is)\n"
            "  --fullscreen  --window (a window, after --fullscreen)  --mute  --unthrottled\n"
            "  --headless             no window, no sound, as fast as it goes\n"
            "  --frames N             stop after N frames\n"
            "  --shot-every N:PFX     write PFX<frame>.png every N frames (--shots-from F: from frame F on)\n"
            "  --hash-log FILE        a line per frame with a hash of the game's state\n"
            "  --hash-picture         ... of the picture only (to compare runs whose timing is not the same)\n"
            "  --hash-no-picture      ... of all but the picture (--rollback-test then draws only the frames shown)\n"
            "  --stage-check          other games' stages: their camera checked against where it is wanted, each frame\n"
            "                         they are shown, and their picture not blank (fight/guest_stages.h)\n"
            "  --stage-look FILE      the stage viewer's pictures of its stage, for tools/stage_look.py\n"
            "  --hash-no-sound        ... and without the sound side, as online play's (to compare a match's --record)\n"
            "  --hash-game            ... without the Z80 and its own memory (to compare --sound driver and z80)\n"
"  --renderer sdl|gpu     how the picture gets to the window: SDL's GPU API unless said (or not there)\n"
            "  --present-test F.png   (headless) the run's last picture drawn by the GPU path, no window, as the\n"
            "                         Display page has it (896x672 at 4:3)\n"
            "  --present-size WxH     ... in a window this big\n"
            "  --present-every N[:P]  (headless) every N frames the picture as the window draws it, zoom and all, to P000123.png\n"
                        "  --cpu-speed N          the 68000 N times as fast as the board's: the game is never short of time\n"
            "  --movie FILE           replay an input movie\n"
            "  --match-replay FILE    play a match replay (the Replays tab's files, .c2r) from the first frame; --keys\n"
            "                         j/J HEX then hold player 1's / 2's controls to work its viewer; PmX/Y,\n"
            "                         PdX/Y, PuX/Y and PwN the mouse: moved, pressed, let go, the wheel\n"
            "  --record FILE          record an input movie\n"
            "  --auto SEED[:FROM[:N]] made-up input (from frame FROM, a --movie up to it; for N players, 2 unless said)\n"
            "  --rollback-test SEED   each frame run as online play's rollback would: the other players' controls late\n"
            "                         and guessed, and the frames guessed wrong run again (--hash-log must not change)\n"
            "  --early-test           what is pressed together first run with a part of it, then again with all, as Early\n"
            "                         frame does (--hash-log must not change)\n"
            "  --watch CODE          watch a running match without controlling any player\n"
            "  --net-spectators      hosting: allow spectators (off by default)\n"
            "  --host [PORT]          online play: wait for the other players (on UDP port PORT, 7845 unless said);\n"
            "                         the host is player 1, and its board settings and play features are the match's\n"
            "                         (with tag team's 2 vs 2, a match of four: up to three machines join)\n"
            "  --join ADDRESS[:PORT]  online play: go to the host at ADDRESS (player 2, or the next in a match of four),\n"
            "                         or CODE: the match the host's code names (the online service says where it is)\n"
            "  --net-people N         the people playing at this machine in a match of four, 1 or 2 (its player 1 and\n"
            "                         player 2 controls): the Online page's People at this machine unless said\n"
            "  --net-service URL      the online service that gives hosts codes (online/), or off\n"
            "  --net-list             (hosting) the match in the lobby, the Online card's list of open matches\n"
            "  --net-relay on|only|off  the online service's relay (TURN) for a network that stops direct connections:\n"
            "                         on beside the direct addresses (the default), only (every packet through it), off\n"
            "  --net-forward on|off   the home router asked to forward a port to the game (UPnP or NAT-PMP), as most\n"
            "                         online games do: on (the default) or off\n"
            "  --net-name NAME        ... under this name; and any machine's: shown to the other players\n"
            "  --net-say [FRAME:]TEXT (tests) TEXT said in the chat at FRAME of the match (120 unless said)\n"
            "  --net-typing TEXT      (pictures) TEXT shown as a chat line being typed, all through the match\n"
            "  --net-arcade           (hosting) the game played alone until the other player comes, who then challenges\n"
            "  --net-invite TO:FROM   (hosting) the player TO in the launcher's waiting room invited, from FROM (ids;\n"
            "                         --net-name the inviter's name)\n"
            "  --net-invite-name NAME ... TO's name, as the wait says it\n"
            "  --net-delay N          this machine's own input delay, over the game's and the launcher's (0-8 frames)\n"
            "  --net-fake MS[:JIT[:LOSS]]  (tests) each packet sent MS ms late, give or take JIT, LOSS in 100 lost\n"
            "  --test-switch FROM:TO  the operator's test switch held from frame FROM to TO\n"
            "  --music-test FRAMES    each piece of the game's music in turn on the board, FRAMES each (with the test\n"
            "                         switch held, say), and how long each made a sound for (to tell the ones that end)\n"
            "  --record-entries FILE  add the places reached by computed jumps to FILE (for tools/recomp.py)\n"
            "  --state-save F:FILE  --state-load F:FILE   at frame F\n"
            "  --features A,B         switch optional features on (--list-features lists them; -NAME: off; given\n"
            "                         more than once, all of them in order)\n"
            "  --settings FILE        settings.ini with the player's feature choices\n"
            "  --multi MODE:CHOICES   played as one of the launcher's Multi game page's games (endless:scroll:1,\n"
            "                         endless:shuffle:60); exit code 3 when it is the next game's turn\n"
            "  --shader FILE          draw through that RetroArch shader preset (.slangp), whatever the Display page says\n"
            "  --soundtrack DIR       the custom soundtrack's folder (its songs.txt names the files)\n"
            "  --list-songs           the songs the soundtrack's files are named for: name, number, what it is\n"
            "  --soundtrack-dump FILE (with --headless) write what the custom soundtrack plays to a WAV file\n"
            "  --poke A=B,...         write byte B at RAM (or video memory) address A after every frame (hex)\n"
            "  --dump-ram F:FILE      write work RAM after frame F (and FILE.video, .objects, .regs); more than once\n"
            "  --ram-log FILE         write work RAM (64 KB) at the start of every vertical blank, one after another\n"
            "                         (docs/ARCADE_ACCURACY.md: as the reference harness logs the board's; without\n"
            "                         run-ahead or online play, whose frames run again would be written too)\n"
            "  --cpu-clock MHZ        a CPS-1's 68000 at 10 or 12 MHz in place of game.cfg's (to compare with a model\n"
            "                         of the board at that clock)\n"
            "  --check-rewrites       run every rewritten routine and its original, and report differences\n"
            "  --no-rewrites          run the game's own routines where the sources have rewrites\n"
            "  --trace LOW-HIGH:FILE  those bytes of work RAM (or video memory) after every frame, appended to FILE\n"
            "  --layer-log F:ADDR:FILE from frame F on, what each scroll screen drew on each line, and the word at ADDR\n"
            "  --watch-writes LOW[-HIGH] report the 68000's writes to these addresses (hex), with who made them\n"
            "  --keys TICK:KEY,...    keys pressed at those ticks of the screen: p (stop/go), o (a frame on),\n"
            "                         - and = (speed), n and h (a Multi game run's next game, fast forward on/off),\n"
            "                         k1.. (the game's command keys), cNAME (a command),\n"
            "                         fNAME=N (a feature set)\n"
            "  --stats                speed, at the end\n"
            "  --audio-dump FILE      write the sound to a WAV file\n"
            "  --export-video F.mp4   with --match-replay: the replay made into a video, with no window, as fast as it\n"
            "                         can be, the game's picture alone (no replay bar, readouts or notices); prints\n"
            "                         \"export: FRAME/FRAMES\" as it goes and ends with the replay (the Tools tab's Export)\n"
            "  --record-video F.mp4   record the whole run as a video (the Video page's size), headless or not; with\n"
            "                         --movie, a movie's play as a video\n"
            "  --dump-program FILE    write the deciphered 68000 program and stop\n"
            "  --make-side-art DIR    (Side art) the run through game.cfg's side art moments, headless: their pictures\n"
            "                         written to DIR, and side-art.txt; --side-art-run N: only that run's (side_art.h)\n"
            "  --art-scan DIR         (developer) the run unseen from the power on (--frames N, 4000 by default; the attract show,\n"
            "                         free play off, unless --features says): candidate illustrations picked by art_scan.h,\n"
            "                         written to DIR as PNGs with index.txt\n"
            "  --make-side-art-here   the same into side-art/ beside the saves, unless made already (the launcher's)\n",
            GAME_NAME, GAME_ROM_SET);
}

bool ParseArgs(int argc, char **argv, port::Options &o) {
#ifdef AG_CPS_MODULE
    // (ArcadeRecomp, for tests: AG_TEST_WORDS, more options than the launcher hands on, with a | between them)
    static std::vector<std::string> words(argv, argv + argc);
    static std::vector<char *> all;
    if (const char *more = getenv("AG_TEST_WORDS"); more && *more && all.empty()) {
        std::stringstream text(more);
        for (std::string word; std::getline(text, word, '|');) {
            words.push_back(word);
        }
        for (std::string &word : words) {
            all.push_back(word.data());
        }
        argc = static_cast<int>(all.size()), argv = all.data();
    }
#endif
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        auto next = [&]() -> const char * { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--rom" || a == "--rom-set" || a == "--patched" || a == "--rom2" || a == "--guest") {
            o.romArgs.insert(o.romArgs.end(), {a, i + 1 < argc ? argv[i + 1] : ""}); // (for Side art's run: side_art.h)
        }
        if (a == "--rom") {
            o.romPath = next();
        } else if (a == "--patched") {
            o.patchedSet = next();
        } else if (a == "--rom-set") {
            o.romSet = next();
        } else if (a == "--make-side-art") {
            o.sideArtOut = next();
        } else if (a == "--art-scan") {
            o.artScanOut = next();
        } else if (a == "--make-side-art-here") {
            o.sideArtHere = true; // (the launcher's Make side art: into side-art/ beside the saves, unless made already)
        } else if (a == "--side-art-run") {
            o.sideArtRun = atoi(next());
        } else if (a == "--rom2") {
            o.extraRomPath = next();
        } else if (a == "--guest") {
            const std::string given = next();
            const size_t equals = given.find('=');
            if (equals != std::string::npos) {
                o.guestRomPaths[given.substr(0, equals)] = given.substr(equals + 1);
            }
        } else if (a == "--eeprom") {
            o.eepromPath = next();
        } else if (a == "--cpu") {
            o.cpu = next();
        } else if (a == "--music-test") {
            o.musicTest = std::max(1u, static_cast<unsigned>(strtoul(next(), nullptr, 10)));
        } else if (a == "--sound-test") {
            const std::string v = next();
            o.soundTest = strtoull(v.c_str(), nullptr, 10);
            if (const size_t colon = v.find(':'); colon != std::string::npos) {
                o.soundTestEvery = std::max(1u, static_cast<unsigned>(strtoul(v.c_str() + colon + 1, nullptr, 10)));
            }
        } else if (a == "--sound") {
            o.sound = next();
        } else if (a == "--video") {
            o.video = next();
        } else if (a == "--scale") {
            o.scale = atoi(next());
        } else if (a == "--zoom") {
            const char *spec = next();
            o.zoom = atoi(spec);
            const char *colon = strchr(spec, ':');
            o.zoomPlayer = colon ? atoi(colon + 1) - 1 : 0;
        } else if (a == "--fullscreen") {
            o.fullscreen = true;
        } else if (a == "--window") {
            o.fullscreen = false; // (the Multi game page's, after what the game's own Play says)
        } else if (a == "--mute") {
            o.mute = true;
        } else if (a == "--unthrottled") {
            o.unthrottled = true;
        } else if (a == "--headless") {
            o.headless = true;
        } else if (a == "--frames") {
            o.frames = strtoull(next(), nullptr, 10);
        } else if (a == "--present-every") {
            const std::string v = next();
            const size_t colon = v.find(':');
            o.presentEvery = strtoull(v.c_str(), nullptr, 10);
            o.presentPrefix = colon == std::string::npos ? "present_" : v.substr(colon + 1);
        } else if (a == "--shots-from") {
            o.shotsFrom = strtoull(next(), nullptr, 10);
        } else if (a == "--shot-every") {
            const std::string v = next();
            const size_t colon = v.find(':');
            o.shotEvery = strtoull(v.c_str(), nullptr, 10);
            o.shotPrefix = colon == std::string::npos ? "shot_" : v.substr(colon + 1);
        } else if (a == "--hash-log") {
            o.hashLog = next();
        } else if (a == "--hash-no-sound") {
            o.hashNoSound = true;
        } else if (a == "--hash-no-picture") {
            o.hashNoPicture = true;
        } else if (a == "--stage-check") {
            guest_stages::Check(true);
        } else if (a == "--stage-look") {
            guest_stages::Look(next());
        } else if (a == "--hash-game") {
            o.hashGame = true;
        } else if (a == "--hash-picture") {
            o.hashPicture = true;
        } else if (a == "--renderer") {
            o.renderer = next();
        } else if (a == "--present-test") {
            o.presentTest = next();
        } else if (a == "--present-size") {
            const std::string v = next();
            o.presentWidth = atoi(v.c_str());
            o.presentHeight = v.find('x') == std::string::npos ? 0 : atoi(v.c_str() + v.find('x') + 1);
        } else if (a == "--cpu-speed") {
            o.cpuSpeed = atoi(next());
        } else if (a == "--match-replay") {
            o.matchPlay = next();
        } else if (a == "--movie") {
            o.moviePlay = next();
        } else if (a == "--record") {
            o.movieRecord = next();
        } else if (a == "--auto") {
            const std::string v = next();
            const size_t colon = v.find(':');
            o.autoPlay = true;
            o.autoSeed = strtoull(v.c_str(), nullptr, 10);
            o.autoFrom = colon == std::string::npos ? 0 : strtoull(v.c_str() + colon + 1, nullptr, 10);
            const size_t second = colon == std::string::npos ? colon : v.find(':', colon + 1);
            o.autoPlayers = second == std::string::npos ? 2 : atoi(v.c_str() + second + 1);
        } else if (a == "--early-test") {
            o.earlyTest = true;
        } else if (a == "--rollback-test") {
            o.rollbackTest = strtoull(next(), nullptr, 10) | 1;
        } else if (a == "--host") {
            o.online = o.net.hosting = true;
            if (i + 1 < argc && argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9') {
                o.net.port = atoi(next());
            }
        } else if (a == "--watch") {
            o.online = o.net.watching = true;
            o.net.address = next();
        } else if (a == "--net-spectators") {
            o.netSpectatorsRequested = true;
        } else if (a == "--join") {
            o.online = true;
            o.net.address = next();
        } else if (a == "--net-relay") {
            const std::string how = next();
            o.net.relay = how == "only" ? 1 : how == "off" ? -1 : 0;
        } else if (a == "--net-forward") {
            // (ArcadeRecomp fix: next() is a const char *, and comparing it with "off" compared two addresses, so
            // "--net-forward off" left the router forward on. The text is compared now.)
            o.net.forward = std::string(next()) != "off";
        } else if (a == "--net-list") {
            o.net.listed = true;
        } else if (a == "--net-arcade") {
            o.net.arcade = true;
        } else if (a == "--net-name") {
            o.net.name = next();
        } else if (a == "--net-say") {
            o.netSay = next();
            const size_t colon = o.netSay.find(':');
            if (colon != std::string::npos && colon > 0 && o.netSay.find_first_not_of("0123456789") == colon) {
                o.netSayAt = strtoull(o.netSay.c_str(), nullptr, 10);
                o.netSay.erase(0, colon + 1);
            }
        } else if (a == "--net-command") {
            const std::string v = next();
            const size_t colon = v.find(':');
            if (colon != std::string::npos) {
                o.netCommands.push_back({strtoull(v.c_str(), nullptr, 10), v.substr(colon + 1)});
            }
        } else if (a == "--net-typing") {
            o.netTyping = next();
        } else if (a == "--net-invite") {
            // (two waiting room ids: 12 hex digits each)
            const std::string v = next();
            const size_t colon = v.find(':');
            const auto id = [](const std::string &t) { return t.size() == 12 && t.find_first_not_of("0123456789abcdef") == std::string::npos; };
            if (colon != std::string::npos && id(v.substr(0, colon)) && id(v.substr(colon + 1))) {
                o.net.invite = v.substr(0, colon);
                o.net.from = v.substr(colon + 1);
            }
        } else if (a == "--net-invite-name") {
            o.net.inviteName = next();
        } else if (a == "--net-service") {
            o.net.service = next();
        } else if (a == "--net-delay" || a == "--launcher-net-delay") {
            const std::string value = next();
            if (value.size() != 1 || value[0] < '0' || value[0] > '8') {
                fprintf(stderr, "%s needs a frame count from 0 to 8.\n", a.c_str());
                return false;
            }
            if (a == "--net-delay") o.netDelayOverride = value[0] - '0';
            else o.launcherNetDelay = value[0] - '0';
        } else if (a == "--net-people") {
            o.net.people = std::clamp(atoi(next()), 1, port::Netplay::kMostSeats);
        } else if (a == "--net-fake") {
            const std::string v = next();
            const size_t colon = v.find(':'), second = colon == std::string::npos ? colon : v.find(':', colon + 1);
            o.net.fakeLag = atoi(v.c_str());
            o.net.fakeJitter = colon == std::string::npos ? 0 : atoi(v.c_str() + colon + 1);
            o.net.fakeLoss = second == std::string::npos ? 0 : atoi(v.c_str() + second + 1);
        } else if (a == "--test-switch") {
            const std::string v = next();
            const size_t colon = v.find(':');
            o.testFrom = strtoull(v.c_str(), nullptr, 10);
            o.testTo = colon == std::string::npos ? ~0ull : strtoull(v.c_str() + colon + 1, nullptr, 10);
        } else if (a == "--record-entries") {
            o.recordEntries = next();
        } else if (a == "--state-save") {
            o.stateSave = next();
        } else if (a == "--state-load") {
            o.stateLoad = next();
        } else if (a == "--continue") {
            o.goOn = true; // (the launcher's Continue: from auto.bin, Port::KeepProgress)
        } else if (a == "--stats") {
            o.stats = true;
        } else if (a == "--list-features") {
            // For the launcher: one optional feature per line (recomp-common/settings.h; the ones that last a
            // session, switched in the game's menu only, are not in it)
            fputs(port::LauncherFeatureList().c_str(), stdout);
            exit(0);
        } else if (a == "--list-text") {
            // Every text of the menu's for this game (port/i18n.h): what a language's table is to have
            fputs(port::MenuTextList().c_str(), stdout);
            exit(0);
        } else if (a == "--list-songs") {
            // The songs a custom soundtrack's files are named for (the game's own names; no ROM wanted)
            RegisterGame();
            fputs(port::NamedSongs().c_str(), stdout);
            exit(0);
        } else if (a == "--settings") {
            o.settingsPath = next();
        } else if (a == "--shader") {
            o.shader = next();
        } else if (a == "--soundtrack") {
            o.soundtrack = next();
        } else if (a == "--soundtrack-dump") {
            o.soundtrackDump = next();
        } else if (a == "--multi") {
            SetMultiGame(next());
        } else if (a == "--features") {
            // (given more than once, all of them, in order: what the launcher says, then what follows it)
            const std::string more = next();
            o.features = o.features.empty() ? more : o.features + "," + more;
        } else if (a == "--watch-writes") {
            // LOW[-HIGH] (hex): who writes there; needs the interpreter, so the run is done block by block
            const std::string v = next();
            const size_t dash = v.find('-');
            o.watchLow = static_cast<uint32_t>(strtoul(v.c_str(), nullptr, 16));
            o.watchHigh = dash == std::string::npos ? o.watchLow : static_cast<uint32_t>(strtoul(v.c_str() + dash + 1, nullptr, 16));
            o.cpu = "blocks";
        } else if (a == "--check-rewrites") {
            o.checkRewrites = true;
        } else if (a == "--no-rewrites") {
            o.noRewrites = true;
        } else if (a == "--trace") {
            o.trace = next();
        } else if (a == "--layer-log") {
            o.layerLog = next();
        } else if (a == "--dump-ram") {
            o.dumpRam.push_back(next());
        } else if (a == "--ram-log") {
            o.ramLog = next();
        } else if (a == "--cpu-clock") {
            o.cpuClock = atoi(next());
            if (o.cpuClock != 10 && o.cpuClock != 12) {
                Usage();
                return false;
            }
        } else if (a == "--poke") {
            o.poke = next();
        } else if (a == "--keys") {
            o.keys = next();
        } else if (a == "--menu") {
            o.menuTest = next();
        } else if (a == "--menu-close") {
            o.menuClose = strtoull(next(), nullptr, 10);
        } else if (a == "--audio-dump") {
            o.audioDump = next();
        } else if (a == "--record-video") {
            o.videoOut = next();
        } else if (a == "--export-video") {
            o.videoOut = next();
            o.exportVideo = o.headless = o.unthrottled = true;
        } else if (a == "--dump-program") {
            o.dumpProgram = next();
        } else {
            Usage();
            return false;
        }
    }
#ifdef AG_CPS_MODULE
    // (tests, as every other engine of Arcade Games has them: a match of so many frames, this side's controls made up, and
    // every frame's sum kept)
    if (const char *last = getenv("AG_LINK_LAST"); last && o.online) {
        o.frames = strtoull(last, nullptr, 10);
    }
    if (const char *seed = getenv("AG_ONLINE_AUTO"); seed && o.online) {
        o.autoPlay = true;
        o.autoSeed = strtoull(seed, nullptr, 10);
        o.autoFrom = 0;
        o.autoPlayers = 1;
    }
    if (const char *sums = getenv("AG_TEST_SUMS"); sums && o.online) {
        o.hashLog = sums;
    }
#endif
    return true;
}

// The game's program opened by itself, with nothing to say what to play (a double click on it rather than on
// the launcher): the launcher beside it is started instead, straight into the game if the player has chosen
// their ROM set in it before (its --play), or at its first page to choose one. The launcher is the game's own, or
// the collection's (cps2recomp-launcher: then at this game's page, or --play ID). True: it was started.
#ifndef __ANDROID__
bool StartLauncher() {
    const char *base = SDL_GetBasePath();
    if (!base) {
        return false;
    }
    const char *kExe = port::kExeSuffix;
    std::string launcher = std::string(base) + GAME_ID "-launcher" + kExe;
    std::error_code missing;
    bool collection = false;
    if (!std::filesystem::exists(launcher, missing)) {
        launcher = std::string(base) + "cps2recomp-launcher" + kExe;
        collection = true;
        if (!std::filesystem::exists(launcher, missing)) {
            return false;
        }
    }
    bool setUp = false;
    // (the launcher's own folder and file; the collection's keeps each game's file in a section of its own. In
    // portable mode the folder is in user/ beside the launcher, as the launcher has it: recomp-common/folders.h)
    const std::string name = recomp::FolderName(collection ? "CPS-2 Recomp" : GAME_NAME);  // (as the launcher names it)
    std::filesystem::path folder = recomp::PortableFolder(base);
    if (!folder.empty()) {
        folder /= std::filesystem::u8path(name);
    } else if (char *pref = SDL_GetPrefPath("", name.c_str())) {
        folder = pref;
        SDL_free(pref);
    }
    if (!folder.empty()) {
        recomp::Ini prefs(folder / "launcher.ini");
        prefs.load();
        setUp = !prefs.get(collection ? "game." GAME_ID : "game", "rom").empty();
    }
    const char *own[] = {launcher.c_str(), setUp ? "--play" : nullptr, nullptr};
    const char *theirs[] = {launcher.c_str(), setUp ? "--play" : "--page", GAME_ID, nullptr};
    SDL_Process *process = SDL_CreateProcess(collection ? theirs : own, false);
    if (!process) {
        return false;
    }
    SDL_DestroyProcess(process); // (only SDL's record of it: the launcher goes on)
    return true;
}
#endif

// --make-side-art FOLDER (side_art.h): the run is the moments': headless and silent, from the power on with the board
// as a new one has it and no settings of the player's, widescreen off, the moments' features and controls (a movie
// of them, written to the folder), up to the last moment's frame. Moments that need runs of their own: this program
// run again for each (--side-art-run N), one after another, and side-art.txt written when they all have. Returns
// the exit code where that is all (-1: the run goes on, as the options now say)
int StartSideArt(port::Port &p) {
    using namespace port;
    p.opt.sideArtRun = std::max(p.opt.sideArtRun, -1);
#ifdef GAME_SIDE_ART_LINES
    p.sideArtPlan = ReadSideArtPlan(GAME_SIDE_ART_LINES);
#endif
    const SideArtPlan &plan = p.sideArtPlan;
    if (plan.moments.empty()) {
        fprintf(stderr, "side art: none for this game (game.cfg has no side_art_1)\n");
        return 2;
    }
    if (p.opt.sideArtHere && SideArtMade(p.opt.sideArtOut, plan)) {
        printf("side art: made already in %s\n", p.opt.sideArtOut.c_str());
        return 0;
    }
    // (a pixel's shape: the board's 384 x 224 shown 4:3, a turned game's stood upright 3:4)
    const double pixelAspect = TheGame().vertical ? 3.0 / 4.0 * Video::kWidth / Video::kHeight : 4.0 / 3.0 * Video::kHeight / Video::kWidth;
    const std::vector<std::string> runs = plan.Runs();
    std::error_code e;
    std::filesystem::create_directories(TextPath(p.opt.sideArtOut), e);
    if (runs.size() > 1 && p.opt.sideArtRun < 0) {
        for (size_t r = 0; r < runs.size(); r++) {
            std::vector<std::string> args = {p.opt.self, "--make-side-art", p.opt.sideArtOut, "--side-art-run", std::to_string(r)};
            args.insert(args.end(), p.opt.romArgs.begin(), p.opt.romArgs.end());
            std::vector<const char *> list;
            for (const std::string &arg : args) {
                list.push_back(arg.c_str());
            }
            list.push_back(nullptr);
            SDL_Process *run = SDL_CreateProcess(list.data(), false);
            int code = 1;
            if (!run || !SDL_WaitProcess(run, true, &code) || code != 0) {
                fprintf(stderr, "side art: run %zu of %zu failed\n", r + 1, runs.size());
                if (run) {
                    SDL_DestroyProcess(run);
                }
                return 1;
            }
            SDL_DestroyProcess(run);
        }
        FinishSideArt(p.opt.sideArtOut, plan, pixelAspect);
        printf("side art: %zu pictures in %zu runs in %s\n", plan.moments.size(), runs.size(), p.opt.sideArtOut.c_str());
        return 0;
    }
    const size_t run = p.opt.sideArtRun < 0 ? 0 : static_cast<size_t>(p.opt.sideArtRun);
    if (run >= runs.size()) {
        fprintf(stderr, "side art: there is no run %zu\n", run);
        return 2;
    }
    const SideArtMoment *first = nullptr;
    for (size_t i = 0; i < plan.moments.size(); i++) {
        if (plan.moments[i].Run() == runs[run]) {
            first = first ? first : &plan.moments[i];
            p.sideArtAt.emplace(plan.moments[i].frame, i);
            p.opt.frames = std::max(p.opt.frames, plan.moments[i].frame + 1);
        }
    }
    // (no window and no sound; the player's settings, the board's memory and what is kept beside them left out: a new
    // board, with free play so that a coin is not waited for, and the picture the board's own: no widescreen)
    p.opt.headless = p.opt.mute = p.opt.unthrottled = true;
    p.opt.settingsPath.clear();
    p.opt.eepromPath.clear();
    p.opt.features = "-widescreen,free_play" + (plan.features.empty() ? std::string() : "," + plan.features) +
                     (first->features.empty() ? std::string() : "," + first->features);
    // (the controls: FRAME:COUNT:BITS[:PLAYER], each held from FRAME for COUNT frames, as a movie's changes)
    struct Hold {
        uint64_t from, count;
        unsigned bits;
        int player;
    };
    std::vector<Hold> holds;
    std::set<uint64_t> edges = {0};
    std::stringstream presses(first->press);
    for (std::string press; presses >> press;) {
        unsigned long long from = 0, count = 1;
        unsigned bits = 0;
        int player = 1;
        if (sscanf(press.c_str(), "%llu:%llu:%i:%d", &from, &count, &bits, &player) >= 3) {
            holds.push_back({from, count, bits, std::clamp(player, 1, +cps2recomp::Machine::kMaxPlayers) - 1});
            edges.insert({from, from + count});
        }
    }
    const std::string movie = PathText(TextPath(p.opt.sideArtOut) / ("press-" + std::to_string(run) + ".txt"));
    if (FILE *f = fopen(movie.c_str(), "w")) {
        for (const uint64_t at : edges) {
            unsigned pads[cps2recomp::Machine::kMaxPlayers] = {};
            for (const Hold &h : holds) {
                if (at >= h.from && at < h.from + h.count) {
                    pads[h.player] |= h.bits;
                }
            }
            fprintf(f, "%llu %x %x %x %x\n", static_cast<unsigned long long>(at), pads[0], pads[1], pads[2], pads[3]);
        }
        fclose(f);
        p.opt.moviePlay = movie;
    }
    return -1;
}

// ... and its end: every picture of the run's written, or it failed (side-art.txt only for a whole set, so that the
// game tries again); a run of several only its pictures, the first run's caller writing side-art.txt
int EndSideArt(const port::Port &p) {
    using namespace port;
    std::error_code e;
    std::filesystem::remove(TextPath(p.opt.moviePlay), e);
    if (p.sideArtSaved != p.sideArtAt.size()) {
        fprintf(stderr, "side art: %zu of %zu pictures made\n", p.sideArtSaved, p.sideArtAt.size());
        return 1;
    }
    if (p.opt.sideArtRun >= 0) {
        printf("side art: run %d, %zu pictures\n", p.opt.sideArtRun, p.sideArtSaved);
        return 0;
    }
    FinishSideArt(p.opt.sideArtOut, p.sideArtPlan, TheGame().vertical ? 3.0 / 4.0 * Video::kWidth / Video::kHeight : 4.0 / 3.0 * Video::kHeight / Video::kWidth);
    printf("side art: %zu pictures in %s\n", p.sideArtSaved, p.opt.sideArtOut.c_str());
    return 0;
}

// --art-scan FOLDER (art_scan.h): a run unseen like Side art's, whatever it shows picked by the scanner
void StartArtScan(port::Port &p) {
    p.opt.headless = p.opt.mute = p.opt.unthrottled = true;
    p.opt.settingsPath.clear(); // (the board's settings memory stays what --eeprom says: pass your own)
    if (p.opt.features.empty()) {
        p.opt.features = "-widescreen,-free_play";
    }
    if (p.opt.frames == 0) {
        p.opt.frames = 4000;
    }
    port::ArtScan::Options scan;
    if (const char *hold = std::getenv("ART_SCAN_HOLD")) { // (frames a picture holds to be kept: 30 by default)
        scan.hold = std::max(2, atoi(hold));
    }
    p.artScan = std::make_unique<port::ArtScan>(p.opt.artScanOut, scan);
}

// A start that went wrong: said on the standard error, and, with a window wanted, in a message box too (a
// windowed program started by a double click has nowhere else to say it)
void SayFailed(const port::Options &opt, const std::string &error) {
    fprintf(stderr, "%s: %s\n", GAME_NAME, error.c_str());
    if (!opt.headless) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, GAME_NAME, error.c_str(), nullptr);
    }
}

} // namespace

#ifdef _WIN32
// (an address as the program or library it is in, and how far into it: the same build's unstripped program
// turns that into a function: tools/release/crash_where.sh)
static void SayWhere(DWORD64 address) {
    HMODULE module = nullptr;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(address), &module) && module) {
        GetModuleFileNameA(module, path, sizeof path);
    }
    const char *name = strrchr(path, '\\');
    fprintf(stderr, "  %016llx  %s+0x%llx\n", (unsigned long long)address, name ? name + 1 : path,
            (unsigned long long)(module ? address - reinterpret_cast<DWORD64>(module) : 0));
}

// A crash (a bad memory access and the like): where it happened and the calls that led there, into the log,
// then Windows ends the program as before (the launcher shows its code)
static LONG WINAPI SayCrash(EXCEPTION_POINTERS *e) {
    const EXCEPTION_RECORD *r = e->ExceptionRecord;
    fprintf(stderr, "\n" GAME_ID " crashed: exception %08lX at %p", r->ExceptionCode, r->ExceptionAddress);
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
        const ULONG_PTR how = r->ExceptionInformation[0];
        fprintf(stderr, " (%s %p)", how == 0 ? "reading" : how == 1 ? "writing" : "executing",
                reinterpret_cast<void *>(r->ExceptionInformation[1]));
    }
    fprintf(stderr, ", thread %lu\ncalls, the crash first:\n", GetCurrentThreadId());
#if defined(_M_X64) || defined(__x86_64__)
    CONTEXT c = *e->ContextRecord;
    for (int i = 0; i < 40 && c.Rip; i++) {
        SayWhere(c.Rip);
        DWORD64 base = 0;
        RUNTIME_FUNCTION *f = RtlLookupFunctionEntry(c.Rip, &base, nullptr);
        if (!f) {  // (a leaf function: its return address is on top of the stack)
            c.Rip = *reinterpret_cast<DWORD64 *>(c.Rsp);
            c.Rsp += 8;
            continue;
        }
        void *handler = nullptr;
        DWORD64 frame = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, f, &c, &handler, &frame, nullptr);
    }
#else
    SayWhere(reinterpret_cast<DWORD64>(r->ExceptionAddress));
#endif
    fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

#ifdef AG_CPS_MODULE
// The entry AG_CPS_MODULE is ag_<game>_run_v<interface> (scripts/pilot_titles.txt).
// Called once in a fresh launcher worker, before the parent UI's SDL2 is initialized here.
extern "C" __declspec(dllexport) int AG_CPS_MODULE(int argc, char **argv) {
    SDL_SetMainReady();
#else
int main(int argc, char **argv) {
#endif
#ifdef _WIN32
    // (a windowed program has no console: started from one, its output goes there, unless it was sent elsewhere)
    if (!GetStdHandle(STD_ERROR_HANDLE) && AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
    }
    recomp::UseSystemProxy();  // (Windows' proxy, for the curl that asks the online service: recomp-common/proxy.h)
    // (Windows' C library has no line buffering, _IOLBF is full buffering: unbuffered, or a crash loses the log)
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    SetUnhandledExceptionFilter(SayCrash);
    // (Bandicam's Vulkan layer, registered when it is installed and loaded into every Vulkan program even with
    // Bandicam closed, crashes as the GPU device is made (bdcamvk64.dll reads address 0): the Vulkan loader leaves
    // it out. A player who sets the loader's list themselves keeps theirs)
    if (!getenv("VK_LOADER_LAYERS_DISABLE")) {
        _putenv_s("VK_LOADER_LAYERS_DISABLE", "*bandicam*,*bdcam*");
    }
#elif !defined(__ANDROID__)
    // (the launcher sends the output to logs/game.log: written as it goes, so a crash keeps it)
    setvbuf(stdout, nullptr, _IOLBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
#endif
    port::UseLanguage();
#ifdef __ANDROID__
    port::StartOnAndroid();
#else
    if (argc == 1 && StartLauncher()) {
        return 0;
    }
#endif
    port::Port p;
    if (!ParseArgs(argc, argv, p.opt)) {
        return 2;
    }
    p.opt.self = argv[0];
    if (p.opt.sideArtHere) {
        p.opt.sideArtOut = p.SideArtFolder(); // (the folder the game takes them from: Port::SideArtFolder)
    }
    if (!p.opt.artScanOut.empty()) {
        StartArtScan(p);
    }
    if (!p.opt.sideArtOut.empty()) {
        if (const int code = StartSideArt(p); code >= 0) {
            return code;
        }
    }
    std::string error;
    if (!p.Init(error)) {
        SayFailed(p.opt, argc == 1 ? error + "\n\nStart the game with its launcher (" GAME_ID "-launcher), which passes it your ROM set." : error);
        return 1;
    }
    if (!p.opt.dumpProgram.empty()) {
        FILE *f = fopen(p.opt.dumpProgram.c_str(), "wb");
        if (!f) {
            fprintf(stderr, "cannot write %s\n", p.opt.dumpProgram.c_str());
            return 1;
        }
        fwrite(p.roms.opcodes.data(), 1, p.roms.opcodes.size(), f);
        fclose(f);
        // (and beside it the sound driver's program: the fixed part of its ROM)
        if (FILE *sound = fopen((p.opt.dumpProgram + ".z80").c_str(), "wb")) {
            fwrite(p.roms.soundProgram.data(), 1, std::min<size_t>(p.roms.soundProgram.size(), 0x8000), sound);
            fclose(sound);
        }
        // (... and, where the Z80 deciphers its opcodes another way, the opcodes)
        if (!p.roms.soundOpcodes.empty()) {
            if (FILE *ops = fopen((p.opt.dumpProgram + ".z80ops").c_str(), "wb")) {
                fwrite(p.roms.soundOpcodes.data(), 1, p.roms.soundOpcodes.size(), ops);
                fclose(ops);
            }
        }
        // (and the program as data: what the game's tables are read from)
        if (FILE *data = fopen((p.opt.dumpProgram + ".data").c_str(), "wb")) {
            fwrite(p.roms.program.data(), 1, p.roms.program.size(), data);
            fclose(data);
        }
        // (and the extra set's, if the game reads one: FILE.extra, FILE.extra.data)
        if (!p.extraRoms.opcodes.empty()) {
            if (FILE *extra = fopen((p.opt.dumpProgram + ".extra").c_str(), "wb")) {
                fwrite(p.extraRoms.opcodes.data(), 1, p.extraRoms.opcodes.size(), extra);
                fclose(extra);
            }
            if (FILE *extra = fopen((p.opt.dumpProgram + ".extra.data").c_str(), "wb")) {
                fwrite(p.extraRoms.program.data(), 1, p.extraRoms.program.size(), extra);
                fclose(extra);
            }
        }
        return 0;
    }
    if (p.opt.online && !p.StartOnline(error)) {
        SayFailed(p.opt, error);
        return 1;
    }
    if (p.opt.zoom > 0) {
        p.zoom.Set(p.opt.zoom, std::clamp(p.opt.zoomPlayer, 0, +port::Zoom::kDistance));
    }
    int result = 0;
    const auto begin = std::chrono::steady_clock::now();
    // (--record-video: the whole run, from its first frame: Port::StartVideo, finished below; --export-video's written
    // as FILE.part, named FILE once the replay has played to its end, so that there is never half a video by its name)
    const std::string videoPart = p.opt.exportVideo ? p.opt.videoOut + ".part" : p.opt.videoOut;
    if (p.opt.exportVideo) {
        if (p.opt.matchPlay.empty()) {
            fprintf(stderr, "--export-video: needs --match-replay FILE\n");
            return 1;
        }
        std::error_code ignored;
        const std::filesystem::path where(std::u8string(p.opt.videoOut.begin(), p.opt.videoOut.end()));
        if (where.has_parent_path()) {
            std::filesystem::create_directories(where.parent_path(), ignored);
        }
    }
    if (!p.opt.videoOut.empty() && !p.StartVideo(videoPart)) {
        return 1;
    }
    if (p.opt.headless) {
        std::vector<int16_t> sound;
        std::vector<float> music, musicMade;
        int musicRate = 0;
        // A picture as the window draws it (--present-test, --present-every): through the GPU path, read back, written
        // to `path`; in a window --present-size big, or one the picture's shape at 3 times its lines
        auto present = [&](const std::string &path, const std::vector<uint32_t> &board, const port::Zoomed *zoomed) {
            std::vector<uint32_t> drawn;
            std::string error;
            // (a vertical game's picture turned upright, as the window shows it: port::Turned)
            std::vector<uint32_t> upright;
            const bool turned = port::Turned();
            if (turned) {
                port::TurnPicture(board.data(), p.ShownWidth(), upright);
                zoomed = nullptr;
            }
            const std::vector<uint32_t> &shown = turned ? upright : board;
            int across = turned ? +Video::kHeight : p.ShownWidth();
            int lines = turned ? p.ShownWidth() : +Video::kHeight;
            // (a framed picture: its own size, in the shape of its columns)
            int shapeColumns = across, shapeLines = lines;
            if (zoomed && zoomed->columns) {
                across = zoomed->width;
                lines = zoomed->height;
                shapeColumns = zoomed->columns;
                shapeLines = Video::kHeight;
                zoomed = nullptr;
            }
            const int outHeight = p.opt.presentHeight > 0 ? p.opt.presentHeight : (turned ? 896 : 672);
            const int outWidth = p.opt.presentWidth > 0 ? p.opt.presentWidth
                                                        : static_cast<int>(std::lround(outHeight * port::PictureShape(shapeColumns, shapeLines, port::DisplayShape(), 4.0f / 3.0f)));
            const SDL_FRect where = port::FitPicture(outWidth, outHeight, shapeColumns, shapeLines, port::DisplayShape(), port::DisplayScaling());
            // (the bezels under it, as the window has them: frontend_sdl.cpp; not Side art's pictures)
            const bool blurred = port::SideArtNow() == port::SideArtMode::Blurred;
            std::vector<uint32_t> bezel;
            int bezelWidth = 0, bezelHeight = 0;
            const bool bezels = port::MakeBezel(blurred ? port::Bezel::Off : port::DisplayBezel(), outWidth, outHeight, where, p.BezelFolder(), bezel, bezelWidth, bezelHeight);
            if (SDL_Init(SDL_INIT_VIDEO) &&
                port::Presenter::Render(shown.data(), across, lines, outWidth, outHeight, where, port::DisplayScaling(), drawn, error, zoomed,
                                        blurred ? FeatureValue("side_art_blur") : -1, bezels ? bezel.data() : nullptr, bezelWidth, bezelHeight)) {
                WritePng(path.c_str(), drawn.data(), outWidth, outHeight);
                return true;
            }
            fprintf(stderr, "--present-test: %s\n", error.empty() ? SDL_GetError() : error.c_str());
            return false;
        };
        // (online: at the board's pace, as a window would be, unless --unthrottled)
        auto paced = std::chrono::steady_clock::now();
        while (!p.quit && (p.opt.frames == 0 || p.frame < p.opt.frames)) {
            const uint64_t workFrom = port::NowNs();
            const bool ran = p.Tick();
            if (std::string page; p.SceneOpened(page)) {
                page.clear(); // (no browser here: the page's place is on stderr)
            }
            if (ran) {
                p.AutoAheadFrame(port::NowNs() - workFrom); // (a check's forced cycle, CPS2RECOMP_AHEAD_FORCE_CYCLE; else the real time)
            }
            p.ReplayMake(); // (the instant replay being made, if it is)
            // (videos of features: CPS2RECOMP_TICK_SHOTS=PREFIX, the picture as shown after every tick, stopped or not, as
            // PREFIX000123.png, up to CPS2RECOMP_TICK_SHOTS_TO ticks)
            if (static const char *shots = getenv("CPS2RECOMP_TICK_SHOTS"); shots) {
                static const uint64_t until = getenv("CPS2RECOMP_TICK_SHOTS_TO") ? strtoull(getenv("CPS2RECOMP_TICK_SHOTS_TO"), nullptr, 10) : 0;
                std::vector<uint32_t> shown;
                p.Shown(shown);
                char path[512];
                snprintf(path, sizeof(path), "%s%06llu.png", shots, static_cast<unsigned long long>(p.tick));
                WritePng(path, shown.data(), p.ShownWidth(), Video::kHeight);
                if (until && p.tick >= until) {
                    p.quit = true;
                }
            }
            if (p.net && !p.opt.unthrottled) {
                paced += std::chrono::nanoseconds(static_cast<int64_t>(1e9 / Machine::kFramesPerSecond));
                std::this_thread::sleep_until(paced);
            }
            if (!ran) {
                continue;
            }
            if (p.opt.presentEvery) {
                // (the window's picture made every frame, as the window would, so that the zoom eases as it does there)
                std::vector<uint32_t> shown;
                port::Zoomed zoomed;
                const bool isZoomed = p.Windowed(shown, zoomed);
                if (p.frame % p.opt.presentEvery == 0) {
                    char path[512];
                    snprintf(path, sizeof(path), "%s%06llu.png", p.opt.presentPrefix.c_str(), static_cast<unsigned long long>(p.frame));
                    present(path, shown, isZoomed || zoomed.columns ? &zoomed : nullptr);
                }
            }
            if (!p.opt.audioDump.empty()) {
                sound.insert(sound.end(), p.machine->audio.begin(), p.machine->audio.end());
            }
            bool musicFresh = false;
            if ((!p.opt.soundtrackDump.empty() || p.recorder.Recording()) && p.soundtrackOn) {
                p.soundtrack.Make(p.machine->soundtrack.state, !FastForward(), musicMade);
                musicFresh = true;
            }
            if (p.recorder.Recording()) {
                const std::vector<int16_t> &made = p.machine->audio;
                p.VideoFrame(made.data(), made.size() / 2, musicFresh ? musicMade.data() : nullptr, musicFresh ? musicMade.size() / 2 : 0,
                             p.soundtrack.Rate());
            }
            if (!p.opt.soundtrackDump.empty() && p.soundtrackOn) {
                // (silence where nothing plays, so that the file's time is the game's; at the first song's rate)
                musicRate = musicRate ? musicRate : (musicMade.empty() ? 0 : p.soundtrack.Rate());
                const size_t due = musicRate ? static_cast<size_t>(p.frame * (musicRate / Machine::kFramesPerSecond)) * 2 : 0;
                if (music.size() + musicMade.size() < due) {
                    music.resize(due - musicMade.size());
                }
                music.insert(music.end(), musicMade.begin(), musicMade.end());
            }
            p.machine->audio.clear();
        }
        if (!p.opt.presentTest.empty()) {
            // (the picture the run ended on, through the GPU path and read back: what a window would show)
            std::vector<uint32_t> shown;
            port::Zoomed zoomed;
            const bool isZoomed = p.Windowed(shown, zoomed);
            if (!present(p.opt.presentTest, shown, isZoomed || zoomed.columns ? &zoomed : nullptr)) {
                result = 1;
            }
        }
        if (!p.opt.soundtrackDump.empty() && musicRate) {
            if (FILE *f = fopen(p.opt.soundtrackDump.c_str(), "wb")) {
                const uint32_t bytes = static_cast<uint32_t>(music.size() * 4), rate = static_cast<uint32_t>(musicRate);
                const uint32_t header[11] = {0x46464952, 36 + bytes, 0x45564157, 0x20746D66, 16,      0x00020003,
                                             rate,       rate * 8,   0x00200008, 0x61746164, bytes};
                fwrite(header, 4, 11, f);
                fwrite(music.data(), 4, music.size(), f);
                fclose(f);
            }
        }
        if (!p.opt.audioDump.empty()) {
            if (FILE *f = fopen(p.opt.audioDump.c_str(), "wb")) {
                const uint32_t bytes = static_cast<uint32_t>(sound.size() * 2), rate = QSound::kSampleRate;
                const uint32_t header[11] = {0x46464952, 36 + bytes, 0x45564157, 0x20746D66, 16,      0x00020001,
                                             rate,       rate * 4,   0x00100004, 0x61746164, bytes};
                fwrite(header, 4, 11, f);
                fwrite(sound.data(), 2, sound.size(), f);
                fclose(f);
            }
        }
    } else {
        result = port::RunWindowed(p);
    }
    while (p.replay.making) { // (a replay being made, finished: Port::ReplayMake)
        p.ReplayMake();
    }
    const bool videoSaved = p.StopVideo();
    if (p.opt.exportVideo) {
        std::error_code error;
        const std::filesystem::path part(std::u8string(videoPart.begin(), videoPart.end()));
        const std::filesystem::path whole(std::u8string(p.opt.videoOut.begin(), p.opt.videoOut.end()));
        if (videoSaved && p.exportDone) {
            std::filesystem::rename(part, whole, error);
        }
        if (!videoSaved || !p.exportDone || error) {
            std::filesystem::remove(part, error);
            fprintf(stderr, "export: not saved\n");
            result = 1;
        } else {
            printf("export: saved %s\n", p.opt.videoOut.c_str());
            fflush(stdout);
        }
    }
    if (p.artScan) {
        p.artScan->Finish();
        printf("art scan: %zu candidates in %s\n", p.artScan->Count(), p.opt.artScanOut.c_str());
    }
    if (!p.opt.sideArtOut.empty()) {
        return EndSideArt(p); // (nothing of the player's kept: no Finish)
    }
    if (p.opt.stats) {
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        fprintf(stderr, "%llu frames in %.2f s: %.0f a second (cpu: %s)\n", static_cast<unsigned long long>(p.frame), seconds,
                p.frame / seconds, p.opt.cpu.c_str());
        if (p.tick != p.frame) { // (slowed, sped up or stopped: the screen's pictures, which were not the game's frames)
            fprintf(stderr, "in %llu ticks of the screen\n", static_cast<unsigned long long>(p.tick));
        }
        if (p.opt.cpu == "native") {
            fprintf(stderr, "sound driver: %llu instructions had no translation\n",
                    static_cast<unsigned long long>(p.machine->soundCpu.interpreted));
            // (about 12 cycles to an instruction)
            fprintf(stderr, "%llu instructions had no translation and ran in the interpreter (about %.3f%% of the run)\n",
                    static_cast<unsigned long long>(p.machine->cpu.interpreted),
                    100.0 * p.machine->cpu.interpreted * 12.0 / std::max<uint64_t>(1, p.machine->cpu.cycles));
            if (p.machine->cpu.interpretedRam) {
                fprintf(stderr, "%llu of them the game's own code in RAM (no translation can have it): %llu of the ROM's\n",
                        static_cast<unsigned long long>(p.machine->cpu.interpretedRam),
                        static_cast<unsigned long long>(p.machine->cpu.interpreted - p.machine->cpu.interpretedRam));
            }
        }
        if (p.machine->soundSide == Machine::SoundSide::Check) {
            fprintf(stderr, "%llu writes to the sound chip the same from the driver and the Z80\n",
                    static_cast<unsigned long long>(p.machine->soundWritesChecked));
            p.machine->ReportSoundTimes();
        }
#ifdef CPS2RECOMP_CHECK
        fprintf(stderr, "%llu translated blocks checked against the interpreter, and %llu of the sound driver's\n",
                static_cast<unsigned long long>(BlocksChecked()), static_cast<unsigned long long>(Z80BlocksChecked()));
#endif
    }
    p.Finish();
    if (p.net && !p.net->ended.empty()) {
        // (why the match ended, if it did before the player left it)
        if (p.net->failed) {
            SayFailed(p.opt, p.net->ended);
            return 5;
        }
        fprintf(stderr, "online: %s\n", p.net->ended.c_str());
        // (a finished set closes quietly: the launcher that started the game is still there, waiting for it)
        if (!p.opt.headless && !p.net->SetFinished()) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, GAME_NAME, p.net->ended.c_str(), nullptr);
        }
    }
    if (p.opt.checkRewrites && !ReportRewrites()) {
        return 4;
    }
    if (p.machine->nativeVideo.checking && !p.machine->nativeVideo.Report(stderr)) {
        return 6;
    }
#ifdef GAME_GUEST_TABLE
    {
        static const GuestGame kReported[] = GAME_GUEST_TABLE;
        bool same = true;
        for (const GuestGame &guest : kReported) {
            if (Machine *board = cps2recomp::Guest(guest.id); board && board->nativeVideo.checking) {
                same = board->nativeVideo.Report(stderr) && same;
            }
        }
        if (!same) {
            return 6;
        }
    }
#endif
    if (port::g_gpuPicture) {
        // (all reported, the game's and its guests', before any is said to have failed)
        bool same = port::g_gpuPicture->Report(stderr);
        for (const auto &g : p.guestPictures) {
            same = g.picture->Report(stderr) && same;
        }
        if (!same) {
            return 6;
        }
    }
    return ProgramEnded() >= 0 ? ProgramEnded() : result;
}
