#!/usr/bin/env bash
# One command from Google's official lapis recovery image to a KANO USB image, as a normal user (no sudo):
#   1. download the official recovery zip (or use --zip) and check its SHA-256
#   2. base/build-base.sh: the intermediate base image (software KeyMint, signed with your own AVB key); it is only an
#      input for step 4 and does not boot on the KANO by itself
#   3. builder/fetch-inputs.sh: pinned linux-firmware / sof-bin files and the ChromeOS audio configuration; the profile's
#      extra kernel modules (KANO: ac.ko and gbos_wakefilter.ko, builder/kmod/build-ac.sh and build-gbos_wakefilter.sh, from
#      the pinned kernel source and toolchain)
#   4. builder/build.sh: the KANO image plus its QEMU self-tests
# Then write it with: sudo install/write-usb.sh <image> /dev/disk/by-id/usb-...
#
# usage: install/install.sh --work DIR [--zip recovery.zip] [--key avb-rsa4096.pem] [--adb-pubkey ~/.android/adbkey.pub]
#                           [--skip-space-check] [--no-selftest] [--update] [--no-update-check]
#        install/install.sh --check-host [--no-selftest]     only: does this computer have everything? Nothing is downloaded
# GBOS_CACHE=DIR keeps the recovery zip once per machine as DIR/sha256/<SHA-256> for every --work dir (see step 1).
# A finished base or image in DIR is reused only when everything that made it is the same: the files under base/,
# builder/ and the profile (also uncommitted ones), the keys, and the settings, including the GBOS_* variables that
# builder/build.sh reads (GBOS_DEFAULT_ENTRY, GBOS_LOADER_EDITOR, ...). Otherwise it stops and says what to delete.
# The AVB key that signs the images is kept in DIR/keys/vbmeta.pem as well (copied from DIR/base/keys after the first
# base build): an installed system can only be updated by images signed with its key, so a rebuilt base uses it again.
# --update (install/update.sh): a base or build made from other sources or settings is moved to DIR/base.prev or
# DIR/build.prev instead of stopping, and the new one is built with the kept key.
# The final summary notes a newer Google build or project release (install/check-updates.py --hint, never fails the
# install); --no-update-check or GBOS_NO_UPDATE_CHECK=1 skips it, and it is silent when CI is set.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
die() { echo "install.sh: $*" >&2; exit 2; }
# This installer cache does not support the isolated USB trial. Use builder/build.sh directly.
[ -z "${GBOS_USB_SMOKE:-}" ] || die "GBOS_USB_SMOKE is unsupported by install.sh; use builder/build.sh directly"
# Opt-in owned-key rebuild: reject invalid policy before output or key writes.
case "${GBOS_APEX_KEYS_EXISTING_ONLY-0}" in
    0|1) ;;
    *) die "GBOS_APEX_KEYS_EXISTING_ONLY must be 0 or 1" ;;
esac
# Developer-only. A release install never powers itself off; pass this only to builder/build.sh for a TEST image.
if [ -n "${GBOS_TEST_AUTOOFF:-}" ]; then
    die "GBOS_TEST_AUTOOFF is developer-only (TEST images); install.sh does not accept it"
fi
# the Google build and its pins (base/builds/<build>.sh; GBOS_LAPIS_BUILD selects one, default 16452207)
LAPIS_BUILD=${GBOS_LAPIS_BUILD:-16452207}
[[ $LAPIS_BUILD =~ ^[0-9]+$ ]] && [ -f "$ROOT/base/builds/$LAPIS_BUILD.sh" ] || die "no pins for Google build '$LAPIS_BUILD' in base/builds"
# plain NAME=value lines (read, not sourced: the pin file also holds bash-4 arrays for base/build-base.sh)
ZIP_URL=$(sed -n 's/^ZIP_URL=//p' "$ROOT/base/builds/$LAPIS_BUILD.sh"); ZIP_SHA256=$(sed -n 's/^ZIP_SHA256=//p' "$ROOT/base/builds/$LAPIS_BUILD.sh")
[[ ${ZIP_SHA256:-} =~ ^[0-9a-f]{64}$ ]] && [[ ${ZIP_URL:-} =~ ^https://dl\.google\.com/ ]] || die "base/builds/$LAPIS_BUILD.sh: odd ZIP_URL or ZIP_SHA256"
log() { printf '\n[%s] == %s\n' "$(date +%H:%M:%S)" "$*"; }

WORK='' ZIP='' KEY='' ADB='' SKIP_SPACE=0 SELFTEST=1 UPDATE=0 CHECK_HOST=0
while [ $# -gt 0 ]; do
    case "$1" in
        --work) [ $# -ge 2 ] || die "--work needs a directory"; WORK=$2; shift 2 ;;
        --zip|--key|--adb-pubkey)
            [ $# -ge 2 ] && [ -f "$2" ] || die "$1: not a file: ${2:-}"
            case "$1" in --zip) ZIP=$2 ;; --key) KEY=$2 ;; *) ADB=$2 ;; esac
            shift 2 ;;
        --skip-space-check) SKIP_SPACE=1; shift ;;
        --no-selftest) SELFTEST=0; shift ;;
        --update) UPDATE=1; shift ;;
        --check-host) CHECK_HOST=1; shift ;;
        --no-update-check) export GBOS_NO_UPDATE_CHECK=1; shift ;;
        -h|--help) sed -n '2,23p' "$0"; exit 0 ;;
        *) die "unknown argument $1 (see --help)" ;;
    esac
