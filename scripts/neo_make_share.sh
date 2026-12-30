#!/bin/bash
# Makes the folder that can be given to friends: share/ArcadeRecomp-Online (NAME=... for another name)
# The program, the translator and what it needs (TinyCC, Python), licences and the source. NO game files, NO BIOS,
# NO translated game code (game.so): each player brings their own games and their PC translates them itself.
# Layout as the launcher's own Windows package (tools/build_windows.sh). MSYS2 UCRT64 shell.
set -eu
BASE=/d/Dev/Projects/ArcadeRecomp
ROOT=$BASE/neogeo-launcher
BUILD=$ROOT/build/cmake
PKG=${SHARE:-$BASE/share}/${NAME:-ArcadeLauncher}   # (SHARE=... makes it somewhere else than in share/)
[ -e "$PKG" ] && { echo "the folder is already there: $PKG (move it away first)"; exit 1; }
mkdir -p "$PKG/tools" "$PKG/src" "$PKG/third_party/neogeorecomp" "$PKG/licenses" "$PKG/fonts" "$PKG/tcc" "$PKG/python" "$PKG/source"

# --- the program and the translator ---
cp "$BUILD/neogeo-launcher.exe" "$BUILD/m68krecomp.exe" "$BUILD/SDL2.dll" "$PKG/"
strip "$PKG/neogeo-launcher.exe" "$PKG/m68krecomp.exe"
mv "$PKG/neogeo-launcher.exe" "$PKG/arcade-launcher.exe"   # (the name people see; what it keeps stays under user/.../neogeo-launcher)
[ -f "$BASE/share_files/online_service.txt" ] && python3 "$BASE/scripts/service_line.py" "$BASE/share_files/online_service.txt" "$PKG/online_service.txt"   # our own match service's address, once there is one
cp "$ROOT/tools/recomp_ngcd.py" "$ROOT/tools/recomp_z80.py" "$PKG/tools/"   # not update_launcher.py: no self-update
cp -r "$ROOT/tools/limits" "$PKG/tools/"
cp "$ROOT/src/recomp_rt.h" "$ROOT/src/z80_game.h" "$PKG/src/" && cp -r "$ROOT/src/rt" "$PKG/src/rt"
cp -r "$ROOT/third_party/neogeorecomp/include" "$PKG/third_party/neogeorecomp/include"
cp -r "$ROOT/third_party/shaders" "$PKG/shaders"
cp "$ROOT/third_party/fonts/PressStart2P-Regular.ttf" "$ROOT/third_party/fonts/OFL.txt" "$PKG/fonts/"
cp "$ROOT/tcc/tcc.exe" "$ROOT/tcc/libtcc.dll" "$PKG/tcc/"
cp -r "$ROOT/tcc/include" "$ROOT/tcc/lib" "$PKG/tcc/"
rm -f "$PKG/tcc/lib/"*.o

# --- Python (MSYS2's own build, PSF licence): python.exe, its DLLs, the standard library without tests and tools ---
PY=/ucrt64
V=3.14
cp "$PY/bin/python.exe" "$PY/bin/libpython$V.dll" "$PKG/python/"
mkdir -p "$PKG/python/lib"
cp -r "$PY/lib/python$V" "$PKG/python/lib/python$V"
L="$PKG/python/lib/python$V"
rm -rf "$L/site-packages" "$L/test" "$L/idlelib" "$L/tkinter" "$L/turtledemo" "$L/ensurepip" "$L/pydoc_data" \
       "$L/venv" "$L/unittest" "$L/lib2to3" "$L/curses" "$L/sqlite3" "$L/dbm" "$L/wsgiref" "$L/xmlrpc" "$L"/config-*
find "$L" -name __pycache__ -type d -prune -exec rm -rf {} +
mkdir -p "$L/site-packages"
( cd "$L/lib-dynload" && rm -f _test* _ctypes_test* _tkinter* _curses* _sqlite3* _ssl* _hashlib* xxlimited* xxsubtype* _xxtestfuzz* \
      _remote_debugging* winsound* _wmi* _uuid* )
# the DLLs python.exe, libpython and the kept modules load (not Windows' own)
need() { objdump -p "$1" | sed -n 's/.*DLL Name: //p' | while read -r d; do
    [ -f "$PY/bin/$d" ] && [ ! -f "$PKG/python/$d" ] && { cp "$PY/bin/$d" "$PKG/python/"; need "$PY/bin/$d"; } || true; done; }
