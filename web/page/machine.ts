// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// machine.ts: which machine a saved desktop belongs to. The save starts again only under the key it was made with (gbos.ts, `key`):
//   - the files that make the machine, as stamps: the kernel, the renderer, the disks; and `build` in config.json, one hash over the
//     SDK and the page's files that hold the save (site/make.mjs and serve.mjs make it, both without AROUND);
//   - what the machine is started with, as named() writes it down: processors, memory, kernel words, devices, the disks in their order;
//   - the browser's version, and FORMAT (snap.ts), raised by hand.
// Everything else on the page can change, and nobody loses a desktop.

/** The page's own files that only surround the machine, by name: a file nobody thought of counts as the machine's. What these files change about it is in its options or in a disk's stamp. */
export const AROUND = /^(gbos|keyboard|machine|first-start|image|import-worker|recovery-plan|prepare|timers|timer-worker|serve|site|words|checks|recording|early|parts)\.(ts|js|mjs)$|\.html$|^style\.css$|^icon\.svg$|^fonts\/|^(film|poster)\.\w+$/;

/**
 * createKernelOn's options as a text, the same for the same machine. Left out by name is only what the guest never sees: how this visit
 * gets the files (they have stamps, and an address changes with every version of the page), what it goes on from, and who listens. `stamps`: one for each disk.
 */
export function named({ kernel, restore, transferRestore, profile, onOutput, log, onProgress, onDisplay, onInput, gl: { module, preloaded, restoreChecked, ...gl }, disks, ...rest }: any, stamps: string[]) {
	return text({ ...rest, gl, disks: disks.map(({ kind, url, path, prefetch, httpCache, stamp, ...disk }, i) => ({ ...disk, stamp: stamps[i] })) }, "options");
}
/** Whether a machine saved under the key `saved` may start under the key `now`: only under the same. snap.ts asks here and compares no key itself: it counts as the machine's, so a change of the rule there would cost every visitor a first start. */
export const fits = (saved: string | undefined, now: string) => saved === now;
/** Keys in order. A value that JSON would leave out without a word throws. */
function text(v: any, at: string): string {
	if (v === null || ["string", "number", "boolean"].includes(typeof v)) return JSON.stringify(v);
	if (Array.isArray(v)) return `[${v.map((x, i) => text(x, `${at}[${i}]`))}]`;
	if (typeof v !== "object" || Object.getPrototypeOf(v) !== Object.prototype) throw new TypeError(`${at}: a machine cannot be named by this`);
	return `{${Object.keys(v).sort().map((k) => `${JSON.stringify(k)}:${text(v[k], `${at}.${k}`)}`)}}`;
}
