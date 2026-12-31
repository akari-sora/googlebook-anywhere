#!/bin/sh
# Derive the inputs that are plain copies of (or simple functions of) files in the Quartz guest root:
# restore/Phonesky.apk, policy/plat_sepolicy.cil, scratch/research/rehost-boot/bin/* (18 Quartz libraries, incl.
# libbinder_ndk.so and linker64) and scratch/research/rehost-boot/ref/* (mkoverlay.sh's REF: SELinux contexts,
# init rc files, build.prop, apex-info.json, and product_property_contexts with comments and blank lines removed).
#
#   tools/inputs/derive-from-root.sh OUTDIR [ROOT]     ROOT defaults to OUTDIR/quartz-root-p29
#
# The table is tools/inputs/derive/from-root.txt: dest, source in the root, pinned sha256. Every output is checked.
. "$(dirname "$0")/lib.sh"
OUT=${1:?usage: derive-from-root.sh OUTDIR [ROOT]}
ROOT=${2:-$OUT/quartz-root-p29}
guard_out "$OUT"
[ -d "$OUT" ] || private_dir "$OUT"
[ -d "$ROOT/system" ] || die "no guest root at $ROOT (run build-quartz-root.sh first)"
py - "$INPUTS_DIR/derive/from-root.txt" "$ROOT" "$OUT" <<'EOF'
import hashlib, os, sys
table, root, out = sys.argv[1:]
n = 0
for line in open(table, encoding='utf-8'):
    if line.startswith('#') or not line.strip():
        continue
    dest, src, want = line.split()
    rule = None
    if '|' in src:
        src, rule = src.split('|')
    data = open(os.path.join(root, src), 'rb').read()
    if rule == 'strip-comments':  # same as: grep -v -e '^#' -e '^$'
        data = b''.join(l for l in data.splitlines(True) if not l.startswith(b'#') and l not in (b'\n', b''))
    elif rule:
        raise SystemExit('unknown rule ' + rule)
    got = hashlib.sha256(data).hexdigest()
    if got != want:
        raise SystemExit('sha256 mismatch for %s from %s: got %s, pinned %s' % (dest, src, got, want))
    p = os.path.join(out, dest)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p + '.part', 'wb') as f:
        f.write(data)
    os.replace(p + '.part', p)
    n += 1
print('derive-from-root: %d files written and checked' % n)
EOF
