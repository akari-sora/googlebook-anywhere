#!/usr/bin/env bash
# build-qemu.sh DIR: QEMU 11.2.0 with GFNI, AVX-VNNI and VPCLMULQDQ in the software CPU, tested with isa-test.c.
# DIR/current is what boot.py uses; its default is ~/qemu-emulated-boot. See README.md for the packages.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd); mkdir -p "$1"; out=$(cd "$1" && pwd); cd "$out"
sha=baae6eac4a6dbeffaff194e23f0fe7f72514480071bb2d0f0e9b70c3b4aaded5
[ -s qemu.tar.xz ] || { curl -fsSL -o qemu.tar.xz.part https://download.qemu.org/qemu-11.2.0.tar.xz; echo "$sha  qemu.tar.xz.part" | sha256sum -c -; mv qemu.tar.xz.part qemu.tar.xz; }
echo "$sha  qemu.tar.xz" | sha256sum -c -
s=src-$(sha256sum "$here/qemu-11.2.0-gfni-vnni.patch" | cut -c1-12)
[ -d "$s" ] || { mkdir "$s.part"; tar xJf qemu.tar.xz -C "$s.part" --strip-components=1; patch -d "$s.part" -p1 < "$here/qemu-11.2.0-gfni-vnni.patch"; mv "$s.part" "$s"; }
mkdir -p "$s/build"; cd "$s/build"
[ -f build.ninja ] || ../configure --target-list=x86_64-softmmu,x86_64-linux-user --disable-docs --disable-werror --enable-slirp --enable-linux-aio --disable-gtk --disable-sdl --disable-vnc > configure.log 2>&1 || { tail -20 configure.log; exit 1; }
ninja -j"${JOBS:-20}" > ninja.log 2>&1 || { grep -m20 -E "error|FAILED" ninja.log; exit 1; }
${CC_X86:-x86_64-linux-gnu-gcc} -O1 -static -mavx2 -mgfni -mvpclmulqdq -mpclmul -maes -mavxvnni -o isa-test "$here/isa-test.c"
./qemu-x86_64 -cpu max ./isa-test
./qemu-x86_64 -cpu Haswell ./isa-test absent
sha256sum qemu-system-x86_64 "$here/qemu-11.2.0-gfni-vnni.patch"
ln -sfn "$s/build" "$out/current"
