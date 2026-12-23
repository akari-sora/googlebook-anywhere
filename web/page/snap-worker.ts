// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// snap-worker.ts: one worker of snap.ts's pool: writes the used 4 KiB pages of the machine's memory to its own OPFS file, or
// reads them back to their places. A file is the pages in blocks of up to 512, each packed by itself (LZ4: about 2.5 times smaller, so
// less to keep and, above all, less to read from the disk on the next visit), then its map: the runs, u32 pairs (first page, pages), and
// the bytes of each block. Both have a checksum, made and compared while a block is in the CPU cache anyway: against damage, not
// against anyone who means to forge it.
const PAGE = 4096, SLAB = 512, TAKE = 4096, FULL = SLAB * PAGE, ROOM = 4 << 20; // pages in a block, pages taken at a time (16 MiB), bytes of a block, bytes read at a time
const open = async (dir, file, create, mode) => { const h = await (await (await navigator.storage.getDirectory()).getDirectoryHandle(dir)).getFileHandle(file, { create }); return h.createSyncAccessHandle({ mode }); };
// Pack, unpack and the sum (eight 64-bit lanes a += word, b += a over each 64 bytes): snap-pack.c, compiled to WebAssembly SIMD. bench/snap-pack-test.mjs
// compares it with plain code.
const PACK = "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";
const even = (n) => (n + 63) & ~63; // a block in the file ends at a multiple of 64 bytes, as the sum wants it
export function packer() {
	const x = new WebAssembly.Instance(new WebAssembly.Module(Uint8Array.from(atob(PACK), (c) => c.charCodeAt(0)))).exports as any, all = x.memory.buffer, PACKED = x.packed.value, raw = new Uint8Array(all, x.raw.value, FULL), packed = new Uint8Array(all, PACKED, ROOM), lanes = new BigUint64Array(all, x.lanes.value, 16);
	return {
		raw, packed,
		/** The first n bytes of `raw` into `packed`: how many bytes they are there; n when they do not get smaller. Zeros follow up to the next multiple of 64. */
		pack(n) { let k = x.pack(PACKED, n); if (!k) packed.set(raw.subarray(0, (k = n))); packed.fill(0, k, even(k)); return k; },
		/** The k bytes at `at` of `packed` into `raw`: false when they do not give n bytes. */
		unpack(at, k, n) { if (k === n) { raw.set(packed.subarray(at, at + n)); return true; } return x.unpack(PACKED + at, k, n) === 1; },
		/** Counts the first n bytes of `packed`, a multiple of 64. */
		add(n) { x.sum(PACKED, n); }, /** The sum so far, and from zero again. */ take() { let h = 0n; for (const v of lanes) { h = BigInt.asUintN(64, (h ^ v) * 0x9e3779b97f4a7c15n); h ^= h >> 32n; } lanes.fill(0n); return h.toString(16).padStart(16, "0"); },
	};
}
const zero = (w, i, end) => { for (; i < end; i += 8) if (w[i] | w[i + 1] | w[i + 2] | w[i + 3] | w[i + 4] | w[i + 5] | w[i + 6] | w[i + 7]) return false; return true; };
async function save({ dir, file, memory, free, pages, next }) {
	const f = await open(dir, file, true, "readwrite"), z = packer(), slab = z.raw, words = new Int32Array(memory.buffer, memory.byteOffset, memory.byteLength / 4), runs = [], sizes = []; let at = 0, n = 0, first = -1, last = -1, held = 0;
	const write = (n) => { z.add(n); if (f.write(z.packed.subarray(0, n), { at }) !== n) throw new Error("the browser has no more room for the saved machine"); at += n; };
	const put = (n) => { const k = z.pack(n); sizes.push(k); held += n; write(even(k)); };
	// Copies pages [first, last) into the slab, writing it out as it fills.
	const take = () => { for (let p = first; p < last;) { const k = Math.min(last - p, SLAB - n); slab.set(memory.subarray(p * PAGE, (p + k) * PAGE), n * PAGE); p += k; if ((n += k) === SLAB) { put(FULL); n = 0; } } if (last > first) runs.push(first, last - first); first = last = -1; };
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
		const blocks = z.take(), map = new Uint8Array(new Uint32Array([...runs, ...sizes]).buffer); for (let i = 0; i < map.length; i += ROOM) { const part = map.subarray(i, i + ROOM); z.packed.set(part); z.packed.fill(0, part.length, even(part.length)); write(even(part.length)); }
		f.flush(); return { bytes: at, held, runs: runs.length / 2, blocks: sizes.length, sum: `${z.take()}-${blocks}` };
	} finally { f.close(); }
}
/** The arguments are what save() gave; without `sum` nothing is compared (?sum=0, to measure what that costs). */
async function load({ dir, file, bytes, held, runs, blocks, memory, sum: want }) {
	const f = await open(dir, file, false, "read-only");
	try {
		if (f.getSize() !== bytes) throw new Error(`${file} has ${f.getSize()} bytes, not the ${bytes} it was saved with`);
		const z = packer(), slab = z.raw, map = new Uint32Array(runs * 2 + blocks), raw = new Uint8Array(map.buffer), wrong = () => new Error(`${file} does not hold what was saved`); let at = bytes - even(raw.length);
		for (let i = 0; i < raw.length; i += ROOM) { const n = Math.min(ROOM, raw.length - i); if (f.read(z.packed.subarray(0, even(n)), { at: at + i }) !== even(n)) throw new Error(`${file} ends early`); if (want) z.add(even(n)); raw.set(z.packed.subarray(0, n), i); }
		if (want && z.take() !== want.split("-")[0]) throw wrong(); // before a page goes anywhere
		const sizes = map.subarray(runs * 2), end = at; at = 0; let b = 0, ahead = 0, here = 0, have = 0, got = 0, left = held;
		/** The next block into the slab; as many as fit are read from the file at once. */
		const next = () => {
			if (here === ahead) { ahead = here = 0; for (let i = b; i < blocks && ahead + even(sizes[i]) <= ROOM; i++) ahead += even(sizes[i]); if (!ahead || at + ahead > end || f.read(z.packed.subarray(0, ahead), { at }) !== ahead) throw new Error(`${file} ends early`); if (want) z.add(ahead); at += ahead; }
			have = Math.min(FULL, left); if (!z.unpack(here, sizes[b], have)) throw wrong(); here += even(sizes[b++]); left -= have; got = 0;
		};
		for (let i = 0; i < runs * 2; i += 2) for (let p = map[i], n = map[i + 1]; n;) { if (got === have) next(); const k = Math.min(n * PAGE, have - got); memory.set(slab.subarray(got, got + k), p * PAGE); got += k; p += k / PAGE; n -= k / PAGE; }
		if (want && z.take() !== want.split("-")[1]) throw wrong(); return {};
	} finally { f.close(); }
}
if (typeof WorkerGlobalScope !== "undefined") self.onmessage = async (e) => { try { self.postMessage(await (e.data.t === "save" ? save : load)(e.data)); } catch (x) { self.postMessage({ error: String(x?.message ?? x) }); } };
