// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// keyboard-test.mjs: web/page/keyboard.ts without a browser: which keys go to the desktop and that they all come up again, the
// wheel as a finger, who has the keyboard and how to get it back, in four languages.
//   node tests/web/keyboard-test.mjs        GBOS_WEB_DIR: another web/ to test (tests/web/mutate.py)
import assert from "node:assert/strict";
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { stripTypeScriptTypes } from "node:module";
import os from "node:os";
import path from "node:path";
const WEB = process.env.GBOS_WEB_DIR ?? path.join(import.meta.dirname, "../../web"), T = mkdtempSync(path.join(os.tmpdir(), "gbos-keyboard-test-"));
let pass = 0, fail = 0;
async function test(name, f) { try { await f(); pass++; console.log(`PASS ${name}`); } catch (e) { fail++; console.log(`FAIL ${name}: ${String(e?.message ?? e).split("\n").slice(0, 3).join(" ")}`); } }
// Linux key codes (input-event-codes.h) of the keys used here; the page takes the SDK's whole table.
const LINUX = { Digit1: 2, Digit7: 8, Backspace: 14, Tab: 15, KeyQ: 16, KeyE: 18, Enter: 28, ControlLeft: 29, KeyA: 30, ShiftLeft: 42, KeyC: 46, Period: 52, ShiftRight: 54, AltLeft: 56, CapsLock: 58, NumLock: 69, Numpad7: 71, Numpad1: 79, NumpadDecimal: 83, F11: 87, F12: 88, ControlRight: 97, AltRight: 100, Home: 102, ArrowLeft: 105, End: 107, AudioVolumeUp: 115, Power: 116, MetaLeft: 125, Escape: 1 };
globalThis.LINUX = LINUX;
const module = (name, edit = (s) => s) => { const f = path.join(T, `${name}.mjs`); writeFileSync(f, edit(stripTypeScriptTypes(readFileSync(path.join(WEB, `page/${name}.ts`), "utf8")))); return import(f); };
await module("first-start", (s) => s.replace(/^import .*timers.*$/gm, ""));
const { Keys, TYPING, Wheel, keyboard } = await module("keyboard", (s) => s.replace(/^import .*\/sdk\/js\/core\/input.*$/m, "const domCodeToLinux = (c) => globalThis.LINUX[c];").replace(/^import .*first-start.*$/m, 'import { language } from "./first-start.mjs";'));

/** One key event as a browser tells it: `on`, the modifiers and locks that are on. */
const ev = (code, key = "", on = [], more = {}) => ({ code, key, repeat: false, shiftKey: on.includes("Shift"), ctrlKey: on.includes("Control"), altKey: on.includes("Alt"), metaKey: on.includes("Meta"), getModifierState: (k) => on.includes(k), prevented: false, preventDefault() { this.prevented = true; }, ...more });
const board = () => { const out = [], k = new Keys((code, down) => out.push(down ? code : -code)); return { k, said: () => out.splice(0) }; };

