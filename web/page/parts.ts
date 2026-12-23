// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// parts.ts: the open-source files the machine boots from beside your image, when the page comes from a web address: fetched
// once in pieces, each checked by SHA-256, and kept in this browser. An interrupted download goes on with the next piece.
export type Part = { file: string; bytes: number; pieces: { url: string; bytes: number; sha256: string }[] };
const DIR = "gbos-parts", hex = (b: ArrayBuffer) => Array.from(new Uint8Array(b), (x) => x.toString(16).padStart(2, "0")).join("");
const sizeOf = async (d: any, name: string) => { try { return (await (await d.getFileHandle(name)).getFile()).size; } catch (e: any) { if (e?.name === "NotFoundError") return -1; throw e; } };
/** A file is there whole or not at all: a writable stream takes its name only when it is closed. */
async function put(d: any, name: string, data: any) { const w = await (await d.getFileHandle(name, { create: true })).createWritable(); try { if (data?.pipeTo) await data.pipeTo(w); else { await w.write(data); await w.close(); } } catch (e) { await w.abort?.().catch(() => {}); throw e; } }
let running: Promise<void> | null = null; const heard = new Set<(share: number, got: number, of: number) => void>();
/** `f` hears the share of the files that is there, and the bytes, whoever asked for them. */
export const hear = (f: (share: number, got: number, of: number) => void) => void heard.add(f);

/**
 * Counts what is still to come, from whoever tells of it: each call gets [name, bytes that are there, all its bytes] of some files, and returns how much is there of all of
 * them, in whole percent, or null when nothing is missing. The number never goes back. What was there when it was first told of is
 * not counted, and what is there stays so: a worker that was started again may no longer know of a file that found no room.
 */
export function tally() {
	const come = new Map<string, [number, number]>(), there = new Set<string>(); let most = 0;
	return (news: [name: string, got: number, of: number][]) => {
		for (const [name, n, all] of news) { if (n >= all) there.add(name); const now = there.has(name) ? all : n; if (now < all || come.has(name)) come.set(name, [now, all]); }
		const sum = (i: 0 | 1) => [...come.values()].reduce((n, x) => n + x[i], 0), got = sum(0), of = sum(1); if (got >= of) { come.clear(); most = 0; return null; }
		return (most = Math.max(most, Math.floor((got / of) * 100)));
	};
}

/** Resolves when all of `parts` are in this browser. Calls at the same time share one download. */
export function have(parts: Part[], base: string): Promise<void> {
	running ??= navigator.locks.request(DIR, () => all(parts, base)).finally(() => { running = null; }); return running;
}
async function all(parts: Part[], base: string) {
	const d = await (await navigator.storage.getDirectory()).getDirectoryHandle(DIR, { create: true }), total = parts.reduce((n, p) => n + p.bytes, 0); let got = 0, told = -Infinity;
	const add = (n: number) => { got += n; const t = performance.now(); if (t - told > 100 || got >= total) { told = t; for (const f of heard) f(Math.min(1, got / total), got, total); } };
	const todo: Part["pieces"] = [], short: Part[] = [];
	for (const p of parts) { if ((await sizeOf(d, p.file)) === p.bytes) { got += p.bytes; continue; } short.push(p); for (const x of p.pieces) if ((await sizeOf(d, x.sha256)) === x.bytes) got += x.bytes; else todo.push(x); }
	add(0); if (!short.length) return; // the first word: how much was there before
	const lane = async () => { try { for (let x; (x = todo.shift());) await put(d, x.sha256, await piece(x, base, add)); } catch (e) { todo.length = 0; throw e; } };
	const bad = (await Promise.allSettled(Array.from({ length: 4 }, lane))).find((r) => r.status === "rejected"); if (bad) throw bad.reason; // only when all lanes have stopped: the next try would load the same pieces beside them
	for (const p of short) await put(d, p.file, new Blob(await Promise.all(p.pieces.map(async (x) => (await d.getFileHandle(x.sha256)).getFile()))).stream());
	const keep = new Set(parts.map((p) => p.file)); for await (const n of d.keys()) if (!keep.has(n)) await d.removeEntry(n).catch(() => {}); // the pieces, and files of an earlier version (one that another tab uses stays)
}
async function piece(x: Part["pieces"][number], base: string, add: (n: number) => void) {
	for (let left = 4; ; left--) {
		let n = 0;
		try {
			const r = await fetch(new URL(x.url, base), { cache: "no-store" }); if (!r.ok) throw new Error(`the server answered ${r.status}`);
			const b = new Uint8Array(x.bytes), s = r.body!.getReader(); for (;;) { const { done, value } = await s.read(); if (done) break; if (n + value.length > b.length) throw new Error("it is longer than it should be"); b.set(value, n); n += value.length; add(value.length); }
			if (hex(await crypto.subtle.digest("SHA-256", b)) !== x.sha256) throw new Error("it is not the file it should be"); return b;
		} catch (e: any) { add(-n); if (!left) throw new Error(`${x.url}: ${e?.message ?? e}`); await new Promise((r) => setTimeout(r, 1000 * 2 ** (4 - left))); }
	}
}
