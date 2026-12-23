// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// site-check.mjs: may this output of web/build.sh site be published? It shares no code with web/site/make.mjs that wrote it.
//   node tests/web/site-check.mjs SITE_DIR        GBOS_PRIVATE_WORDS=FILE: words, one per line, that must not be in it either
// Only known files may be there. What is not text has to be, byte for byte, a file that web/inputs.tsv names as open source, or a
// picture or font of this repo: so no file of Google's can be among them, whatever its name. No text holds an address or a path of a
// private network or computer. All links lead to files that are there, and the service worker knows the right hash of each. The licence
// page offers the source at a real address, and names the commit of this checkout: run it from the one that built the site.
import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { lstatSync, readFileSync, readdirSync } from "node:fs";
import path from "node:path";
const sha = (b, how = "hex") => createHash("sha256").update(b).digest(how), MiB = 1 << 20;
const NAMES = /^(index\.html|licences\.html|sw\.js|\.nojekyll|NOTICES\.txt|LICENSES\/[\w.-]+\.txt|parts\/[0-9a-f]{64}|v\/[0-9a-f]{12}\/(config\.json|kernel\.wasm|virgl\/virgl\.(mjs|wasm)|film\.(mp4|webm)|poster\.(webp|jpg|png)|fonts\/[\w-]+\.woff2|icon\.svg|style\.css|[\w-]+\.js|sdk\/js\/[\w/-]+\.js))$/;
const OURS = { "kernel.wasm": "android-smp.wasm", "virgl/virgl.mjs": "virgl.mjs", "virgl/virgl.wasm": "virgl.wasm" }, DISKS = ["gbos-boot.erofs", "vendor-small.erofs"]; // names in inputs.tsv; no other row may be there
const PRIVATE = [[/\/Users\/\w|\/home\/(?!web_user\b)\w|[A-Z]:\\Users\\/, "a path of somebody's computer"], /* web_user: Emscripten's own */ [/\b(10\.\d+|192\.168|172\.(1[6-9]|2\d|3[01])|100\.(6[4-9]|[7-9]\d|1[01]\d|12[0-7]))\.\d+\.\d+\b/, "an address of a private network"], [/\b[\w-]+\.(ts\.net|local|lan|internal)\b/, "a name of a private network"], [/\b(feat|fix|wip)\/[\w-]+/, "a name of a branch"]];
/** What is wrong with the site in `out`, as lines; none: it may be published. `pictures`: SHA-256 of the pictures, films and fonts in Git. `commit`: what the site was built from. */
export function check(out, rows, pictures, words = [], commit = null) {
	const bad = [], files = new Map(readdirSync(out, { recursive: true }).map((p) => p.split(path.sep).join("/")).filter((p) => !lstatSync(path.join(out, p)).isDirectory()).map((p) => [p, lstatSync(path.join(out, p)).isSymbolicLink() ? (bad.push(`${p}: a link`), Buffer.alloc(0)) : readFileSync(path.join(out, p))]));
	const versions = [...new Set([...files.keys()].map((p) => /^v\/([^/]+)\//.exec(p)?.[1]).filter(Boolean))], V = `v/${versions[0]}/`; if (versions.length !== 1) bad.push(`${versions.length} versions in v/`);
	for (const p of ["index.html", "sw.js", "licences.html", "NOTICES.txt", "LICENSES/GPL-2.0.txt", "LICENSES/GPL-3.0.txt", "LICENSES/Mesa.txt", ".nojekyll", `${V}config.json`, `${V}kernel.wasm`]) if (!files.has(p)) bad.push(`${p} is missing`);
	let total = 0; const text = new Map();
	for (const [p, b] of files) {
		total += b.length; if (!NAMES.test(p)) bad.push(`${p}: no such file belongs to the site`); if (b.length > 25 * MiB) bad.push(`${p}: over 25 MiB, too large for some hosts`);
		const row = OURS[p.replace(V, "")]; if (row && sha(b) !== rows.get(row)) bad.push(`${p}: not the ${row} of inputs.tsv`); if (/\/(film|poster)\.\w+$|\.woff2$/.test(p) && !pictures.has(sha(b))) bad.push(`${p}: not a picture or font of this repo`);
		if (p.startsWith("parts/") || /\.(wasm|woff2)$|\/(film|poster)\.\w+$/.test(p)) continue; // checked by hash
		let s; try { s = new TextDecoder("utf-8", { fatal: true }).decode(b); } catch { bad.push(`${p}: not text`); continue; } if (/[\0-\x08\x0e-\x1f]/.test(s)) bad.push(`${p}: not text`); text.set(p, s);
		if (!/\.txt$/.test(p)) for (const [re, what] of PRIVATE) if (!(p.startsWith(`${V}sdk/`) && what.includes("network"))) { const m = re.exec(s); if (m) bad.push(`${p}: ${what} (${m[0]})`); } // the SDK's virtual network has private addresses of its own; its hash is in inputs.tsv
		for (const w of words) if (s.toLowerCase().includes(w.toLowerCase())) bad.push(`${p}: a private word (number ${words.indexOf(w) + 1} of the list)`);
	}
	if (total > 1e9) bad.push("over 1 GB, more than GitHub Pages takes");
	// the disks: each piece is what its name says and belongs to a disk, and each disk is an open-source one
	let cfg = { parts: [], disks: [] }; try { cfg = JSON.parse(text.get(`${V}config.json`)); } catch { bad.push("config.json cannot be read"); } const used = new Set();
	for (const d of cfg.parts) { const pieces = d.pieces.map((x) => { used.add(x.url); const b = files.get(x.url); if (!b || sha(b) !== x.sha256 || `parts/${x.sha256}` !== x.url || b.length !== x.bytes) bad.push(`${x.url}: missing, or not what its name says`); return b ?? Buffer.alloc(0); }), h = sha(Buffer.concat(pieces)); if (h !== d.sha256 || !DISKS.some((n) => rows.get(n) === h)) bad.push(`${d.file}: not one of the open-source disks of inputs.tsv`); }
	for (const p of files.keys()) if (p.startsWith("parts/") && !used.has(p)) bad.push(`${p}: belongs to no disk`);
	const known = new Set(cfg.parts.map((d) => `gbos-parts/${d.file}`)); for (const d of cfg.disks) if (d && !(d.kind === "opfs-file" && known.has(d.path))) bad.push("config.json names a disk that is not among its parts");
	// links
	const there = (from, to) => { const p = path.posix.join(path.posix.dirname(from), to.split(/[?#]/)[0]); return files.has(p === "." || to === "./" ? "index.html" : p); };
	for (const [p, s] of text) {
		if (p.endsWith(".html")) { for (const [, , u] of s.matchAll(/\s(src|href|poster)="([^"]*)"/g)) if (!/^https:\/\//.test(u) && (u.startsWith("/") || !there(p, u))) bad.push(`${p}: ${u} leads nowhere`); for (const [, u] of s.matchAll(/<(?:script|link|img|video|source|iframe)[^>]*\s(?:src|href|poster)="(https?:[^"]*)"/g)) bad.push(`${p}: loads ${u}`); if (!/http-equiv="Content-Security-Policy" content="default-src 'none';[^"]*"/.test(s) || /http-equiv="Content-Security-Policy" content="[^"]*(https?:|\*|unsafe-inline|'unsafe-eval')/.test(s)) bad.push(`${p}: no strict content policy`); if (/@[A-Z0-9_]+@/.test(s)) bad.push(`${p}: a place that was not filled in`); if (!/font-src 'self'/.test(s)) bad.push(`${p}: its content policy lets no font load`); }
		if (p.endsWith(".css")) for (const [, u] of s.matchAll(/url\(\s*["']?([^"')]+)/g)) if (!there(p, u)) bad.push(`${p}: ${u} leads nowhere`);
		if (/\.(js|mjs)$/.test(p) && !p.endsWith("tailscale-load.js")) for (const [, how, u] of s.split("\n").filter((l) => !/^\s*(\/\/|\*|\/\*)/.test(l)).join("\n").matchAll(/(\bfrom\s*|\bimport\s*\(?\s*|new URL\(\s*)"([^"]+\.(?:js|mjs|wasm|json|ts))"/g)) if (u.startsWith("/") || !there(p, u) || (!how.startsWith("new") && !u.startsWith("."))) bad.push(`${p}: ${u} leads nowhere`);
	}
	// the source: its licences ask for it at an address that is there, and for the very commit
	const offer = /<a href="(https:\/\/[^"]+)">googlebook-web-source\.tar<\/a> \(SHA-256 <code>[0-9a-f]{64}<\/code>\)/.exec(text.get("licences.html") ?? "")?.[1], from = /at commit <code>([0-9a-f]+)<\/code>/.exec(text.get("licences.html") ?? "")?.[1];
	if (!offer || /^https:\/\/([^/]+\.)?(example\.(org|com|net)|[^/]*\.(example|invalid|test)|localhost)([:/]|$)/.test(offer)) bad.push(`licences.html: the source code is offered at no real address (${offer ?? "none"})`);
	if (!from || (commit && from !== commit)) bad.push(`licences.html: names the commit ${from ?? "nowhere"}${commit ? `, not ${commit}` : ""}`);
	// the service worker
	const sw = /const BUILD = "([0-9a-f]{12})", FILES = (\{.*?\}), BIG = \{.*?\};/.exec(text.get("sw.js") ?? ""), list = sw ? JSON.parse(sw[2]) : {}; if (sw?.[1] !== versions[0]) bad.push("sw.js is of another version");
	for (const [p, b] of files) if (p !== "sw.js" && p !== ".nojekyll" && !p.startsWith("parts/") && list[p] !== sha(b, "base64")) bad.push(`sw.js does not have the hash of ${p}`); for (const p of Object.keys(list)) if (!files.has(p)) bad.push(`sw.js names ${p}, which is not there`);
	for (const h of ['"Cross-Origin-Opener-Policy": "same-origin"', '"Cross-Origin-Embedder-Policy": "require-corp"']) if (!text.get("sw.js")?.includes(h)) bad.push(`sw.js does not send ${h}`);
	return bad;
}
export const rowsOf = (tsv) => new Map(tsv.split("\n").filter((l) => l && !l.startsWith("#")).map((l) => l.split("\t")).map((c) => [c[0], c[1]]));
export const picturesOf = (repo) => new Set(execFileSync("git", ["-C", repo, "ls-files", "-z", "showcase", "web/site"], { encoding: "utf8" }).split("\0").filter((f) => /\.(webp|mp4|webm|png|jpg|woff2)$/.test(f)).map((f) => sha(readFileSync(path.join(repo, f)))));
if (process.argv[1] && import.meta.filename === path.resolve(process.argv[1])) {
	const repo = path.join(import.meta.dirname, "../.."), out = process.argv[2]; if (!out) { console.error("usage: node tests/web/site-check.mjs SITE_DIR"); process.exit(2); }
	const words = process.env.GBOS_PRIVATE_WORDS ? readFileSync(process.env.GBOS_PRIVATE_WORDS, "utf8").split("\n").map((w) => w.trim()).filter(Boolean) : [], bad = check(out, rowsOf(readFileSync(path.join(repo, "web/inputs.tsv"), "utf8")), picturesOf(repo), words, execFileSync("git", ["-C", repo, "rev-parse", "HEAD"], { encoding: "utf8" }).trim());
	for (const b of bad) console.log(`FAIL ${b}`); console.log(bad.length ? `site check: ${bad.length} problems` : `site check: may be published${words.length ? ` (${words.length} private words looked for)` : " (no list of private words was given)"}`); process.exit(bad.length ? 1 : 0);
}
