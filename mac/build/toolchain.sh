#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# The pinned tools of the `toolchain` rows of inputs.tsv, into $GB_HVF_ROOT/toolchain: CPython 3.14, Temurin 21, the Android NDK r28c,
# platform 35, build-tools 37 and platform-tools. Then `source toolchain/env.sh`. clang, git and the macOS SDK are Apple's
# Command Line Tools; setup.sh has looked for them.
set -euo pipefail
HERE=$(cd "$(dirname "$0")/.." && pwd)
R=${GB_HVF_ROOT:?} D=$R/downloads T=$R/toolchain
CLT=/Library/Developer/CommandLineTools
mkdir -p "$D" "$T/bin"
get() { # name sha256 url
  local f=$D/$1
  [ -f "$f" ] || { curl -fL --retry 8 --retry-all-errors -sS -C - -o "$f.part" "$3"; mv "$f.part" "$f"; }
  [ "$(shasum -a 256 "$f" | cut -d' ' -f1)" = "$2" ] || { echo "$1: wrong hash. Delete $f and run setup.sh again" >&2; return 1; }
}
pids=()
while IFS=$'\t' read -r name sha url; do get "$name" "$sha" "$url" & pids+=($!); done \
  < <(awk -F'\t' '$1 == "toolchain" { print $2 "\t" $3 "\t" $5 }' "$HERE/inputs.tsv")
for p in "${pids[@]}"; do wait "$p"; done
once() { # stamp command...: each unpack runs once, into a fresh directory
  local stamp=$T/.$1; shift
  [ -f "$stamp" ] || { "$@" && touch "$stamp"; }
}
python_() { rm -rf "$T/python"; tar -xzf "$D"/cpython-3.14.11+20261215-aarch64-apple-darwin-install_only.tar.gz -C "$T"; }
jdk_()    { rm -rf "$T/jdk"; mkdir "$T/jdk"; tar -xzf "$D"/OpenJDK21U-jdk_aarch64_mac_hotspot_21.0.13.1_2.tar.gz -C "$T/jdk" --strip-components 1; }
unzip_()  { rm -rf "$T/unzip.$1"; mkdir "$T/unzip.$1"; /usr/bin/unzip -q "$D/$1" -d "$T/unzip.$1"; mkdir -p "$(dirname "$2")"; rm -rf "$2"
            mv "$T/unzip.$1"/* "$2"; rmdir "$T/unzip.$1"; }
once python python_
once jdk jdk_
once ndk unzip_ android-ndk-r28c-darwin.zip "$T/sdk/ndk/28.2.13676358"
once platform unzip_ platform-35_r02.zip "$T/sdk/platforms/android-35"
once build-tools unzip_ build-tools_r37_macosx.zip "$T/sdk/build-tools/37.0.0"
once platform-tools unzip_ platform-tools_r37.0.3-darwin.zip "$T/sdk/platform-tools"
for n in python3 python3.14 pip3; do ln -sfn "../python/bin/$n" "$T/bin/$n"; done
ln -sfn ../sdk/platform-tools/adb "$T/bin/adb"
cat > "$T/env.sh" <<ENV
# source this: the pinned tools first, then the system
export GB_HVF_ROOT="$R" GB_PYTHON="$T/python/bin/python3.14" JAVA_HOME="$T/jdk/Contents/Home"
export ANDROID_SDK="$T/sdk" ANDROID_HOME="$T/sdk" ANDROID_NDK="$T/sdk/ndk/28.2.13676358"
export GOOGLEBOOK_WORK="$R/gbos-vm/work" DEVELOPER_DIR="$CLT"
W="$R/gbos-vm/work"
export PATH="$T/bin:\$W/tools/pkgconf/bin:\$W/tools/erofs/bin:\$W/tools/lz4/bin:\$W/tools/e2fsprogs/sbin:$T/jdk/Contents/Home/bin:/usr/bin:/bin:/usr/sbin:/sbin"
unset ADB_SERVER_SOCKET ANDROID_ADB_SERVER_PORT
ENV
"$T/python/bin/python3.14" -VV
