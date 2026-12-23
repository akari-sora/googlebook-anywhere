// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// update-files.mjs: which files a browser loads when the page has changed since the last visit, and what becomes of the visitor when that goes
// wrong. No machine starts, so no recovery.zip is needed; what a saved desktop does is in page-update.mjs.
//   node update-files.mjs --chrome BIN --from DIR --to DIR --out DIR [--rate BYTES_PER_SECOND] [--only CASE,CASE] [--gl chip]
// Both DIRs are exports of build.sh site; they are served at one address, one after the other. In headless Chrome with a profile of its own: a
// visitor opens --from, and its files are kept. Each case then starts from a copy of that profile, with --to on the server:
//   plain     the kept page runs once more, and the browser loads what is not the same as before, and the kernel. Then the new page, with a
//             server that has nothing below v/ any more: every script and both WebAssembly files are there, and the kernel comes out of the
//             browser's own cache, where Chrome keeps its compiled code.
//   damaged   a file of the kept version has other bytes under its right name and ETag: it is not taken over, but loaded.
//   cut       the server goes away in the middle of the kernel. The kept page goes on, now and without a server, and nothing waits to take its
//             place. The server is back: only the kernel is loaded, and of two files that were damaged meanwhile the one that the kept version does not have.
//   wrong     the server gives other bytes for one file than sw.js names: as with cut, until it gives the right ones. And again with the ETag of
//             the right ones: the browser then has the wrong bytes under it, and the server says that nothing has changed.
//   tabs      two tabs with the kept page; one of them takes the new one, and the other can still get each of its files and start its workers.
//   thrown    the browser throws the new version's files away while the kernel is loaded: what comes after that is not taken for all of it.
//   killed    the browser is killed in the middle of the kernel, and then while the new page takes over, at several moments.
//   room      the browser gives this address no room for the new files. Who has brought no image yet hears that there is no room for one; for
//             the others the kept page goes on, as with cut, until there is room.
// In every other visit of every case the page has to become ready, and in the end it has to be the new one, by itself. Prints one JSON line for each
// step; ends with 1 if one went wrong.
import { gl } from "./gl.mjs"; import { spawn } from "node:child_process"; import { createHash } from "node:crypto"; import { cpSync, existsSync, mkdirSync, readFileSync, readdirSync, statSync, writeFileSync } from "node:fs"; import { createServer } from "node:http"; import path from "node:path";
const A = new Map(); for (let i = 2; i < process.argv.length; i += 2) A.set(process.argv[i].replace(/^--/, ""), process.argv[i + 1]);
const need = (k) => A.get(k) ?? (console.error(`update-files.mjs: --${k} is missing`), process.exit(2)), sleep = (ms) => new Promise((r) => setTimeout(r, Math.max(0, ms))), sha = (b) => createHash("sha256").update(b).digest("hex");
const OUT = path.resolve(need("out")), CHROME = need("chrome"), FLAGS = gl(A.get("gl")), RATE = +(A.get("rate") ?? 0), BASE = "/a/path/", KERNEL = "kernel.wasm", CASES = ["plain", "damaged", "cut", "wrong", "tabs", "thrown", "killed", "room"], only = A.get("only")?.split(",") ?? CASES;
if (only.some((c) => !CASES.includes(c))) { console.error(`update-files.mjs: the cases are ${CASES.join(", ")}`); process.exit(2); } if (existsSync(path.join(OUT, "kept"))) { console.error(`update-files.mjs: ${OUT} is used already`); process.exit(2); } mkdirSync(OUT, { recursive: true });
/** The files of one version, without the version in their names: path to SHA-256. */
const listed = (dir) => { const [v] = readdirSync(path.join(dir, "v")), at = path.join(dir, "v", v); return { dir, v, size: statSync(path.join(at, "kernel.wasm")).size, files: new Map(readdirSync(at, { recursive: true, withFileTypes: true }).filter((e) => e.isFile()).map((e) => { const f = path.join(e.parentPath, e.name); return [path.relative(at, f).split(path.sep).join("/"), sha(readFileSync(f))]; })) }; };
const was = listed(path.resolve(need("from"))), is = listed(path.resolve(need("to"))); if (was.v === is.v) { console.error("update-files.mjs: both exports are the same version"); process.exit(2); }

