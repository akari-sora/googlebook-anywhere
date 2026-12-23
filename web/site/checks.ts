// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// checks.ts: can this browser on this computer run it? Asked before anyone downloads 7.7 GB.
export type Seen = { phone: boolean; chrome: boolean; secure: boolean; suspend: boolean; memory64: boolean; threads: boolean; webgl2: boolean; storage: boolean; helper: boolean; memory: number | null };
// Free disk space is not among the checks, because no page can see it: estimate() names a fixed quota, and the length an empty file may
// be given follows the size of the disk, not what is left on it (Chrome 159: 295 GB allowed with 269 GB free). The page names the need in
// words, and the import stops with a clear message when a write finds the disk full. An incognito window can be seen, though: see roomy().
export const LEAST_MEMORY = 8;
export type Finding = "phone" | "browser" | "insecure" | "webgl2" | "storage" | "memory" | "untested";
/** The first thing that stops it (`no`), and what may go wrong (`care`). */
export function verdict(s: Seen): { no: Finding | null; care: Finding[] } {
	const no = s.phone ? "phone" : !s.secure ? "insecure" : !s.suspend || !s.memory64 || !s.threads || !s.helper ? "browser" : !s.webgl2 ? "webgl2" : !s.storage ? "storage" : null;
	return { no, care: no ? [] : [...(s.memory !== null && s.memory < LEAST_MEMORY ? ["memory" as const] : []), ...(s.chrome ? [] : ["untested" as const])] };
}
const valid = (b: number[]) => { try { return WebAssembly.validate(new Uint8Array(b)); } catch { return false; } };
/** Chrome, by the names a browser gives itself: "Chromium", perhaps "Google Chrome", and one made up on purpose ("Not/A)Brand"). Edge, Brave and Opera add their own. */
export const tried = (brands: string[]) => brands.includes("Chromium") && brands.every((b) => /^(Chromium|Google Chrome)$|Not.{1,3}A.{1,3}Brand/i.test(b));
/**
 * May this window keep `bytes`, about what the image and the started desktop need? An incognito window has the same functions as any other and
 * names the same quota (10 GB), but keeps its files in memory: Chrome 159 refused it an empty file of 3.5 GB on a computer with 256 GB. In a
 * normal window this takes about a millisecond and writes nothing: the file is given its length, and is then dropped.
 */
export async function roomy(storage: Pick<StorageManager, "getDirectory">, bytes = 5e9): Promise<boolean> {
	const name = `gbos-room-${Math.random().toString(36).slice(2)}`; let d: any, w: any;
	try { d = await storage.getDirectory(); w = await (await d.getFileHandle(name, { create: true })).createWritable(); await w.truncate(bytes); return true; } catch { return false; } finally { await w?.abort().catch(() => {}); await d?.removeEntry(name).catch(() => {}); }
}
/** What `p` gives, or `late` when that takes longer than `ms`. */
export const within = <T, L>(p: Promise<T>, ms: number, late: L): Promise<T | L> => new Promise((res, rej) => { const t = setTimeout(res, ms, late); p.then(res, rej).finally(() => clearTimeout(t)); });
export function look(): Seen {
	const n = navigator as any, ua = n.userAgent as string, wasm = typeof WebAssembly === "object", brands: string[] = (n.userAgentData?.brands ?? []).map((b: any) => b.brand);
	return {
		phone: n.userAgentData?.mobile === true || /Android|iPhone|iPad|iPod|Mobile/.test(ua) || (/Macintosh/.test(ua) && n.maxTouchPoints > 1), chrome: tried(brands), secure: globalThis.isSecureContext === true,
		suspend: wasm && typeof (WebAssembly as any).Suspending === "function" && typeof (WebAssembly as any).promising === "function", memory64: wasm && valid([0, 97, 115, 109, 1, 0, 0, 0, 5, 3, 1, 4, 0]), threads: wasm && valid([0, 97, 115, 109, 1, 0, 0, 0, 5, 4, 1, 3, 1, 1]),
		webgl2: !!document.createElement("canvas").getContext("webgl2"), storage: typeof n.storage?.getDirectory === "function" && typeof (globalThis as any).FileSystemFileHandle?.prototype?.createWritable === "function", helper: !!n.serviceWorker && !!n.locks, memory: n.deviceMemory ?? null,
	};
}
/** What the page says when its start has failed with `e`. A full disk has words of its own: the browser's are English, and loading the page again does not help. */
export const fault = (e: any) => (e?.name === "QuotaExceededError" || /no more room|no space available/i.test(e?.message) ? "noRoom" : /^parts\//.test(e?.message) ? "partsFailed" : "broken");
/**
 * The page's service worker, which lives beside index.html (`at`: the page's address). When it is there already, the page only asks for it:
 * register() waits while the browser looks for a newer version, which it does after each load. That takes 1.5 s, and after a reload beside a
 * running machine it was seen to take more than 16 s. Another page of the same host may have one for the whole host: that is not ours.
 */
export async function helper(workers: ServiceWorkerContainer, at: string): Promise<ServiceWorkerRegistration> {
	const have = await workers.getRegistration(); return have?.scope === new URL("./", at).href ? have : workers.register("sw.js");
}
