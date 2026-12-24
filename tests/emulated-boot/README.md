# Boot an image without KVM

`tests/harness` and `selftest.sh` need an x86 Linux host with KVM. This folder boots a finished image on any Linux host,
also ARM, with a CPU made in software. It answers "does it start, and what does Android say about itself". It is far too slow for
any speed number, and nothing here is a replacement for the KVM self-test.

Android's native code for this device uses GFNI, AVX-VNNI and 256-bit VPCLMULQDQ. QEMU 11.2.0 does not have them in its software
CPU (TCG) and Android stops on an illegal instruction. The patch adds them; `isa-test.c` checks them against a bit-by-bit
model and known values, and that they stay absent on a CPU model without them.

```sh
# once: compiler, ninja, meson, glib, pixman, libslirp, libaio, an x86-64 cross compiler (gcc-x86-64-linux-gnu), ovmf, adb
tests/emulated-boot/build-qemu.sh ~/qemu-emulated-boot

# an image with a picture in QEMU, adb and the serial log
GBOS_PROFILE=$PWD/profiles/generic-x86 GBOS_DEFAULT_ENTRY=lapis-debug.conf \
  install/install.sh --work W --adb-pubkey KEY.pub --no-selftest

B=tests/emulated-boot/boot.py
$B start W/build/image/googlebook-generic-x86.img RUN --trace
$B wait RUN --key KEY                 # about 7 minutes with 10 CPUs
$B shot RUN screen.png
$B io RUN W/build/image/googlebook-generic-x86.img system_b
$B stop RUN; $B start ... RUN         # the same disk again
```

- The image file is only read. What the guest writes is in `RUN/disk.qcow2`.
- The guest has no network except adb on the host's loopback address.
- The KANO image starts but shows no picture here: it wants its own GPU.
- The guest must not go to sleep: it does not come back. S3 and S4 are off, and a key without effect is pressed every 12 seconds.
- Use an adb port outside 5555 to 5585. adb looks for emulators there by itself and gets in the way.
- `io` counts disk commands, so it shows what was read from the disk, not what came from the page cache.

`qemu-11.2.0-gfni-vnni.patch` changes files of QEMU and is under their licences (GPL-2.0-or-later, LGPL-2.1-or-later).
