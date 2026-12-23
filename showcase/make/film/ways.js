// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// ways.js: the four ways to get the system: open a web page (web), run it on a Mac (mac), install an app (app), install on a computer (pc). Each is one
// scene, drawn once: the film plays it as its middle part, and way-web, way-app and way-pc are the same scene as a loop. The Mac is only in the film.
//
// The footage always lies in the machine it was taken on (devices.js), and that machine is named under it. Drawn are only the pointer,
// the file, the app on its way onto the tablet and the stick on its way into the computer; while such a drawing is all there is to see,
// the small line says "Drawing". The line at the bottom has the three steps, the one that happens now is lit; at the end it says what it costs.
//
// A loop shows the result first, goes back, tells the story and ends with the picture it began with. The film leaves out the first part.
"use strict";
const COL = 80, FIRST = 0.9, START = 0.8; // seconds of a scene: so long the loop shows the result, where the film comes in
const soft = (t, a, d = 0.25) => SOFT(seg(t, a, a + d)), on = (t, a, b, d = 0.25) => soft(t, a, d) * (1 - SOFT(seg(t, b - d, b))), go = (t, a, b) => MOVE(seg(t, a, b)), mix = (r, q, p) => r.map((v, i) => lerp(v, q[i], p));
const tap = (t, a) => seg(t, a - 0.1, a) - seg(t, a + 0.08, a + 0.32), g = (op, s, tf = "") => (op > 0 ? `<g opacity="${op.toFixed(3)}"${tf ? ` transform="${tf}"` : ""}>${s}</g>` : "");
const put = (el, d, r, src, op = 1, c = CORNER[d](r[2])) => { foot[el] = src && op > 0 ? { src, op, x: r[0], y: r[1], w: r[2], h: r[3], br: `${n2(c[0])}px ${n2(c[0])}px ${n2(c[1])}px ${n2(c[1])}px` } : null; };
const small = (list, o) => list.forEach((s, i) => T(fill(s), { ...o, y: o.y + i * o.lh }));
const FILE = `<path d="M-75 -93H32L75 -50V93H-75Z" fill="${PAL.base}" stroke="${PAL.az}" stroke-width="5" stroke-linejoin="round"/><path d="M32 -93V-50H75" fill="none" stroke="${PAL.az}" stroke-width="5" stroke-linejoin="round"/>`;
const APP = (z) => `<g transform="scale(${(z / 32).toFixed(4)}) translate(-16 -16)"><rect width="32" height="32" rx="8.5" fill="#10192e" stroke="${PAL.line}" stroke-width=".8"/><path d="M6 18c5-9 8-9 11-4s6 3 9-4" fill="none" stroke="${PAL.mint}" stroke-width="2.8" stroke-linecap="round"/><path d="M11 25h10" stroke="${PAL.az}" stroke-width="2.6" stroke-linecap="round"/></g>`;
/** the stick, lying, the end of its plug at 0,0; full: how much of it is written */
const STICK = (full) => { const id = `u${uid++}`; return rect(-92, -34, 96, 68, 5, METAL.light) + rect(-62, -18, 17, 13, 2, METAL.bezel) + rect(-62, 6, 17, 13, 2, METAL.bezel) + rect(-470, -62, 386, 124, 24, "#31465f", `stroke="${PAL.az}" stroke-width="6"`) + `<clipPath id="${id}">${rect(-458, -50, 362, 100, 14, "#fff")}</clipPath><g clip-path="url(#${id})">${rect(-458, -50, 362 * full, 100, 0, PAL.mint)}</g>`; };
/** footage without its waits. parts: [clip, from, to, how much faster]; s: seconds since it began; a part without a clip is an empty window. Where something
    is left out the picture dissolves into the next part, so that nobody takes it for one quick movement. The last part stays. */
