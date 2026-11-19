#!/bin/bash
# Regenerates third_party/glad (GLAD2 loader for OpenGL core 4.1) from the specs bundled with the pinned
# glad2 release (--reproducible: no download). The output is committed; this script is only needed to
# change the API level or extension list. Needs the local venv (see README).
source "$(dirname "$0")/common.sh"
GLAD_VERSION=2.0.8
VENV="$DEPS_ROOT/venv"
[ -x "$VENV/bin/glad" ] || { python3 -m venv "$VENV"; }
"$VENV/bin/pip" install -q "glad2==$GLAD_VERSION"
OUT="$REPO_ROOT/third_party/glad"
rm -rf "$OUT"
"$VENV/bin/glad" --api "gl:core=4.1" --extensions GL_KHR_debug --reproducible --quiet \
  --out-path "$OUT" c --alias
echo "generated $OUT with glad2 $GLAD_VERSION"
