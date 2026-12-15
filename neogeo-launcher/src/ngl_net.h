/* ArcadeRecomp: online play for the Neo Geo Launcher. The rollback and the network are cps2recomp's
 * port/netplay.cpp (src/net/, GPL-3.0), unchanged; ngl_net.cpp puts the Neo Geo machine behind what it expects
 * (a frame with every player's controls, the state kept and put back, a hash). Used by main.c.
 *
 *   --host [PORT]            wait for the other player (UDP port 7845 unless said); this side is player 1
 *   --join ADDRESS[:PORT]    go to the host; this side is player 2
 *   --net-delay N            frames this side's own controls are held back (0-8; more: fewer rollbacks)
 *   --net-name NAME          this player's name
 * From the launcher's Online page (connection codes, online_code.h):
 *   --net-peer A:P[,A:P...]  the other player's addresses, with --host or --join (--join then needs no address)
 *   --net-local PORT         joining: this side's own UDP port
 *   --net-forward on|off     with --net-peer: the home router asked to open the port (UPnP or NAT-PMP) for the
 *                            match, and to close it after; off unless said
 *   --net-result FILE        why a match could not be made, written there; the game then ends instead of being
 *                            played alone
 * Tests:
 *   --net-fake LAG:JITTER:LOSS   each packet sent late by LAG ms, give or take JITTER, LOSS in a hundred lost
 *   --net-auto SEED          this side's controls made up (changing every few frames) instead of read
 *   --net-hash FILE          each frame's hash once every player's real controls are known
 *   --net-pads FILE          ... and those controls, for --net-replay
 *   --net-replay FILE        offline: the frames of a --net-pads file played straight through, with --net-hash */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool hosting;
    const char *address;   /* joining: the host's, "192.168.1.20" or "192.168.1.20:7845" */
    int port;              /* hosting: the UDP port (0: the default) */
    int delay;
    const char *name;
    int fake_lag, fake_jitter, fake_loss;
    const char *hash_log, *pads_log;
    /* The launcher's connection codes (online_code.h): the other player's addresses, "1.2.3.4:7845,192.168.1.5:7845",
       which the two players passed each other. Both sides then send to each other at once, which opens most home
       routers without a forwarded port. local_port: joining, this side's own UDP port (the one its code was made for). */
    const char *peers;
    int local_port;
    bool forward;          /* the home router asked to open the port for the match (UPnP / NAT-PMP), and to close it after */
    /* The match service (cps2recomp's online/ Worker, on OUR OWN address: never its author's), "https://...". With
       it the host is given a short code (K7Q-M2X) that the game shows, and --join takes that code: the same way
       a cps2recomp game connects. NULL or "off": none. */
    const char *service;
} NglNetSettings;

/* The socket opened, and the wait for the other player begun. false: it did not go, as `error` says */
bool ngl_net_begin(const NglNetSettings *s, char *error, size_t error_size);
/* Each tick until it is not 0. 0: still waiting (`text`: for what); 1: the match is on; -1: it failed (`text`: why) */
int ngl_net_waiting(char *text, size_t text_size);
/* While waiting as the host with a match service: the match's code as said ("K7Q-M2X"), "" until it is known */
const char *ngl_net_code(void);
/* Each tick of the match: what has come in is read. false: this tick must wait for the other side */
bool ngl_net_ready(void);
/* One frame of the match with this side's controls (bits NGI_UP.., input.h): a rollback first if a guess was wrong */
void ngl_net_frame(unsigned controls);
/* The sound of the frames shown since last asked (44.1 kHz stereo); returns the frames written */
int ngl_net_take_sound(int16_t *out, int max_frames);
/* NULL while the match goes on, else why it is over; and whether that is a failure (the games came apart, the
   other side lost) */
const char *ngl_net_ended(void);
bool ngl_net_failed(void);
bool ngl_net_active(void);
int ngl_net_player(void);             /* this side's player, 0 or 1 */
uint64_t ngl_net_frames(void);        /* frames of the match run */
void ngl_net_status(char *text, size_t text_size);   /* "PING 23 MS  DELAY 1" */
/* The match left (the other side is told), and a last line on how it went */
void ngl_net_end(void);

/* --net-replay: the controls of the next frame of a --net-pads file; false at its end */
bool ngl_net_replay_open(const char *pads, const char *hash_log);
bool ngl_net_replay_frame(void);
void ngl_net_replay_close(void);

/* What ngl_net.cpp needs of main.c: one frame run with these controls (players[0], players[1]), drawn or not */
void ngl_net_step(const uint16_t *players, bool draw);
const char *ngl_net_game_id(void);
const char *ngl_net_signature(void);

#ifdef __cplusplus
}
#endif