// --- the server: like GitHub Pages it lets a file be kept for ten minutes, says when it has not changed, and gives the rest of a broken-off one
const TYPE = { ".html": "text/html; charset=utf-8", ".js": "text/javascript", ".mjs": "text/javascript", ".css": "text/css", ".json": "application/json", ".wasm": "application/wasm", ".svg": "image/svg+xml", ".webp": "image/webp", ".mp4": "video/mp4", ".woff2": "font/woff2" };
const S = { root: was.dir, rate: 0, empty: false, gone: false, cutAt: 0, wrong: "", tagged: false }, sockets = new Set(); let asked = [], sent = new Map(), free = 0;
const away = () => { S.gone = true; for (const s of sockets) s.destroy(); };
const server = createServer(async (q, r) => {
	const u = decodeURIComponent(new URL(q.url, "http://x").pathname).slice(BASE.length) || "index.html"; asked.push(u); let b = null; if (S.gone) return void r.destroy();
	for (const dir of u.startsWith("v/") ? (S.empty ? [] : [S.root, was.dir]) : [S.root]) try { const f = path.resolve(dir, u); if (!b && f.startsWith(dir + path.sep) && statSync(f).isFile()) b = readFileSync(f); } catch {} // the folder of the version before stays on the server
	if (!b) { r.writeHead(404); return r.end(); } const right = `"${sha(b).slice(0, 16)}"`; if (S.wrong && u.endsWith(`/${S.wrong}`)) { b = Buffer.from(b); b[b.length >> 1] ^= 1; }
	const tag = S.tagged ? right : `"${sha(b).slice(0, 16)}"`, head = { "Content-Type": TYPE[path.extname(u)] ?? "application/octet-stream", "Cache-Control": "max-age=600", ETag: tag, "Accept-Ranges": "bytes" }; if (q.headers["if-none-match"] === tag) { r.writeHead(304, head); return r.end(); }
	const from = /^bytes=(\d+)-$/.exec(q.headers.range ?? "")?.[1], start = from !== undefined && (!q.headers["if-range"] || q.headers["if-range"] === tag) && +from < b.length ? +from : null; if (start !== null) { head["Content-Range"] = `bytes ${start}-${b.length - 1}/${b.length}`; b = b.subarray(start); }
	r.writeHead(start === null ? 200 : 206, { ...head, "Content-Length": b.length }); if (q.method === "HEAD") return r.end(); const kernel = u.endsWith(`/${KERNEL}`);
	for (let i = 0; i < b.length; i += 65536) { const x = b.subarray(i, i + 65536); if (S.rate) { const at = Math.max(free, performance.now()); free = at + (x.length / S.rate) * 1000; await sleep(at - performance.now()); } if (r.destroyed) return; if (!r.write(x)) await new Promise((go) => { r.once("drain", go); r.once("close", go); }); sent.set(u, i + x.length); if (kernel && S.cutAt && i + x.length >= S.cutAt) return away(); }
	r.end();
}); server.on("connection", (s) => { sockets.add(s); s.once("close", () => sockets.delete(s)); }); await new Promise((r) => server.listen(0, "127.0.0.1", r)); const origin = `http://127.0.0.1:${server.address().port}`, home = origin + BASE;
const below = (v) => [...new Set(asked.filter((p) => p.startsWith(`v/${v}/`)).map((p) => p.slice(v.length + 3)))].sort();

