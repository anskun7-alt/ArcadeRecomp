# The engines: what plays which machine, how fast, and how to add one

For developers. What comes next is in the plan, [ALPHA-4-HANDOFF.md](ALPHA-4-HANDOFF.md), chapters "Every machine in one
launcher", "The main goal: one engine for every game", "Speed plan" and "Size plan".

## Engines that are libraries in our player

One player, `neogeo-launcher/src/ag_core.cpp`, runs them all: window, sound, keys, controllers, AG Menu (F1), saving (F5, F9),
Continue, the picture for the library. An engine is one file in the folder `cores`. The table of machines is
`neogeo-launcher/src/ag_machines.cpp`. Every game runs in a second copy of the launcher, so the library stays open if an
engine fails.

| Machine | Files | Engine, commit | Licence | Its file, in a ZIP |
|---|---|---|---|---|
| NES | `.nes` `.unf` `.unif` | Mesen `db07fcfc` | GPL-3.0 | 1.25 MB |
| Super Nintendo | `.sfc` `.smc` `.swc` `.fig` | bsnes `f9344df7` | GPL-3.0-or-later | 1.00 MB |
| Game Boy, Color, Advance | `.gb` `.sgb` `.gbc` `.cgb` `.gba` `.agb` | mGBA `0756cfb0` | MPL-2.0 | 0.61 MB |
| Mega Drive | `.md` `.gen` `.smd` `.bin` | BlastEm `efdf9c90` | GPL-3.0-or-later | 0.88 MB |
| Master System, Game Gear, SG-1000 | `.sms` `.gg` `.sg` | Gearsystem `113f02eb` | GPL-3.0-or-later | 0.51 MB |
| Neo Geo Pocket, Color | `.ngp` `.ngc` `.ngpc` `.npc` | Beetle NeoPop `a50d5ac2` | GPL-2.0-or-later | 0.17 MB |
| WonderSwan, Color | `.ws` `.wsc` | Beetle WonderSwan `77d26500` | GPL-2.0-or-later | 0.11 MB |
| PC Engine | `.pce` `.sgx` | Beetle PCE `b20b1feb` | GPL-2.0-or-later | 0.61 MB |
| Atari 2600 | `.a26` `.bin` | Stella `ae8b78a0` | GPL-2.0-or-later | 1.99 MB |
| Atari 7800 | `.a78` | ProSystem `8a880142` | GPL-2.0-or-later | 0.05 MB |
| PlayStation | `.cue` `.chd` `.pbp` `.iso` | PCSX ReARMed (`scripts/build_ps1.sh`) | GPL-2.0-or-later | 0.8 MB |
| Atari Lynx | `.lnx` `.lyx` `.o` | Handy `bc55d462` | zlib | 0.15 MB |
| Atari Jaguar | `.j64` `.jag` | Virtual Jaguar `fe9b5a01` | GPL-3.0 | 0.83 MB |
| ColecoVision | `.col` `.cv` | Gearcoleco `b67899a6` | GPL-3.0-or-later | 0.55 MB |
| Vectrex | `.vec` | vecx `12140f79` | GPL-3.0 | 0.03 MB |
| Virtual Boy | `.vb` `.vboy` | Beetle VB `3d8052cf` | GPL-2.0-or-later | 0.14 MB |
| Pokémon mini | `.min` | PokeMini `132111b7` | GPL-3.0-or-later | 0.10 MB |
| Game & Watch | `.mgw` | GW `864cffd1` | zlib | 0.21 MB |
| Sega CD | `.cue` `.chd` `.iso` | ClownMDEmu `a4e557c7` | AGPL-3.0-or-later | 0.30 MB |
| Saturn | `.cue` `.chd` `.ccd` | Yabause `80f30ebb` | GPL-2.0-or-later | 0.56 MB |
| DOS | a ZIP with DOS programs, `.dosz` | DOSBox Pure `9f829672` | GPL-2.0-or-later | 1.80 MB |
| Sega 32X | `.32x` | BlastEm, as for the Mega Drive | | |
| PC Engine CD | `.cue` `.chd` | Beetle PCE, as for the PC Engine | | |

**What a file is.** A game is known by what is in its file, or by the ending. Atari 2600 games say nothing about themselves, and
many other files end in `.bin` too: such a file is taken when you add it with "+ Add games", not when it only lies in the games
folder. With the ending `.a26` both ways work. A disc says itself which machine it is for (`ag_discs.cpp`): PlayStation 1 and 2,
PSP, Dreamcast, Saturn, Sega CD, PC Engine CD, Neo Geo CD, GameCube and Wii. A disc of a machine that is not in the launcher is
named, and not listed as something else.

