# Arcade Launcher (ArcadeRecomp)

One Windows launcher for old games: arcade machines, PlayStation 1 and 2, PSP, Nintendo 64, GameCube, Wii, Dreamcast,
the older consoles, DOS and more. You add your own game files and press Play. Many games you can play with a friend
over the internet.

## Download

### [Download Arcade Launcher 0.9 for Windows](https://github.com/anskun7-alt/ArcadeRecomp/releases/download/v0.9/ArcadeLauncher-0.9-windows.zip)

Test version of 30 December 2026, 264 MB. [What is new, and older versions](https://github.com/anskun7-alt/ArcadeRecomp/releases)

1. Unpack the whole ZIP into a new, empty folder.
2. Start `arcade-launcher.exe`. If Windows says "Windows protected your PC": **More info**, then **Run anyway**. The
   program is not signed, so Windows does not know it.
3. Press **+ Add games** and choose your game's file. It gets ready by itself; then press **Play**.

Everything that plays the games is in the ZIP: nothing else has to be installed or downloaded. No game is included.
**Guides** in the launcher has a page for every console: what you need, how to add it, and what happens then. The keys
are in `READ ME FIRST.txt`, and a controller works too.

## Play with a friend

You both need this same version and the same game file.

1. One of you chooses the game and presses **Host match**. The launcher shows a short code: send it to your friend.
2. Your friend opens **Private match**, pastes the code and presses **Join**.
3. The host sees who asks, lets them in and starts the match.

| Games | Online |
|---|---|
| Neo Geo | yes, for 2 |
| Capcom: Street Fighter Alpha, Alpha 3, Final Fight, The Punisher | yes, for 2 |
| Capcom: Cadillacs and Dinosaurs | yes, for 2, 3 or 4 |
| The other Capcom games, Marvel vs. Capcom and Street Fighter II too | for 2, if the game runs the same way each time: the launcher tries that by itself for half a minute before the first match |
| Nintendo 64: Super Smash Bros., Mario Kart 64 and others | yes, for 2 to 4, tried by the launcher first |
| PSP | games with a wireless mode, for 2. Tested only with a small program of our own |
| Other arcade games (MAME), PlayStation, and the older consoles with two controllers | yes, if the game runs the same way twice: the launcher tries that by itself the first time, and says so if not |
| Wii and GameCube | only in the window of Dolphin, the program that plays them. We have not tried a match there |
| Nintendo DS, Dreamcast, NAOMI and Atomiswave, PlayStation 2, adventure games, MSX | **not yet** |

So far online play was only tested with several launchers on one PC, not between two homes. Please tell us how it goes.

## What it plays

| Games | Played by |
|---|---|
| Neo Geo, Neo Geo CD | our build of Neo Geo Launcher |
| 63 Capcom arcade games (CPS-1 and CPS-2) | our build of cps2recomp, straight from their ZIP |
| Other arcade games | MAME |
| Arcade games of NAOMI and Atomiswave, Dreamcast | Flycast |
| PlayStation, NES, Super Nintendo, Game Boy, Color and Advance, Mega Drive, Master System, Game Gear, SG-1000, Neo Geo Pocket, WonderSwan, PC Engine, Atari 2600, 7800, Lynx and Jaguar, ColecoVision, Vectrex, Virtual Boy, Pokémon mini, Game & Watch, Sega CD, 32X, Saturn, PC Engine CD, DOS | small engines inside the launcher |
| Nintendo 64 | mupen64plus and GLideN64, in the launcher's own window |
| PlayStation 2 | PCSX2 |
| PSP | PPSSPP |
| Nintendo DS | melonDS |
| GameCube, Wii | Dolphin |
| Point-and-click adventure games | ScummVM |
| MSX | openMSX |

On a wide screen Neo Geo games, Capcom's fighters and Nintendo 64 games show more: you see more of the stage at the left
and right. In Metal Slug 5, The King of Fighters '97 and '97 Plus, the Street Fighter games, Final Fight, Cadillacs and
Dinosaurs and The Punisher you also play there, up to the new edges. So you do in Metal Slug X for the PlayStation (the
American disc). The others show their own picture.

The games look as they always did. A new look with smoother lines is being worked on and is not in this version yet.

It is a test version. Which games were really played, what was not tested and what is known to go wrong is in
`docs/STATUS.md` of the source (see below).

## No games are included: add your own copy

**This project contains no games, no BIOS files and no code translated from a game.** There are no
download links either, and please do not ask for them. You need your own legal copy of every game
you want to play, and you add its files yourself.

- An arcade game must be the ZIP as MAME names it, such as `mvsc.zip`. If a part is missing, the launcher says which.
- ColecoVision, Vectrex, 32X, PC Engine CD, PlayStation 2, NAOMI and Atomiswave also need a system file (BIOS) of your own.
  Neo Geo and PSP do not.
- A Neo Geo game is prepared once on your PC. What is made then holds the game's own code: do not upload it or pass it on.

This is a fan project. It is not made, approved or supported by SNK, Capcom, Nintendo, Sony, Sega or any other owner of the
games and machines. All names and trademarks belong to their owners and are used only to say which games work.

## The source

- **Of version 0.9:** the second file of the release,
  [`ArcadeLauncher-0.9-windows-source.zip`](https://github.com/anskun7-alt/ArcadeRecomp/releases/download/v0.9/ArcadeLauncher-0.9-windows-source.zip)
  (39 MB), together with the source of the small engines. The other programs (MAME, Dolphin and so on) are there as their
  makers publish them; `licenses` in the download says where their source is.
- **The folders here on `main`** are still those of version 0.6, for Neo Geo and Capcom only.

| Folder | What |
|---|---|
| `neogeo-launcher/` | [Neo Geo Launcher](https://github.com/vornoff/neogeo-launcher) 0.19 by vornoff (commit 34b670f) with our changes: the new look, online play, faster save states |
| `cps2recomp/` | [cps2recomp](https://github.com/tmcleroy/cps2recomp) by tmcleroy (commit 9b61346) with our changes: the host's say, more players |
| `patches/` | our changes as patch files on those two commits (as of release 0.6) |
| `share_files/` | the guide and text files that go beside the launcher |
| `scripts/` | build and test scripts |

The in-game screenshots and videos of the two original projects are left out on purpose, so some
pictures in their own README files do not show here.

The short match codes use the match service of cps2recomp for now (thanks to its author). The people in a match can see each
other's internet address, as in most games.

## Building version 0.6 from the folders here

On Windows with [MSYS2](https://www.msys2.org) (UCRT64 shell): gcc, cmake, ninja, python and SDL2.

```
cd neogeo-launcher
cmake -S . -B build/cmake -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake
```

Preparing a Neo Geo game also needs TinyCC in `neogeo-launcher/tcc` (`scripts/build_tcc.sh` builds it from
its source). For CPS games see [cps2recomp/docs/BUILDING.md](cps2recomp/docs/BUILDING.md); your own game
set is needed to build one. The scripts in `scripts/` have the folder `D:\Dev\Projects\ArcadeRecomp`
written in them: change it to yours. How to build 0.9 is in its own source, `docs/STATUS.md`.

## Licences

The whole is under the GNU General Public License version 3 ([LICENSE](LICENSE)), because the online play
comes from cps2recomp. The Neo Geo Launcher itself is MIT (`neogeo-launcher/LICENSE`), and the parts in
the `third_party` folders keep their own licences. See [share_files/README-licences.txt](share_files/README-licences.txt).
The programs and engines in the download keep theirs; the texts are in its folder `licenses` and beside each program.

Thanks to vornoff and tmcleroy, whose work this is built on, to [YuriBoyka-web47](https://github.com/YuriBoyka-web47/ArcadeRecomp)
for the design of the launcher and the plan it follows, and to the makers of
MAME, Dolphin, RMG, mupen64plus, GLideN64, melonDS, Flycast, PCSX2, PPSSPP, ScummVM, openMSX, PCSX ReARMed and all the
smaller engines.
