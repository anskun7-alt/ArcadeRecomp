# Status of Arcade Games: what works, what does not, what is next

27 December 2026, branch `ans/controllers`: that is `yuri/alpha-4` with pull request 4, the older consoles, PSP, the
controllers, and online play with a lobby for almost every machine. More engines (PlayStation 2, Dreamcast, Saturn, DOS and
others) are on a branch of their own, `ans/all-engines`, which has its own copy of this page. This page is for Yuri, for
testers, and for an AI that is given the link. It is meant to be enough to start with; the links at the end have the details.

Three words are used strictly here:

- **works**: we ran it and saw it work, on one Windows 11 PC
- **not tested**: it is built, but nobody has run that case
- **not done**: it does not exist yet

## What this is

One Windows launcher for old games. The player adds their own game files and presses Play. No game and no BIOS is in this
repository or in the package. What plays the games is all in the package: the player downloads nothing.

| Games | Played by | Where that is |
|---|---|---|
| Neo Geo, Neo Geo CD | our build of Neo Geo Launcher. Each game is prepared once on the player's PC | `neogeo-launcher/` |
| Capcom CPS-1 and CPS-2, 63 games | our build of cps2recomp, one ready part for each game | `cps2recomp/`, `scripts/pilot_titles.txt` |
| PlayStation | PCSX ReARMed, a library the launcher loads | `scripts/build_ps1.sh`, `ag_core.cpp` |
| Other arcade games | MAME 0.289, a program the launcher starts | `scripts/get_engines.sh`, `ag_engines.cpp` |
| Wii, GameCube | Dolphin 2612, the same way | the same |
| Nintendo 64 | RMG 0.9.1, the same way | the same |
| Nintendo DS | melonDS 1.1, the same way | the same |
| **New:** PSP | PPSSPP 2.0.2, the same way | the same, and `ag_psp.cpp` |
| **New:** NES, Super Nintendo, Game Boy, Color and Advance, Mega Drive, Master System, Game Gear, SG-1000, Neo Geo Pocket and Color, WonderSwan and Color, PC Engine, Atari 2600 and 7800 | ten small engines, libraries the launcher loads as it does for PlayStation | `scripts/build_cores.sh`, `ag_machines.cpp`, [ENGINES.md](ENGINES.md) |

That makes 27 machines and 18 engines.

## Guide

**To play.** The playable package is a ZIP that is not on GitHub; Ans sends it to testers. Unpack it into a new folder, open
`arcade-launcher.exe`, press "+ Add games", choose files or press "Add the whole folder", then double-click a game. The keys
are in `READ ME FIRST.txt`.

**To test.** [TESTING-GUIDE.md](TESTING-GUIDE.md) lists free games and where to get them, and what to check.

**To build.** Windows with MSYS2 UCRT64, a checkout in a folder that ends in `version 3/Source`, on the branch
`yuri/alpha-4`. The tools are in [ALPHA-4-HANDOFF.md](ALPHA-4-HANDOFF.md) and [PILOT-04A1.md](../scripts/PILOT-04A1.md).

```bash
bash scripts/build_tcc.sh      # once: what prepares Neo Geo games
bash scripts/build_ps1.sh      # once: the PlayStation part
bash scripts/build_cores.sh    # once: the engines of the older consoles, about ten minutes
bash scripts/get_engines.sh    # once: MAME, Dolphin, RMG, melonDS and PPSSPP, with their checksums checked
bash scripts/pilot_04a1.sh     # builds everything into Pilot-04A1-XXXXXX, about an hour the first time
bash scripts/stage_pilot.sh Pilot-04A1-XXXXXX    # makes and checks the ZIP (commit first)
```

`get_engines.sh` also needs the redistributable folder of Visual Studio, for the C++ runtime files Dolphin uses. Run it again
when an engine was added to it: it fetches only what is missing.

