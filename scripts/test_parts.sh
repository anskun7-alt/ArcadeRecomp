#!/usr/bin/env bash
# The packed parts of a package (pack_parts.py makes them, neogeo-launcher/src/ag_parts.cpp opens them), with a small package of
# our own: every file comes out as it went in, a damaged part is told and leaves nothing behind, two programs at once, a new
# version in place of the old one, and the Capcom parts that are kept as differences.
#   bash scripts/test_parts.sh <arcade-launcher.exe>        (Git Bash or MSYS2 UCRT64, with its python3 in PATH)
set -uo pipefail
app=$(realpath "${1:?which launcher?}"); sdl="$(dirname "$app")/SDL2.dll"
cd "$(dirname "$0")/.."
[[ -s $sdl ]] || { echo "No SDL2.dll beside the launcher."; exit 1; }
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
root="$out/a b/ArcadeLauncher"; cache="$root/user/cache/neogeo-launcher/parts"
wrong=0; ok() { if "${@:2}"; then echo "ok    $1"; else echo "WRONG $1"; wrong=$((wrong + 1)); fi; }
not() { ! "$@"; }
mkdir -p "$root/engines/mame/sub folder/deep" "$root/engines/dc" "$root/runtime"
cp "$app" "$root/arcade-launcher.exe"; cp "$sdl" "$root/"
cp "$app" "$root/engines/mame/mame.exe"; cp "$sdl" "$root/engines/mame/other.dll"; cp "$sdl" "$root/engines/dc/flycast.exe"
: > "$root/engines/mame/empty.txt"; : > "$root/engines/mame/sub folder/also empty"
head -c 3000000 /dev/urandom > "$root/engines/mame/sub folder/deep/noise.bin"
for i in {1..300}; do echo "$i" > "$root/engines/mame/sub folder/$i.txt"; done
echo "über" > "$root/engines/mame/sub folder/über.txt"
echo "set" > "$root/engines/mame/arcade-games.tsv"; echo "set" > "$root/engines/dc/arcade-sets.tsv"
echo "a licence" > "$root/engines/mame/COPYING"; echo "a licence" > "$root/engines/dc/COPYING-GPL-2.0.txt"
# four "games": the same library with other bytes here and there
python3 -I - "$sdl" "$root/runtime" <<'P'
import os, random, sys
d = bytearray(open(sys.argv[1], "rb").read()); r = random.Random(1)
for name in ("dino", "ffight", "sfa", "sfa3"):
    for _ in range(40): d[r.randrange(4096, len(d))] = r.randrange(256)
    k = r.randrange(4096, len(d)); d[k:k] = bytes(r.randrange(256) for _ in range(r.randrange(900)))
    open(os.path.join(sys.argv[2], f"ag-{name}-v1.dll"), "wb").write(d)
