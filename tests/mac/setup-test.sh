#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# mac/setup.sh and the two download scripts without the network, a compiler or Google's file: every refusal, then a whole build made of
# stubs. It works on a copy of mac/. It leaves its small files in a new temporary directory. GBOS_MAC_DIR: another mac/ (mutate.py).
set -uo pipefail
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd); MAC=${GBOS_MAC_DIR:-$ROOT/mac}
T=$(mktemp -d "${TMPDIR:-/tmp}/gbos-mac-test.XXXXXX"); T=$(cd "$T" && pwd); trap 'echo "the test files are in $T"' EXIT
pass=0; fail=0; out=''
check() { if eval "$2"; then echo "PASS $1"; pass=$((pass + 1)); else echo "FAIL $1 ($2)"; fail=$((fail + 1)); tail -5 <<< "$out" | sed 's/^/    /'; fi; }
sha() { shasum -a 256 < "$1" | cut -d' ' -f1; }
hash() { printf '%s' "$1" | shasum -a 256 | cut -d' ' -f1; }

# --- stubs: what the stages would call. Each writes its name to $LOG
mkdir "$T/bin"; LOG=$T/log; export LOG T
stub() { cat > "$T/bin/$1"; chmod +x "$T/bin/$1"; }
stub uname <<< $'#!/bin/sh\n[ "$1" = -s ] && echo "${STUB_OS:-Darwin}" || echo "${STUB_ARCH:-arm64}"'
stub sw_vers <<< $'#!/bin/sh\necho "${STUB_MACOS:-14.0}"'
stub df <<< $'#!/bin/sh\necho head; echo "disk 0 0 ${STUB_FREE:-500}"'
stub adb <<< $'#!/bin/sh\necho key > "$2"; echo pub > "$2.pub"'
stub hdiutil <<< $'#!/bin/sh\n[ "$1" = detach ] || { while [ "$1" != -mountpoint ]; do shift; done; mkdir -p "$2/UTM.app"; }'
stub codesign <<< $'#!/bin/sh\nexit "${STUB_SIGNATURE:-0}"'
stub git <<'S'
#!/bin/sh
while [ "$1" = -C ]; do at=$2; shift 2; done
case $1 in init) mkdir -p "$3/.git" "$3/host" ;; archive) printf '%s' "${STUB_TREE:-gbos}" ;; apply) echo "apply $2" >> "$LOG" ;; esac
S
stub py <<'S'
#!/bin/sh
# stands in for the pinned Python: -I SCRIPT ARGS
name=$(basename "$2"); echo "$name $3 $4 $5" >> "$LOG"
case $name in
	carve.py) mkdir -p "$3"; [ -z "${STUB_CARVE_FAILS:-}" ] || exit 1
		[ -z "${STUB_CARVE_LONG:-}" ] || { echo $$ > "$T/carve.pid"; exec sleep 60; } ;;
	make-vendor.py) mkdir -p "$3/artifacts/mica/rel8"; echo vendor > "$3/artifacts/mica/rel8/vendor.erofs" ;;
	vendor-hash.py) printf '%s\n' "$STUB_VENDOR" ;;
	make-disk.py) mkdir -p "$4"; for f in kernel.Image initrd.img cmdline.txt; do printf '%s' "${STUB_KERNEL:-$f}" > "$4/$f"; done; echo "new disk" > "$4/googlebook.raw"; chmod 644 "$4"/* ;;
esac
S
n=0
copy() { # a fresh copy of mac/ whose build steps only write their name, and whose inputs.tsv has the hashes of the stubs' output
	n=$((n + 1)); C=$ROOTS/$n; mkdir "$C"; cp -R "$MAC" "$C/mac"; : > "$LOG"
	for f in toolchain build-tools fetch-sources fetch-cuttlefish host guest; do printf '#!/bin/bash\nset -e\necho %s >> "$LOG"\n[ "${STUB_FAILS:-}" != %s ] || { false; echo went on >> "$LOG"; }\n' $f $f > "$C/mac/build/$f.sh"; done
	echo 'mkdir -p "$GB_HVF_ROOT/toolchain"; echo "export GB_PYTHON=$T/bin/py" > "$GB_HVF_ROOT/toolchain/env.sh"' >> "$C/mac/build/toolchain.sh"
	{ printf 'git\tgbos-vm\t%s\t-\thttps://example.invalid 1234\tMIT\n' "$(hash gbos)"; printf 'recovery\trecovery.zip\t-\t9\thttps://example.invalid\t-\n'
	  for f in kernel.Image initrd.img cmdline.txt; do printf 'built\t%s\t%s\t1\t-\t-\n' $f "$(hash $f)"; done; printf 'built\tvendor.erofs\t%s\t1\t-\t-\n' vendorhash; } > "$C/mac/inputs.tsv"
}
printf 123456789 > "$T/recovery.zip"; printf 12 > "$T/short.zip"; export STUB_VENDOR=vendorhash
# The folder for the build has to have a short path, which $T is not (macOS: 103 bytes for a socket).
ROOTS=$(mktemp -d /tmp/gbt.XXXXXX); trap 'rm -rf "${ROOTS:?}"; echo "the test files are in $T"' EXIT
setup() { out=$(PATH="$T/bin:$PATH" GBOS_MAC_ROOT="${AT:-$C/work}" /bin/bash "$C/mac/setup.sh" "$@" 2>&1 < /dev/null); rc=$?; }
if [ ! -x /Library/Developer/CommandLineTools/usr/bin/clang ]; then echo "Apple's Command Line Tools are missing: setup.sh looks for them"; exit 1; fi

copy; setup --help; check "help" '[ $rc = 0 ] && grep -q "download-recovery" <<< "$out"'
setup --chekc; check "an unknown word is refused" '[ $rc = 2 ]'
setup; check "no file chosen" '[ $rc = 2 ] && grep -q "choose --recovery" <<< "$out"'
setup --recovery "$T/none.zip"; check "a file that is not there" '[ $rc = 2 ]'
setup --recovery "$T/short.zip"; check "another recovery file" '[ $rc = 2 ] && grep -q "not the recovery.zip" <<< "$out"'
setup --recovery "$T/recovery.zip" --download-recovery; check "both ways at once" '[ $rc = 2 ]'
long=$C/work$(printf 'x%.0s' {1..43}); AT=$long setup --check; check "a path that is too long for macOS" '[ $rc = 2 ] && grep -q "too long" <<< "$out"'
mkdir -p "$C/theirs/gbos-vm/.git"; echo mine > "$C/theirs/gbos-vm/file"; AT="$C/theirs" setup --download-recovery
check "a folder that somebody else filled is left alone" '[ $rc = 2 ] && grep -q "other files" <<< "$out" && [ "$(ls -A "$C/theirs")$(cat "$C/theirs/gbos-vm/file")" = gbos-vmmine ]'
ln -s "$C/theirs" "$C/link"; AT="$C/link" setup --check; check "also behind a symbolic link" '[ $rc = 2 ] && grep -q "other files" <<< "$out"'
mkdir "$C/empty"; touch "$C/empty/.DS_Store"; AT="$C/empty" setup --check; check "an empty folder is fine, whatever the Finder left there" '[ $rc = 0 ]'
AT="$C/a b" setup --check; check "a space in the folder" '[ $rc = 2 ] && grep -q space <<< "$out"'
STUB_ARCH=x86_64 STUB_MACOS=13.6 STUB_FREE=10 setup --check; check "everything missing is said at once" '[ $rc = 2 ] && grep -q "Apple silicon" <<< "$out" && grep -q "macOS 14" <<< "$out" && grep -q "35 GB" <<< "$out"'
setup --check; check "check says yes" '[ $rc = 0 ]'
check "nothing was written so far" '[ ! -e "$C/work" ] && [ ! -s "$LOG" ]'

setup --recovery "$T/recovery.zip"; check "a whole build" '[ $rc = 0 ] && grep -q "Googlebook VM.app" <<< "$out"'
W=$C/work/gbos-vm/work
check "your file is read, not the network" 'grep -q "^carve.py $W/recovery --zip $T/recovery.zip" "$LOG"'
check "the disk is there and only yours" '[ "$(cat "$W/image/googlebook.raw")" = "new disk" ] && [ "$(stat -f %Lp "$W/image")$(stat -f %Lp "$W/image/googlebook.raw")" = 700600 ]'
check "the adb key is only yours" '[ "$(stat -f %Lp "$W/adb-home")$(stat -f %Lp "$W/adb-home/adbkey")" = 700600 ]'
check "the same vendor image is said" 'grep -q "the same as ours" "$C/work/log/vendor.log" && ! grep -q NOTE <<< "$out"'
echo "my data" > "$W/image/googlebook.raw"; : > "$LOG"; setup --recovery "$T/recovery.zip"
check "a second run builds nothing and keeps your disk" '[ $rc = 0 ] && [ ! -s "$LOG" ] && [ "$(cat "$W/image/googlebook.raw")" = "my data" ]'
rm -rf "$W/image"; mkdir "$W/image.part"; echo half > "$W/image.part/googlebook.raw"; setup; check "a copy that broke off is made again" '[ $rc = 0 ] && [ "$(cat "$W/image/googlebook.raw")" = "new disk" ] && [ ! -e "$W/image.part" ]'
rm -rf "$W/image" "$W/image-new/googlebook.raw"; setup; check "half a disk never gets the name of a whole one" '[ $rc != 0 ] && [ ! -e "$W/image" ]'
echo "new disk" > "$W/image-new/googlebook.raw"; mkdir "$W/image"; echo "my data" > "$W/image/googlebook.raw"
rm "$C/work/.stamps/disk"; setup; check "a new disk does not replace yours, and needs no recovery file" '[ $rc = 0 ] && grep -q "^make-disk.py" "$LOG" && [ "$(cat "$W/image/googlebook.raw")" = "my data" ]'

copy; setup --download-recovery; check "from Google" '[ $rc = 0 ] && grep -q "^carve.py $C/work/gbos-vm/work/recovery  *$" "$LOG"'
copy; STUB_FAILS=fetch-sources setup --download-recovery; check "a stage that fails stops the build" '[ $rc != 0 ] && ! grep -q "went on" "$LOG" && ! grep -q "^host" "$LOG" && [ ! -e "$C/work/.stamps/sources" ] && grep -q "sources failed" <<< "$out"'
: > "$LOG"; setup --download-recovery; check "the next run goes on there" '[ $rc = 0 ] && ! grep -q "^toolchain" "$LOG" && grep -q "^fetch-sources" "$LOG"'
gone() { for _ in 1 2 3 4 5 6 7 8 9 10; do kill -0 "$1" 2>/dev/null || return 0; sleep .2; done; kill "$1"; return 1; }
copy; STUB_CARVE_LONG=1 STUB_FAILS=host setup --download-recovery; check "a build that fails ends the download too" '[ $rc != 0 ] && gone "$(cat "$T/carve.pid")"'
copy; rm "$T/carve.pid"; sed -i '' 's/^echo host .*/&; sleep 60/' "$C/mac/build/host.sh"
# perl: a shell in the background ignores Control-C, and everything it starts would, too
set -m; STUB_CARVE_LONG=1 PATH="$T/bin:$PATH" GBOS_MAC_ROOT="$C/work" perl -e '$SIG{INT} = "DEFAULT"; exec @ARGV' /bin/bash "$C/mac/setup.sh" --download-recovery > "$T/interrupted" 2>&1 < /dev/null & group=$!; set +m
for _ in {1..100}; do [ -s "$T/carve.pid" ] && grep -q '^host' "$LOG" && break; sleep .1; done; kill -INT -- "-$group"; wait "$group"; rc=$?; out=$(cat "$T/interrupted")
check "Control-C ends the build and the download" '[ $rc = 130 ] && gone "$(cat "$T/carve.pid")"'
copy; STUB_CARVE_FAILS=1 setup --download-recovery; check "a recovery file that fails its checks stops the build" '[ $rc != 0 ] && [ ! -e "$C/work/gbos-vm/work/image" ]'
copy; STUB_TREE=other setup --download-recovery; check "another gbos-vm" '[ $rc != 0 ] && ! grep -q "^apply" "$LOG"'
copy; STUB_SIGNATURE=1 setup --download-recovery; check "a UTM.app with a broken signature" '[ $rc != 0 ] && ! grep -q "^host" "$LOG"'
copy; STUB_KERNEL=other setup --download-recovery; check "another kernel" '[ $rc != 0 ] && [ ! -e "$C/work/gbos-vm/work/image" ]'
copy; STUB_VENDOR=other setup --download-recovery; check "another vendor image is said, not hidden" '[ $rc = 0 ] && grep -q "NOTE vendor.erofs differs" <<< "$out"'

