#!/usr/bin/env bash
# Makes the internal Windows test package from a pilot built by pilot_04a1.sh:
#   bash scripts/stage_pilot.sh Pilot-04A1-XXXXXX ["/absolute/dino.zip"] ["/absolute/ffight.zip"] ["sfa3=/absolute/sfa3u.zip"]
# Only the files named in pilot_package_files.txt go in, with the notices and the source of the commit the pilot
# was built from. The ZIP made is unpacked again and checked there. The ZIPs are only read, for the 600-frame tests.
# The package is for the testers: it never goes into Git and is not a release.
# AG_ONLINE_SERVICE=/absolute/online_service.txt: the match service's address goes in too (short codes, 3 and 4 players online).
# That file is never in Git.
set -euo pipefail
die() { echo "STOP: $*" >&2; exit 1; }
# The ZIP may not be bigger than this many MB. Raise it only on purpose, and write in docs/ENGINES.md what the new MB are for;
# lower it after every step that makes the package smaller.
most=${AG_PACKAGE_MB:-620}
[[ $most =~ ^[0-9]+$ ]] || die "AG_PACKAGE_MB is a number of MB."
[[ ${MSYSTEM:-} == UCRT64 ]] || die "Use MSYS2 UCRT64."
cd -P "$(dirname "$0")/.."
[[ ${PWD,,} == */"version 3/source" ]] || die "Run only in version 3/Source."
for tool in git objdump cygpath python3 sha256sum; do
    command -v "$tool" >/dev/null || die "Missing developer tool: $tool"
