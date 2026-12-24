#!/usr/bin/env bash
# Build a Googlebook USB image for one device profile (default profiles/kano) from a lapis base image (base/build-base.sh output).
# Required env: GBOS_BASE GBOS_INITRD GBOS_OUT GBOS_OTATOOLS GBOS_AVB_KEY GBOS_INPUTS (builder/fetch-inputs.sh <dir>;
# GBOS_FIRMWARE and GBOS_AUDIO_SRC default to <dir>/firmware and <dir>/audio-src, a linux-firmware tree with the
# pinned versions such as Arch's /usr/lib/firmware also works as GBOS_FIRMWARE).
# The final image has a .build-record.json unsigned self-report: incomplete input coverage,
# pristine NOT_PROVEN; it is neither authentication nor permission to write.
# Optional: GBOS_PROFILE (profiles/kano; every model-specific value is in <profile>/profile.toml), GBOS_ADB_PUBKEY (opt-in
# network adb, an adbkey.pub), GBOS_DEFAULT_ENTRY (lapis-quiet.conf), GBOS_LOADER_EDITOR (no), GBOS_IMAGE_NAME (the
# profile's model.image_name, googlebook-kano.img for KANO), GBOS_QEMU, GBOS_QEMU_LIB,
# GBOS_OVMF_CODE, GBOS_OVMF_VARS, GBOS_QEMU_SECONDS (200), GBOS_ALLOW_FIRMWARE_DRIFT=1, GBOS_SKIP_SPACE_CHECK=1,
# GBOS_SKIP_SELFTEST=1 (no KVM, e.g. Docker on macOS: the image is built but NOT booted in QEMU).
# APK/APEX validation requires zipalign with -P support: GBOS_ZIPALIGN, otherwise
# <GBOS_OTATOOLS>/bin/zipalign (base/build-base.sh fetches it with the other otatools) or PATH.
# GBOS_KMOD_AC=<ac.ko from builder/kmod/build-ac.sh>: required when the profile lists kmods = ["ac"] (KANO does: the ACPI
# AC adapter driver, so Android shows the charger); install/install.sh builds it.
# GBOS_KMOD_WAKEFILTER=<gbos_wakefilter.ko from builder/kmod/build-gbos_wakefilter.sh>: required when the profile lists
# kmods "gbos_wakefilter" (KANO does: dark resumes stay dark); install/install.sh builds it with ac.ko.
# A profile with display.stack = gop-swiftshader (profiles/generic-x86) needs vulkan.pastel.so (GBOS_GENERIC_PASTEL,
# default <GBOS_INPUTS>/generic/vulkan.pastel.so from builder/fetch-generic-inputs.sh) and builds gbos_efifb.ko from the
# base image's own kernel headers with the pinned Android clang (builder/kmod/build-gbos_efifb.sh; downloaded once to
# GBOS_KMOD_TOOLCHAIN, default <GBOS_INPUTS>/kmod-toolchain; or GBOS_GENERIC_KO=<that pinned gbos_efifb.ko>).
# GBOS_CAMERA_OVERLAY=<the out/vendor directory of builder/camera/build-libcamera.sh>: the built-in camera (KANO: IPU6 +
# OV2740, upstream libcamera HAL); opt-in until proven on the hardware, required when the profile says camera.libcamera = true.
# profiles/amd-hx370 (native amdgpu) refuses to build unless GBOS_DEV_KERNEL_DIR is the Track 2 self-built GKI
# and that directory contains modules/amdgpu.ko. Stock lapis has no amdgpu.
# A profile with [gralloc] (amd-hx370) also needs GBOS_MINIGBM (default <GBOS_INPUTS>/amd-hx370/libminigbm_gralloc.so
# from tools/minigbm/build-libminigbm-gralloc.sh). Its sha256 must match gralloc.sha256. Profiles without the table
# (kano, generic-x86) do not read that file.
# GBOS_CX34_AUDIO=1: experimental CX34 (brya/mithrax) DRAS config (sof-rt5682) and kernel parameter
# snd_sof_intel_hda_generic.dmic_num=4 (MrChromebox ACPI has no NHLT, so SOF cannot see the DMIC count).
# Unset or 0 keeps audio_default.xml on sof-nau8825 and the KANO command line byte-identical.
# Not verified on CX34 hardware; dmic_num=4 is only the #15 tester's report.
# GBOS_USB_SMOKE=1: isolated, mandatory-QEMU KANO backlight trial with fresh GPT GUIDs; see usb_smoke.py.
# GBOS_ANDROID_MODEL=profile: experimental product model correction, KANO and Google build 16658739 only.
# GBOS_EMPTY_SLOT_B=1: experimental, leaves out the 4.4 GB of Google's system_b that our images don't use (default off).
# Slot b before the first update: it stops at the AVB check, no loop, a power cycle starts slot a. No menu entry offers
# slot b, and an image built without this option does the same.
# GBOS_SETUP_PIN_SKIP=1: optional normal setup Skip button; requires that model correction (default off).
# GBOS_EC: ChromeOS EC features. Unset on KANO is typec (USB-C USB3/DisplayPort), the default image.
# Unset on any other profile is no features. GBOS_EC=none or an explicit empty value opts out (EC unreachable).
# Also: sensors (accelerometers -> auto-rotate), buttons (side volume keys), a comma list of those,
# or exactly drain (experimental: transport/core only). drain,sensors and any duplicate or empty item
# are refused. Feature values are KANO only. See docs/SAFETY.md.
# GBOS_TEST_AUTOOFF (developer-only; install/install.sh refuses it): empty = off. Otherwise seconds 60..7200.
# A TEST image powers off only when /vendor/etc/kano-autooff.nonce and /data/kano-autooff.nonce are the same
# 33 bytes (32 lowercase hex + LF). The session copies <out>/image/autooff.nonce onto the stick userdata
# before that boot and deletes it afterwards. QEMU has no /data nonce, so the self-test stays on.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
die() { echo "build.sh: $*" >&2; exit 2; }
# none (explicit opt-out), exactly "drain", or sensors|typec|buttons with no duplicates and no empty items.
# drain is exclusive: drain,sensors and buttons,drain do not match. Empty is normalized to none before this.
gbos_ec_ok() {
    local ec="$1" n u
    if [ -z "$ec" ] || [ "$ec" = "none" ] || [ "$ec" = "drain" ]; then
        return 0
    fi
    [[ "$ec" =~ ^(sensors|typec|buttons)(,(sensors|typec|buttons))*$ ]] || return 1
    n=$(printf '%s\n' "$ec" | tr ',' '\n' | grep -c .)
    u=$(printf '%s\n' "$ec" | tr ',' '\n' | sort -u | grep -c .)
    [ "$n" = "$u" ]
}
# Opt-in owned-key rebuild: reject invalid policy before output or key writes.
case "${GBOS_APEX_KEYS_EXISTING_ONLY-0}" in
    0|1) ;;
    *) die "GBOS_APEX_KEYS_EXISTING_ONLY must be 0 or 1" ;;
