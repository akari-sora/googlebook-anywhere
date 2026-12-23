// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// page-type.mjs: the keyboard and the wheel in the real desktop. Real clicks, keys and wheel turns of a headless Chrome go through
// the page into Settings' search, Files' search and Chrome's address field; what stands there is read back out of the guest.
//   node page-type.mjs --chrome BIN --profile DIR --url URL --out DIR [--secs 300] [--until MARK]
// URL: with dev=1 (the text is read out of the guest). DIR: a browser profile that has the image (page-import.mjs --profile). The page is ready at MARK (first_frame), then it is typed on.
// Writes OUT/NAME.jpg after each part, OUT/console.log, OUT/result.json; ends with 1 if a text is not what was typed.
import { gl } from "./gl.mjs"; import { spawn } from "node:child_process";
import { mkdirSync, writeFileSync } from "node:fs";
import path from "node:path";
const A = new Map(); for (let i = 2; i < process.argv.length; i += 2) A.set(process.argv[i].replace(/^--/, ""), process.argv[i + 1]);
const g = (k, d) => A.get(k) ?? d, sleep = (ms) => new Promise((r) => setTimeout(r, ms)), OUT = g("out"), SECS = +g("secs", 300); mkdirSync(OUT, { recursive: true });
const port = 21000 + Math.floor(Math.random() * 9000);
const ch = spawn(g("chrome"), ["--headless=new", ...gl(g("gl")), "--no-first-run", "--no-default-browser-check", "--disable-background-networking", "--disable-component-update", "--disable-sync", "--mute-audio", "--window-size=2000,1300", `--remote-debugging-port=${port}`, "--remote-debugging-address=127.0.0.1", `--user-data-dir=${g("profile")}`, "about:blank"], { stdio: "ignore" });
const end = (code) => { ch.kill("SIGKILL"); process.exit(code); }; for (const k of ["SIGALRM", "SIGTERM", "SIGINT"]) process.on(k, () => end(1));
let tg; for (let k = 0; k < 200 && !tg; k++) { await sleep(100); try { tg = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find((t) => t.type === "page"); } catch {} }
if (!tg) { console.log("the browser did not start"); end(1); }
const ws = new WebSocket(tg.webSocketDebuggerUrl); await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; }); let id = 0; const pend = new Map(); ws.onmessage = (m) => { const d = JSON.parse(m.data); pend.get(d.id)?.(d); pend.delete(d.id); };
const send = (method, params = {}) => new Promise((r) => { pend.set(++id, r); ws.send(JSON.stringify({ id, method, params })); });
const ev = async (e) => { const r = (await send("Runtime.evaluate", { expression: e, returnByValue: true, awaitPromise: true })).result; if (r?.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description ?? r.exceptionDetails.text); return r?.result?.value; };
const sh = (c) => ev(`window.android.exec(${JSON.stringify(c)}, 60000).then((r) => r.stdout + r.stderr)`);