await test("a key goes to the desktop by its place, not by what is printed on it, and a held key goes once", () => {
	const { k, said } = board(); assert.equal(k.press(ev("KeyQ", "a")), true); assert.equal(k.press(ev("KeyQ", "a", [], { repeat: true })), true); assert.equal(k.lift(ev("KeyQ", "a")), true); assert.deepEqual(said(), [16, -16]);
	k.press(ev("ShiftLeft", "Shift", ["Shift"])); k.press(ev("Digit1", "!", ["Shift"])); k.lift(ev("Digit1", "!", ["Shift"])); k.lift(ev("ShiftLeft", "Shift")); assert.deepEqual(said(), [42, 2, -2, -42]);
	assert.equal(k.press(ev("Lang1", "x")), false); assert.equal(k.lift(ev("KeyQ", "a")), false); assert.deepEqual(said(), []);
});
await test("what belongs to the computer or the browser does not go to the desktop, except in full screen", () => {
	const { k, said } = board(); for (const c of ["AudioVolumeUp", "Power"]) for (const all of [false, true]) assert.equal(k.press(ev(c), all), false, c);
	for (const e of [ev("F11"), ev("F12"), ev("MetaLeft", "Meta", ["Meta"]), ev("KeyC", "c", ["Meta"])]) { assert.equal(k.press(e), false, e.code); assert.deepEqual(said(), []); assert.equal(k.press(e, true), true, e.code); k.release(); assert.deepEqual(said(), [LINUX[e.code], -LINUX[e.code]]); }
});
await test("a key that is down when the computer's own key comes does not stay down", () => {
	const { k, said } = board(); k.press(ev("ShiftLeft", "Shift", ["Shift"])); k.press(ev("MetaLeft", "Meta", ["Shift", "Meta"])); assert.deepEqual(said(), [42, -42]);
});
await test("a key pressed with Command comes up with it: macOS does not tell of it", () => {
	const { k, said } = board(); k.press(ev("MetaLeft", "Meta", ["Meta"]), true); k.press(ev("KeyC", "c", ["Meta"]), true); k.lift(ev("MetaLeft", "Meta")); assert.deepEqual(said(), [125, 46, -46, -125]);
	k.press(ev("KeyA", "a"), true); k.press(ev("MetaLeft", "Meta", ["Meta"]), true); k.lift(ev("MetaLeft", "Meta")); assert.deepEqual(said(), [30, 125, -125], "a key from before it is still held");
});
await test("a modifier that came up elsewhere does not stay down, and a key pressed twice comes up in between", () => {
	const { k, said } = board(); k.press(ev("ShiftLeft", "Shift", ["Shift"])); k.press(ev("ShiftRight", "Shift", ["Shift"])); k.lift(ev("ShiftRight", "Shift")); k.press(ev("KeyA", "a")); assert.deepEqual(said(), [42, 54, -54, -42, 30]);
	k.press(ev("KeyA", "a")); assert.deepEqual(said(), [-30, 30]); k.release(); assert.deepEqual(said(), [-30]);
});
await test("the right Alt of a European keyboard on Windows is one key, not Ctrl and Alt", () => {
	const { k, said } = board(); k.press(ev("ControlLeft", "Control", ["Control"])); k.press(ev("AltRight", "AltGraph", ["Control", "Alt", "AltGraph"])); k.press(ev("KeyQ", "@", ["Control", "Alt", "AltGraph"])); assert.deepEqual(said(), [29, -29, 100, 16]);
});
await test("Caps Lock is on or off as on this computer, also when it was switched elsewhere", () => {
	const { k, said } = board(); k.press(ev("CapsLock", "CapsLock", ["CapsLock"])); assert.deepEqual(said(), [58, -58]); k.press(ev("KeyA", "A", ["CapsLock"])); assert.deepEqual(said(), [30]);
	k.press(ev("Digit1", "1")); assert.deepEqual(said(), [58, -58, 2]); k.press(ev("Digit7", "7")); assert.deepEqual(said(), [8]);
});
await test("the number block sends the digit or the arrow that it is on this computer", () => {
	const { k, said } = board(); for (const [code, key, want] of [["Numpad1", "1", 2], ["Numpad1", "End", 107], ["Numpad7", "Home", 102], ["Numpad7", "7", 8], ["NumpadDecimal", ",", 52]]) { k.press(ev(code, key)); k.lift(ev(code, key)); assert.deepEqual(said(), [want, -want], `${code} ${key}`); }
	assert.equal(k.press(ev("NumLock", "NumLock")), true); assert.equal(k.press(ev("Numpad5", "Clear")), false); LINUX.Numpad5 = 76; assert.equal(k.press(ev("Numpad5", "Clear")), true); assert.deepEqual(said(), []);
});
await test("the left Ctrl and Alt alone give the keyboard back; with another key they are a shortcut", () => {
	const { k, said } = board(), both = ["Control", "Alt"]; for (const [a, b] of [["ControlLeft", "AltLeft"], ["AltLeft", "ControlLeft"]]) { k.press(ev(a, "", both)); k.press(ev(b, "", both)); assert.equal(k.lift(ev(a)), "leave"); assert.equal(said().reduce((x, y) => x + y), 0, "a key stays down"); }
	k.press(ev("ControlLeft", "", both)); k.press(ev("AltLeft", "", both)); k.press(ev("KeyA", "a", both)); k.lift(ev("KeyA", "a", both)); assert.equal(k.lift(ev("AltLeft", "", ["Control"])), true); assert.equal(k.lift(ev("ControlLeft")), true);
	k.press(ev("ControlLeft", "", ["Control"])); assert.equal(k.lift(ev("ControlLeft")), true, "Ctrl alone"); k.press(ev("ControlRight", "", both)); k.press(ev("AltLeft", "", both)); assert.equal(k.lift(ev("AltLeft")), true, "the right Ctrl");
});

