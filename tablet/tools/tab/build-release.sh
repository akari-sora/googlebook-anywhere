#!/bin/bash
# Release APK from a clean checkout. Every input that is not in git is named here, checked by sha256 and listed in
# OUT/inputs.txt. Two builds of one commit differ only in ZIP times, debug paths and so in the hash of the APK.
#
#   tools/tab/build-release.sh OUT                    on a Mac that has both keys
#
# On a Mac without the keys, the two steps that need one (a few seconds each) run where the keys are:
#   key host    tools/tab/build-release.sh ime rhime.apk                  the guest IME, signed
#   build host  RHIME_APK=rhime.apk tools/tab/build-release.sh OUT        ends with OUT/aligned.apk, not signed
#   key host    tools/tab/build-release.sh sign aligned.apk release.apk [--session F]
#
# Version: a commit with the tag tablet-vX.Y.Z gives X.Y.Z (versionCode X*1000000 + Y*1000 + Z); any other commit is a test
# build, named after its hash, with versionCode 2.
#
# RH_PUBLIC=1 with any of the build forms makes the public variant: the same APK, not debuggable: README, "Release APK".
# Default: debuggable.
# RH_IMPORT=1 puts the importer into the APK: the app fetches the system from Google and adds our own files (the overlay,
# made here from the same commit). A public release, RH_PUBLIC=1 on a commit with a tablet tag, always has it.
#
# Inputs
#   SDK        $ANDROID_HOME or ~/Library/Android/sdk: NDK 28.2.13676358, build-tools 36.0.0, platform 36 r2. Platform
#              35 r2 and build-tools 35.0.0 (guest Java and IME) are fetched from Google when they are missing.
#   RH_INPUTS  a dir made by tools/inputs/release-inputs.sh, or by fetch.sh -o DIR aidlsrc aidlsrc-audio scratch-from-root (default
#              ~/googlebook/rehost-inputs). With the importer also keymint-own-binary, turnip-vulkan-kgsl and erofs-android-fsck
#   keys       RHBOOT_KS (row rehostboot-signing-key) and RHIME_KS (row rhime-signing-key) of inputs/manifest.toml. Another
#              app key: RHBOOT_KS=FILE RHBOOT_PASS_FILE=FILE (first line: the password) RHBOOT_CERT=its certificate's sha256
#              Another IME key: RHIME_KS=FILE RHIME_CERT=its certificate's sha256
#   JDK 21 in $JAVA_HOME, python3.14
set -euo pipefail
R=$(cd "$(dirname "$0")/../.." && pwd -P)
TABLET_CERT=7640abd885474cb6c6ec268116ad4b0509ac83cc06440fc81d7e029c4317ab79   # the app on the tablet: an update needs the same signer
BOOT_CERT=${RHBOOT_CERT:-$TABLET_CERT}
IME_CERT=${RHIME_CERT:-bec5a828b3d770bc12afe30bab289cdaa6de479ed8bae39b2cd8afdf6845741e}
GOOGLE=https://dl.google.com/android/repository
die() { echo "build-release: $*" >&2; exit 1; }
sha() { shasum -a 256 "$1" | cut -d' ' -f1; }
input() { printf '%s  %s\n' "$(sha "$2")" "$1" | tee -a "$LIST"; }
pinned() { [ "$(sha "$1")" = "$2" ] || die "$1 is not the pinned file ($2)"; }

