# tawcroot provenance

This directory is the `tawcroot/` subtree from Wayondroid:

- Repository: https://github.com/yoro1836/wayondroid
- Imported revision: `99f64b19a62500f03ee3b82175fe06ebcf54299c`
- Wayondroid license: GPL-3.0; this imported subtree is separately MIT-licensed.
- Original TAWC import revision recorded by Wayondroid: `1f6368a`
- Copyright: 2026 Sophie Winter

Local integration changes are intentionally narrow:

- disable tawcroot's socket Binder transport and retain rehost's shared-arena Binder shim;
- trap `madvise`: `MADV_DONTNEED` on a file-backed range is answered without the kernel;
- run the raw-syscall stub from an anonymous copy of its page
  (exit code 87 and one log line if that page cannot be made);
- build static ET_EXEC ARM64 fast-path and SIGSYS-only variants with the Android NDK on macOS;
- stage the runtime in the rehost boot APK and exercise it with a standalone device harness.

The hot-site rewriting design was also compared with `svc-hook`:

- Repository: https://github.com/retrage/svc-hook
- Reviewed revision: `f2f5c8cf097d3a3b29779f5d66e3aae91e797852`
- License: Apache-2.0

No svc-hook source is copied here. Tawcroot's built-in ARM64 fast path implements
the same `svc`-to-near-trampoline technique while retaining SIGSYS for JIT,
late-loaded, and otherwise unpatchable call sites.
