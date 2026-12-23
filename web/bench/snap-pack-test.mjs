// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// snap-pack-test.mjs: what snap-worker.ts does with each block of the saved memory (page/snap-pack.c, compiled into it), against plain code.
//   node web/bench/snap-pack-test.mjs        GBOS_WEB_DIR: another web/ to test (tests/web/mutate.py)   ZIG: a zig 0.16.0, to compile the C again
import { spawnSync } from "node:child_process"; import { mkdtempSync, readFileSync, writeFileSync } from "node:fs"; import { stripTypeScriptTypes } from "node:module"; import os from "node:os"; import path from "node:path";
const PAGE = path.join(process.env.GBOS_WEB_DIR ?? path.join(import.meta.dirname, ".."), "page"), T = mkdtempSync(path.join(os.tmpdir(), "pack-")), out = path.join(T, "w.mjs"), src = readFileSync(path.join(PAGE, "snap-worker.ts"), "utf8"); writeFileSync(out, stripTypeScriptTypes(src));
const { packer } = await import(out), z = packer(), M = (1n << 64n) - 1n, FULL = z.raw.length; let bad = 0; const is = (name, ok) => { console.log(ok ? "PASS" : "FAIL", name); if (!ok) bad++; };
let seed = 7; const rnd = (n) => { seed = (Math.imul(seed, 1103515245) + 12345) >>> 0; return Math.floor((seed / 2 ** 32) * n); }, noise = (n) => { const u = new Uint8Array(n); for (let i = 0; i < n; i += 65536) crypto.getRandomValues(u.subarray(i, i + 65536)); return u; }, same = (a, b) => Buffer.compare(a, b) === 0;

// --- the sum
const plain = (u) => { const w = new BigUint64Array(u.slice(0).buffer), a = Array(8).fill(0n), b = Array(8).fill(0n); for (let i = 0; i < w.length; i += 8) for (let k = 0; k < 8; k++) { a[k] = (a[k] + w[i + k]) & M; b[k] = (b[k] + a[k]) & M; } let h = 0n; for (const v of [...a, ...b]) { h = ((h ^ v) * 0x9e3779b97f4a7c15n) & M; h ^= h >> 32n; } return h.toString(16).padStart(16, "0"); };
const N = 40 * 4096, data = noise(N), of = (u) => { z.packed.set(u); z.add(u.length); return z.take(); }, good = of(data);
is("the sum is the same as the plain loop's", good === plain(data)); z.packed.set(data.subarray(0, 8192)); z.add(8192); z.packed.set(data.subarray(8192)); z.add(N - 8192); is("and the same in two blocks", z.take() === good);
let seen = 0; for (let k = 0; k < 2000; k++) { const c = data.slice(), i = k < 800 ? 7 + 8 * rnd(N / 8) : rnd(N); c[i] ^= 1 << (k & 7); seen += +(of(c) !== good); } is("one changed bit is seen, 2000 of 2000", seen === 2000);
const swap = data.slice(); swap.copyWithin(0, 4096, 8192); swap.set(data.subarray(0, 4096), 4096); is("two pages changed over", of(swap) !== good); const gone = data.slice(); gone.fill(0, 4096, 8192); is("a page of zeros", of(gone) !== good);

