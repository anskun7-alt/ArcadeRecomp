# May this be sold? The licence check

Looked through on 29 December 2026: everything in the package of version 0.8 and its source. In short: **the program may be
sold, but not yet as it is.** The six points under "Before it is sold" come first. This is a careful reading of the
licences, not a lawyer's advice; before the first sale one should read it.

What selling means here: nearly everything is under the GNU GPL. It allows selling. Whoever buys the program also gets its
source, and may pass both on. So what can be sold well is the convenience: ready to use, support, online play, updates.

## What is in order

- **No game, no BIOS and no cover art is in the package or in the source.** The lists of all files were searched for everything that
  could be one (by name and kind, not byte by byte): the MSX files are C-BIOS, a free replacement; what Dolphin, PCSX2 and PPSSPP bring was made by their own people (but see 4). The
  source has no picture or sound of a game, only our logo and icons and the shaders' own pictures.
- **The Capcom parts hold no translated game program.** They are built as interpreters: the game's program comes from the
  player's file. Every test start says so ("cpu: interp"). A build with translated code (`scripts/cps_play_folder.sh`) is for
  one's own PC and may never be passed on.
- **The engines for the older consoles** are all under licences that allow selling and fit together. Parts that did not were
  taken out before: `scripts/build_cores.sh` says which.
- **The list of picture widths from FinalBurn Neo is gone** (its licence forbids selling). The launcher now finds the width in
  the game's own picture. The other lists come from MAME files under the BSD licence, are made from the engines' own lists (GPL), or
  hold only names, sizes and checksums. All of that may be sold.
- **CPS-1 timing:** two things were learnt from a project that forbids selling (Coin-Op Collection, CC BY-NC): how a chip behaves,
  and measurements. By cps2recomp's own notes none of its code or files is here. How a chip behaves is free to use.

## Before it is sold

| | What | Why | What to do |
|---|---|---|---|
| 1 | **Nintendo 64 picture part (GLideN64)** | It is under version 2 of the GPL only; our launcher is under version 3, and both run in one program. The two versions do not fit together. RMG, where it comes from, has the same difficulty. It concerns free copies too. | One permission is enough. Either GLideN64's makers say "or any later version", or cps2recomp's author allows the online play code (`neogeo-launcher/src/net`) under version 2 as well: it is the only part of our player that is version 3 and not ours. If neither: another picture part, or a Nintendo 64 program without that code |
| 2 | **Source of the engines** | Who sells programs under the GPL has to offer their source themselves. Today the package only names the makers' addresses for MAME, Dolphin, PPSSPP, PCSX2, melonDS, Flycast, ScummVM, openMSX and the Nintendo 64 parts. | A third file beside the download with exactly those sources |
| 3 | **Sonkun's picture filters** (810 files in `shaders/sonkun`) | They are in the source "with the author's permission". Nothing says that it covers selling. | **Left out of the package after 0.8**, with all the other filters: the part that draws them (`librashader.dll`) is not in it either. Before they come back: ask, or bring back only guest's and crt-royale's |
| 4 | **PCSX2's `patches.zip`** and **PPSSPP's replacement letters** (`flash0/font`) | Neither says under which licence it is. | Leave `patches.zip` out (try some games without it first); ask PPSSPP's makers about the letters |
| 5 | **Cover art** | The launcher fetches it from the libretro collection when a game is added. The pictures belong to the games' publishers. | Off in the sold version, or only after the player says yes; own pictures stay possible |
| 6 | **Names** | "MAME" is a registered trademark and its name may only be used with permission. Neo Geo, PlayStation, Capcom, Nintendo and the games' names belong to their owners. | Never in the product's name, its logo or its advertising as if it came from them. Saying plainly what a player's own files must be is a different thing. Have this one read by the lawyer above all |

Also to be clear about:

- **Rewritten routines.** cps2recomp has routines written by hand after reading the games' programs (`cps2recomp/games/*/src`), and
  Capcom's sound program written anew in C++ (`cps2recomp/sound/driver.cpp`). No bytes of the games are in them but the 29 letters
  of a version text. Whether that is free of Capcom's rights is a question for the lawyer, not for this check.
- **The online service** has to be our own before anybody pays for the program: today's package uses another author's.
- **The authors.** ArcadeRecomp, cps2recomp and neogeo-launcher have authors of their own. The licences allow selling without asking;
  asking them is still right, and the official release waits for the project's OK.

## What a player must bring

Their own games, and for some systems the system's own program file (BIOS). The pages "What can I add?" in the launcher say for each
system what is needed, how the file must look and what happens after it was added. No page may tell where to download games.

## How to check a new version

1. `scripts/pilot_package_files.txt` names every file of the package. A new one needs a line in `scripts/PILOT-NOTICES.txt`.
2. Search the whole package and the source for `non-commercial`, `noncommercial`, `by-nc`, `not be sold`, `personal use`. Only the
   texts of the GPL themselves, cps2recomp's note on the CPS-1 timing and the comments in `build_cores.sh` may be found.
3. A new engine: is its licence version 3, or version 2 **or later**? Version 2 alone fits only a program of its own.
4. No name of a game file, no BIOS, no cover: compare the list of files with the one before.
