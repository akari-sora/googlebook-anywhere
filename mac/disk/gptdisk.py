#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Writes and checks the partition table (GPT, UEFI 2.10 chapter 5) of the VM's disk. Standard library only."""
from __future__ import annotations
from dataclasses import dataclass
import hashlib
import struct
import uuid
import zlib

SECTOR = 512
ENTRY = 128


@dataclass(frozen=True)
class Partition:
    name: str
    start_bytes: int
    size_bytes: int
    type_guid: uuid.UUID
    unique_guid: uuid.UUID


@dataclass(frozen=True)
class Geometry:
    disk_size_bytes: int
    entries: int = 128

    @property
    def sectors(self) -> int:
        return self.disk_size_bytes // SECTOR

    @property
    def table_sectors(self) -> int:
        return (self.entries * ENTRY + SECTOR - 1) // SECTOR


def align_up(value: int, align: int) -> int:
    return (value + align - 1) // align * align


def _entries(geometry: Geometry, parts: tuple[Partition, ...]) -> bytes:
    if len(parts) > geometry.entries:
        raise ValueError('too many partitions')
    table = bytearray(geometry.entries * ENTRY)
    for i, p in enumerate(parts):
        if p.start_bytes % SECTOR or p.size_bytes % SECTOR or p.size_bytes <= 0:
            raise ValueError(f'{p.name}: unaligned')
        first = p.start_bytes // SECTOR
        last = first + p.size_bytes // SECTOR - 1
        if first < 2 + geometry.table_sectors or last > geometry.sectors - 2 - geometry.table_sectors:
            raise ValueError(f'{p.name}: outside usable area')
        name = p.name.encode('utf-16-le')
        if len(name) > 72:
            raise ValueError(f'{p.name}: name too long')
        struct.pack_into('<16s16sQQQ72s', table, i * ENTRY, p.type_guid.bytes_le, p.unique_guid.bytes_le,
                         first, last, 0, name)
    return bytes(table)


def _header(geometry: Geometry, disk_guid: uuid.UUID, table: bytes, backup: bool) -> bytes:
    last = geometry.sectors - 1
    current, other = (last, 1) if backup else (1, last)
    entries_lba = last - geometry.table_sectors if backup else 2
    head = bytearray(struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 0x00010000, 92, 0, 0, current, other,
                                 2 + geometry.table_sectors, last - 1 - geometry.table_sectors, disk_guid.bytes_le,
                                 entries_lba, geometry.entries, ENTRY, zlib.crc32(table) & 0xffffffff))
    struct.pack_into('<I', head, 16, zlib.crc32(head) & 0xffffffff)
    return bytes(head).ljust(SECTOR, b'\0')


def _mbr(geometry: Geometry) -> bytes:
    mbr = bytearray(SECTOR)
    size = min(geometry.sectors - 1, 0xFFFFFFFF)
    struct.pack_into('<B3sB3sII', mbr, 446, 0, b'\x00\x02\x00', 0xEE, b'\xff\xff\xff', 1, size)
    mbr[510:512] = b'\x55\xaa'
    return bytes(mbr)


def write_gpt(f, geometry: Geometry, disk_guid: uuid.UUID, parts: tuple[Partition, ...]) -> None:
    table = _entries(geometry, parts)
    last = geometry.sectors - 1
    f.seek(0); f.write(_mbr(geometry))
    f.seek(SECTOR); f.write(_header(geometry, disk_guid, table, False))
    f.seek(2 * SECTOR); f.write(table)
    f.seek((last - geometry.table_sectors) * SECTOR); f.write(table)
    f.seek(last * SECTOR); f.write(_header(geometry, disk_guid, table, True))


def read_exact(f, offset: int, count: int) -> bytes:
    f.seek(offset)
    data = f.read(count)
    if len(data) != count:
        raise ValueError('short read')
    return data


def verify_gpt(path, geometry: Geometry, disk_guid: uuid.UUID, parts: tuple[Partition, ...]) -> None:
    table = _entries(geometry, parts)
    last = geometry.sectors - 1
    with open(path, 'rb') as f:
        f.seek(0, 2)
        if f.tell() != geometry.disk_size_bytes:
            raise ValueError('disk size mismatch')
        checks = ((0, _mbr(geometry)), (SECTOR, _header(geometry, disk_guid, table, False)), (2 * SECTOR, table),
                  ((last - geometry.table_sectors) * SECTOR, table), (last * SECTOR, _header(geometry, disk_guid, table, True)))
        for offset, want in checks:
            if read_exact(f, offset, len(want)) != want:
                raise ValueError(f'GPT readback mismatch at {offset}')


def copy_exact(src, dst, count: int) -> None:
    while count:
        block = src.read(min(8 << 20, count))
        if not block:
            raise ValueError('short source')
        dst.write(block)
        count -= len(block)


def sha256_range(f, offset: int, count: int) -> str:
    h = hashlib.sha256()
    f.seek(offset)
    while count:
        block = f.read(min(8 << 20, count))
        if not block:
            raise ValueError('short range')
        h.update(block)
        count -= len(block)
    return h.hexdigest()


def sha256_file(path) -> str:
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(8 << 20), b''):
            h.update(block)
    return h.hexdigest()
