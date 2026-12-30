// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// Online play: the socket, the handshake, and rollback over the network (netplay.h)
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "netplay.h"

#include "game_info.h"
#include "../fight/battle.h"
#include "../fight/session.h"
#include "../recomp-common/i18n.h"
#include "../recomp-common/launcher/src/online.h"
#include "../recomp-common/launcher/src/run_program.h"
#include "../runtime/game.h"
#include "port.h"

#include <SDL3/SDL.h>

#include <zlib.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <random>
#include <thread>

using namespace cps2recomp;

// ArcadeRecomp's changes to this file are each marked with that name (neogeo-launcher/src/net/README.md lists them), the
// rest is cps2recomp's. The host has a say in who plays: these are answered by the program this file is built into (the
// launcher: ngl_net.cpp; a CPS game: port/host_say.cpp).
namespace arcaderecomp {
// Hosting, a player who is not in the match yet (the name their hello gave, and where it came from, as a key; `who`: a
// number of their machine, the same from each of its addresses, 0: not known; `room`: there is a place for them).
// 0: not yet, the host has not answered or there is no place; 1: let in; -1: turned away by the host; -2: turned away
// because the match is only for people the host knows; -3: removed by the host a moment ago.
int Admit(const std::string &name, const std::string &from, uint64_t who, bool room);
// ... who has given up before they were in it
void AskerLeft(const std::string &from);
// Hosting, the match on: whether the host asked for the other players to be removed (asked once: true once)
bool KickAsked();
}

namespace port {

namespace {
    // The pages of the modes that can be played online (fight/court.cpp's, fight/battle.cpp's)
    constexpr const char *kBallBattle = "Ball battle", *kTagTeamBattle = "Tag team battle";
    bool HasFeature(const char *name) {
        for (const Feature &feature : TheGame().features) {
            if (std::string(feature.name) == name) {
                return true;
            }
        }
        return false;
    }

    uint64_t NowMs() {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    }

    // The packets: "C2NP", what kind, then the kind's fields, little-endian
    constexpr uint8_t kMagic[4] = {'C', '2', 'N', 'P'};
    constexpr uint16_t kProtocol = Netplay::kProtocol;
    enum Kind : uint8_t {
        kHello = 1,   // joining -> host: the protocol, the game and its build, the people at the machine
        kWelcome = 2, // host -> joining: the delay, the board settings, the features that change play
        kRefuse = 3,  // either: why not (and the match is over)
        kControls = 4, // either: controls, and the rest of what each frame says (Netplay::SendInputs)
        kBye = 5,     // either: this machine has left
        kPunch = 6,   // host -> joining, before the hello: nothing, but it opens the host's router to them
        kPiece = 7,   // host -> joining: a piece of the game's state as the match begins (Netplay::state)
        kPieceAck = 8, // joining -> host: how many pieces have come, all before that one
        kChat = 9,    // either: a line of the chat, by its number, and the machine that said it
        kChatAck = 10, // either: how many lines of the chat have come, all before that one
        kWaiting = 11, // host -> joining, the state had: how many more players the match waits for
        kStart = 12,  // host -> joining: the match begins: the machines, each one's players and name, and which this is
        kSetDone = 14,
        kWatchHello = 15,
        kWatchControls = 16,
        kWatchAck = 17,
        kOver = 13,   // host -> joining: the match is over, another machine having gone (the host waits for all again)
        kRelay = 18,  // either: the packets between the two go through this side's relay (for the RELAY tag; a copy
                      // without it ignores it, as any kind it doesn't know)
        kOwn = 65,    // either (ArcadeRecomp): Netplay::SendOwn
        kAsked = 66,  // host -> joining, not in the lobby yet (ArcadeRecomp): 1 the host is being asked, 2 the lobby is full
        kAgain = 67,  // host -> joining (ArcadeRecomp): the match is for another number of players now: come in again
    };

    // A name or a line of the chat as the screen's font has it (ASCII's letters, digits and marks), at most `most` of
    // them, spaces at its ends taken off
    std::string Printable(const std::string &text, size_t most) {
        std::string out;
        for (const char c : text) {
            if (out.size() < most && c >= 32 && c < 127) {
                out += c;
            }
        }
        const size_t start = out.find_first_not_of(' ');
        return start == std::string::npos ? std::string() : out.substr(start, out.find_last_not_of(' ') - start + 1);
    }

    struct Writer {
        std::vector<uint8_t> out;
        explicit Writer(Kind kind) {
            out.assign(kMagic, kMagic + 4);
            out.push_back(kind);
        }
        void U8(uint8_t v) { out.push_back(v); }
        void U16(uint16_t v) { U8(static_cast<uint8_t>(v)); U8(static_cast<uint8_t>(v >> 8)); }
        void U32(uint32_t v) { U16(static_cast<uint16_t>(v)); U16(static_cast<uint16_t>(v >> 16)); }
        void Text(const std::string &s) {
            U16(static_cast<uint16_t>(s.size()));
            out.insert(out.end(), s.begin(), s.end());
        }
        void Bytes(const void *p, size_t n) {
            U16(static_cast<uint16_t>(n));
            out.insert(out.end(), static_cast<const uint8_t *>(p), static_cast<const uint8_t *>(p) + n);
        }
    };
    struct Reader {
        const uint8_t *at, *end;
        bool ok = true;
        Reader(const uint8_t *data, size_t size, size_t from = 5) : at(data + from), end(data + size) {} // (after the magic and kind)
        bool Has(size_t n) {
            ok = ok && static_cast<size_t>(end - at) >= n;
            return ok;
        }
        uint8_t U8() { return Has(1) ? *at++ : 0; }
        uint16_t U16() { const uint16_t lo = U8(); return static_cast<uint16_t>(lo | U8() << 8); }
        uint32_t U32() { const uint32_t lo = U16(); return lo | static_cast<uint32_t>(U16()) << 16; }
        std::string Text() {
            const size_t n = U16();
            if (!Has(n)) {
                return "";
            }
            std::string s(reinterpret_cast<const char *>(at), n);
            at += n;
            return s;
        }
    };

    // Which features the joining side takes from the host: those that change how the game plays, and the stage (the
    // menu's Stage page). Each player's
    // own: how the picture is shown and the sound. Off for both: the cheats (a fair match), and the rest (the
    // alternative modes, training, the viewers: kept apart from the save state, or not worked out for two machines
    // yet). Run-ahead is each player's own: its frames are put back, so only the picture this machine shows changes
    // (Port::RunAhead); so is One frame less (each game's src/early_picture.cpp), which changes only the values the game
    // keeps for the video's registers, left out of the state compared (Game::pictureOnlyRam). Any other of a game's own on
    // the Input latency page is the host's. A mode marked for matches (kFeatureMatch: tag team) is the host's.
    enum class Share { Host, Own, Off, Keep };
    Share Shared(const Feature &feature) {
        const std::string category = feature.category, name = feature.name;
        if (feature.flags & kFeatureNotOnline) {
            return Share::Off; // (never in a match: runtime/game.h)
        }
        if (name == "keyboard_only" || name == "run_ahead" || name == "early_frame" || name == "one_frame_less" || name == "rewind" || name == "practice_point") return Share::Own; // (this machine's input devices; its picture)
        if (name == "custom_colours") {
            return Share::Off; // (custom colours: each player's own library, which the other side has not)
        }
        if (feature.flags & kFeatureMatch) {
            return Share::Host;
        }
        if (name == "online_first_to" || name.rfind("widescreen", 0) == 0 || category == "Game" || category == kInputLatencyPage || category == "Board") {
            return Share::Host;
        }
        if (name == "other_stages" || name == "dstlk_stages" || name == "opponent_stages") {
            return Share::Own; // (on the Stage page, but only what is drawn behind the fight: each player's own choice)
        }
        if (category == "Stage") {
            // (the stage is the game's own choice made for it, the same on both machines or they part: the host's.
            // Another game's stage is drawn by each side that has its ROM set; the fight is the same without)
            return Share::Host;
        }
        // (the modes played online, Port::OnlineEvent: their pages as the host has them, each player's own fighters
        // then sent by them; how the court is looked at, each player's own)
        if (category == std::string(kBallBattle) || category == std::string(kTagTeamBattle)) {
            return name == "court_camera" ? Share::Own : Share::Host;
        }
        if (session::Described() && (category == "Training mode" || category == "Dummy")) {
            // (the training session played online, Port::OnlineEvent: the host drives it, every option of its page the
            // host's for both, what is drawn over the picture too (hit boxes, frame data, readouts), and changed by the
            // host's "set" events while it runs; the dummy is not there, player 2 being a person; the session itself
            // starts by the host's event, not by being shared)
            if (category == "Dummy" || (feature.flags & kFeatureSession)) return Share::Off;
            return Share::Host;
        }
        if (name.size() > 9 && name.compare(name.size() - 9, 9, "_hitboxes") == 0) {
            return Share::Own; // (a shooting game's hit boxes, on its Cheats page: drawn over the picture only)
        }
        if (category == "Cheats") {
            return Share::Off; // (a fair match: no damage for the host's player, say, is not)
        }
        if (category == "Display" || category == kBesidePage || category == "Arcade monitor" || category == "Sound" || category == "Online" || category == "Replays" ||
            category == "Replay viewer") {
            return Share::Own; // (how each player sees and hears it, and what their screen says of the match)
        }
        if (feature.flags & kFeatureOwn) {
            return Share::Keep; // (a record or a choice kept for a mode: left as it is, and the mode is off)
        }
        return Share::Off;
    }

    // What both sides must have the same of: the game as this build is made (the set its code was translated from)
    // and the sound program. The program itself may be another region's set's (game.cfg's other_set), which differs
    // only in its online_words: the host's are sent in the welcome, so the match is played as the host's region
    uint32_t BuildHash(const Port &port) {
        uLong h = crc32(0, nullptr, 0);
        h = crc32(h, reinterpret_cast<const Bytef *>(GAME_PROGRAM), static_cast<uInt>(strlen(GAME_PROGRAM)));
        h = crc32(h, port.roms.soundProgram.data(), static_cast<uInt>(port.roms.soundProgram.size()));
        if (port.roms.patched) { // (a patched set plays only with the same one: its program is not the game's own)
            const uint32_t own = port.roms.patchedCrc; // (as it was read: custom colours are written over it)
            h = crc32(h, reinterpret_cast<const Bytef *>(&own), sizeof(own));
        }
        return static_cast<uint32_t>(h);
    }
#ifndef GAME_ONLINE_WORDS
#define GAME_ONLINE_WORDS ""
#endif
    // The program's words two sets of the game have differently (game.cfg's online_words: the region, the checksum
    // and the like), in both views (the rest of a set's program differs only where the game never reads it: the
    // cipher's other view)
    std::vector<uint32_t> OnlineWords() {
        std::vector<uint32_t> words;
        for (const char *at = GAME_ONLINE_WORDS; *at;) {
            char *end;
            const unsigned long word = strtoul(at, &end, 16);
            if (end == at) {
                at++; // (" || " between the lines of them)
                continue;
            }
            at = end;
            unsigned long last = word; // (a range, "0BBECE-0C09DE": its last word too)
            if (*at == '-') {
                last = strtoul(at + 1, &end, 16);
                at = end;
            }
            for (unsigned long one = word; one <= last; one += 2) {
                words.push_back(static_cast<uint32_t>(one));
            }
        }
        return words;
    }
    std::string SetName(const Port &port) {
        return port.roms.name.empty() ? port.roms.set : port.roms.set + " (" + port.roms.name + ")";
    }
    // A machine's players as said: "player 1", or "players 1 and 3"
    std::string MachinePlayers(const Netplay &net, int machine) {
        return net.People(machine) > 1 ? "players " + std::to_string(net.Player(machine, 0) + 1) + " and " + std::to_string(net.Player(machine, 1) + 1)
                                       : "player " + std::to_string(net.Player(machine, 0) + 1);
    }
    // A match's code as the service keeps it ("K7QM2X"), from what was typed ("k7q-m2x"), or "" if it is not one
    // (an address has a dot or a colon)
    std::string CodeOf(const std::string &text) {
        static const std::string kAlphabet = "23456789ABCDEFGHJKMNPQRSTUVWXYZ"; // (online/src/index.js)
        if (text.find_first_of(".:") != std::string::npos) {
            return "";
        }
        std::string code;
        for (const char c : text) {
            if (c == '-' || c == ' ') {
                continue;
            }
            const char upper = static_cast<char>(toupper(static_cast<unsigned char>(c)));
            if (kAlphabet.find(upper) == std::string::npos) {
                return "";
            }
            code += upper;
        }
        return code.size() == 6 ? code : "";
    }
    // ... as said to the player: "K7Q-M2X"
    std::string Spaced(const std::string &code) {
        return code.size() == 6 ? code.substr(0, 3) + "-" + code.substr(3) : code;
    }

    // The service is asked with the system's curl (as the launcher's updates are fetched: macOS, Windows 10 and
    // later, and Linux have it; Android, through the game's activity), on another thread; the answer's last line is
    // its HTTP status
    std::string CurlProgram() {
#ifdef _WIN32
        char system[MAX_PATH];
        const UINT n = GetSystemDirectoryA(system, MAX_PATH);
        return n > 0 && n < MAX_PATH ? std::string(system) + "\\curl.exe" : "curl.exe";
#else
        std::error_code error;
        return std::filesystem::exists("/usr/bin/curl", error) ? "/usr/bin/curl" : "curl";
#endif
    }

    // A text field of a JSON answer ("" if none), a list of texts, and whether a field is true (the service's
    // answers are small and of known shapes: online/src/index.js)
    std::string JsonText(const std::string &json, const std::string &key) {
        const size_t at = json.find("\"" + key + "\":\"");
        if (at == std::string::npos) {
            return "";
        }
        std::string out;
        for (size_t i = at + key.size() + 4; i < json.size() && json[i] != '"'; i++) {
            if (json[i] == '\\' && i + 1 < json.size()) {
                i++;
            }
            out += json[i];
        }
        return out;
    }
    std::vector<std::string> JsonList(const std::string &json, const std::string &key) {
        std::vector<std::string> out;
        const size_t at = json.find("\"" + key + "\":[");
        if (at == std::string::npos) {
            return out;
        }
        // (each text to its closing quote, so that the brackets of an IPv6 address in one don't end the list)
        for (size_t i = at + key.size() + 4; i < json.size() && json[i] != ']'; i++) {
            if (json[i] != '"') {
                continue;
            }
            std::string text;
            for (i++; i < json.size() && json[i] != '"'; i++) {
                if (json[i] == '\\' && i + 1 < json.size()) {
                    i++;
                }
                text += json[i];
            }
            out.push_back(text);
        }
        return out;
    }
    bool JsonTrue(const std::string &json, const std::string &key) {
        return json.find("\"" + key + "\":true") != std::string::npos;
    }
    uint32_t JsonNumber(const std::string &json, const std::string &key) {
        const size_t at = json.find("\"" + key + "\":");
        return at == std::string::npos ? 0 : static_cast<uint32_t>(strtoul(json.c_str() + at + key.size() + 3, nullptr, 10));
    }

    // The STUN binding request (RFC 5389): what address and port a server sees this socket's packets come from
    constexpr uint32_t kStunCookie = 0x2112A442;
} // namespace

// The socket

#ifdef _WIN32
using SocketHandle = SOCKET;
#else
using SocketHandle = int;
#define closesocket close
#endif

UdpSocket::~UdpSocket() {
    if (handle != -1) {
        closesocket(static_cast<SocketHandle>(handle));
    }
}

bool UdpSocket::Open(int port, std::string &error) {
#ifdef _WIN32
    static bool started = false;
    if (!started) {
        WSADATA data;
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
            error = "cannot start Windows sockets";
            return false;
        }
        started = true;
    }
#endif
    // (IPv6 with IPv4 too, where the system has it; or IPv4)
    SocketHandle s = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    six = true;
    if (s != static_cast<SocketHandle>(-1)) {
        int off = 0;
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char *>(&off), sizeof(off));
        sockaddr_in6 any{};
        any.sin6_family = AF_INET6;
        any.sin6_port = htons(static_cast<uint16_t>(port));
        any.sin6_addr = in6addr_any;
        if (bind(s, reinterpret_cast<sockaddr *>(&any), sizeof(any)) != 0) {
#ifdef _WIN32
            const bool taken = WSAGetLastError() == WSAEADDRINUSE;
#else
            const bool taken = errno == EADDRINUSE;
#endif
            closesocket(s);
            s = static_cast<SocketHandle>(-1);
            // (the port is another copy's, hosting already: not IPv4 alone beside it, where the system lets a second
            // bind succeed, and the two copies would share what arrives, so nobody could join this one)
            if (taken && port != 0) {
                error = "UDP port " + std::to_string(port) + " is in use: another game on this computer is hosting a match. "
                        "Close it first: a computer hosts one match at a time";
                return false;
            }
        }
    }
    if (s == static_cast<SocketHandle>(-1)) {
        six = false;
        s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in any{};
        any.sin_family = AF_INET;
        any.sin_port = htons(static_cast<uint16_t>(port));
        any.sin_addr.s_addr = htonl(INADDR_ANY);
        if (s == static_cast<SocketHandle>(-1) || bind(s, reinterpret_cast<sockaddr *>(&any), sizeof(any)) != 0) {
            error = "cannot use UDP port " + std::to_string(port) + " (is another copy of the game using it?)";
            if (s != static_cast<SocketHandle>(-1)) {
                closesocket(s);
            }
            return false;
        }
    }
#ifdef _WIN32
    u_long nonBlocking = 1;
    ioctlsocket(s, FIONBIO, &nonBlocking);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
    handle = static_cast<intptr_t>(s);
    return true;
}

bool UdpSocket::Resolve(const std::string &host, int port, NetAddress &address, std::string &error, bool fourOnly) {
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = fourOnly ? AF_INET : AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &found) != 0 || !found) {
        error = "cannot find " + host;
        return false;
    }
    // (an IPv4 address as IPv6 sees it, for the socket that is both)
    const addrinfo *use = found;
    if (use->ai_family == AF_INET) {
        sockaddr_in6 mapped{};
        mapped.sin6_family = AF_INET6;
#ifdef SIN6_LEN
        mapped.sin6_len = sizeof(mapped); // (as received addresses have it, so the two compare equal)
#endif
        mapped.sin6_port = reinterpret_cast<const sockaddr_in *>(use->ai_addr)->sin_port;
        mapped.sin6_addr.s6_addr[10] = 0xFF;
        mapped.sin6_addr.s6_addr[11] = 0xFF;
        memcpy(&mapped.sin6_addr.s6_addr[12], &reinterpret_cast<const sockaddr_in *>(use->ai_addr)->sin_addr, 4);
        memcpy(address.storage.data(), &mapped, sizeof(mapped));
        address.length = sizeof(mapped);
        memcpy(address.four.data(), use->ai_addr, sizeof(sockaddr_in));
        address.hasFour = true;
    } else {
        memcpy(address.storage.data(), use->ai_addr, use->ai_addrlen);
        address.length = static_cast<int>(use->ai_addrlen);
    }
    freeaddrinfo(found);
    return true;
}

void UdpSocket::Split(const std::string &text, std::string &host, int &port) {
    host = text;
    const size_t colon = host.rfind(':');
    if (colon != std::string::npos && host.find(':') == colon) { // (ADDRESS:PORT; an IPv6 address alone has several)
        port = atoi(host.c_str() + colon + 1);
        host = host.substr(0, colon);
    } else if (host.size() > 2 && host[0] == '[') { // ([IPv6]:PORT)
        const size_t close = host.find(']');
        if (close != std::string::npos && close + 1 < host.size() && host[close + 1] == ':') {
            port = atoi(host.c_str() + close + 2);
        }
        host = host.substr(1, close == std::string::npos ? std::string::npos : close - 1);
    }
}

