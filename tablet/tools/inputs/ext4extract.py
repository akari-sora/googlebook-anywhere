#!/usr/bin/env python3
"""Read-only ext4 extractor for small Android images (APEX payloads), so no e2fsprogs/debugfs is needed.

Usage: ext4extract.py IMAGE OUTDIR          copy every file, directory and symlink (with permission bits) to OUTDIR
       debugfs -R 'rdump / OUTDIR' IMAGE    the same, when installed under the name `debugfs` (see build-erofs.sh)
Supports extents and classic block maps, linear and htree directories. No journal replay (images are clean),
no inline data, no encryption. Python 3.9+, standard library only.
"""
import os
import struct
import sys


class Ext4:
    def __init__(self, path):
        self.f = open(path, 'rb')
        sb = self.read_at(1024, 1024)
        if struct.unpack_from('<H', sb, 56)[0] != 0xEF53:
            raise SystemExit('not ext2/3/4: ' + path)
        self.bs = 1024 << struct.unpack_from('<I', sb, 24)[0]
        self.first_data = struct.unpack_from('<I', sb, 20)[0]
        self.ipg = struct.unpack_from('<I', sb, 40)[0]
        self.isize = struct.unpack_from('<H', sb, 88)[0] if struct.unpack_from('<I', sb, 76)[0] >= 1 else 128
        incompat = struct.unpack_from('<I', sb, 96)[0]
        if incompat & 0x8000:
            raise SystemExit('inline data not supported')
        self.is64 = bool(incompat & 0x80)
        self.desc = struct.unpack_from('<H', sb, 254)[0] if self.is64 else 32
        self.gdt = (self.first_data + 1) * self.bs

    def read_at(self, off, n):
        self.f.seek(off)
        b = self.f.read(n)
        if len(b) != n:
            raise SystemExit('truncated image')
        return b

    def inode(self, ino):
        g, idx = divmod(ino - 1, self.ipg)
        d = self.read_at(self.gdt + g * self.desc, self.desc)
        table = struct.unpack_from('<I', d, 8)[0]
        if self.is64 and self.desc >= 64:
            table |= struct.unpack_from('<I', d, 40)[0] << 32
        raw = self.read_at(table * self.bs + idx * self.isize, min(self.isize, 256))
        mode = struct.unpack_from('<H', raw, 0)[0]
        size = struct.unpack_from('<I', raw, 4)[0] | struct.unpack_from('<I', raw, 108)[0] << 32
        flags = struct.unpack_from('<I', raw, 32)[0]
        return mode, size, flags, raw[40:100]

    def extents(self, node):  # -> [(logical, physical, length)]
        magic, entries, _, depth = struct.unpack_from('<HHHH', node, 0)
        if magic != 0xF30A:
            raise SystemExit('bad extent header')
        out = []
        for k in range(entries):
            e = 12 + 12 * k
            if depth == 0:
                lblk, ln, hi, lo = struct.unpack_from('<IHHI', node, e)
                if ln > 32768:  # uninitialized extent reads as zeros
                    out.append((lblk, None, ln - 32768))
                else:
                    out.append((lblk, hi << 32 | lo, ln))
            else:
                _, lo, hi = struct.unpack_from('<IIH', node, e)
                out += self.extents(self.read_at((hi << 32 | lo) * self.bs, self.bs))
        return out

    def blockmap(self, iblock):
        ptrs = list(struct.unpack('<15I', iblock))
        out = [(i, p, 1) for i, p in enumerate(ptrs[:12])]
        per = self.bs // 4

        def walk(blk, level, base):
            if blk == 0:
                return
            sub = struct.unpack('<%dI' % per, self.read_at(blk * self.bs, self.bs))
            span = per ** (level - 1)
            for i, p in enumerate(sub):
                if level == 1:
                    out.append((base + i, p, 1))
                else:
                    walk(p, level - 1, base + i * span)
        walk(ptrs[12], 1, 12)
        walk(ptrs[13], 2, 12 + per)
        walk(ptrs[14], 3, 12 + per + per * per)
        return out

    def data(self, ino):
        mode, size, flags, iblock = self.inode(ino)
        runs = self.extents(iblock) if flags & 0x80000 else self.blockmap(iblock)
        buf = bytearray(size)
        for lblk, pblk, ln in runs:
            start = lblk * self.bs
            if start >= size:
                continue
            n = min(ln * self.bs, size - start)
            if pblk:  # holes and uninitialized extents stay zero
                buf[start:start + n] = self.read_at(pblk * self.bs, n)
        return bytes(buf)

    def entries(self, ino):
        d, i, out = self.data(ino), 0, []
        while i + 8 <= len(d):
            child, rec, nlen = struct.unpack_from('<IHB', d, i)
            if rec < 8:
                break
            name = d[i + 8:i + 8 + nlen].decode('utf-8', 'surrogateescape')
            if child and name not in ('.', '..'):
                out.append((name, child))
            i += rec
        return out

    def extract(self, ino, dst, top=True):
        for name, child in sorted(self.entries(ino)):
            if top and name == 'lost+found':
                continue
            mode, size, flags, iblock = self.inode(child)
            p = os.path.join(dst, name)
            kind = mode & 0xF000
            if kind == 0x4000:
                os.makedirs(p, exist_ok=True)
                self.extract(child, p, False)
                os.chmod(p, mode & 0o7777 | 0o700)
            elif kind == 0x8000:
                with open(p, 'wb') as f:
                    f.write(self.data(child))
                os.chmod(p, mode & 0o7777)
            elif kind == 0xA000:
                target = iblock[:size] if size < 60 and not flags & 0x80000 else self.data(child)
                os.symlink(target.decode('utf-8', 'surrogateescape'), p)
            else:
                print('skip special file ' + p, file=sys.stderr)


def main(argv):
    if len(argv) == 4 and argv[1] == '-R' and argv[2].startswith('rdump / '):  # debugfs -R 'rdump / DST' IMG
        image, out = argv[3], argv[2][len('rdump / '):].strip()
    elif len(argv) == 3:
        image, out = argv[1], argv[2]
    else:
        raise SystemExit(__doc__)
    os.makedirs(out, exist_ok=True)
    Ext4(image).extract(2, out)


if __name__ == '__main__':
    main(sys.argv)
