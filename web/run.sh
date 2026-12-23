#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# Googlebook OS in a browser tab, from your own copy of Google's official recovery file. macOS and Linux, as a normal user.
# It checks the tools, puts every input into a cache directory (each checked by SHA-256, see inputs.tsv), and serves the
# page on 127.0.0.1 only. The recovery file is read by your browser and stays in it; nothing is uploaded. Without a file of
# yours, the page has a button that gets the parts it needs from Google (about 3 of the 7.7 GB).
#
# usage: web/run.sh [--build] [--recovery FILE | --download-recovery] [--port N] [--check]
#   (default)            our kernel, renderer and boot image come prebuilt
#   --build              make those three from source instead (web/build.sh: docker, about 15 GB of disk)
#   --recovery FILE      check that FILE is the recovery file this was tested with, before you choose it in the page
#   --download-recovery  get it from dl.google.com into the cache first (7.7 GB)
#   --port N             default 8498
#   --check              get and check everything, do not start the server
# Environment:
#   GBOS_WEB_ASSETS=DIR      take the prebuilt files from this directory
#   GBOS_WEB_ASSETS_URL=URL  or from here (https)
#   GBOS_WEB_CACHE=DIR       default ~/.cache/googlebook-web (about 1 GB; 9 GB with the recovery file)
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ASSETS_URL=${GBOS_WEB_ASSETS_URL:-}   # no release holds the prebuilt files yet
UNKERNEL=https://github.com/Aditya1404Sal/unkernel.git UNKERNEL_COMMIT=45b9cf64a9f2392c7627f4f3b03ff7a3e3571e25
OURS="android.wasm virgl.mjs virgl.wasm gbos-boot.erofs"
die() { echo "run.sh: $*" >&2; exit 2; }
log() { printf '== %s\n' "$*"; }

BUILD=0 RECOVERY='' DOWNLOAD=0 PORT=8498 CHECK=0
while [ $# -gt 0 ]; do
	case "$1" in
		--build) BUILD=1; shift ;;
		--recovery) [ $# -ge 2 ] && [ -f "$2" ] || die "--recovery: not a file: ${2:-}"; RECOVERY=$2; shift 2 ;;
		--download-recovery) DOWNLOAD=1; shift ;;
		--port) [ $# -ge 2 ] && [[ $2 =~ ^[1-9][0-9]{3,4}$ ]] && [ "$2" -le 65535 ] || die "--port needs a number from 1000 to 65535"; PORT=$2; shift 2 ;;
		--check) CHECK=1; shift ;;
		-h|--help) sed -n '4,18p' "${BASH_SOURCE[0]}"; exit 0 ;;
		*) die "unknown argument $1 (see --help)" ;;
	esac
done
[ -z "$RECOVERY" ] || [ "$DOWNLOAD" = 0 ] || die "--recovery and --download-recovery exclude each other"

