#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# web/run.sh without the network, docker or a browser: every refusal, then a whole start with small made-up inputs.
# It works on a copy of web/ whose inputs.tsv names those inputs; `curl` and `git` are stubs that record their arguments.
# It leaves its small files in a new temporary directory. Needs node with module.stripTypeScriptTypes. GBOS_WEB_DIR: another web/ to test (tests/web/mutate.py).
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WEB=${GBOS_WEB_DIR:-$ROOT/web}
T=$(mktemp -d "${TMPDIR:-/tmp}/gbos-web-test.XXXXXX"); T=$(cd "$T" && pwd)
server=''; trap '[ -z "$server" ] || kill "$server" 2>/dev/null; echo "the test files are in $T"' EXIT
pass=0; fail=0
ok()  { echo "PASS $1"; pass=$((pass + 1)); }
bad() { echo "FAIL $1"; fail=$((fail + 1)); tail -n 5 <<< "$out" | sed 's/^/    /'; }
check() { if eval "$2"; then ok "$1"; else bad "$1 ($2)"; fi; }
sha() { if command -v sha256sum >/dev/null; then sha256sum < "$1"; else shasum -a 256 < "$1"; fi | cut -c1-64; }
size() { wc -c < "$1" | tr -d ' '; }

# --- made-up inputs: four parts, a "served" image of 2.5 chunks in the order 1 0 2, a recovery file, an SDK of two files
mkdir -p "$T/assets" "$T/dl" "$T/bin" "$T/sdk/js/core"
for f in android.wasm virgl.mjs virgl.wasm gbos-boot.erofs; do echo "part $f" > "$T/assets/$f"; done
for c in A B C; do n=262144; [ "$c" != C ] || n=131072; head -c "$n" /dev/zero | tr '\0' "$c" > "$T/chunk$c"; done
cat "$T/chunkB" "$T/chunkA" "$T/chunkC" > "$T/dl/served.erofs"; cat "$T/chunkA" "$T/chunkB" "$T/chunkC" > "$T/vendor"
echo "the recovery file" > "$T/dl/recovery.zip"
echo 'export const one: number = 1;' > "$T/sdk/js/core/instance.ts"; echo 'export const smpKernelFromBundle = async (b: Uint8Array) => new TextEncoder().encode(`out of ${new TextDecoder().decode(b)}`);' > "$T/sdk/js/core/kpatch.ts"
(cd "$T/sdk/js" && for f in ./core/instance.ts ./core/kpatch.ts; do echo "$(sha "$f")  $f"; done) > "$T/sdk.list"
n=0
copy() { # a fresh copy of web/ with those inputs, and an empty cache
	n=$((n + 1)); C=$T/$n; mkdir "$C"; cp -R "$WEB" "$C/web"
	{
		for f in android.wasm virgl.mjs virgl.wasm gbos-boot.erofs; do printf '%s\t%s\t%s\tours\n' "$f" "$(sha "$T/assets/$f")" "$(size "$T/assets/$f")"; done
		printf 'sdk\t%s\t0\tsdk\n' "$(sha "$T/sdk.list")"
		printf 'vendor-served.erofs\t%s\t%s\thttps://example.invalid/served.erofs\n' "$(sha "$T/dl/served.erofs")" "$(size "$T/dl/served.erofs")"
		printf 'vendor.erofs\t%s\t%s\tmade\n' "$(sha "$T/vendor")" "$(size "$T/vendor")"
		printf 'recovery.zip\t%s\t%s\thttps://example.invalid/recovery.zip\n' "$(sha "$T/dl/recovery.zip")" "$(size "$T/dl/recovery.zip")"
	} > "$C/web/inputs.tsv"
	printf '# test\n1 0 2\n' > "$C/web/tools/vendor-chunks.txt"
}
cat > "$T/bin/curl" <<'STUB'
#!/bin/sh
[ "$1" != --version ] || exit 0
echo "$*" >> "$STUB_DIR/curl.log"
while [ $# -gt 1 ]; do [ "$1" != -o ] || out=$2; shift; done
[ -f "$STUB_DIR/dl/${1##*/}" ] || exit 22
cp "$STUB_DIR/dl/${1##*/}" "$out"
[ -z "${STUB_BAD:-}" ] || printf X | dd of="$out" bs=1 seek=7 conv=notrunc 2>/dev/null
STUB
cat > "$T/bin/git" <<'STUB'
#!/bin/sh
[ "$1" != --version ] || exit 0
echo "$*" >> "$STUB_DIR/git.log"
[ "$3" != checkout ] || { cp -R "$STUB_DIR/sdk/js" "$2/js"; [ -z "${STUB_BAD_SDK:-}" ] || echo "// more" >> "$2/js/core/instance.ts"; }
STUB
chmod +x "$T/bin/curl" "$T/bin/git"
NODE=$(command -v node) || { echo "node is missing"; exit 1; }

BASHES=(bash)   # and the bash 3.2 that macOS ships
if [ -x /bin/bash ] && ! [ "$(command -v bash)" -ef /bin/bash ]; then BASHES+=(/bin/bash); fi
run() { # run ARGS...: with the stubs, the made-up parts and a cache with a space in its path
	out=$(env STUB_DIR="$T" PATH="$T/bin:$PATH" GBOS_WEB_ASSETS="${ASSETS-$T/assets}" GBOS_WEB_ASSETS_URL="" GBOS_WEB_CACHE="${CACHE:-$C/cache/a b}" "$sh" "$C/web/run.sh" "$@" 2>&1 < /dev/null); rc=$?
}
refuses() { # refuses NAME REGEX ARGS...
	local name=$1 re=$2; shift 2; run "$@"
	if [ "$rc" = 2 ] && grep -Eq -- "$re" <<< "$out"; then ok "[$sh] $name"; else bad "[$sh] $name (rc=$rc)"; fi
}
for sh in "${BASHES[@]}"; do
	copy; rm -f "$T/curl.log"
	refuses "unknown argument" "unknown argument --nope" --nope
	refuses "a port below 1000" "--port needs" --port 80
	refuses "a recovery file that does not exist" "--recovery: not a file" --recovery "$T/none.zip"
	check "[$sh] nothing was created or fetched by a refused argument" '[ ! -e "$C/cache" ] && [ ! -e "$T/curl.log" ]'

	# tools: all that is missing, in one line
	mkdir -p "$T/few"; for c in awk cat cut dirname sed; do ln -sf "$(command -v "$c")" "$T/few/$c"; done
	real=$(command -v "$sh"); out=$(env PATH="$T/few" GBOS_WEB_CACHE="$C/cache" "$real" "$C/web/run.sh" --build 2>&1); rc=$?
	check "[$sh] missing tools are named together" '[ "$rc" = 2 ] && grep -q "missing: curl git node sha256sum docker" <<< "$out"'
	mkdir -p "$T/nogit"; printf '#!/bin/sh\nexit 1\n' > "$T/nogit/git"; chmod +x "$T/nogit/git"
	out=$(env PATH="$T/nogit:$T/bin:$PATH" GBOS_WEB_CACHE="$C/cache" "$sh" "$C/web/run.sh" 2>&1); rc=$?
	check "[$sh] a git that does not run is missing (a new Mac has one)" '[ "$rc" = 2 ] && grep -q "missing: git$" <<< "$out"'
	mkdir -p "$T/old"; printf '#!/bin/sh\n[ "$1" != --version ] || { echo v20.19.2; exit 0; }\nexit 1\n' > "$T/old/node"; chmod +x "$T/old/node"
	out=$(env PATH="$T/old:$T/bin:$PATH" GBOS_WEB_CACHE="$C/cache" "$sh" "$C/web/run.sh" 2>&1); rc=$?
	check "[$sh] a node that cannot strip types is refused with its version" '[ "$rc" = 2 ] && grep -q "node v20.19.2 is too old" <<< "$out"'
	CACHE="$C/cache/a,b" refuses "a comma in the cache's path (it separates the disks)" "must not contain a comma" --check

	# our parts
	copy; ASSETS='' refuses "no release and no directory" "not in a release yet: use --build, or GBOS_WEB_ASSETS" --check
	copy; mkdir -p "$T/part"; cp "$T/assets"/* "$T/part/"; echo "part android.wasX" > "$T/part/android.wasm" # the same size
	ASSETS="$T/part" refuses "a part with another hash" "android.wasm is not the file inputs.tsv names" --check
	check "[$sh] and it is not kept" '[ -z "$(ls "$C/cache/a b/parts")" ]'
	rm -f "$T/part/android.wasm"; ASSETS="$T/part" refuses "a part that is not there" "no android.wasm in" --check
	copy; sed 's/^virgl.wasm.*/virgl.wasm	PENDING	1	x/' "$C/web/inputs.tsv" > "$T/i" && cp "$T/i" "$C/web/inputs.tsv"
	refuses "a manifest row without a hash" "no SHA-256 for virgl.wasm" --check

	# the SDK and the vendor partition
	copy; export STUB_BAD_SDK=1; refuses "an SDK with another hash" "the SDK in .* is not what" --check; unset STUB_BAD_SDK
	check "[$sh] and it is not kept" '[ -z "$(find "$C/cache/a b" -maxdepth 1 -name "sdk-*")" ]'
	copy; export STUB_BAD=1; refuses "a vendor download with another hash" "the download is not the file" --check; unset STUB_BAD
	check "[$sh] and it is not kept" '[ ! -e "$C/cache/a b/vendor-served.erofs" ] && [ ! -e "$C/cache/a b/vendor.erofs" ]'
	copy; echo "0 1 2" > "$C/web/tools/vendor-chunks.txt"; refuses "a reordered image with another hash" "the reordered image is not the file" --check
	check "[$sh] and it is not kept" '[ ! -e "$C/cache/a b/vendor.erofs" ] && [ ! -e "$C/cache/a b/vendor.erofs.part" ]'
	for m in "0 1" "0 1 1" "0+4"; do
		copy; echo "$m" > "$C/web/tools/vendor-chunks.txt"; run --check
		check "[$sh] a chunk map that does not fit ($m) is refused" '[ "$rc" != 0 ] && grep -q "unremap: the map does not" <<< "$out"'
	done

	# the recovery file
	copy; echo "another file 1234" > "$T/other.zip"
	refuses "a recovery file with another hash" "other.zip is not the recovery file this was tested with" --recovery "$T/other.zip" --check
	refuses "both ways to name a recovery file" "exclude each other" --recovery "$T/other.zip" --download-recovery

	# a whole start
	copy; : > "$T/curl.log"; cp "$T/dl/recovery.zip" "$T/mine.zip"
	run --recovery "$T/mine.zip" --check; check "[$sh] everything is fetched and checked" '[ "$rc" = 0 ] && cmp -s "$T/vendor" "$C/cache/a b/vendor.erofs"'
	check "[$sh] nothing is written beside the user's recovery file" '[ -z "$(find "$T" -maxdepth 1 -name "mine.zip.*")" ]'
	check "[$sh] downloads and their redirects are https only" 'grep -q -- "--proto =https --proto-redir =https" "$T/curl.log"'
	: > "$T/curl.log"; run --check; check "[$sh] a second run fetches nothing" '[ "$rc" = 0 ] && [ ! -s "$T/curl.log" ]'
	echo damage >> "$C/cache/a b/parts/virgl.wasm"; run --check
	check "[$sh] a damaged file in the cache is replaced" '[ "$rc" = 0 ] && cmp -s "$T/assets/virgl.wasm" "$C/cache/a b/parts/virgl.wasm"'
	port=$((20000 + RANDOM % 20000))
	env STUB_DIR="$T" PATH="$T/bin:$PATH" GBOS_WEB_CACHE="$C/cache/a b" "$sh" "$C/web/run.sh" --port "$port" > "$T/server.log" 2>&1 < /dev/null & server=$!
	get() { "$NODE" -e 'fetch(process.argv[1]).then(async (r) => { process.stdout.write(r.status + " " + (await r.text())); }, () => process.exit(1))' "http://127.0.0.1:$port$1"; }
	gives() { grep -q -- "$2" <<< "$(get "$1")"; }
	for _ in $(seq 100); do get /config.json > /dev/null 2>&1 && break; sleep 0.1; done
	out=$(cat "$T/server.log")
	check "[$sh] it prints the page's address" 'grep -q "http://127.0.0.1:$port/?image=own" <<< "$out"'
	check "[$sh] the address keeps the started desktop, and it says so" 'grep -q "http://127.0.0.1:$port/?image=own.*&snap=auto$" <<< "$out" && grep -q "keeps the started desktop too" <<< "$out"'
	check "[$sh] the page, the SDK without types, the parts and the vendor disk are served" \
'gives / "recovery file" && gives /sdk/js/core/instance.ts "one         = 1" && gives /kernel.wasm "^200 out of part android.wasm" && gives /virgl/virgl.mjs "part virgl.mjs" && gives /disk/4 "^200 AAAA" && gives /disk/0 "gbos-boot"'
	check "[$sh] there is no disk 1 to 3: those come from the user's file, in the browser" 'gives /disk/1 ^404 && gives /disk/3 ^404'
	check "[$sh] without a file, the page can get the image from Google, through this server" 'gives /config.json "\"recovery\":\"/recovery\"" && grep -q "Press the button in the page" <<< "$out"'
	refuses "a port that is in use" "port $port is in use" --port "$port"
	kill "$server"; wait "$server" 2>/dev/null; server=''
done
echo "web/run.sh tests: $pass passed, $fail failed"
[ "$fail" = 0 ]
