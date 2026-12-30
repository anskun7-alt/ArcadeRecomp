#!/bin/sh
# Builds the portable Windows package NeoGeoLauncher-<version>-windows-x64.zip on Linux (cross build).
#
# Contents (one folder, nothing is installed; settings, saves and caches go to user/ inside it):
#   neogeo-launcher.exe, m68krecomp.exe, SDL2.dll + SDL3.dll, librashader.dll (if built)
#   tools/recomp_ngcd.py        the translator script
#   python/                     Python's official embeddable package (runs the script)
#   tcc/                        TinyCC, builds the translated game code as a DLL
#   src/, third_party/neogeorecomp/include/   headers the generated code includes
#   shaders/, fonts/, licenses/
#
# Needs: x86_64-w64-mingw32-gcc/g++, SDL2 for MinGW (Fedora: mingw64-gcc-c++ mingw64-SDL2), a host C compiler,
# git, curl; for shaders also cargo with the x86_64-pc-windows-gnu target.
#   tools/build_windows.sh
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="$(head -n1 "$ROOT/VERSION")"
DEPS="$ROOT/build/win-deps"
BUILD="$ROOT/build/win"
PKG="$ROOT/build/win-pkg/NeoGeoLauncher"
OUT="$ROOT/build/NeoGeoLauncher-$VERSION-windows-x64.zip"
MINGW="${NGL_MINGW_ROOT:-/usr/x86_64-w64-mingw32/sys-root/mingw}"
PY_VERSION=3.15.2
PY_SHA256=""                      # optional: pin the embeddable package
TCC_COMMIT=79ba9908               # TinyCC (mob branch, LGPL-2.1)
mkdir -p "$DEPS"

# --- native m68kmake (generates Musashi's opcode tables during the build) ---
HOST_M68KMAKE="$ROOT/build/win-host/m68kmake"
mkdir -p "$(dirname "$HOST_M68KMAKE")"
[ -x "$HOST_M68KMAKE" ] || cc -O2 -w -o "$HOST_M68KMAKE" "$ROOT/third_party/musashi/m68kmake.c"

# --- launcher and translator for Windows ---
# PKG_CONFIG_LIBDIR set (e.g. to the official SDL2 MinGW package): plain pkg-config reads only that folder
PKGCFG=""
[ -n "${PKG_CONFIG_LIBDIR:-}" ] && PKGCFG="-DPKG_CONFIG_EXECUTABLE=$(command -v pkg-config)"
cmake -S "$ROOT" -B "$BUILD" -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/mingw64.cmake" -DCMAKE_BUILD_TYPE=Release -DNGL_REFERENCE_CPUS=OFF \
      -DNGL_MINGW_ROOT="$MINGW" -DNGL_HOST_M68KMAKE="$HOST_M68KMAKE" $PKGCFG >/dev/null
cmake --build "$BUILD" -j"$(nproc)" --target neogeo-launcher m68krecomp
x86_64-w64-mingw32-strip "$BUILD/neogeo-launcher.exe" "$BUILD/m68krecomp.exe"

# --- TinyCC, built from source for Windows ---
# Nothing built here is run on Windows: a Linux-hosted cross TinyCC (x86_64-win32-tcc) compiles the runtime
# library libtcc1.a of the Windows tcc.exe; tccdefs.h is read at run time instead of being compiled in.
if [ ! -x "$DEPS/tcc-stage/tcc.exe" ]; then
    [ -d "$DEPS/tinycc" ] || git clone -q https://repo.or.cz/tinycc.git "$DEPS/tinycc"
    git -C "$DEPS/tinycc" checkout -q "$TCC_COMMIT"
    rm -rf "$DEPS/tcc-host" "$DEPS/tcc-win" && cp -r "$DEPS/tinycc" "$DEPS/tcc-host" && cp -r "$DEPS/tinycc" "$DEPS/tcc-win"
    (cd "$DEPS/tcc-host" && git clean -qfdx && ./configure >/dev/null && make -j"$(nproc)" cross-x86_64-win32 >/dev/null)
    (cd "$DEPS/tcc-win" && git clean -qfdx && \
     ./configure --targetos=WIN32 --cpu=x86_64 --cross-prefix=x86_64-w64-mingw32- --prefix=/ \
                 --config-predefs=no --config-bcheck=no --config-backtrace=no >/dev/null && \
     make -j"$(nproc)" XTCC="$DEPS/tcc-host/x86_64-win32-tcc" >/dev/null && \
     rm -rf "$DEPS/tcc-stage" && make install XTCC="$DEPS/tcc-host/x86_64-win32-tcc" DESTDIR="$DEPS/tcc-stage" >/dev/null)
fi

# --- Python embeddable package ---
PYZIP="$DEPS/python-$PY_VERSION-embed-amd64.zip"
[ -f "$PYZIP" ] || curl -fsSL -o "$PYZIP" "https://www.python.org/ftp/python/$PY_VERSION/python-$PY_VERSION-embed-amd64.zip"
[ -z "$PY_SHA256" ] || echo "$PY_SHA256  $PYZIP" | sha256sum -c - >/dev/null

# --- librashader (optional: without it there are no shaders) ---
LIBRA="$("$ROOT/tools/build_librashader.sh" windows 2>/dev/null || true)"

