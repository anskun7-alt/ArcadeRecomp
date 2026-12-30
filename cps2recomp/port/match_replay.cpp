// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// Match replays (match_replay.h): the files, keeping a match as it is played, and the viewer that plays one back.
#include "match_replay.h"

#include "game_info.h"
#include "i18n.h"
#include "port.h"
#include "soundtrack.h" // (TextPath, PathText)
#include "../fight/battle.h"
#include "../fight/fight.h"
#include "../recomp-common/text.h"
#include "../runtime/game.h"

#include <SDL3/SDL.h>
#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>

using namespace cps2recomp;

namespace port {

namespace {
    struct Out {
        std::vector<uint8_t> bytes;
        void Raw(const void *p, size_t size) {
            const uint8_t *b = static_cast<const uint8_t *>(p);
            bytes.insert(bytes.end(), b, b + size);
        }
        void U32(uint32_t v) {
            const uint8_t b[4] = {static_cast<uint8_t>(v), static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 24)};
            Raw(b, 4);
        }
        void U16(uint16_t v) {
            const uint8_t b[2] = {static_cast<uint8_t>(v), static_cast<uint8_t>(v >> 8)};
            Raw(b, 2);
        }
        void Text(const std::string &text) {
            U32(static_cast<uint32_t>(text.size()));
            Raw(text.data(), text.size());
        }
    };
    bool Pack(const std::vector<uint8_t> &raw, std::vector<uint8_t> &packed, int level) {
        uLongf size = compressBound(static_cast<uLong>(raw.size()));
        packed.resize(size);
        if (compress2(packed.data(), &size, raw.data(), static_cast<uLong>(raw.size()), level) != Z_OK) {
            return false;
        }
        packed.resize(size);
        return true;
    }
    bool Unpack(const uint8_t *packed, size_t packedSize, size_t rawSize, std::vector<uint8_t> &raw) {
        raw.resize(rawSize);
        uLongf size = static_cast<uLongf>(rawSize);
        return uncompress(raw.data(), &size, packed, static_cast<uLong>(packedSize)) == Z_OK && size == rawSize;
    }
    bool ReadAll(const std::string &path, std::vector<uint8_t> &data, size_t most = SIZE_MAX) {
        std::error_code error;
        const auto size = std::filesystem::file_size(TextPath(path), error);
        if (error) {
            return false;
        }
        FILE *f = nullptr;
#ifdef _WIN32
        f = _wfopen(TextPath(path).wstring().c_str(), L"rb");
#else
        f = fopen(path.c_str(), "rb");
#endif
        if (!f) {
            return false;
        }
        data.resize(std::min(static_cast<size_t>(size), most));
        const bool ok = fread(data.data(), 1, data.size(), f) == data.size();
        fclose(f);
        return ok;
    }
    FILE *WriteOpen(const std::string &path) {
#ifdef _WIN32
        return _wfopen(TextPath(path).wstring().c_str(), L"wb");
#else
        return fopen(path.c_str(), "wb");
#endif
    }
    // A feature of the match's that the replay is played with (what changes play); the rest are the player's own now
    bool Shared(const Feature &feature) {
        const std::string category = feature.category, name = feature.name;
        if (feature.flags & (kFeatureTraining | kFeatureSession)) {
            return false;
        }
        if (category == "Online" || category == "Replays" || category == kReplayViewer || category == "Sound" ||
            category == "Arcade monitor" || category == kBesidePage || (category == "Display" && name.rfind("widescreen", 0) != 0)) {
            return false;
        }
        static const char *const kOwn[] = {"run_ahead", "early_frame", "one_frame_less", "rewind", "practice_point", "rapid_fire", "socd", "keyboard_only",
                                           "custom_soundtrack", "match_replays"};
        return std::none_of(std::begin(kOwn), std::end(kOwn), [&name](const char *own) { return name == own; });
    }
    std::string Upper(std::string text) {
        for (char &c : text) {
            c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
        }
        return text;
    }
    double MsSince(std::chrono::steady_clock::time_point from) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    }
} // namespace

// The training readouts that only show things, which the Replay viewer page has a switch of its own for
const char *const kReplayShown[] = {"hit_boxes", "input_display", "frame_data", "frame_meter", "damage_readout",
                                    "stun_readout", "custom_combo_readout", "throw_range", "attack_readout"};

std::string MatchReplay::Length(uint32_t frames) {
    return ReplayLength(frames);
}

bool MatchReplay::Write(const std::string &path, const Data &data) {
    Out head;
    head.Raw(kReplayMagic, 4);
    head.U32(kReplayFormat);
    head.Text(data.game);
    head.Text(data.version);
    head.U32(data.stateVersion);
    head.U32(static_cast<uint32_t>(data.when));
    head.U32(static_cast<uint32_t>(static_cast<uint64_t>(data.when) >> 32));
    head.U32(data.frames);
    head.U32(data.fought);
    head.U32(data.online ? 1 : 0);
    head.Text(data.label);
    head.U32(static_cast<uint32_t>(data.rounds.size()));
    for (const uint32_t round : data.rounds) {
        head.U32(round);
    }
    head.U32(static_cast<uint32_t>(data.features.size()));
    for (const auto &[name, value] : data.features) {
        head.Text(name);
        head.U32(static_cast<uint32_t>(value));
    }
    head.U32(data.set.known ? 1 : 0);
    if (data.set.known) {
        head.U32(static_cast<uint32_t>(data.set.target));
        head.Text(data.set.names[0]);
        head.Text(data.set.names[1]);
        head.U32(static_cast<uint32_t>(data.set.from[0]));
        head.U32(static_cast<uint32_t>(data.set.from[1]));
        head.U32(static_cast<uint32_t>(data.set.wins.size()));
        for (const auto &[frame, side] : data.set.wins) {
            head.U32(frame);
            head.U32(static_cast<uint32_t>(side));
        }
    }
    Out body;
    body.U32(static_cast<uint32_t>(data.state.size()));
    body.Raw(data.state.data(), data.state.size());
    body.U32(static_cast<uint32_t>(data.changes.size()));
    for (const auto &[frame, pads] : data.changes) {
        body.U32(frame);
        for (const uint16_t pad : pads) {
            body.U16(pad);
        }
    }
    body.U32(static_cast<uint32_t>(data.hashes.size()));
    for (const auto &[frame, hash] : data.hashes) {
        body.U32(frame);
        body.U32(hash);
    }
    std::vector<uint8_t> packed;
    if (!Pack(body.bytes, packed, 6)) {
        return false;
    }
    head.U32(static_cast<uint32_t>(body.bytes.size()));
    head.U32(static_cast<uint32_t>(packed.size()));
    FILE *f = WriteOpen(path);
    if (!f) {
        return false;
    }
    const bool ok = fwrite(head.bytes.data(), 1, head.bytes.size(), f) == head.bytes.size() && fwrite(packed.data(), 1, packed.size(), f) == packed.size();
    fclose(f);
    return ok;
}

bool MatchReplay::Read(const std::string &path, Data &data, bool headOnly, std::string &error) {
    std::vector<uint8_t> bytes;
    if (!ReadAll(path, bytes, headOnly ? kReplayHeadMost : SIZE_MAX)) {
        error = "Can't read " + path;
        return false;
    }
    ReplayIn in(bytes);
    data = {};
    if (!ReadReplayHead(in, data, error)) {
        return false;
    }
    const uint32_t rawSize = in.U32(), packedSize = in.U32();
    if (!in.ok) {
        error = "The replay's file is cut short.";
        return false;
    }
    if (headOnly) {
        return true;
    }
    std::vector<uint8_t> raw;
    if (packedSize > bytes.size() - in.at || !Unpack(bytes.data() + in.at, packedSize, rawSize, raw)) {
        error = "The replay's file is cut short.";
        return false;
    }
    ReplayIn body(raw);
    data.state.resize(body.U32());
    body.Raw(data.state.data(), data.state.size());
    const uint32_t changes = body.U32();
    for (uint32_t n = 0; n < changes && body.ok; n++) {
        const uint32_t frame = body.U32();
        Pads pads{};
        for (uint16_t &pad : pads) {
            pad = body.U16();
        }
        data.changes[frame] = pads;
    }
    const uint32_t hashes = body.U32();
    for (uint32_t n = 0; n < hashes && body.ok; n++) {
        const uint32_t frame = body.U32();
        data.hashes[frame] = body.U32();
    }
    if (!body.ok) {
        error = "The replay's file is cut short.";
        return false;
    }
    return true;
}

