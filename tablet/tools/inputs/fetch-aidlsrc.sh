#!/bin/sh
# fetch-aidlsrc.sh OUTDIR [SET]: rebuild gitignored/SET (AOSP AIDL/HAL/binder sources the guest HALs are built from) from
# pinned AOSP commits, then check every file against SET/SET.sha256. SET is aidlsrc (default) or aidlsrc-audio
# (guest/hal/audio only). Pins and the reasons live in SET/pins.txt. Needs curl and python3 >= 3.9; gen/ also needs the
# pinned build-tools aidl (macOS or Linux x86_64; elsewhere pass AIDL=<build-tools 36.0.0 aidl>). OUTDIR must not exist yet
# (an existing OUTDIR is only verified).
. "$(dirname "$0")/lib.sh"
OUT=${1:?usage: fetch-aidlsrc.sh OUTDIR [SET]}; SET=${2:-aidlsrc}
A=$INPUTS_DIR/aidlsrc
PINS=$INPUTS_DIR/$SET/pins.txt
LIST=$INPUTS_DIR/$SET/$SET.sha256

if [ -e "$OUT" ]; then
  py "$A/aidlsrc.py" verify "$LIST" "$OUT" || die "$OUT exists and differs from $SET.sha256; move it away and rerun"
  say "$OUT already matches $SET.sha256"; exit 0
fi
mkdir -p "$(dirname "$OUT")"
STAGE=$OUT.partial.$$
WORK=$(mktemp -d "${TMPDIR:-/tmp}/aidlsrc.XXXXXX")
trap 'rm -rf "$WORK" "$STAGE"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

get() {  # get URL FILE: gitiles builds archives per request (fresh mtimes), so files are checked after extraction instead
  n=0
  until curl -fsSL --retry 5 --retry-delay 5 --connect-timeout 30 -o "$2" "$1"; do
    n=$((n + 1)); [ $n -lt 5 ] || die "download failed: $1"; sleep 10
  done
}

mkdir -p "$WORK/dl"
py "$A/aidlsrc.py" urls "$PINS" > "$WORK/urls"
while read -r name url; do say "get $name"; get "$url" "$WORK/dl/$name"; done < "$WORK/urls"

if ! grep -q '^gen ' "$PINS"; then
  aidl=   # nothing to generate in this set
elif [ -n "${AIDL:-}" ]; then
  aidl=$AIDL
else
  bt=$(py "$A/aidlsrc.py" buildtools "$PINS")
  set -- $bt  # url sha256 cache-name host
  zip=$(fetch "$1" "$2" "$3")
  aidl=$(py "$A/aidlsrc.py" install-aidl "$PINS" "$zip" "$4" "$RH_TOOLS/build-tools-36.0.0-$4")
fi

say "assemble $STAGE"
py "$A/aidlsrc.py" assemble "$PINS" "$WORK/dl" "$STAGE"
[ -z "$aidl" ] || { say "gen/ with $aidl"; py "$A/aidlsrc.py" gen "$PINS" "$STAGE" "$aidl"; }
py "$A/aidlsrc.py" verify "$LIST" "$STAGE" || die "$SET does not match $SET.sha256 (staged tree removed)"
mv "$STAGE" "$OUT"
say "$SET ready: $OUT"
