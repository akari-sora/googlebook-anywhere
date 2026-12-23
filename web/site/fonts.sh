#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# Makes site/fonts/*.woff2 again: the two fonts of the page (SIL Open Font License 1.1), cut down to Latin letters, digits and
# punctuation, with all their widths and weights. showcase/make/fonts.sh fetches the originals and checks them; this script stops
# when its result is not what is in Git. Needs uv. Usage: fonts.sh [DIR for the originals]
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd); from=$(bash "$here/../../showcase/make/fonts.sh" "$@" | tail -n 1); out=$(mktemp -d "${TMPDIR:-/tmp}/gbos-fonts.XXXXXX")
for f in anybody instrument; do
	uvx --from 'fonttools[woff]==4.60.1' --with 'brotli==1.1.0' pyftsubset "$from/$f.ttf" --layout-features='*' --flavor=woff2 --output-file="$out/$f.woff2" \
		--unicodes='U+0020-007E,U+00A0-00FF,U+2010-2015,U+2018-201E,U+2026,U+2032,U+2033,U+2212,U+00D7'
	cmp "$out/$f.woff2" "$here/fonts/$f.woff2" || { echo "fonts.sh: $out/$f.woff2 is not the file in site/fonts" >&2; exit 1; }
done
echo "fonts.sh: both are the same as in site/fonts"
