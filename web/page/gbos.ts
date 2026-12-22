// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// gbos.ts: boot the user's own Googlebook OS partitions in this tab. Query: ?w=1920&h=1080&dpi=160&mem=3072&cpus=4&add=kernel+args&session=0&kernel=NAME&profile=1000000&image=own&snap=1 (the desktop can be saved in this browser; the next visit goes on from there)
import { createKernelOn } from "/sdk/js/core/instance.ts";
import { webPlatform } from "/sdk/js/web/platform.ts";
import { preloadGl } from "/sdk/js/core/gl.ts";
import { ownDisks, ownImage } from "/image.ts";
import { load, save } from "/snap.ts";
import { saveBar } from "/save-bar.ts";
import { policyDisk, preparePolicy } from "/prepare.ts";
const Q = new URLSearchParams(location.search), num = (k, d) => Number(Q.get(k) ?? d);
const W = num("w", 1920), H = num("h", 1080), DPI = num("dpi", 160), t = () => performance.now();
const canvas = document.getElementById("s"), st = document.getElementById("st"), logEl = document.getElementById("log"); canvas.width = W; canvas.height = H;
const marks = {}, state = {}, facts = {}, lines = [];
window.android = { marks, state, facts, lines };
if (Q.get("why")) { state.saved = `not used: ${Q.get("why")}`; lines.push(`[page] the saved machine was not used: ${Q.get("why")}`); }
const mark = (k) => { if (marks[k] === undefined) { marks[k] = Math.round(t()); show(); } };
const show = () => { st.textContent = Object.entries(state).map(([k, v]) => `${k}: ${v}`).join("  |  ") + "\n" + Object.entries(marks).map(([k, v]) => `${k} ${(v / 1000).toFixed(1)}s`).join("  "); };
const RULES = [[/Run \/init as init process/, "kernel_up"], [/init second stage started/, "init_second_stage"], [/starting service 'zygote'/, "zygote_start"], [/boot_progress_preload_end/, "preload_end"],
	[/boot_progress_system_run/, "system_server"], [/boot_progress_ams_ready/, "ams_ready"], [/boot_progress_enable_screen/, "enable_screen"], [/unkwatch: home screen/, "home_screen_line"], [/ boot=1 /, "boot_completed"]];
const dec = new TextDecoder(); let tail = "";
function onOutput(b) {
	tail += dec.decode(b, { stream: true }); const ls = tail.split("\n"); tail = ls.pop();
	for (const l of ls) { const s = l.replace(/\r/g, ""); lines.push(`${(t() / 1000).toFixed(2)} ${s}`); for (const [re, k] of RULES) if (marks[k] === undefined && re.test(s)) { mark(k); if (k === "home_screen_line") bar?.show(true); } }
	logEl.textContent = lines.slice(-5).map((l) => l.slice(0, 220)).join("\n");
}
const cfg = await (await fetch("/config.json")).json();
// The three official partitions: ?image=own reads them from the file the user chose (kept in this browser); else the local helper serves them.
const web = (url) => ({ kind: "http", url: new URL(url, location.href).href, readOnly: true, prefetch: false, httpCache: false }), etag = async (u) => (await fetch(u, { method: "HEAD" })).headers.get("etag");
const own = Q.get("image") === "own" ? await ownImage((k, v) => { state[k] = v; show(); }) : null; if (own) { facts.image = own; mark("image_ready"); }
// The last disk, if there is one: the image's system_b, its apps' precompiled code (?other=0: without it).
const code = Q.get("other") === "0" ? [] : own ? ownDisks(own, true) : cfg.disks.slice(5, 6).map(web), other = code.length > 0, disks = [web(cfg.disks[0]), ...(own ? ownDisks(own) : cfg.disks.slice(1, 4).map(web)), web(cfg.disks[4]), ...code];
const kernelUrl = new URL(Q.get("kernel") ? `/kernel/${Q.get("kernel")}.wasm` : "/kernel.wasm", location.href), gl = new URL("/virgl/virgl.mjs", location.href);
const base = "console=hvc0 rdinit=/init printk.devkmsg=on kwinput.touch=1 kw.uts_release=6.6.117-unkernel gbos.disks=system:wdb,system_ext:wdc,product:wdd,vendor:wde/vendor,odm:wde/odm,vendor_dlkm:wde/vendor_dlkm,system_dlkm:wde/system_dlkm" + (other ? ",other:wdf " : " ");
// The policy for this system over this vendor: made when the image is brought (or with ?prepare=1), used when it is there (?prep=0: init compiles it).
const policyOf = JSON.stringify(await Promise.all(disks.slice(1, 5).map((d) => d.stamp ?? etag(d.url))));
if (Q.get("prepare") === "1" || own?.fresh) {
	state.stage = "preparing your image"; show();
	await preparePolicy(() => createKernelOn(webPlatform(kernelUrl), { worker: true, cpus: 2, kernel: kernelUrl, memoryMiB: 1024, vsock: true, cmdline: `${base}gbos.prepare=1`, disks, onOutput: (b) => lines.push(...dec.decode(b).split("\n").filter(Boolean).map((l) => `[prepare] ${l.trimEnd()}`)), log: (m) => lines.push(`[prepare sdk] ${m}`) }), policyOf)
		.then((r) => { facts.prepared = r; }, (e) => { facts.prepared = String(e?.message ?? e); lines.push(`[page] prepare: ${e?.stack ?? e}`); }); mark("prepared");
}
const policy = Q.get("prep") === "0" ? null : await policyDisk(policyOf); if (policy) disks.push(policy);
const cmdline = base + (policy ? `gbos.prep=wd${"abcdefgh"[disks.length - 1]} ` : "") + (Q.get("add") ?? "") +
	` -- androidboot.hardware=virtio androidboot.selinux=permissive androidboot.verifiedbootstate=orange androidboot.lcd_density=${DPI} androidboot.hwui_renderer=skiagl androidboot.nobootanim=1`;
