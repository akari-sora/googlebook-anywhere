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
stub du <<< $'#!/bin/sh\n[ -d "$4" ] || exit 1; case "$*" in "-sg -I image "*) echo "${STUB_USED:-0} $4" ;; *) exit 64 ;; esac'
stub mv <<< $'#!/bin/sh\n/bin/mv "$@" || exit; case $2 in */work/image) [ -z "${STUB_KILLED:-}" ] || kill -9 $PPID ;; esac'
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
	{ printf 'git\tgbos-vm\t%s\t-\thttps://example.invalid 1234\tMIT\n' "$(hash gbos)"; for r in toolchain:python source:UTM-5.0.9-2.dmg cuttlefish:cf.zip; do printf '%s\t%s\t-\t1\t-\t-\n' "${r%%:*}" "${r#*:}"; done; printf 'recovery\trecovery.zip\t-\t9\thttps://example.invalid\t-\n'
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
mkdir -p "$C/dots/.stamps" "$C/dots/gbos-vm/.git"; echo mine > "$C/dots/gbos-vm/file"; AT="$C/dots" setup --download-recovery
check "also when it has stamps of its own" '[ $rc = 2 ] && grep -q "other files" <<< "$out" && [ "$(cat "$C/dots/gbos-vm/file")" = mine ]'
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
rm "$C/work/.googlebook-mac/disk"; setup; check "a new disk does not replace yours, and needs no recovery file" '[ $rc = 0 ] && grep -q "^make-disk.py" "$LOG" && [ "$(cat "$W/image/googlebook.raw")" = "my data" ]'

# --- a newer version of mac/ in the same folder: what changed is built again, with what is made from it, and nothing else
ran() { # STAGES: these and no others were built
	local did want; did=$(sed -n 's/^== \([a-z]*\): .*/\1/p' <<< "$out" | sort | xargs); want=$(xargs -n1 <<< "$1" | sort | xargs)
	[ "$did" = "$want" ] || { echo "ran: $did"; return 1; }
}
copy; setup --recovery "$T/recovery.zip"; W=$C/work/gbos-vm/work; mkdir -p "$W/host" "$W/guest"; touch "$W/host/old"; echo "my data" > "$W/image/googlebook.raw"; echo "my key" > "$W/adb-home/adbkey"
touch "$C/mac/host/viewer.m"; setup; check "the same files, newer dates: nothing to do" '[ $rc = 0 ] && ran ""'
echo "// new" >> "$C/mac/host/viewer.m"; setup; check "a new viewer.m builds the Mac side again, only that, and from the beginning" '[ $rc = 0 ] && ran host && [ ! -e "$W/host/old" ]'
date +%s > "$C/work/.googlebook-mac/host"; setup; check "a stamp that only says when is not enough" '[ $rc = 0 ] && ran host'
echo "# new" >> "$C/mac/build/toolchain.sh"; setup; check "a new tool chain: every stage that uses it, and no 7.9 GB download" '[ $rc = 0 ] && ran "toolchain tools cuttlefish host guest vendor disk"'
echo "# new" >> "$C/mac/patches/gbos-vm-build.patch"; setup; check "another gbos-vm: what is built from it" '[ $rc = 0 ] && ran "checkout cuttlefish host guest vendor disk"'
echo "# new" >> "$C/mac/build/fetch-cuttlefish.sh"; setup; check "another Cuttlefish part goes into a new disk" '[ $rc = 0 ] && ran "cuttlefish vendor disk"'
sed -i '' $'s/^source\tUTM-5.0.9-2.dmg\t-/&1/' "$C/mac/inputs.tsv"; setup; check "a new row of inputs.tsv" '[ $rc = 0 ] && ran "sources tools utm cuttlefish host guest vendor disk"'
sed -i '' 's/^stage_guest() .*{ /&: new; /' "$C/mac/setup.sh"; setup; check "a new stage in setup.sh itself" '[ $rc = 0 ] && ran "guest vendor disk"'
sed -i '' 's/^MACOS=14.0/MACOS=15.0/' "$C/mac/setup.sh"; setup; check "built for another macOS: everything we compile" '[ $rc = 0 ] && ran "tools cuttlefish host guest vendor disk"'
check "your disk and your adb key are still yours" '[ "$(cat "$W/image/googlebook.raw")$(cat "$W/adb-home/adbkey")" = "my datamy key" ] && ! grep -q "NOTE your" <<< "$out"'
sed -i '' 's/^recovery.*/&new/' "$C/mac/inputs.tsv"; setup; check "a new recovery row asks for the file again" '[ $rc = 2 ] && grep -q "choose --recovery" <<< "$out"'
setup --recovery "$T/recovery.zip"; check "and reads it" '[ $rc = 0 ] && ran "carve vendor disk"'
missed=''; for f in $(cd "$C/mac" && ls build/* disk/* host/* patches/*); do echo "# new" >> "$C/mac/$f"; setup --recovery "$T/recovery.zip"; [ $rc = 0 ] && ! ran "" > /dev/null || missed="$missed $f"; done
check "no file of build, disk, host or patches is forgotten" '[ -z "$missed" ] || { echo "$missed"; false; }'
echo "# new" >> "$C/mac/disk/make-vendor.py"; STUB_VENDOR=newer setup; check "a new Android side: you are told that your disk has the old one" '[ $rc = 0 ] && grep -q "NOTE your virtual disk is from an earlier version" <<< "$out" && [ "$(cat "$W/image/googlebook.raw")" = "my data" ]'
rm -rf "$W/image"; setup; check "a new disk when you delete yours, and no more note" '[ $rc = 0 ] && ran "" && [ "$(cat "$W/image/googlebook.raw")" = "new disk" ] && ! grep -q "NOTE your" <<< "$out"'
rm -rf "$W/image"; echo older > "$C/work/.googlebook-mac/your-disk.is"; STUB_KILLED=1 setup; setup; check "broken off right after the new disk: it is not called an old one" '[ $rc = 0 ] && [ "$(cat "$W/image/googlebook.raw")" = "new disk" ] && ! grep -q "NOTE your" <<< "$out"'
mv "$W/image" "$C/external"; ln -s "$C/unplugged" "$W/image"; echo "// link" >> "$C/mac/host/viewer.m"; setup; check "your disk is a link and what it leads to is away: said before anything is built" '[ $rc = 2 ] && grep -q "Connect that disk" <<< "$out" && ran "" && [ -L "$W/image" ]'
rm "$W/image"; ln -s "$C/external" "$W/image"; setup; check "and with the disk there it stays a link" '[ $rc = 0 ] && ran host && [ -L "$W/image" ] && [ "$(cat "$C/external/googlebook.raw")" = "new disk" ]'
rm "$W/image"; mv "$C/external" "$W/image"
echo "// newer" >> "$C/mac/host/viewer.m"; mkdir -p "$W/host"; touch "$W/host/old"; exec 9< "$W/image/googlebook.raw"; setup; exec 9<&-
check "nothing is built under a machine that is on or paused" '[ $rc != 0 ] && grep -q "Shut it down first" <<< "$out" && ran "" && [ -e "$W/host/old" ]'
STUB_FAILS=host setup; check "a new app that cannot be built: you are told that the old one is gone and the disk is not" '[ $rc != 0 ] && grep -q "gone until this works" <<< "$out"'; touch "$W/host/half" 2>/dev/null || { mkdir -p "$W/host"; touch "$W/host/half"; }; setup; check "a build that broke off goes on where it was" '[ $rc = 0 ] && ran host && [ -e "$W/host/half" ]'
echo "// one" >> "$C/mac/host/viewer.m"; STUB_FAILS=host setup; mkdir -p "$W/host"; touch "$W/host/half"; echo "// two" >> "$C/mac/host/viewer.m"; setup; check "but not when the files changed in between" '[ $rc = 0 ] && ran host && [ ! -e "$W/host/half" ]'

copy; setup --download-recovery; check "from Google" '[ $rc = 0 ] && grep -q "^carve.py $C/work/gbos-vm/work/recovery  *$" "$LOG"'
copy; STUB_FAILS=fetch-sources setup --download-recovery; check "a stage that fails stops the build" '[ $rc != 0 ] && ! grep -q "went on" "$LOG" && ! grep -q "^host" "$LOG" && [ ! -e "$C/work/.googlebook-mac/sources" ] && grep -q "sources failed" <<< "$out"'
STUB_FREE=20 STUB_USED=14 setup --check; check "35 GB: what is there is not enough" '[ $rc = 2 ] && grep -q "35 GB" <<< "$out"'
STUB_FREE=20 STUB_USED=15 setup --check; check "35 GB: what a run before has put there counts" '[ $rc = 0 ]'
: > "$LOG"; setup --download-recovery; check "the next run goes on there" '[ $rc = 0 ] && ! grep -q "^toolchain" "$LOG" && grep -q "^fetch-sources" "$LOG"'
gone() { for _ in 1 2 3 4 5 6 7 8 9 10; do kill -0 "$1" 2>/dev/null || return 0; sleep .2; done; kill "$1"; return 1; }
copy; STUB_CARVE_LONG=1 STUB_FAILS=host setup --download-recovery; check "a build that fails ends the download too" '[ $rc != 0 ] && gone "$(cat "$T/carve.pid")"'
copy; rm "$T/carve.pid"; sed -i '' 's/^echo host .*/&; sleep 60/' "$C/mac/build/host.sh"
# perl: a shell in the background ignores Control-C, and everything it starts would, too
set -m; STUB_CARVE_LONG=1 PATH="$T/bin:$PATH" GBOS_MAC_ROOT="$C/work" perl -e '$SIG{INT} = "DEFAULT"; exec @ARGV' /bin/bash "$C/mac/setup.sh" --download-recovery > "$T/interrupted" 2>&1 < /dev/null & group=$!; set +m
for _ in {1..100}; do [ -s "$T/carve.pid" ] && grep -q '^host' "$LOG" && break; sleep .1; done; kill -INT -- "-$group"; wait "$group"; rc=$?; out=$(cat "$T/interrupted")
check "Control-C ends the build and the download" '[ $rc = 130 ] && gone "$(cat "$T/carve.pid")"'
copy; STUB_CARVE_FAILS=1 setup --download-recovery; check "a recovery file that fails its checks stops the build, and is what you are told" '[ $rc != 0 ] && grep -q "^== carve failed" <<< "$out" && ! grep -q "cannot tell" <<< "$out" && [ ! -e "$C/work/gbos-vm/work/image" ]'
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
# host.sh with a stub for gbos-vm's fetch: each of the three Git sources with other content than its hash
mkdir -p "$T/gbos"; echo 'checkout() { :; }; VIRGL_REPO=- VIRGL_COMMIT=- EPOXY_REPO=- EPOXY_COMMIT=- COCOASPICE_REPO=- COCOASPICE_COMMIT=-' > "$T/gbos/lib.sh"; echo 'echo build-host >> "$LOG"; exit 1' > "$T/gbos/build-host.sh"
for bad in none virglrenderer libepoxy CocoaSpice; do
	for r in virglrenderer libepoxy CocoaSpice; do printf 'git\t%s\t%s\t-\t-\t-\n' $r "$(hash "$([ $r = $bad ] && echo other || echo gbos)")"; done > "$T/dl/inputs.tsv"
	: > "$LOG"; out=$(cd "$T/gbos" && PATH="$T/bin:$PATH" GOOGLEBOOK_WORK="$T/h" /bin/bash "$T/dl/build/host.sh" 2>&1)
	if [ $bad = none ]; then check "Git sources: the right ones are built" 'grep -q build-host "$LOG"'; else check "Git sources: another $bad is refused" 'grep -q "^$bad: wrong hash" <<< "$out" && ! grep -q build-host "$LOG"'; fi
done
check "inputs.tsv: every download has a hash" '! awk -F"\t" "\$1 ~ /^(toolchain|source|cuttlefish|git)\$/ && \$3 !~ /^[0-9a-f]{64}\$/" "$MAC/inputs.tsv" | grep .'
check "inputs.tsv: every download is https" '! awk -F"\t" "\$1 ~ /^(toolchain|source)\$/ && \$5 !~ /^https:/" "$MAC/inputs.tsv" | grep .'
echo "$pass passed, $fail failed"; [ $fail = 0 ]
