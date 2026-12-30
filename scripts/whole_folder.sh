#!/usr/bin/env bash
# The whole launcher in one folder, to play from: a package of stage_pilot.sh (or a pilot) with everything that prepares
# Neo Geo games beside it, taken from this checkout. It stops when a file is missing, so a copy that says "Runtime missing"
# cannot come out of it. Python and TinyCC come from a folder that has them (an earlier whole folder). For this PC, never for Git.
#   bash scripts/whole_folder.sh <package's ArcadeLauncher folder> <build folder of the launcher> <folder with python and tcc> <new folder>
set -euo pipefail
die() { echo "STOP: $*" >&2; exit 1; }
[[ $# == 4 ]] || die "Give four folders."
from=$1; build=$2; have=$3; to=$4; neo="$(cd "$(dirname "$0")/.." && pwd)/neogeo-launcher"
[[ -f $from/arcade-launcher.exe ]] || die "No launcher in $from"
[[ ! -e $to ]] || die "Already there: $to"
[[ -f $build/m68krecomp.exe ]] || cmake --build "$build" --target m68krecomp >/dev/null
mkdir -p "$to"
( cd "$from" && tar cf - --exclude=./user . ) | tar xf - -C "$to"
mkdir -p "$to/tools" "$to/src" "$to/third_party/neogeorecomp"
cp "$build/m68krecomp.exe" "$to/"; strip "$to/m68krecomp.exe"
cp "$neo/tools/recomp_ngcd.py" "$neo/tools/recomp_z80.py" "$to/tools/"
rm -rf "$to/tools/limits"; cp -r "$neo/tools/limits" "$to/tools/"
cp "$neo/src/recomp_rt.h" "$neo/src/z80_game.h" "$to/src/"; cp -r "$neo/src/rt" "$to/src/rt"
cp -r "$neo/third_party/neogeorecomp/include" "$to/third_party/neogeorecomp/include"
cp -r "$neo/third_party/shaders" "$to/shaders"
cp -r "$have/python" "$have/tcc" "$to/"
for f in arcade-launcher.exe m68krecomp.exe tools/recomp_ngcd.py tools/recomp_z80.py python/python.exe tcc/tcc.exe tcc/libtcc.dll src/recomp_rt.h \
         src/z80_game.h src/rt/ngl_host.h third_party/neogeorecomp/include/neogeorecomp/cpu.h runtime/ag-dino-v1.dll runtime/ag-ffight-v1.dll; do
    [[ -s $to/$f ]] || die "Missing: $f"
done
"$to/python/python.exe" -I -c "import zipfile, ctypes, zlib" || die "Python does not start there."
"$to/m68krecomp.exe" >/dev/null 2>&1 || [[ $? -lt 126 ]] || die "m68krecomp does not start there."
echo "whole: $to ($(du -sh "$to" | cut -f1))"
