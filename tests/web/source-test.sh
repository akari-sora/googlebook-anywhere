#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# source-test.sh: web/source/source.sh without network and docker, on small made-up repositories: packing twice gives the
# same bytes, unpacking gives back the very commits the build asks for, and wrong files are refused. Linux (GNU tar, xz).
#   bash tests/web/source-test.sh        GBOS_WEB_DIR: another web/ to test (tests/web/mutate.py)
# shellcheck disable=SC2034 # X and rc are used in the quoted checks
set -u
here=$(cd "$(dirname "$0")" && pwd); WEB=${GBOS_WEB_DIR:-$here/../../web}
[ "$(uname -s)" = Linux ] || { echo "SKIP source-test: source.sh runs in a Linux container (GNU tar)"; exit 0; }
for c in git xz sha256sum; do command -v $c >/dev/null || { echo "source-test: $c is missing" >&2; exit 1; }; done
T=$(mktemp -d "${TMPDIR:-/tmp}/gbos-source-test.XXXXXX"); pass=0 fail=0
export HOME=$T GIT_CONFIG_NOSYSTEM=1 GIT_AUTHOR_DATE=2026-01-01T00:00:00Z GIT_COMMITTER_DATE=2026-01-01T00:00:00Z
git config --global user.name t; git config --global user.email t@example.invalid; git config --global init.defaultBranch main
check() { if eval "$2"; then pass=$((pass + 1)); echo "PASS $1"; else fail=$((fail + 1)); echo "FAIL $1: $(tail -3 "$T/log" 2>/dev/null | tr '\n' ' ')"; fi; }

