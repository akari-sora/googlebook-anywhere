#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Factory reset: set the VM's disk back to its first start, in place. Everything you did in Android is gone.

    reset-disk.py IMAGE/googlebook.raw [--dry-run]

Punches holes (APFS F_PUNCHHOLE) over the GPT partitions misc, metadata and userdata, so the next boot formats
/data and /metadata like a factory-fresh device, and the host gets the guest's written blocks back. GPT, super
(system, system_ext, product, vendor, dlkm) and the boot partitions are not touched; their sha256 is printed
before and after when --verify is given. Refuses while a VM, running or paused, has the disk open: shut it down first.
macOS only (fcntl F_PUNCHHOLE = 99).
"""
from __future__ import annotations
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import zlib

F_PUNCHHOLE = 99
WIPE = ("misc", "metadata", "userdata")
KEEP = ("boot_a", "init_boot_a", "vendor_boot_a", "vbmeta_a", "super")


def gpt(f) -> dict:
    f.seek(512)
    head = f.read(512)
    assert head[:8] == b"EFI PART", "not a GPT disk"
    size, crc = struct.unpack_from("<II", head, 12)
    check = bytearray(head[:size]); check[16:20] = bytes(4)
    assert zlib.crc32(check) & 0xffffffff == crc, "GPT header CRC"
    lba, count, width, tcrc = struct.unpack_from("<QIII", head, 72)
    f.seek(lba * 512)
    table = f.read(count * width)
    assert zlib.crc32(table) & 0xffffffff == tcrc, "GPT table CRC"
    parts = {}
    for i in range(count):
        e = table[i * width:(i + 1) * width]
        if e[:16] == bytes(16):
            continue
        first, last = struct.unpack_from("<QQ", e, 32)
        parts[e[56:128].decode("utf-16-le").rstrip("\0")] = (first * 512, (last + 1 - first) * 512)
    return parts


def digest(f, offset, length):
    h = hashlib.sha256()
    f.seek(offset)
    while length:
        block = f.read(min(8 << 20, length)); h.update(block); length -= len(block)
    return h.hexdigest()


def in_use(disk: Path) -> bool:
    """A paused VM has no window, but its disk is open: emptied under it, the guest would write its old data back.
    lsof names every process that has the file open, whichever program it is; with none it says nothing and returns 1."""
    said = subprocess.run(["/usr/sbin/lsof", "-w", "-t", "--", str(disk)], capture_output=True, text=True)
    if said.returncode not in (0, 1) or said.returncode == 1 and said.stderr.strip():
        sys.exit(f"cannot tell whether {disk} is in use: {said.stderr.strip()}")
    return bool(said.stdout.strip())


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("disk", type=Path)
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--verify", action="store_true", help="hash the kept partitions before and after")
    args = parser.parse_args()
    if in_use(args.disk):
        sys.exit(f"{args.disk} is open in another program. Shut the VM down first (a closed window only pauses it): Shut Down and Quit")
    before = os.stat(args.disk).st_blocks * 512
    with args.disk.open("r+b") as f:
        parts = gpt(f)
        missing = [n for n in WIPE + KEEP if n not in parts]
        assert not missing, f"GPT lacks {missing}"
        kept = {n: digest(f, *parts[n]) for n in KEEP} if args.verify else {}
        for name in WIPE:
            offset, length = parts[name]
            assert offset % 4096 == 0 and length % 4096 == 0, f"{name} not 4 KiB aligned"
            if not args.dry_run:
                fcntl.fcntl(f.fileno(), F_PUNCHHOLE, struct.pack("<IIqq", 0, 0, offset, length))
        f.flush(); os.fsync(f.fileno())
        if not args.dry_run:
            for name in WIPE:
                offset, length = parts[name]
                f.seek(offset)
                assert not any(f.read(min(length, 1 << 20))), f"{name} still has data"
        after_kept = {n: digest(f, *parts[n]) for n in KEEP} if args.verify else {}
        assert kept == after_kept, "a kept partition changed"
    after = os.stat(args.disk).st_blocks * 512
    print(json.dumps({"disk": str(args.disk), "wiped": {n: parts[n][1] for n in WIPE}, "dry_run": args.dry_run,
                      "allocated_before": before, "allocated_after": after,
                      "kept_sha256": after_kept or "not checked"}, indent=2))


if __name__ == "__main__":
    main()
