#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# source.sh: the source archive of the files that build.sh makes. Runs inside the build container: use ../build.sh.
#   pack OUT RECIPE.tar COMMIT  fetch everything list.tsv names, check it, and write one .tar with it, the recipe (this
#                               web/ at COMMIT), a README and SHA256SUMS. The same recipe gives the same bytes.
#   unpack ARCHIVE              put its contents where the build looks for them, so that it fetches no source
#   tools                       fetch the two compilers' archives the build would fetch on its way
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd); W=${GBOS_WEB_WORK:-/work}; D=$W/downloads; U=$W/unkernel
is() { [ "$(sha256sum < "$2" | cut -c1-64)" = "$1" ]; }
# get FILE SHA256 URL...: from the first address that has it
get() {
	local f=$1 sum=$2 u; shift 2
	[ ! -f "$f" ] || ! is "$sum" "$f" || return 0
	mkdir -p "${f%/*}"
	for u in "$@"; do
		if curl -fsSL --retry 3 -o "$f.part" "$u" && is "$sum" "$f.part"; then mv "$f.part" "$f"; return 0; fi
		echo "source.sh: not at $u" >&2
	done
	rm -f "$f.part"; echo "source.sh: no address has ${f##*/} with SHA-256 $sum" >&2; return 1
}

pack() {
	local out=$1 recipe=$2 commit=$3 t file what sum from g
	t=$(mktemp -d "$W/pack.XXXXXX"); mkdir "$t/s"; cp "$recipe" "$t/s/recipe.tar"
	while IFS=$'\t' read -r file what _ _ sum from; do
		echo "== $what"
		# shellcheck disable=SC2086 # a list of words
		set -- $from
		if [ "$1" != git ]; then get "$D/$file" "$sum" "$@"; cp "$D/$file" "$t/s/$file"; continue; fi
		g=$D/${file%.tar.xz}.git
		[ -d "$g" ] || { git init -q --bare "$g.part"; git -C "$g.part" fetch -q --depth 1 "$2" "$3"; mv "$g.part" "$g"; }
		mkdir -p "$g/info"; echo '* -text -ident -export-subst -export-ignore' > "$g/info/attributes" # the files as they are in the commit
		git -C "$g" cat-file commit "$3" > "$t/s/${file%.tar.xz}.commit"
		git -C "$g" -c tar.umask=0022 archive --format=tar "$3" "${@:4}" > "$t/x.tar"
		is "$sum" "$t/x.tar" || { echo "source.sh: $file: the .tar is $(sha256sum < "$t/x.tar" | cut -c1-64), not what list.tsv says" >&2; return 1; }
		xz -6 -T4 --block-size=64MiB -c "$t/x.tar" > "$t/s/$file"; rm "$t/x.tar"
	done < <(grep -Ev '^(#|tool:)' "$here/list.tsv")
	cp "$here/list.tsv" "$t/s/"
	cat > "$t/s/README.txt" <<-TEXT
	The complete source of android.wasm, virgl.mjs, virgl.wasm and gbos-boot.erofs, the prebuilt files of the web module of
	https://gitlab.com/aa22396584/googlebook-anywhere, made from its commit
	$commit
	and of the two LGPL libraries in vendor-small.erofs, the driver image of the page on a web address.

	recipe.tar holds that commit's web/: the build scripts, our patches, the boot image's programs, NOTICES.txt and the
	licences. list.tsv says what each of the other files is, its licence, which of the four files it is in, and where it came
	from. A .commit file is the git commit of the .tar.xz beside it. SHA256SUMS covers everything.

	To build from it, on Linux or macOS with docker:
	  tar xf googlebook-web-source.tar && tar xf googlebook-web-source/recipe.tar
	  GBOS_WEB_SOURCE=googlebook-web-source.tar web/build.sh all OUT
	Compilers are not part of it. Zig, Node.js, Binaryen and Emscripten come from their own addresses, pinned by SHA-256
	(the last rows of list.tsv, and web/kernel/build-android-kernel.sh). The rest are Debian 13's packages, in the version
	Debian has that day.
	TEXT
	(cd "$t/s" && LC_ALL=C sha256sum -- * > "$t/sums" && mv "$t/sums" SHA256SUMS); chmod -R u=rwX,go=rX "$t/s"
	tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner --format=gnu --transform='s,^\./*,googlebook-web-source/,' -cf "$t/out" -C "$t/s" .
	mv "$t/out" "$out"; rm -r "$t"; sha256sum "$out"
}

# repo DIR FILE URL COMMIT: FILE.tar.xz as the git checkout the build expects, with the very commit it names
repo() {
	local dir=$1 f=$2 url=$3 commit=$4 t
	[ ! -e "$dir/.git" ] || { git -C "$dir" cat-file -e "$commit^{commit}"; return; }
	mkdir -p "${dir%/*}"; t=$(mktemp -d "$dir.XXXXXX"); git -C "$t" init -q; git -C "$t" remote add origin "$url"
	echo '* -text -ident -filter -working-tree-encoding' > "$t/.git/info/attributes"
	tar -xJf "$f.tar.xz" -C "$t"; git -C "$t" add -A -f .
	[ "tree $(git -C "$t" write-tree)" = "$(head -1 "$f.commit")" ] || { echo "source.sh: ${f##*/} is not the tree of its commit" >&2; return 1; }
	[ "$(git -C "$t" hash-object -t commit -w "$f.commit")" = "$commit" ] || { echo "source.sh: ${f##*/}.commit is not $commit" >&2; return 1; }
	echo "$commit" > "$t/.git/shallow"; git -C "$t" update-ref --no-deref HEAD "$commit"; rm "$t/.git/info/attributes"
	chmod 755 "$t"; mv -T "$t" "$dir"
}

unpack() {
	local s file from
	mkdir -p "$W/source"; tar -xf "$1" -C "$W/source" --strip-components=1; s=$W/source
	(cd "$s" && sha256sum -c --quiet SHA256SUMS)
	while IFS=$'\t' read -r file _ _ _ _ from; do
		# shellcheck disable=SC2086 # a list of words
		set -- $from
		case "$file" in
		unkernel-*) repo "$U" "$s/${file%.tar.xz}" "$2" "$3" ;;
		linux-*) repo "$U/vendor/src/linux-wasm-kernel" "$s/${file%.tar.xz}" "$2" "$3"; grep -q "$3" "$U/kernel/build.sh" ;;
		llvm-*) repo "$U/vendor/src/llvm22" "$s/${file%.tar.xz}" "$2" "$3"; grep -q "$3" "$U/kernel/build.sh" ;;
		virglrenderer-*) repo "$U/vendor/src/virglrenderer-wasm" "$s/${file%.tar.xz}" "$2" "$3"; grep -q "$3" "$U/gl/wasm/pins.sh" ;;
		*.apk|libva-*|vulkan-headers-*) mkdir -p "$U/vendor/downloads"; cp "$s/$file" "$U/vendor/downloads/" ;;
		esac
	done < <(grep '^unkernel-' "$s/list.tsv"; grep -Ev '^(#|tool:|unkernel-)' "$s/list.tsv") # the others go into unkernel
	for file in "$D"/*-linux*.tar.*; do [ ! -f "$file" ] || cp "$file" "$U/vendor/downloads/"; done # tools fetched before
}

tools() {
	local file sum from
	while IFS=$'\t' read -r file _ _ _ sum from; do
		# shellcheck disable=SC2086 # a list of words
		case "$file" in "tool:$(uname -m):"*) get "$D/${file##*:}" "$sum" $from ;; esac
	done < <(grep '^tool:' "$here/list.tsv")
}
"$@"
