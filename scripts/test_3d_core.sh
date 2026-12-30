#!/usr/bin/env bash
# Engines that draw with the graphics card (neogeo-launcher/src/ag_3d.h), with a small one of our own: every kind of OpenGL,
# either way up, with and without a window, a setting that is changed, saved games, and a PC without OpenGL.
#   bash scripts/test_3d_core.sh <arcade-launcher.exe> [hidden_run.exe]     (MSYS2 UCRT64, or Git Bash with it in PATH)
# hidden_run.exe (scripts/hidden_run.c) starts it on a desktop nobody sees. Without it the windows are seen for a moment.
set -uo pipefail
app=$(cygpath -m "$(realpath "${1:?which launcher?}")"); hide=(); [[ -z ${2:-} ]] || hide=("$(realpath "$2")")
cd "$(dirname "$0")/.."
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT; w=$(cygpath -m "$out")
g++ -std=gnu++17 -O1 -w -shared -static -I"$(dirname "$(find neogeo-launcher/third_party -name libretro.h | head -1)")" scripts/test_3d_core.cpp -lopengl32 -o "$out/t3d.dll" || exit 1
echo t > "$out/a.t3d"
export SDL_AUDIODRIVER=dummy SDL_JOYSTICK_HIDAPI=0 SDL_JOYSTICK_RAWINPUT=0 SDL_JOYSTICK_WGI=0 SDL_JOYSTICK_GAMEINPUT=0 SDL_DIRECTINPUT_ENABLED=0 SDL_XINPUT_ENABLED=0
mine=$(dirname "$app")/user/config/neogeo-launcher/consoles.ini   # (what a player chose: this test needs a package that nobody plays with)
[[ ! -e $mine ]] || { echo "Somebody plays with this package: $mine is there."; exit 1; }
wrong=0; ok() { if "${@:2}"; then echo "ok    $1"; else echo "WRONG $1"; wrong=$((wrong + 1)); fi; }
run() { local n=$1; shift; mkdir -p "$out/$n"; timeout 40 "${hide[@]}" "$app" --ag-core "$w/t3d.dll" "$w/a.t3d" "$w/$n" t --machine saturn "$@" 2>&1 | tr -d '\r' > "$out/$n.txt"; }
# the colour at a place of a picture (parts of a thousand), "r g b"
at() { python3 -I - "$1" "$2" "$3" <<'P'
import os, struct, sys
if not os.path.exists(sys.argv[1]): sys.exit("no picture")
b = open(sys.argv[1], "rb").read(); o, = struct.unpack_from("<I", b, 10); w, h = struct.unpack_from("<ii", b, 18); n, = struct.unpack_from("<H", b, 28); n //= 8
x = int(sys.argv[2]) * w // 1000; y = int(sys.argv[3]) * abs(h) // 1000; row = (w * n + 3) // 4 * 4
if h > 0: y = h - 1 - y
i = o + y * row + x * n; print(b[i + 2] // 64, b[i + 1] // 64, b[i] // 64)
P
}
# red at the top left with a white frame (the stencil), blue at the bottom right, the shape before what is behind it (the depth)
right() { [[ "$(at "$1" 50 50)" == "3 0 0" && "$(at "$1" 85 50)" == "3 3 3" && "$(at "$1" 950 950)" == "0 0 3" && "$(at "$1" 500 500)" == "${2:-3 3 0}" ]]; }
clean() { grep -q "spoilt 0 times" "$1" && grep -q "over: 1 start" "$1" && ! grep -q "SPOILT\|MISSING\|gives no" "$1"; }

go() { while (( $(jobs -rp | wc -l) >= 4 )); do wait -n; done; run "$@" & }   # four at a time
kinds=("core 3 3" "core 4 5" "old" "core 3 3 top" "vulkan")
for i in "${!kinds[@]}"; do
    AG_T3D="${kinds[i]}" go k$i --check 300 "$w/k$i.bmp"
    AG_T3D="${kinds[i]}" AG_CORE_TEST_MENU="60:-:$w/w$i.bmp" go w$i
done
AG_CORE_TEST_READ_BACK=1 AG_CORE_TEST_MENU="60:-:$w/back.bmp" go back
AG_CORE_TEST_NO_3D=1 go without --check 10 "$w/no.bmp"
go match2 --sums 300
AG_CORE_TEST_MENU="240:-:$w/go.bmp" AG_CORE_TEST_KEYS="30-60:Right" go go
wait
mkdir -p "$(dirname "$mine")"; printf '[saturn]\nt3d_colour = green\nt3d_fine = 4\nt3d_start = nonsense\n' > "$mine"
AG_CORE_TEST_MENU="60:-:$w/set.bmp" go set
go match --sums 300
wait
rm -f "$mine"
AG_CORE_TEST_MENU="20:-:$w/go2.bmp" run go --continue

for i in "${!kinds[@]}"; do
    kind=${kinds[i]}
    ok "$kind: drawn, and read back" right "$out/k$i.bmp"
    ok "$kind: a saved game comes back" grep -q "goes back: yes" "$out/k$i.txt"
    ok "$kind: its OpenGL is its own" clean "$out/k$i.txt"
    ok "$kind: straight to the window" grep -q "straight to the window" "$out/w$i.txt"
    ok "$kind: the picture in the window" right "$out/w$i.bmp"
    ok "$kind: and its OpenGL is its own" clean "$out/w$i.txt"
    ok "$kind: the picture for the library" right "$out/w$i/t/picture.bmp"
done
ok "read back to the window" eval 'grep -q "read back" "$out/back.txt" && right "$out/back.bmp" && clean "$out/back.txt"'
ok "what the player chose is taken" eval 'right "$out/set.bmp" "0 3 0" && grep -q "draws into 1280 x 960" "$out/set.txt"'
ok "but not for an online match" eval 'grep -q "draws into 320 x 240" "$out/match.txt" && grep -q "^sum: 300" "$out/match.txt"'
ok "which is the same every time" eval '[[ "$(grep ^sum "$out/match.txt")" == "$(grep ^sum "$out/match2.txt")" ]]'
ok "a PC without OpenGL is told so" grep -q "^This game needs a graphics card with OpenGL 3.3" "$out/without.txt"
ok "Continue" test "$(at "$out/go2.bmp" 560 500)" = "0 3 3"
[[ -z ${KEEP:-} ]] || { mkdir -p "$KEEP"; cp "$out"/*.txt "$out"/*.bmp "$KEEP"; }
echo "$wrong wrong"; exit $((wrong > 0))
