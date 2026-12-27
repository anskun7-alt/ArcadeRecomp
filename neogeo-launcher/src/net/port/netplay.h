// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// Online play (issue #70): a copy of the game on each player's machine, each running the whole game with every
// player's controls. Each machine sends the others its own players' controls, frame by frame, over UDP. A frame
// does not wait for the others': until they come they are guessed (as they last were), and when they come and a
// guess was wrong, the game is put back to that frame and the frames since are run again with the real ones
// (rollback, as --rollback-test tries it: port.h, RollbackTest). No machine is ahead of another's controls by more
// than kMostAhead frames: past that, it waits.
//
// --host [PORT] waits for the other players; --join ADDRESS[:PORT] goes to the host. The host is player 1. Before the
// first frame they make sure they are the same game, and the joining machines take the host's board settings (the
// settings memory) and the features that change play (Game and Board, and widescreen, and the modes marked for
// matches: tag team); the cheats and the rest of the alternative modes, training, run-ahead and the like stay off.
// Every so often each sends a hash of the game as it was at a frame all have the real controls for; if two differ,
// the games have come apart (a desync), and the match stops, saying so.
//
// A match of four (tag team's 2 vs 2 on the host) is four people, at two, three or four machines: each machine says
// how many of them play at it (one, or two with its first two controllers: Settings::people, the Online page's People
// at this machine), and the match begins when all four are there. The host's are players 1 (and 3), and the joining
// machines' the rest, in the order they came, a machine of two taking a whole team where one is free (2 and 4). The
// host is between the joining machines: each sends the host its controls, and the host sends each the others' with
// its own (the hashes and the chat go the same way). A match of two is two machines, one player at each.
#pragma once

#include "first_to.h"

#include "portmap.h"
#include "turn.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <future>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace cps2recomp {
struct Feature;
}

