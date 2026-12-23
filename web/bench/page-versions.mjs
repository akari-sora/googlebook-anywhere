// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// page-versions.mjs: a desktop saved in one version of Chrome, opened in another; and a broken save.
//   node page-versions.mjs --save BIN --open BIN --profile DIR --work DIR --url URL --out DIR [--rounds 5] [--break memory|picture]
// URL: with dev=1&save=1 (the clicks are checked in the guest, and the page saves). --profile: a browser profile that has the image (page-import.mjs --profile); each round works on a copy of it in --work.
// A round: 1. BIN of --save makes the first start and saves the desktop. 2. BIN of --open comes back from it, and a click opens Settings.
// 3. It comes back once more, nobody touches it, and it saves the desktop again. 4. It comes back from its own save, and Settings opens.
// --break: the save of step 1 is whole for the page, but the machine in it is dead: `memory`, the kernel's own data is gone; `picture`, what
// draws the screen is gone. Then step 2 must make a first start by itself, and step 3 must come back from that.
// Prints a line for each step, writes OUT/ROUND-STEP.jpg and OUT/result.json; ends with 1 if a step went wrong.
import { gl } from "./gl.mjs"; import { spawn, spawnSync } from "node:child_process";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import path from "node:path";
const A = new Map(); for (let i = 2; i < process.argv.length; i += 2) A.set(process.argv[i].replace(/^--/, ""), process.argv[i + 1]);
const g = (k, d) => A.get(k) ?? d, sleep = (ms) => new Promise((r) => setTimeout(r, ms)), OUT = g("out"), WORK = g("work"), URL_ = g("url"), BREAK = g("break"); mkdirSync(OUT, { recursive: true }); mkdirSync(WORK, { recursive: true });
let ch = null; const end = (code) => { ch?.kill("SIGKILL"); process.exit(code); }; for (const k of ["SIGALRM", "SIGTERM", "SIGINT"]) process.on(k, () => end(1));