**Where to read first.** `neogeo-launcher/src/gui.cpp` (the library, adding, Play), `ag_engines.cpp` (other machines),
`ag_core.cpp` and `ag_machines.cpp` (PlayStation and the older consoles), `ag_pads.h` (which player has which controller
and keyboard, for every engine), `ag_play.cpp` (gives them to MAME and Dolphin), `ag_psp.cpp` (PSP), `ag_focus.h` (how the
launcher is used with a controller), `ag_online.cpp` (online play of the other machines), `ag_lobby.h` (who may come into a
match), `ag_prepare.h` and `ag_cps_worker.cpp` (Neo Geo and Capcom), `ag_paths.h` (where everything is kept). The AG Menu
inside the games is drawn twice, to look the same: `cps2recomp/recomp-common/menu_page.inc` in Capcom games, `neoui.cpp` in
Neo Geo, PlayStation and older console games. [ENGINES.md](ENGINES.md) says what is shared.

## What works

| What | How far |
|---|---|
| Adding: `.zip`, `.neo`, `.7z`, `.rar`, `.chd`, `.cue`, `.iso`, unpacked folders, a whole folder at once | works |
| Added games are kept after a restart | works |
| 5 Capcom games: Cadillacs and Dinosaurs, Final Fight, The Punisher, Street Fighter Alpha, Alpha 3 (USA) | works, played |
| 9 Neo Geo games, among them The King of Fighters '97 and seven free ones | works, played |
| Saving (F5, F9) and Continue in Capcom, Neo Geo and PlayStation games | works |
| MAME: Penguin Brothers, Gridlee | works: added, started, closed. MAME cannot save Penguin Brothers |
| PlayStation: Tetrade | works, 60 pictures a second |
| GameCube: Trogdor: Reburninated, SuDokuL | works: their title screens |
| Nintendo 64: Super Mario 64, Mario Kart 64, Super Smash Bros. | works: added from their ZIP, started, Start pressed, saved with F5. No race or fight was played through |
| Nintendo DS: Sonic Classic Collection | works: added from its ZIP, menus used with keys. The pen (mouse) was not tried |
| The 16 older consoles, with 38 free games and test programs | works: all start, save, load and go on where they were closed. One game of each console was also played through the launcher's window |
| PSP | works with a test program of our own: picture, buttons, stick, keys, F5, F9, Continue; as `.iso`, `.cso`, `.chd` and `.pbp`; two and four PSPs in windows side by side that see each other. We had no real PSP game |
| A controller or a keyboard for each player, chosen under AG Settings, "Keys and gamepads" | works with simulated ones in every kind of game but Nintendo 64 and DS: four at once in a GameCube program, a Super Nintendo program and PSP; two in one Neo Geo game, one Capcom game and Penguin Brothers. Two players on the keys of one keyboard work as before |
| **New:** the whole launcher with a controller alone | works with simulated PS4 and Xbox controllers. The test the plan asks for in revision 1.7 passes: find a game, play it, come back, add a game, change a setting, quit. On 48 pages, at three window sizes, everything can be reached and there is a way back |
| **New:** the buttons on the screen are those of the controller in use, in their own shapes, names and colours: PS3, PS4, PS5, Xbox, Nintendo | works. They show only while a controller is used. With a mouse or a keyboard the launcher looks as before |
| **New:** leaving any game with a controller: Start and Select together (PS4: Options and Share) | works in every kind of game. In ours the AG Menu opens on Resume, with Quit beside it; in MAME, Dolphin, PSP, Nintendo 64 and DS both are held for 2 seconds |
| **New:** Nintendo DS buttons follow the controller that is connected | the numbers melonDS gets are right for a PS4, an Xbox and a Nintendo controller; a player's own choice in melonDS stays |
| Speed of their engines on this PC (Intel Core i7-10850H) | 5.7 times as fast as needed or more, measured one after another |
| Online: Cadillacs for 2, 3 and 4; Final Fight, The Punisher, Street Fighter Alpha, Alpha 3 and Neo Geo for 2 | works through the real match service, but every launcher was on one PC |
| **New** online: Penguin Brothers (MAME), Tetrade (PlayStation), nine free games of eight older consoles, and the wireless mode of PSP with our test program | works for 2, both launchers on one PC, over a line made slow and lossy on purpose. Both sides had the same game at every check. Penguin Brothers, Tetrade, one NES game and PSP also through the real match service. For more with test programs: four on Super Nintendo, three on PlayStation and three PSPs |
| **New:** a lobby for every match. The host sees who asks to join, lets in or turns away each one, can remove somebody and wait for another, and starts when all places are taken | works with controller, keyboard and mouse, in the launcher and over a running Capcom game. Two people at one PC can take two places. Whoever is turned away, removed, or left alone is told so |
| Wide screen in Neo Geo games | works |
| One look, one font and one style in the launcher and in every menu, lobby and message of ours | works. MAME's own menu has our font and colours, PPSSPP's our colours. The version for arcade monitors was only seen in pictures |
| The whole package with the older consoles, a ZIP of 391 MB | made and played on 26 December, before PSP and the work on controllers: its checks pass, and 131 of 131 cases of its play test with two Capcom games |