namespace port {

struct Port;

// A UDP socket, IPv6 and IPv4 both; the other side's address
struct NetAddress {
    std::array<uint8_t, 128> storage{}; // (a sockaddr_storage)
    int length = 0;
    // (an IPv4 address: as IPv4 too, for a socket that has no IPv6)
    std::array<uint8_t, 16> four{};
    bool hasFour = false;
    bool operator==(const NetAddress &other) const {
        return length == other.length && storage == other.storage;
    }
};
class UdpSocket {
public:
    ~UdpSocket();
    bool Open(int port, std::string &error); // (0: any port)
    int LocalPort() const; // (the port it was given)
    static bool Resolve(const std::string &host, int port, NetAddress &address, std::string &error, bool fourOnly = false);
    // "ADDRESS", "ADDRESS:PORT", an IPv6 address, or "[IPv6]:PORT": the address and the port (`port` unless said)
    static void Split(const std::string &text, std::string &host, int &port);
    void Send(const NetAddress &to, const uint8_t *data, size_t size);
    // A packet that has come (its size), or -1 for none yet
    int Receive(uint8_t *data, size_t size, NetAddress &from);
    bool Six() const { return six; }
    // (a name for the log: the first send the system refused is said, with why)
    const char *name = "the game's";

private:
    intptr_t handle = -1;
    bool six = false; // (IPv6, and IPv4 through it)
    bool sendRefusedSaid = false;
};

// The match's socket: a UdpSocket, and the relay when there is one (port/turn.h). Packets to a peer go to it directly,
// unless it was only ever heard through the relay (its packets came to the relayed address), or `only` (--net-relay
// only): then they go wrapped to the relay server. The server's own answers are kept here; a peer's packet that came
// through it is given out as from that peer.
class RelaySocket {
public:
    bool Open(int port, std::string &error) { return raw.Open(port, error); }
    int LocalPort() const { return raw.LocalPort(); }
    bool Six() const { return raw.Six(); }
    void Send(const NetAddress &to, const uint8_t *data, size_t size);
    // ... through the relay, though the peer was not heard through it (nothing, when it can't be reached that way)
    void SendRelayed(const NetAddress &to, const uint8_t *data, size_t size);
    int Receive(uint8_t *data, size_t size, NetAddress &from);
    // (the servers, as UdpSocket::Resolve gave them: the next tried when one says nothing for a moment (its port blocked,
    // say); the username and password; every packet through it, or not)
    void StartRelay(const std::vector<NetAddress> &servers, const std::string &user, const std::string &password, bool only);
    bool RelayStarted() const { return client.Started(); }
    bool RelayReady() const { return client.Ready(); }
    bool RelayFailed() const { return client.Failed(); }
    const std::string &RelayWhy() const { return client.Why(); }
    std::string RelayAddress() const; // ("IP:PORT", "" until it has one)
    void Permit(const NetAddress &peer); // (a peer's address: its IP let through the relay)
    bool Through(const NetAddress &peer) const; // (whether a packet to it goes through the relay)
    bool HeardThrough(const NetAddress &peer) const; // (whether its packets came through the relay)
    bool HeardDirectly(const NetAddress &peer) const; // (whether any packet from its IP came straight to this socket)
    // A packet straight to it, never through the relay (nothing in `only`): a try at a direct way during a relayed match
    void SendDirect(const NetAddress &to, const uint8_t *data, size_t size);

private:
    UdpSocket raw;
    UdpSocket toServer; // (the relay's own socket, a new port each time: the game's is the same port each match, 7845 for
                        // a host, and a TURN server refuses a new allocation from the port of one still alive, 437)
    turn::Client client;
    NetAddress server;
    std::vector<NetAddress> servers; // (all of them; `server` the one asked now, servers[next - 1])
    size_t next = 0;
    std::string user, password;
    bool only = false, saidFailed = false;
    int wrapsSaid = 0, dataSaid = 0, directSaid = 0; // (CPS2RECOMP_NET_DEBUG: the first packets through the relay, said)
    std::vector<NetAddress> direct, relayed; // (peers heard directly, and only through the relay)
    void Tick();
};

class Netplay {
public:
    static constexpr int kDefaultPort = 7845;
    // The packets' layout (2: the host's state sent at the start); two copies must have the same to play, and the
    // lobby shows only matches of this one (the launcher asks with it too)
    static constexpr int kProtocol = 30; // (3: the version said in the hello and to the service; 4: the welcome's flags;
                                        // 5: the welcome's program words, so two regions' sets play together;
                                        // 6: each player's name in the hello and the welcome, and the chat;
                                        // 7: two players at each machine, as the welcome says, and each one's controls;
                                        // 8: up to four machines, the host between them: the people at each in the
                                        // hello, the machines and their players as the match begins, each machine's
                                        // controls and the chat's lines passed on by the host;
                                        // 10: combined with upstream first-to, spectators and mode events (upstream 9);
                                        // 11: asymmetric three-person rosters and their shared fighter ownership;
                                        // 12: updated deterministic tag/Cross Fever controller routing;
                                        // 13: revised tag requests, taunt ownership and the common feature negotiation;
                                        // 14: board timing by default and the board DMA state in rollback snapshots;
                                        // 15: each machine's own input delay, in the hello and the start;
                                        // 16: each machine's run-ahead too, and Casual's score counted;
                                        // 17: events in a match of four too: the host's seat changes;
                                        // 18: both players back to the character choice, "reselect", in the rollback state;
                                        // 19: spectators in the chat: their lines through the host, under their names;
                                        // 20: the host's seat change in a match of two too: Swap sides;
                                        // 21: the training session played online, mode 3, and Start over's restart event;
                                        // 22: no Ready: either player's pause in the menu, the host's "set" options of
                                        // the modes' pages and "again"; the training page all the host's;
                                        // 23: a CPS-1's timing as a board's is measured: not with the timing before;
                                        // 24: and its QSound board's bus and raster counters;
                                        // 25: either player's Reset game, "reset", the board started again for both;
                                        // 26: the host's board settings ("set" of the Board page) and Restart the
                                        // board, "reboot";
                                        // 27: a CPS-2's timing as a board's is measured: not with the timing before;
                                        // 28: Straight to the title from the board's reset run at once on each
                                        // machine, the match begun at the title: Port::OnlineSkipIntro;
                                        // 29: the set's score in the welcome with the game's own rounds won;
                                        // 30: each machine's Early frame, One frame less and widescreen in the
                                        // hello, its Early frame and One frame less in the start; the host's
                                        // spectators counted in its controls)
    static constexpr int kMostSeats = 2;    // players at one machine
    static constexpr int kMostMachines = 4; // machines in a match: the host's, and up to three joining
    static constexpr int kMostAhead = 8;    // frames run on guessed controls at most
    static constexpr int kKept = 16;        // states kept (more than the most a rollback goes back)
    static constexpr int kInputs = 128;     // controls kept, each machine's
    static constexpr int kHashEvery = 60;   // frames between the hashes compared
    static constexpr int kDefaultDelay = 0; // frames a player's own controls are held back (more: fewer rollbacks)
    // The introduction service (online/): a host gets a code from it, and a player joining by the code is told where
    // the host is, and the host where they are; the two then reach each other directly
    static constexpr const char *kService = "https://cps2recomp-online.tmcleroy.workers.dev";

    static const char *Service() {
        const char *value = std::getenv("CPS2RECOMP_NET_SERVICE");
        return value && *value ? value : kService;
    }

