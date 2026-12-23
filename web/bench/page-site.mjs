// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// page-site.mjs: visits the page that build.sh site makes, as a web host would serve it: from a path, by a server that sends no
// COOP, COEP or CSP. In headless Chromium with a profile of its own.
//   node page-site.mjs --chrome BIN --site DIR --out DIR [--file recovery.zip] [--visits N] [--profile DIR] [--size 1440x900] [--lang ja] [--query dev=1] [--rate BYTES_PER_S] [--rest SECONDS] [--gl software] [--incognito yes]
//        [--port N] [--base /a/path/] (a saved desktop belongs to its address: with these, another tool can open it later)
// Without --file: is the page cross-origin isolated, also in a worker, does the content policy hold in both, does anything leave for
// another address? With --incognito yes: does the page say no in such a window, before the download? With --file: the import, the first start and N visits after it, each in a new browser. What counts is a desktop that can be
// used, not a first picture: the taskbar in the picture and in the guest's own list, for the first start and for every visit, its wallpaper, and then an
// app opened with a click on the first visit (Settings), on the second (Files), and on the third (Settings, twice). A run where one of these is missing ends with exit code 1.
// --rest: after the first start the page is left alone until it has saved the desktop a second time, at most that long; without it the visits start
// from the first save. No debugger is attached to the workers then: the machine runs in them. Prints one JSON line for each
// step; OUT gets pictures of the window and requests.txt, every request that the server and, without --file, the browser saw.
import { spawn } from "node:child_process"; import { appendFileSync, createReadStream, mkdirSync, statSync, writeFileSync } from "node:fs"; import { createServer } from "node:http"; import path from "node:path";
const A = new Map(); for (let i = 2; i < process.argv.length; i += 2) A.set(process.argv[i].replace(/^--/, ""), process.argv[i + 1]);
const g = (k, d) => A.get(k) ?? d, sleep = (ms) => new Promise((r) => setTimeout(r, ms)), OUT = path.resolve(g("out")), root = path.resolve(g("site")), BASE = g("base", "/a/path/"), [W, H] = g("size", "1440x900").split("x").map(Number), reqs = path.join(OUT, "requests.txt"), say = (o) => console.log(JSON.stringify(o));
mkdirSync(OUT, { recursive: true }); writeFileSync(reqs, ""); let sent = 0, failed = 0, bad = 0; const RATE = +g("rate", 0);
const TYPE = { ".html": "text/html; charset=utf-8", ".js": "text/javascript", ".mjs": "text/javascript", ".css": "text/css", ".json": "application/json", ".wasm": "application/wasm", ".svg": "image/svg+xml", ".webp": "image/webp", ".mp4": "video/mp4", ".txt": "text/plain" };
const server = createServer((q, r) => {
	const u = decodeURIComponent(new URL(q.url, "http://x").pathname), f = u.startsWith(BASE) ? path.resolve(root, u.slice(BASE.length) || "index.html") : "";
	let st = null; try { if (f.startsWith(root + path.sep)) st = statSync(f); } catch {} if (!st?.isFile()) { failed++; appendFileSync(reqs, `server 404 ${u}\n`); r.writeHead(404); return r.end(); }
	appendFileSync(reqs, `server 200 ${u} ${st.size}\n`); sent += st.size; r.writeHead(200, { "Content-Type": TYPE[path.extname(f)] ?? "application/octet-stream", "Content-Length": st.size, "Cache-Control": "max-age=600" }); if (q.method === "HEAD") return r.end();
	const s = createReadStream(f, { highWaterMark: 1 << 16 }); if (RATE) s.on("data", () => { s.pause(); setTimeout(() => s.resume(), (65536 / RATE) * 1000); }); s.pipe(r);
}); await new Promise((r) => server.listen(+g("port", 0), "127.0.0.1", r)); const origin = `http://127.0.0.1:${server.address().port}`, home = origin + BASE;