esac
export GBOS_PROFILE="${GBOS_PROFILE:-$HERE/../profiles/kano}"
: "${GBOS_BASE:?}" "${GBOS_INITRD:?}" "${GBOS_OUT:?}" "${GBOS_OTATOOLS:?}" "${GBOS_AVB_KEY:?}"
[ -n "${GBOS_INPUTS:-}" ] || { [ -n "${GBOS_FIRMWARE:-}" ] && [ -n "${GBOS_AUDIO_SRC:-}" ]; } \
    || die "set GBOS_INPUTS (builder/fetch-inputs.sh <dir>), or both GBOS_FIRMWARE and GBOS_AUDIO_SRC"
export GBOS_FIRMWARE="${GBOS_FIRMWARE:-$GBOS_INPUTS/firmware}" GBOS_AUDIO_SRC="${GBOS_AUDIO_SRC:-$GBOS_INPUTS/audio-src}"
python3 -c 'import sys; sys.exit(sys.version_info < (3, 11))' || die "python3 >= 3.11 needed (tomllib, for the device profile)"
python3 "$HERE/lib/devprofile.py" check "$GBOS_PROFILE" || die "device profile $GBOS_PROFILE is not valid"
export GBOS_IMAGE_NAME="${GBOS_IMAGE_NAME:-$(python3 "$HERE/lib/devprofile.py" get "$GBOS_PROFILE" model.image_name)}"
export GBOS_QEMU="${GBOS_QEMU:-/usr/bin/qemu-system-x86_64}"
export GBOS_OVMF_CODE="${GBOS_OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}"
export GBOS_OVMF_VARS="${GBOS_OVMF_VARS:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}"