    // What --host, --join and the --net-* options asked for
    struct Settings {
        bool hosting = false;
        bool watching = false, spectators = false;
        std::string address; // (joining: the host's)
        int port = kDefaultPort;
        // (--net-relay: 0 the relay the service offers, beside the direct addresses; 1 only the relay, every packet
        // through it (to try it); -1 none. CPS2RECOMP_NET_RELAY="HOST:PORT USER PASSWORD": that server, not the
        // service's)
        int relay = 0;
        // (--net-forward on|off: the home router asked to forward a port to the game, by UPnP or NAT-PMP (portmap.h),
        // the address outside it made told with the rest)
        bool forward = true;
        int delay = kDefaultDelay;
        int runAhead = 0; // (this machine's run-ahead, as the others' network readout shows it: its own)
        bool earlyFrame = false; // (... and its Early frame)
        bool oneFrameLess = false; // (... and its One frame less, in the games that have it)
        int widescreen = 0;      // (this machine's widescreen setting, 0 off: the match is widescreen only when all have it on)
        std::string set;         // (hosting: the match's set, as the Set format's choice says it, "Casual", "FT3"...: for an invitation)
        std::string service = Service(); // (--net-service URL; "off": none, the host's address only)
        std::string renewCode, renewSecret; // (hosting again after a player left: the code they know, kept)
        bool listed = false;  // (--net-list) the match in the lobby: on the Online card's list of open matches
        std::string name;     // (--net-name) ... under this name
        // (--net-invite TO:FROM, --net-invite-name NAME) hosting: a player in the launcher's waiting room (online/)
        // invited to the match, by their id, from this player's (named `name`); the invited player's name, as said
        std::string invite, from, inviteName;
        // (--net-arcade) hosting: the game played meanwhile, alone, as offline (with the match's features); the match
        // begins from the game as it is when the other player comes, who presses Start to challenge
        bool arcade = false;
        // (the in-game menu's Host a match) hosting while the game is the player's own, offline, features and all;
        // when someone comes the match begins from the board's reset with the match's (Port::MatchComing)
        bool solo = false;
        // (--net-people N) the people who play at this machine in a match of four, 1 or 2 (0: as the Online page's People
        // at this machine has it); in a match of two, one
        int people = 0;
        // (tests: each packet sent late by this many ms, give or take `jitter`, and this many in a hundred lost)
        int fakeLag = 0, fakeJitter = 0, fakeLoss = 0;
        // (ArcadeRecomp, hosting: the lobby. Everyone waits until the host starts the match, StartMatch, which goes once
        // every place is taken. `most`: the most players it can be for; `newer`: for more than two players only with
        // copies that know the lobby)
        bool lobby = false, newer = false;
        int most = 2;
    };
    explicit Netplay(const Settings &settings) : settings(settings) {}
    ~Netplay();
    // The socket, the other machines found and agreed with (blocks until then; false and `error` if it did not go)
    bool Connect(Port &port, std::string &error);
    // ... or a step at a time, for a window that shows the wait: Begin, then Waiting each tick until it is not 0 (1:
    // the match is on; -1: it did not go, as `error` says)
    bool Begin(Port &port, std::string &error);
    int Waiting(Port &port, std::string &error);
    std::string waiting; // what is being waited for ("Waiting for the other player...")
    // Whether this machine's router gives each place it sends to a port of its own (a "symmetric" or carrier-grade
    // NAT: two STUN servers saw two ports): then the address the other players are told is not the one their packets
    // reach, and a direct connection with most of them can't be made. -1: not known (a server didn't answer)
    int StrictNetwork() const { return strict; }
    std::string code;    // (hosting) the match's code, once the service has given one, as said ("K7Q-M2X")
    const std::string &Secret() const {
        return secret;
    }
    bool Watching() const { return settings.watching; }
    uint64_t WatchStart() const { return watchStart; }
    bool Hosting() const {
        return settings.hosting;
    }
    // Whether the match decides this feature for every player (the host's setting, or off for all: Settle), so that a
    // player changing it during the match would leave the games apart; the in-game menu then leaves it as it is
    static bool MatchDecides(const cps2recomp::Feature &feature);
    bool Listed() const {
        return settings.listed;
    }
    // (hosting, --net-invite) the invited player, by name, and what came of it: "" (waiting for them), "declined", or
    // "away" (they couldn't be given it: gone from the waiting room)
    const std::string &Invited() const {
        return settings.inviteName;
    }
    const std::string &Invitation() const {
        return invitation;
    }
    // (hosting, --net-invite) the invited player had invited this one to the same game at about the same moment: the
    // code of their match, which this side joins instead of hosting its own (Port::Tick); "" otherwise
    const std::string &Crossed() const {
        return crossed;
    }
    bool Arcade() const {
        return settings.hosting && settings.arcade;
    }
    // (hosting) someone has come, and is being sent the game: the game waits for them now
    bool Found() const {
        return !links.empty();
    }
    // (joining) the host's player has already pressed Start: the host was playing while it waited (--net-arcade)
    bool HostIn() const {
        return hostIn;
    }
    // The time a packet takes there and back (ms; the frame's wait for it to be read taken off): to the other player,
    // or to the farthest in a match of more machines (a joining machine's to the host and on to the farthest of the
    // others); and how long since a machine this one plays with was last heard (the longest)
    int Ping() const;
    // (ArcadeRecomp, a game another program plays: whether every machine's real controls of a frame are here, and then
    // what every player holds in it. Also says again what the others may still lack; to be asked often, after Ready)
    bool Arrived(uint64_t at, uint16_t *players);
    // (ArcadeRecomp, a game with a network of its own in a match of two: a packet of the program's to the other machine,
    // at most 1400 bytes, which may be lost; and those that came from there)
    // Of more than two the host has one line to each, and the others only one to the host (`machine` 0)
    void SendOwn(const uint8_t *data, size_t size, int machine = -1);
    struct OwnPacket { int machine; std::vector<uint8_t> data; };
    std::deque<OwnPacket> own;
    // ---- ArcadeRecomp: the lobby (neogeo-launcher/src/ag_lobby.h), while Waiting ----------------------------------
    // Who is in it. Hosting: those who joined, in the order of their players (not the host itself). Joining: everyone, as
    // the host said last, the host first; empty until then
    struct Guest {
        std::string key, name;              // (hosting: where they send from, as Admit was told it)
        bool ready = false, me = false;     // (they have the game as it begins; this machine)
        int people = 1;                     // (players at that machine)
    };
    std::vector<Guest> Guests() const;
    int Places() const { return settings.hosting ? needed : placesSaid ? placesSaid : needed; }
    int OwnPeople() const { return people; } // hosting: players at this machine
    bool Complete() const;                  // hosting: every place is taken, and everyone has the game as it begins
    void StartMatch() { startAsked = true; }
    void TurnOut(const std::string &key);   // hosting: one of them is removed, and told so
    int Asked() const { return asked; }     // joining, not in it yet: 1 the host is being asked, 2 it is full, 0 no word yet
    bool Relayed() const; // (whether a machine in the match is reached through the relay)
    int DirectRtt(int machine) const; // measured direct packet round trip in ms; -1 until sampled or if routed via the host
    // This machine's input delay: the frames its own players' controls are held back (each machine's own choice)
    int Delay() const {
        return delay;
    }
    // ... and another machine's, as it said (its own until the match begins)
    int DelayOf(int machine) const {
        return machine >= 0 && machine < kMostMachines ? delays[machine] : delay;
    }
    // ... and a machine's run-ahead, as it said as the match began (-1: not known)
    int AheadOf(int machine) const {
        return machine >= 0 && machine < kMostMachines ? aheads[machine] : -1;
    }
    // ... and whether it has Early frame on, as it said as the match began (-1: not known)
    int EarlyOf(int machine) const {
        return machine >= 0 && machine < kMostMachines ? earlies[machine] : -1;
    }
    // ... and its One frame less (each player's own: port/netplay.cpp's Shared), -1: not known
    int OneLessOf(int machine) const {
        return machine >= 0 && machine < kMostMachines ? lesses[machine] : -1;
    }
    // The spectators watching the match: the host's own count, or as the host last said it
    int SpectatorCount() const {
        return settings.hosting ? static_cast<int>(viewers.size()) : spectatorsSaid;
    }
    // Whether widescreen was turned off for the match because another player has it off (each must have it on for
    // the match to be widescreen: it changes where the fighters can go in some games)
    bool WidescreenOff() const {
        return widescreenOff;
    }
    // How steady the packets' time there and back is (ms: how far each differs from the usual, on average; the most of
    // any machine this one plays with); and the rollbacks of the last whole second: how many, and the most frames one
    // went back
    int Jitter() const;
    void Rollbacks(int &count, int &most);
    // The frame just run as the one shown (not run again in a rollback): the controls it was run with, every player's
    // (this machine's own, the others' as they came or as guessed); false when it did not run (the host's pause for
    // choosing) or this machine is watching. Run-ahead and the input lag readout run on from it (Port::RunFrame).
    bool ShownFrame(uint16_t *players) const;
    uint64_t Silent() const;
    // The machines in the match (2-4), and this one (0: the host's)
    int Machines() const {
        return machines;
    }
    int Players() const { return needed; }
    int Local() const {
        return local;
    }
    // The people at a machine (1, or 2: its first and its second controllers), and which of the board's players (0-3)
    // each is; the board's player a machine has (-1: none, the computer's)
    int People(int machine) const {
        return machine >= 0 && machine < machines ? roster[machine].people : 0;
    }
    int Player(int machine, int person) const {
        return roster[machine].players[person];
    }
    int MachineOf(int player) const;
    // Each tick: what has come in, sent again what has not been taken; false if the next frame must wait (another
    // machine's controls are too far behind, or this machine is ahead of another in time)
    bool Ready(uint64_t frame);
    // The frame, with this machine's players' controls (People(Local()) of them, its first player's first): rollback
    // first if a guess was wrong, then the frame itself
    // (`hold`, Early frame's: its controls are not sent until SendHeld, Amend may change them until then)
    void Frame(Port &port, const uint16_t *controls, bool hold = false);
    // The frame just run, with other controls for this machine's players: run again, if it was run with them (no input delay)
    void Amend(Port &port, const uint16_t *controls);
    void SendHeld(); // (the controls held are sent)
    void BeginSet();
    const FirstTo &Set() const { return set; }
    bool SetFinished() const { return setFinished; }
    // A set won and agreed on: the seconds left before the match closes (counted down on the screen, time for the
    // players to say their good games in the chat); 0 until then
    int SetClosingIn() const;
    static constexpr uint64_t kSetShownMs = 10000; // (how long the game stands still on the set's result)
    // Why the match is over ("" while it goes on); and whether that is a failure (a desync, a machine lost)
    std::string ended;
    bool failed = false;
    // (... because the other side left, or went silent: a window waits for them again. A joining machine told by the
    // host that another machine went is `lost` too: it goes to the host again, which waits for everyone again)
    bool left = false, lost = false;
    // The match is over on this machine: the others are told. A reopening host asks them to reconnect instead.
    void Leave(bool reopening = false);
    // A line on how it is going (ping, rollbacks), every few seconds, to stderr
    void Report(bool last = false);
    // The players' names (--net-name; the others' from the hello, or as the match begins), as the screen shows them:
    // at most kNameMost letters ("" for none given): a machine's, and a board player's machine's
    static constexpr size_t kNameMost = 16;
    std::string MachineName(int machine) const;
    std::string OwnName() const; // (this machine's, a spectator's too)
    std::string Name(int player) const;
    // The chat (issue #196): a line said to the other players, straight to them (never through the service; through
    // the host to the other joining machines), sent again until they have it; and the lines that have come since this
    // was last asked, in order, each with the machine that said it
    static constexpr size_t kChatMost = 120; // (on a 4:3 picture two lines, three in the small letters; an older version shortens a longer one it is sent to 60)
    void Say(const std::string &text);
    // Hosting: whether the spectators are sent the chat, and whether theirs reaches anyone (one who writes meanwhile is
    // told once that it doesn't). At any other machine `speak` is its own screen's: spectators' lines not shown there
    void SpectatorChat(bool hear, bool speak) {
        viewersHear = hear;
        viewersSpeak = speak;
    }
    bool Spectators() const { return settings.spectators; }
    std::vector<std::pair<int, std::string>> TakeHeard();
    void Command(const std::string &text);
    std::vector<std::pair<int, std::string>> TakeEvents();
    // The seats (issue #448): in a match of four the host moves the people between the board's players while the match
    // goes on (who partners whom, which side), with no one leaving; in a match of three (2 vs 1, 1 vs 2) who plays
    // alone, and in a match of two, the sides only. A change is an event in the host's controls, for a
    // frame, so every machine makes it on that frame (one that comes after the frame has been run is rolled back to);
    // each machine's people stay its own, only the players they play change. The set's score starts again from it.
    // A layout: each machine's people's players, as Player(machine, person) says them
    using Layout = std::array<std::array<int, kMostSeats>, kMostMachines>;
    bool CanSeat() const {
        return settings.hosting && !settings.watching && needed >= 2;
    }
    Layout SeatLayout() const;
    void Seat(const Layout &layout);
    // An event's text that is a seat change ("seats=..."), and the layout it says (false: not one, or not this match's)
    bool SeatEvent(const std::string &text, Layout &layout) const;

private:
    friend struct NetplayTest; // ROM-free protocol regressions exercise the production transitions
    Settings settings;
    FirstTo set;
    uint64_t setSent = 0, setAgreed = 0;
    bool setFinished = false;
    void FinishSet();
    void PruneEvents();
    bool SetAgrees() const;
    static constexpr size_t kWatchFrames = 4096;
    struct WatchInput { std::array<uint16_t, 4> players{}; uint32_t hash = 0; };
    // A line of the chat: by its number on the way to one machine; the machine that said it, or kSpectator and the
    // spectator's name
    static constexpr int kSpectator = 0xFF;
    struct Line {
        uint32_t number;
        int from; // (the machine that said it)
        std::string text;
        std::string name; // (a spectator's: its name, as its hello said)
    };
    struct Viewer {
        NetAddress address;
        std::string token;
        std::string name; // (as its hello said: its chat lines go under it)
        std::vector<uint8_t> welcome, state;
        uint32_t pieces = 0, start = 0, ack = 0;
        uint64_t heard = 0, sent = 0;
        // (the chat with it, as a link's: the lines it hasn't said it has, and those from it, all before heardUpTo)
        std::deque<Line> unheard;
        uint32_t said = 0, heardUpTo = 0;
        uint64_t saidAt = 0;
        bool toldMuted = false;
    };
    std::vector<Viewer> viewers;
    bool viewersHear = true, viewersSpeak = true; // (SpectatorChat)
    std::vector<std::pair<std::string, NetAddress>> invitedViewers;
    std::array<WatchInput, kWatchFrames> watchInputs{};
    uint64_t watchStart = 0, watchUpTo = 0, watchSent = 0;
    std::string watchToken;
    bool watchModeChanged = false;

