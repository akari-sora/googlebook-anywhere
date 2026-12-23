// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// page-update.mjs: somebody who was here before, and the page has changed since.
//   node page-update.mjs --chrome BIN --file recovery.zip --out DIR --from DIR --to DIR [--then DIR] [--rate BYTES]
// Each DIR is a page that build.sh site made; all are served at the same address, one after the other, by a server that sends no headers of
// its own. In headless Chrome with a new profile, as a visitor gets the page (no ?dev=1, so there is no root console).
//   1. --from: the file is chosen, the first start saves the desktop.   2. --to, with another machine: the kept page runs once more, from its
//   save, while the browser fetches the new one.   3. The new page: does it say so, does the old desktop stay until the new one is written, does
//   the image stay?   4. The desktop comes back; a click opens Settings, and its search takes what is typed (4-typed.png).   5. and 6. --then, the
//   same machine and another page around it: again the kept page first, then the new one, and the desktop comes back from the same save.
//   7. The browser has thrown the page's own files away, but not the desktop: they are loaded again, and the desktop comes back.
// --rate: the server sends so many bytes in a second. Each line has what was loaded, and what the page said about it while the visitor waited: in 7 it
// must say how much is there, and in 3 and 6 nothing of the page itself may be left to load.
// Prints one JSON line for each step and writes OUT/STEP.png; ends with 1 if one went wrong.
import { gl } from "./gl.mjs"; import { spawn } from "node:child_process"; import { createReadStream, mkdirSync, readFileSync, statSync, writeFileSync } from "node:fs"; import { createServer } from "node:http"; import path from "node:path";
const A = new Map(); for (let i = 2; i < process.argv.length; i += 2) A.set(process.argv[i].replace(/^--/, ""), process.argv[i + 1]);
const g = (k) => A.get(k), sleep = (ms) => new Promise((r) => setTimeout(r, ms)), OUT = path.resolve(g("out")), BASE = "/a/path/", TYPE = { ".html": "text/html; charset=utf-8", ".js": "text/javascript", ".mjs": "text/javascript", ".css": "text/css", ".json": "application/json", ".wasm": "application/wasm", ".svg": "image/svg+xml", ".webp": "image/webp", ".mp4": "video/mp4", ".woff2": "font/woff2" };
mkdirSync(OUT, { recursive: true }); let root = "", ch = null, bad = 0, asked = [], free = 0, opened = 0; const at = () => Math.round(performance.now() - opened); const RATE = +(g("rate") ?? 0); for (const k of ["SIGALRM", "SIGTERM", "SIGINT"]) process.on(k, () => { ch?.kill("SIGKILL"); process.exit(1); });
const server = createServer((q, r) => {
	const u = decodeURIComponent(new URL(q.url, "http://x").pathname), f = u.startsWith(BASE) ? path.resolve(root, u.slice(BASE.length) || "index.html") : ""; let st = null; try { if (f.startsWith(root + path.sep)) st = statSync(f); } catch {}
	if (!st?.isFile()) { r.writeHead(404); return r.end(); } const when = { at: at() }; if (q.method !== "HEAD") asked.push([path.relative(root, f), st.size, when]); r.writeHead(200, { "Content-Type": TYPE[path.extname(f)] ?? "application/octet-stream", "Content-Length": st.size, "Cache-Control": "max-age=600" }); if (q.method === "HEAD") return r.end(); r.once("close", () => { when.end = at(); when.whole = r.writableFinished; }); if (RATE) void slowly(createReadStream(f), r); else createReadStream(f).pipe(r);
}); await new Promise((r) => server.listen(0, "127.0.0.1", r)); const home = `http://127.0.0.1:${server.address().port}${BASE}`;

