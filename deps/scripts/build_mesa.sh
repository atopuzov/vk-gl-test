#!/bin/bash
# Usage: [KOSMICKRISP=1] build_mesa.sh <arm64|x86_64> [extra meson args...]
# Builds Mesa (Zink GL-on-Vulkan, EGL surfaceless) into deps/prebuilt/<arch>.
# KOSMICKRISP=1 (arm64 only) also builds the KosmicKrisp Vulkan-on-Metal driver; this needs the host
# LLVM toolchain (build_host_llvm.sh) for mesa_clc, which is a build tool and is not linked into the output.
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
VKDRV=""; LLVMOPT=(-Dllvm=disabled); KKOPT=()
if [ "${KOSMICKRISP:-0}" = 1 ]; then
  [ "$ARCH" = arm64 ] || { echo "KosmicKrisp is arm64 only" >&2; exit 2; }
  "$SCRIPTS_DIR/build_host_llvm.sh"
  H="$DEPS_ROOT/work/host"
  export LLVM_CONFIG="$H/bin/llvm-config"
  export PKG_CONFIG_LIBDIR="$H/lib/pkgconfig:$H/share/pkgconfig"
  VKDRV=kosmickrisp
  LLVMOPT=(-Dllvm=enabled -Dshared-llvm=disabled -Ddraw-use-llvm=false)
  KKOPT=(-Dmesa-clc=enabled -Dprecomp-compiler=enabled -Dzstd=disabled -Dcpp_rtti=false)
fi
meson setup "$B" "$SRC_DIR/mesa" --prefix="$PREFIX" --buildtype=release \
  -Dgallium-drivers=zink -Dvulkan-drivers=$VKDRV ${LLVMOPT[@]} ${KKOPT[@]+"${KKOPT[@]}"} -Dvulkan-icd-dir=etc/vulkan/icd.d -Dplatforms=macos \
  -Degl=enabled -Dglx=disabled -Dgbm=disabled -Dgles1=disabled -Dgles2=enabled \
  -Dmoltenvk-dir="$PREFIX" -Dvulkan-loader-rpath=@loader_path \
  -Dvideo-codecs= -Dbuild-tests=false -Dlibunwind=disabled -Dxmlconfig=disabled \
  ${CROSS[@]+"${CROSS[@]}"} "$@"
ninja -C "$B"
ninja -C "$B" install

# --- make relocatable: absolute install names -> @rpath, then re-sign ---
rm -rf "$PREFIX/lib/pkgconfig"
cd "$PREFIX/lib"
for f in libEGL.1.dylib libGLESv2.2.dylib libgallium-*.dylib libvulkan_kosmickrisp*.dylib; do
  [ -f "$f" ] && [ ! -L "$f" ] || continue
  install_name_tool -id "@rpath/$f" "$f"
  while read -r dep; do
    case "$dep" in "$PREFIX"/lib/*) install_name_tool -change "$dep" "@rpath/$(basename "$dep")" "$f";; esac
  done < <(otool -L "$f" | tail -n +2 | awk '{print $1}')
  # make sure siblings are found when loaded from this directory
  otool -l "$f" | grep -A2 LC_RPATH | grep -q '@loader_path' || install_name_tool -add_rpath @loader_path "$f"
  /usr/bin/codesign --force -s - "$f"
done
for j in "$PREFIX"/etc/vulkan/icd.d/*kosmickrisp*.json; do
  [ -f "$j" ] || continue
  lib="$(basename "$(sed -n 's/.*"library_path"[^"]*"\([^"]*\)".*/\1/p' "$j")")"
  sed -i '' "s|\"library_path\": *\"[^\"]*\"|\"library_path\": \"../../../lib/$lib\"|" "$j"
done
"$SCRIPTS_DIR/verify_isolated.sh" "$PREFIX"
