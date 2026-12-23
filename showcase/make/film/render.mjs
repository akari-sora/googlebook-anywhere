// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// render.mjs: step the film through its time in headless Chromium and write one picture per frame. No npm packages, no GPU. Node 22 or newer.
//   node render.mjs --cut film|square|way-web|way-app|way-pc|card-web|card-mac|card-app|card-pc --lang en|zh-TW|zh-CN|ja --chrome BIN --fonts DIR --work DIR [--fps 60] [--jobs 4] [--ffmpeg ffmpeg]
//        [--stills 1.2,6,9 --out DIR]   only these moments (seconds), as PNG
//        [--poster 1]                   with --stills: put a play mark on the picture
//        [--part end]                  only the pictures of the last scene, the end card
//        [--check 1]                    look for text that is cut off, too small or overlapping, four times a second; no pictures
// Pictures go to WORK/CUT.LANG/f00001.png ...; one that is already there and would look the same is not made again.
import { execFileSync, spawn } from "node:child_process"; import { createHash } from "node:crypto";
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, renameSync, rmSync, unlinkSync, writeFileSync } from "node:fs";
import path from "node:path"; import { fileURLToPath, pathToFileURL } from "node:url";
const A = new Map(); for (let i = 2; i < process.argv.length; i += 2) A.set(process.argv[i].replace(/^--/, ""), process.argv[i + 1]);
const g = (k, d) => A.get(k) ?? d, here = path.dirname(fileURLToPath(import.meta.url)), show = path.resolve(here, "../.."), cut = g("cut", "film"), lang = g("lang", "en"), fps = +g("fps", 60), work = path.resolve(g("work")), fonts = path.resolve(g("fonts")), ff = g("ffmpeg", "ffmpeg");
const SIZE = cut.startsWith("card-") ? [1600, 1000] : { square: [1080, 1080] }[cut] ?? [1920, 1080], url = (f) => pathToFileURL(f).href;
const CLIPS = { first: ["make/film/in/first-picture.mp4", 60], back: ["make/film/in/return.mp4", 30], boot: ["make/film/in/tablet-start.mp4", 30], tablet: ["make/film/in/tablet-open.mp4", 30], welcome: ["../docs/images/kano-welcome.png", 1], setup: ["../docs/images/kano-setup.png", 1], page: ["make/film/in/tablet-page.webp", 1], open: ["make/film/in/mac-open.mp4", 30], mac: ["make/film/in/mac-start.mp4", 30], start: [`make/film/in/start-page.${lang}.webp`, 1] };
const SRC = ["film.js", "devices.js", "ways.js"], json = (f) => JSON.parse(readFileSync(path.join(here, f), "utf8")), cjk = { "zh-TW": "tc.ttf", "zh-CN": "sc.ttf", ja: "jp.ttf" }[lang];
const face = (n, f, w, s, range) => `@font-face{font-family:${n};src:url("${url(path.join(fonts, f))}");font-weight:${w};font-stretch:${s}${range ? `;unicode-range:${range}` : ""}}`;
const latin = cjk ? "U+0020-007E" : ""; // in the CJK languages every other mark comes from the CJK font
const html = (cfg) => `<!doctype html><html lang="${{ "zh-TW": "zh-Hant-TW", "zh-CN": "zh-Hans-CN" }[lang] ?? lang}"><meta charset="utf-8"><style>
${face("A", "anybody.ttf", "100 900", "50% 150%")}${face("I", "instrument.ttf", "400 700", "75% 100%", latin)}${face("M", "martianmono.ttf", "100 800", "75% 112.5%")}${cjk ? face("J", cjk, "100 900", "100%") : ""}
*{margin:0;padding:0}html,body{width:${SIZE[0]}px;height:${SIZE[1]}px;overflow:hidden;background:#0b1420}svg{position:absolute;inset:0;width:${SIZE[0]}px;height:${SIZE[1]}px}text{white-space:pre;text-rendering:geometricPrecision;font-kerning:normal}
.f{position:absolute;overflow:hidden;display:none}.f img{display:block;width:100%;height:100%}#measure{visibility:hidden}</style>
<body><svg id="back"></svg><div class="f" id="pc"><img></div><div class="f" id="tab"><img></div><div class="f" id="slab"><img></div><div class="f" id="mac"><img></div><div class="f" id="over"><img></div><svg id="front"></svg><svg id="measure"></svg>
<script>window.CFG=${JSON.stringify(cfg).replace(/</g, "\\u003c")}</script>${SRC.map((f) => `<script src="${url(path.join(here, f))}"></script>`).join("")}<script>window.ready=start()</script></body></html>`;
const stop = (m) => { console.error(`render.mjs: ${m}`); process.exit(1); };
if (typeof WebSocket !== "function") stop(`this is Node ${process.versions.node}, and it needs Node 22 or newer`);
mkdirSync(work, { recursive: true });
const cfg = { w: SIZE[0], h: SIZE[1], cut, lang, poster: g("poster") === "1", text: json(`text.${lang}.json`), numbers: json("numbers.json"), frames: {} };

