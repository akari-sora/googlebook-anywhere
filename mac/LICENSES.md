# Licences of the Mac module

There is no single licence for `mac/`: each file keeps the licence of what it derives from. The
programs and scripts say so in their first lines (SPDX); for the patches, the texts and `NOTICES.txt` the table below says it.

## Whose work this stands on

**[gbos-vm](https://github.com/skylartaylor/gbos-vm)** by Skylar Taylor-Barrick, MIT: Googlebook OS in a virtual machine on a Mac.
`setup.sh` fetches it at commit 3b08ed2 and uses its image builder, its build of Mesa and virglrenderer, its test program for the guest and
its app. Our `host/` files began as its files or do their work, and `disk/` runs its image builder with our changes.

## Files in this directory

| Path | Licence | Derives from | Copyright |
| --- | --- | --- | --- |
| `host/viewer.m`, `host/build_viewer.py`, `host/gbos-run.c` | MIT | gbos-vm's app, its build script and its runner (there in Python) | Skylar Taylor-Barrick; changes ImL1s |
| `host/qemu-launcher.c` | MIT | gbos-vm's launcher, its code unchanged | Skylar Taylor-Barrick |
| `patches/gbos-vm-build.patch` | MIT | gbos-vm's build scripts | Skylar Taylor-Barrick; changes ImL1s |
| `patches/virglrenderer-metal-row-pitch.patch` | MIT | virglrenderer | its authors; changes ImL1s |
| `patches/virglrenderer-yv12.patch` | MIT | virglrenderer, with the patch above applied | its authors; changes YeiSimon |
| `patches/mesa-yv12.patch` | MIT | Mesa, with gbos-vm's patch applied | its authors; changes YeiSimon |
| `patches/cocoaspice-frame-log.patch` | Apache-2.0 | CocoaSpice, with gbos-vm's patch applied | its authors; changes ImL1s |
| `setup.sh`, `inputs.tsv`, `build/`, `disk/`, `bench/`, the texts (`README*.md`, `LICENSES.md`), `../tests/mac/` | GPL-3.0-or-later | ours. `disk/make-vendor.py` and `disk/make-disk.py` call gbos-vm's scripts (MIT) | ImL1s; `disk/patch-minigbm.py` YeiSimon; `../tests/mac/guest-yv12-test.*` YeiSimon, changes ImL1s |
| `NOTICES.txt`, `LICENSES/` | none of ours: the notices and licence texts of others | gbos-vm, virglrenderer, CocoaSpice and the projects named there | in each |

Texts: [GPL-3.0](../LICENSE), [MIT, gbos-vm](LICENSES/MIT-gbos-vm.txt), [MIT, virglrenderer](LICENSES/MIT-virglrenderer.txt),
[Apache-2.0](LICENSES/Apache-2.0.txt).

## What `setup.sh` builds or fetches on your Mac

None of these is in Git, and this project offers none of them for download. [`inputs.tsv`](inputs.tsv) has the address and the SHA-256
of every source. Whoever passes the built files on has to add [`NOTICES.txt`](NOTICES.txt) and the licence texts, and for
the GPL and LGPL parts the complete source.

**On the Mac side**

| File | What it is | Licence | Source |
| --- | --- | --- | --- |
| `host/qemu-aarch64-softmmu` | QEMU 10.0.12 as built by UTM 5.0.9-2, with one library path changed | GPL-2.0-only as a whole | `qemu-10.0.12-utm.tar.xz` in the releases of [utmapp/qemu](https://github.com/utmapp/qemu/releases/tag/v10.0.12-utm), with `patches/qemu-10.0.12-utm.patch` of [UTM](https://github.com/utmapp/UTM/tree/v5.0.9-2/patches) |
| `host/libvirglrenderer.1.dylib`, `host/virgl_render_server` | virglrenderer, UTM's version | MIT | [utmapp/virglrenderer](https://github.com/utmapp/virglrenderer) at 5d26f60, gbos-vm's patches, `patches/virglrenderer-metal-row-pitch.patch`, `patches/virglrenderer-yv12.patch` |
| `host/gbos-run`, `host/qemu-interop` | the runner and the launcher | MIT; `qemu-interop` loads QEMU into its process | `host/gbos-run.c`, `host/qemu-launcher.c` |
| `host/Googlebook VM.app` | the app, with CocoaSpice built in | MIT, CocoaSpice Apache-2.0 | `host/viewer.m`; [utmapp/CocoaSpice](https://github.com/utmapp/CocoaSpice) at d8d29fc, gbos-vm's patch, `patches/cocoaspice-frame-log.patch` |
| `UTM-beta/UTM.app` | UTM 5.0.9-2, unchanged: QEMU's libraries (glib, spice, pixman, ANGLE, MoltenVK and others) and ROM files are used from there | Apache-2.0; each library its own | its [release](https://github.com/utmapp/UTM/releases/tag/v5.0.9-2); `patches/sources` there lists the source of every library |
| `tools/erofs` | erofs-utils 1.9.4 | GPL-2.0-or-later; its library also Apache-2.0 | `inputs.tsv` |
| `tools/e2fsprogs` | e2fsprogs 1.47.4 | GPL-2.0-only; parts LGPL-2.0, BSD, MIT | `inputs.tsv` |
| `tools/lz4` | lz4 1.11.1 | program GPL-2.0-or-later, library BSD-2-Clause | `inputs.tsv` |
| `tools/pkgconf` | pkgconf 2.5.1 | ISC | `inputs.tsv` |
| `toolchain/`, `env/` | CPython 3.14, the Android NDK r28c and adb; meson, ninja, Mako, MarkupSafe, PyYAML, packaging. Used for building; adb also makes your debugging key | each its own; the Android NDK and adb under Google's [SDK licence agreement](https://developer.android.com/studio/terms) | `inputs.tsv`, `build/python.lock` |
| `vendor/tools/guest_graphics_memfd_policy` | gbos-vm's policy tool with our rules, linked with libsepol 3.11 | MIT, libsepol LGPL-2.1-or-later | gbos-vm, `disk/make-vendor.py`, `inputs.tsv` |

**On the Android side**

| File | What it is | Licence | Source |
| --- | --- | --- | --- |
| Mesa's drivers (`libvulkan_virtio.so`, the OpenGL ES libraries) | Mesa 26.2.4 with libdrm 2.4.133 and expat 2.5.0, gbos-vm's patches; the Vulkan driver also with `patches/mesa-yv12.patch` | MIT | `inputs.tsv` |
| `guest-vulkan-probe` | gbos-vm's test program | MIT | gbos-vm |
| the parts of Cuttlefish | Android's open versions of the hardware services: display, sound, Bluetooth, key storage in software. AOSP build 16373615. `libminigbm_gralloc.so` with 14 instructions changed by `disk/patch-minigbm.py` | Apache-2.0 for most, minigbm BSD-3-Clause; the packages carry their own notices | [Android's public build page](https://ci.android.com/builds/submitted/16373615/aosp_cf_arm64_only_phone-userdebug/latest) and the Android Open Source Project |
| its 8 kernel modules | from Linux 6.12.74 | GPL-2.0-only | Android's common kernel, build 15076761, commit 3ec022196c4e |
| `kernel.Image`, `initrd.img`, `googlebook.raw` | made from Google's recovery file; the kernel is Linux, GPL-2.0-only | Google's terms for the rest | yours, from dl.google.com; this project never passes it on |
