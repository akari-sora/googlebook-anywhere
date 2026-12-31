#!/usr/bin/env python3
"""Write the in-app importer's plan from the pinned recovery ZIP: which byte ranges to fetch, a sha256 for every
16 MiB chunk of them, and the partition extents inside. The plan holds offsets and hashes of ours, nothing of Google's.

  python3 tools/import/make_plan.py recovery.zip app/import/plan.txt

The disk member is one deflate stream. The first range starts at its beginning. The second starts at a byte-aligned
block boundary after which nothing refers back past it, so a decoder with an empty window reads on from there. This
script proves that: it decodes the whole stream once, then each later range on its own, and the sums must agree.
"""
import hashlib
import struct
import sys
import zipfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "inputs/quartz"))
import recovery_stream as rs  # noqa: E402

URL = "https://dl.google.com/device/recovery/quartz-user/16560795/recovery.zip"
ETAG = '"700c870"'
ZIP_SHA = "6acee001fe305b9e9dc32e98f46b2ab9687ab1568247f76805a796f6bc120ce1"
CHUNK = 16 << 20
# (first partitions of a range, its access point: compressed offset in the member, raw offset)
RANGES = ((("system_a",), 0, 0), (("product_a", "system_ext_a"), 5619265966, 6032525154))


def decode(f, start, comp, raw, parts):
    """Decode from an access point to the end of the last part: ({name: sha256}, compressed bytes consumed)."""
    f.seek(start + comp)
    d = zlib.decompressobj(-15)
    sums = {name: hashlib.sha256() for name, _, _ in parts}
    end = max(off + length for _, off, length in parts)
    pos, used, tail = raw, 0, b""
    while pos < end:
        if not tail:
            tail = f.read(1 << 20)
            used += len(tail)
            if not tail:
                raise SystemExit("the stream ended early")
        out = d.decompress(tail, 4 << 20)
        tail = d.unconsumed_tail
        for name, off, length in parts:
            lo, hi = max(off, pos), min(off + length, pos + len(out))
            if lo < hi:
                sums[name].update(memoryview(out)[lo - pos:hi - pos])
        pos += len(out)
    return {n: h.hexdigest() for n, h in sums.items()}, used - len(tail)


def main(path, out):
    with open(path, "rb") as f:
        whole = hashlib.sha256()
        for block in iter(lambda: f.read(8 << 20), b""):
            whole.update(block)
        if whole.hexdigest() != ZIP_SHA:
            raise SystemExit("not the pinned recovery.zip")
        size = f.tell()
        f.seek(0)
        head = f.read(30)
        start = 30 + sum(struct.unpack_from("<HH", head, 26))
        wanted = tuple(n for names, _, _ in RANGES for n in names)
        with zipfile.ZipFile(path) as z:
            info = max(z.infolist(), key=lambda i: i.file_size)
            with z.open(info) as member:
                spans, _ = rs.plan(rs.Forward(member, info.file_size), wanted)
        extents = {}
        for pos, length, name, outpos in spans:
            if outpos or name in extents:
                raise SystemExit("a partition with several extents: " + name)
            extents[name] = (name, pos, length)
        full, _ = decode(f, start, 0, 0, list(extents.values()))
        lines = ["url " + URL, "etag " + ETAG, "size %d" % size, "chunk %d" % CHUNK]
        for names, comp, raw in RANGES:
            parts = [extents[n] for n in names]
            sums, used = decode(f, start, comp, raw, parts)
            if any(sums[n] != full[n] for n in names):
                raise SystemExit("the access point of %s does not decode to the same bytes" % names[0])
            lines.append("range %d %d %d" % (start + comp, used, raw))
            for off in range(0, used, CHUNK):
                f.seek(start + comp + off)
                lines.append("sha %s" % hashlib.sha256(f.read(min(CHUNK, used - off))).hexdigest())
            lines += ["part %s %d %d %s" % (n, off, length, sums[n]) for n, off, length in parts]
            print(names, "compressed bytes", used)
    Path(out).parent.mkdir(parents=True, exist_ok=True)
    Path(out).write_text("\n".join(lines) + "\n")
    print("plan:", out, len(lines), "lines")


if __name__ == "__main__":
    main(*sys.argv[1:3])
