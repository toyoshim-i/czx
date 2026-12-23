#!/usr/bin/env bash
# Builds the WebAssembly/PWA version into dist-web/ (static files, ready for GitHub Pages).
# Requires an activated Emscripten SDK (source emsdk_env.sh). Everything is built in
# build-web/, so sources and object files used by the other targets are left alone.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build-web"
DIST_DIR="$ROOT_DIR/dist-web"
NPROC="$(nproc 2>/dev/null || sysctl -n hw.ncpu)"

command -v emcc >/dev/null || { echo "ERROR: emcc not found. Activate the Emscripten SDK first." >&2; exit 1; }
command -v cargo >/dev/null || { echo "ERROR: cargo not found. Install Rust with the rust-src component first." >&2; exit 1; }

# Checked-out submodules are never touched. AppleWin also provides the bundled zlib.
for sub in AppleWin munt blueMSX-libretro quasi88-libretro takeda-cscp-emulators vice-libretro NP2kai dosbox-pure; do
    [ -e "$ROOT_DIR/third_party/$sub/.git" ] || \
        git -C "$ROOT_DIR" submodule update --init --depth 1 "third_party/$sub"
done
[ -e "$ROOT_DIR/third_party/msx68k/third_party/rhlk/.git" ] || \
    git -C "$ROOT_DIR" submodule update --init --recursive third_party/msx68k

# Core globals are restored on every restart (src/platform/web/linked_core.cpp), so their
# destructors could be registered, and run at exit, more than once.
CXX_WEB="em++ -pthread -fno-c++-static-destructors"

