#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# build-android-kernel.sh: the kernel of the web module (unkernel.wasm: Linux with binder, binderfs, SELinux and bpf, and
# the emulated AArch64 CPU), from the fork Aditya1404Sal/unkernel, branch wasmdroid/v11, at the commit below, plus
#   erofs-decompress-lz4-through-a-bounce-buffer-with-fl.patch
#                         from upstream pithings/unkernel (d5006d3), byte for byte: lz4 erofs images with big pclusters
#                         mount under VMALLOC_FLAT (without it: "vmap: cannot map 8 non-contiguous pages", ENOMEM)
#   unkernel-fork.patch   the emulated CPU: LDAPR and LDAPUR/STLUR, SDOT and UDOT, half-precision arithmetic, with tests
#   linux/*.patch         the kernel: what Android's own BPF loader needs without an eBPF JIT, kw.uts_release=, and lz4
#                         clusters of several megabytes read through a window
#
# It runs INSIDE the build container: use ../build.sh, which only makes that container (debian:trixie-slim, a volume at /work),
# copies this directory into it, calls this script and takes the result out: everything that controls the build is here. The
# tree stays in the container's volume, so a second run is incremental.
#   build-android-kernel.sh checkout       only the patched source tree and the tools
#   build-android-kernel.sh build          everything; the result is $BUNDLE below
#   build-android-kernel.sh shell CMD...    a command with the same tools
#   build-android-kernel.sh check [FILE]   boot it in Node: erofs and binder in /proc/filesystems, then mount an lz4
#                                          big-pcluster erofs image and compare its files' hashes
# Env: JOBS (6), GBOS_WEB_WORK (/work: the container's volume).
set -euo pipefail

# --- pins -------------------------------------------------------------------
FORK_REPO=https://github.com/Aditya1404Sal/unkernel.git
FORK_BRANCH=wasmdroid/v11
FORK_COMMIT=45b9cf64a9f2392c7627f4f3b03ff7a3e3571e25
# upstream pithings/unkernel d5006d38994c036c48f8fe9e5d5861d0206b9a0c
# (patch added in e37ec5bf62c5, 2026-12-08, "kernel: read lz4-compressed
# erofs through a bounce buffer (#260)")
PATCH_NAME=erofs-decompress-lz4-through-a-bounce-buffer-with-fl.patch
PATCH_SHA256=474c9754389f553a6fa1fd6e436ffddafea9324d1fc5a53d8fbf7e7eb26f9d5b
# Inserted where upstream's series has it: right after this one.
PATCH_AFTER=bpf-leave-arena-maps-out-with-a-flat-vmalloc.patch
# shellcheck disable=SC2034 # used through ${!z}
{
ZIG_VERSION=0.16.0
ZIG_SHA256_aarch64=ea4b09bfb22ec6f6c6ceac57ab63efb6b46e17ab08d21f69f3a48b38e1534f17
ZIG_SHA256_x86_64=70e49664a74374b48b51e6f3fdfbf437f6395d42509050588bd49abe52ba3d00
NODE_VERSION=v26.15.1
NODE_SHA256_arm64=47740c479c839dec174bfffccda8207540211c4d33031759fa168472f2fa6420
NODE_SHA256_x64=382e7f8a496c242fcfa2063d23d7904cb5b0629a6cb059e26548f047511e41ae
}
# clang/llvm 22 from Debian trixie main (seen: 1:22.1.8-1~deb13u5, i.e.
# LLVM 22.1.8, the release of the fork's pinned lld llvmorg-22.1.8).
LLVM_MAJOR=22
# The fork's own pins (Linux v7.3.4 base commit, llvmorg-22.1.8 + commit,
# Binaryen 133 sha256, busybox-static sha256) are checked by its build.sh.

JOBS="${JOBS:-6}"
W=${GBOS_WEB_WORK:-/work}    # the container's volume
T=$W/tools                   # zig and node
SRC=$W/unkernel              # the fork checkout (downloaded code)
SCR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)" # this script and the patches
VARIANT=vendor/build-android # KW_BUILD of the android variant
BUNDLE=$SRC/$VARIANT/bundle/unkernel.wasm

PACKAGES="ca-certificates curl git build-essential cmake ninja-build flex bison bc m4 python3 perl patch
	xz-utils bzip2 zstd gzip tar e2fsprogs file cpio rsync libelf-dev libssl-dev erofs-utils
	clang-$LLVM_MAJOR lld-$LLVM_MAJOR llvm-$LLVM_MAJOR meson pkg-config python3-yaml"

