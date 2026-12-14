#!/bin/sh
# Prepares your own disc for the port: CHD -> build/disc/disc.cue/.bin,
# extracts the file system to build/iso and the zoom table to build/bios.
# Usage: tools/setup_disc.sh "<path to .chd>" [neocdz.zip]
set -e
CHD="$1"; BIOSZIP="${2:-neocdz.zip}"
[ -f "$CHD" ] || { echo "usage: $0 <disc.chd> [neocdz.zip]"; exit 1; }
CHDMAN=$(command -v chdman || echo "$HOME/.local/opt/mame-tools/usr/bin/chdman")
[ -x "$CHDMAN" ] || { echo "chdman missing (package mame-tools)"; exit 1; }
mkdir -p build/disc build/bios
"$CHDMAN" extractcd -f -i "$CHD" -o build/disc/disc.cue -ob build/disc/disc.bin
python3 -I tools/extract_iso.py build/disc/disc.bin build/iso > build/iso_listing.txt
if [ -f "$BIOSZIP" ]; then unzip -o -q "$BIOSZIP" 000-lo.lo -d build/bios; fi
echo "Done. Start: ./build/cmake/neogeo-launcher build/disc/disc.cue --lo build/bios/000-lo.lo"
