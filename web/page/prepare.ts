// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// prepare.ts: work that init would do at every first boot because the official system runs over another vendor image, done once
// when the user brings the image: the SELinux policy, compiled by the image's own init and secilc in a
// guest that stops there (gbos.prepare=1, gbos-init.c secilc()). It stays in this browser. gbos-init.c lays it where a device has its precompiled policy;
// init compares the hashes in it with the system's, and compiles as before when they differ.
const DIR = "gbos-prep", hex = (b) => [...new Uint8Array(b)].map((x) => x.toString(16).padStart(2, "0")).join("");
/** The policy made for these very disks (`id`), as a disk; null: none. */
export async function policyDisk(id: string) {
	try { const d = await (await navigator.storage.getDirectory()).getDirectoryHandle(DIR), m = JSON.parse(await (await (await d.getFileHandle("policy.json")).getFile()).text()); return m.v === 1 && m.id === id ? { kind: "opfs-file", path: `${DIR}/${m.file}`, stamp: m.sha256, readOnly: true } : null; } catch { return null; }
}
/** Is there a policy made for something else? Its record goes, so that a preparation that fails is not repeated on every visit. */
export async function oldPolicy(id: string) {
	try { const d = await (await navigator.storage.getDirectory()).getDirectoryHandle(DIR), m = JSON.parse(await (await (await d.getFileHandle("policy.json")).getFile()).text()); if (m.id === id) return false; await d.removeEntry("policy.json"); return true; } catch { return false; }
}
/** Makes it in the guest that `start` boots, and keeps it: { ms, bytes, sha256 }. */
export async function preparePolicy(start: () => Promise<any>, id: string) {
	const t0 = performance.now(), vm = await start(), box = (args: string[], encoding: string) => vm.exec("/run/kw-lower/bin/busybox", args, { timeout: 40000, user: "root", encoding });
	try {
		const r = await box(["cat", ...["system/etc/selinux/plat", "system_ext/etc/selinux/system_ext", "product/etc/selinux/product"].map((x) => `/${x}_sepolicy_and_mapping.sha256`)], "utf8"), sums = r.stdout.trim().split("\n"); if (r.exitCode !== 0 || sums.length !== 3 || sums.some((s) => !/^[0-9a-f]{64}$/.test(s))) throw new Error(`the policy's hashes: ${(r.stderr || r.stdout).slice(-300)}`);
		const p = (await box(["cat", "/run/prep/policy"], "buffer")).stdout; if (p.length < 4096 || new DataView(p.buffer, p.byteOffset).getUint32(0, true) !== 0xf97cff8c) throw new Error(`the compiled policy did not arrive (${p.length} bytes)`);
		const b = new Uint8Array(Math.ceil((4096 + p.length) / 4096) * 4096), e = new TextEncoder(); b.set(e.encode("GBOSPOL1")); new DataView(b.buffer).setUint32(8, p.length, true); sums.forEach((s, i) => b.set(e.encode(`${s}\n`), 16 + 72 * i)); b.set(p, 4096);
		const sha256 = hex(await crypto.subtle.digest("SHA-256", b)), file = `policy-${sha256.slice(0, 16)}.bin`, d = await (await navigator.storage.getDirectory()).getDirectoryHandle(DIR, { create: true });
		const put = async (n, x) => { const w = await (await d.getFileHandle(n, { create: true })).createWritable(); await w.write(x); await w.close(); };
		await put(file, b); await put("policy.json", JSON.stringify({ v: 1, id, file, sha256, bytes: p.length })); // the record last: without it there is no policy
		for await (const n of (d as any).keys()) if (n !== file && n !== "policy.json") await d.removeEntry(n);
		return { ms: Math.round(performance.now() - t0), bytes: p.length, sha256 };
	} finally { await vm.stop().catch(() => {}); }
}