done
[ "$CHECK_HOST" = 0 ] || WORK=${WORK:-.}
[ -n "$WORK" ] || die "--work DIR is required (about 80 GB of space)"
[ "$(id -u)" -ne 0 ] || die "run as a normal user; only the final USB write needs root"
[ "$(uname -s)/$(uname -m)" = Linux/x86_64 ] || die "needs Linux on x86_64 (KVM for the self-test)"
mkdir -p "$WORK"; WORK="$(cd "$WORK" && pwd)"

# What the profile's kernel modules are built with (builder/kmod/build-ac.sh). Asked with the host check, so that nobody
# downloads 8 GB first, and again before the modules are built.
need_kernel_tools() {
    local c h d found missing=()
    for c in git make perl flex bison gcc nice xargs base64; do command -v "$c" >/dev/null || missing+=("$c"); done
    # host headers the kernel build compiles against: the C library, libelf (gelf.h), libdw (dwarf.h), OpenSSL
    # (GBOS_HOST_INCLUDE: the include directories looked in; tests point it at a fake tree)
    for h in stdio.h gelf.h dwarf.h openssl/opensslv.h; do
        found=0
        for d in ${GBOS_HOST_INCLUDE:-/usr/include /usr/local/include}; do [ ! -f "$d/$h" ] || found=1; done
        [ "$found" = 1 ] || missing+=("$h")
    done
    if [ ${#missing[@]} -gt 0 ]; then
        echo "missing (to build ac.ko): ${missing[*]}; the kernel build needs these tools and the C library, libelf, libdw (dwarf.h) and OpenSSL headers"
        echo "Arch:          sudo pacman -S --needed git make perl flex bison gcc libelf openssl"
        echo "Debian/Ubuntu: sudo apt install git make perl flex bison gcc libc6-dev libelf-dev libdw-dev libssl-dev"
        echo "Fedora:        sudo dnf install git make perl flex bison gcc glibc-devel elfutils-libelf-devel elfutils-devel openssl-devel"
        exit 2
    fi
}

log "host check"
missing=()
for c in curl python3 lz4 mkfs.fat mmd mcopy mtype mdir openssl sha256sum truncate tar zstd cmp debugfs; do
    command -v "$c" >/dev/null || missing+=("$c")
done
QEMU=${GBOS_QEMU:-$(command -v qemu-system-x86_64 || true)}
[ "$SELFTEST" = 0 ] || [ -n "$QEMU" ] || missing+=(qemu-system-x86_64)
if [ ${#missing[@]} -gt 0 ]; then
    echo "missing: ${missing[*]}"
    echo "Arch:          sudo pacman -S --needed curl python lz4 dosfstools mtools openssl coreutils tar zstd diffutils e2fsprogs qemu-base edk2-ovmf"
    echo "Debian/Ubuntu: sudo apt install curl python3 lz4 dosfstools mtools openssl coreutils tar zstd diffutils e2fsprogs qemu-system-x86 ovmf"
    echo "Fedora:        sudo dnf install curl python3 lz4 dosfstools mtools openssl coreutils tar zstd diffutils e2fsprogs qemu-system-x86 edk2-ovmf"
    exit 2
fi
if [ "$SELFTEST" = 1 ] && [ -z "${GBOS_OVMF_CODE:-}" ]; then
    for pair in /usr/share/edk2/x64/OVMF_CODE.4m.fd:/usr/share/edk2/x64/OVMF_VARS.4m.fd \
                /usr/share/OVMF/OVMF_CODE_4M.fd:/usr/share/OVMF/OVMF_VARS_4M.fd \
                /usr/share/edk2/ovmf/OVMF_CODE.fd:/usr/share/edk2/ovmf/OVMF_VARS.fd \
                /usr/share/OVMF/OVMF_CODE.fd:/usr/share/OVMF/OVMF_VARS.fd; do
        if [ -f "${pair%%:*}" ] && [ -f "${pair##*:}" ]; then GBOS_OVMF_CODE=${pair%%:*}; GBOS_OVMF_VARS=${pair##*:}; break; fi
    done
fi
[ "$SELFTEST" = 0 ] || [ -n "${GBOS_OVMF_CODE:-}" ] || die "OVMF (UEFI for QEMU) not found; install edk2-ovmf/ovmf or set GBOS_OVMF_CODE and GBOS_OVMF_VARS"
if [ "$SELFTEST" = 1 ]; then
    [ -r /dev/kvm ] && [ -w /dev/kvm ] || die "/dev/kvm is not usable by $(id -un) (add yourself to the kvm group; without KVM use --no-selftest)"
else
    echo "WARNING: --no-selftest: the image will NOT be booted in QEMU before you write it"
fi
if [ "$SKIP_SPACE" != 1 ]; then
    free=$(df -Pk "$WORK" | awk 'NR==2 {print $4}')
    [ "$free" -ge $((80 * 1024 * 1024)) ] || die "less than 80 GB free in $WORK (--skip-space-check if most of it is already built)"
fi
# what only this profile needs (one that is not valid is refused in step 3, with the reason)
profile_says() { python3 "$ROOT/builder/lib/devprofile.py" "$1" "${GBOS_PROFILE:-$ROOT/profiles/kano}" "${@:2}" 2> /dev/null || true; }
if [ "$(profile_says get display.stack)" = gop-swiftshader ] && ! { command -v unzip && command -v xz; } > /dev/null; then
    echo "missing (for the generic display): unzip and xz"
    echo "Arch, Fedora:  install unzip and xz"
    echo "Debian/Ubuntu: sudo apt install unzip xz-utils"
    exit 2
fi
if [ -z "${GBOS_KMOD_AC:-}" ] && [ ! -f "$WORK/inputs/kmod/ac.ko" ] && grep -qxE 'ac|gbos_wakefilter' <<< "$(profile_says kmods)"; then
    need_kernel_tools
fi
if [ "$CHECK_HOST" = 1 ]; then
    echo "host check: this computer has what the build needs"
    exit 0
fi
export GBOS_QEMU="$QEMU" GBOS_OVMF_CODE="${GBOS_OVMF_CODE:-}" GBOS_OVMF_VARS="${GBOS_OVMF_VARS:-}"
[ "$SELFTEST" = 0 ] || echo "QEMU $GBOS_QEMU, OVMF $GBOS_OVMF_CODE"

# content identity of source directories and files: names and contents of every file except Markdown documents, committed or not
tree_digest() {
    local d
    for d in "$@"; do
        if [ -f "$d" ]; then
            echo "file $d"
            sha256sum < "$d" || die "cannot read $d"
        else
            [ -d "$d" ] || die "missing source directory $d"
            echo "dir $d"
            (cd "$d" && find . -type f ! -name '*.md' ! -name '*.pyc' ! -path '*/__pycache__/*' -print0 \
                | LC_ALL=C sort -z | xargs -0 -r sha256sum) || die "cannot read $d"
        fi
    done | sha256sum | cut -c1-64
}

log "1/4 official recovery zip (7.7 GB)"
# GBOS_CACHE=DIR (optional): one download per machine. The zip is kept as DIR/sha256/<its pinned SHA-256>, and every
# --work directory that pins the same Google build uses that one file instead of its own DIR/downloads copy.
# Downloading or hashing a cache entry holds DIR/sha256/<sha>.lock (flock): a second install waits for it (at most
# GBOS_CACHE_WAIT seconds, default 3600) and then uses the finished file. An entry that is already verified needs no
# lock and no write access, so a read-only cache works too.
ZIP_LOCKED=0
stamp() { echo "$ZIP_SHA256 $(stat -c '%s %Y' "$ZIP")"; }
# the .ok marker remembers a verified hash for this exact file (size and modification time); anything else is re-hashed
zip_verified() { [ -f "$ZIP" ] && [ -f "$ZIP.ok" ] && [ "$(cat "$ZIP.ok")" = "$(stamp)" ]; }
if [ -z "$ZIP" ]; then
    if [ -n "${GBOS_CACHE:-}" ]; then
        [[ ${GBOS_CACHE_WAIT:-3600} =~ ^[0-9]+$ ]] || die "GBOS_CACHE_WAIT must be a number of seconds"
        mkdir -p "$GBOS_CACHE/sha256" || die "cannot create $GBOS_CACHE/sha256 (GBOS_CACHE)"
        ZIP="$(cd "$GBOS_CACHE/sha256" && pwd)/$ZIP_SHA256"
        if ! zip_verified && command -v flock > /dev/null; then
            : 2> /dev/null > "$ZIP.lock" || die "cannot write to $GBOS_CACHE/sha256 (GBOS_CACHE)"
            exec 8> "$ZIP.lock"; ZIP_LOCKED=1
            if ! flock -n 8; then
                echo "waiting for another install that is downloading $ZIP"
                flock -w "${GBOS_CACHE_WAIT:-3600}" 8 || die "another install still holds $ZIP.lock; run again when it is done"
            fi
        fi
    else
        ZIP="$WORK/downloads/lapis-user-$LAPIS_BUILD-recovery.zip"
        mkdir -p "$WORK/downloads"
    fi
    # A replacement may have the same size and mtime as the removed ZIP.
    # Check after waiting for the cache lock: another install may have finished.
    if [ ! -f "$ZIP" ]; then rm -f "$ZIP.ok"; fi
    if [ ! -f "$ZIP" ] || [ ! -f "$ZIP.ok" ]; then
        curl -fL --retry 5 -C - -o "$ZIP" "$ZIP_URL"
    fi
fi
if ! zip_verified; then
    echo "checking SHA-256"
    [ "$(sha256sum < "$ZIP" | cut -d' ' -f1)" = "$ZIP_SHA256" ] || die "$ZIP is not the expected lapis build $LAPIS_BUILD recovery zip (delete it and run again)"
    if [ -w "$(dirname "$ZIP")" ]; then stamp > "$ZIP.ok"; fi
fi
if [ "$ZIP_LOCKED" = 1 ]; then exec 8>&-; fi

log "2/4 base image (base/build-base.sh, a few minutes)"
B="$WORK/base"
# The selected Google build changes the base even when the source tree is unchanged.
BASE_ID=$(tree_digest "$ROOT/base")
BASE_SOURCES="base-sources $BASE_ID build $LAPIS_BUILD"
KEYS="$WORK/keys"
keep_key() {  # keep_key <pem>: DIR/keys/vbmeta.pem is the key of everything built in DIR; never replaced silently
    if [ -f "$KEYS/vbmeta.pem" ]; then
        cmp -s "$1" "$KEYS/vbmeta.pem" || echo "NOTE: $1 is not the kept key $KEYS/vbmeta.pem; systems installed from" \
            "this work directory can only be updated with images signed by the key that built them"
        return 0
    fi
    (umask 077; mkdir -p "$KEYS" && cp "$1" "$KEYS/vbmeta.pem.new" && mv "$KEYS/vbmeta.pem.new" "$KEYS/vbmeta.pem") \
        || die "cannot keep a copy of the AVB key in $KEYS"
    cmp -s "$1" "$KEYS/vbmeta.pem" || die "the copy of the AVB key in $KEYS differs from $1"
    echo "kept the AVB key in $KEYS/vbmeta.pem (needed for every later update of what you install)"
}
if [ -z "$KEY" ]; then
    if [ -f "$KEYS/vbmeta.pem" ]; then KEY="$KEYS/vbmeta.pem"
    elif [ -f "$B/keys/vbmeta.pem" ]; then keep_key "$B/keys/vbmeta.pem"; KEY="$KEYS/vbmeta.pem"; fi
fi
completed_generation() {
    if [ "$1" = "$B" ]; then
        [ -f "$1/BUILD-DONE" ] && [ -s "$1/install-sources" ]
    else
        # Older installers wrote params before checking the image. Before
        # replacing .prev, verify the outgoing build under its recorded name.
        local name
        [ -s "$1/params" ] || return 1
        name=$(sed -n 's/^image-name //p' "$1/params") || return 1
        [[ $name =~ ^[A-Za-z0-9][A-Za-z0-9._-]*\.img$ ]] || return 1
        (cd "$1/image" && [ -f "$name" ] && [ -f "$name.sha256" ] && sha256sum "$name" | cmp -s - "$name.sha256")
    fi
}
move_for_update() {
    local dir=$1 dest="$1.prev"
    # Keep the last completed generation for recovery and put partial output and logs aside.
    if [ -e "$dest" ] && ! completed_generation "$dir"; then
        dest="$dir.incomplete"
        [ ! -e "$dest" ] && [ ! -L "$dest" ] || die "move $dest aside before retrying; keeping $dir.prev"
    else
        rm -rf "$dest"
    fi
    echo "update: $dir is unfinished or has different inputs; moving it to $dest"
    mv "$dir" "$dest"
}
if [ "$UPDATE" = 1 ] && [ -e "$B" ] && { [ ! -f "$B/BUILD-DONE" ] || [ "$(cat "$B/install-sources" 2>/dev/null)" != "$BASE_SOURCES" ]; }; then
    [ -n "$KEY" ] || die "--update: no AVB key found ($KEYS/vbmeta.pem or $B/keys/vbmeta.pem); an update must be signed with the installed system's key (--key)"
    move_for_update "$B"
fi
# what the base files looked like when they last matched SHA256SUMS; anything else is hashed again
base_stamp() { (cd "$B" && sha256sum SHA256SUMS | cut -c1-64 && stat -c '%n %s %Y %i' kano-real.img initrd.img); }
if [ -f "$B/BUILD-DONE" ]; then
    [ -f "$B/install-sources" ] \
        || die "$B was built without a record of its sources (older install.sh); delete $B or use a new --work"
    [ "$(cat "$B/install-sources")" = "$BASE_SOURCES" ] \
        || die "$B was built from other base/ sources than this checkout; delete $B or use a new --work"
    [ "$(grep -cE '^[0-9a-f]{64}  (kano-real|initrd)\.img$' "$B/SHA256SUMS" 2>/dev/null)" = 2 ] \
        || die "$B/SHA256SUMS does not list kano-real.img and initrd.img; delete $B"
    if [ ! -f "$B/install-verified" ] || [ "$(cat "$B/install-verified")" != "$(base_stamp)" ]; then
        echo "checking $B against its SHA256SUMS (about a minute)"
        (cd "$B" && sha256sum --quiet -c SHA256SUMS) || die "$B does not match its SHA256SUMS; delete $B and run again"
        base_stamp > "$B/install-verified"
    fi
    echo "reusing $B"
else
    bash "$ROOT/base/build-base.sh" --zip "$ZIP" --out "$B" ${KEY:+--key "$KEY"}
    base_stamp > "$B/install-verified"   # build-base.sh hashed exactly these files a moment ago
    printf '%s\n' "$BASE_SOURCES" > "$B/install-sources.new"
    mv "$B/install-sources.new" "$B/install-sources"
fi
AVB_KEY=${KEY:-$WORK/base/keys/vbmeta.pem}
[ -f "$AVB_KEY" ] || die "AVB key not found: $AVB_KEY (pass the --key that built $WORK/base)"
keep_key "$AVB_KEY"
# the base must have been signed with this key: compare the public key fingerprint recorded by build-base.sh
OT="$WORK/base/cache/otatools"; PUB=$(mktemp)
LD_LIBRARY_PATH="$OT/lib64" "$OT/bin/avbtool" extract_public_key --key "$AVB_KEY" --output "$PUB" || die "cannot read $AVB_KEY"
KEY_FP=$(sha1sum < "$PUB" | cut -c1-40); rm -f "$PUB"
grep -q "public key sha1 $KEY_FP" "$WORK/base/build-info.txt" \
    || die "$WORK/base was signed with a different AVB key than $AVB_KEY; use a new --work (or the key that built it)"

PROFILE=${GBOS_PROFILE:-$ROOT/profiles/kano}
IMAGE_NAME=${GBOS_IMAGE_NAME:-$(python3 "$ROOT/builder/lib/devprofile.py" get "$PROFILE" model.image_name)} \
    || die "the device profile $PROFILE is not valid (builder/lib/devprofile.py check $PROFILE)"
STATUS=$(python3 "$ROOT/builder/lib/devprofile.py" get "$PROFILE" model.status) || die "the device profile $PROFILE is not valid"
if [ "$STATUS" != verified ]; then
    echo "WARNING: the device profile $PROFILE is '$STATUS': it was not verified on that hardware (only what the profile"
    echo "         says it was tested on works as described; see its profile.toml)"
fi
log "3/4 device firmware and audio configuration of the profile ($PROFILE)"
bash "$ROOT/builder/fetch-inputs.sh" "$WORK/inputs" "$PROFILE"
MODEL_ID=$(python3 "$ROOT/builder/lib/devprofile.py" get "$PROFILE" model.id) || die "the device profile $PROFILE is not valid"
case "${GBOS_ANDROID_MODEL:-}" in
    '') ;;
    profile)
        [ "$MODEL_ID" = kano ] && [ "$LAPIS_BUILD" = 16658739 ] && \
        [ "$(python3 "$ROOT/builder/lib/devprofile.py" get "$PROFILE" model.android_model)" = 'Acer Chromebook Spin 714' ] \
            || die "GBOS_ANDROID_MODEL=profile requires the pinned KANO profile and Google build 16658739"
        ;;
    *) die "GBOS_ANDROID_MODEL must be empty or profile" ;;
esac
# These options change the vendor audio files and the product setup overlay.
# Match the builder's accepted values even when a cached image skips the builder.
case "${GBOS_CX34_AUDIO:-0}" in
    0) ;;
    1) [ "$MODEL_ID" = kano ] || die "GBOS_CX34_AUDIO=1 is KANO-only" ;;
    *) die "GBOS_CX34_AUDIO must be unset, 0, or 1" ;;
