// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// import-worker.ts: the user's own official recovery file (the download's .zip, or the disk image in it) to the partitions
// the page boots, in this browser's private storage (OPFS). The file is streamed: inflated, its GPT read, the "super"
// partition's logical-partition metadata read and checked, and only the wanted partitions written; reading ends at the last
// byte they need. Nothing leaves the browser. image.json is written last: without it there is no imported image. (v 1 had no `map` and no
// `file`: system_b was a file as long as the partition, with holes.)
// When it is the file that recovery-plan.ts knows, only the pieces named there are read (pieces, below): from the file, from one
// that is still being downloaded, or from its server.
const DIR = "gbos-img", CHUNK = 4 << 20, AT_ONCE = Math.min(6, Math.max(2, (navigator.hardwareConcurrency ?? 4) - 2)), TRIES = 6, WAIT = 500, QUIET = 30_000, LOOK = 1000, SETTLED = 10_000, sleep = (ms) => new Promise((r) => setTimeout(r, ms)), die = (m) => { throw new Error(m); }, give = (m) => { throw Object.assign(new Error(m), { final: true }); }; // give: no use in trying again
const room = (f) => { let n; try { n = f(); } catch (e) { if (e?.name !== "QuotaExceededError") throw e; n = false; } return n === false ? give("this browser has no more room for the image") : n; }; // what a full disk says differs
const size = (h, n) => room(() => h.truncate(n)), put = (h, b, at) => room(() => h.write(b, { at }) === b.length);
const hex = (b) => [...new Uint8Array(b)].map((x) => x.toString(16).padStart(2, "0")).join(""), sha = (b) => crypto.subtle.digest("SHA-256", b);
const view = (b) => new DataView(b.buffer, b.byteOffset, b.byteLength), u64 = (d, o) => Number(d.getBigUint64(o, true));
const bytes = async (file, from, to) => new Uint8Array(await file.slice(from, to).arrayBuffer());
const same = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);

/** The disk image in `file` as a stream: the file itself (a GPT disk), or the largest member of a zip, inflated. */
export async function image(file) {
	if (new TextDecoder().decode(await bytes(file, 512, 520)) === "EFI PART") return { name: file.name, size: file.size, stream: file.stream(), from: "disk", start: 0 };
	const tail = await bytes(file, Math.max(0, file.size - 65557), file.size), t = view(tail); let e = tail.length - 22; while (e >= 0 && t.getUint32(e, true) !== 0x06054b50) e--;
	if (e < 0) die("this is neither a zip file nor a disk image"); let at = t.getUint32(e + 16, true), len = t.getUint32(e + 12, true);
	if (e >= 20 && t.getUint32(e - 20, true) === 0x07064b50) { const z = view(await bytes(file, u64(t, e - 12), u64(t, e - 12) + 56)); if (z.getUint32(0, true) !== 0x06064b50) die("damaged zip file"); len = u64(z, 40); at = u64(z, 48); }
	const dir = await bytes(file, at, at + len), d = view(dir); let best = null;
	for (let o = 0; o + 46 <= dir.length && d.getUint32(o, true) === 0x02014b50;) {
		const m = { method: d.getUint16(o + 10, true), packed: d.getUint32(o + 20, true), size: d.getUint32(o + 24, true), head: d.getUint32(o + 42, true) }, n = d.getUint16(o + 28, true), x = d.getUint16(o + 30, true);
		m.name = new TextDecoder().decode(dir.subarray(o + 46, o + 46 + n));
		for (let p = o + 46 + n, end = p + x; p + 4 <= end; p += 4 + d.getUint16(p + 2, true)) if (d.getUint16(p, true) === 1) { let q = p + 4; for (const k of ["size", "packed", "head"]) if (m[k] === 0xffffffff) { m[k] = u64(d, q); q += 8; } }
		if (!best || m.size > best.size) best = m; o += 46 + n + x + d.getUint16(o + 32, true);
	}
	if (!best) die("the zip file is empty"); if (best.method !== 8 && best.method !== 0) die(`zip method ${best.method} is not supported`);
	const h = view(await bytes(file, best.head, best.head + 30)); if (h.getUint32(0, true) !== 0x04034b50) die("damaged zip file");
	const start = best.head + 30 + h.getUint16(26, true) + h.getUint16(28, true), body = file.slice(start, start + best.packed).stream();
	return { name: best.name, size: best.size, stream: best.method ? body.pipeThrough(new DecompressionStream("deflate-raw")) : body, from: "zip", start };
}

