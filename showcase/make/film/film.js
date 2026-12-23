// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// film.js: the film as a function of time. at(t) draws the picture of second t and nothing else decides what it looks like,
// so every frame can be made alone, in any order, on any computer. render.mjs steps through it.
//
// One idea carries the film: the three screens of the banner (a PC, a browser, a tablet) stay on stage from the first to the
// last second. They only change their place and size, and the letters in them follow with the width axis of the font. Where there is
// footage, the screen turns into the machine it was taken on (devices.js). The middle part, the three ways to get the system, is in ways.js.
"use strict";
const C = window.CFG, W = C.w, H = C.h, X = C.text, N = C.numbers, WAY = C.cut.startsWith("way-") ? C.cut.slice(4) : "", CARD = C.cut.startsWith("card-") ? C.cut.slice(5) : "", SQ = C.cut === "square", CJK = C.lang !== "en";
const PAL = { ink: "#0b1420", panel: "#101d2e", line: "#2b405a", base: "#22344a", ice: "#d3f5ee", az: "#6fa8ff", mint: "#8fe3dc", mute: "#a3b5c9", white: "#f4fbfa" };

// time
const clamp = (x, a = 0, b = 1) => Math.min(b, Math.max(a, x)), lerp = (a, b, p) => a + (b - a) * p, seg = (t, a, b) => clamp((t - a) / (b - a));
const bez = (x1, y1, x2, y2) => (x) => { if (x <= 0) return 0; if (x >= 1) return 1; let a = 0, b = 1, u = x; for (let i = 0; i < 40; i++) { const v = 3 * u * (1 - u) * (1 - u) * x1 + 3 * u * u * (1 - u) * x2 + u * u * u; if (v < x) a = u; else b = u; u = (a + b) / 2; } return 3 * u * (1 - u) * (1 - u) * y1 + 3 * u * u * (1 - u) * y2 + u * u * u; };
const MOVE = bez(0.52, 0, 0.1, 1), OPEN = bez(0.16, 1, 0.3, 1), SOFT = bez(0.4, 0, 0.2, 1);
const fill = (s) => s.replace(/\{(\w+)\}/g, (_, k) => { if (!(k in N.values)) throw new Error(`numbers.json has no ${k}`); return N.values[k].show?.[C.lang] ?? N.values[k].show ?? String(N.values[k].value); });
const esc = (s) => s.replace(/&/g, "&amp;").replace(/</g, "&lt;");

// the cuts: scenes in order, with their length in seconds
const CUTS = {
	film: [["mark", 0.5], ["hook", 5.0], ["what", 4.4], ["web", 9.0], ["app", 10.8], ["pc", 9.0], ["how", 7.5], ["numbers", 7.5], ["end", 6.0]],
	square: [["mark", 0.5], ["hook", 4.1], ["what", 3.4], ["web", 3.2], ["app", 3.5], ["pc", 3.0], ["end", 3.2]],
};
let at0 = 0; const SCENES = (CUTS[C.cut] ?? []).map(([name, d]) => { const s = { name, a: at0, d }; at0 += d; return s; }), TOTAL = WAY ? { web: 10, app: 11.8, pc: 10 }[WAY] : CARD ? { web: 10.6, mac: 7.8, app: 12.0, pc: 7.2 }[CARD] : at0; window.TOTAL = TOTAL; window.END = SCENES.at(-1)?.a; // the end card can be made again alone
const MORPH = 0.95, CLICK = 1.1, BACK = (N.values.clock ?? N.values.first).value; // BACK: until the running system is there in the recording of the page on the web, where the clock stops, not at the stored picture before it; the chart keeps the number of the version in the repository

