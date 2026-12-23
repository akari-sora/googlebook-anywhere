// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// erofs.mjs: read an erofs image without mounting it, and write a plain one. It works the same on every system, needs only
// Node.js, and is written from the format's documentation: compact and extended inodes, plain and inline data, both
// kinds of cluster index with big clusters, fragments, and zstd. Anything else stops with a message; nothing is guessed.
import { closeSync, openSync, readSync } from "node:fs";
import { zstdDecompressSync } from "node:zlib";
const die = (m) => { throw new Error(`erofs: ${m}`); };
const align = (n, a) => Math.ceil(n / a) * a, dv = (b) => new DataView(b.buffer, b.byteOffset, b.byteLength), u64 = (d, o) => Number(d.getBigUint64(o, true));
const PREFIX = { 1: "user.", 2: "system.posix_acl_access", 3: "system.posix_acl_default", 4: "trusted.", 6: "security." };
export const TYPES = { 0x8000: "file", 0x4000: "dir", 0xa000: "link", 0x2000: "char", 0x6000: "block", 0x1000: "fifo", 0xc000: "socket" };

export class Erofs {
	constructor(path) {
		this.fd = openSync(path, "r"); const s = dv(this.at(1024, 128)); if (s.getUint32(0, true) !== 0xe0f5e1e2) die(`${path} is not an erofs image`);
		this.bs = 2 ** s.getUint8(12); this.meta = s.getUint32(40, true) * this.bs; this.shared = s.getUint32(44, true) * this.bs; this.root = s.getUint16(14, true); this.incompat = s.getUint32(80, true); this.packed = u64(s, 96);
		if (s.getUint8(91)) die("long attribute prefixes are not supported"); if (this.incompat & ~0x3f) die(`unknown features 0x${this.incompat.toString(16)}`);
	}
	close() { closeSync(this.fd); }
	/** `n` bytes of the image at `off`. */
	at(off, n) { const b = Buffer.alloc(n); let k = 0; while (k < n) { const r = readSync(this.fd, b, k, n - k, off + k); if (!r) break; k += r; } return b; }
	inode(nid) {
		const pos = this.meta + nid * 32, b = this.at(pos, 64), d = dv(b), f = d.getUint16(0, true), long = f & 1, icount = d.getUint16(2, true), mode = d.getUint16(4, true), head = long ? 64 : 32, xsize = icount ? 12 + 4 * (icount - 1) : 0;
		return { nid, pos, mode, type: TYPES[mode & 0xf000] ?? die(`inode ${nid} has mode ${mode.toString(8)}`), layout: (f >> 1) & 7, size: long ? u64(d, 8) : d.getUint32(8, true), raw: d.getUint32(16, true), uid: long ? d.getUint32(24, true) : d.getUint16(24, true), gid: long ? d.getUint32(28, true) : d.getUint16(26, true), xat: pos + head, xsize, body: pos + head + xsize };
	}
	/** An inode's extended attributes: { name: Buffer }. */
	xattrs(i) {
		const out = {}; if (!i.xsize) return out; const b = this.at(i.xat, i.xsize), n = b[4];
		const one = (b, o) => { const nl = b[o], idx = b[o + 1], vl = b.readUInt16LE(o + 2); out[(PREFIX[idx] ?? die(`attribute prefix ${idx}`)) + b.toString("latin1", o + 4, o + 4 + nl)] = Buffer.from(b.subarray(o + 4 + nl, o + 4 + nl + vl)); return align(4 + nl + vl, 4); };
		for (let k = 0; k < n; k++) { const at = this.shared + 4 * b.readUInt32LE(12 + 4 * k), h = this.at(at, 4); one(this.at(at, 4 + h[0] + h.readUInt16LE(2)), 0); }
		for (let o = 12 + 4 * n; o + 4 <= b.length;) { if (!b.readUInt32LE(o)) break; o += one(b, o); }
		return out;
	}
	/** All of a file's (or link's, or directory's) bytes. */
	data(i) {
		if (!i.size) return Buffer.alloc(0);
		if (i.layout === 0) return this.at(i.raw * this.bs, i.size);
		if (i.layout === 2) { const whole = Math.floor(i.size / this.bs) * this.bs; return Buffer.concat([this.at(i.raw * this.bs, whole), this.at(i.body, i.size - whole)]); }
		if (i.layout !== 3 && i.layout !== 1) die(`inode ${i.nid}: layout ${i.layout} is not supported`);
		const out = Buffer.alloc(i.size); for (const x of this.extents(i)) x.copy(out); return out;
	}
	/** The compressed extents of an inode: { la, len, pa, plen, copy(out) }. */
	extents(i) {
		const hat = align(i.body, 8), h = dv(this.at(hat, 8)), bits = 12 + (h.getUint8(7) & 15), lc = 1 << bits; if (this.bs !== 4096) die("only blocks of 4096 bytes are supported");
		if (h.getUint8(7) & 0x80) { const off = Number(h.getBigUint64(0, true) & 0x7fffffffffffffffn); return [{ la: 0, len: i.size, pa: -1, plen: 0, copy: (out) => this.fragment(off, i.size).copy(out, 0) }]; }
		const advise = h.getUint16(4, true), alg = h.getUint8(6), fragOff = h.getUint32(0, true), big = advise & 2, base = hat + 8, total = Math.ceil(i.size / lc); if (advise & ~0x37) die(`inode ${i.nid}: cluster features 0x${advise.toString(16)} are not supported`);
		const full = i.layout === 1 ? this.at(base + 8, 8 * total) : null, first4 = Math.min(((32 - (base % 32)) / 4) & 7, total), mid2 = advise & 1 && first4 < total ? Math.floor((total - first4) / 16) * 16 : 0, idx = this.at(base, 4 * first4 + 2 * mid2 + align(4 * (total - first4 - mid2), 8) + 32), lobits = Math.max(bits, 12), D0 = 1 << 11;
		const entry = (n) => {
			if (full) { const o = 8 * n, type = full.readUInt16LE(o) & 3, delta = full.readUInt16LE(o + 4); return type === 2 ? { type, blocks: delta & D0 ? delta & ~D0 : 0 } : { type, ofs: full.readUInt16LE(o + 2), pblk: full.readUInt32LE(o + 4) }; }
			let pos, sh, v; if (n < first4) { pos = 4 * n; sh = 2; v = 2; } else if (n < first4 + mid2) { pos = 4 * first4 + 2 * (n - first4); sh = 1; v = 16; } else { pos = 4 * first4 + 2 * mid2 + 4 * (n - first4 - mid2); sh = 2; v = 2; }
			const size = v << sh, abs = base + pos, start = pos - (abs % size), eb = ((size - 4) * 8) / v; let k = (pos - start) >> sh;
			const dec = (j) => { const p = eb * j, w = Number((idx.readBigUInt64LE(Math.min(start + (p >> 3), idx.length - 8)) >> BigInt((p & 7) + 8 * Math.max(0, start + (p >> 3) - (idx.length - 8)))) & 0xffffffffn); return [w & ((1 << lobits) - 1), (w >>> lobits) & 3]; };
			let [lo, type] = dec(k); if (type === 2) return { type, blocks: lo & D0 ? lo & ~D0 : 0 };
			const ofs = lo; let nblk; if (!big) { nblk = 1; while (k > 0) { --k; const [l, t] = dec(k); if (t === 2) k -= l; if (k >= 0) ++nblk; } }
			else { nblk = 0; while (k > 0) { --k; const [l, t] = dec(k); if (t === 2) { if (l & D0) { --k; nblk += l & ~D0; continue; } k -= l - 2; continue; } ++nblk; } }
			return { type, ofs, pblk: idx.readUInt32LE(start + size - 4) + nblk };
		};
		const es = Array.from({ length: total }, (_, n) => entry(n)), heads = es.flatMap((e, n) => (e.type === 2 ? [] : [{ ...e, n, la: n * lc + e.ofs }])).filter((e) => e.la < i.size), out = [];
		heads.forEach((e, k) => {
			const end = heads[k + 1]?.la ?? i.size, len = end - e.la, last = k === heads.length - 1;
			if (last && advise & 0x20) { out.push({ la: e.la, len, pa: -1, plen: 0, copy: (o) => this.fragment(fragOff, len).copy(o, e.la) }); return; }
			const blocks = es[e.n + 1]?.type === 2 && es[e.n + 1].blocks ? es[e.n + 1].blocks : lc / this.bs, pa = e.pblk * this.bs, plen = blocks * this.bs;
			out.push({ la: e.la, len, pa, plen, copy: (o) => {
				const b = this.at(pa, plen);
				if (e.type === 0) { if (advise & 0x10) { const from = e.la % this.bs; for (let q = 0; q < len; q++) o[e.la + q] = b[(from + q) % plen]; } else b.copy(o, e.la, 0, len); return; }
				const a = e.type === 3 ? alg >> 4 : alg & 15; if (a !== 3) die(`inode ${i.nid}: compression ${a} is not supported`);
				let z = 0; while (z < b.length && !b[z]) z++; const d = zstdDecompressSync(b.subarray(z)); if (d.length < len) die(`inode ${i.nid}: a cluster gives ${d.length} bytes, not ${len}`); d.copy(o, e.la, 0, len);
			} });
		});
		return out;
	}
	fragment(off, n) { this.frags ??= this.data(this.inode(this.packed)); return this.frags.subarray(off, off + n); }
	list(i) {
		const b = this.data(i), names = [];
		for (let o = 0; o < b.length; o += this.bs) {
			const c = b.subarray(o, o + this.bs), count = c.readUInt16LE(8) / 12;
			for (let k = 0; k < count; k++) { const from = c.readUInt16LE(k * 12 + 8), to = k + 1 < count ? c.readUInt16LE(k * 12 + 20) : c.length; names.push({ nid: Number(c.readBigUInt64LE(k * 12)), name: c.toString("utf8", from, to).replace(/\0.*$/s, "") }); }
		}
		return names.filter((e) => e.name !== "." && e.name !== "..");
	}
	/** Every path below `nid` in order: { path, inode }. */
	*walk(nid = this.root, path = "") { const i = this.inode(nid); yield { path: path || "/", inode: i }; if (i.type === "dir") for (const e of this.list(i)) yield* this.walk(e.nid, `${path}/${e.name}`); }
}

if (process.argv[1] === import.meta.filename) {
	const [cmd, image, ...rest] = process.argv.slice(2), usage = "usage: erofs.mjs list IMAGE | cat IMAGE PATH"; if (!image) { console.error(usage); process.exit(2); }
	const e = new Erofs(image);
	if (cmd === "list") for (const { path, inode: i } of e.walk()) console.log([i.type, (i.mode & 0o7777).toString(8), i.uid, i.gid, i.size, (e.xattrs(i)["security.selinux"] ?? "").toString("latin1").replace(/\0$/, ""), path, i.type === "link" ? e.data(i).toString() : ""].join("\t"));
	else if (cmd === "cat") { for (const { path, inode } of e.walk()) if (path === rest[0]) process.stdout.write(e.data(inode)); }
	else { console.error(usage); process.exit(2); }
}