async function browser() {
	const port = 21000 + Math.floor(Math.random() * 9000), ch = spawn(g("chrome"), ["--headless=new", ...(g("incognito") ? ["--incognito"] : []), ...(g("gl") === "software" ? ["--use-angle=swiftshader", "--enable-unsafe-swiftshader"] : ["--use-angle=metal", "--enable-gpu", "--ignore-gpu-blocklist"]), "--no-first-run", "--no-default-browser-check", "--disable-background-networking", "--disable-component-update", "--disable-sync", `--window-size=${W},${H}`, `--remote-debugging-port=${port}`, `--user-data-dir=${g("profile", path.join(OUT, "profile"))}`, ...(g("lang") ? [`--accept-lang=${g("lang")}`] : []), "about:blank"], { stdio: "ignore" });
	process.once("exit", () => ch.kill("SIGKILL")); // also when this script itself fails
	for (const k of ["SIGALRM", "SIGTERM", "SIGINT"]) process.once(k, () => { ch.kill("SIGKILL"); process.exit(1); });
	let tg; for (let k = 0; k < 200 && !tg; k++) { await sleep(100); try { tg = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find((t) => t.type === "page"); } catch {} }
	const ws = new WebSocket(tg.webSocketDebuggerUrl); await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; }); let id = 0, loads = 0; const pend = new Map(), workers = new Map(), away = [], errors = [];
	const send = (method, params = {}, sessionId) => new Promise((r) => { pend.set(++id, r); ws.send(JSON.stringify({ id, method, params, sessionId })); });
	const watch = (sessionId) => Promise.all([["Network.enable"], ["Runtime.enable"], ["Target.setAutoAttach", { autoAttach: true, waitForDebuggerOnStart: true, flatten: true }], ["Runtime.runIfWaitingForDebugger"]].map(([m, p]) => send(m, p, sessionId))); // sent at once: a paused worker answers some of them only when it runs
	ws.onmessage = (m) => {
		const d = JSON.parse(m.data), p = d.params; if (d.id) { pend.get(d.id)?.(d); pend.delete(d.id); return; }
		if (d.method === "Target.attachedToTarget") { workers.set(p.sessionId, { type: p.targetInfo.type, url: p.targetInfo.url.replace(home, "") }); void watch(p.sessionId); } if (d.method === "Target.detachedFromTarget") workers.delete(p.sessionId);
		if (d.method === "Network.requestWillBeSent") { appendFileSync(reqs, `browser ${p.request.method} ${p.request.url.slice(0, 200)}\n`); if (!p.request.url.startsWith(home) && !/^(data|blob):/.test(p.request.url)) away.push(p.request.url.slice(0, 120)); }
		if (d.method === "Page.frameNavigated" && !p.frame.parentId && p.frame.url.startsWith(home)) loads++; if (d.method === "Runtime.exceptionThrown") errors.push(String(p.exceptionDetails.exception?.description ?? p.exceptionDetails.text).slice(0, 300));
		if (d.method === "Runtime.consoleAPICalled" && p.type === "error") errors.push(p.args.map((a) => a.value ?? a.description).join(" ").slice(0, 300));
	};
	const ev = async (e, s) => { const r = (await send("Runtime.evaluate", { expression: e, returnByValue: true, awaitPromise: true, userGesture: true }, s)).result; return r?.exceptionDetails ? `EXC ${r.exceptionDetails.exception?.description ?? r.exceptionDetails.text}` : r?.result?.value; };
	await send("Page.enable"); await send("DOM.enable"); if (g("file")) await send("Runtime.enable"); else await watch(); await send("Emulation.setDeviceMetricsOverride", { width: W, height: H, deviceScaleFactor: 1, mobile: false });
	/** A click at "x,y" of the machine's screen, 0 to 1. The screen keeps its shape in the canvas, so there can be bars beside it. */
	const click = async (at) => { const [left, top, w, h] = JSON.parse(await ev(`(() => { const s = document.getElementById("s"), r = s.getBoundingClientRect(), k = Math.min(r.width / s.width, r.height / s.height), w = s.width * k, h = s.height * k; return JSON.stringify([r.left + (r.width - w) / 2, r.top + (r.height - h) / 2, w, h]); })()`)), [x, y] = at.split(",").map(Number), p = { x: left + x * w, y: top + y * h, button: "left", clickCount: 1 }; await send("Input.dispatchMouseEvent", { type: "mousePressed", ...p }); await sleep(60); await send("Input.dispatchMouseEvent", { type: "mouseReleased", ...p }); };
	const shot = async (name, full = false) => { const r = await send("Page.captureScreenshot", { format: "png", captureBeyondViewport: full }); if (r.result) writeFileSync(path.join(OUT, `${name}.png`), Buffer.from(r.result.data, "base64")); };
	const until = async (e, ms, every = 100) => { for (const t = performance.now(); performance.now() - t < ms; await sleep(every)) { const v = await ev(e); if (v && !String(v).startsWith("EXC")) return v; } return null; };
	return { send, ev, until, shot, click, workers, away, errors, get loads() { return loads; }, open: () => send("Page.navigate", { url: home + (g("query") || g("file") ? `?${g("query", "dev=1")}` : "") }), async close() { ws.close(); ch.kill(); await Promise.race([new Promise((r) => ch.once("exit", r)), sleep(6000)]); } };
}
// In the page: the strip of the screen where the taskbar is, and when it first looked like the strip `ref` (at most 3 % of it differs).
const STRIP = `(() => { const s = document.getElementById("s"), c = window.stripOf ??= Object.assign(document.createElement("canvas"), { width: 192, height: 12 }), k = c.getContext("2d", { willReadFrequently: true }); k.drawImage(s, 0, s.height * 0.94, s.width, s.height * 0.06, 0, 0, 192, 12); return [...k.getImageData(0, 0, 192, 12).data]; })()`;
// How many colours (3 bits each of red, green and blue) the middle of the screen has: a desktop without its wallpaper has only a few there.
const COLOURS = `(() => { const s = document.getElementById("s"), k = Object.assign(document.createElement("canvas"), { width: 96, height: 54 }).getContext("2d"), n = new Set(); k.drawImage(s, s.width * 0.3, s.height * 0.15, s.width * 0.45, s.height * 0.55, 0, 0, 96, 54); const p = k.getImageData(0, 0, 96, 54).data; for (let i = 0; i < p.length; i += 4) n.add((p[i] >> 5) * 64 + (p[i + 1] >> 5) * 8 + (p[i + 2] >> 5)); return n.size; })()`, FEW = 20;
const SEEN = (ref) => `(() => { const ref = ${JSON.stringify(ref)}; window.barAt = null; const look = setInterval(() => { if (!window.android?.marks?.first_frame) return; const p = ${STRIP}; let n = 0; for (let i = 0; i < p.length; i += 4) if (Math.abs(p[i] - ref[i]) + Math.abs(p[i + 1] - ref[i + 1]) + Math.abs(p[i + 2] - ref[i + 2]) > 48) n++; if (n <= 0.03 * 192 * 12) { window.barAt = Math.round(performance.now()); clearInterval(look); } }, 25); })()`;
// In the guest: is the taskbar drawn, and which app is in front?
const ASK = `window.android.exec("dumpsys window Taskbar | grep -o 'mDrawState=[A-Z_]*' | head -n 1; dumpsys activity activities | grep -m 1 topResumedActivity; echo processors $(cat /sys/devices/system/cpu/online)", 30000).then((r) => r.stdout.trim().split("\\n").map((l) => l.trim()), (e) => [String(e)])`;
const APPS = [["Settings", "0.92,0.555", /settings/i], ["Files", "0.63,0.974", /documentsui|\.files|nbu\.files/i], ["Settings", "0.92,0.555", /settings/i]], CLOSE = "0.841,0.124"; // where they are on this desktop, of the screen's width and height
const FIT = "document.documentElement.dataset.fit", ABROAD = `(async () => { const seen = []; const heard = (e) => seen.push(e.effectiveDirective + " " + e.blockedURI); addEventListener("securitypolicyviolation", heard); const r = await fetch("https://example.com/").then(() => "sent", (e) => e.name); await new Promise((r) => setTimeout(r, 200)); removeEventListener("securitypolicyviolation", heard); return r + ", " + (seen[0] ?? "no violation"); })()`;
let REF = null, b = await browser(); const t0 = performance.now(); await b.open(); const fit = await b.until(FIT, 30000);
say({ step: "first visit", fit, says: await b.ev("document.getElementById('fit').textContent"), ms: Math.round(performance.now() - t0), loads: b.loads, isolated: await b.ev("crossOriginIsolated"), sharedMemory: await b.ev("new WebAssembly.Memory({ initial: 1, maximum: 2, shared: true }).buffer instanceof SharedArrayBuffer"), url: (await b.ev("location.href")).replace(home, ""), errors: b.errors });
await sleep(1500); await b.shot("start"); await b.shot("start-whole", true);
if (g("incognito")) { if (fit !== "no") bad++; } else if (!g("file")) {
	const code = await b.ev("[...document.querySelectorAll('script[type=module]')].pop().src.replace(/site\\.js$/, 'kernel-worker.js')"); await b.ev(`void (window.probe = new Worker(${JSON.stringify(code)}, { type: "module" }))`); let s; for (let k = 0; k < 50 && !s; k++) { await sleep(100); s = [...b.workers].find(([, w]) => w.url.endsWith("kernel-worker.js"))?.[0]; }
	say({ step: "a worker", isolated: s && (await b.ev("crossOriginIsolated", s)), abroad: s && (await b.ev(ABROAD, s)) }); say({ step: "the page", abroad: await b.ev(ABROAD), inlineScript: await b.ev("(() => { const s = document.createElement('script'); s.textContent = 'window.ran = 1'; document.body.append(s); return window.ran === 1; })()") });
	const before = sent, NEW = `window.old ? "" : ${FIT}`; await b.ev("window.old = 1"); await b.send("Page.reload", { ignoreCache: true }); await b.until(NEW, 20000); say({ step: "reload without cache", fit: await b.ev(FIT), isolated: await b.ev("crossOriginIsolated"), loads: b.loads }); await b.ev("window.old = 1"); await b.open(); await b.until(NEW, 20000); say({ step: "second visit", fit: await b.ev(FIT), isolated: await b.ev("crossOriginIsolated"), loads: b.loads, bytesSinceFirst: sent - before });
} else {
	const doc = await b.send("DOM.getDocument"), pick = await b.send("DOM.querySelector", { nodeId: doc.result.root.nodeId, selector: "#file" }), t1 = performance.now(), mark = (k) => `window.android?.marks?.${k}`; await b.until("!document.getElementById('bring').hidden && document.getElementById('file').onchange", 20000);
	await b.send("DOM.setFileInputFiles", { files: [path.resolve(g("file"))], nodeId: pick.result.nodeId }); await sleep(8000); await b.shot("import"); const end = await b.until(`window.android?.marks?.first_saved ?? window.android?.marks?.first_failed ?? document.getElementById('fit').dataset.tone === 'stop'`, 720000, 250), at = Math.round(performance.now() - t1);
	const guest = await b.ev(ASK), colours = await b.ev(COLOURS), ready = colours > FEW && /HAS_DRAWN/.test(guest?.[0]) && /auncher/.test(guest?.[1]) && (g("query") || /processors 0-/.test(guest?.[2])); if (!ready || !(await b.ev("window.android?.marks?.first_saved"))) bad++; REF = await b.ev(STRIP);
	say({ step: "import and first start", desktop: ready, colours, guest, end, ms: at, marks: await b.ev("JSON.stringify(window.android?.marks)"), facts: await b.ev("JSON.stringify(window.android?.facts)"), says: await b.ev("document.querySelector('#first span').textContent"), view: await b.ev("document.documentElement.dataset.view"), sent, errors: b.errors }); await b.shot("desktop");
	if (g("rest")) { const t2 = performance.now(), later = await b.until("window.android?.marks?.later_saved ?? window.android?.facts?.notLater", +g("rest") * 1000, 250), ms = Math.round(performance.now() - t2); if (typeof later !== "number") bad++; say({ step: "second save", later, ms, colours: await b.ev(COLOURS), says: await b.ev("document.querySelector('#first span').textContent") }); await b.shot("rested"); }
	if (g("log")) writeFileSync(path.join(OUT, "console.log"), await b.ev("window.android.lines.join('\\n')"));
}
/**
 * Clicks at `at` and says when a window was there, when it looked as it does 30 s after the click (within 2 %), and what the machine did
 * in each of the first 15 seconds: how much of its time it worked, and how much it only waited for a disk, in %.
 */