std::vector<MatchReplay::Entry> MatchReplay::List(const std::string &folder) {
    struct Found {
        int64_t when;
        Entry entry;
    };
    std::vector<Found> found;
    std::error_code ignored;
    if (folder.empty()) {
        return {};
    }
    for (const auto &file : std::filesystem::directory_iterator(TextPath(folder), ignored)) {
        if (file.path().extension() != kReplayExtension) {
            continue;
        }
        Data data;
        std::string error;
        const std::string path = PathText(file.path());
        if (!Read(path, data, true, error)) {
            continue;
        }
        Entry entry;
        entry.path = path;
        entry.title = ReplayTitle(data);
        entry.playable = data.game == PlayedId() && data.version == BuildVersion() && data.stateVersion == Port::StateVersion();
        if (!entry.playable) {
            entry.detail = "Kept by version " + data.version + ": only the version that kept a match can play it again.";
        } else {
            entry.detail = "Watch it, step through it and play on from it. The bar at the bottom shows the controls.";
        }
        found.push_back({data.when, std::move(entry)});
    }
    std::sort(found.begin(), found.end(), [](const Found &a, const Found &b) { return a.when > b.when; });
    std::vector<Entry> list;
    for (Found &one : found) {
        list.push_back(std::move(one.entry));
    }
    return list;
}

// ---------------------------------------------------------------------------------------------------------------
// The port's part: keeping a match

uint32_t Port::GameHash() {
    // (the game alone: not its picture, which the viewer's switches draw over, nor the sound side, which a custom
    // soundtrack changes)
    const bool picture = opt.hashPicture, noPicture = opt.hashNoPicture, noSound = opt.hashNoSound;
    opt.hashPicture = false;
    opt.hashNoPicture = true;
    opt.hashNoSound = true;
    const uint32_t hash = StateHash();
    opt.hashPicture = picture;
    opt.hashNoPicture = noPicture;
    opt.hashNoSound = noSound;
    return hash;
}

void Port::MatchBegin(const std::vector<uint8_t> *from) {
    MatchReplay &r = matches;
    const bool online = from != nullptr;
    if (getenv("CPS2RECOMP_REPLAY_DEBUG")) {
        fprintf(stderr, "replay: a match begins (%s)\n", online ? "online" : "offline");
    }
    r.made = {};
    r.made.game = PlayedId();
    r.made.version = BuildVersion();
    r.made.stateVersion = StateVersion();
    r.made.when = static_cast<int64_t>(std::time(nullptr));
    r.made.online = online;
    if (online) {
        r.made.label = "Online";
        for (int player = 0; player < Machine::kMaxPlayers; player++) {
            if (net->MachineOf(player) >= 0 && net->MachineOf(player) != net->Local() && !net->Name(player).empty()) {
                r.made.label = "Online vs " + net->Name(player);
                break;
            }
        }
    }
    for (const Feature &feature : TheGame().features) {
        r.made.features.push_back({feature.name, FeatureSetting(feature.name)});
    }
    // (an online set's score as it begins: the replay counts on from it, Port::MatchWon)
    r.wonNow = -1;
    if (online && net->Set().Counting() && net->Players() <= 2) {
        ReplayHead::Set &set = r.made.set;
        set.known = true;
        set.target = net->Set().Target();
        for (int side = 0; side < 2; side++) {
            set.names[side] = net->Name(side);
            set.from[side] = net->Set().Score(side);
        }
    }
    if (from) {
        r.made.state = *from;
    } else {
        KeepState(r.made.state);
    }
    if (!from && getenv("CPS2RECOMP_REPLAY_DEBUG")) {
        fprintf(stderr, "replay: begins at hash %08x\n", GameHash());
    }
    r.lastFought = 0;
    r.lastHeld = {};
    r.madeFighting = false;
    r.recording = true;
}

void Port::MatchEnd(bool keep) {
    MatchReplay &r = matches;
    if (!r.recording) {
        return;
    }
    r.recording = false;
    MatchReplay::Data &made = r.made;
    // (the match, and a moment after its last round)
    const uint32_t frames = std::min(made.frames, r.lastFought + MatchReplay::kTail);
    made.frames = frames;
    made.changes.erase(made.changes.lower_bound(frames), made.changes.end());
    for (auto &win : made.set.wins) {
        win.first = std::min(win.first, frames);
    }
    made.hashes.erase(made.hashes.upper_bound(frames), made.hashes.end());
    const std::string folder = matches.folder;
    // (a match somebody played: the attract mode's fights have next to no input)
    if (!keep || folder.empty() || made.fought < MatchReplay::kLeast || made.changes.size() < 20) {
        if (getenv("CPS2RECOMP_REPLAY_DEBUG")) {
            fprintf(stderr, "replay: not kept (keep %d, folder '%s', %u frames fought, %zu changes)\n", keep, folder.c_str(), made.fought,
                    made.changes.size());
        }
        made = {};
        return;
    }
    std::error_code ignored;
    std::filesystem::create_directories(TextPath(folder), ignored);
    char stamp[32] = "";
    const std::time_t when = static_cast<std::time_t>(made.when);
    if (const std::tm *local = std::localtime(&when)) {
        std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", local);
    }
    const std::string path = folder + stamp + kReplayExtension;
    if (MatchReplay::Write(path, made)) {
        fprintf(stderr, "replay: kept %s (%s, %zu rounds, %zu changes of the controls)\n", path.c_str(), MatchReplay::Length(made.frames).c_str(),
                made.rounds.size(), made.changes.size());
    } else {
        fprintf(stderr, "replay: cannot write %s\n", path.c_str());
    }
    made = {};
    // (the oldest go)
    std::vector<std::string> files;
    for (const auto &file : std::filesystem::directory_iterator(TextPath(folder), ignored)) {
        if (file.path().extension() == kReplayExtension) {
            files.push_back(PathText(file.path()));
        }
    }
    std::sort(files.begin(), files.end()); // (named by their time)
    for (size_t n = 0; n + MatchReplay::kMost < files.size(); n++) {
        std::filesystem::remove(TextPath(files[n]), ignored);
    }
}

void Port::MatchFrame(const uint16_t *pressed, bool fighting) {
    MatchReplay &r = matches;
    if (fighting && !r.madeFighting) {
        r.made.rounds.insert(r.made.frames);
    }
    r.madeFighting = fighting;
    MatchReplay::Pads held{};
    std::copy(pressed, pressed + held.size(), held.begin());
    if (r.made.frames == 0 || held != r.lastHeld) {
        r.made.changes[r.made.frames] = held;
        r.lastHeld = held;
    }
    if (fighting) {
        r.lastFought = r.made.frames;
        r.made.fought++;
    }
}

bool Port::MatchRanOut() const {
    const MatchReplay &r = matches;
    // (an online first-to set not yet won: kept whole, the pauses between its matches too)
    if (r.made.set.known && r.made.set.target && net && net->Set().Winner() < 0) {
        return r.made.frames >= MatchReplay::kLongestSet;
    }
    return r.made.frames - r.lastFought > MatchReplay::kQuiet || r.made.frames >= MatchReplay::kLongest;
}

// Online: the set's seats changed and its score started again (Netplay::Frame): the set kept so far ends there
void Port::MatchSetRestarted() {
    if (matches.recording && matches.made.set.known) {
        MatchEnd();
    }
}

