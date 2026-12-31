"""Normalize the NDK r28c clang ident in ELF objects to the Linux-hosted spelling.

usage: python3 -I normident.py OBJECT...

NDK r28c ships the same clang (19.0.1, Android build 13624864, llvm-project 97a699bf) for every host, but the
darwin build reports itself as "+pgo, -bolt, +lto, -mlgo" and the linux build as "+pgo, +bolt, +lto, +mlgo": BOLT
and the MLGO models are applied to the compiler binary on Linux only. The code it emits is the same (every
allocated section of a darwin-hosted build of this driver is byte-identical to the Linux-hosted original), but the
ident lands in each object's .comment and from there in the linked library. Rewriting the two flavor characters,
in .comment only and at the same length, makes objects from either host byte-identical.

Fails closed: an object whose .comment names any other Android clang is reported and left as an error.
"""
import struct
import sys

DARWIN = b"Android (13624864, +pgo, -bolt, +lto, -mlgo, based on r530567e) clang version 19.0.1 "
LINUX = b"Android (13624864, +pgo, +bolt, +lto, +mlgo, based on r530567e) clang version 19.0.1 "
assert len(DARWIN) == len(LINUX)


def comment_section(data):
    if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        return None
    shoff = struct.unpack_from("<Q", data, 0x28)[0]
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x3A)
    if shoff == 0 or shnum == 0:
        return None
    hdr = lambda i: struct.unpack_from("<IIQQQQ", data, shoff + i * shentsize)
    strtab_off = hdr(shstrndx)[4]
    for i in range(shnum):
        name_off, _, _, _, off, size = hdr(i)
        end = data.index(b"\0", strtab_off + name_off)
        if data[strtab_off + name_off:end] == b".comment":
            return off, size
    return None


def main():
    status = 0
    for path in sys.argv[1:]:
        with open(path, "rb") as f:
            data = bytearray(f.read())
        sec = comment_section(data)
        if not sec:
            continue
        off, size = sec
        body = bytes(data[off:off + size])
        fixed = body.replace(DARWIN, LINUX)
        if fixed.count(b"Android (") != fixed.count(LINUX):
            sys.stderr.write("normident: %s: unexpected compiler ident in .comment: %r\n" % (path, body))
            status = 1
            continue
        if fixed != body:
            data[off:off + size] = fixed
            with open(path, "r+b") as f:
                f.write(data)
    return status


if __name__ == "__main__":
    sys.exit(main())