echo "== preflight"
# USB backlight trial is explicit and never skips either QEMU gate.
python3 - "$HERE/lib" "$GBOS_PROFILE" <<'PYUSB' || exit 2
import os, sys
sys.path.insert(0, sys.argv[1])
import devprofile, usb_smoke
import empty_slot_b, product_model
try:
    usb_smoke.validate_options(devprofile.load(sys.argv[2]), os.environ)
    product_model.validate_options(devprofile.load(sys.argv[2]), os.environ)
    empty_slot_b.enabled(os.environ)
except (ValueError, OSError) as exc:
    sys.exit(str(exc))
PYUSB
if [ "${GBOS_USB_SMOKE:-}" = 1 ]; then
    command -v sgdisk >/dev/null || die "USB smoke requires sgdisk to regenerate GPT GUIDs"
fi
[[ "$GBOS_IMAGE_NAME" =~ ^[A-Za-z0-9][A-Za-z0-9._-]*\.img$ ]] || die "GBOS_IMAGE_NAME must be a plain file name ending in .img"
# Unset on KANO is typec. Unset elsewhere, GBOS_EC=none, and an explicit empty value are no EC features.
# Same rule as install/install.sh and builder/vendor.sh. Do this before ${GBOS_EC:-} collapses unset and empty.
gbos_ec_model=$(python3 "$HERE/lib/devprofile.py" get "$GBOS_PROFILE" model.id)
if [ -z "${GBOS_EC+x}" ]; then
    if [ "$gbos_ec_model" = kano ]; then export GBOS_EC=typec; else export GBOS_EC=none; fi
elif [ -z "$GBOS_EC" ]; then
    export GBOS_EC=none
fi
gbos_ec_ok "$GBOS_EC" \
    || die "GBOS_EC must be empty, none, drain, or a comma list of sensors, typec, buttons"
if [ "$GBOS_EC" != none ]; then
    [ "$gbos_ec_model" = kano ] || die "GBOS_EC is audited for the KANO only"
    if [ "$GBOS_EC" = drain ]; then
        echo "NOTE: GBOS_EC=drain: exclusive experimental KANO-only value (docs/SAFETY.md)"
    else
        echo "NOTE: GBOS_EC=$GBOS_EC: this image lets audited EC drivers talk to the EC (docs/SAFETY.md)"
    fi
else
    echo "NOTE: GBOS_EC=none: the EC stays unreachable (KANO default is typec; docs/SAFETY.md)"
fi
# Empty = off. A non-empty value must be an integer 60..7200 (canonical decimal, no leading zeros).
# Check the text before any arithmetic: bash wraps 2^64+60 to 60, and 10#0060 becomes 60.
# Validate the optional module independently at each entry point.
python3 - "$HERE/lib" "$GBOS_PROFILE" "$HERE" <<'PYKBD' || exit 2
import os, sys
sys.path.insert(0, sys.argv[1])
import devprofile
try:
    devprofile.check_kbd_backlight_inputs(devprofile.load(sys.argv[2]), os.environ.get("GBOS_EC", ""), os.environ, sys.argv[3])
except (ValueError, OSError) as exc:
    sys.exit(str(exc))
PYKBD
if [ -n "${GBOS_TEST_AUTOOFF:-}" ]; then
    [[ "$GBOS_TEST_AUTOOFF" =~ ^[1-9][0-9]{1,3}$ ]] \
        || die "GBOS_TEST_AUTOOFF must be empty or an integer 60..7200, not $GBOS_TEST_AUTOOFF"
    [ "$GBOS_TEST_AUTOOFF" -ge 60 ] && [ "$GBOS_TEST_AUTOOFF" -le 7200 ] \
        || die "GBOS_TEST_AUTOOFF must be empty or an integer 60..7200, not $GBOS_TEST_AUTOOFF"
    export GBOS_TEST_AUTOOFF
    echo "NOTE: GBOS_TEST_AUTOOFF=$GBOS_TEST_AUTOOFF: TEST image powers off only if /data/kano-autooff.nonce matches the vendor nonce"
fi
if [ -e "$GBOS_OUT" ] && [ -n "$(ls -A "$GBOS_OUT")" ]; then die "GBOS_OUT ($GBOS_OUT) must be a new or empty directory"; fi
for f in "$GBOS_BASE" "$GBOS_INITRD" "$GBOS_AVB_KEY"; do [ -f "$f" ] || die "missing file: $f"; done
if [ "${GBOS_SKIP_SELFTEST:-}" != 1 ]; then
    for f in "$GBOS_OVMF_CODE" "$GBOS_OVMF_VARS"; do [ -f "$f" ] || die "missing file: $f"; done
