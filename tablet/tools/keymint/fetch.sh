#!/bin/bash
# Fetch the pinned AOSP sources of tools/keymint/sources.txt. Git checks every object against the revision hash.
# Usage: fetch.sh SRC_DIR
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); SRC=${1:?usage: fetch.sh SRC_DIR}; mkdir -p "$SRC"
grep -v '^#' "$H/sources.txt" | while read -r name rev url dirs; do
    d=$SRC/$name
    if [ "$(git -C "$d" rev-parse HEAD 2>/dev/null || true)" = "$rev" ]; then
        [ -z "$(git -C "$d" status --porcelain)" ] || { echo "$d has changed or added files" >&2; exit 1; }
        continue
    fi
    git init -q "$d"
    git -C "$d" remote add origin "$url" 2>/dev/null || git -C "$d" remote set-url origin "$url"
    # shellcheck disable=SC2086
    [ "$dirs" = . ] || git -C "$d" sparse-checkout set $dirs
    git -C "$d" fetch -q --depth 1 origin "$rev"
    git -C "$d" checkout -q "$rev"
    echo "$name $rev"
done
