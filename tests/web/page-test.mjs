// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// page-test.mjs: web/page without a browser.
//  1. serve.mjs: only 127.0.0.1 listens, only the page's own address is answered, nothing outside its directories is served.
//  2. import-worker.ts, in Node with an in-memory stand-in for the browser's private storage, on a small made-up disk (GPT,
//     "super" partition, logical-partition metadata), raw and in a zip: the partitions come out byte for byte; a damaged,
//     cut, foreign or malicious file is refused and leaves no image behind.
//  3. first-start.ts and snap.ts: the choice, the line under the picture and its buttons in every language, when no desktop is
//     kept any more, and what a save that fails leaves behind.
//  4. gbos.ts up to the start of the machine, and machine.ts: which changes of the page cost a visitor the saved desktop.
//   node tests/web/page-test.mjs        GBOS_WEB_DIR: another web/ to test (tests/web/mutate.py)
import assert from "node:assert/strict";
import { spawn, spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import { cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import http from "node:http";
import { stripTypeScriptTypes } from "node:module";
import net from "node:net";
import os from "node:os";
import path from "node:path";
import { Worker as Thread } from "node:worker_threads";
import { deflateRawSync } from "node:zlib";
const WEB = process.env.GBOS_WEB_DIR ?? path.join(import.meta.dirname, "../../web"), T = mkdtempSync(path.join(os.tmpdir(), "gbos-page-test-"));
let pass = 0, fail = 0;
async function test(name, f) { try { await f(); pass++; console.log(`PASS ${name}`); } catch (e) { fail++; console.log(`FAIL ${name}: ${String(e?.message ?? e).split("\n").slice(0, 3).join(" ")}`); } }
const sha = (b) => createHash("sha256").update(b).digest();

// --- 1. the server
// none.mjs: the SDK has such links, to files of its own build that are not here.
for (const d of ["sdk/js/core", "virgl"]) mkdirSync(path.join(T, d), { recursive: true });
writeFileSync(path.join(T, "sdk/js/a.ts"), "export const a: number = 1;"); writeFileSync(path.join(T, "sdk/js/core/kpatch.ts"), 'export const smpKernelFromBundle = async (b: Uint8Array) => (b[0] === 33 ? undefined : new TextEncoder().encode(`out of the ${new TextDecoder().decode(b)}`));'); symlinkSync("../vendor/build/none.mjs", path.join(T, "sdk/js/none.mjs")); writeFileSync(path.join(T, "secret.txt"), "SECRET"); writeFileSync(path.join(T, "sdk/secret.txt"), "SECRET");
writeFileSync(path.join(T, "disk"), "0123456789"); writeFileSync(path.join(T, "kernel.wasm"), "kernel"); writeFileSync(path.join(T, "virgl/virgl.mjs"), "gl"); writeFileSync(path.join(T, "virgl/virgl.wasm"), "gl code");
/** The server of the page in `page`, on a free port. Another program may take the port first (mutate.py runs this file four times at once): only the server's own line says that it listens. */
async function serve(page, ...more) {
	for (let left = 5; ; left--) {
		const port = await new Promise((r) => { const s = net.createServer().listen(0, "127.0.0.1", () => { const p = s.address().port; s.close(() => r(p)); }); });
		const server = spawn(process.execPath, [path.join(page, "serve.mjs"), "--port", String(port), "--sdk", path.join(T, "sdk"), "--virgl", path.join(T, "virgl"), "--kernel", path.join(T, "kernel.wasm"), "--disks", path.join(T, "disk"), ...more], { stdio: ["ignore", "pipe", "ignore"] });
		if (await new Promise((r) => { server.stdout.once("data", () => r(true)); server.once("exit", () => r(false)); })) return { port, server }; if (!left) return { port, server };
	}
}
const { port, server } = await serve(path.join(WEB, "page"));
const answers = (host) => new Promise((r) => { const s = net.connect({ port, host }); s.setTimeout(2000); s.on("connect", () => { s.destroy(); r(true); }); for (const e of ["error", "timeout"]) s.on(e, () => { s.destroy(); r(false); }); });
/** A request exactly as written: fetch() would tidy the path. */
const ask = (p, headers = {}) => new Promise((res, rej) => http.request({ host: "127.0.0.1", port, path: p, headers: { host: `127.0.0.1:${port}`, ...headers } }, (r) => { const b = []; r.on("data", (d) => b.push(d)); r.on("end", () => res({ code: r.statusCode, headers: r.headers, text: Buffer.concat(b).toString() })); }).on("error", rej).end());
try {
	await test("the server listens on 127.0.0.1 and on no other address of this computer", async () => {
		assert(await answers("127.0.0.1"));
		const others = Object.values(os.networkInterfaces()).flat().filter((a) => !a.internal && !(a.family === "IPv6" && a.scopeid)).map((a) => a.address);
		for (const a of others) assert.equal(await answers(a), false, `answers on ${a.replace(/[^.:]+/g, "x")}`);
		if (existsSync("/proc/net/tcp")) { // Linux: what the kernel says, also without another address
			const hex = port.toString(16).toUpperCase().padStart(4, "0"), on = ["/proc/net/tcp", "/proc/net/tcp6"].flatMap((f) => (existsSync(f) ? readFileSync(f, "utf8").split("\n") : [])).map((l) => l.trim().split(/\s+/)).filter((c) => c[1]?.endsWith(`:${hex}`) && c[3] === "0A").map((c) => c[1]);
			assert.deepEqual(on, [`0100007F:${hex}`]);
		} else assert(others.length, "no other address to try on this computer");
	});
	await test("another Host header is refused (a foreign page that resolves its name to 127.0.0.1)", async () => {
		for (const host of ["evil.example", `evil.example:${port}`, `localhost:${port}`, "127.0.0.1"]) assert.equal((await ask("/disk/0", { host })).code, 403, host);
	});
	await test("the kernel is served as the one for several processors; both programs may be kept, and are asked about each time", async () => {
		for (const [p, text] of [["/kernel.wasm", "out of the kernel"], ["/virgl/virgl.wasm", "gl code"]]) {
			const r = await ask(p); assert.deepEqual([r.code, r.text, r.headers["cache-control"], r.headers["content-type"], +r.headers["content-length"]], [200, text, "no-cache", "application/wasm", text.length], p);
			assert.deepEqual(await ask(p, { "if-none-match": r.headers.etag }).then((x) => [x.code, x.text]), [304, ""], p); assert.equal((await ask(p, { "if-none-match": '"another"' })).code, 200, p);
		}
		assert.equal((await ask("/virgl/virgl.mjs")).headers["cache-control"], "no-store"); const was = readFileSync(path.join(T, "kernel.wasm")); try { writeFileSync(path.join(T, "kernel.wasm"), "!has no patch"); assert.equal((await ask("/kernel.wasm")).text, "!has no patch", "another file, and one without a patch"); } finally { writeFileSync(path.join(T, "kernel.wasm"), was); }
	});
	await test("nothing outside the served directories", async () => {
		for (const p of ["/sdk/js/../secret.txt", "/sdk/js/..%2fsecret.txt", "/sdk/js/..%2f..%2fsecret.txt", "/sdk/js/%2e%2e%2fsecret.txt", "/virgl/..%2fsecret.txt", "/../secret.txt", "/..%2fsecret.txt", "/disk/1", "/disk/-1", "/serve.mjs", "/kernel/x.wasm"]) {
			const r = await ask(p); assert(!r.text.includes("SECRET"), p); assert.equal(r.code, 404, p);
		}
	});
	await test("the page is isolated, and disks answer ranges", async () => {
		const r = await ask("/"); assert.equal(r.code, 200); assert.equal(r.headers["cross-origin-opener-policy"], "same-origin"); assert.equal(r.headers["cross-origin-embedder-policy"], "require-corp"); assert.equal(r.headers["access-control-allow-origin"], undefined);
		const d = await ask("/disk/0", { range: "bytes=2-4" }); assert.equal(d.code, 206); assert.equal(d.text, "234"); assert.equal((await ask("/sdk/js/a.ts")).text, "export const a         = 1;");
	});
	await test("the recovery file's pieces come from the one address the server was given, and only pieces", async () => {
		assert.equal((await ask("/recovery", { range: "bytes=0-1" })).code, 404); assert.equal(JSON.parse((await ask("/config.json")).text).recovery, undefined);
		const seen = []; let how = 206; const there = http.createServer((q, r) => { seen.push([q.method, q.url, q.headers.range]); if (how === 302) return r.writeHead(302, { Location: `http://127.0.0.1:${port}/disk/0` }).end(); r.writeHead(how, how === 206 ? { "Content-Range": "bytes 2-4/10", "Content-Length": 3, "Access-Control-Allow-Origin": "*" } : {}); r.end("234"); }); await new Promise((r) => there.listen(0, "127.0.0.1", r));
		const s = await serve(path.join(WEB, "page"), "--recovery-url", `http://127.0.0.1:${there.address().port}/file.zip`), get = (o, p = "/recovery") => fetch(`http://127.0.0.1:${s.port}${p}`, o);
		try {
			assert.equal((await (await get({}, "/config.json")).json()).recovery, "/recovery"); const r = await get({ headers: { Range: "bytes=2-4" } }); assert.equal(r.status, 206); assert.equal(await r.text(), "234"); assert.equal(r.headers.get("content-range"), "bytes 2-4/10"); assert.equal(r.headers.get("access-control-allow-origin"), null); assert.deepEqual(seen, [["GET", "/file.zip", "bytes=2-4"]]);
			for (const o of [{}, { headers: { Range: "bytes=0-" } }, { headers: { Range: "bytes=0-1,3-4" } }, { method: "POST", headers: { Range: "bytes=2-4" } }]) assert.equal((await get(o)).status, 416, JSON.stringify(o)); assert.equal((await get({ headers: { Range: "bytes=2-4", "Sec-Fetch-Site": "cross-site" } })).status, 403, "another site"); assert.equal(seen.length, 1, "it was asked for more than the piece");
			for (const [status, says] of [[200, 502], [404, 404], [302, 502]]) { how = status; assert.equal((await get({ headers: { Range: "bytes=2-4" } })).status, says, `it answers ${status}`); }
			there.close(); there.closeAllConnections(); assert.equal((await get({ headers: { Range: "bytes=2-4" } })).status, 502, "it is gone");
		} finally { s.server.kill(); there.close(); there.closeAllConnections(); }
	});
	await test("the hash of the machine's code changes with the SDK, the code of the save and any file nobody thought of, not with the page around the machine", async () => {
		const page = path.join(T, "page"), js = path.join(T, "sdk/js/a.ts"), was = readFileSync(js); cpSync(path.join(WEB, "page"), page, { recursive: true });
		const changed = async (f, edit) => { const p = path.join(page, f), old = readFileSync(p, "utf8"); writeFileSync(p, edit?.(old) ?? `${old}\n`); try { return await build(); } finally { writeFileSync(p, old); } };
		const build = async () => { const { port, server } = await serve(page); try { return (await (await fetch(`http://127.0.0.1:${port}/config.json`)).json()).build; } finally { server.kill(); } }; // a new server each time: it reads its code once
		const first = await build(); assert.match(first, /^[0-9a-f]{64}$/); assert.equal(await build(), first); writeFileSync(path.join(page, "a.txt"), "x"); assert.equal(await build(), first);
		writeFileSync(js, "export const a: number = 2;"); assert.notEqual(await build(), first, "another SDK"); writeFileSync(js, was); assert.equal(await build(), first);
		for (const f of ["gbos.ts", "keyboard.ts", "first-start.ts", "image.ts", "import-worker.ts", "recovery-plan.ts", "prepare.ts", "parts.ts", "machine.ts", "serve.mjs", "index.html"]) assert.equal(await changed(f), first, f);
		for (const f of ["snap.ts", "snap-worker.ts", "kernel-worker.ts"]) assert.notEqual(await changed(f), first, f);
		const later = path.join(page, "later.ts"); writeFileSync(later, "export {};"); assert.notEqual(await build(), first, "a new file"); assert.equal(await changed("machine.ts", (s) => s.replace("^(gbos|", "^(gbos|later|")), first, "a new file that the list names");
	});
} finally { server.kill(); }

// --- 2. the import. The storage: directories and files in memory, with the calls the worker uses.
const notFound = () => Object.assign(new Error("not found"), { name: "NotFoundError" });
class Dir {
	kids = new Map();
	async getDirectoryHandle(n, { create } = {}) { if (!this.kids.has(n)) { if (!create) throw notFound(); this.kids.set(n, new Dir()); } return this.kids.get(n); }
	async getFileHandle(n, { create } = {}) { if (!this.kids.has(n)) { if (!create) throw notFound(); this.kids.set(n, { data: Buffer.alloc(0) }); } const f = this.kids.get(n); return { createSyncAccessHandle: async () => ({ truncate(k) { const b = Buffer.alloc(k); f.data.copy(b); f.data = b; }, write(b, { at = 0 } = {}) { if (at + b.length > f.data.length) this.truncate(at + b.length); Buffer.from(b.buffer, b.byteOffset, b.length).copy(f.data, at); return b.length; }, read(b, { at = 0 } = {}) { return f.data.copy(b, 0, at); }, getSize: () => f.data.length, flush() {}, close() {} }), createWritable: async () => { const all = []; return { write: async (x) => void all.push(Buffer.from(x)), close: async () => { f.data = Buffer.concat(all); } }; }, getFile: async () => ({ text: async () => f.data.toString() }) }; }
	async removeEntry(n) { if (!this.kids.delete(n)) throw notFound(); }
	async *keys() { yield* [...this.kids.keys()]; }
}
let root = new Dir(), told; Object.defineProperty(globalThis, "navigator", { value: { storage: { getDirectory: async () => root }, locks: { request: (_n, _o, f) => f() }, languages: ["en"] }, configurable: true });
globalThis.self = { postMessage: (m) => { if (m.progress === undefined) told(m); } };
const mod = path.join(T, "import-worker.mjs"); writeFileSync(mod, stripTypeScriptTypes(readFileSync(path.join(WEB, "page/import-worker.ts"), "utf8"))); const importer = await import(mod);
const bring = (bytes, want = ["system_a", "product_a"], also) => new Promise((r) => { told = r; self.onmessage({ data: { file: new File([bytes], "recovery"), want, also } }); });

/** A disk: GPT with "other" and "super"; in super system_a in two pieces with a hole, longer than a chunk, product_a, and system_b. */
const SECTOR = 512, MiB = 1 << 20, noise = (n, seed) => { const b = Buffer.alloc(n); let x = seed; for (let i = 0; i < n; i += 4) { x = (Math.imul(x, 1664525) + 1013904223) >>> 0; b.writeUInt32LE(x, i); } return b; };
const sys = Buffer.concat([noise(5 * MiB, 1), Buffer.alloc(MiB), noise(64 * 1024, 2)]), prod = noise(300 * 1024, 3), SUPER = MiB, END = 16 * MiB, SUPER_SIZE = END - SUPER;
/** Noise in which the second half of every 4 KiB repeats the first half of the 4 KiB before: a decoder that starts in it misses what came before. */
const woven = (n, seed) => { const b = noise(n, seed); for (let i = 4096; i + 4096 <= n; i += 4096) b.copy(b, i + 2048, i - 4096, i - 2048); return b; };
/** system_b, a tiny erofs: /preloads/model and /oat, both of 1 MiB and 100 bytes, stored plainly. */
const MODEL = 4 * 4096, codeB = (() => {
	const b = Buffer.alloc(600 * 4096), inode = (nid, layout, mode, size, block) => { const o = 4096 + nid * 32; b.writeUInt16LE(layout << 1, o); b.writeUInt16LE(mode, o + 4); b.writeUInt32LE(size, o + 8); b.writeUInt32LE(block, o + 16); return o + 32; };
	const names = (at, list) => { let n = list.length * 12; list.forEach(([nid, name], i) => { b.writeBigUInt64LE(BigInt(nid), at + i * 12); b.writeUInt16LE(n, at + i * 12 + 8); b.write(name, at + n); n += name.length; }); return n; };
	b.writeUInt32LE(0xe0f5e1e2, 1024); b[1024 + 12] = 12; b.writeUInt16LE(1, 1024 + 14); b.writeUInt32LE(1, 1024 + 40);
	inode(1, 0, 0x41ed, names(2 * 4096, [[1, "."], [1, ".."], [11, "oat"], [2, "preloads"]]), 2);
	const tail = inode(2, 2, 0x41ed, 0, 0); inode(2, 2, 0x41ed, names(tail, [[2, "."], [1, ".."], [10, "model"]]), 0); // its names lie behind the inode
	for (const [nid, block, seed] of [[10, 4, 4], [11, 300, 5]]) { inode(nid, 0, 0x81a4, MiB + 100, block); noise(MiB + 100, seed).copy(b, block * 4096); }
	return b;
})();
function disk({ damage = () => {}, extent = {}, label = "super", other = codeB, official = null } = {}) {
	const d = Buffer.alloc(20 * MiB), s = d.subarray(SUPER, END);
	const gpt = d.subarray(SECTOR); gpt.write("EFI PART"); gpt.writeBigUInt64LE(2n, 72); gpt.writeUInt32LE(8, 80); gpt.writeUInt32LE(128, 84);
	for (const [i, n, a, b] of [[0, "other", 100, 200], [1, label, SUPER / SECTOR, END / SECTOR - 1]]) { const e = d.subarray(2 * SECTOR + i * 128); e.fill(1, 0, 16); e.writeBigUInt64LE(BigInt(a), 32); e.writeBigUInt64LE(BigInt(b), 40); e.write(n, 56, "utf16le"); }
	// pieces: [sectors, type (0 data, 1 zeros), first sector in super]; product lies before system on the disk
	const A = 2 * MiB / SECTOR, B = 3 * MiB / SECTOR, C = 9 * MiB / SECTOR, D = 10 * MiB / SECTOR; other.copy(s, D * SECTOR); prod.copy(s, A * SECTOR); sys.copy(s, B * SECTOR, 0, 5 * MiB); sys.copy(s, C * SECTOR, 6 * MiB);
	let pieces = [[5 * MiB / SECTOR, 0, B], [MiB / SECTOR, 1, 0], [128, 0, C], [prod.length / SECTOR, 0, A], [other.length / SECTOR, 0, D]], names = [["system_a", 0, 3], ["product_a", 3, 1], ["vendor_a", 0, 0], ["system_b", 4, 1]];
	if (official) { names = Object.keys(official).map((n, i) => [n, i, 1]); let at = MiB; woven(SUPER_SIZE - MiB, 7).copy(s, MiB); pieces = Object.values(official).map((b) => { const q = [b.length / SECTOR, 0, at / SECTOR]; b.copy(s, at); at += b.length + 300 * 1024; return q; }); }
	const t = Buffer.alloc(4 * 52 + pieces.length * 24);
	if (extent.sectors) pieces[3][0] = extent.sectors; if (extent.first) pieces[3][2] = extent.first;
	for (const [i, [n, first, count]] of names.entries()) { t.write(n, i * 52); t.writeUInt32LE(first, i * 52 + 40); t.writeUInt32LE(count, i * 52 + 44); }
	pieces.forEach(([n, type, at], i) => { const o = 4 * 52 + i * 24; t.writeBigUInt64LE(BigInt(n), o); t.writeUInt32LE(type, o + 8); t.writeBigUInt64LE(BigInt(at), o + 12); t.writeUInt32LE(extent.source ?? 0, o + 20); });
	const h = Buffer.alloc(256); h.writeUInt32LE(0x414c5030, 0); h.writeUInt16LE(10, 4); h.writeUInt32LE(256, 8); h.writeUInt32LE(t.length, 44); sha(t).copy(h, 48);
	[[0, 4, 52], [208, pieces.length, 24]].forEach((q, i) => q.forEach((v, k) => h.writeUInt32LE(v, 80 + i * 12 + k * 4))); sha(h).copy(h, 12);
	const g = s.subarray(4096); g.writeUInt32LE(0x616c4467, 0); g.writeUInt32LE(65536, 40); h.copy(s, 12288); t.copy(s, 12288 + 256); damage(d, s); return d;
}
function zip(files, method = 8) {
	const out = [], dir = []; let at = 0;
	for (const [name, data] of files) {
		const n = Buffer.from(name), body = method === 8 ? deflateRawSync(data, { level: 1 }) : data, l = Buffer.alloc(30), c = Buffer.alloc(46);
		l.writeUInt32LE(0x04034b50, 0); l.writeUInt16LE(method, 8); l.writeUInt16LE(n.length, 26);
		c.writeUInt32LE(0x02014b50, 0); c.writeUInt16LE(method, 10); c.writeUInt32LE(body.length, 20); c.writeUInt32LE(data.length, 24); c.writeUInt16LE(n.length, 28); c.writeUInt32LE(at, 42);
		out.push(l, n, body); dir.push(c, n); at += 30 + n.length + body.length;
	}
	const cd = Buffer.concat(dir), e = Buffer.alloc(22); e.writeUInt32LE(0x06054b50, 0); e.writeUInt16LE(files.length, 10); e.writeUInt32LE(cd.length, 12); e.writeUInt32LE(at, 16); return Buffer.concat([...out, cd, e]);
}
const stamp = (b) => { const l = []; for (let i = 0; i < b.length; i += 4 * MiB) l.push(sha(b.subarray(i, i + 4 * MiB))); return sha(Buffer.concat(l)).toString("hex"); };
const kept = () => root.kids.get("gbos-img")?.kids;
/** The partition as the machine sees it: its file, or what a packed file has of it, between zeros. The file has not one byte more. */
function seen(r, name) {
	const p = r.done.parts.find((x) => x.name === name), f = kept().get(p.file ?? `${name}.img`).data; if (!p.map) return f; let end = 0; const out = Buffer.alloc(p.size);
	for (const [at, n, from] of p.map) { assert.equal(from, end, "a hole in the file"); assert(at + n <= p.size); f.copy(out, at, from, end += n); } assert.equal(f.length, end); assert.equal(p.kept, end); return out;
}
async function whole(bytes, from) {
	root = new Dir(); const r = await bring(bytes); assert(r.done, r.error); assert.equal(r.done.source.from, from);
	assert(kept().get("system_a.img").data.equals(sys), "system_a differs"); assert(kept().get("product_a.img").data.equals(prod), "product_a differs");
	assert.deepEqual(new Map(r.done.parts.map((p) => [p.name, p.stamp])), new Map([["product_a", stamp(prod)], ["system_a", stamp(sys)]])); assert(kept().has("image.json"));
}
/** Every refusal starts with an earlier image in place: afterwards it is whole (nothing of the file could be read) or gone, never half replaced. */
const refused = (name, bytes, why, want, stays = false) => test(`refused: ${name}`, async () => {
	await whole(good, "disk"); const r = await bring(bytes, want); assert(r.error, "it was accepted"); assert.match(r.error, why);
	if (stays) assert(kept().has("image.json") && kept().get("system_a.img").data.equals(sys)); else assert(!kept()?.has("image.json"), "an image was left behind");
});
const good = disk();
await test("a raw disk image: both partitions, byte for byte, the hole as zeros, with their stamps", () => whole(good, "disk"));
await test("the same in a zip, beside a smaller file", () => whole(zip([["readme.txt", Buffer.from("hello")], ["image.bin", good]]), "zip"));
await test("and stored in a zip without compression", () => whole(zip([["image.bin", good]], 0), "zip"));
const besides = (name, image, want) => test(name, async () => {
	root = new Dir(); const r = await bring(disk({ other: image }), undefined, ["system_b", "system_c"]); assert(r.done, r.error); const b = r.done.parts.find((p) => p.name === "system_b");
	assert(seen(r, "system_b").equals(want), "system_b differs"); assert.equal(b.stamp, stamp(image)); assert.deepEqual([...kept().keys()].sort(), ["image.json", "product_a.img", "system_a.img", b.file]); assert.equal(r.done.v, 2);
});
const slim = Buffer.from(codeB); slim.fill(0, MODEL, MODEL + MiB); const strange = Buffer.from(codeB); strange[1024 + 80] = 4;
await besides("the apps' code comes along without the models beside it", codeB, slim);
await besides("all of it is kept when its file system has a feature the page does not know", strange, strange);
await test("an image the page knows never has the models on the disk; a list that is wrong for it is noticed, and not used", async () => {
	const { KNOWN } = importer, id = sha(codeB.subarray(0, 4096)).toString("hex"), was = { ...KNOWN }, from = disk(), write = Dir.prototype.getFileHandle; let most = 0, again = 0;
	Dir.prototype.getFileHandle = async function (n, o) { const f = await write.call(this, n, o), g = this.kids.get(n); return { ...f, createSyncAccessHandle: async () => { const h = await f.createSyncAccessHandle(); if (n === "system_b.pack" && !g.data.length) again++; return { ...h, write(b, a) { const k = h.write(b, a); if (n.startsWith("system_b")) most = Math.max(most, g.data.length); return k; } }; } }; };
	try { for (const [what, list, times] of [["none", undefined, 1], ["right", [[MODEL, MODEL + MiB]], 1], ["over the inodes", [[4096, 8192], [MODEL, MODEL + MiB]], 2], ["over a file that is needed", [[MODEL, MODEL + MiB], [300 * 4096, 301 * 4096]], 2]]) {
		if (list) KNOWN[id] = list; else delete KNOWN[id]; root = new Dir(); most = again = 0; const r = await bring(from, undefined, ["system_b"]); assert(r.done, r.error); assert(seen(r, "system_b").equals(slim), what); assert.equal(again, times, `${what}: ${again} times`); assert.equal(most > codeB.length - MiB, what !== "right", `${what}: ${most} bytes at most`); // the models are there for a while, or never
	} } finally { Dir.prototype.getFileHandle = write; delete KNOWN[id]; Object.assign(KNOWN, was); }
	const { PLAN } = await import(path.join(WEB, "page/recovery-plan.ts")); assert.deepEqual(Object.values(was), [PLAN.parts.find((p) => p.name === "system_b").unused], "not the plan's list");
});
await refused("neither a zip file nor a disk", noise(4096, 9), /neither a zip file nor a disk image/, undefined, true);
await refused("a zip method the browser cannot read", zip([["image.bin", good]], 9), /zip method 9/, undefined, true);
await refused("a disk without \"super\"", disk({ label: "userdata" }), /no "super" partition/);
await refused("a partition the image does not have", good, /this image has no odm_a \(it has system_a, product_a, vendor_a, system_b\)/, ["odm_a"]);
await refused("a damaged metadata header", disk({ damage: (d, s) => { s[12288 + 90] ^= 1; } }), /header is damaged/);
await refused("damaged metadata tables", disk({ damage: (d, s) => { s[12288 + 256 + 3] ^= 1; } }), /tables are damaged/);
await refused("no metadata at all", disk({ damage: (d, s) => s.fill(0, 4096, 16384) }), /no logical partitions/);
await refused("a piece that reaches past \"super\"", disk({ extent: { first: (END - SUPER) / SECTOR - 8 } }), /product_a: a range the page cannot read/);
await refused("a piece on another device", disk({ extent: { source: 1 } }), /a range the page cannot read/);
await refused("a cut disk image", good.subarray(0, 8 * MiB), /ends early/);
await refused("a cut disk image in a zip", zip([["image.bin", good.subarray(0, 8 * MiB)]]), /ends early/);

// --- 2b. the same out of pieces: the plan's maker and the import, both with chunks of 64 KiB instead of 4 MiB, and short waits
const small = path.join(T, "small"), swap = (f, ...edits) => { let s = readFileSync(path.join(WEB, f), "utf8"); for (const [a, b] of edits) { assert.equal(s.split(a).length, 2, `${f}: ${a}`); s = s.replace(a, b); } writeFileSync(path.join(small, f), s); };
for (const d of ["page", "tools"]) mkdirSync(path.join(small, d), { recursive: true });
swap("page/import-worker.ts", ["CHUNK = 4 << 20", "CHUNK = 64 << 10"], ["WAIT = 500", "WAIT = 1"], ["QUIET = 30_000", "QUIET = 300"], ["LOOK = 1000", "LOOK = 5"], ["at + (1 << 20)", "at + (16 << 10)"], ["SETTLED = 10_000", "SETTLED = 100"]); swap("tools/recovery-plan.mjs", ["CHUNK = 4 << 20", "CHUNK = 64 << 10"]);
const A = woven(1300 * 1024, 11), P = woven(1500 * 1024, 12), E = woven(200 * 1024, 13); A.fill(0, 600 * 1024, 800 * 1024);
const official = { system_a: A, system_b: codeB, product_a: P, system_ext_a: E }, real = zip([["readme.txt", Buffer.from("hello")], ["image.bin", disk({ official })]]), zipFile = path.join(T, "official.zip"); writeFileSync(zipFile, real);
const made = spawnSync(process.execPath, [path.join(small, "tools/recovery-plan.mjs"), zipFile, "http://example.invalid/recovery.zip"], { encoding: "utf8", maxBuffer: 1 << 26 }); if (made.status) console.log(made.stderr);
const PLAN = made.status ? { parts: [], pieces: [], size: 0 } : (await import(`data:text/javascript,${encodeURIComponent(made.stdout)}`)).PLAN;
const smallWorker = await import(`data:text/javascript,${encodeURIComponent(stripTypeScriptTypes(readFileSync(path.join(small, "page/import-worker.ts"), "utf8")))}`), byPieces = self.onmessage;
/** A browser's Worker, as a thread of Node. */
globalThis.Worker = class {
	constructor(url) { this.t = new Thread('const { parentPort: p, workerData } = require("node:worker_threads"); Object.defineProperty(globalThis, "self", { value: { postMessage: (m, t) => p.postMessage(m, t) } }); import(workerData).then(() => p.on("message", (data) => self.onmessage({ data })));', { eval: true, workerData: url }); this.t.on("message", (data) => this.onmessage({ data })); this.t.on("error", (e) => this.onerror(e)); }
	postMessage(m, t) { this.t.postMessage(m, t); } terminate() { void this.t.terminate(); }
};
const soon = (p, ms = 20000) => { let t; return Promise.race([p, new Promise((_, no) => { t = setTimeout(() => no(new Error("it hangs")), ms); })]).finally(() => clearTimeout(t)); };
const fetchBy = (job) => soon(new Promise((r) => { told = r; byPieces({ data: { plan: PLAN, ...job } }); }));
const slimB = Buffer.from(codeB); slimB.fill(0, MODEL, MODEL + MiB); const stamp64 = (b) => { const l = []; for (let i = 0; i < b.length; i += 65536) l.push(sha(b.subarray(i, i + 65536))); return sha(Buffer.concat(l)).toString("hex"); };
function arrived(r, kind) {
	assert(r.done, r.error); assert.equal(r.done.source.from, kind); for (const [n, b] of Object.entries({ ...official, system_b: slimB })) assert(seen(r, n).equals(b), `${n} differs`);
	assert.deepEqual(new Map(r.done.parts.map((p) => [p.name, p.stamp])), new Map(Object.entries(official).map(([n, b]) => [n, stamp64(b)]))); assert.deepEqual([...kept().keys()].sort(), ["image.json", "product_a.img", "system_a.img", "system_b.pack", "system_ext_a.img"]);
}
/** A server of `real` that answers ranges, and does to them what `act(number, from)` says. */
let act = () => null, asked = []; const ranges = http.createServer(async (q, r) => {
	const [, a, b] = /^bytes=(\d+)-(\d+)$/.exec(q.headers.range), body = Buffer.from(real.subarray(+a, +b + 1)), w = act(asked.length, +a) ?? {}; asked.push([+a, +b + 1]);
	for (let i = 0; w.after && i < 400 && !w.after(); i++) await new Promise((k) => setTimeout(k, 5));
	if (w.flip) body[body.length >> 1] ^= 0x10; if (w.cut === "half") w.cut = body.length >> 1; const status = w.status ?? 206; r.on("error", () => {}); r.writeHead(status, { "Content-Length": status === 200 ? real.length : body.length, ...(status === 206 ? { "Content-Range": `bytes ${a}-${b}/${w.size ?? real.length}` } : {}) });
	if (status === 200) return r.end(real); if (w.cut) { r.write(body.subarray(0, w.cut)); return setTimeout(() => r.destroy(), 20); } if (w.hang) return void r.write(body.subarray(0, w.hang)); r.end(body);
}); await new Promise((r) => ranges.listen(0, "127.0.0.1", r)); const url = `http://127.0.0.1:${ranges.address().port}/`;
const served = (name, f) => test(name, async () => { await new Promise((r) => setTimeout(r, 50)); /* a question of the test before may still be under way */ root = new Dir(); act = () => null; asked = []; await f(); }), amount = () => asked.reduce((n, [a, b]) => n + b - a, 0);
await test("the plan's maker finds pieces that start in the middle of a byte, and asks for no more than they need", () => {
	assert.equal(made.status, 0, made.stderr); assert(new Set(PLAN.pieces.map((w) => w.bit)).size > 1, "every piece starts at the same bit"); assert(PLAN.pieces.some((w) => w.drop)); const sum = PLAN.pieces.reduce((n, w) => n + w.n, 0); assert(sum < real.length / 2, `${sum} of ${real.length} bytes`);
	assert.equal(PLAN.size, real.length); assert.deepEqual(PLAN.pieces.map((w) => w.at), PLAN.pieces.map((w) => w.at).sort((a, b) => a - b));
});
await test("a piece is whole however slowly it is read, wherever in a byte it ends", async () => {
	for (let end = 0; end < 8; end++) { const l = smallWorker.lead(end), bytes = end ? Buffer.concat([l.out, Buffer.of(l.end | (0xff << end))]) : Buffer.from(l.out); let n = 0; for await (const b of smallWorker.inflated(new Blob([bytes]).stream(), { n: bytes.length, bit: 0, end })) n += b.length; assert.equal(n, 32768 + l.raw, `it ends at bit ${end}`); }
	for (const w of PLAN.pieces) { // all that a slow reader gets is what a fast one gets, and the stream ends without an error
		const bytes = Buffer.from(real.subarray(w.at, w.at + w.n)), all = async (ms) => { const r = smallWorker.inflated(new Blob([bytes]).stream(), w).getReader(), out = []; for (;;) { if (ms) await new Promise((k) => setTimeout(k, ms)); const { done, value } = await r.read(); if (done) return Buffer.concat(out); out.push(Buffer.from(value)); } }, fast = await all(0), slow = await all(3);
		assert(slow.equals(fast)); const k = Buffer.from(w.sums, "base64").length / 32, p = Object.values({ system_a: A, system_ext_a: E, product_a: P, system_b: codeB })[w.part], want = p.subarray(w.first * 65536, (w.first + k) * 65536), l = smallWorker.lead(w.bit), from = l.raw + w.drop; assert(slow.length >= from + want.length && slow.subarray(from, from + want.length).equals(want), `piece ${w.part} ${w.first}`);
		bytes[0] ^= (bytes[0] ^ ~l.end) & ((1 << w.bit) - 1); assert((await all(0)).equals(fast), "what the block before left in the first byte is read"); // by chance it is often what lead() puts there
	}
});
await served("pieces from the finished file give what the whole import gives", async () => arrived(await fetchBy({ file: new File([real], "recovery.zip") }), "file"));
await served("and from a server, which is asked for the pieces only", async () => { arrived(await fetchBy({ url }), "url"); assert.equal(asked.length, PLAN.pieces.length); assert.equal(amount(), PLAN.pieces.reduce((n, w) => n + w.n, 0)); });
await served("a damaged answer, a broken connection, a busy server and one that falls silent are asked again", async () => {
	act = (n) => [{ flip: true }, { cut: "half" }, { status: 503 }, { hang: 1000 }, { status: 429 }][n]; arrived(await fetchBy({ url }), "url"); assert.equal(asked.length, PLAN.pieces.length + 5); const starts = PLAN.pieces.map((w) => w.at); /* a set: a question for the rest may meet the next fault, and is put again */ assert.equal(new Set(asked.map(([a]) => a).filter((a) => !starts.includes(a))).size, 2, "what a broken connection had brought was fetched again");
});
await served("a server that keeps failing is not asked for ever, and no image is left behind that looks whole", async () => { await fetchBy({ url }); act = () => ({ cut: 10 }); kept().delete("product_a.img"); const r = await fetchBy({ url }); assert.match(r.error, /connection to the server failed/); assert(!kept().has("image.json")); });
for (const [what, w, why] of [["does not know ranges", { status: 200 }, /not the one this page knows/], ["has another file", { size: 5 }, /not the one this page knows/], ["does not have the file", { status: 404 }, /answered 404/]]) await served(`refused at once: a server that ${what}`, async () => { act = () => w; const r = await fetchBy({ url }); assert.match(r.error, why); assert(asked.length <= 4, `${asked.length} questions`); });
await served("what an interrupted import left is kept, what is wrong in it is not", async () => {
	// Up to six questions are under way at once, so the refusal waits for the first piece: a busy computer sent it before that was written.
	const first = () => kept()?.get("system_a.img")?.data.subarray(0, 65536).equals(A.subarray(0, 65536));
	act = (n) => (n < 5 ? null : { status: 404, after: first }); assert((await fetchBy({ url })).error); assert(!kept().has("image.json")); const before = kept().get("system_a.img").data; assert(before.subarray(0, 65536).equals(A.subarray(0, 65536)), "nothing is there after five pieces");
	before[70000] ^= 1; before[700 * 1024] = 1; kept().set("system_b.img", { data: Buffer.alloc(9) }); /* the name it had on an earlier page */ act = () => null; asked = []; arrived(await fetchBy({ url }), "url"); assert(asked.some(([a]) => a === PLAN.pieces[0].at), "the damaged piece was not fetched again"); assert(asked.length < PLAN.pieces.length, "everything was fetched again");
	asked = []; arrived(await fetchBy({ url }), "url"); assert.equal(asked.length, 0); const b = kept().get("system_b.pack").data; b[b.length - 5] ^= 1; arrived(await fetchBy({ url }), "url"); assert.equal(asked.length, 1, "a damaged chunk of the packed file was not fetched again");
});
await served("a disk without room says so, and is not tried again, however the browser puts it: a short write, or an error", async () => {
	const real = Dir.prototype.getFileHandle, no = () => { throw Object.assign(new Error("Failed to execute 'write'"), { name: "QuotaExceededError" }); };
	try { for (const full of [{ write: (b, { at }) => (at ? 0 : b.length) }, { write: no }, { truncate: (n) => { if (n) no(); } }]) for (const job of [{ url }, { plan: undefined, file: new File([disk({ official })], "x.bin"), want: ["system_a"], also: ["system_b"] }]) {
		root = new Dir(); asked = []; Dir.prototype.getFileHandle = async function (n, o) { const f = await real.call(this, n, o); return { createSyncAccessHandle: async () => ({ ...(await f.createSyncAccessHandle()), ...full }) }; }; assert.match((await fetchBy(job)).error, /no more room/); assert(asked.length <= 5);
	} } finally { Dir.prototype.getFileHandle = real; }
});
await served("a browser that starts no thread says so", async () => {
	const real = globalThis.Worker, no = (w) => w.onerror({ message: "blocked" }); // before it has work, and when it has
	try { for (const W of [class { constructor() { queueMicrotask(() => no(this)); } postMessage() {} terminate() {} }, class { postMessage() { no(this); } terminate() {} }]) { globalThis.Worker = W; assert.match((await fetchBy({ url })).error, /did not start a thread: blocked/); } } finally { globalThis.Worker = real; }
});
/** A file that is being downloaded: `size` bytes are there (`step` more at every look), but none of the holes; reading may fail because it grew. */
const growing = (state) => ({ growing: { getFile: async () => {
	if (state.gone) throw notFound(); const size = state.size = Math.min(real.length, state.size + (state.step ?? 0)), torn = state.torn-- > 0, holes = [...(state.holes ?? [])];
	return { size, lastModified: state.time ?? Date.now(), slice: (a, z) => ({ arrayBuffer: async () => { if (torn) throw new Error("it changed"); const b = Uint8Array.from(real.subarray(a, Math.min(z, size))); for (const [x, y] of holes) if (y > a) b.fill(0, Math.max(0, x - a), y - a); return b.buffer; } }) };
} } });
await served("a file that is still being downloaded is read as it grows, holes and all", async () => {
	const state = { size: 1000, torn: 9, holes: [[real.length >> 2, real.length >> 1]] }, t = setInterval(() => { state.size = Math.min(real.length, state.size + 400000); if (state.size === real.length) state.holes = []; }, 5); try { arrived(await fetchBy(growing(state)), "growing"); } finally { clearInterval(t); }
});
await served("what is not there yet is waited for, and nothing is read twice", async () => { const r = await fetchBy(growing({ size: 1000, step: 10007 })); arrived(r, "growing"); assert.equal(r.done.read, PLAN.pieces.reduce((n, w) => n + w.n, 0)); });
await served("when the download gets its final name, the finished file goes on from there", async () => {
	const state = { size: PLAN.pieces[2].at }; setTimeout(() => { state.gone = true; }, 300); assert.match((await fetchBy(growing(state))).error, /choose the finished file/); assert(!kept().has("image.json")); assert(kept().get("system_a.img").data.subarray(0, 65536).equals(A.subarray(0, 65536)));
	let parts = 0; const f = new File([real], "recovery.zip"), slice = f.slice.bind(f); f.slice = (...a) => { parts++; return slice(...a); }; arrived(await fetchBy({ file: f }), "file"); assert(parts < PLAN.pieces.length);
});
await served("a finished download that is damaged is not waited for", async () => { const b = PLAN.pieces[0].at; assert.match((await fetchBy(growing({ size: real.length, holes: [[b, b + 3000]], time: Date.now() - 1000 }))).error, /damaged/); });
await served("a larger file is another file", async () => { const s = growing({ size: real.length }), g = s.growing.getFile; s.growing.getFile = async () => { const f = await g(); return new Proxy(f, { get: (o, k) => (k === "size" ? o.size + 1 : Reflect.get(o, k)) }); }; assert.match((await fetchBy(s)).error, /not the file this page knows/); });
await served("a damaged file says so at once", async () => { const b = Buffer.from(real); b.fill(0, PLAN.pieces[1].at + 1000, PLAN.pieces[1].at + 9000); assert.match((await fetchBy({ file: new File([b], "r.zip") })).error, /damaged/); assert(!kept().has("image.json")); });
ranges.close(); ranges.closeAllConnections();

// --- 3. saving
const page = async (name, edit = (s) => s, as = name) => { const f = path.join(T, `${as}.mjs`); writeFileSync(f, edit(stripTypeScriptTypes(readFileSync(path.join(WEB, `page/${name}.ts`), "utf8"))).replace('"/timers.ts"', '"./timers.mjs"').replace('"/machine.ts"', '"./machine.mjs"')); return import(f); };
globalThis.document = { hidden: false, title: "the page", addEventListener(k, f) { this[k] = f; } }; const { atWork, onTime, patience } = await page("timers");
const { TEXT, alike, answers: saysSomething, complete, desktop, firstStart, full, importing, language, remembered, resting, settled, windows } = await page("first-start"); const words = [/^import .*first-start.*$/m, 'import { importing } from "./first-start.mjs";'];
await test("the first start has the same texts in all four languages, each with its gap", () => {
	assert.deepEqual(Object.keys(TEXT).sort(), ["en", "ja", "zh-CN", "zh-TW"]);
	for (const [l, w] of Object.entries(TEXT)) { assert.deepEqual(Object.keys(w), Object.keys(TEXT.en), l); for (const v of Object.values(w)) assert(v.trim(), l); assert(w.failed.includes("{why}"), l); assert(w.without.includes("4 GB"), l); assert(w.before.includes(" 6 GB") && w.before.includes("4.7 GB") && w.before.includes("0.3") && !/Chrome/.test(w.before) && !/ 6 GB|4\.7 GB/.test(w.without) && [w.starting, w.off].every((x) => x.includes("2.6 GB")) && !/9 GB|6\.2 GB|2\.8 GB/.test(Object.values(w).join()) && !/Windows/.test(w.before + w.without), l); for (const k of ["nofile", "noget"]) assert(w[k].includes("{why}"), l); for (const k of ["getting", "reading"]) assert(w[k].includes("{n} %"), l); }
	for (const k of Object.keys(TEXT.en)) assert.equal(new Set(Object.values(TEXT).map((w) => w[k])).size, 4, `${k} is not translated`);
});
await test("what the import says stands under the file chooser in the visitor's language, and a full disk is a full disk in every way a browser says it", () => {
	const en = importing(["en"]), tw = importing(["zh-TW"]), of = (m, name) => Object.assign(new Error(m), name ? { name } : {}); assert.equal(en.progress(0.124, false), "Reading your image: 12 %"); assert.equal(tw.progress(1, true), "正在從 Google 下載映像檔：100 %");
	for (const e of [of("this browser has no more room for the image"), of("x", "QuotaExceededError")]) for (const got of [true, false]) assert.equal(en.failed(e, got), TEXT.en.full); assert.equal(tw.failed(of("the recovery file is damaged"), false), "這個檔案不能用：檔案已損壞或不完整。請再選一次復原映像檔。");
	for (const m of ["this is neither a zip file nor a disk image", 'the disk image has no "super" partition: not an Android disk', "this image has no odm_a (it has x)"]) assert(en.failed(of(m), false).includes(TEXT.en.strange), m); for (const m of ["the server answered 503", "the server stopped sending", "the connection to the server failed"]) assert(en.failed(of(m), true).includes(TEXT.en.offline), m); assert.equal(en.failed(of("odd"), false), "That file did not work: odd. Choose the recovery file again.");
});
await test("it takes the first of the visitor's languages that it has", () => {
	for (const [want, got] of [[["zh-TW"], "zh-TW"], [["zh-Hant-HK"], "zh-TW"], [["zh-HK", "en"], "zh-TW"], [["zh-CN"], "zh-CN"], [["zh"], "zh-CN"], [["zh-Hans-SG"], "zh-CN"], [["ja-JP", "en"], "ja"], [["de-DE", "ja"], "ja"], [["en-GB", "ja"], "en"], [["fr"], "en"], [[], "en"]]) assert.equal(language(want), got, want.join());
});
const store = (was) => { const m = new Map(was === undefined ? [] : [["gbos-first", was]]); return { m, getItem: (k) => m.get(k) ?? null, setItem: (k, v) => void m.set(k, v) }; };
await test("a first visit keeps the desktop; so does one whose memory cannot be read", () => {
	for (const s of [store(), store("not json"), store("null"), { getItem() { throw new Error("blocked"); }, setItem() { throw new Error("blocked"); } }]) { const m = remembered(s); assert.equal(m.keep, true); assert.equal(m.stop, null); m.failed(); m.choose(false); assert.equal(m.stop, "off"); }
});
await test("two failed restores in a row stop it, one good restore between them does not, and \"try again\" starts it", () => {
	const s = store(); let m = remembered(s); m.failed(); m.failed(); assert.equal(m.stop, null, "one visit counted twice"); m = remembered(s); assert.equal(m.stop, null); m.worked(); m = remembered(s); m.failed(); m = remembered(s); assert.equal(m.stop, null, "a good restore between them was forgotten");
	m.failed(); assert.equal(m.stop, "broken"); m = remembered(s); assert.equal(m.stop, "broken"); m.again(); assert.equal(remembered(s).stop, null); m = remembered(s); m.failed(); assert.equal(remembered(s).stop, null, "it counts from zero again");
	const t = store(); for (const n of [1, 2]) { m = remembered(t); m.failed(); m.worked(); assert.equal(remembered(t).stop, n === 2 ? "broken" : null, "the renderer's contents were good, the memory was not, and the visit counted as a good one"); }
});
await test("a disk that was too slow once is not waited for again, until \"try again\"", () => {
	const s = store(); remembered(s).tooSlow(); assert.equal(remembered(s).stop, "slowdisk"); remembered(s).again(); assert.equal(remembered(s).stop, null);
	remembered(s).tooSlow(); remembered(s).choose(false); remembered(s).fresh(); assert.equal(remembered(s).stop, "off", "the choice goes with the image"); remembered(s).choose(true); assert.equal(remembered(s).stop, null);
});
const node = (kids = {}) => ({ hidden: true, textContent: "", dataset: {}, checked: false, addEventListener(k, f) { this[k] = f; }, querySelector: (q) => kids[q], querySelectorAll: (q) => kids[q] });
const line = (mind, forget = async () => {}, wanted = ["en"]) => {
	const did = [], ask = node(), b = [node(), node(), node()], box = node({ span: node(), button: b }), choice = node({ span: node(), input: node(), p: node() });
	return { did, one: b[0], all: b[1], more: b[2], text: box.querySelector("span"), tick: choice.querySelector("input"), needs: choice.querySelector("p"), box, ask, say: firstStart(box, ask, choice, mind, forget, () => did.push("drop"), () => did.push("restart"), wanted) };
};
await test("the choice is ticked at first, says what it needs, and is remembered", () => {
	const s = store(), l = line(remembered(s)); assert.equal(l.ask.textContent, TEXT.en.file); assert.equal(l.tick.checked, true); assert.equal(l.needs.textContent, TEXT.en.before); l.tick.checked = false; l.tick.change(); assert.equal(l.needs.textContent, TEXT.en.without); assert.equal(remembered(s).stop, "off");
	const l2 = line(remembered(s)); assert.equal(l2.tick.checked, false); assert.equal(l2.needs.textContent, TEXT.en.without);
});
await test("the line under the picture shows the buttons that fit", () => {
	const l = line(remembered(store())), shown = () => [l.one, l.all, l.more].map((b) => (b.hidden ? "-" : b.textContent)).join(" | "), del = TEXT.en.forget, all = TEXT.en.drop;
	for (const [state, want] of [["starting", "- | - | -"], ["anew", "- | - | -"], ["waking", "- | - | -"], ["saved", `${del} | ${all} | -`], ["restored", `${del} | ${all} | -`], ["failed", `- | ${all} | -`], ["off", `- | ${all} | ${TEXT.en.again}`], ["broken", `- | ${all} | ${TEXT.en.retry}`], ["slowdisk", `- | ${all} | ${TEXT.en.retry}`], ["dead", `- | ${all} | ${TEXT.en.retry}`], ["forgotten", `- | ${all} | ${TEXT.en.again}`], ["dropped", "- | - | -"], ["lost", "- | - | -"], ["busy", `- | ${all} | -`], ["other", "- | - | -"]]) {
		l.say(state, new Error("x")); assert.equal(l.box.hidden, false); assert.equal(l.box.dataset.state, state); assert.equal(shown(), want, state); assert(l.text.textContent.length > 20);
	}
});
await test("the line says why the desktop was not saved", () => {
	for (const [e, want] of [[Object.assign(new Error("x"), { name: "SaveTooSlowError" }), /took longer than two minutes/], [Object.assign(new Error("x"), { name: "QuotaExceededError" }), /no more room on this disk/], [new Error("the browser has no more room for the saved machine"), /no more room on this disk/], [new Error("$& else"), /could not be saved: \$& else\. The next/]]) { const l = line(remembered(store())); l.say("failed", e); assert.match(l.text.textContent, want); }
});
await test("the button after a start that did not work starts the page again and leaves the choice about the desktop alone", () => {
	for (const keep of [true, false]) { const s = store(); remembered(s).choose(keep); const l = line(remembered(s)); l.say("dead"); assert.match(l.text.textContent, /did not start/); l.more.click(); assert.deepEqual([l.did, remembered(s).keep], [["restart"], keep]); }
});
await test("the wish to leave the desktop alone stands behind the line, and only when asked for", () => {
	const l = line(remembered(store())); for (const k of ["saved", "restored"]) { l.say(k, undefined, true); assert.equal(l.text.textContent, TEXT.en[k] + TEXT.en.leave); l.say(k); assert.equal(l.text.textContent, TEXT.en[k]); }
});
await test("a second save that did not work is not tried again, until a new first save or \"try again\"", () => {
	const s = store(), late = () => remembered(s).late; assert.equal(late(), false); remembered(s).noLater(true); assert.equal(late(), true); assert.equal(remembered(s).stop, null, "the first save still counts"); remembered(s).noLater(false); assert.equal(late(), false);
	for (const k of ["again", "fresh"]) { remembered(s).noLater(true); remembered(s)[k](); assert.equal(late(), false, k); }
});
await test("a deleted desktop stays deleted: the next visits boot, until the visitor asks for it again", async () => {
	const s = store(); let gone = 0; const l = line(remembered(s), async () => { gone++; }); l.say("saved"); l.one.click(); await new Promise((r) => setTimeout(r)); assert.equal(gone, 1); assert.equal(l.box.dataset.state, "forgotten"); assert.equal(remembered(s).stop, "off");
	l.more.click(); assert.deepEqual(l.did, ["restart"]); assert.equal(remembered(s).stop, null); l.all.click(); assert.deepEqual(l.did, ["restart", "drop"]);
	const l2 = line(remembered(s), async () => { throw new Error("locked"); }); l2.say("saved"); l2.one.click(); await new Promise((r) => setTimeout(r)); assert.equal(l2.text.textContent, "locked"); assert.equal(l2.box.dataset.state, "saved"); assert.equal(remembered(s).stop, null, "it says deleted, and it is not");
});
/** What settled() answers for a picture that changes as `plan` says: [ms, picture (a number)]..., in made-up time, when the guest says at `there` ms that its desktop is whole. */
async function settles(plan, hidden = () => false, there = 0, seen = {}, pace = 1) {
	const real = { performance: globalThis.performance, setTimeout: globalThis.setTimeout, document: globalThis.document }; let clock = 0; const shown = () => { let q = 0; for (const [ms, v] of plan) if (ms <= clock) q = v; return q; };
	const x = { drawImage() {}, getImageData: (_x, _y, w, h) => ({ data: Uint8Array.from({ length: 4 * w * h }, (_, i) => (i < 4 * 40 ? clock & 255 : 32 * shown())) }) }; // the first 40 of 5184 points never rest: a spinner
	Object.defineProperty(globalThis, "performance", { value: { now: () => clock }, configurable: true, writable: true }); globalThis.setTimeout = (f, ms) => { clock += ms; if (clock > 1e7) throw new Error("it waits for ever"); queueMicrotask(f); }; globalThis.document = { createElement: () => ({ getContext: () => x }), get hidden() { return hidden(clock); } };
	try { return [await settled({}, desktop(async () => { seen.asked = (seen.asked ?? 0) + 1; return clock >= there; }, patience(300000)), pace).catch((e) => { seen.at = clock; return e.name; }), clock]; } finally { Object.assign(globalThis, real); }
}
await test("a loading ring is not a desktop: no rest counts before the guest has drawn all of it", async () => {
	const seen = {}; assert.deepEqual(await settles([[0, 1]], undefined, Infinity, seen), ["NoDesktopError", seen.at], "a ring that turns for ever was called a desktop"); assert(seen.at >= 300000 && seen.at < 303000, `gave up after ${seen.at} ms`); assert(seen.asked <= 151, `asked the guest ${seen.asked} times`);
	const [at, clock] = await settles([[0, 1], [140000, 2], [141000, 3], [150000, 4], [150600, 3]], undefined, 140500); assert.deepEqual([at, clock], [150600, 153600], "a slow start: ring for 140 s, the desktop, the redraw");
	const [a2, c2] = await settles([[0, 1], [40000, 2]], undefined, 39000); assert(a2 >= 40000 && c2 >= 52000, "the rest of the ring was counted for the desktop"); const [a3, c3] = await settles([[0, 1]], undefined, 30000); assert(a3 >= 30000 && c3 >= 42000, "the rest before it was whole was counted");
	const l = line(remembered(store())); for (const lang of Object.keys(TEXT)) assert(TEXT[lang].bare.length > 8, lang); l.say("failed", Object.assign(new Error("Android did not finish its desktop"), { name: "NoDesktopError" })); assert.match(l.text.textContent, /could not be saved: Googlebook OS did not finish drawing its desktop\. The next/); assert.equal(l.box.dataset.state, "failed");
});
await test("a computer that is slower rests longer between two steps, and is given that time", async () => {
	const slow = [[0, 1], [3000, 2], [13000, 3], [14000, 2], [26000, 4], [27000, 2]]; assert.deepEqual(await settles(slow), [14000, 17000]); assert.deepEqual(await settles(slow, undefined, 0, {}, 5), [27000, 42000], "a step of 12 s was taken for the end"); assert.deepEqual(await settles([[0, 1]], undefined, 0, {}, 5), [200, 60200]);
});
await test("the desktop is whole when the guest has drawn its taskbar, its launcher and its wallpaper, and nothing is under way", () => {
	const list = (...w) => walled("1920x1920", ...w), walled = (size, ...w) => w.map(([n, d], i) => `  Window #${i} Window{${(0x4dddc3d + i).toString(16)} u10 ${n}}:\n${d === "NO_SURFACE" ? "" : "      Surface: shown=true "}mDrawState=${d}       mLastHidden=false`).join("\n") + (size && `\n        bitmap dimensions=${size}`), home = "com.google.android.apps.nexuslauncher/com.google.android.apps.nexuslauncher.NexusLauncherActivity", wall = "com.android.systemui.wallpapers.ImageWallpaper", D = "HAS_DRAWN", N = "NO_SURFACE", P = "DRAW_PENDING";
	const all = [["ScreenDecorOverlay", N], ["Taskbar", D], ["StatusBar", D], ["Taskbar Overlay", N], [home, D], [wall, D]]; assert.equal(complete(list(...all)), true); // as seen in real starts:
	assert.equal(complete(list(["StatusBar", D], [home, D], [home, D], [wall, D])), false, "the launcher shows only its ring"); assert.equal(complete(list(["Taskbar", D], ["StatusBar", P], ["Taskbar Overlay", N], [home, P], [home, P], [wall, D])), false, "the launcher is making everything anew"); assert.equal(complete(list(["Taskbar", N], ["StatusBar", D], [home, D], [wall, D])), false);
	assert.equal(complete(list(...all.slice(0, 5))), false, "no wallpaper yet"); assert.equal(complete(list(...all, ["StatusBar", P])), false, "a window is under way"); assert.equal(complete(list(["Taskbar Overlay", D], [home, D], [wall, D])), false, "that is not the taskbar"); assert.equal(complete(""), false, "no answer");
	assert.equal(complete(walled("-1x-1", ...all)), false, "the wallpaper's window has drawn, but only black"); assert.equal(complete(walled("", ...all)), false, "the wallpaper did not answer"); assert.equal(complete(`${walled("1920x1920", ...all)}\n        bitmap dimensions=-1x-1`), false, "one of two wallpapers");
});
await test("the guest's one line of answer says the same as the lines of dumpsys it was made from", () => {
	const awk = /awk '([^']+)'/.exec(readFileSync(path.join(WEB, "guest/add/usr/lib/gbos/ask.sh"), "utf8"))[1], D = "HAS_DRAWN", N = "NO_SURFACE", P = "DRAW_PENDING", home = "com.google.android.apps.nexuslauncher/com.google.android.apps.nexuslauncher.NexusLauncherActivity";
	const dump = (...w) => w.map(([n, d], i) => `  Window #${i} Window{${(0x4dddc3d + i).toString(16)} u10 ${n}}:\n    mDisplayId=0 mSession=Session{1 2:u0a3}\n${d === N ? "" : "      Surface: shown=true "}mDrawState=${d}       mLastHidden=false`).join("\n");
	const all = [["ScreenDecorOverlay", N], ["Taskbar", D], ["StatusBar", D], ["Taskbar Overlay", N], [home, D], ["com.android.systemui.wallpapers.ImageWallpaper", D]], answer = (size, ...w) => `${spawnSync("awk", [awk], { input: dump(...w), encoding: "utf8" }).stdout}| ${size}`;
	assert.equal(answer("1920x1920", ...all), "Taskbar:HAS_DRAWN StatusBar:HAS_DRAWN NexusLauncherActivity:HAS_DRAWN ImageWallpaper:HAS_DRAWN | 1920x1920"); assert.equal(complete(windows(answer("1920x1920", ...all))), true);
	for (const [why, a] of [["no picture in the wallpaper", answer("-1x-1", ...all)], ["one of two wallpapers", answer("1920x1920 -1x-1", ...all)], ["no wallpaper's answer", answer("", ...all)], ["a window under way", answer("1920x1920", ...all, ["StatusBar", P])], ["no taskbar", answer("1920x1920", ["Taskbar Overlay", D], ...all.slice(2))], ["no answer", ""]]) assert.equal(complete(windows(a)), false, why);
});
await test("the desktop is finished when it was drawn once more and rests, not before", async () => {
	const built = [[0, 1], [2400, 2], [4800, 3]]; // rests of 2.4 s while it is being built
	assert.deepEqual(await settles([...built, [7000, 4], [16200, 5], [16600, 4]]), [16600, 19600], "9.2 s of rest before the redraw");
	assert.deepEqual(await settles([...built, [7000, 4], [9000, 5], [9400, 4], [11800, 6], [13400, 4]]), [13400, 16400], "it moved again after the redraw");
	assert.deepEqual(await settles([...built, [7000, 4]]), [7000, 19000], "no redraw: 12 s of rest");
	const [at, clock] = await settles(Array.from({ length: 200 }, (_, i) => [i * 800, i % 7])); assert.equal(at, null, "it never rests"); assert(clock > 90000 && clock < 91000);
});
await test("a start goes on behind another tab: its picture counts, and no limit runs there", async () => {
	const until = (ms) => (t) => t < ms; assert.deepEqual(await settles([[0, 4]], until(75000)), [200, 12200], "a desktop that was finished in a hidden page was not saved there");
	const [at] = await settles([[0, 1], [400000, 2]], until(420000), 400500); assert(at >= 400000 && at < 403000, `it answered ${at}`); // seen: a computer that gives a hidden page little of its time
	const seen = {}; assert.deepEqual(await settles([[0, 1]], until(400000), Infinity, seen), ["NoDesktopError", seen.at]); assert(seen.at >= 700000 && seen.at < 703000, `gave up after ${seen.at} ms`);
	const [none, clock] = await settles(Array.from({ length: 500 }, (_, i) => [i * 800, i % 7]), until(100000)); assert.equal(none, null); assert(clock >= 190000 && clock < 191000, `gave up after ${clock} ms`);
});
await test("the time in which the computer slept is not time that the visitor waited", () => {
	const real = { performance: globalThis.performance, document: globalThis.document }; let clock = 0; Object.defineProperty(globalThis, "performance", { value: { now: () => clock }, configurable: true, writable: true }); globalThis.document = { hidden: false };
	try { const late = patience(180000), at = (ms) => { clock = ms; return late(); }; assert(!at(22000)); assert(!at(40000), "two slow answers"); assert(!at(1000000), "it slept for a quarter of an hour"); for (let s = 1020; s < 1110; s += 20) assert(!at(s * 1000), `${s} s`); assert(at(1112000)); assert(patience(Infinity)() === false); } finally { Object.assign(globalThis, real); }
});
await test("the timers of a hidden page are on time, those from before it was hidden too, and each runs once", async () => {
	const real = { setTimeout: globalThis.setTimeout, clearTimeout: globalThis.clearTimeout, document: globalThis.document }, on = {}, asked = [], did = [], native = new Map(), doc = globalThis.document = { hidden: false, addEventListener: (k, f) => { on[k] = f; } }, worker = { postMessage: ([id, ms]) => asked.push([id, Math.round(ms / 100) * 100]) };
	globalThis.setTimeout = (f, ms) => { native.set(native.size + 1, [f, ms]); return native.size; }; globalThis.clearTimeout = (id) => native.delete(id); // a browser that never runs one
	try {
		onTime(worker); const first = setTimeout((x) => did.push(x), 5000, "first"), gone = setTimeout(() => did.push("gone"), 3000); assert.deepEqual(asked, [], "nothing to do while the page is in sight"); assert.deepEqual([...native.values()].map(([, ms]) => ms), [5000, 3000]);
		clearTimeout(gone); doc.hidden = true; on.visibilitychange(); const second = setTimeout(() => did.push("second"), 200); assert.deepEqual(asked, [[first, 5000], [second, 200]]); const late = native.get(first)[0];
		worker.onmessage({ data: second }); worker.onmessage({ data: first }); worker.onmessage({ data: gone }); late(); worker.onmessage({ data: second }); assert.deepEqual(did, ["second", "first"]); assert.equal(native.has(second), false, "the browser's own timer would run it once more");
		doc.hidden = false; on.visibilitychange(); setTimeout(() => did.push("third"), 1); assert.equal(asked.length, 2); [...native.values()].at(-1)[0](); assert.deepEqual(did, ["second", "first", "third"]);
	} finally { Object.assign(globalThis, real); }
});
await test("while the visitor waits, silence is played behind another tab, and only there and then", () => {
	const real = globalThis.document, on = {}, did = [], doc = globalThis.document = { hidden: false, addEventListener: (k, f) => { on[k] = f; }, removeEventListener: (k, f) => { if (on[k] === f) delete on[k]; } }; let loud = null;
	globalThis.AudioContext = class { constructor() { did.push("plays"); this.destination = {}; } createOscillator() { return { connect: (x) => x, start() {} }; } createGain() { return { gain: loud = { value: 1 }, connect() {} }; } async resume() { throw new Error("not allowed"); } async close() { did.push("ends"); } };
	try {
		const end = atWork(); assert.deepEqual(did, [], "the visitor is looking at the page"); doc.hidden = true; on.visibilitychange(); on.visibilitychange(); assert.deepEqual(did, ["plays"]); assert.equal(loud.value, 0); doc.hidden = false; on.visibilitychange(); assert.deepEqual(did, ["plays", "ends"]);
		doc.hidden = true; on.visibilitychange(); end(); assert.deepEqual(did, ["plays", "ends", "plays", "ends"]); assert.deepEqual(on, {}, "it would begin again"); end(); atWork()(); assert.equal(did.length, 6, "begun in a hidden page");
	} finally { globalThis.document = real; delete globalThis.AudioContext; }
});
await test("the title says to a visitor in another tab that the desktop is ready, until they come back", () => {
	const real = globalThis.document, on = {}, doc = globalThis.document = { hidden: true, title: "the page", addEventListener: (k, f) => { on[k] = f; } }; try {
		const l = line(remembered(store())); l.say("starting"); assert.equal(doc.title, "the page"); l.say("saved", undefined, true); l.say("saved"); assert.equal(doc.title, `${TEXT.en.ready}the page`); on.visibilitychange(); assert.equal(doc.title, "the page"); doc.hidden = false; l.say("saved"); assert.equal(doc.title, "the page");
	} finally { globalThis.document = real; }
});
/** What resting() answers, and when, for a machine whose share of busy time changes as `plan` says: [ms, share]..., in made-up time. */
async function rests(plan, { hidden = () => false, over = () => false, most, read = (_ms, t) => t } = {}) {
	const real = { performance: globalThis.performance, setTimeout: globalThis.setTimeout, document: globalThis.document }; let clock = 0, busy = 0, all = 0; const share = (ms) => plan.reduce((v, [at, s]) => (at <= ms ? s : v), 0);
	Object.defineProperty(globalThis, "performance", { value: { now: () => clock }, configurable: true, writable: true }); globalThis.setTimeout = (f, ms) => { for (let i = 0; i < ms; i += 100) { busy += 100 * share(clock); all += 100; clock += 100; } if (clock > 1e7) throw new Error("it waits for ever"); queueMicrotask(f); }; globalThis.document = { get hidden() { return hidden(clock); } };
	try { return [await resting(async () => read(clock, [busy, all]), () => over(clock), 20000, 0.1, most), clock]; } finally { Object.assign(globalThis, real); }
}
await test("the second save waits for a machine that has nothing left to do, and never comes after a touch", async () => {
	assert.deepEqual(await rests([[0, 0.5], [60000, 0.01]]), [true, 80000]); assert.deepEqual(await rests([[0, 0.5], [30000, 0.01], [45000, 0.3], [50000, 0.02]]), [true, 70000], "work in between starts the rest again");
	assert.deepEqual(await rests([[0, 0.5], [60000, 0.01]], { over: (ms) => ms >= 71000 }), [false, 75000], "touched"); assert.deepEqual(await rests([[0, 0.5]], { most: 100000 }), [true, 100000], "it never rests");
	assert.deepEqual(await rests([[0, 0.5], [60000, 0.01]], { hidden: () => true }), [true, 80000], "behind another tab"); assert.deepEqual(await rests([[0, 0.5]], { most: 100000, hidden: (ms) => ms < 200000 }), [true, 300000], "the limit ran in a hidden page");
	for (const [none, at] of [[[NaN, 0], 70000], [[7, 7], 65000]]) assert.deepEqual(await rests([[0, 0.01]], { read: (ms, t) => (ms < 50000 ? none : t) }), [true, at], "an answer without numbers, or always the same, was taken for rest");
});
await test("the page knows an image that the browser threw away from one that was deleted here", async () => {
	const image = await page("image", (s) => s.replace(...words).replace(/^import .*snap.*$/m, "const freed = (f) => f();").replace(/^import .*recovery-plan.*$/m, "const PLAN = { size: 7 };")), s = store(), asked = []; root = new Dir(); Object.defineProperty(globalThis, "localStorage", { value: { ...s, removeItem: (k) => void s.m.delete(k) }, configurable: true }); globalThis.document = { getElementById: () => ({}) };
	const visit = async () => { let have = null; void image.ownImage(() => {}, (lost) => asked.push(lost)).then((m) => { have = m; }); await new Promise((r) => setTimeout(r, 20)); return have; }, put = async () => { root.kids.set("gbos-img", new Dir()); root.kids.get("gbos-img").getFileHandle = async () => ({ getFile: async () => ({ text: async () => '{"v":1}' }) }); };
	await visit(); assert.deepEqual(asked, [false], "a first visit"); await put(); assert.deepEqual(await visit(), { v: 1 }); assert.equal(asked.length, 1); root.kids.clear(); await visit(); assert.deepEqual(asked, [false, true], "the browser threw it away"); await put(); await image.dropImage(); assert.equal(root.kids.size, 0); await visit(); assert.deepEqual(asked, [false, true, false], "deleted here");
});
await test("the button gets the image from the server the page names; after a failure it can be pressed again, or a file chosen", async () => {
	const jobs = [], was = globalThis.Worker, at = globalThis.location; let answer = { error: "the connection to the server failed" }; globalThis.Worker = class { postMessage(m) { jobs.push(m); queueMicrotask(() => this.onmessage({ data: answer })); } terminate() {} }; globalThis.location = { href: "http://x/?a" };
	const image = await page("image", (s) => s.replace(...words).replace(/^import .*snap.*$/m, "").replace(/^import .*recovery-plan.*$/m, "const PLAN = { size: 7 };"), "image-button"), el = () => { const all = {}; globalThis.document = { getElementById: (k) => (all[k] ??= { hidden: true }) }; return all; }, tick = () => new Promise((r) => setTimeout(r, 5)); root = new Dir();
	try {
		let all = el(), done = null; void image.ownImage(() => {}, () => {}, "/recovery").then((m) => { done = m; }); await tick(); assert.equal(all.fetch.hidden, false); assert.equal(all.get.disabled, false); all.get.onclick(); await tick(); assert.equal(all.note.textContent, "That did not work: the connection to Google failed. What has arrived stays here, so try again."); assert.equal(all.get.disabled, false); assert.equal(done, null);
		answer = { done: { ms: 1000 } }; all.get.onclick(); await tick(); assert.deepEqual(done, { ms: 1000, fresh: true }); assert.deepEqual(jobs.map((j) => [j.url, !!j.plan]), [["http://x/recovery", true], ["http://x/recovery", true]]);
		all = el(); void image.ownImage(() => {}); await tick(); assert.equal(all.fetch, undefined, "a button without a server"); all.file.files = [{ size: 9 }]; all.file.onchange(); await tick(); assert.equal(jobs.length, 3); assert.equal(jobs[2].file.size, 9);
	} finally { globalThis.Worker = was; globalThis.location = at; }
});
const { fits, named, outdated } = await page("machine"), snap = await page("snap", (s) => s.replace(/^import .*snapshot-pieces.*$/m, "const encodeHead = () => new Uint8Array(1), decodeHead = null;"));
globalThis.location = { href: "http://x/" }; globalThis.Worker = class { postMessage() { queueMicrotask(() => this.onmessage({ data: { error: "the browser has no more room for the saved machine" } })); } terminate() {} };
await test("the official file is read by the plan, any other is read through; the plan has the partitions the page boots, each chunk once", async () => {
	const jobs = [], was = globalThis.Worker; globalThis.Worker = class { postMessage(m) { jobs.push(m); queueMicrotask(() => this.onmessage({ data: { done: {} } })); } terminate() {} };
	const { PLAN: plan } = await page("recovery-plan"), image = await page("image", (s) => s.replace(...words).replace(/^import .*snap.*$/m, "").replace(/^import .*recovery-plan.*$/m, 'import { PLAN } from "./recovery-plan.mjs";'), "image-plan");
	try { await image.bring({ size: plan.size }); await image.bring({ size: plan.size - 1 }); await image.bringFrom({ url: "u" }); } finally { globalThis.Worker = was; }
	assert.deepEqual(jobs.map((j) => [!!j.plan, !!j.file, j.url]), [[true, true, undefined], [false, true, undefined], [true, false, "u"]]); assert.deepEqual(plan.parts.map((p) => p.name), [...jobs[1].want, ...jobs[1].also]); const seen = new Set();
	for (const w of plan.pieces) { const n = Buffer.from(w.sums, "base64").length / 32; assert(Number.isInteger(n) && n && w.n > 0 && w.at + w.n <= plan.size && w.bit < 8 && w.end < 8 && w.drop >= 0); for (let i = w.first; i < w.first + n; i++) { const k = `${w.part} ${i}`; assert(!seen.has(k) && i * 4 * MiB < plan.parts[w.part].size, k); seen.add(k); } }
});
await test("a save that finds no room leaves nothing behind", async () => {
	root = new Dir(); const vm = { snapshot: (o) => o.commit({ memory: new Uint8Array(4096) }, new AbortController().signal) }; await assert.rejects(snap.save(vm, "k"), /no more room/); assert.deepEqual([...root.kids.get("gbos-snap").kids.keys()], [], "part of a machine was left");
});
await test("a picture that never stands still is not saved, and the earlier save stays", async () => {
	root = new Dir(); root.kids.set("gbos-snap", new Dir()); let n = 0; const vm = { gl: { gpu: { stats: { get commands() { return n++; } } } }, snapshot: () => assert.fail("it was saved") };
	await assert.rejects(snap.save(vm, "k", { most: 900 }), { name: "NotStillError" }); assert(root.kids.has("gbos-snap"));
});
globalThis.WorkerGlobalScope = class {}; await page("snap-worker");
await test("the saved memory comes back page for page, and one changed bit of it or of its map is refused", async () => {
	root = new Dir(); await root.getDirectoryHandle("d", { create: true }); const work = (m) => new Promise((r) => { told = r; void self.onmessage({ data: { dir: "d", file: "m", ...m } }); }), P = 4096, memory = new Uint8Array(new SharedArrayBuffer(600 * P)); memory.set(noise(550 * P, 6), 8 * P); memory.fill(0, 30 * P, 40 * P); for (let i = 40 * P; i < 530 * P; i++) if (i % P > 1024) memory[i] = (i >> 6) & 15; // the first block packs, the second does not
	const s = await work({ t: "save", memory, free: null, pages: 600, next: new Int32Array(1) }); assert.equal(s.error, undefined); assert.deepEqual([s.held, s.runs, s.blocks, s.bytes % 64], [540 * P, 2, 2, 0]); assert(s.bytes > 28 * P && s.bytes < 300 * P, `${s.bytes} bytes are not packed`); const f = root.kids.get("d").kids.get("m"); assert.equal(f.data.length, s.bytes); assert.match(s.sum, /^[0-9a-f]{16}-[0-9a-f]{16}$/);
	const back = async (sum = s.sum) => { const m = new Uint8Array(new SharedArrayBuffer(600 * P)), r = await work({ t: "load", memory: m, ...s, sum }); return r.error ?? (Buffer.from(m.buffer).equals(Buffer.from(memory.buffer)) ? "whole" : "differs"); }; assert.equal(await back(), "whole");
	for (const at of [100, 5000, s.bytes - 20 * P, s.bytes - 64, s.bytes - 44]) { f.data[at] ^= 1; assert.equal(await back(), "m does not hold what was saved", `a bit at ${at}`); f.data[at] ^= 1; } assert.equal(await back(), "whole"); assert.equal(await back(null), "whole"); { const good = f.data.slice(0, 3000); f.data.fill(255, 0, 3000); assert.equal(await back(null), "m does not hold what was saved", "a block that cannot be unpacked"); f.data.set(good); }
	const was = f.data; f.data = was.subarray(0, -8); assert.match(await back(), /^m has \d+ bytes, not the \d+ it was saved with$/);
});

