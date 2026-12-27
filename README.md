# Arcade Games | Alpha 4 development

**[Start here: what works, what does not, and what is next](docs/STATUS.md)** · [Testing guide](docs/TESTING-GUIDE.md) · [Development plan and handoff](docs/ALPHA-4-HANDOFF.md) · [Shareable PDF, rev 1.9.1](docs/Arcade-Games-Development-Plan.pdf) · [Engines](docs/ENGINES.md) · [Windows pilot instructions](scripts/PILOT-04A1.md)

On `yuri/alpha-4`, players add their own game files and press Play: Neo Geo, 63 Capcom games, other arcade games, PlayStation 1 and 2, Wii, GameCube, Nintendo 64, Nintendo DS, PSP, Dreamcast, Saturn, Sega CD, DOS, MSX, adventure games, and the older consoles from the Atari 2600 to the Game Boy Advance: 43 machines. Everything that plays them is in the test package, which is sent to testers and is not on GitHub. It is a test version, not a release: the status page says what was really tested.

**Players:** [Alpha 3 Windows testing release](https://github.com/YuriBoyka-web47/ArcadeRecomp/releases/tag/v0.6.1-alpha.3) predates this pilot. GitHub's source ZIP is not a playable build. Supply your own lawful games and any required BIOS.

---

## Earlier launcher documentation

The notes below describe the original workflow, not the Alpha 4 ZIP-only pilot. Use the handoff above for current build instructions.

One Windows launcher for Neo Geo and Capcom CPS arcade games, with online play (rollback) for both.

## No games are included: add your own copy

**This project contains no games, no BIOS files and no code translated from a game.** There are no
download links either, and please do not ask for them. You need your own legal copy of every game
you want to play, and you add its files yourself:

| System | What you add | Where |
|---|---|---|
| Neo Geo | the game's `.zip` (`neogeo.zip` too if you have it: the real start-up picture) | Downloads, Desktop, Documents or the `games` folder: found by themselves. Or any folder you add |
| Neo Geo CD | the game's folder or disc image | the same |
| Capcom CPS | a game program you build from your own game set, and the set's `.zip` | `cps` and `cps\roms`, or any folder you add in the launcher, see [share_files/README-CPS.txt](share_files/README-CPS.txt) |

A prepared Neo Geo game and a built CPS game program both hold the game's own code. They are made on
your PC from your files: do not upload them or pass them on.

This is a fan project. It is not made, approved or supported by SNK, Capcom or any other owner of the
games. All game names and trademarks belong to their owners and are used only to say which games work.

## Download

Get `ArcadeLauncher-0.6-windows.zip` from the [Releases](../../releases) page, unzip it and start
`arcade-launcher.exe`. It finds your own games in the usual places by itself.

## What it does

- Neo Geo and CPS games in one library, dark and light look, keyboard, mouse and gamepad
- Finds your games by itself (any file name; also .7z, .rar and unpacked folders)
- Host and join a match from one page in the launcher, with a short code, no VPN and nothing to set up
- The host decides who comes in: ask each time, friends only, or anyone with the code
- Three or four players online in Cadillacs and Dinosaurs (other co-op CPS games: in the source, not tried)
- 16:9 (with more of the stage where a Neo Geo game allows it), 4:3 and screen filters

It is a test build. Online play was tested with several copies on one PC, not yet between two homes.
For now the short codes use the match service of cps2recomp (thanks to its author); a service of our own
comes later ([service/README.txt](service/README.txt)). When no service answers, the launcher uses longer direct
codes. The full guide is [share_files/GUIDE.txt](share_files/GUIDE.txt).

## What is in this repository

| Folder | What |
|---|---|
| `neogeo-launcher/` | [Neo Geo Launcher](https://github.com/vornoff/neogeo-launcher) 0.19 by vornoff (commit 34b670f) with our changes: the new look, online play, faster save states |
| `cps2recomp/` | [cps2recomp](https://github.com/tmcleroy/cps2recomp) by tmcleroy (commit 9b61346) with our changes: the host's say, more players |
| `patches/` | our changes as patch files on those two commits (as of release 0.6) |
| `service/` | the match service of cps2recomp, to run on your own Cloudflare account |
| `share_files/` | the guide and text files that go beside the launcher |
| `scripts/` | build and test scripts |

The in-game screenshots and videos of the two original projects are left out on purpose, so some
pictures in their own README files do not show here.

## Building

On Windows with [MSYS2](https://www.msys2.org) (UCRT64 shell): gcc, cmake, ninja, python and SDL2.

```
cd neogeo-launcher
cmake -S . -B build/cmake -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake
```

Preparing a Neo Geo game also needs TinyCC in `neogeo-launcher/tcc` (`scripts/build_tcc.sh` builds it from
its source). For CPS games see [cps2recomp/docs/BUILDING.md](cps2recomp/docs/BUILDING.md); your own game
set is needed to build one. The scripts in `scripts/` have the folder `D:\Dev\Projects\ArcadeRecomp`
written in them: change it to yours.

## Licences

The whole is under the GNU General Public License version 3 ([LICENSE](LICENSE)), because the online play
comes from cps2recomp. The Neo Geo Launcher itself is MIT (`neogeo-launcher/LICENSE`), and the parts in
the `third_party` folders keep their own licences. See [share_files/README-licences.txt](share_files/README-licences.txt).

Thanks to vornoff and tmcleroy, whose work this is built on.
