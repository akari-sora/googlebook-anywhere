#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# app-times.sh: how long apps take to open on a later visit, from the first save and from the second one, by turns.
#   GL=chip CHROME=<browser binary> FIRST=<profile closed right after the first save> SECOND=<profile with the second save> [BASE=http://127.0.0.1:8498] [OUT=run/apps] [APPS="settings files photos"] web/bench/app-times.sh [ROUNDS]
# One click 1.5 s after the first picture, nothing recorded, every visit a new browser. OUT/results.json has every run, in ms after the click:
#   open  more than 20 % of the window's area changed (the app's start picture)
#   done  from then on that area stays within 2 % of what it is 30 s after the click: small text may still be missing
#   last  its last change at all: the window is complete
# A few visits from one first save say little: Settings took 11 to 20 s in 22 visits from three of them. Run this for several, each from a start of its own.
# Look at the pictures before you believe a number: Photos ends at its wish to sign in, and the taskbar's icons move when an app is open.
# The area is x 28 to 163, y 12 to 87 of the picture at 192x108: where these apps open. The pictures in OUT/*/eval.txt show it.
set -u; cd "$(dirname "$0")/.." || exit 1; C=${CHROME:?}; : "${FIRST:?}" "${SECOND:?}"; O=${OUT:-run/apps} APPS=${APPS:-settings files photos}; mkdir -p "$O"
URL="${BASE:-http://127.0.0.1:8498}/?cpus=8&image=own&snap=auto&add=gbos.setup%3Dskip&dev=1&save=1&rest=3600000" # rest: no second save meanwhile
look() { cat <<J
(async () => {
	const a = window.android, s = document.getElementById("s"), c = document.createElement("canvas"), k = c.getContext("2d", { willReadFrequently: true }), sleep = (ms) => new Promise((r) => setTimeout(r, ms)); c.width = 192; c.height = 108;
	const grab = () => { k.drawImage(s, 0, 0, 192, 108); return k.getImageData(28, 12, 136, 76).data; }, far = (p, q) => { let n = 0; for (let i = 0; i < p.length; i += 4) if (Math.abs(p[i] - q[i]) + Math.abs(p[i + 1] - q[i + 1]) + Math.abs(p[i + 2] - q[i + 2]) > 48) n++; return n / (p.length / 4); };
	vm.evdev.moveTo($1); await sleep(1500); const base = grab(), t0 = performance.now(), at = [], pics = [], when = [1500, 3000, 5000, 8000, 12000, 28000];
	vm.evdev.tabletButton(0x110, true); setTimeout(() => vm.evdev.tabletButton(0x110, false), 60);
	for (let t = 0; t < 30000; t = performance.now() - t0) {
		at.push([Math.round(t), grab()]);
		if (pics.length < 6 && t > when[pics.length]) { const q = document.createElement("canvas"); q.width = 640; q.height = 360; q.getContext("2d").drawImage(s, 0, 0, 640, 360); pics.push(q.toDataURL("image/jpeg", 0.7)); }
		await sleep(50);
	}
	const end = at.at(-1)[1]; let done = 0, last = 0; for (const [t, p] of at) { const f = far(p, end); if (f > 0.02) done = t; if (f > 0) last = t; }
	return { restored: a.facts.restored, settled: a.facts.settled, first_picture: a.marks.first_frame, open: at.find(([, p]) => far(p, base) > 0.2)?.[0] ?? null, done, last, changed: +far(base, end).toFixed(2), pics };
})()
J
}
run() { # APP SAVE PROFILE ROUND POINT
	local d="$O/$1-$2-$4" l; l=$(uptime | sed 's/.*averages*: //')
	perl -e 'alarm 90; exec @ARGV' node bench/page-run.mjs --chrome "$C" --profile "$3" --url "$URL" --out "$d" --until first_frame --secs 40 --eval "$(look "$5")" > "$d.out" 2>&1
	node -e 'const [f, app, save, round, load] = process.argv.slice(1); let r = {}; try { r = JSON.parse(require("fs").readFileSync(f, "utf8")); } catch (e) { r = { failed: String(e.message) }; } delete r.pics; console.log(JSON.stringify({ app, save, round: +round, load, ...r }));' "$d/eval.txt" "$1" "$2" "$4" "$l" | tee -a "$O/runs.jsonl"
}
: > "$O/runs.jsonl"
for i in $(seq "${1:-5}"); do
	for a in $APPS; do
		case $a in settings) p=0.92,0.555 ;; files) p=0.63,0.974 ;; photos) p=0.597,0.974 ;; *) echo "app-times.sh: no such app: $a" >&2; exit 2 ;; esac
		if [ $((i % 2)) = 1 ]; then run "$a" first "$FIRST" "$i" "$p"; run "$a" second "$SECOND" "$i" "$p"; else run "$a" second "$SECOND" "$i" "$p"; run "$a" first "$FIRST" "$i" "$p"; fi
	done
done
node -e 'const fs = require("fs"), o = process.argv[1], runs = fs.readFileSync(o + "/runs.jsonl", "utf8").trim().split("\n").map((l) => JSON.parse(l)), med = (a) => { a.sort((x, y) => x - y); return a.length ? (a[(a.length - 1) >> 1] + a[a.length >> 1]) / 2 : null; }, sum = {};
for (const app of new Set(runs.map((x) => x.app))) for (const save of ["first", "second"]) { const r = runs.filter((x) => x.app === app && x.save === save), ok = r.filter((x) => x.restored && x.settled === (save === "second") && x.changed > 0.2); sum[`${app}, ${save} save`] = Object.fromEntries([["n", ok.length], ["left_out", r.length - ok.length], ...["first_picture", "open", "done", "last"].map((k) => { const v = ok.map((x) => x[k]); return [k, v.length ? `${med(v)} [${Math.min(...v)}..${Math.max(...v)}]` : "-"]; })]); }
fs.writeFileSync(o + "/results.json", JSON.stringify({ sum, runs }, null, "\t") + "\n"); console.log(JSON.stringify(sum, null, 1));' "$O"
