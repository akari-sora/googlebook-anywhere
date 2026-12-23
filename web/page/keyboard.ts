// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// keyboard.ts: the visitor's keyboard and wheel on the desktop. The machine needs nothing new for them: the kernel's own keyboard
// (kwinput, a real input device) was there from its first start on, so in every saved desktop too (gbos.ts, `lid`: Android uses it
// only while the lid is open). A key goes there by its place (KeyboardEvent.code); Android makes a letter of it, with its US layout.
// Who has the keyboard: a click on the picture gives it to the desktop. Tab only comes by, as anywhere on a page: Enter starts to
// type, another Tab goes on. The left Ctrl and Alt together, with no other key, give the keyboard back to the page.
import { domCodeToLinux } from "/sdk/js/core/input.ts";
import { language } from "/first-start.ts";

const CAPS = 58, NUM = 69;
/** The computer's own keys, also while someone types on the desktop: its sound, its power. And two of the browser's, as long as they are its own: full screen and its tools. */
const COMPUTER = /^(AudioVolume|Power)/, BROWSER = /^F1[12]$/, MODIFIERS = [["shiftKey", "ShiftLeft", "ShiftRight"], ["ctrlKey", "ControlLeft", "ControlRight"], ["altKey", "AltLeft", "AltRight"]] as const, LEAVE = ["ControlLeft", "AltLeft"], META = /^(Meta|OS)/;

/** The keys that are down on the desktop, and what one key event of the page does there. `send(code, down)`: a Linux key code. */
export class Keys {
	/** KeyboardEvent.code: the Linux code that went out. */
	#down = new Map<string, number>();
	/** Android's Caps Lock, as it was set from here: a saved desktop has it off. */
	#caps = false;
	/** Only the two keys of LEAVE are down, and no other was since. */
	#leave = false;
	/** Pressed while Meta was down: macOS says nothing when they come up. */
	#meta = new Set<string>();
	send: (code: number, down: boolean) => void;
	constructor(send: (code: number, down: boolean) => void) { this.send = send; }

