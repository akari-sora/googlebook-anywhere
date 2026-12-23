#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# Googlebook OS in a virtual machine on a Mac with Apple silicon: builds everything on this Mac, from Google's official recovery file.
#
# usage: mac/setup.sh --recovery FILE | --download-recovery | --check
#   --recovery FILE       your copy of Google's recovery.zip, build 17068098. It is read once and not changed
#   --download-recovery   read the same file from dl.google.com instead (7.9 GB). Only the parts that are needed are stored
#   --check               say what is missing on this Mac; downloads nothing
# Environment:
#   GBOS_MAC_ROOT=DIR     where everything is built and kept, default ~/googlebook-mac: a folder that is new or empty, or one that
#                         setup.sh made before. Its path has at most 43 bytes. No Homebrew, no sudo
#   GBOS_JOBS=N           compile jobs, default 8
# A second run goes on where the first one stopped. Your own disk (gbos-vm/work/image) is made once and never replaced.
set -euo pipefail
umask 022
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
die() { echo "setup.sh: $*" >&2; exit 2; }
RECOVERY='' DOWNLOAD=0 CHECK=0
while [ $# -gt 0 ]; do
	case $1 in
		--recovery) [ $# -ge 2 ] && [ -f "$2" ] || die "--recovery: not a file: ${2:-}"; RECOVERY=$(cd "$(dirname "$2")" && pwd)/$(basename "$2"); shift 2 ;;
		--download-recovery) DOWNLOAD=1; shift ;;
		--check) CHECK=1; shift ;;
		-h|--help) sed -n '4,15p' "${BASH_SOURCE[0]}"; exit 0 ;;
		*) die "unknown argument $1 (see --help)" ;;
	esac
done
row() { awk -F'\t' -v n="$1" -v c="$2" '$2 == n { print $c }' "$HERE/inputs.tsv"; }
[ -z "$RECOVERY" ] || [ "$DOWNLOAD" = 0 ] || die "--recovery and --download-recovery exclude each other"
[ -z "$RECOVERY" ] || [ "$(stat -f %z "$RECOVERY")" = "$(row recovery.zip 4)" ] || die "$RECOVERY is not the recovery.zip of build 17068098: its size is not $(row recovery.zip 4) bytes"