# --- assemble ---
rm -rf "$PKG" && mkdir -p "$PKG/tools" "$PKG/src" "$PKG/third_party/neogeorecomp" "$PKG/licenses" "$PKG/fonts"
cp "$BUILD/neogeo-launcher.exe" "$BUILD/m68krecomp.exe" "$PKG/"
cp "$MINGW/bin/SDL2.dll" "$PKG/"
[ -f "$MINGW/bin/SDL3.dll" ] && cp "$MINGW/bin/SDL3.dll" "$PKG/"      # Fedora's SDL2 is sdl2-compat on SDL3
[ -n "$LIBRA" ] && [ -f "$LIBRA" ] && cp "$LIBRA" "$PKG/librashader.dll"   # C++ runtime linked in statically
cp "$ROOT/tools/recomp_ngcd.py" "$ROOT/tools/recomp_z80.py" "$ROOT/tools/update_launcher.py" "$PKG/tools/"
cp -r "$ROOT/tools/limits" "$PKG/tools/limits"
cp "$ROOT/src/recomp_rt.h" "$ROOT/src/z80_game.h" "$PKG/src/" && cp -r "$ROOT/src/rt" "$PKG/src/rt"
cp -r "$ROOT/third_party/neogeorecomp/include" "$PKG/third_party/neogeorecomp/include"
cp -r "$ROOT/third_party/shaders" "$PKG/shaders"
cp "$ROOT/third_party/fonts/PressStart2P-Regular.ttf" "$ROOT/third_party/fonts/OFL.txt" "$PKG/fonts/"
mkdir -p "$PKG/tcc"
cp "$DEPS/tcc-stage/tcc.exe" "$DEPS/tcc-stage/libtcc.dll" "$PKG/tcc/"
cp -r "$DEPS/tcc-stage/include" "$DEPS/tcc-stage/lib" "$PKG/tcc/"
rm -f "$PKG/tcc/lib/"*.o          # only for tcc's -b/-bt debugging options; they contain build paths
mkdir -p "$PKG/python"
python3 -c "import zipfile,sys; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])" "$PYZIP" "$PKG/python"

# licences
cp "$ROOT/LICENSE" "$PKG/licenses/neogeo-launcher-LICENSE.txt"
cp "$ROOT/README.md" "$ROOT/docs/MANUAL.md" "$PKG/"   # read me and manual next to the program
cp "$PKG/python/LICENSE.txt" "$PKG/licenses/python-LICENSE.txt"
cp "$DEPS/tinycc/COPYING" "$PKG/licenses/tinycc-COPYING-LGPL-2.1.txt"
for d in mingw64-SDL2 mingw64-sdl2-compat mingw64-SDL3; do
    [ -f "/usr/share/licenses/$d/LICENSE.txt" ] && cp "/usr/share/licenses/$d/LICENSE.txt" "$PKG/licenses/${d#mingw64-}-LICENSE.txt"
done
[ -f "$MINGW/../LICENSE.txt" ] && cp "$MINGW/../LICENSE.txt" "$PKG/licenses/SDL2-LICENSE.txt"   # official SDL2 package
if [ -f "$PKG/librashader.dll" ]; then           # contains the GCC runtime (runtime library exception)
    for f in COPYING3 COPYING.RUNTIME; do
        [ -f "/usr/share/licenses/mingw64-libstdc++/$f" ] && cp "/usr/share/licenses/mingw64-libstdc++/$f" "$PKG/licenses/gcc-runtime-$f.txt"
    done
    [ -f /usr/share/doc/gcc-mingw-w64-base/copyright ] && cp /usr/share/doc/gcc-mingw-w64-base/copyright "$PKG/licenses/gcc-runtime-copyright.txt"
fi
cp "$ROOT/third_party/neogeorecomp/LICENSE" "$PKG/licenses/neogeorecomp-LICENSE.txt"
cp "$ROOT/third_party/musashi/readme.txt" "$PKG/licenses/musashi-readme.txt"
cp "$ROOT/third_party/chips/LICENSE" "$PKG/licenses/chips-LICENSE.txt"
cp "$ROOT/third_party/ymfm/LICENSE" "$PKG/licenses/ymfm-LICENSE.txt"
cp "$ROOT/third_party/libchdr/LICENSE.txt" "$PKG/licenses/libchdr-LICENSE.txt"
cp "$ROOT/third_party/imgui/LICENSE.txt" "$PKG/licenses/imgui-LICENSE.txt"
cp "$ROOT/third_party/dr_libs/LICENSE" "$PKG/licenses/dr_mp3-LICENSE.txt"
if [ -f "$PKG/librashader.dll" ]; then
    for f in "$ROOT"/build/deps/librashader-librashader-v*/LICENSE.md; do [ -f "$f" ] && cp "$f" "$PKG/licenses/librashader-LICENSE-MPL-2.0.md"; done
    [ -f /usr/share/licenses/mingw64-winpthreads/COPYING ] && cp /usr/share/licenses/mingw64-winpthreads/COPYING "$PKG/licenses/winpthreads-COPYING.txt"
fi
cat > "$PKG/README.txt" <<EOF
Neo Geo Launcher $VERSION for Windows (64-bit)

Start neogeo-launcher.exe and add your ROM folders in the settings.
Everything stays in this folder: settings, saves and translated games are kept in user\\.
To uninstall, delete the folder. No game data or BIOS is included.

Licences of the included components: licenses\\
EOF

# nothing from this machine may end up in the package
fail=0
for pat in "$HOME" "$ROOT" "/home/$(id -un)"; do
    if grep -rIl --binary-files=text -F "$pat" "$PKG" 2>/dev/null | head -5 | grep .; then
        echo "error: '$pat' found in the files above" >&2; fail=1
    fi
done
[ "$fail" = 0 ] || exit 1

rm -f "$OUT"
(cd "$(dirname "$PKG")" && python3 -c "
import os, sys, zipfile
with zipfile.ZipFile(sys.argv[1], 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for root, _, files in os.walk('NeoGeoLauncher'):
        for f in sorted(files): z.write(os.path.join(root, f))
" "$OUT")
echo "$OUT"
