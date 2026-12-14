#!/bin/sh
# Check the launcher's video output against a Verilator simulation of the video chips from the MiSTer NeoGeo
# core (LSPC2 transcribed from the die by Furrtek, NEO-B1, ZMC2, NEO-273, the core's NEO-CMC bank switching;
# GPL, not part of this repository).
#   tools/lspc_sim/lspc_sim.sh <core dir> <game.zip> <frame> [workdir]
# Builds the simulator once (needs verilator), records 2 frames with NGL_LSPCLOG (VRAM at the frame start,
# zoom table, graphics, every LSPC register write with line and pixel, the sprites drawn per line, the palette
# index of every pixel, timer interrupts), replays the writes through the chip's CPU port and compares.
# The NEO-CMC type comes from the core's releases/romsets.xml. Sets the core does not bank show the first
# 128 KiB of the S data there; the launcher shows the last 128 KiB as the board does, which a set converted
# for the core holds first: FIXLAST makes the simulation use that part.
set -e
CORE=$1; GAME=$2; F=$3; W=${4:-/tmp/lspc_sim}
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$HERE/../..
M=$CORE/rtl
mkdir -p "$W"
if [ ! -x "$W/obj/replay" ]; then
  # neo_cmc_sim.v replaces neo_cmc.v: 96 bank bits, so that the last 12-bit entry (bits 72-83) is written as the
  # Verilog standard does for a partly out-of-range part select (Verilator drops the whole write)
  mkdir -p "$W/obj"
  sed 's/reg \[0:79\] banks;/reg [0:95] banks;/' "$M/video/neo_cmc.v" > "$W/neo_cmc_sim.v"
  verilator --cc --exe --build -j 8 -O2 --no-timing --public-flat-rw -Wno-fatal -Wno-lint -Wno-style --Mdir "$W/obj" \
    --top-module tb "$HERE/tb.sv" "$HERE/spram_sim.v" "$W/neo_cmc_sim.v" $(ls $M/video/*.v | grep -v '/neo_cmc\.v$') \
    $M/io/register.v $M/io/resetp.v $M/io/clocks.v $M/io/watchdog.v $M/cells/*.v "$HERE/replay.cpp" -o replay >/dev/null
fi
G=$(basename "$GAME" .zip); P=$W/${G}_$F
CMC=$(grep -o "name=\"[a-z0-9,]*\b$G\b[a-z0-9,]*\"[^>]*cmc=\"[0-9]\"" "$CORE/releases/romsets.xml" | head -1 | grep -o 'cmc="[0-9]"' | tr -dc 0-9)
CMC=${CMC:-0}
FIXLAST=
case $G in kof99*|kof2001*|sengoku3*|zupapa|ganryu|s1945p|preisle2|bangbead|nitd|rotd*|pnyaa*|samsho5*|samsh5sp*|mslug5*)
  [ "$CMC" = 0 ] && FIXLAST=1;; esac
NGL_LSPCLOG=$P:$F:2 "$ROOT/build/cmake/neogeo-launcher" "$GAME" --interpreter --no-card --headless $((F + 2)) >/dev/null 2>&1
if [ -n "$FIXLAST" ]; then FIXLAST=1 FRAMES=2 CMC=$CMC "$W/obj/replay" "$P"; else FRAMES=2 CMC=$CMC "$W/obj/replay" "$P"; fi
python3 "$HERE/compare.py" "$P"
rm -f "$P.gfx"
