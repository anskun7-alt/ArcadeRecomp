# Arcade Games: what changed

30 December 2026. Every version, the newest first. The downloads are on the [releases page](https://github.com/anskun7-alt/ArcadeRecomp/releases); to play together, everybody needs the same version. The newest source is on the branch [ans/joined](https://github.com/anskun7-alt/ArcadeRecomp/tree/ans/joined), and all its changes one by one are in [its history](https://github.com/anskun7-alt/ArcadeRecomp/commits/ans/joined).

## After 0.9: in the source, not in a download yet

- **The look "Clean lines" draws better and faster.** Jaws, ears, necks and hair stay whole, thin lines run on instead of breaking up, and bars of small squares are smooth. One picture takes 4 to 6 thousandths of a second instead of 40 to 60.
- It is **not offered in any menu yet**. Hands and toes still go wrong in it, among other things. Yuri's Astra is asked to recreate the visuals, even better: [the request](FOR-YURI.md#the-visuals-a-request-to-yuris-astra).

## 0.9, 30 December 2026

### Added

- A game gets ready by itself as soon as it is added, much faster than before. A line above the games shows how far it is and can cancel it, and another game can be played meanwhile.
- "Host match" explains how a match works, for each kind of game.
- The launcher finds the right width of the picture of a Neo Geo game by itself.

### Changed

- A maximised window is filled to its edges, without thin black lines.
- New usual keys: the arrows to move, A S D F for the buttons, Q W E R for the ones at a controller's front; A S D and Z X C in games with six buttons. Keys somebody chose stay.
- The AG Menu closes with a click beside it. Settings say "Reset to default", and what the default is.
- In a match the names make room for the faces and scores after ten seconds.
- About 1,000 files that nothing used are gone.

### Fixed

- Metal Slug X (PlayStation): the wide screen is played in to its edges, and bosses stand whole in the picture.
- Nintendo 64 keeps its pace and its sound in a large window and in full screen.
- Metal Slug 5: no loose arm, foot or strip any more behind an enemy at the edge.
- Cadillacs and Dinosaurs: figures stay whole at both edges, and with three or four players every face, name and health bar is complete.
- Street Fighter II: no gaps any more at the right end of the stages. Street Fighter Alpha 3: the words on the gauges have their right shape.

## 0.8, 29 December 2026

### Added

- The wide picture is played in: shots, enemies and fighters go to the new edges in Metal Slug 5, The King of Fighters '97 and '97 Plus, the Street Fighter games, Final Fight, Cadillacs and Dinosaurs, The Punisher, and Metal Slug X for the PlayStation.
- Nintendo 64 in the launcher's own window, wide and online.
- PSP, and the arcade boards NAOMI and Atomiswave. Nobody has tried a real game of those two yet.
- A tab in the library, a page in the Guides and a page in AG Settings for every console.
- Full screen without a border and without the taskbar for every game.

### Changed

- The download is 56 % smaller. What plays a console is unpacked when its first game is played, which takes a few seconds, once.
- New messages, and the buttons of the controller in use in the menus and in "How to play".

### Fixed

- Metal Slug 5 does not freeze any more when left and right are held together.

## 0.7, 29 December 2026

### Added

- 42 machines, not only Neo Geo and Capcom: other arcade games, PlayStation 1 and 2, Nintendo 64, GameCube, Wii, Nintendo DS, Dreamcast, Saturn, the older consoles, DOS, adventure games and MSX.
- 63 Capcom games start straight from their ZIP. No game program has to be built any more.
- Neo Geo games and Capcom's fighters show more of the stage on a wide screen.
- The whole launcher works with a controller alone, and shows the buttons of the controller in use.
- Own keys and buttons for every kind of game.
- A lobby for every match: the host sees who asks, lets in or turns away, and starts when everybody is there.
- Save anywhere with F5 and F9, and Continue. A few arcade games cannot be saved.

### Fixed

- In Neo Geo games enemies and objects at the edge stay whole, and in front of or behind each other as they should be.

## 0.6, 0.5 and 0.4, 16 December 2026

- **0.6:** games show up by themselves from the usual folders; short codes for a match without setting anything up; one page for hosting and joining; `neogeo.zip` is no longer needed.
- **0.5:** Capcom games are found in a cps2recomp folder, also under other names, and can be played online; a first wide picture for Neo Geo.
- **0.4:** the first download. Neo Geo and Capcom games in one library, host and join without a VPN, and the host decides who comes in.

## 0.3 to 0.1, 15 December 2026

- **0.3:** online play by short or direct code, the new look in dark and light, the 16:9 picture. Source only.
- **0.1:** the first step: a Neo Geo game's state became small and fast enough to go back in time for online play. Source only.

## Where this comes from

Built on [Neo Geo Launcher](https://github.com/vornoff/neogeo-launcher) by vornoff (MIT) and [cps2recomp](https://github.com/tmcleroy/cps2recomp) by tmcleroy (GPL-3.0). The engines of the other machines, with their versions and licences, are in [ENGINES.md](ENGINES.md). No games, no BIOS files and no code made from a game are included. Not connected to SNK, Capcom, Sony, Nintendo, Sega or any other owner of the games.
