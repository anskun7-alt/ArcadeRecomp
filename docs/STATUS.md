# Status of Arcade Games: what works, what does not, what is next

30 December 2026, version 0.9. This is `yuri/alpha-4` with pull request 4, the older consoles, PSP, the controllers, online play
with a lobby for almost every machine, and the newer machines, among them PlayStation 2, Dreamcast, Saturn and DOS. New since 0.8:
a look with smoother lines, "Clean lines" (`ag_lines.h`), that is fast enough now but not offered yet, because it still has to
be compared with the original picture in many games; games that get ready by themselves as soon as they are added,
maximised windows filled to the edge, new usual keys, and repairs of the wide picture in Metal Slug 5 and X, Cadillacs, Street
Fighter II and Alpha 3. What came with 0.8 is still marked **New** below: Nintendo 64
in our own player, wide and online; the wide picture is played in, not only seen; settings and a guide page for every console; and a
download of less than half the size. This page is for Yuri, for testers, and for an AI that is given the link. It is meant
to be enough to start with; the links at the end have the details.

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
| Nintendo 64 | **New:** in our own player: the parts of RMG 0.9.1 that play (mupen64plus, GLideN64, RSP-HLE), loaded as libraries | `scripts/get_engines.sh`, `ag_n64.cpp`, `ag_core.cpp` |
| Nintendo DS | melonDS 1.1, the same way | the same |
| PSP | PPSSPP 2.0.2, the same way | the same, and `ag_psp.cpp` |
| NES, Super Nintendo, Game Boy, Color and Advance, Mega Drive, Master System, Game Gear, SG-1000, Neo Geo Pocket and Color, WonderSwan and Color, PC Engine, Atari 2600 and 7800 | ten small engines, libraries the launcher loads as it does for PlayStation | `scripts/build_cores.sh`, `ag_machines.cpp`, [ENGINES.md](ENGINES.md) |
| Atari Lynx, Atari Jaguar, ColecoVision, Vectrex, Virtual Boy, Pokémon mini, Game & Watch, Sega CD, Saturn, DOS | ten more of these small engines | the same |
| Sega 32X, PC Engine CD | the engines of the Mega Drive and the PC Engine | the same |
| Dreamcast | Flycast 2.7, a program the launcher starts | `scripts/get_engines.sh`, `ag_engines.cpp` |
| PlayStation 2 | PCSX2 2.8.2, the same way | the same |
| adventure games | ScummVM 2026.4.0, the same way | the same, and `ag_adventures.cpp` |
| MSX | openMSX 22.0, the same way | the same |
| **Prepared, not played:** the arcade boards NAOMI, NAOMI 2, System SP and Atomiswave | Flycast, the same program as for Dreamcast | the same, and `scripts/flycast_list.py` |

That makes 43 machines and 32 engines; the four boards in the last line count once somebody has played a game on them. 22 of the engines
are libraries in our own player, two are players of our own (Neo Geo and Capcom), and eight are separate programs.

## Guide

**To play.** The test version is a ZIP on the releases page of Ans's repository, and its source is the second file there. Unpack it into a
new folder, open `arcade-launcher.exe`, press "+ Add games", choose files or press "Add the whole folder", then double-click a game.
**Guides** in the launcher says for every console what is needed, how to add it, and what happens then. The keys are in
`READ ME FIRST.txt`.

**To test.** [TESTING-GUIDE.md](TESTING-GUIDE.md) lists free games and where to get them, and what to check.

**To build.** Windows with MSYS2 UCRT64, a checkout in a folder that ends in `version 3/Source`, on the branch
`yuri/alpha-4`. The tools are in [ALPHA-4-HANDOFF.md](ALPHA-4-HANDOFF.md) and [PILOT-04A1.md](../scripts/PILOT-04A1.md).

```bash
bash scripts/build_tcc.sh      # once: what prepares Neo Geo games
bash scripts/build_ps1.sh      # once: the PlayStation part
bash scripts/build_cores.sh    # once: the twenty small engines
bash scripts/get_engines.sh    # once: the eight separate programs and the Nintendo 64 parts, with their checksums checked
bash scripts/pilot_04a1.sh     # builds everything into Pilot-04A1-XXXXXX, about an hour the first time
bash scripts/stage_pilot.sh Pilot-04A1-XXXXXX    # makes and checks the ZIP (commit first)
```