fi
[ -d "$GBOS_FIRMWARE" ] || die "GBOS_FIRMWARE is not a directory: $GBOS_FIRMWARE"
if grep -qx ac <<< "$(python3 "$HERE/lib/devprofile.py" kmods "$GBOS_PROFILE")"; then
    [ -n "${GBOS_KMOD_AC:-}" ] || die "the profile ships ac.ko: set GBOS_KMOD_AC (builder/kmod/build-ac.sh <work dir> <out dir> builds it)"
    [ -f "$GBOS_KMOD_AC" ] || die "GBOS_KMOD_AC is not a file: $GBOS_KMOD_AC"
fi
if grep -qx gbos_wakefilter <<< "$(python3 "$HERE/lib/devprofile.py" kmods "$GBOS_PROFILE")"; then
    [ -n "${GBOS_KMOD_WAKEFILTER:-}" ] || die "the profile ships gbos_wakefilter.ko: set GBOS_KMOD_WAKEFILTER (builder/kmod/build-gbos_wakefilter.sh <work dir of build-ac.sh> <out dir> builds it)"
    [ -f "$GBOS_KMOD_WAKEFILTER" ] || die "GBOS_KMOD_WAKEFILTER is not a file: $GBOS_KMOD_WAKEFILTER"
fi
if [ -n "${GBOS_CAMERA_OVERLAY:-}" ]; then
    [ -d "$GBOS_CAMERA_OVERLAY" ] && [ -f "$GBOS_CAMERA_OVERLAY/../SHA256SUMS" ] \
        || die "GBOS_CAMERA_OVERLAY must be the out/vendor directory of builder/camera/build-libcamera.sh (with ../SHA256SUMS): $GBOS_CAMERA_OVERLAY"
    export GBOS_CAMERA_OVERLAY
fi
MODEL=$(python3 "$HERE/lib/devprofile.py" get "$GBOS_PROFILE" model.id)
if [ "$MODEL" = amd-hx370 ]; then
    [ -n "${GBOS_DEV_KERNEL_DIR:-}" ] || die "profiles/amd-hx370 needs the self-built Track 2 GKI: set GBOS_DEV_KERNEL_DIR (stock lapis has no amdgpu)"
fi
if [ "$MODEL" = rog-ally ]; then
    [ -n "${GBOS_DEV_KERNEL_DIR:-}" ] || die "rog-ally needs the self-built Track 2 GKI: set GBOS_DEV_KERNEL_DIR (stock lapis lacks Ally drivers)"
fi
if [ -n "${GBOS_DEV_KERNEL_DIR:-}" ]; then
    [ -d "$GBOS_DEV_KERNEL_DIR" ] && [ -f "$GBOS_DEV_KERNEL_DIR/bzImage" ] && [ -d "$GBOS_DEV_KERNEL_DIR/modules" ] \
        && [ -f "$GBOS_DEV_KERNEL_DIR/modules/modules.dep" ] && compgen -G "$GBOS_DEV_KERNEL_DIR/modules/*.ko" >/dev/null \
        || die "GBOS_DEV_KERNEL_DIR must be a directory with bzImage, modules/*.ko, and modules/modules.dep: $GBOS_DEV_KERNEL_DIR"
    if [ "$MODEL" = amd-hx370 ]; then
        [ -f "${GBOS_DEV_KERNEL_DIR}/modules/amdgpu.ko" ] || die "GBOS_DEV_KERNEL_DIR has no modules/amdgpu.ko (profiles/amd-hx370 needs the Track 2 amdgpu module)"
    fi
    python3 "$HERE/lib/devprofile.py" check-kconfig "$GBOS_PROFILE" "$GBOS_DEV_KERNEL_DIR" \
        || die "GBOS_DEV_KERNEL_DIR failed the kernel .config safety gate: $GBOS_DEV_KERNEL_DIR"
    echo "WARNING: GBOS_DEV_KERNEL_DIR=$GBOS_DEV_KERNEL_DIR: developer-only self-built kernel + modules override"
    export GBOS_DEV_KERNEL_DIR
