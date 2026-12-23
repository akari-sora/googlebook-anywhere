// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// make.mjs: the page as plain files for any static web host, also below a path (example.org/some/path/). build.sh site calls it.
//   node make.mjs --out DIR --sdk DIR --parts DIR --vendor FILE --source URL --source-sha256 HASH --commit ID [--repo URL] [--film FILE --poster FILE]
// --sdk: js/ and LICENSE-MIT of the SDK; --parts: the four files of build.sh all; --vendor: vendor-small.erofs; --source: where
// googlebook-web-source.tar can be had, and its SHA-256 (not in inputs.tsv: the archive contains that file). Each input must be what inputs.tsv names. The host needs no settings: sw.js adds the headers.
//   DIR/index.html, sw.js, licences.html, NOTICES.txt, LICENSES/   v/BUILD/ the code of this version   parts/ pieces named by SHA-256
import { createHash } from "node:crypto";
import { existsSync, mkdirSync, readFileSync, readdirSync, writeFileSync } from "node:fs";
import { stripTypeScriptTypes } from "node:module";
import path from "node:path";
import { pathToFileURL } from "node:url";
import { AROUND } from "../page/machine.ts";
const A = new Map(); for (let i = 2; i < process.argv.length; i += 2) A.set(process.argv[i].replace(/^--/, ""), process.argv[i + 1]);
const die = (m) => { console.error(`make.mjs: ${m}`); process.exit(2); }, need = (k) => A.get(k) ?? die(`--${k} is missing`);
const site = import.meta.dirname, web = path.dirname(site), out = path.resolve(need("out")), sdk = path.resolve(need("sdk")), parts = path.resolve(need("parts")), vendor = path.resolve(need("vendor")), source = need("source"), commit = need("commit"), sourceSha = need("source-sha256");
const repo = A.get("repo") ?? "https://gitlab.com/aa22396584/googlebook-anywhere", film = A.get("film") ?? path.join(web, "../showcase/browser-return.mp4"), poster = A.get("poster") ?? path.join(web, "../showcase/browser-saved.webp");
if (existsSync(out) && readdirSync(out).length) die(`${out} is not empty`); if (!/^https:\/\/\S+$|^[\w./-]+$/.test(source)) die("--source is neither an https address nor a path beside the page"); if (!/^[0-9a-f]{7,40}$/.test(commit)) die("--commit is not a commit"); if (!/^[0-9a-f]{64}$/.test(sourceSha)) die("--source-sha256 is not a SHA-256");
const sha = (b, how = "hex") => createHash("sha256").update(b).digest(how), PIECE = 16 << 20; // Cloudflare Pages takes files of up to 25 MiB, GitHub up to 100 MB
const rows = new Map(readFileSync(path.join(web, "inputs.tsv"), "utf8").split("\n").filter((l) => l && !l.startsWith("#")).map((l) => { const c = l.split("\t"); return [c[0], { sha256: c[1], bytes: +c[2], from: c[3] }]; }));
const input = (name, file, b = readFileSync(file)) => { const r = rows.get(name) ?? die(`inputs.tsv has no ${name}`); if (b.length !== r.bytes || sha(b) !== r.sha256) die(`${file} is not the ${name} that inputs.tsv names (wrong SHA-256)`); return b; };

// The SDK: the SHA-256 of the list that run.sh makes of its files (`sha256sum`, in byte order; links are not files).
const listed = readdirSync(path.join(sdk, "js"), { recursive: true, withFileTypes: true }).filter((e) => e.isFile()).map((e) => `./${path.relative(path.join(sdk, "js"), path.join(e.parentPath, e.name))}`).sort((a, b) => Buffer.compare(Buffer.from(a), Buffer.from(b)));
if (sha(listed.map((f) => `${sha(readFileSync(path.join(sdk, "js", f)))}  ${f}\n`).join("")) !== rows.get("sdk")?.sha256) die(`${sdk}/js is not the SDK that inputs.tsv names (wrong SHA-256)`);

