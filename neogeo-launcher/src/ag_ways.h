// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Two opposite ways held at once, such as left and right. The stick of a cabinet and the cross of a controller cannot do it, but two
// keys can, and a cross and a stick together. Games are not made for it: Metal Slug 5 turns its soldier round and round then and
// never comes out of it. So a game gets only one of the two, the one pressed last. Pressed in the same moment: neither.
// For C and C++, the same for every engine: main.c (Neo Geo), ag_pads.cpp and ag_core.cpp. Each player has their own AgWays.
typedef struct { unsigned char was[2], keep[2]; } AgWays;
// the bits from `at` on are up, down, left, right
static inline unsigned ag_ways(AgWays *w, unsigned held, int at)
{
    for (int i = 0; i < 2; i++, at += 2) {
        const unsigned now = held >> at & 3u;
        if (now == 3 && w->was[i] != 3) w->keep[i] = (unsigned char)(w->was[i] ? w->was[i] ^ 3 : 0);
        w->was[i] = (unsigned char)now;
        if (now == 3) held = (held & ~(3u << at)) | (unsigned)w->keep[i] << at;
    }
    return held;
}
