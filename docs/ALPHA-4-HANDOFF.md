# Arcade Games development plan

Version 3 · Alpha 4 · Windows x64 · Revision 1.10 · 30 December 2026

**New in revision 1.10**, with version 0.9: everything that remains is now [a list of 17 steps](STEPS-FOR-ASTRA.md). Yuri's AI, Astra, chooses first, and Ans's side does what is left out: [what comes next](#what-comes-next). It begins with a request to [recreate the visuals](FOR-YURI.md#the-visuals-a-request-to-yuris-astra). Nintendo 64 now plays in our own player and online, the wide picture is played in, every console has its page in AG Settings, and the download is 264 MB instead of 595. [Where each engine stands](#where-each-engine-stands), the [order of the steps](#the-steps-m1-to-m8) and the [sizes](#where-the-size-is) are brought up to date.

**New in revision 1.9.1**: the two branches are together. The controllers, the lobby, PSP and the one look are now in the same launcher as all the newer machines. That makes [43 machines and 32 engines](#in-the-launcher-now-43-machines-32-engines), and the list of [what is still to come](#still-to-come-easier-ones-first) is short.

**New in revision 1.9**: 16 newer machines, among them PlayStation 2, Dreamcast, Saturn and DOS. One question for Yuri is new: [the soft click in the menus](#a-question-to-yuri-the-sound-of-the-menus), keep it or take it out?

**New in revision 1.8**, a request from Ans to Yuri and Yuri's AI: [the engines that still need our menu and look](#engines-that-still-need-our-menu-and-look), nine programs, so that none is forgotten.

**The request of revision 1.7 is done**, please do not build it again: [the launcher with a controller alone](#06--refine-the-launcher-pages). It is in the launcher and waits for a try with a real controller.

**New in revision 1.6**, at the end, added by Ans and waiting for Yuri's review: [every machine in one launcher](#every-machine-in-one-launcher), [the main goal, one engine for every game](#the-main-goal-one-engine-for-every-game), the [speed plan](#speed-plan) and the [size plan](#size-plan). The chapters before them are revision 1.5 as Yuri wrote it, but for these two requests. How far the work has come since then is in [STATUS.md](STATUS.md).

## Start here: build once, play again

> The next developer should verify repeat play before adding another title. Yuri played Cadillacs and Dinosaurs from a ZIP and opened F1. The goal is to make that same experience work on a second Windows PC without installing developer tools.

### What players do

**First play.** If you already built the working pilot, keep the entire printed `Pilot-04A1-XXXXXX` folder. Open its `arcade-launcher.exe`. Choose **+ Add games** and select your complete `dino.zip` (World 930201). Leave it zipped. Select the one ready entry and click **Play**.

**Folder option.** Alternatively, put a copy in the pilot's `games/` folder before opening it, or use **Add folder** for a folder you select. A folder picker can hide ZIPs. Select the folder itself; use **+ Add games** to see individual files.

**Next play.** Exit the game, close the launcher, then reopen that same EXE and click **Play**. No terminal, rebuild, repack or separate `dino.exe`. If it asks for one, verify which launcher you opened and report it. Do not fix it by pointing at an old installation.

### What developers do

**Already have the pilot?** Start with the repeat-play checks below. For a fresh checkout, follow Developer setup once. Rebuild for source, build configuration or toolchain changes, never for another play session. Packaging-only retries can reuse trusted compiled files.

**No pilot yet?** The [Alpha 4 branch](https://github.com/YuriBoyka-web47/ArcadeRecomp/tree/yuri/alpha-4) contains source, not a playable download. The [Alpha 3 Windows release](https://github.com/YuriBoyka-web47/ArcadeRecomp/releases/tag/v0.6.1-alpha.3) uses the older CPS workflow. Do not distribute the raw pilot. The next deliverable is a reviewed portable test ZIP.

### Keep these boundaries

Work only in Version 3 on `yuri/alpha-4`. Leave Version 2, its branch, the working Launcher folder, Alpha 3 tags and `main` alone. Never commit game data, BIOS files, personal settings or test logs. No multiplayer claim for this pilot. PSP support is on hold.

### Handoff order

First reproduce the pilot and document repeat play. Then ship a clean test package to the tester, verify on a second PC and only then add more titles. Ask Yuri to review each change before widening the scope.

## What works today

> Evidence covers one offline CPS1 game and one Windows setup. The 600 frames were an automated interpreter check, not a frame-rate target, network test or compatibility claim for other games.

### Milestones already reached

**Alpha 1 and 2.** The jade and red Library, search, sorting, featured banner and grid/list views came first. Favorites, history, playtime, profile statistics, icons and experimental public hosting followed.

**Alpha 3 · 325038c.** Published Windows x64 testing ZIP at `v0.6.1-alpha.3`. The 72-step build and ZIP check passed. A separate UI run covered 628 frames at four window sizes with test data. That older UI test is not the game test below.

**Version 3 · 53537f9 and fafdf8b.** Centralized portable paths while preserving the previous storage layout. Task 04 audited runtime dependencies. Task 04A limited game discovery to launcher locations and explicit user inputs, excluding legacy workspaces. Previously, recognizing a CPS ZIP did not replace its external game program.

**04A.1-A · 18b17bf.** The opt-in pilot validates the complete World 930201 parent ZIP and runs a packaged interpreter module through the launcher. This removes the external game EXE for this set only. Ordinary builds still default to the old path.

**04A.1-A · 11b9b4f.** The packaging fix stages SDL2 and SDL3 together and resolves nested DLLs at both loading locations. The repackaged pilot loaded without an external game program and passed 600 offline frames in 0.57 seconds.

**Manual check · 25 December.** Yuri confirmed gameplay and opened F1. The window uses Arcade Games branding. The menu still uses the earlier design. Save/load behavior, controller mapping, audio, repeat launch and a clean second PC require explicit checks.

### How to report progress

Record **pass**, **fail** or **not tested** per build, game revision and mode. A successful earlier online match or a Ready badge does not count as a test of this runtime. Use [the packaging checkpoint](https://github.com/YuriBoyka-web47/ArcadeRecomp/commit/11b9b4f1dcf17ee1fa98dadb98a7aab6482b0b58) to compare regressions.

## Developer setup

> Developers only. Use MSYS2 UCRT64 Bash on Windows x64. The pilot script checks the shell, the exact branch and a checkout path ending in version 3/Source. Do not bypass these checks or start in Version 2.

### 1. Prepare a new checkout

Install Git in UCRT64, GCC with C++20, CMake 3.28 or newer, Ninja, Python 3, pkg-config, binutils (objdump), SDL2 or sdl2-compat, SDL3 and zlib development files. Check that Git works inside UCRT64, not only in PowerShell. The first build needs internet for FAAC and Switchres. Use a fresh directory and stop on any error.

```bash
mkdir -p "$HOME/ArcadeWork/version 3" && cd "$HOME/ArcadeWork/version 3"
git clone --single-branch --branch yuri/alpha-4 \
  https://github.com/YuriBoyka-web47/ArcadeRecomp.git Source
cd Source && git status -sb && git log -1 --oneline
```

For an existing checkout, skip cloning. Verify `git remote -v`, branch and clean status first. Only then use `git pull --ff-only origin yuri/alpha-4` if origin is Yuri's repository. Preserve local edits; never reset them to follow this guide.

### 2. Build and check the pilot once

Replace the example with your own absolute UCRT64 path. Omit the ZIP argument to check only module loading. The test reads the archive; it does not add it to the interactive library.

```bash
bash scripts/pilot_04a1.sh "/c/ArcadeInput/dino.zip"
```

Expect fresh sibling folders `Build-04A1-*` and `Pilot-04A1-*`. Check for both PASS lines when supplying a ZIP. Open the EXE inside the printed test folder, not the Build output. Keep its DLLs, fonts and runtime together. See [pilot notes](https://github.com/YuriBoyka-web47/ArcadeRecomp/blob/yuri/alpha-4/scripts/PILOT-04A1.md).

### 3. Repack only if packaging changed

Substitute the exact old pilot folder name, including its six-character suffix. Use only your own trusted build from this workspace. This creates a new folder; it does not carry over games or settings. Do not repack to play again.

```bash
bash scripts/pilot_04a1.sh --repack Pilot-04A1-XXXXXX "/c/ArcadeInput/dino.zip"
```

## First assignment: repeat play

> Task 04A.1-B is next. First submit a repeatable Windows test report and a clean packaging change. Do not add a second game, redesign the menu or enable online play in this first change.

### Test the existing pilot before editing

**01 / Baseline.** Note the source commit, Windows version and pilot folder. Confirm `check.log` shows module loading and `smoke.log` shows 600 interpreter frames. Launch from Explorer, not a developer shell. Do not select an external game program.

**02 / Play twice.** Import once, confirm one Ready entry, play a stage, test sound, keyboard, controller, F1, Resume and normal exit. Restart the same EXE twice. Confirm Play works without another import, compiler, shell or game EXE. Check history, favorites and settings. Test save/load separately with a disposable slot.

**03 / Bad inputs.** In an isolated test folder, try a missing ZIP, an incomplete copy, a wrong revision and a missing module. Expect no false Ready or crash. Restore the valid input and rescan. Test duplicate ZIPs and a path containing spaces. Do not change your original archive.

**04 / Clean machine.** Stage a clean internal test package from an explicit file list with required notices and source. On another Windows x64 PC without MSYS2, Git, compilers or installed Python, extract once into a writable folder. Repeat steps 02 and 03 with that tester's own ZIP. Keep this pending until actually run.

### If something fails

**Missing DLL.** Check launcher and runtime dependencies separately. Verify the SDL pair and transitive imports. Do not download individual DLLs or rely on a developer PATH. For a launch failure inspect `user/config/neogeo-launcher/cps/dino/game.log` if present.

**First pull request.** Submit the staging script, tests and a short result table to `YuriBoyka-web47/ArcadeRecomp:yuri/alpha-4`. Use a fork if necessary; keep the local pilot branch name unchanged. Include steps to reproduce failures. Push only the reviewed files to your own fork or topic branch, then open the PR. Never push the test package into Git.

```text
Commit | Windows | Game/revision | Mode | First play | Restart | Clean PC
Input/audio | Save/load | Result | Failure steps | Redacted log excerpt
```

## How ZIP-only play works

> Keep game data separate from executable code. The working pilot interprets the ZIP using a prebuilt, game-specific module. It does not compile the player's archive or turn every CPS title into a supported game.

### Where to read the current code

**Paths and discovery.** Start in `neogeo-launcher/src/`. Read `ag_paths.h`, `ag_discovery.h` and `gui.cpp` for portable roots, allowed scan locations, candidate selection and readiness. Retain explicit imports and keep stale paths from expanding the scan.

**Set verification.** `scripts/pilot_catalog.py` reads `cps2recomp/dat/cps2recomp.dat`. The pilot checks 16 required parts by length and CRC in `ag_cps_zip.h`. A matching filename alone is not proof. Inspect `ag_cps_pilot.h` for the pilot policy.

**Launch.** `main.c` handles `--ag-cps`. A child instance of the same launcher uses `ag_cps_worker.cpp` to load the fixed `runtime/ag-dino-v1.dll` and resolve `ag_dino_run_v1`. Keep validation at launch. Never load code named by the ZIP or taken from a game folder.

**Build and stage.** Inspect both CMakeLists files, `cps2recomp/port/main.cpp`, `port/frontend_sdl.cpp` under that same project, and `scripts/pilot_04a1.sh`. The script enables `AG_CPS_PILOT=ON`. SDL2 compatibility needs SDL3 beside the launcher. Resolve imports separately for the module, including libiconv and zlib where required.

### Regression checks for each change

Run from the repository root on Linux with Bash, Python 3 and a C++17 compiler. The packaging test uses stand-ins. These checks passed during handoff preparation; they do not replace real Windows gameplay.

```bash
bash scripts/test_cps_pilot.sh
bash scripts/test_pilot_packaging.sh
out=$(mktemp -d) && g++ -std=c++17 scripts/test_discovery.cpp -o "$out/test"
"$out/test"
```

**Before expanding.** Replace hard-coded title checks with a reviewed list of game IDs, set revisions, required parts, trusted packaged modules, interface versions and capabilities. Move the existing game first. Keep its identity stable and repeat the same tests before adding another.

## Next games and automatic setup

> Proposed order after 04A.1-B. Ship support in the application, not as instructions for the player to compile files. Until each row passes, describe that game as unverified on the new runtime.

### One title per change

**04A.1-C / Final Fight.** Start with `ffight.zip` as the second CPS1 title. Verify its exact parent set against the catalog. Prove the common launcher path works for two titles with no separate player-supplied EXE and no regression in Cadillacs.

**04A.1-D / Marvel vs. Capcom.** Test `mvsc.zip` as the first CPS2 target. Identify the supported revision and required data independently. Do not assume that the working CPS1 module covers CPS2.

**04A.1-E / Street Fighter Alpha 3.** Check `sfa3u.zip` against the catalog and the older `sfa3` program ID. Resolve parent and regional dependencies explicitly. Do not rename a ZIP or substitute a different revision to make it appear ready.

**Acceptance for each.** Add synthetic good, incomplete and wrong-set cases. Run a real offline frame test and manual play, exit, restart and controller checks. Record exact revisions. Keep the existing non-pilot route working while the new path is incomplete.

### Make import and replay predictable

**04A.1-F / Automatic preparation.** Share one queue across Add games, Add folder and startup discovery. Validate in the background, deduplicate by stable game and revision ID, then save an index locally. Recheck changed content, catalog or runtime versions. Never skip launch safety checks. The current pilot has no persistent preparation cache.

**04A.1-G / Player feedback.** Show Checking, Ready, Incomplete, Unsupported or Runtime missing. Explain the missing item and offer Rescan or Retry. Never prompt a player to build or locate a separate game EXE for a supported set. Keep favorites and history when paths change.

**04A.1-H / Online readiness.** Keep hosting and joining disabled for offline-only entries. Require compatible build, game revision, module and protocol. Verify deterministic replay, save/restore and rollback before running the live tests. Do not infer compatibility from offline success.

## Launcher and design backlog

> These are Alpha 4 work packages. The two-digit references in parentheses are the original Alpha 3 tracker IDs, not a new numbering scheme. Keep the existing jade and red design and real player data.

### 04B and 05 / Storage and identity (11)

**Storage.** Retain Source, Build, Launcher, Design, Backups and Releases as separate work areas. Map runtime files, disposable caches and personal data before moving paths. Back up identity, friends, saves, controls, favorites, history and custom art. Test migration and restore on copies. Never use Version 2 for migration tests.

**Branding.** Use Arcade Games on windows, executable resources, taskbar and icons. Keep Neo Geo, CPS1 and CPS2 as system labels, not separate product brands. Preserve upstream credits, licenses and technical identifiers needed for compatibility.

### 06 / Refine the launcher pages

**Library, Favorites and Recently Played (01, 02, 04).** Filters, hearts, grid/list, wide banners and Continue playing exist. History was verified earlier. Refine typography, icons, portrait and wide crops, long names and missing-art fallbacks. Retest one entry per game, newest first. The displayed playtime is cumulative, not the last session.

**Profile and Friends (03, 05).** Local avatars, banner framing/reset, ID copy, favorites, most played, activity and saved-player search/removal exist. Refine editing and privacy. Separate recently met from saved players. Only show real presence and invitations backed by service data and consent.

**Controller navigation (added by Ans in revision 1.7).** A request to Yuri and Yuri's AI: please improve how the launcher is moved through with a controller alone, wherever it can be made better. That is the library with its filters and its search, a game's page, Add games, Settings, Rooms, Profile and every window that pops up. The focus should always be easy to see and never get lost, and the same button should select and the same one go back on every page. A test for it: put keyboard and mouse away, then find a game, play it, come back, add a game, change a setting and quit. Note what could not be done with the controller alone. Which controller or keyboard belongs to which player is separate work that Ans is doing: leave that part as it is.

**Done since then (revision 1.8).** All of this is in the launcher, with the test above passed by simulated PlayStation and Xbox controllers. What is left is to try it with a real one and to say what does not feel right.

**Rooms, Settings and More (06, 07, 08, 10).** Retain host/join separation and public review. Refine layouts and controller focus. Retest autosave and search across General, Game Library, Display, Audio, Controls, Online, Gameplay and About. Check tools, shortcuts, updates, quit confirmation and credits.

#### A question to Yuri: the sound of the menus

Since revision 1.9 the launcher makes one soft, short click when a button is pressed or the selection moves. It is the same click everywhere, 32 milliseconds long and quiet. It can be switched off under AG Settings, Audio, "Menu sounds", and the launcher remembers that. Ans is not sure about it. **Yuri, please listen to it and decide: keep it, keep it but switched off at first, or take it out?** All of it is in `ag_sfx.cpp` and a few lines of `gui.cpp`, so taking it out is quick.

### 08 / After online testing (09)

Redesign the CPS F1 menu shown in the pilot, then the Neo Geo menu. Align Resume, controls, display, sound, Save, Load and Quit. Preserve system-specific options. Disable actions that can desynchronize an online match. Test keyboard, controller, scaling and return to play.

## Multiplayer and release gates

> 07 / Online tests (08, 14). Run only after runtime compatibility checks. Use separate Windows PCs on different networks, matching builds and revisions, and the same service. Record outcomes per game, not per engine.

### Live test matrix

**Private.** Host Street Fighter Alpha 3. Join with one code, no return code. Confirm the room never appears publicly. Test approval, refusal, expiry, full rooms, cancellation and reversed hosts. Check the direct-connection IP disclosure.

**Public.** Verify discovery from another PC, review before joining, and join without typing a code. Close the room and check expiry. Never invent regions, seat counts, presence or ping. Test service outages, missing games, mismatches and disconnect recovery.

**Three seats and Neo Geo.** For Cadillacs, use one code for two guests and reject a fourth player. Repeat publicly. Check distinct inputs and synchronized progress. Separately test KOF ’97 versus and Metal Slug X co-op. Record `kof97pls` separately from other variants. Log duration and desyncs; redact codes, addresses and paths.

### 09 / Prepare one Windows download (12–14)

**Stability.** Measure startup, scan time, scrolling, memory and repeated exits. Investigate name truncation warnings in `main.c` and `cart.c`. Test clean install, update interruption and rollback with saved data. Block for data loss, missing DLLs, false readiness, privacy leaks or repeatable desyncs.

**Packaging.** Build once per approved revision in a controlled build job. Stage one portable Windows x64 ZIP with `ArcadeLauncher/arcade-launcher.exe`, trusted dependencies, required tools, approved assets, instructions, notices and corresponding source. Credit anskun7-alt, vornoff, tmcleroy and contributors. Exclude ROMs, BIOS, derived game code, caches, logs, credentials and personal data. Never zip a working folder.

### 10 / Publish only after Yuri approves (15)

Review the branch, merge into `main` after approval and retest the exact release commit. Tag a new prerelease, not Alpha 3. Publish the verified ZIP, SHA-256 checksum, matching source and limitations on GitHub Releases. Test the downloaded asset on a clean PC. Players extract the app once, keep their game ZIPs intact and click Play. No branch switching or developer setup.

## What comes next

> Decided by Ans on 30 December: Yuri's AI, Astra, chooses first from [the 17 steps that remain](STEPS-FOR-ASTRA.md), and Ans's side does what Astra leaves out. One thing at a time: each step is finished, tested and shown before the next one begins. After each one everything that worked still works.

| What | Steps in the list | Here in the plan |
|---|---|---|
| The visuals of the games, even better than our look "Clean lines": [the request](FOR-YURI.md#the-visuals-a-request-to-yuris-astra) | 1 and 2 | below |
| PSP, Dreamcast and DS in our own player, as Nintendo 64 is | 3 to 5 | M3 and M2 |
| PlayStation 2, GameCube and Wii, with Dolphin's own options in AG Settings | 6 and 7 | M5 |
| MAME, adventure games, MSX: a trial of each | 8 and 9 | M4 |
| Neo Geo and Capcom behind the same plug: one player instead of three | 10 | M6, S5, S7 |
| Online for the machines that cannot do it yet | 11 | M7, S2 |
| A launcher that sleeps, storage and backup, picture filters, known faults, new machines | 12 to 16 | 04B, 05 |
| The questions about licences | 17 | [LICENCE-CHECK.md](LICENCE-CHECK.md) |

### The new look: Clean lines

**What it is.** An arcade picture is 224 to 240 lines high, and a screen of today has four to nine times as many. The look draws the picture anew at that size, from the game's own picture: slanted and curved lines become smooth, and faces, hair and thin lines stay whole. The game itself is not changed: it computes, plays and saves as before.

**The rule.** The look is there to improve a masterpiece, not to paint over it. A shape that looks worse than the original counts as a fault. Your look and the original picture stay the default; the new one will be a choice.

**Where it stands.** One picture takes 4 to 6 thousandths of a second on an Intel Core i7-10850H; it was 40 to 60. Metal Slug 5 and Final Fight keep their full pace with it. In Metal Slug X for the PlayStation 179 of 4,500 pictures came slightly late (13 of 3,300 without it). A slower PC was not tried. What still goes wrong, most of all hands and toes, is in [the request to Yuri's Astra](FOR-YURI.md#the-visuals-a-request-to-yuris-astra).

**Where the code is.** `ag_lines.h`, `ag_lines_draw.h` and `ag_lines_steps.h`, the same files in `neogeo-launcher/src/` and `cps2recomp/port/`. No menu offers it. For a test: `smooth=2` in `launcher.ini` together with the variable `AG_LOOK_TRIAL=1`.

**What happens with it.** It stays in the source as the starting point for Astra's. Yuri and Ans decide whether it is offered in the meantime.

## Every machine in one launcher

> Added in revision 1.6. The easy machines came first and are done. "Easy" and "hard" are about playing on one PC: online play needs work and tests of its own for each engine.

### In the launcher now: 43 machines, 32 engines

| Machines | Engine | How it runs |
|---|---|---|
| Neo Geo, Neo Geo CD | Neo Geo Launcher | our Neo Geo player |
| Capcom CPS-1 and CPS-2 | cps2recomp | our Capcom player |
| PlayStation | PCSX ReARMed | a library in our player |
| Game Boy, Game Boy Color, Game Boy Advance | mGBA | a library in our player, new |
| NES | Mesen | a library in our player, new |
| Super Nintendo | bsnes | a library in our player, new |
| Mega Drive | BlastEm | a library in our player, new |
| Master System, Game Gear, SG-1000 | Gearsystem | a library in our player, new |
| Neo Geo Pocket and Color | Beetle NeoPop | a library in our player, new |
| WonderSwan and Color | Beetle WonderSwan | a library in our player, new |
| PC Engine | Beetle PCE | a library in our player, new |
| Atari 2600 | Stella | a library in our player, new |
| Atari 7800 | ProSystem | a library in our player, new |
| Atari Lynx | Handy | a library in our player, new in 1.9 |
| Atari Jaguar | Virtual Jaguar | a library in our player, new in 1.9 |
| ColecoVision | Gearcoleco | a library in our player, new in 1.9. Needs the player's own BIOS |
| Vectrex | vecx | a library in our player, new in 1.9. Needs the player's own BIOS |
| Virtual Boy | Beetle VB | a library in our player, new in 1.9 |
| Pokémon mini | PokeMini | a library in our player, new in 1.9 |
| Game & Watch | GW | a library in our player, new in 1.9 |
| Sega 32X | BlastEm, as for the Mega Drive | a library in our player, new in 1.9. Needs the player's own BIOS |
| Sega CD | ClownMDEmu | a library in our player, new in 1.9 |
| Sega Saturn | Yabause | a library in our player, new in 1.9 |
| PC Engine CD | Beetle PCE, as for the PC Engine | a library in our player, new in 1.9. Needs the player's own system card |
| DOS | DOSBox Pure | a library in our player, new in 1.9 |
| Other arcade games | MAME | a separate program |
| Wii, GameCube | Dolphin | a separate program |
| Nintendo 64 | mupen64plus and GLideN64, the parts of RMG that play | libraries in our own player (since 0.8) |
| Nintendo DS | melonDS | a separate program |
| PSP | PPSSPP | a separate program, new in 1.8 |
| Dreamcast | Flycast | a separate program, new in 1.9 |
| PlayStation 2 | PCSX2 | a separate program, new in 1.9. Needs the player's own BIOS |
| Adventure games | ScummVM | a separate program, new in 1.9 |
| MSX | openMSX | a separate program, new in 1.9 |

**Prepared, not counted yet:** arcade games of the boards NAOMI, NAOMI 2, System SP and Atomiswave, among them Metal Slug 6 and Marvel vs. Capcom 2. Flycast plays them too, so nothing was added to the package but a list of 44 KB. The launcher knows their 353 sets, says which file is missing and starts them. Nobody here has such a game with its BIOS, so none was played; they count when somebody has.

No BIOS is in the package. Where one is needed the launcher names the file, and the player adds their own like a game. The older consoles were tried with free games only: [ENGINES.md](ENGINES.md) has the results, versions and licences. What was played on the others is in [STATUS.md](STATUS.md). Not played yet: a Wii game and a Game & Watch one, because we have none, and games for the 32X and the PC Engine CD, because nobody here has their system files. The free test disc for the Sega CD stays on its engine's loading screen.

**Five of them came as separate programs,** against the rule below that a new machine is a library. PSP, Dreamcast and PlayStation 2 need 3D pictures; adventure games and MSX need whole folders of files. Our player can do neither yet. They play now, and they become libraries in M3 or after it: [what comes next](#what-comes-next).

### Still to come, easier ones first

| Machine | Engine | How hard | What it needs |
|---|---|---|---|
| NAOMI, NAOMI 2, System SP, Atomiswave (arcade) | Flycast, already in | prepared in 1.9.1 | somebody who has a game with its BIOS and plays it; a coin button on the controller |
| Commodore 64 | VICE | hard | a keyboard on the screen; tapes and disks |
| Amiga | PUAE | hard | the player's own Kickstart file; several disks; the mouse |
| Sega Model 3 | Supermodel | hard | 3D pictures; wheels and light guns |
| 3DO | Opera | not possible now | its licence forbids commercial use, ours allows it |

### Rules for a new machine

**Licence first.** The engine's licence must fit GPL-3.0, with all its parts. Read the files, not a list on a website. What does not fit stays out, or runs as a separate program.

**A library, not another program.** A new machine is added as a library in our own player. Then it has our menu, keys, saving and Continue from the first day, and nothing has to be merged later.

**Nothing to download for the player.** The engine is in the package with its licence and its source. A BIOS never is: the launcher says which file is missing, and the player adds their own.

**Played before it counts.** At least one free game or a tester's own copy, from adding it to Continue. Its speed, memory and size go into the table in [ENGINES.md](ENGINES.md).

## Engines that still need our menu and look

> Added in revision 1.8, a request from Ans to Yuri and Yuri's AI: some programs in the package still show a menu and a font of their own. Every game should feel like one Arcade Games, whatever plays it. This list is here so that none is forgotten.

### What every game should have

**One window.** The AG logo and the game's name in the title line, on the taskbar and in Alt+Tab.

**One menu.** The AG Menu over the game, with AG Settings in it: the same words, order, font and colours everywhere. It opens with F1, or with Start and Select together. With a controller it opens on Resume, and L1 and R1 change the tabs.

**One set of controls.** The launcher knows which controller or keyboard belongs to which player, and shows the right button names for PlayStation, Xbox and Nintendo controllers. F5 saves, F9 loads.

**One lobby.** Everyone sees who asks to join; the host lets in, turns away or removes, and only the host starts the match.

### Where each engine stands

| Engine | Machines | Ours already | Still its own |
|---|---|---|---|
| Our three players | Neo Geo, Capcom, PlayStation, the older consoles | everything | nothing; but our menu is there twice until M6 |
| MAME | other arcade games | logo and name, lobby, controllers, font and colours of its menu, its settings in AG Settings | the menu itself, short notices at the start |
| PPSSPP | PSP | logo and name, lobby, controllers, colours of its menu, its settings in AG Settings | the menu itself, the font. **Next to come into our player** |
| Dolphin | Wii, GameCube | logo and name, controllers, its main settings in AG Settings | no menu over the game; own windows for online and for the rest of its options |
| (RMG) | Nintendo 64 | **done in 0.8:** plays in our own player, with our menu, our settings and our controllers | |
| melonDS | Nintendo DS | logo and name, our keys, the buttons of each controller, its settings in AG Settings | the menu bar; it reads the controllers itself. **Next to come into our player** |
| Flycast | Dreamcast, and four arcade boards | logo and name, our keys, its settings in AG Settings | the menu (Tab), the font; it reads the controllers itself. **Next to come into our player** |
| PCSX2 | PlayStation 2 | logo and name, our keys, its settings in AG Settings | the menu (Esc), the font; it reads the controllers itself |
| ScummVM | adventure games | logo and name, its settings in AG Settings | the menu (Ctrl+F5), the font; it reads the controllers itself |
| openMSX | MSX | logo and name, F5 and F9, its settings in AG Settings | its menu, its console (F10), the font; it reads the controllers itself |

The last four came with revision 1.9. `plat_dress` in `platform.c` gives them our logo and the game's name, as it does for every program the launcher starts. Start and Select held for 2 seconds close them, and the launcher is back.

### How to do it

**First both branches, then the menus.** Both are together since revision 1.9.1. Please start from the joined branch: `menu_page.inc`, `neoui.cpp` and `gui.cpp` changed a lot.

**The real answer is the plug.** An engine that becomes a library in our player has our menu, controls, saving and look at once, and nothing of its own menu is left. That is M2 to M5 of [the steps](#the-steps-m1-to-m8). Dreamcast is in M3; PlayStation 2, adventure games and MSX need a step of their own there. So please do not build our menu into a foreign program.

**Until then, the small things.** Several programs take a look from outside: Dolphin reads style sheets (`.qss`), PCSX2 and ScummVM have themes, PPSSPP's fonts are files in its folder `assets`. The launcher can write such a file at the first start, as `mame_look` in `ag_engines.cpp` does for MAME. What the player changed there stays.

### How to check one

One engine is one pull request. Start a free game of that machine from the launcher and look: is it our logo with the game's name? Do F1, and Start and Select together, open the AG Menu? Do volume, Save, Load, AG Settings and Quit work with the controller alone, and is the launcher back afterwards? Then write into [STATUS.md](STATUS.md) what was tried and what was not.

### Who does it

Since revision 1.10 the way is the plug, not a menu in each foreign program. These are steps 3 to 10 of [the list for Astra](STEPS-FOR-ASTRA.md). The table there says who has taken what, so that nobody does it twice.

## The main goal: one engine for every game

> Today a game opens in one of eleven ways: our Neo Geo player, our Capcom player, our player for libraries, or one of eight separate programs with menus of their own. The goal is one Arcade Games engine: every game opens in the same window with the same menu, keys, saved games and online play.

### What "one engine" means

**One player.** Window, picture, sound, controllers, F1 menu, saving, Continue, pictures for the library and online play are written once. That player exists: it is `ag_core.cpp`, and 22 of the 32 engines already run in it, Nintendo 64 as the first one with 3D pictures.

**One plug.** Each engine is connected through the same small interface, libretro's. It says: start this game, run one picture, here are the buttons, save, load.

**One part for each machine.** The code that imitates a console's chips stays a part of its own behind that plug. Mixing the code of 32 projects into one would only add faults, and their updates could no longer be taken over. The player of the game never sees the parts.

**One list.** `ag_machines.cpp` says for each machine: its name, its files, its engine, its buttons. Adding a machine is one line there and one library.

### The steps, M1 to M8

Each step is one pull request. After each one everything that worked still works, so the work can stop at any step.

| Step | What is done | What goes away |
|---|---|---|
| M1, done | Older consoles in our player | nothing: they came straight into it |
| M2 | Nintendo DS as a library; the mouse is the pen | the program melonDS |
| M3 | 3D pictures (OpenGL) in the player and a page for engine settings; then PSP, Dreamcast and Nintendo 64 as libraries. **Nintendo 64 and the page are done (0.8)** | the program RMG |
| M4 | MAME as a library, built with only the arcade machines | the program MAME |
| M5 | Dolphin as a library | the last separate program |
| M6 | Neo Geo and Capcom behind the same plug; the 63 Capcom parts share their common code | two of the three players, two copies of the menu |
| M7 | One online play for all machines: the same rooms, codes and match service | online code written twice |
| M8 | Clean up: one place for settings and saved games; old saved games are carried over | everything that is left twice |

**The order,** as agreed on 30 December. First PSP and Dreamcast (the rest of M3) with DS (M2): the player can show 3D pictures now, and these three use what Nintendo 64 brought. Then PlayStation 2 with GameCube and Wii (M5). MAME (M4), adventure games and MSX follow after a trial of each. The Capcom and Neo Geo half of M6 no longer has to come first: its parts are packed small since 0.8, so the download does not wait for it. M7 grows with them: each engine gets its online test when it is in the player. M8 is last. New machines from the list above can come in between, as libraries from the start.

### Online for every machine

A match works when both PCs compute exactly the same game. For each engine this is tested first, before any menu offers it: the same keys must give the same game twice, and a saved game must come back exactly. Engines that are fast enough go back a few pictures and compute them again when the other player's keys arrive late, as our Neo Geo and Capcom games do. For slow engines both sides wait a few pictures instead. Until an engine has passed, its games say that they are for one PC.

### What can get in the way

**Licences.** Two parts cannot be merged before a question is settled. The Nintendo 64 picture part GLideN64 says "version 2" of the GPL without "or any later version", which does not fit our version 3. MAME's own files say both. We ask their authors, take another part, or leave these as separate programs.

**Strength of the PC.** Wii, PlayStation 2 and Saturn games need a strong PC whatever the launcher does. The library will say so before such a game is started.

**A crash.** Every game runs in a second copy of the launcher. If an engine fails, the library stays open.

## Speed plan

> First measure, then change, then measure again. A change stays only when the numbers are better and the pictures are still the same.

### Where we are

Measured on 26 December, one thing at a time, on an Intel Core i7-10850H with its built-in graphics.

| What | Now |
|---|---|
| The launcher, from its start to its window | 0.15 seconds; 0.4 seconds with 1,000 games in the list |
| The launcher when nobody touches it | 1 to 3% of one processor core, about 45 MB of memory |
| The ten new engines | 5.7 times as fast as needed (Super Nintendo) to 79 times (Game Boy Color), each with its slowest game; no single picture took over 8 ms, and 16 are allowed |
| Going back for online play | 7 pictures or more on every new machine but the Super Nintendo, which reaches 0 to 2 |
| MAME, Dolphin, melonDS | not measured: they are programs of their own |

Since then: Super Smash Bros. (Nintendo 64) went from 52 to 60 pictures a second in a maximised window on this PC, because fewer points are drawn whenever the graphics chip cannot keep up.

The launcher and the small engines are fast enough today. But the free games we measured with are simple: real ones can ask more.

### The steps, S1 to S7

| Step | What is done | Aim |
|---|---|---|
| S1 | The same measurement on a second, weaker PC, and before every package: `test_cores.sh` prints it | every engine at least 2 times as fast as needed on the weakest PC we want to support. Yuri and Ans choose that PC |
| S2 | Super Nintendo: bringing back a saved game takes 10 to 15 ms, because bsnes switches the console off and on each time. It has a quicker way, which it uses inside itself: use that one for online play | 4 pictures or more, enough for online play |
| S3 | The heavier engines (bsnes, Mesen, BlastEm, later MAME) are compiled a second time with what a test run showed about them (profile-guided optimization) | faster without a change in their code. Not tried yet: kept only if it helps |
| S4 | 3D pictures stay on the graphics card from the engine to the window (with step M3) | PSP, Dreamcast and Nintendo 64 at full speed on built-in graphics. **Done for Nintendo 64** |
| S5 | Neo Geo games are prepared by a program of ours in place of Python | less waiting after adding a game, and a smaller package |
| S6 | The time from a key to the picture is measured. Where an engine has time to spare, it can hide one picture of delay (run-ahead) | the same feeling as the console |
| S7 | The common Capcom code is compiled once, not 63 times (with step M6) | a full build in minutes. It takes about half an hour now |

**Rule.** The free games of `get_free_games.sh` run before and after each step. Pictures, saved games and Continue must be the same.

## Size plan

> The download of version 0.9 is 264 MB, with 43 machines in it; version 0.7 was 595 MB. The aim is still under 150 MB for the machines of 26 December. What each engine adds is in [ENGINES.md](ENGINES.md#how-big-the-package-is-and-its-limit).

### Where the size is

The engines are packed small inside the ZIP, and each is unpacked once, when its first game is played.

| Part | In the ZIP |
|---|---|
| Adventure games (ScummVM) | 62 MB |
| Other arcade games (MAME) | 58 MB |
| PlayStation 2 (PCSX2) | 21 MB |
| Wii and GameCube (Dolphin) | 16 MB |
| Nintendo 64 | 15 MB |
| PSP (PPSSPP) | 14 MB |
| Nintendo DS (melonDS) | 13 MB |
| Dreamcast and four arcade boards (Flycast) | 7 MB |
| MSX (openMSX) | 6 MB |
| 63 Capcom parts, with what they need | 24 MB |
| The small engines of the older consoles, with PlayStation, Saturn and DOS | 13 MB |
| The launcher itself, Python for preparing Neo Geo games, and everything else | 15 MB |
| **The whole package of 0.9** | **264 MB** |

Unpacked it is 348 MB at first, and about 1 GB when every console was used once. The source is a second download of 39 MB.

### The steps, Z1 to Z6

| Step | What is done | The ZIP gets smaller by | How sure |
|---|---|---|---|
| Z1 | The common Capcom code once, and a small file for each game (with step M6) | little by now: the 63 parts are packed together since 0.8, 24 MB instead of 156. On the PC it would still save about 300 MB | a trial link of 61 of the 63 games gave 10 MB for all of them. They were not run in that form yet |
| Z2 | The source code in a second ZIP beside the package | 27 MB | **done in 0.8.** Both are offered at the same place |
| Z3 | Nintendo 64, DS and Dolphin as libraries (steps M2, M3, M5) | to be measured again: the separate programs are packed small now | Nintendo 64 **done in 0.8:** 15 MB instead of 48. PSP, Dreamcast and DS are next |
| Z4 | MAME with only the arcade machines, as a library (step M4) | not known yet | needs a trial build |
| Z5 | Neo Geo games prepared without Python (step S5) | about 6 MB | an estimate |
| Z6 | Packed as one block (`.7z`) in place of a ZIP | about 330 MB, together with Z2 and Nintendo 64 | **done in 0.8 in another way:** each engine is packed as one block inside the ZIP, so every Windows can still open the download |

What is left is mostly two programs: ScummVM and MAME are 120 of the 264 MB. ScummVM with only the kinds of games our launcher offers, and MAME with only the arcade machines (Z4), are the next things to measure.

### Keeping it small

**A table and a limit.** `stage_pilot.sh` prints how big each part is and stops when the ZIP is over its limit: 300 MB now, 620 MB before version 0.8. The limit goes down after each step. Raising it is a decision, with the reason in the pull request.

**Nothing twice.** One copy of each library in the package. Unused parts of an engine are left out of its build and of its source: that took the sources of the ten new engines from 33 to 8 MB.

**On the player's PC.** A prepared Neo Geo game takes about 140 MB there. A page in Settings will show how much each game takes and remove what can be made again. Saved games and favorites are never touched by it.
