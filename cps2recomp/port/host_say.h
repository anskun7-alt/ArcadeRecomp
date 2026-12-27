// SPDX-License-Identifier: GPL-3.0-only
// ArcadeRecomp addition (not cps2recomp's): the host's say in who plays an online match, and the lobby in which everyone
// waits until the host starts it.
//
// What the host can do, how it is asked and how it looks is the same for every engine: neogeo-launcher/src/ag_lobby.h.
// Here it is put to a CPS game's match (port/netplay.cpp asks Admit, AskerLeft and KickAsked, declared there);
// port/lobby_card.h draws it. Arcade Launcher chooses how through the environment (a game started by itself has none of
// it and works as cps2recomp's: anyone with the code comes in, and the match begins at once):
//   ARCADERECOMP_NET_LOBBY  the most players this game's match can be for, 2 to 4: hosting, the match begins as a lobby
//   ARCADERECOMP_NET_DOOR   ask (asked about everyone), open (nobody is asked about), known (the people of the
//                           file come straight in, the others are asked about), only (only the people of the file)
//   ARCADERECOMP_NET_KNOWN  the file of people played with, a name a line ("Ali#7K2Q"); a match's other players are
//                           added to it when it begins
//   ARCADERECOMP_NET_NAME   the player's name, for a match hosted from the game's own menu
// Tests: AG_LOBBY_TEST (what the host does in the lobby, ag_lobby.h), ARCADERECOMP_NET_TEST_ANSWERS=n,y (the answers, in
// turn, each ARCADERECOMP_NET_TEST_ANSWER_MS after it was asked: 1500 unless said) and
// ARCADERECOMP_NET_TEST_KICK_AT=FRAME (the host removes the others at that frame of the match).
#pragma once
#include "../../neogeo-launcher/src/ag_lobby.h"

#include <cstdint>
#include <functional>
#include <string>

namespace port {
class Netplay;
}

namespace arcaderecomp {
// For how many a match hosted from the launcher can be, as a lobby; 0: no lobby
int LobbyMost();
// A match is about to be hosted (most: as above, 0 no lobby) or joined. places(n): it is for n players from now on
void LobbyBegin(bool hosting, int most, std::function<void(int)> places);
ag::lobby::View LobbyView(const port::Netplay &net);
void LobbyDo(port::Netplay &net, const ag::lobby::Choice &choice); // (all but leaving, which is the window's own)
bool LobbyStep(port::Netplay &net); // (tests) each tick of the wait: false, the host has closed it
// Whether the game can show who asks now (the waiting screen is up and someone is there to answer). While it cannot, a
// player who would be asked about is let in, as before.
void DoorCanAsk(bool can);
bool DoorAsks(); // somebody waits for the host's answer
// Whether Arcade Launcher started the game (it has told the room's rules, as above); and the player's name there
bool FromLauncher();
std::string LauncherName();
// The host removes the other players: the match ends for them ("The host removed you from the match.")
void DoorKick();
// A match began with this player: among the people played with from now on (only a name with its tag)
void DoorRemember(const std::string &name);
// (tests) called each frame of a match
void DoorTestFrame(uint64_t frame);
}
