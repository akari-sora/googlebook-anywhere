#!/bin/bash
set -euo pipefail
tests=$(cd "$(dirname "$0")" && pwd)
gralloc=$(dirname "$tests")
root=$(cd "$gralloc/../../.." && pwd)
vndk=${RH_TAB_VNDK_HEADERS:-"$root/build/tab-vndk33"}
ndk=${RH_TAB_NDK_SYSROOT:-"$HOME/Library/Android/sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64/sysroot"}
scratch=$(mktemp -d)
trap 'rm -r -- "$scratch"' EXIT
mkdir -p "$scratch/include/android" "$scratch/include/cutils"
# Use the actual interface headers with the host C++ standard library.
cp "$ndk/usr/include/android/rect.h" "$scratch/include/android/"
cp "$vndk/include/system/core/libcutils/include/cutils/native_handle.h" "$scratch/include/cutils/"
"${CXX:-clang++}" -std=c++17 -Wall -Wextra -Werror -Wno-nullability-completeness \
    -fsanitize=address,undefined -I"$gralloc" -I"$gralloc/include" -isystem "$scratch/include" \
    "$tests/tab_metadata_test.cpp" -o "$scratch/replay"
# Same Tab S9, 2560×1600. Stock QTI replies were recorded with phantom override.
# The host allocation receipts report 2816 pixels for the RGBA output slot and 2560 for RGBX.
"$scratch/replay" "$tests/data/tab-rgba8888.txt" 2816
"$scratch/replay" "$tests/data/tab-rgbx8888.txt" 2560