# --- the real download scripts, with a curl that hands out made-up files
stub curl <<'S'
#!/bin/sh
while [ $# -gt 1 ]; do [ "$1" != -o ] || o=$2; shift; done
echo "curl ${1##*/}" >> "$LOG"; printf '%s' "${STUB_BYTES:-good}" > "$o"
S
cp -R "$MAC" "$T/dl"; printf 'source\ta.tar\t%s\t4\thttps://example.invalid/a.tar\t-\ntoolchain\tb.zip\t%s\t4\thttps://example.invalid/b.zip\t-\n' "$(hash good)" "$(hash good)" > "$T/dl/inputs.tsv"
# shellcheck disable=SC2034  # rc is read inside the quoted conditions of the checks
fetch() { out=$(PATH="$T/bin:$PATH" GOOGLEBOOK_WORK="$T/$1" GB_HVF_ROOT="$T/$1" /bin/bash "$T/dl/build/$2.sh" 2>&1); rc=$?; }
: > "$LOG"; fetch d1 fetch-sources; check "sources: a good file" '[ $rc = 0 ] && [ -f "$T/d1/downloads/a.tar" ] && grep -q "curl a.tar" "$LOG"'
STUB_BYTES=evil fetch d2 fetch-sources; check "sources: a wrong file is refused" '[ $rc != 0 ] && grep -q "wrong hash" <<< "$out"'
STUB_BYTES=evil fetch d3 toolchain; check "tools: a wrong file is refused" '[ $rc != 0 ] && grep -q "wrong hash" <<< "$out" && [ ! -e "$T/d3/toolchain/python" ]'
check "inputs.tsv: every download has a hash" '! awk -F"\t" "\$1 ~ /^(toolchain|source|cuttlefish|git)\$/ && \$3 !~ /^[0-9a-f]{64}\$/" "$MAC/inputs.tsv" | grep .'
check "inputs.tsv: every download is https" '! awk -F"\t" "\$1 ~ /^(toolchain|source)\$/ && \$5 !~ /^https:/" "$MAC/inputs.tsv" | grep .'
echo "$pass passed, $fail failed"; [ $fail = 0 ]
