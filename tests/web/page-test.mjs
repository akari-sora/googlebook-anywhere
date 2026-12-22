// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// page-test.mjs: web/page without a browser.
//  1. serve.mjs: only 127.0.0.1 listens, only the page's own address is answered, nothing outside its directories is served.
//  2. import-worker.ts, in Node with an in-memory stand-in for the browser's private storage, on a small made-up disk (GPT,
//     "super" partition, logical-partition metadata), raw and in a zip: the partitions come out byte for byte; a damaged,
//     cut, foreign or malicious file is refused and leaves no image behind.
//  3. save-bar.ts and snap.ts: the save button's states and languages, and what a save that fails leaves behind.
//   node tests/web/page-test.mjs        GBOS_WEB_DIR: another web/ to test (tests/web/mutate.py)
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { createHash } from "node:crypto";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import http from "node:http";
import { stripTypeScriptTypes } from "node:module";
import net from "node:net";
import os from "node:os";
import path from "node:path";
import { deflateRawSync } from "node:zlib";
const WEB = process.env.GBOS_WEB_DIR ?? path.join(import.meta.dirname, "../../web"), T = mkdtempSync(path.join(os.tmpdir(), "gbos-page-test-"));
let pass = 0, fail = 0;
async function test(name, f) { try { await f(); pass++; console.log(`PASS ${name}`); } catch (e) { fail++; console.log(`FAIL ${name}: ${String(e?.message ?? e).split("\n").slice(0, 3).join(" ")}`); } }
const sha = (b) => createHash("sha256").update(b).digest();

// --- 1. the server
for (const d of ["sdk/js", "virgl"]) mkdirSync(path.join(T, d), { recursive: true });
writeFileSync(path.join(T, "sdk/js/a.ts"), "export const a: number = 1;"); writeFileSync(path.join(T, "secret.txt"), "SECRET"); writeFileSync(path.join(T, "sdk/secret.txt"), "SECRET");
writeFileSync(path.join(T, "disk"), "0123456789"); writeFileSync(path.join(T, "kernel.wasm"), "kernel"); writeFileSync(path.join(T, "virgl/virgl.mjs"), "gl");
const port = await new Promise((r) => { const s = net.createServer().listen(0, "127.0.0.1", () => { const p = s.address().port; s.close(() => r(p)); }); });
const server = spawn(process.execPath, [path.join(WEB, "page/serve.mjs"), "--port", String(port), "--sdk", path.join(T, "sdk"), "--virgl", path.join(T, "virgl"), "--kernel", path.join(T, "kernel.wasm"), "--disks", path.join(T, "disk")], { stdio: ["ignore", "pipe", "ignore"] });
const answers = (host) => new Promise((r) => { const s = net.connect({ port, host }); s.setTimeout(2000); s.on("connect", () => { s.destroy(); r(true); }); for (const e of ["error", "timeout"]) s.on(e, () => { s.destroy(); r(false); }); });
for (let i = 0; i < 100 && !(await answers("127.0.0.1")); i++) await new Promise((r) => setTimeout(r, 50));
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
	await test("nothing outside the served directories", async () => {
		for (const p of ["/sdk/js/../secret.txt", "/sdk/js/..%2fsecret.txt", "/sdk/js/..%2f..%2fsecret.txt", "/sdk/js/%2e%2e%2fsecret.txt", "/virgl/..%2fsecret.txt", "/../secret.txt", "/..%2fsecret.txt", "/disk/1", "/disk/-1", "/serve.mjs", "/kernel/x.wasm"]) {
			const r = await ask(p); assert(!r.text.includes("SECRET"), p); assert.equal(r.code, 404, p);
		}
	});
	await test("the page is isolated, and disks answer ranges", async () => {
		const r = await ask("/"); assert.equal(r.code, 200); assert.equal(r.headers["cross-origin-opener-policy"], "same-origin"); assert.equal(r.headers["cross-origin-embedder-policy"], "require-corp"); assert.equal(r.headers["access-control-allow-origin"], undefined);
		const d = await ask("/disk/0", { range: "bytes=2-4" }); assert.equal(d.code, 206); assert.equal(d.text, "234"); assert.equal((await ask("/sdk/js/a.ts")).text, "export const a         = 1;");
	});
} finally { server.kill(); }

