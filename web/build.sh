#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# build.sh boot|renderer|kernel|all|source OUT: make our three parts of the web module from source, in a local docker container.
#   boot      gbos-boot.erofs          guest/: PID 1, start-up files (about a minute, after the tools)
#   renderer  virgl.mjs, virgl.wasm    virglrenderer 1.3.0 for WebGL2, with page/unkernel-gl.patch
#   kernel    android.wasm             Linux 7.3.4 and the emulated CPU, with kernel/*.patch
#   source    googlebook-web-source.tar  all their source in one file (source/list.tsv), about 350 MB
#   vendor    vendor-small.erofs       the driver image without what the boot does not use (tools/vendor-tar.mjs), for `site`
# build.sh site OUT: the page as plain files for any static web host, in the empty folder OUT. Without docker: it takes the files
#   above from the cache of run.sh, and vendor-small.erofs from there or from GBOS_WEB_SITE_VENDOR=FILE. The host has to offer the
#   source beside it: GBOS_WEB_SOURCE_URL says where, GBOS_WEB_SOURCE_SHA256 which file (build.sh source OUT, from this commit).
# build.sh tools: only the container with its compilers. With them and GBOS_WEB_SOURCE the other steps need no network.
# Needs docker and about 15 GB of disk. The container (debian:trixie-slim) and its volume are kept: a second run goes on
# from there. To remove them: docker rm -f gbos-web-build; docker volume rm gbos-web-build
# Env: JOBS (6), MEM (8g), GBOS_WEB_CONTAINER and GBOS_WEB_VOLUME (gbos-web-build), GBOS_WEB_WORK (/work, in the container),
#      GBOS_WEB_SOURCE=googlebook-web-source.tar (take the source from this archive instead of fetching it).
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
die() { echo "build.sh: $*" >&2; exit 2; }
what=${1:-}; out=${2:-}
case "$what" in boot|renderer|kernel|source|vendor|site) ;; tools) out=- ;; all) what="boot renderer kernel" ;; *) out='' ;; esac
[ -n "$out" ] || die "usage: build.sh boot|renderer|kernel|all|source|vendor|site OUT, or build.sh tools"
[ -z "${GBOS_WEB_SOURCE:-}" ] || [ -f "$GBOS_WEB_SOURCE" ] || die "GBOS_WEB_SOURCE: not a file: $GBOS_WEB_SOURCE"
if [ "$what" = source ]; then
	top=$(git -C "$here" rev-parse --show-toplevel 2>/dev/null) || die "source: this is not a git checkout"
	[ -z "$(git -C "$here" status --porcelain -- .)" ] || die "source: web/ has changes that are not committed"
fi
CACHE=${GBOS_WEB_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/googlebook-web}
if [ "$what" = site ]; then
	[[ ${GBOS_WEB_SOURCE_URL:-} && ${GBOS_WEB_SOURCE_SHA256:-} ]] || die "site: GBOS_WEB_SOURCE_URL and GBOS_WEB_SOURCE_SHA256 say where the source of these files is offered: without it they may not be handed out"
	commit=$(git -C "$here" rev-parse HEAD) || die "site: this is not a git checkout"; [ -z "$(git -C "$here" status --porcelain -- .)" ] || die "site: web/ has changes that are not committed"
	small=${GBOS_WEB_SITE_VENDOR:-$CACHE/vendor-small.erofs}; [ -f "$small" ] || die "site: no $small: make it with build.sh vendor $CACHE"
	"$here/run.sh" --check; sdk=$(awk -F'\t' '$1 == "sdk" { print substr($2, 1, 16) }' "$here/inputs.tsv")
	node --no-warnings "$here/site/make.mjs" --out "$out" --sdk "$CACHE/sdk-$sdk" --parts "$CACHE/parts" --vendor "$small" --source "$GBOS_WEB_SOURCE_URL" --source-sha256 "$GBOS_WEB_SOURCE_SHA256" --commit "$commit"
	node "$here/../tests/web/site-check.mjs" "$out"; exit
