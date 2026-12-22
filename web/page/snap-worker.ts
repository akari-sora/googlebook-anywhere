// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// snap-worker.ts: one worker of snap.ts's pool: writes the used 4 KiB pages of the machine's memory to its own OPFS file, or
// reads them back to their places. A file is the pages, back to back, then its runs: u32 pairs (first page, pages).
const PAGE = 4096, SLAB = 512, TAKE = 4096; // pages per read or write, pages taken at a time (16 MiB)
const open = async (dir, file, create, mode) => { const h = await (await (await navigator.storage.getDirectory()).getDirectoryHandle(dir)).getFileHandle(file, { create }); return h.createSyncAccessHandle({ mode }); };
const zero = (w, i, end) => { for (; i < end; i += 8) if (w[i] | w[i + 1] | w[i + 2] | w[i + 3] | w[i + 4] | w[i + 5] | w[i + 6] | w[i + 7]) return false; return true; };
async function save({ dir, file, memory, free, pages, next }) {
	const f = await open(dir, file, true, "readwrite"), slab = new Uint8Array(SLAB * PAGE), words = new Int32Array(memory.buffer, memory.byteOffset, memory.byteLength / 4), runs = []; let at = 0, n = 0, first = -1, last = -1;
	const put = (v) => { if (f.write(v, { at }) !== v.length) throw new Error("the browser has no more room for the saved machine"); at += v.length; };
	// Copies pages [first, last) into the slab, writing it out as it fills.
	const take = () => { for (let p = first; p < last;) { const k = Math.min(last - p, SLAB - n); slab.set(memory.subarray(p * PAGE, (p + k) * PAGE), n * PAGE); p += k; if ((n += k) === SLAB) { put(slab); n = 0; } } if (last > first) runs.push(first, last - first); first = last = -1; };
	try {
		f.truncate(0);
		for (let from; (from = Atomics.add(next, 0, TAKE)) < pages;) {
			for (let p = from, end = Math.min(from + TAKE, pages); p < end; p++) {
				if ((free && (free[p >> 3] >> (p & 7)) & 1) || zero(words, p * 1024, p * 1024 + 1024)) continue;
				if (p !== last) { if (first >= 0) take(); first = p; } last = p + 1;
			}
			if (first >= 0) take();
		}
		if (n) put(slab.subarray(0, n * PAGE));
		const bytes = at; put(new Uint8Array(new Uint32Array(runs).buffer)); f.flush(); return { bytes, runs: runs.length / 2 };
	} finally { f.close(); }
}
async function load({ dir, file, bytes, runs, memory }) {
	const f = await open(dir, file, false, "read-only");
	try {
		if (f.getSize() !== bytes + runs * 8) throw new Error(`${file} has ${f.getSize()} bytes, not the ${bytes + runs * 8} it was saved with`);
		const r = new Uint32Array(runs * 2), slab = new Uint8Array(SLAB * PAGE); f.read(new Uint8Array(r.buffer), { at: bytes }); let at = 0, have = 0, got = 0;
		for (let i = 0; i < r.length; i += 2) for (let p = r[i], left = r[i + 1]; left;) {
			if (got === have) { have = Math.min(slab.length, bytes - at); if (!have || f.read(slab.subarray(0, have), { at }) !== have) throw new Error(`${file} ends early`); at += have; got = 0; }
			const k = Math.min(left * PAGE, have - got); memory.set(slab.subarray(got, got + k), p * PAGE); got += k; p += k / PAGE; left -= k / PAGE;
		}
		return {};
	} finally { f.close(); }
}
self.onmessage = async (e) => { try { self.postMessage(await (e.data.t === "save" ? save : load)(e.data)); } catch (x) { self.postMessage({ error: String(x?.message ?? x) }); } };
