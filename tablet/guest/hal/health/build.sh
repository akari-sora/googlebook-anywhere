#!/bin/zsh
# Build rh-health (AIDL health V3) from the PUBLIC frozen AIDL with NDK-only tooling.
set -e; H=${0:A:h}; OUT=${1:?out binary}; SRC=${AIDLSRC:?}
SDK=${ANDROID_HOME:-$HOME/Library/Android/sdk}; NDK=$SDK/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64/bin; AIDL=$SDK/build-tools/36.0.0/aidl
V=$SRC/health_aidl/aidl_api/android.hardware.health/3; G=$H/out/gen; rm -rf $H/out; mkdir -p $G/src $G/include $H/out/o
for f in $V/android/hardware/health/*.aidl; do $AIDL --lang=ndk --structured --stability=vintf --version=3 --hash=$(cat $V/.hash) -I $V -o $G/src -h $G/include $f; done
CXX="$NDK/aarch64-linux-android34-clang++ -std=c++20 -O2 -fPIE -D__ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__ -Wno-unguarded-availability -Wno-deprecated-declarations -I$H/../composer/include -I$G/include"
objs=(); for f in $(find $G/src -name '*.cpp') $H/rhhealth.cpp; do o=$H/out/o/${${f:t}%.cpp}-$RANDOM.o; ${=CXX} -c $f -o $o & objs+=$o; [[ $(jobs | wc -l) -ge 10 ]] && wait; done; wait
${=CXX} -pie -static-libstdc++ -o $OUT $objs ${LIBBINDER:?} -llog
ls -la $OUT