// places of the three screens, per cut. hero(): the arrangement of the banner (showcase/make/hero.py) at the scale u
const U = SQ ? 0.8 : 1.4, OX = SQ ? 28 : 64;
const hero = (y) => ({ pc: [OX + 50 * U, y, 588 * U, 204 * U], tab: [OX + 670 * U, y, 346 * U, 204 * U], slab: [OX + 1050 * U, y, 180 * U, 204 * U] });
const off = (r, dx) => [r[0] + dx, r[1], r[2], r[3]];
const P = SQ ? (() => {
	const hook = [90, 350, 900, 506], pc = [160, 372, 760, 475], tab = [140, 440, 800, 450], slab = [110, 372, 860, 538], h = hero(330);
	return { hook, pc, tab, slab, A: {
		mark: hero(440), hook: { pc: off(h.pc, -900), tab: hook, slab: off(h.slab, 900) }, what: h,
		web: { pc: off(pc, -1300), tab, slab: off(slab, 1300) }, app: { pc: off(pc, -2600), tab: off(tab, -2300), slab }, pc: { pc, tab: off(tab, -2600), slab: off(slab, -2300) }, end: hero(250) },
		FROM: { pc: { pc: off(pc, 1300) }, end: { pc: off(hero(250).pc, 1300), tab: off(hero(250).tab, 1300), slab: off(hero(250).slab, 1300) } } };
})() : (() => {
	const hook = [384, 286, 1152, 648], pc = [820, 54, 960, 600], tab = [796, 144, 1040, 585], slab = [716, 64, 1120, 700], h = hero(300);
	const small = { tab: [1512, 254, 240, 135], slab: [1512, 513, 240, 150], pc: [1524, 772, 216, 135] };
	return { hook, pc, tab, slab, A: {
		mark: hero(432), hook: { pc: off(h.pc, -1200), tab: hook, slab: off(h.slab, 900) }, what: h,
		web: { pc: off(pc, -2100), tab, slab: off(slab, 1500) }, app: { pc: off(pc, -4000), tab: off(tab, -3800), slab }, pc: { pc, tab: off(tab, -4000), slab: off(slab, -3800) },
		how: small, numbers: { pc: off(small.pc, 700), tab: off(small.tab, 700), slab: off(small.slab, 700) }, end: hero(176) },
		// where a screen that nobody sees at that moment comes from, if not from its last place
		FROM: { pc: { pc: off(pc, 1600) }, how: { tab: off(small.tab, 700), slab: off(small.slab, 700) }, end: { pc: off(hero(176).pc, 1900), tab: off(hero(176).tab, 1900), slab: off(hero(176).slab, 1900) } } };
})();
/** is screen k a machine with footage in scene s, or one of the three frames of the banner? */
const machine = (s, k) => (s === "hook" ? k === "tab" : s === "how" || s === "numbers" || (s in WAYS && WAYS[s].dev === k)) ? 1 : 0;

// footage: file, frames per second and the size at which it is shown (render.mjs takes the frames out of the files at exactly that size)
const round = (r) => [Math.round(r[2]), Math.round(r[3])];
window.CLIPS = CARD ? { web: { back: [1200, 675] }, mac: { open: [1080, 608] }, app: { tablet: [1420, 888], page: [1420, 888] }, pc: { welcome: [1100, 688], setup: [1100, 688] } }[CARD] : WAY ? { web: { start: round(P.tab), back: round(P.tab) }, app: { boot: round(P.slab), tablet: round(P.slab), page: round(P.slab) }, pc: { welcome: round(P.pc), setup: round(P.pc) } }[WAY] : { first: round(P.hook), back: round(P.tab), tablet: round(P.slab), welcome: round(P.pc), setup: round(P.pc), page: round(P.slab), ...(SQ ? {} : { start: round(P.tab), boot: round(P.slab) }) };
const F = C.frames ?? {}, SPEED = N.values.speed.value;
const pick = (clip, s) => { const f = F[clip]; return f && f.files[clamp(Math.floor(s * f.fps + 1e-6), 0, f.files.length - 1)]; };

// drawing: everything is written as SVG text, the footage lies between the two pictures
let back = "", front = "", uid = 0, veil = 1; const foot = {}; // veil: takes away all words of a scene at its end
const FONT = { A: "A", I: CJK ? "I,J" : "I", J: CJK ? "I,J" : "A", M: "M" };
/** one line of text with its baseline at y; p opens it sideways, like a window: the clip and, where the font has one, the width axis */
function T(s, o) {
	const p = o.p ?? 1, op = (o.op ?? 1) * veil; if (p <= 0 || op <= 0 || !s) return;
	const f = o.f ?? "I", wd = f === "A" ? lerp(50, o.wd ?? 100, OPEN(clamp(p * 1.15))) : f === "M" ? 87.5 : lerp(75, 100, OPEN(clamp(p * 1.15))), wg = o.w ?? 500, a = o.align ?? "start";
	const cut = p < 1 ? `clip-path:inset(-40% ${a === "start" ? (100 - 100 * p).toFixed(2) : (50 - 50 * p).toFixed(2)}% -40% ${a === "start" ? -5 : (50 - 50 * p).toFixed(2)}%);` : "";
	front += `<text class="t" data-max="${o.max ?? ""}" data-done="${p >= 1 && op >= 0.99 ? 1 : 0}" x="${o.x}" y="${o.y}" text-anchor="${a}" fill="${o.c ?? PAL.white}" opacity="${op.toFixed(3)}" style="font-family:${FONT[f]};font-size:${o.s}px;font-weight:${wg};font-variation-settings:'wdth' ${wd.toFixed(2)},'wght' ${wg};letter-spacing:${o.ls ?? (f === "A" ? "-.01em" : "0")};${cut}">${esc(s)}</text>`;
}
/** several lines, one after the other */
function lines(list, o, lt, t0, gap = 0.09, d = 0.75) { list.forEach((s, i) => T(fill(s), { ...o, y: o.y + i * o.lh, p: OPEN(seg(lt, t0 + i * gap, t0 + i * gap + d)) })); }
const title = (s, o) => { const j = CJK && /[^\x20-\x7e]/.test(s), q = { f: j ? "J" : "A", w: j ? 800 : 700, wd: 100, ...o }; if (!j && o.max) while (q.wd > 50 && len(s, q) > o.max) q.wd -= 2; T(s, q); return q; };

