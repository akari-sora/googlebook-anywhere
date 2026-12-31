#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Vendored unchanged (apart from this note) from the research repo googlebook-native-apk, native-apk/tools/recovery_stream.py
# at commit db117901 ("fix(native-apk): stream official recovery over validated HTTP ranges").
"""Read selected LP partitions from a recovery ZIP without storing a raw disk.

Only GPT/512, one super device, LP 10.0..10.2 primary slot 0, linear extents.
Fail closed on other formats. No mounts, block devices or donor execution.
Format: AOSP system/core fs_mgr/liblp/include/liblp/metadata_format.h.
"""
from __future__ import annotations
import contextlib
import hashlib
import json
from pathlib import Path
import re
import struct
import zipfile
import zlib

GIB = 1 << 30

class RecoveryError(ValueError):
    pass

def need(ok: bool, message: str) -> None:
    if not ok:
        raise RecoveryError(message)

class Forward:
    def __init__(self, stream, size: int):
        self.stream, self.size, self.pos = stream, size, 0
        self.digest = hashlib.sha256()

    def read(self, count: int) -> bytes:
        need(0 <= count <= self.size - self.pos, 'read outside raw image')
        data = self.stream.read(count)
        need(len(data) == count, 'truncated image')
        self.pos += count
        self.digest.update(data)
        return data

    def to(self, offset: int) -> None:
        need(self.pos <= offset <= self.size, 'non-forward or out-of-image extent')
        while self.pos < offset:
            self.read(min(8 << 20, offset - self.pos))


def plan(stream: Forward, wanted: tuple[str, ...]) -> tuple[list, dict]:
    need(wanted and len(set(wanted)) == len(wanted), 'duplicate/empty selection')
    need(all(re.fullmatch(r'[a-z][a-z0-9_]{0,35}', x) for x in wanted), 'invalid selection')
    stream.to(512)
    sector = stream.read(512)
    need(sector[:8] == b'EFI PART', 'not GPT/512')
    hsize, crc = struct.unpack_from('<II', sector, 12)
    need(92 <= hsize <= 512, 'invalid GPT header size')
    head = bytearray(sector[:hsize]); head[16:20] = bytes(4)
    need(zlib.crc32(head) & 0xffffffff == crc, 'GPT header CRC mismatch')
    need(struct.unpack_from('<Q', sector, 24)[0] == 1, 'not primary GPT')
    lba, count, width, crc = struct.unpack_from('<QIII', sector, 72)
    need(0 < count <= 4096 and 128 <= width <= 1024 and width % 128 == 0, 'GPT table limits')
    need(1024 <= lba * 512 < 4 << 20, 'GPT table placement unsupported')
    stream.to(lba * 512); table = stream.read(count * width)
    need(zlib.crc32(table) & 0xffffffff == crc, 'GPT table CRC mismatch')
    found = []
    for i in range(count):
        entry = table[i * width:(i + 1) * width]
        if entry[:16] == bytes(16):
            continue
        if entry[56:128].decode('utf-16-le').rstrip('\0') == 'super':
            first, last = struct.unpack_from('<QQ', entry, 32)
            need(first <= last and (last + 1) * 512 <= stream.size, 'super outside image')
            found.append((first * 512, (last + 1) * 512))
    need(len(found) == 1, 'expected one super GPT partition')
    start, end = found[0]
    stream.to(start + 4096); geom = bytearray(stream.read(4096))
    magic, size = struct.unpack_from('<II', geom)
    need(magic == 0x616c4467 and size == 52, 'unsupported LP geometry')
    checksum = bytes(geom[8:40]); geom[8:40] = bytes(32)
    need(hashlib.sha256(geom[:size]).digest() == checksum, 'LP geometry checksum mismatch')
    maximum, slots, block = struct.unpack_from('<III', geom, 40)
    need(128 <= maximum <= 16 << 20 and maximum % 512 == 0, 'LP metadata maximum invalid')
    need(1 <= slots <= 4 and block >= 512 and block % 512 == 0, 'LP geometry bounds')
    stream.to(start + 12288); first = stream.read(128)
    magic, major, minor, hsize = struct.unpack_from('<IHHI', first)
    need(magic == 0x414c5030 and major == 10 and minor <= 2, 'unsupported LP version')
    need(hsize == (256 if minor >= 2 else 128), 'unsupported LP header size')
    header = bytearray(first + stream.read(hsize - 128))
    checksum = bytes(header[12:44]); header[12:44] = bytes(32)
    need(hashlib.sha256(header).digest() == checksum, 'LP header checksum mismatch')
    tsize = struct.unpack_from('<I', header, 44)[0]
    need(hsize + tsize <= maximum, 'LP tables exceed metadata region')
    tables = stream.read(tsize)
    need(hashlib.sha256(tables).digest() == header[48:80], 'LP tables checksum mismatch')
    def rows(off: int, expected: int) -> list[bytes]:
        pos, num, stride = struct.unpack_from('<III', header, off)
        need(stride == expected and num <= 65536 and pos + num * stride <= len(tables), 'LP table bounds')
        return [tables[pos + i * stride:pos + (i + 1) * stride] for i in range(num)]
    parts, extents, devices = rows(80, 52), rows(92, 24), rows(116, 64)
    need(len(devices) == 1, 'multi-device super unsupported')
    dev = devices[0]
    need(dev[24:60].split(b'\0')[0] == b'super', 'LP backing device is not super')
    need(struct.unpack_from('<I', dev, 60)[0] == 0, 'slot-suffixed LP device unsupported')
    device_size = struct.unpack_from('<Q', dev, 16)[0]
    first_sector = struct.unpack_from('<Q', dev, 0)[0]
    need(0 < device_size <= end - start, 'LP backing device size invalid')
    floor = max(first_sector * 512, 12288 + maximum * slots * 2)
    selected, sizes, names = [], {}, set()
    for part in parts:
        name = part[:36].split(b'\0')[0].decode('ascii')
        need(name not in names, 'duplicate LP name'); names.add(name)
        if name not in wanted:
            continue
        attr, first, num, _ = struct.unpack_from('<4I', part, 36)
        need(not attr & (2 | 8) and attr & ~15 == 0, 'unsupported LP attributes')
        need(0 < num and first + num <= len(extents), 'LP extent indexes invalid')
        outpos = 0
        for row in extents[first:first + num]:
            sectors, target, sector, source = struct.unpack('<QIQI', row)
            length = sectors * 512; pos = sector * 512
            need(target == 0 and source == 0 and length > 0, 'only linear extents supported')
            need(floor <= pos and pos + length <= device_size, 'extent outside LP data region')
            selected.append((start + pos, length, name, outpos)); outpos += length
        need(outpos <= 8 * GIB, 'selected LP too large'); sizes[name] = outpos
    need(set(sizes) == set(wanted), 'requested LP missing: ' + ','.join(sorted(set(wanted) - set(sizes))))
    selected.sort()
    previous = stream.pos
    for pos, length, _, _ in selected:
        need(pos >= previous, 'overlapping or backward extents'); previous = pos + length
    return selected, sizes


