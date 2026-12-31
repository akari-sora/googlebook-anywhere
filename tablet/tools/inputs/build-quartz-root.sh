#!/bin/sh
# Rebuild the rehost guest root `quartz-root-p29` from Google's official Quartz recovery image, build 16560795.
#
#   tools/inputs/build-quartz-root.sh OUTDIR
#
# Writes OUTDIR/quartz-root-p29/ (the root, with guest/sha-guest.txt copied in) and
# OUTDIR/quartz-root-p29-case-collisions.tar (the 14 product/media/audio .ogg files whose names differ only by case;
# on a case-insensitive file system the directory keeps one of each pair and the tar keeps both).
#
# Steps, all checked: pinned recovery.zip (sha256) -> GPT + LP metadata -> system_a, system_ext_a, product_a erofs
# images (tools/inputs/quartz/recovery_stream.py, also checks the raw disk sha256) -> fsck.erofs extraction
# (tools/inputs/build-erofs.sh) -> 40 APEX payloads of system, system_ext and product flattened into apex/ by the
# repo's own tools/boot/apex_extract.py, which also writes apex/.apex-info.json -> every file checked against
# guest/sha-guest.txt and the tree (dirs, symlinks) against tools/inputs/quartz/tree.txt.
# The extraction happens on a case-sensitive volume: on macOS a sparse APFS image under the work dir (hdiutil, no sudo).
# Disk: ~8 GB download cache, ~10 GB work (removed at the end unless RH_KEEP_WORK=1), ~6 GB output. Time: ~15 min.
. "$(dirname "$0")/lib.sh"
OUT=${1:?usage: build-quartz-root.sh OUTDIR}
Q=$INPUTS_DIR/quartz

ZIP_URL=https://dl.google.com/device/recovery/quartz-user/16560795/recovery.zip
ZIP_SHA=6acee001fe305b9e9dc32e98f46b2ab9687ab1568247f76805a796f6bc120ce1   # 7,668,426,177 bytes, ETag "700c870"
RAW_SHA=bd4ae401cf03ab4732bd784a3fd9ed1e605f821f00e240e59c48de1d82fbd81f   # android-desktop_signed_recovery_image.bin
APEX_INFO_SHA=2c72889bca062f4ce5db7c2e3ce8bc9c763f43544ed4d4c9858de20c4183c0fb
NAME=quartz-root-p29

guard_out "$OUT"
[ ! -e "$OUT/$NAME" ] || die "$OUT/$NAME exists; use a new OUTDIR"
[ -d "$OUT" ] || private_dir "$OUT"
OUT=$(cd "$OUT" && pwd -P)
FSCK=$(sh "$INPUTS_DIR/build-erofs.sh")
# apex_extract.py calls `debugfs -R 'rdump / DIR' IMG` for the one ext4 APEX (cts.shim); provide it without e2fsprogs.
mkdir -p "$RH_TOOLS/bin"
printf '#!/bin/sh\nexec python3 -I "%s" "$@"\n' "$INPUTS_DIR/ext4extract.py" > "$RH_TOOLS/bin/debugfs"
chmod 755 "$RH_TOOLS/bin/debugfs"
PATH=$RH_TOOLS/bin:$PATH; export PATH

ZIP=$(fetch "$ZIP_URL" "$ZIP_SHA" quartz-16560795-recovery.zip)

WORK=${RH_WORK:-$OUT}/.work-$NAME   # always a dedicated subdir: it is deleted
rm -rf "$WORK"; mkdir -p "$WORK"
C=$WORK
if [ "$(uname -s)" = Darwin ]; then
  say "case-sensitive work volume"
  hdiutil create -quiet -size 40g -type SPARSE -fs "Case-sensitive APFS" -volname rhq "$WORK/cs.sparseimage"
  mkdir -p "$WORK/cs"
  hdiutil attach -quiet -nobrowse -mountpoint "$WORK/cs" "$WORK/cs.sparseimage"
  trap 'hdiutil detach -quiet "$WORK/cs" 2>/dev/null || hdiutil detach -force -quiet "$WORK/cs" 2>/dev/null || true' EXIT
  C=$WORK/cs
fi

say "LP partitions from the recovery image (reads the whole 19 GB disk member to check its CRC and sha256)"
py "$Q/recovery_stream.py" "$ZIP" "$C/lp" system_a system_ext_a product_a > "$WORK/lp.json"
py - "$WORK/lp.json" "$RAW_SHA" <<'EOF'
import json, sys
d = json.load(open(sys.argv[1]))
if d.get('raw_image_sha256') != sys.argv[2] or d.get('format_checks') != 'PASS' or d.get('zip_member_crc') != 'PASS':
    raise SystemExit('recovery image check failed: %r' % {k: d.get(k) for k in ('raw_image_sha256', 'format_checks', 'zip_member_crc')})
print('raw disk sha256 ok; partitions', d['partitions'])
EOF

say "erofs extraction"
R=$C/$NAME
mkdir -p "$R"
"$FSCK" --extract="$R" --preserve-perms "$C/lp/system_a.img"
rm -f "$C/lp/system_a.img"
for p in system_ext product; do
  mkdir -p "$R/$p"
  "$FSCK" --extract="$R/$p" --preserve-perms --overwrite "$C/lp/${p}_a.img"
  rm -f "$C/lp/${p}_a.img"
done

say "APEX payloads (system, system_ext, product; vendor APEXes are not part of the guest root)"
py "$REPO/tools/boot/apex_extract.py" "$R/apex" "$FSCK" \
  "system:$R/system/apex" "system_ext:$R/system_ext/apex" "product:$R/product/apex" > "$WORK/apex.log"
check_sha256 "$R/apex/.apex-info.json" "$APEX_INFO_SHA"
cp "$REPO/guest/sha-guest.txt" "$R/sha-guest.txt"

say "verify against guest/sha-guest.txt and the committed tree listing"
py "$Q/rootcheck.py" "$R" "$REPO/guest/sha-guest.txt" "$Q/tree.txt"

say "write $OUT/$NAME and the case-collision tar"
py "$Q/rootcheck.py" --collisions "$R" "$OUT/$NAME-case-collisions.tar"
mkdir -p "$OUT/$NAME"
# tar keeps symlinks, modes and the image mtimes; COPYFILE_DISABLE stops macOS tar from adding ._ files
(cd "$R" && COPYFILE_DISABLE=1 tar -cf - .) | (cd "$OUT/$NAME" && tar -xpf -)
py "$Q/rootcheck.py" --place-pairs "$OUT/$NAME" "$OUT/$NAME-case-collisions.tar"
py "$Q/rootcheck.py" --case-insensitive-ok "$OUT/$NAME" "$REPO/guest/sha-guest.txt" "$Q/tree.txt" "$OUT/$NAME-case-collisions.tar"
if [ "${RH_KEEP_WORK:-0}" != 1 ]; then
  [ "$C" = "$WORK" ] || { hdiutil detach -quiet "$WORK/cs"; trap - EXIT; }
  rm -rf "$WORK"
fi
say "done: $OUT/$NAME"
