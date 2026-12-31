#!/bin/sh
# Check an inputs dir (e.g. the OUTDIR of build-all.sh) against inputs/manifest.toml.
#
#   tools/inputs/verify.sh DIR [NAME ...]      (NAME: only these manifest rows)
#
# One line per manifest row: OK, MISSING, DIFFERS (bytes are not the pinned ones), RECIPE (a recipe row that was
# rebuilt: equivalent, not identical, by design) or REPLACED (a gap row's path holds the documented substitute). Exit 0 = all present rows match; 1 = something differs;
# 2 = a required input is missing. Read-only for DIR (lib.sh only creates ~/.cache/rehost-inputs and
# ~/.local/share/rehost-inputs). Sizes and file counts in the manifest are informational. Needs python3 >= 3.9.
. "$(dirname "$0")/lib.sh"
[ $# -ge 1 ] || die "usage: verify.sh DIR [NAME ...]"
py "$INPUTS_DIR/verify.py" "$@"
