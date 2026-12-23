// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// page-site.mjs: visits the page that build.sh site makes, as a web host would serve it: from a path, by a server that sends no
// COOP, COEP or CSP. In headless Chromium with a profile of its own.
//   node page-site.mjs --chrome BIN --site DIR --out DIR [--file recovery.zip] [--visits N] [--profile DIR] [--size 1440x900] [--lang ja] [--query dev=1] [--rate BYTES_PER_S] [--gl software]
// Without --file: is the page cross-origin isolated, also in a worker, does the content policy hold in both, does anything leave for
// another address? With it: the import, the first start and N visits after it, each in a new browser. Prints one JSON line for each
// step; OUT gets pictures of the window and requests.txt, every request that the server and the browser saw.
import { spawn } from "node:child_process"; import { appendFileSync, createReadStream, mkdirSync, statSync, writeFileSync } from "node:fs"; import { createServer } from "node:http"; import path from "node:path";
const A = new Map(); for (let i = 2; i < process.argv.length; i += 2) A.set(process.argv[i].replace(/^--/, ""), process.argv[i + 1]);
const g = (k, d) => A.get(k) ?? d, sleep = (ms) => new Promise((r) => setTimeout(r, ms)), OUT = path.resolve(g("out")), root = path.resolve(g("site")), BASE = "/a/path/", [W, H] = g("size", "1440x900").split("x").map(Number), reqs = path.join(OUT, "requests.txt"), say = (o) => console.log(JSON.stringify(o));
mkdirSync(OUT, { recursive: true }); writeFileSync(reqs, ""); let sent = 0, failed = 0; const RATE = +g("rate", 0);
const TYPE = { ".html": "text/html; charset=utf-8", ".js": "text/javascript", ".mjs": "text/javascript", ".css": "text/css", ".json": "application/json", ".wasm": "application/wasm", ".svg": "image/svg+xml", ".webp": "image/webp", ".mp4": "video/mp4", ".txt": "text/plain" };
const server = createServer((q, r) => {
	const u = decodeURIComponent(new URL(q.url, "http://x").pathname), f = u.startsWith(BASE) ? path.resolve(root, u.slice(BASE.length) || "index.html") : "";
	let st = null; try { if (f.startsWith(root + path.sep)) st = statSync(f); } catch {} if (!st?.isFile()) { failed++; appendFileSync(reqs, `server 404 ${u}\n`); r.writeHead(404); return r.end(); }
	appendFileSync(reqs, `server 200 ${u} ${st.size}\n`); sent += st.size; r.writeHead(200, { "Content-Type": TYPE[path.extname(f)] ?? "application/octet-stream", "Content-Length": st.size, "Cache-Control": "max-age=600" }); if (q.method === "HEAD") return r.end();
	const s = createReadStream(f, { highWaterMark: 1 << 16 }); if (RATE) s.on("data", () => { s.pause(); setTimeout(() => s.resume(), (65536 / RATE) * 1000); }); s.pipe(r);
}); await new Promise((r) => server.listen(0, "127.0.0.1", r)); const origin = `http://127.0.0.1:${server.address().port}`, home = origin + BASE;

