#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fix YV12 in Cuttlefish's arm64 libminigbm_gralloc.so (virtio-gpu backend): it gave the two chroma planes the
full luma stride; Android requires ALIGN(stride/2, 16). usage: patch-minigbm.py IN OUT"""
import struct, sys
d = bytearray(open(sys.argv[1], 'rb').read())
phoff, = struct.unpack_from('<Q', d, 32); count, = struct.unpack_from('<H', d, 56)
def offset(va):
    for i in range(count):
        kind, _, off, start, _, size, _, _ = struct.unpack_from('<IIQQQQQQ', d, phoff + 56 * i)
        if kind == 1 and start <= va < start + size: return off + va - start
    sys.exit('address not loaded')
def patch(va, old, new):
    at = offset(va); old, new = (b''.join(struct.pack('<I', w) for w in x) for x in (old, new))
    if d[at:at + len(old)] != old: sys.exit('not the library this patch was made for')
    d[at:at + len(new)] = new
patch(0x120b0, [0x11007d69, 0x1100058a, 0x121b6936, 0x53017d49, 0x121f794a, 0x2a1f03e8, 0xb0c0157, 0x1b167d2e, 0x1b0c7ecc, 0x2a1603ef, 0x1b167eea, 0x2a0e03ed, 0xb0c01c9],
      [0x11007d69, 0x1100058a, 0x121b6936, 0x53017d49, 0x121f794a, 0xb0c0157, 0x53017ecf, 0x1b0f7d2e, 0x1b0c7ecc, 0x1b167eea, 0x2a0e03ed, 0xb0c01c9, 0x2a1f03e8])
patch(0x120f8, [0xb9004a6f],
      [0x2908be6f])
open(sys.argv[2], 'wb').write(d)
