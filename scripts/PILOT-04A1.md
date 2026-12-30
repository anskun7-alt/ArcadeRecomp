# Arcade Games • 04A.1 • Windows developer pilot

**Not a release.** A ZIP-only offline test that began with two sets, dino
(World 930201) and ffight (World, set 1), and now has every game of
cps2recomp ("Add a game and play" below). They are listed in
`scripts/pilot_titles.txt`. Normal builds leave AG_CPS_PILOT off. No game data or
translated code is needed to compile. The launcher runs a second copy of
itself with a fixed, packaged interpreter DLL for each game, not a game executable. The
modules still contain game-specific support; this is not yet a single
universal runtime for all games.

## Test on Windows

From MSYS2 UCRT64, in the Version 3 Source checkout on yuri/alpha-4:

    bash scripts/pilot_04a1.sh "/absolute/path/to/dino.zip" "/absolute/path/to/ffight.zip"

Use your own complete ZIPs, without extracting them. One is enough. Omit them to build
and test module loading without game data. Use the existing launcher build
tools plus CMake >= 3.28, SDL3 and zlib development packages. If missing:

    pacman -S --needed mingw-w64-ucrt-x86_64-sdl3 mingw-w64-ucrt-x86_64-zlib mingw-w64-ucrt-x86_64-python

TinyCC, which translates Neo Geo games on the player's PC, is built once (it
is fetched from repo.or.cz at the pinned commit):

    bash scripts/build_tcc.sh

The engines of the older consoles are built once too, in about ten minutes. Each comes
from a pinned commit; docs/ENGINES.md says what they are and how to test them:

    bash scripts/build_cores.sh

CMake fetches the existing pinned FAAC and Switchres sources at build time.
A normal build makes fresh Build-04A1-* and Pilot-04A1-* folders beside Source.
With all games it takes about an hour. After a small change, go on in the same
build folder, which builds only what changed:

    bash scripts/pilot_04a1.sh --continue Build-04A1-XXXXXX

To retry packaging without rebuilding, substitute the name of your own trusted
pilot folder in this command, keeping the ZIP path absolute in UCRT64 form:

    bash scripts/pilot_04a1.sh --repack Pilot-04A1-XXXXXX "/e/Project Nosgeo/games/dino.zip"

Only the compiled pilot files (launcher and modules) are copied to a new test folder. The previous
pilot stays intact. Use a normal build after any C++ or CMake changes.
Both SDL libraries are staged beside the launcher because SDL2 compatibility
builds load SDL3 dynamically. PE imports are followed separately for the
launcher and the isolated modules. Missing dependencies stop packaging.
The check must produce a module marker in check-<game>.log before the ZIP test runs.
No installation, existing launcher, saves, or game program is used.
Do not distribute the pilot folder: it is not the licensed release bundle.

1. Check the module load and, if a ZIP was supplied, the 600-frame result
   in smoke-<game>.log. The smoke test uses separate settings from interactive play.
2. Open the printed pilot launcher, choose **+ Add games** and select just
   the same ZIPs. Alternatively put a copy in the pilot's games folder.
3. Confirm one ready entry for each game and Play, with no EXE prompt. Test controls,
   sound, normal gameplay, exit, reopen the pilot and play again. Check
   user/config/neogeo-launcher/cps/<game>/game.log for issues.
4. Test an incomplete ZIP in a separate clean pilot. Expect Missing, not
   Play. No room hosting or joining for this entry. Other games still use
   the old workflow and are not the subject of this build.
5. Keep the working launcher as-is. To stop testing simply close the pilot.

The scanner verifies required CRCs and lengths and the module's presence;
the worker checks the ZIP again and loads the module. The smoke test, not
the library count, confirms actual interpreter startup. What was found
complete is remembered (04A.1-F below), but the worker always checks again.
Use bash scripts/test_cps_pilot.sh on Linux for the synthetic ZIP tests (C++17, GCC, Python 3).

## 04A.1-B: test package and repeat play

A pilot now keeps `build.txt` (source commit, compiler and library versions)
and the source archives of the two libraries CMake downloads. From such a
pilot, make the internal test package:

    bash scripts/stage_pilot.sh Pilot-04A1-XXXXXX "/absolute/path/to/dino.zip" "/absolute/path/to/ffight.zip"

