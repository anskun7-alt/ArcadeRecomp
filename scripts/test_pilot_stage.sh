#!/usr/bin/env bash
# Shell regression test of stage_pilot.sh with stand-ins for the Windows programs (Linux, or MSYS2 on Windows).
# Tests what goes into the package and what stops it, not Windows or a game.
set -euo pipefail
cd "$(dirname "$0")"
t=$(mktemp -d)
trap 'rm -rf -- "$t"' EXIT
root="$t/version 3"; src="$root/Source"; pilot="$root/Pilot-04A1-Ab3dE6"; notices="$t/notices"
mkdir -p "$src/scripts" "$t/tools" "$t/windows/System32" "$pilot/games" "$pilot/user/config"
sed "s|^notices=.*|notices=\"$notices\"|" stage_pilot.sh > "$src/scripts/stage_pilot.sh"
cp pilot_package_files.txt "$src/scripts/"
grep -E '^(dino|ffight) ' pilot_titles.txt > "$src/scripts/pilot_titles.txt"
printf '%s\n' '#!/bin/bash' 'echo "$2"' > "$t/tools/cygpath"
printf '%s\n' '#!/bin/bash' > "$t/tools/objdump"
command -v python3 >/dev/null || { echo "python3 is needed"; exit 1; }
chmod +x "$t/tools/"*
export PATH="$t/tools:$PATH" SYSTEMROOT="$t/windows" MSYSTEM=UCRT64 HOME="$t/home of builder"
mkdir -p "$HOME"

# Every file on the list, as a stand-in; the source ones in a small repository
trim() { local s=${!1}; s=${s#"${s%%[! ]*}"}; printf -v "$1" %s "${s%"${s##*[! ]}"}"; }
while IFS='|' read -r kind from _; do
    trim kind; trim from
    case $kind in pilot) f="$pilot/$from";; repo) f="$src/$from";; ucrt) f="$notices/$from";;
        module) mkdir -p "$pilot/$from"; for game in dino ffight; do echo "module $game" > "$pilot/$from/ag-$game-v1.dll"; done; continue;;
        tree) f="$pilot/$from/inside/file.txt";; *) continue;; esac
    mkdir -p "$(dirname "$f")"; [[ -e $f ]] || echo "stand-in $from" > "$f"
