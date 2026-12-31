#!/bin/zsh
# Build rh-graphics (composer3 V3 + allocator V2 in one process, see rhgraphics.cpp) and mapper.rehost.so.
# NDK bindings are generated from the PUBLIC frozen AIDL (composer3 V3, allocator V2, graphics.common V6, common V2).
set -e; H=${0:A:h}; OUTDIR=${1:?vendor dir}; SRC=${AIDLSRC:?}
SDK=${ANDROID_HOME:-$HOME/Library/Android/sdk}; NDK=$SDK/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64/bin; AIDL=$SDK/build-tools/36.0.0/aidl
C3=$SRC/graphics_composer_aidl/aidl_api/android.hardware.graphics.composer3/3; AL=$SRC/graphics_allocator_aidl/aidl_api/android.hardware.graphics.allocator/2
GC=$SRC/graphics_common_aidl; CM=$SRC/common_aidl/aidl_api/android.hardware.common/2
G=$H/out/gen; rm -rf $H/out; mkdir -p $G/src $G/include $H/out/o
for f in $C3/android/hardware/graphics/composer3/*.aidl; do $AIDL --lang=ndk --structured --stability=vintf --version=3 --hash=$(cat $C3/.hash) -I $C3 -I $GC -I $CM -o $G/src -h $G/include $f; done
for f in $AL/android/hardware/graphics/allocator/*.aidl; do $AIDL --lang=ndk --structured --stability=vintf --version=2 --hash=$(cat $AL/.hash) -I $AL -I $GC -I $CM -o $G/src -h $G/include $f; done
for f in $GC/android/hardware/graphics/common/*.aidl; do $AIDL --lang=ndk --structured --stability=vintf --version=6 -I $GC -I $CM -o $G/src -h $G/include $f; done
for f in $CM/android/hardware/common/*.aidl; do $AIDL --lang=ndk --structured --stability=vintf --version=2 -I $CM -o $G/src -h $G/include $f; done
INC=(-I$H/../composer/include -I$H/../gralloc/include -I$G/include)
CXX="$NDK/aarch64-linux-android34-clang++ -std=c++20 -O2 -fPIE -D__ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__ -Wno-unguarded-availability -Wno-deprecated-declarations"
LIBBINDER=${LIBBINDER:?}
objs=(); for f in $(find $G/src -name '*.cpp') $H/rhgraphics.cpp $H/bridge.cpp; do o=$H/out/o/${${f:t}%.cpp}-$RANDOM.o; ${=CXX} $INC -c $f -o $o & objs+=$o; [[ $(jobs | wc -l) -ge 10 ]] && wait; done; wait
mkdir -p $OUTDIR/bin/hw $OUTDIR/lib64/hw
${=CXX} -pie -static-libstdc++ -o $OUTDIR/bin/hw/rh-graphics $objs $LIBBINDER -llog -ldl
# the mapper loads into every guest process via sphal: static libc++, only libc/libm/libdl/liblog
${=CXX} -fPIC -shared -static-libstdc++ -Wl,--version-script=$H/../gralloc/mapper.map $INC -o $OUTDIR/lib64/hw/mapper.rehost.so $H/../gralloc/rhmapper.cpp -llog -ldl
ls -la $OUTDIR/bin/hw/rh-graphics $OUTDIR/lib64/hw/mapper.rehost.so
