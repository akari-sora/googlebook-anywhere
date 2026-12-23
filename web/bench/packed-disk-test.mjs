// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// packed-disk-test.mjs: a partition packed by import-worker.ts reads through the SDK's opfs-file disk as the whole one does, with zeros where
// something was left out.   node bench/packed-disk-test.mjs SDK      (SDK: ~/.cache/googlebook-web/sdk-…, which run.sh makes)
import { mkdtempSync, readFileSync, writeFileSync } from "node:fs"; import { stripTypeScriptTypes } from "node:module"; import os from "node:os"; import path from "node:path";
const sdk = path.resolve(process.argv[2] ?? "."), out = path.join(mkdtempSync(path.join(os.tmpdir(), "pack-")), "w.mjs"); globalThis.self = globalThis; writeFileSync(out, stripTypeScriptTypes(readFileSync(path.join(import.meta.dirname, "../page/import-worker.ts"), "utf8")));
const { Packed } = await import(out), M = 1 << 20; let bad = 0; const is = (name, ok) => { console.log(ok ? "ok  " : "FAIL", name); if (!ok) bad++; };
class File { data = new Uint8Array(0); at = 0; getSize() { return this.at; } read(b, { at }) { const c = this.data.subarray(at, Math.min(at + b.length, this.at)); b.set(c); return c.length; } close() {}
	write(b, { at }) { const end = at + b.length; if (end > this.data.length) { const d = new Uint8Array(2 * end); d.set(this.data); this.data = d; } this.data.set(b, at); this.at = Math.max(this.at, end); return b.length; } }
const file = new File(), dir = { getDirectoryHandle: async () => dir, getFileHandle: async () => ({ createSyncAccessHandle: async () => file }) };
Object.defineProperty(globalThis, "navigator", { value: { storage: { getDirectory: async () => dir }, hardwareConcurrency: 2 }, configurable: true }); globalThis.FileSystemSyncAccessHandle ??= class {}; globalThis.FileSystemFileHandle ??= class { createSyncAccessHandle() {} }; globalThis.WorkerGlobalScope ??= class {}; globalThis.DedicatedWorkerGlobalScope ??= class { static [Symbol.hasInstance]() { return true; } }; // Node stands in for a worker
globalThis.isSecureContext = true;
// 40 MiB: data, two stretches to leave out (one ends in the middle of a 4 MiB step), zeros in between, and a last step that is not whole
const size = 40 * M + 4096, whole = new Uint8Array(size); for (let i = 0; i < size; i += 65536) crypto.getRandomValues(whole.subarray(i, Math.min(size, i + 65536))); whole.fill(0, 24 * M, 33 * M);
const skip = [[5 * M + 4096, 9 * M], [13 * M, 22 * M + 8192]], p = new Packed(file, skip), order = [...Array(11).keys()].sort((a, b) => ((a * 7) % 11) - ((b * 7) % 11)); for (const i of order) p.add(whole.subarray(i * 4 * M, Math.min(size, (i + 1) * 4 * M)), i * 4 * M); const map = p.map, want = whole.slice(); // the steps come in any order
for (const [a, b] of skip) want.fill(0, a, b);
is("the file holds only what is kept", file.getSize() === map.reduce((n, m) => n + m[1], 0) && file.getSize() < size - skip.reduce((n, [a, b]) => n + b - a, 0));
const { webDevices } = await import(path.join(sdk, "js/web/devices.ts")), open = (spec) => webDevices.disks["opfs-file"]({ kind: "opfs-file", path: "d/x.img", stamp: "s", readOnly: true, ...spec }, { log() {}, index: 0 });
const disk = await open({ map, size }), same = async (off, len, d = disk, w = want) => { const v = [new Uint8Array(Math.floor(len / 2)), new Uint8Array(len - Math.floor(len / 2))]; await d.read(off, v); return Buffer.compare(Buffer.concat(v), w.subarray(off, off + len)) === 0; };
is("the disk has the partition's size", disk.size === size); is("read from end to end", await same(0, size)); is("and by the import itself", Buffer.compare(p.read(0, size), want) === 0); let ok = 0; const edges = [...map.flatMap(([a, n]) => [a, a + n]), ...skip.flat()];
for (let i = 0; i < 3000; i++) { const len = 512 * (1 + Math.floor(Math.random() * 256)), near = edges[i % edges.length] - 512 * Math.floor(Math.random() * 256), off = Math.max(0, Math.min(size - len, i % 2 ? near : 512 * Math.floor(Math.random() * (size / 512)))); ok += +(await same(off, len)); } is("3000 reads, half of them across an edge", ok === 3000);
const plain = await open({}); is("without a map the file is the disk", plain.size === file.getSize() && await same(0, file.getSize(), plain, file.data)); // as an import from before
for (const [name, spec] of [["a part beyond the file is refused", { map: [[0, file.getSize() + 1, 0]], size }], ["a part beyond the size is refused", { map, size: size - 4096 }], ["a map without a size is refused", { map }]]) is(name, await open(spec).then(() => false, () => true));
process.exit(bad ? 1 : 0);