const KEPT = `(async () => { const o = {}, look = async (d, at) => { for await (const [k, h] of d.entries()) if (h.kind === "directory") await look(h, at + k + "/"); else (o[at.split("/")[0]] ??= []).push([at.slice(at.indexOf("/") + 1) + k, (await h.getFile()).size]); }; await look(await navigator.storage.getDirectory(), ""); return Object.fromEntries(Object.entries(o).map(([k, l]) => [k, { files: l.length, bytes: l.reduce((n, [, b]) => n + b, 0), names: l.map(([n]) => n).sort().join(" ") }])); })()`;
const NOW = `(() => { const a = window.android; return a && { marks: a.marks, state: document.querySelector("#first")?.dataset.state, says: document.querySelector("#first span")?.textContent, restored: a.facts.restored, settled: a.facts.settled, old: a.facts.old, console: a.lines.some((l) => /gbos\\.exec=1|kwtty/.test(l)) }; })()`;
const SEES = `(() => { const s = document.getElementById("s"), k = Object.assign(document.createElement("canvas"), { width: 192, height: 108 }).getContext("2d"); k.drawImage(s, 0, 0, 192, 108); return [...k.getImageData(28, 12, 136, 76).data]; })()`;
/** The search field of Settings, pixel by pixel: a blinking cursor changes about 50 of them, a word some hundreds. */
const FIELD = `(() => { const k = Object.assign(document.createElement("canvas"), { width: 360, height: 40 }).getContext("2d"); k.drawImage(document.getElementById("s"), 330, 170, 360, 40, 0, 0, 360, 40); const d = k.getImageData(0, 0, 360, 40).data, o = []; for (let i = 0; i < d.length; i += 4) o.push(d[i] + d[i + 1] + d[i + 2]); return o; })()`;
/** All answers together get RATE bytes in a second. */
async function slowly(from, r) { for await (const b of from) { const at = Math.max(free, performance.now()); free = at + (b.length / RATE) * 1000; await sleep(at - performance.now()); if (r.destroyed) return; r.write(b); } r.end(); }
/** One visit to the page in `dir`, in a browser of its own; `f` gets what it can do there. What it returns is printed; `need` says what was wrong. */
async function visit(step, dir, f, wants) {
	root = path.resolve(dir); asked = []; const port = 21000 + Math.floor(Math.random() * 9000), gone = new Promise((r) => { ch = spawn(g("chrome"), ["--headless=new", ...gl(g("gl")), "--no-first-run", "--no-default-browser-check", "--disable-background-networking", "--disable-component-update", "--disable-sync", "--mute-audio", "--window-size=1440,900", `--remote-debugging-port=${port}`, "--remote-debugging-address=127.0.0.1", `--user-data-dir=${path.join(OUT, "profile")}`, "about:blank"], { stdio: "ignore" }); ch.once("exit", r); });
	let tg; for (let k = 0; k < 200 && !tg; k++) { await sleep(100); try { tg = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find((t) => t.type === "page"); } catch {} } if (!tg) throw new Error("the browser did not start");
	const ws = new WebSocket(tg.webSocketDebuggerUrl); await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; }); let id = 0; const pend = new Map(), row = { step }, wrong = [], said = []; const worker = []; ws.onmessage = (m) => {
		const d = JSON.parse(m.data); pend.get(d.id)?.(d); pend.delete(d.id); if (d.method === "ServiceWorker.workerErrorReported") worker.push(`${at()} ms: ${d.params.errorMessage.errorMessage}`);
		if (d.method === "ServiceWorker.workerVersionUpdated") for (const v of d.params.versions) { const s = `version ${v.versionId}: ${v.runningStatus}, ${v.status}`; if (!worker.some((x) => x.endsWith(s))) worker.push(`${at()} ms: ${s}`); }
	};
	const send = (method, params = {}) => new Promise((r) => { pend.set(++id, r); ws.send(JSON.stringify({ id, method, params })); }), ev = async (e) => { const r = (await send("Runtime.evaluate", { expression: e, returnByValue: true, awaitPromise: true, userGesture: true })).result; return r?.exceptionDetails ? undefined : r?.result?.value; };
	const p = { ev, send, need: (ok, what) => { if (!ok) wrong.push(what); }, async until(e, secs) { for (const t = performance.now(); performance.now() - t < secs * 1000; await sleep(100)) { const v = await ev(e); if (v) return v; } wrong.push(`not within ${secs} s: ${e}`); return null; }, mark: (k, secs) => p.until(`window.android?.marks?.${k}`, secs),
		async click(x, y) { const [px, py] = await ev(`(() => { const c = document.getElementById("s"), r = c.getBoundingClientRect(), k = Math.min(r.width / c.width, r.height / c.height), w = c.width * k, h = c.height * k; return [r.left + (r.width - w) / 2 + ${x} * w, r.top + (r.height - h) / 2 + ${y} * h]; })()`); for (const type of ["mousePressed", "mouseReleased"]) { await send("Input.dispatchMouseEvent", { type, x: px, y: py, button: "left", clickCount: 1 }); await sleep(80); } },
		async shot(name) { writeFileSync(path.join(OUT, `${name}.png`), Buffer.from((await send("Page.captureScreenshot", { format: "png" })).result.data, "base64")); },
		async type(word) { for (const c of word) { for (const type of ["rawKeyDown", "keyUp"]) await send("Input.dispatchKeyEvent", { type, code: `Key${c.toUpperCase()}`, key: c, windowsVirtualKeyCode: c.toUpperCase().charCodeAt(0) }); await sleep(120); } },
		/** Settings is on the desktop; the time from a click on it until a fifth of the picture's middle is another one. */
		async opens() { const was = await ev(SEES), t = performance.now(); await p.click(0.92, 0.555); for (; performance.now() - t < 40000; await sleep(200)) { const is = await ev(SEES); let n = 0; for (let i = 0; i < is.length; i += 4) if (Math.abs(is[i] - was[i]) + Math.abs(is[i + 1] - was[i + 1]) + Math.abs(is[i + 2] - was[i + 2]) > 48) n++; if (n > is.length / 20) return Math.round(performance.now() - t); } wrong.push("the click changed nothing"); return null; } };
	const reads = setInterval(async () => { const s = await ev("(() => { const p = document.getElementById('parts'); return p?.checkVisibility() && p.textContent; })()"); if (s && s !== said.at(-1)) said.push(s); }, 150); p.said = said;
	try { await send("Page.enable"); await send("DOM.enable"); await send("ServiceWorker.enable"); opened = performance.now(); await send("Page.navigate", { url: home }); Object.assign(row, await f(p)); const now = await ev(NOW); p.need(now && (!wants || wants === one.version || !now.console), "this machine has the root console"); row.version = await ev("[...document.querySelectorAll('script[type=module]')].pop().src.match(/v\\/(\\w+)/)[1]"); Object.assign(row, { now }); p.need(!wants || row.version === wants, `the page is ${row.version}, not ${wants}`); } catch (e) { wrong.push(String(e?.stack ?? e)); }
	clearInterval(reads); row.loaded = Object.fromEntries([["page", (f) => !f.startsWith("parts/")], ["disks", (f) => f.startsWith("parts/")]].map(([k, is]) => { const l = asked.filter(([f]) => is(f)); return [k, { files: l.length, bytes: l.reduce((n, [, b]) => n + b, 0) }]; })); const k = asked.find(([f]) => f.endsWith("/kernel.wasm")); if (k) row.kernel = k[2]; row.worker = worker; if (said.length) row.waiting = [said[0], said.at(-1), said.length];
	await p.shot(step).catch(() => {}); void send("Browser.close"); await Promise.race([gone, sleep(8000)]); ch.kill("SIGKILL"); await gone; if (wrong.length) { bad++; row.wrong = wrong; } console.log(`${wrong.length ? "FAIL" : "PASS"} ${JSON.stringify(row)}`); return row;
}
const versionOf = (dir) => /src="v\/(\w+)\//.exec(readFileSync(path.join(dir, "index.html"), "utf8"))[1], A1 = versionOf(g("from")), A2 = versionOf(g("to")), A3 = g("then") && versionOf(g("then")); if (new Set([A1, A2, A3]).size < 3) throw new Error("two of the pages are the same");
const one = { version: A1 }; Object.assign(one, await visit("1-first", g("from"), async (p) => {
	await p.until("!document.getElementById('bring').hidden && document.getElementById('file').onchange", 30); const doc = await p.send("DOM.getDocument"), at = await p.send("DOM.querySelector", { nodeId: doc.result.root.nodeId, selector: "#file" }); await p.send("DOM.setFileInputFiles", { files: [path.resolve(g("file"))], nodeId: at.result.nodeId });
	const saved = await p.mark("first_saved", 400); return { saved, kept: await p.ev(KEPT) };
}, A1));
const image = (k) => Object.entries(k).filter(([d]) => !["gbos-snap", "gbos-parts", "gbos-prep"].includes(d)).map(([d, v]) => `${d}: ${v.names} ${v.bytes}`).join("; "), names = (v) => v.kept?.["gbos-snap"]?.names;
/**
 * The page that this browser keeps, in the visit in which it fetches the next one. Chrome 159 itself chooses when it looks for that. With a machine running it
 * did so 12 to 61 s after the opening where the kept page was one of the first two public versions, and after 4 and 5 s where it was this one; a call of
 * update() by the page, or a browser that had been open for a while with another tab, made little or no difference. The files were there 3.6 s after that,
 * at 4 MB/s. `worker` in the output says when each step was; an update that fails says why there.
 */