// --- the browser
let ch = null; for (const k of ["SIGALRM", "SIGTERM", "SIGINT"]) process.on(k, () => process.exit(1)); process.once("exit", () => ch?.kill("SIGKILL"));
async function browser(profile) {
	const port = 21000 + Math.floor(Math.random() * 9000), gone = new Promise((r) => { ch = spawn(CHROME, ["--headless=new", ...FLAGS, "--no-first-run", "--no-default-browser-check", "--disable-background-networking", "--disable-component-update", "--disable-sync", "--window-size=1440,900", `--remote-debugging-port=${port}`, "--remote-debugging-address=127.0.0.1", `--user-data-dir=${profile}`, "about:blank"], { stdio: "ignore" }); ch.once("exit", r); }), mine = ch;
	const json = async (p, o) => (await fetch(`http://127.0.0.1:${port}/json/${p}`, o)).json(); let first = null; for (let k = 0; k < 200 && !first; k++) { await sleep(100); first = await json("list").then((l) => l.find((t) => t.type === "page"), () => null); } if (!first) throw new Error("the browser did not start");
	const tab = async (t) => {
		const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; }); let id = 0; const pend = new Map(); ws.onmessage = (m) => { const d = JSON.parse(m.data); pend.get(d.id)?.(d); pend.delete(d.id); }; ws.onclose = () => { for (const f of pend.values()) f({}); };
		const send = (method, params = {}) => new Promise((r) => { if (ws.readyState !== 1) return r({}); pend.set(++id, r); ws.send(JSON.stringify({ id, method, params })); }), ev = async (e) => { const r = (await send("Runtime.evaluate", { expression: e, returnByValue: true, awaitPromise: true, userGesture: true })).result; return r?.exceptionDetails ? undefined : r?.result?.value; };
		const until = async (e, secs = 60) => { for (const t = performance.now(); performance.now() - t < secs * 1000; await sleep(100)) { const v = await ev(e); if (v) return v; } return null; }; await send("Page.enable");
		const shot = async (name) => { const r = await send("Page.captureScreenshot", { format: "png" }); if (r.result) writeFileSync(path.join(OUT, `${name}.png`), Buffer.from(r.result.data, "base64")); };
		/** One visit: is the page ready, and which one is it? */
		const visit = async () => { asked = []; sent = new Map(); await send("Page.navigate", { url: "about:blank" }); await send("Page.navigate", { url: home }); return { ready: !!(await until(READY, 40)), version: named(await ev(VERSION)) }; };
		/** What becomes of the new version: "waits" (it is whole), or "none" (it was tried, and nothing is left of it that could take over). */
		const comes = async (secs = 120) => { let none = 0; for (const t = performance.now(); performance.now() - t < secs * 1000; await sleep(100)) { const r = await ev(REG); if (r?.waiting === "installed") return "waits"; none = r && !r.installing && asked.includes("sw.js") ? none + 1 : 0; if (none > 20) return "none"; } return "still loading"; };
		return { send, ev, until, shot, visit, comes, close: () => send("Page.close") };
	};
	const main = await tab(first); return { ...main, more: async () => tab(await json("new?about:blank", { method: "PUT" })), async end() { void main.send("Browser.close"); await Promise.race([gone, sleep(8000)]); mine.kill("SIGKILL"); await gone; }, async kill() { mine.kill("SIGKILL"); await gone; await sleep(500); } };
}
const named = (v) => (v === was.v ? "kept" : v === is.v ? "new" : v), VERSION = "document.querySelector('script[src]').src.match(/v\\/(\\w+)/)[1]", READY = "document.documentElement.dataset.fit === 'yes' && !document.getElementById('bring').hidden", REG = "navigator.serviceWorker.getRegistration().then((r) => ({ installing: r?.installing?.state, waiting: r?.waiting?.state, active: r?.active?.state }))";
const KEPT = (v) => `caches.open("gbos-site-${v}").then(async (c) => { const o = {}; for (const q of await c.keys()) { const f = q.url.split("/v/${v}/")[1]; if (f) o[f] = [...new Uint8Array(await crypto.subtle.digest("SHA-256", await (await c.match(q)).arrayBuffer()))].map((x) => x.toString(16).padStart(2, "0")).join(""); } return o; })`;
/** Other bytes in a kept file, under the same name and with the same headers. */
const DAMAGE = (v, f) => `caches.open("gbos-site-${v}").then(async (c) => { const q = (await c.keys()).find((q) => q.url.endsWith("/v/${v}/${f}")), r = await c.match(q), b = new Uint8Array(await r.arrayBuffer()); b[b.length >> 1] ^= 1; await c.put(q, new Response(b, { headers: r.headers })); return r.headers.get("ETag"); })`;
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b), short = (l) => (l.length > 30 ? [...l.slice(0, 30), `and ${l.length - 30} more`] : l); let bad = 0;
const step = (name, row, ...wrong) => { const w = wrong.filter(Boolean); if (w.length) bad++; console.log(`${w.length ? "FAIL" : "PASS"} ${JSON.stringify({ step: name, ...row, ...(w.length ? { wrong: w } : {}) })}`); };
/** All files of the new version are kept, each with its right hash. */
const whole = async (b) => { const k = (await b.ev(KEPT(is.v))) ?? {}; return same(Object.entries(k).sort(), [...is.files].sort()); };
/** The new page, with a server that has nothing for it any more. */
async function taken(b, name) {
	S.empty = true; const v = await b.visit(), wasm = (await b.ev(`Promise.all(["${KERNEL}", "virgl/virgl.wasm"].map(async (f) => { const r = await fetch("${BASE}v/${is.v}/" + f), b = await r.arrayBuffer(); return [f, r.status, [...new Uint8Array(await crypto.subtle.digest("SHA-256", b))].map((x) => x.toString(16).padStart(2, "0")).join(""), r.headers.has("content-security-policy")]; }))`)) ?? [], from = below(is.v); S.empty = false;
	step(name, { ...v, asked: from, wasm: wasm.map(([f, s, , made]) => `${f} ${s} ${made ? "kept by the page" : "from the browser's own cache"}`) }, v.version !== "new" && "it is not the new page", !v.ready && "the page is not ready", from.length > 0 && "it asked the server for its files", !(wasm.length === 2 && wasm.every(([f, s, h]) => s === 200 && h === is.files.get(f))) && "a WebAssembly file is missing or another one", wasm[0]?.[3] !== false && "the kernel does not come from the browser's own cache");
}
/** The kept page goes on, and nothing of the new one can take its place: also when there is no server at all. */
async function stays(b, name, v, state, row = {}) {
	const over = S.gone; S.gone = true; const again = await b.visit(), then = await b.comes(6); S.gone = over; await b.shot(`${name.replace(/\W+/g, "-")}-no-server`);
	step(name, { ...v, state, ...row, withoutServer: again, then }, v.version !== "kept" && "it is not the kept page", !v.ready && "the page is not ready", state !== "none" && "something is left that could take over, or it still loads", !(again.ready && again.version === "kept") && "without a server the kept page does not start", then === "waits" && "a version that is not whole waits");
}
/** With the server as it should be: the update is made whole, and loads no more than `loads`. */
async function finishes(b, name, loads) {
	const v = await b.visit(), state = await b.comes(), took = below(is.v), all = await whole(b);
	step(name, { ...v, state, loaded: short(took), whole: all }, v.version !== "kept" && "it is not the kept page", !v.ready && "the page is not ready", state !== "waits" && "the new one does not wait", !same(took, loads) && `it should have loaded ${loads.join(" ")}`, !all && "not every file of the new version is there with its hash");
	await taken(b, `${name}; then the new page, with nothing left on the server`);
}

