#!/usr/bin/env bash
# Linux shell regression test with stand-ins for Windows binaries and objdump.
# This tests packaging and result handling only, not Windows or game execution.
set -euo pipefail
cd "$(dirname "$0")"
t=$(mktemp -d)
trap 'rm -rf -- "$t"' EXIT
root="$t/version 3"
src="$root/Source"
old="$root/Pilot-04A1-E68pKN"
mkdir -p "$src/scripts" "$src/neogeo-launcher/third_party/fonts" "$old/runtime" "$old/cores" "$t/tools" "$t/windows/System32"
sed 's|^bin=/ucrt64/bin$|bin="$TEST_BIN"|' pilot_04a1.sh > "$src/scripts/pilot.sh"
grep -E '^(dino|ffight) ' pilot_titles.txt > "$src/scripts/pilot_titles.txt"
# Stand-ins for the Neo Geo tools: Python and TinyCC of the PC, the translator of the earlier pilot, the launcher's scripts
neo="$src/neogeo-launcher"
mkdir -p "$neo/"{tools/limits,src/rt,tcc/include,tcc/lib,ps1core,engines/mame,engines/dolphin/{Sys,QtPlugins/platforms},engines/n64/{Core,Plugin/GFX,Plugin/RSP,Data},engines/nds,engines/psp/assets/{flash0,lang},engines/dc,engines/ps2/{QtPlugins/platforms,resources,docs},engines/scummvm,engines/msx/{share/machines,doc},third_party/neogeorecomp/include,third_party/shaders} "$t/tools/lib/python3.14/"{lib-dynload,test,__pycache__}
for f in tools/recomp_ngcd.py tools/limits/a.txt tools/recomp_z80.py src/recomp_rt.h src/z80_game.h src/rt/a.h tcc/libtcc.dll tcc/source.tar.gz tcc/COPYING tcc/include/a.h tcc/lib/a.def ps1core/{pcsx_rearmed_libretro.dll,source.tar.gz,COPYING,lightning-COPYING.LESSER,lightrec-COPYING} engines/mame/arcade-games.tsv engines/dolphin/{Dolphin.exe,Qt6Core.dll,QtPlugins/platforms/qwindows.dll,msvcp140.dll,vcruntime140.dll,vcruntime140_1.dll} engines/n64/{Core/mupen64plus.dll,Plugin/GFX/mupen64plus-video-GLideN64.dll,Plugin/RSP/mupen64plus-rsp-hle.dll,Data/mupen64plus.ini} engines/nds/melonDS.exe engines/psp/{PPSSPPWindows64.exe,assets/flash0/a.pgf,assets/lang/a.ini,assets/ppge_atlas.zim} engines/dc/{flycast.exe,arcade-sets.tsv,COPYING-GPL-2.0.txt} engines/ps2/{pcsx2-qt.exe,Qt6Core.dll,QtPlugins/platforms/qwindows.dll,resources/a.txt,docs/GPL.html,msvcp140.dll,vcruntime140.dll,vcruntime140_1.dll} engines/scummvm/{scummvm.exe,adventure-files.tsv,COPYING.txt} engines/msx/{openmsx.exe,share/machines/a.xml,doc/GPL.txt} third_party/neogeorecomp/include/a.h third_party/shaders/a.glsl; do echo "$f" > "$neo/$f"; done
mkdir -p "$neo/cores/"{licenses/mesen,source}
for f in cores/mesen_libretro.dll cores/licenses/mesen/LICENSE cores/source/mesen.tar.gz; do echo "$f" > "$neo/$f"; done
printf '    { "x", "%s" },\n' pcsx_rearmed_libretro.dll mesen_libretro.dll mesen_libretro.dll > "$neo/src/ag_machines.cpp"
for f in os.py test/a.py __pycache__/os.pyc lib-dynload/zlib.pyd lib-dynload/_ssl.pyd; do echo "$f" > "$t/tools/lib/python3.14/$f"; done
echo fixture > "$t/tools/libpython3.14.dll"; echo fixture > "$t/tools/zlib1.dll"
starts() { printf '%s\n' '#!/bin/bash' '[[ $PATH == "$SYSTEMROOT/System32:$SYSTEMROOT" ]] || exit 126' "exit \${$1:-$2}" > "$3"; chmod +x "$3"; }
starts PYTHON_EXIT 0 "$t/tools/python.exe"; starts TCC_EXIT 0 "$neo/tcc/tcc.exe"; starts M68K_EXIT 1 "$old/m68krecomp.exe"
printf '%s\n' '#!/bin/bash' 'for f; do [[ -s $f ]] || exit 1; done' > "$t/tools/strip"; chmod +x "$t/tools/strip"
printf '%s\n' '#!/bin/bash' '[[ $PATH == "$SYSTEMROOT/System32:$SYSTEMROOT" ]] || exit 126' 'echo "pacman \"${MAME_SAYS:-Pac-Man (Midway)}\""' > "$neo/engines/mame/mame.exe"; chmod +x "$neo/engines/mame/mame.exe"
export TEST_BIN="$t/tools" SYSTEMROOT="$t/windows" MSYSTEM=UCRT64 PATH="$t/tools:$PATH"
for lib in SDL2.dll SDL3.dll libiconv-2.dll libcharset-1.dll libwinpthread-1.dll; do
    echo fixture > "$TEST_BIN/$lib"
