// SPDX-License-Identifier: GPL-3.0-only
// ArcadeRecomp: connection codes for the launcher's Online pages. Two players connect over the internet with no
// server of ours and no extra program: each launcher finds out how the internet sees its PC (asking two public
// STUN servers, as the game's own online code does), and puts that in a code the players pass each other in any
// chat. Both games then send to each other at once, which opens most home routers.
//
//   host:   MAKE MY CODE  ->  "ARH-...." to the friend   ...   PASTE REPLY CODE  ->  START
//   friend: PASTE CODE (it names the game)  ->  reply code "ARJ-...." back to the host  ->  START
//
// A code holds: host or joining, the game's set name, Neo Geo or CPS, and up to three IPv4 addresses with their
// UDP port (the internet's, then this PC's on its own network). Nothing else.
#pragma once

#include <string>
#include <vector>

namespace online {

struct Probe {
    bool ok = false;                 // an address of the internet's was learned
    int port = 0;                    // the local UDP port that was used (the game must use the same)
    std::string seen;                // "39.1.2.3:7845": how the internet sees that port, or ""
    std::string local;               // "192.168.1.20:7845": this PC on its own network, or ""
    int strict = -1;                 // 1: the two servers saw different ports (direct play mostly not possible);
                                     // 0: the same; -1: not known
    std::string why;                 // not ok: why
};
// Opens UDP port `port` (the next free one of the ten after it, if taken) and asks the STUN servers. Up to `wait_ms`.
Probe probe(int port, int wait_ms = 2200);

struct Code {
    bool host = false;
    bool cps = false;                // a CPS game (else Neo Geo)
    bool strict = false;
    std::string game;                // the set name, small letters: "kof97", "dino"
    std::vector<std::string> addresses;   // "1.2.3.4:7845"
};
std::string make_code(const Code &code);
// Finds a code in `text` (what was on the clipboard: other words around it do not matter). false: `why`
bool read_code(const std::string &text, Code &out, std::string &why);
// "1.2.3.4:7845,192.168.1.20:7845" for --net-peer
std::string peers_text(const Code &code);

// For CPS game programs, which ask an online service over HTTP where the other player is: that service, on this
// PC only (127.0.0.1), answering with the other player's addresses from the code. start: its "http://127.0.0.1:PORT"
// or "" if it could not start.
std::string service_start(const std::vector<std::string> &peer_addresses);
void service_stop();

// Tests, from the command line (main.c): --online-probe [PORT], --online-code-test, --online-service-test.
// -1: not one of those.
} // namespace online

extern "C" int online_cli(int argc, char **argv);