    uint64_t watchAsked = 0;
    void WatchPacket(const uint8_t *data, size_t size, const NetAddress &from);
    void WatchSend();
    void WatchCapture(Port &port);
    void WatchService();
    // How this machine connected, told to the online service once, 10 seconds into the match (no addresses, no names):
    // for finding out why matches go through the relay (the service's stats page)
    void Report(uint64_t now);
    // A relayed match keeps trying the direct way, as the two routers may let it through once both have sent: a probe
    // to the other side's told addresses every second, straight from the game's socket. The first that comes back moves
    // the match off the relay (RelaySocket::Through then sends straight to it)
    void TryDirect(uint64_t now);
    RelaySocket socket;
    // (the handshake: the hello or the welcome, sent again until answered)
    std::vector<uint8_t> greeting;
    uint32_t build = 0;
    uint64_t began = 0, sent = 0;
    bool hostIn = false;
    void Hello();             // (joining: the hello, with the people here and the service's number for this machine)
    void Welcome(Port &port, const std::vector<uint8_t> *snapshot = nullptr, uint32_t start = 0); // (hosting: the welcome, and the game as it is, for those who come)
    int joinPort = 0;
    void StartAt(int frames);
    // The game as the match begins: the host's, sent to each joining machine in pieces (compressed), which it takes as
    // its own; so all begin exactly alike, the first time and after a reconnect
    static constexpr size_t kChunk = 1024;
    std::vector<uint8_t> state;   // (compressed)
    size_t stateSize = 0;         // (as it was)
    uint32_t chunks = 0, chunksHad = 0; // its pieces, and (joining) how many this machine has
    uint64_t chunkSent = 0;
    bool welcomed = false;        // (joining: the welcome has come, the state is coming)
    bool stateHad = false;        // (joining: ... and has come: the start is waited for)
    std::vector<bool> had;        // (joining: the pieces that have come)
    // The introduction (online/): this side's address as the internet sees it (asked of STUN servers, from the
    // socket the match uses), then the service asked for a code (hosting) or the host's addresses (joining by code),
    // then (hosting) asked until everyone has joined; then each side sends to the other's addresses (a host's
    // packets open the way through its router for the others' hellos)
    struct HttpAnswer {
        int status = 0; // (0: no answer)
        std::string body;
    };
    enum class Intro { Off, Stun, Asking, Polling, Done } intro = Intro::Off;
    std::string joinCode; // (joining by a code: it, as typed)
    uint32_t ticket = 0;  // (joining by a code: the service's number for this machine, said in the hello)
    std::future<std::vector<NetAddress>> stunLookup;
    // (the relay: its server and credentials, asked of the service (GET /v1/relay) as STUN is; then the allocation,
    // waited for a moment before the addresses are said. Settings::relay)
    struct RelayGrant {
        bool ok = false;
        std::vector<NetAddress> servers;
        std::string where, user, password, why;
    };
    std::future<RelayGrant> relayLookup;
    // (the router's forward (portmap.h): asked for on another thread as the STUN servers are, waited for as long as
    // they are, and taken away as the match is over)
    std::future<portmap::Mapping> forwardLookup;
    portmap::Mapping forward;
    bool forwardTold = false;
    bool relayAsked = false, relayTold = false, relaySaid = false;
    uint64_t relayAskedAt = 0, relayStartedAt = 0;
    std::vector<NetAddress> stunServers;
    std::array<uint8_t, 12> stunId{};
    uint64_t stunBegan = 0, stunSent = 0;
    std::string seenAs; // ("IP:PORT")
    // (each STUN server's answer, by stunServers' order: where it saw this socket's packets come from, "" until it
    // answers; and when the first came. Two that differ: a strict router, StrictNetwork)
    std::vector<std::string> stunSeen;
    uint64_t stunFirst = 0;
    int strict = -1; // (1: the servers saw two ports, 0: the same, -1: not known)
    bool stunSaid = false; // (the check's end said in the log)
    std::future<HttpAnswer> asking, watchAsking, reportAsking;
    uint64_t reportAt = 0;
    bool reported = false;
    uint64_t askedAt = 0;
    uint64_t codeAt = 0; // (hosting: when the code was had, for how often it is asked about: Introduce)
    std::string secret;
    std::string invitation; // (hosting, --net-invite) what the service said came of it: Invitation()
    std::string crossed;    // (... "crossed": the code of the invited player's match to join instead: Crossed())
    std::vector<NetAddress> candidates; // (joining: the host's addresses; hosting: those of each who joined by the code)
    std::vector<std::string> told;      // (hosting: the addresses of those, as the service said them)
    // (hosting: the service's numbers for those who joined by the code, and when each was first said, or that it came
    // or went; those that went before the match began, or never came, to be said to the service, which then has room
    // for others)
    static constexpr uint64_t kCame = UINT64_MAX - 1, kWent = UINT64_MAX;
    std::map<uint32_t, uint64_t> tickets;
    std::vector<uint32_t> gone;
    std::vector<uint32_t> polledGone; // departures in the outstanding poll; retained in gone until acknowledged
    int toldPlayers = 0, toldHere = 0; // (hosting: the match's players and the host's, as the service was told them)
    uint64_t punchedAt = 0;
    uint64_t candidatesAt = 0; // (hosting: when the last of them was told)
    static constexpr uint64_t kRelayAfter = 3000; // (ms the direct ways are given before the relay's is tried for them)
    void Punch(uint64_t now);  // (hosting: packets to those who joined by the code, which open the way for their hellos)
    // (joining by a code) the host's packet came from an address the service didn't say: a strict router gives each
    // place it sends to a port of its own, so this is the port that reaches the host from here. The hello goes there too
    static constexpr size_t kMostLearned = 8;
    size_t learned = 0;
    void Punched(const NetAddress &from);
    // (hosting, waiting: a STUN server asked every 15 seconds, or the router forgets the port the others were told; and
    // when the answer is another address, `moved`: the service is told it, with the same code)
    static constexpr uint64_t kKeepOpen = 15000;
    NetAddress seenBy; // (the server seenAs is from)
    bool keeping = false, moved = false;
    void AskStun(uint64_t now);
    void KeepOpen(uint64_t now);
    bool Introduce(uint64_t now, std::string &error);
    bool TakeStun(const uint8_t *data, int size, const NetAddress &from);
    std::string Addresses() const; // (this side's, as JSON)

