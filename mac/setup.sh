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
# A second run goes on where the first one stopped. After a `git pull` it builds again what changed, and what is made from that.
# Your own disk (gbos-vm/work/image) is made once and never replaced.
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
		-h|--help) sed -n '4,16p' "${BASH_SOURCE[0]}"; exit 0 ;;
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
C=$R/gbos-vm W=$R/gbos-vm/work L=$R/log S=$R/.googlebook-mac                    # $S: the stamps. Only we use this name
# Below, gbos-vm is fetched into $C and overwritten. So never into a folder that somebody else filled.
[ -d "$S" ] || [ -z "$(find "$R/" -mindepth 1 -maxdepth 1 ! -name .DS_Store 2>/dev/null | head -1)" ] || die "$R has other files in it. Choose a new or empty folder with GBOS_MAC_ROOT"
CLT=/Library/Developer/CommandLineTools
MACOS=14.0                                       # what our programs are built for

# --- what each stage is made of. Its stamp holds the hash of this, so a stage runs again when a file, a row of inputs.tsv, its own
# function in here or a stage before it has changed.
files() { shasum -a 256 "$@"; }              # of mac/: key goes there first
rows() { awk -F'\t' -v kind="$1" -v name="${2:-}" '$1 == kind && (name == "" || $2 == name) { print; n++ } END { exit !n }' "$HERE/inputs.tsv"; }
after() { (cd "$S" && cat "$@"); }           # the stamps of stages that have just been looked at
inputs() {
	case $1 in
		toolchain)  files build/toolchain.sh && rows toolchain ;;
		checkout)   files patches/gbos-vm-build.patch && rows git gbos-vm ;;
		# Not the tool chain: carve.py compares every partition with Google's own hash, whatever Python runs it, and this is 7.9 GB.
		carve)      files disk/carve.py disk/recovery_stream.py disk/official_range.py && rows recovery ;;
		sources)    files build/fetch-sources.sh && rows source ;;
		tools)      echo "$MACOS" && files build/build-tools.sh build/python.lock && after toolchain sources ;;
		utm)        rows source UTM-5.0.9-2.dmg ;;
		cuttlefish) files build/fetch-cuttlefish.sh && rows cuttlefish && after toolchain checkout tools ;;
		host)       files build/host.sh host/* patches/virglrenderer-*.patch patches/cocoaspice-*.patch && rows git && after toolchain checkout sources tools utm ;;
		guest)      files build/guest.sh patches/mesa-*.patch && after toolchain checkout sources tools ;;
		vendor)     files disk/*.py && rows built vendor.erofs && after toolchain checkout carve tools cuttlefish guest ;;
		disk)       rows built && after vendor ;;
	esac
}
key() { local made; made=$(cd "$HERE" && declare -f "stage_$1" && inputs "$1") || { echo "setup.sh: cannot tell what $1 is made of" >&2; return 1; }; shasum -a 256 <<< "$made" | cut -d' ' -f1; }
fresh() { [ "$(cat "$S/$1" 2>/dev/null)" = "$2" ]; }
clean() { # what a stage made from other inputs: the build scripts skip what is there already. Downloads stay, they are checked by hash
	case $1 in
		toolchain)  rm -rf "$R/toolchain" ;;
		checkout)   [ ! -d "$C" ] || find "$C" -mindepth 1 -maxdepth 1 ! -name work -exec rm -rf {} + ;;
		sources)    rm -rf "$W/src" ;;
		tools)      rm -rf "$W/env" "$W/tools" "$W/build" ;;
		cuttlefish) rm -rf "$W/cuttlefish" ;;
		host)       rm -rf "$W/host" "$W/pkgconfig" "$W"/build/{libepoxy,virglrenderer} "$W"/src/{libepoxy,virglrenderer,CocoaSpice} ;;
		guest)      rm -rf "$W/guest" "$W"/build/mesa-{gles,venus} "$W/src/mesa-26.2.4-venus" ;;
		vendor)     rm -rf "$W/ota-probe" ;;
	esac                                                   # carve, utm, vendor and disk begin by deleting what they made
}
# --- say everything that is missing at once. Looked up by path: calling /usr/bin/clang on a new Mac opens an install dialog
missing=()
room() { # 35 GB, and what a run before has put there counts; not your own disk, which no stage uses
	local free have; free=$(df -g "$near" | awk 'NR == 2 { print $4 }'); [ "$free" -lt 35 ] || return 0
	have=$(du -sg -I image "$R/" 2>/dev/null | awk '{ print $1 }') || true; [ $((free + ${have:-0})) -ge 35 ]
}
[ "$(uname -s)-$(uname -m)" = Darwin-arm64 ] || missing+=("a Mac with Apple silicon")
[ "$(sw_vers -productVersion 2>/dev/null | cut -d. -f1)" -ge 14 ] 2>/dev/null || missing+=("macOS 14 or later")
[ -x "$CLT/usr/bin/clang" ] || missing+=("Apple's Command Line Tools (xcode-select --install)")
[ -f "$S/disk" ] || room || missing+=("35 GB of free disk space for $R")
[ ${#missing[@]} = 0 ] || { echo "setup.sh: missing:" >&2; printf '  %s\n' "${missing[@]}" >&2; exit 2; }
[ "$CHECK" = 0 ] || { echo "This Mac has what the build needs."; exit 0; }

# --- the stages
stage_toolchain() { bash "$HERE/build/toolchain.sh"; }
stage_checkout() {
	[ -d "$C/.git" ] || { git init -q "$C"; git -C "$C" remote add origin https://github.com/skylartaylor/gbos-vm.git; }
	git -C "$C" fetch -q --depth 1 origin "$(row gbos-vm 5 | cut -d' ' -f2)"; git -C "$C" checkout -q --force FETCH_HEAD
	[ "$(git -C "$C" archive HEAD | shasum -a 256 | cut -d' ' -f1)" = "$(row gbos-vm 3)" ] || { echo "gbos-vm is not the version this was made for" >&2; return 1; }
	git -C "$C" apply "$HERE/patches/gbos-vm-build.patch"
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
stage_host()       { cp "$HERE"/host/* "$C/host/"; (cd "$C" && bash "$HERE/build/host.sh"); }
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
	{ row kernel.Image 3; row initrd.img 3; row cmdline.txt 3; "$GB_PYTHON" -I "$W/vendor-hash.py" "$W"; } > "$S/disk.is"      # what the note at the end compares
}

carve_key=$(key carve)
fresh carve "$carve_key" || [ -n "$RECOVERY" ] || [ "$DOWNLOAD" = 1 ] || die "choose --recovery FILE or --download-recovery (see --help)"

[ ! -L "$W/image" ] || [ -e "$W/image" ] || die "your virtual disk is a link to $(readlink "$W/image"), and nothing is there. Connect that disk first"

mkdir -p "$L" "$S" "$R/downloads"
export GB_HVF_ROOT=$R GBOS_JOBS=${GBOS_JOBS:-8} MACOSX_DEPLOYMENT_TARGET=$MACOS   # without it, a program needs the macOS of the Mac that built it
in_use() { [ -f "$W/image/googlebook.raw" ] && /usr/sbin/lsof -w -t -- "$W/image/googlebook.raw" > /dev/null; }
run() { # NAME: unless its stamp fits; with its log
	local n=$1 k t0 rc; t0=$(date +%s)
	k=$(key "$n"); ! fresh "$n" "$k" || return 0
	! in_use || { echo "setup.sh: the virtual machine is on or paused (a closed window only pauses it). Shut it down first: Shut Down and Quit" >&2; return 1; }
	rm -f "$S/$n"
	fresh "$n.begun" "$k" || { clean "$n"; echo "$k" > "$S/$n.begun"; }     # the same inputs as a run that broke off: go on there
	# Not `stage || rc=$?`: bash ignores `set -e` in there, and a failed hash check would not stop the stage.
	set +e; (set -e; "stage_$n") > "$L/$n.log" 2>&1; rc=$?; set -e
	[ $rc = 0 ] || { echo "== $n failed, the end of $L/$n.log:" >&2; tail -15 "$L/$n.log" >&2
		[ "$n" != host ] || [ ! -e "$W/image" ] || echo "The app before this one is gone until this works. Your virtual disk is untouched." >&2; return $rc; }
	mv "$S/$n.begun" "$S/$n"; echo "== $n: $(( $(date +%s) - t0 )) s"; grep '^NOTE' "$L/$n.log" || true
}
started=$(date +%s)
echo "This downloads Android tools under Google's SDK licence agreement: https://developer.android.com/studio/terms"
echo "Google's terms for the recovery image are on its download page: https://developers.google.com/googlebook"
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
	cp -c "$W"/image-new/{kernel.Image,initrd.img,cmdline.txt,googlebook.raw} "$W/image.part/"; chmod 600 "$W"/image.part/*; cp "$S/disk.is" "$S/your-disk.is"; mv "$W/image.part" "$W/image"
}
cmp -s "$S/disk.is" "$S/your-disk.is" || printf '%s\n' "NOTE your virtual disk is from an earlier version, and so is the Android side in it; the app is new. The disk stays as it is." \
	"     For the new Android side, shut the machine down, delete $W/image and run setup.sh again. That erases everything you did in Android."
echo "== done in $(( $(date +%s) - started )) s. Start it, now and later, with a double-click on the app or with:"
echo "open \"$W/host/Googlebook VM.app\""
