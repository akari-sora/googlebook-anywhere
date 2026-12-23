#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Takes the kernel, its configuration and the first ramdisks out of the boot partitions. From the gbos-vm checkout."""
import gzip
import struct
import subprocess
import sys
import zlib
from pathlib import Path

sys.path.insert(0, "image")
from cpio_tools import read

folder = Path("work/recovery")
dest = Path("work/ota-probe")
dest.mkdir(exist_ok=True)
def inflate(data):
    if data[:2] == b"\x1f\x8b":
        return gzip.decompress(data)
    if data[:4] in (b"\x02!L\x18", b"\x04\x22M\x18"):
        return subprocess.check_output(["lz4", "-d", "-c"], input=data)
    assert data[56:60] == b"ARM\x64" or data[:6] == b"070701", data[:64].hex()
    return data
boot = (folder / "boot.img").read_bytes()
init = (folder / "init_boot.img").read_bytes()
vendor = (folder / "vendor_boot.img").read_bytes()
u32 = lambda data, offset: struct.unpack_from("<I", data, offset)[0]
assert boot[:8] == init[:8] == b"ANDROID!" and vendor[:8] == b"VNDRBOOT"
image = inflate(boot[4096:4096+u32(boot, 8)])
(dest / "kernel.Image").write_bytes(image)
print("boot image", len(image), "version", u32(boot, 40))
if (offset := image.find(b"IKCFG_ST")) >= 0:
    (dest / "kernel.config").write_bytes(zlib.decompressobj(31).decompress(image[offset+8:]))
(initrd := dest / "init_ramdisk.cpio").write_bytes(inflate(init[4096:4096+u32(init, 12)]))
page = u32(vendor, 12)
align = lambda value: (value+page-1)//page*page
ramdisk_size, hdr_size, dtb_size = (u32(vendor, field) for field in (24,2096,2100))
table_size, count, entry_size, config_bytes = struct.unpack_from("<IIII", vendor, 2112)
offset = align(hdr_size)
table = offset + align(ramdisk_size) + align(dtb_size)
for index in range(count):
    start = table + index*entry_size
    size, pos, kind = struct.unpack_from("<III", vendor, start)
    name = vendor[start+12:start+44].partition(b"\0")[0].decode() or "platform"
    assert name.replace("_", "").isalnum()
    cpio = inflate(vendor[offset+pos:offset+pos+size])
    (dest / f"vendor_{index}_{name}.cpio").write_bytes(cpio)
    entries = read(cpio)
    print("ramdisk", index, name, kind, len(entries), "fstabs", [key for key in entries if "fstab" in key], "transport", [key for key in entries if "virtio" in key])
    for key in entries:
        if "fstab" in key and key.endswith("android-desktop"):
            print(key, entries[key][1].decode())
config = vendor[table+align(table_size):table+align(table_size)+config_bytes]
(dest / "config.txt").write_bytes(config)
print("kernel cmdlines", boot[44:1580].partition(b"\0")[0].decode(), vendor[28:2076].partition(b"\0")[0].decode())
print("kernel flags", " ".join(x for x in config.decode().splitlines() if "hardware" in x or "virtual" in x))
for name in ("system", "system_ext", "product", "vendor", "system_dlkm", "vendor_dlkm"):
    with (folder / f"{name}.img").open("rb") as stream:
        stream.seek(1024)
        sb = stream.read(128)
    print(name, sb[:4].hex(), "block bits", sb[12], "root nid", int.from_bytes(sb[14:16], "little"), "META block", u32(sb, 40))
