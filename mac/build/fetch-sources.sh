#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# Downloads the `source` rows of inputs.tsv into $GOOGLEBOOK_WORK/downloads and checks each one.
set -euo pipefail
D=${GOOGLEBOOK_WORK:?}/downloads; mkdir -p "$D"
awk -F'\t' '$1 == "source" { print $2 "\t" $3 "\t" $5 }' "$(dirname "$0")/../inputs.tsv" | while IFS=$'\t' read -r name want url; do
  f=$D/$name
  [ -f "$f" ] || { curl -fL --retry 5 -sS -C - -o "$f.part" "$url"; mv "$f.part" "$f"; }
  [ "$(shasum -a 256 "$f" | cut -d' ' -f1)" = "$want" ] || { echo "$name: wrong hash. Delete $f and run setup.sh again" >&2; exit 1; }
  echo "$name ok"
done
