// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The wireless play of PSPs ("ad hoc") for the PPSSPP windows this launcher starts (ag_psp.cpp). PPSSPP finds the other
// players through two servers: one knows who is in which group, the other carries what the games say to each other. Both
// are here, inside the launcher's helper, on an address that only this PC can reach.
//   several PSPs on this PC   every window comes to this server
//   an online match           the host's helper has the server. The other side's helper has only the door: what comes in
//                             there goes through the match's own line (Tunnel over Stream) to the host's server
// The protocols are PPSSPP's own: the group server's of PRO Online, and the "aemu postoffice" relay.
#include "ag_link.h"
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ag::adhoc {
constexpr int kGroups = 27312, kPost = 27313;   // (PPSSPP has no setting for them)
constexpr size_t kFull = 256 * 1024;            // so much waits in one connection, then its sender has to wait

// One connection, as the server sees it: over a socket of this PC, or through a match's line
struct Wire {
    std::string in, out;      // what the other end said; what it is told
    bool gone = false;        // the other end closed it (what it said before still counts)
    bool close = false;       // this end is done with it: it is closed when all of `out` is on its way
};
using WireP = std::shared_ptr<Wire>;
using Come = std::function<void(WireP, bool post)>;

class Server {
public:
    void come(WireP w, bool post);   // a new connection. post: to the one that carries the games' data
    void run();                      // reads what was said, answers and passes on; to be called often
    int together() const;            // the PSPs in the fullest group
private:
    struct User {
        WireP w;
        bool in = false, leave = false;
        std::string mac, name, game, group;
        uint32_t number = 0;         // PPSSPP knows the others by an "ip". Here each has a number of its own
    };
    struct Post {
        WireP w;
        int kind = -1, state = 0;    // state of a connecting one: 0 looks for the listener, 1 waits for its yes, 2 together
        std::string from, to;        // address and port
        Post *peer = nullptr;
        uint64_t came = 0;
        bool leave = false;
    };
    void user(User &u);
    void out_of_group(User &u);
    void into_group(User &u, const std::string &name);
    bool post(Post &p);              // false: nothing more to do now
    void end(Post &p);
    std::vector<std::unique_ptr<User>> users;
    std::vector<std::unique_ptr<Post>> posts;
    std::map<std::string, std::string> bssid;   // a group's own address, as long as somebody is in it
    std::map<std::string, Post *> known;        // by what they are and their address
    uint32_t numbers = 0;
};

// The two ports on this PC
class Door {
public:
    Door() = default;
    Door(const Door &) = delete;
    ~Door();
    bool open(Come c);
    const std::string &address() const { return at; }
    void run();
    void wait(int ms);               // until something comes in, but not longer
private:
    struct Line { Sock s; WireP w; uint64_t ending = 0; };
    Sock door[2] = { INVALID_SOCKET, INVALID_SOCKET };
    std::vector<Line> lines;
    std::string at;
    Come come;
};

// Bytes in their order and without a gap, over packets that may be lost, doubled or late
class Stream {
public:
    static constexpr size_t kPiece = 1180;      // of data in a packet
    int ping = 60;                              // ms there and back, as it is measured elsewhere
    size_t room() const { return keep.size() < 2 * kFull ? 2 * kFull - keep.size() : 0; }
    void put(const std::string &bytes) { keep += bytes; }
    std::string take() { std::string t; t.swap(ready); return t; }
    void came(const uint8_t *p, size_t n, uint64_t now);
    bool next(std::string &packet, uint64_t now);   // a packet to send now; to be called until there is none
    uint64_t again = 0;                         // pieces sent more than once because they were lost
private:
    struct Early { std::string data; uint64_t when; };
    std::string keep, ready;                    // sent or not, but not known to be there yet; there, not taken
    uint64_t base = 0, sent = 0, got = 0;       // of all bytes: known to be there, sent once, received
    std::map<uint64_t, Early> early;            // came before what is in front of it
    std::map<uint64_t, uint64_t> mended;        // pieces that were lost, and when they were sent again
    std::deque<std::pair<uint64_t, uint64_t>> lost;
    size_t early_bytes = 0;
    double window = 48 * 1024, calm = kFull;    // how much may be on its way; above `calm` it grows slowly
    uint64_t moved = 0, said = 0, told = 0, slowed = 0;
    double patience = 1;
    bool owe = false;
};

// The connections of the joining side, as many as there are, through one Stream
class Tunnel {
public:
    explicit Tunnel(Server *host) : server(host) {}   // nullptr: the joining side
    void come(WireP w, bool post);                    // joining side: a connection of this PC
    void run(Stream &line);
    void end();                                       // the line is gone, and with it every connection over it
    bool broken = false;                              // the other side said something that makes no sense
private:
    struct Channel {
        WireP w;
        bool post = false, said_open = false, said_close = false, heard_close = false;
        uint64_t sent = 0, taken = 0;                 // ours; how much of it the other side has passed on
        uint64_t got = 0, told = 0;
    };
    std::string &from(Channel &c) const { return server ? c.w->out : c.w->in; }
    std::string &to(Channel &c) const { return server ? c.w->in : c.w->out; }
    static void frame(std::string &out, int channel, int what, const char *p, size_t n);
    Server *server;
    std::map<int, Channel> channels;
    int last = 0;
    std::string in;
};
uint64_t clock_ms();
}
