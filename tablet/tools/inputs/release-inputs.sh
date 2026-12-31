#!/bin/bash
# Make every input of a release build from its original source, into OUT. The release build then takes RH_INPUTS=OUT.
#
#   tools/inputs/release-inputs.sh OUT
#
# A Mac with the Command Line Tools, python3.14, an Android SDK in $ANDROID_HOME (or ~/Library/Android/sdk) with NDK
# 28.2.13676358 and build-tools 36.0.0, and rustup in $RUSTUP_HOME and $CARGO_HOME (or ~/.rustup and ~/.cargo) with
# rustc 1.90.0 and its target aarch64-linux-android. Downloads about 10 GB, most of it Google's image,
# to ~/.cache/rehost-inputs. Every download and every result is checked against its sha256 in inputs/manifest.toml or in the
# script that fetches it. A step whose result is there is skipped.
set -euo pipefail
I=$(cd "$(dirname "$0")" && pwd -P); R=${I%/tools/inputs}; mkdir -p "${1:?OUT}"; OUT=$(cd "$1" && pwd -P)
SDK=${ANDROID_HOME:-$HOME/Library/Android/sdk}
NDK=$(echo "$SDK"/ndk/28.2.13676358/toolchains/llvm/prebuilt/*/bin)
have() { [ -e "$OUT/$1" ]; }
have quartz-root-p29 || sh "$I/build-quartz-root.sh" "$OUT"
sh "$I/derive-from-root.sh" "$OUT"
have gitignored/aidlsrc || sh "$I/fetch-aidlsrc.sh" "$OUT/gitignored/aidlsrc"
have gitignored/aidlsrc-audio || sh "$I/fetch-aidlsrc.sh" "$OUT/gitignored/aidlsrc-audio" aidlsrc-audio
have s21/vulkan.kgsl.so || sh "$I/build-turnip.sh" "$OUT/s21"
if ! have erofs-android/bin/fsck.erofs; then
    mkdir -p "$OUT/erofs-android/bin"
    cp "$(RH_EROFS_CC=$NDK/aarch64-linux-android35-clang sh "$I/build-erofs.sh" | tail -1)" "$OUT/erofs-android/bin/fsck.erofs"
fi
KM=keymint/android.hardware.security.keymint-service.nonsecure
if ! have $KM; then
    mkdir -p "$OUT/keymint/src" "$OUT/keymint/build"
    bash "$R/tools/keymint/fetch.sh" "$OUT/keymint/src"
    ANDROID_NDK_HOME=$SDK/ndk/28.2.13676358 AIDL=$SDK/build-tools/36.0.0/aidl \
        CARGO_HOME=${CARGO_HOME:-$HOME/.cargo} RUSTUP_HOME=${RUSTUP_HOME:-$HOME/.rustup} python3 -I "$R/tools/keymint/build.py" "$OUT/keymint/src" "$OUT/keymint/build"
    cp "$OUT/keymint/build/${KM#keymint/}" "$OUT/$KM"
fi
"$I/verify.sh" "$OUT" scratch-from-root aidlsrc aidlsrc-audio turnip-vulkan-kgsl erofs-android-fsck keymint-own-binary
