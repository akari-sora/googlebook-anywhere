#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# The runner's command for QEMU, without starting anything: `gbos-run --print` on a folder of empty files. Compiles host/gbos-run.c.
# GBOS_MAC_DIR: another mac/ (mutate.py).
set -uo pipefail
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd); MAC=${GBOS_MAC_DIR:-$ROOT/mac}
T=$(mktemp -d "${TMPDIR:-/tmp}/gbos-mac-run.XXXXXX"); T=$(cd "$T" && pwd); trap 'echo "the test files are in $T"' EXIT
pass=0; fail=0; out=''
check() { if eval "$2"; then echo "PASS $1"; pass=$((pass + 1)); else echo "FAIL $1 ($2)"; fail=$((fail + 1)); tail -5 <<< "$out" | sed 's/^/    /'; fi; }
has() { grep -qF -- "$1" <<< "$out"; }
W=$T/work; mkdir -p "$W/host" "$W/image" "$W/UTM-beta/UTM.app/Contents"/{Frameworks,Resources/qemu}
xcrun clang -framework IOKit -O1 -Wall -o "$W/host/gbos-run" "$MAC/host/gbos-run.c" || { echo "gbos-run.c does not compile"; exit 1; }
touch "$W"/host/{qemu-interop,qemu-aarch64-softmmu,virgl_render_server,libvirglrenderer.1.dylib} "$W"/image/{googlebook.raw,initrd.img,kernel.Image}; echo "console=ttyAMA0" > "$W/image/cmdline.txt"
chmod +x "$W"/host/{qemu-interop,virgl_render_server}; chmod 600 "$W"/image/*
i=0
# shellcheck disable=SC2034  # rc is read inside the quoted conditions of the checks
run() { i=$((i + 1)); out=$(env -i PATH="$PATH" HOME="$T" TMPDIR="$T" "${WITH[@]}" "$W/host/gbos-run" "$W" "t$i" --print "$@" 2>&1); rc=$?; }
WITH=(X=1); run; check "prints a command" '[ $rc = 0 ] && has "console=ttyAMA0" && has virtio-gpu-gl-pci'
check "no port leads into the guest" '[ $rc = 0 ] && has "user,id=googlebooknet" && ! has hostfwd'
check "the control sockets are files, not ports" '! grep -E "^(tcp|telnet|vnc|0\.0\.0\.0)" <<< "$out" && has "unix:qmp.sock"'
check "the fast start is the default" 'has gbos_init=fast && has gbos_tpm0=none && has gbos_bootanim=off && has gbos_power=early && has id=soundbus'
check "guest suspend guard is on by default" 'has gbos_idle=guard'
check "no secret and no link for a helper" '[ $rc = 0 ] && ! has gbos_token && ! has 27183'
check "4 GB and 6 processors" 'grep -qx 4096 <<< "$out" && has "cpus=6,"'
for s in "IDLE_GUARD gbos_idle=guard" "TPM0_PLACEHOLDER gbos_tpm0=none" "NO_BOOTANIM gbos_bootanim=off" "EARLY_POWER gbos_power=early" "SOUND_BUS id=soundbus"; do set -- $s; WITH=("GB_HVF_$1=0"); run; check "switch back: $1" "[ \$rc = 0 ] && ! has $2"; done
WITH=(GB_HVF_FAST_INIT=0); run; check "switch back: FAST_INIT" 'has gbos_init=wait && ! has gbos_init=fast && ! has usbhid.quirks'
WITH=(X=1); run --display 1920x1080 --memory 6144 --cpus 8; check "screen, memory, processors" 'has xres=1920 && has yres=1080 && grep -qx 6144 <<< "$out" && has "cpus=8,"'
run --offline; check "offline" '[ $rc = 0 ] && ! has usb-net'
run --adb-port 15555; check "adb only on this Mac" 'has "hostfwd=tcp:127.0.0.1:15555-:5555"'
run --adb-port 80; check "a port for administrators is refused" '[ $rc != 0 ]'
run --adb-port 15555 --offline; check "adb without a network is refused" '[ $rc != 0 ]'
rm "$W/image/kernel.Image"; run; check "a missing part is named" '[ $rc != 0 ] && has kernel.Image'
echo "$pass passed, $fail failed"; [ $fail = 0 ]
