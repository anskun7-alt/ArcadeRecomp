#!/usr/bin/env bash
# The keys and buttons of every machine: what players choose, and that the usual ones stay: bash scripts/test_buttons.sh (MSYS2 UCRT64, or Linux with SDL2)
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
src=neogeo-launcher/src
flags="$(pkg-config --cflags --libs sdl2 | sed 's/-lSDL2main//; s/-lmingw32//; s/-mwindows//; s/-Dmain=SDL_main//')"
miniz=$(dirname "$(find neogeo-launcher/third_party neogeo-launcher/src -name miniz.h | head -1)")
gcc -c -O1 -DSDL_MAIN_HANDLED -I$src $src/platform.c $(pkg-config --cflags sdl2 | sed "s/-Dmain=SDL_main//") -o "$out/platform.o"
[[ ! -f $miniz/miniz.c ]] || gcc -c -O1 -w "$miniz/miniz.c" -o "$out/miniz.o"
g++ -std=c++17 -O1 -Wall -Wextra -DSDL_MAIN_HANDLED -I$src -isystem "$miniz" $(find neogeo-launcher/third_party -name libretro.h -printf '-I%h ') scripts/test_buttons.cpp $src/devices.cpp $src/ag_machines.cpp "$out"/*.o \
    $flags ${MSYSTEM:+-lwinmm -lshell32 -lole32 -luuid -lshlwapi -lws2_32} -o "$out/test"
if [[ -n ${MSYSTEM:-} ]]; then "$out/test" "$(cygpath -m "$out")"; else "$out/test" "$out"; fi
