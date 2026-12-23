// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// snap.ts: a booted machine kept in this browser (OPFS) and started again from there. The first visit boots the user's own
// image; save() then writes the machine's memory, packed, on a pool of workers while the guest waits; a later visit reads it
// back. Nothing leaves the browser: the saved memory holds the image's code and the user's data. ?snap=0: none of this.
import { decodeHead, encodeHead } from "/sdk/js/core/snapshot-pieces.ts";
import { fits } from "/machine.ts";
/** Raise it when the files of a save change their form, or when no save made until now may be used any more: every visitor has one first start again. */
export const FORMAT = 5;
const DIR = "gbos-snap", META = "meta.json", now = () => performance.now();
const pool = () => Math.min(8, Math.max(1, Math.floor(0.8 * (navigator.hardwareConcurrency || 4))));
const dir = async (create = false) => (await navigator.storage.getDirectory()).getDirectoryHandle(DIR, { create });
const bytesOf = async (d, name) => new Uint8Array(await (await (await d.getFileHandle(name)).getFile()).arrayBuffer());
async function write(d, name, data) { const w = await (await d.getFileHandle(name, { create: true })).createWritable(); await w.write(data); await w.close(); }
function ask(w, msg) { return new Promise((res, rej) => { w.onmessage = (e) => (e.data.error ? rej(new Error(e.data.error)) : res(e.data)); w.onerror = (e) => { e.preventDefault(); rej(new Error(`snapshot worker: ${e.message || "it did not start"}`)); }; w.postMessage(msg); }); }
const worker = () => new Worker(new URL("/snap-worker.ts", location.href), { type: "module", name: "gbos-snap" });

// One tab writes or deletes at a time, and not while another reads.
const locked = (mode, f) => navigator.locks.request(DIR, { mode }, f);
export const forget = () => locked("exclusive", gone);
async function gone() { try { const d = await navigator.storage.getDirectory(); await freed(() => d.removeEntry(DIR, { recursive: true })); } catch (e) { if (e?.name !== "NotFoundError") throw e; } }

/** A worker that was just ended lets go of its file a moment later: a locked file is tried again for 3 s. */
export async function freed(f) { for (let left = 30; ; left--) try { return await f(); } catch (e) { if (e?.name !== "NoModificationAllowedError" || !left) throw e; await new Promise((r) => setTimeout(r, 100)); } }
const sha256 = async (b) => Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256", b)), (x) => x.toString(16).padStart(2, "0")).join("");
const tooSlow = (ms) => Object.assign(new Error(`saving took longer than ${ms / 1000} s`), { name: "SaveTooSlowError" });

/** Removes the files that the save in META does not name: an older save's, or an unfinished one's. */
async function tidy(d) {
	const m = (await record()) ?? {}; let n = 0; // unreadable: it throws, and nothing is removed
	const keep = new Set([META, m.head, m.look, ...(m.parts ?? []).map((p) => p.file)]);
	for await (const name of d.keys()) if (!keep.has(name)) { await freed(() => d.removeEntry(name)); n++; }
	return n;
}

/** Waits until the renderer has run no command and the screen has not changed for `idle` ms, within `most` ms. Not needed for a sound save (the save parks the guest and lets the renderer finish); it picks a moment with nothing moving. */
export async function quiet(vm, idle = 500, most = 60000) {
	const gpu = vm.gl?.gpu; if (!gpu || !idle) return 0; const t0 = now(); let n = gpu.stats.commands, seq = gpu.scanout?.seq, since = t0;
	for (;;) {
		await new Promise((r) => setTimeout(r, 50)); const t = now(), n1 = gpu.stats.commands, s1 = gpu.scanout?.seq;
		if (n1 !== n || s1 !== seq) { n = n1; seq = s1; since = t; } else if (t - since >= idle) return t - t0;
		if (t - t0 > most) throw Object.assign(new Error(`the screen did not stay still for ${idle} ms within ${most} ms`), { name: "NotStillError" });
	}
}