esac
case "${GBOS_SETUP_PIN_SKIP:-}" in
    '') ;;
    1) [ "${GBOS_ANDROID_MODEL:-}" = profile ] || die "GBOS_SETUP_PIN_SKIP=1 requires GBOS_ANDROID_MODEL=profile" ;;
    *) die "GBOS_SETUP_PIN_SKIP must be empty or 1" ;;
esac
case "${GBOS_EMPTY_SLOT_B:-}" in '' | 1) ;; *) die "GBOS_EMPTY_SLOT_B must be empty or 1" ;; esac
DISPLAY_STACK=$(python3 "$ROOT/builder/lib/devprofile.py" get "$PROFILE" display.stack) || die "the device profile $PROFILE is not valid"
if [ "$DISPLAY_STACK" = gop-swiftshader ] || [ "$MODEL_ID" = amd-hx370 ]; then
    # machines with GOP framebuffer + SwiftShader (profiles/generic-x86, and amd-hx370's safe default entry):
    # SwiftShader from the public Cuttlefish build + gbos_efifb.ko
    bash "$ROOT/builder/fetch-generic-inputs.sh" "$WORK/inputs" || die "fetching the generic display inputs failed"
fi
# extra kernel modules of the profile (kmods), built from pinned sources; ac = the ACPI AC adapter driver (charger shown),
# gbos_wakefilter = keeps dark resumes dark (both from the same pinned kernel tree, so they are built together)
KMOD_AC=${GBOS_KMOD_AC:-}; KMOD_WF=${GBOS_KMOD_WAKEFILTER:-}
KMODS=$(python3 "$ROOT/builder/lib/devprofile.py" kmods "$PROFILE") || die "the device profile $PROFILE is not valid"
# Validate the optional module before deciding whether a cached image may be reused.
python3 - "$ROOT/builder/lib" "$PROFILE" "$ROOT/builder" <<'PYKBD' || die "invalid keyboard backlight module input"
import os, sys
sys.path.insert(0, sys.argv[1])
import devprofile
try:
    devprofile.check_kbd_backlight_inputs(devprofile.load(sys.argv[2]), os.environ.get("GBOS_EC", ""), os.environ, sys.argv[3])
