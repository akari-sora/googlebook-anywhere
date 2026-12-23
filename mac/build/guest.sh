#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# The Android side: Mesa (OpenGL ES and Vulkan for the VM's graphics card), the pointer helper and the policy tool, with gbos-vm's own
# build-guest.sh. No download in here: Mesa's sub-projects come from the checked files. From the gbos-vm checkout, after host.sh.
set -euo pipefail
W=${GOOGLEBOOK_WORK:?}
M=$W/src/mesa-26.2.4
[ -d "$M/subprojects" ] || tar -xf "$W/downloads/mesa-26.2.4.tar.xz" -C "$W/src"
mkdir -p "$M/subprojects/packagecache"
cp "$W"/downloads/{expat-2.5.0.tar.bz2,expat_2.5.0-3_patch.zip,libdrm-2.4.133.tar.xz} "$M/subprojects/packagecache/"
export PATH="$W/tools/pkgconf/bin:$W/env/bin:$PATH"
bash build-guest.sh