/** A wheel; `rest`: waits until its finger is up; `gone`: how far an app scrolled, which does not count the first move of a finger. */
const wheel = () => {
	const out = [], times = [], put = (v) => { out.push(v); times.push(performance.now()); }, w = new Wheel((x, y) => put([x, y]), put); let last = 0;
	return { w, out, times, async rest() { for (const t = performance.now(); out.at(-1) !== false && performance.now() - t < 5000; ) await nap(5); }, gone() { const sum = [0, 0]; let at = null, down = false, moves = 0; for (const e of out) if (typeof e === "boolean") { down = e; moves = 0; } else if (Array.isArray(e)) { if (down && moves++) e.forEach((v, i) => { sum[i] += v - at[i]; last = Math.max(last, Math.abs(v - at[i])); }); at = e; } return sum.map((v) => +v.toFixed(4)); }, fastest: () => last };
}, nap = (ms) => new Promise((r) => setTimeout(r, ms)), count = (a, x) => a.filter((e) => e === x).length;
await test("the wheel is a finger that glides as far as the wheel says, rests and comes up", async () => {
	const a = wheel(); a.w.turn(0.5, 0.5, 0, 0.12); assert.deepEqual(a.out.filter(Array.isArray), [[0.5, 0.5], [0.5, 0.5 - Wheel.SLIP]], "the first move, which an app does not scroll by"); await nap(40); a.w.turn(0.7, 0.7, 0, 0.05); await a.rest();
	assert.deepEqual(a.gone(), [0, -0.17]); assert.equal(count(a.out, true), 1, "the finger stays down for the next turn"); assert(a.times[3] - a.times[2] >= 50, "the app takes the first two moves as one"); assert(a.out.filter(Array.isArray).length > 5 && a.fastest() < 0.101, "it jumped"); assert(a.times.at(-1) - a.times.at(-2) >= Wheel.REST - 5, "it came up while it moved: then the list flies on");
});
await test("a wheel that hardly turned scrolls as little, and is no tap on what is there", async () => {
	const { w, out, rest, gone } = wheel(); w.turn(0.5, 0.5, 0, 0.002); await rest(); assert.deepEqual(gone(), [0, -0.002]); const at = out.filter(Array.isArray); assert(at[0][1] - at.at(-1)[1] > 9 / 1080, "Android takes that for a tap"); const c = wheel(); c.w.turn(0.5, 0.5, 0.003, 0.004); await c.rest(); assert.deepEqual(c.gone(), [-0.003, -0.004]);
});
await test("a long turn takes several swipes, none from or into the edge where Android's own gestures begin", async () => {
	for (const [x, y, dy] of [[0.5, 0.99, 2], [0.01, 0.02, -2], [0.5, 0.5, 1.5], [0.5, 0.9, 0.3]]) {
		const { w, out, times, rest, gone } = wheel(); w.turn(x, y, 0, dy); await rest(); await nap(Wheel.TURN + Wheel.STEP * 2); await rest(); assert.deepEqual(gone(), [0, -dy]); for (const e of out) if (Array.isArray(e)) for (const v of e) assert(v >= Wheel.EDGE - 1e-9 && v <= 1 - Wheel.EDGE + 1e-9, `at ${e}`);
		assert.equal(count(out, true), count(out, false)); assert.equal(count(out, true) > 1, Math.abs(dy) > 1); out.forEach((e, i) => { if (e === false) assert(times[i] - times[i - 1] >= Wheel.TURN - 5, "the list flies on from the edge"); });
	}
	const { w, gone } = wheel(); w.turn(0.5, 0.5, 0, 1000); for (let i = 0; i < 90; i++) await nap(16); w.end(); const far = -gone()[1]; assert(far <= Wheel.MOST + 1e-9, `${far} heights for one turn`);
});
await test("what comes in between ends the finger at once, and nothing of it is left", async () => { const { w, out } = wheel(); w.turn(0.5, 0.5, 0, 1); await nap(40); w.end(); assert.equal(out.at(-1), false); const n = out.length; await nap(100); assert.equal(out.length, n, "it went on"); });

