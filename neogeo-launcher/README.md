# Neo Geo Launcher

Play Neo Geo cartridge and CD games on Linux and Windows. The launcher translates each game's 68000 main
program and Z80 sound program to C and compiles them for your CPU. The hardware around them is still emulated:
the video and sound chips and the timing. The BIOS is replaced by the launcher's own code.

You bring your own cartridge sets and disc images. No game data or BIOS files are included, and everything
the launcher builds stays on your computer.

![Library](docs/screenshots/library.png)

[Download](../../releases/latest) · [Manual](docs/MANUAL.md) · [Changelog](CHANGELOG.md)

## Support

If you want to support the project, you can buy me a döner:

<p align="center">
  <a href="https://www.buymeacoffee.com/vornoff"><img src="https://img.buymeacoffee.com/button-api/?text=Buy%20me%20a%20d%C3%B6ner&amp;emoji=%F0%9F%A5%99&amp;slug=vornoff&amp;button_colour=941F29&amp;font_colour=FFF3D6&amp;font_family=Cookie&amp;outline_colour=000000&amp;coffee_colour=ffffff" alt="Buy me a döner" /></a>
</p>

## Features

| System | Formats | Notes |
|---|---|---|
| **AES / MVS** | MAME/FBNeo ZIP sets and `.neo` files | [Home or arcade mode](#home-and-arcade-mode) |
| **Neo Geo CD** | CHD, CUE (BIN, ISO, MP3, WAV) and ISO images, also packed in a ZIP | CD audio and memory card |

- A library you can use with a gamepad, with filters and play time per game.
- Key and button mapping for all games or for individual games.
- 10 save slots per game, optionally loading the latest one when a game starts.
- CRT shaders, a 304- or 320-pixel picture width before shaders and an integer scale limit for fullscreen.
- Borderless or exclusive fullscreen. On VRR displays games can run at their original refresh rate
  (59.60 Hz at home, 59.19 Hz in the arcade), otherwise at 60 Hz with vsync.
- Region, soft DIPs and CPU speed per game.
- Updates from inside the launcher, optionally checked automatically at startup.
- Game titles from a DAT file in the ROM folder.

### What's new in 0.19

- Games run without a CPU interpreter. Translations from earlier versions have to be rebuilt once,
  see [Why games are translated again](#why-games-are-translated-again-in-019).
- Neo Geo CD games as CUE sheets with ISO, BIN, MP3 or WAV files, single ISO images and ZIPs.
- Auto picture width for Neo Geo CD games.
- Game titles can come from a DAT file in the ROM folder.
- Optional automatic update checks and installation.
- On Windows the library returns to the foreground when a game ends.
- Fixed garbled text with some encrypted .neo files.
- When a game allows interrupts again, a waiting interrupt now starts one instruction later. A game whose
  interrupts follow each other very closely no longer stays black, as it did here and in other emulators.
  Timing in some other games shifts by a few CPU cycles. If a game behaves differently than before, please
  open an issue.

All earlier changes are in the [changelog](CHANGELOG.md).

![In-game menu](docs/screenshots/ingame-menu.png)
![Display settings](docs/screenshots/display-menu.png)

### How a game becomes native

Before you play a game for the first time, the launcher translates its 68000 main program and its Z80
sound program to C and compiles both for your CPU. This takes a few minutes per game. Press *Play* and the
game starts as soon as its translation is ready, or prepare everything in advance with *Translate all
games* in the main menu. A failed translation shows its reason under *Game Options → Error*.

From then on the game's code runs only as compiled code, without a CPU interpreter. Everything is found
and translated from your game files before you play. If a game reaches code the translation missed, it
stops, returns to the library and logs the address. Please report such cases. A few games write tiny jump
stubs into RAM while they run; these few instructions are carried out directly.

This only concerns the game's program code. The console hardware stays emulated, as in any emulator.

#### Why games are translated again in 0.19

Up to 0.18 the launcher contained CPU interpreters. The Z80 sound program always ran in one, and when a
game reached 68000 code the translation had missed, the interpreter ran that part. Version 0.19 removes
both interpreters to come closer to a complete static recompilation, where all game code is compiled
before playing. Translations made by earlier versions relied on the interpreter and do not contain the
sound program, so every game needs a new translation once.

The launcher does not start these translations on its own. Games with an old translation show *Outdated*
in the library. Press *Play* to translate and start a game, choose *Translate all games*, or turn on
*Settings → Auto-retranslate old games* to rebuild them in the background.

The original hardware's timing is kept, including its slowdown in busy scenes. If you'd rather play without
it, raise *CPU speed* in the game's settings.

### Home and arcade mode

Cartridges start in home mode (AES). For the arcade attract loop and credits (MVS), choose
*Settings → Cartridge system*, or set *Game Settings → System* for a single game.

Free play is on by default. To play with credits, turn it off under *Settings → Free play (arcade)* and
insert coins with *Select* on a gamepad or the *Coin* key (5 and 6 by default). High scores and other
arcade backup data are saved per game.

Games with a four-player arcade version show up twice in the library, once for each version.

### Your own shader presets

crt-guest-advanced, crt-royale, crt-aperture and other presets are included. To add your own, point
*Settings → My presets folder* at a complete RetroArch `shaders_slang` folder, so the relative paths inside
the presets keep working. In a game, open *Display → Preset → My presets*. Presets you use with RetroArch's
Vulkan driver work too. Large presets can take a moment to load.

## Installation

Download the latest version from the [releases](../../releases). On first start, add your ROM folders under
*Start → Settings → Add folder*.

### Windows

Windows 10 or 11, 64-bit, with an OpenGL 3.3 graphics driver.

1. Unpack `NeoGeoLauncher-<version>-windows-x64.zip` to a folder with a short path, for example
   `C:\Games\NeoGeoLauncher`.
2. Start `neogeo-launcher.exe`. If SmartScreen warns about an unknown publisher, choose *More info → Run
   anyway*.

Everything needed for translating games is included. Settings, saves and translations are kept in the
`user\` folder next to the EXE.

### Linux

64-bit x86 Linux with glibc 2.34 or newer and OpenGL 3.3.

1. Make the AppImage executable: `chmod +x NeoGeoLauncher-<version>-x86_64.AppImage`
2. Start it.

Translating games needs Python 3 and a C compiler from your distribution. `ccache` is optional and makes
translating a game again faster.

| Distribution | Translation tools | Only if the AppImage doesn't start |
|---|---|---|
| Debian / Ubuntu | `sudo apt install python3 gcc libc6-dev` | `sudo apt install libfuse2` (Ubuntu 24.04: `libfuse2t64`) |
| Fedora | `sudo dnf install python3 gcc` | `sudo dnf install fuse-libs` |
| Arch | `sudo pacman -S --needed python gcc` | `sudo pacman -S --needed fuse2` |

### SteamOS and Steam Deck

SteamOS ships without the C library headers, so translating fails with `stdint.h: No such file or
directory` until you install them. The C library is already installed, so it has to be reinstalled to bring
its headers back. In Desktop Mode, open Konsole and run:

```sh
sudo steamos-readonly disable
sudo pacman -S gcc glibc linux-api-headers
sudo steamos-readonly enable
```

A SteamOS update can remove these packages again. If games stop translating after an update, run the
commands once more. To start games from Gaming Mode, see [Steam and other frontends](docs/MANUAL.md#steam-and-other-frontends)
in the manual.

### BIOS files

BIOS files are optional. The launcher reads data from them, such as the cartridge BIOS logo, but never runs
BIOS code. CD games look for them next to the disc image. The [manual](docs/MANUAL.md#bios-file-optional)
lists the file names and where the launcher looks.

### Updates

Use *Main menu → Updates*. To update by hand, replace the AppImage or unpack the new Windows ZIP over the
old one. Your settings and saves stay in place. The [manual](docs/MANUAL.md#files-and-folders) lists where
the launcher stores its files.

## Known issues

- **Long paths on Windows:** translating can fail if the launcher's folder path is longer than about
  185 characters. Use a short folder such as `C:\Games\NeoGeoLauncher`.
- **Virus scanners on Windows:** a scanner may block or delete a compiled game. Check its history, then
  choose *Translate again*.
- Some arcade sticks and other controllers need an SDL gamepad mapping.
- Some games pick attract mode scenes based on timing, so their demos can play out differently than on
  the original hardware.
- **macOS:** there is no package, but the launcher can be built from source (contributed, Intel Macs).
- **Not supported:** Windows on ARM, 32-bit systems and Android.

### Reporting a problem

Please open an issue and include:

- your system (Windows or Linux) and the launcher version from the library's title line
- the game, its status and the *Error* line from its options
- `launcher.log` from the cache folder: `user\cache\neogeo-launcher` on Windows,
  `~/.cache/neogeo-launcher` on Linux
- if a translation failed, `recomp\<id>\recomp.log` from the same folder
- on Windows, the full path of the launcher folder (you can replace your user name)

## License

The launcher's own code is released under the MIT License (`LICENSE`). Neo Geo is a trademark of SNK. This
project is not affiliated with or endorsed by SNK.

Third-party components keep their own licences:

- [neogeorecomp](https://github.com/sp00nznet/neogeorecomp) (68000 to C translator, adapted): MIT
- [Musashi](https://github.com/kstenerud/Musashi) (68000 instruction timings): MIT
- [chips](https://github.com/floooh/chips) (Z80 instruction model): zlib
- [ymfm](https://github.com/aaronsgiles/ymfm) (YM2610): BSD-3-Clause
- [libchdr](https://github.com/rtissera/libchdr) (CHD reader): BSD-3-Clause
- [dr_mp3](https://github.com/mackron/dr_libs) (MP3 audio tracks): public domain or MIT No Attribution
- [miniz](https://github.com/richgel999/miniz) (ZIP reader, shipped with libchdr): MIT
- [Dear ImGui](https://github.com/ocornut/imgui): MIT
- [librashader](https://github.com/SnowflakePowered/librashader) (loaded at run time): MPL-2.0
- [SDL](https://github.com/libsdl-org/SDL) (window, input, sound): zlib
- [Press Start 2P](https://github.com/google/fonts/tree/main/ofl/pressstart2p) (menu font): SIL OFL 1.1
- MAME (cartridge protection algorithms, load layouts, game metadata): BSD-3-Clause
- Shader presets and passes from [libretro/slang-shaders](https://github.com/libretro/slang-shaders) and
  others, each under its authors' licence, listed in `third_party/shaders/LICENSES.md`
- Windows package only: [Python](https://www.python.org) embeddable package (PSF License) and
  [TinyCC](https://repo.or.cz/tinycc.git) (LGPL-2.1). All licence texts are in the package's `licenses\`
  folder.

<br>

<p align="center">
  <a href="https://www.buymeacoffee.com/vornoff"><img src="https://img.buymeacoffee.com/button-api/?text=Buy%20me%20a%20d%C3%B6ner&amp;emoji=%F0%9F%A5%99&amp;slug=vornoff&amp;button_colour=941F29&amp;font_colour=FFF3D6&amp;font_family=Cookie&amp;outline_colour=000000&amp;coffee_colour=ffffff" alt="Buy me a döner" /></a>
</p>