**Packed files.** Games of cartridges start from a ZIP, `.7z` or `.rar`, one or many. A disc in one, or in a download that unpacks
itself (`.exe`), is unpacked once into `user/cache/neogeo-launcher/unpacked`, when the drive has the room for it and 1 GB more.
Programs in such a file are never unpacked and never started: the `.exe` itself is only read, as a packed file. A file cut short,
damaged or with a password gives a message and no game. A BIOS that lies beside the game in it is kept for its machine. When a
game is taken off the list, its unpacked copy goes and the player's file stays.

**System files.** ColecoVision, Vectrex, 32X (three files), PC Engine CD and PlayStation 2 need a BIOS. None is in the package. The
player adds their own like a game, under any name, also in a ZIP: it is known by its contents (`ag_bios.cpp`), and the tab "Missing" names the
file a game waits for. The others need none.

**What was changed in an engine.** They are built as their makers publish them, but for what may not be passed on under our
licence, and two faults:

- Gearsystem: the extra sound chip of the Japanese Master System is silent, because the code that plays it may not be used
  commercially and our licence allows that to everybody. The few Japanese games with extra music play without that part.
- Beetle VB: its floating point code (SoftFloat 2b) gives way to Mednafen's own. 3,000,000 pairs of numbers gave no difference.
- Handy: the part that opens a cartridge's locked start had no licence. Ours does the same sum; 20,000 starts gave no difference.
- vecx: the Vectrex system ROM is not built in, the player's file is read. A saved game was written 8 bytes past its end on
  Windows and did not come back exactly: both are put right.
- Virtual Jaguar: Atari's boot ROMs are empty, its own start is used.

The patches are in `scripts/cores/`.

## Engines that are programs of their own

| Machine | Files | Program | Licence |
|---|---|---|---|
| Other arcade games | the ZIP as MAME names it | MAME 0.289 | GPL-2.0-or-later |
| Wii, GameCube | `.iso` `.rvz` `.wbfs` `.gcm` `.wia` `.ciso` `.dol` | Dolphin 2612 | GPL-2.0-or-later |
| Nintendo 64 | `.z64` `.n64` `.v64` | RMG 0.9.1 | GPL-3.0 |
| Nintendo DS | `.nds` | melonDS 1.1 | GPL-3.0-or-later |
| PSP | `.iso` `.cso` `.chd` `.pbp` | PPSSPP 2.0.2 | GPL-2.0-or-later |
| Dreamcast | `.cdi` `.gdi` `.chd` | Flycast 2.7 | GPL-2.0-or-later |
| NAOMI, NAOMI 2, System SP, Atomiswave (arcade; prepared, not played) | the game's ZIP, for some also its disc, `<set>/<disc>.chd` beside the ZIP | Flycast 2.7, the same program | GPL-2.0-or-later |
| PlayStation 2 | `.iso` `.chd` | PCSX2 2.8.2 | GPL-3.0-or-later |
| Adventure games | the game's folder, or a ZIP of it | ScummVM 2026.4.0 | GPL-3.0-or-later |
| MSX | `.rom` `.mx1` `.mx2` | openMSX 22.0 | GPL-2.0 |

**Arcade games.** Two short lists say which game a ZIP holds, by the checksums of the files in it: `mame_list.py` makes one from
MAME, `flycast_list.py` the other from Flycast's own source (353 sets, with the BIOS and the disc each one needs). Flycast's is
asked first: MAME has 272 of its sets too, and marks them all as not working there yet. Flycast itself goes by the ZIP's name, so a
ZIP that is called otherwise gets a link with the right name in the launcher's folder. A board's BIOS is kept whole, like any other.

`scripts/get_engines.sh` fetches them as their makers publish them and checks their SHA-256. The launcher starts them with settings of
its own, below its own folder: `ag_engines.cpp`, `ag_psp.cpp`, `ag_adventures.cpp`. Two of them write into the player's Windows
profile when they are started plainly. ScummVM and openMSX therefore get a folder of the launcher as their profile
(`plat_spawn_env`). Neo Geo and Capcom are described in [STATUS.md](STATUS.md) and [PILOT-04A1.md](../scripts/PILOT-04A1.md).

## Who plays with what

