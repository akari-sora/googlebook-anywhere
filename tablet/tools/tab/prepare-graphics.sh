#!/bin/zsh
# Build the graphics update for a retained Tab root.
set -eu
ROOT=${0:A:h:h:h}
OUT=${1:?vendor output directory}
VENDOR="$ROOT/guest/vendor"
mkdir -p "$OUT/etc/"{init,vintf,rh,selinux}
sed 's/RH_DISPLAY .*/RH_DISPLAY 2560x1600@60/' "$VENDOR/etc/init/rh-graphics.rc" > "$OUT/etc/init/rh-graphics.rc"
print -r -- '    setenv RH_GRAPHICS_BACKEND ahb' >> "$OUT/etc/init/rh-graphics.rc"
sed 's|<instance>rehost</instance>|<instance>rehosttab</instance>|' "$VENDOR/etc/vintf/manifest.xml" > "$OUT/etc/vintf/manifest.xml"
sed 's|^mapper/rehost[[:blank:]]|mapper/rehosttab |' "$VENDOR/etc/selinux/vendor_service_contexts" \
    > "$OUT/etc/selinux/vendor_service_contexts"
sed -e '/^ro.kernel.version=/d' -e '/^ro.hardware.egl=/d' -e '/^ro.hardware.gralloc=exynos9810$/d' \
    "$VENDOR/etc/rh/override.prop" > "$OUT/etc/rh/override.prop"
# The optional shader warmup aborts while importing its 384x384 host AHardwareBuffer.
printf '%s\n' 'ro.hardware.egl=adreno' 'import /vendor/etc/rh/tab-vulkan.prop' \
    'service.sf.prime_shader_cache=false' >> "$OUT/etc/rh/override.prop"
"$ROOT/guest/hal/graphics/build.sh" "$OUT"
/bin/zsh "$ROOT/guest/hal/gralloc/build-tab-mapper.sh" "$OUT"
python3.14 -B "$ROOT/tools/tab/check-graphics.py" "$OUT"