async function browser() {
	const port = 21000 + Math.floor(Math.random() * 9000), ch = spawn(g("chrome"), ["--headless=new", ...(g("gl") === "software" ? ["--use-angle=swiftshader", "--enable-unsafe-swiftshader"] : ["--use-angle=metal", "--enable-gpu", "--ignore-gpu-blocklist"]), "--no-first-run", "--no-default-browser-check", "--disable-background-networking", "--disable-component-update", "--disable-sync", `--window-size=${W},${H}`, `--remote-debugging-port=${port}`, `--user-data-dir=${g("profile", path.join(OUT, "profile"))}`, ...(g("lang") ? [`--accept-lang=${g("lang")}`] : []), "about:blank"], { stdio: "ignore" });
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
	await send("Page.enable"); await send("DOM.enable"); await watch(); await send("Emulation.setDeviceMetricsOverride", { width: W, height: H, deviceScaleFactor: 1, mobile: false });
	const shot = async (name, full = false) => { const r = await send("Page.captureScreenshot", { format: "png", captureBeyondViewport: full }); if (r.result) writeFileSync(path.join(OUT, `${name}.png`), Buffer.from(r.result.data, "base64")); };
	const until = async (e, ms, every = 100) => { for (const t = performance.now(); performance.now() - t < ms; await sleep(every)) { const v = await ev(e); if (v && !String(v).startsWith("EXC")) return v; } return null; };
	return { send, ev, until, shot, workers, away, errors, get loads() { return loads; }, open: () => send("Page.navigate", { url: home + (g("query") ? `?${g("query")}` : "") }), async close() { ws.close(); ch.kill(); await Promise.race([new Promise((r) => ch.once("exit", r)), sleep(6000)]); } };
}
const FIT = "document.documentElement.dataset.fit", ABROAD = `(async () => { const seen = []; const heard = (e) => seen.push(e.effectiveDirective + " " + e.blockedURI); addEventListener("securitypolicyviolation", heard); const r = await fetch("https://example.com/").then(() => "sent", (e) => e.name); await new Promise((r) => setTimeout(r, 200)); removeEventListener("securitypolicyviolation", heard); return r + ", " + (seen[0] ?? "no violation"); })()`;
let b = await browser(); const t0 = performance.now(); await b.open(); const fit = await b.until(FIT, 20000);
say({ step: "first visit", fit, says: await b.ev("document.getElementById('fit').textContent"), ms: Math.round(performance.now() - t0), loads: b.loads, isolated: await b.ev("crossOriginIsolated"), sharedMemory: await b.ev("new WebAssembly.Memory({ initial: 1, maximum: 2, shared: true }).buffer instanceof SharedArrayBuffer"), url: (await b.ev("location.href")).replace(home, ""), errors: b.errors });
await sleep(1500); await b.shot("start"); await b.shot("start-whole", true);
if (!g("file")) {
	const code = await b.ev("[...document.querySelectorAll('script[type=module]')].pop().src.replace(/site\\.js$/, 'kernel-worker.js')"); await b.ev(`void (window.probe = new Worker(${JSON.stringify(code)}, { type: "module" }))`); let s; for (let k = 0; k < 50 && !s; k++) { await sleep(100); s = [...b.workers].find(([, w]) => w.url.endsWith("kernel-worker.js"))?.[0]; }
	say({ step: "a worker", isolated: s && (await b.ev("crossOriginIsolated", s)), abroad: s && (await b.ev(ABROAD, s)) }); say({ step: "the page", abroad: await b.ev(ABROAD), inlineScript: await b.ev("(() => { const s = document.createElement('script'); s.textContent = 'window.ran = 1'; document.body.append(s); return window.ran === 1; })()") });
	const before = sent, NEW = `window.old ? "" : ${FIT}`; await b.ev("window.old = 1"); await b.send("Page.reload", { ignoreCache: true }); await b.until(NEW, 20000); say({ step: "reload without cache", fit: await b.ev(FIT), isolated: await b.ev("crossOriginIsolated"), loads: b.loads }); await b.ev("window.old = 1"); await b.open(); await b.until(NEW, 20000); say({ step: "second visit", fit: await b.ev(FIT), isolated: await b.ev("crossOriginIsolated"), loads: b.loads, bytesSinceFirst: sent - before });
} else {
	const doc = await b.send("DOM.getDocument"), pick = await b.send("DOM.querySelector", { nodeId: doc.result.root.nodeId, selector: "#file" }), t1 = performance.now(), mark = (k) => `window.android?.marks?.${k}`; await b.until("!document.getElementById('bring').hidden && document.getElementById('file').onchange", 20000);
	await b.send("DOM.setFileInputFiles", { files: [path.resolve(g("file"))], nodeId: pick.result.nodeId }); await sleep(8000); await b.shot("import"); const end = await b.until(`window.android?.marks?.first_saved ?? window.android?.marks?.first_failed ?? document.getElementById('fit').dataset.tone === 'stop'`, 420000, 250), at = Math.round(performance.now() - t1);
	const inside = {}; for (const [s, w] of b.workers) if (w.type === "worker") inside[`${w.url.split("/").pop()} ${Object.keys(inside).length}`] = await b.ev("crossOriginIsolated", s);
	say({ step: "import and first start", end, ms: at, marks: await b.ev("JSON.stringify(window.android?.marks)"), facts: await b.ev("JSON.stringify(window.android?.facts)"), says: await b.ev("document.querySelector('#first span').textContent"), workersIsolated: inside, view: await b.ev("document.documentElement.dataset.view"), sent, errors: b.errors }); await b.shot("desktop");
	if (g("log")) writeFileSync(path.join(OUT, "console.log"), await b.ev("window.android.lines.join('\\n')"));
}
say({ step: "end", away: b.away, notFound: failed, sent }); await b.close();
for (let n = 1; g("file") && n <= +g("visits", 3); n++) {
	b = await browser(); const before = sent; await b.open(); const f = await b.until("window.android?.marks?.first_frame", 60000, 20); await sleep(4000); await b.shot(`visit-${n}`);
	say({ step: `visit ${n}`, firstPictureMs: f, marks: await b.ev("JSON.stringify(window.android?.marks)"), restored: await b.ev("window.android?.facts?.restored"), loads: b.loads, sent: sent - before, away: b.away, errors: b.errors }); await b.close();
}
server.close(); process.exit(0);
