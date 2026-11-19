#!/bin/bash
# Usage: build_moltenvk.sh <arm64|x86_64>
# Builds MoltenVK (CMake build, shared lib + ICD json) into deps/prebuilt/<arch>.
source "$(dirname "$0")/common.sh"
ARCH=${1:?arch}; check_arch "$ARCH"
fetch_src MoltenVK "$MOLTENVK_URL" "$MOLTENVK_TAG" "$MOLTENVK_COMMIT"
apply_patches MoltenVK
PREFIX="$(prefix_for "$ARCH")"
B="$DEPS_ROOT/work/build/moltenvk-$ARCH"
rm -rf "$B"
export CPM_SOURCE_CACHE="$DEPS_ROOT/work/cpm-cache"
cmake -G Ninja -S "$SRC_DIR/MoltenVK" -B "$B" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES="$ARCH" \
  -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOSX_DEPLOYMENT_TARGET" \
  -DCMAKE_INSTALL_PREFIX="$PREFIX" \
  -DCMAKE_INSTALL_NAME_DIR=@rpath \
  -DCMAKE_IGNORE_PREFIX_PATH="/opt/homebrew;/usr/local;/opt/local"
cmake --build "$B"
cmake --install "$B"
# Make relocatable: relative ICD path (relative to the json's directory), no pkgconfig, ad-hoc sign.
rm -rf "$PREFIX/lib/pkgconfig"
sed -i '' 's|"library_path": *"[^"]*"|"library_path": "../../../lib/libMoltenVK.dylib"|' "$PREFIX/etc/vulkan/icd.d/MoltenVK_icd.json"
/usr/bin/codesign --force -s - "$PREFIX/lib/libMoltenVK.1.4.2.dylib"
"$SCRIPTS_DIR/verify_isolated.sh" "$PREFIX"
# Public headers (Mesa's zink build on macOS includes MoltenVK/mvk_vulkan.h).
mkdir -p "$PREFIX/include/MoltenVK"
cp "$SRC_DIR"/MoltenVK/MoltenVK/MoltenVK/API/*.h "$PREFIX/include/MoltenVK/"