The single results are in [TEST-ADD-AND-PLAY.md](TEST-ADD-AND-PLAY.md), those of the older consoles in [ENGINES.md](ENGINES.md).

## Not tested

- **Online between two homes.** This is the most important missing test.
- Real controllers and a second real keyboard, in any game. All runs had simulated ones. A PS4 controller by cable and over
  Bluetooth is the next test.
- Sound from the speakers. The automatic runs have no sound.
- A second PC with this version.
- 58 of the 63 Capcom games. They load, but we have no copy to play. Marvel vs. Capcom is one of them.
- A Wii game, and a disc of a real GameCube or PlayStation game.
- A PSP game. Our test program ran in PPSSPP 2.0.1; the package takes 2.0.2, which we have not run yet.
- A match in Dolphin's own window. That it opens ready for one was seen.
- Three and four players in an arcade game that MAME plays, and in a real PlayStation game with a multitap.
- Our look on a real arcade monitor.
- Full screen in MAME, Dolphin, RMG, melonDS and PPSSPP.
- A commercial game on any of the 16 older consoles: we used free ones only. Games with extra chips in the cartridge may
  behave differently. Also a game made only for the first Game Boy or the first Neo Geo Pocket.
- A whole package with PSP and the work on controllers in it. Its parts were built and loaded, and its scripts pass their own
  tests with stand-ins, but the ZIP itself was not made yet.
- MAME draws with Direct3D 9. Where Windows does not offer it (some remote or virtual screens) the game closes at once, and
  the launcher says that it did not start.

## Not done

- Nintendo 64 and Nintendo DS games cannot host or join a match, and RMG and melonDS read the controllers themselves. Wii and
  GameCube games play online only in Dolphin's own window, with Dolphin's codes.