P
cp -r "$root/engines" "$out/engines"; cp -r "$root/runtime" "$out/runtime"
pack() { python3 -I scripts/pack_parts.py "$(cygpath -m "$root")" --quick "$@" > "$out/pack.txt" 2>&1 || { cat "$out/pack.txt"; exit 1; }; }
run() { (cd "$out" && "$root/arcade-launcher.exe" --ag-parts "$@" 2>&1 < /dev/null | tr -d '\r'); }
same() { diff -r "$out/engines/$1" "$2" > "$out/diff.txt"; [[ $(grep -v '\.tsv$' "$out/diff.txt") == "" ]]; }
one() { local l=("$cache/$1"-*); [[ ${#l[@]} == 1 && -e ${l[0]} ]] && echo "${l[0]}"; }

pack --block 1024
ok "the packed files are gone, lists and licences stay" [ "$(cd "$root/engines" && find . -type f | LC_ALL=C sort | xargs)" == "./dc.part ./dc/COPYING-GPL-2.0.txt ./dc/arcade-sets.tsv ./mame.part ./mame/COPYING ./mame/arcade-games.tsv" ]
ok "the Capcom parts too" [ "$(LC_ALL=C ls "$root/runtime" | xargs)" == "ag-dino-v1.part ag-ffight-v1.part ag-sfa-v1.part ag-sfa3-v1.part capcom.whole" ]
ok "a difference is small" [ "$(cat "$root"/runtime/*.part | wc -c)" -lt "$(($(wc -c < "$sdl") / 4))" ]
said=$(run)
ok "both open" [ "$(grep -c '^OK ' <<< "$said")" == 2 ]
ok "every file came out as it went in" same mame "$(one mame)"
ok "and of the other one" same dc "$(one dc)"
was=$(stat -c %Y.%i "$(one mame)/mame.exe"); run > /dev/null
ok "the second time nothing is done" [ "$was" == "$(stat -c %Y.%i "$(one mame)/mame.exe")" ]
for g in dino ffight sfa sfa3; do
    said=$(run "ag-$g-v1"); f=$(one "ag-$g-v1")
    ok "Capcom: $g is the same again" cmp -s "$out/runtime/ag-$g-v1.dll" "$f"
done
ok "nothing else lies there" [ "$(ls "$cache" | wc -l)" == 6 ]
# unpacked over an older package: its open files are still there and must not be taken
mkdir -p "$root/engines/dc"; echo old > "$root/engines/dc/flycast.exe"; echo old > "$root/runtime/ag-dino-v1.dll"
said=$(run dc ag-dino-v1)
ok "the packed ones count, not old files beside them" [ "$(grep '^OK ' <<< "$said" | grep -c "/parts/")" == 2 ]
rm "$root/engines/dc/flycast.exe" "$root/runtime/ag-dino-v1.dll"
# packed again with what was packed before: the same, but from there
rm -rf "$out/again"; mkdir "$out/again"; cp -r "$out/engines" "$out/runtime" "$out/again/"
python3 -I scripts/pack_parts.py "$(cygpath -m "$out/again")" --quick --block 1024 --known "$(cygpath -m "$root")" > "$out/pack.txt" 2>&1
ok "what was packed before is taken again" diff -r "$root/engines" "$out/again/engines"
ok "the Capcom parts too, from before" diff -r "$root/runtime" "$out/again/runtime"
rm -rf "$out/again"

rm -rf "$cache"
run mame > "$out/1.txt" & run mame > "$out/2.txt" & wait
ok "two at once" [ "$(cat "$out/1.txt" "$out/2.txt" | grep -c '^OK mame ')" == 2 ]
ok "and it is whole" same mame "$(one mame)"

# a new version of the launcher with another file in it
old=$(one mame); rm -rf "$root/engines"; cp -r "$out/engines" "$root/engines"; echo new > "$root/engines/mame/sub folder/7.txt"; echo new > "$out/engines/mame/sub folder/7.txt"
rm -rf "$root/runtime"; cp -r "$out/runtime" "$root/runtime"
pack
run mame > /dev/null
ok "a new version is opened" same mame "$(one mame)"
ok "and the old one is gone" [ ! -e "$old" ]

# damaged on the way
harm() { python3 -I - "$(cygpath -m "$1")" "$2" <<'P'
import sys
d = bytearray(open(sys.argv[1], "rb").read())
if sys.argv[2] == "cut": d = d[:len(d) * 2 // 3]
else: d[len(d) * 2 // 3] ^= 1
open(sys.argv[1], "wb").write(d)
P
}
for how in byte cut; do
    rm -rf "$cache"; cp "$root/engines/mame.part" "$out/mame.part"; harm "$root/engines/mame.part" $how
    said=$(run mame)
    ok "a damaged part ($how) is told" grep -q "^NO mame A part of the launcher is damaged" <<< "$said"
    ok "and leaves nothing behind" [ "$(ls "$cache" | wc -l)" == 0 ]
    cp "$out/mame.part" "$root/engines/mame.part"
    cp "$root/runtime/ag-sfa-v1.part" "$out/sfa.part"; harm "$root/runtime/ag-sfa-v1.part" $how
    said=$(run ag-sfa-v1)
    ok "a damaged Capcom part ($how) too" grep -q "^NO ag-sfa-v1 A part of the launcher is damaged" <<< "$said"
    ok "which leaves nothing either" [ "$(ls "$cache" | wc -l)" == 0 ]
    cp "$out/sfa.part" "$root/runtime/ag-sfa-v1.part"
done
cp "$root/runtime/capcom.whole" "$out/whole"; harm "$root/runtime/capcom.whole" byte; said=$(run ag-sfa3-v1)
ok "a damaged whole one too" grep -q "^NO ag-sfa3-v1 A part" <<< "$said"
cp "$out/whole" "$root/runtime/capcom.whole"
# what was left behind by a power cut is no engine
mkdir -p "$cache/mame-$(head -c 16 "$root/engines/mame.part" | tail -c 8).new"; echo half > "$cache/mame-$(head -c 16 "$root/engines/mame.part" | tail -c 8).new/mame.exe"
run mame > /dev/null
ok "half an engine from a power cut is made anew" same mame "$(one mame)"
ok "not packed at all: the files where they lie" [ "$(rm -f "$root/engines/"*.part; run)" == "" ]
echo; if ((wrong)); then echo "$wrong wrong"; exit 1; fi; echo "All right."