except (ValueError, OSError) as exc:
    sys.exit(str(exc))
PYKBD
WANT_WF=0; grep -qx gbos_wakefilter <<< "$KMODS" && [ -z "$KMOD_WF" ] && WANT_WF=1
[ "$WANT_WF" = 0 ] || KMOD_WF="$WORK/inputs/kmod/gbos_wakefilter.ko"
WANT_AC=0; grep -qx ac <<< "$KMODS" && [ -z "$KMOD_AC" ] && WANT_AC=1
if [ "$WANT_AC" = 1 ] || [ "$WANT_WF" = 1 ]; then
    # build-ac.sh prepares the pinned kernel tree and always builds ac.ko; it is shipped only if the profile lists it
    [ "$WANT_AC" = 0 ] || KMOD_AC="$WORK/inputs/kmod/ac.ko"
    AC_PIN=$(sed -n 's/^AC_KO_SHA=\([0-9a-f]\{64\}\)$/\1/p' "$ROOT/builder/kmod/build-ac.sh")
    WF_PIN=$(sed -n 's/^WAKEFILTER_KO_SHA=\([0-9a-f]\{64\}\)$/\1/p' "$ROOT/builder/kmod/build-gbos_wakefilter.sh")
    if { [ -f "$WORK/inputs/kmod/ac.ko" ] && [ "$(sha256sum < "$WORK/inputs/kmod/ac.ko" | cut -c1-64)" != "$AC_PIN" ]; } \
        || { [ "$WANT_WF" = 1 ] && [ -f "$KMOD_WF" ] && [ "$(sha256sum < "$KMOD_WF" | cut -c1-64)" != "$WF_PIN" ]; }; then
        echo "    $WORK/inputs/kmod does not hold the modules pinned in builder/kmod/ (an older build?): building them again"
        rm -rf "$WORK/inputs/kmod"
    fi
    if [ ! -f "$WORK/inputs/kmod/ac.ko" ] || { [ "$WANT_WF" = 1 ] && [ ! -f "$KMOD_WF" ]; }; then
        need_kernel_tools
        log "    ac.ko from the pinned kernel source and toolchain (about 2.5 GB to download, 5-15 minutes)"
        rm -rf "$WORK/inputs/kmod.new"
        bash "$ROOT/builder/kmod/build-ac.sh" "$WORK/inputs/kmod-work" "$WORK/inputs/kmod.new" || die "building ac.ko failed (see above)"
        if [ "$WANT_WF" = 1 ]; then
            log "    gbos_wakefilter.ko from the same kernel tree"
            bash "$ROOT/builder/kmod/build-gbos_wakefilter.sh" "$WORK/inputs/kmod-work" "$WORK/inputs/kmod.new" || die "building gbos_wakefilter.ko failed (see above)"
        fi
        rm -rf "$WORK/inputs/kmod"
        mv "$WORK/inputs/kmod.new" "$WORK/inputs/kmod"
        rm -rf "$WORK/inputs/kmod-work"   # about 9 GB of toolchain and kernel tree; the pinned build gives the same ac.ko again
    fi
