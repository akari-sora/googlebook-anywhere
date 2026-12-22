# Licences of the web module

There is no single licence for `web/`: each file keeps the licence of what it derives from, and says so in its first
lines (SPDX). Where a file cannot carry a line of its own, a `.license` file stands beside it.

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
| `run.sh`, `inputs.tsv`, `.gitignore`, `bench/`, `tools/unremap.mjs`, the texts (`README*.md`, `LICENSES.md`) | GPL-3.0-or-later | ours | ImL1s |
| `page/*.ts`, `page/snap-sum.wat`, `page/index.html`, `page/serve.mjs` | GPL-2.0-or-later | ours; they call unkernel's SDK and run with a GPL-2.0-only kernel | ImL1s |
| `build.sh`, `kernel/build-android-kernel.sh`, `guest/inside-boot.sh`, `guest/mkboot.py`, `page/build-virgl.sh`, `source/` | GPL-2.0-or-later | ours; the recipes of the files we build, so part of their source | ImL1s |
| `page/unkernel-js.patch` | MIT | unkernel `js/` | Pooya Parsa; changes ImL1s |
| `page/unkernel-gl.patch` | GPL-2.0-or-later AND MIT | unkernel `gl/wasm` (GPL), virglrenderer and the SDK's side of it (MIT) | Pooya Parsa; changes ImL1s |
| `kernel/check-bundle.mjs` | GPL-3.0-or-later | ours | ImL1s |
| `kernel/unkernel-fork.patch` | GPL-2.0-or-later | unkernel's emulated CPU, `src/`, `include/`, `test/` | Pooya Parsa; changes ImL1s |
| `kernel/erofs-decompress-lz4-through-a-bounce-buffer-with-fl.patch` | GPL-2.0-only (in the `.license` file beside it) | unkernel, byte for byte | Pooya Parsa |
| `kernel/linux/*.patch` | GPL-2.0-only | Linux | changes ImL1s |
| `guest/gbos-init.c` | GPL-2.0-or-later | wasmdroid's `kw-init.c` | Aditya Salunkhe; changes ImL1s |
| `guest/add/system/etc/init/zz-gbos.rc` | GPL-2.0-or-later | wasmdroid's `zz-kw-android.rc` | Aditya Salunkhe; changes ImL1s |
| `guest/add/usr/lib/gbos/watch.sh` | GPL-2.0-or-later | wasmdroid | Aditya Salunkhe |
| the other files of `guest/add/`, `guest/gbos-bpfmap.c`, `guest/gbos-pin.c`, `guest/gbos-postfs.c` | GPL-2.0-or-later | ours | ImL1s |
| `tools/vendor-chunks.txt` | MIT | the chunk map of wasmdroid's page, release v0.0.1 | Aditya Salunkhe |
| `NOTICES.txt`, `LICENSES/` | none of ours: the notices and licence texts of others | unkernel, wasmdroid and the projects named there | in each |

Texts: [GPL-3.0](../LICENSE), [GPL-2.0](LICENSES/GPL-2.0.txt), [MIT, unkernel](LICENSES/MIT-unkernel.txt),
[MIT, wasmdroid](LICENSES/MIT-wasmdroid.txt).

## Built and fetched files

None of these is in Git. [`inputs.tsv`](inputs.tsv) has the SHA-256 of each.

| File | Licence | Source |
| --- | --- | --- |
| `android.wasm` | GPL-2.0-only as a whole: Linux 7.3.4, the emulated CPU, unkernel's guest tools, BusyBox 1.37.0 | `build.sh kernel` with `kernel/` |
| `virgl.mjs`, `virgl.wasm` | GPL-2.0-or-later as a whole; virglrenderer and the parts of Emscripten are MIT | `build.sh renderer` with `page/unkernel-gl.patch` |
| `gbos-boot.erofs` | GPL-2.0-or-later, with musl (MIT) in its programs | `build.sh boot` with `guest/` |
| unkernel's SDK | MIT | fetched from the fork at the commit in `run.sh`, then `page/unkernel-js.patch` |
| the vendor partition | LineageOS's and its projects' own licences | fetched from wasmdroid's release v0.0.1 |
| the recovery file | Google's terms | yours, from dl.google.com; this project never passes it on |

[`NOTICES.txt`](NOTICES.txt) has the notices that must travel with the four files we build. It has to stand beside them
wherever they are offered for download, and so does their complete source, `googlebook-web-source.tar`: `build.sh source
OUT` makes it from [`source/list.tsv`](source/list.tsv), the same bytes each time, and `GBOS_WEB_SOURCE=FILE build.sh all
OUT` builds from it.
