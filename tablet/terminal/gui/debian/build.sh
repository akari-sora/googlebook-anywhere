#!/bin/sh
# Build rh-display inside the Terminal's Debian (gcc and the wayland/xkbcommon
# headers come from apt). usage: build.sh [OUTDIR]   (default /usr/local/bin)
set -e
S=$(cd "$(dirname "$0")" && pwd)
O=${1:-/usr/local/bin}
need="gcc libc6-dev pkg-config libwayland-dev libxkbcommon-dev wayland-protocols"
missing=
for p in $need; do dpkg -s "$p" >/dev/null 2>&1 || missing="$missing $p"; done
if [ -n "$missing" ]; then
    apt-get update -q
    DEBIAN_FRONTEND=noninteractive apt-get install -y -q --no-install-recommends $missing
fi
W=$(mktemp -d)
XS=$(pkg-config --variable=pkgdatadir wayland-protocols)/stable/xdg-shell/xdg-shell.xml
wayland-scanner server-header "$XS" "$W/xdg-shell-server-protocol.h"
wayland-scanner private-code "$XS" "$W/xdg-shell-protocol.c"
gcc -O2 -g -fno-omit-frame-pointer -rdynamic -Wall -Wextra -I"$W" -o "$O/rh-display" "$S/rh-display.c" "$W/xdg-shell-protocol.c" \
    $(pkg-config --cflags --libs wayland-server xkbcommon)
rm -rf "$W"
ls -la "$O/rh-display"
