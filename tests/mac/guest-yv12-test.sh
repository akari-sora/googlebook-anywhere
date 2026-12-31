#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The YV12 check of guest-yv12-test.c, re-runnable. spv.h is not kept in the repository: it is made here from
# guest-yv12-test.comp with the glslc of the pinned NDK, then the program is built for the guest with the same NDK.
#   tests/mac/guest-yv12-test.sh             build only (needs ANDROID_NDK: `source $GB_HVF_ROOT/toolchain/env.sh`)
#   tests/mac/guest-yv12-test.sh SERIAL      build, then run it in a running VM over adb (gbos-run ... --adb-port PORT,
#                                            `adb connect 127.0.0.1:PORT`, SERIAL is 127.0.0.1:PORT)
# The widths: 2304 (a multiple of 64), and video sizes whose rows are not: 1080x1920, 720x1280, 854x480.
# 720x1280 is expected to fail, and does not count. By calculation, not yet seen in a machine: rows there are 736 and 368 bytes in Android,
# but the Mac's Vulkan (MoltenVK) aligns the rows of all planes by one number, and none gives both. If Metal aligns to 16, widths of 360,
# 848 and 2160 fail for the same reason.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
NDK=${ANDROID_NDK:?source the tool chain first: . \$GB_HVF_ROOT/toolchain/env.sh}
GLSLC=$(ls "$NDK"/shader-tools/*/glslc 2>/dev/null | head -1); [ -x "$GLSLC" ] || { echo "no glslc in $NDK/shader-tools"; exit 1; }
CC=$NDK/toolchains/llvm/prebuilt/darwin-x86_64/bin/aarch64-linux-android31-clang
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
{ echo 'static const uint32_t spv[] ='; "$GLSLC" --target-env=vulkan1.1 -mfmt=c -o - "$HERE/guest-yv12-test.comp"; echo ';'; } > "$T/spv.h"
"$CC" -O2 -Wall -I "$T" -o "$T/guest-yv12-test" "$HERE/guest-yv12-test.c" -lvulkan -landroid || { echo "FAIL guest-yv12-test.c does not build"; exit 1; }
echo "PASS guest-yv12-test.c builds"
[ $# -ge 1 ] || exit 0
adb -s "$1" push "$T/guest-yv12-test" /data/local/tmp/guest-yv12-test >/dev/null
fail=0; expected=720x1280
for size in "2304 1208" "1080 1920" "720 1280" "854 480"; do
	if adb -s "$1" shell /data/local/tmp/guest-yv12-test $size > "$T/out" 2>&1 && grep -q 'YV12_SAMPLING PASS' "$T/out"
	then echo "PASS YV12 ${size/ /x}"
	elif [ "${size/ /x}" = "$expected" ]; then echo "EXPECTED YV12 ${size/ /x} fails, as the first lines of this script say"
	else echo "FAIL YV12 ${size/ /x}"; sed 's/^/    /' "$T/out"; fail=1; fi
done
adb -s "$1" shell rm -f /data/local/tmp/guest-yv12-test
exit $fail
