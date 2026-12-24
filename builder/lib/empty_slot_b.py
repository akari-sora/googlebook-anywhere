#!/usr/bin/env python3
"""Leave the content of Google's system_b out of the finished image (GBOS_EMPTY_SLOT_B=1, default off).

system_b is 4.4 GB of the second slot: AI model files and app code for a copy step on the first boot, which our images
turn off (ro.cp_system_other_odex=0). The partition stays in super's table with its full size, so nothing changes for
the updater, which frees the other slot and lays it out again. Only the content becomes zeros: all of it, including the
file system header at the start and the verity data at the end, so a disk that held an older install has no valid
system_b left either. The image keeps its size; the zeroed range is a hole in the file where the file system allows it.
"""
import ctypes, importlib.util, os, sys
from pathlib import Path

NAME = "system_b"
CHUNK = 16 << 20
KEEP_SIZE, PUNCH_HOLE = 1, 2   # linux/falloc.h


def enabled(env):
    value = env.get("GBOS_EMPTY_SLOT_B", "")
    if value not in ("", "1"):
        raise ValueError("GBOS_EMPTY_SLOT_B must be empty or 1")
    return value == "1"


def updater():
    """install/gbos-update.py: its LP reader checks every checksum and copy, and it is what later writes slot b."""
    path = Path(__file__).resolve().parents[2] / "install/gbos-update.py"
    spec = importlib.util.spec_from_file_location("gbos_update_for_empty_slot_b", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def target_ranges(img):
    """[(byte offset in the image, length)] of system_b, after checking that nothing else is in there."""
    u = updater()
    disk = u.Disk(str(img))
    try:
        part = u.gpt_read(disk)["super"]
        # refuses a damaged table, overlapping extents and extents outside super
        lp = u.LP.read(lambda off, n: disk.pread(part["start"] + off, n), part["len"])
    except u.Refuse as e:
        raise SystemExit(f"GBOS_EMPTY_SLOT_B: {e}")
    finally:
        os.close(disk.fd)
    if not lp.consistent:
        raise SystemExit("super: the copies of the partition table differ")
    filled = sorted(p["name"] for p in lp.parts if p["name"].endswith("_b") and p["extents"])
    if filled != [NAME]:
        raise SystemExit(f"slot b holds {filled or 'nothing'}, expected only {NAME}")
    return [(part["start"] + a * u.SECTOR, n * u.SECTOR) for a, n in lp.part(NAME)["extents"]]


def punch(fd, off, length):
    """True when the range is now a hole; False when this host or file system cannot do that."""
    if not sys.platform.startswith("linux"):
        return False
    libc = ctypes.CDLL(None, use_errno=True)
    libc.fallocate.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_int64, ctypes.c_int64]
    return libc.fallocate(fd, KEEP_SIZE | PUNCH_HOLE, off, length) == 0


def is_zero(fd, off, length):
    zero = bytes(CHUNK)
    while length:
        data = os.pread(fd, min(CHUNK, length), off)
        if not data or data != zero[:len(data)]:
            return False
        off, length = off + len(data), length - len(data)
    return True


def empty(img, hole=punch):
    """Zero system_b in the image and read it back. Returns the number of bytes."""
    ranges = target_ranges(img)
    size = os.stat(img).st_size
    fd = os.open(img, os.O_RDWR)
    try:
        for off, length in ranges:
            if not hole(fd, off, length):
                at, left = off, length
                while left:
                    n = os.pwrite(fd, bytes(min(CHUNK, left)), at)
                    at, left = at + n, left - n
        os.fsync(fd)
        if not all(is_zero(fd, off, length) for off, length in ranges):
            raise SystemExit(f"{NAME} is not empty after it was cleared")
    finally:
        os.close(fd)
    if os.stat(img).st_size != size or target_ranges(img) != ranges:
        raise SystemExit(f"clearing {NAME} changed the image's size or its partition table")
    total = sum(length for _, length in ranges)
    print(f"GBOS_EMPTY_SLOT_B: {NAME} is empty ({total} bytes in {len(ranges)} range(s)); its place in super is unchanged")
    return total