// the letters in a screen get the width axis that makes them fill it
const box = document.getElementById("measure"), tables = {}, lens = {};
function len(s, q) { const f = q.f ?? "I", wd = f === "A" ? q.wd ?? 100 : f === "M" ? 87.5 : 100, k = [s, f, wd, q.s, q.w].join("|"); if (lens[k] === undefined) { box.innerHTML = `<text style="font-family:${FONT[f]};font-size:${q.s}px;font-weight:${q.w ?? 500};font-variation-settings:'wdth' ${wd},'wght' ${q.w ?? 500};letter-spacing:${q.ls ?? (f === "A" ? "-.01em" : "0")}">${esc(s)}</text>`; lens[k] = box.firstChild.getComputedTextLength(); } return lens[k]; }
function widthOf(word, wd) { box.innerHTML = `<text x="0" y="0" style="font-family:A;font-size:100px;letter-spacing:0;font-variation-settings:'wdth' ${wd},'wght' 780;font-weight:780">${word}</text>`; return box.firstChild.getComputedTextLength(); }
function fit(word, w, size) {
	const t = (tables[word] ??= [50, 60, 70, 80, 90, 100, 110, 120, 130, 140, 150].map((v) => [v, widthOf(word, v)])), want = (w / size) * 100;
	if (want <= t[0][1]) return [50, (want / t[0][1]) * size]; if (want >= t.at(-1)[1]) return [150, size];
	const i = t.findIndex(([, x]) => x >= want), [v0, w0] = t[i - 1], [v1, w1] = t[i]; return [lerp(v0, v1, (want - w0) / (w1 - w0)), size];
}
const HB = { pc: [50, 588], tab: [670, 346], slab: [1050, 180] }, WORD = { pc: "Any", tab: "whe", slab: "re" }, PAD = { pc: 18, tab: 12, slab: 10 };
const flow = (t) => 0.42 * t;
/** the fifteen lines of the banner, moving slowly; x and the result in the banner's own coordinates */
function wave(i, x, ph) { const n = 15, t = i / (n - 1), u = x / 1280, a = Math.sin(u * Math.PI * 2.05 + 0.55 + t * 1.15 + ph), b = Math.sin(u * Math.PI * 0.9 + 0.2); return 122 + 204 * 0.6 + (t - 0.5) * 204 * (0.25 + 0.95 * b * b) + a * 204 * (0.3 - 0.2 * t); }

