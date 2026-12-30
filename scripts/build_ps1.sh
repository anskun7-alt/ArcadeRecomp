#!/usr/bin/env bash
# The part that plays PlayStation games: PCSX ReARMed's libretro core, built from its source at the commit below with one
# addition of ours (scripts/cores/pcsx_rearmed: a wider view for the games it knows; off, everything is as before) and one
# change (a DualShock's sticks are not switched on for a game that has not done it itself),
# into neogeo-launcher/ps1core/ of this checkout: the library, its licences and its source, never in Git. It needs no BIOS.
# MSYS2 UCRT64. The source is kept beside Source in deps/pcsx_rearmed; it is fetched only when it is not there.
set -euo pipefail
cd -P "$(dirname "$0")/.."
to="$PWD/neogeo-launcher/ps1core"; deps="$(cd -P .. && pwd)/deps"; commit=e18c57469424764a191275868fa292da5899cb42
picofe=a2697389e76744cfa0c56c13a172845c45ede719
[[ ${MSYSTEM:-} == UCRT64 ]] || { echo "Use MSYS2 UCRT64."; exit 1; }
[[ ! -e $to ]] || { echo "Already there: $to"; exit 0; }
mkdir -p "$deps"
if [[ ! -d $deps/pcsx_rearmed ]]; then
    git clone -q -c core.autocrlf=false https://github.com/libretro/pcsx_rearmed.git "$deps/pcsx_rearmed"
    git clone -q -c core.autocrlf=false https://github.com/notaz/libpicofe.git "$deps/pcsx_rearmed/frontend/libpicofe"
fi
work=$(mktemp -d); trap 'rm -rf -- "$work"' EXIT
name=pcsx_rearmed-${commit:0:8}
git -C "$deps/pcsx_rearmed" archive --prefix=$name/ $commit | tar x -C "$work"
git -C "$deps/pcsx_rearmed/frontend/libpicofe" archive --prefix=$name/frontend/libpicofe/ $picofe | tar x -C "$work"
cp scripts/cores/pcsx_rearmed/ag_wide*.[ch] "$work/$name/plugins/gpulib/"
here="$PWD"
for change in changes pads; do (cd "$work/$name" && git -c core.autocrlf=false -c core.safecrlf=false apply -p1 "$here/scripts/cores/pcsx_rearmed/$change.patch"); done
tar czf "$work/source.tar.gz" -C "$work" $name      # (what it is built from: with our changes in it, as its licence asks)
cd "$work/$name"
# (the version is given: there is no Git history here to read it from)
make -f Makefile.libretro platform=win CC=gcc CXX=g++ GIT_VERSION=" ${commit:0:8}" -j6 > "$work/log" 2>&1 || { tail -20 "$work/log"; exit 1; }
strip pcsx_rearmed_libretro.dll
mkdir "$to"
cp pcsx_rearmed_libretro.dll "$work/source.tar.gz" COPYING "$to/"
cp deps/lightning/COPYING.LESSER "$to/lightning-COPYING.LESSER"
cp deps/lightrec/COPYING "$to/lightrec-COPYING"
ls -l "$to"