// --- 2. the import. The storage: directories and files in memory, with the calls the worker uses.
const notFound = () => Object.assign(new Error("not found"), { name: "NotFoundError" });
class Dir {
	kids = new Map();
	async getDirectoryHandle(n, { create } = {}) { if (!this.kids.has(n)) { if (!create) throw notFound(); this.kids.set(n, new Dir()); } return this.kids.get(n); }
	async getFileHandle(n, { create } = {}) { if (!this.kids.has(n)) { if (!create) throw notFound(); this.kids.set(n, { data: Buffer.alloc(0) }); } const f = this.kids.get(n); return { createSyncAccessHandle: async () => ({ truncate(k) { const b = Buffer.alloc(k); f.data.copy(b); f.data = b; }, write(b, { at = 0 } = {}) { if (at + b.length > f.data.length) this.truncate(at + b.length); Buffer.from(b.buffer, b.byteOffset, b.length).copy(f.data, at); return b.length; }, read(b, { at = 0 } = {}) { return f.data.copy(b, 0, at); }, flush() {}, close() {} }) }; }
	async removeEntry(n) { if (!this.kids.delete(n)) throw notFound(); }
}
let root = new Dir(), told; Object.defineProperty(globalThis, "navigator", { value: { storage: { getDirectory: async () => root } }, configurable: true });
globalThis.self = { postMessage: (m) => { if (m.progress === undefined) told(m); } };
const mod = path.join(T, "import-worker.mjs"); writeFileSync(mod, stripTypeScriptTypes(readFileSync(path.join(WEB, "page/import-worker.ts"), "utf8"))); await import(mod);
const bring = (bytes, want = ["system_a", "product_a"], also) => new Promise((r) => { told = r; self.onmessage({ data: { file: new File([bytes], "recovery"), want, also } }); });

/** A disk: GPT with "other" and "super"; in super system_a in two pieces with a hole, longer than a chunk, product_a, and system_b. */
const SECTOR = 512, MiB = 1 << 20, noise = (n, seed) => { const b = Buffer.alloc(n); let x = seed; for (let i = 0; i < n; i += 4) { x = (Math.imul(x, 1664525) + 1013904223) >>> 0; b.writeUInt32LE(x, i); } return b; };
const sys = Buffer.concat([noise(5 * MiB, 1), Buffer.alloc(MiB), noise(64 * 1024, 2)]), prod = noise(300 * 1024, 3), SUPER = MiB, END = 16 * MiB;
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
function disk({ damage = () => {}, extent = {}, label = "super", other = codeB } = {}) {
	const d = Buffer.alloc(20 * MiB), s = d.subarray(SUPER, END);
	const gpt = d.subarray(SECTOR); gpt.write("EFI PART"); gpt.writeBigUInt64LE(2n, 72); gpt.writeUInt32LE(8, 80); gpt.writeUInt32LE(128, 84);
	for (const [i, n, a, b] of [[0, "other", 100, 200], [1, label, SUPER / SECTOR, END / SECTOR - 1]]) { const e = d.subarray(2 * SECTOR + i * 128); e.fill(1, 0, 16); e.writeBigUInt64LE(BigInt(a), 32); e.writeBigUInt64LE(BigInt(b), 40); e.write(n, 56, "utf16le"); }
	// pieces: [sectors, type (0 data, 1 zeros), first sector in super]; product lies before system on the disk
	const A = 2 * MiB / SECTOR, B = 3 * MiB / SECTOR, C = 9 * MiB / SECTOR, D = 10 * MiB / SECTOR; other.copy(s, D * SECTOR); prod.copy(s, A * SECTOR); sys.copy(s, B * SECTOR, 0, 5 * MiB); sys.copy(s, C * SECTOR, 6 * MiB);
	const pieces = [[5 * MiB / SECTOR, 0, B], [MiB / SECTOR, 1, 0], [128, 0, C], [prod.length / SECTOR, 0, A], [other.length / SECTOR, 0, D]], t = Buffer.alloc(4 * 52 + pieces.length * 24);
	if (extent.sectors) pieces[3][0] = extent.sectors; if (extent.first) pieces[3][2] = extent.first;
	for (const [i, [n, first, count]] of [["system_a", 0, 3], ["product_a", 3, 1], ["vendor_a", 0, 0], ["system_b", 4, 1]].entries()) { t.write(n, i * 52); t.writeUInt32LE(first, i * 52 + 40); t.writeUInt32LE(count, i * 52 + 44); }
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
	assert(kept().get("system_b.img").data.equals(want), "system_b differs"); assert.equal(b.stamp, stamp(image)); assert.deepEqual([...kept().keys()].sort(), ["image.json", "product_a.img", "system_a.img", "system_b.img"]);
});
const slim = Buffer.from(codeB); slim.fill(0, MODEL, MODEL + MiB); const strange = Buffer.from(codeB); strange[1024 + 80] = 4;
await besides("the apps' code comes along without the models beside it", codeB, slim);
await besides("all of it is kept when its file system has a feature the page does not know", strange, strange);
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