function screen(d, r, o, t) {
	let [x, y, w, h] = r; const k = 1.4 * Math.pow(h / 286, 0.42), rx = (d === "slab" ? 16 : 10) * k * 0.8, real = o.real ?? 0, corner = CORNER[d](w).map((c) => lerp(rx, c, real)); if (x > W + 90 || x + w < -90) { foot[d] = null; return; }
	const id = `c${uid++}`, f = (v) => v.toFixed(2), op = 1 - real; if (real > 0) back += `<g opacity="${real.toFixed(3)}">${DEVICE[d](r, o)}</g>`; foot[d] = o.foot ? { ...o.foot, op: o.foot.op ?? 1, x, y, w, h, br: `${f(corner[0])}px ${f(corner[0])}px ${f(corner[1])}px ${f(corner[1])}px` } : null; if (op <= 0) return;
	back += `<g opacity="${op}"><clipPath id="${id}"><rect x="${f(x)}" y="${f(y)}" width="${f(w)}" height="${f(h)}" rx="${f(rx)}"/></clipPath><rect x="${f(x)}" y="${f(y)}" width="${f(w)}" height="${f(h)}" rx="${f(rx)}" fill="${PAL.panel}"/>`;
	if ((o.foot?.op ?? 0) < 1) { const [hx, hw] = HB[d]; back += `<g clip-path="url(#${id})" fill="none" stroke="url(#wv)" stroke-width="${f(1.15 * k)}">`; for (let i = 0; i < 15; i++) { let p = ""; for (let j = 0; j <= 36; j++) { const u = j / 36; p += `${j ? "L" : "M"}${f(x + u * w)} ${f(y + ((wave(i, hx + u * hw, flow(t)) - 122) / 204) * h)}`; } back += `<path opacity="${(0.28 + 0.42 * Math.sin((Math.PI * (i + 0.5)) / 15)).toFixed(2)}" d="${p}"/>`; } back += "</g>"; }
	back += "</g>";
	let s = `<g opacity="${op}">`;
	if ((o.word ?? 0) > 0) { const size = 0.853 * h, [wd, sz] = fit(WORD[d], w - 2 * PAD[d] * (w / HB[d][1]), size); s += `<text x="${f(x + w / 2)}" y="${f(y + 0.745 * h)}" text-anchor="middle" fill="${PAL.white}" opacity="${o.word.toFixed(3)}" style="font-family:A;font-size:${f(sz)}px;font-weight:780;font-variation-settings:'wdth' ${wd.toFixed(2)},'wght' 780">${WORD[d]}</text>`; }
	if (d === "pc") { const b = y + h, q = Math.min(k, 2); s += `<rect x="${f(x)}" y="${f(y)}" width="${f(w)}" height="${f(h)}" rx="${f(rx)}" fill="none" stroke="${PAL.line}" stroke-width="${f(5 * k)}"/><path fill="${PAL.base}" d="M${f(x - 16 * q)} ${f(b + 6 * k)}h${f(w + 32 * q)}l${f(-14 * q)} ${f(16 * q)}q${f(-3 * q)} ${f(4 * q)} ${f(-9 * q)} ${f(4 * q)}h${f(-(w - 14 * q))}q${f(-6 * q)} 0 ${f(-9 * q)} ${f(-4 * q)}z"/><rect x="${f(x + w / 2 - 46 * q)}" y="${f(b + 6 * k)}" width="${f(92 * q)}" height="${f(6 * q)}" rx="${f(3 * q)}" fill="${PAL.ink}"/>`; }
	if (d === "tab") {
		const y0 = y, bh = 28 * k, e = 5 * k, xl = x - e / 2, xw = w + e;
		s += `<path fill="${PAL.line}" d="M${f(xl)} ${f(y0)}v${f(-bh + rx)}a${f(rx)} ${f(rx)} 0 0 1 ${f(rx)} ${f(-rx)}h${f(xw - 2 * rx)}a${f(rx)} ${f(rx)} 0 0 1 ${f(rx)} ${f(rx)}v${f(bh - rx)}z"/>`;
		const tx = x + 62 * k, tw = 108 * k; s += `<path fill="${PAL.panel}" d="M${f(tx)} ${f(y0 + 0.5)}v${f(-15 * k)}q0 ${f(-6 * k)} ${f(6 * k)} ${f(-6 * k)}h${f(tw - 12 * k)}q${f(6 * k)} 0 ${f(6 * k)} ${f(6 * k)}v${f(15 * k)}z"/>`;
		s += [PAL.az, PAL.mint, PAL.mute].map((c, i) => `<circle cx="${f(x + (16 + i * 14) * k)}" cy="${f(y0 - 14 * k)}" r="${f(3.6 * k)}" fill="${c}"/>`).join("");
		s += `<path fill="none" stroke="${PAL.line}" stroke-width="${f(e)}" d="M${f(x)} ${f(y0 - 1)}V${f(y + h - rx)}q0 ${f(rx)} ${f(rx)} ${f(rx)}h${f(w - 2 * rx)}q${f(rx)} 0 ${f(rx)} ${f(-rx)}V${f(y0 - 1)}"/>`;
	}
	if (d === "slab") { const e = 11 * Math.min(k, 1.7); s += `<rect x="${f(x - e / 2)}" y="${f(y - e / 2)}" width="${f(w + e)}" height="${f(h + e)}" rx="${f(rx + e / 2)}" fill="none" stroke="${PAL.line}" stroke-width="${f(e)}"/><circle cx="${f(x + w / 2)}" cy="${f(y - e / 2)}" r="${f(2.4 * Math.min(k, 1.7))}" fill="${PAL.mute}"/>`; }
	front += s + "</g>";
}
const cursor = (x, y, s, press) => { front += `<g transform="translate(${x.toFixed(2)} ${y.toFixed(2)}) scale(${(s * (1 - 0.12 * press)).toFixed(3)})"><path d="M0 0V27L6.4 21.4 10.6 31 15.4 28.9 11.3 19.6H19.6Z" fill="${PAL.ink}" stroke="#fff" stroke-width="2.4" stroke-linejoin="round"/></g>`; };

