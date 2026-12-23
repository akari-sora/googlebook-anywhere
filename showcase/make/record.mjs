// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// record.mjs: record one real run of a page in headless Chromium, frame by frame, with the time of each frame since the page
// was opened. No npm packages.
//   node record.mjs --chrome BIN --profile DIR --out DIR --url URL --do first|return|apps [--file recovery.zip] [--size 1920x1240]
//        [--session KEY=VALUE] [--linger S] [--limit S] [--quality 92] [--clicks x,y,wait;x,y,wait] [--mark first_saved] [--then later_saved]
//        [--cast 0] [--dpr 2] [--language ja]
// Writes DIR/f00001.jpg ... and DIR/run.json {frames:[[ms, file]], marks, first, rect}. A frame's time is Chromium's own
// presentation time minus performance.timeOrigin. "first" uses the sampler of the benchmark: a 54x96 thumbnail of the
// screen every 50 ms, the first one with at least a quarter of its pixels lit. With --do first the recording goes on until the page has
// --mark: "first_saved" is the end of the first start of our page. With --then the page stays open after the recording until it has that
// mark too: "later_saved" is its second save. "settled" in run.json: this visit started from the second save.
import { spawn } from "node:child_process";
import { mkdirSync, writeFileSync } from "node:fs";
import path from "node:path";
const A = new Map(); for (let i = 2; i < process.argv.length; i += 2) A.set(process.argv[i].replace(/^--/, ""), process.argv[i + 1]);
const g = (k, d) => A.get(k) ?? d, sleep = (ms) => new Promise((r) => setTimeout(r, ms)), OUT = g("out"), DO = g("do"), [W, H] = g("size", "1920x1240").split("x").map(Number), LIMIT = +g("limit", 240) * 1000, LINGER = +g("linger", 5) * 1000;
mkdirSync(OUT, { recursive: true }); const port = 21000 + Math.floor(Math.random() * 9000);
const ch = spawn(g("chrome"), ["--headless=new", "--use-angle=metal", "--enable-gpu", "--ignore-gpu-blocklist", "--no-first-run", "--no-default-browser-check", "--disable-background-networking", "--disable-component-update", "--disable-sync", "--mute-audio", "--hide-scrollbars", "--lang=en-US", `--window-size=${W},${H + 200}`, `--remote-debugging-port=${port}`, "--remote-debugging-address=127.0.0.1", `--user-data-dir=${g("profile")}`, "about:blank"], { stdio: "ignore", env: { ...process.env, TZ: "UTC" } });
let code = 1;
try {
	let t; for (let k = 0; k < 200 && !t; k++) { await sleep(100); try { t = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find((x) => x.type === "page"); } catch {} }
	const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
	let id = 0; const pend = new Map(), frames = [], errors = []; let casting = false;
	const send = (method, params = {}) => new Promise((r) => { pend.set(++id, r); ws.send(JSON.stringify({ id, method, params })); });
	ws.onmessage = (m) => {
		const d = JSON.parse(m.data); if (d.id) { pend.get(d.id)?.(d); pend.delete(d.id); return; }
		if (d.method === "Page.screencastFrame") { ws.send(JSON.stringify({ id: ++id, method: "Page.screencastFrameAck", params: { sessionId: d.params.sessionId } })); if (casting) frames.push([d.params.metadata.timestamp * 1000, Buffer.from(d.params.data, "base64")]); }
		if (d.method === "Runtime.exceptionThrown") errors.push(JSON.stringify(d.params.exceptionDetails).slice(0, 300));
	};
	const ev = async (e) => (await send("Runtime.evaluate", { expression: e, returnByValue: true, awaitPromise: true })).result?.result?.value;
	await send("Runtime.enable"); await send("Page.enable"); await send("DOM.enable");
	for (let k = 0, still = 0; still < 10; k++) { // the window itself gets the size of the recording inside, and rests: else the first pictures come in the size it had before
		const [w, h] = JSON.parse(await ev("JSON.stringify([innerWidth, innerHeight])")); if (k > 100) throw new Error(`the window stays at ${w}x${h}`);
		if (w === W && h === H) still++; else { still = 0; if (k % 5 === 0) { const { windowId, bounds: b } = (await send("Browser.getWindowForTarget")).result; await send("Browser.setWindowBounds", { windowId, bounds: { width: b.width + W - w, height: b.height + H - h } }); } }
		await sleep(100);
	}
	await send("Emulation.setDeviceMetricsOverride", { width: W, height: H, deviceScaleFactor: +g("dpr", 1), mobile: false });
	if (g("language")) await send("Page.addScriptToEvaluateOnNewDocument", { source: `Object.defineProperty(Navigator.prototype, "languages", { get: () => [${JSON.stringify(g("language"))}] })` }); // only this: a changed browser version would make the page drop its saved desktop
	await send("Emulation.setEmulatedMedia", { features: [{ name: "prefers-color-scheme", value: g("scheme", "light") }] });
	if (g("session")) { const [k, ...v] = g("session").split("="); await send("Page.addScriptToEvaluateOnNewDocument", { source: `try { if (!performance.__s) { performance.__s = 1; sessionStorage.setItem(${JSON.stringify(k)}, ${JSON.stringify(v.join("="))}); } } catch {}` }); }
	await send("Page.addScriptToEvaluateOnNewDocument", { source: `(()=>{if(window.__th)return;const T=window.__th=[];const c=document.createElement('canvas');c.width=54;c.height=96;const x=c.getContext('2d',{willReadFrequently:true});let src=null;setInterval(()=>{if(!src||!src.isConnected){src=[...document.querySelectorAll('canvas')].filter(k=>k.width>=700&&k.height>=700)[0];if(!src)return}x.drawImage(src,0,0,54,96);const d=x.getImageData(0,0,54,96).data;let n=0;for(let i=0;i<d.length;i+=4)if((d[i]>>5)*4+(d[i+1]>>6)>=5)n++;const s=n/(d.length/4);T.push([Math.round(performance.now()),s]);if(T.length>4000)T.shift();if(window.__first===undefined&&s>=0.25)window.__first=Math.round(performance.now())},50)})()` });
	if (g("cast", "1") === "1") { casting = true; await send("Page.startScreencast", { format: "jpeg", quality: +g("quality", 92), maxWidth: 2 * W, maxHeight: 2 * H, everyNthFrame: 1 }); }
	const wall = performance.now(); await send("Page.navigate", { url: g("url") });
	const marksOf = async () => (await ev("window.android?JSON.parse(JSON.stringify(window.android.marks)):{}")) ?? {}, notes = [], now = async () => ev("Math.round(performance.now())");
	const until = async (k) => { for (;;) { const m = await marksOf(); if (m[k] !== undefined) return m; if (performance.now() - wall > LIMIT) throw new Error(`no ${k} within the limit; ${JSON.stringify(m)} ${errors.join(" ")}`); await sleep(100); } };
	const click = async (x, y) => { const p = { x, y, button: "left", clickCount: 1 }; await send("Input.dispatchMouseEvent", { type: "mouseMoved", x, y }); await sleep(120); notes.push(["click", x, y, await now()]); await send("Input.dispatchMouseEvent", { type: "mousePressed", buttons: 1, ...p }); await sleep(70); await send("Input.dispatchMouseEvent", { type: "mouseReleased", ...p }); };
	if (DO === "first") {
		if (g("file")) { for (;;) { if (await ev("(()=>{const b=document.getElementById('bring'),f=document.getElementById('file');return !!b&&!b.hidden&&!f.disabled})()")) break; if (performance.now() - wall > LIMIT) throw new Error("never asked for the file"); await sleep(100); }
			await sleep(+g("ask", 1.5) * 1000); const root = (await send("DOM.getDocument")).result.root.nodeId, n = (await send("DOM.querySelector", { nodeId: root, selector: "#file" })).result.nodeId; notes.push(["file", await now()]); await send("DOM.setFileInputFiles", { nodeId: n, files: [g("file")] }); }
		await until(g("mark", "first_saved"));
	} else await until("touchable");
	await sleep(LINGER);
	for (const c of g("clicks", "").split(";").filter(Boolean)) { const [x, y, w] = c.split(",").map(Number); await click(x, y); await sleep(w * 1000); }
	const rect = await ev("(()=>{const c=[...document.querySelectorAll('canvas')].filter(k=>k.width>=700&&k.height>=700)[0];if(!c)return null;const r=c.getBoundingClientRect();return [r.x,r.y,r.width,r.height,c.width,c.height]})()"), origin = await ev("performance.timeOrigin");
	const first = await ev("window.__first"), ending = casting; casting = false; if (ending) await send("Page.stopScreencast"); if (g("then")) await until(g("then"));
	const marks = await marksOf(), settled = await ev("window.android?.facts?.settled ?? null");
	const list = frames.map(([ms, buf], i) => { const f = `f${String(i + 1).padStart(5, "0")}.jpg`; writeFileSync(path.join(OUT, f), buf); return [+(ms - origin).toFixed(1), f]; });
	writeFileSync(path.join(OUT, "run.json"), JSON.stringify({ do: DO, url: g("url").replace(/^https?:\/\/[^/]+/, ""), first, marks, settled, notes, rect, size: [W, H], errors, chrome: await ev("navigator.userAgent"), frames: list }));
	writeFileSync(path.join(OUT, "end.png"), Buffer.from((await send("Page.captureScreenshot", { format: "png" })).result.data, "base64"));
	const seen = list.filter(([ms]) => ms >= 0); console.log(JSON.stringify({ do: DO, first, touch: marks.touchable, woken: marks.woken ?? marks.woke, home: marks.home_screen_line, ready: marks.image_ready, settled, frames: seen.length, last: seen.at(-1)?.[0], rect, errors: errors.length })); code = 0;
} catch (e) { console.log("FAILED", String(e?.message ?? e).slice(0, 600)); } finally { ch.kill(); await Promise.race([new Promise((r) => ch.once("exit", r)), sleep(5000)]); }
process.exit(code);