fi

log "4/4 image ($IMAGE_NAME) + QEMU self-tests (about 10 minutes)"
# Unset on KANO is typec. Unset on any other profile, GBOS_EC=none, and an explicit empty value are no EC
# features. Same rule as builder/build.sh. Record the resolved value so a later build with a different
# choice is not reused.
if [ -z "${GBOS_EC+x}" ]; then
    if [ "$MODEL_ID" = kano ]; then export GBOS_EC=typec; else export GBOS_EC=none; fi
elif [ -z "$GBOS_EC" ]; then
    export GBOS_EC=none
fi
log "EC features: $GBOS_EC (KANO default is typec; GBOS_EC=none or an empty GBOS_EC leaves the EC unreachable)"
# what this build is made of; an existing build is reused only when all of it is the same. The firmware and audio inputs
# are pinned by SHA-256 in the profile (checked by builder/vendor.sh), so their paths are enough, unless
# GBOS_ALLOW_FIRMWARE_DRIFT=1.
if [ -n "$ADB" ]; then ADB_ID=$(sha256sum < "$ADB" | cut -c1-64) || die "cannot read $ADB"; else ADB_ID=none; fi
SRC_ID=$(tree_digest "$ROOT/builder" "$ROOT/tools/mesa" "$ROOT/profiles/_safety.toml" "$PROFILE")
BASE_SUMS=$(tr '\n' ' ' < "$B/SHA256SUMS")
PARAMS="sources $SRC_ID
base $BASE_SUMS
avb-key $KEY_FP
adb-key $ADB_ID
selftest $SELFTEST
qemu-seconds ${GBOS_QEMU_SECONDS:-200}
default-entry ${GBOS_DEFAULT_ENTRY:-lapis-quiet.conf}
loader-editor ${GBOS_LOADER_EDITOR:-no}
ec-features $GBOS_EC
android-model ${GBOS_ANDROID_MODEL:-none}
cx34-audio ${GBOS_CX34_AUDIO:-0}
setup-pin-skip ${GBOS_SETUP_PIN_SKIP:-0}
image-name $IMAGE_NAME
profile $PROFILE
firmware ${GBOS_FIRMWARE:-$WORK/inputs/firmware}
audio-src ${GBOS_AUDIO_SRC:-$WORK/inputs/audio-src}
firmware-drift ${GBOS_ALLOW_FIRMWARE_DRIFT:-0}"
if [ -n "${GBOS_EMPTY_SLOT_B:-}" ]; then
    PARAMS="$PARAMS