: "${JAVA_HOME:?JDK 21}"
[ "$(sed -n 's/^JAVA_VERSION="\([0-9]*\).*/\1/p' "$JAVA_HOME/release")" = 21 ] || die "JAVA_HOME is not a JDK 21"
export PATH=$JAVA_HOME/bin:$PATH PYTHONDONTWRITEBYTECODE=1
LIST=/dev/null

# One SDK dir with exactly the packages of the build: links to the installed ones, Google's zips for what is missing.
SDK=${ANDROID_HOME:-$HOME/Library/Android/sdk}
CACHE=${RH_CACHE:-$HOME/.cache/rehost-inputs}
VIEW=${RH_TOOLS:-$HOME/.local/share/rehost-inputs}/release-sdk
package() {  # package DIR [ZIP SHA256 TOP]
    [ ! -d "$VIEW/$1" ] || return 0
    mkdir -p "$VIEW/$(dirname "$1")" "$CACHE"
    if [ -d "$SDK/$1" ]; then ln -s "$SDK/$1" "$VIEW/$1"; return; fi
    [ $# = 4 ] || die "missing in $SDK: $1"
    [ -f "$CACHE/$2" ] && [ "$(sha "$CACHE/$2")" = "$3" ] || curl -fsSL --retry 5 -o "$CACHE/$2" "$GOOGLE/$2"
    pinned "$CACHE/$2" "$3"
    local t; t=$(mktemp -d "$VIEW/new.XXXXXX")
    unzip -q "$CACHE/$2" -d "$t"; mv "$t/$4" "$VIEW/$1"; rmdir "$t"
}
package ndk/28.2.13676358
package build-tools/36.0.0
package platforms/android-36
package platforms/android-35 platform-35_r02.zip 0988cacad01b38a18a47bac14a0695f246bc76c1b06c0eeb8eb0dc825ab0c8e0 android-35
package build-tools/35.0.0 build-tools_r35_macosx.zip 530cdbd1ec315e1477624d7ed2f0f2962108d69f36eddba5894cef9ea2cedb48 android-15
pinned "$VIEW/platforms/android-36/android.jar" d9eb9da824d9e247a352f570f01e1169e725b2954bca9e283a71786c59b59f9a
pinned "$VIEW/platforms/android-35/android.jar" 4566663c3876e022b4fa4ced8c8697c4ab1688267f090114fd92d027b32e619b
pinned "$VIEW/build-tools/36.0.0/lib/d8.jar" 4097ff9c46c185c6e7214da7fe9b1befb5adeea5cc9ca349270e0249904f9240
pinned "$VIEW/build-tools/35.0.0/lib/d8.jar" 305622ad00535684534eb8f742cbf5e628a9abc09d8ea4d39d1babb95bf0cee5
LLVM=$VIEW/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64/bin
pinned "$LLVM/clang-19" df85444b66234bf4cae267e22bde45ea8fef596d30ca2991b2091a27e6ea7718
pinned "$LLVM/ld.lld" 295bc36e1b10be0137f09904b7cc928a11ab3d44a8ec8250e4087ebd71f091c2
export ANDROID_HOME=$VIEW ANDROID_SDK_ROOT=$VIEW ANDROID_NDK_HOME=$VIEW/ndk/28.2.13676358
BT=$VIEW/build-tools/36.0.0
# No path of this Mac in the native files' debug information. Every clang of the build and of the scripts it calls adds
# these (the first '#' keeps clang quiet about it); no_paths below checks the result.
export CCC_OVERRIDE_OPTIONS="# +-ffile-prefix-map=$HOME=/build +-ffile-prefix-map=$VIEW=/sdk +-ffile-prefix-map=$R=."

signed_by() {  # signed_by APK CERT
    "$BT/apksigner" verify --print-certs "$1" | grep -q "^Signer #1 certificate SHA-256 digest: $2\$" ||
        die "$1 is not signed with the release key"
}
ime() {  # ime FILE; without the key guest/ime/build.sh would make a new one
    [ -f "${RHIME_KS:?the guest IME signing key}" ] || die "no $RHIME_KS"
    zsh "$R/guest/ime/build.sh" "$1"; signed_by "$1" "$IME_CERT"
}
no_paths() {  # no_paths APK: every entry, also inside the jars and APKs it carries (/home/droid is the guest Debian's)
    python3.14 -I - "$1" "$HOME" "$(id -un)" <<'EOF' || die "$1 names this build host (above)"
import io, re, sys, zipfile
apk, home, user = sys.argv[1:]
bad = re.compile(rb"/Users/|/home/(?!droid)|/private/(?:tmp|var)/|" + re.escape(home.encode()) + rb"|(?<![\w.])" + re.escape(user.encode()) + rb"(?![\w.])")
def scan(data, name):
    n = 0
    if data[:2] == b"PK":
        z = zipfile.ZipFile(io.BytesIO(data))
        return sum(scan(z.read(i), f"{name} > {i.filename}") for i in z.infolist())
    for m in bad.finditer(data):
        n += 1
        if n <= 3:
            print(f"{name}: {data[max(0, m.start() - 40):m.end() + 60]!r}")
    return n
sys.exit(scan(open(apk, "rb").read(), "APK") > 0)
EOF
}
sign() {  # sign ALIGNED RELEASE.apk [--session NAME]
    [ -f "${RHBOOT_KS:?the app signing key}" ] || die "no $RHBOOT_KS"
    # A copy for an emulator has a key of its own and a name that ends in -emu.apk. Everything else that is signed here is for a tablet.
    # "--session F" names an app that is on a tablet for one session only, with the lines that tablet_list.py has for it.
    [[ -n "${RHBOOT_CERT:-}" && $RHBOOT_CERT != "$TABLET_CERT" && $2 == *-emu.apk ]] || python3.14 -I "$R/tools/tab/tablet_list.py" check "$1" "${@:3}" ||
        die "$1 is not signed: its own list is not one for a tablet (above)"
    # the password is the first line of a file, so it is in no process list; only the test key's is public
    "$BT/apksigner" sign --ks "$RHBOOT_KS" --ks-pass "${RHBOOT_PASS_FILE:+file:}${RHBOOT_PASS_FILE:-pass:rhboot}" --out "$2" "$1"
    signed_by "$2" "$BOOT_CERT"; shasum -a 256 "$2"
}
case ${1:?usage: build-release.sh OUT | ime FILE | sign ALIGNED RELEASE.apk} in
    ime) ime "${2:?file}"; shasum -a 256 "$2"; exit ;;
    sign) sign "${2:?aligned apk}" "${3:?release apk}" "${@:4}"; exit ;;