# --- tools: say everything that is missing at once
missing=()
for c in curl git node; do "$c" --version >/dev/null 2>&1 || missing+=("$c"); done # run it: a new Mac has a /usr/bin/git that only offers to install git
command -v sha256sum >/dev/null || command -v shasum >/dev/null || missing+=(sha256sum)
[ "$BUILD" = 0 ] || command -v docker >/dev/null || missing+=(docker)
if [ ${#missing[@]} -gt 0 ]; then
	echo "run.sh: missing: ${missing[*]}" >&2
	echo "  macOS:         xcode-select --install (git); brew install node" >&2
	echo "  Debian/Ubuntu: sudo apt install curl git; Node.js 24 or later from https://nodejs.org/en/download" >&2
	[ "$BUILD" = 0 ] || echo "  docker:        https://docs.docker.com/get-docker/ (only for --build)" >&2
	exit 2
fi
node -e 'process.exit(typeof require("node:module").stripTypeScriptTypes === "function" ? 0 : 1)' 2>/dev/null \
	|| die "node $(node --version) is too old (it has no module.stripTypeScriptTypes): install Node.js 24 or later"

# --- the cache
CACHE=${GBOS_WEB_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/googlebook-web}
mkdir -p "$CACHE"; CACHE=$(cd "$CACHE" && pwd)
case "$CACHE" in *,*) die "the cache directory's path must not contain a comma: $CACHE" ;; esac
row() { awk -F'\t' -v n="$1" -v c="$2" '$1 == n { print $c }' "$here/inputs.tsv"; }
sha() { if command -v sha256sum >/dev/null; then sha256sum < "$1"; else shasum -a 256 < "$1"; fi | cut -c1-64; }
stamp() { stat -c '%s %Y' "$1" 2>/dev/null || stat -f '%z %m' "$1"; }
# good FILE NAME: FILE is what inputs.tsv says NAME is. FILE.ok remembers it for this size and modification time.
good() {
	local want; want=$(row "$2" 2)
	[[ $want =~ ^[0-9a-f]{64}$ ]] || die "inputs.tsv has no SHA-256 for $2"
	[ -f "$1" ] || return 1
	[ "$(cat "$1.ok" 2>/dev/null)" != "$want $(stamp "$1")" ] || return 0
	[ "$(stamp "$1" | cut -d' ' -f1)" = "$(row "$2" 3)" ] && [ "$(sha "$1")" = "$want" ] || return 1
	case "$1" in "$CACHE"/*) echo "$want $(stamp "$1")" > "$1.ok" ;; esac # never beside the user's own file
}
keep() { mv "$1.part.ok" "$1.ok"; mv "$1.part" "$1"; } # a FILE.part that good() has checked
get() { curl -fL --proto '=https' --proto-redir '=https' --retry 5 -C - -o "$2" "$1"; }
room() { # room GB: free space in the cache
	[ "$(df -Pk "$CACHE" | awk 'NR==2 {print $4}')" -ge $(($1 * 1024 * 1024)) ] || die "less than $1 GB free in $CACHE (GBOS_WEB_CACHE=DIR for another place)"
}

# --- our three parts
if [ "$BUILD" = 1 ]; then
	parts=$CACHE/built; whole=1
	for f in $OURS; do [ -f "$parts/$f" ] || whole=0; done
	if [ "$whole" = 0 ]; then log "building the kernel, the renderer and the boot image"; "$here/build.sh" all "$parts"
	else log "using what was built in $parts (delete it to build again)"; fi
	for f in $OURS; do
		if good "$parts/$f" "$f"; then echo "$f: the same bytes as the prebuilt one"
		else echo "$f: built here; not the same bytes as the prebuilt one ($(sha "$parts/$f"))"; fi
	done
else
	parts=$CACHE/parts; mkdir -p "$parts"
	for f in $OURS; do
		good "$parts/$f" "$f" && continue
		rm -f "$parts/$f.part"
		if [ -n "${GBOS_WEB_ASSETS:-}" ]; then
			[ -f "$GBOS_WEB_ASSETS/$f" ] || die "GBOS_WEB_ASSETS: no $f in $GBOS_WEB_ASSETS"
			cp "$GBOS_WEB_ASSETS/$f" "$parts/$f.part"
		elif [ -n "$ASSETS_URL" ]; then log "$f"; get "$ASSETS_URL/$f" "$parts/$f.part"
		else die "the prebuilt files are not in a release yet: use --build, or GBOS_WEB_ASSETS=DIR with $OURS"; fi
		good "$parts/$f.part" "$f" || { rm -f "$parts/$f.part"; die "$f is not the file inputs.tsv names (wrong SHA-256)"; }
		keep "$parts/$f"
	done
fi

# --- unkernel's browser SDK, with our patch
tree() { (cd "$1" && find . -type f | LC_ALL=C sort | while IFS= read -r f; do echo "$(sha "$f")  $f"; done) > "$2"; sha "$2"; }
sdk=$CACHE/sdk-$(row sdk 2 | cut -c1-16)
if [ ! -d "$sdk" ]; then
	log "unkernel's SDK at ${UNKERNEL_COMMIT:0:7}"
	t=$(mktemp -d "$CACHE/sdk.XXXXXX")
	git -C "$t" init -q && git -C "$t" fetch -q --depth 1 "$UNKERNEL" "$UNKERNEL_COMMIT"
	git -C "$t" checkout -q FETCH_HEAD -- js test/gl-gpu.test.ts LICENSE-MIT
	git -C "$t" apply "$here/page/unkernel-js.patch"
	[ "$(tree "$t/js" "$t/files.sha256")" = "$(row sdk 2)" ] || die "the SDK in $t is not what inputs.tsv names (wrong SHA-256)"
	mv "$t" "$sdk"
fi

# --- the vendor partition: LineageOS's for the virtual machine, from wasmdroid's release
if ! good "$CACHE/vendor.erofs" vendor.erofs; then
	room 3; log "the open-source vendor partition (983 MB, wasmdroid's release)"
	served=$CACHE/vendor-served.erofs
	good "$served" vendor-served.erofs || get "$(row vendor-served.erofs 4)" "$served"
	good "$served" vendor-served.erofs || { rm -f "$served"; die "the download is not the file inputs.tsv names (wrong SHA-256)"; }
	rm -f "$CACHE/vendor.erofs.part"
	node "$here/tools/unremap.mjs" "$served" "$CACHE/vendor.erofs.part"
	good "$CACHE/vendor.erofs.part" vendor.erofs || { rm -f "$CACHE/vendor.erofs.part"; die "the reordered image is not the file inputs.tsv names (wrong SHA-256)"; }
	keep "$CACHE/vendor.erofs"; rm -f "$served" "$served.ok"
fi

# --- the official recovery file: yours; it is never copied, only checked
if [ "$DOWNLOAD" = 1 ]; then
	RECOVERY=$CACHE/recovery.zip
	if ! good "$RECOVERY" recovery.zip; then
		room 9; log "Google's recovery file (7.7 GB, dl.google.com)"
		get "$(row recovery.zip 4)" "$RECOVERY" || die "the download stopped; run the same command again to go on"
	fi
fi
if [ -n "$RECOVERY" ]; then
	log "checking $RECOVERY"
	good "$RECOVERY" recovery.zip || die "$RECOVERY is not the recovery file this was tested with (build 16560795, $(row recovery.zip 4))"
	RECOVERY=$(cd "$(dirname "$RECOVERY")" && pwd)/$(basename "$RECOVERY")
fi
if [ "$CHECK" = 1 ]; then log "everything is there"; exit 0; fi

# --- the page
if (exec 3<>"/dev/tcp/127.0.0.1/$PORT") 2>/dev/null; then die "port $PORT is in use: choose another with --port"; fi
cpus=4; [ "$(getconf _NPROCESSORS_ONLN)" -lt 8 ] || cpus=8
offer=(--recovery-url "$(row recovery.zip 4)") how="Press the button in the page: it gets what it needs from Google, about 3 GB. Or choose the recovery file there: $(row recovery.zip 4)"
[ -z "$RECOVERY" ] || offer=() how="Choose the recovery file in the page: $RECOVERY"
cat <<TEXT

Open this in Chrome, on this computer:

  http://127.0.0.1:$PORT/?image=own&cpus=$cpus&add=gbos.setup%3Dskip&snap=auto

$how
The browser keeps the parts it needs (3.4 GB) for the next visits. A recovery file other than the one this was tested with
needs 8 GB of free disk while it is read.
Ctrl-C here ends the server.

The first start happens once. With the box beside the file chooser ticked, the browser then keeps the started desktop too
(up to 3 GB more, for a moment twice that; not encrypted), before you touch anything, and every later visit starts from it. What you change on the
desktop is not kept. The buttons under the picture delete the desktop, or the desktop and your image.

TEXT
exec node "$here/page/serve.mjs" --port "$PORT" --sdk "$sdk" --kernel "$parts/android.wasm" --virgl "$parts" \
	--disks "$parts/gbos-boot.erofs,,,,$CACHE/vendor.erofs" ${offer[@]+"${offer[@]}"}