await test("the line below the desktop says the same in all four languages", () => {
	assert.deepEqual(Object.keys(TYPING).sort(), ["en", "ja", "zh-CN", "zh-TW"]); for (const k of Object.keys(TYPING.en)) { const all = Object.values(TYPING).map((w) => w[k]); assert(all.every((v) => v?.trim()), k); assert.equal(all.filter((v) => v === TYPING.en[k]).length, 1, `${k} is not translated`); }
	for (const w of Object.values(TYPING)) { assert.match(w.typing, /Ctrl.*Alt/); assert.match(w.mac, /Control.*Option/); assert.match(w.layout, /US|美式/); }
});

// --- the page's side: a canvas, its focus and full screen, as little of them as keyboard() uses
class El {
	on = {}; dataset = {}; style = {}; attr = {}; hidden = false; textContent = ""; width = 1000; height = 500;
	addEventListener(k, f) { (this.on[k] ??= []).push(f); } setAttribute(k, v) { this.attr[k] = v; } querySelector(k) { return (this[k] ??= new El()); }
	tell(k, e = {}) { for (const f of this.on[k] ?? []) f(e); return e; }
	focus() { const was = document.activeElement; if (was === this) return; document.activeElement = this; was?.tell("blur"); this.tell("focus"); } blur() { if (document.activeElement === this) { document.activeElement = null; this.tell("blur"); } }
	getBoundingClientRect() { return { left: 0, top: 0, width: 1000, height: 500 }; }
	async requestFullscreen() { document.fullscreenElement = this; document.tell("fullscreenchange"); }
}
function desk({ ready = true, mac = false, lock = true } = {}) {
	const d = globalThis.document = new El(), page = { typing: new El(), full: new El() }; page.typing.hidden = true; Object.assign(d, { activeElement: null, fullscreenElement: null, fullscreenEnabled: true, hidden: false, getElementById: (k) => page[k], async exitFullscreen() { d.fullscreenElement = null; d.tell("fullscreenchange"); } });
	const locks = []; Object.defineProperty(globalThis, "navigator", { configurable: true, value: lock ? { keyboard: { lock: async () => { locks.push(!!d.fullscreenElement); }, unlock: () => locks.push("unlock") } } : {} });
	const out = [], canvas = new El(), state = { ready }; keyboard(canvas, { ready: () => state.ready, key: (c, down) => out.push(down ? c : -c), move: (x, y) => out.push([x, y]), press: (p) => out.push(p), at: (e) => [e.x, e.y] }, ["en"], mac);
	const box = page.typing, { span: line, small: note } = box, full = page.full; return { canvas, box, line, full, note, locks, state, said: () => out.splice(0), key: (...a) => canvas.tell("keydown", ev(...a)), up: (...a) => canvas.tell("keyup", ev(...a)), at: () => box.dataset.state };
}
await test("a click gives the desktop the keyboard, and the line and the frame say so", () => {
	const p = desk(); assert.equal(p.at(), "click"); assert.equal(p.line.textContent, TYPING.en.click); assert.equal(p.canvas.style.outline, "none"); p.canvas.tell("pointerdown"); assert.equal(p.at(), "typing"); assert.equal(p.line.textContent, TYPING.en.typing); assert.match(p.canvas.style.outline, /solid/); assert.equal(p.note.textContent, TYPING.en.layout); assert.equal(p.box.hidden, false); assert.equal(p.canvas.attr["aria-describedby"], p.line.id);
	const e = p.key("KeyA", "a"); assert(e.prevented); p.up("KeyA", "a"); assert.deepEqual(p.said(), [30, -30]); const m = desk({ mac: true }); m.canvas.tell("pointerdown"); assert.equal(m.line.textContent, TYPING.en.mac);
});
await test("Tab goes past the desktop as past anything on a page; Enter begins to type there", () => {
	const p = desk(); p.canvas.focus(); assert.equal(p.at(), "enter"); assert.equal(p.line.textContent, TYPING.en.enter); assert.match(p.canvas.style.outline, /dashed/); assert(!p.key("Tab", "Tab").prevented); assert(!p.key("KeyA", "a").prevented); assert.deepEqual(p.said(), []);
	assert(p.key("Enter", "Enter").prevented); assert.equal(p.at(), "typing"); assert.deepEqual(p.said(), [], "the Enter that began went to the desktop"); assert(p.key("Tab", "Tab").prevented); assert.deepEqual(p.said(), [15]);
});
await test("the left Ctrl and Alt give the keyboard back to the page, with nothing left down", async () => {
	const p = desk(), both = ["Control", "Alt"]; p.canvas.tell("pointerdown"); p.key("ControlLeft", "", both); p.key("AltLeft", "", both); p.up("AltLeft"); assert.equal(p.at(), "click"); assert.equal(document.activeElement, null); assert.equal(p.said().reduce((a, b) => a + b), 0);
	p.canvas.focus(); assert.equal(p.at(), "enter", "it still types"); assert(!p.key("Tab", "Tab").prevented);
});
await test("another window takes the keyboard for a while: every key comes up, and typing goes on after it", () => {
	const p = desk(); p.canvas.tell("pointerdown"); p.key("ShiftLeft", "Shift", ["Shift"]); p.canvas.tell("blur"); assert.deepEqual(p.said(), [42, -42]); p.canvas.tell("focus"); assert.equal(p.at(), "typing");
	p.key("ShiftLeft", "Shift", ["Shift"]); document.hidden = true; document.tell("visibilitychange"); assert.deepEqual(p.said(), [42, -42]); new El().focus(); assert.equal(p.at(), "click"); p.canvas.focus(); assert.equal(p.at(), "enter", "a click elsewhere on the page ends it");
});
await test("a desktop that takes nothing yet takes no key from the page", () => {
	const p = desk({ ready: false }); p.canvas.tell("pointerdown"); assert(!p.key("KeyA", "a").prevented); assert(!p.canvas.tell("wheel", ev("", "", [], { x: 0.5, y: 0.5, deltaX: 0, deltaY: 100, deltaMode: 0 })).prevented); assert.deepEqual(p.said(), []);
});
await test("in full screen the browser's keys go to the desktop too, and only there", async () => {
	const p = desk(); assert.equal(p.full.hidden, false); await p.full.on.click[0](); assert.deepEqual(p.locks, [true], "asked for before full screen, it does nothing"); assert.equal(p.at(), "typing"); assert(p.key("MetaLeft", "Meta", ["Meta"]).prevented); assert.deepEqual(p.said(), [125]);
	await document.exitFullscreen(); assert.deepEqual(p.said(), [-125]); assert.deepEqual(p.locks, [true, "unlock"]); assert(!p.key("MetaLeft", "Meta", ["Meta"]).prevented); assert.deepEqual(p.said(), []);
	const f = desk({ lock: false }); await f.full.on.click[0](); assert.equal(f.at(), "typing"); assert(!f.key("MetaLeft", "Meta", ["Meta"]).prevented, "a browser that keeps its keys gets them");
	const l = desk(), both = ["Control", "Alt"]; await l.full.on.click[0](); l.key("ControlLeft", "", both); l.key("AltLeft", "", both); l.up("AltLeft"); assert.equal(document.fullscreenElement, null, "no way out of full screen by the same keys");
});
await test("the wheel scrolls the desktop after a click on it, before that the page, and with Ctrl it zooms", async () => {
	const p = desk(), turn = (on, more) => p.canvas.tell("wheel", ev("", "", on, { x: 0.5, y: 0.5, deltaX: 0, deltaY: 50, deltaMode: 0, buttons: 0, ...more })).prevented; assert(!turn([])); assert.deepEqual(p.said(), []); p.canvas.tell("pointerdown"); assert(!turn(["Control"])); assert(turn([], { buttons: 1 })); assert.deepEqual(p.said(), []);
	const far = async (more) => { assert(turn([], more)); await new Promise((r) => setTimeout(r, 400)); const s = p.said(); assert.equal(s.at(-1), false); return +(s[2][1] - s.at(-2)[1]).toFixed(3); }; assert.equal(await far(), 0.1); assert.equal(await far({ deltaY: 1, deltaMode: 1 }), 0.066, "a line of Firefox"); turn([]); p.said(); p.canvas.tell("pointerdown"); assert.deepEqual(p.said(), [false]);
});
await test("both pages have the places for the line and the button", () => { for (const f of ["page/index.html", "site/index.html"]) { const s = readFileSync(path.join(WEB, f), "utf8"); assert.match(s, /<div id="typing" hidden><span role="status"><\/span>.*<small><\/small><\/div>/, f); assert.match(s, /<button type="button" id="full"/, f); } });
rmSync(T, { recursive: true, force: true });
console.log(`web/page keyboard tests: ${pass} passed, ${fail} failed`); process.exit(fail ? 1 : 0);
