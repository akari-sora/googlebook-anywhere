// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// recovery-plan.mjs: makes page/recovery-plan.ts, which lets the page fetch the partitions it needs from the recovery file's own
// server, piece by piece, instead of the whole file.   node tools/recovery-plan.mjs RECOVERY.zip URL > page/recovery-plan.ts
//
// The disk image is one deflate stream. A piece starts at the head of one of its blocks, wherever that lies in a byte, and is
// inflated behind a made-up window of zeros (lead in page/import-worker.ts). What the stream repeats from before the piece comes
// out wrong, so every piece is tried here with the page's own code, from ever earlier blocks, until all its bytes are right. Where
// that needs a start too far back, the piece before goes on instead.
// The plan has offsets and hashes, and nothing of the image. Needs room for system_b (4.4 GB) in the temporary directory.
import { createHash } from "node:crypto";
import { closeSync, mkdtempSync, openAsBlob, openSync, readFileSync, readSync, rmSync, writeSync } from "node:fs";
import { stripTypeScriptTypes } from "node:module";
import os from "node:os";
import path from "node:path";

const [zip, url] = process.argv.slice(2), WANT = ["system_a", "system_ext_a", "product_a"], ALSO = ["system_b"], CHUNK = 4 << 20, PIECE = 8, NEAR = 512 << 10, FAR = 64 << 20; // how far before its first byte a piece may start
if (!url) { console.error("usage: recovery-plan.mjs RECOVERY.zip URL"); process.exit(2); }
const die = (m) => { throw new Error(m); }, say = (m) => console.error(m), sha = (b) => createHash("sha256").update(b).digest();
globalThis.self = {};
const page = await import(`data:text/javascript,${encodeURIComponent(stripTypeScriptTypes(readFileSync(path.join(import.meta.dirname, "../page/import-worker.ts"), "utf8")))}`);

