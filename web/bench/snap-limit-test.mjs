// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// snap-limit-test.mjs: a save that takes longer than the kernel waits must leave the save before it as it was; and the second save
// (`settled`) only takes the place of a first one.
//   node web/bench/snap-limit-test.mjs        GBOS_WEB_DIR: another web/ to test (tests/web/mutate.py)
// Runs snap.ts in Node against stand-ins for the browser's storage and for what the SDK promises: past the limit the guest runs
// on in the memory that is being saved, snapshot() rejects and the signal aborts (maybe a moment later). In a browser the same is
// `await android.save({ idle: 0, limit: 200 })` in a page with ?dev=1&save=1.
import { mkdtempSync, readFileSync, writeFileSync } from "node:fs"; import { stripTypeScriptTypes } from "node:module"; import os from "node:os"; import path from "node:path";
const src = path.join(process.env.GBOS_WEB_DIR ?? path.join(import.meta.dirname, ".."), "page/snap.ts"), sleep = (ms) => new Promise((r) => setTimeout(r, ms)), err = (name) => Object.assign(new Error(name), { name });
class F { data = new Uint8Array(0); locked = false;
	async getFile() { const d = this.data; return { arrayBuffer: async () => d.slice().buffer }; }
	async createWritable() { const b = []; return { write: async (x) => void b.push(typeof x === "string" ? new TextEncoder().encode(x) : new Uint8Array(x)), close: async () => { await sleep(slow); this.data = new Uint8Array(Buffer.concat(b)); } }; } }
