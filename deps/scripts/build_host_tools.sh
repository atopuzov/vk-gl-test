#!/bin/bash
# Builds host-only build tools (bison >= 3; macOS ships 2.3) into deps/work/tools.
source "$(dirname "$0")/common.sh"
T="$DEPS_ROOT/work/tools"
if [ -x "$T/bin/bison" ]; then echo "bison already built"; exit 0; fi
D="$DEPS_ROOT/work/dl"; mkdir -p "$D"
tb="$D/$(basename "$BISON_URL")"
[ -f "$tb" ] || curl -fsSL -o "$tb" "$BISON_URL"
echo "$BISON_SHA256  $tb" | shasum -a 256 -c -
rm -rf "$D/bison-src"; mkdir "$D/bison-src"; tar -xf "$tb" -C "$D/bison-src" --strip-components=1
( cd "$D/bison-src" && ./configure --prefix="$T" --disable-nls >/dev/null && make -j"$(sysctl -n hw.ncpu)" >/dev/null && make install >/dev/null )
"$T/bin/bison" --version | head -1