esac

mkdir -p "$1"; OUT=$(cd "$1" && pwd -P); [ -z "$(ls -A "$OUT")" ] || die "$OUT is not empty"
[ -z "$(git -C "$R" status --porcelain --untracked-files=no)" ] || die "the checkout has changes"
LIST=$OUT/inputs.txt
echo "commit $(git -C "$R" rev-parse HEAD)" | tee "$LIST"
# Every file of the commit stands in exactly one of three lists, else no build; their sums name what a review has read. (The public tree has neither the lists nor all the files.)
if [ -d "$R/tools/release-lists" ]; then
    python3.14 -I "$R/tools/release-lists/check.py" > "$OUT/lists.txt" || { cat "$OUT/lists.txt" >&2; die "a file stands in none of the lists of tools/release-lists, or in two (above)"; }
    tee -a "$LIST" < "$OUT/lists.txt"
fi
IN=${RH_INPUTS:-$HOME/googlebook/rehost-inputs}
export AIDLSRC=$IN/gitignored/aidlsrc AIDLSRC_AUDIO=$IN/gitignored/aidlsrc-audio LIBBINDER=$IN/scratch/research/rehost-boot/bin/libbinder_ndk.so
"$R/tools/inputs/verify.sh" "$IN" aidlsrc aidlsrc-audio
pinned "$LIBBINDER" "$(awk '$1 ~ /\/libbinder_ndk\.so$/ {print $3}' "$R/tools/inputs/derive/from-root.txt")"
input "aidlsrc (list)" "$R/tools/inputs/aidlsrc/aidlsrc.sha256"
input "aidlsrc-audio (list)" "$R/tools/inputs/aidlsrc-audio/aidlsrc-audio.sha256"
input libbinder_ndk.so "$LIBBINDER"
for p in platforms/android-36/android.jar platforms/android-35/android.jar build-tools/{36,35}.0.0/{aapt2,lib/d8.jar,lib/apksigner.jar}; do
    input "SDK $p" "$VIEW/$p"
done
input "NDK clang-19" "$LLVM/clang-19"; input "NDK ld.lld" "$LLVM/ld.lld"
echo "$("$JAVA_HOME/bin/java" -version 2>&1 | head -1), $(python3.14 --version)" | tee -a "$LIST"

