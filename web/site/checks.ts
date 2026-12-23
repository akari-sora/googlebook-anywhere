// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// checks.ts: can this browser on this computer run it? Asked before anyone downloads 7.7 GB.
export type Seen = { phone: boolean; chromium: boolean; secure: boolean; suspend: boolean; memory64: boolean; threads: boolean; webgl2: boolean; storage: boolean; helper: boolean; memory: number | null };
// Free disk space is not among the checks, because no page can see it: estimate() names a fixed quota, and the length an empty file may
// be given follows the size of the disk, not what is left on it (Chrome 159: 295 GB allowed with 269 GB free). The page names the need in
// words, and the import stops with a clear message when a write finds the disk full.
export const LEAST_MEMORY = 8;
export type Finding = "phone" | "browser" | "insecure" | "webgl2" | "storage" | "memory" | "untested";
/** The first thing that stops it (`no`), and what may go wrong (`care`). */
export function verdict(s: Seen): { no: Finding | null; care: Finding[] } {
	const no = s.phone ? "phone" : !s.secure ? "insecure" : !s.suspend || !s.memory64 || !s.threads || !s.helper ? "browser" : !s.webgl2 ? "webgl2" : !s.storage ? "storage" : null;
	return { no, care: no ? [] : [...(s.memory !== null && s.memory < LEAST_MEMORY ? ["memory" as const] : []), ...(s.chromium ? [] : ["untested" as const])] };
}
const valid = (b: number[]) => { try { return WebAssembly.validate(new Uint8Array(b)); } catch { return false; } };
export function look(): Seen {
	const n = navigator as any, ua = n.userAgent as string, wasm = typeof WebAssembly === "object", brands = (n.userAgentData?.brands ?? []).map((b: any) => b.brand);
	return {
		phone: n.userAgentData?.mobile === true || /Android|iPhone|iPad|iPod|Mobile/.test(ua) || (/Macintosh/.test(ua) && n.maxTouchPoints > 1), chromium: brands.includes("Chromium"), secure: globalThis.isSecureContext === true,
		suspend: wasm && typeof (WebAssembly as any).Suspending === "function" && typeof (WebAssembly as any).promising === "function", memory64: wasm && valid([0, 97, 115, 109, 1, 0, 0, 0, 5, 3, 1, 4, 0]), threads: wasm && valid([0, 97, 115, 109, 1, 0, 0, 0, 5, 4, 1, 3, 1, 1]),
		webgl2: !!document.createElement("canvas").getContext("webgl2"), storage: typeof n.storage?.getDirectory === "function" && typeof (globalThis as any).FileSystemFileHandle?.prototype?.createWritable === "function", helper: !!n.serviceWorker && !!n.locks, memory: n.deviceMemory ?? null,
	};
}
/**
 * The page's service worker, which lives beside index.html (`at`: the page's address). When it is there already, the page only asks for it:
 * register() waits while the browser looks for a newer version, which it does after each load. That takes 1.5 s, and after a reload beside a
 * running machine it was seen to take more than 16 s. Another page of the same host may have one for the whole host: that is not ours.
 */
export async function helper(workers: ServiceWorkerContainer, at: string): Promise<ServiceWorkerRegistration> {
	const have = await workers.getRegistration(); return have?.scope === new URL("./", at).href ? have : workers.register("sw.js");
}
