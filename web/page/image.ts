// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// image.ts: the official image the user brought, kept in this browser (import-worker.ts makes it). A partition's stamp is the
// SHA-256 of the SHA-256s of its 4 MiB chunks.
import { importing } from "/first-start.ts";
import { freed } from "/snap.ts";
import { PLAN } from "/recovery-plan.ts";
const WANT = ["system_a", "system_ext_a", "product_a"], ALSO = ["system_b"]; // system_b: the apps' own precompiled code
export async function imported() { try { const d = await (await navigator.storage.getDirectory()).getDirectoryHandle("gbos-img"); const m = JSON.parse(await (await (await d.getFileHandle("image.json")).getFile()).text()); return m.v === 1 || m.v === 2 ? m : null; } catch { return null; } }
function work(job, progress) {
	const w = new Worker(new URL("/import-worker.ts", location.href), { type: "module", name: "gbos-import" });
	return new Promise((res, rej) => { w.onmessage = ({ data }) => { if (data.progress !== undefined) progress(data.progress); else if (data.error) rej(new Error(data.error)); else res(data.done); }; w.onerror = (e) => { e.preventDefault(); rej(new Error(`import: ${e.message || "the worker did not start"}`)); }; w.postMessage(job); }).finally(() => w.terminate());
}
const quiet = (_part: number) => {};
/** The partitions out of the visitor's file. The official one is known piece by piece (recovery-plan.ts), any other is read through. */
export const bring = (file, progress = quiet) => work(file.size === PLAN.size ? { plan: PLAN, file } : { file, want: WANT, also: ALSO }, progress);
/** The same from the official file while the browser downloads it (`{ growing: its FileSystemFileHandle }`), or from its server (`{ url }`,
 * about 3 of its 7.7 GB). After a failure, this or bring() goes on where it was. */
export const bringFrom = (source: { growing: FileSystemFileHandle } | { url: string }, progress = quiet) => work({ plan: PLAN, ...source }, progress);
/** Remembers that an image was here (`true`, `false`), or tells it: the browser may delete the image by itself when the disk gets full. */
const had = (now?: boolean) => { try { if (now === undefined) return localStorage.getItem("gbos-had-image") !== null; if (now) localStorage.setItem("gbos-had-image", "1"); else localStorage.removeItem("gbos-had-image"); } catch {} return false; };
/** Removes the image and the policy made for it. A tab that still uses them: it throws after 3 s. */
export async function dropImage() { had(false); const d = await navigator.storage.getDirectory(); for (const n of ["gbos-img", "gbos-prep"]) await freed(() => d.removeEntry(n, { recursive: true })).catch((e) => { if (e?.name !== "NotFoundError") throw e; }); }
/** The imported image, or the user is asked for the file (`asking(lost)` is called then; lost: there was one, and nobody deleted it here) and it is imported now. `url`: a server that has the file, if the page knows one: then there is a button for it too. */
export async function ownImage(say, asking = (_lost: boolean) => {}, url?: string) {
	const have = await imported(); if (have) { had(true); return have; } asking(had()); void navigator.storage.persist?.();
	const box = document.getElementById("bring"), pick = document.getElementById("file"), note = document.getElementById("note"), get = url ? document.getElementById("get") : null, words = importing(); box.hidden = false; if (get) document.getElementById("fetch").hidden = false;
	for (;;) {
		const file = await new Promise((r) => { pick.disabled = false; pick.onchange = () => pick.files[0] && r(pick.files[0]); if (get) { get.disabled = false; get.onclick = () => r(null); } }); pick.disabled = true; if (get) get.disabled = true;
		const tell = (p) => { note.textContent = words.progress(p, !file); say("import", `${Math.round(p * 100)} %`); };
		try { const m = { ...(await (file ? bring(file, tell) : bringFrom({ url: new URL(url, location.href).href }, tell))), fresh: true }; had(true); box.hidden = true; say("import", `done in ${Math.round(m.ms / 1000)} s`); return m; }
		catch (e) { note.textContent = words.failed(e, !file); pick.value = ""; say("import", String(e.message)); }
	}
}
/** The partitions as disks, in the order the boot expects (WANT), not the order they lie in the image; `also`: system_b, if the import has it. */
export const ownDisks = (m, also = false) => (also ? ALSO : WANT).map((n) => m.parts.find((p) => p.name === n)).filter(Boolean).map((p) => ({ kind: "opfs-file", path: `gbos-img/${p.file ?? `${p.name}.img`}`, stamp: p.stamp, readOnly: true, ...(p.map ? { map: p.map, size: p.size } : {}) }));
