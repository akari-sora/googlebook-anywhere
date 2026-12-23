// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// ab.mjs: the page against wasmdroid, interleaved. The rules below were written before the first counted run.
//   GL=chip node ab.mjs run  --plan FILE.json --out DIR --rounds 10     (one page-bench.mjs run per arm and round; the graphics chip, see gl.mjs)
//   node ab.mjs stat --out DIR --base ARM --arms ARM,ARM --aa ARM,ARM
// Rules
//   Metric 1 (decides): android_first, ms from navigation start to the first Android picture, found by the same sampler
//     (54x96 thumbnail every 50 ms, installed at document start) on both pages. Metric 2 (shown): the mark for "the guest answered
//     the wake-up command"; both pages send the same one (service call SurfaceFlinger 1004) after a restore. Memory: peak of the browser's process tree.
//   Cold boots are decided by "home" instead: the same watcher script in both guests prints it when the launcher is on top
//     (it looks once a second). Changed 2026-12-22 after a first cold run was stopped and thrown away: wasmdroid turns to a
//     dark theme in the evening, and metric 1 needs a quarter of the picture lit, so it saw no picture at all in that arm.
//   Order: every round runs each arm once, in an order rotated by one per round and reversed every other round.
//   A/A: one arm is in the plan twice. Its ratio is the noise floor.
//   Every run counts. A run that fails is listed; an arm with more than one failure is inconclusive.
//   "Faster" on a row only if the lower end of the 95 % bootstrap interval of the ratio of medians (base / arm, rounds
//   resampled whole) is above 1.10 and the A/A interval contains 1 or lies within 0.90..1.10. Otherwise: inconclusive.
// Conditions to print beside any number: disks come from a helper on localhost, the OS file cache is warm, the two
// systems differ (OS, screen size, guest memory), headless Chromium.
import { execFileSync } from "node:child_process";
import { mkdirSync, readFileSync, readdirSync } from "node:fs";
import path from "node:path";
const [cmd, ...rest] = process.argv.slice(2), A = new Map(); for (let i = 0; i < rest.length; i += 2) A.set(rest[i].replace(/^--/, ""), rest[i + 1]);
const OUT = A.get("out"), here = import.meta.dirname; mkdirSync(OUT, { recursive: true });
if (cmd === "run") {
	const plan = JSON.parse(readFileSync(A.get("plan"), "utf8")), names = Object.keys(plan.arms), R = +(A.get("rounds") ?? 10);
	for (let r = 0; r < R; r++) {
		let o = names.map((_, i) => names[(i + r) % names.length]); if (r % 2) o = o.reverse();
		for (const n of o) {
			const args = [path.join(here, "page-bench.mjs"), "--out", OUT, "--n", "1", "--label", `${n}.r${r}`, "--sample", "50", ...plan.common, ...plan.arms[n]];
			let line = ""; try { line = execFileSync("node", args, { encoding: "utf8", timeout: 240000, stdio: ["ignore", "pipe", "ignore"] }).split("\n").find((l) => l.startsWith("{")) ?? ""; } catch (e) { line = ""; console.log(n, r, "FAILED", String(e.message).slice(0, 80)); }
			if (line) { const q = JSON.parse(line); console.log(r, n.padEnd(10), q.why, "first", q.vis.android_first, "answer", q.marks.woken ?? q.marks.woke ?? "-", "peak", q.peakMiB, "load", q.load0.split(" ")[0], "free", q.minFree); }
		}
	}
} else {
	const runs = readdirSync(OUT).map((f) => /^(.+)\.r(\d+)-1\.json$/.exec(f)).filter(Boolean).map((m) => ({ arm: m[1], r: +m[2], q: JSON.parse(readFileSync(path.join(OUT, m[0]), "utf8")) }));
	const med = (v) => { const s = [...v].sort((a, b) => a - b), h = s.length >> 1; return s.length % 2 ? s[h] : (s[h - 1] + s[h]) / 2; };
	const get = { first: (q) => q.vis.android_first, answer: (q) => q.marks.woken ?? q.marks.woke, home: (q) => q.marks.home_screen_line, peak: (q) => q.peakMiB };
	let seed = 20261222; const rnd = () => { seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0; return seed / 2 ** 32; };
	const col = (arm, m) => { const o = new Map(); for (const x of runs) if (x.arm === arm && x.q.why === "ok" && get[m](x.q) !== undefined) o.set(x.r, get[m](x.q)); return o; };
	for (const arm of new Set(runs.map((x) => x.arm))) console.log(arm.padEnd(10), "failed", runs.filter((x) => x.arm === arm && x.q.why !== "ok").length, ...Object.keys(get).map((m) => { const v = [...col(arm, m).values()]; return v.length ? `${m} ${med(v)} [${Math.min(...v)}..${Math.max(...v)}] n=${v.length}` : `${m} -`; }));
	const ratio = (b, a, m) => {
		const x = col(b, m), y = col(a, m), rs = [...x.keys()].filter((r) => y.has(r)); if (rs.length < 3) return "too few rounds";
		const bs = []; for (let k = 0; k < 10000; k++) { const p = rs.map(() => rs[Math.floor(rnd() * rs.length)]); bs.push(med(p.map((r) => x.get(r))) / med(p.map((r) => y.get(r)))); }
		bs.sort((p, q) => p - q); return `x${(med(rs.map((r) => x.get(r))) / med(rs.map((r) => y.get(r)))).toFixed(2)} [${bs[250].toFixed(2)}..${bs[9749].toFixed(2)}] n=${rs.length}`;
	};
	if (A.get("aa")) { const [a, b] = A.get("aa").split(","); for (const m of ["first", "answer"]) console.log("A/A", m, ratio(a, b, m)); }
	for (const a of (A.get("arms") ?? "").split(",").filter(Boolean)) for (const m of ["first", "answer", "home", "peak"]) console.log(`${A.get("base")} / ${a}`, m, ratio(A.get("base"), a, m));
}
