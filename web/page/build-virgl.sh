#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# build-virgl.sh UNKERNEL_DIR: the GL renderer (virgl.mjs, virgl.wasm: virglrenderer compiled to WebAssembly) with
# page/unkernel-gl.patch, into UNKERNEL_DIR/vendor/build/gl-wasm. Runs inside the build container: use ../build.sh.
# Without the patch the build gives the same build id as wasmdroid's module (5eab0f68f0a995fd).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; cd "$1"
git apply --reverse --check "$here/unkernel-gl.patch" 2>/dev/null || git apply "$here/unkernel-gl.patch"
# unkernel pins the x86-64 archive of this Emscripten release; on arm64, the same release's arm64 archive.
. gl/wasm/pins.sh; t="vendor/toolchain/emscripten-$EMSCRIPTEN_VERSION"
if [ "$(uname -m)" = aarch64 ] && [ ! -x "$t/install/emscripten/emcc" ]; then
	f="vendor/downloads/emscripten-$EMSCRIPTEN_VERSION-linux-arm64.tar.xz"; mkdir -p vendor/downloads vendor/toolchain
	[ -f "$f" ] || { curl -fsSL -o "$f.part" "${EMSCRIPTEN_URL%.tar.xz}-arm64.tar.xz"; mv "$f.part" "$f"; }
	echo "18cd1b9df0ef1b6c35648d24cffc8596374a9c02f943ce8e1d2cf468de5033b5  $f" | sha256sum -c -
	x=$(mktemp -d "$t.XXXXXX"); tar -xJf "$f" -C "$x"; mv "$x" "$t"
fi
bash gl/wasm/build.sh all
sha256sum vendor/build/gl-wasm/virgl.mjs vendor/build/gl-wasm/virgl.wasm