# unpack URL SHA256 DIR: a .tar.xz into DIR without its top directory; DIR appears only when it is whole.
unpack() {
	local t
	[ ! -d "$3" ] || return 0
	mkdir -p "$W" "${3%/*}"; t=$(mktemp -d "$W/unpack.XXXXXX")
	curl -fsSL --retry 3 -o "$t/a.tar.xz" "$1"
	echo "$2  $t/a.tar.xz" | sha256sum -c
	mkdir "$t/x" && tar -xJf "$t/a.tar.xz" -C "$t/x" --strip-components=1
	rm -f "$t/a.tar.xz"
	mv "$t/x" "$3" && rmdir "$t"
}

deps() {
	local a z n
	# shellcheck disable=SC2086 # a list of names
	if ! dpkg -s $PACKAGES >/dev/null 2>&1; then
		export DEBIAN_FRONTEND=noninteractive
		apt-get update
		apt-get install -y --no-install-recommends $PACKAGES
	fi
	case "$(uname -m)" in
	aarch64) a=aarch64 n=arm64 ;;
	x86_64) a=x86_64 n=x64 ;;
	*) echo "unsupported arch $(uname -m)" >&2; exit 1 ;;
	esac
	z="ZIG_SHA256_$a"
	unpack "https://ziglang.org/download/$ZIG_VERSION/zig-$a-linux-$ZIG_VERSION.tar.xz" "${!z}" "$T/zig"
	z="NODE_SHA256_$n"
	unpack "https://nodejs.org/dist/$NODE_VERSION/node-$NODE_VERSION-linux-$n.tar.xz" "${!z}" "$T/node"
}

env_inside() {
	export PATH="/usr/lib/llvm-$LLVM_MAJOR/bin:$T/zig:$T/node/bin:$PATH"
	export ZIG=$T/zig/zig
	git config --global --get-all safe.directory | grep -qx '\*' || git config --global --add safe.directory '*'
}