const DIS = 0.3, cuts = (parts, s) => { for (const [i, [k, a, b, v = 1]] of parts.entries()) { const d = (b - a) / v, next = parts[i + 1]; if (s < d || !next) return { src: pick(k, next ? a + s * v : Math.min(b, a + s * v)), next: next && pick(next[0], next[1]), p: next ? soft(s, d - DIS, DIS) : 0 }; s -= d; } };
/** the tablet's own screen, as plain as can be */
const home = ([x, y, w, h]) => { const c = `s${uid++}`, k = w / 1120; back += `<clipPath id="${c}">${rect(x, y, w, h, 14 * k, "#fff")}</clipPath><g clip-path="url(#${c})">${rect(x, y, w, h, 0, "#24425f")}<circle cx="${n2(x + w * 0.88)}" cy="${n2(y + h * 0.1)}" r="${n2(w * 0.36)}" fill="#2d5273"/><circle cx="${n2(x + w * 0.08)}" cy="${n2(y + h * 1.04)}" r="${n2(w * 0.3)}" fill="#33617a"/>${rect(x + w / 2 - 95 * k, y + h - 22 * k, 190 * k, 7 * k, 3.5 * k, PAL.ice)}</g>`; };
const moved = (x, y, s = 1) => `translate(${n2(x)} ${n2(y)}) scale(${s.toFixed(4)})`;

/** the words around a scene. t: its time; loop: does it begin with its own end; q: its texts; w: its times; notes: [text, opacity] under the name of the machine */
function around(t, loop, q, w, r, d, notes) {
	const wide = { tab: 24, slab: 24 * 1040 / 1120, pc: 76 * 1040 / 960 }[d] * r[2] / 1040, left = r[0] - wide, a = loop ? 1.15 : START + 0.5, open = (i, z = 0.7) => (loop ? 1 : OPEN(seg(t, START + 0.5 + 0.06 * i, START + 0.5 + z + 0.06 * i))), s = q.size ?? 112, lh = s * 1.03, y0 = 146, y1 = y0 + (q.title.length - 1) * lh + 78;
	q.title.forEach((l, i) => title(l, { x: COL - 4, y: y0 + i * lh, s, wd: 100, p: open(i), max: left - COL - 30 }));
	q.status.forEach((l, i) => T(fill(l), { x: COL, y: y1 + i * 54, s: 44, w: 600, c: w === WAYS.app ? PAL.az : PAL.mint, p: open(i + 2), max: left - COL - 30 }));
	T(X.ways.all.not, { x: COL, y: 862, s: 30, c: PAL.mute, p: open(3), max: left - COL - 24 });
	T(fill(q.device), { x: left, y: 862, s: 46, w: 650, p: open(2), max: W - 60 - left }); notes.forEach(([l, op]) => T(fill(l), { x: left, y: 904, s: 30, c: PAL.mute, op: loop ? op : op * soft(t, START + 0.5), max: W - 60 - left }));
	// the three steps in one line, and what they cost in two
	const out = 1 - soft(t, w.last - 0.25, 0.2), z = q.doSize ?? 54; let x = COL; if (t >= a) q.do.forEach((l, i) => { const lit = soft(t, w.act[i], 0.2) * (i < 2 ? 1 - soft(t, w.act[i + 1], 0.2) : 1), h = (u, v) => Math.round(lerp(u, v, lit)).toString(16).padStart(2, "0"), o = { x, y: 996, s: z, w: 620, op: out, p: OPEN(seg(t, a + 0.12 * i, a + 0.6 + 0.12 * i)), c: `#${h(0x6f, 0xf4)}${h(0x84, 0xfb)}${h(0x9c, 0xfa)}`, max: W - COL - x }; T(l, o); x += len(l, o) + (CJK ? 0 : len("a a", o) - len("aa", o)); });
	(w.detail ?? []).forEach(([k, b, e]) => T(fill(q[k]), { x: COL, y: 1054, s: 40, c: PAL.ice, op: out * (1 - soft(t, e - 0.2, 0.2)), p: OPEN(seg(t, b, b + 0.6)), max: W - 2 * COL }));
	const end = loop && t < FIRST + 0.25; if (q.terms) q.terms.forEach((l, i) => T(l, { x: COL, y: w.terms + i * 46, s: 34, w: 500, c: PAL.white, op: end ? 1 - soft(t, FIRST) : 1, p: end ? 1 : OPEN(seg(t, w.last + 0.2 + i * 0.08, w.last + 0.8 + i * 0.08)), max: left - COL - 24 }));
	q.last.forEach((l, i) => T(fill(l), { x: COL, y: 990 + i * 66, s: q.lastSize ?? 54, w: 600, c: PAL.ice, op: end ? 1 - soft(t, FIRST) : 1, p: end ? 1 : OPEN(seg(t, w.last + i * 0.1, w.last + 0.6 + i * 0.1)), max: W - 2 * COL }));
}
/** a time as it really was, in the left column, beside footage that is cut or runs faster; about: the word before it, if it is rounded; nothing as long as numbers.json does not have it */
const real = (id, words, y, op, about) => { const v = N.values[id]; if (!v || op <= 0) return; const o = { s: 130, f: "A", wd: 100, w: 720 }, s = fill(`{${id}}`), u = { y, s: 62, w: 600, c: PAL.mint, op }, x = COL + (about ? len(about, u) + 18 : 0); if (about) T(about, { ...u, x: COL }); T(s, { ...o, x: x - 4, y, c: PAL.mint, op }); T(X.sec, { ...u, x: x + len(s, o) + 14 }); small(words, { x: COL, y: y + 68, lh: 46, s: 36, w: 500, op, max: 560 }); };
/** our window on the tablet: footage, or empty while there is none */
const windowed = (r, c, op, corner, k) => { if (!c.src && op > 0) back += rect(...r, corner ? corner[0] : 14 * k, "#070b12", `opacity="${op.toFixed(3)}"`); put("slab", "slab", r, c.src, op, corner); put("over", "slab", r, c.next, op * (c.p ?? 0), corner); };
const pointer = (x, y, press, op) => { if (op <= 0) return; if (press > 0) front += `<circle cx="${n2(x)}" cy="${n2(y)}" r="${n2(40 * press)}" fill="none" stroke="${PAL.mint}" stroke-width="5" opacity="${press.toFixed(3)}"/>`; front += `<g opacity="${op.toFixed(3)}">`; cursor(x, y, 2.1, press); front += "</g>"; };
/** a fingertip at x,y; what it presses, at cx,cy, answers with a ring */
const finger = (x, y, press, op, cx, cy, r) => { if (op <= 0) return; if (press > 0) front += `<circle cx="${n2(cx)}" cy="${n2(cy)}" r="${n2(r * press)}" fill="none" stroke="${PAL.mint}" stroke-width="6" opacity="${press.toFixed(3)}"/>`; front += `<circle cx="${n2(x)}" cy="${n2(y)}" r="${n2(38 - 7 * press)}" fill="${PAL.white}" fill-opacity=".6" stroke="${PAL.ink}" stroke-opacity=".5" stroke-width="3" opacity="${op.toFixed(3)}"/>`; };

