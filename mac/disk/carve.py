#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Read the partitions the VM needs out of Google's official recovery file, build 17068098.

    carve.py OUTDIR              reads it from https://dl.google.com/device/recovery/quartz-user/17068098/recovery.zip
    carve.py OUTDIR --zip FILE   the same from your own copy of that file

One pass from front to back; only the chosen partitions are written, not the 7.9 GB archive and not the 19 GB disk image inside it.
The pass goes to the end, so the archive's own checksum and the SHA-256 of the whole disk image are checked too. Writes
OUTDIR/<name>.img and OUTDIR/verified.json ({name: {size, sha256, manifest_sha256, ...}}), which make-disk.py reads. Five system
partitions are also compared with the hashes in the manifest of Google's update file for the same build.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys
import time
import zipfile
import zlib

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from recovery_stream import Forward, need, GIB  # noqa: E402
from official_range import OfficialRange  # noqa: E402

URL = 'https://dl.google.com/device/recovery/quartz-user/17068098/recovery.zip'
ZIP_BYTES = 7877351464
ZIP_ETAG = '"748f932"'
RAW_SHA256 = 'f4f6ce0fa0194f4ce70e1b8fa75b41cc11580ff6a956b11f1e6aba8b4242be9a'    # the 19 GB disk image inside it
GPT_WANTED = ('boot_a', 'init_boot_a', 'vendor_boot_a', 'vbmeta_a', 'pvmfw_a', 'dtbo_a')
LP_WANTED = ('system_a', 'system_ext_a', 'product_a', 'vendor_a', 'system_dlkm_a', 'vendor_dlkm_a')
# size and SHA-256 from the manifest of Google's update file (OTA) for the same build. No row for vendor: ours is rebuilt.
OTA = {
    'system': (1083117568, '08fe8421f010291cc301b7fc80ab62dec567c57c94f24b8a4f725eaaf14aa1ec'),
    'system_ext': (245608448, '0142d2c8fc90931a33a2ca09b9ef077d00e46f4081affc066179576fb6978e44'),
    'product': (1973989376, '8542b38cc409642cc7d43cfa6ad8c813cce8f4a318ab4d5362583f486ed26741'),
    'system_dlkm': (8482816, '21e594101bc660a82095d805e846d2b6b402a0bd4eb512611b8ef60eae9f1ca8'),
    'vendor_dlkm': (16744448, '4e555e57ffdaa0598d7b25cc28eed7d2a2bebc33ae718d8a8e60ae8514b42bab'),
}


def gpt(stream: Forward) -> dict:
    stream.to(512)
    sector = stream.read(512)
    need(sector[:8] == b'EFI PART', 'not GPT/512')
    hsize, crc = struct.unpack_from('<II', sector, 12)
    need(92 <= hsize <= 512, 'invalid GPT header size')
    head = bytearray(sector[:hsize]); head[16:20] = bytes(4)
    need(zlib.crc32(head) & 0xffffffff == crc, 'GPT header CRC mismatch')
    lba, count, width, crc = struct.unpack_from('<QIII', sector, 72)
    need(0 < count <= 4096 and 128 <= width <= 1024 and width % 128 == 0, 'GPT table limits')
    stream.to(lba * 512)
    table = stream.read(count * width)
    need(zlib.crc32(table) & 0xffffffff == crc, 'GPT table CRC mismatch')
    parts = {}
    for i in range(count):
        entry = table[i * width:(i + 1) * width]
        if entry[:16] == bytes(16):
            continue
        name = entry[56:128].decode('utf-16-le').rstrip('\0')
        first, last = struct.unpack_from('<QQ', entry, 32)
        need(first <= last and (last + 1) * 512 <= stream.size, f'{name} outside image')
        need(name not in parts, f'duplicate GPT name {name}')
        parts[name] = (first * 512, (last + 1 - first) * 512)
    return parts