fi
[ "$what" != vendor ] || [ -f "$CACHE/vendor.erofs" ] || die "vendor: no $CACHE/vendor.erofs: get it with run.sh --check"
C=${GBOS_WEB_CONTAINER:-gbos-web-build} V=${GBOS_WEB_VOLUME:-gbos-web-build} WORK=${GBOS_WEB_WORK:-/work} JOBS=${JOBS:-6}
command -v docker >/dev/null || die "docker is missing: https://docs.docker.com/get-docker/"
D=(docker)
docker info >/dev/null 2>&1 || { sudo -n docker info >/dev/null 2>&1 && D=(sudo -n docker); } || die "docker does not answer (is it running, and may you use it?)"
[ "$out" = - ] || { mkdir -p "$out"; out=$(cd "$out" && pwd); }

if ! "${D[@]}" container inspect "$C" >/dev/null 2>&1; then
	"${D[@]}" run -d --name "$C" --cpus "$JOBS" --memory "${MEM:-8g}" -v "$V:/work" debian:trixie-slim sleep infinity >/dev/null
fi
[ "$("${D[@]}" container inspect -f '{{.State.Running}}' "$C")" = true ] || "${D[@]}" start "$C" >/dev/null
# this module's sources, in a new directory of the container each time
src=$("${D[@]}" exec "$C" sh -c "mkdir -p '$WORK' && mktemp -d '$WORK/module.XXXXXX'")
COPYFILE_DISABLE=1 tar cf - -C "$here" guest kernel page source tools | "${D[@]}" exec -i "$C" tar xf - -C "$src"
inside() { "${D[@]}" exec -e JOBS="$JOBS" -e GBOS_WEB_WORK="$WORK" "$C" nice -n 10 bash "$src/kernel/build-android-kernel.sh" "$@"; }
put() { "${D[@]}" exec -i "$C" sh -c "cat > '$src/$1'"; }
fetch() { "${D[@]}" exec "$C" cat "$1" > "$out/$2.part"; mv "$out/$2.part" "$out/$2"; }

if [ -n "${GBOS_WEB_SOURCE:-}" ]; then
	echo "== the source from $GBOS_WEB_SOURCE"
	put source.tar < "$GBOS_WEB_SOURCE"; inside shell bash "$src/source/source.sh" unpack "$src/source.tar"; "${D[@]}" exec "$C" rm "$src/source.tar"
fi
for w in $what; do
	echo "== $w"
	case "$w" in
		boot) inside shell bash "$src/guest/inside-boot.sh" "$src/gbos-boot.erofs"; fetch "$src/gbos-boot.erofs" gbos-boot.erofs ;;
		renderer)
			inside checkout; inside shell bash "$src/page/build-virgl.sh" "$WORK/unkernel"
			for f in virgl.mjs virgl.wasm; do fetch "$WORK/unkernel/vendor/build/gl-wasm/$f" "$f"; done ;;
		vendor)
			t=$(mktemp -d); node --no-warnings "$here/tools/vendor-tar.mjs" "$CACHE/vendor.erofs" "$t/vendor.tar"; put vendor.tar < "$t/vendor.tar"; rm "$t/vendor.tar"; rmdir "$t"
			"${D[@]}" exec "$C" bash "$src/tools/inside-vendor.sh" "$src/vendor.tar" "$src/vendor-small.erofs"; fetch "$src/vendor-small.erofs" vendor-small.erofs ;;
		tools) inside shell bash "$src/source/source.sh" tools; exit ;;
		source)
			git -C "$top" -c tar.umask=0022 archive --format=tar HEAD LICENSE web | put recipe.tar
			inside shell bash "$src/source/source.sh" pack "$src/googlebook-web-source.tar" "$src/recipe.tar" "$(git -C "$top" rev-parse HEAD)"
			fetch "$src/googlebook-web-source.tar" googlebook-web-source.tar ;;
		kernel) inside build; fetch "$WORK/unkernel/vendor/build-android/bundle/unkernel.wasm" android.wasm ;;
	esac
done
echo "== built in $out"