empty-slot-b $GBOS_EMPTY_SLOT_B"
fi
if grep -qx gbos_kbd_backlight <<< "$KMODS"; then
    PARAMS="$PARAMS
kmod-gbos_kbd_backlight $(sha256sum < "$GBOS_KMOD_KBD_BACKLIGHT" | cut -c1-64)" || die "cannot read $GBOS_KMOD_KBD_BACKLIGHT"
fi
if [ -n "$KMOD_AC" ]; then
    PARAMS="$PARAMS
kmod-ac $(sha256sum < "$KMOD_AC" | cut -c1-64)" || die "cannot read $KMOD_AC"
fi
# the camera overlay (GBOS_CAMERA_OVERLAY, builder/camera/build-libcamera.sh): its file list and checksums
if [ -n "${GBOS_CAMERA_OVERLAY:-}" ]; then
    PARAMS="$PARAMS
camera-overlay $(sha256sum < "$GBOS_CAMERA_OVERLAY/../SHA256SUMS" | cut -c1-64)" || die "GBOS_CAMERA_OVERLAY has no ../SHA256SUMS"
elif [ "$(python3 "$ROOT/builder/lib/devprofile.py" get "$PROFILE" camera.libcamera)" = true ]; then
    die "the profile builds the camera (camera.libcamera = true): set GBOS_CAMERA_OVERLAY to the out/vendor of builder/camera/build-libcamera.sh"
