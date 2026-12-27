/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
/* One player's controls for one window of another program (ArcadeRecomp). The launcher's helper (ag_play.cpp) keeps them
   in a piece of memory it shares with that program, and pad_link.c, a library with the name of Windows' own controller
   library, lies beside the program and answers from there. The memory's name is in AG_PAD_LINK. */
#include <stdint.h>
#define AG_PAD_LINK_MAGIC 0x32504741u   /* "AGP2" */
typedef struct AgPadLink {
    uint32_t magic;
    volatile uint32_t count;            /* one more after each change; odd while it is written */
    uint16_t buttons;                   /* as XINPUT_GAMEPAD has them, and 0x400 for the guide button */
    uint8_t trigger[2];
    int16_t stick[4];                   /* left x and y, right x and y: right and up are positive */
    volatile uint32_t asked;            /* one more each time the program asks: it is there, and it reads */
    volatile uint32_t shakes;           /* one more each time the program sets the motors */
    uint16_t shake[2];                  /* strong and weak */
    volatile uint32_t beat;             /* the launcher's helper is there: one more each time it looks */
    volatile uint32_t hold;             /* 1: the window stays until the helper has kept the game's place */
    volatile uint32_t leaving;          /* one more each time the player closes the window meanwhile */
} AgPadLink;