`get_engines.sh` also needs the redistributable folder of Visual Studio, for the C++ runtime files Dolphin and PCSX2 use. Run it again
when an engine was added to it: it fetches only what is missing.

**The wide picture.** Neo Geo: `neogeo-launcher/src/video.c` ("the wider view") and `wide_side.c`, which run the game once more
beside itself, further left and right, to see what stands there. Capcom: `cps2recomp/runtime/beside.h` does the same for one
frame at a time; `fight/wide_behind.h` and each fighter's `src/widescreen.cpp` have the stages. In both the game goes on as if nobody had looked:
its memory is the same with and without it.

A game that gets a wide picture needs one more thing. It draws a figure in pieces, and may leave out by itself each piece that is
wholly beside the arcade's picture: whoever stands in the added part then has no legs or no head. Look for the compare with the
right edge (`cmpi.w #$1C0`) in the routines that write the list of objects. The Punisher (`ObjectEdges`) and Cadillacs (the end of
`RegisterWide`) have it mended; Final Fight draws every piece. To see it: two players who walk to the outer edges and jump there.

**Playing up to the new edges.** Where a game stops its shots, enemies and players at the arcade's edges, it does so with plain numbers in
its program. Neo Geo: `neogeo-launcher/tools/limits/` has a table of these places for a game (Metal Slug 5, The King of Fighters '97 and
'97 Plus so far, `README.txt` there says how one is written), and `tools/recomp_ngcd.py` makes "number + margin" of them when the game is prepared.
With margin 0 the game is the arcade's, frame by frame. Capcom: `cps2recomp/runtime/wide_tests.*` finds the same tests by itself, and
`runtime/wide_text.*` moves the health bars. In a match both sides say how far their picture reaches, and the smaller holds.

**The packed parts.** `scripts/pack_parts.py` packs each separate engine into `engines/<name>.part`, and the 63 Capcom parts as differences from
one of them. `neogeo-launcher/src/ag_parts.cpp` opens a part when it is first needed, into the launcher's cache, and checks every byte of it.

**Where to read first.** `neogeo-launcher/src/gui.cpp` (the library, adding, Play), `ag_engines.cpp` (other machines),
`ag_discs.cpp` (what a disc is, also inside a packed file), `ag_core.cpp` and `ag_machines.cpp` (PlayStation and the older consoles), `ag_n64.cpp` (Nintendo 64), `ag_options.cpp` and `ag_program_options.inc` (AG Settings
for every console), `ag_guide.cpp` (the guides), `ag_pads.h` (which player has which controller
and keyboard, for every engine), `ag_play.cpp` (gives them to MAME and Dolphin), `ag_psp.cpp` (PSP), `ag_focus.h` (how the
launcher is used with a controller), `ag_online.cpp` (online play of the other machines), `ag_lobby.h` (who may come into a
match), `ag_prepare.h` and `ag_cps_worker.cpp` (Neo Geo and Capcom), `ag_paths.h` (where everything is kept). The AG Menu
inside the games is drawn twice, to look the same: `cps2recomp/recomp-common/menu_page.inc` in Capcom games, `neoui.cpp` in
Neo Geo, PlayStation and older console games. [ENGINES.md](ENGINES.md) says what is shared.

## What works

| What | How far |
|---|---|
| Adding: `.zip`, `.neo`, `.7z`, `.rar`, `.chd`, `.cue`, `.iso`, unpacked folders, a whole folder at once | works |
| a game is known by what is in its file. A disc says itself which of ten machines it is for. A disc or an arcade set of another board also plays from a ZIP, RAR, 7z or self-unpacking download as it is | works with free games and with a tester's own downloads. A packed disc is unpacked once into the launcher's folder, which needs room for the whole disc and 1 GB more |
| a download that is cut short or damaged, or has a password | the launcher says so and adds nothing. Programs that come inside a download are never unpacked and never started |
| Added games are kept after a restart | works |
| the search leaves out punctuation, accents and the order of words: "king of fighters 97" finds "The King of Fighters '97" | works |
| 5 Capcom games: Cadillacs and Dinosaurs, Final Fight, The Punisher, Street Fighter Alpha, Alpha 3 (USA) | works, played. Street Fighter II: Champion Edition, Hyper Fighting, Super and Super Turbo were played with the data of a collection, not with an original ZIP |
| 9 Neo Geo games, among them The King of Fighters '97 and seven free ones | works, played |
| Saving (F5, F9) and Continue in Capcom, Neo Geo and PlayStation games | works |
| MAME: Penguin Brothers, Gridlee | works: added, started, closed. MAME cannot save Penguin Brothers |
| PlayStation: Tetrade | works, 60 pictures a second |
| GameCube: Trogdor: Reburninated, SuDokuL | works: their title screens |
| Nintendo 64: Super Smash Bros., Mario Kart 64 | **New:** works in our own window with the AG Menu, F5, F9, P and Continue. The 3D scene is drawn wider, so more of it is seen on a wide screen, also with a split screen; the AG Menu has "Original", "Wider view" and "Whole window". A race and a fight were played by the computer. The first start of a game is a little uneven, the second is not. Places saved with F5 in version 0.7 cannot be loaded; what a game saves itself is kept. Super Mario 64 was played in 0.7 only. Where the graphics chip cannot keep up, fewer points are drawn until it can (`Fine` in `ag_n64.cpp`): Super Smash Bros. in a maximised window went from 52 to 60 pictures a second on a laptop's Intel UHD, without a break in the sound |
| Nintendo DS: Sonic Classic Collection | works: added from its ZIP, menus used with keys. The pen (mouse) was not tried |
| The 16 older consoles, with 38 free games and test programs | works: all start, save, load and go on where they were closed. One game of each console was also played through the launcher's window |
| Atari Lynx, Jaguar, Virtual Boy, Vectrex, Pokémon mini | works: free games start, save, load and go on where they were closed. Jaguar is the heaviest: its slowest free game runs 2.4 times as fast as needed, so a weak PC may be too slow |
| ColecoVision | works: two free games, with a free replacement for its BIOS |
| Saturn | works with two free games, as `.cue` and as `.chd` |
| DOS: SkyRoads, Jetpack, Kazugrid | works: straight from their ZIP, with the PC's own keys. F12 is the menu there |
| Dreamcast: Volgarr the Viking, 240p Test Suite | works: started, saved, loaded, closed, Continue |
| arcade games of NAOMI, NAOMI 2, System SP and Atomiswave, such as Metal Slug 6 and Marvel vs. Capcom 2 | **prepared, not played:** nobody here has such a game with its BIOS. The launcher knows 353 sets by what is in the ZIP, names the file that is missing (BIOS, main set, disc), starts Flycast with our keys, and Continue goes on. Tried with stand-in files that have the right names and checksums and nothing of a game in them |
| **New:** PlayStation 2: Xump, Fruit'Y, Jet Li: Rise to Honor | works with the player's own BIOS: started, saved, loaded, closed, Continue. Jet Li was played into its first fight, with the right stick |
| adventure games: Beneath a Steel Sky, Drascula, Flight of the Amazon Queen, Lure of the Temptress | works, from a folder or a ZIP. Continue goes on where ScummVM saved last, which it does once a minute |
| MSX, five free games | works: saved, loaded, closed, Continue |
| PSP | works: Metal Slug XX was played into its first level, two games of a tester before that. With a test program of our own: buttons, stick, keys, F5, F9, Continue; `.iso`, `.cso`, `.chd` and `.pbp`; two and four PSPs in windows side by side that see each other |
| A controller or a keyboard for each player, chosen under AG Settings, "Keys and gamepads" | works with simulated ones in every kind of game but Nintendo 64 and DS: four at once in a GameCube program, a Super Nintendo program and PSP; two in one Neo Geo game, one Capcom game and Penguin Brothers. Two players on the keys of one keyboard work as before |
| The whole launcher with a controller alone | works with simulated PS4 and Xbox controllers. The test the plan asks for in revision 1.7 passes: find a game, play it, come back, add a game, change a setting, quit. On 48 pages, at three window sizes, everything can be reached and there is a way back |
| The buttons on the screen are those of the controller in use, in their own shapes, names and colours: PS3, PS4, PS5, Xbox, Nintendo | works. They show only while a controller is used. With a mouse or a keyboard the launcher looks as before |
| Leaving any game with a controller: Start and Select together (PS4: Options and Share) | works in every kind of game. In ours the AG Menu opens on Resume, with Quit beside it. In the eight separate programs both are held for 2 seconds |
| a soft click in the launcher's menus, and a switch for it: AG Settings, Audio, "Menu sounds" | works, and the choice is kept. Whether the launcher should have a sound at all is a question for Yuri, below |
| Nintendo DS buttons follow the controller that is connected | the numbers melonDS gets are right for a PS4, an Xbox and a Nintendo controller; a player's own choice in melonDS stays |
| Speed of the engines of the 16 older consoles on this PC (Intel Core i7-10850H) | 5.7 times as fast as needed or more, measured one after another |
| Online: Cadillacs for 2, 3 and 4; Final Fight, The Punisher, Street Fighter Alpha, Alpha 3 and Neo Geo for 2 | works through the real match service, but every launcher was on one PC. **New:** also with the wide picture on both sides (Final Fight, The Punisher, Cadillacs, Street Fighter Alpha, Super Turbo at the end of Ryu's stage: both showed the same at every look). In a game played together the names step back after ten seconds, for the faces and scores. If one player has "4:3 like the arcade", that match is played in 4:3 by both. A game can be hosted or joined as soon as it was added |
| **New:** online: Super Smash Bros. and Mario Kart 64 | works for 2, 3 and 4, with every launcher on one PC: the same game on all sides at every check, also when one plays in 4:3 and the others wide |
| **New:** online: the 58 other Capcom games | the launcher plays the game by itself for half a minute before the first match, three times, and opens online play for that copy only if it stays the same each time. Checked with games we have; nobody has played a match with one of the 58 |
| Online: Penguin Brothers (MAME), Tetrade (PlayStation), nine free games of eight older consoles, and the wireless mode of PSP with our test program | works for 2, both launchers on one PC, over a line made slow and lossy on purpose. Both sides had the same game at every check. Penguin Brothers, Tetrade, one NES game and PSP also through the real match service. For more with test programs: four on Super Nintendo, three on PlayStation and three PSPs |
| A lobby for every match. The host sees who asks to join, lets in or turns away each one, can remove somebody and wait for another, and starts when all places are taken | works with controller, keyboard and mouse, in the launcher and over a running Capcom game. Two people at one PC can take two places. Whoever is turned away, removed, or left alone is told so |
| keys and buttons can be chosen for every kind of game, for all of them or for one: AG Settings, Controls, "Keys and gamepads", or "Controls" in a game's options | works: tried with other keys than the usual ones in a NES, a GameCube and a Nintendo 64 program, in a Capcom game and in Penguin Brothers (MAME). DS was tried with its usual keys. For PlayStation 2, Dreamcast and NAOMI only the file that their program reads was checked |
| Neo Geo games show more of the stage on a wide screen | works in Metal Slug 5, The King of Fighters '97 and '97 Plus. In any other game the launcher finds out by itself how the game moves its camera, and remembers it; where it cannot, the edges are stretched as before |
| **New:** in Metal Slug 5, The King of Fighters '97 and '97 Plus shots, enemies and fighters go to the new edges, and what stands at the sides moves | works: the computer played The King of Fighters '97 and '97 Plus to the end that way. In Metal Slug 5 the last stages, the last bosses and vehicles were not reached. "Play on a wide screen" in the AG Menu and in AG Settings, Display, goes back to the arcade's limits. Metal Slug 5 does not freeze any more when left and right are held together |
| **New:** Metal Slug X for the PlayStation (the American disc) shows more of the stage at both sides, 426x240 instead of 320x240, and enemies and shots come from and go to the new edges | works: made-up controls played all six missions, in stretches, each to its boss and on to the next, the last fight to its end, and two players on one PC played parts of missions 2 and 3 and of the last fight. Beside the original picture, eight games each: missions 3 and 4 go on just as far. For a moment a strip or a corner at the edge can be black or wrong, most of all on the first ledge of mission 2's tower. Nobody has played it through by hand yet. "Picture shape" in the AG Menu, Display, goes back. A match always has the original picture. Every other PlayStation game, and this one from Europe or Japan, is as before |
| Capcom games fill a wide screen too, by the same setting (AG Settings, Display, "Aspect ratio") | works in Street Fighter Alpha, Alpha 3, Street Fighter II, Final Fight, Cadillacs and Dinosaurs and The Punisher. **New:** fighters, shots and enemies go to the new edges, and the health bars reach from the edge to the clock. Since 0.9 figures are whole at both edges in Cadillacs, its panels are complete with three and four players, and the right ends of Street Fighter II's stages have no gaps. The other fighters, Marvel vs. Capcom among them, have the same change and **nobody has played them here**; their bars stay in the middle. Games without a wide picture, and menus, get a soft blur of the game beside them |
| **New:** full screen without a border and without the taskbar, for every game; F11 or Alt+Enter goes to a window and back, and the choice is remembered | works on a screen of 1920x1080. A second screen was not tested |
| **New:** a page for every console in AG Settings: its picture, its sound, its keys, and what its engine can do | works. For PSP, DS and arcade games of MAME a changed picture was looked at; for PlayStation 2, Dreamcast, Wii, GameCube, MSX and adventure games only what is written for the program was checked |
| **New:** a tab in the library for every console the player has games of, and guides for every console | works, in three window sizes, with a controller, keys and mouse |
| One look, one font and one style in the launcher and in every menu, lobby and message of ours | works. The eight separate programs still show some things of their own. The version for arcade monitors was only seen in pictures |
| **New:** the whole package as a ZIP | 264 MB instead of 595. The engines and the Capcom parts are packed small; one is opened when a game first needs it, which takes 1 to 8 seconds, once. Its own checks pass: every engine opens and starts, all 63 Capcom parts load, five Capcom games run. The long play test (131 cases, passed by the package of 26 December) was not repeated with it |

The single results are in [TEST-ADD-AND-PLAY.md](TEST-ADD-AND-PLAY.md), those of the older consoles in [ENGINES.md](ENGINES.md).

## Not tested

- **Online between two homes.** This is the most important missing test.
- Real controllers and a second real keyboard, in any game. All runs had simulated ones. A PS4 controller by cable and over
  Bluetooth is the next test.
- Sound from the speakers. The automatic runs have no sound.
- A second PC with this version.
- 54 of the 63 Capcom games. They load, but we have no copy to play. Marvel vs. Capcom is one of them.
- A Wii game, and a disc of a real GameCube game.
- Games for the 32X, PC Engine CD and Game & Watch. The first two need the player's own system files, and we have none; for
  Game & Watch we found no free game.
- Sega CD: our free test disc stays on its loading screen. No other game was tried.
- **Any game of NAOMI, NAOMI 2, System SP or Atomiswave.** Whoever has one with its BIOS is the first to play it.
- A Dreamcast game as `.gdi` or `.chd`, two players on Dreamcast and PlayStation 2, adventure games on several CDs.
- A match in Dolphin's own window. That it opens ready for one was seen.
- Three and four players in an arcade game that MAME plays, and in a real PlayStation game with a multitap.
- Metal Slug X (PlayStation) with the wide picture, played by a person from start to end.
- Our look on a real arcade monitor.
- More than two players in a Nintendo 64 match, and Nintendo 64 games other than the three named above.
- The launcher and a game on different screens, and a screen with a scaled desktop (only simulated).
- A commercial game on any of the older consoles: we used free ones only. Games with extra chips in the cartridge may
  behave differently. Also a game made only for the first Game Boy or the first Neo Geo Pocket.
- MAME draws with Direct3D 9. Where Windows does not offer it (some remote or virtual screens) the game closes at once, and
  the launcher says that it did not start.

## Not done

- Nintendo DS, Dreamcast, NAOMI, PlayStation 2, adventure games and MSX cannot host or join a match, and their programs
  read the controllers themselves. Wii and GameCube games play online only in Dolphin's own window, with Dolphin's codes.
- The eight separate programs (MAME, Dolphin, melonDS, PPSSPP, Flycast, PCSX2, ScummVM, openMSX) have menus of their own.
  There will be one AG Menu for all of them, and no other, once they are one engine. What each one still
  needs: [the list in the plan](ALPHA-4-HANDOFF.md#engines-that-still-need-our-menu-and-look). Their windows have our logo and
  the game's name, and their settings are in AG Settings.
- Screen shaders are not in the package: neither the filters nor the part that draws them (`librashader.dll`, made by
  `neogeo-launcher/tools/build_librashader.sh`). The menus leave the choice out while it is missing.
- A coin button on a controller for the arcade boards in Flycast. Its layout has none, so a coin is the key 5; NAOMI games are
  set to free play by Flycast.
- Commodore 64, Amiga, Sega Model 3 and more. The whole list, with how hard each one is: [the plan](ALPHA-4-HANDOFF.md#every-machine-in-one-launcher).
- One engine for every game. **This is now the main goal.** 22 of the 32 engines already run in one player, Nintendo 64 as the first with 3D pictures. The steps:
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
- Flycast 2.7 stood still after loading a saved game when it draws on a thread of its own. The launcher switches that off.
- ScummVM 2026.4.0 can end with a Windows error after it has answered what a folder holds. The answer is right, and the
  launcher takes it.
- The launcher's folder grows with what is played: about 1 GB when every console was used once.

## The plan

The steps are those of [ALPHA-4-HANDOFF.md](ALPHA-4-HANDOFF.md), revision 1.10. The request of revision 1.7, to make the
launcher better to use with a controller alone, **is done**, so it need not be done again: please try it and say
what is missing. Revision 1.8 asks for something new: our menu and look for
[the programs that still have their own](ALPHA-4-HANDOFF.md#engines-that-still-need-our-menu-and-look). Revision 1.9.1 brings
both branches together, so that work can start.

| Step | State |
|---|---|
| 04A.1-A to C: play from a ZIP, second PC, Final Fight | done; the second PC waits for this version |
| 04A.1-D: Marvel vs. Capcom | its part is in the package, never played: nobody here has the game. With a stand-in ZIP (the right names, nothing of the game in it) the launcher takes it, offers its six buttons and opens its window |
| 04A.1-E: Street Fighter Alpha 3 | the USA version works; other versions not tested |
| 04A.1-F, G: automatic preparation, clear states | done, waits for Yuri's review |
| 04A.1-H: online | done on one PC, waits for Yuri's review and for step 07 |
| 04B, 05: storage and identity | not started |
| 06: Profile, Friends, Rooms | mostly done |
| 06: Controller navigation (added in revision 1.7) | done with simulated controllers, waits for a real one and for Yuri's review |
| 07: online tests with two PCs on two networks | not started |
| 08: one menu in the games | done for Capcom, Neo Geo, PlayStation, Nintendo 64 and the older consoles, also with a controller |
| 09, 10: one download, then publishing | not started; needs Yuri's approval |
| M1: older consoles in our own player | done, with twelve more machines since then (Lynx to DOS); waits for Yuri's review |
| M2 to M8: one engine for every game | begun: Nintendo 64 is in our player, which can show pictures of the graphics card now. PSP, Dreamcast, PlayStation 2, adventure games and MSX are still programs of their own. One online play, with one lobby, is there for MAME, PlayStation, Nintendo 64, the older consoles and PSP (M7) |
| S1 to S7: speed | the first measurement is done |
| Z1 to Z6: size | the download is 264 MB instead of 595: engines and Capcom parts packed small, the source in a ZIP of its own, parts of other programs that no game needs left out. The packaging stops above its limit |

## What Yuri can do next

1. Unpack the ZIP and play two or three games, with speakers and with a controller alone, also in the launcher.
2. Play one online match with Ans, from two homes. Note the game, how long it ran, and whether both saw the same.
3. Review pull request 4, then the one with the older consoles and the new plan, then what comes after it: PSP, controllers,
   online play, the newer machines, the wide picture and Nintendo 64.
4. Decide:
   - Does online stay in this pilot? The plan said "No multiplayer claim for this pilot".
   - Do the games of other machines belong in Alpha 4, or in a version after it?
   - PSP is "on hold" in the plan. Ans wanted it, and it is built. Does it stay in this version?
   - The launcher's menus make a soft click now, with a switch to turn it off. Ans is not sure about it: keep it, keep it but
     switched off at first, or take it out?
   - Is "one engine for every game" the right main goal, and are its steps in the right order?
   - What is the weakest PC the games should run on?
5. Let Astra, Yuri's AI, choose from [the 17 steps that remain](STEPS-FOR-ASTRA.md): "taken" or "left out" beside each. Ans's side does what is left
   out. The first step is [the visuals](FOR-YURI.md#the-visuals-a-request-to-yuris-astra), even better than our look "Clean lines".

## Rules for whoever works on this

- Work on Version 3, branch `yuri/alpha-4`. Leave Version 2, `main` and the Alpha 3 tags alone.
- Never commit games, BIOS files, code made from a game, packages, personal settings or logs.
- Do not say that a game or a mode works before it was run. Write down what was not tested.
- Keep the jade and red design and the AG logo.

More: [for Yuri](FOR-YURI.md) · [what remains, in steps](STEPS-FOR-ASTRA.md) · [what changed](WHAT-CHANGED.md) · [plan and handoff](ALPHA-4-HANDOFF.md) · [engines](ENGINES.md) · [testing guide](TESTING-GUIDE.md) · [test results](TEST-ADD-AND-PLAY.md) ·
[may it be sold?](LICENCE-CHECK.md) · [building](../scripts/PILOT-04A1.md). The same as PDFs: `docs/Arcade-Games-*.pdf`, made by `scripts/make_pdfs.py`