// --- the visitor, and the cases
const KEPTAT = path.join(OUT, "kept"); let b = await browser(KEPTAT); const one = await b.visit(); await b.ev("document.getElementById('have').click()"); const got = await b.until(`caches.open("gbos-site-${was.v}").then((c) => c.keys()).then((l) => ["/${KERNEL}", "/virgl/virgl.wasm"].every((f) => l.some((q) => q.url.endsWith(f))))`); await sleep(2000);
const before = (await b.ev(KEPT(was.v))) ?? {}, had = new Set(Object.values(before)), changed = [...is.files].filter(([p, h]) => p === KERNEL || !had.has(h)).map(([p]) => p).sort(); // the workers come only with a machine: what the first visit had no use for is not there to be taken
step("the first version", { ...one, kept: Object.keys(before).length, changed: changed.length, of: is.files.size }, one.version !== "kept" && "another version", !one.ready && "the page is not ready", !got && "its files are not kept"); await b.end(); if (bad) process.exit(1);
const kept = Object.keys(before).filter((f) => f !== KERNEL && is.files.get(f) === before[f]), victim = kept.includes("virgl/virgl.wasm") ? "virgl/virgl.wasm" : kept[0], one_ = changed.includes("site.js") ? "site.js" : changed.find((f) => f !== KERNEL);
const start = async (name) => { Object.assign(S, { root: is.dir, rate: RATE, empty: false, gone: false, cutAt: 0, wrong: "", tagged: false }); const at = path.join(OUT, name); cpSync(KEPTAT, at, { recursive: true, verbatimSymlinks: true }); return browser(at); };
const CASE = {
	async plain() { const b = await start("plain"); await finishes(b, "plain", changed); await b.end(); },
	async damaged() {
		const b = await start("damaged"); S.root = was.dir; await b.visit(); const tag = await b.ev(DAMAGE(was.v, victim)); S.root = is.dir;
		await finishes(b, `damaged: ${victim} with other bytes under its ETag ${tag}`, [...changed, victim].sort()); await b.end();
	},
	async cut() {
		const b = await start("cut"); S.cutAt = 4 << 20; const v = await b.visit(), state = await b.comes(), there = (await b.ev(KEPT(is.v))) ?? {}; S.cutAt = 0;
		await stays(b, "cut: the server went away in the middle of the kernel", v, state, { kernelSent: sent.get(`v/${is.v}/${KERNEL}`), there: Object.keys(there).length });
		const old = kept.find((f) => f in there), f = changed.find((f) => f in there); for (const x of [old, f]) await b.ev(DAMAGE(is.v, x)); S.gone = false; // the first of them is still there from the version before, the second is not
		await finishes(b, `cut: the server is back; in the new version ${old} and ${f} were damaged meanwhile`, [...is.files.keys()].filter((p) => !(p in there) || p === f).sort()); await b.end();
	},
	async wrong() {
		const b = await start("wrong"); S.wrong = one_; const v = await b.visit(), state = await b.comes(); S.wrong = ""; await stays(b, `wrong: other bytes for ${one_}`, v, state); await finishes(b, "wrong: now the right ones", [one_]); await b.end();
		const c = await start("wrong-tagged"); S.wrong = one_; S.tagged = true; const w = await c.visit(), left = await c.comes(); S.wrong = ""; await stays(c, `wrong: once other bytes for ${one_} under the ETag of the right ones`, w, left); await finishes(c, "wrong: the right ones under that ETag, which the browser believes to have", [one_]); await c.end();
	},
	async tabs() {
		const b = await start("tabs"); S.root = was.dir; const two = await b.more(); await two.visit(); S.root = is.dir; const v = await b.visit(), state = await b.comes(), now = await b.visit(), files = [...was.files]; // the first tab takes the new page, the second still runs the kept one
		const still = await two.ev(VERSION), all = await two.ev(`Promise.all(${JSON.stringify(files.map(([f]) => f))}.map(async (f) => { const r = await fetch("${BASE}v/${was.v}/" + f); return r.ok ? [...new Uint8Array(await crypto.subtle.digest("SHA-256", await r.arrayBuffer()))].map((x) => x.toString(16).padStart(2, "0")).join("") : r.status; }))`), other = files.filter(([, h], i) => all?.[i] !== h).map(([f]) => f), worker = await two.ev(`new Promise((r) => { const w = new Worker("${BASE}v/${was.v}/snap-worker.js", { type: "module" }); w.onmessage = (e) => r("answers: " + JSON.stringify(e.data).slice(0, 80)); w.onerror = (e) => { e.preventDefault(); r("does not start"); }; setTimeout(r, 10000, "says nothing"); w.postMessage({ t: "load", dir: "none", file: "none" }); })`), film = files.find(([f]) => f.endsWith(".mp4"))?.[0], part = film && (await two.ev(`fetch("${BASE}v/${was.v}/${film}", { headers: { Range: "bytes=1000-" } }).then(async (r) => [r.status, (await r.arrayBuffer()).byteLength])`)), size = film && statSync(path.join(was.dir, "v", was.v, film)).size; // one that this tab has not used yet; any answer will do
		step("tabs: one takes the new page, the other keeps the one it has", { first: v, state, then: now, second: named(still), notItsOwnFiles: other, worker, partOfTheFilm: part, theFilm: size }, !(v.ready && v.version === "kept") && "the first visit is not the kept page", state !== "waits" && "the new one does not wait", !(now.ready && now.version === "new") && "the first tab does not get the new page", named(still) !== "kept" && "the second tab lost its page", other.length > 0 && "the second tab does not get its files", !worker?.startsWith("answers") && "a worker of the second tab does not start", film && !(part?.[0] === 206 ? part[1] === size - 1000 : part?.[0] === 200 && part[1] === size) && "a part of the film comes as if it were all of it");
		const after = await two.visit(); step("tabs: the second one, opened again", after, !(after.ready && after.version === "new") && "it is not the new page"); await two.close(); await taken(b, "tabs: the first one again, with nothing left on the server"); await b.end();
	},
	async thrown() {
		const b = await start("thrown"); S.rate = RATE || 4 << 20; const v = await b.visit(); for (let i = 0; i < 1200 && !(sent.get(`v/${is.v}/${KERNEL}`) > 4 << 20); i++) await sleep(50); const n = sent.get(`v/${is.v}/${KERNEL}`) ?? 0, there = Object.keys((await b.ev(KEPT(is.v))) ?? {}).length, gone = await b.ev(`caches.delete("gbos-site-${is.v}")`), then = sent.get(`v/${is.v}/${KERNEL}`) ?? 0, state = await b.comes(); S.rate = RATE;
		if (!(n > 0 && then < is.size) || !gone) step("thrown: in the middle of the kernel", { kernelSent: n, then, there, gone }, "it was not in the middle"); await stays(b, "thrown: the browser threw the new files away while the kernel was loaded", v, state, { kernelSent: n, there }); await finishes(b, "thrown: the next visit", changed); await b.end();
	},
	async killed() {
		let b = await start("killed"); const at = path.join(OUT, "killed"); S.rate = RATE || 4 << 20; void b.visit(); for (let i = 0; i < 1200 && !(sent.get(`v/${is.v}/${KERNEL}`) > 4 << 20); i++) await sleep(50); const n = sent.get(`v/${is.v}/${KERNEL}`) ?? 0; await b.kill(); S.rate = RATE;
		b = await browser(at); const v = await b.visit(), state = await b.comes(), all = await whole(b); step("killed in the middle of the kernel: the next visit", { kernelSent: n, ...v, state, loaded: short(below(is.v)), whole: all }, !(n > 0 && n < 13e6) && "it was not in the middle", !v.ready && "the page is not ready", v.version !== "kept" && "it is not the kept page", state !== "waits" && "the new one does not wait", !all && "not every file is there with its hash"); await b.end();
		const base = path.join(OUT, "killed-whole"); cpSync(at, base, { recursive: true, verbatimSymlinks: true });
		for (const ms of [30, 100, 200, 400, 800]) { const p = path.join(OUT, `killed-${ms}`); cpSync(base, p, { recursive: true, verbatimSymlinks: true }); b = await browser(p); void b.visit(); await sleep(ms); await b.kill(); b = await browser(p); const v = await b.visit(), then = await b.visit(); step(`killed ${ms} ms after the visit in which the new page takes over: the next two visits`, { next: v, then }, !v.ready && "the page is not ready", !(then.ready && then.version === "new") && "it does not end with the new page"); await b.end(); }
	},
	async room() {
		const b = await start("room"); S.root = was.dir; await b.visit(); const { usage } = await b.ev("navigator.storage.estimate().then((e) => ({ usage: e.usage }))"); const quota = async (more) => (await b.send("Storage.overrideQuotaForOrigin", { origin, ...(more === null ? {} : { quotaSize: usage + more }) })).error?.message; const said = await quota(4 << 20); S.root = is.dir;
		const none = await b.visit(), left = await b.comes(), words = await b.ev("document.documentElement.dataset.fit === 'no' && document.getElementById('fit').innerText.slice(0, 90)"); await b.shot("room-no-image"); step("room: a visitor without an image", { ...none, state: left, words }, none.version !== "kept" && "it is not the kept page", left !== "none" && "something is left that could take over", !words && "it does not say that there is no room");
		await b.send("Page.addScriptToEvaluateOnNewDocument", { source: "try { localStorage.setItem('gbos-had-image', '1'); } catch {}" }); const v = await b.visit(), state = await b.comes(), there = (await b.ev(KEPT(is.v))) ?? {}; await b.shot("room-image"); await stays(b, "room: 4 MB more than what is there", v, state, { used: usage, refused: said, there: Object.keys(there).length }); await quota(null);
		await finishes(b, "room: now there is room", [...is.files.keys()].filter((p) => !(p in there)).sort()); await b.end();
	},
};
for (const c of only) try { await CASE[c](); } catch (e) { step(c, {}, String(e?.stack ?? e).slice(0, 400)); ch?.kill("SIGKILL"); }
console.log(bad ? `${bad} steps went wrong` : "all steps as they should be"); process.exit(bad ? 1 : 0);