// the scenes. Each one gets its own time lt, its length d and the opacity o that takes its text away at the end.
const words = (lt, i) => SOFT(seg(lt, 0.4 + 0.06 * i, 0.85 + 0.06 * i));
const DEV = ["pc", "tab", "slab"];
/** what is in the three screens in scene i */
function content(i, lt) {
	const { name } = SCENES[i], prev = SCENES[i - 1]?.name, gone = 1 - SOFT(seg(lt, 0, 0.3)), r = { pc: {}, tab: {}, slab: {} }, hold = (s) => ({ src: s, op: 1 }), first = { other: X.newTab, page: N.web_address };
	const was = (o) => { if (prev in WAYS) { const w = WAYS[prev]; Object.assign(r[w.dev], w.machine(9), { foot: { src: w.end(), op: o } }); } };
	if (prev === "mark" || prev === "what") DEV.forEach((k) => { r[k].word = gone; });
	if (name === "hook") Object.assign(r.tab, first, { away: lt < CLICK, empty: lt < CLICK, foot: lt >= CLICK + 0.02 ? { src: pick("first", lt - CLICK), op: 1 } : null });
	if (name === "what" || name === "mark" || name === "end") { DEV.forEach((k, j) => { r[k].word = i === 0 ? 1 : words(lt, j); }); const out = 1 - SOFT(seg(lt, 0.25, 0.7)); if (prev === "hook") Object.assign(r.tab, first, { foot: { src: pick("first", 9), op: out } }); if (SQ) was(out); }
	if (name in WAYS) { was(1); if (SQ) Object.assign(r[WAYS[name].dev], WAYS[name].machine(9), { foot: { src: WAYS[name].short(Math.max(0, lt - 0.42)).src, op: SOFT(seg(lt, 0.42, 0.72)) } }); else Object.assign(r[WAYS[name].dev], WAYS[name].machine(START + lt)); }
	if (name === "how" || name === "numbers") for (const w of Object.values(WAYS)) Object.assign(r[w.dev], w.machine(9), { foot: hold(w.end()) });
	return r;
}
const D = {
	mark(lt, d, o) { const y = P.A.mark.pc[1]; title("Googlebook", { x: OX + 46 * U, y: y - 36 * U, s: 58 * U, wd: 112, w: 520, c: PAL.ice, op: o }); },
	hook(lt, d, o) {
		const x = P.hook[0] - 24 * P.hook[2] / 1040, w = P.hook[2] * 1088 / 1040, s = clamp(lt - CLICK, 0, BACK), done = lt - CLICK >= BACK, c = SQ ? 118 : 96, base = SQ ? 142 : 126, op = SOFT(seg(lt, 0.3, 0.6)), z = { s: 40, w: 650, x, y: SQ ? 984 : 1058, op: SOFT(seg(lt, 0.5, 0.8)), max: w }; veil = o;
		T(`${s.toFixed(2)}`, { f: "M", w: 640, s: c, x, y: base, c: done ? PAL.mint : PAL.white, op, ls: "-.03em" }); T(X.sec, { s: c * 0.56, w: 600, x: x + c * 0.64 * 4, y: base, c: done ? PAL.mint : PAL.white, op }); T(X.ways.web.device, z);
		if (SQ) { T(X.hook.head, { s: 46, w: 600, x, y: base + 64, p: OPEN(seg(lt, CLICK + 0.42, CLICK + 1.1)), max: w }); lines(X.hook.square, { s: 30, x, y: 1024, lh: 36, c: PAL.mute, max: w }, lt, CLICK + 0.6); return; }
		const tx = x + 452; T(X.hook.head, { s: 40, w: 600, x: tx, y: 60, p: OPEN(seg(lt, CLICK + 0.42, CLICK + 1.1)), max: x + w - tx }); lines(X.hook.note, { s: 32, x: tx, y: 101, lh: 37, c: PAL.mute, max: W - tx - 60 }, lt, CLICK + 0.55);
	},
	what(lt, d, o) {
		const y = P.A.what.pc[1]; title("Googlebook", { x: OX + 46 * U, y: y - 36 * U, s: 58 * U, wd: 112, w: 520, c: PAL.ice, p: OPEN(seg(lt, 0.45, 1.25)), op: o });
		const s = SQ ? X.what.squareSize ?? 58 : X.what.size ?? 76, y1 = SQ ? 660 : 778, lh = s * (CJK ? 1.42 : 1.24); lines(SQ ? X.what.square ?? X.what.lines : X.what.lines, { f: "J", w: CJK ? 750 : 640, wd: 96, s, x: OX + 50 * U, y: y1, lh, op: o, max: W - 2 * (OX + 50 * U) + 40 }, lt, 0.95, 0.16, 0.9);
		T(X.what.sub, { s: SQ ? 34 : 38, x: OX + 50 * U, y: y1 + lh * ((SQ ? X.what.square ?? X.what.lines : X.what.lines).length - 1) + (SQ ? 74 : 84), c: PAL.mint, w: 550, p: OPEN(seg(lt, 1.5, 2.2)), op: o });
	},
	/** a way in the film: the scene of ways.js; in the short square cut only what comes out of it */
	way(name, r, lt, o) {
		const w = WAYS[name], q = X.ways[name], t = START + lt; veil = o; if (!SQ) { around(t, false, q, w, P.A[name][w.dev], w.dev, w.draw(t, r, false, q)); return; }
		const p = (i) => OPEN(seg(lt, 0.45 + 0.07 * i, 1.1 + 0.07 * i)); title(q.title.join(CJK ? "" : " "), { x: 46, y: 130, s: 100, wd: 100, p: p(0), max: 988 }); T(fill(q.status.join(CJK ? "" : " ")), { x: 48, y: 200, s: 42, w: 600, c: name === "app" ? PAL.az : PAL.mint, p: p(1), max: 984 });
		const list = [q.do.slice(0, 2).join(CJK ? "" : " "), q.do[2]]; list.forEach((l, i) => T(l, { x: 48, y: 268 + i * 56, s: q.squareSize ?? 44, w: 600, p: p(2 + i), max: 984 })); T(q.device, { x: 48, y: 1006, s: 42, w: 650, p: p(2), max: 984 }); T(fill(q.clipSquare ?? q.clip), { x: 48, y: 1048, s: 30, c: PAL.mute, op: SOFT(seg(lt, 0.6, 0.9)), max: 984 });
	},
	how(lt, d, o) {
		const q = X.how, x0 = 120, w0 = 372, x1 = 640, w1 = 700, y0 = 200, h0 = 740, rows = ["tab", "slab", "pc"], cy = rows.map((k) => P.A.how[k][1] + P.A.how[k][3] / 2), run = MOVE(seg(lt, 0.55, 2.3)), xe = lerp(x0 + w0 - 20, 1500, run), id = `h${uid++}`;
		// fifteen lines: five for each device, from the image through this project to the screen
		back += `<g opacity="${o}"><clipPath id="${id}"><rect x="0" y="0" width="${xe.toFixed(1)}" height="${H}"/></clipPath><g clip-path="url(#${id})" fill="none" stroke="url(#wh)" stroke-width="3">`;
		for (let i = 0; i < 15; i++) { const r = Math.floor(i / 5), m = (i % 5) - 2, ya = y0 + 70 + (i / 14) * (h0 - 140) + 6 * Math.sin(flow(lt * 4) + i * 0.7), yb = cy[r] + m * 17; const path = `M${x0 + w0 - 20} ${ya.toFixed(1)}C${x0 + w0 + 80} ${ya.toFixed(1)} ${x1 - 110} ${yb.toFixed(1)} ${x1} ${yb.toFixed(1)}H1520`, glow = SOFT(seg(lt, 2.2, 2.8)); back += `<path opacity=".6" d="${path}"/>`;
			if (glow > 0) back += `<path pathLength="1000" stroke="${PAL.white}" stroke-width="4" stroke-linecap="round" stroke-dasharray="26 474" stroke-dashoffset="${(-((lt - 2.2) * 330 + ((i * 7) % 15) * 33)).toFixed(1)}" opacity="${glow.toFixed(3)}" d="${path}"/>`; } back += "</g></g>";
		const open = (x, y, w, h, t0, color, stroke) => { const p = OPEN(seg(lt, t0, t0 + 0.8)); if (p > 0) front += `<rect x="${x}" y="${y}" width="${(w * p).toFixed(1)}" height="${h}" rx="14" fill="${color}" opacity="${o}"${stroke ? ` stroke="${stroke}" stroke-width="2.5"` : ""}/>`; };
		open(x0, y0, w0, h0, 0.25, PAL.ice); lines(q.image, { x: x0 + 34, y: y0 + 92, s: q.imageSize ?? 50, lh: 62, w: 700, c: PAL.ink, op: o, f: "J", wd: 92, max: w0 - 50 }, lt, 0.4); lines(q.imageSub, { x: x0 + 34, y: y0 + h0 - 92, s: 32, lh: 44, c: "#25414a", op: o, max: w0 - 50 }, lt, 0.6);
		const heads = [[x0, 0.3], [x1, 0.9], [1500 - 6, 1.5]]; q.heads.forEach((s, i) => T(s, { x: heads[i][0], y: 142, s: 38, w: 650, c: [PAL.ice, PAL.az, PAL.white][i], p: OPEN(seg(lt, heads[i][1], heads[i][1] + 0.8)), op: o }));
		rows.forEach((k, i) => { const hh = 176, t0 = 1.0 + i * 0.22, list = q[k], lh = 46; open(x1, cy[i] - hh / 2, w1, hh, t0, "#12233a", PAL.az); lines(list, { x: x1 + 32, y: cy[i] - ((list.length - 1) * lh) / 2 + 11, s: q.rowSize ?? 32, lh, w: 500, op: o, max: w1 - 56 }, lt, t0 + 0.2); });
		T(q.credit, { x: x0, y: 1012, s: 32, c: PAL.mute, p: OPEN(seg(lt, 2.3, 3.1)), op: o, max: W - 2 * x0 });
	},
	numbers(lt, d, o) {
		const q = X.numbers, x = 128, px = 870; title(q.title, { x, y: 176, s: q.size ?? 72, wd: 96, w: CJK ? 780 : 660, p: OPEN(seg(lt, 0.25, 1.05)), op: o, max: W - 2 * x });
		["first", "answer"].forEach((k, i) => {
			const v = N.values[k].value, z = N.values[`${k}_other`].value, t0 = 0.95 + i * 1.75, y = 262 + i * 318, run = lt - t0; T(q[k], { x, y: y + 30, s: 38, w: 550, c: PAL.mute, p: OPEN(seg(lt, t0 - 0.35, t0 + 0.35)), op: o }); if (run < 0) return;
			const a = Math.min(run, v), b = Math.min(run, z), dn = run >= v, dz = run >= z, h1 = 96, h2 = 62, y1 = y + 58, y2 = y1 + h1 + 12, f = (n) => n.toFixed(2);
			front += `<g opacity="${o}"><rect x="${x}" y="${y1}" width="${f(a * px)}" height="${h1}" rx="8" fill="${dn ? PAL.mint : PAL.ice}"/><rect x="${x}" y="${y2}" width="${f(b * px)}" height="${h2}" rx="8" fill="${PAL.line}"/></g>`;
			const row = (n, bar, yy, size, col, unit, who, uc, vis) => { const nx = x + bar * px + 26, z0 = { x: nx, y: yy, s: size, wd: 100, w: 740, c: col, op: o }; title(f(n), z0); const ux = nx + len("0".repeat(1) + f(n).slice(1), { ...z0, f: "A" }) + size * 0.1; T(X.sec, { x: ux, y: yy, s: unit, w: 600, c: uc, op: o }); T(who, { x: ux + unit * 1.35, y: yy, s: unit, w: 550, c: uc, op: o * vis }); };
			row(a, a, y1 + 84, 112, dn ? PAL.mint : PAL.white, 44, q.us, dn ? PAL.mint : PAL.white, SOFT(seg(run, v, v + 0.25))); row(b, b, y2 + 50, 54, PAL.white, 34, "wasmdroid", PAL.mute, SOFT(seg(run, z, z + 0.25)));
		});
		lines(N.values.hosted ? [...q.note, ...q.noteHosted] : q.note, { x, y: 938, s: 32, lh: 44, c: PAL.mute, op: o, max: W - 2 * x }, lt, 1.3);
	},
	end(lt, d, o) {
		if (SQ) lt += 0.6 * seg(lt, 0.4, 1); // the short cut has less time to read
		const y = P.A.end.pc[1], x = OX + 50 * U; title("Googlebook", { x: OX + 46 * U, y: y - 36 * U, s: 58 * U, wd: 112, w: 520, c: PAL.ice, p: OPEN(seg(lt, 0.4, 1.2)) });
		const y1 = SQ ? 580 : 640, s = SQ ? X.end.squareSize ?? 66 : 84, w = SQ ? 1000 - x : 1240, h = SQ ? 84 : 90; title(X.end.cta, { x, y: y1, s, wd: 96, w: CJK ? 780 : 660, p: OPEN(seg(lt, 0.8, 1.6)), max: W - 2 * x + 20 });
		const p = OPEN(seg(lt, 1.0, 1.7)); if (p > 0) front += `<rect x="${x}" y="${y1 + 40}" width="${(w * p).toFixed(1)}" height="${h}" rx="${h / 2}" fill="${PAL.panel}" stroke="${PAL.az}" stroke-width="3"/>`;
		const a = N.web_address, n = Math.round(a.length * seg(lt, 1.35, 1.35 + a.length * 0.022)), z = SQ ? 37 : 48; T(a.slice(0, n), { x: x + 40, y: y1 + 40 + h / 2 + z * 0.33, s: z, w: 550, c: PAL.white, max: w - 70 });
		T(N.repository, { x, y: y1 + 40 + h + (SQ ? 50 : 52), s: SQ ? 32 : 35, c: PAL.mute, p: OPEN(seg(lt, 1.6, 2.3)), max: W - 2 * x });
		T(X.end.not, { x, y: SQ ? 822 : 890, s: 40, w: 600, c: PAL.mint, p: OPEN(seg(lt, 1.7, 2.4)) });
		lines(SQ ? X.end.termsSquare : X.end.terms, { x, y: SQ ? 880 : 944, s: SQ ? 32 : 35, lh: 44, w: 550, c: PAL.ice, max: W - 2 * x + 20 }, lt, 1.85); lines(SQ ? X.end.smallSquare : X.end.small, { x, y: SQ ? 974 : 1036, s: SQ ? 30 : 31, lh: 40, c: PAL.mute, max: W - 2 * x + 20 }, lt, 2.0);
	},
};