done < pilot_package_files.txt
echo code > "$src/cps2recomp/main.cpp"
g() { git -C "$src" -c user.name=test -c user.email=test@example.invalid -c core.autocrlf=false "$@"; }
g init -q -b yuri/alpha-4 && g add -A && g commit -q -m source
printf '%s\n' "commit=$(g rev-parse HEAD)" source=clean compiler=1 > "$pilot/build.txt"
cat > "$pilot/arcade-launcher.exe" <<'FAKE'
#!/bin/bash
[[ $PATH == *System32* && $PATH != *tools* ]] || exit 9
if [[ $1 == --ag-core ]]; then
    [[ $# == 2 && $2 == engines && -s cores/mesen_libretro.dll ]] || exit 9
    echo "${CORE:-OK} mesen_libretro.dll Mesen 0.9"; [[ ${CORE:-OK} == OK ]]; exit
fi
[[ -s runtime/ag-$3-v1.dll ]] || exit 9
[[ $2 == check ]] && echo "Arcade Games: interpreter module loaded ($3 v1)" || echo "${FRAMES:-600} frames in 1.00 s: 600 a second (cpu: interp)"
FAKE
for f in m68krecomp.exe python/python.exe tcc/tcc.exe; do printf '%s\n' '#!/bin/bash' '[[ $PATH != *tools* ]] || exit 126' > "$pilot/$f"; chmod +x "$pilot/$f"; done
more=(tcc/libtcc.dll src/recomp_rt.h engines/mame/arcade-games.tsv engines/dolphin/{Dolphin.exe,Qt6Core.dll,QtPlugins/platforms/qwindows.dll,Sys/a.ini,msvcp140.dll,vcruntime140.dll,vcruntime140_1.dll}
    engines/n64/{RMG.exe,portable.txt,Core/mupen64plus.dll,Plugin/GFX/mupen64plus-video-GLideN64.dll,Plugin/Input/RMG-Input.dll,platforms/qwindows.dll} engines/nds/melonDS.exe
    engines/psp/{PPSSPPWindows64.exe,assets/flash0/a.pgf,assets/lang/a.ini,assets/ppge_atlas.zim} engines/dc/{flycast.exe,arcade-sets.tsv,COPYING-GPL-2.0.txt}
    engines/ps2/{pcsx2-qt.exe,Qt6Core.dll,QtPlugins/platforms/qwindows.dll,resources/a.txt,docs/GPL.html,msvcp140.dll,vcruntime140.dll,vcruntime140_1.dll}
    engines/scummvm/{scummvm.exe,adventure-files.tsv,COPYING.txt} engines/msx/{openmsx.exe,share/machines/a.xml,doc/GPL.txt})
for f in "${more[@]}"; do mkdir -p "$(dirname "$pilot/$f")"; echo stand-in > "$pilot/$f"; done
printf '%s\n' '#!/bin/bash' '[[ $PATH != *tools* ]] || exit 126' 'echo "pacman \"${MAME_SAYS:-Pac-Man (Midway)}\""' > "$pilot/engines/mame/mame.exe"; chmod +x "$pilot/engines/mame/mame.exe"
mkdir -p "$pilot/python/inside/__pycache__"; echo "$HOME" > "$pilot/python/inside/__pycache__/file.pyc"   # written while it ran: never goes along
# What must never go along: a player's ZIP, settings and logs in the pilot folder
echo game > "$pilot/games/dino.zip"; echo mine > "$pilot/user/config/launcher.ini"; echo log > "$pilot/smoke.log"

run() { rm -rf "$root"/Package-04A1-*; bash "$src/scripts/stage_pilot.sh" Pilot-04A1-Ab3dE6 "$@" > "$t/out" 2>&1; }
stops() { local why=$1; shift; if run "$@"; then echo "not stopped: $why"; exit 1; fi; grep -Fq "$why" "$t/out" || { cat "$t/out"; echo "expected: $why"; exit 1; }; [[ -z $(find "$root" -name 'ArcadeLauncher-*.zip') ]] || { echo "a ZIP was left: $why"; exit 1; }; }

run '/some where/dino.zip' '/some where/ffight.zip' || { cat "$t/out"; exit 1; }
for game in dino ffight; do grep -q "PASS: $game, 600 offline interpreter frames from the package" "$t/out"; done
grep -Eq '^ +[0-9.]+ +[0-9.]+  engines/mame$' "$t/out" && grep -Eq 'all; the limit is [0-9]+$' "$t/out" || { cat "$t/out"; echo "no table of sizes"; exit 1; }
made=$(find "$root" -name 'ArcadeLauncher-*.zip'); first=$(sha256sum < "$made")
(cd "$(dirname "$made")" && sha256sum -c --quiet ./*.sha256)
python3 - "$made" pilot_package_files.txt "${more[@]}" <<'PY'
import sys, zipfile
have = {n[len("ArcadeLauncher/"):] for n in zipfile.ZipFile(sys.argv[1]).namelist()}
want = set()
for l in open(sys.argv[2], encoding="utf-8"):
    if l.count("|") != 2 or l.startswith("#"): continue
    kind, _, to = (p.strip() for p in l.split("|"))
    want |= {f"{to}/ag-{g}-v1.dll" for g in ("dino", "ffight")} if kind == "module" else {to + "/inside/file.txt"} if kind == "tree" else {to}
want |= {"python/python.exe", "tcc/tcc.exe", "engines/mame/mame.exe"} | set(sys.argv[3:])
want.add("source/ArcadeRecomp-source.zip")
assert have == want, (have - want, want - have)
PY
run && [[ $(find "$root" -name 'ArcadeLauncher-*.zip' -exec sha256sum {} + | cut -d' ' -f1) == "${first%% *}" ]] || { echo "not the same ZIP twice"; exit 1; }

# The match service: only when asked for, and only an address
printf '%s\n' '# ours' 'https://a-b.example.invalid' > "$t/service.txt"; export AG_ONLINE_SERVICE="$t/service.txt"
run || { cat "$t/out"; exit 1; }
python3 -c 'import sys, zipfile; assert b"https://a-b.example.invalid" in zipfile.ZipFile(sys.argv[1]).read("ArcadeLauncher/online_service.txt")' "$(find "$root" -name 'ArcadeLauncher-*.zip')"
echo 'my password' >> "$t/service.txt"; stops 'not a file with one https address'
echo 'http://a-b.example.invalid' > "$t/service.txt"; stops 'not a file with one https address'
AG_ONLINE_SERVICE="$t/none.txt"; stops 'not a file with one https address'; unset AG_ONLINE_SERVICE

echo new > "$pilot/runtime/extra-1.dll"; stops 'extra-1.dll is needed but not in pilot_package_files.txt'; rm "$pilot/runtime/extra-1.dll"
mv "$pilot/runtime/ag-ffight-v1.dll" "$t/"; stops 'Missing file:'; mv "$t/ag-ffight-v1.dll" "$pilot/runtime/"
mv "$pilot/python" "$t/"; stops 'Missing folder:'; mv "$t/python" "$pilot/"
mv "$pilot/python/python.exe" "$t/"; stops 'Missing file:'; printf '%s\n' '#!/bin/bash' 'exit 3' > "$pilot/python/python.exe"; stops 'Python does not start'; mv "$t/python.exe" "$pilot/python/"
mv "$pilot/SDL3.dll" "$t/"; stops 'Missing file:'; mv "$t/SDL3.dll" "$pilot/"
export MAME_SAYS=nothing; stops 'The packed MAME does not start'; unset MAME_SAYS
mv "$pilot/engines/nds/melonDS.exe" "$t/"; stops 'No engines/nds/melonDS.exe in the package'; mv "$t/melonDS.exe" "$pilot/engines/nds/"
mv "$pilot/engines/psp/assets/ppge_atlas.zim" "$t/"; stops 'The packed PPSSPP has no assets/ppge_atlas.zim'; mv "$t/ppge_atlas.zim" "$pilot/engines/psp/assets/"
echo here > "$pilot/engines/psp/installed.txt"; stops "The packed PPSSPP would save in the player's Documents"; rm "$pilot/engines/psp/installed.txt"
for f in dc/flycast.exe ps2/pcsx2-qt.exe ps2/docs/GPL.html scummvm/scummvm.exe msx/openmsx.exe msx/doc/GPL.txt; do
    mv "$pilot/engines/$f" "$t/away"; stops "No engines/$f in the package"; mv "$t/away" "$pilot/engines/$f"
done
for f in scummvm/adventure-files.tsv dc/arcade-sets.tsv; do mv "$pilot/engines/$f" "$t/away"; stops "Missing file: engines/$f"; mv "$t/away" "$pilot/engines/$f"; done
echo exe > "$pilot/engines/ps2/updater.exe"; stops "PCSX2's updater is in the package"; rm "$pilot/engines/ps2/updater.exe"
mv "$pilot/cores/psp_pads.dll" "$t/"; stops 'Missing file:'; mv "$t/psp_pads.dll" "$pilot/cores/"
export AG_PACKAGE_MB=0; stops 'The ZIP is too big'; export AG_PACKAGE_MB=big; stops 'is a number of MB'; unset AG_PACKAGE_MB
export CORE=NO; stops 'An engine in cores does not load from the package'; unset CORE
mv "$pilot/cores/mesen_libretro.dll" "$t/"; stops 'Missing file:'; mv "$t/mesen_libretro.dll" "$pilot/cores/"
cp "$pilot/runtime/ag-dino-v1.dll" "$t/module"; echo "built in $HOME/work" >> "$pilot/runtime/ag-dino-v1.dll"; stops 'A private path is in'; cp "$t/module" "$pilot/runtime/ag-dino-v1.dll"
echo changed >> "$src/cps2recomp/main.cpp"; stops 'The source changed since'; g checkout -q -- cps2recomp
echo "other | World | 1 | 1 | offline | no" >> "$src/scripts/pilot_titles.txt"; stops 'The source changed since'; g checkout -q -- scripts
sed -i 's/source=clean/source=changed/' "$pilot/build.txt"; stops 'built from changed source'; sed -i 's/source=changed/source=clean/' "$pilot/build.txt"
mv "$pilot/build.txt" "$t/"; stops 'has no build.txt'; mv "$t/build.txt" "$pilot/"
g checkout -q -b other; stops 'Expected yuri/alpha-4'; g checkout -q yuri/alpha-4
if bash "$src/scripts/stage_pilot.sh" '../Pilot-04A1-Ab3dE6' > "$t/out" 2>&1; then echo "a path was taken as a pilot name"; exit 1; fi
stops 'Supply absolute UCRT64 paths' '/some where/ffightj.zip'
export FRAMES=599; stops '600 interpreter frames not confirmed' '/some where/ffight.zip'
echo "PASS: explicit file list, nothing private, same ZIP twice, and every stop"