// --- the code: every module that the page and its workers reach, as JavaScript, with addresses that say where they are from the file they stand in
const LEFT_OUT = new Set(["sdk/js/core/tailscale/client.js"]); // a virtual network of the SDK, loaded only by who asks for it; this page never does
const code = new Map(), left = new Set(), START = ["site.ts", "gbos.ts", "import-worker.ts", "snap-worker.ts", "kernel-worker.ts", "timer-worker.ts"];
const fileOf = (p) => { if (p.startsWith("sdk/js/")) return path.join(sdk, "js", p.slice(7)); const f = [path.join(web, "page", p), path.join(site, p)].filter((x) => existsSync(x)); return f.length === 1 ? f[0] : die(`${p}: found ${f.length} times`); };
const rel = (from, to) => { const r = path.posix.relative(path.posix.dirname(from), to); return r.startsWith(".") ? r : `./${r}`; };
const KERNEL = 'new URL(Q.get("kernel") ? `/kernel/${Q.get("kernel")}.wasm` : "/kernel.wasm", location.href)';
function add(p) { // p: the module's path from the root of the local server, without the first "/"
	const js = p.replace(/\.ts$/, ".js"); if (code.has(js)) return; if (LEFT_OUT.has(js)) return void left.add(js); code.set(js, ""); let s = readFileSync(fileOf(p), "utf8"); if (p.endsWith(".ts")) s = stripTypeScriptTypes(s, { mode: "strip" });
	const to = (x) => { const t = x.startsWith("/") ? x.slice(1) : path.posix.join(path.posix.dirname(p), x); if (/\.(ts|js|mjs)$/.test(t) && !t.startsWith("virgl/")) add(t); return rel(p, t.replace(/\.ts$/, ".js")); };
	s = s.replace(KERNEL, 'new URL("/kernel.wasm", location.href)') // other kernels to compare: only on the local server
		.replace(/new URL\("(\/[^"]+)", location\.href\)/g, (_, x) => `new URL("${to(x)}", import.meta.url)`).replace(/fetch\("(\/[^"]+)"\)/g, (_, x) => `fetch(new URL("${to(x)}", import.meta.url))`)
		.replace(/(\bfrom\s*|\bimport\s*\(\s*|\bimport\s+)"(\.{0,2}\/[^"]+)"/g, (_, a, x) => `${a}"${to(x)}"`).replace(/new URL\("(\.{1,2}\/[^"]+\.ts)", import\.meta\.url\)/g, (_, x) => `new URL("${to(x)}", import.meta.url)`);
	const bad = s.split("\n").filter((l) => !/^\s*(\/\/|\*|\/\*)/.test(l)).join("\n").match(/["'`]\/(?!\/)[\w-]+[\w./-]*\.(ts|js|mjs|wasm|json)["'`]|["'`]\.{1,2}\/[\w./-]+\.ts["'`]/); if (bad) die(`${p}: ${bad[0]} would not be found on a web host`);
	code.set(js, s);
}
START.forEach(add);
const files = new Map(); // path from the root of the site: bytes
const ver = new Map([...code].map(([p, s]) => [p, Buffer.from(s)])); // the same below v/BUILD/
// android.wasm has the kernel for several processors as a patch in it. Made here with the SDK's own code, and not in the browser on every visit, so that Chrome can keep its compiled code.
const { smpKernelFromBundle } = await import(pathToFileURL(path.join(sdk, "js/core/kpatch.ts")).href), smp = await smpKernelFromBundle(input("android.wasm", path.join(parts, "android.wasm"))) ?? die("android.wasm has no kernel for several processors in it");
ver.set("kernel.wasm", input("android-smp.wasm", "the kernel out of android.wasm", Buffer.from(smp))); for (const f of ["virgl.mjs", "virgl.wasm"]) ver.set(`virgl/${f}`, input(f, path.join(parts, f)));
for (const f of ["early.js", "style.css", "icon.svg"]) ver.set(f, readFileSync(path.join(site, f))); for (const f of ["anybody", "instrument"]) ver.set(`fonts/${f}.woff2`, readFileSync(path.join(site, "fonts", `${f}.woff2`)));
const filmName = `film${path.extname(film)}`, posterName = `poster${path.extname(poster)}`; ver.set(filmName, readFileSync(film)); ver.set(posterName, readFileSync(poster));