int UdpSocket::LocalPort() const {
    sockaddr_storage address{};
    socklen_t length = sizeof(address);
    if (getsockname(static_cast<SocketHandle>(handle), reinterpret_cast<sockaddr *>(&address), &length) != 0) {
        return 0;
    }
    return ntohs(address.ss_family == AF_INET6 ? reinterpret_cast<sockaddr_in6 *>(&address)->sin6_port
                                               : reinterpret_cast<sockaddr_in *>(&address)->sin_port);
}

void UdpSocket::Send(const NetAddress &to, const uint8_t *data, size_t size) {
    const bool asFour = !six && to.hasFour;
    const int sent = static_cast<int>(sendto(static_cast<SocketHandle>(handle), reinterpret_cast<const char *>(data), static_cast<int>(size), 0,
                                             reinterpret_cast<const sockaddr *>(asFour ? to.four.data() : to.storage.data()),
                                             static_cast<socklen_t>(asFour ? sizeof(sockaddr_in) : to.length)));
    if (sent < 0 && !sendRefusedSaid) {
        // (once: the system refusing to send is what a firewall or a broken network looks like from here)
        sendRefusedSaid = true;
#ifdef _WIN32
        const int why = WSAGetLastError();
        fprintf(stderr, "online: %s socket could not send (Windows sockets error %d)\n", name, why);
#else
        const int why = errno;
        fprintf(stderr, "online: %s socket could not send (%s)\n", name, strerror(why));
#endif
    }
}

int UdpSocket::Receive(uint8_t *data, size_t size, NetAddress &from) {
    sockaddr_storage address{};
    socklen_t length = sizeof(address);
    const int got = static_cast<int>(recvfrom(static_cast<SocketHandle>(handle), reinterpret_cast<char *>(data), static_cast<int>(size), 0,
                                              reinterpret_cast<sockaddr *>(&address), &length));
    if (got < 0) {
        return -1;
    }
    from = NetAddress{};
    memcpy(from.storage.data(), &address, std::min<size_t>(length, sizeof(from.storage)));
    from.length = static_cast<int>(length);
    return got;
}

// The relay (RelaySocket, port/turn.h)

namespace {
    // (an address as IPv4, its IP in host order and its port: false for IPv6)
    bool AsFour(const NetAddress &address, uint32_t &ip, int &port) {
        sockaddr_storage stored{};
        memcpy(&stored, address.storage.data(), std::min<size_t>(sizeof(stored), address.storage.size()));
        if (stored.ss_family == AF_INET) {
            const auto *four = reinterpret_cast<const sockaddr_in *>(&stored);
            ip = ntohl(four->sin_addr.s_addr);
            port = ntohs(four->sin_port);
            return true;
        }
        if (stored.ss_family == AF_INET6) {
            const auto *six = reinterpret_cast<const sockaddr_in6 *>(&stored);
            const uint8_t *b = six->sin6_addr.s6_addr;
            static const uint8_t kMapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
            if (memcmp(b, kMapped, 12) != 0) return false;
            ip = static_cast<uint32_t>(b[12]) << 24 | b[13] << 16 | b[14] << 8 | b[15];
            port = ntohs(six->sin6_port);
            return true;
        }
        return false;
    }
    std::string FourText(uint32_t ip, int port) {
        return std::to_string(ip >> 24) + "." + std::to_string((ip >> 16) & 0xFF) + "." + std::to_string((ip >> 8) & 0xFF) + "." +
               std::to_string(ip & 0xFF) + ":" + std::to_string(port);
    }
    // (an IPv4 address, as the socket's received addresses have it: UdpSocket::Resolve)
    NetAddress FromFour(uint32_t ip, int port) {
        NetAddress address;
        std::string ignored;
        const std::string text = FourText(ip, port);
        UdpSocket::Resolve(text.substr(0, text.rfind(':')), port, address, ignored, true);
        return address;
    }
    bool Among(const std::vector<NetAddress> &list, const NetAddress &address) {
        return std::find(list.begin(), list.end(), address) != list.end();
    }
} // namespace

