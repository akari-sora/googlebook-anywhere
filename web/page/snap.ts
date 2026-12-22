// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// snap.ts: a booted machine kept in this browser (OPFS) and started again from there. The first visit boots the user's own
// image; save() then writes the machine's memory, raw, on a pool of workers while the guest waits; a later visit reads it
// back. Nothing leaves the browser: the saved memory holds the image's code and the user's data. Off unless asked for (?snap=1).
import { decodeHead, encodeHead } from "/sdk/js/core/snapshot-pieces.ts";
const DIR = "gbos-snap", META = "meta.json", now = () => performance.now();
const pool = () => Math.min(8, Math.max(1, Math.floor(0.8 * (navigator.hardwareConcurrency || 4))));
const dir = async (create = false) => (await navigator.storage.getDirectory()).getDirectoryHandle(DIR, { create });
const bytesOf = async (d, name) => new Uint8Array(await (await (await d.getFileHandle(name)).getFile()).arrayBuffer());
async function write(d, name, data) { const w = await (await d.getFileHandle(name, { create: true })).createWritable(); await w.write(data); await w.close(); }
function ask(w, msg) { return new Promise((res, rej) => { w.onmessage = (e) => (e.data.error ? rej(new Error(e.data.error)) : res(e.data)); w.onerror = (e) => { e.preventDefault(); rej(new Error(`snapshot worker: ${e.message || "it did not start"}`)); }; w.postMessage(msg); }); }
const worker = () => new Worker(new URL("/snap-worker.ts", location.href), { type: "module", name: "gbos-snap" });

export async function forget() { try { await (await navigator.storage.getDirectory()).removeEntry(DIR, { recursive: true }); } catch (e) { if (e?.name !== "NotFoundError") throw e; } }

/** Waits until the renderer has run no command and the screen has not changed for `idle` ms, within `most` ms. */
export async function quiet(vm, idle = 500, most = 60000) {
	const gpu = vm.gl?.gpu; if (!gpu) return 0; const t0 = now(); let n = gpu.stats.commands, seq = gpu.scanout?.seq, since = t0;
	for (;;) {
		await new Promise((r) => setTimeout(r, 50)); const t = now(), n1 = gpu.stats.commands, s1 = gpu.scanout?.seq;
		if (n1 !== n || s1 !== seq) { n = n1; seq = s1; since = t; } else if (t - since >= idle) return t - t0;
		if (t - t0 > most) throw Object.assign(new Error(`the screen did not stay still for ${idle} ms within ${most} ms`), { name: "NotStillError" });
	}
}

/** Saves the running machine under `key` (what it was booted from). The guest waits only while its memory is written, then runs on. */
export async function save(vm, key, { dropCaches = true, idle = 500, most = 60000, stop = false } = {}) {
	const facts = { quietMs: Math.round(await quiet(vm, idle, most)) }, t0 = now(); let done = null, failed = null;
	await forget(); const d = await dir(true);
	await vm.snapshot({
		inPlace: true, dropCaches, commitTimeoutMs: 120000,
		commit: async (s) => {
			facts.pointMs = Math.round(now() - t0); const t = now(), pages = s.memory.byteLength / 4096, ws = Array.from({ length: pool() }, worker);
			try {
				const next = new Int32Array(new SharedArrayBuffer(4));
				const parts = await Promise.all(ws.map((w, i) => ask(w, { t: "save", dir: DIR, file: `mem-${i}.bin`, memory: s.memory, free: s.freePages ?? null, pages, next })));
				facts.memMs = Math.round(now() - t); facts.bytes = parts.reduce((a, p) => a + p.bytes, 0); facts.runs = parts.reduce((a, p) => a + p.runs, 0); facts.freeBytes = s.freeBytes ?? 0; facts.gpuBytes = s.gpu?.byteLength ?? 0;
				await write(d, "head.bin", encodeHead(s, 1));
				done = { v: 2, key, made: Date.now(), parts: parts.map((p, i) => ({ file: `mem-${i}.bin`, bytes: p.bytes, runs: p.runs })) };
				await write(d, META, JSON.stringify(done)); // last: a save without it is none
				facts.commitMs = Math.round(now() - t);
			} catch (e) { failed = e; throw e; } finally { for (const w of ws) w.terminate(); }
		},
		hold: () => (stop ? "stop" : "continue"),
	}).catch(async (e) => { await forget().catch(() => {}); throw failed ?? e; }); // half a machine is of no use and takes gigabytes
	facts.totalMs = Math.round(now() - t0); return facts;
}

/**
 * The saved machine for `key` as createKernel's `restore`, or null (none, or saved from other files or settings). Its memory
 * is still being read then: `restore.ready` tells the kernel when it is complete, `filled` tells the caller.
 */
export async function load(key, mark = () => {}, overlap = true) {
	let d, meta; try { d = await dir(); meta = JSON.parse(new TextDecoder().decode(await bytesOf(d, META))); } catch (e) { if (e?.name === "NotFoundError") return null; throw e; }
	if (meta.v !== 2 || meta.key !== key) return null;
	mark("r_meta"); const ws = meta.parts.map(worker), head = decodeHead(await bytesOf(d, "head.bin")), n = head.memoryBytes / 65536, wide = head.snapshot.memory64;
	// The kernel runs in the very memory the pages are read into: no second copy (KernelSnapshot.adopt; meta.key names the kernel file).
	const adopt = new WebAssembly.Memory(wide ? { initial: BigInt(n), maximum: BigInt(n), address: "i64", shared: true } : { initial: n, maximum: n, shared: true }), memory = new Uint8Array(adopt.buffer), ready = new Int32Array(new SharedArrayBuffer(4)); mark("r_head");
	const tell = (v) => { Atomics.store(ready, 0, v); Atomics.notify(ready, 0); };
	const filled = Promise.all(ws.map((w, i) => ask(w, { t: "load", dir: DIR, ...meta.parts[i], memory }))).finally(() => { for (const w of ws) w.terminate(); }).then(() => { mark("r_memory"); tell(1); }, (e) => { tell(2); throw e; });
	if (!overlap) { await filled; return { restore: { ...head.snapshot, memory, adopt }, filled }; }
	filled.catch(() => {}); return { restore: { ...head.snapshot, memory, adopt, ready }, filled };
}
