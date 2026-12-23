// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// kernel-worker.ts: compiles the kernel off the page's thread, straight from the address: only then does Chrome keep the compiled code
// for the next visit. It writes it a while later, for this worker, so the page does not end it.
onmessage = async (e) => { try { postMessage({ module: await WebAssembly.compileStreaming(fetch(e.data.url)) }); } catch (x) { postMessage({ error: String(x?.message ?? x) }); } };