const WAYS = {
	web: {
		dev: "tab", act: [1.3, 2.4, 5.3], last: 7.4, terms: 690, detail: [["inside", 2.45, 3.9], ["shortened", 3.95, 5.3], ...(N.values.content ? [["windows", 5.4, 7.35]] : [])], RUN: 5.35, FROM: 0, LIT: 0.1, REAL: 1.2, // LIT: from here the recording shows the page, before it only a blank tab; REAL: so many seconds of the recording run in real time before it goes faster; it begins when the page is opened
		end: () => pick("back", 99), short: (s) => ({ src: pick("back", 2.5 + s * SPEED) }),
		machine: (t, a = FIRST + (WAY ? 0 : 0.2)) => ({ page: N.web_address, typed: t < a ? 1 : seg(t, 1.35, 2.15), caret: t > a && t < 2.3 && Math.floor(t * 3) % 2 === 0, other: X.newTab, empty: t > FIRST && t < 2.3, ...(t < a || t > 2.3 ? {} : { name: X.newTab }) }),
		draw(t, r, loop, q) {
			const { RUN, FROM, LIT, REAL } = this, [x, y, w, h] = r, k = w / 1040, z = q.zone, zone = [x + z[0] * w, y + z[1] * h, z[2] * w, z[3] * h], PAGE = 2.3, DRAG = 2.75, DROP = 3.55, WAIT = 3.85;
			const gone = 1 - seg(t, FIRST, FIRST + 0.3), res = loop && t < 3 ? +(t < FIRST) : soft(t, RUN + LIT, 0.3), pageOp = t < 2 ? 0 : soft(t, PAGE, 0.2), wait = on(t, WAIT, RUN + 0.15);
			put("tab", "tab", r, pick("start", 0), pageOp); put("over", "tab", r, pick("back", t < 3 ? 99 : FROM + Math.min(REAL, Math.max(0, t - RUN)) + Math.max(0, t - RUN - REAL) * SPEED), res);
			// the file: from the left into the page
			const p = go(t, DRAG, DROP), sc = lerp(1, 0.4 * k, p) * (1 - 0.6 * soft(t, DROP)), fx = lerp(COL + 80, zone[0] + zone[2] * 0.5, p), fy = lerp(560, zone[1] + zone[3] * 0.5, p) - 60 * Math.sin(Math.PI * p), fo = soft(t, 1.35, 0.4) * (1 - soft(t, DROP + 0.05, 0.2)), lo = on(t, 1.35, DRAG + 0.2);
			const hit = seg(t, DROP - 0.25, DROP) - seg(t, DROP + 0.1, DROP + 0.4); if (hit > 0) front += rect(...zone, 12, PAL.mint, `fill-opacity="${(0.22 * hit).toFixed(3)}" stroke="${PAL.mint}" stroke-width="4" stroke-opacity="${hit.toFixed(3)}"`);
			front += g(fo, `${FILE}<path d="M0 -26V38M-29 11L0 40L29 11M-38 64H38" fill="none" stroke="${PAL.ice}" stroke-width="10" stroke-linecap="round" stroke-linejoin="round"/>`, moved(fx, fy, sc));
			small(q.file, { x: COL + 180, y: 522, lh: 52, s: 42, w: 600, op: lo, p: OPEN(seg(t, 1.45, 2.05)), max: 430 });
			const m = go(t, 2.15, DRAG - 0.08); pointer(lerp(lerp(470, fx + 26, m), fx + 26 * sc, p), lerp(lerp(800, fy + 30, m), fy + 30 * sc, p), tap(t, DRAG), on(t, 2.1, DROP + 0.45, 0.2));
			// the wait: the real page stays, over it how long it takes, and on which computer
			if (wait > 0) { const cx = x + w / 2, cy = y + h / 2, bw = 640 * k, by = cy + 12 * k; front += rect(x, y, w, h, 6 * k, PAL.ink, `opacity="${(0.55 * wait).toFixed(3)}"`) + rect(cx - 400 * k, cy - 190 * k, 800 * k, 350 * k, 26 * k, PAL.ink, `opacity="${(0.95 * wait).toFixed(3)}" stroke="${PAL.line}" stroke-width="3"`) + g(wait, rect(cx - bw / 2, by, bw, 20 * k, 10 * k, PAL.base) + rect(cx - bw / 2, by, Math.max(20 * k, bw * MOVE(seg(t, WAIT + 0.1, RUN - 0.1))), 20 * k, 10 * k, PAL.mint)); T(fill(q.wait), { x: cx, y: cy - 58 * k, align: "middle", s: 104 * k, f: CJK ? "J" : "A", w: CJK ? 750 : 700, wd: 92, op: wait, max: 760 * k }); small(q.cond, { x: cx, y: cy + 82 * k, lh: 46 * k, align: "middle", s: 34 * k, w: 550, c: PAL.ice, op: wait, max: 770 * k }); }
			const back = t < 3 ? (loop ? gone : 0) : soft(t, RUN + BACK, 0.3); real("hosted", q.later, 472, back, q.about); if (N.values.hosted) small(q.laterIf, { x: COL, y: 628, lh: 40, s: 32, c: PAL.mute, op: back, max: 560 });
			const fast = t < 3 ? (loop ? gone : 0) : !REAL ? res : soft(t, RUN + REAL - 0.1, 0.2); return [[X.ways.all.drawing, on(t, loop ? FIRST + 0.3 : 0, PAGE)], [q.page, on(t, PAGE, RUN)], [q.clip, fast], [q.real, t < 3 || !REAL ? 0 : on(t, RUN, RUN + REAL, 0.2)]];
		},
	},
	mac: { // on the monitor of the scene before it: the browser is closed, and our app opened from the row of apps. Only in the film
		dev: "tab", SHUT: 1.4, CLICK: 2.35, WIN: 0.3, act: [1.3, 2.2, 5.1], last: 6.1, terms: 690, detail: [["build", 1.5, 4.6]], // WIN: so long after the click the window is there and the recording begins; from there on it runs in real time
		end: () => pick("mac", 99), at: PLACE,
		machine(t) { return { ...WAYS.web.machine(9), desk: soft(t, this.SHUT, 0.12), press: tap(t, this.CLICK), window: this.there(t) }; },
		there(t) { return seg(t, this.CLICK + this.WIN - 0.05, this.CLICK + this.WIN); },
		draw(t, r, loop, q) {
			const { SHUT, CLICK, WIN } = this, [x, y, w] = r, k = w / 1040, z = k * ZOOM, [dx, dy, dz, gap, n] = DESK(r), icon = [dx + (n - 1) * (dz + gap) + dz * 0.55, dy + dz * 0.55], red = [x + 21 * z, y - 64 * z], from = [x + w * 0.4, y + w * 0.2], a = go(t, START + 0.1, SHUT - 0.1), c = go(t, SHUT + 0.15, CLICK - 0.1), at = (i) => lerp(lerp(from[i], red[i], a), icon[i], c), open = t - CLICK - WIN, done = soft(t, CLICK + N.values.mac_start.value, 0.3), win = this.at(r);
			put("tab", "tab", r, WAYS.web.end(), 1 - soft(t, SHUT, 0.12)); put("over", "tab", win, pick("mac", Math.max(0, open)), this.there(t), [11 * k, 11 * k]); pointer(at(0), at(1), tap(t, SHUT) + tap(t, CLICK), on(t, START + 0.05, CLICK + 0.7, 0.2));
			real("mac_start", q.started, 472, done); small(q.runs, { x: COL, y: 628, lh: 40, s: 32, c: PAL.mute, op: done, max: 560 });
			return [[X.ways.all.drawing, on(t, SHUT, CLICK + WIN)], [q.clip, soft(t, CLICK + WIN, 0.2)]];
		},
	},
	app: {
		dev: "slab", act: [1.3, 2.75, 8.2], last: 9.9, OPENED: 3.95, PAGE: 2.4, // PAGE: when the scene goes on from the start of the app to the page
		// the window opens empty, then the recordings: the start of the system, Chrome, the page (film/inputs.sh says what is left out)
		parts: (v) => [["", 0, 0.35], ["boot", 0, 3.2, v], ["tablet", 0, 5.4, v], ["tablet", 5.8, 10.3, v], ["page", 0, 0]],
		card: [["", 0, 0.6], ["tablet", 0.2, 4.6], ["tablet", 6.7, 10.1], ["page", 0, 0]], // at its real speed, so less of it
		end: () => pick("page", 0), short(s) { return cuts(this.parts(SPEED).slice(2), s); },
		machine: () => ({ blank: "#1d3149" }),
		draw(t, r, loop, q) {
			const { OPENED, PAGE } = this, parts = this.parts(SPEED), film = cuts(parts, Math.max(0, t - OPENED)), RUN = OPENED + parts[0][2] - DIS, [x, y, w, h] = r, k = w / 1120, IN = 1.75, SET = 2.6, TAP = 3.3, AWAY = 8.2, HOME = 10.0, z = 170 * k, slot = [x + w / 2, y + h * 0.54], still = OPENED + parts.reduce((s, [, a, b, v = 1]) => s + (b - a) / v, 0) - DIS / 2;
			// the tablet's own Android, as plain as can be: a wallpaper and its name
			home(r);
			// our window: over the whole screen, or for a moment held above the tablet's own screen. Where it goes at the beginning it fades in even steps:
			// the WebP leaves out a step that is too small, and then a trace of the window stays on the wallpaper
			const held = [x + w * 0.19, y + h * 0.2, w * 0.62, h * 0.62], ico = [slot[0] - z / 2, slot[1] - z / 2, z, z], first = loop && t < 2, up = first ? 1 - go(t, FIRST, FIRST + 0.45) : go(t, TAP + 0.05, OPENED), peek = first ? 0 : go(t, AWAY, AWAY + 0.6) * (1 - go(t, HOME - 0.55, HOME)), win = mix(mix(ico, r, up), held, peek), shown = first ? 1 - seg(t, FIRST + 0.25, FIRST + 0.45) : t < 2 ? 0 : soft(t, TAP + 0.05, 0.2), full = win[2] > w - 1;
			if (!full && shown > 0) back += rect(win[0] - 9 * k, win[1] - 5 * k, win[2] + 18 * k, win[3] + 22 * k, 30 * k, PAL.ink, `opacity="${(0.4 * shown).toFixed(3)}"`);
			windowed(win, first ? { src: this.end() } : film, shown, full ? undefined : [16 * k, 16 * k], k);
			const bare = first ? soft(t, FIRST + 0.1, 0.3) : t < 5 ? 1 - soft(t, TAP + 0.05, 0.2) : peek; T(q.home, { x: slot[0], y: y + 92 * k, align: "middle", s: 46 * k, w: 600, c: PAL.white, op: bare * (loop || t > START + 1 ? 1 : 0.98), max: w * 0.8 });
			// the app: from the left onto the tablet, then a tap on it
			const m = go(t, IN, SET), size = lerp(200, z, m), press = t < 2.9 ? 0 : tap(t, TAP); if (first) front += g(seg(t, FIRST + 0.2, FIRST + 0.4) * (1 - seg(t, FIRST + 0.45, FIRST + 0.6)), APP(z), moved(...slot));
			if (t > 1.3 && t < 5) front += g(soft(t, 1.35, 0.25) * (1 - soft(t, RUN, DIS)), APP(size), moved(lerp(COL + 100, slot[0], m), lerp(600, slot[1], m) - 80 * Math.sin(Math.PI * m), 1 - 0.1 * press));
			small(q.name, { x: COL + 226, y: 592, lh: 52, s: 42, w: 650, op: on(t, 1.35, IN + 0.25), p: OPEN(seg(t, 1.4, 1.9)), max: 390 });
			if (t > 2.5 && t < 4.2) finger(lerp(slot[0] + 190, slot[0] + 10, go(t, 2.7, TAP - 0.08)), lerp(slot[1] + 230, slot[1] + 12, go(t, 2.7, TAP - 0.08)), press, on(t, 2.7, TAP + 0.4, 0.2), ...slot, 125 * k);
			// beside the recording: that its waits are left out, and as soon as they are measured the true times until the login screen and until the page
			small(q.cut, { x: COL, y: N.values.app_start ? 780 : 600, lh: 46, s: 38, w: 550, c: PAL.ice, op: on(t, RUN, still + 0.1), max: 560 }); real("app_start", q.started, 600, on(t, RUN, OPENED + PAGE)); real("page_load", q.loaded, 600, on(t, OPENED + PAGE + 0.05, AWAY));
			return [[X.ways.all.drawing, on(t, loop ? FIRST + 0.45 : 0, RUN + 0.1, 0.15)], [q.clip, on(t, RUN + 0.1, still + 0.1)], [q.still, first ? 1 - soft(t, FIRST - 0.1, 0.12) : soft(t, still, 0.2) * (t < HOME - 0.2 ? 1 - soft(t, AWAY, 0.2) : soft(t, HOME - 0.2, 0.2))], [q.peek, first ? on(t, FIRST, FIRST + 0.5, 0.12) : on(t, AWAY + 0.2, HOME - 0.2, 0.2)]];
		},
	},
	pc: {
		dev: "pc", act: [1.3, 3.0, 4.2], last: 7.3, terms: 540, detail: [["build", 1.5, 3.0]], RUN: 4.35, SECOND: 6.0,
		end: () => pick("setup", 99), short: (s) => cuts([["welcome", 0, 1.6], ["setup", 0, 0]], s),
		machine: () => ({}),
		draw(t, r, loop, q) {
			const { RUN, SECOND } = this, [x, y, w, h] = r, LOAD = 1.95, PLUG = 3.05, IN = 3.95, first = loop && t < 3, res = first ? 1 - soft(t, FIRST, 0.3) : 0, run = soft(t, RUN, 0.4), port = PORT(r), stickX = COL + 420;
			put("pc", "pc", r, pick("welcome", 0), first ? 0 : run); put("over", "pc", r, first ? this.end() : pick("setup", Math.max(0, t - SECOND)), first ? res : soft(t, SECOND, 0.35)); // a clip can take the place of the second picture
			// the stick: the image goes onto it, then it goes into the side of the computer. It lies under the computer, so its plug disappears there
			const plug = first && t < 1.6 ? 1 - go(t, FIRST, FIRST + 0.5) : go(t, PLUG, IN), full = first && t < 1.6 ? 1 - soft(t, FIRST + 0.2, 0.3) : go(t, LOAD + 0.4, PLUG - 0.1), sc = lerp(0.85, 0.4, plug), there = loop ? 1 : soft(t, 1.35, 0.3);
			back = g(there, STICK(full), moved(lerp(stickX, port[0] + 8, plug), port[1], sc)) + back;
			const m = go(t, LOAD, LOAD + 0.65), io = on(t, 1.35, LOAD + 0.75); front += g(io, FILE + `<path d="M-40 -8H40M-40 24H40M-40 56H12" stroke="${PAL.ice}" stroke-width="9" stroke-linecap="round"/>`, moved(lerp(COL + 80, COL + 190, m), lerp(500, port[1], m), lerp(1, 0.4, m)));
			small(q.image, { x: COL + 180, y: 464, lh: 52, s: 42, w: 600, op: on(t, 1.35, LOAD + 0.35), p: OPEN(seg(t, 1.45, 2.05)), max: 460 }); T(q.stick, { x: COL + 20, y: port[1] - 78, s: 38, w: 600, c: PAL.mute, op: on(t, 1.35, PLUG + 0.15), max: 460 });
			return [[X.ways.all.drawing, on(t, loop ? FIRST + 0.3 : 0, RUN)], [q.clip, first ? res : run]];
		},
	},
};
if (WAY) {
	const FR = P.A[WAY][WAYS[WAY].dev];
	window.at = async (t) => {
		t = clamp(t, 0, TOTAL - 1e-6); const s = WAYS[WAY]; back = front = ""; uid = 0; for (const k of EL) foot[k] = null; screen(s.dev, FR, { real: 1, ...s.machine(t) }, t);
		around(t, true, X.ways[WAY], s, FR, s.dev, s.draw(t, FR, true, X.ways[WAY])); if (C.poster) play(FR); await show();
	};
}

