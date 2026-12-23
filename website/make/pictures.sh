#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# pictures.sh: makes the still pictures of website/assets again from the recordings and screenshots of this repository.
# mac-open.mp4 is the footage of the film's Mac, smaller. tablet-open.mp4 is a cut of a screen recording: showcase/make/film/inputs.sh makes it, as in/tablet-small.mp4. waves.svg comes from waves.py, and
# ../machines.json from machines.mjs, which draws the machines of the film. Needs ffmpeg with libwebp (or FFMPEG=...).
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."; out=website/assets
webp() { "${FFMPEG:-ffmpeg}" -v error -y "${@:1:$#-2}" -frames:v 1 -vf "scale=${*: -2:1}:flags=lanczos" -c:v libwebp -quality 86 -compression_level 6 -map_metadata -1 "$out/${*: -1}"; }
webp -ss 0.7 -i showcase/browser-return.mp4 1280:720 browser-poster.webp    # home.html starts the clip at the same moment (data-from)
"${FFMPEG:-ffmpeg}" -v error -y -i showcase/make/film/in/mac-open.mp4 -an -vf scale=768:432:flags=lanczos -map_metadata -1 -fflags +bitexact -flags:v +bitexact -c:v libx264 -preset veryslow -crf 23 -pix_fmt yuv420p -bsf:v filter_units=remove_types=6 -movflags +faststart $out/mac-open.mp4
webp -sseof -0.1 -i showcase/make/film/in/mac-open.mp4 768:432 mac-poster.webp
webp -i $out/tablet-open.mp4 640:400 tablet-poster.webp
webp -i docs/images/kano-welcome.png 960:600 pc-welcome.webp
webp -i docs/images/kano-setup.png 960:600 pc-setup.webp
wc -c $out/*.webp
