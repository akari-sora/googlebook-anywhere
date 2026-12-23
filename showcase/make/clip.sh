#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# clip.sh NAME WEBP_WIDTH WEBP_FPS KIND RUN...: compose a clip and write ../NAME.mp4 (full size) and ../NAME.webp (for the page).
# The .webp loops, so it starts with the last picture: a page that does not play it shows the result, not a black screen.
# STILL=SECONDS starts the loop at another moment of the clip, for a still that shows more than the end does.
# Env: CHROME (a Chromium headless binary), SHOWCASE_FONTS (fonts.sh fills it), FFMPEG, WEBP_QUALITY (70), CRF (21), STILL, OUT (another folder than showcase/).
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; name=$1 width=$2 fps=$3 out=${OUT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}; shift 3
t=$(mktemp -d "${TMPDIR:-/tmp}/clip.XXXXXX"); python3 -I "$here/scenes.py" "$@" > "$t/scene.json"
read -r rate end < <(python3 -I -c 'import json,sys; s=json.load(open(sys.argv[1])); print(s["fps"], s["seconds"])' "$t/scene.json")
still=${STILL:-$end}
node "$here/compose.mjs" --chrome "$CHROME" --scene "$t/scene.json" --fonts "$SHOWCASE_FONTS" --out "$t/pictures"
ff=${FFMPEG:-ffmpeg}; F=("$ff" -v error -y -framerate "$rate" -i "$t/pictures/c%05d.png" -map_metadata -1 -fflags +bitexact -flags:v +bitexact)
"${F[@]}" -vf scale=out_color_matrix=bt709:out_range=tv,setparams=colorspace=bt709:color_primaries=bt709:color_trc=bt709:range=tv -c:v libx264 -preset veryslow -crf "${CRF:-21}" -pix_fmt yuv420p -bsf:v filter_units=remove_types=6 "$t/clip.mp4"
"$ff" -v error -y -i "$t/clip.mp4" -map_metadata -1 -map_metadata:s:v -1 -c copy -fflags +bitexact -movflags +faststart "$out/$name.mp4" # without the encoder's name
"${F[@]}" -filter_complex "split[a][b];[a]trim=start=$still,setpts=PTS-STARTPTS[z];[b]trim=end=$still,setpts=PTS-STARTPTS[r];[z][r]concat,fps=$fps:round=up,scale=$width:-2:flags=lanczos" -c:v libwebp_anim -quality "${WEBP_QUALITY:-70}" -compression_level 6 -loop 0 "$out/$name.webp"
echo "$name: $(wc -c < "$out/$name.mp4") $(wc -c < "$out/$name.webp") bytes; pictures in $t/pictures"