/** One visit with the browser `bin`; `f` gets what it can do there. */
async function visit(bin, profile, more, f) {
	const port = 21000 + Math.floor(Math.random() * 9000), gone = new Promise((r) => { ch = spawn(bin, ["--headless=new", ...gl(g("gl")), "--no-first-run", "--no-default-browser-check", "--disable-background-networking", "--disable-component-update", "--disable-sync", "--mute-audio", "--window-size=2000,1300", `--remote-debugging-port=${port}`, "--remote-debugging-address=127.0.0.1", `--user-data-dir=${profile}`, "about:blank"], { stdio: "ignore" }); ch.once("exit", r); });
	let tg; for (let k = 0; k < 200 && !tg; k++) { await sleep(100); try { tg = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find((t) => t.type === "page"); } catch {} } if (!tg) throw new Error("the browser did not start");
	const ws = new WebSocket(tg.webSocketDebuggerUrl); await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; }); let id = 0; const pend = new Map(); ws.onmessage = (m) => { const d = JSON.parse(m.data); pend.get(d.id)?.(d); pend.delete(d.id); };
	const send = (method, params = {}) => new Promise((r) => { pend.set(++id, r); ws.send(JSON.stringify({ id, method, params })); }), ev = async (e) => { const r = (await send("Runtime.evaluate", { expression: e, returnByValue: true, awaitPromise: true })).result; if (r?.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description ?? r.exceptionDetails.text); return r?.result?.value; };
	const page = {
		ev, sh: (c) => ev(`window.android.exec(${JSON.stringify(c)}, 30000).then((r) => r.stdout + r.stderr)`),
		/** Until one of the marks is there: all that the page knows then. */
		async until(marks, secs) { for (const t = performance.now(); performance.now() - t < secs * 1000; await sleep(250)) { const s = JSON.parse(await ev("JSON.stringify(window.android ? { marks: window.android.marks, facts: window.android.facts, state: window.android.state, page: window.android.lines.filter((l) => l.startsWith('[page]')), query: location.search } : null)").catch(() => "null")); if (s && marks.some((m) => s.marks[m] !== undefined)) return s; } throw new Error(`none of ${marks} within ${secs} s: ${await ev("JSON.stringify([window.android?.marks, window.android?.state, location.search])").catch(String)}`); },
		async click(x, y) { const [px, py] = JSON.parse(await ev(`(() => { const c = document.getElementById("s"), r = c.getBoundingClientRect(), k = Math.min(r.width / c.width, r.height / c.height), w = c.width * k, h = c.height * k; return JSON.stringify([r.left + (r.width - w) / 2 + ${x} * w, r.top + (r.height - h) / 2 + ${y} * h]); })()`)); for (const type of ["mousePressed", "mouseReleased"]) { await send("Input.dispatchMouseEvent", { type, x: px, y: py, button: "left", buttons: type === "mousePressed" ? 1 : 0, clickCount: 1 }); await sleep(80); } },
		async shot(name) { writeFileSync(path.join(OUT, `${name}.jpg`), Buffer.from((await ev(`(() => { const c = document.createElement("canvas"); c.width = 1280; c.height = 720; c.getContext("2d").drawImage(document.getElementById("s"), 0, 0, 1280, 720); return c.toDataURL("image/jpeg", 0.8); })()`)).split(",")[1], "base64")); },
	};
	try { await send("Runtime.enable"); await send("Page.enable"); page.version = (await send("Browser.getVersion")).result.product; await send("Page.navigate", { url: URL_ + more }); return await f(page); }
	finally { void send("Browser.close"); await Promise.race([gone, sleep(8000)]); ch.kill("SIGKILL"); await gone; } // closed as a user does, so that it writes everything down
}
/** Settings is on the desktop; a click on it, and the time until its window has the focus. */
async function opens(p) {
	const focus = () => p.sh("dumpsys window displays | grep mCurrentFocus"); if (/settings/i.test(await focus())) throw new Error("Settings was open before the click"); await sleep(1500); await p.click(0.9195, 0.555);
	for (const t = performance.now(); performance.now() - t < 40000; await sleep(300)) if (/com\.android\.settings/.test(await focus())) return Math.round(performance.now() - t); throw new Error(`the click opened nothing: ${await focus()}`);
}
const need = (ok, what) => { if (!ok) throw new Error(what); }, DEAD = {
	memory: "x.memory.fill(0, 0, 64 << 20)",
	picture: "",
};
const steps = {
	async save(p) {
		const s = await p.until(["first_saved", "first_failed"], 300); need(s.marks.first_saved, `not saved: ${s.facts.unsaved}`);
		if (BREAK) { if (BREAK === "picture") await p.sh("stop surfaceflinger"); await p.ev(`(() => { const s = window.vm.snapshot.bind(window.vm); window.vm.snapshot = (o) => s({ ...o, commit: (x, y) => { ${DEAD[BREAK]}; return o.commit(x, y); } }); return window.android.save({ replace: true, idle: 0 }).then(() => true); })()`); }
		return { saved: s.marks.first_saved, bytes: s.facts.saved.bytes };
	},
	async back(p, name) { const s = await p.until(["woken", "first_frame"], 60); need(s.facts.restored, `not from the save: ${JSON.stringify(s.state)} ${s.query} ${s.page}`); const c = await p.until(["checked"], 60), w = await p.until(["woken"], 60); await p.shot(`${name}-desktop`); const ms = await opens(p); await sleep(2500); await p.shot(name); return { picture: c.marks.first_frame, checked: c.marks.checked, woken: w.marks.woken, settled: s.facts.settled, settingsMs: ms, size: s.facts.saved?.bytes }; },
	async again(p) { const s = await p.until(["later_saved"], 700); need(s.facts.restored, `not from the save: ${s.page}`); return { later: s.marks.later_saved, bytes: s.facts.later.bytes }; },
	async instead(p, name) { const t = performance.now(), s = await p.until(["first_saved", "first_failed"], 360); need(s.marks.first_saved, `no new save: ${s.facts.unsaved}`); need(/[?&]why=/.test(s.query) || s.page.some((l) => /not used/.test(l)), `the broken save was not noticed: ${s.query} ${s.page}`); await p.shot(name); return { secs: Math.round((performance.now() - t) / 1000), first: s.marks.first_saved, why: s.page.filter((l) => /not used|saved machine/.test(l)).map((l) => l.slice(0, 300)) }; },
};
const all = []; let bad = 0;
for (let r = 1; r <= +g("rounds", 5); r++) {
	const own = mkdtempSync(path.join(WORK, "round-")), prof = path.join(own, "profile"); if (spawnSync("cp", ["-c", "-R", g("profile"), prof]).status) throw new Error("the profile was not copied");
	const plan = BREAK ? [["save", "save", ""], ["open", "instead", ""], ["open", "back", "&rest=3600000"]] : [["save", "save", ""], ["open", "back", "&rest=3600000"], ["open", "again", ""], ["open", "back", "&rest=3600000"]];
	for (const [n, [who, what, more]] of plan.entries()) {
		const row = { round: r, step: n + 1, what }; try { Object.assign(row, await visit(g(who), prof, more, async (p) => ({ in: p.version, ...(await steps[what](p, `${r}-${n + 1}`)) }))); if (what === "back" && !BREAK) need(row.settled === (n === 3), `settled is ${row.settled}`); row.ok = true; } catch (e) { row.ok = false; row.error = String(e?.message ?? e).slice(0, 1200); bad++; }
		all.push(row); console.log(`${row.ok ? "PASS" : "FAIL"} ${JSON.stringify(row)}`); writeFileSync(path.join(OUT, "result.json"), JSON.stringify(all, null, 1)); if (!row.ok) break;
	}
	rmSync(own, { recursive: true, force: true }); // made above
}
console.log(bad ? `${bad} wrong` : "all rounds came back"); process.exit(bad ? 1 : 0);
