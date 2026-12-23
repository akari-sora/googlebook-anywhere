#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# film.sh [LANG...]: render the film, the three loops, one for each way to get the system, and the same three without words (default: en zh-TW zh-CN ja).
# Writes to showcase/, English without a suffix, the others as NAME.LANG.EXT:
#   film.mp4  film-poster.webp      the film, and its picture with a play mark
#   film-square.mp4                 the short square cut, only en and zh-TW and only with ONLY=square: it is for other places, not for this repository
#   way-web|way-app|way-pc .webp .mp4 -poster.webp      open a web page, install an app, install on a computer
#   card-web|card-app|card-pc .webp -still.webp         the same for a small place: only the machine, no words, one file for all languages, everything at its real speed
# The scenes are in film/film.js and film/ways.js, the machines around the footage in film/devices.js, the words in film/text.LANG.json, the numbers and
# addresses in film/numbers.json.
# Env: FILM_OUT (another folder than showcase/), CHROME (a Chromium headless binary), SHOWCASE_FONTS (fonts.sh fills it), FFMPEG, JOBS (browsers at the same time, 4),
#      FILM_WORK (pictures in between, about 3 GB per film; a run that was stopped goes on from them),
#      ONLY (film, square, ways, cards, one of the ways or cards by name, or end: a new end card on the film that is there, after a change of the address or of its words)
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; ff=${FFMPEG:-ffmpeg}; work=${FILM_WORK:-$(mktemp -d "${TMPDIR:-/tmp}/film.XXXXXX")}; [ $# -gt 0 ] || set -- en zh-TW zh-CN ja; out=${FILM_OUT:-$here/..}
python3 -I "$here/film/check.py"
render() { node "$here/film/render.mjs" --cut "$1" --lang "$2" --chrome "$CHROME" --fonts "$SHOWCASE_FONTS" --work "$work" --ffmpeg "$ff" --jobs "${JOBS:-4}" "${@:3}"; }
enc() { # CUT LANG FIRST COUNT OUT CRF: pictures to H.264, without the encoder's name
	"$ff" -v error -y -framerate 60 -start_number "$3" -i "$work/$1.$2/f%05d.png" -frames:v "$4" -map_metadata -1 -fflags +bitexact -flags:v +bitexact -vf scale=out_color_matrix=bt709:out_range=tv,setparams=colorspace=bt709:color_primaries=bt709:color_trc=bt709:range=tv -c:v libx264 -preset slower -crf "$6" -pix_fmt yuv420p -bsf:v filter_units=remove_types=6 "$5"; }
last() { "$ff" -v error -y "$@" -map_metadata -1 -map_metadata:s:v -1 -c copy -fflags +bitexact -movflags +faststart "$out/$name.mp4"; wc -c "$out/$name.mp4"; }
mp4() { # CUT LANG NAME CRF: the end card is a piece of its own, so that it can be changed without the rest
	local n c t=$work/$3 name=$3; n=$(find "$work/$1.$2" -name 'f*.png' | wc -l); n=$((n)); c=$(cat "$work/$1.$2/card")
	if [ "${ONLY:-}" = end ]; then "$ff" -v error -y -i "$out/$3.mp4" -c copy -frames:v "$c" "$t.1.mp4"; n=$(cat "$work/$1.$2/all"); else enc "$1" "$2" 1 "$c" "$t.1.mp4" "$4"; fi
	if [ "$n" = "$c" ]; then last -i "$t.1.mp4"; return; fi
	enc "$1" "$2" $((c + 1)) $((n - c)) "$t.2.mp4" "$4"; printf "file '%s'\n" "$t.1.mp4" "$t.2.mp4" > "$t.txt"; last -f concat -safe 0 -i "$t.txt"; }
want() { case ${ONLY:-} in ""|"$1") ;; ways) [[ $1 = way-* ]] ;; cards) [[ $1 = card-* ]] ;; *) false ;; esac; }
poster() { # CUT LANG SECOND NAME [WIDTH]; the seconds with two digits after the point
	render "$1" "$2" --stills "$3" --poster 1 --out "$work/poster"; "$ff" -v error -y -i "$work/poster/$1.$2.0$3.png" -vf "scale=${5:--1}:-1:flags=lanczos" -c:v libwebp -quality 86 -compression_level 6 "$out/$4.webp"; }
loop() { # CUT LANG NAME WIDTH BYTES: at the best quality that stays under BYTES; at a low one what faded away leaves traces
	local q; for q in 100 95 92 90 88 86 84 82 80 76 72; do "$ff" -v error -y -framerate 60 -i "$work/$1.$2/f%05d.png" -vf "fps=${WAY_FPS:-20},scale=$4:-2:flags=lanczos" -c:v libwebp_anim -quality $q -compression_level 6 -loop 0 "$out/$3.webp"; [ "$(wc -c < "$out/$3.webp")" -ge "$5" ] || break; done
	echo "quality $q: $(wc -c "$out/$3.webp")"; }
for lang; do
	s=.$lang; [ "$lang" != en ] || s=
	if [ "${ONLY:-}" = end ]; then # the scenes before it are taken from the film as it is
		for c in film square; do f=film$s; [ "$c" = film ] || f=film-square$s; [ -f "$out/$f.mp4" ] || continue; render "$c" "$lang" --part end; q=23; [ "$c" = film ] || q=20; mp4 "$c" "$lang" "$f" "${CRF:-$q}"; done; continue
	fi
	if want film; then render film "$lang" --check 1; render film "$lang"; mp4 film "$lang" "film$s" "${CRF:-23}"; poster film "$lang" 4.40 "film-poster$s"; fi
	case $lang in en|zh-TW) if [ "${ONLY:-}" = square ]; then render square "$lang" --check 1; render square "$lang"; mp4 square "$lang" "film-square$s" "${CRF:-20}"; fi ;; esac
	for w in way-web way-app way-pc; do if want $w; then
		render $w "$lang" --check 1; render $w "$lang"; mp4 $w "$lang" "$w$s" "${CRF:-20}"; at=0.00; [ $w != way-pc ] || at=5.40; poster $w "$lang" $at "$w-poster$s"; loop $w "$lang" "$w$s" "${WAY_WIDTH:-960}" "${WAY_BYTES:-900000}"
	fi; done
done
for c in card-web card-app card-pc; do if want $c; then render $c en; at=0.00; [ $c != card-pc ] || at=4.00; poster $c en $at $c-still 800; loop $c en $c 800 "${CARD_BYTES:-700000}"; fi; done
echo "pictures in $work"
