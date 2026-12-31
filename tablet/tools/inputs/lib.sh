# Shared helpers for tools/inputs/*.sh. POSIX sh; runs on a clean macOS (Command Line Tools only, no Homebrew)
# or Linux (curl, python3 >= 3.9, a C compiler, tar, unzip). Source it: . "$(dirname "$0")/lib.sh"
#
# Downloads are cached in $RH_CACHE (default ~/.cache/rehost-inputs) and verified against a pinned SHA-256 before use.
# Tools built from pinned sources live in $RH_TOOLS (default ~/.local/share/rehost-inputs). Nothing goes to /usr or
# /opt, nothing needs sudo. Google and third-party bytes never go into git; only their hashes do.
set -eu
RH_CACHE=${RH_CACHE:-$HOME/.cache/rehost-inputs}
RH_TOOLS=${RH_TOOLS:-$HOME/.local/share/rehost-inputs}
INPUTS_DIR=$(cd "$(dirname "$0")" && pwd -P)
REPO=$(cd "$INPUTS_DIR/../.." && pwd -P)
private_dir() { mkdir -p "$1" && chmod 700 "$1"; }  # inputs hold Google binaries: owner only
private_dir "$RH_CACHE"; private_dir "$RH_TOOLS"

say() { printf '== %s\n' "$*" >&2; }
die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }

sha256() {  # sha256 FILE -> hex digest
  if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -d' ' -f1
  else shasum -a 256 "$1" | cut -d' ' -f1; fi
}

check_sha256() {  # check_sha256 FILE SHA256
  got=$(sha256 "$1")
  [ "$got" = "$2" ] || die "sha256 mismatch for $1: got $got, pinned $2"
}

fetch() {  # fetch URL SHA256 NAME -> prints the cached path; resumes partial downloads; fails closed on hash mismatch
  url=$1 want=$2 name=$3 out=$RH_CACHE/$3
  if [ -f "$out" ] && [ "$(sha256 "$out")" = "$want" ]; then echo "$out"; return; fi
  say "fetch $name"
  n=0
  until [ -f "$out.part" ] && [ "$(sha256 "$out.part")" = "$want" ] ||  # a complete .part left by a killed run
        curl -fsSL --retry 5 --retry-delay 5 --connect-timeout 30 -C - -o "$out.part" "$url" >&2; do
    n=$((n + 1)); [ $n -lt 5 ] || die "download failed: $url"; sleep 10
  done
  got=$(sha256 "$out.part")
  [ "$got" = "$want" ] || { mv "$out.part" "$out.bad"; die "sha256 mismatch for $url: got $got, pinned $want (kept $out.bad)"; }
  mv "$out.part" "$out"; echo "$out"
}

guard_out() {  # refuse to write into the reference inputs dir (it is read-only for these scripts)
  [ ! -e "$1/MANIFEST.sha256" ] ||  # only the reference dir has it (not a manifest row, so never fetched or built)
    die "$1 looks like the reference inputs dir (read-only); write to a new OUTDIR"
}

py() { python3 -I "$@"; }  # never pick up modules from the working directory

need_cc() {
  command -v cc >/dev/null 2>&1 || die "no C compiler: macOS 'xcode-select --install'; Linux: the distribution's gcc/build-essential"
}

jobs_n() { n=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4); [ "$n" -gt 8 ] && n=8; echo "${RH_JOBS:-$n}"; }