Only the files named in `scripts/pilot_package_files.txt` go in, with the
notices and the source of that commit. It stops when the source changed since
the build, a listed file is missing, a needed DLL is not listed, or a private
path is in a file. The ZIP is unpacked and run again before it gets its name.
The same input gives the same ZIP. It is for testers only: never commit it.
The source comes out as a second ZIP, `...-source.zip`: whoever offers the
package offers that one at the same place, as the GPL asks.
The engines and the 63 Capcom parts are packed small by `scripts/pack_parts.py`
(about ten minutes); the launcher opens one when a game first needs it.
`scripts/test_parts.sh` tests that with small stand-ins, in a minute.
At the end it prints how big each part is, and stops when the ZIP is over the
limit written at its top (300 MB: docs/ENGINES.md has the table). Raise that
only on purpose: the plan wants it to go down.

Then unpack it and run the repeat-play and bad-input tests. They need only
Windows PowerShell, so they also run on the clean PC (about seven minutes for
both games, or `-Only play`, `-Only inputs`, `-Only prepare` and `-Only together`
at the same time):

    powershell -ExecutionPolicy Bypass -File test\pilot_play_test.ps1 -Package . -Zip "C:\path\to\dino.zip" -Also "C:\path\to\ffight.zip" -Out "C:\new folder"

Everything runs on a hidden desktop, with only Windows on PATH. Results are in
`results.md`. The output folder holds game data and is never committed. What
it cannot check: speakers, a real controller, and what the screen shows with
Vulkan. A person has to look at those. Results so far:
docs/TEST-04A1-B.md (Cadillacs) and docs/TEST-04A1-C.md (both games).

    bash scripts/test_pilot_stage.sh

tests the staging script with stand-ins (Linux or MSYS2, Bash, Git, Python 3).

## 04A.1-C: the list of games

`scripts/pilot_titles.txt` is the one list of games the pilot plays: set,
revision, number of parts, module interface version and what it may do (only
offline). Both CMake builds, the launcher, its worker and these scripts read
it. The parts themselves come from `cps2recomp/dat/cps2recomp.dat`, and the
build stops when list and catalog disagree. The launcher builds module and
entry names from this list only, never from a ZIP or a setting:
`runtime/ag-<id>-v<interface>.dll`, entry `ag_<id>_run_v<interface>`.

The launcher starts a game with `--ag-cps play <id> <zip>`. The worker checks
that ZIP against that game again, so one game's ZIP never starts the other.
A ZIP belongs to the game whose program files it holds, whatever its name is.

To add a game: check its exact set and add its line. To test it by itself, add
its name to the table in `pilot_play_test.ps1`.

## 04A.1-F: automatic preparation

**One queue.** The start of the launcher, **+ Add games**, **Add folder**, a
changed folder or file and **Rescan** all ask for a look with `rescan_behind`
in `gui.cpp`. One look runs at a time on its own thread; what is asked for
meanwhile becomes one more. Until a game was looked at it says "Checking...".
Play pressed then starts it as soon as the check is done.

**One entry.** Copies are put together by game and revision (`dino@World
930201`), whatever their files are called. The first complete copy is played.
Favorites and history belong to the game id, so they stay when a ZIP is moved
or renamed.

**The index.** `user/cache/neogeo-launcher/library_ready.tsv` (`ag_prepare.h`)
keeps only good results. Each counts for exactly:

- the ZIP: its size, its date and the checksums, sizes and places of its parts,
- the catalog entry: revision, parts and module interface,
- the runtime: the module, every DLL beside it and the launcher itself. The
  module is loaded once with `--ag-cps check <id>`, in a program of its own.

When one of them is another, it is checked again. A damaged index is an empty
one. Deleting it is safe. It holds paths of this PC: never commit it.

**It is never proof.** The worker checks the whole ZIP and loads the module
before every start, as before. When it refuses a game, the launcher forgets
what it knew and checks again. **Rescan** and **Retry** do the same.

Neo Geo games keep their own list (`library_ids.tsv`) and are translated when
they are first played, as before.

