#!/bin/bash
# The packages of install/docker/Dockerfile are enough for the host check of install/install.sh. For CI: run it as root in a
# fresh container of the image that the Dockerfile starts from; it installs exactly the Dockerfile's packages.
# (The build itself needs an x86-64 host and about 20 GB of downloads; this check needs neither.)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
D="$ROOT/install/docker/Dockerfile"
[ "$(id -u)" = 0 ] || { echo "run as root in a throwaway container"; exit 2; }
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; chmod 755 "$T"

# the words between "apt-get install" and the next "&&"
packages=$(sed -e 's/\\$//' "$D" | tr '\n' ' ' | sed -e 's/.*apt-get install//' -e 's/&&.*//' | tr -s ' ' '\n' | grep -v '^-' | sort -u)
[ "$(wc -w <<< "$packages")" -gt 20 ] || { echo "FAIL cannot read the package list of $D"; exit 1; }
for x in gcc unzip debugfs flex mcopy; do ! command -v "$x" > /dev/null || { echo "FAIL not a fresh container: $x is there already"; exit 1; }; done
apt-get update -qq
# shellcheck disable=SC2086  # one word per package
apt-get install -y -qq --no-install-recommends $packages > /dev/null
echo "PASS the Dockerfile's $(wc -w <<< "$packages") packages install"

mkdir "$T/bin" "$T/work"; chown nobody "$T/work"
if [ "$(uname -m)" != x86_64 ]; then             # CI runs on another architecture; the check itself does not care
    printf '#!/bin/sh\n[ "$1" != -m ] || { echo x86_64; exit; }\nexec /usr/bin/uname "$@"\n' > "$T/bin/uname"
    chmod 755 "$T/bin/uname"
fi
check() { runuser -u nobody -- env PATH="$T/bin:$PATH" "$@" bash "$ROOT/install/install.sh" --check-host --no-selftest --skip-space-check --work "$T/work"; }
for profile in "$ROOT"/profiles/*/; do
    [ -f "$profile/profile.toml" ] || continue
    check GBOS_PROFILE="${profile%/}" || { echo "FAIL $(basename "$profile"): the container lacks something"; exit 1; }
    echo "PASS $(basename "$profile"): the container has what install.sh asks for"
done
# the check does look: without one package it must fail
apt-get remove -y -qq libdw-dev > /dev/null
if check > "$T/out" 2>&1 || ! grep -q "dwarf.h" "$T/out"; then echo "FAIL a missing package was not noticed"; cat "$T/out"; exit 1; fi
echo "PASS a missing package is noticed"

# the shared kernel tools are linked with this compiler
apt-get install -y -qq --no-install-recommends libdw-dev > /dev/null
printf '#include <gelf.h>\n#include <dwarf.h>\n#include <openssl/opensslv.h>\nint main(void) { return elf_version(EV_CURRENT) == EV_NONE; }\n' > "$T/x.c"
gcc -o "$T/x" "$T/x.c" -lelf && "$T/x"
echo "PASS a program with the kernel tools' libraries compiles, links and runs"
echo "container packages: OK"
