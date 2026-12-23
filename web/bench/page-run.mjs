// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// page-run.mjs: one look at a page in headless Chromium over raw CDP (debugging, not a benchmark).
//   node page-run.mjs --chrome BIN --url URL --out DIR --secs 60 [--shots 10,20,40] [--exec "guest command"] [--memcap MiB] [--probe "guest command" --probeat 30,60] [--eval "page expression" --after S | --kill 1 (the browser at once after it, SIGKILL)] [--profile DIR]
//     [--clicks "S:X,Y;MARK:X,Y" (real mouse clicks at a part of the picture, at second S or when the page has MARK; prints how many button events reached the guest's tablet so far)] [--version V (the browser says it is version V)] [--until MARK[,MARK]] [--hide S (for S seconds the page is a hidden tab: no animation frames)] [--room BYTES (the browser has only so much more room than it uses at the start)]
// Writes OUT/console.log (the guest's console from window.android.lines), OUT/page.log, OUT/shot-N.png (the canvas) and prints marks.
import { gl } from "./gl.mjs"; import { spawn, execFileSync } from "node:child_process";
import { mkdirSync, rmSync, writeFileSync, appendFileSync } from "node:fs";
import path from "node:path";
const A = new Map(); for (let i = 2; i < process.argv.length; i += 2) A.set(process.argv[i].replace(/^--/, ""), process.argv[i + 1]);
const g = (k, d) => A.get(k) ?? d, sleep = (ms) => new Promise((r) => setTimeout(r, ms)), OUT = g("out"), SECS = +g("secs", 60), CAP = +g("memcap", 8192), shots = (g("shots", "") || "").split(",").filter(Boolean).map(Number), probes = g("probe") ? String(g("probeat", "")).split(",").filter(Boolean).map(Number) : [];
mkdirSync(OUT, { recursive: true }); rmSync(path.join(OUT, "probe.txt"), { force: true });
const port = 21000 + Math.floor(Math.random() * 9000), keep = g("profile"), prof = keep ?? path.join(OUT, "profile"); // --profile DIR is kept for the next run
const ch = spawn(g("chrome"), ["--headless=new", ...gl(g("gl")), "--no-first-run", "--no-default-browser-check", "--disable-background-networking", "--disable-component-update", "--disable-sync", "--mute-audio", "--window-size=2000,1300", `--remote-debugging-port=${port}`, "--remote-debugging-address=127.0.0.1", `--user-data-dir=${prof}`, "about:blank"], { stdio: ["ignore", "ignore", "ignore"] });
for (const k of ["SIGALRM", "SIGTERM", "SIGINT"]) process.on(k, () => { ch.kill("SIGKILL"); process.exit(1); }); // a browser left behind would hold the profile
let tg; for (let k = 0; k < 200 && !tg; k++) { await sleep(100); try { tg = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find((t) => t.type === "page"); } catch {} }
const ws = new WebSocket(tg.webSocketDebuggerUrl); await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
let id = 0; const pend = new Map(), log = path.join(OUT, "page.log"); writeFileSync(log, "");
ws.onmessage = (m) => { const d = JSON.parse(m.data); if (d.id) { pend.get(d.id)?.(d); pend.delete(d.id); } if (d.method === "Runtime.consoleAPICalled") appendFileSync(log, `[${d.params.type}] ` + d.params.args.map((a) => a.value ?? a.description).join(" ") + "\n"); if (d.method === "Runtime.exceptionThrown") appendFileSync(log, "EXC " + JSON.stringify(d.params.exceptionDetails).slice(0, 1500) + "\n"); };
const send = (method, params = {}) => new Promise((r) => { pend.set(++id, r); ws.send(JSON.stringify({ id, method, params })); });
const ev = async (e) => { const r = (await send("Runtime.evaluate", { expression: e, returnByValue: true, awaitPromise: true })).result; return r?.exceptionDetails ? `EXC ${r.exceptionDetails.exception?.description ?? r.exceptionDetails.text}` : r?.result?.value; };
await send("Runtime.enable"); await send("Page.enable"); if (g("version")) { const ua = await ev("navigator.userAgent"); await send("Emulation.setUserAgentOverride", { userAgent: ua, userAgentMetadata: { fullVersionList: [{ brand: "Chromium", version: g("version") }], platform: "macOS", platformVersion: "27.0.0", architecture: "arm", model: "", mobile: false } }); } if (g("hide")) await send("Page.addScriptToEvaluateOnNewDocument", { source: `(() => { const until = ${+g("hide") * 1000}, raf = requestAnimationFrame.bind(window), hid = () => performance.now() < until; Object.defineProperty(document, "hidden", { get: hid }); Object.defineProperty(document, "visibilityState", { get: () => (hid() ? "hidden" : "visible") }); window.requestAnimationFrame = (f) => (hid() ? setTimeout(() => window.requestAnimationFrame(f), 250) : raf(f)); })()` });
	if (g("room")) { const origin = new URL(g("url")).origin, { usage } = (await send("Storage.getUsageAndQuota", { origin })).result; await send("Storage.overrideQuotaForOrigin", { origin, quotaSize: usage + +g("room") }); console.log("in use", usage, "bytes; room for", g("room"), "more"); }
	const t0 = performance.now(); await send("Page.navigate", { url: g("url") + (/[?&]dev=/.test(g("url")) ? "" : (g("url").includes("?") ? "&" : "?") + "dev=1") }); // the page gives its root console to tests only, and then saves nothing: an address with dev=1&save=1 asks for that
