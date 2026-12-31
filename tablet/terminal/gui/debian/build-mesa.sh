#!/bin/sh
# Build Mesa 26.2.6 for the Terminal's Debian (arm64, glibc) with Turnip on the KGSL kernel interface and zink,
# installed under PREFIX (default /opt/rh-mesa). Debian's own Mesa (25.0.7) has Turnip only for the msm DRM
# interface, which an Android app cannot reach; KGSL (/dev/kgsl-3d0) it can.
#
#   build-mesa.sh [PREFIX] [WORKDIR]      run as root inside the Debian instance (apt for build dependencies)
#
# Source pin: the same release archive and SHA-256 as tools/inputs/turnip/pins.sh (MESA_*). meson comes from the
# pinned wheel (Debian 13's meson is older than Mesa 26 accepts); everything else from Debian 13 packages.
# Output: PREFIX/lib/libvulkan_freedreno.so + share/vulkan/icd.d/freedreno_icd.*.json (Turnip), PREFIX/lib/dri
# (zink), libEGL_mesa/libGLX_mesa/libgbm + glvnd vendor json. tools/inputs row: terminal-gui-mesa.
set -eu
PREFIX=${1:-/opt/rh-mesa}
W=${2:-/var/tmp/rh-mesa-build}
MESA_VER=26.2.6
MESA_URL=https://archive.mesa3d.org/mesa-$MESA_VER.tar.xz
MESA_SHA=b9436b3e1a8be76fbd4823dc884f90596ab7c6ac5e1867a305e66ffccfb31a92
MESON_URL=https://files.pythonhosted.org/packages/57/99/36cd25f9598eef70db97577440a70a360af505f6f01c2338a18d1556079c/meson-1.12.1-py3-none-any.whl
MESON_SHA=930bc7542cbd9f57009e182fd014eba48cf1a0180a7b9006d2d32d8f168d8b02
say() { echo "build-mesa: $*"; }
deps="build-essential pkg-config ninja-build python3 python3-mako python3-yaml python3-packaging bison flex
      glslang-tools libdrm-dev libexpat1-dev zlib1g-dev libzstd-dev libwayland-dev wayland-protocols libwayland-egl-backend-dev
      libx11-dev libx11-xcb-dev libxext-dev libxfixes-dev libxcb-glx0-dev libxcb-shm0-dev libxcb-dri3-dev
      libxcb-present-dev libxcb-sync-dev libxcb-randr0-dev libxcb-xfixes0-dev libxshmfence-dev libxrandr-dev
      libxxf86vm-dev libglvnd-dev libxml2-dev curl ca-certificates xz-utils"
missing=
for p in $deps; do dpkg -s "$p" >/dev/null 2>&1 || missing="$missing $p"; done
if [ -n "$missing" ]; then
    say "apt:$missing"
    apt-get update -q >/dev/null
    DEBIAN_FRONTEND=noninteractive apt-get install -y -q --no-install-recommends $missing >/dev/null
fi
mkdir -p "$W" && cd "$W"
fetch() {  # fetch URL SHA FILE
    [ -f "$3" ] && echo "$2  $3" | sha256sum -c --quiet 2>/dev/null && return 0
    curl -fsSL -o "$3.part" "$1"
    echo "$2  $3.part" | sha256sum -c --quiet || { echo "sha256 mismatch: $1" >&2; exit 1; }
    mv "$3.part" "$3"
}
fetch "$MESA_URL" "$MESA_SHA" mesa-$MESA_VER.tar.xz
fetch "$MESON_URL" "$MESON_SHA" meson-1.12.1-py3-none-any.whl
[ -d mesa-$MESA_VER ] || tar xJf mesa-$MESA_VER.tar.xz
# The wheel unpacked; meson's own internal commands (run by ninja) import it too, so PYTHONPATH stays exported.
[ -d meson-1.12.1 ] || python3 -m zipfile -e meson-1.12.1-py3-none-any.whl meson-1.12.1
export PYTHONPATH=$W/meson-1.12.1
MESON="python3 -m mesonbuild.mesonmain"
export SOURCE_DATE_EPOCH=1761696000 LC_ALL=C.UTF-8
rm -rf build
$MESON setup build mesa-$MESA_VER --prefix="$PREFIX" --libdir=lib -Dbuildtype=release -Db_ndebug=true \
    -Dplatforms=x11,wayland -Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl,msm -Dgallium-drivers=zink \
    -Dglvnd=enabled -Dglx=dri -Degl=enabled -Dgbm=enabled -Dgles1=disabled -Dgles2=enabled -Dopengl=true \
    -Dllvm=disabled -Dvulkan-layers= -Dtools= -Dvideo-codecs= -Dlibunwind=disabled -Dvalgrind=disabled \
    -Dbuild-tests=false -Dxmlconfig=disabled -Dzstd=enabled --wrap-mode=nodownload > meson-setup.log 2>&1 || { tail -40 meson-setup.log; exit 1; }
say "configured; building with $(nproc) jobs"
t0=$(date +%s)
ninja -C build -j"$(nproc)" > ninja.log 2>&1 || { tail -40 ninja.log; exit 1; }
say "built in $(( $(date +%s) - t0 )) s"
rm -rf "$PREFIX"
ninja -C build install > install.log 2>&1 || { tail -20 install.log; exit 1; }
strip --strip-debug "$PREFIX"/lib/*.so* "$PREFIX"/lib/dri/*.so 2>/dev/null || true
ls -la "$PREFIX/lib" "$PREFIX/share/vulkan/icd.d"
du -sh "$PREFIX"