// A saved machine starts only on the very files and settings it was made with. After one that did not start (?why), this visit can save a new one.
const again = Q.has("why"), key = Q.get("snap") === "1" || again ? JSON.stringify([cmdline, num("cpus", 4), num("mem", 3072), W, H, DPI, await Promise.all([...[kernelUrl.href, gl.href, new URL("/virgl/virgl.wasm", location.href).href].map(etag), ...disks.map((d) => d.stamp ?? etag(d.url))])]) : null;
if (key) { window.android.save = (o) => save(vm, key, o); mark("r_begin"); }
const el = document.getElementById("save"), bar = key ? saveBar(el, el.firstChild, el.lastChild, async () => {
	const f = await window.android.save(), u = new URL(location.href); facts.saved = f; u.searchParams.set("snap", "1"); u.searchParams.delete("why"); history.replaceState(null, "", u); return f.bytes + f.gpuBytes; // the address that comes back here
}) : null;
// While the saved memory is read, the rest gets ready: the kernel module and the kernel's worker off this thread, the renderer on it (?early=0: one after the other).
const early = !!key && !again && Q.get("early") !== "0", sdkLog = (m: string) => lines.push(`[sdk] ${m}`), platform = webPlatform(kernelUrl, { module: gl });
function compiled() {
	const w = new Worker(new URL("/kernel-worker.ts", location.href), { type: "module", name: "gbos-kernel-module" }); w.postMessage({ url: kernelUrl.href, smp: num("cpus", 4) > 1 });
	return new Promise((res) => { w.onmessage = (e) => { if (e.data.module) mark("r_compiled"); else lines.push(`[page] kernel module: ${e.data.error}`); res(e.data.module ?? kernelUrl); }; w.onerror = () => res(kernelUrl); }).finally(() => w.terminate()); // failed: createKernelOn compiles it, or says why not
}
/** The worker of the next kernel, started now: what it says before the kernel listens is kept for it. */
function started(spawn) {
	const w = spawn(), said = []; let to = null, taken = false; w.listen({ message: (m) => (to ? to.message(m) : said.push(["message", m])), error: (e) => (to ? to.error(e) : said.push(["error", e])) });
	return () => { if (taken) return spawn(); taken = true; return { post: w.post, terminate: w.terminate, listen(h) { to = h; for (const [k, v] of said.splice(0)) h[k](v); } }; };
}
const kernel = early ? compiled() : kernelUrl; if (early) platform.spawnWorker = started(platform.spawnWorker);
const reading = key && !again ? load(key, mark, Q.get("overlap") !== "0") : null, preloaded = early && Q.get("session") !== "0" ? preloadGl(gl, undefined, sdkLog) : undefined; void preloaded?.then(() => mark("r_renderer"), () => {});
const saved = reading ? await reading.catch((e) => { lines.push(`[page] saved machine: ${e?.stack ?? e}`); return null; }) : null;
const restore = saved?.restore ?? null; facts.restored = !!restore; mark("create");
// A saved machine that does not start, or whose pictures come back other than they were saved, is kept, and this visit boots the image instead.
function bootInstead(why: string) { const u = new URL(location.href); u.searchParams.set("snap", "0"); u.searchParams.set("why", why.slice(0, 200)); location.replace(u); }
// The GPU's contents are compared with the saved ones while Android runs already (?check=now: before it starts).
const restoreChecked = Q.get("check") === "now" ? undefined : (why?: string) => { if (why) return bootInstead(why); facts.checked = true; mark("checked"); bar?.show(true); };
const vm = await createKernelOn(platform, {
	worker: true, ...(restore ? { restore, transferRestore: true } : {}), cpus: num("cpus", 4), kernel: await kernel, memoryMiB: num("mem", 3072), vsock: true, cmdline,
	disks,
	gpu: true, gl: Q.get("session") === "0" ? { module: gl, forwarder: false } : { module: gl, forwarder: false, snapshots: true, restoreChecked, preloaded }, display: { width: W, height: H, dpi: DPI },
	...(Q.get("profile") ? { profile: { hz: 0, insns: num("profile", 1000000) } } : {}),
	onOutput, log: sdkLog, onProgress: (p) => { state.stage = p.stage; mark(`p_${p.stage}`); },
	onDisplay: (d) => { state.display = d ? `${d.width}x${d.height}` : "closed"; show(); }, onInput: (i) => { if (i.tablet) mark("touch_open"); },
}).catch(async (e) => {
	state.error = String(e?.stack ?? e); show(); if (restore) { bootInstead(String(e?.message ?? e)); await new Promise(() => {}); }
	throw e;
});
window.vm = vm; window.android.exec = (c, ms = 60000) => vm.exec("/system/bin/sh", ["-c", c], { timeout: ms, user: "root" });
if (restore) void window.android.exec("service call SurfaceFlinger 1004", 10000).then(() => mark("woken"), (e) => lines.push(`[page] wake: ${e}`)); // a still screen draws nothing by itself
void vm.exited.then((r) => { state.ended = JSON.stringify(r); show(); bar?.show(false); });
const ctx = canvas.getContext("2d"); let force = true, shown = -1, image = new ImageData(W, H); facts.pictures = 0;
const small = document.createElement("canvas");
(function step() {
	const drew = vm.gl?.gpu?.drawFrame(ctx, force) ?? null;
	if (drew) { force = false; facts.pictures++; mark("first_frame"); mark("first_scanout"); if (vm.evdev?.tabletOpen) mark("touchable"); }
	else if (drew === null && vm.frameSeq !== shown) {
		const f = vm.frame(image.data); if (f) { if (f.width !== image.width || f.height !== image.height) image = new ImageData(new Uint8ClampedArray(f.data), f.width, f.height);
			small.width = f.width; small.height = f.height; small.getContext("2d").putImageData(image, 0, 0); ctx.drawImage(small, 0, 0, W, H); shown = vm.frameSeq; mark("first_frame"); }
	}
	requestAnimationFrame(step);
})();
window.android.profile = async () => { const p = await vm.profile(); return p && { totals: p.totals, where: p.where, comms: p.comms.slice(0, 60), files: p.files.slice(0, 60), pages: p.pages.slice(0, 40), rows: p.rows.length }; };
// A check: press at (x, y) of the screen (0 to 1) and time the first changed picture and the first one changed in `share` of its area.
window.android.respond = async (x, y, share = 0.2, most = 60000) => {
	const c = document.createElement("canvas"); c.width = 192; c.height = 108; const k = c.getContext("2d", { willReadFrequently: true }), grab = () => { k.drawImage(canvas, 0, 0, 192, 108); return k.getImageData(0, 0, 192, 108).data; };
	vm.evdev?.moveTo(x, y); await new Promise((r) => setTimeout(r, 1500)); const base = grab(), t0 = t(), out = {};
	vm.evdev?.tabletButton(0x110, true); setTimeout(() => vm.evdev?.tabletButton(0x110, false), 60);
	while (t() - t0 < most) {
		await new Promise(requestAnimationFrame); const d = grab(); let n = 0; for (let i = 0; i < d.length; i += 4) if (Math.abs(d[i] - base[i]) + Math.abs(d[i + 1] - base[i + 1]) + Math.abs(d[i + 2] - base[i + 2]) > 48) n++;
		const f = n / (d.length / 4); if (f > 0.0005 && out.firstMs === undefined) out.firstMs = Math.round(t() - t0); if (f >= share) { out.shareMs = Math.round(t() - t0); break; }
	}
	return out;
};
const BTN_LEFT = 0x110, pos = (e) => { const r = canvas.getBoundingClientRect(), k = Math.min(r.width / W, r.height / H), w = W * k, h = H * k; return [(e.clientX - r.left - (r.width - w) / 2) / w, (e.clientY - r.top - (r.height - h) / 2) / h].map((v) => Math.min(1, Math.max(0, v))); };
canvas.addEventListener("pointerdown", (e) => { canvas.setPointerCapture(e.pointerId); vm.evdev?.moveTo(...pos(e)); vm.evdev?.tabletButton(BTN_LEFT, true); });
canvas.addEventListener("pointermove", (e) => { if (e.buttons) vm.evdev?.moveTo(...pos(e)); });
for (const k of ["pointerup", "pointercancel"]) canvas.addEventListener(k, () => vm.evdev?.tabletButton(BTN_LEFT, false));