fi
STACK=$(python3 "$HERE/lib/devprofile.py" get "$GBOS_PROFILE" display.stack)
if [ "$STACK" = gop-swiftshader ]; then
    export GBOS_GENERIC_PASTEL="${GBOS_GENERIC_PASTEL:-${GBOS_INPUTS:-}/generic/vulkan.pastel.so}"
    [ -f "$GBOS_GENERIC_PASTEL" ] || die "this profile needs vulkan.pastel.so: run builder/fetch-generic-inputs.sh <inputs dir> or set GBOS_GENERIC_PASTEL"
    if [ -n "${GBOS_GENERIC_KO:-}" ]; then [ -f "$GBOS_GENERIC_KO" ] || die "GBOS_GENERIC_KO not found: $GBOS_GENERIC_KO"
    else for c in curl lz4 xz tar; do command -v "$c" >/dev/null || die "the gbos_efifb.ko build needs $c (or set GBOS_GENERIC_KO)"; done; fi
fi
AUDIO_LIST=$(python3 "$HERE/lib/devprofile.py" get "$GBOS_PROFILE" audio.sources)
[ -z "$AUDIO_LIST" ] || [ -f "$GBOS_PROFILE/$AUDIO_LIST" ] || die "GBOS_PROFILE has no $AUDIO_LIST: $GBOS_PROFILE"
[ -d "$GBOS_AUDIO_SRC" ] || die "GBOS_AUDIO_SRC is not a directory: $GBOS_AUDIO_SRC"
if [ "$MODEL" = amd-hx370 ]; then
    # Local hashed inputs. tools/mesa/build-radv.sh produces the three RADV files (not committed) for the
    # experimental native entry; vulkan.pastel.so and gbos_efifb.ko are the same pins as profiles/generic-x86,
    # staged for the default "Googlebook AMD HX370 safe" boot entry (no runtime native->safe fallback).
    export GBOS_RADV="${GBOS_RADV:-${GBOS_INPUTS:-}/amd-hx370/vulkan.radeon.so}"
    export GBOS_RADV_PROBE="${GBOS_RADV_PROBE:-${GBOS_INPUTS:-}/amd-hx370/radv-probe}"
    export GBOS_RADV_VKPROP="${GBOS_RADV_VKPROP:-${GBOS_INPUTS:-}/amd-hx370/libvkprop.so}"
    export GBOS_GENERIC_PASTEL="${GBOS_GENERIC_PASTEL:-${GBOS_INPUTS:-}/generic/vulkan.pastel.so}"
    export GBOS_GENERIC_KO="${GBOS_GENERIC_KO:-${GBOS_INPUTS:-}/generic/gbos_efifb.ko}"
    for f in "$GBOS_RADV" "$GBOS_RADV_PROBE" "$GBOS_RADV_VKPROP" "$GBOS_GENERIC_PASTEL" "$GBOS_GENERIC_KO"; do
        [ -f "$f" ] || die "profiles/amd-hx370 needs $(basename "$f") at $f (tools/mesa/build-radv.sh, builder/fetch-generic-inputs.sh, builder/kmod/build-gbos_efifb.sh)"
    done
    # [gralloc] is optional even on this model. Exit 3 means the table is absent.
    # Any other failure is a broken profile load, not "no table".
    gralloc_rc=0
    gralloc_msg=$(python3 -c 'import sys
sys.path.insert(0, sys.argv[1])
try:
    import devprofile
    p = devprofile.load(sys.argv[2])
except Exception as exc:
    sys.stderr.write("profile load failed: %s\n" % exc)
    sys.exit(1)
sys.exit(0 if p.get("gralloc") else 3)
' "$HERE/lib" "$GBOS_PROFILE" 2>&1) || gralloc_rc=$?
    if [ "$gralloc_rc" -eq 0 ]; then
        export GBOS_MINIGBM="${GBOS_MINIGBM:-${GBOS_INPUTS:-}/amd-hx370/libminigbm_gralloc.so}"
        # Same rule as builder/lib/gralloc.py: a symlink is refused before the hash, including a link
        # onto the build output. [ -f ] follows links, so the symlink test has to come first.
        [ ! -L "$GBOS_MINIGBM" ] || die "GBOS_MINIGBM is a symlink: $GBOS_MINIGBM"
        [ -f "$GBOS_MINIGBM" ] || die "profile gralloc needs libminigbm_gralloc.so at $GBOS_MINIGBM (see the git repo tools/minigbm/build-libminigbm-gralloc.sh)"
        want=$(python3 "$HERE/lib/devprofile.py" get "$GBOS_PROFILE" gralloc.sha256)
        got=$(python3 -c 'import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest())' "$GBOS_MINIGBM")
        [ "$got" = "$want" ] || die "GBOS_MINIGBM sha256 ${got} differs from profile gralloc.sha256 ${want}"
    elif [ "$gralloc_rc" -ne 3 ]; then
        die "could not read [gralloc] from $GBOS_PROFILE${gralloc_msg:+: $gralloc_msg}"
    fi
fi
for c in python3 mcopy mtype mdir zstd sha256sum cp readlink cmp; do command -v "$c" >/dev/null || die "missing command: $c"; done
PATCH_IFMA=$(python3 "$HERE/lib/devprofile.py" get "$GBOS_PROFILE" cpu_compat.patch_ifma)
APEX_KEY_INFO=""
if [ "$PATCH_IFMA" = true ]; then
    command -v openssl >/dev/null || die "missing command: openssl (cpu_compat.patch_ifma = true)"
    export GBOS_APEX_KEYS_DIR="${GBOS_APEX_KEYS_DIR:-$(dirname "$GBOS_AVB_KEY")/apex-keys}"
fi
if [ "${GBOS_SKIP_SELFTEST:-}" = 1 ]; then
    echo "WARNING: GBOS_SKIP_SELFTEST=1: the image will NOT be booted in QEMU before you write it"
else
    [ -x "$GBOS_QEMU" ] || die "QEMU not executable: $GBOS_QEMU (set GBOS_QEMU)"
    [ -r /dev/kvm ] && [ -w /dev/kvm ] || die "/dev/kvm is not usable by $(id -un) (the QEMU self-test needs KVM; without it set GBOS_SKIP_SELFTEST=1)"
fi
for b in avbtool mkfs.erofs fsck.erofs; do [ -x "$GBOS_OTATOOLS/bin/$b" ] || die "otatools lacks bin/$b"; done
LD_LIBRARY_PATH="$GBOS_OTATOOLS/lib64" "$GBOS_OTATOOLS/bin/avbtool" update_partition_descriptor --help >/dev/null 2>&1 \
    || die "this avbtool has no update_partition_descriptor (use the otatools from base/build-base.sh, AOSP build 16373615)"
head -c 64 "$GBOS_AVB_KEY" | grep -q "PRIVATE KEY" || die "GBOS_AVB_KEY is not a PEM private key"
# Repeat external-tool identity checks before any output-tree/image mutation.
if [ "$(python3 "$HERE/lib/devprofile.py" get "$GBOS_PROFILE" cpu_compat.patch_ally_bootstrap)" = true ]; then
    python3 -B -c \
        'import sys,json; sys.path.insert(0,sys.argv[1]); import devprofile,ifma; print(json.dumps(ifma.microdroid_preflight(devprofile.load(sys.argv[2]),sys.argv[3]),sort_keys=True,separators=(",",":")))' \
        "$HERE/lib" "$GBOS_PROFILE" "$GBOS_OTATOOLS" || die "Ally Microdroid preflight failed"
fi
if [ "$(python3 "$HERE/lib/devprofile.py" get "$GBOS_PROFILE" services.readonly_update_engine)" = true ]; then
    python3 -B -c 'import sys; sys.path.insert(0, sys.argv[1]); import readonly_update_engine; readonly_update_engine.checked_shim()' "$HERE/lib" \
        || die "read-only update engine binary missing or mismatched"
fi
mkdir -p "$GBOS_OUT"
if [ "${GBOS_SKIP_SPACE_CHECK:-}" != 1 ]; then
    free=$(df -Pk "$GBOS_OUT" | awk 'NR==2 {print $4}')
    [ "$free" -ge $((45 * 1024 * 1024)) ] || die "less than 45 GB free under $GBOS_OUT (two 19 GB images plus work files; GBOS_SKIP_SPACE_CHECK=1 on a reflink filesystem)"
fi
avail=$(awk '/^MemAvailable:/ {print $2}' /proc/meminfo)
[ "${GBOS_SKIP_SELFTEST:-}" = 1 ] || [ "$avail" -ge $((9 * 1024 * 1024)) ] || echo "warning: under 9 GB of free memory; the QEMU self-test gives the guest 8 GB"
if [ "$PATCH_IFMA" = true ]; then
    APEX_KEY_INFO=$(python3 -c 'import sys; sys.path.insert(0, sys.argv[1]); import ifma; ifma.ensure_apex_keys_for_startup()' "$HERE/lib")
    printf '%s\n' "$APEX_KEY_INFO"
    printf '%s\n' "$APEX_KEY_INFO" > "$GBOS_OUT/build-info.txt"
fi

if [ "$STACK" = gop-swiftshader ] && [ -z "${GBOS_GENERIC_KO:-}" ]; then
    echo "== gbos_efifb.ko against the base image's own kernel headers and export CRCs"
    python3 "$HERE/kmod/prepare.py" "$GBOS_BASE" "$GBOS_OTATOOLS" "$GBOS_OUT/kmod" || die "kernel headers/CRCs from the base image"
    bash "$HERE/kmod/build-gbos_efifb.sh" "$GBOS_OUT/kmod/kh" "$GBOS_OUT/kmod/symvers.txt" "$GBOS_OUT/kmod/gbos_efifb.ko" \
        "${GBOS_KMOD_TOOLCHAIN:-${GBOS_INPUTS:-$GBOS_OUT}/kmod-toolchain}" || die "gbos_efifb.ko build"
fi
[ "$STACK" != gop-swiftshader ] || export GBOS_GENERIC_KO="${GBOS_GENERIC_KO:-$GBOS_OUT/kmod/gbos_efifb.ko}"
echo "== pci-stub.ko from the base image vendor_dlkm"
X="$GBOS_OUT/extract"; mkdir -p "$X"
python3 "$HERE/lib/lp-dump.py" "$GBOS_BASE" "$X" vendor_dlkm_a
LD_LIBRARY_PATH="$GBOS_OTATOOLS/lib64" "$GBOS_OTATOOLS/bin/fsck.erofs" --extract="$X/vendor_dlkm" --overwrite "$X/vendor_dlkm_a.img" >/dev/null
export GBOS_PCI_STUB_KO="$X/vendor_dlkm/lib/modules/pci-stub.ko"
[ -s "$GBOS_PCI_STUB_KO" ] || { echo "pci-stub.ko missing in the base image"; exit 1; }

echo "== stage 1: vendor (log: $GBOS_OUT/vendor.log)"
if ! bash "$HERE/vendor.sh" > "$GBOS_OUT/vendor.log" 2>&1; then
    tail -n 30 "$GBOS_OUT/vendor.log"; echo "stage 1 failed"; exit 1
fi
grep -q "^vendor tree ok$" "$GBOS_OUT/vendor.log" || { tail -n 30 "$GBOS_OUT/vendor.log"; echo "stage 1 ended without 'vendor tree ok'"; exit 1; }
# Record only residuals actually accepted by the completed vendor/system scan.
if [ "$PATCH_IFMA" = true ]; then
    awk '/^ifma residual accepted: / && !seen[$0]++' "$GBOS_OUT/vendor.log" | tee -a "$GBOS_OUT/build-info.txt"
fi
grep -E '^(firmware check:|firmware report-only:|OPTIONAL firmware:|UNUSED firmware rule:)' "$GBOS_OUT/vendor.log"

echo "== verify APK/APEX alignment in every shipped partition"
python3 "$HERE/lib/container_alignment.py" --image "$GBOS_OUT/vendor/stage-vendor.img" \
    --otatools "$GBOS_OTATOOLS" > "$GBOS_OUT/container-alignment.log" 2>&1 \
    || { cat "$GBOS_OUT/container-alignment.log"; die "APK/APEX alignment gate failed"; }
cat "$GBOS_OUT/container-alignment.log"

echo "== stage 2: image + QEMU self-tests (about 8 minutes; log: $GBOS_OUT/image.log)"
if ! python3 "$HERE/image.py" > "$GBOS_OUT/image.log" 2>&1; then
    grep -E '^(PASS|FAIL|NOT_RUN) ' "$GBOS_OUT/image.log" || true
    tail -n 20 "$GBOS_OUT/image.log"; echo "stage 2 failed"; exit 1
fi
grep -E '^(PASS|FAIL|SKIP|NOT_RUN) |sha256 [0-9a-f]{64}$|^IMAGE OK' "$GBOS_OUT/image.log"