// --- pack and unpack
/** LZ4's block format as its description has it, byte by byte; null: not a whole block of n bytes. */
function reference(p, n) {
	const o = []; for (let i = 0; ;) {
		if (i >= p.length) return null; const t = p[i++]; let lit = t >> 4, len = t & 15, b; if (lit === 15) do { if (i >= p.length) return null; lit += b = p[i++]; } while (b === 255); if (i + lit > p.length || o.length + lit > n) return null;
		for (let k = 0; k < lit; k++) o.push(p[i++]); if (i === p.length) return o.length === n ? Uint8Array.from(o) : null; if (i + 2 > p.length) return null; const back = p[i] | (p[i + 1] << 8); i += 2; if (!back || back > o.length) return null;
		if (len === 15) do { if (i >= p.length) return null; len += b = p[i++]; } while (b === 255); len += 4; if (o.length + len > n) return null; for (let k = 0; k < len; k++) o.push(o[o.length - back]);
	}
}
const KINDS = { zeros: (n) => new Uint8Array(n), "one byte": (n) => new Uint8Array(n).fill(7), noise, "words that repeat": (n) => Uint8Array.from({ length: n }, (_, i) => (i % (3 + (i >> 9) % 40)) * 5), pointers: (n) => new Uint8Array(new BigUint64Array(n / 8 + 1).map(() => 0x7f3a00000000n + BigInt(rnd(4096) * 16)).buffer, 0, n), "noise with copies": (n) => { const u = noise(n); for (let i = 0; i < n / 300; i++) { const from = rnd(n), to = rnd(n), k = rnd(900); u.copyWithin(to, from, from + k); } return u; }, "noise, then zeros": (n) => { const u = noise(n); u.fill(0, n >> 1); return u; } };
const lengths = [1, 5, 12, 13, 14, 63, 64, 65, 4096, 12288, 65536 + 4096, FULL - 4096]; let small = 0;
for (const [kind, make] of Object.entries(KINDS)) {
	let ok = true; for (const n of lengths) { const u = make(n); z.raw.fill(0xee); z.raw.set(u); const k = z.pack(n), p = z.packed.slice(0, k); if (k > n || !z.packed.subarray(k, (k + 63) & ~63).every((x) => !x)) ok = false; if (k < n) { small++; if (n <= 70000 && !same(reference(p, n) ?? new Uint8Array(1), u)) ok = false; } z.raw.fill(0xdd); z.packed.set(p); if (!z.unpack(0, k, n) || !same(z.raw.subarray(0, n), u)) ok = false; } is(`${kind}: packed, read by plain code, and unpacked again, in ${lengths.length} lengths`, ok);
}
is("what repeats gets smaller", small >= 30); { const u = KINDS.pointers(FULL); z.raw.set(u); is("a block of pointers takes less than half", z.pack(FULL) < FULL / 2); z.raw.set(noise(FULL)); is("noise is kept as it is", z.pack(FULL) === FULL); }
{ // One copy in noise: what it saves is just what the block's own bytes cost, for some of these. Then it must be kept as it is.
	let ok = true, close = 0; for (let n = 60; n < 700; n += 7) for (let c = 4; c < 14; c++) { const u = noise(n); u.copyWithin(n - 20 - c, 3, 3 + c); z.raw.set(u); const k = z.pack(n), p = z.packed.slice(0, k); if (k > n || (k === n && !same(p, u))) ok = false; close += +(k === n - 1); z.raw.fill(0xdd); z.packed.set(p); if (!z.unpack(0, k, n) || !same(z.raw.subarray(0, n), u)) ok = false; }
	is(`a block that packs to its own length is kept as it is (${close} are one byte shorter)`, ok && close > 20);
}
const seq = (lit, back, len) => { const o = [], more = (n) => { for (; n >= 255; n -= 255) o.push(255); o.push(n); }; o.push((Math.min(lit.length, 15) << 4) | (back ? Math.min(len - 4, 15) : 0)); if (lit.length >= 15) more(lit.length - 15); o.push(...lit); if (back) { o.push(back & 255, back >> 8); if (len - 4 >= 15) more(len - 19); } return o; };
{ let ok = true, n = 0; for (let back = 1; back <= 40; back++) for (const len of [4, 5, 15, 16, 17, 18, 19, 31, 33, 64, 273, 274, 275, 700]) { const p = Uint8Array.from([...seq(noise(back + (len & 7)), back, len), ...seq([1, 2, 3, 4, 5], 0, 0)]), size = back + (len & 7) + len + 5; if (p.length === size) continue; const want = reference(p, size); z.raw.fill(0xdd); z.packed.set(p); if (!want || !z.unpack(0, p.length, size) || !same(z.raw.subarray(0, size), want)) ok = false; n++; } is(`a copy from every short distance, ${n} of them`, ok); }
{ // Damaged blocks: what plain code refuses is refused, what it reads is read the same, and nothing outside of `raw` changes.
	const all = new Uint8Array(z.raw.buffer), from = z.raw.byteOffset, to = from + FULL + 64, n = 12288, blocks = ["words that repeat", "pointers", "noise with copies"].map((k) => { z.raw.set(KINDS[k](n)); const l = z.pack(n); return z.packed.slice(0, l); }), was = all.slice(); let ok = true, refused = 0; const TRIES = 6000;
	for (let i = 0; i < TRIES; i++) { const p = blocks[i % 3].slice(0, i % 5 ? undefined : 1 + rnd(blocks[i % 3].length - 1)); for (let k = 1 + rnd(3); k; k--) p[rnd(p.length)] = rnd(4) ? rnd(256) : 255; const want = p.length === n ? p : reference(p, n), at = z.packed.byteOffset; all.set(p, at); const got = z.unpack(0, p.length, n); all.set(was.subarray(at, at + p.length), at); refused += +!got; if (got !== !!want || (got && !same(z.raw.subarray(0, n), want))) ok = false; }
	is(`${TRIES} damaged blocks: refused where plain code refuses them (${refused}), else the same bytes`, ok && refused > 1000); is("and nothing was written outside", same(all.subarray(0, from), was.subarray(0, from)) && same(all.subarray(to), was.subarray(to)));
}
const zig = process.env.ZIG, wasm = path.join(T, "p.wasm");
if (!zig) console.log("SKIP snap-pack.c against the base64 in snap-worker.ts: no ZIG given"); else { const cmd = /zig cc (.*?)(?: -o snap-pack\.wasm)/s.exec(readFileSync(path.join(PAGE, "snap-pack.c"), "utf8"))[1].replace(/\n\/\/\s*/g, " ").split(/\s+/), r = spawnSync(zig, ["cc", ...cmd, "-o", wasm, path.join(PAGE, "snap-pack.c")], { encoding: "utf8" }); is("snap-pack.c is the base64 in snap-worker.ts", r.status === 0 && readFileSync(wasm).toString("base64") === /const PACK = "([^"]+)"/.exec(src)?.[1]); if (r.status) console.log(r.stderr); }
process.exit(bad ? 1 : 0);
