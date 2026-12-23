// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// prepare.ts: work that init would do at every first boot because the official system runs over another vendor image, done once
// when the user brings the image: the SELinux policy, compiled by the image's own init and secilc in a
// guest that stops there (gbos.prepare=1, gbos-init.c secilc()). It stays in this browser. gbos-init.c lays it where a device has its precompiled policy;
// init compares the hashes in it with the system's, and compiles as before when they differ.
const DIR = "gbos-prep", folder = async () => (await navigator.storage.getDirectory()).getDirectoryHandle(DIR, { create: true }), hex = (b) => [...new Uint8Array(b)].map((x) => x.toString(16).padStart(2, "0")).join("");
const put = async (n, x) => { const w = await (await (await folder()).getFileHandle(n, { create: true })).createWritable(); await w.write(x); await w.close(); };
const record = async () => { try { return JSON.parse(await (await (await (await folder()).getFileHandle("policy.json")).getFile()).text()); } catch { return null; } };
/** The policy made for these very disks (`id`), as a disk; null: none. */
export async function policyDisk(id: string) {
	const m = await record(); return m?.v === 1 && m.id === id ? { kind: "opfs-file", path: `${DIR}/${m.file}`, stamp: m.sha256, readOnly: true } : null;
}
/**
 * Must it be made now? Yes, unless the record says that there is one for these disks. Each try is written down before it begins: one that is cut off, because
 * the tab was closed, is made again on the next visit, but only once more: one that never comes to an end must not stand before every visit.
 */
export async function policyDue(id: string, fresh = false) {
	const m = await record(), tries = fresh || m?.of !== id ? 1 : m.tries + 1; if ((m?.id === id && !fresh) || tries > 2) return false;
	return put("policy.json", JSON.stringify({ v: 1, of: id, tries })).then(() => true, () => false); // no room for a line: then there is none for a policy
}
/** Makes it in the guest that `start` boots, and keeps it: { ms, bytes, sha256 }. One that fails is not tried again for these disks. */
export const preparePolicy = (start: () => Promise<any>, id: string) => make(start, id).catch(async (e) => { await put("policy.json", JSON.stringify({ v: 1, of: id, tries: 2 })).catch(() => {}); throw e; });
async function make(start: () => Promise<any>, id: string) {
	const t0 = performance.now(), vm = await start(), box = (args: string[], encoding: string) => vm.exec("/run/kw-lower/bin/busybox", args, { timeout: 40000, user: "root", encoding });
	try {
		const r = await box(["cat", ...["system/etc/selinux/plat", "system_ext/etc/selinux/system_ext", "product/etc/selinux/product"].map((x) => `/${x}_sepolicy_and_mapping.sha256`)], "utf8"), sums = r.stdout.trim().split("\n"); if (r.exitCode !== 0 || sums.length !== 3 || sums.some((s) => !/^[0-9a-f]{64}$/.test(s))) throw new Error(`the policy's hashes: ${(r.stderr || r.stdout).slice(-300)}`);
		const p = (await box(["cat", "/run/prep/policy"], "buffer")).stdout; if (p.length < 4096 || new DataView(p.buffer, p.byteOffset).getUint32(0, true) !== 0xf97cff8c) throw new Error(`the compiled policy did not arrive (${p.length} bytes)`);
		const b = new Uint8Array(Math.ceil((4096 + p.length) / 4096) * 4096), e = new TextEncoder(); b.set(e.encode("GBOSPOL1")); new DataView(b.buffer).setUint32(8, p.length, true); sums.forEach((s, i) => b.set(e.encode(`${s}\n`), 16 + 72 * i)); b.set(p, 4096);
		const sha256 = hex(await crypto.subtle.digest("SHA-256", b)), file = `policy-${sha256.slice(0, 16)}.bin`, d = await folder();
		await put(file, b); await put("policy.json", JSON.stringify({ v: 1, id, file, sha256, bytes: p.length })); // the record last: without it there is no policy
		for await (const n of (d as any).keys()) if (n !== file && n !== "policy.json") await d.removeEntry(n);
		return { ms: Math.round(performance.now() - t0), bytes: p.length, sha256 };
	} finally { await vm.stop().catch(() => {}); }
}