done
[[ $(git branch --show-current) == yuri/alpha-4 ]] || die "Expected yuri/alpha-4."
project=$(cd -P .. && pwd)
notices=/ucrt64/share/licenses
windows=$(cygpath -u "${SYSTEMROOT:-C:/Windows}")
[[ ${1:-} =~ ^Pilot-04A1-[[:alnum:]]{6}$ ]] || die "Name the pilot folder: Pilot-04A1-XXXXXX (folder name only)."
name=$1
pilot="$project/$name"
[[ -d $pilot && ! -L $pilot ]] || die "No such pilot folder: $pilot"
shift
# The games: "<id> <interface version>" a line
titles=$(sed -nE 's/^([a-z0-9_]+) *\|[^|]*\|[^|]*\| *([0-9]+) *\|.*/\1 \2/p' scripts/pilot_titles.txt)
[[ -n $titles ]] || die "No games in scripts/pilot_titles.txt."
zips=() # "<id> <ZIP>": named after its game, or given as id=/absolute/any name.zip
for arg in "$@"; do
    if [[ $arg =~ ^([a-z0-9_]+)=(/.*)$ ]]; then id=${BASH_REMATCH[1]}; arg=${BASH_REMATCH[2]}
    else id=${arg##*/}; id=${id,,}; id=${id%.zip}; fi
    [[ $arg == /* && ${arg,,} == *.zip && $'\n'"$titles" == *$'\n'"$id "* ]] ||
        die "Supply absolute UCRT64 paths to the games' ZIPs, as <id>.zip or <id>=<path>. The games: $(cut -d' ' -f1 <<< "$titles" | xargs)."
    zips+=("$id $(cygpath -am "$arg")")
done

# The programs must come from the source that is packed with them.
[[ -s "$pilot/build.txt" ]] || die "$name has no build.txt: make a new pilot with pilot_04a1.sh."
commit=$(sed -n 's/^commit=//p' "$pilot/build.txt")
[[ $commit =~ ^[0-9a-f]{40}$ ]] || die "build.txt names no commit."
grep -qx 'source=clean' "$pilot/build.txt" || die "$name was built from changed source: commit, then build again."
git cat-file -e "$commit^{commit}" || die "Commit $commit is not in this checkout."
git diff --quiet "$commit" -- cps2recomp neogeo-launcher scripts/pilot_catalog.py scripts/pilot_titles.txt || die "The source changed since $name was built."

out=$(mktemp -d "$project/Package-04A1-XXXXXX")
root="$out/ArcadeLauncher"
mkdir "$root"
trim() { local s=${!1}; s=${s#"${s%%[! ]*}"}; printf -v "$1" %s "${s%"${s##*[! ]}"}"; }   # (no program for it: there are many lines)
while IFS='|' read -r kind from to; do
    trim kind; trim from; trim to
    [[ -n $kind && $kind != \#* ]] || continue
    case $kind in
        pilot) from="$pilot/$from";;
        repo) from="$PWD/$from";;
        ucrt) from="$notices/$from";;
        module)   # one for each game of pilot_titles.txt
            mkdir -p "$root/$to"
            while read -r id version; do
                dll="$pilot/$from/ag-$id-v$version.dll"
                [[ -f $dll && ! -L $dll && -s $dll ]] || die "Missing file: $dll"
                cp "$dll" "$root/$to/"
            done <<< "$titles"
            continue;;
        tree)     # a whole folder, without what Python writes there while it runs
            [[ $to != /* && $to != *..* && -n $to && ! -e "$root/$to" ]] || die "Bad place in the file list: $to"
            [[ -d "$pilot/$from" && -z $(find "$pilot/$from" -type l) ]] || die "Missing folder: $pilot/$from"
            mkdir -p "$(dirname "$root/$to")"
            cp -r "$pilot/$from" "$root/$to"
            find "$root/$to" -name __pycache__ -type d -prune -exec rm -rf {} +
            continue;;
        *) die "Unknown kind in the file list: $kind";;
    esac
    [[ $to != /* && $to != *..* && -n $to ]] || die "Bad place in the file list: $to"
    [[ -f $from && ! -L $from && -s $from ]] || die "Missing file: $from"
    [[ ! -e "$root/$to" ]] || die "Named twice in the file list: $to"
    [[ $to != */* || -d "$root/${to%/*}" ]] || mkdir -p "$root/${to%/*}"
    cp "$from" "$root/$to"
done < scripts/pilot_package_files.txt

if [[ -n ${AG_ONLINE_SERVICE:-} ]]; then
    [[ -f $AG_ONLINE_SERVICE && $(grep -vcE '^[[:space:]]*(#|$)' "$AG_ONLINE_SERVICE") == 1 ]] && grep -Eq '^https://[A-Za-z0-9.-]+/?[[:space:]]*$' "$AG_ONLINE_SERVICE" ||
        die "AG_ONLINE_SERVICE is not a file with one https address."
    cp "$AG_ONLINE_SERVICE" "$root/online_service.txt"
fi

for f in python/python.exe tcc/tcc.exe tcc/libtcc.dll src/recomp_rt.h engines/mame/arcade-games.tsv engines/dc/arcade-sets.tsv engines/scummvm/adventure-files.tsv; do [[ -s "$root/$f" ]] || die "Missing file: $f"; done

# Every library in the pilot must be on the list too: pilot_04a1.sh followed the imports.
while IFS= read -r dll; do
    [[ -f "$root/$dll" ]] || die "$dll is needed but not in pilot_package_files.txt."
done < <(cd "$pilot" && find . -maxdepth 2 -iname '*.dll' | sed 's|^\./||')
git archive --format=zip --prefix=ArcadeRecomp/ -o "$root/source/ArcadeRecomp-source.zip" "$commit"

# Nothing of the builder in the programs: no home folder, no checkout path.
home=$(cygpath -am "$HOME"); here=$(cygpath -am "$project")
private=()
for path in "$home" "${home//\//\\}" "$HOME/" "$here" "${here//\//\\}" "$project"; do private+=(-e "$path"); done
if hit=$(cd "$root" && grep -rlaF "${private[@]}" .); then die "A private path is in: $hit"; fi
# Nothing of a game or a player in the source archive.
if hit=$(git ls-tree -r --name-only "$commit" | grep -iE '\.(zip|7z|rar|neo|chd|rom|bin|sav|state|exe|dll)$|(^|/)(roms?|user)/'); then
    die "Not for a package, but in the source: $hit"
fi

# The same files give the same ZIP: sorted, dated as the commit.
name="ArcadeLauncher-04A1-test-${commit:0:7}"
python3 - "$out" "$name.unchecked" "$(git show -s --format=%ct "$commit")" <<'PY'
import os, sys, time, zipfile
out, name, when = sys.argv[1], sys.argv[2], time.gmtime(int(sys.argv[3]))[:6]
files = sorted(os.path.relpath(os.path.join(d, f), out).replace(os.sep, "/")
               for d, _, names in os.walk(os.path.join(out, "ArcadeLauncher")) for f in names)
with zipfile.ZipFile(os.path.join(out, name), "w") as z:
    for f in files:
        info = zipfile.ZipInfo(f, when)
        info.compress_type = zipfile.ZIP_DEFLATED
        info.external_attr = 0o644 << 16
        with open(os.path.join(out, f), "rb") as data:
            z.writestr(info, data.read(), compresslevel=9)
print(f"{len(files)} files packed")
PY
rm -r -- "$root"

# From here on only the ZIP counts: unpacked as a tester does, run without the developer's PATH. It gets its name
# when it has passed.
try="$out/checked copy"
python3 -m zipfile -e "$out/$name.unchecked" "$try"
cd "$try/ArcadeLauncher"
programs=(engines/mame/mame.exe engines/dolphin/Dolphin.exe engines/n64/RMG.exe engines/nds/melonDS.exe engines/psp/PPSSPPWindows64.exe engines/dc/flycast.exe
          engines/ps2/pcsx2-qt.exe engines/scummvm/scummvm.exe engines/msx/openmsx.exe arcade-launcher.exe m68krecomp.exe python/python.exe tcc/tcc.exe)
for f in "${programs[@]}"; do [[ -s $f ]] || die "No $f in the package."; done
chmod +x "${programs[@]}"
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
neo_geo_tools "$windows/System32:$windows"
PATH="$windows/System32:$windows" ./engines/mame/mame.exe -listfull pacman | grep -q '"Pac-Man' || die "The packed MAME does not start."
for f in Dolphin.exe Qt6Core.dll QtPlugins/platforms/qwindows.dll Sys msvcp140.dll vcruntime140.dll vcruntime140_1.dll; do
    [[ -e engines/dolphin/$f ]] || die "The packed Dolphin has no $f."
done
for f in n64/{RMG.exe,portable.txt,Core/mupen64plus.dll,Plugin/GFX/mupen64plus-video-GLideN64.dll,Plugin/Input/RMG-Input.dll,platforms/qwindows.dll} nds/melonDS.exe \
         dc/{flycast.exe,arcade-sets.tsv,COPYING-GPL-2.0.txt} ps2/{pcsx2-qt.exe,Qt6Core.dll,QtPlugins/platforms/qwindows.dll,resources,docs/GPL.html,msvcp140.dll,vcruntime140.dll,vcruntime140_1.dll} \
         scummvm/{scummvm.exe,adventure-files.tsv,COPYING.txt} msx/{openmsx.exe,share/machines,doc/GPL.txt}; do
    [[ -e engines/$f ]] || die "No engines/$f in the package."
done
[[ ! -e engines/ps2/updater.exe ]] || die "PCSX2's updater is in the package."
for f in PPSSPPWindows64.exe assets/flash0 assets/ppge_atlas.zim assets/lang; do
    [[ -e engines/psp/$f ]] || die "The packed PPSSPP has no $f."
done
[[ ! -e engines/psp/installed.txt ]] || die "The packed PPSSPP would save in the player's Documents."
echo "PASS: the packed MAME starts; the packed Dolphin, RMG, melonDS, PPSSPP, Flycast, PCSX2, ScummVM and openMSX are whole."
said=$(PATH="$windows/System32:$windows" ./arcade-launcher.exe --ag-core engines < /dev/null 2>&1) && grep -q '^OK ' <<< "$said" || die "An engine in cores does not load from the package: $said"
echo "PASS: $(grep -c '^OK ' <<< "$said") packed engines in cores load."
run() { PATH="$windows/System32:$windows" ./arcade-launcher.exe --ag-cps "$@"; }
# (six at a time: each check starts the launcher once)
while read -r id version; do
    while (($(jobs -rp | wc -l) >= 6)); do sleep 0.05; done
    { code=0; run check "$id" < /dev/null > "$out/check-$id.log" 2>&1 || code=$?; echo "$code" > "$out/check-$id.code"; } &
done <<< "$titles"
wait
while read -r id version; do
    log="$out/check-$id.log"
    [[ $(cat "$out/check-$id.code") == 0 ]] || die "The packed module does not load. See $log"
    rm "$out/check-$id.code"
    grep -Fq "Arcade Games: interpreter module loaded ($id v$version)" "$log" || die "No module startup confirmation. See $log"
    echo "PASS: the packed $id module loads."
done <<< "$titles"
for pair in ${zips[@]+"${zips[@]}"}; do
    id=${pair%% *}; log="$out/smoke-$id.log"
    run test "$id" "${pair#* }" > "$log" 2>&1 || die "ZIP or interpreter test failed. See $log"
    grep -Eq '^600 frames in .*\(cpu: interp\)' "$log" || die "600 interpreter frames not confirmed."
    echo "PASS: $id, 600 offline interpreter frames from the package."
done
cd "$out"
rm -r -- "$try"
# How big each part is, largest first, and the limit
python3 - "$name.unchecked" "$most" <<'PY' || die "The ZIP is too big: see the table."
import os, sys, zipfile
parts = {}
for i in zipfile.ZipFile(sys.argv[1]).infolist():
    p = i.filename.split("/")[1:]
    p = "/".join(p[:2]) if p[0] in ("engines", "source") and len(p) > 1 else p[0]
    a = parts.setdefault(p, [0, 0]); a[0] += i.compress_size; a[1] += i.file_size
print("MB in the ZIP, MB unpacked:")
for p, (z, u) in sorted(parts.items(), key=lambda x: -x[1][0])[:14]: print(f"{z / 1048576:8.1f} {u / 1048576:8.1f}  {p}")
size = os.path.getsize(sys.argv[1]) / 1048576
print(f"{size:8.1f} {sum(u for _, u in parts.values()) / 1048576:8.1f}  all; the limit is {sys.argv[2]}")
sys.exit(size > int(sys.argv[2]))
PY
mv "$name.unchecked" "$name.zip"
sha256sum "$name.zip" | tee "$name.zip.sha256"
echo "Package: $out/$name.zip"
echo "For the testers only: not a release, never into Git."
