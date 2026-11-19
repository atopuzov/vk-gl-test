# Shared helpers for dependency build scripts. Source after env.sh.
set -euo pipefail
SCRIPTS_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$SCRIPTS_DIR/env.sh"
source "$DEPS_ROOT/versions.env"
export MACOSX_DEPLOYMENT_TARGET=14.0
SRC_DIR="$DEPS_ROOT/work/src"
mkdir -p "$SRC_DIR"

# fetch_src <name> <url> <tag> <commit>  -> checks out into $SRC_DIR/<name>, verifies commit
fetch_src() {
  local name=$1 url=$2 tag=$3 commit=$4 d="$SRC_DIR/$1"
  if [ ! -d "$d/.git" ]; then
    git clone --quiet --depth 1 --branch "$tag" "$url" "$d"
  fi
  local got; got="$(git -C "$d" rev-parse HEAD)"
  if [ "$got" != "$commit" ]; then
    echo "ERROR: $name at $got, expected $commit" >&2; exit 1
  fi
}

# arch name (arm64|x86_64) validation
check_arch() { case "$1" in arm64|x86_64) ;; *) echo "arch must be arm64|x86_64" >&2; exit 2;; esac; }
prefix_for() { echo "$REPO_ROOT/deps/prebuilt/$1"; }

# apply_patches <src-name>  -> resets tracked files in $SRC_DIR/<name> to the pinned commit,
# then applies deps/patches/<name>/*.patch in order. Idempotent.
apply_patches() {
  local name=$1 d="$SRC_DIR/$1" pdir="$DEPS_ROOT/patches/$1" p
  git -C "$d" checkout --quiet -- .
  [ -d "$pdir" ] || return 0
  for p in "$pdir"/*.patch; do
    [ -f "$p" ] || continue
    git -C "$d" apply --check "$p"
    git -C "$d" apply "$p"
    echo "applied $(basename "$p") to $name"
  done
}
