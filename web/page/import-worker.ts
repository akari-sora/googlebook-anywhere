// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// import-worker.ts: the user's own official recovery file (the download's .zip, or the disk image in it) to the partitions
// the page boots, in this browser's private storage (OPFS). The file is streamed: inflated, its GPT read, the "super"
// partition's logical-partition metadata read and checked, and only the wanted partitions written; reading ends at the last
// byte they need. Nothing leaves the browser. image.json is written last: without it there is no imported image.
const DIR = "gbos-img", CHUNK = 4 << 20, die = (m) => { throw new Error(m); };
const hex = (b) => [...new Uint8Array(b)].map((x) => x.toString(16).padStart(2, "0")).join(""), sha = (b) => crypto.subtle.digest("SHA-256", b);
const view = (b) => new DataView(b.buffer, b.byteOffset, b.byteLength), u64 = (d, o) => Number(d.getBigUint64(o, true));
const bytes = async (file, from, to) => new Uint8Array(await file.slice(from, to).arrayBuffer());
const same = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);

/** The disk image in `file` as a stream: the file itself (a GPT disk), or the largest member of a zip, inflated. */
async function image(file) {
	if (new TextDecoder().decode(await bytes(file, 512, 520)) === "EFI PART") return { name: file.name, size: file.size, stream: file.stream(), from: "disk" };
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
	return { name: best.name, size: best.size, stream: best.method ? body.pipeThrough(new DecompressionStream("deflate-raw")) : body, from: "zip" };
}

/** Forward-only reads of a stream. */
class Forward {
	pos = 0; cur = new Uint8Array(0); constructor(s) { this.r = s.getReader(); }
	/** The next bytes, at most `most`, or null at the end; `pos` moves past them. */
	async next(most) { if (!this.cur.length) { const { done, value } = await this.r.read(); if (done) return null; this.cur = value; } const b = this.cur.subarray(0, most); this.cur = this.cur.subarray(b.length); this.pos += b.length; return b; }
	async skipTo(off) { if (off < this.pos) die("the disk image's layout is not in reading order"); while (this.pos < off) if (!(await this.next(off - this.pos))) die("the disk image ends early"); }
	async take(off, n) { await this.skipTo(off); const out = new Uint8Array(n); for (let k = 0; k < n;) { const b = await this.next(n - k); if (!b) die("the disk image ends early"); out.set(b, k); k += b.length; } return out; }
	close() { return this.r.cancel().catch(() => {}); }
}

async function superAt(f) {
	const h = await f.take(512, 92); if (new TextDecoder().decode(h.subarray(0, 8)) !== "EFI PART") die("the disk image has no partition table");
	const d = view(h), n = d.getUint32(80, true), size = d.getUint32(84, true), t = await f.take(u64(d, 72) * 512, n * size), v = view(t);
	for (let i = 0; i < n; i++) { const o = i * size; if (new TextDecoder("utf-16le").decode(t.subarray(o + 56, o + 128)).replace(/\0.*$/, "") === "super") return [u64(v, o + 32) * 512, (u64(v, o + 40) + 1) * 512]; }
	die("the disk image has no \"super\" partition: not an Android disk");
}

/** name -> [{ at, n, to }]: byte ranges of the disk, and where each goes in the partition. */
async function logical(f, base, end) {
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
/** Copies `from` (`size` bytes) to `to` without the ranges `skip`, which read as zeros there; the bytes written. */
export function copyBut(from, to, size, skip) {
	let n = 0, at = 0; to.truncate(size);
	for (const [a, b] of [...skip, [size, size]]) { for (; at < a; at += CHUNK) { const c = new Uint8Array(Math.min(CHUNK, a - at)); from.read(c, { at }); if (c.some((x) => x)) { if (to.write(c, { at }) !== c.length) die("this browser has no more room for the image"); n += c.length; } } at = b; }
	return n;
}

async function run({ file, want, also = [] }) {
	const t0 = performance.now(), img = await image(file), f = new Forward(img.stream), root = await navigator.storage.getDirectory(), files = [];
	try { await root.removeEntry(DIR, { recursive: true }); } catch (e) { if (e?.name !== "NotFoundError") throw e; }
	const dir = await root.getDirectoryHandle(DIR, { create: true });
	try {
		const [base, end] = await superAt(f), parts = await logical(f, base, end), jobs = [];
		for (const name of [...want, ...also.filter((x) => parts.get(x)?.size)]) {
			const p = parts.get(name) ?? die(`this image has no ${name} (it has ${[...parts.keys()].join(", ")})`), h = await (await dir.getFileHandle(`${name}.${want.includes(name) ? "img" : "part"}`, { create: true })).createSyncAccessHandle(); files.push(h);
			h.truncate(p.size); const o = { name, size: p.size, h, open: new Map(), sums: new Array(Math.ceil(p.size / CHUNK)) }; for (const x of p.list) jobs.push({ ...x, o });
		}
		jobs.sort((a, b) => a.at - b.at); const total = jobs.reduce((n, j) => n + j.n, 0), busy = new Set(); let got = 0, told = 0;
		const outs = [...new Set(jobs.map((j) => j.o))];
		const flush = async (o, i, b) => {
			if (b.some((x) => x)) { if (o.h.write(b, { at: i * CHUNK }) !== b.length) die("this browser has no more room for the image"); } // zeros are there already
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
		for (const o of outs) if (!want.includes(o.name)) {
			const h = await (await dir.getFileHandle(`${o.name}.img`, { create: true })).createSyncAccessHandle(); files.push(h);
			done.find((d) => d.name === o.name).kept = copyBut(o.h, h, o.size, unused((at, n) => { const b = new Uint8Array(n); o.h.read(b, { at }); return b; })); h.flush(); o.h.close(); await dir.removeEntry(`${o.name}.part`);
		}
		const meta = { v: 1, parts: done, source: { name: img.name, size: img.size, from: img.from }, read: f.pos, ms: Math.round(performance.now() - t0) }, w = await (await dir.getFileHandle("image.json", { create: true })).createSyncAccessHandle();
		w.write(new TextEncoder().encode(JSON.stringify(meta))); w.flush(); w.close(); return meta;
	} finally { for (const h of files) h.close(); await f.close(); }
}
self.onmessage = async (e) => { try { self.postMessage({ done: await run(e.data) }); } catch (x) { self.postMessage({ error: String(x?.message ?? x) }); } };
