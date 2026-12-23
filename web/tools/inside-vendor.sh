#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# inside-vendor.sh IN.tar OUT: the tar of tools/vendor-tar.mjs -> the small driver image. Runs inside a container: use ../build.sh.
# Then it unpacks the image and compares every file, owner, mode and link with the tar. That is needed: mkfs.erofs 1.8.6 fills
# small files with zeros when it packs from a tar with -Efragments, reports no error, and fsck.erofs finds nothing wrong.
set -euo pipefail
tar=$1; out=$2; t=$(mktemp -d)
command -v mkfs.erofs >/dev/null || { apt-get -qq update && apt-get -qq install -y erofs-utils >/dev/null; }
mkfs.erofs --quiet --tar=f -T 1795910400 -U 67626f73-7765-4200-8000-000000000002 -zzstd,level=22 -C131072 "$t/small.erofs" "$tar"
mkdir "$t/want" "$t/got"; tar xpf "$tar" -C "$t/want" --no-xattrs; fsck.erofs --extract="$t/got" --preserve "$t/small.erofs" >/dev/null
list() { (cd "$1"; find . -type f -exec sha256sum {} + | LC_ALL=C sort -k2; find . -mindepth 1 -printf '%y %m %U:%G %p %l\n' | LC_ALL=C sort -k4); }
list "$t/want" > "$t/want.txt"; list "$t/got" > "$t/got.txt"
[ "$(find "$t/want" -type f | wc -l)" -gt 0 ] && cmp "$t/want.txt" "$t/got.txt" || { echo "inside-vendor.sh: the image does not hold the files of the tar" >&2; exit 1; }
echo "$(find "$t/got" -type f | wc -l) files, each as in the tar; $(stat -c %s "$t/small.erofs") bytes"; mv "$t/small.erofs" "$out"