done
touch "$SYSTEMROOT/System32/KERNEL32.dll"
for game in dino ffight; do echo "compiled $game" > "$old/runtime/ag-$game-v1.dll"; done
echo stale > "$old/SDL3.dll"; echo pads > "$old/cores/psp_pads.dll"
cat > "$old/arcade-launcher.exe" <<'FAKE'
#!/bin/bash
set -eu
if [[ $1 == --ag-core ]]; then
    [[ $PATH == "$SYSTEMROOT/System32:$SYSTEMROOT" && $# == 2 && $2 == engines && -s cores/mesen_libretro.dll ]]
    [[ ${CORE:-OK} != silent ]] || exit 0
    echo "${CORE:-OK} mesen_libretro.dll Mesen 0.9"
    [[ ${CORE:-OK} == OK ]]; exit
fi
[[ $PATH == "$SYSTEMROOT/System32:$SYSTEMROOT" && $1 == --ag-cps ]]
for lib in SDL2.dll SDL3.dll libiconv-2.dll libcharset-1.dll runtime/{ag-dino-v1,ag-ffight-v1,SDL3,libiconv-2,libcharset-1,libwinpthread-1}.dll; do
    [[ -s $lib ]]
done
[[ $(<SDL3.dll) == fixture && ! -e KERNEL32.dll && ! -e libwinpthread-1.dll ]]
if [[ $2 == check ]]; then
    [[ $# == 3 ]]
    [[ ${MODE:-} == silent && $3 == ffight ]] || echo "Arcade Games: interpreter module loaded ($3 v1)" >&2
else
    [[ $2 == test && $4 == "/fixture games/$3.zip" ]]
    echo "${FRAMES:-600} frames in 1.00 s: 600 a second (cpu: interp)" >&2
    exit "${STATUS:-0}"
fi
FAKE
cat > "$TEST_BIN/objdump" <<'FAKE'
#!/bin/bash
echo 'DLL Name: KERNEL32.dll'
echo 'DLL Name: api-ms-win-crt-string-l1-1-0.dll'
case ${2##*/} in
    arcade-launcher.exe) echo 'DLL Name: SDL2.dll';;
    ag-dino-v1.dll) echo 'DLL Name: libwinpthread-1.dll';;
    ag-ffight-v1.dll) printf 'DLL Name: %s\n' libwinpthread-1.dll SDL3.dll;;
    zlib.pyd) echo 'DLL Name: zlib1.dll'; echo 'DLL Name: libpython3.14.dll';;
    SDL3.dll) printf 'DLL Name: libiconv-2.dll\r\n';;
    libiconv-2.dll) echo 'DLL Name: libcharset-1.dll';;
    libcharset-1.dll) echo 'DLL Name: libiconv-2.dll';;
esac
FAKE
printf '%s\n' '#!/bin/bash' 'echo yuri/alpha-4' > "$TEST_BIN/git"
printf '%s\n' '#!/bin/bash' 'echo "$2"' > "$TEST_BIN/cygpath"
chmod +x "$old/arcade-launcher.exe" "$TEST_BIN/"{cygpath,git,objdump}
base=(bash "$src/scripts/pilot.sh" --repack)
retry=("${base[@]}" "${old##*/}" '/fixture games/dino.zip' '/fixture games/ffight.zip')
"${retry[@]}" > "$t/out"
for game in dino ffight; do
    grep -q "PASS: $game module loaded" "$t/out"
    grep -q "PASS: $game, 600 offline interpreter frames" "$t/out"
done
[[ $(<"$old/SDL3.dll") == stale && -z $(find "$old" -name 'smoke*') ]]
if MODE=silent "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'No module startup confirmation' "$t/out"
if FRAMES=599 "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q '600 interpreter frames not confirmed' "$t/out"
if STATUS=3 "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'ZIP or interpreter test failed' "$t/out"
if "${base[@]}" '../not-a-pilot' > "$t/out" 2>&1; then exit 1; fi
if "${base[@]}" "${old##*/}" '/fixture games/ffightj.zip' > "$t/out" 2>&1; then exit 1; fi
grep -q 'The games: dino ffight' "$t/out"
"${base[@]}" "${old##*/}" 'ffight=/fixture games/ffight.zip' > "$t/out"
grep -q 'PASS: ffight, 600' "$t/out"
made=$(sed -n 's/^Test folder: //p' "$t/out")
for f in m68krecomp.exe tools/recomp_ngcd.py tools/limits/a.txt src/rt/a.h third_party/neogeorecomp/include/a.h tcc/lib/a.def cores/pcsx_rearmed_libretro.dll cores/mesen_libretro.dll cores/psp_pads.dll licenses/cores/mesen/LICENSE engines/mame/arcade-games.tsv engines/dolphin/Dolphin.exe engines/psp/assets/ppge_atlas.zim engines/dc/flycast.exe engines/ps2/resources/a.txt engines/scummvm/adventure-files.tsv engines/msx/share/machines/a.xml licenses/pcsx_rearmed-COPYING.txt python/python.exe python/zlib1.dll python/lib/python3.14/os.py; do
    [[ -s $made/$f ]] || { echo "not staged: $f"; exit 1; }
