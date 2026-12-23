// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// compose.mjs: put recorded frames into one picture with a clock that is driven by the frames' own times.
//   node compose.mjs --chrome BIN --scene scene.json --fonts DIR --out DIR
// scene (scenes.py writes it): { w, h, fps, speed, seconds, tail, panes: [{ x, y, w, h, frames: [[ms, file]], crop: [x, y, w, h], size: [W, H], from,
//   name, sub, stop, cover: [ms, ms], radius, device, final }], badge, title, lines: [{ x, y, text, dim, at }] } (times in ms of the recorded run; `from` is
//   the pane's zero). device: a machine of film/devices.js drawn around the pane. final: the text of the clock once it has stopped; the picture stops with it.
//   at: the line appears at that time of the clip and stays.
// Writes DIR/c00001.png ... at a constant frame rate: picture n shows, in every pane, the last frame recorded before
// n / fps * speed seconds after that pane's zero. The clock stops at `stop`, the moment the caption gives.
import { spawn } from "node:child_process";
import { mkdirSync, mkdtempSync, readFileSync, writeFileSync } from "node:fs";
import os from "node:os"; import path from "node:path"; import { pathToFileURL } from "node:url";
const A = new Map(); for (let i = 2; i < process.argv.length; i += 2) A.set(process.argv[i].replace(/^--/, ""), process.argv[i + 1]);
const S = JSON.parse(readFileSync(A.get("scene"), "utf8")), OUT = A.get("out"), F = path.resolve(A.get("fonts")); mkdirSync(OUT, { recursive: true });
const url = (f) => pathToFileURL(path.resolve(f)).href, face = (n, f, w) => `@font-face{font-family:${n};src:url("${url(path.join(F, f))}");font-weight:${w}}`;
const work = mkdtempSync(path.join(os.tmpdir(), "compose-")), page = path.join(work, "p.html");
writeFileSync(page, `<!doctype html><meta charset="utf-8"><style>${face("M", "martianmono.ttf", "100 800")}${face("I", "instrument.ttf", "400 700")}
*{margin:0;box-sizing:border-box}body{width:${S.w}px;height:${S.h}px;background:#0b1420;color:#e9f4f3;font:500 ${S.text ?? 20}px/1.3 I;position:relative;overflow:hidden}
.p{position:absolute;overflow:hidden;background:#101d2e;outline:1px solid #2b405a}.p img{position:absolute;display:block;max-width:none}
.v{position:absolute;inset:0;background:#101d2e}.h{position:absolute;display:flex;align-items:baseline;gap:.7em;white-space:nowrap}.n{font-weight:650}.s{color:#8ea3ba;font-size:.82em}
.c{margin-left:auto;font:600 ${S.clock ?? 34}px/1 M;font-stretch:87%;font-variant-numeric:tabular-nums;letter-spacing:-.02em}.c.on{color:#8fe3dc}
.b{position:absolute;font:600 ${Math.round((S.clock ?? 34) * 0.62)}px/1 M;font-stretch:87%;color:#0b1420;background:#8fe3dc;padding:.32em .55em;border-radius:5px}
.l{position:absolute;height:3px;background:#22344a}.l i{position:absolute;left:0;top:0;bottom:0;background:#6fa8ff}${S.panes.some((p) => p.device) ? `.d{position:absolute;inset:0}</style><body><script src="${url(path.join(import.meta.dirname, "film/devices.js"))}"></script>` : "</style><body>"}</body>`);
const prof = path.join(work, "profile"), port = 21000 + Math.floor(Math.random() * 9000);
const ch = spawn(A.get("chrome"), ["--headless=new", "--hide-scrollbars", "--no-first-run", "--allow-file-access-from-files", "--force-color-profile=srgb", `--remote-debugging-port=${port}`, "--remote-debugging-address=127.0.0.1", `--user-data-dir=${prof}`, pathToFileURL(page).href], { stdio: "ignore" });
try {
	let t; for (let k = 0; k < 200 && !t; k++) { await new Promise((r) => setTimeout(r, 100)); try { t = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find((x) => x.type === "page"); } catch {} }
	const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise((r) => (ws.onopen = r)); let id = 0; const pend = new Map();
	ws.onmessage = (m) => { const d = JSON.parse(m.data); if (d.id) { pend.get(d.id)(d); pend.delete(d.id); } };
	const send = (method, params = {}) => new Promise((r) => { pend.set(++id, r); ws.send(JSON.stringify({ id, method, params })); });
	const ev = async (e) => { const r = (await send("Runtime.evaluate", { expression: e, awaitPromise: true, returnByValue: true })).result; if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description ?? r.exceptionDetails.text); return r.result.value; };
	await send("Page.enable"); await send("Emulation.setDeviceMetricsOverride", { width: S.w, height: S.h, deviceScaleFactor: 1, mobile: false });
	await ev(`(async()=>{const S=${JSON.stringify({ ...S, panes: S.panes.map((p) => ({ ...p, frames: p.frames.map(([ms, f]) => [ms, url(f)]) })) })};window.S=S;await document.fonts.load("600 30px M");await document.fonts.load("500 20px I");
const el=(c,o,t)=>{const e=document.createElement("div");e.className=c;Object.assign(e.style,o);if(t!==undefined)e.textContent=t;document.body.append(e);return e},px=(v)=>v+"px";
if(S.title)el("h",{left:px(S.title.x),top:px(S.title.y),fontSize:px(S.title.size)},S.title.text);
for(const q of S.lines??[])q.el=el(q.dim?"h s":"h",{left:px(q.x),top:px(q.y),fontSize:px(S.text)},q.text);
for(const p of S.panes){const k=p.w/p.crop[2];if(p.device){document.body.insertAdjacentHTML("beforeend",'<svg class="d" width="'+S.w+'" height="'+S.h+'">'+DEVICE[p.device]([p.x,p.y,p.w,p.h],{})+"</svg>");p.radius=CORNER[p.device](p.w)[0]}p.box=el("p",{left:px(p.x),top:px(p.y),width:px(p.w),height:px(p.h),borderRadius:px(p.radius??6),...(p.device?{outline:"0"}:{})});p.img=document.createElement("img");Object.assign(p.img.style,{width:px(p.size[0]*k),height:px(p.size[1]*k),left:px(-p.crop[0]*k),top:px(-p.crop[1]*k)});p.box.append(p.img);p.veil=document.createElement("div");p.veil.className="v";p.box.append(p.veil);
p.clock=document.createElement("span");if(p.name===undefined)continue;const h=el("h",{left:px(p.hx??p.x),top:px(p.hy),width:px(p.hw??p.w)});for(const[c,t]of[["n",p.name],["s",p.sub??""]]){const e=document.createElement("span");e.className=c;e.textContent=t;h.append(e)}p.clock.className="c";if(!p.noclock)h.append(p.clock)}
if(S.badge){const b=el("b",{left:px(S.badge.x),top:px(S.badge.y)},S.badge.text);if(S.badge.right){b.style.left="auto";b.style.right=px(S.badge.right)}}
window.at=async(ms)=>{for(const q of S.lines??[])q.el.style.visibility=ms>=(q.at??0)?"visible":"hidden";for(const p of S.panes){const r=(p.final?Math.min(ms,p.stop)+.001:ms)+p.from;let f=null;for(const x of p.frames){if(x[0]<=r)f=x;else break}const hide=!f||(p.cover&&r>=p.cover[0]&&r<p.cover[1]);p.veil.style.display=hide?"block":"none";if(f&&p.cur!==f[1]){p.cur=f[1];p.img.src=f[1];await p.img.decode()}
const done=p.stop!==undefined&&ms>=p.stop,v=(done?p.stop:ms)/1000;p.clock.textContent=(p.final?done?p.final:(Math.floor(v*10+1e-6)/10).toFixed(1):v.toFixed(p.digits??2))+" s";p.clock.classList.toggle("on",done)}await new Promise(requestAnimationFrame)}})()`);
	const n = Math.round((S.seconds + (S.tail ?? 0)) * S.fps);
	for (let i = 0; i < n; i++) {
		await ev(`at(${Math.min(i / S.fps, S.seconds) * 1000 * (S.speed ?? 1)})`);
		writeFileSync(path.join(OUT, `c${String(i + 1).padStart(5, "0")}.png`), Buffer.from((await send("Page.captureScreenshot", { format: "png", optimizeForSpeed: true })).result.data, "base64"));
	}
	console.log(`${n} pictures, ${(n / S.fps).toFixed(2)} s`);
} finally { ch.kill(); await Promise.race([new Promise((r) => ch.once("exit", r)), new Promise((r) => setTimeout(r, 4000))]); }
