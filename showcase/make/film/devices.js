// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// devices.js: the three machines around the footage, drawn so that one knows them: a monitor with a Chrome window and a small Mac
// beside its foot, a Samsung Galaxy Tab S9, an Acer Chromebook Spin 714. No maker's mark on any of them; their names stand in the texts.
//
// DEVICE[screen](r, o) returns SVG. r is the place of the footage and nothing else, everything around it follows from its width.
// The browser window is the one of the start page of the web version: two tabs, one of them ours.
//   o.page     the address                         o.typed   how much of it is typed, 0 to 1; below 1 with a caret (o.caret)
//   o.away     our tab is not the open one yet     o.name    what stands on our tab, if not its name
//   o.other    the name of the other tab           o.zoom    how much larger than life the bars are
"use strict";
const n2 = (v) => v.toFixed(2);
const rect = (x, y, w, h, rx, fill, more = "") => `<rect x="${n2(x)}" y="${n2(y)}" width="${n2(Math.max(0, w))}" height="${n2(Math.max(0, h))}" rx="${n2(rx)}" fill="${fill}" ${more}/>`;
const plain = (s, x, y, size, c, w = 500, a = "start") => `<text x="${n2(x)}" y="${n2(y)}" text-anchor="${a}" fill="${c}" style="font-family:I;font-size:${n2(size)}px;font-weight:${w}">${esc(s)}</text>`;
const CHROME = { strip: "#dbe2ea", bar: "#ffffff", field: "#eaeff4", text: "#0b1420", rest: "#4a5766", icon: "#5a6675" }, METAL = { light: "#d5dce4", mid: "#aab5c1", dark: "#7c8896", bezel: "#0a0d12" }, ZOOM = 1.07;
/** a place on our tab, for the pointer */
const TAB = ([x, y, w], o = {}) => { const z = (w / 1040) * (o.zoom ?? ZOOM); return [x + 392 * z, y - 62 * z]; };
const DEVICE = {
	// the monitor with the browser
	tab([x, y, w, h], o) {
		const k = w / 1040, z = k * (o.zoom ?? ZOOM), bars = 86 * z, m = 12 * k, b = 12 * k, X0 = x - m, Y0 = y - bars - m, SW = w + 2 * m, SH = h + bars + 2 * m, gx = x + w / 2, bot = Y0 + SH + b, gr = bot + 53 * k, wy = y - bars, c = CHROME;
		let s = `<path d="M${n2(gx - 92 * k)} ${n2(bot - 2)}h${n2(184 * k)}l${n2(16 * k)} ${n2(46 * k)}h${n2(-216 * k)}z" fill="${METAL.dark}"/>` + rect(gx - 170 * k, gr - 9 * k, 340 * k, 9 * k, 4 * k, METAL.light);
		s += rect(gx + 236 * k, gr - 45 * k, 200 * k, 45 * k, 13 * k, METAL.light) + rect(gx + 236 * k, gr - 17 * k, 200 * k, 17 * k, 8 * k, METAL.mid) + rect(gx + 262 * k, gr - 31 * k, 17 * k, 7 * k, 3.5 * k, METAL.bezel) + rect(gx + 290 * k, gr - 31 * k, 17 * k, 7 * k, 3.5 * k, METAL.bezel) + `<circle cx="${n2(gx + 410 * k)}" cy="${n2(gr - 27.5 * k)}" r="${n2(2.8 * k)}" fill="#fff"/>`; // the Mac
		s += rect(X0 - b, Y0 - b, SW + 2 * b, SH + 2 * b, 20 * k, METAL.light) + rect(X0 - b + 3 * k, Y0 - b + 3 * k, SW + 2 * b - 6 * k, SH + 2 * b - 6 * k, 17 * k, METAL.bezel) + rect(X0, Y0, SW, SH, 9 * k, "#46688c");
		s += rect(x, wy, w, h + bars, 11 * k, c.strip) + ["#ff5f57", "#febc2e", "#28c840"].map((f, i) => `<circle cx="${n2(x + (20 + i * 20) * z)}" cy="${n2(wy + 21 * z)}" r="${n2(6.5 * z)}" fill="${f}"/>`).join("") + rect(x, wy + 41.5 * z, w, 44.5 * z, 0, c.bar);
		const tb = wy + 42 * z, ty = wy + 8 * z, q = 10 * z, open = (tx, tw) => `<path fill="${c.bar}" d="M${n2(tx - q)} ${n2(tb)}q${n2(q)} 0 ${n2(q)} ${n2(-q)}V${n2(ty + q)}q0 ${n2(-q)} ${n2(q)} ${n2(-q)}h${n2(tw - 2 * q)}q${n2(q)} 0 ${n2(q)} ${n2(q)}V${n2(tb - q)}q0 ${n2(q)} ${n2(q)} ${n2(q)}z"/>`, x1 = x + 92 * z, w1 = 176 * z, x2 = x1 + w1, w2 = 232 * z;
		s += o.away ? open(x1, w1) : open(x2, w2); if (o.other) s += plain(o.other, x1 + 18 * z, ty + 25 * z, 22 * z, o.away ? c.text : c.rest, 500); else s += rect(x1 + 18 * z, ty + 13 * z, 96 * z, 9 * z, 4.5 * z, "#b9c4d1");
		if (o.name === undefined) s += `<g transform="translate(${n2(x2 + 14 * z)} ${n2(ty + 6.5 * z)}) scale(${n2(0.66 * z)})"><rect width="32" height="32" rx="8.5" fill="#10192e"/><path d="M6 18c5-9 8-9 11-4s6 3 9-4" fill="none" stroke="${PAL.mint}" stroke-width="3" stroke-linecap="round"/><path d="M11 25h10" stroke="${PAL.az}" stroke-width="3" stroke-linecap="round"/></g>` + plain("Googlebook OS", x2 + 44 * z, ty + 25 * z, 22 * z, o.away ? c.rest : c.text, 550); else s += plain(o.name, x2 + 18 * z, ty + 25 * z, 22 * z, c.text, 500);
		const st = (d, cx, cy) => `<path transform="translate(${n2(cx)} ${n2(cy)}) scale(${n2(z)})" d="${d}" fill="none" stroke="${c.icon}" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"/>`, cy = wy + 64 * z;
		s += st("M8 0H-8M-1 -7L-8 0L-1 7", x + 28 * z, cy) + st("M7 -3A8 8 0 1 0 8 3M8 -8V-3H3", x + 68 * z, cy) + rect(x + 94 * z, cy - 16.5 * z, w - 112 * z, 33 * z, 16.5 * z, c.field);
		if (o.page && !o.away) { const t = o.typed ?? 1, a = o.page.slice(0, Math.round(o.page.length * t)), g = 24.5 * z, ax = x + 114 * z, cutAt = o.page.indexOf("/"), host = cutAt < 0 ? a : a.slice(0, cutAt), rest = a.slice(host.length), wide = (v) => (v ? (len(v, { s: 100, w: 550 }) * g) / 100 : 0); s += plain(host, ax, cy + 8.5 * z, g, c.text, 550) + plain(rest, ax + wide(host), cy + 8.5 * z, g, c.icon, 550); if (o.caret) s += rect(ax + wide(a) + 3 * z, cy - 12 * z, 2.2 * z, 24 * z, 1, "#2f6fd6"); }
		return s + rect(x, y, w, h, 0, "#ffffff") + (o.empty ? rect(x + 0.27 * w, y + 0.38 * h, 0.46 * w, 0.09 * h, 0.045 * h, c.field) : "");
	},
	// the tablet, lying: a thin frame, the same on all four sides, the camera in the long side and two keys on it
	slab([x, y, w, h], o) {
		const k = w / 1120, e = 24 * k, X = x - e, Y = y - e, FW = w + 2 * e, FH = h + 2 * e, R = 38 * k;
		return rect(X + 118 * k, Y - 4 * k, 66 * k, 8 * k, 3 * k, METAL.dark) + rect(X + 204 * k, Y - 4 * k, 124 * k, 8 * k, 3 * k, METAL.dark)
			+ rect(X, Y, FW, FH, R, METAL.mid) + rect(X + 2.4 * k, Y + 2.4 * k, FW - 4.8 * k, FH - 4.8 * k, R - 2.4 * k, "#4b5662") + rect(X + 4.6 * k, Y + 4.6 * k, FW - 9.2 * k, FH - 9.2 * k, R - 4.6 * k, METAL.bezel)
			+ `<circle cx="${n2(x + w / 2)}" cy="${n2(y - 11.5 * k)}" r="${n2(4 * k)}" fill="#1b2634"/><circle cx="${n2(x + w / 2)}" cy="${n2(y - 11.5 * k)}" r="${n2(1.7 * k)}" fill="#4f6f96"/>` + rect(x, y, w, h, 14 * k, o.blank ?? "#06090d");
	},
	// the convertible laptop: a 16:10 screen, a wide band under it, the keyboard seen from the front
	pc([x, y, w, h], o) {
		const k = w / 960, L = x - 16 * k, TP = y - 26 * k, LW = w + 32 * k, LH = h + 66 * k, cx = x + w / 2, yt = TP + LH + 5 * k, yb = yt + 82 * k, a = 494 * k, b = 556 * k, at = (u, v) => `${n2(cx + u * lerp(a, b, v))} ${n2(lerp(yt, yb, v))}`, quad = (u0, u1, v0, v1, f) => `<path d="M${at(u0, v0)}L${at(u1, v0)}L${at(u1, v1)}L${at(u0, v1)}z" fill="${f}"/>`;
		let s = rect(cx - 400 * k, TP + LH - 4 * k, 800 * k, 14 * k, 4 * k, "#3a434d") + rect(L, TP, LW, LH, 20 * k, METAL.mid) + rect(L + 3 * k, TP + 3 * k, LW - 6 * k, LH - 6 * k, 17 * k, METAL.bezel) + `<circle cx="${n2(cx)}" cy="${n2(TP + 14 * k)}" r="${n2(3.4 * k)}" fill="#33445a"/>`;
		s += quad(-1, 1, 0, 1, "#9aa6b2") + quad(-0.93, 0.93, 0.07, 0.65, "#7f8b98"); // the deck and the well of the keys
		for (let j = 0; j < 5; j++) { const v0 = 0.09 + j * 0.112, v1 = v0 + 0.09; if (j === 4) { [[-0.92, -0.62], [-0.6, -0.4], [-0.38, 0.3], [0.32, 0.52], [0.54, 0.92]].forEach(([u0, u1]) => { s += quad(u0, u1, v0, v1, "#20272f"); }); continue; } const n = 14 - (j % 2); for (let i = 0; i < n; i++) { const st = 1.84 / n; s += quad(-0.92 + i * st + 0.006, -0.92 + (i + 1) * st - 0.006, v0, v1, "#20272f"); } }
		s += quad(-0.25, 0.25, 0.71, 0.97, "#8793a0") + `<path d="M${n2(cx - b)} ${n2(yb)}h${n2(2 * b)}v${n2(4 * k)}q0 ${n2(10 * k)} ${n2(-14 * k)} ${n2(10 * k)}h${n2(-2 * b + 28 * k)}q${n2(-14 * k)} 0 ${n2(-14 * k)} ${n2(-10 * k)}z" fill="${METAL.light}"/>` + rect(cx - 60 * k, yb, 120 * k, 5 * k, 2.5 * k, METAL.dark);
		return s + rect(x, y, w, h, 3 * k, o.blank ?? "#06090d");
	},
};
/** the corners of the footage inside each machine, and the place of the USB port of the laptop */
const CORNER = { tab: (w) => [0, (8 * w) / 1040], slab: (w) => [(14 * w) / 1120, (14 * w) / 1120], pc: (w) => [(3 * w) / 960, (3 * w) / 960] };
const PORT = ([x, y, w, h]) => { const k = w / 960; return [x + w / 2 - 531 * k, y + h + 40 * k + 5 * k + 50 * k]; };