/** A table from the next `max` bits to `value(symbol, length)`, for a canonical Huffman code. */
function table(lengths, value) {
	const max = Math.max(...lengths, 1), t = new Int32Array(1 << max), next = []; let code = 0; for (let l = 1; l <= max; l++) { next[l] = code; code = (code + lengths.filter((x) => x === l).length) << 1; }
	lengths.forEach((l, s) => { if (!l) return; let c = next[l]++, r = 0; for (let i = 0; i < l; i++) { r = (r << 1) | (c & 1); c >>= 1; } for (; r < t.length; r += 1 << l) t[r] = value(s, l); }); return t;
}
const LONG = [3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258], EXTRA = [0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0];
/** literal: length 1, no extra bits; end of block: length 0. Bits 0-3 the code's length, 4-7 the extra bits, from 8 the length. */
const literal = (s, l) => l | (s < 256 ? 1 << 8 : s === 256 ? 0 : (EXTRA[s - 257] << 4) | (LONG[s - 257] << 8)), distance = (s, l) => l | (s < 4 ? 0 : ((s >> 1) - 1) << 4);
/** One block's symbols. `s`: [next byte in b, bits held, how many, raw bytes]; false when `b` runs low before the block ends. */
function symbols(b, low, lit, dist, s) {
	let [p, hold, n, raw] = s; const lm = lit.length - 1, dm = dist.length - 1; let done = false;
	while (p < low) {
		while (n <= 24) { hold |= b[p++] << n; n += 8; }
		const e = lit[hold & lm]; if (!e) die("the deflate stream is damaged"); const c = e & 15, x = (e >> 4) & 15; hold >>>= c; n -= c;
		if (e >> 8 === 0) { done = true; break; } raw += (e >> 8) + (hold & ((1 << x) - 1)); hold >>>= x; n -= x;
		if (e >> 8 === 1) continue; // a literal; a copy has at least 3 bytes, and a distance behind it
		while (n <= 24) { hold |= b[p++] << n; n += 8; }
		const d = dist[hold & dm]; hold >>>= d & 15; n -= d & 15; while (n <= 24) { hold |= b[p++] << n; n += 8; } hold >>>= d >> 4; n -= d >> 4;
	}
	s[0] = p; s[1] = hold; s[2] = n; s[3] = raw; return done;
}
/** The head of every block of the deflate stream at `start`: [bits from there, raw bytes before it], as far as `until` raw bytes. */
function blocks(fd, start, until) {
	const b = Buffer.alloc((16 << 20) + 64), out = [], fixed = [table([...Array(144).fill(8), ...Array(112).fill(9), ...Array(24).fill(7), ...Array(8).fill(8)], literal), table(Array(30).fill(5), distance)];
	let base = start, fill = 0, last = 0, low = 0; const s = [0, 0, 0, 0];
	const more = () => { const k = Math.max(0, s[0] - 8); if (k > fill) { base += k; fill = 0; } else { b.copyWithin(0, k, fill); base += k; fill -= k; } s[0] -= k; for (let r; fill < b.length - 64 && (r = readSync(fd, b, fill, b.length - 64 - fill, base + fill));) fill += r; b.fill(0, fill, fill + 64); low = fill < b.length - 64 ? fill + 8 : fill - 512; };
	const bits = (k) => { while (s[2] < k) { s[1] |= b[s[0]++] << s[2]; s[2] += 8; } const v = s[1] & ((1 << k) - 1); s[1] >>>= k; s[2] -= k; return v; };
	const peek = () => { while (s[2] <= 24) { s[1] |= b[s[0]++] << s[2]; s[2] += 8; } return s[1]; };
	for (more(); ;) {
		if (s[0] > low - 1024) more(); const at = (base - start + s[0]) * 8 - s[2]; out.push([at, s[3]]); if (last || s[3] >= until) return out;
		last = bits(1); const type = bits(2);
		if (type === 0) { bits(s[2] & 7); s[0] -= s[2] >> 3; s[1] = s[2] = 0; const n = b.readUInt16LE(s[0]); if ((n ^ b.readUInt16LE(s[0] + 2)) !== 0xffff) die("the deflate stream is damaged"); s[0] += 4 + n; s[3] += n; continue; }
		if (type === 3) die("the deflate stream is damaged"); let t = fixed;
		if (type === 2) {
			const nl = bits(5) + 257, nd = bits(5) + 1, nc = bits(4) + 4, cl = Array(19).fill(0), l = []; for (let i = 0; i < nc; i++) cl[[16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15][i]] = bits(3);
			const ct = table(cl, (x, k) => k | (x << 4)), cm = ct.length - 1;
			while (l.length < nl + nd) { const e = ct[peek() & cm]; bits(e & 15); const x = e >> 4; if (x < 16) l.push(x); else { const v = x === 16 ? l.at(-1) : 0; for (let k = x === 16 ? 3 + bits(2) : x === 17 ? 3 + bits(3) : 11 + bits(7); k > 0; k--) l.push(v); } }
			t = [table(l.slice(0, nl), literal), table(l.slice(nl), distance)];
		}
		while (!symbols(b, low, t[0], t[1], s)) { if (fill < b.length - 64) die("the deflate stream ends early"); more(); }
	}
}

