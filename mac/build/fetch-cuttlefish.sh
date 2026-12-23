#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# Android's own virtual device ("Cuttlefish", AOSP build 16373615) has open versions of the hardware services the VM needs: display, sound,
# Bluetooth, key storage in software. This fetches its image, checks it, keeps the few files we use and deletes the rest.
# From the gbos-vm checkout, after build-tools.sh.
set -euo pipefail
umask 077
W=${GOOGLEBOOK_WORK:?} D=$W/downloads
CF=aosp_cf_arm64_only_phone-img-16373615.zip
[ ! -f "$W/cuttlefish/manifest.json" ] || exit 0
# the public build page hands out an address that is valid for a short time
url=$("$W/env/bin/python" -I -c "
import json, re, urllib.request
page = urllib.request.urlopen('https://ci.android.com/builds/submitted/16373615/aosp_cf_arm64_only_phone-userdebug/latest/$CF', timeout=30).read(1 << 20).decode()
print(json.loads(re.search(r'var JSVariables = (\{.*?\});', page).group(1))['artifactUrl'])")
[ -f "$D/$CF" ] || { curl -fL --retry 5 -sS -C - -o "$D/$CF.part" "$url"; mv "$D/$CF.part" "$D/$CF"; }
[ "$(shasum -a 256 "$D/$CF" | cut -d' ' -f1)" = "$(awk -F'\t' -v n=$CF '$2 == n { print $3 }' "$(dirname "$0")/../inputs.tsv")" ] || { echo "$CF: wrong hash" >&2; exit 1; }
"$W/env/bin/python" tools/unpack_cuttlefish.py "$D/$CF" "$W/cuttlefish"
rm -f "$D/$CF"
