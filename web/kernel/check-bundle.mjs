// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// check-bundle.mjs SDK BUNDLE [EROFS_IMAGE SHA256SUMS]
// Boot an unkernel bundle with the fork's Node SDK (js/node.ts), list the
// erofs/binder file systems, and optionally mount an lz4 erofs image as
// /dev/wda and compare its files' sha256 with SHA256SUMS ("hash  ./path").
// Exits 0 only when every check passes (prints CHECK-OK / CHECK-FAIL).
import { readFile } from "node:fs/promises";

const [sdk, bundle, image, sums] = process.argv.slice(2);
const { createKernel } = await import(sdk);
const opts = { kernel: new Uint8Array(await readFile(bundle)), worker: false, cpus: 1, memoryMiB: 1024 };
if (image) opts.disks = [{ kind: "file", path: image, readOnly: true }];

const t0 = Date.now();
const vm = await createKernel(opts);
let ok = true;
async function run(label, cmd) {
	const r = await vm.exec("sh", ["-c", cmd]);
	console.log(`--- ${label} (exit ${r.exitCode})\n${r.stdout}${r.stderr ? `[stderr] ${r.stderr}` : ""}`);
	return r;
}

const fs = await run("filesystems", 'uname -a; cat /proc/filesystems | grep -E "erofs|binder"');
if (fs.exitCode !== 0 || !/\berofs\b/.test(fs.stdout) || !/\bbinder\b/.test(fs.stdout)) ok = false;

if (image) {
	const m = await run("erofs lz4 mount",
		"mkdir -p /run/e && mount -t erofs -o ro /dev/wda /run/e && cd /run/e && sha256sum $(find . -type f | sort); " +
		'r=$?; dmesg | grep -iE "erofs|vmap" | tail -6; exit $r');
	const want = (await readFile(sums, "utf8")).trim().split("\n");
	const missing = want.filter((l) => !m.stdout.includes(l.trim()));
	console.log(`erofs: ${want.length - missing.length}/${want.length} files match`);
	if (m.exitCode !== 0 || missing.length) ok = false;
}

console.log(`boot+exec ${Date.now() - t0} ms; ${ok ? "CHECK-OK" : "CHECK-FAIL"}`);
process.exit(ok ? 0 : 1);
