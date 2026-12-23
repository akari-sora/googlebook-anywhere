#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# check-policy.sh DIR [OUT]: do our rules (add/usr/lib/gbos/gbos.cil) compile with the image's policy, and which of Android's own
# "neverallow" rules does the whole break? DIR holds the policy files as they lie in the partitions, taken out with `dump.erofs --cat`:
#   DIR/system/etc/selinux/…  DIR/system_ext/etc/selinux/…  DIR/product/etc/selinux/…  (official image)  DIR/vendor/etc/selinux/…  (virtual vendor)
# They belong to the user's image and stay out of git. Needs secilc (Debian package). Android's own compiler does this check for a
# device's build and init skips it (-N), so the guest never says any of this.
# The broken rules must be exactly the ones listed here, each with its reason. Exit 1: it does not compile, a rule is broken that is
# not listed, or a listed one no longer is.
known() { cat <<'LIST'
ours|gbos vendor_configs_file (file (getattr open read map mounton relabelto: vendor_file_type (file (relabelto|postfs binds a copy of a vendor file without two of its lines over it; the copy gets the file's own label
ours|gbos vendor_configs_file (file (getattr open read map mounton relabelto: vendor_file_type (file (mounton|the same copy: binding it over the vendor's file
ours|init cgroup_desc_file (file (relabelto: system_file_type (file (relabelto|gbos-init's copy of cgroups.json is made before there is a policy; init gives it the image's own label before the first service
ours|init system_file (dir (relabelto: system_file_type (dir (relabelto|the same for the two directories it lies in, which the overlay copied up without theirs
ours|kernel gbos_lower (dir (getattr open read search ioctl lock: vendor_overlay_file (dir (|the root is an overlay, and overlayfs also asks whether its mounter (the domain kernel, in which no program runs) may read; the caller's own check stays
ours|kernel gbos_lower (file (getattr open read map ioctl lock: vendor_overlay_file (file (open|the same, for the files in that directory
ours|kernel gbos_mount_point (dir (getattr: mirror_data_file (dir (|the same, for the label of the empty directory that something is mounted on
vendor|system_server_202604 self (process (execmem: self (process (execmem|not ours: the virtual vendor's policy lets system_server make memory both writable and executable
LIST
} # who made it|the rule that is allowed: Android's neverallow|why
set -euo pipefail
d=${1:?the directory with the policy files}; here=$(cd "$(dirname "$0")" && pwd); o=${2:-$(mktemp -d)}; mkdir -p "$o"; v=$(cat "$d/vendor/etc/selinux/plat_sepolicy_vers.txt")
f=(); for x in system/etc/selinux/plat_sepolicy.cil "system/etc/selinux/mapping/$v.cil" system_ext/etc/selinux/system_ext_sepolicy.cil "system_ext/etc/selinux/mapping/$v.cil" \
 product/etc/selinux/product_sepolicy.cil "product/etc/selinux/mapping/$v.cil" vendor/etc/selinux/plat_pub_versioned.cil vendor/etc/selinux/vendor_sepolicy.cil "system/etc/selinux/plat_sepolicy_genfs_$v.cil"; do
 [ -f "$d/$x" ] || continue; n=$o/${x//\//_}; cp "$d/$x" "$n"; f+=("$n"); done
cp "$here/add/usr/lib/gbos/gbos.cil" "$o/gbos.cil"; f+=("$o/gbos.cil")
# a compiler older than the image does not know its newest capabilities of the policy format; they change no rule
for _ in 1 2 3 4 5 6 7 8; do secilc -m -M true -G -N -c 30 "${f[@]}" -o "$o/policy" -f /dev/null > "$o/err" 2>&1 && break
 c=$(sed -nE 's/^Invalid policycap \(([a-z0-9_]+)\).*/\1/p' "$o/err" | head -1); [ -n "$c" ] || { tail -20 "$o/err"; exit 1; }
 echo "left out for this compiler: policycap $c"; for x in "${f[@]}"; do sed -i.bak "/^(policycap $c)/d" "$x"; done; done
[ -s "$o/policy" ] || { tail -20 "$o/err"; exit 1; }
secilc -v -m -M true -G -c 30 "${f[@]}" -o "$o/checked" -f /dev/null > "$o/never" 2>&1 || true # -v: every rule that breaks one, not the first four
awk '/neverallow check failed/ {getline r; sub(/^ +\(neverallow [^ ]+ /, "", r); src=""} /allow at/ {src=($0 ~ /gbos\.cil/) ? "ours" : "vendor"; getline a; sub(/^ +\(allow /, "", a); print src "|" a "|" r}' "$o/never" | sort -u > "$o/broken"
known | awk -F'|' -v broken="$o/broken" '
	{ split($2, p, ": "); from[NR] = p[1]; what[NR] = p[2]; who[NR] = $1; why[NR] = $3 }
	END { while ((getline line < broken) > 0) { split(line, b, "|"); hit = 0
			for (i = 1; i <= NR; i++) if (b[1] == who[i] && index(b[2], from[i] ")") == 1 && index(b[3], what[i]) == 1) { hit = i; seen[i] = 1 }
			printf "%s  %-6s (allow %s\n        breaks (neverallow ... %s\n        %s\n", hit ? "known" : "NEW  ", b[1], substr(b[2], 1, 110), substr(b[3], 1, 110), hit ? why[hit] : "not in the list of this script"; if (!hit) bad = 1 }
		for (i = 1; i <= NR; i++) if (!seen[i]) { print "GONE   " who[i] " " from[i] " / " what[i] ": listed, but no longer broken"; bad = 1 } exit bad }' && ok=1 || ok=0
echo "checked with policy version $v"; [ $ok = 1 ]
