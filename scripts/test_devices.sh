#!/usr/bin/env bash
# Controllers and keyboards, without any connected: bash scripts/test_devices.sh (MSYS2 UCRT64, or Linux with SDL2)
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
g++ -std=c++17 -Wall -Wextra -DSDL_MAIN_HANDLED -Ineogeo-launcher/src scripts/test_devices.cpp neogeo-launcher/src/devices.cpp \
    $(pkg-config --cflags --libs sdl2 | sed 's/-lSDL2main//; s/-lmingw32//; s/-mwindows//; s/-Dmain=SDL_main//') \
    ${MSYSTEM:+-lwinmm} -o "$out/test"
"$out/test"