`neogeo-launcher/src/ag_pads.h` reads all controllers and keyboards once, for every engine, and knows whose is whose: as
chosen in the launcher under AG Settings, "Keys and gamepads", else in the order they were connected. A player with a keyboard of
their own has player 1's keys on it. The engines get it in their own ways:

| Engine | How it gets the four players' controls |
|---|---|
| The libraries in our player | directly. The Super Nintendo's five-player adapter is plugged in when a third player is there; PlayStation's multitap is a choice under F1, Controls |
| MAME | a small script that the launcher gives it asks for them at a socket that only this PC can reach (`ag_link.h`) |
| Dolphin | from a controller server of the "DSU" kind on this PC, as it would read a phone (`ag_play.cpp`). A Wii game sees the controller chosen on the game's page |
| PPSSPP | each window has one player. `cores/psp_pads.dll` lies beside it under the name of Windows' controller library (`pad_link.c`). It is ours; PPSSPP is unchanged. If it cannot be put there, the game still starts, and PPSSPP reads the controllers itself |
| Flycast, PCSX2, ScummVM, openMSX | read the controllers themselves: Flycast the first four, PCSX2 the first two |
| RMG | reads the first controller itself, in the standard layout, so every controller fits |
| melonDS | reads the first controller itself, but knows only the numbers of its buttons, and those are not the same on every controller. The launcher writes the right ones into its settings before each start (`nds_buttons` in `ag_engines.cpp`). What a player chose in melonDS stays |

The place of a button counts in a game, as on the original controller. On a Nintendo controller, where A and B are printed the
other way round, the launcher's own menus go by what is printed.

Start and Back together leave a game. Our player, Neo Geo and Capcom games open the AG Menu, on Resume; for the other programs
the launcher watches the two buttons and closes the game when they are held for 2 seconds.

## The launcher with a controller, and one look for all

| What | Where |
|---|---|
| Where the selection goes from each button on a page, and that it never gets lost | `ag_focus.h`, tested by `scripts/test_focus.sh` |
| Which names, shapes and colours a controller's buttons have | `controls_ui.cpp` and `arcade_look.cpp`; in Capcom games `cps2recomp/port/pad_look.h` |
| The categories as tabs between the two shoulder buttons | `cps2recomp/recomp-common/tab_row.h`, one text for the launcher, AG Settings, Game options and every AG Menu |
| The controllers themselves | `devices.cpp`, tested by `scripts/test_devices.sh` |
| Font, colours and sizes | `arcade_look.h` in the launcher and our player, `menu_look.h` and `menu_font.h` in Capcom games |
| MAME's menu in our font and colours, PPSSPP's in our colours | `ag_engines.cpp`, `ag_psp.cpp` |
| The AG logo and the game's name on the window of every other program | `plat_dress` in `platform.c`, called by `gui.cpp` while a game runs |