// --- the open-source disks, in pieces
const stored = [["gbos-boot", input("gbos-boot.erofs", path.join(parts, "gbos-boot.erofs"))], ["vendor", input("vendor-small.erofs", vendor)]].map(([name, b]) => {
	const id = sha(b), pieces = []; for (let at = 0; at < b.length; at += PIECE) { const x = b.subarray(at, at + PIECE), h = sha(x); files.set(`parts/${h}`, x); pieces.push({ url: `parts/${h}`, bytes: x.length, sha256: h }); }
	return { file: `${name}-${id.slice(0, 16)}.erofs`, bytes: b.length, sha256: id, pieces };
});
const [boot, drivers] = stored.map((p) => ({ kind: "opfs-file", path: `gbos-parts/${p.file}`, stamp: p.sha256, readOnly: true }));
const config = { disks: [boot, null, null, null, drivers], parts: stored }; // the three empty places: the visitor's own partitions

// --- the version: one hash over all of it. And one over the files that make the machine alone: a visitor's saved desktop belongs to that one
// (page/machine.ts), so that a change of the page around the machine does not cost everybody a first start. The disks have stamps of their own.
const hashOf = (list, more = "") => { const h = createHash("sha256"); for (const [p, b] of [...list].sort(([a], [b]) => (a < b ? -1 : 1))) h.update(p).update("\0").update(sha(b)); return h.update(more).digest("hex"); };
const build = hashOf(ver, JSON.stringify(config)), V = `v/${build.slice(0, 12)}`, machine = hashOf([...ver].filter(([p]) => !AROUND.test(p)));
ver.set("config.json", Buffer.from(JSON.stringify({ build: machine, ...config }))); for (const [p, b] of ver) files.set(`${V}/${p}`, b);
const fill = { V, REPO: repo, RECOVERY: rows.get("recovery.zip").from, FILM: `${V}/${filmName}`, POSTER: `${V}/${posterName}`, SOURCE: source, SOURCE_SHA256: sourceSha, COMMIT: commit };
const page = (f) => Buffer.from(readFileSync(path.join(site, f), "utf8").replace(/@([A-Z0-9_]+)@/g, (_, k) => fill[k] ?? die(`${f}: @${k}@`)));
for (const f of ["index.html", "licences.html"]) files.set(f, page(f));
files.set("NOTICES.txt", readFileSync(path.join(web, "NOTICES.txt"))); for (const f of readdirSync(path.join(web, "LICENSES"))) files.set(`LICENSES/${f}`, readFileSync(path.join(web, "LICENSES", f))); files.set("LICENSES/GPL-3.0.txt", readFileSync(path.join(web, "../LICENSE")));
const sums = Object.fromEntries([...files].filter(([p]) => !p.startsWith("parts/")).map(([p, b]) => [p, sha(b, "base64")])), sw = readFileSync(path.join(site, "sw.js"), "utf8"), slot = 'const BUILD = "", FILES = {}, BIG = {};', big = Object.fromEntries([...ver].filter(([p]) => p.endsWith(".wasm")).map(([p, b]) => [`${V}/${p}`, b.length]));
if (sw.split(slot).length !== 2) die("sw.js has no place for its list of files"); files.set("sw.js", Buffer.from(sw.replace(slot, () => `const BUILD = ${JSON.stringify(build.slice(0, 12))}, FILES = ${JSON.stringify(sums)}, BIG = ${JSON.stringify(big)};`)));
files.set(".nojekyll", Buffer.alloc(0)); // GitHub Pages: serve the files as they are
for (const [p, b] of files) { const f = path.join(out, p); mkdirSync(path.dirname(f), { recursive: true }); writeFileSync(f, b); }
const mb = (n) => (n / 1e6).toFixed(1), size = (f) => [...files].filter(([p]) => f(p)).reduce((n, [, b]) => n + b.length, 0);
console.log(`${files.size} files, ${mb(size(() => true))} MB, version ${build.slice(0, 12)}; code ${code.size} modules, ${mb([...code.values()].reduce((n, s) => n + Buffer.byteLength(s), 0))} MB; kernel ${mb(ver.get("kernel.wasm").length)} MB; disks ${mb(size((p) => p.startsWith("parts/")))} MB in ${[...files.keys()].filter((p) => p.startsWith("parts/")).length} pieces${left.size ? `; left out: ${[...left]}` : ""}`);
