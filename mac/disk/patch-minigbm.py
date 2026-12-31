#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fix YV12 in Cuttlefish's arm64 libminigbm_gralloc.so (virtio-gpu backend): it gave the two chroma planes the
full luma stride; Android requires ALIGN(stride/2, 16). usage: patch-minigbm.py IN OUT

The luma stride is aligned to 16 here, as Android defines YV12, and not to 32 as in the original. The Mac's Vulkan (MoltenVK) aligns
the rows of all three planes by one and the same number, and virglrenderer-yv12.patch wants both sides equal. With 32 a video 720
wide has rows of 736 and 368 bytes in Android, and no such number gives both. With 16 on both
sides every width agrees."""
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
# in: w11 width, w12 height. out: w22/w15 luma/chroma stride, w12 and w9 offsets of V and U, w13 and w14 chroma size, w23 rows, w10 size, w8 0
patch(0x120b0, [0x11007d69, 0x1100058a, 0x121b6936, 0x53017d49, 0x121f794a, 0x2a1f03e8, 0xb0c0157, 0x1b167d2e, 0x1b0c7ecc, 0x2a1603ef, 0x1b167eea, 0x2a0e03ed, 0xb0c01c9],
      [0x11003d76,   # add w22, w11, #15
       0x121c6ed6,   # and w22, w22, #~15          luma: ALIGN(width, 16)
       0x53057ec9,   # lsr w9, w22, #5
       0x4b0912cf,   # sub w15, w22, w9, lsl #4    chroma: ALIGN(luma / 2, 16)
       0x1100058a,   # add w10, w12, #1
       0x53017d4a,   # lsr w10, w10, #1            rows of one chroma plane
       0xb0a0597,    # add w23, w12, w10, lsl #1
       0x1b0f7d4e,   # mul w14, w10, w15
       0x1b0c7ecc,   # mul w12, w22, w12
       0x1b167eea,   # mul w10, w23, w22
       0x2a0e03ed,   # mov w13, w14
       0xb0c01c9,    # add w9, w14, w12
       0x2a1f03e8])  # mov w8, wzr
patch(0x120f8, [0xb9004a6f],
      [0x2908be6f])   # stp w15, w15, [x19, #68]: the stride of both chroma planes, this place stored only the last one before
open(sys.argv[2], 'wb').write(d)