async function open(file) {
	const prof = mkdtempSync(path.join(work, "profile-")), port = 21000 + Math.floor(Math.random() * 20000);
	const ch = spawn(g("chrome"), ["--headless", "--disable-gpu", "--hide-scrollbars", "--no-first-run", "--allow-file-access-from-files", "--force-color-profile=srgb", "--font-render-hinting=none", "--disable-background-networking", `--remote-debugging-port=${port}`, "--remote-debugging-address=127.0.0.1", `--user-data-dir=${prof}`, "about:blank"], { stdio: "ignore" }); let bad = ""; ch.on("error", (e) => { bad = e.code ?? e.message; });
	const close = async () => { const gone = ch.exitCode === null ? new Promise((r) => ch.once("exit", r)) : 0; ch.kill(); await Promise.race([gone, new Promise((r) => setTimeout(r, 4000))]); rmSync(prof, { recursive: true, force: true }); };
	try {
		let t; for (let k = 0; k < 200 && !t && !bad && ch.exitCode === null; k++) { await new Promise((r) => setTimeout(r, 100)); try { t = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find((x) => x.type === "page"); } catch {} }
		if (!t) { if (!bad) await close(); else rmSync(prof, { recursive: true, force: true }); stop(`the browser did not start (${bad || (ch.exitCode === null ? "no answer within 20 s" : `it ended with ${ch.exitCode}`)}): ${g("chrome")}. CHROME has to be the program file of a Chromium that can run without a window`); }
		const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; }); let id = 0; const pend = new Map();
		ws.onmessage = (m) => { const d = JSON.parse(m.data); if (d.id) { pend.get(d.id)(d); pend.delete(d.id); } };
		const send = (method, params = {}) => new Promise((r) => { pend.set(++id, r); ws.send(JSON.stringify({ id, method, params })); });
		const ev = async (e) => { const r = (await send("Runtime.evaluate", { expression: e, awaitPromise: true, returnByValue: true })).result; if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description ?? r.exceptionDetails.text); return r.result.value; };
		await send("Page.enable"); await send("Emulation.setDeviceMetricsOverride", { width: SIZE[0], height: SIZE[1], deviceScaleFactor: 1, mobile: false });
		await send("Page.navigate", { url: url(file) }); for (let k = 0; k < 100 && !(await ev("document.readyState==='complete'&&!!window.ready")); k++) await new Promise((r) => setTimeout(r, 100));
		await ev("window.ready"); return { ev, close, shot: async (f) => { const b = Buffer.from((await send("Page.captureScreenshot", { format: "png", optimizeForSpeed: true })).result.data, "base64"); writeFileSync(`${f}.part`, b); renameSync(`${f}.part`, f); } };
	} catch (e) { await close(); throw e; }
}
const name = `${cut}.${lang}`, page = path.join(work, `${name}.html`);
// first without footage: the page says how large it shows each clip, and the frames are taken out at that size
writeFileSync(page, html(cfg)); let b = await open(page); const sizes = await b.ev("window.CLIPS"), total = await b.ev("window.TOTAL"), end = await b.ev("window.END ?? null"); await b.close();
for (const k of Object.keys(CLIPS)) if (!sizes[k]) delete CLIPS[k]; // only what this cut shows
for (const [k, [f, rate]] of Object.entries(CLIPS)) {
	const [w, h] = sizes[k], src = path.join(show, f); if (!existsSync(src)) stop(`${path.relative(process.cwd(), src)} is missing${k === "boot" ? ", and it is not in this repository: inputs.sh makes it" : ""}. See film/README.md`);
	const dir = path.join(work, "clips", `${k}-${w}x${h}-${createHash("sha256").update(readFileSync(src)).digest("hex").slice(0, 10)}`), done = path.join(dir, "done");
	if (!existsSync(done)) { mkdirSync(dir, { recursive: true }); execFileSync(ff, ["-v", "error", "-y", "-i", src, "-vf", `scale=${w}:${h}:flags=lanczos:in_range=auto:out_range=full`, "-q:v", "2", "-pix_fmt", "yuvj444p", path.join(dir, "f%05d.jpg")]); writeFileSync(done, ""); }
	cfg.frames[k] = { fps: rate, files: readdirSync(dir).filter((x) => x.endsWith(".jpg")).sort().map((x) => url(path.join(dir, x))) };
}
writeFileSync(page, html(cfg));
if (g("stills")) {
	const out = path.resolve(g("out")); mkdirSync(out, { recursive: true }); b = await open(page);
	try { for (const s of g("stills").split(",")) { await b.ev(`at(${+s})`); await b.shot(path.join(out, `${name}.${(+s).toFixed(2).padStart(5, "0")}.png`)); const c = await b.ev("check()"); if (c.length) console.log(s, c); } } finally { await b.close(); }
} else if (g("check")) {
	b = await open(page); const seen = new Set(); try { for (let t = 0; t < total; t += 0.25) { await b.ev(`at(${t})`); for (const c of await b.ev("check()")) if (!seen.has(c)) { seen.add(c); console.log(`${name} ${t.toFixed(2)} s: ${c}`); } } } finally { await b.close(); }
	console.log(`${name}: ${total.toFixed(2)} s, ${seen.size} problems`); process.exitCode = seen.size ? 1 : 0;
} else {
	const dir = path.join(work, name), n = Math.round(total * fps), jobs = +g("jobs", 4); mkdirSync(dir, { recursive: true }); const file = (i) => path.join(dir, `f${String(i + 1).padStart(5, "0")}.png`);
	// a picture is made again only if something on it is new: what the page would draw is asked first, that takes no time. The code, a number or
	// a clip can change without all pictures being made again
	const cardAt = end === null ? n : Math.round(end * fps), first = g("part") === "end" ? cardAt : 0, kf = path.join(dir, "keys.json"), old = existsSync(kf) ? JSON.parse(readFileSync(kf, "utf8")) : {}, head = createHash("sha256").update(`${SIZE} ${html({ ...cfg, frames: 0, text: 0, numbers: 0 })}`.replaceAll(url(here), "")).digest("hex"); writeFileSync(path.join(dir, "card"), `${cardAt}`); writeFileSync(path.join(dir, "all"), `${n}`);
	const keys = { ...old }; { const p = await open(page); try { for (let i = first; i < n; i++) keys[i] = createHash("sha256").update(head + (await p.ev(`(async()=>{window.DRY=1;await at(${i / fps});return KEY})()`)).replaceAll(url(work), "")).digest("base64"); } finally { await p.close(); } }
	for (const f of readdirSync(dir)) if (/^f\d+\.png$/.test(f)) { const i = +f.slice(1, -4) - 1; if (i >= n || (i >= first && keys[i] !== old[i])) rmSync(path.join(dir, f)); }
	writeFileSync(kf, JSON.stringify(keys));
	const todo = []; for (let i = first; i < n; i++) if (!existsSync(file(i))) todo.push(i); let next = 0; const t0 = Date.now();
	await Promise.all(Array.from({ length: Math.min(jobs, todo.length) }, async () => { const p = await open(page); try { for (;;) { const k = next++; if (k >= todo.length) break; await p.ev(`at(${todo[k] / fps})`); await p.shot(file(todo[k])); } } finally { await p.close(); } }));
	console.log(`${name}: ${n} pictures (${todo.length} new), ${total.toFixed(2)} s at ${fps} fps, ${((Date.now() - t0) / 1000).toFixed(0)} s of work`);
}