# curl: an address is a file of $T/net; what is not there is a 404
mkdir -p "$T/bin" "$T/net" "$T/repos" "$T/code"
cat > "$T/bin/curl" <<'C'
#!/usr/bin/env bash
while [ $# -gt 0 ]; do case "$1" in -o) out=$2; shift 2 ;; -*) shift ;; 3) shift ;; *) url=$1; shift ;; esac; done
[ -f "$NET/${url##*/}" ] && cp "$NET/${url##*/}" "$out"
C
chmod +x "$T/bin/curl"; export NET=$T/net PATH=$T/bin:$PATH

commit() { # commit NAME: $T/repos/NAME as one more commit on a commit that a shallow fetch leaves out
	local r=$T/repos/$1; git -C "$r" init -q; git -C "$r" config uploadpack.allowAnySHA1InWant true; git -C "$r" commit -q --allow-empty -m first
	git -C "$r" add -A -f . && git -C "$r" commit -q -m "$1"; git -C "$r" rev-parse HEAD
}
for r in linux llvm virgl; do mkdir -p "$T/repos/$r"; echo "$r" > "$T/repos/$r/file"; done
# line ends, an ignored file, a file git archive would leave out, a program, a link: all must come back as they are
printf '* text=auto\nhidden export-ignore\nstamp export-subst\n' > "$T/repos/linux/.gitattributes"; printf 'ignored\n' > "$T/repos/linux/.gitignore"
printf 'a\nb\n' > "$T/repos/linux/ignored"; echo x > "$T/repos/linux/hidden"; printf '$Format:%%H$\n' > "$T/repos/linux/stamp"
printf '#!/bin/sh\n' > "$T/repos/linux/run"; chmod +x "$T/repos/linux/run"; ln -s run "$T/repos/linux/link"
L=$(commit linux) V=$(commit llvm) G=$(commit virgl)
# a file with CRLF line ends in the repository itself, although .gitattributes would change them
b=$(printf 'a\r\nb\r\n' | git -C "$T/repos/linux" hash-object -w --stdin --no-filters); git -C "$T/repos/linux" update-index --add --cacheinfo "100644,$b,crlf"; git -C "$T/repos/linux" commit -q -m crlf; L=$(git -C "$T/repos/linux" rev-parse HEAD)
mkdir -p "$T/repos/unkernel/kernel" "$T/repos/unkernel/gl/wasm"; printf 'LINUX_BASE=%s\nLLVM_COMMIT=%s\n' "$L" "$V" > "$T/repos/unkernel/kernel/build.sh"; echo "VIRGL=$G" > "$T/repos/unkernel/gl/wasm/pins.sh"; echo /vendor/ > "$T/repos/unkernel/.gitignore"
K=$(commit unkernel)
echo "a program" > "$T/net/box.apk"; echo "a tool" > "$T/net/tool-linux.tar.gz"; echo "recipe" > "$T/recipe.tar"

sum() { sha256sum | cut -c1-64; }
tarsum() { printf '* -text -ident -export-subst -export-ignore\n' > "$T/repos/$1/.git/info/attributes"; git -C "$T/repos/$1" -c tar.umask=0022 archive --format=tar "$2" "${@:3}" | sum; rm "$T/repos/$1/.git/info/attributes"; }
list() { # list DIR: a copy of web/source with a list of the made-up inputs
	mkdir -p "$1"; cp "$WEB/source/source.sh" "$1/"
	{
		echo "# a comment" # Linux before unkernel, as in the real list: unkernel is the directory the others go into
		printf '%s\t%s\tMIT\tx\t%s\tgit %s %s\n' linux-1.tar.xz linux "$(tarsum linux "$L")" "$T/repos/linux" "$L" unkernel-1.tar.xz unkernel "$(tarsum unkernel "$K")" "$T/repos/unkernel" "$K" \
			llvm-1.tar.xz llvm "$(tarsum llvm "$V")" "$T/repos/llvm" "$V" virglrenderer-1.tar.xz virgl "$(tarsum virgl "$G")" "$T/repos/virgl" "$G"
		printf 'box.apk\tbox\tGPL\tx\t%s\thttps://gone.invalid/no.apk https://there.invalid/box.apk\n' "$(sum < "$T/net/box.apk")"
		printf 'tool:%s:tool-linux.tar.gz\ttool\tMIT\tnone\t%s\thttps://there.invalid/tool-linux.tar.gz\n' "$(uname -m)" "$(sum < "$T/net/tool-linux.tar.gz")"
	} > "$1/list.tsv"
}
src() { GBOS_WEB_WORK=$1 bash "$2/source.sh" "${@:3}" > "$T/log" 2>&1; }

list "$T/code/a"
mkdir -p "$T/w1"; src "$T/w1" "$T/code/a" pack "$T/one.tar" "$T/recipe.tar" c0ffee
check "it packs every input" '[ -f "$T/one.tar" ] && [ "$(tar tf "$T/one.tar" | wc -l)" -ge 13 ]'
sleep 1.1 # another second: a time that got into the archive shows
mkdir -p "$T/w2"; src "$T/w2" "$T/code/a" pack "$T/two.tar" "$T/recipe.tar" c0ffee
check "packing again elsewhere gives the same bytes" 'cmp "$T/one.tar" "$T/two.tar"'
check "a dead address is passed over for the next one" 'tar xOf "$T/one.tar" googlebook-web-source/box.apk | cmp - "$T/net/box.apk"'

mv "$T/repos" "$T/repos-gone" # no network
mkdir -p "$T/w3"; src "$T/w3" "$T/code/a" tools; src "$T/w3" "$T/code/a" unpack "$T/one.tar"; rc=$?
U=$T/w3/unkernel; X=$U/vendor/src/linux-wasm-kernel
check "it unpacks without a network" '[ "$rc" = 0 ]'
check "each part is a git checkout of the commit the build names" '[ "$(for d in "$U" "$X" "$U/vendor/src/llvm22" "$U/vendor/src/virglrenderer-wasm"; do git -C "$d" rev-parse HEAD; done | tr "\n" " ")" = "$K $L $V $G " ]'
check "the history ends there, as in a shallow clone" 'git -C "$X" log --oneline | wc -l | grep -qx " *1"'
check "files are as in the commit: line ends, ignored, not exported, program, link" '[ "$(sum < "$X/crlf")" = "$(printf "a\r\nb\r\n" | sum)" ] && [ -f "$X/ignored" ] && [ -f "$X/hidden" ] && grep -q Format "$X/stamp" && [ -x "$X/run" ] && [ "$(readlink "$X/link")" = run ]'
check "the package and the tools lie where the build looks" 'cmp "$U/vendor/downloads/box.apk" "$T/net/box.apk" && cmp "$U/vendor/downloads/tool-linux.tar.gz" "$T/net/tool-linux.tar.gz"'

n=0
refuses() { # refuses NAME TEXT: unpacking $T/x (an unpacked archive, changed) must fail and say TEXT
	n=$((n + 1)); mkdir -p "$T/r$n"; tar --transform='s,^\./*,googlebook-web-source/,' -cf "$T/bad$n.tar" -C "$T/x$n" .; src "$T/r$n" "$T/code/a" unpack "$T/bad$n.tar"; rc=$?
	check "refused: $1" '[ "$rc" != 0 ] && grep -q -- "'"$2"'" "$T/log" && [ ! -e "$T/r$n/unkernel/vendor/src/linux-wasm-kernel/.git" ]'
}
open() { mkdir -p "$T/x$1"; tar xf "$T/one.tar" -C "$T/x$1" --strip-components=1; }
sums() { (cd "$T/x$1" && rm SHA256SUMS && LC_ALL=C sha256sum -- * > "$T/sums" && mv "$T/sums" SHA256SUMS); }
open 1; echo damage >> "$T/x1/box.apk"; refuses "a damaged file" "box.apk: FAILED"
open 2; mkdir "$T/other"; tar xJf "$T/x2/linux-1.tar.xz" -C "$T/other"; echo more >> "$T/other/file"; tar cJf "$T/x2/linux-1.tar.xz" -C "$T/other" .; sums 2; refuses "files that are not those of the commit" "is not the tree of its commit"
open 3; sed 's/^author t /author someone /' "$T/x3/linux-1.commit" > "$T/c" && mv "$T/c" "$T/x3/linux-1.commit"; sums 3; refuses "another commit with the same files" "linux-1.commit is not $L"

mv "$T/repos-gone" "$T/repos"; list "$T/code/b"; sed "s/$(sum < "$T/net/box.apk")/$(printf '%064d' 0)/" "$T/code/a/list.tsv" > "$T/code/b/list.tsv"
mkdir -p "$T/w4"; src "$T/w4" "$T/code/b" pack "$T/three.tar" "$T/recipe.tar" c0ffee; check "a download with another hash is not packed" '[ ! -e "$T/three.tar" ] && grep -q "no address has box.apk" "$T/log"'
sed "s/$(tarsum linux "$L")/$(printf '%064d' 0)/" "$T/code/a/list.tsv" > "$T/code/b/list.tsv"
mkdir -p "$T/w5"; src "$T/w5" "$T/code/b" pack "$T/four.tar" "$T/recipe.tar" c0ffee; check "a commit whose files have another hash is not packed" '[ ! -e "$T/four.tar" ] && grep -q "not what list.tsv says" "$T/log"'
echo "web/source tests: $pass passed, $fail failed"; [ "$fail" = 0 ]