need "$PKG/python/python.exe"; need "$PKG/python/libpython$V.dll"
for f in "$L/lib-dynload"/*.pyd; do need "$f"; done

# --- licences ---
cp "$ROOT/src/net/LICENSE" "$PKG/licenses/GPL-3.0.txt"
cp "$ROOT/LICENSE" "$PKG/licenses/neogeo-launcher-LICENSE-MIT.txt"
cp "$ROOT/third_party/neogeorecomp/LICENSE" "$PKG/licenses/neogeorecomp-LICENSE.txt"
cp "$ROOT/third_party/musashi/readme.txt" "$PKG/licenses/musashi-readme.txt"
cp "$ROOT/third_party/chips/LICENSE" "$PKG/licenses/chips-LICENSE.txt"
cp "$ROOT/third_party/ymfm/LICENSE" "$PKG/licenses/ymfm-LICENSE.txt"
cp "$ROOT/third_party/libchdr/LICENSE.txt" "$PKG/licenses/libchdr-LICENSE.txt"
cp "$ROOT/third_party/imgui/LICENSE.txt" "$PKG/licenses/imgui-LICENSE.txt"
cp "$ROOT/third_party/dr_libs/LICENSE" "$PKG/licenses/dr_mp3-LICENSE.txt"
cp "$L/LICENSE.txt" "$PKG/licenses/python-LICENSE.txt" 2>/dev/null || cp /ucrt64/share/licenses/python/LICENSE "$PKG/licenses/python-LICENSE.txt"
for p in SDL2 libffi zlib bzip2 xz zstd expat mpdecimal gcc-libs libwinpthread; do
    d=/ucrt64/share/licenses/$p
    [ -d "$d" ] && for f in "$d"/*; do [ -f "$f" ] && cp "$f" "$PKG/licenses/$p-$(basename "$f").txt"; done
done
cp "$ROOT/docs/MANUAL.md" "$PKG/MANUAL of the original program.md"

# --- the source of this program (GPL-3.0 asks for it): the changed launcher, whole, and the changes as a patch ---
# (the patch is made with Windows git, see README: MSYS git sees every file as changed because of line endings)
cp "$BASE/patches/neogeo-launcher_online_play.patch" "$PKG/source/changes-to-neogeo-launcher-34b670f.patch"
( cd "$BASE" && python -c "
import os, sys, zipfile
skip = ('neogeo-launcher/build', 'neogeo-launcher/.git', 'neogeo-launcher/tcc', 'neogeo-launcher/docs/screenshots')   # (in-game pictures are not passed on)
with zipfile.ZipFile(sys.argv[1], 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for root, dirs, files in os.walk('neogeo-launcher'):
        r = root.replace(os.sep, '/')
        if any(r == s or r.startswith(s + '/') for s in skip): dirs[:] = []; continue
        dirs[:] = [d for d in dirs if d != '__pycache__']
        for f in sorted(files):
            if f == '.git': continue
            z.write(os.path.join(root, f))
" "$PKG/source/neogeo-launcher-with-online-play-source.zip" )
cp "$BASE/scripts/neo_online_test.sh" "$BASE/scripts/neo_rebuild.sh" "$BASE/scripts/launcher_online_test.ps1" "$BASE/scripts/cps_play_folder.sh" "$PKG/source/" 2>/dev/null || true
# --- CPS games: the folder the launcher looks in, with the names and how to build a game program. NO game
#     programs and NO game sets (a game program holds the game's code) ---
mkdir -p "$PKG/cps/roms"
mkdir -p "$PKG/games" && cp "$BASE/share_files/PUT YOUR GAMES HERE.txt" "$PKG/games/"   # the default place for a player's own game files (none is shipped)
cp "$BASE/scripts/make_icon.ps1" "$BASE/scripts/make_cover_names.py" "$BASE/scripts/make_cps_names.py" "$BASE/scripts/cps_folder_test.sh" "$BASE/scripts/cps_online_games_test.sh" "$BASE/scripts/launcher_online_games_test.ps1" "$BASE/scripts/cps_online_players_check.sh" "$BASE/scripts/launcher_look_test.ps1" "$BASE/scripts/package_prepare_test.ps1" "$BASE/scripts/neo_host_say_test.sh" "$BASE/scripts/neo_room_test.sh" "$BASE/scripts/cps_host_say_test.sh" "$BASE/scripts/cps_three_players_test.sh" "$BASE/scripts/cps_service_players_test.sh" "$BASE/scripts/netplay_host_say_patch.py" "$BASE/scripts/launcher_add_test.sh" "$BASE/scripts/launcher_find_test.sh" "$BASE/scripts/hidden_run.c" "$PKG/source/" 2>/dev/null || true
cp "$BASE/share_files/cps_titles.tsv" "$PKG/cps/titles.tsv"
cp "$BASE/share_files/README-CPS.txt" "$PKG/cps/"
cp "$BASE/patches/cps2recomp_arcaderecomp.patch" "$PKG/source/"
# --- the guide, the two start files and the licence overview (kept in share_files/) ---
cp "$BASE/share_files/GUIDE.txt" "$BASE/share_files/Host a match.bat" "$BASE/share_files/Join a match.bat" "$PKG/"
cp "$BASE/share_files/README-licences.txt" "$BASE/deps/tinycc/COPYING" "$PKG/licenses/" && mv "$PKG/licenses/COPYING" "$PKG/licenses/tinycc-COPYING-LGPL-2.1.txt"
du -sh "$PKG" "$PKG/python" "$PKG/source"
echo made