async function opened(b, at) {
	const load = b.ev("window.android.exec('for i in 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do head -n 1 /proc/stat; sleep 1; done', 60000).then((r) => r.stdout, () => '')"); await sleep(200);
	await b.ev(`(() => { const c = document.createElement("canvas"), k = c.getContext("2d", { willReadFrequently: true }), s = document.getElementById("s"); c.width = 192; c.height = 108; const grab = () => { k.drawImage(s, 0, 0, 192, 108); return k.getImageData(28, 12, 136, 76).data; }, far = (p, q) => { let n = 0; for (let i = 0; i < p.length; i += 4) if (Math.abs(p[i] - q[i]) + Math.abs(p[i + 1] - q[i + 1]) + Math.abs(p[i + 2] - q[i + 2]) > 48) n++; return n / (p.length / 4); }; const base = grab(), at = [], t0 = performance.now(); window.opening = new Promise((done) => { const look = setInterval(() => { const t = performance.now() - t0; at.push([Math.round(t), grab()]); if (t < 30000) return; clearInterval(look); const end = at.at(-1)[1]; let ready = 0; for (const [t, p] of at) if (far(p, end) > 0.02) ready = t; done({ window: at.find(([, p]) => far(p, base) > 0.2)?.[0] ?? null, ready }); }, 50); }); })()`);
	await b.click(at); const ms = await b.ev("window.opening"), guest = await b.ev(ASK), rows = (await load).trim().split("\n").map((l) => l.trim().split(/\s+/).slice(1, 9).map(Number));
	const per = rows.slice(1).map((r, i) => { const d = r.map((v, k) => v - rows[i][k]), all = d.reduce((x, y) => x + y, 0); return [d[3] + d[4], d[4]].map((v, k) => Math.round(100 * (k ? v : all - v) / all)); }); return { ...ms, works: per.map(([v]) => v), waits: per.map(([, v]) => v), guest };
}
say({ step: "end", away: b.away, notFound: failed, sent }); await b.close();
for (let n = 1; g("file") && n <= +g("visits", 3); n++) {
	b = await browser(); const before = sent; await b.send("Page.addScriptToEvaluateOnNewDocument", { source: SEEN(REF) }); await b.open(); const f = await b.until("window.android?.marks?.first_frame", 60000, 20), bar = await b.until("window.barAt", 30000); await sleep(1500); const colours = await b.ev(COLOURS); await b.shot(`visit-${n}`);
	const o = { step: `visit ${n}`, firstPictureMs: f, taskbarMs: bar, colours, restored: await b.ev("window.android?.facts?.restored"), loads: b.loads, sent: sent - before }; if (!bar || !o.restored || !(colours > FEW)) bad++;
	const app = APPS[n - 1]; if (app) {
		const [name, at, re] = app, r = await opened(b, at); await b.shot(`visit-${n}-${name.toLowerCase()}`); Object.assign(o, { app: name, opened: r.window != null && re.test(r.guest?.[1]), ...r }); if (!o.opened) bad++;
		if (n === 3) { await b.click(CLOSE); await sleep(5000); const again = await opened(b, at); o.again = { ...again, opened: again.window != null && re.test(again.guest?.[1]) }; if (!o.again.opened) bad++; await b.shot(`visit-${n}-again`); } // closed with its own button, and opened once more
	}
	say({ ...o, marks: await b.ev("JSON.stringify(window.android?.marks)"), errors: b.errors }); await b.close();
}
server.close(); if (bad) console.log(`page-site.mjs: ${bad} steps that did not end as they should`); process.exit(bad ? 1 : 0);