let got = 0, peak = 0, last = 0; const cons = path.join(OUT, "console.log"); writeFileSync(cons, "");
const mem = () => { const rows = execFileSync("ps", ["-axo", "pid=,ppid=,rss="], { encoding: "utf8" }).trim().split("\n").map((l) => l.trim().split(/\s+/).map(Number)), s = new Set([ch.pid]); let n; do { n = s.size; for (const [p, q] of rows) if (s.has(q)) s.add(p); } while (s.size > n); return Math.round(rows.filter((r) => s.has(r[0])).reduce((a, r) => a + r[2], 0) / 1024); };
const pull = async () => { const v = await ev(`JSON.stringify((window.android?.lines ?? []).slice(${got}, ${got} + 4000))`); try { const l = JSON.parse(v); got += l.length; if (l.length) appendFileSync(cons, l.join("\n") + "\n"); } catch {} };
const clicks = (g("clicks", "") || "").split(";").filter(Boolean).map((c) => { const [at, xy] = c.split(":"); return { at, xy: xy.split(",").map(Number) }; });
async function click(s) {
	while (clicks.length && (Number.isNaN(+clicks[0].at) ? (await ev(`window.android?.marks?.${clicks[0].at}`)) !== undefined : s >= +clicks[0].at)) {
		const { at, xy } = clicks.shift(), [x, y] = JSON.parse(await ev(`(() => { const e = window.vm?.evdev; if (e && !window.reached) { window.reached = []; const f = e.tabletButton.bind(e); e.tabletButton = (...a) => { window.reached.push(a[1]); return f(...a); }; } const c = document.getElementById("s"), r = c.getBoundingClientRect(), k = Math.min(r.width / c.width, r.height / c.height), w = c.width * k, h = c.height * k; return JSON.stringify([r.left + (r.width - w) / 2 + ${xy[0]} * w, r.top + (r.height - h) / 2 + ${xy[1]} * h]); })()`));
		const was = await ev("Object.keys(window.android?.marks ?? {}).at(-1)"); for (const type of ["mousePressed", "mouseReleased"]) { await send("Input.dispatchMouseEvent", { type, x, y, button: "left", buttons: type === "mousePressed" ? 1 : 0, clickCount: 1 }); await sleep(80); }
		console.log(`click at ${at} (${s.toFixed(1)} s, after ${was}):`, await ev("window.vm ? `${window.reached?.length} button events in the guest, saved ${window.android.marks.first_saved !== undefined}` : `the page is at ${Object.keys(window.android.marks).at(-1)}`"));
	}
}
let why = "time";
for (let k = 0; k < 2000 && Number.isNaN(+(clicks[0]?.at ?? 0)) && clicks[0].at === "look"; k++) { await click(0); await sleep(2); } // the saved picture: the machine is there 0.2 s later
while (performance.now() - t0 < SECS * 1000) {
	await sleep(500); await pull(); const s = (performance.now() - t0) / 1000;
	while (shots.length && s >= shots[0]) { const n = shots.shift(), u = await ev(`document.getElementById("s")?.toDataURL("image/png") ?? ""`); if (u?.startsWith("data:")) writeFileSync(path.join(OUT, `shot-${n}.png`), Buffer.from(u.split(",")[1], "base64")); }
	if (s - last > 3) { last = s; peak = Math.max(peak, mem()); if (peak > CAP) { why = `memcap ${peak}`; break; } }
	while (probes.length && s >= probes[0]) { const n = probes.shift(), r = await ev(`window.android.exec(${JSON.stringify(g("probe"))}).then((r) => r.stdout + r.stderr, (e) => "probe failed: " + e)`); appendFileSync(path.join(OUT, "probe.txt"), `== ${n} s\n${r}\n`); }
	await click(s);
	const hit = g("until") && (await ev(`${JSON.stringify(g("until").split(","))}.find((m) => window.android?.marks?.[m] !== undefined)`)); if (hit) { why = hit; await click(s); await sleep(5000); await pull(); break; }
}
if (g("exec")) { const r = await ev(`window.android.exec(${JSON.stringify(g("exec"))}).then((r) => r.stdout + (r.stderr ? "\\n[stderr] " + r.stderr : "") + "\\n[exit " + r.exitCode + "]", (e) => "exec failed: " + e)`); writeFileSync(path.join(OUT, "exec.txt"), String(r)); console.log(String(r).slice(0, 6000)); }
if (g("eval")) { const r = await ev(`Promise.resolve(${g("eval")}).then((r) => JSON.stringify(r), (e) => "failed: " + (e?.stack ?? e))`); writeFileSync(path.join(OUT, "eval.txt"), String(r)); console.log("eval", String(r).slice(0, 3000)); if (g("kill")) { ch.kill("SIGKILL"); await sleep(1000); process.exit(0); } await sleep(+g("after", 3) * 1000); }
await pull(); const u = await ev(`document.getElementById("s")?.toDataURL("image/png") ?? ""`); if (u?.startsWith("data:")) writeFileSync(path.join(OUT, "shot-end.png"), Buffer.from(u.split(",")[1], "base64"));
console.log(why, "peakRSS", peak, "MiB", await ev("JSON.stringify({ marks: window.android?.marks, state: window.android?.state, facts: window.android?.facts })"));
ws.close(); ch.kill(); await Promise.race([new Promise((r) => ch.once("exit", r)), sleep(4000)]); if (!keep) rmSync(prof, { recursive: true, force: true }); process.exit(0);
