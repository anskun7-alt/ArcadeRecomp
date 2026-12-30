// SPDX-License-Identifier: GPL-3.0-only
// ArcadeRecomp: the Neo Geo machine behind cps2recomp's online play (ngl_net.h, net/README.md).
#include "ngl_net.h"

#include "net/port/port.h"
#include "net/recomp-common/launcher/src/run_program.h"
#include "net/recomp-common/launcher/src/online.h"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#define RECOMP_WINHTTP 1
#include "net/recomp-common/launcher/src/winhttp_curl.h" // (cps2recomp's: the service asked with WinHTTP, no curl.exe)
#endif

extern "C" {
#include "ngcd.h"
#include "savestate.h"
uint32_t recomp_hash(const uint8_t *p, size_t n);
uint32_t ngl_limits_signature(void);
extern int ngl_cyc_line;
}

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <map>
#include <string>
#include <vector>

#ifndef NGL_VERSION
#define NGL_VERSION "?"
#endif

using cps2recomp::Machine;

namespace {
std::unique_ptr<port::Port> g_port;
std::unique_ptr<port::Netplay> g_net;
std::string g_ended, g_broken;
uint64_t g_confirmed = 0;   // (frames whose controls --net-pads has)
bool g_hosting = false;
// (ngl_net_tape: the frames' controls instead of a machine)
bool g_tape = false;
std::string g_tapeId, g_tapeSame, g_tapeTitle;
uint64_t g_tapeState[2] = {};                                // (the frame, and a sum of every control so far)
uint64_t g_tapeAt = 0;                                       // (the next frame to hand out)
std::map<unsigned, uint32_t> g_sumsOwn, g_sumsTheirs[Machine::kMaxPlayers];   // (theirs: by the machine)
unsigned g_sumsSame = 0;

// ---- the lobby and the host's say (ag_lobby.h; netplay.cpp's arcaderecomp::Admit, AskerLeft and KickAsked) --------
ag::lobby::Lobby<port::Netplay> g_lobby;
bool g_kick = false, g_kicked = false;

// ---- the launcher's connection codes (online_code.h) -------------------------------------------------------------
// The two players passed each other their addresses before the game was started. netplay.cpp knows one way to send
// to both sides' addresses at once (which opens most home routers): what its match code service tells it. So the
// service's answers are made up here, from those addresses (launcher::run_program below, which netplay.cpp calls
// instead of curl). Nothing is asked of anyone on the internet but the two STUN servers netplay.cpp asks itself.
std::vector<std::string> g_peers;                // the other player's addresses, "IP:PORT"
port::Netplay::Settings g_settings;              // (a joining side's next try: the same again)
uint64_t g_tryUntil = 0;
int g_tries = 0;
const char kLocalCode[] = "ARCADE";              // (a code of the service's alphabet: netplay.cpp wants one; nobody sees it)
constexpr uint64_t kTryFor = 5 * 60 * 1000;      // a joining side keeps trying this long (the host may start later)

uint64_t ClockMs() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
std::string PeersAsJson() {
    std::string list;
    for (const std::string &peer : g_peers) {
        list += (list.empty() ? "\"" : ",\"") + peer + "\"";
    }
    return list;
}
} // namespace

