// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// vendor-tar.mjs VENDOR.erofs OUT.tar: the part of the open-source image that the boot uses, as a tar for mkfs.erofs: its
// vendor, odm and dlkm directories with their owners, modes and labels, every kept file byte for byte. For the page on a web
// address, where 983 MB would be too much. The same input gives the same bytes.
import { closeSync, openSync, writeSync } from "node:fs";
import { Erofs } from "./erofs.mjs";
export const KEEP = ["vendor", "odm", "vendor_dlkm", "system_dlkm"];
/** What is left out of them, and why. Every licence notice stays. */
export const DROP = [
	[/^\/(vendor|system)_dlkm\/lib\/modules\/./, "modules for the Linux kernel of a virtual machine: ours is another one, made for the browser, and takes none"],
	[/^\/vendor\/lib64\/hw\/vulkan\.(lvp_mesa3d|pastel)\.so$/, "Vulkan drawn by the processor: the desktop draws with OpenGL on the graphics card"],
];
const pad = (n) => Buffer.alloc((512 - (n % 512)) % 512);
function header(name, type, mode, uid, gid, size, link, mtime) {
	const b = Buffer.alloc(512), oct = (v, o, n) => b.write(v.toString(8).padStart(n - 1, "0"), o, "latin1"); b.write(name.slice(0, 100), 0, "utf8"); oct(mode, 100, 8); oct(uid, 108, 8); oct(gid, 116, 8); oct(size, 124, 12); oct(mtime, 136, 12);
	b.fill(32, 148, 156); b.write(type, 156, "latin1"); b.write(link.slice(0, 100), 157, "utf8"); b.write("ustar\x0000", 257, "latin1"); b.write(b.reduce((a, x) => a + x, 0).toString(8).padStart(6, "0") + "\0 ", 148, "latin1"); return b;
}
const record = (k, v) => { const body = Buffer.concat([Buffer.from(` ${k}=`), Buffer.from(v), Buffer.from("\n")]); let n = body.length; while (String(n).length + body.length !== n) n = String(n).length + body.length; return Buffer.concat([Buffer.from(String(n)), body]); };
export function pack(from, to, mtime = 1795910400) {
	const e = new Erofs(from), out = openSync(to, "wx"), put = (b) => { for (let w = 0; w < b.length;) w += writeSync(out, b, w); }, left = DROP.map(() => ({ files: 0, bytes: 0 })), kept = [];
	const one = (path, i) => {
		const type = { file: "0", dir: "5", link: "2" }[i.type]; if (!type) throw new Error(`${path}: a ${i.type} is not expected here`);
		const name = path === "/" ? "./" : path.slice(1) + (i.type === "dir" ? "/" : ""), data = i.type === "dir" ? Buffer.alloc(0) : e.data(i), link = i.type === "link" ? data.toString() : "", body = i.type === "file" ? data : Buffer.alloc(0);
		const pax = Buffer.concat([...(Buffer.byteLength(name) > 100 ? [record("path", name)] : []), ...(Buffer.byteLength(link) > 100 ? [record("linkpath", link)] : []), ...Object.entries(e.xattrs(i)).sort().map(([k, v]) => record(`SCHILY.xattr.${k}`, v))]);
		if (pax.length) put(Buffer.concat([header("./PaxHeaders/x", "x", 0o644, 0, 0, pax.length, "", mtime), pax, pad(pax.length)]));
		put(Buffer.concat([header(name, type, i.mode & 0o7777, i.uid, i.gid, body.length, link, mtime), body, pad(body.length)])); if (i.type === "file") kept.push([path, data]);
	};
	one("/", e.inode(e.root));
	for (const top of e.list(e.inode(e.root)).filter((x) => KEEP.includes(x.name))) for (const { path, inode } of e.walk(top.nid, `/${top.name}`)) { const k = DROP.findIndex(([re]) => re.test(path)); if (k < 0) one(path, inode); else { left[k].files++; left[k].bytes += inode.size; } }
	put(Buffer.alloc(1024)); closeSync(out); e.close(); return { kept, left };
}
if (process.argv[1] === import.meta.filename) {
	const [from, to] = process.argv.slice(2); if (!to) { console.error("usage: vendor-tar.mjs VENDOR.erofs OUT.tar"); process.exit(2); }
	const { kept, left } = pack(from, to); console.log(`${kept.length} files, ${kept.reduce((n, [, b]) => n + b.length, 0)} bytes`); left.forEach((l, k) => console.log(`left out: ${l.files} files, ${l.bytes} bytes: ${DROP[k][1]}`));
}
