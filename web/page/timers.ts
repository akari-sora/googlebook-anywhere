// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// timers.ts: the machine goes on while the visitor looks at another tab. A browser holds back the timers of a hidden page: to one a
// second, and soon to one a minute (60.0 s seen for a timer of 200 ms). The renderer asks the graphics chip with timers of 1 ms whether
// a picture is done, so Android stood still from picture to picture. The timers of a worker are not held back: while the page is
// hidden, one wakes it.
/** From now on setTimeout() is on time in a hidden page too. `worker`: timer-worker.ts, running. */
export function onTime(worker: Worker) {
	const start = globalThis.setTimeout.bind(globalThis), stop = globalThis.clearTimeout.bind(globalThis), due = new Map<any, { f: () => void, at: number }>();
	const run = (id: any) => { const d = due.get(id); if (d) { due.delete(id); stop(id); d.f(); } }, wake = (id: any, at: number) => worker.postMessage([id, Math.max(0, at - performance.now())]);
	worker.onmessage = ({ data }) => run(data);
	globalThis.setTimeout = ((f: (...a: any[]) => void, ms = 0, ...a: any[]) => { const at = performance.now() + ms, id = start(() => run(id), ms); due.set(id, { f: () => f(...a), at }); if (document.hidden) wake(id, at); return id; }) as any;
	globalThis.clearTimeout = ((id: any) => { due.delete(id); stop(id); }) as any;
	document.addEventListener("visibilitychange", () => { if (document.hidden) for (const [id, d] of due) wake(id, d.at); });
}
/**
 * Keeps the machine at its speed behind another tab, for the time that the visitor waits for it. Returns what ends that. Chrome lets the
 * whole process of a hidden page run on what is left over (on a Mac: a seventh of the work), but not one that plays a sound. This one is
 * silence, and the tab shows no loudspeaker. A page that nobody has clicked on may not play: then the start is only slower.
 */
export function atWork() {
	let a: AudioContext | null = null; const end = () => { void a?.close().catch(() => {}); a = null; };
	const look = () => { if (!document.hidden) return end(); if (a) return; a = new AudioContext(); const o = a.createOscillator(), g = a.createGain(); g.gain.value = 0; o.connect(g).connect(a.destination); o.start(); void a.resume().catch(() => {}); };
	document.addEventListener("visibilitychange", look); look(); return () => { document.removeEventListener("visibilitychange", look); end(); };
}
/**
 * A limit that only runs while the visitor can see the page: true once it was asked for `ms` in sight. Nobody waits in front of a hidden
 * page, and a browser gives it less of the computer. From one question to the next at most 30 s count, more than any of them takes: a
 * computer that slept in between was not waited for.
 */
export function patience(ms: number) {
	let left = ms, at = performance.now(), seen = !document.hidden;
	return () => { const t = performance.now(), sees = !document.hidden; if (seen && sees) left -= Math.min(t - at, 30000); at = t; seen = sees; return left <= 0; };
}