/** Forward-only reads of a stream. */
export class Forward {
	pos = 0; cur = new Uint8Array(0); constructor(s) { this.r = s.getReader(); }
	/** The next bytes, at most `most`, or null at the end; `pos` moves past them. */
	async next(most) { if (!this.cur.length) { const { done, value } = await this.r.read(); if (done) return null; this.cur = value; } const b = this.cur.subarray(0, most); this.cur = this.cur.subarray(b.length); this.pos += b.length; return b; }
	async skipTo(off) { if (off < this.pos) die("the disk image's layout is not in reading order"); while (this.pos < off) if (!(await this.next(off - this.pos))) die("the disk image ends early"); }
	async take(off, n) { await this.skipTo(off); const out = new Uint8Array(n); for (let k = 0; k < n;) { const b = await this.next(n - k); if (!b) die("the disk image ends early"); out.set(b, k); k += b.length; } return out; }
	close() { return this.r.cancel().catch(() => {}); }
}

export async function superAt(f) {
	const h = await f.take(512, 92); if (new TextDecoder().decode(h.subarray(0, 8)) !== "EFI PART") die("the disk image has no partition table");
	const d = view(h), n = d.getUint32(80, true), size = d.getUint32(84, true), t = await f.take(u64(d, 72) * 512, n * size), v = view(t);
	for (let i = 0; i < n; i++) { const o = i * size; if (new TextDecoder("utf-16le").decode(t.subarray(o + 56, o + 128)).replace(/\0.*$/, "") === "super") return [u64(v, o + 32) * 512, (u64(v, o + 40) + 1) * 512]; }
	die("the disk image has no \"super\" partition: not an Android disk");
}

/** name -> [{ at, n, to }]: byte ranges of the disk, and where each goes in the partition. */
export async function logical(f, base, end) {
	const g = view(await f.take(base + 4096, 4096)); if (g.getUint32(0, true) !== 0x616c4467) die("no logical partitions in \"super\"");
	const slot = await f.take(base + 12288, g.getUint32(40, true)), h = view(slot), hsize = h.getUint32(8, true); if (h.getUint32(0, true) !== 0x414c5030) die("no logical-partition metadata in \"super\"");
	const zeroed = slot.slice(0, hsize); zeroed.fill(0, 12, 44); if (!same(new Uint8Array(await sha(zeroed)), slot.slice(12, 44))) die("the logical-partition header is damaged");
	const tables = slot.slice(hsize, hsize + h.getUint32(44, true)), v = view(tables); if (!same(new Uint8Array(await sha(tables)), slot.slice(48, 80))) die("the logical-partition tables are damaged");
	const desc = (at) => [h.getUint32(at, true), h.getUint32(at + 4, true), h.getUint32(at + 8, true)], [po, pn, ps] = desc(80), [eo, , es] = desc(92), parts = new Map();
	for (let i = 0; i < pn; i++) {
		const o = po + i * ps, name = new TextDecoder().decode(tables.subarray(o, o + 36)).replace(/\0.*$/, ""), first = v.getUint32(o + 40, true), count = v.getUint32(o + 44, true), list = []; let to = 0;
		for (let k = first; k < first + count; k++) {
			const x = eo + k * es, n = u64(v, x) * 512, type = v.getUint32(x + 8, true), at = base + u64(v, x + 12) * 512; if (type > 1 || (type === 0 && (v.getUint32(x + 20, true) !== 0 || at + n > end))) die(`${name}: a range the page cannot read`);
			if (type === 0) list.push({ at, n, to }); to += n;
		}
		parts.set(name, { size: to, list });
	}
	return parts;
}

