#!/bin/bash
# Usage: build_sdl.sh <arm64|x86_64>
# Builds SDL3 as a shared library into deps/prebuilt/<arch>.
source "$(dirname "$0")/common.sh"
ARCH=${1:?arch}; check_arch "$ARCH"
fetch_src SDL "$SDL_URL" "$SDL_TAG" "$SDL_COMMIT"
PREFIX="$(prefix_for "$ARCH")"
B="$DEPS_ROOT/work/build/sdl-$ARCH"
rm -rf "$B"
cmake -G Ninja -S "$SRC_DIR/SDL" -B "$B" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES="$ARCH" \
  -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOSX_DEPLOYMENT_TARGET" \
  -DCMAKE_INSTALL_PREFIX="$PREFIX" \
  -DCMAKE_INSTALL_NAME_DIR=@rpath \
  -DCMAKE_IGNORE_PREFIX_PATH="/opt/homebrew;/usr/local;/opt/local" \
  -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF \
  -DSDL_INSTALL_TESTS=OFF -DSDL_TEST_LIBRARY=OFF
cmake --build "$B"
cmake --install "$B"
# Drop pkgconfig (absolute prefix paths); keep lib/cmake (prefix-relative) for find_package.
# (only SDL's own files: other components install into share/ too, e.g. the Vulkan headers)
rm -rf "$PREFIX/lib/pkgconfig" "$PREFIX/share/licenses/SDL3"
rmdir "$PREFIX/share/licenses" 2>/dev/null || true
/usr/bin/codesign --force -s - "$PREFIX"/lib/libSDL3.0.dylib
"$SCRIPTS_DIR/verify_isolated.sh" "$PREFIX"