// --- 3. saving
const page = async (name, edit = (s) => s) => { const f = path.join(T, `${name}.mjs`); writeFileSync(f, edit(stripTypeScriptTypes(readFileSync(path.join(WEB, `page/${name}.ts`), "utf8")))); return import(f); };
const { TEXT, language, saveBar } = await page("save-bar");
await test("the save button has the same texts in all four languages, each with its gaps", () => {
	assert.deepEqual(Object.keys(TEXT).sort(), ["en", "ja", "zh-CN", "zh-TW"]);
	for (const [l, w] of Object.entries(TEXT)) { assert.deepEqual(Object.keys(w), Object.keys(TEXT.en), l); for (const v of Object.values(w)) assert(v.trim(), l); assert(w.saved.includes("{size}") && w.failed.includes("{why}"), l); }
	for (const k of Object.keys(TEXT.en)) assert.equal(new Set(Object.values(TEXT).map((w) => w[k])).size, 4, `${k} is not translated`);
});
await test("it takes the first of the visitor's languages that it has", () => {
	for (const [want, got] of [[["zh-TW"], "zh-TW"], [["zh-Hant-HK"], "zh-TW"], [["zh-HK", "en"], "zh-TW"], [["zh-CN"], "zh-CN"], [["zh"], "zh-CN"], [["zh-Hans-SG"], "zh-CN"], [["ja-JP", "en"], "ja"], [["de-DE", "ja"], "ja"], [["en-GB", "ja"], "en"], [["fr"], "en"], [[], "en"]]) assert.equal(language(want), got, want.join());
});
const node = () => ({ hidden: true, textContent: "", dataset: {}, attrs: {}, setAttribute(k, v) { this.attrs[k] = v; }, addEventListener(k, f) { this[k] = f; } });
const bar = (save) => { const b = { box: node(), button: node(), said: node() }; b.shown = saveBar(b.box, b.button, b.said, save, ["en"]); return b; };
await test("the button: hidden until there is a desktop, one save at a time, then the size", async () => {
	let end, saves = 0; const b = bar(() => { saves++; return new Promise((r) => { end = r; }); });
	assert(b.box.hidden); assert.equal(b.button.textContent, "Save this desktop"); b.shown.show(true); assert(!b.box.hidden);
	const p = b.button.click(); assert.equal(b.box.dataset.state, "saving"); assert.equal(b.button.attrs["aria-disabled"], "true"); assert.match(b.said.textContent, /^Saving/);
	void b.button.click(); assert.equal(saves, 1, "a second press started a second save"); end(2_449_000_000); await p;
	assert.equal(b.box.dataset.state, "saved"); assert.match(b.said.textContent, /^Saved, 2\.4 GB\./); assert.equal(b.button.attrs["aria-disabled"], "false"); void b.button.click(); assert.equal(saves, 2); b.shown.show(false); assert(b.box.hidden);
});
await test("the button says that a save failed, and why", async () => {
	for (const [e, want] of [[Object.assign(new Error("x"), { name: "NotStillError" }), /^Not saved: the picture kept moving/], [Object.assign(new Error("x"), { name: "QuotaExceededError" }), /no more room on this disk/], [new Error("the browser has no more room for the saved machine"), /no more room on this disk/], [new Error("$& else"), /^Not saved: \$& else$/]]) {
		const b = bar(() => Promise.reject(e)); await b.button.click(); assert.equal(b.box.dataset.state, "failed"); assert.match(b.said.textContent, want); assert.equal(b.button.attrs["aria-disabled"], "false");
	}
});
const snap = await page("snap", (s) => s.replace(/^import .*snapshot-pieces.*$/m, "const encodeHead = () => new Uint8Array(1), decodeHead = null;"));
globalThis.location = { href: "http://x/" }; globalThis.Worker = class { postMessage() { queueMicrotask(() => this.onmessage({ data: { error: "the browser has no more room for the saved machine" } })); } terminate() {} };
await test("a save that finds no room leaves nothing behind", async () => {
	root = new Dir(); const vm = { snapshot: (o) => o.commit({ memory: new Uint8Array(4096) }) }; await assert.rejects(snap.save(vm, "k"), /no more room/); assert(!root.kids.has("gbos-snap"), "part of a machine was left");
});
await test("a picture that never stands still is not saved, and the earlier save stays", async () => {
	root = new Dir(); root.kids.set("gbos-snap", new Dir()); let n = 0; const vm = { gl: { gpu: { stats: { get commands() { return n++; } } } }, snapshot: () => assert.fail("it was saved") };
	await assert.rejects(snap.save(vm, "k", { most: 900 }), { name: "NotStillError" }); assert(root.kids.has("gbos-snap"));
});
rmSync(T, { recursive: true, force: true });
console.log(`web/page tests: ${pass} passed, ${fail} failed`); process.exit(fail ? 1 : 0);
