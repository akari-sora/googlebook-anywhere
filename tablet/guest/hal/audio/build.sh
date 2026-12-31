#!/bin/zsh
# Build librhsoundhal.so (AIDL audio core V4 + effect V4; inputs aidlsrc and aidlsrc-audio) with NDK-only tooling.
#   guest/hal/audio/build.sh OUT.so      env: AIDLSRC, AIDLSRC_AUDIO (beside it), LIBBINDER (the image's libbinder_ndk.so), ANDROID_HOME, NDK_VER
set -e; H=${0:A:h}; OUT=${1:?out library}; SRC=${AIDLSRC:?the aidlsrc input}; A=${AIDLSRC_AUDIO:-${SRC:h}/aidlsrc-audio}
SDK=${ANDROID_HOME:-$HOME/Library/Android/sdk}; NDK=$SDK/ndk/${NDK_VER:-28.2.13676358}/toolchains/llvm/prebuilt/darwin-x86_64/bin; AIDL=$SDK/build-tools/36.0.0/aidl
FQ=$SRC/fmq_aidl/aidl_api/android.hardware.common.fmq/1; CM=$SRC/common_aidl/aidl_api/android.hardware.common/2
I=(-I $FQ -I $CM); for d in types eraser common core sounddose effect; do I+=(-I $A/$d); done
W=$(mktemp -d); mkdir -p $W/gen/src $W/gen/include $W/o; export LC_ALL=C   # the same order of files on every host
gen() { $AIDL --lang=ndk --structured --stability=vintf --min_sdk_version=34 --version=$1 --hash=$(tail -1 $2/.hash) \
    $I -o $W/gen/src -h $W/gen/include $(find $2 -name '*.aidl'); }
gen 1 $FQ; gen 2 $CM; gen 5 $A/types; gen 2 $A/eraser; gen 5 $A/common; gen 4 $A/core; gen 4 $A/sounddose; gen 4 $A/effect
CXX=($NDK/aarch64-linux-android34-clang++ -std=c++20 -Os -fPIC -fvisibility=hidden -ffunction-sections -fdata-sections
    -D__ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__ -Wno-unguarded-availability -Wno-deprecated-declarations
    -ffile-prefix-map=$W=. -ffile-prefix-map=${H:h:h:h}=.   # else the folder names of this build are in the library
    -I$H/../composer/include -I$W/gen/include)
{ find $W/gen/src -name '*.cpp'; echo $H/rhsound.cpp; } | xargs -P 8 -I{} sh -c \
    'f=$1; shift; o=$(echo "$f" | sed "s|.*/gen/src/||; s|.*/rhsound.cpp|rhsound.cpp|; s|/|_|g"); "$@" -c "$f" -o "'$W'/o/$o.o"' _ {} $CXX
$CXX -shared -static-libstdc++ -Wl,--gc-sections -Wl,--exclude-libs,ALL -Wl,-Bsymbolic -Wl,-soname,librhsoundhal.so -Wl,--no-undefined -Wl,-s \
    -o $OUT $W/o/*.o ${LIBBINDER:?the image\'s libbinder_ndk.so} -llog
ls -la $OUT