const file = await openAsBlob(zip), img = await page.image(file), tmp = mkdtempSync(path.join(os.tmpdir(), "gbos-plan-")), fd = openSync(zip, "r"); if (img.from !== "zip") die("not a zip file");
process.on("exit", () => rmSync(tmp, { recursive: true })); for (const k of ["SIGTERM", "SIGINT"]) process.on(k, () => process.exit(1));
const f = new page.Forward(img.stream), [base, end] = await page.superAt(f), lp = await page.logical(f, base, end), parts = [];
for (const name of [...WANT, ...ALSO]) { const p = lp.get(name) ?? die(`no ${name}`); if (p.list.length !== 1) die(`${name} is in ${p.list.length} pieces, this program knows one`); parts.push({ name, size: p.size, at: p.list[0].at }); }
for (const p of [...parts].sort((a, b) => a.at - b.at)) {
	const also = ALSO.includes(p.name), copy = also ? openSync(path.join(tmp, p.name), "w+") : 0, all = []; p.sums = []; say(`reading ${p.name}`);
	for (let at = 0; at < p.size; at += CHUNK) { const b = await f.take(p.at + at, Math.min(CHUNK, p.size - at)), h = sha(b); all.push(h); if (also) writeSync(copy, b, 0, b.length, at); else p.sums.push(b.some((x) => x) ? h : null); }
	p.stamp = sha(Buffer.concat(all)).toString("hex"); if (!also) continue;
	const read = (b, { at }) => readSync(copy, b, 0, b.length, at); p.unused = page.unused((at, n) => { const b = new Uint8Array(n); read(b, { at }); return b; });
	const kept = new page.Packed({ write: (b) => b.length }, p.unused);
	for (let at = 0; at < p.size; at += CHUNK) { const b = new Uint8Array(Math.min(CHUNK, p.size - at)); read(b, { at }); page.clear(b, at, p.unused); kept.add(b, at); p.sums.push(b.some((x) => x) ? sha(b) : null); }
	p.kept = kept.n; closeSync(copy);
}
await f.close(); const heads = blocks(fd, img.start, Math.max(...parts.map((p) => p.at + p.size))), pieces = []; say(`${heads.length} blocks`);
const last = (raw) => { let a = 0, b = heads.length; while (b - a > 1) { const m = (a + b) >> 1; if (heads[m][1] <= raw) a = m; else b = m; } return a; }; // the last head at or before `raw`
/** The piece of `parts[k]` with the chunks [i, j), read from heads[h] on; null when a byte of it comes out wrong. */
const piece = async (k, i, j, h) => {
	const p = parts[k], [bit, raw] = heads[h], at = img.start + Math.floor(bit / 8), drop = p.at + i * CHUNK - raw, [stop] = heads[last(Math.min(p.at + p.size, p.at + j * CHUNK) - 1) + 1] ?? die("the deflate stream ends early"), w = { part: k, first: i, at, n: img.start + Math.ceil(stop / 8) - at, bit: bit % 8, end: stop % 8, drop };
	const g = new page.Forward(page.inflated(file.slice(at, at + w.n).stream(), w)), skip = page.lead(w.bit).raw + drop;
	try { for (let c = i; c < j; c++) { const b = await g.take(skip + (c - i) * CHUNK, Math.min(CHUNK, p.size - c * CHUNK)); page.clear(b, c * CHUNK, p.unused); if (!sha(b).equals(p.sums[c])) return null; } } catch { return null; } finally { await g.close(); }
	return { ...w, sums: Buffer.concat(p.sums.slice(i, j)).toString("base64"), h, j };
};
for (const [k, p] of parts.entries()) for (let i = 0; i < p.sums.length;) {
	if (!p.sums[i]) { i++; continue; } let j = i, found = null; while (j < p.sums.length && p.sums[j] && j - i < PIECE) j++;
	const from = p.at + i * CHUNK, was = pieces.at(-1), next = was?.part === k && was.j === i; // the piece before can take this chunk too
	for (let h = last(from); h >= 0 && !found && from - heads[h][1] <= (next ? NEAR : FAR); h--) found = await piece(k, i, j, h);
	if (found) { pieces.push(found); i = j; continue; }
	if (!next) die(`${p.name}: no way in before byte ${from}`); pieces[pieces.length - 1] = (await piece(k, was.first, i + 1, was.h)) ?? die(`${p.name}: chunk ${i} does not come out right`); i++;
}
pieces.sort((a, b) => a.at - b.at); const { size } = file, spare = pieces.reduce((n, w) => n + w.drop, 0), line = (o) => `\t\t${JSON.stringify(o)},\n`;
say(`${pieces.length} pieces, ${pieces.reduce((n, w) => n + w.n, 0)} of ${size} bytes, ${spare} inflated for nothing; the largest has ${Math.max(...pieces.map((w) => w.j - w.first))} chunks`);
process.stdout.write(`// SPDX-License-Identifier: GPL-3.0-or-later\n// SPDX-FileCopyrightText: 2026 ImL1s\n// recovery-plan.ts: made by tools/recovery-plan.mjs, not by hand. Which bytes of the official recovery file the page fetches, and the\n// SHA-256 of every 4 MiB that must come out of them. Offsets and hashes only: nothing of the file itself.\nexport const PLAN = {\n\turl: ${JSON.stringify(url)}, size: ${size}, name: ${JSON.stringify(img.name)}, raw: ${img.size},\n\tparts: [\n${parts.map(({ name, size, stamp, kept, unused }) => line({ name, size, stamp, kept, unused })).join("")}\t],\n\tpieces: [\n${pieces.map(({ part, first, at, n, bit, end, drop, sums }) => line({ part, first, at, n, bit, end, drop, sums })).join("")}\t],\n};\n`);