done
[[ ! -e $made/python/lib/python3.14/test && ! -e $made/python/lib/python3.14/__pycache__ && ! -e $made/python/lib/python3.14/lib-dynload/_ssl.pyd ]]
if PYTHON_EXIT=3 "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'Python does not start' "$t/out"
if M68K_EXIT=127 "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'm68krecomp does not start' "$t/out"
mv "$neo/tcc" "$t/tcc"
if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'No TinyCC yet' "$t/out"
mv "$t/tcc" "$neo/tcc"
if MAME_SAYS=nothing "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'MAME does not start' "$t/out"
rm "$neo/engines/dolphin/msvcp140.dll"
if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'Dolphin has no msvcp140.dll' "$t/out"
echo dll > "$neo/engines/dolphin/msvcp140.dll"
rm "$neo/engines/n64/Plugin/RSP/mupen64plus-rsp-hle.dll"
if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'No engines/n64/Plugin/RSP/mupen64plus-rsp-hle.dll' "$t/out"
echo dll > "$neo/engines/n64/Plugin/RSP/mupen64plus-rsp-hle.dll"
mv "$neo/engines/psp/assets/flash0" "$t/"
if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'PPSSPP has no assets/flash0' "$t/out"
mv "$t/flash0" "$neo/engines/psp/assets/"
echo > "$neo/engines/psp/installed.txt"
if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q "PPSSPP would save in the player's Documents" "$t/out"
rm "$neo/engines/psp/installed.txt"
mv "$neo/engines/psp/PPSSPPWindows64.exe" "$t/"
if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'The engines are not all there' "$t/out"
mv "$t/PPSSPPWindows64.exe" "$neo/engines/psp/"
for f in dc/COPYING-GPL-2.0.txt ps2/QtPlugins/platforms/qwindows.dll scummvm/COPYING.txt msx/share/machines; do
    mv "$neo/engines/$f" "$t/away"
    if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
    grep -q "No engines/$f" "$t/out"
    mv "$t/away" "$neo/engines/$f"
done
for f in dc/flycast.exe dc/arcade-sets.tsv ps2/pcsx2-qt.exe scummvm/adventure-files.tsv msx/openmsx.exe; do
    mv "$neo/engines/$f" "$t/away"
    if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
    grep -q 'The engines are not all there' "$t/out"
    mv "$t/away" "$neo/engines/$f"
done
echo exe > "$neo/engines/ps2/updater.exe"
if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q "PCSX2's updater is in" "$t/out"
rm "$neo/engines/ps2/updater.exe"
mv "$old/cores/psp_pads.dll" "$t/"
if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'Missing compiled files in .*psp_pads.dll' "$t/out"
mv "$t/psp_pads.dll" "$old/cores/"
mv "$neo/engines" "$t/engines"
if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'The engines are not all there' "$t/out"
mv "$t/engines" "$neo/engines"
for how in NO silent; do
    if CORE=$how "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
    grep -qE 'An engine of the older consoles does not load|The engines of the older consoles were not tried' "$t/out"
done
mv "$neo/cores/mesen_libretro.dll" "$t/"
if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'No mesen_libretro.dll yet' "$t/out"
mv "$t/mesen_libretro.dll" "$neo/cores/"
mv "$neo/cores/licenses" "$t/corelicenses"
if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'have no licences or source' "$t/out"
mv "$t/corelicenses" "$neo/cores/licenses"
mv "$neo/ps1core" "$t/ps1core"
if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'No PlayStation part yet' "$t/out"
mv "$t/ps1core" "$neo/ps1core"
mv "$old/runtime/ag-ffight-v1.dll" "$t/"
if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'Missing compiled files in .*ag-ffight-v1.dll' "$t/out"
mv "$t/ag-ffight-v1.dll" "$old/runtime/"
rm "$TEST_BIN/libiconv-2.dll"
if "${retry[@]}" > "$t/out" 2>&1; then exit 1; fi
grep -q 'SDL3.dll requires libiconv-2.dll' "$t/out"
echo "PASS: simulated packaging, dependency closure, isolated retry and failure handling"