const G = { back: document.getElementById("back"), front: document.getElementById("front") }, EL = [...DEV, "over"], IMG = Object.fromEntries(EL.map((d) => [d, document.getElementById(d)])); // over: a second picture on top, for a change from one to the next
const DEFS = `<defs><linearGradient id="wv" gradientUnits="userSpaceOnUse" x1="0" y1="0" x2="${W}" y2="0"><stop offset="0" stop-color="#3f6fd1"/><stop offset=".45" stop-color="#8fe3dc"/><stop offset=".7" stop-color="#6fa8ff"/><stop offset="1" stop-color="#8fe3dc"/></linearGradient><linearGradient id="wh" gradientUnits="userSpaceOnUse" x1="490" y1="0" x2="1500" y2="0"><stop offset="0" stop-color="#d3f5ee"/><stop offset=".3" stop-color="#6fa8ff"/><stop offset="1" stop-color="#8fe3dc"/></linearGradient></defs>`;
const play = ([x, y, w, h]) => { const cx = x + w / 2, cy = y + h / 2; front += `<circle cx="${cx}" cy="${cy}" r="92" fill="${PAL.ink}" fill-opacity=".82" stroke="${PAL.ice}" stroke-width="5"/><path d="M${cx - 26} ${cy - 44}L${cx + 50} ${cy}L${cx - 26} ${cy + 44}Z" fill="${PAL.ice}" stroke="${PAL.ice}" stroke-width="8" stroke-linejoin="round"/>`; };
window.at = async (t) => {
	t = clamp(t, 0, TOTAL - 1e-6); let i = SCENES.findIndex((s) => t < s.a + s.d); const { name, a, d } = SCENES[i], lt = t - a, prev = SCENES[i - 1]?.name, A = P.A[name], B = i ? { ...P.A[prev], ...P.FROM?.[name] } : A, order = name === "how" ? [0, 6, 7] : B.tab[0] > A.tab[0] ? [0, 1, 2] : [2, 1, 0], // the one in front moves first, so that they never cross
		 o = i === SCENES.length - 1 ? 1 : 1 - SOFT(seg(lt, d - 0.22, d)), at = {};
	back = front = ""; uid = 0; veil = 1; foot.over = null; const c = content(i, lt);
	DEV.forEach((k, j) => { const p = i ? MOVE(seg(lt, 0.05 * order[j], 0.05 * order[j] + MORPH)) : 1, m = machine(name, k); at[k] = A[k].map((v, n) => lerp(B[k][n], v, p)); screen(k, at[k], { ...c[k], real: lerp(prev && name !== "end" ? machine(prev, k) : prev in WAYS && machine(prev, k) ? 1 : m, m, clamp(p * 1.5)) }, t); });
	if (SQ && name in WAYS) { const w = WAYS[name], z = w.short(Math.max(0, lt - 0.42)); put("over", w.dev, at[w.dev], z.next, z.p); }
	if (name === "hook") { const [x, y, w, h] = at.tab, m = MOVE(seg(lt, CLICK - 0.75, CLICK - 0.12)), press = tap(lt, CLICK), to = TAB(at.tab), cx = lerp(x + w * 0.62, to[0], m), cy = lerp(y + h * 0.62, to[1], m), op = SOFT(seg(lt, 0.15, 0.4)) * (1 - SOFT(seg(lt, CLICK + 0.5, CLICK + 1.0))); if (press > 0) front += `<circle cx="${cx}" cy="${cy}" r="${26 * press}" fill="none" stroke="#2f6fd6" stroke-width="4" opacity="${press}"/>`; front += `<g opacity="${op.toFixed(3)}">`; cursor(cx, cy, 1.7, press); front += "</g>"; }
	if (name in WAYS) D.way(name, at[WAYS[name].dev], lt, o); else D[name](lt, d, o, i); veil = 1; if (C.poster) play(P.hook); await show();
};
/** puts the picture that was written on the screen */
async function show() {
	if (window.DRY) { window.KEY = back + front + JSON.stringify(foot); return; } // render.mjs only asks what would be on the picture
	G.back.innerHTML = DEFS + back; G.front.innerHTML = DEFS + front;
	for (const k of EL) { const f = foot[k], e = IMG[k]; if (!f || !f.src || f.op <= 0) { e.style.display = "none"; continue; } Object.assign(e.style, { display: "block", left: `${f.x}px`, top: `${f.y}px`, width: `${f.w}px`, height: `${f.h}px`, borderRadius: f.br, opacity: f.op }); const im = e.firstChild; if (im.dataset.s !== f.src) { im.dataset.s = f.src; im.src = f.src; } await im.decode(); }
	await new Promise(requestAnimationFrame);
}
/** problems of the picture on screen: text that is too wide, leaves the picture, is too small or lies on other text */
window.check = () => {
	const out = [], L = [...G.front.querySelectorAll("text.t")].filter((e) => e.dataset.done === "1").map((e) => { const b = e.getBBox(), s = parseFloat(e.style.fontSize), y = +e.getAttribute("y"); return { t: e.textContent, x: b.x, w: e.getComputedTextLength(), s, top: y - s * 0.78, bot: y + s * 0.2, max: +e.dataset.max || 1e9 }; });
	for (const a of L) { if (a.w > a.max + 0.5) out.push(`too wide by ${(a.w - a.max).toFixed(0)}: ${a.t}`); if (a.x < 20 || a.x + a.w > W - 20 || a.top < 8 || a.bot > H - 8) out.push(`leaves the picture: ${a.t}`); if (a.s < 30) out.push(`too small (${a.s}): ${a.t}`); }
	for (let i = 0; i < L.length; i++) for (let j = i + 1; j < L.length; j++) { const a = L[i], b = L[j]; if (a.x < b.x + b.w && b.x < a.x + a.w && a.top < b.bot && b.top < a.bot) out.push(`overlap: ${a.t} / ${b.t}`); } return out;
};
/** the page calls this when all files are there */
const start = async () => { for (const f of ["600 30px A", "500 30px I", "600 30px M", ...(CJK ? ["500 30px J", "800 30px J"] : [])]) await document.fonts.load(f, JSON.stringify(X) + "Any"); await document.fonts.ready; await window.at(0); };