def extract(zip_path, destination: Path, wanted=('system_ext_a',)) -> dict:
    if isinstance(zip_path, Path):
        need(zip_path.is_file() and not zip_path.is_symlink(), 'input must be a regular file')
        need(zip_path.stat().st_size <= 10 * GIB, 'recovery ZIP too large')
    destination.mkdir(parents=True, exist_ok=False)
    result = {'schema': 1, 'format_checks': 'NOT_RUN', 'zip_member_crc': 'NOT_RUN'}
    paths = []
    try:
        with zipfile.ZipFile(zip_path) as archive:
            infos = archive.infolist()
            need(len(infos) <= 256, 'too many recovery members')
            images = [i for i in infos if not i.is_dir() and i.file_size >= GIB]
            need(len(images) == 1, 'expected exactly one large disk member')
            info = images[0]
            need(not info.flag_bits & 1 and info.file_size <= 64 * GIB, 'encrypted/oversized disk member')
            result.update(zip_member=info.filename, raw_bytes=info.file_size)
            with archive.open(info) as raw, contextlib.ExitStack() as stack:
                stream = Forward(raw, info.file_size)
                spans, sizes = plan(stream, tuple(wanted))
                files = {}
                for name, length in sizes.items():
                    path = destination / (name + '.img.partial'); paths.append(path)
                    files[name] = stack.enter_context(path.open('xb'))
                    files[name].truncate(length)
                for pos, length, name, outpos in spans:
                    stream.to(pos); output = files[name]; output.seek(outpos)
                    while length:
                        data = stream.read(min(8 << 20, length)); output.write(data); length -= len(data)
                # Read to EOF: ZipExtFile verifies the original disk member CRC, not only selected ranges.
                stream.to(info.file_size); need(raw.read(1) == b'', 'trailing member bytes')
            for path in paths:
                path.rename(path.with_suffix(''))
            result.update(format_checks='PASS', zip_member_crc='PASS', partitions=sizes,
                          raw_image_sha256=stream.digest.hexdigest(),
                          scope='Extraction only; not AVB, APK signature or runtime validation')
            return result
    except BaseException:
        for path in paths:
            path.unlink(missing_ok=True)
        raise

if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('zip', type=Path); parser.add_argument('destination', type=Path)
    parser.add_argument('partitions', nargs='+')
    args = parser.parse_args()
    print(json.dumps(extract(args.zip, args.destination, args.partitions), indent=2))
