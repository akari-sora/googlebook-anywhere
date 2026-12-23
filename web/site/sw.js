// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// sw.js: the service worker of the page on a web address. It does two things:
//   1. It adds the headers a static host does not send. Shared memory, which a machine with several processors needs, exists
//      only in a page with COOP and COEP ("cross-origin isolated"), and the content policy lets the page talk to nobody else.
//   2. It keeps the page's own files, each checked by SHA-256, so a later visit needs no network and never mixes two versions.
// make.mjs fills in FILES (path: SHA-256 in base64), BIG (path: bytes, of the files that take a moment) and BUILD. It reads and sends nothing of yours.
const BUILD = "", FILES = {}, BIG = {};
const CACHE = `gbos-site-${BUILD}`, SCOPE = new URL("./", location.href).href;
const TYPES = { html: "text/html; charset=utf-8", js: "text/javascript; charset=utf-8", mjs: "text/javascript; charset=utf-8", css: "text/css; charset=utf-8", json: "application/json", wasm: "application/wasm", svg: "image/svg+xml", webp: "image/webp", jpg: "image/jpeg", png: "image/png", woff2: "font/woff2", mp4: "video/mp4", webm: "video/webm" };
const POLICY = "default-src 'none'; script-src 'self' 'wasm-unsafe-eval'; worker-src 'self'; connect-src 'self'; img-src 'self'; media-src 'self'; style-src 'self'; font-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'";
const headers = (path) => ({
	"Content-Type": TYPES[path.split(".").pop()] ?? "application/octet-stream", ...(FILES[path] ? { ETag: `"${FILES[path]}"` } : {}), "Cache-Control": "no-store", "X-Content-Type-Options": "nosniff", "Referrer-Policy": "no-referrer",
	"Cross-Origin-Opener-Policy": "same-origin", "Cross-Origin-Embedder-Policy": "require-corp", "Cross-Origin-Resource-Policy": "same-origin", "Content-Security-Policy": POLICY,
});
const sha256 = async (b) => btoa(String.fromCharCode(...new Uint8Array(await crypto.subtle.digest("SHA-256", b))));
/** How much is there of each big file that was loaded since this worker began. */
const got = new Map(); let told = false;
/**
 * The pages hear how much is there (site.ts), and each time of all big files that were loaded or still have to be: who hears of one alone takes it for everything, and stands
 * at 98 % of a small one while the big one begins. A file that is kept is not among them. A page of the version before knows only `path`, `got` and `of`.
 */
async function tell(path) {
	told = true; const cache = await caches.open(CACHE), kept = new Set(); for (const p of Object.keys(BIG)) if (await cache.match(SCOPE + p)) kept.add(p); const tabs = await self.clients.matchAll({ type: "window" });
	const all = Object.entries(BIG).filter(([p]) => got.has(p) || !kept.has(p)).map(([p, of]) => [p, got.get(p) ?? 0, of]); for (const c of tabs) c.postMessage({ path, got: got.get(path), of: BIG[path], all });
}
/** Nothing more has to come of it: it is there, or it does not come at all. */
const over = (path) => { if (!Object.hasOwn(BIG, path)) return; got.set(path, BIG[path]); if (told) void tell(path); };
/** What the server sends of a file. While a big one comes, the pages hear of it. It can be asked for twice at the same time: the one that is further counts. */
function read(r, path) {
	const of = BIG[path]; let n = 0, at = 0; if (!of) return r.arrayBuffer(); if (!(got.get(path) < of)) got.set(path, 0);
	const say = () => { at = Date.now(); got.set(path, Math.max(n, got.get(path))); void tell(path); }; say();
	return new Response(r.body.pipeThrough(new TransformStream({ transform(x, c) { n += x.length; c.enqueue(x); if (n >= of || Date.now() - at > 200) say(); } }))).arrayBuffer();
}
/** One of the page's own files: the kept one, else from the server, checked, then kept. */
async function own(path) {
	const cache = await caches.open(CACHE), key = SCOPE + path, kept = await cache.match(key); if (kept) return kept;
	try { return await fetched(path, key, cache); } finally { over(path); }
}
async function fetched(path, key, cache) {
	let b; for (const how of ["no-cache", "reload"]) { // the second time all of it: the browser's own cache may hold other bytes under the label that the server still gives
		const r = await fetch(key, { cache: how, credentials: "omit" }); if (!r.ok) return new Response(`${path}: the server answered ${r.status}`, { status: 503, headers: { "Content-Type": "text/plain" } });
		b = await read(r, path); if ((await sha256(b)) === FILES[path]) break; b = null; // not `integrity`: with that, the browser hands nothing on before all of it is there
	}
	if (!b) throw new TypeError("it is not the file it should be");
	const made = new Response(b, { headers: headers(path) }); await cache.put(key, made.clone()).catch(() => {}); return made; // no room to keep it: it still works
}
/**
 * The kernel as the browser's own cache still has it from the download, checked like every file: only beside such an answer does Chrome
 * keep the compiled code for the next visit, not beside one made here. It is never asked from the server; not there any more: the kept one.
 */
