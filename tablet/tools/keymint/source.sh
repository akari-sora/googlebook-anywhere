#!/bin/bash
# The corresponding source of the KeyMint binary as one archive (AOSP sources at their revisions, the crates of
# Cargo.lock, these build files), for the release.
# Usage: source.sh SRC_DIR BUILD_OUT_DIR ARCHIVE.tar.gz     (after build.py; CARGO_HOME set)
set -euo pipefail
export COPYFILE_DISABLE=1
H=$(cd "$(dirname "$0")" && pwd); SRC=${1:?}; OUT=$(cd "${2:?}" && pwd); A=${3:?}   # absolute: cargo runs in $OUT/ws
S=$(mktemp -d "$OUT/source.XXXXXX"); mkdir -p "$S/keymint-source/aosp" "$S/keymint-source/build"
grep -v '^#' "$H/sources.txt" | while read -r name _ _ _; do
    mkdir -p "$S/keymint-source/aosp/$name"
    git -C "$SRC/$name" archive HEAD | tar -xf - -C "$S/keymint-source/aosp/$name"
done
cp "$H/sources.txt" "$H/fetch.sh" "$H/build.py" "$H/Cargo.lock" "$H/README.md" "$H/NOTICE" "$H/notices.py" "$S/keymint-source/build/"
(cd "$OUT/ws" && "$CARGO_HOME/bin/cargo" vendor -q --locked "$S/keymint-source/crates" >/dev/null)
WANT=$(grep -c '^source = ' "$H/Cargo.lock"); HAVE=$(find "$S/keymint-source/crates" -mindepth 1 -maxdepth 1 -type d | wc -l | tr -d ' ')
[ "$HAVE" = "$WANT" ] || { echo "source.sh: $HAVE crates vendored, Cargo.lock has $WANT" >&2; exit 1; }
python3 -I - "$S" "$A" <<'PY'
import gzip, os, sys, tarfile
root, out = sys.argv[1:3]
paths = []
for d, dirs, files in os.walk(root):
    paths += [os.path.join(d, n) for n in files + dirs]
def plain(t):
    t.uid = t.gid = t.mtime = 0
    t.uname = t.gname = ''
    t.mode = 0o755 if t.isdir() or t.mode & 0o100 else 0o644
    return t
with open(out, 'wb') as f, gzip.GzipFile('', 'wb', 9, f, mtime=0) as z, tarfile.open(fileobj=z, mode='w', format=tarfile.GNU_FORMAT) as t:
    for p in sorted(paths):
        t.add(p, os.path.relpath(p, root), recursive=False, filter=plain)
PY
shasum -a 256 "$A"
