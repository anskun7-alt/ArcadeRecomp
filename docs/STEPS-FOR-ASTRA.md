# Arcade Games: what remains, in steps

30 December 2026, after version 0.9. This is everything that is still to do, as steps for Yuri's AI, Astra. **Astra chooses first. What Astra leaves out, Ans's side does.** Until the answers are in the table, Ans's side starts none of these steps, so that nothing is done twice.

## How it works

1. **Start from the branch [ans/joined](https://github.com/anskun7-alt/ArcadeRecomp/tree/ans/joined).** It has everything. [STATUS.md](STATUS.md) says what works and what was never tested.
2. **Answer first:** write "taken" or "left out" beside every step in the table, and send that as the first pull request. One line with the reason helps. An early "left out" is as useful as a "taken".
3. **One step is one branch and one pull request** into `ans/joined`. Please keep the order; steps 12 to 17 can go beside the others.
4. **Test before and after.** Then write into STATUS.md what was run and what was not, and "done" into the table.
5. **Show what can be seen:** pictures before and after, for Ans and Yuri, before it goes in.

| Step | What | Answer |
|---|---|---|
| 1 | Visuals: a hand, a foot and a face as a first try | open |
| 2 | Visuals: every game | open |
| 3 | PSP in our own window | open |
| 4 | Dreamcast and the arcade boards NAOMI and Atomiswave in our own window | open |
| 5 | Nintendo DS in our own window | open |
| 6 | PlayStation 2 in our own window, a trial first | open |
| 7 | GameCube and Wii in our own window, with Dolphin's options | open |
| 8 | Other arcade games (MAME) in our own window, a trial first | open |
| 9 | Adventure games and MSX in our own window, a trial first | open |
| 10 | Neo Geo and Capcom behind the same plug: one player instead of three | open |
| 11 | Online for the machines that cannot do it yet | open |
| 12 | The launcher sleeps when nobody needs it | open |
| 13 | A page "Storage", and a backup of what is the player's own | open |
| 14 | The picture filters come back | open |
| 15 | The known faults | open |
| 16 | New machines: Commodore 64, Amiga, Sega Model 3 | open |
| 17 | The questions about licences | open |

## The rules for every step

- **Nothing that works today stops working,** and saved games stay usable.
- **The player adds a game and presses Play.** Nothing else to download, no program of its own opens, no other menu than ours.
- **Never in Git:** games, BIOS files, cover art, artwork made from a commercial game, logs, personal settings, and addresses or keys of an online service.
- **Licence first.** An engine must fit GPL-3.0: version 3, or version 2 "or later". Its exact source goes beside the package.
- **One look:** jade and red, the AG logo, one font, "AG Menu" and "AG Settings" everywhere. The original picture is the default; every new look is a choice.
- **The ZIP stays under 300 MB.** `scripts/stage_pilot.sh` checks it.
- **"Works" is only written about what was run.** What was not tested is written down too.

## A. The visuals

### Step 1: a hand, a foot and a face

**What.** Everything about it is in [the request](FOR-YURI.md#the-visuals-a-request-to-yuris-astra): what the visuals should become, what still goes wrong in ours, two ways to do it, and how it is judged. First only a try with three pictures: Cody's fist in Final Fight, Ryu's toes and Ryu's small face in Street Fighter Alpha 3. Ans sends a PDF with ours beside the original.

**Done when** Ans and Yuri have seen it beside the original and have said which way to go.

### Step 2: every game

**What.** The way chosen in step 1, for Neo Geo, Capcom, PlayStation and the older consoles, as a choice in AG Settings, Display. The place is `ag::lines::Picture::draw` in `ag_lines.h`; the same files are in `neogeo-launcher/src/` and `cps2recomp/port/`.

**Watch.** The PlayStation player draws the large picture on the same thread as the game (`clean()` in `ag_core.cpp`). That is why pictures come late in Metal Slug X. It has to go beside the game.

**Done when** the five points of "How we judge it" are passed in the seven games named there, and then in ten more.

## B. One engine for every game

Today 22 of the 32 engines run in our own player. Eight are still programs of their own, with menus of their own. Steps 3 to 9 bring them inside, one after another. Nintendo 64 is the example: it was a program of its own until version 0.8.

**How an engine comes in.**

- It is a library with the libretro plug. `ag_core.cpp` plays it, `ag_plug.h` is the plug, and `ag_3d.cpp` gives it OpenGL for 3D pictures.
- One line in `ag_machines.cpp` says its name, its files, its library and its buttons. The library lies in `engines/<id>/`, as Nintendo 64's does.
- `scripts/pack_parts.py` packs that folder, and `ag_parts.cpp` opens it at the first game.
- Its settings appear in AG Settings by themselves. `ag_options_table.inc` gives them plain names and hides what the launcher does itself.
- Ready-made libraries to try with are at [the libretro project](https://buildbot.libretro.com/nightly/windows/x86_64/latest/). For the package it is built from its source, as `scripts/build_cores.sh` does for the small ones.

**Done when, for each of them:** a free game goes all the way: added, played with keys and with a controller, sound, AG Menu, F5, F9, Quit, Continue. Its page in AG Settings can do what it can do today. Saved games of the old program are taken over, or the player is told that they stay with the old one. The old program is out of the package, and the ZIP is not bigger.

### Step 3: PSP

`ppsspp_libretro`, GPL 2 or later. No BIOS. It needs PPSSPP's folder `assets` in the system folder, under `PPSSPP`.

**Watch.** PSP games play online through the PSP's own wireless mode (`ag_psp.cpp`). Two players at one PC and a match between two PCs must work as they do now. Files: `.iso`, `.cso`, `.chd`, `.pbp`.

### Step 4: Dreamcast, NAOMI and Atomiswave

`flycast_libretro`, GPL 2 or later. Dreamcast works without a BIOS; the arcade boards need theirs. The launcher knows 353 sets of these boards already (`scripts/flycast_list.py`).

**Watch.** A coin button on the controller is missing today. Flycast 2.7 stood still after loading a saved game when it drew on a thread of its own, so that is switched off. Free games: Volgarr the Viking, 240p Test Suite.

### Step 5: Nintendo DS

`melondsds_libretro`, GPL 3. The mouse is the pen, and a controller needs a way to move the pen too. AG Settings already has the two screens, their size and the sharpness of 3D scenes: that stays.

### Step 6: PlayStation 2

`pcsx2_libretro` (LRPS2), GPL 3. The player's own BIOS goes into the system folder, under `pcsx2/bios`.

**A trial first.** It is the heaviest engine. Does it run Xump and Fruit'Y (both free) as fast as PCSX2 2.8.2 does today? If not, it stays a program for now, and gets our font and colours through its own theme.

### Step 7: GameCube and Wii

`dolphin_libretro`, GPL 2 or later. It needs Dolphin's folder `Sys` in the system folder, under `dolphin-emu`.

**Ans's wish.** The options people know from Dolphin are in AG Settings: taking over the settings of a controller, the GameCube controller and the Wii Remote on a normal controller, sharper 3D pictures, the wide picture, memory cards. Free games: Trogdor: Reburninated, SuDokuL.

### Step 8: other arcade games

**A trial first.** MAME, built as a library with only its arcade machines. How big is it, and how fast? It is 58 of the 264 MB today. The names of the sets stay those of version 0.289 (`scripts/mame_list.py`), and Penguin Brothers must still play online.

### Step 9: adventure games and MSX

**A trial first.** ScummVM is the biggest part of the package, 62 MB. As a library, and with only the kinds of games our launcher offers, it should be much smaller. For MSX: `bluemsx_libretro`, or openMSX as it is.

### Step 10: Neo Geo and Capcom

**What.** Both players of our own go behind the same plug. Then there is one player, one AG Menu and one online play. The common Capcom code is compiled once instead of 63 times, and Neo Geo games are prepared by a program of ours instead of Python.

**Watch.** This is the best part of the launcher today: 60 pictures a second, exact saves, the wide picture, and online play that goes back a few pictures when a key arrives late. All of that must stay as good. The same game with the same keys has to give the same pictures before and after.

## C. Online

### Step 11: the machines that cannot do it yet

**What.** Nintendo DS, Dreamcast, PlayStation 2, GameCube and Wii, each after its step above. `ag_online.cpp` plays the match, and `match_can` says who can. Before a game is offered online, the launcher proves it: the same keys give the same game twice, and a saved game comes back exactly.

**Also.** Super Nintendo is slow to go back (10 to 15 thousandths of a second, because bsnes is switched off and on each time). bsnes has a quicker way inside; use that one.

## D. Lighter, tidier, more

### Step 12: the launcher sleeps

It wakes up 125 times a second to look at the controllers, even when it is minimized (`SDL_Delay(8)` in `gui.cpp`). It should wait for a key, a button or a finished job, and be quiet while a game runs. **Done when** it takes under half a percent of one processor core, and nearly nothing when it is minimized.

### Step 13: storage, and the player's own things

**A page "Storage"** in AG Settings: what each engine and each prepared game takes, and "Free up space". Only what can be made again is removed, never saved games or favorites. Prepared Neo Geo games are stored with Windows compression; the aim is a third of their size.

**A backup** of what is the player's own: profile, friends, saved games, keys, favorites, own pictures. Out to one file, and back in on another PC. These are 04B and 05 of the plan.

### Step 14: the picture filters

The filters that look like an old screen are not in the package, because the part that draws them is missing (`librashader.dll`, made by `neogeo-launcher/tools/build_librashader.sh`). They come back with filters whose licence is clear, guest's and crt-royale, for all our players. Sonkun's stay out until Sonkun has said yes.

### Step 15: the known faults

- Metal Slug X (PlayStation): for a moment a strip or a corner at the edge of the wide picture can be wrong. It also closed by itself once, on 29 December, and we did not find out why.
- Super Smash Bros.: before the fight against the Yoshi Team, loose pieces of Yoshis stand at the far right of the wide picture.
- The King of Fighters '97: a recorded online match does not play back the same offline. Both players do see the same game.
- NeoBaja shows the cover of Neo Drift Out.
- The extra music of a few Japanese Master System games is silent.
- MAME shows a notice at the first start of some games and waits for a key.
- A free test disc for the Sega CD stays on its loading screen.
- Nobody has looked yet at the wide picture of Captain Commando, and at the ends of the stages in the first Street Fighter II.

### Step 16: new machines

Commodore 64 (VICE), Amiga (PUAE, with the player's own Kickstart file) and Sega Model 3 (Supermodel). Each one as a library, and played before it counts. 3DO stays out: its licence forbids commercial use, and ours allows it.

## E. Before it is public or sold

### Step 17: the questions about licences

[LICENCE-CHECK.md](LICENCE-CHECK.md) has six points. Astra can prepare all of them; Yuri or Ans sends the letters.

- The letters: to the makers of GLideN64 (the Nintendo 64 picture; it is under version 2 of the GPL only), to PPSSPP's makers about their replacement font, and to Sonkun about the filters.
- A third download with exactly the sources of the engines.
- PCSX2's `patches.zip` is left out, after some games were tried without it.
- Cover art is only fetched after the player has said yes.

## What only people can do

These are for Yuri and Ans, not for an AI:

- **One online match between two homes.** It is the most important missing test. Note the game, how long it ran, and whether both saw the same.
- A real PS4 and a real Xbox controller, by cable and over Bluetooth, and the sound from the speakers.
- A second PC, better a weak one with Windows 10.
- Games you own and we do not have: Marvel vs. Capcom and the other Capcom games, a NAOMI or Atomiswave game with its BIOS, a Wii game, real games on the older consoles.
- [The six decisions](FOR-YURI.md#please-decide), and the release itself: steps 09 and 10 of the plan, after Yuri's approval.
