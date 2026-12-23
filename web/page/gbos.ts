// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// gbos.ts: boot the user's own Googlebook OS partitions in this tab. Query: ?w=1920&h=1080&dpi=160&mem=3072&cpus=4&add=kernel+args&session=0&kernel=NAME&profile=1000000&image=own&snap=auto (the first start saves itself, before any input, and later visits go on from it, if the visitor's choice says so; see first-start.ts), dev=1 (window.vm, a root console and android.save for tests), sum=0 (a saved machine is read without comparing its checksums, to measure them), limit=200 (the first start may take so many ms to save: a test of a slow disk), rest=20000 (so many ms without work before the second save)
import { createKernelOn } from "/sdk/js/core/instance.ts";
import { webPlatform } from "/sdk/js/web/platform.ts";
import { preloadGl } from "/sdk/js/core/gl.ts";
import { dropImage, ownDisks, ownImage } from "/image.ts";
import { named } from "/machine.ts";
import { FORMAT, forget, load, save } from "/snap.ts";
import { complete, desktop, firstStart, offer, remembered, resting, settled, WINDOWS } from "/first-start.ts";
import { atWork, onTime, patience } from "/timers.ts";
import { policyDisk, preparePolicy } from "/prepare.ts";
onTime(new Worker(new URL("/timer-worker.ts", location.href), { type: "module", name: "gbos-timer" }));
const Q = new URLSearchParams(location.search), num = (k, d) => Number(Q.get(k) ?? d);
const W = num("w", 1920), H = num("h", 1080), DPI = num("dpi", 160), t = () => performance.now();
const canvas = document.getElementById("s"), st = document.getElementById("st"), logEl = document.getElementById("log"); canvas.width = W; canvas.height = H;
const marks = {}, state = {}, facts = {}, lines = [];
window.android = { marks, state, facts, lines };
if (Q.get("why")) { state.saved = `not used: ${Q.get("why")}`; lines.push(`[page] the saved machine was not used: ${Q.get("why")}`); }
const mark = (k) => { if (marks[k] === undefined) { marks[k] = Math.round(t()); show(); if (k === "home_screen_line" && stop) { plain(); say(stop); } } };
const show = () => { st.textContent = Object.entries(state).map(([k, v]) => `${k}: ${v}`).join("  |  ") + "\n" + Object.entries(marks).map(([k, v]) => `${k} ${(v / 1000).toFixed(1)}s`).join("  "); };
const RULES = [[/Run \/init as init process/, "kernel_up"], [/init second stage started/, "init_second_stage"], [/starting service 'zygote'/, "zygote_start"], [/boot_progress_preload_end/, "preload_end"],
	[/boot_progress_system_run/, "system_server"], [/boot_progress_ams_ready/, "ams_ready"], [/boot_progress_enable_screen/, "enable_screen"], [/unkwatch: home screen/, "home_screen_line"], [/ boot=1 /, "boot_completed"], [/uc_finish_user_unlocked_completed: \[?10\b/, "user_unlocked"]];
const dec = new TextDecoder(); let tail = "";
function onOutput(b) {
	tail += dec.decode(b, { stream: true }); const ls = tail.split("\n"); tail = ls.pop();
	for (const l of ls) { const s = l.replace(/\r/g, ""); lines.push(`${(t() / 1000).toFixed(2)} ${s}`); for (const [re, k] of RULES) if (marks[k] === undefined && re.test(s)) mark(k); }
	logEl.textContent = lines.slice(-5).map((l) => l.slice(0, 220)).join("\n");
}
const cfg = await (await fetch("/config.json")).json();
// The three official partitions: ?image=own reads them from the file the user chose (kept in this browser); else the local helper serves them.
const web = (url) => (url?.kind ? url : { kind: "http", url: new URL(url, location.href).href, readOnly: true, prefetch: false, httpCache: false }), etag = async (u) => (await fetch(u, { method: "HEAD" })).headers.get("etag");
// The choice, the words and the buttons of ?snap=auto. The image cannot go while a machine runs from it: the page starts again and deletes it first.
const wanted = Q.get("snap") === "auto", mind = remembered(), afresh = () => { const u = new URL(location.href); for (const k of ["why", "times"]) u.searchParams.delete(k); location.replace(u); }, choice = document.getElementById("keep"); choice.hidden = !wanted;
const say = wanted ? firstStart(document.getElementById("first"), document.querySelector("#bring label"), choice, mind, forget, () => { sessionStorage.setItem("gbos-drop", "1"); location.reload(); }, afresh) : null;
if (wanted && sessionStorage.getItem("gbos-drop")) { sessionStorage.removeItem("gbos-drop"); try { await dropImage(); await forget(); mind.fresh(); say("dropped"); } catch (e) { lines.push(`[page] delete: ${e?.stack ?? e}`); say("busy"); await new Promise(() => {}); } }
if (cfg.recovery) offer(document.getElementById("fetch"));
let busy: (() => void) | null = null; const idle = () => { busy?.(); busy = null; }; // the visitor waits for the import and for the first start
const own = Q.get("image") === "own" ? await ownImage((k, v) => { state[k] = v; show(); if (v.endsWith("%")) busy ??= atWork(); else idle(); }, (lost) => { if (lost) say?.("lost"); }, cfg.recovery) : null; if (own) { facts.image = own; mark("image_ready"); }
if (cfg.parts) { const { have, hear } = await import("/parts.ts"); hear((p) => { state.parts = `${Math.round(p * 100)} %`; show(); }); await have(cfg.parts, document.baseURI); mark("parts_ready"); } // from a web address: site/make.mjs
let stop = wanted ? mind.stop : null, auto = wanted && !stop; if (stop) { facts.stop = stop; void forget().catch((e) => lines.push(`[page] delete: ${e?.stack ?? e}`)); } // no desktop is kept: an old one only takes room
// The last disk, if there is one: the image's system_b, its apps' precompiled code (?other=0: without it).
const code = Q.get("other") === "0" ? [] : own ? ownDisks(own, true) : cfg.disks.slice(5, 6).map(web), other = code.length > 0, disks = [web(cfg.disks[0]), ...(own ? ownDisks(own) : cfg.disks.slice(1, 4).map(web)), web(cfg.disks[4]), ...code];
const kernelUrl = new URL(Q.get("kernel") ? `/kernel/${Q.get("kernel")}.wasm` : "/kernel.wasm", location.href), gl = new URL("/virgl/virgl.mjs", location.href);
const base = "console=hvc0 rdinit=/init printk.devkmsg=on kwinput.touch=1 kw.uts_release=6.6.117-unkernel gbos.disks=system:wdb,system_ext:wdc,product:wdd,vendor:wde/vendor,odm:wde/odm,vendor_dlkm:wde/vendor_dlkm,system_dlkm:wde/system_dlkm" + (other ? ",other:wdf " : " ");
// The policy for this system over this vendor: made when the image is brought (or with ?prepare=1), used when it is there (?prep=0: init compiles it).
const policyOf = JSON.stringify(await Promise.all(disks.slice(1, 5).map((d) => d.stamp ?? etag(d.url))));
if (Q.get("prepare") === "1" || own?.fresh) {
	state.stage = "preparing your image"; show(); if (auto) say("starting"); // else the page says nothing for about five seconds
	await preparePolicy(() => createKernelOn(webPlatform(kernelUrl), { worker: true, cpus: 2, kernel: kernelUrl, memoryMiB: 1024, vsock: true, cmdline: `${base}gbos.prepare=1`, disks, onOutput: (b) => lines.push(...dec.decode(b).split("\n").filter(Boolean).map((l) => `[prepare] ${l.trimEnd()}`)), log: (m) => lines.push(`[prepare sdk] ${m}`) }), policyOf)
		.then((r) => { facts.prepared = r; }, (e) => { facts.prepared = String(e?.message ?? e); lines.push(`[page] prepare: ${e?.stack ?? e}`); }); mark("prepared");
}
const policy = Q.get("prep") === "0" ? null : await policyDisk(policyOf); if (policy) disks.push(policy);
const cmdline = base + (policy ? `gbos.prep=wd${"abcdefgh"[disks.length - 1]} ` : "") + (Q.get("add") ?? "") +
	` -- androidboot.hardware=virtio androidboot.selinux=permissive androidboot.verifiedbootstate=orange androidboot.lcd_density=${DPI} androidboot.hwui_renderer=skiagl androidboot.nobootanim=1`;
// The machine, as createKernelOn gets it below. What a saved one belongs to is named after this, so whatever is added here counts (machine.ts).
const machine = { worker: true, cpus: num("cpus", 4), memoryMiB: num("mem", 3072), vsock: true, cmdline, disks, gpu: true, gl: { module: gl, forwarder: false, ...(Q.get("session") === "0" ? {} : { snapshots: true }) }, display: { width: W, height: H, dpi: DPI } };
// A saved machine starts only on the very files, options and browser version it was made with; anything of these unknown: none is saved or used.
const again = Q.has("why"), times = num("times", 0), browser = async () => (await navigator.userAgentData?.getHighEntropyValues?.(["fullVersionList"]))?.fullVersionList?.map((b) => `${b.brand} ${b.version}`).sort().join() || navigator.userAgent;
const made = auto ? [cfg.build, await browser(), ...(await Promise.all([kernelUrl.href, gl.href, new URL("/virgl/virgl.wasm", location.href).href].map(etag)))] : [], stamps = auto ? await Promise.all(disks.map((d) => d.stamp ?? etag(d.url))) : [], nameless = [...made, ...stamps].some((s) => !s);
if (nameless) { facts.nosave = "a file of this machine has no version stamp (ETag), so a saved machine could not be matched to it"; lines.push(`[page] ${facts.nosave}`); }
const key = auto && !nameless ? JSON.stringify([FORMAT, ...made, named(machine, stamps)]) : null;
if (key) { if (Q.get("dev") === "1") window.android.save = (o) => save(vm, key, o); mark("r_begin"); } // the page saves once, before any input, and offers no other save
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
const reading = key && !again ? load(key, mark, Q.get("overlap") !== "0", Q.get("sum") !== "0") : null, preloaded = early && Q.get("session") !== "0" ? preloadGl(gl, undefined, sdkLog) : undefined; void preloaded?.then(() => mark("r_renderer"), () => {});
const saved = reading ? await reading.catch(async (e) => { lines.push(`[page] saved machine: ${e?.stack ?? e}`); state.saved = `not used: ${e?.message ?? e}`; await badOneGoes(); if ((stop = mind.stop)) { facts.stop = stop; auto = false; } return null; }) : null; // the second in a row: this visit makes no new one either
const restore = saved?.restore ?? null; facts.restored = !!restore; if (saved) facts.settled = saved.settled; mark("create");
// A saved machine that does not start, or whose pictures come back other than they were saved: this visit boots the image instead, and
// the bad one goes at once, as the new one needs its room. After the second in a row no new one is made (first-start.ts, `stop`).
function badOneGoes() { mind.failed(); return Promise.race([forget(), new Promise((r) => setTimeout(r, 5000))]).catch((e) => void lines.push(`[page] delete: ${e?.stack ?? e}`)); }
async function bootInstead(why: string) { if (restore) await badOneGoes(); const u = new URL(location.href); u.searchParams.set("why", why.slice(0, 200)); u.searchParams.set("times", String(times + 1)); location.replace(u); }
// Android can end while it starts: it restarts itself when a service it cannot do without fails (seen once in 31 starts), and here that is
// the end of the machine. The page then starts it again by itself, twice at most, and after that says that it did not start, with a button.
const startOver = (why: string, most: number) => { if (!(times < most)) return false; void bootInstead(why); return true; }, newest = () => Object.keys(marks).at(-1);
const plain = () => { const u = new URL(location.href); if (!u.searchParams.has("why")) return; for (const k of ["why", "times"]) u.searchParams.delete(k); history.replaceState(null, "", u); }; // it runs: a reload is a new visit
// The GPU's contents are compared with the saved ones while Android runs already (?check=now: before it starts).
const restoreChecked = Q.get("check") === "now" ? undefined : (why?: string) => { if (why) return void bootInstead(why); facts.checked = true; mark("checked"); mind.worked(); };
const vm = await createKernelOn(platform, {
	...machine, gl: Q.get("session") === "0" ? machine.gl : { ...machine.gl, restoreChecked, preloaded }, kernel: await kernel, ...(restore ? { restore, transferRestore: true } : {}),
	...(Q.get("profile") ? { profile: { hz: 0, insns: num("profile", 1000000) } } : {}),
	onOutput, log: sdkLog, onProgress: (p) => { state.stage = p.stage; mark(`p_${p.stage}`); },
	onDisplay: (d) => { state.display = d ? `${d.width}x${d.height}` : "closed"; show(); }, onInput: (i) => { if (i.tablet) mark("touch_open"); },
}).catch(async (e) => {
	state.error = String(e?.stack ?? e); show(); if (restore) { void bootInstead(await saved.filled.then(() => String(e?.message ?? e), (f) => String(f?.message ?? f))); await new Promise(() => {}); }
	throw e;
});
const sh = (c, ms = 60000) => vm.exec("/system/bin/sh", ["-c", c], { timeout: ms, user: "root" }); if (Q.get("dev") === "1") { window.vm = vm; window.android.exec = sh; }
// ?snap=auto and nothing to go on from: this start is the first. Clicks wait until it is saved, so the save holds nothing of the visitor's.
const STUCK = num("stuck", 90000); let open = !auto || !!restore, touched = false, held: (() => void)[] | null = null; if (stop) say(stop); else if (restore) { if (saved.settled) say("restored"); else void later("restored"); } else if (auto) void first();
/**
 * Waits until `there` says that the start is through. A start can also stand still for good (seen once in about 50, in the package manager):
 * no new step for `ms` in sight of the visitor, and the page starts it again, once. False: it did not come, and the page starts no other.
 * The sign of an end is the machine's own; Android that starts its screen or its zygote a second time is not started again.
 */
async function comes(there: () => boolean, ms: number) {
	for (let n = 0, late = patience(ms); !there(); await new Promise((r) => setTimeout(r, 200))) {
		const m = Object.keys(marks).length; if (m !== n) { n = m; late = patience(ms); } if (!state.ended && !late()) continue;
		if (startOver(`the start ${state.ended ? "ended" : "stopped"} after ${newest()}`, state.ended ? 2 : 1)) await new Promise(() => {}); return false;
	}
	return true;
}
// A visit that keeps no desktop, for whatever reason. It is given twice the time: on a slow computer another start is worse than a wait. With ?snap=0 nothing starts again, or a measurement would not see it.
if (stop) void comes(() => marks.home_screen_line !== undefined, 2 * STUCK).then((yes) => { if (!yes) { say("dead"); plain(); } });
async function first() {
	say("starting"); busy ??= atWork(); setTimeout(idle, 1200000);
	try {
		if (!key) throw new Error(facts.nosave);
		if (!(await comes(() => marks.home_screen_line !== undefined && marks.user_unlocked !== undefined, STUCK))) throw Object.assign(new Error("Android did not start"), { name: "NoStartError" });
		// Asked again right before the save: the launcher may have begun its redraw just then.
		const whole = async () => complete((await sh(WINDOWS, 20000).catch(() => null))?.stdout ?? ""), last = patience(num("whole", 300000)), pace = Math.min(6, Math.max(1, (marks.user_unlocked - marks.kernel_up) / 40000));
		do marks.desktop_drawn = await settled(canvas, desktop(whole, last), pace) ?? undefined; while (!(await whole())); // the calendar on it may still be loading: waiting for that took over 45 s more in 2 of 3 starts, and on a later visit it takes 5 to 30 s
		// A texture in a format that cannot be read back exactly (RGB565 seen) makes a save refuse; such a surface is often gone soon.
		for (let left = 5; ; left--) try { facts.saved = await save(vm, key, { replace: true, idle: 0, limit: num("limit", 120000) }); break; } catch (e) { if (!left || !/not saved approximately/.test(e?.message)) throw e; facts.saveAgain = 6 - left; await new Promise((r) => setTimeout(r, 3000)); }
		mark("first_saved"); mind.noLater(false); void later("saved").finally(idle);
	} catch (e) { facts.unsaved = String(e?.message ?? e); mark("first_failed"); idle(); lines.push(`[page] first start: ${e?.stack ?? e}`); if (e?.name === "SaveTooSlowError") mind.tooSlow(); say(e?.name === "NoStartError" ? "dead" : "failed", e); }
	open = true; plain();
}
/**
 * The first save catches Android in the middle of the work of its first start, and every visit from it does that work again: apps
 * open slowly. So the machine is saved once more when it has nothing left to do, on the first start or on a later visit, whichever
 * comes to it. Never after a touch: what the visitor did is not kept. The first save stays until this one is whole.
 */
async function later(state: "saved" | "restored") {
	if (mind.late) return say(state); say(state, undefined, true);
	const ticks = async (): Promise<[number, number]> => { const n = (await sh("head -n 1 /proc/stat", 20000)).stdout.trim().split(/\s+/).slice(1, 9).map(Number), all = n.reduce((a, b) => a + b, 0); return [all - n[3] - n[4], all]; };
	try {
		for (let left = 5; await resting(ticks, () => touched || !!state.ended || mind.stop !== null, num("rest", 20000)); left--) {
			open = false; held = []; // a click in the second that the save takes waits for its end
			try { facts.later = await save(vm, key, { settled: true, idle: 0, limit: num("limit", 120000) }); if (facts.later) mark("later_saved"); break; }
			catch (e) { if (left && /not saved approximately/.test(e?.message)) continue; mind.noLater(true); throw e; } finally { open = true; const all = held; held = null; for (const f of all) f(); }
		}
	} catch (e) { facts.notLater = String(e?.message ?? e); lines.push(`[page] second save: ${e?.stack ?? e}`); }
	if (mind.stop === null) say(state);
}
if (restore) void sh("service call SurfaceFlinger 1004", 10000).then(() => mark("woken"), (e) => lines.push(`[page] wake: ${e}`)); // a still screen draws nothing by itself
void vm.exited.then((r) => { state.ended = JSON.stringify(r); show(); });
const ctx = canvas.getContext("2d"); let force = true, shown = -1, image = new ImageData(W, H); facts.pictures = 0;
const small = document.createElement("canvas");
function draw() {
	const drew = vm.gl?.gpu?.drawFrame(ctx, force) ?? null;
	if (drew) { force = false; facts.pictures++; mark("first_frame"); mark("first_scanout"); if (vm.evdev?.tabletOpen) mark("touchable"); }
	else if (drew === null && vm.frameSeq !== shown) {
		const f = vm.frame(image.data); if (f) { if (f.width !== image.width || f.height !== image.height) image = new ImageData(new Uint8ClampedArray(f.data), f.width, f.height);
			small.width = f.width; small.height = f.height; small.getContext("2d").putImageData(image, 0, 0); ctx.drawImage(small, 0, 0, W, H); shown = vm.frameSeq; mark("first_frame"); }
	}
}
(function step() { draw(); requestAnimationFrame(step); })();
// A hidden page gets no such call; the first start looks at the picture all the same.
const unseen = () => { if (document.hidden) { draw(); setTimeout(unseen, 250); } }; document.addEventListener("visibilitychange", unseen); unseen();
if (Q.get("dev") === "1") window.android.profile = async () => { const p = await vm.profile(); return p && { totals: p.totals, where: p.where, comms: p.comms.slice(0, 60), files: p.files.slice(0, 60), pages: p.pages.slice(0, 40), rows: p.rows.length }; };
// A check: press at (x, y) of the screen (0 to 1) and time the first changed picture and the first one changed in `share` of its area.
if (Q.get("dev") === "1") window.android.respond = async (x, y, share = 0.2, most = 60000) => {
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
const input = (f: () => void) => { if (open) f(); else held?.push(f); }; // before the first save nothing gets through
canvas.addEventListener("pointerdown", (e) => { if (!open && !held) return; touched = true; canvas.setPointerCapture(e.pointerId); const p = pos(e); input(() => { vm.evdev?.moveTo(...p); vm.evdev?.tabletButton(BTN_LEFT, true); }); });
canvas.addEventListener("pointermove", (e) => { if (e.buttons) { const p = pos(e); input(() => vm.evdev?.moveTo(...p)); } });
for (const k of ["pointerup", "pointercancel"]) canvas.addEventListener(k, () => input(() => vm.evdev?.tabletButton(BTN_LEFT, false)));
