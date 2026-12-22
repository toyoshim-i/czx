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

# AppleWin only provides the bundled zlib. Checked-out submodules are never touched.
for sub in AppleWin munt blueMSX-libretro; do
    [ -e "$ROOT_DIR/third_party/$sub/.git" ] || \
        git -C "$ROOT_DIR" submodule update --init --depth 1 "third_party/$sub"
done

# blueMSX builds in-tree, so compile a copy.
BLUEMSX_SRC="$ROOT_DIR/third_party/blueMSX-libretro"
BLUEMSX_REV="$(git -C "$BLUEMSX_SRC" rev-parse HEAD) $(emcc --version | head -n 1)"
BLUEMSX_BUILD="$BUILD_DIR/bluemsx"
BLUEMSX_LIB="$BLUEMSX_BUILD/libbluemsx.a"
if [ "$(cat "$BLUEMSX_BUILD/.rev" 2>/dev/null)" != "$BLUEMSX_REV" ]; then
    echo "Building blueMSX..."
    rm -rf "$BLUEMSX_BUILD"
    mkdir -p "$BLUEMSX_BUILD"
    git -C "$BLUEMSX_SRC" archive HEAD | tar -x -C "$BLUEMSX_BUILD"
    # STATIC_LINKING=1 would omit libretro-common (RetroArch normally supplies it), so
    # turn it off and archive the complete object list instead of linking a library.
    make -C "$BLUEMSX_BUILD" -f Makefile.libretro -j"$NPROC" platform=emscripten \
        CC="emcc -pthread" CXX="em++ -pthread" \
        STATIC_LINKING=0 LD="emar rcs" LINKOUT= LDFLAGS= LIBS=
    cp "$BLUEMSX_BUILD/bluemsx_libretro_emscripten.bc" "$BLUEMSX_LIB"
    echo "$BLUEMSX_REV" > "$BLUEMSX_BUILD/.rev"
fi
"$ROOT_DIR/scripts/stage-bluemsx-data.sh" "$BLUEMSX_SRC/system/bluemsx" "$BUILD_DIR/bluemsx-data"

emcmake cmake -S "$ROOT_DIR" -B "$BUILD_DIR/czx" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCZX_BUILD_TESTS=OFF \
    -DCZX_WEB_BLUEMSX_LIB="$BLUEMSX_LIB" \
    -DCZX_WEB_BLUEMSX_DATA="$BUILD_DIR/bluemsx-data"
cmake --build "$BUILD_DIR/czx" -j"$NPROC"

rm -rf "$DIST_DIR"
mkdir -p "$DIST_DIR"
cp "$ROOT_DIR"/web/* "$DIST_DIR/"
cp "$BUILD_DIR"/czx/czx-*.{js,wasm,data} "$DIST_DIR/"
cp "$ROOT_DIR/packaging/store/copyright" "$DIST_DIR/copyright.txt"
touch "$DIST_DIR/.nojekyll"

# The service worker precaches every file and is versioned by their content.
ASSETS="$(cd "$DIST_DIR" && ls | grep -vx 'sw.js' | sed "s/.*/'&'/" | paste -sd, -)"
VERSION="$(cd "$DIST_DIR" && ls | xargs cat | sha256sum | cut -c1-16)"
sed -i.bak -e "s|@CZX_WEB_VERSION@|$VERSION|" -e "s|@CZX_WEB_ASSETS@|$ASSETS|" "$DIST_DIR/sw.js"
rm "$DIST_DIR/sw.js.bak"

echo "Web build $VERSION staged in $DIST_DIR:"
ls -lh "$DIST_DIR"
