#!/bin/sh
# Builds librashader (https://github.com/SnowflakePowered/librashader, MPL-2.0) from source as a shared
# library with only its OpenGL runtime, for the launcher's slang shader support (src/present.cpp).
# The launcher opens build/deps/librashader/librashader.so at run time; without it there are no shaders.
# Needs Rust (cargo) and network access once; the source archive is checked against its SHA-256.
# Build paths (home folder, cargo registry) are remapped, so the library contains no local paths.
#   tools/build_librashader.sh            -> prints the library path
#   tools/build_librashader.sh windows    -> librashader.dll for the Windows package (MinGW cross build)
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEPS="$ROOT/build/deps"
VERSION=0.12.1
SHA256=dfa1098ac5bda745bf0e0fc4797b0af441baaaae4b3c7f2982503d468cec9548
TARGET="${1:-}"
OUT="$DEPS/librashader${TARGET:+-$TARGET}"
SRC="$DEPS/librashader-librashader-v$VERSION"
mkdir -p "$DEPS" "$OUT"
STAMP="$VERSION-remap5"
LIB=librashader.so
[ "$TARGET" = windows ] && LIB=librashader.dll
if [ -f "$OUT/$LIB" ] && [ -f "$OUT/version-$STAMP" ]; then echo "$OUT/$LIB"; exit 0; fi
TGZ="$DEPS/librashader-$VERSION.tar.gz"
if [ ! -f "$TGZ" ]; then
    curl -fsSL -o "$TGZ.part" "https://github.com/SnowflakePowered/librashader/archive/refs/tags/librashader-v$VERSION.tar.gz"
    mv "$TGZ.part" "$TGZ"
fi
echo "$SHA256  $TGZ" | sha256sum -c - >/dev/null
[ -d "$SRC" ] || tar -xzf "$TGZ" -C "$DEPS"
command -v cargo >/dev/null || { echo "cargo (Rust) is required" >&2; exit 1; }
CARGO_HOME_DIR="${CARGO_HOME:-$HOME/.cargo}"
RUSTUP_HOME_DIR="${RUSTUP_HOME:-$HOME/.rustup}"
# rustc applies the last matching rule: general first, specific last
export RUSTFLAGS="${RUSTFLAGS:-} --remap-path-prefix=$HOME=/home --remap-path-prefix=$CARGO_HOME_DIR=/cargo --remap-path-prefix=$RUSTUP_HOME_DIR=/rustup --remap-path-prefix=$SRC=/librashader"
if [ "$TARGET" = windows ]; then
    export CARGO_TARGET_X86_64_PC_WINDOWS_GNU_LINKER="${CARGO_TARGET_X86_64_PC_WINDOWS_GNU_LINKER:-x86_64-w64-mingw32-gcc}"
    # C++ runtime (shader compilers inside librashader) linked in: the package needs no libstdc++/libgcc DLLs
    export RUSTFLAGS="$RUSTFLAGS -C link-arg=-static"
    export CXXSTDLIB_x86_64_pc_windows_gnu="static=stdc++"
    STDCXX_DIR="$(dirname "$(x86_64-w64-mingw32-g++ -print-file-name=libstdc++.a)")"
    export RUSTFLAGS="$RUSTFLAGS -L native=$STDCXX_DIR"
    (cd "$SRC" && cargo build --quiet --release --locked --target x86_64-pc-windows-gnu -p librashader-capi --lib \
        --no-default-features --features runtime-opengl)
    cp "$SRC/target/x86_64-pc-windows-gnu/release/librashader_capi.dll" "$OUT/$LIB"
    x86_64-w64-mingw32-strip --strip-unneeded "$OUT/$LIB" 2>/dev/null || true
else
    (cd "$SRC" && cargo build --quiet --release --locked -p librashader-capi --lib --no-default-features --features runtime-opengl)
    cp "$SRC/target/release/liblibrashader_capi.so" "$OUT/$LIB"
    strip --strip-unneeded "$OUT/$LIB" 2>/dev/null || true
fi
rm -f "$OUT"/version-* && touch "$OUT/version-$STAMP"
echo "$OUT/$LIB"
