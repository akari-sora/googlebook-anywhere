#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fix YV12 in Cuttlefish's arm64 libminigbm_gralloc.so (virtio-gpu backend): it gave the two chroma planes the
full luma stride; Android requires ALIGN(stride/2, 16). And it aligned the luma stride to 32, where Android asks for 16 and
Metal lays a shared picture out with 16: every width that is not the same with both (720, 848, 1200, 2160: half of all) was
refused by the host. usage: patch-minigbm.py IN OUT"""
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
# w11 width, w12 height, w8 the format -> w22 luma stride, w15 chroma stride, w14 chroma size, w12 luma size, w9 second chroma
# plane's offset, w23 rows of w22 bytes the buffer gets, w10 its size.
patch(0x120b0, [0x11007d69, 0x1100058a, 0x121b6936, 0x53017d49, 0x121f794a, 0x2a1f03e8, 0xb0c0157, 0x1b167d2e, 0x1b0c7ecc, 0x2a1603ef, 0x1b167eea, 0x2a0e03ed, 0xb0c01c9],
      [0x1100058a,    # add w10, w12, #1
       0x53017d49,    # lsr w9, w10, #1
       0x0b090597,    # add w23, w12, w9, lsl #1
       0x11007d6f,    # add w15, w11, #31
       0x121b69ef,    # and w15, w15, #~31
       0x53017def,    # lsr w15, w15, #1         ALIGN(width, 32) / 2 = ALIGN(ALIGN(width, 16) / 2, 16)
       0x11003d76,    # add w22, w11, #15
       0x121c6ed6,    # and w22, w22, #~15       ALIGN(width, 16)
       0x1b0f7d2e, 0x1b0c7ecc, 0x1b167eea, 0x2a0e03ed, 0x0b0c01c9])
# The test in front of the two stores asked for bit 0 of w8, which NV12's branch sets to 1 and this one set to 0. w8 still holds
# the format here (YV12 or 9997, bit 3 set in both), so ask for bit 3; the word saved is needed above.
patch(0x120f4, [0x37000088, 0xb9004a6f],
      [0x36180088, 0x2908be6f])
# The CPU's writes reach the host as one box over the whole buffer, and its width is worked out a second time, here.
patch(0x13b0c, [0x11007d29, 0x121f7908, 0x121b692c],
      [0x11003d29, 0x121f7908, 0x121c6d2c])    # add w9, w9, #15; (unchanged); and w12, w9, #~15
# A write to a part of the picture was sent as three boxes, laid out for chroma rows as long as the luma rows. Send the whole buffer.
patch(0x13a40, [0x52800068, 0xf9000048],
      [0x29412809, 0x14000031])                # ldp w9, w10, [x0, #8] (width, height); b 0x13b08 (the way for a whole picture)
open(sys.argv[2], 'wb').write(d)
