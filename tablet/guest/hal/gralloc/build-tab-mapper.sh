#!/bin/zsh
# Compile against the public Android 13 HIDL/VNDK ABI. Only the adapter is staged.
set -eu
H=${0:A:h}
OUT=${1:?vendor output directory}
DEPS=${RH_TAB_VNDK_HEADERS:-${H:h:h:h}/build/tab-vndk33}
AOSP=https://android.googlesource.com/platform/prebuilts/vndk/v33
REV=d79ad875113d34c9665a65b8a33dcf7a4fb7dcf1
NDK=~/Library/Android/sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64/bin

mkdir -p "$DEPS" "$OUT/lib64/hw"
if [[ ! -d "$DEPS/include/generated-headers" ]]; then
    curl -fsSL --retry 2 --max-time 60 "$AOSP/+archive/$REV/arm64/include.tar.gz" -o "$DEPS/include.tar.gz"
    mkdir -p "$DEPS/include"
    tar -xzf "$DEPS/include.tar.gz" -C "$DEPS/include"
fi
libraries=()
for name in libhidlbase libutils libcutils libc++; do
    library="$DEPS/$name.so"
    if [[ ! -s "$library" ]]; then
        curl -fsSL --retry 2 --max-time 30 \
            "$AOSP/+/$REV/arm64/arch-arm64-armv8-a/shared/vndk-sp/$name.so?format=TEXT" -o "$library.b64"
        base64 -D -i "$library.b64" -o "$library.part"
        mv "$library.part" "$library"
        rm "$library.b64"
    fi
    libraries+=("$library")
done
I="$DEPS/include"
includes=(-isystem "$I/external/libcxx/include" -isystem "$I/system/core/libcutils/include"
          -isystem "$I/system/core/libutils/include" -isystem "$I/system/libbase/include"
          -isystem "$I/system/libhidl/base/include" -isystem "$I/system/libhidl/transport/include"
          -isystem "$I/system/libfmq/base" -isystem "$I/system/libhwbinder/include"
          -isystem "$I/system/logging/liblog/include_vndk")
G="$I/generated-headers"
for headers in "$G"/hardware/interfaces/graphics/{common,mapper}/*/*/gen(N) \
               "$G"/system/libhidl/transport/{base,manager}/1.0/*/gen(N); do
    includes+=(-isystem "$headers")
done
trace=()
if [[ "${RH_TAB_MAPPER_METADATA_TRACE:-0}" == 1 ]]; then
    trace=(-DRH_TAB_MAPPER_METADATA_TRACE)
fi
if [[ "${RH_TAB_MAPPER_CALL_TRACE:-0}" == 1 ]]; then
    trace+=(-DRH_TAB_MAPPER_CALL_TRACE)
fi
"$NDK/aarch64-linux-android34-clang++" -std=c++17 -O2 -fPIC -fvisibility=hidden -shared \
    -nostdinc++ -nostdlib++ -Wall -Wextra -Werror -Wno-nullability-completeness \
    -D_LIBCPP_SUPPORT_XLOCALE_POSIX_L_FALLBACK_H "${trace[@]}" \
    "${includes[@]}" -idirafter "$H/include" "$H/rhmapper_tab.cpp" "${libraries[@]}" -llog -ldl \
    -Wl,--no-undefined,--version-script="$H/mapper.map" -o "$OUT/lib64/hw/mapper.rehosttab.so"
