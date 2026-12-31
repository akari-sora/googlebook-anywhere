#!/bin/zsh
# Build rh-power (AIDL power V6 = AOSP main "current", imports common.fmq V1 + common V2) with NDK-only tooling.
set -e; H=${0:A:h}; OUT=${1:?out binary}; SRC=${AIDLSRC:?}
SDK=${ANDROID_HOME:-$HOME/Library/Android/sdk}; NDK=$SDK/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64/bin; AIDL=$SDK/build-tools/36.0.0/aidl
PW=$SRC/power_aidl; FQ=$SRC/fmq_aidl/aidl_api/android.hardware.common.fmq/1; CM=$SRC/common_aidl/aidl_api/android.hardware.common/2
G=$H/out/gen; rm -rf $H/out; mkdir -p $G/src $G/include $H/out/o
for f in $PW/android/hardware/power/*.aidl; do $AIDL --lang=ndk --structured --stability=vintf --version=6 -I $PW -I $FQ -I $CM -o $G/src -h $G/include $f; done
for f in $FQ/android/hardware/common/fmq/*.aidl; do $AIDL --lang=ndk --structured --stability=vintf --version=1 -I $FQ -I $CM -o $G/src -h $G/include $f; done
for f in $CM/android/hardware/common/*.aidl; do $AIDL --lang=ndk --structured --stability=vintf --version=2 -I $CM -o $G/src -h $G/include $f; done
CXX="$NDK/aarch64-linux-android34-clang++ -std=c++20 -O2 -fPIE -D__ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__ -Wno-unguarded-availability -Wno-deprecated-declarations -I$H/../composer/include -I$G/include"
objs=(); for f in $(find $G/src -name '*.cpp') $H/rhpower.cpp; do o=$H/out/o/${${f:t}%.cpp}-$RANDOM.o; ${=CXX} -c $f -o $o & objs+=$o; [[ $(jobs | wc -l) -ge 10 ]] && wait; done; wait
${=CXX} -pie -static-libstdc++ -o $OUT $objs ${LIBBINDER:?} -llog
ls -la $OUT