// --- 4. the key of the save: gbos.ts runs until it starts the machine, on stand-ins for the browser and for the modules beside it
const nothing = () => {}, queues = new Map(); let visits = 0;
/** One visit: the key it looks for a saved machine under, and what createKernelOn is given. `edit`: of gbos.ts; `saved`: there is a saved machine (or: when its memory is read; or "old": one of another machine; or "bad": its picture is seen, then `click` happens, then it is refused); `vm`: a guest() behind it; `without`: a file that has no stamp; `ready`: the machine is up only then. `on`: the listeners of the screen, `drawn`: what was drawn on it, `rings`: the rings on it now, `words`: how each ended: true with the words that ask for another click; `shows`: what is on the screen. `stop`: why no desktop is kept; `still`: no step comes for longer than a visitor waits; `went`: where the page goes. `typing`: the line about the keyboard, `keys`: what keyboard.ts was given. */
async function visit({ query = "", edit = (s) => s, at = "http://127.0.0.1:8498/", etags = {}, saved = false, save = nothing, without = "", click = nothing, shows = () => 0, vm = null, ready = null, stop = null, still = false, snap: how = "auto", went = [], own = null, said = [], did = [], have = null, forget = null, prep = { made: !own?.old, tries: 0, runs: 0 }, ...cfg } = {}) {
	const loc = new URL(`?snap=${how}${query}`, at), el = () => ({ style: {}, addEventListener: nothing, getContext: () => ({}) }), store = { getItem: () => null, setItem: nothing, removeItem: nothing }, asked = [], on = {}, drawn = [], rings = [], words = [], keys = [], typing = el(), win = {}, screen = { ...el(), addEventListener: (k, f) => { on[k] = f; }, getBoundingClientRect: () => ({ left: 0, top: 0, width: 1920, height: 1080 }), setPointerCapture: nothing, getContext: () => ({ drawImage: (b) => drawn.push(b.of) }), toBlob: (f) => f("a picture") }; let go, name; loc.replace = (u) => { did.push(u.searchParams.get("why")); went.push(u.searchParams); }; const given = new Promise((r) => (go = r));
	const mind = { stop, late: false, failed: () => did.push("failed"), worked: () => did.push("worked"), noLater: nothing, tooSlow: nothing, fresh: nothing };
	const stubs = { "/parts.ts": { have, hear: nothing }, "/sdk/js/core/instance.ts": { createKernelOn: async (_platform, o) => { go(o); await ready; vm?.born(o); return vm ?? new Promise(nothing); } }, "/sdk/js/web/platform.ts": { webPlatform: () => ({ spawnWorker: () => ({ listen: nothing, post: nothing, terminate: nothing }) }) }, "/sdk/js/core/gl.ts": { preloadGl: async () => ({}) },
		"/machine.ts": { outdated, named: (...a) => (name = named(...a)) }, "/timers.ts": { patience: (ms) => { let n = 0; went.waits = ms; return still && ms !== Infinity ? () => ++n > 2 : patience(ms); }, onTime: nothing, atWork: () => nothing }, "/snap.ts": { FORMAT: snap.FORMAT, forget: forget ?? (async () => void did.push("forgot")), save, load: async (key, _mark, _overlap, _check, seen) => { asked.push(key); if (saved && saved !== "old") await seen?.("the saved picture"); if (saved === "bad") { click(on); throw new Error("damaged"); } return saved === "old" ? { old: true } : saved ? { restore: { memory: 1 }, filled: saved === true ? Promise.resolve() : saved, settled: true } : null; } }, "/first-start.ts": { remembered: () => mind, firstStart: () => (state) => void said.push(state), ring: (...at) => { rings.push(at); return (again = false) => { words.push(again); rings.splice(rings.indexOf(at), 1); }; }, alike, glance: () => new Uint8Array(96 * 54 * 4).fill(shows()), answers: saysSomething, complete, desktop, full, windows, settled: async (_canvas, there) => (await there, 1), resting: async (ticks) => { did.push(await ticks()); return false; } }, "/keyboard.ts": { keyboard: (_canvas, to) => { typing.hidden = false; keys.push(to); } }, "/image.ts": { ownImage: async () => own, ownDisks: (_own, code) => (code ? [] : [1, 2, 3].map((i) => ({ kind: "opfs-file", path: `gbos-img/${i}`, stamp: `image ${i}`, readOnly: true }))) }, "/prepare.ts": { policyDue: async (_id, fresh) => { if (fresh) Object.assign(prep, { made: false, tries: 0 }); return !prep.made && ++prep.tries < 3; }, preparePolicy: async () => { prep.runs++; await prep.takes; prep.made = true; return { ms: 1 }; }, policyDisk: async () => (prep.made ? { kind: "opfs-file", path: "gbos-prep/p.bin", stamp: "policy", readOnly: true } : null) } };
	const config = { build: "code", disks: [0, 1, 2, 3, 4].map((i) => `/disk/${i}`), ...cfg }, fetch = async (u) => { u = String(u); if (u.endsWith("/config.json")) return { json: async () => config }; const p = new URL(u, loc).pathname; return { headers: { get: () => (p === without ? null : etags[p] ?? `"${p}"`) } }; };
	const world = { location: loc, document: { getElementById: (id) => (id === "s" ? screen : id === "typing" ? typing : el()), querySelector: el, createElement: el, addEventListener: nothing }, navigator: { userAgent: "Chrome/1.0", locks: { request: (name, o, f = o) => { if (o.ifAvailable) return f(queues.has(name) ? null : { name }); const turn = (queues.get(name) ?? Promise.resolve()).then(f); queues.set(name, turn.catch(nothing)); return turn; } }, ...cfg.navigator }, localStorage: store, sessionStorage: store, window: win, history: { replaceState: (_s, _t, u) => { loc.search = new URL(u).search; } }, fetch, Worker: class { postMessage() { setTimeout(() => this.onmessage?.({ data: { module: "the kernel" } })); } terminate() { did.push("ended a worker"); } }, ImageData: class {}, requestAnimationFrame: nothing, createImageBitmap: async (of) => ({ of, close: nothing }) };
	const f = path.join(T, `visit-${visits++}.mjs`), source = edit(stripTypeScriptTypes(readFileSync(path.join(WEB, "page/gbos.ts"), "utf8"))).replace(/^import (\{.*?\}) from "(.*?)";$/gm, (_, names, from) => `const ${names} = stubs[${JSON.stringify(from)}] ?? new Proxy({}, { get: () => () => {} });`).replace(/await import\("(.*?)"\)/g, (_, from) => `stubs[${JSON.stringify(from)}]`);
	writeFileSync(f, `export default async function (stubs, { ${Object.keys(world)} }) {\n${source}\n}\n`); const ended = (await import(f)).default(stubs, world).then(() => { throw new Error("the page ended before it started a machine"); });
	let timer; const late = new Promise((_, no) => (timer = setTimeout(() => no(new Error("the page started no machine")), 10000))); return { options: await Promise.race([given, ended, late]).finally(() => clearTimeout(timer)), key: asked[0] ?? null, name, did, said, on, drawn, rings, words, screen, typing, keys, window: win, address: loc };
}
/** A machine that is up: `says(word)` is what its guest answers to a question on the console; `log`: a line of its kernel log. */
function guest(says, exited = new Promise(nothing)) { const vm = { exited, frame: nothing, asked: [], born: (o) => { vm.log = (l) => o.onOutput(new TextEncoder().encode(`[    1.0] ${l}\r\n`)); }, write: (q) => { const w = q.replace(/\n$/, ""); vm.asked.push(w); void Promise.resolve(says(w)).then((a) => { if (a !== undefined) vm.log(`gbos-${w === "desk" ? "ask" : w}: ${a}`); }); } }; return vm; }
const nap = (ms) => new Promise((r) => setTimeout(r, ms)), PARCEL = "Result: Parcel(NULL)";
const first = await visit().catch((e) => ({ key: String(e) })), other = (what, o) => visit(o).then((v) => { assert(v.key, what); assert.notEqual(v.key, first.key, what); }), same = (what, o) => visit(o).then((v) => assert.equal(v.key, first.key, what));
const put = (a, b) => (s) => { assert.equal(s.split(a).length, 2, a); return s.replace(a, () => b); };
await test("a saved desktop outlives a change of the page's own code, another address, and how a visit gets and starts the machine", async () => {
	assert.equal(typeof first.key, "string"); await same("another word in gbos.ts", { edit: (s) => `${s}\nconst another = "word";` });
	await same("the options in another order", { edit: put("worker: true, cpus: num(\"cpus\", 4),", "cpus: num(\"cpus\", 4), worker: true,") });
	await same("another address", { at: "https://example.org/some/path/v/abcdef012345/" }); assert(!/127\.0\.0\.1|https?:/.test(first.key), first.key);
	await same("disks in the browser, with the same stamps", { disks: [0, 1, 2, 3, 4].map((i) => ({ kind: "opfs-file", path: `gbos-parts/${i}.erofs`, stamp: `"/disk/${i}"`, readOnly: true, ...(i ? {} : { map: [[0, 4096, 0]], size: 1 << 20 }) })) });
	for (const query of ["&early=0", "&check=now", "&profile=1000000", "&sum=0"]) await same(query, { query }); await same("a saved machine is there", { saved: true });
	const again = await visit({ query: "&why=it+stopped" }); assert.equal(again.key, null, "a start after a failed one looks for no saved machine"); assert.equal(again.name, JSON.parse(first.key).at(-1), "and saves the same");
});
await test("it does not outlive another machine: processors, memory, screen, kernel words, a device, a disk, the order of the disks, the renderer, the kernel, the code of the machine, the browser", async () => {
	for (const query of ["&dev=1&save=1", "&cpus=5", "&mem=4096", "&w=1600", "&h=900", "&dpi=120", "&add=one.more=word", "&session=0", "&prep=0"]) await other(query, { query });
	await other("one more device", { edit: put("gpu: true,", "gpu: true, sound: true,") }); await other("a setting of a disk", { edit: put("if (policy) disks.push(policy);", "if (policy) disks.push({ ...policy, readOnly: false });") });
	for (const p of ["/disk/0", "/disk/3", "/kernel.wasm", "/virgl/virgl.mjs", "/virgl/virgl.wasm"]) await other(p, { etags: { [p]: '"later"' } });
	await other("two disks in the other order", { etags: { "/disk/1": '"/disk/2"', "/disk/2": '"/disk/1"' } }); await other("one more disk", { disks: [0, 1, 2, 3, 4, 5].map((i) => `/disk/${i}`) });
	await other("other code", { build: "code 2" });
	const next = await visit({ navigator: { userAgent: "Chrome/2.0" } }); assert.notEqual(next.key, first.key, "the save does not say which browser made it"); assert(fits(first.key, next.key), "another version of the browser"); assert(!fits(first.key, next.key, ["2"]), "the version is not where fits() looks for it");
	assert.equal(JSON.parse(first.key)[0], snap.FORMAT, "the format of the save");
});
await test("the key names what the machine is really given, on a first start and from a saved one, and nothing can be left out of it in silence", async () => {
	for (const o of [{}, { saved: true }, { query: "&session=0" }, { query: "&profile=1000000" }]) { const { options, key } = await visit(o), stamps = options.disks.map((d) => d.stamp ?? `"${new URL(d.url).pathname}"`); assert.equal(JSON.parse(key).at(-1), named(options, stamps), JSON.stringify(o)); assert.equal(!!options.restore, !!o.saved); }
	const o = { gl: {}, disks: [] }; assert.equal(named({ b: 1, a: [true, null, "x"], ...o }, []), '{"a":[true,null,"x"],"b":1,"disks":[],"gl":{}}');
	for (const [k, v] of [["onSound", nothing], ["address", new URL("http://a/")], ["nothing", undefined], ["bytes", new Uint8Array(1)]]) assert.throws(() => named({ [k]: v, ...o }, []), new RegExp(`options\\.${k}: a machine cannot be named by this`));
});
await test("a saved machine starts only under its own key, and machine.ts alone says which that is", async () => {
	const key = (browser, build = "code") => JSON.stringify([4, build, browser, "kernel", '{"cpus":8}']), chrome = (v) => `Chromium ${v},Google Chrome ${v},Not?A_Brand 8.0.0.0`, was = chrome("159.0.8154.112"), later = chrome("160.0.8195.19");
	for (const [a, b] of [[was, was], [was, later], [later, was], [was, "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/160.0.0.0 Safari/537.36"]]) assert.equal(fits(key(a), key(b)), true, `${a} in ${b}`);
	for (const [a, b] of [[key(was, "other code"), key(was)], [key(was, "other code"), key(later)], [key(was).replace("8}", "7}"), key(was)], [key(was).replace("4", "5"), key(was)], [undefined, key(was)], ["", key(was)], ["other", key(was)], ["[4]", key(was)]]) assert.equal(fits(a, b), false, String(a));
	for (const one of ["160", "160.0.8195.19"]) { for (const [a, b] of [[was, later], [later, was]]) assert.equal(fits(key(a), key(b), [one]), false, `${one} is apart`); assert.equal(fits(key(later), key(later), [one]), true, "in the very same version"); assert.equal(fits(key(was), key(chrome("161.0.1.2")), [one]), true, "two others"); }
	assert.equal(fits(key(chrome("116.0.1.2")), key(was), ["16", "6"]), true, "a part of a number"); assert.equal(fits(key(chrome("160.0.1.2")), key(chrome("160.0.1.3")), ["160"]), false); assert(!/\bkey\b\s*[!=]==/.test(readFileSync(path.join(WEB, "page/snap.ts"), "utf8")), "snap.ts has a rule of its own");
	const meta = new Blob([JSON.stringify({ v: snap.FORMAT, key: key(was), memory: { bytes: 65536, wide: false }, head: "h", parts: [] })]), asked = []; root = new Dir(); assert.equal(await snap.load(key(was)), null, "there is none"); root = { getDirectoryHandle: async () => ({ getFileHandle: async (n) => { asked.push(n); if (n !== "meta.json") throw notFound(); return { getFile: async () => meta }; } }) };
	assert.deepEqual(await snap.load(key(was, "b")), { old: true }); assert.deepEqual(asked, ["meta.json"]); for (const v of [was, later]) { await assert.rejects(snap.load(key(v)), { name: "NotFoundError" }); assert.equal(asked.pop(), "h", "its own save was not looked for"); }
	const shown = [], pic = new Blob(["p"]); root = { getDirectoryHandle: async () => ({ getFileHandle: async (n) => { if (n === "h") throw notFound(); return { getFile: async () => (n === "l" ? pic : new Blob([JSON.stringify({ v: snap.FORMAT, key: key(was), look: "l", memory: { bytes: 65536, wide: false }, head: "h", parts: [] })])) }; } }) };
	for (const k of [key(was, "b"), key(was)]) { await snap.load(k, undefined, true, true, async (f) => { shown.push(f); throw new Error("it is no picture"); }).catch(nothing); await nap(5); assert.deepEqual(shown, k === key(was) ? [pic] : [], "a picture of another machine, or none of its own"); }
});
await test("a saved machine that says nothing, or ended, is given up; one that answers late is not", async () => {
	const quick = performance.now(); assert.equal(await saysSomething(async () => {}, () => false, 5000, 3000), true); assert(performance.now() - quick < 1000, "the answer was there, and it slept on");
	const asks = []; const ask = (...how) => () => { asks.push(1); const h = how[Math.min(asks.length, how.length) - 1]; return h === "never" ? new Promise(nothing) : new Promise((r, j) => setTimeout(h === "no" ? () => j(new Error("no")) : r, 10)); }, run = (a, ended = () => false, ms = 150) => { asks.length = 0; return Promise.race([saysSomething(a, ended, ms, 5), new Promise((r) => setTimeout(r, 2000, "it still waits"))]); };
	assert.equal(await run(ask("yes")), true); assert.equal(asks.length, 1); assert.equal(await run(ask("no", "no", "yes")), true); assert.equal(asks.length, 3); assert.equal(await run(ask("never")), false); assert.equal(asks.length, 1, "it was asked again before it could answer"); const t = performance.now(); assert.equal(await run(ask("never"), () => performance.now() - t > 30, 5000), false, "it ended"); assert(performance.now() - t < 1000);
});
await test("a desktop that came back counts as good once its picture is right and it answers; one that says nothing gives way to a first start", async () => {
	const dead = () => {}, run = (vm) => visit({ saved: true, query: "&answer=300", vm }), fine = guest((w) => (w === "wake" ? PARCEL : "no")), good = await run(fine); await nap(250); assert.deepEqual(good.did, [], "the picture was not compared yet"); assert.deepEqual(fine.asked, ["wake"]); good.options.gl.restoreChecked(); await nap(0); assert.deepEqual(good.did, ["worked"]); await nap(400); assert.deepEqual(good.did, ["worked"]);
	const mute = await run(guest(dead)); mute.options.gl.restoreChecked(); await nap(50); assert.deepEqual(mute.did, []); await nap(700); assert.deepEqual(mute.did, ["failed", "forgot", "the saved desktop did not answer"]);
	for (const says of ["service: Service SurfaceFlinger does not exist", 'Result: Parcel(Error: 0xffffffffffffffff "Operation not permitted")']) { const none = await run(guest(() => says)); none.options.gl.restoreChecked(); await nap(700); assert.deepEqual(none.did, ["failed", "forgot", "the saved desktop did not answer"], says); }
	let read; const slow = await visit({ saved: new Promise((_, no) => { read = no; }), query: "&answer=300", vm: guest(() => PARCEL) }); slow.options.gl.restoreChecked(); await nap(400); assert.deepEqual(slow.did, [], "the memory was still being read"); read(new Error("it does not hold what was saved")); await nap(50); assert(!slow.did.includes("worked"), "its memory was damaged");
	const over = await visit({ saved: true, vm: guest(dead, Promise.resolve({ code: 1 })) }); await nap(300); assert.deepEqual(over.did, ["failed", "forgot", "the saved desktop did not answer"], "it ended, and the page waited");
});
/** A guest that answers with `says`, and what its tablet got. */
const tablet = (says = () => PARCEL) => { const vm = guest(says), got = []; vm.evdev = { moveTo: (...p) => got.push(p), tabletButton: (b, d) => got.push(d) }; vm.gl = { gpu: { drawFrame: () => ({}) } }; return { vm, got }; }, down = (v, x) => v.on.pointerdown({ clientX: 1920 * x, clientY: 540, pointerId: 1 }), clicked = (v, x) => { down(v, x); v.on.pointerup(); };
await test("the saved picture is on the screen before the machine; a click on it waits for the machine, and one with nothing saved does not count", async () => {
	for (const [saved, want, seen] of [[true, [[0.25, 0.5], true, false, [0.5, 0.5], true, false], ["the saved picture"]], [false, [], []]]) {
		const { vm, got } = tablet(); let up; const v = await visit({ saved, vm, ready: new Promise((r) => { up = r; }) }); assert.deepEqual(v.drawn, seen); clicked(v, 0.25); assert.deepEqual(got, [], "it went to a machine that is not there"); assert.equal(v.screen.style.cursor, saved ? "progress" : "");
		up(); await nap(20); clicked(v, 0.5); assert.deepEqual(got, want, String(saved)); assert.equal(v.screen.style.cursor, ""); assert.deepEqual([v.rings, v.words], [[], saved ? [false] : []]);
	}
	const plain = await visit({ saved: true, query: "&look=0" }); assert.deepEqual(plain.drawn, []);
});
await test("of the clicks before the machine answers only the last counts, and only within 3 s and on the picture that is still there; else the page asks for another one", async () => {
	/** `then`: between the clicks and the answer; the ring's end, and what the tablet got. */
	const early = async (then, o = {}) => { let answer, on = 0; const said = new Promise((r) => { answer = r; }), { vm, got } = tablet(() => said), v = await visit({ saved: true, vm, shows: () => on, edit: put("t() - c.at > 3000", "t() - c.at > 200"), ...o }); await nap(20); clicked(v, 0.1); clicked(v, 0.75); await then({ v, picture: (n) => { on = n; }, vm }); assert.deepEqual(got, [], "nobody has answered yet"); answer(PARCEL); await nap(20); return { got, words: v.words, v }; };
	const good = await early(nothing); assert.deepEqual([good.got, good.words], [[[0.75, 0.5], true, false], [false, false]]); assert.deepEqual(good.v.rings, []);
	const held = await early(({ v }) => down(v, 0.3)); assert.deepEqual(held.got, [[0.3, 0.5], true], "the button is still down"); held.v.on.pointerup(); assert.deepEqual(held.got, [[0.3, 0.5], true, false]);
	const late = await early(() => nap(260)); assert.deepEqual([late.got, late.words], [[], [false, true]], "it is too late for this click");
	const other = await early(({ picture }) => picture(90)); assert.deepEqual([other.got, other.words], [[], [false, true]], "something else is there now"); other.v.on.pointerup(); other.v.on.pointermove({ clientX: 1, clientY: 1, buttons: 1 }); assert.deepEqual(other.got, [], "the rest of a click that did not count"); clicked(other.v, 0.75); assert.deepEqual(other.got, [[0.75, 0.5], true, false]);
	const blind = await early(({ vm }) => { vm.gl = null; }, { edit: (s) => s.replace('mark("first_frame"); mark("first_scanout");', "") }); assert.deepEqual([blind.got, blind.words], [[], [false, true]], "the machine has not drawn yet");
});
await test("two pictures are the same when only the clock differs, and not when the place of the click does", () => {
	const W = 96, a = new Uint8Array(W * 54 * 4).fill(60), but = (x0, y0, w, h, by = 90) => { const b = a.slice(); for (let y = y0; y < y0 + h; y++) for (let x = x0; x < x0 + w; x++) b[4 * (y * W + x)] += by; return b; };
	assert(alike(a, a, [0.5, 0.5])); assert(alike(a, but(88, 51, 4, 1), [0.5, 0.5]), "the clock"); assert(alike(a, but(0, 0, 96, 54, 30), [0.5, 0.5]), "a little lighter"); assert(alike(a, but(88, 51, 4, 1), [0.94, 0.95]), "a click on the clock"); assert(!alike(a, but(46, 25, 4, 4), [0.5, 0.5]), "an icon where the click was"); assert(alike(a, but(46, 25, 4, 4), [0.1, 0.5]), "an icon elsewhere"); assert(!alike(a, but(60, 10, 20, 20), [0.1, 0.5]), "a window elsewhere");
});
await test("the ring stands around the click, lets the next click through, and goes when it is told to, or asks for another click in the visitor's language", async () => {
	const { ring } = await page("first-start"), was = [globalThis.document, globalThis.matchMedia, globalThis.innerWidth, globalThis.innerHeight], body = []; Object.assign(globalThis, { innerWidth: 1000, innerHeight: 700 }); for (const calm of [false, true]) {
		const moves = []; globalThis.document = { body: { append: (r) => body.push(r) }, createElement: () => { const r = { style: {}, attr: {}, setAttribute: (k, v) => { r.attr[k] = v; }, remove: () => body.splice(body.indexOf(r), 1), animate: (_f, o) => { moves.push(o); return { finished: Promise.resolve(), cancel: nothing }; } }; return r; } }; globalThis.matchMedia = () => ({ matches: calm });
		const gone = ring(100, 50), { style } = body[0]; assert.deepEqual([style.left, style.top, style.width, style.height, style.position, style.pointerEvents], ["82px", "32px", "36px", "36px", "fixed", "none"]); assert.equal(moves.length, calm ? 0 : 1); gone(); await nap(0); assert.equal(body.length, 0); assert.equal(moves.length, calm ? 0 : 2);
		const later = globalThis.setTimeout; let end; const again = ring(990, 690, ["zh-TW"]); globalThis.setTimeout = (f, ms) => { end = f; assert.equal(ms, 3000); }; try { again(true); } finally { globalThis.setTimeout = later; } assert.equal(body.length, 2); const w = body[1]; assert.deepEqual([w.textContent, w.lang, w.attr.role, w.style.left, w.style.top, w.style.pointerEvents], ["請再點一次。", "zh-TW", "alert", "870px", "632px", "none"]); end(); await nap(0); assert.equal(body.length, 0);
	} [globalThis.document, globalThis.matchMedia, globalThis.innerWidth, globalThis.innerHeight] = was;
});
await test("the page says that the desktop is there only when the system behind it answers; a click before that shows a ring until then", async () => {
	let up, answer; const said = new Promise((r) => { answer = r; }), v = await visit({ saved: true, vm: tablet(() => said).vm, ready: new Promise((r) => { up = r; }) }); down(v, 0.5); assert.deepEqual(v.rings, [[960, 540]]); await nap(900); assert.deepEqual(v.said, ["waking"]);
	up(); await nap(20); down(v, 0.5); assert.equal(v.rings.length, 1, "one ring, around the last click"); assert.deepEqual(v.said, ["waking"]); assert.equal(v.screen.style.cursor, "progress"); answer(PARCEL); await nap(20); assert.deepEqual(v.rings, []); assert.deepEqual(v.said, ["waking", "restored"]); down(v, 0.5); assert.deepEqual(v.rings, []);
	const quick = await visit({ saved: true, vm: tablet().vm }); await nap(900); assert.deepEqual(quick.said, ["restored"], "a word nobody can read in time");
	const bad = await visit({ saved: "bad", vm: tablet(nothing).vm, click: (on) => down({ on }, 0.5) }); assert.deepEqual([bad.drawn, bad.rings, bad.words, bad.screen.style.cursor], [["the saved picture"], [], [false], ""]); await nap(900); assert.deepEqual(bad.said, ["starting"]);
	const none = await visit({ vm: tablet(nothing).vm }); await nap(20); down(none, 0.5); assert.deepEqual(none.rings, [], "this click does not count"); const { vm, got } = tablet(nothing), boots = await visit({ query: "&add=gbos.setup%3Dshow", vm }); await nap(20); down(boots, 0.5); assert.deepEqual([boots.key, boots.rings, got], [null, [], [[0.5, 0.5], true]], "nothing is saved here, and it takes every click from the start");
});
await test("a saved machine whose kernel never starts gives way to a first start, but not while its memory is still being read", async () => {
	const dead = await visit({ saved: true, query: "&answer=300" }); await nap(100); assert.deepEqual(dead.did, []); await nap(800); assert.deepEqual(dead.did, ["failed", "forgot", "the saved desktop did not start"]);
	let read; const slow = await visit({ saved: new Promise((r) => { read = r; }), query: "&answer=300" }); await nap(900); assert.deepEqual(slow.did, [], "a slow disk was taken for a dead machine"); read(); await nap(900); assert.deepEqual(slow.did, ["failed", "forgot", "the saved desktop did not start"]);
});
await test("SELinux enforces, and there is no root console, unless the address asks for something else", async () => {
	const line = async (query) => (await visit({ query })).options.cmdline.split(" -- ")[0].split(" ").filter((w) => /^gbos\.(enforce|exec)=/.test(w)); assert.deepEqual(await line(""), ["gbos.enforce=real"]); assert.deepEqual(await line("&add=gbos.setup%3Dskip"), ["gbos.enforce=real"]);
	assert.deepEqual(await line("&add=gbos.enforce%3Dstatus"), ["gbos.enforce=status"]); assert.deepEqual(await line("&dev=1"), ["gbos.exec=1", "gbos.enforce=real"]);
});
await test("the test mode, whose machine is another one, leaves the visitor's desktop alone, unless the address asks for a save too", async () => {
	const whole = "Taskbar:HAS_DRAWN NexusLauncherActivity:HAS_DRAWN ImageWallpaper:HAS_DRAWN | 1920x1920", go = async (query, o = {}) => { const saves = [], vm = guest((w) => (w === "desk" ? whole : undefined)), v = await visit({ query, vm, save: async (_vm, key, how) => { saves.push(how.replace); return { bytes: 1 }; }, ...o }); vm.log("unkwatch: home screen"); vm.log("ssm_user_unlocked: 10"); await nap(400); return { ...v, saves }; };
	for (const o of [{}, { saved: true }, { saved: "old" }, { stop: "off" }]) { const v = await go("&dev=1", o); assert.deepEqual([v.key, v.saves, v.did, v.said, v.options.restore, v.window.android.save], [null, [], [], [], undefined, undefined], JSON.stringify(o)); assert.equal(typeof v.window.android.exec, "function"); }
	const asked = await go("&dev=1&save=1"); assert.deepEqual([asked.saves, asked.said[0], typeof asked.window.android.save], [[true], "starting", "function"]); const plain = await go(""); assert.deepEqual([plain.saves, plain.window.android.save, plain.window.android.exec], [[true], undefined, undefined]);
});
await test("the page skips the setup wizard, unless the address says something else about it; a start that shows it keeps and saves nothing", async () => {
	const go = async (add) => { const v = await visit({ query: add ? `&add=${encodeURIComponent(add)}` : "", vm: guest(nothing) }); await nap(20); return [v.options.cmdline.split(" -- ")[0].split(" ").filter((w) => w.startsWith("gbos.setup=")).join(), typeof v.key, v.said.join()]; };
	for (const [add, word] of [["", "skip"], ["kw.smp=boot", "skip"], ["gbos.setup=skip kw.smp=boot", "skip"], ["gbos.setup=wizard", "wizard"]]) assert.deepEqual(await go(add), [`gbos.setup=${word}`, "string", "starting"], add);
	for (const add of ["gbos.setup=show", "kw.smp=boot gbos.setup=show", "gbos.setup=skipper"]) assert.deepEqual(await go(add), [add.split(" ").at(-1), "object", ""], add);
});
await test("a first start that stops is started once more and no further; one that cannot be saved is not started again: the page says why, and goes on", async () => {
	const stopped = { query: "&stuck=250", vm: guest(nothing) }, one = await visit(stopped); await nap(700); assert.equal(one.did.length, 1, String(one.did)); assert.match(one.did[0], /^the start stopped after /);
	const two = await visit({ ...stopped, query: "&stuck=250&why=it+stopped&times=1", vm: guest(nothing) }); await nap(1500); assert.deepEqual([two.did, two.said], [[], ["anew", "dead"]]);
	const whole = "Taskbar:HAS_DRAWN NexusLauncherActivity:HAS_DRAWN ImageWallpaper:HAS_DRAWN | 1920x1920"; let saves = 0; const g = guest((w) => (w === "desk" ? whole : undefined)), full = await visit({ vm: g, save: async () => { saves++; throw Object.assign(new Error("the disk is full"), { name: "QuotaExceededError" }); } });
	g.log("unkwatch: home screen"); g.log("ssm_user_unlocked: 10"); await nap(4000); assert.deepEqual([full.did, full.said, saves], [[], ["starting", "failed"], 1]);
});
await test("a desktop of an earlier version of the page is not used, and stays until the new one is written; the page says why there is one more first start, before anything else", async () => {
	const old = await visit({ saved: "old", vm: guest(nothing) }); assert.deepEqual(old.did, []); assert.equal(old.options.restore, undefined); await nap(50); assert.deepEqual(old.said, ["renewed"]); const none = await visit({ vm: guest(nothing) }); await nap(50); assert.deepEqual([none.did, none.said], [[], ["starting"]]);
	const storage = (there) => ({ navigator: { storage: { getDirectory: async () => ({ getDirectoryHandle: async (n) => { if (n !== "gbos-snap" || !there) throw notFound(); return { getFileHandle: async (f) => { if (f !== "meta.json" || there === "empty") throw notFound(); return {}; } }; } }) } } });
	for (const [what, want, o] of [["an update with another boot image", "renewed", { own: { old: true }, saved: "old", ...storage(true) }], ["the same, and no desktop was kept", "starting", { own: { old: true }, ...storage(false) }], ["the same, and only the folder is left", "starting", { own: { old: true }, ...storage("empty") }], ["an image that was just brought", "starting", { own: { fresh: true }, ...storage(true) }]]) { const v = await visit({ query: "&image=own", vm: guest(nothing), ...o }); await nap(50); assert.deepEqual(v.said, [want, want], what); }
	for (const lang of ["en-US", "zh-TW", "zh-CN", "ja"]) { const l = line(remembered(store()), undefined, [lang]); l.say("renewed"); assert.equal(l.text.textContent, TEXT[language([lang])].renewed); assert(l.one.hidden && l.all.hidden && l.more.hidden); }
});
await test("the disk is full when a new version brings its files, and the desktop of the version before lies there: that one goes, the page tries once more and says that the desktop is set up again", async () => {
	let gone = false; const parts = [{ sha256: "a1" }, { sha256: "b2" }], quota = () => new DOMException("The operation failed because it would cause the application to exceed its storage quota.", "QuotaExceededError"), key = (o = {}) => JSON.stringify([o.form ?? snap.FORMAT, o.build ?? "code", "Chrome/1.0", "k", `{"disks":[{"stamp":"a1"},{"stamp":"image 1"},{"stamp":"${o.disk ?? "b2"}"}]}`]);
	const go = async (kept, { error = quota, times = 1, query = "", folder = true, locked = false, ...o } = {}) => { let tries = 0; const did = [], said = [], have = async () => { if (tries++ < times) throw error(); }, inside = { getFileHandle: async () => { if (kept === null) throw notFound(); if (kept === "unknown") throw new DOMException("x", "NotReadableError"); return { getFile: async () => new Blob([kept]) }; } }, disk = { getDirectoryHandle: async () => { if (!folder) throw notFound(); return inside; }, removeEntry: async (n) => { if (!folder) throw notFound(); if (locked) throw new Error("locked"); did.push(`removed ${n}`); } }; const e = await visit({ query, parts, have, did, said, vm: guest(nothing), navigator: { storage: { getDirectory: async () => disk } }, ...o }).then(() => null, (x) => x.name); await nap(20); return [did.join(), tries, e, said.join()]; };
	for (const o of [{ disk: "b1" }, { build: "older code" }, { form: snap.FORMAT - 1 }]) assert.deepEqual(await go(JSON.stringify({ key: key(o) })), ["forgot", 2, null, "renewed"], JSON.stringify(o));
	const stays = ["", 1, "QuotaExceededError", ""]; assert.deepEqual(await go(JSON.stringify({ key: key() })), stays, "a desktop that these files can still start"); assert.deepEqual(await go(null, { folder: false }), stays, "there is none"); for (const kept of ["no record", "unknown"]) assert.deepEqual(await go(kept), stays, `the record cannot be read: ${kept}`); assert.deepEqual(await go(JSON.stringify({ key: key({ disk: "b1" }) }), { query: "&dev=1" }), stays, "the test mode");
	assert.deepEqual(await go(JSON.stringify({ key: key({ disk: "b1" }) }), { error: () => new TypeError("Failed to fetch") }), ["", 1, "TypeError", ""], "no connection is no full disk"); assert.deepEqual(await go(JSON.stringify({ key: key({ disk: "b1" }) }), { times: 2 }), ["forgot", 2, "QuotaExceededError", ""], "once, not for ever");
	assert.deepEqual(await go(JSON.stringify({ key: key({ disk: "b1" }) }), { forget: async () => { throw new Error("locked"); } }), stays, "it does not go: the disk is full, and that is what the visitor hears"); assert.deepEqual(await go(JSON.stringify({ key: key() }), { times: 0 }), ["", 1, null, "starting"]);
	assert.deepEqual(await go(null), ["removed gbos-snap", 2, null, "starting"], "a save that was cut off left its files and no record"); assert.deepEqual(await go(null, { locked: true }), stays, "and they do not go"); assert.deepEqual(await go(null, { times: 0 }), ["", 1, null, "starting"], "there is room");
	queues.set("gbos-snap", new Promise(nothing)); assert.deepEqual(await go(null), stays, "another tab writes it at this moment"); queues.delete("gbos-snap");
	const v = await visit({ query: "&image=own", own: { old: true }, parts, have: (() => { let n = 0; return async () => { if (!n++) throw quota(); }; })(), vm: guest(nothing), navigator: { storage: { getDirectory: async () => ({ getDirectoryHandle: async () => ({ getFileHandle: async () => { if (gone) throw notFound(); return { getFile: async () => new Blob([JSON.stringify({ key: key({ disk: "b1" }) })]) }; } }) }) } }, forget: async () => { gone = true; } }); await nap(20); assert.deepEqual(v.said, ["renewed", "renewed"], "also while the image is prepared, when that desktop has gone already");
});
await test("the policy of an image: a preparation that is cut off is made again on the next visit, once; one that has come to an end, well or badly, is not", async () => {
	const f = path.join(T, "prepare.mjs"); writeFileSync(f, stripTypeScriptTypes(readFileSync(path.join(WEB, "page/prepare.ts"), "utf8"))); const { policyDue, policyDisk, preparePolicy } = await import(f), P = Buffer.alloc(5000, 1); P.writeUInt32LE(0xf97cff8c);
	const machine = (policy) => async () => ({ exec: async (_box, [, ...files]) => ({ exitCode: 0, stdout: files.length === 3 ? `${"a".repeat(64)}\n`.repeat(3) : new Uint8Array(policy) }), stop: async () => {} }), due = async (n, ...a) => { const said = []; for (let i = 0; i < n; i++) said.push(await policyDue(...a)); return said; };
	root = new Dir(); assert.deepEqual([await policyDue("a", true), await policyDisk("a"), ...(await due(3, "a"))], [true, null, true, false, false], "cut off, twice"); assert.deepEqual(await due(3, "b"), [true, true, false], "other disks count for themselves");
	root = new Dir(); assert.equal(await policyDue("a"), true, "closed before the preparation began"); const made = await preparePolicy(machine(P), "a"), disk = await policyDisk("a"); assert.equal(made.bytes, 5000); assert.equal(disk.stamp, made.sha256); assert.equal(root.kids.get("gbos-prep").kids.get(disk.path.split("/")[1]).data.length, 12288); assert.deepEqual(await due(2, "a"), [false, false], "it is there");
	assert.equal(await policyDisk("b"), null, "made for other disks"); assert.equal(await policyDue("b"), true); assert.equal(await policyDisk("b"), null); assert.equal(await policyDue("b"), true, "cut off"); await assert.rejects(preparePolicy(machine(P.subarray(0, 9)), "b"), /did not arrive/); assert.deepEqual(await due(2, "b"), [false, false]);
	assert.equal(await policyDue("c"), true); await assert.rejects(preparePolicy(machine(P.subarray(0, 9)), "c"), /did not arrive/); assert.deepEqual([await policyDisk("c"), ...(await due(2, "c")), await policyDue("c", true)], [null, false, false, true], "failed: not again, unless the image is brought again");
	root = { getDirectoryHandle: async () => { throw new Error("no room"); } }; assert.deepEqual([await policyDue("a", true), await policyDisk("a")], [false, null]); root = new Dir();
});
await test("a second tab that is opened while the image is prepared waits for that and does not do it again; it says why it waits, and a visit after it waits for nobody", async () => {
	let done; const prep = { made: false, tries: 0, runs: 0, takes: new Promise((r) => (done = r)) }, says = [], tab = (o) => visit({ query: "&image=own", own: {}, prep, vm: guest(nothing), ...o }), a = tab(), b = tab({ said: says }); await nap(500); assert.deepEqual([prep.runs, prep.tries, says], [1, 1, ["starting"]], "the second tab"); done(); const both = await Promise.all([a, b]);
	assert.deepEqual([prep.runs, prep.tries], [1, 1]); for (const { options } of both) assert.equal(options.disks.at(-1).stamp, "policy"); await nap(20); assert.deepEqual(both[0].said, ["starting", "starting"]);
	const third = { made: false, tries: 0, runs: 0 }, hears = []; let end; queues.set("gbos-prep", new Promise((r) => (end = r))); const waits = tab({ prep: third, said: hears, edit: put('("other"), 120000)', '("other"), 600)') }); await nap(450); const early = hears.join(); await nap(400); const late = hears.join(); end(); const on = await waits; assert.deepEqual([early, late], ["starting", "starting,other"], "the tab before it stands still"); await nap(700); assert.equal(on.options.disks.at(-1).stamp, "policy"); assert.deepEqual([third.runs, hears], [1, ["starting", "other", "starting", "starting"]], "that tab was closed: this one goes on by itself"); { const p = { made: false, tries: 0, runs: 0 }, s = []; queues.set("gbos-prep", nap(400)); await tab({ prep: p, said: s, edit: put('("other"), 120000)', '("other"), 600)') }); await nap(500); assert(!s.includes("other"), "it was this one's turn in time"); }
	queues.set("gbos-prep", new Promise(nothing)); const later = await tab(); assert.equal(later.options.disks.at(-1).stamp, "policy", "it is there already"); queues.clear(); const brought = { made: true, tries: 2, runs: 0 }; await tab({ own: { fresh: true }, prep: brought }); assert.equal(brought.runs, 1, "an image that was just brought gets its own, whatever is there");
});
await test("the first start asks the guest for its windows, goes on when the unlock line is lost, and tries again when the machine cannot stop at this moment", async () => {
	const whole = "Taskbar:HAS_DRAWN NexusLauncherActivity:HAS_DRAWN ImageWallpaper:HAS_DRAWN | 1920x1920", saves = [], g = guest((w) => (w === "desk" ? (g.asked.length < 2 ? "Taskbar:HAS_DRAWN | -1x-1" : whole) : w === "load" ? "cpu  10 1 5 100 20 0 1 0 0 0" : undefined));
	const v = await visit({ vm: g, edit: (s) => put("setTimeout(r, 3000)", "setTimeout(r, 5)")(put(">= 45000)", ">= 500)")(s)), save: async (_vm, key, o) => { saves.push([key, o.replace, o.look]); if (saves.length === 1) throw new Error("snapshot: errno 16, kswapd0[31]:D did not park"); return { bytes: 1 }; } });
	await nap(100); g.log("init: starting service 'x'..."); g.log("unkwatch: home screen"); await nap(200); assert.deepEqual(g.asked, [], "it did not wait for the unlock"); await nap(3600); assert.deepEqual(g.asked, ["desk", "desk", "desk", "load"]); assert.deepEqual(saves, [[v.key, true, "a picture"], [v.key, true, "a picture"]]); assert.deepEqual(v.said, ["starting", "saved", "saved"]); assert.deepEqual(v.did, [[17, 137]], "busy and all of the time so far");
	const quick = guest(nothing); await visit({ vm: quick }); quick.log("unkwatch: home screen"); quick.log("ssm_user_unlocked: 10"); await nap(300); assert.deepEqual(quick.asked, ["desk"], "any of the three lines will do");
});
await test("the kernel is compiled from its address, in a worker that stays: only so does the browser keep the compiled code; what goes wrong there is said", async () => {
	const { options, did } = await visit(); assert.equal(await options.kernel, "the kernel"); await nap(20); assert(!did.includes("ended a worker"), "the worker was ended before the browser had stored the code");
	const said = [], source = stripTypeScriptTypes(readFileSync(path.join(WEB, "page/kernel-worker.ts"), "utf8")), run = async (compileStreaming) => { const scope = {}; new Function("scope", "postMessage", "fetch", "WebAssembly", `with (scope) { ${source} }`)(Object.assign(scope, { onmessage: null }), (m) => said.push(m), (u) => `the answer from ${u}`, { compileStreaming }); await scope.onmessage({ data: { url: "u" } }); };
	await run(async (r) => `compiled ${r}`); await run(async () => { throw new Error("bad code"); }); assert.deepEqual(said, [{ module: "compiled the answer from u" }, { error: "bad code" }]);
});
await test("without a stamp of any one file no saved machine is looked for", async () => { for (const without of ["/kernel.wasm", "/virgl/virgl.wasm", "/disk/2"]) assert.equal((await visit({ without })).key, null, without); });
/** One visit whose machine writes `lines` and then ends (`ends`), or stands still, and may write a line `later`: where the page goes, what it says at last, and its address. */
async function starts({ lines = [], ends = true, later = null, ...o }) {
	let end; const went = Object.assign([], { waits: 0 }), says = (l) => v.options.onOutput(new TextEncoder().encode(`${l}\n`)), vm = { born: nothing, write: nothing, frame: nothing, exited: new Promise((r) => (end = r)) };
	const v = await visit({ vm, went, still: !ends, edit: (s) => s.replaceAll("setTimeout(r, 200)", "setTimeout(r, 1)"), ...o }); await nap(5); lines.forEach(says); if (ends) end({ code: 0 }); await nap(60); if (later) { [later].flat().forEach(says); await nap(10); }
	return { times: went.map((p) => p.get("times")), why: went[0]?.get("why"), said: v.said.at(-1), all: v.said.join(), typing: v.typing.hidden === false, takes: v.keys[0]?.ready() ?? false, waits: went.waits, left: v.address.searchParams.get("why") };
}
const HOME = "unkwatch: home screen", INIT = "Run /init as init process";
await test("Android that ends while it starts is started again by the page itself, twice at most; then the page says so, whether a desktop is kept or not", async () => {
	for (const stop of [null, "off", "broken", "slowdisk"]) {
		const a = await starts({ stop, lines: [INIT] }); assert.deepEqual(a.times, ["1"], String(stop)); assert.match(a.why, /ended after \w+/); assert.notEqual(a.said, "dead");
		assert.deepEqual((await starts({ stop, lines: [INIT], query: "&why=x&times=1" })).times, ["2"], String(stop));
		const c = await starts({ stop, lines: [INIT], query: "&why=x&times=2" }); assert.deepEqual([c.times, c.said, c.left], [[], "dead", null], `${stop}: a third time`);
	}
});
await test("a start that stands still for three minutes is started again once, then the page says so, and takes it back if Android comes after all", async () => {
	for (const [stop, waits] of [[null, 180000], ["off", 180000], ["broken", 180000]]) {
		const a = await starts({ stop, ends: false }); assert.deepEqual([a.times, a.waits], [["1"], waits], String(stop)); assert.match(a.why, /stopped after/); const b = await starts({ stop, ends: false, query: "&why=x&times=1" }); assert.deepEqual([b.times, b.said, b.left], [[], "dead", null], String(stop));
	}
	assert.equal((await starts({ stop: "off", ends: false, query: "&why=x&times=1", later: [HOME] })).said, "off", "it came after all"); assert.equal((await starts({ ends: false, query: "&why=x&times=1", later: [HOME, "ssm_user_unlocked: 10"] })).said, "anew", "the first start goes on");
	assert.deepEqual((await starts({ ends: false, query: "&why=x&times=1", later: ["init: starting service 'x'..."] })).said, "dead", "a line is not a desktop");
});
await test("a machine that ends after the unlock and before its desktop is saved is started again too, twice at most, and nobody waits for its picture", async () => {
	const whole = "Taskbar:HAS_DRAWN NexusLauncherActivity:HAS_DRAWN ImageWallpaper:HAS_DRAWN | 1920x1920"; let end; const vm = guest((w) => (w === "desk" ? whole : undefined), new Promise((r) => (end = r))), saving = await visit({ vm, query: "&why=x&times=2", save: async () => { end({ code: 0 }); await new Promise(() => {}); } });
	vm.log(HOME); vm.log("ssm_user_unlocked: 10"); await nap(700); assert.deepEqual([saving.did, saving.said], [[], ["anew", "dead"]], "it ended while it was saved");
	const lines = [INIT, HOME, "ssm_user_unlocked: 10"]; for (const [query, times, said] of [["", ["1"], "starting"], ["&why=x&times=1", ["2"], "anew"], ["&why=x&times=2", [], "dead"]]) { const a = await starts({ lines, query, still: false }); assert.deepEqual([a.times, a.said], [times, said], query); }
});
await test("a page that starts the machine again says so, and not that this is the first start; a visitor who keeps no desktop reads that again when it is up", async () => {
	for (const own of [null, { old: true }]) { const v = await visit({ query: `&why=it+ended&times=1${own ? "&image=own" : ""}`, own, vm: guest(nothing) }); await nap(20); assert.deepEqual(v.said, own ? ["anew", "anew"] : ["anew"], own ? "the policy is made first" : ""); }
	const o = { stop: "off", ends: false, still: false, query: "&why=x&times=1" }; assert.equal((await starts({ ...o, lines: [INIT] })).all, "anew"); assert.equal((await starts({ ...o, lines: [INIT, HOME] })).all, "anew,off"); assert.equal((await starts({ ...o, query: "", lines: [INIT, HOME] })).all, "off");
	for (const w of Object.values(TEXT)) { assert.match(w.anew, /1〜3|1 到 3|one to three/); assert(!/still in this|還在這個|还在这个|残っている|only when it is done|點擊不會|点击不会|まで反映されません/.test(w.anew), "neither is true for everybody who reads it"); assert(!w.anew.includes(w.starting.slice(0, 5)), w.anew); }
});
// 4
await test("nobody is told to click and type when the machine is gone: not after the last start that failed, and not when it ends later", async () => {
	for (const stop of [null, "off"]) { const a = await starts({ stop, lines: [INIT], query: "&why=x&times=2" }); assert.deepEqual([a.said, a.typing, a.takes], ["dead", false, false], String(stop)); }
	const up = { stop: "off", still: false, lines: [INIT, HOME] }, lives = await starts({ ...up, ends: false }), ended = await starts(up); assert.deepEqual([lives.typing, lives.takes], [true, true]); assert.deepEqual([ended.typing, ended.takes], [false, false], "it ended behind a finished desktop");
});
await test("Android that starts its screen and its zygote a second time by itself is left alone", async () => {
	const again = ["starting service 'surfaceflinger'", "starting service 'zygote'", "Service 'surfaceflinger' (pid 201) received signal 6", "Service 'zygote' (pid 202) received signal 9", "starting service 'surfaceflinger'", "starting service 'zygote'"].map((l) => `init: ${l}...`);
	for (const stop of [null, "off"]) { const a = await starts({ stop, ends: false, still: false, lines: [INIT, ...again] }); assert.deepEqual([a.times, a.said === "dead"], [[], false], String(stop)); }
});
await test("a machine that ends after its home screen, or in a measurement, is not started again; a start that came up leaves no count in the address", async () => {
	for (const o of [{ stop: "off", lines: [INIT, HOME] }, { snap: "0", lines: [INIT] }]) { const a = await starts(o); assert.deepEqual([a.times, a.said === "dead"], [[], false], JSON.stringify(o)); }
	const up = await starts({ stop: "off", lines: [INIT, HOME], ends: false, still: false, query: "&why=x&times=1" }); assert.deepEqual([up.left, up.said], [null, "off"]);
});
rmSync(T, { recursive: true, force: true });
console.log(`web/page tests: ${pass} passed, ${fail} failed`); process.exit(fail ? 1 : 0);
