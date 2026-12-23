// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// page-test.mjs: web/page without a browser.
//  1. serve.mjs: only 127.0.0.1 listens, only the page's own address is answered, nothing outside its directories is served.
//  2. import-worker.ts, in Node with an in-memory stand-in for the browser's private storage, on a small made-up disk (GPT,
//     "super" partition, logical-partition metadata), raw and in a zip: the partitions come out byte for byte; a damaged,
//     cut, foreign or malicious file is refused and leaves no image behind.
//  3. first-start.ts and snap.ts: the choice, the line under the picture and its buttons in every language, when no desktop is
//     kept any more, and what a save that fails leaves behind.
//   node tests/web/page-test.mjs        GBOS_WEB_DIR: another web/ to test (tests/web/mutate.py)
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { createHash } from "node:crypto";
import { appendFileSync, cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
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
// none.mjs: the SDK has such links, to files of its own build that are not here.
for (const d of ["sdk/js", "virgl"]) mkdirSync(path.join(T, d), { recursive: true });
writeFileSync(path.join(T, "sdk/js/a.ts"), "export const a: number = 1;"); symlinkSync("../vendor/build/none.mjs", path.join(T, "sdk/js/none.mjs")); writeFileSync(path.join(T, "secret.txt"), "SECRET"); writeFileSync(path.join(T, "sdk/secret.txt"), "SECRET");
writeFileSync(path.join(T, "disk"), "0123456789"); writeFileSync(path.join(T, "kernel.wasm"), "kernel"); writeFileSync(path.join(T, "virgl/virgl.mjs"), "gl");
/** The server of the page in `page`, on a free port. Another program may take the port first (mutate.py runs this file four times at once): only the server's own line says that it listens. */
async function serve(page) {
	for (let left = 5; ; left--) {
		const port = await new Promise((r) => { const s = net.createServer().listen(0, "127.0.0.1", () => { const p = s.address().port; s.close(() => r(p)); }); });
		const server = spawn(process.execPath, [path.join(page, "serve.mjs"), "--port", String(port), "--sdk", path.join(T, "sdk"), "--virgl", path.join(T, "virgl"), "--kernel", path.join(T, "kernel.wasm"), "--disks", path.join(T, "disk")], { stdio: ["ignore", "pipe", "ignore"] });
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
	await test("nothing outside the served directories", async () => {
		for (const p of ["/sdk/js/../secret.txt", "/sdk/js/..%2fsecret.txt", "/sdk/js/..%2f..%2fsecret.txt", "/sdk/js/%2e%2e%2fsecret.txt", "/virgl/..%2fsecret.txt", "/../secret.txt", "/..%2fsecret.txt", "/disk/1", "/disk/-1", "/serve.mjs", "/kernel/x.wasm"]) {
			const r = await ask(p); assert(!r.text.includes("SECRET"), p); assert.equal(r.code, 404, p);
		}
	});
	await test("the page is isolated, and disks answer ranges", async () => {
		const r = await ask("/"); assert.equal(r.code, 200); assert.equal(r.headers["cross-origin-opener-policy"], "same-origin"); assert.equal(r.headers["cross-origin-embedder-policy"], "require-corp"); assert.equal(r.headers["access-control-allow-origin"], undefined);
		const d = await ask("/disk/0", { range: "bytes=2-4" }); assert.equal(d.code, 206); assert.equal(d.text, "234"); assert.equal((await ask("/sdk/js/a.ts")).text, "export const a         = 1;");
	});
	await test("the hash of the page's own code changes with the page and with the SDK, and with nothing else", async () => {
		const page = path.join(T, "page"), js = path.join(T, "sdk/js/a.ts"), was = readFileSync(js); cpSync(path.join(WEB, "page"), page, { recursive: true });
		const build = async () => { const { port, server } = await serve(page); try { return (await (await fetch(`http://127.0.0.1:${port}/config.json`)).json()).build; } finally { server.kill(); } }; // a new server each time: it reads its code once
		const first = await build(); assert.match(first, /^[0-9a-f]{64}$/); assert.equal(await build(), first); writeFileSync(path.join(page, "a.txt"), "x"); assert.equal(await build(), first);
		writeFileSync(js, "export const a: number = 2;"); const second = await build(); assert.notEqual(second, first, "another SDK"); writeFileSync(js, was); appendFileSync(path.join(page, "gbos.ts"), "\n"); assert(![first, second].includes(await build()), "another page");
	});
} finally { server.kill(); }

// --- 2. the import. The storage: directories and files in memory, with the calls the worker uses.
const notFound = () => Object.assign(new Error("not found"), { name: "NotFoundError" });
class Dir {
	kids = new Map();
	async getDirectoryHandle(n, { create } = {}) { if (!this.kids.has(n)) { if (!create) throw notFound(); this.kids.set(n, new Dir()); } return this.kids.get(n); }
	async getFileHandle(n, { create } = {}) { if (!this.kids.has(n)) { if (!create) throw notFound(); this.kids.set(n, { data: Buffer.alloc(0) }); } const f = this.kids.get(n); return { createSyncAccessHandle: async () => ({ truncate(k) { const b = Buffer.alloc(k); f.data.copy(b); f.data = b; }, write(b, { at = 0 } = {}) { if (at + b.length > f.data.length) this.truncate(at + b.length); Buffer.from(b.buffer, b.byteOffset, b.length).copy(f.data, at); return b.length; }, read(b, { at = 0 } = {}) { return f.data.copy(b, 0, at); }, getSize: () => f.data.length, flush() {}, close() {} }) }; }
	async removeEntry(n) { if (!this.kids.delete(n)) throw notFound(); }
}
let root = new Dir(), told; Object.defineProperty(globalThis, "navigator", { value: { storage: { getDirectory: async () => root }, locks: { request: (_n, _o, f) => f() } }, configurable: true });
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
const { TEXT, WINDOWS, complete, desktop, firstStart, language, remembered, resting, settled } = await page("first-start");
await test("the first start has the same texts in all four languages, each with its gap", () => {
	assert.deepEqual(Object.keys(TEXT).sort(), ["en", "ja", "zh-CN", "zh-TW"]);
	for (const [l, w] of Object.entries(TEXT)) { assert.deepEqual(Object.keys(w), Object.keys(TEXT.en), l); for (const v of Object.values(w)) assert(v.trim(), l); assert(w.failed.includes("{why}"), l); for (const k of ["before", "without"]) assert(w[k].includes("8 GB"), l); assert(w.before.includes("11 GB") && w.before.includes("0.3") && !w.without.includes("11 GB"), l); }
	for (const k of Object.keys(TEXT.en)) assert.equal(new Set(Object.values(TEXT).map((w) => w[k])).size, 4, `${k} is not translated`);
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
});
await test("a disk that was too slow once is not waited for again, until \"try again\"", () => {
	const s = store(); remembered(s).tooSlow(); assert.equal(remembered(s).stop, "slowdisk"); remembered(s).again(); assert.equal(remembered(s).stop, null);
	remembered(s).tooSlow(); remembered(s).choose(false); remembered(s).fresh(); assert.equal(remembered(s).stop, "off", "the choice goes with the image"); remembered(s).choose(true); assert.equal(remembered(s).stop, null);
});
const node = (kids = {}) => ({ hidden: true, textContent: "", dataset: {}, checked: false, addEventListener(k, f) { this[k] = f; }, querySelector: (q) => kids[q], querySelectorAll: (q) => kids[q] });
const line = (mind, forget = async () => {}) => {
	const did = [], ask = node(), b = [node(), node(), node()], box = node({ span: node(), button: b }), choice = node({ span: node(), input: node(), p: node() });
	return { did, one: b[0], all: b[1], more: b[2], text: box.querySelector("span"), tick: choice.querySelector("input"), needs: choice.querySelector("p"), box, ask, say: firstStart(box, ask, choice, mind, forget, () => did.push("drop"), () => did.push("restart"), ["en"]) };
};
await test("the choice is ticked at first, says what it needs, and is remembered", () => {
	const s = store(), l = line(remembered(s)); assert.equal(l.ask.textContent, TEXT.en.file); assert.equal(l.tick.checked, true); assert.equal(l.needs.textContent, TEXT.en.before); l.tick.checked = false; l.tick.change(); assert.equal(l.needs.textContent, TEXT.en.without); assert.equal(remembered(s).stop, "off");
	const l2 = line(remembered(s)); assert.equal(l2.tick.checked, false); assert.equal(l2.needs.textContent, TEXT.en.without);
});
await test("the line under the picture shows the buttons that fit", () => {
	const l = line(remembered(store())), shown = () => [l.one, l.all, l.more].map((b) => (b.hidden ? "-" : b.textContent)).join(" | "), del = TEXT.en.forget, all = TEXT.en.drop;
	for (const [state, want] of [["starting", "- | - | -"], ["saved", `${del} | ${all} | -`], ["restored", `${del} | ${all} | -`], ["failed", `- | ${all} | -`], ["off", `- | ${all} | ${TEXT.en.again}`], ["broken", `- | ${all} | ${TEXT.en.retry}`], ["slowdisk", `- | ${all} | ${TEXT.en.retry}`], ["forgotten", `- | ${all} | ${TEXT.en.again}`], ["dropped", "- | - | -"], ["lost", "- | - | -"], ["busy", `- | ${all} | -`]]) {
		l.say(state, new Error("x")); assert.equal(l.box.hidden, false); assert.equal(l.box.dataset.state, state); assert.equal(shown(), want, state); assert(l.text.textContent.length > 20);
	}
});
await test("the line says why the desktop was not saved", () => {
	for (const [e, want] of [[Object.assign(new Error("x"), { name: "SaveTooSlowError" }), /took longer than two minutes/], [Object.assign(new Error("x"), { name: "QuotaExceededError" }), /no more room on this disk/], [new Error("the browser has no more room for the saved machine"), /no more room on this disk/], [new Error("$& else"), /could not be saved: \$& else\. The next/]]) { const l = line(remembered(store())); l.say("failed", e); assert.match(l.text.textContent, want); }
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
async function settles(plan, hiddenUntil = 0, there = 0, seen = {}, pace = 1) {
	const real = { performance: globalThis.performance, setTimeout: globalThis.setTimeout, document: globalThis.document }; let clock = 0; const shown = () => { let q = 0; for (const [ms, v] of plan) if (ms <= clock) q = v; return q; };
	const x = { drawImage() {}, getImageData: (_x, _y, w, h) => ({ data: Uint8Array.from({ length: 4 * w * h }, (_, i) => (i < 4 * 40 ? clock & 255 : 32 * shown())) }) }; // the first 40 of 5184 points never rest: a spinner
	Object.defineProperty(globalThis, "performance", { value: { now: () => clock }, configurable: true, writable: true }); globalThis.setTimeout = (f, ms) => { clock += ms; queueMicrotask(f); }; globalThis.document = { createElement: () => ({ getContext: () => x }), get hidden() { return clock < hiddenUntil; } };
	try { return [await settled({}, desktop(async () => { seen.asked = (seen.asked ?? 0) + 1; return clock >= there; }, 300000), pace).catch((e) => { seen.at = clock; return e.name; }), clock]; } finally { Object.assign(globalThis, real); }
}
await test("a loading ring is not a desktop: no rest counts before the guest has drawn all of it", async () => {
	const seen = {}; assert.deepEqual(await settles([[0, 1]], 0, Infinity, seen), ["NoDesktopError", seen.at], "a ring that turns for ever was called a desktop"); assert(seen.at >= 300000 && seen.at < 303000, `gave up after ${seen.at} ms`); assert(seen.asked <= 151, `asked the guest ${seen.asked} times`);
	const [at, clock] = await settles([[0, 1], [140000, 2], [141000, 3], [150000, 4], [150600, 3]], 0, 140500); assert.deepEqual([at, clock], [150600, 153600], "a slow start: ring for 140 s, the desktop, the redraw");
	const [a2, c2] = await settles([[0, 1], [40000, 2]], 0, 39000); assert(a2 >= 40000 && c2 >= 52000, "the rest of the ring was counted for the desktop"); const [a3, c3] = await settles([[0, 1]], 0, 30000); assert(a3 >= 30000 && c3 >= 42000, "the rest before it was whole was counted");
	const l = line(remembered(store())); for (const lang of Object.keys(TEXT)) assert(TEXT[lang].bare.length > 8, lang); l.say("failed", Object.assign(new Error("Android did not finish its desktop"), { name: "NoDesktopError" })); assert.match(l.text.textContent, /could not be saved: Googlebook OS did not finish drawing its desktop\. The next/); assert.equal(l.box.dataset.state, "failed");
});
await test("a computer that is slower rests longer between two steps, and is given that time", async () => {
	const slow = [[0, 1], [3000, 2], [13000, 3], [14000, 2], [26000, 4], [27000, 2]]; assert.deepEqual(await settles(slow), [14000, 17000]); assert.deepEqual(await settles(slow, 0, 0, {}, 5), [27000, 42000], "a step of 12 s was taken for the end"); assert.deepEqual(await settles([[0, 1]], 0, 0, {}, 5), [200, 60200]);
});
await test("the desktop is whole when the guest has drawn its taskbar, its launcher and its wallpaper, and nothing is under way", () => {
	const list = (...w) => walled("1920x1920", ...w), walled = (size, ...w) => w.map(([n, d], i) => `  Window #${i} Window{${(0x4dddc3d + i).toString(16)} u10 ${n}}:\n${d === "NO_SURFACE" ? "" : "      Surface: shown=true "}mDrawState=${d}       mLastHidden=false`).join("\n") + (size && `\n        bitmap dimensions=${size}`), home = "com.google.android.apps.nexuslauncher/com.google.android.apps.nexuslauncher.NexusLauncherActivity", wall = "com.android.systemui.wallpapers.ImageWallpaper", D = "HAS_DRAWN", N = "NO_SURFACE", P = "DRAW_PENDING";
	const all = [["ScreenDecorOverlay", N], ["Taskbar", D], ["StatusBar", D], ["Taskbar Overlay", N], [home, D], [wall, D]]; assert.equal(complete(list(...all)), true); // as seen in real starts:
	assert.equal(complete(list(["StatusBar", D], [home, D], [home, D], [wall, D])), false, "the launcher shows only its ring"); assert.equal(complete(list(["Taskbar", D], ["StatusBar", P], ["Taskbar Overlay", N], [home, P], [home, P], [wall, D])), false, "the launcher is making everything anew"); assert.equal(complete(list(["Taskbar", N], ["StatusBar", D], [home, D], [wall, D])), false);
	assert.equal(complete(list(...all.slice(0, 5))), false, "no wallpaper yet"); assert.equal(complete(list(...all, ["StatusBar", P])), false, "a window is under way"); assert.equal(complete(list(["Taskbar Overlay", D], [home, D], [wall, D])), false, "that is not the taskbar"); assert.equal(complete(""), false, "no answer"); assert.match(WINDOWS, /dumpsys window windows/);
	assert.equal(complete(walled("-1x-1", ...all)), false, "the wallpaper's window has drawn, but only black"); assert.equal(complete(walled("", ...all)), false, "the wallpaper did not answer"); assert.equal(complete(`${walled("1920x1920", ...all)}\n        bitmap dimensions=-1x-1`), false, "one of two wallpapers"); assert.match(WINDOWS, /ImageWallpaper \| grep 'bitmap dimensions='/);
});
await test("the desktop is finished when it was drawn once more and rests, not before", async () => {
	const built = [[0, 1], [2400, 2], [4800, 3]]; // rests of 2.4 s while it is being built
	assert.deepEqual(await settles([...built, [7000, 4], [16200, 5], [16600, 4]]), [16600, 19600], "9.2 s of rest before the redraw");
	assert.deepEqual(await settles([...built, [7000, 4], [9000, 5], [9400, 4], [11800, 6], [13400, 4]]), [13400, 16400], "it moved again after the redraw");
	assert.deepEqual(await settles([...built, [7000, 4]]), [7000, 19000], "no redraw: 12 s of rest"); assert.deepEqual(await settles([[0, 4]], 75000), [75000, 87000], "a hidden tab says nothing");
	const [at, clock] = await settles(Array.from({ length: 200 }, (_, i) => [i * 800, i % 7])); assert.equal(at, null, "it never rests"); assert(clock > 90000 && clock < 91000);
});
/** What resting() answers, and when, for a machine whose share of busy time changes as `plan` says: [ms, share]..., in made-up time. */
async function rests(plan, { hidden = () => false, over = () => false, most } = {}) {
	const real = { performance: globalThis.performance, setTimeout: globalThis.setTimeout, document: globalThis.document }; let clock = 0, busy = 0, all = 0; const share = (ms) => plan.reduce((v, [at, s]) => (at <= ms ? s : v), 0);
	Object.defineProperty(globalThis, "performance", { value: { now: () => clock }, configurable: true, writable: true }); globalThis.setTimeout = (f, ms) => { for (let i = 0; i < ms; i += 100) { busy += 100 * share(clock); all += 100; clock += 100; } queueMicrotask(f); }; globalThis.document = { get hidden() { return hidden(clock); } };
	try { return [await resting(async () => [busy, all], () => over(clock), 20000, 0.1, most), clock]; } finally { Object.assign(globalThis, real); }
}
await test("the second save waits for a machine that has nothing left to do, and never comes after a touch", async () => {
	assert.deepEqual(await rests([[0, 0.5], [60000, 0.01]]), [true, 80000]); assert.deepEqual(await rests([[0, 0.5], [30000, 0.01], [45000, 0.3], [50000, 0.02]]), [true, 70000], "work in between starts the rest again");
	assert.deepEqual(await rests([[0, 0.5], [60000, 0.01]], { over: (ms) => ms >= 71000 }), [false, 75000], "touched"); assert.deepEqual(await rests([[0, 0.5]], { most: 100000 }), [true, 105000], "it never rests");
	const [ok, at] = await rests([[0, 0.01]], { hidden: (ms) => ms < 50000 }); assert.equal(ok, true); assert(at >= 70000, "rest in a hidden tab was counted"); assert.deepEqual(await rests([[0, 0.5]], { most: 100000, hidden: (ms) => ms >= 90000, over: (ms) => ms >= 200000 }), [false, 200000], "saved in a hidden tab");
});
await test("the page knows an image that the browser threw away from one that was deleted here", async () => {
	const image = await page("image", (s) => s.replace(/^import .*$/m, "const freed = (f) => f();")), s = store(), asked = []; root = new Dir(); Object.defineProperty(globalThis, "localStorage", { value: { ...s, removeItem: (k) => void s.m.delete(k) }, configurable: true }); globalThis.document = { getElementById: () => ({}) };
	const visit = async () => { let have = null; void image.ownImage(() => {}, (lost) => asked.push(lost)).then((m) => { have = m; }); await new Promise((r) => setTimeout(r, 20)); return have; }, put = async () => { root.kids.set("gbos-img", new Dir()); root.kids.get("gbos-img").getFileHandle = async () => ({ getFile: async () => ({ text: async () => '{"v":1}' }) }); };
	await visit(); assert.deepEqual(asked, [false], "a first visit"); await put(); assert.deepEqual(await visit(), { v: 1 }); assert.equal(asked.length, 1); root.kids.clear(); await visit(); assert.deepEqual(asked, [false, true], "the browser threw it away"); await put(); await image.dropImage(); assert.equal(root.kids.size, 0); await visit(); assert.deepEqual(asked, [false, true, false], "deleted here");
});
const snap = await page("snap", (s) => s.replace(/^import .*snapshot-pieces.*$/m, "const encodeHead = () => new Uint8Array(1), decodeHead = null;"));
globalThis.location = { href: "http://x/" }; globalThis.Worker = class { postMessage() { queueMicrotask(() => this.onmessage({ data: { error: "the browser has no more room for the saved machine" } })); } terminate() {} };
await test("a save that finds no room leaves nothing behind", async () => {
	root = new Dir(); const vm = { snapshot: (o) => o.commit({ memory: new Uint8Array(4096) }, new AbortController().signal) }; await assert.rejects(snap.save(vm, "k"), /no more room/); assert.deepEqual([...root.kids.get("gbos-snap").kids.keys()], [], "part of a machine was left");
});
await test("a picture that never stands still is not saved, and the earlier save stays", async () => {
	root = new Dir(); root.kids.set("gbos-snap", new Dir()); let n = 0; const vm = { gl: { gpu: { stats: { get commands() { return n++; } } } }, snapshot: () => assert.fail("it was saved") };
	await assert.rejects(snap.save(vm, "k", { most: 900 }), { name: "NotStillError" }); assert(root.kids.has("gbos-snap"));
});
globalThis.WorkerGlobalScope = class {}; await page("snap-worker");
await test("the saved memory comes back page for page, and one changed bit of it or of its map is refused", async () => {
	root = new Dir(); await root.getDirectoryHandle("d", { create: true }); const work = (m) => new Promise((r) => { told = r; void self.onmessage({ data: { dir: "d", file: "m", ...m } }); }), P = 4096, memory = new Uint8Array(new SharedArrayBuffer(600 * P)); memory.set(noise(550 * P, 6), 8 * P); memory.fill(0, 30 * P, 40 * P);
	const s = await work({ t: "save", memory, free: null, pages: 600, next: new Int32Array(1) }); assert.equal(s.error, undefined); assert.deepEqual([s.bytes, s.runs], [540 * P, 2]); assert.match(s.sum, /^[0-9a-f]{16}-[0-9a-f]{16}$/);
	const back = async (sum = s.sum) => { const m = new Uint8Array(new SharedArrayBuffer(600 * P)), r = await work({ t: "load", memory: m, bytes: s.bytes, runs: s.runs, sum }); return r.error ?? (Buffer.from(m.buffer).equals(Buffer.from(memory.buffer)) ? "whole" : "differs"); }, f = root.kids.get("d").kids.get("m"); assert.equal(await back(), "whole");
	for (const at of [100, 2 * MiB + 5, s.bytes + 4]) { f.data[at] ^= 1; assert.equal(await back(), "m does not hold what was saved", `a bit at ${at}`); f.data[at] ^= 1; } assert.equal(await back(), "whole");
	f.data = f.data.subarray(0, -8); assert.match(await back(), /^m has \d+ bytes, not the \d+ it was saved with$/);
});
rmSync(T, { recursive: true, force: true });
console.log(`web/page tests: ${pass} passed, ${fail} failed`); process.exit(fail ? 1 : 0);