const kernel = (path) => fetch(SCOPE + path, { cache: "only-if-cached", mode: "same-origin", credentials: "omit", integrity: `sha256-${FILES[path]}` }).then((r) => (r.ok && r.headers.get("content-type") === TYPES.wasm ? (over(path), r) : own(path)), () => own(path));
/**
 * An update is loaded whole before it can take over, while the visitor still uses the version before it: else the next visit would wait for it.
 * A file that the version before kept is taken from there when its bytes still have the right hash; its ETag only says where to look. The kernel is
 * always loaded: Chrome keeps compiled code only beside its own download. If one file is missing or cannot be kept, this throws: the version before
 * goes on, and the next visit tries again with what is there already. The disks are not among these files: see disks().
 */
async function whole() {
	const cache = await caches.open(CACHE), had = new Map();
	for (const k of await caches.keys()) if (k.startsWith("gbos-site-") && k !== CACHE) { const c = await caches.open(k); for (const q of await c.keys()) { const r = await c.match(q); if (r) had.set(r.headers.get("ETag"), r); } }
	const all = await Promise.allSettled(Object.keys(FILES).map(async (path) => { // all of them, also after one has failed: the next visit then loads only that one
		const key = SCOPE + path, right = async (r) => { const b = r && (await r.clone().arrayBuffer()); return b && (await sha256(b)) === FILES[path] ? b : null; }; if (await right(await cache.match(key))) return;
		const b = path.endsWith("/kernel.wasm") ? null : await right(had.get(`"${FILES[path]}"`));
		if (b) await cache.put(key, new Response(b, { headers: headers(path) })); else { await cache.delete(key); await own(path); }
		if (!(await cache.match(key))) throw new Error(`${path}: not there`);
	})), bad = all.find((r) => r.status === "rejected"); if (bad) throw bad.reason;
	if ((await (await caches.open(CACHE)).keys()).length < Object.keys(FILES).length) throw new Error("the browser has thrown files away meanwhile");
}
/**
 * The disks of the new version, piece by piece to where parts.ts looks for them, each checked: else the next visit would wait for them. Nothing of the version before is touched, it may
 * run from its own. Only for who has disks here: a visitor who has just read the start page loads none. The update does not depend on this: whatever does not come within `ms`, or
 * finds no room beside the old desktop, the page loads itself, and it can make room.
 */
async function disks(ms) {
	const end = AbortSignal.timeout(ms), none = (v) => (e) => { if (e?.name === "NotFoundError") return v; throw e; }, d = await (await navigator.storage.getDirectory()).getDirectoryHandle("gbos-parts").catch(none(null)); if (!d) return;
	const { parts } = await (await own(Object.keys(FILES).find((p) => p.endsWith("/config.json")))).json(), size = (name) => d.getFileHandle(name).then((f) => f.getFile()).then((f) => f.size).catch(none(-1));
	for (const p of parts) if ((await size(p.file)) !== p.bytes) for (const x of p.pieces) if ((await size(x.sha256)) !== x.bytes) {
		const r = await fetch(SCOPE + x.url, { cache: "no-store", credentials: "omit", signal: end }), b = await r.arrayBuffer(), is = [...new Uint8Array(await crypto.subtle.digest("SHA-256", b))].map((v) => v.toString(16).padStart(2, "0")).join("");
		if (is !== x.sha256) throw new Error(`${x.url}: the server answered ${r.status}, and it is not the file it should be`); const w = await (await d.getFileHandle(x.sha256, { create: true })).createWritable(); await w.write(b); await w.close();
	}
}
self.addEventListener("install", (e) => {
	const began = Date.now(), update = async () => { await whole(); await disks(240000 - (Date.now() - began)).catch((x) => console.warn(`The disks of the new version ${BUILD} come with the next visit: ${x?.message ?? x}`)); }; // Chrome gives an installation five minutes
	// The first version starts at once. A later one waits until no tab uses the one before, or until the page asks (site.ts), which it does only before a machine runs.
	if (!self.registration.active) self.skipWaiting(); e.waitUntil(self.registration.active ? update().catch((x) => { console.warn(`The new version ${BUILD} of this page waits for the next visit: ${x?.message ?? x}`); throw x; }) : own("index.html"));
});
self.addEventListener("activate", (e) => e.waitUntil((async () => {
	const tabs = await self.clients.matchAll({ type: "window", includeUncontrolled: true }); if (tabs.length < 2) for (const k of await caches.keys()) if (k.startsWith("gbos-site-") && k !== CACHE) await caches.delete(k); // a second tab may still run the old version
	await self.clients.claim();
})()));
self.addEventListener("message", (e) => { if (e.data === "now") self.skipWaiting(); });
self.addEventListener("fetch", (e) => {
	const { method, url } = e.request, u = new URL(url); if (!url.startsWith(SCOPE) || (method !== "GET" && method !== "HEAD")) return;
	const path = decodeURIComponent(u.pathname.slice(new URL(SCOPE).pathname.length)) || "index.html";
	if (!Object.hasOwn(FILES, path)) { if (path.startsWith("v/")) e.respondWith(caches.match(u.origin + u.pathname).then((r) => r ?? fetch(e.request).then((x) => (x.status === 200 ? new Response(x.body, { headers: headers(path) }) : x)))); return; } // the version of an older tab, whose workers need the headers too (a part of the film stays as it comes); anything else is the browser's own business
	e.respondWith((method === "GET" && path.endsWith("/kernel.wasm") ? kernel(path) : own(path)).then((r) => (method === "HEAD" ? new Response(null, { status: r.status, headers: r.headers }) : r), (x) => new Response(`${path}: ${x?.message ?? x}`, { status: 503, headers: { "Content-Type": "text/plain" } })));
});
