#!/usr/bin/env bash
# Developer build only. Run with bash from the Version 3 Source checkout. Builds the games of pilot_titles.txt.
# and what prepares Neo Geo games (Python from UCRT64, TinyCC from scripts/build_tcc.sh), so that both kinds play. What
# plays PlayStation games (scripts/build_ps1.sh), the older consoles (scripts/build_cores.sh), other arcade games, Wii,
# GameCube, Nintendo 64, DS and PSP, Dreamcast, PlayStation 2, adventure games and MSX (scripts/get_engines.sh) goes in too.
# A first build of every game takes about an hour. --continue goes on in an earlier build folder: only what changed is
# built again. --repack builds nothing.
#   bash scripts/pilot_04a1.sh [--continue Build-04A1-XXXXXX | --repack Pilot-04A1-XXXXXX] ["/absolute/dino.zip"] ["/absolute/ffight.zip"] ["sfa3=/absolute/sfa3u.zip"]
set -euo pipefail
die() { echo "STOP: $*" >&2; exit 1; }
[[ ${MSYSTEM:-} == UCRT64 ]] || die "Use MSYS2 UCRT64."
cd -P "$(dirname "$0")/.."
[[ ${PWD,,} == */"version 3/source" ]] || die "Run only in version 3/Source."
for tool in git objdump cygpath strip; do
    command -v "$tool" >/dev/null || die "Missing developer tool: $tool"
done
[[ $(git branch --show-current) == yuri/alpha-4 ]] || die "Expected yuri/alpha-4."
project=$(cd -P .. && pwd)
bin=/ucrt64/bin
windows=$(cygpath -u "${SYSTEMROOT:-C:/Windows}")
system="$windows/System32"
[[ -s "$bin/SDL2.dll" && -s "$bin/SDL3.dll" ]] || die "Missing UCRT64 SDL2.dll or SDL3.dll."
neo=neogeo-launcher
[[ -s $neo/tcc/tcc.exe && -s $neo/tcc/libtcc.dll && -s $neo/tcc/source.tar.gz ]] || die "No TinyCC yet: run bash scripts/build_tcc.sh once."
ps1=$neo/ps1core
[[ -s $ps1/pcsx_rearmed_libretro.dll && -s $ps1/source.tar.gz ]] || die "No PlayStation part yet: run bash scripts/build_ps1.sh once."
cores=$neo/cores
for core in $(sed -nE 's/.*"([a-z_]+_libretro\.dll)".*/\1/p' $neo/src/ag_machines.cpp | sort -u); do
    [[ $core == pcsx_rearmed_libretro.dll || -s $cores/$core ]] || die "No $core yet: run bash scripts/build_cores.sh once."
done
[[ -d $cores/licenses && -d $cores/source ]] || die "The engines of the older consoles have no licences or source: run bash scripts/build_cores.sh."
engines=$neo/engines
[[ -s $engines/mame/mame.exe && -s $engines/mame/arcade-games.tsv && -s $engines/dolphin/Dolphin.exe && -s $engines/n64/Core/mupen64plus.dll && -s $engines/nds/melonDS.exe && -s $engines/psp/PPSSPPWindows64.exe &&
   -s $engines/dc/flycast.exe && -s $engines/dc/arcade-sets.tsv && -s $engines/ps2/pcsx2-qt.exe && -s $engines/scummvm/scummvm.exe && -s $engines/scummvm/adventure-files.tsv && -s $engines/msx/openmsx.exe ]] ||
    die "The engines are not all there: run bash scripts/get_engines.sh once (it adds those that are missing)."
