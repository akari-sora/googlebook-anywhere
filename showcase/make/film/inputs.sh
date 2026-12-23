#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# inputs.sh RETURN_RUN TABLET_START TABLET_CHROME MAC_START SECOND: make the footage in film/in/ from the raw recordings. film.sh only needs film/in/,
# so this is for new recordings, and for the one file of film/in/ that is not in this repository:
#   tablet-start.mp4   the first seconds of the app on the tablet, with the start picture of Google's system. It is made here, from TABLET_START, and it
#                      is not kept in Git: that picture is shown only where "Not an official Google project" stands beside it, never as a file of its own.
# Not made here: mac-open.mp4, recorded inside Android in the virtual machine of the Mac app: the lock screen, and after the PIN, which is cut out,
# the desktop with Chrome open. And start-page.LANG.webp, pictures of the browser version's start page at its second step, with the browser in the same language, 1060 to
# 1136 pixels wide and 16:9, at twice the pixels. "zone" in text.LANG.json says where on them the field for the file lies.
# Real time everywhere: a speed-up happens in film.js, and the film says so.
#   RETURN_RUN      a run of record.mjs on the page for a web address: a later visit, then a click on Settings; the one of 7 whose marks.first_frame is nearest to the median
#   TABLET_START    a screen recording of the tablet, 2560x1600: the app from its start to the desktop
#   TABLET_CHROME   another one: a tap on Chrome, an address, the page
#   MAC_START       a screen recording of a Mac, 1920x1080: the Mac app opened from off, until its login screen. Behind the app a plain window covers the desktop.
#                   Which start it is, the rule for choosing it and every other start: ../../results/2026-12-24-mac-film-starts.json
#   SECOND          the moment of that recording at which the app had been open for 0.3 s, so that its window is fully there (WIN in ways.js)
# Needs Python 3, Node 22 or newer and ffmpeg. Env: CHROME (a Chromium headless binary), SHOWCASE_FONTS (fonts.sh fills it), FFMPEG
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; ff=${FFMPEG:-ffmpeg}; mkdir -p "$here/in"; t=$(mktemp -d "${TMPDIR:-/tmp}/film-in.XXXXXX")
X=(-map_metadata -1 -fflags +bitexact -flags:v +bitexact -c:v libx264 -preset veryslow -pix_fmt yuv420p -bsf:v filter_units=remove_types=6 -movflags +faststart)
P=scale=1600:1000:flags=lanczos:out_color_matrix=bt709:out_range=tv,setparams=colorspace=bt709:color_primaries=bt709:color_trc=bt709:range=tv
visit() { # RUN SECONDS FPS NAME CRF: a later visit from the moment the page is opened
	python3 -I "$here/../scenes.py" return "$1" "$2" | python3 -I -c 'import json,sys; s=json.load(sys.stdin); s.update(fps=int(sys.argv[1]), tail=0); json.dump(s, sys.stdout)' "$3" > "$t/$4.json"
	node "$here/../compose.mjs" --chrome "$CHROME" --scene "$t/$4.json" --fonts "$SHOWCASE_FONTS" --out "$t/$4"
	"$ff" -v error -y -framerate "$3" -i "$t/$4/c%05d.png" "${X[@]}" -crf "$5" "$here/in/$4.mp4"; }
visit "$1" 1.5 60 first-picture 19; visit "$1" 8.4 30 return 20 # the first for the start of the film; the second until Settings shows its content
# the tablet: the start of the system, and Chrome from the tap to the page. Left out is the login between them, and in the middle of the second
# clip the time of the line in which Chrome says that it loads flags from a file; our app sets one of them. There the picture dissolves (from 5.4 to 5.8 s, film.js cuts around it)
"$ff" -v error -y -i "$2" -an -vf "fps=30,trim=3.9:7.1,setpts=PTS-STARTPTS,$P" "${X[@]}" -crf 20 "$here/in/tablet-start.mp4"
"$ff" -v error -y -i "$3" -an -filter_complex "[0:v]fps=30,split[a][b];[a]trim=2.3:7.7,setpts=PTS-STARTPTS,tpad=stop_mode=clone:stop_duration=0.4[c];[b]trim=16.1:20.6,setpts=PTS-STARTPTS,tpad=start_mode=clone:start_duration=0.4[d];[c][d]xfade=transition=fade:duration=0.4:offset=5.4,$P" "${X[@]}" -crf 20 "$here/in/tablet-open.mp4"
# the same again for the small tablet of the website: 640x400, 9.43 s like the clip it replaces, first picture the desktop
"$ff" -v error -y -i "$3" -an -filter_complex "[0:v]fps=30,split[a][b];[a]trim=2.7:7.2,setpts=PTS-STARTPTS,tpad=stop_mode=clone:stop_duration=0.3[c];[b]trim=16.5:21.13,setpts=PTS-STARTPTS,tpad=start_mode=clone:start_duration=0.3[d];[c][d]xfade=transition=fade:duration=0.3:offset=4.5,${P/1600:1000/640:400}" "${X[@]}" -crf 25 "$here/in/tablet-small.mp4"
# the Mac app: only its own window, in real time, 6.4 s
"$ff" -v error -y -i "$4" -an -vf "fps=30,trim=$5:duration=6.4,setpts=PTS-STARTPTS,crop=1536:896:6:34,setparams=colorspace=bt709:color_primaries=bt709:color_trc=bt709:range=tv" "${X[@]}" -crf 18 "$here/in/mac-start.mp4"
"$ff" -v error -y -sseof -0.1 -i "$here/in/tablet-open.mp4" -frames:v 1 -c:v libwebp -quality 92 -compression_level 6 "$here/in/tablet-page.webp"
wc -c "$here"/in/*
echo "pictures in between in $t: that folder can be deleted"
