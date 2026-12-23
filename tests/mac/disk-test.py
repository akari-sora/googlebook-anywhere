#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""mac/disk without Google's file: a made-up disk image is packed, read by carve.py and compared; then every check must refuse a damaged one.
Also the partition table (gptdisk.py) and the factory reset (reset-disk.py). GBOS_MAC_DIR: another mac/ (mutate.py)."""
import hashlib, importlib.util, io, json, os, struct, subprocess, sys, tempfile, uuid, zipfile
from pathlib import Path

MAC = Path(os.environ.get("GBOS_MAC_DIR", Path(__file__).resolve().parents[2] / "mac"))
sys.dont_write_bytecode = True
sys.path.insert(0, str(MAC / "disk"))
import gptdisk as gpt
import recovery_stream
spec = importlib.util.spec_from_file_location("carve", MAC / "disk/carve.py")
carve = importlib.util.module_from_spec(spec); spec.loader.exec_module(carve)
T = Path(tempfile.mkdtemp(prefix="gbos-mac-disk."))
KIB, MIB = 1 << 10, 1 << 20
results = []


def check(name, ok):
    results.append(bool(ok)); print("PASS" if ok else "FAIL", name)


def refused(name, work, *needle):
    try:
        work()
    except (Exception, SystemExit) as e:
        check(name, all(n in str(e) for n in needle) or print("   said:", repr(e)[:200]))
    else:
        check(name + " (it was accepted)", False)


# --- a small image: six partitions, then `super` with six more inside
body = lambda name, size: (hashlib.sha256(name.encode()).digest() * (size // 32 + 1))[:size]
logical = {n: body(n, (i + 1) * 64 * KIB) for i, n in enumerate(carve.LP_WANTED)}


def super_image(size=4 * MIB):
    out, extents, parts, pos = bytearray(size), b"", b"", MIB
    for i, (name, data) in enumerate(logical.items()):
        out[pos:pos + len(data)] = data
        parts += struct.pack("<36sIIII", name.encode(), 1, i, 1, 0); extents += struct.pack("<QIQI", len(data) // 512, 0, pos // 512, 0)
        pos += -(-len(data) // MIB) * MIB if len(data) > 256 * KIB else 256 * KIB
        pos = -(-pos // 4096) * 4096
    geometry = bytearray(struct.pack("<II32sIII", 0x616C4467, 52, b"", 65536, 2, 4096)); geometry[8:40] = hashlib.sha256(geometry).digest()
    group, device = struct.pack("<36sIQ", b"default", 0, 0), struct.pack("<QIIQ36sI", 2048, MIB, 0, size, b"super", 0)
    tables, rows, at = parts + extents + group + device, b"", 0
    for data, width in ((parts, 52), (extents, 24), (group, 48), (device, 64)):
        rows += struct.pack("<III", at, len(data) // width, width); at += len(data)
    header = bytearray(struct.pack("<IHHI32sI32s", 0x414C5030, 10, 0, 128, b"", len(tables), hashlib.sha256(tables).digest()) + rows)
    header[12:44] = hashlib.sha256(header).digest()
    out[4096:4096 + 52] = geometry; out[12288:12288 + 128] = header; out[12416:12416 + len(tables)] = tables
    return bytes(out)


flat = {n: body(n, (i + 1) * 16 * KIB) for i, n in enumerate(carve.GPT_WANTED)}
flat["super"] = super_image()
geometry, disk_id, parts, pos = gpt.Geometry(16 * MIB), uuid.UUID(int=7), [], MIB
for i, (name, data) in enumerate(flat.items()):
    parts.append(gpt.Partition(name, pos, len(data), uuid.UUID(int=1), uuid.UUID(int=100 + i))); pos = gpt.align_up(pos + len(data), MIB)
parts = tuple(parts)
raw = io.BytesIO(bytes(16 * MIB)); gpt.write_gpt(raw, geometry, disk_id, parts)
for p in parts:
    raw.seek(p.start_bytes); raw.write(flat[p.name])
good = raw.getvalue()
carve.GIB = 1 * MIB
update = {n: (len(logical[n + "_a"]), hashlib.sha256(logical[n + "_a"]).hexdigest()) for n in carve.OTA}
count = 0


def read(image, claim=None, table=update):
    global count
    count += 1
    carve.RAW_SHA256, carve.OTA = claim or hashlib.sha256(image).hexdigest(), table
    path = T / f"{count}.zip"
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("disk.bin", image)
    carve.carve(path, T / str(count)); return T / str(count)


def changed(at, with_=b"\xff"):
    b = bytearray(good); b[at:at + len(with_)] = bytes(x ^ y for x, y in zip(b[at:at + len(with_)], with_)); return bytes(b)


start = {p.name: p.start_bytes for p in parts}
out = read(good); names = {n: d for n, d in (*flat.items(), *logical.items()) if n != "super"}
check("every partition comes out as it went in", all((out / (n.removesuffix("_a") + ".img")).read_bytes() == d for n, d in names.items()))
record = json.loads((out / "verified.json").read_text())
check("verified.json has size and hash of each", all(record[n.removesuffix("_a")]["manifest_sha256"] == hashlib.sha256(d).hexdigest() for n, d in names.items()))
refused("another disk image", lambda: read(changed(15 * MIB), hashlib.sha256(good).hexdigest()), "17068098")
refused("a partition that is not Google's", lambda: read(changed(start["super"] + MIB)), "differs")
refused("partition table header", lambda: read(changed(512 + 40)), "GPT header CRC")
refused("partition table", lambda: read(changed(1024 + 60)), "GPT table CRC")
refused("inner geometry", lambda: read(changed(start["super"] + 4096 + 44)), "geometry checksum")
refused("inner header", lambda: read(changed(start["super"] + 12288 + 84)), "header checksum")
refused("inner tables", lambda: read(changed(start["super"] + 12416 + 5)), "tables checksum")
refused("a cut-off image", lambda: recovery_stream.Forward(io.BytesIO(good[:100]), len(good)).read(200), "truncated")

# --- the partition table we write
disk = T / "disk.raw"; disk.write_bytes(good)
gpt.verify_gpt(disk, geometry, disk_id, parts); check("our table reads back", True)
for name, at in (("first header", 512 + 56), ("last header", 16 * MIB - 512 + 56), ("last table", 16 * MIB - 512 - 32 * 512 + 3)):
    disk.write_bytes(changed(at)); refused(f"our table, damaged: {name}", lambda: gpt.verify_gpt(disk, geometry, disk_id, parts), "mismatch")
refused("a partition outside the disk", lambda: gpt.write_gpt(io.BytesIO(), geometry, disk_id, (gpt.Partition("x", 15 * MIB, 2 * MIB, uuid.UUID(int=1), uuid.UUID(int=2)),)), "outside")

# --- factory reset
kept = ("boot_a", "init_boot_a", "vendor_boot_a", "vbmeta_a", "super"); layout, pos = [], MIB
for i, name in enumerate((*kept, "misc", "metadata", "userdata")):
    layout.append(gpt.Partition(name, pos, MIB, uuid.UUID(int=1), uuid.UUID(int=200 + i))); pos += MIB
layout = tuple(layout)
with disk.open("w+b") as f:
    f.truncate(16 * MIB); gpt.write_gpt(f, geometry, disk_id, layout)
    for p in layout:
        f.seek(p.start_bytes); f.write(body(p.name, MIB))
before = disk.read_bytes()
piece = lambda data, p: data[p.start_bytes:p.start_bytes + p.size_bytes]
if sys.platform == "darwin":
    reset = lambda *a: subprocess.run([sys.executable, "-I", MAC / "disk/reset-disk.py", disk, *a], capture_output=True, text=True)
    check("reset --dry-run changes nothing", reset("--dry-run").returncode == 0 and disk.read_bytes() == before)
    with disk.open("rb"):       # as a paused VM holds it
        r = reset(); check("reset refuses a disk that is in use", r.returncode != 0 and "Shut the VM down" in r.stderr and disk.read_bytes() == before)
    r = reset("--verify"); after = disk.read_bytes()
    check("reset empties your data and settings", r.returncode == 0 and all(not any(piece(after, p)) for p in layout if p.name not in kept))
    check("reset keeps the system", all(piece(after, p) == piece(before, p) for p in layout if p.name in kept) and after[:MIB] == before[:MIB])
else:
    print("SKIP the factory reset needs macOS")
# --- the bench replaces your disk: only with a complete copy from elsewhere, and only when told to
work = T / "work"; names = ("kernel.Image", "initrd.img", "cmdline.txt", "googlebook.raw")
for folder in ("image", "golden", "half"):
    (work / folder).mkdir(parents=True)
    for n in names[:2 if folder == "half" else 4]:
        (work / folder / n).write_text(folder)
def bench(golden, *a):
    r = subprocess.run([sys.executable, "-I", MAC / "bench/app-cycle.py", work, golden, T / "out", "--runs", "0", *a], capture_output=True, text=True)
    return r.returncode, r.stderr, {n: (work / "image" / n).read_text() for n in names if (work / "image" / n).exists()} == dict.fromkeys(names, "image")
for name, golden, extra, needle in (("asks first", work / "golden", (), "--replace-my-disk"), ("refuses half a copy", work / "half", ("--replace-my-disk",), "lacks"),
                                    ("refuses your own disk as the copy", work / "image", ("--replace-my-disk",), "folder of its own")):
    code, said, kept_it = bench(golden, *extra); check(f"bench {name}", code != 0 and needle in said and kept_it)

print(f"{sum(results)} passed, {len(results) - sum(results)} failed; the test files are in {T}")
sys.exit(0 if all(results) else 1)