/**
 * system_b ("system_other") has the apps' precompiled code, and under /preloads gigabytes of models that this boot has no use
 * for. The byte ranges of the latter: every file there of 1 MiB and more that is stored plainly (its tail stays, it lies among
 * the inodes). [] when this is not an erofs image laid out as the page knows it: then all of it is kept.
 */
export function unused(read) {
	const s = view(read(1024, 128)), bs = 2 ** s.getUint8(12), meta = s.getUint32(40, true) * bs, out = []; if (s.getUint32(0, true) !== 0xe0f5e1e2 || s.getUint32(80, true) & ~3) return out;
	const inode = (nid) => { const at = meta + nid * 32, d = view(read(at, 64)), f = d.getUint16(0, true), x = d.getUint16(2, true), long = f & 1; return { dir: (d.getUint16(4, true) & 0xf000) === 0x4000, layout: (f >> 1) & 7, size: long ? u64(d, 8) : d.getUint32(8, true), raw: d.getUint32(16, true) * bs, tail: at + (long ? 64 : 32) + (x ? 12 + 4 * (x - 1) : 0) }; };
	const list = (n) => {
		if (n.layout !== 0 && n.layout !== 2) return []; const whole = n.layout ? Math.floor(n.size / bs) * bs : n.size, b = new Uint8Array(n.size), names = []; if (whole) b.set(read(n.raw, whole)); if (n.size > whole) b.set(read(n.tail, n.size - whole), whole);
		for (let o = 0; o < b.length; o += bs) {
			const c = b.subarray(o, o + bs), d = view(c), count = d.getUint16(8, true) / 12;
			for (let i = 0; i < count; i++) names.push({ nid: u64(d, i * 12), name: new TextDecoder().decode(c.subarray(d.getUint16(i * 12 + 8, true), i + 1 < count ? d.getUint16(i * 12 + 20, true) : c.length)).replace(/\0.*$/s, "") });
		}
		return names.filter((e) => e.name !== "." && e.name !== "..");
	};
	const walk = (nid) => { const n = inode(nid); if (n.dir) for (const e of list(n)) walk(e.nid); else if ((n.layout === 0 || n.layout === 2) && n.size >= 1 << 20) out.push([n.raw, n.raw + Math.floor(n.size / bs) * bs]); };
	for (const e of list(inode(s.getUint16(14, true)))) if (e.name === "preloads") walk(e.nid);
	return out.sort((a, b) => a[0] - b[0]);
}
/** Clears what the ranges `skip` have of `b`, which lies at `at`. */
export const clear = (b, at, skip = []) => { for (const [x, y] of skip) if (x < at + b.length && y > at) b.fill(0, Math.max(0, x - at), y - at); };
/**
 * unused() of the images we know, by the SHA-256 of the partition's first 4 KiB: for a file that is not the plan's, but has the same system_b in it
 * (the disk image taken out of the .zip). The inodes that unused() reads lie behind the models, so without this the models are written before they
 * can be told apart, and the import needs 4.2 GB more room for a while. The list is the plan's (`unused` in recovery-plan.ts).
 */
export const KNOWN: Record<string, [number, number][]> = {
	e32f21553833a3a973b0fb6f482fb22bc05cacb7fc4b02e33d59547e8114815f: [[1253376, 302100480], [302104576, 390868992], [395358208, 1738346496], [1738346496, 1916706816], [1918951424, 2097311744], [2097311744, 4252557312]], // 16560795
};
/**
 * A partition in a file that holds only what is in it: its parts one behind the other as they come, without `skip` and without zeros.
 * `map`: [offset in the partition, bytes, offset in the file] each; the rest reads as zeros (the SDK's opfs-file disk).
 */