checkout() {
	if [ ! -d "$SRC/.git" ]; then
		local t
		t=$(mktemp -d "$W/clone.XXXXXX")
		git clone --branch "$FORK_BRANCH" "$FORK_REPO" "$t/unkernel"
		mv "$t/unkernel" "$SRC"
		rmdir "$t"
	fi
	git -C "$SRC" cat-file -e "$FORK_COMMIT^{commit}" 2>/dev/null || git -C "$SRC" fetch origin "$FORK_COMMIT"
	# Re-checkout the fork's own series file before adding the patch to it.
	git -C "$SRC" checkout -q --detach "$FORK_COMMIT"
	git -C "$SRC" checkout -q "$FORK_COMMIT" -- kernel/patches/linux/series include src test
	rm -f "$SRC/src/a64/tests_fp16.zig" # added by the patch
	git -C "$SRC" apply "$SCR/unkernel-fork.patch"
	[ "$(git -C "$SRC" rev-parse HEAD)" = "$FORK_COMMIT" ] || { echo "not at $FORK_COMMIT" >&2; exit 1; }
	echo "$PATCH_SHA256  $SCR/$PATCH_NAME" | sha256sum -c --status || { echo "patch sha256 mismatch" >&2; exit 1; }
	cp "$SCR/$PATCH_NAME" "$SRC/kernel/patches/linux/$PATCH_NAME"
	local s=$SRC/kernel/patches/linux/series
	grep -qx "$PATCH_AFTER" "$s" || { echo "series has no $PATCH_AFTER" >&2; exit 1; }
	sed -i "/^${PATCH_AFTER//./\\.}\$/a $PATCH_NAME" "$s"
	[ "$(grep -cx "$PATCH_NAME" "$s")" = 1 ] || { echo "series edit failed" >&2; exit 1; }
	local p
	for p in "$SCR"/linux/*.patch; do
		cp "$p" "$SRC/kernel/patches/linux/"
		echo "${p##*/}" >>"$s"
	done
	# A kernel tree from an earlier run with other patches: apply the series again. build.sh does that only when there is
	# no kw-arm64-user branch, and makes the branch only when every patch applied.
	local k=$SRC/vendor/src/linux-wasm-kernel now
	now=$(cd "$SRC/kernel/patches/linux" && cat series ./*.patch | sha256sum)
	if [ "$(cat "$SRC/vendor/series.sha256" 2>/dev/null)" != "$now" ]; then
		if [ -e "$k/.git" ] && git -C "$k" rev-parse -q --verify kw-arm64-user >/dev/null; then
			git -C "$k" checkout -q --detach
			git -C "$k" branch -M kw-arm64-user "kw-arm64-user-old-$(date +%s)"
		fi
		mkdir -p "$SRC/vendor"; echo "$now" >"$SRC/vendor/series.sha256"
	fi
}

# Alpine keeps only a package's newest revision: the fork pins
# busybox-static-1.37.0-r31 (guest/base/pins.sh), gone from dl-cdn since
# (404; r35 there on 2026-12-22). When the pinned URL fails, take the same
# file from the Wayback Machine's 2026-11-29 capture; the fork's pinned
# sha256 decides either way, and build.sh then finds it in vendor/downloads.
BUSYBOX_WAYBACK=https://web.archive.org/web/20261129011208id_
seed_downloads() {
	# shellcheck disable=SC2034 # BUSYBOX_ALPINE is set by the sourced file
	local BUSYBOX_ALPINE BUSYBOX_STATIC_APK BUSYBOX_STATIC_URL BUSYBOX_STATIC_SHA256 f
	. "$SRC/guest/base/pins.sh"
	f=$SRC/vendor/downloads/$BUSYBOX_STATIC_APK
	echo "$BUSYBOX_STATIC_SHA256  $f" | sha256sum -c --status 2>/dev/null && return 0
	mkdir -p "${f%/*}"
	curl -fsSL --retry 3 -o "$f.part" "$BUSYBOX_STATIC_URL" ||
		curl -fsSL --retry 3 -o "$f.part" "$BUSYBOX_WAYBACK/$BUSYBOX_STATIC_URL"
	echo "$BUSYBOX_STATIC_SHA256  $f.part" | sha256sum -c || { rm -f "$f.part"; exit 1; }
	mv "$f.part" "$f"
}

build() {
	local t0=$SECONDS
	deps
	env_inside
	checkout
	seed_downloads
	cd "$SRC"
	echo "== toolchain: clang $(clang --version | head -1), zig $(zig version), node $(node --version)"
	# build.sh git-am's its wasm-ld patches with the current date, and the
	# resulting llvm22 HEAD hash ends up in the kernel banner ("LLD 22.1.8
	# (... <hash>)"), the only difference seen between two fresh builds. A
	# fixed committer date makes that hash (and so the bundle) the same.
	GIT_COMMITTER_DATE="2026-12-08T00:00:00Z" JOBS="$JOBS" kernel/build.sh toolchain
	echo "== toolchain done at $((SECONDS - t0)) s"
	for s in kernel smp datadisk base; do
		echo "== android variant: kernel/build.sh $s"
		JOBS="$JOBS" KW_BUILD="$VARIANT" KW_EXTRA_CONFIG=android.config kernel/build.sh "$s"
		echo "== $s done at $((SECONDS - t0)) s"
	done
	git -C "$SRC/vendor/src/linux-wasm-kernel" log --oneline -1 --grep "^erofs: decompress lz4 through a bounce buffer" | grep . ||
		{ echo "the kernel tree lacks the erofs patch" >&2; exit 1; }
	ls -l "$BUNDLE"
	sha256sum "$BUNDLE"
	echo "== BUILD-DONE in $((SECONDS - t0)) s"
}

check() {
	env_inside
	# An lz4hc image with big physical clusters (64 KiB: COMPR_CFGS +
	# BIG_PCLUSTER), the kind that failed with ENOMEM before the patch.
	local t=$W/erofs-test b rc=0
	if [ ! -f "$t/lz4.erofs" ]; then
		mkdir -p "$t/src/sub"
		seq 1 300000 >"$t/src/seq.txt"
		head -c 6000000 "$T/node/bin/node" >"$t/src/node-head.bin"
		cat /usr/share/common-licenses/* >"$t/src/sub/licenses.txt"
		(cd "$t/src" && find . -type f -print0 | sort -z | xargs -0 sha256sum) >"$t/SHA256SUMS"
		mkfs.erofs -zlz4hc,12 -C65536 "$t/lz4.erofs" "$t/src"
	fi
	dump.erofs -s "$t/lz4.erofs" | grep -iE "features|compr" || true
	for b in "${@:-$BUNDLE}"; do
		echo "== $b (sha256 $(sha256sum <"$b" | cut -c1-16)...)"
		node "$SCR/check-bundle.mjs" "$SRC/js/node.ts" "$b" "$t/lz4.erofs" "$t/SHA256SUMS" || rc=1
	done
	return $rc
}

case "${1:-build}" in
checkout) deps; env_inside; checkout ;;
shell) deps; env_inside; shift; exec "$@" ;; # a command with the same tools
build) build ;;
check) shift; check "$@" ;;
*) echo "usage: $0 [checkout|build|shell CMD...|check [bundle]]" >&2; exit 2 ;;
esac