R=${GBOS_MAC_ROOT:-$HOME/googlebook-mac}
case $R in /*) ;; *) R=$PWD/$R ;; esac
case $R in *[[:space:]]*) die "the path of GBOS_MAC_ROOT must not contain a space: $R" ;; esac
near=$R; while [ ! -d "$near" ]; do near=$(dirname "$near"); done
real=$(cd "$near" && pwd -P)${R#"$near"}          # gbos-run sees the path without symbolic links
# The app talks to the machine over files in work/logs/desktop-DATE-TIME-wait/, and macOS allows 103 bytes for the path of such a file.
[ "$(printf %s "$real" | wc -c)" -le 43 ] || die "the path is too long, choose a shorter GBOS_MAC_ROOT (43 bytes at most): $real"
C=$R/gbos-vm W=$R/gbos-vm/work L=$R/log S=$R/.stamps
# Below, gbos-vm is fetched into $C and overwritten. So never into a folder that somebody else filled.
[ -d "$S" ] || [ -z "$(find "$R/" -mindepth 1 -maxdepth 1 ! -name .DS_Store 2>/dev/null | head -1)" ] || die "$R has other files in it. Choose a new or empty folder with GBOS_MAC_ROOT"
CLT=/Library/Developer/CommandLineTools
# --- say everything that is missing at once. Looked up by path: calling /usr/bin/clang on a new Mac opens an install dialog
missing=()
[ "$(uname -s)-$(uname -m)" = Darwin-arm64 ] || missing+=("a Mac with Apple silicon")
[ "$(sw_vers -productVersion 2>/dev/null | cut -d. -f1)" -ge 14 ] 2>/dev/null || missing+=("macOS 14 or later")
[ -x "$CLT/usr/bin/clang" ] || missing+=("Apple's Command Line Tools (xcode-select --install)")
[ -f "$S/disk" ] || [ "$(df -g "$near" | awk 'NR == 2 { print $4 }')" -ge 35 ] || missing+=("35 GB of free disk space for $R")
[ ${#missing[@]} = 0 ] || { echo "setup.sh: missing:" >&2; printf '  %s\n' "${missing[@]}" >&2; exit 2; }
[ "$CHECK" = 0 ] || { echo "This Mac has what the build needs."; exit 0; }
[ -f "$S/carve" ] || [ -n "$RECOVERY" ] || [ "$DOWNLOAD" = 1 ] || die "choose --recovery FILE or --download-recovery (see --help)"

mkdir -p "$L" "$S" "$R/downloads"
export GB_HVF_ROOT=$R GBOS_JOBS=${GBOS_JOBS:-8} MACOSX_DEPLOYMENT_TARGET=14.0   # without it, a program needs the macOS of the Mac that built it
stage_toolchain() { bash "$HERE/build/toolchain.sh"; }
stage_checkout() {
	[ -d "$C/.git" ] || { git init -q "$C"; git -C "$C" remote add origin https://github.com/skylartaylor/gbos-vm.git; }
	git -C "$C" fetch -q --depth 1 origin "$(row gbos-vm 5 | cut -d' ' -f2)"; git -C "$C" checkout -q --force FETCH_HEAD
	[ "$(git -C "$C" archive HEAD | shasum -a 256 | cut -d' ' -f1)" = "$(row gbos-vm 3)" ] || { echo "gbos-vm is not the version this was made for" >&2; return 1; }
	git -C "$C" apply "$HERE/patches/gbos-vm-build.patch"
	cp "$HERE"/host/{gbos-run.c,qemu-launcher.c,viewer.m,build_viewer.py} "$C/host/"
}
stage_carve()      { rm -rf "$W/recovery"; mkdir -p "$W"; "$GB_PYTHON" -I "$HERE/disk/carve.py" "$W/recovery" ${RECOVERY:+--zip "$RECOVERY"}; }
stage_sources()    { bash "$HERE/build/fetch-sources.sh"; }
stage_tools()      { bash "$HERE/build/build-tools.sh"; }
stage_cuttlefish() { (cd "$C" && bash "$HERE/build/fetch-cuttlefish.sh"); }
stage_utm() { # the app out of its disk image: the VM uses QEMU's libraries and ROM files from there
	local m=$W/utm-mount; mkdir -p "$m"
	[ -d "$m/UTM.app" ] || hdiutil attach -quiet -nobrowse -readonly -mountpoint "$m" "$W/downloads/UTM-5.0.9-2.dmg"
	codesign --verify --deep --strict "$m/UTM.app"
	rm -rf "$W/UTM-beta"; mkdir "$W/UTM-beta"; cp -R "$m/UTM.app" "$W/UTM-beta/UTM.app"; hdiutil detach -quiet "$m"
}
stage_host()       { (cd "$C" && bash "$HERE/build/host.sh"); }
stage_guest()      { (cd "$C" && bash "$HERE/build/guest.sh"); }
stage_vendor() {
	cp "$HERE"/disk/*.py "$W/"
	(umask 077; mkdir -p "$W/adb-home"; [ -f "$W/adb-home/adbkey" ] || adb keygen "$W/adb-home/adbkey")
	(cd "$C" && "$GB_PYTHON" -I work/unpack-boot.py)
	rm -rf "$W/vendor"; (cd "$C" && umask 077 && "$GB_PYTHON" -I work/make-vendor.py work/vendor)
	[ "$("$GB_PYTHON" -I "$W/vendor-hash.py" "$W")" = "$(row vendor.erofs 3)" ] && echo "vendor.erofs: the same as ours" || echo "NOTE vendor.erofs differs from ours; please report it"
}
stage_disk() {
	rm -rf "$W/image-new"
	(cd "$C" && umask 077 && "$GB_PYTHON" -I work/make-disk.py work/vendor/artifacts/mica/rel8/vendor.erofs work/image-new)
	for f in kernel.Image initrd.img cmdline.txt; do
		[ "$(shasum -a 256 "$W/image-new/$f" | cut -d' ' -f1)" = "$(row $f 3)" ] || { echo "$f is not what it must be" >&2; return 1; }; done
}
run() { # NAME: once per stamp, with its log
	local n=$1 t0 rc; t0=$(date +%s)
	[ ! -f "$S/$n" ] || return 0
	# Not `stage || rc=$?`: bash ignores `set -e` in there, and a failed hash check would not stop the stage.
	set +e; (set -e; "stage_$n") > "$L/$n.log" 2>&1; rc=$?; set -e
	[ $rc = 0 ] || { echo "== $n failed, the end of $L/$n.log:" >&2; tail -15 "$L/$n.log" >&2; return $rc; }
	date +%s > "$S/$n"; echo "== $n: $(( $(date +%s) - t0 )) s"; grep '^NOTE' "$L/$n.log" || true
}
started=$(date +%s)
run toolchain; . "$R/toolchain/env.sh"
# Reading Google's file takes longest, so it goes beside the build, as a process group of its own (set -m): when the build fails or is
# interrupted, the download ends with it.
set -m; run carve & carve=$!; set +m
trap 'kill -- -$carve 2>/dev/null || true' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM; trap 'exit 129' HUP
for n in checkout sources tools utm cuttlefish host guest; do run $n; done
wait $carve; trap - EXIT INT TERM HUP
run vendor; run disk
[ -e "$W/image" ] || { # your disk: under its own name only once it is complete
	rm -rf "$W/image.part"; mkdir -m 700 "$W/image.part"
	cp -c "$W"/image-new/{kernel.Image,initrd.img,cmdline.txt,googlebook.raw} "$W/image.part/"; chmod 600 "$W"/image.part/*; mv "$W/image.part" "$W/image"
}
echo "== done in $(( $(date +%s) - started )) s. Start it, now and later, with a double-click on the app or with:"
echo "open \"$W/host/Googlebook VM.app\""