namespace launcher {
// This machine's IPv4 addresses on its own networks (not the loopback, not the "no network" 169.254 ones)
std::vector<LocalAddress> local_addresses() {
    std::vector<LocalAddress> list;
#ifdef _WIN32
    ULONG size = 16384;
    std::vector<uint8_t> buffer(size);
    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    auto *adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
    ULONG result = GetAdaptersAddresses(AF_INET, flags, nullptr, adapters, &size);
    if (result == ERROR_BUFFER_OVERFLOW) {
        buffer.resize(size);
        adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
        result = GetAdaptersAddresses(AF_INET, flags, nullptr, adapters, &size);
    }
    if (result != NO_ERROR) {
        return list;
    }
    for (auto *adapter = adapters; adapter; adapter = adapter->Next) {
        if (adapter->OperStatus != IfOperStatusUp) {
            continue;
        }
        for (auto *unicast = adapter->FirstUnicastAddress; unicast; unicast = unicast->Next) {
            const auto *in = reinterpret_cast<const sockaddr_in *>(unicast->Address.lpSockaddr);
            const uint32_t ip = ntohl(in->sin_addr.s_addr);
            if ((ip >> 24) == 127 || (ip >> 16) == 0xA9FE || ip == 0 || list.size() >= 4) {
                continue;
            }
            char text[32];
            snprintf(text, sizeof text, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
            list.push_back({text, ""});
        }
    }
#endif
    return list;
}

int run_program(const std::filesystem::path &, const std::vector<std::string> &args, std::string *out) {
    if (args.empty()) {
        return 1;
    }
    if (g_peers.empty()) {
        // (a real match service, --net-service: asked as a cps2recomp game asks it)
#ifdef _WIN32
        return winhttp_curl(args, out);
#else
        return 1;
#endif
    }
    std::string method = "GET";
    for (size_t i = 0; i + 1 < args.size(); i++) {
        if (args[i] == "-X") method = args[i + 1];
    }
    const std::string &url = args.back();
    const size_t at = url.find("/v1/");
    const std::string path = at == std::string::npos ? "" : url.substr(at);
    int status = 404;
    std::string body = "{}";
    if (path == "/v1/host" && method == "POST") {
        status = 200; // (hosting: "a code")
        body = std::string("{\"code\":\"") + kLocalCode + "\",\"secret\":\"local\"}";
    } else if (path.rfind("/v1/host/", 0) == 0) {
        status = 200; // (hosting, asked every 2 seconds: who joined, and where they send from)
        std::string line = "0";
        for (const std::string &peer : g_peers) line += " " + peer;
        body = "{\"joiners\":[\"" + line + "\"]}";
    } else if (path.rfind("/v1/join/", 0) == 0) {
        status = 200; // (joining: the host's addresses)
        body = "{\"addresses\":[" + PeersAsJson() + "],\"ticket\":0}";
    } else if (path == "/v1/report") {
        status = 200;
    }
    if (out) *out = body + "\n" + std::to_string(status);
    return 0;
}
} // namespace launcher

namespace {

// A hash of memory, eight bytes at a time (every frame's, with --net-hash: run again in a rollback too)
uint64_t Mix(uint64_t h, const void *data, size_t size) {
    const uint8_t *p = static_cast<const uint8_t *>(data);
    for (; size >= 8; p += 8, size -= 8) {
        uint64_t v;
        memcpy(&v, p, 8);
        h = (h ^ v) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    for (; size; p++, size--) {
        h = (h ^ *p) * 0x100000001B3ull;
    }
    return h;
}
uint32_t MachineHash() {
    uint64_t h = 0xCBF29CE484222325ull;
    h = Mix(h, ng->ram + 0x100000, 0x10000);   // (a cartridge's work RAM)
    h = Mix(h, ng->vram, sizeof ng->vram);
    h = Mix(h, ng->pal, sizeof ng->pal);
    h = Mix(h, ng->z80ram, sizeof ng->z80ram);
    h = Mix(h, &ng->frame, sizeof ng->frame);
    return static_cast<uint32_t>(h ^ h >> 32);
}

// The settings a match must have the same on both sides and that are not in the state sent: the soft DIP choices
// (cps2recomp sends its board settings here, the EEPROM's words). The host's are taken by the joining side.
struct SentSettings {
    int32_t dip_count[2];
    int32_t dip_opt[10];
};
static_assert(sizeof(SentSettings) <= sizeof(Machine{}.eeprom.words), "the welcome's settings");
void SettingsOut(Machine &m) {
    SentSettings s{};
    for (int k = 0; k < 2; k++) s.dip_count[k] = ng->dip_count[k];
    for (int k = 0; k < 10; k++) s.dip_opt[k] = ng->dip_opt[k];
    memset(m.eeprom.words, 0, sizeof m.eeprom.words);
    memcpy(m.eeprom.words, &s, sizeof s);
}
void SettingsIn(const Machine &m) {
    SentSettings s;
    memcpy(&s, m.eeprom.words, sizeof s);
    for (int k = 0; k < 2; k++) ng->dip_count[k] = s.dip_count[k];
    for (int k = 0; k < 10; k++) ng->dip_opt[k] = s.dip_opt[k];
}

void Copy(char *to, size_t size, const std::string &text) {
    if (to && size) snprintf(to, size, "%s", text.c_str());
}

FILE *g_replayPads = nullptr, *g_replayHash = nullptr;
uint64_t g_replayFrame = 0;
} // namespace

// ---- what netplay.cpp calls (net/port/port.h) --------------------------------------------------------------------
namespace port {

void Port::Step(const uint16_t *players) {
    if (g_tape) {
        g_tapeState[0]++;
        g_tapeState[1] = (g_tapeState[1] ^ players[0] ^ static_cast<uint64_t>(players[1]) << 16 ^ static_cast<uint64_t>(players[2]) << 32 ^
                          static_cast<uint64_t>(players[3]) << 48) * 0x9E3779B97F4A7C15ull;
        g_tapeState[1] ^= g_tapeState[1] >> 29;
        return;
    }
    memcpy(machine->players, players, sizeof machine->players);
    ngl_net_step(players, machine->drawing);
    // (the frame's sound: a rollback's frames' is taken off again by netplay.cpp, Netplay::Frame)
    int16_t sound[2048 * 2];
    int got;
    while ((got = sound_fetch(sound, 2048)) > 0) {
        machine->audio.insert(machine->audio.end(), sound, sound + got * 2);
    }
}

void Port::KeepState(std::vector<uint8_t> &data) {
    if (g_tape) {
        data.assign(reinterpret_cast<const uint8_t *>(g_tapeState), reinterpret_cast<const uint8_t *>(g_tapeState) + sizeof g_tapeState);
        return;
    }
    static uint8_t *buffer = nullptr;
    static size_t size = 0, room = 0;
    if (!state_mem_save(&buffer, &size, &room)) {
        g_broken = "Out of memory keeping the game's state.";
        data.clear();
        return;
    }
    data.assign(buffer, buffer + size);
}

void Port::PutBackState(const std::vector<uint8_t> &data) {
    if (g_tape) {
        if (data.size() == sizeof g_tapeState) memcpy(g_tapeState, data.data(), sizeof g_tapeState);
        else g_broken = "The other player's game is of another version.";
        return;
    }
    // (the host's state, as the match begins: nothing this machine worked out for its own states holds for it)
    const bool ok = foreign ? state_mem_load_other(data.data(), data.size()) : state_mem_load(data.data(), data.size());
    if (!ok && g_broken.empty()) {
        g_broken = foreign ? "The host's game could not be taken in: both sides need the same version and the same game files."
                           : "A frame's state could not be put back.";
    }
}

uint32_t Port::StateHash() const {
    if (g_tape) return static_cast<uint32_t>(g_tapeState[1] ^ g_tapeState[1] >> 32);
    return MachineHash();
}

void Port::MatchConfirmed(const ConfirmedFrame &f) {
    if (padsFile) {
        fprintf(padsFile, "%llu %04x %04x\n", static_cast<unsigned long long>(g_confirmed), f.pads[0], f.pads[1]);
    }
    g_confirmed++;
}

} // namespace port

// ---- what main.c calls (ngl_net.h) -------------------------------------------------------------------------------
extern "C" {

const char *ngl_net_game_id(void) {
    static std::string id;
    if (g_tape) return g_tapeId.c_str();
    id = std::string("neogeo-") + (ngl_game_name[0] ? ngl_game_name : "game");
    return id.c_str();
}

// What the friend's launcher and the list of public matches show
const char *ngl_net_title(void) { return g_tape && !g_tapeTitle.empty() ? g_tapeTitle.c_str() : ngl_net_game_id(); }

// What both sides must have the same of, as text (netplay.cpp makes the "game signature" from it): the program, the
// sound program, the BIOS, and how the board is set up
const char *ngl_net_signature(void) {
    static std::string text;
    if (g_tape) return g_tapeSame.c_str();
    if (text.empty()) {
        char line[256];
        snprintf(line, sizeof line, "neogeo launcher %s state2 sys%d prom%08x m1-%08x bios%08x mvs%d free%d four%d cycles%d limits%08x", NGL_VERSION, ng->sys,
                 ng->sys == SYS_AES ? cart_id() : 0u, ng->m1 ? recomp_hash(ng->m1, ng->m1_size) : 0u,
                 ng->have_bios ? recomp_hash(ng->bios, sizeof ng->bios) : 0u, ngl_mvs ? 1 : 0, ngl_free_play ? 1 : 0, ngl_ftc1b ? 1 : 0,
                 ngl_cyc_line, ngl_limits_signature());
        text = line;
    }
    return text.c_str();
}

bool ngl_net_begin(const NglNetSettings *s, char *error, size_t error_size) {
    if (!g_tape && ng->sys != SYS_AES) {
        Copy(error, error_size, "Online play is for cartridge games only, for now.");
        return false;
    }
    port::Netplay::Settings settings;
    settings.hosting = s->hosting;
    settings.address = s->address ? s->address : "";
    settings.port = s->port > 0 ? s->port : port::Netplay::kDefaultPort;
    // (--net-delay not given: 1 frame. The netplay code's own usual one is 0, but a Neo Geo frame costs more to run
    // again than a CPS one, and one frame of delay takes one frame off every rollback.)
    settings.delay = s->delay < 0 ? 1 : std::clamp(s->delay, 0, port::Netplay::kMostAhead);
    settings.name = s->name ? s->name : "";
    settings.people = 1;
    // (no match codes, lobby, relay or router forwarding yet: the host's address only. With the service off
    // netplay.cpp sends nothing but the packets to the other player.)
    settings.service = "off";
    settings.relay = -1;
    settings.forward = false;
    settings.fakeLag = s->fake_lag;
    settings.fakeJitter = s->fake_jitter;
    settings.fakeLoss = s->fake_loss;
    // (the launcher's connection codes: the other player's addresses, see LocalService above)
    g_peers.clear();
    g_tries = 0;
    for (const char *at = s->peers; at && *at;) {
        const char *end = strchr(at, ',');
        std::string one(at, end ? static_cast<size_t>(end - at) : strlen(at));
        if (!one.empty() && g_peers.size() < 8) g_peers.push_back(one);
        at = end ? end + 1 : nullptr;
    }
    if (!g_peers.empty()) {
        settings.service = "local"; // (not "off": netplay.cpp then asks its STUN servers and "the service", which is here)
        settings.forward = s->forward;
    } else if (s->service && *s->service && strcmp(s->service, "off") != 0) {
        // (the match service: a short code for the host, the relay it offers beside the direct way, as a CPS game)
        settings.service = s->service;
        settings.listed = s->hosting && s->listed;
        while (!settings.service.empty() && settings.service.back() == '/') settings.service.pop_back();
        settings.relay = 0;
        settings.forward = s->forward;
    }
    if (!g_peers.empty()) {
        if (!s->hosting) {
            settings.address = kLocalCode;
            if (s->local_port > 0) {
                const std::string port = std::to_string(s->local_port);
#ifdef _WIN32
                _putenv_s("ARCADERECOMP_NET_LOCAL_PORT", port.c_str());
#else
                setenv("ARCADERECOMP_NET_LOCAL_PORT", port.c_str(), 1);
#endif
            }
        }
    }
    // (more than two: only a tape, the Neo Geo games are for two. The guests take the number from the host's welcome)
    const int most = g_tape && g_peers.empty() ? std::clamp(s->most, 2, static_cast<int>(Machine::kMaxPlayers)) : 2;
    cps2recomp::PlayersValue() = s->hosting ? std::clamp(s->players, 2, most) - 2 : 0;
    settings.lobby = s->hosting && s->lobby;
    settings.most = most;
    settings.newer = true;
    g_settings = settings;
    g_tryUntil = ClockMs() + kTryFor;

    g_port = std::make_unique<port::Port>();
    g_port->roms.set = g_tape ? g_tapeId.c_str() : ngl_game_name[0] ? ngl_game_name : "game";
    if (!g_tape) SettingsOut(*g_port->machine);
    if (s->hash_log && !(g_port->hashFile = fopen(s->hash_log, "w"))) {
        Copy(error, error_size, std::string("Could not write ") + s->hash_log);
        g_port.reset();
        return false;
    }
    if (s->pads_log) g_port->padsFile = fopen(s->pads_log, "w");
    g_ended.clear();
    g_broken.clear();
    g_confirmed = 0;
    g_hosting = s->hosting;
    g_kick = g_kicked = false;
    // (not with the launcher's direct codes: the two players passed each other those themselves)
    using ag::lobby::Door;
    g_lobby.door = Door();
    g_lobby.door.rule = !s->ask || !g_peers.empty() ? Door::OPEN : s->door == 2 ? Door::KNOWN : s->door == 3 ? Door::ONLY : Door::ASK;
    g_lobby.door.friends = s->known ? s->known : "";
    // (tests, nobody at the keyboard: NGL_NET_TEST_ANSWERS=n,y answers the players who ask, in turn, each after they have
    // waited NGL_NET_TEST_ANSWER_MS, and the match is started once it can be; AG_LOBBY_TEST: ag_lobby.h, Script)
    if (const char *t = getenv("NGL_NET_TEST_ANSWERS")) g_lobby.door.answers = t;
    if (const char *t = getenv("NGL_NET_TEST_ANSWER_MS")) g_lobby.door.answer_ms = static_cast<uint64_t>(atol(t));
    g_lobby.set_places = [](int n) { cps2recomp::PlayersValue() = n - 2; };
    g_lobby.begin(s->hosting, settings.lobby, most);
    for (auto &sums : g_sumsTheirs) sums.clear();
    g_sumsOwn.clear();
    g_net = std::make_unique<port::Netplay>(settings);
    std::string why;
    if (!g_net->Begin(*g_port, why)) {
        Copy(error, error_size, why);
        ngl_net_end();
        return false;
    }
    return true;
}

const char *ngl_net_code(void) {
    static std::string code;
    code = g_net && g_hosting && g_peers.empty() ? g_net->code : std::string();
    return code.c_str();
}

int ngl_net_waiting(char *text, size_t text_size) {
    if (!g_net) return -1;
    std::string why;
    g_lobby.step(*g_net);
    if (g_lobby.closed) {
        Copy(text, text_size, "The lobby was closed.");
        return -1;
    }
    g_port->foreign = true; // (a state put back while waiting is the host's)
    int state = g_net->Waiting(*g_port, why);
    g_port->foreign = false;
    if (state >= 0 && !g_broken.empty()) {
        state = -1;
        why = g_broken;
    }
    if (state < 0 && !g_hosting && !g_peers.empty() && why.find("did not answer") != std::string::npos && ClockMs() < g_tryUntil) {
        // (connection codes: the host may not have started yet, or its router not been opened yet. The same again,
        // from the same port, for a few minutes)
        g_tries++;
        fprintf(stderr, "online: no answer from the other player yet: trying again (%d)\n", g_tries + 1);
        g_net = std::make_unique<port::Netplay>(g_settings);
        if (g_net->Begin(*g_port, why)) {
            state = 0;
        }
    }
    if (state < 0) {
        Copy(text, text_size, why);
        return -1;
    }
    if (state == 0) {
        if (g_peers.empty()) {
            Copy(text, text_size, g_net->waiting);
        } else if (g_hosting) {
            Copy(text, text_size, "WAITING FOR YOUR FRIEND TO PRESS START MATCH");
        } else {
            Copy(text, text_size, g_tries ? "STILL LOOKING FOR YOUR FRIEND. HAVE THEY PRESSED START MATCH?" : "CONNECTING TO YOUR FRIEND");
        }
        return 0;
    }
    if (!g_hosting && !g_tape) SettingsIn(*g_port->machine);
    for (int machine = 0; machine < g_net->Machines(); machine++) {   // (played with from now on)
        if (machine != g_net->Local()) g_lobby.door.remember(g_net->MachineName(machine));
    }
    g_port->frame = 0;
    g_port->machine->audio.clear();
    g_net->BeginSet();
    fprintf(stderr, "online: %s: this side is player %d\n", ngl_net_game_id(), ngl_net_player() + 1);
    Copy(text, text_size, "The match is on");
    return 1;
}

static const char *machines_apart() {
    return g_net->Machines() > 2 ? "The games came apart. Start the match again." : "The two games came apart. Start the match again.";
}
bool ngl_net_ready(void) {
    if (!g_net) return false;
    if (static const char *at = getenv("NGL_NET_TEST_KICK_AT"); at && g_hosting && g_port->frame == static_cast<uint64_t>(atol(at))) {
        ngl_net_kick();   // (test: the host removes the other player at this frame)
    }
    const bool ready = g_net->Ready(g_port->frame);
    for (const auto &[machine, line] : g_net->TakeHeard()) {
        fprintf(stderr, "online: %s says: %s\n", g_net->MachineName(machine).c_str(), line.c_str());
    }
    for (const auto &[machine, line] : g_net->TakeEvents()) {
        unsigned at = 0, sum = 0;
        if (g_tape && machine >= 0 && machine < Machine::kMaxPlayers && machine != g_net->Local() && sscanf(line.c_str(), "sum=%u:%x", &at, &sum) == 2)
            g_sumsTheirs[machine][at] = sum;
    }
    for (auto &theirs : g_sumsTheirs) {   // (one that only one side has is left out)
        while (!theirs.empty() && !g_sumsOwn.empty()) {
            const auto b = theirs.begin(), a = g_sumsOwn.find(b->first);
            if (a == g_sumsOwn.end()) {
                if (b->first > g_sumsOwn.rbegin()->first) break;   // (not there yet)
            } else if (a->second == b->second) {
                g_sumsSame++;
            } else if (g_net->ended.empty()) {
                fprintf(stderr, "online: the games are not the same at frame %u (%08x, theirs %08x)\n", a->first, a->second, b->second);
                g_net->ended = machines_apart();
                g_net->failed = true;
            }
            theirs.erase(b);
        }
    }
    while (g_sumsOwn.size() > 64) g_sumsOwn.erase(g_sumsOwn.begin());
    if (!g_broken.empty() && g_net->ended.empty()) {
        g_net->ended = g_broken;
        g_net->failed = true;
    }
    return ready && g_net->ended.empty();
}

void ngl_net_frame(unsigned controls) {
    if (!g_net) return;
    uint16_t own[port::Netplay::kMostSeats] = {static_cast<uint16_t>(controls), 0};
    g_net->Frame(*g_port, own);
    g_port->frame++;
}

int ngl_net_take_sound(int16_t *out, int max_frames) {
    if (!g_port) return 0;
    std::vector<int16_t> &audio = g_port->machine->audio;
    const int frames = std::min<int>(max_frames, static_cast<int>(audio.size() / 2));
    if (frames > 0) {
        memcpy(out, audio.data(), static_cast<size_t>(frames) * 2 * sizeof(int16_t));
        audio.erase(audio.begin(), audio.begin() + frames * 2);
    }
    return frames;
}

const char *ngl_net_ended(void) {
    if (!g_net || g_net->ended.empty()) return nullptr;
    g_ended = !g_kicked ? g_net->ended : g_net->Machines() > 2 ? "You ended the match for everyone." : "You removed the other player. The match is over.";
    return g_ended.c_str();
}

bool ngl_net_failed(void) {
    return g_net && g_net->failed;
}

bool ngl_net_active(void) {
    return g_net != nullptr;
}

int ngl_net_player(void) {
    return g_net ? g_net->Player(g_net->Local(), 0) : 0;
}

uint64_t ngl_net_frames(void) {
    return g_port ? g_port->frame : 0;
}

void ngl_net_status(char *text, size_t text_size) {
    if (!g_net || !text || !text_size) return;
    int count = 0, most = 0;
    g_net->Rollbacks(count, most);
    snprintf(text, text_size, "PLAYER %d  PING %d MS  DELAY %d  ROLLBACKS %d A SECOND, UP TO %d FRAMES", ngl_net_player() + 1, g_net->Ping(),
             g_net->Delay(), count, most);
}

void ngl_net_tape(const char *id, const char *same, const char *title) {
    g_tape = true;
    g_tapeId = id;
    g_tapeSame = same;
    g_tapeTitle.clear();
    for (const char *c = title; *c; c++) if (static_cast<unsigned char>(*c) >= ' ' && *c != '"' && *c != '\\') g_tapeTitle += *c;   // (it goes into a JSON text as it is)
    while (g_tapeTitle.size() > 60) {   // (the service keeps 64)
        while ((static_cast<unsigned char>(g_tapeTitle.back()) & 0xc0) == 0x80) g_tapeTitle.pop_back();
        g_tapeTitle.pop_back();
    }
}
bool ngl_net_tape_next(uint16_t players[4]) {
    uint16_t all[Machine::kMaxPlayers] = {};
    if (!g_net || !g_net->Arrived(g_tapeAt, all)) return false;
    memcpy(players, all, sizeof all);
    g_tapeAt++;
    return true;
}
void ngl_net_say_sum(unsigned frame, uint32_t sum) {
    if (!g_net) return;
    char line[48];
    snprintf(line, sizeof line, "sum=%u:%x", frame, sum);
    g_sumsOwn[frame] = sum;
    g_net->Command(line);
}
unsigned ngl_net_sums(void) { return g_sumsSame; }
int ngl_net_players(void) { return g_net ? g_net->Players() : 0; }
const char *ngl_net_name(int player) {
    static std::string name;
    name = g_net ? ag::lobby::shown_name(g_net->Name(player)) : std::string();
    return name.c_str();
}
int ngl_net_ping(void) { return g_net ? std::max(0, g_net->Ping()) : 0; }
void ngl_net_own_send(int to, const void *data, size_t size) {   // (one player at each machine: the numbers are the same)
    if (g_net) g_net->SendOwn(static_cast<const uint8_t *>(data), size, g_hosting ? to : 0);
}
size_t ngl_net_own_take(int *from, void *data, size_t most) {
    if (!g_net || g_net->own.empty()) return 0;
    const auto &packet = g_net->own.front();
    const size_t n = std::min(most, packet.data.size());
    if (from) *from = packet.machine;
    memcpy(data, packet.data.data(), n);
    g_net->own.pop_front();
    return n;
}

void ngl_net_kick(void) {
    if (g_net && g_hosting && g_net->ended.empty()) {
        g_kick = g_kicked = true;
        fprintf(stderr, "online: the host removed the other player%s\n", g_net->Machines() > 2 ? "s" : "");
    }
}

bool ngl_net_hosting(void) {
    return g_net && g_hosting;
}

void ngl_net_end(void) {
    if (g_net) {
        g_net->Leave();
        g_net->Report(true);
    }
    g_net.reset();
    if (g_port) {
        if (g_port->hashFile) fclose(g_port->hashFile);
        if (g_port->padsFile) fclose(g_port->padsFile);
    }
    g_port.reset();
}

// ---- --net-replay: a match's confirmed controls played straight through, offline -----------------------------
bool ngl_net_replay_open(const char *pads, const char *hash_log) {
    g_replayPads = fopen(pads, "r");
    g_replayHash = hash_log ? fopen(hash_log, "w") : nullptr;
    g_replayFrame = 0;
    return g_replayPads != nullptr;
}

bool ngl_net_replay_frame(void) {
    unsigned long long at = 0;
    unsigned p1 = 0, p2 = 0;
    if (!g_replayPads || fscanf(g_replayPads, "%llu %x %x", &at, &p1, &p2) != 3) return false;
    const uint16_t players[Machine::kMaxPlayers] = {static_cast<uint16_t>(p1), static_cast<uint16_t>(p2), 0, 0};
    ngl_net_step(players, true);
    int16_t sound[2048 * 2];
    while (sound_fetch(sound, 2048) > 0) {
    }
    g_replayFrame++;
    if (g_replayHash) fprintf(g_replayHash, "%llu %08x\n", static_cast<unsigned long long>(g_replayFrame), MachineHash());
    return true;
}

void ngl_net_replay_close(void) {
    if (g_replayPads) fclose(g_replayPads);
    if (g_replayHash) fclose(g_replayHash);
    g_replayPads = g_replayHash = nullptr;
}

} // extern "C"

ag::lobby::View ngl_net_lobby() {
    return g_net ? g_lobby.view(*g_net, g_peers.empty() ? g_net->code : std::string()) : ag::lobby::View();
}
void ngl_net_lobby_do(const ag::lobby::Choice &c) {
    if (g_net && g_hosting) g_lobby.act(*g_net, c);
}

// What netplay.cpp asks of the program it is built into (its ArcadeRecomp change): the host's say
namespace arcaderecomp {
int Admit(const std::string &name, const std::string &from, uint64_t who, bool room) { return g_lobby.door.admit(name, from, who, room); }
void AskerLeft(const std::string &from) { g_lobby.door.left(from); }
bool KickAsked() {
    const bool asked = g_kick;
    g_kick = false;
    return asked;
}
}
