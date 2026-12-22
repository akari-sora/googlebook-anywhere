// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// unremap.mjs IN OUT [MAP]: put the 256 KiB chunks of wasmdroid's served Android image back in order (vendor-chunks.txt).
import { closeSync, openSync, readFileSync, readSync, statSync, writeSync } from "node:fs";
import path from "node:path";
const CHUNK = 262144, [from, to, map = path.join(import.meta.dirname, "vendor-chunks.txt")] = process.argv.slice(2);
const die = (m) => { console.error(`unremap: ${m}`); process.exit(1); };
if (!to) die("usage: unremap.mjs IN OUT [MAP]");
const runs = readFileSync(map, "utf8").split("\n").filter((l) => !l.startsWith("#")).join(" ").trim().split(/\s+/).map((r) => { const [a, n = "1"] = r.split("+"); return [+a, +n]; });
const size = statSync(from).size, chunks = Math.ceil(size / CHUNK), seen = new Uint8Array(chunks);
for (const [a, n] of runs) for (let k = a; k < a + n; k++) { if (!(k < chunks) || seen[k]) die(`the map does not fit this file (chunk ${k} of ${chunks})`); seen[k] = 1; }
if (seen.includes(0)) die("the map does not cover this file");
const i = openSync(from, "r"), o = openSync(to, "wx"), b = Buffer.allocUnsafe(64 * CHUNK);
for (const [a, n] of runs) for (let at = a * CHUNK, end = Math.min((a + n) * CHUNK, size); at < end;) {
	const k = readSync(i, b, 0, Math.min(b.length, end - at), at); if (!k) die(`${from} ends early`);
	for (let w = 0; w < k;) w += writeSync(o, b, w, k - w); at += k;
}
closeSync(i); closeSync(o);
