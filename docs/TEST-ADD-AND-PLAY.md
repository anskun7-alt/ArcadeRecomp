# Add a game and play: test results

25 to 30 December 2026, up to version 0.9. Windows 11 Pro, build 26300. All runs hidden, on one PC. Where to get the free games: [the testing guide](TESTING-GUIDE.md). "Played" means coin, start and play with keys.

| Game | File | Added with | Played | Saves | Online |
|---|---|---|---|---|---|
| Cadillacs and Dinosaurs (World 930201) | dino.zip | folder | pass | not tested alone | 2, 3 and 4 players: pass |
| Final Fight (World, set 1) | ffight.zip | folder | pass | not tested alone | 2: pass |
| The Punisher (USA 930422) | punisheru.zip | + Add games | pass | 8 of 8 | 2: pass |
| Street Fighter Alpha | sfa.zip | folder | pass | not tested alone | 2: pass |
| Street Fighter Alpha 3 (USA) | sfa3u.zip | + Add games | pass | 8 of 8 | 2: pass |
| The King of Fighters '97 | kof97.zip | folder | pass | exact restore: pass | 2: pass |
| The King of Fighters '97 Plus | kof97pls.zip, no neogeo.zip | folder | pass | not tested alone | 2: pass |
| E-SRG 2.0.0 (free, GPL-3.0) | plain ZIP, and a ZIP in a ZIP | + Add games | pass after a fix | 8 of 8 | 2: pass |
| NeoBaja (free, its maker's GitHub) | neodrift.zip | + Add games | pass | exact restore: pass | 2: pass (without the launchers) |
| Warrior Man (free, its maker's page) | Warrior Man.neo | + Add games | pass after a fix | exact restore: pass | 2: pass (without the launchers) |
| 1ST Defence (free, its maker's page) | 1stdef.7z as downloaded, and 1stdef-mame.zip | + Add games | pass | exact restore: pass | 2: pass (without the launchers) |
| Seraph Zero (free, its maker's page) | the ZIP as downloaded | + Add games | pass | not tested | 2: pass (without the launchers) |
| Bubble Open, demo (free, its maker's page) | the ZIP as downloaded | + Add games | pass | not tested | 2: pass (without the launchers) |
| Blue And Red (free, its maker's page) | the ZIP as downloaded, .chd, .cue | + Add games | pass after fixes | not tested | 2: pass (without the launchers) |

Games of other machines (26 December, launcher built from this change):

| Game | Machine, played by | File | Result |
|---|---|---|---|
| Penguin Brothers (2000) | arcade, MAME 0.289 | penbros.zip, a player's own copy | added, played, its picture kept. MAME cannot save this game |
| Gridlee (free for non-commercial use) | arcade, MAME 0.289 | gridlee.zip | added with its folder, runs, closes, Continue is offered |
| Robby Roto, Star Fire (same) | arcade, MAME 0.289 | robby.zip, starfire.zip | added with their folder; not played |
| Tetrade (free, MIT) | PlayStation, PCSX ReARMed | .cue and .bin | added, runs at 60 pictures a second; closing, Continue and the F1 menu work |
| Trogdor: Reburninated, SuDokuL (free, MIT) | GameCube, Dolphin 2612 | .dol | added, run to their title screens, close normally |
| Super Mario 64, Mario Kart 64, Super Smash Bros. (USA) | Nintendo 64, RMG 0.9.1 (until version 0.7) | a player's own .z64 in a ZIP | added, start, Start pressed with the key 1, saved with F5, picture with F3 shown in the library |
| Mario Kart 64, Super Smash Bros. (USA) | Nintendo 64, our own player (version 0.8) | the same | a race and a fight played by the computer; one, two, three and four players; wide; full screen; F5, F9, P, Continue; two launchers online on one PC with the same game at every check |
| Metal Slug XX (USA) | PSP, PPSSPP 2.0.2 | a tester's own .iso in a file packed as 7z | added, unpacked, started, played into the first level |
| Jet Li: Rise to Honor (USA) | PlayStation 2, PCSX2 2.8.2 | a tester's own ZIP | added, unpacked, started, played into the first fight with the right stick |
| Sonic Classic Collection (USA) | Nintendo DS, melonDS 1.1 | a player's own .nds in a ZIP | added, starts, menus used with keys, its saves stay in the launcher's folder |
| 38 free games and test programs, each for its own console | 16 older consoles, ten engines | the console's own files, some in a ZIP | all start, save, load and continue; the single results are in [ENGINES.md](ENGINES.md) |
| One of them for each of the 16 consoles | the same | the same | added, played with keys in the launcher's window, F5, F9, F1, closed, Continue |

All of these programs were in the package's folder; nothing was downloaded. On this PC Dolphin took Microsoft's runtime files
from its own folder, so a PC without them should run it too (not tried on such a PC).

Library with eight games of six kinds: every tab has room at 760, 900, 1280 and 1920 points wide.
With 41 games of 21 machines the row of tabs still fits at these widths. The consoles that have no room are in the list
"More"; at 760 points it scrolls to the last one with the keys, and the console chosen there gets a tab.

The package with the older consoles in it (26 December, 391 MB, `ArcadeLauncher-04A1-test-2409a67.zip`) was made from the
change that adds them, with the Capcom parts that were built for pull request 4 (their source is the same). Its own checks
pass, and `pilot_play_test.ps1` with `dino.zip` and `ffight.zip`: 131 of 131.

From the same package, added and played in one library: NeoBaja (Neo Geo), Tetrade (PlayStation), Trogdor: Reburninated
(GameCube), Penguin Brothers (MAME), Super Mario 64 (Nintendo 64) and Sonic Classic Collection (Nintendo DS). All start, show
their picture and close normally. MAME draws with Direct3D 9, which the hidden desktop of these tests does not have; there it
was started with `-video gdi`.

No Wii game and no real GameCube or PlayStation disc was tried: we have none.

PSP, controllers and keyboards for each player, and online play of these machines (26 December, launcher built from this
change; PPSSPP 2.0.1, while the package takes 2.0.2). Controllers and keyboards were simulated, and both launchers of a match
were on one PC:

| Case | Result |
|---|---|
| PSP, a test program of our own as `.iso`, `.cso`, `.chd` and `.pbp`: buttons, stick, keys, F5, F9, Continue, closing in three ways | pass |
| Two and four PSPs on one PC, each with its own window and controller; they see each other | pass |
| PSP: our controller library cannot be put beside PPSSPP, or another one is already there | the game starts all the same |
| Four controllers: a GameCube program in Dolphin, a controller test on the Super Nintendo; there also four keyboards | pass |
| Two controllers, and two keyboards: Penguin Brothers reaches "1P2P co-op" | pass |
| 29 console games played twice with the same controls | the same, after one fix (Berta, Atari 2600) |
| Matches with a code, a line with 40 ms delay and 1 of 100 packets lost: nine games of eight consoles, Penguin Brothers, Tetrade | pass, the memories the same at every check |
| PSP over the same line: 200,000 bytes each way and messages all the time | pass |
| Penguin Brothers, Tetrade, Thwaite (NES) and the PSP program through the real match service on the internet | pass |
| Hosting and joining from the launchers' own pages: a NES game, the PSP program | pass |
| The friend's game is not in the list: the launcher names it | pass |
| Dolphin's own window for online play, opened with name and folder filled in | it opens; no match was played |

The launcher with a controller alone, and the lobby (27 December, launcher built from this change). Every controller was
simulated, and all launchers of a match were on one PC:

| Case | Result |
|---|---|
| Only a controller, PS4 and Xbox: find a game, play it, leave it, add another one from a folder, change a setting, quit | pass |
| 48 pages of the launcher at 780x540, 1280x760 and 1920x1080: everything on them can be reached, and there is a way back | pass |
| Two themes and three text sizes at the smallest window | pass (by picture) |
| Names, shapes and colours of the buttons: PS3, PS4, PS5, Xbox 360, Xbox One, Nintendo | pass (by picture) |
| Leaving with Start and Select: NES, SNES, PlayStation, Neo Geo, a Capcom game, MAME, Dolphin, PSP, Nintendo 64, DS | pass |
| The button that closes the menu over a game does nothing in the game until it is pressed again | pass, after a fix |
| DS: the buttons' numbers in melonDS for a PS4, a Nintendo and no controller; a player's own choice | pass, after a fix |
| A lobby of three and four: let in, turn away, remove, wait for another, change the places, start when full; MAME, Mega Drive, Super Nintendo, PlayStation, Cadillacs, Neo Geo (2) | pass, the same game on every side |
| The lobby worked with a controller, with keys and with the mouse, in a console's window, over a Capcom and over a Neo Geo game | pass |
| Hosting from a Capcom game's own menu: the host is asked, a friend who drops out comes back, the own game goes on afterwards | pass |
| A window or a lobby is closed with its X: the others are told at once | pass, after a fix |
| A launcher without the lobby plays a match of two, and is told to get the newest version for a bigger one | pass |
| Two people at one PC in a match of three | pass |
| Three PSPs in one match | pass |

The newer machines, and games known by what is in the file (26 to 28 December). The branches of the controllers and of the newer
machines were joined on 28 December, and the most important cases were run again with the joined launcher (marked "joined").
Controllers were simulated, nothing was heard, and the desktop of the tests was hidden:

| Case | Result |
|---|---|
| Lynx, Jaguar, Virtual Boy, Vectrex, Pokémon mini, 15 free games: start, picture, sound, a saved game comes back exactly, Continue | pass, joined. "Mainframe" (Pokémon mini) follows the PC's clock, so no two runs are the same |
| ColecoVision, two games with a free replacement of its BIOS: one from a ZIP, one played: keys, F5, F9, Continue | pass, joined |
| Saturn: Disasteroids, Twelve Snakes, as `.cue` and `.chd` | they start, save and go on; a picture may come one earlier or later than before, the same with both launchers |
| Sega CD: 240p Test Suite, hazzaMCD | fail: the engine's own loading screen stays |
| DOS: SkyRoads, Jetpack, Kazugrid, God of Thunder: keys, saving, Continue | pass, joined; SkyRoads also through the window there |
| Dreamcast: Volgarr. PlayStation 2: Xump. MSX: Triton. Play, close with Start and Select, Continue, close | pass, joined |
| Adventure game: Drascula. Play, close with Start and Select | pass, joined |
| PSP: two games of a tester's own, from `.iso` and one also from its ZIP; one was played into a fight | pass, joined; one of them ended by itself after 51 seconds in one of five runs, and we do not know why |
| Leaving with Start and Select held: also a GameCube and a MAME game | pass, joined |
| Neo Geo: The King of Fighters '97 and Metal Slug 5. Prepared in 87 and 67 seconds, played, closed, Continue; F5 and F9 in Metal Slug 5; the wide picture | pass, joined. In the wide picture a mission of Metal Slug 5 starts with a dark strip at the right edge for a moment |
| **28 December:** the wide picture in Neo Geo games. Metal Slug 5, The King of Fighters '97 and '97 Plus, long parts at two widths, compared with the same game run beside itself; saving, loading and Continue in the window; three free games | pass: the game's memory and sound are the same with and without it. One free game does not say how it moves its camera and keeps the stretched edges. In the attract mode of The King of Fighters '97 two small flaws are left |
| **28 December:** the wide picture in Capcom games. Street Fighter Alpha, both ends of 13 stages; Alpha 3, both ends of 26 stages; The Punisher, 5,000 frames of its street. A fight in the window, saving, loading and Continue; the launcher's setting and the game's own | pass: 6,000 frames each of Alpha and Alpha 3 play the same with and without it. In one stage of Alpha a strip of sky two dots wide shows for a few frames |
| **28 December:** keys and buttons chosen by the player: all 43 machines by `scripts/test_buttons.sh`, with the usual keys and with others; the window of a NES, a GameCube and a Nintendo 64 program, a Capcom game and Penguin Brothers with chosen keys, DS with the usual ones | pass. PlayStation 2, Dreamcast and NAOMI: only the settings file that is written for their program was checked |
| Arcade boards of Flycast, with stand-in files (right names, sizes and checksums, nothing of a game in them; the BIOS a small program of our own that draws stripes): a whole set, one under another name with the BIOS inside, one without its BIOS, without its main set, without its disc, with parts missing | each is known and named, and the file that is missing is named. With the BIOS added later it is ready. It starts, closes, and Continue goes on. Flycast's own page of controls shows our keys with the game's names for them |
| **A real game on these boards** | **not tried: nobody here has one** |
| A disc in a ZIP, a RAR and a file that unpacks itself: known, named, unpacked once, played | pass: an arcade set, a PlayStation 2 disc of 4 GB and a PSP disc |
| The same, cut short, damaged or with a password | nothing is added and the launcher says why |
| The launcher is closed, or the game taken off the list, while a disc is unpacked | nothing half-done is left |
| The menu sound: each kind of action, off, off after a restart, no loudspeaker | pass |

The other 58 Capcom games were built and load. Four versions of Street Fighter II were played with the data of a collection; of the other 54 we have no copy, so nobody has played them here. Online opens for a copy of them only after the launcher has checked it by itself.

## What 0.8 and 0.9 added, 29 and 30 December

| Case | Result |
|---|---|
| Nintendo 64 in our own window: Super Smash Bros. and Mario Kart 64. Started, saved, loaded, closed, Continue; a fight and a race played by the computer | pass. Places saved with F5 in version 0.7 cannot be loaded; what a game saves itself is kept |
| Its pace: Super Smash Bros. in a maximised window, on the built-in graphics of a laptop (Intel UHD) | 60 pictures a second, without a break in the sound. It was 52 |
| Online: both games for 2, 3 and 4, also with one player in 4:3 and the others wide | pass: the same game on all sides at every check |
| Metal Slug X (PlayStation, the American disc) in the wide picture, all six missions, played by made-up controls in stretches, each to its boss | pass. A strip or a corner at the edge can be black or wrong for a moment. Not played through by a person |
| The King of Fighters '97 and '97 Plus, fighters and shots go to the new edges | pass: the computer played both to the end |
| Metal Slug 5 with the new edges | pass as far as it was played: the last stages, the last bosses and vehicles were not reached |
| Capcom games with the new edges: Street Fighter Alpha, Alpha 3, Street Fighter II, Final Fight, Cadillacs and Dinosaurs, The Punisher | pass. Cadillacs with complete panels for three and four players |
| Online in the wide picture: Final Fight, The Punisher, Cadillacs, Street Fighter Alpha, Super Turbo | pass: both sides showed the same at every look |
| Online for the other Capcom games: the launcher first plays the game by itself, three times half a minute | pass with games we have. Nobody has played a match with one of the 58 others |
| PlayStation 2: Xump, Fruit'Y and Jet Li: Rise to Honor, with a player's own BIOS | pass; Jet Li was played into its first fight |
| PSP: Metal Slug XX | pass, played into its first level |
| Settings of every console in AG Settings | PSP, DS and MAME: the changed picture was looked at. PlayStation 2, Dreamcast, Wii, GameCube, MSX and adventure games: only what is written for the program was checked |
| Full screen without a border, F11, Alt+Enter | pass on a screen of 1920x1080; a second screen was not tried |
| The package of 0.9 | every engine opens and starts, all 63 Capcom parts load, five Capcom games run. The long play test (131 cases, passed on 26 December) was not repeated with it |
| **Not offered yet:** the look "Clean lines" | twelve scenes drawn the same on older and newer processors, with one and four threads. One picture takes 4 to 6 ms. Metal Slug 5 and Final Fight keep their pace; in Metal Slug X 179 of 4,500 pictures were slightly late. The comparison with the original in many games is still to come |

## What was checked

| Case | Result |
|---|---|
| A game split over two folders is joined, and still there after a restart | pass |
| "+ Add games", "Add the whole folder": games in it and in folders inside it are added | pass |
| A part is missing: the ZIP that has it is named; adding it makes the game ready | pass |
| A `.rar` made by WinRAR | pass |
| Added games are still there after a restart, also in a folder with accents in its name | pass |
| Continue: The Punisher goes on where it was closed | pass (by picture) |
| Three people at one PC, nothing set; four with Players set to four | pass (by picture) |
| Two people at one keyboard, each with their own keys: dino, sfa3 | pass (by picture) |
| Replay, restore, rollback: dino, ffight, punisher, sfa, sfa3 | pass, every frame |
| Restore and rollback: KOF '97 | pass, every frame |
| Launcher to launcher with a code: ffight, punisher, sfa, sfa3, kof97, E-SRG (2), dino (3 and 4); one leaves, the host goes on | pass |
| The same through the real match service on the internet: kof97 (2), dino (3 and 4) | pass |
| A part of a game that was not prepared: noted, prepared again and started again by itself | pass |
| Every packet through that service's relay on the internet: sfa3 (2), dino (3 and 4) | pass, the same game on every frame |

## Found and fixed

- E-SRG ended by itself when some buttons were pressed: its sound program jumps where the translator did not look. It could happen to any Neo Geo game; Warrior Man does it too.
- Neo Geo games started with Enter only, while the read-me said 1. Now both start them.
- Player 2 had no keys in the Capcom games.
- A game that is only a ZIP could not host or join.
- NeoBaja's file is called neodrift.zip and was listed as "Neo Drift Out". A ZIP that has a known game's name but none of its files is now listed under its file name.

- Downloads as their makers pack them: a game in a ZIP in a ZIP, a `.neo` in a ZIP, and one ZIP with the same game for several machines. The game is listed once.
- Blue And Red closed by itself. It reaches much of its program through addresses made while it runs, and the translator did not look there. If another game does something like it, the launcher now adds the missing part and starts the game again.
- A `.chd` made from a plain `.iso` was refused with "could not read disc".
- A file for another machine now gets a message that says what it is.
- A prepared game keeps only what it needs: a big one takes 150 MB less.
- Online, one side of a PlayStation or console game could wait a little in nearly every picture, and then sent its controls
  up to 7 pictures ahead for nothing. In a match of Thwaite 504 waits in 1,200 pictures became 4, and 7 pictures became 2.
- Atari 2600 games start with a memory filled by chance, so both sides of a match could get another game. The host's goes over.
- A third player with only a keyboard had no place in Super Nintendo games: the adapter for five came only with a controller.
- MAME's window was 320x240 on some screens. It now takes up to 1280x960.
- The launcher's keys for MAME also pressed switches of the game: F1 and F2 changed Penguin Brothers, and in a match the two
  games came apart. Our menu keys no longer reach the game, its test mode is on F2, and a match has no game switches.
- Hosting from inside a Capcom game let everybody in without asking.
- Nintendo DS: on a PS4 controller the buttons were mixed up, because melonDS counts them and every controller counts its own way.
- On a Nintendo controller A and B, and X and Y, were the wrong way round in games of consoles, MAME, Dolphin and PSP.
- With Start and Select pressed in the same moment, the menu of a console game opened and closed at once.
- Quitting a game with a controller took seven presses in the menu. It takes one step and two presses now.
- Closing the lobby or a match of a console game with the window's X did nothing.

## Open

- KOF '97 online: a match's recorded controls played back offline give another game from the second frame on. Both players do agree on every frame, and restore and rollback are exact. The build before this change does the same.
- Warrior Man's other file, WarriorMan_Darksoft.zip, is made for a flash cartridge and does not play. The launcher needs the .neo file.
- Sea Fighter (free, for Neo Geo) starts with a black picture. Its author's page says it does not work any more.
- **Not tested:** two PCs on two networks, real controllers, sound from speakers, a real arcade monitor.
