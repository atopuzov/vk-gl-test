#!/bin/bash
# Usage: build_vulkan_loader.sh <arm64|x86_64>
# Builds Vulkan-Headers (install) and the Vulkan-Loader (libvulkan.1.dylib) into deps/prebuilt/<arch>.
source "$(dirname "$0")/common.sh"
ARCH=${1:?arch}; check_arch "$ARCH"
fetch_src Vulkan-Headers "$VULKAN_HEADERS_URL" "$VULKAN_HEADERS_TAG" "$VULKAN_HEADERS_COMMIT"
fetch_src Vulkan-Loader "$VULKAN_LOADER_URL" "$VULKAN_LOADER_TAG" "$VULKAN_LOADER_COMMIT"
PREFIX="$(prefix_for "$ARCH")"
COMMON=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="$ARCH"
  -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOSX_DEPLOYMENT_TARGET"
  -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_INSTALL_NAME_DIR=@rpath
  -DCMAKE_IGNORE_PREFIX_PATH="/opt/homebrew;/usr/local;/opt/local")
HB="$DEPS_ROOT/work/build/vkheaders-$ARCH"; LB="$DEPS_ROOT/work/build/vkloader-$ARCH"
rm -rf "$HB" "$LB"
cmake -S "$SRC_DIR/Vulkan-Headers" -B "$HB" "${COMMON[@]}"
cmake --install "$HB"
cmake -S "$SRC_DIR/Vulkan-Loader" -B "$LB" "${COMMON[@]}" \
  -DVULKAN_HEADERS_INSTALL_DIR="$PREFIX" -DBUILD_TESTS=OFF
cmake --build "$LB"
cmake --install "$LB"
rm -rf "$PREFIX/lib/pkgconfig" "$PREFIX/loader"
for f in "$PREFIX"/lib/libvulkan.*.*.*.dylib "$PREFIX"/lib/libvulkan.1.dylib; do
  [ -f "$f" ] && [ ! -L "$f" ] && /usr/bin/codesign --force -s - "$f"
done
"$SCRIPTS_DIR/verify_isolated.sh" "$PREFIX"
