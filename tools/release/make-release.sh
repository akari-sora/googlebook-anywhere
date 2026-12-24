#!/usr/bin/env bash
# Make the installer release archive from a commit: what a user needs to run install/install.sh (no disk/firmware images, no
# third-party files, no research notes, no developer harness). usage: tools/release/make-release.sh <version> [commit]
# The version must look like v1.2.3. An existing archive of that version is never overwritten; the archive and its
# checksum are built and checked in a temporary directory and moved into out/release/ only when every check passed.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"

set_release_paths() {
    local readme=$1 f
    RELEASE_PATHS=(README.md)
    if grep -qF '](README.zh-TW.md)' <<< "$readme"; then
        RELEASE_PATHS+=(README.zh-TW.md README.en.md)
    fi
    for f in README.zh-CN.md README.ja.md; do
        if grep -qF "]($f)" <<< "$readme"; then RELEASE_PATHS+=("$f"); fi
    done
    RELEASE_PATHS+=(
        LICENSE base builder install profiles docs
        tests/builder tests/install tests/stick tests/probe tests/report tests/update
        tools/mesa tools/minigbm/NOTICES.txt tools/release/png-ok.py tools/release/published-images.sha256
        devices/rog-ally/step2/patch-adler-step2.py devices/rog-ally/step2/adler-manifest-step2.json
        devices/rog-ally/step3/patch-init-scalar.py devices/rog-ally/step4/patch-linker-scalar.py
    )
}

if [ "${1:-}" = --list-worktree-paths ]; then
    [ "$#" = 1 ] || { echo "usage: tools/release/make-release.sh --list-worktree-paths"; exit 2; }
    [ -f "$ROOT/README.md" ] || { echo "release path missing: README.md"; exit 1; }
    set_release_paths "$(< "$ROOT/README.md")"
    [ ! -f "$ROOT/VERSION" ] || RELEASE_PATHS+=(VERSION)
    printf '%s\n' "${RELEASE_PATHS[@]}"
    exit 0
fi

V=${1:?version, e.g. v0.1.0}; C=${2:-HEAD}
[[ "$V" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "version must look like v1.2.3: $V"; exit 2; }
SHA=$(git -C "$ROOT" rev-parse --verify --quiet "$C^{commit}") || { echo "not a commit: $C"; exit 2; }
TARGET_README=$(git -C "$ROOT" show "${SHA}:README.md") || { echo "release path missing from $C: README.md"; exit 1; }
set_release_paths "$TARGET_README"
if IN_TREE=$(git -C "$ROOT" show "${SHA}:VERSION" 2> /dev/null); then        # commits before v0.3.6 have none
    [ "$IN_TREE" = "${V#v}" ] || { echo "VERSION in $C says $IN_TREE, not ${V#v}: images of this release would carry the wrong number"; exit 2; }
    RELEASE_PATHS+=(VERSION)
fi
for f in "${RELEASE_PATHS[@]}"; do
    git -C "$ROOT" cat-file -e "${SHA}:$f" 2> /dev/null \
        || { echo "release path missing from $C: $f"; exit 1; }
done
OUT=${GBOS_RELEASE_OUT:-$ROOT/out/release}; mkdir -p "$OUT"
N="googlebook-anywhere-$V"
for f in "$OUT/$N.tar.gz" "$OUT/$N.tar.gz.sha256"; do
    [ ! -e "$f" ] || { echo "refusing to overwrite $f (remove it first if you really mean to rebuild $V)"; exit 1; }
done
TMP=$(mktemp -d "$OUT/.release-tmp.XXXXXX")
trap 'rm -rf "$TMP"' EXIT
git -C "$ROOT" diff --quiet "$SHA" -- || echo "note: the working tree differs from $C; the archive is made from $SHA"
git -C "$ROOT" archive --format=tar --prefix="$N/" "$SHA" -- "${RELEASE_PATHS[@]}" \
    | gzip -n -9 > "$TMP/$N.tar.gz"

# content checks: only regular files and directories, nothing that looks like a disk image or a binary; the only binary
# files allowed are plain screenshot PNGs in docs/images (tools/release/png-ok.py: no text/EXIF chunks, no hidden data)
tar -tvzf "$TMP/$N.tar.gz" > "$TMP/list"
if grep -vE '^[-d]' "$TMP/list" > /dev/null; then echo "refusing: the archive contains a link or special file"; exit 1; fi
tar -tzf "$TMP/$N.tar.gz" > "$TMP/names"
if grep -E '\.(img|bin|zip|pem|apex|ko)$' "$TMP/names"; then echo "refusing: binary-looking file in the archive"; exit 1; fi
mkdir "$TMP/x"; tar -C "$TMP/x" -xzf "$TMP/$N.tar.gz"
while IFS= read -r -d '' f; do
    case "${f#"$TMP/x/$N/"}" in
        docs/images/*|*.[pP][nN][gG])
            why=$(python3 "$ROOT/tools/release/png-ok.py" --pinned "$TMP/x/$N/tools/release/published-images.sha256" --as "${f#"$TMP/x/$N/"}" "$f") \
                || { echo "refusing: ${f#"$TMP/x/"}: ${why#*: }"; exit 1; }
            case "${f#"$TMP/x/$N/"}" in
                docs/images/*/*) echo "refusing: ${f#"$TMP/x/"}: only docs/images/*.png screenshots are allowed"; exit 1 ;;
                docs/images/*.png) ;;
                *) echo "refusing: ${f#"$TMP/x/"}: only docs/images/*.png screenshots are allowed"; exit 1 ;;
            esac ;;
        *)
            if ! LC_ALL=C tr -d '\000' < "$f" | cmp -s - "$f"; then
                echo "refusing: binary file in the archive: ${f#"$TMP/x/"}"; exit 1
            fi ;;
    esac
done < <(find "$TMP/x" -type f -print0)

if command -v sha256sum > /dev/null; then ( cd "$TMP" && sha256sum "$N.tar.gz" > "$N.tar.gz.sha256" )
else ( cd "$TMP" && shasum -a 256 "$N.tar.gz" > "$N.tar.gz.sha256" ); fi

for f in "$N.tar.gz" "$N.tar.gz.sha256"; do
    [ ! -e "$OUT/$f" ] || { echo "refusing to overwrite $OUT/$f"; exit 1; }
done
mv "$TMP/$N.tar.gz" "$OUT/$N.tar.gz"
mv "$TMP/$N.tar.gz.sha256" "$OUT/$N.tar.gz.sha256"
echo "$OUT/$N.tar.gz ($(wc -c < "$OUT/$N.tar.gz" | tr -d ' ') bytes, $(wc -l < "$TMP/names" | tr -d ' ') entries, from $SHA)"
cat "$OUT/$N.tar.gz.sha256"
