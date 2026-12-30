#!/bin/bash
# Refreshes github/ (the copy that goes to github.com/anskun7-alt/ArcadeRecomp) from the working folders.
# Only source files are copied. Never: games, BIOS files, code translated from a game, built programs,
# or the in-game screenshots and videos of the two original projects. Stops if such a file gets in.
# README.md, LICENSE, .gitignore and .gitattributes belong to github/ itself and are left alone.
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/github"
mkdir -p "$OUT"
cd "$ROOT"
rm -rf "$OUT/cps2recomp" "$OUT/neogeo-launcher" "$OUT/scripts" "$OUT/service" "$OUT/share_files" "$OUT/patches"
for p in cps2recomp neogeo-launcher; do
  mkdir -p "$OUT/$p"
  ( cd "$p" && git ls-files -co --exclude-standard | grep -vE '^(docs/screenshots|docs/evidence|tcc|rom|work|build)/' \
      | while IFS= read -r f; do if [ -f "$f" ]; then printf '%s\n' "$f"; fi; done > "$OUT/.list" \
      && tar -cf - -T "$OUT/.list" ) | tar -xf - -C "$OUT/$p"
done
rm -f "$OUT/.list"
cp -r scripts share_files "$OUT/"   # not service/: the setup of our own match service is nobody else's business
rm -f "$OUT"/share_files/online_service.txt
mkdir -p "$OUT/patches"
cp patches/cps2recomp_arcaderecomp.patch patches/neogeo-launcher_online_play.patch "$OUT/patches/"

cd "$OUT"
bad="$(find . -path ./.git -prune -o -type f -regextype posix-extended -iregex '.*\.(zip|7z|rar|rom|neo|chd|bin|cue|iso|img|lo|so|o|a|exe|dll|state|key|sav|wav|flac|mp4|gif)' -print)"
big="$(find . -path ./.git -prune -o -type f -size +3M -print)"
packed="$(find . -path ./.git -prune -o -type f ! -path ./cps2recomp/android/gradle/wrapper/gradle-wrapper.jar -print0 | xargs -0 -n 200 perl -e 'for(@ARGV){open F,"<:raw",$_ or next; read F,$b,4; print "$_\n" if $b=~/^(PK\x03\x04|MZ|\x7fELF|Rar!|7z\xbc\xaf)/}')"
if [ -n "$bad$big$packed" ]; then
  printf 'STOP: these must not be uploaded:\n%s\n%s\n%s\n' "$bad" "$big" "$packed"; exit 1
fi
echo "OK: $(find . -path ./.git -prune -o -type f -print | wc -l) files, no game files"
