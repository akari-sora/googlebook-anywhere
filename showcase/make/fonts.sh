#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# Fetch the fonts whose outlines are drawn in the pictures (all SIL Open Font License 1.1) and check them. Usage: fonts.sh [DIR]
set -euo pipefail
d=${1:-$HOME/.cache/googlebook-showcase/fonts}; mkdir -p "$d"
while read -r sha name url; do
	[ -f "$d/$name" ] || curl -fsL --proto '=https' -o "$d/$name" "https://raw.githubusercontent.com/google/fonts/main/ofl/$url"
	[ "$( (sha256sum "$d/$name" 2>/dev/null || shasum -a 256 "$d/$name") | cut -c1-64)" = "$sha" ] || { echo "fonts.sh: $d/$name is not the file the pictures were made with" >&2; exit 1; }
done <<'LIST'
b184bd7e6ca8348bbaecec98951565729d7e89b7872d4898a1f9981342b5b64c anybody.ttf anybody/Anybody%5Bwdth,wght%5D.ttf
b24f1812584816958afcf22e22d08e44318c5e51651e25d2438efdde389b33b1 instrument.ttf instrumentsans/InstrumentSans%5Bwdth,wght%5D.ttf
c3467843ec1c2574b05fbcfd7147c7bfbcf63ddca8fc2bcb9d117f1bfb1b22e7 martianmono.ttf martianmono/MartianMono%5Bwdth,wght%5D.ttf
864727d210d54f2537bbe23b3a839436c3992af72de9322af5270897246bd44f tc.ttf notosanstc/NotoSansTC%5Bwght%5D.ttf
a3041811a78c361b1de50f953c805e0244951c21c5bd412f7232ef0d899af0da sc.ttf notosanssc/NotoSansSC%5Bwght%5D.ttf
c2f3b4d463500a2ddcd3849cded1fceeb9fd6d1c32e6cbecd568453ba50fc68f jp.ttf notosansjp/NotoSansJP%5Bwght%5D.ttf
LIST
echo "$d"