// Online, the same for each frame that has every player's real controls. The game as a frame had it is the state kept
// before it; what is not in the controls is left out (a player's menu stopping the game for both) or ends the replay
// (an event that changed the game itself: a mode started, an option changed), the next beginning after it.
void Port::MatchConfirmed(const ConfirmedFrame &f) {
    MatchReplay &r = matches;
    const Game &game = TheGame();
    const int won = r.wonNow; // (a match the set counted on this frame, Port::MatchWon: after it, in the replay)
    r.wonNow = -1;
    bool began = false; // (... unless the replay begins with it: the score it begins with has it already)
    if (f.changed) {
        MatchEnd();
        r.wasFighting = false; // (a round still fought: kept from here on)
    }
    if (!f.ran || f.changed) {
        return;
    }
    const bool on = FeatureOn("match_replays") && game.fighting && !(game.inTraining && game.inTraining());
    if (!on) {
        MatchEnd();
        return;
    }
    if (!r.recording && f.fighting && !r.wasFighting) {
        if (f.eventsAhead) {
            return;
        }
        MatchBegin(&f.before);
        began = true;
    }
    r.wasFighting = f.fighting;
    if (!r.recording) {
        return;
    }
    MatchFrame(f.pads, f.fighting);
    r.made.frames++;
    if (won >= 0 && !began && r.made.set.known) {
        r.made.set.wins.push_back({r.made.frames, won});
    }
    if (f.hashed) {
        r.made.hashes[r.made.frames] = f.hash; // (the match's own: the game without its picture or sound, as GameHash)
    }
    if (MatchRanOut()) {
        MatchEnd();
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Each frame

void Port::MatchBefore(uint16_t *pressed) {
    MatchReplay &r = matches;
    if (r.playing) {
        const uint32_t sparse = MatchReplay::kKeepEvery;
        if (!r.anyTaken()) {
            // A state now and then, to go back to from anywhere (packed on another thread: a state is a few hundred KB)
            if (r.at > 0 && r.at % sparse == 0 && !r.kept.count(r.at)) {
                auto raw = std::make_shared<std::vector<uint8_t>>();
                KeepState(*raw);
                const MatchReplay::Pads now = r.now;
                r.kept[r.at] = std::async(std::launch::async, [raw, now] {
                                   MatchReplay::Kept kept;
                                   kept.size = raw->size();
                                   kept.now = now;
                                   Pack(*raw, kept.packed, 1);
                                   return kept;
                               }).share();
            }
        }
        const auto change = r.play.changes.find(r.at);
        if (change != r.play.changes.end()) {
            r.now = change->second;
        }
        uint16_t own[Machine::kMaxPlayers];
        memcpy(own, pressed, sizeof(own));
        for (size_t p = 0; p < r.now.size(); p++) {
            pressed[p] = r.at < r.play.frames ? r.now[p] : 0;
        }

        for (int side = 0; side < 2; side++) {
            if (!r.Taken(side)) {
                continue;
            }
            // (the side is the player's, from the controls that took it: all but the button that took it, until let go)
            uint16_t held = own[r.takenBy[side]];
            if (r.startHeld[side]) {
                if (held & (kStart | kCoin)) {
                    held &= static_cast<uint16_t>(~(kStart | kCoin));
                } else {
                    r.startHeld[side] = false;
                }
            }
            pressed[side] = held;
            // (a match against the computer: its side reads no controls until it is a person's)
            if (!battle::GiveToPerson(side)) {
                r.note = "WAITING FOR THE CPU'S MOVE TO END";
                r.noteUntil = tick + 2;
            }
        }
        // (and every frame's state lately, for a frame back and rewind: not on the long way to a far place)
        if (!r.anyTaken() && r.skip < static_cast<int64_t>(MatchReplay::kRingMost)) {
            StateRing::Input input;
            memcpy(input.players, pressed, sizeof(input.players));
            std::vector<uint8_t> state;
            KeepState(state);
            r.ring.Push(r.at, input, std::move(state), MatchReplay::kRingMost, MatchReplay::kRingMostBytes);
        }
        return;
    }
    const Game &game = TheGame();
    const bool on = FeatureOn("match_replays") && game.fighting && !(game.inTraining && game.inTraining()) && !FastForward();
    const bool fighting = on && game.fighting();
    if (!r.recording && fighting && !r.wasFighting) {
        MatchBegin();
    }
    r.wasFighting = fighting;
    if (r.recording) {
        MatchFrame(pressed, fighting);
    }
}

// (the last frame run again with other controls: Port::EarlyAmend)
void Port::MatchAmend(const uint16_t *pressed) {
    MatchReplay &r = matches;
    if (!r.recording || r.made.frames == 0) {
        return;
    }
    MatchReplay::Pads held{};
    std::copy(pressed, pressed + held.size(), held.begin());
    r.made.changes[r.made.frames - 1] = held;
    r.lastHeld = held;
    if (r.made.frames % MatchReplay::kHashEvery == 0) {
        r.made.hashes[r.made.frames] = GameHash();
    }
}

void Port::MatchAfter() {
    MatchReplay &r = matches;
    const Game &game = TheGame();
    if (r.playing) {
        r.at++;
        const bool fighting = game.fighting && game.fighting();
        if (opt.exportVideo && (r.at % 60 == 0 || r.at == r.play.frames)) {
            printf("export: %u/%u\n", r.at, r.play.frames); // (the launcher's Tools tab shows how far it is)
            fflush(stdout);
        }
        if (!r.anyTaken()) {
            if (fighting && !r.fightingNow) {
                r.play.rounds.insert(r.at - 1); // (online matches' rounds are found as they play)
                if (r.toRound && r.at - 1 > r.toRoundFrom) {
                    r.toRound = false;
                    r.skip = 0;
                }
            }
            const auto hash = r.play.hashes.find(r.at);
            if (hash != r.play.hashes.end() && hash->second != GameHash()) {
                if (!r.outOfStep) {
                    fprintf(stderr, "replay: out of step at frame %u\n", r.at);
                }
                r.outOfStep = true;
            }
            if (r.loopTo > r.loopFrom && r.at >= static_cast<uint32_t>(r.loopTo)) {
                r.pendingSeek = r.loopFrom; // (the loop: back to its start, at the next tick)
            } else if (r.at == r.play.frames && !r.over) {
                // (its last frame: stopped there, to go back or to play on from)
                r.over = true;
                r.skip = 0;
                r.toRound = false;
                r.fastHeld = false;
                paused = !opt.headless; // (a test's run goes on, with nothing held)
                steps = 0;
                fprintf(stderr, "replay: over after %u frames%s\n", r.at, r.outOfStep ? ", out of step" : ", in step");
                if (opt.exportVideo) {
                    exportDone = quit = true; // (the whole replay is in the video)
                }
            }
        }
        r.fightingNow = fighting;
        return;
    }
    if (!r.recording) {
        return;
    }
    r.made.frames++;
    if (r.made.frames % MatchReplay::kHashEvery == 0) {
        r.made.hashes[r.made.frames] = GameHash();
    }
    const bool on = FeatureOn("match_replays") && !(game.inTraining && game.inTraining());
    if (!on || MatchRanOut()) {
        MatchEnd();
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Playing one

bool Port::MatchPlay(const std::string &path, std::string &error) {
    MatchReplay &r = matches;
    if (net || waitingHost) {
        error = "Not while a match is hosted or played online.";
        return false;
    }
    MatchReplay::Data data;
    if (!MatchReplay::Read(path, data, false, error)) {
        return false;
    }
    if (data.game != PlayedId() || data.version != BuildVersion() || data.stateVersion != StateVersion()) {
        error = "Kept by version " + data.version + ": only the version that kept a match can play it again.";
        return false;
    }
    MatchEnd();
    if (r.playing) {
        // (another one: the player's own game and features stay the ones kept)
        for (const auto &[name, value] : r.ownFeatures) {
            SetFeatureForNow(name.c_str(), value);
        }
    } else {
        // (the features a replay is played with, as they were: the rest, the viewer's switches among them, are the
        // player's own all along)
        KeepState(r.ownState);
        r.ownFeatures.clear();
        for (const Feature &feature : TheGame().features) {
            if (Shared(feature)) {
                r.ownFeatures[feature.name] = FeatureSetting(feature.name);
            }
        }
    }
    r.play = std::move(data);
    r.path = path;
    for (const auto &[name, value] : r.play.features) {
        for (const Feature &feature : TheGame().features) {
            if (name == feature.name && Shared(feature)) {
                SetFeatureForNow(feature.name, value);
            }
        }
    }
    r.playing = true;
    r.kept.clear();
    r.ring.Clear();
    r.slow = 1;
    r.loopFrom = r.loopTo = -1;
    r.fastHeld = r.rewindHeld = false;
    r.pendingSeek = r.dragTo = -1;
    r.dragging = false;
    r.mouseHeld = r.mousePressed = 0;
    r.mouseUntil = 0;
    SetWatching(true);
    rewind.ring.Clear();
    practice = {};
    MatchSeek(0, true);
    paused = false;
    steps = 0;
    r.barUntil = tick + MatchReplay::kBarTicks * 2;
    r.lastPads[0] = r.lastPads[1] = 0xFFFF; // (what is held now is not a press)
    fprintf(stderr, "replay: playing %s (%s, %zu rounds)\n", path.c_str(), MatchReplay::Length(r.play.frames).c_str(), r.play.rounds.size());
    return true;
}

void Port::MatchStop(bool putBack) {
    MatchReplay &r = matches;
    if (!r.playing) {
        return;
    }
    r.playing = false;
    SetWatching(false);
    for (const auto &[name, value] : r.ownFeatures) {
        SetFeatureForNow(name.c_str(), value);
    }
    if (putBack && !r.ownState.empty()) {
        PutBackState(r.ownState);
    }
    machine->audio.clear();
    r.ownState.clear();
    r.ownFeatures.clear();
    r.kept.clear();
    r.ring.Clear();
    r.play = {};
    r.takenState.clear();
    r.takenBy[0] = r.takenBy[1] = -1;
    r.skip = 0;
    r.toRound = false;
    r.wasFighting = true; // (the player's own game, back in the middle of whatever it was: not a match's beginning)
    paused = false;
    steps = 0;
    rewind.ring.Clear();
}

void Port::MatchSeek(int64_t to, bool afresh) {
    MatchReplay &r = matches;
    const uint32_t target = static_cast<uint32_t>(std::clamp<int64_t>(to, 0, r.play.frames));
    r.takenBy[0] = r.takenBy[1] = -1;
    r.startHeld[0] = r.startHeld[1] = false;
    r.takenState.clear();
    r.over = false;
    r.toRound = false;
    r.pendingSeek = -1;
    // (on from here, when there is no kept state between: the frames from here run)
    auto it = r.kept.upper_bound(target);
    const uint32_t nearest = it == r.kept.begin() ? 0 : std::prev(it)->first;
    if (!afresh && target >= r.at && nearest <= r.at) {
        r.skip = target - r.at;
        return;
    }
    // (else the nearest state kept at or before it; the match's own beginning if none)
    uint32_t from = 0;
    MatchReplay::Pads now{};
    const std::vector<uint8_t> *state = &r.play.state;
    std::vector<uint8_t> raw;
    if (it != r.kept.begin()) {
        --it;
        const MatchReplay::Kept &kept = it->second.get();
        if (Unpack(kept.packed.data(), kept.packed.size(), kept.size, raw)) {
            from = it->first;
            now = kept.now;
            state = &raw;
        }
    }
    PutBackState(*state);
    if (getenv("CPS2RECOMP_REPLAY_DEBUG")) {
        fprintf(stderr, "replay: put back at %u, hash %08x\n", from, GameHash());
    }
    machine->audio.clear();
    r.ring.Clear();
    r.at = from;
    r.now = now;
    r.fightingNow = from > 0 && TheGame().fighting && TheGame().fighting();
    r.skip = static_cast<int64_t>(target - from);
    if (target < from + 1) {
        r.outOfStep = false;
    }
    // (the instant replay's states and controls are of another time now)
    replay.kept.clear();
    replay.inputs.clear();
}

// A frame back (or `frames`): the state before the frame before it put back from the ring and that frame run again,
// drawn and unheard, so that the picture is of the frame it is now at; from further than the ring goes, a seek
bool Port::MatchBack(int frames) {
    MatchReplay &r = matches;
    if (r.at <= 1) {
        if (r.at == 0) {
            return false;
        }
        MatchSeek(0);
        return true;
    }
    const uint32_t target = r.at > static_cast<uint32_t>(frames) ? r.at - static_cast<uint32_t>(frames) : 1;
    if (r.ring.Empty() || r.ring.OldestFrame() > target - 1) {
        MatchSeek(target);
        return true;
    }
    r.ring.DropFrom(target);
    StateRing::Kept kept;
    if (!r.ring.Pop(kept) || kept.frame != target - 1) {
        MatchSeek(target);
        return true;
    }
    PutBackState(kept.state);
    const size_t sound = machine->audio.size();
    Step(kept.input.players);
    machine->audio.resize(sound);
    r.at = target;
    std::copy(std::begin(kept.input.players), std::end(kept.input.players), r.now.begin());
    // (`now` is what was held at the frame before: the change at `at`, if any, comes next)
    r.over = false;
    r.fightingNow = TheGame().fighting && TheGame().fighting();
    replay.kept.clear();
    replay.inputs.clear();
    return true;
}

bool Port::MatchRetry() {
    MatchReplay &r = matches;
    if (!r.playing || r.takenState.empty()) {
        return false;
    }
    PutBackState(r.takenState);
    machine->audio.clear();
    r.at = r.takenAt;
    r.now = r.takenNow;
    r.skip = 0;
    r.retries++;
    for (int side = 0; side < 2; side++) {
        r.startHeld[side] = r.Taken(side) && (pad[r.takenBy[side]] & (kStart | kCoin));
    }
    r.note = "RESET TO " + MatchReplay::Length(r.takenAt);
    r.noteUntil = tick + 120;
    paused = false;
    return true;
}

bool Port::MatchWatch() {
    MatchReplay &r = matches;
    if (!r.playing || !r.anyTaken()) {
        return false;
    }
    const uint32_t at = r.takenAt;
    PutBackState(r.takenState);
    machine->audio.clear();
    r.at = at;
    r.now = r.takenNow;
    r.takenBy[0] = r.takenBy[1] = -1;
    r.takenState.clear();
    r.ring.DropFrom(at);
    r.skip = 0;
    r.retries = 0;
    paused = true; // (stopped where it was taken, to look at it)
    steps = 0;
    r.note = "WATCHING";
    r.noteUntil = tick + 120;
    r.barUntil = tick + MatchReplay::kBarTicks;
    r.lastPads[0] = r.lastPads[1] = 0xFFFF;
    return true;
}

void Port::MatchTake(int side, int by, uint16_t button) {
    MatchReplay &r = matches;
    if (r.Taken(side)) {
        return;
    }
    if (!r.anyTaken()) {
        KeepState(r.takenState);
        r.takenAt = r.at;
        r.takenNow = r.now;
        r.retries = 0;
    }
    r.takenBy[side] = by;
    r.startHeld[side] = (button & (kStart | kCoin)) != 0;
    r.over = false;
    r.fastHeld = r.rewindHeld = false;
    r.skip = 0;
    r.toRound = false;
    r.slow = 1;
    paused = false;
    steps = 0;
    r.note = side == 0 ? "PLAYING AS P1" : "PLAYING AS P2";
    r.noteUntil = tick + 150;
}

namespace {
    // The Replay viewer page's switch for a training readout (none: the game has no such readout)
    std::string ViewerName(const char *shown) {
        return std::string("replay_") + shown;
    }
    bool HasFeature(const std::string &name) {
        return std::any_of(TheGame().features.begin(), TheGame().features.end(), [&name](const Feature &f) { return name == f.name; });
    }
} // namespace

void Port::MatchSwitch(std::initializer_list<const char *> shown, const char *what) {
    MatchReplay &r = matches;
    bool any = false, on = false;
    for (const char *name : shown) {
        if (HasFeature(ViewerName(name))) {
            on = on || FeatureSetting(ViewerName(name).c_str()) == 0; // (any off: all on; else all off)
            any = true;
        }
    }
    if (!any) {
        r.note = std::string("NO ") + what + " IN THIS GAME";
    } else {
        for (const char *name : shown) {
            if (HasFeature(ViewerName(name))) {
                SetFeatureValue(ViewerName(name).c_str(), on ? 1 : 0);
            }
        }
        r.note = std::string(what) + (on ? " ON" : " OFF");
    }
    r.noteUntil = tick + 120;
    if (paused && r.at >= 2) {
        // (stopped: the frame drawn again with them, from two before: hit boxes are drawn a frame after they are found)
        MatchBack(2);
        r.pendingRun += 2;
    }
}

void Port::MatchControls() {
    MatchReplay &r = matches;
    const uint16_t held[2] = {pad[0], pad[1]};
    const uint16_t pressed[2] = {static_cast<uint16_t>(held[0] & ~r.lastPads[0]), static_cast<uint16_t>(held[1] & ~r.lastPads[1])};
    r.lastPads[0] = held[0];
    r.lastPads[1] = held[1];
    const uint16_t clicked = r.mousePressed, mouse = r.mouseHeld | r.mousePressed;
    r.mousePressed = 0;
    if (!r.playing || menu.IsOpen()) {
        r.mouseHeld = 0;
        return;
    }
    // Taking a side over: Start for that pad's own side, Coin for the other; either again, from the pad playing,
    // gives it back (watching again from where it was taken)
    for (int p = 0; p < 2; p++) {
        const uint16_t button = (pressed[p] & kStart) ? kStart : (pressed[p] & kCoin) ? kCoin : 0;
        if (!button) {
            continue;
        }
        if (r.takenBy[0] == p || r.takenBy[1] == p) {
            MatchWatch();
            return;
        }
        const int side = button == kStart ? p : 1 - p;
        if (!r.Taken(side)) {
            MatchTake(side, p, button);
        }
    }
    if (r.anyTaken()) {
        r.fastHeld = r.rewindHeld = false;
        return; // (the controls are the game's now)
    }
    const uint16_t any = pressed[0] | pressed[1] | clicked, all = held[0] | held[1] | mouse;
    if (any || (all & (kLeft | kRight))) {
        r.barUntil = tick + MatchReplay::kBarTicks;
    }
    if (any & kDown) {
        if (r.over) {
            MatchSeek(0); // (at its end: from the beginning again)
            paused = false;
        } else {
            paused = !paused;
        }
        steps = 0;
    }
    if (any & kUp) {
        r.slow = r.slow == 1 ? 2 : r.slow == 2 ? 4 : 1;
        r.note = r.slow == 1 ? "FULL SPEED" : r.slow == 2 ? "SLOW MOTION 1/2" : "SLOW MOTION 1/4";
        r.noteUntil = tick + 120;
    }
    // Left and right: stopped, a frame back and on (held, frame after frame); playing, rewind and fast forward held
    for (int way = 0; way < 2; way++) {
        const uint16_t button = way == 0 ? kLeft : kRight;
        r.heldTicks[way] = (all & button) ? r.heldTicks[way] + 1 : 0;
    }
    if (paused) {
        r.fastHeld = r.rewindHeld = false;
        for (int way = 0; way < 2; way++) {
            const int ticks = r.heldTicks[way];
            if (ticks == 1 || (ticks > MatchReplay::kHoldTicks && ticks % 2 == 0)) {
                if (way == 0) {
                    r.pendingBack++;
                } else {
                    r.pendingRun++;
                }
            }
        }
    } else {
        r.rewindHeld = (all & kLeft) && !(all & kRight);
        r.fastHeld = (all & kRight) && !(all & kLeft) && !r.over;
    }
    // The punches: the round before (or the start of this one) and the next; the loop's marks
    if (any & kPunch1) {
        // (the latest round beginning before now, by more than a second: pressed early in a round, the round before)
        uint32_t to = 0;
        for (const uint32_t round : r.play.rounds) {
            if (round + 60 < r.at) {
                to = round;
            }
        }
        MatchSeek(to);
        r.note = to == 0 ? "FROM THE BEGINNING" : "ROUND START";
        r.noteUntil = tick + 90;
    }
    if (any & kPunch2) {
        const auto next = r.play.rounds.upper_bound(r.at + 1);
        if (next != r.play.rounds.end()) {
            MatchSeek(*next);
        } else if (r.at < r.play.frames) {
            // (no later round known yet, as for an online match's: on until one begins, or to the end)
            r.skip = r.play.frames - r.at;
            r.toRound = true;
            r.toRoundFrom = r.at;
        }
        r.note = "NEXT ROUND";
        r.noteUntil = tick + 90;
    }
    if (any & kPunch3) {
        if (r.loopFrom < 0) {
            r.loopFrom = r.at;
            r.note = menu.Font() ? "LOOP FROM HERE: THE SAME BUTTON ENDS IT" : "LOOP FROM HERE: HP AGAIN ENDS IT";
        } else if (r.loopTo < 0 && r.at > static_cast<uint32_t>(r.loopFrom) + 10) {
            r.loopTo = r.at;
            r.note = "LOOPING " + MatchReplay::Length(static_cast<uint32_t>(r.loopFrom)) + " TO " + MatchReplay::Length(r.at);
            MatchSeek(r.loopFrom);
        } else {
            r.loopFrom = r.loopTo = -1;
            r.note = "LOOP OFF";
        }
        r.noteUntil = tick + 150;
    }
    // The kicks: the readouts on and off
    if (any & kKick1) {
        MatchSwitch({"hit_boxes", "throw_range"}, "HIT BOXES");
    }
    if (any & kKick2) {
        MatchSwitch({"input_display"}, "INPUT DISPLAY");
    }
    if (any & kKick3) {
        MatchSwitch({"frame_meter", "frame_data", "damage_readout", "stun_readout", "custom_combo_readout", "attack_readout"}, "FRAME DATA");
    }
}

// A tick of a replay being played (while no side is taken): -1 the port's own tick goes on (Tick), else whether the
// game ran
int Port::MatchTick() {
    MatchReplay &r = matches;
    r.playTicks++;
    MatchControls();
    if (!r.playing || r.anyTaken()) {
        return -1;
    }
    if (r.dragTo >= 0 && (r.dragTo >= r.at || r.skip <= 0 || r.skip > static_cast<int64_t>(MatchReplay::kKeepEvery))) {
        // (the timeline clicked or dragged: not while it is still on its way back to the last place asked for, or a drag
        // would never show one)
        const int64_t to = r.dragTo;
        r.dragTo = -1;
        if (r.loopTo >= 0 && (to < r.loopFrom || to >= r.loopTo)) {
            r.loopFrom = r.loopTo = -1; // (out of the loop: it is over)
            r.note = "LOOP OFF";
            r.noteUntil = tick + 90;
        }
        if (to != r.at) {
            MatchSeek(to);
            if (r.skip == 0) {
                r.pendingRun = 1; // (a kept state put back has no picture until a frame runs)
            }
        }
    }
    if (r.pendingSeek >= 0) {
        const int64_t to = r.pendingSeek;
        MatchSeek(to);
    }
    if (r.skip > 0) {
        // (on the way to a place: unheard, as many frames as a tick has time for)
        // (drawn: a tick's first, to see it go by, and the last few, as hit boxes are drawn a frame after they are found)
        const auto began = std::chrono::steady_clock::now();
        bool first = true;
        while (r.skip > 0 && r.playing && !r.anyTaken() && (MsSince(began) < MatchReplay::kSeekMs || r.skip == 1)) {
            r.skip--;
            machine->drawing = first || r.skip < 3 || r.toRound;
            first = false;
            RunFrame();
            machine->audio.clear();
        }
        machine->drawing = true;
        if (r.skip == 0) {
            r.toRound = false;
        }
        return 1;
    }
    if (r.pendingBack > 0) {
        r.pendingBack--;
        return MatchBack(1) ? 1 : 0;
    }
    if (r.rewindHeld) {
        if (!MatchBack(MatchReplay::kRewindFrames)) {
            r.note = "THE BEGINNING";
            r.noteUntil = tick + 60;
        }
        return 1;
    }
    if (paused) {
        if (r.pendingRun > 0 || steps > 0) {
            if (r.pendingRun > 0) {
                r.pendingRun--;
            } else {
                steps--;
            }
            if (r.at < r.play.frames) {
                RunFrame();
                return 1;
            }
        }
        return 0;
    }
    if (r.fastHeld) {
        for (int n = 0; n < MatchReplay::kFastForward && !r.over && r.playing; n++) {
            RunFrame();
            machine->audio.clear();
        }
        return 1;
    }
    if (r.slow > 1 && r.playTicks % static_cast<uint64_t>(r.slow) != 0) {
        return 0;
    }
    RunFrame();
    return 1;
}

// ---------------------------------------------------------------------------------------------------------------
// The bar at the bottom: where it is in the match, and the controls; and the mouse on it

namespace {
    using arcaderecomp::Ink;
    using recomp::text::Color;

    // The transport's little pictures, 7 dots tall, drawn from (x, y), a dot `s` pixels
    enum class Icon { Start, Back, Rewind, Play, Pause, Forward, Step, Next };
    void DrawIcon(const Ink &c, float x, float y, float s, Icon icon, Color ink) {
        const auto fill = [&](float dx, float dy, float w, float h) { c.Fill(x + dx * s, y + dy * s, w * s, h * s, ink); };
        const auto tri = [&](float dx, bool right) { c.Triangle(x + dx * s, y, s, right, ink); }; // (pointing right or left)
        switch (icon) {
        case Icon::Start: fill(0, 0, 1, 7); tri(1, false); tri(4, false); break;
        case Icon::Back: fill(5, 0, 1, 7); tri(0, false); break;
        case Icon::Rewind: tri(0, false); tri(4, false); break;
        case Icon::Play: tri(0, true); break;
        case Icon::Pause: fill(0, 0, 2, 7); fill(3, 0, 2, 7); break;
        case Icon::Forward: tri(0, true); tri(4, true); break;
        case Icon::Step: tri(0, true); fill(4, 0, 1, 7); break;
        case Icon::Next: tri(0, true); tri(4, true); fill(8, 0, 1, 7); break;
        }
    }
    float IconWidth(Icon icon) {
        switch (icon) {
        case Icon::Start: case Icon::Next: return 9;
        case Icon::Rewind: case Icon::Forward: return 8;
        case Icon::Back: return 6;
        default: return 5;
        }
    }
    // The bar's letters: small, or the larger ones (a CRT's)
    struct Letters {
        const Ink &c;
        bool big;
        float Width(const std::string &s) const {
            return big ? c.TextWidth(s) : c.SmallTextWidth(s);
        }
        void Draw(float x, float y, Color ink, const std::string &s) const {
            if (big) {
                c.Text(x, y, ink, s);
            } else {
                c.SmallText(x, y, ink, s);
            }
        }
    };
    // "KEY: what it does", the key in a colour of its own
    struct Hint {
        std::string key, what;
        MatchReplay::Click click;
        bool lit = false;
    };
    constexpr Color kWhite{255, 255, 255, 255}, kDim{150, 156, 170, 255}, kLit{255, 214, 64, 255}, kRed{235, 64, 64, 255},
        kPanel{12, 14, 22, 200}, kKeyInk{110, 200, 255, 255}, kUnder{110, 200, 255, 70};
} // namespace

// A place on the picture a click does something at, lit up while the mouse is over it
void Port::MatchZone(const Ink &ink, float x, float y, float w, float h, MatchReplay::Click click) const {
    const MatchReplay &r = matches;
    r.zones.push_back({x, y, w, h, click});
    if (tick < r.mouseUntil && click != MatchReplay::Click::Timeline && r.mouseX >= x && r.mouseX < x + w && r.mouseY >= y && r.mouseY < y + h) {
        ink.Fill(x, y, w, h, kUnder);
    }
}

void Port::MatchBar(const Ink &c) const {
    using Click = MatchReplay::Click;
    const MatchReplay &r = matches;
    r.zones.clear();
    r.reach = 0;
    if (!r.playing) {
        return;
    }
    const int W = c.width, H = c.height;
    // On a CRT the menu's compact look, and here: the larger letters, fewer words, and nothing in the picture's edges,
    // which a television hides
    const bool big = menu.Compact() || CompactMenuChosen();
    const Letters letters{c, big};
    const float width = static_cast<float>(W), sideEdge = big ? std::round(width * 0.05f) : 8, lowEdge = big ? 12.0f : 0.0f;
    const int barChoice = FeatureValue("replay_bar"); // (0 shows itself as it is used, 1 always, 2 never)
    // (the frame data and its meter are along the bottom: the bar then goes up, under the life bars, out of their way)
    const bool high = FeatureValue("frame_meter") || FeatureValue("frame_data");
    const float noteY = high ? (big ? 96.0f : 86.0f) : 28;
    if (tick < r.noteUntil && !r.note.empty()) {
        const std::string note = c.Said(r.note);
        const float wn = c.SaidWidth(note), xn = (width - wn) / 2 + c.Beside(12);
        c.over ? c.Note(xn - 3, noteY, wn + 6, 12, kPanel.a, note) : c.Fill(xn - 3, noteY, wn + 6, 12, kPanel);
        c.SaidText(xn, noteY + 2, kLit, note);
    }
    // (ArcadeRecomp: in the launcher's look, the keys or the controller's buttons the player has in hand, by the names on them)
    const auto named = [&](uint32_t what, const char *arcade) {
        const std::string own = c.over && !big && called ? called(what) : "";
        return own.empty() ? c.Said(arcade) : own;
    };
    const auto arrow = [&](uint32_t way, const char *dots, const char *sign) {
        const std::string own = c.over && !byPad && called ? called(way) : "";
        return std::string(!c.over ? dots : own.size() == 1 ? own.c_str() : sign); // (a key that is a letter; else the arrow)
    };
    // (a row of them, centred, each to click)
    const auto hints = [&](float y, std::vector<Hint> row, float gap) {
        for (Hint &hint : row) {
            hint.what = c.Said(hint.what);
        }
        const auto widthOf = [&](const Hint &hint) { return letters.Width(hint.key + ": " + hint.what); };
        float total = -gap;
        for (const Hint &hint : row) {
            total += widthOf(hint) + gap;
        }
        float x = std::max(2.0f, std::round((width - total) / 2));
        for (const Hint &hint : row) {
            const float w = widthOf(hint);
            MatchZone(c, x - gap / 2 + 1, y - 2, w + gap - 2, big ? 12.0f : 9.0f, hint.click);
            letters.Draw(x, y, kKeyInk, hint.key);
            letters.Draw(x + letters.Width(hint.key) - (c.over ? 1 : 0), y, hint.lit ? kLit : big ? kWhite : kDim, ": " + hint.what);
            x += w + gap;
        }
    };
    if (r.anyTaken()) {
        // Playing on from the replay: who, and how to stop
        std::string line = r.Taken(0) && r.Taken(1) ? "PLAYING BOTH SIDES" : r.Taken(0) ? "PLAYING AS P1" : "PLAYING AS P2";
        line += "   FROM " + MatchReplay::Length(r.takenAt);
        if (r.retries) {
            line += "   RESETS " + std::to_string(r.retries);
        }
        line = c.Said(line);
        // (the button that stops it: Start for the pad's own side, Coin for the other)
        const int side = r.Taken(0) ? 0 : 1;
        const float w1 = c.TextWidth(line);
        const float y = high ? 45.0f : static_cast<float>(H) - 24 - lowEdge;
        c.Fill(0, y - 3, width, big ? 27.0f : 24.0f, kPanel);
        r.reach = c.over && !high ? H - static_cast<int>(y) + 3 : 0;
        c.Fill((width - w1) / 2 - 10, y, 7, 7, kRed);
        c.Text((width - w1) / 2, y, kWhite, line);
        const bool start = r.takenBy[side] == side;
        hints(y + 12, {{named(start ? kStart : kCoin, start ? "START" : "COIN"), big ? "STOP" : "STOP PLAYING", Click::StopPlaying},
                       {named(kGoesBack, "BACKSPACE / L1"), "RESET", Click::Reset}, {named(kOpensMenu, "ESC"), "MENU", Click::Menu}}, big ? 12.0f : 18.0f);
        return;
    }
    const auto xIn = [&r](float left, float across, int64_t at) {
        return left + across * (r.play.frames ? static_cast<float>(std::min<int64_t>(at, r.play.frames)) / static_cast<float>(r.play.frames) : 0);
    };
    if (barChoice == 2 || !(barChoice == 1 || paused || tick < r.barUntil || r.skip > 0 || r.over)) {
        // (out of the way: a thin line of where it is, at the very bottom)
        if (barChoice != 2 && r.play.frames) {
            const float left = big ? sideEdge : 0, across = width - 2 * left, y = high ? 40.0f : static_cast<float>(H) - 2 - lowEdge;
            c.Fill(left, y, across, 2, Color{0, 0, 0, 120});
            c.Fill(left, y, xIn(left, across, r.at) - left, 2, Color{235, 64, 64, 200});
        }
        return;
    }
    // (above the timeline, room for the rounds' names in the launcher's font)
    const float above = c.over && !big ? 4.0f : 0.0f, tall = (big ? 48.0f : 38.0f) + above, top = (high ? 42.0f : static_cast<float>(H) - tall - lowEdge) + above;
    c.Fill(0, top - above, width, tall, kPanel);
    r.reach = c.over && !high ? static_cast<int>(static_cast<float>(H) - top + above) : 0;
    const bool stopped = paused || r.over;
    std::string state = r.skip > 0 ? "SEEKING" : r.over ? "END" : paused ? "STOPPED" : r.rewindHeld ? "REWIND" : r.fastHeld ? "FAST x4" : "PLAYING";
    if (r.slow > 1 && !stopped) {
        state += r.slow == 2 ? " 1/2" : " 1/4";
    }
    if (r.outOfStep) {
        state = big ? "OUT OF STEP" : state + "  OUT OF STEP";
    }
    state = c.Said(state);
    const std::string where = MatchReplay::Length(r.at) + (big ? "/" : " / ") + MatchReplay::Length(r.play.frames);
    const float stateW = c.TextWidth(state), whereW = c.TextWidth(where);
    // The timeline: the rounds' beginnings marked, the loop shaded, where it is now (dragged: where it is taken to)
    const float rowY = top + (big ? 22.0f : 12.0f);
    const float left = big ? sideEdge + whereW + 8 : sideEdge;
    const float right = big ? width - sideEdge - c.TextWidth(c.Said("OUT OF STEP")) - 8 : width - sideEdge;
    const float across = right - left, lineY = top + (big ? 9.0f : 5.0f), thick = big ? 4.0f : 3.0f;
    const int64_t now = r.dragging && r.dragAt >= 0 ? r.dragAt : r.at;
    c.Fill(left, lineY, across, thick, Color{70, 74, 88, 255});
    if (r.loopFrom >= 0) {
        const float from = xIn(left, across, r.loopFrom), to = xIn(left, across, r.loopTo >= 0 ? r.loopTo : r.at);
        c.Fill(from, lineY - 2, std::max(1.0f, to - from), thick + 4, Color{80, 150, 255, 140});
    }
    c.Fill(left, lineY, xIn(left, across, now) - left, thick, kRed);
    int number = 0;
    for (auto round = r.play.rounds.begin(); round != r.play.rounds.end(); ++round) {
        const float x = xIn(left, across, *round);
        c.Fill(x, lineY - 2, 1, thick + 4, kWhite);
        const std::string count = std::to_string(++number), name = "Round " + count;
        if (c.over && !big) {
            const auto next = std::next(round);
            const float room = (next == r.play.rounds.end() ? right : xIn(left, across, *next)) - x;
            c.SmallText(x + 2, lineY - 8, kDim, c.SmallTextWidth(name) + 3 < room ? name : count);
        } else if (!big) {
            c.SmallText(x + 2, lineY - 7, kDim, "R" + count);
        }
    }
    c.Fill(xIn(left, across, now) - 1, lineY - 3, 3, thick + 6, kWhite);
    r.timelineLeft = left;
    r.timelineAcross = across;
    MatchZone(c, left - 4, top - 3, across + 8, big ? 21.0f : 14.0f, Click::Timeline);
    if (tick < r.mouseUntil && (r.dragging || MatchUnder(r.mouseX, r.mouseY) == Click::Timeline)) {
        // (the time the mouse is at, over it)
        const std::string at = MatchReplay::Length(static_cast<uint32_t>(MatchTimeAt(r.mouseX)));
        const float w = c.TextWidth(at);
        const float x = std::clamp(r.mouseX - w / 2, left, std::max(left, right - w)), y = top - above;
        if (c.over) {
            c.Box(x - 3, y - 13, w + 6, 12, kPanel.a);
        } else {
            c.Fill(x - 2, y - 12, w + 3, 11, kPanel);
        }
        c.Text(x, y - (c.over ? 11.0f : 10.0f), kWhite, at);
    }
    // Where it is, and how it plays: beside the timeline, or under it at the ends
    const float wordsY = big ? top + 7 : rowY;
    c.Text(sideEdge, wordsY, kWhite, where);
    c.Text(width - sideEdge - stateW, wordsY, r.over || r.outOfStep ? kLit : kWhite, state);
    if (!big) {
        c.SmallText(sideEdge, rowY + 10, kDim, c.Said("FRAME " + std::to_string(r.at)));
        const std::string label = c.over ? r.play.label : Upper(r.play.label);
        c.SmallText(width - sideEdge - c.SmallTextWidth(label), rowY + 10, kDim, label);
    }
    // The transport, in the middle: each picture, or a word where no picture says it, and its control under it (large:
    // beside it); lit, what is going on
    struct Button {
        Icon icon;
        std::string word; // (none: the picture)
        std::string key;
        bool lit;
        Click click;
    };
    const Button buttons[] = {
        {Icon::Start, "", named(kPunch1, fight::ButtonName(0)), false, Click::RoundStart},
        {stopped ? Icon::Back : Icon::Rewind, "", arrow(kLeft, "<", "\xE2\x86\x90"), r.rewindHeld, Click::Back},
        {stopped ? Icon::Play : Icon::Pause, "", arrow(kDown, "v", "\xE2\x86\x93"), stopped, Click::Play},
        {stopped ? Icon::Step : Icon::Forward, "", arrow(kRight, ">", "\xE2\x86\x92"), r.fastHeld, Click::On},
        {Icon::Next, "", named(kPunch2, fight::ButtonName(1)), r.toRound, Click::NextRound},
        {Icon::Play, r.slow == 2 ? "1/2" : r.slow == 4 ? "1/4" : c.Said("SLOW"), arrow(kUp, "^", "\xE2\x86\x91"), r.slow > 1, Click::Slow},
        {Icon::Play, c.Said("LOOP"), named(kPunch3, fight::ButtonName(2)), r.loopFrom >= 0, Click::Loop},
    };
    const float scale = big ? 2.0f : 1.0f;
    const auto faceOf = [&](const Button &b) { return !b.word.empty() ? letters.Width(b.word) : IconWidth(b.icon) * scale; };
    const auto cellOf = [&](const Button &b) {
        return big ? std::max(40.0f, letters.Width(b.key) + 4 + faceOf(b) + 8)
                   : std::max({24.0f, b.word.empty() ? 0.0f : faceOf(b) + 10, c.over ? letters.Width(b.key) + 6 : 0.0f});
    };
    float cells = 0;
    for (const Button &b : buttons) {
        cells += cellOf(b);
    }
    float x = std::round((width - cells) / 2);
    for (const Button &b : buttons) {
        const float cell = cellOf(b), face = faceOf(b), key = letters.Width(b.key);
        MatchZone(c, x, rowY - 2, cell, 18, b.click);
        const Color ink = b.lit ? kLit : kWhite, keyInk = b.lit ? kLit : kKeyInk;
        const float faceX = std::round(big ? x + (cell - key - 4 - face) / 2 + key + 4 : x + (cell - face) / 2);
        if (!b.word.empty()) {
            letters.Draw(faceX, rowY + (big ? 3.0f : 1.0f), ink, b.word);
        } else {
            DrawIcon(c, faceX, rowY, scale, b.icon, ink);
        }
        letters.Draw(big ? faceX - key - 4 : std::round(x + (cell - key) / 2), rowY + (big ? 3.0f : 10.0f), keyInk, b.key);
        x += cell;
    }
    // The readouts' switches and taking over, along the bottom
    const auto on = [](const char *name) { return FeatureSetting((std::string("replay_") + name).c_str()) != 0; };
    hints(top + (big ? 39.0f : 31.0f),
          {{named(kKick1, fight::ButtonName(3)), big ? "BOXES" : "HIT BOXES", Click::Boxes, on("hit_boxes")},
           {named(kKick2, fight::ButtonName(4)), "INPUTS", Click::Inputs, on("input_display")},
           {named(kKick3, fight::ButtonName(5)), big ? "DATA" : "FRAME DATA", Click::Data, on("frame_meter") || on("frame_data")},
           {named(kStart, "START"), big ? "PLAY P1" : "PLAY AS P1", Click::TakeP1},
           {named(kCoin, "COIN"), big ? "PLAY P2" : "PLAY AS P2", Click::TakeP2}}, big ? 6.0f : 12.0f);
}

MatchReplay::Click Port::MatchUnder(float x, float y) const {
    for (const MatchReplay::Zone &zone : matches.zones) {
        if (x >= zone.x && x < zone.x + zone.w && y >= zone.y && y < zone.y + zone.h) {
            return zone.click;
        }
    }
    return MatchReplay::Click::None;
}

int64_t Port::MatchTimeAt(float x) const {
    const MatchReplay &r = matches;
    if (r.timelineAcross <= 0) {
        return 0;
    }
    const float part = std::clamp((x - r.timelineLeft) / r.timelineAcross, 0.0f, 1.0f);
    return std::lround(part * static_cast<float>(r.play.frames));
}

// The mouse, at a place on the picture as MatchBar was given it. A button of the bar does what its control does (held
// for rewind and fast forward); the timeline goes where it is clicked, and follows a drag; the picture itself stops and
// plays; the wheel steps a frame. True when the in-game menu is asked for.
bool Port::MatchMouse(MatchReplay::Mouse what, float x, float y, int wheel) {
    using Click = MatchReplay::Click;
    MatchReplay &r = matches;
    if (!r.playing) {
        return false;
    }
    if (what != MatchReplay::Mouse::Up) {
        r.barUntil = r.mouseUntil = tick + MatchReplay::kBarTicks;
    }
    r.mouseX = x;
    r.mouseY = y;
    switch (what) {
    case MatchReplay::Mouse::Move:
        if (r.dragging) {
            r.dragTo = r.dragAt = MatchTimeAt(x);
        }
        return false;
    case MatchReplay::Mouse::Up:
        r.mouseHeld = 0;
        if (r.dragging) {
            r.dragging = false;
            paused = r.dragPaused;
        }
        return false;
    case MatchReplay::Mouse::Wheel:
        if (!r.anyTaken()) {
            paused = true;
            (wheel < 0 ? r.pendingRun : r.pendingBack) = std::min((wheel < 0 ? r.pendingRun : r.pendingBack) + std::abs(wheel), 10);
        }
        return false;
    case MatchReplay::Mouse::Down: break;
    }
    Click click = MatchUnder(x, y);
    if (click == Click::None && !r.anyTaken()) {
        click = Click::Play; // (the picture)
    }
    uint16_t button = 0;
    switch (click) {
    case Click::None: break;
    case Click::Timeline:
        r.dragging = true;
        r.dragPaused = paused;
        r.dragTo = r.dragAt = MatchTimeAt(x);
        paused = true;
        break;
    case Click::RoundStart: button = kPunch1; break;
    case Click::Back: button = kLeft; break;
    case Click::Play: button = kDown; break;
    case Click::On: button = kRight; break;
    case Click::NextRound: button = kPunch2; break;
    case Click::Slow: button = kUp; break;
    case Click::Loop: button = kPunch3; break;
    case Click::Boxes: button = kKick1; break;
    case Click::Inputs: button = kKick2; break;
    case Click::Data: button = kKick3; break;
    // (a side taken with the mouse is played with the first player's controls)
    case Click::TakeP1: MatchTake(0, 0, 0); break;
    case Click::TakeP2: MatchTake(1, 0, 0); break;
    case Click::StopPlaying: MatchWatch(); break;
    case Click::Reset: MatchRetry(); break;
    case Click::Menu: return true;
    }
    r.mousePressed |= button; // (pressed and let go between two ticks, it is still a press)
    r.mouseHeld = button;
    return false;
}

// ---------------------------------------------------------------------------------------------------------------
// The menu's Replays tab

namespace {
    // A row's code: a kept match's place in the list and what to do with it (kNothing: the row that says none are kept)
    enum MenuDo { kPlay, kRestart, kStop, kBack, kDoes };
    constexpr int kNothing = -1;
    int Code(size_t match, MenuDo what) {
        return static_cast<int>(match) * kDoes + what;
    }
} // namespace

void Port::MatchMenuRows() {
    MatchReplay &r = matches;
    matchList = MatchReplay::List(r.folder);
    menu.replays.clear();
    menu.replayPages.clear();
    std::set<std::string> names;
    for (size_t n = 0; n < matchList.size(); n++) {
        const MatchReplay::Entry &entry = matchList[n];
        const bool now = r.playing && entry.path == r.path;
        // (each its own page: its name the title, kept apart from another of the same)
        std::string name = (now ? "> " : "") + entry.title;
        for (int more = 2; names.count(name); more++) {
            name = (now ? "> " : "") + entry.title + " (" + std::to_string(more) + ")";
        }
        names.insert(name);
        menu.replayPages.push_back({name, now ? "Playing now. " + entry.detail : entry.detail});
        const auto add = [&](const std::string &title, const std::string &detail, MenuDo what) {
            menu.replays.push_back({title, detail, name, Code(n, what)});
        };
        if (!entry.playable) {
            add("Can't be played", entry.detail, kBack);
            continue;
        }
        add("Play", now ? "Go on watching from where it is." : "Watch this match from its first frame.", kPlay);
        add("Restart", "Watch it again from its first frame.", kRestart);
        if (now) {
            add("Stop", "Stop watching: back to your own game, as it was before the replay.", kStop);
        }
        add("Back", "Back to the saved matches.", kBack);
    }
    if (matchList.empty()) {
        menu.replays.push_back({r.folder.empty() ? "No folder to keep matches in" : "No matches kept yet",
                                FeatureSetting("match_replays") ? "Play a match (not in training): when it's over it is kept here." :
                                                                  "Turn on Keep my matches, then play a match: when it's over it is kept here.",
                                "", kNothing});
    }
}

int Port::MatchMenuAct(int code, std::string &error) {
    MatchReplay &r = matches;
    if (code < 0 || static_cast<size_t>(code / kDoes) >= matchList.size()) {
        return 0;
    }
    const MatchReplay::Entry &entry = matchList[static_cast<size_t>(code / kDoes)];
    const bool now = r.playing && entry.path == r.path;
    switch (static_cast<MenuDo>(code % kDoes)) {
    case kBack: return 2;
    case kStop:
        MatchStop(true);
        return 1;
    case kPlay:
        if (now) {
            if (r.anyTaken()) {
                MatchWatch();
            }
            paused = r.over;
            return 1;
        }
        break;
    case kRestart:
        if (now) {
            if (r.anyTaken()) {
                MatchWatch();
            }
            MatchSeek(0);
            paused = false;
            return 1;
        }
        break;
    default: return 0;
    }
    if (!entry.playable) {
        error = entry.detail;
        return 0;
    }
    return MatchPlay(entry.path, error) ? 1 : 0;
}

} // namespace port
