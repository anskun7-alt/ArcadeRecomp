#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mz=neogeo-launcher/third_party/libchdr/deps/miniz-3.1.2
python3 -B scripts/pilot_catalog.py cps2recomp/dat/cps2recomp.dat scripts/pilot_titles.txt "$tmp/ag_cps_titles.inc"
# A title that is not exactly what the catalog has stops the build
for bad in 'dino | World 930202 | 16 | 1 | offline | no' 'dino | World 930201 | 15 | 1 | offline | no' 'ffightj | Japan | 12 | 1 | offline | no' \
           'nosuch | World | 1 | 1 | offline | no' 'dino | World 930201 | 16 | 1 | online | no' '../dino | World 930201 | 16 | 1 | offline | no' \
           'dino | World 930201 | 16 | 1 | offline' 'dino | World 930201 | 16 | 1 | offline | maybe'; do
    echo "$bad" > "$tmp/bad.txt"
    if python3 -B scripts/pilot_catalog.py cps2recomp/dat/cps2recomp.dat "$tmp/bad.txt" "$tmp/bad.inc" 2>/dev/null; then echo "taken: $bad"; exit 1; fi
done
echo 'dino | World 930201 | 16 | 1 | offline | yes' > "$tmp/good.txt"   # (and those are refused for what is wrong in them)
python3 -B scripts/pilot_catalog.py cps2recomp/dat/cps2recomp.dat "$tmp/good.txt" "$tmp/good.inc"
for game in $(sed -n 's/^\([a-z0-9_]*\) *|.*/\1/p' scripts/pilot_titles.txt); do
    [[ -f cps2recomp/games/$game/game.cfg ]] || { echo "no game folder: $game"; exit 1; }
done
for game in dino ffight sfa3 punisher; do
    (cd cps2recomp && python3 -B tools/gamecfg.py --header "$tmp/game_info.h" "$game")
    grep -q "^#define GAME_ID \"$game\"" "$tmp/game_info.h"
done
gcc -O1 -c "$mz/miniz.c" -o "$tmp/miniz.o"
g++ -O1 -std=c++17 -Wall -Wextra -Ineogeo-launcher/src -isystem "$mz" -I"$tmp" \
    scripts/test_cps_pilot.cpp "$tmp/miniz.o" -o "$tmp/check"
"$tmp/check" "$tmp/pilot test"
g++ -O1 -std=c++17 -Wall -Wextra -Ineogeo-launcher/src -isystem "$mz" -I"$tmp" \
    scripts/test_prepare.cpp "$tmp/miniz.o" -o "$tmp/prepare"
"$tmp/prepare" "$tmp/prepare test"