const once = async (p) => { const checked = await p.mark("checked", 60), n = await p.ev(NOW); p.need(n.restored === true, "it did not come back"); const t = performance.now(); await p.until("navigator.serviceWorker.getRegistration().then((r) => !!r.waiting)", 200); const nextIsThereMs = Math.round(performance.now() - t); return { checked, nextIsThereMs, kept: await p.ev(KEPT) }; };
await visit("2-kept-page", g("to"), once, A1);
/** While the visitor waits for files, the page says how much is there; and it never goes back. */
const says = (p) => { const n = p.said.map((s) => +/(\d+) %/.exec(s)?.[1]); p.need(!RATE || (n.length > 2 && n.every((x, i) => x >= (n[i - 1] ?? 0))), `it does not say how much is there: ${p.said.join(" | ")}`); }, there = (p) => { const l = asked.filter(([f]) => f.startsWith("v/")); p.need(!l.length, `it had to load ${l.map(([f]) => f).join(" ")}`); };
const three = await visit("3-other-machine", g("to"), async (p) => {
	const said = await p.until(`document.querySelector("#first")?.dataset.state === "renewed" && document.querySelector("#first span").textContent`, 60), starts = await p.mark("first_frame", 60); there(p); const during = await p.ev(KEPT); await p.shot("3-says");
	p.need(during["gbos-snap"]?.names === names(one), `the old desktop is gone before there is a new one: ${JSON.stringify(during["gbos-snap"])}`); p.need(image(during) === image(one.kept), `the image changed: ${image(during)}, it was ${image(one.kept)}`);
	const saved = await p.mark("first_saved", 400), later = await p.mark("later_saved", 700); const kept = await p.ev(KEPT); p.need(!kept["gbos-snap"].names.split(" ").some((n) => n !== "meta.json" && names(one).includes(n)), "files of the old desktop are left"); return { said, starts, saved, later, kept };
}, A2);
const back = async (p) => { const checked = await p.mark("checked", 60), woken = await p.mark("woken", 60), n = await p.ev(NOW); p.need(n.restored === true && n.settled === true && n.state === "restored", `restored ${n.restored}, settled ${n.settled}, it says ${n.state}`); await sleep(1500); return { checked, woken, settingsMs: await p.opens(), kept: await p.ev(KEPT) }; };
await visit("4-back", g("to"), async (p) => { const r = await back(p); await sleep(12000); await p.click(0.258, 0.176); await sleep(4000); const was = await p.ev(FIELD); await p.type("light"); await sleep(6000); const is = await p.ev(FIELD); r.typing = is.filter((v, i) => Math.abs(v - was[i]) > 48).length; p.need(r.typing > 150, "typing changed nothing"); await p.shot("4-typed"); return r; }, A2);
if (A3) { await visit("5-kept-page", g("then"), once, A2); const six = await visit("6-other-page", g("then"), async (p) => { const r = await back(p); there(p); await p.ev("caches.keys().then((l) => Promise.all(l.map((k) => caches.delete(k))))"); await p.send("Network.clearBrowserCache"); return r; }, A3), seven = await visit("7-files-gone", g("then"), async (p) => {
		if (RATE) { await p.until("document.getElementById('parts')?.checkVisibility()", 30); await p.shot("7-loading"); p.need(await p.ev("document.getElementById('full').getBoundingClientRect().bottom <= innerHeight"), "the button is cut off while files are loaded"); }
		const r = await back(p); says(p); return r;
	}, A3);
	for (const v of [six, seven]) if (!names(v) || names(v) !== names(three)) { bad++; console.log(`FAIL ${v.step} did not come back from the same save`); }
}
server.close(); console.log(bad ? `${bad} wrong` : "all as it should be"); process.exit(bad ? 1 : 0);
