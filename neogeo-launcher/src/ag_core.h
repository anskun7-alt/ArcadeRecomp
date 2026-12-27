/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#ifdef __cplusplus
#include "ag_tape.h"
#include <string>
#include <vector>
/* an online match in this process (ag_online.cpp). words: those that would start the game (--ag-core ...) */
void ag_core_match(ag::online::Tape &tape, int me, const std::vector<std::string> &words, bool &was_on, std::string &why);
extern "C"
#endif
/* --ag-core: a game played by a libretro core in this launcher's own window (ag_core.cpp) */
int ag_core_main(int argc, char **argv);
