#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# The Mac side: the patched virglrenderer, UTM's QEMU library pointed at it, the launcher, the runner and the app. Runs gbos-vm's own
# build-host.sh, then adds three patches of ours. From the gbos-vm checkout, with GOOGLEBOOK_WORK and work/UTM-beta/UTM.app in place.
set -euo pipefail
W=${GOOGLEBOOK_WORK:?}
HERE=$(cd "$(dirname "$0")/.." && pwd)
export MACOSX_DEPLOYMENT_TARGET=${MACOSX_DEPLOYMENT_TARGET:-14.0} UTM_BETA_APP="$W/UTM-beta/UTM.app"
export PATH="$W/tools/pkgconf/bin:$W/tools/erofs/bin:$W/tools/e2fsprogs/sbin:$W/env/bin:$PATH"
(. ./lib.sh   # gbos-vm's own fetch, at its own commits
for n in virglrenderer:VIRGL libepoxy:EPOXY CocoaSpice:COCOASPICE; do
	d=$W/src/${n%:*} repo=${n#*:}_REPO commit=${n#*:}_COMMIT; checkout "${!repo}" "${!commit}" "$d"
	[ "$(git -C "$d" archive "${!commit}" | shasum -a 256 | cut -d' ' -f1)" = "$(awk -F'\t' -v n="${n%:*}" '$1 == "git" && $2 == n { print $3 }' "$HERE/inputs.tsv")" ] || { echo "${n%:*}: wrong hash" >&2; exit 1; }
done)
GBOS_VIEWER_LATER=1 bash build-host.sh
patched() { git -C "$W/src/$1" apply --reverse --check "$HERE/patches/$2" 2>/dev/null || git -C "$W/src/$1" apply "$HERE/patches/$2"; }
# Both change the same lines, so with the second one there, both are.
git -C "$W/src/virglrenderer" apply --reverse --check "$HERE/patches/virglrenderer-yv12.patch" 2>/dev/null || {
	patched virglrenderer virglrenderer-metal-row-pitch.patch      # Metal picks the row length of a shared picture itself
	patched virglrenderer virglrenderer-yv12.patch                 # three-plane video frames, shared and checked plane by plane
}
ninja -C "$W/build/virglrenderer" >/dev/null
cp "$W/build/virglrenderer/src/libvirglrenderer.1.dylib" "$W/build/virglrenderer/server/virgl_render_server" "$W/host/"
patched CocoaSpice cocoaspice-frame-log.patch                  # the app knows when the login screen stands still; and a log for measuring
python3 host/build_viewer.py "$W/src/CocoaSpice" "$UTM_BETA_APP/Contents/Frameworks" host/viewer.m "$W/host" "$W" >/dev/null
ls -l "$W/host"