fi
# profiles/generic-x86 and profiles/amd-hx370: resolve default input paths before hashing into PARAMS (same defaults as builder/build.sh)
if [ "$DISPLAY_STACK" = gop-swiftshader ]; then
    export GBOS_GENERIC_PASTEL="${GBOS_GENERIC_PASTEL:-$WORK/inputs/generic/vulkan.pastel.so}"
    [ -f "$GBOS_GENERIC_PASTEL" ] || die "this profile needs vulkan.pastel.so at $GBOS_GENERIC_PASTEL (builder/fetch-generic-inputs.sh)"
    if [ -z "${GBOS_GENERIC_KO:-}" ] && [ -f "$WORK/inputs/generic/gbos_efifb.ko" ]; then
        export GBOS_GENERIC_KO="$WORK/inputs/generic/gbos_efifb.ko"
    fi
fi
if [ "$MODEL_ID" = amd-hx370 ]; then
    export GBOS_RADV="${GBOS_RADV:-$WORK/inputs/amd-hx370/vulkan.radeon.so}"
    export GBOS_RADV_PROBE="${GBOS_RADV_PROBE:-$WORK/inputs/amd-hx370/radv-probe}"
    export GBOS_RADV_VKPROP="${GBOS_RADV_VKPROP:-$WORK/inputs/amd-hx370/libvkprop.so}"
    export GBOS_GENERIC_PASTEL="${GBOS_GENERIC_PASTEL:-$WORK/inputs/generic/vulkan.pastel.so}"
    export GBOS_GENERIC_KO="${GBOS_GENERIC_KO:-$WORK/inputs/generic/gbos_efifb.ko}"
    for f in "$GBOS_RADV" "$GBOS_RADV_PROBE" "$GBOS_RADV_VKPROP" "$GBOS_GENERIC_PASTEL" "$GBOS_GENERIC_KO"; do
        [ -f "$f" ] || die "profiles/amd-hx370 needs $(basename "$f") at $f (tools/mesa/build-radv.sh, builder/fetch-generic-inputs.sh, builder/kmod/build-gbos_efifb.sh)"
    done
fi
for v in GBOS_GENERIC_KO GBOS_GENERIC_PASTEL GBOS_RADV GBOS_RADV_VKPROP GBOS_RADV_PROBE; do
    if [ -n "${!v:-}" ]; then
        [ -f "${!v}" ] || die "cannot read ${!v}"
        PARAMS="$PARAMS
$v $(sha256sum < "${!v}" | cut -c1-64)" || die "cannot read ${!v}"
    fi
done
if [ -n "${GBOS_DEV_KERNEL_DIR:-}" ]; then
    PARAMS="$PARAMS
GBOS_DEV_KERNEL_DIR $(tree_digest "$GBOS_DEV_KERNEL_DIR")"
fi
if [ -n "$KMOD_WF" ]; then
    [ -f "$KMOD_WF" ] || die "gbos_wakefilter.ko missing: $KMOD_WF (the profile lists it; it is built together with ac.ko)"
    PARAMS="$PARAMS
kmod-gbos_wakefilter $(sha256sum < "$KMOD_WF" | cut -c1-64)" || die "cannot read $KMOD_WF"
fi
# Persistent APEX identities are build inputs too, including on --update/cache reuse.
# Validate/create the complete keyset before comparing PARAMS; never use disposable build/keys.
if [ "$(python3 "$ROOT/builder/lib/devprofile.py" get "$PROFILE" cpu_compat.patch_ifma)" = true ]; then
    export GBOS_APEX_KEYS_DIR="${GBOS_APEX_KEYS_DIR:-$KEYS/apex-keys}"
    APEX_KEY_INFO=$(GBOS_AVB_KEY="$AVB_KEY" GBOS_OUT="$WORK/build" python3 -c \
        'import sys; sys.path.insert(0, sys.argv[1]); import ifma; ifma.ensure_apex_keys_for_startup()' "$ROOT/builder/lib")
    printf '%s\n' "$APEX_KEY_INFO"
    PARAMS="$PARAMS