	/** A key goes down. `all`: also the keys that belong to the computer or the browser (Meta, and what is pressed with it). False: not the desktop's. */
	press(e: KeyboardEvent, all = false): boolean {
		let code = domCodeToLinux(e.code); if (code === undefined || COMPUTER.test(e.code)) return false;
		if (!all && (e.metaKey || META.test(e.code) || BROWSER.test(e.code))) { this.release(); return false; }
		if (e.repeat) return true; // Android repeats a held key by itself
		for (const [flag, ...both] of MODIFIERS) if (!e[flag]) for (const k of both) this.#up(k); // it came up elsewhere: with both Shift keys down, Windows tells of one
		if (e.code === "AltRight" && e.getModifierState("AltGraph")) this.#up("ControlLeft"); // Windows makes AltGr out of the two
		const caps = e.getModifierState("CapsLock"); if (caps !== this.#caps) { this.#caps = caps; this.#tap(CAPS); } if (code === CAPS) return true; // the computer's lock counts: macOS sends its key once for on and once for off
		if (code === NUM) return true; // so does its Num Lock: the number block sends the digit or the arrow that it is on this computer
		if (/^Numpad([0-9]|Decimal)$/.test(e.code)) { code = domCodeToLinux(e.key.length > 1 ? e.key : e.code === "NumpadDecimal" ? "Period" : `Digit${e.code.slice(6)}`); if (code === undefined) return true; }
		this.#up(e.code); this.#down.set(e.code, code); this.send(code, true); if (e.metaKey && !META.test(e.code)) this.#meta.add(e.code);
		this.#leave = this.#down.size === 2 && LEAVE.every((k) => this.#down.has(k)); return true;
	}
	/** A key comes up. "leave": it ended the two keys that give the keyboard back. False: it did not go down here. */
	lift(e: KeyboardEvent): boolean | "leave" {
		const leave = this.#leave && LEAVE.includes(e.code); if (META.test(e.code)) for (const k of [...this.#meta]) this.#up(k);
		const was = this.#up(e.code); if (leave) this.release(); return leave ? "leave" : was;
	}
	/** Every key comes up: the page loses the keyboard. */
	release() { for (const k of [...this.#down.keys()]) this.#up(k); this.#leave = false; }
	#up(k: string) { const code = this.#down.get(k); if (code === undefined) return false; this.#down.delete(k); this.#meta.delete(k); this.send(code, false); return true; }
	#tap(code: number) { this.send(code, true); this.send(code, false); }
}

/**
 * The wheel, as the one finger that Android's screen has here: it goes down at the pointer, glides as far as the wheel says, rests and
 * comes up. Android takes a finger that rested as stopped, so nothing flies on. (A turn of the kernel's own mouse wheel would scroll
 * under Android's mouse pointer, which is elsewhere.)
 */
export class Wheel {
	/** An app takes the first move of a finger only as a sign that it scrolls, and does not scroll by it. So a finger moves this far first, more than the 8 pixels below which it is a tap. */
	static SLIP = 0.012;
	/** The finger stays off the outermost EDGE, where Android's own gestures begin. */
	static EDGE = 0.08;
	/** In ms: from the first move to the next (an app that is not done with the first takes them as one, and scrolls by none: with 16 ms, 0 to 116 of 114 pixels, with 60 ms 114 to 116), from step to step, and how long the finger rests before it comes up: at the end of a turn, where the next may follow, and at the edge, where it goes on from the other side. */
	static START = 60; static STEP = 16; static REST = 100; static TURN = 50;
	/** No turn moves more than so many heights of the picture ahead. */
	static MOST = 3;
	#at = [0, 0]; #from = [0, 0]; #left = [0, 0]; #finger = false; #timer: any = 0; #gliding = false;
	move: (x: number, y: number) => void; press: (down: boolean) => void;
	constructor(move: (x: number, y: number) => void, press: (down: boolean) => void) { this.move = move; this.press = press; }

	/** The wheel turned at (x, y) by (dx, dy): parts of the picture's width and height, positive to the right and down. */
	turn(x: number, y: number, dx: number, dy: number) {
		this.#from = [x, y]; this.#left = this.#left.map((v, i) => Math.min(Wheel.MOST, Math.max(-Wheel.MOST, v - [dx, dy][i])));
		if (!this.#gliding) { clearTimeout(this.#timer); this.#step(); }
	}
	#step() {
		const lo = Wheel.EDGE, hi = 1 - lo, inside = (v: number) => Math.min(hi, Math.max(lo, v)), far = Math.hypot(...this.#left), go = (to: number[]) => { this.#at = to; this.move(to[0], to[1]); }, then = (f: () => void, ms: number) => { this.#timer = setTimeout(f, ms); };
		this.#gliding = far > 1e-6; if (!this.#gliding) return then(() => this.end(), Wheel.REST);
		if (!this.#finger) {
			const slip = this.#left.map((v) => (v / far) * Wheel.SLIP), all = this.#left.map((v, i) => v + slip[i]); // from where the whole way fits, if it does
			go(this.#from.map((v, i) => { const d = all[i], at = inside(v); return at + d > hi ? Math.max(lo, hi - d) : at + d < lo ? Math.min(hi, lo - d) : at; })); this.press(true); this.#finger = true; go(this.#at.map((v, i) => inside(v + slip[i]))); return then(() => this.#step(), Wheel.START);
		}
		const part = Math.min(1, Math.max(0.01, Math.min(0.1, far / 2)) / far), want = this.#left.map((v) => v * part), to = this.#at.map((v, i) => inside(v + want[i])), cut = to.some((v, i) => Math.abs(v - this.#at[i] - want[i]) > 1e-9);
		this.#left = part === 1 && !cut ? [0, 0] : this.#left.map((v, i) => v - (to[i] - this.#at[i])); go(to);
		if (cut) then(() => { this.#lift(); this.#step(); }, Wheel.TURN); else then(() => this.#step(), Wheel.STEP);
	}
	/** The finger comes up, and what was left of the turn is forgotten. */
	end() { clearTimeout(this.#timer); this.#left = [0, 0]; this.#gliding = false; this.#lift(); }
	#lift() { if (this.#finger) { this.#finger = false; this.press(false); } }
}

type Words = Record<"click" | "enter" | "typing" | "mac" | "layout" | "full" | "desktop", string>;
export const TYPING: Record<string, Words> = {
	en: {
		click: "Click the desktop to type on it.", enter: "Press Enter to type on the desktop.",
		typing: "Your keys go to the desktop. Left Ctrl + Alt gives them back to this page.", mac: "Your keys go to the desktop. Left Control + Option gives them back to this page.",
		layout: "US key layout, whatever is printed on your keys. No Chinese or Japanese input yet.", full: "Full screen", desktop: "The Googlebook OS desktop",
	},
	"zh-TW": {
		click: "點一下桌面就能打字。", enter: "按 Enter 就能在桌面上打字。",
		typing: "你打的字會送到桌面。同時按左邊的 Ctrl 和 Alt，鍵盤就會回到這個網頁。", mac: "你打的字會送到桌面。同時按左邊的 Control 和 Option，鍵盤就會回到這個網頁。",
		layout: "不論你的鍵盤上印什麼，按鍵都以美式鍵盤為準。目前還不能輸入中文或日文。", full: "全螢幕", desktop: "Googlebook OS 桌面",
	},
	"zh-CN": {
		click: "点击桌面即可打字。", enter: "按 Enter 键即可在桌面上打字。",
		typing: "你打的字会发送到桌面。同时按左边的 Ctrl 和 Alt，键盘就会回到这个网页。", mac: "你打的字会发送到桌面。同时按左边的 Control 和 Option，键盘就会回到这个网页。",
		layout: "不论你的键盘上印着什么，按键都以美式键盘为准。目前还不能输入中文或日文。", full: "全屏", desktop: "Googlebook OS 桌面",
	},
	ja: {
		click: "デスクトップをクリックすると文字を入力できます。", enter: "Enter キーを押すとデスクトップに入力できます。",
		typing: "入力した文字はデスクトップに送られます。左の Ctrl と Alt を同時に押すと、キーボードはこのページに戻ります。", mac: "入力した文字はデスクトップに送られます。左の Control と Option を同時に押すと、キーボードはこのページに戻ります。",
		layout: "キーボードの刻印に関係なく、キーは US 配列として働きます。日本語と中国語はまだ入力できません。", full: "全画面", desktop: "Googlebook OS のデスクトップ",
	},
};

/** What the desktop gets. `ready`: asked before a key goes down or the wheel starts; false: the desktop takes nothing yet. `at`: where an event is on the picture, and how many CSS pixels high that is. */
interface Desktop { ready(): boolean; key(code: number, down: boolean): void; move(x: number, y: number): void; press(down: boolean): void; at(e: MouseEvent): [number, number]; }

/** Gives `canvas` the keyboard and the wheel. The page has two places for it: #typing, a line that says who has the keyboard, and the button #full for full screen. */
export function keyboard(canvas: HTMLCanvasElement, to: Desktop, wanted: readonly string[] = navigator.languages, mac = /Mac/.test(navigator.platform)) {
	const lang = language(wanted), w = TYPING[lang], keys = new Keys(to.key), wheel = new Wheel(to.move, to.press); let typing = false, all = false;
	const box = document.getElementById("typing"), line = box.querySelector("span"), full = document.getElementById("full"); box.lang = lang; line.id = "typing-line"; box.querySelector("small").textContent = w.layout; box.hidden = false; full.textContent = w.full; full.hidden = !document.fullscreenEnabled;
	canvas.setAttribute("role", "application"); canvas.setAttribute("aria-label", w.desktop); canvas.setAttribute("aria-describedby", line.id);
	const show = () => {
		const here = document.activeElement === canvas; box.dataset.state = here ? (typing ? "typing" : "enter") : "click"; line.textContent = here ? (typing ? (mac ? w.mac : w.typing) : w.enter) : w.click;
		canvas.style.outline = here ? `2px ${typing ? "solid" : "dashed"} #8ab4f8` : "none"; canvas.style.outlineOffset = "-2px";
	};
	const start = () => { typing = true; canvas.focus({ preventScroll: true }); show(); }, leave = () => { typing = false; keys.release(); canvas.blur(); if (document.fullscreenElement) void document.exitFullscreen(); show(); };
	canvas.addEventListener("pointerdown", () => { wheel.end(); start(); }); canvas.addEventListener("focus", show);
	canvas.addEventListener("blur", () => { keys.release(); wheel.end(); if (document.activeElement !== canvas) typing = false; show(); }); // still active: the whole window lost the keyboard, and typing goes on when it is back
	document.addEventListener("visibilitychange", () => { if (document.hidden) { keys.release(); wheel.end(); } });
	canvas.addEventListener("keydown", (e) => {
		if (!typing) { if (e.key === "Enter" && !e.repeat) { e.preventDefault(); start(); } return; }
		if (to.ready() && keys.press(e, all)) e.preventDefault();
	});
	canvas.addEventListener("keyup", (e) => { const r = keys.lift(e); if (r) e.preventDefault(); if (r === "leave") leave(); });
	canvas.addEventListener("wheel", (e) => {
		if (!typing || e.ctrlKey || !to.ready()) return; e.preventDefault(); if (e.buttons) return; // before a click it moves the page; with Ctrl, or two fingers apart, it is the browser's zoom
		const r = canvas.getBoundingClientRect(), k = Math.min(r.width / canvas.width, r.height / canvas.height), px = e.deltaMode === 1 ? 33 : e.deltaMode === 2 ? r.height : 1; wheel.turn(...to.at(e), (e.deltaX * px) / (canvas.width * k), (e.deltaY * px) / (canvas.height * k));
	}, { passive: false });
	// In full screen the browser hands over its own keys too, where it can (Chrome). Esc is then the desktop's; held down, it ends full screen.
	full.addEventListener("click", async () => { try { await canvas.requestFullscreen({ navigationUI: "hide" }); start(); await (navigator as any).keyboard?.lock?.(); all = !!(navigator as any).keyboard?.lock && !!document.fullscreenElement; } catch {} });
	document.addEventListener("fullscreenchange", () => { if (!document.fullscreenElement) { all = false; (navigator as any).keyboard?.unlock?.(); keys.release(); } });
	show(); return keys;
}