python=
for lib in "${bin%/bin}"/lib/python3.*; do [[ -s $bin/lib${lib##*/}.dll && -s $bin/python.exe ]] && python=$lib; done
[[ -n $python ]] || die "Install mingw-w64-ucrt-x86_64-python in UCRT64."
# The games: "<id> <interface version>" a line
titles=$(sed -nE 's/^([a-z0-9_]+) *\|[^|]*\|[^|]*\| *([0-9]+) *\|.*/\1 \2/p' scripts/pilot_titles.txt)
[[ -n $titles ]] || die "No games in scripts/pilot_titles.txt."
prior=
again=
if [[ ${1:-} == --continue ]]; then
    [[ ${2:-} =~ ^Build-04A1-[[:alnum:]]{6}$ && -d $project/$2 && ! -L $project/$2 ]] || die "Use --continue Build-04A1-XXXXXX (folder name only)."
    again="$project/$2"
    shift 2
fi
if [[ ${1:-} == --repack ]]; then
    [[ ${2:-} =~ ^Pilot-04A1-[[:alnum:]]{6}$ ]] || die "Use --repack Pilot-04A1-XXXXXX (folder name only)."
    prior="$project/$2"
    shift 2
    # Only reuse the compiled outputs of this workspace's previous pilot.
    # Never reuse its dependencies, game folders, logs, or settings.
    launcher="$prior/arcade-launcher.exe"
    modules="$prior/runtime"
    translator="$prior/m68krecomp.exe"
    pads="$prior/cores/psp_pads.dll"
    [[ ! -L $prior && ! -L $modules && ! -L $launcher && ! -L $translator && ! -L $pads ]] || die "Cannot reuse a linked pilot path."
    [[ -f $launcher && -f $translator ]] || die "Missing compiled files in $prior"
    [[ -f $pads ]] || die "Missing compiled files in $prior: psp_pads.dll. Make a new pilot."
    while read -r id version; do
        file="$modules/ag-$id-v$version.dll"
        [[ ! -L $file ]] || die "Cannot reuse a linked pilot path: $file"
        [[ -f $file ]] || die "Missing compiled files in $prior: ${file##*/}. Make a new pilot."
    done <<< "$titles"
    # What those files were built from goes with them. Pilots made before
    # this record existed can still be repacked, but not staged for a tester.
    record="$prior/build.txt"
    deps="$prior/source-deps"
    [[ ! -L "$record" && ! -L "$deps" ]] || die "Cannot reuse a linked pilot path."
    echo "Repackaging: $prior"
fi
zips=() # "<id> <ZIP>": named after its game, or given as id=/absolute/any name.zip
for arg in "$@"; do
    if [[ $arg =~ ^([a-z0-9_]+)=(/.*)$ ]]; then id=${BASH_REMATCH[1]}; arg=${BASH_REMATCH[2]}
    else id=${arg##*/}; id=${id,,}; id=${id%.zip}; fi
    [[ $arg == /* && ${arg,,} == *.zip && $'\n'"$titles" == *$'\n'"$id "* ]] ||
        die "Supply absolute UCRT64 paths to the games' ZIPs, as <id>.zip or <id>=<path>. The games: $(cut -d' ' -f1 <<< "$titles" | xargs)."
    zips+=("$id $(cygpath -am "$arg")")
done
if [[ -z $prior ]]; then
    for tool in cmake ninja gcc g++ pkg-config; do
        command -v "$tool" >/dev/null || die "Missing developer tool: $tool"
    done
    pkg-config --exists sdl2 || die "SDL2 development files missing."
    [[ -f "$bin/zlib1.dll" ]] || die "Install mingw-w64-ucrt-x86_64-zlib in UCRT64."
    work=$again
    [[ -n $work ]] || work=$(mktemp -d "$project/Build-04A1-XXXXXX")
    echo "Build: $work"
    opts=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DAG_CPS_PILOT=ON)
    # The Capcom parts have a commit's number in them. The last commit that changed their source, not the newest one of all:
    # with that one, all 63 would be built again after every commit.
    RECOMP_COMMIT=$(git log -1 --abbrev=8 --format=%h -- cps2recomp)
    [[ -z $(git status --porcelain -- cps2recomp) ]] || RECOMP_COMMIT+=-dirty
    export RECOMP_COMMIT
    cmake -S cps2recomp -B "$work/module" "${opts[@]}" "-DGAMES=$(cut -d" " -f1 <<< "$titles" | paste -sd";")" -DRECOMP_ARCHIVE_RAR=OFF
    cmake --build "$work/module" --target $(cut -d" " -f1 <<< "$titles") --parallel 8
    cmake -S neogeo-launcher -B "$work/ui" "${opts[@]}" -DNGL_REFERENCE_CPUS=OFF
    cmake --build "$work/ui" --target neogeo-launcher m68krecomp --parallel 8
    # The exact source, for stage_pilot.sh. Changed build inputs are said so.
    record="$work/build.txt"
    state=clean
    [[ -z $(git status --porcelain -- cps2recomp neogeo-launcher scripts/pilot_catalog.py scripts/pilot_titles.txt) ]] || state=changed
    printf '%s\n' "commit=$(git rev-parse HEAD)" "source=$state" "compiler=$(gcc -dumpfullversion)" > "$record"
    # Versions of the MSYS2 packages whose DLLs are staged (for the notices)
    pacman -Q 2>/dev/null | sed -nE 's/^mingw-w64-ucrt-x86_64-(SDL2|sdl2-compat|sdl3|zlib|libiconv|libgcc|libstdc\+\+|libwinpthread|python|libffi|bzip2|xz|zstd|expat|mpdecimal) /\1=/p' >> "$record" || true
    # The two libraries CMake downloads and links in: their source archives.
    deps="$work/source-deps"
    mkdir -p "$deps"
    cp "$work"/module/_deps/faac-subbuild/faac-populate-prefix/src/faac-2.2.tar.gz "$deps/"
    cp "$work"/module/_deps/switchres-subbuild/switchres-populate-prefix/src/v2.2.2.tar.gz "$deps/switchres-2.2.2.tar.gz"
    launcher="$work/ui/neogeo-launcher.exe"
    modules="$work/module"
    translator="$work/ui/m68krecomp.exe"
    pads="$work/ui/psp_pads.dll"
fi

stage=$(mktemp -d "$project/Pilot-04A1-XXXXXX")
echo "Test folder: $stage"
mkdir "$stage/runtime" "$stage/games"
cp "$launcher" "$stage/arcade-launcher.exe"
built=()
while read -r id version; do
    cp "$modules/ag-$id-v$version.dll" "$stage/runtime/"
    built+=("$stage/runtime/ag-$id-v$version.dll")
done <<< "$titles"
strip "${built[@]}"
cp -r "$neo/third_party/fonts" "$stage/"
# Neo Geo games are translated on the player's PC: the translator, its scripts and headers, Python and TinyCC
mkdir -p "$stage/tools" "$stage/src" "$stage/third_party/neogeorecomp" "$stage/tcc" "$stage/python/lib"
cp "$translator" "$stage/m68krecomp.exe"
strip "$stage/m68krecomp.exe"
cp "$neo/tools/recomp_ngcd.py" "$neo/tools/recomp_z80.py" "$stage/tools/"
cp -r "$neo/tools/limits" "$stage/tools/"
cp "$neo/src/recomp_rt.h" "$neo/src/z80_game.h" "$stage/src/"
cp -r "$neo/src/rt" "$stage/src/rt"
cp -r "$neo/third_party/neogeorecomp/include" "$stage/third_party/neogeorecomp/include"
cp "$neo/tcc/tcc.exe" "$neo/tcc/libtcc.dll" "$stage/tcc/"
cp -r "$neo/tcc/include" "$neo/tcc/lib" "$stage/tcc/"
mkdir "$stage/licenses"; cp "$neo/tcc/COPYING" "$stage/licenses/tinycc-COPYING.txt"
# PlayStation games: the launcher loads this part itself, in the game's own window
mkdir "$stage/cores"
cp "$ps1/pcsx_rearmed_libretro.dll" "$stage/cores/"
cp "$ps1/COPYING" "$stage/licenses/pcsx_rearmed-COPYING.txt"
cp "$ps1/lightning-COPYING.LESSER" "$stage/licenses/lightning-COPYING.LESSER.txt"
cp "$ps1/lightrec-COPYING" "$stage/licenses/lightrec-COPYING.txt"
# The older consoles and DOS: twenty parts of the same kind, with the same plug
cp "$cores/"*_libretro.dll "$stage/cores/"
cp -r "$cores/licenses" "$stage/licenses/cores"
# Our own part for PSP games: it gives each PPSSPP window the controllers of its player (neogeo-launcher/src/pad_link.c)
cp "$pads" "$stage/cores/psp_pads.dll"
strip "$stage/cores/psp_pads.dll"
# Other arcade games, Wii, GameCube, Nintendo 64, DS and PSP, Dreamcast, PlayStation 2, adventure games and MSX: programs of
# their own, unchanged, which the launcher starts
cp -r "$engines" "$stage/engines"
# Python: without its tests, tools and the modules that need more libraries; no compiled files, which hold paths
v=${python##*/}
cp "$bin/python.exe" "$bin/lib$v.dll" "$stage/python/"
cp -r "$python" "$stage/python/lib/$v"
( cd "$stage/python/lib/$v"
  rm -rf site-packages test idlelib tkinter turtledemo ensurepip pydoc_data venv unittest lib2to3 curses sqlite3 dbm wsgiref xmlrpc config-*
  find . -name __pycache__ -type d -prune -exec rm -rf {} +
  cd lib-dynload
  rm -f _test* _ctypes_test* _tkinter* _curses* _sqlite3* _ssl* _hashlib* xxlimited* xxsubtype* _xxtestfuzz* _remote_debugging* winsound* _wmi* _uuid* )
if [[ -f $record && -d $deps ]]; then
    cp "$record" "$stage/build.txt"
    cp -r "$deps" "$stage/source-deps"
    cp "$neo/tcc/source.tar.gz" "$stage/source-deps/tinycc-79ba9908.tar.gz"
    cp "$ps1/source.tar.gz" "$stage/source-deps/pcsx_rearmed-e18c5746.tar.gz"
    cp -r "$cores/source" "$stage/source-deps/cores"
fi

# sdl2-compat loads SDL3 dynamically during process startup, before the
# worker can set up the module. Its dependencies need to resolve there too.
cp "$bin/SDL2.dll" "$bin/SDL3.dll" "$stage/"
# Resolve PE imports separately in the two load locations. The worker uses
# LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32.
bundle_imports() {
    local dest=$1
    shift
    local -a queue=("$@")
    local i source imports dll
    for ((i=0; i<${#queue[@]}; ++i)); do
        source=${queue[i]}
        imports=$(LC_ALL=C objdump -p "$source" | awk '/DLL Name:/{sub(/\r$/, "", $3); print $3}') ||
            die "Cannot inspect $source"
        while IFS= read -r dll; do
            [[ -n $dll ]] || continue
            [[ ${dll,,} =~ ^[a-z0-9_+.-]+\.dll$ ]] || die "Invalid import in $source: $dll"
            case ${dll,,} in api-ms-win-*|ext-ms-win-*) continue;; esac
            [[ ! -s "$dest/$dll" ]] || continue
            # Only source runtime libraries from UCRT64. Do not search PATH,
            # the old pilot, the working launcher or a player's ZIP folder.
            if [[ ! -s "$bin/$dll" ]]; then
                [[ -f "$system/$dll" ]] && continue
                die "${source##*/} requires $dll (not in UCRT64 or System32)."
            fi
            echo "${source##*/} -> $dll"
            cp "$bin/$dll" "$dest/"
            queue+=("$dest/$dll")
        done <<< "$imports"
    done
}
bundle_imports "$stage" "$stage/arcade-launcher.exe" "$stage/SDL2.dll" "$stage/SDL3.dll"
bundle_imports "$stage/runtime" "${built[@]}"
bundle_imports "$stage" "$stage/m68krecomp.exe"
bundle_imports "$stage/cores" "$stage/cores/"*_libretro.dll
bundle_imports "$stage/tcc" "$stage/tcc/tcc.exe" "$stage/tcc/libtcc.dll"
bundle_imports "$stage/python" "$stage/python/python.exe" "$stage/python/lib$v.dll" "$stage/python/lib/$v/lib-dynload/"*.pyd
# What prepares a Neo Geo game must start there too: the translator, Python and TinyCC, each without the developer's PATH.
neo_geo_tools() {
    local alone="$1"
    PATH="$alone" ./python/python.exe -I -B -c "import argparse, concurrent.futures, ctypes, struct, subprocess, zipfile, zlib" || die "Python does not start in $PWD"
    PATH="$alone" ./tcc/tcc.exe -v > /dev/null || die "TinyCC does not start in $PWD"
    local code=0
    PATH="$alone" ./m68krecomp.exe > /dev/null 2>&1 < /dev/null || code=$?
    ((code < 126)) || die "m68krecomp does not start in $PWD ($code)"
    echo "PASS: the Neo Geo tools start."
}
# MAME answers from its own folder, without the developer's PATH; the others have no such answer, so their files are looked for
engines_start() {
    local alone="$1"
    PATH="$alone" ./engines/mame/mame.exe -listfull pacman | grep -q '"Pac-Man' || die "MAME does not start in $PWD"
    local f; for f in Dolphin.exe Qt6Core.dll QtPlugins/platforms/qwindows.dll Sys msvcp140.dll vcruntime140.dll vcruntime140_1.dll; do
        [[ -e engines/dolphin/$f ]] || die "Dolphin has no $f in $PWD"
    done
    for f in n64/{Core/mupen64plus.dll,Plugin/GFX/mupen64plus-video-GLideN64.dll,Plugin/RSP/mupen64plus-rsp-hle.dll,Data/mupen64plus.ini} nds/melonDS.exe \
             dc/{flycast.exe,arcade-sets.tsv,COPYING-GPL-2.0.txt} ps2/{pcsx2-qt.exe,Qt6Core.dll,QtPlugins/platforms/qwindows.dll,resources,docs/GPL.html,msvcp140.dll,vcruntime140.dll,vcruntime140_1.dll} \
             scummvm/{scummvm.exe,adventure-files.tsv,COPYING.txt} msx/{openmsx.exe,share/machines,doc/GPL.txt}; do
        [[ -e engines/$f ]] || die "No engines/$f in $PWD"
    done
    [[ ! -e engines/ps2/updater.exe ]] || die "PCSX2's updater is in $PWD"
    for f in PPSSPPWindows64.exe assets/flash0 assets/ppge_atlas.zim assets/lang; do
        [[ -e engines/psp/$f ]] || die "PPSSPP has no $f in $PWD"
    done
    [[ ! -e engines/psp/installed.txt ]] || die "PPSSPP would save in the player's Documents: engines/psp/installed.txt"
    echo "PASS: MAME starts; Dolphin, melonDS, PPSSPP, Flycast, PCSX2, ScummVM, openMSX and the Nintendo 64 part are whole."
}
# every engine the launcher's table names loads from the package itself
cores_load() {
    local said; said=$(PATH="$1" ./arcade-launcher.exe --ag-core engines < /dev/null 2>&1) || die "An engine of the older consoles does not load in $PWD: $said"
    grep -q '^OK ' <<< "$said" || die "The engines of the older consoles were not tried in $PWD: $said"
    echo "PASS: $(grep -c '^OK ' <<< "$said") engines in cores load."
}
cd "$stage"
# Keep the developer's PATH out of both tests. Capture GUI subprocess output
# and require the explicit marker, not just a shell prompt or zero exit.
run() { PATH="$system:$windows" ./arcade-launcher.exe --ag-cps "$@"; }
neo_geo_tools "$system:$windows"
engines_start "$system:$windows"
cores_load "$system:$windows"
while read -r id version; do
    run check "$id" < /dev/null 2>&1 | tee "check-$id.log" || die "Runtime check failed. See $stage/check-$id.log"
    grep -Fq "Arcade Games: interpreter module loaded ($id v$version)" "check-$id.log" ||
        die "No module startup confirmation. See $stage/check-$id.log"
    echo "PASS: $id module loaded without an external game program."
done <<< "$titles"
for pair in ${zips[@]+"${zips[@]}"}; do
    id=${pair%% *}
    run test "$id" "${pair#* }" 2>&1 | tee "smoke-$id.log" || die "ZIP or interpreter test failed. See $stage/smoke-$id.log"
    grep -Eq '^600 frames in .*\(cpu: interp\)' "smoke-$id.log" || die "600 interpreter frames not confirmed."
    echo "PASS: $id, 600 offline interpreter frames."
done
echo "Open $stage/arcade-launcher.exe and use + Add games to select your ZIPs."
echo "This isolated pilot is not a release package. For a second PC: scripts/stage_pilot.sh ${stage##*/}"