def lp(stream: Forward, start: int, end: int, wanted) -> tuple[list, dict]:
    """LP 10.x primary metadata slot 0, linear extents only (AOSP liblp metadata_format.h)."""
    stream.to(start + 4096)
    geom = bytearray(stream.read(4096))
    magic, size = struct.unpack_from('<II', geom)
    need(magic == 0x616c4467 and size == 52, 'unsupported LP geometry')
    checksum = bytes(geom[8:40]); geom[8:40] = bytes(32)
    need(hashlib.sha256(geom[:size]).digest() == checksum, 'LP geometry checksum mismatch')
    maximum, slots, _ = struct.unpack_from('<III', geom, 40)
    stream.to(start + 12288)
    first = stream.read(128)
    magic, major, minor, hsize = struct.unpack_from('<IHHI', first)
    need(magic == 0x414c5030 and major == 10 and minor <= 2, 'unsupported LP version')
    header = bytearray(first + stream.read(hsize - 128))
    checksum = bytes(header[12:44]); header[12:44] = bytes(32)
    need(hashlib.sha256(header).digest() == checksum, 'LP header checksum mismatch')
    tsize = struct.unpack_from('<I', header, 44)[0]
    tables = stream.read(tsize)
    need(hashlib.sha256(tables).digest() == header[48:80], 'LP tables checksum mismatch')

    def rows(off, stride):
        pos, num, got = struct.unpack_from('<III', header, off)
        need(got == stride and pos + num * stride <= len(tables), 'LP table bounds')
        return [tables[pos + i * stride:pos + (i + 1) * stride] for i in range(num)]
    parts, extents, devices = rows(80, 52), rows(92, 24), rows(116, 64)
    need(len(devices) == 1, 'multi-device super unsupported')
    device_size = struct.unpack_from('<Q', devices[0], 16)[0]
    need(0 < device_size <= end - start, 'LP device size invalid')
    floor = 12288 + maximum * slots * 2
    spans, sizes = [], {}
    for part in parts:
        name = part[:36].split(b'\0')[0].decode('ascii')
        if name not in wanted:
            continue
        _, first, num, _ = struct.unpack_from('<4I', part, 36)
        outpos = 0
        for row in extents[first:first + num]:
            sectors, target, sector, source = struct.unpack('<QIQI', row)
            need(target == 0 and source == 0 and sectors, 'only linear extents supported')
            pos = sector * 512
            need(floor <= pos and pos + sectors * 512 <= device_size, 'extent outside LP data region')
            spans.append((start + pos, sectors * 512, name, outpos))
            outpos += sectors * 512
        sizes[name] = outpos
    need(set(sizes) == set(wanted), 'LP partitions missing: ' + ','.join(sorted(set(wanted) - set(sizes))))
    return spans, sizes