// --- a visitor's hands
const NAMED = { Enter: 13, Backspace: 8, Tab: 9, Escape: 27, ArrowLeft: 37, ArrowUp: 38, ArrowRight: 39, ArrowDown: 40, Home: 36, End: 35, ShiftLeft: 16, ControlLeft: 17, AltLeft: 18 }, BIT = { AltLeft: 1, ControlLeft: 2, ShiftLeft: 8 }, KEY = { ShiftLeft: "Shift", ControlLeft: "Control", AltLeft: "Alt" };
let held = 0;
const down = (code, key = KEY[code] ?? code) => { held |= BIT[code] ?? 0; return send("Input.dispatchKeyEvent", { type: "rawKeyDown", code, key, modifiers: held, windowsVirtualKeyCode: NAMED[code] ?? key.toUpperCase().charCodeAt(0) }); };
const up = (code, key = KEY[code] ?? code) => { held &= ~(BIT[code] ?? 0); return send("Input.dispatchKeyEvent", { type: "keyUp", code, key, modifiers: held, windowsVirtualKeyCode: NAMED[code] ?? key.toUpperCase().charCodeAt(0) }); };
async function press(code, key, ...mods) { for (const m of mods) await down(m); await down(code, key); await sleep(40); await up(code, key); for (const m of mods.reverse()) await up(m); await sleep(60); }
async function type(text) { for (const c of text) { const plain = c.toLowerCase(), code = /[a-z]/.test(plain) ? `Key${plain.toUpperCase()}` : /\d/.test(c) ? `Digit${c}` : { " ": "Space", ".": "Period", "/": "Slash", "-": "Minus" }[c]; await press(code, c, ...(c !== plain ? ["ShiftLeft"] : [])); } }
/** Where a part of the picture (0 to 1) is on the page. */
const place = async (x, y) => JSON.parse(await ev(`(() => { const c = document.getElementById("s"), r = c.getBoundingClientRect(), k = Math.min(r.width / c.width, r.height / c.height), w = c.width * k, h = c.height * k; return JSON.stringify([r.left + (r.width - w) / 2 + ${x} * w, r.top + (r.height - h) / 2 + ${y} * h]); })()`));
async function click(x, y) { const [px, py] = await place(x, y); for (const type of ["mousePressed", "mouseReleased"]) { await send("Input.dispatchMouseEvent", { type, x: px, y: py, button: "left", buttons: type === "mousePressed" ? 1 : 0, clickCount: 1 }); await sleep(80); } }
async function wheel(x, y, deltaY) { const [px, py] = await place(x, y); await send("Input.dispatchMouseEvent", { type: "mouseWheel", x: px, y: py, deltaX: 0, deltaY }); }
const picture = () => ev(`(() => { const c = document.createElement("canvas"); c.width = 1280; c.height = 720; c.getContext("2d").drawImage(document.getElementById("s"), 0, 0, 1280, 720); return c.toDataURL("image/jpeg", 0.8); })()`), shot = async (n) => writeFileSync(path.join(OUT, `${n}.jpg`), Buffer.from((await picture()).split(",")[1], "base64"));
/** What stands on Android's screen, in all windows (Settings is two side by side): its own uiautomator, with the variables that it needs and a root shell does not have. */
const ENV = `for v in $(tr '\\0' '\\n' < /proc/$(pidof zygote64)/environ | grep -E '^(ANDROID_|EXTERNAL|[A-Z0-9_]*CLASSPATH|STANDALONE)'); do export "$v"; done; `, text = (s) => s.replace(/&(#\d+|\w+);/g, (_, e) => (e[0] === "#" ? String.fromCodePoint(+e.slice(1)) : { amp: "&", lt: "<", gt: ">", quot: '"', apos: "'" }[e]));
let said = "";
async function screen() {
	for (let left = 5; ; left--) {
		const xml = await sh(`${ENV}f=/data/local/tmp/type.xml; : > $f; uiautomator dump --windows $f 2>&1 | tr "\\n" " "; echo; cat $f`), nodes = [...xml.matchAll(/<node ([^>]*?)\/?>/g)].map((m) => Object.fromEntries([...m[1].matchAll(/([\w-]+)="([^"]*)"/g)].map((a) => [a[1], text(a[2])]))); said = xml.split("\n")[0];
		for (const n of nodes) n.at = n.bounds.match(/-?\d+/g).map(Number); if (nodes.length || !left) return nodes; await sleep(2000); // it waits for a screen that stands still
	}
}
const SIZE = JSON.parse(await (async () => { await send("Runtime.enable"); await send("Page.enable"); const t0 = performance.now(); await send("Page.navigate", { url: g("url") }); while (performance.now() - t0 < SECS * 1000) { await sleep(500); if (await ev(`window.android?.marks?.${g("until", "first_frame")} !== undefined && !!document.getElementById("typing")`).catch(() => false)) return ev(`JSON.stringify([document.getElementById("s").width, document.getElementById("s").height])`); } console.log("the page did not get ready", await ev("JSON.stringify(window.android)")); return end(1); })());
const middle = (n) => [(n.at[0] + n.at[2]) / 2 / SIZE[0], (n.at[1] + n.at[3]) / 2 / SIZE[1]], find = async (what, f, tries = 6) => { let s = []; for (; tries; tries--) { const n = (s = await screen()).find(f); if (n) return n; await sleep(2000); } throw new Error(`not on the screen: ${what}; there is ${JSON.stringify([...new Set(s.map((n) => n.text || n["content-desc"]).filter(Boolean))].slice(0, 40))} (${said.slice(0, 200)})`); };
/** What stands in the field that has the focus. */
const field = async () => { await sleep(1500); return (await screen()).find((n) => n.focused === "true" && /EditText/.test(n.class))?.text; }, line = () => ev(`document.getElementById("typing").dataset.state`);
const out = { restored: await ev("window.android.facts.restored"), texts: {} }; let bad = 0; const is = (what, got, want) => { const ok = got === want; if (!ok) bad++; out.texts[what] = got; console.log(`${ok ? "PASS" : "FAIL"} ${what}: ${JSON.stringify(got)}${ok ? "" : `, not ${JSON.stringify(want)}`}`); };
async function part(name, f) { try { await f(); } catch (e) { bad++; console.log(`FAIL ${name}: ${e.message}`); } await shot(name); }

// --- a visit
await part("start", async () => {
	for (let left = 60; left && !(await ev("window.vm.evdev.state.keyboard")); left--) await sleep(500); is("Android has the keyboard open", await ev("window.vm.evdev.state.keyboard"), true); is("nobody types before a click", await line(), "click");
	out.lid = await sh("cmd device_state state | head -1"); const r = await send("Page.captureScreenshot", { format: "jpeg", quality: 80 }); writeFileSync(path.join(OUT, "page.jpg"), Buffer.from(r.result.data, "base64"));
});
await part("settings", async () => {
	await sh("am start -W --user 10 -a android.settings.SETTINGS"); await sleep(3000); const at = (n) => /^Apps$/.test(n.text), before = await find("Apps in Settings", at); await click(...middle(before)); await sleep(2000); is("a click gives the desktop the keyboard", await line(), "typing");
	out.wheel = [before.at[1]]; for (let n = 0; n < 3; n++) { await wheel(...middle(before), 40); await sleep(2500); out.wheel.push((await screen()).find(at)?.at[1] ?? null); } is("the wheel scrolls the list", out.wheel.at(-1) === null || out.wheel.at(-1) < before.at[1] - 80, true); await wheel(...middle(before), -2000); await sleep(2500); // the first turn can be lost while the app draws its first page
	await click(...middle(await find("Settings' search", (n) => n.text === "Search settings"))); await sleep(4000); await type("Dsplay 27"); is("Settings: letters, a capital, digits", await field(), "Dsplay 27");
	await press("Home", "Home"); await press("ArrowRight", "ArrowRight"); await type("i"); await press("End", "End"); for (let n = 0; n < 3; n++) await press("Backspace", "Backspace"); is("Settings: Home, an arrow, End, Backspace", await field(), "Display");
	await press("KeyA", "a", "ControlLeft"); await press("KeyC", "c", "ControlLeft"); await press("End", "End"); await press("KeyV", "v", "ControlLeft"); is("Settings: Ctrl+A, Ctrl+C, Ctrl+V", await field(), "DisplayDisplay");
	await press("KeyA", "a", "ControlLeft"); await type("light"); await press("Enter", "Enter"); await sleep(3000); is("Settings: Enter finds something", !!(await screen()).find((n) => /light/i.test(n.text) && !/EditText/.test(n.class)), true);
});
await part("files", async () => {
	await sh("am start -W --user 10 -n com.google.android.documentsui/com.android.documentsui.files.FilesActivity"); await sleep(5000); await click(...middle(await find("Files' search", (n) => /^Search$/.test(n.text) && /documentsui/.test(n.package)))); await sleep(4000); await type("Report-2.pdf"); is("Files' search", await field(), "Report-2.pdf"); await press("Enter", "Enter"); await sleep(2000);
});
await part("chrome", async () => {
	await sh("am start -W --user 10 -n com.android.chrome/com.google.android.apps.chrome.Main"); await sleep(10000); const bar = (n) => /url_bar$/.test(n["resource-id"] ?? "") || /search_box_text$/.test(n["resource-id"] ?? "");
	for (let left = 4; left; left--) { const s = await screen(), n = s.find((n) => /^(Stay signed out|Use without an account|No thanks|Got it|Not now)$/.test(n.text)); if (s.some(bar) && !n) break; if (n) await click(...middle(n)); await sleep(6000); }
	await click(...middle(await find("Chrome's address field", bar))); await sleep(4000); await type("example.com/a7"); is("Chrome's address field", await field(), "example.com/a7"); await press("Enter", "Enter"); await sleep(5000); out.chrome = (await screen()).filter((n) => n.package === "com.android.chrome" && n.text).map((n) => n.text).slice(0, 12);
});
const leave = async () => { await down("ControlLeft"); await down("AltLeft"); await up("AltLeft"); await up("ControlLeft"); await sleep(500); };
await part("full", async () => {
	const whole = () => ev(`document.fullscreenElement?.id ?? null`); await send("Runtime.evaluate", { expression: `document.getElementById("full").click()`, userGesture: true }); await sleep(1500); // a click by Input is no user's gesture to a browser without a window is("the button makes the desktop as large as the screen", await whole(), "s"); is("and gives it the keyboard", await line(), "typing"); out.lock = await ev("!!navigator.keyboard?.lock");
	await sh("am start -W --user 10 -a android.settings.SETTINGS"); await sleep(3000); const old = (await screen()).find((n) => /EditText/.test(n.class) && /settings/.test(n.package)); await click(...middle(old ?? await find("Settings' search", (n) => n.text === "Search settings"))); await sleep(3000); await press("KeyA", "a", "ControlLeft"); await type("full 1"); is("Settings in full screen", await field(), "full 1");
	await leave(); is("the left Ctrl and Alt end full screen", await whole(), null);
});
await part("end", async () => { await click(0.5, 0.98); await leave(); is("the left Ctrl and Alt give the keyboard back", await line(), "click"); });
Object.assign(out, { bad, android: JSON.parse(await ev("JSON.stringify({ marks: window.android.marks, state: window.android.state, facts: window.android.facts })")), page: await ev(`window.android.lines.filter((l) => l.startsWith("[page]")).join("\\n")`) }); writeFileSync(path.join(OUT, "result.json"), JSON.stringify(out, null, 1)); writeFileSync(path.join(OUT, "console.log"), await ev(`window.android.lines.join("\\n")`));
console.log(bad ? `${bad} wrong` : "all of it as typed"); await send("Browser.close"); await Promise.race([new Promise((r) => ch.once("exit", r)), sleep(4000)]); end(bad ? 1 : 0);
