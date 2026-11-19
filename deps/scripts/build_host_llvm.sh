#!/bin/bash
# Builds the host-only toolchain needed by Mesa's mesa_clc / kk_clc (LLVM+clang, SPIRV-LLVM-Translator,
# SPIRV-Headers, SPIRV-Tools) into deps/work/host. These are build tools only; they are never
# linked into deps/prebuilt.
source "$(dirname "$0")/common.sh"
H="$DEPS_ROOT/work/host"
if [ -x "$H/bin/llvm-spirv" ] && [ -f "$H/lib/pkgconfig/SPIRV-Tools.pc" ]; then echo "host llvm toolchain already built"; exit 0; fi
fetch_src llvm-project "$LLVM_URL" "$LLVM_TAG" "$LLVM_COMMIT"
fetch_src SPIRV-LLVM-Translator "$SPIRV_LLVM_TRANSLATOR_URL" "$SPIRV_LLVM_TRANSLATOR_TAG" "$SPIRV_LLVM_TRANSLATOR_COMMIT"
fetch_src SPIRV-Tools "$SPIRV_TOOLS_URL" "$SPIRV_TOOLS_TAG" "$SPIRV_TOOLS_COMMIT"
fetch_src SPIRV-Headers "$SPIRV_HEADERS_URL" "$SPIRV_HEADERS_TAG" "$SPIRV_HEADERS_COMMIT"
COMMON=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$H"
  -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOSX_DEPLOYMENT_TARGET"
  -DCMAKE_IGNORE_PREFIX_PATH="/opt/homebrew;/usr/local;/opt/local")
B="$DEPS_ROOT/work/build"

# SPIRV-Headers are used from source by SPIRV-Tools; they are deliberately not installed into the
# shared prefix, where they would shadow the older revision the translator needs.

# SPIRV-Tools (static)
cmake -S "$SRC_DIR/SPIRV-Tools" -B "$B/host-spirv-tools" "${COMMON[@]}" \
  -DSPIRV-Headers_SOURCE_DIR="$SRC_DIR/SPIRV-Headers" -DSPIRV_SKIP_TESTS=ON \
  -DSPIRV_WERROR=OFF -DBUILD_SHARED_LIBS=OFF
cmake --build "$B/host-spirv-tools"
cmake --install "$B/host-spirv-tools"

# LLVM + clang (static, native target only)
cmake -S "$SRC_DIR/llvm-project/llvm" -B "$B/host-llvm" "${COMMON[@]}" \
  -DLLVM_ENABLE_PROJECTS=clang -DLLVM_TARGETS_TO_BUILD=AArch64 \
  -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF \
  -DCLANG_INCLUDE_TESTS=OFF -DLLVM_ENABLE_ASSERTIONS=OFF \
  -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_TERMINFO=OFF \
  -DLLVM_BUILD_LLVM_DYLIB=OFF -DLLVM_LINK_LLVM_DYLIB=OFF -DCLANG_LINK_CLANG_DYLIB=OFF \
  -DCLANG_ENABLE_ARCMT=OFF -DCLANG_ENABLE_STATIC_ANALYZER=OFF
cmake --build "$B/host-llvm"
cmake --install "$B/host-llvm"

# SPIRV-LLVM-Translator (against the LLVM above). It needs the SPIRV-Headers revision it pins itself,
# which differs from the one used for SPIRV-Tools, so use a separate checkout of that commit.
TH_COMMIT="$(tr -d '[:space:]' < "$SRC_DIR/SPIRV-LLVM-Translator/spirv-headers-tag.conf")"
TH="$SRC_DIR/SPIRV-Headers-translator"
if [ ! -d "$TH/.git" ]; then
  git init -q "$TH"; git -C "$TH" remote add origin "$SPIRV_HEADERS_URL"
  git -C "$TH" fetch -q --depth 1 origin "$TH_COMMIT"; git -C "$TH" checkout -q FETCH_HEAD
fi
[ "$(git -C "$TH" rev-parse HEAD)" = "$TH_COMMIT" ] || { echo "SPIRV-Headers (translator) at wrong commit" >&2; exit 1; }
cmake -S "$SRC_DIR/SPIRV-LLVM-Translator" -B "$B/host-spirv-llvm" "${COMMON[@]}" \
  -DLLVM_DIR="$H/lib/cmake/llvm" -DLLVM_EXTERNAL_SPIRV_HEADERS_SOURCE_DIR="$TH" \
  -DLLVM_SPIRV_INCLUDE_TESTS=OFF -DBUILD_SHARED_LIBS=OFF
cmake --build "$B/host-spirv-llvm"
cmake --install "$B/host-spirv-llvm"
