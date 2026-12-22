#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# build.sh [boot|renderer|kernel|all] OUT: make our three parts of the web module from source, in a local docker container.
#   boot      gbos-boot.erofs          guest/: PID 1, start-up files (about a minute, after the tools)
#   renderer  virgl.mjs, virgl.wasm    virglrenderer 1.3.0 for WebGL2, with page/unkernel-gl.patch
#   kernel    android.wasm             Linux 7.3.4 and the emulated CPU, with kernel/*.patch
# Needs docker and about 15 GB of disk. The container (debian:trixie-slim) and its volume are kept: a second run goes on
# from there. To remove them: docker rm -f gbos-web-build; docker volume rm gbos-web-build
# Env: JOBS (6), MEM (8g), GBOS_WEB_CONTAINER and GBOS_WEB_VOLUME (gbos-web-build), GBOS_WEB_WORK (/work, in the container).
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
die() { echo "build.sh: $*" >&2; exit 2; }
what=${1:-}; out=${2:-}
case "$what" in boot|renderer|kernel) ;; all) what="boot renderer kernel" ;; *) die "usage: build.sh boot|renderer|kernel|all OUT" ;; esac
[ -n "$out" ] || die "usage: build.sh boot|renderer|kernel|all OUT"
C=${GBOS_WEB_CONTAINER:-gbos-web-build} V=${GBOS_WEB_VOLUME:-gbos-web-build} WORK=${GBOS_WEB_WORK:-/work} JOBS=${JOBS:-6}
command -v docker >/dev/null || die "docker is missing: https://docs.docker.com/get-docker/"
D=(docker)
docker info >/dev/null 2>&1 || { sudo -n docker info >/dev/null 2>&1 && D=(sudo -n docker); } || die "docker does not answer (is it running, and may you use it?)"
mkdir -p "$out"; out=$(cd "$out" && pwd)

if ! "${D[@]}" container inspect "$C" >/dev/null 2>&1; then
	"${D[@]}" run -d --name "$C" --cpus "$JOBS" --memory "${MEM:-8g}" -v "$V:/work" debian:trixie-slim sleep infinity >/dev/null
fi
[ "$("${D[@]}" container inspect -f '{{.State.Running}}' "$C")" = true ] || "${D[@]}" start "$C" >/dev/null
# this module's sources, in a new directory of the container each time
src=$("${D[@]}" exec "$C" sh -c "mkdir -p '$WORK' && mktemp -d '$WORK/module.XXXXXX'")
COPYFILE_DISABLE=1 tar cf - -C "$here" guest kernel page | "${D[@]}" exec -i "$C" tar xf - -C "$src"
inside() { "${D[@]}" exec -e JOBS="$JOBS" -e GBOS_WEB_WORK="$WORK" "$C" nice -n 10 bash "$src/kernel/build-android-kernel.sh" "$@"; }
fetch() { "${D[@]}" exec "$C" cat "$1" > "$out/$2.part"; mv "$out/$2.part" "$out/$2"; }

for w in $what; do
	echo "== $w"
	case "$w" in
		boot) inside shell bash "$src/guest/inside-boot.sh" "$src/gbos-boot.erofs"; fetch "$src/gbos-boot.erofs" gbos-boot.erofs ;;
		renderer)
			inside checkout; inside shell bash "$src/page/build-virgl.sh" "$WORK/unkernel"
			for f in virgl.mjs virgl.wasm; do fetch "$WORK/unkernel/vendor/build/gl-wasm/$f" "$f"; done ;;
		kernel) inside build; fetch "$WORK/unkernel/vendor/build-android/bundle/unkernel.wasm" android.wasm ;;
	esac
done
echo "== built in $out"
