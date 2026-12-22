// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// snap-sum-test.mjs: the checksum of snap-worker.ts against the plain loop it stands for, and what it notices.
//   node web/bench/snap-sum-test.mjs        GBOS_WEB_DIR: another web/ to test (tests/web/mutate.py)
import { spawnSync } from "node:child_process"; import { mkdtempSync, readFileSync, writeFileSync } from "node:fs"; import { stripTypeScriptTypes } from "node:module"; import os from "node:os"; import path from "node:path";
const PAGE = path.join(process.env.GBOS_WEB_DIR ?? path.join(import.meta.dirname, ".."), "page"), T = mkdtempSync(path.join(os.tmpdir(), "sum-")), out = path.join(T, "w.mjs"), src = readFileSync(path.join(PAGE, "snap-worker.ts"), "utf8"); writeFileSync(out, stripTypeScriptTypes(src));
const { summed } = await import(out), M = (1n << 64n) - 1n; let bad = 0; const is = (name, ok) => { console.log(ok ? "PASS" : "FAIL", name); if (!ok) bad++; };
const plain = (u) => { const w = new BigUint64Array(u.slice(0, (u.length + 63) & ~63).buffer.slice(0)), a = Array(8).fill(0n), b = Array(8).fill(0n); for (let i = 0; i < w.length; i += 8) for (let k = 0; k < 8; k++) { a[k] = (a[k] + w[i + k]) & M; b[k] = (b[k] + a[k]) & M; } let h = 0n; for (const v of [...a, ...b]) { h = ((h ^ v) * 0x9e3779b97f4a7c15n) & M; h ^= h >> 32n; } return h.toString(16).padStart(16, "0"); };
const s = summed(), N = 40 * 4096, data = new Uint8Array(N); for (let i = 0; i < N; i += 65536) crypto.getRandomValues(data.subarray(i, i + 65536)); const of = (u) => { s.slab.set(u); s.add(u.length); return s.take(); }, good = of(data);
is("the same as the plain loop", good === plain(data)); s.slab.set(data.subarray(0, 8192)); s.add(8192); s.slab.set(data.subarray(8192)); s.add(N - 8192); is("the same in two blocks", s.take() === good);
const odd = new Uint8Array(192); odd.set(data.subarray(0, 136)); s.slab.set(data.subarray(0, 200)); s.slab.set(data.subarray(0, 136)); s.add(136); is("a length that is no multiple of 64 counts as zeros after it", s.take() === plain(odd));
let seen = 0; for (let k = 0; k < 2000; k++) { const c = data.slice(), i = k < 800 ? 7 + 8 * Math.floor(Math.random() * N / 8) : Math.floor(Math.random() * N); c[i] ^= 1 << (k & 7); seen += +(of(c) !== good); } is("one changed bit is seen, 2000 of 2000", seen === 2000);
const swap = data.slice(); swap.copyWithin(0, 4096, 8192); swap.set(data.subarray(0, 4096), 4096); is("two pages changed over", of(swap) !== good); const gone = data.slice(); gone.fill(0, 4096, 8192); is("a page of zeros", of(gone) !== good);
const made = spawnSync("wat2wasm", [path.join(PAGE, "snap-sum.wat"), "-o", path.join(T, "sum.wasm")], { encoding: "utf8" }); // WABT
if (made.error?.code === "ENOENT") console.log("SKIP snap-sum.wat against the base64 in snap-worker.ts: no wat2wasm here"); else is("snap-sum.wat is the base64 in snap-worker.ts", made.status === 0 && readFileSync(path.join(T, "sum.wasm")).toString("base64") === /const SUM = "([^"]+)"/.exec(src)?.[1]);
process.exit(bad ? 1 : 0);
