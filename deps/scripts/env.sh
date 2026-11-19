# Source this file to get a sanitized build environment.
# Libraries must come only from our own prefix; host *tools* (cmake, ninja, meson)
# are resolved up front, then Homebrew/MacPorts are kept off PATH.

DEPS_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")/.." && pwd)"
REPO_ROOT="$(cd "$DEPS_ROOT/.." && pwd)"

# Resolve host tools before sanitizing PATH; expose them via a private bin dir.
TOOLS_BIN="$DEPS_ROOT/work/tools-bin"
mkdir -p "$TOOLS_BIN"
# Remember the caller's original PATH once, so re-sourcing in a sanitized shell is idempotent.
export DEPS_ORIG_PATH="${DEPS_ORIG_PATH:-$PATH}"
for t in cmake ninja meson git python3 pkgconf; do
  p="$(PATH="$DEPS_ORIG_PATH" command -v "$t" 2>/dev/null || true)"
  # never link a tool to itself (or to our own tools-bin)
  case "$p" in "$TOOLS_BIN"/*|"") continue;; esac
  ln -sf "$p" "$TOOLS_BIN/$t"
done
[ -e "$TOOLS_BIN/pkgconf" ] && ln -sf pkgconf "$TOOLS_BIN/pkg-config"

export PATH="$DEPS_ROOT/work/tools/bin:$TOOLS_BIN:/usr/bin:/bin:/usr/sbin:/sbin"
export PKG_CONFIG_LIBDIR="$DEPS_ROOT/work/pkgconfig-empty"
mkdir -p "$PKG_CONFIG_LIBDIR"
unset PKG_CONFIG_PATH CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH LIBRARY_PATH \
      DYLD_LIBRARY_PATH DYLD_FALLBACK_LIBRARY_PATH DYLD_FRAMEWORK_PATH \
      CMAKE_PREFIX_PATH CMAKE_INCLUDE_PATH CMAKE_LIBRARY_PATH SDKROOT
export SDKROOT="$(/usr/bin/xcrun --show-sdk-path)"
unset HOMEBREW_PREFIX HOMEBREW_CELLAR HOMEBREW_REPOSITORY INFOPATH FPATH MANPATH
