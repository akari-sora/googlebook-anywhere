// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// recording.ts: the recording plays inside a drawn browser window. The pointer clicks the tab, and from that click on the recording runs
// in real time; the clock shows the recording's own time and stops where the desktop is on the picture.
const by = (id: string) => document.getElementById(id)!, win = by("window"), film = by("film") as HTMLVideoElement, clock = by("t"), DESKTOP = +win.dataset.desktop!;
const wait = (ms: number) => new Promise((r) => setTimeout(r, ms)), seen = () => { const r = win.getBoundingClientRect(); return !document.hidden && r.bottom > 0 && r.top < innerHeight; };
const show = (t: number) => { clock.textContent = Math.min(t, DESKTOP).toFixed(2); }, still = () => { win.dataset.scene = "open"; show(DESKTOP); };
let run = 0; // the number of the present showing: a showing that is not the present one stops at its next step

async function round(mine: number) {
	const go = async (scene: string, ms: number) => { win.dataset.scene = scene; await wait(ms); if (run !== mine) throw null; };
	while (!seen()) { await wait(300); if (run !== mine) throw null; }
	film.pause(); film.currentTime = 0; show(0); await go("before", 900); await go("reach", 950); await go("press", 130);
	win.dataset.scene = "open"; await film.play();
	await new Promise<void>((r) => { const step = () => { if (run === mine) show(film.currentTime); if (run !== mine || film.ended) r(); else requestAnimationFrame(step); }; step(); });
	await wait(2200); if (run !== mine) throw null;
}
/** Shows it again and again. Who asked for less motion, or whose browser does not start a film by itself, gets a still picture with controls. */
export async function play() {
	const mine = ++run; film.preload = "auto"; if (matchMedia("(prefers-reduced-motion: reduce)").matches) { film.controls = true; still(); return; }
	try { for (;;) await round(mine); } catch (e) { if (run === mine) { still(); film.controls = true; } }
}
/** The page needs the window for the real desktop. */
export function end() { run++; film.pause(); still(); }