The menu over a game is called **AG Menu** and the settings are **AG Settings**, in every engine. For now the AG Menu is drawn
in two places, `menu_page.inc` (Capcom) and `neoui.cpp` (the rest), and a change belongs in both. **When the engines become
one there is one AG Menu, one lobby and one page of settings for all of them, and no separate menus.** What is new should be
written so that all engines can use it. Which programs still have a menu of their own, and what each one needs, is a list in the
plan: [Engines that still need our menu and look](ALPHA-4-HANDOFF.md#engines-that-still-need-our-menu-and-look).

## Online

`ag_online.cpp` plays a match of two to four over the same rooms, codes and match service as the Neo Geo games. All PCs run the
same game and only the controls travel. A picture is made when every side's controls for it are there; nothing is taken back. So
a key acts 2 to 7 pictures later, as the line needs. Every 300 pictures the games' memories are compared, and the match ends
when they differ.

**The lobby** is one for all engines: who may come in is decided in `ag_lobby.h`. It is drawn by `lobby_ui.cpp`, and over a
Capcom game by `cps2recomp/port/lobby_card.cpp`. The host is asked about each person by name, can remove somebody and wait for
another, and starts when every place is taken. A match by a direct code is for two and starts by itself.

**Tried first.** Before a game is hosted the first time, the launcher plays it twice at once, hidden, with the same made-up
controls, for up to a minute. If the memories differ (some games ask the PC's clock) the game stays offline and its
page says why. The answer is kept with the checksum of the engine: a new engine asks again.

**In step.** Neither side may run ahead. When a picture had to wait for the other side's controls, that side's clock moves
back by the same time, so it does not wait in every picture that follows. For the same reason the sound follows the pictures in
a match: it is made up to half a percent longer or shorter. Alone, a game follows the sound card.

**Memory filled by chance.** Some engines start with it, as the real console did. For Stella (Atari 2600) the host sends its
starting state over. bsnes (Super Nintendo) has a setting for it, `bsnes_entropy`, which is "None" in a match.

**PSP** is different: each side has a PSP of its own, and the game's own wireless mode (ad hoc) runs between them.
`ag_adhoc.cpp` is the server that PPSSPP asks for, on an address only this PC can reach, and carries it over the match's line.

**Wii and GameCube** play online only in Dolphin's own window. The launcher opens it with the name, the game's folder and
joining by code filled in. **Nintendo 64, DS, Dreamcast, PlayStation 2, adventure games and MSX** are not online: `match_can` in
`ag_engines.cpp` says which engines can play a match, and only their games offer "Host match". Computers (DOS) are left out too.

## Test results: the 16 older consoles, 26 December 2026

38 free games and test programs, with the engines as `build_cores.sh` makes them. All 38 start, 34 of them move and the other
4 are still pictures by design. In all 38 a saved game comes back exactly and Continue goes on where the game was closed.
Speed: Intel Core i7-10850H, one after another, nothing else running.

| Machine | Free games | Times as fast as needed, slowest game | Slowest single picture (16.7 ms allowed) | Memory | Pictures it can go back |
|---|---|---|---|---|---|
| NES | 2 | 9.4 | 3.4 ms | 18 MB | 7 |
| Super Nintendo | 10 | 5.7 | 6.2 ms | 155 MB | 0 to 2 |
| Game Boy Color | 2 | 79 | 0.5 ms | 13 MB | 39 |
| Game Boy Advance | 1 | 42 | 1.4 ms | 31 MB | 18 |
| Mega Drive | 2 | 11 | 3.0 ms | 20 MB | 9 |
| Master System | 2 | 55 | 0.6 ms | 13 MB | 52 |
| Game Gear | 2 | 59 | 0.7 ms | 13 MB | 57 |
| SG-1000 | 2 | 63 | 1.9 ms | 13 MB | 60 |
| Neo Geo Pocket Color | 3 | 23 | 2.3 ms | 12 MB | 21 |
| WonderSwan | 2 | 62 | 0.7 ms | 11 MB | 60 |
| WonderSwan Color | 3 | 69 | 0.6 ms | 11 MB | 66 |
| PC Engine | 3 | 31 | 1.2 ms | 14 MB | 29 |
| Atari 2600 | 2 | 18 | 1.7 ms | 17 MB | 16 |
| Atari 7800 | 2 | 63 | 0.5 ms | 11 MB | 60 |

"Pictures it can go back" is for online play: when a key of the other player comes late, the engine goes back to a saved
point and does the pictures again before the next one is due. This is how many it can do.

One game of each of the 16 machines was also played through the launcher's own window: added, found by search, started, played
with keys, saved with F5, loaded with F9, menu with F1, closed, Continue. For the first Game Boy and the first Neo Geo Pocket
those were games that also know the Color model.

**Two players and online,** 26 December, with simulated controllers and keyboards. Both launchers of a match were on one PC,
with the match service's program beside them, over a line made bad on purpose (40 ms, 15 ms of it uneven, 1 of 100 packets
lost):

| What | Result |
|---|---|
| Super Nintendo: two and four controllers, one of them an arcade stick; two, three and four keyboards | every key arrives at the right player and button |
| 29 games played twice with the same controls, 3,600 pictures | 28 the same at once, the 29th (Berta, Atari 2600) since the host sends its starting state |
| Matches: Thwaite (NES), a controller test (Super Nintendo), Miniplanets (Mega Drive), Cracky (Master System, SG-1000, PC Engine, Atari 7800), a sample (PC Engine), Berta (Atari 2600) | 1,200 pictures each, the memories the same every time |
| The same with Penguin Brothers (MAME) and Tetrade (PlayStation) | 1,800 pictures each, the same every time |
| PSP: a test program of our own sends 200,000 bytes each way and messages all the time | both arrived whole |
| Penguin Brothers, Tetrade, Thwaite and the PSP program once more, through the real match service on the internet | the same |

**Not tested:** any commercial game on these engines, a real controller, sound from speakers (the runs only measure that
sound comes, and how much), a match between two PCs, games with extra chips in the cartridge.

**Do it again:**

```bash
bash scripts/get_free_games.sh "/c/free games"                                  # from their own authors
bash scripts/test_cores.sh "/c/ArcadeLauncher" "/c/free games" "/c/results"     # JOBS=1 for the speeds
```

Then look at the pictures in the results folder: a wrong picture still counts as "OK" for the script.

## Test results: the newer machines in our own player, 28 December 2026

The same runs, on the same PC with nothing else running: the free games of `get_free_games.sh`, and two free discs for the
Saturn. All start and go on where they were closed, and in all a saved game comes back.

| Machine | Free games | Times as fast as needed, slowest game | Slowest single picture (16.7 ms allowed) | Memory | Pictures it can go back |
|---|---|---|---|---|---|
| Atari Lynx | 3 | 84 | 1.8 ms | 12 MB | 81 |
| Atari Jaguar | 3 | 2.4 | 11.8 ms | 27 to 35 MB | 1 to 18 |
| ColecoVision | 3 | 52 | 0.8 ms | 14 MB | 49 |
| Virtual Boy | 3 | 22 | 2.3 ms | 19 MB | 20 |
| Pokémon mini | 2 | 99 | 0.9 ms | 12 MB | 97 |
| Vectrex | 3 | 29, on a busy PC | not noted | 11 MB | not noted |
| Saturn | 2 | 2.9 | 10.8 ms | 46 MB | 1 |
| DOS | 3 | 21 | 5.3 ms | 83 to 93 MB | 3 |

The Vectrex was measured the day before, while the PC was building. For DOS a saved game comes back a few pictures later than
it was saved, because its engine draws on a thread of its own. The free disc for the Sega CD stays on its loading screen, so it
is not in the table. For the 32X, PC Engine CD and Game & Watch we have no game to run.

## Build them

```bash
bash scripts/build_cores.sh             # all twenty, once, into neogeo-launcher/cores (not in Git)
bash scripts/build_cores.sh mesen       # only this one again
```

It takes each engine at the commit written in the script, leaves out what is not built, builds it so that it needs nothing
but Windows, and keeps its licences and its source for the package. `pilot_04a1.sh` stops when one is missing.
`arcade-launcher.exe --ag-core engines` loads every engine of the package and names its version.

## How big the package is, and its limit

`stage_pilot.sh` prints how big each part is and stops when the ZIP is bigger than its limit (`AG_PACKAGE_MB`). When the limit
goes up, the reason is written here.

| Limit | Since | For |
|---|---|---|
| 400 MB | the 16 older consoles | the package is about 390 MB with them |
| 620 MB | 16 newer machines and PSP | the table below. ScummVM alone is more than half of it |

| Part that came | In the ZIP | Unpacked |
|---|---|---|
| ScummVM 2026.4.0: adventure games | 119 MB | 201 MB |
| PCSX2 2.8.2: PlayStation 2, without its updater | 40 MB | 113 MB |
| PPSSPP 2.0.2: PSP | not packed yet | 39 MB |
| Flycast 2.7: Dreamcast, four arcade boards | 9 MB | 21 MB |
| openMSX 22.0: MSX | 8 MB | 19 MB |
| Ten more engines for consoles and DOS, with their sources | 14 MB | 22 MB |

A machine that moves from a program of its own into our player takes its program out of the package again. That, and packing
the 63 Capcom parts better, is the way down.

## Add a machine

1. **Licence.** Read the engine's own files. All its parts must fit GPL-3.0, also for commercial use. If not, stop here.
2. **Build.** One line in `scripts/build_cores.sh`: name, address, commit, what is taken, licences.
3. **Table.** One line in `ag_machines.cpp`: names, file, endings, players, buttons. Where the game file itself says what it
   is, teach `by_contents` to see it: file endings are often wrong.
4. **Package.** One line in `scripts/pilot_package_files.txt`, the authors in `scripts/PILOT-NOTICES.txt`, the machine in
   `scripts/PILOT-TESTER.txt`.
5. **Free game.** At least one in `scripts/get_free_games.sh`, from its author's own page, with its SHA-256.
6. **Test.** `test_cores.sh`, then by hand in the launcher from adding it to Continue. Put its line into the table above.
7. **Say what was tested** in [STATUS.md](STATUS.md), and what was not.

What our player cannot do yet, so what makes a machine harder: 3D pictures from the graphics card, a page for the engine's own
settings, games on several discs, a pen, a keyboard on the screen. A BIOS of the player, a keyboard and a mouse it can do since
the ColecoVision and DOS came in.
