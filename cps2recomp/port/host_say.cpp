// SPDX-License-Identifier: GPL-3.0-only
// ArcadeRecomp addition (not cps2recomp's): the host's say in who plays an online match, and the lobby. See host_say.h.
#include "host_say.h"
#include "netplay.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace arcaderecomp {
namespace {
using ag::lobby::Door;
bool g_kick = false;
uint64_t g_testKickAt = 0;

ag::lobby::Lobby<port::Netplay> &Room() {
    static ag::lobby::Lobby<port::Netplay> room = [] {
        ag::lobby::Lobby<port::Netplay> made;
        const auto said = [](const char *name) {
            const char *value = std::getenv(name);
            return std::string(value ? value : "");
        };
        const std::string rule = said("ARCADERECOMP_NET_DOOR");
        made.door.rule = rule == "ask" ? Door::ASK : rule == "known" ? Door::KNOWN : rule == "only" ? Door::ONLY : Door::OPEN;
        made.door.friends = said("ARCADERECOMP_NET_KNOWN");
        made.door.answers = said("ARCADERECOMP_NET_TEST_ANSWERS");
        if (const std::string ms = said("ARCADERECOMP_NET_TEST_ANSWER_MS"); !ms.empty()) {
            made.door.answer_ms = static_cast<uint64_t>(std::atoll(ms.c_str()));
        }
        g_testKickAt = static_cast<uint64_t>(std::atoll(said("ARCADERECOMP_NET_TEST_KICK_AT").c_str()));
        made.door.can_ask = false;
        if (!rule.empty()) {
            static const char *const kSaid[] = {"the host is asked about each player", "anyone with the code comes in",
                                                "friends come straight in, the host is asked about the others", "only friends come in"};
            fprintf(stderr, "online: the room: %s%s\n", kSaid[made.door.rule], made.door.answers.empty() ? "" : " (test answers)");
        }
        return made;
    }();
    return room;
}
} // namespace

int LobbyMost() {
    const char *most = std::getenv("ARCADERECOMP_NET_LOBBY");
    const int n = most ? std::atoi(most) : 0;
    return n < 2 ? 0 : std::min(n, 4);
}

void LobbyBegin(bool hosting, int most, std::function<void(int)> places) {
    Room().set_places = std::move(places);
    Room().begin(hosting, most > 0, most);
}

ag::lobby::View LobbyView(const port::Netplay &net) {
    return Room().view(net, net.code);
}

void LobbyDo(port::Netplay &net, const ag::lobby::Choice &choice) {
    Room().act(net, choice);
}

bool LobbyStep(port::Netplay &net) {
    Room().step(net);
    return !Room().closed;
}

void DoorCanAsk(bool can) {
    Room().door.can_ask = can || !Room().door.answers.empty() || Room().script.any();
}

bool DoorAsks() {
    return !Room().door.waiting().empty();
}

bool FromLauncher() {
    static const bool from = std::getenv("ARCADERECOMP_NET_DOOR") != nullptr;
    return from;
}

std::string LauncherName() {
    const char *name = std::getenv("ARCADERECOMP_NET_NAME");
    return name ? name : "";
}

void DoorKick() {
    g_kick = true;
    fprintf(stderr, "online: the host removes the other players\n");
}

void DoorRemember(const std::string &name) {
    Room().door.remember(name);
}

void DoorTestFrame(uint64_t frame) {
    if (g_testKickAt && frame == g_testKickAt) DoorKick();
}

int Admit(const std::string &name, const std::string &from, uint64_t who, bool room) {
    return Room().door.admit(name, from, who, room);
}

void AskerLeft(const std::string &from) {
    Room().door.left(from);
}

bool KickAsked() {
    return std::exchange(g_kick, false);
}
} // namespace arcaderecomp
