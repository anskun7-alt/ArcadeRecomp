#!/bin/sh
# Builds NeoGeoLauncher-<version>-x86_64.AppImage (version from VERSION) from a clean Release build.
#
# Contents: the launcher, m68krecomp, librashader, the bundled shaders and font, the translation script with
# the runtime headers, and SDL2 (plus SDL3 when the system's SDL2 is sdl2-compat). No game data, no BIOS,
# no settings: ROM folders are chosen in the library on first start. OpenGL, X11/Wayland and libc come from
# the system. The background translation needs python3 and a C compiler (cc) on the system.
#
# The result runs on systems with the same or a newer glibc than the build machine; build on an old distro
# (see .github/workflows/appimage.yml) for wide compatibility.
#
#   tools/build_appimage.sh            needs cmake, a C/C++ compiler, cargo, mksquashfs and appimagetool
#   APPIMAGETOOL=/path/to/appimagetool tools/build_appimage.sh
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/appimage"
APPDIR="$ROOT/build/AppDir"
VERSION="$(head -n1 "$ROOT/VERSION")"
OUT="$ROOT/build/NeoGeoLauncher-$VERSION-x86_64.AppImage"
TOOL="${APPIMAGETOOL:-$(command -v appimagetool || true)}"

"$ROOT/tools/build_librashader.sh" >/dev/null

rm -rf "$BUILD" "$APPDIR"
cmake -S "$ROOT" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DNGL_REFERENCE_CPUS=OFF -DCMAKE_INSTALL_PREFIX=/usr >/dev/null
cmake --build "$BUILD" -j"$(nproc)" --target neogeo-launcher m68krecomp
DESTDIR="$APPDIR" cmake --install "$BUILD" >/dev/null
strip --strip-unneeded "$APPDIR/usr/bin/m68krecomp"
strip --strip-debug "$APPDIR/usr/bin/neogeo-launcher"   # keep the exported symbols game libraries link to

# SDL2 (and SDL3 behind sdl2-compat): copied from the build system
mkdir -p "$APPDIR/usr/lib"
sdl2="$(ldd "$APPDIR/usr/bin/neogeo-launcher" | awk '/libSDL2-2.0.so.0/ {print $3}')"
[ -n "$sdl2" ] || { echo "libSDL2 not found" >&2; exit 1; }
cp -L "$sdl2" "$APPDIR/usr/lib/libSDL2-2.0.so.0"
if strings "$sdl2" | grep -q 'libSDL3.so.0'; then
    sdl3="$(ldconfig -p | awk '/libSDL3.so.0 .*x86-64/ {print $NF; exit}')"
    [ -n "$sdl3" ] || { echo "sdl2-compat needs libSDL3.so.0" >&2; exit 1; }
    cp -L "$sdl3" "$APPDIR/usr/lib/libSDL3.so.0"
fi

# desktop integration and notices
cp "$ROOT/packaging/AppRun" "$APPDIR/AppRun"
cp "$ROOT/packaging/neogeo-launcher.desktop" "$APPDIR/"
cp "$ROOT/packaging/neogeo-launcher.png" "$APPDIR/"
mkdir -p "$APPDIR/usr/share/applications" "$APPDIR/usr/share/icons/hicolor/256x256/apps" "$APPDIR/usr/share/doc/neogeo-launcher"
cp "$ROOT/packaging/neogeo-launcher.desktop" "$APPDIR/usr/share/applications/"
cp "$ROOT/packaging/neogeo-launcher.png" "$APPDIR/usr/share/icons/hicolor/256x256/apps/"
DOC="$APPDIR/usr/share/doc/neogeo-launcher"
cp "$ROOT/README.md" "$ROOT/docs/MANUAL.md" "$DOC/"
[ -f "$ROOT/LICENSE" ] && cp "$ROOT/LICENSE" "$DOC/"
notice() { [ -f "$2" ] && cp "$2" "$DOC/$1" || { echo "missing licence file: $2" >&2; exit 1; }; }
notice neogeorecomp-LICENSE "$ROOT/third_party/neogeorecomp/LICENSE"
notice musashi-readme.txt "$ROOT/third_party/musashi/readme.txt"
notice chips-LICENSE "$ROOT/third_party/chips/LICENSE"
notice ymfm-LICENSE "$ROOT/third_party/ymfm/LICENSE"
notice libchdr-LICENSE.txt "$ROOT/third_party/libchdr/LICENSE.txt"
notice imgui-LICENSE.txt "$ROOT/third_party/imgui/LICENSE.txt"
notice dr_mp3-LICENSE "$ROOT/third_party/dr_libs/LICENSE"
notice librashader-LICENSE.md "$ROOT"/build/deps/librashader-librashader-v*/LICENSE.md
for f in "$ROOT"/third_party/libchdr/deps/*/LICENSE*; do [ -f "$f" ] && cp "$f" "$DOC/libchdr-$(basename "$(dirname "$f")")-$(basename "$f")"; done
for n in SDL2 sdl2-compat SDL3; do
    for f in /usr/share/licenses/$n/LICENSE* /usr/share/doc/libsdl*/copyright; do [ -f "$f" ] && cp "$f" "$DOC/$n-$(basename "$f")"; done
done
# font licence and shader licences are installed next to the font and shaders

# nothing from this machine may end up in the image: home folder, user name, source location
fail=0
for pat in "$HOME" "$ROOT" "/home/$(id -un)"; do
    if grep -rIl --binary-files=text -F "$pat" "$APPDIR" 2>/dev/null | head -5 | grep .; then
        echo "error: '$pat' found in the files above" >&2; fail=1
    fi
done
[ "$fail" = 0 ] || exit 1

if [ -z "$TOOL" ]; then
    echo "AppDir ready: $APPDIR (appimagetool not found; set APPIMAGETOOL to pack it)" >&2
    exit 2
fi
rm -f "$OUT"
ARCH=x86_64 VERSION="$VERSION" "$TOOL" --no-appstream "$APPDIR" "$OUT"
echo "$OUT"