void RelaySocket::StartRelay(const std::vector<NetAddress> &list, const std::string &name, const std::string &secret, bool onlyRelay) {
    if (list.empty()) return;
    servers = list;
    user = name, password = secret;
    only = onlyRelay;
    std::string error;
    toServer.name = "the relay's";
    if (!toServer.Open(0, error)) {
        fprintf(stderr, "online: no relay: %s\n", error.c_str());
        return;
    }
    server = servers[0];
    next = 1;
    client.Start(user, password, NowMs(), static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
    Tick();
}

std::string RelaySocket::RelayAddress() const {
    return client.Ready() ? FourText(client.RelayIp(), client.RelayPort()) : std::string();
}

void RelaySocket::Permit(const NetAddress &peer) {
    uint32_t ip = 0;
    int port = 0;
    if (client.Started() && AsFour(peer, ip, port)) client.Permit(ip);
}

bool RelaySocket::HeardThrough(const NetAddress &peer) const {
    // (and not straight since: a match that found the direct way is off the relay)
    return client.Ready() && Among(relayed, peer) && !Among(direct, peer);
}

void RelaySocket::SendDirect(const NetAddress &to, const uint8_t *data, size_t size) {
    if (only && client.Ready()) return;
    raw.Send(to, data, size);
}

bool RelaySocket::HeardDirectly(const NetAddress &peer) const {
    uint32_t ip = 0, other = 0;
    int port = 0;
    if (!AsFour(peer, ip, port)) return Among(direct, peer);
    return std::any_of(direct.begin(), direct.end(), [&](const NetAddress &a) { return AsFour(a, other, port) && other == ip; });
}

bool RelaySocket::Through(const NetAddress &peer) const {
    uint32_t ip = 0;
    int port = 0;
    if (!client.Ready() || peer == server || !AsFour(peer, ip, port) || !client.Reaches(ip)) return false;
    return only || (Among(relayed, peer) && !Among(direct, peer));
}

void RelaySocket::Tick() {
    if (!client.Started()) return;
    // (a server that hasn't answered the allocation in 1.2 seconds, or that failed before giving an address: the next,
    // which may be on a port this network lets through)
    const bool silent = client.Asking() && NowMs() - client.StartedAt() > 1200;
    if ((silent || (client.Failed() && client.RelayPort() == 0)) && next < servers.size()) {
        fprintf(stderr, "online: the relay server %zu of %zu: %s; trying the next\n", next, servers.size(),
                client.Failed() ? client.Why().c_str() : "no answer");
        server = servers[next++];
        client.Start(user, password, NowMs(), static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
    }
    for (const auto &message : client.Tick(NowMs())) toServer.Send(server, message.data(), message.size());
    if (client.Failed() && !saidFailed) {
        saidFailed = true;
        fprintf(stderr, "online: the relay stopped: %s\n", client.Why().c_str());
    }
}

void RelaySocket::Send(const NetAddress &to, const uint8_t *data, size_t size) {
    uint32_t ip = 0;
    int port = 0;
    if (Through(to) && AsFour(to, ip, port)) {
        client.Permit(ip); // (its IP let through, for its answers: in `only`, the first packet to it says so)
        const std::vector<uint8_t> wrapped = client.Wrap(ip, port, data, size);
        toServer.Send(server, wrapped.data(), wrapped.size());
        if (getenv("CPS2RECOMP_NET_DEBUG") && ++wrapsSaid <= 40) fprintf(stderr, "relay: to %s through the relay (%zu bytes)\n", FourText(ip, port).c_str(), size);
        return;
    }
    if (only && client.Ready()) {
        return; // (--net-relay only: nothing directly once the relay is there, as on a network that lets nothing else through)
    }
    if (getenv("CPS2RECOMP_NET_DEBUG") && client.Started() && ++directSaid <= 40) {
        uint32_t i = 0;
        int p = 0;
        AsFour(to, i, p);
        fprintf(stderr, "relay: to %s directly (ready %d, failed %d)\n", FourText(i, p).c_str(), client.Ready(), client.Failed());
    }
    raw.Send(to, data, size);
}

void RelaySocket::SendRelayed(const NetAddress &to, const uint8_t *data, size_t size) {
    uint32_t ip = 0;
    int port = 0;
    if (!client.Ready() || to == server || !AsFour(to, ip, port) || !client.Reaches(ip)) return;
    client.Permit(ip);
    const std::vector<uint8_t> wrapped = client.Wrap(ip, port, data, size);
    toServer.Send(server, wrapped.data(), wrapped.size());
}

int RelaySocket::Receive(uint8_t *data, size_t size, NetAddress &from) {
    Tick();
    // (the relay's socket first: the TURN server's answers, and the peers' packets it passes on)
    while (client.Started()) {
        const int got = toServer.Receive(data, size, from);
        if (got < 0) break;
        if (!(from == server)) continue; // (only the TURN server sends to it)
        std::vector<uint8_t> payload;
        uint32_t ip = 0;
        int port = 0;
        const turn::Client::Took took = client.Take(data, static_cast<size_t>(got), payload, ip, port, NowMs());
        if (took != turn::Client::Took::Data || payload.size() > size) {
            Tick(); // (a request again, signed, at once)
            continue;
        }
        memcpy(data, payload.data(), payload.size());
        from = FromFour(ip, port);
        if (getenv("CPS2RECOMP_NET_DEBUG") && ++dataSaid <= 40) fprintf(stderr, "relay: from %s through the relay (%zu bytes)\n", FourText(ip, port).c_str(), payload.size());
        if (!Among(relayed, from) && relayed.size() < 64) relayed.push_back(from);
        return static_cast<int>(payload.size());
    }
    for (;;) {
        const int got = raw.Receive(data, size, from);
        if (got < 0) return got;
        turn::Parsed stun;
        if (only && client.Ready() && !turn::Parse(data, static_cast<size_t>(got), stun)) {
            continue; // (--net-relay only: a peer's packet that came directly is not taken)
        }
        // (tests: CPS2RECOMP_NET_DIRECT_AFTER=MS, the peers' direct packets not let in for that long, as a router that
        // opens only once both sides have sent: the relay's way comes first, and the match must move off it)
        static const uint64_t closedUntil = [] {
            const char *after = getenv("CPS2RECOMP_NET_DIRECT_AFTER");
            return after && *after ? NowMs() + strtoull(after, nullptr, 10) : 0;
        }();
        if (closedUntil && NowMs() < closedUntil && !turn::Parse(data, static_cast<size_t>(got), stun)) {
            continue;
        }
        if (!Among(direct, from) && direct.size() < 64) direct.push_back(from);
        return got;
    }
}

// The session

namespace {
    // (ArcadeRecomp: where a packet came from, as the program is told it: Admit, Netplay::Guest)
    std::string Key(const NetAddress &from) {
        return std::string(reinterpret_cast<const char *>(from.storage.data()), static_cast<size_t>(from.length));
    }
    constexpr const char *kRemoved = "The host removed you from the lobby.";
}

// (ArcadeRecomp: the lobby)
int Netplay::Told() const {
    // (a match by its code only: the service lets in as many as it can, so that somebody who is still being asked about
    // does not keep a friend out. One on the public list: as many as it can be for, so that the list hides a full one)
    return !settings.lobby ? needed : settings.listed ? std::max(needed, settings.most) : static_cast<int>(Machine::kMaxPlayers);
}

void Netplay::Refuse(const NetAddress &to, const std::string &why, int times) {
    Writer refuse(kRefuse);
    refuse.Text(why);
    for (int n = 0; n < times; n++) {
        socket.Send(to, refuse.out.data(), refuse.out.size());
    }
}

void Netplay::GiveBack(uint32_t ticket) {
    if (ticket && tickets[ticket] != kWent) {
        gone.push_back(ticket);
        tickets[ticket] = kWent;
        askedAt = 0; // (the service told at the next turn)
    }
}

std::vector<Netplay::Guest> Netplay::Guests() const {
    if (!settings.hosting) {
        return said;
    }
    std::vector<Guest> guests;
    for (const Link &link : links) {
        guests.push_back({Key(link.address), link.name, link.chunksHad >= chunks, false, link.people});
    }
    return guests;
}

bool Netplay::Complete() const {
    bool all = !links.empty() && Wanted() == 0;
    for (const Link &link : links) {
        all = all && link.chunksHad >= chunks;
    }
    return all;
}

void Netplay::TurnOut(const std::string &key) {
    for (auto it = links.begin(); it != links.end(); ++it) {
        if (Key(it->address) != key) {
            continue;
        }
        Refuse(it->address, kRemoved, 3);
        removed.push_back({it->address, NowMs(), 0});
        GiveBack(it->ticket);
        links.erase(it);
        SayWaiting();
        return;
    }
}

void Netplay::SendTo(const NetAddress &to, const std::vector<uint8_t> &packet) {
    if (settings.fakeLoss && static_cast<int>((random = random * 6364136223846793005ull + 1442695040888963407ull) >> 33) % 100 < settings.fakeLoss) {
        return;
    }
    if (settings.fakeLag || settings.fakeJitter) {
        random = random * 6364136223846793005ull + 1442695040888963407ull;
        const int jitter = settings.fakeJitter ? static_cast<int>((random >> 33) % (2 * settings.fakeJitter + 1)) - settings.fakeJitter : 0;
        const uint64_t due = NowMs() + static_cast<uint64_t>(std::max(0, settings.fakeLag + jitter));
        const auto pos = std::upper_bound(late.begin(), late.end(), due,
            [](uint64_t time, const Late &item) { return time < item.due; });
        late.insert(pos, {due, to, packet});
        return;
    }
    socket.Send(to, packet.data(), packet.size());
}

void Netplay::SendAll(const std::vector<uint8_t> &packet, const Link *except) {
    for (const Link &link : links) {
        if (&link != except) {
            SendTo(link.address, packet);
        }
    }
}

Netplay::Link *Netplay::LinkFrom(const NetAddress &from) {
    for (Link &link : links) {
        if (link.address == from) {
            return &link;
        }
    }
    return nullptr;
}

namespace {
    // The features as the match has them: the joining side takes the host's (Share::Host); both turn off the rest
    void Settle(bool hosting, const std::map<std::string, int> &host) {
        for (const Feature &feature : TheGame().features) {
            switch (Shared(feature)) {
            case Share::Host:
                if (!hosting) {
                    const auto it = host.find(feature.name);
                    SetFeatureForNow(feature.name, it == host.end() ? 0 : it->second);
                }
                break;
            case Share::Off: SetFeatureForNow(feature.name, 0); break;
            default: break;
            }
        }
        // (ArcadeRecomp: a wide fight online is the board's own, whatever this player has for playing alone)
        if (hosting && getenv("AG_CPS_WIDE") && HasFeature("widescreen_walls")) {
            SetFeatureForNow("widescreen_walls", 1);
        }
    }
} // namespace

bool Netplay::MatchDecides(const Feature &feature) {
    const Share share = Shared(feature);
    return share == Share::Host || share == Share::Off;
}

void Netplay::StartAt(int frames) {
    delay = std::clamp(frames, 0, kMostAhead); // (the first `delay` frames: nobody's controls)
    delays.fill(delay);
    aheads.fill(-1);
    earlies.fill(-1);
    lesses.fill(-1);
    upTo.fill(static_cast<uint64_t>(delay));
    for (auto &stream : events) stream.clear();
    eventFrom = UINT64_MAX;
    seatChanges.clear();
    seatBaseSet = false;
}

// The match begins: each machine's controls are held back by its own delay (the first frames of each, none: no
// controls), so that each is known from its own delay on
void Netplay::Delays() {
    delays[local] = delay;
    aheads[local] = settings.watching ? -1 : std::clamp(settings.runAhead, 0, 255);
    earlies[local] = settings.watching ? -1 : settings.earlyFrame ? 1 : 0;
    lesses[local] = settings.watching ? -1 : settings.oneFrameLess ? 1 : 0;
    for (int machine = 0; machine < kMostMachines; machine++) {
        delays[machine] = std::clamp(delays[machine], 0, kMostAhead);
        upTo[machine] = static_cast<uint64_t>(delays[machine]);
    }
}

// The other machines' delays, for the log: "2", or "2, 0, 3"
static std::string OthersDelays(const Netplay &net) {
    std::string said;
    for (int machine = 0; machine < net.Machines(); machine++) {
        if (machine != net.Local()) {
            said += (said.empty() ? "" : ", ") + std::to_string(net.DelayOf(machine));
        }
    }
    return said;
}

// Human seats required by the host's selected layout. Games without a layout selector use two.
int Netplay::MatchPlayers() const {
    return TheGame().matchPlayers ? std::clamp(TheGame().matchPlayers(), 2, static_cast<int>(Machine::kMaxPlayers)) : 2;
}

// The people at this machine in a match of four: --net-people, or the Online page's People at this machine
int Netplay::PeopleHere() const {
    return std::clamp(settings.people ? settings.people : FeatureValue("online_people") + 1, 1, kMostSeats);
}

// (hosting) how many more players the match waits for
int Netplay::Wanted() const {
    int wanted = needed - people;
    for (const Link &link : links) {
        wanted -= link.people;
    }
    return std::max(0, wanted);
}

// (hosting) the wait as said: for the other player, or for how many more of a match of four
void Netplay::SayWaiting() {
    const int wanted = Wanted();
    waiting = needed <= 2 ? "Waiting for the other player"
              : wanted == 1 ? "Waiting for 1 more player"
                            : "Waiting for " + std::to_string(wanted) + " more players";
    if (code.empty()) {
        waiting += " (UDP port " + std::to_string(settings.port) + ")";
    } else if (strict == 1) {
        waiting += " (strict network: some players can't join)";
    }
}

int Netplay::MachineOf(int player) const {
    for (int machine = 0; machine < machines; machine++) {
        for (int person = 0; person < roster[machine].people; person++) {
            if (roster[machine].players[person] == player) {
                return machine;
            }
        }
    }
    return -1;
}

// The players handed out as the match begins: the host's first, then the joining machines' in the order they came;
// a machine of two takes a whole team where one is free (players 1 and 3, or 2 and 4), or else the two left first
void Netplay::Assign() {
    machines = 1 + static_cast<int>(links.size());
    bool taken[Machine::kMaxPlayers] = {};
    // In a three-human match with one dual-controller machine, that pair owns the split team. Reserve
    // the solo owner even if their machine arrives first. Three single-controller machines keep join order.
    int solo = -1;
    const auto owner = TheGame().matchOwner;
    if (needed == 3 && machines == 2 && owner) {
        for (int side = 0; side < 2; ++side)
            if (owner(side, 0) == owner(side, 1)) solo = owner(side, 0);
    }
    const auto give = [&](Seats &seats, int count, const std::string &name) {
        seats.people = count;
        seats.name = name;
        int n = 0;
        if (count == 1 && solo >= 0 && solo < needed && !taken[solo]) {
            seats.players[n++] = solo;
            taken[solo] = true;
        }
        for (int team = 0; count == 2 && n == 0 && team < 2; team++) {
            const int first = owner ? owner(team, 0) : team;
            const int second = owner ? owner(team, 1) : team + 2;
            if (first >= 0 && first < needed && second >= 0 && second < needed &&
                first != second && !taken[first] && !taken[second]) {
                seats.players = {first, second};
                taken[first] = taken[second] = true;
                n = 2;
            }
        }
        for (int player = 0; player < needed && n < count; player++) {
            if (!taken[player]) {
                seats.players[n++] = player;
                taken[player] = true;
            }
        }
    };
    give(roster[0], people, settings.name);
    for (size_t i = 0; i < links.size(); i++) {
        links[i].machine = static_cast<int>(i) + 1;
        give(roster[i + 1], links[i].people, links[i].name);
    }
}

// (hosting) the start for a joining machine: the machines, each one's players and name, and which it is
std::vector<uint8_t> Netplay::Start(int machine) const {
    Writer start(kStart);
    start.U8(static_cast<uint8_t>(machines));
    start.U8(static_cast<uint8_t>(machine));
    for (int m = 0; m < machines; m++) {
        start.U8(static_cast<uint8_t>(roster[m].people));
        for (int person = 0; person < roster[m].people; person++) {
            start.U8(static_cast<uint8_t>(roster[m].players[person]));
        }
        start.Text(roster[m].name);
        start.U8(static_cast<uint8_t>(delays[m])); // (its input delay)
        start.U8(static_cast<uint8_t>(aheads[m] < 0 ? 255 : aheads[m])); // (its run-ahead; 255: not known)
        // (its Early frame, 1, and One frame less, 2; 255: not known)
        start.U8(static_cast<uint8_t>(earlies[m] < 0 ? 255 : earlies[m] | (lesses[m] > 0 ? 2 : 0)));
    }
    return start.out;
}

// The welcome for those who come: the delay, the board settings, the features that change play, and the game as it
// is now (the board's reset, or, with --net-arcade, wherever the host's play has got to); the same for each until the
// match begins
void Netplay::Welcome(Port &port, const std::vector<uint8_t> *snapshot, uint32_t start) {
    if (!snapshot) {
        needed = MatchPlayers();
        people = needed > 2 ? PeopleHere() : 1;
        port.startedAtTitle = port.OnlineSkipIntro(); // (from the board's reset: the match begins at the title, which the others are sent)
    }
    Writer welcome(kWelcome);
    welcome.U16(kProtocol);
    welcome.U8(static_cast<uint8_t>(delay));
    welcome.Bytes(port.machine->eeprom.words, sizeof(port.machine->eeprom.words));
    std::string features;
    for (const Feature &feature : TheGame().features) {
        if (Shared(feature) == Share::Host && FeatureSetting(feature.name)) {
            features += std::string(feature.name) + "=" + std::to_string(FeatureSetting(feature.name)) + ",";
        }
    }
    welcome.Text(features);
    // (the game as it is now: the state the match begins from, sent in pieces, after this side's program's words
    // where another set's may differ, which the other side takes: their count, then each one's address and both views)
    std::vector<uint8_t> raw;
    if (snapshot) raw = *snapshot;
    else port.KeepState(raw);
    const std::vector<uint32_t> words = OnlineWords();
    Writer program(kWelcome);
    program.U16(static_cast<uint16_t>(words.size()));
    for (const uint32_t word : words) {
        const size_t at = std::min<size_t>(word, port.roms.program.size() - 2);
        program.U32(word);
        for (const uint8_t b : {port.roms.program[at], port.roms.program[at + 1], port.roms.opcodes[at], port.roms.opcodes[at + 1]}) {
            program.U8(b);
        }
    }
    raw.insert(raw.begin(), program.out.begin() + 5, program.out.end());
    uLongf packed = compressBound(static_cast<uLong>(raw.size()));
    state.resize(packed);
    compress2(state.data(), &packed, raw.data(), static_cast<uLong>(raw.size()), 6);
    state.resize(packed);
    stateSize = raw.size();
    chunks = static_cast<uint32_t>((state.size() + kChunk - 1) / kChunk);
    welcome.U32(static_cast<uint32_t>(stateSize));
    welcome.U32(static_cast<uint32_t>(state.size()));
    // (flags: 1, this side's player is already in the game, which was played while it waited)
    welcome.U8(port.cameIn ? 1 : 0);
    // (this side's set: the other side says so when it has another region's)
    welcome.Text(SetName(port));
    welcome.Text(settings.name);
    welcome.U8(static_cast<uint8_t>(needed)); // (the players the match is for)
    welcome.U32(start);
    // Viewers receive the final roster with their snapshot; players get it later in kStart.
    welcome.U8(snapshot ? static_cast<uint8_t>(machines) : 0);
    if (snapshot) {
        for (int m = 0; m < machines; ++m) {
            welcome.U8(static_cast<uint8_t>(roster[m].people));
            for (int person = 0; person < roster[m].people; ++person)
                welcome.U8(static_cast<uint8_t>(roster[m].players[person]));
            welcome.Text(roster[m].name);
        }
    }
    for (uint32_t value : set.Saved()) welcome.U32(value);
    greeting = welcome.out;
}

void Netplay::Hello() {
    Writer hello(settings.watching ? kWatchHello : kHello);
    hello.U16(kProtocol);
    hello.Text(PlayedId());
    hello.U32(build);
    hello.Text(RECOMP_VERSION);
    hello.Text(settings.name);
    if (settings.watching) {
        if (watchToken.empty()) watchToken = std::to_string(NowMs()) + "-" + std::to_string(random);
        hello.Text(watchToken);
    } else {
        hello.U8(static_cast<uint8_t>(PeopleHere()));
        hello.U32(ticket);
        hello.U8(static_cast<uint8_t>(std::clamp(settings.delay, 0, kMostAhead))); // (this machine's input delay: its own)
        hello.U8(static_cast<uint8_t>(std::clamp(settings.runAhead, 0, 254)));      // (... and its run-ahead)
        // (... and its flags: 1, Early frame on, and 4, One frame less on, for the others' network readout; 2,
        // widescreen on: the match is widescreen only when every machine has it on)
        // (ArcadeRecomp: 8 in place of 2, since the shots and the enemies count the wide picture's columns: a copy from before
        // would play the match by other rules, and so gets the board's picture)
        hello.U8(static_cast<uint8_t>((settings.earlyFrame ? 1 : 0) | (settings.widescreen ? 16 : 0) | (settings.oneFrameLess ? 4 : 0)));
        // (ArcadeRecomp: it knows the lobby, and its own number. A copy without it does not look at what comes after)
        hello.U8(1);
        hello.U32(who);
    }
    greeting = hello.out;
}

bool Netplay::Begin(Port &port, std::string &error) {
    // ArcadeRecomp change (each is marked so; the rest is cps2recomp's, commit 9b61346): a joining side's own
    // UDP port can be fixed with ARCADERECOMP_NET_LOCAL_PORT. The launcher's connection codes tell the host where
    // this side will send from before the game is started, so the port must be the one the code was made for.
    const char *fixedPort = settings.hosting ? nullptr : std::getenv("ARCADERECOMP_NET_LOCAL_PORT");
    if (!socket.Open(settings.hosting ? settings.port : fixedPort ? atoi(fixedPort) : 0, error)) {
        return false;
    }
    local = settings.hosting ? 0 : 1; // (joining: which, the host says as the match begins)
    who = std::random_device{}() | 1;
    build = BuildHash(port);
#ifndef RECOMP_COMMIT
#define RECOMP_COMMIT "unknown"
#endif
    fprintf(stderr, "online: %s %s (commit %s), protocol %d, game signature %08x\n", PlayedId().c_str(), RECOMP_VERSION, RECOMP_COMMIT, kProtocol,
            build);
    fprintf(stderr, "online: the game's UDP socket: port %d, %s\n", socket.LocalPort(), socket.Six() ? "IPv6 with IPv4" : "IPv4");
    began = NowMs();
    if (settings.hosting) {
        StartAt(settings.delay);
        if (!settings.solo) {
            Settle(true, {}); // (solo: when someone comes)
        }
        needed = MatchPlayers();
        people = needed > 2 ? PeopleHere() : 1;
        SayWaiting();
    } else {
        Hello();
        // A match's code (K7Q-M2X: six letters and digits), or the host's address
        joinCode = CodeOf(settings.address);
        if (!joinCode.empty()) {
            if (settings.service == "off" || settings.service.empty()) {
                error = "Joining by a code needs the online service, which --net-service off turned off.";
                return false;
            }
            intro = Intro::Stun;
            waiting = "Joining match " + Spaced(joinCode);
        } else {
            std::string host;
            int hostPort = settings.port;
            UdpSocket::Split(settings.address, host, hostPort);
            NetAddress address;
            if (!UdpSocket::Resolve(host, hostPort, address, error)) {
                return false;
            }
            candidates = {address};
            joinPort = hostPort;
            waiting = "Joining " + host + " (UDP port " + std::to_string(hostPort) + ")";
        }
    }
    if (settings.hosting && settings.service != "off" && !settings.service.empty()) {
        intro = Intro::Stun;
    }
    if (intro == Intro::Stun) {
        // (the STUN servers' addresses looked up on another thread: a name can take a while, or fail, offline)
        stunLookup = std::async(std::launch::async, [] {
            std::vector<NetAddress> found;
            for (const auto &[host, port] : {std::pair<const char *, int>{"stun.cloudflare.com", 3478}, {"stun.l.google.com", 19302}}) {
                NetAddress address;
                std::string ignored;
                // (IPv4: the address a router changes, which the other side must be told)
                if (UdpSocket::Resolve(host, port, address, ignored, true)) {
                    found.push_back(address);
                }
            }
            return found;
        });
        stunBegan = NowMs();
        if (settings.forward && settings.relay != 1) {
            forwardLookup = std::async(std::launch::async, [port = socket.LocalPort()] { return portmap::Open(port, 2800); });
        }
    }
    fprintf(stderr, "online: %s\n", waiting.c_str());
    return true;
}

namespace {
    // The service asked (method, its path after the service's address, a JSON body or none): the status (0: no
    // answer) and the body, with curl, which is started with no window of its own
    std::pair<int, std::string> Http(const std::string &method, const std::string &url, const std::string &body) {
        std::vector<std::string> args = {CurlProgram(), "-sS", "--max-time", "10", "-X", method, "-H", "content-type: application/json",
                                         "-w", "\n%{http_code}"};
        if (!body.empty()) {
            args.push_back("--data-binary");
            args.push_back(body);
        }
        args.push_back(url);
#if defined(__ANDROID__) || defined(_WIN32)
        // (Android has no curl to start: the game's activity makes the request, as the launcher's are made there:
        // recomp-common's run_program, GameActivity.curl. Windows: the program makes it itself, with WinHTTP, not
        // a curl.exe started with no window, which antivirus programs take for a downloader: winhttp_curl.h)
        std::string text;
        const int exitCode = launcher::run_program(launcher::curl_program(), std::vector<std::string>(args.begin() + 1, args.end()), &text);
#else
        std::vector<const char *> argv;
        for (const std::string &arg : args) {
            argv.push_back(arg.c_str());
        }
        argv.push_back(nullptr);
        const SDL_PropertiesID properties = SDL_CreateProperties();
        SDL_SetPointerProperty(properties, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
        SDL_SetNumberProperty(properties, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
        SDL_SetNumberProperty(properties, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
        SDL_Process *process = SDL_CreateProcessWithProperties(properties);
        SDL_DestroyProperties(properties);
        if (!process) {
            return {0, ""};
        }
        size_t size = 0;
        int exitCode = 0;
        char *out = static_cast<char *>(SDL_ReadProcess(process, &size, &exitCode));
        SDL_DestroyProcess(process);
        std::string text = out ? std::string(out, size) : "";
        SDL_free(out);
#endif
        if (getenv("CPS2RECOMP_NET_DEBUG")) {
            const size_t path = url.find("/v1/"); // (not the service's address: it has a key in it)
            fprintf(stderr, "online: %s %s: curl %d: %s\n", method.c_str(), path == std::string::npos ? "" : url.c_str() + path, exitCode, text.c_str());
        }
        const size_t line = text.rfind('\n');
        if (exitCode != 0 || line == std::string::npos) {
            return {0, ""};
        }
        return {atoi(text.c_str() + line + 1), text.substr(0, line)};
    }
} // namespace

std::string Netplay::Addresses() const {
    // (where the internet saw this socket, and its address on each of this machine's networks)
    std::vector<std::string> list;
    const std::string relayed = socket.RelayAddress();
    if (settings.relay == 1 && !relayed.empty()) {
        return "[\"" + relayed + "\"]"; // (--net-relay only: the relay's alone)
    }
    if (!seenAs.empty()) {
        list.push_back(seenAs);
    }
    if (forward.ok && forward.external != seenAs) {
        list.push_back(forward.external); // (the router's forward: reached directly, whatever the router lets in)
    }
    if (!relayed.empty()) {
        list.push_back(relayed); // (the relay's: the other side's packets to it come here through the relay)
    }
    for (const launcher::LocalAddress &here : launcher::local_addresses()) {
        list.push_back(here.address + ":" + std::to_string(socket.LocalPort()));
    }
    std::string json = "[";
    for (size_t i = 0; i < list.size() && i < 8; i++) {
        json += (i ? ",\"" : "\"") + list[i] + "\"";
    }
    return json + "]";
}

bool Netplay::TakeStun(const uint8_t *data, int size, const NetAddress &from) {
    // A binding success (0x0101) for our request: its XOR-MAPPED-ADDRESS (0x0020), IPv4
    if (size < 20 || data[0] != 0x01 || data[1] != 0x01 || memcmp(data + 8, stunId.data(), 12) != 0) {
        return false;
    }
    for (int at = 20; at + 4 <= size;) {
        const int type = data[at] << 8 | data[at + 1], length = data[at + 2] << 8 | data[at + 3];
        if (type == 0x0020 && length >= 8 && at + 12 <= size && data[at + 5] == 0x01) {
            const int port = (data[at + 6] << 8 | data[at + 7]) ^ (kStunCookie >> 16);
            const uint32_t ip = (static_cast<uint32_t>(data[at + 8]) << 24 | data[at + 9] << 16 | data[at + 10] << 8 | data[at + 11]) ^ kStunCookie;
            const std::string seen = std::to_string(ip >> 24) + "." + std::to_string((ip >> 16) & 0xFF) + "." +
                                     std::to_string((ip >> 8) & 0xFF) + "." + std::to_string(ip & 0xFF) + ":" + std::to_string(port);
            if (seenAs.empty()) {
                seenAs = seen;
                seenBy = from;
                stunFirst = NowMs();
                moved = keeping; // (no server answered before the code was asked for: told now)
            } else if (keeping && from == seenBy && seen != seenAs) {
                fprintf(stderr, "online: the internet sees this machine at %s now (it was %s)\n", seen.c_str(), seenAs.c_str());
                seenAs = seen;
                moved = strict != 1; // (a strict router's is no use to the others, whichever it is)
            }
            // (which server said it: with two answers, whether they saw the same address)
            stunSeen.resize(stunServers.size());
            for (size_t n = 0; n < stunServers.size(); ++n) {
                if (stunServers[n] == from) stunSeen[n] = seen;
            }
            if (strict < 0 && stunSeen.size() >= 2 && !stunSeen[0].empty() && !stunSeen[1].empty()) {
                strict = stunSeen[0] != stunSeen[1];
                fprintf(stderr, "online: the network %s (STUN: %s, %s)\n",
                        strict ? "looks strict: each server saw another port, so direct connections may fail" : "keeps one address",
                        stunSeen[0].c_str(), stunSeen[1].c_str());
                if (strict && settings.hosting) SayWaiting();
            }
            return true;
        }
        at += 4 + ((length + 3) & ~3);
    }
    return true;
}

void Netplay::AskStun(uint64_t now) {
    // (a binding request: a type, no length, the cookie and a transaction id of our own)
    for (uint8_t &b : stunId) {
        b = static_cast<uint8_t>((random = random * 6364136223846793005ull + 1442695040888963407ull) >> 56);
    }
    std::vector<uint8_t> request = {0x00, 0x01, 0x00, 0x00, 0x21, 0x12, 0xA4, 0x42};
    request.insert(request.end(), stunId.begin(), stunId.end());
    for (const NetAddress &server : stunServers) {
        socket.Send(server, request.data(), request.size());
    }
    stunSent = now;
}

void Netplay::KeepOpen(uint64_t now) {
    if (!stunServers.empty() && now - stunSent > kKeepOpen) {
        keeping = true;
        AskStun(now);
    }
}

void Netplay::Punched(const NetAddress &from) {
    if (joinCode.empty() || welcomed || learned >= kMostLearned || Among(candidates, from)) {
        return;
    }
    learned++;
    candidates.push_back(from);
    socket.Permit(from);
    SendTo(from, greeting);
    fprintf(stderr, "online: the host was heard from another address than it told: trying that too\n");
}

void Netplay::Punch(uint64_t now) {
    if ((Wanted() == 0 && !settings.lobby) || candidates.empty() || now - punchedAt <= 250) {
        return;
    }
    if (settings.lobby && now - candidatesAt > 45000) {
        return; // (ArcadeRecomp: the lobby is open for as long as the host likes; a joining side tries for 30 seconds)
    }
    Writer punch(kPunch);
    for (const NetAddress &to : candidates) {
        if (!LinkFrom(to)) {
            SendTo(to, punch.out);
            // (nobody yet: from the relay's address too, for two networks that let only the relay's packets through. The
            // joining side hears it through its own relay, and answers that way)
            if ((links.empty() || settings.lobby) && now - candidatesAt > kRelayAfter) {
                socket.SendRelayed(to, punch.out.data(), punch.out.size());
            }
        }
    }
    punchedAt = now;
}

// A step of the introduction (see Intro); false and `error` when joining by a code cannot go on
bool Netplay::Introduce(uint64_t now, std::string &error) {
    const std::string service = settings.service;
    const auto ask = [&](const std::string &method, const std::string &path, const std::string &body) {
        askedAt = now;
        asking = std::async(std::launch::async, [method, url = service + path, body] {
            const auto [status, text] = Http(method, url, body);
            return HttpAnswer{status, text};
        });
    };
    const auto answered = [&] { return asking.valid() && asking.wait_for(std::chrono::seconds(0)) == std::future_status::ready; };
    const std::string about = "\"game\":\"" + PlayedId() + "\",\"title\":\"" + PlayedName() + "\",\"version\":\"" RECOMP_VERSION "\",\"protocol\":" +
                              std::to_string(kProtocol) +
                              ",\"build\":\"" + std::to_string(build) + "\"";
    // (an address the service said, as one this socket can send to)
    const auto address = [](const std::string &text, NetAddress &to) {
        std::string host, ignored;
        int port = 0;
        UdpSocket::Split(text, host, port);
        return port && UdpSocket::Resolve(host, port, to, ignored);
    };
    if (getenv("CPS2RECOMP_NET_DEBUG")) {
        static int last = -1;
        if (last != static_cast<int>(intro)) {
            fprintf(stderr, "online: intro %d, stun servers %zu, seen as '%s'\n", static_cast<int>(intro), stunServers.size(), seenAs.c_str());
            last = static_cast<int>(intro);
        }
    }
    switch (intro) {
    case Intro::Off:
    case Intro::Done: return true;
    case Intro::Stun:
        if (!relayAsked && settings.relay >= 0) {
            // (the relay's server and credentials, on another thread: from the service, or CPS2RECOMP_NET_RELAY's. A
            // spectator's too: on a strict network the host's packets reach it only through one)
            relayAsked = true;
            relayAskedAt = now;
            relayLookup = std::async(std::launch::async, [url = service + "/v1/relay?game=" GAME_ID] {
                RelayGrant grant;
                const char *fixed = getenv("CPS2RECOMP_NET_RELAY");
                if (fixed && *fixed) {
                    // ("HOST:PORT USER PASSWORD", or "HOST:PORT,HOST:PORT USER PASSWORD")
                    std::string words[3];
                    size_t at = 0;
                    const std::string text = fixed;
                    for (std::string &word : words) {
                        const size_t start = text.find_first_not_of(' ', at);
                        if (start == std::string::npos) break;
                        at = std::min(text.find(' ', start), text.size());
                        word = text.substr(start, at - start);
                    }
                    grant.where = words[0], grant.user = words[1], grant.password = words[2];
                } else {
                    const auto [status, body] = Http("GET", url, "");
                    if (status != 200) {
                        grant.why = status ? "the online service has no relay (" + std::to_string(status) + ")"
                                           : "the online service did not answer about the relay";
                        return grant;
                    }
                    // (every server: "servers", the UDP ports to try in turn; "server" alone from an older service)
                    for (const std::string &one : JsonList(body, "servers")) grant.where += (grant.where.empty() ? "" : ",") + one;
                    if (grant.where.empty()) grant.where = JsonText(body, "server");
                    grant.user = JsonText(body, "username");
                    grant.password = JsonText(body, "credential");
                }
                for (size_t at = 0; at <= grant.where.size() && grant.servers.size() < 4;) {
                    const size_t end = std::min(grant.where.find(',', at), grant.where.size());
                    std::string host, error;
                    int port = 3478;
                    UdpSocket::Split(grant.where.substr(at, end - at), host, port);
                    NetAddress server;
                    if (!host.empty() && UdpSocket::Resolve(host, port, server, error, true)) grant.servers.push_back(server);
                    at = end + 1;
                }
                grant.ok = !grant.servers.empty() && !grant.user.empty();
                if (!grant.ok) grant.why = "the relay's server was not found (" + grant.where + ")";
                return grant;
            });
        }
        if (stunServers.empty() && stunLookup.valid() && stunLookup.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            stunServers = stunLookup.get();
        }
        // (until the first answer, and a moment more for the other server's, to know whether the network is strict)
        if ((seenAs.empty() || (strict < 0 && now - stunFirst < 500)) && now - stunBegan < 3000) {
            if (!stunServers.empty() && now - stunSent > 400) {
                AskStun(now);
            }
            return true;
        }
        if (!stunSaid) {
            // (the check over without its verdict: said too, so a log shows why there is none)
            stunSaid = true;
            size_t answered = 0;
            for (const std::string &seen : stunSeen) {
                answered += !seen.empty();
            }
            if (stunServers.empty()) {
                fprintf(stderr, "online: network check: the STUN servers' names were not found (no DNS?)\n");
            } else if (strict < 0) {
                fprintf(stderr, "online: network check: %zu of %zu STUN servers answered in 3 seconds%s%s%s\n", answered,
                        stunServers.size(), seenAs.empty() ? "" : " (seen as ", seenAs.c_str(), seenAs.empty() ? "" : ")");
                if (!answered) {
                    fprintf(stderr, "online: network check: no UDP answer came back: a firewall (Windows: \"Allow an app through "
                                    "firewall\") or the network may be stopping this game's UDP\n");
                }
            }
        }
        // (the router's forward: as long as it takes, up to 3 seconds from the start (portmap::Open's own time))
        if (forwardLookup.valid() && !forwardTold) {
            if (forwardLookup.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                forwardTold = true;
                forward = forwardLookup.get();
                if (!forward.ok && forward.made && forward.external.empty() && !seenAs.empty()) {
                    // (a router that made the forward but doesn't say its own address: the one the STUN servers saw,
                    // which is the router's, as long as it is the internet's)
                    const std::string ip = seenAs.substr(0, seenAs.rfind(':'));
                    if (!portmap::Private(portmap::ParseIp(ip))) {
                        forward.external = ip + ":" + std::to_string(forward.externalPort);
                        forward.ok = true;
                        forward.how += " (its address outside as the STUN servers saw it)";
                    }
                }
                if (forward.ok) {
                    fprintf(stderr, "online: the router forwards a port: %s at %s, %s to this machine's UDP port %d\n", forward.how.c_str(),
                            forward.router.c_str(), forward.external.c_str(), forward.localPort);
                } else {
                    fprintf(stderr, "online: no forward from the router: %s\n", forward.why.c_str());
                }
            } else if (now - stunBegan < 3000) {
                return true;
            } else {
                forwardTold = true; // (taken when it comes, by ~Netplay, to take the forward away)
                fprintf(stderr, "online: no forward from the router: no answer in time\n");
            }
        }
        // (the relay: its server, then an address there, for a moment (3 seconds from the start for the server, 4 more
        // for the address: 1.2 at each of its servers that doesn't answer), or the match goes on without)
        if (relayLookup.valid() && !relayTold) {
            if (relayLookup.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                relayTold = true;
                const RelayGrant grant = relayLookup.get();
                if (grant.ok) {
                    socket.StartRelay(grant.servers, grant.user, grant.password, settings.relay == 1);
                    relayStartedAt = now;
                } else {
                    fprintf(stderr, "online: no relay: %s\n", grant.why.c_str());
                }
            } else if (now - relayAskedAt < 3000) {
                return true;
            } else {
                relayTold = true; // (the answer, when it comes, is not waited for)
                fprintf(stderr, "online: no relay: the online service did not answer about it in time\n");
            }
        }
        if (socket.RelayStarted() && !socket.RelayReady() && !socket.RelayFailed() && now - relayStartedAt < 4000) {
            return true;
        }
        if (socket.RelayStarted() && relayStartedAt) {
            relayStartedAt = 0; // (said once)
            if (socket.RelayReady()) {
                fprintf(stderr, "online: relay address %s%s\n", socket.RelayAddress().c_str(),
                        settings.relay == 1 ? " (every packet through it)" : "");
            } else {
                fprintf(stderr, "online: no relay: %s\n", socket.RelayFailed() ? socket.RelayWhy().c_str() : "no address in time");
            }
        }
        // (with where the internet sees us, or without: then only the addresses of this machine's networks)
        if (settings.hosting) {
            const std::string again = settings.renewCode.empty() ? ""
                                      : "\"code\":\"" + settings.renewCode + "\",\"secret\":\"" + settings.renewSecret + "\",";
            std::string listed;
            if (settings.listed || !settings.invite.empty()) {
                // (the name, as JSON text: quotes and backslashes escaped, control characters left out)
                std::string name;
                for (const char c : settings.name) {
                    if (c == '"' || c == '\\') {
                        name += '\\';
                    }
                    if (static_cast<unsigned char>(c) >= 0x20) {
                        name += c;
                    }
                }
                listed = std::string(settings.listed ? ",\"listed\":true" : "") + ",\"name\":\"" + name + "\"";
            }
            // (a player invited from the waiting room: ids, hex digits)
            if (!settings.invite.empty()) {
                listed += ",\"invite\":\"" + settings.invite + "\",\"from\":\"" + settings.from + "\"";
                // (the match's set, for the invitation to say: "Casual", "FT3"... letters and digits only)
                if (!settings.set.empty() && settings.set.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 ") == std::string::npos) {
                    listed += ",\"set\":\"" + settings.set + "\"";
                }
            }
            // (the players the match is for, and the host's: the service lets in as many more as there is room for)
            toldPlayers = Told();
            toldHere = people;
            const std::string players = ",\"players\":" + std::to_string(toldPlayers) + ",\"here\":" + std::to_string(people);
            ask("POST", "/v1/host", "{" + again + about + listed + players + (settings.spectators ? ",\"spectators\":true" : "") + ",\"addresses\":" + Addresses() + "}");
        } else {
            ask("POST", std::string(settings.watching ? "/v1/watch/" : "/v1/join/") + joinCode, "{" + about + ",\"people\":" + std::to_string(PeopleHere()) + ",\"addresses\":" + Addresses() + "}");
        }
        intro = Intro::Asking;
        return true;
    case Intro::Asking: {
        if (!answered()) {
            return true;
        }
        const HttpAnswer answer = asking.get();
        if (settings.hosting) {
            if (answer.status == 200 && !JsonText(answer.body, "code").empty()) {
                code = Spaced(JsonText(answer.body, "code"));
                secret = JsonText(answer.body, "secret");
                SayWaiting(); // (the code said under it, and the lobby: Port::Tick)
                fprintf(stderr, "online: the match's code is %s%s\n", code.c_str(), seenAs.empty() ? "" : (" (seen at " + seenAs + ")").c_str());
                codeAt = now;
                intro = Intro::Polling;
            } else if (!code.empty()) {
                // (the code asked for again, the network down for a moment, say: tried again after the next question)
                fprintf(stderr, "online: the code not renewed yet: the online service did not answer (%d)\n", answer.status);
                moved = true;
                intro = Intro::Polling;
            } else {
                fprintf(stderr, "online: no code: the online service did not answer (%d)\n", answer.status);
                intro = Intro::Off; // (the host's address still works)
            }
            return true;
        }
        if (answer.status == 200) {
            if (settings.watching) {
                watchToken = JsonText(answer.body, "token");
            }
            for (const std::string &text : JsonList(answer.body, "addresses")) {
                NetAddress to;
                if (address(text, to)) {
                    candidates.push_back(to);
                    socket.Permit(to); // (its IP let through the relay, when there is one)
                }
            }
            if (candidates.empty()) {
                error = "The host of that match can't be reached.";
                return false;
            }
            // (the service's number for this machine, which the host says back when it goes before the match begins)
            ticket = JsonNumber(answer.body, "ticket");
            Hello();
            fprintf(stderr, "online: match %s: trying %zu of the host's addresses\n", Spaced(joinCode).c_str(), candidates.size());
            began = now; // (30 seconds from here to hear from the host)
            intro = Intro::Done;
            return true;
        }
        error = answer.status == 404   ? "There's no match with the code " + Spaced(joinCode) + " (codes last 30 minutes)."
                : answer.status == 409 ? JsonText(answer.body, "error")
                                       : "Couldn't reach the online service (is this machine on the internet?).";
        return false;
    }
    case Intro::Polling: {
        KeepOpen(now);
        // (hosting: asked until everyone has joined, every 2 seconds, then 5 after two minutes and 10 after ten, the
        // most a joining player's 30 seconds of waiting allow; their addresses are then sent to. Each question says
        // who joined by the code and went before the match began, or never came: the service has room for others)
        if (asking.valid()) {
            if (!answered()) {
                return true;
            }
            const HttpAnswer answer = asking.get();
            if (answer.status == 200) {
                // A failed request (or a lost answer) must not strand a reservation at the service. Retire only
                // the departures in this poll: others may have arrived while it was in flight. Repeating them is safe.
                std::erase_if(gone, [&](uint32_t number) {
                    return std::find(polledGone.begin(), polledGone.end(), number) != polledGone.end();
                });
                // (each who joined: "TICKET ADDRESS ADDRESS..."; or, from a service before these, the one who joined)
                std::vector<std::string> joined = JsonList(answer.body, "joiners");
                if (joined.empty() && JsonTrue(answer.body, "joined")) {
                    std::string one = "0";
                    for (const std::string &text : JsonList(answer.body, "addresses")) {
                        one += " " + text;
                    }
                    joined.push_back(one);
                }
                for (const std::string &line : joined) {
                    size_t at = line.find(' ');
                    const uint32_t number = static_cast<uint32_t>(strtoul(line.c_str(), nullptr, 10));
                    if (number && !tickets.count(number)) {
                        tickets[number] = now; // (its hello waited for)
                    }
                    while (at != std::string::npos) {
                        const size_t next = line.find(' ', at + 1);
                        const std::string text = line.substr(at + 1, next == std::string::npos ? std::string::npos : next - at - 1);
                        NetAddress to;
                        if (!text.empty() && std::find(told.begin(), told.end(), text) == told.end() && address(text, to)) {
                            told.push_back(text);
                            candidates.push_back(to);
                            candidatesAt = now;
                            socket.Permit(to); // (its IP let through the relay, when there is one)
                        }
                        at = next;
                    }
                }
                if (invitation.empty()) {
                    invitation = JsonText(answer.body, "invite");
                    if (invitation == "crossed") {
                        crossed = JsonText(answer.body, "join");
                        fprintf(stderr, "online: %s had invited this player too: joining their match %s instead\n",
                                settings.inviteName.empty() ? "the invited player" : Printable(settings.inviteName, kNameMost).c_str(), crossed.c_str());
                    }
                }
                // (this machine's address changed while nobody had come: the service told, with the same code. Right after
                // an answer that nobody has joined, as those who had would be forgotten)
                if (moved && joined.empty() && links.empty()) {
                    moved = false;
                    settings.renewCode = code.substr(0, 3) + code.substr(4);
                    settings.renewSecret = secret;
                    tickets.clear();
                    gone.clear();
                    polledGone.clear();
                    intro = Intro::Stun;
                    return true;
                }
            }
            polledGone.clear();
            if (answer.status == 404) {
                // (the code has run out (30 minutes): the same one had again, for whoever was given it, and asked on)
                fprintf(stderr, "online: the code ran out: asking for it again\n");
                // The renewed match allocates tickets anew; old removals must not remove its new arrivals.
                gone.clear();
                tickets.clear();
                for (Link &link : links) {
                    link.ticket = 0;
                }
                settings.renewCode = code.substr(0, 3) + code.substr(4);
                settings.renewSecret = secret;
                intro = Intro::Stun;
                return true;
            }
        }
        // (the match's players or the host's changed while nobody had come (hosting while playing): the service told
        // again, with the same code)
        if (links.empty() && (toldPlayers != Told() || toldHere != people)) {
            settings.renewCode = code.substr(0, 3) + code.substr(4);
            settings.renewSecret = secret;
            tickets.clear();
            gone.clear();
            polledGone.clear();
            intro = Intro::Stun;
            return true;
        }
        const uint64_t waited = now - codeAt;
        if (now - askedAt > (waited < 120000 || moved ? 2000u : waited < 600000 ? 5000u : 10000u)) {
            std::string left;
            polledGone = gone;
            for (const uint32_t number : polledGone) {
                left += (left.empty() ? "&gone=" : ",") + std::to_string(number);
            }
            ask("GET", "/v1/host/" + code.substr(0, 3) + code.substr(4) + "?secret=" + secret + left, "");
        }
        return true;
    }
    }
    return true;
}

int Netplay::Waiting(Port &port, std::string &error) {
    Pump();
    uint8_t packet[2048];
    NetAddress from;
    const uint64_t now = NowMs();
    if (settings.hosting && settings.lobby && !links.empty() && MatchPlayers() != needed) {
        // (ArcadeRecomp: the host changed for how many the match is. What everyone was sent was for as many as before: all
        // come in again, which takes a moment and asks nobody)
        for (const Link &link : links) {
            if (!link.who) {
                Refuse(link.address, "The host changed the number of players. Join again with the same code.", 3);
                continue;
            }
            for (int n = 0; n < 2; n++) {
                SendTo(link.address, Writer(kAgain).out);
            }
        }
        links.clear();
    }
    if (settings.hosting && links.empty()) {
        // (nobody here: the match as the features have it now, which may change while the host plays meanwhile)
        const int players = MatchPlayers(), here = players > 2 ? PeopleHere() : 1;
        if (players != needed || here != people) {
            needed = players;
            people = here;
            SayWaiting();
        }
    }
    if (!Introduce(now, error)) {
        return -1;
    }
    if (settings.hosting) {
        int got;
        while ((got = socket.Receive(packet, sizeof(packet), from)) >= 0) {
            if (TakeStun(packet, got, from) || got < 5 || memcmp(packet, kMagic, 4)) {
                continue;
            }
            Reader in(packet, static_cast<size_t>(got));
            Link *link = LinkFrom(from);
            if (packet[4] == kHello) {
                const uint16_t protocol = in.U16();
                const std::string game = in.Text();
                const uint32_t theirs = in.U32();
                const std::string version = in.Text();
                const std::string name = in.Text();
                const int theirPeople = std::clamp<int>(in.U8(), 1, kMostSeats);
                const uint32_t theirTicket = in.U32();
                const int theirDelay = std::clamp<int>(in.U8(), 0, kMostAhead);
                const int theirRunAhead = in.U8();
                const int theirFlags = in.U8(); // (1: Early frame; 2, 8: widescreen, of a copy from before; 4: One frame less; 16: widescreen)
                const bool theirLobby = in.ok && in.end - in.at >= 5 && in.U8(); // (ArcadeRecomp: Netplay::Hello)
                const uint32_t theirWho = theirLobby ? in.U32() : 0;
                // (in a match of two, one at each machine, whatever the other machine's People at this machine says)
                const int bringing = needed > 2 ? theirPeople : 1;
                std::string why;
                if (protocol == kProtocol && version != RECOMP_VERSION) {
                    why = "The other player has version " + version + " and this one " RECOMP_VERSION ": both need the same version.";
                } else if (protocol != kProtocol) {
                    why = "The two copies of the game are different versions: update both.";
                } else if (game != PlayedId()) {
                    why = "The other player started " + game + ", this side " + PlayedId() + ".";
                } else if (theirs != build) {
                    why = "The two sides are not the same: both players need the same version of the launcher and the same copy of the game.";
                } else if (!in.ok) {
                    continue;
                } else if (!link && std::any_of(links.begin(), links.end(), [&](const Link &l) {
                               return (theirTicket && l.ticket == theirTicket) || (theirWho && l.who == theirWho);
                           })) {
                    continue; // (one who came already, by another of their addresses: their LAN's, the internet's, the relay's)
                } else if (!link && settings.newer && needed > 2 && !theirLobby) { // (ArcadeRecomp)
                    why = "This match is for more than two players. Get the newest version of the launcher to join it.";
                } else if (!link && Wanted() == 0 && !settings.lobby) {
                    why = needed > 2 ? "That match is full." : "Someone has joined that match already.";
                } else if (!link && bringing > Wanted() && Wanted() > 0) {
                    why = "That match has room for one more player, and this machine has two (People at this machine, on the Online page).";
                }
                if (why.empty() && !link) { // (ArcadeRecomp: the host is asked first)
                    const int answer = arcaderecomp::Admit(name, Key(from), theirWho ? theirWho : theirTicket ? theirTicket | 1ull << 32 : 0,
                                                           Wanted() >= bringing);
                    const auto caller = std::find_if(callers.begin(), callers.end(), [&](const Caller &c) { return c.address == from; });
                    if (answer == 0) {
                        // (at the door: they are told so now and then, and wait on)
                        Caller &c = caller == callers.end() ? callers.emplace_back(Caller{from}) : *caller;
                        c.heard = now;
                        if (now - c.told > 500) {
                            Writer waits(kAsked);
                            waits.U8(Wanted() >= bringing ? 1 : 2);
                            SendTo(from, waits.out);
                            c.told = now;
                        }
                        continue;
                    }
                    if (caller != callers.end()) {
                        callers.erase(caller);
                    }
                    if (answer < 0) {
                        why = answer == -2   ? "This match is only for people the host has played with before."
                              : answer == -3 ? "The host removed you. You can ask again in a minute."
                                             : "The host did not let you in.";
                        GiveBack(theirTicket);
                    }
                }
                if (!why.empty()) {
                    Writer refuse(kRefuse);
                    refuse.Text(why);
                    socket.Send(from, refuse.out.data(), refuse.out.size());
                    fprintf(stderr, "online: turned away a player: %s\n", why.c_str());
                    continue;
                }
                if (!link) {
                    if (links.empty()) {
                        if (settings.solo) {
                            // (the player's own game until now: the match from the board's reset, with the match's features)
                            port.MatchComing();
                            Settle(true, {});
                        }
                        // (widescreen only when every machine has it on: it changes where the fighters can go in some
                        // games, and both must see the same. A match of more than two is welcomed before all have come: 4:3)
                        // (the setting as it was before, put back for a match after one that turned it off: Port::Again)
                        widescreenOff = settings.widescreen && (!(theirFlags & 16) || needed > 2);
                        if (settings.widescreen) {
                            SetFeatureForNow("widescreen", widescreenOff ? 0 : settings.widescreen);
                        }
                        if (widescreenOff) {
                            fprintf(stderr, "online: widescreen off for the match: %s\n", needed > 2 ? "a match of more than two" : "the other player has it off");
                        }
                        Welcome(port);
                    }
                    links.emplace_back();
                    link = &links.back();
                    link->address = from;
                    link->madeAt = NowMs();
                    link->name = name;
                    link->people = bringing;
                    link->ticket = theirTicket;
                    link->who = theirWho;
                    std::erase_if(removed, [&](const Caller &c) { return c.address == from; });
                    if (theirTicket) {
                        tickets[theirTicket] = kCame;
                    }
                    if (needed > 2) {
                        fprintf(stderr, "online: %s is here (%d of %d players)\n", name.empty() ? "a player" : Printable(name, kNameMost).c_str(),
                                needed - Wanted(), needed);
                    } else {
                        fprintf(stderr, "online: the other player is here\n");
                    }
                    SayWaiting();
                }
                link->lastHeard = now;
                link->delay = theirDelay;
                link->runAhead = theirRunAhead;
                link->early = theirFlags & 1;
                link->oneLess = (theirFlags >> 2) & 1;
                if (link->chunksHad == 0) {
                    SendTo(link->address, greeting);
                    link->greeted = now;
                }
            } else if (link && packet[4] == kPieceAck) {
                link->chunksHad = std::max(link->chunksHad, in.U32());
                link->lastHeard = now;
            } else if (link && packet[4] == kBye) {
                // (they left before it began)
                fprintf(stderr, "online: %s left before the match began\n", link->name.empty() ? "a player" : Printable(link->name, kNameMost).c_str());
                if (link->ticket) {
                    gone.push_back(link->ticket);
                    tickets[link->ticket] = kWent;
                }
                links.erase(links.begin() + (link - links.data()));
                SayWaiting();
            } else if (!link && settings.lobby && packet[4] == kPieceAck) {
                // (ArcadeRecomp: one who was in the lobby, and did not hear that they no longer are)
                const auto out = std::find_if(removed.begin(), removed.end(), [&](const Caller &c) { return c.address == from; });
                if (out != removed.end()) {
                    Refuse(from, kRemoved);
                } else {
                    SendTo(from, Writer(kAgain).out);
                }
            } else if (!link && packet[4] == kBye) {
                std::erase_if(callers, [&](const Caller &c) { return c.address == from; });
                arcaderecomp::AskerLeft(Key(from));
            }
        }
        std::erase_if(callers, [&](const Caller &c) { return now - c.heard > 5000; });
        // (those who went quiet before it began: waited for again, and the game, if it is played meanwhile, goes on
        // when nobody is left)
        for (auto it = links.begin(); it != links.end();) {
            if (now - it->lastHeard > 5000) {
                fprintf(stderr, "online: %s went quiet before the match began\n",
                        needed > 2 ? (it->name.empty() ? "a player" : Printable(it->name, kNameMost).c_str()) : "the other player");
                if (it->ticket) {
                    gone.push_back(it->ticket);
                    tickets[it->ticket] = kWent;
                }
                it = links.erase(it);
                SayWaiting();
            } else {
                ++it;
            }
        }
        // (and those who joined by the code but never came, in 30 seconds: the service has room for others again)
        for (auto &[number, seen] : tickets) {
            if (seen < kCame && now - seen > 30000) {
                gone.push_back(number);
                seen = kWent;
            }
        }
        // Everyone here, with the whole of the state: the match begins, each joining machine told which it is and
        // who plays where
        const bool go = Complete() && (!settings.lobby || startAsked);
        startAsked = false; // (ArcadeRecomp: a wish to start that came too early is forgotten)
        if (go) {
            begun = true;
            for (const Caller &c : callers) {
                Refuse(c.address, "The host started the match without you.", 3);
            }
            callers.clear();
            Assign();
            for (const Link &link : links) {
                delays[link.machine] = link.delay;
                aheads[link.machine] = link.runAhead;
                earlies[link.machine] = link.early;
                lesses[link.machine] = link.oneLess;
            }
            Delays();
            for (Link &link : links) {
                SendTo(link.address, Start(link.machine));
                link.greeted = now;
                link.lastHeard = now;
            }
            intro = intro == Intro::Off ? Intro::Off : Intro::Done; // (nobody more to ask about)
            fprintf(stderr, "online: the match is on: you are %s (%d frame%s of delay; the others' %s)\n", MachinePlayers(*this, local).c_str(),
                    delay, delay == 1 ? "" : "s", OthersDelays(*this).c_str());
            return 1;
        }
        for (Link &link : links) {
            if (link.chunksHad == 0 && now - link.greeted > 250) {
                SendTo(link.address, greeting);
                link.greeted = now;
            }
        }
        // (the state, in pieces: those each hasn't said it has, a window at a time, again until it has them)
        if (now - chunkSent > 40) {
            for (Link &link : links) {
                for (uint32_t n = link.chunksHad; n < chunks && n < link.chunksHad + 32; n++) {
                    Writer piece(kPiece);
                    piece.U32(n);
                    const size_t at = static_cast<size_t>(n) * kChunk;
                    piece.Bytes(state.data() + at, std::min(kChunk, state.size() - at));
                    SendTo(link.address, piece.out);
                }
            }
            chunkSent = now;
        }
        // (those who have it all: how many more the match waits for, now and then, which tells them the host is there)
        if (now - sent > 250) {
            for (const Link &link : links) {
                if (link.chunksHad < chunks) {
                    continue;
                }
                Writer status(kWaiting);
                status.U8(static_cast<uint8_t>(Wanted()));
                // (ArcadeRecomp: and who is here, the host first. A copy without the lobby does not look at it)
                status.U8(1);
                status.U8(settings.lobby ? 1 : 0);
                status.U8(static_cast<uint8_t>(needed));
                status.U8(static_cast<uint8_t>(links.size() + 1));
                status.U8(people > 1 ? 5 : 1);
                status.Text(Printable(settings.name, kNameMost));
                for (const Link &one : links) {
                    status.U8(static_cast<uint8_t>((one.chunksHad >= chunks ? 1 : 0) | (&one == &link ? 2 : 0) | (one.people > 1 ? 4 : 0)));
                    status.Text(Printable(one.name, kNameMost));
                }
                SendTo(link.address, status.out);
            }
            sent = now;
        }
        // (someone joined by the code: packets their way, which open this side's router to their hello)
        Punch(now);
        return 0;
    }
    // Joining: the hello every quarter second to each of the host's addresses until the welcome comes (for 30 seconds)
    if (intro != Intro::Off && intro != Intro::Done) {
        int got;
        while ((got = socket.Receive(packet, sizeof(packet), from)) >= 0) {
            TakeStun(packet, got, from);
        }
        return 0;
    }
    if (!welcomed && now - began > 30000) {
        error = joinCode.empty()
            ? recomp::i18n::TrFormat("The host did not answer. Is it waiting, and can this machine reach it on UDP port {}?", {std::to_string(joinPort)})
            : recomp::i18n::TrFormat("The host of match {} did not answer over UDP. Check that the host is still waiting. Try another host or a reachable UDP address.", {Spaced(joinCode)}) +
                  (strict == 1 ? std::string("\n\n") + recomp::i18n::Tr("This network looks strict: its router gives each place it sends to a port of its own (a symmetric or carrier-grade NAT), so most direct connections can't be made from it. Try another network, such as a phone's hotspot.")
                   : strict == 0 ? std::string("\n\n") + recomp::i18n::Tr("This network looks fine for online play, so the host's network may be the one blocking it.")
                                 : std::string());
        return -1;
    }
    if (welcomed && now - links[0].lastHeard > 10000) {
        error = "Lost the connection to the host.";
        return -1;
    }
    if (now - sent > (welcomed ? 100 : 250)) {
        if (welcomed) {
            // (how many pieces have come, and, once all have, that this machine is ready and still here)
            Writer ack(settings.watching ? kWatchAck : kPieceAck);
            if (settings.watching) ack.Text(watchToken);
            ack.U32(chunksHad);
            if (settings.watching) ack.U32(static_cast<uint32_t>(watchUpTo));
            SendTo(links[0].address, ack.out);
        } else {
            for (const NetAddress &to : candidates) {
                SendTo(to, greeting);
                // (spectating, and no answer yet: from the relay's address too, for a host that hears only its packets)
                if (settings.watching && now - began > kRelayAfter) {
                    socket.SendRelayed(to, greeting.data(), greeting.size());
                }
            }
        }
        sent = now;
    }
    int got;
    while ((got = socket.Receive(packet, sizeof(packet), from)) >= 0) {
        if (TakeStun(packet, got, from) || got < 5 || memcmp(packet, kMagic, 4)) {
            continue;
        }
        if (packet[4] == kPunch) {
            Punched(from);
            continue;
        }
        if (settings.watching && std::none_of(candidates.begin(), candidates.end(), [&](const NetAddress &a) { return a == from; })) continue;
        Reader in(packet, static_cast<size_t>(got));
        if (packet[4] == kRefuse) {
            error = in.Text();
            return -1;
        }
        if (packet[4] == kAsked && !welcomed) { // (ArcadeRecomp: the host is there; they are waited for as long as it says so)
            const int now2 = in.U8();
            if (now2 != asked) {
                fprintf(stderr, "online: %s\n", now2 == 2 ? "the lobby is full: waiting for a place" : "the host is being asked");
            }
            asked = now2;
            began = now;
            waiting = asked == 2 ? "The lobby is full. The host can see that you are waiting" : "The host has been asked to let you in";
            continue;
        }
        if (packet[4] == kAgain && welcomed && from == links[0].address) { // (ArcadeRecomp: Waiting, hosting)
            fprintf(stderr, "online: the lobby changed: coming in again\n");
            welcomed = stateHad = false;
            chunksHad = 0;
            links.clear();
            commanded.clear();
            said.clear();
            began = now;
            sent = 0;
            return 0;
        }
        if (welcomed && from == links[0].address && packet[4] == kBye) { // (ArcadeRecomp: they do not wait for nothing)
            error = "The host closed the lobby.";
            return -1;
        }
        if (welcomed && from == links[0].address) {
            links[0].lastHeard = now;
            if (packet[4] == kPiece && !stateHad) {
                const uint32_t n = in.U32();
                const size_t size = in.U16();
                const size_t at = static_cast<size_t>(n) * kChunk;
                if (n < chunks && in.Has(size) && at + size <= state.size()) {
                    memcpy(state.data() + at, in.at, size);
                    had[n] = true;
                    while (chunksHad < chunks && had[chunksHad]) {
                        chunksHad++;
                    }
                }
                if (chunksHad == chunks) {
                    // (all here: the host's game, as this side's)
                    std::vector<uint8_t> raw(stateSize);
                    uLongf size = static_cast<uLongf>(stateSize);
                    if (uncompress(raw.data(), &size, state.data(), static_cast<uLong>(state.size())) != Z_OK || size != stateSize) {
                        error = "The host's game did not come whole.";
                        return -1;
                    }
                    // (the host's program's words first: where this side's set differs, the host's are taken in)
                    Reader program(raw.data(), raw.size(), 0);
                    std::vector<std::pair<uint32_t, std::array<uint8_t, 4>>> words(program.U16());
                    for (auto &[word, bytes] : words) {
                        word = program.U32();
                        for (uint8_t &b : bytes) {
                            b = program.U8();
                        }
                    }
                    if (!program.ok) {
                        error = "The host's game did not come whole.";
                        return -1;
                    }
                    for (const auto &[word, bytes] : words) {
                        if (word + 2 <= port.roms.program.size()) {
                            memcpy(&port.roms.program[word], &bytes[0], 2);
                            memcpy(&port.roms.opcodes[word], &bytes[2], 2);
                        }
                    }
                    raw.erase(raw.begin(), raw.begin() + (program.at - raw.data()));
                    port.PutBackState(raw);
                    stateHad = true;
                    if (settings.watching) {
                        current = watchUpTo = watchStart;
                        fprintf(stderr, "online: spectating from confirmed frame %llu\n", static_cast<unsigned long long>(watchStart));
                        return 1;
                    }
                    sent = 0; // (said at once: the host begins when everyone has it)
                }
            } else if (packet[4] == kWaiting && stateHad) {
                // (the match waits for more: said, with the code to give them)
                const int wanted = in.U8();
                if (in.ok && wanted > 0) {
                    waiting = wanted == 1 ? "Waiting for 1 more player" : "Waiting for " + std::to_string(wanted) + " more players";
                    code = Spaced(joinCode);
                }
                if (in.end - in.at >= 4 && in.U8() == 1) { // (ArcadeRecomp: who is here)
                    const bool starts = in.U8() != 0;
                    const int places = in.U8(), count = in.U8();
                    std::vector<Guest> here;
                    for (int n = 0; in.ok && n < count && n < kMostMachines; n++) {
                        const int flags = in.U8();
                        here.push_back({"", Printable(in.Text(), kNameMost), (flags & 1) != 0, (flags & 2) != 0, flags & 4 ? 2 : 1});
                    }
                    if (in.ok && places >= 2 && places <= static_cast<int>(Machine::kMaxPlayers)) {
                        said = here;
                        placesSaid = places;
                        if (starts && wanted == 0) {
                            waiting = "Waiting for the host to start the match";
                        }
                    }
                }
            } else if (packet[4] == kStart && stateHad) {
                // The match begins: the machines, each one's players and name, and which this is
                const int count = in.U8(), which = in.U8();
                std::array<Seats, kMostMachines> seats{};
                std::array<int, kMostMachines> theirDelays{};
                std::array<int, kMostMachines> theirAheads{};
                theirAheads.fill(-1);
                std::array<int, kMostMachines> theirEarlies{}, theirLesses{};
                theirEarlies.fill(-1);
                theirLesses.fill(-1);
                bool taken[Machine::kMaxPlayers] = {};
                bool sense = count >= 2 && count <= kMostMachines && which >= 1 && which < count;
                for (int m = 0; sense && m < count; m++) {
                    seats[m].people = in.U8();
                    sense = seats[m].people >= 1 && seats[m].people <= kMostSeats;
                    for (int person = 0; sense && person < seats[m].people; person++) {
                        const int player = in.U8();
                        sense = player < needed && !taken[player];
                        if (sense) {
                            seats[m].players[person] = player;
                            taken[player] = true;
                        }
                    }
                    seats[m].name = in.Text();
                    theirDelays[m] = in.U8();
                    sense = sense && theirDelays[m] <= kMostAhead;
                    const int ahead = in.U8();
                    theirAheads[m] = ahead == 255 ? -1 : ahead;
                    const int early = in.U8();
                    theirEarlies[m] = early == 255 ? -1 : early & 1;
                    theirLesses[m] = early == 255 ? -1 : (early >> 1) & 1;
                }
                if (!sense || !in.ok || std::count(std::begin(taken), std::end(taken), true) != needed) {
                    error = "The host's start did not make sense.";
                    return -1;
                }
                machines = count;
                local = which;
                roster = seats;
                delays = theirDelays;
                aheads = theirAheads;
                earlies = theirEarlies;
                lesses = theirLesses;
                Delays();
                code.clear();
                begun = true;
                links[0].lastHeard = now;
                fprintf(stderr, "online: the match is on: you are %s (%d frame%s of delay; the others' %s)\n", MachinePlayers(*this, local).c_str(),
                        delay, delay == 1 ? "" : "s", OthersDelays(*this).c_str());
                return 1;
            }
            continue;
        }
        if (packet[4] != kWelcome || welcomed) {
            continue;
        }
        links.assign(1, Link{});
        links[0].madeAt = NowMs();
        links[0].address = from;
        links[0].lastHeard = now;
        if (in.U16() != kProtocol) {
            error = "The two copies of the game are different versions: update both.";
            return -1;
        }
        const int hostDelay = in.U8(); // (the host's own: each machine's is its own, the start says them all)
        StartAt(settings.delay);
        delays[0] = std::clamp(hostDelay, 0, kMostAhead);
        const size_t words = in.U16();
        if (!in.Has(words) || words != sizeof(port.machine->eeprom.words)) {
            error = "The host's welcome did not make sense.";
            return -1;
        }
        memcpy(port.machine->eeprom.words, in.at, words); // (the host's board settings, for this match only)
        in.at += words;
        std::map<std::string, int> host;
        const std::string features = in.Text();
        for (size_t at = 0; at < features.size();) {
            const size_t comma = std::min(features.find(',', at), features.size());
            const std::string item = features.substr(at, comma - at);
            const size_t eq = item.find('=');
            if (eq != std::string::npos) {
                host[item.substr(0, eq)] = atoi(item.c_str() + eq + 1);
            }
            at = comma + 1;
        }
        // (this player's own fighters for player 2's side of the modes played online, as they had them: sent as this
        // side's first event, after the host's pages are taken)
        std::string mine;
        for (const char *row : {"court_two", "team_2_1", "team_2_2", "team_2_3"}) {
            if (HasFeature(row)) {
                mine += (mine.empty() ? "" : ",") + std::string(row) + "=" + std::to_string(FeatureSetting(row));
            }
        }
        // (widescreen on here and off in the host's: the match is 4:3, as one of them has it)
        widescreenOff = settings.widescreen && !host.count("widescreen");
        Settle(false, host);
        Command("hello," + mine); // ("hello": not said on the screen, Port::HearEvents)
        stateSize = in.U32();
        state.assign(in.U32(), 0);
        if (!in.ok || stateSize == 0 || state.empty() || state.size() > (16u << 20)) {
            error = "The host's welcome did not make sense.";
            return -1;
        }
        hostIn = (in.U8() & 1) != 0;
        // (the host's set: where this side's is another region's, the match is played as the host's)
        const std::string hostSet = in.Text();
        links[0].name = in.Text();
        needed = in.U8(); // (the players the match is for: the host's choice)
        watchStart = in.U32();
        const int count = in.U8();
        bool rosterOk = settings.watching ? count >= 2 && count <= kMostMachines : count == 0;
        std::array<bool, 4> assigned{};
        int total = 0;
        for (int m = 0; m < count && m < kMostMachines; ++m) {
            Seats seats;
            seats.people = in.U8();
            if (seats.people < 1 || seats.people > kMostSeats) { rosterOk = false; break; }
            for (int person = 0; person < seats.people; ++person) {
                const int player = in.U8();
                if (player >= needed || player >= 4 || assigned[player]) { rosterOk = false; break; }
                assigned[player] = true;
                seats.players[person] = player;
                total++;
            }
            seats.name = in.Text();
            roster[m] = seats;
        }
        std::array<uint32_t, FirstTo::kSaved> saved{};
        for (auto &value : saved) value = in.U32();
        if (settings.watching) {
            machines = count;
            current = watchUpTo = watchStart;
            rosterOk = rosterOk && total == needed;
            set.Load(saved);
        }
        if (!in.ok || !rosterOk || needed != MatchPlayers()) {
            error = "The host's welcome did not make sense.";
            return -1;
        }
        if (hostSet != SetName(port)) {
            fprintf(stderr, "online: playing the host's set, %s\n", hostSet.c_str());
        }
        chunks = static_cast<uint32_t>((state.size() + kChunk - 1) / kChunk);
        had.assign(chunks, false);
        welcomed = true;
        sent = 0; // (the first ack at once)
    }
    return 0;
}

std::string Netplay::MachineName(int machine) const {
    if (machine < 0 || machine >= machines) {
        return "";
    }
    return Printable(!settings.watching && machine == local ? settings.name : roster[machine].name, kNameMost);
}

std::string Netplay::OwnName() const {
    return Printable(settings.name, kNameMost);
}

std::string Netplay::Name(int player) const {
    return MachineName(MachineOf(player));
}

// A line of the chat, to each link but the one it came from, by the link's own count; hosting, to each spectator too
// (but the one who said it)
void Netplay::Queue(int from, const std::string &text, const Link *exceptLink, const Viewer *exceptViewer, const std::string &name) {
    for (Link &link : links) {
        if (&link != exceptLink) {
            link.unheard.push_back({link.said++, from, text, name});
        }
    }
    if (settings.hosting && viewersHear) {
        for (Viewer &viewer : viewers) {
            if (&viewer != exceptViewer) {
                viewer.unheard.push_back({viewer.said++, from, text, name});
            }
        }
    }
    SendChat(0);
}

// A spectator's line, as the screen says it: under its name, marked as a spectator's
void Netplay::HearSpectator(const std::string &name, const std::string &text) {
    const std::string who = Printable(name, kNameMost);
    heard.push_back({-1, (who.empty() ? "Spectator" : who + " (spectator)") + ": " + text});
}

void Netplay::Say(const std::string &text) {
    const std::string line = Printable(text, kChatMost);
    if (!line.empty()) {
        // (a spectator's goes to the host, which passes it on to the players and the other spectators)
        Queue(settings.watching ? kSpectator : local, line, nullptr, nullptr, settings.watching ? settings.name : "");
    }
}

std::vector<std::pair<int, std::string>> Netplay::TakeHeard() {
    std::vector<std::pair<int, std::string>> taken;
    taken.swap(heard);
    return taken;
}

// The lines each link hasn't said it has, in order, now and then until it has (a line is a packet: what the chat
// sends is small beside the controls, sent every frame)
void Netplay::SendChat(uint64_t now) {
    const auto send = [&](const NetAddress &to, const std::deque<Line> &unheard, uint64_t &saidAt) {
        if (unheard.empty() || now - saidAt < 250) {
            return;
        }
        for (const Line &line : unheard) {
            Writer out(kChat);
            out.U32(line.number);
            out.U8(static_cast<uint8_t>(line.from));
            out.Text(line.text);
            if (line.from == kSpectator) {
                out.Text(line.name);
            }
            SendTo(to, out.out);
        }
        saidAt = NowMs();
    };
    for (Link &link : links) {
        send(link.address, link.unheard, link.saidAt);
    }
    for (Viewer &viewer : viewers) {
        send(viewer.address, viewer.unheard, viewer.saidAt);
    }
}

int Netplay::LinkPing(const Link &link) const {
    return std::max(0, static_cast<int>(std::lround(link.ping - 1000.0 / Machine::kFramesPerSecond)));
}

int Netplay::Ping() const {
    int most = 0;
    for (const Link &link : links) {
        most = std::max(most, LinkPing(link) + (settings.hosting ? 0 : link.farthest));
    }
    return most;
}

bool Netplay::Relayed() const {
    const uint64_t now = NowMs();
    for (const Link &link : links) {
        if (socket.Through(link.address) || socket.HeardThrough(link.address) || (link.relayHeard && now - link.relayHeard < 5000)) {
            return true;
        }
    }
    return false;
}

int Netplay::DirectRtt(int machine) const {
    for (const Link &link : links) {
        if (link.machine == machine) return static_cast<int>(std::lround(link.ping));
    }
    return -1;
}

int Netplay::Jitter() const {
    double most = 0;
    for (const Link &link : links) {
        most = std::max(most, link.jitter);
    }
    return static_cast<int>(std::lround(most));
}

void Netplay::RollbackSecond(uint64_t now) {
    const uint64_t second = now / 1000;
    if (second == rollbackSecond) return;
    // (the second just over is the last whole one; a second or more with none in between: none)
    rollbackLastCount = second == rollbackSecond + 1 ? rollbackCount : 0;
    rollbackLastMost = second == rollbackSecond + 1 ? rollbackMost : 0;
    rollbackSecond = second;
    rollbackCount = rollbackMost = 0;
}

void Netplay::Rollbacks(int &count, int &most) {
    RollbackSecond(NowMs());
    count = rollbackLastCount;
    most = rollbackLastMost;
}

uint64_t Netplay::Silent() const {
    const uint64_t now = NowMs();
    uint64_t most = 0;
    for (const Link &link : links) {
        most = std::max(most, now - link.lastHeard);
    }
    return most;
}

bool Netplay::Connect(Port &port, std::string &error) {
    if (!Begin(port, error)) {
        return false;
    }
    int state;
    while ((state = Waiting(port, error)) == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return state > 0;
}

bool Netplay::Arrived(uint64_t at, uint16_t *players) { // (ArcadeRecomp: see netplay.h)
    if (!ended.empty() || settings.watching) return false;
    SendInputs(NowMs());
    if (at >= std::min(Slowest(), upTo[local])) return false;
    const Layout &seats = SeatsAt(at);
    for (int machine = 0; machine < machines; machine++) {
        for (int person = 0; person < roster[machine].people; person++) {
            players[seats[machine][person]] = inputs[machine][at % kInputs][person];
        }
    }
    return true;
}

void Netplay::SendOwn(const uint8_t *data, size_t size, int machine) { // (ArcadeRecomp: see netplay.h)
    if (!ended.empty() || settings.watching) return;
    Writer packet(kOwn);
    packet.out.insert(packet.out.end(), data, data + size);
    for (const Link &link : links) {
        if (machine < 0 || link.machine == machine) SendTo(link.address, packet.out);
    }
}

uint64_t Netplay::Slowest() const {
    uint64_t least = UINT64_MAX;
    for (int machine = 0; machine < machines; machine++) {
        if (machine != local) {
            least = std::min(least, upTo[machine]);
        }
    }
    return least;
}

void Netplay::SendInputs(uint64_t now) {
    if (settings.watching) return;
    // Ready can poll repeatedly while a frame is stalled. Send any new relay data or acknowledgements
    // immediately. When all streams and the frame stand still, retry after roughly two board ticks.
    if (controlsSentFrame == current && controlsSentUpTo == upTo && now - controlsSentAt < 32) return;
    controlsSentAt = now;
    controlsSentFrame = current;
    controlsSentUpTo = upTo;
    for (Link &link : links) {
        SendInputs(link);
    }
}

// What a frame says to a link: the frame this machine is on; the controls the link hasn't said it has, this machine's
// and (hosting) the other joining machines', each machine's from where the link has them; how far this machine has
// each machine's; how far ahead of the link it is; its last hash; the times for the ping; and (hosting) the longest
// ping of the other joining machines to it
void Netplay::SendInputs(Link &link) {
    Writer out(kControls);
    out.U32(static_cast<uint32_t>(current));
    const auto first = [&](int machine) {
        return std::max<uint64_t>(link.has[machine], upTo[machine] > 64 ? upTo[machine] - 64 : 0);
    };
    int carried[kMostMachines], count = 0;
    for (int machine = 0; machine < machines; machine++) {
        if (machine != link.machine && (settings.hosting || machine == local) && first(machine) < upTo[machine]) {
            carried[count++] = machine;
        }
    }
    out.U8(static_cast<uint8_t>(count));
    for (int i = 0; i < count; i++) {
        const int machine = carried[i];
        const uint64_t from = first(machine);
        out.U8(static_cast<uint8_t>(machine));
        out.U32(static_cast<uint32_t>(from));
        uint64_t to = from;
        size_t bytes = 0;
        while (to < upTo[machine] && to - from < 64) {
            const auto event = events[machine].find(to);
            const size_t size = 2 * roster[machine].people +
                (event == events[machine].end() ? 0 : 6 + event->second.size());
            if (bytes + size > 1200) break;
            bytes += size;
            ++to;
        }
        out.U8(static_cast<uint8_t>(to - from));
        for (uint64_t at = from; at < to; at++) {
            for (int person = 0; person < roster[machine].people; person++) {
                out.U16(inputs[machine][at % kInputs][person]);
            }
        }
        auto event = events[machine].lower_bound(from);
        const auto end = events[machine].lower_bound(to);
        out.U8(static_cast<uint8_t>(std::distance(event, end)));
        for (; event != end; ++event) {
            out.U32(static_cast<uint32_t>(event->first));
            out.Text(event->second);
        }
    }
    out.U8(static_cast<uint8_t>(machines));
    for (int machine = 0; machine < machines; machine++) {
        out.U32(static_cast<uint32_t>(upTo[machine]));
    }
    out.U16(static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::clamp(link.ahead, -100.0, 100.0) * 100))));
    out.U32(static_cast<uint32_t>(lastHashFrame));
    out.U32(lastHash);
    const uint64_t now = NowMs();
    out.U32(static_cast<uint32_t>(now));
    out.U32(link.echo);
    out.U32(static_cast<uint32_t>(link.echoAt ? now - link.echoAt : 0));
    int farthest = 0;
    for (const Link &other : links) {
        if (settings.hosting && &other != &link) {
            farthest = std::max(farthest, LinkPing(other));
        }
    }
    out.U16(static_cast<uint16_t>(std::min(farthest, 65535)));
    out.U8(static_cast<uint8_t>(std::min<size_t>(settings.hosting ? viewers.size() : 0, 255))); // (hosting: the spectators)
    SendTo(link.address, out.out);
}

// The match over on this machine: why, whether it is a failure, and the link that said so (nullptr: this machine
// found it). The host tells the other joining machines: a desync's reason as theirs too, or that a machine went,
// which they come back from (`lost`) to the host, which waits for everyone again
void Netplay::End(const std::string &why, bool failure, const Link *from) {
    if (!ended.empty()) {
        return; // (the first reason is the one: a desync is followed by a goodbye)
    }
    ended = why;
    failed = failure;
    if (settings.hosting && !links.empty()) {
        // (a desync goes to the others as theirs; a machine gone, as the end they come back from; three times, as a
        // goodbye goes)
        Writer tell(failure && !lost ? kRefuse : kOver);
        tell.Text(why);
        for (int n = 0; n < 3; n++) {
            SendAll(tell.out, from);
        }
        Pump();
    }
}

void Netplay::Take(Link &link, const uint8_t *data, size_t size) {
    Reader in(data, size);
    const uint64_t now = NowMs();
    if (settings.watching && data[4] == kWatchControls) {
        const std::string token = in.Text();
        const uint64_t first = in.U32();
        const unsigned count = in.U8();
        std::vector<WatchInput> frames(count);
        for (auto &f : frames) {
            for (auto &value : f.players) value = in.U16();
            f.hash = in.U32();
        }
        if (!in.ok || token != watchToken || first > watchUpTo || first + count > current + kWatchFrames) return;
        for (uint64_t at = watchUpTo; at < first + count; ++at) watchInputs[at % kWatchFrames] = frames[at - first];
        watchUpTo = std::max(watchUpTo, first + count);
        link.lastHeard = now;
        return;
    }
    if (settings.watching && data[4] != kBye && data[4] != kRefuse && data[4] != kChat && data[4] != kChatAck) return;
    switch (data[4]) {
    case kSetDone: {
        const int target = in.U8(), first = in.U8(), second = in.U8();
        const bool ready = in.U8() != 0;
        if (in.ok && size == 9 && target == set.Target() &&
            ((first == target && second < target) || (second == target && first < target))) {
            // UDP can deliver the host's pre-consensus score after its ready score. Agreement is
            // monotonic for that exact result; a different result must establish its own agreement.
            const bool alreadyReady = link.setReady && link.setTarget == target &&
                link.setScore == std::array<int, 2>{first, second};
            link.setTarget = target;
            link.setScore = {first, second};
            link.setReady = !settings.hosting && (ready || alreadyReady);
            link.lastHeard = now;
        }
        return;
    }
    case kBye:
        if (!settings.watching && ended.empty() && set.Winner() >= 0 && SetAgrees()) {
            FinishSet();
            return;
        }
        // (two machines: the other player; more: who it was)
        if (ended.empty()) {
            left = true;
            End(settings.watching ? "The match ended." : machines <= 2 ? "The other player left."
                : link.name.empty() ? (settings.hosting ? "A player left." : "The host left.")
                                    : Printable(link.name, kNameMost) + " left.",
                false, &link);
        }
        return;
    case kRefuse: {
        // (a desync, said by the machine that found it)
        const std::string why = in.Text();
        End(why, true, &link);
        return;
    }
    case kOver:
        // (from the host: another machine went; this one goes to the host again, which waits for everyone again)
        if (!settings.hosting && ended.empty()) {
            ended = in.Text();
            lost = true;
        }
        return;
    case kChat: {
        // (the next line, or one again that is already here: either way, how many have come is said back. From the
        // host, the machine that said it; the host passes a joining machine's on to the others)
        // A spectator's line (from the host: kSpectator, and its name) is not passed on again: the host has done it
        const uint32_t n = in.U32();
        const int from = in.U8();
        const std::string text = Printable(in.Text(), kChatMost);
        const std::string name = from == kSpectator ? in.Text() : std::string();
        if (in.ok && n == link.heardUpTo) {
            link.heardUpTo++;
            const int machine = settings.hosting ? link.machine : from;
            if (!settings.hosting && from == kSpectator) {
                if (!text.empty() && viewersSpeak) HearSpectator(name, text);
            } else if (!text.empty() && machine >= 0 && machine < machines && (settings.watching || machine != local)) {
                heard.push_back({machine, text});
                if (settings.hosting) {
                    Queue(machine, text, &link);
                }
            }
        }
        Writer ack(kChatAck);
        ack.U32(link.heardUpTo);
        SendTo(link.address, ack.out);
        return;
    }
    case kChatAck: {
        const uint32_t upToLine = in.U32();
        while (in.ok && !link.unheard.empty() && link.unheard.front().number < upToLine) {
            link.unheard.pop_front();
        }
        return;
    }
    case kRelay: link.relayHeard = NowMs(); return;
    case kOwn: // (ArcadeRecomp)
        if (own.size() < 4096) own.push_back({link.machine, std::vector<uint8_t>(data + 5, data + size)});
        link.started = true;
        link.lastHeard = now;
        return;
    case kControls: break;
    default: return;
    }
    const uint64_t frame = in.U32();
    const unsigned count = in.U8();
    if (count > kMostMachines) {
        return;
    }
    struct Block {
        int machine = 0;
        uint64_t first = 0;
        unsigned count = 0;
        Controls inputs[256];
        std::vector<std::pair<uint64_t, std::string>> events;
    } blocks[kMostMachines];
    for (unsigned b = 0; b < count; b++) {
        Block &block = blocks[b];
        block.machine = in.U8();
        block.first = in.U32();
        block.count = in.U8();
        // (a machine of the match's but this one; from a joining machine, its own only)
        if (block.machine >= machines || block.machine == local || (settings.hosting && block.machine != link.machine)) {
            return;
        }
        for (unsigned n = 0; n < block.count; n++) {
            block.inputs[n] = {};
            for (int person = 0; person < roster[block.machine].people; person++) {
                block.inputs[n][person] = in.U16();
            }
        }
        const unsigned eventCount = in.U8();
        for (unsigned n = 0; n < eventCount; ++n) {
            const uint64_t at = in.U32();
            const std::string text = in.Text();
            if (at < block.first || at >= block.first + block.count || text.size() > 512) return;
            // (a match of more than two has no events but the host's seat changes)
            // (ArcadeRecomp: and the sums of the games' memories, which each machine says)
            if (needed != 2 && (block.machine != 0 || text.rfind("seats=", 0) != 0) && text.rfind("sum=", 0) != 0) return;
            block.events.push_back({at, text});
        }
    }
    const unsigned acks = in.U8();
    std::array<uint64_t, kMostMachines> has{};
    for (unsigned machine = 0; machine < acks; machine++) {
        const uint64_t upToFrame = in.U32();
        if (machine < kMostMachines) {
            has[machine] = upToFrame;
        }
    }
    const double theirs = static_cast<int16_t>(in.U16()) / 100.0;
    const uint64_t hashFrame = in.U32();
    const uint32_t hash = in.U32();
    const uint32_t sentAt = in.U32(), echoed = in.U32(), held = in.U32();
    const int farthest = in.U16();
    const int spectators = in.U8();
    if (!in.ok) {
        return;
    }
    link.started = true;
    link.lastHeard = now;
    // An older datagram may still carry missing controls. Only a newer timing sample should steer the clock.
    // The sender's millisecond clock wraps at 32 bits. Packets with the same tick carry equivalent timing.
    const bool freshTiming = !link.echoAt || (sentAt != link.echo && static_cast<uint32_t>(sentAt - link.echo) < 0x80000000u);
    link.frame = std::max(link.frame, frame);
    for (int machine = 0; machine < machines && machine < static_cast<int>(acks); machine++) {
        link.has[machine] = std::max(link.has[machine], has[machine]);
    }
    for (unsigned b = 0; b < count; b++) {
        const Block &block = blocks[b];
        uint64_t &known = upTo[block.machine];
        // A later block cannot silently skip missing input/events; cumulative retransmission repairs the gap.
        if (block.first > known) continue;
        for (const auto &[at, text] : block.events) {
            if (at >= confirmed && at < confirmed + kInputs && !events[block.machine].count(at)) {
                events[block.machine][at] = text;
                NoteSeats(block.machine, at, text);
                eventNotices.push_back({block.machine, text});
                watchModeChanged = true;
                if (at <= current) eventFrom = std::min(eventFrom, at);
            }
        }
        for (uint64_t at = known; at < block.first + block.count; at++) {
            if (at >= block.first && at < confirmed + kInputs) {
                inputs[block.machine][at % kInputs] = block.inputs[at - block.first];
                known = at + 1;
            }
        }
    }
    if (hashFrame) {
        link.hashes[hashFrame] = hash;
    }
    if (!freshTiming) return;
    link.theirAhead = theirs;
    link.echo = sentAt;
    link.echoAt = now;
    if (echoed) {
        const double rtt = static_cast<double>(static_cast<uint32_t>(static_cast<uint32_t>(now) - echoed - held));
        if (rtt < 10000) {
            if (link.ping >= 0) link.jitter = link.jitter * 0.9 + std::abs(rtt - link.ping) * 0.1;
            link.ping = link.ping >= 0 ? link.ping * 0.9 + rtt * 0.1 : rtt;
        }
    }
    if (!settings.hosting) {
        link.farthest = farthest;
        spectatorsSaid = spectators;
    }
}

void Netplay::Pump() {
    const uint64_t now = NowMs();
    while (!late.empty() && late.front().due <= now) {
        socket.Send(late.front().to, late.front().data.data(), late.front().data.size());
        late.pop_front();
    }
}

bool Netplay::Ready(uint64_t frame) {
    if (settings.hosting && ended.empty() && !links.empty() && arcaderecomp::KickAsked()) { // (ArcadeRecomp)
        End("The host removed you from the match.", true, nullptr);
        // (the host's own side reads its own words, and it is no failure there)
        ended = links.size() > 1 ? "You removed the other players. The match is over." : "You removed the other player. The match is over.";
        failed = false;
    }
    SendHeld();
    Pump();
    WatchService();
    uint8_t packet[2048];
    NetAddress from;
    int got;
    uint64_t now = NowMs();
    while ((got = socket.Receive(packet, sizeof(packet), from)) >= 0) {
        if (got < 5 || memcmp(packet, kMagic, 4)) {
            continue;
        }
        Link *link = LinkFrom(from);
        // (a relayed match's other side, straight from one of the addresses it told: the direct way found, the link moved
        // there. Only with one other machine, whose told addresses are all its own)
        if (!link && links.size() == 1 && settings.relay != 1 && LinkRelayed(links[0], now) && socket.HeardDirectly(from) &&
            !socket.HeardThrough(from) && std::find(candidates.begin(), candidates.end(), from) != candidates.end()) {
            links[0].address = from;
            link = &links[0];
        }
        if (!link) {
            if (settings.hosting && settings.spectators &&
                (packet[4] == kWatchHello || packet[4] == kWatchAck || packet[4] == kBye || packet[4] == kChat ||
                 packet[4] == kChatAck)) {
                WatchPacket(packet, static_cast<size_t>(got), from);
                continue;
            }
            if (settings.hosting && packet[4] == kHello) {
                // (someone else, now the match is on)
                Writer refuse(kRefuse);
                refuse.Text(settings.lobby ? "The match has started without you." : machines > 2 ? "That match is full." : "Someone has joined that match already.");
                socket.Send(from, refuse.out.data(), refuse.out.size());
            }
            continue;
        }
        if (packet[4] == kPieceAck) {
            link->lastHeard = NowMs(); // (the start not there yet: sent again below)
            continue;
        }
        Take(*link, packet, static_cast<size_t>(got));
    }
    now = NowMs(); // (after what came, each heard at its own time)
    // (each machine reached through this side's relay: told so every 2 seconds, so its RELAY tag shows too)
    for (Link &link : links) {
        if ((socket.Through(link.address) || socket.HeardThrough(link.address)) && now - link.relayNoted >= 2000) {
            SendTo(link.address, Writer(kRelay).out);
            link.relayNoted = now;
        }
    }
    if (!relaySaid && Relayed()) {
        relaySaid = true;
        fprintf(stderr, "online: the match goes through a relay\n");
    }
    TryDirect(now);
    Report(now);
    // (hosting: the start, again, to those whose controls haven't come since)
    for (Link &link : links) {
        if (settings.hosting && !link.started && now - link.greeted > 100) {
            SendTo(link.address, Start(link.machine));
            link.greeted = now;
        }
    }
    WatchSend();
    Compare();
    SendChat(now);
    if (ended.empty() && set.Winner() >= 0 && !settings.watching) {
        if (!setSent || now - setSent >= 100) {
            Writer done(kSetDone);
            done.U8(static_cast<uint8_t>(set.Target()));
            done.U8(static_cast<uint8_t>(set.Score(0)));
            done.U8(static_cast<uint8_t>(set.Score(1)));
            done.U8(settings.hosting && SetAgrees());
            SendAll(done.out);
            setSent = now;
        }
        for (const Link &link : links) {
            if (link.setTarget == set.Target() &&
                (link.setScore[0] != set.Score(0) || link.setScore[1] != set.Score(1))) {
                End("The games disagree on the final set score.", true, nullptr);
            }
        }
        if (ended.empty() && SetAgrees()) {
            if (!setAgreed) setAgreed = now;
            SendInputs(now);
            if (now - setAgreed >= kSetShownMs) FinishSet();
            return false;
        }
    }
    for (const Link &link : links) {
        if (ended.empty() && now - link.lastHeard > 5000) {
            lost = set.Winner() < 0 && !settings.watching;
            End(machines <= 2                ? "Lost the connection to the other player."
                : !settings.hosting          ? "Lost the connection to the host."
                : link.name.empty()          ? "Lost the connection to a player."
                                             : "Lost the connection to " + Printable(link.name, kNameMost) + ".",
                true, nullptr);
        }
    }
    if (!ended.empty()) {
        return false;
    }
    current = frame;
    if (settings.watching) {
        if (now - watchSent >= 30 && !links.empty()) {
            Writer ack(kWatchAck);
            ack.Text(watchToken);
            ack.U32(chunksHad);
            ack.U32(static_cast<uint32_t>(watchUpTo));
            SendTo(links[0].address, ack.out);
            watchSent = now;
        }
        return frame < watchUpTo;
    }
    // Too far ahead of another machine's controls: wait for them
    if (frame >= Slowest() + kMostAhead) {
        predictionWaits++;
        waits++;
        SendInputs(now);
        return false;
    }
    // Sample the clock once per second of play, as upstream does. Only spend the remaining
    // budget while a peer's latest simulation frame still places it behind us.
    if (frame && frame != waitedAt && (waitTicks || frame % 60 == 0)) {
        double lead = 0;
        for (const Link &link : links) {
            if (link.frame >= frame) continue;
            const double estimate = (link.ahead - link.theirAhead) / 2;
            lead = std::max(lead, std::min(estimate, static_cast<double>(frame - link.frame)));
        }
        const int available = static_cast<int>(std::min(lead, 8.0));
        waitTicks = frame % 60 == 0 ? available : std::min(waitTicks, available);
        if (waitTicks > 0) {
            --waitTicks;
            waitedAt = frame;
            waits++;
            SendInputs(now);
            return false;
        }
    }
    return true;
}

static_assert(Machine::kMaxPlayers == 4, "Netplay::shownWith");

bool Netplay::ShownFrame(uint16_t *players) const {
    if (settings.watching || !shownRan) {
        return false;
    }
    std::copy(shownWith.begin(), shownWith.end(), players);
    return true;
}

void Netplay::Run(Port &port, uint64_t at, bool drawing) {
    Kept &k = kept[at % kKept];
    uint16_t players[Machine::kMaxPlayers] = {};
    const Layout &seats = SeatsAt(at); // (the seats this frame is played with: a change is from its frame on)
    for (int machine = 0; machine < machines; machine++) {
        // (this machine's own; another's, or guessed as the last that came)
        const uint64_t known = upTo[machine];
        k.used[machine] = machine == local || at < known ? inputs[machine][at % kInputs]
                          : known                         ? inputs[machine][(known - 1) % kInputs]
                                                          : Controls{};
        for (int person = 0; person < roster[machine].people; person++) {
            players[seats[machine][person]] = k.used[machine][person];
        }
    }
    // (the host's options of the modes' pages as they were before this frame's events: a rollback runs it with them)
    if (needed == 2) port.OnlineOptionsBefore(at);
    k.fighting = TheGame().fighting && TheGame().fighting();
    port.onlineGameChanged = false;
    for (int machine = 0; needed == 2 && machine < machines; ++machine) {
        const auto event = events[machine].find(at);
        // (with the board's player the machine plays this frame: its own fighters' rows are that side's, Swap sides)
        if (event != events[machine].end()) port.OnlineEvent(machine, seats[machine][0], event->second, at);
    }
    const bool versus = set.Counting() && battle::TwoPeopleNow();
    // (a player's pause for changing things in the menu, Port::onlineSetupLog: the game stands still for both)
    const bool runs = !port.OnlinePausedAt(at);
    k.ran = runs;
    k.changed = port.onlineGameChanged;
    if (runs) {
        port.machine->drawing = drawing;
        port.Step(players);
        port.machine->drawing = true;
    }
    if (drawing) {
        std::copy(std::begin(players), std::end(players), shownWith.begin());
        shownRan = runs;
    }
    if (set.Counting()) {
        k.result = {battle::RoundResultNow(), battle::RoundsToWin(), versus, {battle::RoundsWonNow(0), battle::RoundsWonNow(1)}};
    }
    if ((at + 1) % kHashEvery == 0 || port.hashFile) {
        k.hash = port.StateHash();
    }
}

// (nothing of the frame has been sent, and none is confirmed before the next runs: it is this machine's alone still)
void Netplay::Amend(Port &port, const uint16_t *controls) {
    if (!holding) {
        return;
    }
    for (int person = 0; person < roster[local].people; person++) {
        inputs[local][(current + delay) % kInputs][person] = controls[person];
    }
    if (delay == 0) {
        port.PutBackState(kept[current % kKept].state);
        Run(port, current, true);
    }
}

void Netplay::SendHeld() {
    if (holding) {
        holding = false;
        upTo[local]++;
        SendInputs(NowMs());
    }
}

void Netplay::Frame(Port &port, const uint16_t *controls, bool hold) {
    if (settings.watching) {
        current = port.frame;
        const WatchInput &f = watchInputs[port.frame % kWatchFrames];
        uint16_t players[Machine::kMaxPlayers] = {};
        std::copy(f.players.begin(), f.players.end(), players);
        const bool versus = set.Counting() && battle::TwoPeopleNow(); // (as Run reads it: before the frame)
        port.Step(players);
        if (set.Counting()) {
            // (the viewer's frames are all confirmed ones: the set's score counted as the players count it)
            if (const int won = set.Confirm(port.frame, {battle::RoundResultNow(), battle::RoundsToWin(), versus, {battle::RoundsWonNow(0), battle::RoundsWonNow(1)}}); won >= 0) {
                port.MatchWon(won);
                fprintf(stderr, "online: set %s frame %llu score %d-%d%s\n", set.Format().c_str(),
                        static_cast<unsigned long long>(port.frame + 1), set.Score(0), set.Score(1),
                        set.Winner() >= 0 ? " complete" : "");
            }
        }
        if (f.hash || port.hashFile) {
            const uint32_t hash = port.StateHash();
            if (port.hashFile) fprintf(port.hashFile, "%llu %08x\n", static_cast<unsigned long long>(port.frame + 1), hash);
            if (f.hash && hash != f.hash) { ended = "Spectator playback came apart from the match."; failed = true; }
        }
        return;
    }
    const auto began = std::chrono::steady_clock::now();
    current = port.frame;
    const uint64_t frame = port.frame;
    if (!seatBaseSet) { // (the seats as the match began)
        for (int m = 0; m < kMostMachines; ++m) seatBase[m] = roster[m].players;
        seatBaseSet = true;
    }
    for (int person = 0; person < roster[local].people; person++) {
        inputs[local][(frame + delay) % kInputs][person] = controls[person];
    }
    holding = hold;
    upTo[local] = frame + delay + (hold ? 0 : 1);
    if (needed != 2) {
        // (a match of more than two sends only the host's seat changes: a joining machine's "hello" was queued in the
        // handshake, before the match knew its players, and the others would refuse the packet that carried it)
        std::erase_if(commanded, [](const std::string &text) { return text.rfind("seats=", 0) != 0 && text.rfind("sum=", 0) != 0; });
    }
    if (!commanded.empty()) {
        std::string &line = events[local][frame + delay];
        for (const std::string &text : commanded) {
            line += (line.empty() ? "" : ",") + text;
            eventNotices.push_back({local, text});
        }
        commanded.clear();
        NoteSeats(local, frame + delay, line);
        watchModeChanged = true;
    }
    // How far ahead of each link this machine is: the frame it is on, over what the link said last
    for (Link &link : links) {
        link.ahead = link.ahead * 0.95 + (static_cast<double>(frame) - static_cast<double>(link.frame)) * 0.05;
    }
    SendInputs(NowMs());
    // A wrong guess since the last frame that had every machine's real controls (the first frame where any machine's
    // real ones differ from those it was run with): back to it, and on to here again, unseen and unheard (the sound
    // of those frames has been heard)
    uint64_t wrong = frame;
    for (int machine = 0; machine < machines; machine++) {
        if (machine == local) {
            continue;
        }
        for (uint64_t at = confirmed; at < std::min(upTo[machine], wrong); at++) {
            if (kept[at % kKept].used[machine] != inputs[machine][at % kInputs]) {
                wrong = at;
                break;
            }
        }
    }
    if (eventFrom >= confirmed && eventFrom < frame) wrong = std::min(wrong, eventFrom);
    eventFrom = UINT64_MAX;
    if (wrong < frame) {
        const size_t sound = port.machine->audio.size();
        port.PutBackState(kept[wrong % kKept].state);
        for (uint64_t at = wrong; at < frame; at++) {
            if (at != wrong) {
                port.KeepState(kept[at % kKept].state);
            }
            port.soonShown = at + 2 >= frame; // (ArcadeRecomp: the picture is made from these frames' object lists: Port::LookBeside)
            Run(port, at, false);
            port.soonShown = false;
        }
        port.machine->audio.resize(sound);
        rollbacks++;
        RollbackSecond(NowMs());
        rollbackCount++;
        rollbackMost = std::max(rollbackMost, static_cast<int>(frame - wrong));
        rerun += frame - wrong;
        mostRerun = std::max(mostRerun, static_cast<int>(frame - wrong));
    }
    // The frames that now have every machine's real controls: their hashes, to compare (and to the hash log)
    const uint64_t upToAll = std::min(Slowest(), frame);
    for (uint64_t at = confirmed; at < upToAll; at++) {
        const Kept &k = kept[at % kKept];
        const Layout &seats = SeatsAt(at);
        if (seatChanges.count(at)) {
            // (the people have changed sides: the set's score is theirs no more, and starts again, on every machine
            // at this confirmed frame)
            set.Restart();
            fprintf(stderr, "online: seats changed at frame %llu: the set starts again\n", static_cast<unsigned long long>(at));
            port.MatchSetRestarted(); // (a replay of the set so far ends here)
        }
        if (settings.hosting && settings.spectators) {
            WatchInput &watch = watchInputs[at % kWatchFrames];
            watch = {};
            for (int m = 0; m < machines; ++m)
                for (int person = 0; person < roster[m].people; ++person)
                    watch.players[seats[m][person]] = inputs[m][at % kInputs][person];
            watch.hash = (at + 1) % kHashEvery == 0 ? k.hash : 0;
        }
        const int won = set.Confirm(at, k.result);
        if (won >= 0) {
            port.MatchWon(won); // (the win streak, with the score)
            fprintf(stderr, "online: set %s frame %llu score %d-%d%s\n", set.Format().c_str(),
                    static_cast<unsigned long long>(at + 1), set.Score(0), set.Score(1),
                    set.Winner() >= 0 ? " complete" : "");
        }
        if (!port.opt.movieRecord.empty()) {
            // (--record: what every player held, as the frame had them, for the frames that have the real ones)
            Movie::Pads pads{};
            for (int machine = 0; machine < machines; machine++) {
                for (int person = 0; person < roster[machine].people; person++) {
                    pads[seats[machine][person]] = inputs[machine][at % kInputs][person];
                }
            }
            port.recMovie.RecordConfirmed(at, pads);
        }
        {
            // (match replays: what every player held, for the frames that have the real ones; match_replay.h)
            uint16_t pads[Machine::kMaxPlayers] = {};
            for (int machine = 0; machine < machines; machine++) {
                for (int person = 0; person < roster[machine].people; person++) {
                    pads[seats[machine][person]] = inputs[machine][at % kInputs][person];
                }
            }
            bool eventsAhead = false; // (one known for this frame or later: the features may be that one's already)
            for (int machine = 0; machine < machines; machine++) {
                eventsAhead = eventsAhead || events[machine].lower_bound(at) != events[machine].end();
            }
            port.MatchConfirmed({pads, k.state, k.fighting, k.ran, k.changed, eventsAhead, (at + 1) % kHashEvery == 0, k.hash});
        }
        if (port.hashFile) {
            fprintf(port.hashFile, "%llu %08x\n", static_cast<unsigned long long>(at + 1), k.hash);
        }
        if ((at + 1) % kHashEvery == 0) {
            ourHashes[at + 1] = {k.hash, 0};
            lastHashFrame = at + 1;
            lastHash = k.hash;
        }
    }
    confirmed = upToAll;
    // (the seat changes now confirmed, their frames counted above, become the seats every later frame starts from; one
    // for the frame `confirmed` itself is still to be counted)
    while (!seatChanges.empty() && seatChanges.begin()->first < confirmed) {
        seatBase = seatChanges.begin()->second;
        seatChanges.erase(seatChanges.begin());
    }
    PruneEvents();
    Compare();
    // The frame itself
    port.KeepState(kept[frame % kKept].state);
    WatchCapture(port);
    Run(port, frame, true);
    // (the roster: the seats of the frame just run, for the names, the labels and MachineOf)
    for (int m = 0; m < machines; ++m) roster[m].players = SeatsAt(frame)[m];
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    worst = std::max(worst, took);
    over += took > 1 / Machine::kFramesPerSecond;
    Report();
}

void Netplay::PruneEvents() {
    for (int machine = 0; machine < machines; ++machine) {
        uint64_t before = confirmed;
        // Simulation confirmation does not prove that every recipient got this event. Retain it until
        // each link that needs this stream acknowledges the controls carrying it.
        for (const Link &link : links) {
            if (machine != link.machine && (settings.hosting || machine == local)) before = std::min(before, link.has[machine]);
        }
        auto &stream = events[machine];
        stream.erase(stream.begin(), stream.lower_bound(before));
    }
}

void Netplay::Command(const std::string &text) {
    size_t length = text.size();
    for (const auto &pending : commanded) length += pending.size() + 1;
    // (a match of two: the modes, the picks, the pauses, the host's options and Swap sides; a match of more: the host's seat
    // changes only)
    const bool seats = text.rfind("seats=", 0) == 0;
    if (!text.empty() && length <= 512 && !settings.watching && (seats ? CanSeat() : needed == 2 || text.rfind("sum=", 0) == 0)) {
        commanded.push_back(text);
    }
}

Netplay::Layout Netplay::SeatLayout() const {
    Layout layout{};
    for (int m = 0; m < machines; ++m) layout[m] = roster[m].players;
    return layout;
}

// The change asked for, as an event: "seats=" and each machine's players, a machine's after a '.' ("seats=02.1.3")
void Netplay::Seat(const Layout &layout) {
    std::string text = "seats=";
    for (int m = 0; m < machines; ++m) {
        if (m) text += '.';
        for (int person = 0; person < roster[m].people; ++person) text += static_cast<char>('0' + layout[m][person]);
    }
    Layout check{};
    if (CanSeat() && SeatEvent(text, check) && check != SeatLayout()) Command(text);
}

bool Netplay::SeatEvent(const std::string &text, Layout &layout) const {
    // (an event's line may hold more than one item, after commas; the last seat change in it is the one)
    bool found = false;
    for (size_t place = 0; place <= text.size();) {
        const size_t comma = std::min(text.find(',', place), text.size());
        const std::string item = text.substr(place, comma - place);
        place = comma + 1;
        if (item.rfind("seats=", 0) != 0) continue;
        Layout l{};
        bool taken[Machine::kMaxPlayers] = {};
        int m = 0, person = 0, total = 0;
        bool ok = true;
        for (size_t i = 6; ok && i < item.size(); ++i) {
            const char c = item[i];
            if (c == '.') {
                ok = person == roster[m].people && ++m < machines;
                person = 0;
            } else if (c >= '0' && c < '0' + needed && person < roster[m].people && !taken[c - '0']) {
                taken[c - '0'] = true;
                l[m][person++] = c - '0';
                total++;
            } else {
                ok = false;
            }
        }
        if (ok && m == machines - 1 && person == roster[m].people && total == needed) {
            layout = l;
            found = true;
        }
    }
    return found;
}

// (an event that has come or been made: if it is the host's seat change, from its frame on)
void Netplay::NoteSeats(int machine, uint64_t at, const std::string &text) {
    Layout layout{};
    if (machine == 0 && SeatEvent(text, layout)) seatChanges[at] = layout;
}

const Netplay::Layout &Netplay::SeatsAt(uint64_t at) const {
    const auto after = seatChanges.upper_bound(at);
    return after == seatChanges.begin() ? seatBase : std::prev(after)->second;
}

std::vector<std::pair<int, std::string>> Netplay::TakeEvents() {
    std::vector<std::pair<int, std::string>> out;
    out.swap(eventNotices);
    return out;
}

void Netplay::BeginSet() {
    std::string rules;
    for (const Feature &feature : TheGame().features) {
        if (feature.flags & kFeatureMatch) {
            if (!rules.empty()) rules += ",";
            rules += std::string(feature.name) + "=" + std::to_string(FeatureSetting(feature.name));
        }
    }
    if (!rules.empty()) fprintf(stderr, "online: settled match rules %s\n", rules.c_str());
    {
        // (every feature that is on here, as the match begins: two machines' logs side by side show any that differ)
        std::string on;
        for (const Feature &feature : TheGame().features) {
            if (const int value = FeatureValue(feature.name)) on += (on.empty() ? "" : ",") + std::string(feature.name) + "=" + std::to_string(value);
        }
        fprintf(stderr, "online: features on here: %s\n", on.empty() ? "none" : on.c_str());
    }
    if (settings.watching) { // (a viewer has the host's set as of where it came in: Waiting)
        fprintf(stderr, "online: set format %s, %d-%d\n", set.Format().c_str(),
                set.Score(0), set.Score(1));
        return;
    }
    set.Begin(battle::OnlineSets() ? FeatureSetting("online_first_to") : 0, battle::OnlineSets());
    fprintf(stderr, "online: set format %s\n", set.Format().c_str());
}

bool Netplay::SetAgrees() const {
    if (!set.Target() || set.Winner() < 0 || links.empty()) return false;
    for (const Link &link : links) {
        if (link.setTarget != set.Target() || link.setScore[0] != set.Score(0) || link.setScore[1] != set.Score(1) ||
            (!settings.hosting && !link.setReady)) return false;
    }
    return true;
}

int Netplay::SetClosingIn() const {
    if (!setAgreed || !ended.empty()) return 0;
    const uint64_t gone = NowMs() - setAgreed;
    return gone >= kSetShownMs ? 0 : static_cast<int>((kSetShownMs - gone + 999) / 1000);
}

void Netplay::FinishSet() {
    setFinished = true;
    left = lost = false;
    const std::string winner = needed > 2 ? (set.Winner() == 0 ? "Left team" : "Right team")
                                          : "Player " + std::to_string(set.Winner() + 1);
    ended = winner + " wins the FT" + std::to_string(set.Target()) +
            " set (" + std::to_string(set.Score(0)) + "-" + std::to_string(set.Score(1)) + ").";
}

// Our hashes against each link's (the host's against every joining machine's, a joining machine's against the
// host's: all alike if each is like the host's)
void Netplay::Compare() {
    const unsigned everyone = (1u << links.size()) - 1;
    for (auto it = ourHashes.begin(); it != ourHashes.end();) {
        for (size_t i = 0; i < links.size(); i++) {
            if (it->second.compared & (1u << i)) {
                continue;
            }
            const auto theirs = links[i].hashes.find(it->first);
            if (theirs == links[i].hashes.end()) {
                continue;
            }
            if (theirs->second != it->second.hash && ended.empty()) {
                const std::string at = std::to_string(it->first);
                End(machines <= 2 ? "The two games came apart (a desync at frame " + at + "): the match is stopped."
                                  : "The games came apart (a desync at frame " + at + "): the match is stopped.",
                    true, nullptr);
                if (!settings.hosting) {
                    Writer refuse(kRefuse);
                    refuse.Text(ended);
                    SendAll(refuse.out);
                    Pump();
                }
            }
            it->second.compared |= 1u << i;
            links[i].hashes.erase(theirs);
        }
        if (it->second.compared == everyone || it->first + kHashEvery * 20 < confirmed) {
            it = ourHashes.erase(it); // (compared with all, or theirs never came: lost)
        } else {
            ++it;
        }
    }
    for (Link &link : links) {
        while (!link.hashes.empty() && link.hashes.begin()->first + kHashEvery * 20 < confirmed) {
            link.hashes.erase(link.hashes.begin());
        }
    }
}

// Viewers have their own state transfer and confirmed-input cursor. Their acknowledgements never
// change the player's acknowledgement, rollback window, or timing.
void Netplay::WatchPacket(const uint8_t *data, size_t size, const NetAddress &from) {
    Reader in(data, size);
    auto foundViewer = std::find_if(viewers.begin(), viewers.end(), [&](const Viewer &v) { return v.address == from; });
    if (data[4] == kWatchHello) {
        const unsigned protocol = in.U16();
        const std::string game = in.Text();
        const uint32_t theirs = in.U32();
        const std::string version = in.Text();
        const std::string name = Printable(in.Text(), kNameMost); // (its chat lines go under it)
        const std::string token = in.Text();
        const bool invited = settings.service == "off" || std::any_of(invitedViewers.begin(), invitedViewers.end(),
            [&](const auto &v) { return v.first == token && v.second == from; });
        if (!in.ok || !invited || token.empty() || token.size() > 64) return;
        if (protocol != kProtocol || game != PlayedId() || theirs != build || version != RECOMP_VERSION) {
            Writer refuse(kRefuse); refuse.Text("Watching needs the same game and build as the players.");
            SendTo(from, refuse.out); return;
        }
        if (foundViewer == viewers.end()) {
            if (viewers.size() >= 8) return;
            Viewer v; v.address = from; v.token = token; v.name = name; v.heard = NowMs();
            viewers.push_back(std::move(v));
            fprintf(stderr, "online: spectator connected (%zu)\n", viewers.size());
        } else if (foundViewer->token == token) foundViewer->heard = NowMs();
        return;
    }
    if (foundViewer == viewers.end()) return;
    if (data[4] == kBye) { viewers.erase(foundViewer); return; }
    if (data[4] == kChat) {
        // (a spectator's line: shown here, and passed on to the players and the other spectators under its name)
        Viewer &v = *foundViewer;
        const uint32_t n = in.U32();
        in.U8();
        const std::string text = Printable(in.Text(), kChatMost);
        if (in.ok && n == v.heardUpTo) {
            v.heardUpTo++;
            if (!text.empty() && viewersSpeak) {
                v.toldMuted = false;
                HearSpectator(v.name, text);
                Queue(kSpectator, text, nullptr, &v, v.name);
            } else if (!text.empty() && !v.toldMuted) {
                v.toldMuted = true;
                v.unheard.push_back({v.said++, local, "Spectators are muted in this match.", ""});
                SendChat(0);
            }
        }
        v.heard = NowMs();
        Writer ack(kChatAck);
        ack.U32(v.heardUpTo);
        SendTo(v.address, ack.out);
        return;
    }
    if (data[4] == kChatAck) {
        Viewer &v = *foundViewer;
        const uint32_t upToLine = in.U32();
        while (in.ok && !v.unheard.empty() && v.unheard.front().number < upToLine) v.unheard.pop_front();
        return;
    }
    if (data[4] != kWatchAck) return;
    const std::string token = in.Text();
    const uint32_t pieces = in.U32(), ack = in.U32();
    Viewer &v = *foundViewer;
    if (!in.ok || token != v.token || v.welcome.empty() || pieces > (v.state.size() + kChunk - 1) / kChunk ||
        ack < v.start || ack > confirmed) return;
    v.pieces = std::max(v.pieces, pieces);
    v.ack = std::max(v.ack, ack);
    v.heard = NowMs();
}

void Netplay::WatchCapture(Port &port) {
    if (!settings.hosting || !settings.spectators) return;
    bool pending = watchModeChanged;
    watchModeChanged = false;
    for (const auto &stream : events) pending |= stream.lower_bound(confirmed) != stream.end();
    if (pending) {
        Writer stop(kRefuse);
        stop.Text("The online mode changed. Choose Watch to reconnect.");
        for (const Viewer &viewer : viewers) SendTo(viewer.address, stop.out);
        viewers.clear();
        return;
    }
    for (Viewer &v : viewers) {
        if (!v.welcome.empty()) continue;
        Netplay copy(settings);
        copy.delay = delay; copy.set = set; copy.needed = needed; copy.people = people; copy.machines = machines; copy.roster = roster;
        copy.Welcome(port, &kept[confirmed % kKept].state, static_cast<uint32_t>(confirmed));
        v.welcome = std::move(copy.greeting); v.state = std::move(copy.state);
        v.start = v.ack = static_cast<uint32_t>(confirmed);
        break; // bound snapshot compression to one viewer per game frame
    }
}

void Netplay::WatchSend() {
    const uint64_t now = NowMs();
    for (auto it = viewers.begin(); it != viewers.end();) {
        Viewer &v = *it;
        // Admission happens in Ready(), before Frame() assigns a confirmed starting snapshot.
        // An uninitialized viewer's zero cursor is not a claim to replay from the match's start.
        if (now - v.heard > 10000 || (!v.welcome.empty() && confirmed > uint64_t(v.ack) + kWatchFrames)) {
            Writer bye(kRefuse); bye.Text("Spectator connection fell behind. Choose Watch to reconnect.");
            SendTo(v.address, bye.out);
            it = viewers.erase(it); continue;
        }
        ++it;
        if (v.welcome.empty() || now - v.sent < 40) continue;
        v.sent = now;
        const uint32_t pieces = static_cast<uint32_t>((v.state.size() + kChunk - 1) / kChunk);
        if (v.pieces < pieces) {
            if (!v.pieces) SendTo(v.address, v.welcome);
            for (uint32_t n = v.pieces; n < pieces && n < v.pieces + 4; ++n) {
                Writer piece(kPiece); piece.U32(n);
                const size_t at = size_t(n) * kChunk;
                piece.Bytes(v.state.data() + at, std::min(kChunk, v.state.size() - at));
                SendTo(v.address, piece.out);
            }
        } else {
            Writer inputs(kWatchControls); inputs.Text(v.token); inputs.U32(v.ack);
            const uint32_t count = static_cast<uint32_t>(std::min<uint64_t>(64, confirmed - v.ack));
            inputs.U8(static_cast<uint8_t>(count));
            for (uint32_t n = 0; n < count; ++n) {
                const auto &f = watchInputs[(v.ack + n) % kWatchFrames];
                for (uint16_t value : f.players) inputs.U16(value);
                inputs.U32(f.hash);
            }
            SendTo(v.address, inputs.out);
        }
    }
}

bool Netplay::LinkRelayed(const Link &link, uint64_t now) const {
    return socket.Through(link.address) || socket.HeardThrough(link.address) || (link.relayHeard && now - link.relayHeard < 5000);
}

void Netplay::TryDirect(uint64_t now) {
    if (settings.relay == 1 || settings.watching || links.size() != 1) {
        return;
    }
    Link &link = links[0];
    const bool relayed = LinkRelayed(link, now);
    if (link.wasRelayed && !relayed && !link.offRelayAt) {
        link.offRelayAt = now;
        fprintf(stderr, "online: the direct way found %llu ms into the match: off the relay\n",
                static_cast<unsigned long long>(link.madeAt ? now - link.madeAt : 0));
    }
    link.wasRelayed = link.wasRelayed || relayed;
    // (every second for the first 2 minutes, then every 5: cheap, and a router may open later)
    if (!relayed || now - link.triedDirect < (link.madeAt && now - link.madeAt > 120000 ? 5000u : 1000u)) {
        return;
    }
    link.triedDirect = now;
    const Writer probe(kPunch);
    for (const NetAddress &to : candidates) {
        socket.SendDirect(to, probe.out.data(), probe.out.size());
    }
}

void Netplay::Report(uint64_t now) {
    if (reported || settings.watching || links.empty() || settings.service.empty() || settings.service == "off" || getenv("CPS2RECOMP_NET_NO_REPORT")) {
        return;
    }
    if (!reportAt) {
        reportAt = now + 10000; // (the ways settled: the relay's notes come every 2 seconds)
        return;
    }
    if (now < reportAt) {
        return;
    }
    reported = true;
    const auto text = [](const std::string &t) {
        std::string out;
        for (const char c : t.substr(0, 60)) {
            // (no addresses: digits left out, and what JSON would need escaped)
            if (static_cast<unsigned char>(c) >= 0x20 && c != '"' && c != '\\' && !(c >= '0' && c <= '9')) out += c;
        }
        return "\"" + out + "\"";
    };
#if defined(__ANDROID__)
    const char *os = "android";
#elif defined(_WIN32)
    const char *os = "windows";
#elif defined(__APPLE__)
    const char *os = "mac";
#else
    const char *os = "linux";
#endif
    const std::string forwardSaid = !settings.forward ? "off" : forward.ok ? forward.how : forward.made ? "failed" : "none";
    const std::string relaySaid = settings.relay < 0          ? "off"
                                  : !socket.RelayStarted()    ? "none"
                                  : socket.RelayReady()       ? (settings.relay == 1 ? "only" : "ready")
                                                              : "failed";
    std::string body = "{\"game\":\"" + PlayedId() + "\",\"version\":\"" RECOMP_VERSION "\",\"protocol\":" + std::to_string(kProtocol) +
                       ",\"role\":\"" + (settings.hosting ? "host" : "join") + "\",\"os\":\"" + os + "\",\"strict\":" + std::to_string(strict) +
                       ",\"stun\":" + (seenAs.empty() ? "false" : "true") + ",\"six\":" + (socket.Six() ? "true" : "false") +
                       ",\"forward\":" + text(forwardSaid) + ",\"forwardWhy\":" + text(forward.ok ? "" : forward.why) + ",\"relay\":\"" + relaySaid +
                       "\",\"links\":[";
    const uint64_t from = settings.hosting ? candidatesAt : began;
    for (size_t i = 0; i < links.size(); i++) {
        const Link &link = links[i];
        const bool here = socket.Through(link.address) || socket.HeardThrough(link.address);
        const bool there = link.relayHeard && now - link.relayHeard < 5000;
        // (the kind of address its packets come from: its home network's, the internet's, an IPv6 one)
        std::string kind = "internet";
        sockaddr_storage stored{};
        memcpy(&stored, link.address.storage.data(), std::min<size_t>(sizeof(stored), link.address.storage.size()));
        uint32_t ip = 0;
        if (stored.ss_family == AF_INET) {
            ip = ntohl(reinterpret_cast<const sockaddr_in *>(&stored)->sin_addr.s_addr);
        } else if (stored.ss_family == AF_INET6) {
            const uint8_t *b = reinterpret_cast<const sockaddr_in6 *>(&stored)->sin6_addr.s6_addr;
            static const uint8_t kMapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
            if (memcmp(b, kMapped, 12) == 0) {
                ip = static_cast<uint32_t>(b[12]) << 24 | b[13] << 16 | b[14] << 8 | b[15];
            } else {
                kind = "ipv6";
            }
        }
        if (ip && ((ip >> 24) == 10 || (ip >> 20) == 0xAC1 || (ip >> 16) == 0xC0A8 || (ip >> 24) == 127)) {
            kind = "lan";
        } else if (ip && (ip >> 22) == (0x64400000u >> 22)) {
            kind = "shared"; // (100.64/10: a carrier's own network, or Tailscale's)
        }
        const bool told = std::find(candidates.begin(), candidates.end(), link.address) != candidates.end();
        body += std::string(i ? "," : "") + "{\"way\":\"" + (here ? "relay-here" : there ? "relay-there" : "direct") + "\",\"peer\":\"" + kind +
                "\",\"told\":" + (told ? "true" : "false") + ",\"directHeard\":" + (socket.HeardDirectly(link.address) ? "true" : "false") +
                ",\"ms\":" + std::to_string(from && link.madeAt > from ? link.madeAt - from : 0) +
                ",\"offRelayMs\":" + std::to_string(link.offRelayAt && link.madeAt ? link.offRelayAt - link.madeAt : 0) + "}";
    }
    body += "]}";
    fprintf(stderr, "online: connection report %s\n", body.c_str());
    if (settings.service == kService && !strncmp(RECOMP_VERSION, "arcaderecomp", 12)) {
        return; // (ArcadeRecomp: cps2recomp's own service is only borrowed, its author's numbers stay about their games)
    }
    reportAsking = std::async(std::launch::async, [url = settings.service + "/v1/report", body] {
        const auto [status, answer] = Http("POST", url, body);
        return HttpAnswer{status, answer};
    });
}

void Netplay::WatchService() {
    if (!settings.hosting || !settings.spectators || code.empty() || secret.empty()) return;
    const uint64_t now = NowMs();
    if (watchAsking.valid()) {
        if (watchAsking.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        const auto answer = watchAsking.get();
        invitedViewers.clear();
        if (answer.status == 200) {
            for (const std::string &item : JsonList(answer.body, "watchers")) {
                const size_t split = item.find('@');
                if (split == std::string::npos || split > 64) continue;
                std::string host, ignored; int port = 0; NetAddress address;
                UdpSocket::Split(item.substr(split + 1), host, port);
                if (port && UdpSocket::Resolve(host, port, address, ignored)) {
                    invitedViewers.push_back({item.substr(0, split), address});
                    // (its IP let through the relay, when there is one, as a player's is; and a punch from the relay's
                    // address too, for a spectator whose network lets only that in)
                    socket.Permit(address);
                    Writer punch(kPunch); SendTo(address, punch.out);
                    if (std::none_of(viewers.begin(), viewers.end(), [&](const Viewer &v) { return v.address == address; })) {
                        socket.SendRelayed(address, punch.out.data(), punch.out.size());
                    }
                }
            }
        }
    }
    if (now - watchAsked < 2000) return;
    watchAsked = now;
    const std::string url = settings.service + "/v1/host/" + code.substr(0, 3) + code.substr(4) + "?secret=" + secret + "&active=1";
    watchAsking = std::async(std::launch::async, [url] {
        const auto [status, body] = Http("GET", url, ""); return HttpAnswer{status, body};
    });
}

// (what tests hold back goes before the match does: a machine told the match is over hears why)
Netplay::~Netplay() {
    while (!late.empty()) {
        socket.Send(late.front().to, late.front().data.data(), late.front().data.size());
        late.pop_front();
    }
    // (the router's forward taken away: the match is over. One still being made is waited for, to be taken away too)
    if (forwardLookup.valid()) {
        forward = forwardLookup.get();
    }
    portmap::Close(forward);
}

void Netplay::Leave(bool reopening) {
    while (!late.empty()) { // (... and before the goodbye)
        socket.Send(late.front().to, late.front().data.data(), late.front().data.size());
        late.pop_front();
    }
    if (!begun && settings.hosting && (settings.lobby || settings.solo)) { // (ArcadeRecomp: the lobby closed before the match)
        for (const Link &link : links) Refuse(link.address, "The host closed the lobby.", 3);
        for (const Caller &c : callers) Refuse(c.address, "The host closed the lobby.", 3);
        callers.clear();
        return;
    }
    if (!begun && !settings.hosting && !welcomed) { // (ArcadeRecomp: not in it yet, the host need not be asked any longer)
        for (const NetAddress &to : candidates) {
            for (int n = 0; n < 2; n++) socket.Send(to, Writer(kBye).out.data(), 5);
        }
        return;
    }
    // A host reopening the match must repeat End's reconnect message, not contradict it with a terminal goodbye.
    // UDP may deliver this before End's packets, or lose those packets altogether.
    const bool again = settings.hosting && reopening;
    Writer bye(again ? kOver : kBye);
    if (again) {
        bye.Text(ended.empty() ? "The match is restarting." : ended);
    }
    Writer viewerBye(kBye);
    for (const Viewer &viewer : viewers) socket.Send(viewer.address, viewerBye.out.data(), viewerBye.out.size());
    for (const Link &link : links) {
        for (int n = 0; n < 3; n++) {
            socket.Send(link.address, bye.out.data(), bye.out.size());
        }
    }
}

void Netplay::Report(bool last) {
    const uint64_t now = NowMs();
    if (!last && now - lastReport < 10000) {
        return;
    }
    if (!lastReport && !last) {
        lastReport = now;
        return;
    }
    lastReport = now;
    double ping = 0;
    for (const Link &link : links) {
        ping = std::max(ping, link.ping);
    }
    fprintf(stderr, "online: frame %llu, ping %.0f ms, %llu rollbacks (%llu since the last report), %llu frames run again, at most %d at once; "
                    "%llu ticks waited; a frame at most %.1f ms, %llu over a frame's time\n",
            static_cast<unsigned long long>(current), ping, static_cast<unsigned long long>(rollbacks),
            static_cast<unsigned long long>(rollbacks - reportedRollbacks), static_cast<unsigned long long>(rerun), mostRerun,
            static_cast<unsigned long long>(waits), worst * 1000, static_cast<unsigned long long>(over));
    if (!settings.watching) {
        fprintf(stderr, "online: delay %d frames, prediction waits %llu, pacing waits %llu\n",
                delay, static_cast<unsigned long long>(predictionWaits), static_cast<unsigned long long>(waits - predictionWaits));
        for (const Link &link : links) {
            if (link.ping < 0) {
                fprintf(stderr, "online: machine %d to machine %d awaiting first RTT sample\n", local, link.machine);
                continue;
            }
            fprintf(stderr, "online: machine %d to machine %d direct RTT %.0f ms, last heard %llu ms ago\n",
                    local, link.machine, link.ping, static_cast<unsigned long long>(link.lastHeard ? now - std::min(now, link.lastHeard) : 0));
        }
    }
    reportedRollbacks = rollbacks;
}

} // namespace port

namespace port {
// (the version, for the files that keep it: match replays, match_replay.h; only this file is given it, CMakeLists.txt)
std::string BuildVersion() {
    return RECOMP_VERSION;
}
} // namespace port