    // The match: the players it is for (4 in tag team's 2 vs 2), and each machine's people and players
    int needed = 2;
    int people = 1; // (this machine's)
    int MatchPlayers() const;
    int PeopleHere() const;
    int machines = 2, local = 0;
    struct Seats {
        int people = 1;
        std::array<int, kMostSeats> players{};
        std::string name;
    };
    std::array<Seats, kMostMachines> roster{};
    // (the seats: as the match began or as last confirmed, and the changes since, each from its frame on; SeatsAt is the
    // layout a frame is run with, and the roster says the one of the frame last run)
    Layout seatBase{};
    bool seatBaseSet = false;
    std::map<uint64_t, Layout> seatChanges;
    const Layout &SeatsAt(uint64_t at) const;
    void NoteSeats(int machine, uint64_t at, const std::string &text);
    void Assign(); // (hosting: the players handed out, as the match begins)
    std::vector<uint8_t> Start(int machine) const; // (hosting: the start, for a joining machine)
    int delay = kDefaultDelay;
    std::array<int, kMostMachines> delays{}; // (each machine's input delay: DelayOf)
    std::array<int, kMostMachines> aheads{}; // (each machine's run-ahead: AheadOf)
    std::array<int, kMostMachines> earlies{}; // (... and its Early frame: EarlyOf)
    std::array<int, kMostMachines> lesses{};  // (... and its One frame less: OneLessOf)
    int spectatorsSaid = 0;     // (joining: the host's spectators, as its controls last said: SpectatorCount)
    bool widescreenOff = false; // (hosting: widescreen off for the match, a joining machine having it off: WidescreenOff)
    uint64_t rollbackSecond = 0;              // (Rollbacks: the second counted, its rollbacks and their most frames,
    int rollbackCount = 0, rollbackMost = 0;  //  and the last whole second's)
    int rollbackLastCount = 0, rollbackLastMost = 0;
    void RollbackSecond(uint64_t now);
    void Delays(); // (the match begins: each machine's controls known from its own delay on)
    // A machine's controls for a frame: each of its players'
    using Controls = std::array<uint16_t, kMostSeats>;
    std::array<std::array<Controls, kInputs>, kMostMachines> inputs{};
    std::array<uint64_t, kMostMachines> upTo{}; // each machine's controls are known for the frames before this
    bool holding = false;     // (Frame's `hold`: upTo[local] a frame short of the controls there are)
    uint64_t Slowest() const; // (the least of the other machines')
    // A machine this one talks to: for the host, each joining machine; for a joining machine, the host
    struct Link {
        NetAddress address;
        int machine = 0;
        std::string name;
        int people = 1;
        uint32_t ticket = 0;
        uint32_t who = 0;          // (ArcadeRecomp: its own number, 0: a copy that does not know the lobby)
        int delay = kDefaultDelay; // (its input delay, as its hello said)
        int runAhead = -1;         // (... and its run-ahead)
        int early = -1;            // (... and its Early frame)
        int oneLess = -1;          // (... and its One frame less)
        uint64_t lastHeard = 0, greeted = 0;
        uint32_t chunksHad = 0;  // (hosting: the pieces of the state it has)
        int setTarget = 0;
        std::array<int, 2> setScore{};
        bool setReady = false;
        bool started = false;    // (hosting: its controls have come since the match began)
        std::array<uint64_t, kMostMachines> has{}; // how far it has each machine's controls (the frames before)
        uint64_t frame = 0;      // the frame it was on, last heard
        double ahead = 0, theirAhead = 0; // (keeping time with it: how far ahead of it this machine is, and its own idea)
        std::map<uint64_t, uint32_t> hashes;
        uint32_t echo = 0;       // its time on its last packet
        uint64_t echoAt = 0;     // ... and when it came, ours
        double ping = -1;
        uint64_t relayNoted = 0, relayHeard = 0; // (the last "through a relay" said to it, and heard from it: kRelay)
        uint64_t madeAt = 0; // (when its first packet made the link: the connection report)
        uint64_t triedDirect = 0, offRelayAt = 0; // (the last try at a direct way, and when one was found: Netplay::TryDirect)
        bool wasRelayed = false;
        double jitter = 0;       // (how far its times there and back differ from `ping`, on average)
        int farthest = 0;        // (from the host) the longest ping of the other joining machines to it, ms
        // (the chat to it: the lines it hasn't said it has, and when they were last sent; and the lines from it, all
        // those before this number)
        std::deque<Line> unheard;
        uint32_t said = 0, heardUpTo = 0;
        uint64_t saidAt = 0;
    };
    bool LinkRelayed(const Link &link, uint64_t now) const; // (its packets go, or come, through a relay)
    std::vector<Link> links;
    Link *LinkFrom(const NetAddress &from);
    int LinkPing(const Link &link) const;
    // (hosting: those still waited for: how many more players)
    int Wanted() const;
    void SayWaiting();
    struct Kept {
        std::vector<uint8_t> state; // the game before the frame
        std::array<Controls, kMostMachines> used{}; // each machine's controls it was run with
        uint32_t hash = 0;          // the game after it, last run (when hashed)
        FirstTo::Frame result;     // replaced on rollback; scored only when this frame is confirmed
        // (match replays, Port::MatchConfirmed: whether a round was being fought before it, whether the game ran, not
        // stopped by a player's menu, and whether an event changed the game itself)
        bool fighting = false, ran = true, changed = false;
    };
    std::array<Kept, kKept> kept;
    uint64_t confirmed = 0;  // the frames before this were run with every machine's real controls
    uint64_t current = 0;    // the frame running now
    struct OurHash {
        uint32_t hash = 0;
        unsigned compared = 0; // (the links it has been compared with)
    };
    std::map<uint64_t, OurHash> ourHashes;
    uint64_t lastHashFrame = 0; uint32_t lastHash = 0; // (ours, sent with every packet)
    int waitTicks = 0; // clock correction remaining in the current 60-frame interval
    uint64_t waitedAt = 0; // last simulation frame where a clock correction was applied
    uint64_t controlsSentAt = 0, controlsSentFrame = UINT64_MAX;
    std::array<uint64_t, kMostMachines> controlsSentUpTo{};
    // (for the report)
    uint64_t rollbacks = 0, rerun = 0, waits = 0, predictionWaits = 0, lastReport = 0, reportedRollbacks = 0;
    int mostRerun = 0;
    double worst = 0;  // the longest a frame took, its rollback with it (seconds)
    uint64_t over = 0; // ... and how many took longer than a frame's time