# build_core <id> <source dir> <wrapper dir or ""> <make arguments...>
# Libretro cores build in-tree, so compile a copy of the committed sources and archive
# every object into lib<id>.a. cmake/web-patches/<id>.patch is applied to the
# copy only. Its main use is calls whose arguments do not match the callee: harmless natively,
# but WebAssembly traps. Skipped while sources, wrapper, patch, flags and compiler match.
build_core() {
    local id="$1" src="$2" wrap="$3"
    shift 3
    local dir="$BUILD_DIR/$id"
    local patch="$ROOT_DIR/cmake/web-patches/$id.patch"
    local rev
    rev="$(git -C "$src" rev-parse HEAD; emcc --version | head -n 1; echo "$*"
           [ -z "$wrap" ] || cat "$wrap"/* | sha256sum
           [ ! -f "$patch" ] || sha256sum < "$patch")"
    if [ "$(cat "$dir/.rev" 2>/dev/null)" = "$rev" ]; then
        return
    fi
    echo "Building $id..."
    rm -rf "$dir"
    mkdir -p "$dir"
    git -C "$src" archive HEAD | tar -x -C "$dir"
    [ ! -f "$patch" ] || patch -d "$dir" -p1 < "$patch"
    # STATIC_LINKING=1 would omit libretro-common (RetroArch normally supplies it), so turn
    # it off and replace the final link with an archive of the complete object list.
    # Makefiles embed "git rev-parse"; point it at the core instead of this repository.
    # A fixed __DATE__ keeps unchanged cores byte-identical, so browsers need not refetch them.
    SOURCE_DATE_EPOCH="$(git -C "$src" log -1 --format=%ct)" \
    GIT_DIR="$(git -C "$src" rev-parse --absolute-git-dir)" \
    make -C "$dir" -j"$NPROC" platform=emscripten \
        CC="emcc -pthread" CXX="$CXX_WEB" \
        STATIC_LINKING=0 LD="emar rcs" LINKOUT= LDFLAGS= LIBS= TARGET="lib$id.a" "$@"
    echo "$rev" > "$dir/.rev"
}

# build_cscp_core <id> <wrapper dir> <make arguments...>
# These wrappers already build out of tree, so no source copy is needed.
build_cscp_core() {
    local id="$1" wrap="$2"
    shift 2
    local dir="$BUILD_DIR/$id"
    local rev
    rev="$(git -C "$ROOT_DIR/third_party/takeda-cscp-emulators" rev-parse HEAD; emcc --version | head -n 1; declare -f build_cscp_core; echo "$*"
           find "$wrap" "$ROOT_DIR/cmake/cscp_web" "$ROOT_DIR/cmake/web-archive.mk" -type f | sort | xargs cat | sha256sum)"
    if [ "$(cat "$dir/.rev" 2>/dev/null)" = "$rev" ]; then
        return
    fi
    echo "Building $id..."
    rm -rf "$dir"
    mkdir -p "$dir"
    # GNU_UNIQUE_FLAG lands after the makefile's -fPIC, which is not wanted here.
    make -f "$ROOT_DIR/cmake/web-archive.mk" -j"$NPROC" CORE_MAKEFILE="$wrap/Makefile.czx" \
        ROOT_DIR="$ROOT_DIR" OBJ_DIR="$dir/obj" OPT_FLAGS="-O3" GNU_UNIQUE_FLAG=-fno-pic \
        CXX="$CXX_WEB -fwasm-exceptions -Wno-register -ffile-prefix-map=$ROOT_DIR=czx" "$@" "$dir/lib$id.a"
    echo "$rev" > "$dir/.rev"
}

build_applewin() {
    local src="$ROOT_DIR/third_party/AppleWin"
    local dir="$BUILD_DIR/applewin"
    local patch="$ROOT_DIR/cmake/web-patches/applewin.patch"
    local flags="-pthread -fwasm-exceptions"
    local rev
    rev="$(git -C "$src" rev-parse HEAD; emcc --version | head -n 1; declare -f build_applewin
           cat "$patch" "$ROOT_DIR/cmake/applewin_web.cmake" "$ROOT_DIR"/cmake/applewin_no_roms/* | sha256sum)"
    if [ "$(cat "$dir/.rev" 2>/dev/null)" = "$rev" ]; then
        return
    fi
    echo "Building applewin..."
    rm -rf "$dir"
    mkdir -p "$dir/src"
    git -C "$src" archive HEAD | tar -x -C "$dir/src"  # its CMakeLists.txt writes to the source tree
    patch -d "$dir/src" -p1 < "$patch"
    emcmake cmake -Wno-dev -S "$dir/src" -B "$dir/build" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_PROJECT_applewin_INCLUDE="$ROOT_DIR/cmake/applewin_web.cmake" \
        -DCMAKE_C_FLAGS="$flags -I$dir/src/zlib -DHAVE_UNISTD_H" \
        -DCMAKE_CXX_FLAGS="$flags -fno-c++-static-destructors -include cstdlib" \
        -DBUILD_LIBRETRO=ON -DBUILD_APPLEN=OFF -DBUILD_SA2=OFF -DBUILD_QAPPLE=OFF \
        -DENABLE_NETWORKING=OFF -DSTATIC_LINKING=OFF
    SOURCE_DATE_EPOCH="$(git -C "$src" log -1 --format=%ct)" \
        cmake --build "$dir/build" --target applewin_libretro -j"$NPROC"
    find "$dir/build" -name '*.a' -print0 | xargs -0 sh -c \
        'out="$1"; shift; em++ -r -pthread -o "$out" -Wl,--whole-archive "$@"' sh "$dir/libapplewin.a"
    echo "$rev" > "$dir/.rev"
}

# Rust ships no standard library with thread support for Emscripten, so build it too (-Zbuild-std).
# That is unstable; RUSTC_BOOTSTRAP allows it on the stable compiler.
build_msx68k() {
    local src="$ROOT_DIR/third_party/msx68k"
    local wrap="$ROOT_DIR/cmake/msx68k_czx"
    local dir="$BUILD_DIR/msx68k"
    local rev
    rev="$(git -C "$src" rev-parse HEAD; emcc --version | head -n 1; rustc --version; declare -f build_msx68k
           cat "$wrap"/Cargo.* "$wrap"/src/* | sha256sum)"
    if [ "$(cat "$dir/.rev" 2>/dev/null)" = "$rev" ]; then
        return
    fi
    echo "Building msx68k..."
    rm -rf "$dir"
    # Remapping keeps local paths out of the published file.
    RUSTC_BOOTSTRAP=1 \
    CARGO_TARGET_WASM32_UNKNOWN_EMSCRIPTEN_RUSTFLAGS="-Ctarget-feature=+atomics,+bulk-memory,+mutable-globals \
        -Zemscripten-wasm-eh --remap-path-prefix=$ROOT_DIR=czx \
        --remap-path-prefix=${CARGO_HOME:-$HOME/.cargo}=cargo --remap-path-prefix=$(rustc --print sysroot)=rust" \
        cargo rustc --release --locked --target wasm32-unknown-emscripten -Zbuild-std=std,panic_unwind \
        --manifest-path "$wrap/Cargo.toml" --target-dir "$dir/target" --crate-type staticlib
    em++ -r -pthread -o "$dir/libmsx68k.a" -Wl,--whole-archive \
        "$dir/target/wasm32-unknown-emscripten/release/libmsx68k_libretro.a"
    rm -rf "$dir/target"
    echo "$rev" > "$dir/.rev"
}

# EXTRA_INCLUDES lands after the makefile's own -flto. LTO would merge the core's data with
# everything else, and linked_core.cpp must be able to reset the core's part on its own.
build_core bluemsx "$ROOT_DIR/third_party/blueMSX-libretro" "" -f Makefile.libretro \
    EXTRA_INCLUDES=-fno-lto
CFLAGS="-O3 -Wno-incompatible-pointer-types -Wno-implicit-function-declaration" CXXFLAGS="-O3" \
    build_core quasi88 "$ROOT_DIR/third_party/quasi88-libretro" "$ROOT_DIR/cmake/quasi88_czx" \
    -f "$ROOT_DIR/cmake/quasi88_czx/Makefile.czx"
# This makefile links with CXX instead of LD; -r merges everything into one object file.
for emu in x64 x64sc; do
    CFLAGS="-I$ROOT_DIR/cmake/vice_no_roms -O3 -Wno-incompatible-pointer-types -Wno-implicit-function-declaration" \
    CXXFLAGS="-I$ROOT_DIR/cmake/vice_no_roms -O3" \
        build_core "vice_$emu" "$ROOT_DIR/third_party/vice-libretro" "$ROOT_DIR/cmake/vice_no_roms" \
        EMUTYPE="$emu" fpic= LDFLAGS=-r
done
# NP2kai: same MIDI bridge as the device build. The CPU core uses setjmp, hence -fwasm-exceptions.
mkdir -p "$BUILD_DIR"
NP2KAI_SRC="$ROOT_DIR/third_party/NP2kai"
NP2KAI_MIDI="$BUILD_DIR/np2kai_midi_bridge.o"
emcc -pthread -fwasm-exceptions -O3 -D__LIBRETRO__ -DEMSCRIPTEN -I"$NP2KAI_SRC/sdl" -I"$NP2KAI_SRC" \
    -I"$NP2KAI_SRC/sdl/libretro" -I"$NP2KAI_SRC/sdl/libretro/libretro-common/include" \
    -c "$ROOT_DIR/cmake/np2kai_czx/midi_bridge.c" -o "$NP2KAI_MIDI"
CFLAGS="-O3 -Wno-incompatible-pointer-types -Wno-implicit-function-declaration" CXXFLAGS="-O3 -include cstdlib" \
    build_core np2kai "$NP2KAI_SRC" "$ROOT_DIR/cmake/np2kai_czx" -C sdl -f Makefile.libretro \
    CC="emcc -pthread -fwasm-exceptions" CXX="$CXX_WEB -fwasm-exceptions" \
    TARGET=../libnp2kai.a LD="$CXX_WEB -r" LINKOUT="-o " \
    LDFLAGS="$NP2KAI_MIDI -Wl,--wrap=pccore_reset -Wl,--wrap=commng_create" \
    NP2KAI_VERSION=rev.22 NP2KAI_HASH="$(git -C "$NP2KAI_SRC" rev-parse --short HEAD)"
# DOSBox Pure: setting CFLAGS here replaces all of the makefile's own. There is no recompiler for
# WebAssembly, so it runs the interpreting CPU core.
build_core dosbox_pure "$ROOT_DIR/third_party/dosbox-pure" "" \
    CXX="$CXX_WEB -fwasm-exceptions" OUTNAME=libdosbox_pure.a LDFLAGS=-r LDLIBS= STRIP=true \
    CFLAGS="-DNDEBUG -O3 -std=gnu++11 -Wno-address-of-packed-member -Wno-format -Wno-switch -D__LIBRETRO__ -Iinclude -D_FILE_OFFSET_BITS=64 -include new -DMT32Emu=DbpMT32Emu -Dmachine=dbp_machine"
build_cscp_core emuz700 "$ROOT_DIR/cmake/emuz700_czx"
build_cscp_core efm7 "$ROOT_DIR/cmake/efm7_czx" FM7_MODEL=FM7
build_cscp_core efm77av "$ROOT_DIR/cmake/efm7_czx" FM7_MODEL=FM77AV
build_cscp_core efm77av40 "$ROOT_DIR/cmake/efm7_czx" FM7_MODEL=FM77AV40
build_applewin
build_msx68k
"$ROOT_DIR/scripts/stage-bluemsx-data.sh" \
    "$ROOT_DIR/third_party/blueMSX-libretro/system/bluemsx" "$BUILD_DIR/bluemsx-data"

emcmake cmake -S "$ROOT_DIR" -B "$BUILD_DIR/czx" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCZX_BUILD_TESTS=OFF \
    -DCZX_WEB_CORE_DIR="$BUILD_DIR"
cmake --build "$BUILD_DIR/czx" -j"$NPROC"

rm -rf "$DIST_DIR"
mkdir -p "$DIST_DIR"
cp "$ROOT_DIR"/web/* "$DIST_DIR/"
cp "$BUILD_DIR"/czx/czx-*.{js,wasm,data} "$DIST_DIR/"
cp "$ROOT_DIR/packaging/store/copyright" "$DIST_DIR/copyright.txt"
touch "$DIST_DIR/.nojekyll"

# Per-core files are downloaded on demand by app.js, which needs their sizes and hashes.
{
    echo "// Generated by scripts/build-web.sh."
    echo "const CORE_FILES = {"
    for js in "$DIST_DIR"/czx-*.js; do
        core="$(basename "$js" .js)"
        core="${core#czx-}"
        [ "$core" != base ] || continue
        echo "  $core: ["
        for f in "$DIST_DIR/czx-$core".*; do
            echo "    { name: '$(basename "$f")', size: $(($(wc -c < "$f"))), hash: '$(sha256sum < "$f" | cut -c1-16)' },"
        done
        echo "  ],"
    done
    echo "};"
} > "$DIST_DIR/modules.js"

# The service worker precaches everything else and is versioned by content.
SHELL_FILES="$(cd "$DIST_DIR" && ls | grep -E -v '^czx-' ; cd "$DIST_DIR" && ls czx-base.*)"
ASSETS="$(echo "$SHELL_FILES" | grep -vx 'sw.js' | sed "s/.*/'&'/" | paste -sd, -)"
VERSION="$(cd "$DIST_DIR" && echo "$SHELL_FILES" | xargs cat | sha256sum | cut -c1-16)"
sed -i.bak -e "s|@CZX_WEB_VERSION@|$VERSION|" -e "s|@CZX_WEB_ASSETS@|$ASSETS|" "$DIST_DIR/sw.js"
rm "$DIST_DIR/sw.js.bak"

echo "Web build $VERSION staged in $DIST_DIR:"
ls -lh "$DIST_DIR"