if [ -z "${RHIME_APK:-}" ]; then ime "$OUT/rhime-signed.apk"; export RHIME_APK=$OUT/rhime-signed.apk; fi
signed_by "$RHIME_APK" "$IME_CERT"; input "rhime.apk, signed" "$RHIME_APK"

bash "$R/tools/seccomp/build.sh" > "$OUT/seccomp.log" 2>&1 || { tail -30 "$OUT/seccomp.log"; die "tools/seccomp/build.sh"; }
[ ! -e "$R/build/r14-seccomp" ] && [ ! -e "$R/build/seccomp-stats" ] || die "old runtimes in build/ would go into the APK"
KS=${RHBOOT_KS:-}; unset RHBOOT_KS   # build_r12.py signs with a throwaway key; the release signature is made below
build() {  # build DIR
    (cd "$R/tools/tab/probe-r12" && python3.14 build_r12.py "$1") > "$1/build.log" 2>&1 || { tail -40 "$1/build.log"; die "build_r12.py"; }
    ! grep -n 'error:' "$1/build.log" || die "a compiler error in $1/build.log"   # guest/java/build.sh hides javac's exit code
    rm "$1/probe-r12.apk" "$1/slot-probe-keystore.p12"
}
TAGGED=$(git -C "$R" describe --tags --exact-match --match 'tablet-v*' 2>/dev/null || true)
[ -z "${RH_PUBLIC:-}" ] || [ -z "$TAGGED" ] || RH_IMPORT=1
if [ "${RH_IMPORT:-}" = 1 ]; then
    # The overlay starts with native files of this APK, so there is a first pass without it.
    mkdir "$OUT/first"; build "$OUT/first"
    RH_INPUTS=$IN python3.14 "$R/tools/import/release_overlay.py" "$OUT/first/aligned.apk" "$OUT/overlay" > "$OUT/overlay.log" 2>&1 ||
        { tail -20 "$OUT/overlay.log"; die "release_overlay.py"; }
    export RH_IMPORT_OVERLAY=$OUT/overlay/overlay.zip RH_IMPORT_FSCK=$IN/erofs-android/bin/fsck.erofs
    input "fsck.erofs for Android" "$RH_IMPORT_FSCK"
fi
build "$OUT"
if [ "${RH_IMPORT:-}" = 1 ]; then
    for l in rhinit rhearly rhshim rhshim_binder; do
        [ "$(sha "$OUT/first/lib/lib$l.so")" = "$(sha "$OUT/lib/lib$l.so")" ] || die "lib$l.so differs between the two passes"
    done
fi
no_paths "$OUT/aligned.apk"
python3.14 -I "$R/tools/tab/check_image_rows.py" "$OUT/aligned.apk" || die "files or policy tables of the image in the APK (above)"
if [ "${RH_PUBLIC:-}" = 1 ] && [ -n "$TAGGED" ]; then
    python3.14 -I "$R/tools/tab/check_image_rows.py" "$R" || die "files or policy tables of the image in the source tree (above)"
fi
DEBUGGABLE=$("$BT/aapt2" dump badging "$OUT/aligned.apk" | grep -c '^application-debuggable' || true)
[ "$DEBUGGABLE" = "$([ "${RH_PUBLIC:-}" = 1 ] && echo 0 || echo 1)" ] || die "debuggable=$DEBUGGABLE is not what RH_PUBLIC asks for"
echo "variant: $([ "$DEBUGGABLE" = 1 ] && echo debuggable || echo 'public, not debuggable'), $([ "${RH_IMPORT:-}" = 1 ] && echo with || echo without) the importer" | tee -a "$LIST"
{ echo "contents of the APK"; (cd "$OUT" && shasum -a 256 AndroidManifest.xml classes.dex lib/*.so rt/*)
  [ "${RH_IMPORT:-}" != 1 ] || { echo "contents of assets/import/overlay.zip (sha256, mode, path)"; cat "$OUT/overlay/overlay.list"; }; } >> "$LIST"
if [ -n "$KS" ]; then RHBOOT_KS=$KS; sign "$OUT/aligned.apk" "$OUT/release.apk"
else shasum -a 256 "$OUT/aligned.apk"; echo "not signed: $0 sign $OUT/aligned.apk RELEASE.apk on the key host"; fi
