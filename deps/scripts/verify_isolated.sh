#!/bin/bash
# Usage: verify_isolated.sh <path>...
# Fails if any Mach-O under the given paths references Homebrew/MacPorts/usr-local
# libraries or absolute user paths (install names and rpaths).
set -u
BAD='(/opt/homebrew|/usr/local|/opt/local|/Users/)'
fail=0; n=0
while IFS= read -r -d '' f; do
  file -b "$f" | grep -q 'Mach-O' || continue
  n=$((n+1))
  hits="$({ /usr/bin/otool -L "$f" | tail -n +2; /usr/bin/otool -l "$f" | grep -A2 LC_RPATH | grep ' path '; } 2>/dev/null | grep -E "$BAD" || true)"
  if [ -n "$hits" ]; then
    echo "NOT ISOLATED: $f"; echo "$hits" | sed 's/^/    /'; fail=1
  fi
done < <(find "$@" -type f -print0)
echo "checked $n Mach-O file(s)"
[ $fail -eq 0 ] && echo "OK" || { echo "FAILED"; exit 1; }