def carve(source, out: Path) -> dict:
    out.mkdir(parents=True, exist_ok=False)
    started = time.monotonic()
    with zipfile.ZipFile(source) as archive:
        images = [i for i in archive.infolist() if not i.is_dir() and i.file_size >= GIB]
        need(len(images) == 1, 'expected exactly one large disk member')
        info = images[0]
        with archive.open(info) as raw:
            stream = Forward(raw, info.file_size)
            table = gpt(stream)
            missing = [n for n in (*GPT_WANTED, 'super') if n not in table]
            need(not missing, 'GPT lacks ' + ','.join(missing))
            sstart, ssize = table['super']
            spans = [(table[n][0], table[n][1], n, 0) for n in GPT_WANTED]
            sizes = {n: table[n][1] for n in GPT_WANTED}
            need(all(s + l <= sstart or s >= sstart + ssize for s, l, _, _ in spans), 'GPT partition inside super')
            before = sorted(x for x in spans if x[0] < sstart)
            after = [x for x in spans if x[0] >= sstart]
            files, digests = {}, {}

            def open_out(name, size):
                path = out / (name.removesuffix('_a') + '.img.partial')
                handle = path.open('xb'); handle.truncate(size)
                files[name], digests[name] = handle, hashlib.sha256()

            def copy(spanlist):
                for pos, length, name, outpos in sorted(spanlist):
                    stream.to(pos)
                    handle = files[name]; handle.seek(outpos)
                    while length:
                        data = stream.read(min(8 << 20, length))
                        handle.write(data); length -= len(data)

            for name in GPT_WANTED:
                open_out(name, sizes[name])
            copy(before)
            lp_spans, lp_sizes = lp(stream, sstart, sstart + ssize, LP_WANTED)
            for name, size in lp_sizes.items():
                open_out(name, size)
            sizes.update(lp_sizes)
            copy(after + lp_spans)
            stream.to(info.file_size)
            need(raw.read(1) == b'', 'trailing member bytes')  # ZipExtFile checks the member CRC at EOF
            need(stream.digest.hexdigest() == RAW_SHA256, 'this is not the disk image of build 17068098')
            for handle in files.values():
                handle.close()
    record = {}
    for name in (*GPT_WANTED, *LP_WANTED):
        short = name.removesuffix('_a')
        partial = out / (short + '.img.partial')
        h = hashlib.sha256()
        with partial.open('rb') as f:
            for block in iter(lambda: f.read(8 << 20), b''):
                h.update(block)
        digest = h.hexdigest()
        row = {'size': sizes[name], 'sha256': digest, 'manifest_sha256': digest, 'source_partition': name,
               'ota_cross_check': 'n/a'}
        if short in OTA:
            want_size, want_sha = OTA[short]
            need(sizes[name] >= want_size, f'{short} smaller than the OTA image')
            with partial.open('rb') as f:
                hh = hashlib.sha256()
                left = want_size
                while left:
                    block = f.read(min(8 << 20, left)); hh.update(block); left -= len(block)
                tail_zero = all(not any(block) for block in iter(lambda: f.read(8 << 20), b''))
            if hh.hexdigest() != want_sha or not tail_zero:
                raise SystemExit(f"{short}: differs from the one in Google's update file " 
                                 f'(size {sizes[name]} vs {want_size}, prefix sha {hh.hexdigest()})')
            row['ota_cross_check'] = 'PASS'
            if sizes[name] != want_size:  # LP extent padded past the image: keep the OTA byte stream exactly
                with partial.open('r+b') as f:
                    f.truncate(want_size)
                row.update(size=want_size, sha256=want_sha, manifest_sha256=want_sha,
                           ota_cross_check=f'PASS (zero tail {sizes[name] - want_size} B dropped)')
        record[short] = row
    for name in record:
        (out / (name + '.img.partial')).rename(out / (name + '.img'))
    evidence = {'raw_member': info.filename, 'raw_bytes': info.file_size, 'raw_sha256': stream.digest.hexdigest(),
                'zip_member_crc': 'PASS', 'seconds': round(time.monotonic() - started, 1)}
    if isinstance(source, OfficialRange):
        evidence.update(source.evidence())
    (out / 'verified.json').write_text(json.dumps(record, indent=2) + '\n')
    (out / 'carve-evidence.json').write_text(json.dumps(evidence, indent=2) + '\n')
    return {'partitions': {k: v['size'] for k, v in record.items()}, **evidence}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('out', type=Path)
    parser.add_argument('--zip', type=Path, help='local copy of the official recovery.zip instead of HTTPS ranges')
    args = parser.parse_args()
    if args.zip:
        source = args.zip
    else:
        OfficialRange.BLOCK = 32 << 20
        source = OfficialRange(URL)
        need(source.size == ZIP_BYTES and source.etag == ZIP_ETAG, f'unexpected remote object {source.size} {source.etag}')
    print(json.dumps(carve(source, args.out), indent=2))


if __name__ == '__main__':
    main()