export class Packed {
	map: [number, number, number][] = []; n = 0; h; skip: [number, number][]; constructor(h, skip = []) { this.h = h; this.skip = skip; }
	/** Puts the blocks `b` of the partition at `at` behind what is there. */
	add(b, at) {
		const end = at + b.length; let a = at;
		for (const [x, y] of [...this.skip, [end, end]]) { if (y <= a) continue; const e = Math.min(x, end); if (e > a) this.#one(b.subarray(a - at, e - at), a); a = Math.max(a, y); if (a >= end) return; }
	}
	#one(b, at) {
		if (!b.some((x) => x)) return; put(this.h, b, this.n);
		const l = this.map.at(-1); if (l && l[0] + l[1] === at) l[1] += b.length; else this.map.push([at, b.length, this.n]); this.n += b.length;
	}
	#each(at, n, f) { for (const [x, k, from] of this.map) { const a = Math.max(at, x), e = Math.min(at + n, x + k); if (a < e) f(a - at, e - at, from + a - x); } }
	/** `n` bytes of the partition from `at` on. */
	read(at, n) { const b = new Uint8Array(n); this.#each(at, n, (a, e, from) => this.h.read(b.subarray(a, e), { at: from })); return b; }
	/** Writes `b` over what `map` has a place for. */
	write(b, at) { this.#each(at, b.length, (a, e, from) => put(this.h, b.subarray(a, e), from)); }
}

/** `known`: false: do not trust KNOWN (it was wrong for this file). */
async function run({ file, want, also = [] }, known = true) {
	const t0 = performance.now(), img = await image(file), f = new Forward(img.stream), root = await navigator.storage.getDirectory(), files = [];
	try { await root.removeEntry(DIR, { recursive: true }); } catch (e) { if (e?.name !== "NotFoundError") throw e; }
	const dir = await root.getDirectoryHandle(DIR, { create: true });
	try {
		const [base, end] = await superAt(f), parts = await logical(f, base, end), jobs = [];
		for (const name of [...want, ...also.filter((x) => parts.get(x)?.size)]) {
			const p = parts.get(name) ?? die(`this image has no ${name} (it has ${[...parts.keys()].join(", ")})`), whole = want.includes(name), h = await (await dir.getFileHandle(`${name}.${whole ? "img" : "pack"}`, { create: true })).createSyncAccessHandle(); files.push(h);
			if (whole) size(h, p.size); const o = { name, size: p.size, h, pack: whole ? null : new Packed(h), open: new Map(), sums: new Array(Math.ceil(p.size / CHUNK)) }; for (const x of p.list) jobs.push({ ...x, o });
		}
		jobs.sort((a, b) => a.at - b.at); const total = jobs.reduce((n, j) => n + j.n, 0), busy = new Set(); let got = 0, told = 0;
		const outs = [...new Set(jobs.map((j) => j.o))];
		const flush = async (o, i, b) => {
			if (o.pack) { if (!i && known) o.pack.skip = KNOWN[hex(await sha(b.subarray(0, 4096)))] ?? []; o.pack.add(b, i * CHUNK); }
			else if (b.some((x) => x)) put(o.h, b, i * CHUNK); // zeros are there already
			const p = sha(b).then((s) => { o.sums[i] = new Uint8Array(s); busy.delete(p); }); busy.add(p); if (busy.size >= 6) await Promise.race(busy);
		};
		for (const j of jobs) {
			await f.skipTo(j.at);
			for (let k = 0; k < j.n;) {
				const to = j.to + k, i = Math.floor(to / CHUNK), off = to - i * CHUNK, full = Math.min(CHUNK, j.o.size - i * CHUNK), b = await f.next(Math.min(j.n - k, full - off)); if (!b) die("the disk image ends early");
				let c = j.o.open.get(i); if (!c) j.o.open.set(i, c = { b: new Uint8Array(full), n: 0 }); c.b.set(b, off); c.n += b.length; k += b.length; got += b.length;
				if (c.n === full) { j.o.open.delete(i); await flush(j.o, i, c.b); }
				if (performance.now() - told > 200) { told = performance.now(); self.postMessage({ progress: got / total }); }
			}
		}
		await Promise.all(busy); // a hash still being made is no hole
		for (const o of outs) { for (const [i, c] of o.open) await flush(o, i, c.b); for (let i = 0; i < o.sums.length; i++) if (!o.sums[i] && !o.open.has(i)) await flush(o, i, new Uint8Array(Math.min(CHUNK, o.size - i * CHUNK))); }
		await Promise.all(busy); const done = [];
		for (const o of outs) { o.h.flush(); const all = new Uint8Array(32 * o.sums.length); o.sums.forEach((s, i) => all.set(s, i * 32)); done.push({ name: o.name, size: o.size, stamp: hex(await sha(all)) }); }
		for (const o of outs) if (o.pack) {
			const p = done.find((d) => d.name === o.name); let k = o.pack, skip; p.file = `${o.name}.pack`;
			try { skip = unused((at, n) => k.read(at, n)); } catch (e) { throw k.skip.length ? new WrongList() : e; }
			if (k.skip.some(([a, b]) => !skip.some(([x, y]) => x <= a && b <= y))) throw new WrongList();
			if (skip.length && !k.skip.length) { // an image that KNOWN does not have: once more without the models, then the first file goes
				const h = await (await dir.getFileHandle(p.file = `${o.name}.packed`, { create: true })).createSyncAccessHandle(); files.push(h); k = new Packed(h, skip);
				for (const [at, n] of o.pack.map) for (let i = 0; i < n; i += CHUNK) k.add(o.pack.read(at + i, Math.min(CHUNK, n - i)), at + i);
				o.h.close(); await dir.removeEntry(`${o.name}.pack`);
			}
			p.map = k.map; p.kept = k.n; k.h.flush();
		}
		const meta = { v: 2, parts: done, source: { name: img.name, size: img.size, from: img.from }, read: f.pos, ms: Math.round(performance.now() - t0) }, w = await (await dir.getFileHandle("image.json", { create: true })).createSyncAccessHandle();
		put(w, new TextEncoder().encode(JSON.stringify(meta)), 0); w.flush(); w.close(); return meta;
	} finally { for (const h of files) h.close(); await f.close(); }
}

/**
 * Brings an inflater to bit `bit` of a byte, as if it had read the stream from its start: a stored block of 32 KiB of zeros,
 * the window it has not seen, and empty blocks until the bit is reached. (An empty block has 10 bits; for an odd bit, one with
 * a literal of 9 bits.) `end`: the bits before `bit`, which take the place of the end of the block before. `raw`: bytes this makes.
 */
export function lead(bit) {
	let s = bit & 1 ? "0101100100000000000" : ""; while (s.length % 8 !== bit) s += "0100000000"; const n = s.length >> 3, num = (t) => parseInt([...t].reverse().join("") || "0", 2);
	const out = new Uint8Array(5 + 32768 + n); out.set([0, 0x00, 0x80, 0xff, 0x7f]); for (let i = 0; i < n; i++) out[5 + 32768 + i] = num(s.slice(i * 8, i * 8 + 8));
	return { out, end: num(s.slice(n * 8)), raw: 32768 + (bit & 1) };
}
/**
 * `n` bytes out of a deflate stream, from the head of one block (`bit` of the first byte) to the head of another (`end` of the last
 * byte, 0: behind it), inflated behind lead's own bytes. An empty last block closes them: a stream that just stops is an error, and
 * an error throws away what is inflated already and not read yet.
 */
export function inflated(body, { n, bit, end }) {
	const l = lead(bit); let at = 0;
	return body.pipeThrough(new TransformStream({ start: (c) => c.enqueue(l.out), transform(b, c) {
		if (!b.length) return; const first = at === 0, last = (at += b.length) === n; if (!first && !last) return c.enqueue(b);
		b = b.slice(); if (first) b[0] = (b[0] & (0xff << bit)) | l.end; if (!last) return c.enqueue(b); if (!end) { c.enqueue(b); return c.enqueue(Uint8Array.of(3, 0)); }
		const k = b.length - 1, v = (b[k] & ((1 << end) - 1)) | (3 << end); b[k] = v; c.enqueue(b); c.enqueue(new Uint8Array(end === 7 ? [v >> 8, 0] : [v >> 8]));
	} })).pipeThrough(new DecompressionStream("deflate-raw"));
}

/**
 * Where the recovery file's bytes come from. `open`: its bytes [at, at + n) as a stream. `pause`: how long to wait after the n-th
 * failure in a row, in ms; null when trying again is of no use.
 */
const sources = {
	/** The whole file, on this computer. */
	file: (file) => ({ open: async (at, n) => { const b = await bytes(file, at, at + n); return new ReadableStream({ start(c) { c.enqueue(b); c.close(); } }); }, pause: () => null }),
	/** The handle of a file that the browser is still downloading. What is not there yet is waited for, for as long as it takes. */
	growing: (handle, size) => {
		const now = async () => { const f = await handle.getFile().catch((e) => { if (e?.name === "NotFoundError") give("the download is finished or was cancelled: choose the finished file"); throw e; }); if (f.size > size) give("this is not the file this page knows"); return f; };
		return {
			open: (at, n, stop) => { const end = at + n; return new ReadableStream({ async pull(c) {
				for (;; await sleep(LOOK)) { stop.throwIfAborted(); const f = await now(), to = Math.min(end, at + (1 << 20)); if (f.size < to) continue; let b; try { b = await bytes(f, at, to); } catch { continue; } /* it grew while it was read */ c.enqueue(b); at = to; if (at === end) c.close(); return; }
			} }); },
			pause: async () => { const f = await now(); return f.size === size && Date.now() - f.lastModified > SETTLED ? null : 5 * LOOK; }, // a hole that the download fills later
		};
	},
	/** A server that answers ranges. */
	url: (url, size) => ({
		async open(at, n, stop) {
			const mute = new AbortController(); let timer; const alive = () => { clearTimeout(timer); timer = setTimeout(() => mute.abort(new Error("the server stopped sending")), QUIET); }, signal = AbortSignal.any([stop, mute.signal]); signal.addEventListener("abort", () => clearTimeout(timer)); alive();
			const r = await fetch(url, { headers: { Range: `bytes=${at}-${at + n - 1}` }, cache: "no-store", signal }), all = /\/(\d+)$/.exec(r.headers.get("content-range") ?? "")?.[1];
			if (r.status !== 206 || (all && +all !== size)) { clearTimeout(timer); await r.body?.cancel(); if (r.status < 300) give("the file on the server is not the one this page knows"); (r.status < 500 && r.status !== 429 && r.status !== 408 ? give : die)(`the server answered ${r.status}`); }
			return r.body.pipeThrough(new TransformStream({ transform: (b, c) => { alive(); c.enqueue(b); }, flush: () => clearTimeout(timer), cancel: () => clearTimeout(timer) }));
		},
		pause: (n) => (n > TRIES ? null : WAIT * 2 ** n),
	}),
};

/** In a thread of its own (the browser inflates in the thread that asks for it): the chunks `left` of the piece `w`, out of its `bytes`, each only when its SHA-256 fits. */
async function* unpack({ w, bytes, left, total, unused }) {
	let k = 0; const body = new ReadableStream({ pull(c) { if (k < bytes.length) c.enqueue(bytes.subarray(k, k += 1 << 20)); else c.close(); } }), f = new Forward(inflated(body, w)), base = lead(w.bit).raw + w.drop;
	try {
		for (const i of left) { const at = (w.first + i) * CHUNK, b = await f.take(base + i * CHUNK, Math.min(CHUNK, total - at)); clear(b, at, unused); if (hex(await sha(b)) !== w.sums[i]) die("the recovery file is damaged"); yield { i, at, b }; }
	} finally { await f.close(); }
}
/** Such a thread: `ask(job, each)` hands each chunk of unpack() to `each`; what it cannot inflate is damaged. */
function thread() {
	const t = new Worker(import.meta.url, { type: "module", name: "gbos-unpack" }); let end = (_r) => {}, take = (_c) => {}, dead = null;
	t.onmessage = ({ data }) => { if (!data.chunk) return end(data); try { take(data.chunk); } catch (e) { take = () => {}; end({ error: e.message, final: true }); } }; // what cannot be written now cannot be written later
	t.onerror = (e) => { e.preventDefault?.(); end(dead = { error: `this browser did not start a thread: ${e.message || "no reason given"}`, final: true }); };
	return {
		ask: (unpack, each) => new Promise((res, rej) => { take = each; end = (r) => (r.end ? res() : rej(Object.assign(new Error(r.final ? r.error : "the recovery file is damaged"), { final: r.final }))); if (dead) return end(dead); t.postMessage({ unpack }, [unpack.bytes.buffer]); }),
		stop: () => { t.terminate(); end({ error: "stopped" }); },
	};
}

/**
 * The partitions of recovery-plan.ts, out of the pieces it names. Every 4 MiB of a partition has its SHA-256 in the plan and is
 * written only when it fits; what the plan has no piece for is zeros. Chunks that an earlier, interrupted import left are kept.
 */
async function pieces({ plan, ...job }) {
	const [kind] = Object.keys(job), from = sources[kind](job[kind], plan.size);
	const t0 = performance.now(), dir = await (await navigator.storage.getDirectory()).getDirectoryHandle(DIR, { create: true }), files = [], threads = [], stop = new AbortController(); let read = 0;
	const fileOf = (p) => `${p.name}.${p.unused ? "pack" : "img"}`; for await (const n of dir.keys()) if (!plan.parts.some((p) => fileOf(p) === n)) await dir.removeEntry(n); // image.json before anything is changed: what is left does not look whole. And an unfinished import of an earlier page has other names
	try {
		const parts = [], length = (p, i) => Math.min(CHUNK, p.size - i * CHUNK), todo = [], full = new Uint8Array(CHUNK).fill(1); let got = 0, total = 0, told = 0;
		// A partition with something `unused` in it gets a packed file, with a place for every chunk the plan has: known now, so that an interrupted import finds what it left.
		for (const [k, p] of plan.parts.entries()) {
			const pack = new Packed({ write: (b) => b.length }, p.unused); let n = p.size; if (!p.unused) pack.map = [[0, n, 0]];
			else { for (const w of plan.pieces.filter((w) => w.part === k).sort((a, b) => a.first - b.first)) for (let i = 0; i < atob(w.sums).length / 32; i++) pack.add(full.subarray(0, length(p, w.first + i)), (w.first + i) * CHUNK); n = pack.n; }
			const file = fileOf(p), h = pack.h = await (await dir.getFileHandle(file, { create: true })).createSyncAccessHandle(); files.push(h); const old = h.getSize() === n; if (!old) { h.truncate(0); size(h, n); } parts.push({ ...p, file, pack, h, old });
		}
		for (const w of plan.pieces) {
			const p = parts[w.part], { part, first, n, bit, end, drop } = w, raw = atob(w.sums), sums = Array.from({ length: raw.length / 32 }, (_, i) => hex(Uint8Array.from(raw.slice(i * 32, i * 32 + 32), (c) => c.charCodeAt(0)))), left = new Set(sums.keys());
			todo.push({ part, first, at: w.at, n, p, left, sums, w: { first, n, bit, end, drop, sums } });
		}
		const tell = (n) => { got += n; if (performance.now() - told > 100) { told = performance.now(); self.postMessage({ progress: Math.min(1, got / total) }); } }, covered = parts.map(() => new Map()); for (const w of todo) w.sums.forEach((_, i) => covered[w.part].set(w.first + i, w));
		for (const [k, p] of parts.entries()) for (let i = 0; p.old && i * CHUNK < p.size; i++) { // what is there already
			const b = p.pack.read(i * CHUNK, length(p, i)), w = covered[k].get(i); if (!new Uint32Array(b.buffer).some((x) => x)) continue;
			if (!w) p.pack.write(b.fill(0), i * CHUNK); else if (hex(await sha(b)) === w.sums[i - w.first]) w.left.delete(i - w.first);
		}
		for (const w of todo) if (w.left.size) total += w.n;
		const worker = async () => {
			const t = thread(); threads.push(t);
			for (let w; (w = todo.shift());) {
				if (!w.left.size) continue; let have = 0, bytes = new Uint8Array(w.n); // what a broken connection has brought stays
				for (let n = 0; w.left.size;) {
					const before = have;
					try {
						if (have < w.n) { const r = (await from.open(w.at + have, w.n - have, stop.signal)).getReader(); try { for (let x; have < w.n && !(x = await r.read()).done;) { bytes.set(x.value, have); have += x.value.length; read += x.value.length; tell(x.value.length); } } finally { void r.cancel().catch(() => {}); } }
						if (have < w.n) throw new TypeError("it ends early"); const job = { w: w.w, bytes, left: [...w.left], total: w.p.size, unused: w.p.unused }; bytes = null;
						await t.ask(job, ({ i, at, b }) => { w.p.pack.write(b, at); w.left.delete(i); });
					} catch (e) {
						if (!bytes) { tell(-w.n); have = 0; bytes = new Uint8Array(w.n); } if (e.final || stop.signal.aborted) throw e; n = have - before > CHUNK >> 2 ? 1 : n + 1; const ms = await from.pause(n);
						if (ms === null) throw e instanceof TypeError ? new Error(kind === "url" ? "the connection to the server failed" : "the recovery file is damaged") : e; await sleep(ms); if (stop.signal.aborted) throw e;
					}
				}
			}
		};
		const all = Array.from({ length: AT_ONCE }, worker); try { await Promise.all(all); } catch (e) { stop.abort(); for (const t of threads) t.stop(); await Promise.allSettled(all); throw e; }
		for (const p of parts) p.h.flush();
		const meta = { v: 2, parts: parts.map(({ name, size, stamp, kept, unused, file, pack }) => ({ name, size, stamp, kept, ...(unused ? { file, map: pack.map } : {}) })), source: { name: plan.name, size: plan.raw, from: kind }, read, ms: Math.round(performance.now() - t0) }, w = await (await dir.getFileHandle("image.json", { create: true })).createSyncAccessHandle();
		put(w, new TextEncoder().encode(JSON.stringify(meta)), 0); w.flush(); w.close(); return meta;
	} finally { for (const t of threads) t.stop(); for (const h of files) h.close(); }
}
/** What KNOWN leaves out of this file is not what unused() finds in it. */
class WrongList extends Error {}
self.onmessage = async (e) => {
	if (e.data.unpack) { try { for await (const chunk of unpack(e.data.unpack)) self.postMessage({ chunk }, [chunk.b.buffer]); self.postMessage({ end: true }); } catch (x) { self.postMessage({ error: String(x?.message ?? x) }); } return; }
	try { self.postMessage({ done: await (e.data.plan ? pieces(e.data) : run(e.data).catch((x) => { if (x instanceof WrongList) return run(e.data, false); throw x; })) }); } catch (x) { self.postMessage({ error: String(x?.message ?? x) }); }
};
