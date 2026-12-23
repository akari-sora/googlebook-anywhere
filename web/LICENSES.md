# Licences of the web module

There is no single licence for `web/`: each file keeps the licence of what it derives from, and says so in its first
lines (SPDX). Where a file cannot carry a line of its own, a `.license` file stands beside it, or, for the texts and the
results of the benchmarks, the table below says it. What is our own is GPL-3.0-or-later, like the rest of the repo, unless it
belongs to the source of someone else's GPL-2.0 work.

## Whose work this stands on

- **[unkernel](https://github.com/pithings/unkernel)** by Pooya Parsa: Linux as WebAssembly, the emulated AArch64 CPU,
  the OpenGL path to WebGL and the browser SDK. GPL-2.0-or-later unless a file says otherwise; `js/` and `web/` are MIT;
  its Linux patches are GPL-2.0-only.
- **[wasmdroid](https://github.com/Aditya1404Sal/wasmdroid)** by Aditya Salunkhe: Android on unkernel, with the
  [fork](https://github.com/Aditya1404Sal/unkernel) that our kernel, renderer and SDK are built from. wasmdroid is MIT;
  the fork keeps unkernel's licences. Our first process, start-up files and watcher began as wasmdroid's, and the vendor
  partition is the one from wasmdroid's release.

## Files in this directory

| Path | Licence | Derives from | Copyright |
| --- | --- | --- | --- |
| `run.sh`, `inputs.tsv`, `.gitignore`, `bench/`, `site/*.ts`, `site/*.js`, `site/*.mjs`, `site/*.html`, `site/*.css`, `site/*.svg`, `site/*.sh`, `tools/*.mjs`, `tools/inside-vendor.sh`, the texts (`README*.md`, `BUILD*.md`, `LICENSES.md`) | GPL-3.0-or-later | ours | ImL1s |
| `page/*.ts`, `page/snap-pack.c`, `page/index.html`, `page/serve.mjs` | GPL-3.0-or-later | ours; they call unkernel's SDK (MIT), and load and run the kernel as a boot loader does, without being part of it | ImL1s |
| `build.sh`, `guest/inside-boot.sh`, `guest/mkboot.py`, `guest/check-policy.sh`, `source/` | GPL-3.0-or-later | ours; they start the builds, make the boot image and pack the source archive | ImL1s |
| `kernel/build-android-kernel.sh` | GPL-2.0-or-later | ours; it controls the build of `android.wasm`, so it is part of the source of a GPL-2.0-only work | ImL1s |
| `page/build-virgl.sh` | GPL-2.0-or-later | ours; it controls the build of `virgl.wasm`, so it is part of the source of a GPL-2.0-or-later work | ImL1s |
| `page/unkernel-js.patch` | MIT | unkernel `js/` | Pooya Parsa; changes ImL1s |
| `page/unkernel-gl.patch` | GPL-2.0-or-later AND MIT | unkernel `gl/wasm` (GPL), virglrenderer and the SDK's side of it (MIT) | Pooya Parsa; changes ImL1s |
| `kernel/check-bundle.mjs` | GPL-3.0-or-later | ours | ImL1s |
| `kernel/unkernel-fork.patch` | GPL-2.0-or-later | unkernel's emulated CPU, `src/`, `include/`, `test/` | Pooya Parsa; changes ImL1s |
| `kernel/erofs-decompress-lz4-through-a-bounce-buffer-with-fl.patch` | GPL-2.0-only (in the `.license` file beside it) | unkernel, byte for byte | Pooya Parsa |
| `kernel/linux/*.patch` | GPL-2.0-only | Linux | changes ImL1s |
| `guest/gbos-init.c` | GPL-2.0-or-later | wasmdroid's `kw-init.c` | Aditya Salunkhe; changes ImL1s |
| `guest/add/system/etc/init/zz-gbos.rc` | GPL-2.0-or-later | wasmdroid's `zz-kw-android.rc` | Aditya Salunkhe; changes ImL1s |
| `guest/add/usr/lib/gbos/watch.sh` | GPL-2.0-or-later | wasmdroid | Aditya Salunkhe |
| `guest/gbos-bpfmap.c`, `guest/gbos-postfs.c`, `guest/add/usr/lib/gbos/ask.sh`, `guest/add/usr/lib/gbos/provision.sh`, `guest/add/usr/lib/gbos/gbos.cil`, `guest/add/usr/lib/gbos/service_contexts`, `guest/add/system/etc/init/gscd.rc`, `guest/add/system/etc/init/gscutil.rc` | GPL-3.0-or-later | ours; programs and start-up files of their own beside `gbos-init` | ImL1s |
| `tools/vendor-chunks.txt` | MIT | the chunk map of wasmdroid's page, release v0.0.1 | Aditya Salunkhe |
| `site/fonts/*.woff2`, `site/fonts/*.license` | OFL-1.1 (in the `.license` file beside each) | [Anybody](https://github.com/Etcetera-Type-Co/Anybody) and [Instrument Sans](https://github.com/Instrument/instrument-sans), cut down to Latin letters by `site/fonts.sh` | The Anybody Project Authors; The Instrument Sans Project Authors |
| `NOTICES.txt`, `LICENSES/` | none of ours: the notices and licence texts of others | unkernel, wasmdroid and the projects named there | in each |

Texts: [GPL-3.0](../LICENSE), [GPL-2.0](LICENSES/GPL-2.0.txt), [LGPL-2.1](LICENSES/LGPL-2.1.txt), [MIT, unkernel](LICENSES/MIT-unkernel.txt),
[MIT, wasmdroid](LICENSES/MIT-wasmdroid.txt), [OFL-1.1](LICENSES/OFL-1.1.txt), [Mesa's, as Android ships them](LICENSES/Mesa.txt).

## Built and fetched files

None of these is in Git. [`inputs.tsv`](inputs.tsv) has the SHA-256 of each.

| File | Licence | Source |
| --- | --- | --- |
| `android.wasm` | GPL-2.0-only as a whole: Linux 7.3.4, the emulated CPU, unkernel's guest tools, BusyBox 1.37.0 | `build.sh kernel` with `kernel/` |
| `android-smp.wasm`, only for the page on a web address, where it is `kernel.wasm` | the same | out of `android.wasm` by `site/make.mjs`: the kernel for several processors, which lies in there as a patch |
| `virgl.mjs`, `virgl.wasm` | GPL-2.0-or-later as a whole; virglrenderer and the parts of Emscripten are MIT | `build.sh renderer` with `page/unkernel-gl.patch` |
| `gbos-boot.erofs` | programs and scripts side by side, each under its own licence: `gbos-init`, `zz-gbos.rc` and `watch.sh` GPL-2.0-or-later, the others GPL-3.0-or-later; musl (MIT) in the programs | `build.sh boot` with `guest/` |
| unkernel's SDK | MIT | fetched from the fork at the commit in `run.sh`, then `page/unkernel-js.patch` |
| the vendor partition | LineageOS's and its projects' own licences | fetched from wasmdroid's release v0.0.1 |
| `vendor-small.erofs`, only for the page on a web address | the same; alsa-lib and libexif in it are LGPL-2.1-or-later, their source is in the source archive | `build.sh vendor`: the vendor partition without what the boot does not use |
| the recovery file | Google's terms | yours, from dl.google.com; this project never passes it on |

[`NOTICES.txt`](NOTICES.txt) has the notices that must travel with the four files we build. It has to stand beside them
wherever they are offered for download, and so does their complete source, `googlebook-web-source.tar`: `build.sh source
OUT` makes it from [`source/list.tsv`](source/list.tsv), the same bytes each time, and `GBOS_WEB_SOURCE=FILE build.sh all
OUT` builds from it.
