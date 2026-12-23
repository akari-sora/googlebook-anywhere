// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// serve.mjs: a dependency-free local server for the page, 127.0.0.1 only.
//   node serve.mjs --sdk UNKERNEL_DIR --kernel FILE --virgl DIR --disks boot.erofs,system.img,... [--port 8498] [--kernels DIR] [--recovery-url URL]
// /sdk/**: unkernel's js/ (TypeScript, types stripped here, so no bundler); /kernel.wasm: the kernel for several processors; /virgl/*; /disk/N with Range.
// The disks are the user's own files on this computer. Nothing is served to any other machine.
// /recovery: the pieces of the recovery file that the page asks for, from the one address --recovery-url names: a page cannot
// read them from Google's server itself. They go to the browser as they come, nothing is kept here, and no other site can start it.
import { createServer } from "node:http";
import { createHash } from "node:crypto";
import { createReadStream, existsSync, readFileSync, readdirSync, statSync } from "node:fs";
import { stripTypeScriptTypes } from "node:module";
import { Readable } from "node:stream";
import { pipeline } from "node:stream/promises";
import path from "node:path";
import { pathToFileURL } from "node:url";
import { AROUND } from "./machine.ts";
const A = new Map(); for (let i = 2; i < process.argv.length; i += 2) A.set(process.argv[i].replace(/^--/, ""), process.argv[i + 1]);
const here = import.meta.dirname, sdk = path.resolve(A.get("sdk")), virgl = path.resolve(A.get("virgl")), disks = A.get("disks").split(","), port = +(A.get("port") ?? 8498);
const HEAD = { "Cross-Origin-Opener-Policy": "same-origin", "Cross-Origin-Embedder-Policy": "require-corp", "Cross-Origin-Resource-Policy": "same-origin", "Cache-Control": "no-store" };
const TYPE = { ".html": "text/html; charset=utf-8", ".mjs": "text/javascript", ".js": "text/javascript", ".ts": "text/javascript", ".wasm": "application/wasm" };
const cache = new Map();
// The code that makes the machine, as one hash: a saved machine belongs to it (machine.ts). (The SDK has links to files of its
// own build, which are not here: they cannot be served either.)
const build = createHash("sha256"); for (const [root, names] of [[here, readdirSync(here).filter((n) => !AROUND.test(n))], [path.join(sdk, "js"), readdirSync(path.join(sdk, "js"), { recursive: true })]]) for (const n of names.filter((n) => /\.(ts|mjs|js|html)$/.test(n) && existsSync(path.join(root, n))).sort()) build.update(n).update("\0").update(readFileSync(path.join(root, n)));
const BUILD = build.digest("hex");
/** A kernel file has the one for several processors as a patch in it. The SDK would make it in the browser on every visit; made here, Chrome can keep its compiled code. */
const kernels = new Map(), kernel = (f, k) => { let c = kernels.get(k); if (!c) kernels.set(k, (c = (async () => { const b = readFileSync(f), { smpKernelFromBundle } = await import(pathToFileURL(path.join(sdk, "js/core/kpatch.ts")).href); return Buffer.from((await smpKernelFromBundle(b)) ?? b); })())); return c; };
function inside(root, rel) { const p = path.resolve(root, "." + path.posix.normalize("/" + rel)); return p.startsWith(root + path.sep) ? p : null; }
async function recovery(q, r, end) {
	if ((q.headers["sec-fetch-site"] ?? "same-origin") !== "same-origin") return end(403);
	if (q.method !== "GET" || !/^bytes=\d+-\d+$/.test(q.headers.range ?? "")) return end(416); const stop = new AbortController(); r.on("close", () => stop.abort());
	try {
		const a = await fetch(A.get("recovery-url"), { headers: { Range: q.headers.range }, redirect: "error", signal: stop.signal }); if (a.status !== 206) { await a.body?.cancel(); return end(a.status === 200 ? 502 : a.status); }
		r.writeHead(206, { ...HEAD, "Content-Type": "application/octet-stream", "Content-Range": a.headers.get("content-range"), "Content-Length": a.headers.get("content-length") }); await pipeline(Readable.fromWeb(a.body), r);
	} catch (e) { if (stop.signal.aborted) return; console.error("recovery:", e?.cause?.message ?? e?.message); if (!r.headersSent) end(502); else r.destroy(); }
}
createServer((q, r) => {
	const u = decodeURIComponent(new URL(q.url, "http://x").pathname);
	const end = (c, h = {}, b) => { r.writeHead(c, { ...HEAD, ...h }); r.end(b); };
	try {
		if (q.headers.host !== `127.0.0.1:${port}`) return end(403);
		let f = null, m, linux = false;
		if (u === "/") f = path.join(here, "index.html");
		else if (u === "/config.json") return end(200, { "Content-Type": "application/json" }, JSON.stringify({ build: BUILD, disks: disks.map((_, i) => `/disk/${i}`), recovery: A.has("recovery-url") ? "/recovery" : undefined }));
		else if (u === "/recovery" && A.has("recovery-url")) return void recovery(q, r, end);
		else if (u === "/kernel.wasm") { f = A.get("kernel"); linux = true; }
		else if (A.has("kernels") && (m = /^\/kernel\/([\w-]+\.wasm)$/.exec(u))) { f = path.join(A.get("kernels"), m[1]); linux = true; } // ?kernel=NAME: another build, to compare
		else if ((m = /^\/disk\/(\d+)$/.exec(u))) f = disks[+m[1]];
		else if (u.startsWith("/virgl/")) f = inside(virgl, u.slice(7));
		else if (u.startsWith("/sdk/js/")) f = inside(path.join(sdk, "js"), u.slice(8));
		else if (/^\/[\w-]+\.ts$/.test(u)) f = path.join(here, u.slice(1));
		if (!f) return end(404);
		const st = statSync(f), type = TYPE[path.extname(f)] ?? "application/octet-stream";
		if (f.endsWith(".ts")) {
			const k = `${f}:${st.mtimeMs}`; let c = cache.get(k); if (!c) cache.set(k, (c = stripTypeScriptTypes(readFileSync(f, "utf8"), { mode: "strip" })));
			return end(200, { "Content-Type": type }, c);
		}
		const etag = `"${st.size}-${Math.floor(st.mtimeMs)}"`, R = /^bytes=(\d+)-(\d*)$/.exec(q.headers.range ?? "");
		const h = { "Content-Type": type, "Accept-Ranges": "bytes", ETag: etag, "Last-Modified": st.mtime.toUTCString() };
		if (type === "application/wasm") { h["Cache-Control"] = "no-cache"; if (q.headers["if-none-match"] === etag) return end(304, h); } // kept, but asked about each time: Chrome keeps compiled code only of what it may keep
		if (linux) { const at = `${f}:${etag}`; return void kernel(f, at).then((b) => end(200, { ...h, "Accept-Ranges": "none", "Content-Length": b.length }, q.method === "HEAD" ? undefined : b), (e) => { console.error(u, e?.message); kernels.delete(at); end(500); }); }
		if (R) {
			const a = +R[1], b = Math.min(R[2] ? +R[2] : st.size - 1, st.size - 1); if (a > b) return end(416, { "Content-Range": `bytes */${st.size}` });
			r.writeHead(206, { ...HEAD, ...h, "Content-Range": `bytes ${a}-${b}/${st.size}`, "Content-Length": b - a + 1 });
			if (q.method === "HEAD") return r.end(); return createReadStream(f, { start: a, end: b }).pipe(r);
		}
		r.writeHead(200, { ...HEAD, ...h, "Content-Length": st.size }); if (q.method === "HEAD") return r.end(); createReadStream(f).pipe(r);
	} catch (e) { console.error(u, e?.message); if (!r.headersSent) end(e?.code === "ENOENT" ? 404 : 500); else r.destroy(); }
}).listen(port, "127.0.0.1", () => console.log(`http://127.0.0.1:${port}`));