Tests: `scripts/test_prepare.cpp` (run by `test_cps_pilot.sh`) and
`pilot_play_test.ps1 -Only prepare`.

## Add a game and play

What testers met: "Runtime missing" on a Neo Geo game, "(bootleg)" in names,
and games in a folder that were not found or not explained.

**Neo Geo in the package.** `pilot_04a1.sh` stages what prepares Neo Geo games
(translator, its scripts and headers, Python, TinyCC) and both scripts start
each of them without the developer's PATH. A package without them stops.

**All Capcom games.** `pilot_titles.txt` has every game of cps2recomp. `pilot_catalog.py` takes the sets each
one plays from its `game.cfg` and their files from the dat. dino and ffight
stay as reviewed ("offline": never paired with a program). The others are
"either": when the player has the game's own program and the ZIP it was made
from, that is used, because it plays online.

**Which game a ZIP is.** By its content: the first program file of each release
belongs to one game only (the generator checks that). A merged ZIP can hold
several games. Only when none is in it, the name counts. The other files may
be in a ZIP beside it named after another release or the parent ("split"
sets). When they are in other folders, the launcher makes one whole ZIP of
them in its cache. `vsav_definitive`, which needs the files of Vampire Savior
and Vampire Savior 2, is offered in that way when both are there. Every file is read and checked before the game counts as ready.

**What it says.** An incomplete ZIP: the first file that is not in it, or the
parent ZIP to put beside it. Another release: the releases that are played.
**Add folder** names the archives it cannot play, and says so when all games
of the folder are in the list already.

**Loose files, .7z, .rar and a ZIP in a ZIP** work for Capcom games as they did
for Neo Geo. They are packed into `user/cache/neogeo-launcher/unpacked`.

**Keys, the same in every game.** F5 saves, F9 loads (F8 too, as the Neo Geo
games had it), F6 and F7 change the slot; each says on screen what it did.

**Progress.** A game that ran for ten seconds is kept when it is closed:
`auto.bin` beside the slots of a Capcom game, `slot0.state` of a Neo Geo game.
The library then offers **Continue** beside Play. With "Auto-load last save
state" on, Play does the same. Not in a match, a replay or a test. A CPS program
of the player's own keeps nothing for Continue.

**Safe files.** States, scores and board settings are written beside the old
file and replace it only when they are whole. A state of a Capcom game ends in
a checksum, one of a Neo Geo game is checked as it is unpacked: a damaged one is
refused and the game goes on. States of older builds still load.
`scripts/save_test.ps1` checks all this.

Results: docs/TEST-ADD-AND-PLAY.md.

**A sound program that jumps where the translator did not look.** A Neo Geo
game used to end there ("Z80 strict", exit code 3). Every encoding of the sound
processor is compiled into the launcher, so that one is run and the game goes
on; it is noted once in the log. `NGL_Z80_STRICT=1` still stops there.

## 04A.1-H: online readiness

A game that is only a ZIP can host and join, but only when its line in
`pilot_titles.txt` ends in "yes": dino, ffight, punisher, sfa and sfa3. All
others keep hosting and joining switched off, as the plan says, until
`scripts/online_ready_test.sh <package> <id> <ZIP> [players]` has passed with a
real ZIP of the game: replay, restore, rollback, and matches over a bad line.

The launcher gives the worker the words of a match only. `ag_cps_match.h`
checks each one (port, code, service address, name, number of players); with
anything else the game does not start. Both sides must have the same game
version, revision and protocol: the game's own handshake checks that.

`scripts/online_launchers_test.ps1` does it as players do: up to four launchers,
each with the ZIP in "games", one code, then play. It uses a match service on
this PC. **Not a live test:** two PCs on two networks are still to do (plan, 07).

**Short codes, and 3 or 4 players, need `online_service.txt`** beside the
launcher. It is never in Git. `AG_ONLINE_SERVICE=<that file>` puts it in the
package when packing. Without it the launcher uses direct codes, for two.

**Two at one keyboard.** Player 2 has keys now: I J K L, F G H, V B N, 2 start,
6 coin. Players 3 and 4 need controllers. Cadillacs seats three as it is;
for four, set Players on its board page (F1).