    // (tests: packets held back, and when they go)
    struct Late { uint64_t due; NetAddress to; std::vector<uint8_t> data; };
    std::deque<Late> late;
    uint64_t random = 0x2545F4914F6CDD1Dull;

    // (the chat: this machine's lines and those passed on, to each link and (hosting) each spectator; the lines heard,
    // not taken yet: by machine, or -1 and the line with its spectator's name before it)
    std::vector<std::pair<int, std::string>> heard;
    void Queue(int from, const std::string &text, const Link *exceptLink, const Viewer *exceptViewer = nullptr,
               const std::string &name = "");
    void HearSpectator(const std::string &name, const std::string &text);
    void SendChat(uint64_t now);
    // (events: each player's, by the frame they happen before; this side's waiting for its next frame; the earliest
    // frame an event came for that has been run already; those to say)
    std::map<uint64_t, std::string> events[kMostMachines];
    std::vector<std::string> commanded;
    uint64_t eventFrom = UINT64_MAX;
    std::vector<std::pair<int, std::string>> eventNotices;

    // (ArcadeRecomp, the lobby)
    bool startAsked = false, begun = false;
    int asked = 0, placesSaid = 0;
    uint32_t who = 0;               // (this machine: the same number from each of its addresses, in the hello)
    std::vector<Guest> said;        // (joining: Guests)
    struct Caller { NetAddress address; uint64_t heard = 0, told = 0; };
    std::vector<Caller> callers;    // (hosting: at the door, waiting for the host's answer or for a place)
    std::vector<Caller> removed;    // (hosting: those the host removed, to be told again if they did not hear it)
    int Told() const;               // (the players the service is told, which lets in as many by the code)
    void Refuse(const NetAddress &to, const std::string &why, int times = 1);
    void GiveBack(uint32_t ticket); // (their place at the service is free again)

    void SendTo(const NetAddress &to, const std::vector<uint8_t> &packet);
    void SendAll(const std::vector<uint8_t> &packet, const Link *except = nullptr);
    void SendInputs(uint64_t now);
    void SendInputs(Link &link);
    void Pump();
    void Take(Link &link, const uint8_t *data, size_t size);
    void End(const std::string &why, bool failure, const Link *from);
    void Run(Port &port, uint64_t at, bool drawing);
    std::array<uint16_t, 4> shownWith{}; // (ShownFrame: Machine::kMaxPlayers, netplay.cpp)
    bool shownRan = false;
    void Compare();
};

} // namespace port
