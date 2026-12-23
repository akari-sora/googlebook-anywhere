// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// machine.ts: which machine a saved desktop belongs to. The save starts again only under the key it was made with (gbos.ts, `key`):
//   - the files that make the machine, as stamps: the kernel, the renderer, the disks; and `build` in config.json, one hash over the
//     SDK and the page's files that hold the save (site/make.mjs and serve.mjs make it, both without AROUND);
//   - what the machine is started with, as named() writes it down: processors, memory, kernel words, devices, the disks in their order;
//   - FORMAT (snap.ts), raised by hand.
// The key also says which browser version made the save, but a save starts in every other version too, unless APART names one of the two.
// Everything else on the page can change, and nobody loses a desktop.

/** The page's own files that only surround the machine, by name: a file nobody thought of counts as the machine's. What these files change about it is in its options or in a disk's stamp. */
export const AROUND = /^(gbos|keyboard|machine|first-start|image|import-worker|recovery-plan|prepare|timers|timer-worker|serve|site|words|checks|recording|early|parts)\.(ts|js|mjs)$|\.html$|^style\.css$|^icon\.svg$|^fonts\/|^(film|poster)\.\w+$/;

/**
 * createKernelOn's options as a text, the same for the same machine. Left out by name is only what the guest never sees: how this visit
 * gets the files (they have stamps, and an address changes with every version of the page), what it goes on from, and who listens. `stamps`: one for each disk.
 */
export function named({ kernel, restore, transferRestore, profile, onOutput, log, onProgress, onDisplay, onInput, gl: { module, preloaded, restoreChecked, ...gl }, disks, ...rest }: any, stamps: string[]) {
	return text({ ...rest, gl, disks: disks.map(({ kind, url, path, prefetch, httpCache, map, size, stamp, ...disk }, i) => ({ ...disk, stamp: stamps[i] })) }, "options");
}
/** Versions of Chrome that share no saved machine with any other, as "159" or "159.0.8154.112". A new Chrome comes about every week, and none so far needed this. */
export const APART: readonly string[] = [];
/** Whether a machine saved under the key `saved` may start under the key `now`: under the same, or under one that differs only in the browser's version. snap.ts asks here and compares no key itself: it counts as the machine's, so a change of the rule there would cost every visitor a first start. */
export function fits(saved: string | undefined, now: string, apart = APART) {
	if (saved === now) return true;
	try {
		const keys = [saved!, now].map((k) => JSON.parse(k)), made = keys.map((k) => k.splice(BROWSER, 1)[0].replace(/.*Chrom(?:ium|e)[ \/]([\d.]+).*/, "$1."));
		return JSON.stringify(keys[0]) === JSON.stringify(keys[1]) && !made.some((v) => apart.some((a) => v.startsWith(`${a}.`)));
	} catch { return false; } // none, or no key of this page
}
/**
 * Whether the machine saved under `saved` can never start here: the form of the save, the code or one of the disks is another (`stamps`: those that this page
 * brings). It can be asked before the rest of the key is known. False when there is none.
 */
export function outdated(saved: string | undefined, form: number, build: string, stamps: string[]) {
	try { const k = JSON.parse(saved!); return k[0] !== form || k[1] !== build || !stamps.every((s) => k.at(-1).includes(s)); } catch { return false; }
}
/** Where the browser's version stands in the key (gbos.ts). */
const BROWSER = 2;
/** Keys in order. A value that JSON would leave out without a word throws. */
function text(v: any, at: string): string {
	if (v === null || ["string", "number", "boolean"].includes(typeof v)) return JSON.stringify(v);
	if (Array.isArray(v)) return `[${v.map((x, i) => text(x, `${at}[${i}]`))}]`;
	if (typeof v !== "object" || Object.getPrototypeOf(v) !== Object.prototype) throw new TypeError(`${at}: a machine cannot be named by this`);
	return `{${Object.keys(v).sort().map((k) => `${JSON.stringify(k)}:${text(v[k], `${at}.${k}`)}`)}}`;
}