/** Saves the running machine under `key` (what it was booted from). The guest waits only while its memory is written, then runs on. `replace`: a save made from anything else goes first (it can never start again, and takes gigabytes). `limit`: the guest waits at most so many ms, then runs on and nothing is saved. `look`: a picture of the screen, a Blob, for the moment before the machine is there again. `settled`: the second save (gbos.ts, later()): it only takes the place of a first one, and returns null when that one is gone or another tab was quicker. */
export async function save(vm, key, o = {}) { const quietMs = Math.round(await quiet(vm, o.idle, o.most)); return locked("exclusive", () => write1(vm, key, quietMs, o)); }
async function write1(vm, key, quietMs, { dropCaches = true, stop = false, replace = false, settled = false, limit = 120000, look = null } = {}) {
	const facts = { quietMs }, was = await record().catch(() => null); let failed = null, storing = null;
	if (settled && (!fits(was?.key, key) || was.settled)) return null;
	if (replace && !fits(was?.key, key)) await gone();
	const d = await dir(true); await tidy(d).catch(() => {}); // a tab closed in the middle of a save leaves gigabytes
	const id = Array.from(crypto.getRandomValues(new Uint8Array(6)), (b) => b.toString(16).padStart(2, "0")).join(""), head = `head-${id}.bin`, seen = look && `look-${id}.webp`; // the save before this one stays whole until this one is
	const t0 = now();
	await vm.snapshot({
		inPlace: true, dropCaches, commitTimeoutMs: limit,
		// `signal`: the kernel gave the save up (the limit, or it ended) and runs on in the very memory that is being read. What is
		// read from then on is no machine any more: stop, and never write META.
		commit: (s, signal) => (storing = (async () => {
			const given = new Promise((_, rej) => { const f = () => rej(signal.reason); if (signal.aborted) f(); else signal.addEventListener("abort", f, { once: true }); }); given.catch(() => {});
			facts.pointMs = Math.round(now() - t0); const t = now(), pages = s.memory.byteLength / 4096, ws = Array.from({ length: pool() }, worker);
			try {
				const next = new Int32Array(new SharedArrayBuffer(4));
				const all = await Promise.race([Promise.allSettled(ws.map((w, i) => ask(w, { t: "save", dir: DIR, file: `mem-${id}-${i}.bin`, memory: s.memory, free: s.freePages ?? null, pages, next }))), given]); // all of them: a file can be removed only once its worker has let go of it
				const bad = all.find((r) => r.status === "rejected"); if (bad) throw bad.reason;
				if (now() - t0 > limit) throw tooSlow(limit); // the guest runs on a moment before its signal is heard here; its limit began after t0, so within it here means it still waited
				const parts = all.map((r) => r.value);
				facts.memMs = Math.round(now() - t); facts.bytes = parts.reduce((a, p) => a + p.bytes, 0); facts.held = parts.reduce((a, p) => a + p.held, 0); facts.runs = parts.reduce((a, p) => a + p.runs, 0); facts.freeBytes = s.freeBytes ?? 0; facts.gpuBytes = s.gpu?.byteLength ?? 0;
				const h = encodeHead(s, 1), front = h.length - (s.gpu?.byteLength ?? 0); await write(d, head, h); if (look) await write(d, seen, look); // the front, then the renderer's bytes, which have hashes of their own
				const done = { v: FORMAT, key, made: Date.now(), settled, look: seen, memory: { bytes: s.memory.byteLength, wide: s.memory64 === true }, head, front: { bytes: front, sha256: await sha256(h.subarray(0, front)) }, parts: parts.map((p, i) => ({ file: `mem-${id}-${i}.bin`, bytes: p.bytes, held: p.held, runs: p.runs, blocks: p.blocks, sum: p.sum })) };
				signal.throwIfAborted(); await write(d, META, JSON.stringify(done)); // the switch to the new save: META is replaced whole or not at all
				facts.commitMs = Math.round(now() - t);
			} catch (e) { failed = e; throw e; } finally { for (const w of ws) w.terminate(); }
		})()),
		hold: () => (stop ? "stop" : "continue"),
	}).catch(async (e) => {
		if (await storing?.then(() => true, () => false)) return; // all of it was read in time and META is written, only the word came too late: a good save
		await tidy(d).catch(() => {}); throw e?.timedOut ? tooSlow(limit) : failed ?? e;
	});
	facts.removed = await tidy(d).catch((e) => String(e?.message ?? e)); // the save itself is good
	facts.totalMs = Math.round(now() - t0); return facts;
}

/**
 * The saved machine for `key` as createKernel's `restore`; null: there is none; `{ old: true }`: there is one, but it was saved from other files or settings. Its memory
 * is still being read then: `restore.ready` tells the kernel when it is complete, `filled` tells the caller; `settled`: it is the second save. A file that does not
 * hold what was saved: it throws, or the kernel does not start and `filled` rejects. `seen` gets the saved picture of the screen, as soon as it is clear that the save fits.
 */
export function load(key, mark = () => {}, overlap = true, check = true, seen = async (_look) => {}) {
	return new Promise((res, rej) => void locked("shared", async () => { const s = await read1(key, mark, overlap, check, seen); res(s); await s?.filled?.catch(() => {}); }).catch(rej)); // held until all of it is read
}
async function record() { try { return JSON.parse(new TextDecoder().decode(await bytesOf(await dir(), META))); } catch (e) { if (e?.name === "NotFoundError") return null; throw e; } }
async function read1(key, mark, overlap, check, seen) {
	const meta = await record(), d = meta && (await dir());
	if (!meta) return null; if (meta.v !== FORMAT || !fits(meta.key, key)) return { old: true };
	mark("r_meta"); if (meta.look) void d.getFileHandle(meta.look).then((f) => f.getFile()).then(seen).catch(() => {});
	// The memory is most of it, so its workers begin at once. The head, which says all the rest, comes meanwhile.
	const { bytes, wide } = meta.memory, n = bytes / 65536, ws = meta.parts.map(worker);
	// The kernel runs in the very memory the pages are read into: no second copy (KernelSnapshot.adopt; meta.key names the kernel file).
	const adopt = new WebAssembly.Memory(wide ? { initial: BigInt(n), maximum: BigInt(n), address: "i64", shared: true } : { initial: n, maximum: n, shared: true }), memory = new Uint8Array(adopt.buffer), ready = new Int32Array(new SharedArrayBuffer(4));
	const tell = (v) => { Atomics.store(ready, 0, v); Atomics.notify(ready, 0); };
	const filled = Promise.all(ws.map((w, i) => ask(w, { t: "load", dir: DIR, ...meta.parts[i], ...(check ? {} : { sum: undefined }), memory }))).finally(() => { for (const w of ws) w.terminate(); }).then(() => { mark("r_memory"); tell(1); }, (e) => { tell(2); throw e; }); filled.catch(() => {});
	let head; try {
		const h = await bytesOf(d, meta.head), whole = !check || (await sha256(h.subarray(0, meta.front.bytes))) === meta.front.sha256; head = whole && decodeHead(h);
		if (!head || head.memoryBytes !== bytes || (head.snapshot.memory64 === true) !== wide) throw new Error(`${meta.head} does not hold what was saved`);
	} catch (e) { for (const w of ws) w.terminate(); throw e; } // their files can be deleted then
	mark("r_head");
	const settled = meta.settled === true; if (!overlap) { await filled; return { restore: { ...head.snapshot, memory, adopt }, filled, settled }; }
	return { restore: { ...head.snapshot, memory, adopt, ready }, filled, settled };
}
