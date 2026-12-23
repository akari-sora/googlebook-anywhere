// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// image.ts: the official image the user brought, kept in this browser (import-worker.ts makes it). A partition's stamp is the
// SHA-256 of the SHA-256s of its 4 MiB chunks.
import { freed } from "/snap.ts";
const WANT = ["system_a", "system_ext_a", "product_a"], ALSO = ["system_b"]; // system_b: the apps' own precompiled code
export async function imported() { try { const d = await (await navigator.storage.getDirectory()).getDirectoryHandle("gbos-img"); const m = JSON.parse(await (await (await d.getFileHandle("image.json")).getFile()).text()); return m.v === 1 ? m : null; } catch { return null; } }
export function bring(file, progress = () => {}) {
	const w = new Worker(new URL("/import-worker.ts", location.href), { type: "module", name: "gbos-import" });
	return new Promise((res, rej) => { w.onmessage = ({ data }) => { if (data.progress !== undefined) progress(data.progress); else if (data.error) rej(new Error(data.error)); else res(data.done); }; w.onerror = (e) => { e.preventDefault(); rej(new Error(`import: ${e.message || "the worker did not start"}`)); }; w.postMessage({ file, want: WANT, also: ALSO }); }).finally(() => w.terminate());
}
/** Remembers that an image was here (`true`, `false`), or tells it: the browser may delete the image by itself when the disk gets full. */
const had = (now?: boolean) => { try { if (now === undefined) return localStorage.getItem("gbos-had-image") !== null; if (now) localStorage.setItem("gbos-had-image", "1"); else localStorage.removeItem("gbos-had-image"); } catch {} return false; };
/** Removes the image and the policy made for it. A tab that still uses them: it throws after 3 s. */
export async function dropImage() { had(false); const d = await navigator.storage.getDirectory(); for (const n of ["gbos-img", "gbos-prep"]) await freed(() => d.removeEntry(n, { recursive: true })).catch((e) => { if (e?.name !== "NotFoundError") throw e; }); }
/** The imported image, or the user is asked for the file (`asking(lost)` is called then; lost: there was one, and nobody deleted it here) and it is imported now. */
export async function ownImage(say, asking = (_lost: boolean) => {}) {
	const have = await imported(); if (have) { had(true); return have; } asking(had()); void navigator.storage.persist?.();
	const box = document.getElementById("bring"), pick = document.getElementById("file"), note = document.getElementById("note"); box.hidden = false;
	for (;;) {
		const file = await new Promise((r) => { pick.disabled = false; pick.onchange = () => pick.files[0] && r(pick.files[0]); }); pick.disabled = true;
		try { const m = { ...(await bring(file, (p) => { note.textContent = `Reading your image: ${Math.round(p * 100)} %`; say("import", `${Math.round(p * 100)} %`); })), fresh: true }; had(true); box.hidden = true; say("import", `done in ${Math.round(m.ms / 1000)} s`); return m; }
		catch (e) { note.textContent = `That file did not work: ${e.message}. Choose the recovery file again.`; pick.value = ""; say("import", String(e.message)); }
	}
}
/** The partitions as disks, in the order the boot expects (WANT), not the order they lie in the image; `also`: system_b, if the import has it. */
export const ownDisks = (m, also = false) => (also ? ALSO : WANT).map((n) => m.parts.find((p) => p.name === n)).filter(Boolean).map((p) => ({ kind: "opfs-file", path: `gbos-img/${p.name}.img`, stamp: p.stamp, readOnly: true }));
