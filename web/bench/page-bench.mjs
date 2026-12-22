// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// page-bench.mjs: time a wasmdroid-style Android page in headless Chromium over raw CDP (no npm deps).
//   node page-bench.mjs --chrome BIN --base http://127.0.0.1:8497 --mode fresh|restore --n 3 --out DIR
//        [--session KEY=VALUE] [--sample MS] [--click "button text" --clicked MARK] (after the linger; for a page's own save)
//        [--after MS] (a screenshot every MS after the home line; not for counted runs)
//        [--keep-profile DIR] [--limit SECONDS] [--memcap MiB] [--label NAME] [--query extra] [--linger S]
// Every run: browser start -> about:blank -> Page.navigate at t0. Marks are the page's own performance.now() marks
// (window.android.marks, ms from navigation start); "wall" times are this script's clock from Page.navigate.
// --mode fresh: ?fresh=1&start=1 (cold Android boot); restore: ?start=1 (the page's own snapshot).
// Profile: a new empty one per run unless --keep-profile (then the page's OPFS cache is warm from run 2 on).
// Memory = sum of phys_footprint (top's MEM) over this browser's process tree, sampled every 2 s.
// Picture timeline: every --sample ms (default 200) the phone's canvas is drawn to a 54x96 thumbnail in the page. From it:
//   android_first = first thumbnail that is not (nearly) black and not the text console: >= 25 % of its pixels lit
//   home_settled  = first thumbnail from which on every later one (over --linger s, default 20) differs from the last
//                   one in <= 10 % of the pixels below the top 22 % (status bar and heads-up notices left out)
// Stops a run when the browser passes --memcap (default 8192) or the host has < 25 % memory free.
import { spawn, execFileSync } from "node:child_process";
import { mkdirSync, rmSync, writeFileSync, appendFileSync } from "node:fs";
import path from "node:path";
const A = new Map(); for (let i = 2; i < process.argv.length; i += 2) A.set(process.argv[i].replace(/^--/, ""), process.argv[i + 1]);
const g = (k, d) => A.get(k) ?? d, sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const CHROME = g("chrome"), BASE = g("base", "http://127.0.0.1:8497"), MODE = g("mode", "fresh"), N = +g("n", 3), OUT = g("out", "."), LIMIT = +g("limit", 300) * 1000, CAP = +g("memcap", 8192), LABEL = g("label", MODE), LINGER = +g("linger", 20) * 1000, AFTER = +g("after", 0); let nafter = 0;
mkdirSync(OUT, { recursive: true });
const num = (s) => { const m = /^([\d.]+)([BKMG])/.exec(s); return m ? +m[1] * { B: 1 / 1048576, K: 1 / 1024, M: 1, G: 1024 }[m[2]] : 0; };
function tree(root) {
	const rows = execFileSync("ps", ["-axo", "pid=,ppid="], { encoding: "utf8" }).trim().split("\n").map((l) => l.trim().split(/\s+/).map(Number));
	const s = new Set([root]); let n; do { n = s.size; for (const [p, q] of rows) if (s.has(q)) s.add(p); } while (s.size > n);
	return s;
}
function mem(root) {
	const s = tree(root), o = execFileSync("top", ["-l", "1", "-stats", "pid,mem"], { encoding: "utf8", maxBuffer: 1 << 24 });
	let mib = 0; for (const l of o.split("\n")) { const m = /^\s*(\d+)\**\s+(\S+)/.exec(l); if (m && s.has(+m[1])) mib += num(m[2]); }
	const f = /free percentage: (\d+)%/.exec(execFileSync("memory_pressure", [], { encoding: "utf8" }))?.[1];
	return { mib: Math.round(mib), free: f ? +f : 100 };
}
async function one(i) {
	const prof = g("keep-profile") ?? path.join(OUT, `profile-${LABEL}-${i}`); if (!g("keep-profile")) rmSync(prof, { recursive: true, force: true });
	const port = 21000 + Math.floor(Math.random() * 9000);
	const ch = spawn(CHROME, ["--headless=new", "--use-angle=metal", "--enable-gpu", "--ignore-gpu-blocklist", "--no-first-run", "--no-default-browser-check", "--disable-background-networking", "--disable-component-update", "--disable-sync", "--mute-audio", "--window-size=1500,1250", `--remote-debugging-port=${port}`, "--remote-debugging-address=127.0.0.1", `--user-data-dir=${prof}`, "about:blank"], { stdio: ["ignore", "ignore", "pipe"] });
	const errs = []; ch.stderr.on("data", (d) => { if (errs.length < 200) errs.push(String(d)); });
	let target; for (let k = 0; k < 200 && !target; k++) { await sleep(100); try { target = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find((t) => t.type === "page"); } catch {} }
	if (!target) { ch.kill(); throw new Error("chrome did not start\n" + errs.join("").slice(-2000)); }
	const ws = new WebSocket(target.webSocketDebuggerUrl); await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
	let id = 0; const pend = new Map(), log = path.join(OUT, `${LABEL}-${i}.console.log`); writeFileSync(log, "");
	ws.onmessage = (m) => { const d = JSON.parse(m.data); if (d.id) { pend.get(d.id)?.(d); pend.delete(d.id); } if (d.method === "Runtime.consoleAPICalled") appendFileSync(log, d.params.args.map((a) => a.value ?? a.description).join(" ") + "\n"); if (d.method === "Runtime.exceptionThrown") appendFileSync(log, "EXC " + JSON.stringify(d.params.exceptionDetails).slice(0, 800) + "\n"); };
	const send = (method, params = {}) => new Promise((r) => { pend.set(++id, r); ws.send(JSON.stringify({ id, method, params })); });
	const ev = async (e) => (await send("Runtime.evaluate", { expression: e, returnByValue: true, awaitPromise: true })).result?.result?.value;
	const shot = async (n) => { const r = await send("Page.captureScreenshot", { format: "png" }); if (r.result?.data) writeFileSync(path.join(OUT, `${LABEL}-${i}-${n}.png`), Buffer.from(r.result.data, "base64")); };
	await send("Runtime.enable"); await send("Page.enable");
	const gpu = await ev(`(()=>{const g=document.createElement('canvas').getContext('webgl2');if(!g)return 'no webgl2';const e=g.getExtension('WEBGL_debug_renderer_info');return g.getParameter(e?e.UNMASKED_RENDERER_WEBGL:g.RENDERER)})()`);
	const url = `${BASE}/?start=1${MODE === "fresh" ? "&fresh=1" : ""}${g("query") ? "&" + g("query") : ""}`;
	if (g("session")) { const [k, ...v] = g("session").split("="); await send("Page.addScriptToEvaluateOnNewDocument", { source: `try { if (!performance.__s) { performance.__s = 1; sessionStorage.setItem(${JSON.stringify(k)}, ${JSON.stringify(v.join("="))}); } } catch {}` }); }
	const THUMB = `(()=>{if(window.__th)return;const T=window.__th=[];const c=document.createElement('canvas');c.width=54;c.height=96;const x=c.getContext('2d',{willReadFrequently:true});let src=null;
setInterval(()=>{if(!src||!src.isConnected){src=[...document.querySelectorAll('canvas')].filter(k=>k.width>=700&&k.height>=700)[0];if(!src)return}
x.drawImage(src,0,0,54,96);const d=x.getImageData(0,0,54,96).data;let s='';for(let i=0;i<d.length;i+=4)s+=String.fromCharCode(48+((d[i]>>5)*4+(d[i+1]>>6)));const l=T.length?T[T.length-1]:null;if(!l||l[1]!==s)T.push([Math.round(performance.now()),s])},${+g("sample", 200)})})()`;
	await send("Page.addScriptToEvaluateOnNewDocument", { source: THUMB }); // from the start of the document, so both pages are sampled alike
	const load0 = execFileSync("uptime", { encoding: "utf8" }).split("averages:")[1]?.trim();
	const t0 = performance.now(); await send("Page.navigate", { url });
	let peak = 0, samples = [], stop = false, why = "ok", marks = {}, shots = new Set(), done = 0;
	const memLoop = (async () => { while (!stop) { try { const m = mem(ch.pid); peak = Math.max(peak, m.mib); samples.push([Math.round(performance.now() - t0), m.mib, m.free]); if (m.mib > CAP) { why = `memcap ${m.mib}`; stop = true; } if (m.free < 25) { why = `host free ${m.free}%`; stop = true; } } catch {} await sleep(2000); } })();
	while (!stop && performance.now() - t0 < LIMIT) {
		marks = (await ev("window.android ? JSON.parse(JSON.stringify(window.android.marks)) : {}")) ?? marks;
		await ev(THUMB);
		for (const k of ["first_frame", "first_scanout", "touchable", "home_screen_line"]) if (marks[k] !== undefined && !shots.has(k)) { shots.add(k); await shot(k); }
		const end = MODE === "fresh" ? marks.home_screen_line : marks.touchable;
		if (end !== undefined && !done) done = performance.now();
		if (done && AFTER && performance.now() - done > nafter * AFTER) await shot(`after-${String(nafter++ * AFTER / 1000).padStart(4, "0")}`);
		if (done && performance.now() - done > LINGER) break;
		await sleep(100);
	}
	if (!done && why === "ok") why = "timeout";
	if (g("click") && done) {
		const r = await ev(`(()=>{const b=[...document.querySelectorAll("button,[role=button],[role=menuitem]")].find((e)=>e.textContent.trim().startsWith(${JSON.stringify(g("click"))}));if(!b)return "no such button; "+[...document.querySelectorAll("button")].map((e)=>e.textContent.trim().slice(0,30)).join("|");b.click();return "clicked"})()`); console.log(r);
		for (let k = 0; k < 600 && !(await ev(`!!window.android?.marks?.${g("clicked", "phone_saved_1")}`)); k++) await sleep(200);
		marks = (await ev("JSON.parse(JSON.stringify(window.android.marks))")) ?? marks; console.log("saves", await ev("JSON.stringify(window.android?.facts?.phoneSaves ?? null)")); await sleep(2000);
	} await shot("end"); stop = true; await memLoop;
	const th = JSON.parse((await ev("JSON.stringify(window.__th||[])")) ?? "[]");
	const lit = (s) => { let n = 0; for (let k = 0; k < s.length; k++) if (s.charCodeAt(k) - 48 >= 5) n++; return n / s.length; };
	const diff = (a, b) => { let n = 0, t = 0; for (let k = 54 * 21; k < a.length; k++) { t++; const x = a.charCodeAt(k) - 48, y = b.charCodeAt(k) - 48; if (Math.abs((x >> 2) - (y >> 2)) > 1 || Math.abs((x & 3) - (y & 3)) > 1) n++; } return n / t; };
	const vis = {}; vis.android_first = th.find((x) => lit(x[1]) >= 0.25)?.[0];
	if (th.length) { const z = th.at(-1)[1]; let k = th.length - 1; while (k > 0 && diff(th[k - 1][1], z) <= 0.10) k--; vis.home_settled = th[k][0]; }
	writeFileSync(path.join(OUT, `${LABEL}-${i}.thumbs.json`), JSON.stringify(th));
	const jit = await ev("(()=>{try{const s=typeof vm.stats==='function'?vm.stats():vm.stats,j=s.jit;return {compiled:j.compiled,freed:j.freed,ms:Math.round(j.compileMs)}}catch{return null}})()"); // our page only
	const state = await ev("window.android ? JSON.stringify({state: window.android.state, facts: window.android.facts}) : ''");
	const r = { label: LABEL, run: i, mode: MODE, why, gpu, load0, url, peakMiB: peak, endMiB: samples.at(-1)?.[1], minFree: Math.min(...samples.map((s) => s[2])), vis, jit, marks, samples };
	writeFileSync(path.join(OUT, `${LABEL}-${i}.json`), JSON.stringify({ ...r, state }, null, 1));
	try { ws.close(); } catch {} ch.kill(); await Promise.race([new Promise((r) => ch.once("exit", r)), sleep(4000)]);
	if (!g("keep-profile")) rmSync(prof, { recursive: true, force: true });
	const { samples: _, ...p } = r; console.log(JSON.stringify(p)); return r;
}
const rs = []; for (let i = 1; i <= N; i++) { rs.push(await one(i)); await sleep(3000); }
const med = (f) => { const v = rs.filter((r) => r.why === "ok").map(f).filter((x) => x !== undefined).sort((a, b) => a - b); return v.length ? `${v[Math.floor(v.length / 2)]} [${v[0]}..${v.at(-1)}] n=${v.length}` : "-"; };
console.log("MEDIAN", LABEL, JSON.stringify({ android_first: med((r) => r.vis.android_first), home_settled: med((r) => r.vis.home_settled), first_frame: med((r) => r.marks.first_frame), first_scanout: med((r) => r.marks.first_scanout), touchable: med((r) => r.marks.touchable), home: med((r) => r.marks.home_screen_line), peakMiB: med((r) => r.peakMiB), endMiB: med((r) => r.endMiB) }));
