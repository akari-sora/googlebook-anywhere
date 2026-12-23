#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""mkboot.py INIT ADD_DIR OUT.tar: the tar of our boot image (label kwroot): gbos-init as /usr/local/sbin/kw-init, the
overlay's files under /gbos/add with SELinux labels, and the empty mount points. No Google bytes."""
import hashlib, io, os, sys, tarfile
init, add, out = sys.argv[1:4]
T = tarfile.open(out, "w", format=tarfile.PAX_FORMAT)
def ent(name, data=None, mode=0o644, typ=tarfile.REGTYPE, label="system_file", link=""):
    t = tarfile.TarInfo(name); t.mode = mode; t.type = typ; t.uid = t.gid = 0; t.mtime = 1782000000; t.linkname = link
    t.pax_headers = {"SCHILY.xattr.security.selinux": f"u:object_r:{label}:s0\0"}
    if data is not None: t.size = len(data)
    T.addfile(t, io.BytesIO(data) if data is not None else None)
def d(name): ent(name, None, 0o755, tarfile.DIRTYPE)
h = hashlib.sha256(open(init, "rb").read())
files = []
for r, ds, fs in os.walk(add):
    ds.sort()
    for f in sorted(fs):
        p = os.path.join(r, f); files.append((os.path.relpath(p, add), open(p, "rb").read(), os.access(p, os.X_OK)))
for n, b, x in files: h.update(n.encode()); h.update(b)
ident = "gbos-" + h.hexdigest()[:16]
for x in "bin data dev etc proc run sbin sys tmp mnt usr usr/lib usr/local usr/local/sbin gbos gbos/add".split(): d(x)
ent("usr/lib/kw-distro", b"googlebook\n"); ent("usr/lib/kw-image", ident.encode() + b"\n")
ent("usr/local/sbin/kw-init", open(init, "rb").read(), 0o755)
seen = set()
for n, b, x in files:
    parts = n.split("/")[:-1]
    for i in range(1, len(parts) + 1):
        q = "/".join(parts[:i])
        if q not in seen: seen.add(q); d("gbos/add/" + q)
    lab = "vendor_configs_file" if n.startswith("vendor/") else "gbos_exec" if x and n.startswith("usr/lib/gbos/") else "system_file"
    ent("gbos/add/" + n, b, 0o755 if x else 0o644, label=lab)
T.close(); print(ident)
