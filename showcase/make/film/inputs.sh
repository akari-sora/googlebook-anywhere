#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# inputs.sh RETURN_RUN TABLET_START TABLET_CHROME: make the footage in film/in/ from the raw recordings. film.sh only needs film/in/,
# so this is for new recordings. Real time everywhere: a speed-up happens in film.js, and the film says so.
#   RETURN_RUN      a run of record.mjs --do return, the one nearest to the median of the benchmark
#   TABLET_START    a screen recording of the tablet, 2560x1600: the app from its start to the desktop
#   TABLET_CHROME   another one: a tap on Chrome, an address, the page
# Env: CHROME (a Chromium headless binary), SHOWCASE_FONTS (fonts.sh fills it), FFMPEG
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; ff=${FFMPEG:-ffmpeg}; mkdir -p "$here/in"; t=$(mktemp -d "${TMPDIR:-/tmp}/film-in.XXXXXX")
X=(-map_metadata -1 -fflags +bitexact -flags:v +bitexact -c:v libx264 -preset veryslow -pix_fmt yuv420p -bsf:v filter_units=remove_types=6 -movflags +faststart)
P=scale=1600:1000:flags=lanczos:out_color_matrix=bt709:out_range=tv,setparams=colorspace=bt709:color_primaries=bt709:color_trc=bt709:range=tv
python3 -I "$here/../scenes.py" return "$1" 1.5 | python3 -I -c 'import json,sys; s=json.load(sys.stdin); s.update(fps=60, tail=0); json.dump(s, sys.stdout)' > "$t/scene.json"
node "$here/../compose.mjs" --chrome "$CHROME" --scene "$t/scene.json" --fonts "$SHOWCASE_FONTS" --out "$t/first"
"$ff" -v error -y -framerate 60 -i "$t/first/c%05d.png" "${X[@]}" -crf 19 "$here/in/first-picture.mp4"
# the tablet: the start of the system, and Chrome from the tap to the page. Left out is the login between them, and in the middle of the second
# clip the time in which Chrome shows a line about our test settings; there the picture dissolves (from 5.4 to 5.8 s, film.js cuts around it)
"$ff" -v error -y -i "$2" -an -vf "fps=30,trim=3.9:7.1,setpts=PTS-STARTPTS,$P" "${X[@]}" -crf 20 "$here/in/tablet-start.mp4"
"$ff" -v error -y -i "$3" -an -filter_complex "[0:v]fps=30,split[a][b];[a]trim=2.3:7.7,setpts=PTS-STARTPTS,tpad=stop_mode=clone:stop_duration=0.4[c];[b]trim=16.1:20.6,setpts=PTS-STARTPTS,tpad=start_mode=clone:start_duration=0.4[d];[c][d]xfade=transition=fade:duration=0.4:offset=5.4,$P" "${X[@]}" -crf 20 "$here/in/tablet-open.mp4"
# the same again for the small tablet of the website: 640x400, 9.43 s like the clip it replaces, first picture the desktop
"$ff" -v error -y -i "$3" -an -filter_complex "[0:v]fps=30,split[a][b];[a]trim=2.7:7.2,setpts=PTS-STARTPTS,tpad=stop_mode=clone:stop_duration=0.3[c];[b]trim=16.5:21.13,setpts=PTS-STARTPTS,tpad=start_mode=clone:start_duration=0.3[d];[c][d]xfade=transition=fade:duration=0.3:offset=4.5,${P/1600:1000/640:400}" "${X[@]}" -crf 25 "$here/in/tablet-small.mp4"
"$ff" -v error -y -sseof -0.1 -i "$here/in/tablet-open.mp4" -frames:v 1 -c:v libwebp -quality 92 -compression_level 6 "$here/in/tablet-page.webp"
wc -c "$here"/in/*
