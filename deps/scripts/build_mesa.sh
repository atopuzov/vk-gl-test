#!/bin/bash
# Usage: build_mesa.sh <arm64|x86_64> [extra meson args...]
# Builds Mesa (Zink GL-on-Vulkan, EGL surfaceless) into deps/prebuilt/<arch>.
source "$(dirname "$0")/common.sh"
ARCH=${1:?arch}; check_arch "$ARCH"; shift
"$SCRIPTS_DIR/build_host_tools.sh"
fetch_src mesa "$MESA_URL" "$MESA_TAG" "$MESA_COMMIT"
apply_patches mesa
export PATH="$DEPS_ROOT/venv/bin:$PATH"
PREFIX="$(prefix_for "$ARCH")"
B="$DEPS_ROOT/work/build/mesa-$ARCH"
rm -rf "$B"
CROSS=()
[ "$ARCH" != "$(uname -m)" ] && CROSS=(--cross-file "$DEPS_ROOT/cross/macos-$ARCH.ini")
meson setup "$B" "$SRC_DIR/mesa" --prefix="$PREFIX" --buildtype=release \
  -Dgallium-drivers=zink -Dvulkan-drivers= -Dllvm=disabled -Dplatforms=macos \
  -Degl=enabled -Dglx=disabled -Dgbm=disabled -Dgles1=disabled -Dgles2=enabled \
  -Dmoltenvk-dir="$PREFIX" -Dvulkan-loader-rpath=@loader_path \
  -Dvideo-codecs= -Dbuild-tests=false -Dlibunwind=disabled -Dxmlconfig=disabled \
  ${CROSS[@]+"${CROSS[@]}"} "$@"
ninja -C "$B"
ninja -C "$B" install

# --- make relocatable: absolute install names -> @rpath, then re-sign ---
rm -rf "$PREFIX/lib/pkgconfig"
cd "$PREFIX/lib"
for f in libEGL.1.dylib libGLESv2.2.dylib libgallium-*.dylib; do
  [ -f "$f" ] && [ ! -L "$f" ] || continue
  install_name_tool -id "@rpath/$f" "$f"
  while read -r dep; do
    case "$dep" in "$PREFIX"/lib/*) install_name_tool -change "$dep" "@rpath/$(basename "$dep")" "$f";; esac
  done < <(otool -L "$f" | tail -n +2 | awk '{print $1}')
  # make sure siblings are found when loaded from this directory
  otool -l "$f" | grep -A2 LC_RPATH | grep -q '@loader_path' || install_name_tool -add_rpath @loader_path "$f"
  /usr/bin/codesign --force -s - "$f"
done
"$SCRIPTS_DIR/verify_isolated.sh" "$PREFIX"
