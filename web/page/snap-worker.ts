// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// snap-worker.ts: one worker of snap.ts's pool: writes the used 4 KiB pages of the machine's memory to its own OPFS file, or
// reads them back to their places. A file is the pages, back to back, then its runs: u32 pairs (first page, pages). Both have a
// checksum, made and compared while a block is in the CPU cache anyway: against damage, not against anyone who means to forge it.
const PAGE = 4096, SLAB = 512, TAKE = 4096; // pages per read or write, pages taken at a time (16 MiB)
const open = async (dir, file, create, mode) => { const h = await (await (await navigator.storage.getDirectory()).getDirectoryHandle(dir)).getFileHandle(file, { create }); return h.createSyncAccessHandle({ mode }); };
// The sum: eight 64-bit lanes a += word, b += a over each 64 bytes, in WebAssembly SIMD (about 100 GB/s; a plain loop makes 11).
// (func (export "s") (param $p i32) (param $end i32)): the lanes are kept at 0..127 of its memory "m", the bytes come from 65536 on.
// bench/snap-sum-test.mjs compares it with the plain loop.
const SUM = "AGFzbQEAAAABBgFgAn9/AAMCAQAFAwEAIQcJAgFtAgABcwAACucBAeQBAQh7QQD9AAQAIQJBAP0ABEAhBkEA/QAEECEDQQD9AARQIQdBAP0ABCAhBEEA/QAEYCEIQQD9AAQwIQVBAP0ABHAhCQNAIAIgAP0ABAD9zgEiAiAG/c4BIQYgAyAA/QAEEP3OASIDIAf9zgEhByAEIAD9AAQg/c4BIgQgCP3OASEIIAUgAP0ABDD9zgEiBSAJ/c4BIQkgAEHAAGoiACABSQ0AC0EAIAL9CwQAQQAgBv0LBEBBACAD/QsEEEEAIAf9CwRQQQAgBP0LBCBBACAI/QsEYEEAIAX9CwQwQQAgCf0LBHAL", BLOCK = 65536;
export function summed() {
	const { m, s } = new WebAssembly.Instance(new WebAssembly.Module(Uint8Array.from(atob(SUM), (c) => c.charCodeAt(0)))).exports as any, slab = new Uint8Array(m.buffer, BLOCK, SLAB * PAGE), lanes = new BigUint64Array(m.buffer, 0, 16);
	return { slab, add(n) { const end = (n + 63) & ~63; slab.fill(0, n, end); if (n) s(BLOCK, BLOCK + end); }, /** The sum so far, and from zero again. */ take() { let h = 0n; for (const v of lanes) { h = BigInt.asUintN(64, (h ^ v) * 0x9e3779b97f4a7c15n); h ^= h >> 32n; } lanes.fill(0n); return h.toString(16).padStart(16, "0"); } };
}
const zero = (w, i, end) => { for (; i < end; i += 8) if (w[i] | w[i + 1] | w[i + 2] | w[i + 3] | w[i + 4] | w[i + 5] | w[i + 6] | w[i + 7]) return false; return true; };
async function save({ dir, file, memory, free, pages, next }) {
	const f = await open(dir, file, true, "readwrite"), sum = summed(), slab = sum.slab, words = new Int32Array(memory.buffer, memory.byteOffset, memory.byteLength / 4), runs = []; let at = 0, n = 0, first = -1, last = -1;
	const put = (n) => { sum.add(n); if (f.write(slab.subarray(0, n), { at }) !== n) throw new Error("the browser has no more room for the saved machine"); at += n; };
	// Copies pages [first, last) into the slab, writing it out as it fills.
	const take = () => { for (let p = first; p < last;) { const k = Math.min(last - p, SLAB - n); slab.set(memory.subarray(p * PAGE, (p + k) * PAGE), n * PAGE); p += k; if ((n += k) === SLAB) { put(slab.length); n = 0; } } if (last > first) runs.push(first, last - first); first = last = -1; };
	try {
		f.truncate(0);
		for (let from; (from = Atomics.add(next, 0, TAKE)) < pages;) {
			for (let p = from, end = Math.min(from + TAKE, pages); p < end; p++) {
				if ((free && (free[p >> 3] >> (p & 7)) & 1) || zero(words, p * 1024, p * 1024 + 1024)) continue;
				if (p !== last) { if (first >= 0) take(); first = p; } last = p + 1;
			}
			if (first >= 0) take();
		}
		if (n) put(n * PAGE);
		const bytes = at, pagesSum = sum.take(), r = new Uint8Array(new Uint32Array(runs).buffer); for (let i = 0; i < r.length; i += slab.length) { const part = r.subarray(i, i + slab.length); slab.set(part); put(part.length); }
		f.flush(); return { bytes, runs: runs.length / 2, sum: `${sum.take()}-${pagesSum}` };
	} finally { f.close(); }
}
/** `sum`: what save() gave; without it nothing is compared (?sum=0, to measure what that costs). */
async function load({ dir, file, bytes, runs, memory, sum: want }) {
	const f = await open(dir, file, false, "read-only");
	try {
		if (f.getSize() !== bytes + runs * 8) throw new Error(`${file} has ${f.getSize()} bytes, not the ${bytes + runs * 8} it was saved with`);
		const sum = summed(), slab = sum.slab, r = new Uint32Array(runs * 2), raw = new Uint8Array(r.buffer); f.read(raw, { at: bytes });
		if (want) for (let i = 0; i < raw.length; i += slab.length) { const part = raw.subarray(i, i + slab.length); slab.set(part); sum.add(part.length); }
		const wrong = () => new Error(`${file} does not hold what was saved`); if (want && sum.take() !== want.split("-")[0]) throw wrong(); // before a page goes anywhere
		let at = 0, have = 0, got = 0;
		for (let i = 0; i < r.length; i += 2) for (let p = r[i], left = r[i + 1]; left;) {
			if (got === have) { have = Math.min(slab.length, bytes - at); if (!have || f.read(slab.subarray(0, have), { at }) !== have) throw new Error(`${file} ends early`); if (want) sum.add(have); at += have; got = 0; }
			const k = Math.min(left * PAGE, have - got); memory.set(slab.subarray(got, got + k), p * PAGE); got += k; p += k / PAGE; left -= k / PAGE;
		}
		if (want && sum.take() !== want.split("-")[1]) throw wrong(); return {};
	} finally { f.close(); }
}
if (typeof WorkerGlobalScope !== "undefined") self.onmessage = async (e) => { try { self.postMessage(await (e.data.t === "save" ? save : load)(e.data)); } catch (x) { self.postMessage({ error: String(x?.message ?? x) }); } };
