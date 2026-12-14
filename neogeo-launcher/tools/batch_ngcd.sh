#!/bin/sh
# Batch test of all NGCD images in a directory (headless). Result: <out>/<name>.log/.ppm
# Usage: tools/batch_ngcd.sh <rom-dir> <output-dir> [frames]
DIR="$1"; OUT="$2"; FR="${3:-2400}"
BIN="$(dirname "$0")/../build/cmake/neogeo-launcher"
mkdir -p "$OUT"
ls "$DIR"/*.chd | while read -r f; do printf '%s\0' "$f"; done | \
xargs -0 -P "$(nproc)" -I{} sh -c '
  f="$1"; n=$(basename "$f" .chd); out="$2"; fr="$3"; bin="$4"
  timeout 120 "$bin" "$f" --no-card --interpreter --trace --headless "$fr" \
    --press 700:s --press 900:s --press 1000:a --press 1100:s --press 1200:a --press 1400:a --press 1600:a \
    --shot 600:"$out/$n.600.ppm" --shot 1500:"$out/$n.1500.ppm" --shot "$fr":"$out/$n.end.ppm" \
    > "$out/$n.log" 2>&1
  echo "exit=$?" >> "$out/$n.log"
' _ {} "$OUT" "$FR" "$BIN"