- MAME, Dolphin, RMG, melonDS and PPSSPP have menus of their own; so have Flycast, PCSX2, ScummVM and openMSX on
  `ans/all-engines`. There will be one AG Menu for all of them, and no other, once they are one engine. What each one still
  needs: [the list in the plan](ALPHA-4-HANDOFF.md#engines-that-still-need-our-menu-and-look). Their windows have our logo and
  the game's name since 27 December.
- Screen shaders are not in the package (the part that draws them, `librashader.dll`, is made by `tools/librashader.sh`). The
  menus leave the choice out while it is missing.
- PC Engine games on CD, Sega CD, 32X, Dreamcast and more. The whole list, with how hard each one is:
  [the plan](ALPHA-4-HANDOFF.md#every-machine-in-one-launcher).
- One engine for every game. **This is now the main goal.** 11 of the 18 engines already run in one player. The steps:
  [the plan](ALPHA-4-HANDOFF.md#the-main-goal-one-engine-for-every-game).
- A release for the public.

## Known problems

- NeoBaja shows the cover of Neo Drift Out.
- A recorded online match of The King of Fighters '97 does not play back the same offline. Both players do see the same game.
- Warrior Man needs its `.neo` file; the file for flash cartridges does not play.
- MAME shows a short notice at the first start of some games and waits for a key.
- Programs that make a PS4 controller look like another one (DS4Windows) should be closed: Windows has it twice then.
- MAME plays only sets as version 0.289 names them. It says which file is missing.
- The extra music of a few Japanese Master System games is silent. The rest of their sound plays.
- A game whose engine cannot take a picture back (all games of other machines) answers a key later online: 2 to 7 pictures,
  by the line. Neo Geo and Capcom games do better.
- The package is big: 391 MB as a ZIP and 1 GB unpacked, and PSP adds about 20 MB. The plan says how it gets to about 140 MB.

## The plan

The steps are those of [ALPHA-4-HANDOFF.md](ALPHA-4-HANDOFF.md), revision 1.8. The request of revision 1.7, to make the
launcher better to use with a controller alone, **is done on this branch**, so it need not be done again: please try it and say
what is missing. Revision 1.8 asks for something new: our menu and look for
[the nine programs that still have their own](ALPHA-4-HANDOFF.md#engines-that-still-need-our-menu-and-look).

| Step | State |
|---|---|
| 04A.1-A to C: play from a ZIP, second PC, Final Fight | done; the second PC waits for this version |
| 04A.1-D: Marvel vs. Capcom | its part is in the package, never played |
| 04A.1-E: Street Fighter Alpha 3 | the USA version works; other versions not tested |
| 04A.1-F, G: automatic preparation, clear states | done, waits for Yuri's review |
| 04A.1-H: online | done on one PC, waits for Yuri's review and for step 07 |
| 04B, 05: storage and identity | not started |
| 06: Profile, Friends, Rooms | mostly done |
| 06: Controller navigation (added in revision 1.7) | done with simulated controllers, waits for a real one and for Yuri's review |
| 07: online tests with two PCs on two networks | not started |
| 08: one menu in the games | done for Capcom, Neo Geo, PlayStation and the older consoles, also with a controller |
| 09, 10: one download, then publishing | not started; needs Yuri's approval |
| M1: older consoles in our own player | done, waits for Yuri's review |
| M2 to M8: one engine for every game | not started as steps. Two things are there before their step: PSP, still as a program of its own (M3 makes it a library), and one online play, with one lobby, for MAME, PlayStation, the older consoles and PSP (M7) |
| S1 to S7: speed | the first measurement is done |
| Z1 to Z6: size | measured. The packaging has a table of sizes and a limit, now 420 MB (400 before PSP); the steps are not started |

## What Yuri can do next

1. Unpack the ZIP and play two or three games, with speakers and with a controller alone, also in the launcher.
2. Play one online match with Ans, from two homes. Note the game, how long it ran, and whether both saw the same.
3. Review pull request 4, then the one with the older consoles and the new plan, then the one with PSP, controllers and
   online play. The part for other machines can be reviewed or left out by itself.
4. Decide:
   - Does online stay in this pilot? The plan said "No multiplayer claim for this pilot".
   - Is the match service of cps2recomp's author fine for the tests, or should there be a service of our own?
   - Do the games of other machines belong in Alpha 4, or in a version after it?
   - PSP is "on hold" in the plan. Ans wanted it, and it is built. Does it stay in this version?
   - Is "one engine for every game" the right main goal, and are its steps in the right order?
   - What is the weakest PC the games should run on?

## Rules for whoever works on this

- Work on Version 3, branch `yuri/alpha-4`. Leave Version 2, `main` and the Alpha 3 tags alone.
- Never commit games, BIOS files, code made from a game, packages, personal settings or logs.
- Do not say that a game or a mode works before it was run. Write down what was not tested.
- Keep the jade and red design and the AG logo.

More: [plan and handoff](ALPHA-4-HANDOFF.md) · [engines](ENGINES.md) · [testing guide](TESTING-GUIDE.md) · [test results](TEST-ADD-AND-PLAY.md) ·
[building](../scripts/PILOT-04A1.md)