// The cards of the front page: the machine alone and larger, without words, so that one file does for all languages. Without words nothing can
// say "faster than real": here all recordings run in real time. The bars of the browser are drawn larger than life, to be seen at 250 pixels.
const CARDS = {
	web: { dev: "tab", r: [200, 214, 1200, 675], draw(t, r) { // the end of the recording's first window; back to another tab; a click on ours, and the desktop is there again
		const CLICK = 2.2, END = 8, away = t > 1.1 && t < CLICK, o = { zoom: 1.7, page: N.web_address, away, empty: away }, s = t < 1.1 ? END : Math.min(END, t - CLICK), to = TAB(r, o), m = go(t, 1.35, CLICK - 0.12); screen("tab", r, { real: 1, ...o }, t);
		put("tab", "tab", r, pick("back", s), away ? 0 : 1); const press = tap(t, CLICK), op = on(t, 1.1, CLICK + 0.8, 0.2), cx = lerp(r[0] + r[2] * 0.62, to[0], m), cy = lerp(r[1] + r[3] * 0.6, to[1], m); if (press > 0) front += `<circle cx="${n2(cx)}" cy="${n2(cy)}" r="${n2(46 * press)}" fill="none" stroke="#2f6fd6" stroke-width="7" opacity="${press.toFixed(3)}"/>`; front += `<g opacity="${op.toFixed(3)}">`; cursor(cx, cy, 2.8, press); front += "</g>"; } },
	mac: { dev: "mac", r: [260, 128, 1080, 608], draw(t, r) { // our window is closed and opened again from the row of apps; Android asks for the PIN there, that part is left out
		const SHUT = 1.15, CLICK = 2.3, BACK = CLICK + 0.2, k = r[2] / 1080, [dx, dy, dz, gap, n] = DOCK(r), icon = [dx + (n - 1) * (dz + gap) + dz * 0.55, dy + dz * 0.55], red = [r[0] + 36 * k, r[1] - 30 * k], from = [r[0] + r[2] * 0.42, r[1] + r[3] * 0.4]; // BACK: the lock screen is there 0.2 s after the click, as measured
		const first = t < CLICK, win = first ? 1 - seg(t, SHUT, SHUT + 0.12) : seg(t, BACK - 0.03, BACK), a = go(t, 0.35, SHUT - 0.1), c = go(t, SHUT + 0.2, CLICK - 0.1), press = tap(t, SHUT) + tap(t, CLICK), at = (i) => lerp(lerp(from[i], red[i], a), icon[i], c); screen("mac", r, { real: 1, win, press: tap(t, CLICK) }, t);
		put("tab", "mac", r, pick("open", first ? 99 : t - BACK), win); const op = on(t, 0.2, CLICK + 0.7, 0.2), [x, y] = [at(0), at(1)]; if (press > 0) front += `<circle cx="${n2(x)}" cy="${n2(y)}" r="${n2(46 * press)}" fill="none" stroke="${PAL.white}" stroke-width="7" opacity="${press.toFixed(3)}"/>`; front += `<g opacity="${op.toFixed(3)}">`; cursor(x, y, 2.8, press); front += "</g>"; } },
	app: { dev: "slab", r: [90, 56, 1420, 888], draw(t, r) { // the window goes back into its icon on the tablet's own screen, and opens again
		const [x, y, w, h] = r, k = w / 1120, TAP = 2.3, OPENED = 2.95, a = WAYS.app, z = 230 * k, slot = [x + w / 2, y + h * 0.5], first = t < 2, up = first ? 1 - go(t, 1.0, 1.5) : go(t, TAP + 0.05, OPENED), win = mix([slot[0] - z / 2, slot[1] - z / 2, z, z], r, up), shown = first ? 1 - soft(t, 1.28, 0.2) : soft(t, TAP + 0.05, 0.2), full = win[2] > w - 1, press = tap(t, TAP);
		screen("slab", r, { real: 1 }, t); if (!full) home(r); if (!full && shown > 0) back += rect(win[0] - 9 * k, win[1] - 5 * k, win[2] + 18 * k, win[3] + 22 * k, 30 * k, PAL.ink, `opacity="${(0.4 * shown).toFixed(3)}"`);
		windowed(win, first ? { src: a.end() } : cuts(a.card, Math.max(0, t - OPENED)), shown, full ? undefined : [16 * k, 16 * k], k); front += g(first ? soft(t, 1.25, 0.2) : 1 - soft(t, OPENED + a.card[0][2] - DIS, DIS), APP(z), moved(...slot, 1 - 0.1 * press));
		if (t > 1.5 && t < 3) finger(lerp(slot[0] + 240, slot[0] + 14, go(t, 1.6, TAP - 0.08)), lerp(slot[1] + 290, slot[1] + 16, go(t, 1.6, TAP - 0.08)), press, on(t, 1.6, TAP + 0.4, 0.2), ...slot, 165 * k); } },
	pc: { dev: "pc", r: [383, 90, 1100, 688], draw(t, r) { // the stick comes out, goes in, and the computer starts from it: the two screenshots, one after the other
		const port = PORT(r), k = r[2] / 960, first = t < 1.6, plug = first ? 1 - go(t, 1.0, 1.5) : go(t, 1.7, 2.4), RUN = 2.8, NEXT = 5.0; screen("pc", r, { real: 1 }, t); put("pc", "pc", r, pick("welcome", 0), first ? 0 : soft(t, RUN, 0.4)); put("over", "pc", r, first ? pick("setup", 99) : pick("setup", Math.max(0, t - NEXT)), first ? 1 - soft(t, 1.1, 0.25) : soft(t, NEXT, 0.35));
		back = g(1, STICK(1), moved(lerp(port[0] - 90, port[0] + 9, plug), port[1], 0.46 * k)) + back; } },
};
if (CARD) { const c = CARDS[CARD]; window.at = async (t) => { t = clamp(t, 0, TOTAL - 1e-6); back = front = ""; uid = 0; for (const k of EL) foot[k] = null; c.draw(t, c.r); await show(); }; }
