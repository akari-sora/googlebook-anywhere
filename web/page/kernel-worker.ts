// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// kernel-worker.ts: makes the kernel module off the page's thread (the SMP kernel is derived from the bundle in JavaScript, some 55 ms).
import { loadKernelModule } from "/sdk/js/core/load.ts";
onmessage = async (e) => { try { postMessage({ module: await loadKernelModule(new URL(e.data.url), { what: "kernel", smp: e.data.smp }) }); } catch (x) { postMessage({ error: String(x?.message ?? x) }); } };
