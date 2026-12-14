# Changelog

The version is kept in `VERSION`, raised for every release and shown in the library's title line and by
`neogeo-launcher --version`. Release tags are `v<version>`; the AppImage is named
`NeoGeoLauncher-<version>-x86_64.AppImage`.

## 0.19 – 2026-12-14

- Added optional automatic update checks and installation, with an update notice in the library header.
- Updates use a versioned AppImage or EXE filename when possible.
- Games now run without a CPU interpreter: both CPU programs are compiled before playing. Translations from
  earlier versions have to be rebuilt once.
- Older translations are rebuilt only when you ask, or automatically with *Auto-retranslate old games*.
- Added support for more cartridge bank layouts and improved discovery of 68000 routines.
- Added CD images as CUE sheets with ISO, BIN, MP3 or WAV files, single ISO images and CD images packed in a ZIP.
- Auto picture width now works for Neo Geo CD games (issue #45).
- Fixed garbled text with some encrypted .neo files (issue #48).
- On Windows the library returns to the foreground when a game ends (issue #40).
- Game titles can come from a DAT file in the ROM folder (issue #44).
- Fixed the SteamOS install command for the C headers (issue #39).
- A waiting interrupt starts one instruction after a game allows interrupts again. Games whose interrupts
  follow each other very closely no longer hang. Timing in some other games shifts by a few CPU cycles.

## 0.18

- Fixed a black screen when starting Samurai Shodown RPG (issue #41).
- Fixed the Windows focus handoff when starting a game with a controller (issue #40).
- Added an exclusive fullscreen option for the library and games (issue #42).
- Added an option to load the latest save state when starting a game.
- Fixed loading save states from an earlier launcher session on Windows.
- Reduced idle GPU usage in the library (issue #42).

## 0.17 – 2026-12-09

- Fixed a black screen when scaling with shaders off in a multisampled window (issue #11).
- Fixed a black screen in Garou's MVS demo loop after a watchdog reset (issue #26).
- Fixed a freeze during the first boss fight in Shock Troopers (issue #14).
- Folder selection starts beside the launcher. Windows drives are available directly from the folder browser (issue #28).
- Added in-place updates for the AppImage and portable Windows package (issue #35).
- A+B+C+D can be assigned to one key or controller button (issue #33).
- Keyboard and controller layouts can be saved per game (issue #32).
- The in-game Controls menu groups both layouts. In the library, Select cycles filters and LT/RT turn pages.
- Neo Geo CD games automatically look for optional BIOS data beside their disc images.
- Added automatic or fixed 304/320-pixel picture width before shaders, globally and per game (issue #36).
- Integer scaling can limit the picture size in fullscreen (issue #36).
- Recognize Kizuna Encounter by ROM content and offer both standard and four-player modes (issue #31).
- Translation errors show the compiler or linker diagnostic in the game log (issue #39).

## 0.16 – 2026-12-07

- Sound: commands reach the sound CPU at the right moment within the picture line, and it can hold them back
  as on the hardware. In Windjammers sound effects stopped the music or went missing (issue #8).
- Video: sprites follow the video chip's line timing (picked two lines ahead, drawn one line ahead), the
  raster interrupt arrives within the line, and the line counter no longer reads 8 lines too low. Raster
  effects and "random" choices that depend on the line counter now behave as on the hardware. Checked against
  a simulation of the video chips (MiSTer core, LSPC2 by Furrtek, `tools/lspc_sim`), down to every pixel.
- Video: the FIX layer takes the text map as the chip reads it during the line.
- Video: long writes to the video chip are timed per word as on the 68000. Some sprites in Samurai Shodown V
  and Metal Slug 5 showed wrong tiles for single lines.
- Main CPU timing: instruction times and interrupt acceptance now match the 68000 exactly (checked against
  the cycle exact fx68k). Games translated by an older version are translated again.
- Cartridge wait states: games whose boards slow down program ROM or bank accesses (The King of Fighters '94,
  '97, '99, 2000, Real Bout Fatal Fury 2 and a few others) now run at that speed.
- Sound: the sound chip's timers run without a pause, as on the hardware. Music in some games played slightly
  too slow.
- New per game setting CPU speed: overclocks the main CPU against slowdown, for example in Metal Slug 2
  (issue #10). Off by default, as it is not like the hardware.
- `.neo` files are supported (issues #1, #12). The launcher finds the matching MAME set by checksum, so
  protection, settings and translations work as with the ZIP. BIOS files may also lie loose in the ROM folder.
- The King of Fighters 2002: the text layer showed garbage (issue #20).
- Neo Drift Out returned to the title after the practice stage (issue #19).
- The mouse pointer is hidden in fullscreen (issue #25).
- Game settings: System offers only Home (AES) and Arcade (MVS); its preset is the launcher setting.
- Main CPU: an interrupt that a status register write allows is taken at once, also at the end of a time
  slice, as on the 68000.
- The zoom table `000-lo.lo` is also taken from `neogeo.zip`/`aes.zip` or a loose file. Sets without it used
  an approximation, and shrunk sprites looked slightly different.
- AppImage portable mode is described in the manual (issue #15).
- macOS: the launcher and the translator build and run there (pull request #17, contributed).

## 0.15 – 2026-12-06

- New manual `docs/MANUAL.md` (menus, controls, command line, adding games to Steam), linked from the README
  and included in both packages.
- Strikers 1945 Plus (issue #6), Prehistoric Isle 2 and further encrypted games and versions did not start or
  translate.
- BIOS data read by games now matches the hardware. Many games were affected, most visibly Baseball Stars 2
  and 2020 Super Baseball (every computer pitch a "hit by pitch", issue #7) and Prehistoric Isle 2.
- KOF 2000: the demo crashed right after the title.
- Metal Slug 5, arcade mode: logo, *INSERT COIN* and credits were missing in the demo.
- Home mode: games with their own "NEO-GEO" logo show it at power on, as on a home console.
- Optional BIOS file: games that leave their logo to the BIOS show it, in arcade mode also between demos.
- Library: a game found more than once (in several ROM folders, or a CD as CHD and CUE) is listed once (issue #4);
  the copy from the first ROM folder is used.
- Library: opening the game settings of an untranslated game no longer starts a translation outside the queue.
- `--export-neo`: fixed the character graphics of some games (Samurai Shodown V).
- Shaders: crt-royale-fake-bloom (under *CRT-ROYALE*) and crt-aperture (*More CRT*) bundled.
- The Guide/Home button of a gamepad opens the in-game menu (unless it is mapped to a game button).
- README: new sections *Accuracy* and *Your own shader presets*.

## 0.14 – 2026-12-04

- **Arcade mode (MVS)** for cartridges, globally (*Settings → Cartridge system*) or per game (*Game settings →
  System*): coins and credits, attract mode with *insert coin*, title screen with the start countdown, credits
  for continues, the game's backup data (high scores) kept per game, the MVS frame rate of 59.19 Hz. Free play
  is on by default. New *Coin* button per player (keys 5 and 6); in arcade mode *Select* inserts coins too.
  Follows the MVS BIOS (backup memory, its write protection, watchdog); without these some games showed an
  "original SNK boards only" warning. Checked with the 25 most played games; home mode and Neo Geo CD
  behave exactly as before.
- Save states remember the mode: a state of the other mode is refused with a clear message.
- README: table of the supported systems (AES, MVS, Neo Geo CD) and a section on home and arcade mode.

## 0.13 – 2026-12-04

- Windows: big games failed with "FileNotFoundError: [WinError 206]" – the command that links the game library
  listed every object file and exceeded Windows' limit of 32767 characters (13 of 206 games with a launcher
  folder under `C:\Users\<name>\Downloads`, more with deeper folders). The object list now goes through a
  response file.
- Windows: a crashing helper program no longer waits for a click on Windows' error report dialog, and a
  compiler crash (as opposed to an error in the source) is retried up to two times.

## 0.12 – 2026-12-03

- Library: a translation lock left behind by an interrupted translation (computer switched off, crash) kept the
  game at "translating" and blocked every further translation. The translator now writes its process id into
  the lock, and the library removes locks whose process is gone.
- New status FAILED (red): a translation that ended without a game library, or a library the game could not
  load, is shown with its reason in the game options (*Error*), with *Translate again*.
- A game whose translated library cannot be loaded (removed or blocked by a virus scanner, damaged) now plays in
  the interpreter instead of not starting, and leaves the reason for the library.

## 0.11 – 2026-12-03

- Library: a ROM folder added while game ids were still being checked was never checked, so its games stayed
  at "checking" (and queued translations waited forever). The check now takes newly added games afterwards.
  Affected Linux and Windows alike; most visible with a second folder added right after the first.

## 0.10 – 2026-12-03

- Windows: games stayed at "checking" and "queued" because the library got no game ids. Child processes now
  inherit only their own output handle (several id queries run at the same time), and the program connects
  its output explicitly to a redirection set up by its caller.
- The library writes problems with id queries and translations to `launcher.log` in the cache folder
  (Windows: `user\cache\neogeo-launcher\launcher.log`).

## 0.9 – 2026-12-02

- Windows version: portable ZIP folder (`NeoGeoLauncher-<version>-windows-x64.zip`) with Python's embeddable
  package and TinyCC for the background translation; settings, saves, caches and temporary files stay in
  `user\` next to the .exe. Cross-built on Linux (`tools/build_windows.sh`), also by the release workflow.
- Translated games on Windows are DLLs that get the launcher's addresses at load time (`src/rt/ngl_host.h`);
  a game translates in seconds with TinyCC and stays bit-exact with the interpreter.
- New operating system layer (`src/platform.c`) for processes, libraries and paths on Linux and Windows.

## 0.8 – 2026-12-02

- Shaders: imgborder-royale-kurozumi preset removed (with its border shader and texture).

## 0.7 – 2026-12-02

- Menus: text cut with "..." scrolls as a marquee after 1.5 s (selected row, page title, hint line), rests
  1.5 s at the end and starts over.
- In-game menu: DISPLAY in the main menu no longer shows the shader; SHADER SETTINGS directly below PRESET.
- Preset row: left/right shows the next name at once (yellow) and loads it 0.4 s after the last step –
  quick and without skipped entries.
- Preset browser: ".." as the first entry of every folder goes one level up; a folder opens on the preset in
  use.

## 0.6 – 2026-12-02

- Library: right on a game opens its options (Y still works); LB/RB and Page Up/Down jump to the
  previous/next first letter (instead of left/right).
- Menus: right opens a page and left goes back on rows without a value.
- In-game menu restructured: shader moved into Display (sections Shader, Picture, Menu); preset row switches
  presets with left/right; shader settings (panel & mask, all parameters) as their own page; volume directly
  in the main menu; save/load state pick the slot with left/right; new entry QUIT LAUNCHER closes the game
  and the library.

## 0.5 – 2026-12-02

- In-game menu: with text size SMALL the box keeps the width of MEDIUM and fits more text into it.

## 0.4 – 2026-12-02

- Display → FRAME RATE: ORIGINAL (VRR) – the console's 59.60 Hz with a precise timer, for FreeSync/G-Sync;
  60 HZ (VSYNC) – default, one frame per refresh of a 60 Hz screen (also 120/180/240 Hz), no tearing or
  judder, game 0.7 % faster; AUTO (EXPERIMENTAL) – guesses from the refresh rate (ORIGINAL from 100 Hz).
- Sound follows the frame rate (resampled, queue kept at about 60 ms).
- Vsync that does not wait is detected and replaced by the timer.

## 0.3 – 2026-12-02

- In-game menu: text size follows the library setting and can be changed under Display (small, medium,
  large; saved for both); the box may be a little wider (44 columns, at most 84 % of the window).
- Shaders: koko-aio presets removed again.

## 0.2 – 2026-12-01

- Shaders: crt-royale presets from libretro/slang-shaders' presets folder (crt-royale smooth, kurozumi,
  xm29plus, downsample, imgborder, and crt-royale-fast with its 4k variants) as collection CRT-ROYALE.
- Shaders: koko-aio presets by kokoko3k as collection KOKO-AIO (removed in 0.3). The preset browser hides
  folders without presets.
- Menus: scroll arrows are filled triangles.
- Version number in the library and `--version`; versioned AppImage name.

## 0.1 – 2026-12-01

First AppImage handed out for testing (up to commit 13b7061):

- Static recompilation of all 93 Neo Geo CD titles and 113 cartridge sets, HLE BIOS, background translation.
- Library: ROM folders, filters (all, favourites, recently played, CD, AES/MVS, native, not translated),
  play time, favourites, text size, per-game settings.
- In-game menu: save states (10 slots), shaders (Sonkun and guest presets), display, sound, controls,
  game settings.
- Controls: remappable keys and gamepad buttons for two players, button combinations (A+B, C+D, B+C, A+B+C),
  PlayStation button names.
- Fixes: Last Blade 2 "DISK I/O ERROR" at the third fight; CD-DA track numbers are BCD (stages without music).
