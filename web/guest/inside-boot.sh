#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# inside-boot.sh OUT: guest/ -> our boot image (an erofs). Runs inside the build container: use ../build.sh. The same
# sources and tools give the same bytes: fixed times and a fixed file-system UUID.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); out=$1; t=$(mktemp -d)
cp -R "$here/add" "$t/add"
b=$t/add/usr/lib/gbos
for x in "gbos-init.c:$t/gbos-init" "gbos-bpfmap.c:$b/bpfmap" "gbos-pin.c:$b/pin" "gbos-postfs.c:$b/postfs"; do
	zig cc -target aarch64-linux-musl -static -Os -s -Wall -o "${x#*:}" "$here/${x%%:*}"
done
python3 -I "$here/mkboot.py" "$t/gbos-init" "$t/add" "$t/boot.tar"
mkfs.erofs --quiet --tar=f -L kwroot -T 1782000000 -U 67626f73-7765-4200-8000-000000000001 -zlz4 "$t/boot.erofs" "$t/boot.tar"
mv "$t/boot.erofs" "$out"