$APEX_KEY_INFO"
fi
if [ "$(python3 "$ROOT/builder/lib/devprofile.py" get "$PROFILE" cpu_compat.patch_ally_bootstrap)" = true ]; then
    # These exact reviewed transformers live outside builder/, so SRC_ID alone is insufficient.
    ALLY_BOOTSTRAP_ID=$(python3 -B "$ROOT/builder/lib/ally_bootstrap.py" identity) || die "Ally bootstrap source identity failed"
    PARAMS="$PARAMS
ally-bootstrap $ALLY_BOOTSTRAP_ID"
    # External official guest signer/initrd utility must be checked even on cache hits.
    MICRODROID_ID=$(python3 -B -c \
        'import sys,json; sys.path.insert(0,sys.argv[1]); import devprofile,ifma; print(json.dumps(ifma.microdroid_preflight(devprofile.load(sys.argv[2]),sys.argv[3]),sort_keys=True,separators=(",",":")))' \
        "$ROOT/builder/lib" "$PROFILE" "$WORK/base/cache/otatools") || die "Ally Microdroid preflight failed"
    PARAMS="$PARAMS
ally-microdroid $MICRODROID_ID"
fi
IMG="$WORK/build/image/$IMAGE_NAME"
if [ "$UPDATE" = 1 ] && [ -e "$WORK/build" ] && { [ ! -f "$WORK/build/params" ] || [ "$(cat "$WORK/build/params")" != "$PARAMS" ] \
        || [ "${GBOS_ALLOW_FIRMWARE_DRIFT:-0}" != 0 ]; }; then
    move_for_update "$WORK/build"
fi
if [ -e "$WORK/build" ]; then
    [ -f "$IMG" ] && [ -f "$WORK/build/params" ] || die "$WORK/build holds an unfinished build; look at $WORK/build/*.log, then delete $WORK/build and run again"
    [ "${GBOS_ALLOW_FIRMWARE_DRIFT:-0}" = 0 ] \
        || die "GBOS_ALLOW_FIRMWARE_DRIFT=1: the inputs are not pinned, so $WORK/build is never reused; delete it"
    if [ "$(cat "$WORK/build/params")" != "$PARAMS" ]; then
        diff "$WORK/build/params" <(printf '%s\n' "$PARAMS") | sed -n 's/^< /  was: /p; s/^> /  now: /p' || true
        die "$WORK/build was made with other settings or sources (above); delete $WORK/build or use a new --work"
    fi
    echo "reusing $WORK/build (same sources and settings)"
else
    GBOS_BASE="$WORK/base/kano-real.img" GBOS_INITRD="$WORK/base/initrd.img" GBOS_OUT="$WORK/build" \
    GBOS_OTATOOLS="$WORK/base/cache/otatools" GBOS_AVB_KEY="$AVB_KEY" GBOS_INPUTS="$WORK/inputs" \
    GBOS_ADB_PUBKEY="$ADB" GBOS_SKIP_SPACE_CHECK=$SKIP_SPACE GBOS_SKIP_SELFTEST=$((1 - SELFTEST)) GBOS_PROFILE="$PROFILE" \
    GBOS_IMAGE_NAME="$IMAGE_NAME" GBOS_KMOD_AC="$KMOD_AC" GBOS_KMOD_WAKEFILTER="$KMOD_WF" bash "$ROOT/builder/build.sh"
    git -C "$ROOT" describe --always --dirty > "$WORK/build/revision" 2>/dev/null || echo unknown > "$WORK/build/revision"
fi
echo "checking the image against its SHA-256"
actual=$(sha256sum < "$IMG" | cut -c1-64) || die "cannot hash $IMG"
[ "$actual" = "$(cut -c1-64 "$IMG.sha256")" ] || die "$IMG does not match $IMG.sha256"
if [ ! -f "$WORK/build/params" ]; then
    printf '%s\n' "$PARAMS" > "$WORK/build/params.new"
    mv "$WORK/build/params.new" "$WORK/build/params"
fi
echo
echo "done: $IMG"
cat "$IMG.sha256"
[ ! -f "$IMG.not-self-tested" ] || echo "NOTE: built with --no-selftest; it was not booted in QEMU before release."
# update notice (read-only, non-blocking); update.sh already printed it before the build
[ "${GBOS_UPDATE_CHECKED:-0}" = 1 ] || python3 "$ROOT/install/check-updates.py" --hint || true
echo
if [ "$UPDATE" = 1 ]; then
    echo "Update a stick that runs Googlebook from this work directory (your data stays):"
    echo "  sudo $ROOT/install/write-usb.sh --keep-data $IMG /dev/disk/by-id/usb-<your-drive>"
    exit 0
fi
echo "Write it to a USB drive (everything on that drive is erased):"
echo "  ls -l /dev/disk/by-id/ | grep usb-"
echo "  sudo $ROOT/install/write-usb.sh $IMG /dev/disk/by-id/usb-<your-drive>"