class D { kids = new Map();
	#at(n, create, C) { if (!this.kids.has(n)) { if (!create) throw err("NotFoundError"); this.kids.set(n, new C()); } return this.kids.get(n); }
	async getDirectoryHandle(n, o) { return this.#at(n, o?.create, D); } async getFileHandle(n, o) { return this.#at(n, o?.create, F); } async *keys() { yield* [...this.kids.keys()]; }
	async removeEntry(n) { const k = this.kids.get(n); if (!k) throw err("NotFoundError"); if (k.locked || [...(k.kids?.values() ?? [])].some((f) => f.locked)) throw err("NoModificationAllowedError"); this.kids.delete(n); } }
let root, disk, slow = 0; let tail = Promise.resolve();
Object.defineProperty(globalThis, "navigator", { value: { hardwareConcurrency: 1, storage: { getDirectory: async () => root }, locks: { request: (_n, _o, f) => { const r = tail.then(f); tail = r.catch(() => {}); return r; } } } });
globalThis.location = { href: "http://x/" };
let running = 0; globalThis.Worker = class { constructor() { running++; } terminate() { if (!this.dead) running--; this.dead = true; if (this.f) setTimeout(() => { this.f.locked = false; }, 150); } // a real one lets go of its file a little later, too
	async postMessage(m) { if (m.t === "load") return void setTimeout(() => this.dead || this.onmessage({ data: {} }), disk); const f = (this.f = await (await root.getDirectoryHandle(m.dir)).getFileHandle(m.file, { create: true })); f.locked = true; const half = m.memory.length / 2, a = m.memory.slice(0, half); await sleep(disk); if (this.dead) return; f.data = new Uint8Array(Buffer.concat([a, m.memory.slice(half)])); f.locked = false; this.onmessage({ data: { bytes: f.data.length, runs: 1 } }); } };
const out = path.join(mkdtempSync(path.join(os.tmpdir(), "snap-")), "snap.mjs"); writeFileSync(path.join(path.dirname(out), "machine.mjs"), stripTypeScriptTypes(readFileSync(path.join(path.dirname(src), "machine.ts"), "utf8"))); writeFileSync(out, stripTypeScriptTypes(readFileSync(src, "utf8")).replace('"/machine.ts"', '"./machine.mjs"').replace(/^import .*snapshot-pieces.*$/m, "const encodeHead = () => new Uint8Array(1), decodeHead = (h) => globalThis.headIs(h);"));
const { load, save } = await import(out), json = (x) => new TextEncoder().encode(JSON.stringify(x)), format = +/FORMAT = (\d+)/.exec(readFileSync(src, "utf8"))[1]; let bad = 0;
/** One save over an old one: the disk needs `ms`, the kernel waits 200, its signal is heard `late` ms after the guest ran on, and the head takes `head` ms. */
async function one(name, ms, late, want, head = 0) {
	disk = ms; slow = head; root = new D(); const old = new D(), memory = new Uint8Array(8192).fill(1); root.kids.set("gbos-snap", old);
	for (const [n, d] of [["head-old.bin", new Uint8Array(1)], ["look-old.webp", new Uint8Array(1)], ["mem-old-0.bin", new Uint8Array(8192).fill(9)], ["meta.json", json({ v: 4, key: "k", head: "head-old.bin", look: "look-old.webp", parts: [{ file: "mem-old-0.bin", bytes: 8192, runs: 1 }] })]]) { const f = new F(); f.data = d; old.kids.set(n, f); }
	const vm = { snapshot: (o) => new Promise((res, rej) => { const ac = new AbortController(); let over = false, t = setTimeout(() => { over = true; memory.fill(2); setTimeout(() => { const e = Object.assign(new Error("snapshot: not committed"), { name: "SnapshotCommitError", timedOut: true }); ac.abort(e); rej(e); }, late); }, 200);
		o.commit({ memory }, ac.signal).then(() => { clearTimeout(t); if (!over) res({}); }, (e) => { clearTimeout(t); if (!over) rej(e); }); }) };
	const said = await save(vm, "k", { limit: 200, look: new Uint8Array(7) }).then(() => "saved", (e) => `not saved (${e.message})`); await sleep(500);
	const d = root.kids.get("gbos-snap"), meta = JSON.parse(new TextDecoder().decode(d.kids.get("meta.json").data)), mem = d.kids.get(meta.parts[0].file)?.data, whole = !!mem && new Set(mem).size === 1, got = `${said.split(" (")[0]}, next visit: ${meta.head === "head-old.bin" ? "the old save" : "the new save"}, ${whole ? "whole" : "TORN"}, ${d.kids.has(meta.look) ? "with its picture" : "NO PICTURE"}, ${d.kids.size} files`;
	const ok = got === want; if (!ok) bad++; console.log(ok ? "PASS" : "FAIL", name, "|", got, ok ? "" : `| wanted: ${want}`);
}
await one("in time", 50, 0, "saved, next visit: the new save, whole, with its picture, 4 files");
await one("too slow", 500, 0, "not saved, next visit: the old save, whole, with its picture, 4 files");
await one("too slow, and the signal is heard after the last read", 250, 120, "not saved, next visit: the old save, whole, with its picture, 4 files");
await one("the memory in time, the head too slow", 50, 0, "not saved, next visit: the old save, whole, with its picture, 4 files", 250);
/** The second save over what is there: `was` is the record of the save before it (null: deleted), `extra` a file that a closed tab left. */
async function second(name, was, want) {
	disk = 5; slow = 0; root = new D(); const d = new D(); if (was !== undefined) { root.kids.set("gbos-snap", d); const f = new F(); f.data = json(was); d.kids.set("meta.json", f); for (const n of ["head-old.bin", "mem-old-0.bin", "mem-cut-0.bin"]) d.kids.set(n, new F()); }
	let seen = null; const vm = { snapshot: async (o) => { seen = [...d.kids.keys()].filter((n) => n.includes("cut")).length; await o.commit({ memory: new Uint8Array(8192).fill(1) }, new AbortController().signal); } }, r = await save(vm, "k", { settled: true, limit: 5000 }), now = root.kids.get("gbos-snap")?.kids.get("meta.json"), meta = now && JSON.parse(new TextDecoder().decode(now.data));
	const got = `${r ? "saved" : "not saved"}, ${meta ? (meta.head === "head-old.bin" ? "the save before it" : "the new one") : "none"} is there${meta?.settled ? ", settled" : ""}${seen === null ? "" : `, ${seen} cut files beside it`}`, ok = got === want; if (!ok) bad++; console.log(ok ? "PASS" : "FAIL", name, "|", got, ok ? "" : `| wanted: ${want}`);
}
const first = { v: 4, key: "k", head: "head-old.bin", parts: [{ file: "mem-old-0.bin", bytes: 8192, runs: 1 }] };
await second("the second save takes the place of the first", first, "saved, the new one is there, settled, 0 cut files beside it");
await second("the first save was deleted meanwhile", undefined, "not saved, none is there");
await second("another tab was quicker", { ...first, settled: true }, "not saved, the save before it is there, settled");
await second("another page made its own first save", { ...first, key: "other" }, "not saved, the save before it is there");
/** The memory is read before the head is. A head that is missing, damaged or of another memory ends that: nobody holds the files, which go next. */
async function headOf(name, how, want) {
	disk = 60; root = new D(); const d = new D(), h = new Uint8Array([7]), sum = Buffer.from(await crypto.subtle.digest("SHA-256", h)).toString("hex"), meta = { v: format, key: "k", settled: true, memory: { bytes: 65536, wide: false }, head: "head-old.bin", front: { bytes: 1, sha256: how === "damaged" ? sum.replace(/^./, (c) => (c === "0" ? "1" : "0")) : sum }, parts: [{ file: "mem-old-0.bin", bytes: 8192, runs: 1 }] };
	root.kids.set("gbos-snap", d); for (const [n, b] of [["meta.json", json(meta)], ["mem-old-0.bin", new Uint8Array(1)], ...(how === "missing" ? [] : [["head-old.bin", h]])]) { const f = new F(); f.data = b; d.kids.set(n, f); }
	globalThis.headIs = () => ({ memoryBytes: how === "larger" ? 131072 : 65536, snapshot: { memory64: how === "wide" ? true : undefined } }); running = 0; const marks = [];
	const got = await load("k", (m) => marks.push(m)).then(async (s) => { const early = Atomics.load(s.restore.ready, 0); await s.filled; return `loaded, its memory ${early ? "was" : "was not"} there yet, then ${Atomics.load(s.restore.ready, 0)}`; }, (e) => `${e.name === "NotFoundError" ? "not found" : e.message}`), all = `${got}; ${running} workers left`, ok = all === want; if (!ok) bad++; console.log(ok ? "PASS" : "FAIL", name, "|", all, ok ? "" : `| wanted: ${want}`);
}
await headOf("a save that is whole", "", "loaded, its memory was not there yet, then 1; 0 workers left");
for (const how of ["damaged", "larger", "wide"]) await headOf(`the head is ${how === "damaged" ? how : `of a ${how === "wide" ? "64-bit" : how} memory`}`, how, "head-old.bin does not hold what was saved; 0 workers left");
await headOf("the head is missing", "missing", "not found; 0 workers left");
process.exit(bad ? 1 : 0);
