// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// return-visits.mjs: later visits to pages that build.sh site made, in turn, warm and cold, on macOS. For each page: the first start and the
// second save in a profile of its own (kept in OUT for the next run), the files of the saved desktop that a visit loads (memory parts and
// head) and their size on the disk, then the rounds. Warm is a visit right after another one. Cold is a visit right after the browser and its
// whole profile were put out of the file cache (file-cache.c); the computer is not restarted.
// It prints the evidence only: what the disk read during each visit, and how much of the saved desktop was in memory before and after it.
// The times are in OUT/NAME-SITE.out (page-run.mjs), so that a visit can be judged before its time is known.
//   node return-visits.mjs --chrome BIN --tool FILE_CACHE_BIN --file recovery.zip --out DIR --rounds 6 [--gl chip] old=SITE_DIR new=SITE_DIR
import { execFileSync, spawn } from "node:child_process"; import { createReadStream, existsSync, mkdirSync, readFileSync, statSync, writeFileSync } from "node:fs"; import { createServer } from "node:http"; import path from "node:path";
const O = new Map(), SITES = [], HERE = import.meta.dirname; for (let i = 2; i < process.argv.length; i++) { const a = process.argv[i]; if (a.startsWith("--")) O.set(a.slice(2), process.argv[++i]); else SITES.push(a.split("=")); }
const [chrome, tool, file, out] = ["chrome", "tool", "file", "out"].map((k) => { if (!O.get(k)) throw new Error(`--${k} is missing`); return path.resolve(O.get(k)); }), app = chrome.replace(/(\.app)\/.*/, "$1"), BASE = "/a/path/"; if (O.has("gl")) process.env.GL = O.get("gl"); mkdirSync(out, { recursive: true });
const TYPE = { ".html": "text/html; charset=utf-8", ".js": "text/javascript", ".mjs": "text/javascript", ".css": "text/css", ".json": "application/json", ".wasm": "application/wasm", ".svg": "image/svg+xml", ".webp": "image/webp", ".mp4": "video/mp4", ".txt": "text/plain" };
/** A web host that knows nothing of the page; files may be kept for 600 s. */
const host = (root, port) => new Promise((res) => { const s = createServer((q, r) => { const u = decodeURIComponent(new URL(q.url, "http://x").pathname), f = u.startsWith(BASE) ? path.resolve(root, u.slice(BASE.length) || "index.html") : ""; let st = null; try { if (f.startsWith(root + path.sep)) st = statSync(f); } catch {} if (!st?.isFile()) { r.writeHead(404); return r.end(); }
	r.writeHead(200, { "Content-Type": TYPE[path.extname(f)] ?? "application/octet-stream", "Content-Length": st.size, "Cache-Control": "max-age=600" }); if (q.method === "HEAD") return r.end(); createReadStream(f).pipe(r); }).listen(port, "127.0.0.1", () => res(s)); });
const node = (name, args, secs) => new Promise((res) => { const p = spawn(process.execPath, ["--no-warnings", path.join(HERE, name), ...args], { stdio: ["ignore", "pipe", "pipe"] }), k = setTimeout(() => p.kill("SIGKILL"), secs * 1000); let t = ""; p.stdout.on("data", (d) => { t += d; }); p.stderr.on("data", (d) => { t += d; }); p.on("close", () => { clearTimeout(k); res(t); }); });
/** Bytes that all disks of the computer have read so far. */
const disk = () => [...execFileSync("ioreg", ["-r", "-c", "IOBlockStorageDriver", "-w0"], { encoding: "utf8", maxBuffer: 1 << 26 }).matchAll(/"Bytes \(Read\)"=(\d+)/g)].reduce((a, m) => a + Number(m[1]), 0);
const held = (s) => (s.sizes ? execFileSync(tool, ["held", s.profile, ...s.sizes], { encoding: "utf8" }).trim() : "?");
const MARKS = "JSON.stringify([window.android.marks, window.android.facts.restored, window.android.facts.settled])";
const LOADS = `(async () => { const d = await (await navigator.storage.getDirectory()).getDirectoryHandle("gbos-snap"), m = JSON.parse(await (await (await d.getFileHandle("meta.json")).getFile()).text()), o = []; for (const n of [...m.parts.map((p) => p.file), m.head]) o.push((await (await d.getFileHandle(n)).getFile()).size); return m.settled + " " + o.join(" "); })()`;
async function visit(name, s, what = MARKS) {
	const h = await host(s.dir, s.port), before = held(s), a = disk(), t = await node("page-run.mjs", ["--chrome", chrome, "--out", path.join(out, `${name}-${s.name}`), "--secs", "5", "--profile", s.profile, "--url", `http://127.0.0.1:${s.port}${BASE}?dev=0`, "--eval", what], 60), read = disk() - a;
	h.closeAllConnections(); h.close(); writeFileSync(path.join(out, `${name}-${s.name}.out`), t); console.log(`${name} ${s.name} disk_read ${read} saved: files, on disk, in memory before: ${before}; after: ${held(s)}`); return t;
}
const sites = SITES.map(([name, dir], i) => ({ name, dir: path.resolve(dir), port: 8551 + i, profile: path.join(out, `profile-${name}`) }));
for (const s of sites) {
	if (!existsSync(s.profile)) writeFileSync(path.join(out, `first-${s.name}.out`), await node("page-site.mjs", ["--chrome", chrome, "--site", s.dir, "--out", path.join(out, `first-${s.name}`), "--file", file, "--profile", s.profile, "--port", String(s.port), "--base", BASE, "--rest", "420", "--visits", "0", "--query", "dev=0"], 1300));
	console.log(s.name, "saved:", readFileSync(path.join(out, `first-${s.name}.out`), "utf8").match(/"step":"(?:import and first start|second save)"/g)?.join(" "));
	const m = /^eval "?\\?"?true ([\d ]+)/m.exec(await visit("list", s, LOADS)); if (!m) throw new Error(`${s.name}: no desktop that was saved twice`); s.sizes = m[1].trim().split(" "); console.log(s.name, "loads files of", s.sizes.join(" "), "bytes; how many, their size on the disk, in memory now:", held(s)); await visit("w0", s);
}
for (let i = 1; i <= +(O.get("rounds") ?? 6); i++) {
	const turn = sites.map((_, k) => sites[(k + i) % sites.length]); for (const s of turn) await visit(`warm${i}`, s);
	for (const s of turn) { console.log(s.name, execFileSync(tool, ["drop", s.profile, app], { encoding: "utf8" }).trim()); await visit(`cold${i}`, s); }
}
console.log("DONE");
